# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# nor-ui: engine-independent widgets and services — the design system
# (Theme, Translucency, IconProvider), every dialog, the translation bar
# and the address-bar suggestion ranker.
#
# Layering rule (docs/ARCHITECTURE.md §3): nor-ui NEVER includes headers
# from src/app or src/engine. Dialogs receive the services they need via
# UiContext (constructor injection); engine-level operations are
# requested through signals that the window layer connects. The About /
# Performance pages display the engine User-Agent as a read-only string
# captured by the window layer — no Qt WebEngine include anywhere here.
qt_add_library(nor-ui STATIC
    Theme.h                      Theme.cpp
    Translucency.h               Translucency.cpp
    IconProvider.h               IconProvider.cpp
    UiContext.h
    SettingsDialog.h                           SettingsDialog.cpp
    TranslationBar.h                           TranslationBar.cpp
    SelectionTranslationPopup.h  SelectionTranslationPopup.cpp
    HistoryDialog.h                           HistoryDialog.cpp
    BookmarksDialog.h                          BookmarksDialog.cpp
    DownloadsDialog.h                         DownloadsDialog.cpp
    ClearDataDialog.h                          ClearDataDialog.cpp
    UpdateDialog.h                             UpdateDialog.cpp
    AddressBarSuggestions.h                    AddressBarSuggestions.cpp
)

target_include_directories(nor-ui PUBLIC ${NOR_SRC_ROOT})

# The About page reports the application version.
target_compile_definitions(nor-ui PRIVATE NOR_VERSION="${PROJECT_VERSION}")

target_link_libraries(nor-ui
    PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg
           nor-core nor-data nor-adblock nor-downloads nor-safebrowsing
           nor-updater
)
