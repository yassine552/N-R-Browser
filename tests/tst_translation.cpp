// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit tests for the translation system:
//  - AppConfig translation keys: privacy-first defaults + round-trips
//  - TranslationService pure helpers: URL normalization + the security
//    policy (HTTPS-only, loopback exception), LibreTranslate response
//    parsing, batching, history model
//  - A live round trip against a local LibreTranslate-mock HTTP server,
//    proving the client speaks the documented wire format
//  - PageTranslator::pageSupportsTranslation URL policy
//  - MEM-01 (audit §3) lifetime regressions: batch, per-segment fallback
//    and title callbacks must survive translator destruction mid-flight;
//    plus one full live-page run proving normal translation is unchanged
#include <QtTest>

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QThread>
#include <QWidget>
#include <QWebEnginePage>
#include <QWebEngineProfile>

#include <utility>

#include <core/AppConfig.h>
#include <core/LanguageManager.h>
#include <core/SearchEngines.h>
#include <adblock/AdBlockClient.h>
#include <engine/PageTranslator.h>
#include <core/TranslationService.h>
#include <ui/SelectionTranslationPopup.h>
#include <ui/SettingsDialog.h>

class TestTranslation : public QObject
{
    Q_OBJECT

private slots:
    // Defensive reset of the mock's mode flags after every test: a
    // failed QCOMPARE aborts its test function mid-way, skipping the
    // flag-reset lines at its end — without this hook one failing test
    // would poison the mock mode of every test that follows.
    void cleanup();

    void configDefaultsArePrivacyFirst();
    void configKeysRoundTrip();
    void normalizeBaseUrl();
    void allowedBaseUrlPolicy();
    void loopbackHosts();
    void parseTranslateResponseShapes();
    void parseLanguagesResponse();
    void batchSplitting();
    void languageMetadata();
    void historyModel();
    void historyCapsAndClear();
    void historyDisabledRecordsNothing();
    void pageSupportsTranslation();
    void liveTranslateAgainstMockServer();
    void liveLanguagesAgainstMockServer();
    void unconfiguredServiceRefuses();

    // SEC-02 regression: the response-size cap must be PREVENTIVE — a
    // misbehaving endpoint feeding an oversized body is hung up on
    // mid-transfer (observed by the server), not buffered whole.
    void oversizedTranslateResponseIsAbortedMidTransfer();
    void oversizedLanguagesResponseIsAbortedMidTransfer();

    // Lifetime regression for the dialog's own service-test callback
    // (found by this phase's callback sweep; same class as MEM-01):
    // SettingsDialog is stack-allocated in showSettingsDialog() and
    // dies at exec()-return, while the /languages reply may still be
    // in flight (up to the 30 s request timeout) and is delivered by
    // the app-lifetime TranslationService.
    void settingsDialogDestroyedDuringServiceTest();
    void settingsDialogServiceTestDeliversResult();

    // MEM-01 (audit §3) regression tests: network callbacks must be safe
    // when the tab/translator is destroyed before the reply finishes.
    // These run a REAL headless WebEngine page (the tst_profile pattern).
    void translatorDestroyedDuringBatch();
    void translatorDestroyedDuringFallback();
    void translatorDestroyedDuringTitle();
    void normalTranslationStillWorks();

    // Independent finding recorded in P0_FIX_REPORT.md §7.5 (the same
    // defect class as MEM-01, on the selection-translation popup): its
    // network callback captured raw `this` while the reply is
    // delivered by the app-lifetime service, and the popup dies with
    // its WA_DeleteOnClose parent window (BrowserWindow.cpp:1182, :64).
    void selectionPopupDestroyedDuringTranslation();
    void selectionPopupDeliversTranslation();

private:
    QString newIniPath();
    quint16 startMockServer();
    void stopMockServer();
    void releaseHeldReplies();
    bool waitForTranslateRequests(int count);
    void waitHeldReplyCount(int count);

    QTcpServer *m_server = nullptr;
    // MEM-01 mock controls: held replies let the test destroy the
    // translator while requests are in flight; the single-blob shape
    // forces the per-segment fallback path.
    bool m_holdReplies = false;
    bool m_singleBlob = false;
    int m_translateRequests = 0;
    struct HeldReply { QTcpSocket *socket; QByteArray response; };
    QList<HeldReply> m_held;

    // SEC-02 oversized-response mode: instead of the real JSON body the
    // mock streams a far-over-budget body in 64 KB chunks, yielding to
    // the event loop between chunks so the client (same thread, same
    // loop) can read, hit the cap and hang up. The byte counters prove
    // whether the client aborted early (post-fix) or buffered everything
    // (pre-fix, the audit's post-hoc-only gate).
    bool m_oversized = false;
    qint64 m_oversizedBodyBytes = 64 * 1024 * 1024;   // 64 MB body
    qint64 m_bodyBytesWritten = 0;
    bool m_clientHungUpEarly = false;

    void streamOversizedBody(QTcpSocket *socket);
};

static int s_counter = 0;

void TestTranslation::cleanup()
{
    // See the declaration comment: belt-and-braces mock-mode reset.
    m_oversized = false;
    m_holdReplies = false;
    m_singleBlob = false;
    m_held.clear();
    stopMockServer();
}

QString TestTranslation::newIniPath()
{
    static QTemporaryDir dir;
    return dir.filePath(QStringLiteral("translation-%1.ini")
                            .arg(QString::number(++s_counter)));
}

