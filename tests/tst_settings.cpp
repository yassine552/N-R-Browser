// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit tests for the Settings Center persistence layer: the new AppConfig
// keys (fingerprint phases 1-5, appearance, startup behavior) round-trip,
// clamp and reset correctly, plus the pure UA-CH consistency helpers of
// the request interceptor.
#include <QtTest>

#include <QTemporaryDir>

#include <core/AppConfig.h>
#include <privacy/RequestInterceptor.h>

class TestSettings : public QObject
{
    Q_OBJECT

private slots:
    void newPrivacyKeysDefaultCorrectly();
    void privacyKeysRoundTrip();
    void appearanceKeysRoundTrip();
    void appearanceKeysClampCorruptValues();
    void startupBehaviorRoundTrip();
    void fingerprintExceptionsRoundTrip();
    void topSitesGridSettingsRoundTripAndClamp();
    void resetToDefaultsRestoresShippedState();
    void resetToDefaultsKeepsPromisedData();

    void chromiumMajorFromUserAgent();
    void clientHintsMatchUserAgent();
    void alignClientHintsRealignsOnlyBrands();

private:
    QString newIniPath();
};

static int s_counter = 0;

QString TestSettings::newIniPath()
{
    static QTemporaryDir dir;
    return dir.filePath(QStringLiteral("settings-%1.ini")
                            .arg(QString::number(++s_counter)));
}

void TestSettings::newPrivacyKeysDefaultCorrectly()
{
    AppConfig config(newIniPath());
    // Phases 1-2 (Brave-default-level techniques) ship ON; the
    // higher-risk options all ship OFF (research report Ch. 10).
    QVERIFY(config.audioFingerprintProtection());
    QVERIFY(config.navigatorClampProtection());
    QVERIFY(config.denyLocalFontEnumeration());
    QVERIFY(!config.fontWhitelistEnabled());
    QVERIFY(!config.disableWebgl2());
    QVERIFY(!config.letterboxingEnabled());
    QVERIFY(!config.softwareRenderingEnabled());
    QVERIFY(!config.utcTimezoneEnabled());
    QVERIFY(config.fingerprintExceptions().isEmpty());
    // Pre-existing protections keep their defaults.
    QVERIFY(config.canvasReadbackProtection());
    QVERIFY(config.webglFingerprintProtection());
}

void TestSettings::privacyKeysRoundTrip()
{
    AppConfig config(newIniPath());
    config.setAudioFingerprintProtection(false);
    config.setNavigatorClampProtection(false);
    config.setDenyLocalFontEnumeration(false);
    config.setFontWhitelistEnabled(true);
    config.setDisableWebgl2(true);
    config.setLetterboxingEnabled(true);
    config.setSoftwareRenderingEnabled(true);
    config.setUtcTimezoneEnabled(true);
    config.sync();

    AppConfig reloaded(config.filePath());
    QVERIFY(!reloaded.audioFingerprintProtection());
    QVERIFY(!reloaded.navigatorClampProtection());
    QVERIFY(!reloaded.denyLocalFontEnumeration());
    QVERIFY(reloaded.fontWhitelistEnabled());
    QVERIFY(reloaded.disableWebgl2());
    QVERIFY(reloaded.letterboxingEnabled());
    QVERIFY(reloaded.softwareRenderingEnabled());
    QVERIFY(reloaded.utcTimezoneEnabled());
}

void TestSettings::appearanceKeysRoundTrip()
{
    AppConfig config(newIniPath());
    QCOMPARE(config.accentColor(), QStringLiteral("violet"));
    QCOMPARE(config.uiFontScale(), 100);
    config.setAccentColor(QStringLiteral("teal"));
    config.setUiFontScale(115);
    config.sync();

    AppConfig reloaded(config.filePath());
    QCOMPARE(reloaded.accentColor(), QStringLiteral("teal"));
    QCOMPARE(reloaded.uiFontScale(), 115);
}

void TestSettings::appearanceKeysClampCorruptValues()
{
    AppConfig config(newIniPath());
    // Out-of-range font scale falls back into the readable band.
    config.setUiFontScale(500);
    QCOMPARE(config.uiFontScale(), 130);
    config.setUiFontScale(10);
    QCOMPARE(config.uiFontScale(), 85);
    // Unknown accent keys normalize to the default.
    config.setAccentColor(QStringLiteral("hotpink"));
    QCOMPARE(config.accentColor(), QStringLiteral("violet"));
    // A hand-corrupted ini value clamps on read.
    QSettings raw(config.filePath(), QSettings::IniFormat);
    raw.setValue(QStringLiteral("ui/fontScale"), 9); // corrupt
    raw.sync();
    QCOMPARE(config.uiFontScale(), 85);
}

