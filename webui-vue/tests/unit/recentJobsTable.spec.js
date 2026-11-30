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

import { createApp, defineComponent, h, ref } from 'vue'
import { createPinia } from 'pinia'
import { describe, expect, it, vi } from 'vitest'
import { DASHBOARD_CONTEXT_KEY } from '../../src/dashboard/dashboardContext.js'

vi.mock('vue-i18n', async importOriginal => ({
  ...(await importOriginal()),
  useI18n: () => ({ t: key => key }),
}))
vi.mock('vue-router', () => ({ useRouter: () => ({ push: vi.fn() }) }))
vi.mock('quasar', () => ({ useQuasar: () => ({ notify: vi.fn() }) }))
const { default: RecentJobsTableWidget } = await import('../../src/dashboard/widgets/RecentJobsTableWidget.vue')

describe('recent jobs table', () => {
  it('sorts jobs by calculated speed', () => {
    const app = createApp(RecentJobsTableWidget)
    app.use(createPinia())
    app.provide(DASHBOARD_CONTEXT_KEY, {
      aggregate: ref({ recentJobs: [
        { id: 2, bytes: 100, duration: '00:00:02' },
        { id: 1, bytes: 100, duration: '00:00:10' },
      ] }),
      activeDirectors: ref(['a']),
      loading: ref(false),
    })
    app.component('q-table', defineComponent({
      props: ['rows', 'columns'],
      setup: props => () => {
        const speed = props.columns.find(column => column.name === 'speed')
        const field = row => typeof speed.field === 'function' ? speed.field(row) : row[speed.field]
        const rows = [...props.rows].sort((a, b) => {
          const first = field(a)
          const second = field(b)
          if (first == null || second == null) return first == null && second == null ? 0 : first == null ? -1 : 1
          return speed.sort(first, second, a, b)
        })
        return h('div', rows.map(row => String(row.id)).join(','))
      },
    }))
    for (const name of ['q-td', 'q-icon', 'q-linear-progress']) {
      app.component(name, defineComponent({ setup: () => () => null }))
    }
    const host = document.createElement('div')
    app.mount(host)
    try {
      expect(host.textContent).toBe('1,2')
    } finally {
      app.unmount()
    }
  })
})
