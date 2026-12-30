/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation and included
   in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
   GNU Affero General Public License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
 */

import { execFileSync, spawnSync } from 'node:child_process'
import { cpSync, mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { describe, expect, it } from 'vitest'

const webuiRoot = path.resolve(import.meta.dirname, '../..')

describe('WebUI package build identity', () => {
  it.each([
    [undefined, 'selfcompiled'],
    ['subscription', 'subscription'],
    ['community', 'community'],
    ['prerelease', 'prerelease'],
    ['unknown', 'unknown'],
  ])('embeds %s as %s in the Vite build configuration', (input, expected) => {
    const env = { ...process.env }
    if (input === undefined) delete env.BAREOS_WEBUI_BUILD_KIND
    else env.BAREOS_WEBUI_BUILD_KIND = input
    const result = execFileSync(process.execPath, [
      '--input-type=module',
      '-e',
      `import config from './vite.config.js'; console.log(config.define['import.meta.env.VITE_BAREOS_BUILD_KIND'])`,
    ], { cwd: webuiRoot, env, encoding: 'utf8' })
    expect(JSON.parse(result.trim())).toBe(expected)
  })

  it.each(['', 'not-a-build-kind'])('rejects invalid build identity %s', (input) => {
    const result = spawnSync(process.execPath, [
      '--input-type=module',
      '-e',
      `import './vite.config.js'`,
    ], {
      cwd: webuiRoot,
      env: { ...process.env, BAREOS_WEBUI_BUILD_KIND: input },
      encoding: 'utf8',
    })
    expect(result.status).not.toBe(0)
    expect(result.stderr).toContain('Invalid BAREOS_WEBUI_BUILD_KIND')
  })

  it('preserves a prebuilt bundle when an archive is built with another identity', () => {
    const root = mkdtempSync(path.join(os.tmpdir(), 'bareos-webui-archive-'))
    try {
      const source = path.join(root, 'webui-vue')
      const prebuilt = path.join(source, 'dist')
      const output = path.join(root, 'output')
      mkdirSync(prebuilt, { recursive: true })
      cpSync(path.join(webuiRoot, 'build-dist.cmake'), path.join(source, 'build-dist.cmake'))
      writeFileSync(path.join(prebuilt, 'index.html'), 'subscription bundle')
      execFileSync('cmake', [
        '-DBAREOS_WEBUI_BUILD_KIND=community',
        `-DDIST_DIR=${output}`,
        '-P', path.join(source, 'build-dist.cmake'),
      ])
      expect(readFileSync(path.join(output, 'index.html'), 'utf8')).toBe('subscription bundle')
    } finally {
      rmSync(root, { recursive: true, force: true })
    }
  })

  it('builds the WebUI without building the setup frontend', () => {
    const root = mkdtempSync(path.join(os.tmpdir(), 'bareos-webui-build-'))
    try {
      const source = path.join(root, 'webui-vue')
      const generated = path.join(source, 'src/generated')
      const modules = path.join(root, 'cmake')
      const setup = path.join(root, 'bareos-setup-vue')
      const npm = path.join(root, 'npm')
      const npmLog = path.join(root, 'npm.log')
      mkdirSync(generated, { recursive: true })
      mkdirSync(modules)
      mkdirSync(setup)
      cpSync(path.join(webuiRoot, 'build-dist.cmake'), path.join(source, 'build-dist.cmake'))
      writeFileSync(path.join(generated, 'bareos-version.js.in'), '@BAREOS_FULL_VERSION@')
      writeFileSync(path.join(modules, 'BareosVersionFromGit.cmake'), 'set(BAREOS_FULL_VERSION "test")\n')
      writeFileSync(path.join(modules, 'BareosExtractVersionInfo.cmake'), '')
      writeFileSync(path.join(setup, 'build-dist.cmake'), 'message(FATAL_ERROR "Unexpected setup build")\n')
      writeFileSync(npm, '#!/bin/sh\nprintf "%s\\n" "$*" >> "$WEBUI_NPM_LOG"\n', { mode: 0o755 })

      execFileSync('cmake', [`-DNPM_EXECUTABLE=${npm}`, '-P', path.join(source, 'build-dist.cmake')], {
        env: { ...process.env, WEBUI_NPM_LOG: npmLog },
      })
      expect(readFileSync(npmLog, 'utf8')).toContain(`run build -- --outDir ${path.join(source, 'dist')}`)
    } finally {
      rmSync(root, { recursive: true, force: true })
    }
  })
})
