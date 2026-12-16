#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/stage_linux_runtime.sh — build the self-contained NØR Browser
# Linux runtime tree (Qt 6.8+ + WebEngine + ICU + OpenSSL libs bundled).
#
#   stage_linux_runtime.sh <build-dir> <stage-root> <qt-prefix> <version> <root-rel>
#
#     <build-dir>  dir containing the built `nor-browser` executable
#     <stage-root> empty destination directory (e.g. a deb tree or an AppDir)
#     <qt-prefix>  the Qt installation prefix (aqtinstall layout OR the
#                  distro prefix /usr — the actual paths are discovered
#                  via qmake -query, NOT assumed from the prefix)
#     <version>    application version (CMake project version)
#     <root-rel>   where the app lives inside the package:
#                  "opt/nor-browser" for the DEB, "usr" for the AppImage.
#
# Compatibility wrapper: the same signature and exit contract that
# make_deb.sh / make_appimage.sh have always used, now powered by the
# discovery+closure libraries of scripts/lib/ (see build_deb.sh). This
# fixes the hardcoded aqt-layout assumptions (libexec/resources/
# translations/plugins) that broke staging against the system Qt of
# Debian/PikaOS, and replaces the "prefix membership" library test —
# with prefix=/usr that test matched every system library and copied
# them into the package at random.
set -Eeuo pipefail

BUILD_DIR="${1:?build dir}"
STAGE_ROOT="${2:?stage root}"
QT_PREFIX="${3:?qt prefix}"
VERSION="${4:?version}"
ROOT_REL="${5:?root-rel (opt/nor-browser or usr)}"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

source "$SCRIPT_DIR/lib/deb_common.sh"
source "$SCRIPT_DIR/lib/qt_discovery.sh"
source "$SCRIPT_DIR/lib/stage_runtime.sh"
trap nor_err_trap ERR

NOR_PREFIX_HINT="$QT_PREFIX"
nor_qt_discover
nor_stage_runtime "$BUILD_DIR" "$STAGE_ROOT" "$ROOT_REL" "$VERSION"
