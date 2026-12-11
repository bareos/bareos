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

npm ci --prefix bareos-setup-vue
npm ci --prefix webui-vue
npm exec --prefix webui-vue -- playwright install ffmpeg

cmake -S . -B cmake-build \
  -DBUILD_TESTING=ON \
  -DBAREOS_ENABLE_VUE_TESTS=ON \
  -DENABLE_BAREOS_SETUP=ON \
  -DENABLE_WEBUI=ON \
  -DENABLE_SYSTEMTESTS=ON \
  -Dpostgresql=ON \
  -Dhostname=localhost

cmake --build cmake-build --parallel "$(nproc)"

pg_dir="$(mktemp -d /tmp/bareos-vue-pg.XXXXXX)"
pg_started=false
trap 'if "$pg_started"; then pg_ctl -D "$pg_dir/data" -m fast -w stop || exit 1; fi; rm -rf -- "$pg_dir"' EXIT
export PGHOST="$pg_dir"
export PGDATABASE=postgres
initdb -D "$pg_dir/data" -A trust --no-instructions
pg_ctl -D "$pg_dir/data" -l "$pg_dir/postgres.log" \
  -o "-k $pg_dir -c listen_addresses=''" -w start
pg_started=true
createuser regress

test_regex='^(bareos-setup:vue|webui-vue:(unit|admin-smoke|readonly-smoke|testuser-smoke|testuser-tls-psk-smoke|admin-smoke-multi-director))$'
test_list="$(LC_ALL=C ctest --test-dir cmake-build -N -FA '.*' -R "$test_regex")"
if ! grep -q 'Total Tests: 7$' <<<"$test_list" \
  || grep -q '(Disabled)' <<<"$test_list"; then
  echo "Both Vue unit suites and all five browser profiles must be enabled:" >&2
  echo "$test_list" >&2
  exit 1
fi

ctest --test-dir cmake-build --parallel "$(nproc)" -T Test \
  --output-on-failure --no-tests=error -R "$test_regex"
