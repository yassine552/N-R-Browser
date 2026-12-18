// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <core/TranslationService.h>

#include <core/AppConfig.h>

#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

using namespace std::chrono_literals;

namespace {
// Hard safety limits for a browser-integrated translation client.
constexpr auto kRequestTimeout = 30s;          // per HTTP request
constexpr qint64 kMaxResponseBytes = 8 * 1024 * 1024; // 8 MB per response
constexpr qint64 kResponseBufferSlack = 64 * 1024;   // read-buffer headroom over the cap
constexpr int kBatchMaxItems = 40;             // segments per request
constexpr int kBatchMaxChars = 6000;           // characters per request

// SEC-02: the response-size gate used to run only AFTER the body was
// fully buffered (post-hoc), so a misbehaving user-configured endpoint
// could grow the reply buffer unbounded — bounded only by the 30 s
// transfer timeout. The cap is preventive now, in two layers:
//   1. the read-buffer ceiling stops the transfer outright even if no
//      reader ever drains the socket;
//   2. a readyRead check aborts the reply as soon as the body provably
//      exceeds the budget, so `finished` arrives promptly with an error
//      instead of after gigabytes of buffering.
// The receiver of the connection is the reply itself: the check dies
// with it, nothing outlives the reply, and delivery stays on the
// service thread exactly as before.
void capResponseSize(QNetworkReply *reply)
{
    reply->setReadBufferSize(kMaxResponseBytes + kResponseBufferSlack);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply]() {
        if (reply->size() > kMaxResponseBytes) {
            // Mark the reason: after abort() neither size() nor the error
            // code reliably says "oversized" any more (size() reports the
            // announced Content-Length, and abort maps to the generic
            // OperationCanceledError), so the finished handler reads this
            // marker back to keep its error message truthful.
            reply->setProperty("norOversizeAborted", true);
            reply->abort();
        }
    });
}

QString stripTrailingSlash(QString path)
{
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    return path;
}
} // namespace

TranslationService::TranslationService(AppConfig *config, QObject *parent)
    : QObject(parent)
    , m_config(config)
{
    // One NAM for the whole service, parented here so replies can never
    // outlive it. Default TLS validation is never touched.
    m_nam = new QNetworkAccessManager(this);
    m_nam->setTransferTimeout(kRequestTimeout);
}

bool TranslationService::isConfigured() const
{
    return isAllowedBaseUrl(endpoint());
}

QUrl TranslationService::endpoint() const
{
    return m_config ? normalizeBaseUrl(m_config->translationEndpoint()) : QUrl();
}

// ---------------------------------------------------------------- helpers

QUrl TranslationService::normalizeBaseUrl(const QString &input)
{
    QString text = input.trimmed();
    if (text.isEmpty())
        return QUrl();
    // Accept "libretranslate.example" (no scheme) as https.
    if (!text.contains(QLatin1String("://")))
        text.prepend(QLatin1String("https://"));
    QUrl url = QUrl::fromUserInput(text);
    if (!url.isValid())
        return QUrl();
    // Drop API path suffixes users habitually paste.
    QString path = stripTrailingSlash(url.path());
    for (const char *suffix : {"/translate", "/languages", "/detect"}) {
        const QString s = QString::fromLatin1(suffix);
        if (path.endsWith(s, Qt::CaseInsensitive))
            path.chop(s.size());
    }
    path = stripTrailingSlash(path);
    QUrl normalized = url;
    // Empty path (no trailing slash) keeps the URL tidy; consumers append
    // "/translate" / "/languages" themselves.
    normalized.setPath(path);
    return normalized;
}

bool TranslationService::isLoopbackHost(const QString &host)
{
    if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    const QHostAddress address(host);
    return !address.isNull() && address.isLoopback();
}

bool TranslationService::isAllowedBaseUrl(const QUrl &url)
{
    if (!url.isValid() || url.host().isEmpty())
        return false;
    const QString scheme = url.scheme();
    if (scheme == QLatin1String("https"))
        return true;
    if (scheme == QLatin1String("http"))
        return isLoopbackHost(url.host()); // local self-hosted instance
    return false;
}

