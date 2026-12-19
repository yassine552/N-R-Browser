// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <updater/UpdaterService.h>
#include <updater/Ed25519Verifier.h>
#include <updater/ReleaseSigningKey.h>
#include <updater/SemVer.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>

#include <algorithm>
#include <chrono>

// Hard caps mirroring the SEC-02 lesson: never let an untrusted feed
// drive unbounded memory use.
static constexpr qint64 kMaxFeedBytes = 4 * 1024 * 1024;      // 4 MiB
static constexpr qint64 kMaxPackageBytes = 1024 * 1024 * 1024; // 1 GiB
static constexpr int kRequestTimeoutMs = 15000;

static const char kGitHubReposBase[] = "https://api.github.com/repos/yassine552/N-R-Browser";
static const char kReleasesPage[] = "https://github.com/yassine552/N-R-Browser/releases/latest";
static const char kSumsAssetName[] = "SHA256SUMS";
static const char kSumsSigAssetName[] = "SHA256SUMS.sig";

UpdaterService::UpdaterService(QObject *parent)
    : QObject(parent)
    , m_feedUrl(QString::fromLatin1(kGitHubReposBase) + QStringLiteral("/releases/latest"))
    , m_publicKeyHex(QString::fromLatin1(ReleaseSigningKey::kEd25519PublicKeyHex))
{
    m_nam = new QNetworkAccessManager(this);
}

UpdaterService::~UpdaterService()
{
    cancel();
    delete m_temp;
}

// ---------------------------------------------------------------- helpers --

QString UpdaterService::currentVersion()
{
    return QStringLiteral(NOR_VERSION);
}

QString UpdaterService::detectChannel(const QString &appFilePath,
                                      const QString &appimageEnvValue,
                                      bool dpkgPresent)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(appFilePath)
    Q_UNUSED(appimageEnvValue)
    Q_UNUSED(dpkgPresent)
    return QStringLiteral("windows-installer");
#else
    if (!appimageEnvValue.isEmpty())
        return QStringLiteral("linux-appimage");
    const QString path = QFileInfo(appFilePath).absoluteFilePath();
    if (dpkgPresent && (path.startsWith(QLatin1String("/usr/"))
                        || path.startsWith(QLatin1String("/opt/"))))
        return QStringLiteral("linux-deb");
    return QStringLiteral("unsupported");
#endif
}

QString UpdaterService::detectChannel()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows-installer");
#else
    const QString appimage = qEnvironmentVariable("APPIMAGE");
    const bool dpkg = QFileInfo::exists(QStringLiteral("/usr/bin/dpkg"));
    return detectChannel(QCoreApplication::applicationFilePath(), appimage, dpkg);
#endif
}

QString UpdaterService::manifestName(const QString &version, const QString &channel)
{
    // The single, unified asset-naming convention (release workflow and
    // updater MUST agree on these exact strings).
    if (channel == QLatin1String("windows-installer"))
        return QStringLiteral("NOR-Browser-Setup-%1-x64.exe").arg(version);
    if (channel == QLatin1String("linux-deb"))
        return QStringLiteral("nor-browser_%1_amd64.deb").arg(version);
    if (channel == QLatin1String("linux-appimage"))
        return QStringLiteral("NOR-Browser-%1-x86_64.AppImage").arg(version);
    return QString();
}

QString UpdaterService::expectedAssetName(const QString &channel,
                                          const QString &version)
{
    return manifestName(version, channel);
}

bool UpdaterService::isUrlAllowed(const QUrl &url)
{
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("https"))
        return true;
    // Test seams only: a local file or a loopback HTTP server. Production
    // URLs are the GitHub constants above, always https.
    if (scheme == QLatin1String("file"))
        return true;
    if (scheme == QLatin1String("http")) {
        const QString host = url.host().toLower();
        return host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1")
               || host == QLatin1String("::1");
    }
    return false;
}

QString UpdaterService::sha256File(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char buffer[64 * 1024];
    while (true) {
        const qint64 n = f.read(buffer, sizeof(buffer));
        if (n < 0)
            return QString();
        if (n == 0)
            break;
        hash.addData(buffer, int(n));
    }
    return QString::fromLatin1(hash.result().toHex());
}

