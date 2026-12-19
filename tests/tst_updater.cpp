// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
//
// tst_updater — offline regression suite for the update system
// (INSTALLER_UPDATE_REPORT.md §5).
//
// Everything runs against a loopback-only mock HTTP server plus, where
// signatures are involved, an Ed25519 keypair generated AT RUNTIME via
// the openssl command line. No private key material is ever stored in
// this repository, and no real network host is contacted.

#include <updater/Ed25519Verifier.h>
#include <updater/SemVer.h>
#include <updater/UpdaterService.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <functional>

// ---------------------------------------------------------------- helpers --

// Minimal loopback HTTP/1.1 server: one static response per exact path.
class MockHttpServer : public QObject
{
    Q_OBJECT
public:
    explicit MockHttpServer(QObject *parent = nullptr)
        : QObject(parent)
    {
        m_server = new QTcpServer(this);
        if (!m_server->listen(QHostAddress::LocalHost))
            return;
        connect(m_server, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket *client = m_server->nextPendingConnection();
            if (!client)
                return;
            connect(client, &QTcpSocket::disconnected, client,
                    &QTcpSocket::deleteLater);
            connect(client, &QTcpSocket::readyRead, this,
                    [this, client]() { serveIfReady(client); });
        });
    }

    quint16 port() const { return m_server ? m_server->serverPort() : 0; }
    bool isListening() const { return m_server && m_server->isListening(); }

    void setResponse(const QString &path, const QByteArray &body,
                     const QByteArray &contentType
                     = QByteArrayLiteral("application/octet-stream"))
    {
        m_paths.insert(path, qMakePair(body, contentType));
    }

private:
    void serveIfReady(QTcpSocket *client)
    {
        const QByteArray peeked = client->peek(8192);
        if (!peeked.contains("\r\n"))
            return;
        client->readAll(); // tiny GETs only; headers discarded wholesale
        const QList<QByteArray> requestLine = peeked.left(peeked.indexOf("\r\n"))
                                                  .split(' ');
        const QString path = requestLine.size() > 1
                                 ? QString::fromLatin1(requestLine.at(1))
                                 : QString();

        QByteArray body;
        QByteArray contentType;
        QByteArray status = "200 OK";
        if (m_paths.contains(path)) {
            body = m_paths.value(path).first;
            contentType = m_paths.value(path).second;
        } else {
            status = "404 Not Found";
            body = QByteArrayLiteral("not found");
            contentType = "text/plain";
        }
        QByteArray head = "HTTP/1.1 " + status + "\r\n";
        head += "Content-Type: " + contentType + "\r\n";
        head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        head += "Connection: close\r\n\r\n";
        client->write(head);
        client->write(body);
        client->flush();
        client->disconnectFromHost();
    }

    QTcpServer *m_server = nullptr;
    QMap<QString, QPair<QByteArray, QByteArray>> m_paths;
};

static bool waitFor(const std::function<bool()> &predicate, int timeoutMs = 8000)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    return true;
}

