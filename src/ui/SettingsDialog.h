// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QDialog>
#include <QPointer>

#include <ui/UiContext.h>
class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QScrollArea;
class QSlider;
class QStackedWidget;
class QTableWidget;
class QVBoxLayout;

// The NØR Settings Center: a sidebar-driven settings page in the existing
// Qt Widgets chrome (no engine dependency — every control maps onto
// AppConfig, Theme or the ad-block/filter-list services).
//
// Sections: General / Appearance / Search / Privacy & Security /
// Permissions / Performance / Downloads / Languages / About.
//
// Built-in behaviors:
//  - search box filtering every registered settings row (jump + highlight);
//  - instant persistence through AppConfig (no OK/Cancel churn);
//  - "Restore defaults" (keeps language, window geometry, permissions and
//    custom filter lists — documented in the confirmation dialog);
//  - restart-required indicators: restart-scoped settings show a marker
//    next to the control AND a notice bar once they deviate from the
//    flags actually applied at process start (ChromiumFlags::appliedPolicy);
//  - per-site exceptions: ad-block allowlist, Data Saver, fingerprint
//    protection exemptions and the full per-site permission editor with
//    manual "Add site".
class SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SettingsDialog(const UiContext &services, QWidget *parent = nullptr);

signals:
    // Emitted when the user picks a new UI language.
    void languageSwitchRequested(const QString &code);
    // The "Clear browsing data…" button in Privacy & Security. The
    // window layer opens the shared ClearDataDialog (and wires its
    // engine-clear signals) — identical to the menu path.
    void clearDataRequested();

private slots:
    // ---- General ----
    void applyStartupBehavior(int index);
    void saveHomePage();
    void toggleBookmarksBar(bool on);

    // ---- Toolbar ----
    void applyToolbarDensity(int index);
    void applyToolbarIconSize(int index);
    void applyToolbarLayout(int index);
    void applyAddressBarStyle(int index);
    void onToolbarButtonChanged();
    void moveToolbarButtonUp();
    void moveToolbarButtonDown();

    // ---- Translation ----
    void saveTranslationEndpoint();
    void saveTranslationApiKey();
    void testTranslationService();
    void applyTranslationTarget(int index);
    void toggleTranslationOffer(bool on);
    void toggleTranslationHistory(bool on);
    void clearTranslationHistory();

    // ---- Appearance ----
    void applyTheme(int index);
    void applyAccent(int index);
    void applyFontScale(int index);
    void toggleNewTabBackground(bool on);
    void applyNewTabBackground(int index);
    void toggleNewTabBlur(bool on);
    void applyNewTabOpacity(int value);
    void toggleNewTabTopSites(bool show);
    void applyNewTabTopSitesCount(int index);
    void toggleNewTabTopSitesFromHistory(bool fromHistory);
    void applyNewTabTopSitesColumns(int index);
    void applyNewTabTopSitesCardSize(int index);
    void applyNewTabTopSitesSort(int index);
    void toggleNewTabTopSitesNames(bool show);
    void toggleNewTabTopSitesIcons(bool show);
    void toggleNewTabTopSitesHover(bool enabled);
    void resetNewTabCustomization();

    // ---- Search ----
    void addSearchEngine();
    void removeSearchEngine();
    void onEngineItemChanged();
    void onDefaultEngineChanged(int index);
    void toggleSuggestions(bool on);

    // ---- Privacy: tracking protection ----
    void toggleAdBlock(bool on);
    void addFilterListFile();
    void removeFilterListFile();
    void addListUrl();
    void removeListUrl();
    void toggleAutoUpdate(bool on);
    void addAllowlistHost();
    void removeAllowlistHost();

    // ---- Privacy: Safe Browsing (website-category blocking) ----
    void toggleSafeBrowsing(bool on);
    void toggleSbAdult(bool on);
    void toggleSbGambling(bool on);
    void toggleSbSportsBetting(bool on);
    void toggleSbAutoUpdate(bool on);
    void sbUpdateNow();
    void addSbCustomHost();
    void removeSbCustomHost();
    void addSbWhitelistHost();
    void removeSbWhitelistHost();
    void exportSbLists();
    void importSbLists();
    void resetSbStats();

    // ---- Privacy: cookies / signals ----
    void toggleBlock3pCookies(bool on);
    void toggleSessionOnlyCookies(bool on);
    void toggleDnt(bool on);
    void toggleGpc(bool on);
    void toggleSimplifiedUa(bool on);

    // ---- Privacy: fingerprinting ----
    void toggleCanvasFp(bool on);
    void toggleWebglFp(bool on);
    void toggleAudioFp(bool on);
    void toggleNavClampFp(bool on);
    void toggleWebrtcPublicIpOnly(bool on);
    void toggleDenyLocalFonts(bool on);
    void toggleFontWhitelist(bool on);
    void toggleDisableWebgl2(bool on);
    void toggleLetterboxing(bool on);
    void toggleSoftwareRendering(bool on);
    void toggleUtcTimezone(bool on);
    void addFpException();
    void removeFpException();

    // ---- Performance ----
    void toggleDataSaver(bool on);
    void toggleBlockImages(bool on);
    void toggleThirdPartyImages(bool on);
    void addDataSaverException();
    void removeDataSaverException();

    // ---- Downloads ----
    void saveDownloadsAsk(bool ask);
    void pickDownloadDirectory();

    // ---- Permissions ----
    void addPermissionOrigin();
    void onPermissionOriginSelected();
    void onPermissionComboChanged(int index);
    void removePermissionOrigin();
    void removeAllPermissions();

    // ---- Settings Center mechanics ----
    void onSearchChanged(const QString &text);
    void jumpToSearchResult(int row);
    void restoreDefaults();
    void updateRestartNotice();

