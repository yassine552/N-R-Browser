// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QByteArray>
#include <QHash>
#include <QMetaType>
#include <QSharedPointer>
#include <QString>
#include <QVector>

#include <vector>

namespace SafeBrowsing {

// Category bit flags. The numeric values are stable API (persisted
// statistics and the blocked-page URL carry category keys derived from
// them; see categoryKey()).
enum Category : quint8
{
    NoCategory     = 0,
    AdultContent   = 1u << 0,
    Gambling       = 1u << 1,
    SportsBetting  = 1u << 2,
    CustomBlocked  = 1u << 3
};

// Category bit -> settings/DB key ("adult_content", "gambling",
// "sports_betting", "custom"). Unknown bits map to an empty string.
QString categoryKey(quint8 category);
// Settings/DB key -> category bit; 0 when unknown.
quint8 categoryFromKey(const QString &key);

/*
 * DomainSet: an immutable, compact set of normalized (lowercase ACE)
 * domains, each carrying a small payload (the Category bit mask).
 *
 * Memory is the design driver: NØR targets 8 GB machines and the Safe
 * Browsing budget is <= 20 MB of steady-state RAM for the category
 * database. A QHash<QString, quint8> costs ~100+ MB for large lists
 * (each entry: QString heap block + 32-40 byte hash node + allocator
 * slack). This structure stores, for N entries:
 *
 *   arena     ~ sum(len(domain)+1) bytes          (~24 B/entry typical)
 *   slots     capacity * 4 B   (capacity = next power of two >= 2N)
 *   payloads  capacity * 1 B
 *   lengths   capacity * 2 B   (stored domain length, capped at
 *                              kMaxStoredDomainLength)
 *
 * i.e. roughly 33-38 bytes per domain end-to-end (~127k domains from the
 * default lists ~ 4.5 MB; 1M domains ~ 34 MB).
 *
 * Lookup is an open-addressing FNV-1a hash table over the arena with
 * linear probing (cache friendly; load factor kept <= 50% so there is
 * always an empty slot to terminate the probe). Lookup is exact-match
 * only: "notexample.com" can NEVER match an "example.com" entry — no
 * substring semantics anywhere (subdomain handling lives in
 * DomainCategoryMatcher's label walk, which calls this set with
 * progressively shorter hosts).
 *
 * Immutability makes the structure trivially thread-safe: SafeBrowsing
 * publishes finished sets via refcounted pointers and swaps them, so
 * WebEngine's IO thread (request interception) reads an old snapshot
 * while the GUI thread builds the next one — mirroring the
 * AdBlockClient backend-swap contract.
 */
class DomainSet
{
public:
    struct Entry
    {
        QByteArray domain;   // normalized: lowercase ACE, no trailing dot
        quint8 payload = 0; // Category bit mask
    };

    // Collects entries and deduplicates them. Call build() once at the
    // end; the Builder (and its transient QHash) may then be discarded.
    // Entries with identical domains have their payloads OR-merged
    // (a domain listed in two categories keeps both bits). Domains
    // longer than kMaxStoredDomainLength are silently dropped: their
    // length cannot be represented and they could never equal a
    // normalized request host anyway.
    class Builder
    {
    public:
        void add(QByteArray domain, quint8 payload);

    private:
        friend class DomainSet;
        QHash<QByteArray, quint8> m_entries;
    };

    // Builds an immutable set. Returns an empty (0-entry) set when
    // entries is empty — callers treat "no entries" as "feature has no
    // data", never as "block everything".
    static QSharedPointer<const DomainSet> build(const QVector<Entry> &entries);
    // Builder overload (avoids one intermediate copy when the caller
    // already collected entries in a Builder).
    static QSharedPointer<const DomainSet> build(Builder &builder);

    // Exact-match lookup. Returns false when the domain is absent.
    // Payload (category mask) is stored in *payload when non-null.
    // The stored length is compared BEFORE any arena byte is read, so
    // a needle of any length can never read past an entry
    // (audit finding MEM-02); needles longer than
    // kMaxStoredDomainLength are refused outright.
    bool lookup(const QByteArray &domain, quint8 *payload = nullptr) const;
    // Range overload (CPU-08): identical semantics, but the needle is
    // a [data, data+length) slice of an existing buffer - the label
    // walk (DomainCategoryMatcher::hostMatches) uses it to probe host
    // suffixes without materializing a new QByteArray per step
    // (the old mid(start) walk allocated up to 8 times per request).
    bool lookup(const char *data, qsizetype length, quint8 *payload = nullptr) const;

    // Representation limit for stored domain lengths (quint16 table).
    // Real hostnames never approach it — normalizeHost() caps at 253
    // and DNS caps hostnames at 253 — so anything longer can never
    // match a request and is dropped instead of stored.
    static constexpr qsizetype kMaxStoredDomainLength = 65535;

    // Full iteration (used by snapshot merging, diagnostics and tests —
    // NOT by the request path). Copy cost is O(N); never call per
    // navigation.
    QVector<Entry> entries() const;

    int count() const { return m_count; }

    // Approximate allocation footprint in bytes (arena + slots + payloads).
    // Used by tests/benchmarks and diagnostics; not an OS-level measure.
    qsizetype memoryEstimate() const;

    bool isEmpty() const { return m_count == 0; }

    // Public on purpose (QSharedPointer::create needs it), but the
    // invariants (non-empty hash table) are only established by
    // build() — a default-constructed set behaves as an immutable
    // empty set, which is a valid, harmless state.
    DomainSet() = default;

private:
    friend class Builder;

    QByteArray m_arena;              // concatenated '\0'-terminated domains
    std::vector<quint32> m_slots;     // arena offset + 1; 0 = empty slot
    std::vector<quint8> m_payloads;   // payload parallel to m_slots
    std::vector<quint16> m_lengths;  // stored domain length parallel to m_slots
    quint32 m_mask = 0;              // slot index mask (capacity - 1)
    int m_count = 0;
};

} // namespace SafeBrowsing

// The published index travels by refcounted pointer: emitting a RAW
// pointer and letting receivers wrap it creates two independent
// QSharedPointer groups over one allocation — a guaranteed double free
// (and a cross-thread use-after-free while the queued call is in flight).
// One shared pointer, one refcount group, however many receivers.
Q_DECLARE_METATYPE(QSharedPointer<const SafeBrowsing::DomainSet>)
