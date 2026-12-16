#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/lib/deb_pack.sh — turn a staged package tree into a .deb.
#
#   nor_pack_deb <tree> <src-root> <version> <arch> <out-deb>
#
# Requires the staged tree produced by stage_runtime.sh (the app under
# /opt/nor-browser) and NOR_STAGE_SYSTEM_LIBS (SONAME list of the
# libraries deliberately left to the system). Computes the DEB Depends
# from the ACTUAL staged ELF dependencies via dpkg -S, with t64
# alternations, and refuses to emit a package whose Depends cannot be
# fully computed.
#
# This file is sourced, never executed.

nor_pack_deb() {
    local TREE="${1:?tree}"
    local SRC_ROOT="${2:?src root}"
    local VERSION="${3:?version}"
    local ARCH="${4:?arch}"
    local OUT_DEB="${5:?out deb}"

    local APP_ROOT="$TREE/opt/nor-browser"

    # ---------------------------------------------------- system integration
    nor_log "staging desktop entry, icons, metainfo, docs"
    mkdir -p "$TREE/usr/bin" \
             "$TREE/usr/share/applications" \
             "$TREE/usr/share/metainfo" \
             "$TREE/usr/share/doc/nor-browser"
    ln -s /opt/nor-browser/bin/nor-browser "$TREE/usr/bin/nor-browser"

    sed 's|^Exec=nor-browser |Exec=/opt/nor-browser/bin/nor-browser |; s|^Exec=nor-browser$|Exec=/opt/nor-browser/bin/nor-browser|' \
        "$SRC_ROOT/packaging/linux/nor-browser.desktop" \
        > "$TREE/usr/share/applications/nor-browser.desktop"
    cp -- "$SRC_ROOT/packaging/linux/nor-browser.appdata.xml" \
         "$TREE/usr/share/metainfo/nor-browser.appdata.xml"

    local size
    for size in 16 22 24 32 48 64 128 256; do
        local d="$TREE/usr/share/icons/hicolor/${size}x${size}/apps"
        local icon="$SRC_ROOT/packaging/linux/icons/hicolor/${size}x${size}/apps/nor-browser.png"
        if [ ! -f "$icon" ]; then
            nor_die 1 "icon missing in the source tree: '$icon'."
        fi
        mkdir -p "$d"
        cp -- "$icon" "$d/"
    done

    cp -- "$SRC_ROOT/LICENSE"                 "$TREE/usr/share/doc/nor-browser/LICENSE"
    cp -- "$SRC_ROOT/THIRD_PARTY_NOTICES.md"  "$TREE/usr/share/doc/nor-browser/THIRD_PARTY_NOTICES.md"
    cp -- "$SRC_ROOT/resources/fonts/OFL.txt" "$TREE/usr/share/doc/nor-browser/OFL.txt"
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

    # ---------------------------------------------------------------- Depends
    # Computed from the staged ELF files: every system-library SONAME
    # recorded during the closure (NOR_STAGE_SYSTEM_MAP: soname=path,
    # resolved by ldd during staging) is mapped to its owning package
    # through nor_dpkg_find_owner (deb_common.sh). The old one-liner
    #   dpkg -S "$real" | head -1 | cut -d: -f1
    # broke twice on diverted files: it selected the DIVERSION NOTICE
    # line dpkg-query prints first ("diversion by glx-diversions from"
    # became a "package name" in Depends → dpkg-deb aborted with
    # "invalid syntax after reference to package 'diversion'"), and —
    # even parsing the whole output — a lookup restricted to the resolved
    # realpath returned NO owner at all for diverted files, because
    # dpkg's database lists them under their ORIGINAL path. The shared
    # resolver now tries the ldd-REPORTED path first
    # (NOR_STAGE_SYSPATHS — soname symlinks are installed and owned, e.g.
    # libegl1:amd64 owns /usr/lib/x86_64-linux-gnu/libEGL.so.1), then
    # the realpath, and back-traces diversion notices and
    # dpkg-divert --list to the original path; every token is validated
    # as a real Debian package name (multiarch qualifiers accepted and
    # stripped) and garbage HARD-FAILS the build. Among co-owners the
    # first NON-dev package is picked (nor_pick_owner): a runtime
    # library never pulls -dev into Depends. The SUPPLEMENTAL xcb stack
    # below is likewise resolved through the dpkg database
    # (nor_dpkg_resolve_libbase) — a package name is never guessed by
    # stripping .so suffixes (the reported "Depends: libxkbcommon-x11"
    # failure: the owning package is libxkbcommon-x11-0). Bundled
    # classes were copied into /opt and are intentionally NOT in
    # Depends. GL/EGL stay system dependencies — they are never
    # bundled to dodge a resolution failure. No ldconfig dependency:
    # it is not on every user's PATH.
    nor_log "computing Depends from the staged runtime"
    local unowned=() pkg pkgs=() soname path real orig entry rc
    local -A seen_pkg=()
    local -A syssrc=()   # soname -> ldd-reported path (diversion-aware lookup)
    for entry in ${NOR_STAGE_SYSPATHS[@]+"${NOR_STAGE_SYSPATHS[@]}"}; do
        [ -n "$entry" ] || continue
        syssrc["${entry%%=*}"]="${entry#*=}"
    done
    for entry in "${NOR_STAGE_SYSTEM_MAP[@]}"; do
        soname="${entry%%=*}"
        path="${entry#*=}"
        [ -n "$soname" ] && [ -n "$path" ] || continue
        real="$(nor_realpath "$path")"
        orig="${syssrc[$soname]:-}"
        rc=0
        nor_dpkg_find_owner "$soname" "$real" "$orig" || rc=$?
        if [ "$rc" -eq 2 ]; then
            nor_die 1 "dpkg -S emitted a token that is not a valid Debian package name while resolving '$soname' ($real) — see the error above. Refusing to write garbage into Depends (the reported 'diversion by glx-diversions from' bug)."
        elif [ "$rc" -ne 0 ]; then
            unowned+=("$soname ($real)${orig:+, ldd path: $orig}")
            continue
        fi
        # A file co-owned by several packages is owned by conflicting
        # alternatives: ONE of them becomes the dependency — the first
        # in dpkg order that is not a -dev package (a runtime library
        # never pulls -dev into Depends when a runtime package owns it).
        pkg="$(nor_pick_owner)"
        [ -n "$pkg" ] || nor_die 1 "internal: '$soname' resolved to an owner but nor_pick_owner returned none."
        [ -z "${seen_pkg[$pkg]:-}" ] || continue
        seen_pkg[$pkg]=1
        pkgs+=("$(nor_t64_normalize "$pkg")")
    done
    if [ ${#unowned[@]} -gt 0 ]; then
        nor_die 1 "cannot compute Depends — these system libraries are not owned by any
dpkg package on this machine:
${unowned[*]}
Locally-built/foreign libraries must not be declared silently; install them
from your distribution (or move them into the bundle classes) and re-run."
    fi

    # Supplemental xcb-platform stack: required by the bundled xcb
    # platform plugin but possibly invisible to the computed closure on
    # exotic build hosts. These are LIBRARY BASE NAMES, not package
    # names — each is resolved to its actual owning binary package
    # through the dpkg database (nor_dpkg_resolve_libbase), the same
    # source the closure uses. The reported PikaOS failure
    #   nor-browser : Depends: libxkbcommon-x11 but it is not installable
    # was this very list written VERBATIM as package names: the base
    # name of a SONAME (libxkbcommon-x11.so.0) is not a package — the
    # owner is libxkbcommon-x11-0. Names are never guessed, and an
    # unresolvable entry is never silently omitted: the build stops.
    local extra
    for extra in libxcb-cursor libxcb-icccm libxcb-image libxcb-keysyms \
                 libxcb-render-util libxcb-xkb libxkbcommon-x11 libxkbcommon; do
        rc=0
        nor_dpkg_resolve_libbase "$extra" || rc=$?
        if [ "$rc" -eq 2 ]; then
            nor_die 1 "dpkg -S emitted a token that is not a valid Debian package name while resolving the supplemental library '$extra' — see the error above. Refusing to write garbage into Depends."
        elif [ "$rc" -ne 0 ]; then
            nor_die 1 "cannot resolve the supplemental xcb-stack library '$extra' to an owning package on this machine (dpkg -S '*/$extra.so.*' gave no runtime owner).
Guessing a package name is forbidden (the 'Depends: libxkbcommon-x11' bug) and silently omitting a runtime dependency would ship a broken package — install the library's runtime package (Debian/PikaOS: the libxcb-* / libxkbcommon* runtime packages) and rebuild."
        fi
        pkg="$(nor_pick_owner)"
        [ -n "$pkg" ] || nor_die 1 "internal: supplemental '$extra' resolved but nor_pick_owner returned none."
        pkg="$(nor_t64_normalize "$pkg")"
        [ -z "${seen_pkg[$pkg]:-}" ] || continue
        seen_pkg[$pkg]=1
        pkgs+=("$pkg")
    done
    local DEPENDS
    DEPENDS="$(printf '%s\n' "${pkgs[@]}" | LC_ALL=C sort -u | paste -sd, - | sed 's/,/, /g')"
    [ -n "$DEPENDS" ] || nor_die 1 "computed an EMPTY Depends list — the closure recorded no system libraries, which cannot be right for a desktop browser."
    nor_log "Depends: $DEPENDS"

    # ---------------------------------------------------------------- DEBIAN
    local INSTALLED_SIZE_KB
    INSTALLED_SIZE_KB="$(du -sk --exclude=DEBIAN "$TREE" | awk '{ print $1 }')"
    mkdir -p "$TREE/DEBIAN"
    _nor_control "$TREE/DEBIAN/control" "$VERSION" "$ARCH" "$DEPENDS" "$INSTALLED_SIZE_KB"

    # Final syntax gate BEFORE the expensive full build: dpkg-deb itself
    # parses the generated control on a tiny scratch package, so a bad
    # Depends line (the "diversion by …" bug class) fails HERE with a
    # precise message and the offending file, instead of deep inside the
    # full package build.
    nor_log "validating control file syntax (dpkg-deb scratch build)"
    nor_validate_control_syntax "$TREE/DEBIAN/control" \
        || nor_die 1 "the generated DEBIAN/control failed dpkg-deb syntax validation — the control file was kept at '$TREE/DEBIAN/control' for inspection; fix the computation, do not weaken the check."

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

    # md5sums over the installed tree (regular files only, no ./ prefix).
    ( cd "$TREE" && find . -type f -not -path "./DEBIAN/*" -print0 \
        | xargs -0 -r md5sum | sed 's|  \./|  |' ) > "$TREE/DEBIAN/md5sums"

    nor_log "building $OUT_DEB"
    mkdir -p "$(dirname "$OUT_DEB")"
    # --root-owner-group normalizes ownership to root:root without
    # requiring root rights for packaging.
    dpkg-deb --root-owner-group --build "$TREE" "$OUT_DEB" \
        || nor_die 1 "dpkg-deb --build rejected the package tree — see the dpkg-deb error above."
    nor_log "DEB built: $(du -h -- "$OUT_DEB" | awk '{ print $1 }') $OUT_DEB"

    if [ -n "${NOR_REPORT:-}" ]; then
        {
            printf '\nDEB Depends (computed)\n  %s\n' "$DEPENDS"
            printf 'Installed-Size (KB): %s\n' "$INSTALLED_SIZE_KB"
        } >> "$NOR_REPORT"
    fi
}

_nor_control() {
    local out="$1" version="$2" arch="$3" depends="$4" size="$5"
    {
        printf 'Package: nor-browser\n'
        printf 'Version: %s\n' "$version"
        printf 'Section: web\n'
        printf 'Priority: optional\n'
        printf 'Architecture: %s\n' "$arch"
        printf 'Installed-Size: %s\n' "$size"
        printf 'Maintainer: The NØR Browser authors <https://github.com/yassine552/N-R-Browser>\n'
        # Depends wrapped into RFC-822 continuation lines when long:
        # first chunk plain, every following chunk indented one space.
        printf 'Depends: '
        printf '%s' "$depends" | fold -s -w 880 \
            | awk 'NR==1 { printf "%s\n", $0; next } { printf " %s\n", $0 }'
        printf 'Homepage: https://github.com/yassine552/N-R-Browser\n'
        printf 'Description: Private-by-design web browser (Qt WebEngine)\n'
        printf ' NØR Browser requires no account, has no telemetry, and keeps all your\n'
        printf ' data on your own device. Built-in ad and tracker blocking, Safe\n'
        printf ' Browsing category blocking, fingerprint shielding, private windows and\n'
        printf ' a cryptographically verified in-app updater. Ships its own Qt runtime\n'
        printf ' (works across Debian 12/13 and Ubuntu/PikaOS-based systems).\n'
    } > "$out"
}
