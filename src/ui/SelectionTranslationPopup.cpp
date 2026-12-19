// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <ui/SelectionTranslationPopup.h>

#include <ui/IconProvider.h>
#include <core/TranslationService.h>

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

SelectionTranslationPopup::SelectionTranslationPopup(TranslationService *service,
                                                     QWidget *parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint)
    , m_service(service)
{
    setObjectName(QStringLiteral("selectionTranslationPopup"));
    setAttribute(Qt::WA_ShowWithoutActivating, false);
    setMinimumWidth(320);
    setMaximumWidth(420);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 10, 12, 10);
    root->setSpacing(6);

    // Header row: title + close.
    auto *header = new QHBoxLayout();
    auto *title = new QLabel(tr("Translate selection"), this);
    title->setObjectName(QStringLiteral("stTitle"));
    m_close = new QPushButton(IconProvider::icon(QStringLiteral("close")),
                              QString(), this);
    m_close->setToolTip(tr("Close"));
    m_close->setFixedWidth(m_close->sizeHint().height());
    header->addWidget(title, 1);
    header->addWidget(m_close);
    root->addLayout(header);

    // Original text (elided preview).
    m_source = new QLabel(this);
    m_source->setObjectName(QStringLiteral("stSource"));
    m_source->setWordWrap(true);
    m_source->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_source);

    // Result.
    m_result = new QLabel(this);
    m_result->setObjectName(QStringLiteral("stResult"));
    m_result->setWordWrap(true);
    m_result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_result->setMinimumHeight(24);
    root->addWidget(m_result);

    // Status (busy / error) line.
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("stStatus"));
    m_status->hide();
    root->addWidget(m_status);

    // Footer: language selector + copy.
    auto *footer = new QHBoxLayout();
    m_language = new QComboBox(this);
    const QList<TranslationLanguage> languages = TranslationService::commonLanguages();
    for (const TranslationLanguage &l : languages)
        m_language->addItem(l.name, l.code);
    m_copy = new QPushButton(tr("Copy"), this);
    m_copy->setEnabled(false);
    footer->addWidget(m_language, 1);
    footer->addWidget(m_copy);
    root->addLayout(footer);

    connect(m_close, &QPushButton::clicked, this, [this]() {
        hide();
        emit closed();
    });
    connect(m_copy, &QPushButton::clicked, this, [this]() {
        if (!m_lastTranslation.isEmpty()) {
            QApplication::clipboard()->setText(m_lastTranslation);
            m_copy->setText(tr("Copied"));
            QTimer::singleShot(1500, this, [this]() { m_copy->setText(tr("Copy")); });
        }
    });
    connect(m_language, &QComboBox::currentIndexChanged, this, [this]() {
        if (!m_text.isEmpty() && isVisible())
            runTranslation(m_language->currentData().toString());
    });

    // Close when the user clicks anywhere outside.
    qApp->installEventFilter(this);
}

void SelectionTranslationPopup::translateAndShow(const QString &text,
                                                 const QString &targetCode,
                                                 const QPoint &globalPos)
{
    m_text = text;
    m_lastTranslation.clear();
    m_result->clear();
    m_copy->setEnabled(false);

    // Elided original preview.
    const QString simplified = text.simplified();
    m_source->setText(simplified.size() > 220
                          ? simplified.left(217) + QStringLiteral("…")
                          : simplified);

    // Preselect the requested target.
    int index = 0;
    for (int i = 0; i < m_language->count(); ++i) {
        if (m_language->itemData(i).toString() == targetCode) {
            index = i;
            break;
        }
    }
    m_language->blockSignals(true);
    m_language->setCurrentIndex(index);
    m_language->blockSignals(false);

    placeNear(globalPos);
    show();
    raise();
    activateWindow();
    runTranslation(m_language->currentData().toString());
}

void SelectionTranslationPopup::runTranslation(const QString &targetCode)
{
    if (!m_service || m_text.isEmpty())
        return;
    setBusy(true);
    // The reply is delivered by the app-lifetime TranslationService, so
    // the callback can outlive this popup (its parent window is
    // WA_DeleteOnClose — same lifetime class as the audited MEM-01
    // PageTranslator defect, P0_FIX_REPORT.md §7.5). A QPointer guard
    // turns a late delivery into a no-op.
    QPointer<SelectionTranslationPopup> guard(this);
    m_service->translate({ m_text }, QStringLiteral("auto"), targetCode,
                         [guard, targetCode](const QStringList &translated,
                                            const QString &detected,
                                            const QString &errorMessage) {
        SelectionTranslationPopup *self = guard.data();
        // A newer request may have been started meanwhile — or the
        // popup may already be gone.
        if (!self || !self->isVisible())
            return;
        self->setBusy(false);
        if (!errorMessage.isEmpty()) {
            self->m_result->clear();
            self->m_copy->setEnabled(false);
            self->m_status->setText(errorMessage);
            self->m_status->show();
            return;
        }
        self->m_status->hide();
        const QString output = translated.isEmpty() ? QString() : translated.first();
        self->m_lastTranslation = output;
        self->m_result->setText(output);
        self->m_copy->setEnabled(!output.isEmpty());
        // Render RTL targets right-to-left.
        if (TranslationService::isRightToLeftLanguage(targetCode)) {
            self->m_result->setLayoutDirection(Qt::RightToLeft);
            self->m_result->setAlignment(Qt::AlignRight);
        } else {
            self->m_result->setLayoutDirection(Qt::LeftToRight);
            self->m_result->setAlignment(Qt::AlignLeft);
        }
        Q_UNUSED(detected);
        self->adjustSize();
    });
}

void SelectionTranslationPopup::setBusy(bool busy)
{
    if (busy) {
        m_status->setText(tr("Translating…"));
        m_status->show();
    } else {
        m_status->hide();
    }
}

void SelectionTranslationPopup::placeNear(const QPoint &globalPos)
{
    adjustSize();
    const QRect screenGeo = QGuiApplication::primaryScreen()->availableGeometry();
    int x = globalPos.x() - width() / 2;
    int y = globalPos.y() + 16; // below the selection / cursor
    x = qBound(screenGeo.left(), x, screenGeo.right() - width());
    y = qBound(screenGeo.top(), y, screenGeo.bottom() - height());
    move(x, y);
}

void SelectionTranslationPopup::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        hide();
        emit closed();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool SelectionTranslationPopup::eventFilter(QObject *watched, QEvent *event)
{
    // Close on any click or window deactivation outside the popup.
    if (isVisible() && event->type() == QEvent::MouseButtonPress) {
        if (watched != this && !isAncestorOf(qobject_cast<QWidget *>(watched))) {
            hide();
            emit closed();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SelectionTranslationPopup::retranslateUi()
{
    // Static labels only; dynamic content is retranslated on next use.
    m_close->setToolTip(tr("Close"));
    m_copy->setText(tr("Copy"));
}
