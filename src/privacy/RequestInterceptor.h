// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QObject>
#include <QMutex>
#include <QStringList>
#include <QUrl>

#include <QWebEngineUrlRequestInterceptor>

class AdBlockClient;
class AppConfig;
namespace SafeBrowsing { class SafeBrowsingEngine; }

// Installs privacy/Data-Saver/Safe-Browsing request policy on a WebEngine
// profile.
// One instance per profile; the profile does not own the interceptor, so
// ProfileManager parents it to itself and deletes it strictly after the
// profile has been destroyed.
// Note: QWebEngineUrlRequestInterceptor already derives from QObject; no
// extra QObject base is added (avoids an ambiguous-base diamond).
//
// Threading: interceptRequest() runs on Qt WebEngine's IO thread while the
// GUI thread updates preferences. Reading AppConfig (QSettings) from the IO
// thread is a data race, so the policy is snapshotted on the GUI thread by
// refreshPolicy() and published behind a mutex; interceptRequest() copies
// the snapshot under the lock and then decides without touching settings.
class RequestInterceptor : public QWebEngineUrlRequestInterceptor
{
    Q_OBJECT
public:
    // `safeBrowsing` may be null (unit tests): every Safe Browsing check
    // is then skipped, and the interceptor behaves exactly as before.
    RequestInterceptor(AppConfig &config, AdBlockClient &client,
                       SafeBrowsing::SafeBrowsingEngine *safeBrowsing = nullptr,
                       QObject *parent = nullptr);

    void interceptRequest(QWebEngineUrlRequestInfo &info) override;

    // GUI thread only: re-reads the privacy/Data-Saver preferences into a
    // thread-safe snapshot. Called at construction and whenever settings
    // change.
    void refreshPolicy();

    // GUI thread only: snapshot of the profile's effective User-Agent
    // (ProfileManager keeps it in sync after applying the unified-UA
    // setting). Used for the User-Agent / UA-CH consistency check below.
    void setUserAgentSnapshot(const QString &userAgent);

    // ---- User-Agent client-hints consistency (pure, unit-testable) ----
    // Chromium sends the low-entropy hints Sec-CH-UA / Sec-CH-UA-Mobile /
    // Sec-CH-UA-Platform on secure requests. With the unified (simplified)
    // User-Agent they are consistent BY CONSTRUCTION (both derive from the
    // same engine build) — but the guarantee is not documented anywhere,
    // and a UA that says Chrome/122 while Sec-CH-UA says Chromium/121
    // would be a trivially detectable inconsistency. These helpers verify
    // the pair and realign the brand list when needed (GREASE brands are
    // preserved untouched). In the default configuration the check is a
    // no-op — it only ever fires on an engine/UA mismatch.
    static QString chromiumMajorFromUserAgent(const QString &userAgent);
    static bool clientHintsMatchUserAgent(const QByteArray &secChUa,
                                           const QString &userAgent);
    static QByteArray alignClientHintsToUserAgent(const QByteArray &secChUa,
                                                  const QString &userAgent);

    // Maps WebEngine resource types onto FilterRule content-type flags.
    static quint32 mapResourceType(QWebEngineUrlRequestInfo::ResourceType type);

    // Pure Data-Saver policy, unit-testable without WebEngine:
    // should an image request be blocked given the per-site exceptions?
    //   - blockAllImages: block every image on non-excepted sites;
    //   - otherwise blockThirdPartyImages: block cross-site images only;
    //   - excepted sites never have images blocked by Data Saver.
    static bool dataSaverBlocksImage(const QUrl &requestUrl, const QUrl &firstPartyUrl,
                                      bool dataSaverEnabled, bool siteExcepted,
                                      bool blockAllImages, bool blockThirdPartyImages);

signals:
    void blockedRequest(const QString &host);

private:
    AppConfig &m_config;
    AdBlockClient &m_client;
    SafeBrowsing::SafeBrowsingEngine *m_safeBrowsing = nullptr; // optional

    struct Policy
    {
        bool dnt = false;
        bool gpc = false;
        bool dataSaverEnabled = false;
        bool dsBlockImages = false;
        bool dsBlockThirdPartyImages = false;
        QStringList dsExceptions;
        QString userAgent; // effective profile UA (consistency check)
    };
    mutable QMutex m_policyMutex;
    Policy m_policy;
};