void TestSettings::startupBehaviorRoundTrip()
{
    AppConfig config(newIniPath());
    QCOMPARE(config.startBehavior(), QStringLiteral("newtab"));
    config.setStartBehavior(QStringLiteral("homepage"));
    QCOMPARE(config.startBehavior(), QStringLiteral("homepage"));
    config.setStartBehavior(QStringLiteral("garbage"));
    QCOMPARE(config.startBehavior(), QStringLiteral("newtab"));
}

void TestSettings::fingerprintExceptionsRoundTrip()
{
    AppConfig config(newIniPath());
    const QStringList hosts{ QStringLiteral("maps.example.com"),
                             QStringLiteral("design.tools.io") };
    config.setFingerprintExceptions(hosts);
    config.sync();
    AppConfig reloaded(config.filePath());
    QCOMPARE(reloaded.fingerprintExceptions(), hosts);
}

void TestSettings::topSitesGridSettingsRoundTripAndClamp()
{
    const QString path = newIniPath();
    AppConfig config(path);
    QCOMPARE(config.newTabTopSitesCount(), 12);
    QCOMPARE(config.newTabTopSitesColumns(), 0);
    QCOMPARE(config.newTabTopSitesCardSize(), 1);
    QVERIFY(config.newTabTopSitesShowNames());
    QVERIFY(config.newTabTopSitesShowIcons());
    QVERIFY(config.newTabTopSitesHoverEffects());
    QVERIFY(config.newTabTopSitesManualOrder());

    for (int count : { 4, 6, 8, 10, 12, 16, 20, 24 }) {
        config.setNewTabTopSitesCount(count);
        QCOMPARE(config.newTabTopSitesCount(), count);
    }
    config.setNewTabTopSitesCount(15);
    QCOMPARE(config.newTabTopSitesCount(), 16);
    config.setNewTabTopSitesColumns(5);
    config.setNewTabTopSitesCardSize(2);
    config.setNewTabTopSitesShowNames(false);
    config.setNewTabTopSitesShowIcons(false);
    config.setNewTabTopSitesHoverEffects(false);
    config.setNewTabTopSitesManualOrder(false);
    config.sync();

    AppConfig reopened(path);
    QCOMPARE(reopened.newTabTopSitesCount(), 16);
    QCOMPARE(reopened.newTabTopSitesColumns(), 5);
    QCOMPARE(reopened.newTabTopSitesCardSize(), 2);
    QVERIFY(!reopened.newTabTopSitesShowNames());
    QVERIFY(!reopened.newTabTopSitesShowIcons());
    QVERIFY(!reopened.newTabTopSitesHoverEffects());
    QVERIFY(!reopened.newTabTopSitesManualOrder());

    reopened.setNewTabTopSitesColumns(7);
    reopened.setNewTabTopSitesCardSize(-1);
    QCOMPARE(reopened.newTabTopSitesColumns(), 0);
    QCOMPARE(reopened.newTabTopSitesCardSize(), 0);
}

void TestSettings::resetToDefaultsRestoresShippedState()
{
    AppConfig config(newIniPath());
    // Flip everything away from the defaults.
    config.setAudioFingerprintProtection(false);
    config.setNavigatorClampProtection(false);
    config.setCanvasReadbackProtection(false);
    config.setWebglFingerprintProtection(false);
    config.setBlockThirdPartyCookies(false);
    config.setDisableWebgl2(true);
    config.setLetterboxingEnabled(true);
    config.setUiTheme(QStringLiteral("light"));
    config.setAccentColor(QStringLiteral("rose"));
    config.setUiFontScale(130);
    config.setStartBehavior(QStringLiteral("homepage"));
    config.setHomePage(QStringLiteral("https://example.com/"));
    config.setNewTabBackgroundEnabled(false);
    config.setNewTabTopSitesCount(24);
    config.setNewTabTopSitesColumns(6);
    config.setNewTabTopSitesCardSize(2);
    config.setNewTabTopSitesShowNames(false);
    config.setNewTabTopSitesShowIcons(false);
    config.setNewTabTopSitesHoverEffects(false);
    config.setNewTabTopSitesManualOrder(false);
    config.setSearchEnginesJson(QStringLiteral("[{\"name\":\"X\",\"url\":\"https://x/?q=%s\"}]"));

    config.resetToDefaults();

    QVERIFY(config.audioFingerprintProtection());
    QVERIFY(config.navigatorClampProtection());
    QVERIFY(config.canvasReadbackProtection());
    QVERIFY(config.webglFingerprintProtection());
    QVERIFY(config.blockThirdPartyCookies());
    QVERIFY(!config.disableWebgl2());
    QVERIFY(!config.letterboxingEnabled());
    QCOMPARE(config.uiTheme(), QStringLiteral("system"));
    QCOMPARE(config.accentColor(), QStringLiteral("violet"));
    QCOMPARE(config.uiFontScale(), 100);
    QCOMPARE(config.startBehavior(), QStringLiteral("newtab"));
    QCOMPARE(config.homePage(), QStringLiteral("nor://newtab"));
    QVERIFY(config.newTabBackgroundEnabled());
    QCOMPARE(config.newTabTopSitesCount(), 12);
    QCOMPARE(config.newTabTopSitesColumns(), 0);
    QCOMPARE(config.newTabTopSitesCardSize(), 1);
    QVERIFY(config.newTabTopSitesShowNames());
    QVERIFY(config.newTabTopSitesShowIcons());
    QVERIFY(config.newTabTopSitesHoverEffects());
    QVERIFY(config.newTabTopSitesManualOrder());
    QVERIFY(config.searchEnginesJson().isEmpty()); // engines reset to shipped default
}

