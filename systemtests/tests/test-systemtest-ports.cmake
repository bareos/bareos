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

file(STRINGS "${SELENIUM_ENV}" selenium_port REGEX "^export BASEPORT=[0-9]+$")
file(STRINGS "${SYSTEM_ENV}" system_port REGEX "^export BASEPORT=[0-9]+$")
if(NOT selenium_port OR NOT system_port)
  message(FATAL_ERROR "Could not read the system test base ports")
endif()

string(REPLACE "export BASEPORT=" "" selenium_port "${selenium_port}")
string(REPLACE "export BASEPORT=" "" system_port "${system_port}")
math(EXPR port_difference "${system_port} - ${selenium_port}")
if(port_difference LESS 10)
  message(FATAL_ERROR "Selenium and system test port ranges overlap")
endif()