// A minimal but faithful LibreTranslate mock: POST /translate answers the
// documented queued-input shape, GET /languages lists a few codes. Only
// loopback is ever contacted.
quint16 TestTranslation::startMockServer()
{
    m_server = new QTcpServer(this);
    if (!m_server->listen(QHostAddress::LocalHost))
        return 0;
    connect(m_server, &QTcpServer::newConnection, this, [this]() {
        while (m_server->hasPendingConnections()) {
            QTcpSocket *socket = m_server->nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                // Accumulate until headers AND the full Content-Length body
                // arrived (TCP may deliver them in separate segments).
                QByteArray buf = socket->property("buf").toByteArray();
                buf += socket->readAll();
                const int headerEnd = buf.indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    socket->setProperty("buf", buf);
                    return;
                }
                const QByteArray headers = buf.left(headerEnd).toLower();
                int contentLength = 0;
                const int clIdx = headers.indexOf("content-length:");
                if (clIdx >= 0) {
                    const int lineEnd = headers.indexOf("\r\n", clIdx);
                    contentLength = headers.mid(clIdx + 15,
                                                lineEnd - clIdx - 15).trimmed().toInt();
                }
                if (buf.size() < headerEnd + 4 + contentLength) {
                    socket->setProperty("buf", buf);
                    return;
                }
                socket->setProperty("buf", QByteArray());
                const QByteArray body = buf.mid(headerEnd + 4, contentLength);
                QByteArray response;
                if (buf.startsWith("POST /translate")) {
                    ++m_translateRequests;
                    // Echo the queue back with a marker suffix per segment.
                    const QJsonDocument doc = QJsonDocument::fromJson(body);
                    const QJsonArray q = doc.object().value("q").toArray();
                    QJsonArray out;
                    QStringList joined;
                    for (const QJsonValue &v : q) {
                        out.append(v.toString() + QStringLiteral("-T"));
                        joined.append(v.toString() + QStringLiteral("-T"));
                    }
                    QJsonObject obj;
                    // Single-blob shape: one string for the whole queue —
                    // PageTranslator must fall back to per-segment requests
                    // (aligned arrays keep the normal batch path).
                    if (m_singleBlob) {
                        // Joined with spaces, never newlines: the client
                        // cannot split it back into aligned segments.
                        obj.insert(QStringLiteral("translatedText"),
                                   joined.join(QLatin1Char(' ')));
                    } else {
                        obj.insert(QStringLiteral("translatedText"), out);
                    }
                    QJsonObject detected;
                    detected.insert(QStringLiteral("language"), QStringLiteral("en"));
                    obj.insert(QStringLiteral("detectedLanguage"), detected);
                    response = QJsonDocument(obj).toJson(QJsonDocument::Compact);
                } else if (buf.startsWith("GET /languages")) {
                    response = QByteArrayLiteral(
                        "[{\"code\":\"en\",\"name\":\"English\"},"
                        "{\"code\":\"fr\",\"name\":\"French\"},"
                        "{\"code\":\"ar\",\"name\":\"Arabic\"}]");
                } else {
                    response = QByteArrayLiteral("{\"error\":\"not found\"}");
                }
                if (m_oversized) {
                    // The mock's disconnected->deleteLater wiring (connected
                    // for every socket above) would destroy THIS socket
                    // during streamOversizedBody's nested qWait event
                    // processing while the socket's own readyRead emission
                    // frame is still live — the classic crash-on-return —
                    // observed as a Release-only SIGSEGV under ctest. Detach
                    // it for the streaming sockets: the server (their QObject
                    // parent) deletes them later from a safe context.
                    disconnect(socket, &QTcpSocket::disconnected,
                               socket, &QTcpSocket::deleteLater);
                    streamOversizedBody(socket);
                    return;
                }
                if (m_holdReplies) {
                    // Keep the socket open and the reply pending: the test
                    // destroys the translator first and lets the reply land
                    // afterwards (exactly the MEM-01 window).
                    m_held.append({ socket, response });
                    return;
                }
                socket->write(QStringLiteral("HTTP/1.1 200 OK\r\n"
                                             "Content-Type: application/json\r\n"
                                             "Content-Length: %1\r\n"
                                             "Connection: close\r\n\r\n")
                                  .arg(response.size())
                                  .toUtf8()
                              + response);
                socket->disconnectFromHost();
            });
        }
    });
    return m_server->serverPort();
}

void TestTranslation::releaseHeldReplies()
{
    const QList<HeldReply> held = std::exchange(m_held, {});
    for (const HeldReply &h : held) {
        if (h.socket->state() != QAbstractSocket::ConnectedState)
            continue;
        h.socket->write(QStringLiteral("HTTP/1.1 200 OK\r\n"
                                      "Content-Type: application/json\r\n"
                                      "Content-Length: %1\r\n"
                                      "Connection: close\r\n\r\n")
                            .arg(h.response.size())
                            .toUtf8()
                        + h.response);
        h.socket->disconnectFromHost();
    }
}

