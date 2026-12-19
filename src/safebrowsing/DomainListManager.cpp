// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <safebrowsing/DomainListManager.h>

#include <core/AppConfig.h>
#include <core/Paths.h>
#include <safebrowsing/DomainCategoryMatcher.h>

#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <functional>
#include <mutex>

// A static archive member whose symbols are never referenced gets DROPPED
// by the linker — which is exactly what happens to the compiled qrc object
// of safebrowsing.qrc inside libnor-safebrowsing.a. This forces the
// reference so the embedded seed lists are registered in EVERY
// executable that links the library (browser and tests alike).
// Must live at GLOBAL scope: Q_INIT_RESOURCE declares an extern
// function, which must not happen inside a namespace.
void ensureSeedResourcesRegistered()
{
    Q_INIT_RESOURCE(safebrowsing);
}

namespace SafeBrowsing {

namespace {
constexpr int kDownloadTimeoutMs = 60'000;
constexpr int kMinListEntries = 25;    // below: implausible/incomplete
constexpr qint64 kSecondsPerHour = 3600;

// MEM-03: buildIndex() checks the worker's cancellation flag every
// kIndexProbeInterval rows, so a shutdown-requesting destructor bounds
// the worker's exit to the current query batch. The probe (test-only,
// null in production) is fetched once per build under the same mutex.
constexpr quint64 kIndexProbeInterval = 4096;
std::mutex g_probeMutex;
std::function<void(quint64)> g_buildIndexProbe;
} // namespace

void DomainListManager::setBuildIndexProbe(const std::function<void(quint64)> &probe)
{
    std::lock_guard<std::mutex> lock(g_probeMutex);
    g_buildIndexProbe = probe;
}

namespace {

bool isLoopbackUrl(const QUrl &url)
{
    // Identical trust rule to FilterListManager: production lists are
    // HTTPS-only; loopback is allowed so local test servers work.
    const QString host = url.host();
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    const QHostAddress address(host);
    return !address.isNull() && address.isLoopback();
}

// CPU-01 helpers: everything the GUI thread runs per downloaded list
// must be a bounded, allocation-free byte scan. These three replace the
// old QString::fromUtf8(full payload) + split('\n') materialization.

// The whitespace set QString::trimmed() removes for list-shaped
// (ASCII) input; a list line starting with a NBSP is beyond pathological
// and normalizeHost() rejects such tokens during the authoritative
// worker-side parse anyway.
inline bool isAsciiWhitespace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

// ASCII case-insensitive search for a fixed tag whose first byte is not
// a letter ("<html" / "<!doctype"), memchr-prefiltered. Byte search
// cannot false-positive inside UTF-8 multibyte sequences (continuation
// bytes are >= 0x80) and the tags are pure ASCII, so this matches the
// old case-insensitive QString::contains on the decoded text.
bool containsAsciiTag(const QByteArray &raw, const char *tag)
{
    const qsizetype tagLen = qsizetype(qstrlen(tag));
    const qsizetype size = raw.size();
    if (tagLen == 0 || tagLen > size)
        return false;
    const char *data = raw.constData();
    const char *p = data;
    const char *last = data + (size - tagLen);
    for (;;) {
        p = static_cast<const char *>(memchr(p, tag[0], qsizetype(last - p) + 1));
        if (p == nullptr)
            return false;
        qsizetype j = 1;
        while (j < tagLen
               && std::tolower(static_cast<unsigned char>(p[j]))
                      == std::tolower(static_cast<unsigned char>(tag[j])))
            ++j;
        if (j == tagLen)
            return true;
        if (++p > last)
            return false;
    }
}

// Structural UTF-8 validation: rejects everything QString::fromUtf8
// would substitute with U+FFFD (bad/truncated continuations, overlong
// encodings C0/C1 and E0 <A0, surrogates ED >=A0, out-of-range
// F0 <90 / F4 >8F, leads 0x80-0xBF and F5-0xFF). Together with the
// literal-UTF-8-U+FFFD byte scan below this is the exact negation of
// the old "decoded text contains QChar(0xFFFD)" test, with no decoded
// buffer and no copies.
bool isStrictUtf8(const QByteArray &raw)
{
    const unsigned char *p =
        reinterpret_cast<const unsigned char *>(raw.constData());
    const qsizetype size = raw.size();
    qsizetype i = 0;
    while (i < size) {
        const unsigned char c = p[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        int need = 0;
        unsigned char lo = 0x80;
        unsigned char hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) {
            need = 1;
        } else if (c == 0xE0) {
            need = 2;
            lo = 0xA0;
        } else if (c >= 0xE1 && c <= 0xEC) {
            need = 2;
        } else if (c == 0xED) {
            need = 2;
            hi = 0x9F;
        } else if (c >= 0xEE && c <= 0xEF) {
            need = 2;
        } else if (c == 0xF0) {
            need = 3;
            lo = 0x90;
        } else if (c >= 0xF1 && c <= 0xF3) {
            need = 3;
        } else if (c == 0xF4) {
            need = 3;
            hi = 0x8F;
        } else {
            return false;
        }
        if (i + qsizetype(need) >= size)
            return false;               // truncated tail
        for (int k = 1; k <= need; ++k) {
            const unsigned char b = p[i + k];
            if (b < lo || b > hi)
                return false;
            lo = 0x80;
            hi = 0xBF;                 // only the first continuation is narrowed
        }
        i += qsizetype(need) + 1;
    }
    return true;
}
} // namespace

// ---------------------------------------------------------------------------
// DatabaseWorker: every database operation and every index build runs on
// the private thread this object lives on (invoked via queued calls).
// ---------------------------------------------------------------------------
class DatabaseWorker : public QObject
{
    Q_OBJECT
public:
    explicit DatabaseWorker(const QString &dbPath, QObject *parent = nullptr)
        : QObject(parent), m_dbPath(dbPath)
    {
    }
    ~DatabaseWorker() override
    {
        if (m_open) {
            QSqlDatabase::database(m_connectionName).close();
            QSqlDatabase::removeDatabase(m_connectionName);
            m_open = false;
        }
    }

