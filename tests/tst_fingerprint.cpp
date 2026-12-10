// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit tests for the FingerprintShield component: seed lifecycle,
// native key-material derivation, generated-script content (canvas,
// WebGL, WebAudio and navigator-clamp wrappers) and per-site exception
// matching. Pure logic — the live page behaviour (noise/determinism/
// masking in a real renderer) is covered by tst_profile (page-level) and
// --smoke-fingerprint (e2e).
//
// Design under test (site-independent script): the per-SITE key is no
// longer derived in C++ per navigation; it is derived at RUNTIME inside
// the generated script from the frame's hostname. The script content is
// therefore identical for every site of a profile, which removes any
// dependence on script-collection update timing across navigations.
// These tests pin that contract from the C++ side.
#include <QtTest>

#include <privacy/FingerprintShield.h>

class TestFingerprint : public QObject
{
    Q_OBJECT

private slots:
    void scriptNameIsStable();
    void keyMaterialIsDeterministic();
    void keyMaterialDiffersPerSeed();
    void keyMaterialIsDerivedNotRawSeed();
    void seedsAreRandomAndSeparated();
    void seedStableWithinRun();
    void seedNeverPersisted();
    void scriptEmptyWhenDisabled();
    void scriptBakesKeyMaterial();
    void scriptIsDeterministic();
    void scriptCarriesRuntimeSiteDerivation();
    void scriptContainsKeyAndSwitches();
    void scriptSwitchesFollowOptions();

    void scriptContainsAudioWrappers();
    void audioSwitchFollowsOption();
    void audioFactorBoundedByDesign();
    void scriptContainsNavigatorClamps();
    void navigatorSwitchFollowsOption();
    void navigatorClampKeepsTruthfulFloor();

    void anyEnabledCoversAllSurfaces();
    void hostIsExceptedMatchesHostAndSubdomains();
    void hostIsExceptedIsCaseInsensitive();
    void hostIsExceptedRejectsUnrelated();
private:
    static QByteArray fixedSeed(char fill);
    static quint32 keyHalfOf(const QByteArray &material, int offset);
};

QByteArray TestFingerprint::fixedSeed(char fill)
{
    QByteArray seed(32, fill);
    return seed;
}

// Mirrors the private keyHalf() in FingerprintShield.cpp (big-endian
// uint32 at the given offset of the key material).
quint32 TestFingerprint::keyHalfOf(const QByteArray &material, int offset)
{
    const uchar *p = reinterpret_cast<const uchar *>(material.constData()) + offset;
    return (quint32(p[0]) << 24) | (quint32(p[1]) << 16)
           | (quint32(p[2]) << 8) | quint32(p[3]);
}

void TestFingerprint::scriptNameIsStable()
{
    // The name is the replace-by-name contract with QWebEngineScript
    // collections (WebPage + BrowserApplication both rely on it).
    QCOMPARE(FingerprintShield::scriptName(), QStringLiteral("nor-fingerprint-shield"));
}

void TestFingerprint::keyMaterialIsDeterministic()
{
    // Same seed -> same 8-byte material (SHA-256(seed), first 8 bytes):
    // this is what keeps readbacks deterministic within a session.
    const QByteArray seed = fixedSeed('k');
    const QByteArray m1 = FingerprintShield::keyMaterial(seed);
    const QByteArray m2 = FingerprintShield::keyMaterial(seed);
    QCOMPARE(m1, m2);
    QCOMPARE(m1.size(), 8); // two uint32 halves baked into the script
}

void TestFingerprint::keyMaterialDiffersPerSeed()
{
    // Different sessions (different seeds) must derive different key
    // material — together with fresh seeds this is what prevents canvas
    // hashes from linking sessions.
    QVERIFY(FingerprintShield::keyMaterial(fixedSeed('a'))
            != FingerprintShield::keyMaterial(fixedSeed('b')));
}

void TestFingerprint::keyMaterialIsDerivedNotRawSeed()
{
    // The material handed to the script must be a one-way derivation of
    // the seed, never the seed (or a slice of it) itself: a page must not
    // be able to work the seed backwards from the baked-in constants.
    const QByteArray seed = fixedSeed('s');
    const QByteArray material = FingerprintShield::keyMaterial(seed);
    QVERIFY(!material.contains(seed.left(8)));
    QVERIFY(!seed.contains(material));
}

