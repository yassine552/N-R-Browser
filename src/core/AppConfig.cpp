// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <core/AppConfig.h>

#include <QSettings>

#include <limits>
#include <QStandardPaths>
#include <QUrl>

namespace {
// QSettings treats '/' as a group separator, and origins look like
// "https://host". Encode them so each origin is exactly one group level.
QString encodeOrigin(const QString &origin)
{
    return QString::fromUtf8(QUrl::toPercentEncoding(origin, QByteArrayLiteral("._-")));
}
QString decodeOrigin(const QString &encoded)
{
    return QUrl::fromPercentEncoding(encoded.toUtf8());
}
} // namespace

using namespace std::chrono_literals;

namespace {
constexpr const char *kKeyLanguage = "ui/language";
constexpr const char *kKeyHomePage = "startup/homepage";
constexpr const char *kKeyDownloadDir = "downloads/directory";
constexpr const char *kKeyDownloadAsk = "downloads/ask";
constexpr const char *kKeyAdBlockEnabled = "blocking/enabled";
constexpr const char *kKeyCustomLists = "blocking/customLists";
constexpr const char *kKeyAllowlist = "blocking/allowlist";
constexpr const char *kKeyListUrls = "blocking/listUrls";
constexpr const char *kKeyListAutoUpdate = "blocking/listAutoUpdate";
constexpr const char *kKeyListState = "blocking/listState";

// ---- Safe Browsing (website-category blocking) ----
constexpr const char *kKeySbEnabled = "safebrowsing/enabled";
constexpr const char *kKeySbBlockAdult = "safebrowsing/blockAdultContent";
constexpr const char *kKeySbBlockGambling = "safebrowsing/blockGambling";
constexpr const char *kKeySbBlockSportsBetting = "safebrowsing/blockSportsBetting";
constexpr const char *kKeySbListSources = "safebrowsing/listSources";
constexpr const char *kKeySbAutoUpdate = "safebrowsing/autoUpdate";
constexpr const char *kKeySbUpdateInterval = "safebrowsing/updateIntervalHours";
constexpr const char *kKeySbUpdateState = "safebrowsing/updateState";
constexpr const char *kKeySbCustomBlocked = "safebrowsing/customBlocked";
constexpr const char *kKeySbWhitelist = "safebrowsing/whitelist";
constexpr const char *kKeySbStats = "safebrowsing/stats";

constexpr const char *kKeySuggestions = "ui/addressBarSuggestions";
constexpr const char *kKeyDataSaver = "datasaver/enabled";
constexpr const char *kKeyDsBlockImages = "datasaver/blockImages";
constexpr const char *kKeyDsThirdPartyImages = "datasaver/blockThirdPartyImages";
constexpr const char *kKeyDsExceptions = "datasaver/exceptions";
constexpr const char *kKeyBlock3pCookies = "privacy/blockThirdPartyCookies";
constexpr const char *kKeySessionCookies = "privacy/sessionOnlyCookies";
constexpr const char *kKeyDnt = "privacy/sendDoNotTrack";
constexpr const char *kKeyGpc = "privacy/sendGlobalPrivacyControl";
constexpr const char *kKeySimplifiedUa = "privacy/simplifiedUserAgent";
constexpr const char *kKeyWebrtcPublicIp = "privacy/webrtcPublicIpOnly";
constexpr const char *kKeyCanvasFp = "privacy/canvasReadbackProtection";
constexpr const char *kKeyWebglFp = "privacy/webglFingerprintProtection";
constexpr const char *kKeyAudioFp = "privacy/audioFingerprintProtection";
constexpr const char *kKeyNavClampFp = "privacy/navigatorClampProtection";
constexpr const char *kKeyDenyLocalFonts = "privacy/denyLocalFontEnumeration";
constexpr const char *kKeyFontWhitelist = "privacy/fontWhitelistEnabled";
constexpr const char *kKeyDisableWebgl2 = "privacy/disableWebgl2";
constexpr const char *kKeyLetterboxing = "experimental/letterboxing";
constexpr const char *kKeySoftwareRendering = "experimental/softwareRendering";
constexpr const char *kKeyUtcTimezone = "experimental/utcTimezone";
constexpr const char *kKeyFingerprintExceptions = "privacy/fingerprintExceptions";
constexpr const char *kKeyEnginesJson = "search/engines";
constexpr const char *kKeyDefaultEngine = "search/default";
constexpr const char *kKeyBookmarksBar = "ui/bookmarksBar";
constexpr const char *kKeyWindowGeometry = "window/geometry";
constexpr const char *kKeyAccentColor = "ui/accentColor";
constexpr const char *kKeyFontScale = "ui/fontScale";
constexpr const char *kKeyStartBehavior = "startup/behavior";
// ---- New Tab customization (Brave-inspired backgrounds + glass) ----
constexpr const char *kKeyNtBgEnabled = "newtab/bgEnabled";
constexpr const char *kKeyNtBgId = "newtab/bgId";
constexpr const char *kKeyNtBlur = "newtab/blur";
constexpr const char *kKeyNtSearchOpacity = "newtab/searchOpacity";
constexpr const char *kKeyNtShowTopSites = "newtab/showTopSites";
constexpr const char *kKeyNtTopSitesCount = "newtab/topSitesCount";
constexpr const char *kKeyNtTopSitesFromHistory = "newtab/topSitesFromHistory";
constexpr const char *kKeyNtTopSitesColumns = "newtab/topSitesColumns";
constexpr const char *kKeyNtTopSitesCardSize = "newtab/topSitesCardSize";
constexpr const char *kKeyNtTopSitesShowNames = "newtab/topSitesShowNames";
constexpr const char *kKeyNtTopSitesShowIcons = "newtab/topSitesShowIcons";
constexpr const char *kKeyNtTopSitesHoverEffects = "newtab/topSitesHoverEffects";
constexpr const char *kKeyNtTopSitesManualOrder = "newtab/topSitesManualOrder";
constexpr const char *kKeyNtBgFit = "newtab/bgFit";
constexpr const char *kKeyNtBgPosition = "newtab/bgPosition";
constexpr const char *kKeyNtBgRandomEach = "newtab/bgRandomEach";
// ---- Translation (LibreTranslate-compatible, user-configured service) ----
constexpr const char *kKeyTrEndpoint = "translation/endpoint";
constexpr const char *kKeyTrApiKey = "translation/apiKey";
constexpr const char *kKeyTrTarget = "translation/targetLanguage";
constexpr const char *kKeyTrOfferPages = "translation/offerPages";
constexpr const char *kKeyTrKeepHistory = "translation/keepHistory";
constexpr const char *kKeyTrHistory = "translation/history";
// ---- Toolbar customization ----
constexpr const char *kKeyTbDensity = "ui/toolbarDensity";
constexpr const char *kKeyTbIconSize = "ui/toolbarIconSize";
constexpr const char *kKeyTbLayout = "ui/toolbarLayout";
constexpr const char *kKeyTbButtons = "ui/toolbarButtons";
constexpr const char *kKeyTbAddressStyle = "ui/addressBarStyle";
} // namespace

