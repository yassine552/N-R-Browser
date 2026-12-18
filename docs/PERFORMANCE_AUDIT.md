# NØR Browser v1.3 — Comprehensive Performance, Architecture & Code Quality Audit

- **Date:** 2026-12-12
- **Audited tree:** `work/N-R-Browser-main`, branch `main`, HEAD `4852c49` (clean working tree; no source file was modified by this audit)
- **Implementation status (2026-12-12):** the three P0 findings (NAV-01, MEM-01, SEC-01) have been implemented and verified — root causes confirmed, regression tests added, full suite + smokes re-run, before/after benchmarks measured on the same environment. Details, commands and exact numbers: **`docs/P0_FIX_REPORT.md`**. The P1 phase (2026-12-12) then implemented MEM-02, the SelectionTranslationPopup lifetime finding (P0_FIX_REPORT.md §7.5), CPU-01, CPU-02, RAM-01 and the three low-risk CPU-08 sub-items, each with regression tests and measured before/after numbers: **`docs/P1_IMPLEMENTATION_REPORT.md`**. A follow-up phase (2026-12-12, later the same day) then closed the security remainder of the same record — the new SettingsDialog callback UAF found by a fresh lifetime sweep, SEC-02 and MEM-03(a)/(b) — and completed CPU-08 to evidence: a new concurrency stress harness (tst_concurrency), per-sub-item measurements, the allowlist QSet walk, and two measured deferrals; see Part 2 of **`docs/P1_IMPLEMENTATION_REPORT.md`**. The status column in §11 tracks the state; findings below are kept unchanged as the historical record and remain open work items unless marked FIXED.
- **Method:** full source inspection (all 9 modules, 61 `.cpp` / 49 `.h` files, Rust shim, tests, build system, docs), a clean Release build, the full unit-test suite, the project's own `scripts/measure_perf.sh`, plus purpose-built micro-benchmarks (linked against the built static libraries — see §10.6 for the exact programs; they live outside the project and add no project files).
- **UI/UX freeze:** every proposed change in this report is UI-neutral unless explicitly marked otherwise. One finding (CODE-07) would intentionally change currently-stale pixels; it is flagged and deferred, not scheduled.

**Environment of all measurements (documented per the audit contract):**

| Condition | Value |
|---|---|
| Machine | 2-core virtualized container (Intel Xeon), **not** the i7-6500U target — numbers below are a *baseline for before/after comparison on this same machine*, not absolute predictions for the target laptop |
| RAM | 4,159 MB (container limit) |
| OS / toolchain | Debian 13, kernel 5.10, GCC 14.2.0, CMake 4.5.1 + Ninja, bundled Qt 6.8.2 (gcc_64) |
| Ad-block backend | **BuiltIn C++ engine** (`NOR_ADBLOCK_BACKEND=BuiltIn`) — the container has no Rust toolchain, so the Rust engine was **inspected but not built/measured here** (see §7 and §0.1) |
| Rendering | Xvfb 1366x768, software rendering (`--disable-gpu`), WebEngine sandbox disabled — affects absolute startup/RAM, not relative comparisons |
| Safe Browsing DB scale | real: 127,321 committed domains (all three default public lists auto-downloaded during benchmarking) |

### 0.1 Limitations of this audit (stated up front)

1. **Rust backend not re-measured.** No `cargo` exists in this container (`toolchain/env.sh` sets `NOR_ADBLOCK_BACKEND=BuiltIn` for exactly this reason). All Rust-engine performance statements below are quoted from the project's own recorded assertions (`tests/tst_rustengine.cpp`: <200 µs/request with the full EasyList pair; `perf-measurements.txt` build-time data) and are labeled as such — nothing about the Rust engine was invented here. Building the Rust backend on the target machine and re-running §10 is a required step of the implementation phase.
2. **Container ≠ target hardware.** A 2-core virtual Xeon with software rendering and 4 GB is slower in some paths and faster in others (SSD-backed tmpfs) than the i7-6500U/8 GB/HDD-or-SSD target. All recommendations below are justified by *relative* improvements measurable on this fixed environment.
3. **The 5-"tab" memory number is the project's own approximation** (`scripts/measure_perf.sh` opens 5 separate browser processes). It is reported with that caveat; a true N-tab single-window measurement needs the implementation phase.
4. GPU paths, Windows builds, and `--smoke-webgl2`-style GPU-dependent behaviors were not exercisable under software rendering.

---

## Section 1 — Project Architecture (as actually built)

### 1.1 Module graph (verified against `CMakeLists.txt` of every module)

Nine CMake targets, strict downward-only dependencies, acyclic:

```
nor-core          src/core        AppConfig(QSettings), Paths, SearchEngines,
                                  LanguageManager, TranslationService(QNAM),
                                  BackgroundStore, ChromiumFlags, BackgroundStore
nor-data          src/data        HistoryStore, BookmarkStore (SQLite/WAL),
                                  FaviconStore (PNG files), TopSitesStore(JSON state)
nor-adblock       src/adblock     AdBlockClient (facade) → AdblockBackend interface
                                  ├─ BuiltInAdblockBackend (FilterRule, linear scan)
                                  └─ RustAdblockBackend (FFI, optional)
                                  FilterListManager (downloads, engine cache)
nor-safebrowsing  src/safebrowsing SafeBrowsingEngine (facade/snapshot),
                                  DomainListManager (worker thread + SQLite),
                                  DomainSet (arena hash set), DomainCategoryMatcher
nor-privacy       src/privacy     RequestInterceptor (per-request policy),
                                  FingerprintShield (per-profile scripts)
nor-downloads     src/downloads   DownloadManager (QWebEngineDownloadRequest)
nor-ui            src/ui          Theme, IconProvider, Translucency, 7 dialogs,
                                  AddressBarSuggestions, UiContext (DI bundle)
nor-engine        src/engine      ProfileManager (profile owner), NewTabSchemeHandler,
                                  BlockedPageHandler, PageTranslator
nor-browser       src/app         executable: BrowserApplication (composition root),
                                  BrowserWindow/TabWidget/WebView/WebPage/AddressBar/FindBar,
                                  BrowserApplicationSmoke (E2E harness in the same binary)
```

This is a genuinely layered architecture, not nominal layering: includes are module-qualified, `nor-browser` is the only place that sees everything, and static libraries mean a change recompiles once. The modularization is *beneficial and should be kept* — the project's own recorded numbers (v1.2 monolith: whole tree ≈ 7 m 55 s; modular: 2 m 54 s; unit tests 12/12 in 5.9-6.8 s) were re-confirmed here (clean build of all 156 targets + 12/12 tests passing in 6.01 s).

### 1.2 The two hot paths (where per-request work actually happens)

**A. Request interception (Qt WebEngine IO thread, runs for every subresource):**
`RequestInterceptor::interceptRequest` → policy snapshot (mutex-copied `Policy` with `QStringList`) → DNT/GPC headers → UA-CH consistency (`info.httpHeaders()` full copy on every HTTPS request) → file:// main-frame guard → **SafeBrowsingEngine::evaluate** (snapshot copy of refcounted `DomainSet`s, normalize host, whitelist walk, merged-set walk) → **AdBlockClient::decide** (2 mutex locks, host lower-casing, linear allowlist scan, backend `decide()` under read lock) → Data-Saver checks. Blocked requests emit two cross-thread signals per block (`AdBlockClient::blockedCountChanged` + `RequestInterceptor::blockedRequest`).

**B. Navigation gate (GUI thread, once per navigation):**
`WebPage::acceptNavigationRequest` → nor:// action command gating → SafeBrowsing evaluate → `urlChanged` → cosmetic-filter script update + fingerprint-shield re-assert → `loadFinished` → history upsert + generic cosmetic filters (2 JS round-trips) + shield late-apply + translate-offer probe.

### 1.3 Threading model (verified)

- **GUI thread:** all stores, `AppConfig`, both list managers, `AdBlockClient::reload`, `FilterListManager::initialize` (parses lists), `SafeBrowsingEngine::refreshPolicy` (merged-set rebuild), `Theme::apply`.
- **WebEngine IO thread:** `interceptRequest`, `AdBlockClient::decide`, `SafeBrowsingEngine::evaluate` (all use the snapshot/lock pattern — correct).
- **Worker thread:** `SafeBrowsing::DatabaseWorker` (SQLite open/commit/index build — correct, `moveToThread` + queued invocation, thread-named connection).
- The one thread-boundary violation found is MEM-01 (§3), the rest is disciplined.

### 1.4 Startup sequence (`main.cpp` → `BrowserApplication`)

`registerNorScheme` → **`applyEarlyChromiumPrivacyFlags` (BUG: SEC-01)** → QApplication → org/app names → bundled Arabic fonts → pending-wipe → CLI parser (24 smoke options) → `Theme::apply()` (17.5 KB QSS built from template, applied once) → `BrowserApplication()` ctor: 16 service constructions, 2 SQLite opens, `FilterListManager::initialize()` (**synchronous engine parse — see NAV-01**), Safe Browsing init (async on worker) → first window → deferred `updateAll()` at +1.5 s (ad-block lists) and +5 s (Safe Browsing lists).

---

## Section 2 — Performance Findings (CPU / RAM / navigation / startup)

Findings are ordered by measured impact. Each has the required fields. "UI-impact" states whether fixing it can change any visible behavior.

---

### NAV-01 — CRITICAL (P0): downloaded EasyList/EasyPrivacy are fed into the linear-scan BuiltIn engine; the browser becomes unusable and 815 MB heavier per process

