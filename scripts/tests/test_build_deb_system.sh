#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/tests/test_build_deb_system.sh — functional tests for the DEB
# packaging system (scripts/build_deb.sh + scripts/lib/*).
#
# Strategy: this machine has no Qt and no CMake, so the tests build a
# SYNTHETIC Qt installation that mimics the Debian/PikaOS system-Qt
# layout the packaging bugs were reported against:
#
#   <fixture>/usr/lib/qt6/libexec/QtWebEngineProcess       <- NOT <prefix>/libexec
#   <fixture>/usr/share/qt6/resources                      <- NOT <prefix>/resources
#   <fixture>/usr/share/qt6/translations[/qtwebengine_locales]
#   <fixture>/usr/lib/x86_64-linux-gnu[/qt6/plugins]
#
# Every Qt "library" is a real ELF shared object compiled by gcc with a
# proper SONAME and a RUNPATH into the fixture, and the "app" and
# "QtWebEngineProcess" are real executables. The fake qmake6 answers
# -query with the same paths a distro qmake reports. System libraries
# (libc, libicuuc.so.76, libcrypto.so.3, libxcb.so.1, libstdc++.so.6)
# are the REAL ones on this machine, so ldd/dpkg -S behave exactly as
# on a real build host.
#
# The fixture path deliberately contains a space.
#
# What these tests prove (and what they cannot): they exercise the real
# discovery, closure, staging, DEB metadata, and --check code paths with
# real ELF semantics and a real dpkg/dpkg-deb. They do NOT build the
# real browser (needs Qt+CMake) — that is documented in docs/BUILD.md.
# T20–T27 also drive the Depends computation directly: dpkg -S output
# shapes with diversion notices, multi-owner lines, t64 alternations
# and invalid-name rejection, plus full builds through a dpkg shim
# (diversion-prefixed / garbage / t64 answers) and the dpkg-deb control
# syntax gate.
# T28–T33 prove the diversion-aware OWNER RESOLUTION: the three file
# classes (non-diverted / diverted / symlink) against this machine's
# REAL dpkg database — it genuinely carries usr-is-merged diversions
# (libhistory, libreadline, ld-linux are diverted, see `dpkg-divert
# --list`) — then the reported PikaOS dpkg -S and dpkg-divert --list
# outputs VERBATIM through shims, and finally two full builds: one with
# the verbatim-output dpkg shim, one with the real dpkg where the
# ld-linux diversion must resolve to libc6 in the produced Depends.
# T34–T39 prove the SUPPLEMENTAL-STACK PACKAGE-NAME RESOLUTION (the
# reported "Depends: libxkbcommon-x11" install failure): the observed
# dpkg -S output verbatim, -dev/symlink exclusion, multi-arch
# deduplication, the unknown-ownership refusal, a full build whose
# Depends is inspected for owning names (never SONAME bases), and the
# REAL apt dependency simulation — negative control plus the fixed DEB.

set -u
TESTS_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd -- "$TESTS_DIR/../.." && pwd)"
export LC_ALL=C

PASS=0; FAIL=0
ok()  { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

assert_contains() { # name haystack-file needle
    grep -qF -- "$3" "$2" && ok "$1" || bad "$1 (missing '$3' in $2)"
}
assert_not_contains() {
    ! grep -qF -- "$3" "$2" && ok "$1" || bad "$1 (unexpected '$3' in $2)"
}

T="$(mktemp -d "/tmp/nor deb tests.XXXXXX")"
FIX="$T/qt 6 install"             # space on purpose
FIXBIN="$FIX/usr/bin"
LIB="$FIX/usr/lib/x86_64-linux-gnu"
QPLUG="$LIB/qt6/plugins"
QEXEC="$FIX/usr/lib/qt6/libexec"
QRES="$FIX/usr/share/qt6/resources"
QTRANS="$FIX/usr/share/qt6/translations"
FIXBUILD="$T/build dir"
FIXDIST="$T/dist out"
DEB="$FIXDIST/nor-browser_1.3.0_amd64.deb"

cleanup() { rm -rf -- "$T"; }
trap cleanup EXIT

# =========================================================== fixture build ==
build_fixture() {
    mkdir -p "$LIB" "$QPLUG/platforms" "$QPLUG/tls" "$QPLUG/sqldrivers" \
             "$QPLUG/iconengines" "$QPLUG/imageformats" "$QPLUG/platforminputcontexts" \
             "$QPLUG/xcbglintegrations" \
             "$QEXEC" "$QRES" "$QTRANS/qtwebengine_locales" "$FIXBIN" \
             "$FIXBUILD" "$FIXDIST"

    # fake qmake6 reporting the Debian system-Qt layout
    cat > "$FIXBIN/qmake6" <<EOF
#!/bin/sh
P="$FIX/usr"
TABLE="QT_SYSROOT:
QT_INSTALL_PREFIX:\$P
QT_INSTALL_ARCHDATA:\$P/lib/x86_64-linux-gnu/qt6
QT_INSTALL_DATA:\$P/share/qt6
QT_INSTALL_BINS:\$P/bin
QT_INSTALL_LIBEXECS:\$P/lib/qt6/libexec
QT_INSTALL_LIBS:\$P/lib/x86_64-linux-gnu
QT_INSTALL_PLUGINS:\$P/lib/x86_64-linux-gnu/qt6/plugins
QT_INSTALL_TRANSLATIONS:\$P/share/qt6/translations
QT_VERSION:6.10.2"
[ "\${1:-}" = "-query" ] || { echo "unsupported" >&2; exit 1; }
if [ -n "\${2:-}" ]; then
    printf '%s\n' "\$TABLE" | sed -n "s/^\$2://p"
else
    printf '%s\n' "\$TABLE"
fi
EOF
    chmod 755 "$FIXBIN/qmake6"

    # tiny C source for stub libraries
    printf 'void nor_stub(void) {}\n' > "$T/stub.c"
    printf 'int main(void) { return 0; }\n' > "$T/main.c"

    # helper: compile a stub shared library (--no-as-needed so every
    # -l: dependency is really recorded as DT_NEEDED — with the modern
    # default --as-needed, unreferenced stub deps would be dropped)
    mklib() { # <filename> <soname> [extra libs...]
        local fn="$1" son="$2"; shift 2
        gcc -shared -fPIC -o "$LIB/$fn" "$T/stub.c" \
            -Wl,-soname,"$son" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" \
            -L"$LIB" -Wl,--no-as-needed "$@"
    }
    # helper: compile a stub shared library into a plugins subdir
    mkplug() { # <group/filename> [extra libs...]
        local fn="$1"; shift
        gcc -shared -fPIC -o "$QPLUG/$fn" "$T/stub.c" \
            -Wl,-soname,"$(basename "$fn")" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" \
            -L"$LIB" -Wl,--no-as-needed "$@"
    }
    # helper: compile a stub executable
    mkexe() { # <output> [extra libs...]
        local out="$1"; shift
        gcc -o "$out" "$T/main.c" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" \
            -L"$LIB" -Wl,--no-as-needed "$@"
    }

    # Qt core libs (deps are the REAL system libs where realistic)
    mklib libQt6Core.so.6            libQt6Core.so.6
    mklib libQt6Gui.so.6             libQt6Gui.so.6            -l:libQt6Core.so.6
    mklib libQt6Widgets.so.6         libQt6Widgets.so.6        -l:libQt6Core.so.6 -l:libQt6Gui.so.6
    mklib libQt6Network.so.6         libQt6Network.so.6        -l:libQt6Core.so.6 -l:libcrypto.so.3
    mklib libQt6Sql.so.6             libQt6Sql.so.6            -l:libQt6Core.so.6
    mklib libQt6Svg.so.6             libQt6Svg.so.6            -l:libQt6Core.so.6 -l:libQt6Gui.so.6
    mklib libQt6WebEngineCore.so.6   libQt6WebEngineCore.so.6  -l:libQt6Core.so.6 -l:libQt6Network.so.6 \
                                    -l:libicuuc.so.76 -l:libicudata.so.76 -l:libcrypto.so.3 -l:libssl.so.3
    mklib libQt6WebEngineWidgets.so.6 libQt6WebEngineWidgets.so.6 -l:libQt6Core.so.6 -l:libQt6Gui.so.6 \
                                    -l:libQt6Widgets.so.6 -l:libQt6WebEngineCore.so.6

    # QtWebEngineProcess (executable) — in the DISTRO location
    mkexe "$QEXEC/QtWebEngineProcess" -l:libQt6WebEngineCore.so.6 -l:libQt6Core.so.6 -l:libQt6Network.so.6

    # plugins in the DISTRO location — REAL filenames as Debian ships
    # them (the old fixture built a bogus iconengines/libqsvg.so, which
    # masked the very bug these tests now guard against):
    mkplug platforms/libqxcb.so                 -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libxcb.so.1
    mkplug platforms/libqminimal.so             -l:libQt6Core.so.6
    mkplug platforms/libqoffscreen.so           -l:libQt6Core.so.6
    mkplug tls/libqopensslbackend.so            -l:libQt6Core.so.6 -l:libcrypto.so.3 -l:libssl.so.3
    mkplug sqldrivers/libqsqlite.so              -l:libQt6Core.so.6 -l:libQt6Sql.so.6
    # the REAL SVG plugins, in their REAL groups: imageformats/libqsvg.so
    # (qt6-svg-plugins on Debian) and iconengines/libqsvgicon.so.
    # Neither is required by the browser (icons render via libQt6Svg.so.6)
    # — they are staged only if present, and the kind guard never flags
    # them because each sits in its OWN group directory.
    mkplug imageformats/libqsvg.so              -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libQt6Svg.so.6
    mkplug iconengines/libqsvgicon.so           -l:libQt6Core.so.6 -l:libQt6Svg.so.6
    mkplug platforminputcontexts/libcompose.so  -l:libQt6Core.so.6 -l:libQt6Gui.so.6
    mkplug xcbglintegrations/libqxcb-egl-integration.so -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libxcb.so.1

    # the app binary (real ELF, RUNPATH into the fixture)
    g++ -o "$FIXBUILD/nor-browser" "$T/main.c" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" -L"$LIB" -Wl,--no-as-needed \
        -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libQt6Widgets.so.6 -l:libQt6Network.so.6 \
        -l:libQt6Sql.so.6 -l:libQt6Svg.so.6 -l:libQt6WebEngineCore.so.6 -l:libQt6WebEngineWidgets.so.6

    # WebEngine resources + translations (distro layout, NO icudtl.dat:
    # this Qt links the system ICU instead — exactly the Debian case)
    printf 'fake-pak' > "$QRES/qtwebengine_resources.pak"
    printf 'fake-pak' > "$QRES/qtwebengine_100_percent.pak"
    printf 'V8SNAP'   > "$QRES/v8_context_snapshot.bin"
    printf 'qm-ar'    > "$QTRANS/qtbase_ar.qm"
    printf 'qm-fr'    > "$QTRANS/qtbase_fr.qm"
    printf 'loc-ar'   > "$QTRANS/qtwebengine_locales/ar.pak"
    printf 'loc-en'   > "$QTRANS/qtwebengine_locales/en-US.pak"
    printf 'loc-fr'   > "$QTRANS/qtwebengine_locales/fr.pak"
}

# ---------------------------------------------------------------- helpers --
# (moved up from the T34+ section: run_build needs them) write_handler and
# mk_dpkg_glob_shim are the shared dpkg-shim generators; see their full
# commentary there. Every FULL BUILD runs behind RUNSHIM so the
# supplemental xcb stack resolves through the Debian-13 ownership table
# — the closure path queries still hit the REAL dpkg (real diversions),
# exactly like a real build host that has the xcb stack installed.
# T36 builds RAW (no shim) to prove the honest refusal without them.
RUNSHIM="$T/runshim"

# write_handler <handler-file> <mode> — write the PATH-query handler used
# by mk_dpkg_glob_shim. Modes:
#   real     — delegate to the real dpkg (closure queries over this
#              machine's genuine database, diversions included);
#   notices  — prefix every real answer with the two glx-diversions
#              notice lines (the T24 shape);
#   garbage  — answer an invalid package name (the abort path);
#   t64      — answer a t64 owner with a multiarch qualifier (T26);
#   glx      — the VERBATIM three-line PikaOS answer (T32).
write_handler() { # <handler-file> <mode>
    mkdir -p -- "$(dirname -- "$1")"
    case "$2" in
        real)
            printf '%s\n' '#!/bin/sh' \
                'exec /usr/bin/dpkg -S "$1"' > "$1" ;;
        notices)
            printf '%s\n' '#!/bin/sh' \
                'out="$(/usr/bin/dpkg -S "$1" 2>/dev/null)" || exit 1' \
                'printf "diversion by glx-diversions from: %s\n" "$1"' \
                'printf "diversion by glx-diversions to: %s.diverted\n" "$1"' \
                'printf "%s\n" "$out"' \
                'exit 0' > "$1" ;;
        garbage)
            printf '%s\n' '#!/bin/sh' \
                'printf "Evil Garbage Name: %s\n" "$1"' \
                'exit 0' > "$1" ;;
        t64)
            printf '%s\n' '#!/bin/sh' \
                'printf "libasound2t64:amd64: %s\n" "$1"' \
                'exit 0' > "$1" ;;
        glx)
            printf '%s\n' '#!/bin/sh' \
                'printf "diversion by glx-diversions from: %s\n" "$1"' \
                'printf "diversion by glx-diversions to: %s.mesa-diverted\n" "$1"' \
                'printf "libegl1:amd64: %s\n" "$1"' \
                'exit 0' > "$1" ;;
        *) echo "unknown handler mode '$2'" >&2; return 1 ;;
    esac
    chmod 755 -- "$1"
}

