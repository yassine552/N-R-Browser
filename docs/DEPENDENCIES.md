# Dependencies and Licenses (docs/DEPENDENCIES.md)

NØR Browser is deliberately thin: one framework, one database engine,
and (optionally, by default) one native ad-blocking engine — no
third-party application libraries beyond that.

This file documents both kinds of dependencies:

1. **Internal module dependencies** — the build-time dependency graph
   and its rules (below);
2. **Third-party dependencies and licenses** — everything the project
   consumes from outside (the original content of this file).

NØR Browser itself is free software under the **GNU General Public
License v3.0 or later** (`GPL-3.0-or-later`, see `LICENSE`). The table
below lists the license options *offered by each dependency's
upstream* — this project does not relicense any of them.

The full redistributable-license inventory, including every transitive
Rust dependency resolved by Cargo, lives in **`THIRD_PARTY_NOTICES.md`**
(regenerated with `scripts/gen_third_party_notices.py` from
`adblock-sys/Cargo.lock` + the local cargo registry cache).

---

## Part 1 — Internal module dependencies

The build is a layered acyclic graph of CMake static libraries plus one
executable (the composition root). **A module may only depend on
modules below it in this list.** The CMake target graph enforces it —
there is no runtime coupling that is not expressed at build time.

```
nor-browser (exe, src/app)            composition root + browser chrome
   └─ nor-engine   (src/engine)       profiles, nor:// scheme, page translator
   └─ nor-privacy  (src/privacy)      request interceptor, fingerprint shield
   └─ nor-ui       (src/ui)           theme, icons, dialogs, suggestions
        └─ nor-downloads (src/downloads)   WebEngine download lifecycle
   └─ nor-adblock  (src/adblock)      ad-block domain + sealed Rust FFI
        └─ nor-data (src/data)        SQLite stores: history, bookmarks,
        │                            top sites, favicons
        └─ nor-core  (src/core)       settings, paths, language, search,
                                     translation service, backgrounds
```

Exact target-level links (PUBLIC = needed by the module's public
headers; PRIVATE = .cpp-only, invisible to consumers):

| Target | Project dependencies (PUBLIC) | Project dependencies (PRIVATE) | Qt (PUBLIC) | Qt (PRIVATE) |
|---|---|---|---|---|
| `nor-core` | — | — | Core, Gui | Network, Widgets |
| `nor-data` | — | — | Core, Gui | Sql |
| `nor-adblock` | nor-core | — | Core | Network; Rust `libnor_adblock_sys.a` + include dir + `NOR_HAVE_RUST_ADBLOCK` |
| `nor-privacy` | nor-core, nor-adblock | — | Core, WebEngineCore | — |
| `nor-downloads` | nor-core | — | Core, Gui | WebEngineCore, Widgets |
| `nor-ui` | nor-core, nor-data, nor-adblock, nor-downloads | — | Core, Gui, Widgets, Svg | — |
| `nor-engine` | nor-core, nor-data, nor-adblock, nor-downloads | nor-ui | Core, WebEngineCore | Widgets |
| `nor-browser` (exe) | all of the above | — | Widgets, WebEngineWidgets, Sql, Network, Svg, Test | — |

### Dependency rules

1. **Downward only; no cycles.** If a change seems to require an upward
   include (e.g. `src/ui` wanting `src/app`), invert it: constructor
   injection of the service, or a signal the upper layer connects.
2. **The executable is the composition root.** Only
   `BrowserApplication` creates services; no service knows how to reach
   "the application".
3. **`nor-ui` never includes `src/app` or `src/engine` headers and does
   not use Qt WebEngine.** Dialogs receive `const UiContext&`
   (constructor injection); engine operations are requested via
   signals (`ClearDataDialog::clearCookiesRequested()` …) that the
   window connects to `ProfileManager`.
4. **The Rust FFI is sealed inside `nor-adblock`.** Only
   `RustAdblockBackend.{h,cpp}` include `nor_adblock.h`; consumers see
   only `AdblockBackend` / `AdBlockClient`.
5. **Qt WebEngine stops at `src/privacy`, `src/engine`,
   `src/downloads` and `src/app`.** `nor-core`, `nor-data`, `nor-adblock`
   and `nor-ui` compile without it — which keeps their tests headless
   and their rebuild blast radius small.
6. **No global mutable state.** Remaining process-wide constructs are
   read-only or startup-only (`ChromiumFlags::appliedPolicy()`,
   `Theme::apply()` on the running QApplication) and documented.
