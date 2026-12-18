# NØR Browser — Architecture

This document describes the architecture of NØR Browser after the v1.2
modularization: the module and dependency rules, the ownership and
threading models, and the testing architecture. A full audit of the
pre-refactoring state (v1.2 as shipped) is included as Appendix A,
together with the measured baselines that guarded the migration against
regressions.

Per-module responsibilities and public interfaces are listed in
`docs/MODULES.md`; the exact dependency edges are in
`docs/DEPENDENCIES.md`; build instructions in `docs/BUILD.md`.

---

## 1. Overview

NØR Browser is a Qt 6.8 Widgets application on top of Qt WebEngine
(Chromium), with an optional Rust ad-blocking engine
(`brave/adblock-rust` 0.13.5) behind a C ABI, and a zero-dependency
built-in C++ engine as fallback. C++17, GPL-3.0-or-later, Linux and
Windows builds.

**Visual identity.** The whole product shares one design system —
"Modern Premium", specified in `docs/DESIGN.md`: design tokens in
`Theme` drive both the chrome QSS template and the New Tab page
palette, the tab strip paints its own "vector tab" visuals
(`TabStrip::paintEvent`), and the brand mark (the *Vector N*) ships as
`resources/icons/app.svg` + `wordmark.svg` with packaging rasters.

The codebase is organized as a **layered architecture of CMake static
libraries** plus one thin executable target. Modules may only depend
downwards; the dependency graph is acyclic and is enforced by the CMake
target graph (there is no runtime coupling that is not expressed at
build time).

```
                        ┌─────────────────────────────────────┐
                        │   nor-browser  (executable)         │
                        │   src/app                           │
                        │   composition: window, pages, tabs, │
                        │   address bar, find bar, smoke E2E  │
                        └───────────┬─────────────────────────┘
                                    │
              ┌─────────────────────┼─────────────────────┐
              ▼                     ▼                     ▼
      ┌───────────────┐   ┌───────────────┐   ┌───────────────┐
      │  nor-engine   │   │    nor-ui     │   │  nor-privacy  │
      │  src/engine   │   │   src/ui      │   │  src/privacy  │
      │  profiles,    │   │ theme, icons, │   │ fingerprint   │
      │  translator,  │   │ dialogs,      │   │ shield, url   │
      │  nor://newtab │   │ suggestions   │   │ interceptor   │
      └───┬───────┬───┘   └───┬───────┬───┘   └────┬──────────┘
          │       │           │       │              │
          ▼       └─────┐     │       └──────┐       ▼
   ┌────────────┐  ┌─────┴──────┐  ┌─────────┴──┐ ┌────────────┐
   │nor-downloads│  │ nor-adblock│  │  nor-data  │ │ nor-adblock│
   │src/downloads│  │src/adblock │  │ src/data   │ │            │
   │WebEngine    │  │(see above) │  │ history,   │ │            │
   │downloads    │  └────────────┘  │ bookmarks, │ │            │
   └──────┬──────┘                  │ topsites,  │ │            │
          │                         │ favicons   │ │            │
          │                         └─────┬──────┘ │            │
          ▼                               ▼        ▼            ▼
        ┌──────────────────────────────────────────────────────┐
        │                    nor-core  (src/core)               │
        │  paths, config, language, search engines, translation │
        │  service, backgrounds, Chromium flags                 │
        └──────────────────────────────────────────────────────┘
```

(Exact edges are listed in `docs/DEPENDENCIES.md`.)

---

## 2. Modules

Each module is one directory under `src/` and one CMake static library
(or the executable). All headers are included **module-qualified** —
`#include <core/AppConfig.h>`, `#include <adblock/AdBlockClient.h>` —
so the include itself documents which module is being used; only `src/`
is on the include path.

