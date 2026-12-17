/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation and included
   in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
   Affero General Public License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
 */

import { execFileSync } from 'node:child_process'
import { cpSync, mkdtempSync, mkdirSync, readFileSync, rmSync } from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { expect, it } from 'vitest'

it('installs the Apache configuration in the SUSE directory without Apache', () => {
  const root = mkdtempSync(path.join(os.tmpdir(), 'bareos-webui-apache-'))
  try {
    const source = path.join(root, 'source')
    const build = path.join(root, 'build')
    const sysconfdir = path.join(root, 'etc')
    const webuiRoot = path.resolve(import.meta.dirname, '../..')
    for (const file of [
      'CMakeLists.txt',
      'install/apache/bareos-webui-vue.conf.in',
      'src/generated/bareos-version.js.in',
    ]) {
      mkdirSync(path.dirname(path.join(source, file)), { recursive: true })
      cpSync(path.join(webuiRoot, file), path.join(source, file))
    }
    execFileSync('cmake', [
      '-S', source,
      '-B', build,
      '-DBAREOS_PLATFORM=suse',
      `-Dsysconfdir=${sysconfdir}`,
      `-DCMAKE_INSTALL_FULL_DATAROOTDIR=${root}/share`,
      `-Dconfigtemplatedir=${root}/templates`,
    ], { stdio: 'pipe' })
    const installScript = readFileSync(path.join(build, 'cmake_install.cmake'), 'utf8')
    expect(installScript).toContain(`${sysconfdir}/apache2/conf.d`)
    expect(installScript).not.toContain(`${sysconfdir}/httpd/conf.d`)
  } finally {
    rmSync(root, { recursive: true, force: true })
  }
})
