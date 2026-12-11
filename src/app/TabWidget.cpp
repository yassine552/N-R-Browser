// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <app/TabWidget.h>

#include <app/BrowserApplication.h>
#include <app/BrowserWindow.h>
#include <data/FaviconStore.h>
#include <ui/IconProvider.h>
#include <engine/NewTabSchemeHandler.h> // isNewTabUrl
#include <ui/Theme.h>
#include <app/WebPage.h>
#include <app/WebView.h>

#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWebEngineProfile>

using namespace std::chrono_literals;

// ------------------------------------------------------------ TabStrip ----

TabStrip::TabStrip(QWidget *parent)
    : QTabBar(parent)
{
    setMouseTracking(true);   // hover feedback without pressing
}

void TabStrip::mouseReleaseEvent(QMouseEvent *event)
{
    // Middle-click gestures, like every mainstream desktop browser:
    // on a tab -> close it; on the empty strip -> new tab.
    if (event->button() == Qt::MiddleButton) {
        const int index = tabAt(event->pos());
        if (index >= 0) {
            // Reuse the exact close path the X button and Ctrl+W use.
            emit tabCloseRequested(index);
            event->accept();
            return;
        }
        emit newTabFromStripRequested();
        event->accept();
        return;
    }
    QTabBar::mouseReleaseEvent(event);
}

void TabStrip::mouseMoveEvent(QMouseEvent *event)
{
    const int hover = tabAt(event->pos());
    if (hover != m_hoverIndex) {
        m_hoverIndex = hover;
        update();   // repaint the old and new hover tab only
    }
    QTabBar::mouseMoveEvent(event);
}

void TabStrip::leaveEvent(QEvent *event)
{
    if (m_hoverIndex != -1) {
        m_hoverIndex = -1;
        update();
    }
    QTabBar::leaveEvent(event);
}

void TabStrip::paintEvent(QPaintEvent *event)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    for (int i = 0; i < count(); ++i) {
        if (tabRect(i).intersects(event->rect()))
            paintTab(p, i);
    }
}

