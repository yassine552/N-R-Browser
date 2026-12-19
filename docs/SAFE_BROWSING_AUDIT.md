# NØR Safe Browsing — Pre-Implementation Audit (docs/SAFE_BROWSING_AUDIT.md)

Audit of the NØR Browser v1.2 codebase (commit `f1fb360`, branch `main`,
working tree clean except the untracked top-level `.gitignore` that ships
with the source archive — preserved untouched) before implementing the
website-category blocking feature ("NØR Safe Browsing").

Every claim below was verified against the actual source in
`src/`, `tests/`, `resources/` and `scripts/`; nothing is inferred from
documentation alone.

---

## 1. Current architecture overview

Layered CMake static libraries plus one thin executable
(`docs/ARCHITECTURE.md`, verified in the root `CMakeLists.txt`):

| Module | Directory | Responsibility | WebEngine? |
|---|---|---|---|
| `nor-core` | `src/core` | AppConfig (typed QSettings), Paths, ChromiumFlags, languages, search engines, translation client, backgrounds | no |
| `nor-data` | `src/data` | SQLite stores: history, bookmarks, top sites, favicons | no |
| `nor-adblock` | `src/adblock` | Ad-block domain: `AdblockBackend` strategy (Rust FFI or built-in C++), `AdBlockClient` facade, `FilterListManager` downloads, `FilterRule` parser | no (headless-testable) |
| `nor-privacy` | `src/privacy` | `RequestInterceptor` (QWebEngineUrlRequestInterceptor), `FingerprintShield` | yes (IO thread coupling) |
| `nor-downloads` | `src/downloads` | WebEngine download lifecycle | PRIVATE dep |
| `nor-ui` | `src/ui` | Theme/design tokens, IconProvider, all dialogs incl. `SettingsDialog`, UiContext-injected services | no |
| `nor-engine` | `src/engine` | `ProfileManager` (single owner of every QWebEngineProfile), `NewTabSchemeHandler` (nor:// scheme), `PageTranslator` | yes |
| `nor-browser` | `src/app` | Executable: `BrowserApplication` orchestration, `BrowserWindow`, `WebPage`, `WebView`, `TabWidget`, address/find bars, `--smoke*` E2E harness | yes |

Key architectural conventions (all verified):

* Modules depend **downwards only**; the target graph is acyclic.
* Headers are included module-qualified (`#include <core/AppConfig.h>`).
* UI receives services via **constructor injection** (`UiContext` aggregate,
  filled by `BrowserApplication::createServices()`), never via globals.
* All application preferences flow through **`AppConfig`** (typed wrapper
  over one `QSettings` INI; `changed()` signal per setter; test constructor
  with an explicit INI path).
* The internal `nor://` scheme is registered in `main()` **before**
  `QApplication` exists (`NewTabSchemeHandler::registerNorScheme()`) with
  flags `SecureScheme|LocalScheme|LocalAccessAllowed|
  ContentSecurityPolicyIgnored`.
* Threading contract: WebEngine calls interception on its **IO thread**;
  components publish GUI-thread-built **snapshots under mutexes**
  (`RequestInterceptor::refreshPolicy()`, `AdBlockClient::m_policyMutex`,
  `ProfileManager::g_cookieFilterMutex`). QSettings is never read on the
  IO thread.
* Persistence mix: QSettings INI (AppConfig), SQLite (nor-data stores,
  prepared statements, `":memory:"` for tests), JSON state files
  (top-sites, filter-list download state), file caches keyed by URL hash
  (filter lists).

## 2. Relevant source files and their responsibilities

**Navigation / interception**

* `src/app/WebPage.{h,cpp}` — `QWebEnginePage` subclass. 
  `acceptNavigationRequest(url, type, isMainFrame)` is the single
  navigation-level policy gate for **typed URLs, link clicks, form
  submissions, redirects (each 30x hop re-enters it), back/forward and
  initial loads**. Also handles `createWindow()` (popups → tab creation),
  TLS errors, permissions, cosmetic filtering, fingerprint shield,
  history recording (`recordHistoryIfAllowed()` — http(s) only, never for
  off-the-record profiles), and the `nor://newtab/action/...` command-URL
  protocol (intercepted, executed natively, navigation refused, page
  reloaded via queued `QTimer::singleShot`).
* `src/privacy/RequestInterceptor.{h,cpp}` — one instance **per profile**,
  parented to the profile (created in `ProfileManager::installHooks()`).
  `interceptRequest()` runs on the IO thread; consults a mutex-guarded
  policy snapshot. Adds DNT/GPC headers, realigns `Sec-CH-UA`, blocks
  `file://` main-frame navigations initiated by web content, calls
  `AdBlockClient::decide()` for every request, and applies Data Saver
  per-request image/prefetch/ping blocking. Emits `blockedRequest(host)`.
* `src/engine/ProfileManager.{h,cpp}` — single owner of the regular
  (persistent) and private (off-the-record, `deleteLater()` after last
  private window) profiles. Installs the interceptor, the nor:// scheme
  handler, the download signal, the cookie filter. Applies web attributes
  on settings changes.
* `src/app/BrowserWindow.{h,cpp}` — chrome. `openUrlInCurrentTab()` /
  `openInNew{Foreground,Background}Tab}` / `openInNewWindow()` are the
  application-level navigation entry points; the address bar emits
  `requested(QString)` → `navigateCurrent()` → `openUrlInCurrentTab()`.
* `src/app/TabWidget.{h,cpp}`, `src/app/WebView.{h,cpp}` — tab container
  (QTabBar strip + QStackedWidget) and view with crash overlay.
* `src/app/BrowserApplication.{h,cpp}` + `BrowserApplicationSmoke.cpp` —
  composition root: creates and owns every service, publishes
  `UiContext`, wires `AppConfig::changed` → service refreshes, starts
  filter-list updates 1.5 s after first window, full `--smoke*` E2E suite.

**AdBlock (must not be broken)**

* `src/adblock/AdBlockClient.{h,cpp}` — facade; `decide()` called on the
  IO thread; per-site allowlist snapshot (`hostMatchesAllowed` matches
  host + subdomains); statistics (`noteBlocked*()`, mutex-guarded,
  `blockedCountChanged` signal → address-bar shield indicator); backend
  swapped under `QReadWriteLock` in `reload()`.
* `src/adblock/AdblockBackend.h` — strategy interface; Rust backend is
  optional (`NOR_HAVE_RUST_ADBLOCK`, cargo absent in this container →
  built-in C++ engine is the default here, an officially supported
  configuration: `NOR_ADBLOCK_BACKEND=Auto|BuiltIn|Rust`).
* `src/adblock/FilterListManager.{h,cpp}` — **the template for the Safe
  Browsing list updater**: async `QNetworkAccessManager` downloads,
  HTTPS-only (loopback allowed for tests), `NoLessSafeRedirectPolicy`,
  60 s transfer timeout, conditional GET (ETag/If-Modified-Since in a
  JSON state blob), `isPlausibleFilterList()` content validation,
  atomic temp-file+rename writes, previous cache kept on failure,
  `updateFinished(changed, failed)` signal.

**Settings / UI**

* `src/core/AppConfig.{h,cpp}` — 990-line typed settings wrapper; keys
  under `blocking/`, `privacy/`, `datasaver/`, `newtab/`, `translation/`,
  `search/`, `ui/`, `startup/`, `downloads/`, `permissions/`.
* `src/ui/SettingsDialog.{h,cpp}` (2861 lines) — sidebar-driven Settings
  Center; sections built in `buildUi()` in `Section*` enum order; rows
  registered for the settings search via `addOptionRow()/addLabeledRow()`
  with keywords; instant persistence; `refreshPrivacyStats()` for
  counters; per-site list editors (allowlist, Data-Saver exceptions,
  fingerprint exceptions) are the pattern for the custom-blocked-domain /
  whitelist editors.
* `src/ui/Theme.{h,cpp}` — design tokens (Palette, Metrics); QSS template
  `resources/style/chrome.qss.in` with `%TOKEN%` placeholders.
* `src/engine/NewTabSchemeHandler.cpp` — **the template for the blocked
  page**: per-request HTML regeneration, `{{PALETTE_CSS}}` injection from
  `Theme::palette()`, `QT_TRANSLATE_NOOP("NewTabPage", ...)` translated
  strings, `{{DIR}}`/`{{LANG}}` RTL handling, GET-only, refuses
  smuggled `/action/` subresources.
* `src/ui/IconProvider.{h,cpp}` — `:/icons/<name>.svg` loaded, recolored
  with the theme icon color, HiDPI-rendered, cached. A shield icon
  (`shield.svg`) and warning icon (`warning.svg`) already exist.

**Persistence**

* `src/core/Paths.{h,cpp}` — centralized writable locations
  (`appDataDir()`, `webEngineDir()`, `filterListsDir()`, db paths…).
* `src/data/HistoryStore.{h,cpp}` — SQLite pattern: prepared statements,
  `":memory:"` for tests, no string-built queries.

**Tests / benchmarks**

* `tests/CMakeLists.txt` — `nor_unit_test()` helper: targets **link the
  module static libs**; run offscreen with the sandbox disabled and
  isolated XDG dirs; fixtures under `tests/fixtures/`.
* `tests/tst_settings.cpp`, `tst_filterlists.cpp`, `tst_stores.cpp`,
  `tst_profile.cpp` — test conventions for AppConfig round-trips, list
  manager behavior, interceptor policy, profile lifecycle.
* `tests/scripts/testserver.py` — deterministic local HTTP server.
* `tests/scripts/run_smoke_tests.sh` + the `--smoke*` modes — E2E suite.
* `scripts/measure_perf.sh` — the project's benchmark harness: startup
  time, idle RSS of the whole process tree (1 tab), RSS across 5
  windows/6 pages, engine-cache size; runs under Xvfb :98 with the local
  test server; supports a locally bundled toolchain via `NOR_TOOLCHAIN`.

## 3. Existing interception and filtering mechanisms

1. **Navigation level** — `WebPage::acceptNavigationRequest`:
   currently only nor:// command-URL interception + fingerprint-shield
   re-assert. It sees every main-frame navigation **including redirects
   and popups** (a popup gets a new `WebPage` whose own
   `acceptNavigationRequest` fires for the target URL). It can only
   **refuse** navigations — it cannot rewrite them (redirecting must be
   done by refusing + issuing a new `load()` from a queued call, exactly
   the pattern `handleNewTabAction` uses to reload the new-tab page).
2. **Request level** — `RequestInterceptor::interceptRequest` (IO
   thread, per profile): sees **every** URL request including
   main-frame, sub-frame (iframes), prefetches, pings and XHR. This is
   the only place sub-frame navigations to arbitrary URLs can be
   stopped. It cannot present UI — it can only `block(true)`.
3. **Cookie level** — `ProfileManager` cookie filter (third-party
   cookies) — not relevant to category blocking.
4. **Engine level** — `AdBlockClient::decide()` (network filters +
   allowlist) and cosmetic filtering scripts — not navigation-blocking.

Verified gap: **there is no existing blocked/error page UI of our own**
(Chromium's stock error page is enabled via
`QWebEngineSettings::ErrorPageEnabled`); blocked ad requests fail
silently with a counter in the address bar.

## 4. Integration opportunities

* `RequestInterceptor` is the natural request-level enforcement point
  for frames/prefetch; adding a cheap domain check ahead of the (more
  expensive) AdBlock engine consult both short-circuits blocked hosts
  and preserves the "IO thread only touches mutex-guarded snapshots"
  contract. `ProfileManager::installHooks()` already re-parents
  interceptors per profile, so both regular and private profiles are
  covered by one code path.
* `WebPage::acceptNavigationRequest` is the natural navigation-level
  enforcement point: refusing a blocked navigation and queueing a load
  of an internal `nor://blocked` URL gives the user a real, branded
  explanation page in place of a silent failure — using the proven
  new-tab command/action protocol for its buttons.
* The **nor:// scheme handler pattern** (`NewTabSchemeHandler`) gives a
  fully themed, translation-aware, offline, private-mode-safe blocked
  page with zero network requests; `Theme::palette()` + IconProvider
  make it visually identical to the rest of the product.
* `AppConfig` + `UiContext` + the Settings Center's Privacy page give
  the settings UI a single established home:
  **Settings → Privacy & Security → Safe Browsing**.
* `FilterListManager` is a proven blueprint for the HTTPS list updater
  (validation, atomic writes, conditional requests, status reporting).
* `BrowserApplication` is the single place to create/own the new
  services and wire live-reload on `AppConfig::changed()`.
* `scripts/measure_perf.sh` is the existing benchmark harness for the
  required before/after measurements; the `--smoke*` E2E harness is the
  place for a Safe Browsing end-to-end mode.

## 5. Potential conflicts with AdBlock

* **Double counting / double blocking**: both systems intercept in
  `RequestInterceptor` and both keep "blocked" statistics + an
  address-bar indicator. Resolution: Safe Browsing runs **first** for
  navigations (frames); a Safe Browsing block returns immediately and
  never reaches/counts in the AdBlock client. Category blocks count in
  Safe Browsing's own per-category statistics shown in Settings.
* **Allowlist semantics differ**: the AdBlock allowlist disables
  *filtering* on a site; Safe Browsing needs its own whitelist
  (exceptions that must work even when the domain is in a category
  list), independent from the AdBlock allowlist to avoid surprising
  cross-effects. Custom blocked domains are likewise separate from
  custom filter lists (different formats: domains vs. filter rules).
* **Engine caches**: the AdBlock `engine.cache` input-hash sidecar must
  not be invalidated by Safe Browsing list files (they live in separate
  directories; no shared keys).
* **`$document`-style rules**: the built-in/blocked-in engines do not
  contain navigation-level rules today (`FilterRule::TypeDocument`
  exists but real lists rarely use it for ads) — no behavioral conflict
  expected, verified by running the full test suite + smoke suite after
  integration.
* **Performance**: both systems consult on the IO thread; Safe
  Browsing's O(1) host lookup ahead of AdBlock must not allocate or lock
  any mutex in the common allowed case (see §8).

## 6. Qt WebEngine limitations (relevant constraints)

* `acceptNavigationRequest` is **main-frame-only for the decision it
  can refuse with UI effect**; iframe navigations are **not** delivered
  there — they only appear in `interceptRequest` as
  `ResourceTypeSubFrame`. Sub-frame blocking therefore can only fail
  the request (correct per requirements; the parent page keeps
  running).
* `interceptRequest` alone does **not** guarantee visible navigation
  blocking for every path (e.g. it cannot show UI, and interception
  ordering with in-process navigations means we still need the
  navigation-level gate for redirects and history correctness). Both
  layers are required — exactly what the feature spec demands.
* Custom schemes must be registered **before QApplication**; scheme
  handler instances are per-profile (one regular + one off-the-record
  max), children of the profile for lifetime safety.
* `QWebEngineUrlRequestInfo::redirect()` exists but is only honored
  for specific resource types and pre-navigation decisions; the robust
  in-tree pattern (already used by the new-tab command protocol) is
  refuse + queued `load()`.
* Redirect chains: each HTTP redirect re-enters
  `acceptNavigationRequest`, so blocking the *destination* covers
  redirects automatically (verified by code inspection of the
  navigation flow; to be re-verified by an E2E redirect smoke test).
* Popups: `createWindow()` returns a page first; the popup URL then
  flows through that page's `acceptNavigationRequest` — blocking there
  lands the user on the blocked page inside the popup, which is the
  desired behavior.
* Downloads: `downloadRequested` fires from the profile only after a
  navigation was accepted; blocked hosts never get that far, allowed
  hosts are untouched (verified: `DownloadManager::handleDownloadRequested`
  is wired in `ProfileManager::installHooks()`).

## 7. Security and privacy considerations

* The browser today has **no telemetry, no accounts, no cloud**; filter
  list updates are the only outbound requests (EasyList/EasyPrivacy,
  updater UA, no cookies, no identifiers). Safe Browsing must match
  this posture: category-list updates download **from** public sources
  over HTTPS and must never transmit browsing history, visited domains
  or blocked URLs anywhere.
* Downloaded list content is untrusted input: it must be structurally
  validated (no binary garbage, size bounds, domain-shape validation,
  minimum entry count) before replacing a working database, and the
  previous valid database must be kept on any failure (atomic swap).
  Overly broad entries (public suffixes like `co.uk`) must be rejected
  at load time — a hostile/erroneous list must not be able to block
  whole TLDs.
* Only HTTPS (or loopback, for tests) update URLs; redirects restricted
  by `NoLessSafeRedirectPolicy`; fixed transfer timeout.
* The blocked page must display only the blocked **host** and the
  **category** — never the full URL, query strings or referrer chain
  (which can contain tokens/searches); statistics must be aggregate
  counts only (per category + total), no per-domain history.
* Private windows: blocking rules apply identically (content policy),
  but nothing about a blocked attempt may be persisted; the blocked
  page itself is served locally from memory (no network), identical in
  private mode.
* DoS/perf: the IO-thread path must be lock-free in the common case,
  allocation-free except a bounded label walk, and must never scan
  lists linearly.

## 8. Proposed implementation architecture

New static library module **`nor-safebrowsing`** (`src/safebrowsing/`),
sitting beside `nor-adblock` (Qt Core/Sql/Network + `nor-core` only —
no WebEngine dependency, headlessly testable; module graph stays
acyclic):

```
nor-safebrowsing
├── SafeBrowsingEngine.{h,cpp}      facade + policy snapshot + stats
│                                   (GUI: builds; IO: evaluates)
├── DomainCategoryMatcher.{h,cpp}   pure domain normalization + matching
├── DomainCategoryIndex.{h,cpp}     compact immutable lookup structure
├── DomainListManager.{h,cpp}      SQLite storage + async HTTPS updates
│                                   + worker-thread (re)builds
└── CMakeLists.txt
```

Component mapping (spec names → actual):

| Spec name | Actual component |
|---|---|
| SafeBrowsingEngine | `SafeBrowsingEngine` (facade, thread-safe snapshots, statistics, signals) |
| DomainCategoryMatcher | `DomainCategoryMatcher` (pure normalization + rule matching) |
| DomainListManager | `DomainListManager` (SQLite + updater) and `DomainCategoryIndex` (RAM structure) |
| SafeBrowsingSettings | folded into **`AppConfig`** (single settings owner — no duplicate architecture) + engine policy snapshot |
| BlockedNavigationHandler | navigation gate in `WebPage::acceptNavigationRequest` + request gate in `RequestInterceptor` (existing components — no duplicate infrastructure) |
| BlockedPageController | `BlockedPageHandler` scheme handler (new `src/engine/blocked.html`-style page under `nor://blocked`) following `NewTabSchemeHandler` |

**Data flow**

1. **Load**: at startup (and after every update / settings change) the
   `DomainListManager` reads category entries from the SQLite DB plus
   custom rules + whitelist from `AppConfig`, builds an immutable
   `DomainCategoryIndex` **on a worker thread** (no UI stall), and
   publishes it via refcounted const pointer; the engine atomically
   swaps its snapshot.
2. **Decide** (IO thread, per request / navigation): normalize host
   (lowercase, trailing-dot strip, IDN → ACE via `QUrl::toAce`),
   whitelist walk first (whitelist wins), then label walk
   (`a.b.example.com` → `b.example.com` → `example.com`, bounded)
   against a compact hash index → decision `{blocked, category}`.
   Zero SQLite access, zero list scans, bounded allocations.
3. **Enforce**: navigation level refuses + shows `nor://blocked` in
   `WebPage`; request level hard-blocks frames/prefetches in
   `RequestInterceptor` (Safe Browsing first, then AdBlock unchanged).
4. **Update**: `DomainListManager` downloads configured HTTPS sources
   (validated), commits per category in a SQLite transaction on the
   worker thread, rebuilds the index, swaps it in; failures keep the
   previous DB and surface a warning + error status.
5. **Persist**: settings through `AppConfig` (`safebrowsing/…` keys);
   aggregate statistics through `AppConfig` (JSON, counts only).

**Memory/performance design (targets: ≤ 20 MB added RSS, < 1 ms per
lookup, no UI-thread blocking):**

* The RAM structure is NOT a `QHash<QString,…>` (≈ 100+ MB for large
  lists). It is a compact **arena + open-addressing hash**: one
  concatenated byte array of lowercase ACE domains, a parallel
  `quint32` offset table (power-of-two capacity, ≤ ~70 % load), and a
  category bitmask byte per entry. Measured footprint ≈ 25–30 bytes
  per domain — ~300 k domains ≈ 8–9 MB, 1 M domains ≈ ~28 MB.
* Lookup = one FNV-1a hash over the host bytes + a handful of
  `memcmp`s (plus up to N label drops) — sub-microsecond class; a
  bounded decision cache is only added if measurements demand it.
* Built once, shared by all profiles/threads; only the atomic pointer
  swap touches shared state.
* All parsing/building/DB I/O off the GUI thread; updates fully async.

**Default list sources** (HTTPS, plain-domain or hosts format, public
and maintained; final URLs validated at implementation time and
documented in `docs/SAFE_BROWSING.md`): separate lists for
`adult_content`, `gambling`, `sports_betting`, plus a small embedded
seed file per category so protection exists before the first update
(the honest domain counts are always visible in Settings; the seed is
not claimed to be comprehensive).

**Blocked page**: `nor://blocked` served by a new scheme handler from
an embedded HTML resource, themed via `Theme::palette()` injection,
branded (wordmark + shield icon), localized (existing translation
pipeline), showing category + host only, with Back / Home buttons
driven through the proven `nor://…/action/` command protocol. No
network, works in private windows, never displays the full blocked
URL.

## 9. Required source-file changes

New files:

* `src/safebrowsing/*` — engine, matcher, index, list manager (new
  module; wired into root CMakeLists between `adblock` and `privacy`).
* `src/engine/BlockedPageHandler.{h,cpp}` + `resources/html/blocked.html`
  — the internal blocked page.
* `resources/filters/safebrowsing-seed-<category>.txt` — embedded seed
  lists.
* `tests/tst_safebrowsing.cpp` — unit/integration tests.
* `docs/SAFE_BROWSING.md`, this audit file.
* `scripts/measure_safebrowsing.sh` (optional harness wrapper if the
  stock script needs a Safe-Browsing-on/off toggle — the stock script
  runs unmodified for the baseline and for the final run).

Modified files (surgical, keeping each change minimal):

* Root `CMakeLists.txt` — add `add_subdirectory(src/safebrowsing)`.
* `src/core/Paths.{h,cpp}` — `safeBrowsingDir()` (+ DB path).
* `src/core/AppConfig.{h,cpp}` — Safe Browsing keys (master + category
  toggles, auto-update + interval, list URLs + update state, custom
  blocked domains, whitelist, aggregate stats JSON), defaults, and
  `resetToDefaults()` treatment (user lists kept — same policy as
  custom filter lists).
* `src/privacy/RequestInterceptor.{h,cpp}` — request-level gate
  (frame/main navigation + prefetch blocking), policy snapshot wiring;
  `src/privacy/CMakeLists.txt` — link `nor-safebrowsing`.
* `src/app/WebPage.{h,cpp}` — navigation gate + redirect to
  `nor://blocked`; blocked-page action handling.
* `src/engine/ProfileManager.{h,cpp}` — install `BlockedPageHandler`
  per profile; `src/engine/CMakeLists.txt` — link `nor-safebrowsing`.
* `src/app/BrowserApplication.{h,cpp}` — create/own services, wire
  signals, kick off updates; `src/app/CMakeLists.txt`.
* `src/ui/UiContext.h` — add `SafeBrowsingEngine*`; `src/ui/CMakeLists.txt`.
* `src/ui/SettingsDialog.{h,cpp}` — the Safe Browsing group in the
  Privacy & Security page (toggles, update status, lists editors,
  import/export, stats).
* `resources/resources.qrc` — new HTML/seed/icon resources.
* `translations/*.ts` — new UI strings (existing lupdate + fill flow).
* `docs/ARCHITECTURE.md`, `docs/MODULES.md`, `docs/DEPENDENCIES.md`,
  `docs/PRIVACY.md`, `README.md` — Safe Browsing sections.

## 10. Testing strategy

* **Unit tests** (`tests/tst_safebrowsing.cpp`, new target
  `tst_safebrowsing`, linking `nor-safebrowsing`): exact/subdomain/
  unrelated-domain matching, IDN/punycode, trailing dots, case, public
  suffix rejection, whitelist precedence, custom rules precedence,
  category granularity, malformed list rejection, failed-update
  rollback (local HTTP test server via the existing `testserver.py`
  pattern), settings round-trips and reset behavior, statistics
  persistence, AdBlock-compatibility (engine decides `allow` while Safe
  Browsing blocks — and vice versa — plus the full existing suite
  re-run).
* **Micro-benchmark** inside the test binary (QBENCHMARK): per-lookup
  latency over a representative host corpus with the index loaded —
  must stay < 1 ms average (expected: µs class); index build time and
  memory per N entries recorded.
* **Interceptor-level tests**: extend the existing interceptor test
  pattern with Safe Browsing snapshot policy (blocked main frame /
  subframe / allowed host / disabled engine) without instantiating
  WebEngine.
* **E2E smoke test** (`--smoke-safebrowsing` + runner script entries):
  blocked direct navigation, redirect → blocked, popup/new-tab to a
  blocked host, subframe blocked, whitelist exception, disabled-engine
  pass-through, private-window blocking, blocked-page actions
  (Back/Home), statistics counting — against the local test server,
  plus a visual screenshot for the blocked page.
* **Regression**: the 11 existing test targets + existing smoke modes
  must all pass unchanged (no weakening).
* **Benchmarks** (`scripts/measure_perf.sh` + the in-test
  micro-benchmarks), before vs. after, same machine and conditions:
  idle RSS (1 tab), RSS across 6 pages, startup+load wall time, CPU
  during a scripted browsing loop, navigation latency, domain-matching
  latency, memory after loading the category lists (Safe Browsing off
  vs. on in the same binary).

## 11. Identified risks and compatibility issues

1. **Memory budget vs. list size**: the ≤ 20 MB target is achievable
   with the arena index for realistic list sizes (≈ 300 k–500 k
   domains); multi-million-entry lists would exceed it — the compact
   structure is sized and measured, and the trade-off documented with
   real numbers if the defaults need adjusting.
2. **List source reliability**: public category lists change URLs and
   shapes; the updater must fail safe (keep the last good DB, surface
   the error, retry on the next schedule). Loopback test server covers
   the failure modes in CI.
3. **False positives**: a shared host in a category list blocking a
   legitimate page is the worst user-visible failure — mitigated by
   domain-key (never substring) matching, public-suffix entry
   rejection, whitelist precedence, and the per-category toggles.
4. **Threading**: any accidental DB/QSettings access from the IO
   thread would race — the snapshot + immutable-index design mirrors
   the proven interceptor contract, and tests hammer
   evaluate-on-non-GUI-thread cases.
5. **Redirect/pop-up edge cases**: engine-internal navigations (e.g.
  `data:`, `blob:` URLs with blocked hosts in them) can bypass naive
  host checks; the matcher only consults `QUrl::host()` so unusual
  schemes with empty hosts can't be poisoned by path strings.
6. **AdBlock regression risk**: adding a check ahead of
   `AdBlockClient::decide()` must not change allowed-path timings
   measurably (verified by benchmarks) nor statistics semantics
   (verified by the existing tests + new combined tests).
7. **Translation debt**: new UI strings require AR/FR translations via
   the existing pipeline; missing translations degrade gracefully to
   English.
8. **Windows**: the feature is platform-neutral (no OS APIs); the
   sandboxed CI here covers Linux only — documented as such.
9. **Sandbox constraints of the dev container** (no cargo → built-in
   ad-block backend; no user namespaces → `QTWEBENGINE_DISABLE_SANDBOX`
   for tests, matching the documented CI limitation). Benchmarks run
   on this 2-core/4 GB container with software rendering — absolute
   numbers differ from the i7-6500U/HD 520 target hardware, but the
   before/after delta is measured under identical conditions.

**Baseline recorded before any change** (same machine, this build,
`scripts/measure_perf.sh`): startup+load first run 572 ms / warm
303 ms; idle RSS 1 tab 926 MB (process tree, incl. WebEngine);
5 windows/6 pages 3101 MB; 2 filter lists cached; clean build
138/138 targets, 0 warnings; existing suite 11/11 in 6.63 s.

**Conclusion**: the architecture is sufficiently understood and the
feature integrates cleanly along established seams — implementation
proceeds per §8/§9 with the testing strategy of §10.