QString UpdaterService::manifestEntry(const QByteArray &sha256sums,
                                     const QString &assetName)
{
    // sha256sum format: "<hex>  <name>" (two spaces; '*name' for binary
    // mode). Match the exact asset name only.
    const QList<QByteArray> lines = sha256sums.split('\n');
    for (const QByteArray &line : lines) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        const int sep = trimmed.indexOf(' ');
        if (sep < 0)
            continue;
        const QByteArray sum = trimmed.left(sep).trimmed();
        QByteArray name = trimmed.mid(sep + 1).trimmed();
        if (name.startsWith('*'))
            name.remove(0, 1);
        if (sum.size() != 64 || name != assetName.toUtf8())
            continue;
        return QString::fromLatin1(sum);
    }
    return QString();
}

// ------------------------------------------------------------------ state --

void UpdaterService::setState(UpdaterState next)
{
    if (m_state == next)
        return;
    m_state = next;
    emit stateChanged();
}

bool UpdaterService::isBusy() const
{
    return m_state == UpdaterState::Checking || m_state == UpdaterState::Downloading
           || m_state == UpdaterState::Verifying;
}

QString UpdaterService::errorText() const
{
    return m_errorText;
}

QString UpdaterService::verifiedPackagePath() const
{
    if (m_state != UpdaterState::ReadyToInstall)
        return QString();
    return m_tempAssetPath;
}

void UpdaterService::setFeedUrlForTesting(const QUrl &url)
{
    m_feedUrl = url;
}

void UpdaterService::setPublicKeyHexForTesting(const QString &hex)
{
    m_publicKeyHex = hex;
}

void UpdaterService::setChannelForTesting(const QString &channel)
{
    m_channelOverride = channel;
}

void UpdaterService::cleanupTemp()
{
    if (m_reply) {
        // Detach BEFORE abort(): abort() can emit finished()
        // synchronously, and the handler nulls m_reply on entry —
        // re-entrancy that would otherwise leave this frame holding a
        // dangling local. The handlers treat a null m_reply as "not
        // mine" and return immediately.
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        reply->abort();
        reply->deleteLater();
    }
    m_tempAssetPath.clear();
    m_tempSumsPath.clear();
    m_tempSigPath.clear();
    m_sumsBytes.clear();
    delete m_temp;
    m_temp = nullptr;
}

void UpdaterService::cancel()
{
    if (!isBusy())
        return;
    const bool wasChecking = (m_state == UpdaterState::Checking);
    // Move OUT of the busy states first: abort() may emit finished()
    // synchronously, and the handlers ignore replies that arrive while
    // the service is no longer checking/downloading.
    setState(wasChecking ? UpdaterState::Idle : UpdaterState::UpdateAvailable);
    cleanupTemp();
    if (wasChecking)
        emit checkFinished(false, tr("Update check cancelled."));
}

void UpdaterService::fail(const QString &message)
{
    m_errorText = message;
    cleanupTemp();
    setState(UpdaterState::Error);
}

// ------------------------------------------------------------------ check --

void UpdaterService::checkForUpdates()
{
    if (isBusy())
        return;
    if (!isUrlAllowed(m_feedUrl)) {
        fail(tr("Refusing an update check over an insecure URL."));
        emit checkFinished(false, m_errorText);
        return;
    }
    m_errorText.clear();
    m_info = UpdateInfo();
    setState(UpdaterState::Checking);

    QNetworkRequest request(m_feedUrl);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("NorBrowser/%1 (+https://github.com/yassine552/N-R-Browser)")
                          .arg(currentVersion()));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setTransferTimeout(std::chrono::milliseconds(kRequestTimeoutMs));
    // Qt 6 redirect policy: follow HTTPS redirects (GitHub serves assets
    // from a different host over the same scheme) but never allow a
    // scheme downgrade — the isUrlAllowed() guard re-checks the final
    // URL after the redirect as well.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply *reply = m_nam->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, &UpdaterService::handleCheckReply);
}

