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
   along with this program; if not, write to the Free Software Foundation,
   Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

import { createApp, defineComponent, h, nextTick, reactive, ref } from 'vue'
import { beforeEach, describe, expect, it, vi } from 'vitest'

const { fetchJobs, callDirector } = vi.hoisted(() => ({ fetchJobs: vi.fn(), callDirector: vi.fn() }))
const route = reactive({ path: '/jobs', query: { days: '1' } })
const activeDirectors = ref(['A', 'B'])
vi.mock('vue-router', () => ({
  useRoute: () => route,
  useRouter: () => ({ replace: ({ query }) => { route.query = query }, push: vi.fn() }),
}))
vi.mock('vue-i18n', () => ({ useI18n: () => ({ t: key => key }) }))
vi.mock('quasar', () => ({ useQuasar: () => ({ platform: { has: { touch: false } }, notify: vi.fn() }) }))
vi.mock('../../src/stores/auth.js', () => ({
  useAuthStore: () => ({ getCredentials: () => ({ username: 'admin', password: 'secret' }) }),
}))
vi.mock('../../src/stores/director.js', () => ({
  useDirectorStore: () => ({ isConnected: false, fetchAvailableDirectors: async () => {}, call: callDirector }),
}))
vi.mock('../../src/stores/settings.js', () => ({
  useSettingsStore: () => ({ refreshInterval: 300, locale: 'en' }),
}))
vi.mock('../../src/composables/usePersistedTablePagination.js', () => ({
  usePersistedTablePagination: (_key, initial) => ref({ ...initial }),
}))
vi.mock('../../src/composables/useDirectorScope.js', () => ({
  useDirectorScope: () => ({
    directorOptions: ref([]),
    selectedDirectorsModel: ref([]),
    activeDirectors,
    isCommonScope: ref(true),
    isSingleDirectorScope: ref(false),
    scopeLabel: ref('All'),
    syncSelectedDirectors: vi.fn(),
    ensureScopeDirector: vi.fn(),
    ensureSingleScopeDirector: vi.fn(),
  }),
}))
vi.mock('../../src/composables/directorAggregate.js', async importOriginal => ({
  ...(await importOriginal()),
  createDirectorCommandClient: async () => ({ call: async () => ({}), disconnect: () => {} }),
}))
vi.mock('../../src/composables/jobsAggregate.js', async importOriginal => ({
  ...(await importOriginal()),
  fetchAggregatedJobsPage: fetchJobs,
}))

const { default: JobsPage } = await import('../../src/pages/JobsPage.vue')

function deferred() {
  let resolve
  const promise = new Promise(done => { resolve = done })
  return { promise, resolve }
}

function mountPage() {
  const app = createApp(JobsPage)
  const wrapper = defineComponent({ setup: (_, { slots }) => () => h('div', slots.default?.()) })
  for (const name of ['q-page', 'q-tabs', 'q-tab-panels', 'q-card', 'q-card-section', 'q-banner', 'q-chip']) {
    app.component(name, wrapper)
  }
  app.component('q-tab-panel', defineComponent({
    props: ['name'],
    setup: (props, { slots }) => () => props.name === 'list' ? h('div', slots.default?.()) : null,
  }))
  app.component('q-table', defineComponent({
    props: ['rows', 'pagination', 'loading'],
    emits: ['request'],
    setup: (props, { emit }) => () => h('div', [
      h('span', { class: 'rows' }, JSON.stringify(props.rows)),
      h('span', { class: 'loading' }, String(props.loading)),
      h('button', { class: 'next-page', onClick: () => emit('request', {
        pagination: { ...props.pagination, page: 2 },
      }) }, 'next'),
      h('button', { class: 'sort-ascending', onClick: () => emit('request', {
        pagination: { ...props.pagination, page: 1, sortBy: 'id', descending: false },
      }) }, 'sort'),
    ]),
  }))
  app.component('q-btn', defineComponent({
    props: ['icon'],
    setup: (props, { attrs }) => () => h('button', { ...attrs, class: props.icon }, props.icon),
  }))
  for (const name of ['q-tab', 'q-select', 'q-input', 'q-icon', 'q-tooltip', 'q-td', 'q-linear-progress', 'q-space', 'q-item-section', 'q-item', 'q-date', 'q-time', 'q-popup-proxy', 'q-form']) {
    app.component(name, defineComponent({ setup: () => () => null }))
  }
  app.directive('close-popup', {})
  const host = document.createElement('div')
  app.mount(host)
  return { app, host }
}

