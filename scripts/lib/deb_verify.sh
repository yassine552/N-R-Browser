#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/lib/deb_verify.sh — post-packaging verification of a built DEB.
#
#   nor_verify_deb <deb> [expected-version] [expected-arch]
#
# Runs the full acceptance battery WITHOUT rebuilding or installing:
#   1. dpkg-deb --info parses; control fields are sane.
#   2. Contents: every required runtime file is inside the package.
#   3. No broken symlinks (every link target exists in the package).
#   4. Extraction: .pak resources, locales, required plugins, both
#      qt.conf files, ELF resolve-invariant for every bundled library.
#   5. RPATH/RUNPATH scan for leaked build-machine paths (warning).
#   6. Text-file scan for build-tree path leaks (warning).
#   7. Size/count summary.
#
# Failures (F) abort with a non-zero exit; warnings (W) are reported
# and appended to NOR_REPORT when set.
#
# This file is sourced, never executed.

nor_verify_deb() {
    local DEB="${1:?deb path}"
    local WANT_VER="${2:-}"
    local WANT_ARCH="${3:-}"
    [ -f "$DEB" ] || nor_die 1 "no such DEB: '$DEB' (build it first)."

    local fails=0 warns=0
    local X="$(mktemp -d)"
    local CTRL="$X/control"
    mkdir -p "$CTRL"
    trap 'rm -rf "$X"' RETURN

    _nv_fail() { printf '[check] FAIL: %s\n' "$*" >&2; fails=$((fails + 1)); }
    _nv_warn() { printf '[check] WARN: %s\n' "$*" >&2; warns=$((warns + 1)); }
    _nv_ok()   { printf '[check] ok:   %s\n' "$*"; }

    # ---------------------------------------------------------- 1. metadata
    nor_log "verifying $DEB"
    if ! dpkg-deb --info -- "$DEB" > "$CTRL/info" 2>&1; then
        _nv_fail "dpkg-deb --info could not parse the package."
    else
        _nv_ok "dpkg-deb --info parses"
    fi
    local ctl="$CTRL/info"
    # dpkg-deb --info prints the control fields indented by one space.
    grep -qE '^[[:space:]]*Package: nor-browser$' "$ctl" || _nv_fail "Package field is not 'nor-browser'."
    local got_ver got_arch
    got_ver="$(sed -n 's/^[[:space:]]*Version: //p' "$ctl" | head -1)"
    got_arch="$(sed -n 's/^[[:space:]]*Architecture: //p' "$ctl" | head -1)"
    [ -n "$got_ver" ] || _nv_fail "Version field missing."
    [ -n "$got_arch" ] || _nv_fail "Architecture field missing."
    if [ -n "$WANT_VER" ] && [ "$got_ver" != "$WANT_VER" ]; then
        _nv_fail "Version '$got_ver' != expected '$WANT_VER'."
    fi
    if [ -n "$WANT_ARCH" ] && [ "$got_arch" != "$WANT_ARCH" ]; then
        _nv_fail "Architecture '$got_arch' != expected '$WANT_ARCH'."
    fi
    grep -qE '^[[:space:]]*Depends: .+' "$ctl" || _nv_fail "Depends field missing/empty."
    grep -qE '^[[:space:]]*Maintainer: .+' "$ctl" || _nv_fail "Maintainer field missing."
    grep -qE '^[[:space:]]*Installed-Size: [0-9]+$' "$ctl" || _nv_fail "Installed-Size field missing/invalid."
    _nv_ok "control fields (version=$got_ver arch=$got_arch)"

    # ---------------------------------------------------------- 2. contents
    dpkg-deb --contents -- "$DEB" > "$CTRL/contents" 2>&1 || true
    local c="$CTRL/contents"
    local f
    for f in \
        ./opt/nor-browser/bin/nor-browser \
        ./opt/nor-browser/bin/nor-browser.bin \
        ./opt/nor-browser/bin/qt.conf \
        ./opt/nor-browser/libexec/QtWebEngineProcess \
        ./opt/nor-browser/libexec/qt.conf \
        ./opt/nor-browser/plugins/platforms/libqxcb.so \
        ./opt/nor-browser/plugins/tls/libqopensslbackend.so \
        ./opt/nor-browser/plugins/sqldrivers/libqsqlite.so \
        ./opt/nor-browser/lib/libQt6Svg.so.6 \
        ./usr/bin/nor-browser \
        ./usr/share/applications/nor-browser.desktop \
        ./usr/share/metainfo/nor-browser.appdata.xml \
        ./usr/share/doc/nor-browser/copyright; do
        # Regular files end the listing line; symlinks end with
        # "-> <target>", so accept an optional arrow suffix.
        grep -qE " ${f}( -> .*)?\$" "$c" || _nv_fail "package does not contain '$f'."
    done
    # The reported bug, structurally: a packaged "iconengines/libqsvg.so"
    # is a file that exists in NO Qt distribution (Qt's icon engine is
    # iconengines/libqsvgicon.so; the image-format plugin libqsvg.so
    # belongs to imageformats/ and Debian ships it in qt6-svg-plugins).
    # The browser needs NEITHER: it renders its icons in-process through
    # the libQt6Svg.so.6 LIBRARY (checked in the list above). A stray
    # iconengines/libqsvg.so inside a package is a mis-copied plugin.
    if grep -qE " ./opt/nor-browser/plugins/iconengines/libqsvg\.so( -> .*)?\$" "$c"; then
        _nv_fail "package contains plugins/iconengines/libqsvg.so — nonexistent in any Qt distribution (plugin kind mix-up)."
    fi
    _nv_ok "essential files present (SVG via bundled libQt6Svg.so.6, no bogus iconengines plugin)"

    local pak_count loc_count icon_count
    pak_count="$(grep -c 'opt/nor-browser/resources/.*\.pak' "$c" || true)"
    loc_count="$(grep -c 'opt/nor-browser/translations/qtwebengine_locales/.*\.pak' "$c" || true)"
    icon_count="$(grep -c 'usr/share/icons/hicolor/.*/apps/nor-browser.png' "$c" || true)"
    [ "${pak_count:-0}" -ge 1 ] || _nv_fail "no WebEngine .pak resources in the package."
    [ "${loc_count:-0}" -ge 1 ] || _nv_fail "no qtwebengine_locales .pak files in the package."
    [ "${icon_count:-0}" -ge 8 ]  || _nv_fail "expected 8 hicolor icon sizes, found ${icon_count:-0}."
    _nv_ok "resources=$pak_count paks, locales=$loc_count paks, icons=$icon_count"

    # Qt runtime actually bundled (the self-containment claim):
    local qtlib_count
    qtlib_count="$(grep -c 'opt/nor-browser/lib/libQt6.*\.so' "$c" || true)"
    [ "${qtlib_count:-0}" -ge 5 ] || _nv_fail "only ${qtlib_count:-0} Qt libraries bundled — the package cannot be self-contained."
    _nv_ok "bundled Qt libraries: $qtlib_count"

    # ---------------------------------------------------- 3. symlink targets
    # Every symlink in the package must point at a path that exists in
    # the same package (or an absolute system path that is part of the
    # package layout).
    local link target
    while IFS= read -r line; do
        link="$(printf '%s' "$line" | awk '{print $NF}')"
        target="$(printf '%s' "$line" | sed -n 's/.* link to \(.*\)$/\1/p')"
        [ -n "$target" ] || continue
        case "$target" in
            /opt/nor-browser/*) ;;
            *) _nv_fail "symlink '$link' points outside the package ('$target')."; continue ;;
        esac
        grep -q " ${target}\$" "$c" || _nv_fail "broken symlink '$link' -> '$target'."
    done < <(grep ' link to ' "$c" || true)
    _nv_ok "symlinks resolve inside the package"

    # ------------------------------------------------------ 4. extraction checks
    dpkg-deb -x -- "$DEB" "$X/root" 2>/dev/null || _nv_fail "dpkg-deb -x failed to extract."
    dpkg-deb -e -- "$DEB" "$CTRL/debian" 2>/dev/null || _nv_fail "dpkg-deb -e failed to extract control."
    [ -x "$CTRL/debian/postinst" ] || _nv_fail "postinst missing or not executable."
    [ -x "$CTRL/debian/postrm" ]  || _nv_fail "postrm missing or not executable."
    grep -q '^[0-9a-f]\{32\}  usr/' "$CTRL/debian/md5sums" 2>/dev/null || _nv_warn "md5sums empty or malformed."
    _nv_ok "maintainer scripts + md5sums"

    # Executables really executable:
    [ -x "$X/root/opt/nor-browser/bin/nor-browser" ]     || _nv_fail "launcher is not executable."
    [ -x "$X/root/opt/nor-browser/libexec/QtWebEngineProcess" ] || _nv_fail "QtWebEngineProcess is not executable."
    [ -x "$X/root/opt/nor-browser/bin/nor-browser.bin" ] || _nv_fail "nor-browser.bin is not executable."

    # qt.conf contents must point at the mini-prefix:
    grep -q '^Prefix=\.\.$' "$X/root/opt/nor-browser/bin/qt.conf" || _nv_fail "bin/qt.conf does not set Prefix=.."
    grep -q '^Prefix=\.\.$' "$X/root/opt/nor-browser/libexec/qt.conf" || _nv_fail "libexec/qt.conf missing (WebEngineProcess path resolution)."
    _nv_ok "qt.conf (bin + libexec)"

    # Qt plugin kinds: a known plugin file in the wrong group directory
    # (libqsvg.so outside imageformats/, libqxcb.so outside platforms/, …)
    # is a never-loadable plugin — the iconengines/libqsvg.so bug class.
    # Same invariant as the staging step, re-applied to the SHIPPED tree.
    if nor_check_plugin_kinds "$X/root/opt/nor-browser/plugins" 2> "$CTRL/plugin_kinds.err"; then
        _nv_ok "plugin kind/group map is consistent"
    else
        cat "$CTRL/plugin_kinds.err" >&2
        _nv_fail "plugin kind mix-up detected inside the package (see messages above)."
    fi

    # -------------------------------------------------- 5. ELF invariant
    # Same invariant as staging: with the bundled lib dir on the library
    # path, every bundle-class SONAME resolves INSIDE the extracted tree
    # and nothing stays unresolved.
    local STAGE_LIB="$X/root/opt/nor-browser/lib"
    local _old_ldlp="${LD_LIBRARY_PATH:-}"
    export LD_LIBRARY_PATH="$STAGE_LIB${_old_ldlp:+:$_old_ldlp}"
    local unresolved=0 misplaced=0 checked_elf=0
    local elf soname respath
    while IFS= read -r elf; do
        nor_is_elf "$elf" || continue
        checked_elf=$((checked_elf + 1))
        while IFS=$'\t' read -r soname respath; do
            [ -n "$soname" ] || continue
            if [ "$respath" = "NOTFOUND" ]; then
                printf '[check] FAIL: unresolved %s needed by %s\n' "$soname" "$elf" >&2
                unresolved=$((unresolved + 1))
                continue
            fi
            if nor_lib_is_bundle_class "$soname"; then
                case "$(nor_realpath "$respath")" in
                    "$STAGE_LIB"|"$STAGE_LIB"/*) ;;
                    *) printf '[check] FAIL: %s resolves to %s (outside the package lib dir)\n' "$soname" "$respath" >&2
                       misplaced=$((misplaced + 1)) ;;
                esac
            fi
        done < <(nor_needed_entries "$elf")
    done < <(find "$X/root/opt/nor-browser" -type f \( -path '*/bin/*' -o -path '*/lib/*' -o -path '*/libexec/*' -o -path '*/plugins/*' \) -print)
    [ "$unresolved" -eq 0 ] || _nv_fail "$unresolved unresolved dependencies in the installed tree."
    [ "$misplaced" -eq 0 ] || _nv_fail "$misplaced bundle-class SONAMEs resolve outside the package — the DEB would use the build machine's Qt."
    _nv_ok "ELF resolve-invariant over $checked_elf files"
    # Restore caller environment.
    if [ -n "$_old_ldlp" ]; then export LD_LIBRARY_PATH="$_old_ldlp"; else unset LD_LIBRARY_PATH; fi

    # ------------------------------------------------ 6. build-path leaks
    # RPATH/RUNPATH entries pointing into the build tree are harmless at
    # runtime (LD_LIBRARY_PATH wins over RUNPATH) but they leak build
    # details and can shadow picks on unusual setups — report them.
    local rp
    while IFS= read -r rp; do
        _nv_warn "RPATH/RUNPATH leak: $rp"
    done < <(find "$X/root/opt/nor-browser" -type f -print0 | xargs -0 -r readelf -d 2>/dev/null \
             | LC_ALL=C sed -n 's/.*(\(RPATH\|RUNPATH\)).*\[\(.*\)\].*/\2/p' \
             | grep -E '/home/|/tmp/|/root/|/build/|/work/|/var/tmp/' || true)
    local leaked
    leaked="$(grep -rIl -e "$SRC_ROOT_ABS" "$X/root" 2>/dev/null | head -5 || true)"
    if [ -n "$leaked" ]; then
        _nv_warn "build-tree path leaked into: $leaked"
    fi
    _nv_ok "leak scan complete"

    # --------------------------------------------------------- 7. summary
    local size_h files
    size_h="$(du -h -- "$DEB" | awk '{ print $1 }')"
    files="$(grep -c '^[^d]' "$c" || true)"
    printf '[check] package: %s (%s, %s files)\n' "$DEB" "$size_h" "${files:-?}"

    if [ -n "${NOR_REPORT:-}" ]; then
        {
            printf '\nVerification (--check)\n'
            printf '  failures: %d\n' "$fails"
            printf '  warnings: %d\n' "$warns"
            printf '  size: %s\n' "$size_h"
            printf '  data files: %s\n' "${files:-?}"
        } >> "$NOR_REPORT"
    fi

    if [ "$fails" -gt 0 ]; then
        nor_die 1 "$fails verification failure(s) — the DEB is NOT releasable."
    fi
    [ "$warns" -eq 0 ] && printf '[check] ALL CHECKS PASSED\n' || printf '[check] PASSED with %d warning(s)\n' "$warns"
}
