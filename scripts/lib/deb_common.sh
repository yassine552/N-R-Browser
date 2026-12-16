#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/lib/deb_common.sh — shared helpers for the NØR Browser DEB
# packaging system (build_deb.sh and its libraries).
#
# Contract: the caller runs under `set -Eeuo pipefail`; this library
# only provides logging, error reporting and small utilities. Every
# helper is path-safe (works with spaces in paths).
#
# This file is sourced, never executed.

# ---------------------------------------------------------------- logging ---
nor_log()  { printf '[nor]  %s\n' "$*"; }
nor_note() { printf '[nor]  · %s\n' "$*"; }
nor_warn() { printf '[nor]  WARNING: %s\n' "$*" >&2; }

nor_die() {
    # nor_die <exit-code> <message...> — message goes to stderr.
    local code="$1"; shift
    printf '[nor]  ERROR: %s\n' "$*" >&2
    exit "$code"
}

# Error trap: prints WHERE the unexpected failure happened before the
# shell exits, which matters inside sourced libraries.
nor_err_trap() {
    local rc=$?
    local frame=0
    local where=""
    while caller $frame >/dev/null 2>&1; do
        where="$(caller $frame)${where:+ <- }$where"
        frame=$((frame + 1))
        [ $frame -gt 6 ] && break
    done
    printf '[nor]  ERROR: command failed (exit %d) at: %s\n' "$rc" "$where" >&2
    exit "$rc"
}

# ------------------------------------------------------------ small utils ---
nor_realpath() { readlink -f -- "$1" 2>/dev/null || printf '%s\n' "$1"; }

# nor_path_under <path> <prefix> — true if <path> is under <prefix>
# (both are canonicalized first). Path-safe.
nor_path_under() {
    local pfx rp
    pfx="$(nor_realpath "$1")"
    rp="$(nor_realpath "$2")"
    [ -n "$pfx" ] && [ -n "$rp" ] || return 1
    case "$rp" in
        "$pfx")            return 0 ;;
        "$pfx"/*)          return 0 ;;
        *)                 return 1 ;;
    esac
}

# nor_join_comma <list...> — "a, b, c"
nor_join_comma() { local IFS=', '; printf '%s' "$*"; }

nor_arch() { dpkg --print-architecture 2>/dev/null; }

# --------------------------------------------------- dependency classifier ---
# The single most important fix over the old stage_linux_runtime.sh:
# libraries are classified by their SONAME, NOT by "does the resolved
# path live under $QT_PREFIX". With the system Qt (prefix /usr) the old
# prefix test matched EVERYTHING under /usr — libc, libGL, libX11 — and
# copied random system libraries into the package.
#
# Classes:
#   bundle-qt       — libQt6*.so*          shipped in /opt/nor-browser/lib
#   bundle-icu      — libicu*.so*           (WebEngine needs it; the SONAME
#                                           churns across distro releases,
#                                           so one package cannot Depends on
#                                           the right libicuNN for all)
#   bundle-openssl  — libcrypto.so.* libssl.so.* (updater Ed25519 checks;
#                                           project decision, documented in
#                                           docs/BUILD.md)
#   system          — everything else: stay on the target system and go
#                     into the DEB Depends (X11/GL/EGL/ALSA/wayland/…).
nor_classify_lib() {
    local soname="$1"
    case "$soname" in
        libQt6*.so*)            printf 'bundle-qt' ;;
        libicu*.so*)            printf 'bundle-icu' ;;
        libcrypto.so.[0-9]*)    printf 'bundle-openssl' ;;
        libssl.so.[0-9]*)       printf 'bundle-openssl' ;;
        *)                      printf 'system' ;;
    esac
}

# nor_lib_is_bundle_class — true when the SONAME must end up inside the
# package (any of the bundle-* classes).
nor_lib_is_bundle_class() {
    case "$(nor_classify_lib "$1")" in bundle-*) return 0 ;; *) return 1 ;; esac
}

# ---------------------------------------------------- Qt plugin-kind guard ---
# Known Qt plugin filenames and the ONLY plugin group directory each may
# live in. This table is the structural fix for the "plugin kind mix-up"
# bug class: the old scripts demanded 'iconengines/libqsvg.so', a file
# that does not exist in ANY Qt distribution:
#
#   * libqsvg.so     is the IMAGE FORMAT plugin of QtSvg (group
#                    imageformats; Debian package qt6-svg-plugins),
#                    used when Qt itself loads an SVG through
#                    QImageReader/QPixmap — NØR Browser does NOT use it.
#   * libqsvgicon.so is the ICON ENGINE plugin of QtSvg (group
#                    iconengines), used by QIcon(path-to-svg) — NØR
#                    Browser does NOT use it either: every UI icon is
#                    rendered in-process through QSvgRenderer (the
#                    libQt6Svg.so.6 LIBRARY), see src/ui/IconProvider.cpp.
#
# Anything found in a different group is a packaging bug: refuse it.
NOR_PLUGIN_KINDS=(
    'imageformats/libqsvg.so'
    'iconengines/libqsvgicon.so'
    'platforms/libqxcb.so'
    'platforms/libqminimal.so'
    'platforms/libqoffscreen.so'
    'tls/libqopensslbackend.so'
    'sqldrivers/libqsqlite.so'
)

# nor_check_plugin_kinds <plugins-root> — fail (message on stderr, rc 1)
# when a known plugin file sits in any group other than its own. Used
# both right after staging and inside --check, so the same invariant
# protects the build and the shipped package.
nor_check_plugin_kinds() {
    local root="${1:?plugins root}"
    local spec grp f hit parent bad=0
    for spec in "${NOR_PLUGIN_KINDS[@]}"; do
        grp="${spec%%/*}"
        f="${spec##*/}"
        while IFS= read -r hit; do
            [ -n "$hit" ] || continue
            parent="$(basename "$(dirname -- "$hit")")"
            if [ "$parent" != "$grp" ]; then
                printf '[nor]  ERROR: Qt plugin kind mix-up: '%s' must live in '%s/', found in '%s/' (%s).\nQt plugin names encode their interface family; a plugin in the wrong group\ndirectory is never loaded by Qt at runtime. Fix the staging logic, not the check.\n' \
                    "$f" "$grp" "$parent" "$hit" >&2
                bad=1
            fi
        done < <(find "$root" -type f -name "$f" -print 2>/dev/null || true)
    done
    return "$bad"
}

