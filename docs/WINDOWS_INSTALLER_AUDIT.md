# NØR Browser v1.3.0 — Windows Installer Dependency Audit

- **Date:** 2026-12-19
- **Subject:** `NOR-Browser-Setup-1.3.0-x64.exe` — the single-file
  installer produced by CI (`ci.yml` windows job and
  `windows-build.yml` windows-rust job) from the v1.3.0 tree
- **Method:** PE import-table audit (every shipped `.exe`/`.dll`),
  Inno Setup source review, and evidence extracted from the completed
  GitHub Actions runs on the exact tree (run 50473121576, commit
  `45641b8`; run 50472053438 before it)
- **Companion docs:** `docs/WINDOWS_BUILD.md` (build recipe),
  `INSTALLER_UPDATE_REPORT.md` (the v1.3.0 installer/updater work),
  `docs/INSTALLER_TEST_REPORT.md` (the live install/uninstall test
  results)

---

## 1. The audited package

The installer bundles the **complete `windeployqt` output tree** of the
MSVC 2022 x64 build (`win64_msvc2022_64`, Qt 6.8.3) — verified from the
Inno Setup compile log of the green CI run:

- 149 files compressed; `Successful compile (69.188 sec)`; the produced
  installer is **119,762,838 bytes** and was uploaded to the v1.3.0
  draft release together with its SHA-256 entry in `SHA256SUMS`.
- Bundled set (log-verified): `nor-browser.exe` (ProductVersion
  1.3.0), `Qt6Core/Gui/Widgets/Network/Sql/Svg` and the WebEngine pair
  `Qt6WebEngineCore.dll`/`Qt6WebEngineWidgets.dll`, `QtWebEngineProcess.exe`,
  `resources\` (`.pak` files + `icudtl.dat`), `translations\`
  (`qtwebengine_locales\*.pak` for ~50 locales + `qtbase_ar/fr.qm`),
  `platforms\qwindows.dll`, the imageformat/networkbearer plugins,
  the OpenSSL runtime, and `vc_redist.x64.exe`.
- Build toolchain of record: MSVC **14.52.37025**
  (`C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Tools\MSVC\14.52.37025`),
  Ninja, Qt 6.8.3, Rust 1.99.1 ad-block engine (`Ad-block backend:
  adblock-rust`), OpenSSL dev 4.1.1 (`found suitable version "4.1.1",
  minimum required is "3.0"`). All 15 CTest suites pass on this
  configuration (`100% tests passed out of 15`).

## 2. The three historically-observed errors — root causes and fixes

### 2.1 `libcrypto-4-x64.dll missing`

**Root cause:** a naming expectation mismatch. The pinned choco
`openssl 4.1.1` package's *runtime DLLs* are named after the OpenSSL
ABI they carry: the observed binaries are **`libcrypto-3-x64.dll` and
`libssl-3-x64.dll`** (log-verified line: `OpenSSL runtime:
libcrypto-3-x64.dll, libssl-3-x64.dll`). Anything expecting a literal
`libcrypto-4-x64.dll` will not find it.

**Fix (in place since PR #6):** the deploy steps resolve the DLLs **by
pattern** (`libcrypto*-x64.dll`, `libssl*-x64.dll`, with the
`-*-x64.dll` suffix preferred) from the detected install root, so the
exact ABI suffix of any future OpenSSL build can never break packaging
again. Both DLLs are shipped **app-local** (the app directory is
searched before System32), so no system OpenSSL is required. The
updater's Ed25519 verification (`find_package(OpenSSL 3.0 REQUIRED)`,
EVP API) is satisfied by exactly these binaries.

**CI guard:** `audit_pe_deps.ps1` fails the build if
`libcrypto*-x64.dll` or `libssl*-x64.dll` is missing from the deploy
root, and the recursive import walk proves `nor-browser.exe`'s import
of the crypto DLLs resolves app-locally.

### 2.2 `VCRUNTIME140_1.dll missing` / `MSVCP140.dll missing`

**Root cause (the real one, found by this audit):** `windeployqt
--compiler-runtime` stages Microsoft's **official redistributable
installer** (`vc_redist.x64.exe` — confirmed present in the bundle)
into the deployment tree *instead of copying the runtime DLLs*
app-locally. The v1.3.0 `.iss` copied that bootstrapper into the
program folder as a dead file and **never executed it**. Consequences:

- On a machine with the VC++ runtime already installed (all GitHub
  runner images), everything works — CI was green.
- On a clean Windows machine **without** the runtime, `nor-browser.exe`
  and every `Qt6*.dll` fail to load with exactly the reported
  `VCRUNTIME140_1.dll` / `MSVCP140.dll` errors — the DLLs are system
  components that the redist would have installed.

**Fix (this branch):** `packaging/windows/nor-browser.iss` now
implements the full prerequisite contract:

- `vc_redist.x64.exe` is staged to `{tmp}` (and **excluded** from the
  program-folder copy via `Excludes`), so the bootstrapper no longer
  litters the installation.
- `IsVCRedistInstalled()` probes the registry
  (`HKLM\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64`,
  both 32/64-bit views): the 14.x runtime line is binary-compatible
  across every MSVC 14.x toolset (14.52 here), so `Installed=1` is a
  sufficient detection — matching Microsoft's own guidance that any
  2015-2022 redistributable satisfies older-built binaries.
- `PrepareToInstall()` runs **before the application files are
  copied**: if the runtime is missing it executes
  `vc_redist.x64.exe /install /quiet /norestart` silently and maps the
  documented exit codes — `0` success; `3010` success with reboot
  required (`NeedsRestart := True`, surfaced by Inno at the end of the
  wizard / as exit code 3010 in silent mode); `1638`/`16386` a
  compatible/newer version already present; **anything else aborts the
  installation with the exact exit code and the manual fallback URL**
  (`https://aka.ms/vs/17/release/vc_redist.x64.exe`) — a failed
  prerequisite is never silently ignored, and the user is never asked
  to pre-install anything by hand.
