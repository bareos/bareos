#!/bin/bash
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
#   WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
#   or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public
#   License for more details.
#
#   You should have received a copy of the GNU Affero General Public License
#   along with this program; if not, write to the Free Software
#   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
#   02110-1301, USA.

set -euo pipefail

cmake -S . -B cmake-build \
  -DBUILD_TESTING=ON \
  -DBAREOS_ENABLE_VUE_TESTS=ON \
  -DENABLE_BAREOS_SETUP=ON \
  -DENABLE_WEBUI=ON \
  -DENABLE_SYSTEMTESTS=OFF

npm ci --prefix bareos-setup-vue
npm ci --prefix webui-vue

test_regex='^(bareos-setup:vue|webui-vue:unit)$'
if ! LC_ALL=C ctest --test-dir cmake-build --parallel "$(nproc)" -N -R "$test_regex" \
  | grep -q 'Total Tests: 2$'; then
  echo "Both Vue unit test suites must be registered" >&2
  exit 1
fi

ctest --test-dir cmake-build --parallel "$(nproc)" -T Test \
  --output-on-failure --no-tests=error -R "$test_regex"