# ------------------------------------------------------- dpkg name helpers ---
# Normalize package names across the Debian 13 t64 transition so one
# DEB satisfies Debian 12, Debian 13, Ubuntu and PikaOS alike.
nor_t64_normalize() {
    case "$1" in
        libasound2|libasound2t64)               echo "libasound2 | libasound2t64" ;;
        libcups2|libcups2t64)                   echo "libcups2 | libcups2t64" ;;
        libatk1.0-0|libatk1.0-0t64)             echo "libatk1.0-0 | libatk1.0-0t64" ;;
        libatk-bridge2.0-0|libatk-bridge2.0-0t64) echo "libatk-bridge2.0-0 | libatk-bridge2.0-0t64" ;;
        libgtk-3-0|libgtk-3-0t64)              echo "libgtk-3-0 | libgtk-3-0t64" ;;
        libpng16-16|libpng16-16t64)             echo "libpng16-16 | libpng16-16t64" ;;
        libglib2.0-0|libglib2.0-0t64)           echo "libglib2.0-0 | libglib2.0-0t64" ;;
        libharfbuzz0b|libharfbuzz0b-*)          echo "libharfbuzz0b" ;;
        *)                                      echo "$1" ;;
    esac
}

# ------------------------------------------------- dpkg owner extraction ---
# The DEB Depends computation maps every staged system library to its
# owning package with `dpkg -S`. The OLD pipeline was
#     dpkg -S "$real" | head -1 | cut -d: -f1
# and it broke exactly on diverted files, because dpkg-query prints
# INFORMATIONAL notice lines FIRST and `head -1` selected one of those:
#     diversion by glx-diversions from: /usr/lib/x86_64-linux-gnu/libGL.so.1
#     diversion by glx-diversions to:   /usr/lib/x86_64-linux-gnu/libGL.so.1.mesa
#     libgl1:amd64: /usr/lib/x86_64-linux-gnu/libGL.so.1
# `cut -d: -f1` then returned "diversion by glx-diversions from" as a
# "package name", which flowed verbatim into Depends and made dpkg-deb
# abort the build with "invalid syntax after reference to package
# 'diversion'" (the reported bug). The parser below reads the WHOLE
# output, skips diversion notices, validates every token as a real
# Debian binary package name and HARD-FAILS on anything else — garbage
# inside Depends is worse than a stopped build.