7. **Include hygiene.** Headers are module-qualified
   (`#include <core/AppConfig.h>`); only `src/` is on the include path;
   public headers prefer forward declarations; every
   `target_link_libraries`/`target_include_directories` declares
   PUBLIC/PRIVATE explicitly.

### Ownership and lifetimes (WebEngine-safe teardown)

`BrowserApplication` deletes, in order: (1) all windows (which deletes
all pages/views), (2) `ProfileManager` (profiles die with their
interceptors/scheme handlers), (3) remaining services as plain
QObject children. The off-the-record profile is `deleteLater()`-ed
after the last private window closes; `WebPage`/`PageTranslator` hold
`QPointer`s against late signal delivery.

---

## Part 2 — Third-party dependencies and licenses

### Direct dependencies

| Component | Version used | License (as offered upstream) | Role |
|---|---|---|---|
| **brave/adblock-rust** (crate `adblock`) | **=0.13.5 (pinned)** | MPL-2.0 (Brave Software) | network + cosmetic ad filtering engine, consumed unmodified via the `adblock-sys` C ABI shim (statically linked; ~60 transitive crates, all permissive — see THIRD_PARTY_NOTICES.md) |
| Rust toolchain (build-time only) | 1.99.1 pinned via `rust-toolchain.toml` | MIT OR Apache-2.0 (dual) | builds the engine shim; no runtime dependency on rustc/cargo |
| Qt Core / Gui / Widgets | 6.8.2 | LGPL-3.0-only OR GPL-3.0-only OR GPL-2.0-only OR commercial (The Qt Company Ltd) | UI toolkit, i18n (QTranslator), settings (QSettings), resources (qrc); used through dynamic linking |
| Qt Network | 6.8.2 | LGPL-3.0-only OR GPL-3.0-only OR GPL-2.0-only OR commercial | WebEngine network-stack integration |
| Qt Sql (QSQLITE driver) | 6.8.2 | LGPL-3.0-only OR GPL-3.0-only OR GPL-2.0-only OR commercial; bundles SQLite (public domain) | local bookmarks/history storage |
| Qt Test | 6.8.2 | LGPL-3.0-only OR GPL-3.0-only OR GPL-2.0-only OR commercial | unit + smoke test harness (also linked into the app binary solely for the scripted smoke-test input synthesis) |
| Qt WebEngine (Core + Widgets) | 6.8.2 | Qt-specific parts: LGPL-3.0 OR GPL-3.0 OR GPL-2.0 OR commercial (The Qt Company Ltd). The embedded **Chromium/Blink portion carries its own separate third-party licenses** (predominantly BSD-3-Clause; the most restrictive component license is LGPL-2.1, and it includes ICU under the ICU license) — see Qt's WebEngine licensing notes and its SBOM | Chromium-based rendering |
| Qt Linguist tools (lupdate/lrelease) | 6.8.2 | GPL-3.0 (with Qt GPL exception 1.0) OR commercial — *tools*, build-time only; they impose no obligations on the compiled `.qm` files | .ts extraction and .qm compilation at build time |
| CMake ≥ 3.21 | 4.x used | BSD-3-Clause (Kitware) | build system |
| Ninja | 1.x | Apache-2.0 (Ninja build authors) | build backend (optional; Make works too) |

Qt modules used by this project (QtBase: Core, Gui, Widgets, Network,
Sql, Test; QtWebEngine: Core + Widgets; qttools: LinguistTools) all
offer an LGPL-3.0/GPL-3.0/commercial choice as listed above; no
GPL-only Qt module (e.g. Qt Virtual Keyboard, Qt HTTP Server) is used.
Qt modules are NOT redistributed inside this source archive — they are
build/runtime requirements only, so their license texts are not
reproduced here. When you distribute a *binary* built against
dynamically linked Qt, the obligations of the license option you
exercise apply (for LGPL-3.0: prominent notice, license texts,
relinking possibility / offer of Qt source).

### Bundled data and fonts (inside this repository)

