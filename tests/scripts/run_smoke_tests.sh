#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# NØR Browser — end-to-end smoke test runner.
#
# Starts the local test server and a virtual X display, then runs every
# browser smoke mode against them. Exits non-zero if any mode fails.
#
# Usage: tests/scripts/run_smoke_tests.sh [build-dir]
set -u

BUILD_DIR="${1:-$(dirname "$0")/../../build}"
# XDG spec requires absolute paths; relative values are ignored.
BUILD_DIR="$(cd "$BUILD_DIR" && pwd)"
PROJECT="$(cd "$(dirname "$0")/../.." && pwd)"
# Optional locally-bundled Qt toolchain (container builds). Set
# NOR_TOOLCHAIN to the toolchain root (containing syslibs/) when Qt's
# runtime libraries are not installed system-wide; otherwise leave it
# unset for a normal system Qt.
TOOLCHAIN="${NOR_TOOLCHAIN:-}"
PORT=8377
DISPLAY_NUM=:99

if [ ! -x "$BUILD_DIR/nor-browser" ]; then
    echo "nor-browser executable not found in $BUILD_DIR" >&2
    echo "Build it first (see README.md)." >&2
    exit 2
fi

# Clean environment from previous runs.
pkill -f "testserver.py" 2>/dev/null || true
pkill -f "Xvfb $DISPLAY_NUM" 2>/dev/null || true
sleep 1

python3 "$PROJECT/tests/scripts/testserver.py" $PORT > "$BUILD_DIR/testserver.log" 2>&1 &
SERVER_PID=$!
Xvfb $DISPLAY_NUM -screen 0 1366x768x24 -nolisten tcp > "$BUILD_DIR/xvfb.log" 2>&1 &
XVFB_PID=$!
trap 'kill $SERVER_PID $XVFB_PID 2>/dev/null; true' EXIT
sleep 2

if ! curl -s -o /dev/null "http://127.0.0.1:$PORT/hello"; then
    echo "test server failed to start" >&2
    exit 2
fi

export DISPLAY=$DISPLAY_NUM
# Only inject the bundled-toolchain library path when NOR_TOOLCHAIN is set.
if [ -n "$TOOLCHAIN" ] && [ -d "$TOOLCHAIN/syslibs" ]; then
    export LD_LIBRARY_PATH="$TOOLCHAIN/syslibs/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
# The Chromium sandbox cannot start inside this container (no user
# namespaces); this affects only the TEST environment, never the shipped
# browser configuration.
export QTWEBENGINE_DISABLE_SANDBOX=1
# TEST-ENVIRONMENT-ONLY flags: Chromium (122) permanently rejects
# "SameSite=None" cookies without Secure, which would ALSO block the
# cross-site test cookie and hide whether NØR's own cookie filter works.
# Treating the loopback test origin as a secure context lets the cookie
# through Chromium, so only the browser's filter decides its fate.
# The shipped browser never sets these flags.
#
# NOTE on --disable-gpu: it is NOT in the global set. Qt 6.8.2 WebEngine
# ships no SwiftShader, so with --disable-gpu there is no GL
# implementation left at all and WebGL contexts can never be created —
# the fingerprint-shield mode must therefore run WITH the GPU process
# (ANGLE/EGL -> Mesa llvmpipe on Xvfb, plus --ignore-gpu-blocklist
# because llvmpipe is otherwise blocklisted). Every other mode appends
# --disable-gpu per-mode to keep its historical environment.
export QTWEBENGINE_CHROMIUM_FLAGS="--disable-dev-shm-usage --unsafely-treat-insecure-origin-as-secure=http://127.0.0.1:$PORT"
export XDG_DATA_HOME="$BUILD_DIR/test-data/data"
export XDG_CACHE_HOME="$BUILD_DIR/test-data/cache"
export XDG_CONFIG_HOME="$BUILD_DIR/test-data/config"

fails=0

