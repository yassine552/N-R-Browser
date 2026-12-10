// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <privacy/FingerprintShield.h>

#include <QCryptographicHash>
#include <QList>
#include <QRandomGenerator>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>

namespace {

// Generated once per profile; %1/%2 = key-material halves (uint32),
// %3..%6 = feature switches (1/0). Design notes:
//  - injected at DocumentCreation in the MAIN world, before any page
//    script, on sub frames too (runsOnSubFrames);
//  - the per-SITE key is derived at RUNTIME from the frame's hostname:
//    the script content is identical for every site of the profile, so
//    it never needs to be re-registered around navigations (no script-
//    collection update races); cross-origin frames fall back to their
//    own hostname (the top frame is not readable there);
//  - idempotent (guard property) so the late pass in
//    WebPage::onLoadFinished can re-run it safely;
//  - never catches or swallows errors of the wrapped APIs: a tainted
//    canvas must keep throwing SecurityError, bad arguments must keep
//    throwing TypeError/IndexSizeError — only SUCCESSFUL readbacks are
//    perturbed on the way out;
//  - originals are captured before any prototype is touched so internal
//    re-reads (the toDataURL copy path) never run through the public
//    noise-adding wrappers twice;
//  - the wrappers do not pretend to be native code (toString shows the
//    wrapper) — NØR reduces what can be measured, it does not masquerade.
const char kShieldScriptTemplate[] = R"NORJS((function () {
    'use strict';
    var KEY_A = %1, KEY_B = %2, DO_CANVAS = %3, DO_WEBGL = %4,
        DO_AUDIO = %5, DO_NAVIGATOR = %6;
    if (typeof window !== 'object')
        return;
    if (window.__norFpShield)
        return;
    try {
        Object.defineProperty(window, '__norFpShield',
            { value: true, writable: false, enumerable: false,
              configurable: false });
    } catch (e) {
        window.__norFpShield = true;
    }
    try {

    // ---- deterministic noise core ------------------------------------------
    function mix(h, v) {
        h = (h ^ v) >>> 0;
        h = (h + 0x9e3779b9) >>> 0;
        return (h ^ (h >>> 16)) >>> 0;
    }
    // Per-site key derivation (runtime): same registrable-domain
    // heuristic as the ad-block engine (last two labels; single-label
    // hosts and IPs key themselves).
    function hashStr(s) {
        var h = 0x811c9dc5;
        for (var i = 0; i < s.length; i = i + 1) {
            h = (h ^ s.charCodeAt(i)) >>> 0;
            h = Math.imul(h, 0x01000193) >>> 0;
        }
        return h >>> 0;
    }
    function registrableHost(h) {
        if (!h)
            return '';
        var parts = h.split('.');
        if (parts.length <= 2)
            return h;
        return parts[parts.length - 2] + '.' + parts[parts.length - 1];
    }
    var siteHost = location.hostname;
    if (window !== window.top) {
        try {
            siteHost = window.top.location.hostname; // same-origin parent
        } catch (eTop) {
            siteHost = location.hostname;            // cross-origin frame
        }
    }
    var SITE = hashStr(registrableHost(String(siteHost || '').toLowerCase()));
    var SITE_KEY_A = mix(mix(KEY_A, SITE), 0x5172714f) >>> 0;
    var SITE_KEY_B = mix(KEY_B, SITE) >>> 0;

    // mulberry32 PRNG seeded from (per-site key, content salt).
    function prng(salt) {
        var a = mix(mix(SITE_KEY_A, salt), SITE_KEY_B) >>> 0;
        return function () {
            a = (a + 0x6d2b79f5) >>> 0;
            var t = a;
            t = Math.imul(t ^ (t >>> 15), t | 1);
            t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
            return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
        };
    }
    // FNV-1a over the bytes of a Uint8Array view: makes the noise depend
    // on the pixel content, so identical content always reads back
    // identically (and diffing two different canvases reveals nothing).
    function hashBytes(view) {
        var h = 0x811c9dc5;
        for (var i = 0; i < view.length; i = i + 1) {
            h = (h ^ view[i]) >>> 0;
            h = Math.imul(h, 0x01000193) >>> 0;
        }
        return h >>> 0;
    }
    function saltFor(view, w, h) {
        return ((hashBytes(view) ^ ((w * 31 + h) >>> 0)) >>> 0);
    }
    // Changes at most 'max' single channel values by exactly 1.
    function perturb(data, nPixels, salt, max) {
        if (!nPixels)
            return;
        var count = Math.min(max, Math.max(1, nPixels >> 8));
        var rand = prng(salt);
        for (var i = 0; i < count; i = i + 1) {
            var off = ((rand() * nPixels) | 0) * 4 + ((rand() * 4) | 0);
            var v = data[off];
            data[off] = v === 255 ? v - 1 : v + 1;
        }
    }

    // ---- prototypes ----------------------------------------------------------
    var canvasProto = window.HTMLCanvasElement
        && window.HTMLCanvasElement.prototype;
    var ctx2dProto = window.CanvasRenderingContext2D
        && window.CanvasRenderingContext2D.prototype;
    var ctx2dOffProto = window.OffscreenCanvasRenderingContext2D
        && window.OffscreenCanvasRenderingContext2D.prototype;
    var offscreenProto = window.OffscreenCanvas
        && window.OffscreenCanvas.prototype;

    // Originals captured BEFORE any wrapping (single-round noise).
    var origToDataURL = (canvasProto && typeof canvasProto.toDataURL === 'function')
        ? canvasProto.toDataURL : null;
    var origGetImageData = (ctx2dProto && typeof ctx2dProto.getImageData === 'function')
        ? ctx2dProto.getImageData : null;
    var origGetImageDataOff = (ctx2dOffProto
        && typeof ctx2dOffProto.getImageData === 'function')
        ? ctx2dOffProto.getImageData : null;

    // ---- encoded readback: toDataURL / toBlob --------------------------------
    // The original canvas is never modified: a copy is drawn, noised and
    // encoded instead (so rendering is untouched and repeated calls agree).
    var scratch = null; // per-document scratch canvas for re-encoding
    function farbledCopy(source) {
        var w = source.width, h = source.height;
        if (!scratch)
            scratch = document.createElement('canvas');
        if (scratch.width !== w)
            scratch.width = w;
        if (scratch.height !== h)
            scratch.height = h;
        var ctx = scratch.getContext('2d', { willReadFrequently: true });
        ctx.clearRect(0, 0, w, h);
        var img;
        try {
            ctx.drawImage(source, 0, 0);   // tainted source taints scratch...
            img = origGetImageData         // ...and this read throws first
                ? origGetImageData.call(ctx, 0, 0, w, h)
                : ctx.getImageData(0, 0, w, h);
        } catch (e) {
            scratch = null; // a tainted canvas can never be un-tainted
            throw e;
        }
        perturb(img.data, w * h, saltFor(img.data, w, h), 24);
        ctx.putImageData(img, 0, 0);
        return scratch;
    }

    if (canvasProto) {
        if (origToDataURL) {
            canvasProto.toDataURL = function () {
                if (!DO_CANVAS || !this.width || !this.height)
                    return origToDataURL.apply(this, arguments);
                return origToDataURL.apply(farbledCopy(this), arguments);
            };
        }
        if (typeof canvasProto.toBlob === 'function') {
            var origToBlob = canvasProto.toBlob;
            canvasProto.toBlob = function () {
                if (!DO_CANVAS || !this.width || !this.height
                    || typeof arguments[0] !== 'function')
                    return origToBlob.apply(this, arguments);
                return origToBlob.apply(farbledCopy(this), arguments);
            };
        }
    }

    if (offscreenProto && typeof offscreenProto.convertToBlob === 'function'
        && origGetImageDataOff) {
        var origConvert = offscreenProto.convertToBlob;
        offscreenProto.convertToBlob = function () {
            if (!DO_CANVAS || !this.width || !this.height)
                return origConvert.apply(this, arguments);
            var ctx = null;
            try {
                ctx = this.getContext('2d');
            } catch (e) {
                ctx = null;
            }
            // Only 2D offscreen canvases can be re-read safely; WebGL
            // offscreen canvases keep their exact pixels.
            if (!ctx || !(ctx instanceof window.OffscreenCanvasRenderingContext2D))
                return origConvert.apply(this, arguments);
            var img;
            try {
                img = origGetImageDataOff.call(ctx, 0, 0, this.width, this.height);
            } catch (e) {
                throw e; // tainted offscreen canvas keeps its error
            }
            perturb(img.data, this.width * this.height,
                    saltFor(img.data, this.width, this.height), 24);
            ctx.putImageData(img, 0, 0);
            return origConvert.apply(this, arguments);
        };
    }

    // ---- raw pixel readback: getImageData ------------------------------------
    function wrapGetImageData(proto, orig) {
        if (!proto || !orig)
            return;
        proto.getImageData = function (sx, sy, sw, sh) {
            var img = orig.apply(this, arguments); // SecurityError propagates
            if (DO_CANVAS && sw > 0 && sh > 0)
                perturb(img.data, sw * sh, saltFor(img.data, sw, sh), 24);
            return img;
        };
    }
    wrapGetImageData(ctx2dProto, origGetImageData);
    wrapGetImageData(ctx2dOffProto, origGetImageDataOff);

    // ---- WebGL ----------------------------------------------------------------
    // Hides the unmasked GPU strings (Safari-style: the extension simply
    // does not exist) and noices byte readbacks. WebGL itself stays on,
    // every GL parameter stays real — masking, not faking.
    function wrapWebgl(proto) {
        if (!proto)
            return;
        if (typeof proto.getExtension === 'function') {
            var origGetExtension = proto.getExtension;
            proto.getExtension = function (name) {
                if (DO_WEBGL && name === 'WEBGL_debug_renderer_info')
                    return null;
                return origGetExtension.apply(this, arguments);
            };
        }
        if (typeof proto.getSupportedExtensions === 'function') {
            var origSupported = proto.getSupportedExtensions;
            proto.getSupportedExtensions = function () {
                var list = origSupported.apply(this, arguments);
                if (!DO_WEBGL || !list)
                    return list;
                var out = [];
                for (var i = 0; i < list.length; i = i + 1)
                    if (list[i] !== 'WEBGL_debug_renderer_info')
                        out.push(list[i]);
                return out;
            };
        }
        if (typeof proto.readPixels === 'function') {
            var origReadPixels = proto.readPixels;
            proto.readPixels = function (x, y, w, h, format, type, pixels) {
                origReadPixels.apply(this, arguments); // GL errors stay silent
                // Only the classic RGBA/UNSIGNED_BYTE readback is perturbed;
                // float/integer formats stay exact, and tiny picking-style
                // reads (under 16 pixels) stay exact as well.
                if (!DO_WEBGL || !pixels || typeof pixels !== 'object'
                    || !pixels.buffer || format !== 0x1908 || type !== 0x1401)
                    return;
                var nPixels = w * h;
                if (nPixels < 16 || pixels.byteLength < nPixels * 4
                    || pixels.byteOffset + nPixels * 4 > pixels.buffer.byteLength)
                    return;
                var view = new Uint8Array(pixels.buffer, pixels.byteOffset,
                                          nPixels * 4);
                perturb(view, nPixels, saltFor(view, w, h), 24);
            };
        }
    }
    wrapWebgl(window.WebGLRenderingContext
        && window.WebGLRenderingContext.prototype);
    wrapWebgl(window.WebGL2RenderingContext
        && window.WebGL2RenderingContext.prototype);

    // ---- WebAudio ---------------------------------------------------------
    // Brave's default-level model: a per-site, per-session multiplicative
    // amplitude factor in [0.999, 1.000). Worst case a -0.1% amplitude
    // change (inaudible, playback preserved), but the exact float samples
    // of an OfflineAudioContext render stop hashing to a machine-specific
    // value.
    //  - AudioBuffer.getChannelData returns a LIVE view of the buffer (the
    //    spec contract synthesis relies on), so the factor is applied IN
    //    PLACE, exactly once per buffer: playback changes by at most 0.1%,
    //    and repeated readbacks of one buffer stay identical.
    //  - copyFromChannel scales the transient copy on the way out.
    //  - AnalyserNode float readouts are scaled by the same factor. Byte
    //    readouts are quantized BEFORE JavaScript sees them, so a 0.1%
    //    multiplication would round away entirely; they get a sparse,
    //    deterministic, per-site -1 on ~2% of the values instead (values
    //    stay within the natural +-1 jitter of a live analyser).
    //  - Errors keep propagating; detached buffers are left alone;
    //    AudioWorklet internals are out of reach (documented limitation).
    var AUDIO_FACTOR = 0.999 + prng(0x61756469 /* 'audi' */)() / 1000;
    function scaleFloat32(arr) {
        for (var i = 0; i < arr.length; i = i + 1)
            arr[i] = arr[i] * AUDIO_FACTOR;
    }
    function sparseShiftU8(arr) {
        // Deterministic per (site, index): a fixed 1-in-50 of the values
        // move down by one quantization step (never below 0).
        var rand = prng(0x62797465 /* 'byte' */);
        for (var i = 0; i < arr.length; i = i + 1) {
            if (rand() < 0.02 && arr[i] > 0)
                arr[i] = arr[i] - 1;
        }
    }
    function wrapAnalyser(proto) {
        if (!proto)
            return;
        var floatReads = ['getFloatFrequencyData', 'getFloatTimeDomainData'];
        for (var fi = 0; fi < floatReads.length; fi = fi + 1) {
            var fname = floatReads[fi];
            if (typeof proto[fname] !== 'function')
                continue;
            (function (name) {
                var orig = proto[name];
                proto[name] = function (array) {
                    orig.apply(this, arguments); // errors propagate
                    if (DO_AUDIO && array && array.buffer)
                        scaleFloat32(array);
                };
            })(fname);
        }
        var byteReads = ['getByteFrequencyData', 'getByteTimeDomainData'];
        for (var bi = 0; bi < byteReads.length; bi = bi + 1) {
            var bname = byteReads[bi];
            if (typeof proto[bname] !== 'function')
                continue;
            (function (name) {
                var orig = proto[name];
                proto[name] = function (array) {
                    orig.apply(this, arguments);
                    if (DO_AUDIO && array && array.buffer)
                        sparseShiftU8(array);
                };
            })(bname);
        }
    }
    if (DO_AUDIO) {
        try {
            var audioBufProto = window.AudioBuffer
                && window.AudioBuffer.prototype;
            if (audioBufProto) {
                var scaledBuffers = new WeakSet();
                if (typeof audioBufProto.getChannelData === 'function') {
                    var origGetChannelData = audioBufProto.getChannelData;
                    audioBufProto.getChannelData = function () {
                        var data = origGetChannelData.apply(this, arguments);
                        if (data && data.buffer && !scaledBuffers.has(this)) {
                            try {
                                scaleFloat32(data);
                                scaledBuffers.add(this);
                            } catch (eScale) {
                                /* detached: leave as-is */
                            }
                        }
                        return data;
                    };
                }
                if (typeof audioBufProto.copyFromChannel === 'function') {
                    var origCopyFromChannel = audioBufProto.copyFromChannel;
                    audioBufProto.copyFromChannel = function () {
                        origCopyFromChannel.apply(this, arguments);
                        var dest = arguments[0];
                        if (dest && dest.buffer) {
                            try { scaleFloat32(dest); } catch (eCopy) {}
                        }
                    };
                }
            }
            wrapAnalyser(window.AnalyserNode
                && window.AnalyserNode.prototype);
        } catch (eAudio) { /* never break the page */ }
    }

    // ---- Navigator hardware hints ------------------------------------------
    // Brave-style clamping, main thread only (workers keep the true values
    // — script injection cannot reach dedicated workers; documented).
    //  - hardwareConcurrency: clamped into [4, real]; at or below 4 the
    //    truthful value is kept (a 2-core machine must not report 4).
    //  - deviceMemory: a value from {2,4,8,16,32} not above the truth;
    //    below 2 GB the truthful value is kept.
    //  - Both are derived from the per-site key: stable within a session
    //    on one site, different across sites, sessions and profiles.
    if (DO_NAVIGATOR && window.Navigator && window.Navigator.prototype) {
        try {
            var navProto = window.Navigator.prototype;
            var hcDesc = Object.getOwnPropertyDescriptor(navProto,
                'hardwareConcurrency');
            if (hcDesc && typeof hcDesc.get === 'function') {
                var origHC = hcDesc.get;
                Object.defineProperty(navProto, 'hardwareConcurrency', {
                    get: function () {
                        var real = origHC.call(this);
                        if (typeof real !== 'number' || !isFinite(real)
                            || real <= 4)
                            return real;
                        var r = prng(0x68617264 /* 'hard' */)();
                        return 4 + Math.floor(r * (real - 4 + 1));
                    },
                    configurable: true, enumerable: true
                });
            }
            var dmDesc = Object.getOwnPropertyDescriptor(navProto,
                'deviceMemory');
            if (dmDesc && typeof dmDesc.get === 'function') {
                var origDM = dmDesc.get;
                Object.defineProperty(navProto, 'deviceMemory', {
                    get: function () {
                        var real = origDM.call(this);
                        if (typeof real !== 'number' || !isFinite(real)
                            || real < 2)
                            return real;
                        var steps = [2, 4, 8, 16, 32];
                        var cands = [];
                        for (var si = 0; si < steps.length; si = si + 1)
                            if (steps[si] <= real)
                                cands.push(steps[si]);
                        if (!cands.length)
                            return real;
                        var r2 = prng(0x6465766d /* 'devm' */)();
                        return cands[Math.min(cands.length - 1,
                            Math.floor(r2 * cands.length))];
                    },
                    configurable: true, enumerable: true
                });
            }
        } catch (eNav) { /* never break the page */ }
    }

    } catch (e) { /* a hardened page must never break because of us */ }
})();)NORJS";

