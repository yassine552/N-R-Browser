#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/sign_release.sh — maintainer-side release signing.
#
# The CI pipeline (workflows) can only build assets and publish the
# SHA256SUMS manifest — it can NEVER sign, because the private key does
# not exist inside GitHub (including Actions secrets). This script runs
# on the maintainer's machine:
#
#   1. CI created a draft GitHub release with the assets +
#      SHA256SUMS (see .github/workflows/ci.yml).
#   2. The maintainer downloads SHA256SUMS from the draft release
#      (or regenerates it locally from the downloaded assets with
#      sha256sum — byte-identical, same two-space format).
#   3. This script produces SHA256SUMS.sig next to SHA256SUMS.
#   4. The maintainer uploads SHA256SUMS.sig to the draft release and
#      publishes it. Until that is done, every NØR Browser updater in
#      existence will refuse to install the release (fail closed).
#
# SIGNATURE CONTRACT — what src/updater/Ed25519Verifier.cpp and
# UpdaterService::runVerification() actually enforce:
#   * Algorithm : Ed25519 (RFC 8032, no prehash, no separate digest —
#                 the whole SHA256SUMS file is signed in one shot).
#   * Message   : the exact bytes of the SHA256SUMS file.
#   * Signature : exactly 64 raw bytes, detached (SHA256SUMS.sig).
#   * Key       : the 32-byte public key compiled into the browser
#                 (kEd25519PublicKeyHex in src/updater/ReleaseSigningKey.h);
#                 the updater verifies against THAT key and nothing else.
#
# SECURITY — verification against the key the UPDATER trusts:
#   This script verifies SHA256SUMS.sig against the public key that is
#   compiled into the updater, resolved from the same constant the
#   updater compiles in (src/updater/ReleaseSigningKey.h) and/or an
#   explicitly supplied trusted-public-key file that must match that
#   constant exactly. The public key used for verification is NEVER
#   derived from the signing private key: a key derived from the
#   private half only proves "the signature matches the key that made
#   it" — which any wrong or attacker-supplied private key also
#   satisfies — and proves nothing about whether shipped browsers will
#   accept the release. The private key's public half is used only for
#   a fail-early consistency comparison against the trusted key.
#
#   The private key itself is never printed, copied or otherwise
#   exposed; it must live outside the repository with 0600-ish
#   permissions, and both properties are enforced below.
#
# Usage:
#   scripts/sign_release.sh <private-key.pem> <SHA256SUMS-file> \
#                           [trusted-public-key.pem]
#
#   trusted-public-key.pem (optional, PEM, public Ed25519 half only):
#   an explicit trusted key. When given it MUST equal the key compiled
#   into the updater, otherwise the script aborts. When omitted, the
#   trusted key is extracted from src/updater/ReleaseSigningKey.h.
#
# Exit status: 0  = signature produced AND verified against the
#                   compiled-in public key;
#              2  = usage error;
#              1  = anything else (a failed verification also deletes
#                   the .sig it produced — nothing unusable is left
#                   on disk that could be uploaded by accident).

set -euo pipefail

usage() {
    echo "usage: scripts/sign_release.sh <private-key.pem> <SHA256SUMS-file> [trusted-public-key.pem]" >&2
    exit 2
}

[ "$#" -ge 2 ] && [ "$#" -le 3 ] || usage

KEY="$1"
SUMS="$2"
TRUSTED_PUBKEY_FILE="${3:-}"

die() { echo "sign_release.sh: FATAL: $*" >&2; exit 1; }

[ -f "$KEY" ]  || die "private key not found: $KEY"
[ -f "$SUMS" ] || die "SHA256SUMS file not found: $SUMS"
[ -s "$SUMS" ] || die "SHA256SUMS is empty — refusing to sign an empty manifest"
if [ -n "$TRUSTED_PUBKEY_FILE" ] && [ ! -f "$TRUSTED_PUBKEY_FILE" ]; then
    die "trusted public key file not found: $TRUSTED_PUBKEY_FILE"
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
KEY_HEADER="$REPO_ROOT/src/updater/ReleaseSigningKey.h"