void TestFingerprint::seedsAreRandomAndSeparated()
{
    FingerprintShield shieldA;
    FingerprintShield shieldB;
    const QByteArray regularA = shieldA.seedForProfile(false);
    const QByteArray regularB = shieldB.seedForProfile(false);
    const QByteArray privateA = shieldA.seedForProfile(true);
    // Two runs (two instances = two "sessions") must not share a seed,
    // and private windows must use their own seed.
    QCOMPARE(regularA.size(), 32);
    QVERIFY(regularA != regularB);
    QVERIFY(privateA != regularA);
    QCOMPARE(privateA.size(), 32);
}

void TestFingerprint::seedStableWithinRun()
{
    FingerprintShield shield;
    const QByteArray first = shield.seedForProfile(false);
    const QByteArray second = shield.seedForProfile(false);
    const QByteArray privFirst = shield.seedForProfile(true);
    const QByteArray privSecond = shield.seedForProfile(true);
    // Lazily generated once per run: repeated calls return the same seed
    // (this is what keeps readbacks deterministic within a session).
    QCOMPARE(first, second);
    QCOMPARE(privFirst, privSecond);
}

void TestFingerprint::seedNeverPersisted()
{
    // The shield deliberately exposes no persistence hook: no path, no
    // settings key, no storage. (A persisted seed would itself become a
    // durable cross-session identifier — see the class comment.) All it
    // owns are the two in-memory seeds and the option snapshot, so there
    // is nothing to assert beyond construction/destruction not touching
    // QSettings — the compile-time surface is the contract. This test
    // pins the API shape: seeds are obtainable, but there is no
    // setter/restorer that could round-trip them.
    FingerprintShield shield;
    QVERIFY(!shield.seedForProfile(false).isEmpty());
    QVERIFY(!shield.seedForProfile(true).isEmpty());
    // No setSeed/restore API exists on the type (guarded by design);
    // re-fetching keeps returning the in-memory value.
    QCOMPARE(shield.seedForProfile(false), shield.seedForProfile(false));
}

void TestFingerprint::scriptEmptyWhenDisabled()
{
    FingerprintShield::Options off;
    off.canvasReadback = false;
    off.webgl = false;
    off.audio = false;
    off.navigatorClamp = false;
    QVERIFY(!off.anyEnabled());
    QVERIFY(FingerprintShield::buildScriptSource(
                off, FingerprintShield::keyMaterial(fixedSeed('x'))).isEmpty());
    // Canvas-only off still builds (the other features stay on).
    FingerprintShield::Options canvasOff;
    canvasOff.canvasReadback = false;
    QVERIFY(!FingerprintShield::buildScriptSource(
                canvasOff, FingerprintShield::keyMaterial(fixedSeed('x'))).isEmpty());
    // A degenerate key never yields a half-installed script.
    FingerprintShield::Options on;
    QVERIFY(FingerprintShield::buildScriptSource(on, QByteArray()).isEmpty());
    QVERIFY(FingerprintShield::buildScriptSource(on, QByteArray("short")).isEmpty());
}

void TestFingerprint::scriptBakesKeyMaterial()
{
    // The key material halves are baked in as decimal uint32 literals —
    // exactly the halves of the native key material.
    FingerprintShield::Options on;
    const QByteArray seed = fixedSeed('x');
    const QByteArray material = FingerprintShield::keyMaterial(seed);
    const QString source = FingerprintShield::buildScriptSource(on, material);
    QVERIFY(!source.isEmpty());

    const quint32 halfA = keyHalfOf(material, 0);
    const quint32 halfB = keyHalfOf(material, 4);
    const QString baked = QStringLiteral(
                "var KEY_A = %1, KEY_B = %2, DO_CANVAS = 1, DO_WEBGL = 1,\n"
                "        DO_AUDIO = 1, DO_NAVIGATOR = 1;")
            .arg(QString::number(halfA), QString::number(halfB));
    QVERIFY(source.contains(baked));

    // Different key material (different session) -> different baked-in
    // constants: the noise of one session cannot be reproduced in another.
    const QByteArray material2 = FingerprintShield::keyMaterial(fixedSeed('y'));
    const QString source2 = FingerprintShield::buildScriptSource(on, material2);
    const QString needle2 =
            QStringLiteral("var KEY_A = %1,").arg(QString::number(keyHalfOf(material2, 0)));
    const QString needle1 =
            QStringLiteral("var KEY_A = %1,").arg(QString::number(keyHalfOf(material, 0)));
    QVERIFY(source2.contains(needle2));
    QVERIFY(!source2.contains(needle1));
}

