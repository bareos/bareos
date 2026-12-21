#   BAREOS® - Backup Archiving REcovery Open Sourced
#
#   Copyright (C) 2024-2026 Bareos GmbH & Co. KG
#
#   This program is Free Software; you can redistribute it and/or
#   modify it under the terms of version three of the GNU Affero General Public
#   License as published by the Free Software Foundation and included
#   in the file LICENSE.

cmake_minimum_required(VERSION 3.17)

find_package(Threads REQUIRED)
find_package(Jansson REQUIRED)

# ---------------------------------------------------------------------------
# Vue / npm build
# ---------------------------------------------------------------------------
set(SETUP_VUE_SRC "${CMAKE_SOURCE_DIR}/bareos-setup-vue")
set(SETUP_VUE_DIST "${CMAKE_CURRENT_BINARY_DIR}/dist")
set(SETUP_VUE_SOURCE_DIST "${SETUP_VUE_SRC}/dist")
set(SETUP_VUE_DIST_INDEX "${SETUP_VUE_DIST}/index.html")
set(SETUP_VUE_PACKAGE_JSON "${SETUP_VUE_SRC}/package.json")
set(SETUP_VUE_PACKAGE_LOCK "${SETUP_VUE_SRC}/package-lock.json")
set(SETUP_VUE_BUILD_SCRIPT "${SETUP_VUE_SRC}/build-dist.cmake")
set(SETUP_VUE_BUILD_STAMP
    "${CMAKE_CURRENT_BINARY_DIR}/bareos-setup-vue-build.stamp"
)
set(SETUP_VUE_NPM_MISSING_SCRIPT
    "${CMAKE_CURRENT_BINARY_DIR}/bareos-setup-vue-npm-missing.cmake"
)

find_program(NPM_EXECUTABLE npm)
file(
  GENERATE
  OUTPUT "${SETUP_VUE_NPM_MISSING_SCRIPT}"
  CONTENT
    "message(FATAL_ERROR \"npm executable not found. Install npm and re-run CMake to use bareos-setup-vue-build.\")\n"
)

file(GLOB_RECURSE SETUP_VUE_BUILD_INPUTS CONFIGURE_DEPENDS
     "${SETUP_VUE_SRC}/src/*" "${SETUP_VUE_SRC}/public/*"
)
list(APPEND SETUP_VUE_BUILD_INPUTS "${SETUP_VUE_SRC}/index.html"
     "${SETUP_VUE_SRC}/vite.config.js" "${SETUP_VUE_BUILD_SCRIPT}"
     "${SETUP_VUE_PACKAGE_JSON}" "${SETUP_VUE_PACKAGE_LOCK}"
)

# Keep the Vue build opt-in, the same way webui-vue/CMakeLists.txt does: a
# generic configure does not require npm to be installed, but attempting to
# actually build (or install) bareos-setup without it fails with a clear,
# actionable error instead of leaving the "bareos-setup" target undefined.
if(NPM_EXECUTABLE)
  add_custom_command(
    OUTPUT "${SETUP_VUE_BUILD_STAMP}" "${SETUP_VUE_DIST_INDEX}"
    COMMAND ${CMAKE_COMMAND} -DDIST_DIR=${SETUP_VUE_DIST} -P
            "${SETUP_VUE_BUILD_SCRIPT}"
    COMMAND ${CMAKE_COMMAND} -E touch "${SETUP_VUE_BUILD_STAMP}"
    DEPENDS ${SETUP_VUE_BUILD_INPUTS}
    COMMENT "Building bareos-setup-vue dist bundle"
    USES_TERMINAL VERBATIM
  )
  add_custom_target(bareos-setup-vue-build DEPENDS "${SETUP_VUE_BUILD_STAMP}")
elseif(EXISTS "${SETUP_VUE_SOURCE_DIST}/index.html")
  # Source archives may ship a prebuilt bareos-setup-vue/dist; use it directly
  # without requiring npm.
  add_custom_command(
    OUTPUT "${SETUP_VUE_BUILD_STAMP}" "${SETUP_VUE_DIST_INDEX}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SETUP_VUE_SOURCE_DIST}"
            "${SETUP_VUE_DIST}"
    COMMAND ${CMAKE_COMMAND} -E touch "${SETUP_VUE_BUILD_STAMP}"
    DEPENDS "${SETUP_VUE_SOURCE_DIST}/index.html"
    COMMENT "Using prepared bareos-setup-vue/dist bundle (npm not found)"
    VERBATIM
  )
  add_custom_target(bareos-setup-vue-build DEPENDS "${SETUP_VUE_BUILD_STAMP}")