# ------------------------------------------------- private-key hygiene ----
# (a) the private key must live OUTSIDE the repository (so it can never
#     be committed by accident), and (b) it must not be readable by
#     group/others. Python is used because realpath/stat semantics
#     differ between GNU and BSD userlands.
python3 - "$KEY" "$REPO_ROOT" <<'PY' || die "private key hygiene check failed"
import os, stat, sys
key, repo = (os.path.realpath(p) for p in sys.argv[1:3])
if key == repo or key.startswith(repo + os.sep):
    sys.exit("the private key lives INSIDE the repository (%s); keep it on an "
             "offline medium outside the checkout" % key)
mode = os.stat(key).st_mode
if mode & (stat.S_IRGRP | stat.S_IROTH):
    sys.exit("the private key is group- or world-readable (mode %s); run: "
             "chmod 600 %s" % (oct(mode & 0o777), key))
PY

# ------------------------------------- the manifest must be a real manifest --
# The updater requires an entry "<64 lowercase hex>  <asset name>" for
# the exact platform asset; a manifest without a single well-formed line
# can never pass UpdaterService::runVerification() step 2, so refuse it
# before signing (sha256sum(1) writes lowercase hex + two spaces).
grep -qE '^[0-9a-f]{64}  ' "$SUMS" \
    || die "SHA256SUMS contains no '<64 lowercase hex>  <name>' line — \
the updater would reject this manifest"

# ------------------- resolve the TRUSTED public key (never from the key) --
# Source of truth: the same constant the updater compiles in.
TRUSTED_HEX=""
TRUSTED_SOURCE=""
if [ -f "$KEY_HEADER" ]; then
    TRUSTED_HEX="$(python3 - "$KEY_HEADER" <<'PY'
import re, sys
text = open(sys.argv[1]).read()
found = re.findall(r'kEd25519PublicKeyHex\[\]\s*=\s*"([0-9a-fA-F]{64})"', text)
if len(found) != 1:
    sys.exit("expected exactly one kEd25519PublicKeyHex constant in %s"
             % sys.argv[1])
print(found[0].lower())
PY
)" || die "cannot read the compiled-in public key from $KEY_HEADER"
    TRUSTED_SOURCE="$KEY_HEADER"
fi

if [ -n "$TRUSTED_PUBKEY_FILE" ]; then
    # An explicitly supplied trusted key is a cross-check: it must match
    # the constant the updater compiles in, or something is very wrong.
    TMP="$(mktemp -d)"
    trap 'rm -rf "$TMP"' EXIT
    FILE_DER="$TMP/explicit-pubkey.der"
    openssl pkey -pubin -in "$TRUSTED_PUBKEY_FILE" -pubout -outform DER \
        -out "$FILE_DER" 2>/dev/null \
        || die "not a valid PEM public key file: $TRUSTED_PUBKEY_FILE"
    FILE_HEX="$(python3 - "$FILE_DER" <<'PY'
import sys
d = open(sys.argv[1], "rb").read()
prefix = bytes.fromhex("302a300506032b6570032100")  # Ed25519 SubjectPublicKeyInfo
if len(d) != 44 or not d.startswith(prefix):
    sys.exit("not an Ed25519 public key")
print(d[12:].hex())
PY
)" || die "the trusted public key file is not an Ed25519 key: $TRUSTED_PUBKEY_FILE"
    if [ -n "$TRUSTED_HEX" ]; then
        [ "$FILE_HEX" = "$TRUSTED_HEX" ] \
            || die "the supplied trusted public key does NOT match the key compiled into the updater (src/updater/ReleaseSigningKey.h) — refusing to sign"
        # Cross-check passed; the compiled-in constant stays the source
        # of truth for verification below.
    else
        TRUSTED_HEX="$FILE_HEX"
        TRUSTED_SOURCE="$TRUSTED_PUBKEY_FILE (no ReleaseSigningKey.h found next to the script — cross-check unavailable)"
    fi
fi

[ -n "$TRUSTED_HEX" ] \
    || die "no trusted public key available: pass [trusted-public-key.pem] or run from a checkout containing src/updater/ReleaseSigningKey.h"

if [ -z "${TMP:-}" ]; then
    TMP="$(mktemp -d)"
    trap 'rm -rf "$TMP"' EXIT
fi