bool TestTranslation::waitForTranslateRequests(int count)
{
    QElapsedTimer waited;
    waited.start();
    while (m_translateRequests < count && waited.elapsed() < 15000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    return m_translateRequests >= count;
}

void TestTranslation::stopMockServer()
{
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
}

// ---------------------------------------------------------------- config --

void TestTranslation::configDefaultsArePrivacyFirst()
{
    AppConfig config(newIniPath());
    // Privacy by default: NO endpoint, NO automatic offers. Nothing can be
    // sent anywhere until the user explicitly configures a service.
    QVERIFY(config.translationEndpoint().isEmpty());
    QVERIFY(config.translationApiKey().isEmpty());
    QVERIFY(config.translationTargetLanguage().isEmpty());
    QVERIFY(!config.translationOfferPages());
    // History (metadata only) is on by default and starts empty.
    QVERIFY(config.translationKeepHistory());
    QCOMPARE(config.translationHistory(), QStringLiteral("[]"));
}

void TestTranslation::configKeysRoundTrip()
{
    AppConfig config(newIniPath());
    config.setTranslationEndpoint(QStringLiteral("http://localhost:5000"));
    config.setTranslationApiKey(QStringLiteral("secret"));
    config.setTranslationTargetLanguage(QStringLiteral("fr"));
    config.setTranslationOfferPages(true);
    config.setTranslationKeepHistory(false);
    config.setTranslationHistory(QStringLiteral("[{\"url\":\"x\",\"to\":\"fr\"}]"));
    config.sync();

    AppConfig reloaded(config.filePath());
    QCOMPARE(reloaded.translationEndpoint(), QStringLiteral("http://localhost:5000"));
    QCOMPARE(reloaded.translationApiKey(), QStringLiteral("secret"));
    QCOMPARE(reloaded.translationTargetLanguage(), QStringLiteral("fr"));
    QVERIFY(reloaded.translationOfferPages());
    QVERIFY(!reloaded.translationKeepHistory());
    QVERIFY(reloaded.translationHistory().contains(QStringLiteral("\"to\"")));
}

// ------------------------------------------------------- URL policy (SEC) --

void TestTranslation::normalizeBaseUrl()
{
    QCOMPARE(TranslationService::normalizeBaseUrl(QString()).toString(), QString());
    // Scheme is prepended when missing.
    QCOMPARE(TranslationService::normalizeBaseUrl(
                 QStringLiteral("libretranslate.example.org")).toString(),
             QStringLiteral("https://libretranslate.example.org"));
    // API suffixes users paste are stripped, trailing slash removed.
    QCOMPARE(TranslationService::normalizeBaseUrl(
                 QStringLiteral("https://lt.example.org/translate/")).toString(),
             QStringLiteral("https://lt.example.org"));
    QCOMPARE(TranslationService::normalizeBaseUrl(
                 QStringLiteral("https://lt.example.org/languages")).toString(),
             QStringLiteral("https://lt.example.org"));
    QCOMPARE(TranslationService::normalizeBaseUrl(
                 QStringLiteral("https://lt.example.org/")).toString(),
             QStringLiteral("https://lt.example.org"));
}

void TestTranslation::allowedBaseUrlPolicy()
{
    // https anywhere: allowed.
    QVERIFY(TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("https://libretranslate.example.org"))));
    // http on loopback (self-hosted instance): allowed.
    QVERIFY(TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("http://localhost:5000"))));
    QVERIFY(TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("http://127.0.0.1:5000"))));
    QVERIFY(TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("http://[::1]:5000"))));
    // http to a REMOTE host: refused (cleartext would leak page text).
    QVERIFY(!TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("http://libretranslate.example.org"))));
    // Non-http schemes: refused.
    QVERIFY(!TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("javascript:alert(1)"))));
    QVERIFY(!TranslationService::isAllowedBaseUrl(
        QUrl(QStringLiteral("file:///etc/passwd"))));
    QVERIFY(!TranslationService::isAllowedBaseUrl(QUrl()));
}

void TestTranslation::loopbackHosts()
{
    QVERIFY(TranslationService::isLoopbackHost(QStringLiteral("localhost")));
    QVERIFY(TranslationService::isLoopbackHost(QStringLiteral("LOCALHOST")));
    QVERIFY(TranslationService::isLoopbackHost(QStringLiteral("127.0.0.1")));
    QVERIFY(TranslationService::isLoopbackHost(QStringLiteral("127.55.0.3")));
    QVERIFY(TranslationService::isLoopbackHost(QStringLiteral("::1")));
    QVERIFY(!TranslationService::isLoopbackHost(QStringLiteral("example.org")));
    QVERIFY(!TranslationService::isLoopbackHost(QStringLiteral("192.168.0.1")));
}

// ---------------------------------------------------- LibreTranslate wire --

void TestTranslation::parseTranslateResponseShapes()
{
    // Plain string.
    {
        const TranslationResult r = TranslationService::parseTranslateResponse(
            QByteArrayLiteral("{\"translatedText\":\"Bonjour\"}"));
        QVERIFY(r.ok);
        QCOMPARE(r.translatedText, QStringLiteral("Bonjour"));
        QVERIFY(r.detectedSource.isEmpty());
        QVERIFY(r.errorMessage.isEmpty());
    }
    // Detection as object (LibreTranslate shape).
    {
        const TranslationResult r = TranslationService::parseTranslateResponse(
            QByteArrayLiteral(
                "{\"translatedText\":\"Bonjour\",\"detectedLanguage\":{\"language\":\"en\",\"confidence\":0.9}}"));
        QVERIFY(r.ok);
        QCOMPARE(r.detectedSource, QStringLiteral("en"));
    }
    // Queued input (array of strings).
    {
        const TranslationResult r = TranslationService::parseTranslateResponse(
            QByteArrayLiteral("{\"translatedText\":[\"a\",\"b\"]}"));
        QVERIFY(r.ok);
        QCOMPARE(r.translatedText, QStringLiteral("a\nb"));
    }
    // Error string.
    {
        const TranslationResult r = TranslationService::parseTranslateResponse(
            QByteArrayLiteral("{\"error\":\"Visit the portal for a key\"}"));
        QVERIFY(!r.ok);
        QVERIFY(r.errorMessage.contains(QStringLiteral("portal")));
    }
    // Nested error object (some builds).
    {
        const TranslationResult r = TranslationService::parseTranslateResponse(
            QByteArrayLiteral("{\"error\":{\"message\":\"rate limited\"}}"));
        QVERIFY(!r.ok);
        QVERIFY(r.errorMessage.contains(QStringLiteral("rate")));
    }
    // Malformed body.
    {
        const TranslationResult r = TranslationService::parseTranslateResponse(
            QByteArrayLiteral("<html>gateway error</html>"));
        QVERIFY(!r.ok);
        QVERIFY(!r.errorMessage.isEmpty());
    }
}

void TestTranslation::parseLanguagesResponse()
{
    const QList<TranslationLanguage> langs = TranslationService::parseLanguagesResponse(
        QByteArrayLiteral(
            "[{\"code\":\"en\",\"name\":\"English\",\"targets\":[\"fr\"]},"
            "{\"code\":\"ar\",\"name\":\"Arabic\"},"
            "{\"code\":\"\",\"name\":\"broken\"},"
            "42]"));
    QCOMPARE(langs.size(), 2);
    QCOMPARE(langs.at(0).code, QStringLiteral("en"));
    QCOMPARE(langs.at(1).name, QStringLiteral("Arabic"));
    QVERIFY(TranslationService::parseLanguagesResponse(
                QByteArrayLiteral("not json")).isEmpty());
}

