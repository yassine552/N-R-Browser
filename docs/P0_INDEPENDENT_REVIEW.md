# NØR Browser — P0 Fixes Independent Review

- **Date:** 2026-12-12
- **Reviewer role:** independent reviewer of the P0 implementation (NAV-01 / MEM-01 / SEC-01). This document is *not* written by the implementer and does not restate `docs/P0_FIX_REPORT.md`; every "verified" claim below was re-executed or re-derived from source in this review session.
- **Scope rule honored:** no project file was modified, no fix was implemented, no P1 work was started. The only file written by this review is this document. (Throwaway experiment trees used for verification lived under `/tmp` and were removed; the working tree was confirmed clean again afterwards.)

---

## الملخص التنفيذي (Executive Summary — Arabic)

**حالة المستودع أولًا — تصحيح مهم:** طلِبت مراجعة "التغييرات غير الملتزم بها"، لكن الفحص الفعلي (`git status --short` = نظيف تمامًا) يثبت أن إصلاحات P0 **ملتزم بها بالفعل** في التعهد `329a4e8` فوق خط أساس التدقيق `4852c49` (مع تعهد وسيط `6dbdd14` يضيف وثيقة التدقيق فقط، دون أي فرق مصدري — تم التحقق). التعهدان يحملان عنوانين على شكل UUID وليس رسائل وصفية. لذلك روجعتُ الفرق `4852c49..HEAD` للمصدر والاختبارات — وهو بالضبط مجموع تغييرات الإصلاح.

**الأحكام:**

| الإصلاح | الحكم | خلاصة مستقلة |
|---|---|---|
| NAV-01 | **PASS** | البوابة تستخدم عقد القدرة الحقيقي الموجود مسبقًا `supportsEngineCache()` (وليس فحص اسم بناء)، وهي تغطي مسار التحميل الوحيد `updateNow()` ومسار الابتلاع `reload()`؛ لا حذف لأي إعداد أو ملف مُنزَّل (أعدتُ تشغيل القياس: القائمتان ما زالتا على القرص، `decide()` = 57.8 µs، 94 قاعدة). التحذير صادق ويظهر مرة واحدة لكل جلسة حوار. |
| MEM-01 | **PASS** | مسارات الشبكة الثلاثة (الدفعة / التراجع الجزئي حتى 40 طلبًا / العنوان) محمية بـ `QPointer`؛ جردتُ **كل** استدعادات الصف: لا يوجد مسار غير محمي يمكنه الوصول لكائن مدمَّر (استدعاءات `runJavaScript` الخام آمنة بحكم أن المترجم ابن الـ `WebPage` ويموت معه فقط — تحققت من عدم وجود أي حذف مستقل). **أعدتُ إنتاج برهان الحساسية بنفسي**: كود ما قبل الإصلاح + الاختبارات الجديدة → انفجار ASan `heap-use-after-free` في `PageTranslator.cpp:250` بالضبط، والكود المصلح يمرّ 22/22 تحت ASan. |
| SEC-01 | **PASS** (مع ملاحظة تغطية) | النقل الموضعي للسطرين صحيح وهو تمامًا حل التدقيق؛ تأكدت أن لا شيء قبل السطرين يقرأ `QSettings` (بما فيها `registerNorScheme`). **تحقق طرف-إلى-طرف مستقل مرتان**: (1) بذر `privacy/disableWebgl2=true` في الملف القانوني ثم قراءة `/proc/<pid>/environ` لعملية `QtWebEngineProcess` الحقيقية → العلم `--disable-webgl2` يصل فعلاً؛ (2) وضع `--smoke-webgl2` → 2/2 PASS. **الفجوة**: الاختبار المؤتمت يختبر الآلية وليس *ترتيب* `main.cpp` — أي تراجع مستقبلي في الترتيب لن يكتشف بالـ ctest وحده. |

**عثور مستقل مؤكد (بطلبكم، دون إصلاح):** `SelectionTranslationPopup::runTranslation` (`src/ui/SelectionTranslationPopup.cpp:139-140`) يلتقط `this` خامًا في استدعاء `TranslationService::translate` — نفس صنف عيب MEM-01. النافذة الأم `BrowserWindow` مضبوطة `WA_DeleteOnClose` (`src/app/BrowserWindow.cpp:64`) والمنبثق ابنها (`:1182`)، فإغلاق النافذة أثناء ردّ ترجمة-التحديد في الجو = use-after-free. جرد كامل لكل استدعاءات `translate()` في `src` يؤكد أنه **المثيل الوحيد المتبقي** من هذا الصنف.

