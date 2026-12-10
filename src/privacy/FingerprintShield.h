// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

class QWebEnginePage;

// Canvas / WebGL / WebAudio / navigator-hint fingerprinting mitigation
// ("farbling", modelled on the mechanisms Brave ships at its default
// level; see docs/NOR_Fingerprinting_Research_Report.md).
//
// Threat model: sites that read pixels back from <canvas>
// (toDataURL / toBlob / getImageData, incl. OffscreenCanvas) or from WebGL
// (readPixels) to compute a stable machine-specific identifier, sites
// that read the GPU strings behind the WEBGL_debug_renderer_info extension
// (UNMASKED_VENDOR_WEBGL / UNMASKED_RENDERER_WEBGL), sites that hash
// rendered WebAudio samples (AudioBuffer readbacks, AnalyserNode data),
// and sites that read the hardware hints navigator.hardwareConcurrency /
// navigator.deviceMemory.
//
// How it works:
//  1. A random farbling seed is created per browser run: one for the
//     regular profile, a different one for private windows. The seed is
//     deliberately NEVER persisted — a persisted seed would itself become
//     a durable cross-session identifier, the exact thing this shields
//     against.
//  2. A profile-wide key material is derived natively in C++:
//     SHA-256(seed), first 8 bytes.
//  3. A small generated script is registered once per page at
//     DOCUMENT CREATION in the MAIN world (before any page script runs,
//     on sub frames too). It derives its per-site key AT RUNTIME from the
//     frame's hostname (registrable-domain heuristic, same as the
//     ad-block engine) — the script content is therefore identical for
//     every site, so it never depends on script-collection update timing
//     across navigations. It wraps the canvas readback APIs and:
//       - adds deterministic +/-1 noise to one channel of a handful of
//         pixels in every readback result (toDataURL, toBlob,
//         getImageData, OffscreenCanvas.convertToBlob, WebGL readPixels
//         with RGBA/UNSIGNED_BYTE and at least 16 pixels);
//       - hides WEBGL_debug_renderer_info (getExtension returns null and
//         the extension is filtered from getSupportedExtensions) — the
//         same behaviour Safari shipped for years. Nothing is faked:
//         WebGL stays fully enabled, all GL parameters stay real;
//       - multiplies AudioBuffer samples and the AnalyserNode readouts by
//         a per-site, per-session amplitude factor in [0.999, 1.000) —
//         imperceptible (worst case -0.1%), but it breaks the
//         oscillator-plus-compressor sum classic audio fingerprints hash;
//       - clamps navigator.hardwareConcurrency into [4, real] and
//         navigator.deviceMemory to a value from {2,4,8,16,32} GB not
//         above the truth, both derived deterministically from the
//         per-site key (machines below the clamp floor stay truthful).
//
// Compatibility contract (why ordinary websites keep working):
//  - Deterministic: the same canvas content read twice in the same
//    session on the same site yields the SAME result, because the noise
//    is a function of (site key, pixel content) — never of time.
//  - Invisible: at most 24 single-channel values change by exactly 1;
//    the audio factor changes amplitudes by at most 0.1%.
//  - Error-preserving: readbacks that must throw (cross-origin "tainted"
//    canvases) still throw; the wrappers only touch successful results.
//  - Tiny (picking-style) WebGL reads under 16 pixels and non-RGBA/byte
//    readbacks stay exact; float readbacks are never touched.
//  - Playback-preserving: AudioBuffer.getChannelData returns the LIVE
//    buffer view (the spec contract for synthesis is kept); the factor is
//    applied once per buffer, so real playback changes by at most 0.1%
//    amplitude — the same trade-off Brave ships to every user.
//
// What it deliberately does NOT do (honesty over marketing):
//  - It does NOT make the browser fingerprint-proof. A determined script
//    can detect that readback is perturbed (as with every farbling
//    browser short of a Chromium hard fork); it cannot however recover
//    the unperturbed values, and the perturbation changes per session,
//    per site and in private windows, so canvas hashes cannot link
//    sessions.
//  - It does not fake WebGL parameters, does not randomize the User-Agent
//    and does not masquerade its wrappers as native code.
//  - AudioWorklet internals, screen metrics, timezone, languages, font
//    enumeration and the general WebGL parameter set
//    (MAX_TEXTURE_SIZE, …) remain measurable; workers expose the true
//    WorkerNavigator values (script injection cannot reach dedicated
//    workers); see docs/PRIVACY.md and docs/KNOWN_LIMITATIONS.md.
class FingerprintShield : public QObject
{
    Q_OBJECT
public:
    // Feature switches (persisted through AppConfig; shown in Settings).
    struct Options
    {
        bool canvasReadback = true; // farble 2D readback + toDataURL/toBlob
        bool webgl = true;          // hide debug renderer info + farble readPixels
        bool audio = true;          // farble AudioBuffer + AnalyserNode readbacks
        bool navigatorClamp = true; // clamp hardwareConcurrency / deviceMemory
        bool anyEnabled() const
        { return canvasReadback || webgl || audio || navigatorClamp; }
    };

    explicit FingerprintShield(QObject *parent = nullptr);
    ~FingerprintShield() override;

    // Name under which the script is registered in every page's script
    // collection (replace-by-name, like the cosmetic filter scripts).
    static QString scriptName();

    // Pure key-material derivation: SHA-256(seed), first 8 bytes. The
    // per-SITE key is derived at runtime inside the injected script from
    // the frame hostname (see the script template) — the script content
    // is site-independent, which removes any dependency on script-update
    // timing across navigations. Public for tests.
    static QByteArray keyMaterial(const QByteArray &seed);

    // Per-site exception matching (host or any subdomain of an entry,
    // case-insensitive). Public for tests and WebPage.
    static bool hostIsExcepted(const QString &host, const QStringList &exceptions);

    // The full generated script for a profile. Pure function of
    // (options, keyMaterial); returns an empty string when all features
    // are off. The key-material halves and the feature flags are baked
    // in; the per-site key is computed in the page.
    static QString buildScriptSource(const Options &options, const QByteArray &keyMaterial);

    // Per-profile seed: a fresh random seed per run, a different one for
    // private windows (GUI thread only — it lazily generates and caches).
    QByteArray seedForProfile(bool offRecord);

    // Options snapshot (GUI thread only).
    void setOptions(const Options &options) { m_options = options; }
    Options options() const { return m_options; }

    // Makes sure exactly one current shield script is registered on the
    // page (removed when disabled, skipped when the registered script is
    // already up to date). The script is site-independent, so calling
    // this around navigations is a cheap no-op, not a re-keying.
    void applyToPage(QWebEnginePage *page);

    // Runs the same script source directly in the page's main world as a
    // safety net for documents that were created before the script
    // collection reached the renderer (first-navigation race). No-op when
    // the document-creation script already ran: the script starts with an
    // idempotency guard.
    void lateApplyToPage(QWebEnginePage *page);

private:
    // Lazy random seeds, per run. NOT persisted (see class comment).
    QByteArray m_regularSeed;
    QByteArray m_privateSeed;
    Options m_options;
};