static QByteArray sha256(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

static bool opensslCliAvailable()
{
    QProcess proc;
    proc.start(QStringLiteral("openssl"), { QStringLiteral("version") });
    return proc.waitForStarted(3000) && proc.waitForFinished(3000)
           && proc.exitCode() == 0;
}

static QByteArray runOpenSsl(const QStringList &args, const QString &workDir,
                             bool *ok = nullptr)
{
    QProcess proc;
    proc.setWorkingDirectory(workDir);
    proc.start(QStringLiteral("openssl"), args);
    if (!proc.waitForStarted(5000)
        || !proc.waitForFinished(15000)) {
        if (ok)
            *ok = false;
        return QByteArray();
    }
    const bool success = proc.exitStatus() == QProcess::NormalExit
                         && proc.exitCode() == 0;
    if (ok)
        *ok = success;
    return success ? proc.readAllStandardOutput() : QByteArray();
}

// An ephemeral Ed25519 keypair, generated and kept inside a temp dir.
struct EphemeralKey
{
    bool valid = false;
    QString pubHex;
    QTemporaryDir dir;

    bool signFile(const QString &inPath, const QString &outPath) const
    {
        bool ok = false;
        runOpenSsl({ QStringLiteral("pkeyutl"), QStringLiteral("-sign"),
                     QStringLiteral("-inkey"), QStringLiteral("key.pem"),
                     QStringLiteral("-rawin"), QStringLiteral("-in"), inPath,
                     QStringLiteral("-out"), outPath },
                   dir.path(), &ok);
        return ok;
    }
};

static EphemeralKey makeKey()
{
    EphemeralKey key;
    if (!key.dir.isValid())
        return key;
    bool ok = false;
    runOpenSsl({ QStringLiteral("genpkey"), QStringLiteral("-algorithm"),
                 QStringLiteral("ed25519"),
                 QStringLiteral("-out"), QStringLiteral("key.pem") },
               key.dir.path(), &ok);
    if (!ok)
        return key;
    const QByteArray der = runOpenSsl(
        { QStringLiteral("pkey"), QStringLiteral("-in"), QStringLiteral("key.pem"),
          QStringLiteral("-pubout"), QStringLiteral("-outform"),
          QStringLiteral("DER") },
        key.dir.path(), &ok);
    if (!ok || der.size() != 44)
        return key;
    key.pubHex = QString::fromLatin1(der.mid(12).toHex());
    key.valid = key.pubHex.size() == 64;
    return key;
}

struct ReleaseFixture
{
    QString tagName = QStringLiteral("v9.9.9");
    bool prerelease = false;
    bool draft = false;
    bool includeSums = true;
    bool includeSig = true;
    bool tamperAssetHash = false;  // correctly signed manifest, WRONG hash
    bool badSignature = false;     // manifest signed by a different key
    bool wrongReportedSize = false;
    QByteArray assetBytes;
    QString channel = QStringLiteral("linux-deb");
    QString extraDigest;           // overrides the feed "digest" field
};

// Assembles the release feed + assets on the mock server; returns the
// feed URL (invalid on setup failure).
static QUrl setupRelease(MockHttpServer *server, const EphemeralKey &key,
                         const ReleaseFixture &fixture)
{
    const QString version = fixture.tagName.mid(fixture.tagName.startsWith(QLatin1Char('v')) ? 1 : 0);
    const QString assetName = UpdaterService::expectedAssetName(fixture.channel, version);
    if (assetName.isEmpty())
        return QUrl();

    const QString sumsName = QStringLiteral("SHA256SUMS");
    const QString sigName = QStringLiteral("SHA256SUMS.sig");
    const QString base = QStringLiteral("/releases/download/%1/").arg(version);

    QByteArray manifestHash = sha256(fixture.assetBytes);
    if (fixture.tamperAssetHash)
        manifestHash[0] = manifestHash[0] == '0' ? '1' : '0';
    const QByteArray manifest = manifestHash + "  " + assetName.toUtf8() + "\n";

    const QString feedBase = QStringLiteral("http://127.0.0.1:%1")
                                 .arg(server->port());
    server->setResponse(base + assetName, fixture.assetBytes);
    if (fixture.includeSums)
        server->setResponse(base + sumsName, manifest);

    QByteArray sigBytes;
    if (fixture.includeSig) {
        if (key.valid) {
            const QString inPath = key.dir.path() + QStringLiteral("/manifest");
            const QString outPath = key.dir.path() + QStringLiteral("/manifest.sig");
            {
                QFile in(inPath);
                if (!in.open(QIODevice::WriteOnly))
                    return QUrl();
                in.write(manifest);
            }
            const bool signedOk = fixture.badSignature
                                      ? [&]() {
                                            const EphemeralKey other = makeKey();
                                            return other.valid
                                                   && other.signFile(inPath, outPath);
                                        }()
                                      : key.signFile(inPath, outPath);
            if (!signedOk)
                return QUrl();
            QFile out(outPath);
            if (!out.open(QIODevice::ReadOnly))
                return QUrl();
            sigBytes = out.readAll();
        } else {
            sigBytes = QByteArray(64, '\0'); // presence-only (check phase)
        }
        server->setResponse(base + sigName, sigBytes);
    }

    QJsonArray assets;
    {
        QJsonObject asset;
        asset.insert(QStringLiteral("name"), assetName);
        asset.insert(QStringLiteral("size"),
                     double(fixture.assetBytes.size()
                            + (fixture.wrongReportedSize ? 1000 : 0)));
        if (!fixture.extraDigest.isEmpty())
            asset.insert(QStringLiteral("digest"), fixture.extraDigest);
        asset.insert(QStringLiteral("browser_download_url"),
                    feedBase + base + assetName);
        assets.append(asset);
        if (fixture.includeSums) {
            QJsonObject sums;
            sums.insert(QStringLiteral("name"), sumsName);
            sums.insert(QStringLiteral("browser_download_url"),
                        feedBase + base + sumsName);
            assets.append(sums);
        }
        if (fixture.includeSig) {
            QJsonObject sig;
            sig.insert(QStringLiteral("name"), sigName);
            sig.insert(QStringLiteral("browser_download_url"),
                       feedBase + base + sigName);
            assets.append(sig);
        }
    }
    QJsonObject release;
    release.insert(QStringLiteral("tag_name"), fixture.tagName);
    release.insert(QStringLiteral("name"), QStringLiteral("Test release"));
    release.insert(QStringLiteral("body"),
                   QStringLiteral("Changelog line 1.\nLine 2."));
    release.insert(QStringLiteral("draft"), fixture.draft);
    release.insert(QStringLiteral("prerelease"), fixture.prerelease);
    release.insert(QStringLiteral("assets"), assets);
    release.insert(QStringLiteral("html_url"), feedBase + QStringLiteral("/page"));

    server->setResponse(QStringLiteral("/releases/latest"),
                        QJsonDocument(release).toJson(QJsonDocument::Compact),
                        QByteArrayLiteral("application/json"));
    return QUrl(feedBase + QStringLiteral("/releases/latest"));
}

class tst_updater : public QObject
{
    Q_OBJECT

private slots:
    void semverParsing();
    void semverCompare();
    void manifestEntryParsing();
    void ed25519Verifier();
    void detectChannelMatrix();
    void expectedAssetNames();
    void checkFindsNewerStable();
    void checkNoUpdate();
    void checkRejectsPrereleaseTag();
    void checkRejectsPrereleaseFlag();
    void checkRejectsDraft();
    void checkRefusesReleaseWithoutSignature();
    void checkFeedUnreachable();
    void downloadVerifiesAndReachesInstall();
    void downloadTamperedPackage();
    void downloadBadSignature();
    void downloadDigestMismatch();
    void downloadSizeMismatch();
    void cancelDuringDownload();
    void destroyDuringDownload();
    void unsupportedChannelRefusesSelfInstall();
    void appimageReplaceFlow();
};

// ------------------------------------------------------------------ SemVer --

void tst_updater::semverParsing()
{
    int maj = 0, min = 0, pat = 0;
    bool pre = true;

    QVERIFY(SemVer::parse(QStringLiteral("1.3.0"), &maj, &min, &pat, &pre));
    QCOMPARE(maj, 1);
    QCOMPARE(min, 3);
    QCOMPARE(pat, 0);
    QVERIFY(!pre);

    QVERIFY(SemVer::parse(QStringLiteral("v2.10.3"), &maj, &min, &pat, &pre));
    QCOMPARE(maj, 2);
    QCOMPARE(min, 10);
    QCOMPARE(pat, 3);
    QVERIFY(!pre);

    QVERIFY(SemVer::parse(QStringLiteral("9.9.9-rc1"), &maj, &min, &pat, &pre));
    QVERIFY(pre);
    QCOMPARE(maj, 9);

    QVERIFY(!SemVer::parse(QStringLiteral("1.2"), &maj, &min, &pat, &pre));
    QVERIFY(!SemVer::parse(QStringLiteral("1.2.3.4"), &maj, &min, &pat, &pre));
    QVERIFY(!SemVer::parse(QStringLiteral("x.y.z"), &maj, &min, &pat, &pre));
    QVERIFY(!SemVer::parse(QString(), &maj, &min, &pat, &pre));
    QVERIFY(!SemVer::parse(QStringLiteral("1.2.-3"), &maj, &min, &pat, &pre));
    QVERIFY(!SemVer::parse(QStringLiteral("v"), &maj, &min, &pat, &pre));
    QVERIFY(SemVer::isPrerelease(QStringLiteral("2.0.0-beta")));
    QVERIFY(!SemVer::isPrerelease(QStringLiteral("2.0.0")));
}

void tst_updater::semverCompare()
{
    QCOMPARE(SemVer::compare(QStringLiteral("1.4.0"), QStringLiteral("1.3.0")), 1);
    QCOMPARE(SemVer::compare(QStringLiteral("1.3.0"), QStringLiteral("1.4.0")), -1);
    QCOMPARE(SemVer::compare(QStringLiteral("v1.3.0"), QStringLiteral("1.3.0")), 0);
    QCOMPARE(SemVer::compare(QStringLiteral("2.0.0"), QStringLiteral("1.99.99")), 1);
    QCOMPARE(SemVer::compare(QStringLiteral("10.0.0"), QStringLiteral("9.0.0")), 1);
    // Pre-releases sort BEFORE their own release…
    QCOMPARE(SemVer::compare(QStringLiteral("2.0.0-rc1"), QStringLiteral("2.0.0")), -1);
    // …but the service-level isPrerelease gate decides before any compare.
    // Unparseable input never wins.
    QVERIFY(!SemVer::isNewer(QStringLiteral("garbage"), QStringLiteral("1.0.0")));
    QCOMPARE(SemVer::compare(QStringLiteral("garbage"), QStringLiteral("1.0.0")), 0);
    QVERIFY(SemVer::isNewer(QStringLiteral("1.3.1"), QStringLiteral("1.3.0")));
    QVERIFY(!SemVer::isNewer(QStringLiteral("1.3.0"), QStringLiteral("1.3.1")));
}

void tst_updater::manifestEntryParsing()
{
    const QByteArray manifest =
        "aaaa1111aaaa1111aaaa1111aaaa1111aaaa1111aaaa1111aaaa1111aaaa1111aaaa1111  other-package.deb\n"
        "bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222  nor-browser_9.9.9_amd64.deb\n"
        "cccc3333cccc3333cccc3333cccc3333cccc3333cccc3333cccc3333cccc3333 *NOR-Browser-9.9.9-x86_64.AppImage\n"
        "malformed line without spaces\n"
        "dddd4444dddd4444  \n";
    QCOMPARE(UpdaterService::manifestEntry(manifest, QStringLiteral("nor-browser_9.9.9_amd64.deb")),
             QStringLiteral("bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222bbbb2222"));
    QCOMPARE(UpdaterService::manifestEntry(manifest, QStringLiteral("NOR-Browser-9.9.9-x86_64.AppImage")),
             QStringLiteral("cccc3333cccc3333cccc3333cccc3333cccc3333cccc3333cccc3333cccc3333"));
    // Wrong name -> not found.
    QVERIFY(UpdaterService::manifestEntry(manifest, QStringLiteral("no-such-file")).isEmpty());
    // Exact-name discipline: a longer name sharing the prefix must not match.
    QVERIFY(UpdaterService::manifestEntry(manifest, QStringLiteral("nor-browser_9.9.9_amd64.deb.evil")).isEmpty());
    // Empty manifest -> empty result.
    QVERIFY(UpdaterService::manifestEntry(QByteArray(), QStringLiteral("x")).isEmpty());
}

void tst_updater::ed25519Verifier()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");

    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    const QByteArray message = QByteArrayLiteral("the manifest bytes");

    QFile msgFile(key.dir.path() + QStringLiteral("/msg"));
    QVERIFY(msgFile.open(QIODevice::WriteOnly));
    msgFile.write(message);
    msgFile.close();
    const QString sigPath = key.dir.path() + QStringLiteral("/msg.sig");
    QVERIFY(key.signFile(msgFile.fileName(), sigPath));
    QFile sigFile(sigPath);
    QVERIFY(sigFile.open(QIODevice::ReadOnly));
    const QByteArray sig = sigFile.readAll();
    QCOMPARE(sig.size(), 64);

    QVERIFY(Ed25519Verifier::verify(key.pubHex, message, sig));
    // Tampered message -> reject.
    QVERIFY(!Ed25519Verifier::verify(key.pubHex, message + 'x', sig));
    // Tampered signature -> reject.
    QByteArray badSig = sig;
    badSig[0] = badSig.at(0) ^ char(0x01);
    QVERIFY(!Ed25519Verifier::verify(key.pubHex, message, badSig));
    // A different public key -> reject.
    const EphemeralKey other = makeKey();
    if (other.valid)
        QVERIFY(!Ed25519Verifier::verify(other.pubHex, message, sig));
    // Garbage inputs -> reject.
    QVERIFY(!Ed25519Verifier::verify(QStringLiteral("zz"), message, sig));
    QVERIFY(!Ed25519Verifier::verify(key.pubHex, message, QByteArray(10, 'x')));
}

