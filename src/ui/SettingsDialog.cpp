// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <ui/SettingsDialog.h>
#include <core/ChromiumFlags.h>
#include <ui/Theme.h>
#include <ui/IconProvider.h>

#include <adblock/AdBlockClient.h>
#include <core/AppConfig.h>
#include <core/BackgroundStore.h>
#include <ui/UiContext.h>
#include <adblock/FilterListManager.h>
#include <core/LanguageManager.h>
#include <core/SearchEngines.h>
#include <core/TranslationService.h>
#include <safebrowsing/DomainCategoryMatcher.h>
#include <safebrowsing/DomainListManager.h>
#include <safebrowsing/SafeBrowsingEngine.h>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QFileDialog>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QStyle>
#include <QSysInfo>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

using namespace std::chrono_literals;

namespace {
const char *kPermissionFeatures[10] = { "media-audio", "media-video", "media-audio-video",
                                        "desktop-video", "desktop-audio-video", "mouse-lock",
                                        "notifications", "geolocation", "clipboard",
                                        "local-fonts" };
const char *kPermissionNames[10] = { QT_TRANSLATE_NOOP("SettingsDialog", "Microphone"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Camera"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Camera and microphone"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Screen sharing"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Screen and audio sharing"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Mouse lock"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Notifications"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Location"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Clipboard"),
                                     QT_TRANSLATE_NOOP("SettingsDialog", "Local fonts") };

// Section pages in sidebar order (index == sidebar row == stacked page).
enum Section {
    SectionGeneral = 0,
    SectionAppearance,
    SectionToolbar,
    SectionSearch,
    SectionPrivacy,
    SectionPermissions,
    SectionPerformance,
    SectionDownloads,
    SectionTranslation,
    SectionLanguages,
    SectionAbout,
    SectionCount,
    SectionSearchResults = SectionCount // hidden pseudo-page
};

// Extracts "122.0.6261.171" from a Chromium User-Agent.
QString chromiumVersionFromUserAgent(const QString &ua)
{
    const int idx = ua.indexOf(QStringLiteral("Chrome/"));
    if (idx < 0)
        return QString();
    int end = idx + 7;
    while (end < ua.size() && ua.at(end) != QLatin1Char(' ')
           && ua.at(end) != QLatin1Char(';'))
        ++end;
    return ua.mid(idx + 7, end - idx - 7);
}
} // namespace

// ===========================================================================
// Construction / structure
// ===========================================================================

SettingsDialog::SettingsDialog(const UiContext &services, QWidget *parent)
    : QDialog(parent)
    , m_services(services)
{
    setModal(true);
    setMinimumSize(820, 560);
    resize(920, 640);
    buildUi();
    loadValues();
    m_loading = false;
    retranslateUi();
    updateRestartNotice();
    // Live Safe Browsing feedback while the dialog is open: list counts
    // and the last-update stamp arrive with the manager's updateFinished,
    // blocked-site counters with the engine's blockedCountChanged.
    if (m_services.safeBrowsingLists) {
        connect(m_services.safeBrowsingLists, &SafeBrowsing::DomainListManager::updateFinished,
                this, [this](int changed, int failed) {
                    refreshSafeBrowsingInfo();
                    if (m_sbUpdateNowButton)
                        m_sbUpdateNowButton->setEnabled(true);
                    if (failed > 0 && !m_services.safeBrowsingLists->warnings().isEmpty()) {
                        QMessageBox::warning(
                            this, tr("Safe Browsing"),
                            tr("Some category lists could not be updated. "
                               "The previous lists stay in use."));
                    }
                });
    }
    if (m_services.safeBrowsing) {
        connect(m_services.safeBrowsing, &SafeBrowsing::SafeBrowsingEngine::blockedCountChanged,
                this, [this](int) { refreshSafeBrowsingInfo(); });
    }
    // NAV-01: when the active engine cannot ingest remote filter lists
    // (the BuiltIn linear-scan engine), "Update now" and list-URL edits
    // deliberately download nothing — the notice says so instead of
    // silently implying EasyList is active. Same pattern as the Safe
    // Browsing update feedback above; shown once per dialog session
    // because the gate condition cannot change while the dialog is open.
    if (m_services.filterLists && m_services.adBlock) {
        connect(m_services.filterLists, &FilterListManager::updateFinished,
                this, [this](int changed, int failed) {
                    if (m_services.adBlock->engineCacheSupported())
                        return;
                    if (changed != 0 || failed != 0)
                        return;
                    if (m_services.filterLists->warnings().isEmpty())
                        return;
                    if (m_remoteListsNoticeShown)
                        return;
                    m_remoteListsNoticeShown = true;
                    QMessageBox::warning(
                        this, tr("Filter lists"),
                        tr("Remote filter lists are inactive: this build uses "
                           "the built-in ad-block engine, which supports only "
                           "the embedded starter list and local custom lists. "
                           "Build with the Rust ad-block engine to use "
                           "EasyList and EasyPrivacy downloads."));
                });
    }
}

void SettingsDialog::buildUi()
{
    setObjectName(QStringLiteral("settingsDialog"));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---- header: title + search ------------------------------------------
    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("settingsHeader"));
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(20, 14, 20, 14);
    auto *title = new QLabel(header);
    title->setObjectName(QStringLiteral("settingsTitle"));
    QFont titleFont = title->font();
    titleFont.setWeight(QFont::DemiBold);
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.2);
    title->setFont(titleFont);
    m_searchEdit = new QLineEdit(header);
    m_searchEdit->setObjectName(QStringLiteral("settingsSearch"));
    m_searchEdit->setClearButtonEnabled(true);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &SettingsDialog::onSearchChanged);
    headerLayout->addWidget(title, 0);
    headerLayout->addStretch(1);
    headerLayout->addWidget(m_searchEdit, 2);
    root->addWidget(header);

    // ---- body: sidebar + pages --------------------------------------------
    auto *body = new QWidget(this);
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);

    m_sectionList = new QListWidget(body);
    m_sectionList->setObjectName(QStringLiteral("settingsSidebar"));
    m_sectionList->setFixedWidth(196);
    m_sectionList->setIconSize(QSize(Theme::Metrics::IconSize, Theme::Metrics::IconSize));
    connect(m_sectionList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < SectionCount)
            m_pages->setCurrentIndex(row);
    });

    m_pages = new QStackedWidget(body);
    m_currentSection = SectionGeneral;
    m_pages->addWidget(buildPageGeneral());
    m_currentSection = SectionAppearance;
    m_pages->addWidget(buildPageAppearance());
    m_currentSection = SectionToolbar;
    m_pages->addWidget(buildPageToolbar());
    m_currentSection = SectionSearch;
    m_pages->addWidget(buildPageSearch());
    m_currentSection = SectionPrivacy;
    m_pages->addWidget(buildPagePrivacy());
    m_currentSection = SectionPermissions;
    m_pages->addWidget(buildPagePermissions());
    m_currentSection = SectionPerformance;
    m_pages->addWidget(buildPagePerformance());
    m_currentSection = SectionDownloads;
    m_pages->addWidget(buildPageDownloads());
    m_currentSection = SectionTranslation;
    m_pages->addWidget(buildPageTranslation());
    m_currentSection = SectionLanguages;
    m_pages->addWidget(buildPageLanguages());
    m_currentSection = SectionAbout;
    m_pages->addWidget(buildPageAbout());

    // Hidden search-results pseudo-page.
    {
        auto *resultsPage = new QWidget(m_pages);
        auto *layout = new QVBoxLayout(resultsPage);
        layout->setContentsMargins(20, 14, 20, 14);
        m_searchResultsLabel = new QLabel(resultsPage);
        m_searchResultsLabel->setObjectName(QStringLiteral("settingsDescription"));
        m_searchResults = new QListWidget(resultsPage);
        m_searchResults->setWordWrap(true);
        connect(m_searchResults, &QListWidget::itemClicked, this,
                [this](QListWidgetItem *item) {
                    if (item)
                        jumpToSearchResult(m_searchResults->row(item));
                });
        layout->addWidget(m_searchResultsLabel);
        layout->addWidget(m_searchResults, 1);
        m_pages->addWidget(resultsPage);
    }

    bodyLayout->addWidget(m_sectionList);
    bodyLayout->addWidget(m_pages, 1);
    root->addWidget(body, 1);

    // ---- footer: restore defaults / restart notice / close -----------------
    auto *footer = new QWidget(this);
    footer->setObjectName(QStringLiteral("settingsFooter"));
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(20, 10, 20, 10);
    m_restoreButton = new QPushButton(footer);
    m_restoreButton->setObjectName(QStringLiteral("settingsRestoreButton"));
    connect(m_restoreButton, &QPushButton::clicked, this, &SettingsDialog::restoreDefaults);
    m_restartNotice = new QLabel(footer);
    m_restartNotice->setObjectName(QStringLiteral("settingsRestartNotice"));
    m_restartNotice->setWordWrap(true);
    m_restartNotice->hide();
    auto *closeButton = new QPushButton(footer);
    closeButton->setObjectName(QStringLiteral("settingsCloseButton"));
    closeButton->setDefault(true);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
    footerLayout->addWidget(m_restoreButton, 0);
    footerLayout->addStretch(1);
    footerLayout->addWidget(m_restartNotice, 2);
    footerLayout->addStretch(1);
    footerLayout->addWidget(closeButton, 0);
    root->addWidget(footer);

    m_highlightTimer = new QTimer(this);
    m_highlightTimer->setSingleShot(true);
    connect(m_highlightTimer, &QTimer::timeout, this, [this]() {
        for (const SearchEntry &entry : m_searchEntries) {
            if (entry.row) {
                entry.row->setProperty("settingsHighlight", false);
                entry.row->style()->unpolish(entry.row);
                entry.row->style()->polish(entry.row);
            }
        }
    });

    m_sectionList->setCurrentRow(SectionGeneral);
}

// ---------------------------------------------------------------- helpers --

QScrollArea *SettingsDialog::makeScrollPage(QWidget *page)
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(page);
    return scroll;
}

QGroupBox *SettingsDialog::addGroup(QVBoxLayout *pageLayout, const QString &title)
{
    auto *group = new QGroupBox();
    auto *layout = new QVBoxLayout(group);
    layout->setSpacing(8);
    if (!title.isEmpty())
        group->setTitle(title);
    pageLayout->addWidget(group);
    return group;
}

void SettingsDialog::addDescription(QVBoxLayout *layout, const QString &text)
{
    auto *label = new QLabel(layout->parentWidget());
    label->setWordWrap(true);
    label->setObjectName(QStringLiteral("settingsDescription"));
    label->setText(text);
    label->setAlignment(Qt::AlignLeading | Qt::AlignLeft | Qt::AlignTop);
    layout->addWidget(label);
}

QWidget *SettingsDialog::addOptionRow(QVBoxLayout *layout, QCheckBox *check,
                                      const QString &keywords, const QString &description)
{
    auto *row = new QWidget(layout->parentWidget());
    row->setObjectName(QStringLiteral("settingsRow"));
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(0, 2, 0, 2);
    rowLayout->setSpacing(3);
    check->setParent(row);
    rowLayout->addWidget(check);
    if (!description.isEmpty()) {
        auto *desc = new QLabel(row);
        desc->setObjectName(QStringLiteral("settingsDescription"));
        desc->setWordWrap(true);
        desc->setText(description);
        desc->setAlignment(Qt::AlignLeading | Qt::AlignLeft | Qt::AlignTop);
        rowLayout->addWidget(desc);
    }
    layout->addWidget(row);

    SearchEntry entry;
    entry.page = m_currentSection;
    entry.row = row;
    entry.keywords = check->text() + QLatin1Char(' ') + description
                     + QLatin1Char(' ') + keywords;
    m_searchEntries.append(entry);
    return row;
}

QWidget *SettingsDialog::addLabeledRow(QVBoxLayout *layout, const QString &labelText,
                                       QWidget *control, const QString &keywords,
                                       const QString &description, QLabel **labelOut)
{
    auto *row = new QWidget(layout->parentWidget());
    row->setObjectName(QStringLiteral("settingsRow"));
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(0, 2, 0, 2);
    rowLayout->setSpacing(3);
    auto *top = new QWidget(row);
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(12);
    auto *label = new QLabel(top);
    label->setText(labelText);
    label->setWordWrap(true);
    topLayout->addWidget(label, 1);
    if (control) {
        control->setParent(top);
        topLayout->addWidget(control, 0, Qt::AlignRight);
    }
    rowLayout->addWidget(top);
    if (!description.isEmpty()) {
        auto *desc = new QLabel(row);
        desc->setObjectName(QStringLiteral("settingsDescription"));
        desc->setWordWrap(true);
        desc->setText(description);
        desc->setAlignment(Qt::AlignLeading | Qt::AlignLeft | Qt::AlignTop);
        rowLayout->addWidget(desc);
    }
    layout->addWidget(row);
    if (labelOut)
        *labelOut = label;

    SearchEntry entry;
    entry.page = m_currentSection;
    entry.row = row;
    entry.keywords = labelText + QLatin1Char(' ') + description
                     + QLatin1Char(' ') + keywords;
    m_searchEntries.append(entry);
    return row;
}

QWidget *SettingsDialog::addRestartRow(QVBoxLayout *layout, QCheckBox *check,
                                       const QString &keywords, const QString &description)
{
    auto *row = new QWidget(layout->parentWidget());
    row->setObjectName(QStringLiteral("settingsRow"));
    auto *rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(0, 2, 0, 2);
    rowLayout->setSpacing(3);
    auto *top = new QWidget(row);
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(8);
    check->setParent(top);
    auto *badge = new QLabel(top);
    badge->setObjectName(QStringLiteral("settingsRestartBadge"));
    m_restartBadges.append(badge);
    topLayout->addWidget(check, 1);
    topLayout->addWidget(badge, 0, Qt::AlignTop);
    rowLayout->addWidget(top);
    if (!description.isEmpty()) {
        auto *desc = new QLabel(row);
        desc->setObjectName(QStringLiteral("settingsDescription"));
        desc->setWordWrap(true);
        desc->setText(description);
        desc->setAlignment(Qt::AlignLeading | Qt::AlignLeft | Qt::AlignTop);
        rowLayout->addWidget(desc);
    }
    layout->addWidget(row);
    connect(check, &QCheckBox::toggled, this, &SettingsDialog::updateRestartNotice);

    SearchEntry entry;
    entry.page = m_currentSection;
    entry.row = row;
    entry.keywords = check->text() + QLatin1Char(' ') + description
                     + QLatin1Char(' ') + keywords + QStringLiteral(" restart");
    m_searchEntries.append(entry);
    return row;
}

void SettingsDialog::highlightRow(QWidget *row)
{
    if (!row)
        return;
    row->setProperty("settingsHighlight", true);
    row->style()->unpolish(row);
    row->style()->polish(row);
    // Walk up to the enclosing scroll area and bring the row into view.
    for (QWidget *w = row->parentWidget(); w; w = w->parentWidget()) {
        if (auto *scroll = qobject_cast<QScrollArea *>(w)) {
            scroll->ensureWidgetVisible(row, 12, 12);
            break;
        }
    }
    m_highlightTimer->start(2600);
}

QWidget *SettingsDialog::wrapEditRow(QLineEdit *edit, QPushButton *button)
{
    auto *row = new QWidget();
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    layout->addWidget(edit, 1);
    layout->addWidget(button);
    return row;
}

void SettingsDialog::setSectionPage(int index)
{
    if (index < 0 || index >= SectionCount)
        return;
    m_searchEdit->clear(); // leaving search mode restores the section list
    m_sectionList->setCurrentRow(index);
    m_pages->setCurrentIndex(index);
}
// ===========================================================================
// Pages
// ===========================================================================

