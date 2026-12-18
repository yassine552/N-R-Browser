# Known Limitations

An honest list of what NØR Browser does not (yet) do. Items resolved
during this upgrade are listed at the bottom for the record.

## Current limitations

1. **Fingerprinting protection is partial — honest scope.** The shield
   now covers **six surfaces** (all verified end-to-end by
   `--smoke-fingerprint`, 23 checks): canvas readback
   (toDataURL/toBlob/getImageData, incl. OffscreenCanvas), WebGL
   `readPixels`, the `WEBGL_debug_renderer_info` GPU strings (hidden,
   WebGL stays enabled), WebAudio readbacks (AudioBuffer +
   AnalyserNode, per-site amplitude factor), the navigator hardware
   hints (`hardwareConcurrency`, `deviceMemory`) and structured local
   font enumeration (`queryLocalFonts`, denied by default). What
   remains measurable: CSS font probing against system fonts (unless
   the Linux font-whitelist option is on), screen metrics via CSS
   media queries, timezone (unless the UTC experiment is on),
   languages, platform hints, AudioWorklet internals, and the general
   WebGL parameter set (`MAX_TEXTURE_SIZE`, …) unless software
   rendering is on. Known caveats of the shields themselves: a
   determined script can detect that readback is perturbed (it cannot
   recover the raw values); scripts running in dedicated *workers*
   (WorkerNavigator, OffscreenCanvas in workers, AudioWorklet) see the
   true values — user scripts cannot reach worker contexts, an
   engine-level capability only a Chromium fork would give; readbacks
   through WebGL pixel-buffer objects are not covered; on the very
   first navigation of a freshly created tab the wrappers may land
   through the post-load safety net rather than at document creation
   (main frame only in that case). NØR is not fingerprint-proof and
   does not claim to be. Also still done: the `QtWebEngine/x.y`
   User-Agent tag is removed (and the Sec-CH-UA client hints are kept
   consistent with the User-Agent by the request interceptor), WebRTC
   local-interface enumeration is blocked, DNT/GPC signals are sent,
   and tracking scripts are blocked by EasyList/EasyPrivacy before
   they load. See
   `docs/PRIVACY.md#fingerprinting-what-is-mitigated-and-what-is-not`
   and `docs/NOR_Fingerprinting_Research_Report.pdf` for the
   source-verified study behind every technique.
2. **Cosmetic filtering: CSS-only, no scriptlets.** Filter-list
   scriptlets (`##^script:...`, `$redirect=...`, `injected_script`
   resources) are intentionally never executed — that would run
   third-party JavaScript in page context. Procedural cosmetic filters
   (`:has(...)`, `:has-text(...)` selectors) are parsed by the engine but
   not injected (only plain CSS selectors are). Effect: a small subset of
   anti-adblock circumvention filters is inactive.
3. **Site-storage clearing is still deferred to next start.** Qt
   WebEngine offers no public API to wipe IndexedDB/local-storage/service
   workers while the profile is live. The wipe now (a) provably completes
   (unit-tested: the storage tree is gone before the "cleared" claim) and
   (b) runs before the engine initializes. An in-session wipe is not
   available.
4. **Autocomplete is substring-based.** Matching is case-insensitive but
   not diacritic-insensitive: typing French without accents will not
   match titles stored with accents (and vice versa). Fuzzy/pinyin-style
   matching is out of scope.
5. **Filter-list updates need the network.** Offline behaviour is
   safe (cached lists, engine cache, built-in starter list) but obviously
   no new rules arrive. Update checks happen on start (plus manual
   "Update now"); no background scheduler during the session.
6. **Sandbox difference in the test environment only.** CI containers
   without user namespaces cannot start the Chromium sandbox, so the
   *test runners* set `QTWEBENGINE_DISABLE_SANDBOX=1` (and the cookie
   test additionally runs with `--ignore-certificate-errors` for the
   local self-signed endpoint). The browser binary itself never disables
   the sandbox or ignores certificate errors.
7. **Windows 10/11 support is untested.** The code builds with MSVC +
   Qt 6.8 in principle (CMake guards the platform-specific bits) but no
   actual Windows build/launch has been performed by the maintainers —
   see `docs/WINDOWS_BUILD.md`, including the Rust-toolchain notes.
