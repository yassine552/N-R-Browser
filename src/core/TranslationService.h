// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class AppConfig;

// A single language offered by a translation service.
struct TranslationLanguage
{
    QString code;   // "en", "ar", "fr", "zh-Hans", ...
    QString name;   // display name from the service (already localized there)
};

// Result of one text translation.
struct TranslationResult
{
    bool ok = false;
    QString translatedText;
    QString detectedSource; // filled when the service reports it ("" otherwise)
    QString errorMessage;   // human-readable, translated by the caller
};

// LibreTranslate-compatible translation client.
//
// NØR ships no translation cloud of its own and performs no scraping: the
// user points the browser at a translation service they choose — typically
// a self-hosted LibreTranslate instance (e.g. http://localhost:5000) or any
// server implementing the documented LibreTranslate REST API
// (GET /languages, POST /translate). Text leaves the device ONLY when the
// user explicitly invokes a translation action; the endpoint, the optional
// API key and every preference live in the local settings file.
//
// Security posture (mirrors FilterListManager):
//  - HTTPS endpoints only; plain HTTP is accepted exclusively for loopback
//    hosts so local/self-hosted instances keep working.
//  - Default Qt TLS validation (system CA store) — never weakened.
//  - NoLessSafeRedirectPolicy, 30 s transfer timeout, response size cap.
//  - No API key is ever hardcoded; the user's key is sent only to the
//    endpoint they configured, in the request body — never in a URL.
class TranslationService : public QObject
{
    Q_OBJECT
public:
    explicit TranslationService(AppConfig *config, QObject *parent = nullptr);

    // True when an endpoint is configured (and syntactically allowed).
    bool isConfigured() const;
    // The endpoint the user configured (normalized base URL).
    QUrl endpoint() const;

    // ---- static, unit-testable helpers ---------------------------------
    // Normalizes a user-entered base URL: trims, prepends https:// when the
    // scheme is missing, strips a trailing slash and known API suffixes.
    static QUrl normalizeBaseUrl(const QString &input);
    // Security policy: https, or http on a loopback host (local instances).
    static bool isAllowedBaseUrl(const QUrl &url);
    // True for loopback hosts (127.0.0.0/8, ::1, "localhost").
    static bool isLoopbackHost(const QString &host);
    // Parses a POST /translate JSON body. Accepts the documented shapes:
    //   {"translatedText": "..."}                       (plain)
    //   {"translatedText": "...", "detectedLanguage": {"language": "en"}}
    //   {"translatedText": [...]}                        (queued input)
    //   {"error": "..."}                                 (failure)
    static TranslationResult parseTranslateResponse(const QByteArray &body);
    // Parses GET /languages (array of {code, name} or {code, name, targets}).
    static QList<TranslationLanguage> parseLanguagesResponse(const QByteArray &body);
    // Splits `texts` into batches respecting both a per-batch item count and
    // a per-batch character budget (returns batch boundaries as indices).
    static QList<QPair<int, int>> splitIntoBatches(const QStringList &texts,
                                                   int maxItems, int maxChars);

    // ---- asynchronous API ------------------------------------------------
    // Translates one batch of plain-text segments from `source` to `target`
    // ("auto" lets the service detect the source language). `callback` is
    // always invoked, exactly once, on the GUI thread.
    using TranslateCallback = std::function<void(const QStringList &translated,
                                                 const QString &detectedSource,
                                                 const QString &errorMessage)>;
    void translate(const QStringList &texts, const QString &source,
                   const QString &target, TranslateCallback callback);

    // Fetches the service's language list. Empty list + non-empty error on
    // failure.
    using LanguagesCallback = std::function<void(const QList<TranslationLanguage> &,
                                                 const QString &errorMessage)>;
    void fetchLanguages(LanguagesCallback callback);

    // ---- language metadata (offline, no network) -------------------------
    // A curated common-language list used whenever the service cannot be
    // reached; codes are LibreTranslate-compatible BCP-47-ish codes.
    static QList<TranslationLanguage> commonLanguages();
    static QString languageDisplayName(const QString &code); // "" when unknown
    // Map an NØR UI language code ("en"/"ar"/"fr") to a translation code.
    static QString translationCodeForUiLanguage(const QString &uiLanguage);
    // Languages whose script is right-to-left (for correct rendering of
    // translated content).
    static bool isRightToLeftLanguage(const QString &code);

    // ---- translation history (URL + languages only, never page text) -----
    struct HistoryEntry
    {
        QString url;       // page URL (host+path, query stripped)
        QString from;      // detected/used source code ("auto" allowed)
        QString to;        // target code
        qint64 timestamp = 0; // epoch seconds
    };
    static QList<HistoryEntry> parseHistory(const QString &json);
    static QString serializeHistory(const QList<HistoryEntry> &entries);
    // Appends an entry (newest first), caps the list at kMaxHistoryEntries,
    // persists it when `keepHistory` is enabled, and never stores page text.
    void recordHistoryEntry(const QUrl &pageUrl, const QString &from, const QString &to);
    QList<HistoryEntry> history() const;
    void clearHistory();

    static constexpr int kMaxHistoryEntries = 100;

signals:
    // Emitted after the history list changed (entry added or cleared).
    void historyChanged();

private:
    AppConfig *m_config = nullptr;
    QNetworkAccessManager *m_nam = nullptr;
};