void TestFingerprint::scriptIsDeterministic()
{
    // Same options + same key material -> byte-identical script: the
    // registered script comparison in applyToPage() (cheap no-op when
    // current) rests on this.
    FingerprintShield::Options on;
    const QByteArray material = FingerprintShield::keyMaterial(fixedSeed('d'));
    QCOMPARE(FingerprintShield::buildScriptSource(on, material),
             FingerprintShield::buildScriptSource(on, material));
}

void TestFingerprint::scriptCarriesRuntimeSiteDerivation()
{
    // Site-independence contract: the per-site key is derived AT RUNTIME
    // inside the script from the frame hostname, so the script itself
    // must carry the registrable-domain heuristic + hostname access —
    // and must not contain any baked-in per-site data.
    FingerprintShield::Options on;
    const QString source = FingerprintShield::buildScriptSource(
                on, FingerprintShield::keyMaterial(fixedSeed('r')));
    QVERIFY(source.contains(QLatin1String("registrableHost")));
    QVERIFY(source.contains(QLatin1String("location.hostname")));
    // Same content, different sites: identical script (there is no site
    // parameter to differ — this is the whole point of the design).
    QVERIFY(!source.contains(QLatin1String("example.com")));
    QVERIFY(!source.contains(QLatin1String("localhost")));
}

void TestFingerprint::scriptContainsKeyAndSwitches()
{
    FingerprintShield::Options on;
    const QByteArray material = FingerprintShield::keyMaterial(fixedSeed('x'));
    const QString source = FingerprintShield::buildScriptSource(on, material);
    QVERIFY(!source.isEmpty());

    // The generated script must wrap the documented readback APIs and
    // keep the idempotency guard the late pass relies on.
    QVERIFY(source.contains(QLatin1String("__norFpShield")));
    QVERIFY(source.contains(QLatin1String("toDataURL")));
    QVERIFY(source.contains(QLatin1String("toBlob")));
    QVERIFY(source.contains(QLatin1String("getImageData")));
    QVERIFY(source.contains(QLatin1String("convertToBlob")));
    QVERIFY(source.contains(QLatin1String("readPixels")));
    QVERIFY(source.contains(QLatin1String("WEBGL_debug_renderer_info")));
    // ... and it must never fake values or disable WebGL.
    QVERIFY(!source.contains(QLatin1String("UNMASKED_RENDERER_WEBGL")));
    QVERIFY(!source.contains(QLatin1String("disable-webgl")));
    // Balanced template: the IIFE must be closed exactly once.
    QCOMPARE(source.count(QLatin1String("(function () {")), 1);
    QVERIFY(source.endsWith(QLatin1String("})();")));
}

void TestFingerprint::scriptSwitchesFollowOptions()
{
    const QByteArray material = FingerprintShield::keyMaterial(fixedSeed('z'));
    FingerprintShield::Options canvasOnly;
    canvasOnly.canvasReadback = true;
    canvasOnly.webgl = false;
    const QString canvasSrc = FingerprintShield::buildScriptSource(canvasOnly, material);
    QVERIFY(canvasSrc.contains(QLatin1String("DO_CANVAS = 1, DO_WEBGL = 0,")));

    FingerprintShield::Options webglOnly;
    webglOnly.canvasReadback = false;
    webglOnly.webgl = true;
    const QString webglSrc = FingerprintShield::buildScriptSource(webglOnly, material);
    QVERIFY(webglSrc.contains(QLatin1String("DO_CANVAS = 0, DO_WEBGL = 1,")));

    // Options are settable and readable back (BrowserApplication pushes
    // AppConfig state into the shield on every settings change).
    FingerprintShield shield;
    FingerprintShield::Options opts;
    opts.canvasReadback = false;
    shield.setOptions(opts);
    QCOMPARE(shield.options().canvasReadback, false);
    QCOMPARE(shield.options().webgl, true);
    QCOMPARE(shield.options().audio, true);
    QCOMPARE(shield.options().navigatorClamp, true);
}