void TabStrip::paintTab(QPainter &p, int index)
{
    using namespace Theme::Metrics;

    const QRect r = tabRect(index);
    if (r.width() <= 0)
        return;
    const Theme::Palette &pal = Theme::palette();
    const bool selected = index == currentIndex();
    const bool hovered = index == m_hoverIndex;
    const bool rtl = layoutDirection() == Qt::RightToLeft;

    // ---- icon + text geometry ----------------------------------------------
    const int iconSize = TabIconSize;
    const int iconX = rtl ? r.right() - 9 - iconSize : r.left() + 9;
    const QRect iconRect(iconX, r.top() + (r.height() - iconSize) / 2,
                         iconSize, iconSize);

    // The close button is a REAL child widget (attachCloseButton): reserve its
    // actual width so text never runs under it.
    int closeW = 0;
    if (QWidget *btn = tabButton(index, QTabBar::RightSide))
        closeW = btn->width() + 4;

    if (selected) {
        // Standard raised browser tab: a quiet outline and a short accent
        // at the top edge make the selected page easy to identify.
        const int rad = 8;
        QRectF card = QRectF(r).adjusted(1, 1, -1, 0);

        QPainterPath cardPath;
        cardPath.moveTo(card.left(), card.bottom());
        cardPath.lineTo(card.left(), card.top() + rad);
        cardPath.quadTo(card.left(), card.top(), card.left() + rad, card.top());
        cardPath.lineTo(card.right() - rad, card.top());
        cardPath.quadTo(card.right(), card.top(), card.right(), card.top() + rad);
        cardPath.lineTo(card.right(), card.bottom());
        cardPath.closeSubpath();
        p.fillPath(cardPath, pal.elevated);
        p.setPen(QPen(pal.line, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(cardPath);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.accent);
        p.drawRoundedRect(QRectF(card.left() + 10, card.top(),
                                 qMax<qreal>(0, card.width() - 20), 2), 1, 1);
    } else if (hovered) {
        // Quiet hover: a rounded wash that never touches the strip edges.
        QRect wash = r.adjusted(4, 5, -4, -4);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.hoverOverlay);
        p.drawRoundedRect(QRectF(wash), RadiusControl, RadiusControl);
    }

    // ---- icon -----------------------------------------------------------
    const QIcon icon = tabIcon(index);
    if (!icon.isNull()) {
        p.setOpacity(selected ? 1.0 : 0.82);
        icon.paint(&p, iconRect, Qt::AlignCenter);
        p.setOpacity(1.0);
    }

    // ---- text ------------------------------------------------------------
    // In RTL the whole strip mirrors: text aligns to the trailing side of
    // the icon (the side away from it), elided toward the close button.
    const int textStart = rtl ? r.left() + 8 + closeW
                              : iconRect.right() + 7;
    const int textEnd = rtl ? iconRect.left() - 7
                            : r.right() - 6 - closeW;
    if (textEnd - textStart > 12) {
        const QFontMetrics fm(font());
        const QString text = fm.elidedText(tabText(index), Qt::ElideRight,
                                           textEnd - textStart);
        p.setFont(font());
        p.setPen(selected ? pal.text : (hovered ? pal.text : pal.textDim));
        p.drawText(QRect(textStart, r.top(), textEnd - textStart, r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, text);
    }
}

TabWidget::TabWidget(BrowserWindow *window, QWidget *parent)
    : QWidget(parent)
    , m_window(window)
{
    // Pages stack: this widget fills the viewport below the chrome header.
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_stack = new QStackedWidget(this);
    m_stack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_stack);

    // The standalone tab strip the window places above the nav row.
    m_rowHost = new QWidget(nullptr);
    m_rowHost->setObjectName(QStringLiteral("tabRow"));
    auto *rowLayout = new QHBoxLayout(m_rowHost);
    rowLayout->setContentsMargins(4, 0, 4, 0);
    rowLayout->setSpacing(0);

    m_bar = new TabStrip(m_rowHost);
    // THE objectName the chrome stylesheet targets: without it every
    // QTabBar#tabBar rule silently matched nothing and the tab strip fell
    // back to the platform style (wrong height/padding, no accent
    // underline, a stray 2px base line under the strip).
    m_bar->setObjectName(QStringLiteral("tabBar"));
    m_bar->setDocumentMode(true);
    m_bar->setExpanding(false);
    // The X button is a real per-tab QToolButton (attachCloseButton) —
    // NOT the QTabBar subcontrol: styling QTabBar::close-button from
    // QSS replaces the default glyph and a stylesheet without an
    // `image:` rendered the subcontrol INVISIBLE (the close buttons
    // simply did not show). The widget approach keeps the NØR icon set
    // and stays styleable.
    m_bar->setTabsClosable(false);
    m_bar->setMovable(true);
    m_bar->setUsesScrollButtons(true);
    m_bar->setElideMode(Qt::ElideRight);
    m_bar->setIconSize(QSize(Theme::Metrics::TabIconSize, Theme::Metrics::TabIconSize));
    // Keep the strip close to its tabs so + sits beside the last tab. It
    // still shrinks and scrolls when the window runs out of room.
    m_bar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    // Closing a tab always selects its right neighbor (Chrome behavior);
    // SelectPreviousTab could jump to an arbitrary, previously used tab.
    m_bar->setSelectionBehaviorOnRemove(QTabBar::SelectRightTab);
    m_bar->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_bar, &QTabBar::customContextMenuRequested,
            this, &TabWidget::showTabContextMenu);
    connect(m_bar, &TabStrip::newTabFromStripRequested, this, [this]() {
        if (m_window)
            m_window->openInNewForegroundTab(QUrl());
    });
    // The bar is the single source of truth for "current": both the page
    // stack and the window follow it.
    connect(m_bar, &QTabBar::currentChanged, this, [this](int index) {
        m_stack->setCurrentIndex(index);
        emit currentChanged(index);
    });
    connect(m_bar, &QTabBar::tabCloseRequested, this, &TabWidget::closeTab);
    connect(m_bar, &QTabBar::tabMoved, this, [this](int from, int to) {
        QWidget *page = m_stack->widget(from);
        m_stack->removeWidget(page);
        m_stack->insertWidget(to, page);
        m_stack->setCurrentIndex(m_bar->currentIndex());
    });
    rowLayout->addWidget(m_bar);

    m_newTabButton = new QToolButton(m_rowHost);
    m_newTabButton->setObjectName(QStringLiteral("newTabButton"));
    m_newTabButton->setIcon(IconProvider::icon(QStringLiteral("tab-new")));
    m_newTabButton->setIconSize(QSize(Theme::Toolbar::iconSize(),
                                      Theme::Toolbar::iconSize()));
    m_newTabButton->setAutoRaise(true);
    m_newTabButton->setToolTip(tr("New tab (Ctrl+T)"));
    connect(m_newTabButton, &QToolButton::clicked, this, [this]() {
        if (m_window)
            m_window->openInNewForegroundTab(QUrl());
    });
    rowLayout->addWidget(m_newTabButton, 0, Qt::AlignVCenter);
    rowLayout->addStretch(1);

    // One shared timer animates every loading tab's spinner (idle when no
    // tab is loading — zero cost otherwise).
    m_spinnerTimer = new QTimer(this);
    m_spinnerTimer->setInterval(90);
    connect(m_spinnerTimer, &QTimer::timeout, this, [this]() {
        m_spinnerAngle = (m_spinnerAngle + 30) % 360;
        const QIcon spin = spinnerIcon();
        for (QWidget *view : m_loadingViews) {
            // Audio state wins over the spinner (a muted/audible tab is
            // more important to see than a loading one).
            if (m_audibleViews.contains(view) || m_mutedViews.contains(view))
                continue;
            const int idx = m_stack->indexOf(view);
            if (idx >= 0)
                m_bar->setTabIcon(idx, spin);
        }
    });
}