QWidget *SettingsDialog::buildPageGeneral()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *startupGroup = addGroup(pageLayout, QString());
    auto *startupLayout = static_cast<QVBoxLayout *>(startupGroup->layout());
    m_startupGroup = startupGroup;
    m_startupCombo = new QComboBox();
    m_startupCombo->addItem(QString(), QStringLiteral("newtab"));
    m_startupCombo->addItem(QString(), QStringLiteral("homepage"));
    connect(m_startupCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyStartupBehavior);
    addLabeledRow(startupLayout, QString(), m_startupCombo,
                  QStringLiteral("startup launch open boot begin session restore"),
                  QString(), &m_startupLabel);
    m_homeEdit = new QLineEdit();
    m_homeEdit->setPlaceholderText(QStringLiteral("nor://newtab"));
    connect(m_homeEdit, &QLineEdit::editingFinished, this, &SettingsDialog::saveHomePage);
    addLabeledRow(startupLayout, QString(), m_homeEdit,
                  QStringLiteral("homepage start landing"),
                  QString(), &m_homeLabel);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageToolbar()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    // ---- density / layout / shape ----
    auto *densityGroup = addGroup(pageLayout, QString());
    auto *densityLayout = static_cast<QVBoxLayout *>(densityGroup->layout());
    m_tbDensityGroup = densityGroup;

    m_tbDensityCombo = new QComboBox();
    m_tbDensityCombo->addItem(QString(), QStringLiteral("compact"));
    m_tbDensityCombo->addItem(QString(), QStringLiteral("comfortable"));
    m_tbDensityCombo->addItem(QString(), QStringLiteral("spacious"));
    connect(m_tbDensityCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyToolbarDensity);
    addLabeledRow(densityLayout, QString(), m_tbDensityCombo,
                  QStringLiteral("toolbar density compact spacious comfortable spacing size"),
                  QString(), &m_tbDensityLabel);

    m_tbIconCombo = new QComboBox();
    m_tbIconCombo->addItem(QString(), 16);
    m_tbIconCombo->addItem(QString(), 18);
    m_tbIconCombo->addItem(QString(), 22);
    connect(m_tbIconCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyToolbarIconSize);
    addLabeledRow(densityLayout, QString(), m_tbIconCombo,
                  QStringLiteral("toolbar icons size small large buttons glyphs"),
                  QString(), &m_tbIconLabel);

    m_tbLayoutCombo = new QComboBox();
    m_tbLayoutCombo->addItem(QString(), QStringLiteral("centered"));
    m_tbLayoutCombo->addItem(QString(), QStringLiteral("left"));
    connect(m_tbLayoutCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyToolbarLayout);
    addLabeledRow(densityLayout, QString(), m_tbLayoutCombo,
                  QStringLiteral("address bar position center left aligned layout toolbar"),
                  QString(), &m_tbLayoutLabel);

    m_tbAddressCombo = new QComboBox();
    m_tbAddressCombo->addItem(QString(), QStringLiteral("rounded"));
    m_tbAddressCombo->addItem(QString(), QStringLiteral("pill"));
    connect(m_tbAddressCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyAddressBarStyle);
    addLabeledRow(densityLayout, QString(), m_tbAddressCombo,
                  QStringLiteral("address bar shape rounded pill appearance field omnibox"),
                  QString(), &m_tbAddressLabel);

    // Bookmarks bar visibility belongs with the other toolbar rows.
    m_bookmarksBarCheck = new QCheckBox();
    connect(m_bookmarksBarCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleBookmarksBar);
    addOptionRow(densityLayout, m_bookmarksBarCheck,
                 QStringLiteral("bookmarks favorites toolbar bar show"));

    // ---- buttons: visibility + order ----
    auto *buttonsGroup = addGroup(pageLayout, QString());
    auto *buttonsLayout = static_cast<QVBoxLayout *>(buttonsGroup->layout());
    m_tbButtonsGroup = buttonsGroup;
    m_tbButtonsLabel = new QLabel();
    m_tbButtonsLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_tbButtonsLabel->setWordWrap(true);
    buttonsLayout->addWidget(m_tbButtonsLabel);

    m_tbButtonsWidget = new QListWidget();
    m_tbButtonsWidget->setDragDropMode(QAbstractItemView::InternalMove);
    struct B { const char *key; }; const B buttons[] = {
        { "home" }, { "star" }, { "downloads" }, { "translate" } };
    for (const B &b : buttons) {
        auto *item = new QListWidgetItem(QString::fromLatin1(b.key));
        item->setData(Qt::UserRole, QString::fromLatin1(b.key));
        item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable
                       | Qt::ItemIsDragEnabled);
        item->setCheckState(Qt::Checked);
        m_tbButtonsWidget->addItem(item);
    }
    connect(m_tbButtonsWidget, &QListWidget::itemChanged, this,
            &SettingsDialog::onToolbarButtonChanged);
    connect(m_tbButtonsWidget, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (!item)
            return;
        item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
    });
    auto *orderRow = new QWidget();
    auto *orderLayout = new QHBoxLayout(orderRow);
    orderLayout->setContentsMargins(0, 0, 0, 0);
    orderLayout->setSpacing(8);
    m_tbUpButton = new QPushButton();
    m_tbDownButton = new QPushButton();
    connect(m_tbUpButton, &QPushButton::clicked, this, &SettingsDialog::moveToolbarButtonUp);
    connect(m_tbDownButton, &QPushButton::clicked, this, &SettingsDialog::moveToolbarButtonDown);
    orderLayout->addWidget(m_tbUpButton);
    orderLayout->addWidget(m_tbDownButton);
    orderLayout->addStretch(1);
    buttonsLayout->addWidget(m_tbButtonsWidget);
    buttonsLayout->addWidget(orderRow);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageAppearance()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *themeGroup = addGroup(pageLayout, QString());
    auto *themeLayout = static_cast<QVBoxLayout *>(themeGroup->layout());
    m_themeGroup = themeGroup;
    m_themeCombo = new QComboBox();
    m_themeCombo->addItem(QString(), QStringLiteral("system"));
    m_themeCombo->addItem(QString(), QStringLiteral("dark"));
    m_themeCombo->addItem(QString(), QStringLiteral("light"));
    connect(m_themeCombo, &QComboBox::currentIndexChanged, this, &SettingsDialog::applyTheme);
    addLabeledRow(themeLayout, QString(), m_themeCombo,
                  QStringLiteral("theme dark light color scheme appearance night"),
                  QString(), &m_themeLabel);

    m_accentCombo = new QComboBox();
    for (const Theme::AccentOption &option : Theme::accentOptions()) {
        QPixmap swatch(14, 14);
        swatch.fill(option.dark);
        QIcon icon(swatch);
        m_accentCombo->addItem(icon, option.name, option.key);
    }
    connect(m_accentCombo, &QComboBox::currentIndexChanged, this, &SettingsDialog::applyAccent);
    addLabeledRow(themeLayout, QString(), m_accentCombo,
                  QStringLiteral("accent color violet blue teal rose amber highlight"),
                  QString(), &m_accentLabel);

    m_fontScaleCombo = new QComboBox();
    m_fontScaleCombo->addItem(QString(), 85);
    m_fontScaleCombo->addItem(QString(), 100);
    m_fontScaleCombo->addItem(QString(), 115);
    m_fontScaleCombo->addItem(QString(), 130);
    connect(m_fontScaleCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyFontScale);
    addLabeledRow(themeLayout, QString(), m_fontScaleCombo,
                  QStringLiteral("font size text scale zoom accessibility bigger smaller"),
                  QString(), &m_fontScaleLabel);

    auto *newTabGroup = addGroup(pageLayout, QString());
    auto *newTabLayout = static_cast<QVBoxLayout *>(newTabGroup->layout());
    m_newTabGroup = newTabGroup;
    m_ntBackgroundCheck = new QCheckBox();
    connect(m_ntBackgroundCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleNewTabBackground);
    addOptionRow(newTabLayout, m_ntBackgroundCheck,
                 QStringLiteral("new tab background wallpaper image photo"),
                 QString());
    m_ntBackgroundCombo = new QComboBox();
    if (m_services.backgrounds) {
        for (const BackgroundStore::Entry &info : m_services.backgrounds->entries()) {
            if (info.bundled)
                m_ntBackgroundCombo->addItem(info.name, info.id);
        }
    }
    connect(m_ntBackgroundCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyNewTabBackground);
    addLabeledRow(newTabLayout, QString(), m_ntBackgroundCombo,
                  QStringLiteral("new tab background wallpaper choose gallery"),
                  QString(), &m_ntBackgroundLabel);
    m_ntBlurCheck = new QCheckBox();
    connect(m_ntBlurCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleNewTabBlur);
    addOptionRow(newTabLayout, m_ntBlurCheck,
                 QStringLiteral("new tab blur glass transparency effect"),
                 QString());
    auto *opacityRow = new QWidget();
    auto *opacityLayout = new QVBoxLayout(opacityRow);
    opacityLayout->setContentsMargins(0, 2, 0, 2);
    opacityLayout->setSpacing(3);
    auto *opacityTop = new QWidget(opacityRow);
    auto *opacityTopLayout = new QHBoxLayout(opacityTop);
    opacityTopLayout->setContentsMargins(0, 0, 0, 0);
    auto *opacityLabel = new QLabel(opacityTop);
    m_ntOpacityValue = new QLabel(opacityTop);
    opacityTopLayout->addWidget(opacityLabel, 1);
    opacityTopLayout->addWidget(m_ntOpacityValue, 0, Qt::AlignRight);
    m_ntOpacitySlider = new QSlider(Qt::Horizontal, opacityRow);
    m_ntOpacitySlider->setRange(30, 90);
    connect(m_ntOpacitySlider, &QSlider::valueChanged, this,
            &SettingsDialog::applyNewTabOpacity);
    opacityLayout->addWidget(opacityTop);
    opacityLayout->addWidget(m_ntOpacitySlider);
    newTabLayout->addWidget(opacityRow);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = opacityRow;
        entry.keywords = QStringLiteral("new tab search opacity glass transparency slider");
        m_searchEntries.append(entry);
    }
    m_ntOpacitySliderLabel = opacityLabel;

    m_ntTopSitesCheck = new QCheckBox();
    connect(m_ntTopSitesCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleNewTabTopSites);
    addOptionRow(newTabLayout, m_ntTopSitesCheck,
                 QStringLiteral("new tab top sites frequently visited shortcuts tiles"),
                 QString());

    // Top Sites grid preferences. These are kept in AppConfig; website
    // entries and the user's drag order remain in TopSitesStore.
    m_ntCountCombo = new QComboBox();
    m_ntCountCombo->setObjectName(QStringLiteral("newTabTopSitesCount"));
    for (int count : { 4, 6, 8, 10, 12, 16, 20, 24 })
        m_ntCountCombo->addItem(QString::number(count), count);
    connect(m_ntCountCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyNewTabTopSitesCount);
    addLabeledRow(newTabLayout, QString(), m_ntCountCombo,
                  QStringLiteral("new tab shortcuts count number layout most visited grid"),
                  QString(), &m_ntCountLabel);
    m_ntFromHistoryCheck = new QCheckBox();
    connect(m_ntFromHistoryCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleNewTabTopSitesFromHistory);
    addOptionRow(newTabLayout, m_ntFromHistoryCheck,
                 QStringLiteral("new tab automatically add recently visited websites history"),
                 QString());

    m_ntColumnsCombo = new QComboBox();
    m_ntColumnsCombo->setObjectName(QStringLiteral("newTabTopSitesColumns"));
    m_ntColumnsCombo->addItem(QString(), 0);
    for (int columns : { 3, 4, 5, 6 })
        m_ntColumnsCombo->addItem(QString::number(columns), columns);
    connect(m_ntColumnsCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyNewTabTopSitesColumns);
    addLabeledRow(newTabLayout, QString(), m_ntColumnsCombo,
                  QStringLiteral("new tab top sites grid columns automatic 3 4 5 6"),
                  QString(), &m_ntColumnsLabel);

    m_ntCardSizeCombo = new QComboBox();
    m_ntCardSizeCombo->setObjectName(QStringLiteral("newTabTopSitesCardSize"));
    m_ntCardSizeCombo->addItem(QString(), 0);
    m_ntCardSizeCombo->addItem(QString(), 1);
    m_ntCardSizeCombo->addItem(QString(), 2);
    connect(m_ntCardSizeCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyNewTabTopSitesCardSize);
    addLabeledRow(newTabLayout, QString(), m_ntCardSizeCombo,
                  QStringLiteral("new tab top sites card size compact standard large"),
                  QString(), &m_ntCardSizeLabel);

    m_ntSortCombo = new QComboBox();
    m_ntSortCombo->setObjectName(QStringLiteral("newTabTopSitesSort"));
    m_ntSortCombo->addItem(QString(), false);
    m_ntSortCombo->addItem(QString(), true);
    connect(m_ntSortCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyNewTabTopSitesSort);
    addLabeledRow(newTabLayout, QString(), m_ntSortCombo,
                  QStringLiteral("new tab top sites sorting automatic most visited manual drag order"),
                  QString(), &m_ntSortLabel);

    m_ntNamesCheck = new QCheckBox();
    m_ntNamesCheck->setObjectName(QStringLiteral("newTabTopSitesShowNames"));
    connect(m_ntNamesCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleNewTabTopSitesNames);
    addOptionRow(newTabLayout, m_ntNamesCheck,
                 QStringLiteral("new tab top sites show website names labels"), QString());

    m_ntIconsCheck = new QCheckBox();
    m_ntIconsCheck->setObjectName(QStringLiteral("newTabTopSitesShowIcons"));
    connect(m_ntIconsCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleNewTabTopSitesIcons);
    addOptionRow(newTabLayout, m_ntIconsCheck,
                 QStringLiteral("new tab top sites show website icons favicons"), QString());

    m_ntHoverCheck = new QCheckBox();
    m_ntHoverCheck->setObjectName(QStringLiteral("newTabTopSitesHoverEffects"));
    connect(m_ntHoverCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleNewTabTopSitesHover);
    addOptionRow(newTabLayout, m_ntHoverCheck,
                 QStringLiteral("new tab top sites hover effects"), QString());

    m_ntResetButton = new QPushButton();
    connect(m_ntResetButton, &QPushButton::clicked, this,
            &SettingsDialog::resetNewTabCustomization);
    auto *resetRow = new QWidget();
    auto *resetLayout = new QHBoxLayout(resetRow);
    resetLayout->setContentsMargins(0, 4, 0, 0);
    resetLayout->addWidget(m_ntResetButton);
    resetLayout->addStretch(1);
    newTabLayout->addWidget(resetRow);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageSearch()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *engineGroup = addGroup(pageLayout, QString());
    auto *engineLayout = static_cast<QVBoxLayout *>(engineGroup->layout());
    m_searchGroup = engineGroup;
    m_defaultEngineCombo = new QComboBox();
    connect(m_defaultEngineCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::onDefaultEngineChanged);
    addLabeledRow(engineLayout, QString(), m_defaultEngineCombo,
                  QStringLiteral("search engine default google bing duckduckgo"),
                  QString(), &m_defaultEngineLabel);
    m_suggestionsCheck = new QCheckBox();
    connect(m_suggestionsCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleSuggestions);
    addOptionRow(engineLayout, m_suggestionsCheck,
                 QStringLiteral("suggest suggestions autocomplete address bar history bookmarks"),
                 QString());

    m_enginesTable = new QTableWidget();
    m_enginesTable->setColumnCount(2);
    m_enginesTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_enginesTable->verticalHeader()->setVisible(false);
    connect(m_enginesTable, &QTableWidget::cellChanged, this,
            &SettingsDialog::onEngineItemChanged);
    engineLayout->addWidget(m_enginesTable);

    auto *buttons = new QWidget();
    auto *buttonsLayout = new QHBoxLayout(buttons);
    buttonsLayout->setContentsMargins(0, 0, 0, 0);
    auto *addEngine = new QPushButton();
    auto *removeEngine = new QPushButton();
    connect(addEngine, &QPushButton::clicked, this, &SettingsDialog::addSearchEngine);
    connect(removeEngine, &QPushButton::clicked, this, &SettingsDialog::removeSearchEngine);
    m_addEngineButton = addEngine;
    m_removeEngineButton = removeEngine;
    buttonsLayout->addWidget(addEngine);
    buttonsLayout->addWidget(removeEngine);
    buttonsLayout->addStretch(1);
    engineLayout->addWidget(buttons);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPagePrivacy()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    // ---- tracking protection ----------------------------------------------
    auto *blockGroup = addGroup(pageLayout, QString());
    auto *blockLayout = static_cast<QVBoxLayout *>(blockGroup->layout());
    m_trackingGroup = blockGroup;
    m_adBlockCheck = new QCheckBox();
    connect(m_adBlockCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleAdBlock);
    addOptionRow(blockLayout, m_adBlockCheck,
                 QStringLiteral("block ads trackers adblock easylist easyprivacy"),
                 QString());
    m_statsLabel = new QLabel();
    m_statsLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_statsLabel->setWordWrap(true);
    blockLayout->addWidget(m_statsLabel);

    m_listUrlsWidget = new QListWidget();
    m_listUrlsWidget->setMaximumHeight(84);
    m_listUrlEdit = new QLineEdit();
    auto *urlAdd = new QPushButton();
    auto *urlRemove = new QPushButton();
    connect(urlAdd, &QPushButton::clicked, this, &SettingsDialog::addListUrl);
    connect(urlRemove, &QPushButton::clicked, this, &SettingsDialog::removeListUrl);
    m_listUrlAddButton = urlAdd;
    m_listUrlRemoveButton = urlRemove;
    auto *urlRow = wrapEditRow(m_listUrlEdit, urlAdd);
    auto *urlsBlock = new QWidget();
    auto *urlsLayout = new QVBoxLayout(urlsBlock);
    urlsLayout->setContentsMargins(0, 0, 0, 0);
    urlsLayout->setSpacing(4);
    m_listUrlsLabel = new QLabel(urlsBlock);
    m_listUrlsLabel->setObjectName(QStringLiteral("settingsDescription"));
    urlsLayout->addWidget(m_listUrlsLabel);
    urlsLayout->addWidget(m_listUrlsWidget);
    urlsLayout->addWidget(urlRow);
    urlsLayout->addWidget(urlRemove);
    blockLayout->addWidget(urlsBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = urlsBlock;
        entry.keywords = QStringLiteral("filter list sources urls easylist easyprivacy download update");
        m_searchEntries.append(entry);
    }

    m_autoUpdateCheck = new QCheckBox();
    connect(m_autoUpdateCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleAutoUpdate);
    addOptionRow(blockLayout, m_autoUpdateCheck,
                 QStringLiteral("filter lists update automatically download"),
                 QString());
    auto *updateRow = new QWidget();
    auto *updateLayout = new QHBoxLayout(updateRow);
    updateLayout->setContentsMargins(0, 0, 0, 0);
    m_updateNowButton = new QPushButton();
    connect(m_updateNowButton, &QPushButton::clicked, this, [this]() {
        m_services.filterLists->updateNow();
        m_updateNowButton->setEnabled(false);
        QTimer::singleShot(3000, this, [this]() {
            refreshPrivacyStats();
            m_updateNowButton->setEnabled(true);
            retranslateUi();
        });
    });
    updateLayout->addWidget(m_updateNowButton);
    updateLayout->addStretch(1);
    blockLayout->addWidget(updateRow);

    m_filterListsWidget = new QListWidget();
    m_filterListsWidget->setMaximumHeight(84);
    auto *listAdd = new QPushButton();
    auto *listRemove = new QPushButton();
    connect(listAdd, &QPushButton::clicked, this, &SettingsDialog::addFilterListFile);
    connect(listRemove, &QPushButton::clicked, this, &SettingsDialog::removeFilterListFile);
    m_listsAddButton = listAdd;
    m_listsRemoveButton = listRemove;
    auto *listsBlock = new QWidget();
    auto *listsLayout = new QVBoxLayout(listsBlock);
    listsLayout->setContentsMargins(0, 0, 0, 0);
    listsLayout->setSpacing(4);
    m_localListsLabel = new QLabel(listsBlock);
    m_localListsLabel->setObjectName(QStringLiteral("settingsDescription"));
    listsLayout->addWidget(m_localListsLabel);
    listsLayout->addWidget(m_filterListsWidget);
    listsLayout->addWidget(listAdd);
    listsLayout->addWidget(listRemove);
    blockLayout->addWidget(listsBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = listsBlock;
        entry.keywords = QStringLiteral("additional filter lists local files custom");
        m_searchEntries.append(entry);
    }

    m_allowlistWidget = new QListWidget();
    m_allowlistWidget->setMaximumHeight(76);
    m_allowlistEdit = new QLineEdit();
    auto *allowAdd = new QPushButton();
    auto *allowRemove = new QPushButton();
    connect(allowAdd, &QPushButton::clicked, this, &SettingsDialog::addAllowlistHost);
    connect(allowRemove, &QPushButton::clicked, this, &SettingsDialog::removeAllowlistHost);
    m_allowAddButton = allowAdd;
    m_allowRemoveButton = allowRemove;
    auto *allowRow = wrapEditRow(m_allowlistEdit, allowAdd);
    auto *allowBlock = new QWidget();
    auto *allowLayout = new QVBoxLayout(allowBlock);
    allowLayout->setContentsMargins(0, 0, 0, 0);
    allowLayout->setSpacing(4);
    m_allowlistLabel = new QLabel(allowBlock);
    m_allowlistLabel->setObjectName(QStringLiteral("settingsDescription"));
    allowLayout->addWidget(m_allowlistLabel);
    allowLayout->addWidget(m_allowlistWidget);
    allowLayout->addWidget(allowRow);
    allowLayout->addWidget(allowRemove);
    blockLayout->addWidget(allowBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = allowBlock;
        entry.keywords = QStringLiteral("exempt allowlist whitelist sites trusted unblocked");
        m_searchEntries.append(entry);
    }

    // ---- Safe Browsing (website-category blocking) ---------------------------
    auto *sbGroup = addGroup(pageLayout, QString());
    auto *sbLayout = static_cast<QVBoxLayout *>(sbGroup->layout());
    m_sbGroup = sbGroup;
    m_sbEnabledCheck = new QCheckBox();
    connect(m_sbEnabledCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleSafeBrowsing);
    addOptionRow(sbLayout, m_sbEnabledCheck,
                 QStringLiteral("safe browsing categories adult gambling betting block websites parental"),
                 QString());
    m_sbAdultCheck = new QCheckBox();
    connect(m_sbAdultCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleSbAdult);
    addOptionRow(sbLayout, m_sbAdultCheck,
                 QStringLiteral("adult content porn explicit sites categories"), QString());
    m_sbGamblingCheck = new QCheckBox();
    connect(m_sbGamblingCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleSbGambling);
    addOptionRow(sbLayout, m_sbGamblingCheck,
                 QStringLiteral("gambling casino poker betting categories"), QString());
    m_sbSportsBettingCheck = new QCheckBox();
    connect(m_sbSportsBettingCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleSbSportsBetting);
    addOptionRow(sbLayout, m_sbSportsBettingCheck,
                 QStringLiteral("sports betting bookmaker odds wager categories"), QString());

    m_sbAutoUpdateCheck = new QCheckBox();
    connect(m_sbAutoUpdateCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleSbAutoUpdate);
    addOptionRow(sbLayout, m_sbAutoUpdateCheck,
                 QStringLiteral("safe browsing lists update automatically download categories"),
                 QString());
    m_sbUpdateNowButton = new QPushButton();
    connect(m_sbUpdateNowButton, &QPushButton::clicked, this, &SettingsDialog::sbUpdateNow);
    m_sbStatusLabel = new QLabel();
    m_sbStatusLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_sbStatusLabel->setWordWrap(true);
    auto *sbUpdateRow = new QWidget();
    auto *sbUpdateLayout = new QHBoxLayout(sbUpdateRow);
    sbUpdateLayout->setContentsMargins(0, 0, 0, 0);
    sbUpdateLayout->setSpacing(8);
    sbUpdateLayout->addWidget(m_sbUpdateNowButton);
    sbUpdateLayout->addWidget(m_sbStatusLabel, 1);
    sbLayout->addWidget(sbUpdateRow);

    m_sbCustomWidget = new QListWidget();
    m_sbCustomWidget->setMaximumHeight(76);
    m_sbCustomEdit = new QLineEdit();
    m_sbCustomAddButton = new QPushButton();
    m_sbCustomRemoveButton = new QPushButton();
    connect(m_sbCustomAddButton, &QPushButton::clicked, this, &SettingsDialog::addSbCustomHost);
    connect(m_sbCustomRemoveButton, &QPushButton::clicked, this,
            &SettingsDialog::removeSbCustomHost);
    auto *sbCustomRow = wrapEditRow(m_sbCustomEdit, m_sbCustomAddButton);
    auto *sbCustomBlock = new QWidget();
    auto *sbCustomLayout = new QVBoxLayout(sbCustomBlock);
    sbCustomLayout->setContentsMargins(0, 0, 0, 0);
    sbCustomLayout->setSpacing(4);
    m_sbCustomLabel = new QLabel(sbCustomBlock);
    m_sbCustomLabel->setObjectName(QStringLiteral("settingsDescription"));
    sbCustomLayout->addWidget(m_sbCustomLabel);
    sbCustomLayout->addWidget(m_sbCustomWidget);
    sbCustomLayout->addWidget(sbCustomRow);
    sbCustomLayout->addWidget(m_sbCustomRemoveButton);
    sbLayout->addWidget(sbCustomBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = sbCustomBlock;
        entry.keywords = QStringLiteral("custom blocked domains own rules safe browsing blacklist");
        m_searchEntries.append(entry);
    }

    m_sbWhitelistWidget = new QListWidget();
    m_sbWhitelistWidget->setMaximumHeight(76);
    m_sbWhitelistEdit = new QLineEdit();
    m_sbWhitelistAddButton = new QPushButton();
    m_sbWhitelistRemoveButton = new QPushButton();
    connect(m_sbWhitelistAddButton, &QPushButton::clicked, this,
            &SettingsDialog::addSbWhitelistHost);
    connect(m_sbWhitelistRemoveButton, &QPushButton::clicked, this,
            &SettingsDialog::removeSbWhitelistHost);
    auto *sbAllowRow = wrapEditRow(m_sbWhitelistEdit, m_sbWhitelistAddButton);
    auto *sbWhitelistBlock = new QWidget();
    auto *sbWhitelistLayout = new QVBoxLayout(sbWhitelistBlock);
    sbWhitelistLayout->setContentsMargins(0, 0, 0, 0);
    sbWhitelistLayout->setSpacing(4);
    m_sbWhitelistLabel = new QLabel(sbWhitelistBlock);
    m_sbWhitelistLabel->setObjectName(QStringLiteral("settingsDescription"));
    sbWhitelistLayout->addWidget(m_sbWhitelistLabel);
    sbWhitelistLayout->addWidget(m_sbWhitelistWidget);
    sbWhitelistLayout->addWidget(sbAllowRow);
    sbWhitelistLayout->addWidget(m_sbWhitelistRemoveButton);
    sbLayout->addWidget(sbWhitelistBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = sbWhitelistBlock;
        entry.keywords = QStringLiteral("safe browsing whitelist exempt allowed always trust");
        m_searchEntries.append(entry);
    }

    // Import/export of the two user-managed host lists, and the aggregate
    // blocked-site counters (counts only — nothing site-specific is ever
    // stored or exported).
    m_sbImportButton = new QPushButton();
    m_sbExportButton = new QPushButton();
    connect(m_sbImportButton, &QPushButton::clicked, this, &SettingsDialog::importSbLists);
    connect(m_sbExportButton, &QPushButton::clicked, this, &SettingsDialog::exportSbLists);
    m_sbStatsLabel = new QLabel();
    m_sbStatsLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_sbStatsLabel->setWordWrap(true);
    m_sbResetStatsButton = new QPushButton();
    connect(m_sbResetStatsButton, &QPushButton::clicked, this, &SettingsDialog::resetSbStats);
    auto *sbIoRow = new QWidget();
    auto *sbIoLayout = new QHBoxLayout(sbIoRow);
    sbIoLayout->setContentsMargins(0, 4, 0, 0);
    sbIoLayout->setSpacing(8);
    sbIoLayout->addWidget(m_sbImportButton);
    sbIoLayout->addWidget(m_sbExportButton);
    sbIoLayout->addStretch(1);
    sbIoLayout->addWidget(m_sbResetStatsButton);
    sbLayout->addWidget(sbIoRow);
    sbLayout->addWidget(m_sbStatsLabel);

    // ---- cookies & site data ------------------------------------------------
    auto *cookieGroup = addGroup(pageLayout, QString());
    auto *cookieLayout = static_cast<QVBoxLayout *>(cookieGroup->layout());
    m_cookieGroup = cookieGroup;
    m_3pCookiesCheck = new QCheckBox();
    connect(m_3pCookiesCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleBlock3pCookies);
    addOptionRow(cookieLayout, m_3pCookiesCheck,
                 QStringLiteral("cookies third party tracking block"),
                 QString());
    m_sessionCookiesCheck = new QCheckBox();
    connect(m_sessionCookiesCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleSessionOnlyCookies);
    addOptionRow(cookieLayout, m_sessionCookiesCheck,
                 QStringLiteral("cookies session only until close logout"),
                 QString());
    m_clearDataButton = new QPushButton();
    // The engine-level clear operations live behind the window layer:
    // this dialog only *requests* them (see clearDataRequested) and the
    // window opens the very same Clear browsing data dialog as the menu.
    connect(m_clearDataButton, &QPushButton::clicked, this,
            &SettingsDialog::clearDataRequested);
    auto *clearRow = new QWidget();
    auto *clearLayout = new QHBoxLayout(clearRow);
    clearLayout->setContentsMargins(0, 4, 0, 0);
    clearLayout->addWidget(m_clearDataButton);
    clearLayout->addStretch(1);
    cookieLayout->addWidget(clearRow);

    // ---- signals -------------------------------------------------------------
    auto *signalGroup = addGroup(pageLayout, QString());
    auto *signalLayout = static_cast<QVBoxLayout *>(signalGroup->layout());
    m_signalGroup = signalGroup;
    m_dntCheck = new QCheckBox();
    connect(m_dntCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleDnt);
    addOptionRow(signalLayout, m_dntCheck,
                 QStringLiteral("do not track dnt signal header"),
                 QString());
    m_gpcCheck = new QCheckBox();
    connect(m_gpcCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleGpc);
    addOptionRow(signalLayout, m_gpcCheck,
                 QStringLiteral("global privacy control gpc sec-gpc signal"),
                 QString());
    m_simplifiedUaCheck = new QCheckBox();
    connect(m_simplifiedUaCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleSimplifiedUa);
    addOptionRow(signalLayout, m_simplifiedUaCheck,
                 QStringLiteral("user agent ua chrome qtwebengine unify standard"),
                 QString());

    // ---- fingerprinting --------------------------------------------------------
    auto *fpGroup = addGroup(pageLayout, QString());
    auto *fpLayout = static_cast<QVBoxLayout *>(fpGroup->layout());
    m_fpGroup = fpGroup;
    m_canvasFpCheck = new QCheckBox();
    connect(m_canvasFpCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleCanvasFp);
    addOptionRow(fpLayout, m_canvasFpCheck,
                 QStringLiteral("canvas fingerprint noise toDataURL getImageData drawing"),
                 QString());
    m_webglFpCheck = new QCheckBox();
    connect(m_webglFpCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleWebglFp);
    addOptionRow(fpLayout, m_webglFpCheck,
                 QStringLiteral("webgl gpu graphics adapter vendor renderer mask"),
                 QString());
    m_audioFpCheck = new QCheckBox();
    connect(m_audioFpCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleAudioFp);
    addOptionRow(fpLayout, m_audioFpCheck,
                 QStringLiteral("audio audiocontext webaudio fingerprint sound"),
                 QString());
    m_navClampFpCheck = new QCheckBox();
    connect(m_navClampFpCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleNavClampFp);
    addOptionRow(fpLayout, m_navClampFpCheck,
                 QStringLiteral("hardware concurrency cpu cores memory ram deviceMemory navigator"),
                 QString());
    m_denyLocalFontsCheck = new QCheckBox();
    connect(m_denyLocalFontsCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleDenyLocalFonts);
    addOptionRow(fpLayout, m_denyLocalFontsCheck,
                 QStringLiteral("local fonts queryLocalFonts enumeration permission deny"),
                 QString());

    if (ChromiumFlags::fontWhitelistSupported()) {
        m_fontWhitelistCheck = new QCheckBox();
        connect(m_fontWhitelistCheck, &QCheckBox::toggled, this,
                &SettingsDialog::toggleFontWhitelist);
        addRestartRow(fpLayout, m_fontWhitelistCheck,
                      QStringLiteral("fonts whitelist system fontconfig installed"),
                      QString());
    }

    m_webrtcCheck = new QCheckBox();
    connect(m_webrtcCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleWebrtcPublicIpOnly);
    addRestartRow(fpLayout, m_webrtcCheck,
                  QStringLiteral("webrtc ip handling local interface leak"),
                  QString());

    m_disableWebgl2Check = new QCheckBox();
    connect(m_disableWebgl2Check, &QCheckBox::toggled, this, &SettingsDialog::toggleDisableWebgl2);
    addRestartRow(fpLayout, m_disableWebgl2Check,
                  QStringLiteral("webgl2 disable reduce surface strict"),
                  QString());

    // ---- experimental -----------------------------------------------------------
    auto *expGroup = addGroup(pageLayout, QString());
    auto *expLayout = static_cast<QVBoxLayout *>(expGroup->layout());
    m_experimentalGroup = expGroup;
    m_letterboxingCheck = new QCheckBox();
    connect(m_letterboxingCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleLetterboxing);
    addOptionRow(expLayout, m_letterboxingCheck,
                 QStringLiteral("letterboxing margins viewport 200x100 experiment"),
                 QString());
    if (ChromiumFlags::utcTimezoneSupported()) {
        m_utcTimezoneCheck = new QCheckBox();
        connect(m_utcTimezoneCheck, &QCheckBox::toggled, this,
                &SettingsDialog::toggleUtcTimezone);
        addRestartRow(expLayout, m_utcTimezoneCheck,
                      QStringLiteral("timezone utc clock time experiment"),
                      QString());
    }
    m_softwareRenderingCheck = new QCheckBox();
    connect(m_softwareRenderingCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleSoftwareRendering);
    addRestartRow(expLayout, m_softwareRenderingCheck,
                  QStringLiteral("software rendering gpu disable swiftshader experiment"),
                  QString());

    // ---- fingerprint per-site exceptions -----------------------------------------
    m_fpExceptionsWidget = new QListWidget();
    m_fpExceptionsWidget->setMaximumHeight(76);
    m_fpExceptionEdit = new QLineEdit();
    auto *fpAdd = new QPushButton();
    auto *fpRemove = new QPushButton();
    connect(fpAdd, &QPushButton::clicked, this, &SettingsDialog::addFpException);
    connect(fpRemove, &QPushButton::clicked, this, &SettingsDialog::removeFpException);
    m_fpAddButton = fpAdd;
    m_fpRemoveButton = fpRemove;
    auto *fpRow = wrapEditRow(m_fpExceptionEdit, fpAdd);
    auto *fpBlock = new QWidget();
    auto *fpExLayout = new QVBoxLayout(fpBlock);
    fpExLayout->setContentsMargins(0, 0, 0, 0);
    fpExLayout->setSpacing(4);
    m_fpExceptionsLabel = new QLabel(fpBlock);
    m_fpExceptionsLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_fpExceptionsLabel->setWordWrap(true);
    fpExLayout->addWidget(m_fpExceptionsLabel);
    fpExLayout->addWidget(m_fpExceptionsWidget);
    fpExLayout->addWidget(fpRow);
    fpExLayout->addWidget(fpRemove);
    fpExLayout->addStretch(1);
    pageLayout->addWidget(fpBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = fpBlock;
        entry.keywords = QStringLiteral("fingerprint exceptions sites exempt disable shield break");
        m_searchEntries.append(entry);
    }

    m_hardeningHint = new QLabel();
    m_hardeningHint->setObjectName(QStringLiteral("settingsDescription"));
    m_hardeningHint->setWordWrap(true);
    pageLayout->addWidget(m_hardeningHint);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPagePermissions()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *noteGroup = addGroup(pageLayout, QString());
    auto *noteLayout = static_cast<QVBoxLayout *>(noteGroup->layout());
    m_permNoteLabel = new QLabel();
    m_permNoteLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_permNoteLabel->setWordWrap(true);
    noteLayout->addWidget(m_permNoteLabel);

    auto *sitesGroup = addGroup(pageLayout, QString());
    auto *sitesLayout = static_cast<QVBoxLayout *>(sitesGroup->layout());
    m_permSitesGroup = sitesGroup;

    m_permOriginsWidget = new QListWidget();
    m_permOriginsWidget->setMaximumHeight(140);
    connect(m_permOriginsWidget, &QListWidget::itemSelectionChanged, this,
            &SettingsDialog::onPermissionOriginSelected);
    sitesLayout->addWidget(m_permOriginsWidget);

    auto *addRow = new QWidget();
    auto *addLayout = new QHBoxLayout(addRow);
    addLayout->setContentsMargins(0, 0, 0, 0);
    addLayout->setSpacing(8);
    m_permAddEdit = new QLineEdit();
    auto *addSite = new QPushButton();
    connect(addSite, &QPushButton::clicked, this, &SettingsDialog::addPermissionOrigin);
    m_permAddButton = addSite;
    addLayout->addWidget(m_permAddEdit, 1);
    addLayout->addWidget(addSite);
    sitesLayout->addWidget(addRow);

    auto *permFormHost = new QWidget();
    auto *permForm = new QFormLayout(permFormHost);
    permForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    permForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    for (int i = 0; i < 10; ++i) {
        m_permCombos[i] = new QComboBox(permFormHost);
        m_permCombos[i]->addItem(QString(), QString());      // Ask
        m_permCombos[i]->addItem(QString(), QStringLiteral("allow"));
        m_permCombos[i]->addItem(QString(), QStringLiteral("deny"));
        connect(m_permCombos[i], &QComboBox::currentIndexChanged, this,
                &SettingsDialog::onPermissionComboChanged);
        permForm->addRow(new QLabel(tr(kPermissionNames[i]), permFormHost), m_permCombos[i]);
    }
    sitesLayout->addWidget(permFormHost);

    m_permEmptyLabel = new QLabel();
    m_permEmptyLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_permEmptyLabel->setWordWrap(true);
    sitesLayout->addWidget(m_permEmptyLabel);

    auto *permButtons = new QWidget();
    auto *permButtonsLayout = new QHBoxLayout(permButtons);
    permButtonsLayout->setContentsMargins(0, 0, 0, 0);
    auto *removeSite = new QPushButton();
    auto *removeAll = new QPushButton();
    connect(removeSite, &QPushButton::clicked, this, &SettingsDialog::removePermissionOrigin);
    connect(removeAll, &QPushButton::clicked, this, &SettingsDialog::removeAllPermissions);
    m_forgetSiteButton = removeSite;
    m_forgetAllButton = removeAll;
    permButtonsLayout->addWidget(removeSite);
    permButtonsLayout->addWidget(removeAll);
    permButtonsLayout->addStretch(1);
    sitesLayout->addWidget(permButtons);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPagePerformance()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *saverGroup = addGroup(pageLayout, QString());
    auto *saverLayout = static_cast<QVBoxLayout *>(saverGroup->layout());
    m_saverGroup = saverGroup;
    m_dataSaverCheck = new QCheckBox();
    connect(m_dataSaverCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleDataSaver);
    addOptionRow(saverLayout, m_dataSaverCheck,
                 QStringLiteral("data saver images bandwidth traffic performance"),
                 QString());
    m_blockImagesCheck = new QCheckBox();
    connect(m_blockImagesCheck, &QCheckBox::toggled, this, &SettingsDialog::toggleBlockImages);
    addOptionRow(saverLayout, m_blockImagesCheck,
                 QStringLiteral("block images data saver all sites"),
                 QString());
    m_thirdPartyImagesCheck = new QCheckBox();
    connect(m_thirdPartyImagesCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleThirdPartyImages);
    addOptionRow(saverLayout, m_thirdPartyImagesCheck,
                 QStringLiteral("third party images block data saver"),
                 QString());

    m_dsExceptionsWidget = new QListWidget();
    m_dsExceptionsWidget->setMaximumHeight(76);
    m_dsExceptionEdit = new QLineEdit();
    auto *dsAdd = new QPushButton();
    auto *dsRemove = new QPushButton();
    connect(dsAdd, &QPushButton::clicked, this, &SettingsDialog::addDataSaverException);
    connect(dsRemove, &QPushButton::clicked, this, &SettingsDialog::removeDataSaverException);
    m_dsAddButton = dsAdd;
    m_dsRemoveButton = dsRemove;
    auto *dsRow = wrapEditRow(m_dsExceptionEdit, dsAdd);
    auto *dsBlock = new QWidget();
    auto *dsLayout = new QVBoxLayout(dsBlock);
    dsLayout->setContentsMargins(0, 0, 0, 0);
    dsLayout->setSpacing(4);
    m_dsExceptionsLabel = new QLabel(dsBlock);
    m_dsExceptionsLabel->setObjectName(QStringLiteral("settingsDescription"));
    dsLayout->addWidget(m_dsExceptionsLabel);
    dsLayout->addWidget(m_dsExceptionsWidget);
    dsLayout->addWidget(dsRow);
    dsLayout->addWidget(dsRemove);
    saverLayout->addWidget(dsBlock);
    {
        SearchEntry entry;
        entry.page = m_currentSection;
        entry.row = dsBlock;
        entry.keywords = QStringLiteral("data saver exceptions sites exempt images");
        m_searchEntries.append(entry);
    }

    auto *engineGroup = addGroup(pageLayout, QString());
    auto *engineLayout = static_cast<QVBoxLayout *>(engineGroup->layout());
    m_engineInfoLabel = new QLabel();
    m_engineInfoLabel->setObjectName(QStringLiteral("settingsDescription"));
    m_engineInfoLabel->setWordWrap(true);
    m_engineInfoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    engineLayout->addWidget(m_engineInfoLabel);
    m_engineGroup = engineGroup;

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageDownloads()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *dlGroup = addGroup(pageLayout, QString());
    auto *dlLayout = static_cast<QVBoxLayout *>(dlGroup->layout());
    m_downloadsGroup = dlGroup;
    m_downloadDirEdit = new QLineEdit();
    m_downloadDirEdit->setReadOnly(true);
    auto *browse = new QPushButton();
    connect(browse, &QPushButton::clicked, this, &SettingsDialog::pickDownloadDirectory);
    m_downloadBrowseButton = browse;
    auto *dirRow = wrapEditRow(m_downloadDirEdit, browse);
    addLabeledRow(dlLayout, QString(), dirRow,
                  QStringLiteral("downloads folder directory save location"),
                  QString(), &m_downloadDirLabel);
    m_downloadAskCheck = new QCheckBox();
    connect(m_downloadAskCheck, &QCheckBox::toggled, this, &SettingsDialog::saveDownloadsAsk);
    addOptionRow(dlLayout, m_downloadAskCheck,
                 QStringLiteral("ask where save downloads always prompt"),
                 QString());

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageTranslation()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    // ---- service (privacy-first: nothing is configured by default) ----
    auto *serviceGroup = addGroup(pageLayout, QString());
    auto *serviceLayout = static_cast<QVBoxLayout *>(serviceGroup->layout());
    m_trServiceGroup = serviceGroup;

    auto *privacy = new QLabel();
    privacy->setObjectName(QStringLiteral("settingsDescription"));
    privacy->setWordWrap(true);
    serviceLayout->addWidget(privacy);
    // Keep a reference so retranslateUi can update it.
    privacy->setObjectName(QStringLiteral("trPrivacyNotice"));

    m_trEndpointEdit = new QLineEdit();
    m_trEndpointEdit->setPlaceholderText(QStringLiteral("https://libretranslate.example.org"));
    connect(m_trEndpointEdit, &QLineEdit::editingFinished, this,
            &SettingsDialog::saveTranslationEndpoint);
    m_trTestButton = new QPushButton();
    connect(m_trTestButton, &QPushButton::clicked, this,
            &SettingsDialog::testTranslationService);
    auto *endpointRow = wrapEditRow(m_trEndpointEdit, m_trTestButton);
    addLabeledRow(serviceLayout, QString(), endpointRow,
                  QStringLiteral("translation service endpoint libretranslate server url self-hosted provider"),
                  QString(), &m_trEndpointLabel);

    m_trKeyEdit = new QLineEdit();
    m_trKeyEdit->setEchoMode(QLineEdit::Password);
    connect(m_trKeyEdit, &QLineEdit::editingFinished, this,
            &SettingsDialog::saveTranslationApiKey);
    addLabeledRow(serviceLayout, QString(), m_trKeyEdit,
                  QStringLiteral("translation api key secret token"),
                  QString(), &m_trKeyLabel);

    m_trStatus = new QLabel();
    m_trStatus->setObjectName(QStringLiteral("settingsDescription"));
    m_trStatus->setWordWrap(true);
    serviceLayout->addWidget(m_trStatus);

    // ---- preferences ----
    auto *prefsGroup = addGroup(pageLayout, QString());
    auto *prefsLayout = static_cast<QVBoxLayout *>(prefsGroup->layout());
    m_trPrefsGroup = prefsGroup;

    m_trTargetCombo = new QComboBox();
    m_trTargetCombo->addItem(QString(), QString()); // "follow UI language"
    const QList<TranslationLanguage> languages = TranslationService::commonLanguages();
    for (const TranslationLanguage &l : languages)
        m_trTargetCombo->addItem(l.name, l.code);
    connect(m_trTargetCombo, &QComboBox::currentIndexChanged, this,
            &SettingsDialog::applyTranslationTarget);
    addLabeledRow(prefsLayout, QString(), m_trTargetCombo,
                  QStringLiteral("translation target language destination"),
                  QString(), &m_trTargetLabel);

    m_trOfferCheck = new QCheckBox();
    connect(m_trOfferCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleTranslationOffer);
    addOptionRow(prefsLayout, m_trOfferCheck,
                 QStringLiteral("translation offer automatic detect foreign language prompt"));

    // ---- history ----
    auto *historyGroup = addGroup(pageLayout, QString());
    auto *historyLayout = static_cast<QVBoxLayout *>(historyGroup->layout());
    m_trHistoryGroup = historyGroup;

    m_trHistoryCheck = new QCheckBox();
    connect(m_trHistoryCheck, &QCheckBox::toggled, this,
            &SettingsDialog::toggleTranslationHistory);
    addOptionRow(historyLayout, m_trHistoryCheck,
                 QStringLiteral("translation history log record"));

    m_trHistoryCount = new QLabel();
    m_trHistoryCount->setObjectName(QStringLiteral("settingsDescription"));
    historyLayout->addWidget(m_trHistoryCount);
    m_trClearButton = new QPushButton();
    connect(m_trClearButton, &QPushButton::clicked, this,
            &SettingsDialog::clearTranslationHistory);
    auto *clearRow = new QWidget();
    auto *clearLayout = new QHBoxLayout(clearRow);
    clearLayout->setContentsMargins(0, 0, 0, 0);
    clearLayout->addWidget(m_trClearButton);
    clearLayout->addStretch(1);
    historyLayout->addWidget(clearRow);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageLanguages()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *langGroup = addGroup(pageLayout, QString());
    auto *langLayout = static_cast<QVBoxLayout *>(langGroup->layout());
    m_languageGroup = langGroup;
    m_languageCombo = new QComboBox();
    for (const LanguageManager::LanguageInfo &info : LanguageManager::availableLanguages())
        m_languageCombo->addItem(info.nativeName, info.code);
    connect(m_languageCombo, &QComboBox::currentIndexChanged, this,
            [this](int index) {
                if (m_loading || index < 0 || !m_languageCombo)
                    return;
                const QString code = m_languageCombo->itemData(index).toString();
                m_services.config->setLanguage(code);
                emit languageSwitchRequested(code);
                retranslateUi();
            });
    addLabeledRow(langLayout, QString(), m_languageCombo,
                  QStringLiteral("language english arabic arabic french rtl right to left"),
                  QString(), &m_languageLabel);
    m_languageHint = new QLabel();
    m_languageHint->setObjectName(QStringLiteral("settingsDescription"));
    m_languageHint->setWordWrap(true);
    langLayout->addWidget(m_languageHint);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