    // MEM-03: thread-safe from any thread — the manager's destructor
    // runs on the GUI thread while this object lives on the worker
    // thread; a plain atomic store needs no slot invocation.
    void requestCancel() { m_cancelRequested.store(true, std::memory_order_release); }

public slots:
    // Opens the schema; seeds from the embedded lists on a database with
    // zero rows; then builds and publishes the index. A NULL index is
    // published when the database cannot be opened at all (receivers
    // keep whatever they had).
    void initialize()
    {
        if (!openDatabase()) {
            emit indexReady(QSharedPointer<const DomainSet>(), QHash<QString, int>(), 0);
            return;
        }
        if (isEmpty()) {
            importSeeds();
        }
        buildIndex();
    }

    // Validates + commits one downloaded list, replacing this source's
    // rows for the category atomically; then rebuilds the index. `raw`
    // is passed by value across the queued call boundary.
    void storeList(QString category, QString source, QByteArray raw)
    {
        if (!m_open && !openDatabase()) {
            emit listRejected(category, source, QStringLiteral("database unavailable"));
            return;
        }
        int rejected = 0;
        const QVector<QByteArray> domains = DomainListManager::parseDomainList(raw, &rejected);
        if (!DomainListManager::isPlausibleCategoryList(raw)
            || domains.size() < kMinListEntries) {
            emit listRejected(category, source,
                              QStringLiteral("implausible or incomplete list"));
            return;
        }
        if (!commitCategorySource(category, source, domains)) {
            emit listRejected(category, source, QStringLiteral("database commit failed"));
            return;
        }
        emit listCommitted(category, source, domains.size());
        buildIndex();
    }

signals:
    // Ownership: `index` is a REFERENCE-COUNTED pointer. The worker keeps
    // a copy alive while the queued call crosses the thread boundary, and
    // every receiver (manager + engine) takes its own copy of the SAME
    // refcount group — one allocation, freed exactly once.
    void indexReady(const QSharedPointer<const SafeBrowsing::DomainSet> &index,
                    const QHash<QString, int> &counts, qint64 lastUpdateSecs);
    void listCommitted(const QString &category, const QString &source, int domains);
    void listRejected(const QString &category, const QString &source, const QString &reason);

private:
    bool openDatabase()
    {
        if (m_open)
            return true;
        m_connectionName = QStringLiteral("safebrowsing-%1")
                               .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                       m_connectionName);
            db.setDatabaseName(m_dbPath);
            if (!db.open()) {
                qWarning("SafeBrowsing: cannot open database %s: %s",
                         qPrintable(m_dbPath), qPrintable(db.lastError().text()));
            }
        }
        const QSqlDatabase db = QSqlDatabase::database(m_connectionName, true);
        if (!db.isOpen()) {
            QSqlDatabase::removeDatabase(m_connectionName);
            return false;
        }
        QSqlQuery query(db);
        // PRIMARY KEY(domain, category, source): a domain may be listed
        // by several sources at once; removing a source removes only its
        // own attribution (rows of other sources survive).
        if (!query.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS domains ("
                " domain TEXT NOT NULL,"
                " category TEXT NOT NULL,"
                " source TEXT NOT NULL,"
                " updated_at INTEGER NOT NULL,"
                " PRIMARY KEY (domain, category, source))"))) {
            qWarning("SafeBrowsing: cannot create schema: %s",
                     qPrintable(query.lastError().text()));
            return false;
        }
        if (!query.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS meta ("
                " key TEXT PRIMARY KEY, value TEXT NOT NULL)"))) {
            qWarning("SafeBrowsing: cannot create meta table: %s",
                     qPrintable(query.lastError().text()));
            return false;
        }
        m_open = true;
        return true;
    }

    bool isEmpty() const
    {
        QSqlQuery query(QSqlDatabase::database(m_connectionName));
        if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM domains")))
            return false;
        return query.next() && query.value(0).toInt() == 0;
    }

    // First run with an empty database: import the small embedded seed
    // lists (source "seed") so protection exists before the first
    // remote update lands. The seeds are explicitly NOT comprehensive —
    // the Settings dialog always shows the true per-category counts.
    void importSeeds()
    {
        const qint64 now = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
        struct SeedFile { const char *category; const char *resource; };
        static const SeedFile seeds[] = {
            { "adult_content", ":/filters/safebrowsing-seed-adult.txt" },
            { "gambling", ":/filters/safebrowsing-seed-gambling.txt" },
            { "sports_betting", ":/filters/safebrowsing-seed-sportsbetting.txt" }
        };
        for (const SeedFile &seed : seeds) {
            QFile file(QString::fromLatin1(seed.resource));
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                qWarning("SafeBrowsing: seed list missing: %s", seed.resource);
                continue;
            }
            const QVector<QByteArray> domains =
                DomainListManager::parseDomainList(file.readAll());
            if (!domains.isEmpty())
                commitCategorySource(QString::fromLatin1(seed.category),
                                     QStringLiteral("seed"), domains, now);
        }
    }

    bool commitCategorySource(const QString &category, const QString &source,
                              const QVector<QByteArray> &domains,
                              qint64 updatedAt = -1)
    {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName);
        if (updatedAt < 0)
            updatedAt = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
        if (!db.transaction())
            return false;
        QSqlQuery del(db);
        del.prepare(QStringLiteral("DELETE FROM domains WHERE category = ? AND source = ?"));
        del.addBindValue(category);
        del.addBindValue(source);
        if (!del.exec()) {
            db.rollback();
            return false;
        }
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO domains (domain, category, source, updated_at) "
            "VALUES (?, ?, ?, ?)"));
        QVariantList domainValues, categoryValues, sourceValues, timeValues;
        domainValues.reserve(domains.size());
        categoryValues.reserve(domains.size());
        sourceValues.reserve(domains.size());
        timeValues.reserve(domains.size());
        for (const QByteArray &domain : domains) {
            domainValues << QString::fromLatin1(domain);
            categoryValues << category;
            sourceValues << source;
            timeValues << updatedAt;
        }
        insert.addBindValue(domainValues);
        insert.addBindValue(categoryValues);
        insert.addBindValue(sourceValues);
        insert.addBindValue(timeValues);
        if (!insert.execBatch()) {
            db.rollback();
            return false;
        }
        if (!db.commit()) {
            db.rollback();
            return false;
        }
        QSqlQuery meta(db);
        meta.prepare(QStringLiteral("INSERT OR REPLACE INTO meta (key, value) VALUES (?, ?)"));
        meta.addBindValue(QStringLiteral("last_update"));
        meta.addBindValue(QString::number(updatedAt));
        meta.exec();
        return true;
    }

    // Reads every category row, builds the compact immutable index and
    // hands it to the GUI thread. Runs entirely OFF the GUI thread: a
    // multi-hundred-thousand-row read + build is not instant on the
    // target hardware.
    void buildIndex()
    {
        // Test-only probe: fetched once per build (installation happens
        // on the GUI thread before this queued slot can run); null in
        // production, and a null probe costs nothing on the row loop.
        std::function<void(quint64)> probe;
        {
            std::lock_guard<std::mutex> lock(g_probeMutex);
            probe = g_buildIndexProbe;
        }
        DomainSet::Builder builder;
        QHash<QString, int> counts;
        QSqlQuery query(QSqlDatabase::database(m_connectionName));
        query.setForwardOnly(true);
        if (query.exec(QStringLiteral("SELECT domain, category FROM domains"))) {
            quint64 rowsRead = 0;
            while (query.next()) {
                ++rowsRead;
                if ((rowsRead % kIndexProbeInterval) == 0) {
                    if (probe)
                        probe(rowsRead);
                    // MEM-03: shutdown requested — leave without
                    // publishing, so the destructor's wait() is bounded
                    // by this batch and nothing half-built escapes.
                    if (m_cancelRequested.load(std::memory_order_acquire))
                        return;
                }
                const QString categoryText = query.value(1).toString();
                const QByteArray domain = query.value(0).toString().toLatin1();
                const quint8 category = categoryFromKey(categoryText);
                if (domain.isEmpty() || category == NoCategory)
                    continue;
                builder.add(domain, category);
                ++counts[categoryText];
            }
        } else {
            qWarning("SafeBrowsing: cannot read domains: %s",
                     qPrintable(query.lastError().text()));
        }
        // Cancellation may also land between the loop end and the
        // publication; the same no-publish rule applies.
        if (m_cancelRequested.load(std::memory_order_acquire))
            return;
        qint64 lastUpdate = 0;
        QSqlQuery meta(QSqlDatabase::database(m_connectionName));
        meta.prepare(QStringLiteral("SELECT value FROM meta WHERE key = 'last_update'"));
        if (meta.exec() && meta.next())
            lastUpdate = meta.value(0).toLongLong();

        const QSharedPointer<const DomainSet> index = DomainSet::build(builder);
        emit indexReady(index, counts, lastUpdate);
        // The local copy above keeps the allocation alive while the queued
        // call is in flight; the receiver's copy joins the same group.
    }

    QString m_dbPath;
    QString m_connectionName;
    bool m_open = false;
    std::atomic<bool> m_cancelRequested{false};   // MEM-03: requestCancel()
};

