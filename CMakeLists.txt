# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# NØR Browser — root build orchestration.
#
# The project is a layered set of CMake static libraries plus one thin
# executable (see docs/ARCHITECTURE.md):
#
#   nor-core      src/core       foundation services (no WebEngine)
#   nor-data      src/data       SQLite stores (no WebEngine)
#   nor-adblock   src/adblock    ad-block domain incl. the Rust FFI
#   nor-safebrowsing src/safebrowsing website-category blocking (local)
#   nor-privacy   src/privacy    WebEngine privacy enforcement
#   nor-downloads src/downloads  WebEngine download lifecycle
#   nor-ui        src/ui         theme + dialogs (no window layer)
#   nor-engine    src/engine     profiles, nor:// scheme, page translator
#   nor-browser   src/app        executable: composition root + chrome
#
# Modules only depend downwards; the target graph is acyclic. Sources
# include each other module-qualified (#include <core/AppConfig.h>),
# so only src/ is exported on the include path.
cmake_minimum_required(VERSION 3.21)

project(nor-browser VERSION 1.3.0 LANGUAGES CXX)

# Unified version numbering: the CMake project version is the single
# source of truth. It feeds the NOR_VERSION macro, the generated
# Windows version resource, the package versions (DEB/AppImage/Inno),
# the release-asset names and the updater's comparison baseline.
set(NOR_VERSION         ${PROJECT_VERSION})
set(NOR_VERSION_MAJOR   ${PROJECT_VERSION_MAJOR})
set(NOR_VERSION_MINOR   ${PROJECT_VERSION_MINOR})
set(NOR_VERSION_PATCH   ${PROJECT_VERSION_PATCH})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(APP_TARGET  nor-browser)
set(APP_NAME    "NOR Browser")

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets WebEngineWidgets WebEngineCore Sql Network Test Svg LinguistTools)
qt_standard_project_setup()

# Exported to every module: the single include root (headers are always
# included module-qualified from here).
set(NOR_SRC_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/src)

# --------------------------------------------- Rust ad-block backend (optional)
# NOR_ADBLOCK_BACKEND: Auto (default) | Rust | BuiltIn
#   Rust   — brave/adblock-rust 0.13.5 (MPL-2.0) via the adblock-sys C ABI.
#            Requires a Rust toolchain: point NOR_CARGO at the cargo binary
#            (or have cargo on PATH). See docs/ADBLOCK_ENGINE.md.
#   BuiltIn — the zero-dependency C++ engine (subset of the Adblock syntax).
set(NOR_ADBLOCK_BACKEND "Auto" CACHE STRING "Ad-block engine backend: Auto, Rust or BuiltIn")

if(DEFINED ENV{NOR_CARGO})
  if(EXISTS "$ENV{NOR_CARGO}" AND NOT IS_DIRECTORY "$ENV{NOR_CARGO}")
    set(NOR_CARGO_EXECUTABLE "$ENV{NOR_CARGO}")
  else()
    find_program(NOR_CARGO_EXECUTABLE NAMES cargo HINTS "$ENV{NOR_CARGO}")
  endif()
else()
  find_program(NOR_CARGO_EXECUTABLE NAMES cargo)
endif()

