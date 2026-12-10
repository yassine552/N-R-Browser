// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit tests for the early Chromium-flag computation (ChromiumFlags):
// switch merging, policy reading from the settings file, the fontconfig
// profile generation, and the platform-support predicates. This pins the
// exact switches the research report verified against Chromium 122.
#include <QtTest>

#include <core/ChromiumFlags.h>

#include <QFile>
#include <QSettings>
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

QTEST_MAIN(TestChromiumFlags)
#include "tst_chromiumflags.moc"
