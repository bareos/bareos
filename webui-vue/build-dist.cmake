#   BAREOS® - Backup Archiving REcovery Open Sourced
#
#   Copyright (C) 2025-2026 Bareos GmbH & Co. KG
#
#   This program is Free Software; you can redistribute it and/or
#   modify it under the terms of version three of the GNU Affero General Public
#   License as published by the Free Software Foundation and included
#   in the file LICENSE.

cmake_minimum_required(VERSION 3.17...3.31)

set(WEBUI_VUE_SRC_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(REPO_ROOT_DIR "${WEBUI_VUE_SRC_DIR}/..")
set(SOURCE_DIST_DIR "${WEBUI_VUE_SRC_DIR}/dist")

if(NOT DEFINED DIST_DIR)
  set(DIST_DIR "${SOURCE_DIST_DIR}")
  set(BUILD_SETUP_VUE_DIST TRUE)
endif()

if(EXISTS "${SOURCE_DIST_DIR}/index.html" AND NOT EXISTS
                                              "${REPO_ROOT_DIR}/.git"
)
  message(
    STATUS
      "Using prebuilt webui-vue dist from ${SOURCE_DIST_DIR}; its build identity is unchanged"
  )
  if(NOT DIST_DIR STREQUAL SOURCE_DIST_DIR)
    file(REMOVE_RECURSE "${DIST_DIR}")
    file(MAKE_DIRECTORY "${DIST_DIR}")
    file(COPY "${SOURCE_DIST_DIR}/" DESTINATION "${DIST_DIR}")
  endif()
  return()
endif()

if(NOT DEFINED BAREOS_WEBUI_BUILD_KIND)
  set(BAREOS_WEBUI_BUILD_KIND "selfcompiled")
endif()
if(NOT BAREOS_WEBUI_BUILD_KIND MATCHES
   "^(subscription|community|prerelease|selfcompiled|unknown)$"
)
  message(
    FATAL_ERROR "Invalid BAREOS_WEBUI_BUILD_KIND: ${BAREOS_WEBUI_BUILD_KIND}"
  )
endif()

set(VERSION_TEMPLATE_FILE
    "${WEBUI_VUE_SRC_DIR}/src/generated/bareos-version.js.in"
)
set(VERSION_OUTPUT_FILE "${WEBUI_VUE_SRC_DIR}/src/generated/bareos-version.js")

if(NOT DEFINED NPM_EXECUTABLE)
  find_program(NPM_EXECUTABLE npm)
endif()

if(NOT NPM_EXECUTABLE)
  message(FATAL_ERROR "npm executable not found")
endif()

set(PROJECT_SOURCE_DIR "${REPO_ROOT_DIR}")
set(CMAKE_MODULE_PATH "${REPO_ROOT_DIR}/cmake" "${REPO_ROOT_DIR}/core/cmake"
                      "${REPO_ROOT_DIR}/webui/cmake"
)

find_package(Git QUIET)
include(BareosVersionFromGit)
include(BareosExtractVersionInfo)

file(READ "${VERSION_TEMPLATE_FILE}" VERSION_FILE_TEMPLATE)
string(REPLACE "@BAREOS_FULL_VERSION@" "${BAREOS_FULL_VERSION}"
               GENERATED_VERSION_FILE "${VERSION_FILE_TEMPLATE}"
)

set(WRITE_VERSION_FILE TRUE)
if(EXISTS "${VERSION_OUTPUT_FILE}")
  file(READ "${VERSION_OUTPUT_FILE}" CURRENT_VERSION_FILE)
  if(CURRENT_VERSION_FILE STREQUAL GENERATED_VERSION_FILE)
    set(WRITE_VERSION_FILE FALSE)
  endif()
endif()

if(WRITE_VERSION_FILE)
  file(WRITE "${VERSION_OUTPUT_FILE}" "${GENERATED_VERSION_FILE}")
endif()

file(REMOVE_RECURSE "${DIST_DIR}")

message(STATUS "Running npm ci in ${WEBUI_VUE_SRC_DIR}")
execute_process(
  COMMAND "${NPM_EXECUTABLE}" ci
  WORKING_DIRECTORY "${WEBUI_VUE_SRC_DIR}"
  RESULT_VARIABLE npm_ci_result
)
if(NOT npm_ci_result EQUAL 0)
  message(FATAL_ERROR "npm ci failed with exit code ${npm_ci_result}")
endif()

message(STATUS "Running npm audit in ${WEBUI_VUE_SRC_DIR}")
execute_process(
  COMMAND "${NPM_EXECUTABLE}" audit
  WORKING_DIRECTORY "${WEBUI_VUE_SRC_DIR}"
  RESULT_VARIABLE npm_audit_result
)
if(NOT npm_audit_result EQUAL 0)
  message(WARNING "npm audit failed with exit code ${npm_audit_result}")
endif()

message(STATUS "Building webui-vue dist in ${DIST_DIR}")
execute_process(
  COMMAND
    "${CMAKE_COMMAND}" -E env "BAREOS_FULL_VERSION=${BAREOS_FULL_VERSION}"
    "BAREOS_WEBUI_BUILD_KIND=${BAREOS_WEBUI_BUILD_KIND}" "${NPM_EXECUTABLE}" run
    build -- --outDir "${DIST_DIR}"
  WORKING_DIRECTORY "${WEBUI_VUE_SRC_DIR}"
  RESULT_VARIABLE npm_build_result
)
if(NOT npm_build_result EQUAL 0)
  message(FATAL_ERROR "npm run build failed with exit code ${npm_build_result}")
endif()

if(BUILD_SETUP_VUE_DIST
   AND EXISTS "${REPO_ROOT_DIR}/bareos-setup-vue/build-dist.cmake"
)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -P
            "${REPO_ROOT_DIR}/bareos-setup-vue/build-dist.cmake"
    RESULT_VARIABLE setup_vue_build_result
  )
  file(REMOVE_RECURSE "${REPO_ROOT_DIR}/bareos-setup-vue/node_modules")
  if(NOT setup_vue_build_result EQUAL 0)
    message(
      FATAL_ERROR
        "bareos-setup-vue build failed with exit code ${setup_vue_build_result}"
    )
  endif()
endif()
