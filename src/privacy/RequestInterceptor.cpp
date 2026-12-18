// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <privacy/RequestInterceptor.h>

#include <adblock/AdBlockClient.h>
#include <core/AppConfig.h>
#include <adblock/FilterRule.h>
#include <safebrowsing/SafeBrowsingEngine.h>

using namespace std::chrono_literals;

RequestInterceptor::RequestInterceptor(AppConfig &config, AdBlockClient &client,
                                       SafeBrowsing::SafeBrowsingEngine *safeBrowsing,
                                       QObject *parent)
    : QWebEngineUrlRequestInterceptor(parent)
    , m_config(config)
    , m_client(client)
    , m_safeBrowsing(safeBrowsing)
{
    refreshPolicy();
}

void RequestInterceptor::refreshPolicy()
{
    // GUI thread only (see class comment for the threading contract).
    Policy p;
    p.dnt = m_config.sendDoNotTrack();
    p.gpc = m_config.sendGlobalPrivacyControl();
    p.dataSaverEnabled = m_config.dataSaverEnabled();
    p.dsBlockImages = m_config.dataSaverBlockImages();
    p.dsBlockThirdPartyImages = m_config.dataSaverBlockThirdPartyImages();
    p.dsExceptions = m_config.dataSaverExceptions();
    {
        QMutexLocker locker(&m_policyMutex);
        // The UA snapshot is managed separately (setUserAgentSnapshot).
        p.userAgent = m_policy.userAgent;
        m_policy = p;
    }
}

void RequestInterceptor::setUserAgentSnapshot(const QString &userAgent)
{
    QMutexLocker locker(&m_policyMutex);
    m_policy.userAgent = userAgent;
}

QString RequestInterceptor::chromiumMajorFromUserAgent(const QString &userAgent)
{
    // "... Chrome/122.0.6261.171 Safari/537.36" -> "122".
    // Case-sensitive "Chrome/" on purpose: every Chromium-based UA token
    // (Chrome, Edge) uses exactly this casing.
    const int idx = userAgent.indexOf(QStringLiteral("Chrome/"));
    if (idx < 0)
        return QString();
    int end = idx + 7;
    while (end < userAgent.size() && userAgent.at(end).isDigit())
        ++end;
    return userAgent.mid(idx + 7, end - idx - 7);
}

bool RequestInterceptor::clientHintsMatchUserAgent(const QByteArray &secChUa,
                                                    const QString &userAgent)
{
    const QString uaMajor = chromiumMajorFromUserAgent(userAgent);
    if (uaMajor.isEmpty())
        return true; // nothing to compare against (non-Chromium UA)
    // Find the "Chromium" brand entry: '"Chromium";v="<major>...'.
    const int idx = secChUa.indexOf("\"Chromium\"");
    if (idx < 0)
        return true; // engine sent no brand list we understand
    const int vIdx = secChUa.indexOf("v=\"", idx);
    if (vIdx < 0)
        return false;
    int end = vIdx + 3;
    while (end < secChUa.size() && secChUa.at(end) != '"')
        ++end;
    // The version VALUE is between the quotes; its major is the part
    // before the first dot INSIDE the value (a later brand's "122.0.0.0"
    // must never be mistaken for a dot of this value).
    const QByteArray value = secChUa.mid(vIdx + 3, end - (vIdx + 3));
    const int dot = value.indexOf('.');
    const QByteArray major = dot < 0 ? value : value.left(dot);
    return major == uaMajor.toUtf8();
}

QByteArray RequestInterceptor::alignClientHintsToUserAgent(const QByteArray &secChUa,
                                                            const QString &userAgent)
{
    const QString uaMajor = chromiumMajorFromUserAgent(userAgent);
    if (uaMajor.isEmpty() || clientHintsMatchUserAgent(secChUa, userAgent))
        return secChUa; // nothing to fix
    // Realign "Chromium" and "Google Chrome" brand versions to the UA;
    // GREASE brands ("Not A;Brand" etc.) are left exactly as sent. The
    // version SHAPE is preserved ("121" -> "122", "121.0.0.0" ->
    // "122.0.0.0"): the low-entropy hint normally carries major-only.
    QByteArray out = secChUa;
    const QList<QByteArray> realign{ QByteArrayLiteral("\"Chromium\""),
                                     QByteArrayLiteral("\"Google Chrome\"") };
    for (const QByteArray &brand : realign) {
        int pos = 0;
        while ((pos = out.indexOf(brand, pos)) >= 0) {
            const int vIdx = out.indexOf("v=\"", pos);
            if (vIdx < 0)
                break;
            int end = vIdx + 3;
            while (end < out.size() && out.at(end) != '"')
                ++end;
            const QByteArray old = out.mid(vIdx + 3, end - (vIdx + 3));
            const int dot = old.indexOf('.');
            const QByteArray replacement =
                uaMajor.toUtf8() + (dot < 0 ? QByteArray() : old.mid(dot));
            if (end > vIdx + 3)
                out.replace(vIdx + 3, end - (vIdx + 3), replacement);
            pos = vIdx + 3 + replacement.size() + 1;
        }
    }
    return out;
}

