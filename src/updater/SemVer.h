// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QString>

// Strict semantic-version parsing for update gating.
//
// The release pipeline tags builds "vX.Y.Z". The updater accepts an
// optional leading "v"/"V", requires exactly three numeric components and
// understands (and deliberately refuses to act on) pre-release suffixes:
// a "stable" check must never offer "-beta"/"-rc" builds.
//
// All parsing is allocation-light and side-effect free so it can be unit
// tested exhaustively (tst_updater).
namespace SemVer
{

// Parses "1.3.0" / "v1.3.0" / "1.3.0-rc1" style strings.
// On success fills major/minor/patch and prerelease (true iff a "-" or
// "+" suffix with a pre-release part is present). Returns false for
// anything else (no silent coercion of "1.3" or "1.3.0.4").
bool parse(const QString &version, int *major, int *minor, int *patch,
           bool *prerelease);

// True when the string carries a pre-release suffix ("1.4.0-rc1").
bool isPrerelease(const QString &version);

// Compares two versions. Returns <0 when a < b, 0 when equal, >0 when a > b.
// Pre-releases compare less than their release counterpart (1.4.0-rc1 <
// 1.4.0). Returns 0 when either input does not parse (callers treat
// unparseable versions as "not newer", never as an update).
int compare(const QString &a, const QString &b);

// Convenience: a is strictly newer than b (both must parse; callers gate
// on isPrerelease(a) first — a pre-release is never "newer" in the
// stable channel).
bool isNewer(const QString &a, const QString &b);

} // namespace SemVer
