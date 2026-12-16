// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

// Release-signing public key (Ed25519).
//
// Every official NØR Browser release carries a SHA256SUMS manifest plus
// SHA256SUMS.sig, an Ed25519 signature made by the MAINTAINER's private
// key. That private key is deliberately NEVER stored in this repository,
// in GitHub (including Actions secrets) or in any build environment:
// the maintainer signs releases locally (scripts/sign_release.sh).
//
// Only this PUBLIC key is compiled into the browser; the updater refuses
// to install anything not signed by its matching private half.
//
// Key rotation: run scripts/generate_signing_key.sh, keep the private
// half offline, and replace the constant below with the printed hex.

namespace ReleaseSigningKey
{
// 32 raw bytes as 64 lowercase hex characters.
inline constexpr char kEd25519PublicKeyHex[] =
    "76d493afb0404da3c0b692378ba33f52270d815b2230fc88156ec00db4f67141";
}
