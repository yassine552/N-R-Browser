# NØR Browser — Build Guide

How to configure, build, test and package NØR Browser. For the module
layout behind these targets see `docs/ARCHITECTURE.md` and
`docs/MODULES.md`; for Windows-specific packaging see
`docs/WINDOWS_BUILD.md`.

## Requirements

- GCC ≥ 11 or Clang ≥ 13 (tested with GCC 14.2, Debian 13)
- CMake ≥ 3.21
- Ninja (recommended) or Make
- Qt 6.8.x with modules: Widgets, WebEngineWidgets, WebEngineCore, Sql,
  Network, Svg, LinguistTools (lupdate/lrelease), Test
- **Optional (recommended): a Rust toolchain** for the adblock-rust
  engine backend (`rust-toolchain.toml` pins 1.99.1). Without cargo the
  browser builds and runs with the built-in C++ engine
  (`-DNOR_ADBLOCK_BACKEND=BuiltIn`). If cargo is not on `PATH`, point the
  build at it with the `NOR_CARGO` environment variable.
- Linux system libraries (Debian/Ubuntu names): see `README.md` §2.

## Configure and build

```bash
cd nor-browser
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.x/gcc_64
cmake --build build -j$(nproc)
```

The default build type is **Release** when none is specified.
`build/nor-browser` is the executable (its `RUNTIME_OUTPUT_DIRECTORY` is
the build root — the test scripts rely on that).

## CMake targets

| Target | What it is |
|---|---|
| `nor-browser` | the application executable (composition root + chrome, `src/app`) |
| `nor-core`, `nor-data`, `nor-adblock`, `nor-privacy`, `nor-downloads`, `nor-ui`, `nor-engine` | the static module libraries, in dependency order |
| `nor_adblock_sys` | cargo build of the Rust engine shim (only when the Rust backend is selected) |
| `tst_*` | the Qt-Test suites (one per domain; they **link** the module libraries, they never recompile their sources) |

Build only what you need:

```bash
cmake --build build --target nor-browser     # the app only
cmake --build build --target tst_adblock     # one test suite
cmake --build build --target nor-adblock     # one library
```

## Build options

| Option | Values | Meaning |
|---|---|---|
| `NOR_ADBLOCK_BACKEND` | `Auto` (default) / `Rust` / `BuiltIn` | ad-block engine selection. `Auto` picks Rust when cargo is found, otherwise the built-in C++ engine. `Rust` fails configuration when no toolchain is found. |
| `NOR_CARGO` (env) | path | where to find the cargo binary |
| `CMAKE_BUILD_TYPE` | `Release` (default) / `Debug` / … | Release keeps full optimizations + `_FORTIFY_SOURCE=2` and the hardening link flags (see `src/app/CMakeLists.txt`) |

## Incremental builds — what rebuilds what

Because every module is a static library and the tests link (not
recompile) them:

| You touch… | Rebuild cost |
|---|---|
| any `.cpp` in a module | that object + re-archive of its library + relink of dependents (seconds) |
| a *private* header of a module | the module only |
| a widely-included public header (e.g. `core/AppConfig.h`) | the TUs that include it, each compiled **once**, then relinks |
| `src/app/*` | only the executable |
| `adblock-sys/src/lib.rs` | cargo release build (content-hash keyed; unchanged inputs are cached) |
| `translations/*.ts` | lrelease + the translations resource only |

Measured on 2 cores (GCC 14, Qt 6.8.3, cold caches): full clean build
including the Rust engine and all 12 test suites ≈ **2 m 55 s**; a
one-line change under `src/core` rebuilds everything downstream in
≈ **6 s**. (v1.2, monolithic: ≈ 8 m clean; the same change recompiled
the source into all 12 test binaries.)

## Tests

```bash
cd build
ctest                                   # all 12 unit/integration suites
ctest -R tst_adblock --output-on-failure
```