AppConfig::AppConfig(QObject *parent)
    : QObject(parent)
{
    m_settings = new QSettings(this);
    initDefaults();
}

AppConfig::AppConfig(const QString &iniPath, QObject *parent)
    : QObject(parent)
{
    m_settings = new QSettings(iniPath, QSettings::IniFormat, this);
    initDefaults();
}

AppConfig::~AppConfig() = default;

void AppConfig::initDefaults()
{
    if (!m_settings->contains(kKeyLanguage))
        m_settings->setValue(kKeyLanguage, QStringLiteral("en"));
    if (!m_settings->contains(kKeyHomePage))
        m_settings->setValue(kKeyHomePage, QStringLiteral("nor://newtab"));
    if (!m_settings->contains(kKeyDownloadAsk))
        m_settings->setValue(kKeyDownloadAsk, true);
    if (!m_settings->contains(kKeyAdBlockEnabled))
        m_settings->setValue(kKeyAdBlockEnabled, true);
    if (!m_settings->contains(kKeyDataSaver))
        m_settings->setValue(kKeyDataSaver, false);
    if (!m_settings->contains(kKeyDsThirdPartyImages))
        m_settings->setValue(kKeyDsThirdPartyImages, true);
    if (!m_settings->contains(kKeyDsBlockImages))
        m_settings->setValue(kKeyDsBlockImages, true);
    if (!m_settings->contains(kKeyBookmarksBar))
        m_settings->setValue(kKeyBookmarksBar, true);
    if (!m_settings->contains(kKeyListUrls))
        m_settings->setValue(kKeyListUrls, QStringList{
            QStringLiteral("https://easylist.to/easylist/easylist.txt"),
            QStringLiteral("https://easylist.to/easylist/easyprivacy.txt")});
    if (!m_settings->contains(kKeyListAutoUpdate))
        m_settings->setValue(kKeyListAutoUpdate, true);
    // Safe Browsing ships on with all three categories active. The sources
    // are public, HTTPS-served category lists (see docs/SAFE_BROWSING.md);
    // they are downloaded, never uploaded to, and the engine works offline
    // from the last cached database (plus the embedded seed lists).
    if (!m_settings->contains(kKeySbEnabled))
        m_settings->setValue(kKeySbEnabled, true);
    if (!m_settings->contains(kKeySbBlockAdult))
        m_settings->setValue(kKeySbBlockAdult, true);
    if (!m_settings->contains(kKeySbBlockGambling))
        m_settings->setValue(kKeySbBlockGambling, true);
    if (!m_settings->contains(kKeySbBlockSportsBetting))
        m_settings->setValue(kKeySbBlockSportsBetting, true);
    if (!m_settings->contains(kKeySbListSources))
        m_settings->setValue(kKeySbListSources, QStringLiteral(
            "{"
            "\"adult_content\":[\"https://raw.githubusercontent.com/StevenBlack/hosts/master/alternates/porn-only/hosts\"],"
            "\"gambling\":[\"https://raw.githubusercontent.com/olbat/ut1-blacklists/master/blacklists/gambling/domains\"],"
            "\"sports_betting\":[\"https://raw.githubusercontent.com/Sinfonietta/hostfiles/master/gambling-hosts\"]"
            "}"));
    if (!m_settings->contains(kKeySbAutoUpdate))
        m_settings->setValue(kKeySbAutoUpdate, true);
    if (!m_settings->contains(kKeySbUpdateInterval))
        m_settings->setValue(kKeySbUpdateInterval, 24);
    if (!m_settings->contains(kKeySbCustomBlocked))
        m_settings->setValue(kKeySbCustomBlocked, QStringList());
    if (!m_settings->contains(kKeySbWhitelist))
        m_settings->setValue(kKeySbWhitelist, QStringList());
    if (!m_settings->contains(kKeySuggestions))
        m_settings->setValue(kKeySuggestions, true);
    // Privacy hardening defaults: third-party cookie blocking, DNT + GPC
    // signals, unified Chromium User-Agent and WebRTC IP minimization are
    // all ON by default; each is individually switchable in Settings.
    if (!m_settings->contains(kKeyBlock3pCookies))
        m_settings->setValue(kKeyBlock3pCookies, true);
    if (!m_settings->contains(kKeySessionCookies))
        m_settings->setValue(kKeySessionCookies, false);
    if (!m_settings->contains(kKeyDnt))
        m_settings->setValue(kKeyDnt, true);
    if (!m_settings->contains(kKeyGpc))
        m_settings->setValue(kKeyGpc, true);
    if (!m_settings->contains(kKeySimplifiedUa))
        m_settings->setValue(kKeySimplifiedUa, true);
    if (!m_settings->contains(kKeyWebrtcPublicIp))
        m_settings->setValue(kKeyWebrtcPublicIp, true);
    // Canvas/WebGL fingerprint protection (farbling) joins the hardened
    // defaults: on unless the user opts out, like every other shield.
    if (!m_settings->contains(kKeyCanvasFp))
        m_settings->setValue(kKeyCanvasFp, true);
    if (!m_settings->contains(kKeyWebglFp))
        m_settings->setValue(kKeyWebglFp, true);
    // Phases 1-2 of the research roadmap ship on by default (both are
    // techniques Brave ships at its DEFAULT level — proven compatibility):
    // WebAudio farbling and navigator hardware-hint clamping.
    if (!m_settings->contains(kKeyAudioFp))
        m_settings->setValue(kKeyAudioFp, true);
    if (!m_settings->contains(kKeyNavClampFp))
        m_settings->setValue(kKeyNavClampFp, true);
    // Local Font Access is denied by default (near-zero compatibility
    // cost: the API is rarely granted); per-site Allow stays possible.
    if (!m_settings->contains(kKeyDenyLocalFonts))
        m_settings->setValue(kKeyDenyLocalFonts, true);
    // Higher-risk / experimental options all default OFF (research report
    // Ch. 10): font whitelist (Linux), WebGL 2 removal, letterboxing,
    // software rendering, UTC timezone.
    if (!m_settings->contains(kKeyFontWhitelist))
        m_settings->setValue(kKeyFontWhitelist, false);
    if (!m_settings->contains(kKeyDisableWebgl2))
        m_settings->setValue(kKeyDisableWebgl2, false);
    if (!m_settings->contains(kKeyLetterboxing))
        m_settings->setValue(kKeyLetterboxing, false);
    if (!m_settings->contains(kKeySoftwareRendering))
        m_settings->setValue(kKeySoftwareRendering, false);
    if (!m_settings->contains(kKeyUtcTimezone))
        m_settings->setValue(kKeyUtcTimezone, false);
    // New Tab customization defaults: Mokka Tree background image on,
    // blur on, medium glass, Top Sites visible.
    if (!m_settings->contains(kKeyNtBgEnabled))
        m_settings->setValue(kKeyNtBgEnabled, true);
    if (!m_settings->contains(kKeyNtBgId)) {
        m_settings->setValue(kKeyNtBgId, QStringLiteral("nor-mokka-tree"));
    } else if (m_settings->value(kKeyNtBgId).toString() == QLatin1String("nor-graphite")) {
        // Migrate profiles that still store the previous shipped default,
        // while leaving any wallpaper explicitly chosen by the user alone.
        m_settings->setValue(kKeyNtBgId, QStringLiteral("nor-mokka-tree"));
    }
    if (!m_settings->contains(kKeyNtBlur))
        m_settings->setValue(kKeyNtBlur, true);
    if (!m_settings->contains(kKeyNtSearchOpacity))
        m_settings->setValue(kKeyNtSearchOpacity, 48);
    if (!m_settings->contains(kKeyNtShowTopSites))
        m_settings->setValue(kKeyNtShowTopSites, true);
    // Top Sites defaults: 12 cards, responsive columns, standard cards,
    // names/icons/hover enabled. Manual order defaults on to preserve any
    // drag order saved by older versions.
    if (!m_settings->contains(kKeyNtTopSitesCount))
        m_settings->setValue(kKeyNtTopSitesCount, 12);
    if (!m_settings->contains(kKeyNtTopSitesFromHistory))
        m_settings->setValue(kKeyNtTopSitesFromHistory, true);
    if (!m_settings->contains(kKeyNtTopSitesColumns))
        m_settings->setValue(kKeyNtTopSitesColumns, 0);
    if (!m_settings->contains(kKeyNtTopSitesCardSize))
        m_settings->setValue(kKeyNtTopSitesCardSize, 1);
    if (!m_settings->contains(kKeyNtTopSitesShowNames))
        m_settings->setValue(kKeyNtTopSitesShowNames, true);
    if (!m_settings->contains(kKeyNtTopSitesShowIcons))
        m_settings->setValue(kKeyNtTopSitesShowIcons, true);
    if (!m_settings->contains(kKeyNtTopSitesHoverEffects))
        m_settings->setValue(kKeyNtTopSitesHoverEffects, true);
    if (!m_settings->contains(kKeyNtTopSitesManualOrder))
        m_settings->setValue(kKeyNtTopSitesManualOrder, true);
    // Background fit/position and per-tab randomization default to the
    // classic look: cover-fill, centered, one fixed choice.
    if (!m_settings->contains(kKeyNtBgFit))
        m_settings->setValue(kKeyNtBgFit, QStringLiteral("cover"));
    if (!m_settings->contains(kKeyNtBgPosition))
        m_settings->setValue(kKeyNtBgPosition, QStringLiteral("center"));
    if (!m_settings->contains(kKeyNtBgRandomEach))
        m_settings->setValue(kKeyNtBgRandomEach, false);
    // Translation: NO default endpoint — nothing is sent anywhere until
    // the user explicitly configures a service (privacy by default).
    if (!m_settings->contains(kKeyTrEndpoint))
        m_settings->setValue(kKeyTrEndpoint, QString());
    if (!m_settings->contains(kKeyTrApiKey))
        m_settings->setValue(kKeyTrApiKey, QString());
    if (!m_settings->contains(kKeyTrTarget))
        m_settings->setValue(kKeyTrTarget, QString());
    if (!m_settings->contains(kKeyTrOfferPages))
        m_settings->setValue(kKeyTrOfferPages, false);
    if (!m_settings->contains(kKeyTrKeepHistory))
        m_settings->setValue(kKeyTrKeepHistory, true);
    if (!m_settings->contains(kKeyTrHistory))
        m_settings->setValue(kKeyTrHistory, QStringLiteral("[]"));
    // Toolbar: comfortable density, centered address bar, default button
    // set in classic order.
    if (!m_settings->contains(kKeyTbDensity))
        m_settings->setValue(kKeyTbDensity, QStringLiteral("comfortable"));
    if (!m_settings->contains(kKeyTbIconSize))
        m_settings->setValue(kKeyTbIconSize, 18);
    if (!m_settings->contains(kKeyTbLayout))
        m_settings->setValue(kKeyTbLayout, QStringLiteral("centered"));
    if (!m_settings->contains(kKeyTbButtons))
        m_settings->setValue(kKeyTbButtons, QStringList{
            QStringLiteral("home"), QStringLiteral("star"),
            QStringLiteral("downloads"), QStringLiteral("translate")});
    if (!m_settings->contains(kKeyTbAddressStyle))
        m_settings->setValue(kKeyTbAddressStyle, QStringLiteral("rounded"));
    m_settings->sync();
}