| File | Source | License |
|---|---|---|
| `resources/fonts/NotoSansArabic-Regular.ttf` | Noto project (notofonts/arabic) | SIL Open Font License 1.1 — full text in `resources/fonts/OFL.txt` |
| `resources/fonts/NotoNaskhArabic-Regular.ttf` | Noto project (notofonts/arabic) | SIL Open Font License 1.1 — full text in `resources/fonts/OFL.txt` |
| Icons in `resources/icons/*.svg` | generated by `scripts/gen_icons.py` (original, this project) | GPL-3.0-or-later (part of this project's work) |
| App icons `packaging/linux/icons/`, `packaging/windows/nor-browser.ico` | generated by `scripts/gen_app_icons.py` (original) | GPL-3.0-or-later |
| `resources/filters/starter-blocklist.txt` | original curated list (this project) | GPL-3.0-or-later (SPDX notice inside the file) |
| Backgrounds `resources/backgrounds/nor-*.jpg` (+ thumbnails) | original artworks, procedurally generated for this project (no third-party or photographic sources) | **CC0 1.0 / public domain** — dedicated by the authors; see `resources/backgrounds/README.md` |
| `translations/*.ts` / `.qm` | original (this project) | GPL-3.0-or-later (data files, covered by the project license without per-file headers) |

The OFL-1.1 font license text (`resources/fonts/OFL.txt`) travels with
the source tree and is additionally installed by
`packaging/linux/install.sh` next to the installed binary, because the
fonts are embedded in the executable via the Qt resource system.

### Downloaded at runtime (never compiled in)

EasyList and EasyPrivacy are fetched from easylist.to with conditional
requests, validated, cached in the user's profile and auto-updated.
They are the work of their own authors and remain under their own
terms — the EasyList repository contents are dual-licensed
**GPL-3.0-or-later OR CC-BY-SA-3.0-or-later**, with attribution to
"The EasyList authors (https://easylist.to/)"; EasyPrivacy is hosted by
the same project but the licence page notes that externally-hosted
files may carry their own conditions. Offline test snapshots are
redistributed as `tests/fixtures/filterlists/` for the automated test
suite under those same upstream terms (see THIRD_PARTY_NOTICES.md).

### System runtime libraries (Linux)

Provided by the distribution: `libnss3`, `libnspr4`, `libasound2`,
`libxkbcommon`, `libxkbcommon-x11`, `libxcb-*`, `libX11`, `libGL`/`libEGL`
(glvnd), `libgbm`, `libdrm`, `libcups`, `libatspi`, `libdbus`,
`libfontconfig`, `libfreetype`, `libharfbuzz`, `libicu` (via Qt),
`libxml2`, `libzstd`/`libz`. All are standard LGPL/BSD/MIT/ICU-licensed
distribution components; they are neither bundled nor redistributed by
this project.

### License of NØR Browser itself

**GPL-3.0-or-later** (full text in `LICENSE`).

- All original source files (C++, Python, shell, QSS, HTML, CMake) and
  the original data files (icons, starter blocklist, translations) are
  part of that GPL-3.0-or-later work; sources carry
  `SPDX-License-Identifier: GPL-3.0-or-later` headers.
- The bundled new-tab backgrounds are an intentional exception: the
  authors dedicated those images to the public domain under **CC0 1.0**
  (see `resources/backgrounds/README.md`); they may be used under CC0
  or, at your option, as part of the GPL work.
- The **`adblock-sys` Rust C-ABI shim** (`adblock-sys/Cargo.toml`,
  `adblock-sys/src/lib.rs`, `adblock-sys/include/nor_adblock.h`) is
  original NØR Browser code that is deliberately kept under **MPL-2.0**,
  like the `adblock-rust` engine it wraps. MPL-2.0 §3.3 ("Distribution
  of a Larger Work") permits those files to be compiled into and
  distributed as part of this larger GPL-3.0-or-later application,
  while they *remain under MPL-2.0* and keep their MPL obligations:
  their full source is shipped in this archive (§3.1/§3.2) and their
  license notices are preserved (§3.4). Note that this is *not* a
  secondary GPL license — GPL-3.0 is not among the Secondary Licenses
  of MPL-2.0 §1.12, so no such grant is claimed or needed; the Larger
  Work provision is what applies. (GPL-3.0 is one-way compatible with
  MPL-2.0: MPL-2.0 code may be included in a GPL-3.0 work, not the
  other way round.)
- Linking/using Qt and Qt WebEngine imposes the obligations of the Qt
  license option you exercise (LGPL-3.0 dynamic linking is the default
  mode of these build instructions; GPL-3.0 is equally available for a
  GPL application like this one). This project's license terms do not
  relicense Qt or Chromium in any way.

### Development-environment extras (not part of the shipped app)

The CI container used to develop and test this version also fetched,
without root, into a local toolchain directory: Qt 6.8.2 binaries via
aqtinstall (MIT), CMake/Ninja wheels from PyPI (as above), Pillow
(MIT-CMU) + NumPy (BSD-3-Clause) for icon rasterization and the
procedural background generator (`scripts/generate_backgrounds.py`),
and Debian dev/runtime `.deb`s
extracted locally for GL/XKB/XCB/EGL headers. None of these are
required on a normal development machine with Qt installed.
