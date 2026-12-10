# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# nor-data: SQLite-backed local stores (history, bookmarks, top sites,
# favicons). The "database" layer of docs/ARCHITECTURE.md.
qt_add_library(nor-data STATIC
    HistoryStore.h   HistoryStore.cpp
    BookmarkStore.h  BookmarkStore.cpp
    TopSitesStore.h  TopSitesStore.cpp
    FaviconStore.h   FaviconStore.cpp
)

target_include_directories(nor-data PUBLIC ${NOR_SRC_ROOT})

target_link_libraries(nor-data
    PUBLIC Qt6::Core Qt6::Gui
    PRIVATE Qt6::Sql
)