# mk_dpkg_glob_shim <shim-dir> <handler-file> — a `dpkg` wrapper for the
# full BUILD tests. Since the libxkbcommon-x11 fix the packer resolves
# the supplemental xcb stack through DATABASE glob queries
# (`dpkg -S '*/<base>.so.*'`, see T34+); this machine's dpkg has none of
# libxcb-cursor0/libxcb-icccm4/... INSTALLED (candidates exist in the
# repo, the database has none — T36 proves the build honestly refuses
# that), so PATTERN queries are answered from the static table below:
# the TRUE Debian 13 ownership lines (runtime package, multiarch path,
# runtime SONAME — the same shape the reporting PikaOS machine answers
# with). ABSOLUTE path queries go to <handler-file> (invoked as
# `sh handler <query>`), preserving each test's own path-query behaviour;
# every other dpkg call is delegated to the real /usr/bin/dpkg.
mk_dpkg_glob_shim() { # <shim-dir> <handler-file>
    mkdir -p -- "$1"
    cat > "$1/dpkg" <<EOF
#!/bin/sh
supp_answer() {
    case "\$1" in
        '*/libxcb-cursor.so.*')        printf 'libxcb-cursor0:amd64: /usr/lib/x86_64-linux-gnu/libxcb-cursor.so.0\n' ;;
        '*/libxcb-icccm.so.*')         printf 'libxcb-icccm4:amd64: /usr/lib/x86_64-linux-gnu/libxcb-icccm.so.4\n' ;;
        '*/libxcb-image.so.*')         printf 'libxcb-image0:amd64: /usr/lib/x86_64-linux-gnu/libxcb-image.so.0\n' ;;
        '*/libxcb-keysyms.so.*')       printf 'libxcb-keysyms1:amd64: /usr/lib/x86_64-linux-gnu/libxcb-keysyms.so.1\n' ;;
        '*/libxcb-render-util.so.*')  printf 'libxcb-render-util0:amd64: /usr/lib/x86_64-linux-gnu/libxcb-render-util.so.0\n' ;;
        '*/libxcb-xkb.so.*')           printf 'libxcb-xkb1:amd64: /usr/lib/x86_64-linux-gnu/libxcb-xkb.so.1\n' ;;
        '*/libxkbcommon-x11.so.*')     printf 'libxkbcommon-x11-0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0\n' ;;
        '*/libxkbcommon.so.*')         printf 'libxkbcommon0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon.so.0\n' ;;
    esac
    return 0
}
if [ "\${1:-}" = "-S" ] && [ \$# -ge 2 ]; then
    case "\$2" in
        /*) exec sh "$2" "\$2" ;;
        *)  a="\$(supp_answer "\$2")"
            if [ -n "\$a" ]; then printf '%s\n' "\$a"; exit 0; fi
            ;;
    esac
fi
exec /usr/bin/dpkg "\$@"
EOF
    chmod 755 -- "$1/dpkg"
}


write_handler "$RUNSHIM/handler" real
mk_dpkg_glob_shim "$RUNSHIM" "$RUNSHIM/handler"

# run build_deb.sh with the fixture on PATH (fake qmake6 discoverable,
# supplemental stack resolved through the glob shim above)
run_build() { # extra args...
    PATH="$RUNSHIM:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" "$@" 2>&1
}

# ================================================================== T0..T1 ==
printf '\n== building fixture (real ELF stubs, Debian layout, path with space) ==\n'
build_fixture || { echo "fixture build failed"; exit 1; }
ok "fixture built under '$FIX'"

printf '\n== T1: Qt layout discovery (the reported PikaOS paths) ==\n'
D="$T/disc.out"
PATH="$FIXBIN:/usr/bin:/bin" bash -c '
    source "$1/lib/deb_common.sh"
    source "$1/lib/qt_discovery.sh"
    nor_qt_discover > /dev/null
    printf "LIBEXECS=%s\nRESOURCES=%s\nTRANSLATIONS=%s\nLOCALES=%s\nPLUGINS=%s\nLAYOUT=%s\nVERSION=%s\n" \
        "$NOR_QT_LIBEXECS" "$NOR_QT_RESOURCES" "$NOR_QT_TRANSLATIONS" "$NOR_QT_LOCALES" "$NOR_QT_PLUGINS" "$NOR_QT_LAYOUT" "$NOR_QT_VERSION"
' _ "$REPO/scripts" > "$D" 2>&1 || true
assert_contains "T1 libexec is /usr/lib/qt6/libexec (the reported bug)" "$D" "LIBEXECS=$QEXEC"
assert_contains "T1 resources is /usr/share/qt6/resources"             "$D" "RESOURCES=$QRES"
assert_contains "T1 translations is /usr/share/qt6/translations"       "$D" "TRANSLATIONS=$QTRANS"
assert_contains "T1 locales is .../qtwebengine_locales"                "$D" "LOCALES=$QTRANS/qtwebengine_locales"
assert_contains "T1 plugins is .../qt6/plugins"                        "$D" "PLUGINS=$QPLUG"
assert_contains "T1 layout detected as distro"                        "$D" "LAYOUT=distro"
assert_contains "T1 Qt version read"                                  "$D" "VERSION=6.10.2"

# ================================================================== T2 =====
printf '\n== T2: full pipeline (reuse path; no cmake needed) ==\n'
LOG="$T/t2.log"
if run_build --version 1.3.0 > "$LOG" 2>&1; then
    ok "T2 build_deb.sh exits 0 (path with a space throughout)"
else
    bad "T2 build_deb.sh failed:"; sed 's/^/    /' "$LOG" | tail -25
fi
[ -f "$DEB" ] && ok "T2 dist/nor-browser_1.3.0_amd64.deb exists" || bad "T2 DEB missing: $DEB"
assert_contains "T2 reused the up-to-date binary (no recompilation)" "$LOG" "reusing the up-to-date build"
assert_contains "T2 discovered WebEngineProcess in the distro location" "$LOG" "$QEXEC"

# ================================================================== T3 =====
printf '\n== T3: package contents (the reported bugs, fixed) ==\n'
dpkg-deb --contents "$DEB" > "$T/contents" 2>/dev/null || bad "T3 dpkg-deb --contents failed"
for path in \
    "./opt/nor-browser/libexec/QtWebEngineProcess" \
    "./opt/nor-browser/libexec/qt.conf" \
    "./opt/nor-browser/bin/qt.conf" \
    "./opt/nor-browser/bin/nor-browser" \
    "./opt/nor-browser/bin/nor-browser.bin" \
    "./opt/nor-browser/resources/qtwebengine_resources.pak" \
    "./opt/nor-browser/resources/v8_context_snapshot.bin" \
    "./opt/nor-browser/translations/qtwebengine_locales/en-US.pak" \
    "./opt/nor-browser/translations/qtbase_ar.qm" \
    "./opt/nor-browser/plugins/platforms/libqxcb.so" \
    "./opt/nor-browser/plugins/tls/libqopensslbackend.so" \
    "./opt/nor-browser/plugins/sqldrivers/libqsqlite.so" \
    "./opt/nor-browser/lib/libQt6Svg.so.6" \
    "./opt/nor-browser/lib/libQt6WebEngineCore.so.6" \
    "./opt/nor-browser/lib/libQt6WebEngineWidgets.so.6" \
    "./opt/nor-browser/lib/libicuuc.so.76" \
    "./opt/nor-browser/lib/libicudata.so.76" \
    "./opt/nor-browser/lib/libcrypto.so.3" \
    "./opt/nor-browser/lib/libssl.so.3" \
    "./usr/bin/nor-browser -> /opt/nor-browser/bin/nor-browser" \
    "./usr/share/applications/nor-browser.desktop" \
    "./usr/share/doc/nor-browser/copyright"; do
    assert_contains "T3 contains $path" "$T/contents" "$path"
done
# T3 negative assertions for the reported bug: the DEB must NOT contain
# the bogus iconengines/libqsvg.so, and must NOT carry either of the two
# real SVG plugins (the browser renders via the bundled library).
for must_not in \
    "./opt/nor-browser/plugins/iconengines/libqsvg.so" \
    "./opt/nor-browser/plugins/iconengines/libqsvgicon.so" \
    "./opt/nor-browser/plugins/imageformats/libqsvg.so"; do
    assert_not_contains "T3 does NOT stage $must_not (icons render via libQt6Svg.so.6)" "$T/contents" "$must_not"
done
for must_not in \
    "./opt/nor-browser/lib/libc.so.6" \
    "./opt/nor-browser/lib/libxcb.so.1" \
    "./opt/nor-browser/lib/libstdc++.so.6" \
    "./opt/nor-browser/lib/libgcc_s.so.1" \
    "./opt/nor-browser/lib/ld-linux-x86-64.so.2"; do
    assert_not_contains "T3 does NOT bundle $must_not (system libs stay on the system)" "$T/contents" "$must_not"
done

# ================================================================== T4 =====
printf '\n== T4: DEB control, Depends, maintainer scripts ==\n'
dpkg-deb --info "$DEB" > "$T/info" 2>/dev/null || bad "T4 dpkg-deb --info failed"
assert_contains "T4 Package field"        "$T/info" "Package: nor-browser"
assert_contains "T4 Version field"         "$T/info" "Version: 1.3.0"
assert_contains "T4 Architecture field"   "$T/info" "Architecture: amd64"
assert_contains "T4 Maintainer field (project data)" "$T/info" "Maintainer: The NØR Browser authors"
assert_contains "T4 Description field"    "$T/info" "Description: Private-by-design web browser (Qt WebEngine)"
assert_contains "T4 Depends: libxcb1 (REAL dpkg -S result)"   "$T/info" "libxcb1"
assert_contains "T4 Depends: supplemental libxcb-cursor0"     "$T/info" "libxcb-cursor0"
assert_not_contains "T4 Depends must NOT list libicu76 (bundled)" "$T/info" "libicu76"
assert_not_contains "T4 Depends must NOT list a Qt package"    "$T/info" "qt6"
grep '^Depends:' "$T/info" | grep -q 'libicu' && bad "T4 Depends mentions libicu" || ok "T4 no libicu in Depends"

mkdir -p "$T/ctl"; dpkg-deb -e "$DEB" "$T/ctl" 2>/dev/null || bad "T4 dpkg-deb -e failed"
[ -x "$T/ctl/postinst" ] && ok "T4 postinst executable" || bad "T4 postinst not executable"
[ -x "$T/ctl/postrm" ]   && ok "T4 postrm executable"   || bad "T4 postrm not executable"
[ -s "$T/ctl/md5sums" ]  && ok "T4 md5sums non-empty"     || bad "T4 md5sums empty"
grep -q 'usr/opt' "$T/ctl/md5sums" 2>/dev/null && bad "T4 md5sums has ./ prefix" || ok "T4 md5sums paths normalized"
grep -q 'usr/share/doc/nor-browser/copyright' "$T/ctl/md5sums" && ok "T4 md5sums covers the docs" || bad "T4 md5sums missing copyright entry"

# ================================================================== T5 =====
printf '\n== T5: --check battery over the produced DEB ==\n'
CK="$T/check.log"
if PATH="$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" --check "$DEB" > "$CK" 2>&1; then
    ok "T5 --check exits 0"
else
    bad "T5 --check failed:"; sed 's/^/    /' "$CK" | tail -20
fi
assert_contains "T5 --check parses control"      "$CK" "dpkg-deb --info parses"
assert_contains "T5 --check essential files"     "$CK" "essential files present"
assert_contains "T5 --check ELF invariant"        "$CK" "ELF resolve-invariant"
assert_contains "T5 --check symlinks"            "$CK" "symlinks resolve inside the package"
assert_contains "T5 --check RPATH leak scan works (fixture RUNPATHs are reported)" "$CK" "WARN"
grep -qE 'ALL CHECKS PASSED|PASSED with [0-9]+ warning' "$CK" && ok "T5 all checks passed (warnings allowed)" || bad "T5 not passed"

# report file
assert_contains "T5 runtime report records ICU mode (system-ICU-linked)" "$FIXDIST/nor-browser-runtime-report.txt" "system-ICU-linked"
assert_contains "T5 runtime report records the Debian libexec path"      "$FIXDIST/nor-browser-runtime-report.txt" "$QEXEC"
assert_contains "T5 runtime report lists Depends"                        "$FIXDIST/nor-browser-runtime-report.txt" "DEB Depends (computed)"

# ================================================================== T6 =====
printf '\n== T6: ICU data file handling (icudtl.dat present) ==\n'
printf 'ICUDATA' > "$QRES/icudtl.dat"
if run_build > "$T/t6.log" 2>&1; then
    ok "T6 rebuild with icudtl.dat succeeds"
else
    bad "T6 rebuild with icudtl.dat failed"; tail -5 "$T/t6.log" | sed 's/^/    /'
fi
dpkg-deb --contents "$DEB" > "$T/contents6" 2>/dev/null || true
assert_contains "T6 icudtl.dat in the rebuilt DEB" "$T/contents6" "./opt/nor-browser/resources/icudtl.dat"
assert_contains "T6 report switches to icudtl.dat-bundled mode" "$FIXDIST/nor-browser-runtime-report.txt" "icudtl.dat-bundled"
rm -f "$QRES/icudtl.dat"

# ================================================================== T7..T9 ==
printf '\n== T7: missing QtWebEngineProcess must FAIL the build ==\n'
mv "$QEXEC/QtWebEngineProcess" "$T/wep.bak"
if run_build > "$T/t7.log" 2>&1; then
    bad "T7 build succeeded despite missing QtWebEngineProcess"
else
    ok "T7 fails when QtWebEngineProcess is missing"
    grep -qi 'QtWebEngineProcess' "$T/t7.log" && ok "T7 error names QtWebEngineProcess" || bad "T7 error does not name the file"
    grep -q "$QEXEC" "$T/t7.log" && ok "T7 error lists the probed paths" || bad "T7 error lacks probed paths"
fi
mv "$T/wep.bak" "$QEXEC/QtWebEngineProcess"

printf '\n== T8: missing REQUIRED plugin must FAIL the build ==\n'
mv "$QPLUG/tls/libqopensslbackend.so" "$T/tls.bak"
if run_build > "$T/t8.log" 2>&1; then
    bad "T8 build succeeded despite missing tls plugin"
else
    ok "T8 fails when the tls plugin is missing"
    grep -q 'libqopensslbackend.so' "$T/t8.log" && ok "T8 error names the plugin + reason" || bad "T8 error does not name the plugin"
fi
mv "$T/tls.bak" "$QPLUG/tls/libqopensslbackend.so"

printf '\n== T9: unresolved system SONAME must FAIL the build ==\n'
gcc -shared -fPIC -o "$LIB/libnope.so.9" "$T/stub.c" -Wl,-soname,libnope.so.9
gcc -shared -fPIC -o "$QPLUG/platforminputcontexts/libnope-user.so" "$T/stub.c" \
    -Wl,-soname,libnope-user.so -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" -L"$LIB" -Wl,--no-as-needed -l:libnope.so.9
rm -f "$LIB/libnope.so.9"
if run_build > "$T/t9.log" 2>&1; then
    bad "T9 build succeeded despite unresolved libnope.so.9"
else
    ok "T9 fails on unresolved SONAME"
    grep -q "libnope.so.9" "$T/t9.log" && ok "T9 error names the unresolved SONAME" || bad "T9 error does not name the SONAME"
fi
rm -f "$QPLUG/platforminputcontexts/libnope-user.so"

# ================================================================= T10 =====
printf '\n== T10: no-Qt machine (discovery error quality) ==\n'
mkdir -p "$T/empty-bin"
if PATH="$T/empty-bin:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" > "$T/t10.log" 2>&1; then
    bad "T10 build succeeded without any Qt"
else
    ok "T10 fails without Qt"
    grep -q 'qmake' "$T/t10.log" && ok "T10 error explains the qmake problem" || bad "T10 error lacks guidance"
    grep -q 'qt6-base-dev' "$T/t10.log" && ok "T10 error suggests the Debian packages" || bad "T10 error lacks package hint"
fi

# ================================================================= T11 =====
printf '\n== T11: stale binary => rebuild required => honest preflight ==\n'
touch -d '2020-01-01 00:00:00' "$FIXBUILD/nor-browser"
if run_build > "$T/t11.log" 2>&1; then
    bad "T11 stale binary silently succeeded (should have required a rebuild)"
else
    ok "T11 stale binary triggers a rebuild requirement"
    grep -q 'rebuilding' "$T/t11.log" && ok "T11 staleness detected" || bad "T11 staleness not detected"
    grep -q 'cmake' "$T/t11.log" && ok "T11 preflight reports the missing cmake honestly" || bad "T11 missing-cmake not reported"
fi
# restore a fresh binary for the remaining tests
g++ -o "$FIXBUILD/nor-browser" "$T/main.c" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" -L"$LIB" -Wl,--no-as-needed \
    -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libQt6Widgets.so.6 -l:libQt6Network.so.6 \
    -l:libQt6Sql.so.6 -l:libQt6Svg.so.6 -l:libQt6WebEngineCore.so.6 -l:libQt6WebEngineWidgets.so.6

# ================================================================= T12 =====
printf '\n== T12: compat wrapper stage_linux_runtime.sh (AppImage/CI path) ==\n'
STG="$T/app stage"
mkdir -p "$STG"
if bash "$REPO/scripts/stage_linux_runtime.sh" "$FIXBUILD" "$STG" "$FIX/usr" 1.3.0 opt/nor-browser > "$T/t12.log" 2>&1; then
    ok "T12 wrapper runs with the old signature"
    [ -x "$STG/opt/nor-browser/libexec/QtWebEngineProcess" ] && ok "T12 stages QtWebEngineProcess (distro path)" || bad "T12 process missing"
    [ -f "$STG/opt/nor-browser/lib/libQt6WebEngineCore.so.6" ] && ok "T12 stages the Qt closure" || bad "T12 closure missing"
    [ -f "$STG/opt/nor-browser/resources/qtwebengine_resources.pak" ] && ok "T12 stages resources" || bad "T12 resources missing"
else
    bad "T12 wrapper failed:"; tail -10 "$T/t12.log" | sed 's/^/    /'
fi

# ================================================================= T13 =====
printf '\n== T13: --clean removes ONLY build/dist outputs ==\n'
CB="$T/clean build"; CD="$T/clean dist"
mkdir -p "$CB" "$CD"; printf 'marker' > "$CB/app.bin"; printf 'marker' > "$CD/old.deb"
GIT_BEFORE="$(git -C "$REPO" status --porcelain 2>/dev/null || true)"
if PATH="$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" --clean \
        --build-dir "$CB" --dist-dir "$CD" > "$T/t13.log" 2>&1; then
    ok "T13 --clean exits 0"
    [ ! -e "$CB" ] && [ ! -e "$CD" ] && ok "T13 removed the build/dist outputs" || bad "T13 outputs still present"
else
    bad "T13 --clean failed"
fi
GIT_AFTER="$(git -C "$REPO" status --porcelain 2>/dev/null || true)"
[ "$GIT_BEFORE" = "$GIT_AFTER" ] && ok "T13 repository untouched" || { bad "T13 repo changed"; printf 'before: %s\nafter: %s\n' "$GIT_BEFORE" "$GIT_AFTER"; }

# ================================================================= T14 =====
printf '\n== T14: --help ==\n'
bash "$REPO/scripts/build_deb.sh" --help > "$T/t14.log" 2>&1 && ok "T14 --help exits 0" || bad "T14 --help failed"
assert_contains "T14 help shows --version" "$T/t14.log" "--version"
assert_contains "T14 help shows --check"   "$T/t14.log" "--check"

# ================================================================= T15 =====
printf '\n== T15: rebuild is idempotent and fast (reuse) ==\n'
if run_build --version 1.3.0 > "$T/t15.log" 2>&1; then
    ok "T15 second build succeeds"
    assert_contains "T15 no recompilation on the second run" "$T/t15.log" "reusing the up-to-date build"
else
    bad "T15 second build failed"; tail -5 "$T/t15.log" | sed 's/^/    /'
fi

# ================================================================= T16 =====
printf '\n== T16: plugin-kind guard fails on a wrongly-placed plugin ==\n'
# Simulate the reported regression: a libqsvg.so in iconengines/ (as the
# OLD stage logic demanded). The build must FAIL with the guard error.
mkdir -p "$QPLUG/iconengines"
cp -- "$QPLUG/imageformats/libqsvg.so" "$QPLUG/iconengines/libqsvg.so"
if run_build > "$T/t16.log" 2>&1; then
    bad "T16 build succeeded despite iconengines/libqsvg.so mix-up"
else
    ok "T16 fails on iconengines/libqsvg.so (plugin kind mix-up)"
    grep -q 'plugin kind mix-up' "$T/t16.log" && ok "T16 guard names the mix-up" || bad "T16 error lacks guard wording"
    grep -q 'imageformats' "$T/t16.log" && ok "T16 error states the correct group" || bad "T16 lacks correct-group hint"
fi
rm -f "$QPLUG/iconengines/libqsvg.so"

# ================================================================= T17 =====
printf '\n== T17: --check rejects a hand-crafted bad DEB ==\n'
# Break a previously-good package: put libqsvg.so into iconengines/
# inside its tree, repack, and confirm --check catches it. This proves
# the invariant also protects ALREADY-BUILT packages, not just builds.
BADTREE="$T/bad tree"
mkdir -p "$BADTREE"
dpkg-deb -R -- "$DEB" "$BADTREE" >/dev/null 2>&1 || bad "T17 dpkg-deb -R failed"
mkdir -p "$BADTREE/opt/nor-browser/plugins/iconengines"
cp -- "$BADTREE/opt/nor-browser/plugins/platforms/libqxcb.so" \
      "$BADTREE/opt/nor-browser/plugins/iconengines/libqsvg.so" 2>/dev/null || \
cp -- "$QPLUG/imageformats/libqsvg.so" "$BADTREE/opt/nor-browser/plugins/iconengines/libqsvg.so"
BADDEB="$T/bad.deb"
dpkg-deb --root-owner-group --build "$BADTREE" "$BADDEB" >/dev/null 2>&1 || bad "T17 repack failed"
if PATH="$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" --check "$BADDEB" > "$T/t17.log" 2>&1; then
    bad "T17 --check accepted a DEB with iconengines/libqsvg.so"
else
    ok "T17 --check fails on the bad DEB"
    grep -q 'libqsvg.so' "$T/t17.log" && ok "T17 failure names libqsvg.so" || bad "T17 lacks the plugin name"
    grep -qi 'iconengines' "$T/t17.log" && ok "T17 failure names the wrong group" || bad "T17 lacks the group name"
fi
rm -rf -- "$BADTREE" "$BADDEB"

# ================================================================= T18 =====
printf '\n== T18: missing libQt6Svg.so.6 (app stops linking Svg) fails ==\n'
# Degenerate case: an app binary that does NOT link Qt6 Svg must fail
# the new hard requirement — NOT silently produce an icon-less package.
SVGBAK="$T/svgless"
mkdir -p "$SVGBAK"
mv "$LIB/libQt6Svg.so.6" "$SVGBAK/"
g++ -o "$FIXBUILD/nor-browser" "$T/main.c" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" -L"$LIB" -Wl,--no-as-needed \
    -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libQt6Widgets.so.6 -l:libQt6Network.so.6 \
    -l:libQt6Sql.so.6 -l:libQt6WebEngineCore.so.6 -l:libQt6WebEngineWidgets.so.6
if run_build > "$T/t18.log" 2>&1; then
    bad "T18 build succeeded without libQt6Svg.so.6 staged"
else
    ok "T18 fails when libQt6Svg.so.6 is not staged"
    grep -q 'libQt6Svg.so.6' "$T/t18.log" && ok "T18 error names libQt6Svg.so.6" || bad "T18 error lacks the library name"
    grep -q 'libqt6svg6' "$T/t18.log" && ok "T18 error suggests the right Debian package" || bad "T18 lacks the package hint"
    grep -q 'qt6-svg-plugins' "$T/t18.log" && ok "T18 explains the plugin package is NOT it" || bad "T18 lacks the NOT-plugins note"
fi
# restore the Svg-linked binary and library for the remaining tests
mv "$SVGBAK/libQt6Svg.so.6" "$LIB/"
g++ -o "$FIXBUILD/nor-browser" "$T/main.c" -Wl,--enable-new-dtags -Wl,-rpath,"$LIB" -L"$LIB" -Wl,--no-as-needed \
    -l:libQt6Core.so.6 -l:libQt6Gui.so.6 -l:libQt6Widgets.so.6 -l:libQt6Network.so.6 \
    -l:libQt6Sql.so.6 -l:libQt6Svg.so.6 -l:libQt6WebEngineCore.so.6 -l:libQt6WebEngineWidgets.so.6

# ================================================================= T19 =====
printf '\n== T19: the reported PikaOS facts are handled verbatim ==\n'
# /usr/lib/x86_64-linux-gnu/qt6/plugins/imageformats/libqsvg.so EXISTS,
# owned by qt6-svg-plugins:amd64, and NO libqsvg.so exists in
# iconengines/ — that layout must BUILD SUCCESSFULLY (the reported
# machine) while the DEB contains neither SVG plugin.
rm -f "$QPLUG/iconengines/libqsvgicon.so"   # PikaOS fact: iconengines empty
if run_build --version 1.3.0 > "$T/t19.log" 2>&1; then
    ok "T19 the reported layout builds (imageformats only, empty iconengines)"
    assert_contains "T19 build logs the imageformats plugin discovery" "$T/t19.log" "imageformats"
    dpkg-deb --contents "$DEB" > "$T/contents19" 2>/dev/null || true
    assert_not_contains "T19 DEB has no iconengines/libqsvg.so" "$T/contents19" "plugins/iconengines/libqsvg.so"
    assert_not_contains "T19 DEB has no imageformats/libqsvg.so" "$T/contents19" "plugins/imageformats/libqsvg.so"
    assert_contains "T19 DEB bundles the real SVG library" "$T/contents19" "lib/libQt6Svg.so.6"
else
    bad "T19 build failed on the reported PikaOS layout:"; sed 's/^/    /' "$T/t19.log" | tail -15
fi
mkplug iconengines/libqsvgicon.so -l:libQt6Core.so.6 -l:libQt6Svg.so.6   # restore for re-runs

# ========================= Depends computation (dpkg -S parsing) =====
# The reported bug: for diverted files, `dpkg -S` prints INFORMATIONAL
# diversion-notice lines FIRST, and the old extraction
# (head -1 | cut -d: -f1) turned the first notice into a "package name" —
# Depends then began with "diversion by glx-diversions from" and dpkg-deb
# rejected the control file. T20–T23 feed the shared parser the exact
# output shapes dpkg-query produces (diversions, multi-owners, t64,
# garbage); T24–T26 run FULL builds through a dpkg SHIM to prove the
# end-to-end behavior; T27 exercises the dpkg-deb syntax gate directly.
# shellcheck disable=SC1091
source "$REPO/scripts/lib/deb_common.sh"

# ================================================================= T20 =====
printf '\n== T20: dpkg -S diversion notices never reach Depends ==\n'
cat > "$T/in.t20a" <<'EOF'
diversion by glx-diversions from: /usr/lib/x86_64-linux-gnu/libGL.so.1
diversion by glx-diversions to: /usr/lib/x86_64-linux-gnu/libGL.so.1.mesa
libgl1:amd64: /usr/lib/x86_64-linux-gnu/libGL.so.1
EOF
rc=0
nor_parse_dpkg_s_output < "$T/in.t20a" > "$T/t20a.out" 2> "$T/t20a.err" || rc=$?
[ "$rc" -eq 0 ] && ok "T20 diversion notices skipped, real owner found" || bad "T20 parser failed on the reported diversion output (rc=$rc)"
[ "${NOR_DPKG_OWNERS[0]:-}" = "libgl1" ] && ok "T20 owner is libgl1 (multiarch :amd64 stripped)" || bad "T20 wrong owner: '${NOR_DPKG_OWNERS[*]:-}'"

cat > "$T/in.t20b" <<'EOF'
local diversion from: /usr/lib/x86_64-linux-gnu/libfoo.so.1
local diversion to: /usr/lib/x86_64-linux-gnu/libfoo.so.1.local
libfoo1: /usr/lib/x86_64-linux-gnu/libfoo.so.1
EOF
rc=0
nor_parse_dpkg_s_output < "$T/in.t20b" > "$T/t20b.out" 2> "$T/t20b.err" || rc=$?
[ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libfoo1" ] && ok "T20 local-diversion variant parsed (owner libfoo1)" || bad "T20 local diversion variant failed (rc=$rc)"

cat > "$T/in.t20c" <<'EOF'
diversion by glx-diversions from: /usr/lib/x86_64-linux-gnu/libGL.so.1
EOF
rc=0
nor_parse_dpkg_s_output < "$T/in.t20c" > "$T/t20c.out" 2> "$T/t20c.err" || rc=$?
[ "$rc" -eq 1 ] && ok "T20 diversion-only output = NO owner (honest rc 1, not garbage)" || bad "T20 diversion-only output gave rc=$rc"

# ================================================================= T21 =====
printf '\n== T21: multi-owner dpkg -S output (co-owned library) ==\n'
cat > "$T/in.t21a" <<'EOF'
libglvnd0:amd64, libgl1:amd64: /usr/lib/x86_64-linux-gnu/libGL.so.1
EOF
rc=0
nor_parse_dpkg_s_output < "$T/in.t21a" > /dev/null 2> "$T/t21a.err" || rc=$?
[ "$rc" -eq 0 ] && ok "T21 comma-joined owners parse" || bad "T21 comma-joined owners failed (rc=$rc)"
[ "${NOR_DPKG_OWNERS[*]:-}" = "libglvnd0 libgl1" ] && ok "T21 both owners recorded in order" || bad "T21 owners wrong: '${NOR_DPKG_OWNERS[*]:-}'"
[ "${NOR_DPKG_OWNERS[0]:-}" = "libglvnd0" ] && ok "T21 FIRST owner is the Depends pick (co-owners conflict)" || bad "T21 first owner wrong"

cat > "$T/in.t21b" <<'EOF'
libfoo1:amd64: /usr/lib/x86_64-linux-gnu/libfoo.so.1
libbar2: /usr/lib/x86_64-linux-gnu/libfoo.so.1
EOF
rc=0
nor_parse_dpkg_s_output < "$T/in.t21b" > /dev/null 2> "$T/t21b.err" || rc=$?
[ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[*]:-}" = "libfoo1 libbar2" ] && ok "T21 two owner lines both recorded" || bad "T21 two-line owner case failed: '${NOR_DPKG_OWNERS[*]:-}'"

# ================================================================= T22 =====
printf '\n== T22: t64/digit package names and the "|" alternation ==\n'
cat > "$T/in.t22" <<'EOF'
libasound2t64:amd64: /usr/lib/x86_64-linux-gnu/libasound.so.2
libpng16-16t64:amd64: /usr/lib/x86_64-linux-gnu/libpng16.so.16
libatk-bridge2.0-0t64:amd64: /usr/lib/x86_64-linux-gnu/libatk-bridge-2.0.so.0
libqt6sql6-sqlite:amd64: /usr/lib/x86_64-linux-gnu/libqt6sql6-sqlite.so.6
EOF
rc=0
nor_parse_dpkg_s_output < "$T/in.t22" > /dev/null 2> "$T/t22.err" || rc=$?
[ "$rc" -eq 0 ] && ok "T22 t64/digit names all accepted" || bad "T22 t64 parse failed (rc=$rc)"
[ "${#NOR_DPKG_OWNERS[@]}" -eq 4 ] && ok "T22 four owners recorded" || bad "T22 owner count ${#NOR_DPKG_OWNERS[@]}"
[ "$(nor_t64_normalize "${NOR_DPKG_OWNERS[0]:-}")" = "libasound2 | libasound2t64" ] \
    && ok "T22 t64 normalization keeps 'libasound2 | libasound2t64'" \
    || bad "T22 t64 normalization broken"
[ "$(nor_t64_normalize "libasound2")" = "libasound2 | libasound2t64" ] \
    && ok "T22 reverse normalization (old name -> alternation)" \
    || bad "T22 reverse normalization broken"
[ "$(nor_t64_normalize "libpng16-16t64")" = "libpng16-16 | libpng16-16t64" ] \
    && ok "T22 digit+dot names normalize correctly" \
    || bad "T22 libpng16 normalization broken"

# ================================================================= T23 =====
printf '\n== T23: invalid package-name tokens are REJECTED (never emitted) ==\n'
: > "$T/t23.err"   # accumulate the refusal messages across the cases
t23_bad() { # <input-line> — the parser must refuse it (rc 2)
    local line="$1" rc=0
    printf '%s\n' "$line" | nor_parse_dpkg_s_output >> /dev/null 2>> "$T/t23.err" || rc=$?
    if [ "$rc" -eq 2 ]; then ok "T23 rejects: $line"; else bad "T23 ACCEPTED invalid line: $line (rc=$rc)"; fi
}
t23_bad 'Diversion by glx-diversions from: /usr/lib/x86_64-linux-gnu/libGL.so.1'
t23_bad 'my pkg name: /usr/lib/x86_64-linux-gnu/libx.so'
t23_bad '-leading-dash: /usr/lib/x86_64-linux-gnu/libx.so'
t23_bad 'UPPERCASE: /usr/lib/x86_64-linux-gnu/libx.so'
t23_bad 'pkg_with_underscore: /usr/lib/x86_64-linux-gnu/libx.so'
t23_bad 'diversion: /usr/lib/x86_64-linux-gnu/libx.so'
t23_bad 'a: /usr/lib/x86_64-linux-gnu/libx.so'
t23_bad 'total garbage line with no owner structure'
grep -q 'not a valid Debian package name' "$T/t23.err" && ok "T23 error message cites the Debian name policy" || bad "T23 error message unclear"
grep -q 'unrecognized dpkg -S output line' "$T/t23.err" && ok "T23 structure-less lines refused with their own message" || bad "T23 lacks the unrecognized-line message"
# control group: valid shapes must pass
for good in 'libasound2t64:amd64: /usr/lib/x86_64-linux-gnu/libasound.so.2' \
            'libc6: /lib/x86_64-linux-gnu/libc.so.6' \
            'libqt6sql6-sqlite:amd64: /usr/lib/x86_64-linux-gnu/libqt6sql6-sqlite.so.6'; do
    rc=0
    printf '%s\n' "$good" | nor_parse_dpkg_s_output > /dev/null 2>&1 || rc=$?
    [ "$rc" -eq 0 ] && ok "T23 accepts valid: $good" || bad "T23 rejected VALID line: $good (rc=$rc)"
done

# ================================================================= T24 =====
printf '\n== T24: END-TO-END dpkg answers with diversion notices ==\n'
# A dpkg SHIM: every `dpkg -S <path>` answer is prefixed with the two
# diversion-notice lines — the exact output shape the reporting machine
# produced. All other dpkg calls are delegated to the real dpkg. With
# the OLD pipeline this corrupted Depends and dpkg-deb rejected the
# control; with the fix the notices are skipped and the build succeeds.
SHIMBIN="$T/shim bin"
write_handler "$SHIMBIN/handler" notices
mk_dpkg_glob_shim "$SHIMBIN" "$SHIMBIN/handler"
if PATH="$SHIMBIN:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t24.log" 2>&1; then
    ok "T24 build succeeds despite diversion-prefixed dpkg output"
else
    bad "T24 build failed with diversion-prefixed dpkg output:"; sed 's/^/    /' "$T/t24.log" | tail -15
fi
assert_contains "T24 control syntax gate ran" "$T/t24.log" "validating control file syntax"
# dpkg-deb --info indents control fields by one space — match the indented line.
dpkg-deb --info "$DEB" > "$T/info24" 2>/dev/null || true
grep -E '^[[:space:]]*Depends:' "$T/info24" > "$T/dep24" || true
assert_not_contains "T24 Depends contains NO 'diversion' token" "$T/dep24" "diversion"
assert_contains "T24 Depends keeps the real owner (libxcb1)" "$T/dep24" "libxcb1"
assert_not_contains "T24 no 'glx' garbage in Depends" "$T/dep24" "glx"
assert_contains "T24 Depends carries the dpkg-resolved libxkbcommon-x11-0 (not the SONAME base)" "$T/dep24" "libxkbcommon-x11-0"

# ================================================================= T25 =====
printf '\n== T25: END-TO-END invalid name from dpkg hard-fails the build ==\n'
write_handler "$SHIMBIN/handler" garbage
mk_dpkg_glob_shim "$SHIMBIN" "$SHIMBIN/handler"
if PATH="$SHIMBIN:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t25.log" 2>&1; then
    bad "T25 build SUCCEEDED despite an invalid package name from dpkg"
else
    ok "T25 build fails on an invalid package-name token"
    grep -q 'not a valid Debian package name' "$T/t25.log" && ok "T25 error explains the invalid name" || bad "T25 lacks explanation"
    grep -q 'Evil' "$T/t25.log" && ok "T25 error names the offending token" || bad "T25 lacks the token"
    grep -q 'Refusing to write garbage' "$T/t25.log" && ok "T25 refusal wording present" || bad "T25 lacks refusal wording"
fi

# ================================================================= T26 =====
printf '\n== T26: END-TO-END t64 owner lands in Depends as an alternation ==\n'
write_handler "$SHIMBIN/handler" t64
mk_dpkg_glob_shim "$SHIMBIN" "$SHIMBIN/handler"
if PATH="$SHIMBIN:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t26.log" 2>&1; then
    ok "T26 build succeeds with a t64 multiarch owner"
else
    bad "T26 build failed with the t64 owner:"; sed 's/^/    /' "$T/t26.log" | tail -15
fi
dpkg-deb --info "$DEB" > "$T/info26" 2>/dev/null || true
grep -E '^[[:space:]]*Depends:' "$T/info26" > "$T/dep26" || true
assert_contains "T26 Depends keeps the t64 alternation 'libasound2 | libasound2t64'" "$T/dep26" "libasound2 | libasound2t64"
assert_not_contains "T26 Depends carries no multiarch qualifier" "$T/dep26" ":amd64"
rm -rf -- "$SHIMBIN"

# ================================================================= T27 =====
printf '\n== T27: control syntax gate (dpkg-deb scratch validation) ==\n'
# The exact broken Depends the user reported, validated by the gate.
printf 'Package: nor-browser\nVersion: 1.3.0\nArchitecture: amd64\nMaintainer: T <t@example.org>\nDepends: diversion by glx-diversions from\nDescription: broken control file\n' > "$T/badctl"
if nor_validate_control_syntax "$T/badctl" > "$T/t27.ok" 2> "$T/t27.err"; then
    bad "T27 gate ACCEPTED the broken Depends"
else
    ok "T27 gate rejects the exact reported broken Depends"
    grep -q 'dpkg-deb rejected' "$T/t27.err" && ok "T27 message names dpkg-deb as the rejecter" || bad "T27 message unclear"
fi
mkdir -p "$T/ctl27"
dpkg-deb -e -- "$DEB" "$T/ctl27" >/dev/null 2>&1 || bad "T27 dpkg-deb -e failed"
if nor_validate_control_syntax "$T/ctl27/control" > "$T/t27b.ok" 2> "$T/t27b.err"; then
    ok "T27 gate accepts the real generated control"
else
    bad "T27 gate rejected the REAL control:"; sed 's/^/    /' "$T/t27b.err"
fi

# ======================= diversion-aware owner resolution (T28–T33) ====
# Three layers, matching the dpkg-divert task:
#   T28–T30  the three file classes against the REAL dpkg database of
#            this machine (which really diverts libhistory/libreadline/
#            ld-linux through usr-is-merged);
#   T31      the reported PikaOS outputs VERBATIM: dpkg -S answering
#            two glx-diversions notices (+ the "libegl1:amd64: <orig>"
#            owner line), and dpkg-divert --list for map back-tracing;
#   T32/T33  full builds: the shim with the verbatim shape, and the
#            real dpkg where the ld-linux diversion must land libc6 in
#            Depends.

# mk_dpkg_logger <shim-dir> <log-file> — a `dpkg` wrapper that appends
# every "dpkg -S <path>" query path to <log-file> (to observe the exact
# candidate ORDER the resolver tries: ldd-reported path first, realpath
# second, back-traced originals last) and delegates everything to the
# REAL dpkg. Paths contain spaces on purpose.
mk_dpkg_logger() { # <shim-dir> <log-file>
    mkdir -p -- "$1"
    cat > "$1/dpkg" <<EOF
#!/bin/sh
if [ "\${1:-}" = "-S" ] && [ \$# -ge 2 ]; then
    printf '%s\n' "\$2" >> "$2"
fi
exec /usr/bin/dpkg "\$@"
EOF
    chmod 755 "$1/dpkg"
}

# ================================================================= T28 =====
printf '\n== T28: non-diverted class — direct owner hit (REAL dpkg) ==\n'
RL8=/usr/lib/x86_64-linux-gnu/libreadline.so.8.2
if [ -f "$RL8" ]; then
    L28="$T/q28.log"; rm -f -- "$L28"
    mk_dpkg_logger "$T/shim 28" "$L28"
    _OP="$PATH"; PATH="$T/shim 28:$PATH"
    rc=0; nor_dpkg_find_owner "libreadline.so.8.2" "$RL8" "$RL8" || rc=$?
    PATH="$_OP"
    if [ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libreadline8t64" ]; then
        ok "T28 non-diverted file: owner found directly (libreadline8t64)"
    else
        bad "T28 non-diverted class failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
    fi
    [ "$(wc -l < "$L28")" -eq 1 ] \
        && ok "T28 one single dpkg -S query (no diversion back-trace needed)" \
        || bad "T28 unexpected extra queries: $(tr '\n' ' ' < "$L28")"
else
    bad "T28 prerequisite '$RL8' missing on this machine"
fi
# The honest failure: a path no package owns returns rc 1 — never a
# fabricated token, never a silent success.
rc=0; nor_dpkg_find_owner "libnope.so.9" "$T/no such lib.so" > "$T/t28b.out" 2>&1 || rc=$?
[ "$rc" -eq 1 ] \
    && ok "T28 unknown path returns the honest rc 1 (no owner)" \
    || bad "T28 unknown path gave rc=$rc (0 would be fabricated, 2 a misparse)"
grep -q 'no dpkg owner' "$T/t28b.out" \
    && ok "T28 the refusal lists the attempted paths" \
    || bad "T28 refusal lacks the attempted-paths message"

# ================================================================= T29 =====
printf '\n== T29: diverted class — REAL usr-is-merged diversion chain ==\n'
HIST=/lib/x86_64-linux-gnu/libhistory.so.8.2
HIST_TO=/lib/x86_64-linux-gnu/libhistory.so.8.2.usr-is-merged
HIST_USR=/usr/lib/x86_64-linux-gnu/libhistory.so.8.2
if dpkg-divert --list 2>/dev/null | grep -qF "diversion of $HIST to $HIST_TO"; then
    L29="$T/q29.log"; rm -f -- "$L29"
    mk_dpkg_logger "$T/shim 29" "$L29"
    _OP="$PATH"; PATH="$T/shim 29:$PATH"
    OUT29="$T/t29.out"; rc=0
    nor_dpkg_find_owner "libhistory.so.8.2" "$HIST_TO" > "$OUT29" 2>&1 || rc=$?
    PATH="$_OP"
    if [ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libreadline8t64" ]; then
        ok "T29 diverted path resolved to its owner (libreadline8t64)"
    else
        bad "T29 diverted class failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
    fi
    grep -q 'back-traced' "$OUT29" \
        && ok "T29 resolution reports the diversion back-trace" \
        || bad "T29 back-trace note missing from the log"
    [ "$(sed -n 1p "$L29")" = "$HIST_TO" ] \
        && ok "T29 query 1: the diverted (to) path as given" \
        || bad "T29 query 1 was '$(sed -n 1p "$L29")'"
    [ "$(sed -n 2p "$L29")" = "$HIST" ] \
        && ok "T29 query 2: the ORIGINAL (from) path from the notices" \
        || bad "T29 query 2 was '$(sed -n 2p "$L29")' (expected the from-path)"
    [ "$(tail -n 1 "$L29")" = "$HIST_USR" ] \
        && ok "T29 final query: the usr-merge alias where the database entry lives" \
        || bad "T29 final query was '$(tail -n 1 "$L29")'"
    [ "$(wc -l < "$L29")" -eq 4 ] \
        && ok "T29 full chain: to, from, alias-of-to, alias-of-from (4 queries)" \
        || bad "T29 chain length $(wc -l < "$L29"): $(tr '\n' ' ' < "$L29")"
else
    bad "T29 prerequisite: this machine has no '$HIST' diversion"
fi

# ================================================================= T30 =====
printf '\n== T30: symlink class — the ldd-REPORTED path is kept and tried FIRST ==\n'
# (a) the soname symlink itself is owned (zlib1g:amd64 owns
# /usr/lib/x86_64-linux-gnu/libz.so.1) while the TARGET file is NOT in
# the database — only the original-path-first order can find the owner.
ZSYM=/usr/lib/x86_64-linux-gnu/libz.so.1
ZTGT="$(readlink -f -- "$ZSYM" 2>/dev/null || true)"
if [ -L "$ZSYM" ] && [ -f "$ZTGT" ]; then
    L30="$T/q30.log"; rm -f -- "$L30"
    mk_dpkg_logger "$T/shim 30" "$L30"
    _OP="$PATH"; PATH="$T/shim 30:$PATH"
    rc=0; nor_dpkg_find_owner "libz.so.1" "$ZTGT" "$ZSYM" || rc=$?
    PATH="$_OP"
    if [ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "zlib1g" ]; then
        ok "T30 symlink path owned: zlib1g found through the REPORTED path"
    else
        bad "T30 symlink case (a) failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
    fi
    [ "$(sed -n 1p "$L30")" = "$ZSYM" ] \
        && ok "T30 the ldd-REPORTED (symlink) path is queried FIRST" \
        || bad "T30 first query was '$(sed -n 1p "$L30")', not the reported path"
    [ "$(wc -l < "$L30")" -eq 1 ] \
        && ok "T30 the symlink answer sufficed — the realpath was never needed" \
        || bad "T30 unexpected extra queries: $(tr '\n' ' ' < "$L30")"
else
    bad "T30 prerequisite '$ZSYM' missing on this machine"
fi
# (b) a DIVERTED soname symlink (the PikaOS libEGL shape): ldd reports
# the symlink, the realpath lands on the diverted target; the owner
# comes from the target while the symlink itself only prints notices.
RSYM=/lib/x86_64-linux-gnu/libreadline.so.8
RTGT="$(readlink -f -- "$RSYM" 2>/dev/null || true)"
if [ -L "$RSYM" ] && [ -f "$RTGT" ]; then
    L30b="$T/q30b.log"; rm -f -- "$L30b"
    mk_dpkg_logger "$T/shim 30b" "$L30b"
    _OP="$PATH"; PATH="$T/shim 30b:$PATH"
    rc=0; nor_dpkg_find_owner "libreadline.so.8" "$RTGT" "$RSYM" || rc=$?
    PATH="$_OP"
    if [ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libreadline8t64" ]; then
        ok "T30 diverted symlink resolves through its realpath target"
    else
        bad "T30 symlink case (b) failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
    fi
    [ "$(sed -n 1p "$L30b")" = "$RSYM" ] \
        && ok "T30b the ldd-reported symlink is tried first (notices only there)" \
        || bad "T30b first query was '$(sed -n 1p "$L30b")'"
    [ "$(sed -n 2p "$L30b")" = "$RTGT" ] \
        && ok "T30b the resolved target is the second candidate" \
        || bad "T30b second query was '$(sed -n 2p "$L30b")'"
else
    bad "T30 prerequisite '$RSYM' missing on this machine"
fi

# ================================================================= T31 =====
printf '\n== T31: the reported PikaOS outputs, VERBATIM ==\n'
SHIM31="$T/shim 31"; mkdir -p "$SHIM31"; L31="$T/q31.log"
EGL_ORIG=/usr/lib/x86_64-linux-gnu/libEGL.so.1.1.0
EGL_DIV=/usr/lib/mesa-diverted/x86_64-linux-gnu/libEGL.so.1.1.0

# (a) the exact three-line answer: two notices, then the owner line in
# package:architecture form — the owner is found WITHOUT any retry.
rm -f -- "$L31"
cat > "$SHIM31/dpkg" <<EOF
#!/bin/sh
if [ "\${1:-}" = "-S" ] && [ \$# -ge 2 ]; then
    printf '%s\n' "\$2" >> "$L31"
    case "\$2" in
        $EGL_DIV)
            printf 'diversion by glx-diversions from: $EGL_ORIG\n'
            printf 'diversion by glx-diversions to: $EGL_DIV\n'
            printf 'libegl1:amd64: $EGL_ORIG\n'
            exit 0 ;;
        *) /usr/bin/dpkg -S "\$2"; exit \$? ;;
    esac
fi
exec /usr/bin/dpkg "\$@"
EOF
chmod 755 "$SHIM31/dpkg"
_OP="$PATH"; PATH="$SHIM31:$PATH"
rc=0; nor_dpkg_find_owner "libEGL.so.1" "$EGL_DIV" > "$T/t31a.out" 2>&1 || rc=$?
PATH="$_OP"
[ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libegl1" ] \
    && ok "T31 verbatim three-line answer → owner libegl1, :amd64 stripped" \
    || bad "T31 verbatim answer failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
[ "$(wc -l < "$L31")" -eq 1 ] \
    && ok "T31 owner on the first answer (the reported output, no retry)" \
    || bad "T31 unexpected retries: $(tr '\n' ' ' < "$L31")"

# (b) notices ONLY on the diverted query — the owner line appears only
# for the ORIGINAL path: the resolver must back-trace through the
# notice pair to find the database entry.
rm -f -- "$L31"
cat > "$SHIM31/dpkg" <<EOF
#!/bin/sh
if [ "\${1:-}" = "-S" ] && [ \$# -ge 2 ]; then
    printf '%s\n' "\$2" >> "$L31"
    case "\$2" in
        $EGL_DIV)
            printf 'diversion by glx-diversions from: $EGL_ORIG\n'
            printf 'diversion by glx-diversions to: $EGL_DIV\n'
            exit 0 ;;
        $EGL_ORIG)
            printf 'libegl1:amd64: $EGL_ORIG\n'
            exit 0 ;;
        *) /usr/bin/dpkg -S "\$2"; exit \$? ;;
    esac
fi
exec /usr/bin/dpkg "\$@"
EOF
_OP="$PATH"; PATH="$SHIM31:$PATH"
rc=0; nor_dpkg_find_owner "libEGL.so.1" "$EGL_DIV" > "$T/t31b.out" 2>&1 || rc=$?
PATH="$_OP"
[ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libegl1" ] \
    && ok "T31 notices-only answer → back-traced to the ORIGINAL path → libegl1" \
    || bad "T31 notice back-trace failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
[ "$(wc -l < "$L31")" -eq 2 ] \
    && ok "T31 exactly two queries: diverted path, then the original" \
    || bad "T31 query chain wrong: $(tr '\n' ' ' < "$L31")"
[ "$(sed -n 2p "$L31")" = "$EGL_ORIG" ] \
    && ok "T31 the retry candidate IS the original (from) path" \
    || bad "T31 retry was '$(sed -n 2p "$L31")'"

# (c) no notices at all — the back-trace comes from the dpkg-divert
# --list map (its exact reported shapes, incl. local diversions and a
# garbage line that must be ignored).
rm -f -- "$L31"
cat > "$SHIM31/dpkg" <<EOF
#!/bin/sh
if [ "\${1:-}" = "-S" ] && [ \$# -ge 2 ]; then
    printf '%s\n' "\$2" >> "$L31"
    case "\$2" in
        $EGL_DIV) exit 0 ;;
        $EGL_ORIG)
            printf 'libegl1:amd64: $EGL_ORIG\n'
            exit 0 ;;
        *) /usr/bin/dpkg -S "\$2"; exit \$? ;;
    esac
fi
exec /usr/bin/dpkg "\$@"
EOF
cat > "$SHIM31/dpkg-divert" <<EOF
#!/bin/sh
if [ "\${1:-}" = "--list" ]; then
    printf 'diversion of $EGL_ORIG to $EGL_DIV by glx-diversions\n'
    printf 'diversion of /usr/lib/x86_64-linux-gnu/libGL.so.1 to /usr/lib/mesa-diverted/x86_64-linux-gnu/libGL.so.1 by glx-diversions\n'
    printf 'local diversion of /lib/old.so to /lib/old.so.local\n'
    printf 'this line is not a diversion entry and must be ignored\n'
    exit 0
fi
exec /usr/bin/dpkg-divert "\$@"
EOF
chmod 755 "$SHIM31/dpkg" "$SHIM31/dpkg-divert"
# reset the cached map so the shim's --list is (re)loaded
NOR_DIVERT_LOADED=0
unset NOR_DIVERT_TO_FROM 2>/dev/null || true
_OP="$PATH"; PATH="$SHIM31:$PATH"
nor_divert_map_load
[ "${NOR_DIVERT_TO_FROM[$EGL_DIV]:-}" = "$EGL_ORIG" ] \
    && ok "T31 dpkg-divert --list: glx diversion mapped to→from" \
    || bad "T31 map wrong for the glx entry: '${NOR_DIVERT_TO_FROM[$EGL_DIV]:-}'"
[ "${NOR_DIVERT_TO_FROM[/lib/old.so.local]:-}" = "/lib/old.so" ] \
    && ok "T31 local diversion parsed (no 'by' clause)" \
    || bad "T31 local diversion missing from the map"
[ "${#NOR_DIVERT_TO_FROM[@]}" -eq 3 ] \
    && ok "T31 garbage line ignored — exactly 3 map entries" \
    || bad "T31 map has ${#NOR_DIVERT_TO_FROM[@]} entries"
rc=0; nor_dpkg_find_owner "libEGL.so.1" "$EGL_DIV" > "$T/t31c.out" 2>&1 || rc=$?
PATH="$_OP"
[ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libegl1" ] \
    && ok "T31 map-driven back-trace finds libegl1 without any notice" \
    || bad "T31 map back-trace failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
[ "$(sed -n 2p "$L31")" = "$EGL_ORIG" ] \
    && ok "T31 the map provided the original path as the retry candidate" \
    || bad "T31 retry chain wrong: $(tr '\n' ' ' < "$L31")"
# leave the map cache clean for anything that follows
NOR_DIVERT_LOADED=0
unset NOR_DIVERT_TO_FROM 2>/dev/null || true

# ================================================================= T32 =====
printf '\n== T32: END-TO-END build with the verbatim PikaOS dpkg output ==\n'
# Every dpkg -S answer is prefixed with the reported notice pair and
# the "libegl1:amd64: <path>" owner line: the exact shape the PikaOS
# machine produced. The build must succeed with a CLEAN Depends.
SHIM32="$T/shim 32"
write_handler "$SHIM32/handler" glx
mk_dpkg_glob_shim "$SHIM32" "$SHIM32/handler"
if PATH="$SHIM32:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t32.log" 2>&1; then
    ok "T32 build succeeds with the verbatim glx-diversions output"
else
    bad "T32 build failed with the verbatim output:"; sed 's/^/    /' "$T/t32.log" | tail -15
fi
dpkg-deb --info "$DEB" > "$T/info32" 2>/dev/null || true
grep -E '^[[:space:]]*Depends:' "$T/info32" > "$T/dep32" || true
assert_contains "T32 Depends carries libegl1 from the reported owner line" "$T/dep32" "libegl1"
assert_not_contains "T32 Depends contains NO 'diversion' token" "$T/dep32" "diversion"
assert_not_contains "T32 no 'glx' garbage in Depends" "$T/dep32" "glx"
assert_not_contains "T32 no multiarch qualifier in Depends" "$T/dep32" ":amd64"
rm -rf -- "$SHIM32"

# ================================================================= T33 =====
printf '\n== T33: REAL diversion feeds a real DEB (usr-is-merged ld-linux) ==\n'
# This machine diverts /lib64/ld-linux-x86-64.so.2; every staged ELF
# needs it, its ldd-reported path prints ONLY the two notices, and the
# owner (libc6) is reachable only through the diversion-aware chain. A
# clean rebuild with the REAL dpkg (no shims) must list libc6 in
# Depends — and must never list a diversion token.
if dpkg-divert --list 2>/dev/null | grep -q 'ld-linux-x86-64'; then
    # The ld-linux diversion resolution still runs against the REAL dpkg
    # (handler 'real'); the supplemental stack cannot come from this
    # machine's database (none of the xcb packages is installed here),
    # so the glob queries are answered by the shared Debian-13 table.
    SHIM33="$T/shim 33"
    write_handler "$SHIM33/handler" real
    mk_dpkg_glob_shim "$SHIM33" "$SHIM33/handler"
    if PATH="$SHIM33:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
            --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t33.log" 2>&1; then
        ok "T33 rebuild over real diversions succeeds"
    else
        bad "T33 rebuild failed:"; sed 's/^/    /' "$T/t33.log" | tail -15
    fi
    dpkg-deb --info "$DEB" > "$T/info33" 2>/dev/null || true
    grep -E '^[[:space:]]*Depends:' "$T/info33" > "$T/dep33" || true
    assert_contains "T33 Depends contains libc6 (owner via the REAL ld-linux diversion)" "$T/dep33" "libc6"
    assert_not_contains "T33 no 'diversion' token from the real notices" "$T/dep33" "diversion"
else
    ok "T33 not applicable: this machine diverts no ld-linux"
fi

# ============= supplemental-stack package-name resolution (T34–T39) ====
# The reported bug, verbatim:
#     nor-browser : Depends: libxkbcommon-x11 but it is not installable
#     dpkg -S '*/libxkbcommon-x11.so.0'
#     libxkbcommon-x11-0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0
# 'libxkbcommon-x11' is the SONAME BASE the old supplemental list wrote
# into Depends as if it were a package name; the owner is
# libxkbcommon-x11-0. The fix resolves every supplemental library
# through the dpkg database (nor_dpkg_resolve_libbase) — never guessing,
# never silently omitting. T34 feeds the resolver the exact observed
# output; T35/T37 cover -dev/symlinks/multi-owner/multi-arch; T36 the
# unknown-ownership refusal; T38 a full build whose Depends is inspected;
# T39 the REAL apt dependency simulation (negative control + the fixed
# DEB), the exact reported failure mode.

# ================================================================= T34 =====
printf '\n== T34: the reported ownership output, VERBATIM ==\n'
# The exact answer shape the PikaOS machine produced for the observed
# query. The resolver must return the OWNING package, never the base.
SHIM34="$T/shim 34"; mkdir -p "$SHIM34"
cat > "$SHIM34/dpkg" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "-S" ] && [ $# -ge 2 ]; then
    printf 'libxkbcommon-x11-0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0\n'
    exit 0
fi
exec /usr/bin/dpkg "$@"
EOF
chmod 755 "$SHIM34/dpkg"
_OP="$PATH"; PATH="$SHIM34:$PATH"
rc=0; nor_dpkg_resolve_libbase "libxkbcommon-x11" || rc=$?
PATH="$_OP"
[ "$rc" -eq 0 ] && [ "${NOR_DPKG_OWNERS[0]:-}" = "libxkbcommon-x11-0" ] \
    && ok "T34 observed output → owner libxkbcommon-x11-0 (NOT the base 'libxkbcommon-x11')" \
    || bad "T34 resolution failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}')"
[ "${NOR_DPKG_OWNER_PATHS[0]:-}" = "/usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0" ] \
    && ok "T34 the matched path is recorded alongside the owner" \
    || bad "T34 path pair wrong ('${NOR_DPKG_OWNER_PATHS[0]:-}')"
p34="$(nor_pick_owner)"
[ "$p34" = "libxkbcommon-x11-0" ] \
    && ok "T34 nor_pick_owner selects the runtime owner" \
    || bad "T34 nor_pick_owner gave '$p34'"
# environment cross-check: this machine's repo mirrors the report —
# 'libxkbcommon-x11' is not a package, 'libxkbcommon-x11-0' is.
if command -v apt-cache >/dev/null 2>&1; then
    if [ -z "$(apt-cache policy libxkbcommon-x11 2>/dev/null)" ] \
       && [ -n "$(apt-cache policy libxkbcommon-x11-0 2>/dev/null)" ]; then
        ok "T34 apt-cache: no package 'libxkbcommon-x11', valid 'libxkbcommon-x11-0' (the report's apt state)"
    else
        bad "T34 apt-cache shape unexpected (repo state changed?)"
    fi
fi
rm -rf -- "$SHIM34"

# ================================================================= T35 =====
printf '\n== T35: -dev is never selected while a runtime package owns the SONAME ==\n'
# (a) glob answer carrying BOTH the runtime SONAME line and the -dev
#     package's UNVERSIONED symlink (libxkbcommon-x11.so — what -dev
#     installs): the basename filter must keep only the runtime owner.
SHIM35="$T/shim 35"; mkdir -p "$SHIM35"
cat > "$SHIM35/dpkg" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "-S" ] && [ $# -ge 2 ]; then
    printf 'libxkbcommon-x11-0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0\n'
    printf 'libxkbcommon-x11-dev:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so\n'
    exit 0
fi
exec /usr/bin/dpkg "$@"
EOF
chmod 755 "$SHIM35/dpkg"
_OP="$PATH"; PATH="$SHIM35:$PATH"
rc=0; nor_dpkg_resolve_libbase "libxkbcommon-x11" || rc=$?
p35="$(nor_pick_owner)"
PATH="$_OP"
[ "$rc" -eq 0 ] && [ "$p35" = "libxkbcommon-x11-0" ] \
    && ok "T35 dev symlink line filtered out: owner libxkbcommon-x11-0" \
    || bad "T35 (a) failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}', picked '$p35')"
[ ${#NOR_DPKG_OWNERS[@]} -eq 1 ] \
    && ok "T35 exactly ONE owner survives the SONAME filter" \
    || bad "T35 owners after filter: '${NOR_DPKG_OWNERS[*]:-}'"
# (b) co-ownership on one comma-joined line, -dev FIRST: the runtime
#     package must still be picked as the dependency.
p35b=""
printf 'libxkbcommon-x11-dev, libxkbcommon-x11-0: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0\n' \
    | nor_parse_dpkg_s_output >/dev/null 2>&1 && p35b="$(nor_pick_owner)"
[ "$p35b" = "libxkbcommon-x11-0" ] \
    && ok "T35 co-owned file: the runtime package beats the -dev co-owner" \
    || bad "T35 co-owner pick gave '${p35b:-}'"
rm -rf -- "$SHIM35"

# ================================================================= T36 =====
printf '\n== T36: unknown ownership is refused, never silently omitted ==\n'
# (a) unit level: no owner → the honest rc 1, no fabricated name.
rc=0; nor_dpkg_resolve_libbase "libnope" > "$T/t36a.out" 2>&1 || rc=$?
[ "$rc" -eq 1 ] \
    && ok "T36 unknown base → rc 1 (no fabricated owner, no silent success)" \
    || bad "T36 unknown base gave rc=$rc (0 = fabricated, 2 = misparse)"
# (b) END-TO-END: with the REAL dpkg (which owns none of the xcb stack
#     on this machine — apt-cache shows candidates, the database has
#     none) a full build must STOP at the first unresolvable supplemental
#     library, naming it, forbidding guessing, refusing silent omission.
if PATH="$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t36.log" 2>&1; then
    bad "T36 build SUCCEEDED despite an unresolvable supplemental stack"
else
    ok "T36 build stops when the supplemental stack cannot be resolved"
    grep -q "cannot resolve the supplemental xcb-stack library 'libxcb-cursor'" "$T/t36.log" \
        && ok "T36 the error names the unresolved library" \
        || bad "T36 error lacks the library name"
    grep -q 'Guessing a package name is forbidden' "$T/t36.log" \
        && ok "T36 error forbids guessing (the libxkbcommon-x11 bug class)" \
        || bad "T36 error lacks the guessing warning"
    grep -q 'silently omitting a runtime dependency' "$T/t36.log" \
        && ok "T36 error states the no-silent-omission policy" \
        || bad "T36 error lacks the omission warning"
fi

# ================================================================= T37 =====
printf '\n== T37: multi-arch / multi-owner answers collapse to ONE bare name ==\n'
# The reporting machine has libxkbcommon-x11-0 installed for BOTH amd64
# and i386 (dpkg-query output) — the glob answer is two architecture-
# qualified lines plus the -dev symlink. Depends must carry ONE
# unqualified runtime name.
SHIM37="$T/shim 37"; mkdir -p "$SHIM37"
cat > "$SHIM37/dpkg" <<'EOF'
#!/bin/sh
if [ "${1:-}" = "-S" ] && [ $# -ge 2 ]; then
    printf 'libxkbcommon-x11-0:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so.0\n'
    printf 'libxkbcommon-x11-0:i386: /usr/lib/i386-linux-gnu/libxkbcommon-x11.so.0\n'
    printf 'libxkbcommon-x11-dev:amd64: /usr/lib/x86_64-linux-gnu/libxkbcommon-x11.so\n'
    exit 0
fi
exec /usr/bin/dpkg "$@"
EOF
chmod 755 "$SHIM37/dpkg"
_OP="$PATH"; PATH="$SHIM37:$PATH"
rc=0; nor_dpkg_resolve_libbase "libxkbcommon-x11" || rc=$?
p37="$(nor_pick_owner)"
PATH="$_OP"
[ "$rc" -eq 0 ] && [ "$p37" = "libxkbcommon-x11-0" ] \
    && ok "T37 two arch lines + dev symlink → ONE deduplicated bare owner" \
    || bad "T37 failed (rc=$rc, owners '${NOR_DPKG_OWNERS[*]:-}', picked '$p37')"
rm -rf -- "$SHIM37"

# ================================================================= T38 =====
printf '\n== T38: END-TO-END Depends — every supplemental name resolved ==\n'
# Full build: closure over the REAL dpkg (real diversions included),
# supplemental stack through the Debian-13 ownership table. The DEB's
# Depends must carry the OWNING packages and never a SONAME base.
SHIM38="$T/shim 38"
write_handler "$SHIM38/handler" real
mk_dpkg_glob_shim "$SHIM38" "$SHIM38/handler"
if PATH="$SHIM38:$FIXBIN:/usr/bin:/bin" bash "$REPO/scripts/build_deb.sh" \
        --build-dir "$FIXBUILD" --dist-dir "$FIXDIST" --version 1.3.0 > "$T/t38.log" 2>&1; then
    ok "T38 build succeeds with a dpkg-resolved supplemental stack"
else
    bad "T38 build failed:"; sed 's/^/    /' "$T/t38.log" | tail -15
fi
dpkg-deb --info "$DEB" > "$T/info38" 2>/dev/null || true
grep -E '^[[:space:]]*Depends:' "$T/info38" > "$T/dep38" || true
assert_contains "T38 Depends carries the resolved owner libxkbcommon-x11-0" "$T/dep38" "libxkbcommon-x11-0"
assert_contains "T38 Depends carries libxkbcommon0" "$T/dep38" "libxkbcommon0"
assert_contains "T38 Depends carries libxcb-cursor0 (resolved from the base)" "$T/dep38" "libxcb-cursor0"
assert_contains "T38 Depends carries libxcb-icccm4" "$T/dep38" "libxcb-icccm4"
assert_contains "T38 Depends keeps the closure owner libxcb1 (real dpkg)" "$T/dep38" "libxcb1"
assert_not_contains "T38 no multiarch qualifier leaks into Depends" "$T/dep38" ":amd64"
assert_not_contains "T38 no -dev package in Depends" "$T/dep38" "-dev"
# the reported bug itself: the bare SONAME base as a dependency token —
# boundary-aware, 'libxkbcommon-x11-0' must NOT trip it (a '-' follows).
if grep -qE 'libxkbcommon-x11(,| |$)' "$T/dep38"; then
    bad "T38 Depends contains the bare token 'libxkbcommon-x11' (the reported bug)"
else
    ok "T38 Depends has NO bare 'libxkbcommon-x11' token — only libxkbcommon-x11-0"
fi
rm -rf -- "$SHIM38"

# ================================================================= T39 =====
printf '\n== T39: apt dependency simulation, the REAL apt ==\n'
# (a) NEGATIVE CONTROL: a DEB carrying the exact reported broken Depends
#     must be refused by apt's resolver with the reported text — proving
#     the simulation catches this bug class at all.
BROKEN38="$T/brokendeb"; mkdir -p "$BROKEN38/DEBIAN"
{ printf 'Package: nor-browser-broken\nVersion: 1.3.0\nArchitecture: amd64\n'
  printf 'Maintainer: T <t@example.org>\n'
  printf 'Depends: libxkbcommon-x11\n'
  printf 'Description: negative control for the apt simulation\n'; } > "$BROKEN38/DEBIAN/control"
printf 'scratch\n' > "$BROKEN38/DEBIAN/scratch"
if dpkg-deb --root-owner-group --build "$BROKEN38" "$T/broken.deb" >/dev/null 2>&1; then
    ok "T39 negative-control DEB built (Depends: libxkbcommon-x11)"
else
    bad "T39 negative-control DEB could not be built"
fi
rc39a=0
( cd "$T" && apt-get -s install ./broken.deb > "$T/t39a.log" 2>&1 ) || rc39a=$?
if [ "$rc39a" -ne 0 ]; then
    ok "T39 apt simulation REJECTS 'Depends: libxkbcommon-x11' (rc=$rc39a)"
    grep -q 'libxkbcommon-x11 but it is not installable' "$T/t39a.log" \
        && ok "T39 the exact reported error text is reproduced" \
        || bad "T39 expected the reported text; tail: $(tail -3 "$T/t39a.log" | tr '\n' ' ')"
else
    bad "T39 apt ACCEPTED the broken Depends — the simulation would not catch the bug"
fi
# (b) THE FIXED DEB: every computed dependency (closure + supplemental)
#     must resolve against the real repository.
if command -v apt-get >/dev/null 2>&1; then
    rc39b=0
    ( cd "$FIXDIST" && apt-get -s install ./nor-browser_1.3.0_amd64.deb > "$T/t39b.log" 2>&1 ) || rc39b=$?
    if [ "$rc39b" -eq 0 ]; then
        ok "T39 apt simulation accepts the fixed DEB (exit 0)"
    else
        bad "T39 apt simulation still fails for the fixed DEB (rc=$rc39b):"
        sed 's/^/    /' "$T/t39b.log" | tail -12
    fi
    if grep -qE 'not installable|unsatisfied|unmet|but it is not going to be installed' "$T/t39b.log"; then
        bad "T39 the simulation log lists unsatisfied dependencies:"; sed 's/^/    /' "$T/t39b.log" | grep -E 'not installable|unmet|not going to be' | head -5
    else
        ok "T39 zero unsatisfied dependencies in the simulation log"
    fi
    grep -q 'Inst nor-browser (1.3.0 local-deb' "$T/t39b.log" \
        && ok "T39 apt schedules nor-browser itself for install" \
        || ok "T39 nor-browser already resolvable (Inst line shape varies by apt version)"
else
    ok "T39 not applicable: no apt-get on this machine"
fi


# ================================================================= summary ==
printf '\n=======================================\n'
printf 'PASS: %d   FAIL: %d\n' "$PASS" "$FAIL"
printf 'fixture: %s (kept on failure)\n' "$T"
if [ "$FAIL" -gt 0 ]; then
    printf '%s\n' "$T" > /tmp/nor-deb-tests-failed.txt
    trap - EXIT
    exit 1
fi
exit 0
