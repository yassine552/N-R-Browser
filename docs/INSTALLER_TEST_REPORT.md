# NØR Browser v1.3.0 — Windows Installer Test Report (install → launch → uninstall)

- **Date:** 2026-12-19
- **Subject:** the real, produced `NOR-Browser-Setup-1.3.0-x64.exe`
  (113.8 MB on this run) — not a build-tree binary
- **Environment:** GitHub Actions `windows-latest` (Windows Server,
  MSVC environment, all steps green)
- **Runs (this exact tree, all conclusions `success`):**
  - run 50479536643 — `Windows (build, test, Rust engine, Inno Setup EXE)`
  - run 50479530881 — same job on the duplicate push/pull_request event
  - Linux jobs of both runs green (DEB + AppImage lifecycle unchanged)
- **Method:** `packaging/windows/test_installer_lifecycle.ps1` wired
  into the `ci.yml` windows job (and the `windows-build.yml`
  windows-rust job) — it drives the actual installer artifact
  end-to-end and asserts every contract below.

## 1. Pipeline before the test (same runs, log-verified)

| Stage | Result |
|---|---|
| Build (MSVC 2022 x64, Qt 6.8.3, Rust 1.99.1 engine) | green; 15/15 CTest suites |
| `finalize_deploy.ps1` | pruned `position\qtposition_nmea.dll`, `sqldrivers\qsqlmimer.dll`, `sqldrivers\qsqlpsql.dll`; copied **libcrypto-4-x64.dll (exact import-table match)** |
| Recursive PE audit | **53 PE images, 581 import-table entries, VERDICT: PASS** — every import resolves app-locally, from System32, or as an API set; guards green (`libcrypto-4-x64.dll` app-local, `vc_redist.x64.exe` present) |
| Inno Setup compile | successful (72.3 s) → `NOR-Browser-Setup-1.3.0-x64.exe`, 113.8 MB |

## 2. The installer lifecycle itself (all CHECK PASS lines log-verified)

| # | Contract | Evidence (run 50479536643) |
|---|---|---|
| 1 | Installer exists, non-empty | `CHECK PASS: installer exists and is non-empty (113.8 MB)` |
| 2 | Seed user-data marker | `C:\Users\runneradmin\AppData\Local\NOR\nor-browser\data-marker` |
| 3 | **Silent install** (`/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /TASKS=desktopicon`) | **exit code 0 in 11 s** |
| 4 | Installed files | nor-browser.exe, Qt6Core/Gui/Widgets/Network/Sql/Svg, Qt6WebEngineCore+Widgets, QtWebEngineProcess.exe, `resources\icudtl.dat`, `platforms\qwindows.dll`, WebEngine locale packs — all present |
| 5 | OpenSSL runtime app-local | `libcrypto-4-x64.dll` (the exe's Ed25519 import) |
| 6 | Prerequisite bootstrapper NOT dropped in the program folder | `vc_redist.x64.exe NOT dropped into the program folder (staged only as {tmp} prerequisite)` |
| 7 | Embedded version | installed `nor-browser.exe` ProductVersion == 1.3.0 |
| 8 | Registry uninstall entry | exists; `DisplayName is 'NØR Browser 1.3.0'`, `DisplayVersion == 1.3.0` |
| 9 | Shortcuts | Start-Menu `…\Programs\NØR Browser\NØR Browser.lnk` + Desktop `C:\Users\Public\Desktop\NØR Browser.lnk` |
| 10 | **Prerequisite detection path** | setup log shows `a 14.x x64 redistributable is already installed` → the bundled vc_redist was correctly **skipped** on a machine that already has the runtime |
| 11 | **Launch the installed browser** | `--version` → output `nor-browser 1.3.0`, exit code 0 |
| 12 | **Real navigation smoke from the installed location** | against the local test server: exit 0, `SMOKE RESULT pass=5 fail=0`, screenshot rendered non-empty |
| 13 | **Silent uninstall** | exit code 0 |
| 14 | Removal verified | nor-browser.exe + unins000.exe gone, registry entry removed, Start-Menu and Desktop shortcuts removed |
| 15 | **User data preserved** | `user data (%LOCALAPPDATA%\NOR\nor-browser) SURVIVED the uninstall` (marker content intact) |

Final line: `LIFECYCLE: PASS — install + verify + launch (smoke) + uninstall + user-data preservation all green`.

## 3. What is covered vs. not covered (honest limits)

- **Covered on every build:** the produced installer's full lifecycle
  (silent install, installed-file set, registry, shortcuts, launching
  the installed application, a real navigation smoke with screenshot,
  silent uninstall, removal, user-data preservation) and the
  prerequisite **detection/skip** path.
- **Not covered by CI (stated plainly):** the *other* prerequisite
  branch — silently installing the bundled `vc_redist.x64.exe` —
  because the runner always has the MSVC runtime preinstalled and
  stripping it from a shared runner is not a safe or reproducible
  test. Its exit-code/reboot handling is implemented and documented in
  `nor-browser.iss` (`PrepareToInstall`, exit codes 0 / 3010 →
  NeedsRestart / 1638 / 16386, fail-closed re-probe). A one-time
  manual install on a clean Windows VM (no VC++ runtime) is the
  recommended final verification for public advertising; the CI-side
  guarantees above run on every push.
- **Not covered:** interactive (non-silent) wizard flows — CI drives
  the documented silent switches; the wizard pages (license, shortcut
  task, ready memo) are exercised by the same Inno script logic.

---

*SPDX-License-Identifier: GPL-3.0-or-later · SPDX-FileCopyrightText: 2026 The NØR Browser authors*
