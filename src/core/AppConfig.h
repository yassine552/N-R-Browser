// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QSettings;

// Typed wrapper around QSettings. All application preferences flow through
// this class so that persistence has a single, testable owner.
//
// The test constructor takes an explicit INI file path for isolation.
class AppConfig : public QObject
{
    Q_OBJECT
public:
    explicit AppConfig(QObject *parent = nullptr);
    explicit AppConfig(const QString &iniPath, QObject *parent = nullptr);
    ~AppConfig() override;

    // ---- language -------------------------------------------------------
    QString language() const;                    // "en" (default), "ar", "fr"
    void setLanguage(const QString &code);

    // ---- startup / general ----------------------------------------------
    QString homePage() const;                    // default: nor://newtab
    void setHomePage(const QString &url);

    // ---- downloads ------------------------------------------------------
    QString downloadDirectory() const;
    void setDownloadDirectory(const QString &dir);
    bool askWhereToSaveDownloads() const;        // default: true
    void setAskWhereToSaveDownloads(bool ask);

    // ---- privacy filtering ----------------------------------------------
    bool adBlockEnabled() const;                 // default: true
    void setAdBlockEnabled(bool enabled);
    QStringList customFilterLists() const;       // absolute file paths
    void setCustomFilterLists(const QStringList &paths);

    // Remote filter-list sources (EasyList/EasyPrivacy by default).
    // Downloads happen only when the user keeps auto-update enabled and
    // an active network connection is available; the engine always works
    // offline from the last cached copies.
    QStringList adBlockListUrls() const;
    void setAdBlockListUrls(const QStringList &urls);
    bool adBlockAutoUpdate() const;              // default: true
    void setAdBlockAutoUpdate(bool enabled);
    // JSON cache of per-URL download state (etag/lastModified/lastCheck).
    QString filterListState() const;
    void setFilterListState(const QString &json);

    // Address-bar autocomplete from local history and bookmarks.
    bool addressBarSuggestions() const;          // default: true
    void setAddressBarSuggestions(bool enabled);
    QStringList adBlockAllowlist() const;        // hosts never filtered
    void setAdBlockAllowlist(const QStringList &hosts);

    // ---- Safe Browsing (website-category blocking) -----------------------
    // Master switch for the whole Safe Browsing subsystem. Default: on.
    // The individual category switches below select which categories
    // actually block when the master switch is on.
    bool safeBrowsingEnabled() const;
    void setSafeBrowsingEnabled(bool enabled);
    bool safeBrowsingBlockAdultContent() const;  // default: on
    void setSafeBrowsingBlockAdultContent(bool block);
    bool safeBrowsingBlockGambling() const;      // default: on
    void setSafeBrowsingBlockGambling(bool block);
    bool safeBrowsingBlockSportsBetting() const;// default: on
    void setSafeBrowsingBlockSportsBetting(bool block);
    // JSON object { "category": [urls...] } of remote category-list sources
    // (HTTPS, or loopback for tests). Defaults: see AppConfig.cpp.
    QString safeBrowsingListSources() const;
    void setSafeBrowsingListSources(const QString &json);
    // Automatic category-list updates. Default: on, every 24 hours.
    bool safeBrowsingAutoUpdate() const;
    void setSafeBrowsingAutoUpdate(bool enabled);
    // Minimum hours between automatic update checks (default 24, >= 1).
    int safeBrowsingUpdateIntervalHours() const;
    void setSafeBrowsingUpdateIntervalHours(int hours);
    // JSON cache of per-source download state (etag/lastModified/lastCheck/
    // ok/error), mirroring filterListState().
    QString safeBrowsingUpdateState() const;
    void setSafeBrowsingUpdateState(const QString &json);
    // User-defined extra blocked domains (host or subdomain patterns).
    QStringList safeBrowsingCustomBlocked() const;
    void setSafeBrowsingCustomBlocked(const QStringList &hosts);
    // Whitelist: hosts (and their subdomains) exempt from ALL Safe
    // Browsing categories and custom rules. Takes precedence over both.
    QStringList safeBrowsingWhitelist() const;
    void setSafeBrowsingWhitelist(const QStringList &hosts);
    // JSON aggregate blocking statistics { total, adult, gambling,
    // sportsBetting, custom } — counts only, never domains.
    QString safeBrowsingStats() const;
    void setSafeBrowsingStats(const QString &json);

