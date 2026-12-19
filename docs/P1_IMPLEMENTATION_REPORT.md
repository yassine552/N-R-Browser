# NØR Browser v1.3 — P1 Fixes & Optimization Implementation Report

- **Date:** 2026-12-12
- **Task:** implement the P1 findings from `docs/PERFORMANCE_AUDIT.md` §11 (CPU-01, CPU-02, RAM-01, MEM-02, CPU-08) plus the independent `SelectionTranslationPopup` lifetime finding recorded in `P0_FIX_REPORT.md` §7.5 — sequentially, one task at a time, each with tests and measured evidence before the next one started
- **Baseline:** post-P0 tree (NAV-01/MEM-01/SEC-01 fixed and independently reviewed), re-committed as `867f9b7` after the sandbox recycle described in §0
- **Working tree at task start:** clean; P0 fix markers verified in place before any edit (§8)
- **Measurement environment (identical to the audit's):** 2-core virtualized container (Intel Xeon), 4,159 MB RAM limit, Debian 13, GCC 14.2.0, CMake 4.5.1 + Ninja, bundled Qt 6.8.2 (gcc_64), Xvfb 1366x768 software rendering, `QTWEBENGINE_DISABLE_SANDBOX=1`, `NOR_ADBLOCK_BACKEND=BuiltIn`. All before/after numbers are on this same machine.
- **Test evidence rule applied to every fix:** no fix is reported successful without a passing test that demonstrably fails (or aborts under ASan) on the pre-fix code.

---

## 0. Environment disclosure — second sandbox recycle; restoration; baseline & backup

The sandbox was recycled again before this task began (boot commit `d26f152`, 2026-12-12 08:14 UTC). Verified state at task start:

- The git history created by the previous sessions (including the cleanup commits `fb4ae6e`/`abc1c1c` documented in `POST_P0_CLEANUP_REPORT.md`) **no longer exists**; `.git` was re-initialized by the sandbox boot with a single commit tracking only sandbox scaffolding. No reflog/fsck remnants. This task re-established tracking of the intact tree as baseline commit `867f9b7` (277 files, +190,533 lines, matching the cleanup session's count) with an explicit note in the commit body; no history was fabricated, amended or rewritten.
- The **working tree fully survived** and is byte-identical to the reviewed post-P0 state: P0 fix markers verified in place (`engineCacheSupported()` gates at `FilterListManager.cpp:147,200,266` and `AdBlockClient.cpp:92`; `QPointer<PageTranslator>` guards on the MEM-01 callback paths; org/app names before `applyEarlyChromiumPrivacyFlags()` at `main.cpp:42–47`); mtime sweep showed only the two expected docs newer than 2026-12-12 00:00.
- The build toolchain was **gone** (Qt 6.8.2, GL dev files, `env.sh`). Restored with the documented procedure: aqtinstall 3.3.0 (same archive set: base + `qtwebengine qtwebchannel qtpositioning`), Debian 13 `libgl-dev libglx-dev libopengl-dev libopengl0 libegl-dev libegl1 libglx0 libxtst6` extracted into `toolchain/syslibs`, plus — new this session, needed because this container image lacks them — the xcb runtime family `libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-xkb1 libxcb-util1 libxkbcommon-x11-0`. `toolchain/env.sh` recreated (now also exporting `CMAKE_LIBRARY_PATH`/`CMAKE_INCLUDE_PATH` so fresh `find_package(OpenGL)` resolves against syslibs).
- **Permanent backup taken before any modification** (task requirement): `download/N-R-Browser-pre-P1-backup.zip` (6.0 MB, `git archive` of the baseline commit — source only, no build artifacts), alongside the pre-P0 original `upload/N-R-Browser-main.zip` and the git baseline itself.
- Baseline verification before the first edit: incremental Release build + `ctest` **12/12**; ASan+UBSan suite **11/12 — the documented MEM-02 failure reproduced** (`AddressSanitizer: heap-buffer-overflow`, `DomainSet.cpp:132`), recorded as the pre-fix evidence.

---

## 1. Task plan (priority & dependency order — as executed)

| # | Task | Priority | Why this order |
|---|---|---|---|
| 0 | Environment restoration, baseline commit + permanent backup, baseline build/test evidence | blocker | everything depends on a buildable, verifiable tree |
| 1 | **MEM-02** — bounds-safe `DomainSet::lookup` | memory safety, audit-blocker for a clean ASan suite | smallest blast radius; T6's range overload builds on the same guarded core |
| 2 | **SelectionTranslationPopup UAF** — QPointer guard | memory safety (same class as MEM-01) | independent of T1; needs the translation mock rig only |
| 3 | **CPU-01** — bounded allocation-free SB list validation | HIGH (multi-second GUI stalls) | isolated to `DomainListManager` |
| 4 | **CPU-02** — memoize the merged-set rebuild | HIGH (60 ms × every settings toggle) | isolated to `SafeBrowsingEngine`; independent of T3 |
| 5 | **RAM-01** — coalesce blocked-count signals | HIGH (O(blocks × windows) GUI events) | touches `AdBlockClient` + `SafeBrowsingEngine`; done after T4 so the SB engine surface is already stable |
| 6 | **CPU-08** — interceptor micro-bundle | roadmap P1, lowest within P1 | sub-items assessed individually; the DomainSet part reuses T1's core |

Each task: edit → build → targeted new tests → full `ctest` → full ASan+UBSan suite when a memory path is touched → separate commit. Nothing was started before the previous task's tests were green.

---

## 2. T1 — MEM-02: bounded heap over-read in `DomainSet::lookup` (commit `f3cfd98`)

**Root cause (confirmed).** `DomainSet::lookup` probed `candidate[length] == '\0'` where `length` is the *needle's* size (up to 253+ after normalization) — reading at `candidate + length` **before** proving the read in-bounds. A short stored entry near the arena end made the probe read up to ~250 bytes past the allocation: the exact defect the P0 and cleanup sessions' ASan runs recorded (`heap-buffer-overflow`, `DomainSet.cpp:132`, tst_safebrowsing).

**Implementation (the audit's proposed design).** A `quint16` length table parallel to `m_slots`:

- `lookup` compares the stored length **before touching any arena byte**; the arena is read exclusively for true length matches, so no needle of any length can ever read past an entry.
- Needles longer than `kMaxStoredDomainLength` (65535, the `quint16` representation limit; `normalizeHost()` caps real hosts at 253) are refused outright — this also keeps the cast honest.
- `Builder::add` drops domains longer than the limit (unrepresentable; can never match a request host).
- Cost: +2 B/slot (~4 B/entry): the 127k-entry index is ~4.5 MB (memoryEstimate test), the 250k-entry budget test measures 10.07 MB — still 2× under the 20 MB budget.
- Exact-match semantics unchanged (asserted by the existing no-false-positive tests).

**Tests added (`tst_safebrowsing`, +2 functions):**

1. `domainSetLongNeedleNeverReadsPastArena()` — 64 deterministic long-needle variants (200–263 B) against a **single 6-byte arena** (`"ab.cd\0"`), plus 300/60 000/65 536-byte needles; roughly half the variants collide with the stored slot by stable FNV hashes, so the pre-fix over-read is exercised deterministically.
2. `domainSetBuilderRejectsOversizedDomains()` — a 65 536-byte "domain" is dropped; `count() == 1`.

**Sensitivity proof (test really catches the defect).** On the **pre-fix** code under ASan: `domainSetLongNeedleNeverReadsPastArena` aborts with `heap-buffer-overflow … #0 DomainSet::lookup DomainSet.cpp:132` called **directly from the new test**; `domainSetBuilderRejectsOversizedDomains` fails `count() 2 ≠ 1`. After the fix both pass clean.

**Result: full ASan+UBSan suite 11/12 → 12/12.** The tst_safebrowsing failure that both prior sessions recorded is gone; Release suite stays 12/12 (34 test functions after all P1 work).

---

## 3. T2 — SelectionTranslationPopup use-after-free (commit `58e8f0c`)

**Root cause (confirmed; independent finding, `P0_FIX_REPORT.md` §7.5).** `SelectionTranslationPopup::runTranslation` captured raw `this` in the `TranslationService::translate` callback; the reply is delivered by the app-lifetime service, and the popup dies with its parent window (`WA_DeleteOnClose`, `BrowserWindow.cpp:1182`, `:64`). Closing a window with a selection-translation reply in flight delivered the callback into freed memory — the same class as MEM-01.

**Implementation.** The MEM-01 pattern verbatim: capture `QPointer<SelectionTranslationPopup> guard`, resolve `guard.data()` first, operate through the validated pointer; hidden-but-alive keeps the existing no-op semantics. Pure lifetime hardening — no widget, layout or behavior change (`retranslateUi`, combobox, Copy button untouched).

**Tests added (`tst_translation`, +2 functions; the target now links `nor-ui`):**

1. `selectionPopupDestroyedDuringTranslation()` — production lifetime shape: popup as child of a heap window, reply held by the mock, window deleted (WA_DeleteOnClose semantics), reply released afterwards. **Pre-fix under ASan: `heap-use-after-free` at `SelectionTranslationPopup.cpp:144`** (the `isVisible()` read), freed by the popup destructor, triggered by the new test — the exact audited scenario. Passes clean after the fix.
2. `selectionPopupDeliversTranslation()` — positive control: the delivered translation reaches the real result label (`"Hello selection-T"`).

**Result:** tst_translation 22 → 24 functions, all green under Release and ASan+UBSan; `--smoke-translation` 10/10 in the final matrix.

---

## 4. T3 — CPU-01: SB list validation off the GUI thread (commit `95e5602`)

**Root cause (confirmed).** For every downloaded category list, `onReplyFinished` ran **on the GUI thread**: `isPlausibleCategoryList` (`QString::fromUtf8` of the entire payload + `split('\n')` materializing every line) and then a **full `parseDomainList` just to read `.size()`** — after which `DatabaseWorker::storeList` parsed the identical bytes again. Seconds of GUI-thread CPU per multi-MB list, twice the total parse work.

**Implementation (the audit's proposed design).**

- `isPlausibleCategoryList` rewritten as a bounded, allocation-free byte scan:
  - strict UTF-8 state-machine validation (rejects exactly what `fromUtf8` replaces with U+FFFD) **plus** the literal encoded-U+FFFD byte scan — together the exact negation of the old decoded-text check;
  - `memchr`-prefiltered ASCII tag search for `<html`/`<!doctype` (byte-faithful to the old case-insensitive `QString::contains` for pure-ASCII tags);
  - the domain-like heuristic walks with `indexOf('\n')`, bounded to 200 candidate lines, no line ever materialized.
- New `DomainListManager::countCandidateLines(raw, stopAt)`: bounded allocation-free candidate-line lower bound; `onReplyFinished` rejects lists with fewer candidates than `kMinListEntries` without parsing them.
- The worker keeps the **authoritative** `parseDomainList` + entry-count gate before any commit (unchanged) — now the only full parse per download.

**Documented behavior change, locked in by test:** a plausible-shape list with ≥ 25 candidate lines but < 25 valid domains (previously rejected synchronously on the GUI thread at the cost of a full parse) is now queued first and rejected asynchronously by the worker as a warning (`updateFinished` reports the queued download, the rejection arrives via `warnings()`; the fail-safe property — nothing commits — is identical). All other rejection classes (HTML error page, binary, non-UTF-8, tiny lists) still fail synchronously on the GUI thread with unchanged `updateFinished(0,1)` accounting — asserted by the untouched `corruptUpdateIsRejected` (0,1) and `goodUpdateCommitsAndRebuilds` (2,0) tests.

**Tests added (`tst_safebrowsing`, +3 functions; +1 `/sb-junky` fixture endpoint in `tests/scripts/testserver.py`):**

1. `plausibilityScanIsBoundedAndCheap()` — 10 MB/365k-line list: plausible, bounded early exit (candidates == 25), measured **9 ms** (budget 250 ms, robust to ASan instrumentation).
2. `cheapValidationRejectsBadShapes()` — HTML page clearing the size gate, non-UTF-8 (`0xC3 0x28`), literal-U+FFFD bytes, tiny plausible list caught by the candidate bound, and the `/sb-junky` shape passing the cheap gates.
3. `junkyUpdateIsRejectedByWorker()` — end-to-end: worker rejects before commit, nothing leaks into the index (atomicity asserted), warning surfaces.

**Measured before/after** (audit's external benchmark pattern, `scripts/bench_cpu01`, Release, this machine):

| List | OLD GUI-thread work (plausibility + full parse) | NEW GUI-thread work |
|---|---|---|
| 256 kB / 9 751 lines | 4 ms | < 1 ms |
| 1 MB / 37 847 lines | 21 ms | < 1 ms |
| **10 MB / 365 410 lines** | **222 ms (71 + 151)** | **9 ms** |

…and the full parse now runs once on the worker thread instead of twice (GUI + worker).

---

## 5. T4 — CPU-02: memoize the SB merged-set rebuild (commit `0c3faa0`)

**Root cause (confirmed).** `SafeBrowsingEngine::publishSnapshotWith` re-merged the entire category index (`entries()` O(N) copy + Builder re-add + `DomainSet::build`) on **every** `AppConfig::changed` — unrelated toggles, and the window-geometry save at every window close — measured 56–60 ms per rebuild at the 127k scale, all on the GUI thread, producing byte-identical sets.

**Implementation (the audit's proposed design).** The merged set is memoized on (category index instance, raw custom-rules `QStringList`):

- the index is immutable, so its allocation identifies its content; a raw-list change always rebuilds (conservative direction);
- rebuild-from-raw-index semantics unchanged when inputs *do* change (removed custom rules can never resurrect — asserted);
- **the whitelist is deliberately NOT memoized** (the audit's risk note): it is a tiny user host list, rebuilt on every publish, so whitelist changes always take effect;
- new `mergedRebuildCount()` diagnostic/test hook (GUI thread).

**Test added (`tst_safebrowsing`, +1 function).** `unrelatedSettingsTogglesDoNotRebuildMergedSet()`: publishes a real 127k-entry index, then 20 unrelated toggles each mirroring the production trigger (`AppConfig::changed → onSettingsChanged → refreshPolicy()`); asserts the rebuild count does not move across the 20 toggles, that **20 memoized toggles cost less than one rebuild**, and that custom-rule add/remove and a new index each rebuild exactly once with correct blocking behavior. Pre-fix construction (~20 × rebuild) cannot meet that budget — the assertion is the sensitivity proof.

**Measured before/after** (in-test, this machine):

| Operation | Pre-fix (by construction) | Measured after |
|---|---|---|
| One 127k-entry rebuild | — | 80 ms (audit's own `bench_sb_rebuild` on the fixed tree: 52–64 ms — the rebuild itself still does the real work) |
| 20 unrelated toggles + `refreshPolicy()` | ~20 × 80 ms ≈ **1.6 s** of GUI-thread stalls | **0 ms** (count unchanged) |

Whitelist-change correctness is covered by the untouched `engineWhitelistWinsOverEverything` (always-rebuilt path).

---

## 6. T5 — RAM-01: coalesce blocked-count notifications (commit `18e4916`)

**Root cause (confirmed).** Every blocked request emitted `AdBlockClient::blockedCountChanged` from WebEngine's IO thread — one **queued cross-thread delivery into every connected window per block**, each delivery re-querying `blockedForSite()` (mutex + hash) and re-setting the address-bar icon/text/tooltip. `SafeBrowsingEngine::noteBlocked` additionally emitted per request. A tracker-heavy page queued hundreds of GUI events per window.

**Implementation (the audit's design).**

- `AdBlockClient`: `noteBlocked`/`noteBlockedForSite` keep exact mutex-guarded counters but coalesce the notification — an atomic 0→1 pending transition posts **one** queued timer-start per 250 ms window (not one event per block); a single-shot timer on the client's own thread then emits the final cumulative total. Cross-thread queued events collapse from O(blocks) to ≤ 4/s; the counter display lags at most 250 ms (same class as the existing 120 ms suggestion debounce). `resetBlockedTotal()` keeps its immediate emission (instant zero).
- `SafeBrowsingEngine`: the per-request emission is moved to the existing **5 s stats-flush timer** (the audit's optional step) — one delivery per flush window when the total actually moved; its sole consumer is the Settings dialog's live counter. `resetStats()` keeps its immediate emission.
- `RequestInterceptor::blockedRequest` emitted as before: verified to have **zero in-tree receivers**, so it posts nothing (empty-connection-list check only).

**Tests added (+2 functions):**

1. `noteBlockedCoalescesCounterSignals()` (`tst_adblock`): 550 blocks from a non-GUI thread → counters exact immediately, **0 emissions before the window elapses**, ≤ 2 emissions after (one per window) carrying the exact final total; second storm identical; reset still immediate.
2. `noteBlockedEmitsFromStatsFlushOnly()` (`tst_safebrowsing`): 101 `noteBlocked` → 0 per-request emissions; one flush-window emission carrying 101; none when unchanged; reset immediate.

**Result:** counters stay exact and pollable at all times — the smoke harness reads `blockedTotal()` directly and is unaffected by construction; `--smoke-blocking` 15/15 with correct totals in the final matrix.

---

## 7. T6 — CPU-08: interceptor micro-bundle, executed subset (commit `ac4361d`)

The audit bundles six micro-optimizations. **Assessment and scope decision:** three sub-items are contained, measurable and verifiable with the existing suite and were implemented; three sub-items (a/b/c below) change the cross-thread publication contract of the request hot path and are **deferred with analysis** (§7.3) — deferring them is the honest engineering call under this phase's discipline that every change ships with test evidence.

### 7.1 Implemented

1. **Allocation-free label walk** (`DomainCategoryMatcher::hostMatches`): the walk called `normalizedHost.mid(start)` per step — up to 8 heap allocations per request, contradicting its own comment. New `DomainSet::lookup(const char *data, qsizetype length)` range overload (same guarded core as MEM-02; the `QByteArray` overload delegates); the walk now probes by offset — zero allocations.
2. **Snapshot-first SB evaluate** (`SafeBrowsingEngine::evaluate`): the host was normalized *before* checking `snapshot.enabled` (0.28 µs + allocations per request when the feature is off). The snapshot copy and enabled check now run first; a disabled evaluation costs two refcount bumps and no string work.
3. **Single per-decision URL serialization** (`BuiltInAdblockBackend::decide`): `FilterRule::matches` re-serialized `toString(FullyEncoded).toLower()` **per rule** (measured 0.39 µs of the 0.68 µs per-rule cost — NAV-01's multiplier). The backend now serializes once per decision and passes it via a new 4-arg overload; the 3-arg overload delegates (all existing rule tests unchanged).

### 7.2 Measured (the audit's own `bench_micro`, same machine, Release libs)

| Path | Audit baseline | After this phase |
|---|---|---|
| BuiltIn `decide()`, starter list (94 rules), 3 000 mixed URLs | mean 68.2 µs | **mean 27.16 µs (2.5×)** |
| BuiltIn `decide()`, FULL 103 622-rule pair (unreachable via the app post-NAV-01) | mean 127 425 µs | mean 82 718 µs (still linear by design — engine itself unchanged) |
| SB evaluate-path (127k set) | 0.54 µs | **0.42–0.44 µs** |

(The benchmark's static caption "8 mid() heap allocations per request" describes the pre-fix walk and is not a measured quantity; the composite evaluate-path latency above is.)

### 7.3 Deferred, with analysis (remaining CPU-08 sub-items)

- **(a) `RequestInterceptor` Policy snapshot refactoring** (`QSharedPointer<const Policy>` swap instead of a mutex-guarded struct copy): the current copy is a handful of CoW refcount bumps; the projected win is small, while a `QSharedPointer` overwrite racing an unsynchronized reader-side copy **is a data race** — doing it correctly requires `std::shared_ptr` + `std::atomic_load` (or keeping a read-lock on the copy side, which removes most of the win). No concurrent decide-during-reload stress test exists in this suite to verify such a change.
- **(b) `httpHeaders()` gating behind "UA was overridden"**: requires new policy plumbing (a `uaOverridden` bit derived from AppConfig at refresh time) plus a test proving the header realignment still happens exactly when it must; the current check already runs only on https and only with a non-empty configured UA.
- **(c) `AdBlockClient::decide` mutex folding into one snapshot**: same cross-thread-contract class as (a).

These three need a concurrent stress harness (interceptor calling `decide()`/`interceptRequest()` while the GUI thread reloads/swaps policy) that does not exist today; building it was out of this phase's scope. The projected ~70 → ~30 µs path goal is partially captured by the implemented items (starter-list decision path already at 27 µs end-to-end through `AdBlockClient`, §7.2); the remainder stays open in `PERFORMANCE_AUDIT.md` §11.

---

## 8. P0 integrity — untouched, verified

- The 11 P0-changed source/test files: `PageTranslator.cpp/.h`, `main.cpp`, `FilterListManager.cpp`, `SettingsDialog.cpp/.h` **were not touched at all** (absent from the P1 diff); `AdBlockClient.cpp/.h` carry the RAM-01 change *without* affecting the NAV-01 capability gates (`engineCacheSupported()` contract intact — verified by the passing NAV-01 regression tests and `--smoke-blocking` 15/15).
- P0 regression tests all green in every run: `tst_filterlists` (NAV-01 gates; 7 passed, 8 Rust-only download tests skipped on this BuiltIn build — the documented probe pattern), `tst_translation` MEM-01 lifetime tests, `tst_chromiumflags` 14/14 (SEC-01).
- No UI element, spacing, font, icon, color, layout or navigation behavior changed: the only touched widget class is `SelectionTranslationPopup`, modified strictly inside its network callback (lifetime guard); `--smoke-translation` 10/10 and the full matrix §9 confirm identical behavior.

---

## 9. Final verification (from-scratch builds, full suites, smoke matrix)

| Verification | Result |
|---|---|
| Clean Release build, fresh directory (`cmake -S … -B build-clean -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOR_ADBLOCK_BACKEND=BuiltIn`) | **158/158 targets, zero errors** |
| `ctest` on the clean Release tree | **12/12 passed** |
| Clean ASan+UBSan build, fresh directory (`-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1`) | **158/158 targets** |
| `ctest` (ASan+UBSan, `detect_leaks=0`) on the clean tree | **12/12 passed** — pre-P1 baseline was 11/12 with the documented MEM-02 failure |
| Test-function growth | `tst_safebrowsing` 27 → **34**, `tst_adblock` 32 → **33**, `tst_translation` 22 → **24** — **10 new regression tests**, no existing test deleted or weakened |
| Smoke matrix (project runner, all 18 modes, Xvfb, local server) | **17/18 fully green**: navigation 5/5, private 4/4, language 5/5, downloads 4/4, **network-blocking 15/15 (RAM-01 totals)**, privacy-hardening 7/7, fingerprint-shield 23/23, tls 2/2, https 1/1, **safe-browsing 12/12 (CPU-01/CPU-02/MEM-02 surfaces)**, top-sites 15/15, webgl2-reduction 2/2, **translation 10/10 (popup surface)**, tabs 12/12, console 3/3, persist 1/1 + 2/2 — the one non-green mode is `cosmetic-filtering`, the documented pre-existing environment boundary (needs the Rust backend; identical on the pre-fix binary; `P0_FIX_REPORT.md` §4.2) |
| `git status` after the final commit | clean; the P1 diff is exactly **18 files, +950/−98** (13 source, 5 test/fixture), no build artifacts, no generated files |

Commands (paths relative to `/home/z/my-project`):

```bash
source toolchain/env.sh
cmake -S work/N-R-Browser-main -B build-clean -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOR_ADBLOCK_BACKEND=BuiltIn
cmake --build build-clean -j2 && (cd build-clean && ctest --output-on-failure)
cmake -S work/N-R-Browser-main -B build-asan-clean -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-asan-clean -j2 && (cd build-asan-clean && ASAN_OPTIONS=detect_leaks=0 ctest --output-on-failure)
NOR_TOOLCHAIN=/home/z/my-project/toolchain bash work/N-R-Browser-main/tests/scripts/run_smoke_tests.sh build-clean
# benchmarks (audit's own programs, outside the project tree)
QT_QPA_PLATFORM=offscreen ./scripts/bench_cpu01
QT_QPA_PLATFORM=offscreen ./scripts/bench_sb_rebuild
QT_QPA_PLATFORM=offscreen ./scripts/bench_micro
```

---

## 10. Remaining issues (nothing silently dropped)

**Phase-2 update (2026-12-12, later the same day — Part 2, §12):** items 1 and 5 below have since been resolved; the others are unchanged.

1. **CPU-08 remainder** — ~~deferred pending a concurrent decide-during-reload stress harness~~ **RESOLVED IN PART 2**: the harness exists (§12.1.1), every sub-item was measured (§12.1.2), the allowlist-scan half of sub-item (c) was implemented (§12.1.3), and the two snapshot/gating items stay deferred **with measured numbers** (§12.1.4–12.1.5).
2. **Rust backend** — still not verifiable in this container (no Cargo; `NOR_CARGO_EXECUTABLE` NOTFOUND, `NOR_ADBLOCK_BACKEND=BuiltIn` pinned). No Rust verification is claimed; the `tst_rustengine` follow-up and the Rust-column benchmarks remain pending exactly as in `P0_FIX_REPORT.md` §5.
3. **cosmetic-filtering smoke mode** — pre-existing environment boundary (requires Rust engine cosmetic support); unchanged by this work and by Part 2.
4. **top-sites container flake** — did not reproduce in either phase (15/15 both times); the P0 session documented it as a container/timing flake on a path neither phase touched.
5. **P2/P3 findings** — ~~untouched by design~~ **PARTIALLY RESOLVED IN PART 2**: SEC-02 and MEM-03(a)/(b) are fixed with regression tests (§12.0.3–12.0.5). The remaining set (CPU-03..07, RAM-02/03, DB-01/02, WEB-02, CODE-*, BUILD-02) is untouched by design: each needs its own before/after measurement per the roadmap.
6. **Sandbox-specific** — this environment's recycle behavior destroys `.git` history while preserving files; the durable preservation of this work is the working tree plus the delivered source ZIP (and the pre-P1 backup ZIP taken before any modification).
7. **Fixed in Part 2 (recorded here so it is not lost between phases)** — `SettingsDialog::testTranslationService` use-after-free (§12.0.2): the service-test callback captured raw `this` across a reply delivered by the app-lifetime `TranslationService`, while the dialog is stack-allocated in `showSettingsDialog()` and dies at `exec()`-return. Same class as MEM-01/§7.5; fixed with the same guard.

## 11. Scope confirmation — no unrelated work

Part 1 (commits `f3cfd98`..`bbe10ea`): MEM-02, SelectionTranslationPopup (P0_FIX_REPORT §7.5 finding), CPU-01, CPU-02, RAM-01, CPU-08 (3 of 6 sub-items). Not implemented, by design or with disclosed cause: everything in §10 as of the end of Part 1. No P2/P3 finding was smuggled in; no dependency, UI or feature change; no existing test deleted or weakened; no Git history rewritten (all six P1 commits are new commits on the re-established baseline).

Part 2 (§12, commits `112005f`..`b660980`): the ASan/UBSan rerun, a full callback/lifetime sweep (which found the new dialog UAF), SEC-02, MEM-03(a)/(b), and the CPU-08 completion (stress harness + measurements + the QSet walk, with two sub-items deferred on measured numbers). Same discipline throughout: every fix carries a test that fails or aborts on the pre-fix code (or, where the audit itself recorded "no defect today", honest coverage without a sensitivity claim); nothing unrelated was touched; no UI, feature or protected invariant changed.

---

# Part 2 — Security & CPU-08 Completion (2026-12-12, later the same day)

- **Task:** rerun ASan/UBSan and fix any remaining errors; sweep callbacks and lifetime management across tab/window/page/dialog close; implement the security-relevant P2 findings (SEC-02, MEM-03) from the original report; complete the three CPU-08 sub-items deferred in §7.3 — each sub-item to be proven by measurement before implementation, deferred with reasons if unproven or unsafe. Keep every P0/P1 fix and all current functionality; no UI change; no AdBlock Engine rewrite; no unrelated optimizations.
- **Baseline:** Part 1's final commit `bbe10ea` (clean tree; all Part 1 evidence still standing). Phase commits: `112005f`, `823b1c4`, `51a7efd`, `aec2cc3`, `e55b7e5`, `b660980` — all new commits, no history rewritten.
- **Environment:** identical to Part 1's (same container, Qt 6.8.2 bundle, same measurement scripts and flags).
- **Evidence rule, restated and kept:** no fix is reported successful without a passing test that demonstrably fails or aborts on the pre-fix code — with one disclosed exception class: hygiene/coverage changes on paths the audit itself verified defect-free (stated explicitly where they occur, §12.0.5).

## 12.0 Task 1 — Memory & Security

### 12.0.1 ASan/UBSan rerun (the first deliverable of the task)

Full ASan+UBSan suite on the Part-1 tree: **12/12 passed, zero sanitizer reports.** The suite is clean — the remaining-error hunt found nothing left in the instrumented paths. Every memory-relevant change below re-ran the full sanitized suite and stayed clean.

### 12.0.2 NEW finding of this phase's sweep — `SettingsDialog::testTranslationService` use-after-free (commit `823b1c4`)

**How found:** the required sweep of callbacks and lifetime at close time, re-derived from source (the audit's MEM-03 "verified, mostly already correct" list did not cover the dialog layer). All `TranslationService` call sites were checked for the MEM-01 shape: `PageTranslator` (P0 guards, re-verified in place) and `SelectionTranslationPopup` (P1 guard, re-verified in place) are safe; the Settings dialog's service-test slot was not. Every `QTimer::singleShot` in the tree uses the receiver-context form (auto-disconnect) — safe; the MEM-03 positives list (refcounted snapshots, ProfileManager teardown order, QPointer window list, per-tab `deleteLater`, `WA_DeleteOnClose`) was re-verified untouched.

**Root cause (confirmed):** `testTranslationService()` captured raw `this` in the `fetchLanguages` callback; the reply is delivered by the app-lifetime `TranslationService`, but the dialog is stack-allocated in `BrowserWindow::showSettingsDialog()` and dies the moment `exec()` returns — up to the 30 s request timeout after the click. A late reply executed `m_trStatus->setText(...)` on freed widgets. Exactly the MEM-01 / `P0_FIX_REPORT.md` §7.5 class.

**Fix:** the MEM-01 pattern verbatim — capture `QPointer<SettingsDialog>`, resolve `guard.data()` first, a late reply no-ops. No widget, layout or behavior change.

**Tests (+2, `tst_translation`; the target now also links `nor-adblock` and constructs the dialog with the minimal `UiContext` bundle it dereferences unguarded — config, languages, search, adBlock, translations; everything else is null-guarded by the dialog and stays null):**

- `settingsDialogDestroyedDuringServiceTest` — invokes the real private slot by name, holds the /languages reply in the mock, deletes the dialog, releases, then processes a 1.5 s delivery window (the observed round trip is ~40 ms; a failed first attempt showed the server socket's own state proves nothing — the mock closes it itself — so the window is time-based on purpose). **Sensitivity proven on the reverted source under ASan: `heap-use-after-free`, READ of size 8, `SettingsDialog.cpp:2002` inside the raw-`this` callback, delivered from `TranslationService::fetchLanguages`.** Passes clean on the guarded code.
- `settingsDialogServiceTestDeliversResult` — positive control: the alive dialog's status label still receives "Service reachable — N languages available."

### 12.0.3 SEC-02 — preventive response-size cap (commit `112005f`)

**Root cause (confirmed, audit §8):** the 8 MB gate ran only after the body was fully buffered (`reply->size()` at `finished`), so a misbehaving user-configured endpoint could grow the reply buffer unbounded, bounded only by the 30 s transfer timeout; the `/languages` path of the same endpoint had **no size gate at all** (not even post-hoc).

**Implementation (the audit's proposed design, two layers):**
- `setReadBufferSize(8 MB + 64 KB)` — hard-stops the transfer even if nothing ever drains the socket (the memory-bound guarantee);
- a `readyRead` check aborts as soon as the buffered body provably exceeds the budget, so `finished` arrives promptly with a truthful oversize reason. The receiver of the connection is the reply itself — nothing outlives it, delivery stays on the service thread.

Two non-obvious facts surfaced while testing, both now encoded in the code and its comments: `QNetworkReply::size()` during a transfer is the **buffered/announced body size, not a reliable post-abort discriminator** (after `abort()` the error code is the generic `OperationCanceledError`), so the abort marks the reply with a property the finished handler reads back; and `QHash` copies are cheap (CoW) — the scan itself, not the copy, is the cost. Both endpoints (`/translate`, `/languages`) carry the cap; the old post-hoc check is kept as defense-in-depth for completed bodies; every other error mapping is unchanged.

**Tests (+2, `tst_translation`):** a mock mode streams a 64 MB body in 64 KB chunks, yielding to the event loop between chunks, and **observes the client from the server side**: `m_bodyBytesWritten` and `m_clientHungUpEarly` prove whether the abort happened mid-transfer.
- `oversizedTranslateResponseIsAbortedMidTransfer` — **sensitivity proven on the reverted source: the pre-fix client buffers the whole 64 MB and never hangs up (both counters read "no early abort"; the test fails `m_clientHungUpEarly`)**; post-fix: error message exact, hang-up mid-transfer, < half the body written.
- `oversizedLanguagesResponseIsAbortedMidTransfer` — **sensitivity proven: the pre-fix languages path fails with an EMPTY error (no gate at all — the parse of 64 MB of junk yields neither languages nor an error)**; post-fix: the size-specific message plus the same early hang-up.
- The mock's own streaming routine was hardened during ASan runs (QPointer for the socket the mock's `disconnected→deleteLater` wiring can destroy mid-yield; a peer-induced socket death counts as an early hang-up) and the test class gained a defensive `cleanup()` hook after a failed QCOMPARE proved the flag-reset lines at the end of a failing test are skipped, poisoning the next test's mock mode.

### 12.0.4 MEM-03(b) — deterministic `DomainListManager` shutdown (commit `51a7efd`)

**Root cause (confirmed, audit §3):** `~DomainListManager()` was `quit()` + `wait(5000)` with no way to stop an in-flight `buildIndex()` — the only long-running worker slot. On target hardware a 100k+ row read + build can outlast the 5 s wait; a timed-out `QThread` destructor on a running thread is fatal.

**Implementation:** an atomic cancellation flag on the worker (`requestCancel()` — a plain atomic store, safe from the GUI thread), checked every 4096 rows and once more right before publication. **A cancelled build publishes nothing** — no partial index can ever escape — and the destructor's wait is bounded by the current query batch. `wait(5000)` stays as the backstop for the uncancellable SQL transaction in `storeList` (audit's exact proposal: a `buildIndex` cancellation flag). Test-only instrumentation (`setBuildIndexProbe`, null in production) lets a test park the worker mid-build deterministically — same evidence class as CPU-02's `mergedRebuildCount()` hook.

**Test (+1, `tst_safebrowsing`):** `managerShutdownDuringIndexBuildIsDeterministic` — 20k rows seeded directly into the scratch DB (schema identical to the worker's), the probe parks the worker at row 4096/20000, `cancelPendingWork()` lands while parked, the released build aborts with **zero `categoriesReady` emissions** and the destructor returns in single-digit milliseconds. Sensitivity is by construction, exactly as recorded for T4 in §5: the abort path is new code — the pre-fix source contains no cancellation anywhere — so a reverted-source run has nothing to fire the probe and fails the test at "probe never fired".

### 12.0.5 MEM-03(a) — `DownloadItem` handle hygiene (commit `aec2cc3`)

**What it is:** the audit's own hygiene recommendation for a path it verified **defect-free today** ("`cancel()` guards by state; wrap in QPointer for hygiene"): the profile-owned `QWebEngineDownloadRequest*` is now a `QPointer`, and `cancel()` null-checks first — "request already destroyed" can never become a dereference. All other touch points are unchanged by construction (constructor and `startWithDestination` run while the just-delivered request is alive; the progress lambdas only run while the request itself emits).

**Test (+1, `tst_profile`) — honestly reported as coverage, not a sensitivity proof:** `downloadCancelMidFlightIsSafe` is the first end-to-end CANCEL coverage in the suite (the smoke suite checks completion and unique names only): a real engine download (`page->download()` of a 64 MB local file → `downloadRequested` → `handleDownloadRequested`), observed genuinely `InProgress`, cancelled through the changed method, lands `Cancelled` with `activeCount() == 0`. Pre-fix this test also passes — because the audit found no defect on this path today — and no pre-fix-failing claim is made. (The test also cleans up its artifacts explicitly: the engine holds the partial `.crdownload` open until the profile is gone, which otherwise strands the 64 MB payload in `/tmp`.)

## 12.1 Task 2 — CPU-08 completion (measurements first, then only what they justify)

### 12.1.1 The stress harness, built FIRST (commit `e55b7e5`)

The gap that kept §7.3 deferred — no concurrent decide-during-reload test — is closed before any optimization was written. New suite target `tst_concurrency`: two hammer threads call `decide()` at full speed (exactly what WebEngine's IO thread does) while the "GUI" thread churns each publication path the production way:

- **allowlist churn** — alternating a 1-host and a 120-host allowlist publication (`config.setAdBlockAllowlist` + `refreshConfigCache`);
- **reload churn** — continuous full `reload()` cycles (parse + engine rebuild + backend pointer swap);
- **enabled toggles** — `setAdBlockEnabled` + `refreshConfigCache`.

Pinned invariants (a torn read breaks them): allowlist churn on UNRELATED hosts can never change an answer; reloads can never change an answer (old and new backends hold identical rules); a never-blocked URL stays allowed in BOTH enable states. Starvation-guarded (>100 iterations/phase asserted), 2 s per phase, green on the current design under Release **and** ASan+UBSan. Any snapshot/mutex-fold implementation must keep it green.

### 12.1.2 The measurements (`scripts/bench_cpu08.cpp`, this machine, -O2, ns/op)

| Measurement | Result |
|---|---|
| **A1** RequestInterceptor Policy snapshot, current mutex+CoW copy | **22.0 ns/op** |
| A2 the audit's safe alternative (std::shared_ptr + std::atomic_load) | 16.0 ns/op (−6 ns) |
| A3 same, contended (2 readers + 1 publishing writer) | 533.7 ns/op |
| **B2** full `httpHeaders()` check pattern per https request (copy + scan) | **68.8 ns/op** (26–69 ns across runs) |
| **C1** `decide()` disabled early-return (one mutex) | **16.4 ns/op** |
| **C2** `decide()` enabled, empty allowlist (the default state, engine running) | **555 ns/op** |
| **C3** `decide()` enabled, allowlist of 10 / 100 / 1000 unrelated entries | **1227 / 7078 / 65272 ns/op** |

The C3 row is the finding: the audit's "keep the linear scan (allowlists are tiny)" assumption measured at **~65 ns per entry per request** — at 100 entries the scan alone costs 7 µs, 25× the entire engine decision, and it sits on WebEngine's IO thread.

### 12.1.3 Implemented: sub-item (c), the audit's QSet option (commit `b660980`)

`hostAllowed()` now walks the host's labels and probes a `QSet<QString>` built once per `refreshConfigCache()`. Probes are allocation-free (`QString::fromRawData` — the NAV-01/CPU-08(1) house pattern). Entries keep their exact stored form, so the semantics are unchanged: an entry matches the host itself or any label-aligned suffix. Proof of equivalence, in layers: a new `tst_adblock` matrix test runs every (host, entry) pair of a corpus of odd shapes (empty, single-label, multi-label, case mismatch, trailing dot, exact, suffix, double dot) against the old algorithm as the oracle, plus a multi-entry any-match case; the untouched `clientSiteAllowlist` test; the stress harness's allowlist-churn phase; and the full suites.

**Measured after (same bench):** 10 entries 546.8 ns (−55 %), 100 entries 529.4 ns (−92.5 %), **1000 entries 555.0 ns (−99.1 %, 117×)** — flat O(labels), indistinguishable from the empty-allowlist baseline. The dead static `hostMatchesAllowed` was removed with the scan it served.

The mutex fold itself (the other half of sub-item (c)) is **deferred with numbers**: the two locks measure ~3 % of a decision (16.4 ns one-mutex disabled path vs 555 ns enabled engine path); folding buys ~20 ns while changing a proven publication contract. The QSet probe stays under `hostAllowed`'s existing lock — the publication contract is untouched, which is exactly why the stress harness stayed trivially green.

### 12.1.4 Deferred: sub-item (a) — `RequestInterceptor` policy snapshot refactoring

The measurement (A1–A3) kills the projection: the current copy is 22 ns; the safe shared_ptr snapshot is 16 ns — a **6 ns (0.02 % of the 27 µs pipeline)** win — and under writer churn the shared_ptr path measured 533 ns, **worse than the uncontended mutex it would replace**. A plain `QSharedPointer` swap without atomics remains a data race (the audit's own warning, unchanged). Deferred: no measurable benefit, a proven-safe contract at stake. The stress harness is ready to gate any future attempt on real evidence.

### 12.1.5 Deferred: sub-item (b) — `httpHeaders()` gating

Measured: the whole check (copy + scan) is **26–69 ns per https request** — 0.1–0.26 % of the request pipeline. The gate requires a new `uaOverridden` policy bit plus a proof that the UA-CH realignment still happens exactly when it must; a wrong gate skips a needed realignment. Deferred: tens of nanoseconds against that risk profile buys nothing measurable. The check keeps its existing gating (https-only, non-empty configured UA).

## 12.2 Final verification (from-scratch builds, same environment)

| Verification | Result |
|---|---|
| Clean Release build, fresh directory | **162/162 targets, zero errors** |
| `ctest` (Release, fresh tree) | **13/13 passed** (the 12 previous targets + `tst_concurrency`) |
| Clean ASan+UBSan build, fresh directory | **162/162 targets** |
| `ctest` (ASan+UBSan, `detect_leaks=0`, fresh tree) | **13/13 passed — zero sanitizer reports** |
| Test-function growth this phase | `tst_translation` 24 → 28, `tst_adblock` 33 → 34, `tst_safebrowsing` 34 → 35, `tst_profile` 12 → 13, **+1 new target** (`tst_concurrency`, 3 functions) — **+11 test functions**, no existing test deleted or weakened |
| Smoke matrix (project runner, all 18 modes, from-scratch Release build) | **17/18 fully green** (115/116 checks): navigation 5/5, private 4/4, language 5/5, downloads 4/4, **network-blocking 15/15 (the QSet walk end-to-end)**, privacy 7/7, fingerprint 23/23, tls 2/2, https 1/1, safe-browsing 12/12, top-sites 15/15, webgl2 2/2, translation 10/10, tabs 12/12, console 3/3, persist 1/1+2/2 — the one non-green mode is `cosmetic-filtering`, the documented pre-existing Rust-backend boundary, identical on the pre-phase binary |
| `bench_micro` re-run (final tree) | starter-list `decide()` mean 26.55 µs (Part 1: 27.16 — unchanged within noise on the default empty-allowlist path); SB evaluate 0.40–0.42 µs (Part 1: 0.42–0.44); full-pair engine mean 81 ms (engine itself untouched, state unreachable via the app) |
| P0/P1 integrity | verified by phase diff: `FilterListManager.cpp`, `main.cpp`, `PageTranslator.*` absent from the diff entirely; the NAV-01 capability gates, SEC-01 name ordering, MEM-01/RAM-01/CPU-01/CPU-02 markers all in place and their regression tests green in every run; `SettingsDialog.cpp` carries only the additive lifetime guard (its NAV-01 notice code untouched) |
| Phase source diff | 14 files, +1064/−24 (6 source, 7 test/CMake), no build artifacts, no generated files |

Commands (paths relative to `/home/z/my-project`):

```bash
source toolchain/env.sh
cmake -S work/N-R-Browser-main -B build-final-rel -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOR_ADBLOCK_BACKEND=BuiltIn
cmake --build build-final-rel -j2 && (cd build-final-rel && ctest --output-on-failure)
cmake -S work/N-R-Browser-main -B build-final-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug       -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1"       -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" -DNOR_ADBLOCK_BACKEND=BuiltIn
cmake --build build-final-asan -j2 && (cd build-final-asan && ASAN_OPTIONS=detect_leaks=0 ctest --output-on-failure)
DISPLAY=:99 NOR_TOOLCHAIN=/home/z/my-project/toolchain bash work/N-R-Browser-main/tests/scripts/run_smoke_tests.sh build-final-rel
# CPU-08 sub-item measurements (this phase's program, outside the tree)
g++ -O2 -std=c++17 -fPIC -pthread -Iwork/N-R-Browser-main/src -I$QTDIR/include -I$QTDIR/include/QtCore     scripts/bench_cpu08.cpp build-final-rel/src/adblock/libnor-adblock.a build-final-rel/src/core/libnor-core.a     $QTDIR/lib/libQt6Core.so $QTDIR/lib/libQt6Gui.so $QTDIR/lib/libQt6Widgets.so $QTDIR/lib/libQt6Network.so     -Wl,-rpath,$QTDIR/lib -o scripts/bench_cpu08 && QT_QPA_PLATFORM=offscreen ./scripts/bench_cpu08
```

## 12.3 Scope confirmation for Part 2 — nothing silently dropped

Implemented: the ASan/UBSan rerun (clean), the lifetime sweep (new UAF found → fixed → proven), SEC-02 (both endpoints, preventive, sensitivity-proven), MEM-03(b) (deterministic shutdown, probe-gated test), MEM-03(a) (audit-recommended hygiene + honest new coverage), CPU-08 completed as evidence demanded: the stress harness first, then the measured QSet walk (sub-item (c)'s allowlist half) and two deferrals (snapshot refactoring, httpHeaders gating) carrying their measured numbers. Deferred with cause: the Rust backend (no toolchain in this container — unchanged since P0), the cosmetic-filtering smoke boundary, and the untouched P2/P3 remainder. No UI, feature, navigation or dependency change; no AdBlock Engine rewrite (the BuiltIn rule engine is byte-for-byte untouched); no protected invariant touched; no existing test deleted or weakened; no Git history rewritten.