QByteArray randomSeed()
{
    // 256-bit seed from the system CSPRNG.
    QByteArray bytes(32, Qt::Uninitialized);
    quint32 *words = reinterpret_cast<quint32 *>(bytes.data());
    QRandomGenerator::system()->fillRange(words, 8);
    return bytes;
}

quint32 keyHalf(const QByteArray &key, int offset)
{
    const uchar *p = reinterpret_cast<const uchar *>(key.constData()) + offset;
    return (quint32(p[0]) << 24) | (quint32(p[1]) << 16)
           | (quint32(p[2]) << 8) | quint32(p[3]);
}

} // namespace

FingerprintShield::FingerprintShield(QObject *parent)
    : QObject(parent)
{
}

FingerprintShield::~FingerprintShield() = default;

QString FingerprintShield::scriptName()
{
    return QStringLiteral("nor-fingerprint-shield");
}

QByteArray FingerprintShield::keyMaterial(const QByteArray &seed)
{
    return QCryptographicHash::hash(seed, QCryptographicHash::Sha256).left(8);
}

bool FingerprintShield::hostIsExcepted(const QString &host, const QStringList &exceptions)
{
    // Exact host or any subdomain of a listed entry (the same matching
    // the ad-block allowlist uses), case-insensitive.
    const QString h = host.toLower();
    for (const QString &entry : exceptions) {
        const QString e = entry.toLower();
        if (e.isEmpty())
            continue;
        if (h == e || h.endsWith(QLatin1Char('.') + e))
            return true;
    }
    return false;
}

