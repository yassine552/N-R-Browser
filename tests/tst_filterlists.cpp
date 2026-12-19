// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit tests for FilterListManager: remote list downloads, conditional
// requests (ETag/304), corrupt-download rejection, offline behaviour and
// the serialized engine startup cache.
//
// NAV-01 regression coverage: on the BuiltIn (linear-scan) engine
// updateNow() must not fetch remote lists and reload() must not ingest
// cached downloads, while the embedded starter list and user custom
// lists keep blocking; remote-list downloads themselves are exercised
// on Rust-capable builds (the capability contract is engineCacheSupported()).
//
// The network parts run against the local test server
// (tests/scripts/testserver.py), started on a free port by this test.
#include <QtTest>

#include <adblock/AdBlockClient.h>
#include <adblock/AdblockBackend.h>
#include <core/AppConfig.h>
#include <adblock/FilterListManager.h>
#include <core/Paths.h>

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryFile>
#include <QTimer>

class TestFilterLists : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void plausibleFilterListValidation();
    void cacheFileNameIsStableAndSafe();
    void downloadGoodList();
    void conditionalRequestReturns304();
    void corruptDownloadRejected();
    void htmlErrorPageRejected();
    void offlineFailureKeepsCache();
    void staleUrlCacheRemoved();
    void engineCacheSpeedsUpStartup();
    void corruptEngineCacheFallsBack();

    // NAV-01: capability gate regressions.
    void builtInUpdateNowDoesNotFetch();
    void starterListStillBlocks();
    void cachedDownloadsRespectBackendCapability();

    // Engine-cache lifecycle (the v1.3.0 startup-cache fix): cache hit
    // without reload, invalidation on changed inputs, restored
    // statistics, the BuiltIn no-cache contract, and the policy
    // snapshot on the hit path.
    void engineCacheHitSkipsReload();
    void engineCacheMissRebuildsOnce();
    void engineCacheHitRestoresStatistics();
    void builtInNeverWritesEngineCache();
    void engineCacheHonorsSettingsSnapshot();

private:
    QString startServer();
    bool waitForSignal(QObject *sender, const char *signal, int timeoutMs);
    QPair<int, int> runUpdate(FilterListManager &manager);
    void removeCachedLists();
    bool remoteDownloadsSupported();

    QTemporaryDir m_dir;
    QProcess m_server;
    QString m_baseUrl;
    int m_port = 0;
};

void TestFilterLists::initTestCase()
{
    // Isolated application-data tree for every test.
    qputenv("XDG_DATA_HOME", m_dir.filePath("data").toUtf8());
    qputenv("XDG_CACHE_HOME", m_dir.filePath("cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", m_dir.filePath("config").toUtf8());
    QDir().mkpath(m_dir.filePath("data"));
    QDir().mkpath(m_dir.filePath("cache"));
    QDir().mkpath(m_dir.filePath("config"));

    m_baseUrl = startServer();
    QVERIFY(!m_baseUrl.isEmpty());
}

QString TestFilterLists::startServer()
{
    // Pick a free port, then start the python test server on it.
    QTcpServer probe;
    probe.listen(QHostAddress::LocalHost);
    m_port = probe.serverPort();
    probe.close();

    const QString script = QDir(QLatin1String(NOR_FIXTURES_DIR))
                               .filePath(QStringLiteral("../scripts/testserver.py"));
    if (!QFile::exists(script))
        return QString();

    m_server.start(
#ifdef Q_OS_WIN
                    QStringLiteral("python"),
#else
                    QStringLiteral("python3"),
#endif
                   QStringList() << script << QString::number(m_port));
    if (!m_server.waitForStarted(5000))
        return QString();

    // Wait until the server answers /hello.
    for (int i = 0; i < 50; ++i) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, m_port);
        if (socket.waitForConnected(200)) {
            socket.disconnectFromHost();
            return QStringLiteral("http://127.0.0.1:%1").arg(m_port);
        }
        QTest::qWait(100);
    }
    return QString();
}

void TestFilterLists::cleanupTestCase()
{
    if (m_server.state() == QProcess::Running) {
        m_server.terminate();
        if (!m_server.waitForFinished(3000))
            m_server.kill();
    }
}

bool TestFilterLists::waitForSignal(QObject *sender, const char *signal, int timeoutMs)
{
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(sender, signal, &loop, SLOT(quit()));
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    return timer.isActive();
}

