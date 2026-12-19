// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <engine/PageTranslator.h>

#include <core/AppConfig.h>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <core/TranslationService.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QUrl>
#include <QWebEngineScript>

namespace {
// Safety caps: pages beyond these limits are translated only partially
// (reported honestly through progress), never freezing the browser or
// blasting the service with megabytes.
constexpr int kMaxNodes = 2500;
constexpr int kMaxChars = 150000;
constexpr int kMaxTitleChars = 500;
// Batching bounds (kept in step with TranslationService's own limits).
constexpr int kBatchItems = 40;
constexpr int kBatchChars = 6000;

// ---- JS injected into the page (ApplicationWorld: isolated globals,
// ---- shared DOM; page scripts cannot see or tamper with the snapshot).
const char kCollectScript[] = R"NORJS((function () {
    try {
        var S = window.__norTr;
        if (!S) S = window.__norTr = { items: [], title: '', on: false };
        S.items = [];
        S.title = document.title || '';
        S.on = true;
        var SKIP = { SCRIPT: 1, STYLE: 1, NOSCRIPT: 1, CODE: 1, PRE: 1,
                     TEXTAREA: 1, SVG: 1, MATH: 1, IFRAME: 1, CANVAS: 1,
                     TEMPLATE: 1, SELECT: 1, OPTION: 1, AUDIO: 1, VIDEO: 1 };
        var MAX_NODES = %1, MAX_CHARS = %2;
        var walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT, {
            acceptNode: function (n) {
                var p = n.parentElement;
                if (!p || SKIP[p.tagName]) return NodeFilter.FILTER_REJECT;
                if (!n.nodeValue || !n.nodeValue.trim()) return NodeFilter.FILTER_REJECT;
                if (p.isContentEditable) return NodeFilter.FILTER_REJECT;
                if (p.closest('[translate="no"]')) return NodeFilter.FILTER_REJECT;
                return NodeFilter.FILTER_ACCEPT;
            }
        });
        var texts = [], chars = 0;
        while (walker.nextNode() && S.items.length < MAX_NODES) {
            var t = walker.currentNode.nodeValue;
            if (!t.trim()) continue;
            chars += t.length;
            if (chars > MAX_CHARS) break;
            S.items.push({ node: walker.currentNode, original: t });
            texts.push(t);
        }
        return JSON.stringify({ texts: texts, title: S.title,
                                lang: (document.documentElement.lang || '') });
    } catch (e) {
        return JSON.stringify({ texts: [], title: '', lang: '', error: String(e) });
    }
})())NORJS";

const char kApplyScript[] = R"NORJS((function () {
    try {
        var S = window.__norTr;
        if (!S) return;
        var map = %1, rtl = %2;
        for (var k = 0; k < map.length; k++) {
            var rec = S.items[map[k].i];
            if (!rec || !rec.node || typeof rec.node.nodeValue !== 'string') continue;
            if (map[k].t === null || map[k].t === undefined) continue;
            rec.node.nodeValue = map[k].t;
            if (rtl && rec.node.parentElement)
                rec.node.parentElement.setAttribute('dir', 'auto');
        }
    } catch (e) { /* never break the page */ }
})())NORJS";

const char kRestoreScript[] = R"NORJS((function () {
    try {
        var S = window.__norTr;
        if (!S) return 'idle';
        for (var k = 0; k < S.items.length; k++) {
            var rec = S.items[k];
            if (rec && rec.node && typeof rec.node.nodeValue === 'string' && rec.original)
                rec.node.nodeValue = rec.original;
        }
        if (S.title) document.title = S.title;
        S.on = false;
        return 'ok';
    } catch (e) { return 'err'; }
})())NORJS";

const char kTitleScript[] = R"NORJS((function () {
    try {
        var S = window.__norTr;
        if (!S) return;
        if (%1 === null) return;
        document.title = %1;
    } catch (e) { /* never break the page */ }
})())NORJS";

QString jsStringLiteral(const QString &text)
{
    // JSON-encode (handles quotes, backslashes, newlines, control chars
    // and non-ASCII) — a valid JS string literal by construction.
    return QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact))
        .mid(1).chopped(1);
}
} // namespace

PageTranslator::PageTranslator(QWebEnginePage *page, AppConfig *config,
                               TranslationService *translations, QObject *parent)
    : QObject(parent)
    , m_page(page)
    , m_config(config)
    , m_translations(translations)
{
}

QString PageTranslator::defaultTargetLanguage() const
{
    AppConfig *config = m_config;
    const QString configured = config ? config->translationTargetLanguage() : QString();
    if (!configured.isEmpty())
        return configured;
    const QString uiLanguage = config ? config->language() : QStringLiteral("en");
    return TranslationService::translationCodeForUiLanguage(uiLanguage);
}

bool PageTranslator::pageSupportsTranslation(const QUrl &url)
{
    // Internal pages (nor://) never leave the device; other custom schemes
    // (about:, file:, data:) are equally out of scope.
    const QString scheme = url.scheme();
    return scheme == QLatin1String("http") || scheme == QLatin1String("https");
}

void PageTranslator::setState(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit stateChanged(state);
}

