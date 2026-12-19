// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit tests for the early Chromium-flag computation (ChromiumFlags):
// switch merging, policy reading from the settings file, the fontconfig
// profile generation, and the platform-support predicates. This pins the
// exact switches the research report verified against Chromium 122.
#include <QtTest>

#include <core/ChromiumFlags.h>

#include <QCoreApplication>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

using ChromiumFlags::Policy;

class TestChromiumFlags : public QObject
{
    Q_OBJECT

private slots:
    void defaultPolicyMatchesShippedDefaults();
    void readPolicyReadsEveryKey();
    void mergeAddsNothingWhenAllOff();
    void mergeAddsWebrtcOnly();
    void mergeAddsWebgl2AndGpuTogether();
    void mergeNeverDuplicatesExistingFlags();
    void mergeRespectsUserSetFlagsWithSpacing();
    void mergeKeepsUnrelatedFlags();
    void appliedPolicyDefaultsBeforeApply();
    void fontconfigProfileHasExpectedContent();
    void fontconfigProfileIsRewritable();
    // SEC-01 regression: execute the REAL production early-privacy path
    // (ChromiumFlags::applyEarlyPrivacyEnvironment) against a temporary
    // seeded settings file.
    void earlyPrivacyUsesCanonicalSettingsFile();

private:
    QString writeSettings(const QString &key, const QVariant &value);
};

QString TestChromiumFlags::writeSettings(const QString &key, const QVariant &value)
{
    // Dedicated ini so tests never touch the developer's real config.
    static QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("flags.ini"));
    QSettings settings(path, QSettings::IniFormat);
    settings.setValue(key, value);
    settings.sync();
    return path;
}

void TestChromiumFlags::defaultPolicyMatchesShippedDefaults()
{
    // A settings file with NO privacy keys yields the shipped defaults:
    // WebRTC restriction on, everything riskier off (research report
    // Ch. 10 — the "no fork" defaults).
    QTemporaryDir dir;
    QSettings settings(dir.filePath(QStringLiteral("empty.ini")), QSettings::IniFormat);
    const Policy p = ChromiumFlags::readPolicy(settings);
    QVERIFY(p.webrtcPublicIpOnly);
    QVERIFY(!p.disableWebgl2);
    QVERIFY(!p.softwareRendering);
    QVERIFY(!p.utcTimezone);
    QVERIFY(!p.fontWhitelist);
}

void TestChromiumFlags::readPolicyReadsEveryKey()
{
    const QString path = writeSettings(QStringLiteral("privacy/disableWebgl2"), true);
    QSettings s1(path, QSettings::IniFormat);
    s1.setValue(QStringLiteral("experimental/softwareRendering"), true);
    s1.setValue(QStringLiteral("experimental/utcTimezone"), true);
    s1.setValue(QStringLiteral("privacy/fontWhitelistEnabled"), true);
    s1.setValue(QStringLiteral("privacy/webrtcPublicIpOnly"), false);
    s1.sync();
    QSettings settings(path, QSettings::IniFormat);
    const Policy p = ChromiumFlags::readPolicy(settings);
    QVERIFY(p.disableWebgl2);
    QVERIFY(p.softwareRendering);
    QVERIFY(p.utcTimezone);
    QVERIFY(p.fontWhitelist);
    QVERIFY(!p.webrtcPublicIpOnly);
}

void TestChromiumFlags::mergeAddsNothingWhenAllOff()
{
    Policy p;
    p.webrtcPublicIpOnly = false;
    QCOMPARE(ChromiumFlags::computeFlagsValue(p, QByteArray()),
             QByteArray());
    QCOMPARE(ChromiumFlags::computeFlagsValue(p, QByteArray("--user-flag=1")),
             QByteArray("--user-flag=1"));
}

void TestChromiumFlags::mergeAddsWebrtcOnly()
{
    Policy p;
    p.webrtcPublicIpOnly = true;
    QCOMPARE(ChromiumFlags::computeFlagsValue(p, QByteArray()),
             QByteArray("--webrtc-ip-handling-policy=default_public_interface_only"));
}

void TestChromiumFlags::mergeAddsWebgl2AndGpuTogether()
{
    Policy p;
    p.disableWebgl2 = true;
    p.softwareRendering = true;
    const QByteArray merged = ChromiumFlags::computeFlagsValue(p, QByteArray());
    QVERIFY(merged.contains("--disable-webgl2"));
    QVERIFY(merged.contains("--disable-gpu"));
    // The exact verified switch names from Chromium 122.
    QVERIFY(merged.contains("--webrtc-ip-handling-policy=default_public_interface_only"));
}

void TestChromiumFlags::mergeNeverDuplicatesExistingFlags()
{
    Policy p;
    const QByteArray existing =
            QByteArray("--webrtc-ip-handling-policy=default_public_interface_only "
                       "--disable-webgl2");
    // Already present (both set): nothing added, order preserved.
    p.webrtcPublicIpOnly = true;
    p.disableWebgl2 = true;
    QCOMPARE(ChromiumFlags::computeFlagsValue(p, existing), existing);
    // Present with a VALUE (e.g. the user set a different webrtc policy):
    // still no duplicate.
    const QByteArray withValue =
            QByteArray("--webrtc-ip-handling-policy=disable_non_proxied_udp");
    p.disableWebgl2 = false;
    QCOMPARE(ChromiumFlags::computeFlagsValue(p, withValue), withValue);
}