run_mode() {
    # run_mode <name> <browser args...>
    # Optional extra Chromium flags for THIS mode only: set NOR_MODE_FLAGS
    # before calling (used by run_mode_extra).
    local name="$1"; shift
    echo "===== $name ====="
    local out
    local saved_flags="${QTWEBENGINE_CHROMIUM_FLAGS:-}"
    if [ -n "${NOR_MODE_FLAGS:-}" ]; then
        export QTWEBENGINE_CHROMIUM_FLAGS="$saved_flags $NOR_MODE_FLAGS"
    fi
    # Capture the browser's raw output AND its true exit code: piping through
    # grep and `|| true` would hide crashes (PIPESTATUS would belong to the
    # `true` command, so a browser that never started counted as "passed").
    out=$(timeout 120 "$BUILD_DIR/nor-browser" "$@" 2>&1)
    local rc=$?
    if [ -n "${NOR_MODE_FLAGS:-}" ]; then
        export QTWEBENGINE_CHROMIUM_FLAGS="$saved_flags"
    fi
    printf '%s\n' "$out" | grep -E "SMOKE|QWARN" || true
    # A mode that produced no SMOKE RESULT line crashed before finishing.
    if [ "$rc" -ne 0 ]; then
        echo ">>> $name FAILED (exit $rc)"
        fails=$((fails + 1))
    elif ! printf '%s\n' "$out" | grep -q "SMOKE RESULT"; then
        echo ">>> $name FAILED (no SMOKE RESULT output; browser crashed?)"
        printf '%s\n' "$out" | tail -5
        fails=$((fails + 1))
    fi
}

run_mode_extra() {
    # run_mode_extra <name> <extra-chromium-flags> <browser args...>
    local name="$1"; local flags="$2"; shift 2
    NOR_MODE_FLAGS="$flags" run_mode "$name" "$@"
}

run_mode_extra "navigation" "--disable-gpu" --smoke "http://127.0.0.1:$PORT" \
    --screenshot "$BUILD_DIR/smoke-navigation.png"
run_mode_extra "private-browsing" "--disable-gpu" --smoke-private "http://127.0.0.1:$PORT"
run_mode_extra "language-switching" "--disable-gpu" --smoke-language "$BUILD_DIR"
run_mode_extra "downloads" "--disable-gpu" --smoke-download "http://127.0.0.1:$PORT"
run_mode_extra "cosmetic-filtering" "--disable-gpu" --smoke-cosmetic "http://127.0.0.1:$PORT"
run_mode_extra "network-blocking" "--disable-gpu" --smoke-blocking "http://127.0.0.1:$PORT" \
    --smoke-easylist "$PROJECT/tests/fixtures/filterlists/easylist.txt" \
    --smoke-easyprivacy "$PROJECT/tests/fixtures/filterlists/easyprivacy.txt"
run_mode_extra "privacy-hardening" "--disable-gpu --ignore-certificate-errors" \
    --smoke-privacy "http://127.0.0.1:$PORT"
# Fingerprint shield: canvas noise/determinism + WebGL masking against
# the live engine. The cross-origin (canvas-tainting) image is served
# from the local self-signed TLS listener, hence the same test-only
# certificate override the privacy mode uses. This mode keeps the GPU
# process enabled (see the NOTE at the top): WebGL must actually work
# here, and llvmpipe needs --ignore-gpu-blocklist (Chromium blocklists
# software rasterizers by default).
run_mode_extra "fingerprint-shield" "--ignore-certificate-errors --ignore-gpu-blocklist" \
    --smoke-fingerprint "http://127.0.0.1:$PORT"
run_mode_extra "tls-reject-self-signed" "--disable-gpu" --smoke-tls-bad "https://127.0.0.1:$((PORT + 1))/hello"
run_mode_extra "https-real-internet" "--disable-gpu" --smoke-https "https://example.com"
# Safe Browsing v1.3: the whole enforcement matrix (blocked.example.org
# is a reserved test host; the smoke run never contacts any real site).
run_mode_extra "safe-browsing" "--disable-gpu" \
    --smoke-safebrowsing "http://127.0.0.1:$PORT" \
    --smoke-safebrowsing "$BUILD_DIR"

# Top Sites need a PRISTINE history for the new-user phase: run against a
# dedicated scratch home (wiped each run) instead of the shared test-data.
TOPSITES_SCRATCH="$BUILD_DIR/test-data-topsites"
rm -rf "$TOPSITES_SCRATCH"
mkdir -p "$TOPSITES_SCRATCH/data" "$TOPSITES_SCRATCH/cache" "$TOPSITES_SCRATCH/config"
SAVED_DATA_HOME="$XDG_DATA_HOME"; SAVED_CACHE_HOME="$XDG_CACHE_HOME"; SAVED_CONFIG_HOME="$XDG_CONFIG_HOME"
export XDG_DATA_HOME="$TOPSITES_SCRATCH/data"
export XDG_CACHE_HOME="$TOPSITES_SCRATCH/cache"
export XDG_CONFIG_HOME="$TOPSITES_SCRATCH/config"
run_mode_extra "top-sites" "--disable-gpu" --smoke-topsites "http://127.0.0.1:$PORT" \
    --screenshot "$BUILD_DIR/topsites-shots"
