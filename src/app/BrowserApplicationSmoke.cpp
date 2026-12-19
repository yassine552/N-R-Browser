// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
//
// BrowserApplication — the --smoke* end-to-end harness (navigation,
// private browsing, downloads, blocking, privacy, fingerprint, top
// sites, translation, chrome matrices). Same class as the orchestrator
// in BrowserApplication.cpp: implementation-file split only, so the
// harness evolves without touching production orchestration code.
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
#include <QComboBox>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QPainter>
#include <QPixmap>
#include <QJsonDocument>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QJsonObject>
#include <QJsonValue>
#include <QMouseEvent>
#include <QStatusBar>
#include <QTest>
#include <QTabBar>
#include <QToolButton>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QWebEngineScriptCollection>

#include <cmath>

#include <ui/Theme.h>

using namespace std::chrono_literals;

#include <safebrowsing/SafeBrowsingEngine.h>

namespace {
// Waits until a view reports loadFinished (or timeout).
bool waitForLoad(WebView *view, int timeoutMs)
{
    bool ok = false;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(view, &QWebEngineView::loadFinished, &loop, [&](bool success) {
        ok = success;
        loop.quit();
    });
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    return ok;
}

// Titles settle shortly AFTER loadFinished; wait for a non-empty title.
void waitForTitle(WebView *view, int timeoutMs)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (view->page()->title().isEmpty() && elapsed.elapsed() < timeoutMs)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
}

void smokeLine(const QString &name, bool pass, const QString &detail = QString())
{
    printf("SMOKE %-28s %s%s%s\n", name.toUtf8().constData(),
           pass ? "PASS" : "FAIL",
           detail.isEmpty() ? "" : "  ",
           detail.toUtf8().constData());
    fflush(stdout);
}
} // namespace

// ---------------------------------------------------------------- smoke ----

int BrowserApplication::runSmokeNavigation(const QString &baseUrl, const QString &screenshotPath)
{
    int pass = 0, fail = 0;
    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/hello")));
    WebView *view = window->currentView();

    const bool first = waitForLoad(view, 20000);
    waitForTitle(view, 5000);
    const QString helloTitle = view->page()->title();
    const bool titleOk = helloTitle.contains(QStringLiteral("NOR Smoke"));
    smokeLine("load/hello", first && titleOk,
              QStringLiteral("title='%1' loadOk=%2").arg(helloTitle).arg(first));
    first && titleOk ? ++pass : ++fail;

    // Second tab with a link page.
    WebPage *page2 = window->openInNewForegroundTab(QUrl(baseUrl + QStringLiteral("/links")));
    WebView *view2 = window->currentView();
    const bool second = waitForLoad(view2, 20000);
    waitForTitle(view2, 5000);
    smokeLine("multi-tab", second && window->tabCount() == 2,
              QStringLiteral("tabs=%1 loadOk=%2 title='%3'")
                  .arg(window->tabCount())
                  .arg(second)
                  .arg(view2->page()->title()));
    second && window->tabCount() == 2 ? ++pass : ++fail;

    // Navigation: forward then back.
    view2->load(QUrl(baseUrl + QStringLiteral("/target")));
    waitForLoad(view2, 20000);
    const QString afterTarget = view2->page()->url().path();
    view2->back();
    waitForLoad(view2, 20000);
    const bool backOk = view2->page()->url().path() == QStringLiteral("/links");
    view2->forward();
    waitForLoad(view2, 20000);
    const bool fwdOk = view2->page()->url().path() == QStringLiteral("/target")
                       && afterTarget == QStringLiteral("/target");
    smokeLine("history/back+forward", backOk && fwdOk);
    backOk && fwdOk ? ++pass : ++fail;

    // Address bar semantics (URL vs search) without navigating.
    const SearchEngine engine = m_search->defaultEngine();
    const bool urlDetect = SearchEngines::looksLikeUrl(QStringLiteral("example.org/page"));
    const bool queryDetect = !SearchEngines::looksLikeUrl(QStringLiteral("nor browser test"));
    const bool intlQuery = QString::fromUtf8(
                                 SearchEngines::urlForQuery(QStringLiteral("متصفح خصوصي"), engine)
                                     .toEncoded())
                                 .contains(QStringLiteral("%D9%85"));
    smokeLine("addressbar/url-vs-search", urlDetect && queryDetect && intlQuery);
    urlDetect && queryDetect && intlQuery ? ++pass : ++fail;

    if (!screenshotPath.isEmpty()) {
        QDir().mkpath(QFileInfo(screenshotPath).absolutePath());
        const bool saved = window->grab().save(screenshotPath);
        smokeLine("screenshot", saved, screenshotPath);
        saved ? ++pass : ++fail;
    }
    Q_UNUSED(page2);

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokePrivate(const QString &baseUrl)
{
    int pass = 0, fail = 0;
    const qint64 historyBefore = m_history->count();

    BrowserWindow *window = createWindow(true, QUrl(baseUrl + QStringLiteral("/hello")));
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);

    QWebEngineProfile *privateProfile = view->page()->profile();
    QWebEngineProfile *regularProfile = m_profiles->regularProfile();
    const bool offRecord = privateProfile->isOffTheRecord();
    const bool regularOk = regularProfile && !regularProfile->isOffTheRecord()
                           && regularProfile != privateProfile;
    smokeLine("private/off-the-record", loaded && offRecord && regularOk);
    loaded && offRecord && regularOk ? ++pass : ++fail;

    // The private page must not land in the history database.
    const qint64 historyAfterLoad = m_history->count();
    smokeLine("private/no-history", historyAfterLoad == historyBefore);
    historyAfterLoad == historyBefore ? ++pass : ++fail;

    // Closing the private session must release the off-record profile.
    window->close(); // saves geometry, hides
    window->deleteLater();
    // Process the deferred deletion deterministically (this also triggers
    // the destroyed() hook that releases the private profile).
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents(QEventLoop::AllEvents, 200);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const bool released = !m_profiles->privateProfileInUse();
    smokeLine("private/profile-released", released,
              QStringLiteral("windows=%1 stillInUse=%2")
                  .arg(m_windows.size())
                  .arg(m_profiles->privateProfileInUse()));
    released ? ++pass : ++fail;

    const qint64 historyAfterClose = m_history->count();
    smokeLine("private/history-unchanged", historyAfterClose == historyBefore);
    historyAfterClose == historyBefore ? ++pass : ++fail;

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeHttps(const QUrl &url)
{
    BrowserWindow *window = createWindow(false, url);
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 30000);
    const QString title = view->page()->title();
    if (loaded) {
        smokeLine("https/load", true,
                  QStringLiteral("title='%1' url=%2").arg(title, view->page()->url().toString()));
        printf("SMOKE RESULT pass=1 fail=0\n");
        fflush(stdout);
        return 0;
    }
    // Distinguish network failure from application failure.
    smokeLine("https/load", false,
              QStringLiteral("network failure or blocked access (title='%1')").arg(title));
    printf("SMOKE RESULT pass=0 fail=1 NETWORK\n");
    fflush(stdout);
    return 2;
}

