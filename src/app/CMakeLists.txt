# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# nor-browser: the executable. Composition root and browser chrome —
# application orchestration (BrowserApplication), the main window, page/
# view/tab classes, address bar and find bar, and the --smoke* E2E
# harness (BrowserApplicationSmoke.cpp, same class as the orchestrator,
# split into its own translation unit).
qt_add_executable(${APP_TARGET}
    main.cpp
    BrowserApplication.h      BrowserApplication.cpp
    BrowserApplicationSmoke.cpp
    BrowserWindow.h           BrowserWindow.cpp
    WebPage.h                 WebPage.cpp
    WebView.h                 WebView.cpp
    TabWidget.h               TabWidget.cpp
    AddressBar.h              AddressBar.cpp
    FindBar.h                 FindBar.cpp
    ${NOR_SRC_ROOT}/../resources/resources.qrc
)

target_include_directories(${APP_TARGET} PRIVATE ${NOR_SRC_ROOT})

target_link_libraries(${APP_TARGET} PRIVATE
    nor-engine
    nor-privacy
    nor-ui
    nor-downloads
    nor-adblock
    nor-data
    nor-core
    Qt6::Widgets
    Qt6::WebEngineWidgets
    Qt6::WebEngineCore
    Qt6::Sql
    Qt6::Network
    Qt6::Svg
    Qt6::Test            # QTest::qWait drives the --smoke* event loops
    ${CMAKE_DL_LIBS}
)

set_target_properties(${APP_TARGET} PROPERTIES
  OUTPUT_NAME nor-browser
  # Keep the executable at the build root: tests/scripts/run_smoke_tests.sh,
  # measure_perf.sh and make_release.py expect $BUILD_DIR/nor-browser.
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

# ------------------------------------------------------------- hardening --
# Defense-in-depth for a network-facing C++ application (SEC audit):
# stack canaries, full RELRO, immediate binding, non-executable stack and
# PIE. Applied to the shipped binary only — test binaries stay relaxed so
# they remain debuggable.
if(UNIX AND NOT APPLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(${APP_TARGET} PRIVATE
    -fstack-protector-strong -fPIE -Wformat -Wformat-security)
  target_link_options(${APP_TARGET} PRIVATE
    -pie -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
  # FORTIFY needs optimization; enabled only in optimized builds.
  target_compile_options(${APP_TARGET} PRIVATE
    $<$<CONFIG:Release>:-D_FORTIFY_SOURCE=2>)
endif()

if(WIN32)
  # The version/icon resource is GENERATED from nor-browser.rc.in so the
  # embedded file/product version tracks the CMake project version (the
  # unified version source for the updater, installers and releases).
  # The icon is staged into build/generated/ and referenced by its
  # ABSOLUTE path: rc.exe resolves a relative ICON filename against the
  # rc.exe process's own working directory and its /I include search
  # path — NOT against the .rc file's own directory — so under Ninja
  # (rc.exe runs from the build root) a bare "nor-browser.ico" resolves
  # only through include flags, and other generators/working directories
  # differ again. The absolute path resolves under every generator and
  # working directory, with no include-path plumbing required.
  configure_file(${NOR_SRC_ROOT}/../packaging/windows/nor-browser.ico
                 ${CMAKE_BINARY_DIR}/generated/nor-browser.ico COPYONLY)
  set(NOR_RC_ICON "${CMAKE_BINARY_DIR}/generated/nor-browser.ico")
  configure_file(${NOR_SRC_ROOT}/../packaging/windows/nor-browser.rc.in
                 ${CMAKE_BINARY_DIR}/generated/nor-browser.rc @ONLY)
  target_sources(${APP_TARGET} PRIVATE ${CMAKE_BINARY_DIR}/generated/nor-browser.rc)
  set_target_properties(${APP_TARGET} PROPERTIES WIN32_EXECUTABLE TRUE)
endif()
