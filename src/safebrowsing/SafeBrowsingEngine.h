// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QAtomicInt>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QReadWriteLock>
#include <QSharedPointer>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <safebrowsing/DomainSet.h>

class AppConfig;
namespace SafeBrowsing { class DomainListManager; }

namespace SafeBrowsing {

// Result of a Safe Browsing evaluation. `category` is the PRIMARY
// category that caused the block (priority: adult > gambling > betting >
// custom); `matchedCategories` keeps every matched category bit.
struct Decision
{
    bool blocked = false;
    quint8 category = 0;           // single primary Category bit
    quint8 matchedCategories = 0;   // every matched Category bit
};

/*
 * SafeBrowsingEngine: the facade the rest of the browser talks to.
 *
 * Responsibilities:
 *  - Own the thread-safe evaluation snapshot:
 *      * the immutable category DomainSet built by DomainListManager
 *        on its worker thread (kept verbatim as `categoryIndex`),
 *      * a merged immutable set (category entries + the user's custom
 *        blocked domains) used by the request path,
 *      * an immutable DomainSet of whitelisted hosts (whitelist wins
 *        over everything),
 *      * the on/off policy bits (master + per-category toggles).
 *    Everything is published atomically as one refcounted Snapshot
 *    under a QReadWriteLock — the pattern AdBlockClient and
 *    RequestInterceptor use for WebEngine's IO thread. The index
 *    arrives from the list manager as a SHARED refcounted pointer
 *    (one refcount group: worker, manager and engine all hold copies,
 *    freed exactly once). evaluate() may run concurrently on any
 *    thread; it copies the snapshot (two refcounted pointers + four
 *    bools, no allocations beyond that), releases the lock, and never
 *    touches QSettings or SQLite.
 *  - Answer evaluate(url) for the request interceptor (navigations,
 *    frames, prefetches) and WebPage::acceptNavigationRequest
 *    (main-frame gate + blocked-page redirect).
 *  - Keep aggregate blocking statistics (atomic counters, flushed to
 *    AppConfig as plain counts — never domains).
 *
 * evaluate() only handles http/https/ws/wss URLs with a DNS host; any
 * other scheme (nor://, file:, data:, about:) is allowed through — the
 * internal pages and every non-website navigation are out of scope by
 * construction, which is also what keeps the interceptor's Data Saver /
 * DNT / AdBlock paths untouched.
 */
class SafeBrowsingEngine : public QObject
{
    Q_OBJECT
public:
    explicit SafeBrowsingEngine(AppConfig &config,
                                DomainListManager &lists,
                                QObject *parent = nullptr);
    ~SafeBrowsingEngine() override;

    // GUI thread. Reads the toggles + custom rules + whitelist from
    // settings and publishes a fresh snapshot. The merged set is rebuilt
    // from the raw category index when its inputs change (new index or
    // edited custom rules, so removed rules never resurrect) and reused
    // otherwise (CPU-02: policy-bit-only refreshes no longer re-pay the
    // O(N) merge); the whitelist is always rebuilt (tiny user list).
    // Called at construction and on AppConfig::changed.
    void refreshPolicy();

    // GUI thread. Diagnostic/test hook: how many times the merged set
    // has been (re)built from the raw category index + custom rules
    // since construction. CPU-02 regression: policy-bit-only
    // refreshes must NOT increment this.
    int mergedRebuildCount() const { return m_mergedRebuildCount; }

    // Thread-safe, allocation-light, no settings access, no DB access.
    Decision evaluate(const QUrl &url) const;

    // Called by the interceptor / WebPage whenever a navigation or
    // request was actually blocked. Thread-safe (atomic counters);
    // blockedCountChanged notifications ride the 5 s stats flush only
    // (RAM-01), except resetStats() which emits immediately.
    void noteBlocked(quint8 primaryCategory);

    // GUI thread: statistics bookkeeping.
    int blockedTotal() const;
    int blockedForCategory(quint8 category) const;
    void resetStats();
    // Flush pending counter deltas into AppConfig immediately (the
    // timer flushes periodically; this is for tests/shutdown).
    void flushStats();

    // The internal blocked page for a blocked host. Carries ONLY the
    // host and the category — never the full URL, path, query or
    // referrer (privacy contract of docs/SAFE_BROWSING.md).
    static QUrl blockedPageUrl(const QString &normalizedHost, quint8 primaryCategory);
    // True for any spelling of the internal blocked page.
    static bool isBlockedPageUrl(const QUrl &url);

signals:
    void rulesChanged();
    void blockedCountChanged(int total);

private slots:
    void onCategoriesReady(const QSharedPointer<const SafeBrowsing::DomainSet> &index);
    void flushStatsTimeout();

private:
    struct Snapshot
    {
        bool enabled = false;
        bool blockAdult = false;
        bool blockGambling = false;
        bool blockSportsBetting = false;
        QSharedPointer<const DomainSet> categoryIndex; // verbatim from the DB
        QSharedPointer<const DomainSet> merged;       // categories + custom
        QSharedPointer<const DomainSet> whitelist;
    };

    Snapshot copySnapshot() const;
    void publishSnapshot(Snapshot snapshot);
    // Rebuilds the merged set (categoryIndex + config custom rules) and
    // publishes the whole snapshot with the given policy bits.
    void publishSnapshotWith(const QSharedPointer<const DomainSet> &categoryIndex,
                             bool enabled, bool blockAdult, bool blockGambling,
                             bool blockSportsBetting);
    QSharedPointer<const DomainSet> buildWhitelist() const;
    void loadStats();
    static quint8 primaryCategoryOf(quint8 mask);

    AppConfig &m_config;
    QPointer<DomainListManager> m_lists;

    mutable QReadWriteLock m_snapshotLock;
    Snapshot m_snapshot;                 // guarded by m_snapshotLock

    // CPU-02 memo (GUI thread only, touched inside
    // publishSnapshotWith()): the inputs of the last merged-set build,
    // so policy-bit-only refreshes skip the O(N) rebuild. The category
    // index is immutable, so its allocation identifies its content;
    // custom rules are compared as the raw AppConfig QStringList
    // (normalization happens in the rebuild path only - a raw-list
    // change always rebuilds, the conservative direction). The
    // whitelist is deliberately NOT memoized: it is a tiny user host
    // list and rebuilding it on every publish removes any staleness
    // risk at negligible cost.
    bool m_mergedMemoValid = false;
    const DomainSet *m_mergedMemoIndex = nullptr;
    QStringList m_mergedMemoCustom;
    QSharedPointer<const DomainSet> m_mergedMemoSet;
    int m_mergedRebuildCount = 0;         // diagnostic/test hook

    // Atomic counters per category + total (IO-thread noteBlocked()).
    QAtomicInt m_statsTotal{0};
    QAtomicInt m_statsAdult{0};
    QAtomicInt m_statsGambling{0};
    QAtomicInt m_statsSportsBetting{0};
    QAtomicInt m_statsCustom{0};
    int m_statsFlushedTotal = 0;         // GUI thread only (flush deltas)

    QTimer m_statsTimer;                 // GUI thread; periodic flush
};

} // namespace SafeBrowsing
