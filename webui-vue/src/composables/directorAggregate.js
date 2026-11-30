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

import {
  directorCollection,
  normaliseJob,
  normalisePool,
  normaliseVolume,
} from './useDirectorFetch.js'
import {
  createDirectorCommandSession,
  DIRECTOR_COMMAND_AUTH_TIMEOUT_MS,
  DIRECTOR_COMMAND_TIMEOUT_MS,
  DIRECTOR_WS_URL,
} from '../utils/directorCommandSocket.js'
import { useAuthStore } from '../stores/auth.js'
import { SESSION_AUTH_PASSWORD } from '../utils/sessionApi.js'
import { parseDirectorDate } from '../utils/locales.js'

const JOBS_PAST_24H_STATUSES = ['R', 'C', 'T', 'W', 'f', 'E']

export async function createDirectorCommandClient(credentials, options = {}) {
  const auth = useAuthStore()
  if (
    credentials?.password === SESSION_AUTH_PASSWORD
    && !auth.hasDirectorSession(credentials.director)
  ) {
    throw new Error(`Please log in to director "${credentials.director}" first.`)
  }

  const session = await createDirectorCommandSession(credentials, {
    wsUrl: options.wsUrl ?? DIRECTOR_WS_URL,
    authTimeoutMs: options.authTimeoutMs ?? DIRECTOR_COMMAND_AUTH_TIMEOUT_MS,
    commandTimeoutMs: options.commandTimeoutMs ?? DIRECTOR_COMMAND_TIMEOUT_MS,
    mode: options.mode ?? 'json',
  })

  return {
    director: credentials.director,
    transport: session.transport,
    call: session.call,
    disconnect: session.close,
  }
}

function decorateJobs(entries, director) {
  return directorCollection(entries).map(entry => {
    const job = normaliseJob(entry)
    return { ...job, director, scopeKey: `${director}:${job.id}` }
  })
}

function numberValue(value) {
  const number = Number(value ?? 0)
  return Number.isFinite(number) ? number : 0
}

function emptyJobsPast24hStatusCounts() {
  return Object.fromEntries(
    JOBS_PAST_24H_STATUSES.map(status => [status, 0])
  )
}

function booleanValue(value, fallback = false) {
  if (typeof value === 'boolean') return value
  if (typeof value === 'number') return value !== 0
  if (typeof value === 'string') {
    const normalized = value.trim().toLowerCase()
    if (['1', 'true', 'yes', 'on'].includes(normalized)) return true
    if (['0', 'false', 'no', 'off'].includes(normalized)) return false
  }
  return fallback
}

function optionalNumberValue(value) {
  if (value == null || value === '') {
    return undefined
  }

  const number = Number(value)
  return Number.isFinite(number) ? number : undefined
}

function sortJobsByStartTime(jobs) {
  return [...jobs].sort((left, right) => {
    const startCompare = String(right.starttime ?? '').localeCompare(String(left.starttime ?? ''))
    if (startCompare !== 0) {
      return startCompare
    }

    const directorCompare = String(left.director ?? '').localeCompare(String(right.director ?? ''))
    if (directorCompare !== 0) {
      return directorCompare
    }

    return numberValue(right.id) - numberValue(left.id)
  })
}

function sortScheduledJobs(jobs) {
  return [...jobs].sort((left, right) => {
    const leftDate = parseDirectorDate(left.scheduled)?.getTime() ?? Number.POSITIVE_INFINITY
    const rightDate = parseDirectorDate(right.scheduled)?.getTime() ?? Number.POSITIVE_INFINITY
    const timeCompare = leftDate - rightDate
    if (timeCompare !== 0) {
      return timeCompare
    }

    const directorCompare = String(left.director ?? '').localeCompare(String(right.director ?? ''))
    if (directorCompare !== 0) {
      return directorCompare
    }

    return String(left.name ?? '').localeCompare(String(right.name ?? ''))
  })
}

function decorateScheduledJobs(entries, director) {
  return directorCollection(entries).map((entry, index) => ({
    ...entry,
    priority: optionalNumberValue(entry.priority),
    director,
    scopeKey: `${director}:scheduled:${entry.jobid ?? entry.name ?? index}:${entry.scheduled ?? index}`,
  }))
}

