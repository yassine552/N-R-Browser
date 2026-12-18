# NØR Browser — Post-P0 Repository Hygiene & Verification Report

- **Date:** 2026-12-12
- **Task:** repository hygiene and final P0 verification only — no P1 work, no application source modification, no history rewrite, no checkpoint-ref deletion
- **Repository root:** `/home/z/my-project` (git toplevel)
- **Project root:** `work/N-R-Browser-main`
- **Cleanup commit:** `abc1c1c` — `chore: remove generated build artifacts and fix P0 report` (this report is added in a follow-up docs commit)
- **Report commit chain:** `fb4ae6e` (sandbox boot, 2026-12-12 06:04 UTC) → `abc1c1c` → this report

---

## 0. Critical environment disclosure — sandbox recycle destroyed the git history

Before any other result, this must be stated plainly: **the git repository at `/home/z/my-project` was re-initialized by the sandbox boot process on 2026-12-12 06:04:23 UTC**, before this task began. Evidence:

- `git log` showed a single commit `fb4ae6e` "Initial commit" (author `Z User <z@container>`, dated 2026-12-12 06:04:23 UTC), tracking only `.env`, `.gitignore`, `download/README.md`, `upload/N-R-Browser-main.zip`.
- `git reflog` = exactly one entry (that initial commit). `git fsck --lost-found` = no dangling objects. No other `.git` directory, bundle, or object store exists anywhere in the environment.

Consequences, all verified:

- The P0-session commits **no longer exist in git**: audit baseline `4852c49`, audit-document commit `6dbdd14`, P0 fixes commit `329a4e8`.
- The checkpoint refs **no longer exist**: tag `pre-p0-fixes` and branch `checkpoint/pre-p0-fixes` (both were at `6dbdd14` at review time).
- The **artifacts that had been accidentally committed** by `6dbdd14`/`329a4e8` (the review's §7.2 sweep: ~2,584 build/log/profile files, a 107 MB ASan binary, test Cookies/History databases) vanished together with those commits. In the re-initialized repository **no build artifact was ever tracked**.
- The **working tree fully survived** the recycle: every file under `work/N-R-Browser-main` retained its 2026-12-11 timestamp and its reviewed content (see §6 and §8 for the verification).

`docs/P0_FIX_REPORT.md`'s corrected statement that the P0 changes "are committed in `329a4e8`" describes the verified state at review completion (2026-12-11) — those hash references are historical: they no longer resolve in the re-initialized repository.

This task made no attempt to fabricate or reconstruct the destroyed commits: that would be history forgery. The intact working tree was instead re-committed once, as the single mandated cleanup commit, and labeled with an explicit note in the commit body.

The build environment was also damaged by the recycle and had to be restored before verification (§5): the Qt 6.8.2 toolchain had lost all host tools (`moc`, `rcc`, `qmake`), all headers and all CMake package files (`Qt/…/bin` was 8 KB, `include` 108 KB, no `lib/cmake`); CMake/Ninja were missing from the venv; the `syslibs` GL development files were gone. Restoration was environment-only — no project file was touched.

---

## 1. Before / after repository size

| Measurement | Value |
|---|---|
| Total sandbox tree, **before cleanup** | **2.3 GB** |
| Removed by cleanup (6 targets, §2) | **~985 MB** (2,501 files, 2 directories) |
| Total, **after cleanup** | **1.3 GB** |
| Toolchain restoration (Qt 6.8.2 reinstalled; damaged 667 MB → complete 2.0 GB) | +~1.33 GB |
| Verification rebuilds (gitignored: `build/` 52 MB, `build-asan/` 815 MB) | +~0.87 GB |
| **Total at end of task** | **3.5 GB** |
| Git object store, before task | 5.9 MB (boot commit only) |
| Git object store, after commits | 14 MB (339 objects, no pack) |

The end-state increase over the "before" figure is entirely (a) the **complete** Qt toolchain replacing the **damaged** 667 MB remnant and (b) the two fresh verification build trees — both excluded from git by the new ignore rules. The git repository itself contains only source, tests, resources and documentation.

---

## 2. Exact generated files removed

Every target was inspected **before** removal and confirmed to be generated data with no source, test fixture, required asset or documentation inside (the STOP-and-report rule found no exceptions):

| Target | Files | Size | Classification evidence |
|---|---|---|---|
| `build/` | 1,869 | 168 MB | CMake/Ninja Release tree + CTest `Testing/` + run-time test profiles (`test-data*`, `storm-fresh`, `perf-data`) + smoke screenshots — all produced by the P0 session's builds/tests |
| `build-asan/` | 615 | 816 MB | ASan+UBSan Debug build tree, same class |
| `build-build.log` | 1 | 40 KB | Session build log |
| `build-ctest.log` | 1 | 4 KB | Session CTest log (12/12) |
| `tool-results/` | 14 | 676 KB | Read-tool caches; each file verified to be a duplicate of a file still present in the tree (e.g. the 76 KB entry is a line-numbered copy of `docs/PERFORMANCE_AUDIT.md`) |
| `aqtinstall.log` | 1 | 4 KB | Qt installer log |
| **Total** | **2,501** | **~985 MB** | |

**Tracked files removed: 0** — in the re-initialized repository none of these paths was tracked (the review-era commits that *had* accidentally tracked ~2,584 artifacts were destroyed by the recycle, §0). Removal was therefore a working-area cleanup plus ignore-rule hardening, not a `git rm`.

Preserved reference evidence before deletion (kept in `/tmp/ref`, quoted in §5): both `CMakeCache.txt` files, the ASan `LastTest.log`, the CTest log, the build log.

---

## 3. New ignore rules (repository-root `.gitignore`)

The root `.gitignore` previously contained only `skills/` and `node_modules/`. Added:

```gitignore
# Generated build trees (post-P0 cleanup, 2026-12-12)
/build/
/build-*/

# Temporary test profiles and test outputs
test-data*/
storm-fresh/
perf-data/
Testing/
/tool-results/

# Logs
*.log

# Sandbox tooling and deliverable staging (kept on disk, not project content)
/toolchain/
/scripts/
/download/
```

- `/build-*/` covers sanitizer builds such as `/build-asan/` (named explicitly in the requirement via the sanitizer-build rule).
- The project's own `.gitignore` (inside `work/N-R-Browser-main`, already present and unchanged) continues to cover `build/`, `CMakeFiles/`, `CMakeCache.txt`, `*.o`, `*.so`, `target/`, `*.log`, `*.tmp`, IDE files.
- Result: `git status` is clean after the commits — every remaining sandbox-only path is either tracked or ignored.

Pre-existing sandbox condition, not created or altered by this task, recorded here for completeness: the boot commit `fb4ae6e` tracks `.env` (50 bytes, sandbox-managed). Amending or untracking it was out of scope ("do not amend existing commits").

---

## 4. Documentation corrections (`docs/P0_FIX_REPORT.md`)

Exactly the three verified inaccuracies were corrected — no performance measurement, no technical conclusion, and no other line of that file was changed:

1. **Working-tree status (§9, last line).** Was: "All changes are present in the working tree (uncommitted) for review…". Now: "All P0 changes are committed in `329a4e8`; the working tree is clean. The pre-implementation state is fully recoverable at tag `pre-p0-fixes` / branch `checkpoint/pre-p0-fixes` (`6dbdd14`)." — verified true at review time (review §7.4 item 1). Both hash references are historical after the recycle (§0).
2. **ASan failing test name (§6).** Was: triggered by `hostMatchingHasNoFalsePositives`. Now: triggered by the *existing* test `hostMatchingSubdomainWalk()` (`tst_safebrowsing.cpp:307`) — matching the P0-session ASan log that the review verified (`LastTest.log:258`). MEM-02 attribution unchanged (`DomainSet::lookup`, `DomainSet.cpp:132`). See §5.3 for a new observation about this test name.
3. **Parent/child relationship (header, line 6).** Was: "`6dbdd14` (parent of the audit baseline `4852c49`; the only commit between them adds …)". Now: "`6dbdd14` (child of the audit baseline `4852c49`; the single commit on top of the baseline adds build artifacts and the audit document itself — no source difference from the audited tree …)". The verified substantive claim (no source delta `4852c49..6dbdd14`) is retained.

---

## 5. Verification results

### 5.1 Environment restoration (prerequisite, environment-only)

| Item | Action | Result |
|---|---|---|
| CMake + Ninja | `uv pip install` into the sandbox venv (same versions as the P0 session) | CMake 4.5.1, Ninja 1.13.2 |
| Qt 6.8.2 (gcc_64, RHEL8 binaries) | `aqtinstall` 3.3.0, `install-qt linux desktop 6.8.2 linux_gcc_64 --modules qtwebengine qtwebchannel qtpositioning` — the same archive set as the original install, per the preserved installer logs in `toolchain/` | complete 2.0 GB tree restored at `toolchain/Qt/6.8.2/gcc_64` (the same 8 base archives + the 2 modules the P0 session added in its second aqt run; verified `moc`/`qmake`, `lib/cmake/Qt6*`, `QtWebEngineProcess`) |
| GL dev files (`libOpenGL.so`, `libGLX.so`, `libEGL.so`, GL/EGL headers) | Debian 13 `libgl-dev`, `libglx-dev`, `libopengl-dev`, `libopengl0`, `libegl-dev`, `libegl1` (1.7.0-1+b2, exact match of the system's installed glvnd) extracted into `toolchain/syslibs` | all `ldd` dependencies of `libQt6WebEngineCore.so` resolve |
| `libXtst.so.6` (WebEngineCore runtime dep, missing system-wide) | Debian 13 `libxtst6` extracted into `toolchain/syslibs` | `ldd … WebEngineCore …` shows 0 missing |
| System toolchain | unchanged: Debian 13.4, GCC 14.2.0 (`gcc (Debian) 14.2.0-19`), 2 cores | matches the P0 session's environment |

### 5.2 Clean Release build and CTest (fresh directories, from scratch)

| Step | Result |
|---|---|
| `cmake -S work/N-R-Browser-main -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DNOR_ADBLOCK_BACKEND=BuiltIn` (with `toolchain/env.sh`) | **configured** (identical options to the P0 session; `NOR_CARGO_EXECUTABLE` = NOTFOUND, as before) |
| `cmake --build build -j2` | **158/158 targets, 2 m 02 s, zero errors** (benign link-time note about `libXtst.so.6`, resolved via syslibs before testing) |
| `ctest --output-on-failure` | **12/12 passed**, 10.87 s — identical to the P0 session (12/12) |

### 5.3 ASan + USan suite (fresh Debug sanitizer build)

| Step | Result |
|---|---|
| Configure `-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"` | configured |
| `cmake --build build-asan -j2` | **158/158 targets, 4 m 32 s** |
| `ASAN_OPTIONS=detect_leaks=0 ctest --output-on-failure` | **11/12 passed; `tst_safebrowsing` failed — the known, unfixed MEM-02 defect** |

The failure is exactly the audit's **MEM-02 (P1)**: `AddressSanitizer: heap-buffer-overflow`, 1-byte read, `SafeBrowsing::DomainSet::lookup` at **`DomainSet.cpp:132`** (`SUMMARY` line identical to the P0 session's log). **Not modified**, per instructions.

**New observation on the trigger surface (documented, no action taken):** which test is running when ASan aborts varies between runs, because the over-read only reports when the probed byte lands in a poisoned redzone, which depends on allocation layout:

- the P0 session's committed log: abort at `hostMatchingSubdomainWalk()` (`tst_safebrowsing.cpp:307`) — the name the §4 correction pins, factually correct for that run;
- this task's fresh ctest run: `hostMatchingSubdomainWalk()` **passed**, abort at the adjacent `hostMatchingHasNoFalsePositives()` (`tst_safebrowsing.cpp:326`);
- three solo re-runs of `tst_safebrowsing` on the fresh ASan binary: the abort moved between the two same tests across runs (different ASan fault addresses per run).

The defect signature — `DomainSet.cpp:132`, bounded 1-byte over-read, MEM-02, `tst_safebrowsing` — is constant in every run; only the surfacing test varies. MEM-02 remains open exactly as the audit records it.

### 5.4 Rust backend — not verified (again, honestly)

No `cargo`/`rustc` exists in this container (configure records `NOR_CARGO_EXECUTABLE=NOR_CARGO_EXECUTABLE-NOTFOUND`; `toolchain/env.sh` pins `NOR_ADBLOCK_BACKEND=BuiltIn` for exactly this reason). The Rust path was **not built, not run, not measured** in this task. No Rust verification is claimed. Required follow-up is unchanged from `P0_FIX_REPORT.md` §5 (pinned Rust 1.99.1 machine).

### 5.5 Smoke matrix

Not part of this task's requested verification (CTest + ASan only). The P0 session's 16/18-mode result (`P0_FIX_REPORT.md` §4) still stands as the last recorded run; the two environment-caused non-green modes are unchanged and analyzed there (§4.2).

---

## 6. Checkpoint verification

**Cannot be performed — the checkpoint refs no longer exist.** Requested: confirm all checkpoint refs still point to their original commits. Actual state (all verified at task start):

| Ref expected | State |
|---|---|
| tag `pre-p0-fixes` (`6dbdd14`) | **gone** (no tags exist; `.git` re-initialized) |
| branch `checkpoint/pre-p0-fixes` (`6dbdd14`) | **gone** (only `main` exists) |
| commit `4852c49` (audit baseline) | **gone** (no reflog/fsck remnants) |
| commit `6dbdd14` (audit doc, no source delta) | **gone** |
| commit `329a4e8` (P0 fixes) | **gone** |

No ref was deleted or moved **by this task** — they were destroyed by the sandbox boot's re-initialization (§0) before the task began. This is reported, not repaired: no checkpoint ref was fabricated.

**Substitute integrity verification performed** (in place of the impossible ref check), all passing:

1. **P0 source diff unchanged** — the only surviving pre-P0 baseline, `upload/N-R-Browser-main.zip`, was extracted and diffed against the working tree: 42 modified files + 13 added files (the Safe Browsing module, its seed/blocked-page resources, and the session's docs), **0 deleted files**; all 11 P0-changed source/test files from `P0_FIX_REPORT.md` §9 are present in the modified set, and the three fix markers were re-verified in place: `engineCacheSupported()` gates (`FilterListManager.cpp:147,200,266`; `AdBlockClient.cpp:92`), `QPointer<PageTranslator>` guards on all three MEM-01 callback paths (`PageTranslator.cpp:254,303,355`), org/app names before `applyEarlyChromiumPrivacyFlags()` (`main.cpp:42–47`), plus the NAV-01 notice member (`SettingsDialog.h:439`).
2. **mtime sweep** — exactly one file under the project tree is newer than 2026-12-12 00:00: `docs/P0_FIX_REPORT.md` (the three §4 corrections). Nothing else changed since the review.
3. **Review cross-check** — the working tree matches every file/line anchor cited in `docs/P0_INDEPENDENT_REVIEW.md` (spot-checked: `DomainSet.cpp:132`, `PageTranslator.cpp:254/303/355`, `SelectionTranslationPopup.cpp:139`, `BrowserWindow.cpp:64/1182`, `WebPage.cpp:124`).

---

## 7. Remaining known issues

Unchanged from the audit/P0 record; none was worked on, per instructions:

1. **MEM-02 (P1)** — `DomainSet::lookup` bounded 1-byte heap over-read (`DomainSet.cpp:132`), confirmed live again by §5.3 (trigger surface varies by run; defect constant). Still open, still out of scope.
2. **SelectionTranslationPopup** — independent finding (`SelectionTranslationPopup.cpp:139` captures raw `this` in a `TranslationService::translate` callback; window is `WA_DeleteOnClose`): use-after-free risk of the same class as MEM-01. Recorded, deliberately not fixed.
3. **Rust backend** — unverified in this container (no Cargo; §5.4).
4. **P1/P2/P3 audit findings** — CPU-01/02, RAM-01, MEM-02/03, CPU-08, CODE-*, DB-*, WEB-02, SEC-02, BUILD-02 — untouched, per the no-P1 constraint.
5. **Smoke matrix** — last recorded run is the P0 session's (§5.5); the two environment-caused non-green modes (cosmetic-filtering needs the Rust backend; top-sites container/timing flake) are pre-existing.
6. **Sandbox-specific:** (a) the boot commit tracks `.env` (§3); (b) the sandbox's own recycle behavior re-initializes `.git` on environment restarts — the *files* under the sandbox tree persist, but **git history does not**; the durable preservation of this work is the working tree itself (and any copy the user takes of it), not this repository's ref database.

---

## 8. P0 source code — untouched confirmation

- No application source file was modified in this task: the mtime sweep (§6.2) shows zero source/test/resource changes since the review.
- The only project-tree edit is `docs/P0_FIX_REPORT.md` — three lines of documentation corrections, ordered and verified (§4).
- The cleanup commit `abc1c1c` **adds** files (re-establishing tracking of the intact tree after the history loss) and modifies only the root `.gitignore`; it does not alter any P0 implementation file — `git show --stat abc1c1c` lists `create mode` for every `src/`, `tests/`, `resources/` path, and the eleven P0 files are byte-identical to the reviewed state (marker verification §6.1).
- Builds and tests (§5.2, §5.3) were run from a fresh `build/` and `build-asan/`; no build output was committed (both are ignored, §3).

---

## 9. Commit summary

| Commit | Content |
|---|---|
| `fb4ae6e` (pre-existing, untouched) | sandbox boot "Initial commit" |
| `abc1c1c` (the mandated single cleanup commit, not an amend) | root `.gitignore` hardened; `docs/P0_FIX_REPORT.md` corrected (3 items); project tree re-tracked after the recycle destroyed the history — with an explicit note in the commit body; 277 files, +190,533 lines |
| follow-up docs commit | this report (`docs/POST_P0_CLEANUP_REPORT.md`) |

`git status` after the commits: **clean** — no unstaged, staged or untracked non-ignored path.