void tst_updater::detectChannelMatrix()
{
#ifdef Q_OS_WIN
    QCOMPARE(UpdaterService::detectChannel(QStringLiteral("C:/x/y.exe"),
                                          QString(), false),
             QStringLiteral("windows-installer"));
#else
    QCOMPARE(UpdaterService::detectChannel(QStringLiteral("/home/u/Apps/NR.AppImage"),
                                          QStringLiteral("/home/u/Apps/NR.AppImage"),
                                          true),
             QStringLiteral("linux-appimage"));
    QCOMPARE(UpdaterService::detectChannel(QStringLiteral("/usr/bin/nor-browser"),
                                          QString(), true),
             QStringLiteral("linux-deb"));
    QCOMPARE(UpdaterService::detectChannel(QStringLiteral("/opt/nor-browser/bin/nor-browser"),
                                          QString(), true),
             QStringLiteral("linux-deb"));
    QCOMPARE(UpdaterService::detectChannel(QStringLiteral("/home/z/build/nor-browser"),
                                          QString(), false),
             QStringLiteral("unsupported"));
    QCOMPARE(UpdaterService::detectChannel(QStringLiteral("/usr/bin/nor-browser"),
                                          QString(), false),
             QStringLiteral("unsupported"));
#endif
}

void tst_updater::expectedAssetNames()
{
    QCOMPARE(UpdaterService::expectedAssetName(QStringLiteral("windows-installer"),
                                               QStringLiteral("1.4.0")),
             QStringLiteral("NOR-Browser-Setup-1.4.0-x64.exe"));
    QCOMPARE(UpdaterService::expectedAssetName(QStringLiteral("linux-deb"),
                                               QStringLiteral("1.4.0")),
             QStringLiteral("nor-browser_1.4.0_amd64.deb"));
    QCOMPARE(UpdaterService::expectedAssetName(QStringLiteral("linux-appimage"),
                                               QStringLiteral("1.4.0")),
             QStringLiteral("NOR-Browser-1.4.0-x86_64.AppImage"));
    QVERIFY(UpdaterService::expectedAssetName(QStringLiteral("unsupported"),
                                              QStringLiteral("1.4.0"))
            .isEmpty());
}