**التوصية النهائية:** تغييرات المصدر **جاهزة للالتزام** من حيث الجوهر — بل هي ملتزمة أصلاً وتصمد أمام مراجعة مستقلة صارمة. لكن قبل اعتماد التعهد `329a4e8` كما هو، أوصي بقرار تنظيفي: التعهدان اجتاحا **~2,584 ملف بناء/سجلات/بيانات ملفات شخصية** (منها ثنائي ASan بحجم 107 MB وقواعد بيانات Cookies/History لم تصادفات اختبار) داخل git، وحجم `.git` بلغ 763 MB. لا يوجد remote، فالتنظيف قرار محلي آمن لكنه قراركم. كما رصدت 3 مغالطات صغيرة في تقرير التنفيذ (مذكورة أدناه) لا تمس صحة الإصلاحات.

---

## 0. Repository state (mandatory checks, re-verified)

| Item | Finding |
|---|---|
| Repo root | `/home/z/my-project` (single git repo; the browser project is `work/N-R-Browser-main` inside it — the project's own `.gitignore` covers `build/` only *inside* the project) |
| `git status --short` | **clean — zero entries.** There are **no uncommitted changes**; the P0 changes are in commits `6dbdd14` (audit doc only, no source delta — verified `git diff 4852c49..6dbdb14 -- src tests` = empty) and `329a4e8` (the fixes) |
| Branch / HEAD | `main` @ `329a4e8` |
| Audit baseline | `4852c49` (verified present as `6dbdd14^`); source delta `4852c49..HEAD` = exactly the 12 files below + 2 docs |
| Checkpoint refs | tag `pre-p0-fixes` and branch `checkpoint/pre-p0-fixes` both at `6dbdd14` — verified; recoverable, no history rewritten (reflog intact) |
| Remotes | **none** (`git remote -v` empty) — nothing was pushed |

Changed files in scope (`git diff 4852c49..HEAD -- src tests docs`):

```
M src/adblock/AdBlockClient.cpp        M tests/CMakeLists.txt
M src/adblock/FilterListManager.cpp    M tests/tst_chromiumflags.cpp
M src/app/main.cpp                     M tests/tst_filterlists.cpp
M src/engine/PageTranslator.cpp        M tests/tst_translation.cpp
M src/engine/PageTranslator.h          A docs/P0_FIX_REPORT.md
M src/ui/SettingsDialog.cpp             A docs/PERFORMANCE_AUDIT.md   (added in 6dbdd14; annotated in 329a4e8)
M src/ui/SettingsDialog.h
```

Every hunk of every file above was read in this review (full `git diff`), plus the current full contents of `PageTranslator.cpp`, `AdBlockClient.cpp`, `FilterListManager.cpp` (update path), `ChromiumFlags.cpp`, `main.cpp`, and all three test files.

### What this review independently executed (evidence trail)

1. Direct runs of the committed test binaries (no `ctest`, so nothing in the tree was touched): `tst_filterlists` (7 pass / 8 skip, as designed), `tst_chromiumflags` (14/14), `tst_translation` Release (22/22) and **ASan+UBSan** (`build-asan`, 22/22, zero sanitizer reports).
2. **Sensitivity reproduction for MEM-01:** built a throwaway `/tmp` worktree at `checkpoint/pre-p0-fixes` + *only* the constructor widening (guards reverted to raw `this`), ASan build of `tst_translation` → `AddressSanitizer: heap-use-after-free, READ of size 8 … PageTranslator.cpp:250` inside `translatorDestroyedDuringBatch()` — **the exact audited defect line**, matching the implementer's claim, reproduced independently.
3. NAV-01 app-level benchmark (`scripts/bench_nav01_app`, profile copied to `/tmp`): downloaded pair still on disk (2 files, 3.53 MB) and untouched; `reload()` 4 ms; **94 rules** (83 block + 11 exception); `decide()` mean **57.8 µs** (report claimed 57.9 µs).
4. SEC-01 end-to-end on the real binary, twice: (a) seeded `privacy/disableWebgl2=true` in a scratch canonical `NOR/nor-browser.conf`, spawned `build/nor-browser`, read `/proc/<pid>/environ` of two `QtWebEngineProcess` children → both carry `QTWEBENGINE_CHROMIUM_FLAGS=--webrtc-ip-handling-policy=default_public_interface_only --disable-webgl2`; (b) `--smoke-webgl2` mode with the runner's exact environment → `SMOKE webgl2/webgl1-still-enabled PASS … SMOKE RESULT pass=2 fail=0`.
5. Verified the committed evidence: `build-ctest.log` (Release 12/12), `build-asan/Testing/Temporary/LastTest.log` + `LastTestsFailed.log` (ASan 11/12; the single failure is the pre-existing MEM-02 abort in `DomainSet::lookup`, `DomainSet.cpp:132`).

**Not re-measured by this review** (accepted from the report/committed logs, flagged as such): startup-time table, first-run storm capture, RSS table, the remaining 17 smoke modes, and all Rust-path behavior (see §6).

---

## 1. NAV-01 — capability gate — **PASS**

### 1.1 The capability contract is real (not a proxy check)

- `AdblockBackend::supportsEngineCache()` is a **pre-existing pure virtual** (`src/adblock/AdblockBackend.h:55`) — verified present verbatim at the audit baseline `4852c49`. `BuiltInAdblockBackend::supportsEngineCache() == false` (`BuiltInAdblockBackend.h:28`), `RustAdblockBackend == true` (`RustAdblockBackend.h:39`). `AdBlockClient::engineCacheSupported()` forwards to the live backend (`AdBlockClient.cpp:194-197`).
- The gate therefore keys on the actual contract, not on build names or `#ifdef` (the `#ifdef NOR_HAVE_RUST_ADBLOCK` in `reload()` is the *pre-existing* backend selection, untouched). Any future cache-capable backend re-enables remote lists without code changes.

### 1.2 Gate placement covers every download/ingestion path

- `FilterListManager::updateNow()` (`src/adblock/FilterListManager.cpp:266-273`): early-return when `!m_client.engineCacheSupported()` → warning recorded, `updateFinished(0,0)` emitted, no fetch, **no stale-cache cleanup** (the `wanted`/`QFile::remove` block at :275-291 is skipped).
- `startUpdate()` (the only `m_nam->get()` site) is called **only** from `updateNow()` (:300) — verified by sweep; there is no bypass. `updateAll()` delegates to `updateNow()` (:242-247), so the startup auto-update (`BrowserApplication.cpp:257`, `QTimer::singleShot(1500…)`) and every dialog trigger (SettingsDialog.cpp:899, :2315, :2328) are gated identically.
- `AdBlockClient::reload()` (`src/adblock/AdBlockClient.cpp:92-101`): cached-download ingestion is gated on the **new** backend being built (not yet published under `m_backendLock`) — correct and lock-free, exactly as commented. Starter list (:60-64) and user custom lists (:67-79) are **ungated**.

### 1.3 No user data or update state is lost

Verified in code and by re-run: the gate path writes no config key, deletes no file, and does not touch `filterListState`. My benchmark re-run confirms the downloaded easylist+easyprivacy pair (3.53 MB) remains on disk, byte-untouched, and the engine ingests neither. A Rust build resumes from them by contract. The new test `cachedDownloadsRespectBackendCapability()` additionally asserts non-deletion and the both-sides ingestion contract.

### 1.4 The user warning is truthful and honest (no implied EasyList)

- Manager-level (`FilterListManager.cpp:267-270`): a plain, accurate English status string.
- Dialog-level (`SettingsDialog.cpp:142-163`): one `QMessageBox::warning` per dialog session (`m_remoteListsNoticeShown`), fired only when a **non-cache-capable** backend reports `updateFinished(0,0)` with a non-empty warning list. Text: "Remote filter lists are inactive: this build uses the built-in ad-block engine…" — accurate; it does not claim downloads happened. Uses the same feedback pattern as Safe Browsing (`SettingsDialog.cpp:115-127`).
- Freeze compliance: the only user-visible addition is this notice, which the task explicitly allows. No layout/style/spacing changes (verified in the diff: 27 lines in the ctor + a 4-line member).

**Notes (all minor, none blocking):**
1. The notice is *demand-driven*: it appears only after an update attempt while the dialog is open (button click or list edit), not proactively at dialog open. Acceptable under "existing notification mechanism", but a user who never triggers an update in Settings sees nothing.
2. The notice also fires for a BuiltIn user with **zero** remote URLs configured (the gate is capability-based, not config-based). Slight over-warn; the text remains true.
3. The two new `tr()` strings were not added to the `.ts` catalogs (`translations/` untouched — visible in the diff), so the notice is English under the Arabic/French UIs. The freeze rules permit the new string; the untranslated state should be resolved in the next l10n pass.
4. On BuiltIn builds the six download tests now `QSKIP` (see §4) — by design the download pipeline has **no active regression coverage in this environment**; it is exercised only on Rust builds. Disclosed in the report; acceptable, but Rust CI must actually run them.

### 1.5 Independent performance evidence

| Metric | Audit before | Fix report | This review (re-run) |
|---|---|---|---|
| `decide()` mean, lists-on-disk state | 127,425 µs | 57.9 µs | **57.8 µs** (p50 62.0 / p95 73.1 / p99 81.9; 593/3000 blocked) |
| `reload()` with lists on disk | ~9,779 ms / 103,622 rules | 3 ms / 94 rules | **4 ms / 94 rules (83+11)** |
| Downloaded files after gate | — | untouched | **2 files, 3.53 MB, untouched** |

Startup, RSS and storm numbers were **not re-measured** here; they are consistent with the mechanism (nothing is ingested, so parse cost and rule memory vanish by construction) and with the committed logs, but they remain the implementer's measurements, not mine.

---

## 2. MEM-01 — PageTranslator callback lifetime — **PASS**

### 2.1 Complete callback inventory (the whole class, not just the three fixed paths)

`src/engine/PageTranslator.cpp`, every asynchronous callback in the file:

| # | Site | Capture | Verdict |
|---|---|---|---|
| 1 | Batch reply (`service->translate`, :255-326) | `QPointer<PageTranslator> guard` by value; check `guard.data()`; operate via `self` | **Guarded (fix)** |
| 2 | Per-segment fallback (:302-320, up to `kBatchItems`=40 in flight) | `[guard, nodeIndex]`; `segSelf` check | **Guarded (fix)** |
| 3 | Title reply (`translateTitle`, :356-371) | `[guard]`; `self` check | **Guarded (fix)** |
| 4 | Aligned-apply nested `runJavaScript` (:287-293) | raw `[self]` (validated a moment earlier) | Safe — page-scoped (see 2.3) |
| 5 | Collector `runJavaScript` (`collectAndTranslate`, :195-226) | raw `[this]` | Safe — page-scoped |
| 6 | `restore()` `runJavaScript` (:391-401) | raw `[this]` | Safe — page-scoped |
| 7 | `maybeOfferAfterLoad()` `runJavaScript` (:417-430) | raw `[this]` | Safe — page-scoped |
| 8 | `applySegment()` apply script (:340-341) and title-apply (:367-368) | stateless `[]` | Trivially safe |

There are **no** `connect()` calls, no timers, and no other capture sites in the class (verified by full-file read). All three *network* callbacks — the only ones whose delivery can outlive the translator, because `TranslationService::translate` connects `QNetworkReply::finished` to the **app-lifetime service** and stores the caller's callback by value (`TranslationService.cpp:250-251`) — are now guarded. The guard mechanics are correct for the single-threaded (GUI) delivery path: QPointer nulled on destruction, check-then-use with no re-entrant deletion inside the callback bodies (`fail()`/`setState()` emit signals whose receivers do not delete the translator or the page).

### 2.2 Why the page-scoped raw captures (#4-#7) are not holes

The safety argument is the ownership invariant: the translator is constructed **as a QObject child of the page** (`src/app/WebPage.cpp:124`: `new PageTranslator(this, …, this)`), and there is **no explicit deletion anywhere** (swept `WebPage.cpp` — zero `delete`/`deleteLater` sites; the only other call sites are `maybeOfferAfterLoad()` :359 and `reset()` :801-802). Therefore the translator dies only during the page's own destruction, at which point QtWebEngine drops pending `runJavaScript` callbacks without invoking them — the audit §3 documented this and the fix records it in comments at :284-286 and in the header (:51-56). The `WebPage* → QWebEnginePage*` widening does not change dispatch: `runJavaScript`/`url`/`profile` are non-virtual Qt API and `WebPage` hides none of them (verified `src/app/WebPage.h` — no redeclaration; `WebPage.cpp` unchanged, not in the diff).

**Residual risk (record, do not act):** this invariant is now load-bearing. Any future change that deletes/recreates a page's translator independently (e.g., a re-translate refactor) would turn sites #4-#7 into use-after-frees that the current tests do **not** catch (the tests deliberately delete the translator while no JS callback is outstanding). The header comment now documents the contract — future reviewers should keep it that way.

### 2.3 Constructor widening — legitimate and minimal

`PageTranslator.h:57`/`:112` (`QWebEnginePage*` instead of `WebPage*`) is the minimal enabler without which no test could ever instantiate a translator (`WebPage` is linked only into the executable). Production wiring compiles unchanged (implicit upcast; `WebPage.cpp:124` untouched). Translation behavior, batch sizes, request ordering, RTL handling and user-visible strings are unchanged — pinned by the new `normalTranslationStillWorks()` test, which asserts the live DOM carries `Alpha segment.-T` / `Original Title-T`, exactly 2 requests, `State::Translated`, detection `en`, and metadata-only history on a regular profile.

### 2.4 Test quality and independent sensitivity proof

New tests (all against a **real headless WebEngine page**, mock LibreTranslate with held replies / single-blob forcing / request counting):

1. `translatorDestroyedDuringBatch` — batch reply held → `delete translator` → reply completed → must survive.
2. `translatorDestroyedDuringFallback` — blob answer forces 3 concurrent single-segment requests **plus** the title request; all 4 outstanding at deletion.
3. `translatorDestroyedDuringTitle` — the **page** destroyed (full production teardown; translator dies as QObject child) with the title reply pending.
4. `normalTranslationStillWorks` — behavior-preservation guard (above).

**Sensitivity — independently reproduced by this review** (not taken from the report): a `/tmp` worktree of `checkpoint/pre-p0-fixes` with *only* the constructor widened (all guards reverted to raw `this`) + the new tests, built ASan+UBSan, aborts:

```
ERROR: AddressSanitizer: heap-use-after-free ... READ of size 8
    #0 ... operator() src/engine/PageTranslator.cpp:250      ← the old unguarded
                                                              `if (m_state != State::Translating)`
    ... TestTranslation::translatorDestroyedDuringBatch()
```

i.e. the tests genuinely fail on the defective code and pass on the fixed code (22/22 Release **and** 22/22 ASan in this review's own runs).

**Caveat (must be understood by CI owners):** without ASan, the three lifetime tests are "did not crash" assertions over freed memory — a plain-Release UAF may pass silently. Their detection power lives in the **ASan variant of the suite**; that variant must remain a standing CI job (the report ran it; this review re-ran it; keep it).

### 2.5 In-flight requests after destruction

Late delivery is a guarded no-op; requests are not aborted (would need a per-caller reply registry). The reply is `deleteLater()`d inside the service-owned lambda in every case (`TranslationService.cpp:250-251`), so no leak; requests are bounded by the 30 s transfer timeout (`TranslationService.cpp:22` `kRequestTimeout = 30s`, applied at :42 — claim verified). Deliberate, disclosed scope decision; no user-visible effect. Agreed.

---

## 3. SEC-01 — early privacy flags QSettings order — **PASS** (with one coverage note)

### 3.1 The fix is exactly the audit's prescription

`src/app/main.cpp:37-48`: `setOrganizationName("NOR")` + `setApplicationName("nor-browser")` now run **before** `applyEarlyChromiumPrivacyFlags()`; the two old setter lines after `QApplication` are removed (moved, not duplicated); `setApplicationDisplayName`/`setApplicationVersion` stay post-`QApplication` (they don't affect settings resolution). Scheme registration stays first; **nothing else moved**. Both setters are static and legal pre-`QApplication`.

### 3.2 Mechanism and order verified end to end

- `ChromiumFlags::applyEarlyPrivacyEnvironment()` default-constructs `QSettings` (`ChromiumFlags.cpp:154`) and resolves `QStandardPaths::AppConfigLocation` for the fontconfig profile (:173-174) — both derive their paths from org/app names; the five keys and shipped defaults (`webrtc=true`, others false) verified in `readPolicy` (:41-50).
- The only code running before the setters is `NewTabSchemeHandler::registerNorScheme()` (`NewTabSchemeHandler.cpp:253-264`) — pure scheme registration, **zero QSettings usage** (verified). So the first settings access in the process is now, provably, the canonical `NOR/nor-browser.conf` read.
- Side-effect audit: X11 session-management app id derives from the program path, not `applicationName()`; WebEngine's own storage was already resolved after the (old, post-QApplication) setters and resolves to the same canonical values now — no behavior delta beyond the intended one. Default values are unchanged; no settings-UI change (verified: `src/ui/SettingsDialog.*` diff contains only the NAV-01 notice).

**Independent end-to-end proof (twice):**
1. Seeded scratch config `NOR/nor-browser.conf` with `privacy/disableWebgl2=true`, launched the real `build/nor-browser`, read `/proc/<pid>/environ` of two spawned `QtWebEngineProcess` children: **both** carry `QTWEBENGINE_CHROMIUM_FLAGS=--webrtc-ip-handling-policy=default_public_interface_only --disable-webgl2` — the user setting now reaches Chromium.
2. `--smoke-webgl2` mode with the runner's exact environment: `SMOKE webgl2/webgl1-still-enabled PASS (WebGL 1.0 …)` — `SMOKE RESULT pass=2 fail=0` (WebGL 1 kept, WebGL 2 gone).

### 3.3 Test review — real, but it pins the mechanism, not the order

`earlyPrivacyUsesCanonicalSettingsFile()` (`tests/tst_chromiumflags.cpp:207-339`) is a strong *mechanism* test — it executes the real `applyEarlyPrivacyEnvironment()` under an `EnvGuard` (all four env vars saved/restored), seeds all five keys through a default-constructed `QSettings`, **asserts the canonical path** (`…/NOR/nor-browser.conf`), verifies every seeded value honored, the Webrtc flag absent when turned off, `--disable-webgl2`/`--disable-gpu` exported, `TZ=UTC`, fontconfig profile in the same canonical location, and (Phase B) byte-exact shipped defaults for an absent file. It also closes audit CODE-06. It passed 14/14 in this review's own run.

**The gap (NEEDS ATTENTION for the next phase, not for this fix):** the test sets org/app names *itself* before invoking the function. It would still pass if `main.cpp` regressed to the old order — nothing in the automated suite executes `main()`'s ordering. Today the order is pinned only by the manual E2E check and by `--smoke-webgl2`. **Recommendation:** a follow-up test that spawns the real binary with a seeded scratch config and asserts the child `QtWebEngineProcess` env (or makes `--smoke-webgl2` a required CI mode). This is a coverage gap, not a defect in the fix.

---

## 4. Test suite honesty audit ("can anything pass despite its bug?")

| Test | Detects the defect it targets? | Analysis |
|---|---|---|
| `builtInUpdateNowDoesNotFetch` | **Yes, deterministically** | If the `updateNow()` gate were removed, the configured loopback URL would hit the counting `QTcpServer` → `hits != 0` → fail; also asserts (0,0), non-empty warnings, zero `.txt` writes, and `updateAll()` equally silent. Not ASan-dependent. Minor: it asserts *a* warning exists, not the warning's text. |
| `starterListStillBlocks` | Guards the opposite failure (over-gating) | Starter list must load (94 rules) and block `doubleclick.net` while benign passes; runs on **both** backends. Would fail if a future "fix" also gated the starter list. |
| `cachedDownloadsRespectBackendCapability` | **Yes, both contracts** | Planted download must not be ingested by BuiltIn (`QCOMPARE(decide(...), cacheCapable)` — fails if the `reload()` gate is removed), custom list must block on every backend, planted file must survive (non-deletion). |
| 6 download tests + 2 engine-cache tests | Now `QSKIP` on BuiltIn | The *behavior they assert* no longer exists on BuiltIn by design. No assertion deleted, no test deleted; the skip uses the *pre-existing* probe pattern (`tst_filterlists.cpp:432-439`, :482-489 already did exactly this for the engine cache). Honest, with named skip reasons. Consequence: the download pipeline has no active coverage in this container — Rust CI must run them. |
| `translatorDestroyedDuringBatch/Fallback/Title` | **Yes under ASan; luck-based in plain Release** | Sensitivity independently reproduced (see §2.4). Without ASan they are "no crash" assertions — the suite's protection comes from the ASan variant. |
| `normalTranslationStillWorks` | Behavior-preservation guard | Asserts real DOM text, title, state, request count, metadata-only history — would catch accidental behavior changes from the MEM-01 work. |
| `earlyPrivacyUsesCanonicalSettingsFile` | Yes for the mechanism; **no for main.cpp order** | See §3.3 — the one real coverage gap found. |

No test asserts on a mocked-out production path for the three fixes; NAV-01/SEC-01 tests drive the real `FilterListManager`/`AdBlockClient`/`ChromiumFlags` production code, MEM-01 tests drive a real WebEngine page and the real `TranslationService` network path.

---

## 5. Independent finding (recorded, not fixed): SelectionTranslationPopup

**Same defect class as MEM-01, outside the P0 scope (the audit's MEM-01 named only PageTranslator), confirmed by this review at exact locations:**

- `src/ui/SelectionTranslationPopup.cpp:139-140` — `m_service->translate({ m_text }, …, [this, targetCode](…))` captures **raw `this`** in a `TranslationService::translate` callback. The first statement, `if (!isVisible()) return;` (:144), is itself a read of freed memory once the popup is gone — exactly the `m_state` pattern MEM-01 fixed.
- `src/app/BrowserWindow.cpp:64` — `setAttribute(Qt::WA_DeleteOnClose)` on `BrowserWindow`; `:1182` — the popup is created as the window's child (`new SelectionTranslationPopup(m_app->translations(), this)`). Closing a window (including via last-tab close) while a selection-translation reply is in flight destroys the popup; the app-lifetime service then delivers the callback into freed memory.
- Sweep result: the **only** remaining raw-`this` caller of `TranslationService::translate()` in `src` (the other two sites are now guarded). Already disclosed in `P0_FIX_REPORT.md` §7.5; this review confirms it independently and raises no fix (per instruction).
- Recommendation for the next phase: the same QPointer guard pattern; crash window is realistic (slow endpoint + window close). Class: P1-lifecycle, same as MEM-01.

---

## 6. Rust backend — NOT verified (per instruction, and honestly so)

- `which cargo rustc` → absent in this container; no Rust build, run, or measurement exists. `docs/P0_FIX_REPORT.md` §5 discloses this and marks the path PENDING; this review treats it the same: **nothing Rust-side is verified.**
- What *is* true without Cargo: the gate is contract-keyed (`supportsEngineCache() == true` for Rust), so remote downloads and cached-list ingestion remain enabled **by construction**; the download/engine-cache tests un-skip and the `tst_rustengine` assertions become runnable once the pinned toolchain exists. Required follow-up on a Rust machine stays as written in the report §5.

---

## 7. Unintended / out-of-scope changes

### 7.1 Source scope — clean

The source change set is **exactly** the 12 files listed in §0 — the 7 src + 4 tests/CMake files demanded by the three P0 fixes, plus the two docs. No drive-by refactors, no formatting churn, no UI/style/layout edits (the `SettingsDialog` change is the one allowed NAV-01 notice), no changes to `translations/`, `resources/`, `scripts/` inside the project, no protected-invariant (SEC-03) files touched (`WebPage.cpp`, `RequestInterceptor.cpp`, `BlockedPageHandler.cpp` all absent from the diff).

### 7.2 Commit hygiene — **needs a decision** (the main housekeeping finding)

The two commits (`6dbdd14`, `329a4e8`, subjects = bare UUIDs) additionally contain, at the sandbox repo root:

- `build/` — **1,912 files** (Release build tree: binaries, ninja files, 41 MB `perf-data`, smoke screenshots, WebEngine scratch profiles containing Cookies/History/Local-Storage WALs, testserver/xvfb logs)
- `build-asan/` — **658 files**, including the **107 MB** ASan `nor-browser` binary
- `build-build.log`, `build-ctest.log`, `tool-results/*` (14 tool log files)

These are *outside* the project directory, so the project's `.gitignore` (`work/N-R-Browser-main/.gitignore:2` covers `build/` there only) never applied. Consequences: `.git` is now **763 MB**; browser-profile-shaped data sits in history. All commits are local (no remote), so nothing leaked anywhere, but this review recommends: before the branch is shared/archived, either (a) a cleanup commit removing `build/`, `build-asan/`, the root logs and `tool-results/` from tracking plus a root `.gitignore`, or (b) an explicit decision to keep them — recorded either way. **No history rewrite was performed or is proposed unilaterally.**

### 7.3 Audit document annotations — findings intact

`git diff 6dbdd14..329a4e8 -- docs/PERFORMANCE_AUDIT.md` = exactly **2 hunks**: one status header line, and the §11 P0 table gaining a *Status* column ("FIXED 2026-12-12 — …", each with a pointer to `P0_FIX_REPORT.md`). The findings' own columns, all P1/P2/P3 rows, §9 invariants and the protected-invariant list are **unchanged** — spot-checked CPU-01/02, RAM-01, MEM-02, MEM-03, CODE-01/06, SEC-02/03. Nothing was silently dropped or re-worded.

### 7.4 Factual inaccuracies found in `docs/P0_FIX_REPORT.md` (minor; none affects the fixes)

1. **§9 last line:** "All changes are present in the working tree (uncommitted) for review" — **false at review time**: the changes are committed (`329a4e8`) and the tree is clean. (This also matches the review request's own "uncommitted changes" premise — corrected here.)
2. **§6:** the ASan `tst_safebrowsing` abort is attributed to the existing test `hostMatchingHasNoFalsePositives`; the committed ASan log (`build-asan/Testing/Temporary/LastTest.log:258`) shows the trigger is `hostMatchingSubdomainWalk()` (`tst_safebrowsing.cpp:307`). Same defect (MEM-02, `DomainSet.cpp:132`), wrong test name.
3. **Line 6:** "Original HEAD: `6dbdd14` (parent of the audit baseline `4852c49` …)" — the parenthetical inverts the relationship (`4852c49` is the parent of `6dbdd14`). The substantive claim — no source difference between the two — was verified **true**.

Claims spot-checked and found accurate: "30 s transfer timeout" (`TranslationService.cpp:22`), "94 rules (83 block + 11 exception)", binary size 4,075,360 B (root `build/nor-browser`, verified on disk), Release ctest 12/12 and ASan 11/12 (committed logs), cosmetic-filtering BuiltIn failure being a real capability boundary (`BuiltInAdblockBackend.h:27`, `supportsCosmeticFiltering() == false`).

---

## 8. Remaining risks (consolidated)

1. **Rust path unverified** — gate correctness on Rust builds rests on the capability contract plus the (currently skipped) download tests; must be closed on a machine with the pinned Rust toolchain (report §5 list).
2. **SEC-01 ordering regression is not caught by ctest** — only by the E2E check / `--smoke-webgl2`; add a spawned-binary test or make the mode mandatory in CI (§3.3).
3. **MEM-01 lifetime tests are ASan-dependent** — plain-Release runs of "no crash" tests can pass over a live UAF; the ASan suite variant must remain a standing job (§2.4).
4. **PageTranslator page-scoped raw captures ride on the child-of-page invariant** — safe today (no independent deletion exists), but a future refactor must respect the documented contract (§2.2); sites :195, :287, :391, :417.
5. **SelectionTranslationPopup UAF** (§5) — real, unfixed by scope decision; next-phase QPointer guard recommended.
6. **NAV-01 notice untranslated** in ar/fr UIs (new `tr()` strings, no `.ts` update); over-warns (harmlessly) when zero remote lists are configured; demand-driven (only after an update attempt in an open dialog).
7. **Repo hygiene** — ~2,584 build/log/profile files inside the two local commits; 763 MB `.git`; cleanup decision needed before sharing (§7.2). Commit subjects are bare UUIDs.
8. Pre-existing, explicitly out-of-scope items remain open exactly as the audit records them: MEM-02 (the one ASan suite failure), CPU-01/02, RAM-01, MEM-03 notes, SEC-02, etc. — none was touched, per instruction.

---

## 9. Recommendation

**Are the P0 changes ready for commit?**

- **The source changes: yes — READY.** All three fixes are correct, minimal, in-scope, and independently verified by this review (unit tests re-run, ASan clean, defect-sensitivity reproduced, E2E and benchmark reproduced). The regression tests are real and bite; the UI freeze was respected (single allowed notice); the capability contract is the genuine pre-existing one; user data and update state survive the NAV-01 gate; no audit finding was deleted or weakened.
- **The current commit `329a4e8` as it stands: approve the *content of the 12 in-scope files*, but decide on the artifact sweep before treating the commit as final** (build trees, 107 MB binary, profile data, root logs — §7.2), and correct the three minor report inaccuracies (§7.4). Since there is no remote and the checkpoint refs are intact, a cleanup is a safe, purely local decision — this review deliberately performed no history modification.

Suggested immediate follow-ups (next phase, none started here): Rust-toolchain verification pass (report §5), a spawned-binary ordering test for SEC-01, the `SelectionTranslationPopup` QPointer guard, and the l10n pass for the NAV-01 notice.

---

*Evidence appendix — commands re-executed by this review (all against the committed trees, sandboxed XDG/HOME in `/tmp`): direct test-binary runs (Release + ASan), `git worktree` sensitivity experiment at `checkpoint/pre-p0-fixes` (worktree removed afterwards), `scripts/bench_nav01_app` on a `/tmp` copy of `build/perf-data`, real-binary `/proc/<pid>/environ` capture, `--smoke-webgl2` under a direct `Xvfb :99` display, and source re-derivation of every cited file:line. Working tree confirmed clean before and after (`git status --short` = 0 entries).*