void UpdaterService::handleCheckReply()
{
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    if (!reply)
        return;
    reply->deleteLater();
    if (m_state != UpdaterState::Checking)
        return; // cancelled

    if (reply->error() != QNetworkReply::NoError) {
        fail(tr("Could not reach the update server: %1").arg(reply->errorString()));
        emit checkFinished(false, m_errorText);
        return;
    }
    if (!isUrlAllowed(reply->url())) { // post-redirect scheme guard
        fail(tr("The update server redirected to an insecure URL."));
        emit checkFinished(false, m_errorText);
        return;
    }
    const QByteArray body = reply->read(kMaxFeedBytes + 1);
    if (body.size() > kMaxFeedBytes) {
        fail(tr("The update feed response is too large to be valid."));
        emit checkFinished(false, m_errorText);
        return;
    }

    QJsonParseError parseError = {};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        fail(tr("The update feed response is malformed."));
        emit checkFinished(false, m_errorText);
        return;
    }
    const QJsonObject release = doc.object();

    if (release.value(QStringLiteral("draft")).toBool(false)) {
        fail(tr("The update feed returned a draft release; drafts are never installed."));
        emit checkFinished(false, m_errorText);
        return;
    }
    if (release.value(QStringLiteral("prerelease")).toBool(false)) {
        fail(tr("The latest published release is marked as a pre-release; "
                "pre-releases are never offered."));
        emit checkFinished(false, m_errorText);
        return;
    }

    const QString tagName = release.value(QStringLiteral("tag_name")).toString();
    if (tagName.isEmpty()) {
        fail(tr("The release is missing a version tag."));
        emit checkFinished(false, m_errorText);
        return;
    }

    UpdateInfo info;
    info.tagName = tagName;
    info.version = tagName;
    info.version.remove(0, tagName.startsWith(QLatin1Char('v'))
                            || tagName.startsWith(QLatin1Char('V')) ? 1 : 0);
    if (!SemVer::parse(info.version, nullptr, nullptr, nullptr, nullptr)) {
        fail(tr("The release tag %1 is not a valid version.").arg(tagName));
        emit checkFinished(false, m_errorText);
        return;
    }
    if (SemVer::isPrerelease(info.version)) {
        fail(tr("Version %1 looks like a pre-release; pre-releases are "
                "never offered.").arg(info.version));
        emit checkFinished(false, m_errorText);
        return;
    }
    if (!SemVer::isNewer(info.version, currentVersion())) {
        setState(UpdaterState::NoUpdate);
        emit checkFinished(false, QString());
        return;
    }

    info.title = release.value(QStringLiteral("name")).toString();
    info.releaseNotes = release.value(QStringLiteral("body")).toString();
    const QString page = release.value(QStringLiteral("html_url")).toString();
    info.releasePageUrl = page.isEmpty() ? QUrl(QString::fromLatin1(kReleasesPage))
                                         : QUrl(page);

    // The three mandatory assets, with the exact unified names.
    const QString channel = !m_channelOverride.isEmpty() ? m_channelOverride
                                                         : detectChannel();
    if (channel == QLatin1String("unsupported")) {
        m_info = info;
        setState(UpdaterState::UpdateAvailable); // notes display; install refuses
        emit checkFinished(true, QStringLiteral("unsupported-channel"));
        return;
    }
    info.assetName = expectedAssetName(channel, info.version);
    if (info.assetName.isEmpty()) {
        fail(tr("No package name is defined for this platform."));
        emit checkFinished(false, m_errorText);
        return;
    }

    bool haveSums = false, haveSig = false, haveAsset = false;
    const QJsonArray assets = release.value(QStringLiteral("assets")).toArray();
    for (const QJsonValue &v : assets) {
        const QJsonObject asset = v.toObject();
        const QString name = asset.value(QStringLiteral("name")).toString();
        const QUrl url(asset.value(QStringLiteral("browser_download_url")).toString());
        if (name == info.assetName) {
            info.assetUrl = url;
            info.assetSize = qint64(asset.value(QStringLiteral("size")).toDouble(0.0));
            info.assetDigest = asset.value(QStringLiteral("digest")).toString();
            haveAsset = info.assetUrl.isValid();
        } else if (name == QLatin1String(kSumsAssetName)) {
            info.sumsUrl = url;
            haveSums = url.isValid();
        } else if (name == QLatin1String(kSumsSigAssetName)) {
            info.sigUrl = url;
            haveSig = url.isValid();
        }
    }
    if (!haveAsset || !haveSums || !haveSig) {
        fail(tr("The release is missing its package, checksum or signature "
                "asset — refusing to offer it."));
        emit checkFinished(false, m_errorText);
        return;
    }

    m_info = info;
    setState(UpdaterState::UpdateAvailable);
    emit checkFinished(true, QString());
}

// --------------------------------------------------------------- download --

