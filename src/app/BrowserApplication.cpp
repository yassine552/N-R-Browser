// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
//
// BrowserApplication — application orchestration (service creation,
// window management, settings/language plumbing). The --smoke* E2E
// harness methods of the same class live in BrowserApplicationSmoke.cpp
// so that harness changes never recompile the orchestrator (and vice
// versa). Pure implementation-file split: the class API is unchanged.
#include <app/BrowserApplication.h>
#include <core/TranslationService.h>

#include <adblock/AdBlockClient.h>
#include <app/AddressBar.h>
#include <core/AppConfig.h>
#include <core/BackgroundStore.h>
#include <data/BookmarkStore.h>
#include <app/BrowserWindow.h>
#include <downloads/DownloadManager.h>
#include <data/FaviconStore.h>
#include <adblock/FilterListManager.h>
#include <adblock/FilterRule.h>
#include <privacy/FingerprintShield.h>
#include <data/HistoryStore.h>
#include <core/LanguageManager.h>
#include <engine/PageTranslator.h>
#include <core/Paths.h>
#include <engine/ProfileManager.h>
#include <safebrowsing/DomainListManager.h>
#include <safebrowsing/SafeBrowsingEngine.h>
#include <core/SearchEngines.h>
#include <app/TabWidget.h>
#include <data/TopSitesStore.h>
#include <app/WebPage.h>
#include <app/WebView.h>
#include <ui/BookmarksDialog.h>
#include <ui/DownloadsDialog.h>
#include <ui/SettingsDialog.h>

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QColor>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QPixmap>
#include <QJsonDocument>
#include <QListWidget>
#include <QJsonObject>
#include <QJsonValue>
#include <QMouseEvent>
#include <QStatusBar>
#include <QTest>
#include <QTabBar>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QWebEngineScriptCollection>

#include <cmath>

#include <ui/Theme.h>

using namespace std::chrono_literals;

BrowserApplication::BrowserApplication(QObject *parent)
    : QObject(parent)
{
    createServices();
    connectServices();
}

BrowserApplication::~BrowserApplication()
{
    // 1) windows first: destroys all pages/views.
    for (QPointer<BrowserWindow> &w : m_windows) {
        if (w) {
            w->disconnect(this);
            delete w.data();
        }
    }
    m_windows.clear();
    // 2) Persist pending Safe Browsing statistics NOW, while every
    //    service the write cascades through is still alive: the flush
    //    goes through AppConfig::changed, which re-enters
    //    onSettingsChanged() and the engine's own refreshPolicy() —
    //    both must see a fully intact application. (With the counters
    //    flushed here, the engine destructor's own flush below is a
    //    guarded no-op and never writes settings mid-destruction.)
    if (m_safeBrowsing)
        m_safeBrowsing->flushStats();
    // 3) profiles next: interceptors and scheme handlers die with them.
    delete m_profiles;
    m_profiles = nullptr;
    // 4) Safe Browsing services. Their deletion order is deterministic:
    //    the engine first (its destructor no longer persists anything —
    //    see step 2; the settings connection is severed as well so no
    //    queued refresh can land on a half-destroyed object), then the
    //    list manager (joins its worker thread).
    if (m_safeBrowsing) {
        if (m_config)
            m_config->disconnect(m_safeBrowsing);
        delete m_safeBrowsing;
        m_safeBrowsing = nullptr;
    }
    if (m_safeBrowsingLists) {
        delete m_safeBrowsingLists;
        m_safeBrowsingLists = nullptr;
    }
    // 5) remaining services are QObject children of this object and are
    //    deleted automatically afterwards.
}

