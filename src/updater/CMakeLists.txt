# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# nor-updater: stable-channel GitHub-Releases update checking, download,
# Ed25519/SHA-256 verification and platform install hand-off.
#
# Layering: sits beside nor-core (Qt Core/Network + OpenSSL libcrypto),
# no WebEngine, no UI. nor-ui consumes it for the Update dialog; the
# application menu wires it in. The private Ed25519 signing key never
# exists in this tree — only the public key is compiled in
# (ReleaseSigningKey.h).
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)

qt_add_library(nor-updater STATIC
    SemVer.h               SemVer.cpp
    Ed25519Verifier.h      Ed25519Verifier.cpp
    ReleaseSigningKey.h
    UpdaterService.h       UpdaterService.cpp
)

target_include_directories(nor-updater PUBLIC ${NOR_SRC_ROOT})

target_compile_definitions(nor-updater PUBLIC
    NOR_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(nor-updater
    PUBLIC Qt6::Core Qt6::Network OpenSSL::Crypto
    # QDesktopServices (handing the .deb to the system package
    # installer) lives in Qt6::Gui.
    PRIVATE Qt6::Gui
)
