#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/make_deb.sh — build the NØR Browser DEB package.
#
#   make_deb.sh <build-dir> <qt-prefix> <version> <output.deb>
#
# Layout (self-contained: the app + its Qt runtime live in /opt, so the
# same package works across Debian 12/13 and Ubuntu/PikaOS regardless of
# the distribution's own Qt version):
#
#   /opt/nor-browser/bin/nor-browser(.bin + qt.conf launcher)
#   /opt/nor-browser/{lib,libexec,plugins,resources,translations}
#   /usr/bin/nor-browser                  -> launcher symlink
#   /usr/share/applications/nor-browser.desktop
#   /usr/share/metainfo/nor-browser.appdata.xml
#   /usr/share/icons/hicolor/*/nor-browser.png
#   /usr/share/doc/nor-browser/{copyright,LICENSE,THIRD_PARTY_NOTICES.md,OFL.txt}
#
# Depends is COMPUTED from the staged binaries' actual system-library
# closure (dpkg -S), not guessed. User data (~/.local/share/NOR/nor-browser)
# is never touched by install, upgrade or removal.
set -eu

BUILD_DIR="${1:?build dir}"
QT_PREFIX="${2:?qt prefix}"
VERSION="${3:?version}"
OUT_DEB="${4:?output .deb path}"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# Shared dpkg helpers (owner extraction with diversion handling, package
# name validation, t64 normalization) — the SAME implementation the
# canonical build_deb.sh pipeline uses, so both packaging paths resolve
# dependencies identically.
# shellcheck source=lib/deb_common.sh
source "$SCRIPT_DIR/lib/deb_common.sh"

TREE="$WORK/tree"
mkdir -p "$TREE"

bash "$SCRIPT_DIR/stage_linux_runtime.sh" "$BUILD_DIR" "$TREE" "$QT_PREFIX" "$VERSION" "opt/nor-browser"

# ---------------------------------------------------------- system integration
echo "[deb] desktop entry, icons, metainfo, docs"
mkdir -p "$TREE/usr/bin" \
         "$TREE/usr/share/applications" \
         "$TREE/usr/share/metainfo" \
         "$TREE/usr/share/doc/nor-browser"
ln -s /opt/nor-browser/bin/nor-browser "$TREE/usr/bin/nor-browser"

sed 's|^Exec=nor-browser |Exec=/opt/nor-browser/bin/nor-browser |; s|^Exec=nor-browser$|Exec=/opt/nor-browser/bin/nor-browser|' \
    "$SRC_ROOT/packaging/linux/nor-browser.desktop" \
    > "$TREE/usr/share/applications/nor-browser.desktop"
cp "$SRC_ROOT/packaging/linux/nor-browser.appdata.xml" \
   "$TREE/usr/share/metainfo/nor-browser.appdata.xml"

for size in 16 22 24 32 48 64 128 256; do
    d="$TREE/usr/share/icons/hicolor/${size}x${size}/apps"
    mkdir -p "$d"
    cp "$SRC_ROOT/packaging/linux/icons/hicolor/${size}x${size}/apps/nor-browser.png" "$d/"
done

cp "$SRC_ROOT/LICENSE"                 "$TREE/usr/share/doc/nor-browser/LICENSE"
cp "$SRC_ROOT/THIRD_PARTY_NOTICES.md"  "$TREE/usr/share/doc/nor-browser/THIRD_PARTY_NOTICES.md"
cp "$SRC_ROOT/resources/fonts/OFL.txt" "$TREE/usr/share/doc/nor-browser/OFL.txt"
cat > "$TREE/usr/share/doc/nor-browser/copyright" <<EOF
Format: https://www.debian.org/doc/packaging-manuals/copyright-file/1.0/
Upstream-Name: NØR Browser
Source: https://github.com/yassine552/N-R-Browser

Files: *
Copyright: 2026 The NØR Browser authors
License: GPL-3.0-or-later
 On Debian systems the full text is available at
 /usr/share/doc/nor-browser/LICENSE.

Files: /opt/nor-browser/lib/libQt6*.so* /opt/nor-browser/libexec/QtWebEngineProcess
Copyright: The Qt Company Ltd and contributors
License: LGPL-3.0-or-later / GPL-3.0-or-later (module-dependent)
 The Qt libraries are redistributed unmodified in binary form as
 permitted by their licenses; sources are available at
 https://www.qt.io and in the corresponding release archives.