void UpdaterService::startDownload()
{
    if (m_state != UpdaterState::UpdateAvailable || !m_info.assetUrl.isValid())
        return;
    if (!isUrlAllowed(m_info.assetUrl)) {
        fail(tr("Refusing to download the update from an insecure URL."));
        return;
    }
    if (!m_temp)
        m_temp = new QTemporaryDir(
            QStringLiteral("%1/nor-browser-update-XXXXXX").arg(
                QDir::tempPath()));
    if (!m_temp->isValid()) {
        fail(tr("Could not create a temporary directory for the download."));
        return;
    }
    m_tempAssetPath.clear();
    m_tempSumsPath.clear();
    m_tempSigPath.clear();
    m_sumsBytes.clear();
    beginDownload(m_info.assetUrl, DownloadStage::Asset);
}

void UpdaterService::beginDownload(const QUrl &url, DownloadStage stage)
{
    m_stage = stage;
    if (stage == DownloadStage::Asset)
        setState(UpdaterState::Downloading);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("NorBrowser/%1 (+https://github.com/yassine552/N-R-Browser)")
                          .arg(currentVersion()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply *reply = m_nam->get(request);
    m_reply = reply;
    if (stage == DownloadStage::Asset) {
        connect(reply, &QNetworkReply::downloadProgress, this,
                [this](qint64 received, qint64 total) {
                    if (m_state == UpdaterState::Downloading)
                        emit downloadProgress(received, total);
                });
    }
    connect(reply, &QNetworkReply::finished, this,
            &UpdaterService::handleDownloadFinished);
}

void UpdaterService::handleDownloadFinished()
{
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    if (!reply)
        return;
    reply->deleteLater();
    if (m_state != UpdaterState::Downloading)
        return; // cancelled or errored elsewhere

    if (reply->error() != QNetworkReply::NoError) {
        fail(tr("The download failed: %1").arg(reply->errorString()));
        return;
    }
    if (!isUrlAllowed(reply->url())) {
        fail(tr("The download was redirected to an insecure URL."));
        return;
    }
    const QByteArray body = reply->read(kMaxPackageBytes + 1);
    if (body.size() > kMaxPackageBytes) {
        fail(tr("The downloaded file is too large to be a valid update."));
        return;
    }

    const QString suffix = m_stage == DownloadStage::Asset
                               ? m_info.assetName
                               : (m_stage == DownloadStage::Sums
                                      ? QString::fromLatin1(kSumsAssetName)
                                      : QString::fromLatin1(kSumsSigAssetName));
    QString targetPath = QStringLiteral("%1/%2").arg(m_temp->path(), suffix);
    {
        QSaveFile out(targetPath);
        if (!out.open(QIODevice::WriteOnly)) {
            fail(tr("Could not write the downloaded data to disk."));
            return;
        }
        if (out.write(body) != body.size() || !out.commit()) {
            fail(tr("Could not write the downloaded data to disk."));
            return;
        }
    }

    switch (m_stage) {
    case DownloadStage::Asset:
        m_tempAssetPath = targetPath;
        if (m_info.assetSize > 0 && body.size() != m_info.assetSize) {
            fail(tr("The downloaded file's size does not match the release."));
            return;
        }
        if (!isUrlAllowed(m_info.sumsUrl)) {
            fail(tr("Refusing to download the checksum list from an insecure URL."));
            return;
        }
        beginDownload(m_info.sumsUrl, DownloadStage::Sums);
        return;
    case DownloadStage::Sums:
        m_tempSumsPath = targetPath;
        m_sumsBytes = body;
        if (!isUrlAllowed(m_info.sigUrl)) {
            fail(tr("Refusing to download the signature from an insecure URL."));
            return;
        }
        beginDownload(m_info.sigUrl, DownloadStage::Sig);
        return;
    case DownloadStage::Sig:
        m_tempSigPath = targetPath;
        runVerification();
        return;
    }
}

void UpdaterService::runVerification()
{
    setState(UpdaterState::Verifying);

    // 1) Signature over the raw SHA256SUMS bytes with the embedded key.
    QFile sigFile(m_tempSigPath);
    if (!sigFile.open(QIODevice::ReadOnly)) {
        fail(tr("Could not read the release signature."));
        return;
    }
    const QByteArray sig = sigFile.read(64 + 1);
    sigFile.close();
    if (sig.size() != 64
        || !Ed25519Verifier::verify(m_publicKeyHex, m_sumsBytes, sig)) {
        fail(tr("The release signature is INVALID — the update is refused. "
                "The currently installed version stays untouched."));
        emit verificationFinished(false, m_errorText);
        return;
    }

    // 2) The signed manifest must contain the exact platform asset.
    const QString expected = manifestEntry(m_sumsBytes, m_info.assetName);
    if (expected.isEmpty()) {
        fail(tr("The signed checksum list does not contain this package."));
        emit verificationFinished(false, m_errorText);
        return;
    }

    // 3) The downloaded package must hash to the signed value.
    const QString actual = sha256File(m_tempAssetPath);
    if (actual.isEmpty() || actual != expected) {
        fail(tr("The package checksum does not match the signed checksum "
                "list — the update is refused."));
        emit verificationFinished(false, m_errorText);
        return;
    }

    // 4) When GitHub publishes its own digest, both must agree.
    if (!m_info.assetDigest.isEmpty()) {
        const QString digest = m_info.assetDigest
                                   .remove(QLatin1String("sha256:"))
                                   .toLower();
        if (digest != actual) {
            fail(tr("The package does not match the digest published by the "
                    "release server."));
            emit verificationFinished(false, m_errorText);
            return;
        }
    }

    setState(UpdaterState::ReadyToInstall);
    emit verificationFinished(true, QString());
}

// ---------------------------------------------------------------- install --

bool UpdaterService::launchInstall()
{
    if (m_state != UpdaterState::ReadyToInstall || m_tempAssetPath.isEmpty()) {
        emit installLaunched(false, tr("No verified update is ready to install."));
        return false;
    }
    const QString channel = !m_channelOverride.isEmpty() ? m_channelOverride
                                                         : detectChannel();

#if defined(Q_OS_WIN)
    if (channel != QLatin1String("windows-installer")) {
        emit installLaunched(false, tr("Unexpected install channel on Windows."));
        return false;
    }
    // The Inno Setup installer takes it from here: it closes the running
    // browser, asks for elevation itself and upgrades in place without
    // touching %LOCALAPPDATA%\NOR\nor-browser (user data).
    if (!QProcess::startDetached(m_tempAssetPath, QStringList())) {
        emit installLaunched(false, tr("Could not start the installer."));
        return false;
    }
    emit installLaunched(true, QString());
    return true;
#else
    if (channel == QLatin1String("linux-appimage")) {
        // Atomic replace of the user-owned AppImage, with a rollback copy.
        const QString target = qEnvironmentVariable("APPIMAGE");
        if (target.isEmpty() || !QFileInfo(target).isFile()) {
            emit installLaunched(false, tr("The running AppImage path could not be determined."));
            return false;
        }
        const QString sameDirNew = target + QStringLiteral(".new-update");
        QFile::remove(sameDirNew);
        QFile copied(m_tempAssetPath);
        if (!copied.copy(sameDirNew)) {
            emit installLaunched(false, tr("Could not stage the new AppImage next to the current one."));
            return false;
        }
        QFile::Permissions perms = QFile::permissions(m_tempAssetPath)
                                   | QFile::ReadUser | QFile::WriteUser
                                   | QFile::ExeUser | QFile::ReadGroup | QFile::ExeGroup
                                   | QFile::ReadOther | QFile::ExeOther;
        if (!QFile::setPermissions(sameDirNew, perms)) {
            QFile::remove(sameDirNew);
            emit installLaunched(false, tr("Could not make the new AppImage executable."));
            return false;
        }
        const QString backup = target + QStringLiteral(".old");
        QFile::remove(backup);
        QFile current(target);
        if (current.exists() && !current.rename(backup)) {
            QFile::remove(sameDirNew);
            emit installLaunched(false, tr("Could not back up the current AppImage — nothing was changed."));
            return false;
        }
        QFile staged(sameDirNew);
        if (!staged.rename(target)) {
            // Roll back to the previous file.
            if (!backup.isEmpty() && QFile::exists(backup))
                QFile::rename(backup, target);
            emit installLaunched(false, tr("Could not swap in the new AppImage. The previous version was restored."));
            return false;
        }
        emit installLaunched(true, tr("The AppImage was updated. Restart the browser to finish."));
        return true;
    }
    if (channel == QLatin1String("linux-deb")) {
        // Hand the verified package to the system's graphical package
        // installer (gdebi / Software). Never run apt, pkexec or sudo
        // from inside the browser — elevation must stay visible and
        // user-initiated in the OS's own UI.
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(m_tempAssetPath))) {
            emit installLaunched(false, tr("Could not hand the package to the system package installer."));
            return false;
        }
        emit installLaunched(true, tr("The system package installer was opened. Finish the update there."));
        return true;
    }
    emit installLaunched(false, QStringLiteral("unsupported-channel"));
    return false;
#endif
}