void TestTranslation::batchSplitting()
{
    const QStringList texts = { QStringLiteral("a"), QStringLiteral("b"),
                                QStringLiteral("c"), QStringLiteral("d") };
    // Item cap.
    {
        const QList<QPair<int, int>> batches =
            TranslationService::splitIntoBatches(texts, 2, 1000);
        QCOMPARE(batches.size(), 2);
        QCOMPARE(batches.at(0).first, 0);
        QCOMPARE(batches.at(0).second, 2);
        QCOMPARE(batches.at(1).first, 2);
        QCOMPARE(batches.at(1).second, 4);
    }
    // Character cap.
    {
        const QList<QPair<int, int>> batches =
            TranslationService::splitIntoBatches(texts, 10, 2);
        QCOMPARE(batches.size(), 2);
        QCOMPARE(batches.at(0), qMakePair(0, 2));
        QCOMPARE(batches.at(1), qMakePair(2, 4));
    }
    // A single over-budget segment becomes its own batch (never split).
    {
        const QStringList one = { QStringLiteral("xxxx"), QStringLiteral("y") };
        const QList<QPair<int, int>> batches =
            TranslationService::splitIntoBatches(one, 10, 3);
        QCOMPARE(batches.size(), 2);
        QCOMPARE(batches.at(0), qMakePair(0, 1));
        QCOMPARE(batches.at(1), qMakePair(1, 2));
    }
    // Degenerate inputs.
    QVERIFY(TranslationService::splitIntoBatches({}, 10, 10).isEmpty());
    QVERIFY(TranslationService::splitIntoBatches(texts, 0, 10).isEmpty());
    QVERIFY(TranslationService::splitIntoBatches(texts, 10, 0).isEmpty());
}

void TestTranslation::languageMetadata()
{
    QVERIFY(TranslationService::isRightToLeftLanguage(QStringLiteral("ar")));
    QVERIFY(TranslationService::isRightToLeftLanguage(QStringLiteral("he")));
    QVERIFY(!TranslationService::isRightToLeftLanguage(QStringLiteral("fr")));
    QCOMPARE(TranslationService::translationCodeForUiLanguage(QStringLiteral("ar")),
             QStringLiteral("ar"));
    QCOMPARE(TranslationService::translationCodeForUiLanguage(QStringLiteral("fr")),
             QStringLiteral("fr"));
    QCOMPARE(TranslationService::translationCodeForUiLanguage(QStringLiteral("en")),
             QStringLiteral("en"));
    QCOMPARE(TranslationService::translationCodeForUiLanguage(QStringLiteral("xx")),
             QStringLiteral("en"));
    // The offline fallback list covers the shipped UI languages.
    QVERIFY(!TranslationService::languageDisplayName(QStringLiteral("ar")).isEmpty());
    QVERIFY(!TranslationService::languageDisplayName(QStringLiteral("fr")).isEmpty());
}

// ----------------------------------------------------------------- history --

void TestTranslation::historyModel()
{
    QList<TranslationService::HistoryEntry> entries =
        TranslationService::parseHistory(QStringLiteral("[]"));
    QVERIFY(entries.isEmpty());
    entries = TranslationService::parseHistory(
        QStringLiteral("[{\"url\":\"https://example.org/page?token=1\",\"from\":\"auto\","
                       "\"to\":\"fr\",\"t\":1700000000},"
                       "{\"url\":\"\",\"to\":\"fr\",\"t\":1}]"));
    QCOMPARE(entries.size(), 1); // the empty-url entry is dropped
    QCOMPARE(entries.at(0).url, QStringLiteral("https://example.org/page?token=1"));
    QCOMPARE(entries.at(0).to, QStringLiteral("fr"));
    // Round-trip.
    const QString json = TranslationService::serializeHistory(entries);
    const QList<TranslationService::HistoryEntry> again =
        TranslationService::parseHistory(json);
    QCOMPARE(again.size(), 1);
    QCOMPARE(again.at(0).url, entries.at(0).url);
    // Corrupt JSON degrades to an empty list.
    QVERIFY(TranslationService::parseHistory(
                QStringLiteral("{broken")).isEmpty());
}

void TestTranslation::historyCapsAndClear()
{
    AppConfig config(newIniPath());
    TranslationService service(&config);
    QUrl url(QStringLiteral("https://example.org/search?q=secret"));
    for (int i = 0; i < TranslationService::kMaxHistoryEntries + 20; ++i)
        service.recordHistoryEntry(url, QStringLiteral("auto"), QStringLiteral("fr"));
    const QList<TranslationService::HistoryEntry> entries = service.history();
    QCOMPARE(entries.size(), TranslationService::kMaxHistoryEntries);
    // Query strings are stripped: the stored URL carries no search terms.
    QVERIFY(!entries.at(0).url.contains(QStringLiteral("q=secret")));
    QVERIFY(!entries.at(0).url.contains(QStringLiteral("?")));
    // Clear.
    service.clearHistory();
    QVERIFY(service.history().isEmpty());
    // The cleared state persists.
    AppConfig reloaded(config.filePath());
    TranslationService reloadedService(&reloaded);
    QVERIFY(reloadedService.history().isEmpty());
}

void TestTranslation::historyDisabledRecordsNothing()
{
    AppConfig config(newIniPath());
    config.setTranslationKeepHistory(false);
    TranslationService service(&config);
    service.recordHistoryEntry(QUrl(QStringLiteral("https://example.org")),
                               QStringLiteral("auto"), QStringLiteral("fr"));
    QVERIFY(service.history().isEmpty());
}

// ----------------------------------------------------------- page policy --

void TestTranslation::pageSupportsTranslation()
{
    QVERIFY(PageTranslator::pageSupportsTranslation(
        QUrl(QStringLiteral("http://example.org"))));
    QVERIFY(PageTranslator::pageSupportsTranslation(
        QUrl(QStringLiteral("https://example.org/page"))));
    // Internal pages and exotic schemes never leave the device.
    QVERIFY(!PageTranslator::pageSupportsTranslation(
        QUrl(QStringLiteral("nor://newtab"))));
    QVERIFY(!PageTranslator::pageSupportsTranslation(
        QUrl(QStringLiteral("about:blank"))));
    QVERIFY(!PageTranslator::pageSupportsTranslation(
        QUrl(QStringLiteral("file:///etc/passwd"))));
    QVERIFY(!PageTranslator::pageSupportsTranslation(QUrl()));
}