    // ---- data saver ------------------------------------------------------
    bool dataSaverEnabled() const;
    void setDataSaverEnabled(bool enabled);
    bool dataSaverBlockThirdPartyImages() const;
    void setDataSaverBlockThirdPartyImages(bool block);
    // Block all images on non-excepted sites while Data Saver is on
    // (per-request, so exceptions work per site).
    bool dataSaverBlockImages() const;                 // default: true
    void setDataSaverBlockImages(bool block);
    QStringList dataSaverExceptions() const;     // hosts exempt from data saver
    void setDataSaverExceptions(const QStringList &hosts);

    // ---- privacy hardening -------------------------------------------------
    // Third-party cookies are rejected by a cookie-store filter (Qt 6.8
    // QWebEngineCookieStore::setCookieFilter). Default: on.
    bool blockThirdPartyCookies() const;
    void setBlockThirdPartyCookies(bool block);
    // Cookies become session-only (never written to disk). Default: off.
    bool sessionOnlyCookies() const;
    void setSessionOnlyCookies(bool sessionOnly);
    // Send DNT: 1 on http/https requests. Default: on.
    bool sendDoNotTrack() const;
    void setSendDoNotTrack(bool send);
    // Send Sec-GPC: 1 (Global Privacy Control signal). Default: on.
    bool sendGlobalPrivacyControl() const;
    void setSendGlobalPrivacyControl(bool send);
    // Present the plain-Chromium User-Agent (drops the "QtWebEngine/x.y"
    // token that makes every Qt-based browser trivially identifiable).
    // Default: on. This unifies — never randomizes — the fingerprint.
    bool simplifiedUserAgent() const;
    void setSimplifiedUserAgent(bool simplify);
    // WebRTC: expose only the default public interface to pages (no local
    // IP / interface enumeration). Applied at startup via Chromium flags.
    // Default: on.
    bool webrtcPublicIpOnly() const;
    void setWebrtcPublicIpOnly(bool restrict);
    // Canvas fingerprinting protection: deterministic, visually
    // imperceptible noise on every canvas readback (toDataURL, toBlob,
    // getImageData), keyed per session and per site. Default: on.
    bool canvasReadbackProtection() const;
    void setCanvasReadbackProtection(bool enabled);
    // WebGL fingerprinting protection: hide the WEBGL_debug_renderer_info
    // extension (unmasked GPU vendor/renderer strings) and perturb WebGL
    // readPixels. WebGL itself stays fully enabled. Default: on.
    bool webglFingerprintProtection() const;
    void setWebglFingerprintProtection(bool enabled);
    // WebAudio fingerprinting protection: per-site, per-session amplitude
    // factor in [0.999, 1.000) on AudioBuffer and AnalyserNode readbacks
    // (Brave's default-level model). Playback is preserved. Default: on.
    bool audioFingerprintProtection() const;
    void setAudioFingerprintProtection(bool enabled);
    // Navigator hardware-hint clamping: hardwareConcurrency into [4, real],
    // deviceMemory to {2,4,8,16,32} GB not above the truth, derived from
    // the per-site key (main thread only; workers keep the true values).
    // Default: on.
    bool navigatorClampProtection() const;
    void setNavigatorClampProtection(bool enabled);
    // Deny the Local Font Access permission (queryLocalFonts) by default
    // — no prompt, plain denial; per-site "Allow" remains possible via
    // Settings > Permissions. Default: on.
    bool denyLocalFontEnumeration() const;
    void setDenyLocalFontEnumeration(bool deny);
    // Linux-only, restart required: restrict fontconfig to system-installed
    // fonts (user-installed font collections stay visible to the desktop,
    // hidden from the browser's font enumeration). Default: off.
    bool fontWhitelistEnabled() const;
    void setFontWhitelistEnabled(bool enabled);
    // Reduce the WebGL surface: disable WebGL 2 while keeping WebGL 1
    // enabled (Tor Browser's browser-wide posture). Restart required.
    // Default: off.
    bool disableWebgl2() const;
    void setDisableWebgl2(bool disabled);
    // Experimental (each off by default):
    //  - letterboxing: round the page viewport to 200x100 buckets (live).
    bool letterboxingEnabled() const;
    void setLetterboxingEnabled(bool enabled);
    //  - uniform software rendering via --disable-gpu (restart required).
    bool softwareRenderingEnabled() const;
    void setSoftwareRenderingEnabled(bool enabled);
    //  - report UTC everywhere via TZ (restart required, Linux only; the
    //    browser UI has no clock, but pages and downloads timestamps change).
    bool utcTimezoneEnabled() const;
    void setUtcTimezoneEnabled(bool enabled);
    // Sites exempt from ALL fingerprint shielding (the compatibility
    // escape hatch; matches host or any subdomain).
    QStringList fingerprintExceptions() const;
    void setFingerprintExceptions(const QStringList &hosts);