// ------------------------------------------------------------ service flow --

void tst_updater::checkFindsNewerStable()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey(); // sig presence is enough here
    ReleaseFixture fixture;
    fixture.assetBytes = QByteArray(64 * 1024, 0x7f);
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    if (key.valid)
        service.setPublicKeyHexForTesting(key.pubHex);
    service.checkForUpdates();

    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    QCOMPARE(service.pendingUpdate().version, QStringLiteral("9.9.9"));
    QCOMPARE(service.pendingUpdate().assetName,
             QStringLiteral("nor-browser_9.9.9_amd64.deb"));
    QVERIFY(service.pendingUpdate().releaseNotes.contains(QLatin1String("Changelog")));
}

void tst_updater::checkNoUpdate()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey();
    ReleaseFixture same;
    same.tagName = QStringLiteral("v") + UpdaterService::currentVersion();
    same.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feedSame = setupRelease(&server, key, same);
    QVERIFY(feedSame.isValid());
    UpdaterService service;
    service.setFeedUrlForTesting(feedSame);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::NoUpdate
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::NoUpdate);

    // Older release -> also NoUpdate (never a downgrade).
    MockHttpServer server2;
    QVERIFY(server2.isListening());
    ReleaseFixture older;
    older.tagName = QStringLiteral("v0.0.1");
    older.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feedOlder = setupRelease(&server2, key, older);
    QVERIFY(feedOlder.isValid());
    UpdaterService service2;
    service2.setFeedUrlForTesting(feedOlder);
    service2.setChannelForTesting(QStringLiteral("linux-deb"));
    service2.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service2.state() == UpdaterState::NoUpdate
               || service2.state() == UpdaterState::Error;
    }));
    QCOMPARE(service2.state(), UpdaterState::NoUpdate);
}