QWidget *SettingsDialog::buildPageAbout()
{
    auto *page = new QWidget();
    auto *pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(20, 14, 20, 14);
    pageLayout->setSpacing(6);

    auto *aboutGroup = addGroup(pageLayout, QString());
    auto *aboutLayout = static_cast<QVBoxLayout *>(aboutGroup->layout());
    // The brand mark above the text: the same Vector N the window, tabs
    // and New Tab page carry (64 px, crisp on HiDPI).
    auto *brand = new QLabel();
    brand->setObjectName(QStringLiteral("aboutBrandMark"));
    brand->setAlignment(Qt::AlignCenter);
    brand->setPixmap(IconProvider::appIcon().pixmap(64, 64));
    aboutLayout->addWidget(brand);
    aboutLayout->addSpacing(10);
    m_aboutText = new QLabel();
    m_aboutText->setObjectName(QStringLiteral("aboutText"));
    m_aboutText->setWordWrap(true);
    m_aboutText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_aboutText->setOpenExternalLinks(false);
    aboutLayout->addWidget(m_aboutText);

    pageLayout->addStretch(1);
    return makeScrollPage(page);
}

// ===========================================================================
// Loading
// ===========================================================================

void SettingsDialog::loadValues()
{
    AppConfig *config = m_services.config;

    // General.
    const int behaviorIdx = m_startupCombo->findData(config->startBehavior());
    m_startupCombo->setCurrentIndex(behaviorIdx < 0 ? 0 : behaviorIdx);
    m_homeEdit->setText(config->homePage());
    m_bookmarksBarCheck->setChecked(config->bookmarksBarVisible());

    // Appearance.
    const int themeIdx = m_themeCombo->findData(config->uiTheme());
    m_themeCombo->setCurrentIndex(themeIdx < 0 ? 0 : themeIdx);
    const int accentIdx = m_accentCombo->findData(config->accentColor());
    m_accentCombo->setCurrentIndex(accentIdx < 0 ? 0 : accentIdx);
    int scaleIdx = m_fontScaleCombo->findData(config->uiFontScale());
    if (scaleIdx < 0) {
        const int scale = config->uiFontScale();
        scaleIdx = scale <= 92 ? 0 : scale <= 107 ? 1 : scale <= 122 ? 2 : 3;
    }
    m_fontScaleCombo->setCurrentIndex(scaleIdx);
    m_ntBackgroundCheck->setChecked(config->newTabBackgroundEnabled());
    const int bgIdx = m_ntBackgroundCombo->findData(config->newTabBackgroundId());
    m_ntBackgroundCombo->setCurrentIndex(bgIdx < 0 ? 0 : bgIdx);
    m_ntBlurCheck->setChecked(config->newTabBlurEnabled());
    m_ntOpacitySlider->setValue(config->newTabSearchOpacity());
    m_ntTopSitesCheck->setChecked(config->newTabShowTopSites());
    {
        const int count = config->newTabTopSitesCount();
        int countIdx = m_ntCountCombo->findData(count);
        if (countIdx < 0)
            countIdx = m_ntCountCombo->findData(12);
        m_ntCountCombo->setCurrentIndex(countIdx);
    }
    m_ntFromHistoryCheck->setChecked(config->newTabTopSitesFromHistory());
    m_ntColumnsCombo->setCurrentIndex(
        qMax(0, m_ntColumnsCombo->findData(config->newTabTopSitesColumns())));
    m_ntCardSizeCombo->setCurrentIndex(
        qMax(0, m_ntCardSizeCombo->findData(config->newTabTopSitesCardSize())));
    m_ntSortCombo->setCurrentIndex(
        qMax(0, m_ntSortCombo->findData(config->newTabTopSitesManualOrder())));
    m_ntNamesCheck->setChecked(config->newTabTopSitesShowNames());
    m_ntIconsCheck->setChecked(config->newTabTopSitesShowIcons());
    m_ntHoverCheck->setChecked(config->newTabTopSitesHoverEffects());

    // Search.
    const QVector<SearchEngine> engines = m_services.search->engines();
    m_enginesTable->setRowCount(engines.size());
    for (int i = 0; i < engines.size(); ++i) {
        m_enginesTable->setItem(i, 0, new QTableWidgetItem(engines.at(i).name));
        m_enginesTable->setItem(i, 1, new QTableWidgetItem(engines.at(i).urlTemplate));
    }
    m_defaultEngineCombo->blockSignals(true);
    m_defaultEngineCombo->clear();
    for (const SearchEngine &e : engines)
        m_defaultEngineCombo->addItem(e.name);
    const int def = m_defaultEngineCombo->findText(m_services.search->defaultEngine().name);
    m_defaultEngineCombo->setCurrentIndex(def < 0 ? 0 : def);
    m_defaultEngineCombo->blockSignals(false);
    m_suggestionsCheck->setChecked(config->addressBarSuggestions());

    // Privacy: tracking.
    m_adBlockCheck->setChecked(config->adBlockEnabled());
    m_listUrlsWidget->clear();
    m_listUrlsWidget->addItems(config->adBlockListUrls());
    m_autoUpdateCheck->setChecked(config->adBlockAutoUpdate());
    m_filterListsWidget->clear();
    m_filterListsWidget->addItems(config->customFilterLists());
    m_allowlistWidget->clear();
    m_allowlistWidget->addItems(config->adBlockAllowlist());

    // Privacy: Safe Browsing.
    m_sbEnabledCheck->setChecked(config->safeBrowsingEnabled());
    m_sbAdultCheck->setChecked(config->safeBrowsingBlockAdultContent());
    m_sbGamblingCheck->setChecked(config->safeBrowsingBlockGambling());
    m_sbSportsBettingCheck->setChecked(config->safeBrowsingBlockSportsBetting());
    m_sbAutoUpdateCheck->setChecked(config->safeBrowsingAutoUpdate());
    m_sbCustomWidget->clear();
    m_sbCustomWidget->addItems(config->safeBrowsingCustomBlocked());
    m_sbWhitelistWidget->clear();
    m_sbWhitelistWidget->addItems(config->safeBrowsingWhitelist());
    refreshSafeBrowsingInfo();

    // Privacy: cookies / signals.
    m_3pCookiesCheck->setChecked(config->blockThirdPartyCookies());
    m_sessionCookiesCheck->setChecked(config->sessionOnlyCookies());
    m_dntCheck->setChecked(config->sendDoNotTrack());
    m_gpcCheck->setChecked(config->sendGlobalPrivacyControl());
    m_simplifiedUaCheck->setChecked(config->simplifiedUserAgent());

    // Privacy: fingerprinting.
    m_canvasFpCheck->setChecked(config->canvasReadbackProtection());
    m_webglFpCheck->setChecked(config->webglFingerprintProtection());
    m_audioFpCheck->setChecked(config->audioFingerprintProtection());
    m_navClampFpCheck->setChecked(config->navigatorClampProtection());
    m_denyLocalFontsCheck->setChecked(config->denyLocalFontEnumeration());
    if (m_fontWhitelistCheck)
        m_fontWhitelistCheck->setChecked(config->fontWhitelistEnabled());
    m_webrtcCheck->setChecked(config->webrtcPublicIpOnly());
    m_disableWebgl2Check->setChecked(config->disableWebgl2());
    m_letterboxingCheck->setChecked(config->letterboxingEnabled());
    if (m_utcTimezoneCheck)
        m_utcTimezoneCheck->setChecked(config->utcTimezoneEnabled());
    m_softwareRenderingCheck->setChecked(config->softwareRenderingEnabled());
    m_fpExceptionsWidget->clear();
    m_fpExceptionsWidget->addItems(config->fingerprintExceptions());

    // Performance.
    m_dataSaverCheck->setChecked(config->dataSaverEnabled());
    m_blockImagesCheck->setChecked(config->dataSaverBlockImages());
    m_thirdPartyImagesCheck->setChecked(config->dataSaverBlockThirdPartyImages());
    m_dsExceptionsWidget->clear();
    m_dsExceptionsWidget->addItems(config->dataSaverExceptions());

    // Downloads.
    m_downloadDirEdit->setText(config->downloadDirectory());
    m_downloadAskCheck->setChecked(config->askWhereToSaveDownloads());

    // Toolbar customization.
    const int densityIdx = m_tbDensityCombo->findData(config->toolbarDensity());
    m_tbDensityCombo->setCurrentIndex(densityIdx < 0 ? 1 : densityIdx);
    const int iconIdx = m_tbIconCombo->findData(config->toolbarIconSize());
    m_tbIconCombo->setCurrentIndex(iconIdx < 0 ? 1 : iconIdx);
    const int layoutIdx = m_tbLayoutCombo->findData(config->toolbarLayout());
    m_tbLayoutCombo->setCurrentIndex(layoutIdx < 0 ? 0 : layoutIdx);
    const int addressIdx = m_tbAddressCombo->findData(config->addressBarStyle());
    m_tbAddressCombo->setCurrentIndex(addressIdx < 0 ? 0 : addressIdx);
    {
        // Re-order the button list to the stored order and set the checks.
        const QStringList active = config->toolbarButtons();
        const QStringList canonical{ QStringLiteral("home"), QStringLiteral("star"),
                                     QStringLiteral("downloads"), QStringLiteral("translate") };
        QStringList ordered = active;
        for (const QString &key : canonical)
            if (!ordered.contains(key))
                ordered.append(key); // hidden keys keep a row in the list
        for (int i = 0; i < ordered.size() && i < m_tbButtonsWidget->count(); ++i) {
            for (int j = i; j < m_tbButtonsWidget->count(); ++j) {
                QListWidgetItem *item = m_tbButtonsWidget->item(j);
                if (item->data(Qt::UserRole).toString() == ordered.at(i)) {
                    QListWidgetItem *taken = m_tbButtonsWidget->takeItem(j);
                    m_tbButtonsWidget->insertItem(i, taken);
                    break;
                }
            }
        }
        for (int i = 0; i < m_tbButtonsWidget->count(); ++i) {
            QListWidgetItem *item = m_tbButtonsWidget->item(i);
            m_tbButtonsWidget->blockSignals(true);
            item->setCheckState(active.contains(item->data(Qt::UserRole).toString())
                                    ? Qt::Checked : Qt::Unchecked);
            m_tbButtonsWidget->blockSignals(false);
        }
    }

    // Translation.
    m_trEndpointEdit->setText(config->translationEndpoint());
    m_trKeyEdit->setText(config->translationApiKey());
    const QString target = config->translationTargetLanguage();
    const int targetIdx = m_trTargetCombo->findData(
        target.isEmpty() ? QVariant(QString()) : QVariant(target));
    m_trTargetCombo->setCurrentIndex(targetIdx < 0 ? 0 : targetIdx);
    m_trOfferCheck->setChecked(config->translationOfferPages());
    m_trHistoryCheck->setChecked(config->translationKeepHistory());
    refreshTranslationInfo();

    // Languages.
    const int langIdx = m_languageCombo->findData(config->language());
    m_languageCombo->setCurrentIndex(langIdx < 0 ? 0 : langIdx);

    refreshPrivacyStats();
    refreshPermissions();
    refreshPerformanceInfo();
    refreshAboutInfo();
}