export XDG_DATA_HOME="$SAVED_DATA_HOME" XDG_CACHE_HOME="$SAVED_CACHE_HOME" XDG_CONFIG_HOME="$SAVED_CONFIG_HOME"

# WebGL 2 reduction (Phase 4): the --disable-webgl2 flag is decided at
# engine start, so the runner seeds the setting into a scratch config and
# launches a dedicated process. WebGL must stay enabled (WebGL 1), WebGL 2
# must be gone. Same GPU-process environment as the fingerprint mode.
WEBGL2_SCRATCH="$BUILD_DIR/test-data-webgl2"
rm -rf "$WEBGL2_SCRATCH"
mkdir -p "$WEBGL2_SCRATCH/data" "$WEBGL2_SCRATCH/cache" "$WEBGL2_SCRATCH/config/NOR"
printf '[privacy]\ndisableWebgl2=true\n' > "$WEBGL2_SCRATCH/config/NOR/nor-browser.conf"
export XDG_DATA_HOME="$WEBGL2_SCRATCH/data"
export XDG_CACHE_HOME="$WEBGL2_SCRATCH/cache"
export XDG_CONFIG_HOME="$WEBGL2_SCRATCH/config"
run_mode_extra "webgl2-reduction" "--ignore-certificate-errors --ignore-gpu-blocklist" \
    --smoke-webgl2 "http://127.0.0.1:$PORT"
export XDG_DATA_HOME="$SAVED_DATA_HOME" XDG_CACHE_HOME="$SAVED_CACHE_HOME" XDG_CONFIG_HOME="$SAVED_CONFIG_HOME"

# Translation end-to-end (LibreTranslate mock on the local test server):
# refuses without a configured service, translates the full page (text
# nodes only), respects translate="no", restores the original, applies
# dir="auto" for RTL targets and records metadata-only history.
TRANSLATION_SCRATCH="$BUILD_DIR/test-data-translation"
rm -rf "$TRANSLATION_SCRATCH"
mkdir -p "$TRANSLATION_SCRATCH/data" "$TRANSLATION_SCRATCH/cache" "$TRANSLATION_SCRATCH/config"
export XDG_DATA_HOME="$TRANSLATION_SCRATCH/data"
export XDG_CACHE_HOME="$TRANSLATION_SCRATCH/cache"
export XDG_CONFIG_HOME="$TRANSLATION_SCRATCH/config"
run_mode_extra "translation" "--disable-gpu" \
    --smoke-translation "http://127.0.0.1:$PORT"
export XDG_DATA_HOME="$SAVED_DATA_HOME" XDG_CACHE_HOME="$SAVED_CACHE_HOME" XDG_CONFIG_HOME="$SAVED_CONFIG_HOME"

# Tab management (v1.2): X buttons, middle-click close, Ctrl+T/Ctrl+W/
# Ctrl+Shift+T, neighbor selection, last-tab window handling, close-button
# lifetime, clean JS console. Uses the GPU-less environment like the other
# widget-chrome modes.
run_mode_extra "tab-management" "--disable-gpu" \
    --smoke-tabs "http://127.0.0.1:$PORT"
run_mode_extra "console-legacy-js" "--disable-gpu" \
    --smoke-console "http://127.0.0.1:$PORT"

# Restart persistence (v1.2 QA): seed a pinned shortcut + background on a
# dedicated scratch home, then VERIFY both in a second, fresh process.
PERSIST_SCRATCH="$BUILD_DIR/test-data-persist"
rm -rf "$PERSIST_SCRATCH"
mkdir -p "$PERSIST_SCRATCH/data" "$PERSIST_SCRATCH/cache" "$PERSIST_SCRATCH/config"
export XDG_DATA_HOME="$PERSIST_SCRATCH/data"
export XDG_CACHE_HOME="$PERSIST_SCRATCH/cache"
export XDG_CONFIG_HOME="$PERSIST_SCRATCH/config"
run_mode_extra "persist-seed"   "--disable-gpu" --smoke-persist seed
run_mode_extra "persist-verify" "--disable-gpu" --smoke-persist verify
export XDG_DATA_HOME="$SAVED_DATA_HOME" XDG_CACHE_HOME="$SAVED_CACHE_HOME" XDG_CONFIG_HOME="$SAVED_CONFIG_HOME"

echo "===== SMOKE SUITE SUMMARY: $fails failed mode(s) ====="
exit $fails