// ---------------------------------------------------------------------------
// DomainListManager
// ---------------------------------------------------------------------------
DomainListManager::DomainListManager(AppConfig &config, QObject *parent)
    : QObject(parent)
    , m_config(config)
    , m_nam(new QNetworkAccessManager(this))
{
    m_nam->setTransferTimeout(kDownloadTimeoutMs);
    // Pull the embedded seed-list resource object out of the archive
    // (see ensureSeedResourcesRegistered above) BEFORE anything touches
    // ":/filters/..."; safe to call repeatedly.
    ::ensureSeedResourcesRegistered();
    // Queued signals crossing the worker boundary need registered types.
    qRegisterMetaType<QSharedPointer<const DomainSet>>("QSharedPointer<const SafeBrowsing::DomainSet>");
    qRegisterMetaType<QHash<QString, int>>("QHash<QString,int>");
    qRegisterMetaType<QVector<QByteArray>>("QVector<QByteArray>");

    m_workerThread = new QThread(this);
    m_worker = new DatabaseWorker(Paths::safeBrowsingDbPath());
    m_worker->moveToThread(m_workerThread);
    connect(m_workerThread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &DatabaseWorker::indexReady,
            this, &DomainListManager::onIndexReady);
    connect(m_worker, &DatabaseWorker::listCommitted,
            this, &DomainListManager::onListCommitted);
    connect(m_worker, &DatabaseWorker::listRejected,
            this, &DomainListManager::onListRejected);
    m_workerThread->start();
}

