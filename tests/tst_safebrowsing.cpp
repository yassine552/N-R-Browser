// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
// Unit + integration tests for NØR Safe Browsing (website-category
// blocking): the compact immutable domain index (DomainSet), host
// normalization and subdomain-safe matching (DomainCategoryMatcher —
// including IDN/punycode, trailing dots and false-positive guarantees),
// list parsing/plausibility validation (DomainListManager), the thread-
// safe policy/decision facade (SafeBrowsingEngine — toggles, whitelist
// precedence, custom rules, statistics persistence), the SQLite-backed
// database lifecycle (seed import, remote updates against the local test
// server, corrupt-download rejection, fail-safe rollback) and
// micro-benchmarks for the v1.3 performance budget (< 1 ms per lookup,
// compact per-domain memory).
#include <QtTest>

#include <core/AppConfig.h>
#include <core/Paths.h>
#include <safebrowsing/DomainCategoryMatcher.h>
#include <safebrowsing/DomainListManager.h>
#include <safebrowsing/DomainSet.h>
#include <safebrowsing/SafeBrowsingEngine.h>

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>
#include <QApplication>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>

#include <atomic>

#include <qglobal.h>

using namespace SafeBrowsing;

namespace {
// A deterministic index for engine tests: three category entries plus a
// multi-category host. Emitted DIRECTLY as the shared refcounted pointer
// (one refcount group however many engines receive it — no raw-pointer
// re-wrapping, no double free).
QSharedPointer<const DomainSet> makeTestIndex()
{
    DomainSet::Builder builder;
    builder.add(DomainCategoryMatcher::normalizeHost(
                    QStringLiteral("blocked-adult.example")), AdultContent);
    builder.add(DomainCategoryMatcher::normalizeHost(
                    QStringLiteral("blocked-casino.example")), Gambling);
    builder.add(DomainCategoryMatcher::normalizeHost(
                    QStringLiteral("blocked-bets.example")), SportsBetting);
    builder.add(DomainCategoryMatcher::normalizeHost(
                    QStringLiteral("multi.example")), AdultContent | Gambling);
    builder.add(DomainCategoryMatcher::normalizeHost(
                    QStringLiteral("xn--mnchen-3ya.example")), AdultContent);
    return DomainSet::build(builder);
}
} // namespace

class TestSafeBrowsing : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    // ---- DomainSet -------------------------------------------------------
    void domainSetBuildLookupAndPayloads();
    void domainSetEmptyBehaviour();
    void domainSetLongNeedleNeverReadsPastArena();
    void domainSetBuilderRejectsOversizedDomains();

    // ---- DomainCategoryMatcher -------------------------------------------
    void normalizeHostVariants();
    void normalizeHostRejectsJunk();
    void listEntriesRejectWholeSuffixes();
    void hostMatchingSubdomainWalk();
    void hostMatchingHasNoFalsePositives();
    void hostMatchingWalkLimit();

    // ---- DomainListManager: pure helpers ----------------------------------
    void parseDomainListFormats();
    void plausibleListValidation();
    void plausibilityScanIsBoundedAndCheap();
    void cheapValidationRejectsBadShapes();
    void sourcesJsonParsing();

    // ---- SafeBrowsingEngine -------------------------------------------------
    void engineSchemeGating();
    void engineCustomRulesAndCategoryToggles();
    void unrelatedSettingsTogglesDoNotRebuildMergedSet();
    void engineWhitelistWinsOverEverything();
    void enginePrimaryCategoryPriority();
    void engineIdnMatching();
    void engineDisabledMasterSwitch();
    void engineStatsPersistAcrossRestart();
    void noteBlockedEmitsFromStatsFlushOnly();
    void engineBlockedPageUrlShape();

    // ---- DomainListManager: database lifecycle (local test server) ----------
    void initializeSeedsAndBuildsIndex();
    void goodUpdateCommitsAndRebuilds();
    void corruptUpdateIsRejected();
    void junkyUpdateIsRejectedByWorker();
    void failedUpdateKeepsPreviousDatabase();

    // ---- MEM-03: deterministic manager shutdown -----------------------------
    void managerShutdownDuringIndexBuildIsDeterministic();

    // ---- v1.3 performance budget ---------------------------------------------
    void benchmarkLookupLatency();
    void indexBuildTimeAndMemory();

private:
    QString startServer();
    void removeDatabase();
    void runUpdateAndWait(DomainListManager &manager, int expectedChanged,
                          int expectedFailed);
    AppConfig *newIsolatedConfig();

    static int s_counter;
    QTemporaryDir m_dir;
    QProcess m_server;
    QString m_baseUrl;
};

int TestSafeBrowsing::s_counter = 0;

void TestSafeBrowsing::initTestCase()
{
    // Isolated application-data tree for every test (the Safe Browsing
    // SQLite database lives under Paths::appDataDir()).
    qputenv("XDG_DATA_HOME", m_dir.filePath("data").toUtf8());
    qputenv("XDG_CACHE_HOME", m_dir.filePath("cache").toUtf8());
    qputenv("XDG_CONFIG_HOME", m_dir.filePath("config").toUtf8());
    QDir().mkpath(m_dir.filePath("data"));
    QDir().mkpath(m_dir.filePath("cache"));
    QDir().mkpath(m_dir.filePath("config"));

    m_baseUrl = startServer();
    QVERIFY(!m_baseUrl.isEmpty());
}

void TestSafeBrowsing::cleanupTestCase()
{
    if (m_server.state() == QProcess::Running) {
        m_server.terminate();
        if (!m_server.waitForFinished(3000))
            m_server.kill();
    }
}

QString TestSafeBrowsing::startServer()
{
    // Free port, then the python fixture server on it (like tst_filterlists).
    QTcpServer probe;
    probe.listen(QHostAddress::LocalHost);
    const quint16 port = probe.serverPort();
    probe.close();

    const QString script = QDir(QLatin1String(NOR_FIXTURES_DIR))
                               .filePath(QStringLiteral("../scripts/testserver.py"));
    if (!QFile::exists(script))
        return QString();
    m_server.start(
#ifdef Q_OS_WIN
                    QStringLiteral("python"),
#else
                    QStringLiteral("python3"),
#endif
                   QStringList() << script << QString::number(port));
    if (!m_server.waitForStarted(5000))
        return QString();
    for (int i = 0; i < 50; ++i) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        if (socket.waitForConnected(200)) {
            socket.disconnectFromHost();
            return QStringLiteral("http://127.0.0.1:%1").arg(port);
        }
        QTest::qWait(100);
    }
    return QString();
}

void TestSafeBrowsing::removeDatabase()
{
    QDir dir(Paths::safeBrowsingDir());
    for (const QFileInfo &entry : dir.entryInfoList(QDir::Files))
        QFile::remove(entry.absoluteFilePath());
}