QString AppConfig::language() const { return m_settings->value(kKeyLanguage).toString(); }
void AppConfig::setLanguage(const QString &code) { m_settings->setValue(kKeyLanguage, code); emit changed(); }

QString AppConfig::homePage() const { return m_settings->value(kKeyHomePage).toString(); }
void AppConfig::setHomePage(const QString &url) { m_settings->setValue(kKeyHomePage, url); emit changed(); }

QStringList AppConfig::adBlockListUrls() const
{
    return m_settings->value(kKeyListUrls).toStringList();
}

void AppConfig::setAdBlockListUrls(const QStringList &urls)
{
    if (urls == adBlockListUrls())
        return;
    m_settings->setValue(kKeyListUrls, urls);
    emit changed();
}

bool AppConfig::adBlockAutoUpdate() const
{
    return m_settings->value(kKeyListAutoUpdate, true).toBool();
}

void AppConfig::setAdBlockAutoUpdate(bool enabled)
{
    if (enabled == adBlockAutoUpdate())
        return;
    m_settings->setValue(kKeyListAutoUpdate, enabled);
}

// JSON map: { url: { "etag": ..., "lastModified": ..., "lastCheck": epoch,
//                    "ok": bool, "error": ... } }
QString AppConfig::filterListState() const
{
    return m_settings->value(kKeyListState, QStringLiteral("{}")).toString();
}

