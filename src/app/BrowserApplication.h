// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QObject>
#include <QPointer>
#include <QUrl>

#include <ui/UiContext.h>

class AdBlockClient;
class AppConfig;
class BackgroundStore;
class BookmarkStore;
class BrowserWindow;
class DownloadManager;
class FaviconStore;
class FilterListManager;
class FingerprintShield;
class HistoryStore;
class LanguageManager;
class ProfileManager;
class SearchEngines;
class TopSitesStore;
class TranslationService;
namespace SafeBrowsing {
class DomainListManager;
class SafeBrowsingEngine;
}

// Application orchestrator: owns every service and every window.
//
// Deletion order (critical for WebEngine safety):
//   1. all windows (which deletes all pages/views)
//   2. ProfileManager (which deletes profiles, interceptors, handlers)
//   3. remaining services as plain QObject children
class BrowserApplication : public QObject
{
    Q_OBJECT
public:
    explicit BrowserApplication(QObject *parent = nullptr);
    ~BrowserApplication() override;

    bool initialize(const QUrl &startUrl = QUrl(), bool privateWindow = false);

    // ---- smoke-test entry points (used by --smoke*, see main.cpp) -------
    int runSmokeNavigation(const QString &baseUrl, const QString &screenshotPath);
    int runSmokePrivate(const QString &baseUrl);
    int runSmokeHttps(const QUrl &url);
    int runSmokeLanguage(const QString &screenshotDir);
    int runSmokeDownload(const QString &baseUrl);
    int runSmokeCosmetic(const QString &baseUrl);
    int runSmokeTlsBad(const QUrl &tlsUrl, const QUrl &goodUrl);
    // End-to-end network blocking: real EasyList/EasyPrivacy + local rules,
    // engine-level decisions AND interceptor-level blocking on a live page.
    int runSmokeBlocking(const QString &baseUrl, const QString &easyListPath,
                         const QString &easyPrivacyPath);
    // Privacy hardening: DNT/GPC headers, unified User-Agent, third-party
    // cookie blocking (with first-party cookie control), live toggling.
    int runSmokePrivacy(const QString &baseUrl);
    // Fingerprint shielding end-to-end: canvas readback determinism +
    // noise (getImageData AND toDataURL), WebGL debug-renderer masking
    // with WebGL left enabled, readPixels noise with tiny-read exactness,
    // tainted-canvas error preservation, WebAudio farbling (bounded
    // factor + render determinism), navigator hardware-hint clamping,
    // local-font default-deny, per-site and private-window key
    // separation, and live enable/disable without restart.
    int runSmokeFingerprint(const QString &baseUrl);
    // Phase 4 end-to-end: launched by the runner with the disable-WebGL 2
    // setting pre-seeded (the flag is decided at engine start). Asserts
    // WebGL 1 still works while WebGL 2 is gone.
    int runSmokeWebgl2(const QString &baseUrl);
    // Translation end-to-end against the local LibreTranslate mock: refuse
    // without a configured service, full-page translation, translate="no"
    // respected, title translation, restore, RTL handling, metadata-only
    // history.
    int runSmokeTranslation(const QString &baseUrl);
    // Top Sites end-to-end: new-user empty state, seeded history ranking,
    // pin/unpin/remove/edit through the real page, private-window
    // isolation, clear-history behaviour, viewport use (no status bar)
    // and tab-switch background. Saves screenshots into <dir>.
    int runSmokeTopSites(const QString &baseUrl, const QString &screenshotDir);
    // Chrome/appearance matrix at 1366x768: new tab, web page, Shorts-style
    // page, many tabs, tab context menu, settings/downloads/bookmarks
    // dialogs, fullscreen, AR/FR, resize, private window. Used to capture
    // comparable BEFORE/AFTER shots of UI redesigns. Neutral instrumentation.
    int runSmokeChrome(const QString &screenshotDir);
    // New Tab experience matrix: default background, light background,
    // busy-detail background, custom imported image, blur on/off, search
    // focus/typing, customization panel, AR/FR/EN, 1366x768. Saves
    // screenshots into <dir>.
    int runSmokeNewTab(const QString &screenshotDir);
    // Polish showcase matrix: SEEDED history + favicons so real tiles
    // render over every background family, with the no-duplicate
    // guarantee, open suggestion dropdown, customize panel, solid mode,
    // AR/FR/EN at 1366x768. Saves screenshots into <dir>.
    int runSmokeShowcase(const QString &screenshotDir);
    // Tab management end-to-end: real X-button clicks, middle-click close,
    // Ctrl+T / Ctrl+W / Ctrl+Shift+T over real key events, neighbor
    // selection, last-tab window close (app survives), close-button
    // lifetime under churn, and a clean JavaScript console on nor://newtab.
    int runSmokeTabs(const QString &baseUrl);
    // JavaScript console end-to-end: the legacy-jQuery fixture's site-side
    // errors ($.isArray / .selectmenu) must be SURFACED while its native
    // controls keep working, and nor://newtab must stay error-free.
    int runSmokeConsole(const QString &baseUrl);
    // Restart persistence: launched TWICE by the runner (phase "seed" then
    // "verify") against the same profile home — a pinned shortcut and a
    // background applied through the real page must survive the restart.
    int runSmokePersist(const QString &phase);
    // Safe Browsing end-to-end: direct navigation, link click, redirect,
    // popup/new tab, iframe hard-block, whitelist, disabled passthrough,
    // private window, blocked-page buttons (Back/Home) and statistics —
    // against a deterministic custom rule for the IANA-reserved test
    // host "blocked.example.org". Saves a blocked-page screenshot into
    // <screenshotDir> when non-empty.
    int runSmokeSafeBrowsing(const QString &baseUrl, const QString &screenshotDir);