WebPage *TabWidget::newTab(QWebEngineProfile *profile, const QUrl &url, bool background)
{
    WebView *view = new WebView(this);
    WebPage *page = new WebPage(profile, m_window, view);
    view->setPage(page);
    // Match the page background to the surrounding chrome: Chromium
    // paints the page background before the first composited frame, so a
    // hidden tab being shown would otherwise flash WHITE for a frame —
    // very visible in the dark theme. This is the standard fix and adds
    // no artificial delay; the page is never reloaded by switching.
    page->setBackgroundColor(Theme::webBackground());

    const int index = m_stack->addWidget(view);
    m_bar->addTab(QString());
    attachCloseButton(index);
    if (!background)
        setCurrentIndex(index);   // bar -> stack -> currentChanged

    connect(view, &QWebEngineView::urlChanged, this, [this, view](const QUrl &url) {
        const int idx = m_stack->indexOf(view);
        if (idx >= 0) {
            m_bar->setTabToolTip(idx, url.toString());
            if (m_bar->tabIcon(idx).isNull())
                m_bar->setTabIcon(idx, iconForUrl(url));
        }
        if (m_window && view == currentWebView())
            m_window->onCurrentTabChanged();
    });
    connect(view, &QWebEngineView::titleChanged, this, [this, view](const QString &title) {
        const int idx = m_stack->indexOf(view);
        if (idx >= 0)
            m_bar->setTabText(idx, displayTitle(view->page()->url(), title));
        if (m_window && view == currentWebView())
            m_window->updateWindowTitle();
    });
    connect(view, &QWebEngineView::iconChanged, this, [this, view](const QIcon &icon) {
        const int idx = m_stack->indexOf(view);
        if (idx >= 0 && !icon.isNull()) {
            m_lastIcons.insert(view, icon);
            m_bar->setTabIcon(idx, icon);
        }
        // Feed the local favicon cache used by the new-tab Top Sites —
        // but ONLY from the regular profile: a private session must
        // never leave traces of visited hosts on disk.
        if (m_window && view->page() && !view->page()->profile()->isOffTheRecord()) {
            if (FaviconStore *favicons = m_window->app()->favicons())
                favicons->capture(icon, view->page()->url());
        }
    });
    connect(view, &WebView::zoomChanged, m_window, &BrowserWindow::updateZoomIndicator);

    // Per-tab loading spinner + audio indicators.
    connect(view, &QWebEngineView::loadStarted, this, [this, view]() {
        m_loadingViews.insert(view);
        refreshTabIcon(view);
        if (!m_spinnerTimer->isActive())
            m_spinnerTimer->start();
        if (m_window && view == currentWebView())
            m_window->onLoadingStarted();
    });
    connect(view, &QWebEngineView::loadFinished, this, [this, view](bool ok) {
        m_loadingViews.remove(view);
        if (m_loadingViews.isEmpty())
            m_spinnerTimer->stop();
        refreshTabIcon(view);
        const int idx = m_stack->indexOf(view);
        if (!ok && idx >= 0) {
            // FAILED navigation: Chromium can leave the PREVIOUS page's
            // <title> behind (titleChanged never fires for the error
            // document). A stale title next to the old content is exactly
            // the "title says 7-Zip, viewport shows New Tab" mismatch:
            // drop it so the tab label always matches the visible
            // document (host / URL until a real title arrives).
            m_bar->setTabText(idx, displayTitle(view->page()->url(), QString()));
        }
        if (m_window && view == currentWebView()) {
            m_window->onLoadProgress(100);
            m_window->onCurrentTabChanged(); // full chrome re-sync (address bar included)
        }
    });
    connect(page, &QWebEnginePage::recentlyAudibleChanged, this, [this, view](bool audible) {
        if (audible)
            m_audibleViews.insert(view);
        else
            m_audibleViews.remove(view);
        refreshTabIcon(view);
    });
    connect(page, &QWebEnginePage::linkHovered, m_window, &BrowserWindow::setLinkPreview);
    connect(page, &WebPage::fullScreenToggled, m_window,
            &BrowserWindow::onFullScreenToggled);
    // Render-process crash handling: offer reload instead of a dead page.
    connect(page, &QWebEnginePage::renderProcessTerminated, view,
            [view](QWebEnginePage::RenderProcessTerminationStatus status, int code) {
                Q_UNUSED(code);
                if (status != QWebEnginePage::NormalTerminationStatus)
                    view->showCrashOverlay();
            });

    const QUrl target = url.isEmpty() ? QUrl(QStringLiteral("nor://newtab")) : url;
    view->load(target);
    m_bar->setTabText(index, displayTitle(target, QString()));
    m_bar->setTabIcon(index, iconForUrl(target));
    emit tabCountChanged();
    return page;
}