Unit tests run headlessly (`QT_QPA_PLATFORM=offscreen`); WebEngine-based
tests additionally set `QTWEBENGINE_DISABLE_SANDBOX=1` because CI
containers lack user namespaces (test-environment limitation, not a
browser behavior).

End-to-end smoke suite (drives the real browser against a local,
deterministic test server — 13 modes, ~95 checks):

```bash
bash tests/scripts/run_smoke_tests.sh build      # from the repo root
```

It needs `Xvfb`, `python3` and `curl`; screenshots land in the build
directory. The `--smoke-chrome`, `--smoke-newtab` and `--smoke-showcase`
modes are design-comparison matrices (not part of the runner) and can be
run manually — see `main.cpp --help`.

## Packaging

### Source archive

```bash
python3 scripts/make_release.py         # → release/NOR-Browser-source.zip
```

Includes the full source tree plus smoke-test screenshots as evidence;
excludes build outputs, `dist/`, `release/` and `.git`.

### Linux DEB / AppImage (v1.3)

The official Linux packages are self-contained: the browser ships with
its own Qt 6.8+ + WebEngine + ICU + OpenSSL runtime under `/opt/nor-browser`
(DEB) or inside the AppImage, so a single build serves Debian 12/13,
Ubuntu 22.04/24.04 and PikaOS regardless of the distro's Qt version.

#### The DEB packaging system — `scripts/build_deb.sh` (v1.3, canonical)

```bash
./scripts/build_deb.sh                    # version from CMakeLists.txt
./scripts/build_deb.sh --version 1.3.0    # explicit version
./scripts/build_deb.sh --check            # verify an existing DEB
./scripts/build_deb.sh --clean            # remove build/ dist/ only
./scripts/build_deb.sh --help             # all options
```

Result: `dist/nor-browser_<version>_<arch>.deb` plus a full runtime
report at `dist/nor-browser-runtime-report.txt` (Qt discovery paths, ICU
mode, every library with bundled/system decision and reason, and the
computed Depends).

The pipeline: tool preflight → **Qt layout discovery** → CMake/Ninja
Release build → **SONAME-classified dependency closure staging** → DEB
metadata with `Depends` computed from the staged ELF files → verification
battery → `dist/`.

Requirements (beyond the build requirements in §Requirements): `dpkg`,
`dpkg-deb`, `readelf`, `ldd`, `awk`, `dpkg -S`-capable distro (Debian,
Ubuntu, PikaOS…). `cmake`/`ninja` are only required when a (re)build is
actually due; an up-to-date `build/nor-browser` is reused instead of
recompiling. No sudo, no installs, no user-data access.

**Qt layout discovery.** All Qt paths come from `qmake -query`, never
from hardcoded guesses, so both layouts work:

| Piece | aqtinstall (`--qt-prefix <prefix>`) | distro packages (default) |
|---|---|---|
| QtWebEngineProcess | `<prefix>/libexec/QtWebEngineProcess` | `/usr/lib/qt6/libexec/QtWebEngineProcess` |
| WebEngine resources | `<prefix>/resources` | `/usr/share/qt6/resources` |
| translations / locales | `<prefix>/translations[/qtwebengine_locales]` | `/usr/share/qt6/translations[/qtwebengine_locales]` |
| plugins | `<prefix>/plugins` | `/usr/lib/x86_64-linux-gnu/qt6/plugins` |

On Debian/PikaOS the needed runtime pieces come from
`libqt6webenginecore6-bin` (the process), `libqt6webengine6-data`
(resources + locales) and `libqt6webenginecore6` (the library, which
links the system ICU — e.g. `libicu78` in Debian sid). When a piece is
missing the build stops with the exact file and the paths probed.

**Library classification (closure).** The transitive `NEEDED` closure
is walked from the app binary, `QtWebEngineProcess` AND every staged
plugin, recursively; each SONAME is classified by name:

- `libQt6*.so*`, `libicu*.so*`, `libcrypto.so.*`, `libssl.so.*` →
  bundled into `/opt/nor-browser/lib` (the self-contained runtime);
