// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class QTemporaryDir;

// Update metadata extracted from a GitHub release (already validated).
struct UpdateInfo
{
    QString version;      // "1.4.0"
    QString tagName;      // "v1.4.0"
    QString title;        // release name (may be empty)
    QString releaseNotes; // release body, as published
    QString assetName;    // exact platform asset name
    QUrl assetUrl;
    QUrl sumsUrl;         // SHA256SUMS asset
    QUrl sigUrl;          // SHA256SUMS.sig asset
    QString assetDigest;  // GitHub-provided sha256 ("sha256:..."), may be empty
    qint64 assetSize = 0; // bytes
    QUrl releasePageUrl;  // human-facing page (unsupported-channel fallback)
};

// Lifecycle states of the updater (observed by the dialog and tests).
enum class UpdaterState {
    Idle,            // nothing happened yet
    Checking,        // feed request in flight
    NoUpdate,        // checked: current version is up to date
    UpdateAvailable, // newer stable version found (dialog offers download)
    Downloading,     // package downloading
    Verifying,       // signature + hash verification in progress
    ReadyToInstall, // verified package waiting for explicit user consent
    Error            // any failure; current install untouched
};

// Stable-channel updater against GitHub Releases.
//
// Design contract (INSTALLER_UPDATE_REPORT.md §3):
//  * Only the "latest stable" release is ever considered: the API
//    endpoint excludes drafts and pre-releases, and the client re-checks
//    both flags plus refuses pre-release-looking versions.
//  * A release is only offered when ALL of the platform package,
//    SHA256SUMS and SHA256SUMS.sig assets are present, with the exact
//    unified asset naming.
//  * Installation happens only after (a) the maintainer's Ed25519
//    signature verifies over SHA256SUMS with the key compiled into the
//    browser and (b) the package hash matches the signed manifest (and,
//    when present, GitHub's own digest). Fail closed: any error keeps
//    the currently installed version untouched.
//  * No silent elevation: Linux DEB updates are handed to the system
//    package manager (the user authenticates there); AppImage updates
//    replace the user-owned file in place with a .old backup.
//
// The check is strictly user-initiated from Help > Check for Updates;
// nothing phones home on its own (privacy-by-design).
class UpdaterService : public QObject
{
    Q_OBJECT
public:
    explicit UpdaterService(QObject *parent = nullptr);
    ~UpdaterService() override;

    // "windows-installer" | "linux-deb" | "linux-appimage" | "unsupported"
    static QString detectChannel(const QString &appFilePath,
                                 const QString &appimageEnvValue,
                                 bool dpkgPresent);
    static QString detectChannel(); // from the live environment

    static QString currentVersion();
    static QString expectedAssetName(const QString &channel,
                                     const QString &version);
    // Parse one "<sha256-hex>  <name>" line out of a SHA256SUMS manifest
    // (accepts the '*name' binary-mode form). Public for direct unit
    // tests; returns an empty string when the name is absent.
    static QString manifestEntry(const QByteArray &sha256sums,
                                 const QString &assetName);

    // Test seams: the production instance never changes these.
    void setFeedUrlForTesting(const QUrl &url);
    void setPublicKeyHexForTesting(const QString &hex);
    void setChannelForTesting(const QString &channel);

    UpdaterState state() const { return m_state; }
    bool isBusy() const;
    const UpdateInfo &pendingUpdate() const { return m_info; }
    QString errorText() const;
    // Verified package file ready for the platform installer (valid in
    // the ReadyToInstall state only).
    QString verifiedPackagePath() const;

    void checkForUpdates();
    void startDownload();      // from UpdateAvailable
    void cancel();            // abort any in-flight network work + cleanup
    bool launchInstall();      // platform-specific install step (explicit user consent)
    void cleanupTemp();        // drop downloaded/temp files (keeps current install)

signals:
    void stateChanged();
    void checkFinished(bool updateAvailable, const QString &detail);
    void downloadProgress(qint64 received, qint64 total);
    void verificationFinished(bool ok, const QString &detail);
    void installLaunched(bool ok, const QString &detail);

private:
    enum class DownloadStage { Asset, Sums, Sig };
    void setState(UpdaterState next);
    void fail(const QString &message);   // Error + cleanup; install untouched
    void beginDownload(const QUrl &url, DownloadStage stage);
    void handleCheckReply();
    void handleDownloadFinished();
    void runVerification();
    static bool isUrlAllowed(const QUrl &url);
    static QString sha256File(const QString &path);
    static QString manifestName(const QString &version, const QString &channel);

    QNetworkAccessManager *m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    QTemporaryDir *m_temp = nullptr;
    QString m_tempAssetPath;
    QString m_tempSumsPath;
    QString m_tempSigPath;
    QByteArray m_sumsBytes;
    DownloadStage m_stage = DownloadStage::Asset;

    QUrl m_feedUrl;
    QString m_publicKeyHex;
    QString m_channelOverride;
    UpdateInfo m_info;
    UpdaterState m_state = UpdaterState::Idle;
    QString m_errorText;
};

Q_DECLARE_METATYPE(UpdaterState)