// Runs updateNow() and waits (robustly) for updateFinished, returning its
// (changed, failed) arguments from the first emission.
QPair<int, int> TestFilterLists::runUpdate(FilterListManager &manager)
{
    QSignalSpy spy(&manager, &FilterListManager::updateFinished);
    manager.updateNow();
    if (spy.isEmpty() && !spy.wait(15000))
        return qMakePair(-1, -1);
    const QVariantList args = spy.takeFirst();
    return qMakePair(args.at(0).toInt(), args.at(1).toInt());
}

void TestFilterLists::removeCachedLists()
{
    QDir dir(Paths::filterListsDir());
    for (const QFileInfo &entry : dir.entryInfoList(QDir::Files))
        QFile::remove(entry.absoluteFilePath());
}

// The active ad-block backend's capability contract (NAV-01): engines
// that support the serialized engine cache (the Rust adblock-rust
// backend) are large-list capable and keep remote-list downloads.
bool TestFilterLists::remoteDownloadsSupported()
{
    AppConfig probe(m_dir.filePath("capability-probe.ini"));
    AdBlockClient probeClient(probe);
    return probeClient.engineCacheSupported();
}

// ------------------------------------------------------------ validation ----

void TestFilterLists::plausibleFilterListValidation()
{
    // Above the size threshold with mostly rule-like lines.
    QString good = QStringLiteral(
        "!\n! Title: t\n||ads.example^\n/banner/\n@@||ok.example^\n##.ad\n");
    while (good.size() < 1024)
        good += QStringLiteral("||host%1.example^$script\n").arg(good.size());
    QVERIFY(FilterListManager::isPlausibleFilterList(good.toUtf8()));

    QVERIFY(!FilterListManager::isPlausibleFilterList(QByteArray()));
    QVERIFY(!FilterListManager::isPlausibleFilterList(QByteArray("too small")));
    // Binary garbage with invalid UTF-8.
    QByteArray garbage(2048, '\0');
    for (int i = 0; i < garbage.size(); ++i)
        garbage[i] = char((i * 31) & 0xFF);
    QVERIFY(!FilterListManager::isPlausibleFilterList(garbage));
    // HTML error page without any filter rules.
    QVERIFY(!FilterListManager::isPlausibleFilterList(QByteArray(2048, '<')));

    // REGRESSION: EasyPrivacy-style lists. EasyPrivacy is dominated by bare
    // URL-substring patterns ("-adobe-analytics/", ".beacon.min.js",
    // "&ev=PageView&") that carry no ||, ^, ## or $ tokens; an earlier
    // validator rejected the REAL list as "implausible content" and
    // silently dropped it. Such lines must count as rules.
    QString easyPrivacyStyle = QStringLiteral(
        "! EasyPrivacy-like\n"
        "&&sub19=undefined&sub20=undefined\n"
        "&ev=PageView&\n"
        "&hitType=pageview&\n"
        "-adobe-analytics/\n"
        "-didomi.js\n"
        "-geoIP.js\n"
        "-inview-tracker.\n"
        "-tracking-pixel.\n"
        ".beacon.min.js\n"
        ".com/_.gif?\n"
        ".com/clk?\n"
        "/adframe.\n"
        "/pageviews?\n"
        "/telemetry/beacon\n"
        "||analytics.example^\n"
        "||metrics.example^$script\n"
        "@@||firstparty.example^\n");
    while (easyPrivacyStyle.size() < 1024)
        easyPrivacyStyle += QStringLiteral("-tracker-%1.js\n").arg(easyPrivacyStyle.size());
    QVERIFY(FilterListManager::isPlausibleFilterList(easyPrivacyStyle.toUtf8()));

    // The REAL shipped fixtures (genuine EasyList + EasyPrivacy downloads)
    // must both validate, when present in the source tree.
    const QString fixturesDir = QStringLiteral(NOR_FIXTURES_DIR);
    for (const char *name : { "/filterlists/easylist.txt",
                              "/filterlists/easyprivacy.txt" }) {
        QFile f(fixturesDir + QLatin1String(name));
        if (!f.exists())
            continue;   // fixtures are optional at test time
        QVERIFY2(f.open(QIODevice::ReadOnly), name);
        const QByteArray raw = f.readAll();
        QVERIFY2(FilterListManager::isPlausibleFilterList(raw),
                 QStringLiteral("%1 (%2 bytes) rejected as implausible")
                     .arg(QLatin1String(name))
                     .arg(raw.size())
                     .toUtf8());
    }

    // Prose text (e.g. a fetched article) is not a filter list.
    QString prose = QStringLiteral(
        "This is a long block of ordinary prose text with spaces in every "
        "line, definitely not a filter list of any kind. ");
    while (prose.size() < 1024)
        prose += QStringLiteral("More sentences with spaces follow here. ");
    QVERIFY(!FilterListManager::isPlausibleFilterList(prose.toUtf8()));
}

