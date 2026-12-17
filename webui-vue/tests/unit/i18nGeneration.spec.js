/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026 Bareos GmbH & Co. KG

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

import { describe, expect, it } from 'vitest'

import { WEBUI_MESSAGES } from '../../src/i18n/catalogs.js'
import { WEBUI_LOCALES } from '../../src/i18n/locales.js'

describe('webui locale catalogs', () => {
  it('loads a catalog for every selectable locale', () => {
    expect(Object.keys(WEBUI_MESSAGES).sort()).toEqual(
      WEBUI_LOCALES.map(({ value }) => value).sort()
    )
    for (const { value } of WEBUI_LOCALES) {
      expect(WEBUI_MESSAGES[value].Restore).toBeTruthy()
    }
  })
})
