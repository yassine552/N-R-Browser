// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <adblock/AdBlockClient.h>

#include <core/AppConfig.h>
#include <adblock/BuiltInAdblockBackend.h>

#ifdef NOR_HAVE_RUST_ADBLOCK
#include <adblock/RustAdblockBackend.h>
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QReadWriteLock>
#include <QTimer>
#include <QUrl>

#include <core/Paths.h>

using namespace std::chrono_literals;

AdBlockClient::AdBlockClient(AppConfig &config, QObject *parent)
    : QObject(parent)
    , m_config(config)
{
    // Create the build's real backend right away — the same selection
    // reload() makes below. The engine-cache startup path
    // (FilterListManager::loadEngineCacheIfValid) probes
    // engineCacheSupported() and deserializes into the backend BEFORE
    // any reload() runs; with a BuiltIn placeholder installed here the
    // probe answered for the wrong engine, which made the serialized
    // cache unreachable on Rust builds and made updateNow()'s capability
    // gate report the placeholder's answer. A default-constructed
    // backend is still safe to decide() with at any time (the Rust
    // engine is null until build()/deserializeEngine() and then allows
    // everything; the built-in engine has no rules yet) — the same
    // contract reload() relies on for its own backend swap.
#ifdef NOR_HAVE_RUST_ADBLOCK
    m_backend = new RustAdblockBackend();
#else
    m_backend = new BuiltInAdblockBackend();
#endif

    // RAM-01: single-shot coalescing timer for blockedCountChanged (see
    // the header). Lives on this object's thread; started via a queued
    // invoke from WebEngine's IO thread.
    m_counterSignalTimer = new QTimer(this);
    m_counterSignalTimer->setSingleShot(true);
    m_counterSignalTimer->setInterval(kCounterSignalIntervalMs);
    m_counterSignalTimer->setTimerType(Qt::CoarseTimer);
    connect(m_counterSignalTimer, &QTimer::timeout, this, [this]() {
        m_counterSignalPending.storeRelease(0);
        emit blockedCountChanged(blockedTotal());
    });
}

AdBlockClient::~AdBlockClient()
{
    delete m_backend;
}

void AdBlockClient::refreshConfigCache()
{
    QMutexLocker locker(&m_policyMutex);
    m_enabled = m_config.adBlockEnabled();
    const QStringList entries = m_config.adBlockAllowlist();
    m_allowlistHosts = QSet<QString>(entries.cbegin(), entries.cend());
}

void AdBlockClient::reload()
{
    refreshConfigCache();

    AdblockBackend *backend = nullptr;
#ifdef NOR_HAVE_RUST_ADBLOCK
    backend = new RustAdblockBackend();
#else
    backend = new BuiltInAdblockBackend();
#endif

    m_warnings.clear();

    // Built-in starter list embedded in the application resources.
    QFile builtIn(QStringLiteral(":/filters/starter-blocklist.txt"));
    if (builtIn.open(QIODevice::ReadOnly | QIODevice::Text))
        backend->addList(QString::fromUtf8(builtIn.readAll()));
    else
        m_warnings << QStringLiteral("built-in list missing from resources");

    // User-supplied local lists.
    const QStringList custom = m_config.customFilterLists();
    for (const QString &path : custom) {
        QFile f(path);
        if (!f.exists()) {
            m_warnings << QStringLiteral("missing list: %1").arg(path);
            continue;
        }
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            backend->addList(QString::fromUtf8(f.readAll()));
        } else {
            m_warnings << QStringLiteral("unreadable list: %1").arg(path);
        }
    }

    // Downloaded lists cached by the filter-list manager (if present).
    // The manager itself lives in BrowserApplication; cached files under
    // Paths::filterListsDir() are read here so the engine works offline.
    //
    // NAV-01 (audit §2): only large-list-capable backends ingest remote
    // downloads — capability gate via the backend being built (the same
    // supportsEngineCache() contract FilterListManager::updateNow() uses,
    // asked of the new engine, which is not yet published so no lock is
    // needed). The BuiltIn linear-scan engine stays on the embedded
    // starter list + user custom lists; cached downloads are left on
    // disk untouched and simply not parsed.
    if (backend->supportsEngineCache()) {
        const QDir listsDir(Paths::filterListsDir());
        const QStringList cached = listsDir.entryList(
            QStringList() << QStringLiteral("*.txt"), QDir::Files, QDir::Name);
        for (const QString &fileName : cached) {
            QFile f(listsDir.filePath(fileName));
            if (f.open(QIODevice::ReadOnly | QIODevice::Text))
                backend->addList(QString::fromUtf8(f.readAll()));
        }
    }

    backend->build();

    {
        QWriteLocker locker(&m_backendLock);
        AdblockBackend *old = m_backend;
        m_backend = backend;
        delete old;
    }

    emit rulesChanged();
}

