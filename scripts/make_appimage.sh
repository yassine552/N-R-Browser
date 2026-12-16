#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/make_appimage.sh — build the NØR Browser AppImage.
#
#   make_appimage.sh <build-dir> <qt-prefix> <version> <out.AppImage> <appimagetool-bin>
#
# Reuses scripts/stage_linux_runtime.sh with root-rel "usr" so the AppDir
# is the same self-contained Qt mini-prefix as the DEB (usr/lib, usr/
# libexec, usr/plugins, usr/resources, usr/translations). The AppImage
# runtime sets $APPIMAGE, which the in-browser updater uses to detect
# the AppImage install channel and update the file in place.
#
# <appimagetool-bin> is the path to an extracted appimagetool binary
# (its sibling mksquashfs/desktop-file-validate are used automatically).
set -eu

BUILD_DIR="${1:?build dir}"
QT_PREFIX="${2:?qt prefix}"
VERSION="${3:?version}"
OUT_APPIMAGE="${4:?output .AppImage path}"
APPIMAGETOOL="${5:?path to extracted appimagetool binary}"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

APPDIR="$WORK/nor-browser.AppDir"
mkdir -p "$APPDIR/usr"

bash "$SCRIPT_DIR/stage_linux_runtime.sh" "$BUILD_DIR" "$APPDIR" "$QT_PREFIX" "$VERSION" "usr"

echo "[appimage] desktop entry + icons at AppDir root"
# Desktop integrators rewrite Exec to the AppImage path; the command
# name must match the binary the runtime launches.
cp "$SRC_ROOT/packaging/linux/nor-browser.desktop" "$APPDIR/nor-browser.desktop"
cp "$SRC_ROOT/packaging/linux/icons/hicolor/256x256/apps/nor-browser.png" \
   "$APPDIR/nor-browser.png"
ln -sf nor-browser.png "$APPDIR/.DirIcon"

echo "[appimage] AppRun"
cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
# NØR Browser AppImage launcher. The AppImage runtime sets $APPIMAGE to
# the file the user launched (used by the in-browser updater to replace
# the file in place on updates).
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$HERE/usr/bin/nor-browser.bin" "$@"
EOF
chmod 755 "$APPDIR/AppRun"

# mktemp-based working directories are 0700; AppImages must be readable
# and executable by every user who is allowed to run them.
chmod -R a+rX "$APPDIR"

echo "[appimage] running appimagetool"
TOOL_DIR="$(dirname "$APPIMAGETOOL")"
mkdir -p "$(dirname "$OUT_APPIMAGE")"
PATH="$TOOL_DIR:$PATH" ARCH=x86_64 "$APPIMAGETOOL" "$APPDIR" "$OUT_APPIMAGE"

echo "[appimage] done: $(du -h "$OUT_APPIMAGE" | awk '{ print $1 }') $OUT_APPIMAGE"