private:
    void buildUi();
    QWidget *buildPageGeneral();
    QWidget *buildPageToolbar();
    QWidget *buildPageAppearance();
    QWidget *buildPageSearch();
    QWidget *buildPagePrivacy();
    QWidget *buildPagePermissions();
    QWidget *buildPagePerformance();
    QWidget *buildPageDownloads();
    QWidget *buildPageTranslation();
    QWidget *buildPageLanguages();
    QWidget *buildPageAbout();
    void loadValues();
    void refreshPrivacyStats();
    void refreshSafeBrowsingInfo();
    void refreshPermissions();
    void refreshPerformanceInfo();
    void refreshAboutInfo();
    void refreshTranslationInfo();
    void retranslateUi();
    void saveEngines();

    // Search registration + page helpers. Every row registers (section,
    // widget, keywords) so the search box can find and highlight it.
    QScrollArea *makeScrollPage(QWidget *page);
    QGroupBox *addGroup(QVBoxLayout *pageLayout, const QString &title);
    void addDescription(QVBoxLayout *layout, const QString &text);
    QWidget *addOptionRow(QVBoxLayout *layout, QCheckBox *check,
                          const QString &keywords, const QString &description = QString());
    QWidget *addLabeledRow(QVBoxLayout *layout, const QString &labelText, QWidget *control,
                           const QString &keywords, const QString &description = QString(),
                           QLabel **labelOut = nullptr);
    QWidget *addRestartRow(QVBoxLayout *layout, QCheckBox *check,
                           const QString &keywords, const QString &description = QString());
    QWidget *wrapEditRow(QLineEdit *edit, QPushButton *button);
    void highlightRow(QWidget *row);
    void setSectionPage(int index);

    UiContext m_services;

    // Structure.
    QLineEdit *m_searchEdit = nullptr;
    QListWidget *m_sectionList = nullptr;
    QStackedWidget *m_pages = nullptr;
    QListWidget *m_searchResults = nullptr; // lives on the results page
    QLabel *m_searchResultsLabel = nullptr;
    QLabel *m_restartNotice = nullptr;
    QPushButton *m_restoreButton = nullptr;

    // Registered rows for the settings search.
    struct SearchEntry
    {
        int page = -1;
        QPointer<QWidget> row;
        QString keywords;
    };
    QList<SearchEntry> m_searchEntries;
    QList<QPointer<QLabel>> m_restartBadges;
    QTimer *m_highlightTimer = nullptr;
    int m_currentSection = -1;

    // General.
    QComboBox *m_startupCombo = nullptr;
    QLineEdit *m_homeEdit = nullptr;
    QCheckBox *m_bookmarksBarCheck = nullptr;
    QLabel *m_startupLabel = nullptr;
    QLabel *m_homeLabel = nullptr;
    QGroupBox *m_startupGroup = nullptr;

    // Toolbar customization.
    QComboBox *m_tbDensityCombo = nullptr;
    QComboBox *m_tbIconCombo = nullptr;
    QComboBox *m_tbLayoutCombo = nullptr;
    QComboBox *m_tbAddressCombo = nullptr;
    QListWidget *m_tbButtonsWidget = nullptr;
    QLabel *m_tbDensityLabel = nullptr;
    QLabel *m_tbIconLabel = nullptr;
    QLabel *m_tbLayoutLabel = nullptr;
    QLabel *m_tbAddressLabel = nullptr;
    QLabel *m_tbButtonsLabel = nullptr;
    QGroupBox *m_tbDensityGroup = nullptr;
    QGroupBox *m_tbButtonsGroup = nullptr;
    QPushButton *m_tbUpButton = nullptr;
    QPushButton *m_tbDownButton = nullptr;

    // Translation.
    QLineEdit *m_trEndpointEdit = nullptr;
    QLineEdit *m_trKeyEdit = nullptr;
    QComboBox *m_trTargetCombo = nullptr;
    QCheckBox *m_trOfferCheck = nullptr;
    QCheckBox *m_trHistoryCheck = nullptr;
    QPushButton *m_trTestButton = nullptr;
    QPushButton *m_trClearButton = nullptr;
    QLabel *m_trStatus = nullptr;
    QLabel *m_trEndpointLabel = nullptr;
    QLabel *m_trKeyLabel = nullptr;
    QLabel *m_trTargetLabel = nullptr;
    QLabel *m_trHistoryCount = nullptr;
    QGroupBox *m_trServiceGroup = nullptr;
    QGroupBox *m_trPrefsGroup = nullptr;
    QGroupBox *m_trHistoryGroup = nullptr;

    // Appearance.
    QComboBox *m_themeCombo = nullptr;
    QComboBox *m_accentCombo = nullptr;
    QComboBox *m_fontScaleCombo = nullptr;
    QLabel *m_themeLabel = nullptr;
    QLabel *m_accentLabel = nullptr;
    QLabel *m_fontScaleLabel = nullptr;
    QGroupBox *m_themeGroup = nullptr;
    QGroupBox *m_newTabGroup = nullptr;
    QLabel *m_ntBackgroundLabel = nullptr;
    QCheckBox *m_ntBackgroundCheck = nullptr;
    QComboBox *m_ntBackgroundCombo = nullptr;
    QCheckBox *m_ntBlurCheck = nullptr;
    QSlider *m_ntOpacitySlider = nullptr;
    QLabel *m_ntOpacityValue = nullptr;
    QLabel *m_ntOpacitySliderLabel = nullptr;
    QCheckBox *m_ntTopSitesCheck = nullptr;
    QComboBox *m_ntCountCombo = nullptr;
    QLabel *m_ntCountLabel = nullptr;
    QCheckBox *m_ntFromHistoryCheck = nullptr;
    QComboBox *m_ntColumnsCombo = nullptr;
    QLabel *m_ntColumnsLabel = nullptr;
    QComboBox *m_ntCardSizeCombo = nullptr;
    QLabel *m_ntCardSizeLabel = nullptr;
    QComboBox *m_ntSortCombo = nullptr;
    QLabel *m_ntSortLabel = nullptr;
    QCheckBox *m_ntNamesCheck = nullptr;
    QCheckBox *m_ntIconsCheck = nullptr;
    QCheckBox *m_ntHoverCheck = nullptr;
    QPushButton *m_ntResetButton = nullptr;

    // Search.
    QTableWidget *m_enginesTable = nullptr;
    QComboBox *m_defaultEngineCombo = nullptr;
    QCheckBox *m_suggestionsCheck = nullptr;
    QLabel *m_defaultEngineLabel = nullptr;
    QGroupBox *m_searchGroup = nullptr;
    QPushButton *m_addEngineButton = nullptr;
    QPushButton *m_removeEngineButton = nullptr;

    // Privacy: tracking.
    QCheckBox *m_adBlockCheck = nullptr;
    QLabel *m_statsLabel = nullptr;
    QListWidget *m_filterListsWidget = nullptr;
    QListWidget *m_listUrlsWidget = nullptr;
    QLineEdit *m_listUrlEdit = nullptr;
    QCheckBox *m_autoUpdateCheck = nullptr;
    QPushButton *m_updateNowButton = nullptr;
    QListWidget *m_allowlistWidget = nullptr;
    QLineEdit *m_allowlistEdit = nullptr;
    QPushButton *m_clearDataButton = nullptr;
    QGroupBox *m_trackingGroup = nullptr;
    QGroupBox *m_cookieGroup = nullptr;
    QGroupBox *m_signalGroup = nullptr;
    QGroupBox *m_fpGroup = nullptr;
    QGroupBox *m_experimentalGroup = nullptr;
    QLabel *m_listUrlsLabel = nullptr;
    QLabel *m_localListsLabel = nullptr;
    QLabel *m_allowlistLabel = nullptr;
    QPushButton *m_listUrlAddButton = nullptr;
    QPushButton *m_listUrlRemoveButton = nullptr;
    QPushButton *m_listsAddButton = nullptr;
    QPushButton *m_listsRemoveButton = nullptr;
    QPushButton *m_allowAddButton = nullptr;
    QPushButton *m_allowRemoveButton = nullptr;

    // Privacy: Safe Browsing (website-category blocking).
    QGroupBox *m_sbGroup = nullptr;
    QCheckBox *m_sbEnabledCheck = nullptr;
    QCheckBox *m_sbAdultCheck = nullptr;
    QCheckBox *m_sbGamblingCheck = nullptr;
    QCheckBox *m_sbSportsBettingCheck = nullptr;
    QCheckBox *m_sbAutoUpdateCheck = nullptr;
    QPushButton *m_sbUpdateNowButton = nullptr;
    QLabel *m_sbStatusLabel = nullptr;
    QListWidget *m_sbCustomWidget = nullptr;
    QLineEdit *m_sbCustomEdit = nullptr;
    QPushButton *m_sbCustomAddButton = nullptr;
    QPushButton *m_sbCustomRemoveButton = nullptr;
    QPushButton *m_sbImportButton = nullptr;
    QPushButton *m_sbExportButton = nullptr;
    QLabel *m_sbCustomLabel = nullptr;
    QListWidget *m_sbWhitelistWidget = nullptr;
    QLineEdit *m_sbWhitelistEdit = nullptr;
    QPushButton *m_sbWhitelistAddButton = nullptr;
    QPushButton *m_sbWhitelistRemoveButton = nullptr;
    QLabel *m_sbWhitelistLabel = nullptr;
    QLabel *m_sbStatsLabel = nullptr;
    QPushButton *m_sbResetStatsButton = nullptr;

    // Privacy: cookies & signals.
    QCheckBox *m_3pCookiesCheck = nullptr;
    QCheckBox *m_sessionCookiesCheck = nullptr;
    QCheckBox *m_dntCheck = nullptr;
    QCheckBox *m_gpcCheck = nullptr;
    QCheckBox *m_simplifiedUaCheck = nullptr;

    // Privacy: fingerprinting.
    QCheckBox *m_canvasFpCheck = nullptr;
    QCheckBox *m_webglFpCheck = nullptr;
    QCheckBox *m_audioFpCheck = nullptr;
    QCheckBox *m_navClampFpCheck = nullptr;
    QCheckBox *m_webrtcCheck = nullptr;
    QCheckBox *m_denyLocalFontsCheck = nullptr;
    QCheckBox *m_fontWhitelistCheck = nullptr;
    QCheckBox *m_disableWebgl2Check = nullptr;
    QCheckBox *m_letterboxingCheck = nullptr;
    QCheckBox *m_softwareRenderingCheck = nullptr;
    QCheckBox *m_utcTimezoneCheck = nullptr;
    QListWidget *m_fpExceptionsWidget = nullptr;
    QLineEdit *m_fpExceptionEdit = nullptr;
    QLabel *m_hardeningHint = nullptr;
    QLabel *m_fpExceptionsLabel = nullptr;
    QPushButton *m_fpAddButton = nullptr;
    QPushButton *m_fpRemoveButton = nullptr;

    // Performance.
    QCheckBox *m_dataSaverCheck = nullptr;
    QCheckBox *m_blockImagesCheck = nullptr;
    QCheckBox *m_thirdPartyImagesCheck = nullptr;
    QListWidget *m_dsExceptionsWidget = nullptr;
    QLineEdit *m_dsExceptionEdit = nullptr;
    QLabel *m_engineInfoLabel = nullptr;
    QGroupBox *m_saverGroup = nullptr;
    QGroupBox *m_engineGroup = nullptr;
    QLabel *m_dsExceptionsLabel = nullptr;
    QPushButton *m_dsAddButton = nullptr;
    QPushButton *m_dsRemoveButton = nullptr;

    // Downloads.
    QLineEdit *m_downloadDirEdit = nullptr;
    QCheckBox *m_downloadAskCheck = nullptr;
    QLabel *m_downloadDirLabel = nullptr;
    QPushButton *m_downloadBrowseButton = nullptr;
    QGroupBox *m_downloadsGroup = nullptr;

    // Languages.
    QComboBox *m_languageCombo = nullptr;
    QLabel *m_languageHint = nullptr;
    QLabel *m_languageLabel = nullptr;
    QGroupBox *m_languageGroup = nullptr;

    // About.
    QLabel *m_aboutText = nullptr;

    // Permissions.
    QListWidget *m_permOriginsWidget = nullptr;
    QComboBox *m_permCombos[10] = {};
    QLabel *m_permEmptyLabel = nullptr;
    QLineEdit *m_permAddEdit = nullptr;
    QLabel *m_permNoteLabel = nullptr;
    QPushButton *m_permAddButton = nullptr;
    QPushButton *m_forgetSiteButton = nullptr;
    QPushButton *m_forgetAllButton = nullptr;
    QGroupBox *m_permSitesGroup = nullptr;

    bool m_loading = true;
    // NAV-01: the BuiltIn-engine "remote lists inactive" notice is shown
    // at most once per dialog session (see the updateFinished hookup in
    // the constructor).
    bool m_remoteListsNoticeShown = false;
};