DomainListManager::~DomainListManager()
{
    // MEM-03: cancel BEFORE quitting so an in-flight buildIndex() (the
    // only long-running worker slot — a full 100k+ row read + build is
    // not instant on target hardware) aborts at its next row-interval
    // check and the wait below is bounded by the current query batch.
    // A blocked test probe is covered by the same flag: it is already
    // cancelled when released, so its build can only end in the abort
    // path — no deadlock with the destructor's wait().
    cancelPendingWork();
    m_workerThread->quit();
    m_workerThread->wait(5000);
}

void DomainListManager::cancelPendingWork()
{
    m_worker->requestCancel();
}

void DomainListManager::initialize()
{
    QMetaObject::invokeMethod(m_worker, "initialize", Qt::QueuedConnection);
}

void DomainListManager::updateAll()
{
    if (!m_config.safeBrowsingAutoUpdate())
        return;
    if (!withinUpdateInterval())
        return;
    updateNow();
}

void DomainListManager::updateNow()
{
    m_warnings.clear();
    m_changedThisRun = 0;
    m_failedThisRun = 0;

    const QHash<QString, QStringList> sources =
        sourcesFromJson(m_config.safeBrowsingListSources());
    if (sources.isEmpty()) {
        m_warnings << QStringLiteral("no category list sources configured");
        emit updateFinished(0, 0);
        return;
    }
    for (auto it = sources.constBegin(); it != sources.constEnd(); ++it) {
        for (const QString &urlText : it.value()) {
            const QUrl url(urlText);
            if (!url.isValid()
                || (url.scheme() != QLatin1String("https") && !isLoopbackUrl(url))) {
                m_warnings << QStringLiteral("skipped non-HTTPS list URL: %1").arg(urlText);
                continue;
            }
            startUpdate(it.key(), url);
        }
    }
    if (m_pendingReplies == 0)
        emit updateFinished(m_changedThisRun, m_failedThisRun);
}

