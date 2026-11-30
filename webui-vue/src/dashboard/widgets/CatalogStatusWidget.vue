<!--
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
-->
<template>
  <div class="column items-center justify-center db-chart-root" style="height:100%; overflow:hidden; padding:8px; box-sizing:border-box">
    <div v-if="loading && chartData.labels.length" class="db-refresh-indicator">
      <q-spinner size="14px" color="primary" />
    </div>
    <q-badge
      v-if="summary.status === 'warning' || summary.status === 'error' || (summary.status === 'unavailable' && errorMessages.length)"
      rounded
      :color="summary.status === 'error' ? 'negative' : 'warning'"
      :label="summary.status"
      class="text-uppercase db-status-indicator"
    >
      <q-tooltip v-if="errorMessages.length">
        <div v-for="(msg, i) in errorMessages" :key="i">{{ msg }}</div>
      </q-tooltip>
    </q-badge>
    <q-spinner v-if="loading && !chartData.labels.length" size="40px" />
    <div v-else-if="!chartData.labels.length" class="text-grey text-caption text-center">
      <div v-if="summary.totalBytesAvailableDirectors">
        {{ formatBytes(summary.totalBytes) }}
        {{ summary.totalBytesAvailableDirectors < summary.directors ? t('Partial total') : t('Total') }}
      </div>
      {{ summary.status === 'error' || summary.status === 'unavailable'
        ? t('Catalog status unavailable')
        : t('No table size data available') }}
    </div>
    <template v-else>
      <div style="position:relative; width:100%; flex:1; min-height:0">
        <Doughnut :data="chartData" :options="chartOptions" />
      </div>
    </template>
  </div>
</template>

<script setup>
import { inject, computed } from 'vue'
import { useI18n } from 'vue-i18n'
import { Doughnut } from 'vue-chartjs'
import {
  Chart as ChartJS,
  ArcElement,
  Tooltip,
  Legend,
} from 'chart.js'
import ChartDataLabels from 'chartjs-plugin-datalabels'
import { formatBytes } from '../../mock/index.js'
import { DASHBOARD_CONTEXT_KEY } from '../dashboardContext.js'
import { PIE_PALETTE, getContrastTextColor } from '../piePalette.js'
import { CenterTextPlugin } from '../centerTextPlugin.js'

ChartJS.register(ArcElement, Tooltip, Legend, CenterTextPlugin, ChartDataLabels)

const { t } = useI18n()
const ctx = inject(DASHBOARD_CONTEXT_KEY)

const rows = computed(() => ctx.aggregate.value.catalogStatuses ?? [])
const summary = computed(() => ctx.aggregate.value.catalogStatusSummary ?? {
  status: 'unavailable',
  totalBytes: 0,
})
const loading = computed(() => ctx.loading.value)

const errorMessages = computed(() => rows.value
  .flatMap(row => (row.errors ?? []).filter(Boolean).map(message => (
    row.director ? `${row.director}: ${message}` : message
  )))
)

const tableRows = computed(() => {
  const merged = new Map()

  for (const row of rows.value) {
    for (const table of row.tables ?? []) {
      const name = String(table.name ?? '')
      const bytes = Number(table.bytes ?? 0)
      const tableRowCount = Number(table.rows ?? 0)
      if (!name || !Number.isFinite(bytes) || bytes <= 0) {
        continue
      }
      const existing = merged.get(name) ?? { bytes: 0, rows: 0 }
      merged.set(name, {
        bytes: existing.bytes + bytes,
        rows: existing.rows + (Number.isFinite(tableRowCount) ? tableRowCount : 0),
      })
    }
  }

  return [...merged.entries()]
    .map(([name, { bytes, rows: rowCount }]) => ({ name, bytes, rows: rowCount }))
    .sort((a, b) => b.bytes - a.bytes)
})

const tableBytesTotal = computed(
  () => tableRows.value.reduce((sum, row) => sum + row.bytes, 0)
)

const reducedTableRows = computed(() => {
  const total = tableBytesTotal.value
  if (total <= 0) {
    return []
  }

  const maxSlices = 5
  const limited = tableRows.value.slice(0, maxSlices).map(row => ({ ...row }))
  const hiddenBytes = tableRows.value
    .slice(maxSlices)
    .reduce((sum, row) => sum + row.bytes, 0)
  const hiddenRows = tableRows.value
    .slice(maxSlices)
    .reduce((sum, row) => sum + (row.rows ?? 0), 0)

  return hiddenBytes > 0
    ? [...limited, { name: 'Other', bytes: hiddenBytes, rows: hiddenRows }]
    : limited
})

const chartData = computed(() => ({
  labels: reducedTableRows.value.map(row => row.name),
  datasets: [{
    data: reducedTableRows.value.map(row => row.bytes),
    backgroundColor: reducedTableRows.value.map((_, i) => PIE_PALETTE[i % PIE_PALETTE.length]),
    borderWidth: 1,
  }],
}))

const chartOptions = computed(() => ({
  responsive: true,
  maintainAspectRatio: false,
  cutout: '65%',
  plugins: {
    legend: {
      position: 'bottom',
      labels: { font: { size: 11 }, boxWidth: 12 },
    },
    tooltip: {
      callbacks: {
        label(context) {
          const bytes = Number(context.raw ?? 0)
          const total = tableBytesTotal.value
          const percent = total > 0 ? (bytes / total) * 100 : 0
          const rowCount = reducedTableRows.value[context.dataIndex]?.rows ?? 0
          const rowsLabel = rowCount > 0
            ? ` · ${rowCount.toLocaleString()} ${t('rows')}`
            : ''
          return ` ${context.label}: ${formatBytes(bytes)} (${percent.toFixed(1)}%)${rowsLabel}`
        },
      },
    },
    centerText: {
      lines: [
        summary.value.totalBytesAvailableDirectors
          ? formatBytes(summary.value.totalBytes)
          : t('Unavailable'),
        summary.value.totalBytesAvailableDirectors < summary.value.directors
          ? t('Partial total')
          : t('Total'),
      ],
      fonts: ['600 15px sans-serif', '11px sans-serif'],
      colors: ['#333', '#888'],
    },
    datalabels: {
      color: (context) => getContrastTextColor(
        PIE_PALETTE[context.dataIndex % PIE_PALETTE.length]
      ),
      font: { weight: 'bold', size: 11 },
      formatter: (value, context) => {
        const total = context.dataset.data.reduce((a, b) => a + b, 0)
        const percent = total > 0 ? (value / total) * 100 : 0
        return percent >= 5 ? `${percent.toFixed(0)}%` : ''
      },
    },
  },
}))
</script>

<style scoped>
.db-chart-root {
  position: relative;
}

.db-refresh-indicator {
  position: absolute;
  top: 6px;
  right: 6px;
  z-index: 2;
  border-radius: 999px;
  background: rgba(255, 255, 255, 0.82);
  padding: 3px;
  line-height: 0;
}

.db-status-indicator {
  position: absolute;
  top: 6px;
  left: 6px;
  z-index: 2;
}
</style>