quint32 RequestInterceptor::mapResourceType(QWebEngineUrlRequestInfo::ResourceType type)
{
    using RT = QWebEngineUrlRequestInfo::ResourceType;
    switch (type) {
    case RT::ResourceTypeMainFrame:
    case RT::ResourceTypeNavigationPreloadMainFrame:
        return FilterRule::TypeDocument;
    case RT::ResourceTypeSubFrame:
    case RT::ResourceTypeNavigationPreloadSubFrame:
        return FilterRule::TypeSubdocument;
    case RT::ResourceTypeStylesheet:
        return FilterRule::TypeStylesheet;
    case RT::ResourceTypeScript:
        return FilterRule::TypeScript;
    case RT::ResourceTypeImage:
    case RT::ResourceTypeFavicon:
        return FilterRule::TypeImage;
    case RT::ResourceTypeFontResource:
        return FilterRule::TypeFont;
    case RT::ResourceTypeMedia:
        return FilterRule::TypeMedia;
    case RT::ResourceTypeXhr:
        return FilterRule::TypeXmlHttpRequest;
    case RT::ResourceTypePing:
    case RT::ResourceTypeCspReport:
        return FilterRule::TypePing;
    case RT::ResourceTypeWebSocket:
        return FilterRule::TypeWebSocket;
    case RT::ResourceTypeObject:
    case RT::ResourceTypePluginResource:
        return FilterRule::TypeObject;
    default:
        return FilterRule::TypeOther;
    }
}

bool RequestInterceptor::dataSaverBlocksImage(const QUrl &requestUrl,
                                             const QUrl &firstPartyUrl,
                                             bool dataSaverEnabled, bool siteExcepted,
                                             bool blockAllImages,
                                             bool blockThirdPartyImages)
{
    if (!dataSaverEnabled || siteExcepted)
        return false;
    if (blockAllImages)
        return true;
    if (!blockThirdPartyImages)
        return false;
    return FilterRule::isThirdParty(requestUrl.host().toLower(),
                                    firstPartyUrl.host().toLower());
}