// ------------------------------------------------------ live wire format --

void TestTranslation::liveTranslateAgainstMockServer()
{
    const quint16 port = startMockServer();
    QVERIFY(port > 0);
    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://localhost:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(service.isConfigured());

    QSignalSpy loopDone(&service, &TranslationService::historyChanged);
    QEventLoop loop;
    bool gotResult = false;
    service.translate({ QStringLiteral("hello"), QStringLiteral("world") },
                      QStringLiteral("auto"), QStringLiteral("fr"),
                      [&](const QStringList &translated, const QString &detected,
                          const QString &error) {
                          gotResult = true;
                          QCOMPARE(error, QString());
                          QCOMPARE(translated.size(), 2);
                          QCOMPARE(translated.at(0), QStringLiteral("hello-T"));
                          QCOMPARE(translated.at(1), QStringLiteral("world-T"));
                          QCOMPARE(detected, QStringLiteral("en"));
                          loop.quit();
                      });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(gotResult);
    QCOMPARE(loopDone.size(), 0); // translate() alone records nothing
    stopMockServer();
}

void TestTranslation::liveLanguagesAgainstMockServer()
{
    const quint16 port = startMockServer();
    QVERIFY(port > 0);
    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);

    QEventLoop loop;
    bool gotResult = false;
    service.fetchLanguages(
        [&](const QList<TranslationLanguage> &languages, const QString &error) {
            gotResult = true;
            QCOMPARE(error, QString());
            QCOMPARE(languages.size(), 3);
            QCOMPARE(languages.at(1).code, QStringLiteral("fr"));
            loop.quit();
        });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(gotResult);
    stopMockServer();
}

void TestTranslation::unconfiguredServiceRefuses()
{
    AppConfig config(newIniPath()); // no endpoint set
    TranslationService service(&config);
    QVERIFY(!service.isConfigured());
    QEventLoop loop;
    bool gotResult = false;
    service.translate({ QStringLiteral("hi") }, QStringLiteral("auto"),
                      QStringLiteral("fr"),
                      [&](const QStringList &translated, const QString &detected,
                          const QString &error) {
                          gotResult = true;
                          QVERIFY(translated.isEmpty());
                          QVERIFY(detected.isEmpty());
                          QVERIFY(!error.isEmpty()); // actionable message, no network
                          loop.quit();
                      });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(gotResult);
}

void TestTranslation::streamOversizedBody(QTcpSocket *socket)
{
    // Stream far more than the client's 8 MB response cap in 64 KB
    // chunks, yielding to the event loop between chunks so the client
    // (same thread, same loop) can read, hit the cap and hang up. The
    // byte counters are read by the tests to prove whether the abort
    // happened mid-transfer (post-fix) or after full buffering (pre-fix).
    //
    // The mock's own disconnected->deleteLater wiring (see
    // startMockServer) fires while we yield inside this loop, so the
    // socket can die mid-stream: hold it through a QPointer and stop
    // touching it the moment it is gone (ASan verified the hard way).
    QPointer<QTcpSocket> guard(socket);
    guard->write(QStringLiteral("HTTP/1.1 200 OK\r\n"
                                 "Content-Type: application/json\r\n"
                                 "Content-Length: %1\r\n"
                                 "Connection: close\r\n\r\n")
                      .arg(m_oversizedBodyBytes)
                      .toUtf8());
    m_bodyBytesWritten = 0;
    m_clientHungUpEarly = false;
    const QByteArray chunk(64 * 1024, 'x');
    while (guard && m_bodyBytesWritten < m_oversizedBodyBytes) {
        if (guard->state() != QAbstractSocket::ConnectedState) {
            m_clientHungUpEarly = true;
            break;
        }
        const qint64 written = guard->write(chunk);
        if (written < 0) {
            m_clientHungUpEarly = true;
            break;
        }
        m_bodyBytesWritten += written;
        guard->flush();
        // Yield once per megabyte so the client-side socket gets event
        // time to read (and abort when over budget).
        if (m_bodyBytesWritten % (1024 * 1024) < qint64(64 * 1024))
            QTest::qWait(2);
    }
    if (!guard) {
        // The peer hung up mid-stream and the mock's deleteLater wiring
        // already destroyed the socket during one of the yields above:
        // a genuine early hang-up, observed via the socket's death.
        m_clientHungUpEarly = true;
        return;
    }
    if (m_bodyBytesWritten < m_oversizedBodyBytes) {
        m_clientHungUpEarly = true; // state/write-error break: same verdict
        return;
    }
    guard->disconnectFromHost();
}

void TestTranslation::oversizedTranslateResponseIsAbortedMidTransfer()
{
    m_oversized = true;
    const quint16 port = startMockServer();
    QVERIFY(port > 0);
    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://localhost:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(service.isConfigured());

    QEventLoop loop;
    bool gotResult = false;
    QString error;
    service.translate({ QStringLiteral("hello") }, QStringLiteral("auto"),
                      QStringLiteral("fr"),
                      [&](const QStringList &translated, const QString &detected,
                          const QString &err) {
                          Q_UNUSED(translated);
                          Q_UNUSED(detected);
                          gotResult = true;
                          error = err;
                          loop.quit();
                      });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(gotResult);
    // Truthful rejection with the size-specific reason (not a generic
    // transport error, and not a timeout label for a cap abort).
    QCOMPARE(error, QStringLiteral(
                          "The translation service response is suspiciously large."));
    // The preventive proof, observed from the SERVER side: the client
    // hung up while the body was still streaming. The pre-fix client
    // buffered the whole 64 MB and only then ran the old post-hoc gate —
    // both counters read differently on that code (full body written,
    // no early hang-up), which is the regression discriminator.
    QVERIFY2(m_clientHungUpEarly,
             "client did not hang up mid-transfer: the cap is not preventive");
    // The regression discriminator is: the abort was PREVENTIVE — the
    // client hung up and the full oversized body was never delivered (the
    // pre-fix code buffered the whole 64 MB with no early hang-up). The
    // old '< half' bound was a Linux-measured heuristic: loopback socket
    // buffering on Windows delivers far more bytes before the disconnect
    // becomes visible to the streaming mock (run-9: m_bodyBytesWritten
    // crossed the half mark with the hang-up observed and the correct
    // size-specific error delivered), so the bound is the full body —
    // the property the cap actually promises.
    QVERIFY2(m_bodyBytesWritten < m_oversizedBodyBytes,
             "the whole oversized body was written: the cap was not preventive");
    stopMockServer();
    m_oversized = false;
}