    // ---- window management -------------------------------------------------
    BrowserWindow *createWindow(bool privateMode = false, const QUrl &startUrl = QUrl());
    QList<BrowserWindow *> windows() const;
    int privateWindowCount() const;

    // ---- service accessors ---------------------------------------------------
    AppConfig *config() const { return m_config; }
    LanguageManager *languages() const { return m_languages; }
    SearchEngines *searchEngines() const { return m_search; }
    BookmarkStore *bookmarks() const { return m_bookmarks; }
    HistoryStore *history() const { return m_history; }
    TopSitesStore *topSites() const { return m_topSites; }
    FaviconStore *favicons() const { return m_favicons; }
    BackgroundStore *backgrounds() const { return m_backgrounds; }
    DownloadManager *downloads() const { return m_downloads; }
    AdBlockClient *adBlock() const { return m_adBlock; }
    FingerprintShield *fingerprintShield() const { return m_fingerprintShield; }
    FilterListManager *filterLists() const { return m_filterLists; }
    ProfileManager *profiles() const { return m_profiles; }
    TranslationService *translations() const { return m_translations; }
    // Safe Browsing (website-category blocking): the matcher facade both
    // the request interceptor and the page navigation gate consult, and
    // the SQLite-backed list manager behind it.
    SafeBrowsing::SafeBrowsingEngine *safeBrowsing() const { return m_safeBrowsing; }
    SafeBrowsing::DomainListManager *safeBrowsingLists() const
    {
        return m_safeBrowsingLists;
    }

    // Service bundle handed to UI components (constructor injection —
    // see docs/ARCHITECTURE.md §3). Filled once in createServices(); the
    // window layer augments engineUserAgent when it opens a dialog.
    const UiContext &uiContext() const { return m_uiContext; }

    void retranslateUi();       // called after a language switch

private slots:
    void onWindowDestroyed();
    void onLanguageChanged(const QString &code);
    void onSettingsChanged();

private:
    void createServices();
    void connectServices();
    // URL templates of all configured search engines (see createServices:
    // their result pages are excluded from derived Top-Sites tiles).
    QStringList searchEngineUrlTemplates() const;

    AppConfig *m_config = nullptr;
    LanguageManager *m_languages = nullptr;
    SearchEngines *m_search = nullptr;
    BookmarkStore *m_bookmarks = nullptr;
    HistoryStore *m_history = nullptr;
    TopSitesStore *m_topSites = nullptr;
    FaviconStore *m_favicons = nullptr;
    BackgroundStore *m_backgrounds = nullptr;
    DownloadManager *m_downloads = nullptr;
    AdBlockClient *m_adBlock = nullptr;
    FingerprintShield *m_fingerprintShield = nullptr;
    FilterListManager *m_filterLists = nullptr;
    TranslationService *m_translations = nullptr;
    SafeBrowsing::DomainListManager *m_safeBrowsingLists = nullptr;
    SafeBrowsing::SafeBrowsingEngine *m_safeBrowsing = nullptr;
    ProfileManager *m_profiles = nullptr; // manually deleted in ~dtor

    QList<QPointer<BrowserWindow>> m_windows;

    UiContext m_uiContext;
};
