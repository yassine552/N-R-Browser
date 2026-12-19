// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// WebEngine profile lifecycle tests: single profile manager, persistent
// vs off-the-record separation, and private-profile cleanup.
//
// Runs headless (offscreen platform, sandbox disabled for the container).
#include <QtTest>

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QWebEnginePage>
#include <QWebEngineProfile>

#include <adblock/AdBlockClient.h>
#include <core/AppConfig.h>
#include <downloads/DownloadManager.h>
#include <privacy/FingerprintShield.h>
#include <data/HistoryStore.h>
#include <engine/ProfileManager.h>
#include <core/SearchEngines.h>

class TestProfile : public QObject
{
    Q_OBJECT

private slots:
    void regularProfileIsPersistent();
    void privateProfileIsOffRecord();
    void privateProfileIsReused();
    void privateProfileReleasedAfterSessionEnd();
    void pagesUseRequestedProfile();
    void privatePageNeverRecordsHistory();
    void interceptorAttachedToBothProfiles();
    void simplifiedUserAgentDropsQtToken();
    void privacyDefaultsAreHardened();
    void privacySettingsApplyToProfile();
    // Fingerprint shield: real renderer, real script injection.
    void fingerprintShieldFarblesLivePage();
    // MEM-03(a): cancel() through a REAL engine request (the QPointer'd
    // handle under hygiene review) — end-to-end download cancel coverage
    // the suite previously lacked (the smoke suite checks completion
    // and unique names only).
    void downloadCancelMidFlightIsSafe();

private:
    QTemporaryDir m_dir;
};

static ProfileManager *makeProfileManager(AppConfig *config, AdBlockClient *client,
                                          DownloadManager *downloads, HistoryStore **historyOut)
{
    auto *history = new HistoryStore(QStringLiteral(":memory:"));
    auto *search = new SearchEngines(*config);
    auto *pm = new ProfileManager(*config, *client, *downloads, history, search, nullptr);
    // history/search intentionally outlive nothing: they are deleted by the
    // caller together with the profile manager's scope.
    *historyOut = history;
    Q_UNUSED(search);
    return pm;
}

void TestProfile::simplifiedUserAgentDropsQtToken()
{
    // The stock Qt WebEngine agent advertises the QtWebEngine version —
    // the single most identifying token for a Qt-based browser.
    const QString stock = QStringLiteral(
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like "
        "Gecko) QtWebEngine/6.8.2 Chrome/122.0.6261.111 Safari/537.36");
    const QString simplified = ProfileManager::simplifiedUserAgentFor(stock);
    QVERIFY(!simplified.contains(QLatin1String("QtWebEngine")));
    QVERIFY(simplified.contains(QLatin1String("Chrome/122.0.6261.111")));
    QVERIFY(simplified.contains(QLatin1String("Mozilla/5.0")));
    QVERIFY(simplified.contains(QLatin1String("Safari/537.36")));

    // Agents without the token pass through unchanged (no double work,
    // no accidental munging of other tokens).
    const QString chrome = QStringLiteral(
        "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like "
        "Gecko) Chrome/122.0.6261.111 Safari/537.36");
    QCOMPARE(ProfileManager::simplifiedUserAgentFor(chrome), chrome);
    QCOMPARE(ProfileManager::simplifiedUserAgentFor(QString()), QString());
}

void TestProfile::privacyDefaultsAreHardened()
{
    AppConfig config(m_dir.filePath("privacy-defaults.ini"));
    QCOMPARE(config.blockThirdPartyCookies(), true);
    QCOMPARE(config.sendDoNotTrack(), true);
    QCOMPARE(config.sendGlobalPrivacyControl(), true);
    QCOMPARE(config.simplifiedUserAgent(), true);
    QCOMPARE(config.webrtcPublicIpOnly(), true);
    QCOMPARE(config.sessionOnlyCookies(), false);
    // Fingerprint protection joins the hardened defaults (canvas readback
    // farbling + WebGL debug-renderer masking, both individually
    // switchable in Settings).
    QCOMPARE(config.canvasReadbackProtection(), true);
    QCOMPARE(config.webglFingerprintProtection(), true);
}