else()
  add_custom_target(
    bareos-setup-vue-build
    COMMAND ${CMAKE_COMMAND} -P "${SETUP_VUE_NPM_MISSING_SCRIPT}"
    VERBATIM
  )
endif()

# ---------------------------------------------------------------------------
# Asset embedding
# ---------------------------------------------------------------------------
set(EMBEDDED_ASSETS_CC "${CMAKE_CURRENT_BINARY_DIR}/embedded_assets.cc")

add_custom_command(
  OUTPUT "${EMBEDDED_ASSETS_CC}"
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/embed_assets.py"
          "${SETUP_VUE_DIST}" "${EMBEDDED_ASSETS_CC}"
  DEPENDS "${SETUP_VUE_BUILD_STAMP}"
          "${CMAKE_CURRENT_SOURCE_DIR}/embed_assets.py"
  COMMENT "Embedding bareos-setup-vue assets"
  VERBATIM
)

# ---------------------------------------------------------------------------
# bareos-setup executable
# ---------------------------------------------------------------------------
set(SETUP_SOURCES
    main.cc
    http_server.cc
    setup_session.cc
    setup_steps.cc
    command_runner.cc
    executable_path.cc
    browser_launcher.cc
    os_detector.cc
    tui_wizard.cc
    "${EMBEDDED_ASSETS_CC}"
)

add_executable(bareos-setup ${SETUP_SOURCES})

# Make sure assets are embedded before compiling
add_dependencies(bareos-setup bareos-setup-vue-build)

target_compile_features(bareos-setup PRIVATE cxx_std_20)
target_compile_options(
  bareos-setup PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wno-maybe-uninitialized>
)

target_compile_definitions(
  bareos-setup PRIVATE BAREOS_FULL_VERSION="${BAREOS_FULL_VERSION}"
)

target_include_directories(
  bareos-setup PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                       "${CMAKE_CURRENT_BINARY_DIR}"
)
target_link_libraries(
  bareos-setup PRIVATE Bareos::HttpProtocol Bareos::HttpServer
                       Bareos::WebSocket
)

# ---------------------------------------------------------------------------
# Portable single-binary build
#
# bareos-setup uses no NSS-dependent libc functions (no getpwnam, gethostbyname,
# getaddrinfo, ...) and performs all actual HTTPS traffic by shelling out to the
# system "curl" instead of using OpenSSL for TLS in-process. This makes it safe
# to link it fully statically, producing a single binary with no runtime library
# dependencies at all, capable of running unmodified on any supported distro
# regardless of its glibc/ OpenSSL/Jansson version. This is intended to be built
# inside the musl/ Alpine container in devtools/bareos-setup-static-build/ (see
# devtools/build-bareos-setup-static.sh), not installed through the normal
# distro packages.
option(
  BAREOS_SETUP_STATIC
  "Link bareos-setup fully statically for a portable, distro-independent single binary"
  OFF
)
if(BAREOS_SETUP_STATIC)
  # -static requires actual .a archives: the OpenSSL::SSL/OpenSSL::Crypto/
  # Jansson::Jansson imported targets normally resolve to shared objects, so
  # look up their static archives explicitly instead of linking those imported
  # targets. A static executable also can't be position-independent (-pie), so
  # PIE is turned off for this target too.
  set(_bareos_setup_saved_lib_suffixes ${CMAKE_FIND_LIBRARY_SUFFIXES})
  set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
  find_library(BAREOS_SETUP_STATIC_SSL_LIBRARY NAMES ssl)
  find_library(BAREOS_SETUP_STATIC_CRYPTO_LIBRARY NAMES crypto)
  find_library(BAREOS_SETUP_STATIC_JANSSON_LIBRARY NAMES jansson)
  set(CMAKE_FIND_LIBRARY_SUFFIXES ${_bareos_setup_saved_lib_suffixes})
  if(NOT BAREOS_SETUP_STATIC_SSL_LIBRARY
     OR NOT BAREOS_SETUP_STATIC_CRYPTO_LIBRARY
     OR NOT BAREOS_SETUP_STATIC_JANSSON_LIBRARY
  )
    message(
      FATAL_ERROR
        "BAREOS_SETUP_STATIC requires static .a archives for OpenSSL and Jansson"
    )
  endif()
  # Override the WebSocket library's transitive Crypto dependency only for this
  # executable; other consumers must retain their normal OpenSSL target.
  set_property(
    TARGET bareos-setup PROPERTY BAREOS_WEBSOCKET_CRYPTO_LIBRARY
                                 "${BAREOS_SETUP_STATIC_CRYPTO_LIBRARY}"
  )
  target_link_options(bareos-setup PRIVATE -static -no-pie)
  set_target_properties(bareos-setup PROPERTIES POSITION_INDEPENDENT_CODE OFF)

  # Strip debug info at link time and drop unused code/data (each
  # function/variable in its own section, so the linker's --gc-sections can
  # discard ones that are never referenced). Debug symbols alone account for
  # roughly 3/4 of the unstripped binary's size, and this static build is meant
  # to be a distributed, portable artifact rather than a debug build.
  target_compile_options(
    bareos-setup PRIVATE -ffunction-sections -fdata-sections
  )
  target_link_options(bareos-setup PRIVATE -s -Wl,--gc-sections)