bool AdBlockClient::hostAllowed(const QString &host) const
{
    QMutexLocker locker(&m_policyMutex);
    // CPU-08 (c): label walk with allocation-free probes (the NAV-01 /
    // CPU-08(1) house pattern — QString::fromRawData, no copies). An
    // entry matches the host itself or any label-aligned suffix:
    // "example.com" covers "www.example.com" — the exact semantics of
    // the old linear scan, proven equivalent by the tst_adblock
    // equivalence-matrix test, in O(labels) instead of O(entries).
    const QChar *data = host.constData();
    const qsizetype size = host.size();
    qsizetype pos = 0;
    forever {
        if (m_allowlistHosts.contains(QString::fromRawData(data + pos, size - pos)))
            return true;
        const qsizetype dot = host.indexOf(QLatin1Char('.'), pos);
        if (dot < 0)
            return false;
        pos = dot + 1;
    }
}

FilterDecision AdBlockClient::decide(const QUrl &requestUrl, const QUrl &firstPartyUrl,
                                     quint32 resourceType) const
{
    FilterDecision d;
    {
        QMutexLocker locker(&m_policyMutex);
        if (!m_enabled)
            return d;
    }

    const QString host = requestUrl.host().toLower();
    // 1) Per-site allowlist wins over everything.
    if (hostAllowed(host))
        return d;

    // 2) Engine decision (exception rules override blocking rules).
    QReadLocker locker(&m_backendLock);
    return m_backend->decide(requestUrl, firstPartyUrl, resourceType);
}

int AdBlockClient::blockRuleCount() const
{
    return m_backend->blockRuleCount();
}

int AdBlockClient::exceptionRuleCount() const
{
    return m_backend->exceptionRuleCount();
}

int AdBlockClient::skippedRuleCount() const
{
    return m_backend->skippedRuleCount();
}

int AdBlockClient::blockedTotal() const
{
    QMutexLocker locker(&m_statsMutex);
    return m_blockedTotal;
}

int AdBlockClient::blockedForSite(const QString &firstPartyHost) const
{
    QMutexLocker locker(&m_statsMutex);
    return m_blockedPerSite.value(firstPartyHost.toLower(), 0);
}

QStringList AdBlockClient::loadWarnings() const
{
    return m_warnings;
}

QString AdBlockClient::backendName() const
{
    return m_backend->name();
}

bool AdBlockClient::cosmeticFilteringSupported() const
{
    return m_backend->supportsCosmeticFiltering();
}

bool AdBlockClient::engineCacheSupported() const
{
    return m_backend->supportsEngineCache();
}

CosmeticResources AdBlockClient::cosmeticResources(const QUrl &pageUrl) const
{
    // Policy mirrors decide(): disabled engine and allow-listed sites
    // never apply cosmetic filters either.
    if (!m_config.adBlockEnabled())
        return CosmeticResources();
    if (hostAllowed(pageUrl.host().toLower()))
        return CosmeticResources();
    QReadLocker locker(&m_backendLock);
    return m_backend->cosmeticResources(pageUrl);
}

QStringList AdBlockClient::genericHideSelectors(const QStringList &classes,
                                                const QStringList &ids,
                                                const QStringList &exceptions) const
{
    if (!m_config.adBlockEnabled())
        return {};
    QReadLocker locker(&m_backendLock);
    return m_backend->genericHideSelectors(classes, ids, exceptions);
}

QByteArray AdBlockClient::serializeEngine() const
{
    return m_backend->serializeEngine();
}

bool AdBlockClient::deserializeEngine(const QByteArray &data)
{
    return m_backend->deserializeEngine(data);
}

void AdBlockClient::ingestStatsOnly(const QStringList &listTexts)
{
    // Engine-cache hit path (FilterListManager::loadEngineCacheIfValid):
    // the deserialized engine restored the rules but carries no
    // offered-rule counts; re-derive them from the same list texts the
    // cache metadata was validated against. The backend implementation
    // does not touch the restored engine and buffers nothing (see
    // RustAdblockBackend::addListStats), so a later build() can never
    // rebuild from these texts.
    for (const QString &text : listTexts)
        m_backend->addListStats(text);
}

void AdBlockClient::resetBlockedTotal()
{
    {
        QMutexLocker locker(&m_statsMutex);
        m_blockedTotal = 0;
        m_blockedPerSite.clear();
    }
    emit blockedCountChanged(0);
}

void AdBlockClient::noteBlocked()
{
    {
        QMutexLocker locker(&m_statsMutex);
        ++m_blockedTotal;
    }
    scheduleCounterSignal();
}

void AdBlockClient::noteBlockedForSite(const QString &firstPartyHost)
{
    {
        QMutexLocker locker(&m_statsMutex);
        ++m_blockedTotal;
        m_blockedPerSite[firstPartyHost.toLower()]++;
    }
    scheduleCounterSignal();
}

void AdBlockClient::scheduleCounterSignal()
{
    // RAM-01: at most one blockedCountChanged emission per coalescing
    // window. Only the caller that transitions the pending flag 0 -> 1
    // posts the (single) queued start request - a storm of blocked
    // requests from WebEngine's IO thread posts ONE cross-thread event
    // per window instead of one per block, and the timer then emits the
    // final cumulative total when it fires on this object's thread.
    // blockedTotal() stays exact at all times (callers poll freely).
    if (m_counterSignalPending.testAndSetOrdered(0, 1)) {
        QMetaObject::invokeMethod(this, [this]() {
            if (!m_counterSignalTimer->isActive())
                m_counterSignalTimer->start();
        }, Qt::QueuedConnection);
    }
}