- everything else (libc, X11/GL/EGL/wayland/ALSA, `libstdc++`…) → left
  on the target system and turned into `Depends:` via `dpkg -S`, with
  `libasound2 | libasound2t64`-style alternations for the Debian 13
  `t64` renames plus the xcb stack supplements.

`dpkg -S` answers for diverted files BEGIN with informational
`diversion by … from/to:` notice lines; the owner extraction parses the
whole output, skips those notices, strips multiarch qualifiers
(`libxcb1:amd64` → `libxcb1`) and accepts only syntactically valid
Debian package names — an invalid token is a hard build error, never a
dependency. Before the real build, the generated `DEBIAN/control` is
also syntax-checked by dpkg-deb itself on a tiny scratch package, so
a malformed `Depends:` fails fast with the offending file preserved.

Bundling the GPU/X11 stack would break other machines — the old
"everything under $QT_PREFIX" test silently bundled those when Qt was
`/usr`; classification is by SONAME now, and the walk refuses to produce
a package with unresolved or foreign-path dependencies.

**WebEngine staging rules.** The whole resources directory is staged and
verified byte-for-byte against the installed Qt (`diff -r`); `icudtl.dat`
is only bundled when the installed Qt ships it (aqt kits do; distro Qt
links system ICU instead, and the actual ELF NEEDED entries of
`libQt6WebEngineCore` are checked to tell the two apart); both `bin/`
and `libexec/` carry a `qt.conf` so the process itself resolves the
bundle; required plugins (xcb, tls/openssl, sqlite) are hard
requirements — a missing one fails the build instead of shipping a
broken package. The UI's SVG icons are NOT a plugin dependency: every
icon is rendered in-process through `QSvgRenderer` (the
`libQt6Svg.so.6` library, CMake `Qt6 Svg` component), and that LIBRARY
is the hard requirement. The two "libqsvg" PLUGINS are deliberately
not staged — `imageformats/libqsvg.so` (Debian package
`qt6-svg-plugins`) is the QImageReader image-format plugin and
`iconengines/libqsvgicon.so` is the `QIcon(path.svg)` engine; the
browser uses neither, and the old scripts' demand for the nonexistent
file `iconengines/libqsvg.so` was a plugin-kind mix-up — the filename
belongs to no Qt distribution. A plugin-kind guard now rejects any
known plugin found outside its own group directory, both at staging
time and inside `--check` (which re-runs the whole acceptance battery —
metadata, contents, symlink targets, ELF resolve-invariant inside the
package, build-path leak scans — without rebuilding).

**DEB layout.**

```
/opt/nor-browser/{bin,nor-browser + nor-browser.bin + qt.conf,
                  libexec/QtWebEngineProcess + qt.conf,
                  lib/, plugins/, resources/, translations/}
/usr/bin/nor-browser -> /opt/nor-browser/bin/nor-browser
/usr/share/{applications,metainfo,icons,doc/nor-browser}
```

User data stays in `~/.local/share/NOR/nor-browser` — install, upgrade
and removal never touch it.

**Self-containment limits (honesty statement).** Bundled: Qt (incl.
WebEngine), ICU, OpenSSL, WebEngine resources/locales/v8 snapshot.
Declared via Depends, NOT bundled: libc/glibc, libstdc++, libgcc, the
X11/GLX/EGL/wayland/ALSA/fontconfig stacks and other driver-facing
libraries — bundling those breaks hardware acceleration and distro
updates. On very unusual targets (non-X11 kiosks etc.) verify with
`--check` and the runtime report.

#### AppImage and the legacy entry points

```bash
scripts/make_deb.sh      <build-dir> <qt-prefix> <version> <out.deb>
scripts/make_appimage.sh  <build-dir> <qt-prefix> <version> <out.AppImage> <appimagetool>
# both reuse scripts/stage_linux_runtime.sh — a compatibility wrapper
# with the same signature that now runs the SAME discovery + closure
# libraries as build_deb.sh (scripts/lib/), so it also works against
# the distro Qt. build_deb.sh is the canonical, verified DEB path.
```