8. **Per-site blocking statistics reset with the session.** The counts
   live in memory only (privacy: no additional persistent record of
   where you browse). They reset on restart and on "Clear browsing data".
9. **Engine debug info on large lists.** Matched-rule diagnostics are
   only kept for rule sets under 5,000 rules (memory); with full
   EasyList loaded, the UI shows counts, not which rule matched.
10. **The built-in fallback engine remains limited.** Without a Rust
    toolchain the browser falls back to the v1.0.0 C++ engine: no
    `$domain=`, no `$match-case`, no cosmetic filtering, simplified
    registrable-domain handling (documented in `docs/FILTER_RULES.md`).
11. **Single-locale filter lists.** Non-English list variants (e.g.
    Arabic/French supplemental lists) can be added as URLs in Settings
    but there is no per-locale default or negotiation.
12. **Third-party cookie scope is per-profile, not per-site.** The
    cookie filter applies browser-wide (matching what Chromium does with
    its own third-party-cookie setting); there is no per-site exception
    UI for cookies yet.
13. **Translation is dynamic-content-unaware.** A full-page translation
    pass snapshots the text nodes present at translate time; content
    added afterwards (infinite scroll, SPA route changes) stays in the
    original language until you translate again. Images of text, canvas
    content and videos are never translated. Translating inherently
    sends the page's text to the configured service (see
    `docs/TRANSLATION.md`); use a local LibreTranslate instance to keep
    it on-device. Public instance availability and translation quality
    are outside NØR's control.
14. **Translation requires a configured service.** NØR deliberately
    ships no default endpoint and no offline model (offline neural
    translation such as Bergamot would add hundreds of MB of models and
    a separate engine integration). Until a service is configured the
    feature refuses with an actionable message.
15. **Toolbar customization covers the optional buttons.** Back,
    forward, reload and the menu cannot be hidden or reordered (they are
    the core navigation set); density and icon size offer three steps
    each. The bookmarks bar remains a single row.
16. **Rendering diagnostics on software-GPU sessions.** QA observed
    `Compositor returned null texture` on the console in some sessions.
    v1.2 investigation: the string lives inside `libQt6WebEngineCore`
    (Qt WebEngine 6.8.2, `render_widget_host_view_qt_delegate_client.cpp`
    — Chromium's compositor answered a frame readback request with an
    empty shared-texture mailbox). It is emitted by Qt, not by NØR code,
    and is triggered by environment combinations (software GPUs /
    Xvfb / Wayland sessions without DMA-BUF sharing) rather than by any
    navigable page. In the verified test matrix (Xvfb + llvmpipe with
    the GPU process running: 18 dispatched smoke modes, 131 checks,
    including accelerated canvas `toDataURL`/`getImageData`/WebGL
    `readPixels` round-trips in `--smoke-fingerprint`) the message does
    not occur and every rendering path works. Because the evidence does
    not support a code defect, v1.2 deliberately does NOT disable GPU
    acceleration globally (that would kill WebGL — this Qt build ships
    no SwiftShader — and would ignore Windows compatibility). Users on
    affected setups can flip the existing, targeted "Software rendering"
    option (Settings → Privacy & Security, applies `--disable-gpu` on
    restart); WebGL-dependent fingerprinting surfaces also fall back as
    documented in `docs/PRIVACY.md`.

17. **Safe Browsing is host-based and list-quality-bound.** Category
    blocking (v1.3) matches HOSTS (domain + subdomains), never URLs:
    a page cannot be blocked individually and a category list cannot
    read which pages you visit. Curated lists can be wrong or
    incomplete — wrongly listed sites are un-blocked via the
    whitelist, and every source is replaceable in Settings. The
    embedded seed lists protect from the first run but are small by
    design; full coverage arrives with the first (or any later)
    update, and the honest per-category counts are always visible.
    Embedded-resource plumbing detail: the seed lists ship in the
    `nor-safebrowsing` static library's own qrc; a missing
    `Q_INIT_RESOURCE` would silently drop them (kept explicit in
    `DomainListManager.cpp`).
18. **Category-list updates need the network** (same as filter
    lists). Offline the last committed database plus the seeds keep
    protecting; no new domains arrive.

## Resolved in this release (for the record)