void AppConfig::setFilterListState(const QString &json)
{
    m_settings->setValue(kKeyListState, json);
}

bool AppConfig::addressBarSuggestions() const
{
    return m_settings->value(kKeySuggestions, true).toBool();
}

void AppConfig::setAddressBarSuggestions(bool enabled)
{
    if (enabled == addressBarSuggestions())
        return;
    m_settings->setValue(kKeySuggestions, enabled);
}

QString AppConfig::downloadDirectory() const
{
    QString dir = m_settings->value(kKeyDownloadDir).toString();
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return dir;
}
void AppConfig::setDownloadDirectory(const QString &dir) { m_settings->setValue(kKeyDownloadDir, dir); emit changed(); }

bool AppConfig::askWhereToSaveDownloads() const { return m_settings->value(kKeyDownloadAsk).toBool(); }
void AppConfig::setAskWhereToSaveDownloads(bool ask) { m_settings->setValue(kKeyDownloadAsk, ask); emit changed(); }

bool AppConfig::adBlockEnabled() const { return m_settings->value(kKeyAdBlockEnabled).toBool(); }
void AppConfig::setAdBlockEnabled(bool enabled) { m_settings->setValue(kKeyAdBlockEnabled, enabled); emit changed(); }

QStringList AppConfig::customFilterLists() const { return m_settings->value(kKeyCustomLists).toStringList(); }
void AppConfig::setCustomFilterLists(const QStringList &paths) { m_settings->setValue(kKeyCustomLists, paths); emit changed(); }

QStringList AppConfig::adBlockAllowlist() const { return m_settings->value(kKeyAllowlist).toStringList(); }
void AppConfig::setAdBlockAllowlist(const QStringList &hosts) { m_settings->setValue(kKeyAllowlist, hosts); emit changed(); }

// ---- Safe Browsing --------------------------------------------------------

bool AppConfig::safeBrowsingEnabled() const { return m_settings->value(kKeySbEnabled).toBool(); }
void AppConfig::setSafeBrowsingEnabled(bool enabled) { m_settings->setValue(kKeySbEnabled, enabled); emit changed(); }

bool AppConfig::safeBrowsingBlockAdultContent() const { return m_settings->value(kKeySbBlockAdult).toBool(); }
void AppConfig::setSafeBrowsingBlockAdultContent(bool block) { m_settings->setValue(kKeySbBlockAdult, block); emit changed(); }

bool AppConfig::safeBrowsingBlockGambling() const { return m_settings->value(kKeySbBlockGambling).toBool(); }
void AppConfig::setSafeBrowsingBlockGambling(bool block) { m_settings->setValue(kKeySbBlockGambling, block); emit changed(); }

bool AppConfig::safeBrowsingBlockSportsBetting() const { return m_settings->value(kKeySbBlockSportsBetting).toBool(); }
void AppConfig::setSafeBrowsingBlockSportsBetting(bool block) { m_settings->setValue(kKeySbBlockSportsBetting, block); emit changed(); }

QString AppConfig::safeBrowsingListSources() const { return m_settings->value(kKeySbListSources).toString(); }
void AppConfig::setSafeBrowsingListSources(const QString &json) { m_settings->setValue(kKeySbListSources, json); emit changed(); }

bool AppConfig::safeBrowsingAutoUpdate() const { return m_settings->value(kKeySbAutoUpdate).toBool(); }
void AppConfig::setSafeBrowsingAutoUpdate(bool enabled) { m_settings->setValue(kKeySbAutoUpdate, enabled); emit changed(); }

int AppConfig::safeBrowsingUpdateIntervalHours() const
{
    bool ok = false;
    const int hours = m_settings->value(kKeySbUpdateInterval).toInt(&ok);
    // Corrupt/absent values fall back to the default rather than trusting
    // garbage: a zero interval would mean "re-download on every request".
    if (!ok || hours < 1)
        return 24;
    return qMin(hours, 24 * 30);
}
void AppConfig::setSafeBrowsingUpdateIntervalHours(int hours)
{
    m_settings->setValue(kKeySbUpdateInterval, qMax(1, qMin(hours, 24 * 30)));
    emit changed();
}

QString AppConfig::safeBrowsingUpdateState() const { return m_settings->value(kKeySbUpdateState).toString(); }
// No changed() on purpose: the update state is internal bookkeeping, not
// a preference; settings listeners must not rebuild engines for it.
void AppConfig::setSafeBrowsingUpdateState(const QString &json) { m_settings->setValue(kKeySbUpdateState, json); m_settings->sync(); }

QStringList AppConfig::safeBrowsingCustomBlocked() const { return m_settings->value(kKeySbCustomBlocked).toStringList(); }
void AppConfig::setSafeBrowsingCustomBlocked(const QStringList &hosts) { m_settings->setValue(kKeySbCustomBlocked, hosts); emit changed(); }

QStringList AppConfig::safeBrowsingWhitelist() const { return m_settings->value(kKeySbWhitelist).toStringList(); }
void AppConfig::setSafeBrowsingWhitelist(const QStringList &hosts) { m_settings->setValue(kKeySbWhitelist, hosts); emit changed(); }

QString AppConfig::safeBrowsingStats() const { return m_settings->value(kKeySbStats).toString(); }
// Same bookkeeping rule as the update state: statistics writes must not
// trigger settings-driven engine rebuilds.
void AppConfig::setSafeBrowsingStats(const QString &json) { m_settings->setValue(kKeySbStats, json); m_settings->sync(); }

bool AppConfig::dataSaverEnabled() const { return m_settings->value(kKeyDataSaver).toBool(); }
void AppConfig::setDataSaverEnabled(bool enabled) { m_settings->setValue(kKeyDataSaver, enabled); emit changed(); }