void SettingsDialog::refreshPrivacyStats()
{
    const AdBlockClient *client = m_services.adBlock;
    m_statsLabel->setText(
        tr("%1 blocking rules, %2 exceptions, %3 unsupported lines skipped.")
            .arg(m_services.languages->locale().toString(client->blockRuleCount()))
            .arg(m_services.languages->locale().toString(client->exceptionRuleCount()))
            .arg(m_services.languages->locale().toString(client->skippedRuleCount())));
}

void SettingsDialog::refreshSafeBrowsingInfo()
{
    if (!m_sbStatusLabel || !m_sbStatsLabel)
        return;
    // Honest counts: what the local database actually holds per category,
    // and when it last changed. The embedded seed lists keep protection
    // alive before the first network update — and the numbers shown here
    // say so, they are never rounded up.
    if (m_services.safeBrowsingLists) {
        const QHash<QString, int> counts = m_services.safeBrowsingLists->categoryCounts();
        const auto locale = m_services.languages ? m_services.languages->locale()
                                                  : QLocale();
        const qint64 lastUpdate = m_services.safeBrowsingLists->lastUpdateTime();
        QString when;
        if (lastUpdate <= 0)
            when = tr("not yet updated");
        else
            when = locale.toString(QDateTime::fromSecsSinceEpoch(lastUpdate),
                                   QLocale::ShortFormat);
        m_sbStatusLabel->setText(
            tr("Local database: %1 adult, %2 gambling, %3 sports betting — "
               "last update: %4")
                .arg(locale.toString(counts.value(QStringLiteral("adult_content"), 0)))
                .arg(locale.toString(counts.value(QStringLiteral("gambling"), 0)))
                .arg(locale.toString(counts.value(QStringLiteral("sports_betting"), 0)))
                .arg(when));
    } else {
        m_sbStatusLabel->clear();
    }
    if (m_services.safeBrowsing) {
        const auto locale = m_services.languages ? m_services.languages->locale()
                                                  : QLocale();
        m_sbStatsLabel->setText(
            tr("Blocked so far: %1 (adult: %2, gambling: %3, sports betting: %4, custom: %5)")
                .arg(locale.toString(m_services.safeBrowsing->blockedTotal()))
                .arg(locale.toString(
                    m_services.safeBrowsing->blockedForCategory(SafeBrowsing::AdultContent)))
                .arg(locale.toString(
                    m_services.safeBrowsing->blockedForCategory(SafeBrowsing::Gambling)))
                .arg(locale.toString(
                    m_services.safeBrowsing->blockedForCategory(SafeBrowsing::SportsBetting)))
                .arg(locale.toString(
                    m_services.safeBrowsing->blockedForCategory(SafeBrowsing::CustomBlocked))));
    } else {
        m_sbStatsLabel->clear();
    }
}

