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
#      SHA256SUMS (see .github/workflows/release.yml).
#   2. The maintainer downloads SHA256SUMS from the draft release
#      (or regenerates it locally from the downloaded assets).
#   3. This script produces SHA256SUMS.sig next to SHA256SUMS.
#   4. The maintainer uploads SHA256SUMS.sig to the draft release and
#      publishes it. Until that is done, every NØR Browser updater in
#      existence will refuse to install the release (fail closed).
#
# Usage:
#   scripts/sign_release.sh <private-key.pem> <SHA256SUMS-file>
set -eu

KEY="${1:?usage: sign_release.sh <private-key.pem> <SHA256SUMS>}"
SUMS="${2:?usage: sign_release.sh <private-key.pem> <SHA256SUMS>}"

[ -f "$KEY" ] || { echo "private key not found: $KEY" >&2; exit 1; }
[ -f "$SUMS" ] || { echo "SHA256SUMS file not found: $SUMS" >&2; exit 1; }

OUT="${SUMS}.sig"
openssl pkeyutl -sign -inkey "$KEY" -rawin -in "$SUMS" -out "$OUT"
echo "wrote $OUT"
echo
echo "Verify against the compiled-in public key:"
openssl pkeyutl -verify -rawin -in "$SUMS" -sigfile "$OUT" \
    -pubin -inkey <(openssl pkey -in "$KEY" -pubout)