| Module | Directory | CMake target | Responsibility | Key classes |
|---|---|---|---|---|
| Application Core | `src/core` | `nor-core` | Foundation services with no engine/UI coupling: typed settings facade, filesystem paths, UI language, search engines, LibreTranslate client, new-tab backgrounds, early Chromium flag policy | `AppConfig`, `Paths`, `LanguageManager`, `SearchEngines`, `TranslationService`, `BackgroundStore`, `ChromiumFlags` |
| Database / Storage | `src/data` | `nor-data` | SQLite-backed local stores (the “database” layer) | `HistoryStore`, `BookmarkStore`, `TopSitesStore`, `FaviconStore` |
| Ad Blocking | `src/adblock` | `nor-adblock` | The complete ad-blocking domain: backend abstraction, built-in C++ engine, Rust FFI wrapper, list management/downloads, engine cache. **The only module that touches the Rust C ABI.** | `AdblockBackend`, `AdBlockClient`, `RustAdblockBackend`, `BuiltInAdblockBackend`, `FilterRule`, `PrivacyFilter`, `FilterListManager` |
| Safe Browsing | `src/safebrowsing` | `nor-safebrowsing` | Website-category blocking domain: compact immutable domain→category index, IDN-safe normalization and subdomain-safe matching, SQLite category database with async HTTPS list updates and worker-thread index builds, thread-safe policy/decision facade. No WebEngine dependency (headlessly testable). | `DomainSet`, `DomainCategoryMatcher`, `DomainListManager`, `SafeBrowsingEngine` |
| Privacy & Security | `src/privacy` | `nor-privacy` | WebEngine-coupled privacy enforcement: request interception (DNT/GPC/Data-Saver/engine calls) and fingerprint shielding scripts | `RequestInterceptor`, `FingerprintShield` |
| Downloads | `src/downloads` | `nor-downloads` | WebEngine download lifecycle: progress, unique names, open-after-download | `DownloadManager` |
| UI Components & Themes | `src/ui` | `nor-ui` | All engine-independent widgets and services: design tokens/theme, translucency, icon provider, dialogs, translation bar, address-bar suggestions. **No dependency on the window/page layer.** | `Theme`, `Translucency`, `IconProvider`, `SettingsDialog`, `HistoryDialog`, `BookmarksDialog`, `DownloadsDialog`, `ClearDataDialog`, `TranslationBar`, `SelectionTranslationPopup`, `AddressBarSuggestions` |
| Browser Engine | `src/engine` | `nor-engine` | WebEngine glue below the window: profile ownership/hardening, the `nor://` scheme handler (New Tab + the Safe Browsing `nor://blocked` interstitial), full-page translation | `ProfileManager`, `NewTabSchemeHandler`, `BlockedPageHandler`, `PageTranslator` |
| Application (chrome) | `src/app` | `nor-browser` (exe) | Composition root and browser chrome: application orchestration, main window, pages, views, tab management, navigation (address bar, find bar), the `--smoke*` E2E harness | `BrowserApplication`, `BrowserWindow`, `WebPage`, `WebView`, `TabWidget`, `AddressBar`, `FindBar` |

Conceptual domains from the feature list map onto this structure as
follows (documented in `docs/MODULES.md` in detail):

- **Tab Management, Navigation** — `src/app` (`TabWidget`, `AddressBar`,
  `FindBar`, `WebPage` routing). They are inseparable from the window
  composition (they talk to `BrowserWindow` directly); they sit in the
  executable and are covered by the E2E smoke suite.
- **Profile Management** — `src/engine/ProfileManager`.
- **Translation** — `src/core/TranslationService` (network client,
  testable headlessly) + `src/engine/PageTranslator` (page orchestration)
  + `src/ui/TranslationBar`, `src/ui/SelectionTranslationPopup` (chrome).
- **Permissions** — storage in `AppConfig` (per-origin key/value),
  WebEngine prompt policy in `WebPage` (app layer), editor UI in
  `SettingsDialog`. No separate permissions service exists; adding one
  was rejected as an unnecessary abstraction.
- **Settings & Configuration** — `src/core/AppConfig` (typed QSettings
  facade, single owner of persistence).
- **Database** — the SQLite stores of `src/data` (Qt SQL, WAL mode).
- **Networking** — Qt Network (`QNetworkAccessManager`) used by
  `TranslationService` and `FilterListManager`, always asynchronously on
  the GUI thread; there is no custom networking layer.

---

## 3. Dependency rules