void SettingsDialog::refreshPerformanceInfo()
{
    QString engineVersion;
    engineVersion = chromiumVersionFromUserAgent(m_services.engineUserAgent);
    const QString adblockEngine =
#ifdef NOR_HAVE_RUST_ADBLOCK
        tr("adblock-rust (brave/adblock-rust 0.13.5)");
#else
        tr("Built-in C++ engine");
#endif
    QStringList lines;
    lines << tr("Engine: Qt WebEngine (Chromium %1)").arg(engineVersion.isEmpty()
                                                              ? tr("unknown")
                                                              : engineVersion);
    lines << tr("Hardware acceleration: %1")
                 .arg(m_services.config->softwareRenderingEnabled()
                          ? tr("disabled (software rendering experiment is on)")
                          : tr("enabled (default)"));
    lines << tr("WebGL 2: %1")
                 .arg(m_services.config->disableWebgl2()
                          ? tr("disabled by the optional strict setting")
                          : tr("available (default)"));
    lines << tr("Processor threads visible to the browser: %1")
                 .arg(QThread::idealThreadCount());
    lines << tr("Ad-block engine: %1").arg(adblockEngine);
    lines << tr("Operating system: %1").arg(QSysInfo::prettyProductName());
    m_engineInfoLabel->setText(lines.join(QLatin1Char('\n')));
}

void SettingsDialog::refreshAboutInfo()
{
    QString engineVersion;
    engineVersion = chromiumVersionFromUserAgent(m_services.engineUserAgent);
    m_aboutText->setText(
        tr("<b>NØR Browser %1</b><br/>Private by design.<br/><br/>"
           "Engine: Qt WebEngine (Chromium %2), Qt %3<br/>"
           "Ad blocking: EasyList + EasyPrivacy, %4<br/>"
           "Fingerprint shield: canvas, WebGL, WebAudio and hardware hints<br/>"
           "License: GPL-3.0-or-later (see the LICENSE file)<br/><br/>"
           "No telemetry. No accounts. No fingerprint-proofness claims — see "
           "docs/PRIVACY.md for exactly what is and is not protected.")
            .arg(QStringLiteral(NOR_VERSION),
                 engineVersion.isEmpty() ? tr("unknown") : engineVersion,
                 QString::fromLatin1(qVersion()),
                 tr("%1 rules loaded").arg(m_services.adBlock->blockRuleCount())));
}

// ===========================================================================
// General slots
// ===========================================================================

void SettingsDialog::applyStartupBehavior(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setStartBehavior(m_startupCombo->itemData(index).toString());
}

void SettingsDialog::saveHomePage()
{
    const QString text = m_homeEdit->text().trimmed();
    if (text.isEmpty())
        return;
    // SEC: the home page must be a real page (http(s) or the internal
    // new tab) — a javascript:/data: home page would execute at startup
    // and on every Alt+Home without the user noticing.
    const QUrl parsed = QUrl::fromUserInput(text);
    const QString scheme = parsed.scheme().toLower();
    const bool allowed = parsed.isValid()
                         && (scheme == QLatin1String("http")
                             || scheme == QLatin1String("https")
                             || parsed.toString() == QLatin1String("nor://newtab"));
    if (!allowed) {
        m_homeEdit->setText(m_services.config->homePage());
        return;
    }
    m_services.config->setHomePage(parsed.toString());
}

void SettingsDialog::toggleBookmarksBar(bool on)
{
    if (!m_loading)
        m_services.config->setBookmarksBarVisible(on);
}

// ===========================================================================
// Toolbar slots
// ===========================================================================

void SettingsDialog::applyToolbarDensity(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setToolbarDensity(m_tbDensityCombo->itemData(index).toString());
    // The window picks this up through AppConfig::changed -> applyUiSettings
    // (signature check) -> Theme::apply + rebuildNavRow.
}

void SettingsDialog::applyToolbarIconSize(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setToolbarIconSize(m_tbIconCombo->itemData(index).toInt());
}

void SettingsDialog::applyToolbarLayout(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setToolbarLayout(m_tbLayoutCombo->itemData(index).toString());
}

void SettingsDialog::applyAddressBarStyle(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setAddressBarStyle(m_tbAddressCombo->itemData(index).toString());
}

void SettingsDialog::onToolbarButtonChanged()
{
    if (m_loading || !m_tbButtonsWidget)
        return;
    // Read the full order; only CHECKED buttons are persisted (unchecked =
    // hidden). All four keys always stay in the widget so the user can
    // re-enable a hidden button without it disappearing from the list.
    QStringList order;
    for (int i = 0; i < m_tbButtonsWidget->count(); ++i) {
        QListWidgetItem *item = m_tbButtonsWidget->item(i);
        if (item->checkState() == Qt::Checked)
            order.append(item->data(Qt::UserRole).toString());
    }
    m_services.config->setToolbarButtons(order);
}

void SettingsDialog::moveToolbarButtonUp()
{
    const int row = m_tbButtonsWidget->currentRow();
    if (row <= 0)
        return;
    QListWidgetItem *taken = m_tbButtonsWidget->takeItem(row);
    m_tbButtonsWidget->insertItem(row - 1, taken);
    m_tbButtonsWidget->setCurrentRow(row - 1);
    onToolbarButtonChanged();
}

void SettingsDialog::moveToolbarButtonDown()
{
    const int row = m_tbButtonsWidget->currentRow();
    if (row < 0 || row >= m_tbButtonsWidget->count() - 1)
        return;
    QListWidgetItem *taken = m_tbButtonsWidget->takeItem(row);
    m_tbButtonsWidget->insertItem(row + 1, taken);
    m_tbButtonsWidget->setCurrentRow(row + 1);
    onToolbarButtonChanged();
}

// ===========================================================================
// Translation slots
// ===========================================================================

void SettingsDialog::saveTranslationEndpoint()
{
    m_services.config->setTranslationEndpoint(m_trEndpointEdit->text().trimmed());
    refreshTranslationInfo();
}

void SettingsDialog::saveTranslationApiKey()
{
    m_services.config->setTranslationApiKey(m_trKeyEdit->text().trimmed());
}