QIcon TabWidget::iconForUrl(const QUrl &url) const
{
    // New-tab pages carry the NØR brand mark (like Firefox's logo on its
    // new-tab tabs); every other page shows its real favicon once known.
    if (isNewTabUrl(url) || url.isEmpty())
        return IconProvider::appIcon();
    return QIcon();
}

void TabWidget::closeTab(int index)
{
    if (index < 0 || index >= count())
        return;
    QWidget *w = m_stack->widget(index);
    // The tab's X button must be released explicitly: QTabBar does NOT
    // delete widget buttons when their tab is removed (they stay children
    // of the bar and would leak). Grab it BEFORE removeTab shifts indices.
    QToolButton *closeButton = qobject_cast<QToolButton *>(
        m_bar->tabButton(index, QTabBar::RightSide));

    // Offer the tab for Ctrl+Shift+T before it dies.
    if (auto *view = qobject_cast<WebView *>(w)) {
        if (view->page())
            rememberClosedTab(view->page()->url());
    }

    m_bar->removeTab(index);
    m_stack->removeWidget(w);
    // Drop the closed tab's indicator state.
    m_loadingViews.remove(w);
    m_audibleViews.remove(w);
    m_mutedViews.remove(w);
    m_lastIcons.remove(w);
    if (m_loadingViews.isEmpty())
        m_spinnerTimer->stop();
    if (closeButton)
        closeButton->deleteLater();
    w->deleteLater();
    if (count() == 0) {
        // Last tab: close the WINDOW, not the application — other
        // windows keep running (and the app quits only when the last
        // WINDOW closes, handled in BrowserApplication).
        if (m_window)
            m_window->closeWindow();
    } else {
        emit tabCountChanged();
    }
}