int BrowserApplication::runSmokeDownload(const QString &baseUrl)
{
    int pass = 0, fail = 0;
    // Isolated destination, auto-accept (no file dialog under Xvfb).
    const QString dlDir = Paths::appDataDir() + QStringLiteral("/smoke-downloads");
    QDir(dlDir).removeRecursively();
    QDir().mkpath(dlDir);
    m_config->setAskWhereToSaveDownloads(false);
    m_config->setDownloadDirectory(dlDir);

    // Chromium does not start downloads without a genuine user gesture
    // (JS .click() does not count), so the smoke test loads the links page
    // and sends real mouse events on the download link.
    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/links")));
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);
    qInfo("smoke-download: pageLoaded=%d", loaded);

    // Ask the page where the link is (async callback stores the center).
    QPointF linkCenter;
    view->page()->runJavaScript(
        QStringLiteral("(function(){try{var e=document.getElementById('dl');"
                       "if(!e) return document.title + ' | no-dl';"
                       "var r=e.getBoundingClientRect();"
                       "return [r.x+r.width/2,r.y+r.height/2];}"
                       "catch(err){return 'ERR ' + err.message;}})()"),
        [&linkCenter](const QVariant &v) {
            qInfo("smoke-download: js result: %s", qPrintable(v.toString()));
            const QVariantList list = v.toList();
            if (list.size() == 2 && list.at(0).toReal() >= 0)
                linkCenter = QPointF(list.at(0).toReal(), list.at(1).toReal());
        });
    QElapsedTimer coordWait;
    coordWait.start();
    while (linkCenter.isNull() && coordWait.elapsed() < 5000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    qInfo("smoke-download: linkCenter=%f,%f", linkCenter.x(), linkCenter.y());

    if (!linkCenter.isNull()) {
        window->activateWindow();
        window->raise();
        view->setFocus();
        QApplication::processEvents(QEventLoop::AllEvents, 100);
        const QPoint pos(qRound(linkCenter.x()), qRound(linkCenter.y()));
        // QTest generates events with valid timestamps; Chromium's gesture
        // recognizer needs them to treat this as a real user click. The
        // actual event target is WebEngine's internal delegate child, which
        // is created asynchronously after the first rendered frame — under
        // software rendering (Xvfb) it can appear well after loadFinished.
        // Clicking the parent view instead loses the gesture, so wait for
        // the delegate child (bounded) before falling back.
        qInfo("smoke-download: windowGeom=%dx%d viewGeom=%dx%d",
              window->width(), window->height(), view->width(), view->height());
        QWidget *target = nullptr;
        QElapsedTimer delegateWait;
        delegateWait.start();
        while (delegateWait.elapsed() < 8000) {
            QWidget *child = view->childAt(pos);
            if (child && child != view) {
                target = child;
                break;
            }
            QApplication::processEvents(QEventLoop::AllEvents, 25);
        }
        if (!target)
            target = view;
        qInfo("smoke-download: delegate ready after %lld ms",
              (long long)delegateWait.elapsed());
        qInfo("smoke-download: clicking %s at view(%d,%d)",
              target->metaObject()->className(), pos.x(), pos.y());
        QTest::mouseClick(target, Qt::LeftButton, Qt::NoModifier, target->mapFrom(view, pos));
        QApplication::processEvents(QEventLoop::AllEvents, 100);
        qInfo("smoke-download: clicked urlAfter=%s",
              qPrintable(view->page()->url().toString()));
    }

    // Wait for the download to appear and finish.
    QElapsedTimer elapsed;
    elapsed.start();
    DownloadItem *item = nullptr;
    while (elapsed.elapsed() < 30000) {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
        if (!m_downloads->items().isEmpty()) {
            item = m_downloads->items().first();
            if (item->state() == DownloadState::Completed
                || item->state() == DownloadState::Cancelled
                || item->state() == DownloadState::Interrupted)
                break;
        }
    }

    const bool hasItem = item != nullptr;
    smokeLine("download/started", hasItem);
    hasItem ? ++pass : ++fail;

    if (item) {
        const bool completed = item->state() == DownloadState::Completed;
        smokeLine("download/completed", completed,
                  QStringLiteral("state=%1").arg(int(item->state())));
        completed ? ++pass : ++fail;

        QFile file(item->filePath());
        const bool contentOk = completed && file.exists()
                               && file.open(QIODevice::ReadOnly)
                               && file.readAll().contains("NOR smoke download payload");
        smokeLine("download/content", contentOk, item->filePath());
        contentOk ? ++pass : ++fail;

        // A second file with the same name must not overwrite: the helper
        // must produce a numbered variant when the first file exists.
        const QString unique = DownloadManager::uniqueFileName(
            dlDir, QStringLiteral("nor-smoke-file.txt"));
        const bool uniqueName = (unique == QStringLiteral("nor-smoke-file.txt"))
                                    ? !QFileInfo::exists(QDir(dlDir).filePath(unique))
                                    : true;
        smokeLine("download/unique-names", uniqueName, unique);
        uniqueName ? ++pass : ++fail;
    }

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeCosmetic(const QString &baseUrl)
{
    int pass = 0, fail = 0;

    // Cosmetic rules for the test host: a URL-specific hide, a generic
    // hide, and an exception that must keep .content visible.
    const QUrl pageUrl(baseUrl + QStringLiteral("/cosmetic"));
    const QString listPath =
        Paths::appDataDir() + QStringLiteral("/smoke-cosmetic-list.txt");
    {
        QFile f(listPath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            printf("SMOKE RESULT pass=0 fail=1 (cannot write cosmetic list)\n");
            fflush(stdout);
            return 1;
        }
        f.write("127.0.0.1##.ad-banner\n"
                "##.generic-ad\n"
                "127.0.0.1##.content-would-be-hidden\n");
    }
    const QStringList previousLists = m_config->customFilterLists();
    m_config->setCustomFilterLists(QStringList() << listPath);
    m_adBlock->reload();
    m_config->setCustomFilterLists(previousLists); // restored below anyway

    if (!m_adBlock->cosmeticFilteringSupported()) {
        smokeLine("cosmetic/supported", false,
                  QStringLiteral("backend '%1' has no cosmetic support")
                      .arg(m_adBlock->backendName()));
        printf("SMOKE RESULT pass=0 fail=1\n");
        fflush(stdout);
        return 1;
    }
    smokeLine("cosmetic/supported", true,
              QStringLiteral("backend=%1").arg(m_adBlock->backendName()));
    ++pass;

    BrowserWindow *window = createWindow(false, pageUrl);
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);
    // The generic pass runs after loadFinished and is asynchronous.
    QTest::qWait(600);
    QApplication::processEvents(QEventLoop::AllEvents, 100);

    // The URL-specific script must be registered on the page.
    const bool scriptRegistered =
        !view->page()->scripts()
             .find(QStringLiteral("nor-cosmetic-filters"))
             .isEmpty();
    smokeLine("cosmetic/script-registered", loaded && scriptRegistered);
    (loaded && scriptRegistered) ? ++pass : ++fail;

    // Ask the page what is actually hidden.
    QString json;
    view->page()->runJavaScript(
        QStringLiteral(
            "(function(){function d(s){var e=document.querySelector(s);"
            "return e?getComputedStyle(e).display:'missing';}"
            "return JSON.stringify({banner:d('.ad-banner'),"
            "generic:d('.generic-ad'),content:d('.content')});})()"),
        [&json](const QVariant &v) { json = v.toString(); });
    QElapsedTimer jsWait;
    jsWait.start();
    while (json.isEmpty() && jsWait.elapsed() < 5000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);

    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    const QJsonObject obj = doc.object();
    const QString banner = obj.value(QLatin1String("banner")).toString();
    const QString generic = obj.value(QLatin1String("generic")).toString();
    const QString content = obj.value(QLatin1String("content")).toString();

    const bool bannerHidden = banner == QLatin1String("none");
    smokeLine("cosmetic/specific-hidden", bannerHidden,
              QStringLiteral("display=%1").arg(banner));
    bannerHidden ? ++pass : ++fail;

    const bool genericHidden = generic == QLatin1String("none");
    smokeLine("cosmetic/generic-hidden", genericHidden,
              QStringLiteral("display=%1").arg(generic));
    genericHidden ? ++pass : ++fail;

    const bool contentVisible = content != QLatin1String("none")
                                && content != QLatin1String("missing");
    smokeLine("cosmetic/content-visible", contentVisible,
              QStringLiteral("display=%1").arg(content));
    contentVisible ? ++pass : ++fail;

    // Clean up: remove the smoke list from the engine.
    m_config->setCustomFilterLists(previousLists);
    m_adBlock->reload();

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeBlocking(const QString &baseUrl,
                                         const QString &easyListPath,
                                         const QString &easyPrivacyPath)
{
    int pass = 0, fail = 0;

    // --- Load the real EasyList + EasyPrivacy plus deterministic local rules.
    const QString localRulesPath =
        Paths::appDataDir() + QStringLiteral("/smoke-blocking-rules.txt");
    {
        QFile f(localRulesPath);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            printf("SMOKE RESULT pass=0 fail=1 (cannot write local rules)\n");
            fflush(stdout);
            return 1;
        }
        f.write("! NØR blocking smoke rules\n"
                "blocked-ad.js$script\n"
                "allowed-exception.js$script\n"
                "@@allowed-exception.js$script\n");
    }
    QStringList lists;
    lists << localRulesPath;
    int realRules = 0;
    for (const QString &p : { easyListPath, easyPrivacyPath }) {
        if (!p.isEmpty() && QFile::exists(p)) {
            lists << p;
            ++realRules;
        }
    }

    const QStringList previousLists = m_config->customFilterLists();
    m_config->setCustomFilterLists(lists);
    m_adBlock->reload();
    m_adBlock->resetBlockedTotal();

    smokeLine("blocking/rules-loaded", realRules == 2,
              QStringLiteral("lists=%1 rules=%2")
                  .arg(realRules)
                  .arg(m_adBlock->blockRuleCount()));
    (realRules == 2) ? ++pass : ++fail;

    // --- Engine-level decisions against the REAL EasyList/EasyPrivacy -----
    const QUrl pageUrl(baseUrl + QStringLiteral("/blocking"));
    struct TrackerCheck { const char *name; const char *url; bool shouldBlock; };
    const TrackerCheck checks[] = {
        { "doubleclick-gpt", "https://securepubads.g.doubleclick.net/tag/js/gpt.js", true },
        { "google-analytics", "https://www.google-analytics.com/analytics.js", true },
        { "googletagmanager", "https://www.googletagmanager.com/gtag/js?id=GTM-NORTEST", true },
        { "scorecardresearch", "https://sb.scorecardresearch.com/beacon.js", true },
        // Benign first-party-ish resources must NOT be blocked.
        { "example-com-page", "https://example.com/index.html", false },
    };
    for (const TrackerCheck &c : checks) {
        const FilterDecision d = m_adBlock->decide(QUrl(QString::fromLatin1(c.url)),
                                                   pageUrl, FilterRule::TypeScript);
        const bool ok = (d.block == c.shouldBlock);
        smokeLine(QStringLiteral("blocking/engine-%1").arg(QLatin1String(c.name)), ok,
                  QStringLiteral("block=%1 (want %2) rules=%3")
                      .arg(d.block)
                      .arg(c.shouldBlock)
                      .arg(m_adBlock->blockRuleCount()));
        ok ? ++pass : ++fail;
    }

    // --- Live page: prove the interceptor blocks on the IO thread ----------
    BrowserWindow *window = createWindow(false, pageUrl);
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);
    // Sub-resources settle after loadFinished; allow time for the trackers.
    QTest::qWait(2500);
    QApplication::processEvents(QEventLoop::AllEvents, 200);

    QString json;
    view->page()->runJavaScript(
        QStringLiteral("(function(){try{return JSON.stringify(window.__nor||{});}"
                       "catch(e){return '{}';}})()"),
        [&json](const QVariant &v) { json = v.toString(); });
    QElapsedTimer jsWait;
    jsWait.start();
    while (json.isEmpty() && jsWait.elapsed() < 5000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);

    const QJsonObject results =
        QJsonDocument::fromJson(json.toUtf8()).object();
    auto outcome = [&results](const char *key) {
        return results.value(QLatin1String(key)).toString();
    };
    auto check = [&](const char *key, bool wantLoad) {
        const QString got = outcome(key);
        // A blocked request fires onerror; an allowed one fires onload.
        // 'pending' means the request never finished (ambiguous → fail).
        const bool ok = loaded && ((wantLoad && got == QLatin1String("load"))
                                   || (!wantLoad && got == QLatin1String("error")));
        smokeLine(QStringLiteral("blocking/page-%1").arg(QLatin1String(key)), ok,
                  QStringLiteral("result=%1 want=%2").arg(got, wantLoad ? "load" : "error"));
        ok ? ++pass : ++fail;
    };
    check("img-local", true);          // normal images still work
    check("script-local", true);       // normal scripts still work
    check("local-blocked", false);     // custom blocking rule applied
    check("local-exception", true);    // @@ exception rule wins
    check("doubleclick", false);       // real EasyList rule
    check("ganalytics", false);        // real EasyList rule
    check("gtm", false);               // real EasyPrivacy rule
    check("scorecard", false);         // real EasyPrivacy rule

    // The session counter proves the interceptor really ran (it is only
    // incremented from interceptRequest on WebEngine's IO thread).
    const int blockedTotal = m_adBlock->blockedTotal();
    const bool interceptorRan = loaded && blockedTotal >= 4;
    smokeLine("blocking/interceptor-ran", interceptorRan,
              QStringLiteral("blockedTotal=%1 (need >=4)").arg(blockedTotal));
    interceptorRan ? ++pass : ++fail;

    // --- Restore ------------------------------------------------------------
    m_config->setCustomFilterLists(previousLists);
    m_adBlock->reload();
    m_adBlock->resetBlockedTotal();

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokePrivacy(const QString &baseUrl)
{
    int pass = 0, fail = 0;

    // --- Phase 1: defaults (hardening ON) -----------------------------------
    m_config->setBlockThirdPartyCookies(true);
    m_config->setSendDoNotTrack(true);
    m_config->setSendGlobalPrivacyControl(true);
    m_config->setSimplifiedUserAgent(true);
    QApplication::processEvents(QEventLoop::AllEvents, 100);

    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/headers")));
    WebView *view = window->currentView();
    // Let the initial document settle first (waitForLoad must not miss the
    // loadFinished signal while we process events below).
    waitForLoad(view, 20000);
    // A leftover cookie from an earlier run would falsify the cookie checks
    // below; clear the (now existing) profile's jar and reload.
    m_profiles->clearCookiesNow();
    m_profiles->resetCookieFilterStats();
    QApplication::processEvents(QEventLoop::AllEvents, 300);
    view->load(QUrl(baseUrl + QStringLiteral("/headers")));
    const bool loaded = waitForLoad(view, 20000);

    // Request headers as the SERVER received them for the main document.
    auto headerJson = [&view](QString &out) {
        out.clear();
        view->page()->runJavaScript(
            QStringLiteral("document.getElementById('h').textContent"),
            [&out](const QVariant &v) { out = v.toString(); });
        QElapsedTimer wait;
        wait.start();
        while (out.isEmpty() && wait.elapsed() < 5000)
            QApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    QString json;
    headerJson(json);
    const QJsonObject headers =
        QJsonDocument::fromJson(json.toUtf8()).object();
    auto header = [&headers](const char *name) {
        return headers.value(QLatin1String(name)).toString();
    };

    const QString dnt = header("dnt");
    const bool dntOk = loaded && dnt == QLatin1String("1");
    smokeLine("privacy/dnt-header", dntOk, QStringLiteral("DNT=%1").arg(dnt));
    dntOk ? ++pass : ++fail;

    const QString gpc = header("sec-gpc");
    const bool gpcOk = loaded && gpc == QLatin1String("1");
    smokeLine("privacy/gpc-header", gpcOk, QStringLiteral("Sec-GPC=%1").arg(gpc));
    gpcOk ? ++pass : ++fail;

    const QString ua = header("user-agent");
    const bool uaOk = loaded && !ua.contains(QLatin1String("QtWebEngine"))
                      && ua.contains(QLatin1String("Chrome/"));
    smokeLine("privacy/unified-user-agent", uaOk, ua);
    uaOk ? ++pass : ++fail;

    // First-party cookies must keep working while 3p-blocking is on.
    view->load(QUrl(baseUrl + QStringLiteral("/fp-cookie")));
    const bool fpLoaded = waitForLoad(view, 20000);
    QTest::qWait(400);
    QString fp;
    view->page()->runJavaScript(QStringLiteral("window.__fp||'missing'"),
                                [&fp](const QVariant &v) { fp = v.toString(); });
    QElapsedTimer fpWait;
    fpWait.start();
    while (fp.isEmpty() && fpWait.elapsed() < 4000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    const bool fpOk = fpLoaded && fp == QLatin1String("ok");
    smokeLine("privacy/first-party-cookie-works", fpOk,
              QStringLiteral("result=%1").arg(fp));
    fpOk ? ++pass : ++fail;

    // Third-party cookie must be REJECTED: a cross-site iframe
    // (localhost page embedding https://127.0.0.1) must not get its cookie
    // through, and the filter must have recorded the rejection itself.
    QString localBaseUrl = baseUrl;
    localBaseUrl.replace(QLatin1String("127.0.0.1"), QLatin1String("localhost"));
    m_profiles->resetCookieFilterStats();
    view->load(QUrl(localBaseUrl + QStringLiteral("/privacy")));
    const bool tpLoaded = waitForLoad(view, 20000);
    QString tp;
    {
        QElapsedTimer tpWait;
        tpWait.start();
        while (tpWait.elapsed() < 8000) {
            QApplication::processEvents(QEventLoop::AllEvents, 50);
            QString probe;
            view->page()->runJavaScript(
                QStringLiteral("window.__nor&&window.__nor.tp?window.__nor.tp:''"),
                [&probe](const QVariant &v) { probe = v.toString(); });
            QElapsedTimer inner;
            inner.start();
            while (probe.isEmpty() && inner.elapsed() < 1000)
                QApplication::processEvents(QEventLoop::AllEvents, 20);
            if (!probe.isEmpty()) {
                tp = probe;
                break;
            }
        }
    }
    const int blocked3p = m_profiles->thirdPartyCookiesBlocked();
    const bool tpBlocked = tpLoaded && tp == QLatin1String("blocked")
                           && blocked3p >= 1;
    smokeLine("privacy/third-party-cookie-blocked", tpBlocked,
              QStringLiteral("iframe reports: %1; filter rejected %2 third-party cookie(s)")
                  .arg(tp.isEmpty() ? QStringLiteral("<no message>") : tp)
                  .arg(blocked3p));
    tpBlocked ? ++pass : ++fail;

    // --- Phase 2: hardening OFF must take effect without a restart ----------
    m_config->setBlockThirdPartyCookies(false);
    m_config->setSendDoNotTrack(false);
    m_config->setSendGlobalPrivacyControl(false);
    m_config->setSimplifiedUserAgent(false);
    QApplication::processEvents(QEventLoop::AllEvents, 200);

    view->load(QUrl(baseUrl + QStringLiteral("/headers")));
    const bool loaded2 = waitForLoad(view, 20000);
    QString json2;
    headerJson(json2);
    const QJsonObject headers2 =
        QJsonDocument::fromJson(json2.toUtf8()).object();
    const bool offOk = loaded2 && !headers2.contains(QLatin1String("dnt"))
                       && !headers2.contains(QLatin1String("sec-gpc"))
                       && headers2.value(QLatin1String("user-agent")).toString()
                              .contains(QLatin1String("QtWebEngine"));
    smokeLine("privacy/signals-off-when-disabled", offOk);
    offOk ? ++pass : ++fail;

    // Control: with the setting off, the SAME third-party cookie must be
    // ADMITTED by the filter. We assert on the filter's own decision
    // (recorded by ProfileManager) rather than on the cookie ending up in
    // document.cookie: over a self-signed local TLS endpoint Chromium
    // itself drops cross-site cookies regardless, so the page-level signal
    // cannot distinguish NØR's filter from Chromium's cookie policy here.
    // The filter decision is the browser component's contract.
    m_profiles->resetCookieFilterStats();
    view->load(QUrl(localBaseUrl + QStringLiteral("/privacy")));
    const bool tpLoaded2 = waitForLoad(view, 20000);
    QTest::qWait(1500); // give the iframe time to attempt its cookie
    QApplication::processEvents(QEventLoop::AllEvents, 200);
    const int admitted3p = m_profiles->thirdPartyCookiesAdmitted();
    const bool tpAdmitted = tpLoaded2 && admitted3p >= 1;
    smokeLine("privacy/third-party-cookie-admitted-when-disabled", tpAdmitted,
              QStringLiteral("filter admitted %1 third-party cookie(s)").arg(admitted3p));
    tpAdmitted ? ++pass : ++fail;

    // --- Restore the shipped defaults ---------------------------------------
    m_config->setBlockThirdPartyCookies(true);
    m_config->setSendDoNotTrack(true);
    m_config->setSendGlobalPrivacyControl(true);
    m_config->setSimplifiedUserAgent(true);
    QApplication::processEvents(QEventLoop::AllEvents, 100);

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeFingerprint(const QString &baseUrl)
{
    int pass = 0, fail = 0;

    // --- Phase 1: defaults (protection ON) ---------------------------------
    m_config->setCanvasReadbackProtection(true);
    m_config->setWebglFingerprintProtection(true);
    m_config->setAudioFingerprintProtection(true);
    m_config->setNavigatorClampProtection(true);
    QApplication::processEvents(QEventLoop::AllEvents, 100);

    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/fingerprint")));
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);

    // The shield script must be registered with the documented flags
    // (main world + document creation + sub frames — the contract the
    // "before any page script" guarantee rests on).
    const QList<QWebEngineScript> registered =
        view->page()->scripts().find(FingerprintShield::scriptName());
    const bool scriptOk = loaded && registered.size() == 1
                          && registered.at(0).worldId() == QWebEngineScript::MainWorld
                          && registered.at(0).injectionPoint() == QWebEngineScript::DocumentCreation
                          && registered.at(0).runsOnSubFrames();
    smokeLine("fingerprint/script-installed", scriptOk,
              QStringLiteral("count=%1").arg(registered.size()));
    scriptOk ? ++pass : ++fail;

    // The page runs its self-test 250ms after load (after the browser's
    // late-apply safety net) and reports a JSON object in window.__nor.
    auto pollReport = [](WebView *v, QJsonObject &out, int timeoutMs) -> bool {
        QElapsedTimer wait;
        wait.start();
        QString json;
        while (wait.elapsed() < timeoutMs) {
            QApplication::processEvents(QEventLoop::AllEvents, 50);
            QString probe;
            v->page()->runJavaScript(
                QStringLiteral(
                    "window.__nor&&window.__nor.done?JSON.stringify(window.__nor):''"),
                [&probe](const QVariant &result) { probe = result.toString(); });
            QElapsedTimer inner;
            inner.start();
            while (probe.isEmpty() && inner.elapsed() < 500)
                QApplication::processEvents(QEventLoop::AllEvents, 20);
            if (!probe.isEmpty()) {
                json = probe;
                break;
            }
        }
        out = QJsonDocument::fromJson(json.toUtf8()).object();
        return !json.isEmpty();
    };
    auto b = [](const QJsonObject &o, const char *k) {
        return o.value(QLatin1String(k)).toBool();
    };
    auto n = [](const QJsonObject &o, const char *k) {
        return o.value(QLatin1String(k)).toInt(-1);
    };
    auto s = [](const QJsonObject &o, const char *k) {
        return o.value(QLatin1String(k)).toString();
    };

    QJsonObject r;
    const bool got = pollReport(view, r, 15000);

    // Canvas readback must stay deterministic within the session.
    const bool canvasDet = got && b(r, "canvasDeterministic") && b(r, "getImageDataDeterministic");
    smokeLine("fingerprint/canvas-deterministic", canvasDet);
    canvasDet ? ++pass : ++fail;

    // ... and it must carry the deterministic ±1 noise (getImageData path).
    const int devCount = n(r, "canvasDevCount");
    const int maxDev = n(r, "canvasMaxDev");
    const bool canvasNoise = got && devCount >= 1 && devCount <= 24 && maxDev == 1;
    smokeLine("fingerprint/canvas-noise-applied", canvasNoise,
              QStringLiteral("deviatedChannels=%1 maxDeviation=%2").arg(devCount).arg(maxDev));
    canvasNoise ? ++pass : ++fail;

    // The encoded path (toDataURL) must carry the same kind of noise,
    // visible after decoding the returned PNG. NOTE the calibration: the
    // decoded-PNG probe readback goes through the page's OWN getImageData
    // (a fingerprinting readback), which adds a second independent noise
    // round on top of the encode-side round. Two rounds of at most 24
    // single-channel +/-1 changes -> at most 48 deviated channels, each
    // by at most 2 (both rounds may hit the same channel; +1/-1 rounds
    // may cancel, so the observed count can also land below 24).
    const int encDev = n(r, "encodedDevCount");
    const int encMax = n(r, "encodedMaxDev");
    const bool encodedNoise = got && encDev >= 1 && encDev <= 48 && encMax <= 2
                              && b(r, "encodedDeterministic");
    smokeLine("fingerprint/todataurl-carries-noise", encodedNoise,
              QStringLiteral("decodedDeviations=%1 maxDeviation=%2").arg(encDev).arg(encMax));
    encodedNoise ? ++pass : ++fail;

    // WebGL must still work...
    const bool webglOk = got && s(r, "webgl") == QLatin1String("ok");
    smokeLine("fingerprint/webgl-still-enabled", webglOk, s(r, "webglVersion"));
    webglOk ? ++pass : ++fail;

    // ...while the unmasked GPU strings are hidden (not faked: the
    // extension is simply absent, other extensions keep working).
    const bool extHidden = webglOk && b(r, "debugExtNull") && !b(r, "debugExtInSupported")
                           && b(r, "someOtherExt");
    smokeLine("fingerprint/webgl-debug-renderer-hidden", extHidden);
    extHidden ? ++pass : ++fail;
    if (r.contains(QStringLiteral("webgl2Usable"))) {
        const bool ext2Hidden = b(r, "webgl2DebugExtNull");
        smokeLine("fingerprint/webgl2-debug-renderer-hidden", ext2Hidden);
        ext2Hidden ? ++pass : ++fail;
    }

    // readPixels: deterministic, noised for full readbacks...
    const int wdev = n(r, "webglDevCount");
    const bool rpNoise = webglOk && b(r, "readPixelsDeterministic")
                         && wdev >= 1 && wdev <= 24 && n(r, "webglMaxDev") == 1;
    smokeLine("fingerprint/webgl-readpixels-noise", rpNoise,
              QStringLiteral("deviatedChannels=%1").arg(wdev));
    rpNoise ? ++pass : ++fail;

    // ...but tiny (picking-style) reads stay bit-exact.
    const bool tinyExact = webglOk && b(r, "tinyReadExact");
    smokeLine("fingerprint/webgl-tiny-read-exact", tinyExact);
    tinyExact ? ++pass : ++fail;

    // WebAudio farbling (Phase 1): the copyFromChannel readback of a
    // manual buffer written with 0.5s must come back scaled by the
    // per-site factor — every value inside [0.4995, 0.5) (a ≤0.1%
    // amplitude change), identically on repeated reads.
    const double audioMin = r.value(QLatin1String("audioCopyMin")).toDouble(-1.0);
    const double audioMax = r.value(QLatin1String("audioCopyMax")).toDouble(-1.0);
    const bool audioOk = got && b(r, "audioCopyDeterministic")
                         && b(r, "audioCopyScaled")
                         && audioMin >= 0.4995 && audioMax < 0.5;
    smokeLine("fingerprint/audio-farbled-bounded", audioOk,
              QStringLiteral("min=%1 max=%2 deterministic=%3")
                  .arg(audioMin).arg(audioMax).arg(b(r, "audioCopyDeterministic")));
    audioOk ? ++pass : ++fail;

    // The classic oscillator+compressor render must be deterministic
    // within a session (two renders, identical sums).
    const double renderSum = r.value(QLatin1String("audioRenderSum")).toDouble(-1.0);
    const bool renderDet = got && b(r, "audioRenderDeterministic")
                           && renderSum > 0.0 && !std::isnan(renderSum);
    smokeLine("fingerprint/audio-render-deterministic", renderDet,
              QStringLiteral("sum=%1").arg(renderSum));
    renderDet ? ++pass : ++fail;

    // Navigator hardware hints (Phase 2): stable, plausible, and (when
    // the machine has more than 4 threads) clamped into [4, real] where
    // "real" is the process-visible thread count.
    const int reportedHw = n(r, "navHwConcurrency");
    const int realThreads = QThread::idealThreadCount();
    bool hwOk = got && b(r, "navHwStable") && b(r, "navHwPlausible")
                && reportedHw >= 1;
    if (hwOk && realThreads > 4)
        hwOk = reportedHw >= 4 && reportedHw <= realThreads;
    else if (hwOk)
        hwOk = reportedHw <= qMax(4, realThreads);
    smokeLine("fingerprint/nav-hwclamp-plausible", hwOk,
              QStringLiteral("reported=%1 realThreads=%2 stable=%3")
                  .arg(reportedHw).arg(realThreads).arg(b(r, "navHwStable")));
    hwOk ? ++pass : ++fail;

    // deviceMemory: only values from the common set (or the truthful
    // below-2GB value) may be reported.
    if (r.contains(QStringLiteral("navDeviceMemory"))
        && !r.value(QLatin1String("navDeviceMemory")).isNull()) {
        const bool memOk = got && b(r, "navMemPlausible");
        smokeLine("fingerprint/nav-memory-plausible", memOk,
                  QStringLiteral("reported=%1").arg(n(r, "navDeviceMemory")));
        memOk ? ++pass : ++fail;
    }

    // Local Font Access is denied by default (Phase 3): queryLocalFonts
    // must reject without a prompt.
    const QString localFonts = s(r, "localFonts");
    const bool fontsDenied = got && (localFonts == QLatin1String("denied")
                                     || localFonts == QLatin1String("unavailable"));
    smokeLine("fingerprint/local-fonts-denied-by-default", fontsDenied,
              QStringLiteral("state=%1").arg(localFonts));
    fontsDenied ? ++pass : ++fail;

    // Cross-origin (tainted) canvases must keep throwing SecurityError.
    const QString taint = s(r, "taint");
    const bool taintOk = taint == QLatin1String("throws")
                         || taint == QLatin1String("unavailable");
    smokeLine("fingerprint/tainted-canvas-still-throws", taintOk,
              QStringLiteral("taint=%1").arg(taint));
    taintOk ? ++pass : ++fail;

    // Per-site keying: the SAME canvas content on a different site must
    // be perturbed at different positions (localhost vs 127.0.0.1 are
    // different sites for the key derivation).
    const QString regularOffsets = s(r, "canvasOffsets");
    QString localBaseUrl = baseUrl;
    localBaseUrl.replace(QLatin1String("127.0.0.1"), QLatin1String("localhost"));
    view->load(QUrl(localBaseUrl + QStringLiteral("/fingerprint")));
    const bool loaded2 = waitForLoad(view, 20000);
    QJsonObject r2;
    const bool got2 = pollReport(view, r2, 15000);
    const bool siteDiff = loaded2 && got2 && !regularOffsets.isEmpty()
                          && s(r2, "canvasOffsets") != regularOffsets;
    smokeLine("fingerprint/per-site-noise-differs", siteDiff);
    siteDiff ? ++pass : ++fail;

    // Private windows use their own seed: same site, different noise —
    // for BOTH the canvas offsets and the WebAudio factor.
    BrowserWindow *privateWindow =
        createWindow(true, QUrl(baseUrl + QStringLiteral("/fingerprint")));
    WebView *pview = privateWindow->currentView();
    const bool pLoaded = waitForLoad(pview, 20000);
    QJsonObject pr;
    const bool pGot = pollReport(pview, pr, 15000);
    const bool privDiff = pLoaded && pGot && !regularOffsets.isEmpty()
                          && s(pr, "canvasOffsets") != regularOffsets;
    smokeLine("fingerprint/private-noise-differs", privDiff);
    privDiff ? ++pass : ++fail;
    const double privAudioMin =
        pr.value(QLatin1String("audioCopyMin")).toDouble(-1.0);
    const bool privAudioDiff = pGot && audioOk
                               && privAudioMin >= 0.4995 && privAudioMin < 0.5
                               && privAudioMin != audioMin;
    smokeLine("fingerprint/private-audio-factor-differs", privAudioDiff,
              QStringLiteral("regular=%1 private=%2").arg(audioMin).arg(privAudioMin));
    privAudioDiff ? ++pass : ++fail;
    privateWindow->close();
    privateWindow->deleteLater();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents(QEventLoop::AllEvents, 200);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // --- Phase 2: protection OFF must expose the raw values ---------------
    m_config->setCanvasReadbackProtection(false);
    m_config->setWebglFingerprintProtection(false);
    m_config->setAudioFingerprintProtection(false);
    m_config->setNavigatorClampProtection(false);
    QApplication::processEvents(QEventLoop::AllEvents, 200);

    view->load(QUrl(baseUrl + QStringLiteral("/fingerprint")));
    const bool loaded3 = waitForLoad(view, 20000);
    const bool scriptGone =
        view->page()->scripts().find(FingerprintShield::scriptName()).isEmpty();
    QJsonObject r3;
    const bool got3 = pollReport(view, r3, 15000);
    const bool canvasRaw = loaded3 && got3 && n(r3, "canvasDevCount") == 0;
    // If WebGL was available in phase 1, its debug extension must be
    // visible again; otherwise there is nothing to un-hide.
    const bool webglRaw = !webglOk || !b(r3, "debugExtNull");
    const bool offOk = canvasRaw && webglRaw && scriptGone;
    smokeLine("fingerprint/protection-off-when-disabled", offOk,
              QStringLiteral("scriptGone=%1 canvasDeviations=%2")
                  .arg(scriptGone)
                  .arg(n(r3, "canvasDevCount")));
    offOk ? ++pass : ++fail;

    // --- Phase 3: re-enable without restart --------------------------------
    m_config->setCanvasReadbackProtection(true);
    m_config->setWebglFingerprintProtection(true);
    m_config->setAudioFingerprintProtection(true);
    m_config->setNavigatorClampProtection(true);
    QApplication::processEvents(QEventLoop::AllEvents, 200);
    view->load(QUrl(baseUrl + QStringLiteral("/fingerprint")));
    const bool loaded4 = waitForLoad(view, 20000);
    QJsonObject r4;
    const bool got4 = pollReport(view, r4, 15000);
    const bool back = loaded4 && got4 && n(r4, "canvasDevCount") >= 1
                      && !view->page()->scripts().find(FingerprintShield::scriptName()).isEmpty();
    smokeLine("fingerprint/re-enabled-without-restart", back);
    back ? ++pass : ++fail;

    // --- Phase 4: per-site exceptions (the compatibility escape hatch) -----
    // An excepted host must get NO shield: raw canvas values, no script.
    {
        QStringList exceptions = m_config->fingerprintExceptions();
        exceptions.append(QStringLiteral("127.0.0.1"));
        m_config->setFingerprintExceptions(exceptions);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        view->load(QUrl(baseUrl + QStringLiteral("/fingerprint")));
        const bool loadedEx = waitForLoad(view, 20000);
        QJsonObject rEx;
        const bool gotEx = pollReport(view, rEx, 15000);
        const bool scriptGoneEx =
            view->page()->scripts().find(FingerprintShield::scriptName()).isEmpty();
        const bool exOk = loadedEx && gotEx && scriptGoneEx
                          && n(rEx, "canvasDevCount") == 0;
        smokeLine("fingerprint/per-site-exception-disables-shield", exOk,
                  QStringLiteral("scriptGone=%1 canvasDeviations=%2")
                      .arg(scriptGoneEx)
                      .arg(n(rEx, "canvasDevCount")));
        exOk ? ++pass : ++fail;
        // Remove the exception: the shield must come back on the next
        // navigation (the compatibility hatch closes again).
        exceptions.removeAll(QStringLiteral("127.0.0.1"));
        m_config->setFingerprintExceptions(exceptions);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        view->load(QUrl(baseUrl + QStringLiteral("/fingerprint")));
        const bool loadedBack = waitForLoad(view, 20000);
        QJsonObject rBack;
        const bool gotBack = pollReport(view, rBack, 15000);
        const bool backOk = loadedBack && gotBack && n(rBack, "canvasDevCount") >= 1;
        smokeLine("fingerprint/exception-removal-restores-shield", backOk,
                  QStringLiteral("canvasDeviations=%1").arg(n(rBack, "canvasDevCount")));
        backOk ? ++pass : ++fail;
    }

    // --- Phase 5: letterboxing (experimental, live) --------------------------
    // With the mode on, the page viewport snaps to 200x100 buckets; with
    // it off, the page owns the full area again.
    {
        auto viewportSize = [&]() -> QSize {
            QSize result;
            QString json;
            view->page()->runJavaScript(
                QStringLiteral("JSON.stringify({w:innerWidth,h:innerHeight})"),
                [&json](const QVariant &v) { json = v.toString(); });
            QElapsedTimer inner;
            inner.start();
            while (json.isEmpty() && inner.elapsed() < 2000)
                QApplication::processEvents(QEventLoop::AllEvents, 20);
            const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
            return QSize(o.value(QLatin1String("w")).toInt(-1),
                         o.value(QLatin1String("h")).toInt(-1));
        };

        m_config->setLetterboxingEnabled(true);
        QApplication::processEvents(QEventLoop::AllEvents, 300);
        QTest::qWait(250);
        const QSize bucketed = viewportSize();
        const bool bucketOk = bucketed.width() > 0 && bucketed.height() > 0
                              && bucketed.width() % 200 == 0
                              && bucketed.height() % 100 == 0;
        smokeLine("fingerprint/letterboxing-snaps-viewport", bucketOk,
                  QStringLiteral("viewport=%1x%2 (needs 200x100 buckets)")
                      .arg(bucketed.width()).arg(bucketed.height()));
        bucketOk ? ++pass : ++fail;

        m_config->setLetterboxingEnabled(false);
        QApplication::processEvents(QEventLoop::AllEvents, 300);
        QTest::qWait(250);
        const QSize full = viewportSize();
        const bool restored = full.width() >= bucketed.width()
                              && full.height() >= bucketed.height()
                              && (full.width() > bucketed.width()
                                  || full.height() > bucketed.height()
                                  || full.width() % 200 != 0);
        smokeLine("fingerprint/letterboxing-off-restores-full-viewport", restored,
                  QStringLiteral("viewport=%1x%2").arg(full.width()).arg(full.height()));
        restored ? ++pass : ++fail;
    }

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeWebgl2(const QString &baseUrl)
{
    // Phase 4 end-to-end: this mode must be launched in a process whose
    // startup settings enable "disable WebGL 2" (the runner seeds the
    // ini file; ChromiumFlags turns it into --disable-webgl2 before the
    // engine initializes). Asserts Tor's exact posture: WebGL 1 keeps
    // working, WebGL 2 is gone.
    int pass = 0, fail = 0;

    if (!m_config->disableWebgl2()) {
        smokeLine("webgl2/setting-enabled", false,
                  QStringLiteral("the runner must launch this mode with "
                                 "privacy/disableWebgl2=true in the settings"));
        printf("SMOKE RESULT pass=%d fail=%d\n", 0, 1);
        fflush(stdout);
        return 1;
    }

    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/fingerprint")));
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);

    // Poll the page report (same probe page as the fingerprint mode).
    QString json;
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 15000 && json.isEmpty()) {
        QApplication::processEvents(QEventLoop::AllEvents, 50);
        QString probe;
        view->page()->runJavaScript(
            QStringLiteral(
                "window.__nor&&window.__nor.done?JSON.stringify(window.__nor):''"),
            [&probe](const QVariant &result) { probe = result.toString(); });
        QElapsedTimer inner;
        inner.start();
        while (probe.isEmpty() && inner.elapsed() < 500)
            QApplication::processEvents(QEventLoop::AllEvents, 20);
        if (!probe.isEmpty())
            json = probe;
    }
    const QJsonObject r = QJsonDocument::fromJson(json.toUtf8()).object();

    // WebGL 1 must still work (the switch removes WebGL 2 ONLY).
    const bool webgl1Ok = loaded && r.value(QLatin1String("webgl")).toString()
                              == QLatin1String("ok");
    smokeLine("webgl2/webgl1-still-enabled", webgl1Ok,
              r.value(QLatin1String("webglVersion")).toString());
    webgl1Ok ? ++pass : ++fail;

    // WebGL 2 must be absent.
    const bool webgl2Gone = loaded && !r.contains(QStringLiteral("webgl2Usable"));
    smokeLine("webgl2/webgl2-disabled", webgl2Gone);
    webgl2Gone ? ++pass : ++fail;

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeTranslation(const QString &baseUrl)
{
    // Full-page translation end-to-end against the local LibreTranslate
    // mock (tests/scripts/testserver.py): refuse-without-config, page
    // translation (text nodes only, layout intact), translate="no"
    // respected, <title> translated, restore-to-original, RTL direction
    // handling for Arabic, and metadata-only history.
    int pass = 0, fail = 0;

    // ---- 1) unconfigured service: refuse, actionable error, no network --
    m_config->setTranslationEndpoint(QString());
    m_config->setTranslationKeepHistory(true);
    m_translations->clearHistory();
    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/translate-page")));
    WebView *view = window->currentView();
    waitForLoad(view, 20000);
    auto *page = qobject_cast<WebPage *>(view->page());
    PageTranslator *translator = page ? page->translator() : nullptr;

    if (!translator) {
        smokeLine("translation/page-translator-exists", false);
        printf("SMOKE RESULT pass=%d fail=%d\n", 0, 1);
        fflush(stdout);
        return 1;
    }

    // Poll helper for the translator state machine.
    auto waitForState = [translator](PageTranslator::State wanted, int timeoutMs) {
        QElapsedTimer wait;
        wait.start();
        while (wait.elapsed() < timeoutMs) {
            QApplication::processEvents(QEventLoop::AllEvents, 50);
            if (translator->state() == wanted)
                return true;
        }
        return translator->state() == wanted;
    };

    translator->translateTo(QStringLiteral("fr"));
    const bool refused = waitForState(PageTranslator::State::Failed, 10000);
    smokeLine("translation/unconfigured-refuses", refused,
              translator->lastError());
    refused ? ++pass : ++fail;
    const bool actionable = translator->lastError().contains(
        QLatin1String("Settings"));
    smokeLine("translation/unconfigured-error-actionable", actionable);
    actionable ? ++pass : ++fail;

    // ---- 2) configure the local mock and translate the whole page ------
    m_config->setTranslationEndpoint(baseUrl);
    translator->translateTo(QStringLiteral("fr"));
    const bool translated = waitForState(PageTranslator::State::Translated, 20000);
    smokeLine("translation/page-translated", translated,
              QStringLiteral("state=%1").arg(int(translator->state())));
    translated ? ++pass : ++fail;

    // Probe the DOM through the shared probeJson helper pattern.
    auto probe = [view](const QString &js) {
        QString out;
        view->page()->runJavaScript(js, [&out](const QVariant &v) { out = v.toString(); });
        QElapsedTimer wait;
        wait.start();
        while (out.isEmpty() && wait.elapsed() < 4000)
            QApplication::processEvents(QEventLoop::AllEvents, 20);
        return out;
    };

    const QString para = probe(
        QStringLiteral("document.getElementById('para').textContent"));
    const bool paraTranslated = para == QStringLiteral(
        "This paragraph carries the probe marker.-FR");
    smokeLine("translation/text-node-translated", paraTranslated, para);
    paraTranslated ? ++pass : ++fail;

    const QString keep = probe(
        QStringLiteral("document.getElementById('keep').textContent"));
    const bool keepOriginal = keep.contains(QLatin1String("DO NOT TRANSLATE ME"))
                              && !keep.contains(QLatin1String("-FR"));
    smokeLine("translation/translate-no-respected", keepOriginal, keep);
    keepOriginal ? ++pass : ++fail;

    const QString codeBlock = probe(
        QStringLiteral("document.querySelector('code').textContent"));
    const bool codeUntouched = codeBlock == QStringLiteral("code stays untouched");
    smokeLine("translation/code-block-skipped", codeUntouched, codeBlock);
    codeUntouched ? ++pass : ++fail;

    const QString title = probe(QStringLiteral("document.title"));
    const bool titleTranslated = title.contains(QLatin1String("-FR"));
    smokeLine("translation/title-translated", titleTranslated, title);
    titleTranslated ? ++pass : ++fail;

    // ---- 3) show original restores the exact text --------------------
    translator->restore();
    waitForState(PageTranslator::State::Idle, 10000);
    QTest::qWait(400); // let the restore script settle
    const QString restored = probe(
        QStringLiteral("document.getElementById('para').textContent"));
    const bool restoredOk = restored == QStringLiteral(
        "This paragraph carries the probe marker.");
    smokeLine("translation/restore-original", restoredOk, restored);
    restoredOk ? ++pass : ++fail;

    // ---- 4) RTL target: dir="auto" on the touched elements ------------
    translator->translateTo(QStringLiteral("ar"));
    const bool translatedAr = waitForState(PageTranslator::State::Translated, 20000);
    const QString dir = translatedAr ? probe(
        QStringLiteral(
            "document.getElementById('para').getAttribute('dir')"))
                                    : QString();
    const bool rtlApplied = translatedAr && dir == QLatin1String("auto");
    smokeLine("translation/rtl-dir-auto", rtlApplied, dir);
    rtlApplied ? ++pass : ++fail;

    // ---- 5) history: metadata only --------------------------------------
    const QList<TranslationService::HistoryEntry> history = m_translations->history();
    const bool historyRecorded = history.size() == 2
        && history.at(0).to == QLatin1String("ar")
        && history.at(1).to == QLatin1String("fr");
    const QString historyJson = m_config->translationHistory();
    const bool historyClean = !historyJson.contains(QLatin1String("probe marker"))
                              && !historyJson.contains(QLatin1String("headline"));
    smokeLine("translation/history-metadata-only",
              historyRecorded && historyClean,
              QStringLiteral("entries=%1").arg(history.size()));
    (historyRecorded && historyClean) ? ++pass : ++fail;

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeTlsBad(const QUrl &tlsUrl, const QUrl &goodUrl)
{
    int pass = 0, fail = 0;

    // Automated runs reject every certificate error with the safe default
    // (no modal dialog under Xvfb); this only ever makes the browser more
    // restrictive, never less.
    QCoreApplication::instance()->setProperty("norAutoRejectCertificates", true);

    // Negative control first: the self-signed endpoint must FAIL to load.
    BrowserWindow *window = createWindow(false, tlsUrl);
    WebView *view = window->currentView();
    const bool loaded = waitForLoad(view, 20000);
    const QString title = view->page()->title();
    const bool rejected = !loaded && !title.contains(QLatin1String("Hello"));
    smokeLine("tls/self-signed-rejected", rejected,
              QStringLiteral("loadOk=%1 title='%2'")
                  .arg(loaded)
                  .arg(title));
    rejected ? ++pass : ++fail;

    // Positive control on the same run: a valid HTTPS page still loads,
    // proving the rejection was certificate-specific.
    if (goodUrl.isValid()) {
        view->load(goodUrl);
        const bool goodLoaded = waitForLoad(view, 30000);
        smokeLine("tls/valid-https-still-loads", goodLoaded,
                  QStringLiteral("url=%1").arg(view->page()->url().toString()));
        goodLoaded ? ++pass : ++fail;
    }

    QCoreApplication::instance()->setProperty("norAutoRejectCertificates", false);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

int BrowserApplication::runSmokeLanguage(const QString &screenshotDir)
{
    int pass = 0, fail = 0;
    BrowserWindow *window = createWindow(false);
    // Give the new-tab document time to load AND paint so the screenshots
    // below capture real content (grab() right after processEvents() catches
    // an unpainted view).
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(900);
    QApplication::processEvents(QEventLoop::AllEvents, 200);

    // The new-tab page must actually render its widgets: a search field and
    // visible text must exist in the DOM.
    QString newtabReady;
    window->currentView()->page()->runJavaScript(
        QStringLiteral("(function(){var s=document.querySelector('input');"
                       "var body=(document.body&&document.body.innerText||'')"
                       ".replace(/[\\s]+/g,' ').trim();"
                       "return JSON.stringify({hasSearch:!!s,"
                       "bodyLen:body.length,bodyStart:body.slice(0,40)});})()"),
        [&newtabReady](const QVariant &v) { newtabReady = v.toString(); });
    {
        QElapsedTimer wait;
        wait.start();
        while (newtabReady.isEmpty() && wait.elapsed() < 5000)
            QApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    const QJsonObject newtab =
        QJsonDocument::fromJson(newtabReady.toUtf8()).object();
    const bool newtabOk = newtab.value(QLatin1String("hasSearch")).toBool()
                          && newtab.value(QLatin1String("bodyLen")).toInt() > 0;
    smokeLine("lang/newtab-renders", newtabOk,
              QStringLiteral("hasSearch=%1 body='%2'")
                  .arg(newtab.value(QLatin1String("hasSearch")).toBool())
                  .arg(newtab.value(QLatin1String("bodyStart")).toString()));
    newtabOk ? ++pass : ++fail;

    QApplication::processEvents();

    // English (default).
    const bool enDefault = m_languages->currentLanguage() == QStringLiteral("en");
    smokeLine("lang/default-en", enDefault);
    enDefault ? ++pass : ++fail;

    // Arabic: translator + RTL.
    m_languages->setLanguage(QStringLiteral("ar"));
    QApplication::processEvents();
    const QString translatedTab = QApplication::translate("TabWidget", "New Tab");
    const bool arLoaded = translatedTab != QStringLiteral("New Tab");
    const bool arRtl = QApplication::layoutDirection() == Qt::RightToLeft;
    smokeLine("lang/ar-loaded+rtl", arLoaded && arRtl, translatedTab);
    arLoaded && arRtl ? ++pass : ++fail;

    if (!screenshotDir.isEmpty()) {
        QDir().mkpath(screenshotDir);
        window->grab().save(screenshotDir + QStringLiteral("/newtab-ar.png"));
    }

    // French: translator + LTR.
    m_languages->setLanguage(QStringLiteral("fr"));
    QApplication::processEvents();
    const QString frTab = QApplication::translate("TabWidget", "New Tab");
    const bool frLoaded = frTab != QStringLiteral("New Tab");
    const bool frLtr = QApplication::layoutDirection() == Qt::LeftToRight;
    smokeLine("lang/fr-loaded+ltr", frLoaded && frLtr, frTab);
    frLoaded && frLtr ? ++pass : ++fail;

    if (!screenshotDir.isEmpty())
        window->grab().save(screenshotDir + QStringLiteral("/newtab-fr.png"));

    // Persistence.
    m_languages->setLanguage(QStringLiteral("ar"));
    const bool persisted = m_config->language() == QStringLiteral("ar");
    smokeLine("lang/persisted", persisted);
    persisted ? ++pass : ++fail;

    // Restore English.
    m_languages->setLanguage(QStringLiteral("en"));

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// ---------------------------------------------------------------- topsites --

// Runs a JS snippet on the view's page and waits for the callback.
static QString probeJson(WebView *view, const QString &js, int timeoutMs = 5000)
{
    QString out;
    view->page()->runJavaScript(js, [&out](const QVariant &v) { out = v.toString(); });
    QElapsedTimer wait;
    wait.start();
    while (out.isEmpty() && wait.elapsed() < timeoutMs)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return out;
}

int BrowserApplication::runSmokeTopSites(const QString &baseUrl, const QString &screenshotDir)
{
    int pass = 0, fail = 0;
    const QString shots = screenshotDir.isEmpty() ? QString() : screenshotDir;
    if (!shots.isEmpty())
        QDir().mkpath(shots);

    auto jsonField = [](const QString &json, const char *name) -> QJsonValue {
        const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
        return doc.object().value(QLatin1String(name));
    };
    auto shot = [this, &shots](const QString &name) {
        if (shots.isEmpty() || m_windows.isEmpty())
            return;
        BrowserWindow *w = m_windows.first();
        if (w)
            w->grab().save(shots + QLatin1Char('/') + name);
    };
    auto goToNewTab = [](BrowserWindow *w) {
        if (WebView *v = w->currentView())
            v->load(QUrl(QStringLiteral("nor://newtab")));
    };
    auto pageAction = [](BrowserWindow *w, const QString &js) {
        if (WebView *v = w->currentView())
            v->page()->runJavaScript(js, [](const QVariant &) {});
    };

    // ------------------------------------------------------------------
    // 1) NEW USER: empty history -> no tiles, graceful hint, no broken
    //    layout, and NO fixed/curated shortcuts anywhere in the DOM.
    // ------------------------------------------------------------------
    BrowserWindow *window = createWindow(false);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(700);
    QString j = probeJson(window->currentView(),
        QStringLiteral("(function(){return JSON.stringify({"
                       "tiles:document.querySelectorAll('a.site:not(.add-tile)').length,"
                       "hint:!!document.querySelector('.empty-hint'),"
                       "body:(document.body?document.body.innerText:''),"
                       "scroll:document.documentElement?document.documentElement.scrollHeight:0,"
                       "vh:window.innerHeight"
                       "});})()"));
    const int emptyTiles = jsonField(j, "tiles").toInt(-1);
    const bool emptyHint = jsonField(j, "hint").toBool();
    const QString emptyBody = jsonField(j, "body").toString();
    bool noCurated = true;
    for (const char *banned : { "DuckDuckGo", "Wikipedia", "Hacker News",
                                "Stack Overflow", "MDN" }) {
        if (emptyBody.contains(QLatin1String(banned)))
            noCurated = false;
    }
    const bool emptyOk = emptyTiles == 0 && emptyHint && noCurated;
    smokeLine("topsites/new-user-empty", emptyOk,
              QStringLiteral("tiles=%1 hint=%2 curated=%3")
                  .arg(emptyTiles).arg(emptyHint).arg(!noCurated));
    emptyOk ? ++pass : ++fail;
    shot(QStringLiteral("newtab-empty.png"));

    // ------------------------------------------------------------------
    // 2) SEEDED HISTORY: frecency ranking (count x recency decay), host
    //    grouping, stale sites pushed out, one tile per host.
    // ------------------------------------------------------------------
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    auto seed = [this](const char *url, const char *title, int visits, qint64 when) {
        for (int i = 0; i < visits; ++i)
            m_history->addVisit(QString::fromLatin1(url), QString::fromLatin1(title), when);
    };
    seed("https://example.org/", "Example Domain", 30, now - 2 * 86400);   // score ~27
    seed("https://github.com/", "GitHub", 12, now - 4 * 86400);            // score ~10
    seed("https://news.ycombinator.com/", "Hacker News", 6, now - 86400);  // score ~5.7
    seed("https://developer.mozilla.org/", "MDN", 5, now - 10 * 86400);    // score ~2.5
    seed("https://www.wikipedia.org/", "Wikipedia", 3, now - 30 * 86400);  // score ~0.66
    seed("https://stale.example/", "Stale Site", 40, now - 400 * 86400);   // ~0.0001
    seed("https://github.com/nor-browser", "Deep GitHub Link", 2, now - 86400); // merges into github.com host
    QTest::qWait(400); // debounce refresh

    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){var t=[].map.call(document.querySelectorAll('a.site:not(.add-tile)'),"
                       "function(a){return {h:new URL(a.href).host,p:a.dataset.pinned};});"
                       "return JSON.stringify({tiles:t.length,hosts:t,"
                       "stale:!![].some.call(document.querySelectorAll('a.site:not(.add-tile)'),"
                       "function(a){return a.href.indexOf('stale.example')>=0;})});})()"));
    const int seededTiles = jsonField(j, "tiles").toInt(-1);
    QStringList hosts;
    for (const QJsonValue &v : jsonField(j, "hosts").toArray())
        hosts.append(v.toObject().value(QLatin1String("h")).toString());
    // 40 visits but 400 days old: below the derived-score floor, so it
    // must not take a slot AT ALL ("most visited", not "least forgotten").
    const bool staleGone = !jsonField(j, "stale").toBool()
                           && !hosts.contains(QLatin1String("stale.example"));
    const bool orderOk = hosts.size() >= 4
                         && hosts.at(0) == QLatin1String("example.org")
                         && hosts.at(1) == QLatin1String("github.com");
    const bool dedupOk = hosts.count(QLatin1String("github.com")) == 1;
    const bool rankedOk = seededTiles == 5 && orderOk && dedupOk && staleGone;
    smokeLine("topsites/ranking+grouping", rankedOk,
              QStringLiteral("tiles=%1 hosts=%2").arg(seededTiles).arg(hosts.join(QLatin1Char(','))));
    rankedOk ? ++pass : ++fail;
    shot(QStringLiteral("newtab-seeded.png"));

    // ------------------------------------------------------------------
    // 2b) FAVICON: a locally captured icon is served through
    //     nor://favicon/<host> and replaces the letter tile.
    // ------------------------------------------------------------------
    if (m_favicons) {
        QPixmap pm(64, 64);
        pm.fill(QColor(0x8b, 0x5c, 0xf6));
        m_favicons->capture(QIcon(pm), QUrl(QStringLiteral("https://example.org/")));
        QTest::qWait(200);
        goToNewTab(window);
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(600);
        j = probeJson(window->currentView(),
            QStringLiteral("(function(){var a=[].filter.call("
                           "document.querySelectorAll('a.site:not(.add-tile)'),"
                           "function(a){return a.href.indexOf('example.org')>=0;})[0];"
                           "if(!a)return JSON.stringify({found:false});"
                           "var img=a.querySelector('img');"
                           "return JSON.stringify({found:true,hasImg:!!img,"
                           "loaded:!!(img&&img.naturalWidth>0),"
                           "src:img?img.src:''});})()"));
        const bool favFound = jsonField(j, "found").toBool();
        const bool favLoaded = jsonField(j, "hasImg").toBool()
                               && jsonField(j, "loaded").toBool();
        const QString favSrc = jsonField(j, "src").toString();
        const bool faviconOk = favFound && favLoaded
                               && favSrc == QStringLiteral("nor://favicon/example.org");
        smokeLine("topsites/favicon-served", faviconOk,
                  QStringLiteral("src=%1 loaded=%2").arg(favSrc).arg(favLoaded));
        faviconOk ? ++pass : ++fail;
        shot(QStringLiteral("newtab-favicon.png"));
    }

    // ------------------------------------------------------------------
    // 3) PIN through the real page action channel.
    // ------------------------------------------------------------------
    const QString pinUrl = QStringLiteral("https://github.com/");
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/pin?url='"
        "+encodeURIComponent('%1')+'&title='+encodeURIComponent('GitHub');").arg(pinUrl));
    QTest::qWait(300);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){var a=document.querySelector('a.site:not(.add-tile)');"
                       "return JSON.stringify({url:a?a.href:'',pinned:a?a.dataset.pinned:'0',"
                       "pinmark:document.querySelectorAll('.pin-mark').length});})()"));
    const bool pinDom = jsonField(j, "url").toString() == pinUrl
                        && jsonField(j, "pinned").toString() == QLatin1String("1")
                        && jsonField(j, "pinmark").toInt() == 1;
    const bool pinStore = m_topSites && m_topSites->isPinned(QUrl(pinUrl));
    smokeLine("topsites/pin", pinDom && pinStore,
              QStringLiteral("dom=%1 store=%2").arg(pinDom).arg(pinStore));
    (pinDom && pinStore) ? ++pass : ++fail;
    shot(QStringLiteral("newtab-pinned.png"));

    // ------------------------------------------------------------------
    // 4) EDIT: rename + change URL (becomes a pin with the new values).
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/edit?url='"
        "+encodeURIComponent('%1')+'&title='+encodeURIComponent('NOR Repo')"
        "+'&newurl='+encodeURIComponent('https://github.com/nor-browser');").arg(pinUrl));
    QTest::qWait(300);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){var t=[].map.call(document.querySelectorAll('a.site:not(.add-tile)'),"
                       "function(a){return a.href+'|'+a.dataset.title+'|'+a.dataset.pinned;});"
                       "return JSON.stringify({tiles:t});})()"));
    QStringList tilesAfterEdit;
    for (const QJsonValue &v : jsonField(j, "tiles").toArray())
        tilesAfterEdit.append(v.toString());
    const bool editOk = tilesAfterEdit.contains(
        QStringLiteral("https://github.com/nor-browser|NOR Repo|1"))
        && !tilesAfterEdit.contains(QStringLiteral("https://github.com/|GitHub|1"));
    smokeLine("topsites/edit", editOk, tilesAfterEdit.join(QLatin1Char(' ')));
    editOk ? ++pass : ++fail;

    // ------------------------------------------------------------------
    // 5) REMOVE a derived entry (host hidden).
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/remove?url='"
        "+encodeURIComponent('https://example.org/');"));
    QTest::qWait(300);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){return JSON.stringify({"
                       "tiles:document.querySelectorAll('a.site:not(.add-tile)').length,"
                       "gone:![].some.call(document.querySelectorAll('a.site:not(.add-tile)'),"
                       "function(a){return a.href.indexOf('example.org')>=0;})});})()"));
    const bool removedOk = jsonField(j, "gone").toBool()
                           && jsonField(j, "tiles").toInt() >= 1;
    smokeLine("topsites/remove", removedOk);
    removedOk ? ++pass : ++fail;

    // ------------------------------------------------------------------
    // 6) PRIVATE WINDOW: read-only tiles, zero pollution of the real list.
    // ------------------------------------------------------------------
    const int historyBefore = int(m_history->count());
    BrowserWindow *privateWindow = createWindow(true);
    waitForLoad(privateWindow->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(privateWindow->currentView(),
        QStringLiteral("(function(){return JSON.stringify({"
                       "tiles:document.querySelectorAll('a.site:not(.add-tile)').length,"
                       "readonly:(typeof READONLY!=='undefined'&&READONLY)});})()"));
    const int privTiles = jsonField(j, "tiles").toInt(-1);
    const bool privReadonly = jsonField(j, "readonly").toBool();
    // Pin attempt from the private page must be refused in C++.
    pageAction(privateWindow, QStringLiteral(
        "location.href='nor://newtab/action/pin?url='"
        "+encodeURIComponent('https://private-pollution.example/')+'&title=x';"));
    QTest::qWait(400);
    // A real page visit in the private window must not touch history.
    privateWindow->openInNewForegroundTab(QUrl(baseUrl + QStringLiteral("/hello")));
    waitForLoad(privateWindow->currentView(), 20000);
    QTest::qWait(400);
    const int historyAfter = int(m_history->count());
    const bool noPollution = historyAfter == historyBefore
                             && !(m_topSites
                                  && m_topSites->isPinned(
                                      QUrl(QStringLiteral("https://private-pollution.example/"))));
    const bool privOk = privTiles >= 1 && privReadonly && noPollution;
    smokeLine("topsites/private-isolation", privOk,
              QStringLiteral("tiles=%1 readonly=%2 history %3->%4")
                  .arg(privTiles).arg(privReadonly).arg(historyBefore).arg(historyAfter));
    privOk ? ++pass : ++fail;
    shot(QStringLiteral("newtab-private.png"));
    privateWindow->close();
    QTest::qWait(400);

    // ------------------------------------------------------------------
    // 7) CLEAR HISTORY: derived tiles vanish with it, pins survive,
    //    dismissals are forgotten (history-derived data).
    // ------------------------------------------------------------------
    m_history->clearAll();
    QTest::qWait(400);
    seed("https://example.org/", "Example Domain", 3, now - 86400);
    QTest::qWait(400);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){var t=[].map.call(document.querySelectorAll('a.site:not(.add-tile)'),"
                       "function(a){return a.href+'|'+a.dataset.pinned;});"
                       "return JSON.stringify({tiles:t});})()"));
    QStringList tilesAfterClear;
    for (const QJsonValue &v : jsonField(j, "tiles").toArray())
        tilesAfterClear.append(v.toString());
    const bool pinSurvived = tilesAfterClear.contains(
        QStringLiteral("https://github.com/nor-browser|1"));
    // example.org returns (its dismissal was history-derived data).
    int exampleTiles = 0;
    for (const QString &t : tilesAfterClear) {
        if (t.startsWith(QLatin1String("https://example.org/")))
            ++exampleTiles;
    }
    const bool dismissalReset = exampleTiles == 1;
    const bool clearOk = pinSurvived && dismissalReset
                         && tilesAfterClear.size() == 2;
    smokeLine("topsites/clear-history", clearOk, tilesAfterClear.join(QLatin1Char(' ')));
    clearOk ? ++pass : ++fail;
    shot(QStringLiteral("newtab-after-clear.png"));

    // ------------------------------------------------------------------
    // 8) VIEWPORT: no status bar; a Shorts-like bottom panel owns the
    //    window's bottom pixels (pixel-checked, not just DOM-checked).
    // ------------------------------------------------------------------
    window->openInNewForegroundTab(QUrl(baseUrl + QStringLiteral("/shorts")));
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(900);
    const bool noStatusBar = window->findChild<QStatusBar *>() == nullptr;
    const QImage grabbed = window->grab().toImage();
    // The page paints a #ff00aa marker stripe across its very bottom.
    // Sample several points along the bottom two rows.
    int markerHits = 0;
    for (int x = grabbed.width() / 6; x < grabbed.width() * 5 / 6; x += 24) {
        for (int y = grabbed.height() - 2; y <= grabbed.height() - 1; ++y) {
            const QRgb rgb = grabbed.pixel(x, y);
            if (qRed(rgb) > 200 && qGreen(rgb) < 90 && qBlue(rgb) > 90)
                ++markerHits;
        }
    }
    const bool viewportOk = noStatusBar && markerHits > 20;
    smokeLine("topsites/viewport-no-statusbar", viewportOk,
              QStringLiteral("statusBar=%1 markerHits=%2").arg(!noStatusBar).arg(markerHits));
    viewportOk ? ++pass : ++fail;
    shot(QStringLiteral("shorts-viewport.png"));

    // ------------------------------------------------------------------
    // 9) TAB SWITCH: every page has the chrome-matching background color
    //    (the white-flash fix) and no white band appears in captures
    //    taken immediately after switching.
    // ------------------------------------------------------------------
    window->openInNewForegroundTab(QUrl(baseUrl + QStringLiteral("/hello")));
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(500);
    bool bgOk = true;
    for (int i = 0; i < window->tabCount(); ++i) {
        if (WebView *v = window->tabWidget()->viewAt(i)) {
            if (v->page()->backgroundColor() != Theme::webBackground())
                bgOk = false;
        }
    }
    int whiteRows = 0;
    for (int s = 0; s < 4; ++s) {
        window->tabWidget()->setCurrentIndex(s % 2 == 0 ? 0 : 1);
        QApplication::processEvents(QEventLoop::AllEvents, 30);
        const QImage sw = window->grab().toImage();
        for (int y = sw.height() / 3; y < 2 * sw.height() / 3; y += 4) {
            int whiteRun = 0;
            for (int x = 0; x < sw.width(); ++x) {
                const QRgb rgb = sw.pixel(x, y);
                if (qRed(rgb) > 244 && qGreen(rgb) > 244 && qBlue(rgb) > 244)
                    ++whiteRun;
            }
            if (whiteRun == sw.width())
                ++whiteRows;
        }
    }
    const bool switchOk = bgOk && whiteRows == 0;
    smokeLine("topsites/tab-switch-flash", switchOk,
              QStringLiteral("bgOk=%1 whiteRows=%2").arg(bgOk).arg(whiteRows));
    switchOk ? ++pass : ++fail;
    shot(QStringLiteral("tab-switch.png"));

    // ------------------------------------------------------------------
    // 9b) RESIZE: the card grid reflows (no stretched
    //     tiles, no horizontal overflow) at smaller window sizes.
    // ------------------------------------------------------------------
    int resizeOkCount = 0;
    const QSize originalSize = window->size();
    // The chrome enforces a ~547px minimum window width, so the reflow
    // needs enough tiles to overflow the content column: seed a few more
    // live sites first (scratch profile — nothing persists). Distinct
    // titles: the page intentionally never renders two identical-looking
    // tiles, so same-title seeds would collapse into one.
    for (int i = 0; i < 6; ++i)
        seed(QStringLiteral("https://flow%1.example/").arg(i).toLatin1().constData(),
             QStringLiteral("Flow %1").arg(i).toLatin1().constData(), 3, now - 86400);
    QTest::qWait(500);
    for (const QSize smaller : { QSize(900, 600), QSize(380, 480) }) {
        window->resize(smaller);
        QTest::qWait(500);
        goToNewTab(window);
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(400);
        j = probeJson(window->currentView(),
            QStringLiteral("(function(){var tiles=[].slice.call("
                           "document.querySelectorAll('a.site:not(.add-tile)'));"
                           "var rowsBy={};tiles.forEach(function(t){"
                           "  rowsBy[t.offsetTop]=(rowsBy[t.offsetTop]||0)+1;});"
                           "var rowCount=Object.keys(rowsBy).length;"
                           "var g=document.querySelector('.grid');"
                           "return JSON.stringify({rows:rowCount,"
                           "tiles:tiles.length,"
                           "iw:window.innerWidth,"
                           "gw:g?g.clientWidth:0,"
                           "overflowX:document.documentElement.scrollWidth"
                           ">window.innerWidth+1});})()"));
        const int rows = jsonField(j, "rows").toInt(-1);
        const int tileCount = jsonField(j, "tiles").toInt(-1);
        const bool noOverflow = !jsonField(j, "overflowX").toBool();
        // Wide window: one centered row is fine. Narrow window: the flow
        // MUST wrap into several rows — and never overflow sideways.
        const bool okThis = noOverflow && tileCount >= 1
                            && (smaller.width() > 700 ? rows >= 1 : rows >= 2);
        if (okThis)
            ++resizeOkCount;
    }
    window->resize(originalSize);
    QTest::qWait(300);
    const bool resizeOk = resizeOkCount == 2;
    smokeLine("topsites/window-resize", resizeOk,
              QStringLiteral("phases=%1/2 last=%2").arg(resizeOkCount).arg(j));
    resizeOk ? ++pass : ++fail;

    // ------------------------------------------------------------------
    // 10) RTL (Arabic): the grid follows the document direction.
    // ------------------------------------------------------------------
    m_languages->setLanguage(QStringLiteral("ar"));
    QTest::qWait(500);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(600);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){return JSON.stringify({"
                       "dir:document.documentElement.getAttribute('dir'),"
                       "tiles:document.querySelectorAll('a.site:not(.add-tile)').length});})()"));
    const bool rtlOk = jsonField(j, "dir").toString() == QLatin1String("rtl")
                       && jsonField(j, "tiles").toInt() >= 1;
    smokeLine("topsites/rtl-arabic", rtlOk, jsonField(j, "dir").toString());
    rtlOk ? ++pass : ++fail;
    shot(QStringLiteral("newtab-ar.png"));
    m_languages->setLanguage(QStringLiteral("en"));

    // ------------------------------------------------------------------
    // 11) GRID OPTIONS: count, columns, card scale, labels, icons and
    //     hover preferences are applied to the local New Tab document.
    // ------------------------------------------------------------------
    const int savedCount = m_config->newTabTopSitesCount();
    const int savedColumns = m_config->newTabTopSitesColumns();
    const int savedCardSize = m_config->newTabTopSitesCardSize();
    const bool savedNames = m_config->newTabTopSitesShowNames();
    const bool savedIcons = m_config->newTabTopSitesShowIcons();
    const bool savedHover = m_config->newTabTopSitesHoverEffects();
    const bool savedManualOrder = m_config->newTabTopSitesManualOrder();
    for (int i = 0; i < 20; ++i) {
        const QByteArray url = QStringLiteral("https://grid-%1.example/")
                                   .arg(i).toLatin1();
        const QByteArray title = QStringLiteral("Grid Site %1").arg(i + 1).toLatin1();
        seed(url.constData(), title.constData(), 3 + (i % 8), now - 3600 * i);
    }
    QTest::qWait(500);

    int countChecks = 0;
    for (const int count : { 4, 12, 24 }) {
        m_config->setNewTabTopSitesCount(count);
        m_config->setNewTabTopSitesColumns(6);
        m_config->setNewTabTopSitesCardSize(1);
        m_config->setNewTabTopSitesShowNames(true);
        m_config->setNewTabTopSitesShowIcons(true);
        m_config->setNewTabTopSitesHoverEffects(true);
        goToNewTab(window);
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(450);
        j = probeJson(window->currentView(),
            QStringLiteral("(function(){var g=document.querySelector('#site-grid');"
                           "return JSON.stringify({count:document.querySelectorAll('a.site:not(.add-tile)').length,"
                           "cols:g?getComputedStyle(g).gridTemplateColumns.split(' ').length:0,"
                           "names:!!document.querySelector('a.site:not(.add-tile) .label'),"
                           "icons:!!document.querySelector('a.site:not(.add-tile) .icon')});})()"));
        const bool countOk = jsonField(j, "count").toInt(-1) == count
                             && jsonField(j, "cols").toInt(-1) == 6
                             && jsonField(j, "names").toBool()
                             && jsonField(j, "icons").toBool();
        if (countOk)
            ++countChecks;
        shot(QStringLiteral("topsites-%1.png").arg(count));
        if (count == 24) {
            pageAction(window, QStringLiteral(
                "window.scrollTo(0, document.documentElement.scrollHeight);"));
            QTest::qWait(250);
            shot(QStringLiteral("topsites-24-bottom.png"));
        }
    }

    int columnChecks = 0;
    for (const int columns : { 3, 4, 5, 6 }) {
        m_config->setNewTabTopSitesCount(12);
        m_config->setNewTabTopSitesColumns(columns);
        m_config->setNewTabTopSitesCardSize(1);
        goToNewTab(window);
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(350);
        j = probeJson(window->currentView(),
            QStringLiteral("(function(){var g=document.querySelector('#site-grid');"
                           "return JSON.stringify({cols:g?getComputedStyle(g)"
                           ".gridTemplateColumns.split(' ').length:0});})()"));
        if (jsonField(j, "cols").toInt() == columns)
            ++columnChecks;
    }

    m_config->setNewTabTopSitesCount(12);
    m_config->setNewTabTopSitesColumns(0);
    m_config->setNewTabTopSitesCardSize(0);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(450);
    shot(QStringLiteral("topsites-compact.png"));
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){var t=document.getElementById('topsites');"
                       "return JSON.stringify({compact:t.classList.contains('size-compact'),"
                       "columns:Number(getComputedStyle(document.querySelector('#site-grid'))"
                       ".getPropertyValue('--site-columns'))});})()"));
    const bool compactOk = jsonField(j, "compact").toBool()
                           && jsonField(j, "columns").toInt() >= 1
                           && jsonField(j, "columns").toInt() <= 6;

    m_config->setNewTabTopSitesCardSize(1);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(350);
    shot(QStringLiteral("topsites-standard.png"));
    m_config->setNewTabTopSitesCardSize(2);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(350);
    shot(QStringLiteral("topsites-large.png"));

    m_config->setNewTabTopSitesShowNames(false);
    m_config->setNewTabTopSitesShowIcons(false);
    m_config->setNewTabTopSitesHoverEffects(false);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(350);
    j = probeJson(window->currentView(),
        QStringLiteral("(function(){var t=document.getElementById('topsites');"
                       "return JSON.stringify({names:t.classList.contains('hide-names'),"
                       "icons:t.classList.contains('hide-icons'),"
                       "hover:t.classList.contains('no-hover')});})()"));
    const bool visibilityOk = jsonField(j, "names").toBool()
                              && jsonField(j, "icons").toBool()
                              && jsonField(j, "hover").toBool();
    const bool gridOptionsOk = countChecks == 3 && columnChecks == 4
                               && compactOk && visibilityOk;
    smokeLine("topsites/grid-options", gridOptionsOk,
              QStringLiteral("counts=%1/3 columns=%2/4 compact=%3 toggles=%4")
                  .arg(countChecks).arg(columnChecks).arg(compactOk).arg(visibilityOk));
    gridOptionsOk ? ++pass : ++fail;

    // Add/edit is already part of the Quiet Page: capture its actual local
    // form and the native Settings > Appearance controls for review.
    m_config->setNewTabTopSitesShowNames(true);
    m_config->setNewTabTopSitesShowIcons(true);
    m_config->setNewTabTopSitesHoverEffects(true);
    m_config->setNewTabTopSitesCardSize(1);
    goToNewTab(window);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(350);
    pageAction(window, QStringLiteral(
        "document.querySelector('.add-shortcut-button').click();"));
    QTest::qWait(250);
    const bool managementOk = probeJson(window->currentView(),
        QStringLiteral("document.getElementById('scrim').style.display"))
        .contains(QLatin1String("flex"));
    shot(QStringLiteral("topsites-management.png"));
    managementOk ? ++pass : ++fail;
    smokeLine("topsites/management-form", managementOk);
    pageAction(window, QStringLiteral(
        "document.getElementById('dlg-cancel').click();"));

    // Stack-allocated dialogs must not be parented to the smoke window: the
    // window may be deleted before this function returns, which would make
    // QObject parent cleanup destroy the stack object twice.
    SettingsDialog settings(m_uiContext, nullptr);
    settings.show();
    QApplication::processEvents(QEventLoop::AllEvents, 100);
    if (QListWidget *sidebar = settings.findChild<QListWidget *>(
            QStringLiteral("settingsSidebar")))
        sidebar->setCurrentRow(1); // Appearance
    QApplication::processEvents(QEventLoop::AllEvents, 100);
    const bool settingsControls = settings.findChild<QComboBox *>(
                                      QStringLiteral("newTabTopSitesCount"))
                                  && settings.findChild<QComboBox *>(
                                      QStringLiteral("newTabTopSitesColumns"))
                                  && settings.findChild<QComboBox *>(
                                      QStringLiteral("newTabTopSitesCardSize"))
                                  && settings.findChild<QComboBox *>(
                                      QStringLiteral("newTabTopSitesSort"));
    const auto scrollAreas = settings.findChildren<QScrollArea *>();
    for (QScrollArea *area : scrollAreas) {
        if (area->verticalScrollBar())
            area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
    }
    QTest::qWait(200);
    if (!shots.isEmpty()) {
        QDir().mkpath(shots);
        settings.grab().save(shots + QStringLiteral("/topsites-settings.png"));
    }
    settings.close();
    smokeLine("topsites/settings-controls", settingsControls);
    settingsControls ? ++pass : ++fail;

    // Restore the caller's preferences after the captures and checks.
    m_config->setNewTabTopSitesCount(savedCount);
    m_config->setNewTabTopSitesColumns(savedColumns);
    m_config->setNewTabTopSitesCardSize(savedCardSize);
    m_config->setNewTabTopSitesShowNames(savedNames);
    m_config->setNewTabTopSitesShowIcons(savedIcons);
    m_config->setNewTabTopSitesHoverEffects(savedHover);
    m_config->setNewTabTopSitesManualOrder(savedManualOrder);

    window->close();
    QTest::qWait(300);

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// Chrome appearance matrix — comparable BEFORE/AFTER captures for redesigns.
// ---------------------------------------------------------------------------
int BrowserApplication::runSmokeChrome(const QString &screenshotDir)
{
    QDir().mkpath(screenshotDir);
    const QString shots = screenshotDir.endsWith(QLatin1Char('/'))
                              ? screenshotDir : screenshotDir + QLatin1Char('/');
    int pass = 0, fail = 0;

    auto shot = [this, &shots](const QString &name) {
        if (!m_windows.isEmpty() && m_windows.first())
            m_windows.first()->grab().save(shots + name);
    };
    auto loadUrl = [this](const QUrl &url) {
        if (m_windows.isEmpty() || !m_windows.first())
            return;
        if (WebView *v = m_windows.first()->currentView())
            v->load(url);
    };
    auto settle = [](int ms) { QTest::qWait(ms); };

    BrowserWindow *window = createWindow(false);
    window->resize(1366, 768);
    settle(500);

    // 1) New tab (new-user state).
    waitForLoad(window->currentView(), 20000);
    settle(700);
    shot(QStringLiteral("chrome-newtab.png"));

    // 2) Regular web page (no test server here: internal page is fine for
    //    chrome evaluation; load an about-blank-ish doc via newtab page).
    loadUrl(QUrl(QStringLiteral("nor://newtab")));
    waitForLoad(window->currentView(), 20000);
    settle(600);

    // 3) Many tabs: 7 more (8 total incl. current).
    for (int i = 0; i < 7; ++i) {
        window->openInNewBackgroundTab(QUrl(QStringLiteral("nor://newtab")));
        settle(120);
    }
    window->tabWidget()->setCurrentIndex(3);
    settle(500);
    shot(QStringLiteral("chrome-tabs-many.png"));
    smokeLine("chrome/many-tabs", window->tabWidget()->count() == 8,
              QStringLiteral("tabs=%1").arg(window->tabWidget()->count()));
    window->tabWidget()->count() == 8 ? ++pass : ++fail;

    // 4) Tab context menu: real right-click on a tab; a scheduled grab
    //    fires inside the menu's own event loop, then closes the popup.
    {
        QScreen *screen = window->screen();
        QTimer::singleShot(500, this, [screen, &shots]() {
            if (screen)
                screen->grabWindow(0).save(shots + QStringLiteral("chrome-tab-ctx.png"));
            if (QWidget *popup = QApplication::activePopupWidget())
                popup->close();
        });
        QTabBar *bar = window->tabWidget()->tabBar();
        QTest::mouseClick(bar, Qt::RightButton, Qt::NoModifier, bar->tabRect(2).center());
        settle(300);
    }

    // 5) Settings Center (non-modal for capture): the General page, the
    //    Privacy & Security page (the fingerprint suite), and the Arabic
    //    RTL rendering of the whole settings UI. The privacy capture is
    //    taken at an extra-tall size so the full scrollable page is in
    //    one shot (grab() renders beyond the physical screen).
    {
        UiContext ctx = uiContext();
        if (m_profiles && m_profiles->regularProfile())
            ctx.engineUserAgent = m_profiles->regularProfile()->httpUserAgent();
        SettingsDialog dialog(ctx, window);
        dialog.show();
        settle(500);
        dialog.grab().save(shots + QStringLiteral("chrome-settings.png"));
        if (QListWidget *sidebar =
                dialog.findChild<QListWidget *>(QStringLiteral("settingsSidebar"))) {
            sidebar->setCurrentRow(4); // Privacy & Security page (after Toolbar)
            dialog.resize(920, 2600);
            settle(500);
            dialog.grab().save(shots + QStringLiteral("chrome-settings-privacy.png"));
            // About page: carries the brand mark — captured so the Vector N
            // rendering in dialogs is regression-checked like every other
            // chrome surface.
            sidebar->setCurrentRow(10); // About (last real section)
            dialog.resize(920, 900);
            settle(400);
            dialog.grab().save(shots + QStringLiteral("chrome-settings-about.png"));
        }
        dialog.hide();
        settle(200);
    }
    {
        m_languages->setLanguage(QStringLiteral("ar"));
        settle(400);
        UiContext ctx = uiContext();
        if (m_profiles && m_profiles->regularProfile())
            ctx.engineUserAgent = m_profiles->regularProfile()->httpUserAgent();
        SettingsDialog dialog(ctx, window);
        dialog.show();
        dialog.resize(920, 1480);
        settle(500);
        dialog.grab().save(shots + QStringLiteral("chrome-settings-ar.png"));
        dialog.hide();
        m_languages->setLanguage(QStringLiteral("en"));
        settle(300);
    }
    // 6) Downloads dialog.
    {
        DownloadsDialog dialog(uiContext(), window);
        dialog.show();
        settle(400);
        dialog.grab().save(shots + QStringLiteral("chrome-downloads.png"));
        dialog.hide();
        settle(200);
    }
    // 7) Bookmarks dialog (one bookmark seeded for realistic content).
    m_bookmarks->addBookmark(QStringLiteral("NØR Smoke Hello"),
                             QStringLiteral("http://127.0.0.1:8377/hello"));
    {
        BookmarksDialog dialog(uiContext(), window);
        dialog.show();
        settle(400);
        dialog.grab().save(shots + QStringLiteral("chrome-bookmarks.png"));
        dialog.hide();
        settle(200);
    }

    // 8) Fullscreen.
    window->onFullScreenToggled(true);
    settle(600);
    shot(QStringLiteral("chrome-fullscreen.png"));
    window->onFullScreenToggled(false);
    settle(400);

    // 9) Arabic RTL then French.
    m_languages->setLanguage(QStringLiteral("ar"));
    settle(400);
    loadUrl(QUrl(QStringLiteral("nor://newtab")));
    waitForLoad(window->currentView(), 20000);
    settle(600);
    shot(QStringLiteral("chrome-ar.png"));
    m_languages->setLanguage(QStringLiteral("fr"));
    settle(400);
    loadUrl(QUrl(QStringLiteral("nor://newtab")));
    waitForLoad(window->currentView(), 20000);
    settle(600);
    shot(QStringLiteral("chrome-fr.png"));
    m_languages->setLanguage(QStringLiteral("en"));
    settle(300);

    // 10) Resized (small) window.
    window->resize(940, 640);
    settle(500);
    shot(QStringLiteral("chrome-resized.png"));
    window->resize(1366, 768);
    settle(300);

    // 11) Private window.
    {
        BrowserWindow *priv = createWindow(true);
        priv->resize(1366, 768);
        settle(600);
        if (priv->grab().save(shots + QStringLiteral("chrome-private.png")))
            ++pass;
        else
            ++fail;
        priv->close();
        settle(300);
    }

    window->close();
    settle(300);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// New Tab experience matrix — Brave-inspired backgrounds + glassmorphism.
// ---------------------------------------------------------------------------
int BrowserApplication::runSmokeNewTab(const QString &screenshotDir)
{
    QDir().mkpath(screenshotDir);
    const QString shots = screenshotDir.endsWith(QLatin1Char('/'))
                              ? screenshotDir : screenshotDir + QLatin1Char('/');
    int pass = 0, fail = 0;

    // Automated run: the background-import step hands its path through the
    // action channel instead of opening the native file dialog (the same
    // norNoDialogs gate WebPage requires before honoring `path=`).
    QCoreApplication::instance()->setProperty("norNoDialogs", true);

    auto shot = [this, &shots](const QString &name) {
        if (!m_windows.isEmpty() && m_windows.first())
            m_windows.first()->grab().save(shots + name);
    };
    auto jsonField = [](const QString &json, const char *name) -> QJsonValue {
        const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
        return doc.object().value(QLatin1String(name));
    };
    auto pageAction = [](BrowserWindow *w, const QString &js) {
        if (WebView *v = w->currentView())
            v->page()->runJavaScript(js, [](const QVariant &) {});
    };
    auto reloadNewTab = [this](BrowserWindow *w) {
        if (WebView *v = w->currentView())
            v->load(QUrl(QStringLiteral("nor://newtab")));
        if (w && w->currentView())
            waitForLoad(w->currentView(), 20000);
    };
    auto bodyState = [this](BrowserWindow *w) {
        return probeJson(w->currentView(),
            QStringLiteral("(function(){var b=document.body,i=document.getElementById('bg');"
                           "return JSON.stringify({"
                           "bgOn:b.classList.contains('bg-on'),"
                           "dark:b.classList.contains('dark-bg'),"
                           "light:b.classList.contains('light-bg'),"
                           "noBlur:b.classList.contains('no-blur'),"
                           "src:i?i.getAttribute('src'):'',"
                           "loaded:!!(i&&i.naturalWidth>0),"
                           "tiles:document.querySelectorAll('a.site:not(.add-tile)').length,"
                           "ts:document.getElementById('topsites').style.display!=='none'"
                           "});})()"));
    };

    BrowserWindow *window = createWindow(false);
    window->resize(1366, 768);
    QTest::qWait(500);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(700);

    // ------------------------------------------------------------------
    // 1) DEFAULT background (dark): image actually loads through the
    //    nor://background channel, scheme flags applied, no network.
    // ------------------------------------------------------------------
    QString j = bodyState(window);
    bool ok = jsonField(j, "bgOn").toBool() && jsonField(j, "dark").toBool()
              && jsonField(j, "loaded").toBool()
              && jsonField(j, "src").toString() == QStringLiteral("nor://background/nor-mokka-tree");
    smokeLine("newtab/bg-default-dark", ok, j);
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-bg-default.png"));

    // ------------------------------------------------------------------
    // 2) LIGHT background (Dawn): text scheme flips with the artwork.
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/bg-set?id=nor-zenith';"));
    QTest::qWait(500);
    j = bodyState(window);
    ok = jsonField(j, "bgOn").toBool() && jsonField(j, "light").toBool()
         && jsonField(j, "src").toString() == QStringLiteral("nor://background/nor-zenith");
    smokeLine("newtab/bg-light", ok, j);
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-bg-light.png"));

    // ------------------------------------------------------------------
    // 3) BUSY-DETAIL background (Deep Space): still readable (veil+glass).
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/bg-set?id=nor-nebula';"));
    QTest::qWait(500);
    j = bodyState(window);
    ok = jsonField(j, "bgOn").toBool() && jsonField(j, "loaded").toBool();
    smokeLine("newtab/bg-busy-detail", ok, j);
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-bg-busy.png"));

    // ------------------------------------------------------------------
    // 4) CUSTOM imported image: import pipeline (downscale+save+persist).
    // ------------------------------------------------------------------
    {
        QImage img(1400, 900, QImage::Format_RGB32);
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                const double t = double(y) / img.height();
                img.setPixel(x, y, QColor(int(26 + 30 * t), int(22 + 18 * t),
                                          int(46 + 40 * t)).rgb());
            }
        }
        const QString tmp = QDir::temp().filePath(QStringLiteral("nor-smoke-bg.png"));
        img.save(tmp, "PNG");
        pageAction(window, QStringLiteral(
            "location.href='nor://newtab/action/bg-import?path='"
            "+encodeURIComponent('%1');").arg(tmp));
        QTest::qWait(900);                       // import + reload
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(700);
        j = bodyState(window);
        const QString src = jsonField(j, "src").toString();
        ok = jsonField(j, "bgOn").toBool() && jsonField(j, "loaded").toBool()
             && src.startsWith(QLatin1String("nor://background/custom-"));
        smokeLine("newtab/bg-imported", ok,
                  QStringLiteral("src=%1").arg(src));
        ok ? ++pass : ++fail;
        shot(QStringLiteral("newtab-bg-custom.png"));

        // Persistence: a brand-new window (fresh new-tab page) still uses
        // the imported background — the choice survived on disk.
        reloadNewTab(window);
        j = bodyState(window);
        const bool persisted = jsonField(j, "src").toString()
                                   .startsWith(QLatin1String("nor://background/custom-"));
        const QString savedId = m_config->newTabBackgroundId();
        smokeLine("newtab/bg-persisted", persisted && savedId.startsWith(QLatin1String("custom-")),
                  QStringLiteral("id=%1").arg(savedId));
        (persisted && savedId.startsWith(QLatin1String("custom-"))) ? ++pass : ++fail;
    }

    // ------------------------------------------------------------------
    // 5) BLUR off: fallback class + still rendered; then back on.
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-pref?blur=0';"));
    QTest::qWait(300);
    j = bodyState(window);
    ok = jsonField(j, "noBlur").toBool();
    smokeLine("newtab/blur-off-fallback", ok, j);
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-blur-off.png"));
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-pref?blur=1';"));
    QTest::qWait(300);

    // ------------------------------------------------------------------
    // 6) Search bar: focus + typing NEVER change its geometry (Brave-style
    //    stability), and the customization panel exposes the full gallery.
    // ------------------------------------------------------------------
    j = probeJson(window->currentView(), QStringLiteral(
        "(function(){var f=document.querySelector('form.search');"
        "var r1=f.getBoundingClientRect();"
        "var i=document.getElementById('q');i.focus();"
        "i.value='nor browser polish 2026 typed query';"
        "var r2=f.getBoundingClientRect();"
        "return JSON.stringify({w1:r1.width,h1:r1.height,w2:r2.width,h2:r2.height,"
        "focused:document.activeElement===i,len:i.value.length});})()"));
    ok = jsonField(j, "w1").toDouble() > 0
         && qFuzzyCompare(jsonField(j, "w1").toDouble(), jsonField(j, "w2").toDouble())
         && jsonField(j, "h1").toDouble() == jsonField(j, "h2").toDouble()
         && jsonField(j, "focused").toBool() && jsonField(j, "len").toInt() > 10;
    smokeLine("newtab/search-stable-focus", ok, j);
    ok ? ++pass : ++fail;
    QTest::qWait(400);
    shot(QStringLiteral("newtab-search-focus.png"));

    // ------------------------------------------------------------------
    // 6b) OFFLINE search suggestions: typing "yout" opens the completion
    //     dropdown offering the search action AND site matches — the user
    //     gets "youtube" before finishing the word — with keyboard
    //     selection, Escape closing, and ZERO layout shift.
    // ------------------------------------------------------------------
    j = probeJson(window->currentView(), QStringLiteral(
        "(function(){var f=document.querySelector('form.search');"
        "var r1=f.getBoundingClientRect();"
        "var q=document.getElementById('q');q.value='yout';"
        "q.dispatchEvent(new Event('input'));"
        "var s=document.getElementById('suggest');"
        "var openAfterInput=s.classList.contains('open');"
        "var rows=s.querySelectorAll('.s-row');"
        "var names=[];for(var i=0;i<rows.length;i++)"
        "  names.push(rows[i].querySelector('.s-name').textContent);"
        "q.dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowDown'}));"
        "var selEl=s.querySelector('.s-row.sel');"
        "var selDown=selEl?Array.prototype.indexOf.call(s.children,selEl):-9;"
        "q.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape'}));"
        "var closedAfterEsc=!s.classList.contains('open');"
        "var r2=f.getBoundingClientRect();"
        "q.value='';"
        "return JSON.stringify({"
        "open:openAfterInput,"
        "rows:rows.length,"
        "firstIsSearch:rows.length>0&&names[0]==='yout',"
        "hasYoutube:names.some(function(n){return /youtube/i.test(n);}),"
        "selDown:selDown,"
        "closedAfterEsc:closedAfterEsc,"
        "w1:r1.width,h1:r1.height,w2:r2.width,h2:r2.height});})()"));
    ok = jsonField(j, "open").toBool()
         && jsonField(j, "rows").toInt() >= 2
         && jsonField(j, "firstIsSearch").toBool()
         && jsonField(j, "hasYoutube").toBool()
         && jsonField(j, "selDown").toInt() == 0
         && jsonField(j, "closedAfterEsc").toBool()
         && qFuzzyCompare(jsonField(j, "w1").toDouble(), jsonField(j, "w2").toDouble())
         && jsonField(j, "h1").toDouble() == jsonField(j, "h2").toDouble();
    smokeLine("newtab/suggest-offline", ok, j);
    ok ? ++pass : ++fail;
    // Reopen for the screenshot (visible dropdown over the glass bar).
    pageAction(window, QStringLiteral(
        "var q=document.getElementById('q');q.value='yout';"
        "q.dispatchEvent(new Event('input'));"));
    QTest::qWait(400);
    shot(QStringLiteral("newtab-suggest.png"));
    pageAction(window, QStringLiteral(
        "var q=document.getElementById('q');q.value='';"
        "q.dispatchEvent(new Event('input'));"));

    j = probeJson(window->currentView(), QStringLiteral(
        "(function(){document.getElementById('panel').classList.add('open');"
        "return '1';})()"));
    QTest::qWait(400);
    j = probeJson(window->currentView(), QStringLiteral(
        "(function(){return JSON.stringify({"
        "thumbs:document.querySelectorAll('#gallery .thumb').length,"
        "selected:document.querySelectorAll('#gallery .thumb.selected').length,"
        "slider:!!document.getElementById('opacity'),"
        "blurChk:document.getElementById('chkBlur').checked"
        "});})()"));
    // 20 bundled + 1 imported + 1 "solid color" entry (the expanded
    // gallery; >= keeps the check robust when more bundled art ships).
    ok = jsonField(j, "thumbs").toInt() >= 22
         && jsonField(j, "selected").toInt() == 1
         && jsonField(j, "slider").toBool() && jsonField(j, "blurChk").toBool();
    smokeLine("newtab/customize-panel", ok, j);
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-customize.png"));
    pageAction(window, QStringLiteral(
        "document.getElementById('panel').classList.remove('open');"));

    // ------------------------------------------------------------------
    // 7) Solid color mode: bg-set with an empty id disables the image.
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/bg-set?id=';"));
    QTest::qWait(400);
    j = bodyState(window);
    ok = !jsonField(j, "bgOn").toBool();
    smokeLine("newtab/solid-color-mode", ok, j);
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-solid.png"));

    // ------------------------------------------------------------------
    // 8) RESET: back to the shipped defaults (Mokka Tree, blur on).
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-reset';"));
    QTest::qWait(600);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(700);
    j = bodyState(window);
    ok = jsonField(j, "bgOn").toBool()
         && jsonField(j, "src").toString() == QStringLiteral("nor://background/nor-mokka-tree")
         && !jsonField(j, "noBlur").toBool()
         && jsonField(j, "ts").toBool();   // Top Sites visible again
    smokeLine("newtab/reset-defaults", ok, j);
    ok ? ++pass : ++fail;

    // ------------------------------------------------------------------
    // 9) Top-Sites visibility toggle (live + persisted).
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-pref?topsites=0';"));
    QTest::qWait(300);
    j = bodyState(window);
    ok = !jsonField(j, "ts").toBool();
    smokeLine("newtab/topsites-hidden", ok, j);
    ok ? ++pass : ++fail;
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-pref?topsites=1';"));
    QTest::qWait(300);

    // ------------------------------------------------------------------
    // 10) RTL (Arabic) then French at 1366x768.
    // ------------------------------------------------------------------
    m_languages->setLanguage(QStringLiteral("ar"));
    QTest::qWait(500);
    reloadNewTab(window);
    QTest::qWait(600);
    j = probeJson(window->currentView(), QStringLiteral(
        "(function(){return JSON.stringify({"
        "dir:document.documentElement.getAttribute('dir'),"
        "bgOn:document.body.classList.contains('bg-on'),"
        "tiles:document.querySelectorAll('a.site:not(.add-tile)').length});})()"));
    ok = jsonField(j, "dir").toString() == QLatin1String("rtl")
         && jsonField(j, "bgOn").toBool();
    smokeLine("newtab/rtl-arabic", ok, jsonField(j, "dir").toString());
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-ar.png"));
    m_languages->setLanguage(QStringLiteral("fr"));
    QTest::qWait(500);
    reloadNewTab(window);
    QTest::qWait(600);
    j = probeJson(window->currentView(), QStringLiteral(
        "(function(){return JSON.stringify({"
        "dir:document.documentElement.getAttribute('dir'),"
        "ph:document.getElementById('q').placeholder});})()"));
    ok = jsonField(j, "dir").toString() == QLatin1String("ltr")
         && jsonField(j, "ph").toString().contains(QLatin1String("Rechercher"));
    smokeLine("newtab/french", ok, jsonField(j, "ph").toString());
    ok ? ++pass : ++fail;
    shot(QStringLiteral("newtab-fr.png"));
    m_languages->setLanguage(QStringLiteral("en"));
    QTest::qWait(400);

    // ------------------------------------------------------------------
    // 11) TITLE SYNC: window title == address bar == active tab == the
    //     page actually in the viewport, through success, FAILURE and tab
    //     switches (the "7-Zip title over New Tab content" guard).
    // ------------------------------------------------------------------
    {
        WebView *view = window->currentView();
        view->load(QUrl(QStringLiteral("nor://newtab")));
        waitForLoad(view, 20000);
        QTest::qWait(500);
        const QString hello = QStringLiteral("http://127.0.0.1:8377/hello");
        view->load(QUrl(hello));
        waitForLoad(view, 20000);
        waitForTitle(view, 5000);
        QTest::qWait(400);
        const QString wt = window->windowTitle();
        const QString tt = window->tabWidget()->tabBar()->tabText(0);
        const QString at = window->addressBar() ? window->addressBar()->text() : QString();
        j = probeJson(view, QStringLiteral(
            "(function(){return JSON.stringify({t:document.title,"
            "logo:!!document.querySelector('.logo')});})()"));
        ok = wt.contains(QStringLiteral("NOR Smoke"))
             && tt == jsonField(j, "t").toString()
             && at == hello
             && !jsonField(j, "logo").toBool();
        smokeLine("newtab/titlesync-loaded", ok,
                  QStringLiteral("win='%1' tab='%2' addr='%3'")
                      .arg(wt, tt, at));
        ok ? ++pass : ++fail;
        shot(QStringLiteral("newtab-titlesync-loaded.png"));

        // Switch to a fresh New Tab: every surface agrees on "New Tab".
        window->openInNewForegroundTab(QUrl());
        QTest::qWait(800);
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(500);
        const QString wtNt = window->windowTitle();
        const QString ttNt = window->tabWidget()->tabBar()->tabText(
            window->tabWidget()->currentIndex());
        const QString atNt = window->addressBar() ? window->addressBar()->text() : QString();
        j = probeJson(window->currentView(), QStringLiteral(
            "(function(){return JSON.stringify({logo:!!document.querySelector('.logo'),"
            "t:document.title});})()"));
        ok = wtNt.startsWith(QStringLiteral("New Tab"))
             && ttNt == QStringLiteral("New Tab")
             && atNt.isEmpty()
             && jsonField(j, "logo").toBool();
        smokeLine("newtab/titlesync-newtab", ok,
                  QStringLiteral("win='%1' tab='%2' addr='%3'")
                      .arg(wtNt, ttNt, atNt));
        ok ? ++pass : ++fail;
        shot(QStringLiteral("newtab-titlesync-newtab.png"));

        // Switch BACK to the hello tab: the full loaded-page state is
        // restored on every surface at once.
        window->tabWidget()->setCurrentIndex(0);
        QTest::qWait(800);
        const QString wtBack = window->windowTitle();
        const QString ttBack = window->tabWidget()->tabBar()->tabText(0);
        const QString atBack = window->addressBar() ? window->addressBar()->text() : QString();
        j = probeJson(window->currentView(), QStringLiteral(
            "(function(){return JSON.stringify({t:document.title});})()"));
        ok = wtBack.contains(QStringLiteral("NOR Smoke"))
             && ttBack == jsonField(j, "t").toString()
             && atBack == hello;
        smokeLine("newtab/titlesync-switchback", ok,
                  QStringLiteral("win='%1' tab='%2' addr='%3'")
                      .arg(wtBack, ttBack, atBack));
        ok ? ++pass : ++fail;

        // FAILED navigation LAST (the tab keeps the error page): no stale
        // title survives — the "7-Zip title over New Tab content" guard.
        view = window->currentView();
        const QString dead = QStringLiteral("http://nonexistent.invalid/x");
        view->load(QUrl(dead));
        waitForLoad(view, 8000);
        QTest::qWait(600);
        const QString wtFail = window->windowTitle();
        const QString ttFail = window->tabWidget()->tabBar()->tabText(0);
        const bool noStale = !wtFail.contains(QStringLiteral("NOR Smoke"))
                             && !ttFail.contains(QStringLiteral("NOR Smoke"));
        const QString atFail = window->addressBar() ? window->addressBar()->text() : QString();
        const bool addrSynced = atFail == window->currentView()->page()->url().toString()
                                || atFail.isEmpty();
        ok = noStale && addrSynced;
        smokeLine("newtab/titlesync-failed-load", ok,
                  QStringLiteral("win='%1' tab='%2' addr='%3'")
                      .arg(wtFail, ttFail, atFail));
        ok ? ++pass : ++fail;
        shot(QStringLiteral("newtab-titlesync-failed.png"));
    }

    window->close();
    QTest::qWait(300);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// ---------------------------------------------------------------------------