AppConfig *TestSafeBrowsing::newIsolatedConfig()
{
    return new AppConfig(m_dir.filePath(
        QStringLiteral("sb-config-%1.ini").arg(++s_counter)));
}

void TestSafeBrowsing::runUpdateAndWait(DomainListManager &manager,
                                        int expectedChanged, int expectedFailed)
{
    QSignalSpy spy(&manager, &DomainListManager::updateFinished);
    manager.updateNow();
    QVERIFY(spy.wait(20000));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(), expectedChanged);
    QCOMPARE(spy.at(0).at(1).toInt(), expectedFailed);
    // The index rebuild is queued behind the commit; give the worker a
    // moment and process delivery events.
    QTest::qWait(300);
}

// ----------------------------------------------------------- DomainSet ----

void TestSafeBrowsing::domainSetBuildLookupAndPayloads()
{
    QVector<DomainSet::Entry> entries;
    entries.append({ QByteArrayLiteral("example.com"), AdultContent });
    entries.append({ QByteArrayLiteral("media.example.com"), Gambling });
    entries.append({ QByteArrayLiteral("example.com"), SportsBetting }); // dup
    const QSharedPointer<const DomainSet> set = DomainSet::build(entries);

    QCOMPARE(set->count(), 2);
    quint8 payload = 0;
    QVERIFY(set->lookup("example.com", &payload));
    // Duplicate entries OR-merge their category payloads.
    QCOMPARE(payload, quint8(AdultContent | SportsBetting));
    QVERIFY(set->lookup("media.example.com", &payload));
    QCOMPARE(payload, quint8(Gambling));
    QVERIFY(!set->lookup("nothere.example"));
    QVERIFY(!set->lookup(QByteArray()));            // empty never matches
    QVERIFY(!set->lookup("com"));                    // superdomain never matches
    QVERIFY(set->memoryEstimate() > 0);
    QCOMPARE(set->entries().size(), 2);              // full iteration
}

void TestSafeBrowsing::domainSetEmptyBehaviour()
{
    const QSharedPointer<const DomainSet> empty = DomainSet::build(QVector<DomainSet::Entry>());
    QCOMPARE(empty->count(), 0);
    QVERIFY(empty->isEmpty());
    QVERIFY(!empty->lookup("example.com"));
    DomainSet::Builder builder;                       // nothing added
    const QSharedPointer<const DomainSet> alsoEmpty = DomainSet::build(builder);
    QVERIFY(alsoEmpty->isEmpty());
    // "no data" must read as "nothing blocked", never "block everything".
}

void TestSafeBrowsing::domainSetLongNeedleNeverReadsPastArena()
{
    // MEM-02 regression: a needle far longer than a stored entry must
    // never read past the arena allocation. The old probe compared
    // candidate[length] (the NEEDLE's length, up to ~250+) before
    // proving the read was in-bounds; with one short entry at the very
    // end of the arena ("ab.cd\0" = a 6-byte allocation) every
    // colliding probe walked straight into ASan's redzone.
    DomainSet::Builder builder;
    builder.add(QByteArrayLiteral("ab.cd"), AdultContent);
    const QSharedPointer<const DomainSet> set = DomainSet::build(builder);
    QCOMPARE(set->count(), 1);

    // count == 1 => capacity == 2 => any needle hashes to one of two
    // slots, one of which holds the entry. Across these deterministic
    // variants roughly half must collide with the stored slot, so the
    // pre-fix over-read is exercised deterministically (stable hashes),
    // and provably under ASan.
    for (int variant = 0; variant < 64; ++variant) {
        const qsizetype length = 200 + variant;      // covers 250..253 and beyond
        QByteArray needle(length, char('a' + (variant % 26)));
        needle[int(length / 2)] = '.';             // domain-ish variety
        QVERIFY(!set->lookup(needle));
    }
    // Longer-than-representation-limit needle: refused outright (can
    // never equal a stored entry, all of which are <= the limit).
    QVERIFY(!set->lookup(QByteArray(300, 'x')));
    QVERIFY(!set->lookup(QByteArray(60000, 'y')));
    // 65536 = DomainSet's quint16 representation limit + 1.
    QVERIFY(!set->lookup(QByteArray(65536, 'z')));
    // The stored entry itself still matches, unchanged.
    quint8 payload = 0;
    QVERIFY(set->lookup("ab.cd", &payload));
    QCOMPARE(payload, quint8(AdultContent));
}

void TestSafeBrowsing::domainSetBuilderRejectsOversizedDomains()
{
    // Representation limit: stored lengths live in a quint16 parallel
    // array. Domains longer than the limit can never equal a
    // normalized request host (<= 253 chars), so they are dropped at
    // collection time instead of corrupting the length table.
    DomainSet::Builder builder;
    // 65536 = DomainSet's quint16 representation limit + 1: dropped at
    // collection time (can never equal a normalized request host).
    builder.add(QByteArray(65536, 'a'), AdultContent);
    builder.add(QByteArrayLiteral("ok.example"), Gambling);
    const QSharedPointer<const DomainSet> set = DomainSet::build(builder);
    QCOMPARE(set->count(), 1);
    quint8 payload = 0;
    QVERIFY(set->lookup("ok.example", &payload));
    QCOMPARE(payload, quint8(Gambling));
}

// ------------------------------------------------------------- matcher ----

void TestSafeBrowsing::normalizeHostVariants()
{
    const QByteArray reference = QByteArrayLiteral("example.com");
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral("example.com")),
             reference);
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral("EXAMPLE.COM")),
             reference);
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral("  Example.Com  ")),
             reference);
    // Trailing dot ("example.com." is a legal spelling of the same host).
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral("example.com.")),
             reference);
    // Leading dot (list formats often write ".example.com").
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral(".example.com")),
             reference);
    // IDN: unicode, already-ACE and mixed case all converge on one ACE form.
    const QByteArray ace = QByteArrayLiteral("xn--mnchen-3ya.de");
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral("münchen.de")), ace);
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QStringLiteral("MÜNCHEN.DE")), ace);
    QCOMPARE(DomainCategoryMatcher::normalizeHost(QString::fromLatin1(ace)), ace);
}

