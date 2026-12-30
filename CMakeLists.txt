# Optional CMake build. Meson (recommended) and autotools remain the
# default product paths. This file is a small install-path alternative
# (MSVC / IDE / packagers). It does not use the DKML `dk` wrapper.
#
#   include(FetchContent)
#   FetchContent_Declare(
#     c_capnproto
#     GIT_REPOSITORY https://github.com/HaoZeke/c-capnproto.git
#     GIT_TAG        v0.5.0
#   )
#   FetchContent_MakeAvailable(c_capnproto)
#   target_link_libraries(myapp PRIVATE c_capnproto::capnp_c)
#
# An installed copy is found with find_package(c_capnproto) or through
# pkg-config as `c-capnproto`. The package name is c_capnproto so it never
# shadows official Cap'n Proto C++'s CapnProtoConfig.cmake.

cmake_minimum_required(VERSION 3.16)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION.txt" C_CAPNPROTO_VERSION)
string(STRIP "${C_CAPNPROTO_VERSION}" C_CAPNPROTO_VERSION)

project(c-capnproto
  VERSION ${C_CAPNPROTO_VERSION}
  DESCRIPTION "Cap'n Proto pure-C runtime and capnpc-c plugin"
  HOMEPAGE_URL "https://github.com/HaoZeke/c-capnproto"
  LANGUAGES C CXX
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(_c_capnproto_is_toplevel ON)
else()
  set(_c_capnproto_is_toplevel OFF)
endif()

option(BUILD_TESTING "Build unit tests when an installed GTest is found" ${_c_capnproto_is_toplevel})
option(C_CAPNPROTO_INSTALL "Install targets and package config" ${_c_capnproto_is_toplevel})

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Same source set as meson.build. The RPC vat needs the readers for
# rpc.capnp and the three-party network layer, which are checked in
# under compiler/ rather than generated at build time.
# capn.c includes capn-dyn.c. capn-dyn.c includes capn-json-plain.inc.
# HEADER_FILE_ONLY keeps CMake from compiling a second copy.
set_source_files_properties(lib/capn-dyn.c lib/capn-json-plain.inc PROPERTIES HEADER_FILE_ONLY TRUE)
add_library(capnp_c
  lib/capn.c
  lib/capn-malloc.c
  lib/capn-stream.c
  lib/capn-rpc.c
  lib/capn-dyn.c
  lib/capn-json-plain.inc
  lib/capn-rpc-schema.c
  lib/capn-rpc-threeparty-schema.c
)
set_target_properties(capnp_c PROPERTIES
  OUTPUT_NAME capnp_c
  POSITION_INDEPENDENT_CODE ON
  WINDOWS_EXPORT_ALL_SYMBOLS ON
  VERSION ${PROJECT_VERSION}
  SOVERSION 2
)
add_library(c_capnproto::capnp_c ALIAS capnp_c)
set_target_properties(capnp_c PROPERTIES EXPORT_NAME capnp_c)
target_include_directories(capnp_c
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/lib>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/compiler>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
if(BUILD_SHARED_LIBS)
  target_compile_definitions(capnp_c PRIVATE CAPNP_C_BUILDING)
else()
  target_compile_definitions(capnp_c PUBLIC CAPNP_C_STATIC)
endif()

set(capnpc_c_sources
  compiler/capnpc-c.c
  compiler/schema.capnp.c
  compiler/str.c
)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/compiler/codecgen.c")
  list(APPEND capnpc_c_sources compiler/codecgen.c)
endif()
list(APPEND capnpc_c_sources compiler/reflectgen.c)

add_executable(capnpc-c ${capnpc_c_sources})
target_link_libraries(capnpc-c PRIVATE capnp_c)
target_include_directories(capnpc-c PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/lib"
  "${CMAKE_CURRENT_SOURCE_DIR}/compiler"
)
# With BUILD_SHARED_LIBS the installed plugin must find its runtime.
set_target_properties(capnpc-c PROPERTIES
  INSTALL_RPATH "${CMAKE_INSTALL_FULL_LIBDIR}"
)

if(C_CAPNPROTO_INSTALL)
install(TARGETS capnp_c capnpc-c
  EXPORT c_capnprotoTargets
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(FILES lib/capnp_c.h lib/capn-rpc.h lib/capn-dyn.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
# Generated user headers #include "c.capnp.h", and capn-rpc.h includes
# rpc.capnp.h; install the RPC schema headers beside capnp_c.h.
install(FILES
  compiler/c.capnp.h
  compiler/rpc.capnp.h
  compiler/rpc-threeparty.capnp.h
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(FILES compiler/c.capnp DESTINATION ${CMAKE_INSTALL_DATADIR}/c-capnproto)

install(EXPORT c_capnprotoTargets
  FILE c_capnprotoTargets.cmake
  NAMESPACE c_capnproto::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/c_capnproto
)
configure_package_config_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/c_capnprotoConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/c_capnprotoConfig.cmake"
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/c_capnproto
)
write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/c_capnprotoConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)
install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/c_capnprotoConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/c_capnprotoConfigVersion.cmake"
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/c_capnproto
)

# pkg-config, for build systems that do not speak CMake.
set(prefix "${CMAKE_INSTALL_PREFIX}")
set(exec_prefix "\${prefix}")
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
  set(libdir "${CMAKE_INSTALL_LIBDIR}")
else()
  set(libdir "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}")
  set(bindir "${CMAKE_INSTALL_BINDIR}")
else()
  set(bindir "\${prefix}/${CMAKE_INSTALL_BINDIR}")
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
  set(includedir "${CMAKE_INSTALL_INCLUDEDIR}")
else()
  set(includedir "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
endif()
set(PACKAGE_VERSION "${PROJECT_VERSION}")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/c-capnproto.pc.in"
  "${CMAKE_CURRENT_BINARY_DIR}/c-capnproto.pc"
  @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/c-capnproto.pc"
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)
endif()

if(BUILD_TESTING)
  include(CTest)
  add_executable(rpc-schema-export-test
    tests/rpc-schema-export-test.c
  )
  target_link_libraries(rpc-schema-export-test PRIVATE capnp_c)
  add_test(NAME rpc-schema-export-test COMMAND rpc-schema-export-test)

  add_executable(json-stack-test tests/json-stack-test.c)
  target_link_libraries(json-stack-test PRIVATE capnp_c)
  target_include_directories(json-stack-test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/lib"
    "${CMAKE_CURRENT_SOURCE_DIR}/compiler"
  )
  add_test(NAME json-stack-test COMMAND json-stack-test)

  # The malloc in json-peak-test has to be the one the library calls.
  # macOS binds a shared library's malloc to libSystem, so the test
  # compiles the library sources as a static build would.
  get_target_property(json_peak_lib_sources capnp_c SOURCES)
  add_executable(json-peak-test tests/json-peak-test.c ${json_peak_lib_sources})
  target_compile_definitions(json-peak-test PRIVATE CAPNP_C_STATIC)
  target_link_libraries(json-peak-test PRIVATE ${CMAKE_DL_LIBS})
  target_include_directories(json-peak-test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/lib"
    "${CMAKE_CURRENT_SOURCE_DIR}/compiler"
  )
  add_test(NAME json-peak-test COMMAND json-peak-test)

  add_library(json-oom-preload SHARED tests/json-oom-preload.c)
  target_link_libraries(json-oom-preload PRIVATE ${CMAKE_DL_LIBS})
  add_executable(json-oom-test tests/json-oom-test.c)
  target_link_libraries(json-oom-test PRIVATE capnp_c ${CMAKE_DL_LIBS})
  target_include_directories(json-oom-test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/lib"
    "${CMAKE_CURRENT_SOURCE_DIR}/compiler"
  )
  add_test(NAME json-oom-test COMMAND json-oom-test)
  # Linux reads LD_PRELOAD. macOS reads DYLD_INSERT_LIBRARIES.
  set_tests_properties(json-oom-test PROPERTIES
    ENVIRONMENT "LD_PRELOAD=$<TARGET_FILE:json-oom-preload>;DYLD_INSERT_LIBRARIES=$<TARGET_FILE:json-oom-preload>"
  )

  find_program(CAPNP_SH sh)
  if(CAPNP_SH)
    add_test(
      NAME capn-public-exports
      COMMAND ${CAPNP_SH}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/check-dyn-export.sh"
        "$<TARGET_FILE:capnp_c>"
        "${CMAKE_CURRENT_SOURCE_DIR}/lib"
    )
    set_tests_properties(capn-public-exports PROPERTIES SKIP_RETURN_CODE 77)
    add_test(
      NAME capn-public-exports-comment
      COMMAND ${CAPNP_SH}
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/check-dyn-export-comment.sh"
        "$<TARGET_FILE:capnp_c>"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/dyn-export-comment.h"
    )
  endif()

  find_package(GTest QUIET)
  if(GTest_FOUND)
    if(TARGET GTest::gtest)
      set(capn_gtest_lib GTest::gtest)
    elseif(TARGET GTest::GTest)
      set(capn_gtest_lib GTest::GTest)
    else()
      set(capn_gtest_lib ${GTEST_LIBRARIES})
    endif()
    find_package(Threads REQUIRED)
    add_executable(capn-test
      tests/capn-test.cpp
      tests/capn-stream-test.cpp
      tests/example-test.cpp
      tests/fortran-golden-test.cpp
      tests/interface-test.cpp
      tests/list-c6-upgrade-test.cpp
      tests/list-read-parity-test.cpp
      tests/constants-test.cpp
      tests/addressbook.capnp.c
      compiler/test.capnp.c
      compiler/schema-test.cpp
      compiler/schema.capnp.c
    )
    target_include_directories(capn-test PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/lib"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests"
      "${CMAKE_CURRENT_SOURCE_DIR}/compiler"
    )
    target_compile_definitions(capn-test PRIVATE
      "FORTRAN_GOLDEN_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\""
    )
    target_link_libraries(capn-test PRIVATE
      capnp_c
      ${capn_gtest_lib}
      Threads::Threads
    )
    add_test(NAME capn-test COMMAND capn-test)
  else()
    message(STATUS "GTest not found; skipping capn-test (install GTest or use meson)")
  endif()
endif()