void BrowserApplication::createServices()
{
    m_config = new AppConfig(this);
    m_languages = new LanguageManager(*m_config, this);
    m_search = new SearchEngines(*m_config, this);
    m_bookmarks = new BookmarkStore(Paths::bookmarksDbPath(), this);
    m_history = new HistoryStore(Paths::historyDbPath(), this);
    m_topSites = new TopSitesStore(m_history, Paths::topSitesStatePath(), this);
    // "Base shortcuts on browsing history" (Settings > Appearance): when
    // off, only pinned shortcuts appear — nothing is derived from history.
    m_topSites->setIncludeHistory(m_config->newTabTopSitesFromHistory());
    m_topSites->setManualOrderEnabled(m_config->newTabTopSitesManualOrder());
    // Search-engine result pages must never become "Top Sites": their
    // titles ("x at DuckDuckGo") are queries, not destinations, and they
    // outrank everything a user actually MEANT to visit. Pattern-based
    // match (see TopSitesStore), refreshed when engines are edited.
    m_topSites->setEngineUrlTemplates(searchEngineUrlTemplates());
    m_favicons = new FaviconStore(Paths::faviconsDir(), this);
    m_backgrounds = new BackgroundStore(Paths::backgroundsDir(), this);
    m_downloads = new DownloadManager(*m_config, this);
    m_adBlock = new AdBlockClient(*m_config, this);
    // Translation client for the user-configured LibreTranslate-compatible
    // service. Created unconditionally (cheap, no network until used).
    m_translations = new TranslationService(m_config, this);
    // Canvas/WebGL fingerprint shielding: per-session seeds, per-site
    // keys, script generation (see FingerprintShield).
    m_fingerprintShield = new FingerprintShield(this);
    FingerprintShield::Options fpOptions;
    fpOptions.canvasReadback = m_config->canvasReadbackProtection();
    fpOptions.webgl = m_config->webglFingerprintProtection();
    fpOptions.audio = m_config->audioFingerprintProtection();
    fpOptions.navigatorClamp = m_config->navigatorClampProtection();
    m_fingerprintShield->setOptions(fpOptions);
    m_filterLists = new FilterListManager(*m_config, *m_adBlock, this);
    // Cached lists + serialized engine when inputs are unchanged;
    // otherwise parse from the list files (see FilterListManager).
    m_filterLists->initialize();
    // Safe Browsing: SQLite-backed category lists + the thread-safe
    // matcher facade. Created unconditionally and OFF the startup path:
    // seeding/index building runs on the list manager's worker thread,
    // so a slow disk can never stall the first window.
    m_safeBrowsingLists = new SafeBrowsing::DomainListManager(*m_config, this);
    m_safeBrowsing = new SafeBrowsing::SafeBrowsingEngine(*m_config,
                                                          *m_safeBrowsingLists,
                                                          this);
    m_safeBrowsingLists->initialize();
    m_profiles = new ProfileManager(*m_config, *m_adBlock, *m_downloads, m_history, m_search,
                                    m_topSites, m_favicons, m_backgrounds,
                                    m_safeBrowsing,
                                    nullptr /* deleted manually, see dtor */);

    // Publish the service bundle the UI layer receives (constructor
    // injection — see docs/ARCHITECTURE.md §3). engineUserAgent is
    // filled in by the window layer when a dialog is opened.
    m_uiContext.config = m_config;
    m_uiContext.languages = m_languages;
    m_uiContext.search = m_search;
    m_uiContext.bookmarks = m_bookmarks;
    m_uiContext.history = m_history;
    m_uiContext.topSites = m_topSites;
    m_uiContext.favicons = m_favicons;
    m_uiContext.backgrounds = m_backgrounds;
    m_uiContext.downloads = m_downloads;
    m_uiContext.adBlock = m_adBlock;
    m_uiContext.filterLists = m_filterLists;
    m_uiContext.translations = m_translations;
    m_uiContext.safeBrowsingLists = m_safeBrowsingLists;
    m_uiContext.safeBrowsing = m_safeBrowsing;
}

void BrowserApplication::connectServices()
{
    connect(m_config, &AppConfig::changed, this, &BrowserApplication::onSettingsChanged);
    connect(m_languages, &LanguageManager::languageChanged,
            this, &BrowserApplication::onLanguageChanged);
    // Whenever the engine is rebuilt (settings dialog reload, filter-list
    // update), refresh the serialized startup cache.
    connect(m_adBlock, &AdBlockClient::rulesChanged,
            m_filterLists, &FilterListManager::saveEngineCache);
    // Engine list changed (added/edited/removed in Settings): refresh the
    // search-pattern exclusion set the Top-Sites ranking uses.
    connect(m_search, &SearchEngines::enginesChanged, this, [this]() {
        m_topSites->setEngineUrlTemplates(searchEngineUrlTemplates());
    });
    connect(m_config, &AppConfig::newTabCustomizationChanged, this, [this]() {
        m_topSites->setIncludeHistory(m_config->newTabTopSitesFromHistory());
        m_topSites->setManualOrderEnabled(m_config->newTabTopSitesManualOrder());
    });
    // Safe Browsing: the master/category toggles, custom rules and the
    // whitelist are policy — the engine re-snapshots them (thread-safe for
    // the IO thread) and re-publishes on every settings change.
    connect(m_config, &AppConfig::changed,
            m_safeBrowsing, &SafeBrowsing::SafeBrowsingEngine::refreshPolicy);
}

QStringList BrowserApplication::searchEngineUrlTemplates() const
{
    // URL templates of every configured engine. The default engine is
    // always present even if the stored list somehow misses it.
    QStringList templates;
    auto addEngine = [&templates](const SearchEngine &e) {
        if (e.isValid() && !templates.contains(e.urlTemplate))
            templates.append(e.urlTemplate);
    };
    if (m_search) {
        addEngine(m_search->defaultEngine());
        for (const SearchEngine &e : m_search->engines())
            addEngine(e);
    }
    return templates;
}

