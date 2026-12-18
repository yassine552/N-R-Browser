# NØR Browser v1.3 — P0 Critical Fixes Implementation Report

- **Date:** 2026-12-12
- **Task:** implement the three P0 findings from `docs/PERFORMANCE_AUDIT.md` (NAV-01, MEM-01, SEC-01) and nothing else
- **Original branch:** `main`
- **Original HEAD:** `6dbdd14` (child of the audit baseline `4852c49`; the single commit on top of the baseline adds build artifacts and the audit document itself — **no source difference** from the audited tree; verified by `git diff --stat 4852c49..6dbdd14` before any editing)
- **Recoverable checkpoint (created before implementation):** tag `pre-p0-fixes` + branch `checkpoint/pre-p0-fixes`, both at `6dbdd14`. No history was rewritten; no unrelated branch was touched; nothing was stashed, reset or discarded.
- **Working tree at start:** clean (`git status --short` = 0 entries; verified first).
- **Measurement environment (identical to the audit's, used for every before/after number below):** 2-core virtualized container (Intel Xeon), 4,159 MB RAM limit, Debian 13, GCC 14.2.0, CMake 4.5.1 + Ninja, bundled Qt 6.8.2 (gcc_64), Xvfb 1366x768 software rendering, `QTWEBENGINE_DISABLE_SANDBOX=1`, `NOR_ADBLOCK_BACKEND=BuiltIn`, live network for the update-storm scenario, fresh `XDG_*` sandboxes per scenario. Numbers are *before/after on this same machine*, not absolute predictions for the i7-6500U target.

---

## 1. NAV-01 — BuiltIn ad-block backend was fed enormous downloaded filter lists

### 1.1 Confirmed root cause

Two code paths fed remote EasyList/EasyPrivacy-scale data into the BuiltIn linear-scan engine, with no backend-capability check anywhere between "URL configured" and "rules parsed":

1. `FilterListManager::updateNow()` (`src/adblock/FilterListManager.cpp:249`) downloaded every configured HTTPS list unconditionally; the shipped default config is `easylist.to` + `easyprivacy` with auto-update on.
2. `AdBlockClient::reload()` (`src/adblock/AdBlockClient.cpp:84–91`) additionally read **every** cached `*.txt` download from `Paths::filterListsDir()` into whatever backend was active — so even without a download, previously downloaded lists were re-parsed into the engine at every startup.

With the BuiltIn backend (`BuiltInAdblockBackend::supportsEngineCache() == false`) and no engine cache, the pair parsed into 103,622 retained `QRegularExpression` rules and was re-scanned linearly per request — the audit's measured 127 ms/request, ~815 MiB, ~10 s GUI-thread parse, 12.5 s startup.

### 1.2 Implementation (capability gate, exactly the audit's option 1)

| File | Change |
|---|---|
| `src/adblock/FilterListManager.cpp` | `updateNow()`: when `!m_client.engineCacheSupported()`, record a truthful warning in the manager's existing `warnings()` list and settle synchronously with `updateFinished(0, 0)` — no remote fetch, no stale-cache cleanup (downloaded data and user configuration are left untouched) |
| `src/adblock/AdBlockClient.cpp` | `reload()`: the cached-download feed is now gated on `backend->supportsEngineCache()` — asked of the *new* backend being built (not yet published, so no lock needed), the same capability contract `updateNow()` uses |
| `src/ui/SettingsDialog.cpp` | ctor: a `FilterListManager::updateFinished` hookup mirroring the existing Safe Browsing pattern (lines 115–127): when the active engine cannot ingest remote lists, one `QMessageBox::warning` per dialog session states that remote lists are inactive and why |
| `src/ui/SettingsDialog.h` | one private `bool m_remoteListsNoticeShown` member for the once-per-session notice |

- The gate uses the **actual capability contract** (`AdblockBackend::supportsEngineCache()` via `AdBlockClient::engineCacheSupported()`), not build names or `#ifdef` checks — any future cache-capable backend automatically re-enables remote lists.
- The embedded starter list and user custom lists are **ungated** (verified by test): ad blocking itself stays active.
- No hidden rule limit was needed (the capability gate proved sufficient; the audit's option 2 was not used).
- Rust backend path: completely untouched (`RustAdblockBackend::supportsEngineCache() == true` ⇒ downloads, parsing, engine cache, updates all keep working); **not executable in this container** (see §5).

### 1.3 Tests added / adapted (`tests/tst_filterlists.cpp`)

New regression tests:
1. `builtInUpdateNowDoesNotFetch()` — a counting loopback `QTcpServer` proves **zero connections** from `updateNow()`/`updateAll()` on a BuiltIn build, (0,0) result, warning recorded, no cache file written.
2. `starterListStillBlocks()` — with no lists configured, the embedded starter list loads (94 rules; `tests/CMakeLists.txt` now compiles the app `resources.qrc` into the test target, the established `tst_safebrowsing` pattern) and blocks `securepubads.g.doubleclick.net` while benign content passes.
3. `cachedDownloadsRespectBackendCapability()` — a leftover "downloaded" EasyList file on disk is **not** ingested by the BuiltIn engine, is **not deleted**, custom lists still block; a cache-capable backend still ingests the same file (asserts both contracts).

Adapted (not weakened — the full download assertions still run on Rust-capable builds; on BuiltIn builds the behavior they assert no longer exists *by design*): the six download tests (`downloadGoodList`, `conditionalRequestReturns304`, `corruptDownloadRejected`, `htmlErrorPageRejected`, `offlineFailureKeepsCache`, `staleUrlCacheRemoved`) now begin with the file's own established capability-probe pattern (`if (!remoteDownloadsSupported()) QSKIP(...)` — the identical mechanism `engineCacheSpeedsUpStartup`/`corruptEngineCacheFallsBack` already used). No existing test was deleted; no assertion was removed.

### 1.4 NAV-01 measured results (same environment, same scripts/method as the audit)

| Metric | Audit baseline | After fixes | Method |
|---|---|---|---|
| BuiltIn `decide()` latency, full-lists state | **mean 127,425 µs** | **mean 57.9 µs** (p50 62.3, p95 72.6, p99 78.2) through `AdBlockClient` with both downloaded lists still on disk | `scripts/bench_nav01_app` (app-level, the exact production path) |
| Raw engine at 103,622 rules (state is now unreachable via the app) | mean 127,425 µs | mean 119,549 µs — **engine itself unchanged** (pure re-measurement, proves the fix is the gate, not an engine rewrite) | `scripts/bench_micro` |
| Starter-list raw `decide()` | mean 68.2 µs | mean 69.5 µs (within noise) | `scripts/bench_micro` |
| Startup with downloaded lists, BuiltIn (default-config profile) | **12,504 ms / 14,134 ms** | **462 ms / 396 ms** | `scripts/bench_runtime.sh` A (audit's own script, same profile) |
| BuiltIn additional RSS (engine) | **+834,348 kB (815 MiB)** | **+0** (browser RSS 238,120 kB; tree 336 MB — matches the audit's *clean* baseline 233.7 MB / 330 MB) | `scripts/bench_runtime.sh` B |
| `AdBlockClient::reload()` with lists on disk | ~9,779 ms parse, 103,622 rules | **3 ms, 94 rules** (83 block + 11 exception) | `scripts/bench_nav01_app` |
| First-run update CPU/RSS storm | ~100 % of one core sustained ~14 s; RSS 333 → 1,272 MB | **no ad-block download at all** (0 filter-list files created); brief Safe-Browsing-only blip (t=6–8 s, ~40 % of 2 cores — the unchanged SB update path, audit P1 CPU-01 territory); RSS settles **372 MB**; idle 0.00 % after settle | `scripts/bench_first_run_storm.sh` (audit's own script) |
| Binary size | 4,075,008 B | 4,075,360 B (+352 B) | `ls` on clean Release build |

Downloaded files and user configuration are preserved by the gate: the benchmark profile still contains both downloaded lists (3.53 MB) untouched.

---

## 2. MEM-01 — PageTranslator network callbacks could outlive the PageTranslator

### 2.1 Confirmed root cause

`PageTranslator` is a QObject child of the `WebPage` and dies when the tab closes. `TranslationService::translate()` connects the `QNetworkReply::finished` to the **app-lifetime service** (so the delivery survives the caller) and stores the caller's callback by value. All three PageTranslator call sites captured raw `this`:

- batch translation (`translateNextBatch()` :246–305),
- the per-segment size-mismatch fallback (up to `kBatchItems` = 40 in flight at once),
- title translation (`translateTitle()` :332–344).

A late reply then executed `if (m_state != State::Translating)` — a read of freed memory. The `runJavaScript` callbacks in the same class are safe (they are cancelled with the page — audit §3, verified) and were deliberately **not** touched.

### 2.2 Implementation

| File | Change |
|---|---|
| `src/engine/PageTranslator.cpp` | All three network callbacks now capture `QPointer<PageTranslator> guard` instead of `this`, check `guard.data()` first, and operate through the validated pointer. The page-scoped `runJavaScript` advance callback captures the already-validated `self` (cancelled by page destruction, unchanged semantics). |
| `src/engine/PageTranslator.h` | Constructor/`m_page` widened from `WebPage*` to `QWebEnginePage*` |

The constructor widening is the minimal testability enabler: the translator only ever used the `QWebEnginePage` interface (`runJavaScript` / `url` / `profile` — verified; `WebPage` overrides none of them), but `WebPage` is compiled only into the executable, so no test target could ever instantiate a translator. `WebPage.cpp`'s `new PageTranslator(this, …)` compiles unchanged (implicit upcast); production wiring is untouched.

Design notes (why QPointer and not a reply-context connection): the reply's `deleteLater` cleanup lives inside the service-side lambda; a context-scoped disconnect would skip it and leak the reply, so a guard-based no-op is the smallest change that is correct on every path. Delivery is single-threaded (GUI), so the guard check-then-use is race-free; the reply is owned and deleted by the service either way; late delivery is a harmless no-op (requests are bounded by the existing 30 s transfer timeout). In-flight requests are deliberately *not* aborted — cancelling them would require a per-caller reply registry, which is out of a P0 fix's blast radius; no user-visible behavior depends on it.

### 2.3 Tests added (`tests/tst_translation.cpp`)

The test's LibreTranslate mock gained three modes (held replies, single-blob responses to force the fallback, request counting); existing tests use the unchanged default mode. Four new tests drive a **real headless WebEngine page** (the `tst_profile` pattern):

1. `translatorDestroyedDuringBatch()` — batch reply held, translator deleted, reply completed afterwards.
2. `translatorDestroyedDuringFallback()` — blob answer forces 3 concurrent single-segment requests + the title request; translator deleted with all 4 outstanding.
3. `translatorDestroyedDuringTitle()` — title reply held, then the **page destroyed** (full production teardown: the translator dies as its QObject child).
4. `normalTranslationStillWorks()` — full aligned run: body node and `<title>` verified in the live DOM (`Alpha segment.-T`, `Original Title-T`), state `Translated`, detection `en`, exactly 2 requests, metadata-only history recorded for a regular profile.

### 2.4 Verification results

- `tst_translation`: **22/22 passed** (Release) and **22/22 under ASan+UBSan** (separate `build-asan` Debug build), including the new tests.
- `--smoke-translation`: **10/10 PASS** on the fixed binary.
- **Sensitivity proof (test really catches the defect):** a worktree of `checkpoint/pre-p0-fixes` with only the constructor widened (no guards) + the new tests → `tst_translation` under ASan aborts with:

  ```
  ERROR: AddressSanitizer: heap-use-after-free  READ of size 8
      #0 PageTranslator.cpp:250   ← the old unguarded `if (m_state != State::Translating)`
      #3 TestTranslation::translatorDestroyedDuringBatch()
  ```

  — exactly the audited defect line. The same tests pass clean against the fixed code.

---

## 3. SEC-01 — Early Chromium privacy flags read the wrong QSettings file

### 3.1 Confirmed root cause

`main.cpp` called `applyEarlyChromiumPrivacyFlags()` (line 36) *before* `QApplication::setApplicationName("nor-browser")` / `setOrganizationName("NOR")` (lines 39–40). `ChromiumFlags::applyEarlyPrivacyEnvironment()` default-constructs `QSettings` and resolves `QStandardPaths::AppConfigLocation` — both pick their location from those names. With them unset the five restart-required toggles (`privacy/webrtcPublicIpOnly`, `privacy/disableWebgl2`, `experimental/softwareRendering`, `experimental/utcTimezone`, `privacy/fontWhitelistEnabled`) were read from a phantom, effectively empty file, so user changes silently never took effect; the fontconfig profile also went to the wrong directory.

### 3.2 Implementation (the audit's two-line reorder)

| File | Change |
|---|---|
| `src/app/main.cpp` | `QCoreApplication::setOrganizationName("NOR")` + `setApplicationName("nor-browser")` moved **before** `applyEarlyChromiumPrivacyFlags()`. Both setters are static and explicitly legal before `QApplication` exists. Display name and version setters stay after `QApplication` (they don't affect settings resolution). Nothing else moved; scheme registration order unchanged; no defaults changed; no settings-UI change. |

`ChromiumFlags` itself needed no change — the mechanism was correct; only the resolution input (org/app names) was missing.

### 3.3 Test added (`tests/tst_chromiumflags.cpp`)

`earlyPrivacyUsesCanonicalSettingsFile()` — executes the **real production path** (`ChromiumFlags::applyEarlyPrivacyEnvironment()`, the exact function `main()` calls) with an `EnvGuard` saving/restoring every environment variable it touches:

- Phase A: sets the same org/app names the fixed `main()` sets, seeds all five keys with non-default values through a **default-constructed QSettings** (asserting its path is `<config>/NOR/nor-browser.conf` — the canonical file), runs the production call, then verifies via `appliedPolicy()` that every value is honored, that `--disable-webgl2` and `--disable-gpu` reached `QTWEBENGINE_CHROMIUM_FLAGS`, that the Webrtc flag is absent when turned off, `TZ=UTC`, and that the fontconfig profile lands in the **same canonical config location**.
- Phase B: an absent file keeps the shipped defaults byte-for-byte (`webrtcPublicIpOnly=true`, everything else false; flags value exactly `--webrtc-ip-handling-policy=default_public_interface_only`).

This closes the audit's CODE-06 gap ("`applyEarlyPrivacyEnvironment` is never executed by tests").

### 3.4 Verification results

- `tst_chromiumflags`: **14/14 passed**.
- **End-to-end on the real binary:** with `privacy/disableWebgl2=true` seeded into the canonical file, the spawned `QtWebEngineProcess` inherits:

  ```
  QTWEBENGINE_CHROMIUM_FLAGS=--disable-dev-shm-usage --webrtc-ip-handling-policy=default_public_interface_only --disable-webgl2
  ```

  — the seeded setting now reaches Chromium. Pre-fix, the phantom-file read provably produced defaults only (the switch could never appear).
- `--smoke-webgl2` (webgl2-reduction): **2/2 PASS** — WebGL 1 stays enabled (`WebGL 1.0 (OpenGL ES 2.0 Chromium)`) while WebGL 2 is gone, with the runner seeding `privacy/disableWebgl2=true` exactly as designed. Note: an earlier solo attempt of this mode failed with `Compositor returned null texture` — an Xvfb/EGL transient in this container; the mode passes reliably in the full-suite environment.
- `--smoke-privacy` (privacy-hardening): **7/7 PASS**.

---

## 4. Full verification (Section 6 of the task)

Commands executed (paths relative to `/home/z/my-project`):

```bash
source toolchain/env.sh
# clean Release configure + build (fresh dir; perf-data profile preserved aside)
cmake -S work/N-R-Browser-main -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOR_ADBLOCK_BACKEND=BuiltIn
cmake --build build -j2                      # 158 targets, 2m13s, zero warnings/errors
(cd build && ctest --output-on-failure)      # 12/12 passed, 10.35 s
NOR_TOOLCHAIN=/home/z/my-project/toolchain bash work/N-R-Browser-main/tests/scripts/run_smoke_tests.sh build
# ASan+UBSan suite
cmake -S work/N-R-Browser-main -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-asan -j2
(cd build-asan && ASAN_OPTIONS=detect_leaks=0 ctest --output-on-failure)
# benchmarks (audit's own scripts + the app-level NAV-01 program)
bash scripts/bench_runtime.sh
bash scripts/bench_first_run_storm.sh
scripts/bench_micro_clean
BENCH_XDG_DATA_HOME=build/perf-data/data scripts/bench_nav01_app
```

### 4.1 Results

| Verification | Result |
|---|---|
| Clean Release build (158 targets) | **pass** (2 m 13 s; no warnings) |
| Full CTest suite | **12/12 passed** |
| Smoke matrix (project's own runner, all 18 modes) | **16/18 modes fully green**, incl. navigation 5/5, private 4/4, language 5/5, downloads 4/4, **network-blocking 15/15**, privacy-hardening 7/7, **fingerprint-shield 23/23**, tls 2/2, https 1/1, **safe-browsing 12/12**, **webgl2-reduction 2/2**, **translation 10/10**, tabs 12/12, console 3/3, persist 1/1+2/2 — the 2 non-green modes are pre-existing environment/backend issues, analyzed in §4.2 |
| `--smoke-blocking` (BuiltIn, real EasyList+EasyPrivacy fixtures as custom lists) | **15/15 PASS** |
| `--smoke-translation` | **10/10 PASS** |
| `tst_chromiumflags` + `--smoke-webgl2` + `--smoke-privacy` | **14/14, 2/2, 7/7 PASS** |
| Full suite under ASan+UBSan | **11/12 pass** — the one failure is **pre-existing audit finding MEM-02 (P1)**, see §6 |

### 4.2 Smoke modes that do not pass here, with cause analysis

1. **cosmetic-filtering** — fails at its first check: `backend 'built-in' has no cosmetic support`. This is the documented BuiltIn-backend capability boundary (`BuiltInAdblockBackend::supportsCosmeticFiltering() == false`; cosmetic filtering is an adblock-rust feature — audit §7, `docs/ADBLOCK_ENGINE.md`). It requires the Rust backend, which this container cannot build. **Untouched by this task and identical on the pre-fix binary.**
2. **top-sites (grid-options sub-check)** — reproduced **identically on the unmodified checkpoint binary** (worktree build of `checkpoint/pre-p0-fixes`, same command, same signature `counts=0/3 columns=3/4`; solo re-runs also fail `viewport-no-statusbar` on both binaries alike): a pre-existing container/timing flake in a path this task does not touch (Top Sites / NewTab rendering). `tst_topsites` (38 test functions) passes 100 %.

Neither failure is caused by, or masked by, any of the three P0 fixes.

---

## 5. Rust backend verification status — PENDING (disclosed honestly)

**No Rust toolchain exists in this container** (`which cargo rustc` → not found; `toolchain/env.sh` pins `NOR_ADBLOCK_BACKEND=BuiltIn` for exactly this reason). Consequently:

- The Rust path was **not built, not run, not measured** in this phase. No claim of Rust-path verification is made.
- The NAV-01 gate was designed and tested **against the capability contract** (`supportsEngineCache()`), so a Rust build (`RustAdblockBackend::supportsEngineCache() == true`) provably keeps downloads by construction; the Rust-side assertions of the gate are covered by the probe-based download tests (`tst_filterlists`), which will run their full download pipeline on a Rust build.
- **Required follow-up on a machine with the pinned Rust toolchain (1.99.1):** build with `-DNOR_ADBLOCK_BACKEND=Rust`, run `tst_rustengine` (17 fns incl. perf + RSS assertions), run the full `tst_filterlists` (download tests un-skip), re-run `--smoke-blocking` on the Rust backend, and re-run the §1.4 benchmark table on target hardware (audit §11, definition of done, item 2).

---

## 6. Sanitizer status

- **ASan+UBSan available and used** (GCC 14.2.0, `-fsanitize=address,undefined`, separate `build-asan` Debug tree).
- `tst_translation` (the MEM-01 surface): **clean** — 22/22 with zero sanitizer reports, and the pre-fix sensitivity run proves the tests detect the exact UAF.
- Full suite under ASan+UBSan: 11/12 — `tst_safebrowsing` aborts on a **pre-existing, audit-documented, explicitly-out-of-scope defect**: **MEM-02 (P1)**, `DomainSet::lookup` bounded 1-byte heap over-read (`DomainSet.cpp:132`, needle-length probe past the arena end), triggered by the *existing* test `hostMatchingSubdomainWalk()` (`tst_safebrowsing.cpp:307`). Per the task's Section 7, MEM-02 was **not** fixed; it stays open exactly as the audit records it. (This is the first ASan run of the suite — the audit recommended it for the implementation phase; it confirms the audit's finding precisely.)

---

## 7. Remaining limitations

1. Rust backend verification pending (§5).
2. `--smoke-webgl2`'s first solo attempt hit an Xvfb/EGL transient (`Compositor returned null texture`); the mode passes in the full-suite environment. GPU-dependent absolute behavior under this container's software rendering remains approximate (audit §0.1 limitation 4, unchanged).
3. The top-sites container flake (§4.2) remains, as it does on the checkpoint build.
4. The in-flight translation requests are completed as no-ops after translator destruction rather than aborted (§2.2) — deliberate scope decision, no user-visible effect.
5. New finding observed during this work (out of scope, **not fixed**, recorded here so it is not silently dropped): `SelectionTranslationPopup::runTranslation` (`src/ui/SelectionTranslationPopup.cpp:139`) captures raw `this` in a `TranslationService::translate` callback — the same defect class as MEM-01. The popup is a child of a `WA_DeleteOnClose` window (`BrowserWindow.cpp:1182`, `:64`), so closing a window with a selection-translation reply in flight can hit a use-after-free. Recommend a QPointer guard identical to MEM-01's in the next phase.

---

## 8. UI/UX freeze — respected

- No colors, fonts, icons, spacing, dimensions, layouts, animations, dialog design, tab/navigation behavior, New Tab design, or blocked-page appearance were modified.
- No existing user-facing string was changed. The only new user-visible text is the **minimal truthful NAV-01 notice** the task explicitly allows ("Existing user-facing wording, except the minimal truthful BuiltIn capability warning required by NAV-01"), delivered through the existing Settings dialog warning mechanism (`QMessageBox::warning` on `FilterListManager::updateFinished`), shown at most once per dialog session. The `--smoke-chrome` appearance matrix is not part of this run (GPU-env sensitivity), but no style/theme/layout file was touched, so the stylesheet output is unchanged by construction.
- The settings UI, defaults, and the meaning of every privacy option are unchanged; SEC-01 only changes *which file* the existing options are read from — now the right one.

## 9. Scope confirmation — no unrelated work

- Implemented: NAV-01, MEM-01, SEC-01 only.
- **Not** implemented, by explicit instruction: CPU-01, CPU-02, RAM-01, MEM-02 (confirmed still open by the ASan run), CPU-08, CODE-*, DB-*, WEB-02, SEC-02, BUILD-02, no general cleanup, no refactoring, no dependency changes, no protected-invariant changes (all §9/SEC-03 invariants intact: certificate handling, nor:// gating, HTTPS-only updates, private-mode isolation and the rest were not touched).
- Exact source files changed (11, all intentional): `src/adblock/FilterListManager.cpp`, `src/adblock/AdBlockClient.cpp`, `src/ui/SettingsDialog.cpp`, `src/ui/SettingsDialog.h`, `src/app/main.cpp`, `src/engine/PageTranslator.cpp`, `src/engine/PageTranslator.h`, `tests/CMakeLists.txt`, `tests/tst_filterlists.cpp`, `tests/tst_translation.cpp`, `tests/tst_chromiumflags.cpp` — plus this report and the P0-status annotations in `docs/PERFORMANCE_AUDIT.md`.
- All P0 changes are committed in `329a4e8`; the working tree is clean. The pre-implementation state is fully recoverable at tag `pre-p0-fixes` / branch `checkpoint/pre-p0-fixes` (`6dbdd14`).