// runSmokeShowcase — the Final-Polish visual matrix, WITH REAL TILES.
//
// The plain newtab suite runs on a scratch profile (no history), so the
// tiles never render. This mode seeds a realistic history — including the
// duplicate-site patterns the user reported (many paths on one service,
// www/bare spellings) — captures favicons, then photographs the finished
// page over every background family, with the suggestion dropdown open,
// with the customize panel open, in solid mode and in AR/FR/EN.
// ---------------------------------------------------------------------------
int BrowserApplication::runSmokeShowcase(const QString &screenshotDir)
{
    QDir().mkpath(screenshotDir);
    const QString shots = screenshotDir.endsWith(QLatin1Char('/'))
                              ? screenshotDir : screenshotDir + QLatin1Char('/');
    int pass = 0, fail = 0;

    auto shot = [this, &shots](const QString &name) {
        if (!m_windows.isEmpty() && m_windows.first())
            m_windows.first()->grab().save(shots + name);
    };
    auto jsonField = [](const QString &json, const char *name) -> QJsonValue {
        const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
        return doc.object().value(QLatin1String(name));
    };
    auto pageAction = [](BrowserWindow *w, const QString &js) {
        if (WebView *v = w->currentView())
            v->page()->runJavaScript(js, [](const QVariant &) {});
    };
    auto reloadNewTab = [this](BrowserWindow *w) {
        if (WebView *v = w->currentView())
            v->load(QUrl(QStringLiteral("nor://newtab")));
        if (w && w->currentView())
            waitForLoad(w->currentView(), 20000);
    };
    auto bodyState = [this](BrowserWindow *w) {
        return probeJson(w->currentView(),
            QStringLiteral("(function(){var b=document.body,i=document.getElementById('bg');"
                           "var tiles=[].map.call(document.querySelectorAll('a.site:not(.add-tile)'),"
                           "function(a){return new URL(a.href).host;});"
                           "var bases={};var dup=0;"
                           "tiles.forEach(function(h){"
                           "  var p=h.replace(/^www\\./,'').split('.');"
                           "  var b2=p.slice(-2).join('.');"
                           "  if(bases[b2])dup++;else bases[b2]=1;});"
                           "return JSON.stringify({"
                           "bgOn:b.classList.contains('bg-on'),"
                           "dark:b.classList.contains('dark-bg'),"
                           "light:b.classList.contains('light-bg'),"
                           "noBlur:b.classList.contains('no-blur'),"
                           "loaded:!!(i&&i.naturalWidth>0),"
                           "tiles:tiles.length,dup:dup,"
                           "favicons:document.querySelectorAll('a.site img').length"
                           "});})()"));
    };
    auto setBg = [&pageAction](BrowserWindow *w, const char *id) {
        pageAction(w, QStringLiteral(
            "location.href='nor://newtab/action/bg-set?id=%1';")
            .arg(QString::fromLatin1(id)));
    };

    // ---- seed: a believable week of browsing, WITH the duplicate traps ----
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    auto seed = [this](const char *url, const char *title, int visits, qint64 when) {
        for (int i = 0; i < visits; ++i)
            m_history->addVisit(QString::fromLatin1(url), QString::fromLatin1(title), when);
    };
    // YouTube via many deep links (the "same site many URLs" trap).
    seed("https://www.youtube.com/", "YouTube", 18, now - 2 * 86400);
    seed("https://www.youtube.com/watch?v=dQw4w9WgXcQ", "Rick Astley - Never Gonna Give You Up", 4, now - 86400);
    seed("https://www.youtube.com/shorts/x", "YouTube Shorts", 3, now - 86400);
    seed("https://m.youtube.com/", "YouTube", 2, now - 3 * 86400);
    // GitHub + deep link (path-merge trap).
    seed("https://github.com/", "GitHub", 14, now - 86400);
    seed("https://github.com/nor-browser", "NOR Repo", 5, now - 2 * 86400);
    // Wikipedia www/bare spellings.
    seed("https://www.wikipedia.org/", "Wikipedia", 9, now - 4 * 86400);
    seed("https://wikipedia.org/", "Wikipedia", 3, now - 5 * 86400);
    // Stack Overflow, Reddit, 7-Zip (user-reported duplicate), one stale.
    seed("https://stackoverflow.com/", "Stack Overflow", 8, now - 86400);
    seed("https://stackoverflow.com/questions/tagged/qt", "qt - Stack Overflow", 2, now - 2 * 86400);
    seed("https://www.reddit.com/", "Reddit", 7, now - 3 * 86400);
    seed("https://www.7-zip.org/", "7-Zip", 5, now - 6 * 86400);
    seed("https://www.7-zip.org/download.html", "7-Zip Download", 3, now - 6 * 86400);
    seed("https://old.stale.example/", "Ancient", 60, now - 500 * 86400);
    QTest::qWait(500);   // debounce the Top-Sites refresh

    // ---- favicons: five distinct, plausible marks (rounded tile + glyph) --
    if (m_favicons) {
        struct FavSeed { const char *url; QColor color; const char *letter; };
        const FavSeed favs[] = {
            { "https://www.youtube.com/", QColor(0xff, 0x00, 0x00), "Y" },
            { "https://github.com/",     QColor(0x24, 0x29, 0x2e), "G" },
            { "https://www.wikipedia.org/", QColor(0x11, 0x11, 0x11), "W" },
            { "https://stackoverflow.com/", QColor(0xf4, 0x80, 0x24), "S" },
            { "https://www.reddit.com/", QColor(0xff, 0x45, 0x00), "R" },
        };
        for (const FavSeed &f : favs) {
            QPixmap pm(64, 64);
            pm.fill(Qt::transparent);
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setBrush(f.color);
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(4, 4, 56, 56, 14, 14);
            p.setPen(QColor(255, 255, 255, 230));
            QFont font = p.font();
            font.setPixelSize(34);
            font.setBold(true);
            p.setFont(font);
            p.drawText(pm.rect(), Qt::AlignCenter, QString::fromLatin1(f.letter));
            p.end();
            m_favicons->capture(QIcon(pm), QUrl(QString::fromLatin1(f.url)));
        }
        QTest::qWait(300);
    }

    BrowserWindow *window = createWindow(false);
    window->resize(1366, 768);
    QTest::qWait(500);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(800);

    // ------------------------------------------------------------------
    // A) Every background family WITH real tiles. The no-duplicate
    //    guarantee is asserted on every single shot (dup must stay 0).
    // ------------------------------------------------------------------
    struct BgCase { const char *id; const char *file; bool dark; };
    const BgCase cases[] = {
        { "nor-mokka-tree", "showcase-mokka-tree.png", true }, // user-provided default
        { "nor-graphite", "showcase-graphite.png", true  },
        { "nor-nebula",   "showcase-nebula.png",   true  },  // busy space
        { "nor-aurora",   "showcase-aurora.png",   true  },  // nature/abstract
        { "nor-ridge",    "showcase-ridge.png",    true  },  // cinematic
        { "nor-slate",    "showcase-slate.png",    true  },  // minimal tech
        { "nor-dune",     "showcase-dune.png",     true  },  // warm dusk
        { "nor-zenith",   "showcase-zenith.png",   false },  // light
        { "nor-mesh",     "showcase-mesh.png",     false },  // light minimal
    };
    for (const BgCase &c : cases) {
        setBg(window, c.id);
        QTest::qWait(700);
        reloadNewTab(window);
        QTest::qWait(600);
        const QString j = bodyState(window);
        const bool ok = jsonField(j, "bgOn").toBool()
                        && jsonField(j, "loaded").toBool()
                        && (c.dark ? jsonField(j, "dark").toBool()
                                   : jsonField(j, "light").toBool())
                        && jsonField(j, "tiles").toInt() >= 6
                        && jsonField(j, "dup").toInt() == 0;
        smokeLine(QStringLiteral("showcase/bg-%1").arg(QString::fromLatin1(c.id)), ok, j);
        ok ? ++pass : ++fail;
        shot(QString::fromLatin1(c.file));
    }

    // ------------------------------------------------------------------
    // B) Suggestions over glass: typing a PARTIAL word ("yout") offers
    //    the completion before the word is finished, on the busy space
    //    background, with tiles behind. Also a multi-match query ("g").
    // ------------------------------------------------------------------
    setBg(window, "nor-nebula");
    QTest::qWait(400);
    reloadNewTab(window);
    QTest::qWait(600);
    {
        const QString j = probeJson(window->currentView(), QStringLiteral(
            "(function(){var q=document.getElementById('q');q.focus();"
            "q.value='yout';q.dispatchEvent(new Event('input'));"
            "var s=document.getElementById('suggest');"
            "var rows=s.querySelectorAll('.s-row');"
            "var names=[];for(var i=0;i<rows.length;i++)"
            "  names.push(rows[i].querySelector('.s-name').textContent);"
            "return JSON.stringify({open:s.classList.contains('open'),"
            "rows:rows.length,names:names,"
            "hasYoutube:names.some(function(n){return /youtube/i.test(n);})});})()"));
        const bool ok = jsonField(j, "open").toBool()
                        && jsonField(j, "rows").toInt() >= 2
                        && jsonField(j, "hasYoutube").toBool();
        smokeLine("showcase/suggest-yout", ok, j);
        ok ? ++pass : ++fail;
        QTest::qWait(400);
        shot(QStringLiteral("showcase-suggest-yout.png"));

        const QString j2 = probeJson(window->currentView(), QStringLiteral(
            "(function(){var q=document.getElementById('q');"
            "q.value='g';q.dispatchEvent(new Event('input'));"
            "var s=document.getElementById('suggest');"
            "return JSON.stringify({rows:s.querySelectorAll('.s-row').length});})()"));
        const bool ok2 = jsonField(j2, "rows").toInt() >= 4;
        smokeLine("showcase/suggest-multi", ok2, j2);
        ok2 ? ++pass : ++fail;
        QTest::qWait(400);
        shot(QStringLiteral("showcase-suggest-g.png"));
        pageAction(window, QStringLiteral(
            "var q=document.getElementById('q');q.value='';"
            "q.dispatchEvent(new Event('input'));"));
    }

    // ------------------------------------------------------------------
    // C) Customize panel open on a light background (readability of the
    //    controls themselves, thumbs selected, sliders present).
    // ------------------------------------------------------------------
    setBg(window, "nor-zenith");
    QTest::qWait(400);
    reloadNewTab(window);
    QTest::qWait(600);
    pageAction(window, QStringLiteral(
        "document.getElementById('panel').classList.add('open');"));
    QTest::qWait(500);
    {
        const QString j = probeJson(window->currentView(), QStringLiteral(
            "(function(){return JSON.stringify({"
            "thumbs:document.querySelectorAll('#gallery .thumb').length,"
            "selected:document.querySelectorAll('#gallery .thumb.selected').length,"
            "slider:!!document.getElementById('opacity'),"
            "blurChk:document.getElementById('chkBlur').checked,"
            "sitesChk:document.getElementById('chkSites').checked});})()"));
        const bool ok = jsonField(j, "thumbs").toInt() >= 21
                        && jsonField(j, "selected").toInt() == 1
                        && jsonField(j, "slider").toBool()
                        && jsonField(j, "blurChk").toBool()
                        && jsonField(j, "sitesChk").toBool();
        smokeLine("showcase/customize-panel", ok, j);
        ok ? ++pass : ++fail;
        shot(QStringLiteral("showcase-customize.png"));
        pageAction(window, QStringLiteral(
            "document.getElementById('panel').classList.remove('open');"));
    }

    // ------------------------------------------------------------------
    // D) Solid color mode + blur-off fallback, still with tiles.
    // ------------------------------------------------------------------
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/bg-set?id=';"));
    QTest::qWait(500);
    reloadNewTab(window);
    QTest::qWait(600);
    {
        const QString j = bodyState(window);
        const bool ok = !jsonField(j, "bgOn").toBool()
                        && jsonField(j, "tiles").toInt() >= 6
                        && jsonField(j, "dup").toInt() == 0;
        smokeLine("showcase/solid-mode", ok, j);
        ok ? ++pass : ++fail;
        shot(QStringLiteral("showcase-solid.png"));
    }
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-pref?blur=0';"));
    QTest::qWait(300);
    {
        const QString j = bodyState(window);
        const bool ok = jsonField(j, "noBlur").toBool()
                        && jsonField(j, "tiles").toInt() >= 6;
        smokeLine("showcase/blur-off", ok, j);
        ok ? ++pass : ++fail;
        shot(QStringLiteral("showcase-blur-off.png"));
        pageAction(window, QStringLiteral(
            "location.href='nor://newtab/action/newtab-pref?blur=1';"));
        QTest::qWait(300);
    }

    // ------------------------------------------------------------------
    // E) Arabic (RTL) and French with tiles + suggestions.
    // ------------------------------------------------------------------
    m_languages->setLanguage(QStringLiteral("ar"));
    QTest::qWait(500);
    reloadNewTab(window);
    QTest::qWait(600);
    {
        const QString j = probeJson(window->currentView(), QStringLiteral(
            "(function(){var q=document.getElementById('q');"
            "q.value='يوت';q.dispatchEvent(new Event('input'));"
            "var s=document.getElementById('suggest');"
            "return JSON.stringify({"
            "dir:document.documentElement.getAttribute('dir'),"
            "tiles:document.querySelectorAll('a.site:not(.add-tile)').length,"
            "open:s.classList.contains('open')});})()"));
        const bool ok = jsonField(j, "dir").toString() == QLatin1String("rtl")
                        && jsonField(j, "tiles").toInt() >= 6;
        smokeLine("showcase/rtl-arabic", ok, j);
        ok ? ++pass : ++fail;
        QTest::qWait(400);
        shot(QStringLiteral("showcase-ar.png"));
        pageAction(window, QStringLiteral(
            "var q=document.getElementById('q');q.value='';"
            "q.dispatchEvent(new Event('input'));"));
    }
    m_languages->setLanguage(QStringLiteral("fr"));
    QTest::qWait(500);
    reloadNewTab(window);
    QTest::qWait(600);
    {
        const QString j = probeJson(window->currentView(), QStringLiteral(
            "(function(){return JSON.stringify({"
            "dir:document.documentElement.getAttribute('dir'),"
            "ph:document.getElementById('q').placeholder,"
            "tiles:document.querySelectorAll('a.site:not(.add-tile)').length});})()"));
        const bool ok = jsonField(j, "dir").toString() == QLatin1String("ltr")
                        && jsonField(j, "ph").toString().contains(QLatin1String("Rechercher"))
                        && jsonField(j, "tiles").toInt() >= 6;
        smokeLine("showcase/french", ok, j);
        ok ? ++pass : ++fail;
        shot(QStringLiteral("showcase-fr.png"));
    }
    m_languages->setLanguage(QStringLiteral("en"));
    QTest::qWait(400);

    // ---- leave the profile in the shipped default state ----
    pageAction(window, QStringLiteral(
        "location.href='nor://newtab/action/newtab-reset';"));
    QTest::qWait(600);
    reloadNewTab(window);
    QTest::qWait(500);
    {
        const QString j = bodyState(window);
        const bool ok = jsonField(j, "bgOn").toBool()
                        && !jsonField(j, "noBlur").toBool()
                        && jsonField(j, "tiles").toInt() >= 6
                        && jsonField(j, "dup").toInt() == 0;
        smokeLine("showcase/reset-defaults", ok, j);
        ok ? ++pass : ++fail;
        shot(QStringLiteral("showcase-reset.png"));
    }

    window->close();
    QTest::qWait(300);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// ------------------------------------------------------------ smoke: tabs --
// Tab management end-to-end (v1.2): the X button, middle-click close, the
// Ctrl+T / Ctrl+W / Ctrl+Shift+T shortcuts, neighbor selection after
// closing, last-tab window handling (the APPLICATION must survive closing
// the last tab of a non-last window), close-button lifetime under churn,
// and a JavaScript console that stays clean on the internal New Tab page.

namespace {
// Counts the JSCONSOLE lines emitted by WebPage::javaScriptConsoleMessage
// while a smoke mode runs (errors + warnings; info only with the env var
// set, so it is not counted).
struct ConsoleTap
{
    int errors = 0;
    int warnings = 0;
    QtMessageHandler previous = nullptr;

    static ConsoleTap *self()
    {
        static ConsoleTap counter;
        return &counter;
    }

    static void handler(QtMsgType type, const QMessageLogContext &context,
                        const QString &message)
    {
        ConsoleTap *counter = self();
        if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
            if (message.startsWith(QLatin1String("JSCONSOLE error")))
                ++counter->errors;
            else if (message.startsWith(QLatin1String("JSCONSOLE warning")))
                ++counter->warnings;
        }
        if (counter->previous)
            counter->previous(type, context, message);
    }

    void install()
    {
        errors = 0;
        warnings = 0;
        previous = qInstallMessageHandler(handler);
    }

    void restore()
    {
        qInstallMessageHandler(previous);
        previous = nullptr;
    }
};
} // namespace