void SettingsDialog::testTranslationService()
{
    saveTranslationEndpoint();
    m_trStatus->setText(tr("Testing the service…"));
    // Lifetime (same class as MEM-01 / the P0_FIX_REPORT §7.5 popup
    // finding): the reply is delivered by the app-lifetime
    // TranslationService, but this dialog is stack-allocated in
    // BrowserWindow::showSettingsDialog() and dies the moment exec()
    // returns — up to kRequestTimeout (30 s) after this click. A reply
    // that lands after that would execute the callback on freed widgets
    // (m_trStatus->setText), so capture a QPointer guard and resolve it
    // first: a late reply becomes a harmless no-op.
    QPointer<SettingsDialog> guard(this);
    m_services.translations->fetchLanguages(
        [guard](const QList<TranslationLanguage> &languages, const QString &error) {
            SettingsDialog *self = guard.data();
            if (!self)
                return;
            if (!error.isEmpty()) {
                self->m_trStatus->setText(
                    self->tr("Connection failed: %1").arg(error));
            } else if (languages.isEmpty()) {
                self->m_trStatus->setText(
                    self->tr("The service responded but reported no languages."));
            } else {
                self->m_trStatus->setText(
                    self->tr("Service reachable — %1 languages available.")
                        .arg(languages.size()));
            }
        });
}

void SettingsDialog::applyTranslationTarget(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setTranslationTargetLanguage(
        m_trTargetCombo->itemData(index).toString());
}

void SettingsDialog::toggleTranslationOffer(bool on)
{
    if (!m_loading)
        m_services.config->setTranslationOfferPages(on);
}

void SettingsDialog::toggleTranslationHistory(bool on)
{
    if (m_loading)
        return;
    m_services.config->setTranslationKeepHistory(on);
    if (!on)
        refreshTranslationInfo();
}

void SettingsDialog::clearTranslationHistory()
{
    m_services.translations->clearHistory();
    refreshTranslationInfo();
}

// ===========================================================================
// Appearance slots
// ===========================================================================

void SettingsDialog::applyTheme(int index)
{
    if (m_loading || !m_services.config || index < 0)
        return;
    const QString key = m_themeCombo->itemData(index).toString();
    m_services.config->setUiTheme(key);
    // Live re-style: tokens regenerate the stylesheet app-wide; the icon
    // cache is rebuilt because every SVG is recolored per theme.
    Theme::setSchemeKey(key);
    IconProvider::clearCache();
    refreshPerformanceInfo();
    refreshAboutInfo();
}

void SettingsDialog::applyAccent(int index)
{
    if (m_loading || index < 0)
        return;
    const QString key = m_accentCombo->itemData(index).toString();
    m_services.config->setAccentColor(key);
    Theme::setAccentKey(key);
}

void SettingsDialog::applyFontScale(int index)
{
    if (m_loading || index < 0)
        return;
    const int percent = m_fontScaleCombo->itemData(index).toInt();
    m_services.config->setUiFontScale(percent);
    Theme::setFontScale(percent);
}

void SettingsDialog::toggleNewTabBackground(bool on)
{
    if (!m_loading)
        m_services.config->setNewTabBackgroundEnabled(on);
}

void SettingsDialog::applyNewTabBackground(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setNewTabBackgroundId(m_ntBackgroundCombo->itemData(index).toString());
}

void SettingsDialog::toggleNewTabBlur(bool on)
{
    if (!m_loading)
        m_services.config->setNewTabBlurEnabled(on);
}

void SettingsDialog::applyNewTabOpacity(int value)
{
    if (m_ntOpacityValue)
        m_ntOpacityValue->setText(QStringLiteral("%1%").arg(value));
    if (!m_loading)
        m_services.config->setNewTabSearchOpacity(value);
}

void SettingsDialog::toggleNewTabTopSites(bool show)
{
    if (!m_loading)
        m_services.config->setNewTabShowTopSites(show);
}

void SettingsDialog::applyNewTabTopSitesCount(int index)
{
    if (m_loading || index < 0)
        return;
    m_services.config->setNewTabTopSitesCount(m_ntCountCombo->itemData(index).toInt());
}

void SettingsDialog::toggleNewTabTopSitesFromHistory(bool fromHistory)
{
    if (!m_loading)
        m_services.config->setNewTabTopSitesFromHistory(fromHistory);
}

void SettingsDialog::applyNewTabTopSitesColumns(int index)
{
    if (!m_loading && index >= 0)
        m_services.config->setNewTabTopSitesColumns(
            m_ntColumnsCombo->itemData(index).toInt());
}

void SettingsDialog::applyNewTabTopSitesCardSize(int index)
{
    if (!m_loading && index >= 0)
        m_services.config->setNewTabTopSitesCardSize(
            m_ntCardSizeCombo->itemData(index).toInt());
}

void SettingsDialog::applyNewTabTopSitesSort(int index)
{
    if (!m_loading && index >= 0)
        m_services.config->setNewTabTopSitesManualOrder(
            m_ntSortCombo->itemData(index).toBool());
}

void SettingsDialog::toggleNewTabTopSitesNames(bool show)
{
    if (!m_loading)
        m_services.config->setNewTabTopSitesShowNames(show);
}

void SettingsDialog::toggleNewTabTopSitesIcons(bool show)
{
    if (!m_loading)
        m_services.config->setNewTabTopSitesShowIcons(show);
}

void SettingsDialog::toggleNewTabTopSitesHover(bool enabled)
{
    if (!m_loading)
        m_services.config->setNewTabTopSitesHoverEffects(enabled);
}

void SettingsDialog::resetNewTabCustomization()
{
    m_services.config->resetNewTabCustomization();
    m_loading = true;
    m_ntBackgroundCheck->setChecked(true);
    const int bgIdx = m_ntBackgroundCombo->findData(QStringLiteral("nor-mokka-tree"));
    m_ntBackgroundCombo->setCurrentIndex(bgIdx < 0 ? 0 : bgIdx);
    m_ntBlurCheck->setChecked(true);
    m_ntOpacitySlider->setValue(48);
    m_ntTopSitesCheck->setChecked(true);
    m_ntCountCombo->setCurrentIndex(m_ntCountCombo->findData(12));
    m_ntFromHistoryCheck->setChecked(true);
    m_ntColumnsCombo->setCurrentIndex(m_ntColumnsCombo->findData(0));
    m_ntCardSizeCombo->setCurrentIndex(m_ntCardSizeCombo->findData(1));
    m_ntSortCombo->setCurrentIndex(m_ntSortCombo->findData(true));
    m_ntNamesCheck->setChecked(true);
    m_ntIconsCheck->setChecked(true);
    m_ntHoverCheck->setChecked(true);
    m_loading = false;
}

// ===========================================================================
// Search slots
// ===========================================================================

void SettingsDialog::saveEngines()
{
    QVector<SearchEngine> engines;
    for (int i = 0; i < m_enginesTable->rowCount(); ++i) {
        const QTableWidgetItem *name = m_enginesTable->item(i, 0);
        const QTableWidgetItem *url = m_enginesTable->item(i, 1);
        if (!name || !url)
            continue;
        SearchEngine e{ name->text().trimmed(), url->text().trimmed() };
        if (e.isValid())
            engines.append(e);
    }
    if (engines.isEmpty())
        return; // never leave the user without a search engine
    m_services.search->setEngines(engines, m_defaultEngineCombo->currentText());
}

void SettingsDialog::onEngineItemChanged()
{
    if (m_loading)
        return;
    saveEngines();
    m_defaultEngineCombo->blockSignals(true);
    m_defaultEngineCombo->clear();
    for (int i = 0; i < m_enginesTable->rowCount(); ++i) {
        const QTableWidgetItem *name = m_enginesTable->item(i, 0);
        if (name && !name->text().trimmed().isEmpty())
            m_defaultEngineCombo->addItem(name->text().trimmed());
    }
    m_defaultEngineCombo->blockSignals(false);
}

void SettingsDialog::addSearchEngine()
{
    const int row = m_enginesTable->rowCount();
    m_enginesTable->insertRow(row);
    m_enginesTable->setItem(row, 0, new QTableWidgetItem(tr("New engine")));
    m_enginesTable->setItem(row, 1, new QTableWidgetItem(
                                 QStringLiteral("https://www.example.com/search?q=%s")));
    saveEngines();
}

void SettingsDialog::removeSearchEngine()
{
    const int row = m_enginesTable->currentRow();
    if (row < 0)
        return;
    if (m_enginesTable->rowCount() <= 1) {
        QMessageBox::information(this, tr("Search engines"),
                                 tr("At least one search engine is required."));
        return;
    }
    m_enginesTable->removeRow(row);
    saveEngines();
}

void SettingsDialog::onDefaultEngineChanged(int index)
{
    if (m_loading || index < 0)
        return;
    saveEngines();
}

void SettingsDialog::toggleSuggestions(bool on)
{
    if (!m_loading)
        m_services.config->setAddressBarSuggestions(on);
}

// ===========================================================================
// Privacy slots: tracking protection
// ===========================================================================

void SettingsDialog::toggleAdBlock(bool on)
{
    if (!m_loading)
        m_services.config->setAdBlockEnabled(on);
}

void SettingsDialog::addFilterListFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose a filter list"), QString(),
        tr("Filter lists (*.txt *.list);;All files (*)"));
    if (path.isEmpty())
        return;
    QStringList lists = m_services.config->customFilterLists();
    if (!lists.contains(path)) {
        lists.append(path);
        m_services.config->setCustomFilterLists(lists);
        m_services.adBlock->reload();
        m_filterListsWidget->clear();
        m_filterListsWidget->addItems(lists);
        refreshPrivacyStats();
    }
}

void SettingsDialog::removeFilterListFile()
{
    QListWidgetItem *item = m_filterListsWidget->currentItem();
    if (!item)
        return;
    QStringList lists = m_services.config->customFilterLists();
    lists.removeAll(item->text());
    m_services.config->setCustomFilterLists(lists);
    m_services.adBlock->reload();
    m_filterListsWidget->clear();
    m_filterListsWidget->addItems(lists);
    refreshPrivacyStats();
}

void SettingsDialog::addListUrl()
{
    const QString url = m_listUrlEdit->text().trimmed();
    if (url.isEmpty())
        return;
    const QUrl parsed(url);
    if (!parsed.isValid()
        || (parsed.scheme() != QLatin1String("https")
            && parsed.host() != QLatin1String("127.0.0.1")
            && parsed.host() != QLatin1String("localhost"))) {
        QMessageBox::warning(this, tr("Invalid list URL"),
                             tr("Filter list URLs must use HTTPS."));
        return;
    }
    QStringList urls = m_services.config->adBlockListUrls();
    if (!urls.contains(url))
        urls.append(url);
    m_services.config->setAdBlockListUrls(urls);
    m_listUrlEdit->clear();
    m_listUrlsWidget->clear();
    m_listUrlsWidget->addItems(urls);
    m_services.filterLists->updateNow();
}

void SettingsDialog::removeListUrl()
{
    QListWidgetItem *item = m_listUrlsWidget->currentItem();
    if (!item)
        return;
    QStringList urls = m_services.config->adBlockListUrls();
    urls.removeAll(item->text());
    m_services.config->setAdBlockListUrls(urls);
    m_listUrlsWidget->clear();
    m_listUrlsWidget->addItems(urls);
    m_services.filterLists->updateNow();
    m_services.adBlock->reload();
    refreshPrivacyStats();
}

void SettingsDialog::toggleAutoUpdate(bool on)
{
    if (!m_loading)
        m_services.config->setAdBlockAutoUpdate(on);
}

void SettingsDialog::addAllowlistHost()
{
    const QString host = m_allowlistEdit->text().trimmed().toLower();
    if (host.isEmpty() || host.contains(QLatin1Char(' ')))
        return;
    QStringList hosts = m_services.config->adBlockAllowlist();
    if (!hosts.contains(host)) {
        hosts.append(host);
        m_services.config->setAdBlockAllowlist(hosts);
        m_allowlistWidget->clear();
        m_allowlistWidget->addItems(hosts);
    }
    m_allowlistEdit->clear();
}

void SettingsDialog::removeAllowlistHost()
{
    QListWidgetItem *item = m_allowlistWidget->currentItem();
    if (!item)
        return;
    QStringList hosts = m_services.config->adBlockAllowlist();
    hosts.removeAll(item->text());
    m_services.config->setAdBlockAllowlist(hosts);
    m_allowlistWidget->clear();
    m_allowlistWidget->addItems(hosts);
}

// ===========================================================================
// Privacy slots: Safe Browsing (website-category blocking)
// ===========================================================================

void SettingsDialog::toggleSafeBrowsing(bool on)
{
    if (!m_loading)
        m_services.config->setSafeBrowsingEnabled(on);
}

void SettingsDialog::toggleSbAdult(bool on)
{
    if (!m_loading)
        m_services.config->setSafeBrowsingBlockAdultContent(on);
}

void SettingsDialog::toggleSbGambling(bool on)
{
    if (!m_loading)
        m_services.config->setSafeBrowsingBlockGambling(on);
}

void SettingsDialog::toggleSbSportsBetting(bool on)
{
    if (!m_loading)
        m_services.config->setSafeBrowsingBlockSportsBetting(on);
}

void SettingsDialog::toggleSbAutoUpdate(bool on)
{
    if (!m_loading)
        m_services.config->setSafeBrowsingAutoUpdate(on);
}

void SettingsDialog::sbUpdateNow()
{
    if (!m_services.safeBrowsingLists)
        return;
    m_services.safeBrowsingLists->updateNow();
    // Re-enabled + status refreshed by the manager's updateFinished signal
    // (connected in the constructor); the timeout is only a safety net for
    // environments where the network stalls.
    if (m_sbUpdateNowButton)
        m_sbUpdateNowButton->setEnabled(false);
    QTimer::singleShot(30'000, this, [this]() {
        if (m_sbUpdateNowButton)
            m_sbUpdateNowButton->setEnabled(true);
    });
}

void SettingsDialog::addSbCustomHost()
{
    // Validation IS the matcher's own normalization: an entry that cannot
    // be a DNS host (bad characters, IDN junk, missing dot, whole public
    // suffix) is refused, so the list can never poison the engine.
    const QString raw = m_sbCustomEdit->text().trimmed();
    const QByteArray normalized =
        SafeBrowsing::DomainCategoryMatcher::normalizeHost(raw, true /*list entry*/);
    if (normalized.isEmpty())
        return;
    const QString host = QString::fromLatin1(normalized);
    QStringList hosts = m_services.config->safeBrowsingCustomBlocked();
    if (!hosts.contains(host)) {
        hosts.append(host);
        m_services.config->setSafeBrowsingCustomBlocked(hosts);
        m_sbCustomWidget->clear();
        m_sbCustomWidget->addItems(hosts);
    }
    m_sbCustomEdit->clear();
}

void SettingsDialog::removeSbCustomHost()
{
    QListWidgetItem *item = m_sbCustomWidget->currentItem();
    if (!item)
        return;
    QStringList hosts = m_services.config->safeBrowsingCustomBlocked();
    hosts.removeAll(item->text());
    m_services.config->setSafeBrowsingCustomBlocked(hosts);
    m_sbCustomWidget->clear();
    m_sbCustomWidget->addItems(hosts);
}

void SettingsDialog::addSbWhitelistHost()
{
    const QString raw = m_sbWhitelistEdit->text().trimmed();
    const QByteArray normalized =
        SafeBrowsing::DomainCategoryMatcher::normalizeHost(raw);
    if (normalized.isEmpty())
        return;
    const QString host = QString::fromLatin1(normalized);
    QStringList hosts = m_services.config->safeBrowsingWhitelist();
    if (!hosts.contains(host)) {
        hosts.append(host);
        m_services.config->setSafeBrowsingWhitelist(hosts);
        m_sbWhitelistWidget->clear();
        m_sbWhitelistWidget->addItems(hosts);
    }
    m_sbWhitelistEdit->clear();
}

void SettingsDialog::removeSbWhitelistHost()
{
    QListWidgetItem *item = m_sbWhitelistWidget->currentItem();
    if (!item)
        return;
    QStringList hosts = m_services.config->safeBrowsingWhitelist();
    hosts.removeAll(item->text());
    m_services.config->setSafeBrowsingWhitelist(hosts);
    m_sbWhitelistWidget->clear();
    m_sbWhitelistWidget->addItems(hosts);
}

void SettingsDialog::exportSbLists()
{
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Export Safe Browsing lists"), QString(),
        tr("JSON (*.json);;All files (*)"));
    if (path.isEmpty())
        return;
    QJsonObject object;
    object.insert(QStringLiteral("blocked"),
                 QJsonArray::fromStringList(m_services.config->safeBrowsingCustomBlocked()));
    object.insert(QStringLiteral("whitelist"),
                 QJsonArray::fromStringList(m_services.config->safeBrowsingWhitelist()));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)
        || file.write(QJsonDocument(object).toJson()) == -1) {
        QMessageBox::warning(this, tr("Safe Browsing"),
                             tr("The lists could not be exported."));
    }
}