CI (`.github/workflows/ci.yml`) builds both packages in an
`ubuntu:22.04` container (aqt Qt) and runs a real
`dpkg -i → smoke → dpkg -r` lifecycle test (user data must survive
removal).

#### Diagnosing Qt WebEngine path problems

- `ERROR: QtWebEngineProcess not found` → install
  `libqt6webenginecore6-bin` (Debian/PikaOS) or a full aqt kit; the
  message lists every path probed.
- `Could not find QtWebEngineProcess` at RUNTIME → the launcher sets
  `LD_LIBRARY_PATH`; `qt.conf` must sit next to BOTH `nor-browser.bin`
  and `QtWebEngineProcess` (both are verified by `--check`). Inspect
  with `QT_DEBUG_PLUGINS=1 /opt/nor-browser/bin/nor-browser` and
  `strace -f -e openat /opt/nor-browser/libexec/QtWebEngineProcess`.
- Blank pages / missing .pak → compare
  `dist/nor-browser-runtime-report.txt` ("Resources" section) with the
  installed Qt resources dir; the staging step `diff -r`-verifies them.
- A different-system machine failing where the build host worked →
  look at the report's "system library map": those libs must come from
  the target's packages (see the Depends list).

#### Adding another distro

The package is distro-agnostic by construction (discovery + SONAME
classification + t64 alternations). For a genuinely new family: build
on that distro, run `./scripts/build_deb.sh --check`, extend
`nor_t64_normalize` in `scripts/lib/deb_common.sh` only if its package
renames need an alternation, and add a `dpkg -i → run → dpkg -r`
lifecycle test like the CI one.

#### Testing the packaging system itself

```bash
bash scripts/tests/test_build_deb_system.sh   # 100+ checks, no Qt needed
```

It builds a synthetic Debian-layout Qt fixture out of real ELF stubs
compiled on the fly (fake `qmake6`, `QtWebEngineProcess`, plugins,
resources — all under a path WITH A SPACE) and exercises the real
discovery, closure, DEB metadata, `--check` and failure paths against
the real `dpkg`/`dpkg-deb`. It does NOT build the real browser — that
still needs Qt + CMake (§Requirements).

### Release signing

Releases are signed **outside** GitHub by the maintainer:
`scripts/sign_release.sh` (see the header of that script and
`INSTALLER_UPDATE_REPORT.md` §3). Key rotation:
`scripts/generate_signing_key.sh <dir-outside-repo>`.

## Troubleshooting

- **`Qt6 could not be found`** — pass `-DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.x/gcc_64` (or set `CMAKE_PREFIX_PATH`).
- **`NOR_ADBLOCK_BACKEND=Rust was requested but no cargo toolchain`** — install rustup and export `NOR_CARGO`, or build with `-DNOR_ADBLOCK_BACKEND=BuiltIn`.
- **WebEngine tests fail in a container** — ensure `QTWEBENGINE_DISABLE_SANDBOX=1` is set (CTest sets it automatically) and that the XDG env vars in the test properties point into the build tree.
- **Headless GL errors under offscreen** — the smoke suite intentionally uses Xvfb (software-GLX via Mesa) instead of the offscreen platform; run it through the script.
- **DEB packaging / WebEngine path errors** — see §"Linux DEB / AppImage → Diagnosing Qt WebEngine path problems" (`build_deb.sh --check`, the runtime report, `QT_DEBUG_PLUGINS`).
- **Windows builds** — see `docs/WINDOWS_BUILD.md` (MSVC or MinGW, `qt_add_translations` uses the same LinguistTools).

---

*SPDX-License-Identifier: GPL-3.0-or-later · SPDX-FileCopyrightText: 2026
The NØR Browser authors*