bool BrowserApplication::initialize(const QUrl &startUrl, bool privateWindow)
{
    m_languages->initialize();
    // Startup behavior (Settings > General): with no URL on the command
    // line, "homepage" opens the configured home page instead of the
    // New Tab page. A CLI URL always wins.
    QUrl initialUrl = startUrl;
    if (initialUrl.isEmpty() && m_config
        && m_config->startBehavior() == QLatin1String("homepage")) {
        const QString home = m_config->homePage();
        const QUrl parsed = QUrl::fromUserInput(home);
        if (parsed.isValid() && !parsed.toString().isEmpty())
            initialUrl = parsed;
    }
    BrowserWindow *window = createWindow(privateWindow, initialUrl);
    if (!window)
        return false;
    // Kick off filter-list updates shortly after the first window is up:
    // downloads are asynchronous and never block startup; when they land
    // the engine is rebuilt in the background. Safe Browsing list updates
    // follow the same never-blocking model (updateAll() additionally
    // respects the auto-update toggle and the minimum check interval) —
    // deliberately STAGGERED so the two update storms never saturate the
    // network/CPU of a 2-core machine at the same instant.
    QTimer::singleShot(1500, this, [this]() {
        m_filterLists->updateAll();
    });
    QTimer::singleShot(5000, this, [this]() {
        m_safeBrowsingLists->updateAll();
    });
    return true;
}

BrowserWindow *BrowserApplication::createWindow(bool privateMode, const QUrl &startUrl)
{
    QWebEngineProfile *profile = privateMode ? m_profiles->acquirePrivateProfile()
                                             : m_profiles->regularProfile();
    if (!profile)
        return nullptr;
    BrowserWindow *window = new BrowserWindow(this, privateMode);
    m_windows.append(window);
    // Experimental letterboxing mode applies from the first show.
    window->setLetterboxing(m_config->letterboxingEnabled());
    window->newInitialTab(startUrl);
    window->show();

    // Lifetime tracking via the window's own destructor signal.
    connect(window, &BrowserWindow::windowGone, this,
            [this, window, privateMode](bool wasPrivate) {
                m_windows.removeAll(window);
                if (wasPrivate && privateWindowCount() == 0)
                    m_profiles->privateSessionEnded();
                if (m_windows.isEmpty())
                    QApplication::quit();
            });
    return window;
}

QList<BrowserWindow *> BrowserApplication::windows() const
{
    QList<BrowserWindow *> result;
    for (const QPointer<BrowserWindow> &w : m_windows)
        if (w)
            result.append(w.data());
    return result;
}

int BrowserApplication::privateWindowCount() const
{
    int n = 0;
    for (const QPointer<BrowserWindow> &w : m_windows)
        if (w && w->isPrivate())
            ++n;
    return n;
}

void BrowserApplication::onWindowDestroyed()
{
    m_windows.removeAll(nullptr);
}

void BrowserApplication::onLanguageChanged(const QString &code)
{
    Q_UNUSED(code);
    retranslateUi();
}

void BrowserApplication::onSettingsChanged()
{
    // Engine toggle / allowlist snapshot (thread-safe for the IO thread).
    m_adBlock->refreshConfigCache();
    m_profiles->applyWebAttributes();

    // Fingerprint shield: refresh the option snapshot and re-assert the
    // script on every live page. The script is site-independent (per-site
    // keys are derived inside it at runtime), so this is a cheap no-op
    // when the registered script is already current. Already-created
    // documents keep whatever wrappers they got at document creation; the
    // refreshed script governs the next navigation (and removal takes
    // effect for pages that have not navigated since).
    FingerprintShield::Options fpOptions;
    fpOptions.canvasReadback = m_config->canvasReadbackProtection();
    fpOptions.webgl = m_config->webglFingerprintProtection();
    fpOptions.audio = m_config->audioFingerprintProtection();
    fpOptions.navigatorClamp = m_config->navigatorClampProtection();
    m_fingerprintShield->setOptions(fpOptions);
    for (const QPointer<BrowserWindow> &w : m_windows) {
        if (!w)
            continue;
        w->setLetterboxing(m_config->letterboxingEnabled());
        const QList<WebPage *> pages = w->findChildren<WebPage *>();
        for (WebPage *page : pages)
            page->applyFingerprintShield();
    }
}

void BrowserApplication::retranslateUi()
{
    for (const QPointer<BrowserWindow> &w : m_windows)
        if (w)
            w->retranslateUi();
}