    // ---- search ----------------------------------------------------------
    QString searchEnginesJson() const;           // [{"name":..,"url":..}]
    void setSearchEnginesJson(const QString &json);
    QString defaultSearchEngine() const;         // engine name
    void setDefaultSearchEngine(const QString &name);

    // ---- permissions -----------------------------------------------------
    // value: "allow" / "deny"; missing key means "ask" (prompt).
    QString permission(const QString &origin, const QString &feature) const;
    void setPermission(const QString &origin, const QString &feature, const QString &value);
    void removePermission(const QString &origin);
    QStringList permissionOrigins() const;

    // ---- ui ----------------------------------------------------------------
    bool bookmarksBarVisible() const;            // default: true
    void setBookmarksBarVisible(bool visible);
    // Appearance: "system" (recommended, default), "dark", "light".
    // NOTE: Theme.cpp reads the SAME key directly at startup (before any
    // AppConfig instance exists) — keep the key in sync.
    QString uiTheme() const;                     // default: "system"
    void setUiTheme(const QString &theme);
    // Accent color key: "violet" (default), "blue", "teal", "rose",
    // "amber", "graphite".
    QString accentColor() const;
    void setAccentColor(const QString &key);
    // UI font scale in percent, 85..130 (100 = 9.5pt base). Applied live.
    int uiFontScale() const;
    void setUiFontScale(int percent);
    // Startup behavior: "newtab" (default) or "homepage".
    QString startBehavior() const;
    void setStartBehavior(const QString &mode);
    QByteArray windowGeometry() const;
    void setWindowGeometry(const QByteArray &geometry);

    // ---- New Tab customization --------------------------------------------
    // Background image (bundled "nor-*" id, imported "custom-*" id, or ""
    // for the flat theme color). Enabled=false also means flat color.
    bool newTabBackgroundEnabled() const;             // default: true
    void setNewTabBackgroundEnabled(bool enabled);
    QString newTabBackgroundId() const;               // default: "nor-mokka-tree"
    void setNewTabBackgroundId(const QString &id);
    // Real blur behind the glass surfaces (off -> higher-alpha fallback).
    bool newTabBlurEnabled() const;                   // default: true
    void setNewTabBlurEnabled(bool enabled);
    // Search-bar glass opacity, 30..90 (percent). Default: 48.
    int newTabSearchOpacity() const;
    void setNewTabSearchOpacity(int percent);
    bool newTabShowTopSites() const;                  // default: true
    void setNewTabShowTopSites(bool show);
    // Number of Top Sites cards on the New Tab page. Supported values are
    // 4, 6, 8, 10, 12, 16, 20 and 24 (default 12).
    int newTabTopSitesCount() const;
    void setNewTabTopSitesCount(int count);
    // Grid columns: 0 means automatic; otherwise 3..6.
    int newTabTopSitesColumns() const;
    void setNewTabTopSitesColumns(int columns);
    // Card size: 0 compact, 1 standard, 2 large.
    int newTabTopSitesCardSize() const;
    void setNewTabTopSitesCardSize(int size);
    bool newTabTopSitesShowNames() const;
    void setNewTabTopSitesShowNames(bool show);
    bool newTabTopSitesShowIcons() const;
    void setNewTabTopSitesShowIcons(bool show);
    bool newTabTopSitesHoverEffects() const;
    void setNewTabTopSitesHoverEffects(bool enabled);
    // When enabled, respect the persisted drag-and-drop order.
    bool newTabTopSitesManualOrder() const;
    void setNewTabTopSitesManualOrder(bool enabled);
    // Derive Most Visited shortcuts from browsing history (default: true).
    // When off, only pinned shortcuts appear — nothing is derived from
    // history at all.
    bool newTabTopSitesFromHistory() const;
    void setNewTabTopSitesFromHistory(bool fromHistory);
    // Background image fit: "cover" (default), "contain", "tile".
    QString newTabBackgroundFit() const;
    void setNewTabBackgroundFit(const QString &fit);
    // Background anchor for cover/contain: "center" (default), "top",
    // "bottom".
    QString newTabBackgroundPosition() const;
    void setNewTabBackgroundPosition(const QString &position);
    // Pick a fresh random background on every New Tab (default: false).
    bool newTabBackgroundRandomEach() const;
    void setNewTabBackgroundRandomEach(bool randomEach);
    // Reset every New Tab customization to the shipped defaults.
    void resetNewTabCustomization();

