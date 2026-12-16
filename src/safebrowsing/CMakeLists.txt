# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# nor-safebrowsing: the website-category blocking domain (Safe Browsing).
#
#  - DomainSet: compact immutable domain->category index (arena +
#    open-addressing hash; the RAM budget component — see the class
#    comment for the measured footprint model).
#  - DomainCategoryMatcher: pure host normalization (ACE/IDN) and
#    subdomain-safe matching (no substring semantics anywhere).
#  - DomainListManager: SQLite persistence + async HTTPS list updates;
#    all parsing/writes/index builds on a private worker thread.
#  - SafeBrowsingEngine: the thread-safe facade (policy snapshot +
#    statistics) consumed by the request interceptor and WebPage.
#
# Depends only on Qt (Core/Sql/Network) and nor-core (AppConfig/Paths);
# like nor-adblock it never touches Qt WebEngine, which keeps the whole
# domain headlessly testable.
qt_add_library(nor-safebrowsing STATIC
    DomainSet.h                  DomainSet.cpp
    DomainCategoryMatcher.h      DomainCategoryMatcher.cpp
    DomainListManager.h          DomainListManager.cpp
    SafeBrowsingEngine.h         SafeBrowsingEngine.cpp
    # Embedded first-run seed lists: owned by THIS library (not the
    # executable's resources.qrc) so every test binary that links
    # nor-safebrowsing sees the same :/filters/... entries as the app.
    safebrowsing.qrc
)

target_include_directories(nor-safebrowsing PUBLIC ${NOR_SRC_ROOT})

target_link_libraries(nor-safebrowsing
    PUBLIC Qt6::Core nor-core
    PRIVATE Qt6::Sql Qt6::Network
)