void tst_updater::checkRejectsPrereleaseTag()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey();
    ReleaseFixture fixture;
    fixture.tagName = QStringLiteral("v9.9.9-rc1");
    fixture.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());
    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::NoUpdate
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("pre-release"),
                                         Qt::CaseInsensitive));
}

void tst_updater::checkRejectsPrereleaseFlag()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey();
    ReleaseFixture fixture;
    fixture.prerelease = true;
    fixture.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());
    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::NoUpdate
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("pre-release"),
                                         Qt::CaseInsensitive));
}

void tst_updater::checkRejectsDraft()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey();
    ReleaseFixture fixture;
    fixture.draft = true;
    fixture.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());
    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::NoUpdate
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("draft"),
                                         Qt::CaseInsensitive));
}

void tst_updater::checkRefusesReleaseWithoutSignature()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey();
    ReleaseFixture fixture;
    fixture.includeSig = false;
    fixture.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());
    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::NoUpdate
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("signature"),
                                         Qt::CaseInsensitive));
}

void tst_updater::checkFeedUnreachable()
{
    // Nothing listens on this port.
    QTcpServer probe;
    QVERIFY(probe.listen(QHostAddress::LocalHost));
    const int deadPort = probe.serverPort();
    probe.close();

    UpdaterService service;
    service.setFeedUrlForTesting(
        QUrl(QStringLiteral("http://127.0.0.1:%1/x").arg(deadPort)));
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::NoUpdate
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
}