// Data Saver image blocking happens per network request (see
// RequestInterceptor), so exceptions apply per site.
bool AppConfig::dataSaverBlockImages() const
{
    return m_settings->value(kKeyDsBlockImages, true).toBool();
}
void AppConfig::setDataSaverBlockImages(bool block)
{
    m_settings->setValue(kKeyDsBlockImages, block);
    emit changed();
}

bool AppConfig::dataSaverBlockThirdPartyImages() const
{
    return m_settings->value(kKeyDsThirdPartyImages).toBool();
}
void AppConfig::setDataSaverBlockThirdPartyImages(bool block)
{
    m_settings->setValue(kKeyDsThirdPartyImages, block);
    emit changed();
}

QStringList AppConfig::dataSaverExceptions() const { return m_settings->value(kKeyDsExceptions).toStringList(); }
void AppConfig::setDataSaverExceptions(const QStringList &hosts) { m_settings->setValue(kKeyDsExceptions, hosts); emit changed(); }

bool AppConfig::blockThirdPartyCookies() const { return m_settings->value(kKeyBlock3pCookies, true).toBool(); }
void AppConfig::setBlockThirdPartyCookies(bool block)
{
    if (block == blockThirdPartyCookies())
        return;
    m_settings->setValue(kKeyBlock3pCookies, block);
    emit changed();
}

bool AppConfig::sessionOnlyCookies() const { return m_settings->value(kKeySessionCookies, false).toBool(); }
void AppConfig::setSessionOnlyCookies(bool sessionOnly)
{
    if (sessionOnly == sessionOnlyCookies())
        return;
    m_settings->setValue(kKeySessionCookies, sessionOnly);
    emit changed();
}

bool AppConfig::sendDoNotTrack() const { return m_settings->value(kKeyDnt, true).toBool(); }
void AppConfig::setSendDoNotTrack(bool send)
{
    if (send == sendDoNotTrack())
        return;
    m_settings->setValue(kKeyDnt, send);
    emit changed();
}

bool AppConfig::sendGlobalPrivacyControl() const { return m_settings->value(kKeyGpc, true).toBool(); }
void AppConfig::setSendGlobalPrivacyControl(bool send)
{
    if (send == sendGlobalPrivacyControl())
        return;
    m_settings->setValue(kKeyGpc, send);
    emit changed();
}

bool AppConfig::simplifiedUserAgent() const { return m_settings->value(kKeySimplifiedUa, true).toBool(); }
void AppConfig::setSimplifiedUserAgent(bool simplify)
{
    if (simplify == simplifiedUserAgent())
        return;
    m_settings->setValue(kKeySimplifiedUa, simplify);
    emit changed();
}

bool AppConfig::webrtcPublicIpOnly() const { return m_settings->value(kKeyWebrtcPublicIp, true).toBool(); }
void AppConfig::setWebrtcPublicIpOnly(bool restrict)
{
    if (restrict == webrtcPublicIpOnly())
        return;
    m_settings->setValue(kKeyWebrtcPublicIp, restrict);
    emit changed();
}

bool AppConfig::canvasReadbackProtection() const
{
    return m_settings->value(kKeyCanvasFp, true).toBool();
}
void AppConfig::setCanvasReadbackProtection(bool enabled)
{
    if (enabled == canvasReadbackProtection())
        return;
    m_settings->setValue(kKeyCanvasFp, enabled);
    emit changed();
}

bool AppConfig::webglFingerprintProtection() const
{
    return m_settings->value(kKeyWebglFp, true).toBool();
}
void AppConfig::setWebglFingerprintProtection(bool enabled)
{
    if (enabled == webglFingerprintProtection())
        return;
    m_settings->setValue(kKeyWebglFp, enabled);
    emit changed();
}

bool AppConfig::audioFingerprintProtection() const
{
    return m_settings->value(kKeyAudioFp, true).toBool();
}
void AppConfig::setAudioFingerprintProtection(bool enabled)
{
    if (enabled == audioFingerprintProtection())
        return;
    m_settings->setValue(kKeyAudioFp, enabled);
    emit changed();
}

bool AppConfig::navigatorClampProtection() const
{
    return m_settings->value(kKeyNavClampFp, true).toBool();
}
void AppConfig::setNavigatorClampProtection(bool enabled)
{
    if (enabled == navigatorClampProtection())
        return;
    m_settings->setValue(kKeyNavClampFp, enabled);
    emit changed();
}

bool AppConfig::denyLocalFontEnumeration() const
{
    return m_settings->value(kKeyDenyLocalFonts, true).toBool();
}
void AppConfig::setDenyLocalFontEnumeration(bool deny)
{
    if (deny == denyLocalFontEnumeration())
        return;
    m_settings->setValue(kKeyDenyLocalFonts, deny);
    emit changed();
}

bool AppConfig::fontWhitelistEnabled() const
{
    return m_settings->value(kKeyFontWhitelist, false).toBool();
}
void AppConfig::setFontWhitelistEnabled(bool enabled)
{
    if (enabled == fontWhitelistEnabled())
        return;
    m_settings->setValue(kKeyFontWhitelist, enabled);
    emit changed();
}

bool AppConfig::disableWebgl2() const
{
    return m_settings->value(kKeyDisableWebgl2, false).toBool();
}
void AppConfig::setDisableWebgl2(bool disabled)
{
    if (disabled == disableWebgl2())
        return;
    m_settings->setValue(kKeyDisableWebgl2, disabled);
    emit changed();
}

bool AppConfig::letterboxingEnabled() const
{
    return m_settings->value(kKeyLetterboxing, false).toBool();
}
void AppConfig::setLetterboxingEnabled(bool enabled)
{
    if (enabled == letterboxingEnabled())
        return;
    m_settings->setValue(kKeyLetterboxing, enabled);
    emit changed();
}

bool AppConfig::softwareRenderingEnabled() const
{
    return m_settings->value(kKeySoftwareRendering, false).toBool();
}
void AppConfig::setSoftwareRenderingEnabled(bool enabled)
{
    if (enabled == softwareRenderingEnabled())
        return;
    m_settings->setValue(kKeySoftwareRendering, enabled);
    emit changed();
}

bool AppConfig::utcTimezoneEnabled() const
{
    return m_settings->value(kKeyUtcTimezone, false).toBool();
}
void AppConfig::setUtcTimezoneEnabled(bool enabled)
{
    if (enabled == utcTimezoneEnabled())
        return;
    m_settings->setValue(kKeyUtcTimezone, enabled);
    emit changed();
}

