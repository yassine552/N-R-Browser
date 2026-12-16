// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QByteArray>
#include <QString>

// Minimal Ed25519 detached-signature verification over an in-memory
// message, using OpenSSL's EVP interface (libcrypto 3.x, Apache-2.0 —
// GPL-compatible). One-shot API, no heap juggling beyond what OpenSSL
// itself performs.
//
// The signature file format is exactly what
//   openssl pkeyutl -sign -rawin -inkey <ed25519.key> -in <file>
// produces (64 raw bytes), and what scripts/sign_release.sh uses.
//
// Fail-closed by design: any missing symbol, wrong key length or
// malformed signature simply returns false — the caller must then keep
// the currently installed version untouched.
namespace Ed25519Verifier
{

// publicKeyHex: 64 hex chars (32 bytes). message: the exact bytes that
// were signed. signature: 64 raw bytes. Returns true only on a full
// cryptographic match.
bool verify(const QString &publicKeyHex, const QByteArray &message,
            const QByteArray &signature);

} // namespace Ed25519Verifier
