#   BAREOS® - Backup Archiving REcovery Open Sourced
#
#   Copyright (C) 2025-2026 Bareos GmbH & Co. KG
#
#   This program is Free Software; you can redistribute it and/or
#   modify it under the terms of version three of the GNU Affero General Public
#   License as published by the Free Software Foundation and included
#   in the file LICENSE.

cmake_minimum_required(VERSION 3.17)

set(WEBUI_VUE_DIR ${CMAKE_INSTALL_FULL_DATAROOTDIR}/bareos-webui-vue)

# Detect Apache configuration directory
if(CMAKE_SYSTEM_NAME MATCHES "FreeBSD")
  # FreeBSD apache24 stores extra configs in ${PREFIX}/etc/apache24/Includes
  set(HTTPD_CONF ${sysconfdir}/apache24/Includes)
elseif(BAREOS_PLATFORM MATCHES "^(debian|ubuntu|univention)$")
  set(HTTPD_CONF ${sysconfdir}/apache2/conf-available)
elseif(BAREOS_PLATFORM STREQUAL "suse")
  set(HTTPD_CONF ${sysconfdir}/apache2/conf.d)
elseif(EXISTS ${sysconfdir}/httpd/conf.d)
  set(HTTPD_CONF ${sysconfdir}/httpd/conf.d)
elseif(EXISTS ${sysconfdir}/apache2/conf.d)
  set(HTTPD_CONF ${sysconfdir}/apache2/conf.d)
elseif(EXISTS ${sysconfdir}/apache/conf.d)
  set(HTTPD_CONF ${sysconfdir}/apache/conf.d)
elseif(EXISTS ${sysconfdir}/apache2/conf-available)
  set(HTTPD_CONF ${sysconfdir}/apache2/conf-available)
else()
  set(HTTPD_CONF ${sysconfdir}/httpd/conf.d)
endif()

configure_file(
  install/apache/bareos-webui-vue.conf.in
  ${CMAKE_CURRENT_BINARY_DIR}/install/apache/bareos-webui-vue.conf @ONLY
)

configure_file(
  ${CMAKE_CURRENT_SOURCE_DIR}/src/generated/bareos-version.js.in
  ${CMAKE_CURRENT_BINARY_DIR}/bareos-version.js.tmp @ONLY
)
# Only overwrite bareos-version.js when the content changes, to avoid making
# dist/index.html appear stale on every cmake run.
execute_process(
  COMMAND
    ${CMAKE_COMMAND} -E copy_if_different
    ${CMAKE_CURRENT_BINARY_DIR}/bareos-version.js.tmp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/generated/bareos-version.js
)

set(WEBUI_VUE_SRC "${CMAKE_CURRENT_SOURCE_DIR}")
set(WEBUI_VUE_DIST "${CMAKE_CURRENT_BINARY_DIR}/dist")
set(WEBUI_VUE_SOURCE_DIST "${WEBUI_VUE_SRC}/dist")
set(WEBUI_VUE_GIT_METADATA "${WEBUI_VUE_SRC}/../.git")
set(WEBUI_VUE_PACKAGE_JSON "${WEBUI_VUE_SRC}/package.json")
set(WEBUI_VUE_PACKAGE_LOCK "${WEBUI_VUE_SRC}/package-lock.json")
set(WEBUI_VUE_BUILD_SCRIPT "${WEBUI_VUE_SRC}/build-dist.cmake")
set(WEBUI_VUE_BUILD_STAMP "${CMAKE_CURRENT_BINARY_DIR}/webui-vue-build.stamp")
set(BAREOS_WEBUI_BUILD_KIND
    "selfcompiled"
    CACHE STRING "Bareos WebUI build identity"
)
set_property(
  CACHE BAREOS_WEBUI_BUILD_KIND PROPERTY STRINGS subscription community
                                         prerelease selfcompiled unknown
)
if(NOT BAREOS_WEBUI_BUILD_KIND MATCHES
   "^(subscription|community|prerelease|selfcompiled|unknown)$"
)
  message(
    FATAL_ERROR "Invalid BAREOS_WEBUI_BUILD_KIND: ${BAREOS_WEBUI_BUILD_KIND}"
  )
endif()
set(WEBUI_VUE_BUILD_KIND_FILE
    "${CMAKE_CURRENT_BINARY_DIR}/webui-vue-build-kind.txt"
)
file(
  GENERATE
  OUTPUT "${WEBUI_VUE_BUILD_KIND_FILE}"
  CONTENT "${BAREOS_WEBUI_BUILD_KIND}\n"
)
set(WEBUI_VUE_AUDIT_STAMP "${CMAKE_CURRENT_BINARY_DIR}/webui-vue-audit.stamp")
set(WEBUI_VUE_NPM_CI_STAMP "${CMAKE_CURRENT_BINARY_DIR}/webui-vue-npm-ci.stamp")
set(WEBUI_VUE_NPM_MISSING_SCRIPT
    "${CMAKE_CURRENT_BINARY_DIR}/webui-vue-npm-missing.cmake"
)

find_program(NPM_EXECUTABLE npm)
if(BAREOS_ENABLE_VUE_TESTS)
  add_test(
    NAME webui-vue:unit
    COMMAND ${NPM_EXECUTABLE} run test:unit
    WORKING_DIRECTORY "${WEBUI_VUE_SRC}"
  )
endif()

