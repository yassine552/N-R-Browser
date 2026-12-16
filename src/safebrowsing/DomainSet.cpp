// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <safebrowsing/DomainSet.h>

#include <QtGlobal>
#include <utility>

namespace SafeBrowsing {

QString categoryKey(quint8 category)
{
    switch (category) {
    case AdultContent:
        return QStringLiteral("adult_content");
    case Gambling:
        return QStringLiteral("gambling");
    case SportsBetting:
        return QStringLiteral("sports_betting");
    case CustomBlocked:
        return QStringLiteral("custom");
    default:
        return QString();
    }
}

quint8 categoryFromKey(const QString &key)
{
    if (key == QLatin1String("adult_content"))
        return AdultContent;
    if (key == QLatin1String("gambling"))
        return Gambling;
    if (key == QLatin1String("sports_betting"))
        return SportsBetting;
    if (key == QLatin1String("custom"))
        return CustomBlocked;
    return NoCategory;
}

// ---- FNV-1a (32-bit) -------------------------------------------------------
// Public-domain hash, widely used for hash tables; fast on short ASCII
// byte strings (domains) and simple to verify. The table's <= 50% load
// keeps clustering harmless even for adversarial input.
namespace {
inline quint32 fnv1a(const char *data, qsizetype length)
{
    quint32 hash = 2166136261u;
    for (qsizetype i = 0; i < length; ++i) {
        hash ^= static_cast<quint8>(data[i]);
        hash *= 16777619u;
    }
    return hash;
}
} // namespace

void DomainSet::Builder::add(QByteArray domain, quint8 payload)
{
    if (domain.isEmpty())
        return;
    // Representation limit (quint16 length table): such a string can
    // never equal a normalized request host anyway, so it is dropped
    // instead of stored.
    if (domain.size() > DomainSet::kMaxStoredDomainLength)
        return;
    auto it = m_entries.find(domain);
    if (it != m_entries.end())
        it.value() |= payload;         // both categories kept
    else
        it = m_entries.insert(std::move(domain), payload);
}

QSharedPointer<const DomainSet> DomainSet::build(const QVector<Entry> &entries)
{
    Builder builder;
    for (const Entry &e : entries)
        builder.add(e.domain, e.payload);
    return build(builder);
}

QSharedPointer<const DomainSet> DomainSet::build(Builder &builder)
{
    auto set = QSharedPointer<DomainSet>::create();
    const QHash<QByteArray, quint8> &map = builder.m_entries;
    set->m_count = int(map.size());
    if (set->m_count == 0)
        return set;

    // Capacity: next power of two >= 2N (load factor <= 50%: the probe
    // is guaranteed to find an empty slot and terminate).
    quint32 capacity = 1;
    while (capacity < quint32(set->m_count) * 2u)
        capacity <<= 1;
    Q_ASSERT(capacity >= 2);

    // Arena: all domains concatenated, '\0'-terminated.
    qsizetype arenaSize = 0;
    for (auto it = map.constBegin(); it != map.constEnd(); ++it)
        arenaSize += it.key().size() + 1;
    set->m_arena.reserve(arenaSize);
    set->m_slots.assign(capacity, 0);
    set->m_payloads.assign(capacity, 0);
    set->m_lengths.assign(capacity, 0);
    set->m_mask = capacity - 1;

    for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
        const QByteArray &domain = it.key();
        const quint32 offset = quint32(set->m_arena.size());
        set->m_arena.append(domain);
        set->m_arena.append('\0');
        Q_ASSERT(domain.size() <= 65535);   // Builder::add enforces the limit
        quint32 slot = fnv1a(domain.constData(), domain.size()) & set->m_mask;
        while (set->m_slots[slot] != 0)
            slot = (slot + 1) & set->m_mask;     // linear probe
        Q_ASSERT(offset + 1 <= 0xFFFFFFFFu);
        set->m_slots[slot] = offset + 1;         // 0 reserved for "empty"
        set->m_payloads[slot] = it.value();
        set->m_lengths[slot] = quint16(domain.size());
    }
    Q_ASSERT(set->m_arena.size() == arenaSize);
    return set;
}

bool DomainSet::lookup(const QByteArray &domain, quint8 *payload) const
{
    if (domain.isEmpty())
        return false;
    return lookup(domain.constData(), domain.size(), payload);
}

bool DomainSet::lookup(const char *data, qsizetype length, quint8 *payload) const
{
    if (m_count == 0 || !data || length <= 0)
        return false;
    // Needles longer than the representation limit can never equal a
    // stored entry (all stored entries are <= kMaxStoredDomainLength);
    // refusing them outright also keeps the quint16 cast below honest.
    if (length > kMaxStoredDomainLength)
        return false;
    const char *needle = data;
    quint32 slot = fnv1a(needle, length) & m_mask;
    const char *arena = m_arena.constData();
    for (;;) {
        const quint32 entry = m_slots[slot];
        if (entry == 0)
            return false;                       // empty slot: absent
        // MEM-02 fix: compare the stored length (kept in a parallel
        // array) BEFORE touching any arena byte. A candidate only
        // matches when its stored length equals the needle's, so the
        // arena is read exclusively for true length matches — the old
        // `candidate[length]` probe read the needle's length from the
        // candidate's position and, for a short entry near the arena
        // end, ran past the allocation (bounded heap over-read). The
        // exact-match semantics are unchanged: lengths differ ⇒ never
        // the same domain ("example.com" vs "example.com.evil.net").
        if (m_lengths[slot] == quint16(length)
            && memcmp(arena + (entry - 1), needle, size_t(length)) == 0) {
            if (payload)
                *payload = m_payloads[slot];
            return true;
        }
        slot = (slot + 1) & m_mask;
    }
}

qsizetype DomainSet::memoryEstimate() const
{
    return m_arena.size() + qsizetype(m_slots.size()) * 4
           + qsizetype(m_payloads.size())
           + qsizetype(m_lengths.size()) * 2;
}

QVector<DomainSet::Entry> DomainSet::entries() const
{
    QVector<Entry> out;
    out.reserve(m_count);
    const char *arena = m_arena.constData();
    for (quint32 slot = 0; slot <= m_mask; ++slot) {
        const quint32 entry = m_slots[slot];
        if (entry == 0)
            continue;
        const char *start = arena + (entry - 1);   // '\0'-terminated in arena
        out.append({ QByteArray(start), m_payloads[slot] });
    }
    return out;
}

} // namespace SafeBrowsing