void SettingsDialog::importSbLists()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Import Safe Browsing lists"), QString(),
        tr("JSON (*.json);;All files (*)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, tr("Safe Browsing"),
                             tr("The file could not be opened."));
        return;
    }
    const QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
    if (object.isEmpty()) {
        QMessageBox::warning(this, tr("Safe Browsing"),
                             tr("The file contains no valid lists."));
        return;
    }
    auto mergeList = [](const QJsonArray &array, bool listEntry, int *rejectedOut) {
        QStringList out;
        int rejected = 0;
        for (const QJsonValue &value : array) {
            const QByteArray normalized = SafeBrowsing::DomainCategoryMatcher::normalizeHost(
                value.toString().trimmed(), listEntry);
            if (normalized.isEmpty())
                ++rejected;
            else
                out.append(QString::fromLatin1(normalized));
        }
        if (rejectedOut)
            *rejectedOut = rejected;
        return out;
    };
    int rejectedBlocked = 0;
    int rejectedWhitelist = 0;
    const QStringList blocked = mergeList(object.value(QStringLiteral("blocked")).toArray(),
                                          true, &rejectedBlocked);
    const QStringList whitelist = mergeList(object.value(QStringLiteral("whitelist")).toArray(),
                                             false, &rejectedWhitelist);
    const int rejected = rejectedBlocked + rejectedWhitelist;
    // Merge (never replace): imported rules ADD to what the user already
    // curated, both lists keep working, duplicates collapse silently.
    QStringList allBlocked = m_services.config->safeBrowsingCustomBlocked();
    for (const QString &host : blocked)
        if (!allBlocked.contains(host))
            allBlocked.append(host);
    QStringList allWhitelist = m_services.config->safeBrowsingWhitelist();
    for (const QString &host : whitelist)
        if (!allWhitelist.contains(host))
            allWhitelist.append(host);
    m_services.config->setSafeBrowsingCustomBlocked(allBlocked);
    m_services.config->setSafeBrowsingWhitelist(allWhitelist);
    m_sbCustomWidget->clear();
    m_sbCustomWidget->addItems(allBlocked);
    m_sbWhitelistWidget->clear();
    m_sbWhitelistWidget->addItems(allWhitelist);
    if (rejected > 0) {
        QMessageBox::information(
            this, tr("Safe Browsing"),
            tr("%n invalid entries were skipped during import.", "", rejected));
    }
}

void SettingsDialog::resetSbStats()
{
    if (m_services.safeBrowsing)
        m_services.safeBrowsing->resetStats();
    refreshSafeBrowsingInfo();
}

// ===========================================================================
// Privacy slots: cookies / signals
// ===========================================================================

void SettingsDialog::toggleBlock3pCookies(bool on)
{
    if (!m_loading)
        m_services.config->setBlockThirdPartyCookies(on);
}

void SettingsDialog::toggleSessionOnlyCookies(bool on)
{
    if (!m_loading)
        m_services.config->setSessionOnlyCookies(on);
}

void SettingsDialog::toggleDnt(bool on)
{
    if (!m_loading)
        m_services.config->setSendDoNotTrack(on);
}

void SettingsDialog::toggleGpc(bool on)
{
    if (!m_loading)
        m_services.config->setSendGlobalPrivacyControl(on);
}

void SettingsDialog::toggleSimplifiedUa(bool on)
{
    if (!m_loading)
        m_services.config->setSimplifiedUserAgent(on);
}

// ===========================================================================
// Privacy slots: fingerprinting
// ===========================================================================

void SettingsDialog::toggleCanvasFp(bool on)
{
    if (!m_loading)
        m_services.config->setCanvasReadbackProtection(on);
}

void SettingsDialog::toggleWebglFp(bool on)
{
    if (!m_loading)
        m_services.config->setWebglFingerprintProtection(on);
}

void SettingsDialog::toggleAudioFp(bool on)
{
    if (!m_loading)
        m_services.config->setAudioFingerprintProtection(on);
}

void SettingsDialog::toggleNavClampFp(bool on)
{
    if (!m_loading)
        m_services.config->setNavigatorClampProtection(on);
}

void SettingsDialog::toggleWebrtcPublicIpOnly(bool on)
{
    if (!m_loading)
        m_services.config->setWebrtcPublicIpOnly(on);
}

void SettingsDialog::toggleDenyLocalFonts(bool on)
{
    if (!m_loading)
        m_services.config->setDenyLocalFontEnumeration(on);
}

void SettingsDialog::toggleFontWhitelist(bool on)
{
    if (!m_loading)
        m_services.config->setFontWhitelistEnabled(on);
}

void SettingsDialog::toggleDisableWebgl2(bool on)
{
    if (!m_loading)
        m_services.config->setDisableWebgl2(on);
    refreshPerformanceInfo();
}

void SettingsDialog::toggleLetterboxing(bool on)
{
    if (!m_loading)
        m_services.config->setLetterboxingEnabled(on);
}

void SettingsDialog::toggleSoftwareRendering(bool on)
{
    if (!m_loading)
        m_services.config->setSoftwareRenderingEnabled(on);
    refreshPerformanceInfo();
}

void SettingsDialog::toggleUtcTimezone(bool on)
{
    if (!m_loading)
        m_services.config->setUtcTimezoneEnabled(on);
}

void SettingsDialog::addFpException()
{
    const QString host = m_fpExceptionEdit->text().trimmed().toLower();
    if (host.isEmpty() || host.contains(QLatin1Char(' ')))
        return;
    QStringList hosts = m_services.config->fingerprintExceptions();
    if (!hosts.contains(host)) {
        hosts.append(host);
        m_services.config->setFingerprintExceptions(hosts);
        m_fpExceptionsWidget->clear();
        m_fpExceptionsWidget->addItems(hosts);
    }
    m_fpExceptionEdit->clear();
}

void SettingsDialog::removeFpException()
{
    QListWidgetItem *item = m_fpExceptionsWidget->currentItem();
    if (!item)
        return;
    QStringList hosts = m_services.config->fingerprintExceptions();
    hosts.removeAll(item->text());
    m_services.config->setFingerprintExceptions(hosts);
    m_fpExceptionsWidget->clear();
    m_fpExceptionsWidget->addItems(hosts);
}

// ===========================================================================
// Performance / Downloads / Permissions slots
// ===========================================================================

void SettingsDialog::toggleDataSaver(bool on)
{
    if (!m_loading)
        m_services.config->setDataSaverEnabled(on);
}

void SettingsDialog::toggleBlockImages(bool on)
{
    if (!m_loading)
        m_services.config->setDataSaverBlockImages(on);
}

void SettingsDialog::toggleThirdPartyImages(bool on)
{
    if (!m_loading)
        m_services.config->setDataSaverBlockThirdPartyImages(on);
}

void SettingsDialog::addDataSaverException()
{
    const QString host = m_dsExceptionEdit->text().trimmed().toLower();
    if (host.isEmpty() || host.contains(QLatin1Char(' ')))
        return;
    QStringList hosts = m_services.config->dataSaverExceptions();
    if (!hosts.contains(host)) {
        hosts.append(host);
        m_services.config->setDataSaverExceptions(hosts);
        m_dsExceptionsWidget->clear();
        m_dsExceptionsWidget->addItems(hosts);
    }
    m_dsExceptionEdit->clear();
}

void SettingsDialog::removeDataSaverException()
{
    QListWidgetItem *item = m_dsExceptionsWidget->currentItem();
    if (!item)
        return;
    QStringList hosts = m_services.config->dataSaverExceptions();
    hosts.removeAll(item->text());
    m_services.config->setDataSaverExceptions(hosts);
    m_dsExceptionsWidget->clear();
    m_dsExceptionsWidget->addItems(hosts);
}

void SettingsDialog::saveDownloadsAsk(bool ask)
{
    if (!m_loading)
        m_services.config->setAskWhereToSaveDownloads(ask);
}

void SettingsDialog::pickDownloadDirectory()
{
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Choose download folder"), m_services.config->downloadDirectory());
    if (!dir.isEmpty()) {
        m_services.config->setDownloadDirectory(dir);
        m_downloadDirEdit->setText(dir);
    }
}

void SettingsDialog::addPermissionOrigin()
{
    QString text = m_permAddEdit->text().trimmed();
    if (text.isEmpty())
        return;
    if (!text.contains(QLatin1String("://")))
        text = QStringLiteral("https://") + text;
    const QUrl parsed(text);
    if (!parsed.isValid() || parsed.host().isEmpty()) {
        QMessageBox::warning(this, tr("Invalid site"),
                             tr("Enter a site address like example.com"));
        return;
    }
    const QString origin = parsed.toString(QUrl::RemovePath | QUrl::RemoveQuery
                                            | QUrl::StripTrailingSlash);
    // Touch one feature so the origin appears in the list.
    m_services.config->setPermission(origin, QStringLiteral("media-audio"), QString());
    m_permAddEdit->clear();
    refreshPermissions();
    // Select the freshly added origin.
    const QList<QListWidgetItem *> items = m_permOriginsWidget->findItems(origin, Qt::MatchExactly);
    if (!items.isEmpty())
        m_permOriginsWidget->setCurrentItem(items.first());
}

void SettingsDialog::refreshPermissions()
{
    m_permOriginsWidget->clear();
    const QStringList origins = m_services.config->permissionOrigins();
    m_permOriginsWidget->addItems(origins);
    m_permEmptyLabel->setVisible(origins.isEmpty());
}

void SettingsDialog::onPermissionOriginSelected()
{
    QListWidgetItem *item = m_permOriginsWidget->currentItem();
    if (!item)
        return;
    const QString origin = item->text();
    m_loading = true; // avoid feedback while populating
    for (int i = 0; i < 10; ++i) {
        const QString value = m_services.config->permission(origin, kPermissionFeatures[i]);
        const int idx = value == QLatin1String("allow") ? 1
                        : value == QLatin1String("deny") ? 2 : 0;
        m_permCombos[i]->setCurrentIndex(idx);
    }
    m_loading = false;
}

void SettingsDialog::onPermissionComboChanged(int index)
{
    if (m_loading || index < 0)
        return;
    QListWidgetItem *item = m_permOriginsWidget->currentItem();
    if (!item)
        return;
    const QString origin = item->text();
    QComboBox *combo = qobject_cast<QComboBox *>(sender());
    if (!combo)
        return;
    int featureIndex = -1;
    for (int i = 0; i < 10; ++i)
        if (m_permCombos[i] == combo)
            featureIndex = i;
    if (featureIndex < 0)
        return;
    const QString value = combo->currentData().toString();
    if (value.isEmpty())
        m_services.config->removePermission(origin);
    else
        m_services.config->setPermission(origin, kPermissionFeatures[featureIndex], value);
}

void SettingsDialog::removePermissionOrigin()
{
    QListWidgetItem *item = m_permOriginsWidget->currentItem();
    if (!item)
        return;
    m_services.config->removePermission(item->text());
    refreshPermissions();
}

void SettingsDialog::removeAllPermissions()
{
    const QStringList origins = m_services.config->permissionOrigins();
    for (const QString &origin : origins)
        m_services.config->removePermission(origin);
    refreshPermissions();
}

// ===========================================================================
// Settings Center mechanics: search, restore defaults, restart notice
// ===========================================================================

void SettingsDialog::onSearchChanged(const QString &text)
{
    const QString needle = text.trimmed();
    if (needle.isEmpty()) {
        // Restore normal section navigation.
        const int row = m_sectionList->currentRow();
        if (row < 0 || row >= SectionCount)
            m_sectionList->setCurrentRow(SectionGeneral);
        m_pages->setCurrentIndex(m_sectionList->currentRow());
        return;
    }
    m_searchResults->clear();
    const QStringList sections = {
        tr("General"), tr("Appearance"), tr("Toolbar"), tr("Search"),
        tr("Privacy & Security"), tr("Permissions"), tr("Performance"),
        tr("Downloads"), tr("Translation"), tr("Languages"), tr("About")
    };
    int hits = 0;
    for (const SearchEntry &entry : m_searchEntries) {
        if (!entry.row)
            continue;
        if (entry.page < 0 || entry.page >= sections.size())
            continue;
        if (!entry.keywords.contains(needle, Qt::CaseInsensitive))
            continue;
        // Result line: the row's own primary text + its section.
        QString primary;
        for (QLabel *label : entry.row->findChildren<QLabel *>()) {
            if (label->objectName() != QLatin1String("settingsDescription")) {
                const QString t = label->text().trimmed();
                if (!t.isEmpty()) {
                    primary = t;
                    break;
                }
            }
        }
        if (primary.isEmpty()) {
            for (QCheckBox *check : entry.row->findChildren<QCheckBox *>()) {
                const QString t = check->text().trimmed();
                if (!t.isEmpty()) {
                    primary = t;
                    break;
                }
            }
        }
        if (primary.isEmpty())
            primary = entry.keywords.section(QLatin1Char(' '), 0, 4) + QStringLiteral("…");
        auto *item = new QListWidgetItem(
            QStringLiteral("%1 — %2").arg(sections.at(entry.page), primary));
        item->setData(Qt::UserRole, entry.page);
        // Keep a pointer to the row widget for the jump.
        item->setData(Qt::UserRole + 1, QVariant::fromValue<QWidget *>(entry.row));
        m_searchResults->addItem(item);
        ++hits;
    }
    m_searchResultsLabel->setText(hits > 0
                                      ? tr("%1 matching settings").arg(hits)
                                      : tr("No settings match “%1”.").arg(needle));
    m_pages->setCurrentIndex(SectionSearchResults);
}

void SettingsDialog::jumpToSearchResult(int row)
{
    if (row < 0 || row >= m_searchResults->count())
        return;
    QListWidgetItem *item = m_searchResults->item(row);
    const int page = item->data(Qt::UserRole).toInt();
    QWidget *rowWidget = item->data(Qt::UserRole + 1).value<QWidget *>();
    if (page < 0 || page >= SectionCount)
        return;
    // Leave search mode, then navigate + highlight. Clearing the search
    // box restores the section list first (no recursion: it only fires on
    // an actual text change).
    m_searchEdit->blockSignals(true);
    m_searchEdit->clear();
    m_searchEdit->blockSignals(false);
    m_sectionList->setCurrentRow(page);
    m_pages->setCurrentIndex(page);
    highlightRow(rowWidget);
}