// ------------------------------------------------------------- audio ----

void TestFingerprint::scriptContainsAudioWrappers()
{
    // Phase 1 (WebAudio farbling, Brave's default-level model): the
    // script must wrap AudioBuffer readbacks and the AnalyserNode
    // readouts, derive a bounded multiplicative factor and keep the
    // once-per-buffer contract (in-place scaling of a LIVE view must not
    // drift).
    FingerprintShield::Options on;
    const QString source = FingerprintShield::buildScriptSource(
                on, FingerprintShield::keyMaterial(fixedSeed('a')));
    QVERIFY(source.contains(QLatin1String("AudioBuffer")));
    QVERIFY(source.contains(QLatin1String("getChannelData")));
    QVERIFY(source.contains(QLatin1String("copyFromChannel")));
    QVERIFY(source.contains(QLatin1String("AnalyserNode")));
    QVERIFY(source.contains(QLatin1String("getFloatFrequencyData")));
    QVERIFY(source.contains(QLatin1String("getByteFrequencyData")));
    QVERIFY(source.contains(QLatin1String("getFloatTimeDomainData")));
    QVERIFY(source.contains(QLatin1String("getByteTimeDomainData")));
    // Factor derivation: [0.999, 1.000) — the design constant.
    QVERIFY(source.contains(QLatin1String("0.999")));
    // Once-per-buffer guard (the WeakSet of already-scaled buffers).
    QVERIFY(source.contains(QLatin1String("WeakSet")));
}

void TestFingerprint::audioSwitchFollowsOption()
{
    const QByteArray material = FingerprintShield::keyMaterial(fixedSeed('b'));
    FingerprintShield::Options audioOff;
    audioOff.audio = false;
    const QString src = FingerprintShield::buildScriptSource(audioOff, material);
    QVERIFY(src.contains(QLatin1String("DO_AUDIO = 0")));
    // The audio wrapper block is gated at runtime: with the flag off,
    // the wrappers are installed but never perturb (defense in depth:
    // the DO_AUDIO check lives inside the wrapper functions too).
    QVERIFY(src.contains(QLatin1String("if (DO_AUDIO)")));

    FingerprintShield::Options audioOnly;
    audioOnly.audio = true;
    audioOnly.canvasReadback = false;
    audioOnly.webgl = false;
    audioOnly.navigatorClamp = false;
    QVERIFY(audioOnly.anyEnabled());
    const QString only = FingerprintShield::buildScriptSource(audioOnly, material);
    QVERIFY(only.contains(QLatin1String("DO_AUDIO = 1")));
}

void TestFingerprint::audioFactorBoundedByDesign()
{
    // The factor expression is exactly 0.999 + prng()/1000 — the smoke
    // test asserts the OBSERVED effect stays within [-0.1%, 0]; here we
    // pin the expression so it cannot silently widen.
    FingerprintShield::Options on;
    const QString source = FingerprintShield::buildScriptSource(
                on, FingerprintShield::keyMaterial(fixedSeed('c')));
    QVERIFY(source.contains(QLatin1String(
                "var AUDIO_FACTOR = 0.999 + prng(0x61756469 /* 'audi' */)() / 1000;")));
}

// --------------------------------------------------------- navigator ----

void TestFingerprint::scriptContainsNavigatorClamps()
{
    // Phase 2 (hardware hints): hardwareConcurrency clamped into
    // [4, real], deviceMemory drawn from {2,4,8,16,32} not above the
    // truth — both keyed off the per-site PRNG, both floor-preserved
    // (machines below the floor stay truthful).
    FingerprintShield::Options on;
    const QString source = FingerprintShield::buildScriptSource(
                on, FingerprintShield::keyMaterial(fixedSeed('n')));
    QVERIFY(source.contains(QLatin1String("hardwareConcurrency")));
    QVERIFY(source.contains(QLatin1String("deviceMemory")));
    QVERIFY(source.contains(QLatin1String("Navigator.prototype")));
    // The candidate set for deviceMemory.
    QVERIFY(source.contains(QLatin1String("[2, 4, 8, 16, 32]")));
    // Truthful floors.
    QVERIFY(source.contains(QLatin1String("real <= 4")));
    QVERIFY(source.contains(QLatin1String("real < 2")));
}