void TestSafeBrowsing::normalizeHostRejectsJunk()
{
    using M = DomainCategoryMatcher;
    QVERIFY(M::normalizeHost(QString()).isEmpty());
    QVERIFY(M::normalizeHost(QStringLiteral("   ")).isEmpty());
    QVERIFY(M::normalizeHost(QStringLiteral("localhost")).isEmpty());      // no dot
    QVERIFY(M::normalizeHost(QStringLiteral("-bad.example")).isEmpty());    // leading hyphen
    QVERIFY(M::normalizeHost(QStringLiteral("bad-.example")).isEmpty());   // trailing hyphen
    QVERIFY(M::normalizeHost(QStringLiteral("under_score.example")).isEmpty());
    QVERIFY(M::normalizeHost(QStringLiteral("exa mple.com")).isEmpty());    // space inside
    QVERIFY(M::normalizeHost(QStringLiteral("http://example.com")).isEmpty()); // scheme junk
    // Label > 63 chars and host > 253 chars are both refused.
    QVERIFY(M::normalizeHost(QString(64, QLatin1Char('a')) + QStringLiteral(".example")).isEmpty());
    QString longHost;
    for (int i = 0; i < 40; ++i)
        longHost += QStringLiteral("aaaaaaaaaa.");
    QVERIFY(M::normalizeHost(longHost).isEmpty());
}

void TestSafeBrowsing::listEntriesRejectWholeSuffixes()
{
    using M = DomainCategoryMatcher;
    // A hostile or erroneous list entry must not be able to deny-service a
    // whole registry suffix; ordinary hosts are unaffected by the guard.
    QVERIFY(M::normalizeHost(QStringLiteral("co.uk"), true).isEmpty());
    QVERIFY(M::normalizeHost(QStringLiteral("com.au"), true).isEmpty());
    QVERIFY(!M::normalizeHost(QStringLiteral("site.co.uk"), true).isEmpty());
    QVERIFY(!M::normalizeHost(QStringLiteral("co.uk.example"), true).isEmpty());
    // As a HOST (not a list entry), the suffix shape stays legal.
    QVERIFY(!M::normalizeHost(QStringLiteral("co.uk")).isEmpty());
}

void TestSafeBrowsing::hostMatchingSubdomainWalk()
{
    DomainSet::Builder builder;
    builder.add(QByteArrayLiteral("example.com"), AdultContent);
    builder.add(QByteArrayLiteral("deep.media.example"), Gambling);
    const QSharedPointer<const DomainSet> set = DomainSet::build(builder);
    using M = DomainCategoryMatcher;

    const QByteArray host = M::normalizeHost(QStringLiteral("images.media.example.com"));
    QVERIFY(!host.isEmpty());
    quint8 payload = 0;
    // The walk covers the host itself and its ancestors, most specific
    // first: images.media.example.com -> media.example.com -> example.com.
    QVERIFY(M::hostMatches(set, host, &payload));
    QCOMPARE(payload, quint8(AdultContent));
    // Direct hit.
    QVERIFY(M::hostMatches(set, QByteArrayLiteral("deep.media.example"), &payload));
    QCOMPARE(payload, quint8(Gambling));
    // Subdomains of a listed host inherit the block.
    QVERIFY(M::hostMatches(set, M::normalizeHost(QStringLiteral("x.deep.media.example"))));
}

void TestSafeBrowsing::hostMatchingHasNoFalsePositives()
{
    DomainSet::Builder builder;
    builder.add(QByteArrayLiteral("example.com"), AdultContent);
    const QSharedPointer<const DomainSet> set = DomainSet::build(builder);
    using M = DomainCategoryMatcher;
    // Exact-match lookups only: a host merely CONTAINING or SHARING A
    // SUFFIX with a listed domain can never match (no substring
    // semantics anywhere).
    QVERIFY(!M::hostMatches(set, QByteArrayLiteral("notexample.com")));
    QVERIFY(!M::hostMatches(set, QByteArrayLiteral("example.com.evil.org")));
    QVERIFY(!M::hostMatches(set, QByteArrayLiteral("example.company")));
    QVERIFY(!M::hostMatches(set, QByteArrayLiteral("com.example")));
    // A listed SUBDOMAIN never blocks its PARENT (superdomain).
    DomainSet::Builder sub;
    sub.add(QByteArrayLiteral("only.sub.example"), AdultContent);
    const QSharedPointer<const DomainSet> subSet = DomainSet::build(sub);
    QVERIFY(!M::hostMatches(subSet, QByteArrayLiteral("example")));
    QVERIFY(!M::hostMatches(subSet, QByteArrayLiteral("other.example")));
}

void TestSafeBrowsing::hostMatchingWalkLimit()
{
    // The label walk is capped (kMaxLabelWalk = 8) so a pathological host
    // cannot loop long: an entry 9+ labels below the queried host is not
    // reachable — by design, entries that deep are list mistakes anyway.
    QString deep = QStringLiteral("host.example");
    for (int i = 0; i < DomainCategoryMatcher::kMaxLabelWalk + 3; ++i)
        deep.prepend(QStringLiteral("l%1.").arg(i));
    DomainSet::Builder builder;
    builder.add(DomainCategoryMatcher::normalizeHost(QStringLiteral("host.example")),
               AdultContent);
    const QSharedPointer<const DomainSet> set = DomainSet::build(builder);
    QVERIFY(!DomainCategoryMatcher::hostMatches(set, deep.toUtf8()));
    // Within the cap the match still works.
    QString within = QStringLiteral("a.b.host.example");
    QVERIFY(DomainCategoryMatcher::hostMatches(set, within.toUtf8()));
}

// ------------------------------------------------------- manager helpers --

void TestSafeBrowsing::parseDomainListFormats()
{
    const QByteArray plain = QByteArrayLiteral(
        "# comment\n"
        "\n"
        "example.com\n"
        "  other.example  \r\n"
        ".dotted.example\n"
        "!adblock-style comment\n");
    int rejected = 0;
    const QVector<QByteArray> parsed = DomainListManager::parseDomainList(plain, &rejected);
    QCOMPARE(parsed.size(), 3);
    QVERIFY(parsed.contains(QByteArrayLiteral("example.com")));
    QVERIFY(parsed.contains(QByteArrayLiteral("other.example")));
    QVERIFY(parsed.contains(QByteArrayLiteral("dotted.example")));
    QCOMPARE(rejected, 2);                       // '#' and '!' comment lines

    // hosts format: the domain is the LAST token of each line.
    const QByteArray hosts = QByteArrayLiteral(
        "127.0.0.1 localhost\n"
        "0.0.0.0 ads.example # inline comment\n"
        "0.0.0.0 tracker.example\n");
    const QVector<QByteArray> hostsParsed = DomainListManager::parseDomainList(hosts);
    QCOMPARE(hostsParsed.size(), 2);
    QVERIFY(hostsParsed.contains(QByteArrayLiteral("ads.example")));
    QVERIFY(hostsParsed.contains(QByteArrayLiteral("tracker.example")));

    // Junk lines are counted, not fatal.
    int junkRejected = 0;
    DomainListManager::parseDomainList(QByteArrayLiteral("not a host\n???"), &junkRejected);
    QCOMPARE(junkRejected, 2);
}