void TestSettings::resetToDefaultsKeepsPromisedData()
{
    AppConfig config(newIniPath());
    config.setLanguage(QStringLiteral("ar"));
    config.setWindowGeometry(QByteArray("geometry-bytes"));
    config.setCustomFilterLists(QStringList{ QStringLiteral("/tmp/my-list.txt") });
    config.setPermission(QStringLiteral("https://example.com"),
                        QStringLiteral("local-fonts"), QStringLiteral("allow"));

    config.resetToDefaults();

    // Promised keepers: language, geometry, custom filter lists, and
    // per-site permissions survive the reset.
    QCOMPARE(config.language(), QStringLiteral("ar"));
    QCOMPARE(config.windowGeometry(), QByteArray("geometry-bytes"));
    QCOMPARE(config.customFilterLists(), QStringList{ QStringLiteral("/tmp/my-list.txt") });
    QCOMPARE(config.permission(QStringLiteral("https://example.com"),
                               QStringLiteral("local-fonts")),
             QStringLiteral("allow"));
}

// ------------------------------------------------------ UA-CH helpers ----

void TestSettings::chromiumMajorFromUserAgent()
{
    QCOMPARE(RequestInterceptor::chromiumMajorFromUserAgent(
                 QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                                "(KHTML, like Gecko) Chrome/122.0.6261.171 Safari/537.36")),
             QStringLiteral("122"));
    // No Chrome token -> empty (nothing to align to).
    QVERIFY(RequestInterceptor::chromiumMajorFromUserAgent(
                QStringLiteral("Mozilla/5.0 Firefox/115.0")).isEmpty());
}

void TestSettings::clientHintsMatchUserAgent()
{
    const QString ua = QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) "
                                      "Chrome/122.0.6261.171 Safari/537.36");
    const QByteArray matching =
        QByteArray("\"Chromium\";v=\"122\", \"Google Chrome\";v=\"122.0.0.0\", "
                   "\"Not A(Brand\";v=\"99\"");
    QVERIFY(RequestInterceptor::clientHintsMatchUserAgent(matching, ua));

    const QByteArray mismatching =
        QByteArray("\"Chromium\";v=\"121\", \"Google Chrome\";v=\"121.0.0.0\", "
                   "\"Not A(Brand\";v=\"99\"");
    QVERIFY(!RequestInterceptor::clientHintsMatchUserAgent(mismatching, ua));

    // Non-Chromium UA: nothing to compare, treated as consistent.
    QVERIFY(RequestInterceptor::clientHintsMatchUserAgent(matching,
                                                          QStringLiteral("Mozilla/5.0 Firefox/115.0")));
    // No Chromium brand in the hints: nothing we understand, no rewrite.
    QVERIFY(RequestInterceptor::clientHintsMatchUserAgent(
        QByteArray("\"Not A(Brand\";v=\"99\""), ua));
}

void TestSettings::alignClientHintsRealignsOnlyBrands()
{
    const QString ua = QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) "
                                      "Chrome/122.0.6261.171 Safari/537.36");
    const QByteArray mismatching =
        QByteArray("\"Chromium\";v=\"121\", \"Google Chrome\";v=\"121.0.0.0\", "
                   "\"Not A(Brand\";v=\"99\"");
    const QByteArray aligned =
        RequestInterceptor::alignClientHintsToUserAgent(mismatching, ua);
    // Chromium + Google Chrome brands now carry the UA's major version.
    QVERIFY(aligned.contains("\"Chromium\";v=\"122\""));
    QVERIFY(aligned.contains("\"Google Chrome\";v=\"122.0.0.0\""));
    // GREASE brands are preserved untouched.
    QVERIFY(aligned.contains("\"Not A(Brand\";v=\"99\""));

    // A consistent list is returned unchanged (the no-op guarantee).
    const QByteArray matching =
        QByteArray("\"Chromium\";v=\"122\", \"Not A(Brand\";v=\"99\"");
    QCOMPARE(RequestInterceptor::alignClientHintsToUserAgent(matching, ua), matching);
}

QTEST_MAIN(TestSettings)
#include "tst_settings.moc"
