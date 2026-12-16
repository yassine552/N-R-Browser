# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# nor-engine: WebEngine glue below the window layer — profile ownership
# and privacy hardening (ProfileManager), the nor://newtab scheme
# handler, and the full-page translator (constructor-injected with its
# services; never reaches through the window to the application).
qt_add_library(nor-engine STATIC
    ProfileManager.h        ProfileManager.cpp
    NewTabSchemeHandler.h   NewTabSchemeHandler.cpp
    BlockedPageHandler.h    BlockedPageHandler.cpp
    PageTranslator.h        PageTranslator.cpp
)

target_include_directories(nor-engine PUBLIC ${NOR_SRC_ROOT})

target_link_libraries(nor-engine
    PUBLIC Qt6::Core Qt6::WebEngineCore
           nor-core nor-data nor-adblock nor-downloads nor-safebrowsing
    # .cpp-only users:
    PRIVATE Qt6::Widgets nor-ui
)