void TestSafeBrowsing::plausibleListValidation()
{
    // A plausible plain-domain list (>= 256 bytes, mostly domain-like
    // lines, UTF-8, not an HTML error page).
    QString good = QStringLiteral("# NOR category list\n");
    for (int i = 0; i < 60; ++i)
        good += QStringLiteral("entry-%1.sb-test.example\n").arg(i);
    QVERIFY(DomainListManager::isPlausibleCategoryList(good.toUtf8()));

    // hosts format is plausible too.
    QString hosts = QStringLiteral("# hosts\n");
    for (int i = 0; i < 60; ++i)
        hosts += QStringLiteral("0.0.0.0 entry-%1.sb-test.example\n").arg(i);
    QVERIFY(DomainListManager::isPlausibleCategoryList(hosts.toUtf8()));

    // Refusals: too small, too big, binary garbage, non-UTF-8, HTML
    // error pages, and a file without enough domain-like lines.
    QVERIFY(!DomainListManager::isPlausibleCategoryList(QByteArrayLiteral("small")));
    QVERIFY(!DomainListManager::isPlausibleCategoryList(QByteArray(65 * 1024 * 1024, 'a')));
    QByteArray binary(2048, '\0');
    QVERIFY(!DomainListManager::isPlausibleCategoryList(binary));
    QVERIFY(!DomainListManager::isPlausibleCategoryList(
        QByteArrayLiteral("<html><head><title>503</title></head><body>Upstream "
                          "unavailable Upstream unavailable Upstream unavailable "
                          "Upstream unavailable</body></html>")));
    QString noDomains;
    for (int i = 0; i < 60; ++i)
        noDomains += QStringLiteral("random prose line number %1\n").arg(i);
    QVERIFY(!DomainListManager::isPlausibleCategoryList(noDomains.toUtf8()));
}

void TestSafeBrowsing::plausibilityScanIsBoundedAndCheap()
{
    // CPU-01: the GUI-thread validation pair called from
    // onReplyFinished (isPlausibleCategoryList + countCandidateLines)
    // must stay a bounded, allocation-free byte scan. 10 MB / ~500k
    // lines of plausible content; the old shape (full fromUtf8 +
    // split + a full parseDomainList just to read .size()) cost seconds
    // of GUI-thread CPU per list of this size.
    QByteArray list;
    list.reserve(10 * 1024 * 1024 + 4096);
    list.append("# NOR category list\n");
    for (int i = 0; list.size() < 10 * 1024 * 1024; ++i)
        list.append("entry-" + QByteArray::number(i)
                    + ".sb-test.example\n");

    QElapsedTimer timer;
    timer.start();
    const bool plausible = DomainListManager::isPlausibleCategoryList(list);
    const int candidates = DomainListManager::countCandidateLines(list, 25);
    const qint64 elapsed = timer.elapsed();
    qInfo("plausibilityScanIsBoundedAndCheap: %lld kB in %lld ms (plausible=%d, "
          "candidates=%d)", qint64(list.size() / 1024), elapsed,
          int(plausible), candidates);
    QVERIFY(plausible);
    QCOMPARE(candidates, 25);              // bounded: stops at stopAt
    // Budget: 250 ms is >= 10x the Release measurement (~15 ms) with
    // headroom for the ~5-10x ASan/UBSan instrumentation slowdown of
    // the byte loops (the old path measured SECONDS in Release - see
    // P1_IMPLEMENTATION_REPORT.md for the before/after numbers).
    QVERIFY2(elapsed < 250,
             qPrintable(QStringLiteral("plausibility scan of 10 MB took %1 ms")
                            .arg(elapsed)));
}

void TestSafeBrowsing::cheapValidationRejectsBadShapes()
{
    using DLM = DomainListManager;
    // Audit CPU-01 requirement: implausible lists are still rejected -
    // now by the cheap byte scans instead of the full-text decode.

    // HTML error page large enough to clear the size gate.
    QByteArray html = QByteArrayLiteral(
        "<html><head><title>503</title></head><body>Upstream unavailable");
    html.append(QByteArray(512, ' '));
    html.append("</body></html>");
    QVERIFY(!DLM::isPlausibleCategoryList(html));

    // Valid-size payload that is not UTF-8 (0xC3 0x28 is never legal).
    QByteArray notUtf8(512, 'a');
    notUtf8[256] = char(0xC3);
    notUtf8[257] = char(0x28);
    QVERIFY(!DLM::isPlausibleCategoryList(notUtf8));

    // A literal encoded U+FFFD inside otherwise valid UTF-8.
    QByteArray withReplacement(512, 'a');
    withReplacement[256] = char(0xEF);
    withReplacement[257] = char(0xBF);
    withReplacement[258] = char(0xBD);
    QVERIFY(!DLM::isPlausibleCategoryList(withReplacement));

    // Plausible tiny list with only 3 domain lines: passes the
    // structural plausibility scan (100% domain-like), but the cheap
    // candidate-line bound (< kMinListEntries = 25) rejects it on the
    // GUI thread without parsing it.
    QByteArray tiny;
    tiny.reserve(512);
    tiny.append("# NOR tiny list\n");
    for (int i = 0; i < 3; ++i) {
        tiny.append("entry-" + QByteArray::number(i)
                    + ".sb-test.example\n");
    }
    while (tiny.size() < 300)
        tiny.append("# padding padding padding\n");
    QVERIFY(DLM::isPlausibleCategoryList(tiny));
    QCOMPARE(DLM::countCandidateLines(tiny, 25), 3);

    // The /sb-junky shape: every line domain-like (passes plausibility),
    // enough candidate lines (passes the GUI gate), but only 5 valid
    // domains after normalization - the WORKER's authoritative parse
    // rejects it (junkyUpdateIsRejectedByWorker covers it end to end).
    QByteArray junky;
    junky.append("# NOR test list: junky\n");
    for (int i = 0; i < 5; ++i)
        junky.append("junky-" + QByteArray::number(i)
                    + ".sb-test.example\n");
    for (int i = 0; i < 40; ++i)
        junky.append(".co.uk\n");
    QVERIFY(DLM::isPlausibleCategoryList(junky));
    QCOMPARE(DLM::countCandidateLines(junky, 25), 25);
}

void TestSafeBrowsing::sourcesJsonParsing()
{
    const QHash<QString, QStringList> sources = DomainListManager::sourcesFromJson(
        QStringLiteral("{\"adult_content\":[\"https://a.example/l\"],"
                       "\"gambling\":[\"https://b.example/l\",\"https://c.example/l\"],"
                       "\"ignored-because-not-array\":\"x\"}"));
    QCOMPARE(sources.size(), 2);
    QCOMPARE(sources.value(QStringLiteral("adult_content")).size(), 1);
    QCOMPARE(sources.value(QStringLiteral("gambling")).size(), 2);
    QVERIFY(DomainListManager::sourcesFromJson(QStringLiteral("{broken")).isEmpty());
    QVERIFY(DomainListManager::sourcesFromJson(QStringLiteral("[]")).isEmpty());
    QVERIFY(DomainListManager::sourcesFromJson(QString()).isEmpty());
}

