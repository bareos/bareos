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

import { createPinia, setActivePinia } from 'pinia'
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import {
  createJobsSnapshotCache,
  fetchAggregatedJobsPage,
  sortJobsByPagination,
  usesDefaultJobsSorting,
} from '../../src/composables/jobsAggregate.js'

class FakeWebSocket {
  static instances = []
  static CONNECTING = 0
  static OPEN = 1
  static CLOSING = 2
  static CLOSED = 3

  constructor(url) {
    this.url = url
    this.readyState = FakeWebSocket.CONNECTING
    this.sent = []
    this.onopen = null
    this.onmessage = null
    this.onerror = null
    this.onclose = null
    FakeWebSocket.instances.push(this)
  }

  send(payload) {
    this.sent.push(payload)
  }

  open() {
    this.readyState = FakeWebSocket.OPEN
    this.onopen?.()
  }

  close() {
    this.readyState = FakeWebSocket.CLOSED
    this.onclose?.()
  }
}

describe('jobs aggregate helpers', () => {
  beforeEach(() => {
    setActivePinia(createPinia())
    FakeWebSocket.instances = []
    vi.stubGlobal('WebSocket', FakeWebSocket)
    vi.useFakeTimers()
  })

  afterEach(() => {
    vi.useRealTimers()
  })

  it('shares a snapshot across pages and reloads after invalidation or filter changes', async () => {
    const cache = createJobsSnapshotCache()
    let resolveFirst
    const fetch = vi.fn()
      .mockImplementationOnce(() => new Promise(resolve => { resolveFirst = resolve }))
      .mockResolvedValueOnce({ jobs: [{ id: 2 }], directorErrors: [] })
      .mockResolvedValueOnce({ jobs: [{ id: 3 }], directorErrors: [] })
    const first = cache.load('filters-a', fetch)
    const second = cache.load('filters-a', fetch)
    expect(fetch).toHaveBeenCalledTimes(1)
    resolveFirst({ jobs: [{ id: 1 }], directorErrors: [] })
    await expect(first).resolves.toEqual(await second)
    await cache.load('filters-a', fetch)
    expect(fetch).toHaveBeenCalledTimes(1)
    await cache.load('filters-b', fetch)
    cache.invalidate()
    await cache.load('filters-b', fetch)
    expect(fetch).toHaveBeenCalledTimes(3)
  })

  it('does not cache failed or superseded snapshots', async () => {
    const cache = createJobsSnapshotCache()
    let resolveOld
    const old = cache.load('old', () => new Promise(resolve => { resolveOld = resolve }))
    const fetch = vi.fn().mockResolvedValue({ jobs: [{ id: 2 }], directorErrors: [] })
    await cache.load('new', fetch)
    resolveOld({ jobs: [{ id: 1 }], directorErrors: [] })
    await old
    await cache.load('new', fetch)
    expect(fetch).toHaveBeenCalledTimes(1)
    cache.invalidate()
    const partial = vi.fn().mockResolvedValue({ jobs: [], directorErrors: [{ director: 'A' }] })
    await cache.load('new', partial)
    await cache.load('new', partial)
    expect(partial).toHaveBeenCalledTimes(2)
  })

  it('counts only visible jobs for a 24-hour dashboard drilldown', async () => {
    const loading = fetchAggregatedJobsPage(
      { username: 'admin', password: 'secret' },
      ['prod-a'],
      { page: 1, rowsPerPage: 1, sortBy: 'id', descending: true },
      'E', '', '', '', '', '', '1',
    )
    const socket = FakeWebSocket.instances[0]
    socket.open()
    socket.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    await vi.waitFor(() => expect(socket.sent).toHaveLength(3))
    const requests = socket.sent.slice(1).map(payload => JSON.parse(payload))
    const request = requests.find(entry => entry.command === 'llist jobs jobstatus=E days=1')
    const statusRequest = requests.find(entry => entry.command === 'status director')
    expect(request).toBeDefined()
    expect(statusRequest).toBeDefined()
    socket.onmessage?.({ data: JSON.stringify({
      type: 'response', id: request.id,
      data: { jobs: [{ jobid: '1', jobstatus: 'E' }, { jobid: '2', jobstatus: 'E' }] },
    }) })
    socket.onmessage?.({ data: JSON.stringify({
      type: 'response', id: statusRequest.id,
      data: { running: [{ jobid: '2', status: 'is waiting for a mount request' }] },
    }) })
    await expect(loading).resolves.toMatchObject({
      jobs: [{ id: 2, director: 'prod-a', runtimeStatus: 'is waiting for a mount request' }],
      totalJobs: 2,
      directorErrors: [],
    })
  })

  it('keeps 24-hour jobs and reports a runtime status failure', async () => {
    const loading = fetchAggregatedJobsPage(
      { username: 'admin', password: 'secret' }, ['prod-a'],
      { page: 1, rowsPerPage: 25 }, '', '', '', '', '', '', '1',
    )
    const socket = FakeWebSocket.instances[0]
    socket.open()
    socket.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    await vi.waitFor(() => expect(socket.sent).toHaveLength(3))
    const requests = socket.sent.slice(1).map(payload => JSON.parse(payload))
    const jobsRequest = requests.find(entry => entry.command === 'llist jobs days=1')
    const statusRequest = requests.find(entry => entry.command === 'status director')
    socket.onmessage?.({ data: JSON.stringify({
      type: 'response', id: jobsRequest.id, data: { jobs: [{ jobid: '1', jobstatus: 'T' }] },
    }) })
    socket.onmessage?.({ data: JSON.stringify({
      type: 'error', id: statusRequest.id, message: 'status denied',
    }) })
    await expect(loading).resolves.toMatchObject({
      jobs: [{ id: 1 }],
      totalJobs: 1,
      directorErrors: [{ director: 'prod-a', message: expect.stringContaining('status') }],
    })
  })

  it('sorts jobs by the selected pagination column', () => {
    expect(sortJobsByPagination([
      { id: 11, name: 'zeta', bytes: 25, duration: '00:00:05', status: 'T' },
      { id: 9, name: 'alpha', bytes: 10, duration: '00:00:05', status: 'E' },
      { id: 10, name: 'beta', bytes: 40, duration: '00:00:10', status: 'T' },
    ], { sortBy: 'name', descending: false }).map(job => job.name)).toEqual([
      'alpha',
      'beta',
      'zeta',
    ])

    expect(sortJobsByPagination([
      { id: 11, name: 'zeta', bytes: 25, duration: '00:00:05', status: 'T' },
      { id: 9, name: 'alpha', bytes: 10, duration: '00:00:05', status: 'E' },
      { id: 10, name: 'beta', bytes: 40, duration: '00:00:10', status: 'T' },
    ], { sortBy: 'speed', descending: true }).map(job => job.id)).toEqual([
      11,
      10,
      9,
    ])

    expect(usesDefaultJobsSorting({ sortBy: 'id', descending: true })).toBe(true)
    expect(usesDefaultJobsSorting({ sortBy: 'name', descending: false })).toBe(false)
  })

  it('merges and paginates jobs across multiple directors', async () => {
    const loading = fetchAggregatedJobsPage(
      {
        username: 'admin',
        password: 'secret',
      },
      ['prod-a', 'prod-b'],
      { page: 1, rowsPerPage: 2 },
      'T',
      'F',
      'B',
      'CommonJob',
      'common-fd'
    )

    const socketA = FakeWebSocket.instances[0]
    const socketB = FakeWebSocket.instances[1]
    socketA.open()
    socketB.open()

    expect(JSON.parse(socketA.sent[0])).toEqual({
      type: 'session',
      mode: 'json',
      director: 'prod-a',
    })
    expect(JSON.parse(socketB.sent[0])).toEqual({
      type: 'session',
      mode: 'json',
      director: 'prod-b',
    })

    socketA.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    socketB.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    await vi.waitFor(() => {
      expect(socketA.sent).toHaveLength(4)
      expect(socketB.sent).toHaveLength(4)
    })

    const socketCommands = (socket) => new Map(
      socket.sent.slice(1).map((payload) => {
        const command = JSON.parse(payload)
        return [command.command, command.id]
      })
    )

    const commandsA = socketCommands(socketA)
    const commandsB = socketCommands(socketB)

    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsA.get('list jobs count jobstatus=T joblevel=F jobtype=B job="CommonJob" client="common-fd"'),
        data: { jobs: [{ count: '2' }] },
      }),
    })

    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsB.get('list jobs count jobstatus=T joblevel=F jobtype=B job="CommonJob" client="common-fd"'),
        data: { jobs: [{ count: '2' }] },
      }),
    })
    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsA.get('status director'),
        data: {
          running: [
            { jobid: '10', status: 'is waiting for a mount request' },
          ],
        },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsB.get('status director'),
        data: {
          running: [],
        },
      }),
    })
    const jobsCommandsA = socketCommands(socketA)
    const jobsCommandsB = socketCommands(socketB)

    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsA.get('llist jobs reverse limit=2 offset=0 jobstatus=T joblevel=F jobtype=B job="CommonJob" client="common-fd"'),
        data: {
          jobs: [
            { jobid: '10', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '2026-04-29 10:00:00' },
            { jobid: '9', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '2026-04-29 08:00:00' },
          ],
        },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsB.get('llist jobs reverse limit=2 offset=0 jobstatus=T joblevel=F jobtype=B job="CommonJob" client="common-fd"'),
        data: {
          jobs: [
            { jobid: '11', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '2026-04-29 11:00:00' },
            { jobid: '8', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '2026-04-29 07:00:00' },
          ],
        },
      }),
    })

    await expect(loading).resolves.toEqual({
      jobs: [
        expect.objectContaining({ scopeKey: 'prod-b:11', director: 'prod-b', id: 11 }),
        expect.objectContaining({
          scopeKey: 'prod-a:10',
          director: 'prod-a',
          id: 10,
          runtimeStatus: 'is waiting for a mount request',
        }),
      ],
      totalJobs: 4,
      directorErrors: [],
    })
  })

  it('merges multi-status jobs across multiple directors', async () => {
    const loading = fetchAggregatedJobsPage(
      {
        username: 'admin',
        password: 'secret',
      },
      ['prod-a', 'prod-b'],
      { page: 1, rowsPerPage: 3 },
      ['f', 'E']
    )

    const socketA = FakeWebSocket.instances[0]
    const socketB = FakeWebSocket.instances[1]
    socketA.open()
    socketB.open()
    socketA.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    socketB.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    await vi.waitFor(() => {
      expect(socketA.sent).toHaveLength(6)
      expect(socketB.sent).toHaveLength(6)
    })

    const socketCommands = (socket) => new Map(
      socket.sent.slice(1).map((payload) => {
        const command = JSON.parse(payload)
        return [command.command, command.id]
      })
    )

    const commandsA = socketCommands(socketA)
    const commandsB = socketCommands(socketB)

    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsA.get('list jobs count jobstatus=f'),
        data: { jobs: [{ count: '1' }] },
      }),
    })
    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsA.get('list jobs count jobstatus=E'),
        data: { jobs: [{ count: '1' }] },
      }),
    })

    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsB.get('list jobs count jobstatus=f'),
        data: { jobs: [{ count: '1' }] },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsB.get('list jobs count jobstatus=E'),
        data: { jobs: [{ count: '1' }] },
      }),
    })
    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsA.get('status director'),
        data: {
          running: [],
        },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsB.get('status director'),
        data: {
          running: [],
        },
      }),
    })
    const jobsCommandsA = socketCommands(socketA)
    const jobsCommandsB = socketCommands(socketB)

    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsA.get('llist jobs reverse limit=3 offset=0 jobstatus=f'),
        data: {
          jobs: [
            { jobid: '31', name: 'failed-a', clientname: 'fd-a', jobstatus: 'f', starttime: '2026-04-29 10:00:00' },
          ],
        },
      }),
    })
    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsA.get('llist jobs reverse limit=3 offset=0 jobstatus=E'),
        data: {
          jobs: [
            { jobid: '30', name: 'error-a', clientname: 'fd-a', jobstatus: 'E', starttime: '2026-04-29 09:00:00' },
          ],
        },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsB.get('llist jobs reverse limit=3 offset=0 jobstatus=f'),
        data: {
          jobs: [
            { jobid: '41', name: 'failed-b', clientname: 'fd-b', jobstatus: 'f', starttime: '2026-04-29 12:00:00' },
          ],
        },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsB.get('llist jobs reverse limit=3 offset=0 jobstatus=E'),
        data: {
          jobs: [
            { jobid: '40', name: 'error-b', clientname: 'fd-b', jobstatus: 'E', starttime: '2026-04-29 11:00:00' },
          ],
        },
      }),
    })

    await expect(loading).resolves.toEqual({
      jobs: [
        expect.objectContaining({ scopeKey: 'prod-b:41', director: 'prod-b', id: 41, status: 'f' }),
        expect.objectContaining({ scopeKey: 'prod-b:40', director: 'prod-b', id: 40, status: 'E' }),
        expect.objectContaining({ scopeKey: 'prod-a:31', director: 'prod-a', id: 31, status: 'f' }),
      ],
      totalJobs: 4,
      directorErrors: [],
    })
  })

  it('searches across the full dataset and keeps all rows for the All option', async () => {
    const loading = fetchAggregatedJobsPage(
      {
        username: 'admin',
        password: 'secret',
      },
      ['prod-a'],
      { page: 1, rowsPerPage: 0 },
      '',
      '',
      '',
      '',
      '',
      'fd-2'
    )

    const socket = FakeWebSocket.instances[0]
    socket.open()
    socket.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    await vi.waitFor(() => {
      expect(socket.sent).toHaveLength(3)
    })

    const commands = new Map(
      socket.sent.slice(1).map((payload) => {
        const command = JSON.parse(payload)
        return [command.command, command.id]
      })
    )

    socket.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commands.get('list jobs count'),
        data: { jobs: [{ count: '3' }] },
      }),
    })
    socket.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commands.get('status director'),
        data: {
          running: [],
        },
      }),
    })
    await vi.waitFor(() => {
      expect(socket.sent).toHaveLength(4)
    })

    const jobsCommand = JSON.parse(socket.sent[3])
    expect(jobsCommand.command).toBe('llist jobs reverse limit=3 offset=0')

    socket.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommand.id,
        data: {
          jobs: [
            { jobid: '11', name: 'backup-a', clientname: 'fd-1', jobstatus: 'T', starttime: '2026-04-29 11:00:00' },
            { jobid: '10', name: 'backup-b', clientname: 'fd-2', jobstatus: 'T', starttime: '2026-04-29 10:00:00' },
            { jobid: '9', name: 'archive', clientname: 'fd-2', jobstatus: 'T', starttime: '2026-04-29 09:00:00' },
          ],
        },
      }),
    })

    await expect(loading).resolves.toEqual({
      jobs: [
        expect.objectContaining({ scopeKey: 'prod-a:10', director: 'prod-a', id: 10, client: 'fd-2' }),
        expect.objectContaining({ scopeKey: 'prod-a:9', director: 'prod-a', id: 9, client: 'fd-2' }),
      ],
      totalJobs: 2,
      directorErrors: [],
    })
  })

})