1. **Downward only.** The target graph in §1 is acyclic. A module may
   only link modules below it. `nor-core` and `nor-data` depend on Qt
   modules only.
2. **The executable is the composition root.** `src/app` builds
   `BrowserApplication`, which constructs every service (dependency
   injection at the composition root) and wires signals. No service
   knows how to reach “the application”.
3. **UI never reaches the window/application layer.** Dialogs receive
   the services they need through `UiContext` (a plain aggregate of
   service pointers, `src/ui/UiContext.h`) — constructor injection, not
   service location. Engine-level operations requested from UI (clear
   cookies/cache/visited links) are expressed as **signals** that the
   window connects to `ProfileManager` (inversion of control).
4. **The Rust FFI is sealed inside `nor-adblock`.** Only
   `RustAdblockBackend.{h,cpp}` include `adblock-sys/include/nor_adblock.h`;
   the include directory and the `NOR_HAVE_RUST_ADBLOCK` compile
   definition are PRIVATE to the library. Consumers see only
   `AdblockBackend`/`AdBlockClient`.
5. **WebEngine headers stop at `src/privacy`, `src/engine`,
   `src/downloads` and `src/app`.** `nor-core`, `nor-data`, `nor-adblock`
   and `nor-ui` compile and link **without Qt WebEngine**, which keeps
   their unit tests headless and their rebuild blast radius small.
   (`nor-ui` links `nor-downloads`, which needs WebEngine types only in
   its .cpp; the dialog sees `DownloadManager`’s Qt-level API.)
6. **No global mutable state.** Singletons were removed in favor of
   explicitly owned instances (see §5). Remaining process-wide state is
   read-only (e.g. `ChromiumFlags::appliedPolicy()` — a snapshot taken
   at process start — and the QSS theme applied by `Theme::apply()` to
   the running `QApplication`, both documented).
7. **Ownership and lifetimes** follow the WebEngine-safe order (windows
   → profiles → services); see §5.

---

## 4. Threading model

- **GUI thread** owns every QObject service; all UI and service code is
  synchronous there.
- **Qt WebEngine IO thread** calls
  `RequestInterceptor::interceptRequest()` and (through the interceptor)
  `AdBlockClient::decide()` and `SafeBrowsing::SafeBrowsingEngine::evaluate()`.
  These paths read **snapshotted policy**
  published under a mutex (`refreshConfigCache()` / `refreshPolicy()`),
  never `QSettings`. Statistics use dedicated mutexes; the backend
  pointer is swapped behind a `QReadWriteLock`.
- **Safe Browsing worker thread** (the codebase's first private worker
  `QThread`): every SQLite open/commit and every category-index build
  for `DomainListManager` runs there, reached only through queued
  calls; the finished immutable index crosses back as ONE refcounted
  `QSharedPointer` (single refcount group — the raw-pointer
  re-wrapping double-free trap is avoided by design). Downloads stay
  asynchronous on the GUI thread.
- **Network** is asynchronous (`QNetworkAccessManager`); replies are
  processed on the GUI thread.
- Nothing blocks the GUI thread. The one worker `QThread` is owned by
  `DomainListManager` and joined (quit + wait) in its destructor.

---

## 5. Ownership and object lifetimes

`BrowserApplication` is the single composition root and documents the
deletion order required for WebEngine safety:

1. all windows (which deletes all pages/views, including the
   translation bars and popups parented to them),
2. `ProfileManager` (which deletes profiles; interceptors and scheme
   handlers are QObject-children of their profile and die with it),
2b. the Safe Browsing services (`SafeBrowsingEngine` then
   `DomainListManager`): the engine's destructor persists pending
   statistics through `AppConfig`, so both must die while `AppConfig`
   is still alive — explicitly, before the QObject-children cascade
   below (which would free `AppConfig` first, registration order),
3. remaining services as plain QObject children of the application.

The private (off-the-record) profile is destroyed via `deleteLater()`
after the last private window closes. `WebPage`/`PageTranslator` hold
`QPointer`s to window/page to survive late signal delivery.

---

## 6. Testing architecture

Two complementary layers, both retained and extended by the
refactoring:

- **Unit/integration tests** (`tests/`, Qt Test + CTest): one target per
  domain, each linking **only the modules it needs** (this replaced the
  pre-refactoring scheme that recompiled the whole source set into
  every test binary — see Appendix A). They run with
  `QT_QPA_PLATFORM=offscreen`; WebEngine-dependent tests additionally
  disable the Chromium sandbox because containers lack user namespaces.
- **E2E smoke suite** (`tests/scripts/run_smoke_tests.sh`): starts the
  deterministic local test server and a virtual display and drives the
  real browser through the `--smoke*` modes (navigation, private
  browsing, language switching, downloads, cosmetic filtering, network
  blocking with real EasyList/EasyPrivacy, privacy hardening,
  fingerprint shield, TLS rejection, real HTTPS, Top Sites, WebGL2
  reduction, translation, chrome matrix, New Tab matrix, showcase, and
  — added with the v1.2 completion work — tab management, the
  JavaScript console contract, and restart persistence; v1.3 adds the
  Safe Browsing enforcement matrix). The
  implementation lives in `src/app/BrowserApplicationSmoke.cpp`.

Regression gates used during the refactoring (measured on the pristine
v1.2 baseline and re-verified after every phase; 2-core container,
gcc 14 / Qt 6.8.3 / Rust 1.99.1):

| Metric | v1.2 baseline | After modularization |
|---|---|---|
| Unit tests | 12/12 passed (6.8 s) | 12/12 passed (5.9 s) |
| E2E smoke suite | 13 modes, 95 checks, 0 failures | identical (95/95) |
| Clean build, whole tree (Rust engine + app + 12 test suites) | ≈ 7 m 55 s (2 m 10 s app + 5 m 44 s tests) | ≈ 2 m 54 s |
| Touch `src/core/AppConfig.cpp`, rebuild everything | the source recompiled into all 12 targets | 6 s (one compilation + re-archive + relinks) |

The tab-management, console-contract and restart-persistence modes were
added AFTER this measurement, as part of the v1.2 completion work; the
runner's daily matrix grew to 18 dispatched modes / 131 checks (the
real-HTTPS and showcase modes run ad hoc). All additions passed first
run on the modularized tree.

---

## 7. Design principles applied

- **SOLID where it pays, not everywhere.** The `AdblockBackend`
  strategy interface (LSP/DIP) was kept and formalized; constructor
  injection replaced service-location in UI; the
  composition-root-owns-everything rule replaced the would-be
  singletons. No interfaces were introduced for classes with a single
  implementation and no test seam.
- **Dependency injection at the composition root** — services are
  created in one place, passed explicitly, and are replaceable in tests
  (tests construct stores/services directly with temporary paths).
- **Business logic out of UI**: filter-list lifecycle, translation
  service, stores and the ad-block decision engine live below the
  widget layer and are testable without widgets.
- **Signals/slots for cross-layer commands** (UI → engine inversions),
  direct calls for queries.
- **Include hygiene**: forward declarations in headers wherever
  possible, module-qualified includes, `PUBLIC/PRIVATE` split on every
  `target_link_libraries`/`target_include_directories`.
- **Build performance**: per-module static libraries mean a change
  recompiles one object and relinks dependents, instead of recompiling
  the source into every test binary; WebEngine-heavy code is isolated
  in three targets; `AUTOMOC` runs per library.

---

# Appendix A — Pre-refactoring audit (v1.2 as shipped)

This is the analysis that produced the modular structure above. It is
kept as the rationale for the change.

## A.1 Build system

- **One monolithic executable target.** All 79 sources were compiled
  into `nor-browser` (root `CMakeLists.txt`); no libraries existed.
- **Every test binary recompiled the source set.** `nor_unit_test()`
  compiled `NOR_CORE_SOURCES` + `NOR_PRIVACY_SOURCES` (~40 translation
  units) into **each of 11 test targets** — ~440 duplicate compilations
  (measured: 5 m 44 s on top of the app build; a one-line change to any
  core file rebuilt all 12 targets).