void PageTranslator::reset()
{
    m_batches.clear();
    m_texts.clear();
    m_currentBatch = 0;
    m_appliedNodes = 0;
    m_pageTitle.clear();
    m_detected.clear();
    m_error.clear();
    setState(State::Idle);
}

void PageTranslator::fail(const QString &message)
{
    m_error = message;
    m_batches.clear();
    setState(State::Failed);
}

void PageTranslator::translateTo(const QString &targetCode)
{
    if (m_state == State::Translating)
        return; // a run is already in flight for this page
    if (targetCode.isEmpty())
        return;
    if (!m_page || !pageSupportsTranslation(m_page->url())) {
        fail(tr("This page cannot be translated."));
        return;
    }
    m_error.clear();
    // Translating a translated page: restore first (fresh snapshot).
    if (m_state == State::Translated)
        restore();
    m_target = targetCode;
    collectAndTranslate();
}

void PageTranslator::collectAndTranslate()
{
    setState(State::Translating);
    emit progress(0, 1);
    const QString script = QString::fromLatin1(kCollectScript)
                               .arg(kMaxNodes)
                               .arg(kMaxChars);
    m_page->runJavaScript(script, QWebEngineScript::ApplicationWorld,
                          [this](const QVariant &result) {
        const QJsonObject data = QJsonDocument::fromJson(result.toString().toUtf8()).object();
        if (data.contains(QLatin1String("error"))) {
            fail(tr("Could not read the page text."));
            return;
        }
        m_texts.clear();
        const QJsonArray texts = data.value(QLatin1String("texts")).toArray();
        for (const QJsonValue &v : texts)
            m_texts.append(v.toString());
        m_pageTitle = data.value(QLatin1String("title")).toString();
        if (m_texts.isEmpty()) {
            fail(tr("No translatable text found on this page."));
            return;
        }
                TranslationService *service = m_translations;
        if (!service) {
            fail(tr("No translation service is configured. Set one in Settings > Translation."));
            return;
        }
        if (!service->isConfigured()) {
            fail(tr("No translation service is configured. Set one in Settings > Translation."));
            return;
        }
        m_batches = TranslationService::splitIntoBatches(
            m_texts, kBatchItems, kBatchChars);
        m_currentBatch = 0;
        m_appliedNodes = 0;
        emit progress(0, m_batches.size());
        translateNextBatch();
    });
}

void PageTranslator::translateNextBatch()
{
    if (m_currentBatch >= m_batches.size()) {
        // All batches applied.
        translateTitle();
        return;
    }
        TranslationService *service = m_translations;
    if (!service) {
        fail(tr("Translation service unavailable."));
        return;
    }
    const auto range = m_batches.at(m_currentBatch);
    QStringList batchTexts;
    batchTexts.reserve(range.second - range.first);
    for (int i = range.first; i < range.second; ++i)
        batchTexts.append(m_texts.at(i));

    // MEM-01 (audit §3): this callback can be delivered after the
    // translator — and its WebPage — are destroyed (tab close, teardown):
    // the reply's finished connection is owned by the app-lifetime
    // TranslationService, not by this object. A QPointer guard turns every
    // late delivery into a no-op instead of a use-after-free; the reply
    // itself is owned and deleteLater()d by the service's network access
    // manager either way, so nothing leaks and nothing dangles.
    QPointer<PageTranslator> guard(this);
    service->translate(batchTexts, QStringLiteral("auto"), m_target,
                       [guard, range](const QStringList &translated,
                                             const QString &detectedSource,
                                             const QString &errorMessage) {
        PageTranslator *self = guard.data();
        if (!self)
            return; // translator destroyed while the batch reply was in flight
        if (self->m_state != State::Translating)
            return; // user restored / navigated mid-flight
        if (!errorMessage.isEmpty()) {
            self->fail(errorMessage);
            return;
        }
        if (!detectedSource.isEmpty())
            self->m_detected = detectedSource;

        if (translated.size() == range.second - range.first) {
            // Aligned response: apply node-by-node.
            QJsonArray map;
            for (int i = 0; i < translated.size(); ++i) {
                QJsonObject entry;
                entry.insert(QStringLiteral("i"), range.first + i);
                entry.insert(QStringLiteral("t"), translated.at(i));
                map.append(entry);
            }
            const QString script = QString::fromLatin1(kApplyScript)
                                       .arg(QString::fromUtf8(QJsonDocument(map).toJson(QJsonDocument::Compact)))
                                       .arg(TranslationService::isRightToLeftLanguage(self->m_target) ? QLatin1String("true")
                                                                                                : QLatin1String("false"));
            // Page-scoped callback: cancelled with the page, so the page's
            // own teardown (the only way the translator dies in production)
            // is safe by construction (verified in the audit, §3).
            self->m_page->runJavaScript(script, QWebEngineScript::ApplicationWorld,
                                  [self](const QVariant &) {
                self->m_appliedNodes += 1;
                emit self->progress(self->m_currentBatch + 1, self->m_batches.size());
                self->m_currentBatch += 1;
                self->translateNextBatch();
            });
        } else {
            // Size mismatch (service answered the queue with one blob):
            // re-run this batch one segment at a time so every node still
            // receives its own, correctly aligned text. Each single-segment
            // reply always aligns, so no further fallback is needed; a
            // failure mid-way fails the run (later callbacks no-op).
            for (int i = range.first; i < range.second; ++i) {
                const int nodeIndex = i;
                self->m_translations->translate({ self->m_texts.at(nodeIndex) }, QStringLiteral("auto"), self->m_target,
                                   [guard, nodeIndex](const QStringList &single,
                                                     const QString &,
                                                     const QString &singleError) {
                    // MEM-01: same lifetime guard as the batch path — up to
                    // kBatchItems of these can be in flight at once, each
                    // delivered after the translator may be gone.
                    PageTranslator *segSelf = guard.data();
                    if (!segSelf)
                        return;
                    if (segSelf->m_state != State::Translating)
                        return;
                    if (!singleError.isEmpty()) {
                        segSelf->fail(singleError);
                        return;
                    }
                    if (!single.isEmpty())
                        segSelf->applySegment(nodeIndex, single.first());
                });
            }
            emit self->progress(self->m_currentBatch + 1, self->m_batches.size());
            self->m_currentBatch += 1;
            self->translateNextBatch();
        }
    });
}

