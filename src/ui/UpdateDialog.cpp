// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <ui/UpdateDialog.h>

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTextEdit>
#include <QVBoxLayout>

UpdateDialog::UpdateDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("NØR Browser Update"));
    setMinimumSize(520, 360);

    m_service = new UpdaterService(this);

    auto *layout = new QVBoxLayout(this);

    m_infoLabel = new QLabel(this);
    m_infoLabel->setWordWrap(true);
    layout->addWidget(m_infoLabel);

    m_notes = new QTextEdit(this);
    m_notes->setReadOnly(true);
    m_notes->setPlaceholderText(tr("Release notes will appear here."));
    layout->addWidget(m_notes, 1);

    m_progress = new QProgressBar(this);
    m_progress->setHidden(true);
    layout->addWidget(m_progress);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    layout->addWidget(m_statusLabel);

    auto *buttons = new QWidget(this);
    auto *row = new QHBoxLayout(buttons);
    row->setContentsMargins(0, 0, 0, 0);
    m_checkButton = new QPushButton(buttons);
    m_downloadButton = new QPushButton(buttons);
    m_installButton = new QPushButton(buttons);
    m_pageButton = new QPushButton(buttons);
    m_closeButton = new QPushButton(buttons);
    m_downloadButton->setDefault(false);
    row->addWidget(m_checkButton);
    row->addWidget(m_downloadButton);
    row->addWidget(m_installButton);
    row->addWidget(m_pageButton);
    row->addStretch(1);
    row->addWidget(m_closeButton);
    layout->addWidget(buttons);

    connect(m_checkButton, &QPushButton::clicked, m_service,
            &UpdaterService::checkForUpdates);
    connect(m_downloadButton, &QPushButton::clicked, m_service,
            &UpdaterService::startDownload);
    connect(m_installButton, &QPushButton::clicked, this, [this]() {
        // Explicit user consent for the install step; the service only
        // acts on a fully verified package.
        m_service->launchInstall();
    });
    connect(m_pageButton, &QPushButton::clicked, this,
            &UpdateDialog::openReleasesPage);
    connect(m_closeButton, &QPushButton::clicked, this, [this]() {
        if (m_service->isBusy())
            m_service->cancel();
        close();
    });

    connect(m_service, &UpdaterService::stateChanged, this,
            &UpdateDialog::updateState);
    connect(m_service, &UpdaterService::checkFinished, this,
            &UpdateDialog::onCheckFinished);
    connect(m_service, &UpdaterService::downloadProgress, this,
            [this](qint64 received, qint64 total) {
                if (total > 0) {
                    m_progress->setRange(0, 100);
                    m_progress->setValue(int(received * 100 / total));
                } else {
                    m_progress->setRange(0, 0); // indeterminate
                }
            });
    connect(m_service, &UpdaterService::verificationFinished, this,
            &UpdateDialog::onVerificationFinished);
    connect(m_service, &UpdaterService::installLaunched, this,
            &UpdateDialog::onInstallLaunched);

    retranslateUi();
    updateState();
}

UpdateDialog::~UpdateDialog() = default;

void UpdateDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (!m_autoChecked) {
        m_autoChecked = true;
        m_service->checkForUpdates();
    }
}

void UpdateDialog::retranslateUi()
{
    m_checkButton->setText(tr("Check again"));
    m_downloadButton->setText(tr("Download update"));
    m_installButton->setText(tr("Install update"));
    m_pageButton->setText(tr("Open releases page"));
    m_closeButton->setText(tr("Close"));
    m_notes->setPlaceholderText(tr("Release notes will appear here."));
    updateState(); // refresh the state-derived texts
}

static QString sizeLabel(qint64 bytes)
{
    if (bytes <= 0)
        return QString();
    return QObject::tr("%1 MB").arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
}

