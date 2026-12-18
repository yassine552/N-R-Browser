// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QAtomicInt>
#include <QObject>
#include <QHash>
#include <QMutex>
#include <QReadWriteLock>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <adblock/AdblockBackend.h>

class AppConfig;
class QTimer;

// Owns the ad-block backend (built-in engine or adblock-rust), the site
// allowlist and the blocking statistics; answers "should this request be
// blocked?" for the request interceptor. Pure QtCore besides QObject
// wiring: directly unit-testable.
//
// Threading: decide() is called on Qt WebEngine's IO thread while reload()
// and the cosmetic helpers run on the GUI thread. The backend guards its
// own state; the statistics below use a dedicated mutex.
class AdBlockClient : public QObject
{
    Q_OBJECT
public:
    explicit AdBlockClient(AppConfig &config, QObject *parent = nullptr);
    ~AdBlockClient() override;

    // (Re)loads built-in list + custom lists + allowlist from settings.
    void reload();

    // GUI thread: re-reads the ad-block toggle + site allowlist from
    // settings into a thread-safe cache. decide() runs on WebEngine's IO
    // thread and must not touch QSettings there. reload() calls this too.
    void refreshConfigCache();

    FilterDecision decide(const QUrl &requestUrl, const QUrl &firstPartyUrl,
                          quint32 resourceType) const;

    // True when the host itself is allow-listed (site exception).
    bool hostAllowed(const QString &host) const;

    int blockRuleCount() const;
    int exceptionRuleCount() const;
    int skippedRuleCount() const;
    int blockedTotal() const;
    // Blocked requests attributed to one site (first-party host).
    int blockedForSite(const QString &firstPartyHost) const;
    QStringList loadWarnings() const;

    // Backend identity (shown in About/diagnostics).
    QString backendName() const;
    bool cosmeticFilteringSupported() const;
    bool engineCacheSupported() const;

    // Cosmetic filtering (no-ops on engines without support).
    CosmeticResources cosmeticResources(const QUrl &pageUrl) const;
    QStringList genericHideSelectors(const QStringList &classes,
                                     const QStringList &ids,
                                     const QStringList &exceptions) const;

    // Engine cache (no-ops on engines without support).
    QByteArray serializeEngine() const;
    bool deserializeEngine(const QByteArray &data);

    // Statistics-only ingestion for the engine-cache hit path: after
    // deserializeEngine() restored the rules, the offered-rule counts
    // (which live in the backend, not in the engine) are re-derived from
    // the given list texts — without altering the restored engine and
    // without buffering pending lists. GUI-thread only, same contract as
    // reload(); called by FilterListManager::loadEngineCacheIfValid().
    void ingestStatsOnly(const QStringList &listTexts);

    void resetBlockedTotal();
    // Called by the interceptor whenever a request is actually blocked.
    // Thread-safe; the blockedCountChanged notification is coalesced to
    // at most one emission per kCounterSignalIntervalMs (RAM-01).
    void noteBlocked();
    // Counts the block against the site (first-party host) as well.
    void noteBlockedForSite(const QString &firstPartyHost);

signals:
    void rulesChanged();
    void blockedCountChanged(int total);

private:
    AppConfig &m_config;
    AdblockBackend *m_backend = nullptr;   // owned; created per reload()
    mutable QReadWriteLock m_backendLock;  // guards the backend pointer swap

    // Snapshot of the config consulted by decide() (IO thread): reading
    // QSettings from the IO thread would be a data race.
    mutable QMutex m_policyMutex;
    bool m_enabled = true;
    // CPU-08 (c), the audit's QSet option (measured this phase: the old
    // linear scan cost ~65 ns PER ENTRY on every request — 7 µs at 100
    // entries, 65 µs at 1000, dwarfing the ~0.5 µs engine decision). The
    // entries keep their exact stored form (no normalization), so the
    // matching semantics are unchanged: an entry matches the host
    // itself or any label-aligned suffix (hostAllowed's label walk).
    QSet<QString> m_allowlistHosts;
    QStringList m_warnings;

    mutable QMutex m_statsMutex;
    int m_blockedTotal = 0;
    QHash<QString, int> m_blockedPerSite;

    // RAM-01: coalesced counter notifications. noteBlocked() may fire
    // hundreds of times per tracker-heavy page from WebEngine's IO
    // thread, and every emission is one queued cross-thread delivery
    // into EVERY connected window (O(blocks x windows) GUI events, each
    // re-querying blockedForSite() and re-setting the address-bar
    // icon/tooltip). Counters are cumulative, so only the final value
    // matters for display: the signal now fires at most once per
    // kCounterSignalIntervalMs (single-shot timer on this object's
    // thread), carrying the final total. resetBlockedTotal() keeps its
    // immediate emission (user-initiated, instant zero).
    static constexpr int kCounterSignalIntervalMs = 250;
    QAtomicInt m_counterSignalPending{0};
    QTimer *m_counterSignalTimer = nullptr;
    void scheduleCounterSignal();
};