Files: /opt/nor-browser/lib/libcrypto.so.3 /opt/nor-browser/lib/libssl.so.3
Copyright: The OpenSSL Project Authors
License: Apache-2.0
 Redistribution permitted; see THIRD_PARTY_NOTICES.md.

Files: /opt/nor-browser/lib/libicu*.so*
Copyright: Unicode, Inc. and others
License: ICU License (unicode license)
 See THIRD_PARTY_NOTICES.md.
EOF

# ----------------------------------------------------------------- Depends
echo "[deb] computing Depends from the staged runtime"
export LD_LIBRARY_PATH="$TREE/opt/nor-browser/lib"
alllibs="$(mktemp)"
for elf in \
    "$TREE/opt/nor-browser/bin/nor-browser.bin" \
    "$TREE/opt/nor-browser/libexec/QtWebEngineProcess" \
    "$TREE/opt/nor-browser/lib/"*.so* \
    "$TREE/opt/nor-browser/plugins"/*/*.so; do
    [ -e "$elf" ] || continue
    # System dependencies only: staged Qt libs resolve to /opt through
    # LD_LIBRARY_PATH and are filtered out below.
    ldd "$elf" 2>/dev/null | awk '/=> \// { print $3 }' >> "$alllibs" || true
    ldd "$elf" 2>/dev/null | awk '/^\// { print $1 }' >> "$alllibs" || true
done
deps="$(mktemp)"
unowned_list="$(mktemp)"
sorted_libs="$(mktemp)"
sort -u "$alllibs" > "$sorted_libs"
# The loop runs in the MAIN shell (input redirect, no pipeline) so an
# error can `exit 1` the script — under `set -eu` without pipefail an
# `exit` inside a pipeline segment would only end that subshell and the
# failure would be silently swallowed.
while read -r lib; do
    case "$lib" in
        /opt/*) continue ;;  # bundled (already staged)
    esac
    real="$(readlink -f "$lib" 2>/dev/null || echo "$lib")"
    case "$real" in
        /lib/*|/usr/lib/*) ;;
        *) continue ;;
    esac
    # Diversion-aware owner resolution (shared deb_common.sh): the old
    # `dpkg -S "$real" | head -1 | cut -d: -f1` picked the diversion
    # NOTICE line dpkg-query prints first and lost the multiarch
    # qualifier. Unknown owners are recorded, never silently dropped.
    rc=0
    nor_dpkg_find_owner "$(basename -- "$lib")" "$real" "$lib" || rc=$?
    if [ "$rc" -eq 2 ]; then
        printf '[deb] ERROR: dpkg -S emitted an invalid package-name token while resolving %s. Refusing to write garbage into Depends.\n' "$lib" >&2
        exit 1
    elif [ "$rc" -eq 0 ]; then
        pkg="$(nor_pick_owner)"
        if [ -n "$pkg" ]; then
            echo "$pkg" >> "$deps"
        fi
    else
        echo "$real" >> "$unowned_list"
    fi
done < "$sorted_libs"
rm -f "$alllibs" "$sorted_libs"
if [ -s "$unowned_list" ]; then
    printf '[deb] ERROR: cannot compute Depends — these system libraries are not owned by any\ndpkg package on this machine:\n' >&2
    sed 's/^/  /' "$unowned_list" >&2
    printf 'Install them from your distribution and re-run.\n' >&2
    exit 1
fi
rm -f "$unowned_list"

# Normalize package names across the t64 transition (Debian 13 vs 12 /
# Ubuntu / PikaOS): emit alternations so the same DEB satisfies both.
normalize() {
    case "$1" in
        libasound2|libasound2t64) echo "libasound2 | libasound2t64" ;;
        libcups2|libcups2t64)     echo "libcups2 | libcups2t64" ;;
        libatk1.0-0|libatk1.0-0t64) echo "libatk1.0-0 | libatk1.0-0t64" ;;
        libatk-bridge2.0-0|libatk-bridge2.0-0t64) echo "libatk-bridge2.0-0 | libatk-bridge2.0-0t64" ;;
        libgtk-3-0|libgtk-3-0t64) echo "libgtk-3-0 | libgtk-3-0t64" ;;
        libpng16-16|libpng16-16t64) echo "libpng16-16 | libpng16-16t64" ;;
        libglib2.0-0|libglib2.0-0t64) echo "libglib2.0-0 | libglib2.0-0t64" ;;
        libharfbuzz0b|libharfbuzz0b-*) echo "libharfbuzz0b" ;;
        *) echo "$1" ;;
    esac
}
# Supplemental xcb-platform stack: required by the bundled Qt xcb
# platform plugin but possibly invisible to the computed closure on
# exotic build hosts. LIBRARY BASE names, NOT package names: each is
# resolved to its owning binary package through the dpkg database
# (nor_dpkg_resolve_libbase, shared with build_deb.sh). Writing the
# base names verbatim produced the reported
#   nor-browser : Depends: libxkbcommon-x11 but it is not installable
# because the SONAME base is not a package — the owner of
# libxkbcommon-x11.so.0 is libxkbcommon-x11-0. Names are never
# guessed; an unresolvable entry stops the build instead of being
# silently omitted. (Main-shell loop again: an `exit 1` inside the
# `{ ...; } | sort` pipeline segment would be swallowed by `set -eu`
# without pipefail, so the resolution happens BEFORE the piped
# assembly.)
supp="$(mktemp)"
for extra in libxcb-cursor libxcb-icccm libxcb-image libxcb-keysyms \
             libxcb-render-util libxcb-xkb libxkbcommon-x11 libxkbcommon; do
    rc=0
    nor_dpkg_resolve_libbase "$extra" || rc=$?
    if [ "$rc" -eq 2 ]; then
        printf '[deb] ERROR: dpkg -S emitted an invalid package-name token while resolving the supplemental library %s. Refusing to write garbage into Depends.\n' "$extra" >&2
        exit 1
    elif [ "$rc" -ne 0 ]; then
        printf '[deb] ERROR: cannot resolve the supplemental xcb-stack library %s to an owning package (dpkg -S "*/%s.so.*" gave no runtime owner). Guessing a package name is forbidden (the libxkbcommon-x11 bug) and silently omitting a runtime dependency ships a broken package — install the library runtime package and rebuild.\n' "$extra" "$extra" >&2
        exit 1
    fi
    echo "$(nor_pick_owner)" >> "$supp"