describe('jobs page snapshot', () => {
  beforeEach(() => {
    fetchJobs.mockReset()
    callDirector.mockReset()
    route.query = { days: '1' }
    activeDirectors.value = ['A', 'B']
  })

  it('reuses the 24-hour snapshot for paging and reloads on refresh and filter changes', async () => {
    fetchJobs.mockResolvedValue({
      jobs: Array.from({ length: 30 }, (_, index) => ({ id: index + 1 })),
      totalJobs: 30, directorErrors: [],
    })
    const { app, host } = mountPage()
    try {
      await vi.waitFor(() => expect(host.querySelector('.rows').textContent).toContain('"id":30'))
      expect(fetchJobs.mock.calls[0][2].rowsPerPage).toBe(0)
      host.querySelector('.next-page').click()
      await vi.waitFor(() => expect(host.querySelector('.rows').textContent).toContain('"id":5'))
      expect(fetchJobs).toHaveBeenCalledTimes(1)
      host.querySelector('.sort-ascending').click()
      await vi.waitFor(() => expect(JSON.parse(host.querySelector('.rows').textContent)[0].id).toBe(1))
      expect(fetchJobs).toHaveBeenCalledTimes(1)
      host.querySelector('button.refresh').click()
      await vi.waitFor(() => expect(fetchJobs).toHaveBeenCalledTimes(2))
      route.query = { days: '1', status: 'E' }
      await vi.waitFor(() => expect(fetchJobs).toHaveBeenCalledTimes(3))
    } finally {
      app.unmount()
    }
  })

  it('does not let an old 24-hour request replace a newer unfiltered result', async () => {
    const old = deferred()
    const current = deferred()
    fetchJobs.mockReturnValueOnce(old.promise).mockReturnValueOnce(current.promise)
    const { app, host } = mountPage()
    try {
      route.query = {}
      await nextTick()
      await vi.waitFor(() => expect(fetchJobs).toHaveBeenCalledTimes(2))
      current.resolve({ jobs: [{ id: 20 }], totalJobs: 1, directorErrors: [] })
      await vi.waitFor(() => expect(host.querySelector('.rows').textContent).toContain('"id":20'))
      old.resolve({ jobs: [{ id: 10 }], totalJobs: 1, directorErrors: [] })
      await new Promise(resolve => setTimeout(resolve, 0))
      expect(host.querySelector('.rows').textContent).not.toContain('"id":10')
      expect(host.querySelector('.loading').textContent).toBe('false')
    } finally {
      app.unmount()
    }
  })

  it('uses the requested page when paging while the snapshot is still loading', async () => {
    const pending = deferred()
    fetchJobs.mockReturnValue(pending.promise)
    const { app, host } = mountPage()
    try {
      host.querySelector('.next-page').click()
      await nextTick()
      expect(fetchJobs).toHaveBeenCalledTimes(1)
      pending.resolve({
        jobs: Array.from({ length: 30 }, (_, index) => ({ id: index + 1 })),
        totalJobs: 30, directorErrors: [],
      })
      await vi.waitFor(() => expect(host.querySelector('.rows').textContent).toContain('"id":5'))
      expect(host.querySelector('.rows').textContent).not.toContain('"id":30')
    } finally {
      app.unmount()
    }
  })

  it('discards an old single-Director count when the 24-hour filter is applied', async () => {
    route.query = {}
    activeDirectors.value = ['A']
    const old = deferred()
    callDirector.mockReturnValue(old.promise)
    fetchJobs.mockResolvedValue({ jobs: [{ id: 20 }], totalJobs: 1, directorErrors: [] })
    const { app, host } = mountPage()
    try {
      await vi.waitFor(() => expect(callDirector).toHaveBeenCalledTimes(1))
      route.query = { days: '1' }
      await vi.waitFor(() => expect(host.querySelector('.rows').textContent).toContain('"id":20'))
      old.resolve({ jobs: [{ count: '0' }] })
      await new Promise(resolve => setTimeout(resolve, 0))
      expect(host.querySelector('.rows').textContent).toContain('"id":20')
      expect(callDirector).toHaveBeenCalledTimes(1)
    } finally {
      app.unmount()
    }
  })

  it('discards old multi-status pages when the filter changes', async () => {
    route.query = { status: 'E,T' }
    activeDirectors.value = ['A']
    const old = deferred()
    callDirector.mockImplementation(command => command.startsWith('list jobs count')
      ? Promise.resolve({ jobs: [{ count: '1' }] })
      : old.promise)
    fetchJobs.mockResolvedValue({ jobs: [{ id: 20 }], totalJobs: 1, directorErrors: [] })
    const { app, host } = mountPage()
    try {
      await vi.waitFor(() => expect(callDirector).toHaveBeenCalledTimes(4))
      route.query = { status: 'E,T', days: '1' }
      await vi.waitFor(() => expect(host.querySelector('.rows').textContent).toContain('"id":20'))
      old.resolve({ jobs: [{ jobid: '10', jobstatus: 'T' }] })
      await new Promise(resolve => setTimeout(resolve, 0))
      expect(host.querySelector('.rows').textContent).toContain('"id":20')
      expect(host.querySelector('.rows').textContent).not.toContain('"id":10')
    } finally {
      app.unmount()
    }
  })
})