- **Orphaned CMake file.** `src/core/CMakeLists.txt` defined a `NorCore`
  static library (“must NOT depend on QtWebEngine”) that was never
  referenced by the root — an unfinished modularization intent.
- **Flat include paths.** `src`, `src/core`, `src/browser`,
  `src/privacy`, `src/ui` were all on the include path and sources used
  bare `#include "Foo.h"`, making module boundaries invisible in code
  and open to name collisions.

## A.2 Layering violations (module-level, from the resolved include graph)

| Violation | Evidence | Consequence |
|---|---|---|
| `browser ↔ ui` cycle | browser→ui: 19 edges (windows/dialogs); ui→browser: 7 edges — dialogs included `BrowserApplication.h` (5×) and `ProfileManager.h` (2×) | No ui/engine layering; dialogs untestable without the app god-object; every dialog rebuild pulled application headers |
| `core → privacy` inversion | `FilterListManager.cpp` (core) included `AdBlockClient.h` and held `AdBlockClient&` | The “core has no ad-block knowledge” rule was impossible |
| WebEngine leaks into core | `DownloadManager.h/.cpp` (core) used `QWebEngineDownloadRequest` | Core could not be built/headless-tested without WebEngine |
| App-hub reach-through | `WebPage`, `PageTranslator` obtained services via `page->window()->app()->x()` (inline-accessor chains that only link by luck) | Hidden upward dependencies from would-be library code to app-layer types |

## A.3 Oversized files / mixed responsibilities

| File | Lines | Problem |
|---|---|---|
| `BrowserApplication.cpp` | 2961 | 89% of it (2642 lines) was `runSmoke*()` E2E harness — test code inside the production orchestrator class |
| `SettingsDialog.cpp` | 2743 | Settings Center for every domain (10 pages, 70+ widgets) in one translation unit |
| `BrowserWindow.cpp` | 1537 | Window + menus + toolbar + dialog hosting + translation plumbing (acceptable for a chrome class, but coupled to dialogs via `BrowserApplication*`) |
| `AppConfig.cpp` | 876 | Wide but cohesive (typed QSettings facade) — kept, documented |

## A.4 Coupling hot spots (include-weight)

`AppConfig.h` was included by 17 TUs (central settings facade —
acceptable, it is the persistence seam), `BrowserApplication.h` by 13
TUs (service-location hub — eliminated), `HistoryStore.h` by 11,
`AdBlockClient.h` by 9.

## A.5 Duplication and dead code

- No cross-file code duplication ≥ 6 normalized lines was found (token
  shingle scan) — the codebase is clean in that respect.
- `PrivacyFilter` (`src/core`, 515 lines incl. header) is compiled into
  every target but **referenced by no production code and no test** —
  dead but working code. Per the refactoring constraints it is retained
  (moved to `src/adblock`, documented in `docs/MODULES.md` as
  unreferenced, pending a maintainer decision).
- `NOR_PROFILE_SOURCES` in the root CMakeLists partially duplicated the
  browser/core source lists for `tst_profile`.

## A.6 What was already good (and preserved)

- Clean **Strategy pattern** over the ad-block engines with an explicit
  thread contract (`AdblockBackend`).
- **Rust FFI properly isolated**: a hand-written, documented C ABI
  (`adblock-sys/include/nor_adblock.h`, MPL-2.0 crate) consumed by
  exactly two files; engine handles opaque behind `void*` +
  `QReadWriteLock`.
- Disciplined **thread-safety snapshots** (IO-thread vs GUI-thread
  policy caching) in `AdBlockClient`, `RequestInterceptor`,
  `ProfileManager`.
- Strong **ownership documentation** (`ProfileManager` lifetime
  contract, WebEngine-safe teardown order).
- No global mutable state apart from documented, read-only or
  startup-only constructs.
- 12 headless unit tests + a 19-mode E2E smoke suite with a
  deterministic local server — an unusually strong regression net.

## A.7 Threading audit

GUI thread + WebEngine IO thread + async Qt Network; no worker threads;
no blocking waits on the GUI thread. Preserved unchanged.

---

*SPDX-License-Identifier: GPL-3.0-or-later · SPDX-FileCopyrightText: 2026
The NØR Browser authors*
