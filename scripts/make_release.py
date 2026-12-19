#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# -*- coding: utf-8 -*-
"""Creates the NØR Browser source archive (release/NOR-Browser-source.zip).

Includes the full source tree plus smoke-test screenshots as evidence,
excluding build outputs, local caches and checkpoint archives.

Usage: scripts/make_release.py [build-dir]   (default: build)
"""
import os
import sys
import zipfile

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), ".."))
RELEASE = os.path.join(ROOT, "release")
ARCHIVE = os.path.join(RELEASE, "NOR-Browser-source.zip")
BUILD = os.path.normpath(os.path.join(ROOT, sys.argv[1] if len(sys.argv) > 1 else "build"))

EXCLUDE_DIRS = {"build", "build-release", "checkpoints", "release", "dist", ".git", "__pycache__", "test-data"}
EXCLUDE_FILES = {".gitignore"}

# Smoke-test screenshots (evidence) copied from the build dir.
SCREENSHOTS = [
    ("smoke-navigation.png", "screenshots/smoke-navigation.png"),
    ("newtab-ar.png", "screenshots/newtab-ar.png"),
    ("newtab-fr.png", "screenshots/newtab-fr.png"),
    # Settings Center (this upgrade): General page, full Privacy &
    # Security page and the Arabic RTL rendering.
    ("chrome-shots/chrome-settings.png", "screenshots/settings-general.png"),
    ("chrome-shots/chrome-settings-privacy.png", "screenshots/settings-privacy.png"),
    ("chrome-shots/chrome-settings-ar.png", "screenshots/settings-ar-rtl.png"),
    ("chrome-shots/chrome-newtab.png", "screenshots/newtab-current.png"),
    # v1.2 upgrade evidence: translation-enabled toolbar + new-tab,
    # the expanded customize panel (categories + fit), the Toolbar and
    # Translation settings sections, and the Arabic RTL toolbar.
    ("shots-v12/chrome-newtab.png", "screenshots/v12-toolbar-newtab.png"),
    ("shots-v12/newtab-customize.png", "screenshots/v12-customize-panel.png"),
    ("shots-v12/chrome-settings.png", "screenshots/v12-settings-toolbar.png"),
    ("shots-v12/chrome-ar.png", "screenshots/v12-arabic-rtl.png"),
]

# Real measured performance numbers (evidence).
EVIDENCE = [
    ("perf-measurements.txt", "perf-measurements.txt"),
    ("BASELINE-v1.0.0.txt", "baseline/BASELINE-v1.0.0.txt"),
]


