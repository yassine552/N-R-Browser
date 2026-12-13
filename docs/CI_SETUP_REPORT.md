# CI/CD Setup Report — `ci/linux-windows-build` (2026-12-13)

NØR Browser had **no CI at all** before this branch (no `.github/`
directory on the remote; `main` = v1.2.0, commit `2e5a949`).
This branch introduces the complete CI/CD system for **native Linux and
Windows builds** of the exact code that exists on this repository.

## 1. What this branch adds

| Commit | Content |
|---|---|
| `7410c32` | `CMakeLists.txt`: surgical MSVC fix — cargo emits `nor_adblock_sys.lib` (not `libnor_adblock_sys.a`) on MSVC, so the expected Rust static-lib name now follows the platform; the Windows job links the Rust ad-block engine. ` .gitignore`: vendored-crate hygiene (see §4). |
| `e111ead` | `.devcontainer/`: GitHub Codespaces dev container (Linux-only scope, matches the Linux CI job exactly). |
| this commit | `docs/CI_SETUP_REPORT.md` (this file). |
| *pending* | `.github/workflows/ci.yml` — blocked by a GitHub App permission, see §2. |

## 2. Blocker: the App lacks the Workflows permission

The GitHub integration used for this push **can write regular files**
(commits `7410c32` and `e111ead` landed normally) but **cannot create
files under `.github/workflows/`** — GitHub requires a GitHub App to hold
the separate **Workflows permission** for that path. The push of
`ci.yml` fails with `403 Resource not accessible by integration`.

Two ways to activate the CI (the workflow itself is finished and
validated — see §3):

1. **Grant the permission** (recommended): GitHub →
   Settings → Applications → (the installed GitHub App for this
   integration) → Repository permissions → **Workflows: Read and write**,
   keeping the repo selected. Then rerun the setup: the `ci.yml` lands at
   `.github/workflows/ci.yml` and the first Linux + Windows runs start
   automatically (the workflow triggers on `push` to `main`, `ci/**`,
   pull requests and manual `workflow_dispatch`).
2. **Commit the file manually**: it is delivered alongside this report
   (byte-identical) — GitHub web UI on this branch → *Add file* →
   *Create new file* → `.github/workflows/ci.yml` → paste → commit.
   The first run starts immediately.

## 3. What was validated locally (before any push)

The exact tree this branch builds (`main` + the MSVC fix) was fully
built and tested in a controlled Linux environment mirroring the CI job
(Ubuntu-class container, GCC 14, Qt 6.8.3 via aqtinstall, Rust 1.99.1
per `adblock-sys/rust-toolchain.toml`):

- **Configure + full Release build**: 144/144 targets, Rust ad-block
  engine active (`Ad-block backend: adblock-rust`), ~3 min on 2 cores.
- **CTest: 12/12 PASSED** — tst_adblock, tst_stores, tst_topsites,
  tst_language, tst_filterlists, tst_fingerprint, tst_chromiumflags,
  tst_settings, tst_autocomplete, tst_rustengine (Rust FFI),
  tst_translation, tst_profile (WebEngine lifecycle, headless).
- **Workflow definition**: `actionlint` clean (syntax, expressions,
  shellcheck-integrated checks) and YAML-parse clean.
- **Offline Rust reproducibility**: `cargo build --release --locked
  --offline` passes against a freshly regenerated `vendor/` tree
  (2,170 files / 37 MB / 59 crates) — `adblock-sys/Cargo.lock` is
  committed, so CI builds are bit-reproducible whether crates come from
  crates.io (runner default) or a vendored tree.
- Static hygiene checks: no developer-local paths in build files, no
  secrets/tokens anywhere in the tree, build outputs excluded from git.

**Windows honesty note:** no Windows machine is available in this
environment — the Windows job runs natively on GitHub's `windows-latest`
runners (MSVC 2022 + rc.exe + Ninja) and its result is authoritative;
nothing here claims Windows success in advance. Linux passing says
nothing about Windows.

## 4. Design decisions worth knowing

- **Vendor tree is deliberately not committed.** `cargo vendor` output
  is 37 MB of third-party crates; the committed `adblock-sys/Cargo.lock`
  pins every version, so runners resolving from crates.io build the
  exact same graph. `.gitignore` guards against committing a half
  (and therefore broken) vendor setup: commit `adblock-sys/vendor/`
  **and** `adblock-sys/.cargo/` together (`git add -f`) or neither.
- **Linux builds in an `ubuntu:22.04` container** (glibc 2.35, the Qt
  6.8 reference baseline) so produced binaries also run on Debian 12/13
  and Ubuntu 22.04/24.04. Qt 6.8.3 + WebEngine via `aqtinstall` —
  identical to the locally validated install.
- **Codespaces cannot build Windows** — the devcontainer states this
  in-file; Windows verification is exclusively the CI job.
- **No signing in CI** by design: releases must be signed by the
  maintainer outside GitHub (fail-closed updater contract).
- Failure logs (configure/build/ctest) are uploaded as artifacts on
  failure; built binaries are uploaded on success.

## 5. Known scope gap: the v1.3.0 source is not on GitHub

The remote `main` carries **v1.2.0**. A later **v1.3.0** tree exists only
locally (delivered as a source ZIP earlier): it adds `src/updater/`,
`src/safebrowsing/`, memory-lifetime fixes, three new test suites
(15 total; locally validated 181/181 build + CTest 15/15), DEB/AppImage
packaging scripts, `packaging/windows/nor-browser.iss` + generated
`.rc.in`, and replaces the static `nor-browser.rc`. That is 119 files
(~2.3 MB) this branch does **not** contain; this CI therefore covers
v1.2.0 (which includes the legacy static `nor-browser.rc` — the Windows
job compiles it with `rc.exe`, resolving `nor-browser.ico` from the
same directory; the `.rc.in`/MSVC variant ships with v1.3.0).
When v1.3.0 is pushed, an extended workflow (packaging + Inno Setup +
draft-release jobs; locally validated: DEB 105 MB built, AppImage
133 MB built, actionlint-clean) is delivered alongside it.

## 6. After activation — checklist

1. Push/commit `.github/workflows/ci.yml` (§2) → first run starts.
2. Watch both jobs (Linux ~15–25 min, Windows ~20–40 min incl. Qt
   install + WebEngine).
3. Fix surfaced Windows-only issues as normal commits to this branch
   (each push re-triggers CI) — expected iteration points are documented
   in the workflow comments.
4. Green on both → open the PR `ci/linux-windows-build` → `main`.
5. Tags (`vX.Y.Z`) are ready for release automation once v1.3.0 and its
   extended workflow land; CI creates only **draft** releases.