void DomainListManager::startUpdate(const QString &category, const QUrl &url)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setRawHeader(QByteArrayLiteral("User-Agent"),
                         QByteArrayLiteral("NOR-Browser/1.3 (safe-browsing lists)"));

    // Conditional request from the stored state so unchanged lists
    // answer 304 and cost nothing (mirrors FilterListManager).
    const QJsonObject stateAll =
        QJsonDocument::fromJson(m_config.safeBrowsingUpdateState().toUtf8()).object();
    const QString key = category + QLatin1Char('|') + url.toString();
    const QJsonObject state = stateAll.value(key).toObject();
    const QString etag = state.value(QLatin1String("etag")).toString();
    const QString lastModified = state.value(QLatin1String("lastModified")).toString();
    if (!etag.isEmpty())
        request.setRawHeader(QByteArrayLiteral("If-None-Match"), etag.toUtf8());
    if (!lastModified.isEmpty())
        request.setRawHeader(QByteArrayLiteral("If-Modified-Since"), lastModified.toUtf8());

    QNetworkReply *reply = m_nam->get(request);
    ++m_pendingReplies;
    connect(reply, &QNetworkReply::finished, this,
            [this, category, url, reply]() { onReplyFinished(category, url, reply); });
}

void DomainListManager::onReplyFinished(const QString &category, const QUrl &url,
                                        QNetworkReply *reply)
{
    reply->deleteLater();
    --m_pendingReplies;

    const QString key = category + QLatin1Char('|') + url.toString();
    QJsonObject stateAll =
        QJsonDocument::fromJson(m_config.safeBrowsingUpdateState().toUtf8()).object();
    QJsonObject state = stateAll.value(key).toObject();
    state.insert(QLatin1String("lastCheck"),
                 QDateTime::currentDateTimeUtc().toSecsSinceEpoch());

    const int status = reply->attribute(
        QNetworkRequest::HttpStatusCodeAttribute).toInt();

    auto saveState = [&]() {
        stateAll.insert(key, state);
        m_config.setSafeBrowsingUpdateState(QString::fromUtf8(
            QJsonDocument(stateAll).toJson(QJsonDocument::Compact)));
    };

    if (reply->error() == QNetworkReply::NoError && status == 304) {
        state.insert(QLatin1String("ok"), true);
        saveState();
        finishRunIfDone();
        return;
    }

    if (reply->error() != QNetworkReply::NoError
        || (status != 200 && status != 203 && status != 204)) {
        // Network failure: the previous database stays in use, offline
        // operation continues (documented update model).
        m_warnings << QStringLiteral("category list update failed (%1): %2")
                          .arg(status).arg(reply->errorString());
        state.insert(QLatin1String("ok"), false);
        state.insert(QLatin1String("error"), reply->errorString());
        saveState();
        ++m_failedThisRun;
        finishRunIfDone();
        return;
    }

    const QByteArray raw = reply->readAll();
    // CPU-01: GUI-thread validation is bounded and allocation-free - a
    // cheap structural plausibility scan plus a candidate-line lower
    // bound (both pure byte scans). The worker thread, which has always
    // re-parsed, keeps the authoritative parseDomainList +
    // kMinListEntries gate before any commit; the previous shape parsed
    // the ENTIRE payload here on the GUI thread just to read .size(),
    // and then the worker parsed the same bytes again.
    if (!isPlausibleCategoryList(raw)
        || countCandidateLines(raw, kMinListEntries) < kMinListEntries) {
        m_warnings << QStringLiteral("discarded implausible download for %1: %2")
                          .arg(category, url.toString());
        state.insert(QLatin1String("ok"), false);
        state.insert(QLatin1String("error"), QStringLiteral("implausible content"));
        saveState();
        ++m_failedThisRun;
        finishRunIfDone();
        return;
    }

    const QVariant etagVariant = reply->header(QNetworkRequest::ETagHeader);
    if (etagVariant.isValid())
        state.insert(QLatin1String("etag"), etagVariant.toString());
    const QVariant lastModifiedVariant = reply->header(QNetworkRequest::LastModifiedHeader);
    if (lastModifiedVariant.isValid())
        state.insert(QLatin1String("lastModified"),
                     lastModifiedVariant.toDateTime().toUTC().toString(Qt::RFC2822Date));
    state.insert(QLatin1String("ok"), true);
    state.remove(QLatin1String("error"));
    saveState();

    // Commit + index rebuild on the worker thread (queued call).
    QMetaObject::invokeMethod(m_worker, "storeList", Qt::QueuedConnection,
                              Q_ARG(QString, category),
                              Q_ARG(QString, url.toString()),
                              Q_ARG(QByteArray, raw));
    ++m_changedThisRun;
    finishRunIfDone();
}

