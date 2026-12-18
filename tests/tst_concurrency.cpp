// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Concurrency stress harness for the request-decision hot path
// (PERFORMANCE_AUDIT.md §2 CPU-08, deferred sub-items' acceptance gate).
//
// The audit's three deferred CPU-08 sub-items (RequestInterceptor policy
// snapshot swap, AdBlockClient::decide mutex folding, httpHeaders
// gating) all change the cross-thread publication contract that decide()
// relies on: WebEngine's IO thread calls decide() while the GUI thread
// updates policy (allowlist edits, enable toggles) and reloads the
// engine. This suite simulates exactly that — decision threads at full
// speed while the "GUI" thread churns the publication paths — and pins
// the INVARIANTS any implementation must keep:
//
//   1. allowlist churn touching unrelated hosts can never change the
//      answer for an unaffected host (no torn reads);
//   2. engine reload() swaps (backend pointer swap under the read-write
//      lock) can never change the answer either — old and new backend
//      contain identical rules (the reload rebuilds the same lists);
//   3. an enable/disable toggle can only affect URLs that the engine
//      would block; a never-blocked URL must stay allowed in BOTH
//      states — anything else is a torn read;
//   4. no crash, no sanitizer report (the suite runs under ASan+UBSan
//      like every other test).
//
// This harness PASSES on the current mutex-guarded design; any CPU-08
// sub-item implementation must keep it green (plus the full suite).
#include <QtTest>

#include <adblock/AdBlockClient.h>
#include <core/AppConfig.h>
#include <adblock/FilterRule.h>

#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QUrl>

#include <atomic>
#include <QThread>

#include <thread>
#include <vector>

namespace {
constexpr int kHammerThreads = 2;   // 2-core box: 2 hammers + the driver
constexpr int kPhaseMs = 2000;       // per-phase stress duration

struct HammerResult
{
    std::atomic<int> blockedUrlMisses{0};  // invariant 1/2 violations
    std::atomic<int> cleanUrlBlocks{0};   // invariants 1/2/3 violations
    std::atomic<quint64> iterations{0};
};

// The hammer loop: exactly what WebEngine's IO thread does to this API.
void hammerDecide(AdBlockClient *client, std::atomic<bool> *stop, HammerResult *out)
{
    const QUrl blockedUrl(QStringLiteral("https://blocked.stress.example/ad.js"));
    const QUrl cleanUrl(QStringLiteral("https://clean.stress.example/app.js"));
    const QUrl firstParty(QStringLiteral("https://page.stress.example/"));
    while (!stop->load(std::memory_order_relaxed)) {
        const FilterDecision d1 = client->decide(blockedUrl, firstParty, 0);
        if (!d1.block)
            out->blockedUrlMisses.fetch_add(1, std::memory_order_relaxed);
        const FilterDecision d2 = client->decide(cleanUrl, firstParty, 0);
        if (d2.block)
            out->cleanUrlBlocks.fetch_add(1, std::memory_order_relaxed);
        out->iterations.fetch_add(1, std::memory_order_relaxed);
    }
}

struct StressRun
{
    HammerResult result;
    std::vector<std::thread> hammer;
    std::atomic<bool> stop{false};

    void start(AdBlockClient *client)
    {
        for (int i = 0; i < kHammerThreads; ++i)
            hammer.emplace_back(hammerDecide, client, &stop, &result);
    }

    quint64 finish()
    {
        stop.store(true, std::memory_order_relaxed);
        quint64 iterations = 0;
        for (std::thread &t : hammer) {
            t.join();
            iterations += result.iterations.load();
        }
        return iterations;
    }
};

// One stable custom list blocking exactly one host; reload() rebuilds
// the same rules every time, so a reload can never legitimately change
// any answer.
QString writeStressList(const QString &dir)
{
    if (!QDir().mkpath(dir))
        return QString();
    const QString path = dir + QStringLiteral("/stress-list.txt");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return QString();
    file.write("||blocked.stress.example^\n");
    return path;
}
} // namespace

class TestConcurrency : public QObject
{
    Q_OBJECT

private slots:
    // Phase 1: decide() while the GUI thread edits the allowlist and
    // publishes it via refreshConfigCache() (the CPU-08 (c) contract).
    void decideDuringAllowlistChurn();
    // Phase 2: decide() while the GUI thread reload()s the engine
    // (backend swap under the read-write lock).
    void decideDuringReloadChurn();
    // Phase 3: decide() while the GUI thread toggles the enabled flag
    // (the first mutex acquisition's contract).
    void decideDuringEnabledToggles();

private:
    QTemporaryDir m_dir;
    QString newIniPath();
    QString m_listPath;
};

QString TestConcurrency::newIniPath()
{
    static int counter = 0;
    return m_dir.filePath(QStringLiteral("conc-%1.ini").arg(++counter));
}

