#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/build_deb.sh — build the NØR Browser DEB package (v1.3+).
#
# Usage:
#   ./scripts/build_deb.sh                     # version from CMakeLists.txt
#   ./scripts/build_deb.sh --version 1.3.0
#   ./scripts/build_deb.sh --clean
#   ./scripts/build_deb.sh --check [file.deb]  # verify an existing DEB
#   ./scripts/build_deb.sh --help
#
# Pipeline: tool preflight -> Qt layout discovery (qmake -query, works
# for the distro Qt AND aqtinstall) -> CMake/Ninja Release build (skipped
# when the built binary is up to date) -> runtime staging with a full
# SONAME-classified dependency closure -> DEB metadata with Depends
# computed from the staged ELF files -> verification battery -> dist/.
#
# The result is a self-contained package (its own Qt + WebEngine + ICU +
# OpenSSL under /opt/nor-browser) that runs on Debian 12/13, Ubuntu and
# PikaOS regardless of their own Qt versions; GPU/X11/wayland/ALSA
# stacks stay on the target system via Depends.
#
# Never uses sudo; never installs packages; never touches user data.

set -Eeuo pipefail
umask 022

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SRC_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=lib/deb_common.sh
source "$SCRIPT_DIR/lib/deb_common.sh"
# shellcheck source=lib/qt_discovery.sh
source "$SCRIPT_DIR/lib/qt_discovery.sh"
# shellcheck source=lib/stage_runtime.sh
source "$SCRIPT_DIR/lib/stage_runtime.sh"
# shellcheck source=lib/deb_pack.sh
source "$SCRIPT_DIR/lib/deb_pack.sh"
# shellcheck source=lib/deb_verify.sh
source "$SCRIPT_DIR/lib/deb_verify.sh"

trap nor_err_trap ERR
SRC_ROOT_ABS="$(nor_realpath "$SRC_ROOT")"

# ----------------------------------------------------------------- defaults
VERSION=""
BUILD_DIR="$SRC_ROOT/build"
DIST_DIR="$SRC_ROOT/dist"
ARCH="$(nor_arch)"
CHECK_TARGET=""
MODE="build"

# ---------------------------------------------------------------------- CLI
usage() {
    cat <<'EOF'
build_deb.sh — build the NØR Browser DEB package

Usage: scripts/build_deb.sh [OPTIONS]

Options:
  --version <x.y.z>  Package version (default: the CMake project version)
  --qt-prefix <dir>  Explicit Qt prefix (aqtinstall layout or system /usr)
  --qmake <path>     Explicit qmake6 binary to query the Qt layout
  --build-dir <dir>  Build directory   (default: ./build)
  --dist-dir <dir>   Output directory  (default: ./dist)
  --arch <arch>      Package architecture (default: dpkg --print-architecture)
  --rebuild          Force recompilation even if the binary is up to date
  --check [file.deb] Verify an existing DEB (default: dist/nor-browser_<ver>_<arch>.deb)
                      — no build, no Qt discovery, safe to run anywhere
  --clean            Remove build/ dist/ and staging leftovers (nothing else;
                      user data and sources are never touched)
  --help             This help

Result:   dist/nor-browser_<version>_<arch>.deb
Reports:  dist/nor-browser-runtime-report.txt
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --version)    VERSION="${2:?}"; shift 2 ;;
        --qt-prefix)  NOR_PREFIX_HINT="${2:?}"; shift 2 ;;
        --qmake)      NOR_QMAKE_HINT="${2:?}"; shift 2 ;;
        --build-dir)  BUILD_DIR="${2:?}"; NOR_BUILD_EXPLICIT=1; shift 2 ;;
        --dist-dir)   DIST_DIR="${2:?}"; NOR_DIST_EXPLICIT=1; shift 2 ;;
        --arch)       ARCH="${2:?}"; shift 2 ;;
        --rebuild)    NOR_FORCE_REBUILD=1; shift ;;
        --check)
            MODE="check"
            if [ $# -ge 2 ] && [ "${2:0:1}" != "-" ]; then
                CHECK_TARGET="$2"; shift 2
            else
                shift
            fi
            ;;
        --clean)      MODE="clean"; shift ;;
        --help|-h)    usage; exit 0 ;;
        *)            printf 'unknown option: %s\n' "$1" >&2; usage >&2; exit 2 ;;
    esac
done

nor_cmake_version() {
    sed -n 's/^project(nor-browser VERSION \([0-9][0-9.]*\).*/\1/p' \
        "$SRC_ROOT/CMakeLists.txt" | head -1
}

# ------------------------------------------------------------ --clean mode
nor_clean() {
    local targets=("$BUILD_DIR" "$DIST_DIR")
    local explicit=("${NOR_BUILD_EXPLICIT:-0}" "${NOR_DIST_EXPLICIT:-0}")
    local t i=0
    for t in "${targets[@]}"; do
        local is_explicit="${explicit[$i]}"; i=$((i + 1))
        local abs
        abs="$(nor_realpath "$t")"
        if [ ! -e "$t" ] && [ ! -L "$t" ]; then
            nor_note "nothing to clean at '$t'"
            continue
        fi
        # Safety rails: never delete the root, $HOME, the source tree
        # itself, or a path outside the source tree unless it was passed
        # explicitly on the command line by the user.
        case "$abs" in
            /|"$HOME"|"$SRC_ROOT")
                nor_die 1 "refusing to delete '$t' — safety rail." ;;
        esac
        if ! nor_path_under "$SRC_ROOT" "$abs" && [ "$is_explicit" != "1" ]; then
            nor_die 1 "refusing to delete '$t': outside the source tree and not an explicitly passed --build-dir/--dist-dir."
        fi
        rm -rf -- "$t"
        nor_log "cleaned $t"
    done
    # stray staging dirs of this script (staging.XXXXXX)
    local s
    for s in "$SRC_ROOT"/dist/staging.* "$SRC_ROOT"/staging.*; do
        [ -e "$s" ] || continue
        rm -rf -- "$s"
        nor_log "cleaned $s"
    done
    nor_log "clean complete (sources, user data and .git untouched)"
}

