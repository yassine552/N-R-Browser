// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <safebrowsing/SafeBrowsingEngine.h>

#include <core/AppConfig.h>
#include <safebrowsing/DomainCategoryMatcher.h>
#include <safebrowsing/DomainListManager.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>
#include <QWriteLocker>

namespace SafeBrowsing {

namespace {
// Which categories does a matched mask actually block under the current
// toggles? Custom rules block whenever the master switch is on; list
// categories need their own toggle as well.
quint8 effectiveMask(quint8 matchedMask, bool blockAdult, bool blockGambling,
                     bool blockSportsBetting)
{
    quint8 effective = matchedMask & CustomBlocked;
    if (blockAdult)
        effective |= matchedMask & AdultContent;
    if (blockGambling)
        effective |= matchedMask & Gambling;
    if (blockSportsBetting)
        effective |= matchedMask & SportsBetting;
    return effective;
}
} // namespace

SafeBrowsingEngine::SafeBrowsingEngine(AppConfig &config, DomainListManager &lists,
                                       QObject *parent)
    : QObject(parent)
    , m_config(config)
    , m_lists(&lists)
{
    // The manager publishes freshly built immutable indexes; the engine
    // merges its policy bits and re-publishes one coherent snapshot.
    // Both live on the GUI thread, so the connection is a direct call.
    connect(&lists, &DomainListManager::categoriesReady,
            this, &SafeBrowsingEngine::onCategoriesReady);

    loadStats();
    refreshPolicy();

    // Periodic statistics flush: counters are atomic, so blocking on
    // WebEngine's IO thread never touches QSettings; the GUI timer
    // persists the aggregate deltas a few times per minute.
    m_statsTimer.setInterval(5'000);
    connect(&m_statsTimer, &QTimer::timeout, this,
            &SafeBrowsingEngine::flushStatsTimeout);
    m_statsTimer.start();
}

SafeBrowsingEngine::~SafeBrowsingEngine()
{
    flushStats();
}

void SafeBrowsingEngine::loadStats()
{
    const QJsonObject stats = QJsonDocument::fromJson(
        m_config.safeBrowsingStats().toUtf8()).object();
    m_statsTotal.storeRelaxed(int(stats.value(QLatin1String("total")).toInt()));
    m_statsAdult.storeRelaxed(int(stats.value(QLatin1String("adult")).toInt()));
    m_statsGambling.storeRelaxed(int(stats.value(QLatin1String("gambling")).toInt()));
    m_statsSportsBetting.storeRelaxed(
        int(stats.value(QLatin1String("sportsBetting")).toInt()));
    m_statsCustom.storeRelaxed(int(stats.value(QLatin1String("custom")).toInt()));
    m_statsFlushedTotal = m_statsTotal.loadRelaxed();
}

void SafeBrowsingEngine::flushStats()
{
    // GUI thread only (AppConfig access).
    const int total = m_statsTotal.loadRelaxed();
    if (total == m_statsFlushedTotal)
        return;
    m_statsFlushedTotal = total;
    QJsonObject stats;
    stats.insert(QLatin1String("total"), total);
    stats.insert(QLatin1String("adult"), m_statsAdult.loadRelaxed());
    stats.insert(QLatin1String("gambling"), m_statsGambling.loadRelaxed());
    stats.insert(QLatin1String("sportsBetting"), m_statsSportsBetting.loadRelaxed());
    stats.insert(QLatin1String("custom"), m_statsCustom.loadRelaxed());
    m_config.setSafeBrowsingStats(
        QString::fromUtf8(QJsonDocument(stats).toJson(QJsonDocument::Compact)));
}

void SafeBrowsingEngine::flushStatsTimeout()
{
    const int flushedBefore = m_statsFlushedTotal;
    flushStats();
    // RAM-01: the ONLY regular emission point of blockedCountChanged.
    // noteBlocked() used to emit per blocked request from WebEngine's
    // IO thread (its sole consumer is the Settings dialog); the
    // notification now rides this 5 s flush window, at most one
    // delivery per flush when the total actually moved.
    if (m_statsTotal.loadRelaxed() != flushedBefore)
        emit blockedCountChanged(m_statsTotal.loadRelaxed());
}

QSharedPointer<const DomainSet> SafeBrowsingEngine::buildWhitelist() const
{
    DomainSet::Builder whitelist;
    for (const QString &host : m_config.safeBrowsingWhitelist()) {
        const QByteArray normalized = DomainCategoryMatcher::normalizeHost(host);
        if (!normalized.isEmpty())
            whitelist.add(normalized, 0xFF);
    }
    return DomainSet::build(whitelist);
}

void SafeBrowsingEngine::refreshPolicy()
{
    // GUI thread only (QSettings reads).
    QSharedPointer<const DomainSet> categoryIndex;
    {
        QReadLocker locker(&m_snapshotLock);
        categoryIndex = m_snapshot.categoryIndex;
    }
    publishSnapshotWith(categoryIndex,
                        m_config.safeBrowsingEnabled(),
                        m_config.safeBrowsingBlockAdultContent(),
                        m_config.safeBrowsingBlockGambling(),
                        m_config.safeBrowsingBlockSportsBetting());
    emit rulesChanged();
}

void SafeBrowsingEngine::onCategoriesReady(
    const QSharedPointer<const DomainSet> &index)
{
    // Null = the database could not be opened: keep the previous index
    // (whatever protection is cached stays active).
    if (index.isNull())
        return;
    Snapshot previous = copySnapshot();
    publishSnapshotWith(index, previous.enabled, previous.blockAdult,
                        previous.blockGambling, previous.blockSportsBetting);
    emit rulesChanged();
}

void SafeBrowsingEngine::publishSnapshotWith(
    const QSharedPointer<const DomainSet> &categoryIndex,
    bool enabled, bool blockAdult, bool blockGambling, bool blockSportsBetting)
{
    Snapshot snapshot;
    snapshot.enabled = enabled;
    snapshot.blockAdult = blockAdult;
    snapshot.blockGambling = blockGambling;
    snapshot.blockSportsBetting = blockSportsBetting;
    snapshot.categoryIndex = categoryIndex;

    // CPU-02: rebuild the merged set ONLY when its inputs changed (a new
    // category index instance, or edited custom rules). Every other
    // AppConfig::changed - unrelated toggles, the window-geometry save
    // at window close, stats flushes - used to re-pay the full O(N)
    // merge (measured 56-60 ms at the real 127k-entry scale) to produce
    // byte-identical sets. Rebuild semantics are unchanged when the
    // inputs DO change: the set is always re-derived from the RAW
    // category index plus the CURRENT custom rules, so toggling or
    // removing a custom rule can never resurrect a stale entry.
    const QStringList customRules = m_config.safeBrowsingCustomBlocked();
    if (m_mergedMemoValid
        && m_mergedMemoIndex == categoryIndex.data()
        && m_mergedMemoCustom == customRules) {
        snapshot.merged = m_mergedMemoSet;
    } else {
        DomainSet::Builder merged;
        if (!categoryIndex.isNull()) {
            const QVector<DomainSet::Entry> entries = categoryIndex->entries();
            for (const DomainSet::Entry &e : entries)
                merged.add(e.domain, e.payload);
        }
        for (const QString &host : customRules) {
            const QByteArray normalized = DomainCategoryMatcher::normalizeHost(host);
            if (!normalized.isEmpty())
                merged.add(normalized, CustomBlocked);
        }
        snapshot.merged = DomainSet::build(merged);
        m_mergedMemoValid = true;
        m_mergedMemoIndex = categoryIndex.data();
        m_mergedMemoCustom = customRules;
        m_mergedMemoSet = snapshot.merged;
        ++m_mergedRebuildCount;
    }

    // The whitelist is intentionally rebuilt on every publish: it is a
    // tiny user-maintained host list, so always-fresh costs effectively
    // nothing and removes any memo-staleness risk (audit CPU-02 risk
    // note: the whitelist must keep taking effect on every change).
    snapshot.whitelist = buildWhitelist();
    publishSnapshot(std::move(snapshot));
}

void SafeBrowsingEngine::publishSnapshot(Snapshot snapshot)
{
    QWriteLocker locker(&m_snapshotLock);
    m_snapshot = std::move(snapshot);
}

SafeBrowsingEngine::Snapshot SafeBrowsingEngine::copySnapshot() const
{
    QReadLocker locker(&m_snapshotLock);
    return m_snapshot;
}

quint8 SafeBrowsingEngine::primaryCategoryOf(quint8 mask)
{
    // Display/priority order: adult, gambling, sports betting, custom.
    if (mask & AdultContent)
        return AdultContent;
    if (mask & Gambling)
        return Gambling;
    if (mask & SportsBetting)
        return SportsBetting;
    if (mask & CustomBlocked)
        return CustomBlocked;
    return NoCategory;
}

Decision SafeBrowsingEngine::evaluate(const QUrl &url) const
{
    Decision decision;
    if (!url.isValid())
        return decision;

    // Websites only. nor:// (internal pages), file:, data:, about: and
    // every non-website scheme is out of scope by construction.
    const QString scheme = url.scheme();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")
        && scheme != QLatin1String("ws") && scheme != QLatin1String("wss"))
        return decision;

    // Snapshot copy first, THEN the enabled check, then host
    // normalization (CPU-08: with Safe Browsing off, the old order
    // normalized the host — measured 0.28 µs plus allocations — on
    // every request before discovering there was nothing to match).
    // The lock is released before any evaluation happens; the IO thread
    // never waits on the GUI thread for long.
    const Snapshot snapshot = copySnapshot();
    if (!snapshot.enabled)
        return decision;

    const QByteArray host = DomainCategoryMatcher::normalizeHost(url.host());
    if (host.isEmpty())
        return decision;                      // e.g. data:/about:-style hosts

    // 1) Whitelist first: exceptions win over every category and over
    // custom rules (Settings > Privacy & Security > Safe Browsing).
    if (DomainCategoryMatcher::hostMatches(snapshot.whitelist, host))
        return decision;

    // 2) Category/custom rules, most specific label first.
    quint8 matched = 0;
    if (DomainCategoryMatcher::hostMatches(snapshot.merged, host, &matched)) {
        const quint8 effective = effectiveMask(matched, snapshot.blockAdult,
                                                snapshot.blockGambling,
                                                snapshot.blockSportsBetting);
        if (effective) {
            decision.blocked = true;
            decision.matchedCategories = matched;
            decision.category = primaryCategoryOf(effective);
        }
    }
    return decision;
}

void SafeBrowsingEngine::noteBlocked(quint8 primaryCategory)
{
    // Thread-safe (atomic); statistics are aggregate counts only —
    // nothing about the blocked site is ever persisted.
    // RAM-01: no per-request emission anymore — see flushStatsTimeout()
    // (the sole consumer of blockedCountChanged is the Settings
    // dialog, which now refreshes at most once per 5 s flush window).
    m_statsTotal.fetchAndAddRelaxed(1);
    switch (primaryCategory) {
    case AdultContent:
        m_statsAdult.fetchAndAddRelaxed(1);
        break;
    case Gambling:
        m_statsGambling.fetchAndAddRelaxed(1);
        break;
    case SportsBetting:
        m_statsSportsBetting.fetchAndAddRelaxed(1);
        break;
    case CustomBlocked:
        m_statsCustom.fetchAndAddRelaxed(1);
        break;
    default:
        break;
    }
}

int SafeBrowsingEngine::blockedTotal() const
{
    return m_statsTotal.loadRelaxed();
}

int SafeBrowsingEngine::blockedForCategory(quint8 category) const
{
    switch (category) {
    case AdultContent:
        return m_statsAdult.loadRelaxed();
    case Gambling:
        return m_statsGambling.loadRelaxed();
    case SportsBetting:
        return m_statsSportsBetting.loadRelaxed();
    case CustomBlocked:
        return m_statsCustom.loadRelaxed();
    default:
        return 0;
    }
}

void SafeBrowsingEngine::resetStats()
{
    m_statsTotal.storeRelaxed(0);
    m_statsAdult.storeRelaxed(0);
    m_statsGambling.storeRelaxed(0);
    m_statsSportsBetting.storeRelaxed(0);
    m_statsCustom.storeRelaxed(0);
    m_statsFlushedTotal = 0;
    m_config.setSafeBrowsingStats(QStringLiteral(
        "{\"total\":0,\"adult\":0,\"gambling\":0,\"sportsBetting\":0,\"custom\":0}"));
    emit blockedCountChanged(0);
}

QUrl SafeBrowsingEngine::blockedPageUrl(const QString &normalizedHost,
                                        quint8 primaryCategory)
{
    // nor://blocked?d=<host>&c=<category>. Only the HOST travels with
    // the URL — never the original path/query (privacy contract).
    QUrl url;
    url.setScheme(QStringLiteral("nor"));
    url.setHost(QStringLiteral("blocked"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("d"), normalizedHost.toLower());
    query.addQueryItem(QStringLiteral("c"), categoryKey(primaryCategory));
    url.setQuery(query);
    return url;
}

bool SafeBrowsingEngine::isBlockedPageUrl(const QUrl &url)
{
    return url.scheme() == QLatin1String("nor")
           && url.host() == QLatin1String("blocked");
}

} // namespace SafeBrowsing