function decorateRuntimeJobs(entries, director) {
  return directorCollection(entries).map((entry, index) => {
    const id = optionalNumberValue(entry.jobid ?? entry.id)

    return {
      id,
      name: entry.name ?? undefined,
      client: entry.client ?? entry.clientname ?? undefined,
      type: entry.jobtype ?? entry.type ?? undefined,
      level: entry.joblevel ?? entry.level ?? undefined,
      starttime: entry.start_time ?? entry.starttime ?? undefined,
      duration: entry.duration ?? undefined,
      files: optionalNumberValue(entry.files ?? entry.jobfiles),
      bytes: optionalNumberValue(entry.bytes ?? entry.jobbytes),
      errors: optionalNumberValue(entry.errors ?? entry.joberrors),
      runtimeStatus: entry.status ?? entry.jobstatus ?? undefined,
      director,
      scopeKey: `${director}:${id ?? entry.name ?? index}`,
    }
  })
}

function withRuntimeJobState(job, runtimeJob) {
  if (!runtimeJob) {
    return job
  }

  return {
    ...job,
    name: runtimeJob.name ?? job.name,
    client: runtimeJob.client ?? job.client,
    type: runtimeJob.type ?? job.type,
    level: runtimeJob.level ?? job.level,
    starttime: runtimeJob.starttime ?? job.starttime,
    duration: runtimeJob.duration ?? job.duration,
    files: runtimeJob.files ?? job.files,
    bytes: runtimeJob.bytes ?? job.bytes,
    errors: runtimeJob.errors ?? job.errors,
    runtimeStatus: runtimeJob.runtimeStatus ?? job.runtimeStatus,
  }
}

function runtimeJobsById(runtimeJobs) {
  return new Map(
    runtimeJobs
      .filter(job => job.id != null)
      .map(job => [job.id, job])
  )
}

function overlayRuntimeStatus(jobs, runtimeJobs) {
  const runtimeById = runtimeJobsById(runtimeJobs)
  return sortJobsByStartTime(
    jobs.map(job => withRuntimeJobState(job, runtimeById.get(job.id)))
  )
}

function stripDefaultSchemaPrefix(name) {
  const value = String(name ?? '')
  return value.startsWith('public.') ? value.slice('public.'.length) : value
}

function normalizeCatalogStatus(statusResult, director) {
  const payload = statusResult?.catalog_status ?? statusResult ?? {}
  const catalog = payload.catalog ?? {}
  const tableEntries = Array.isArray(payload.tables) ? payload.tables : []
  const errors = Array.isArray(payload.errors)
    ? payload.errors
      .map(error => (typeof error?.message === 'string' ? error.message : String(error ?? '')))
      .filter(Boolean)
    : []

  return {
    director,
    status: payload.status ?? 'unavailable',
    checkedAt: payload.checked_at ?? '',
    catalog: {
      engine: catalog.engine ?? '',
      name: catalog.name ?? '',
      totalBytes: numberValue(catalog.total_bytes),
      totalBytesAvailable: booleanValue(catalog.total_bytes_available),
    },
    tablesAvailable: booleanValue(payload.tables_available, tableEntries.length > 0),
    tables: tableEntries.map((entry, index) => ({
      name: stripDefaultSchemaPrefix(entry?.name),
      bytes: numberValue(entry?.bytes),
      rows: numberValue(entry?.rows),
      scopeKey: `${director}:table:${entry?.name ?? index}`,
    })),
    message: payload.message ?? '',
    errors,
  }
}

function severityRank(status) {
  switch (String(status ?? '').toLowerCase()) {
    case 'ok': return 1
    case 'warning': return 2
    case 'error': return 3
    case 'unavailable':
    default:
      return 0
  }
}

function severityFromRank(rank) {
  switch (rank) {
    case 3: return 'error'
    case 2: return 'warning'
    case 1: return 'ok'
    default: return 'unavailable'
  }
}