endif()

if(BAREOS_SETUP_STATIC)
  target_link_libraries(
    bareos-setup
    PRIVATE ${BAREOS_SETUP_STATIC_SSL_LIBRARY}
            ${BAREOS_SETUP_STATIC_CRYPTO_LIBRARY}
            ${BAREOS_SETUP_STATIC_JANSSON_LIBRARY}
            Threads::Threads
            CLI11::CLI11
  )
else()
  target_link_libraries(
    bareos-setup PRIVATE OpenSSL::SSL OpenSSL::Crypto Jansson::Jansson
                         Threads::Threads CLI11::CLI11
  )
endif()

if(BAREOS_ENABLE_VUE_TESTS)
  add_test(
    NAME bareos-setup:vue
    COMMAND
      "${CMAKE_COMMAND}" "-DNPM_EXECUTABLE=${NPM_EXECUTABLE}"
      "-DSETUP_VUE_SRC=${SETUP_VUE_SRC}" -P
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_vue_tests.cmake"
  )
endif()

if(BUILD_TESTING AND GTest_FOUND)
  include(GoogleTest)

  add_executable(
    bareos-setup-test-cli ${SETUP_SOURCES} tests/test_cli_os_detector.cc
  )
  add_dependencies(bareos-setup-test-cli bareos-setup-vue-build)
  target_compile_features(bareos-setup-test-cli PRIVATE cxx_std_20)
  target_compile_options(
    bareos-setup-test-cli
    PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wno-maybe-uninitialized>
  )
  target_compile_definitions(
    bareos-setup-test-cli PRIVATE BAREOS_FULL_VERSION="${BAREOS_FULL_VERSION}"
                                  BAREOS_SETUP_TEST_CLI
  )
  target_include_directories(
    bareos-setup-test-cli PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                  "${CMAKE_CURRENT_BINARY_DIR}"
  )
  target_link_libraries(
    bareos-setup-test-cli
    PRIVATE Bareos::HttpProtocol Bareos::HttpServer Bareos::WebSocket
            OpenSSL::SSL OpenSSL::Crypto Jansson::Jansson Threads::Threads
            CLI11::CLI11
  )

  add_test(NAME bareos-setup:embed-assets
           COMMAND ${Python3_EXECUTABLE}
                   "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_embed_assets.py"
  )

  add_executable(
    test_bareos_setup_steps
    tests/test_setup_steps_shared.cc
    tests/test_http_server.cc
    setup_steps.cc
    command_runner.cc
    executable_path.cc
    browser_launcher.cc
    os_detector.cc
    setup_session.cc
    http_server.cc
    tui_wizard.cc
    "${EMBEDDED_ASSETS_CC}"
  )
  add_dependencies(
    test_bareos_setup_steps bareos-setup bareos-setup-test-cli
    bareos-setup-vue-build
  )
  target_compile_features(test_bareos_setup_steps PRIVATE cxx_std_20)
  target_compile_options(
    test_bareos_setup_steps
    PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wno-maybe-uninitialized>
  )
  target_compile_definitions(
    test_bareos_setup_steps
    PRIVATE BAREOS_FULL_VERSION="${BAREOS_FULL_VERSION}"
            BAREOS_SETUP_TEST_EXECUTABLE="$<TARGET_FILE:bareos-setup>"
  )
  target_include_directories(
    test_bareos_setup_steps PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}"
                                    "${CMAKE_CURRENT_BINARY_DIR}"
  )
  target_link_libraries(
    test_bareos_setup_steps
    PRIVATE Bareos::HttpProtocol Bareos::HttpServer Bareos::WebSocket
            GTest::gtest_main Threads::Threads OpenSSL::SSL OpenSSL::Crypto
            Jansson::Jansson
  )
  gtest_discover_tests(
    test_bareos_setup_steps TEST_PREFIX gtest: DISCOVERY_TIMEOUT 120
  )

  add_test(
    NAME bareos-setup:unattended-dry-run
    COMMAND
      bareos-setup-test-cli --unattended --dry --override-repo-url
      https://ci.example/build/EL_9 --extra-package bareos --extra-package
      bareos-storage-droplet
  )
  set_tests_properties(
    bareos-setup:unattended-dry-run
    PROPERTIES PASS_REGULAR_EXPRESSION
               "bareos-storage-droplet;systemctl is-active bareos-webui-proxy"
  )
  add_test(NAME bareos-setup:dry-run-help COMMAND bareos-setup --help)
  set_tests_properties(
    bareos-setup:dry-run-help PROPERTIES PASS_REGULAR_EXPRESSION
                                         "No root required"
  )
  add_test(NAME bareos-setup:listen-help COMMAND bareos-setup --help)
  set_tests_properties(
    bareos-setup:listen-help
    PROPERTIES PASS_REGULAR_EXPRESSION "--listen.*127[.]0[.]0[.]1"
               FAIL_REGULAR_EXPRESSION "Defaults to 127[.]0[.]0[.]1"
  )
  add_test(NAME bareos-setup:tui-dry-run-dispatch
           COMMAND ${CMAKE_COMMAND} -E env "PATH=" $<TARGET_FILE:bareos-setup>
                   --tui --dry
  )
  set_tests_properties(
    bareos-setup:tui-dry-run-dispatch PROPERTIES PASS_REGULAR_EXPRESSION
                                                 "No supported package manager"
  )
  add_test(NAME bareos-setup:unattended-without-webui
           COMMAND bareos-setup-test-cli --unattended --dry --override-repo-url
                   https://ci.example/build/EL_9 --without-webui
  )
  set_tests_properties(
    bareos-setup:unattended-without-webui
    PROPERTIES PASS_REGULAR_EXPRESSION "systemctl is-active bareos"
               FAIL_REGULAR_EXPRESSION
               "bareos-webui;HTTP listener;install[^\n]* acl([ \n]|$)"
  )
  add_test(
    NAME bareos-setup:unattended-without-webui-extra-acl
    COMMAND bareos-setup-test-cli --unattended --dry --override-repo-url
            https://ci.example/build/EL_9 --without-webui --extra-package acl
  )
  set_tests_properties(
    bareos-setup:unattended-without-webui-extra-acl
    PROPERTIES PASS_REGULAR_EXPRESSION "install[^\n]* acl([ \n]|$)"
               FAIL_REGULAR_EXPRESSION "bareos-webui;HTTP listener"
  )
  add_test(NAME bareos-setup:unattended-default-repository
           COMMAND bareos-setup-test-cli --unattended --dry
  )
  set_tests_properties(
    bareos-setup:unattended-default-repository
    PROPERTIES PASS_REGULAR_EXPRESSION "download.bareos.org/current"
               FAIL_REGULAR_EXPRESSION "would override;Subscription login"
  )
  add_test(NAME bareos-setup:unattended-excludes-tui
           COMMAND bareos-setup --unattended --tui --dry
  )
  add_test(
    NAME bareos-setup:unattended-without-tape-support
    COMMAND
      bareos-setup-test-cli --unattended --dry --override-repo-url
      https://ci.example/build/EL_9 --without-tape-support --without-webui
  )
  set_tests_properties(
    bareos-setup:unattended-without-tape-support
    PROPERTIES PASS_REGULAR_EXPRESSION "Tape support disabled"
               FAIL_REGULAR_EXPRESSION "install[^\n]*bareos-storage-tape"
  )
  add_test(NAME bareos-setup:unattended-tape-consent-conflict
           COMMAND bareos-setup --unattended --dry --without-tape-support
                   --allow-tape-repositories
  )
  set_tests_properties(
    bareos-setup:unattended-tape-consent-conflict PROPERTIES WILL_FAIL TRUE
  )
  set_tests_properties(
    bareos-setup:unattended-excludes-tui PROPERTIES WILL_FAIL TRUE
  )
endif()