void TestConcurrency::decideDuringAllowlistChurn()
{
    m_listPath = writeStressList(m_dir.filePath("lists-a"));
    QVERIFY(!m_listPath.isEmpty());
    AppConfig config(newIniPath());
    config.setCustomFilterLists({ m_listPath });
    AdBlockClient client(config);
    client.reload();

    // Base state sanity: the invariant's two anchors answer correctly
    // before any churn starts.
    const QUrl blockedUrl(QStringLiteral("https://blocked.stress.example/ad.js"));
    const QUrl cleanUrl(QStringLiteral("https://clean.stress.example/app.js"));
    const QUrl firstParty(QStringLiteral("https://page.stress.example/"));
    QVERIFY(client.decide(blockedUrl, firstParty, 0).block);
    QVERIFY(!client.decide(cleanUrl, firstParty, 0).block);

    StressRun run;
    run.start(&client);

    // GUI-thread churn: alternate between a small and a large allowlist
    // of UNRELATED hosts, publishing each state the production way.
    QStringList big;
    big.reserve(120);
    for (int i = 0; i < 120; ++i)
        big.append(QStringLiteral("churn-%1.example").arg(i));
    const QStringList small{ QStringLiteral("churn-0.example") };
    QElapsedTimer phase;
    phase.start();
    int publications = 0;
    while (phase.elapsed() < kPhaseMs) {
        config.setAdBlockAllowlist((publications % 2) ? big : small);
        client.refreshConfigCache();
        ++publications;
        // Original: QTest::qWait(2). On Windows the sleep granularity is
        // the ~15.6 ms system timer tick, which alone caps the phase at
        // ~100 cycles — right at the assertion floor and below it under
        // load (runs 8/11/13). A scheduler yield keeps the intent (give
        // the hammer threads the CPU on a small box) without depending
        // on wall-clock timer resolution; the phase duration itself is
        // measured by QElapsedTimer, which is not.
        QThread::yieldCurrentThread();
    }

    const quint64 iterations = run.finish();
    QVERIFY2(iterations > 100,
             qPrintable(QStringLiteral("harness starved: %1 iterations")
                            .arg(iterations)));
    QCOMPARE(run.result.blockedUrlMisses.load(), 0);
    QCOMPARE(run.result.cleanUrlBlocks.load(), 0);
    // Same churn FLOOR (not a performance budget) as the toggle phase:
    // with the registry-backed native QSettings on Windows CI hardware
    // a setAdBlockAllowlist + refreshConfigCache cycle (the big variant
    // republishes a 120-host list) costs far more than the INI file on
    // the Linux runners the 100 was tuned on. 25 keeps the churn intent
    // (dozens of real publications interleaved with the hammers); the
    // invariants are the unchanged gates above.
    QVERIFY(publications > 25);
}

void TestConcurrency::decideDuringReloadChurn()
{
    m_listPath = writeStressList(m_dir.filePath("lists-b"));
    QVERIFY(!m_listPath.isEmpty());
    AppConfig config(newIniPath());
    config.setCustomFilterLists({ m_listPath });
    AdBlockClient client(config);
    client.reload();

    StressRun run;
    run.start(&client);

    // GUI-thread churn: full reload cycles — parse + engine rebuild +
    // backend pointer swap, the heaviest publication path decide() faces.
    QElapsedTimer phase;
    phase.start();
    int reloads = 0;
    while (phase.elapsed() < kPhaseMs) {
        client.reload();
        ++reloads;
    }

    const quint64 iterations = run.finish();
    QVERIFY2(iterations > 100,
             qPrintable(QStringLiteral("harness starved: %1 iterations")
                            .arg(iterations)));
    QCOMPARE(run.result.blockedUrlMisses.load(), 0);
    QCOMPARE(run.result.cleanUrlBlocks.load(), 0);
    QVERIFY(reloads > 1);
}

void TestConcurrency::decideDuringEnabledToggles()
{
    m_listPath = writeStressList(m_dir.filePath("lists-c"));
    QVERIFY(!m_listPath.isEmpty());
    AppConfig config(newIniPath());
    config.setCustomFilterLists({ m_listPath });
    AdBlockClient client(config);
    client.reload();

    StressRun run;
    run.start(&client);

    // GUI-thread churn: enable/disable flips, published the production
    // way. The blocked host's answer legitimately follows the flag
    // (both states are legal mid-churn), but the CLEAN host must stay
    // allowed in both states: only a torn read could ever block it.
    QElapsedTimer phase;
    phase.start();
    int toggles = 0;
    while (phase.elapsed() < kPhaseMs) {
        config.setAdBlockEnabled(toggles % 2 == 0);
        client.refreshConfigCache();
        ++toggles;
        // Same Windows timer-granularity fix as the allowlist phase
        // above: a scheduler yield instead of a 2 ms sleep that the
        // system timer turns into a ~15.6 ms one.
        QThread::yieldCurrentThread();
    }

    const quint64 iterations = run.finish();
    QVERIFY2(iterations > 100,
             qPrintable(QStringLiteral("harness starved: %1 iterations")
                            .arg(iterations)));
    QCOMPARE(run.result.cleanUrlBlocks.load(), 0);
    // And back to a known state for anything that follows.
    config.setAdBlockEnabled(true);
    client.refreshConfigCache();
    // The threshold is a churn FLOOR, not a performance budget: it only
    // certifies that the hammer window saw dozens of publication flips —
    // enough to exercise the cross-thread contract this suite pins. The
    // invariants above (cleanUrlBlocks == 0, iterations > 100) are the
    // real gates and are unchanged.
    QVERIFY(toggles > 25);
}

QTEST_MAIN(TestConcurrency)
#include "tst_concurrency.moc"