TranslationResult TranslationService::parseTranslateResponse(const QByteArray &body)
{
    TranslationResult result;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        result.errorMessage = QStringLiteral("Malformed response from the translation service.");
        return result;
    }
    const QJsonObject obj = doc.object();
    if (obj.contains(QLatin1String("error"))) {
        const QJsonValue err = obj.value(QLatin1String("error"));
        // LibreTranslate reports {"error": "message"}; some builds nest a
        // {"error": {"message": ...}} object.
        if (err.isObject())
            result.errorMessage = err.toObject().value(QLatin1String("message")).toString();
        else
            result.errorMessage = err.toString();
        if (result.errorMessage.isEmpty())
            result.errorMessage = QStringLiteral("The translation service reported an error.");
        return result;
    }
    // Detection is reported in both the single-string and the queued-array
    // shapes — extract it before branching.
    QString detectedSource;
    const QJsonValue detected = obj.value(QLatin1String("detectedLanguage"));
    if (detected.isObject())
        detectedSource = detected.toObject().value(QLatin1String("language")).toString();
    else if (detected.isArray() && !detected.toArray().isEmpty())
        detectedSource = detected.toArray().at(0).toObject()
                             .value(QLatin1String("language")).toString();
    const QJsonValue text = obj.value(QLatin1String("translatedText"));
    if (text.isString()) {
        result.ok = true;
        result.translatedText = text.toString();
        result.detectedSource = detectedSource;
        return result;
    }
    if (text.isArray()) {
        // Queued input mode: array of strings (or {translatedText} objects).
        QStringList parts;
        const QJsonArray array = text.toArray();
        for (const QJsonValue &v : array) {
            if (v.isString())
                parts.append(v.toString());
            else if (v.isObject())
                parts.append(v.toObject().value(QLatin1String("translatedText")).toString());
        }
        if (!parts.isEmpty()) {
            result.ok = true;
            result.translatedText = parts.join(QChar::LineFeed);
            result.detectedSource = detectedSource;
            return result;
        }
    }
    result.errorMessage = QStringLiteral("The translation service returned no text.");
    return result;
}

QList<TranslationLanguage> TranslationService::parseLanguagesResponse(const QByteArray &body)
{
    QList<TranslationLanguage> languages;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray())
        return languages;
    const QJsonArray array = doc.array();
    for (const QJsonValue &v : array) {
        if (!v.isObject())
            continue;
        const QJsonObject obj = v.toObject();
        TranslationLanguage lang;
        lang.code = obj.value(QLatin1String("code")).toString();
        lang.name = obj.value(QLatin1String("name")).toString();
        if (!lang.code.isEmpty() && !lang.name.isEmpty())
            languages.append(lang);
    }
    return languages;
}

QList<QPair<int, int>> TranslationService::splitIntoBatches(const QStringList &texts,
                                                            int maxItems, int maxChars)
{
    QList<QPair<int, int>> batches;
    if (texts.isEmpty() || maxItems <= 0 || maxChars <= 0)
        return batches;
    int start = 0;
    int items = 0;
    int chars = 0;
    for (int i = 0; i < texts.size(); ++i) {
        const int len = texts.at(i).size();
        // A single segment longer than the budget becomes its own batch
        // (never split mid-segment: segment boundaries are the units the
        // page can replace atomically).
        const bool wouldOverflow = items > 0
                                   && (items + 1 > maxItems || chars + len > maxChars);
        if (wouldOverflow) {
            batches.append(qMakePair(start, i));
            start = i;
            items = 0;
            chars = 0;
        }
        ++items;
        chars += len;
    }
    batches.append(qMakePair(start, texts.size()));
    return batches;
}

// ------------------------------------------------------------ async API