void TestFilterLists::cacheFileNameIsStableAndSafe()
{
    const QString a = FilterListManager::cacheFileNameForUrl(
        QUrl("https://easylist.to/easylist/easylist.txt"));
    const QString b = FilterListManager::cacheFileNameForUrl(
        QUrl("https://easylist.to/easylist/easylist.txt"));
    const QString c = FilterListManager::cacheFileNameForUrl(
        QUrl("https://easylist.to/easylist/easyprivacy.txt"));
    QCOMPARE(a, b);
    QVERIFY(a != c);
    QVERIFY(a.endsWith(QStringLiteral(".txt")));
    QVERIFY(!a.contains(QLatin1Char('/')));
    QVERIFY(!a.contains(QStringLiteral("..")));
}

// ------------------------------------------------------------- downloads ----

void TestFilterLists::downloadGoodList()
{
    // NAV-01: remote-list downloads only run on large-list-capable
    // (engine-cache) backends; on the BuiltIn engine updateNow() is
    // gated (see builtInUpdateNowDoesNotFetch).
    if (!remoteDownloadsSupported())
        QSKIP("remote list downloads require the Rust ad-block backend; "
              "the built-in engine is gated to the starter list (NAV-01)");
    removeCachedLists();
    AppConfig config(m_dir.filePath("lists.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    config.setAdBlockAutoUpdate(true);
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();

    const QPair<int, int> result = runUpdate(manager);
    QCOMPARE(result.first, 1);    // one list changed
    QCOMPARE(result.second, 0);

    const QString file = Paths::filterListsDir() + QLatin1Char('/')
                         + FilterListManager::cacheFileNameForUrl(
                               QUrl(m_baseUrl + "/filterlist/good"));
    QFile cached(file);
    QVERIFY(cached.exists());
    QVERIFY(cached.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(cached.readAll());
    QVERIFY(text.contains("||tracker.example^"));

    // The engine was rebuilt and includes the downloaded rules.
    client.reload();
    QVERIFY(client.decide(QUrl("https://tracker.example/pixel"),
                          QUrl("https://news.example.org/"), 0).block);
    QVERIFY(!client.decide(QUrl("https://good.example/x"),
                           QUrl("https://other.example/"), 0).block);
}

void TestFilterLists::conditionalRequestReturns304()
{
    if (!remoteDownloadsSupported())
        QSKIP("remote list downloads require the Rust ad-block backend; "
              "the built-in engine is gated to the starter list (NAV-01)");
    removeCachedLists();
    AppConfig config(m_dir.filePath("etag.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();

    // First update stores the ETag and downloads the list.
    const QPair<int, int> first = runUpdate(manager);
    QCOMPARE(first.first, 1);
    // Second update: the server answers 304 (If-None-Match matched).
    const QPair<int, int> second = runUpdate(manager);
    QCOMPARE(second.first, 0);   // nothing changed
    QCOMPARE(second.second, 0);  // nothing failed
    QVERIFY(manager.warnings().isEmpty());
}

void TestFilterLists::corruptDownloadRejected()
{
    if (!remoteDownloadsSupported())
        QSKIP("remote list downloads require the Rust ad-block backend; "
              "the built-in engine is gated to the starter list (NAV-01)");
    removeCachedLists();
    AppConfig config(m_dir.filePath("corrupt.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/corrupt" });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();

    const QPair<int, int> result = runUpdate(manager);
    QCOMPARE(result.first, 0);   // nothing replaced
    QCOMPARE(result.second, 1);  // one failure recorded

    // No cache file written for the corrupt download.
    const QString file = Paths::filterListsDir() + QLatin1Char('/')
                         + FilterListManager::cacheFileNameForUrl(
                               QUrl(m_baseUrl + "/filterlist/corrupt"));
    QVERIFY(!QFile::exists(file));
}

void TestFilterLists::htmlErrorPageRejected()
{
    if (!remoteDownloadsSupported())
        QSKIP("remote list downloads require the Rust ad-block backend; "
              "the built-in engine is gated to the starter list (NAV-01)");
    removeCachedLists();
    AppConfig config(m_dir.filePath("html.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/html-error" });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();

    const QPair<int, int> result = runUpdate(manager);
    QCOMPARE(result.first, 0);
    QCOMPARE(result.second, 1);
}

void TestFilterLists::offlineFailureKeepsCache()
{
    // A dead endpoint configured alongside the good one: the failure must
    // never damage the working list's cached copy.
    if (!remoteDownloadsSupported())
        QSKIP("remote list downloads require the Rust ad-block backend; "
              "the built-in engine is gated to the starter list (NAV-01)");
    removeCachedLists();
    AppConfig config(m_dir.filePath("offline.ini"));
    const QString goodUrl = m_baseUrl + "/filterlist/good";
    const QString deadUrl = QStringLiteral("http://127.0.0.1:9/list.txt");
    config.setAdBlockListUrls({ goodUrl, deadUrl });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();

    const QPair<int, int> first = runUpdate(manager);
    QCOMPARE(first.first, 1);    // good list downloaded
    QCOMPARE(first.second, 1);   // dead endpoint failed

    const QString file = Paths::filterListsDir() + QLatin1Char('/')
                         + FilterListManager::cacheFileNameForUrl(QUrl(goodUrl));
    QVERIFY(QFile::exists(file));

    // Retry: the good list answers 304, the dead one fails again — the
    // cached copy must survive untouched.
    const QPair<int, int> second = runUpdate(manager);
    QCOMPARE(second.first, 0);
    QCOMPARE(second.second, 1);
    QVERIFY(QFile::exists(file));
    QFile cached(file);
    QVERIFY(cached.open(QIODevice::ReadOnly));
    QVERIFY(QString::fromUtf8(cached.readAll()).contains("||tracker.example^"));

    // And the engine still blocks with the cached rules (offline path in
    // AdBlockClient::reload reads every cached *.txt).
    client.reload();
    QVERIFY(client.decide(QUrl("https://tracker.example/pixel"),
                          QUrl("https://news.example.org/"), 0).block);
}

void TestFilterLists::staleUrlCacheRemoved()
{
    if (!remoteDownloadsSupported())
        QSKIP("remote list downloads require the Rust ad-block backend; "
              "the built-in engine is gated to the starter list (NAV-01)");
    removeCachedLists();
    AppConfig config(m_dir.filePath("stale.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();
    const QPair<int, int> first = runUpdate(manager);
    QCOMPARE(first.first, 1);
    const QString file = Paths::filterListsDir() + QLatin1Char('/')
                         + FilterListManager::cacheFileNameForUrl(
                               QUrl(m_baseUrl + "/filterlist/good"));
    QVERIFY(QFile::exists(file));

    // Removing the URL from the settings must remove its cached file.
    config.setAdBlockListUrls({});
    const QPair<int, int> second = runUpdate(manager);
    QCOMPARE(second.first, 1);   // removal counts as a change
    QVERIFY(!QFile::exists(file));
}

// ----------------------------------------------------------- engine cache ---

void TestFilterLists::engineCacheSpeedsUpStartup()
{
    // The serialized engine cache is an adblock-rust feature: the built-in
    // C++ fallback engine has no serialization (documented in
    // docs/ADBLOCK_ENGINE.md), so this scenario cannot run against it.
    {
        AppConfig probe(m_dir.filePath("cache-probe.ini"));
        AdBlockClient probeClient(probe);
        if (!probeClient.engineCacheSupported())
            QSKIP("engine cache requires the Rust ad-block backend; the "
                  "built-in engine (NOR_ADBLOCK_BACKEND=BuiltIn) has no "
                  "serialization support");
    }
    removeCachedLists();
    AppConfig config(m_dir.filePath("cache.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    config.setCustomFilterLists({});
    AdBlockClient client(config);
    FilterListManager manager(config, client);

    // Download once so the engine has real rules to serialize.
    const QPair<int, int> dl = runUpdate(manager);
    QCOMPARE(dl.first, 1);

    // The update path saves the engine cache (onReplyFinished →
    // reload + saveEngineCache), so with the v1.3.0 startup-cache fix a
    // plain initialize() here would HIT and measure deserialization on
    // BOTH sides below. Drop the just-written cache so this first
    // initialize() measures the parse path and the second one measures
    // the cache path — the original intent of this test. The cache hit
    // itself is PROVEN behaviourally by engineCacheHitSkipsReload
    // (rulesChanged spy, no timing); this test deliberately keeps only
    // the performance measurement.
    QFile::remove(Paths::filterListsDir() + QStringLiteral("/engine.cache"));
    QFile::remove(Paths::filterListsDir() + QStringLiteral("/engine.meta"));

    QElapsedTimer parse;
    parse.start();
    manager.initialize();          // parses lists + saves cache
    const qint64 parseMs = parse.elapsed();
    QVERIFY(client.blockRuleCount() > 0);
    QVERIFY(QFile::exists(Paths::filterListsDir() + QStringLiteral("/engine.cache")));
    QVERIFY(QFile::exists(Paths::filterListsDir() + QStringLiteral("/engine.meta")));

    // Second manager on the same inputs must come from the cache.
    AdBlockClient client2(config);
    FilterListManager manager2(config, client2);
    QElapsedTimer cached;
    cached.start();
    manager2.initialize();
    const qint64 cacheMs = cached.elapsed();

    // Both engines must behave identically.
    const QUrl req("https://tracker.example/pixel");
    const QUrl first("https://news.example.org/");
    QCOMPARE(client2.decide(req, first, 0).block, client.decide(req, first, 0).block);
    QVERIFY(client2.decide(req, first, 0).block);

    qInfo("startup: parse %lld ms vs engine-cache %lld ms", parseMs, cacheMs);
    // Performance smoke only — the behavioural proof of the cache hit
    // lives in engineCacheHitSkipsReload; see the note above.
    QVERIFY2(cacheMs <= parseMs,
             qPrintable(QString("cache %1 ms slower than parse %2 ms")
                            .arg(cacheMs).arg(parseMs)));
}

void TestFilterLists::corruptEngineCacheFallsBack()
{
    // Same backend capability check as engineCacheSpeedsUpStartup.
    {
        AppConfig probe(m_dir.filePath("badcache-probe.ini"));
        AdBlockClient probeClient(probe);
        if (!probeClient.engineCacheSupported())
            QSKIP("engine cache requires the Rust ad-block backend; the "
                  "built-in engine (NOR_ADBLOCK_BACKEND=BuiltIn) has no "
                  "serialization support");
    }
    removeCachedLists();
    AppConfig config(m_dir.filePath("badcache.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    const QPair<int, int> dl = runUpdate(manager);
    QCOMPARE(dl.first, 1);
    manager.initialize();          // engine with rules → cache written
    const QString cachePath = Paths::filterListsDir() + QStringLiteral("/engine.cache");
    QVERIFY(QFile::exists(cachePath));

    // Corrupt the cache and the metadata separately.
    {
        QFile f(cachePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArrayLiteral("garbage!!"));
    }
    AdBlockClient client2(config);
    FilterListManager manager2(config, client2);
    manager2.initialize();          // must fall back to parsing, not crash
    // The corrupt cache was replaced with a fresh serialization.
    QFile f(cachePath);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QVERIFY(f.size() > 16);

    // Corrupt metadata alone also falls back safely.
    {
        QFile meta(Paths::filterListsDir() + QStringLiteral("/engine.meta"));
        QVERIFY(meta.open(QIODevice::WriteOnly));
        meta.write("{ not json ]");
    }
    AdBlockClient client3(config);
    FilterListManager manager3(config, client3);
    manager3.initialize();
}

// ------------------------------------------------- NAV-01 capability gate ---

void TestFilterLists::builtInUpdateNowDoesNotFetch()
{
    // NAV-01 regression #1: on the BuiltIn linear-scan engine updateNow()
    // must not fetch remote lists at all — not even a loopback test
    // server. A counting TCP listener proves zero requests were made.
    if (remoteDownloadsSupported())
        QSKIP("the download gate applies only to the built-in engine; "
              "Rust-capable builds keep remote list downloads");

    removeCachedLists();
    QTcpServer counter;
    counter.listen(QHostAddress::LocalHost);
    QVERIFY(counter.isListening());
    int hits = 0;
    QObject::connect(&counter, &QTcpServer::newConnection,
                     &counter, [&]() { ++hits; });

    AppConfig config(m_dir.filePath("gate.ini"));
    config.setAdBlockListUrls({ QStringLiteral("http://127.0.0.1:%1/filterlist/good")
                                    .arg(counter.serverPort()) });
    config.setAdBlockAutoUpdate(true);
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    manager.initialize();

    // The gate settles synchronously with (changed=0, failed=0) and a
    // recorded warning; no HTTP request may have been started.
    const QPair<int, int> result = runUpdate(manager);
    QCOMPARE(result.first, 0);
    QCOMPARE(result.second, 0);
    QVERIFY(!manager.warnings().isEmpty());

    // updateAll() (the auto-update entry point) must respect the same
    // gate and stay equally silent on the wire.
    QSignalSpy spy(&manager, &FilterListManager::updateFinished);
    manager.updateAll();
    QVERIFY(!spy.isEmpty());
    QTest::qWait(300);   // a stray async fetch would surface as a connection
    QCOMPARE(hits, 0);

    // And nothing was written into the list cache directory either.
    QVERIFY(QDir(Paths::filterListsDir()).entryList(
                QStringList() << QStringLiteral("*.txt"), QDir::Files).isEmpty());
}

void TestFilterLists::starterListStillBlocks()
{
    // NAV-01 regression #2: the gate must not disable ad blocking — the
    // embedded starter list still loads and still blocks. Runs on BOTH
    // backends: the starter list is unconditional engine input.
    removeCachedLists();
    AppConfig config(m_dir.filePath("starter.ini"));
    config.setAdBlockListUrls({});       // no remote lists configured
    config.setCustomFilterLists({});
    AdBlockClient client(config);
    client.reload();

    QFile starter(QStringLiteral(":/filters/starter-blocklist.txt"));
    QVERIFY2(starter.open(QIODevice::ReadOnly),
             "starter list missing from the test binary's resources");
    QVERIFY(client.blockRuleCount() > 0);

    // ||doubleclick.net^ is a shipped starter-list rule (real tracker).
    QVERIFY(client.decide(QUrl("https://securepubads.g.doubleclick.net/tag/js/gpt.js"),
                          QUrl("https://news.example.org/"), 0).block);
    // Benign first-party content stays untouched.
    QVERIFY(!client.decide(QUrl("https://news.example.org/article"),
                           QUrl("https://news.example.org/"), 0).block);
}

void TestFilterLists::cachedDownloadsRespectBackendCapability()
{
    // NAV-01 regression #3: leftover downloaded lists (e.g. from a
    // previous run with a cache-capable backend) must not be fed into
    // the linear-scan engine, must stay on disk, and cache-capable
    // backends keep ingesting them. Custom lists are never gated.
    removeCachedLists();

    // Simulate a previously downloaded EasyList file in the cache dir.
    const QString downloaded = Paths::filterListsDir() + QLatin1Char('/')
        + FilterListManager::cacheFileNameForUrl(
              QUrl(QStringLiteral("https://easylist.to/easylist/easylist.txt")));
    {
        QFile f(downloaded);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("! leftover download\n||downloaded.example^\n");
    }

    // A user-managed local custom list alongside it.
    QTemporaryFile custom;
    QVERIFY(custom.open());
    custom.write("! custom list\n||custom.example^\n");
    custom.flush();

    AppConfig config(m_dir.filePath("capgate.ini"));
    config.setAdBlockListUrls({});
    config.setCustomFilterLists({ custom.fileName() });
    AdBlockClient client(config);
    client.reload();

    const bool cacheCapable = client.engineCacheSupported();
    // BuiltIn: gated. Rust: ingested. Both are the correct contract.
    QCOMPARE(client.decide(QUrl("https://downloaded.example/x"),
                           QUrl("https://news.example.org/"), 0).block,
             cacheCapable);
    // Custom-list behaviour is unchanged on every backend.
    QVERIFY(client.decide(QUrl("https://custom.example/x"),
                          QUrl("https://news.example.org/"), 0).block);
    QVERIFY(!client.decide(QUrl("https://news.example.org/article"),
                           QUrl("https://news.example.org/"), 0).block);
    // The gate never deletes downloaded data.
    QVERIFY(QFile::exists(downloaded));
    QFile::remove(downloaded);
}

// ------------------------------------------------ engine-cache lifecycle ---

void TestFilterLists::engineCacheHitSkipsReload()
{
    // T1 — the startup-cache fix's core regression: with a valid cache
    // and unchanged inputs, initialize() must deserialize the engine and
    // NOT re-parse the lists. rulesChanged has exactly one emission site
    // in the whole tree (AdBlockClient::reload()), so zero emissions
    // prove no reload happened — no timing involved.
    if (!remoteDownloadsSupported())
        QSKIP("engine cache hit requires the Rust ad-block backend");

    removeCachedLists();
    AppConfig config(m_dir.filePath("t1.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    config.setCustomFilterLists({});
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    const QPair<int, int> dl = runUpdate(manager);
    QCOMPARE(dl.first, 1);   // downloaded → engine rebuilt → cache saved

    const QString cachePath = Paths::filterListsDir() + QStringLiteral("/engine.cache");
    const QString metaPath = Paths::filterListsDir() + QStringLiteral("/engine.meta");
    QVERIFY(QFile::exists(cachePath));
    QVERIFY(QFile::exists(metaPath));

    QByteArray cacheBefore, metaBefore;
    {
        QFile f(cachePath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        cacheBefore = f.readAll();
        QFile m(metaPath);
        QVERIFY(m.open(QIODevice::ReadOnly));
        metaBefore = m.readAll();
    }
    const qint64 cacheMtime = QFileInfo(cachePath).lastModified().toMSecsSinceEpoch();
    const qint64 metaMtime = QFileInfo(metaPath).lastModified().toMSecsSinceEpoch();

    AdBlockClient client2(config);
    FilterListManager manager2(config, client2);
    QSignalSpy spy(&client2, &AdBlockClient::rulesChanged);
    QTest::qSleep(5);   // mtime resolution: any needless rewrite must differ
    manager2.initialize();

    QCOMPARE(spy.count(), 0);   // cache hit: no reload, no re-parse

    // Decision equivalence: the deserialized engine decides like the
    // freshly parsed one.
    const QUrl req("https://tracker.example/pixel");
    const QUrl first("https://news.example.org/");
    QCOMPARE(client2.decide(req, first, 0).block, client.decide(req, first, 0).block);
    QVERIFY(client2.decide(req, first, 0).block);
    QVERIFY(!client2.decide(QUrl("https://good.example/x"), first, 0).block);

    // Nothing was rewritten needlessly: same bytes, same mtimes (the
    // metadata's savedAt has second resolution, so the mtime is the
    // sub-second discriminator).
    {
        QFile f(cachePath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), cacheBefore);
        QFile m(metaPath);
        QVERIFY(m.open(QIODevice::ReadOnly));
        QCOMPARE(m.readAll(), metaBefore);
    }
    QCOMPARE(QFileInfo(cachePath).lastModified().toMSecsSinceEpoch(), cacheMtime);
    QCOMPARE(QFileInfo(metaPath).lastModified().toMSecsSinceEpoch(), metaMtime);
}

void TestFilterLists::engineCacheMissRebuildsOnce()
{
    // T2 — a changed input must invalidate the cache: exactly one
    // rebuild (one rulesChanged emission), fresh metadata recording the
    // new input set, and the new rules active.
    if (!remoteDownloadsSupported())
        QSKIP("engine cache requires the Rust ad-block backend");

    removeCachedLists();
    AppConfig config(m_dir.filePath("t2.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    config.setCustomFilterLists({});
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    const QPair<int, int> dl = runUpdate(manager);
    QCOMPARE(dl.first, 1);

    const QString metaPath = Paths::filterListsDir() + QStringLiteral("/engine.meta");
    int inputsBefore = -1;
    {
        QFile m(metaPath);
        QVERIFY(m.open(QIODevice::ReadOnly));
        const QJsonDocument doc = QJsonDocument::fromJson(m.readAll());
        inputsBefore = doc.object().value(QLatin1String("inputs")).toArray().size();
    }
    QCOMPARE(inputsBefore, 2);   // starter list + downloaded good list

    // Change an input: a custom list joins the engine inputs.
    QTemporaryFile custom;
    QVERIFY(custom.open());
    custom.write("! custom list\n||custom.example^\n");
    custom.flush();
    config.setCustomFilterLists({ custom.fileName() });

    AdBlockClient client2(config);
    FilterListManager manager2(config, client2);
    QSignalSpy spy(&client2, &AdBlockClient::rulesChanged);
    manager2.initialize();

    QCOMPARE(spy.count(), 1);   // rebuilt exactly once
    QVERIFY(client2.decide(QUrl("https://custom.example/x"),
                          QUrl("https://news.example.org/"), 0).block);

    int inputsAfter = -1;
    {
        QFile m(metaPath);
        QVERIFY(m.open(QIODevice::ReadOnly));
        const QJsonDocument doc = QJsonDocument::fromJson(m.readAll());
        inputsAfter = doc.object().value(QLatin1String("inputs")).toArray().size();
    }
    QCOMPARE(inputsAfter, 3);   // starter + good list + custom list
}

void TestFilterLists::engineCacheHitRestoresStatistics()
{
    // T4 — after a cache hit the offered-rule counts must equal those of
    // the freshly parsed engine built from the same inputs (the
    // deserialized engine carries rules but no counts; they are
    // re-derived from the list texts on the hit path).
    if (!remoteDownloadsSupported())
        QSKIP("engine cache requires the Rust ad-block backend");

    removeCachedLists();
    QTemporaryFile custom;
    QVERIFY(custom.open());
    custom.write("! custom list\n||custom.example^\n@@||ok.example^\n");
    custom.flush();

    AppConfig config(m_dir.filePath("t4.ini"));
    config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
    config.setCustomFilterLists({ custom.fileName() });
    AdBlockClient client(config);
    FilterListManager manager(config, client);
    const QPair<int, int> dl = runUpdate(manager);
    QCOMPARE(dl.first, 1);
    QVERIFY(client.blockRuleCount() > 0);
    QVERIFY(client.exceptionRuleCount() > 0);   // starter list carries @@ rules

    const int refBlock = client.blockRuleCount();
    const int refExceptions = client.exceptionRuleCount();

    AdBlockClient client2(config);
    FilterListManager manager2(config, client2);
    manager2.initialize();   // cache hit

    QCOMPARE(client2.blockRuleCount(), refBlock);
    QCOMPARE(client2.exceptionRuleCount(), refExceptions);

    // The restored engine still decides correctly.
    QVERIFY(client2.decide(QUrl("https://tracker.example/pixel"),
                           QUrl("https://news.example.org/"), 0).block);
    QVERIFY(client2.decide(QUrl("https://custom.example/x"),
                           QUrl("https://news.example.org/"), 0).block);
    QVERIFY(!client2.decide(QUrl("https://good.example/x"),
                            QUrl("https://news.example.org/"), 0).block);
}

void TestFilterLists::builtInNeverWritesEngineCache()
{
    // T5 — the BuiltIn regression contract of the fix: no engine-cache
    // files are created and blocking behaviour is unchanged (the
    // starter list loads through reload() exactly as before).
    if (remoteDownloadsSupported())
        QSKIP("the no-cache contract is the built-in engine's; Rust "
              "builds legitimately write the engine cache");

    removeCachedLists();
    AppConfig config(m_dir.filePath("t5.ini"));
    config.setAdBlockListUrls({});
    config.setCustomFilterLists({});
    AdBlockClient client(config);
    QVERIFY(!client.engineCacheSupported());

    FilterListManager manager(config, client);
    manager.initialize();   // miss → reload + saveEngineCache (no-op)

    QVERIFY(client.blockRuleCount() > 0);   // starter list loaded
    QVERIFY(!QFile::exists(Paths::filterListsDir() + QStringLiteral("/engine.cache")));
    QVERIFY(!QFile::exists(Paths::filterListsDir() + QStringLiteral("/engine.meta")));

    // Blocking behaviour unchanged (same expectations as starterListStillBlocks).
    QVERIFY(client.decide(QUrl("https://securepubads.g.doubleclick.net/tag/js/gpt.js"),
                          QUrl("https://news.example.org/"), 0).block);
    QVERIFY(!client.decide(QUrl("https://news.example.org/article"),
                           QUrl("https://news.example.org/"), 0).block);
}

void TestFilterLists::engineCacheHonorsSettingsSnapshot()
{
    // T6 — the policy snapshot on the hit path: initialize() must
    // refresh the client's config cache after deserializing, so the
    // ad-block toggle and the site allowlist are honored from the first
    // request (without the fix, the snapshot keeps its constructor
    // defaults: enabled, empty allowlist).
    if (!remoteDownloadsSupported())
        QSKIP("engine cache hit requires the Rust ad-block backend");

    // Scenario A: ad-block disabled with a valid cache — decide() must
    // allow everything despite the engine holding tracker rules.
    removeCachedLists();
    {
        AppConfig config(m_dir.filePath("t6a.ini"));
        config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
        config.setAdBlockEnabled(false);
        AdBlockClient client(config);
        FilterListManager manager(config, client);
        QCOMPARE(runUpdate(manager).first, 1);   // cache saved

        AdBlockClient client2(config);
        FilterListManager manager2(config, client2);
        manager2.initialize();   // cache hit
        QVERIFY(!client2.decide(QUrl("https://tracker.example/pixel"),
                               QUrl("https://news.example.org/"), 0).block);
    }

    // Scenario B: allowlisted site with a valid cache — the allowlist
    // must win over the engine's tracker rule, other hosts keep being
    // blocked, and hostAllowed() reflects the snapshot.
    removeCachedLists();
    {
        AppConfig config(m_dir.filePath("t6b.ini"));
        config.setAdBlockListUrls({ m_baseUrl + "/filterlist/good" });
        config.setAdBlockAllowlist({ QStringLiteral("tracker.example") });
        AdBlockClient client(config);
        FilterListManager manager(config, client);
        QCOMPARE(runUpdate(manager).first, 1);

        AdBlockClient client2(config);
        FilterListManager manager2(config, client2);
        manager2.initialize();   // cache hit
        QVERIFY(client2.hostAllowed(QStringLiteral("tracker.example")));
        QVERIFY(!client2.decide(QUrl("https://tracker.example/pixel"),
                               QUrl("https://news.example.org/"), 0).block);
        QVERIFY(!client2.hostAllowed(QStringLiteral("good.example")));
        // Not allow-listed, engine active: the starter-list rule blocks.
        QVERIFY(client2.decide(QUrl("https://securepubads.g.doubleclick.net/tag/js/gpt.js"),
                              QUrl("https://news.example.org/"), 0).block);
    }
}

QTEST_MAIN(TestFilterLists)
#include "tst_filterlists.moc"
