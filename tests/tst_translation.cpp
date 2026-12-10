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
#include <QtTest>

#include <QTemporaryDir>
#include <QTcpServer>
#include <QThread>

#include <core/AppConfig.h>
#include <engine/PageTranslator.h>
#include <core/TranslationService.h>

class TestTranslation : public QObject
{
    Q_OBJECT

private slots:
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

private:
    QString newIniPath();
    quint16 startMockServer();
    void stopMockServer();

    QTcpServer *m_server = nullptr;
};

static int s_counter = 0;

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
                    // Echo the queue back with a marker suffix per segment.
                    const QJsonDocument doc = QJsonDocument::fromJson(body);
                    const QJsonArray q = doc.object().value("q").toArray();
                    QJsonArray out;
                    for (const QJsonValue &v : q)
                        out.append(v.toString() + QStringLiteral("-T"));
                    QJsonObject obj;
                    obj.insert(QStringLiteral("translatedText"), out);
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

QTEST_MAIN(TestTranslation)
#include "tst_translation.moc"
