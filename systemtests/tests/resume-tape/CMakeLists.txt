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
#   You should have received a copy of the GNU Affero General Public License
#   along with this program; if not, write to the Free Software
#   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
#   02110-1301, USA.

get_filename_component(BASENAME ${CMAKE_CURRENT_BINARY_DIR} NAME)
# Besides a changer, a single drive without changer will do:
# -Dresume-tape-device=/dev/nst0
if(AUTOCHANGER_TEST_ENABLED OR DEFINED resume-tape-device)
  set(RESUME_TAPE_DEVICE "${resume-tape-device}")
  create_systemtest(${SYSTEMTEST_PREFIX} ${BASENAME})
  # The tape tests share the changer, run them one after the other.
  set_tests_properties(
    ${SYSTEMTEST_PREFIX}resume-tape:setup
    ${SYSTEMTEST_PREFIX}resume-tape:resume-tape-after-cancel
    ${SYSTEMTEST_PREFIX}resume-tape:resume-tape-after-director-kill
    ${SYSTEMTEST_PREFIX}resume-tape:resume-tape-after-sd-kill
    ${SYSTEMTEST_PREFIX}resume-tape:resume-tape-end-of-tape
    ${SYSTEMTEST_PREFIX}resume-tape:resume-tape-volume-change
    ${SYSTEMTEST_PREFIX}resume-tape:cleanup
    PROPERTIES RESOURCE_LOCK autochanger_resource
  )
else()
  create_systemtest(${SYSTEMTEST_PREFIX} ${BASENAME} DISABLED)
endif()