void TabWidget::attachCloseButton(int index)
{
    // A real, branded X on every tab: a flat QToolButton placed in the
    // tab's right slot. Always present (visible on hover and on the
    // active tab — a superset), it uses the shared NØR icon set and the
    // QSS `QToolButton#tabCloseButton` rules for hover/press feedback.
    auto *button = new QToolButton(m_bar);
    button->setObjectName(QStringLiteral("tabCloseButton"));
    button->setIcon(IconProvider::icon(QStringLiteral("close")));
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    button->setToolTip(tr("Close tab (Ctrl+W)"));
    connect(button, &QToolButton::clicked, this, [this, button]() {
        // Resolve the owning tab AT CLICK TIME: the button follows its
        // tab through moves and index shifts.
        for (int i = 0; i < m_bar->count(); ++i) {
            if (m_bar->tabButton(i, QTabBar::RightSide) == button) {
                closeTab(i);
                return;
            }
        }
    });
    m_bar->setTabButton(index, QTabBar::RightSide, button);
}

void TabWidget::rememberClosedTab(const QUrl &url)
{
    // New-tab pages reopen as a plain new tab; drop a leading duplicate
    // of the SAME url so reopening never replays an identical entry.
    const QUrl normalized = url.isValid() && !url.isEmpty() && !isNewTabUrl(url)
                                ? url : QUrl();
    if (!m_recentlyClosed.isEmpty() && m_recentlyClosed.first() == normalized)
        return;
    m_recentlyClosed.prepend(normalized);
    while (m_recentlyClosed.size() > 10)
        m_recentlyClosed.removeLast();
}

void TabWidget::reopenClosedTab()
{
    if (m_recentlyClosed.isEmpty() || !m_window)
        return;
    const QUrl url = m_recentlyClosed.takeFirst();
    m_window->openInNewForegroundTab(isNewTabUrl(url) ? QUrl() : url);
}

// ---------------------------------------------------- tab icon feedback --

void TabWidget::refreshTabIcon(QWidget *view)
{
    const int idx = m_stack->indexOf(view);
    if (idx < 0)
        return;
    if (m_mutedViews.contains(view)) {
        m_bar->setTabIcon(idx, audioIcon(true));
    } else if (m_audibleViews.contains(view)) {
        m_bar->setTabIcon(idx, audioIcon(false));
    } else if (m_loadingViews.contains(view)) {
        m_bar->setTabIcon(idx, spinnerIcon());
    } else {
        auto *viewWidget = qobject_cast<WebView *>(view);
        m_bar->setTabIcon(idx, m_lastIcons.value(
            view, viewWidget ? iconForUrl(viewWidget->page()->url()) : QIcon()));
    }
}

QIcon TabWidget::spinnerIcon() const
{
    // A quiet rotating arc, drawn in the theme's icon color (16px canvas
    // like every tab icon, regenerated per tick — a handful of QPainter
    // calls, nothing measurable).
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor base = Theme::palette().icon;
    QColor tip = Theme::palette().iconActive;
    QPen pen(base, 3.4);
    pen.setCapStyle(Qt::RoundCap);
    p.setPen(pen);
    QRectF rect(5.5, 5.5, 21, 21);
    p.drawArc(rect, 30 * 16, 300 * 16);       // 300-degree open ring
    pen.setColor(tip);
    p.setPen(pen);
    p.drawArc(rect, 0 * 16, 40 * 16);         // bright head at the angle
    p.end();
    QTransform t;
    t.rotate(m_spinnerAngle);
    return QIcon(pm.transformed(t, Qt::SmoothTransformation));
}

QIcon TabWidget::audioIcon(bool muted) const
{
    // Speaker glyph; muted adds the strike-through (Firefox-style).
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor color = muted ? Theme::palette().textMuted : Theme::palette().iconActive;
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    QPainterPath speaker;
    speaker.moveTo(6, 13);
    speaker.lineTo(11, 13);
    speaker.lineTo(17, 7.5);
    speaker.lineTo(17, 24.5);
    speaker.lineTo(11, 19);
    speaker.lineTo(6, 19);
    speaker.closeSubpath();
    p.drawPath(speaker);
    if (!muted) {
        QPen pen(color, 2.4);
        pen.setCapStyle(Qt::RoundCap);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(19, 10.5, 10, 11), -55 * 16, 110 * 16);
        p.drawArc(QRectF(22.5, 7.5, 13, 17), -55 * 16, 110 * 16);
    } else {
        QPen pen(color, 2.6);
        pen.setCapStyle(Qt::RoundCap);
        p.setPen(pen);
        p.drawLine(QPointF(20, 11), QPointF(29, 21));
        p.drawLine(QPointF(29, 11), QPointF(20, 21));
    }
    p.end();
    return QIcon(pm);
}