# nor_valid_pkg_name <token> — true when token is a syntactically valid
# Debian binary package name (Debian Policy 5.6.1: lowercase letters,
# digits, '+', '-' and '.'; starts with a letter or a digit; at least two
# characters).
nor_valid_pkg_name() {
    local LC_ALL=C
    [[ "${1:?package name}" =~ ^[a-z0-9][a-z0-9+.-]+$ ]]
}

# nor_valid_arch_name <token> — true when token is a valid architecture
# name (Debian arch names: lowercase letters, digits, '-', '_', '.').
nor_valid_arch_name() {
    local LC_ALL=C
    [[ "${1:?arch name}" =~ ^[a-z0-9][a-z0-9._-]+$ ]]
}

# _nor_note_divert <notice-line> — record a dpkg -S diversion notice
# into the pair state of the CURRENT parse. dpkg-query prints one
# from:/to: pair per diversion BEFORE any owner lines; for a diverted
# file the database entry is the ORIGINAL ("from") path while the file
# lives on disk at the "to" path — exactly the PikaOS failure:
#     dpkg -S /usr/lib/mesa-diverted/x86_64-linux-gnu/libEGL.so.1.1.0
#     diversion by glx-diversions from: /usr/lib/x86_64-linux-gnu/libEGL.so.1.1.0
#     diversion by glx-diversions to:   /usr/lib/mesa-diverted/x86_64-linux-gnu/libEGL.so.1.1.0
# (notices only, NO owner line — dpkg knows the file under its original
# path). Keeping the pairs lets the resolver trace a diverted realpath
# back to the dpkg database entry. Paths may contain spaces: the notice
# is split at the LAST " from: " / " to: " separator, which real paths
# never contain, and the extracted path is trimmed of leading blanks —
# some dpkg builds pad the "to:" side with alignment spaces and a stray
# leading blank would break the exact back-map comparison.
_nor_note_divert() {
    local line="$1" p
    case "$line" in
        *' from: '*)
            p="${line##* from: }"
            NOR_DPKG_DIVERT_LAST_FROM="${p#"${p%%[![:space:]]*}"}"
            ;;
        *' to: '*)
            if [ -n "${NOR_DPKG_DIVERT_LAST_FROM:-}" ]; then
                p="${line##* to: }"
                NOR_DPKG_DIVERT_FROMS+=("$NOR_DPKG_DIVERT_LAST_FROM")
                NOR_DPKG_DIVERT_TOS+=("${p#"${p%%[![:space:]]*}"}")
                NOR_DPKG_DIVERT_LAST_FROM=""
            fi
            ;;
    esac
}

