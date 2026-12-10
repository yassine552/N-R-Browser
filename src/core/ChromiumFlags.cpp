// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <core/ChromiumFlags.h>

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>

namespace ChromiumFlags
{

namespace {
const char kKeyWebrtc[] = "privacy/webrtcPublicIpOnly";
const char kKeyDisableWebgl2[] = "privacy/disableWebgl2";
const char kKeySoftwareRendering[] = "experimental/softwareRendering";
const char kKeyUtcTimezone[] = "experimental/utcTimezone";
const char kKeyFontWhitelist[] = "privacy/fontWhitelistEnabled";

// Each entry: full switch text (as it appears on the command line).
const char kFlagWebrtc[] = "--webrtc-ip-handling-policy=default_public_interface_only";
const char kFlagDisableWebgl2[] = "--disable-webgl2";
const char kFlagDisableGpu[] = "--disable-gpu";

bool valueIsTrueByDefault(QSettings &settings, const char *key, bool fallback)
{
    // Missing key = default (the ini may predate the feature).
    if (!settings.contains(QLatin1String(key)))
        return fallback;
    return settings.value(QLatin1String(key), fallback).toBool();
}

// The policy that was actually applied at process start (see
// appliedPolicy()). Written once by applyEarlyPrivacyEnvironment.
Policy g_appliedPolicy = {};
bool g_appliedCaptured = false;
} // namespace

Policy readPolicy(QSettings &settings)
{
    Policy p;
    p.webrtcPublicIpOnly = valueIsTrueByDefault(settings, kKeyWebrtc, true);
    p.disableWebgl2 = valueIsTrueByDefault(settings, kKeyDisableWebgl2, false);
    p.softwareRendering = valueIsTrueByDefault(settings, kKeySoftwareRendering, false);
    p.utcTimezone = valueIsTrueByDefault(settings, kKeyUtcTimezone, false);
    p.fontWhitelist = valueIsTrueByDefault(settings, kKeyFontWhitelist, false);
    return p;
}

QByteArray computeFlagsValue(const Policy &policy, const QByteArray &current)
{
    QList<QByteArray> wanted;
    if (policy.webrtcPublicIpOnly)
        wanted << QByteArray(kFlagWebrtc);
    if (policy.disableWebgl2)
        wanted << QByteArray(kFlagDisableWebgl2);
    if (policy.softwareRendering)
        wanted << QByteArray(kFlagDisableGpu);

    // Tokenize the existing value so "already present" survives spacing
    // differences. Switches are identified by NAME (the part before '='):
    // a user who set her own --webrtc-ip-handling-policy value keeps it.
    const QList<QByteArray> existing = current.split(' ');
    auto switchName = [](const QByteArray &flag) {
        const int eq = flag.indexOf('=');
        return eq < 0 ? flag : flag.left(eq);
    };

    QByteArray merged = current;
    for (const QByteArray &flag : wanted) {
        const QByteArray name = switchName(flag);
        bool present = false;
        for (const QByteArray &tok : existing) {
            if (tok == flag || switchName(tok) == name) {
                present = true;
                break;
            }
        }
        if (present)
            continue;
        if (!merged.isEmpty() && !merged.endsWith(' '))
            merged += ' ';
        merged += flag;
    }
    return merged;
}

bool fontWhitelistSupported()
{
#if defined(Q_OS_LINUX)
    return true;
#else
    return false;
#endif
}

bool utcTimezoneSupported()
{
#if defined(Q_OS_UNIX)
    return true;
#else
    return false;
#endif
}

QString writeFontconfigProfile(const QString &targetDir)
{
    if (!fontWhitelistSupported())
        return QString();
    QDir dir(targetDir);
    if (!dir.mkpath(QStringLiteral(".")))
        return QString();
    const QString path = dir.filePath(QStringLiteral("nor-fonts.conf"));

    // Strategy (the Tor-browser idea implemented at the process boundary):
    // keep the ENTIRE system font configuration — aliases, substitutions,
    // hinting, lang coverage — but hide the per-user font collections
    // (~/.fonts, ~/.local/share/fonts). Those are the fonts that carry
    // fingerprinting entropy; system defaults stay, so rendering is
    // unchanged for everyone who never installed fonts by hand.
    const QString home = QDir::homePath();
    QString xml = QStringLiteral(
        "<?xml version=\"1.0\"?>\n"
        "<!DOCTYPE fontconfig SYSTEM \"urn:fontconfig:fonts.dtd\">\n"
        "<!-- N\u00d8R Browser: restricted font profile (Settings > Privacy >\n"
        "     Font fingerprint protection). Generated file — edits are\n"
        "     overwritten when the setting is reapplied. -->\n"
        "<fontconfig>\n"
        "  <include ignore_missing=\"yes\">/etc/fonts/fonts.conf</include>\n"
        "  <selectfont>\n"
        "    <rejectfont>\n"
        "      <glob>%1/.fonts/*</glob>\n"
        "      <glob>%1/.local/share/fonts/*</glob>\n"
        "    </rejectfont>\n"
        "  </selectfont>\n"
        "</fontconfig>\n").arg(home);

    // SEC: QSaveFile = atomic temp+rename, and it refuses to follow a
    // pre-existing symlink at the target path (a swapped-in symlink must
    // never clobber an arbitrary file with this XML).
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return QString();
    file.write(xml.toUtf8());
    if (!file.commit())
        return QString();
    return path;
}

void applyEarlyPrivacyEnvironment()
{
    QSettings settings;
    const Policy policy = readPolicy(settings);
    g_appliedPolicy = policy;
    g_appliedCaptured = true;

    // 1) Chromium switches.
    const QByteArray merged = computeFlagsValue(policy, qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"));
    if (!merged.isEmpty())
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", merged);

    // 2) UTC timezone (Linux experiment): set before the engine's ICU
    //    resolves the local zone. Pages then report UTC; the browser UI
    //    has no clock, but download timestamps follow UTC too (documented).
    if (policy.utcTimezone && utcTimezoneSupported())
        qputenv("TZ", "UTC");

    // 3) Restricted fontconfig profile (Linux): FONTCONFIG_FILE must be
    //    set before any renderer spawns (they inherit the environment).
    if (policy.fontWhitelist && fontWhitelistSupported()) {
        const QString configDir =
            QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        const QString profile = writeFontconfigProfile(configDir);
        if (!profile.isEmpty())
            qputenv("FONTCONFIG_FILE", profile.toLocal8Bit());
    }
}

const Policy &appliedPolicy()
{
    return g_appliedPolicy;
}

} // namespace ChromiumFlags