done
DEPENDS="$( { while read -r p; do normalize "$p"; done < "$deps"; cat "$supp"; } \
    | sort -u | tr '\n' ',' | sed 's/,$//' )"
rm -f "$supp" "$deps"
echo "[deb] Depends: $DEPENDS"

# ------------------------------------------------------------------ DEBIAN
INSTALLED_SIZE_KB="$(du -sk "$TREE" | awk '{ print $1 }')"
mkdir -p "$TREE/DEBIAN"
cat > "$TREE/DEBIAN/control" <<EOF
Package: nor-browser
Version: $VERSION
Section: web
Priority: optional
Architecture: amd64
Installed-Size: $INSTALLED_SIZE_KB
Maintainer: The NØR Browser authors <https://github.com/yassine552/N-R-Browser>
Depends: $DEPENDS
Homepage: https://github.com/yassine552/N-R-Browser
Description: Private-by-design web browser (Qt WebEngine)
 NØR Browser requires no account, has no telemetry, and keeps all your
 data on your own device. Built-in ad and tracker blocking, Safe
 Browsing category blocking, fingerprint shielding, private windows and
 a cryptographically verified in-app updater. Ships its own Qt runtime
 (works across Debian 12/13 and Ubuntu/PikaOS-based systems).
EOF

cat > "$TREE/DEBIAN/postinst" <<'EOF'
#!/bin/sh
# Refresh desktop/icon caches after install. NEVER touches user data.
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications 2>/dev/null || true
fi
if [ -d /usr/share/icons/hicolor ] && command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor 2>/dev/null || true
fi
exit 0
EOF

cat > "$TREE/DEBIAN/postrm" <<'EOF'
#!/bin/sh
# Refresh caches after removal. User data (~/.local/share/NOR/nor-browser)
# is deliberately NEVER removed — it belongs to the user, not the package.
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications 2>/dev/null || true
fi
if [ -d /usr/share/icons/hicolor ] && command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor 2>/dev/null || true
fi
exit 0
EOF
chmod 755 "$TREE/DEBIAN/postinst" "$TREE/DEBIAN/postrm"

# md5sums over the installed tree (excluding the control dir).
( cd "$TREE" && find . -type f -not -path "./DEBIAN/*" -print0 \
    | xargs -0 md5sum ) > "$TREE/DEBIAN/md5sums"

echo "[deb] building $OUT_DEB"
mkdir -p "$(dirname "$OUT_DEB")"
# --root-owner-group: ownership is normalized to root:root without
# requiring real-root packaging (the CI container runs as root anyway).
dpkg-deb --root-owner-group --build "$TREE" "$OUT_DEB"
echo "[deb] done: $(du -h "$OUT_DEB" | awk '{ print $1 }') $OUT_DEB"
