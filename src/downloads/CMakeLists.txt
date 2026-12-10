# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# nor-downloads: the WebEngine download lifecycle (progress, unique file
# names, open-after-download, destination dialog). The public header only
# forward-declares QWebEngineDownloadRequest, so WebEngine stays a
# PRIVATE dependency of this module.
qt_add_library(nor-downloads STATIC
    DownloadManager.h   DownloadManager.cpp
)

target_include_directories(nor-downloads PUBLIC ${NOR_SRC_ROOT})

target_link_libraries(nor-downloads
    PUBLIC Qt6::Core Qt6::Gui nor-core
    PRIVATE Qt6::WebEngineCore Qt6::Widgets
)
