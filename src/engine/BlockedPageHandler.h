// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QString>
#include <QUrl>

class AppConfig;
namespace SafeBrowsing { enum Category : quint8; }

/*
 * BlockedPageHandler: builds the internal "nor://blocked" page shown when
 * Safe Browsing refuses a navigation (SafeBrowsingEngine::blockedPageUrl()
 * constructs the URL, WebPage::acceptNavigationRequest loads it).
 *
 * Served by NewTabSchemeHandler::requestStarted() — the one registered
 * handler for the "nor" scheme dispatches by host (newtab / favicon /
 * background / blocked), so the blocked page follows the exact same
 * pattern instead of racing a second scheme-handler registration.
 *
 * The URL only ever carries the blocked HOST and the category
 * (nor://blocked?d=<host>&c=<category-key>); the original path, query and
 * referrer never reach the page (privacy contract, docs/SAFE_BROWSING.md).
 * The HTML is regenerated per request from the embedded template:
 * theme switches, language switches and RTL layout are always current.
 * Self-contained like the New Tab — zero network requests.
 */
class BlockedPageHandler
{
public:
    // Full HTML for a nor://blocked?d=...&c=... request URL. `config`
    // supplies the UI language (may be null: falls back to English).
    // Falls back to a minimal generic page when the query is missing or
    // malformed (a stale bookmark or a mistyped address must never render
    // an empty document).
    static QString pageHtml(const QUrl &requestUrl, const AppConfig *config);

    // Localized display name of a category for the blocked page and the
    // Settings dialog ("Adult content", "Gambling", "Sports betting",
    // "Custom rule").
    static QString categoryDisplayName(quint8 category);

private:
    static QString escapeHtml(const QString &s);
};
