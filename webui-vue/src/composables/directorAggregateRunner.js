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

import { createDirectorCommandClient } from './directorAggregate.js'

export async function runDirectorAggregates(credentials, directors, loadDirectorData, options = {}) {
  return Promise.allSettled(directors.map(async (director) => {
    const client = await createDirectorCommandClient({
      ...credentials,
      director,
    }, { signal: options.signal })
    const disconnect = () => client.disconnect()
    options.signal?.addEventListener('abort', disconnect, { once: true })

    try {
      if (options.signal?.aborted) {
        throw new Error('Connection cancelled')
      }
      return await loadDirectorData({ client, director })
    } finally {
      options.signal?.removeEventListener('abort', disconnect)
      client.disconnect()
    }
  }))
}

export function fulfilledDirectorValues(results) {
  return results
    .filter(result => result.status === 'fulfilled')
    .map(result => result.value)
}

export function directorAggregateErrors(results, directors, fallbackMessage) {
  return results.flatMap((result, index) => (
    result.status === 'rejected'
      ? [{
        director: directors[index],
        message: result.reason?.message ?? fallbackMessage,
      }]
      : []
  ))
}