void tst_updater::downloadVerifiesAndReachesInstall()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.assetBytes = QByteArray(200 * 1024, 0);
    for (int i = 0; i < fixture.assetBytes.size(); ++i)
        fixture.assetBytes[i] = char(i % 251);
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);

    QSignalSpy progress(&service, &UpdaterService::downloadProgress);
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::ReadyToInstall);
    QVERIFY(progress.count() > 0);
    QVERIFY(!service.verifiedPackagePath().isEmpty());

    QFile verified(service.verifiedPackagePath());
    QVERIFY(verified.open(QIODevice::ReadOnly));
    QCOMPARE(verified.readAll(), fixture.assetBytes);
    verified.close();

    // Cleanup drops the temp files; the state is left as-is (no install
    // was attempted).
    const QString wasPath = service.verifiedPackagePath();
    service.cleanupTemp();
    QVERIFY(!QFileInfo::exists(wasPath));
    QVERIFY(service.verifiedPackagePath().isEmpty());
}

void tst_updater::downloadTamperedPackage()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.tamperAssetHash = true; // correct signature over a WRONG hash
    fixture.assetBytes = QByteArrayLiteral("the real bytes");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("checksum"),
                                         Qt::CaseInsensitive));
    QVERIFY(service.verifiedPackagePath().isEmpty());
}

void tst_updater::downloadBadSignature()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.badSignature = true; // signed by a DIFFERENT key
    fixture.assetBytes = QByteArrayLiteral("the real bytes");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex); // verified against `key`
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("signature"),
                                         Qt::CaseInsensitive));
    QVERIFY(service.verifiedPackagePath().isEmpty());
}

void tst_updater::downloadDigestMismatch()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.assetBytes = QByteArrayLiteral("the real bytes");
    // GitHub-style digest contradicting the signed manifest.
    fixture.extraDigest = QStringLiteral(
        "sha256:0000000000000000000000000000000000000000000000000000000000000000");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("digest"),
                                         Qt::CaseInsensitive));
}

void tst_updater::downloadSizeMismatch()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.assetBytes = QByteArrayLiteral("12345678");
    fixture.wrongReportedSize = true; // feed claims +1000 bytes
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::Error);
    QVERIFY(service.errorText().contains(QLatin1String("size"),
                                         Qt::CaseInsensitive));
}

void tst_updater::cancelDuringDownload()
{
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.assetBytes = QByteArray(4 * 1024 * 1024, 0x55);
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex);
    service.setChannelForTesting(QStringLiteral("linux-deb"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);

    service.startDownload();
    QVERIFY(waitFor([&] { return service.state() == UpdaterState::Downloading; }));
    service.cancel();
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    QVERIFY(service.verifiedPackagePath().isEmpty());
    // Restart after cancel — the full flow must recover.
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::ReadyToInstall);
}