function aggregateCatalogStatusSummary(catalogStatuses) {
  const statuses = Array.isArray(catalogStatuses) ? catalogStatuses : []
  if (!statuses.length) {
    return {
      status: 'unavailable',
      checkedAt: '',
      totalBytes: 0,
      totalBytesAvailableDirectors: 0,
      directors: 0,
      availableDirectors: 0,
      unavailableDirectors: 0,
      warningDirectors: 0,
      errorDirectors: 0,
    }
  }

  const highestSeverity = statuses.reduce(
    (highest, entry) => Math.max(highest, severityRank(entry.status)),
    0
  )
  const unavailableDirectors = statuses.filter(entry => entry.status === 'unavailable').length
  const summaryRank = unavailableDirectors > 0 && highestSeverity === 1 ? 2 : highestSeverity

  return {
    status: severityFromRank(summaryRank),
    checkedAt: statuses
      .map(entry => entry.checkedAt ?? '')
      .sort((a, b) => String(b).localeCompare(String(a)))[0] ?? '',
    totalBytes: statuses.reduce(
      (sum, entry) => sum + (entry.catalog?.totalBytesAvailable ? numberValue(entry.catalog.totalBytes) : 0),
      0
    ),
    totalBytesAvailableDirectors: statuses.filter(entry => entry.catalog?.totalBytesAvailable).length,
    directors: statuses.length,
    availableDirectors: statuses.filter(entry => entry.status !== 'unavailable').length,
    unavailableDirectors,
    warningDirectors: statuses.filter(entry => entry.status === 'warning').length,
    errorDirectors: statuses.filter(entry => entry.status === 'error').length,
  }
}

export async function fetchDirectorDashboardSnapshot(credentials, options = {}) {
  const client = await createDirectorCommandClient(credentials, options)

  try {
    const includePools = options.includePools !== false

    const jobCalls = [
      client.call('llist jobs days=1'),
      client.call('llist jobs last current enabled'),
      client.call('list jobtotals'),
      client.call('list clients'),
      client.call('list storages'),
      client.call('status director'),
      client.call('status catalog'),
    ]

    // Pool + volume data is expensive and changes infrequently.
    // Only fetch when the caller requests it (slow refresh cycle).
    const poolCalls = includePools
      ? [client.call('llist pools'), client.call('llist volumes')]
      : []

    const results = await Promise.allSettled([...jobCalls, ...poolCalls])
    const [
      past24hResult,
      recentResult,
      totalsResult,
      clientsResult,
      storagesResult,
      directorStatusResult,
      catalogStatusResult,
      ...poolResults
    ] = results

    const runningJobs = directorStatusResult.status === 'fulfilled'
      ? sortJobsByStartTime(decorateRuntimeJobs(directorStatusResult.value?.running, credentials.director))
      : []
    const scheduledJobs = directorStatusResult.status === 'fulfilled'
      ? sortScheduledJobs(decorateScheduledJobs(directorStatusResult.value?.scheduled, credentials.director))
      : []
    const errors = [
      ['llist jobs days=1', past24hResult],
      ['llist jobs last current enabled', recentResult],
      ['list jobtotals', totalsResult],
      ['list clients', clientsResult],
      ['list storages', storagesResult],
      ['status director', directorStatusResult],
      ...(includePools ? [['llist pools', poolResults[0]], ['llist volumes', poolResults[1]]] : []),
    ].flatMap(([command, result]) => result.status === 'rejected'
      ? [{ director: credentials.director, message: `${command}: ${result.reason?.message ?? String(result.reason)}` }]
      : [])
    const jobsPast24hStatusCounts = emptyJobsPast24hStatusCounts()
    const jobsPast24h = past24hResult.status === 'fulfilled'
      ? decorateJobs(past24hResult.value?.jobs, credentials.director)
      : []
    for (const job of jobsPast24h) {
      const status = job.status
      if (Object.hasOwn(jobsPast24hStatusCounts, status)) jobsPast24hStatusCounts[status] += 1
    }

    const poolsResult  = includePools ? poolResults[0] : null
    const volumesResult = includePools ? poolResults[1] : null

    const volumes = volumesResult?.status === 'fulfilled'
      ? (Array.isArray(volumesResult.value?.volumes)
          ? volumesResult.value.volumes
          : Object.values(volumesResult.value?.volumes ?? {}).flat()
        ).map(v => normaliseVolume(v))
      : []

    const bytesByPool = Object.create(null)
    const volumesByPool = Object.create(null)
    for (const v of volumes) {
      const key = v.pool ?? ''
      bytesByPool[key] = (bytesByPool[key] ?? 0) + (Number(v.volbytes) || 0)
      volumesByPool[key] = (volumesByPool[key] ?? 0) + 1
    }

    const pools = poolsResult?.status === 'fulfilled'
      ? directorCollection(poolsResult.value?.pools).map(entry => {
          const pool = normalisePool(entry)
          return {
            ...pool,
            director: credentials.director,
            totalbytes: bytesByPool[pool.name ?? ''] ?? 0,
            totalvolumes: volumesByPool[pool.name ?? ''] ?? 0,
          }
        })
      : []

    return {
      director: credentials.director,
      transport: client.transport,
      errors,
      jobsPast24hStatusCounts,
      jobsPast24h,
      runningJobs,
      recentJobs: recentResult.status === 'fulfilled'
        ? overlayRuntimeStatus(decorateJobs(recentResult.value?.jobs, credentials.director), runningJobs)
        : [],
      scheduledJobs,
      pools,
      catalogStatus: catalogStatusResult.status === 'fulfilled'
        ? normalizeCatalogStatus(catalogStatusResult.value, credentials.director)
        : normalizeCatalogStatus({
          status: 'unavailable',
          message: 'Catalog status unavailable.',
          errors: [catalogStatusResult.reason?.message ?? 'Catalog status unavailable.'],
        }, credentials.director),
      jobTotals: totalsResult.status === 'fulfilled'
        ? {
          jobs: numberValue(totalsResult.value?.jobtotals?.jobs),
          files: numberValue(totalsResult.value?.jobtotals?.files),
          bytes: numberValue(totalsResult.value?.jobtotals?.bytes),
        }
        : {
          jobs: 0,
          files: 0,
          bytes: 0,
        },
      clientCount: clientsResult.status === 'fulfilled'
        ? directorCollection(clientsResult.value?.clients).length
        : 0,
      storageCount: storagesResult.status === 'fulfilled'
        ? directorCollection(storagesResult.value?.storages).length
        : 0,
    }
  } finally {
    client.disconnect()
  }
}