void TabWidget::closeCurrentTab()
{
    closeTab(currentIndex());
}

int TabWidget::count() const
{
    return m_stack->count();
}

int TabWidget::currentIndex() const
{
    return m_bar->currentIndex();
}

void TabWidget::setCurrentIndex(int index)
{
    m_bar->setCurrentIndex(index);
    m_stack->setCurrentIndex(index);
}

WebView *TabWidget::currentWebView() const
{
    return qobject_cast<WebView *>(m_stack->currentWidget());
}

WebView *TabWidget::viewAt(int index) const
{
    return qobject_cast<WebView *>(m_stack->widget(index));
}

QString TabWidget::displayTitle(const QUrl &url, const QString &title)
{
    if (isNewTabUrl(url) || (url.isEmpty() && title.isEmpty()))
        return QCoreApplication::translate("TabWidget", "New Tab");
    if (!title.isEmpty())
        return title;
    const QString host = url.host();
    return host.isEmpty() ? url.toString() : host;
}

void TabWidget::duplicateTab(int index)
{
    WebView *view = viewAt(index);
    if (!view || !m_window)
        return;
    m_window->openInNewForegroundTab(view->page()->url());
}

void TabWidget::showTabContextMenu(const QPoint &pos)
{
    const int index = m_bar->tabAt(pos);
    if (index < 0 || !m_window)
        return;
    WebView *view = viewAt(index);

    QMenu menu(this);
    QAction *duplicate = menu.addAction(tr("Duplicate tab"));
    QAction *copyUrl = menu.addAction(tr("Copy link address"));
    // Mute control: shown for every tab (audio can start any time), the
    // label reflects the current state.
    QAction *mute = nullptr;
    if (view && view->page()) {
        mute = menu.addAction(view->page()->isAudioMuted() ? tr("Unmute tab")
                                                           : tr("Mute tab"));
    }
    menu.addSeparator();
    QAction *closeOthers = menu.addAction(tr("Close other tabs"));
    QAction *closeRight = menu.addAction(tr("Close tabs to the right"));
    menu.addSeparator();
    QAction *close = menu.addAction(tr("Close tab"));

    QAction *chosen = menu.exec(m_bar->mapToGlobal(pos));
    if (!chosen)
        return;
    if (chosen == duplicate) {
        duplicateTab(index);
    } else if (chosen == copyUrl && view) {
        QApplication::clipboard()->setText(view->page()->url().toString());
    } else if (mute && chosen == mute && view && view->page()) {
        const bool nowMuted = !view->page()->isAudioMuted();
        view->page()->setAudioMuted(nowMuted);
        if (nowMuted)
            m_mutedViews.insert(view);
        else
            m_mutedViews.remove(view);
        refreshTabIcon(view);
    } else if (chosen == closeOthers) {
        QWidget *clicked = m_stack->widget(index);
        const int total = count();
        for (int i = total - 1; i >= 0; --i)
            if (m_stack->widget(i) != clicked)
                closeTab(i);
    } else if (chosen == closeRight) {
        for (int i = count() - 1; i > index; --i)
            closeTab(i);
    } else if (chosen == close) {
        closeTab(index);
    }
}

void TabWidget::retranslateUi()
{
    m_newTabButton->setToolTip(tr("New tab (Ctrl+T)"));
    for (int i = 0; i < count(); ++i) {
        if (QToolButton *button = qobject_cast<QToolButton *>(
                m_bar->tabButton(i, QTabBar::RightSide)))
            button->setToolTip(tr("Close tab (Ctrl+W)"));
        WebView *view = viewAt(i);
        if (view)
            m_bar->setTabText(i, displayTitle(view->page()->url(), view->page()->title()));
    }
}
