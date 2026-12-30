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

    expect(usesDefaultJobsSorting({ sortBy: 'starttime', descending: true })).toBe(true)
    expect(usesDefaultJobsSorting({ sortBy: 'id', descending: true })).toBe(false)
    expect(usesDefaultJobsSorting({ sortBy: 'name', descending: false })).toBe(false)
  })

  it('orders jobs by start time', () => {
    expect(sortJobsByPagination([
      {
        id: 31227,
        director: 'director-a',
        starttime: '2026-12-01 09:09:08',
        status: 'f',
      },
      {
        id: 31226,
        director: 'director-b',
        starttime: '2026-12-02 09:09:08',
        status: 'T',
      },
    ], { sortBy: 'starttime', descending: true }).map(job => job.id)).toEqual([
      31226,
      31227,
    ])
  })

  it('uses the end time of a failed job that never started', () => {
    expect(usesDefaultJobsSorting({})).toBe(true)
    expect(sortJobsByPagination([
      {
        id: 13088,
        director: 'director-a',
        status: 'f',
        starttime: '',
        endtime: '2026-11-03 11:39:03',
      },
      {
        id: 13087,
        director: 'director-b',
        status: 'T',
        starttime: '2026-12-01 09:09:08',
        endtime: '2026-12-01 09:12:00',
      },
      {
        id: 13086,
        director: 'director-c',
        status: 'f',
        starttime: '',
        endtime: '',
        schedtime: '2026-11-02 11:39:03',
      },
    ], {}).map(job => job.id)).toEqual([
      13087,
      13088,
      13086,
    ])
  })

  it('places jobs without any timestamp after dated jobs', () => {
    expect(sortJobsByPagination([
      {
        id: 13088,
        director: 'director-a',
        status: 'f',
        starttime: '',
        endtime: '',
        schedtime: '',
      },
      {
        id: 13087,
        director: 'director-b',
        status: 'T',
        starttime: '2026-12-01 09:09:08',
      },
    ], {}).map(job => job.id)).toEqual([
      13087,
      13088,
    ])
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
            { jobid: '13088', status: 'is waiting for a mount request' },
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
            { jobid: '13088', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '', endtime: '2026-04-29 10:00:00' },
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
            { jobid: '13087', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '2026-04-29 11:00:00' },
            { jobid: '8', name: 'CommonJob', clientname: 'common-fd', jobstatus: 'T', starttime: '2026-04-29 07:00:00' },
          ],
        },
      }),
    })

    await expect(loading).resolves.toEqual({
      jobs: [
        expect.objectContaining({ scopeKey: 'prod-b:13087', director: 'prod-b', id: 13087 }),
        expect.objectContaining({
          scopeKey: 'prod-a:13088',
          director: 'prod-a',
          id: 13088,
          runtimeStatus: 'is waiting for a mount request',
        }),
      ],
      totalJobs: 4,
      directorErrors: [],
    })
  })

  it('queries combined statuses and sorts complete results across directors', async () => {
    const loading = fetchAggregatedJobsPage(
      {
        username: 'admin',
        password: 'secret',
      },
      ['prod-a', 'prod-b'],
      { page: 2, rowsPerPage: 2 },
      ['f', 'E', 'e']
    )

    const socketA = FakeWebSocket.instances[0]
    const socketB = FakeWebSocket.instances[1]
    socketA.open()
    socketB.open()
    socketA.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    socketB.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    await vi.waitFor(() => {
      expect(socketA.sent).toHaveLength(3)
      expect(socketB.sent).toHaveLength(3)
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
        id: commandsA.get('list jobs count jobstatus=f,E,e'),
        data: { jobs: [{ count: '3' }] },
      }),
    })

    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: commandsB.get('list jobs count jobstatus=f,E,e'),
        data: { jobs: [{ count: '3' }] },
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
    await vi.waitFor(() => {
      expect(socketA.sent).toHaveLength(4)
      expect(socketB.sent).toHaveLength(4)
    })
    const jobsCommandsA = socketCommands(socketA)
    const jobsCommandsB = socketCommands(socketB)

    socketA.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsA.get('llist jobs reverse limit=3 offset=0 jobstatus=f,E,e'),
        data: {
          jobs: [
            { jobid: '31', name: 'failed-a', clientname: 'fd-a', jobstatus: 'f', starttime: '2026-04-29 10:00:00' },
            { jobid: '30', name: 'error-a', clientname: 'fd-a', jobstatus: 'E', starttime: '2026-04-29 09:00:00' },
            { jobid: '32', name: 'nonfatal-a', clientname: 'fd-a', jobstatus: 'e', starttime: '', endtime: '2026-04-29 14:00:00' },
          ],
        },
      }),
    })
    socketB.onmessage?.({
      data: JSON.stringify({
        type: 'response',
        id: jobsCommandsB.get('llist jobs reverse limit=3 offset=0 jobstatus=f,E,e'),
        data: {
          jobs: [
            { jobid: '41', name: 'failed-b', clientname: 'fd-b', jobstatus: 'f', starttime: '2026-04-29 12:00:00' },
            { jobid: '40', name: 'error-b', clientname: 'fd-b', jobstatus: 'E', starttime: '2026-04-29 11:00:00' },
            { jobid: '42', name: 'nonfatal-b', clientname: 'fd-b', jobstatus: 'e', starttime: '2026-04-29 13:00:00' },
          ],
        },
      }),
    })

    await expect(loading).resolves.toEqual({
      jobs: [
        expect.objectContaining({ scopeKey: 'prod-b:41', director: 'prod-b', id: 41, status: 'f' }),
        expect.objectContaining({ scopeKey: 'prod-b:40', director: 'prod-b', id: 40, status: 'E' }),
      ],
      totalJobs: 6,
      directorErrors: [],
    })
  })

  it('excludes a director when its count fails even if its list succeeds', async () => {
    const loading = fetchAggregatedJobsPage(
      { username: 'admin', password: 'secret' },
      ['prod-a', 'prod-b'],
      { page: 1, rowsPerPage: 2 },
      'T'
    )
    const [socketA, socketB] = FakeWebSocket.instances
    for (const socket of [socketA, socketB]) {
      socket.open()
      socket.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    }
    await vi.waitFor(() => {
      expect(socketA.sent).toHaveLength(4)
      expect(socketB.sent).toHaveLength(4)
    })

    for (const [socket, fails] of [[socketA, true], [socketB, false]]) {
      const commands = new Map(socket.sent.slice(1).map((payload) => {
        const command = JSON.parse(payload)
        return [command.command, command.id]
      }))
      socket.onmessage?.({ data: JSON.stringify({
        type: 'response',
        id: commands.get('llist jobs reverse limit=2 offset=0 jobstatus=T'),
        data: { jobs: [{ jobid: fails ? '10' : '20', jobstatus: 'T' }] },
      }) })
      socket.onmessage?.({ data: JSON.stringify({
        type: fails ? 'error' : 'response',
        id: commands.get('list jobs count jobstatus=T'),
        message: 'Count failed',
        data: { jobs: [{ count: '1' }] },
      }) })
      socket.onmessage?.({ data: JSON.stringify({
        type: 'response',
        id: commands.get('status director'),
        data: { running: [] },
      }) })
    }

    await expect(loading).resolves.toEqual({
      jobs: [expect.objectContaining({ scopeKey: 'prod-b:20' })],
      totalJobs: 1,
      directorErrors: [{ director: 'prod-a', message: 'Count failed' }],
    })
  })

  it('searches and sorts combined statuses while reporting a failed director', async () => {
    const loading = fetchAggregatedJobsPage(
      { username: 'admin', password: 'secret' },
      ['prod-a', 'prod-b'],
      { page: 1, rowsPerPage: 1, sortBy: 'name', descending: false },
      ['E', 'e', 'f', 'T'],
      '', '', '', '', 'needle'
    )
    const [socketA, socketB] = FakeWebSocket.instances
    for (const socket of [socketA, socketB]) {
      socket.open()
      socket.onmessage?.({ data: JSON.stringify({ type: 'auth_ok' }) })
    }
    await vi.waitFor(() => {
      expect(socketA.sent).toHaveLength(3)
      expect(socketB.sent).toHaveLength(3)
    })
    const commands = (socket) => new Map(socket.sent.slice(1).map((payload) => {
      const command = JSON.parse(payload)
      return [command.command, command.id]
    }))
    const countCommand = 'list jobs count jobstatus=E,e,f,T'
    for (const [socket, fails] of [[socketA, false], [socketB, true]]) {
      const ids = commands(socket)
      socket.onmessage?.({ data: JSON.stringify({
        type: fails ? 'error' : 'response',
        id: ids.get(countCommand),
        message: 'Count failed',
        data: { jobs: [{ count: '3' }] },
      }) })
      socket.onmessage?.({ data: JSON.stringify({
        type: 'response',
        id: ids.get('status director'),
        data: { running: [] },
      }) })
    }
    await vi.waitFor(() => expect(socketA.sent).toHaveLength(4))
    expect(socketB.sent).toHaveLength(3)
    const listCommand = 'llist jobs reverse limit=3 offset=0 jobstatus=E,e,f,T'
    socketA.onmessage?.({ data: JSON.stringify({
      type: 'response',
      id: commands(socketA).get(listCommand),
      data: { jobs: [
        { jobid: '1', name: 'needle-z', jobstatus: 'f' },
        { jobid: '2', name: 'other', jobstatus: 'T' },
        { jobid: '3', name: 'needle-a', jobstatus: 'E' },
      ] },
    }) })
    await expect(loading).resolves.toEqual({
      jobs: [expect.objectContaining({ scopeKey: 'prod-a:3', name: 'needle-a' })],
      totalJobs: 2,
      directorErrors: [{ director: 'prod-b', message: 'Count failed' }],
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
