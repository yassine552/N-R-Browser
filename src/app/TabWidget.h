// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QHash>
#include <QIcon>
#include <QSet>
#include <QTabBar>
#include <QWidget>

class QMouseEvent;

class BrowserWindow;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QTimer;
class WebPage;
class WebView;
class QWebEngineProfile;
// The standalone tab strip used by every window (a QTabBar subclass that
// adds the classic middle-click gestures: closing a tab and opening a new
// one from the empty strip area).
//
// VISUALS: the strip paints a conventional raised active tab and quiet
// inactive tabs. QTabBar owns layout, size hints, drag-moving, scrolling
// and the per-tab close-button widgets.
class TabStrip : public QTabBar
{
    Q_OBJECT
public:
    explicit TabStrip(QWidget *parent = nullptr);

signals:
    // Middle-click on the empty part of the strip: a new tab, like
    // every mainstream desktop browser.
    void newTabFromStripRequested();

protected:
    void mouseReleaseEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void paintTab(QPainter &p, int index);
    int m_hoverIndex = -1;
};

// The tab container of a browser window.
//
// Layout model (matches every modern desktop browser): the TAB STRIP is a
// standalone row widget that the BrowserWindow places at the very top of
// the chrome header; the PAGES live in a QStackedWidget that fills the
// viewport below the header. Splitting the two is what allows the tab row
// to sit ABOVE the navigation row without detaching QTabBar internals.
//
// The public API intentionally mirrors the QTabWidget surface the rest of
// the code used (count/currentIndex/setCurrentIndex/viewAt/tabBar/...).
class TabWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TabWidget(BrowserWindow *window, QWidget *parent = nullptr);

    // The standalone tab strip (owns the QTabBar and the new-tab button).
    // Insert it into the window header; it stays owned by this TabWidget.
    QWidget *tabRow() const { return m_rowHost; }
    QTabBar *tabBar() const { return m_bar; }

    WebPage *newTab(QWebEngineProfile *profile, const QUrl &url,
                    bool background = false);
    void closeTab(int index);
    void closeCurrentTab();
    // Reopens the most recently closed tab of THIS window (Ctrl+Shift+T).
    // Nothing happens when the window has no closed-tab history.
    void reopenClosedTab();

    int count() const;
    int currentIndex() const;
    void setCurrentIndex(int index);

    WebView *currentWebView() const;
    WebView *viewAt(int index) const;

    void retranslateUi();

    static QString displayTitle(const QUrl &url, const QString &title);

signals:
    void currentChanged(int index);
    void tabCountChanged();

private:
    void showTabContextMenu(const QPoint &pos);
    void duplicateTab(int index);
    QIcon iconForUrl(const QUrl &url) const;
    void syncTabOptions(int index);
    // Per-tab visual feedback: a spinner while loading, a speaker glyph
    // while audible (struck through when muted). One shared timer drives
    // every loading tab's spinner.
    void refreshTabIcon(QWidget *view);
    QIcon spinnerIcon() const;
    QIcon audioIcon(bool muted) const;
    // The real per-tab X button (a branded QToolButton widget placed via
    // QTabBar::setTabButton). QTabBar does NOT delete button widgets when
    // their tab is removed, so closeTab() detaches them explicitly.
    void attachCloseButton(int index);
    void rememberClosedTab(const QUrl &url);

    BrowserWindow *m_window = nullptr;
    QWidget *m_rowHost = nullptr;        // the strip shown at the top
    TabStrip *m_bar = nullptr;           // the real strip type (gestures)
    QToolButton *m_newTabButton = nullptr;
    QStackedWidget *m_stack = nullptr;

    // Tab-state tracking for the spinner / audio indicators.
    QTimer *m_spinnerTimer = nullptr;
    int m_spinnerAngle = 0;
    QSet<QWidget *> m_loadingViews;
    QSet<QWidget *> m_audibleViews;
    QSet<QWidget *> m_mutedViews;
    QHash<QWidget *, QIcon> m_lastIcons;

    // Recently closed tabs of this window, most recent first, capped so a
    // "close 20 tabs" burst cannot grow the stack unbounded.
    QList<QUrl> m_recentlyClosed;
};
