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

```bash
python3 scripts/make_release.py         # → release/NOR-Browser-source.zip
```

Includes the full source tree plus smoke-test screenshots as evidence;
excludes build outputs, `release/` and `.git`.

## Troubleshooting

- **`Qt6 could not be found`** — pass `-DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.x/gcc_64` (or set `CMAKE_PREFIX_PATH`).
- **`NOR_ADBLOCK_BACKEND=Rust was requested but no cargo toolchain`** — install rustup and export `NOR_CARGO`, or build with `-DNOR_ADBLOCK_BACKEND=BuiltIn`.
- **WebEngine tests fail in a container** — ensure `QTWEBENGINE_DISABLE_SANDBOX=1` is set (CTest sets it automatically) and that the XDG env vars in the test properties point into the build tree.
- **Headless GL errors under offscreen** — the smoke suite intentionally uses Xvfb (software-GLX via Mesa) instead of the offscreen platform; run it through the script.
- **Windows builds** — see `docs/WINDOWS_BUILD.md` (MSVC or MinGW, `qt_add_translations` uses the same LinguistTools).

---

*SPDX-License-Identifier: GPL-3.0-or-later · SPDX-FileCopyrightText: 2026
The NØR Browser authors*