void RequestInterceptor::interceptRequest(QWebEngineUrlRequestInfo &info)
{
    const QUrl requestUrl = info.requestUrl();
    const QUrl firstParty = info.firstPartyUrl();
    const quint32 type = mapResourceType(info.resourceType());

    // Snapshot the privacy policy once per request (thread-safe copy).
    Policy policy;
    {
        QMutexLocker locker(&m_policyMutex);
        policy = m_policy;
    }

    // --- Privacy signals (DNT / Global Privacy Control) ---------------------
    // Sent on every http/https request (subresources included) when enabled.
    // These are honest opt-out signals, not anonymity tools: they identify a
    // privacy-conscious configuration, exactly like Firefox's DNT does.
    const QString scheme = requestUrl.scheme();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        if (policy.dnt)
            info.setHttpHeader(QByteArrayLiteral("DNT"), QByteArrayLiteral("1"));
        if (policy.gpc)
            info.setHttpHeader(QByteArrayLiteral("Sec-GPC"), QByteArrayLiteral("1"));
    }

    // --- UA / UA-CH consistency (Phase 2 validation, safety net) ----------
    // The unified User-Agent and the engine's Sec-CH-UA brand list should
    // always agree; when they do not, the hints are realigned to the UA
    // (GREASE brands preserved). Normally a no-op.
    if (scheme == QLatin1String("https") && !policy.userAgent.isEmpty()) {
        const auto headers = info.httpHeaders();
        for (auto it = headers.constBegin(); it != headers.constEnd(); ++it) {
            if (it.key().compare(QByteArrayLiteral("Sec-CH-UA"),
                                 Qt::CaseInsensitive) == 0) {
                const QByteArray aligned =
                    alignClientHintsToUserAgent(it.value(), policy.userAgent);
                if (aligned != it.value())
                    info.setHttpHeader(QByteArrayLiteral("Sec-CH-UA"), aligned);
                break;
            }
        }
    }

    // --- Security policy ---------------------------------------------------
    // Block file:// main-frame navigations initiated by web content.
    if ((type & FilterRule::TypeDocument)
        && requestUrl.scheme() == QLatin1String("file")) {
        const QString fpScheme = firstParty.scheme();
        if (fpScheme == QLatin1String("http") || fpScheme == QLatin1String("https")
            || fpScheme == QLatin1String("nor")) {
            info.block(true);
            return;
        }
    }

    // --- Safe Browsing (website-category blocking) -------------------------
    // Defense in depth next to the navigation gate in WebPage (which shows
    // the branded blocked page): every request to a blocked host is
    // stopped here as well, so subframes, speculative prefetches, XHR,
    // WebSockets and any other subresource never reach the host — a
    // blocked site receives zero network traffic from NØR, even when the
    // friendly page is NOT shown (e.g. an <iframe> on an allowed page:
    // the frame simply stays empty).
    //
    // Main-frame navigations are NOT hard-blocked here: WebPage's
    // navigation gate already refuses them with the branded page, and a
    // blocked request would render a blank engine error page instead.
    // For the rare paths that skip acceptNavigationRequest the request is
    // REDIRECTED to the internal blocked page, keeping the UX identical.
    // (The two paths are mutually exclusive per navigation: if the gate
    // refuses first, no network request is ever issued.)
    if (m_safeBrowsing) {
        const SafeBrowsing::Decision sbDecision = m_safeBrowsing->evaluate(requestUrl);
        if (sbDecision.blocked) {
            using RT = QWebEngineUrlRequestInfo::ResourceType;
            const bool isMainFrameRequest = info.resourceType() == RT::ResourceTypeMainFrame
                || info.resourceType() == RT::ResourceTypeNavigationPreloadMainFrame;
            if (isMainFrameRequest) {
                // Friendly page (covers preloads/service-worker paths that
                // bypass acceptNavigationRequest; counted once here).
                const QString host = requestUrl.host().toLower();
                m_safeBrowsing->noteBlocked(sbDecision.category);
                info.redirect(SafeBrowsing::SafeBrowsingEngine::blockedPageUrl(
                    host, sbDecision.category));
            } else {
                // Everything else (subframes, prefetches, subresources):
                // hard block, no network I/O, the frame stays empty.
                m_safeBrowsing->noteBlocked(sbDecision.category);
                info.block(true);
            }
            return;
        }
    }

    // --- Privacy filtering ---------------------------------------------------
    const FilterDecision decision = m_client.decide(requestUrl, firstParty, type);
    if (decision.block) {
        info.block(true);
        // Attribute the block to the site being visited (first-party host),
        // so per-site statistics stay meaningful; the session total is
        // maintained inside the client (thread-safe).
        const QString siteHost = firstParty.host().toLower();
        if (!siteHost.isEmpty())
            m_client.noteBlockedForSite(siteHost);
        else
            m_client.noteBlocked();
        emit blockedRequest(requestUrl.host());
        return;
    }

    // --- Data Saver -----------------------------------------------------------
    // Image blocking is per request (NOT the profile-wide AutoLoadImages
    // attribute): per-site exceptions actually exempt a site now.
    if (policy.dataSaverEnabled) {
        const QString siteHost = firstParty.host().toLower();
        bool excepted = false;
        for (const QString &allowed : policy.dsExceptions) {
            if (siteHost == allowed || siteHost.endsWith(QLatin1Char('.') + allowed)) {
                excepted = true;
                break;
            }
        }
        if (!excepted) {
            // Speculative prefetches and pings are pure background traffic.
            using RT = QWebEngineUrlRequestInfo::ResourceType;
            if (info.resourceType() == RT::ResourceTypePrefetch
                || info.resourceType() == RT::ResourceTypePing) {
                info.block(true);
                return;
            }
            // Optional image blocking with working per-site exceptions.
            if ((type & FilterRule::TypeImage)
                && dataSaverBlocksImage(requestUrl, firstParty, true, false,
                                        policy.dsBlockImages,
                                        policy.dsBlockThirdPartyImages)) {
                info.block(true);
                return;
            }
        }
    }
}