// --------------------------------------------------------------- engine ----

void TestSafeBrowsing::engineSchemeGating()
{
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());

    // Website schemes only: internal pages, files and data are never
    // evaluated (out of scope BY CONSTRUCTION, not by list content).
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("nor://blocked?d=x&c=adult_content"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("nor://newtab/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("file:///etc/passwd"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("about:blank"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("data:text/html,hi"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("ftp://blocked-adult.example/x"))).blocked);
    // A malformed URL with no host cannot match anything.
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://"))).blocked);
    delete config;
}

void TestSafeBrowsing::engineCustomRulesAndCategoryToggles()
{
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());

    // All three category toggles ON (defaults): every category blocks,
    // exact domain and subdomains.
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("http://www.blocked-adult.example/x"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-casino.example/"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-bets.example/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://allowed.example/"))).blocked);

    // Category granularity: turning ONE category off un-blocks exactly
    // that category (matches the Settings checkboxes one by one).
    config->setSafeBrowsingBlockAdultContent(false);
    engine.refreshPolicy();
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-casino.example/"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-bets.example/"))).blocked);
    config->setSafeBrowsingBlockAdultContent(true);
    config->setSafeBrowsingBlockGambling(false);
    engine.refreshPolicy();
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://blocked-casino.example/"))).blocked);
    config->setSafeBrowsingBlockSportsBetting(false);
    engine.refreshPolicy();
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://blocked-bets.example/"))).blocked);

    // Custom rules block under the master switch with every category
    // toggle off (they are their own category).
    config->setSafeBrowsingBlockSportsBetting(true);
    config->setSafeBrowsingCustomBlocked({ QStringLiteral("forbidden.example") });
    engine.refreshPolicy();
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://forbidden.example/"))).blocked);
    QCOMPARE(engine.evaluate(QUrl(QStringLiteral("https://forbidden.example/"))).category,
             quint8(CustomBlocked));
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://sub.forbidden.example/x"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://notforbidden.example/"))).blocked);
    delete config;
}

void TestSafeBrowsing::unrelatedSettingsTogglesDoNotRebuildMergedSet()
{
    // CPU-02: every AppConfig::changed used to re-merge the whole
    // category index into a fresh merged set (measured 56-60 ms at the
    // real 127k-entry scale on the audit machine) - including unrelated
    // toggles and the window-geometry save at window close. The memo
    // keys on (category index instance, custom rules); policy-bit-only
    // refreshes must reuse the merged set, while a custom-rule edit or
    // a new index must still rebuild from raw inputs.
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    const int afterCtor = engine.mergedRebuildCount();  // ctor publishes once

    // Publish a real-scale index: the rebuild the memo must skip.
    DomainSet::Builder builder;
    for (int i = 0; i < 127000; ++i)
        builder.add(QByteArrayLiteral("entry-") + QByteArray::number(i)
                        + QByteArrayLiteral(".sb-test.example"), AdultContent);
    const QSharedPointer<const DomainSet> bigIndex = DomainSet::build(builder);
    QElapsedTimer t;
    t.start();
    emit lists.categoriesReady(bigIndex);
    const qint64 rebuildMs = t.restart();
    QCOMPARE(engine.mergedRebuildCount(), afterCtor + 1);
    QVERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://entry-5.sb-test.example/"))).blocked);

    // 20 unrelated toggles, each mirroring the production trigger
    // (AppConfig::changed -> BrowserApplication::onSettingsChanged ->
    // engine.refreshPolicy()).
    for (int i = 0; i < 20; ++i) {
        config->setBlockThirdPartyCookies(i % 2 == 0);
        engine.refreshPolicy();
    }
    const qint64 togglesMs = t.elapsed();
    QCOMPARE(engine.mergedRebuildCount(), afterCtor + 1);   // no rebuild
    qInfo("unrelatedSettingsTogglesDoNotRebuildMergedSet: one rebuild %lld ms, "
          "20 memoized toggles %lld ms", rebuildMs, togglesMs);
    // 20 policy-only refreshes must cost less than ONE rebuild
    // (pre-fix the 20 toggles re-merged 20 times, ~20x this budget).
    QVERIFY2(togglesMs < rebuildMs,
             qPrintable(QStringLiteral("20 memoized toggles (%1 ms) must cost less "
                                       "than one rebuild (%2 ms)")
                            .arg(togglesMs).arg(rebuildMs)));
    // Blocking still correct through the toggles.
    QVERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://entry-7.sb-test.example/"))).blocked);

    // Custom-rule edit: rebuild from RAW inputs (memo invalidated).
    config->setSafeBrowsingCustomBlocked(
        QStringList{QStringLiteral("custom-rule.sb-test.example")});
    engine.refreshPolicy();
    QCOMPARE(engine.mergedRebuildCount(), afterCtor + 2);
    QVERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://custom-rule.sb-test.example/"))).blocked);
    QVERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://entry-7.sb-test.example/"))).blocked);

    // Removing the rule: rebuild again, rule gone (no resurrect).
    config->setSafeBrowsingCustomBlocked(QStringList());
    engine.refreshPolicy();
    QCOMPARE(engine.mergedRebuildCount(), afterCtor + 3);
    QVERIFY(!engine.evaluate(
        QUrl(QStringLiteral("https://custom-rule.sb-test.example/"))).blocked);

    // A new index instance: rebuild (new content).
    emit lists.categoriesReady(makeTestIndex());
    QCOMPARE(engine.mergedRebuildCount(), afterCtor + 4);
    QVERIFY(!engine.evaluate(
        QUrl(QStringLiteral("https://entry-7.sb-test.example/"))).blocked);
    QVERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    delete config;
}

void TestSafeBrowsing::engineWhitelistWinsOverEverything()
{
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());
    config->setSafeBrowsingCustomBlocked({ QStringLiteral("blocked-adult.example") });

    // Same host in category list, custom rule AND whitelist: the
    // whitelist wins (subdomains included, IDN-safe).
    config->setSafeBrowsingWhitelist({ QStringLiteral("Blocked-Adult.Example"),
                                        QStringLiteral("münchen.de") });
    engine.refreshPolicy();
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://deep.blocked-adult.example/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://xn--mnchen-3ya.de/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://MÜNCHEN.DE/"))).blocked);
    // Other hosts stay blocked.
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-casino.example/"))).blocked);
    delete config;
}