    // ---- Translation -------------------------------------------------------
    // Base URL of a LibreTranslate-compatible service ("" = not configured;
    // nothing is ever sent anywhere in that state). Plain HTTP is only
    // allowed for loopback hosts (locally self-hosted instances).
    QString translationEndpoint() const;
    void setTranslationEndpoint(const QString &url);
    // Optional API key for the configured service, stored only in the
    // local settings file. Never hardcoded, never sent anywhere else.
    QString translationApiKey() const;
    void setTranslationApiKey(const QString &key);
    // Preferred target language code ("" = follow the UI language).
    QString translationTargetLanguage() const;
    void setTranslationTargetLanguage(const QString &code);
    // Offer to translate pages that appear to be in another language
    // (default: false — an explicit click is always required before any
    // text leaves the device).
    bool translationOfferPages() const;
    void setTranslationOfferPages(bool offer);
    // Keep translation history (URL + language pair only, never page text).
    bool translationKeepHistory() const;
    void setTranslationKeepHistory(bool keep);
    // JSON array of {url, from, to, t} entries (see TranslationService).
    QString translationHistory() const;
    void setTranslationHistory(const QString &json);

    // ---- Toolbar customization ----------------------------------------------
    // Density: "compact", "comfortable" (default), "spacious".
    QString toolbarDensity() const;
    void setToolbarDensity(const QString &density);
    // Toolbar icon size in px: 16, 18 (default) or 22.
    int toolbarIconSize() const;
    void setToolbarIconSize(int size);
    // Address bar placement: "centered" (default, classic NØR) or "left".
    QString toolbarLayout() const;
    void setToolbarLayout(const QString &layout);
    // Optional trailing buttons, in user order, from {"home","star",
    // "downloads","translate"}; back/forward/reload/menu are always shown.
    QStringList toolbarButtons() const;
    void setToolbarButtons(const QStringList &buttons);
    // Address bar shape: "rounded" (default) or "pill".
    QString addressBarStyle() const;
    void setAddressBarStyle(const QString &style);

    void sync();
    QString filePath() const;

    // Restore every setting to its shipped default. Deliberately KEPT
    // (usability, not preference): the UI language, the window geometry,
    // per-site permissions, custom filter lists and the Safe Browsing
    // custom blocked domains + whitelist (user data). Everything
    // else — privacy, appearance, search, new tab, downloads — is reset.
    void resetToDefaults();

signals:
    // Emitted after any persisted change (emitted once per setter).
    void changed();
    // New Tab customization only (background, glass and Top-Sites grid).
    // Deliberately separate from changed(): those changes are applied live
    // by the New Tab page itself, so the window must NOT reload it; only
    // OTHER new-tab tabs need a refresh.
    void newTabCustomizationChanged();

private:
    void initDefaults();

    QSettings *m_settings = nullptr;
    bool m_ownsSettings = true;
};
