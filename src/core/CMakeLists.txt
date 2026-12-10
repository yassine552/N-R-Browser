# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# nor-core: foundation services with no WebEngine and no UI dependency.
qt_add_library(nor-core STATIC
    Paths.h             Paths.cpp
    AppConfig.h         AppConfig.cpp
    ChromiumFlags.h     ChromiumFlags.cpp
    LanguageManager.h   LanguageManager.cpp
    SearchEngines.h     SearchEngines.cpp
    TranslationService.h TranslationService.cpp
    BackgroundStore.h   BackgroundStore.cpp
)

target_include_directories(nor-core PUBLIC ${NOR_SRC_ROOT})

# Developer runs: LanguageManager probes the build tree for fresh .qm
# files (the installed app uses the compiled-in :/translations resource).
target_compile_definitions(nor-core PRIVATE NOR_BUILD_TRANSLATIONS_DIR="${CMAKE_BINARY_DIR}")

target_link_libraries(nor-core
    PUBLIC Qt6::Core Qt6::Gui
    # .cpp-only users (kept PRIVATE so consumers stay lean):
    #  TranslationService.cpp -> QNetworkAccessManager  (Qt6::Network)
    #  BackgroundStore.cpp    -> QImageReader            (Qt6::Gui, above)
    #  LanguageManager.cpp    -> QApplication/topLevelWidgets (Qt6::Widgets)
    PRIVATE Qt6::Network Qt6::Widgets
)