file(
  GENERATE
  OUTPUT "${WEBUI_VUE_NPM_MISSING_SCRIPT}"
  CONTENT
    "message(FATAL_ERROR \"npm executable not found. Install npm and re-run CMake to use bareos-webui-vue-build.\")\n"
)
set(WEBUI_VUE_INSTALL_CODE_TEMPLATE
    [=[
if(EXISTS "@WEBUI_VUE_DIST@/index.html")
  set(webui_vue_install_dist "@WEBUI_VUE_DIST@")
elseif(EXISTS "@WEBUI_VUE_SOURCE_DIST@/index.html" AND NOT EXISTS
                                                  "@WEBUI_VUE_GIT_METADATA@")
  set(webui_vue_install_dist "@WEBUI_VUE_SOURCE_DIST@")
else()
  message(
    FATAL_ERROR
      "Bareos WebUI Vue build-tree dist not found in @WEBUI_VUE_DIST@. In git checkouts, generate it with \"cmake --build <builddir> --target bareos-webui-vue-build\" before install. Source archives may install a prebuilt webui-vue/dist."
  )
endif()
file(INSTALL DESTINATION "@WEBUI_VUE_DIR@" TYPE DIRECTORY FILES
             "${webui_vue_install_dist}/"
)
]=]
)
string(CONFIGURE "${WEBUI_VUE_INSTALL_CODE_TEMPLATE}" WEBUI_VUE_INSTALL_CODE
       @ONLY
)

file(GLOB_RECURSE WEBUI_VUE_BUILD_INPUTS CONFIGURE_DEPENDS
     "${WEBUI_VUE_SRC}/src/*" "${WEBUI_VUE_SRC}/public/*"
     "${WEBUI_VUE_SRC}/scripts/*"
)
list(APPEND WEBUI_VUE_BUILD_INPUTS "${WEBUI_VUE_SRC}/index.html"
     "${WEBUI_VUE_SRC}/vite.config.js" "${WEBUI_VUE_BUILD_SCRIPT}"
     "${WEBUI_VUE_PACKAGE_JSON}" "${WEBUI_VUE_PACKAGE_LOCK}"
)

# The standalone bareos-webui-vue-build target generates the installable bundle
# in the build tree, keeping source-tree dist/ artifacts untracked. Keep it
# opt-in so generic CMake builds do not require npm to be installed.
if(NPM_EXECUTABLE)
  add_custom_command(
    OUTPUT "${WEBUI_VUE_NPM_CI_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E chdir "${WEBUI_VUE_SRC}" "${NPM_EXECUTABLE}" ci
    COMMAND ${CMAKE_COMMAND} -E touch "${WEBUI_VUE_NPM_CI_STAMP}"
    DEPENDS "${WEBUI_VUE_PACKAGE_JSON}" "${WEBUI_VUE_PACKAGE_LOCK}"
    COMMENT "Installing Bareos WebUI Vue npm dependencies"
    USES_TERMINAL VERBATIM
  )

  add_custom_command(
    OUTPUT "${WEBUI_VUE_AUDIT_STAMP}"
    COMMAND ${CMAKE_COMMAND} -E chdir "${WEBUI_VUE_SRC}" "${NPM_EXECUTABLE}"
            audit
    COMMAND ${CMAKE_COMMAND} -E touch "${WEBUI_VUE_AUDIT_STAMP}"
    DEPENDS "${WEBUI_VUE_NPM_CI_STAMP}" "${WEBUI_VUE_PACKAGE_JSON}"
            "${WEBUI_VUE_PACKAGE_LOCK}"
    COMMENT "Auditing Bareos WebUI Vue npm packages"
    USES_TERMINAL VERBATIM
  )

  add_custom_command(
    OUTPUT "${WEBUI_VUE_BUILD_STAMP}"
    COMMAND
      ${CMAKE_COMMAND} -DDIST_DIR=${WEBUI_VUE_DIST}
      -DBAREOS_WEBUI_BUILD_KIND=${BAREOS_WEBUI_BUILD_KIND} -P
      "${WEBUI_VUE_BUILD_SCRIPT}"
    COMMAND ${CMAKE_COMMAND} -E touch "${WEBUI_VUE_BUILD_STAMP}"
    DEPENDS "${WEBUI_VUE_AUDIT_STAMP}" "${WEBUI_VUE_BUILD_KIND_FILE}"
            ${WEBUI_VUE_BUILD_INPUTS}
    COMMENT "Building Bareos WebUI Vue dist bundle"
    USES_TERMINAL VERBATIM
  )

  add_custom_target(bareos-webui-vue-audit DEPENDS "${WEBUI_VUE_AUDIT_STAMP}")
  add_custom_target(bareos-webui-vue-build DEPENDS "${WEBUI_VUE_BUILD_STAMP}")
else()
  add_custom_target(
    bareos-webui-vue-audit
    COMMAND ${CMAKE_COMMAND} -P "${WEBUI_VUE_NPM_MISSING_SCRIPT}"
    VERBATIM
  )
  add_custom_target(bareos-webui-vue-build DEPENDS bareos-webui-vue-audit)
endif()

install(CODE "${WEBUI_VUE_INSTALL_CODE}" COMPONENT webui-vue)

install(
  FILES install/bareos/bareos-dir.d/console/admin.conf.example
  DESTINATION ${configtemplatedir}/bareos-dir.d/console/
  COMPONENT webui-vue
)
install(
  FILES install/bareos/bareos-dir.d/profile/webui-limited.conf.example
  DESTINATION ${configtemplatedir}/bareos-dir.d/profile/
  COMPONENT webui-vue
)

install(
  FILES ${CMAKE_CURRENT_BINARY_DIR}/install/apache/bareos-webui-vue.conf
  DESTINATION ${HTTPD_CONF}/
  COMPONENT webui-vue
)