void TestSafeBrowsing::enginePrimaryCategoryPriority()
{
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());

    // "multi.example" carries adult + gambling: the PRIMARY category is
    // adult (display/priority order adult > gambling > betting > custom)
    // and the full mask is preserved for diagnostics.
    const Decision decision = engine.evaluate(QUrl(QStringLiteral("https://multi.example/")));
    QVERIFY(decision.blocked);
    QCOMPARE(decision.category, quint8(AdultContent));
    QCOMPARE(decision.matchedCategories, quint8(AdultContent | Gambling));

    // With adult off, the same host reports gambling as primary.
    config->setSafeBrowsingBlockAdultContent(false);
    engine.refreshPolicy();
    const Decision second = engine.evaluate(QUrl(QStringLiteral("https://multi.example/")));
    QVERIFY(second.blocked);
    QCOMPARE(second.category, quint8(Gambling));
    delete config;
}

void TestSafeBrowsing::engineIdnMatching()
{
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());   // contains xn--mnchen-3ya.example

    // Every spelling of the same IDN host blocks: unicode, mixed case,
    // punycode — they all normalize to the same ACE bytes.
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://xn--mnchen-3ya.example/"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("http://MÜNCHEN.example:8080/x"))).blocked);
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://sub.xn--mnchen-3ya.example/"))).blocked);
    delete config;
}

void TestSafeBrowsing::engineDisabledMasterSwitch()
{
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());
    config->setSafeBrowsingEnabled(false);
    engine.refreshPolicy();
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    QVERIFY(!engine.evaluate(QUrl(QStringLiteral("https://blocked-casino.example/"))).blocked);
    // Re-enable: full protection is back (toggles are independent).
    config->setSafeBrowsingEnabled(true);
    engine.refreshPolicy();
    QVERIFY(engine.evaluate(QUrl(QStringLiteral("https://blocked-adult.example/"))).blocked);
    delete config;
}

void TestSafeBrowsing::engineStatsPersistAcrossRestart()
{
    auto *config = newIsolatedConfig();
    const QString iniPath = config->filePath();
    {
        DomainListManager lists(*config);
        SafeBrowsingEngine engine(*config, lists);
        engine.noteBlocked(AdultContent);
        engine.noteBlocked(AdultContent);
        engine.noteBlocked(Gambling);
        engine.noteBlocked(CustomBlocked);
        QCOMPARE(engine.blockedTotal(), 4);
        QCOMPARE(engine.blockedForCategory(AdultContent), 2);
        QCOMPARE(engine.blockedForCategory(Gambling), 1);
        QCOMPARE(engine.blockedForCategory(CustomBlocked), 1);
        engine.flushStats();
    }
    // "Restart": a fresh engine over the same settings file resumes with
    // the persisted aggregate counts (counts only — never domains).
    AppConfig reloaded(iniPath);
    DomainListManager lists2(reloaded);
    SafeBrowsingEngine engine2(reloaded, lists2);
    QCOMPARE(engine2.blockedTotal(), 4);
    QCOMPARE(engine2.blockedForCategory(AdultContent), 2);
    engine2.resetStats();
    QCOMPARE(engine2.blockedTotal(), 0);
    delete config;
}

void TestSafeBrowsing::noteBlockedEmitsFromStatsFlushOnly()
{
    // RAM-01: SafeBrowsingEngine::noteBlocked used to emit
    // blockedCountChanged per blocked request from WebEngine's IO
    // thread (its sole consumer is the Settings dialog). The counters
    // stay exact; the notification now rides the 5 s stats-flush timer
    // only, and resetStats keeps its immediate user-initiated emission.
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    QSignalSpy spy(&engine, &SafeBrowsing::SafeBrowsingEngine::blockedCountChanged);
    for (int i = 0; i < 100; ++i)
        engine.noteBlocked(AdultContent);
    engine.noteBlocked(Gambling);
    QCOMPARE(engine.blockedTotal(), 101);   // counters exact at all times
    QCOMPARE(engine.blockedForCategory(AdultContent), 100);
    QCOMPARE(engine.blockedForCategory(Gambling), 1);
    QCOMPARE(spy.count(), 0);              // no per-request emission anymore

    // The periodic flush path (what the 5 s timer calls) is now the
    // emission point: one delivery when the total actually moved.
    QMetaObject::invokeMethod(&engine, "flushStatsTimeout");
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(), 101);
    // No counter movement -> no second emission.
    QMetaObject::invokeMethod(&engine, "flushStatsTimeout");
    QCOMPARE(spy.count(), 1);
    // resetStats keeps its immediate user-initiated emission.
    engine.resetStats();
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.last().at(0).toInt(), 0);
    delete config;
}

void TestSafeBrowsing::engineBlockedPageUrlShape()
{
    const QUrl url = SafeBrowsingEngine::blockedPageUrl(
        QStringLiteral("Blocked-Adult.Example"), AdultContent);
    QVERIFY(SafeBrowsingEngine::isBlockedPageUrl(url));
    QCOMPARE(url.scheme(), QStringLiteral("nor"));
    QCOMPARE(url.host(), QStringLiteral("blocked"));
    const QUrlQuery query(url);
    QCOMPARE(query.queryItemValue(QStringLiteral("d")),
             QStringLiteral("blocked-adult.example"));
    QCOMPARE(query.queryItemValue(QStringLiteral("c")), QStringLiteral("adult_content"));
    // The URL carries ONLY the host + category: no path, no query, no
    // referrer — a blocked https://x/secret?token=1 leaks nothing.
    QVERIFY(!url.toString().contains(QLatin1String("secret")));
    QVERIFY(!url.path().contains(QLatin1Char('/')));

    QVERIFY(!SafeBrowsingEngine::isBlockedPageUrl(QUrl(QStringLiteral("nor://newtab/"))));
    QVERIFY(!SafeBrowsingEngine::isBlockedPageUrl(QUrl(QStringLiteral("https://blocked/"))));

    // A blocked-page URL can never itself evaluate as blocked (the engine
    // only considers http/https/ws/wss): no redirect loops by design.
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    emit lists.categoriesReady(makeTestIndex());
    const Decision pageDecision = engine.evaluate(url);
    QVERIFY(!pageDecision.blocked);
    delete config;
}

// --------------------------------------------------- database lifecycle ----

