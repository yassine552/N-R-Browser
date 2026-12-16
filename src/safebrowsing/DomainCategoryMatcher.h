// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QByteArray>
#include <QSharedPointer>
#include <QString>

#include <safebrowsing/DomainSet.h>

namespace SafeBrowsing {

/*
 * DomainCategoryMatcher: the pure domain side of Safe Browsing —
 * normalization, validation, and host matching. No I/O, no settings,
 * no threads; every function is unit-testable in isolation.
 *
 * All hosts are compared as normalized, lowercase ACE (punycode)
 * byte strings:
 *   - Internationalized domains are converted with QUrl::toAce, so
 *     "münchen.de" (list) matches "MÜNCHEN.DE", "xn--mnchen-3ya.de"
 *     and every case/spelling variant of the same host.
 *   - Trailing dots ("example.com.") are stripped (Chromium accepts
 *     them in URLs and resolves the same host).
 *   - Leading dots used by some plain-domain list formats are stripped.
 *   - Any host that does not survive validation is never matched (and
 *     list entries that do not survive are rejected at load time).
 *
 * Matching (matchHost) walks the host's own labels, most specific
 * first:
 *     images.media.example.com -> media.example.com -> example.com
 * A list entry matches itself and any subdomain — never a superdomain
 * and never an unrelated domain that merely shares a suffix
 * ("notexample.com" cannot match "example.com": the set lookup is
 * exact-match on the full host bytes). The walk is capped
 * (kMaxLabelWalk) so pathological hosts cannot loop long.
 */
class DomainCategoryMatcher
{
public:
    // Maximum label-strip iterations per lookup ("a.b.c.d.e.f.example.com"
    // still covers every realistic list entry; entries deeper than this
    // would be list mistakes anyway).
    static constexpr int kMaxLabelWalk = 8;

    /*
     * Normalizes a host into a comparable form. Returns an empty
     * QByteArray when the host cannot be a DNS name (empty input,
     * bad characters, IDN conversion failure, oversized labels, no
     * dot at all). Callers treat empty as "cannot match".
     *
     * `forListEntry` additionally rejects entries that would block a
     * whole public suffix (e.g. "co.uk", "com.au"): a hostile or
     * erroneous list must not be able to deny-service an entire TLD.
     */
    static QByteArray normalizeHost(const QString &host, bool forListEntry = false);

    // True when a host (or one of its ancestors, walking the labels at
    // most kMaxLabelWalk times) has an entry in `set`. Returns the
    // matched entry's payload in *payload when non-null.
    static bool hostMatches(const QSharedPointer<const DomainSet> &set,
                            const QByteArray &normalizedHost,
                            quint8 *payload = nullptr);

    // Convenience overload used in tests/diagnostics.
    static bool hostMatches(const DomainSet &set, const QByteArray &normalizedHost,
                            quint8 *payload = nullptr);
};

} // namespace SafeBrowsing
