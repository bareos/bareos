#   BAREOS® - Backup Archiving REcovery Open Sourced
#
#   Copyright (C) 2026-2026 Bareos GmbH & Co. KG
#
#   This program is Free Software; you can redistribute it and/or
#   modify it under the terms of version three of the GNU Affero General Public
#   License as published by the Free Software Foundation and included
#   in the file LICENSE.

cmake_minimum_required(VERSION 3.17)
project(systemtest-port-allocation NONE)
enable_testing()

include("${SYSTEMTEST_SOURCE_DIR}/cmake/BareosSystemtestFunctions.cmake")

macro(prepare_testdir_for_daemon_run)

endmacro()

macro(check_allocation name expected)
  prepare_test(${name} ${name} ${name})
  if(NOT BASEPORT EQUAL ${expected} OR NOT dir_port EQUAL ${expected})
    message(FATAL_ERROR "${name} received an unexpected base port: ${BASEPORT}")
  endif()
  math(EXPR expected_fd_port "${expected} + 1")
  if(NOT fd_port EQUAL expected_fd_port)
    message(FATAL_ERROR "${name} received an unexpected file daemon port")
  endif()
  configure_file(
    "${SYSTEMTEST_SOURCE_DIR}/environment.in"
    "${CMAKE_CURRENT_BINARY_DIR}/${name}.env" @ONLY
  )
  file(READ "${CMAKE_CURRENT_BINARY_DIR}/${name}.env" configured_environment)
  if(NOT configured_environment MATCHES "export BASEPORT=${expected}\n"
     OR NOT configured_environment MATCHES
        "export BAREOS_FD_PORT=${expected_fd_port}\n"
  )
    message(FATAL_ERROR "${name} environment has inconsistent ports")
  endif()
endmacro()

set_property(GLOBAL PROPERTY SYSTEMTEST_NEXT_BASEPORT 30001)
check_allocation(first 30001)

create_systemtest(system: disabled DISABLED)
set(TESTS_TO_SKIP system:skipped)
create_systemtest(system: skipped)
get_property(next_baseport GLOBAL PROPERTY SYSTEMTEST_NEXT_BASEPORT)
if(NOT next_baseport EQUAL 30011)
  message(FATAL_ERROR "Disabled or skipped tests consumed a port block")
endif()

add_subdirectory(child)
check_allocation(after-child 30021)