void TestSafeBrowsing::initializeSeedsAndBuildsIndex()
{
    removeDatabase();
    auto *config = newIsolatedConfig();
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);

    QSignalSpy ready(&lists, &DomainListManager::categoriesReady);
    lists.initialize();
    // First run: the embedded seed lists are imported (source "seed"),
    // the index is built on the worker thread and published; the engine
    // picks it up through its own connection.
    QVERIFY(ready.wait(20000));
    // The seeds contain curated well-known sites: pornhub.com (adult),
    // pokerstars.com (gambling), bet365.com (sports betting).
    QTRY_VERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://www.pornhub.com/"))).blocked);
    QTRY_VERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://pokerstars.com/"))).blocked);
    QTRY_VERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://bet365.com/"))).blocked);
    QTRY_COMPARE(lists.categoryCounts().value(QStringLiteral("adult_content"), 0) > 0, true);
    QTRY_COMPARE(lists.categoryCounts().value(QStringLiteral("gambling"), 0) > 0, true);
    QTRY_COMPARE(lists.categoryCounts().value(QStringLiteral("sports_betting"), 0) > 0, true);
    delete config;
}

void TestSafeBrowsing::goodUpdateCommitsAndRebuilds()
{
    auto *config = newIsolatedConfig();
    config->setSafeBrowsingListSources(QStringLiteral(
        "{\"adult_content\":[\"%1/sb-adult\"],"
        "\"gambling\":[\"%1/sb-gambling\"]}").arg(m_baseUrl));
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    QSignalSpy ready(&lists, &DomainListManager::categoriesReady);
    lists.initialize();
    QVERIFY(ready.wait(20000));

    runUpdateAndWait(lists, 2, 0);
    // The freshly downloaded domains are live (both list formats:
    // plain-domain AND hosts).
    QTRY_VERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://adult-7.sb-test.example/"))).blocked);
    QTRY_VERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://www.gamble-42.sb-test.example/"))).blocked);
    QVERIFY(lists.lastUpdateTime() > 0);
    delete config;
}

void TestSafeBrowsing::corruptUpdateIsRejected()
{
    auto *config = newIsolatedConfig();
    config->setSafeBrowsingListSources(QStringLiteral(
        "{\"adult_content\":[\"%1/sb-corrupt\"]}").arg(m_baseUrl));
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    QSignalSpy ready(&lists, &DomainListManager::categoriesReady);
    lists.initialize();
    QVERIFY(ready.wait(20000));

    // An HTML error page is NOT a category list: nothing is committed.
    runUpdateAndWait(lists, 0, 1);
    QVERIFY(!engine.evaluate(
        QUrl(QStringLiteral("https://gateway.example/"))).blocked);
    QVERIFY(!lists.warnings().isEmpty());
    delete config;
}

void TestSafeBrowsing::junkyUpdateIsRejectedByWorker()
{
    // CPU-01 end-to-end: a list that passes the cheap GUI-thread gates
    // (plausible shape, >= 25 candidate lines) but parses to fewer than
    // kMinListEntries valid domains is rejected by the WORKER's
    // authoritative parse, before any commit. Documented consequence of
    // moving the parse off the GUI thread: the download is queued first
    // (changed=1 in updateFinished) and the rejection arrives
    // asynchronously as a warning - the pre-fix code counted this
    // pathological shape as an immediate GUI-side failure instead, at
    // the cost of parsing every downloaded byte twice on the GUI thread.
    auto *config = newIsolatedConfig();
    config->setSafeBrowsingListSources(QStringLiteral(
        "{\"adult_content\":[\"%1/sb-junky\"]}").arg(m_baseUrl));
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    QSignalSpy ready(&lists, &DomainListManager::categoriesReady);
    lists.initialize();
    QVERIFY(ready.wait(20000));

    runUpdateAndWait(lists, 1, 0);
    // The worker rejection surfaces as a warning; nothing was committed.
    QTRY_VERIFY_WITH_TIMEOUT(!lists.warnings().isEmpty(), 10000);
    QVERIFY(lists.warnings().join(QLatin1Char(' '))
                .contains(QLatin1String("rejected")));
    // None of the 5 valid domains leaked into the index either: the
    // whole source update is atomic - all rows or no rows.
    QVERIFY(!engine.evaluate(
        QUrl(QStringLiteral("https://junky-0.sb-test.example/"))).blocked);
    delete config;
}

void TestSafeBrowsing::failedUpdateKeepsPreviousDatabase()
{
    auto *config = newIsolatedConfig();
    config->setSafeBrowsingListSources(QStringLiteral(
        "{\"adult_content\":[\"%1/sb-adult\"]}").arg(m_baseUrl));
    DomainListManager lists(*config);
    SafeBrowsingEngine engine(*config, lists);
    QSignalSpy ready(&lists, &DomainListManager::categoriesReady);
    lists.initialize();
    QVERIFY(ready.wait(20000));
    runUpdateAndWait(lists, 1, 0);
    QTRY_VERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://adult-3.sb-test.example/"))).blocked);

    // Network failure (dead port): the failed run changes nothing and the
    // previously committed database keeps protecting.
    config->setSafeBrowsingListSources(QStringLiteral(
        "{\"adult_content\":[\"http://127.0.0.1:9/dead\"]}"));
    runUpdateAndWait(lists, 0, 1);
    QVERIFY(engine.evaluate(
        QUrl(QStringLiteral("https://adult-3.sb-test.example/"))).blocked);
    delete config;
}

// ---------------------------------------- MEM-03: deterministic shutdown --

