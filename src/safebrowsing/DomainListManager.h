// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSharedPointer>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

#include <functional>

#include <safebrowsing/DomainSet.h>

class AppConfig;
class QNetworkAccessManager;
class QNetworkReply;
class QThread;

namespace SafeBrowsing {

class DatabaseWorker;

/*
 * DomainListManager: the persistence + update side of Safe Browsing.
 *
 * Storage: one SQLite database (Paths::safeBrowsingDbPath()) with
 *   domains(domain TEXT, category TEXT, source TEXT, updated_at INT,
 *           PRIMARY KEY(domain, category, source))
 * A (category, source) update replaces exactly its own rows inside a
 * single transaction; a failed or malformed update changes nothing and
 * the previous valid database stays in use (fail-safe, never empty).
 *
 * Threading model (the UI thread must never stall — see the v1.3
 * performance requirements):
 *   - Downloads run asynchronously on the GUI thread via
 *     QNetworkAccessManager (identical to FilterListManager).
 *   - Parsing, database writes and index building run on a private
 *     worker thread (first-run seeding and a full 100k-entry commit are
 *     not instant, and the GUI thread must stay responsive).
 *   - The finished category index is published to the GUI thread as ONE
 *     refcounted shared pointer via categoriesReady() — the worker holds
 *     a copy while the queued call is in flight, the manager keeps its
 *     own (m_current) and the engine takes another; all three share one
 *     refcount group, so the allocation is freed exactly once, after the
 *     last holder swaps it out.
 *
 * Updates: sources are configured in AppConfig as JSON
 * { "<category>": [ "https://..." ] }. Downloads are HTTPS-only
 * (loopback allowed for tests), use conditional requests
 * (If-None-Match / If-Modified-Since, mirroring FilterListManager),
 * validate the payload (isPlausibleCategoryList + parseDomainList)
 * and refuse to commit anything that does not parse cleanly.
 *
 * Privacy: the updater only ever DOWNLOADS lists. No browsing history,
 * visited host, blocked URL or identifier is transmitted anywhere
 * (docs/PRIVACY.md).
 */
class DomainListManager : public QObject
{
    Q_OBJECT
public:
    explicit DomainListManager(AppConfig &config, QObject *parent = nullptr);
    ~DomainListManager() override;

    // GUI thread. Opens the database (worker thread), imports the
    // embedded seed lists on a first run with an empty database, builds
    // the index and emits categoriesReady(). Safe to call once at
    // startup before any window exists.
    void initialize();

    // GUI thread. Automatic update respecting the auto-update setting
    // and the configured minimum interval between checks.
    void updateAll();
    // GUI thread. Manual update regardless of settings (the Settings
    // dialog "Update now" action).
    void updateNow();

    // MEM-03 (audit §3): deterministic shutdown. Sets the worker's
    // cancellation flag: an in-flight buildIndex() aborts at its next
    // row-interval check and publishes nothing, so ~DomainListManager's
    // quit()+wait() is bounded by the current query batch instead of a
    // full multi-hundred-thousand-row build (on slow hardware that
    // build could exceed the destructor's 5 s wait, which would destroy
    // a running thread). The destructor calls this before waiting.
    // Also usable in tests to observe a mid-build cancellation.
    void cancelPendingWork();

    // Test-only instrumentation (null in production; one atomic load +
    // null-check per kIndexProbeInterval rows on the worker — no cost on
    // the hot path). The probe is invoked from DatabaseWorker::buildIndex
    // every kIndexProbeInterval rows read, passing the row count so far;
    // a probe MAY block (its release is the test's business; pair it
    // with cancelPendingWork() to make cancellation mid-build
    // deterministic). Installed/reset from the GUI thread before
    // initialize()/storeList work is queued; not written concurrently.
    static void setBuildIndexProbe(const std::function<void(quint64)> &probe);

    // Warnings from the last update run (displayed in Settings).
    QStringList warnings() const { return m_warnings; }

    // Per-category domain counts from the last completed build, plus
    // the UTC timestamp (secs since epoch) of the most recent
    // successful list update (0 = never). GUI thread only.
    QHash<QString, int> categoryCounts() const;
    qint64 lastUpdateTime() const;

    QSharedPointer<const DomainSet> index() const { return m_current; }

    // ---- pure, unit-testable helpers ---------------------------------
    // Structural validation of a downloaded category list: UTF-8,
    // plausible size, no binary garbage, not an HTML error page, and
    // enough parseable domain lines. CPU-01: bounded and allocation-free
    // (a pure byte scan) so it is safe to run per download on the GUI
    // thread; the worker thread still re-parses authoritatively.
    static bool isPlausibleCategoryList(const QByteArray &raw);
    // Counts non-empty, non-comment list lines, stopping as soon as
    // `stopAt` have been seen (bounded work regardless of list size,
    // no allocations). CPU-01: onReplyFinished() rejects lists with
    // fewer candidates than kMinListEntries without parsing them -
    // the worker keeps the authoritative parseDomainList + entry-count
    // gate before any commit.
    static int countCandidateLines(const QByteArray &raw, int stopAt);
    // Parses plain-domain / hosts-format / leading-dot lists into
    // normalized ACE entries. *rejected counts discarded lines
    // (comments, whitespace, non-domain junk, whole-suffix entries).
    static QVector<QByteArray> parseDomainList(const QByteArray &raw, int *rejected = nullptr);
    // Parses the AppConfig sources JSON ({ category: [urls] }).
    static QHash<QString, QStringList> sourcesFromJson(const QString &json);

    static constexpr qsizetype kMinListBytes = 256;
    static constexpr qsizetype kMaxListBytes = 64 * 1024 * 1024;

signals:
    // GUI thread. A new immutable index built from the database. Null
    // when the database could not be opened at all (receivers keep
    // whatever they had). The refcounted pointer crosses the queued
    // worker→GUI boundary safely — one refcount group per allocation.
    void categoriesReady(const QSharedPointer<const SafeBrowsing::DomainSet> &index);
    void updateFinished(int changed, int failed);

private slots:
    void onIndexReady(const QSharedPointer<const SafeBrowsing::DomainSet> &index,
                      const QHash<QString, int> &counts, qint64 lastUpdateSecs);
    void onListCommitted(const QString &category, const QString &source, int domains);
    void onListRejected(const QString &category, const QString &source, const QString &reason);

private:
    void startUpdate(const QString &category, const QUrl &url);
    void onReplyFinished(const QString &category, const QUrl &url,
                         QNetworkReply *reply);
    bool withinUpdateInterval() const;
    void finishRunIfDone();

    AppConfig &m_config;
    QNetworkAccessManager *m_nam = nullptr;
    QThread *m_workerThread = nullptr;
    DatabaseWorker *m_worker = nullptr;       // lives on m_workerThread
    QStringList m_warnings;
    int m_pendingReplies = 0;
    int m_changedThisRun = 0;
    int m_failedThisRun = 0;
    qint64 m_lastUpdateUtc = 0;               // from the worker's meta table
    QHash<QString, int> m_categoryCounts;     // last completed build
    QSharedPointer<const DomainSet> m_current; // keeps the index alive
};

} // namespace SafeBrowsing
