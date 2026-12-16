// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#include <engine/BlockedPageHandler.h>

#include <core/AppConfig.h>
#include <ui/Theme.h>
#include <safebrowsing/DomainSet.h>

#include <QApplication>
#include <QColor>
#include <QFile>
#include <QUrlQuery>

namespace {
// Dedicated translation context for the built-in blocked page (same
// pipeline as the New Tab page: QCoreApplication::translate against the
// installed .qm catalogs).
QString BP(const char *source)
{
    return QCoreApplication::translate("BlockedPage", source);
}
} // namespace

QString BlockedPageHandler::escapeHtml(const QString &s)
{
    QString out = s;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    out.replace(QLatin1Char('\''), QStringLiteral("&#39;"));
    return out;
}

QString BlockedPageHandler::categoryDisplayName(quint8 category)
{
    switch (category) {
    case SafeBrowsing::AdultContent:
        return BP(QT_TRANSLATE_NOOP("BlockedPage", "Adult content"));
    case SafeBrowsing::Gambling:
        return BP(QT_TRANSLATE_NOOP("BlockedPage", "Gambling"));
    case SafeBrowsing::SportsBetting:
        return BP(QT_TRANSLATE_NOOP("BlockedPage", "Sports betting"));
    case SafeBrowsing::CustomBlocked:
        return BP(QT_TRANSLATE_NOOP("BlockedPage", "Custom rule"));
    default:
        return BP(QT_TRANSLATE_NOOP("BlockedPage", "Blocked"));
    }
}

QString BlockedPageHandler::pageHtml(const QUrl &requestUrl, const AppConfig *config)
{
    QFile templateFile(QStringLiteral(":/html/blocked.html"));
    if (!templateFile.open(QIODevice::ReadOnly | QIODevice::Text))
        return QStringLiteral(
            "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Blocked</title>"
            "</head><body style=\"font-family:sans-serif;text-align:center;padding-top:12vh\">"
            "<h1>Website blocked</h1><p>This website was blocked by N&#216;R Safe Browsing.</p>"
            "</body></html>");
    QString html = QString::fromUtf8(templateFile.readAll());
    templateFile.close();

    // ---- query: host (d) + category key (c); everything else is ignored
    const QUrlQuery query(requestUrl);
    QString host = query.queryItemValue(QStringLiteral("d"), QUrl::FullyDecoded)
                       .trimmed().toLower();
    if (host.isEmpty()) {
        // Someone navigated to nor://blocked with no context (stale
        // bookmark, typed address): keep the page honest and harmless.
        host = QStringLiteral("—");
    }
    const QString categoryKeyText =
        query.queryItemValue(QStringLiteral("c"), QUrl::FullyDecoded);
    const quint8 category = SafeBrowsing::categoryFromKey(categoryKeyText);
    const QString categoryName = categoryDisplayName(
        category != SafeBrowsing::NoCategory ? category : SafeBrowsing::AdultContent);

    // ---- theme: the SAME tokens the chrome stylesheet uses
    {
        const Theme::Palette &p = Theme::palette();
        auto rgba = [](const QColor &c, qreal a = -1.0) {
            QColor t = c;
            if (a >= 0.0)
                t.setAlphaF(a);
            return QStringLiteral("rgba(%1,%2,%3,%4)")
                .arg(t.red()).arg(t.green()).arg(t.blue())
                .arg(t.alphaF(), 0, 'f', 3);
        };
        const QString css = QStringLiteral(
            ":root{--bg:%1;--surface:%2;--elevated:%3;"
            "--text:%4;--dim:%5;--muted:%6;--line:%7;--line-strong:%8;"
            "--accent:%9;--accent-hover:%10;--danger:%11;--hover:%12;"
            "--accent-secondary:%13;}")
            .arg(rgba(p.window), rgba(p.surface), rgba(p.elevated),
                 rgba(p.text), rgba(p.textDim), rgba(p.textMuted),
                 rgba(p.line), rgba(p.lineStrong),
                 rgba(p.accent), rgba(p.accentHover), rgba(p.danger),
                 rgba(p.hoverOverlay), rgba(p.accentSecondary));
        html.replace(QStringLiteral("{{PALETTE_CSS}}"), css);
    }
    const QString direction = QApplication::isRightToLeft()
                                  ? QStringLiteral("rtl") : QStringLiteral("ltr");
    html.replace(QStringLiteral("{{DIR}}"), direction);
    QString lang = config ? config->language() : QString();
    if (direction == QLatin1String("rtl"))
        lang = QStringLiteral("ar");     // RTL always wins back to Arabic
    if (lang.isEmpty())
        lang = QStringLiteral("en");
    html.replace(QStringLiteral("{{LANG}}"), lang);
    html.replace(QStringLiteral("{{THEME_CLASS}}"),
                Theme::isDark() ? QStringLiteral("theme-dark")
                                : QStringLiteral("theme-light"));

    // ---- copy
    html.replace(QStringLiteral("{{TITLE}}"),
                 BP(QT_TRANSLATE_NOOP("BlockedPage", "Website Blocked")));
    html.replace(QStringLiteral("{{HEADING}}"),
                 BP(QT_TRANSLATE_NOOP("BlockedPage", "Website Blocked")));
    html.replace(QStringLiteral("{{CATEGORY}}"), escapeHtml(categoryName));
    html.replace(QStringLiteral("{{HOST}}"), escapeHtml(host));
    html.replace(QStringLiteral("{{MESSAGE}}"),
                 BP(QT_TRANSLATE_NOOP("BlockedPage",
                     "NØR Safe Browsing stopped this website because it "
                     "belongs to a blocked category.")));
    html.replace(QStringLiteral("{{DETAIL}}"),
                 BP(QT_TRANSLATE_NOOP("BlockedPage",
                     "You can change the blocked categories or allow this "
                     "website in Settings → Privacy & Security → Safe "
                     "Browsing.")));
    html.replace(QStringLiteral("{{BACK_LABEL}}"),
                 BP(QT_TRANSLATE_NOOP("BlockedPage", "Go back")));
    html.replace(QStringLiteral("{{HOME_LABEL}}"),
                 BP(QT_TRANSLATE_NOOP("BlockedPage", "Go to homepage")));
    return html;
}
