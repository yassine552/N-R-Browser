#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/lib/stage_runtime.sh — stage the self-contained NØR Browser
# runtime tree into a package root, with a correct dependency closure.
#
#   nor_stage_runtime <build-dir> <stage-root> <root-rel> <version>
#
#   <build-dir>  directory holding the built `nor-browser` executable
#   <stage-root> destination root of the package tree
#   <root-rel>   where the app lives inside the package
#                  ("opt/nor-browser" for the DEB, "usr" for the AppImage)
#   <version>    application version (informational)
#
# Requires the NOR_QT_* globals from qt_discovery.sh and SRC_ROOT.
# Optional: NOR_REPORT=<file> — append the full runtime report there.
#
# Fixes over the previous scripts/stage_linux_runtime.sh:
#   * Qt layout comes from qmake -query (works on the distro Qt of
#     Debian/PikaOS AND aqtinstall), not hardcoded aqt guesses.
#   * The closure walk starts from the app binary, QtWebEngineProcess AND
#     every staged plugin (the old walk only covered the app binary, so
#     process-only dependencies could be missed).
#   * Library classification is by SONAME (libQt6*, libicu*, OpenSSL),
#     not by "lives under $QT_PREFIX" — with the system Qt prefix=/usr
#     that test copied libc/libGL/… into the package at random.
#   * System libraries are NEVER copied; they are listed for the DEB
#     Depends instead (GPU/X11/wayland/ALSA stacks must come from the
#     target system, bundling them breaks other machines).
#   * icudtl.dat is not assumed: the whole resources dir is copied and
#     the ICU mode (data-file vs system-ICU-linked) is verified from the
#     actual ELF dependencies of libQt6WebEngineCore.
#   * Verification invariant: after staging, every SONAME of the
#     bundle classes must resolve INSIDE the staged tree; anything else
#     fails the build instead of producing a broken "successful" package.
#
# This file is sourced, never executed.

# ------------------------------------------------------------ NEEDED parser ---
# nor_needed_entries <elf> — prints "<soname>\t<resolved-path|NOTFOUND>"
# per dynamic dependency (LD_LIBRARY_PATH must be preset by the caller
# when staged copies should win). Locale-independent and SPACE-SAFE:
# ldd output lines look like
#     libQt6Core.so.6 => /path with spaces/libQt6Core.so.6 (0x0000...)
#     /lib64/ld-linux-x86-64.so.2 (0x0000...)
#     libnope.so.9 => not found
# so the separator " => " is used instead of whitespace fields, and the
# trailing " (0x...)" address is stripped instead of field-splitting.
nor_needed_entries() {
    ldd "$1" 2>/dev/null | LC_ALL=C awk -F' => ' '
        NF == 2 {
            soname = $1
            path = $2
            sub(/ *\([^)]*\) *$/, "", path)
            if (path == "not found") { print soname "\tNOTFOUND"; next }
            if (path ~ /^\//) print soname "\t" path
            next
        }
        NF == 1 {
            line = $1
            sub(/ *\([^)]*\) *$/, "", line)
            if (line ~ /^\//) print line "\t" line
        }
    ' || true
}

# ------------------------------------------------------ library record table ---
# Columns: soname | decision | source-path | needed-by | reason
NOR_STAGE_RECORDS=()

_nor_rec() { NOR_STAGE_RECORDS+=("$1|$2|$3|$4|$5"); }

nor_print_records() {
    printf 'SONAME\tDECISION\tSOURCE\tNEEDED-BY\tREASON\n'
    local r
    for r in "${NOR_STAGE_RECORDS[@]}"; do
        printf '%s\n' "$r" | awk -F'|' '{print $1"\t"$2"\t"$3"\t"$4"\t"$5}'
    done
}