void TranslationService::translate(const QStringList &texts, const QString &source,
                                   const QString &target, TranslateCallback callback)
{
    if (texts.isEmpty()) {
        callback(QStringList(), QString(), QString());
        return;
    }
    const QUrl base = endpoint();
    if (!isAllowedBaseUrl(base)) {
        callback(QStringList(), QString(),
                 QStringLiteral("No translation service is configured. Set one in Settings > Translation."));
        return;
    }
    QUrl url = base;
    url.setPath(base.path() + QStringLiteral("/translate"));

    QJsonObject payload;
    // LibreTranslate's queued-input mode: one string array in, one array
    // out — a perfect fit for batching and it keeps segment boundaries.
    payload.insert(QStringLiteral("q"), QJsonArray::fromStringList(texts));
    payload.insert(QStringLiteral("source"), source.isEmpty()
                        ? QStringLiteral("auto") : source);
    payload.insert(QStringLiteral("target"), target);
    payload.insert(QStringLiteral("format"), QStringLiteral("text"));
    const QString apiKey = m_config ? m_config->translationApiKey() : QString();
    if (!apiKey.isEmpty())
        payload.insert(QStringLiteral("api_key"), apiKey);

    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader(QByteArrayLiteral("User-Agent"),
                         QByteArrayLiteral("NOR-Browser/1.0 (translation)"));

    QNetworkReply *reply = m_nam->post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    capResponseSize(reply);
    connect(reply, &QNetworkReply::finished, this, [reply, texts, callback]() {
        reply->deleteLater();
        // Oversize = the readyRead cap aborted the transfer, or a body
        // that finished/was cut off already provably over budget
        // (size(): announced Content-Length; bytesAvailable(): bytes the
        // socket buffered — covers a stalled chunked body whose announced
        // length is unknown).
        const bool oversize = reply->property("norOversizeAborted").toBool()
                              || reply->size() > kMaxResponseBytes
                              || reply->bytesAvailable() > kMaxResponseBytes;
        if (reply->error() != QNetworkReply::NoError) {
            // Give the user something actionable for the common cases.
            // A cap abort (SEC-02) reports its own truthful reason before
            // the generic per-error mapping: a body already provably
            // over budget was rejected for its size, not its transport.
            QString message;
            if (oversize) {
                message = QStringLiteral("The translation service response is suspiciously large.");
                callback(QStringList(), QString(), message);
                return;
            }
            switch (reply->error()) {
            case QNetworkReply::AuthenticationRequiredError:
            case QNetworkReply::ContentAccessDenied:
            case QNetworkReply::ContentOperationNotPermittedError:
                message = QStringLiteral("The translation service rejected the request (missing or invalid API key).");
                break;
            case QNetworkReply::HostNotFoundError:
                message = QStringLiteral("Translation service host not found. Check the endpoint in Settings > Translation.");
                break;
            case QNetworkReply::ConnectionRefusedError:
                message = QStringLiteral("Could not connect to the translation service.");
                break;
            case QNetworkReply::OperationCanceledError:
                message = QStringLiteral("The translation service timed out.");
                break;
            case QNetworkReply::SslHandshakeFailedError:
                message = QStringLiteral("Secure connection to the translation service failed.");
                break;
            default:
                message = QStringLiteral("Translation request failed: %1")
                              .arg(reply->errorString());
                break;
            }
            callback(QStringList(), QString(), message);
            return;
        }
        if (oversize) {
            callback(QStringList(), QString(),
                     QStringLiteral("The translation service response is suspiciously large."));
            return;
        }
        const TranslationResult result = parseTranslateResponse(reply->readAll());
        if (!result.ok) {
            callback(QStringList(), result.detectedSource, result.errorMessage);
            return;
        }
        // The service may answer a queued request with one array (aligned
        // with the input) — parseTranslateResponse joined it with newlines;
        // split it back apart preserving segment count when possible.
        QStringList translated;
        if (result.translatedText.contains(QChar::LineFeed)) {
            translated = result.translatedText.split(QChar::LineFeed);
            if (translated.size() != texts.size())
                translated.clear(); // fall back to single-blob handling
        }
        if (translated.isEmpty()) {
            // Single-string answer for a multi-segment request: return the
            // whole blob as segment 0; callers handle a size mismatch by
            // falling back to whole-page rendering for that batch.
            translated = QStringList{ result.translatedText };
        }
        callback(translated, result.detectedSource, QString());
    });
}

void TranslationService::fetchLanguages(LanguagesCallback callback)
{
    const QUrl base = endpoint();
    if (!isAllowedBaseUrl(base)) {
        callback({}, QStringLiteral("No translation service is configured."));
        return;
    }
    QUrl url = base;
    url.setPath(base.path() + QStringLiteral("/languages"));
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setRawHeader(QByteArrayLiteral("User-Agent"),
                         QByteArrayLiteral("NOR-Browser/1.0 (translation)"));
    QNetworkReply *reply = m_nam->get(request);
    // Same SEC-02 preventive cap as /translate: the languages endpoint is
    // the same user-configured server, and this path previously had no
    // size gate at all (not even the old post-hoc check).
    capResponseSize(reply);
    connect(reply, &QNetworkReply::finished, this, [reply, callback]() {
        reply->deleteLater();
        const bool oversize = reply->property("norOversizeAborted").toBool()
                              || reply->size() > kMaxResponseBytes
                              || reply->bytesAvailable() > kMaxResponseBytes;
        if (reply->error() != QNetworkReply::NoError) {
            if (oversize) {
                callback({}, QStringLiteral("The language list response is suspiciously large."));
                return;
            }
            callback({}, reply->errorString());
            return;
        }
        if (oversize) {
            callback({}, QStringLiteral("The language list response is suspiciously large."));
            return;
        }
        callback(parseLanguagesResponse(reply->readAll()), QString());
    });
}

// -------------------------------------------------------- language metadata

