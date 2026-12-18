# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
#
# nor-adblock: the complete ad-blocking domain.
#
#  - AdblockBackend: the swappable engine interface (Strategy pattern).
#  - RustAdblockBackend: brave/adblock-rust via the adblock-sys C ABI.
#    THIS IS THE ONLY PLACE IN THE PROJECT THAT INCLUDES nor_adblock.h:
#    the include directory, the NOR_HAVE_RUST_ADBLOCK definition and the
#    link to the Rust static library are all PRIVATE to this target, so
#    the FFI stays sealed inside the module (docs/ARCHITECTURE.md §3).
#  - BuiltInAdblockBackend + FilterRule: the zero-dependency C++ engine.
#  - AdBlockClient: the facade used by the request interceptor.
#  - FilterListManager: list download/cache + engine startup cache.
#  - PrivacyFilter: legacy standalone filter engine (see MODULES.md —
#    retained, currently unreferenced by production code paths).
#
# Depends only on Qt and nor-core (AppConfig/Paths); it never touches
# Qt WebEngine, which keeps the whole domain headlessly testable.
qt_add_library(nor-adblock STATIC
    AdblockBackend.h
    FilterRule.h              FilterRule.cpp
    PrivacyFilter.h           PrivacyFilter.cpp
    BuiltInAdblockBackend.h   BuiltInAdblockBackend.cpp
    AdBlockClient.h           AdBlockClient.cpp
    FilterListManager.h       FilterListManager.cpp
)
if(NOR_HAVE_RUST_ADBLOCK)
  target_sources(nor-adblock PRIVATE
    RustAdblockBackend.h      RustAdblockBackend.cpp)
endif()

target_include_directories(nor-adblock PUBLIC ${NOR_SRC_ROOT})

target_link_libraries(nor-adblock
    PUBLIC Qt6::Core nor-core
    PRIVATE Qt6::Network
)

if(NOR_HAVE_RUST_ADBLOCK)
  target_include_directories(nor-adblock PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../adblock-sys/include)
  target_compile_definitions(nor-adblock PRIVATE NOR_HAVE_RUST_ADBLOCK=1)
  # libm is POSIX-only; MSVC provides the CRT math inline.
  if(UNIX)
    target_link_libraries(nor-adblock PRIVATE ${NOR_RUST_STATIC_LIB} ${CMAKE_DL_LIBS} m)
  else()
    # Rust's std for the Windows MSVC target references the NT API
    # (NtReadFile, NtCreateFile, RtlNtStatusToDosError, ...) and the
    # other native libraries rustc itself passes to the linker when it
    # links a Rust binary. When the MSVC linker instead consumes the
    # raw nor_adblock_sys.lib from this side, they must be linked
    # explicitly or every executable that pulls nor-adblock fails with
    # LNK2019 on the __imp_Nt* imports.
    target_link_libraries(nor-adblock PRIVATE ${NOR_RUST_STATIC_LIB} ${CMAKE_DL_LIBS}
                                         ntdll ws2_32 advapi32 userenv bcrypt)
  endif()
  add_dependencies(nor-adblock nor_adblock_sys)
endif()
