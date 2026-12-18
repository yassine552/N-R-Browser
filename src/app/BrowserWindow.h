// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QIcon>
#include <QMainWindow>
#include <QPointer>
#include <QTabWidget>
#include <QWebEngineProfile>

class AddressBar;
class BrowserApplication;
class DownloadManager;
class FindBar;
class HistoryStore;
class QLabel;
class QMenu;
class QProgressBar;
class QScreen;
class QToolButton;
class QSpacerItem;
class SelectionTranslationPopup;
class TabWidget;
class TranslationBar;
class UpdateDialog;
class WebPage;
class WebView;
class QWidget;

// Below these sizes a saved/restored window geometry is treated as corrupt
// (e.g. saved before the first layout pass) and replaced by the default.
constexpr int MinimumSaneWidth = 600;
constexpr int MinimumSaneHeight = 400;

// The main browser window: menus, navigation toolbar, address bar,
// bookmarks bar, tab container, find bar, status indicators.
class BrowserWindow : public QMainWindow
{
    Q_OBJECT
public:
    BrowserWindow(BrowserApplication *app, bool privateMode, QWidget *parent = nullptr);
    ~BrowserWindow() override;

    bool isPrivate() const { return m_private; }
    BrowserApplication *app() const { return m_app; }

signals:
    // Emitted from ~BrowserWindow() while members are still valid, so the
    // application can release the private profile at the right moment
    // (QObject::destroyed fires too late for member access).
    void windowGone(bool wasPrivate);

public:
    void newInitialTab(const QUrl &url = QUrl());
    WebPage *openInNewForegroundTab(const QUrl &url);
    WebPage *openInNewBackgroundTab(const QUrl &url);
    WebPage *openInNewWindow(const QUrl &url = QUrl());

    void closeCurrentTab();
    void closeWindow();
    int tabCount() const;
    WebView *currentView() const;
    TabWidget *tabWidget() const { return m_tabs; }
    AddressBar *addressBar() const { return m_address; }   // smoke probes

    // Used by WebPage (permissions + history recording).
    QString storedPermission(const QString &origin, const QString &feature) const;
    void storePermission(const QString &origin, const QString &feature, const QString &value);
    HistoryStore *historyStore() const;

    // Called by TabWidget / pages.
    void onCurrentTabChanged();
    void updateWindowTitle();
    void updateZoomIndicator(qreal factor);
    void onLoadProgress(int progress);
    void onLoadingStarted();
    void onFullScreenToggled(bool on);
    void setLinkPreview(const QString &url);

    // ---- translation (full-page + selection) -----------------------------
    // Translates the current page into targetCode ("" = default target).
    // Called from the toolbar menu, the page context menu and the
    // translation bar — never automatically.
    void translateCurrentPage(const QString &targetCode = QString());
    // Restores the current page's original text (no network).
    void restoreCurrentPageTranslation();
    // Shows the selection-translation popup for `text` near globalPos.
    void translateSelectionAt(const QString &text, const QPoint &globalPos);

    // Experimental privacy mode (Settings > Privacy, off by default):
    // pad the page viewport so its size snaps to 200x100 buckets (the
    // Tor Browser technique, implemented as pure application layout —
    // no engine access needed). Pages then see one of a small set of
    // viewport sizes instead of a window-unique pair.
    void setLetterboxing(bool on);
    bool letterboxing() const { return m_letterboxing; }

    void retranslateUi();

protected:
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void sanitizeRestoredGeometry();
    void buildUi();
    void buildNavRow();
    void rebuildNavRow();
    void buildBookmarksRow();
    void buildAppMenu();
    void rebuildAppMenuSections();
    void buildTranslateMenu();
    QIcon bookmarkIcon(const QUrl &url);
    void createActions();
    void applyUiSettings();
    void updateChromeBlurRegion();
    void updateLetterboxMargins();
    void refreshBookmarksRowVisibility();
    void navigateCurrent(const QString &text);
    void toggleBookmark();
    void updateStarState();
    void showSettingsDialog();
    void showHistoryDialog();
    void showBookmarksDialog();
    void showDownloadsDialog();
    void showClearDataDialog();
    void showAboutDialog();
    void showUpdateDialog();
    void showShortcutsDialog();
    void openUrlInCurrentTab(const QUrl &url);
    QWebEngineProfile *profileForWindow() const;
    void rebuildBookmarksBar();
    void updateBlockIndicator(int total);
    void updateAddressBarStats();
    void positionLinkPreview();
    void hideLinkPreview();
    // Translation plumbing.
    void attachTranslator(WebPage *page);
    void syncTranslationBar();