set(NOR_RUST_ADBLOCK_SUPPORTED OFF)
if(NOR_CARGO_EXECUTABLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/adblock-sys/Cargo.toml")
  set(NOR_RUST_ADBLOCK_SUPPORTED ON)
endif()

if(NOR_ADBLOCK_BACKEND STREQUAL "Auto")
  if(NOR_RUST_ADBLOCK_SUPPORTED)
    set(NOR_ADBLOCK_EFFECTIVE "Rust")
  else()
    set(NOR_ADBLOCK_EFFECTIVE "BuiltIn")
  endif()
else()
  set(NOR_ADBLOCK_EFFECTIVE "${NOR_ADBLOCK_BACKEND}")
endif()

set(NOR_HAVE_RUST_ADBLOCK OFF)
if(NOR_ADBLOCK_EFFECTIVE STREQUAL "Rust")
  if(NOT NOR_RUST_ADBLOCK_SUPPORTED)
    message(FATAL_ERROR
      "NOR_ADBLOCK_BACKEND=Rust was requested but no cargo toolchain was found. "
      "Set the NOR_CARGO environment variable to your cargo binary, or build "
      "with -DNOR_ADBLOCK_BACKEND=BuiltIn.")
  endif()
  set(NOR_HAVE_RUST_ADBLOCK ON)
endif()

if(NOR_HAVE_RUST_ADBLOCK)
  set(NOR_RUST_TARGET_DIR "${CMAKE_BINARY_DIR}/adblock-rust")
  # cargo names a staticlib "lib<name>.a" everywhere except MSVC, where
  # it is "<name>.lib" — so the expected output name must follow the
  # platform or the Windows build never finds the Rust engine library.
  # (Port of the fix delivered on the ci/linux-windows-build branch —
  # commit 7410c32 — into the v1.3.0 tree; it was missing here.)
  if(MSVC)
    set(NOR_RUST_STATIC_LIB "${NOR_RUST_TARGET_DIR}/release/nor_adblock_sys.lib")
  else()
    set(NOR_RUST_STATIC_LIB "${NOR_RUST_TARGET_DIR}/release/libnor_adblock_sys.a")
  endif()
  add_custom_command(
    OUTPUT "${NOR_RUST_STATIC_LIB}"
    COMMAND "${NOR_CARGO_EXECUTABLE}" build --release --locked --target-dir "${NOR_RUST_TARGET_DIR}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/adblock-sys"
    DEPENDS adblock-sys/src/lib.rs
            adblock-sys/Cargo.toml
            adblock-sys/rust-toolchain.toml
            adblock-sys/include/nor_adblock.h
    COMMENT "[nor] building adblock-rust engine shim (cargo)"
    VERBATIM)
  add_custom_target(nor_adblock_sys DEPENDS "${NOR_RUST_STATIC_LIB}")
  message(STATUS "Ad-block backend: adblock-rust (cargo: ${NOR_CARGO_EXECUTABLE})")
else()
  message(STATUS "Ad-block backend: built-in C++ engine (Rust toolchain not found or disabled)")
endif()

# -------------------------------------------------------------------- modules
add_subdirectory(src/core)
add_subdirectory(src/updater)
add_subdirectory(src/data)
add_subdirectory(src/adblock)
add_subdirectory(src/safebrowsing)
add_subdirectory(src/privacy)
add_subdirectory(src/downloads)
add_subdirectory(src/ui)
add_subdirectory(src/engine)
add_subdirectory(src/app)

# ------------------------------------------------------------- translations
set(TS_FILES
  translations/nor-browser_en.ts
  translations/nor-browser_ar.ts
  translations/nor-browser_fr.ts
)
qt_add_translations(${APP_TARGET}
  TS_FILES ${TS_FILES}
  RESOURCE_PREFIX "/translations"
  LUPDATE_OPTIONS -no-obsolete
)
# Location of generated .qm files for tests / runtime probing.
target_compile_definitions(${APP_TARGET} PRIVATE
  NOR_BUILD_TRANSLATIONS_DIR="${CMAKE_CURRENT_BINARY_DIR}"
  NOR_VERSION="${PROJECT_VERSION}"
)

# -------------------------------------------------------------------- tests
enable_testing()
add_subdirectory(tests)

# ------------------------------------------------------------------- install
include(GNUInstallDirs)
install(TARGETS ${APP_TARGET}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES packaging/linux/nor-browser.desktop
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
)
foreach(size 16 22 24 32 48 64 128 256)
  install(FILES packaging/linux/icons/hicolor/${size}x${size}/apps/nor-browser.png
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/${size}x${size}/apps)
endforeach()