void PageTranslator::applySegment(int nodeIndex, const QString &text)
{
    QJsonArray map;
    QJsonObject entry;
    entry.insert(QStringLiteral("i"), nodeIndex);
    entry.insert(QStringLiteral("t"), text);
    map.append(entry);
    const QString script = QString::fromLatin1(kApplyScript)
                               .arg(QString::fromUtf8(QJsonDocument(map).toJson(QJsonDocument::Compact)))
                               .arg(TranslationService::isRightToLeftLanguage(m_target) ? QLatin1String("true")
                                                                                        : QLatin1String("false"));
    m_page->runJavaScript(script, QWebEngineScript::ApplicationWorld,
                          [](const QVariant &) {});
}

void PageTranslator::translateTitle()
{
        TranslationService *service = m_translations;
    const QString title = m_pageTitle.trimmed();
    if (!service || !service->isConfigured() || title.isEmpty()
        || title.size() > kMaxTitleChars) {
        finishRun();
        return;
    }
    // MEM-01: same lifetime guard as the batch path — the title reply can
    // arrive after the tab (and this translator) is already gone.
    QPointer<PageTranslator> guard(this);
    service->translate({ title }, QStringLiteral("auto"), m_target,
                       [guard](const QStringList &translated, const QString &,
                              const QString &) {
        PageTranslator *self = guard.data();
        if (!self)
            return;
        if (self->m_state != State::Translating)
            return;
        if (!translated.isEmpty() && !translated.first().isEmpty()) {
            const QString script = QString::fromLatin1(kTitleScript)
                                       .arg(jsStringLiteral(translated.first()));
            self->m_page->runJavaScript(script, QWebEngineScript::ApplicationWorld,
                                  [](const QVariant &) {});
        }
        self->finishRun();
    });
}

void PageTranslator::finishRun()
{
    const QString from = m_detected.isEmpty() ? QStringLiteral("auto") : m_detected;
    setState(State::Translated);
    emit progress(m_batches.size(), m_batches.size());
    emit translated(from, m_target);
    // History: URL + language pair only (never page text), regular
    // sessions only.
        TranslationService *service = m_translations;
    if (service && m_page->profile() && !m_page->profile()->isOffTheRecord())
        service->recordHistoryEntry(m_page->url(), from, m_target);
}

void PageTranslator::restore()
{
    if (!m_page)
        return;
    m_page->runJavaScript(QString::fromLatin1(kRestoreScript),
                          QWebEngineScript::ApplicationWorld,
                          [this](const QVariant &) {
        m_batches.clear();
        m_currentBatch = 0;
        m_appliedNodes = 0;
        // A new run may already be in flight (translateTo restores the old
        // text first, then immediately collects again): its state must win.
        if (m_state != State::Translating)
            setState(State::Idle);
    });
}

void PageTranslator::maybeOfferAfterLoad()
{
    if (!m_page || m_state != State::Idle)
        return;
        AppConfig *config = m_config;
    TranslationService *service = m_translations;
    if (!config || !service || !service->isConfigured())
        return;
    if (!config->translationOfferPages())
        return;
    if (!pageSupportsTranslation(m_page->url()))
        return;
    const QString target = defaultTargetLanguage();
    m_page->runJavaScript(
        QStringLiteral("(function(){try{return (document.documentElement.lang||'');}catch(e){return '';}})()"),
        QWebEngineScript::ApplicationWorld, [this, target](const QVariant &result) {
        const QString declared = result.toString().trimmed().toLower();
        if (declared.isEmpty())
            return; // no declared language: stay silent (no detection cost)
        const QString pageLang = declared.section(QLatin1Char('-'), 0, 0);
        if (pageLang.isEmpty() || pageLang == target.toLower().section(QLatin1Char('-'), 0, 0))
            return;
        if (m_state != State::Idle)
            return;
        setState(State::Offering);
        emit offerTranslation(pageLang, target);
    });
}