    BrowserApplication *m_app;
    bool m_private;
    TabWidget *m_tabs = nullptr;
    AddressBar *m_address = nullptr;
    FindBar *m_findBar = nullptr;
    QProgressBar *m_progress = nullptr;

    // Letterboxing host: wraps the tab stack so the PAGE area can be
    // padded to 200x100 buckets without touching any other chrome row.
    QWidget *m_letterboxHost = nullptr;
    bool m_letterboxing = false;

    // Unified chrome header: [tab strip] [navigation row] [bookmarks row]
    // [translation bar].
    QWidget *m_chromeHeader = nullptr;
    QWidget *m_navRow = nullptr;
    QWidget *m_bookmarksRow = nullptr;
    QToolButton *m_appMenuButton = nullptr;
    QMenu *m_appMenu = nullptr;
    QSpacerItem *m_navSpacerStart = nullptr;
    QSpacerItem *m_navSpacerEnd = nullptr;
    QLabel *m_privateBadge = nullptr;

    // Toolbar customization (Settings > Toolbar): signature of the values
    // currently applied to this window's nav row — on change the row is
    // rebuilt in place without recreating the window.
    QString m_appliedToolbarSignature;

    // Translate toolbar button + its menu (rebuilt on open, like the app
    // menu, so the state always matches the current page).
    QToolButton *m_translateButton = nullptr;
    QMenu *m_translateMenu = nullptr;

    // Full-page translation bar (below the bookmarks row, above the page),
    // the selection-translation popup and the update dialog (both lazily
    // created, window-owned).
    TranslationBar *m_translationBar = nullptr;
    SelectionTranslationPopup *m_selectionPopup = nullptr;
    UpdateDialog *m_updateDialog = nullptr;
    QPointer<WebPage> m_translatorPage; // page whose translator drives the bar

    // There is deliberately NO QStatusBar: it permanently stole ~26px of
    // page height (the YouTube Shorts description bug). Link hover
    // previews moved into a floating overlay that occupies no layout
    // space; the block indicator lives in the address bar; the zoom
    // indicator is a toolbar button.
    QToolButton *m_zoomIndicator = nullptr;  // toolbar: "110%", hidden at 100%
    QLabel *m_linkPreview = nullptr;        // hover overlay, bottom-start

    // actions (the classic menubar is gone: every action lives in the
    // hamburger menu instead, freeing a full row for page content)
    QAction *m_back = nullptr;
    QAction *m_forward = nullptr;
    QAction *m_reload = nullptr;
    QAction *m_stop = nullptr;
    QAction *m_home = nullptr;
    QAction *m_star = nullptr;
    QAction *m_newTab = nullptr;
    QAction *m_closeTab = nullptr;
    QAction *m_reopenTab = nullptr;
    QAction *m_newWindow = nullptr;
    QAction *m_newPrivateWindow = nullptr;
    QAction *m_quit = nullptr;
    QAction *m_find = nullptr;
    QAction *m_zoomIn = nullptr;
    QAction *m_zoomOut = nullptr;
    QAction *m_zoomReset = nullptr;
    QAction *m_fullScreen = nullptr;
    QAction *m_bookmarksBarToggle = nullptr;
    QAction *m_showHistory = nullptr;
    QAction *m_showBookmarks = nullptr;
    QAction *m_showDownloads = nullptr;
    QAction *m_clearData = nullptr;
    QAction *m_settings = nullptr;
    QAction *m_about = nullptr;
    QAction *m_blockingToggle = nullptr;
    QAction *m_dataSaverToggle = nullptr;
    QAction *m_duplicateTab = nullptr;
    QAction *m_translatePage = nullptr;
    QAction *m_translateSelection = nullptr;
    QAction *m_shortcuts = nullptr;
    QAction *m_checkUpdates = nullptr;

    QMenu *m_menuSectionFile = nullptr;
    QMenu *m_menuSectionView = nullptr;
    QMenu *m_menuSectionHistory = nullptr;
    QMenu *m_menuSectionBookmarks = nullptr;
    QMenu *m_menuSectionTools = nullptr;
    QMenu *m_menuSectionHelp = nullptr;

    bool m_loading = false;
    bool m_fullScreenActive = false;
    bool m_geometrySanitized = false;
};