void SettingsDialog::restoreDefaults()
{
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, tr("Restore defaults"),
        tr("Reset every setting to its shipped default?\n\n"
           "Kept: your language, window size, site permissions and custom "
           "filter lists. Everything else — privacy, appearance, search, "
           "downloads and New Tab — is reset."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    m_loading = true;
    m_services.config->resetToDefaults();
    // Re-sync the whole dialog from the fresh configuration.
    loadValues();
    m_loading = false;
    retranslateUi();
    updateRestartNotice();
}

void SettingsDialog::updateRestartNotice()
{
    // Compare the live restart-scoped settings against the flags that were
    // actually applied when this process started.
    const ChromiumFlags::Policy applied = ChromiumFlags::appliedPolicy();
    AppConfig *config = m_services.config;
    const bool restartNeeded =
        config->webrtcPublicIpOnly() != applied.webrtcPublicIpOnly
        || config->disableWebgl2() != applied.disableWebgl2
        || config->softwareRenderingEnabled() != applied.softwareRendering
        || config->utcTimezoneEnabled() != applied.utcTimezone
        || config->fontWhitelistEnabled() != applied.fontWhitelist;
    m_restartNotice->setVisible(restartNeeded);
    if (restartNeeded)
        m_restartNotice->setText(tr("Restart required — some changes apply the "
                                    "next time NØR starts."));

    // Per-control badges: each restart row's badge shows only when THAT
    // setting deviates from the applied state (order of creation is the
    // order of m_restartBadges).
    auto setBadge = [this](int index, bool differs) {
        if (index >= 0 && index < m_restartBadges.size() && m_restartBadges.at(index)) {
            QLabel *badge = m_restartBadges.at(index);
            badge->setText(differs
                               ? QStringLiteral("\u21bb %1").arg(tr("restart"))
                               : QString());
            badge->setVisible(differs); // an empty bordered box must not show
        }
    };
    int badgeIndex = 0;
    if (m_fontWhitelistCheck)
        setBadge(badgeIndex++, config->fontWhitelistEnabled() != applied.fontWhitelist);
    if (m_webrtcCheck)
        setBadge(badgeIndex++, config->webrtcPublicIpOnly() != applied.webrtcPublicIpOnly);
    if (m_disableWebgl2Check)
        setBadge(badgeIndex++, config->disableWebgl2() != applied.disableWebgl2);
    if (m_utcTimezoneCheck)
        setBadge(badgeIndex++, config->utcTimezoneEnabled() != applied.utcTimezone);
    if (m_softwareRenderingCheck)
        setBadge(badgeIndex++, config->softwareRenderingEnabled() != applied.softwareRendering);
}

// ===========================================================================
// Retranslation
// ===========================================================================

void SettingsDialog::refreshTranslationInfo()
{
    if (!m_trStatus || !m_services.config)
        return;
    AppConfig *config = m_services.config;
    if (config->translationEndpoint().trimmed().isEmpty()) {
        m_trStatus->setText(tr("No service configured — nothing is ever sent."));
    } else {
        const QUrl url = TranslationService::normalizeBaseUrl(
            config->translationEndpoint());
        if (TranslationService::isAllowedBaseUrl(url))
            m_trStatus->setText(tr("Configured: %1").arg(url.toString()));
        else
            m_trStatus->setText(tr("This address is not allowed. Use https:// (or "
                                   "http://localhost:port for a local instance)."));
    }
    if (m_trHistoryCount) {
        const int count = m_services.translations->history().size();
        m_trHistoryCount->setText(count == 0
                                      ? tr("No translations recorded yet.")
                                      : tr("%1 page translation(s) recorded "
                                           "(page address and languages only — never page text).")
                                            .arg(count));
        m_trClearButton->setEnabled(count > 0);
    }
}

void SettingsDialog::retranslateUi()
{
    setWindowTitle(tr("Settings"));
    if (QLabel *title = findChild<QLabel *>(QStringLiteral("settingsTitle")))
        title->setText(tr("Settings"));
    m_searchEdit->setPlaceholderText(tr("Search settings"));

    // Sidebar.
    const struct { const char *icon; } sections[] = {
        { "settings" }, { "star" }, { "menu" }, { "search" }, { "shield" }, { "lock" },
        { "reload" }, { "downloads" }, { "translate" }, { "globe" }, { "app" }
    };
    const QStringList titles = { tr("General"), tr("Appearance"), tr("Toolbar"),
                                 tr("Search"), tr("Privacy & Security"),
                                 tr("Permissions"), tr("Performance"),
                                 tr("Downloads"), tr("Translation"),
                                 tr("Languages"), tr("About") };
    if (m_sectionList->count() == 0) {
        for (int i = 0; i < SectionCount; ++i)
            m_sectionList->addItem(new QListWidgetItem(
                IconProvider::icon(QLatin1String(sections[i].icon)), titles.at(i)));
    } else {
        for (int i = 0; i < SectionCount && i < m_sectionList->count(); ++i)
            m_sectionList->item(i)->setText(titles.at(i));
    }

    m_restoreButton->setText(tr("Restore defaults"));
    if (QPushButton *close = findChild<QPushButton *>(QStringLiteral("settingsCloseButton")))
        close->setText(tr("Close"));

    // ---- General ----
    m_startupGroup->setTitle(tr("Startup"));
    m_startupLabel->setText(tr("When N\u00d8R starts"));
    m_startupCombo->setItemText(0, tr("Open the New Tab page"));
    m_startupCombo->setItemText(1, tr("Open my home page"));
    m_homeLabel->setText(tr("Home page"));
    m_homeEdit->setPlaceholderText(tr("nor://newtab"));

    // ---- Toolbar ----
    m_tbDensityGroup->setTitle(tr("Layout and density"));
    m_tbDensityLabel->setText(tr("Toolbar density"));
    m_tbDensityCombo->setItemText(0, tr("Compact"));
    m_tbDensityCombo->setItemText(1, tr("Comfortable"));
    m_tbDensityCombo->setItemText(2, tr("Spacious"));
    m_tbIconLabel->setText(tr("Icon size"));
    m_tbIconCombo->setItemText(0, tr("Small (16 px)"));
    m_tbIconCombo->setItemText(1, tr("Default (18 px)"));
    m_tbIconCombo->setItemText(2, tr("Large (22 px)"));
    m_tbLayoutLabel->setText(tr("Address bar placement"));
    m_tbLayoutCombo->setItemText(0, tr("Centered"));
    m_tbLayoutCombo->setItemText(1, tr("Left-aligned"));
    m_tbAddressLabel->setText(tr("Address bar shape"));
    m_tbAddressCombo->setItemText(0, tr("Rounded"));
    m_tbAddressCombo->setItemText(1, tr("Pill"));
    m_bookmarksBarCheck->setText(tr("Show the bookmarks bar"));
    m_tbButtonsGroup->setTitle(tr("Toolbar buttons"));
    m_tbButtonsLabel->setText(
        tr("Tick the buttons to show and drag them (or use the arrows) to "
           "reorder. Back, forward and reload are always visible."));
    for (int i = 0; i < m_tbButtonsWidget->count(); ++i) {
        QListWidgetItem *item = m_tbButtonsWidget->item(i);
        const QString key = item->data(Qt::UserRole).toString();
        QString name;
        if (key == QLatin1String("home"))
            name = tr("Home");
        else if (key == QLatin1String("star"))
            name = tr("Bookmark (star)");
        else if (key == QLatin1String("downloads"))
            name = tr("Downloads");
        else if (key == QLatin1String("translate"))
            name = tr("Translate");
        if (!name.isEmpty())
            item->setText(name);
    }
    m_tbUpButton->setText(tr("Move up"));
    m_tbDownButton->setText(tr("Move down"));

    // ---- Appearance ----
    m_themeGroup->setTitle(tr("Theme"));
    m_themeLabel->setText(tr("Appearance"));
    m_themeCombo->setItemText(0, tr("Match my desktop theme"));
    m_themeCombo->setItemText(1, tr("Dark"));
    m_themeCombo->setItemText(2, tr("Light"));
    m_accentLabel->setText(tr("Accent color"));
    for (int i = 0; i < m_accentCombo->count() && i < Theme::accentOptions().size(); ++i)
        m_accentCombo->setItemText(i, Theme::accentOptions().at(i).name);
    m_fontScaleLabel->setText(tr("Interface size"));
    m_fontScaleCombo->setItemText(0, tr("Compact (85%)"));
    m_fontScaleCombo->setItemText(1, tr("Default (100%)"));
    m_fontScaleCombo->setItemText(2, tr("Large (115%)"));
    m_fontScaleCombo->setItemText(3, tr("Largest (130%)"));
    m_newTabGroup->setTitle(tr("New Tab page"));
    m_ntBackgroundCheck->setText(tr("Show a background image on the New Tab page"));
    m_ntBackgroundLabel->setText(tr("Background"));
    m_ntBlurCheck->setText(tr("Glass blur effect"));
    m_ntOpacitySliderLabel->setText(tr("Search box opacity"));
    m_ntOpacityValue->setText(QStringLiteral("%1%").arg(m_ntOpacitySlider->value()));
    m_ntTopSitesCheck->setText(tr("Show Top Sites"));
    m_ntCountLabel->setText(tr("Number of shortcuts"));
    m_ntFromHistoryCheck->setText(tr("Automatically add recently visited websites from local history"));
    m_ntColumnsLabel->setText(tr("Grid columns"));
    m_ntColumnsCombo->setItemText(0, tr("Automatic"));
    m_ntCardSizeLabel->setText(tr("Card size"));
    m_ntCardSizeCombo->setItemText(0, tr("Compact"));
    m_ntCardSizeCombo->setItemText(1, tr("Standard"));
    m_ntCardSizeCombo->setItemText(2, tr("Large"));
    m_ntSortLabel->setText(tr("Sorting"));
    m_ntSortCombo->setItemText(0, tr("Automatic (most visited)"));
    m_ntSortCombo->setItemText(1, tr("Manual"));
    m_ntNamesCheck->setText(tr("Show website names"));
    m_ntIconsCheck->setText(tr("Show website icons"));
    m_ntHoverCheck->setText(tr("Enable hover effects"));
    m_ntResetButton->setText(tr("Reset New Tab to defaults"));

    // ---- Search ----
    m_searchGroup->setTitle(tr("Search"));
    m_defaultEngineLabel->setText(tr("Default search engine"));
    m_enginesTable->setHorizontalHeaderLabels({ tr("Name"), tr("URL template (%s = query)") });
    m_suggestionsCheck->setText(tr("Suggest pages from history and bookmarks while typing"));
    m_addEngineButton->setText(tr("Add engine"));
    m_removeEngineButton->setText(tr("Remove"));

    // ---- Privacy ----
    m_trackingGroup->setTitle(tr("Tracking protection"));
    m_adBlockCheck->setText(tr("Block ads and trackers (EasyList + EasyPrivacy)"));
    m_listUrlsLabel->setText(tr("Filter list sources (downloaded, cached offline):"));
    m_listUrlEdit->setPlaceholderText(tr("https://easylist.to/easylist/easylist.txt"));
    m_listUrlAddButton->setText(tr("Add"));
    m_listUrlRemoveButton->setText(tr("Remove source"));
    m_autoUpdateCheck->setText(tr("Update filter lists automatically (downloads when online)"));
    m_updateNowButton->setText(tr("Update lists now"));
    m_localListsLabel->setText(tr("Additional filter lists (local files):"));
    m_listsAddButton->setText(tr("Add list\u2026"));
    m_listsRemoveButton->setText(tr("Remove"));
    m_allowlistLabel->setText(tr("Sites exempt from blocking:"));
    m_allowlistEdit->setPlaceholderText(tr("example.com"));
    m_allowAddButton->setText(tr("Add"));
    m_allowRemoveButton->setText(tr("Remove"));

    m_sbGroup->setTitle(tr("Safe Browsing (website categories)"));
    m_sbEnabledCheck->setText(
        tr("Block websites by category (local matching, nothing is sent anywhere)"));
    m_sbAdultCheck->setText(tr("Block adult content websites"));
    m_sbGamblingCheck->setText(tr("Block gambling websites"));
    m_sbSportsBettingCheck->setText(tr("Block sports betting websites"));
    m_sbAutoUpdateCheck->setText(
        tr("Update category lists automatically (HTTPS downloads, cached offline)"));
    m_sbUpdateNowButton->setText(tr("Update lists now"));
    m_sbCustomLabel->setText(tr("Always blocked (your own rules, subdomains included):"));
    m_sbCustomEdit->setPlaceholderText(tr("example.com"));
    m_sbCustomAddButton->setText(tr("Add"));
    m_sbCustomRemoveButton->setText(tr("Remove"));
    m_sbWhitelistLabel->setText(
        tr("Never blocked (wins over every category and custom rule):"));
    m_sbWhitelistEdit->setPlaceholderText(tr("example.com"));
    m_sbWhitelistAddButton->setText(tr("Add"));
    m_sbWhitelistRemoveButton->setText(tr("Remove"));
    m_sbImportButton->setText(tr("Import lists\u2026"));
    m_sbExportButton->setText(tr("Export lists\u2026"));
    m_sbResetStatsButton->setText(tr("Reset statistics"));

    m_cookieGroup->setTitle(tr("Cookies and site data"));
    m_3pCookiesCheck->setText(tr("Block third-party cookies"));
    m_sessionCookiesCheck->setText(
        tr("Keep cookies only until N\u00d8R closes (session-only cookies)"));
    m_clearDataButton->setText(tr("Clear browsing data\u2026"));

    m_signalGroup->setTitle(tr("Privacy signals"));
    m_dntCheck->setText(tr("Send the Do Not Track signal (DNT: 1)"));
    m_gpcCheck->setText(tr("Send the Global Privacy Control signal (Sec-GPC: 1)"));
    m_simplifiedUaCheck->setText(
        tr("Use the standard Chromium User-Agent (removes the QtWebEngine tag)"));

    m_fpGroup->setTitle(tr("Fingerprint protection"));
    m_canvasFpCheck->setText(
        tr("Protect against canvas fingerprinting (invisible noise on image readback)"));
    m_webglFpCheck->setText(
        tr("Mask the WebGL graphics adapter info (WebGL stays enabled)"));
    m_audioFpCheck->setText(
        tr("Protect against audio fingerprinting (imperceptible amplitude change)"));
    m_navClampFpCheck->setText(
        tr("Round the hardware hints (CPU count, device memory) to common values"));
    m_denyLocalFontsCheck->setText(
        tr("Deny local font enumeration by default (per-site Allow stays possible)"));
    if (m_fontWhitelistCheck)
        m_fontWhitelistCheck->setText(
            tr("Hide user-installed fonts from websites (system fonts stay)"));
    m_webrtcCheck->setText(
        tr("WebRTC: share only the default public network interface"));
    m_disableWebgl2Check->setText(
        tr("Reduce the WebGL surface: disable WebGL 2, keep WebGL 1"));
    m_letterboxingCheck->setText(
        tr("Letterboxing: round the page size to fixed steps (visible margins)"));
    if (m_utcTimezoneCheck)
        m_utcTimezoneCheck->setText(tr("Report UTC time everywhere (pages and downloads)"));
    m_softwareRenderingCheck->setText(
        tr("Software rendering (uniform but slower graphics)"));
    m_experimentalGroup->setTitle(tr("Experimental (off by default)"));
    m_fpExceptionsLabel->setText(
        tr("Sites exempt from fingerprint protection (all shields off there):"));
    m_fpExceptionEdit->setPlaceholderText(tr("example.com"));
    m_fpAddButton->setText(tr("Add"));
    m_fpRemoveButton->setText(tr("Remove"));
    m_hardeningHint->setText(
        tr("These protections reduce what websites can measure; they do not "
           "make you anonymous. Determined scripts can detect that values "
           "are perturbed (the perturbation itself changes per site, per "
           "session and in private windows). Not covered: scripts inside "
           "dedicated workers, screen metrics, timezone and language lists "
           "unless an experimental option is on. Options marked with a "
           "restart symbol apply after N\u00d8R restarts."));

    // ---- Permissions ----
    m_permSitesGroup->setTitle(tr("Site permissions"));
    m_permNoteLabel->setText(
        tr("Sites remember your choices here. Local fonts are denied for "
           "every site unless you switch them to Allow."));
    m_permAddEdit->setPlaceholderText(tr("example.com"));
    m_permAddButton->setText(tr("Add site"));
    m_forgetSiteButton->setText(tr("Forget this site"));
    m_forgetAllButton->setText(tr("Forget all sites"));
    m_permEmptyLabel->setText(tr("No site has stored permissions yet."));
    m_permEmptyLabel->setVisible(m_permOriginsWidget->count() == 0);
    for (int i = 0; i < 10; ++i) {
        m_permCombos[i]->blockSignals(true);
        m_permCombos[i]->setItemText(0, tr("Ask"));
        m_permCombos[i]->setItemText(1, tr("Allow"));
        m_permCombos[i]->setItemText(2, tr("Deny"));
        m_permCombos[i]->blockSignals(false);
    }

    // ---- Performance ----
    m_saverGroup->setTitle(tr("Data Saver"));
    m_dataSaverCheck->setText(tr("Data Saver"));
    m_blockImagesCheck->setText(tr("Block all images on sites without an exception"));
    m_thirdPartyImagesCheck->setText(tr("Also block third-party images"));
    m_dsExceptionsLabel->setText(tr("Sites exempt from Data Saver:"));
    m_dsExceptionEdit->setPlaceholderText(tr("example.com"));
    m_dsAddButton->setText(tr("Add"));
    m_dsRemoveButton->setText(tr("Remove"));
    m_engineGroup->setTitle(tr("Engine and system"));

    // ---- Downloads ----
    m_downloadsGroup->setTitle(tr("Downloads"));
    m_downloadDirLabel->setText(tr("Download folder"));
    m_downloadBrowseButton->setText(tr("Browse\u2026"));
    m_downloadAskCheck->setText(tr("Always ask where to save downloads"));

    // ---- Translation ----
    m_trServiceGroup->setTitle(tr("Translation service"));
    if (QLabel *notice = m_trServiceGroup->findChild<QLabel *>(QStringLiteral("trPrivacyNotice"))) {
        notice->setText(
            tr("Page translation uses a LibreTranslate-compatible service "
               "YOU configure — for example a self-hosted instance "
               "(http://localhost:5000) or any server you trust. N\u00d8R ships "
               "no translation cloud and performs no scraping.\n"
               "Text you translate is sent to this service, and ONLY when "
               "you explicitly choose Translate. Nothing is sent otherwise, "
               "there are no accounts and no telemetry. Plain http is "
               "allowed only for localhost."));
    }
    m_trEndpointLabel->setText(tr("Service address"));
    m_trKeyLabel->setText(tr("API key (optional, stored only on this device)"));
    m_trTestButton->setText(tr("Test"));
    m_trPrefsGroup->setTitle(tr("Translation preferences"));
    m_trTargetLabel->setText(tr("Target language"));
    m_trTargetCombo->setItemText(0, tr("Follow the interface language"));
    m_trOfferCheck->setText(
        tr("Offer to translate pages that appear to be in another language "
           "(still requires your click)"));
    m_trHistoryGroup->setTitle(tr("Translation history"));
    m_trHistoryCheck->setText(tr("Keep a history of page translations "
                                 "(address and languages only)"));
    m_trClearButton->setText(tr("Clear history"));
    refreshTranslationInfo();

    // ---- Languages ----
    m_languageGroup->setTitle(tr("Language"));
    m_languageLabel->setText(tr("Interface language"));
    m_languageHint->setText(
        tr("Arabic switches the whole interface to right-to-left. "
           "Full-page and selection translation live in the Translation "
           "section."));

    refreshPrivacyStats();
    refreshPerformanceInfo();
    refreshAboutInfo();
    updateRestartNotice();
}