# ----------------------------------------------------------- version resolve
if [ "$MODE" != "clean" ] && [ "$MODE" != "check" ]; then
    if [ -z "$VERSION" ]; then
        VERSION="$(nor_cmake_version)"
        [ -n "$VERSION" ] || nor_die 1 "cannot read the project version from CMakeLists.txt (project(nor-browser VERSION ...))."
    else
        local_cmake_ver="$(nor_cmake_version)" || true
        if [ -n "${local_cmake_ver:-}" ] && [ "$local_cmake_ver" != "$VERSION" ]; then
            nor_warn "--version $VERSION differs from the CMake project version $local_cmake_ver — using $VERSION."
        fi
    fi
fi

# ------------------------------------------------------------ --check mode
if [ "$MODE" = "check" ]; then
    nor_require_cmds dpkg dpkg-deb readelf ldd find sed grep du awk
    if [ -z "$CHECK_TARGET" ]; then
        [ -n "$VERSION" ] || VERSION="$(nor_cmake_version)"
        CHECK_TARGET="$DIST_DIR/nor-browser_${VERSION}_${ARCH}.deb"
    fi
    [ -f "$CHECK_TARGET" ] || nor_die 1 "no DEB to check at '$CHECK_TARGET'. Build one first."
    SRC_ROOT_ABS="$SRC_ROOT"
    nor_verify_deb "$CHECK_TARGET" "$VERSION" "$ARCH"
    exit 0
fi

if [ "$MODE" = "clean" ]; then
    nor_clean
    exit 0
fi

# ------------------------------------------------------------------- build
nor_log "NØR Browser DEB build — version $VERSION ($ARCH)"

# 1. Preflight: everything the packaging itself needs (independent of the
#    compiler; cmake/ninja are checked only when a build is actually due).
nor_require_cmds dpkg dpkg-deb readelf ldd find sed grep du awk diff md5sum mktemp

# 2. Qt layout discovery (dies with the probed paths when Qt WebEngine
#    pieces are missing — install qt6-webengine first).
nor_qt_discover

# 3. Application build — reuse an up-to-date binary instead of
#    rebuilding it when neither sources nor CMake settings changed.
APP_BIN="$BUILD_DIR/nor-browser"
need_build=1
if [ -x "$APP_BIN" ] && [ -z "${NOR_FORCE_REBUILD:-}" ]; then
    if find "$SRC_ROOT/src" "$SRC_ROOT/CMakeLists.txt" "$SRC_ROOT/adblock-sys/src" \
           "$SRC_ROOT/translations" -type f -newer "$APP_BIN" -print -quit 2>/dev/null \
           | grep -q .; then
        nor_log "sources/CMake newer than the binary — rebuilding"
    else
        need_build=0
        nor_log "reusing the up-to-date build at '$APP_BIN' (no recompilation)"
    fi
fi
if [ "$need_build" -eq 1 ]; then
    nor_require_cmds cmake
    GEN="Ninja"
    command -v ninja >/dev/null 2>&1 || { GEN="Unix Makefiles"; nor_note "ninja not found — using make (slower)."; }
    nor_log "configuring CMake ($GEN, Release, Qt prefix $NOR_QT_PREFIX)"
    cmake -B "$BUILD_DIR" -G "$GEN" \
          -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_PREFIX_PATH="$NOR_QT_PREFIX"
    nor_log "compiling (pass NOR_ADBLOCK_BACKEND=BuiltIn / NOR_CARGO per docs/BUILD.md if you have no Rust)"
    cmake --build "$BUILD_DIR" -j"$(nproc 2>/dev/null || echo 2)"
fi
[ -x "$APP_BIN" ] || nor_die 1 "build did not produce '$APP_BIN'."

# 4. Stage + pack + verify.
mkdir -p "$DIST_DIR"
REPORT="$DIST_DIR/nor-browser-runtime-report.txt"
: > "$REPORT"
NOR_REPORT="$REPORT"

STAGE="$(mktemp -d "$DIST_DIR/staging.XXXXXX")"
cleanup_stage() { rm -rf -- "$STAGE"; }
trap 'cleanup_stage' EXIT

nor_stage_runtime "$BUILD_DIR" "$STAGE" "opt/nor-browser" "$VERSION"
nor_pack_deb "$STAGE" "$SRC_ROOT" "$VERSION" "$ARCH" \
            "$DIST_DIR/nor-browser_${VERSION}_${ARCH}.deb"

OUT_DEB="$DIST_DIR/nor-browser_${VERSION}_${ARCH}.deb"
nor_verify_deb "$OUT_DEB" "$VERSION" "$ARCH"

# 5. Done.
cat <<EOF

[nor] ------------------------------------------------------------------
[nor]  DEB:     $OUT_DEB
[nor]           $(du -h -- "$OUT_DEB" | awk '{ print $1 }')
[nor]  report:  $REPORT
[nor]  install: sudo apt install ./$DIST_DIR/nor-browser_${VERSION}_${ARCH}.deb
[nor]           (or: sudo dpkg -i ...)
[nor]  verify:  ./scripts/build_deb.sh --check "$OUT_DEB"
[nor] ------------------------------------------------------------------
EOF
