// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 The NØR Browser authors
#pragma once

#include <QString>

class AdBlockClient;
class AppConfig;
class BackgroundStore;
class BookmarkStore;
class DownloadManager;
class FaviconStore;
class FilterListManager;
class HistoryStore;
class LanguageManager;
class SearchEngines;
class TopSitesStore;
class TranslationService;
namespace SafeBrowsing {
class DomainListManager;
class SafeBrowsingEngine;
}

/*
 * UiContext: the service bundle UI components receive (constructor
 * injection — docs/ARCHITECTURE.md §3).
 *
 * A plain aggregate of non-owning pointers, built once by the
 * composition root (BrowserApplication) and passed by const reference
 * (or by value when the receiver augments it). It exists so that the UI
 * layer never includes application/engine headers: every dialog
 * documents which members it uses, stays constructible in tests, and
 * the window layer is the only place that knows how the services are
 * provided.
 *
 * `engineUserAgent` is a read-only display snapshot of the regular
 * profile's User-Agent, filled in by the window layer when it creates
 * the dialog (the UI never touches the engine). Empty when no profile
 * exists yet — consumers must treat that as "unknown".
 */
struct UiContext
{
    AppConfig *config = nullptr;
    LanguageManager *languages = nullptr;
    SearchEngines *search = nullptr;
    BookmarkStore *bookmarks = nullptr;
    HistoryStore *history = nullptr;
    TopSitesStore *topSites = nullptr;
    FaviconStore *favicons = nullptr;
    BackgroundStore *backgrounds = nullptr;
    DownloadManager *downloads = nullptr;
    AdBlockClient *adBlock = nullptr;
    FilterListManager *filterLists = nullptr;
    TranslationService *translations = nullptr;
    SafeBrowsing::DomainListManager *safeBrowsingLists = nullptr;
    SafeBrowsing::SafeBrowsingEngine *safeBrowsing = nullptr;

    QString engineUserAgent;
};
