# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# nor-privacy: WebEngine-coupled privacy enforcement — the URL request
# interceptor (DNT/GPC headers, Data Saver, engine consults) and the
# fingerprint shield (canvas/WebGL/WebAudio/navigator scripts).
qt_add_library(nor-privacy STATIC
    FingerprintShield.h   FingerprintShield.cpp
    RequestInterceptor.h  RequestInterceptor.cpp
)

target_include_directories(nor-privacy PUBLIC ${NOR_SRC_ROOT})

target_link_libraries(nor-privacy
    PUBLIC Qt6::Core Qt6::WebEngineCore nor-adblock nor-core nor-safebrowsing
)