export function aggregateDirectorDashboardSnapshots(snapshots) {
  const aggregate = snapshots.reduce((combined, snapshot) => ({
    jobsPast24hStatusCounts: Object.fromEntries(
      JOBS_PAST_24H_STATUSES.map(status => [
        status,
        numberValue(combined.jobsPast24hStatusCounts?.[status])
          + numberValue(snapshot.jobsPast24hStatusCounts?.[status]),
      ])
    ),
    runningJobs: sortJobsByStartTime([
      ...combined.runningJobs,
      ...(snapshot.runningJobs ?? []),
    ]),
    jobsPast24h: sortJobsByStartTime([
      ...(combined.jobsPast24h ?? []),
      ...(snapshot.jobsPast24h ?? []),
    ]),
    recentJobs: sortJobsByStartTime([
      ...(combined.recentJobs ?? []),
      ...(snapshot.recentJobs ?? []),
    ]),
    scheduledJobs: sortScheduledJobs([
      ...(combined.scheduledJobs ?? []),
      ...(snapshot.scheduledJobs ?? []),
    ]),
    pools: [
      ...combined.pools,
      ...(snapshot.pools ?? []),
    ].sort((a, b) => String(a.name ?? '').localeCompare(String(b.name ?? ''))),
    catalogStatuses: [
      ...combined.catalogStatuses,
      ...(Array.isArray(snapshot.catalogStatuses)
        ? snapshot.catalogStatuses
        : (snapshot.catalogStatus ? [snapshot.catalogStatus] : [])),
    ],
    clientCount: combined.clientCount + numberValue(snapshot.clientCount),
    storageCount: combined.storageCount + numberValue(snapshot.storageCount),
    jobTotals: {
      jobs: combined.jobTotals.jobs + numberValue(snapshot.jobTotals?.jobs),
      files: combined.jobTotals.files + numberValue(snapshot.jobTotals?.files),
      bytes: combined.jobTotals.bytes + numberValue(snapshot.jobTotals?.bytes),
    },
  }), {
    jobsPast24hStatusCounts: emptyJobsPast24hStatusCounts(),
    runningJobs: [],
    jobsPast24h: [],
    recentJobs: [],
    scheduledJobs: [],
    pools: [],
    catalogStatuses: [],
    clientCount: 0,
    storageCount: 0,
    jobTotals: {
      jobs: 0,
      files: 0,
      bytes: 0,
    },
  })

  const catalogStatuses = [...aggregate.catalogStatuses]
    .sort((left, right) => String(left.director ?? '').localeCompare(String(right.director ?? '')))
  return {
    ...aggregate,
    catalogStatuses,
    catalogStatusSummary: aggregateCatalogStatusSummary(catalogStatuses),
  }
}