QStringList AppConfig::fingerprintExceptions() const
{
    return m_settings->value(kKeyFingerprintExceptions).toStringList();
}
void AppConfig::setFingerprintExceptions(const QStringList &hosts)
{
    if (hosts == fingerprintExceptions())
        return;
    m_settings->setValue(kKeyFingerprintExceptions, hosts);
    emit changed();
}

QString AppConfig::searchEnginesJson() const { return m_settings->value(kKeyEnginesJson).toString(); }
void AppConfig::setSearchEnginesJson(const QString &json) { m_settings->setValue(kKeyEnginesJson, json); emit changed(); }

QString AppConfig::defaultSearchEngine() const { return m_settings->value(kKeyDefaultEngine).toString(); }
void AppConfig::setDefaultSearchEngine(const QString &name) { m_settings->setValue(kKeyDefaultEngine, name); emit changed(); }

QString AppConfig::permission(const QString &origin, const QString &feature) const
{
    return m_settings->value(QStringLiteral("Permissions/%1/%2")
                                  .arg(encodeOrigin(origin), feature))
        .toString();
}
void AppConfig::setPermission(const QString &origin, const QString &feature, const QString &value)
{
    m_settings->setValue(QStringLiteral("Permissions/%1/%2")
                             .arg(encodeOrigin(origin), feature),
                         value);
    emit changed();
}
void AppConfig::removePermission(const QString &origin)
{
    m_settings->beginGroup(QStringLiteral("Permissions"));
    m_settings->remove(encodeOrigin(origin));
    m_settings->endGroup();
    emit changed();
}
QStringList AppConfig::permissionOrigins() const
{
    m_settings->beginGroup(QStringLiteral("Permissions"));
    const QStringList raw = m_settings->childGroups();
    m_settings->endGroup();
    QStringList origins;
    origins.reserve(raw.size());
    for (const QString &r : raw)
        origins.append(decodeOrigin(r));
    return origins;
}

bool AppConfig::bookmarksBarVisible() const { return m_settings->value(kKeyBookmarksBar).toBool(); }
void AppConfig::setBookmarksBarVisible(bool visible) { m_settings->setValue(kKeyBookmarksBar, visible); emit changed(); }

QString AppConfig::uiTheme() const
{
    const QString v = m_settings->value(QStringLiteral("ui/theme")).toString();
    return (v == QLatin1String("dark") || v == QLatin1String("light")) ? v
                                                                       : QStringLiteral("system");
}
void AppConfig::setUiTheme(const QString &theme)
{
    const QString v = (theme == QLatin1String("dark") || theme == QLatin1String("light"))
                          ? theme : QStringLiteral("system");
    m_settings->setValue(QStringLiteral("ui/theme"), v);
    emit changed();
}

QString AppConfig::accentColor() const
{
    const QString v = m_settings->value(kKeyAccentColor).toString();
    static const QStringList valid{ QStringLiteral("violet"), QStringLiteral("blue"),
                                    QStringLiteral("teal"), QStringLiteral("rose"),
                                    QStringLiteral("amber"), QStringLiteral("graphite") };
    return valid.contains(v) ? v : QStringLiteral("violet");
}
void AppConfig::setAccentColor(const QString &key)
{
    static const QStringList valid{ QStringLiteral("violet"), QStringLiteral("blue"),
                                    QStringLiteral("teal"), QStringLiteral("rose"),
                                    QStringLiteral("amber"), QStringLiteral("graphite") };
    const QString v = valid.contains(key) ? key : QStringLiteral("violet");
    if (v == accentColor())
        return;
    m_settings->setValue(kKeyAccentColor, v);
    emit changed();
}

int AppConfig::uiFontScale() const
{
    // Clamped so a corrupt value can never make the UI unreadable.
    return qBound(85, m_settings->value(kKeyFontScale, 100).toInt(), 130);
}
void AppConfig::setUiFontScale(int percent)
{
    m_settings->setValue(kKeyFontScale, qBound(85, percent, 130));
    emit changed();
}

QString AppConfig::startBehavior() const
{
    const QString v = m_settings->value(kKeyStartBehavior).toString();
    return v == QLatin1String("homepage") ? v : QStringLiteral("newtab");
}
void AppConfig::setStartBehavior(const QString &mode)
{
    const QString v = mode == QLatin1String("homepage") ? mode
                                                        : QStringLiteral("newtab");
    if (v == m_settings->value(kKeyStartBehavior).toString())
        return;
    m_settings->setValue(kKeyStartBehavior, v);
    emit changed();
}

QByteArray AppConfig::windowGeometry() const { return m_settings->value(kKeyWindowGeometry).toByteArray(); }
void AppConfig::setWindowGeometry(const QByteArray &geometry) { m_settings->setValue(kKeyWindowGeometry, geometry); emit changed(); }

// --------------------------------------------------- New Tab customization --

bool AppConfig::newTabBackgroundEnabled() const { return m_settings->value(kKeyNtBgEnabled, true).toBool(); }
void AppConfig::setNewTabBackgroundEnabled(bool enabled) { m_settings->setValue(kKeyNtBgEnabled, enabled); emit newTabCustomizationChanged(); }

QString AppConfig::newTabBackgroundId() const
{
    return m_settings->value(kKeyNtBgId, QStringLiteral("nor-mokka-tree")).toString();
}
void AppConfig::setNewTabBackgroundId(const QString &id) { m_settings->setValue(kKeyNtBgId, id); emit newTabCustomizationChanged(); }

bool AppConfig::newTabBlurEnabled() const { return m_settings->value(kKeyNtBlur, true).toBool(); }
void AppConfig::setNewTabBlurEnabled(bool enabled) { m_settings->setValue(kKeyNtBlur, enabled); emit newTabCustomizationChanged(); }