void tst_updater::destroyDuringDownload()
{
    // Lifetime regression (the P1 lesson): the update dialog/service can
    // be destroyed at ANY moment, including mid-download. The destructor
    // aborts and drops the in-flight reply; nothing may crash or leak
    // (the sanitizer build asserts the same).
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.assetBytes = QByteArray(8 * 1024 * 1024, 0x66);
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    {
        UpdaterService service;
        service.setFeedUrlForTesting(feed);
        service.setPublicKeyHexForTesting(key.pubHex);
        service.setChannelForTesting(QStringLiteral("linux-deb"));
        service.checkForUpdates();
        QVERIFY(waitFor([&] {
            return service.state() == UpdaterState::UpdateAvailable
                   || service.state() == UpdaterState::Error;
        }));
        QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
        service.startDownload();
        QVERIFY(waitFor([&] { return service.state() == UpdaterState::Downloading; }));
    } // <- destroyed here, reply still in flight
    // The event loop must survive the teardown (QPointer guard holds).
    QTest::qWait(200);
    QVERIFY(true);
}

void tst_updater::unsupportedChannelRefusesSelfInstall()
{
    MockHttpServer server;
    QVERIFY(server.isListening());
    const EphemeralKey key = makeKey();
    ReleaseFixture fixture;
    // The release itself carries a normal deb asset; the SERVICE is told
    // it runs as an unsupported (build-tree / manually copied) install,
    // which must short-circuit before any asset is even resolved.
    fixture.channel = QStringLiteral("linux-deb");
    fixture.assetBytes = QByteArrayLiteral("pkg");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setChannelForTesting(QStringLiteral("unsupported"));
    QSignalSpy finished(&service, &UpdaterService::checkFinished);
    service.checkForUpdates();
    QVERIFY(waitFor([&] { return finished.count() >= 1; }));
    // The dialog still shows the release info…
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    QCOMPARE(finished.first().at(0).toBool(), true);
    // …flagged as an unsupported install channel…
    QCOMPARE(finished.first().at(1).toString(),
             QStringLiteral("unsupported-channel"));
    // …no package asset was resolved: download is a no-op…
    service.startDownload();
    QTest::qWait(150);
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    // …and the install step refuses.
    QVERIFY(!service.launchInstall());
}

void tst_updater::appimageReplaceFlow()
{
#ifdef Q_OS_WIN
    QSKIP("AppImage replace is a Linux-only install channel");
#else
    if (!opensslCliAvailable())
        QSKIP("openssl CLI not available on this machine");
    const EphemeralKey key = makeKey();
    if (!key.valid)
        QSKIP("could not generate an ephemeral Ed25519 keypair");

    QTemporaryDir home;
    QVERIFY(home.isValid());
    const QString appimagePath = home.path() + QStringLiteral("/NOR-Test.AppImage");
    {
        QFile f(appimagePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("OLD BINARY");
    }
    qputenv("APPIMAGE", appimagePath.toUtf8());
    auto cleanupEnv = qScopeGuard([] { qputenv("APPIMAGE", QByteArray()); });
    Q_UNUSED(cleanupEnv)

    MockHttpServer server;
    QVERIFY(server.isListening());
    ReleaseFixture fixture;
    fixture.channel = QStringLiteral("linux-appimage");
    fixture.assetBytes = QByteArrayLiteral("NEW BINARY v9.9.9");
    const QUrl feed = setupRelease(&server, key, fixture);
    QVERIFY(feed.isValid());

    UpdaterService service;
    service.setFeedUrlForTesting(feed);
    service.setPublicKeyHexForTesting(key.pubHex);
    service.setChannelForTesting(QStringLiteral("linux-appimage"));
    service.checkForUpdates();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::UpdateAvailable
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::UpdateAvailable);
    QCOMPARE(service.pendingUpdate().assetName,
             QStringLiteral("NOR-Browser-9.9.9-x86_64.AppImage"));
    service.startDownload();
    QVERIFY(waitFor([&] {
        return service.state() == UpdaterState::ReadyToInstall
               || service.state() == UpdaterState::Error;
    }));
    QCOMPARE(service.state(), UpdaterState::ReadyToInstall);

    QSignalSpy launched(&service, &UpdaterService::installLaunched);
    QVERIFY(service.launchInstall());
    QVERIFY(waitFor([&] { return launched.count() == 1; }));
    QCOMPARE(launched.first().at(0).toBool(), true);

    QFile current(appimagePath);
    QVERIFY(current.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromLatin1(current.readAll()),
             QStringLiteral("NEW BINARY v9.9.9"));
    QFile backup(appimagePath + QStringLiteral(".old"));
    QVERIFY(backup.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromLatin1(backup.readAll()), QStringLiteral("OLD BINARY"));
#endif
}

QTEST_MAIN(tst_updater)
#include "tst_updater.moc"