# Build the trusted key as DER (Ed25519 SubjectPublicKeyInfo) so openssl
# can use it, and prove openssl actually parses it as a public key.
TRUSTED_DER="$TMP/trusted-pubkey.der"
python3 - "$TRUSTED_HEX" "$TRUSTED_DER" <<'PY' || die "the trusted public key hex is malformed"
import sys
h = sys.argv[1]
if len(h) != 64 or any(c not in "0123456789abcdef" for c in h):
    sys.exit("expected 64 lowercase hex characters")
spki = bytes.fromhex("302a300506032b6570032100" + h)
assert len(spki) == 44
open(sys.argv[2], "wb").write(spki)
PY
openssl pkey -pubin -inform DER -in "$TRUSTED_DER" -noout 2>/dev/null \
    || die "openssl cannot parse the trusted public key — wrong key material in $TRUSTED_SOURCE"

# ---------------- fail-early: does the private key even match? -------------
# NOT the verification — a guard so the maintainer cannot even PRODUCE
# a signature the updater would reject. Only the PUBLIC half of the
# private key is derived here (public data); it is compared against the
# trusted key and never used as the verification key.
PRIV_PUB_DER="$TMP/signing-pubkey.der"
openssl pkey -in "$KEY" -pubout -outform DER -out "$PRIV_PUB_DER" 2>/dev/null \
    || die "cannot read a private key from: $KEY (if it is passphrase-protected, answer openssl's prompt)"
SIGNER_HEX="$(python3 - "$PRIV_PUB_DER" <<'PY'
import sys
d = open(sys.argv[1], "rb").read()
prefix = bytes.fromhex("302a300506032b6570032100")  # Ed25519 SubjectPublicKeyInfo
if len(d) != 44 or not d.startswith(prefix):
    sys.exit("not an Ed25519 key")
print(d[12:].hex())
PY
)" || die "the private key is not an Ed25519 key: $KEY"

if [ "$SIGNER_HEX" != "$TRUSTED_HEX" ]; then
    {
        echo "sign_release.sh: FATAL: the private key does NOT match the public key compiled into the updater."
        echo "  trusted (compiled into the browser): $TRUSTED_HEX"
        echo "  public half of the supplied key   : $SIGNER_HEX"
        echo "A SHA256SUMS.sig made with this key would be rejected by every"
        echo "NØR Browser updater (fail-closed). Rotating keys? Run"
        echo "scripts/generate_signing_key.sh, commit the new"
        echo "ReleaseSigningKey.h, and sign with the new private half."
    } >&2
    exit 1
fi

# ------------------------------------------------------------------- sign --
OUT="${SUMS}.sig"
rm -f "$OUT"   # never let a stale signature ride along with this release
openssl pkeyutl -sign -inkey "$KEY" -rawin -in "$SUMS" -out "$OUT" \
    || die "openssl failed to sign $SUMS"

# The updater reads at most 64+1 bytes and requires exactly 64:
SIG_BYTES="$(wc -c < "$OUT")"
if [ "$SIG_BYTES" -ne 64 ]; then
    rm -f "$OUT"
    die "signature is $SIG_BYTES bytes, expected exactly 64 — the updater refuses any other size; signature deleted"
fi

# --------------------------------------------------- verify, fail closed --
# THE check: SHA256SUMS.sig must verify against the public key compiled
# into the updater — not against anything derived from the private key.
# Any failure deletes the freshly produced .sig (nothing unusable is
# left on disk) and exits nonzero.
if ! openssl pkeyutl -verify -rawin -in "$SUMS" -sigfile "$OUT" \
        -pubin -keyform DER -inkey "$TRUSTED_DER" 2>/dev/null; then
    rm -f "$OUT"
    die "SHA256SUMS.sig FAILED verification against the public key compiled into the updater ($TRUSTED_HEX) — signature deleted, do NOT upload anything"
fi

echo "wrote $OUT ($(wc -c < "$OUT") bytes, raw detached Ed25519 signature)"
echo "verified: $OUT verifies the exact bytes of $SUMS against the public key"
echo "compiled into the updater:"
echo "  key   : $TRUSTED_HEX"
echo "  source: $TRUSTED_SOURCE"
echo
echo "Next steps:"
echo "  1. Upload $OUT to the draft GitHub release as asset 'SHA256SUMS.sig'."
echo "  2. Upload the SAME SHA256SUMS bytes you signed (byte-identical file)."
echo "  3. Publish the release; the fail-closed updater will now accept it."
echo "  4. Keep the private key offline — never in the repo, GitHub or Actions."
