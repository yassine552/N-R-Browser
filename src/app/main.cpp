// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <app/BrowserApplication.h>
#include <core/ChromiumFlags.h>
#include <core/LanguageManager.h>
#include <engine/NewTabSchemeHandler.h>
#include <core/Paths.h>
#include <ui/Theme.h>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFontDatabase>
#include <QSettings>
#include <QUrl>

namespace {
// Chromium-level privacy decisions (WebRTC IP policy, WebGL 2 removal,
// software rendering, UTC timezone, fontconfig profile) must be made
// BEFORE the WebEngine spins up (it initializes with QApplication). The
// logic lives in ChromiumFlags (unit-tested); this thin wrapper keeps
// main() readable.
void applyEarlyChromiumPrivacyFlags()
{
    ChromiumFlags::applyEarlyPrivacyEnvironment();
}
} // namespace

int main(int argc, char *argv[])
{
    // Custom URL schemes must be registered before QApplication exists.
    NewTabSchemeHandler::registerNorScheme();

    // SEC-01 (audit §9): organization + application names must be set
    // BEFORE applyEarlyChromiumPrivacyFlags() runs — it constructs a
    // default QSettings and resolves QStandardPaths::AppConfigLocation,
    // and both pick their location from these names. With them unset the
    // early privacy flags read a phantom settings file instead of the
    // user's real NOR/nor-browser.conf, so all five restart-required
    // privacy toggles silently never took effect. Both setters are
    // static and explicitly legal before QApplication exists.
    QCoreApplication::setOrganizationName(QStringLiteral("NOR"));
    QCoreApplication::setApplicationName(QStringLiteral("nor-browser"));

    // Chromium-level privacy flags must be set before the WebEngine spins
    // up (it initializes with QApplication).
    applyEarlyChromiumPrivacyFlags();

    QApplication app(argc, argv);
    QApplication::setApplicationDisplayName(QStringLiteral("NØR Browser"));
    QApplication::setApplicationVersion(QStringLiteral(NOR_VERSION));
    // Quit is managed by BrowserApplication (private windows may outlive
    // regular ones).
    QApplication::setQuitOnLastWindowClosed(false);

    // Bundled fonts keep the Arabic UI readable even on systems without
    // Arabic fonts (widgets pick them up via font fallback).
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/NotoSansArabic-Regular.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/NotoNaskhArabic-Regular.ttf"));

    // Deferred site-storage wipe requested via "Clear browsing data".
    // Runs before any profile exists (see Paths::applyPendingSiteStorageWipe).
    Paths::applyPendingSiteStorageWipe();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("NØR Browser — private by design."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("url"),
                                 QStringLiteral("Address or search term to open."));
    QCommandLineOption privateOption(QStringList{ QStringLiteral("p"), QStringLiteral("private") },
                                      QStringLiteral("Start a private window."));
    QCommandLineOption smokeOption(QStringList{ QStringLiteral("smoke") },
                                   QStringLiteral("Run the navigation smoke test against a local test server base URL."),
                                   QStringLiteral("baseUrl"));
    QCommandLineOption smokePrivateOption(QStringList{ QStringLiteral("smoke-private") },
                                          QStringLiteral("Run the private-browsing smoke test."),
                                          QStringLiteral("baseUrl"));
    QCommandLineOption smokeHttpsOption(QStringList{ QStringLiteral("smoke-https") },
                                        QStringLiteral("Load one real HTTPS URL and report the result."),
                                        QStringLiteral("url"));
    QCommandLineOption smokeLanguageOption(QStringList{ QStringLiteral("smoke-language") },
                                           QStringLiteral("Test EN -> AR -> FR switching; saves screenshots into <dir>."),
                                           QStringLiteral("dir"));
    QCommandLineOption smokeDownloadOption(QStringList{ QStringLiteral("smoke-download") },
                                           QStringLiteral("Test the download flow against a local test server base URL."),
                                           QStringLiteral("baseUrl"));
    QCommandLineOption smokeCosmeticOption(QStringList{ QStringLiteral("smoke-cosmetic") },
                                          QStringLiteral("Test cosmetic ad filtering (element hiding) against a local test server base URL."),
                                          QStringLiteral("baseUrl"));
    QCommandLineOption smokeTlsBadOption(QStringList{ QStringLiteral("smoke-tls-bad") },
                                         QStringLiteral("A HTTPS URL with an invalid certificate must be rejected; a valid HTTPS URL must still load."),
                                         QStringLiteral("url"));
    QCommandLineOption smokeBlockingOption(QStringList{ QStringLiteral("smoke-blocking") },
                                           QStringLiteral("End-to-end ad/tracker blocking test: engine decisions + interceptor on a live page. Takes the local test-server base URL; pass EasyList/EasyPrivacy files via --smoke-easylist/--smoke-easyprivacy."),
                                           QStringLiteral("baseUrl"));
    QCommandLineOption smokeEasyListOption(QStringList{ QStringLiteral("smoke-easylist") },
                                           QStringLiteral("Path to a real easylist.txt for --smoke-blocking."),
                                           QStringLiteral("path"));
    QCommandLineOption smokeEasyPrivacyOption(QStringList{ QStringLiteral("smoke-easyprivacy") },
                                              QStringLiteral("Path to a real easyprivacy.txt for --smoke-blocking."),
                                              QStringLiteral("path"));
    QCommandLineOption smokePrivacyOption(QStringList{ QStringLiteral("smoke-privacy") },
                                          QStringLiteral("Privacy hardening test: DNT/GPC headers, unified User-Agent and third-party cookie blocking against a local test server base URL."),
                                          QStringLiteral("baseUrl"));
    QCommandLineOption smokeFingerprintOption(QStringList{ QStringLiteral("smoke-fingerprint") },
                                              QStringLiteral("Fingerprint shield test: canvas readback noise/determinism, WebGL debug-renderer masking (WebGL stays enabled), tainted-canvas errors, WebAudio farbling, navigator clamps, local-font denial, per-site and private-window keys against a local test server base URL."),
                                              QStringLiteral("baseUrl"));
    QCommandLineOption smokeWebgl2Option(QStringList{ QStringLiteral("smoke-webgl2") },
                                         QStringLiteral("Phase 4 test (launch with privacy/disableWebgl2=true in the settings): WebGL 1 must still work while WebGL 2 is disabled. Takes the local test-server base URL."),
                                         QStringLiteral("baseUrl"));
    QCommandLineOption smokeTranslationOption(QStringList{ QStringLiteral("smoke-translation") },
                                              QStringLiteral("Translation end-to-end test against the local LibreTranslate mock: refuse without a configured service, full-page translation, translate=no respected, restore, RTL handling, metadata-only history. Takes the local test-server base URL."),
                                              QStringLiteral("baseUrl"));
    QCommandLineOption smokeTopSitesOption(QStringList{ QStringLiteral("smoke-topsites") },
                                           QStringLiteral("Top Sites end-to-end test: empty-state, frecency ranking, pin/edit/remove, private isolation, clear-history, viewport (no status bar) and tab-switch flash. Takes the local test-server base URL; screenshots go to --screenshot."),
                                           QStringLiteral("baseUrl"));
    QCommandLineOption smokeChromeOption(QStringList{ QStringLiteral("smoke-chrome") },
                                         QStringLiteral("Chrome appearance matrix at 1366x768: new tab, many tabs, tab context menu, settings/downloads/bookmarks dialogs, fullscreen, AR/FR, resize, private window. Saves screenshots into <dir>."),
                                         QStringLiteral("dir"));
    QCommandLineOption smokeNewTabOption(QStringList{ QStringLiteral("smoke-newtab") },
                                         QStringLiteral("New Tab experience matrix at 1366x768: backgrounds (dark/light/busy/custom), blur on/off, search focus stability, customization panel, solid color, reset, AR/FR, and title-sync consistency. Saves screenshots into <dir>."),
                                         QStringLiteral("dir"));
    QCommandLineOption smokeShowcaseOption(QStringList{ QStringLiteral("smoke-showcase") },
                                           QStringLiteral("Polish showcase matrix at 1366x768 with SEEDED history + favicons: every bundled background family with real Top-Sites tiles, no-duplicate guarantee, offline search suggestions open over glass, customize panel, solid mode and AR/FR. Saves screenshots into <dir>."),
                                           QStringLiteral("dir"));
    QCommandLineOption smokeTabsOption(QStringList{ QStringLiteral("smoke-tabs") },
                                        QStringLiteral("Tab management end-to-end against a local test server base URL: X-button and middle-click closing, Ctrl+T / Ctrl+W / Ctrl+Shift+T, neighbor selection, last-tab window handling, close-button lifetime, clean JS console."),
                                        QStringLiteral("baseUrl"));
    QCommandLineOption smokeConsoleOption(QStringList{ QStringLiteral("smoke-console") },
                                          QStringLiteral("JavaScript console end-to-end against a local test server base URL: the legacy-jQuery fixture's site-side errors must be surfaced (not swallowed) while its native controls keep working, and nor://newtab must stay error-free."),
                                          QStringLiteral("baseUrl"));
    QCommandLineOption smokePersistOption(QStringList{ QStringLiteral("smoke-persist") },
                                          QStringLiteral("Restart persistence. Run with phase 'seed' on a fresh profile to apply a pinned shortcut and a background through the real New Tab page, then re-run the browser with phase 'verify' on the same profile home to check both survived the restart."),
                                          QStringLiteral("phase"));
    QCommandLineOption smokeSafeBrowsingOption(
        QStringList{ QStringLiteral("smoke-safebrowsing") },
        QStringLiteral("Safe Browsing end-to-end against a local test server base URL: a custom rule for the reserved test host blocked.example.org must block direct navigation, link clicks, redirects, popups/new tabs and iframes (private windows included), show the branded nor://blocked page with working Back/Home buttons, respect the whitelist and the master switch, and increment statistics. Saves a screenshot when a second value (a directory) is given."),
        QStringLiteral("baseUrl"));
    QCommandLineOption screenshotOption(QStringList{ QStringLiteral("screenshot") },
                                        QStringLiteral("Save a window screenshot (used with --smoke)."),
                                        QStringLiteral("path"));
    parser.addOptions({ privateOption, smokeOption, smokePrivateOption, smokeHttpsOption,
                        smokeLanguageOption, smokeDownloadOption, smokeCosmeticOption,
                        smokeTlsBadOption, smokeBlockingOption, smokeEasyListOption,
                        smokeEasyPrivacyOption, smokePrivacyOption, smokeFingerprintOption,
                        smokeWebgl2Option, smokeTranslationOption,
                        smokeTopSitesOption,
                        smokeChromeOption, smokeNewTabOption, smokeShowcaseOption,
                        smokeTabsOption, smokeConsoleOption, smokePersistOption,
                        smokeSafeBrowsingOption,
                        screenshotOption });
    parser.process(app);

    Theme::apply();

    auto *nor = new BrowserApplication();

    // "Match my desktop theme": follow the freedesktop color-scheme
    // portal live (and re-style instantly when it flips).
    Theme::watchSystemScheme(nor);

    if (parser.isSet(smokeOption)) {
        const int rc = nor->runSmokeNavigation(parser.value(smokeOption),
                                               parser.value(screenshotOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokePrivateOption)) {
        const int rc = nor->runSmokePrivate(parser.value(smokePrivateOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeHttpsOption)) {
        const int rc = nor->runSmokeHttps(QUrl(parser.value(smokeHttpsOption)));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeDownloadOption)) {
        const int rc = nor->runSmokeDownload(parser.value(smokeDownloadOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeCosmeticOption)) {
        const int rc = nor->runSmokeCosmetic(parser.value(smokeCosmeticOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeTlsBadOption)) {
        const QUrl tlsUrl(parser.value(smokeTlsBadOption));
        const QUrl goodUrl = QUrl::fromUserInput(
            QStringLiteral("https://example.com"));
        const int rc = nor->runSmokeTlsBad(tlsUrl, goodUrl);
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeBlockingOption)) {
        const int rc = nor->runSmokeBlocking(parser.value(smokeBlockingOption),
                                             parser.value(smokeEasyListOption),
                                             parser.value(smokeEasyPrivacyOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokePrivacyOption)) {
        const int rc = nor->runSmokePrivacy(parser.value(smokePrivacyOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeFingerprintOption)) {
        const int rc = nor->runSmokeFingerprint(parser.value(smokeFingerprintOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeWebgl2Option)) {
        const int rc = nor->runSmokeWebgl2(parser.value(smokeWebgl2Option));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeTranslationOption)) {
        const int rc = nor->runSmokeTranslation(parser.value(smokeTranslationOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeLanguageOption)) {
        const int rc = nor->runSmokeLanguage(parser.value(smokeLanguageOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeTopSitesOption)) {
        const int rc = nor->runSmokeTopSites(parser.value(smokeTopSitesOption),
                                             parser.value(screenshotOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeChromeOption)) {
        const int rc = nor->runSmokeChrome(parser.value(smokeChromeOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeNewTabOption)) {
        const int rc = nor->runSmokeNewTab(parser.value(smokeNewTabOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeShowcaseOption)) {
        const int rc = nor->runSmokeShowcase(parser.value(smokeShowcaseOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeTabsOption)) {
        const int rc = nor->runSmokeTabs(parser.value(smokeTabsOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeConsoleOption)) {
        const int rc = nor->runSmokeConsole(parser.value(smokeConsoleOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokePersistOption)) {
        const int rc = nor->runSmokePersist(parser.value(smokePersistOption));
        delete nor;
        return rc;
    }
    if (parser.isSet(smokeSafeBrowsingOption)) {
        const QStringList sbValues = parser.values(smokeSafeBrowsingOption);
        const int rc = nor->runSmokeSafeBrowsing(
            sbValues.value(0),
            sbValues.value(1));
        delete nor;
        return rc;
    }

    QUrl startUrl;
    const QStringList args = parser.positionalArguments();
    if (!args.isEmpty())
        startUrl = QUrl::fromUserInput(args.first());

    nor->initialize(startUrl, parser.isSet(privateOption));
    const int rc = app.exec();
    delete nor; // windows and profiles die in a safe order here
    return rc;
}
