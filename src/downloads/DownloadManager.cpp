// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <downloads/DownloadManager.h>

#include <core/AppConfig.h>

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QWebEngineDownloadRequest>
#include <QWidget>

using namespace std::chrono_literals;

DownloadItem::DownloadItem(QWebEngineDownloadRequest *request, QObject *parent)
    : QObject(parent)
    , m_request(request)
{
    m_url = request->url();
    m_fileName = request->suggestedFileName();
    if (m_fileName.isEmpty()) {
        const QString path = request->url().path();
        m_fileName = path.section(QLatin1Char('/'), -1);
    }
    if (m_fileName.isEmpty())
        m_fileName = QStringLiteral("download");
    bindProgressSignals();
}

void DownloadItem::bindProgressSignals()
{
    connect(m_request, &QWebEngineDownloadRequest::receivedBytesChanged, this, [this]() {
        m_received = m_request->receivedBytes();
        emit changed();
    });
    connect(m_request, &QWebEngineDownloadRequest::totalBytesChanged, this, [this]() {
        m_total = m_request->totalBytes();
        emit changed();
    });
    connect(m_request, &QWebEngineDownloadRequest::stateChanged, this,
            [this](QWebEngineDownloadRequest::DownloadState s) {
                switch (s) {
                case QWebEngineDownloadRequest::DownloadRequested:
                    m_state = DownloadState::Requested;
                    break;
                case QWebEngineDownloadRequest::DownloadInProgress:
                    m_state = DownloadState::InProgress;
                    break;
                case QWebEngineDownloadRequest::DownloadCompleted:
                    m_state = DownloadState::Completed;
                    break;
                case QWebEngineDownloadRequest::DownloadCancelled:
                    m_state = DownloadState::Cancelled;
                    break;
                case QWebEngineDownloadRequest::DownloadInterrupted:
                    m_state = DownloadState::Interrupted;
                    m_interruptReasonText = m_request->interruptReasonString();
                    break;
                }
                emit changed();
            });
}

QString DownloadItem::filePath() const
{
    return QDir(m_directory).filePath(m_fileName);
}

void DownloadItem::startWithDestination(const QString &directory, const QString &fileName)
{
    m_directory = directory;
    m_fileName = fileName;
    m_request->setDownloadDirectory(directory);
    m_request->setDownloadFileName(fileName);
    m_request->accept();
    m_state = DownloadState::InProgress;
    emit changed();
}

void DownloadItem::cancel()
{
    // MEM-03 hygiene: the profile owns the request object and may already
    // have destroyed it (terminal state / teardown). The QPointer makes
    // that window a no-op instead of a dangling dereference.
    if (!m_request)
        return;
    if (m_state == DownloadState::InProgress || m_state == DownloadState::Requested)
        m_request->cancel();
}

void DownloadItem::openFile()
{
    if (m_state == DownloadState::Completed && !m_directory.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(filePath()));
}

void DownloadItem::setState(DownloadState s)
{
    if (m_state != s) {
        m_state = s;
        emit changed();
    }
}

// ---------------------------------------------------------------------------

DownloadManager::DownloadManager(AppConfig &config, QObject *parent)
    : QObject(parent)
    , m_config(config)
{
}

int DownloadManager::activeCount() const
{
    int n = 0;
    for (const DownloadItem *i : m_items)
        if (i->state() == DownloadState::InProgress || i->state() == DownloadState::Requested)
            ++n;
    return n;
}

void DownloadManager::clearFinished()
{
    bool removed = false;
    for (int i = m_items.size() - 1; i >= 0; --i) {
        const DownloadState s = m_items.at(i)->state();
        if (s == DownloadState::Completed || s == DownloadState::Cancelled
            || s == DownloadState::Interrupted) {
            m_items.at(i)->deleteLater();
            m_items.removeAt(i);
            removed = true;
        }
    }
    if (removed)
        emit itemsChanged();
}

QString DownloadManager::uniqueFileName(const QString &directory, const QString &fileName)
{
    QFileInfo info(fileName);
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix();
    QString candidate = fileName;
    int counter = 1;
    while (QFileInfo::exists(QDir(directory).filePath(candidate))) {
        candidate = suffix.isEmpty()
                        ? QStringLiteral("%1 (%2)").arg(base).arg(counter)
                        : QStringLiteral("%1 (%2).%3").arg(base).arg(counter).arg(suffix);
        ++counter;
    }
    return candidate;
}

QString DownloadManager::sanitizedFileName(const QString &suggested)
{
    // A file NAME only: strip every path component and any leading dots,
    // so nothing can escape the download directory (SEC: the engine
    // sanitizes too, but this holds even for a future regression).
    QString name = suggested;
    const int slash = qMax(name.lastIndexOf(QLatin1Char('/')),
                           name.lastIndexOf(QLatin1Char('\\')));
    if (slash >= 0)
        name = name.mid(slash + 1);
    while (name.startsWith(QLatin1Char('.')))
        name.remove(0, 1);
    name.remove(QLatin1Char('/'));
    name.remove(QLatin1Char('\\'));
    name.remove(QLatin1Char('\0'));
    if (name.trimmed().isEmpty())
        return QStringLiteral("download");
    return name;
}

void DownloadManager::handleDownloadRequested(QWebEngineDownloadRequest *request)
{
    // SEC: log the host only — full download URLs can carry tokens in
    // their query strings.
    qInfo("DownloadManager: download requested: %s",
          qPrintable(request->url().host()));
    auto *item = new DownloadItem(request, this);

    QString directory = m_config.downloadDirectory();
    if (!QDir(directory).exists())
        directory = QDir::homePath();

    // SEC: suggested names come from the engine, but enforce "a file
    // NAME, never a path" before it is used (defense-in-depth against a
    // hostile Content-Disposition).
    QString fileName = sanitizedFileName(item->fileName());

    if (m_config.askWhereToSaveDownloads()) {
        // Modal dialog with the suggested name; the native dialog itself
        // asks before overwriting an existing file.
        // SEC: the stored "active window" pointer is re-validated here —
        // a window may have been destroyed since it was recorded (the
        // property is also cleared by ~BrowserWindow, this is the second
        // line of defense).
        QWidget *parent = nullptr;
        if (QCoreApplication::instance()) {
            QWidget *stored = QCoreApplication::instance()
                                  ->property("norActiveWindow").value<QWidget *>();
            QPointer<QWidget> guard(stored);
            if (guard && guard->isWindow())
                parent = guard;
        }
        const QString chosen = QFileDialog::getSaveFileName(
            parent, tr("Save File"), QDir(directory).filePath(fileName));
        if (chosen.isEmpty()) {
            request->cancel();
            delete item;
            return;
        }
        const QFileInfo chosenInfo(chosen);
        directory = chosenInfo.absolutePath();
        fileName = chosenInfo.fileName();
        // Honor the user's explicit choice even if the file exists.
    } else {
        fileName = uniqueFileName(directory, fileName);
    }

    item->startWithDestination(directory, fileName);
    m_items.append(item);
    emit itemsChanged();

    connect(item, &DownloadItem::changed, this, &DownloadManager::itemsChanged);
}