void TestFingerprint::navigatorSwitchFollowsOption()
{
    const QByteArray material = FingerprintShield::keyMaterial(fixedSeed('m'));
    FingerprintShield::Options navOff;
    navOff.navigatorClamp = false;
    const QString src = FingerprintShield::buildScriptSource(navOff, material);
    QVERIFY(src.contains(QLatin1String("DO_NAVIGATOR = 0")));
    // The whole navigator block is gated (not installed when off).
    QVERIFY(src.contains(QLatin1String("if (DO_NAVIGATOR && window.Navigator")));
}

void TestFingerprint::navigatorClampKeepsTruthfulFloor()
{
    // Pins the clamp FORMULA so a regression cannot report 4 cores on a
    // 2-core machine: the getter returns the real value for real <= 4.
    FingerprintShield::Options on;
    const QString source = FingerprintShield::buildScriptSource(
                on, FingerprintShield::keyMaterial(fixedSeed('f')));
    QVERIFY(source.contains(QLatin1String("return 4 + Math.floor(r * (real - 4 + 1));")));
}

// ----------------------------------------------------- options/exceptions ----

void TestFingerprint::anyEnabledCoversAllSurfaces()
{
    // Each surface alone keeps the shield alive.
    FingerprintShield::Options audioOnly;
    audioOnly.canvasReadback = false;
    audioOnly.webgl = false;
    audioOnly.navigatorClamp = false;
    QVERIFY(audioOnly.anyEnabled());

    FingerprintShield::Options navOnly;
    navOnly.canvasReadback = false;
    navOnly.webgl = false;
    navOnly.audio = false;
    QVERIFY(navOnly.anyEnabled());
}

void TestFingerprint::hostIsExceptedMatchesHostAndSubdomains()
{
    const QStringList exceptions{ QStringLiteral("example.com") };
    QVERIFY(FingerprintShield::hostIsExcepted(QStringLiteral("example.com"), exceptions));
    QVERIFY(FingerprintShield::hostIsExcepted(QStringLiteral("shop.example.com"), exceptions));
    QVERIFY(FingerprintShield::hostIsExcepted(QStringLiteral("a.b.example.com"), exceptions));
    // Multi-label entries work the same way.
    const QStringList two{ QStringLiteral("co.uk.example.org") };
    QVERIFY(FingerprintShield::hostIsExcepted(QStringLiteral("x.co.uk.example.org"), two));
}

void TestFingerprint::hostIsExceptedIsCaseInsensitive()
{
    const QStringList exceptions{ QStringLiteral("Example.COM") };
    QVERIFY(FingerprintShield::hostIsExcepted(QStringLiteral("EXAMPLE.com"), exceptions));
    QVERIFY(FingerprintShield::hostIsExcepted(QStringLiteral("Shop.Example.com"), exceptions));
}

void TestFingerprint::hostIsExceptedRejectsUnrelated()
{
    const QStringList exceptions{ QStringLiteral("example.com") };
    QVERIFY(!FingerprintShield::hostIsExcepted(QStringLiteral("notexample.com"), exceptions));
    QVERIFY(!FingerprintShield::hostIsExcepted(QStringLiteral("example.com.evil.org"), exceptions));
    QVERIFY(!FingerprintShield::hostIsExcepted(QString(), exceptions));
    QVERIFY(!FingerprintShield::hostIsExcepted(QStringLiteral("example.com"),
                                               QStringList()));
    // Empty entries never match anything (a stray comma in the list
    // must not disable the shield everywhere).
    const QStringList withEmpty{ QString(), QStringLiteral("   ") };
    QVERIFY(!FingerprintShield::hostIsExcepted(QStringLiteral("anything.net"), withEmpty));
}

QTEST_MAIN(TestFingerprint)
#include "tst_fingerprint.moc"