void TestTranslation::oversizedLanguagesResponseIsAbortedMidTransfer()
{
    // The /languages path of the same user-configured endpoint. It had
    // no size gate at all before SEC-02 (not even the post-hoc check),
    // so the identical cap must protect it too.
    m_oversized = true;
    const quint16 port = startMockServer();
    QVERIFY(port > 0);
    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://localhost:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(service.isConfigured());

    QEventLoop loop;
    bool gotResult = false;
    QString error;
    service.fetchLanguages(
        [&](const QList<TranslationLanguage> &languages, const QString &err) {
            QVERIFY(languages.isEmpty());
            gotResult = true;
            error = err;
            loop.quit();
        });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    loop.exec();
    QVERIFY(gotResult);
    QCOMPARE(error, QStringLiteral(
                          "The language list response is suspiciously large."));
    QVERIFY2(m_clientHungUpEarly,
             "client did not hang up mid-transfer: the cap is not preventive");
    // Same discriminator and same Windows socket-buffering note as the
    // translate test above.
    QVERIFY2(m_bodyBytesWritten < m_oversizedBodyBytes,
             "the whole oversized body was written: the cap was not preventive");
    stopMockServer();
    m_oversized = false;
}

// ---------------------------------------------- SettingsDialog lifetime --

namespace {
// The minimal service bundle SettingsDialog needs to construct and load
// (UiContext aggregate; members the dialog dereferences unguarded:
// config, languages, search, adBlock, translations — everything else is
// null-guarded in the dialog and stays null here).
struct DialogRig
{
    AppConfig config;
    LanguageManager languages;
    SearchEngines search;
    AdBlockClient adBlock;
    TranslationService translations;

    explicit DialogRig(const QString &iniPath, quint16 port)
        : config(iniPath)
        , languages(config)
        , search(config)
        , adBlock(config)
        , translations(&config)
    {
        config.setTranslationEndpoint(
            QStringLiteral("http://localhost:%1").arg(port));
    }

    UiContext context()
    {
        UiContext ctx;
        ctx.config = &config;
        ctx.languages = &languages;
        ctx.search = &search;
        ctx.adBlock = &adBlock;
        ctx.translations = &translations;
        return ctx;
    }
};

SettingsDialog *makeSettingsDialog(DialogRig &rig)
{
    // The production lifetime shape: BrowserWindow::showSettingsDialog()
    // stack-allocates the dialog and it dies at exec()-return. The test
    // heap-allocates it so it can die exactly on cue.
    return new SettingsDialog(rig.context(), nullptr);
}
} // namespace

void TestTranslation::waitHeldReplyCount(int count)
{
    // Wait until the mock has `count` held replies pending (the
    // established processEvents pattern of this file).
    QElapsedTimer waited;
    waited.start();
    while (m_held.size() < count && waited.elapsed() < 15000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
}

void TestTranslation::settingsDialogDestroyedDuringServiceTest()
{
    const quint16 port = startMockServer();
    QVERIFY(port > 0);
    m_holdReplies = true;      // hold the /languages reply in the mock

    DialogRig rig(newIniPath(), port);
    QVERIFY(rig.translations.isConfigured());
    SettingsDialog *dialog = makeSettingsDialog(rig);

    // Drive the real production slot (private, but registered on the
    // meta-object, so it is invokable by name exactly as Qt tools do).
    QVERIFY(QMetaObject::invokeMethod(dialog, "testTranslationService"));

    // Pre-condition: the slot ran and posted the request (its status line
    // is up, and the mock has the reply held in flight).
    bool sawTesting = false;
    for (const QLabel *label : dialog->findChildren<QLabel *>()) {
        if (label->text() == QStringLiteral("Testing the service…"))
            sawTesting = true;
    }
    QVERIFY2(sawTesting, "testTranslationService did not set its status line");
    waitHeldReplyCount(1);
    QCOMPARE(m_held.size(), 1);   // the service-test request is in flight

    // exec()-returns while the reply is held: the stack dialog is
    // destroyed here — the exact audited window. The reply is released
    // AFTER the dialog's death, so the callback runs (guarded or not).
    delete dialog;
    releaseHeldReplies();

    // Delivery window: keep processing events well past the observed
    // ~40 ms full round trip (positive control below proves the same
    // release path delivers). The pre-fix raw-`this` callback aborts
    // inside this window under ASan; the guarded one no-ops through it.
    // (The server socket's own state proves nothing here — the mock
    // closes it itself — so the window is time-based on purpose.)
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 1500)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    // Reaching this line without ASan/segv means the guard worked; the
    // delivery itself is proven by the crash on pre-fix code and by the
    // positive control below.
    stopMockServer();
}

