#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/lib/qt_discovery.sh — discover the REAL Qt layout.
#
# The old stage_linux_runtime.sh assumed the aqtinstall layout
# ($QT_PREFIX/libexec, $QT_PREFIX/resources, $QT_PREFIX/translations,
# $QT_PREFIX/plugins). On the system Qt of PikaOS/Debian those guesses
# are all wrong:
#
#   QtWebEngineProcess   /usr/lib/qt6/libexec/QtWebEngineProcess
#   WebEngine resources  /usr/share/qt6/resources
#   translations         /usr/share/qt6/translations
#   locales              /usr/share/qt6/translations/qtwebengine_locales
#   plugins              /usr/lib/x86_64-linux-gnu/qt6/plugins
#
# This library queries the installed Qt itself (qmake -query, with
# fallbacks) so both layouts — aqtinstall AND distro packages — work.
#
# Inputs (optional, by environment):
#   NOR_QMAKE_HINT  — explicit qmake binary (from --qmake)
#   NOR_PREFIX_HINT — explicit Qt prefix (from --qt-prefix)
#
# Outputs (globals set on success):
#   NOR_QT_QMAKE NOR_QT_VERSION NOR_QT_PREFIX NOR_QT_BINS NOR_QT_LIBS
#   NOR_QT_LIBEXECS NOR_QT_PLUGINS NOR_QT_TRANSLATIONS NOR_QT_DATA
#   NOR_QT_RESOURCES NOR_QT_LOCALES NOR_QT_WEBENGINECORE
#   NOR_QT_LAYOUT ( "aqtinstall" | "distro" )
#
# This file is sourced, never executed.

# ------------------------------------------------------------ qmake lookup ---
# Probe a candidate qmake; prints its QT_VERSION if the binary works and
# is Qt 6.x, prints nothing otherwise.
nor_qt_probe_version() {
    local qm="$1" v
    [ -x "$qm" ] || return 1
    v="$("$qm" -query QT_VERSION 2>/dev/null || true)"
    [ -n "$v" ] || return 1
    case "$v" in 6.*) printf '%s' "$v" ;; *) return 1 ;; esac
}

# Populate NOR_QT_QUERY_* from `qmake -query` output (KEY:VALUE lines).
nor_qt_query_all() {
    local qm="$1" line key val
    NOR_QT_QUERY=()
    while IFS= read -r line; do
        case "$line" in
            [A-Za-z0-9_]*:*) ;;
            *) continue ;;
        esac
        key="${line%%:*}"
        val="${line#*:}"
        NOR_QT_QUERY+=("$key=$val")
    done < <("$qm" -query 2>/dev/null || true)
}

nor_qt_query_get() {
    local want="$1" entry
    for entry in "${NOR_QT_QUERY[@]}"; do
        [ "${entry%%=*}" = "$want" ] || continue
        printf '%s' "${entry#*=}"
        return 0
    done
    return 1
}