# nor_parse_dpkg_s_output — parse `dpkg -S` output from STDIN into the
# global array NOR_DPKG_OWNERS (bare, validated package names, in dpkg
# order, deduplicated) and the PARALLEL array NOR_DPKG_OWNER_PATHS (the
# dpkg-database path each owner was found for, same index — the
# supplemental resolver needs the path side to separate runtime SONAMEs
# from -dev symlinks). Diversion notices are also recorded into the
# parallel NOR_DPKG_DIVERT_FROMS/TOS arrays (see _nor_note_divert) for
# the diversion-aware owner resolution. Return codes:
#   0 — at least one owner was found;
#   1 — no owner line at all (dpkg knows no owner for the path);
#   2 — a token that is NOT a valid package name was seen (error on
#       stderr) — callers must abort, never emit the token.
# A library "owned" by several packages (comma-joined on one line, or on
# several owner lines) records every owner in order; co-owning packages
# are conflicting alternatives, so Depends uses only ONE of them — the
# first that is not a -dev package (nor_pick_owner): the runtime
# package wins over a co-owning -dev.
# Multiarch qualifiers (`libxcb1:amd64`) are accepted, validated and
# stripped: a bare name satisfies every architecture.
nor_parse_dpkg_s_output() {
    local LC_ALL=C
    NOR_DPKG_OWNERS=()
    NOR_DPKG_OWNER_PATHS=()
    NOR_DPKG_DIVERT_FROMS=()
    NOR_DPKG_DIVERT_TOS=()
    NOR_DPKG_DIVERT_LAST_FROM=""
    local line owners path tok name arch
    local -a toks=()
    local -A _seen=()
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        # dpkg-query informational notices for diverted files — these
        # lines are about diversions, they are NEVER package owners.
        # Their from:/to: paths are captured so a query that hit a
        # diverted "to" path can still find the dpkg database entry
        # through the original "from" path (nor_dpkg_find_owner).
        case "$line" in
            'diversion '*|'local diversion '*)
                _nor_note_divert "$line"
                continue ;;
        esac
        # Owner line: "<name>[:<arch>][, <name>[:<arch>]]…: <path>".
        # Split at the FIRST ": " (colon + space): everything before it
        # is the owner list, everything after is the matched path (kept
        # in NOR_DPKG_OWNER_PATHS — same index as the owner entry).
        owners="${line%%: *}"
        if [ "$owners" = "$line" ]; then
            printf '[nor]  ERROR: unrecognized dpkg -S output line (no "name: path" structure): %s\n' "$line" >&2
            return 2
        fi
        path="${line#"$owners": }"
        IFS=',' read -r -a toks <<<"$owners"
        for tok in "${toks[@]}"; do
            tok="${tok#"${tok%%[![:space:]]*}"}"   # trim leading blanks
            tok="${tok%"${tok##*[![:space:]]}"}"   # trim trailing blanks
            [ -n "$tok" ] || continue
            name="$tok"; arch=""
            case "$tok" in
                *:*) name="${tok%%:*}"; arch="${tok#*:}" ;;
            esac
            # dpkg's informational vocabulary is never a package. If a
            # diversion notice ever slips past the case filter above,
            # this is the token that must not become a dependency.
            case "$name" in
                diversion|local)
                    printf '[nor]  ERROR: dpkg -S informational token '%s' parsed as an owner (line: %s) — this is the "Depends: diversion by …" bug; refusing.\n' "$name" "$line" >&2
                    return 2
                    ;;
            esac
            if ! nor_valid_pkg_name "$name"; then
                printf '[nor]  ERROR: token '%s' from dpkg -S is not a valid Debian package name (line: %s).\n' "$tok" "$line" >&2
                printf '[nor]  ERROR: valid names are lowercase letters, digits, '+', '-' and '.' (Debian Policy 5.6.1) — refusing to write garbage into Depends.\n' >&2
                return 2
            fi
            if [ -n "$arch" ] && ! nor_valid_arch_name "$arch"; then
                printf '[nor]  ERROR: multiarch qualifier of '%s' is not a valid architecture name (line: %s).\n' "$tok" "$line" >&2
                return 2
            fi
            [ -z "${_seen[$name]:-}" ] || continue
            _seen[$name]=1
            NOR_DPKG_OWNERS+=("$name")
            NOR_DPKG_OWNER_PATHS+=("$path")
        done
    done
    [ ${#NOR_DPKG_OWNERS[@]} -gt 0 ] || return 1
    return 0
}

# nor_pick_owner — select THE dependency package from the owners found
# by the last nor_parse_dpkg_s_output / nor_dpkg_resolve_libbase call:
# the first owner in dpkg order that is NOT a -dev package. A runtime
# library must never pull a -dev package into Depends while a runtime
# package owns (or co-owns) the file; -dev is used only when it is the
# sole owner (which a real runtime SONAME never is — the guard is
# depth, not an expected case). Prints the selected name, rc 0; rc 1
# when the last parse found no owner at all.
nor_pick_owner() {
    local o
    [ ${#NOR_DPKG_OWNERS[@]} -gt 0 ] || return 1
    for o in "${NOR_DPKG_OWNERS[@]}"; do
        case "$o" in
            *-dev) ;;
            *) printf '%s\n' "$o"; return 0 ;;
        esac
    done
    printf '%s\n' "${NOR_DPKG_OWNERS[0]}"
    return 0
}

# nor_dpkg_lookup_owners <real-path> — run `dpkg -S` on <real-path> and
# parse its output with nor_parse_dpkg_s_output. Populates the global
# array NOR_DPKG_OWNERS (and the parallel NOR_DPKG_OWNER_PATHS); returns
# the parser's code (0 owner found / 1 no owner / 2 invalid token — see
# the parser). <real-path> must be a resolved realpath already: dpkg -S
# matches the symlink TARGET that ldd reported, not the symlink itself.
nor_dpkg_lookup_owners() {
    local real="${1:?path}"
    nor_parse_dpkg_s_output < <(dpkg -S "$real" 2>/dev/null || true)
}

# nor_dpkg_resolve_libbase <lib-base> — resolve a supplemental library
# BASE name (a SONAME with the ".so…" part removed, e.g.
# 'libxkbcommon-x11') to the binary package owning its RUNTIME SONAME
# file. The reported installation failure
#     nor-browser : Depends: libxkbcommon-x11 but it is not installable
#     dpkg -S '*/libxkbcommon-x11.so.0'
#     libxkbcommon-x11-0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0
# came from writing such a base name VERBATIM into Depends: a Debian
# package name is NEVER derived by stripping the .so suffix or the
# SONAME version — it is looked up in the dpkg database. The lookup
# uses the demonstrated glob form `dpkg -S '*/<base>.so.*'` (database
# globbing is diversion-safe: dpkg records diverted files under their
# ORIGINAL paths). Every matched entry is then filtered by its
# basename — only real runtime SONAMEs ('<base>.so.<digit>…') count:
# the unversioned '<base>.so' is a -dev symlink owned by
# lib<base>-dev, which must not become the dependency while the
# runtime package owns the SONAME. On success NOR_DPKG_OWNERS holds
# the runtime owners (validated, multiarch qualifiers stripped and
# validated, deduplicated, in dpkg order) and the parallel
# NOR_DPKG_OWNER_PATHS the matched paths. Return codes as the parser:
#   0 — at least one RUNTIME owner (NOR_DPKG_OWNERS non-empty);
#   1 — no runtime owner for the base on this machine (unknown
#       ownership — the caller must NOT guess a name and must NOT
#       silently omit the library);
#   2 — invalid token (abort the build).
nor_dpkg_resolve_libbase() {
    local base="${1:?library base name}"
    local rc=0
    nor_parse_dpkg_s_output < <(dpkg -S "*/${base}.so.*" 2>/dev/null || true) || rc=$?
    [ "$rc" -eq 0 ] || return "$rc"
    # Keep only the owners whose matched path is a runtime SONAME of
    # this base: '<base>.so.<digit>…'. A '<base>.so' (no version) match
    # is a -dev symlink; anything else is not this library's SONAME.
    local -a keep=()
    local i path bn
    for i in "${!NOR_DPKG_OWNERS[@]}"; do
        path="${NOR_DPKG_OWNER_PATHS[$i]:-}"
        bn="$(basename -- "$path")"
        case "$bn" in
            "${base}.so".[0-9]*) keep+=("${NOR_DPKG_OWNERS[$i]}") ;;
        esac
    done
    NOR_DPKG_OWNERS=(${keep[@]+"${keep[@]}"})
    [ ${#NOR_DPKG_OWNERS[@]} -gt 0 ] || return 1
    return 0
}

# nor_divert_map_load — build the machine's to->from diversion map from
# `dpkg-divert --list` into the global NOR_DIVERT_TO_FROM (cached once
# per process). Output shapes:
#     diversion of <from> to <to> by <package>
#     local diversion of <from> to <to>
# (package names carry no spaces, so the trailing " by <pkg>" can be
# stripped safely; the split is at the FIRST " to " — the same
# ambiguity dpkg's own textual output has, and paths containing " to "
# do not occur in practice). A missing dpkg-divert yields an EMPTY map —
# the dpkg -S notices are the primary source, this is the cross-check.
nor_divert_map_load() {
    [ "${NOR_DIVERT_LOADED:-0}" = 1 ] && return 0
    NOR_DIVERT_LOADED=1
    # GLOBAL associative array: to-path -> from-path.
    declare -gA NOR_DIVERT_TO_FROM=()
    command -v dpkg-divert >/dev/null 2>&1 || return 0
    local LC_ALL=C line rest from to
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        rest=""
        case "$line" in
            'diversion of '*)       rest="${line#diversion of }" ;;
            'local diversion of '*) rest="${line#local diversion of }" ;;
            *) continue ;;
        esac
        case "$rest" in
            *' by '*) rest="${rest% by *}" ;;   # trailing " by <pkg>"
        esac
        case "$rest" in
            *' to '*)
                from="${rest%% to *}"
                to="${rest#* to }"
                [ -n "$from" ] && [ -n "$to" ] || continue
                NOR_DIVERT_TO_FROM["$to"]="$from"
                ;;
        esac
    done < <(dpkg-divert --list 2>/dev/null || true)
}