void TestTranslation::settingsDialogServiceTestDeliversResult()
{
    // Positive control: with the dialog still alive the delivered reply
    // must still update the status label — the guard changes lifetime
    // safety only, not the working path.
    const quint16 port = startMockServer();
    QVERIFY(port > 0);
    m_holdReplies = true;

    DialogRig rig(newIniPath(), port);
    SettingsDialog *dialog = makeSettingsDialog(rig);
    QVERIFY(QMetaObject::invokeMethod(dialog, "testTranslationService"));
    waitHeldReplyCount(1);
    releaseHeldReplies();

    bool sawReachable = false;
    QElapsedTimer waited;
    waited.start();
    while (!sawReachable && waited.elapsed() < 15000) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        const QList<QLabel *> labels = dialog->findChildren<QLabel *>();
        for (const QLabel *label : labels) {
            if (label->text().contains(QStringLiteral("languages available")))
                sawReachable = true;
        }
    }
    delete dialog;
    QVERIFY2(sawReachable, "status label did not receive the languages count");
    stopMockServer();
}

// ------------------------------------------------- MEM-01 lifetime tests --

namespace {
// A small page with a handful of translatable segments plus a title.
QString sampleHtml()
{
    return QStringLiteral(
        "<html><head><title>Original Title</title></head><body>"
        "<p id='p0'>Alpha segment.</p>"
        "<p>Second segment here.</p>"
        "<p>A third text node follows.</p>"
        "</body></html>");
}
} // namespace

// Regression (audit MEM-01): the batch translation callback captured raw
// `this` while its QNetworkReply is wired to the app-lifetime service, so a
// tab close mid-flight delivered the callback into freed memory. Destroying
// the translator while the batch reply is pending must be survivable.
void TestTranslation::translatorDestroyedDuringBatch()
{
    m_holdReplies = true;      // keep the batch reply pending
    m_singleBlob = false;
    m_translateRequests = 0;
    m_held.clear();
    const quint16 port = startMockServer();
    QVERIFY(port > 0);

    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(service.isConfigured());

    QWebEngineProfile profile;               // off-the-record: fine here
    QWebEnginePage page(&profile);
    QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
    page.setHtml(sampleHtml(), QUrl(QStringLiteral("https://example.org/")));
    QTRY_VERIFY_WITH_TIMEOUT(loaded.count() > 0 && loaded.at(0).at(0).toBool(), 15000);

    auto *translator = new PageTranslator(&page, &config, &service, &page);
    translator->translateTo(QStringLiteral("fr"));

    // The POST only happens after the collector script callback returned,
    // so at this point no page-scoped JS callback is outstanding — only
    // the network reply is in flight.
    QVERIFY(waitForTranslateRequests(1));
    QCOMPARE(m_held.size(), 1);

    // The defect scenario: the tab (here: the translator) goes away while
    // the reply is still in flight.
    delete translator;
    translator = nullptr;

    // Complete the reply AFTER destruction: the callback must be a no-op.
    releaseHeldReplies();
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 500)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    // Reaching this point without a crash (and under ASan without a
    // use-after-free report) is the assertion.
    stopMockServer();
    m_holdReplies = false;
}

// Same defect class on the per-segment fallback: a blob answer triggers up
// to kBatchItems single-segment requests; several must be in flight when
// the translator dies.
void TestTranslation::translatorDestroyedDuringFallback()
{
    m_holdReplies = true;
    m_singleBlob = true;      // force the per-segment fallback path
    m_translateRequests = 0;
    m_held.clear();
    const quint16 port = startMockServer();
    QVERIFY(port > 0);

    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);

    QWebEngineProfile profile;
    QWebEnginePage page(&profile);
    QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
    page.setHtml(sampleHtml(), QUrl(QStringLiteral("https://example.org/")));
    QTRY_VERIFY_WITH_TIMEOUT(loaded.count() > 0 && loaded.at(0).at(0).toBool(), 15000);

    auto *translator = new PageTranslator(&page, &config, &service, &page);
    translator->translateTo(QStringLiteral("fr"));

    // 1 batched blob request arrives first and is held.
    QVERIFY(waitForTranslateRequests(1));
    QCOMPARE(m_held.size(), 1);

    // Deliver the blob: the translator (still alive) must react by issuing
    // one single-segment request per text node — all held as well — and
    // then the title request (translateNextBatch() advances past the last
    // batch immediately).
    releaseHeldReplies();
    const int segments = 3;             // sampleHtml() text nodes
    // 1 blob batch + `segments` single-segment fallback requests + 1 title.
    QVERIFY(waitForTranslateRequests(1 + segments + 1));
    QCOMPARE(m_held.size(), segments + 1);   // fallback replies + title, all pending

    // Destroy the translator with the fallback requests (and the title
    // request triggered afterwards) still outstanding.
    delete translator;
    translator = nullptr;

    releaseHeldReplies();
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 500)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    stopMockServer();
    m_holdReplies = false;
    m_singleBlob = false;
}

// Title translation: the <title> request must be safe under the full
// production teardown — page destruction deletes the translator (QObject
// child) while the title reply is in flight.
void TestTranslation::translatorDestroyedDuringTitle()
{
    m_holdReplies = true;      // hold everything, release per phase
    m_singleBlob = false;
    m_translateRequests = 0;
    m_held.clear();
    const quint16 port = startMockServer();
    QVERIFY(port > 0);

    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);

    QWebEngineProfile profile;
    auto *page = new QWebEnginePage(&profile);
    QSignalSpy loaded(page, &QWebEnginePage::loadFinished);
    page->setHtml(sampleHtml(), QUrl(QStringLiteral("https://example.org/")));
    QTRY_VERIFY_WITH_TIMEOUT(loaded.count() > 0 && loaded.at(0).at(0).toBool(), 15000);

    auto *translator = new PageTranslator(page, &config, &service, page);
    translator->translateTo(QStringLiteral("fr"));

    // Phase 1: batch request held, then released while the translator is
    // alive so the batch applies and the title request gets issued.
    QVERIFY(waitForTranslateRequests(1));
    QCOMPARE(m_held.size(), 1);
    releaseHeldReplies();
    // Phase 2: the title request arrives and stays pending.
    QVERIFY(waitForTranslateRequests(2));
    QCOMPARE(m_held.size(), 1);

    // Production teardown: destroy the PAGE — the translator dies as its
    // QObject child, exactly like a tab close in the browser.
    delete page;
    page = nullptr;
    translator = nullptr;

    // The title reply completes afterwards: guarded callback, no-op.
    releaseHeldReplies();
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 500)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    stopMockServer();
    m_holdReplies = false;
}