# -------------------------------------------------------------- staging core ---
nor_stage_runtime() {
    local BUILD_DIR="${1:?build dir}"
    local STAGE_ROOT="${2:?stage root}"
    local ROOT_REL="${3:?root-rel}"
    local VERSION="${4:?version}"

    local APP_BIN="$BUILD_DIR/nor-browser"
    [ -x "$APP_BIN" ] || nor_die 1 "nor-browser executable not found in '$BUILD_DIR' — build it first (see docs/BUILD.md)."

    local APP_ROOT="$STAGE_ROOT/$ROOT_REL"
    local BIN_DIR="$APP_ROOT/bin"
    local STAGE_LIB="$APP_ROOT/lib"
    mkdir -p "$BIN_DIR" "$STAGE_LIB" "$APP_ROOT/libexec"

    # -------------------------------------------------- app binary + launcher
    nor_log "staging application binary"
    cp -- "$APP_BIN" "$BIN_DIR/nor-browser.bin"
    chmod 755 "$BIN_DIR/nor-browser.bin"

    # qt.conf: explicit keys so the bundle resolves its own
    # lib/plugins/resources/translations no matter how the Qt used at
    # build time was configured (distro Qt bakes absolute defaults).
    nor_log "staging qt.conf (mini-prefix, explicit paths)"
    cat > "$BIN_DIR/qt.conf" <<'EOF'
[Paths]
Prefix=..
Data=.
ArchData=.
Libraries=lib
Plugins=plugins
Translations=translations
LibraryExecutables=libexec
EOF
    chmod 644 "$BIN_DIR/qt.conf"

    # A second identical qt.conf for QtWebEngineProcess: QLibraryInfo is
    # per-process and the process lives in libexec/, so it looks for the
    # file next to itself. Prefix=.. from libexec/ is still the app root.
    cp -- "$BIN_DIR/qt.conf" "$APP_ROOT/libexec/qt.conf"
    chmod 644 "$APP_ROOT/libexec/qt.conf"

    nor_log "staging launcher script"
    cat > "$BIN_DIR/nor-browser" <<'EOF'
#!/bin/sh
# NØR Browser launcher (packaged layout). Resolves the real location of
# this script (survives /usr/bin symlinks and AppImage FUSE mounts),
# prepends the bundled Qt libraries and executes the real binary.
SELF="$(readlink -f "$0")"
HERE="$(dirname "$SELF")"
export LD_LIBRARY_PATH="$HERE/../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$HERE/nor-browser.bin" "$@"
EOF
    chmod 755 "$BIN_DIR/nor-browser"

    # ----------------------------------------------------- QtWebEngineProcess
    nor_log "staging QtWebEngineProcess from $NOR_QT_LIBEXECS"
    cp -- "$NOR_QT_LIBEXECS/QtWebEngineProcess" "$APP_ROOT/libexec/QtWebEngineProcess"
    chmod 755 "$APP_ROOT/libexec/QtWebEngineProcess"

    # ------------------------------------------------------------ resources
    nor_log "staging WebEngine resources (whole directory — mirrors the installed Qt)"
    mkdir -p "$APP_ROOT/resources"
    cp -a -- "$NOR_QT_RESOURCES/." "$APP_ROOT/resources/"
    if ! diff -r -- "$NOR_QT_RESOURCES" "$APP_ROOT/resources" >/dev/null 2>&1; then
        nor_die 1 "resources staging mismatch between '$NOR_QT_RESOURCES' and '$APP_ROOT/resources'."
    fi
    local pak_count v8_note=""
    pak_count="$(find "$APP_ROOT/resources" -name '*.pak' | wc -l)"
    [ "$pak_count" -gt 0 ] || nor_die 1 "no .pak files staged under resources — WebEngine cannot start."

    # ------------------------------------------------------- translations
    nor_log "staging Qt translations (qtbase ar/fr) and WebEngine locales"
    mkdir -p "$APP_ROOT/translations"
    local lang
    for lang in ar fr; do
        if [ -f "$NOR_QT_TRANSLATIONS/qtbase_$lang.qm" ]; then
            cp -- "$NOR_QT_TRANSLATIONS/qtbase_$lang.qm" "$APP_ROOT/translations/"
        else
            nor_warn "qtbase_$lang.qm not found in '$NOR_QT_TRANSLATIONS' (Qt Linguist translations; standard dialogs will fall back to English)."
        fi
    done
    cp -a -- "$NOR_QT_LOCALES" "$APP_ROOT/translations/qtwebengine_locales"
    if ! diff -r -- "$NOR_QT_LOCALES" "$APP_ROOT/translations/qtwebengine_locales" >/dev/null 2>&1; then
        nor_die 1 "qtwebengine_locales staging mismatch."
    fi

    # ------------------------------------------------------------- plugins
    # Runtime plugins actually used by the desktop application:
    #   platforms            — xcb (desktop); minimal/offscreen (tests)
    #   xcbglintegrations   — GLX/EGL acceleration for xcb
    #   tls                  — libqopensslbackend: REQUIRED (updater HTTPS)
    #   platforminputcontexts— compose/ibus text input
    #   sqldrivers           — libqsqlite: REQUIRED (bookmarks/history)
    #
    # NOT staged as plugins — the SVG support of the UI:
    #   iconengines/libqsvgicon.so — the QIcon(path-to-svg) icon ENGINE.
    #     NØR Browser does NOT use it: src/ui/IconProvider.cpp renders
    #     every UI icon in-process via QSvgRenderer, precisely so the
    #     browser does not depend on the icon-engines plugin (see the
    #     comment in that source file).
    #   imageformats/libqsvg.so — the QImageReader image FORMAT plugin
    #     (Debian package qt6-svg-plugins). A DIFFERENT plugin family that
    #     merely shares the "libqsvg" name; used only when Qt loads SVG
    #     through QPixmap/QImageReader — the browser does not.
    #   The ACTUAL SVG dependency is the LIBRARY libQt6Svg.so.6, linked by
    #     the app (CMake Qt6 Svg component) and staged below as a hard
    #     requirement. Never confuse the three.
    local p
    mkdir -p "$APP_ROOT/plugins/platforms"
    for p in libqxcb.so libqminimal.so libqoffscreen.so; do
        if [ -f "$NOR_QT_PLUGINS/platforms/$p" ]; then
            cp -- "$NOR_QT_PLUGINS/platforms/$p" "$APP_ROOT/plugins/platforms/"
        else
            nor_warn "optional platform plugin '$p' not found in '$NOR_QT_PLUGINS/platforms'."
        fi
    done
    local group
    for group in xcbglintegrations tls platforminputcontexts; do
        if [ -d "$NOR_QT_PLUGINS/$group" ]; then
            mkdir -p "$APP_ROOT/plugins/$group"
            cp -- "$NOR_QT_PLUGINS/$group/"*.so "$APP_ROOT/plugins/$group/" 2>/dev/null || true
        else
            nor_warn "plugin group '$group' not found in '$NOR_QT_PLUGINS' (optional)."
        fi
    done
    if [ -f "$NOR_QT_PLUGINS/sqldrivers/libqsqlite.so" ]; then
        mkdir -p "$APP_ROOT/plugins/sqldrivers"
        cp -- "$NOR_QT_PLUGINS/sqldrivers/libqsqlite.so" "$APP_ROOT/plugins/sqldrivers/"
    fi

    # Hard requirements: a package that silently lacks any of these
    # looks fine on the build machine and breaks on the user's.
    # NOTE: there is deliberately NO iconengines/libqsvg.so here — that
    # filename does not exist in any Qt distribution (the icon engine is
    # iconengines/libqsvgicon.so, the image format plugin is
    # imageformats/libqsvg.so, and neither is used by this browser; its
    # SVG icons are rendered in-process through libQt6Svg.so.6).
    local hard=("platforms/libqxcb.so:the X11 desktop platform"
                "tls/libqopensslbackend.so:HTTPS for the updater"
                "sqldrivers/libqsqlite.so:bookmarks/history database")
    local hp hr
    for hp in "${hard[@]}"; do
        hr="${hp#*:}"; hp="${hp%:*}"
        if [ ! -f "$APP_ROOT/plugins/$hp" ]; then
            nor_die 1 "REQUIRED plugin '$hp' missing from the stage ($hr).
Looked in '$NOR_QT_PLUGINS/$hp'. Install the corresponding Qt module
(Debian/PikaOS: qt6-base / libqt6sql6-sqlite / aqt: the matching component)."
        fi
    done

    # Plugin-kind guard: known plugin files must sit in their own group
    # directory (e.g. libqsvg.so belongs to imageformats/ ONLY). Both the
    # INSTALLED Qt tree and the STAGED tree are checked — the installed
    # one because a Qt with misplaced plugins would feed the stage bad
    # files, the staged one because the mix-up class of bugs happens in
    # staging logic. This is the structural test that makes the
    # iconengines/libqsvg.so bug impossible to reintroduce.
    nor_check_plugin_kinds "$NOR_QT_PLUGINS" \
        || nor_die 1 "the installed Qt plugin tree has a plugin in the wrong group directory — see the error above."
    nor_check_plugin_kinds "$APP_ROOT/plugins" \
        || nor_die 1 "staged plugin tree has a plugin in the wrong group directory — see the error above."

    # Human clarity: when the Qt install ships the SVG plugins, say they
    # are deliberately NOT staged, so a reviewer knows it is intentional
    # (icons render via the bundled libQt6Svg.so.6 LIBRARY, not a plugin).
    if [ -f "$NOR_QT_PLUGINS/imageformats/libqsvg.so" ] || [ -f "$NOR_QT_PLUGINS/iconengines/libqsvgicon.so" ]; then
        nor_note "SVG plugins (imageformats/libqsvg.so, iconengines/libqsvgicon.so) found in the Qt install and deliberately NOT staged — icons render via the bundled libQt6Svg.so.6"
    fi

    # ------------------------------------------------------- ICU data mode
    # icudtl.dat: only meaningful for Qt builds that carry their own ICU
    # DATA file. Distro Qt links the system ICU instead and does not ship
    # icudtl.dat at all. Decide from the REAL ELF NEEDED entries of
    # libQt6WebEngineCore — never guess, never borrow a file.
    local icu_mode="unknown"
    local core_icu_needs=0
    while IFS=$'\t' read -r soname _path; do
        [ -n "$soname" ] || continue
        case "$soname" in libicu*.so*) core_icu_needs=1 ;; esac
    done < <(nor_needed_entries "$NOR_QT_WEBENGINECORE")
    if [ -f "$APP_ROOT/resources/icudtl.dat" ]; then
        icu_mode="icudtl.dat-bundled (Qt carries its own ICU data file)"
    elif [ "$core_icu_needs" -eq 1 ]; then
        icu_mode="system-ICU-linked (Qt needs libicuuc/libicui18n/libicudata; the libs themselves are bundled into /opt and the data file is not used)"
    else
        # Debian facts check out: libqt6webenginecore6 links libicuNN
        # (e.g. libicu78 in sid) and ships no icudtl.dat; aqt kits ship
        # icudtl.dat instead. Neither holding would be unusual — record it
        # honestly instead of guessing: the staged set mirrors the installed
        # Qt, which demonstrably runs on this very machine.
        icu_mode="no-external-ICU-observed (neither icudtl.dat nor a libicu* NEEDED entry on libQt6WebEngineCore; the bundle mirrors the installed Qt as-is)"
        nor_warn "unusual Qt WebEngine build: neither icudtl.dat nor linked libicu* found — recorded in the report; the bundle mirrors the installed Qt."
    fi
    if [ -f "$APP_ROOT/resources/v8_context_snapshot.bin" ]; then
        v8_note="v8_context_snapshot.bin staged"
    else
        v8_note="v8_context_snapshot.bin not present in the installed Qt resources (staged set mirrors the installed Qt)"
    fi
    nor_log "ICU mode: $icu_mode"

    # --------------------------------------------------- dependency closure ---
    # Walk the transitive NEEDED closure from ALL executable roots:
    # the app binary, QtWebEngineProcess and every staged plugin —
    # then every library we copy, recursively.
    nor_log "computing library closure (roots: app + QtWebEngineProcess + plugins)"
    # Staged copies must win during resolution: LD_LIBRARY_PATH beats
    # RUNPATH and the ldconfig cache for every ldd call below.
    local _old_ldlp="${LD_LIBRARY_PATH:-}"
    export LD_LIBRARY_PATH="$STAGE_LIB${_old_ldlp:+:$_old_ldlp}"
    local -A seen=()
    local -A rec_seen=()   # one report row per SONAME (first occurrence)
    local queue=()
    local root
    for root in "$BIN_DIR/nor-browser.bin" "$APP_ROOT/libexec/QtWebEngineProcess" \
                 "$APP_ROOT/plugins"/*/*.so; do
        [ -e "$root" ] || continue
        queue+=("$root")
    done

    local -A system_libs=()   # soname -> resolved path (for Depends)
    local -A sys_orig=()       # soname -> ldd-REPORTED path (owner lookup)
    local bundled=0

    while [ ${#queue[@]} -gt 0 ]; do
        local current="${queue[0]}"
        queue=("${queue[@]:1}")
        [ -n "$current" ] || continue
        local key
        key="$(nor_realpath "$current")"
        [ -n "${seen[$key]:-}" ] && continue
        seen[$key]=1

        local entry soname respath cls
        while IFS=$'\t' read -r soname respath; do
            [ -n "$soname" ] || continue
            cls="$(nor_classify_lib "$soname")"
            if [ "$respath" = "NOTFOUND" ]; then
                if nor_lib_is_bundle_class "$soname"; then
                    # e.g. an aqt Qt private lib not on the default path:
                    # try the Qt lib dir by SONAME before failing.
                    if [ -e "$NOR_QT_LIBS/$soname" ]; then
                        respath="$NOR_QT_LIBS/$soname"
                    else
                        nor_die 1 "unresolved required SONAME '$soname' (needed by '$current').
The build machine itself cannot resolve it — the produced package would be
broken. Install the missing Qt/ICU/OpenSSL runtime and rebuild."
                    fi
                else
                    nor_die 1 "unresolved required SONAME '$soname' (needed by '$current').
This is a SYSTEM library (X11/GL/EGL/…) that the build host cannot resolve;
install its development/runtime package first."
                fi
            fi
            if [ "$cls" = "system" ]; then
                local rp
                rp="$(nor_realpath "$respath")"
                case "$rp" in
                    /lib/*|/usr/lib/*|/lib64/*|/usr/lib64/*|/usr/*-linux-*/lib/*)
                        ;;
                    *)
                        nor_die 1 "dependency '$soname' resolves outside the system library dirs
('$rp', needed by '$current'). Bundling random files from foreign locations
breaks other machines — refusing."
                        ;;
                esac
                system_libs["$soname"]="$rp"
                # Keep the path ldd REPORTED (before realpath): dpkg's
                # database is keyed by the paths packages installed — for
                # diverted files (glx-diversions on PikaOS) that is the
                # only place `dpkg -S` knows an owner.
                sys_orig["$soname"]="$respath"
                [ -z "${rec_seen[$soname]:-}" ] && { rec_seen[$soname]=1; _nor_rec "$soname" "system" "$rp" "$(basename "$current")" "stays on target system (Depends)"; }
                continue
            fi
            # bundle-* classes: copy under the staged lib dir, named by SONAME.
            if [ ! -e "$STAGE_LIB/$soname" ]; then
                cp -L -- "$respath" "$STAGE_LIB/$soname" 2>/dev/null || cp -L -- "$respath" "$STAGE_LIB/$(basename "$respath")"
                chmod 644 -- "$STAGE_LIB/"*.so* 2>/dev/null || true
                bundled=$((bundled + 1))
                queue+=("$STAGE_LIB/$soname")
                [ -z "${rec_seen[$soname]:-}" ] && { rec_seen[$soname]=1; _nor_rec "$soname" "$cls" "$(nor_realpath "$respath")" "$(basename "$current")" "bundled into /opt"; }
            fi
        done < <(nor_needed_entries "$current")
    done
    nor_log "closure: $bundled libraries bundled, ${#system_libs[@]} left to the system"

    # --------------------------------------------------- invariant pass
    # Every SONAME of a bundle class must resolve INSIDE the staged lib
    # dir; nothing may stay unresolved. This catches anything the walk
    # missed (the old script caught it only partially, and its prefix
    # test was broken for the distro Qt).
    nor_log "verifying staged runtime (resolve-invariant)"
    local missing=0 elf
    local -A checked=()
    for elf in "$BIN_DIR/nor-browser.bin" "$APP_ROOT/libexec/QtWebEngineProcess" \
               "$STAGE_LIB/"*.so* "$APP_ROOT/plugins"/*/*.so; do
        [ -f "$elf" ] || continue
        local k; k="$(nor_realpath "$elf")"
        [ -z "${checked[$k]:-}" ] || continue
        checked[$k]=1
        while IFS=$'\t' read -r soname respath; do
            [ -n "$soname" ] || continue
            if [ "$respath" = "NOTFOUND" ]; then
                nor_warn "unresolved after staging: '$soname' needed by '$elf'"
                missing=$((missing + 1))
                continue
            fi
            if nor_lib_is_bundle_class "$soname"; then
                case "$(nor_realpath "$respath")" in
                    "$STAGE_LIB"|"$STAGE_LIB"/*) ;;
                    *)
                        printf '[nor]  ERROR: %s\n' "bundle SONAME '$soname' (needed by '$elf') resolves to '$respath' instead of the staged '$STAGE_LIB' — closure missed it." >&2
                        missing=$((missing + 1))
                        ;;
                esac
            fi
        done < <(nor_needed_entries "$elf")
    done
    if [ "$missing" -gt 0 ]; then
        nor_die 1 "$missing unresolved/missing dependencies after staging — refusing to build a broken package."
    fi

    # SVG runtime requirement — the real one: the app links Qt6 Svg
    # (CMake find_package COMPONENTS Svg) and renders every UI icon via
    # QSvgRenderer, so the LIBRARY must be staged. The two "libqsvg*"
    # PLUGINS are explicitly NOT required (see the plugin block above).
    # Runs AFTER the closure walk (which stages the library through the
    # app binary's DT_NEEDED entry); it is the invariant that proves the
    # library actually landed, whatever the Qt layout.
    if [ ! -f "$STAGE_LIB/libQt6Svg.so.6" ]; then
        nor_die 1 "REQUIRED library 'libQt6Svg.so.6' missing from the stage — the UI icon set
is rendered through QSvgRenderer (Qt6 Svg component), so the library must be
bundled. The app binary does not record a libQt6Svg.so.6 DT_NEEDED entry on
this Qt layout, so the closure walk could not pull it in.
Looked in '$STAGE_LIB' and '$NOR_QT_LIBS'. Install the Qt SVG runtime
(Debian/PikaOS: libqt6svg6; aqtinstall: the svg module ships with the base kit).
NOT qt6-svg-plugins — that package only provides the imageformats/libqsvg.so
image-format plugin, which this browser does not use."
    fi
    # Restore the environment for the caller.
    if [ -n "$_old_ldlp" ]; then
        export LD_LIBRARY_PATH="$_old_ldlp"
    else
        unset LD_LIBRARY_PATH
    fi

    # SONAME sanity: a staged lib must carry its own filename as SONAME,
    # otherwise the dynamic loader will not find it by that name.
    local so
    for so in "$STAGE_LIB/"*.so*; do
        [ -f "$so" ] || continue
        local base son
        base="$(basename "$so")"
        # readelf prints e.g. "0x000000 ... (SONAME) Library soname: [libFoo.so.6]"
        son="$(readelf -d -- "$so" 2>/dev/null | LC_ALL=C sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -1)"
        if [ -n "$son" ] && [ "$son" != "$base" ]; then
            nor_die 1 "staged library '$base' carries SONAME '$son' — the loader looks it up by SONAME, so the name must match. Copy step bug."
        fi
    done

    # ------------------------------------------------------------- report
    if [ -n "${NOR_REPORT:-}" ]; then
        {
            printf 'NØR Browser runtime staging report (v%s)\n' "$VERSION"
            printf '=====================================================\n\n'
            nor_qt_report_lines
            printf '\nICU mode\n  %s\n' "$icu_mode"
            printf '  %s\n' "$v8_note"
            printf '\nResources\n  staged .pak files: %s\n' "$pak_count"
            printf '  source dir matches stage: yes (diff -r verified)\n'
            printf '\nLibraries (closure)\n'
            nor_print_records
            printf '\nBundled libraries: %d\n' "$bundled"
            printf 'Left to the system (-> DEB Depends): %d\n' "${#system_libs[@]}"
            printf '\nSystem library map (SONAME -> resolved path)\n'
            local sl
            for sl in "${!system_libs[@]}"; do
                printf '  %s -> %s\n' "$sl" "${system_libs[$sl]}"
            done | sort
        } >> "$NOR_REPORT"
    fi

    # Export for the DEB packer: system libs to turn into Depends.
    # Map entries are "soname=resolved-path" so the packer needs neither
    # ldconfig nor another ldd pass (ldconfig is not on every user PATH).
    # NOR_STAGE_SYSPATHS carries the ldd-REPORTED path of each system
    # library (usually the soname symlink): the diversion-aware owner
    # resolution in deb_pack.sh tries it BEFORE the resolved realpath.
    NOR_STAGE_SYSTEM_LIBS=()
    NOR_STAGE_SYSTEM_MAP=()
    NOR_STAGE_SYSPATHS=()
    local sl
    for sl in "${!system_libs[@]}"; do
        NOR_STAGE_SYSTEM_LIBS+=("$sl")
        NOR_STAGE_SYSTEM_MAP+=("$sl=${system_libs[$sl]}")
        NOR_STAGE_SYSPATHS+=("$sl=${sys_orig[$sl]:-}")
    done
    nor_log "staged runtime complete: $APP_ROOT"
}
