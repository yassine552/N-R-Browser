# NØR Browser — Module Reference

One directory under `src/` per module, one CMake target per module.
Headers are always included module-qualified from the repository root
(`#include <core/AppConfig.h>`); only `src/` is on the include path, so a
bare `#include "AppConfig.h"` does not compile — the module boundary is
visible in every include statement.

The dependency graph and the rules it enforces are documented in
`docs/DEPENDENCIES.md`; the reasoning behind the structure is in
`docs/ARCHITECTURE.md`.

| Module | Target | Type | Depends on (project) | Qt |
|---|---|---|---|---|
| [core](#nor-core--srccore) | `nor-core` | static | — | Core, Gui, Network¹, Widgets¹ |
| [data](#nor-data--srcdata) | `nor-data` | static | — | Core, Gui, Sql¹ |
| [adblock](#nor-adblock--srcadblock) | `nor-adblock` | static | core | Core, Network¹, **Rust FFI¹** |
| [safebrowsing](#nor-safebrowsing--srcsafebrowsing) | `nor-safebrowsing` | static | core | Core, Sql¹, Network¹ |
| [privacy](#nor-privacy--srcprivacy) | `nor-privacy` | static | core, adblock, safebrowsing | Core, WebEngineCore |
| [downloads](#nor-downloads--srcdownloads) | `nor-downloads` | static | core | Core, Gui, WebEngineCore¹, Widgets¹ |
| [ui](#nor-ui--srcui) | `nor-ui` | static | core, data, adblock, downloads, safebrowsing | Core, Gui, Widgets, Svg |
| [engine](#nor-engine--srcengine) | `nor-engine` | static | core, data, adblock, downloads, ui, safebrowsing | Core, WebEngineCore, Widgets¹ |
| [app](#nor-app--srcapp) | `nor-browser` | executable | all of the above | Widgets, WebEngineWidgets, Sql, Network, Svg, Test |

¹ *private dependency: used by .cpp files only; the public headers of the
module do not require it.*

---

## nor-core — `src/core`

Foundation services. No WebEngine, no widgets in headers, no ad-block
knowledge, no storage. Everything here is testable headlessly.

| Class | Responsibility | Notes |
|---|---|---|
| `AppConfig` | Typed facade over QSettings — **the** single owner of persisted preferences (language, privacy hardening toggles, fingerprinting options, search engines JSON, permissions, New-Tab customization, toolbar, translation). Emits `changed()` and `newTabCustomizationChanged()`. | Test constructor takes an explicit INI path. Wide by design: it is the persistence seam, not a domain class. |
| `Paths` | Filesystem layout (cache, data, filter lists, favicons, backgrounds), site-storage wipe bookkeeping | namespace of free functions |
| `ChromiumFlags` | Chromium switches that must be decided **before** WebEngine starts (WebRTC IP policy, WebGL2 removal, software rendering, UTC TZ, fontconfig profile); `appliedPolicy()` returns the process-start snapshot | namespace; reads the ini directly at startup (before AppConfig exists) |
| `LanguageManager` | UI language registry (en/ar/fr), QTranslator loading/swap, RTL layout application | ctor-injected `AppConfig&` |
| `SearchEngines` | Engine list (JSON in settings), default engine, URL-template expansion | |
| `TranslationService` | LibreTranslate-compatible client (async, GUI thread; loopback-only plain HTTP) + history | never sends anything without an endpoint |
| `BackgroundStore` | Bundled/imported new-tab backgrounds, luminance stats | |

## nor-data — `src/data`

The database layer: four SQLite stores (Qt SQL, WAL). No business logic
beyond their own domain; no WebEngine.

| Class | Responsibility |
|---|---|
| `HistoryStore` | browsing history (add, query, clear; never private pages) |
| `BookmarkStore` | bookmarks CRUD + change notification |
| `TopSitesStore` | Most-Visited derivation: frecency ranking (14-day half-life) over history, one tile per host, pin/unpin, per-store dismissals, search-engine exclusion |
| `FaviconStore` | favicon blob cache keyed by host |

## nor-adblock — `src/adblock`

The complete ad-blocking domain. **This is the only module that may
touch the Rust C ABI** (`adblock-sys/include/nor_adblock.h`); the
include dir, the `NOR_HAVE_RUST_ADBLOCK` compile definition and the link
to `libnor_adblock_sys.a` are PRIVATE to the CMake target, so the FFI is
sealed behind the module boundary.

| Class | Responsibility |
|---|---|
| `AdblockBackend` | Strategy interface for engines (clear/addList/build, decide, cosmetic resources, engine serialization). Documented thread contract: `decide()` may run on WebEngine's IO thread concurrently with GUI-thread loading. |
| `RustAdblockBackend` | brave/adblock-rust 0.13.5 via the adblock-sys C ABI; engine handles are opaque `void*` behind a `QReadWriteLock` (reload swaps on the GUI thread while the IO thread decides) |
| `BuiltInAdblockBackend` | zero-dependency C++ engine over `FilterRule` (subset of the Adblock syntax) — the `-DNOR_ADBLOCK_BACKEND=BuiltIn` fallback |
| `FilterRule` | rule parsing/matching of the built-in engine |
| `AdBlockClient` | facade the interceptor consults: policy snapshot (mutex), allowlist, per-site/global statistics, backend lifetime |
| `FilterListManager` | remote list downloads (EasyList/EasyPrivacy) with validation + atomic cache, If-None-Match/304, serialized engine startup cache (~50× faster startup) |
| `PrivacyFilter` | standalone EasyList-subset engine (`namespace NorCore`). **Currently unreferenced by production code and tests** — retained from v1.2 as working, licensed code; removal is a maintainer decision, not a refactoring side effect. |

## nor-safebrowsing — `src/safebrowsing`

Website-category blocking (Safe Browsing, v1.3): local matching of
hosts against per-category domain lists. No WebEngine dependency —
like `nor-adblock` the domain is headlessly testable. Full design,
guarantees and measured numbers in `docs/SAFE_BROWSING.md`.

| Class | Responsibility |
|---|---|
| `DomainSet` | compact immutable domain→category index: byte arena + open-addressing FNV-1a table (load ≤ 50 %) + one category byte per slot, ~38 B/domain; built once, shared by every thread via one refcounted pointer |
| `DomainCategoryMatcher` | pure host normalization (lowercase ACE via `QUrl::toAce` — IDN-safe; trailing/leading dots stripped; charset/label validation) and the bounded label walk (most specific first, max 8 hops; exact-match lookups only, no substring semantics anywhere) |
| `DomainListManager` | SQLite category database (domain, category, source, updated_at), first-run seed import from the module's own qrc, validated async HTTPS list updates (If-None-Match/304, plausibility checks, per-source transactional commits, fail-safe rollback), worker-thread index builds published as one `QSharedPointer` |
| `SafeBrowsingEngine` | thread-safe facade for the request interceptor and the navigation gate: atomic snapshot (index + merged custom rules + whitelist + toggles), `evaluate(url)` with whitelist-first priority and category granularity, aggregate-only statistics with periodic persistence |

## nor-privacy — `src/privacy`

WebEngine-coupled privacy enforcement.

| Class | Responsibility |
|---|---|
| `RequestInterceptor` | per-profile URL policy: DNT/GPC headers, Data-Saver image policy, Safe Browsing category gate (`SafeBrowsingEngine::evaluate` — hard-blocks subframes/subresources and redirects stray main-frame navigations to the branded page), engine consult (`AdBlockClient::decide`), UA client-hints consistency; IO-thread-safe via GUI-thread policy snapshots |
| `FingerprintShield` | canvas/WebGL/WebAudio/navigator/font shielding scripts, per-site and per-session keys, per-site exceptions |

## nor-downloads — `src/downloads`

| Class | Responsibility |
|---|---|
| `DownloadManager` | WebEngine download lifecycle: progress/failure states, non-overwriting unique names, open-after-download, destination dialog or configured folder. The header forward-declares `QWebEngineDownloadRequest`; WebEngine is a PRIVATE dependency. |

## nor-ui — `src/ui`

Engine-independent widgets and services. **Never includes headers from
`src/app` or `src/engine`, and does not use Qt WebEngine.**

| Class | Responsibility |
|---|---|
| `Theme` | design tokens ("Modern Premium" — calm graphite, one violet pulse; see `docs/DESIGN.md`), QSS generation from `chrome.qss.in`, scheme watching |
| `Translucency` | blur-behind on compositing desktops, opaque fallback |
| `IconProvider` | theme-recolored SVG icon cache |
| `UiContext` | the service bundle passed to UI components (constructor injection): 12 service pointers + the read-only `engineUserAgent` display snapshot. Built by the composition root. |
| `SettingsDialog` | the Settings Center (10 sections, searchable rows, restart-required badges, per-site exception editors). Emits `languageSwitchRequested` and `clearDataRequested`. |
| `HistoryDialog` / `BookmarksDialog` / `DownloadsDialog` | data browsers over the respective stores (emit `openUrlRequested`) |
| `ClearDataDialog` | clear history/cookies/cache/storage; engine-level operations are **signals** (`clearCookiesRequested`, `clearHttpCacheRequested`, `clearVisitedLinksRequested`) the window connects to `ProfileManager` |
| `TranslationBar` / `SelectionTranslationPopup` | translation chrome (the popup takes `TranslationService*` directly — single-service injection) |
| `AddressBarSuggestions` | local-only autocomplete ranker over history+bookmarks (pure logic, unit-tested) |

## nor-engine — `src/engine`

WebEngine glue below the window layer.

| Class | Responsibility |
|---|---|
| `ProfileManager` | single owner of both profiles (persistent + off-the-record); privacy hardening per profile (cookie filter, UA simplification, Data Saver attributes); documented lifetime contract |
| `NewTabSchemeHandler` | the `nor://newtab` scheme: page generation (Top Sites, backgrounds, palette from the Theme tokens), command URLs |
| `PageTranslator` | full-page translation orchestration (collect/translate/restore, metadata-only history). Receives `AppConfig*` and `TranslationService*` by constructor injection — it never reaches through the page's window. |

## nor-app — `src/app` (executable `nor-browser`)

The composition root and the browser chrome. Everything here may use
every module below it; **nothing below may include its headers.**

| File | Responsibility |
|---|---|
| `main.cpp` | scheme registration, early Chromium privacy flags, QApplication, CLI parsing, smoke-mode dispatch |
| `BrowserApplication.{h,cpp}` | the orchestrator: creates and owns every service (dependency injection at the composition root), wires signals, builds the `UiContext`, window lifecycle, WebEngine-safe teardown order |
| `BrowserApplicationSmoke.cpp` | the 19 `--smoke*` E2E harness methods of the same class (implementation-file split: harness changes never recompile the orchestrator); also hosts `ConsoleTap`, the JavaScript-console tap used by the console-contract and tab-management modes |
| `BrowserWindow` | main window: menus, toolbar, bookmarks bar, find bar, letterboxing, dialog hosting (constructs dialogs with `UiContext`, connects their signals to engine services) |
| `WebPage` / `WebView` | page policy (certificates, permissions, popups→tabs, HTTP auth, history recording, cosmetic filtering, fingerprint-shield application) and the view widget |
| `TabWidget` | tab management (Tab Management module: `TabStrip` QTabBar subclass painting the *vector tab* design — active card + violet ribbon, hairline-separated inactive rows — plus middle-click gestures, per-tab X close buttons, reopen-closed-tab stack, strip context menu, the new-tab button) |
| `AddressBar` / `FindBar` | navigation UI (URL-vs-search detection, suggestions popup; in-page find bar) |

---

## Conceptual domains → where they live

Domains from the feature list that do **not** get their own CMake target
(because a target per concept would be over-fragmentation):

- **Tab Management, Navigation** → `src/app` (`TabWidget`, `AddressBar`,
  `FindBar`, `WebPage` routing) — inseparable from window composition.
- **Profile Management** → `src/engine/ProfileManager`.
- **Translation** → split along its natural seams:
  `core/TranslationService` (client) + `engine/PageTranslator`
  (orchestration) + `ui/TranslationBar`/`ui/SelectionTranslationPopup`
  (chrome).
- **Permissions** → storage in `core/AppConfig` (per-origin keys),
  WebEngine prompt policy in `app/WebPage`, editor UI in
  `ui/SettingsDialog`. A separate permissions service would be an
  abstraction without a second implementation or a test seam — rejected.
- **Settings & Configuration** → `core/AppConfig`.
- **Database** → the `nor-data` stores.
- **Networking** → Qt Network used by `core/TranslationService` and
  `adblock/FilterListManager` (always async, GUI thread).

## Rules of thumb when adding code

1. New *service with no UI and no engine* → `src/core` or `src/data`.
2. New *engine-facing policy* → `src/privacy` or `src/engine`.
3. New *dialog or widget* → `src/ui`, constructor takes `const UiContext&`
   (extend `UiContext` only if it genuinely needs another service); ask
   for engine operations via signals.
4. New *window-level chrome* → `src/app`.
5. The include you write tells the module: `#include <ui/Theme.h>` —
   if you find yourself writing `#include <app/…>` from below `src/app`,
   stop: invert the dependency (signal, callback, or injected service).

---

*SPDX-License-Identifier: GPL-3.0-or-later · SPDX-FileCopyrightText: 2026
The NØR Browser authors*