QString FingerprintShield::buildScriptSource(const Options &options,
                                             const QByteArray &keyMaterial)
{
    if (!options.anyEnabled() || keyMaterial.size() < 8)
        return QString();
    return QString::fromLatin1(kShieldScriptTemplate)
        .arg(QString::number(keyHalf(keyMaterial, 0)),
             QString::number(keyHalf(keyMaterial, 4)),
             options.canvasReadback ? QStringLiteral("1") : QStringLiteral("0"),
             options.webgl ? QStringLiteral("1") : QStringLiteral("0"),
             options.audio ? QStringLiteral("1") : QStringLiteral("0"),
             options.navigatorClamp ? QStringLiteral("1") : QStringLiteral("0"));
}

QByteArray FingerprintShield::seedForProfile(bool offRecord)
{
    QByteArray &seed = offRecord ? m_privateSeed : m_regularSeed;
    if (seed.isEmpty())
        seed = randomSeed();
    return seed;
}

void FingerprintShield::applyToPage(QWebEnginePage *page)
{
    if (!page)
        return;

    const QString name = scriptName();
    const QList<QWebEngineScript> found = page->scripts().find(name);

    if (!m_options.anyEnabled()) {
        // Disabled: make sure nothing is left registered.
        for (const QWebEngineScript &s : found)
            page->scripts().remove(s);
        return;
    }

    // The script is site-independent (per-site keys are derived at
    // runtime from the frame hostname), so when the registered script
    // already matches — same source, same flags — there is nothing to do.
    // This keeps the per-navigation calls cheap no-ops.
    const QByteArray material = keyMaterial(
        seedForProfile(page->profile() && page->profile()->isOffTheRecord()));
    const QString source = buildScriptSource(m_options, material);
    if (source.isEmpty()) {
        for (const QWebEngineScript &s : found)
            page->scripts().remove(s);
        return;
    }
    for (const QWebEngineScript &s : found) {
        if (s.sourceCode() == source && s.worldId() == QWebEngineScript::MainWorld
            && s.injectionPoint() == QWebEngineScript::DocumentCreation
            && s.runsOnSubFrames()) {
            return; // already current
        }
    }
    for (const QWebEngineScript &s : found)
        page->scripts().remove(s);

    QWebEngineScript script;
    script.setName(name);
    // DocumentCreation + MAIN world: the wrappers must be installed
    // before any page script can cache the native functions.
    script.setInjectionPoint(QWebEngineScript::DocumentCreation);
    script.setWorldId(QWebEngineScript::MainWorld);
    script.setRunsOnSubFrames(true);
    script.setSourceCode(source);
    page->scripts().insert(script);
}

void FingerprintShield::lateApplyToPage(QWebEnginePage *page)
{
    if (!page || !m_options.anyEnabled())
        return;
    const QByteArray material = keyMaterial(
        seedForProfile(page->profile() && page->profile()->isOffTheRecord()));
    const QString source = buildScriptSource(m_options, material);
    if (source.isEmpty())
        return;
    // Plain runJavaScript executes in the page's main world; the script's
    // guard property makes this a no-op when it already ran at document
    // creation. Only the main frame can be covered this way — if the
    // document-creation script missed, sub frames stay unwrapped for this
    // document (documented limitation).
    page->runJavaScript(source);
}