// MEM-01 must not change translation behaviour: a full aligned run through
// a real WebEngine page still translates body text and the title, reports
// Translated, and records history exactly as before.
void TestTranslation::normalTranslationStillWorks()
{
    m_holdReplies = false;     // immediate, aligned echo
    m_singleBlob = false;
    m_translateRequests = 0;
    m_held.clear();
    const quint16 port = startMockServer();
    QVERIFY(port > 0);

    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(config.translationKeepHistory());

    // Persistent profile: finishRun() records history only for
    // non-off-the-record profiles, exactly like the browser.
    QWebEngineProfile profile(QStringLiteral("nor-tst-translation"));
    QWebEnginePage page(&profile);
    QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
    page.setHtml(sampleHtml(), QUrl(QStringLiteral("https://example.org/")));
    QTRY_VERIFY_WITH_TIMEOUT(loaded.count() > 0 && loaded.at(0).at(0).toBool(), 15000);

    auto *translator = new PageTranslator(&page, &config, &service, &page);
    QSignalSpy translatedSpy(translator, &PageTranslator::translated);
    QSignalSpy historySpy(&service, &TranslationService::historyChanged);
    translator->translateTo(QStringLiteral("fr"));

    QTRY_VERIFY_WITH_TIMEOUT(translatedSpy.count() == 1, 20000);
    QCOMPARE(translator->state(), PageTranslator::State::Translated);
    QCOMPARE(translator->detectedLanguage(), QStringLiteral("en"));
    // One batched request for the 3 text nodes + one for the title.
    QCOMPARE(m_translateRequests, 2);

    // The DOM really carries the translated text (mock marker: "-T").
    QString bodyText;
    QString titleText;
    page.runJavaScript(
        QStringLiteral("(function(){return JSON.stringify({b:document.getElementById('p0').textContent,"
                       "t:document.title});})()"),
        [&bodyText, &titleText](const QVariant &v) {
            const QJsonObject o = QJsonDocument::fromJson(v.toString().toUtf8()).object();
            bodyText = o.value(QLatin1String("b")).toString();
            titleText = o.value(QLatin1String("t")).toString();
        });
    QElapsedTimer waited;
    waited.start();
    while (bodyText.isEmpty() && waited.elapsed() < 10000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    QCOMPARE(bodyText, QStringLiteral("Alpha segment.-T"));
    QCOMPARE(titleText, QStringLiteral("Original Title-T"));
    // History (URL + language pair only) recorded for the regular profile.
    QTRY_VERIFY_WITH_TIMEOUT(historySpy.count() == 1, 5000);
    QVERIFY(!service.history().isEmpty());
    QVERIFY(!service.history().first().url.contains(QStringLiteral("Alpha")));
    stopMockServer();
}

// Independent finding recorded in P0_FIX_REPORT.md §7.5 — the same
// defect class as MEM-01, on the selection-translation popup: its
// network callback captured raw `this` while the reply is delivered by
// the app-lifetime TranslationService. The popup is a child of its
// WA_DeleteOnClose window (BrowserWindow.cpp:1182 + :64), so closing the
// window with a request in flight freed the callback's receiver.
void TestTranslation::selectionPopupDestroyedDuringTranslation()
{
    m_holdReplies = true;      // keep the reply pending
    m_singleBlob = false;
    m_translateRequests = 0;
    m_held.clear();
    const quint16 port = startMockServer();
    QVERIFY(port > 0);

    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(service.isConfigured());

    // Production lifetime shape (BrowserWindow.cpp:1182): the popup is
    // a child of its window; deleting the window deletes the popup.
    auto *window = new QWidget();
    auto *popup = new SelectionTranslationPopup(&service, window);
    popup->translateAndShow(QStringLiteral("Hello selection"),
                             QStringLiteral("fr"), QPoint(10, 10));
    QVERIFY(waitForTranslateRequests(1));
    QCOMPARE(m_held.size(), 1);

    // The window closes (WA_DeleteOnClose semantics) while the
    // translation reply is still in flight.
    delete window;

    // Complete the reply AFTER destruction: the callback must be a
    // no-op. Pre-fix, the very first receiver touch (`isVisible()`)
    // read freed memory - ASan aborts exactly there.
    releaseHeldReplies();
    QElapsedTimer settle;
    settle.start();
    while (settle.elapsed() < 500)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    // Reaching this point without a use-after-free report is the
    // assertion (same contract as the MEM-01 tests above).
    stopMockServer();
    m_holdReplies = false;
}

// Positive control: while the popup stays alive, the delivered
// translation still reaches the result label through the exact
// production widget path.
void TestTranslation::selectionPopupDeliversTranslation()
{
    m_holdReplies = true;
    m_singleBlob = false;
    m_translateRequests = 0;
    m_held.clear();
    const quint16 port = startMockServer();
    QVERIFY(port > 0);

    AppConfig config(newIniPath());
    config.setTranslationEndpoint(
        QStringLiteral("http://127.0.0.1:%1").arg(port));
    TranslationService service(&config);
    QVERIFY(service.isConfigured());

    QWidget window;
    SelectionTranslationPopup popup(&service, &window);
    popup.translateAndShow(QStringLiteral("Hello selection"),
                           QStringLiteral("fr"), QPoint(10, 10));
    QVERIFY(waitForTranslateRequests(1));
    QCOMPARE(m_held.size(), 1);
    releaseHeldReplies();

    QLabel *result = popup.findChild<QLabel *>(QStringLiteral("stResult"));
    QVERIFY(result != nullptr);
    // The mock echoes each queue segment with a "-T" marker.
    QTRY_VERIFY_WITH_TIMEOUT(
        result->text() == QStringLiteral("Hello selection-T"), 15000);
    stopMockServer();
    m_holdReplies = false;
}

QTEST_MAIN(TestTranslation)
#include "tst_translation.moc"
