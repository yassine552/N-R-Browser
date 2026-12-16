// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <safebrowsing/DomainCategoryMatcher.h>

#include <QList>
#include <QStringList>
#include <QUrl>

namespace SafeBrowsing {

namespace {

/*
 * A compact set of the common multi-part public suffixes (the few that
 * matter for the "reject whole-suffix list entries" guard). The full
 * Public Suffix List is deliberately NOT embedded: entries are only
 * compared when a list entry consists of EXACTLY two labels, so the
 * ~40 patterns below cover the registries where category lists are
 * actually known to operate. Anything longer than two labels is
 * necessarily below the registry level and can never be a suffix.
 */
bool isKnownPublicSuffix(const QByteArray &domain)
{
    static const QList<QByteArray> suffixes = {
        QByteArrayLiteral("co.uk"), QByteArrayLiteral("org.uk"),
        QByteArrayLiteral("ac.uk"), QByteArrayLiteral("gov.uk"),
        QByteArrayLiteral("com.au"), QByteArrayLiteral("net.au"),
        QByteArrayLiteral("org.au"), QByteArrayLiteral("co.nz"),
        QByteArrayLiteral("co.jp"), QByteArrayLiteral("ne.jp"),
        QByteArrayLiteral("or.jp"), QByteArrayLiteral("co.kr"),
        QByteArrayLiteral("co.za"), QByteArrayLiteral("org.za"),
        QByteArrayLiteral("com.br"), QByteArrayLiteral("net.br"),
        QByteArrayLiteral("com.mx"), QByteArrayLiteral("com.ar"),
        QByteArrayLiteral("com.cn"), QByteArrayLiteral("com.tw"),
        QByteArrayLiteral("com.hk"), QByteArrayLiteral("com.sg"),
        QByteArrayLiteral("co.in"), QByteArrayLiteral("net.in"),
        QByteArrayLiteral("com.tr"), QByteArrayLiteral("com.ru"),
        QByteArrayLiteral("com.ua"), QByteArrayLiteral("com.pl"),
        QByteArrayLiteral("co.il"), QByteArrayLiteral("com.my"),
        QByteArrayLiteral("co.id"), QByteArrayLiteral("com.ph"),
        QByteArrayLiteral("com.vn"), QByteArrayLiteral("com.co"),
        QByteArrayLiteral("com.pe"), QByteArrayLiteral("com.eg"),
        QByteArrayLiteral("com.pk"), QByteArrayLiteral("com.bd"),
        QByteArrayLiteral("edu.au"), QByteArrayLiteral("gov.au")
    };
    return suffixes.contains(domain);
}

} // namespace

QByteArray DomainCategoryMatcher::normalizeHost(const QString &host, bool forListEntry)
{
    QString trimmed = host.trimmed();
    // Some plain-domain list formats mark every entry with a leading dot.
    while (trimmed.startsWith(QLatin1Char('.')))
        trimmed.remove(0, 1);
    while (trimmed.endsWith(QLatin1Char('.')))
        trimmed.chop(1);
    if (trimmed.isEmpty())
        return QByteArray();

    // Internationalized domains: convert to ACE once, here, so every
    // comparison afterwards is plain (fast, case-safe) ASCII. QUrl::toAce
    // also validates the domain shape and returns an empty string on
    // anything that cannot be a host.
    const QString ace = QUrl::toAce(trimmed);
    if (ace.isEmpty())
        return QByteArray();
    const QByteArray bytes = ace.toLower().toUtf8();
    if (bytes.size() < 3 || bytes.size() > 253)
        return QByteArray();

    // Charset + label shape validation: [a-z0-9-] and dots only, labels
    // 1..63 chars, no leading/trailing hyphen, at least one dot (a bare
    // TLD like "com" is never accepted as a list entry — see below).
    qsizetype labelStart = 0;
    int dots = 0;
    for (qsizetype i = 0; i <= bytes.size(); ++i) {
        const char c = (i == bytes.size()) ? '.' : bytes[i]; // sentinel flush
        const bool last = (i == bytes.size());
        if (c == '.') {
            const qsizetype length = i - labelStart;
            if (length < 1 || length > 63)
                return QByteArray();
            if (bytes[labelStart] == '-' || bytes[i - 1] == '-')
                return QByteArray();
            if (last)
                break;
            ++dots;
            labelStart = i + 1;
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return QByteArray();
    }

    // A single-label "host" (no dot) is never a DNS-resolvable name and
    // never a list entry we accept.
    if (dots < 1)
        return QByteArray();

    if (forListEntry) {
        // Whole-suffix rejection: an entry consisting of exactly the
        // registry suffix ("co.uk") would block every site under it.
        // Entries with 3+ labels are always below the registry level.
        if (dots == 1 && isKnownPublicSuffix(bytes))
            return QByteArray();
    }
    return bytes;
}

bool DomainCategoryMatcher::hostMatches(const QSharedPointer<const DomainSet> &set,
                                        const QByteArray &normalizedHost,
                                        quint8 *payload)
{
    if (set.isNull() || set->isEmpty() || normalizedHost.isEmpty())
        return false;
    return hostMatches(*set, normalizedHost, payload);
}

bool DomainCategoryMatcher::hostMatches(const DomainSet &set,
                                        const QByteArray &normalizedHost,
                                        quint8 *payload)
{
    if (set.isEmpty() || normalizedHost.isEmpty())
        return false;

    // Walk the host's own labels, most specific first. Only the START
    // index moves and every probe goes through the range overload of
    // DomainSet::lookup - truly no copies and no new allocations in
    // this loop (CPU-08: the old mid(start) walk allocated one
    // QByteArray per step, up to 8 per request for deep hosts).
    const char *const base = normalizedHost.constData();
    const qsizetype size = normalizedHost.size();
    qsizetype start = 0;
    for (int depth = 0; depth <= kMaxLabelWalk; ++depth) {
        if (set.lookup(base + start, size - start, payload))
            return true;
        // Drop the leftmost label ("a.b.com" -> "b.com").
        const int dot = normalizedHost.indexOf('.', start);
        if (dot < 0)
            break;
        start = dot + 1;
        if (start >= normalizedHost.size())
            break;
    }
    return false;
}

} // namespace SafeBrowsing