void TestChromiumFlags::mergeRespectsUserSetFlagsWithSpacing()
{
    Policy p;
    p.softwareRendering = true;
    // Extra whitespace between switches must not confuse the tokenizer.
    const QByteArray existing =
            QByteArray("  --user-flag=1   --disable-gpu  ");
    const QByteArray merged = ChromiumFlags::computeFlagsValue(p, existing);
    QCOMPARE(merged.count("--disable-gpu"), 1);
}

void TestChromiumFlags::mergeKeepsUnrelatedFlags()
{
    Policy p;
    p.disableWebgl2 = true;
    const QByteArray existing = QByteArray("--ignore-gpu-blocklist --disable-dev-shm-usage");
    const QByteArray merged = ChromiumFlags::computeFlagsValue(p, existing);
    QVERIFY(merged.startsWith(existing));
    QVERIFY(merged.endsWith("--disable-webgl2"));
}

void TestChromiumFlags::appliedPolicyDefaultsBeforeApply()
{
    // Before main() calls applyEarlyPrivacyEnvironment(), the applied
    // snapshot is the default policy (tests never call the applier).
    const Policy &applied = ChromiumFlags::appliedPolicy();
    QVERIFY(!applied.disableWebgl2);
    QVERIFY(!applied.softwareRendering);
    QVERIFY(!applied.utcTimezone);
    QVERIFY(!applied.fontWhitelist);
}

void TestChromiumFlags::fontconfigProfileHasExpectedContent()
{
    QTemporaryDir dir;
    const QString path = ChromiumFlags::writeFontconfigProfile(dir.path());
    if (!ChromiumFlags::fontWhitelistSupported()) {
        QVERIFY(path.isEmpty()); // non-Linux: not supported, nothing written
        return;
    }
    QVERIFY(!path.isEmpty());
    QVERIFY(path.endsWith(QStringLiteral("nor-fonts.conf")));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString xml = QString::fromUtf8(file.readAll());
    // Keeps the system configuration (rendering unchanged)...
    QVERIFY(xml.contains(QLatin1String("/etc/fonts/fonts.conf")));
    // ...but rejects the per-user font collections (the fingerprinting
    // entropy): both common user font directories.
    QVERIFY(xml.contains(QLatin1String(".fonts/*")));
    QVERIFY(xml.contains(QLatin1String(".local/share/fonts/*")));
    // And it is valid XML with a fontconfig root.
    QVERIFY(xml.startsWith(QLatin1String("<?xml")));
    QVERIFY(xml.contains(QLatin1String("<fontconfig>")));
}

void TestChromiumFlags::fontconfigProfileIsRewritable()
{
    QTemporaryDir dir;
    const QString first = ChromiumFlags::writeFontconfigProfile(dir.path());
    if (first.isEmpty())
        return; // platform without fontconfig support
    // A second write (settings change) overwrites cleanly: same path,
    // parseable content.
    const QString second = ChromiumFlags::writeFontconfigProfile(dir.path());
    QCOMPARE(first, second);
    QFile file(second);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.readAll().contains("fontconfig"));
}

// ------------------------------------------------------- SEC-01 regression