int BrowserApplication::runSmokeTabs(const QString &baseUrl)
{
    int pass = 0, fail = 0;
    auto check = [&pass, &fail](const char *name, bool ok, const QString &detail = QString()) {
        smokeLine(name, ok, detail);
        ok ? ++pass : ++fail;
    };
    // QAction shortcuts (WindowShortcut context) only fire when the key
    // event is delivered inside the ACTIVE window: raise the window and
    // send the events to whatever real widget holds focus (the WebEngine
    // view once a page has been clicked into, otherwise the window).
    auto keyPress = [](BrowserWindow *w, int key, Qt::KeyboardModifiers mods) {
        w->raise();
        w->activateWindow();
        w->setFocus();
        QTest::qWait(150);
        QWidget *receiver = QApplication::focusWidget();
        if (!receiver || receiver->window() != w)
            receiver = w;
        QTest::keyClick(receiver, key, mods);
    };

    ConsoleTap::self()->install();

    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/hello")));
    // Keep interactive controls inside the active Wayland screen. The
    // shared smoke desktop is 1200px wide; a 1366px test window leaves the
    // new-tab button outside the compositor's pointer area.
    window->resize(1100, 680);
    QTest::qWait(500);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(400);

    QTabBar *bar = window->tabWidget()->tabBar();

    // 1) A real X button is attached to every tab.
    {
        bool allPresent = true;
        for (int i = 0; i < bar->count(); ++i)
            allPresent = allPresent && bar->tabButton(i, QTabBar::RightSide) != nullptr;
        check("tabs/x-button-present", allPresent && bar->count() == 1,
              QStringLiteral("tabs=%1").arg(bar->count()));
    }

    // 2) Five tabs: two via the API, one via Ctrl+T, one via the + button.
    {
        window->openInNewBackgroundTab(QUrl(QStringLiteral("nor://newtab")));
        window->openInNewBackgroundTab(QUrl(QStringLiteral("nor://newtab")));
        QTest::qWait(300);
        keyPress(window, Qt::Key_T, Qt::ControlModifier);
        QTest::qWait(300);
        // Activate the strip's + button. QTest mouse events on this child
        // widget are ignored by the Wayland compositor, so use the button's
        // own click action and keep checking that it opens a real fifth tab.
        QToolButton *plus = window->findChild<QToolButton *>(
            QStringLiteral("newTabButton"));
        QString plusState = QStringLiteral("missing");
        if (plus) {
            plusState = QStringLiteral("visible=%1 enabled=%2 geom=%3,%4,%5,%6")
                .arg(plus->isVisible()).arg(plus->isEnabled())
                .arg(plus->geometry().x()).arg(plus->geometry().y())
                .arg(plus->width()).arg(plus->height());
            plus->click();
            QTest::qWait(300);
        }
        check("tabs/open-five", bar->count() == 5,
              QStringLiteral("tabs=%1 plus=%2").arg(bar->count()).arg(plusState));
    }

    // 3) Close via the real X button (tab 2, non-current) + the neighbor
    //    becomes current when the CURRENT tab is closed by its X.
    {
        window->tabWidget()->setCurrentIndex(2);
        QTest::qWait(200);
        QWidget *x = bar->tabButton(2, QTabBar::RightSide);
        QTest::mouseClick(x, Qt::LeftButton);
        QTest::qWait(300);
        const int afterApiClose = bar->count();
        window->tabWidget()->setCurrentIndex(1);
        QTest::qWait(200);
        QWidget *x2 = bar->tabButton(1, QTabBar::RightSide);
        QTest::mouseClick(x2, Qt::LeftButton);
        QTest::qWait(300);
        const int afterCurrentClose = bar->count();
        // Closing current tab 1 of 0..3 selects its right neighbor (2).
        check("tabs/x-close", afterApiClose == 4 && afterCurrentClose == 3,
              QStringLiteral("count=%1 current=%2")
                  .arg(afterCurrentClose).arg(bar->currentIndex()));
        check("tabs/neighbor-selected", bar->currentIndex() == 1,
              QStringLiteral("current=%1").arg(bar->currentIndex()));
    }

    // 4) Middle-click close on a tab.
    {
        const int before = bar->count();
        const QRect rect = bar->tabRect(0);
        QTest::mouseClick(bar, Qt::MiddleButton, Qt::NoModifier, rect.center());
        QTest::qWait(300);
        check("tabs/middle-click-close", bar->count() == before - 1,
              QStringLiteral("%1 -> %2").arg(before).arg(bar->count()));
    }

    // 5) Ctrl+W closes, Ctrl+Shift+T reopens the last closed URL.
    {
        // Park one tab on a REAL, distinguishable URL.
        window->openInNewForegroundTab(QUrl(baseUrl + QStringLiteral("/links")));
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(300);
        const int withLinks = bar->count();
        keyPress(window, Qt::Key_W, Qt::ControlModifier);
        QTest::qWait(400);
        const int closed = bar->count();
        keyPress(window, Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::qWait(700);
        const int reopened = bar->count();
        const QString url = window->currentView()->page()->url().toString();
        check("tabs/ctrl-w", closed == withLinks - 1,
              QStringLiteral("%1 -> %2").arg(withLinks).arg(closed));
        check("tabs/ctrl-shift-t", reopened == withLinks && url.endsWith(QLatin1String("/links")),
              QStringLiteral("url=%1").arg(url));
    }

    // 6) Open/close churn: counts stay stable, close buttons never leak.
    {
        const int baseline = bar->count();
        bool stable = true;
        for (int i = 0; i < 10; ++i) {
            window->openInNewForegroundTab(QUrl(QStringLiteral("nor://newtab")));
            QTest::qWait(120);
            window->closeCurrentTab();
            QTest::qWait(120);
            stable = stable && bar->count() == baseline;
        }
        const QList<QToolButton *> orphans =
            bar->findChildren<QToolButton *>(QStringLiteral("tabCloseButton"));
        check("tabs/churn-stability", stable,
              QStringLiteral("count=%1 buttons=%2").arg(bar->count()).arg(orphans.size()));
        check("tabs/no-close-button-leak", orphans.size() == bar->count(),
              QStringLiteral("buttons=%1 tabs=%2").arg(orphans.size()).arg(bar->count()));
    }

    // 7) Last tab of a NON-last window closes the WINDOW; the application
    //    (and the first window) survives.
    {
        QPointer<BrowserWindow> second = createWindow(false);
        second->resize(1100, 700);
        QTest::qWait(600);
        const int windowsBefore = m_windows.size();
        // Bounded loop: a broken Ctrl+W must fail the test, not hang it.
        for (int guard = 0; second && guard < 12 && second->tabWidget()->count() > 0;
             ++guard) {
            keyPress(second, Qt::Key_W, Qt::ControlModifier);
            QTest::qWait(300);
        }
        QTest::qWait(400);
        const int windowsAfter = m_windows.size();
        check("tabs/last-tab-closes-window",
              !second && windowsAfter == windowsBefore - 1,
              QStringLiteral("windows %1 -> %2").arg(windowsBefore).arg(windowsAfter));
        check("tabs/app-remains-open",
              !m_windows.isEmpty() && m_windows.first() && m_windows.first()->isVisible(),
              QStringLiteral("windows=%1").arg(windowsAfter));
    }

    // 8) The internal New Tab page stayed JavaScript-clean throughout.
    {
        ConsoleTap *console = ConsoleTap::self();
        console->restore();
        QTest::qWait(200);
        check("tabs/js-console-clean", console->errors == 0 && console->warnings == 0,
              QStringLiteral("errors=%1 warnings=%2")
                  .arg(console->errors).arg(console->warnings));
    }

    window->close();
    QTest::qWait(300);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// -------------------------------------------------------- smoke: console --
// JavaScript console end-to-end (v1.2). Two guarantees:
//   1) Site-side errors are SURFACED, never swallowed: the legacy-jQuery
//      fixture (real jQuery 4.1.0) issues the two errors QA observed on
//      real websites ($.isArray removed in jQuery 3, .selectmenu being a
//      jQuery-UI widget); both must land in the captured console while
//      the page itself still loads and works through its native control.
//   2) NØR's OWN pages (nor://newtab) stay JavaScript-error-free.

int BrowserApplication::runSmokeConsole(const QString &baseUrl)
{
    int pass = 0, fail = 0;
    auto check = [&pass, &fail](const char *name, bool ok, const QString &detail = QString()) {
        smokeLine(name, ok, detail);
        ok ? ++pass : ++fail;
    };

    ConsoleTap::self()->install();

    // ---- 1) the legacy jQuery fixture -------------------------------------
    BrowserWindow *window = createWindow(false, QUrl(baseUrl + QStringLiteral("/legacy-jquery")));
    window->resize(1200, 800);
    const bool loaded = waitForLoad(window->currentView(), 20000);
    QTest::qWait(1200);

    QString fixtureLog;
    window->currentView()->page()->runJavaScript(
        QStringLiteral("(window.__norLegacyFixtureDone ? document.getElementById('log').textContent : 'not-finished')"),
        [&fixtureLog](const QVariant &v) { fixtureLog = v.toString(); });
    QElapsedTimer logWait;
    logWait.start();
    while (fixtureLog.isEmpty() && logWait.elapsed() < 8000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);

    ConsoleTap *tap = ConsoleTap::self();
    tap->restore();
    QTest::qWait(200);

    // The page completed: both obsolete calls threw (surfaced by the
    // browser), Array.isArray works, the native select works.
    const bool pageOk = fixtureLog.contains(QLatin1String("$.isArray threw"))
                        && fixtureLog.contains(QLatin1String("Array.isArray([1,2,3]) = true"))
                        && fixtureLog.contains(QLatin1String(".selectmenu threw"))
                        && fixtureLog.contains(QLatin1String("native select works: true"));
    check("console/legacy-page-executed", loaded && pageOk,
          QStringLiteral("log: %1").arg(fixtureLog.replace(QLatin1Char('\n'),
                                                           QLatin1String(" | "))));

    // Exactly the two site-side errors were surfaced (not one more, not
    // zero — the browser must neither swallow nor invent errors).
    check("console/legacy-errors-surfaced", tap->errors == 2 && tap->warnings == 0,
          QStringLiteral("errors=%1 warnings=%2")
              .arg(tap->errors).arg(tap->warnings));

    // ---- 2) our own New Tab page stays clean -------------------------------
    tap->install();
    window->currentView()->load(QUrl(QStringLiteral("nor://newtab")));
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(1200);
    tap->restore();
    check("console/newtab-clean", tap->errors == 0 && tap->warnings == 0,
          QStringLiteral("errors=%1 warnings=%2").arg(tap->errors).arg(tap->warnings));

    window->close();
    QTest::qWait(300);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// -------------------------------------------------------- smoke: persist --
// Restart persistence (v1.2 QA scenario): the runner launches this mode
// TWICE against the same profile home —
//   nor-browser --smoke-persist seed   (apply changes through the REAL
//                                       new-tab page: a distinct background
//                                       + a pinned shortcut)
//   nor-browser --smoke-persist verify (fresh process: everything seeded
//                                       must still be there)
// proving the New Tab customization and the shortcuts survive a real
// application restart (QSettings + Top-Sites state file + background
// gallery, no in-memory shortcuts).

int BrowserApplication::runSmokePersist(const QString &phase)
{
    int pass = 0, fail = 0;
    auto check = [&pass, &fail](const char *name, bool ok, const QString &detail = QString()) {
        smokeLine(name, ok, detail);
        ok ? ++pass : ++fail;
    };

    BrowserWindow *window = createWindow(false);
    window->resize(1280, 780);
    waitForLoad(window->currentView(), 20000);
    QTest::qWait(700);

    auto pageState = [window]() {
        return probeJson(window->currentView(), QStringLiteral(
            "(function(){var P=window.P||{};"
            "var S=window.SITES||[];"
            "var tiles=S.map(function(s){return s.url+'|'+s.title+'|'+(s.pinned?1:0);});"
            "return JSON.stringify({"
            "bg:P.bgEnabled&&P.bgUrl?P.bgUrl:'',"
            "tiles:tiles.length,"
            "first:tiles[0]||''});})()"));
    };

    if (phase == QLatin1String("seed")) {
        // Apply two user-visible changes through the page's own action
        // channel (exactly what a click in the customize panel and the
        // "Add shortcut" dialog do).
        window->currentView()->page()->runJavaScript(
            QStringLiteral("location.href='nor://newtab/action/bg-set?id=nor-aurora';"),
            [](const QVariant &) {});
        QTest::qWait(900);
        window->currentView()->load(QUrl(QStringLiteral("nor://newtab")));
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(500);
        window->currentView()->page()->runJavaScript(
            QStringLiteral("location.href='nor://newtab/action/pin?url=https%3A%2F%2Fpersist.example%2F&title=Persistence%20Check';"),
            [](const QVariant &) {});
        QTest::qWait(900);
        window->currentView()->load(QUrl(QStringLiteral("nor://newtab")));
        waitForLoad(window->currentView(), 20000);
        QTest::qWait(500);
        const QString j = pageState();
        const QJsonDocument doc = QJsonDocument::fromJson(j.toUtf8());
        const bool bgOk = doc.object().value(QLatin1String("bg")).toString()
                              .endsWith(QLatin1String("nor-aurora"));
        const bool tileOk = doc.object().value(QLatin1String("first")).toString()
                                .startsWith(QLatin1String("https://persist.example/"));
        check("persist/seed-applied", bgOk && tileOk,
              QStringLiteral("bg=%1 first=%2")
                  .arg(doc.object().value(QLatin1String("bg")).toString(),
                       doc.object().value(QLatin1String("first")).toString()));
    } else if (phase == QLatin1String("verify")) {
        // FRESH PROCESS: everything the seed run left behind must be here.
        const QString j = pageState();
        const QJsonDocument doc = QJsonDocument::fromJson(j.toUtf8());
        const QString bg = doc.object().value(QLatin1String("bg")).toString();
        const QString first = doc.object().value(QLatin1String("first")).toString();
        const bool bgOk = bg.endsWith(QLatin1String("nor-aurora"));
        const bool tileOk = first.startsWith(QLatin1String("https://persist.example/"))
                            && first.contains(QLatin1String("Persistence Check"))
                            && first.endsWith(QLatin1String("|1"));
        check("persist/shortcut-survives-restart", tileOk,
              QStringLiteral("first=%1").arg(first));
        check("persist/background-survives-restart", bgOk,
              QStringLiteral("bg=%1").arg(bg));
    } else {
        check("persist/phase", false,
              QStringLiteral("unknown phase '%1' (use seed|verify)").arg(phase));
    }

    window->close();
    QTest::qWait(300);
    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}

// ---------------------------------------------------------------- safebrowsing ----

/*
 * Safe Browsing end-to-end (v1.3): a custom rule for the IANA-reserved
 * test host "blocked.example.org" (never resolves, never a real site)
 * drives every enforcement path against the local test server:
 *   - direct typed navigation  -> branded nor://blocked page
 *   - link click               -> blocked page
 *   - HTTP 30x redirect        -> blocked page
 *   - target=_blank popup      -> blocked page in a NEW TAB
 *   - embedded <iframe>        -> frame hard-blocked, parent intact
 *   - private window           -> blocked as well
 *   - whitelist entry          -> wins over the block
 *   - master switch off        -> allowed through
 *   - blocked-page buttons     -> Back / Home actually navigate
 *   - statistics               -> aggregate counters incremented
 * The category-list database is NOT touched: the custom rule exercises
 * the identical merged-index + decision path used for downloaded lists.
 */
int BrowserApplication::runSmokeSafeBrowsing(const QString &baseUrl,
                                             const QString &screenshotDir)
{
    int pass = 0, fail = 0;
    const QString blockedHost = QStringLiteral("blocked.example.org");
    const QUrl blockedUrl(QStringLiteral("http://blocked.example.org/page"));

    // --- Seed the deterministic policy -------------------------------------
    m_config->setSafeBrowsingEnabled(true);
    m_config->setSafeBrowsingWhitelist({});
    m_config->setSafeBrowsingCustomBlocked({ blockedHost });
    // The engine refreshes its policy snapshot from AppConfig::changed
    // (wired in createServices); give the queued refresh a beat.
    QTest::qWait(200);
    const bool engineReady = m_safeBrowsing
        && m_safeBrowsing->evaluate(blockedUrl).blocked;
    smokeLine("safebrowsing/rule-active", engineReady,
              QStringLiteral("host=%1").arg(blockedHost));
    engineReady ? ++pass : ++fail;

    auto onPageBlocked = [](WebView *view) {
        QTest::qWait(400);
        QApplication::processEvents(QEventLoop::AllEvents, 100);
        return SafeBrowsing::SafeBrowsingEngine::isBlockedPageUrl(view->page()->url());
    };
    auto openAndCheck = [&](const char *name, const QUrl &url, bool wantBlocked) {
        BrowserWindow *window = createWindow(false, url);
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(700);          // the blocked-page load is a second load
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool blocked = onPageBlocked(view);
        const bool ok = blocked == wantBlocked;
        smokeLine(QLatin1String(name), ok,
                  QStringLiteral("url=%1 blocked=%2 want=%3")
                      .arg(view->page()->url().toString().left(48),
                           blocked ? "1" : "0", wantBlocked ? "1" : "0"));
        ok ? ++pass : ++fail;
        return window;
    };

    // --- 1) typed navigation ------------------------------------------------
    {
        BrowserWindow *window = openAndCheck("safebrowsing/direct-navigation",
                                             blockedUrl, true);
        window->close();
    }

    // --- 2) link click from an allowed page ----------------------------------
    {
        BrowserWindow *window = createWindow(
            false, QUrl(baseUrl + QStringLiteral("/sb-links")));
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(400);
        view->page()->runJavaScript(
            QStringLiteral("document.getElementById('direct').click();"));
        QTest::qWait(1500);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool blocked = onPageBlocked(view);
        smokeLine("safebrowsing/link-click", blocked,
                  QStringLiteral("url=%1").arg(view->page()->url().toString().left(48)));
        blocked ? ++pass : ++fail;
    }

    // --- 3) HTTP 30x redirect -------------------------------------------------
    {
        BrowserWindow *window = createWindow(
            false, QUrl(baseUrl + QStringLiteral("/sb-redirect")));
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(700);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool blocked = onPageBlocked(view);
        smokeLine("safebrowsing/redirect", blocked,
                  QStringLiteral("url=%1").arg(view->page()->url().toString().left(48)));
        blocked ? ++pass : ++fail;
    }

    // --- 4) popup / new tab ----------------------------------------------------
    {
        BrowserWindow *window = createWindow(
            false, QUrl(baseUrl + QStringLiteral("/sb-links")));
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(400);
        const int tabsBefore = window->tabWidget()->count();
        view->page()->runJavaScript(
            QStringLiteral("document.getElementById('popup').click();"));
        QTest::qWait(2000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const int tabsAfter = window->tabWidget()->count();
        WebView *newView = window->currentView();
        const bool blocked = newView != view
                             && onPageBlocked(newView);
        const bool ok = tabsAfter == tabsBefore + 1 && blocked;
        smokeLine("safebrowsing/popup-new-tab", ok,
                  QStringLiteral("tabs=%1->%2 blocked=%3 url=%4")
                      .arg(tabsBefore).arg(tabsAfter)
                      .arg(blocked ? "1" : "0")
                      .arg(newView->page()->url().toString().left(48)));
        ok ? ++pass : ++fail;
    }

    // --- 5) iframe: parent loads, frame hard-blocked at the request level ----
    {
        const int statsBefore = m_safeBrowsing->blockedTotal();
        BrowserWindow *window = createWindow(
            false, QUrl(baseUrl + QStringLiteral("/sb-iframe")));
        WebView *view = window->currentView();
        const bool loaded = waitForLoad(view, 20000);
        QTest::qWait(1500);         // the frame request fires after commit
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const int statsAfter = m_safeBrowsing->blockedTotal();
        // The honest deterministic signal is the REQUEST-LEVEL counter:
        // the iframe navigation to the blocked host goes through
        // interceptRequest on the IO thread, which refuses it and counts
        // it — no request ever leaves the machine. (The DOM probe is NOT
        // usable here: a refused frame renders an opaque error page
        // exactly like an unreachable host, indistinguishable from JS.)
        // The parent page itself must have loaded fine.
        const bool counted = statsAfter > statsBefore;
        const bool ok = loaded && counted;
        smokeLine("safebrowsing/iframe", ok,
                  QStringLiteral("loaded=%1 blocked-counters=%2->%3")
                      .arg(loaded ? "1" : "0",
                           QString::number(statsBefore), QString::number(statsAfter)));
        ok ? ++pass : ++fail;
        window->close();
    }

    // --- 6) blocked page buttons: Back and Home -------------------------------
    {
        BrowserWindow *window = createWindow(
            false, QUrl(baseUrl + QStringLiteral("/hello")));
        WebView *view = window->currentView();
        waitForLoad(view, 20000);                    // history: [hello]
        view->page()->setUrl(blockedUrl);           // typed navigation
        QTest::qWait(1500);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool onBlockedPage = onPageBlocked(view);
        // Back: nor://blocked/action/back executed natively by WebPage.
        view->page()->runJavaScript(
            QStringLiteral("document.querySelector('a.primary').click();"));
        QTest::qWait(2000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool wentBack = view->page()->url().path() == QLatin1String("/hello");
        smokeLine("safebrowsing/button-back", onBlockedPage && wentBack,
                  QStringLiteral("blocked-page=%1 url=%2")
                      .arg(onBlockedPage ? "1" : "0",
                           view->page()->url().toString().left(48)));
        (onBlockedPage && wentBack) ? ++pass : ++fail;

        // Home: nor://blocked/action/home -> the configured home page; the
        // default is the New Tab page.
        view->page()->setUrl(blockedUrl);
        QTest::qWait(1500);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        view->page()->runJavaScript(
            QStringLiteral("document.querySelector('a.secondary').click();"));
        QTest::qWait(2000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const QUrl homeUrl = view->page()->url();
        const bool wentHome = homeUrl.scheme() == QLatin1String("nor")
                              && homeUrl.host() == QLatin1String("newtab");
        smokeLine("safebrowsing/button-home", wentHome,
                  QStringLiteral("url=%1").arg(homeUrl.toString().left(48)));
        wentHome ? ++pass : ++fail;
        window->close();
    }

    // --- 7) screenshot of the branded blocked page -----------------------------
    if (!screenshotDir.isEmpty()) {
        BrowserWindow *window = createWindow(false, blockedUrl);
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(1000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        QDir().mkpath(screenshotDir);
        if (QScreen *screen = QApplication::primaryScreen())
            screen->grabWindow(0).save(
                QDir(screenshotDir).filePath(QStringLiteral("safebrowsing-blocked.png")));
        window->close();
    }

    // --- 8) whitelist wins ----------------------------------------------------
    m_config->setSafeBrowsingWhitelist({ blockedHost });
    QTest::qWait(200);
    {
        BrowserWindow *window = createWindow(false, blockedUrl);
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(1000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool blocked = onPageBlocked(view);
        smokeLine("safebrowsing/whitelist-wins", !blocked,
                  QStringLiteral("url=%1").arg(view->page()->url().toString().left(48)));
        !blocked ? ++pass : ++fail;
        window->close();
    }
    m_config->setSafeBrowsingWhitelist({});
    QTest::qWait(200);

    // --- 9) master switch off: allowed through ---------------------------------
    m_config->setSafeBrowsingEnabled(false);
    QTest::qWait(200);
    {
        BrowserWindow *window = createWindow(false, blockedUrl);
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(1000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool blocked = onPageBlocked(view);
        smokeLine("safebrowsing/disabled-passthrough", !blocked,
                  QStringLiteral("url=%1").arg(view->page()->url().toString().left(48)));
        !blocked ? ++pass : ++fail;
        window->close();
    }
    m_config->setSafeBrowsingEnabled(true);
    QTest::qWait(200);

    // --- 10) private window blocks too -----------------------------------------
    {
        BrowserWindow *window = createWindow(true, blockedUrl);
        WebView *view = window->currentView();
        waitForLoad(view, 20000);
        QTest::qWait(1000);
        QApplication::processEvents(QEventLoop::AllEvents, 200);
        const bool blocked = onPageBlocked(view);
        smokeLine("safebrowsing/private-window", blocked,
                  QStringLiteral("url=%1").arg(view->page()->url().toString().left(48)));
        blocked ? ++pass : ++fail;
        window->close();
    }

    // --- 11) statistics incremented over the whole run ---------------------------
    const int blockedTotal = m_safeBrowsing->blockedTotal();
    const bool statsOk = blockedTotal >= 8;
    smokeLine("safebrowsing/statistics", statsOk,
              QStringLiteral("blockedTotal=%1 (need >=8)").arg(blockedTotal));
    statsOk ? ++pass : ++fail;

    // --- restore the shipped defaults ------------------------------------------
    m_config->setSafeBrowsingCustomBlocked({});
    m_config->setSafeBrowsingEnabled(true);

    printf("SMOKE RESULT pass=%d fail=%d\n", pass, fail);
    fflush(stdout);
    return fail == 0 ? 0 : 1;
}