void TestSafeBrowsing::managerShutdownDuringIndexBuildIsDeterministic()
{
    // MEM-03 (audit §3): ~DomainListManager used to be quit()+wait(5000)
    // with NO way to stop an in-flight buildIndex(). On target hardware
    // a 100k+ row read + build can outlast the 5 s wait, and a timed-out
    // QThread destructor on a running thread is fatal. The fix: the
    // worker's buildIndex() checks a cancellation flag every 4096 rows
    // (the probe below makes the check deterministic in this test) and
    // publishes nothing when cancelled, so shutdown is bounded by the
    // current query batch.
    removeDatabase();

    // Seed the database directly with enough rows that the build is
    // provably mid-loop when the probe fires (schema identical to the
    // worker's CREATE TABLE IF NOT EXISTS, which then just finds it).
    const QString dbPath = Paths::safeBrowsingDbPath();
    QVERIFY(QDir().mkpath(QFileInfo(dbPath).absolutePath()));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(
            QStringLiteral("QSQLITE"), QStringLiteral("sb-shutdown-seed"));
        db.setDatabaseName(dbPath);
        QVERIFY2(db.open(), qPrintable(db.lastError().text()));
        {
            // Throwaway fixture data: skip the fsync at commit. The
            // native stack dump of the hang (run-11 diagnostics) pins the
            // main thread inside KERNELBASE!FlushFileBuffers from the
            // sqlite commit of this 20k-row seed — on the CI storage that
            // flush stalls for minutes, starves the QtTest watchdog and
            // kills the whole function. Durability of the seeded fixture
            // is irrelevant to what the test verifies.
            QSqlQuery pragma(db);
            QVERIFY(pragma.exec(QStringLiteral("PRAGMA synchronous=OFF")));
        }
        {
            QSqlQuery create(db);
            QVERIFY(create.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS domains ("
                " domain TEXT NOT NULL, category TEXT NOT NULL,"
                " source TEXT NOT NULL, updated_at INTEGER NOT NULL,"
                " PRIMARY KEY (domain, category, source))")));
            QVERIFY(create.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS meta ("
                " key TEXT PRIMARY KEY, value TEXT NOT NULL)")));
            QSqlQuery insert(db);
            insert.prepare(QStringLiteral(
                "INSERT OR IGNORE INTO domains (domain, category, source, updated_at) "
                "VALUES (?, 'adult_content', 'seed-test', 0)"));
            QVariantList domains;
            const int kRows = 20000;
            domains.reserve(kRows);
            for (int i = 0; i < kRows; ++i)
                domains.append(
                    QStringLiteral("site-%1.shutdown.example").arg(i));
            insert.addBindValue(domains);
            QVERIFY2(insert.execBatch(), qPrintable(insert.lastError().text()));
        } // queries destroyed before the handle: removeDatabase stays quiet
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("sb-shutdown-seed"));

    auto *config = newIsolatedConfig();
    auto *lists = new DomainListManager(*config);

    // Test probe: record + block the worker inside buildIndex() until
    // the test releases it, so the cancellation lands deterministically
    // mid-build (rows 4096 of 20000).
    std::atomic<bool> probeHit{false};
    std::atomic<bool> releaseProbe{false};
    quint64 rowsAtProbe = 0;
    DomainListManager::setBuildIndexProbe([&](quint64 rows) {
        rowsAtProbe = rows;
        probeHit.store(true);
        while (!releaseProbe.load(std::memory_order_acquire))
            QThread::msleep(1);
    });

    QSignalSpy ready(lists, &DomainListManager::categoriesReady);
    lists->initialize();

    QElapsedTimer waited;
    waited.start();
    while (!probeHit.load() && waited.elapsed() < 10000)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    QVERIFY2(probeHit.load(), "buildIndex probe never fired");
    QVERIFY(rowsAtProbe < 20000);      // genuinely mid-loop, not done

    // The audited scenario: the manager dies while the build runs. With
    // the cancellation flag the worker aborts at the next interval check
    // — the destructor returns promptly and NOTHING is published (a
    // published-but-ignored index would show up as a categoriesReady
    // emission below). Pre-fix code (no probe, no cancellation) runs
    // the build to completion and DOES publish — that is the failure
    // this test guards against, and the sensitivity check on the
    // reverted source fails here exactly that way (after the probe
    // never fires).
    lists->cancelPendingWork();
    releaseProbe.store(true);
    QElapsedTimer dtor;
    dtor.start();
    delete lists;
    const qint64 shutdownMs = dtor.elapsed();
    DomainListManager::setBuildIndexProbe(nullptr);

    // Drain queued deliveries, then demand silence: a cancelled build
    // must never publish a (partial) index.
    for (int i = 0; i < 10; ++i)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    QCOMPARE(ready.count(), 0);
    QVERIFY2(shutdownMs < 5000,
             qPrintable(QStringLiteral("manager shutdown took %1 ms")
                            .arg(shutdownMs)));
    removeDatabase();
    delete config;
}

// ----------------------------------------------------- performance budget --

void TestSafeBrowsing::benchmarkLookupLatency()
{
    // Representative corpus: 100k domains from the real list size class,
    // 100k probes of which 1% hit (typical browsing: almost every
    // navigation is to an unlisted site). The budget is < 1 ms average.
    DomainSet::Builder builder;
    for (int i = 0; i < 100000; ++i)
        builder.add(QByteArrayLiteral("host-") + QByteArray::number(i)
                        + QByteArrayLiteral(".category.example"),
                    AdultContent);
    const QSharedPointer<const DomainSet> set = DomainSet::build(builder);

    QVector<QByteArray> probes;
    probes.reserve(100000);
    for (int i = 0; i < 1000; ++i)
        probes.append(QByteArrayLiteral("host-") + QByteArray::number(i)
                          + QByteArrayLiteral(".category.example"));     // hits
    for (int i = 100000; i < 199000; ++i)
        probes.append(QByteArrayLiteral("random-") + QByteArray::number(i)
                          + QByteArrayLiteral(".miss.example"));         // misses

    // Warm-up (page caches, branch predictors).
    for (const QByteArray &probe : probes)
        set->lookup(probe);

    QElapsedTimer timer;
    timer.start();
    int hits = 0;
    for (int round = 0; round < 10; ++round) {
        for (const QByteArray &probe : probes)
            hits += set->lookup(probe) ? 1 : 0;
    }
    const qint64 totalNs = timer.nsecsElapsed();
    const double perLookupNs = double(totalNs) / (10.0 * double(probes.size()));
    const double perSubdomainWalkNs =
        perLookupNs * 2.5;    // label-walk multiplies exact lookups ~2-3x
    qInfo("benchmarkLookupLatency: %d lookups, %.0f ns per exact lookup, "
          "~%.0f ns per subdomain walk (%.2f us) — budget < 1000 us",
          int(probes.size()), perLookupNs, perSubdomainWalkNs,
          perSubdomainWalkNs / 1000.0);
    QVERIFY(perSubdomainWalkNs < 1'000'000.0);
    QCOMPARE(hits, 10000);
}

void TestSafeBrowsing::indexBuildTimeAndMemory()
{
    // Build time + compact memory for the realistic list-size classes
    // (the v1.3 budget: <= 20 MB steady-state for the category index).
    for (const int n : { 1000, 50000, 250000 }) {
        QVector<DomainSet::Entry> entries;
        entries.reserve(n);
        for (int i = 0; i < n; ++i) {
            entries.append({ QByteArrayLiteral("domain-") + QByteArray::number(i)
                                 + QByteArrayLiteral(".example.co.uk"),
                             quint8(1u << (i % 3)) });
        }
        QElapsedTimer timer;
        timer.start();
        const QSharedPointer<const DomainSet> set = DomainSet::build(entries);
        const qint64 buildMs = timer.elapsed();
        const double mb = double(set->memoryEstimate()) / (1024.0 * 1024.0);
        qInfo("indexBuildTimeAndMemory: %d domains -> %lld ms build, %.2f MB "
              "(%.2f bytes/domain), count=%d",
              n, buildMs, mb, double(set->memoryEstimate()) / n, set->count());
        QVERIFY(set->count() == n);
        QVERIFY(mb < 20.0);
    }
}

QTEST_MAIN(TestSafeBrowsing)
#include "tst_safebrowsing.moc"