void UpdateDialog::updateState()
{
    const UpdaterState state = m_service->state();
    const UpdateInfo &info = m_service->pendingUpdate();
    const QString current = UpdaterService::currentVersion();

    m_infoLabel->setText(tr("Current version: %1").arg(current));
    m_progress->setHidden(true);
    m_statusLabel->setText(QString());
    m_statusLabel->setStyleSheet(QString());
    m_checkButton->setVisible(false);
    m_downloadButton->setVisible(false);
    m_installButton->setVisible(false);
    m_pageButton->setVisible(false);

    switch (state) {
    case UpdaterState::Idle:
        m_statusLabel->setText(tr("Click \"Check again\" to look for a newer stable version."));
        m_checkButton->setVisible(true);
        break;
    case UpdaterState::Checking:
        m_statusLabel->setText(tr("Checking for updates…"));
        break;
    case UpdaterState::NoUpdate:
        m_statusLabel->setText(tr("NØR Browser is up to date."));
        m_notes->setPlainText(QString());
        m_checkButton->setVisible(true);
        break;
    case UpdaterState::UpdateAvailable: {
        const QString size = sizeLabel(info.assetSize);
        m_infoLabel->setText(tr("Current version: %1 — new version: %2")
                                 .arg(current, info.version));
        m_statusLabel->setText(size.isEmpty()
                                   ? tr("A new stable version is available.")
                                   : tr("A new stable version is available (%1).").arg(size));
        m_notes->setPlainText(info.releaseNotes);
        const QString channel = UpdaterService::detectChannel();
        if (channel == QLatin1String("unsupported")) {
            m_statusLabel->setText(tr(
                "A new version is available, but this copy was not installed "
                "from a package, so it cannot update itself. Use the "
                "releases page."));
            m_pageButton->setVisible(true);
        } else {
            m_downloadButton->setVisible(true);
        }
        m_pageButton->setVisible(true);
        break;
    }
    case UpdaterState::Downloading:
        m_progress->setHidden(false);
        m_statusLabel->setText(tr("Downloading the verified update…"));
        break;
    case UpdaterState::Verifying:
        m_statusLabel->setText(tr("Verifying the digital signature and checksum…"));
        break;
    case UpdaterState::ReadyToInstall: {
        m_statusLabel->setText(tr(
            "The update is verified (signature and checksum). Nothing is "
            "installed until you choose to continue."));
        const QString channel = UpdaterService::detectChannel();
        QString hint;
        if (channel == QLatin1String("windows-installer"))
            hint = tr("The installer will close the browser, ask for your "
                      "permission and update in place. Your bookmarks, "
                      "history and settings are preserved.");
        else if (channel == QLatin1String("linux-deb"))
            hint = tr("The system package installer will open and ask for "
                      "your password. The browser itself never elevates "
                      "privileges.");
        else if (channel == QLatin1String("linux-appimage"))
            hint = tr("The new AppImage will replace the current file (a "
                      ".old backup is kept). Restart the browser to "
                      "finish.");
        m_statusLabel->setText(m_statusLabel->text() + QLatin1Char('\n') + hint);
        m_installButton->setVisible(true);
        break;
    }
    case UpdaterState::Error:
        m_statusLabel->setText(m_service->errorText());
        m_statusLabel->setStyleSheet(QStringLiteral("color: #d9534f;"));
        m_checkButton->setVisible(true);
        break;
    }
}

void UpdateDialog::onCheckFinished(bool updateAvailable, const QString &detail)
{
    if (detail == QLatin1String("unsupported-channel")) {
        // Update found but this install cannot self-update: show the
        // releases-page button (updateState() already ran).
        m_pageButton->setVisible(true);
        m_downloadButton->setVisible(false);
    }
    updateState();
}

void UpdateDialog::onVerificationFinished(bool ok, const QString &detail)
{
    if (!ok && !detail.isEmpty())
        updateState(); // error text is in the service
}

void UpdateDialog::onInstallLaunched(bool ok, const QString &detail)
{
    if (!ok) {
        m_statusLabel->setText(detail);
        m_statusLabel->setStyleSheet(QStringLiteral("color: #d9534f;"));
        return;
    }
    if (UpdaterService::detectChannel() == QLatin1String("linux-appimage")) {
        m_statusLabel->setText(detail);
        m_installButton->setVisible(false);
        m_notes->setPlainText(QString());
        return;
    }
    // Windows installer / Linux package installer: the browser hands
    // over and can close itself.
    close();
}

void UpdateDialog::openReleasesPage()
{
    const UpdateInfo &info = m_service->pendingUpdate();
    const QUrl page = info.releasePageUrl.isValid()
                          ? info.releasePageUrl
                          : QUrl(QStringLiteral(
                                "https://github.com/yassine552/N-R-Browser/releases/latest"));
    QDesktopServices::openUrl(page);
}