- A fail-closed re-check re-probes the registry after a claimed
  success; a run that did not register the runtime fails the install.
- Every decision is written to the setup log (`/LOG` lines
  `VC++ runtime: …`), which the CI lifecycle test asserts.

**CI guard:** the recursive PE audit *requires* `vc_redist.x64.exe` in
the deployment root (the installer's prerequisite source) and *fails*
if MSVC runtime DLLs are found app-local (they must come from the
redistributable, keeping the deployment strategy unambiguous). The
lifecycle test asserts the setup log contains the detection line
(`a 14.x x64 redistributable is already installed`) on runners, i.e.
the silent skip path is proven on every build.

### 2.3 Qt WebEngine completeness

`windeployqt` on Qt 6.8.3 ships the full WebEngine set; the workflows
assert the must-have list (`Qt6WebEngineCore.dll`,
`Qt6WebEngineWidgets.dll`, `QtWebEngineProcess.exe`,
`resources\icudtl.dat`, `platforms\qwindows.dll`, the locale
`.pak` packs under `translations\qtwebengine_locales\`) **and** the
recursive import-table audit (below) proves nothing else is missing.
`aqt` module selection explicitly includes `qtwebchannel` and
`qtpositioning` (CMake-config requirements of WebEngineCore), the
gap that previously failed Configure.

## 3. The recursive PE dependency audit (`packaging/windows/audit_pe_deps.ps1`)

Every `.exe`/`.dll` under the deployment root is parsed with
`dumpbin /dependents` (normal **and** delay-load import tables), and
every imported DLL must resolve to one of:

| Resolution | Meaning |
|---|---|
| deployment root (app-local) | shipped inside the installer; the loader finds it next to the exe |
| `%windir%\System32` | an OS component present on every supported Windows (≥ 10.0.17763, the installer's `MinVersion`) |
| `api-ms-*` / `ext-ms-*` API set | resolved by the OS loader (UCRT forwarders etc.) |

Anything unresolved **fails the build** — the exact class of bug that
produced the three historical errors. The audit also enforces the
explicit regression guards of §2.1/§2.2. The audit runs in **all
three** Windows CI jobs (`ci.yml` windows, `windows-build.yml`
windows-rust and windows-builtin), so the Rust configuration, the
BuiltIn fallback configuration and the release pipeline all carry the
same guarantee.

## 4. MSVC runtime deployment strategy (chosen and alternatives)

| Option | Status |
|---|---|
| **Bundle the official x64 redistributable installer; detect; silent-install on demand; handle exit codes 0/3010/1638/16386 and reboot (NeedsRestart)** | **CHOSEN** — implemented in `nor-browser.iss` (§2.2). This is Microsoft's supported primary deployment and keeps the app-folder clean of CRT DLLs. |
| App-local CRT DLL copies (from `%VCToolsRedistDir%`) | Supported by Microsoft, but deliberately NOT used as the primary: it would duplicate the redist mechanism, needs careful DLL-set maintenance per toolset, and the task's preferred strategy is the official installer. Rejected as primary; can be layered later without touching the installer logic (the audit's guard would need relaxing). |
| Requiring the user to install prerequisites manually | **Forbidden by design** — the installer handles everything; failure modes surface as clear, actionable errors. |

## 5. Installer experience checklist (what the installer actually does now)

1. Windows architecture/version check: `ArchitecturesAllowed=x64compatible`
   + `MinVersion=10.0.17763` (Inno refuses older systems with its own
   message).
2. Runtime check: `IsVCRedistInstalled()` registry probe.
3. Missing prerequisite installed silently:
   `vc_redist.x64.exe /install /quiet /norestart`, exit-code mapping,
   reboot handling, fail-closed re-check.
4. Application files deployed to `{autopf}\NOR Browser` (upgrade in
   place via the fixed `AppId`; `CloseApplications` handles a running
   browser).
5. Shortcuts: Start-Menu group + optional desktop-icon task
   (unchecked by default), both verified by the CI lifecycle test.
6. Uninstall entry (registry `…\{AppId}_is1`, DisplayVersion checked
   in CI), uninstaller icon.
7. Launch offer on the final page (`postinstall skipifsilent`).
8. User data (`%LOCALAPPDATA%\NOR\nor-browser`) untouched by install,
   upgrade and uninstall — `[UninstallDelete]` deliberately empty and
   the CI test proves a seeded marker survives uninstallation.

## 6. What CI proves on every build (and what it cannot)

CI now runs, on the exact produced installer artifact:

- install `/VERYSILENT` (with the desktop task) → exit code 0/3010,
- installed-file set + registry entry + both shortcuts + the
  *absence* of `vc_redist.x64.exe` in the program folder,
- the installed browser's `--version` (reports `nor-browser 1.3.0`),
  and a real `--smoke` navigation against the local test server with
  a rendered screenshot,
- uninstall → program files, shortcuts and registry entry removed,
- the seeded user-data marker **survives**.

**Honest limits (stated, not hidden):**

- The *redist-install path* (machine with no VC++ runtime) is
  implemented and exit-code-mapped in the `.iss`, but CI runners always
  have the runtime preinstalled, so CI exercises the detection/skip
  path. Running the install path against a genuinely clean Windows VM
  (no VC++ runtime) is the one recommended manual verification before
  public advertising; the CI-side detection path and the full app
  install/launch/uninstall flow are proven on every build.
- Windows 10 1809→latest behavior of `dumpbin`-based auditing:
  API-set names are excluded from file existence checks by contract
  (they are loader-resolved virtual DLLs) — the audit notes them
  explicitly in its report.

## 7. Evidence index

| Fact | Source |
|---|---|
| Green Windows build + installer on this tree | run 50473121576, job 155738491060 (`Windows (build, test, Rust engine, Inno Setup EXE)` — success), and run 50472053438 before it |
| `libcrypto-3-x64.dll, libssl-3-x64.dll` bundled | the job log (deploy step output) |
| `vc_redist.x64.exe` present in the pre-fix bundle | the job log (Inno `Compressing:` list, 149 files) |
| MSVC toolset 14.52.37025; Rust engine; 15/15 suites | the job log (cl.exe path, configure, CTest output) |
| Installer size 119,762,838 bytes; assets + `SHA256SUMS` in the v1.3.0 draft release | the release page (tag `v1.3.0`) |
| Post-fix: installer lifecycle green | `docs/INSTALLER_TEST_REPORT.md` (the run of this branch) |

---

*SPDX-License-Identifier: GPL-3.0-or-later · SPDX-FileCopyrightText: 2026 The NØR Browser authors*