int AppConfig::newTabSearchOpacity() const
{
    // Clamped so a corrupt value can never make the field unreadable.
    return qBound(30, m_settings->value(kKeyNtSearchOpacity, 48).toInt(), 90);
}
void AppConfig::setNewTabSearchOpacity(int percent)
{
    m_settings->setValue(kKeyNtSearchOpacity, qBound(30, percent, 90));
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabShowTopSites() const { return m_settings->value(kKeyNtShowTopSites, true).toBool(); }
void AppConfig::setNewTabShowTopSites(bool show) { m_settings->setValue(kKeyNtShowTopSites, show); emit newTabCustomizationChanged(); }

int AppConfig::newTabTopSitesCount() const
{
    const int stored = m_settings->value(kKeyNtTopSitesCount, 12).toInt();
    const int supported[] = { 4, 6, 8, 10, 12, 16, 20, 24 };
    int nearest = 12;
    int distance = std::numeric_limits<int>::max();
    for (int candidate : supported) {
        const int nextDistance = qAbs(stored - candidate);
        if (nextDistance < distance) {
            nearest = candidate;
            distance = nextDistance;
        }
    }
    return nearest;
}
void AppConfig::setNewTabTopSitesCount(int count)
{
    const int supported[] = { 4, 6, 8, 10, 12, 16, 20, 24 };
    int nearest = 12;
    int distance = std::numeric_limits<int>::max();
    for (int candidate : supported) {
        const int nextDistance = qAbs(count - candidate);
        if (nextDistance < distance) {
            nearest = candidate;
            distance = nextDistance;
        }
    }
    m_settings->setValue(kKeyNtTopSitesCount, nearest);
    emit newTabCustomizationChanged();
}

int AppConfig::newTabTopSitesColumns() const
{
    const int value = m_settings->value(kKeyNtTopSitesColumns, 0).toInt();
    return value == 3 || value == 4 || value == 5 || value == 6 ? value : 0;
}
void AppConfig::setNewTabTopSitesColumns(int columns)
{
    const int value = columns == 3 || columns == 4 || columns == 5 || columns == 6
        ? columns : 0;
    m_settings->setValue(kKeyNtTopSitesColumns, value);
    emit newTabCustomizationChanged();
}

int AppConfig::newTabTopSitesCardSize() const
{
    return qBound(0, m_settings->value(kKeyNtTopSitesCardSize, 1).toInt(), 2);
}
void AppConfig::setNewTabTopSitesCardSize(int size)
{
    m_settings->setValue(kKeyNtTopSitesCardSize, qBound(0, size, 2));
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabTopSitesShowNames() const
{
    return m_settings->value(kKeyNtTopSitesShowNames, true).toBool();
}
void AppConfig::setNewTabTopSitesShowNames(bool show)
{
    m_settings->setValue(kKeyNtTopSitesShowNames, show);
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabTopSitesShowIcons() const
{
    return m_settings->value(kKeyNtTopSitesShowIcons, true).toBool();
}
void AppConfig::setNewTabTopSitesShowIcons(bool show)
{
    m_settings->setValue(kKeyNtTopSitesShowIcons, show);
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabTopSitesHoverEffects() const
{
    return m_settings->value(kKeyNtTopSitesHoverEffects, true).toBool();
}
void AppConfig::setNewTabTopSitesHoverEffects(bool enabled)
{
    m_settings->setValue(kKeyNtTopSitesHoverEffects, enabled);
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabTopSitesManualOrder() const
{
    return m_settings->value(kKeyNtTopSitesManualOrder, true).toBool();
}
void AppConfig::setNewTabTopSitesManualOrder(bool enabled)
{
    m_settings->setValue(kKeyNtTopSitesManualOrder, enabled);
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabTopSitesFromHistory() const
{
    return m_settings->value(kKeyNtTopSitesFromHistory, true).toBool();
}
void AppConfig::setNewTabTopSitesFromHistory(bool fromHistory)
{
    m_settings->setValue(kKeyNtTopSitesFromHistory, fromHistory);
    emit newTabCustomizationChanged();
}

QString AppConfig::newTabBackgroundFit() const
{
    const QString v = m_settings->value(kKeyNtBgFit).toString();
    return (v == QLatin1String("contain") || v == QLatin1String("tile")) ? v
                                                                          : QStringLiteral("cover");
}
void AppConfig::setNewTabBackgroundFit(const QString &fit)
{
    const QString v = (fit == QLatin1String("contain") || fit == QLatin1String("tile"))
                          ? fit : QStringLiteral("cover");
    m_settings->setValue(kKeyNtBgFit, v);
    emit newTabCustomizationChanged();
}

QString AppConfig::newTabBackgroundPosition() const
{
    const QString v = m_settings->value(kKeyNtBgPosition).toString();
    return (v == QLatin1String("top") || v == QLatin1String("bottom")) ? v
                                                                        : QStringLiteral("center");
}
void AppConfig::setNewTabBackgroundPosition(const QString &position)
{
    const QString v = (position == QLatin1String("top") || position == QLatin1String("bottom"))
                          ? position : QStringLiteral("center");
    m_settings->setValue(kKeyNtBgPosition, v);
    emit newTabCustomizationChanged();
}

bool AppConfig::newTabBackgroundRandomEach() const
{
    return m_settings->value(kKeyNtBgRandomEach, false).toBool();
}
void AppConfig::setNewTabBackgroundRandomEach(bool randomEach)
{
    m_settings->setValue(kKeyNtBgRandomEach, randomEach);
    emit newTabCustomizationChanged();
}

void AppConfig::resetNewTabCustomization()
{
    m_settings->setValue(kKeyNtBgEnabled, true);
    m_settings->setValue(kKeyNtBgId, QStringLiteral("nor-mokka-tree"));
    m_settings->setValue(kKeyNtBlur, true);
    m_settings->setValue(kKeyNtSearchOpacity, 48);
    m_settings->setValue(kKeyNtShowTopSites, true);
    m_settings->setValue(kKeyNtTopSitesCount, 12);
    m_settings->setValue(kKeyNtTopSitesFromHistory, true);
    m_settings->setValue(kKeyNtTopSitesColumns, 0);
    m_settings->setValue(kKeyNtTopSitesCardSize, 1);
    m_settings->setValue(kKeyNtTopSitesShowNames, true);
    m_settings->setValue(kKeyNtTopSitesShowIcons, true);
    m_settings->setValue(kKeyNtTopSitesHoverEffects, true);
    m_settings->setValue(kKeyNtTopSitesManualOrder, true);
    m_settings->setValue(kKeyNtBgFit, QStringLiteral("cover"));
    m_settings->setValue(kKeyNtBgPosition, QStringLiteral("center"));
    m_settings->setValue(kKeyNtBgRandomEach, false);
    emit newTabCustomizationChanged();
}

void AppConfig::sync() { m_settings->sync(); }
QString AppConfig::filePath() const { return m_settings->fileName(); }

// ------------------------------------------------------------ Translation --

QString AppConfig::translationEndpoint() const { return m_settings->value(kKeyTrEndpoint).toString(); }
void AppConfig::setTranslationEndpoint(const QString &url) { m_settings->setValue(kKeyTrEndpoint, url); emit changed(); }

QString AppConfig::translationApiKey() const { return m_settings->value(kKeyTrApiKey).toString(); }
void AppConfig::setTranslationApiKey(const QString &key) { m_settings->setValue(kKeyTrApiKey, key); emit changed(); }

QString AppConfig::translationTargetLanguage() const { return m_settings->value(kKeyTrTarget).toString(); }
void AppConfig::setTranslationTargetLanguage(const QString &code) { m_settings->setValue(kKeyTrTarget, code); emit changed(); }

bool AppConfig::translationOfferPages() const { return m_settings->value(kKeyTrOfferPages, false).toBool(); }
void AppConfig::setTranslationOfferPages(bool offer) { m_settings->setValue(kKeyTrOfferPages, offer); emit changed(); }

bool AppConfig::translationKeepHistory() const { return m_settings->value(kKeyTrKeepHistory, true).toBool(); }
void AppConfig::setTranslationKeepHistory(bool keep) { m_settings->setValue(kKeyTrKeepHistory, keep); emit changed(); }

QString AppConfig::translationHistory() const { return m_settings->value(kKeyTrHistory, QStringLiteral("[]")).toString(); }
void AppConfig::setTranslationHistory(const QString &json) { m_settings->setValue(kKeyTrHistory, json); /* no changed(): internal cache write */ }

// ------------------------------------------------------ Toolbar customization

QString AppConfig::toolbarDensity() const
{
    const QString v = m_settings->value(kKeyTbDensity).toString();
    return (v == QLatin1String("compact") || v == QLatin1String("spacious")) ? v
                                                                              : QStringLiteral("comfortable");
}
void AppConfig::setToolbarDensity(const QString &density)
{
    const QString v = (density == QLatin1String("compact") || density == QLatin1String("spacious"))
                          ? density : QStringLiteral("comfortable");
    m_settings->setValue(kKeyTbDensity, v);
    emit changed();
}

int AppConfig::toolbarIconSize() const
{
    const int v = m_settings->value(kKeyTbIconSize, 18).toInt();
    return (v == 16 || v == 22) ? v : 18;
}
void AppConfig::setToolbarIconSize(int size)
{
    m_settings->setValue(kKeyTbIconSize, (size == 16 || size == 22) ? size : 18);
    emit changed();
}

QString AppConfig::toolbarLayout() const
{
    const QString v = m_settings->value(kKeyTbLayout).toString();
    return v == QLatin1String("left") ? v : QStringLiteral("centered");
}
void AppConfig::setToolbarLayout(const QString &layout)
{
    const QString v = layout == QLatin1String("left") ? layout : QStringLiteral("centered");
    m_settings->setValue(kKeyTbLayout, v);
    emit changed();
}

QStringList AppConfig::toolbarButtons() const
{
    // Optional trailing buttons in user order. Unknown entries are dropped
    // (forward-compat) and the canonical order is used when the key is
    // missing or empty.
    static const QStringList kKnown{ QStringLiteral("home"), QStringLiteral("star"),
                                     QStringLiteral("downloads"), QStringLiteral("translate") };
    QStringList stored = m_settings->value(kKeyTbButtons).toStringList();
    QStringList filtered;
    for (const QString &entry : stored) {
        if (kKnown.contains(entry) && !filtered.contains(entry))
            filtered.append(entry);
    }
    if (filtered.isEmpty())
        filtered = kKnown;
    return filtered;
}
void AppConfig::setToolbarButtons(const QStringList &buttons)
{
    static const QStringList kKnown{ QStringLiteral("home"), QStringLiteral("star"),
                                     QStringLiteral("downloads"), QStringLiteral("translate") };
    QStringList filtered;
    for (const QString &entry : buttons) {
        if (kKnown.contains(entry) && !filtered.contains(entry))
            filtered.append(entry);
    }
    if (filtered.isEmpty())
        filtered = kKnown;
    m_settings->setValue(kKeyTbButtons, filtered);
    emit changed();
}

QString AppConfig::addressBarStyle() const
{
    const QString v = m_settings->value(kKeyTbAddressStyle).toString();
    return v == QLatin1String("pill") ? v : QStringLiteral("rounded");
}
void AppConfig::setAddressBarStyle(const QString &style)
{
    const QString v = style == QLatin1String("pill") ? style : QStringLiteral("rounded");
    m_settings->setValue(kKeyTbAddressStyle, v);
    emit changed();
}

void AppConfig::resetToDefaults()
{
    // Preserve (documented in the Settings UI): the UI language, window
    // geometry, per-site permissions, custom filter-list files and the
    // Safe Browsing custom domains + whitelist — usability and user
    // data, not preferences. Everything else goes back to the shipped
    // defaults.
    const QString keepLanguage = language();
    const QByteArray keepGeometry = windowGeometry();
    const QStringList keepCustomLists = customFilterLists();
    const QStringList keepSbCustom = safeBrowsingCustomBlocked();
    const QStringList keepSbWhitelist = safeBrowsingWhitelist();

    // Snapshot the per-site permissions (Permissions/<origin>/<feature>).
    QHash<QString, QString> keepPermissions;
    m_settings->beginGroup(QStringLiteral("Permissions"));
    const QStringList permOrigins = m_settings->childGroups();
    for (const QString &origin : permOrigins) {
        m_settings->beginGroup(origin);
        const QStringList features = m_settings->childKeys();
        for (const QString &feature : features)
            keepPermissions.insert(origin + QLatin1Char('/') + feature,
                                   m_settings->value(feature).toString());
        m_settings->endGroup();
    }
    m_settings->endGroup();

    m_settings->clear();

    m_settings->setValue(kKeyLanguage, keepLanguage);
    m_settings->setValue(kKeyWindowGeometry, keepGeometry);
    m_settings->setValue(kKeyCustomLists, keepCustomLists);
    m_settings->setValue(kKeySbCustomBlocked, keepSbCustom);
    m_settings->setValue(kKeySbWhitelist, keepSbWhitelist);
    if (!keepPermissions.isEmpty()) {
        m_settings->beginGroup(QStringLiteral("Permissions"));
        for (auto it = keepPermissions.constBegin(); it != keepPermissions.constEnd(); ++it)
            m_settings->setValue(it.key(), it.value());
        m_settings->endGroup();
    }
    // initDefaults() re-creates every default (and re-syncs).
    initDefaults();
    emit changed();
    emit newTabCustomizationChanged();
}