# nor_qt_discover — find a usable Qt 6 and derive every path we need.
# Dies with a message that names the missing file and the paths probed.
nor_qt_discover() {
    local candidates=() qm probed=""
    local -A tried=()

    if [ -n "${NOR_QMAKE_HINT:-}" ]; then
        candidates+=("${NOR_QMAKE_HINT}")
    fi
    if [ -n "${NOR_PREFIX_HINT:-}" ]; then
        candidates+=("${NOR_PREFIX_HINT}/bin/qmake" \
                     "${NOR_PREFIX_HINT}/bin/qmake6")
    fi
    # PATH first: system qmake6 (Debian/PikaOS) or an aqt on PATH.
    if command -v qmake6 >/dev/null 2>&1; then candidates+=("$(command -v qmake6)"); fi
    if command -v qmake  >/dev/null 2>&1; then candidates+=("$(command -v qmake)"); fi
    # Common distro locations (Debian puts qmake6 in /usr/lib/qt6/bin).
    candidates+=("/usr/lib/qt6/bin/qmake6" "/usr/lib/qt6/bin/qmake" \
                "/usr/bin/qmake6" "/usr/bin/qmake")
    # aqtinstall-style env override.
    if [ -n "${QTDIR:-}" ]; then
        candidates+=("$QTDIR/bin/qmake" "$QTDIR/bin/qmake6")
    fi

    for qm in "${candidates[@]}"; do
        [ -n "$qm" ] || continue
        [ -z "${tried[$qm]:-}" ] || continue
        tried[$qm]=1
        probed="$probed
  - $qm"
        if v="$(nor_qt_probe_version "$qm")"; then
            NOR_QT_QMAKE="$qm"
            NOR_QT_VERSION="$v"
            break
        fi
    done

    if [ -z "${NOR_QT_QMAKE:-}" ]; then
        nor_die 1 "no usable Qt 6 qmake found. Probed:$probed
  Fix: install the Qt 6 development tools of your distribution
       (Debian/PikaOS: apt install qt6-base-dev qt6-base-dev-tools
        qt6-webengine qt6-webengine-dev),
       or pass --qt-prefix <prefix> for an aqtinstall Qt, or --qmake <path>."
    fi

    nor_qt_query_all "$NOR_QT_QMAKE"

    local q_prefix q_libs q_libexecs q_plugins q_translations q_data q_archdata q_bins
    q_prefix="$(nor_qt_query_get QT_INSTALL_PREFIX)"
    q_libs="$(nor_qt_query_get QT_INSTALL_LIBS)"
    q_libexecs="$(nor_qt_query_get QT_INSTALL_LIBEXECS)"
    q_plugins="$(nor_qt_query_get QT_INSTALL_PLUGINS)"
    q_translations="$(nor_qt_query_get QT_INSTALL_TRANSLATIONS)"
    q_data="$(nor_qt_query_get QT_INSTALL_DATA)"
    q_archdata="$(nor_qt_query_get QT_INSTALL_ARCHDATA)"
    q_bins="$(nor_qt_query_get QT_INSTALL_BINS)"
    [ -n "$q_prefix" ] || nor_die 1 "qmake did not report QT_INSTALL_PREFIX ($NOR_QT_QMAKE -query)."

    # --- libexec (QtWebEngineProcess lives here) -------------------------
    # Debian/PikaOS: /usr/lib/qt6/libexec — NOT $PREFIX/libexec.
    NOR_QT_LIBEXECS="${q_libexecs:-}"
    if [ ! -d "$NOR_QT_LIBEXECS" ] || [ ! -e "$NOR_QT_LIBEXECS/QtWebEngineProcess" ]; then
        for cand in "$q_prefix/libexec" "${q_libexecs:-}" ; do
            if [ -x "$cand/QtWebEngineProcess" ]; then
                NOR_QT_LIBEXECS="$cand"; break
            fi
        done
    fi
    if [ ! -x "$NOR_QT_LIBEXECS/QtWebEngineProcess" ]; then
        nor_die 1 "QtWebEngineProcess not found. Probed:
  - $q_libexecs/QtWebEngineProcess   (qmake QT_INSTALL_LIBEXECS)
  - $q_prefix/libexec/QtWebEngineProcess
The browser cannot run without it — the Qt WebEngine runtime is missing.
Debian/PikaOS: apt install libqt6webenginecore6-bin libqt6webenginecore6
(and qt6-webengine-dev for the headers at build time); aqtinstall:
install the 6.8+ gcc_64 kit WITH the WebEngine component, then pass
--qt-prefix <prefix>."
    fi

    # --- plugins -----------------------------------------------------------
    NOR_QT_PLUGINS="${q_plugins:-}"
    [ -d "$NOR_QT_PLUGINS" ] || NOR_QT_PLUGINS="$q_prefix/plugins"
    if [ ! -d "$NOR_QT_PLUGINS" ]; then
        nor_die 1 "Qt plugins directory not found. Probed:
  - $q_plugins  (qmake QT_INSTALL_PLUGINS)
  - $q_prefix/plugins"
    fi

    # --- translations -------------------------------------------------------
    NOR_QT_TRANSLATIONS="${q_translations:-}"
    [ -d "$NOR_QT_TRANSLATIONS" ] || NOR_QT_TRANSLATIONS="$q_prefix/translations"
    if [ ! -d "$NOR_QT_TRANSLATIONS" ]; then
        nor_die 1 "Qt translations directory not found. Probed:
  - $q_translations  (qmake QT_INSTALL_TRANSLATIONS)
  - $q_prefix/translations"
    fi

    # --- data / resources ----------------------------------------------------
    NOR_QT_DATA="${q_data:-$q_prefix}"
    NOR_QT_RESOURCES="$NOR_QT_DATA/resources"
    if [ ! -d "$NOR_QT_RESOURCES" ]; then
        for cand in "$q_prefix/resources" "${q_archdata:-}/resources"; do
            if [ -d "$cand" ]; then NOR_QT_RESOURCES="$cand"; break; fi
        done
    fi
    if [ ! -d "$NOR_QT_RESOURCES" ] || ! ls "$NOR_QT_RESOURCES"/*.pak >/dev/null 2>&1; then
        nor_die 1 "Qt WebEngine resources not found (no *.pak under the resource dir).
Probed:
  - $q_data/resources      (qmake QT_INSTALL_DATA)
  - $q_prefix/resources
  - ${q_archdata:-/nonexistent}/resources
The WebEngine .pak data files are REQUIRED at runtime.
Debian/PikaOS: apt install libqt6webengine6-data; aqtinstall: the
WebEngine component of the kit."
    fi

    # --- WebEngine locales -----------------------------------------------------
    NOR_QT_LOCALES="$NOR_QT_TRANSLATIONS/qtwebengine_locales"
    if [ ! -d "$NOR_QT_LOCALES" ]; then
        for cand in "$NOR_QT_DATA/translations/qtwebengine_locales"; do
            if [ -d "$cand" ]; then NOR_QT_LOCALES="$cand"; break; fi
        done
    fi
    if [ ! -d "$NOR_QT_LOCALES" ]; then
        nor_die 1 "qtwebengine_locales not found. Probed:
  - $NOR_QT_TRANSLATIONS/qtwebengine_locales
  - $NOR_QT_DATA/translations/qtwebengine_locales
The WebEngine locale .pak files are REQUIRED at runtime
(libqt6webengine6-data package on Debian/PikaOS)."
    fi

    # --- libs + WebEngineCore -------------------------------------------------
    NOR_QT_LIBS="${q_libs:-$q_prefix/lib}"
    if [ ! -d "$NOR_QT_LIBS" ]; then
        nor_die 1 "Qt library directory not found (qmake QT_INSTALL_LIBS='$q_libs')."
    fi
    NOR_QT_WEBENGINECORE="$(ls "$NOR_QT_LIBS"/libQt6WebEngineCore.so.6 2>/dev/null || true)"
    if [ -z "$NOR_QT_WEBENGINECORE" ]; then
        # soname variants (unversioned kits)
        NOR_QT_WEBENGINECORE="$(find "$NOR_QT_LIBS" -maxdepth 1 -name 'libQt6WebEngineCore.so.*' -print -quit 2>/dev/null || true)"
    fi
    if [ -z "$NOR_QT_WEBENGINECORE" ] || [ ! -e "$NOR_QT_WEBENGINECORE" ]; then
        nor_die 1 "libQt6WebEngineCore not found under $NOR_QT_LIBS — the Qt WebEngine
runtime library is missing (install qt6-webengine / the aqt WebEngine kit)."
    fi
    NOR_QT_WEBENGINECORE="$(nor_realpath "$NOR_QT_WEBENGINECORE")"

    NOR_QT_BINS="${q_bins:-$q_prefix/bin}"
    NOR_QT_PREFIX="$q_prefix"
    NOR_QT_LAYOUT="aqtinstall"
    case "$(nor_realpath "$NOR_QT_LIBEXECS")" in
        /usr/lib/qt6/*|/usr/lib/*qt6*|*/lib/qt6/libexec*) NOR_QT_LAYOUT="distro" ;;
    esac

    nor_log "Qt $NOR_QT_VERSION discovered via $NOR_QT_QMAKE (layout: $NOR_QT_LAYOUT)"
    nor_note "prefix:      $NOR_QT_PREFIX"
    nor_note "libs:        $NOR_QT_LIBS"
    nor_note "libexec:     $NOR_QT_LIBEXECS   (QtWebEngineProcess)"
    nor_note "resources:   $NOR_QT_RESOURCES"
    nor_note "translations: $NOR_QT_TRANSLATIONS"
    nor_note "locales:     $NOR_QT_LOCALES"
    nor_note "plugins:     $NOR_QT_PLUGINS"
}

# Report block for the runtime report file.
nor_qt_report_lines() {
    printf 'Qt discovery\n'
    printf '  qmake:                 %s\n' "${NOR_QT_QMAKE:-}"
    printf '  Qt version:            %s\n' "${NOR_QT_VERSION:-}"
    printf '  layout:                %s\n' "${NOR_QT_LAYOUT:-}"
    printf '  prefix:                %s\n' "${NOR_QT_PREFIX:-}"
    printf '  libraries:             %s\n' "${NOR_QT_LIBS:-}"
    printf '  libexec (process):     %s\n' "${NOR_QT_LIBEXECS:-}"
    printf '  resources:             %s\n' "${NOR_QT_RESOURCES:-}"
    printf '  translations:          %s\n' "${NOR_QT_TRANSLATIONS:-}"
    printf '  webengine locales:     %s\n' "${NOR_QT_LOCALES:-}"
    printf '  plugins:               %s\n' "${NOR_QT_PLUGINS:-}"
    printf '  WebEngineCore:         %s\n' "${NOR_QT_WEBENGINECORE:-}"
}
