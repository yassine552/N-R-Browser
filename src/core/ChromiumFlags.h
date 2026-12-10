// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QString>

class QSettings;

// Chromium command-line switches and process-environment tweaks that must
// be decided BEFORE the WebEngine initializes (it spins up with
// QApplication). Centralized here so the merge logic is unit-testable
// (tst_chromiumflags) instead of living nameless in main().
//
// Mechanism (Qt-documented): QTWEBENGINE_CHROMIUM_FLAGS passes Chromium
// switches to the engine; switches not present in Chromium 122 must never
// be invented here (see the research report, Ch. 8 — every switch below
// was verified against the 122.0.6261.171 source):
//   --webrtc-ip-handling-policy    (in production since v1.1)
//   --disable-webgl2               kDisableWebGL2, content_switches.cc
//   --disable-gpu                  documented by Qt for software rendering
namespace ChromiumFlags
{

// Policy snapshot read from the settings file (GUI-safe copy; the real
// QSettings is only touched on the GUI thread at startup).
struct Policy
{
    bool webrtcPublicIpOnly = true;  // default ON, incl. before first write
    bool disableWebgl2 = false;      // Phase 4: keep WebGL 1, drop WebGL 2
    bool softwareRendering = false; // Phase 5 experiment: --disable-gpu
    bool utcTimezone = false;       // Phase 5 experiment: TZ=UTC (Linux)
    bool fontWhitelist = false;     // Phase 3: fontconfig profile (Linux)
};

// Reads the persisted policy straight from the ini file (same keys as
// AppConfig — the duplication is deliberate: this runs before any
// AppConfig instance exists; keep both in sync).
Policy readPolicy(QSettings &settings);

// Pure function: merges the enabled flags into the CURRENT value of
// QTWEBENGINE_CHROMIUM_FLAGS without duplicating switches that are
// already present (the user may have set some herself). Returns the
// merged environment value ("" leaves the variable untouched).
QByteArray computeFlagsValue(const Policy &policy, const QByteArray &current);

// Fontconfig profile (Linux, Phase 3): writes/refreshes the restricted
// font configuration that hides user-installed fonts from the browser's
// font enumeration (system fonts and every rendering setting stay). The
// path is returned so tests can inspect the written file; empty on
// non-Linux platforms or on failure.
QString writeFontconfigProfile(const QString &targetDir);

// Full early setup: reads the settings, computes and exports
// QTWEBENGINE_CHROMIUM_FLAGS, applies TZ (Linux) and prepares the
// fontconfig profile + FONTCONFIG_FILE (Linux). Called from main()
// before QApplication exists. Safe no-op for anything already set.
void applyEarlyPrivacyEnvironment();

// The policy snapshot that was ACTUALLY applied at process start (set by
// applyEarlyPrivacyEnvironment; default-constructed before that). The
// Settings UI compares live settings against it to decide when a
// restart-required notice must be shown.
const Policy &appliedPolicy();

// Whether the running platform supports the font-whitelist mode (Linux:
// Chromium enumerates fonts through fontconfig there).
bool fontWhitelistSupported();

// Whether the running platform supports the UTC-timezone mode (the TZ
// environment variable is honored by the engine's ICU on Unix-likes).
bool utcTimezoneSupported();

} // namespace ChromiumFlags
