// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QObject>
#include <QString>

class AppConfig;
class QWebEnginePage;
class TranslationService;

// Full-page translation for one WebEngine page.
//
// How it works (and why):
//  1. A collector script (ApplicationWorld — isolated JS globals, shared
//     DOM) walks the live DOM and snapshots every translatable text node,
//     skipping script/style/code/pre, contenteditable regions, elements
//     marked translate="no" and the browser's own injected UI.
//  2. Texts are sent to the user-configured translation service in
//     bounded batches. Layout, styles, links and functionality are
//     untouched — only text node values change, so the page keeps its
//     exact structure.
//  3. Translated segments are written back node-by-node; when the target
//     (or source) language is right-to-left, the affected elements get
//     dir="auto" so Arabic/Hebrew/... content renders correctly.
//  4. "Show original" restores every snapshotted node — the page returns
//     byte-for-byte to its pre-translation text.
//
// Privacy: NOTHING is sent until the user explicitly invokes a
// translation. The service endpoint is user-configured (see
// TranslationService). Dynamic content added after the pass is not
// translated (documented limitation).
class PageTranslator : public QObject
{
    Q_OBJECT
public:
    enum class State {
        Idle,        // no translation on this page (yet)
        Offering,    // language differs and the user was offered (no text sent)
        Translating, // batches in flight
        Translated,  // page shows translated text; original is restorable
        Failed,      // last attempt failed (message in lastError())
    };
    Q_ENUM(State)

    // Services are constructor-injected (nullable: a null config or
    // service disables the corresponding behaviour exactly like the
    // former "no application yet" case). The class never reaches
    // through the page's window to the application hub.
    //
    // MEM-01: the page parameter is the QWebEnginePage interface the
    // translator actually uses (runJavaScript / url / profile); the app
    // passes its WebPage, and tests can pass a plain page. The translator
    // is owned by the page (QObject child) and dies with it — e.g. when
    // the tab closes while translation replies are still in flight; the
    // network callbacks carry a QPointer guard for exactly that case.
    explicit PageTranslator(QWebEnginePage *page, AppConfig *config,
                            TranslationService *translations,
                            QObject *parent = nullptr);

    State state() const { return m_state; }
    QString targetLanguage() const { return m_target; }
    QString detectedLanguage() const { return m_detected; }
    QString lastError() const { return m_error; }

    // The code translation should target by default: the user's setting,
    // falling back to the UI language.
    QString defaultTargetLanguage() const;

    // Translates the page into `targetCode` (LibreTranslate-style code).
    // Safe to call from any state: an active run is ignored, an already
    // translated page is restored first when the target changes.
    void translateTo(const QString &targetCode);

    // Puts the original text back (no network involved).
    void restore();

    // Resets the state machine when the page navigates (the JS snapshot
    // dies with the old document anyway).
    void reset();

    // Auto-offer check: runs after a successful load when the user enabled
    // "offer to translate pages in other languages". Reads the document's
    // declared language (no network); emits offerTranslation() when it
    // differs from the target. Sending text still requires the user's
    // explicit click.
    void maybeOfferAfterLoad();

    // True when full-page translation makes sense for this page's URL
    // (http/https only — internal nor:// pages are never sent anywhere).
    static bool pageSupportsTranslation(const QUrl &url);

signals:
    void stateChanged(PageTranslator::State newState);
    void progress(int batchesDone, int batchesTotal);
    // Emitted by maybeOfferAfterLoad(): the chrome should show the
    // "Translate this page?" prompt (still needs an explicit click).
    void offerTranslation(const QString &pageLanguage, const QString &targetCode);
    // Emitted at the end of a successful run.
    void translated(const QString &fromCode, const QString &toCode);

private:
    void setState(State state);
    void fail(const QString &message);
    void collectAndTranslate();
    void translateNextBatch();
    void applySegment(int nodeIndex, const QString &text);
    // Applies translated <title> (kept out of the node walk on purpose).
    void translateTitle();
    void finishRun();

    QWebEnginePage *m_page = nullptr;
    AppConfig *m_config = nullptr;            // injected (nullable)
    TranslationService *m_translations = nullptr; // injected (nullable)
    State m_state = State::Idle;
    QString m_target;
    QString m_detected;
    QString m_error;
    QString m_pageTitle;      // original <title>, restored by restore()
    QStringList m_texts;      // collected originals (aligned with page items)
    QList<QPair<int, int>> m_batches;
    int m_currentBatch = 0;
    int m_appliedNodes = 0;
};
