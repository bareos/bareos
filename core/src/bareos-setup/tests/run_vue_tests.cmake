#   BAREOS® - Backup Archiving REcovery Open Sourced
#
#   Copyright (C) 2026-2026 Bareos GmbH & Co. KG
#
#   This program is Free Software; you can redistribute it and/or
#   modify it under the terms of version three of the GNU Affero General Public
#   License as published by the Free Software Foundation and included
#   in the file LICENSE.
#
#   This program is distributed in the hope that it will be useful, but
#   WITHOUT ANY WARRANTY; without even the implied warranty of
#   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
#   Affero General Public License for more details.
#
#   You should have received a copy of the GNU Affero General Public
#   License along with this program. If not, see
#   <https://www.gnu.org/licenses/>.

execute_process(
  COMMAND "${NPM_EXECUTABLE}" ls --all
  WORKING_DIRECTORY "${SETUP_VUE_SRC}"
  RESULT_VARIABLE npm_ls_result
  OUTPUT_QUIET ERROR_QUIET
)

if(NOT npm_ls_result EQUAL 0)
  execute_process(
    COMMAND "${NPM_EXECUTABLE}" ci
    WORKING_DIRECTORY "${SETUP_VUE_SRC}"
    RESULT_VARIABLE npm_ci_result
  )
  if(NOT npm_ci_result EQUAL 0)
    message(FATAL_ERROR "npm ci failed with exit code ${npm_ci_result}")
  endif()
endif()

execute_process(
  COMMAND "${NPM_EXECUTABLE}" test
  WORKING_DIRECTORY "${SETUP_VUE_SRC}"
  RESULT_VARIABLE npm_test_result
)
if(NOT npm_test_result EQUAL 0)
  message(FATAL_ERROR "npm test failed with exit code ${npm_test_result}")
endif()