def main() -> None:
    os.makedirs(RELEASE, exist_ok=True)
    if os.path.exists(ARCHIVE):
        os.remove(ARCHIVE)

    count = 0
    refreshed = {os.path.join("nor-browser", dst)
                 for src, dst in SCREENSHOTS
                 if os.path.exists(os.path.join(BUILD, src))}
    with zipfile.ZipFile(ARCHIVE, "w", zipfile.ZIP_DEFLATED) as zf:
        for dirpath, dirnames, filenames in os.walk(ROOT):
            dirnames[:] = [d for d in dirnames if d not in EXCLUDE_DIRS]
            for name in filenames:
                if name in EXCLUDE_FILES:
                    continue
                if name.endswith(".zip"):
                    continue
                full = os.path.join(dirpath, name)
                rel = os.path.relpath(full, ROOT)
                arcname = os.path.join("nor-browser", rel)
                if arcname in refreshed:
                    continue  # evidence copy below supersedes the stale one
                zf.write(full, arcname)
                count += 1
        seen = set()
        for src, dst in SCREENSHOTS:
            full = os.path.join(BUILD, src)
            if os.path.exists(full):
                arcname = os.path.join("nor-browser", dst)
                seen.add(arcname)
                zf.write(full, arcname)
                count += 1
        for src, dst in EVIDENCE:
            full = os.path.join(BUILD, src)
            if os.path.exists(full):
                zf.write(full, os.path.join("nor-browser", dst))
                count += 1

    size = os.path.getsize(ARCHIVE)
    print(f"wrote {ARCHIVE} ({count} files, {size/1024:.1f} KiB)")

    # verification pass
    with zipfile.ZipFile(ARCHIVE) as zf:
        names = zf.namelist()
        bad = zf.testzip()
        assert bad is None, f"corrupt member: {bad}"
        required = [
            "nor-browser/CMakeLists.txt",
            "nor-browser/src/app/main.cpp",
            "nor-browser/src/app/BrowserWindow.cpp",
            "nor-browser/src/app/BrowserApplication.cpp",
            "nor-browser/src/app/BrowserApplicationSmoke.cpp",
            "nor-browser/src/adblock/FilterRule.cpp",
            "nor-browser/src/adblock/RustAdblockBackend.cpp",
            "nor-browser/src/adblock/AdBlockClient.cpp",
            "nor-browser/src/adblock/FilterListManager.cpp",
            "nor-browser/src/ui/AddressBarSuggestions.cpp",
            "nor-browser/src/ui/UiContext.h",
            "nor-browser/src/ui/SettingsDialog.cpp",
            "nor-browser/src/engine/ProfileManager.cpp",
            "nor-browser/src/downloads/DownloadManager.cpp",
            "nor-browser/src/data/HistoryStore.cpp",
            "nor-browser/src/privacy/RequestInterceptor.cpp",
            "nor-browser/src/core/AppConfig.cpp",
            "nor-browser/src/core/CMakeLists.txt",
            "nor-browser/src/data/CMakeLists.txt",
            "nor-browser/src/adblock/CMakeLists.txt",
            "nor-browser/src/privacy/CMakeLists.txt",
            "nor-browser/src/downloads/CMakeLists.txt",
            "nor-browser/src/ui/CMakeLists.txt",
            "nor-browser/src/engine/CMakeLists.txt",
            "nor-browser/src/app/CMakeLists.txt",
            "nor-browser/docs/ARCHITECTURE.md",
            "nor-browser/docs/MODULES.md",
            "nor-browser/docs/BUILD.md",
            "nor-browser/adblock-sys/Cargo.toml",
            "nor-browser/adblock-sys/src/lib.rs",
            "nor-browser/adblock-sys/include/nor_adblock.h",
            "nor-browser/THIRD_PARTY_NOTICES.md",
            "nor-browser/docs/DEPENDENCIES.md",
            "nor-browser/resources/fonts/OFL.txt",
            "nor-browser/resources/backgrounds/README.md",
            "nor-browser/translations/nor-browser_ar.ts",
            "nor-browser/translations/nor-browser_fr.ts",
            "nor-browser/resources/filters/starter-blocklist.txt",
            "nor-browser/tests/fixtures/filterlists/easylist.txt",
            "nor-browser/tests/fixtures/filterlists/easyprivacy.txt",
            "nor-browser/tests/tst_adblock.cpp",
            "nor-browser/tests/tst_rustengine.cpp",
            "nor-browser/tests/tst_filterlists.cpp",
            "nor-browser/tests/tst_autocomplete.cpp",
            "nor-browser/tests/scripts/testserver.py",
            "nor-browser/docs/ADBLOCK_ENGINE.md",
            "nor-browser/docs/KNOWN_LIMITATIONS.md",
            "nor-browser/docs/WINDOWS_BUILD.md",
            "nor-browser/docs/P1_IMPLEMENTATION_REPORT.md",
            "nor-browser/INSTALLER_UPDATE_REPORT.md",
            "nor-browser/packaging/linux/nor-browser.desktop",
            "nor-browser/packaging/linux/nor-browser.appdata.xml",
            "nor-browser/packaging/windows/nor-browser.rc.in",
            "nor-browser/packaging/windows/nor-browser.iss",
            "nor-browser/packaging/windows/audit_pe_deps.ps1",
            "nor-browser/packaging/windows/finalize_deploy.ps1",
            "nor-browser/packaging/windows/test_installer_lifecycle.ps1",
            "nor-browser/docs/WINDOWS_INSTALLER_AUDIT.md",
            "nor-browser/docs/INSTALLER_TEST_REPORT.md",
            "nor-browser/src/updater/SemVer.h",
            "nor-browser/src/updater/SemVer.cpp",
            "nor-browser/src/updater/Ed25519Verifier.h",
            "nor-browser/src/updater/Ed25519Verifier.cpp",
            "nor-browser/src/updater/ReleaseSigningKey.h",
            "nor-browser/src/updater/UpdaterService.h",
            "nor-browser/src/updater/UpdaterService.cpp",
            "nor-browser/src/ui/UpdateDialog.h",
            "nor-browser/src/ui/UpdateDialog.cpp",
            "nor-browser/tests/tst_updater.cpp",
            "nor-browser/scripts/stage_linux_runtime.sh",
            "nor-browser/scripts/make_deb.sh",
            "nor-browser/scripts/make_appimage.sh",
            "nor-browser/scripts/sign_release.sh",
            "nor-browser/scripts/generate_signing_key.sh",
            "nor-browser/.github/workflows/ci.yml",
            "nor-browser/LICENSE",
        ]
        missing = [r for r in required if r not in names]
        assert not missing, f"missing from archive: {missing}"
        print(f"verified: {len(names)} members, all {len(required)} required files present")


if __name__ == "__main__":
    main()