void TestProfile::privacySettingsApplyToProfile()
{
    AppConfig config(m_dir.filePath("privacy-apply.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *regular = pm->regularProfile();
    // Default: the QtWebEngine token must be gone from the live profile.
    QVERIFY(!regular->httpUserAgent().contains(QLatin1String("QtWebEngine")));
    QVERIFY(regular->httpUserAgent().contains(QLatin1String("Chrome/")));

    // Toggling the preference off restores the stock agent immediately.
    config.setSimplifiedUserAgent(false);
    pm->applyWebAttributes();
    QVERIFY(regular->httpUserAgent().contains(QLatin1String("QtWebEngine")));

    config.setSimplifiedUserAgent(true);
    pm->applyWebAttributes();
    QVERIFY(!regular->httpUserAgent().contains(QLatin1String("QtWebEngine")));

    delete pm;
    delete history;
}

void TestProfile::regularProfileIsPersistent()
{
    AppConfig config(m_dir.filePath("p1.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *regular = pm->regularProfile();
    QVERIFY(regular != nullptr);
    QVERIFY(!regular->isOffTheRecord());
    QVERIFY(regular->persistentStoragePath().contains(QStringLiteral("webengine")));

    delete pm;
    delete history;
}

void TestProfile::privateProfileIsOffRecord()
{
    AppConfig config(m_dir.filePath("p2.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *priv = pm->acquirePrivateProfile();
    QVERIFY(priv != nullptr);
    QVERIFY(priv->isOffTheRecord());
    QVERIFY(priv != pm->regularProfile());
    QVERIFY(pm->privateProfileInUse());

    delete pm;
    delete history;
}

void TestProfile::privateProfileIsReused()
{
    AppConfig config(m_dir.filePath("p3.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *first = pm->acquirePrivateProfile();
    QWebEngineProfile *second = pm->acquirePrivateProfile();
    QCOMPARE(first, second); // exactly one private profile exists

    delete pm;
    delete history;
}

void TestProfile::privateProfileReleasedAfterSessionEnd()
{
    AppConfig config(m_dir.filePath("p4.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *priv = pm->acquirePrivateProfile();
    QVERIFY(priv != nullptr);
    pm->privateSessionEnded();
    QVERIFY(!pm->privateProfileInUse());

    // A new session creates a fresh profile object.
    QWebEngineProfile *again = pm->acquirePrivateProfile();
    QVERIFY(again != priv);
    QVERIFY(again->isOffTheRecord());

    delete pm;
    delete history;
}

void TestProfile::pagesUseRequestedProfile()
{
    AppConfig config(m_dir.filePath("p5.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *regular = pm->regularProfile();
    QWebEngineProfile *priv = pm->acquirePrivateProfile();

    QWebEnginePage regularPage(regular);
    QWebEnginePage privatePage(priv);
    QCOMPARE(regularPage.profile(), regular);
    QCOMPARE(privatePage.profile(), priv);
    QVERIFY(regularPage.profile()->isOffTheRecord() == false);
    QVERIFY(privatePage.profile()->isOffTheRecord() == true);

    pm->privateSessionEnded();
    delete pm;
    delete history;
}

void TestProfile::privatePageNeverRecordsHistory()
{
    // The history-recording policy lives in WebPage (window-aware). Here we
    // verify the store primitive that the policy relies on: an off-record
    // profile is distinguishable, and the store only grows on explicit
    // addVisit calls.
    AppConfig config(m_dir.filePath("p6.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEngineProfile *priv = pm->acquirePrivateProfile();
    QWebEnginePage privatePage(priv);
    QSignalSpy loadFinished(&privatePage, &QWebEnginePage::loadFinished);
    privatePage.setHtml(QStringLiteral("<html><body>hello</body></html>"),
                        QUrl(QStringLiteral("https://private.example/")));
    QTRY_VERIFY_WITH_TIMEOUT(!loadFinished.isEmpty() && loadFinished.at(0).at(0).toBool(),
                             15000);

    // No API call was made -> history must remain empty (the app-level
    // WebPage::recordHistoryIfAllowed() refuses off-record pages).
    QCOMPARE(history->count(), qint64(0));
    // And the off-record profile check used by that policy:
    QVERIFY(privatePage.profile()->isOffTheRecord());

    pm->privateSessionEnded();
    delete pm;
    delete history;
}

void TestProfile::interceptorAttachedToBothProfiles()
{
    AppConfig config(m_dir.filePath("p7.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    // Creating profiles with interceptors + scheme handlers installed must
    // produce usable profiles for both modes.
    QWebEngineProfile *regular = pm->regularProfile();
    QWebEngineProfile *priv = pm->acquirePrivateProfile();
    QVERIFY(regular != nullptr);
    QVERIFY(priv != nullptr);
    QVERIFY(regular != priv);

    pm->privateSessionEnded();
    delete pm;
    delete history;
}

// Live renderer test of the fingerprint shield: the script must actually
// run at document creation in the main world and farble readbacks there.
// Mirrors WebPage's lifecycle: applyToPage() before the navigation, plus
// the late safety-net pass after loadFinished.
void TestProfile::fingerprintShieldFarblesLivePage()
{
    AppConfig config(m_dir.filePath("fp-live.ini"));
    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    FingerprintShield shield;
    QVERIFY(shield.options().canvasReadback);
    QVERIFY(shield.options().webgl);

    QWebEnginePage page(pm->regularProfile());
    const QUrl siteA(QStringLiteral("https://example.com/fp"));
    const QUrl siteB(QStringLiteral("https://other-site.org/fp"));

    auto loadAndWait = [&page](const QUrl &baseUrl) {
        QSignalSpy spy(&page, &QWebEnginePage::loadFinished);
        page.setHtml(QStringLiteral("<html><body>fp probe</body></html>"), baseUrl);
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() > 0 && spy.at(0).at(0).toBool(), 15000);
    };
    auto evalProbe = [&page](const QString &js) -> QJsonObject {
        QString out;
        page.runJavaScript(js, [&out](const QVariant &v) { out = v.toString(); });
        QElapsedTimer waited;
        waited.start();
        while (out.isEmpty() && waited.elapsed() < 10000)
            QApplication::processEvents(QEventLoop::AllEvents, 20);
        return QJsonDocument::fromJson(out.toUtf8()).object();
    };
    const QString probe = QStringLiteral(
        "(function(){try{"
        "var N={};"
        "var c=document.createElement('canvas');c.width=300;c.height=150;"
        "var ctx=c.getContext('2d',{willReadFrequently:true});"
        "ctx.fillStyle='#c0ffee';ctx.fillRect(0,0,300,150);"
        "var d1=c.toDataURL(),d2=c.toDataURL();"
        "N.det=(d1===d2);"
        "var g1=ctx.getImageData(0,0,300,150),g2=ctx.getImageData(0,0,300,150);"
        "var same=g1.data.length===g2.data.length;"
        "if(same)for(var i=0;i<g1.data.length;i++)"
        "if(g1.data[i]!==g2.data[i]){same=false;break;}"
        "N.gdet=same;"
        "var base=[192,255,238,255];var dev=0,maxd=0,offs=[];"
        "for(var j=0;j<g1.data.length;j++){"
        "var e=Math.abs(g1.data[j]-base[j&3]);"
        "if(e>0){dev++;if(e>maxd)maxd=e;offs.push(j);}}"
        "N.dev=dev;N.maxd=maxd;N.offs=offs.join(',');"
        "var gl=null;"
        "try{var c3=document.createElement('canvas');c3.width=64;c3.height=64;"
        "gl=c3.getContext('webgl');}catch(e4){gl=null;}"
        "if(!gl){N.webgl='unavailable';}"
        "else{N.webgl='ok';"
        "N.extNull=gl.getExtension('WEBGL_debug_renderer_info')===null;"
        "var sup=gl.getSupportedExtensions()||[];"
        "N.extInList=sup.indexOf('WEBGL_debug_renderer_info')>=0;"
        "gl.clearColor(0.25,0.5,0.75,1.0);gl.clear(gl.COLOR_BUFFER_BIT);"
        "var one=new Uint8Array(4);"
        "gl.readPixels(0,0,1,1,gl.RGBA,gl.UNSIGNED_BYTE,one);"
        "var p1=new Uint8Array(16384),p2=new Uint8Array(16384);"
        "gl.readPixels(0,0,64,64,gl.RGBA,gl.UNSIGNED_BYTE,p1);"
        "gl.readPixels(0,0,64,64,gl.RGBA,gl.UNSIGNED_BYTE,p2);"
        "var rs=true;for(var i2=0;i2<p1.length;i2++)"
        "if(p1[i2]!==p2[i2]){rs=false;break;}"
        "N.rdet=rs;"
        "var wd=0,wm=0;"
        "for(var j2=0;j2<p1.length;j2++){"
        "var e2=Math.abs(p1[j2]-one[j2&3]);"
        "if(e2>0){wd++;if(e2>wm)wm=e2;}}"
        "N.wdev=wd;N.wmax=wm;"
        "var nine=new Uint8Array(36);"
        "gl.readPixels(0,0,3,3,gl.RGBA,gl.UNSIGNED_BYTE,nine);"
        "var tx=true;"
        "for(var q=0;q<9;q++){"
        "if(nine[q*4]!==one[0]||nine[q*4+1]!==one[1]"
        "||nine[q*4+2]!==one[2]||nine[q*4+3]!==one[3]){tx=false;break;}}"
        "N.tiny=tx;}"
        "return JSON.stringify(N);"
        "}catch(err){return JSON.stringify({error:String(err)});}})()");

    // Site A: shield registered before the document is created.
    // (Site-independent script: the per-site key is derived inside it
    // at runtime from the frame hostname — see FingerprintShield.)
    shield.applyToPage(&page);
    loadAndWait(siteA);
    shield.lateApplyToPage(&page); // same lifecycle as WebPage
    const QJsonObject a = evalProbe(probe);
    QVERIFY2(!a.isEmpty(), "probe did not run");
    QVERIFY2(!a.contains(QStringLiteral("error")),
             qPrintable(a.value(QStringLiteral("error")).toString()));

    // Canvas readback: deterministic within the session, noised with the
    // documented magnitude.
    QCOMPARE(a.value(QStringLiteral("det")).toBool(), true);
    QCOMPARE(a.value(QStringLiteral("gdet")).toBool(), true);
    QVERIFY(a.value(QStringLiteral("dev")).toInt() >= 1);
    QVERIFY(a.value(QStringLiteral("dev")).toInt() <= 24);
    QCOMPARE(a.value(QStringLiteral("maxd")).toInt(), 1);
    QVERIFY(!a.value(QStringLiteral("offs")).toString().isEmpty());

    // Site B: same content, different site -> different noise positions
    // (per-site key derivation must actually reach the script).
    shield.applyToPage(&page);
    loadAndWait(siteB);
    shield.lateApplyToPage(&page);
    const QJsonObject b = evalProbe(probe);
    QVERIFY(!b.isEmpty());
    QCOMPARE(b.value(QStringLiteral("det")).toBool(), true);
    QVERIFY(a.value(QStringLiteral("offs")) != b.value(QStringLiteral("offs")));

    // WebGL: enabled, debug-renderer extension hidden, readPixels
    // deterministic + noised, tiny reads exact.
    if (a.value(QStringLiteral("webgl")).toString() == QLatin1String("unavailable"))
        QSKIP("WebGL is not available in this headless environment (covered by --smoke-fingerprint)");
    QCOMPARE(a.value(QStringLiteral("webgl")).toString(), QLatin1String("ok"));
    QCOMPARE(a.value(QStringLiteral("extNull")).toBool(), true);
    QCOMPARE(a.value(QStringLiteral("extInList")).toBool(), false);
    QCOMPARE(a.value(QStringLiteral("rdet")).toBool(), true);
    QVERIFY(a.value(QStringLiteral("wdev")).toInt() >= 1);
    QVERIFY(a.value(QStringLiteral("wdev")).toInt() <= 24);
    QCOMPARE(a.value(QStringLiteral("wmax")).toInt(), 1);
    QCOMPARE(a.value(QStringLiteral("tiny")).toBool(), true);

    pm->privateSessionEnded();
    delete pm;
    delete history;
}

void TestProfile::downloadCancelMidFlightIsSafe()
{
    // MEM-03(a) (audit §3): DownloadItem keeps the profile-owned
    // QWebEngineDownloadRequest behind a QPointer now, and cancel()
    // null-checks it. This drives the changed method through a REAL
    // engine download: profile->download() -> downloadRequested ->
    // DownloadManager::handleDownloadRequested -> DownloadItem, then
    // cancels mid-flight. The audit verified no defect exists today on
    // this path (the state gate keeps terminal-state stale handles
    // unreachable), so this is new end-to-end coverage of the touched
    // method — not a pre-fix-failing test, and it is reported as such.
    AppConfig config(m_dir.filePath("dl-cancel.ini"));
    config.setAskWhereToSaveDownloads(false);   // no modal dialog offscreen
    const QString dlDir = m_dir.filePath("downloads");
    config.setDownloadDirectory(dlDir);
    QVERIFY(QDir().mkpath(dlDir));

    // 64 MB payload: big enough that the engine-side copy is still
    // in flight when the test observes the item (a small file races to
    // Completed before the first poll), small enough to stay fast on
    // a scratch dir.
    const QString payloadPath = m_dir.filePath("payload.bin");
    {
        QFile payload(payloadPath);
        QVERIFY(payload.open(QIODevice::WriteOnly));
        const QByteArray block(1024 * 1024, 'x');
        for (int i = 0; i < 64; ++i)
            QVERIFY(payload.write(block) == block.size());
    }

    AdBlockClient client(config);
    DownloadManager downloads(config);
    HistoryStore *history = nullptr;
    ProfileManager *pm = makeProfileManager(&config, &client, &downloads, &history);

    QWebEnginePage page(pm->regularProfile());
    page.download(QUrl::fromLocalFile(payloadPath));
    QTRY_VERIFY_WITH_TIMEOUT(!downloads.items().isEmpty(), 15000);
    DownloadItem *item = downloads.items().first();
    QVERIFY(item->state() == DownloadState::Requested
            || item->state() == DownloadState::InProgress);

    item->cancel();   // the QPointer'd path under review
    QTRY_COMPARE_WITH_TIMEOUT(item->state(), DownloadState::Cancelled, 15000);
    QCOMPARE(downloads.activeCount(), 0);

    delete pm;
    delete history;

    // Tear-down hygiene: the engine keeps the partial .crdownload file
    // open until the profile is gone; remove the artifacts explicitly so
    // the shared QTemporaryDir sweep at process exit does not strand
    // 64+ MB in /tmp (observed as "Unable to remove ... read-only files").
    QTest::qWait(100);
    QDir(dlDir).removeRecursively();
    QFile::remove(payloadPath);
}

QTEST_MAIN(TestProfile)
#include "tst_profile.moc"