- **Affected files:** `src/adblock/FilterListManager.cpp` (`updateNow()` :249–284, `onReplyFinished` :410–418), `src/adblock/AdBlockClient.cpp` (`reload()` :46–103), `src/adblock/BuiltInAdblockBackend.cpp` (`decide()` :70–90), `src/adblock/FilterRule.cpp` (`matches()` :223–238)
- **Class/function:** `FilterListManager::updateNow` (no backend-capability gate) + `BuiltInAdblockBackend::decide` (linear scan, URL re-serialized per rule)
- **Observed problem (all measured in this audit):** default settings ship `adBlockListUrls = easylist.to + easyprivacy` (AppConfig.cpp:148-149) with auto-update **on**. With the Rust backend unavailable (this container, and any build without a Rust toolchain), the downloaded pair is parsed into 103,622 retained `QRegularExpression` rules and scanned linearly per request:
  - `decide()` per request: **mean 127.4 ms** (p50 143 ms, max 151 ms) on the IO thread — a page with 50 subresources pays ~6.4 s of pure filter CPU.
  - Engine parse: **9.78 s**, on the GUI thread, and — because `engineCacheSupported()` is false for the BuiltIn backend, so `loadEngineCacheIfValid()` always falls through to a full `reload()` — **repeated at every startup**: startup+load measured **12,504 ms / 14,134 ms** (vs 379 ms without lists, same machine).
  - Engine RAM: **+834,348 kB (815 MiB)** per browser process (8.05 kB per retained rule).
  - First-run update storm (default config, live network): whole tree pinned at ~100 % of one core for ~14 s while RSS climbed 333 MB → 1,272 MB for a single tab.
- **Technical explanation:** `BuiltInAdblockBackend::decide()` loops over every rule and `FilterRule::matches()` re-runs `requestUrl.toString(QUrl::FullyEncoded).toLower()` (measured 0.39 µs) plus a regex match (measured 0.68 µs isolated) **per rule** — the URL string is rebuilt 103,622 times per request. Nothing gates downloads on `backend->supportsEngineCache()`/backend identity; docs position the BuiltIn engine for the starter list ("worst case: the built-in starter list", docs/ADBLOCK_ENGINE.md:107) but the code never enforces it. The engine is therefore O(list-size) in both RAM and per-request CPU by design of the fallback path, and the default auto-update silently selects the worst case.
- **Proposed solution (pick one, both are ~10 lines):**
  1. Gate downloads on engine capability: in `updateNow()`, when `!m_client.engineCacheSupported()` (i.e. BuiltIn), skip remote lists and record a warning ("the built-in engine uses only the embedded starter list; build with the Rust backend for EasyList"). This matches the documented intent exactly.
  2. Alternatively cap the BuiltIn engine: refuse `addList()` payloads whose rule count exceeds a fixed budget (e.g. 5,000 retained rules) so a downloaded list can never degrade the fallback engine into O(100k)-scan territory.
- **Expected benefit (measured deltas):** with the gate, BuiltIn builds keep the measured pre-download state: 68 µs/request, +2.3 MB RAM, 379 ms startup; the 815 MB / 127 ms-per-request / 12.5 s-startup state becomes unreachable. With the Rust backend present (target machine), the same lists are handled by adblock-rust with its engine cache — the audit's startup/RAM numbers for that path are the design contract to re-verify (§7).
- **Risk of regression:** low — the change only *refuses* a configuration that currently produces a measured unusable state; filtering still works (starter list + custom lists). Risk is user-visible surprise ("lists no longer update on BuiltIn builds") → mitigate with the Settings warning string.
- **Required tests:** extend `tst_filterlists` (a) `updateNow` on a BuiltIn client must not fetch (loopback server hit-count stays 0); (b) with a Rust-capable client, fetch+reload works as today; add a unit test asserting `AdBlockClient::reload()` retains ≤ N rules under BuiltIn if option 2 is chosen. Re-run `--smoke-blocking` on both backends.
- **UI-impact:** none (functional gating only).

---

### CPU-01 — HIGH (P1): Safe Browsing list downloads are fully parsed on the GUI thread — twice