# nor_divert_backmap <queried-path> — fill the global array
# NOR_DIVERT_BACK with the candidate ORIGINAL ("from") paths for a
# diverted ("to") <queried-path>: from the notices of the
# just-executed dpkg -S query AND from the dpkg-divert --list map.
nor_divert_backmap() {
    NOR_DIVERT_BACK=()
    local q="${1:?queried path}" i f have
    for i in "${!NOR_DPKG_DIVERT_TOS[@]}"; do
        [ "${NOR_DPKG_DIVERT_TOS[$i]:-}" = "$q" ] || continue
        f="${NOR_DPKG_DIVERT_FROMS[$i]:-}"
        [ -n "$f" ] || continue
        NOR_DIVERT_BACK+=("$f")
    done
    nor_divert_map_load
    f="${NOR_DIVERT_TO_FROM[$q]:-}"
    if [ -n "$f" ]; then
        have=0
        for i in ${NOR_DIVERT_BACK[@]+"${NOR_DIVERT_BACK[@]}"}; do
            [ "$i" = "$f" ] && { have=1; break; }
        done
        [ "$have" -eq 0 ] && NOR_DIVERT_BACK+=("$f")
    fi
}

# _nor_usrmerge_alias <path> — print the /usr alias of a /lib[64]/…
# path on usr-merged machines, return 1 otherwise. On merged-/usr
# systems /lib (and /lib64) are symlinks into /usr while dpkg's
# database records the /usr/… paths, yet diversions still reference
# /lib/… paths — so a /lib/… candidate that found no owner gets one
# final chance as /usr/…. The symlink guard keeps classic split /lib
# systems (where /lib/… and /usr/lib/… are DIFFERENT files) untouched.
_nor_usrmerge_alias() {
    local p="${1:?path}"
    case "$p" in
        /lib/*)
            [ -L /lib ] || return 1
            printf '/usr/lib/%s\n' "${p#/lib/}" ;;
        /lib64/*)
            [ -L /lib64 ] || return 1
            printf '/usr/lib64/%s\n' "${p#/lib64/}" ;;
        *) return 1 ;;
    esac
}

# nor_dpkg_find_owner <soname> <real-path> [<orig-path>] — diversion-
# aware owner resolution for ONE staged system library.
#
# Why this exists: dpkg's database is keyed by the paths a package
# INSTALLED, but a diverted file lives on disk under its "to" path while
# dpkg still records it under the ORIGINAL "from" path. On PikaOS with
# glx-diversions, ldd reports /usr/lib/x86_64-linux-gnu/libEGL.so.1 (a
# symlink); realpath() follows it to
# /usr/lib/mesa-diverted/x86_64-linux-gnu/libEGL.so.1.1.0; and
# `dpkg -S` on THAT diverted path prints ONLY the informational notices
# with no owner line at all — so a lookup restricted to the resolved
# path fails even though libegl1:amd64 owns the file (through its
# original path).
#
# Candidate order (each path is queried at most once):
#   1. <orig-path> — the path ldd REPORTED (symlinks such as
#      .../libEGL.so.1 are themselves installed and owned, e.g.
#      libegl1:amd64 owns /usr/lib/x86_64-linux-gnu/libEGL.so.1);
#   2. <real-path> — the resolved realpath (symlinks followed);
#   3. for every candidate that produced no owner: if that candidate is
#      the "to" side of a diversion (known from the dpkg -S notices of
#      the very query, or from `dpkg-divert --list`), the ORIGINAL
#      "from" path becomes a further candidate — that is where dpkg's
#      database knows the owner;
#   4. a /lib[64]/… candidate that still has no owner gets one last
#      chance as /usr/… — usr-merged machines record the database entry
#      under /usr/lib while diversions reference /lib (guarded by the
#      /lib symlink test, never applied on split-/lib systems).
# Return codes: 0 — owner(s) found (NOR_DPKG_OWNERS set); 1 — no owner
# for ANY candidate (all attempted paths are listed on stderr); 2 —
# invalid token seen (abort the build, never emit it).
nor_dpkg_find_owner() {
    local soname="${1:?soname}" realp="${2:?real path}" orig="${3:-}"
    local -a queue=()
    local -A tried=()
    local qi=0 cand rc back tried_list=""
    [ -n "$orig" ] && queue+=("$orig")
    queue+=("$realp")
    while [ "$qi" -lt "${#queue[@]}" ]; do
        cand="${queue[$qi]}"
        qi=$((qi + 1))
        [ -n "$cand" ] || continue
        [ -z "${tried[$cand]:-}" ] || continue
        tried[$cand]=1
        tried_list="${tried_list}${tried_list:+, }$cand"
        rc=0
        nor_dpkg_lookup_owners "$cand" || rc=$?
        if [ "$rc" -eq 0 ]; then
            if [ "$cand" != "$realp" ]; then
                nor_note "owner of '$soname' found through '$cand' (back-traced from '$realp')"
            fi
            return 0
        fi
        [ "$rc" -eq 2 ] && return 2
        # rc 1 — no owner for THIS candidate. Is it a diverted "to"
        # path? Then the dpkg database entry lives at the from-path.
        nor_divert_backmap "$cand"
        for back in ${NOR_DIVERT_BACK[@]+"${NOR_DIVERT_BACK[@]}"}; do
            [ -z "${tried[$back]:-}" ] && queue+=("$back")
        done
        # usr-merge alias: /lib/… → /usr/… (only on merged-/usr machines)
        if back="$(_nor_usrmerge_alias "$cand")"; then
            [ -z "${tried[$back]:-}" ] && queue+=("$back")
        fi
    done
    nor_warn "no dpkg owner for '$soname' — attempted paths: $tried_list"
    return 1
}

# nor_validate_control_syntax <control-file> — final syntax gate for a
# generated control file: build a MINIMAL scratch package that carries
# the SAME control file through the REAL dpkg-deb parser. An invalid
# Depends line (the "diversion by …" bug class) fails HERE — cheaply,
# before the expensive full build, with the parser that will actually
# consume the file. Returns 0 when dpkg-deb accepts the control; 1
# otherwise (details on stderr; the caller keeps the offending file).
nor_validate_control_syntax() {
    local ctl="${1:?control file}"
    local tmp rc=0
    tmp="$(mktemp -d)"
    mkdir -p "$tmp/tree/DEBIAN"
    cp -- "$ctl" "$tmp/tree/DEBIAN/control"
    printf 'scratch file for control syntax validation\n' > "$tmp/tree/scratch.txt"
    if ! dpkg-deb --root-owner-group --build "$tmp/tree" "$tmp/scratch.deb" > "$tmp/build.log" 2>&1; then
        rc=1
        printf '[nor]  ERROR: dpkg-deb rejected the generated control file (kept at '%s'):\n' "$ctl" >&2
        sed 's/^/        /' "$tmp/build.log" >&2
        printf '[nor]  ERROR: the Depends line (or another field) is syntactically invalid — fix the computation, do not weaken the check to pass it.\n' >&2
    fi
    rm -rf -- "$tmp"
    return "$rc"
}

# nor_require_cmds <cmd...> — hard preflight: every tool must exist.
nor_require_cmds() {
    local missing=()
    local c
    for c in "$@"; do
        command -v "$c" >/dev/null 2>&1 || missing+=("$c")
    done
    if [ ${#missing[@]} -gt 0 ]; then
        nor_die 1 "required tool(s) not found on this machine: ${missing[*]}.\n       Install them, or see docs/BUILD.md §Requirements."
    fi
}

# nor_is_elf <file> — cheap ELF magic check (no `file` dependency).
nor_is_elf() {
    [ -f "$1" ] || return 1
    local magic
    magic="$(head -c 4 -- "$1" 2>/dev/null | od -An -tx1 | tr -d ' \n')"
    [ "$magic" = "7f454c46" ]
}
