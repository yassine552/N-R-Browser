#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# scripts/generate_signing_key.sh — create (or rotate) the Ed25519 release
# signing key and embed the public half into the source tree.
#
# SECURITY CONTRACT (INSTALLER_UPDATE_REPORT.md §3):
#   * The PRIVATE key must never be committed to this repository, GitHub
#     (including Actions secrets) or any build machine. Keep it on a
#     private, encrypted medium (password manager / encrypted USB).
#   * Only the PUBLIC half is compiled into the browser
#     (src/updater/ReleaseSigningKey.h) so the updater can verify
#     SHA256SUMS signatures made by the private half.
#   * Rotating the key means every browser build AFTER the rotation only
#     accepts releases signed with the new key; releases signed with the
#     old key keep working for older browser builds.
#
# Usage:
#   scripts/generate_signing_key.sh <output-dir>
#     <output-dir>  where key.pem + key.pub.pem are stored (NOT the repo!)
set -eu

OUT_DIR="${1:-}"
if [ -z "$OUT_DIR" ] || [ -d "$OUT_DIR/.git" ]; then
    echo "Usage: $0 <output-dir-outside-the-repository>" >&2
    echo "Refusing to write a private key into a repository." >&2
    exit 1
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
KEY_HEADER="$SCRIPT_DIR/../src/updater/ReleaseSigningKey.h"

mkdir -p "$OUT_DIR"
KEY="$OUT_DIR/release-signing-private-key.pem"
PUB="$OUT_DIR/release-signing-public-key.pem"

if [ -e "$KEY" ]; then
    echo "Refusing to overwrite existing private key: $KEY" >&2
    echo "Move it away first if you really want a rotation." >&2
    exit 1
fi

openssl genpkey -algorithm ed25519 -out "$KEY"
openssl pkey -in "$KEY" -pubout -out "$PUB"
openssl pkey -in "$KEY" -pubout -outform DER -out "$OUT_DIR/pub.der"
PUB_HEX="$(python3 - "$OUT_DIR/pub.der" <<'PY'
import sys
der = open(sys.argv[1], 'rb').read()
assert len(der) == 44, "unexpected DER size"
print(der[12:].hex())
PY
)"
rm "$OUT_DIR/pub.der"

python3 - "$KEY_HEADER" "$PUB_HEX" <<'PY'
import re
import sys
header, pub_hex = sys.argv[1], sys.argv[2]
text = open(header).read()
new, count = re.subn(
    r'(kEd25519PublicKeyHex\[\] =\s*\n?\s*")[0-9a-fA-F]+(")',
    lambda m: m.group(1) + pub_hex + m.group(2),
    text)
assert count == 1, "public key constant not found exactly once"
open(header, "w").write(new)
print(f"updated {header}")
PY

chmod 600 "$KEY"
echo
echo "Private key:  $KEY   (KEEP OFFLINE — never commit, never upload)"
echo "Public key:   $PUB"
echo "Public hex:   $PUB_HEX"
echo "Source patched: src/updater/ReleaseSigningKey.h"