QList<TranslationLanguage> TranslationService::commonLanguages()
{
    struct Lang { const char *code; const char *name; };
    static const Lang kLanguages[] = {
        { "ar", "Arabic" },      { "bg", "Bulgarian" },   { "zh-Hans", "Chinese (Simplified)" },
        { "zh-Hant", "Chinese (Traditional)" }, { "cs", "Czech" }, { "da", "Danish" },
        { "nl", "Dutch" },       { "en", "English" },     { "et", "Estonian" },
        { "fi", "Finnish" },     { "fr", "French" },      { "de", "German" },
        { "el", "Greek" },       { "he", "Hebrew" },      { "hi", "Hindi" },
        { "hu", "Hungarian" },   { "id", "Indonesian" },  { "ga", "Irish" },
        { "it", "Italian" },     { "ja", "Japanese" },    { "ko", "Korean" },
        { "lt", "Lithuanian" },  { "lv", "Latvian" },     { "ms", "Malay" },
        { "nb", "Norwegian Bokmål" }, { "pl", "Polish" },{ "pt", "Portuguese" },
        { "pt-BR", "Portuguese (Brazil)" }, { "ro", "Romanian" }, { "ru", "Russian" },
        { "sk", "Slovak" },      { "sl", "Slovenian" },   { "es", "Spanish" },
        { "sv", "Swedish" },     { "th", "Thai" },        { "tr", "Turkish" },
        { "uk", "Ukrainian" },   { "ur", "Urdu" },        { "vi", "Vietnamese" },
    };
    QList<TranslationLanguage> list;
    list.reserve(int(std::size(kLanguages)));
    for (const Lang &l : kLanguages)
        list.append({ QString::fromLatin1(l.code), QString::fromLatin1(l.name) });
    return list;
}

QString TranslationService::languageDisplayName(const QString &code)
{
    const QList<TranslationLanguage> langs = commonLanguages();
    for (const TranslationLanguage &l : langs) {
        if (l.code == code)
            return l.name;
    }
    return QString();
}

QString TranslationService::translationCodeForUiLanguage(const QString &uiLanguage)
{
    // NØR UI codes map 1:1 onto LibreTranslate codes for the shipped UIs.
    if (uiLanguage == QLatin1String("ar") || uiLanguage == QLatin1String("fr"))
        return uiLanguage;
    return QStringLiteral("en");
}

bool TranslationService::isRightToLeftLanguage(const QString &code)
{
    // Script-based RTL set covered by the common language list.
    static const char *kRtl[] = { "ar", "fa", "he", "ur", "ps", "sd", "ckb", "dv", "yi" };
    for (const char *rtl : kRtl) {
        if (code == QLatin1String(rtl))
            return true;
    }
    return false;
}

// ------------------------------------------------------------------ history

QList<TranslationService::HistoryEntry> TranslationService::parseHistory(const QString &json)
{
    QList<HistoryEntry> entries;
    if (json.trimmed().isEmpty())
        return entries;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray())
        return entries;
    const QJsonArray array = doc.array();
    for (const QJsonValue &v : array) {
        if (!v.isObject())
            continue;
        const QJsonObject obj = v.toObject();
        HistoryEntry entry;
        entry.url = obj.value(QLatin1String("url")).toString();
        entry.from = obj.value(QLatin1String("from")).toString();
        entry.to = obj.value(QLatin1String("to")).toString();
        entry.timestamp = obj.value(QLatin1String("t")).toVariant().toLongLong();
        if (!entry.url.isEmpty() && !entry.to.isEmpty() && entry.timestamp > 0)
            entries.append(entry);
    }
    return entries;
}

QString TranslationService::serializeHistory(const QList<HistoryEntry> &entries)
{
    QJsonArray array;
    for (const HistoryEntry &e : entries) {
        QJsonObject obj;
        obj.insert(QStringLiteral("url"), e.url);
        obj.insert(QStringLiteral("from"), e.from);
        obj.insert(QStringLiteral("to"), e.to);
        obj.insert(QStringLiteral("t"), double(e.timestamp));
        array.append(obj);
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

void TranslationService::recordHistoryEntry(const QUrl &pageUrl, const QString &from, const QString &to)
{
    if (!m_config || !m_config->translationKeepHistory())
        return;
    HistoryEntry entry;
    // Strip the query string: page text is NEVER stored, and a bare
    // host+path cannot leak search terms embedded in URLs.
    QUrl trimmed = pageUrl;
    trimmed.setQuery(QString());
    trimmed.setFragment(QString());
    entry.url = trimmed.toString();
    entry.from = from;
    entry.to = to;
    entry.timestamp = QDateTime::currentSecsSinceEpoch();

    QList<HistoryEntry> entries = history();
    entries.prepend(entry);
    while (entries.size() > kMaxHistoryEntries)
        entries.removeLast();
    m_config->setTranslationHistory(serializeHistory(entries));
    emit historyChanged();
}

QList<TranslationService::HistoryEntry> TranslationService::history() const
{
    return m_config ? parseHistory(m_config->translationHistory()) : QList<HistoryEntry>();
}

void TranslationService::clearHistory()
{
    if (!m_config)
        return;
    m_config->setTranslationHistory(QStringLiteral("[]"));
    emit historyChanged();
}
