// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <app/WebView.h>

#include <app/BrowserApplication.h>
#include <app/BrowserWindow.h>
#include <engine/PageTranslator.h>
#include <core/TranslationService.h>
#include <app/WebPage.h>

#include <QContextMenuEvent>
#include <QCursor>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWheelEvent>

using namespace std::chrono_literals;

WebView::WebView(QWidget *parent)
    : QWebEngineView(parent)
{
    // NOTE: render-process termination is handled at the page level
    // (QWebEnginePage::renderProcessTerminated) — wired in
    // TabWidget::newTab() once the page exists.
    connect(this, &QWebEngineView::loadStarted, this, [this]() { hideCrashOverlay(); });
}

void WebView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta > 0)
            zoomIn();
        else if (delta < 0)
            zoomOut();
        event->accept();
        return;
    }
    QWebEngineView::wheelEvent(event);
}

void WebView::contextMenuEvent(QContextMenuEvent *event)
{
    // The standard Chromium menu already handles link/tab/clipboard
    // actions and is localized with Qt's translations.
    QMenu *menu = createStandardContextMenu();
    if (menu) {
        menu->addSeparator();
        // Translation entries (explicit user action only — nothing is
        // sent to the configured service before one of these is clicked).
        addTranslateActions(menu);
        QAction *reload = menu->addAction(tr("Reload"));
        connect(reload, &QAction::triggered, this, &QWebEngineView::reload);
        QAction *back = menu->addAction(tr("Back"));
        connect(back, &QAction::triggered, this, &QWebEngineView::back);
        menu->exec(event->globalPos());
        menu->deleteLater();
    }
}

void WebView::addTranslateActions(QMenu *menu)
{
    auto *page = qobject_cast<WebPage *>(this->page());
    BrowserWindow *window = page ? page->window() : nullptr;
    if (!page || !window)
        return;
    auto *app = window->app();
    TranslationService *service = app ? app->translations() : nullptr;
    PageTranslator *translator = page->translator();
    if (!service || !translator)
        return;
    const bool configured = service->isConfigured();

    if (translator->state() == PageTranslator::State::Translated) {
        QAction *original = menu->addAction(tr("Show original"));
        connect(original, &QAction::triggered, window,
                &BrowserWindow::restoreCurrentPageTranslation);
    } else if (configured && PageTranslator::pageSupportsTranslation(page->url())) {
        const QString target = translator->defaultTargetLanguage();
        const QString name = TranslationService::languageDisplayName(target);
        QAction *translatePage = menu->addAction(
            tr("Translate page to %1").arg(name.isEmpty() ? target : name));
        connect(translatePage, &QAction::triggered, window, [window, target]() {
            window->translateCurrentPage(target);
        });
    }

    // Selection: only offer when the user actually selected text (and
    // keep the menu clean otherwise).
    const QString selection = selectedText().simplified();
    if (!selection.isEmpty()) {
        QAction *translateSelection = menu->addAction(tr("Translate selection"));
        translateSelection->setEnabled(configured);
        if (configured) {
            connect(translateSelection, &QAction::triggered, window,
                    [window, selection, this]() {
                window->translateSelectionAt(selection, mapToGlobal(pos()));
            });
        }
    }
    if (configured || translator->state() == PageTranslator::State::Translated)
        menu->addSeparator();
}

void WebView::zoomIn()
{
    setZoomFactor(qMin(qreal(5.0), zoomFactor() + 0.1));
    emit zoomChanged(zoomFactor());
}

void WebView::zoomOut()
{
    setZoomFactor(qMax(qreal(0.25), zoomFactor() - 0.1));
    emit zoomChanged(zoomFactor());
}

void WebView::zoomReset()
{
    setZoomFactor(1.0);
    emit zoomChanged(zoomFactor());
}

void WebView::showCrashOverlay()
{
    if (m_crashOverlay)
        return;
    m_crashOverlay = new QWidget(this);
    m_crashOverlay->setObjectName(QStringLiteral("crashOverlay"));
    auto *layout = new QVBoxLayout(m_crashOverlay);
    QLabel *label = new QLabel(tr("This page stopped responding.\nIts renderer process was closed."), m_crashOverlay);
    label->setAlignment(Qt::AlignCenter);
    QPushButton *reloadButton = new QPushButton(tr("Reload page"), m_crashOverlay);
    connect(reloadButton, &QPushButton::clicked, this, [this]() {
        hideCrashOverlay();
        this->reload();
    });
    layout->addStretch(1);
    layout->addWidget(label, 0, Qt::AlignCenter);
    layout->addWidget(reloadButton, 0, Qt::AlignCenter);
    layout->addStretch(1);
    m_crashOverlay->resize(size());
    m_crashOverlay->show();
    m_crashOverlay->raise();
}

void WebView::hideCrashOverlay()
{
    if (m_crashOverlay) {
        m_crashOverlay->deleteLater();
        m_crashOverlay = nullptr;
    }
}
