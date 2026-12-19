# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# NØR Browser test suite (Qt Test + CTest).
#
# Since the modularization every test target LINKS the module libraries
# it exercises instead of recompiling their sources (a one-line change
# under src/ no longer rebuilds every test binary; see
# docs/ARCHITECTURE.md, Appendix A.1 for the old scheme and its cost).
#
# Unit tests run with the offscreen platform plugin; WebEngine-based tests
# additionally disable the Chromium sandbox because CI containers do not
# provide user namespaces (documented limitation of the test environment,
# not of the browser itself).

find_package(Qt6 REQUIRED COMPONENTS Test Widgets WebEngineWidgets WebEngineCore Sql Network Svg)

# Rust ad-block backend visibility for test code that guards on it
# (tst_adblock) or exercises the engine directly (tst_rustengine).
if(NOR_HAVE_RUST_ADBLOCK)
  set(NOR_TEST_ADBLOCK_DEFS NOR_HAVE_RUST_ADBLOCK=1)
endif()

function(nor_unit_test)
  # nor_unit_test(<target> [link-libraries...])
  set(args ${ARGV})
  list(POP_FRONT args target)
  qt_add_executable(${target} ${target}.cpp)
  target_link_libraries(${target} PRIVATE
    Qt6::Test Qt6::Widgets Qt6::Sql Qt6::Network Qt6::Svg
    ${args})
  target_compile_definitions(${target} PRIVATE
    ${NOR_TEST_ADBLOCK_DEFS}
    NOR_VERSION="${PROJECT_VERSION}"
    NOR_BUILD_TRANSLATIONS_DIR="${CMAKE_BINARY_DIR}"
    NOR_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
  add_test(NAME ${target} COMMAND ${target})
  set_tests_properties(${target} PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTWEBENGINE_DISABLE_SANDBOX=1;NOR_BUILD_DIR=${CMAKE_BINARY_DIR};XDG_DATA_HOME=${CMAKE_BINARY_DIR}/test-data/data;XDG_CACHE_HOME=${CMAKE_BINARY_DIR}/test-data/cache;XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/test-data/config")
endfunction()

# ---- module-scoped unit tests -------------------------------------------
nor_unit_test(tst_adblock      nor-adblock)                       # engine + client
# CPU-08 acceptance gate (PERFORMANCE_AUDIT.md §2, deferred sub-items):
# decide() hammered from worker threads while the "GUI" thread churns
# allowlist publications, engine reloads and enable toggles — the exact
# cross-thread publication contract any policy/mutex snapshot refactor
# changes. Passes on the current design; refactors must keep it green.
nor_unit_test(tst_concurrency  nor-adblock)                       # cross-thread decide() stress
nor_unit_test(tst_stores       nor-data nor-privacy)              # stores + interceptor policy
nor_unit_test(tst_topsites     nor-data)                          # frecency ranking
nor_unit_test(tst_language     nor-core)                          # language switching
nor_unit_test(tst_filterlists  nor-adblock)                       # list manager
# NAV-01: the starter-list regression test verifies blocking against
# :/filters/starter-blocklist.txt. The seed/resource qrc objects live in
# a STATIC library archive the linker strips when unreferenced, so the
# test target compiles the SAME qrc itself (single registration, same
# resource paths) — the pattern used for tst_safebrowsing below.
target_sources(tst_filterlists PRIVATE ${NOR_SRC_ROOT}/../resources/resources.qrc)
nor_unit_test(tst_safebrowsing nor-safebrowsing)                  # domain index, matcher, engine, DB lifecycle
# The seed-list resources live in a STATIC library archive; the linker
# drops unreferenced qrc object files, so the test target compiles the
# SAME qrc itself (single registration, same :/filters/... paths).
target_sources(tst_safebrowsing PRIVATE ${NOR_SRC_ROOT}/safebrowsing/safebrowsing.qrc)
# Safe Browsing drives the local test server (downloads, seed import,
# index rebuilds on the worker thread, corrupt-list rollback).
set_tests_properties(tst_safebrowsing PROPERTIES TIMEOUT 300
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTWEBENGINE_DISABLE_SANDBOX=1;NOR_BUILD_DIR=${CMAKE_BINARY_DIR};XDG_DATA_HOME=${CMAKE_BINARY_DIR}/test-data-sb/data;XDG_CACHE_HOME=${CMAKE_BINARY_DIR}/test-data-sb/cache;XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/test-data-sb/config")
nor_unit_test(tst_fingerprint  nor-privacy)                       # shield script policy
nor_unit_test(tst_updater      nor-updater)                       # update system: SemVer, signatures, GitHub feed parsing, offline end-to-end flows
nor_unit_test(tst_chromiumflags nor-core)                         # early flag merging
nor_unit_test(tst_settings     nor-core nor-privacy)               # AppConfig + interceptor
nor_unit_test(tst_autocomplete nor-ui)                            # suggestion ranker
if(NOR_HAVE_RUST_ADBLOCK)
  nor_unit_test(tst_rustengine nor-adblock)                       # Rust FFI backend
endif()

# ---- cross-module integration tests --------------------------------------
# Translation: TranslationService (network client, mocked) plus the pure
# URL policy of PageTranslator (its page interactions need a live
# WebEngine page — covered by the E2E smoke suite instead). nor-ui is
# linked for the SelectionTranslationPopup lifetime regression
# (P0_FIX_REPORT.md §7.5 finding) and the SettingsDialog lifetime
# regression (this phase's callback sweep; the dialog is constructed
# with the minimal UiContext service bundle); nor-adblock provides the
# AdBlockClient member of that bundle.
nor_unit_test(tst_translation  nor-core nor-engine nor-ui nor-adblock)
set_tests_properties(tst_translation PROPERTIES TIMEOUT 120
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTWEBENGINE_DISABLE_SANDBOX=1;XDG_DATA_HOME=${CMAKE_BINARY_DIR}/test-data-tr/data;XDG_CACHE_HOME=${CMAKE_BINARY_DIR}/test-data-tr/cache;XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/test-data-tr/config")

# Profile lifecycle against the real WebEngine (still headless): links
# the engine layer plus every service ProfileManager wires (Theme and
# Translucency come with nor-engine's nor-ui dependency).
nor_unit_test(tst_profile      nor-engine nor-privacy nor-ui)
set_tests_properties(tst_profile PROPERTIES TIMEOUT 120
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTWEBENGINE_DISABLE_SANDBOX=1;NOR_BUILD_DIR=${CMAKE_BINARY_DIR};XDG_DATA_HOME=${CMAKE_BINARY_DIR}/test-data/data;XDG_CACHE_HOME=${CMAKE_BINARY_DIR}/test-data/cache;XDG_CONFIG_HOME=${CMAKE_BINARY_DIR}/test-data/config")