namespace {
// Saves and restores every environment variable the early privacy setup
// touches, so this test can run the production path safely in-process.
class EnvGuard
{
public:
    EnvGuard()
        : m_xdgConfig(qgetenv("XDG_CONFIG_HOME"))
        , m_flags(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"))
        , m_tz(qgetenv("TZ"))
        , m_fontconfig(qgetenv("FONTCONFIG_FILE"))
    {
    }
    ~EnvGuard()
    {
        restore(m_xdgConfig, "XDG_CONFIG_HOME");
        restore(m_flags, "QTWEBENGINE_CHROMIUM_FLAGS");
        restore(m_tz, "TZ");
        restore(m_fontconfig, "FONTCONFIG_FILE");
    }

private:
    static void restore(const QByteArray &value, const char *name)
    {
        if (value.isEmpty())
            qunsetenv(name);
        else
            qputenv(name, value);
    }

    QByteArray m_xdgConfig, m_flags, m_tz, m_fontconfig;
};
} // namespace

void TestChromiumFlags::earlyPrivacyUsesCanonicalSettingsFile()
{
    // SEC-01 (audit §9): applyEarlyPrivacyEnvironment() constructs a
    // default QSettings and resolves QStandardPaths::AppConfigLocation —
    // both derive their path from the organization/application names.
    // main() used to call it before setting those names, so the five
    // restart-required privacy toggles were read from a phantom file and
    // never took effect. This test executes the REAL production path the
    // same way the fixed main() does: names first, then the call, against
    // a seeded temporary settings file.
    EnvGuard guard;

    // Same naming main() applies before the early flags run.
    QCoreApplication::setOrganizationName(QStringLiteral("NOR"));
    QCoreApplication::setApplicationName(QStringLiteral("nor-browser"));

    // ---- Phase A: non-default values seeded into the canonical file ----
    {
        QTemporaryDir seeded;
        qputenv("XDG_CONFIG_HOME",
                seeded.filePath(QStringLiteral("config")).toUtf8());

        // Seed the canonical settings file through a default-constructed
        // QSettings — the exact construction the production path uses.
        {
            QSettings canonical;
#ifdef Q_OS_WIN
            // On Windows the native QSettings format is the REGISTRY: the
            // canonical location is HKCU\Software\NOR\nor-browser
            // (fileName() spells it with backslashes), and the production
            // path reads the exact same location. XDG_CONFIG_HOME cannot
            // redirect the native format, so the isolation the Linux run
            // gets from the temporary dir is replaced by starting from a
            // pristine registry state here (and clearing again in Phase B).
            QVERIFY2(canonical.fileName().endsWith(QLatin1String("\\NOR\\nor-browser")),
                     qPrintable(canonical.fileName()));
            canonical.clear();
            canonical.sync();
#else
            // The canonical file is the user's real NOR/nor-browser.conf,
            // exactly what AppConfig persists to.
            QVERIFY2(canonical.fileName().endsWith(QLatin1String("/NOR/nor-browser.conf")),
                     qPrintable(canonical.fileName()));
#endif
            canonical.setValue(QStringLiteral("privacy/webrtcPublicIpOnly"), false);
            canonical.setValue(QStringLiteral("privacy/disableWebgl2"), true);
            canonical.setValue(QStringLiteral("experimental/softwareRendering"), true);
            canonical.setValue(QStringLiteral("experimental/utcTimezone"), true);
            canonical.setValue(QStringLiteral("privacy/fontWhitelistEnabled"), true);
            canonical.sync();
        }

        qunsetenv("QTWEBENGINE_CHROMIUM_FLAGS");
        qunsetenv("TZ");
        qunsetenv("FONTCONFIG_FILE");

        // The production call from main() (applyEarlyChromiumPrivacyFlags
        // is a thin wrapper around exactly this).
        ChromiumFlags::applyEarlyPrivacyEnvironment();

        // Every seeded value is honoured — proof the early path read the
        // canonical file, not a phantom location.
        const Policy applied = ChromiumFlags::appliedPolicy();
        QCOMPARE(applied.webrtcPublicIpOnly, false);
        QCOMPARE(applied.disableWebgl2, true);
        QCOMPARE(applied.softwareRendering, true);
        QCOMPARE(applied.utcTimezone, true);
        QCOMPARE(applied.fontWhitelist, true);

        // The exported Chromium environment matches the seeded policy.
        const QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
        QVERIFY(!flags.contains("webrtc-ip-handling-policy")); // turned OFF
        QVERIFY(flags.contains("--disable-webgl2"));
        QVERIFY(flags.contains("--disable-gpu"));
        if (ChromiumFlags::utcTimezoneSupported())
            QCOMPARE(qgetenv("TZ"), QByteArrayLiteral("UTC"));
        if (ChromiumFlags::fontWhitelistSupported()) {
            // The fontconfig profile lands in the SAME canonical config
            // location the settings file lives in.
            const QString expected =
                QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                + QStringLiteral("/nor-fonts.conf");
            QCOMPARE(QString::fromLocal8Bit(qgetenv("FONTCONFIG_FILE")), expected);
            QVERIFY(QFile::exists(expected));
        }
    }

    // ---- Phase B: absent settings keep the shipped defaults intact ----
    {
        QTemporaryDir fresh;
        qputenv("XDG_CONFIG_HOME",
                fresh.filePath(QStringLiteral("config")).toUtf8());
#ifdef Q_OS_WIN
        // "Absent settings" on Windows means the registry keys Phase A
        // seeded are gone (XDG_CONFIG_HOME does not redirect the native
        // format on this platform).
        {
            QSettings clean;
            clean.clear();
            clean.sync();
        }
#endif
        qunsetenv("QTWEBENGINE_CHROMIUM_FLAGS");
        qunsetenv("TZ");
        qunsetenv("FONTCONFIG_FILE");

        ChromiumFlags::applyEarlyPrivacyEnvironment();

        const Policy defaults = ChromiumFlags::appliedPolicy();
        QCOMPARE(defaults.webrtcPublicIpOnly, true);   // shipped default: ON
        QCOMPARE(defaults.disableWebgl2, false);
        QCOMPARE(defaults.softwareRendering, false);
        QCOMPARE(defaults.utcTimezone, false);
        QCOMPARE(defaults.fontWhitelist, false);
        QCOMPARE(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"),
                 QByteArrayLiteral("--webrtc-ip-handling-policy=default_public_interface_only"));
    }
}

QTEST_MAIN(TestChromiumFlags)
#include "tst_chromiumflags.moc"