void DomainListManager::finishRunIfDone()
{
    if (m_pendingReplies == 0)
        emit updateFinished(m_changedThisRun, m_failedThisRun);
}

bool DomainListManager::withinUpdateInterval() const
{
    const QJsonObject stateAll =
        QJsonDocument::fromJson(m_config.safeBrowsingUpdateState().toUtf8()).object();
    const qint64 now = QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
    const qint64 interval = qint64(m_config.safeBrowsingUpdateIntervalHours())
                            * kSecondsPerHour;
    for (auto it = stateAll.constBegin(); it != stateAll.constEnd(); ++it) {
        const qint64 lastCheck = it.value().toObject()
                                     .value(QLatin1String("lastCheck")).toInteger();
        if (now - lastCheck < interval)
            return false;
    }
    return true;
}

QHash<QString, int> DomainListManager::categoryCounts() const
{
    return m_categoryCounts;
}

qint64 DomainListManager::lastUpdateTime() const
{
    return m_lastUpdateUtc;
}

// ---- private slots --------------------------------------------------------

void DomainListManager::onIndexReady(const QSharedPointer<const DomainSet> &index,
                                      const QHash<QString, int> &counts,
                                     qint64 lastUpdateSecs)
{
    // A NULL index means the database could not be opened: keep the
    // last known-good index and report the failure honestly.
    if (index.isNull())
        return;
    m_current = index;                 // same refcount group — safe by design
    m_categoryCounts = counts;
    m_lastUpdateUtc = lastUpdateSecs;
    emit categoriesReady(index);
}