- ✅ **Tab management (v1.2).** Every tab now has a real X close button
  (a `QToolButton` placed in the tab bar's right slot — the QTabBar
  close-button subcontrol could not be styled without turning
  invisible), middle-click closes a tab (or opens one on the empty
  strip), `Ctrl+T` / `Ctrl+W` / `Ctrl+Shift+T` (reopen stack of 10)
  work everywhere, closing selects the right neighbor, closing the
  last tab closes the window but never the application, and close
  buttons are explicitly freed on tab removal (QTabBar does not delete
  tab widgets itself). Verified by the new `--smoke-tabs` E2E mode
  (12 checks over real mouse/key events) — see also the
  `tabs/js-console-clean` guarantee.
- ✅ **JavaScript console observability (v1.2).** Every page error and
  warning is surfaced on stderr with a `JSCONSOLE` prefix
  (`NOR_JS_CONSOLE=verbose` adds info/log). The `--smoke-console` E2E
  mode pins the contract with a real-jQuery legacy fixture: the
  site-side `$.isArray` / `.selectmenu` errors (obsolete APIs on
  jQuery 4.x) must be surfaced — never swallowed — while the page's
  native fallbacks keep working, and NØR's own `nor://newtab` stays
  error-free.
- ✅ **Restart persistence E2E (v1.2).** The `--smoke-persist`
  seed/verify pair drives the real New Tab page UI to pin a shortcut
  and choose a background, restarts the browser process on the same
  profile home, and asserts both survived.
- ✅ **The newtab title-sync flake.** The pre-existing deterministic
  title-sync failure in `--smoke-newtab` no longer reproduces; the
  four title-sync checks (loaded / newtab / switch-back / failed-load)
  pass as part of the 18-check newtab matrix.
- ✅ **Settings Center.** The old 4-tab dialog became a full sidebar
  settings page (General / Appearance / Search / Privacy & Security /
  Permissions / Performance / Downloads / Languages / About) with
  settings search, restore defaults, per-site permission and privacy
  exceptions, clear descriptions and restart-required indicators —
  every control wired to `AppConfig`, covered by `tst_settings`.
- ✅ **WebAudio / navigator / local-font fingerprinting** (research
  phases 1–3a) shipped on by default; per-site fingerprint exceptions
  (phase-3 compatibility hatch) shipped; WebGL 2 reduction, letterboxing,
  software rendering, UTC mode and the Linux font whitelist shipped as
  off-by-default options (`tst_chromiumflags`, `tst_fingerprint`,
  `--smoke-fingerprint` phases 4–5, `--smoke-webgl2`).
- ✅ v1.1 #1 *EasyPrivacy was silently discarded as "implausible content"*
  → the download validator now recognizes bare URL-substring rules
  ("-tracker.", ".beacon.min.js", "&ev=PageView&"…) that dominate
  EasyPrivacy. Verified with a real download: both lists cache
  (133,588 rules) and the regression test ships in `tst_filterlists`.
- ✅ v1.1 #2 *new-tab "Frequently visited" heading broke the tile grid*
  (injected as a flex item between tiles; visible in RTL) → it is now a
  separate section with its own centered tile row; the curated six
  shortcuts render as one even grid row (verified visually + via the
  `lang/newtab-renders` smoke check).
- ✅ v1.1 #3 *broken bundled Arabic fonts* (HTML error pages saved as
  .ttf) → replaced with genuine Noto Sans/Naskh Arabic (OFL 1.1, license
  bundled in `resources/fonts/OFL.txt`).
- ✅ v1.1 #4 *data races on Qt WebEngine's IO thread* (QSettings reads
  from the request interceptor and the ad-block client) → all
  IO-thread-visible policy is now snapshotted under mutexes and
  refreshed on the GUI thread.
- ✅ v1.1 #5 *smoke-test runner counted crashed modes as passed*
  (PIPESTATUS captured `true` instead of the browser exit code) → the
  runner now captures the real exit code AND fails any mode that
  produced no `SMOKE RESULT` output.
- Also fixed en route in v1.1: no third-party cookie blocking at all
  (added via the Qt 6.8 cookie-store filter), no DNT/GPC signals, no
  unified User-Agent, no WebRTC IP minimization, mixed-content and
  autoplay hardening, and two new end-to-end smoke modes
  (`network-blocking` with the real EasyList: 15 checks; `privacy-
  hardening`: 7 checks).