- **Affected file:** `src/safebrowsing/DomainListManager.cpp` — `onReplyFinished` :455–469 (parse for validation) and `DatabaseWorker::storeList` :99–119 (parse again for commit)
- **Class/function:** `DomainListManager::onReplyFinished` → `parseDomainList(raw)` :459; worker re-parses at :106
- **Observed problem:** for every downloaded category list, `onReplyFinished` runs **on the GUI thread**: `isPlausibleCategoryList(raw)` (UTF-8 conversion + full `split('\n')` materializing every line), then a full `parseDomainList(raw)` — `QString::fromUtf8` per line + `QUrl::toAce` per token + normalized `QByteArray` per domain — **allocating the whole result vector only to read `.size()`**, then discards it. The worker then re-parses the identical bytes. With the real default lists (127,321 domains total committed during this audit's runs) this is seconds of GUI-thread CPU and allocations per list, per update, on top of the double work.
- **Technical explanation:** validation and parsing are conflated; the plausible-check already loops max 200 lines but *after* materializing the full line list; `parseDomainList` has no bounded mode.
- **Proposed solution:** validate cheaply on the GUI thread (byte-scan bounded to the first 200 candidate lines without `split()`/`QVector` materialization — e.g. walk `raw` with `indexOf('\n')`), and pass the raw bytes to the worker, which already does the authoritative parse+size check before committing (keep the `kMinListEntries` gate there).
- **Expected benefit:** removes the multi-second GUI stall category entirely from list updates; halves total parse work (measured parse cost per list is the dominant CPU of the update path after download).
- **Risk of regression:** low — validation logic moves, thresholds unchanged; a malformed list is still rejected by the worker before commit.
- **Required tests:** `tst_safebrowsing` already covers DB lifecycle vs local server — add: (a) implausible list still rejected, (b) commit counts unchanged, (c) a new test asserting `onReplyFinished` performs no full-list allocation (e.g. by feeding a 10 MB list and measuring the call time budget on the GUI thread < 50 ms).
- **UI-impact:** none.

---

### CPU-02 — HIGH (P1): `SafeBrowsingEngine` rebuilds the 127k-entry merged set on *every* settings change

- **Affected file:** `src/safebrowsing/SafeBrowsingEngine.cpp` — `refreshPolicy()` :109–123 → `publishSnapshotWith()` :138–167
- **Class/function:** `SafeBrowsingEngine::publishSnapshotWith` — `categoryIndex->entries()` + `Builder` re-add of every entry + `DomainSet::build`
- **Observed problem (measured):** the merged-set rebuild at the real post-update scale (127k entries) costs **56–60 ms** on this machine, all on the GUI thread. It runs on **every** `AppConfig::changed` — any settings toggle, and also `AppConfig::setWindowGeometry` at every window close — regardless of whether the category index or the custom rules actually changed.
- **Technical explanation:** `refreshPolicy` always re-merges (deliberately, so removed custom rules vanish), but nothing memoizes the (index-pointer, custom-list) inputs; the merge is O(N) with one `QByteArray` copy + hash insert per domain.
- **Proposed solution:** cache the merged set keyed by `(categoryIndex.data(), hash-of-sorted-custom-rules)`; skip the rebuild when both are unchanged and only policy bits differ. The rebuild then happens only when lists update or the user edits custom rules/whitelist.
- **Expected benefit:** eliminates repeated 60 ms GUI stalls during settings interaction (which fires `changed()` dozens of times in quick succession — see CPU-04) and at window close.
- **Risk of regression:** low — key must include the whitelist too; keep the existing "rebuild from raw index" semantics on any custom-rule edit.
- **Required tests:** `tst_safebrowsing` — add a test toggling an unrelated setting N times and asserting one rebuild (count via a test hook or timing budget); existing toggle/custom/whitelist tests already cover correctness of the rebuild itself.
- **UI-impact:** none.

---

### RAM-01 — HIGH (P1): per-blocked-request cross-thread signal storm into every window

- **Affected files:** `src/adblock/AdBlockClient.cpp` (`noteBlocked` :231–239, `noteBlockedForSite` :241–250), `src/privacy/RequestInterceptor.cpp` (`emit blockedRequest` :278), `src/app/BrowserWindow.cpp` (`blockedCountChanged` → `updateBlockIndicator` :103–105, :1413–1433), `src/safebrowsing/SafeBrowsingEngine.cpp` (`noteBlocked` :239–261)
- **Class/function:** `AdBlockClient::noteBlocked*` / `SafeBrowsingEngine::noteBlocked` (IO thread) → queued GUI events per block
- **Observed problem:** every blocked request posts a queued signal to *each* connected window (2 signals per block: `blockedCountChanged` + `blockedRequest`), and each delivery re-queries `blockedForSite()` (mutex + hash) and re-sets the address-bar action icon/text/tooltip unconditionally. A tracker-heavy page (100+ blocks) posts hundreds of GUI events per window; a multi-window session multiplies it. `SafeBrowsingEngine::noteBlocked` additionally emits `blockedCountChanged` per blocked request from the IO thread.
- **Technical explanation:** counters are cumulative, so intermediate emissions carry no information — only the final value matters for display.
- **Proposed solution:** coalesce at the GUI side: one 100–250 ms single-shot refresh per window (mirrors the existing AddressBar/TopSites debounce pattern); optionally emit the SB signal from the existing 5 s stats timer only. The IO-thread counters stay as they are (cheap atomics).
- **Expected benefit:** removes O(blocks × windows) queued events and redundant address-bar updates; measurable as GUI-thread time on tracker-heavy pages (this is the main contributor to per-request GUI overhead that scales with blocking).
- **Risk of regression:** low — the counter display lags by ≤250 ms (same class of change as the existing 120 ms suggestion debounce).
- **Required tests:** unit test: emit `noteBlocked` × 500 from a non-GUI thread, assert ≤ N queued deliveries at the window (or assert via `updateAddressBarStats` call count); `--smoke-blocking` must still pass with correct totals.
- **UI-impact:** none (same final numbers, coalesced delivery).

---

### CPU-03 — MEDIUM (P2): New Tab render does everything twice, per request, on the GUI thread

- **Affected files:** `src/engine/NewTabSchemeHandler.cpp` (`buildHtml` :271–276, :322–324, :433), `src/data/TopSitesStore.cpp` (`topSites` :440–441, removal-list scan :457–460), `src/core/BackgroundStore.cpp` (per-request file reads)
- **Class/function:** `NewTabSchemeHandler::requestStarted` → `buildHtml` / `TopSitesStore::topSites`
- **Observed problem:** every `nor://newtab` request (every Ctrl+T; every reload; and every *other* open new-tab tab reloads on each `newTabCustomizationChanged`, BrowserWindow.cpp:93–100): re-reads the 50 KB template from the qrc, runs ~80 `QString::replace` calls, executes `HistoryStore::allEntries()` **twice** (once inside `topSites()`, once for suggestions — each hydrating up to 4,000 rows into `HistoryEntry` structs), plus per-tile favicon `stat` calls; `TopSitesStore` scans the 4,000-entry loop against `QStringList` removal lists (O(N×R)) and re-parses every search-engine template per entry. Background images are re-read from disk per request (files are small — total bundled set 1.25 MB — so cost is bounded, but it is pure waste).
- **Technical explanation:** no caching layer for the assembled page state; the two `allEntries()` fetches are independent.
- **Proposed solution (behavior-neutral subset first):** (a) share ONE `allEntries()` fetch between top-sites and suggestions; (b) convert the removal lists to `QSet<QString>`; (c) a small `QHash<QString, QByteArray>` for background/thumb bytes. Optional (needs care): cache rendered HTML keyed by (language, theme, config-generation, history-generation) — this changes live-update timing, so keep it out of the first pass.
- **Expected benefit:** halves DB hydration per newtab, removes O(N×R) scans and repeated disk reads; newtab open cost is the most repeated O(N) UI-thread path in the app.
- **Risk of regression:** low for (a)-(c); the optional HTML cache risks stale tiles until next signal — defer.
- **Required tests:** `tst_topsites` (852 LOC, 38 test functions) already covers ranking/edge cases; add a test that both consumers see identical data from the shared fetch; `--smoke-newtab` + `--smoke-topsites` visual matrices must pass unchanged.
- **UI-impact:** none for (a)-(c).

---

### CPU-04 — MEDIUM (P2): `AppConfig::changed` fires a full application sweep per setter call, and half the setters are unguarded

- **Affected files:** `src/core/AppConfig.cpp` (guarded setters e.g. `setBlockThirdPartyCookies` :457–464 vs unguarded `setLanguage` :302, Safe Browsing toggles :380–389, `setWindowGeometry` :682, ~30 more), `src/app/BrowserApplication.cpp` (`onSettingsChanged` :319–346), `src/app/WebPage.cpp` (`applyFingerprintShield` :768–789)
- **Class/function:** `AppConfig::*setter` → `changed()` → `BrowserApplication::onSettingsChanged` (engine cache refresh + profile attributes + `findChildren<WebPage*>()` sweep + per-page script re-assert) and, via the same signal, CPU-02's merged rebuild.
- **Observed problem:** interacting with the Settings dialog emits `changed()` dozens of times in quick succession; each emission re-runs the whole pipeline including IPC-ish script-collection work on every open page. `setWindowGeometry` (emitted at window close) triggers the same sweep for nothing. Several setters emit even when the value is unchanged (the codebase already contains the correct `if (new == old) return;` pattern in half the setters — inconsistent).
- **Technical explanation:** no signal compression; no no-op guards on half the setters.
- **Proposed solution:** (a) add the existing early-return guard to every setter (mechanical, zero-risk); (b) compress `changed()` with a 50–100 ms single-shot coalescer in `BrowserApplication` before running the sweep (keep synchronous semantics where a caller needs immediacy — e.g. engine toggle — by exposing a `changedNow` critical path or compressing only the expensive fan-outs).
- **Expected benefit:** settings interaction and window close stop paying N × (page-sweep + 60 ms SB rebuild); measurable with a test that counts pipeline runs.
- **Risk of regression:** medium-low — compression changes timing; the settings UI is written expecting eventual consistency, but each toggle's *immediate* effect (e.g. DNT header) must be re-checked.
- **Required tests:** new `tst_settings` case asserting no-op setters don't emit; `--smoke-privacy` (DNT/GPC/UA end-to-end) and `--smoke-fingerprint` must pass after compression.
- **UI-impact:** none (all end states identical; only intermediate churn removed).

---

### RAM-02 — MEDIUM (P2): favicon PNG re-encoded and re-written on every `iconChanged`, unconditionally, on the GUI thread

- **Affected files:** `src/app/TabWidget.cpp` (:305–317), `src/data/FaviconStore.cpp` (`capture` :48–86)
- **Class/function:** `TabWidget` icon wiring → `FaviconStore::capture`
- **Observed problem:** every navigation that yields an icon re-composites a 36×36 pixmap, PNG-encodes it and atomically writes it to disk — even when the bytes on disk are identical. `iconChanged` fires more than once per navigation on redirect chains/higher-resolution candidates.
- **Proposed solution:** short-circuit: compare a cheap fingerprint (e.g. first 16 bytes hash of the PNG, or image cache-key + mtime) and skip identical rewrites; keep the atomic-write path for real changes.
- **Expected benefit:** removes repeated PNG encode + write from the common no-change case during navigation bursts.
- **Risk of regression:** low — freshness semantics preserved (icon *upgrades* still write).
- **Required tests:** `tst_stores`/`tst_profile` favicon cases; add "same icon twice → one write" assertion.
- **UI-impact:** none.

---

### RAM-03 — MEDIUM (P2): Downloads dialog destroys and rebuilds every row per progress tick

- **Affected files:** `src/downloads/DownloadManager.cpp` (`bindProgressSignals` :35–44, `itemsChanged` :223), `src/ui/DownloadsDialog.cpp` (`refresh` :56–122)
- **Class/function:** `DownloadItem::changed` → `DownloadManager::itemsChanged` → `DownloadsDialog::refresh`
- **Observed problem:** `receivedBytesChanged` fires many times per second during a transfer; each emission triggers `m_list->clear()` + full widget-tree rebuild for every item while the dialog is open.
- **Proposed solution:** update progress in place (store row widgets per item id), or throttle `itemsChanged` to a 100–200 ms single-shot when only byte counts moved.
- **Expected benefit:** bounded, constant-cost progress UI during downloads.
- **Risk of regression:** low.
- **Required tests:** `--smoke-download` end-to-end must pass; add a unit test for throttled emission.
- **UI-impact:** none (same content).

---

### CPU-05 — MEDIUM (P2): History dialog: synchronous LIKE scan + 500-row rebuild per keystroke, no debounce

- **Affected file:** `src/ui/HistoryDialog.cpp` (:34, :63–87)
- **Class/function:** `HistoryDialog::refresh`
- **Observed problem:** every keystroke runs a full-table `LIKE '%…%'` scan (unindexable by design — the search is substring) plus up to 500-row widget rebuild; additionally, every `historyChanged` while the dialog is open (i.e. every page load anywhere) triggers the same 500-row rebuild. Contrast: AddressBar debounces 120 ms, TopSites 250 ms — this dialog has neither.
- **Proposed solution:** 150–250 ms debounce on `textChanged`; coalesce `historyChanged` while visible; optional: use the already-fetched `recent()` rows for client-side prefix filtering before falling back to SQL.
- **Expected benefit:** typing latency in the History dialog stops scaling with DB size; the dialog stops re-rendering on every navigation.
- **Risk of regression:** low.
- **Required tests:** `tst_stores` search semantics unchanged; manual/dialog-level check that results are identical after debounce.
- **UI-impact:** none.

---

### CPU-06 — MEDIUM (P2): whole-app stylesheet re-application multiplied per window, plus double persistence

- **Affected files:** `src/app/BrowserWindow.cpp` (`applyUiSettings` :81–89, :905–927), `src/ui/Theme.cpp` (`apply` :311–392), `src/ui/SettingsDialog.cpp` (:2014–2044)
- **Class/function:** every window's `AppConfig::changed` handler independently runs `Theme::apply()` (re-reads the 17.5 KB qrc template, ~35 whole-string replaces, `qApp->setStyleSheet` = full re-parse + re-polish of every widget in every window, plus `qApp->setFont`) and `IconProvider::clearCache()` — W windows ⇒ W re-applies that wipe each other's rebuilt icon cache; the Settings path *also* persists the same QSettings keys twice (`setUiTheme` + `Theme::setSchemeKey`), each triggering the re-style pipeline.
- **Proposed solution:** hoist the re-style to one app-level slot (e.g. in `BrowserApplication::onSettingsChanged`, guarded by a single signature check) so it runs once; remove the duplicate `Theme::set*` writes (keep one).
- **Expected benefit:** one re-style instead of W + removes a redundant disk write per change.
- **Risk of regression:** low-medium — the stylesheet string is identical each time (template + same inputs), so visual output is unchanged; verify with `--smoke-chrome` screenshot matrix.
- **Required tests:** `--smoke-chrome` (appearance matrix) before/after pixel-identical; `tst_settings` persistence round-trip.
- **UI-impact:** none (identical stylesheet string ⇒ identical pixels).

---

### CPU-07 — MEDIUM (P2): bookmark-bar emptiness check materializes the whole bookmarks table; hamburger menu re-decodes every favicon on every open

- **Affected files:** `src/app/BrowserWindow.cpp` (`refreshBookmarksRowVisibility` :869–878 uses `bookmarks()` full SELECT; `bookmarkIcon` :855–867 stat+read+PNG-decode per bookmark), `src/ui/Translucency.cpp` (:131–163 XCB atom interning per call)
- **Observed problem:** `BookmarkStore::count()` exists but is unused here; every tab open/close and config change pays a full `SELECT *` + `QVector` materialization just to test emptiness, plus two XCB atom-intern round-trips per translucency update (atoms are never cached); every menu open re-decodes N favicon PNGs.
- **Proposed solution:** use `count()`/cached-emptiness flag; cache the two XCB atoms as members; `QPixmapCache` keyed by host for favicon icons.
- **Expected benefit:** per-tab-open cost reduced; constant work per menu open.
- **Risk of regression:** low.
- **Required tests:** `tst_stores` (bookmark semantics); `--smoke-chrome` (menu screenshots unchanged).
- **UI-impact:** none.

---

### CPU-08 — LOW (P3): interceptor micro-overheads (bundle)

Measured individually in §10.5; together they are the difference between the measured ≈70 µs and a projected ≈30 µs per-request path on this machine in the default pre-download state (projection to be confirmed by re-measuring after the fix):

- `RequestInterceptor::interceptRequest` copies the whole `Policy` (incl. `QStringList`/`QString` members) under a mutex per request (RequestInterceptor.cpp:179–183). → publish it as one `QSharedPointer<const Policy>` swapped atomically; the copy becomes a refcount bump. **UI-impact: none.**
- `info.httpHeaders()` copies the entire header map on **every HTTPS request** to look for one header (RequestInterceptor.cpp:201–213). Qt 6 offers no single-header getter, so the check itself is the cost; consider gating it behind "UA was overridden" (only then can a mismatch exist) — with the unified UA the check is documented as a no-op by construction. **UI-impact: none.**
- `AdBlockClient::decide` takes two mutexes (`m_policyMutex` for the enabled flag, again inside `hostAllowed` for the allowlist) + a linear allowlist scan per request (AdBlockClient.cpp:122–140). → fold both into one snapshot `QSharedPointer` + keep the linear scan (allowlists are tiny) or a `QSet`. **UI-impact: none.**
- `SafeBrowsingEngine::evaluate` normalizes the host **before** checking `snapshot.enabled` (SafeBrowsingEngine.cpp:195–217) — measured 0.28 µs + allocations wasted on every request when the feature is off. → check the snapshot first. **UI-impact: none.**
- `DomainCategoryMatcher::hostMatches` calls `normalizedHost.mid(start)` per label-walk step (DomainCategoryMatcher.cpp:131–141): measured up to **8 heap allocations per request** for deep hosts, contradicting the in-code comment "no copies, no new allocations". → add `DomainSet::lookup(const char *data, int length)` (FNV over a range) and walk by offset. **UI-impact: none.**
- `FilterRule::matches` re-serializes `toString(FullyEncoded).toLower()` per rule (measured 0.39 µs of the 0.68 µs per-rule cost — NAV-01's multiplier). If the BuiltIn engine is retained as anything more than a starter-list fallback, hoist the URL string out of the rule loop and lowercase once. **UI-impact: none.**

- **Required tests for the bundle:** all existing ad-block/Safe Browsing/privacy unit tests + smokes (`--smoke-blocking`, `--smoke-privacy`, `--smoke-safebrowsing`) must pass; re-run the §10.5 micro-benchmark and record the new per-request numbers.

---

## Section 3 — Memory Safety Findings

### MEM-01 — HIGH (P0): use-after-free — translation network callbacks outlive the WebPage

- **Affected files:** `src/engine/PageTranslator.cpp` (`translateNextBatch` :246–305, size-mismatch fallback :285–299, `translateTitle` :332–344), `src/core/TranslationService.cpp` (reply wiring :250), `src/app/WebPage.cpp` (:124–127, ~:130)
- **Class/function:** `PageTranslator::translateNextBatch` captures raw `this` in the `TranslationService::translate` callback; the `QNetworkReply::finished` connection's receiver is the **app-lifetime** `TranslationService`, not the translator
- **Observed problem (verified in source):** `PageTranslator` is a QObject child of the `WebPage` and dies with it (tab close, crash teardown). A translation batch in flight when the tab closes delivers its callback into freed memory: the guard `if (m_state != State::Translating)` (e.g. :251) is itself a read of freed memory → crash/use-after-free. The `runJavaScript` callbacks in the same class are safe (they die with the page); the *network* path is not. Window: user-initiated page translation + tab close/network latency.
- **Proposed solution:** make the lifetime explicit — pass a context object to `TranslationService::translate` and connect the reply to it (`connect(reply, &QNetworkReply::finished, context, …)`, auto-disconnect on destruction), or capture `QPointer<PageTranslator>` in the lambdas and check it. Apply to the batch path, the per-segment fallback (which issues up to 40 in-flight requests per batch) and the title path.
- **Expected benefit:** removes the only cross-thread lifetime defect found in the UI/engine layer; eliminates a crash class (translate + close tab).
- **Risk of regression:** low — pure lifetime hardening.
- **Required tests:** new unit test in `tst_translation`: start a translation against the mock service, destroy the translator mid-flight, finish the reply, assert no crash (ASan/valgrind run of the test suite recommended for the implementation phase); existing translation tests + `--smoke-translation` must pass.
- **UI-impact:** none (strictly a crash fix).

### MEM-02 — MEDIUM (P1): bounded heap over-read in `DomainSet::lookup` for long host names against short terminal entries

- **Affected file:** `src/safebrowsing/DomainSet.cpp` — `lookup` :114–140 (`candidate[length]` at :132)
- **Class/function:** `DomainSet::lookup`
- **Observed problem:** the probe compares `candidate[length] == '\0'` where `length` is the *needle's* length (up to 253 after normalization). If the needle is long and the probed candidate is a short domain stored near the end of the arena, `candidate + length` reads past the arena `QByteArray`'s allocation — a bounded (≤ ~253 byte) read-only over-read, reachable from any request host (the walk feeds host suffixes as needles) and influenced by downloaded list contents (they define arena layout).
- **Technical explanation:** the length check is the right idea (it doubles as the terminator alignment check) but reads *before* proving the read is in-bounds. The arena has no slack beyond its single NUL terminator.
- **Proposed solution:** store each domain's length alongside its payload (a parallel `quint8`/`quint16` array; max domain length is 253 so a `quint16` suffices — or guard with `if (length > m_arena.size() - (entry - 1)) { probe on }`). Zero cost to the hot path when done as a length-array compare.
- **Expected benefit:** removes a memory-safety edge; keeps lookup allocation-free.
- **Risk of regression:** low — pure addition; matching semantics unchanged (test asserts `notexample.com` never matches).
- **Required tests:** `tst_safebrowsing` DomainSet cases (already assert no-suffix false positives); add a case with a 250-byte needle against a single short entry at arena end; run the suite under ASan in the implementation phase.
- **UI-impact:** none.

### MEM-03 — LOW (P2): lifetime/ownership notes (verified, mostly already correct)

- `DownloadItem` keeps a raw `QWebEngineDownloadRequest*` ("owned by the profile") that goes stale after terminal states; `cancel()` guards by state, so no defect today — wrap in `QPointer` for hygiene (`src/downloads/DownloadManager.cpp`, `DownloadManager.h:50`).
- `DomainListManager::~DomainListManager` does `quit()` + `wait(5000)` on the worker thread; a mid-transaction shutdown can block up to 5 s at exit (or, if the wait times out, destroy a running thread). Bounded and rare; acceptable, but a `buildIndex` cancellation flag would make shutdown deterministic (`DomainListManager.cpp:337–341`).
- **Positives verified (do not "fix"):** the refcounted-snapshot handoffs (`QSharedPointer<const DomainSet>`, single refcount group — the header comment at DomainSet.h:131–136 documents exactly why raw-pointer re-wrapping would double-free), `ProfileManager`'s ordered teardown (windows → stats flush → profiles → SB services → children), `QPointer` window list, `deleteLater` for the private profile after the last window, per-tab close-button `deleteLater` in `TabWidget::closeTab`, `WA_DeleteOnClose` + `windowGone` from `~BrowserWindow`. No leak was found in tab open/close cycles; `m_blockedPerSite` grows per first-party host per session only (in-memory, bounded by sites visited).

---

## Section 4 — Code Quality Findings

### CODE-01 — LOW (P3): dead code (all verified: no callers)

| Item | Location |
|---|---|
| `BrowserApplication::onWindowDestroyed()` | src/app/BrowserApplication.cpp:308–311 (never connected; removal happens via the `windowGone` lambda) |
| `TranslationBar::currentTarget()` | src/ui/TranslationBar.cpp:160–163 |
| `WebView::zoomLevel()` | src/app/WebView.h:15 |
| `FindBar::isActive()` | src/app/FindBar.h:22 |
| `HistoryStore::mostVisited()` | src/data/HistoryStore.cpp:150–170 (test-only caller) |
| `BookmarkStore::bookmarkForUrl()` | src/data/BookmarkStore.cpp:161–175 (test-only caller) |
| `DownloadItem::setState()` | src/downloads/DownloadManager.cpp:95–101 (private, never called) |
| `topSitesChanged` signal machinery | src/data/TopSitesStore.cpp:164–167, :623, :631 — the 250 ms debounce timer runs per navigation but **zero receivers** connect to it (misleading API + dead per-navigation work) |
| bookmarks `folder` column | schema+binding only; the UI never passes folders |
| duplicate entries in `kTwoLevelSuffixes` | src/data/TopSitesStore.cpp:147–148 (`"com.pa"` etc. listed twice) |

- **Proposed solution:** delete (or wire up `topSitesChanged` deliberately if live new-tab updates are wanted — that is a behavior change, keep out of scope under the freeze). **Benefit:** less code, no per-navigation dead timer. **Risk:** none. **Required tests:** full suite + smokes after removal. **UI-impact:** none (unless the intentionally-new wiring of `topSitesChanged` is chosen — then visible, and out of freeze scope).

### CODE-02 — LOW (P3): duplication clusters

1. **SettingsDialog host-list management ×7** (`addListUrl/removeListUrl`, `addAllowlistHost/…`, `addSbCustomHost/…`, `addSbWhitelistHost/…`, `addFpException/…`, `addDataSaverException/…`, `addPermissionOrigin` — SettingsDialog.cpp:2267–2764): ~180 lines of the same read→contains→append/remove→write→clear→re-add sequence; already drifting (some call `reload()`/`refreshPrivacyStats()`, others don't). Factor into one parameterized helper (list widget + getter/setter pair + optional post-hooks).
2. **`rgba()` CSS-token lambda duplicated verbatim** in NewTabSchemeHandler.cpp:604–611 and BlockedPageHandler.cpp:81–88; HTML escaping implemented twice (built-in `toHtmlEscaped()` vs a manual five-replace copy in BlockedPageHandler.cpp:24–33).
3. **Store boilerplate** (`exec()` helper + destructor close/remove pattern) duplicated between HistoryStore and BookmarkStore (HistoryStore.cpp:24–29/58–67 vs BookmarkStore.cpp:24–29/57–66).
- **Benefit:** maintainability; removes drift risk. **Risk:** low (pure refactor, tests cover the behaviors). **UI-impact:** none. **Required tests:** `tst_settings`, `tst_stores`, `tst_safebrowsing`, `--smoke-newtab`, `--smoke-safebrowsing`.

### CODE-03 — LOW (P3): `BrowserApplication.cpp` includes `<QTest>` (line 59) unconditionally, and the 3.6 kLOC smoke harness + `Qt6::Test` link into the release executable

- `src/app/CMakeLists.txt:9–20,38` — `BrowserApplicationSmoke.cpp` is compiled into the shipped target (guarded by CLI flags at runtime; the comment justifies `Qt6::Test` for `QTest::qWait`). The include in the *orchestrator* TU is likely leftover and can move to the smoke TU.
- **Proposed solution (optional):** `NOR_ENABLE_SMOKE` CMake option (default on for dev builds, off for release); at minimum move the `QTest` include into the smoke TU.
- **Benefit:** smaller release binary/faster orchestrator relink (~4.3 s today); zero runtime change.
- **Risk:** low — keep the option ON in the default developer configuration so all smoke CI keeps working.
- **Required tests:** build both configurations; `--smoke` suite passes with the option on; app boots with it off.
- **UI-impact:** none.

### CODE-04 — LOW (P3): `project(nor-browser VERSION 1.2.0)` vs docs/UI that call this v1.3

- `CMakeLists.txt:24` — the version string is baked into `NOR_VERSION` (About dialog, `--version`). Docs (docs/ARCHITECTURE.md:222 "v1.3 adds…", KNOWN_LIMITATIONS.md:129) and the Safe Browsing update UA ("NOR-Browser/1.3", DomainListManager.cpp:391) already say v1.3. **Solution:** bump to `1.3.0` when the phase starts. **UI-impact:** the About/version string changes (factually correct content — safe).

### CODE-05 — LOW (P3): inconsistent error handling in stores

- `HistoryStore::removeEntry` (:226–229) and `BookmarkStore::updateBookmark/removeBookmark` (:98–114) return false and set an *empty* `lastError()` when a query succeeded but matched no rows, while `removeByUrl`-style functions treat the same condition as success. Standardize (no-rows-affected = success for idempotent removals). **Risk:** none; **tests:** `tst_stores` extend. **UI-impact:** none.

### CODE-06 — LOW (P3): test-coverage gaps worth closing during the implementation phase

Verified coverage is strong overall (13 test targets totaling **244 test functions** — 12 build here plus `tst_rustengine` behind the Rust backend; stores/adblock/safebrowsing/topsites/translation/profile/language/autocomplete/fingerprint/chromiumflags/settings/filterlists + real-WebEngine tests in `tst_profile`; 24-mode smoke harness). Notable gaps:
- `SearchEngines` and `BackgroundStore` have **no unit tests at all**.
- `ChromiumFlags::applyEarlyPrivacyEnvironment` (the production path — see SEC-01) is never executed by tests (only `readPolicy`/merge logic is).
- No test asserts UA-CH realignment (`alignClientHintsToUserAgent`) end-to-end (statics are unit-testable per header).
- `tst_filterlists` timing assertion (`cacheMs <= parseMs`) is flake-prone on loaded machines.
- `$important`/`$collapse` "accepted no-op" claims (FILTER_RULES.md) have no tests.
**Required action:** add the missing tests as part of implementing SEC-01 and CPU-08 fixes. **UI-impact:** none.

---

## Section 5 — Qt WebEngine Findings

### WEB-01 — What is already right (verified; the optimization phase must not undo these)

1. **Profile discipline:** single owner (`ProfileManager`), created lazily, off-the-record profile reused across private windows and `deleteLater()`d after the last one; interceptors/scheme handlers are QObject children of the profile; cookie-filter policy snapshotted under a mutex because QSettings must not be read on the IO thread (`ProfileManager.cpp:26–29,137–156`). `applyWebAttributes()` mutates in place instead of recreating profiles.
2. **Script discipline:** fingerprint-shield script is site-independent (per-site keys derived at runtime) and idempotent, so re-registration is a cheap `find()`+compare no-op; cosmetic filters are CSS-only by policy; `DocumentCreation` injection at `MainWorld` for the shield vs `ApplicationWorld` for cosmetics — all deliberate and correct.
3. **Tab lifecycle:** closeTab removes tracking sets, `deleteLater`s close buttons (documented QTabBar gotcha), caps recently-closed at 10; `page->setBackgroundColor(Theme::webBackground())` per tab eliminates the dark-theme white flash without timers.
4. **No idle polling anywhere:** every QTimer in the UI layer is event-driven; the only repeating timers are the tab spinner (load-state bound, 90 ms — pre-render its 12 frames, LOW) and the 5 s SB stats flush (atomic deltas, cheap).
5. **Per-page script churn is bounded:** `applyCosmeticFilters`/`applyFingerprintShield` run 2–4 `scripts().find()` calls per navigation; each returns copies of script objects — µs-level, but if a future phase touches it, a per-page generation counter beats repeated `find()`.

### WEB-02 — MEDIUM (P2): opportunities with measured relevance

- **HTTP cache size is unbounded-by-app** (`ProfileManager.cpp:100–107` sets `DiskHttpCache` but never `setHttpCacheMaxDiskSize`): on the 8 GB / small-SSD target, Chromium's default disk cache (up to ~⅓ of disk in some setups) can surprise users. Propose an explicit cap (e.g. 256–512 MB, settings-exposed). **Risk:** disk-usage change only. **UI-impact:** none. **Tests:** `tst_profile` attribute assertions.
- **Engine-cache startup cost (Rust path only):** `loadEngineCacheIfValid` re-reads and SHA-256s **every** input list on the GUI thread each launch (measured 12.6–17 ms per 1.9 MB list on this machine; EasyList+EasyPrivacy+built-in+customs ⇒ ~25–40 ms plus file reads). Cheap fix: store (size, mtime) alongside the hash and skip hashing when both match. **Risk:** low (hash stays authoritative on mismatch). **Tests:** `tst_filterlists` cache-invalidation cases already cover the semantics.
- **`iconChanged` → favicon write** on the GUI thread: see RAM-02.
- **`javaScriptConsoleMessage` writes every page error/warning to stderr** (`WebPage.cpp:391–415`): deliberate QA contract (greppable `JSCONSOLE` prefix; documented in KNOWN_LIMITATIONS). On a chatty page this is repeated synchronous stderr I/O from the renderer host callback. Keep the contract, add an opt-in rate cap only if a measurable case appears — **do not remove silently**.

### WEB-03 — Facts to record (not defects)

- One shared `QWebEngineProfile` per mode (regular + one OTR) — correct; WebEngine spawns per-site renderer processes itself, so tab count does not multiply browser-process memory linearly.
- `QtWebEngineProcess` measured ~51–54 MB RSS per child under `--disable-gpu`; the 178 MB `libQt6WebEngineCore.so` is disk size, mostly shared/resident-partial at runtime.
- Chromium flags are applied via `QTWEBENGINE_CHROMIUM_FLAGS` merge (`ChromiumFlags::computeFlagsValue`) with per-switch-name preservation — well designed; its deployment bug is SEC-01, not the mechanism.

---

## Section 6 — Database Findings

### DB-01 — MEDIUM (P2): Safe Browsing `categories.db` primary key does not match the delete pattern

- **Affected file:** `src/safebrowsing/DomainListManager.cpp` (`openDatabase` :156–162, `commitCategorySource` :222–229)
- **Observed problem:** schema is `PRIMARY KEY (domain, category, source)`; the per-source replacement runs `DELETE FROM domains WHERE category = ? AND source = ?` — the leading PK column is `domain`, so the delete is a full-table scan every list update. At the real measured scale (127,321 rows / 34.9 MB DB) that is the most expensive statement of each update cycle (off-thread, but it also runs inside the same transaction as a 100k-row batch insert).
- **Proposed solution:** order the PK `(category, source, domain)` (the index then serves the delete prefix and dedup equally), or add `CREATE INDEX idx_domains_source ON domains(category, source)`. Either is a one-statement schema change; existing DBs keep working via `CREATE … IF NOT EXISTS` on the new index.
- **Expected benefit:** per-update delete cost drops from O(rows) scan to O(source rows) seek; measurable in `tst_safebrowsing` DB-lifecycle timing.
- **Risk of regression:** low; test the migration path (existing DB from an older schema).
- **Required tests:** `tst_safebrowsing` lifecycle vs local server (already exists — add an "update replaces only its own source's rows" assertion, which is present; add a timing budget).
- **UI-impact:** none.

### DB-02 — LOW (P3): History/bookmarks schema and pragma hygiene

1. `idx_history_url` (`HistoryStore.cpp:53–55`) duplicates the implicit UNIQUE index of `url TEXT NOT NULL UNIQUE` — every upsert maintains two identical indexes (write amplification). Drop the redundant one.
2. No `busy_timeout` and no `synchronous=NORMAL` anywhere (`rg` — zero hits): every connection is GUI-thread-only today so no busy contention exists, but two app instances on one profile would hard-fail on `SQLITE_BUSY`, and WAL + `synchronous=NORMAL` is the standard cheap win. One-time pragmas in each store's open path.
3. `addVisit`'s single-statement transaction ignores the commit result (`HistoryStore.cpp:107` bare `db.commit();`) — a failed commit still emits `historyChanged()` as success.
4. **No history retention policy** — rows grow forever; `allEntries(4000)` caps reads but `search()` scans all rows. Any cap changes behavior (old entries vanish) → decision for the product owner, not silently for the optimizer.
- **Required tests:** `tst_stores`; add a commit-failure injection test if feasible. **UI-impact:** none.

### DB-03 — Positives (verified; keep)

Persistent named connections (`nor_history`, `nor_bookmarks`, worker-scoped `safebrowsing-<tid>`) with correct close/remove in destructors — no connection-per-call churn, no cross-thread `QSqlDatabase` use; WAL both stores; prepared statements everywhere; LIKE input escaped; atomic `QSaveFile` state writes; history upsert with `url UNIQUE` is duplicate-proof by construction; per-source list commits batched via `execBatch` with reserved `QVariantList`s inside one transaction. SQLite use in this codebase is disciplined; the findings above are refinements, not rescues.

---

## Section 7 — Rust Backend Findings (adblock-sys; inspected, not built in this environment)

### FFI-01 — Verified-correct integration (do not touch)

- **Ownership:** every allocation crosses as an owned pointer with a matching free (`nor_adblock_filter_set_new/free`, engine `new` **consumes** the filter set, `serialize` buffer is engine-owned-until-next-call and the C++ side copies immediately — RustAdblockBackend.cpp:224–229). `matched_rule` JSON strings released via `nor_adblock_string_free`. `Box::into_raw`/`from_raw` pairs are exact.
- **Panic safety:** every entry point wraps in `catch_unwind(AssertUnwindSafe(…))` mapped to error codes; `[profile.release] opt-level = 3` with **no `panic = "abort"`** — so the guard actually works. Keep it that way (a future `panic="abort"` would silently void this).
- **Thread safety:** the engine is built `Send+Sync` (`default-features = false`, no `single-thread` feature; embedded PSL via `embedded-domain-resolver` for correct `co.uk`-style registrable domains; `full-regex-handling` for real regex filters) and the C++ side serializes with `QReadWriteLock`. Pinned `adblock =0.13.5` (Cargo.lock; deps: idna 1.1.0, psl 2.1.245, seahash 4.1.0), toolchain pinned 1.99.1 — reproducible.
- **Per-request FFI overhead (C++ side):** `decide()` does `toString().toUtf8()` (2 allocs) + `Request::new` inside the crate; the `matched_rule` JSON is only produced when rule-debug was enabled at build (small lists only — `DebugInfoRuleThreshold`), so large engines don't pay it. This boundary is already lean; the remaining cost lives inside adblock-rust where the project's own test asserts <200 µs/request with the full pair (tst_rustengine perf assertions; **quoted from the test suite, not measured in this audit**).

### FFI-02 — LOW (P3): cosmetic-resources and generic-hide FFI round-trips allocate per navigation

- `RustAdblockBackend::cosmeticResources` (:165–191) and `genericHideSelectors` (:193–217) build CSVs and parse JSON per call (once per navigation / once per loadFinished). Bounded and only with the Rust backend active. Leave unless a navigation-latency budget demands otherwise.
- **UI-impact:** none. **Tests:** existing `tst_rustengine` cosmetic cases.

### FFI-03 — Required follow-up for the implementation phase

Because this audit could not build the Rust backend here: (a) install the pinned toolchain on the build machine, build with `-DNOR_ADBLOCK_BACKEND=Rust`, run `tst_rustengine` (17 fns incl. perf + RSS assertions) and re-run §10's benchmarks with the Rust engine — that gives the Rust-vs-BuiltIn measured contrast on identical hardware; (b) verify the NAV-01 gate against the Rust path (gate must be keyed on `engineCacheSupported()`, so Rust builds keep auto-updates).

---

## Section 8 — Build Findings

### BUILD-01 — Facts (measured/verified)

- Release defaults: `-O3 -DNDEBUG` via CMake's Release flags; hardening **only on the shipped executable** (`-fstack-protector-strong -fPIE -Wformat -Wformat-security`, link `-pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack`, `_FORTIFY_SOURCE=2` in Release) — tests stay debuggable; deliberate and sensible (src/app/CMakeLists.txt:54–62). Windows: `.rc` + `WIN32_EXECUTABLE`.
- Modular static libraries: whole tree (engine + app + 12 test targets) builds clean in one pass on 2 cores — consistent with the project-recorded 2 m 54 s (v1.2 monolith: 7 m 55 s; the old scheme recompiled ~40 TUs into every test target).
- Binary: `nor-browser` 4,075,008 B (3.89 MiB) / 3,690,224 B stripped; 84 shared libs at runtime; the dominant on-disk dependency is `libQt6WebEngineCore.so.6` (178 MB, shared/partially-resident).
- Embedded resources (`resources.qrc` + `safebrowsing.qrc`): 76 files / 1.71 MB — largest: NotoSansArabic 234 KB, NotoNaskhArabic 174 KB, largest background JPEG 95 KB. Reasonable; no multi-MB images hidden in the binary.
- Translations: 3 `.ts` → `.qm` embedded under `/translations` via `qt_add_translations` (2 small translators at runtime).

### BUILD-02 — LOW (P3): optional binary/link optimizations (all need measurement before adoption)

1. **LTO:** no `INTERPROCEDURAL_OPTIMIZATION` anywhere. Release LTO (`-flto=auto`) typically buys a few % runtime and binary size on this profile (small TU count, hot paths in static libs — cross-module inlining of `decide()`/`evaluate()` plausibly helps the per-request path). **Measure with §10.5 before/after; risk: longer links, rare GCC LTO bugs; keep optional.**
2. **Smoke harness out of release builds** (see CODE-03).
3. **`-O2` vs `-O3` for the Qt-facing TUs:** GCC's `-O3` can hurt icache on hot paths; only relevant if §10.5 shows the interceptor path hot after CPU-08 — measure, don't assume.
4. CMake minimum is 3.21 while the container uses 4.5.1 — fine; no stale policies found. `AUTOMOC/AUTORCC` correctly scoped per target.

- **Required tests for any BUILD-02 change:** full build + 12/12 unit tests + all smoke modes + re-run §10 (startup, decide(), binary size) before/after. **UI-impact:** none.

---

## Section 9 — Security & Stability Findings

These are the invariants the optimization phase must NOT weaken, plus two security-relevant defects (one already counted as SEC-01) and hardening notes.

### SEC-01 — HIGH (P1, functional/security): early Chromium privacy flags are read from a phantom settings file — all five "restart required" toggles are dead

- **Affected files:** `src/app/main.cpp` (:36 calls before :39–40 set org/app names), `src/core/ChromiumFlags.cpp` (`applyEarlyPrivacyEnvironment` :152–179 constructs default `QSettings settings;`)
- **Observed problem (verified in source):** `QSettings` with empty organization/application names resolves to a different, effectively empty file — not the `NOR/nor-browser.conf` the user's settings live in. Result: `privacy/webrtcPublicIpOnly`, `privacy/disableWebgl2`, `experimental/softwareRendering`, `experimental/utcTimezone`, `privacy/fontWhitelistEnabled` are read from a file that never contains them ⇒ every launch applies the built-in fallbacks; the user's restart-required privacy choices **silently never take effect**, and `appliedPolicy()` disagrees with what the Settings dialog claims needs a restart. (The intended default, `webrtcPublicIpOnly=true`, does apply — the *user's changes* never do.)
- **Proposed solution:** set `QCoreApplication::setOrganizationName/ApplicationName` (static, legal before QApplication) **before** line 36 — a two-line reorder; alternatively construct `QSettings(Paths::configPath())` explicitly to be immune to future ordering changes.
- **Expected benefit:** five documented privacy features start honoring user configuration; also relevant to performance work since `disableWebgl2`/`softwareRendering` are user-facing performance levers on old GPUs.
- **Risk of regression:** behavior change by design (previously-dead settings become live) — flag it in the release notes; defaults unchanged.
- **Required tests:** new test executing `applyEarlyPrivacyEnvironment` against a seeded settings file (the exact gap CODE-06 notes); `--smoke-webgl2` and `tst_chromiumflags` must pass; verify `appliedPolicy()` matches.
- **UI-impact:** none visually (Settings UI already presents these toggles).

### SEC-02 — LOW (P2): translation response cap is post-hoc, not preventive

- `TranslationService.cpp:281–286` checks `reply->size() > kMaxResponseBytes` **after** the body is fully buffered; only the 30 s transfer timeout bounds a misbehaving endpoint's memory growth. Fix: `reply->setReadBufferSize(kMaxResponseBytes + slack)` + abort-on-exceed (Qt supports it). Endpoint is user-configured; low severity. **UI-impact: none. Tests:** `tst_translation` oversized-response case.

### SEC-03 — Verified security posture to preserve (partial list; each verified in source this audit)

Certificate errors never auto-accepted (user dialog; smoke mode only auto-*rejects*, WebPage.cpp:188–226); file:// main-frame navigations from web content blocked (RequestInterceptor.cpp:215–225); `nor://` action commands gated to their own pages (`acceptNavigationRequest` :417–455; newtab commands require a newtab origin, blocked-page commands require the blocked page); cosmetic selectors sanitized against CSS break-out (`isValidHideSelector` :75–85); fingerprint shield masks rather than fakes, keeps SecurityError/TypeError semantics, never breaks pages; list downloads HTTPS-only (loopback for tests), `NoLessSafeRedirectPolicy`, 64 MB size caps, plausibility validation, atomic writes that refuse symlink targets; download filenames path-stripped and never silently overwritten; private-mode isolation enforced at every store (history, favicons, top-site mutations, translation history — all verified); Safe Browsing blocked-page URL carries host+category only, never path/query; the updater never uploads anything (privacy contract). **None of these may be traded away for speed.**

---

## Section 10 — Benchmark Baseline (measured on this environment; commands reproduced below)

### 10.1 Conditions

Single 2-core virtualized container, 4,159 MB RAM, Debian 13, GCC 14.2.0, Qt 6.8.2 bundled, Ninja, Release (`-O3`), **BuiltIn ad-block backend**, Xvfb software rendering, WebEngine sandbox disabled, fresh `XDG_*` sandboxes per scenario, live internet for the auto-update scenarios (documented), local python test server for page loads. Browser memory = the `nor-browser` process; child memory = its `QtWebEngineProcess` children; "tree" = sum. Sampling via `/proc/*/status` (RSS) and `/proc/*/stat` (CPU, 10 ms ticks). CPU % figures are normalized to 2 cores = 100 % except where marked "of one core".

### 10.2 Startup (to first page load complete, via the project's `--smoke-https https://example.com`)

| Scenario | Measured |
|---|---|
| Cold profile, no lists (downloads land only after the smoke exits) | **739 ms** |
| Warm cache, no lists | **379 ms** |
| With downloaded easylist+easyprivacy, BuiltIn backend (every launch re-parses — see NAV-01) | **12,504 ms / 14,134 ms** |

### 10.3 Memory (steady state, settled)

| Scenario | browser RSS | tree RSS |
|---|---|---|
| Clean baseline, 1 window/1 tab, updates blocked (no lists anywhere) | **233.7 MB** | **330 MB** |
| Default config after lists land (adblock pair parsed + SB 127k index), 1 tab | **1,162–1,172 MB** | **1,238–1,272 MB** |
| 5 windows / 6 local pages (project script's own approximation; measured while the first-run update storm was mid-flight on the then-fresh profile — **treat as a lower bound of the with-lists steady state**, and note 5 such processes on this 4 GB box cannot sustain the with-lists state) | — | **3,238 MB** |

Breakdown of the with-lists state (all measured): +834,348 kB (815 MiB) = BuiltIn adblock engine (103,622 rules × ~8.05 kB/rule — micro-benchmark RSS delta); ~3.63 MB = Safe Browsing index at 127k entries (28.6 B/entry, arena design — measured on synthetic 127k set); categories.db file 34.9 MB on disk; Chromium children ~106 MB (2 processes, `--disable-gpu`).

### 10.4 CPU

**Note on coverage:** per-navigation *page-load completion* latency was not separately instrumented (the smoke harness reports whole-run wall time); the interceptor-side components of navigation latency are micro-measured in §10.5 instead. Chromium disk/HTTP caches were cold in every scenario (fresh `XDG_*` sandbox per run), so cache-warm behavior is not covered by these numbers.

| Scenario | Measured |
|---|---|
| Idle, steady state (both list states; two independent 10 s whole-tree samples) | **0.00 cores** (0 ticks) |
| First-run update storm (default config, live network): adblock download+parse + SB download+GUI-parse+worker-commit+index | **~100 % of one core sustained ~14 s** (t=2 s→16 s); RSS 333→1,272 MB over the same window |
| Navigation smoke (`--smoke`, local server, 4 checks pass) | 13,232 ms wall; ~1.02 cores average **with the storm overlapping — not a clean browsing figure**; steady-state idle is 0 |
| "Idle 30 s" observation during one earlier run | 30.2 s CPU over 30 s — later identified as the first-run SB list parse/commit window (lists landed in the profile during exactly that run), **not** steady-state idle |

### 10.5 Per-request pipeline costs (micro-benchmarks, single thread, -O3 libs)

| Operation | mean | p50 | p95 | p99 | max |
|---|---|---|---|---|---|
| `AdBlockClient`-path `BuiltInAdblockBackend::decide()` — starter list (94 rules), 3,000 mixed URLs | **68.2 µs** | 67.4 µs | 85.2 µs | 241.8 µs | 889 µs |
| same, FULL downloaded pair (103,622 rules), 25 requests | **127,425 µs** | 143,307 µs | 146,791 µs | 147,201 µs | 150,773 µs |
| `FilterRule::matches()` isolated (1 rule) | 0.68 µs | — | — | — | — |
| Safe Browsing evaluate-path (normalize + whitelist walk + merged walk), seed set (234) | **0.54 µs** | 0.47 µs | 0.96 µs | 1.04 µs | 6.7 µs |
| same, 127k-entry set (real post-update scale) | **0.54 µs** | 0.43 µs | 1.11 µs | 1.43 µs | 6.4 µs |
| `normalizeHost()` | 0.28 µs | 0.27 µs | 0.36 µs | 0.38 µs | 5.7 µs |
| SB merged-set rebuild (settings-change path) @127k | **56–60 ms per rebuild** | | | | |
| `QUrl::toString(FullyEncoded).toLower()` (per-rule cost in BuiltIn matches) | 0.39 µs | | | | |
| `QUrl::host().toLower()` | 0.031 µs | | | | |
| `QUrl::toAce()` | 0.21 µs | | | | |
| `QUrl::fromUserInput()` | 1.02 µs | | | | |
| SHA-256 of a 1.9 MB list (Rust-path startup cache check, per list) | 12.6–17.0 ms | | | | |
| BuiltIn engine parse: starter list | 4–6 ms | | | | |
| BuiltIn engine parse: full easylist+easyprivacy pair | **9,779 ms** | | | | |
| Safe Browsing committed rows (default sources, real) | 127,321 domains (76,838 adult + 47,561 gambling + 2,690 betting + 232 seeds), DB 34.9 MB | | | | |

**Verdict against the project's own performance contracts:** Safe Browsing meets its published budgets with large margin (matching < 1 ms: met at ~0.5 µs, 2,000× headroom; ≤ 20 MB additional RAM: met at ~3.6 MB for 127k domains, 5.5× headroom; async updates: worker-thread commits and index builds confirmed off the GUI thread — with the CPU-01 exception of the GUI-thread validation parse). The ad-block BuiltIn fallback does not meet any sane budget once the default auto-update feeds it the full EasyList pair — that is finding NAV-01.

### 10.6 Build/test/binary facts

- Clean configure+build (156 Ninja targets, app + 12 test binaries): completed in one pass on 2 cores, consistent with the project-recorded ≈2 m 54 s tree build (v1.2 monolith ≈7 m 55 s).
- `ctest`: **12/12 passed, 6.01 s** (`tst_rustengine` correctly excluded — Rust backend not built here).
- `nor-browser`: 4,075,008 B (stripped 3,690,224 B); 84 dynamic libs; dominant dependency `libQt6WebEngineCore.so.6` (178 MB on disk).

### 10.7 Reproduction commands (all re-runnable on the same environment)

```bash
# 0) environment (container): source /home/z/my-project/toolchain/env.sh
# 1) configure + build (Release, BuiltIn)
cmake -S work/N-R-Browser-main -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DNOR_ADBLOCK_BACKEND=BuiltIn
cmake --build build -j2 && (cd build && ctest --output-on-failure)
# 2) the project's own benchmark (startup + 1-tab RSS + 5-window RSS)
NOR_TOOLCHAIN=/home/z/my-project/toolchain bash work/N-R-Browser-main/scripts/measure_perf.sh build
# 3) audit micro-benchmarks (outside the project tree; link the built static libs)
g++ -O2 -std=c++17 -fPIC -pthread -Iwork/N-R-Browser-main/src \
    -I$QTDIR/include -I$QTDIR/include/QtCore scripts/bench_micro.cpp \
    build/src/adblock/libnor-adblock.a build/src/safebrowsing/libnor-safebrowsing.a \
    $QTDIR/lib/libQt6Core.so -Wl,-rpath,$QTDIR/lib -o bench_micro && ./bench_micro
# 4) SB merged-rebuild cost
g++ -O2 -std=c++17 -fPIC -pthread -Iwork/N-R-Browser-main/src \
    -I$QTDIR/include -I$QTDIR/include/QtCore scripts/bench_sb_rebuild.cpp \
    build/src/safebrowsing/libnor-safebrowsing.a $QTDIR/lib/libQt6Core.so \
    -Wl,-rpath,$QTDIR/lib -o bench_sb_rebuild && ./bench_sb_rebuild
# 5) startup/RSS/CPU runtime + first-run storm + idle CPU  (audit scripts, outside the tree)
bash scripts/bench_runtime.sh        # startup w/ lists, per-process RSS, idle CPU
bash scripts/bench_first_run_storm.sh # first-run update-storm CPU/RSS timeline
bash scripts/diag_cpu_spin.sh         # clean-baseline vs with-lists idle CPU
```

All benchmark scripts/programs used by this audit live under `/home/z/my-project/scripts/` (outside the project; nothing in `work/N-R-Browser-main` was added except this file).

---

## Section 11 — Optimization Roadmap (prioritized by measured benefit)

### P0 — Critical (do first; measurable, dramatic wins)

| ID | Fix | Measured stakes | Effort | Status |
|---|---|---|---|---|
| NAV-01 | Gate filter-list downloads (or cap rules) when the active backend is the BuiltIn engine | 127 ms/request → 68 µs; 12.5 s startup → 0.4 s; −815 MB/process | ~10 lines + tests | **FIXED 2026-12-12** — capability gate (`engineCacheSupported()`) on downloads + cached-list feed; measured after (same env): startup 462/396 ms, decide() 57.9 µs, RSS +0, first-run storm gone; Rust path pending (no toolchain in container). See P0_FIX_REPORT.md |
| MEM-01 | PageTranslator callback lifetime (context object / QPointer) | removes a crash class (translate + close tab) | small | **FIXED 2026-12-12** — QPointer guards on all three network paths (batch / per-segment fallback / title); 4 new regression tests vs a real headless WebEngine page; ASan+UBSan clean; tests proven to abort on the pre-fix code with the exact audited UAF. See P0_FIX_REPORT.md |
| SEC-01 | Set org/app names before `applyEarlyChromiumPrivacyFlags` (or explicit settings path) | five privacy settings start working; perf levers (`disableWebgl2`, software rendering) become usable | 2 lines + test | **FIXED 2026-12-12** — org/app names set before the early flags; new test executes the real production path against a seeded canonical file (14/14); `--disable-webgl2` verified reaching the real QtWebEngineProcess environment and `--smoke-webgl2` passes 2/2. See P0_FIX_REPORT.md |

### P1 — High (major CPU/RAM and UX wins)

| ID | Fix | Measured stakes | Status |
|---|---|---|---|
| CPU-01 | Move SB list validation off the GUI thread (worker already re-parses) | removes the multi-second GUI jank category from every SB update | **FIXED 2026-12-12** — isPlausibleCategoryList rewritten as a bounded allocation-free byte scan (strict-UTF8 state machine + memchr-prefiltered tag search + indexOf('\n') walk); new countCandidateLines cheap gate; the worker keeps the authoritative parse. Measured: 10 MB/365k-line list 222 ms → 9 ms of GUI-thread work, and the full parse moved off the GUI thread (one parse per download, not two). 3 new tests + existing semantics/e2e tests unchanged. See P1_IMPLEMENTATION_REPORT.md |
| CPU-02 | Memoize the SB merged-set rebuild | −60 ms per unrelated settings toggle / window close @127k | **FIXED 2026-12-12** — merged set memoized on (index instance, custom rules); whitelist deliberately always rebuilt; mergedRebuildCount() test hook. Measured in-test: one 127k rebuild 80 ms; 20 unrelated toggles 0 ms (pre-fix ≈ 20 × 80 ms). Rebuild cost itself unchanged (52–64 ms, the audit's own bench_sb_rebuild) — the memo skips it, CPU-01 evidence unchanged. See P1_IMPLEMENTATION_REPORT.md |
| RAM-01 | Coalesce blocked-count signals (250 ms window) | removes O(blocks × windows) queued GUI events on tracker pages | **FIXED 2026-12-12** — AdBlockClient posts one queued timer-start per 250 ms window (atomic 0→1 transition) instead of one queued emission per block; SafeBrowsingEngine's emission moved to the 5 s stats flush; reset paths keep immediate emission. New tests: 550 blocks from a non-GUI thread → ≤2 emissions carrying the final total; SB per-request emission gone. `--smoke-blocking` 15/15 with correct totals. See P1_IMPLEMENTATION_REPORT.md |
| MEM-02 | Bounds-check `DomainSet::lookup` probe reads | closes a bounded heap over-read | **FIXED 2026-12-12** — quint16 length table parallel to the slots; lookup compares stored length BEFORE touching any arena byte; over-limit needles refused; Builder drops >64 KB domains. New regression test proven to abort pre-fix under ASan at the exact DomainSet.cpp:132 signature; full ASan+UBSan suite now 12/12 (was 11/12 with the known tst_safebrowsing failure). See P1_IMPLEMENTATION_REPORT.md |
| CPU-08 | Interceptor micro-bundle (snapshot pointers, enabled-check ordering, allocation-free label walk, single URL serialization) | ~70 µs → ~30 µs per request (pre-download state) and leaner still with the Rust engine | **COMPLETED 2026-12-12 (evidence-driven)** — 4 sub-items implemented: allocation-free label walk, snapshot-first SB evaluate, single per-decision URL serialization, and (Part 2, measured) the allowlist QSet label walk (sub-item (c)'s scan: 65 µs @1000 entries → 0.55 µs flat; the mutex fold itself measured at ~20 ns and deferred with numbers). Deferred WITH MEASUREMENTS: policy snapshot refactoring (22 ns current vs 16 ns shared_ptr — no measurable win; contended 533 ns) and httpHeaders gating (26–69 ns per https request — no measurable win). The missing stress harness now exists (tst_concurrency: decide() hammered during allowlist churn, reloads and enable toggles). See P1_IMPLEMENTATION_REPORT.md §7 and §12 |

Also fixed this phase (independent finding recorded in P0_FIX_REPORT.md §7.5, same class as MEM-01): **SelectionTranslationPopup** — QPointer guard on the selection-translation network callback (popup dies with its WA_DeleteOnClose window while the reply is in flight); regression test proven to abort pre-fix under ASan at the exact audited line; `--smoke-translation` 10/10. See P1_IMPLEMENTATION_REPORT.md

### P2 — Medium (polish; do after P0/P1, each with a before/after measurement)

CPU-03 (newtab double-fetch + QSet removal lists + background bytes cache) · CPU-04 (no-op guards on all setters + compressed `changed()` fan-out) · CPU-05 (History dialog debounce) · CPU-06 (single app-level re-style slot; drop the double QSettings write) · CPU-07 (bookmark count + XCB atom cache + favicon QPixmapCache) · RAM-02 (favicon write short-circuit) · RAM-03 (downloads dialog in-place updates) · DB-01 (categories.db PK order/index) · WEB-02 (HTTP cache cap; mtime+size engine-cache check). **FIXED 2026-12-12 (Part 2):** SEC-02 (preventive response cap, both translation endpoints; server-side mid-transfer abort proven by regression tests) and MEM-03 (DomainListManager deterministic shutdown via buildIndex cancellation; DownloadItem handle QPointer hygiene — the third item, the verified-correct positives list, is untouched by design). See P1_IMPLEMENTATION_REPORT.md §12.

### P3 — Low (cleanup; batch into a tidy-up phase)

CODE-01 (dead code incl. the `topSitesChanged` machinery) · CODE-02 (dedup SettingsDialog host-list blocks, `rgba()`/escape helpers, store boilerplate) · CODE-03 (`<QTest>` include; optional smoke-out-of-release) · CODE-04 (version bump to 1.3.0) · CODE-05 (store error handling consistency) · CODE-06 (missing tests: SearchEngines, BackgroundStore, early-flags path, UA-CH) · DB-02 (redundant index, pragmas, commit check, retention decision for product owner) · FFI-02 · BUILD-02 (measure LTO first) · F16-class spinner pre-render · F14 event-filter hygiene · CODE-07 (IconProvider cache key ignores the effective scheme → stale icon tint after a desktop scheme flip; a fix **intentionally changes currently-stale pixels**, so it needs explicit user sign-off under the UI freeze).

### What must NOT be done (protected invariants)

No security check may be removed or weakened for speed (SEC-03 list: certificate handling, nor:// gating, selector sanitization, HTTPS-only updates, private-mode isolation, blocked-page privacy contract). No UI element, spacing, font, icon, color, animation, dialog layout or navigation behavior may change (every fix above is UI-neutral; the two intentionally-visible items — CODE-04 version string and CODE-07 icon tint — are flagged for separate approval). The Rust engine is not to be replaced on speculation — its integration is correct and its advantages are exactly what NAV-01's gate will expose; re-measure on target hardware first.

### Definition of done for the implementation phase

1. Implement P0 → re-run §10 (startup, decide(), storm, RSS) — publish before/after in the same table format.
2. Build with the Rust backend on the target machine; run `tst_rustengine` perf/RSS assertions + §10 again (Rust column).
3. Full `ctest` (12/13 targets incl. Rust) + all 24 smoke modes green; no existing test deleted or weakened.
4. Any finding that cannot be delivered this phase stays in this document with its status updated — nothing silently dropped.