void DomainListManager::onListCommitted(const QString &category, const QString &source,
                                        int domains)
{
    Q_UNUSED(category);
    Q_UNUSED(source);
    Q_UNUSED(domains);
    // Counts refresh arrives with the worker's next indexReady signal.
}

void DomainListManager::onListRejected(const QString &category, const QString &source,
                                       const QString &reason)
{
    m_warnings << QStringLiteral("rejected %1 list from %2: %3")
                      .arg(category, source, reason);
}

// ---- pure helpers ---------------------------------------------------------

bool DomainListManager::isPlausibleCategoryList(const QByteArray &raw)
{
    // CPU-01: this runs on the GUI thread for EVERY downloaded list, so
    // the whole function is a bounded, allocation-free byte scan - no
    // QString::fromUtf8 of the full payload, no split('\n') that
    // materializes every line (the old shape cost hundreds of
    // milliseconds of GUI-thread CPU and allocations per multi-MB
    // list; audit finding CPU-01). The worker thread keeps the
    // authoritative parse.
    if (raw.size() < kMinListBytes || raw.size() > kMaxListBytes)
        return false;
    if (raw.contains('\0'))
        return false;                       // binary garbage, never a list
    if (!isStrictUtf8(raw)
        || raw.contains(QByteArrayLiteral("\xEF\xBF\xBD")))
        return false;                       // not UTF-8 (incl. embedded U+FFFD)
    if ((containsAsciiTag(raw, "<html") || containsAsciiTag(raw, "<!doctype"))
        && !raw.contains("0.0.0.0"))
        return false;                       // an HTML error page

    // Enough domain-like lines? Take the last token of each non-comment
    // line (covers plain, hosts-format and leading-dot lists) and count
    // tokens that look like DNS names. Bounded to the first 200
    // candidate lines; the walk uses indexOf('\n') so no line is ever
    // materialized. Token lengths are counted in BYTES (the old
    // QString size >= 4 differs only for multibyte junk tokens, which
    // the worker-side parseDomainList rejects anyway).
    int total = 0;
    int domainLike = 0;
    const qsizetype size = raw.size();
    qsizetype pos = 0;
    while (pos <= size && total < 200) {
        const qsizetype nl = raw.indexOf('\n', pos);
        const qsizetype lineEnd = nl < 0 ? size : nl;
        qsizetype s = pos;
        qsizetype e = lineEnd;
        while (s < e && isAsciiWhitespace(raw[s]))
            ++s;
        while (e > s && isAsciiWhitespace(raw[e - 1]))
            --e;
        if (e > s) {
            const char first = raw[s];
            if (first != '#' && first != '!' && first != '[') {
                ++total;
                // Last space-separated field (hosts format), trimmed.
                qsizetype lastSpace = -1;
                for (qsizetype k = e - 1; k >= s; --k) {
                    if (raw[k] == ' ') {
                        lastSpace = k;
                        break;
                    }
                }
                qsizetype ts = lastSpace < 0 ? s : lastSpace + 1;
                qsizetype te = e;
                while (ts < te && isAsciiWhitespace(raw[ts]))
                    ++ts;
                while (te > ts && isAsciiWhitespace(raw[te - 1]))
                    --te;
                if (te - ts >= 4) {
                    bool hasDot = false;
                    bool hasSlash = false;
                    for (qsizetype k = ts; k < te; ++k) {
                        if (raw[k] == '.')
                            hasDot = true;
                        else if (raw[k] == '/') {
                            hasSlash = true;
                            break;
                        }
                    }
                    if (hasDot && !hasSlash)
                        ++domainLike;
                }
            }
        }
        if (nl < 0)
            break;
        pos = nl + 1;
    }
    return total > 0 && domainLike * 10 >= total * 5;    // >= 50%
}

int DomainListManager::countCandidateLines(const QByteArray &raw, int stopAt)
{
    // Bounded, allocation-free: the same "candidate line" definition as
    // the plausibility scan above (non-empty, non-comment after
    // trimming). A list with fewer candidates than kMinListEntries can
    // never parse to enough valid domains, so onReplyFinished() rejects
    // it without parsing (CPU-01) - the worker thread still runs the
    // authoritative parse + entry-count gate before any commit.
    if (stopAt <= 0)
        return 0;
    int total = 0;
    const qsizetype size = raw.size();
    qsizetype pos = 0;
    while (pos <= size) {
        const qsizetype nl = raw.indexOf('\n', pos);
        const qsizetype lineEnd = nl < 0 ? size : nl;
        qsizetype s = pos;
        qsizetype e = lineEnd;
        while (s < e && isAsciiWhitespace(raw[s]))
            ++s;
        while (e > s && isAsciiWhitespace(raw[e - 1]))
            --e;
        if (e > s) {
            const char first = raw[s];
            if (first != '#' && first != '!' && first != '[') {
                ++total;
                if (total >= stopAt)
                    return total;
            }
        }
        if (nl < 0)
            return total;
        pos = nl + 1;
    }
    return total;
}

QVector<QByteArray> DomainListManager::parseDomainList(const QByteArray &raw, int *rejected)
{
    QVector<QByteArray> result;
    int localRejected = 0;
    // Typical lists: hosts (~8-40 B/line) or plain domains (~20 B/line).
    result.reserve(int(raw.size() / 16));
    int start = 0;
    const int size = raw.size();
    for (int i = 0; i <= size; ++i) {
        if (i != size && raw[i] != '\n')
            continue;
        QByteArray line = raw.mid(start, i - start);
        start = i + 1;
        line = line.trimmed();
        if (line.endsWith('\r'))
            line.chop(1);
        if (line.isEmpty() || line.startsWith('#') || line.startsWith('!')
            || line.startsWith('[')) {
            if (!line.isEmpty())
                ++localRejected;
            continue;
        }
        // Strip inline comments ("example.com # comment").
        const int hash = line.indexOf('#');
        if (hash >= 0)
            line = line.left(hash).trimmed();
        // Hosts format carries an IP in front; the domain is the LAST
        // token. Plain lists carry the domain alone.
        QString token;
        const int space = line.lastIndexOf(' ');
        if (space >= 0)
            token = QString::fromUtf8(line.mid(space + 1)).trimmed();
        else
            token = QString::fromUtf8(line).trimmed();
        const QByteArray normalized =
            DomainCategoryMatcher::normalizeHost(token, true /*forListEntry*/);
        if (normalized.isEmpty()) {
            ++localRejected;
            continue;
        }
        result.append(normalized);
    }
    if (rejected)
        *rejected = localRejected;
    return result;
}

QHash<QString, QStringList> DomainListManager::sourcesFromJson(const QString &json)
{
    QHash<QString, QStringList> out;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        return out;
    const QJsonObject object = doc.object();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!it.value().isArray())
            continue;
        QStringList urls;
        for (const QJsonValue &v : it.value().toArray()) {
            const QString url = v.toString().trimmed();
            if (!url.isEmpty())
                urls.append(url);
        }
        if (!urls.isEmpty())
            out.insert(it.key(), urls);
    }
    return out;
}

} // namespace SafeBrowsing

#include "DomainListManager.moc"
