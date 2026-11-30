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

<!--
  DashboardGrid
  Renders a grid-layout-plus drag/resize grid for one dashboard.
  Provides the dashboard data context via Vue provide/inject to all child widgets.
-->
<template>
  <div
    ref="gridRoot"
    class="dashboard-grid-root"
    :class="{ 'grid-interacting': interactionActive }"
  >
    <DirectorErrorsBanner v-if="directorErrors.length" :errors="directorErrors" include-login-required />
    <DirectorErrorsBanner v-if="hasAnalyticsWidgets && analyticsScopeMatches" :errors="analyticsResult.directorErrors" include-login-required>
      {{ t('Analytics results may be incomplete.') }}
    </DirectorErrorsBanner>
    <!-- Empty state -->
    <div
      v-if="!dashboard.widgets.length"
      class="column items-center justify-center text-grey q-py-xl"
      style="min-height:200px"
    >
      <q-icon name="mdi-view-dashboard-outline" size="48px" class="q-mb-md" />
      <div class="text-body1">{{ t('This dashboard has no widgets yet.') }}</div>
      <div v-if="editMode" class="text-caption q-mt-xs">
        {{ t('Click "Add Widget" to get started.') }}
      </div>
    </div>

    <!-- Mobile: simple vertical stack (no drag/resize) -->
    <div
      v-if="dashboard.widgets.length && isMobile && !editMode"
      class="column q-gutter-sm q-px-sm"
    >
      <WidgetShell
        v-for="widget in dashboard.widgets"
        :key="widget.id"
        :title="widgetTitle(widget)"
        :description="widgetDescription(widget)"
        :icon="getWidgetDefinition(widget.type)?.icon ?? ''"
        :edit-mode="editMode"
        style="min-height:200px"
        @configure="openConfig(widget)"
        @remove="removeWidget(widget)"
      >
        <component
          :is="resolveWidgetComponent(widget.type)"
          :widget-props="{ ...widget.props, type: widget.type }"
        />
      </WidgetShell>
    </div>

    <!-- Full drag/resize grid (desktop + mobile edit mode) -->
    <GridLayout
      v-else-if="dashboard.widgets.length"
      :layout="layout"
      :col-num="12"
      :row-height="30"
      :margin="[8, 8]"
      :is-draggable="editMode && !isMobile"
      :is-resizable="editMode"
      :use-css-transforms="true"
      :vertical-compact="true"
      @layout-updated="onLayoutUpdated"
    >
      <GridItem
        v-for="widget in dashboard.widgets"
        :key="widget.id"
        :i="widget.id"
        :x="layoutMap[widget.id]?.x ?? widget.layout.x"
        :y="layoutMap[widget.id]?.y ?? widget.layout.y"
        :w="layoutMap[widget.id]?.w ?? widget.layout.w"
        :h="layoutMap[widget.id]?.h ?? widget.layout.h"
        :min-w="widget.layout.minW ?? 2"
        :min-h="widget.layout.minH ?? 3"
        drag-allow-from=".widget-drag-handle"
        @resize="onItemResize"
        @resized="onItemResized"
        @move="onItemMove"
        @moved="onItemMoved"
      >
        <WidgetShell
          :title="widgetTitle(widget)"
          :description="widgetDescription(widget)"
          :icon="getWidgetDefinition(widget.type)?.icon ?? ''"
          :edit-mode="editMode"
          style="height:100%"
          @configure="openConfig(widget)"
          @remove="removeWidget(widget)"
        >
          <component
            :is="resolveWidgetComponent(widget.type)"
            :widget-props="{ ...widget.props, type: widget.type }"
          />
        </WidgetShell>
      </GridItem>
    </GridLayout>

    <!-- Configure dialog -->
    <WidgetConfigDialog
      v-if="configuringWidget"
      v-model="showConfigDialog"
      :widget="configuringWidget"
      :required-only="false"
      :active-directors="activeDirectors"
      @save="onConfigSave"
    />
  </div>
</template>

<script setup>
import {
  ref, computed, provide, watch, reactive, nextTick, onMounted, onUnmounted,
} from 'vue'
import { useI18n } from 'vue-i18n'
import { useQuasar } from 'quasar'
import { GridLayout, GridItem } from 'grid-layout-plus'
import { useDashboardStore } from '../stores/dashboards.js'
import { useAuthStore } from '../stores/auth.js'
import { getWidgetDefinition } from './widgetRegistry.js'
import { DASHBOARD_CONTEXT_KEY } from './dashboardContext.js'
import {
  aggregateDirectorDashboardSnapshots,
  fetchDirectorDashboardSnapshot,
} from '../composables/directorAggregate.js'
import { fetchAggregatedAnalytics } from '../composables/analyticsAggregate.js'
import DirectorErrorsBanner from '../components/DirectorErrorsBanner.vue'
import WidgetShell from './WidgetShell.vue'
import WidgetConfigDialog from './WidgetConfigDialog.vue'

const props = defineProps({
  dashboard:       { type: Object,  required: true },
  editMode:        { type: Boolean, default: false },
  activeDirectors: { type: Array,   default: () => [] },
  directorOptions: { type: Array,   default: () => [] },
})

const { t } = useI18n()
const $q = useQuasar()
const dashboardStore = useDashboardStore()
const auth = useAuthStore()
const gridRoot = ref(null)
const interactionActive = ref(false)

// Switch to simple vertical stack below Quasar's 'sm' breakpoint (600 px).
const isMobile = computed(() => $q.screen.lt.sm)

// ── snapshot data ──────────────────────────────────────────────────────────
const snapshots    = ref([])
const snapshotErrors = ref([])
const poolErrors = ref([])
const directorErrors = computed(() => [
  ...snapshotErrors.value.filter(error => props.activeDirectors.includes(error.director)),
  ...poolErrors.value.filter(error => props.activeDirectors.includes(error.director)),
])
const loading      = ref(false)
const refreshToken = ref(0)
const pools        = ref([])
const scopedPools  = computed(() => pools.value.filter(pool => props.activeDirectors.includes(pool.director)))
const poolLoading  = ref(false)
const poolRefreshToken = ref(0)
const analyticsResult = ref({ jobs: [], directorErrors: [], directors: [] })
const analyticsScopeMatches = computed(() => (
  JSON.stringify([...analyticsResult.value.directors].sort())
    === JSON.stringify([...props.activeDirectors].sort())
))
const analyticsJobs = computed(() => analyticsScopeMatches.value ? analyticsResult.value.jobs : [])
const analyticsLoading = ref(false)
let _latestFetchRequestId = 0
let _latestPoolRequestId = 0
let _latestAnalyticsRequestId = 0
let _dataRequestsInFlight = 0
let _poolRequestsInFlight = 0

// Pool data changes infrequently — only re-fetch every POOL_REFRESH_EVERY
// normal refresh cycles (≈ every 10 minutes at the default 60 s interval).
const POOL_REFRESH_EVERY = 10
// Analytics data (job/byte/file totals across all jobs) also changes slowly
// compared to the live running-jobs/status data on the Operations dashboard,
// and re-querying the full job history on every refresh tick is unnecessarily
// expensive — throttle it to every ANALYTICS_REFRESH_EVERY cycles instead.
const ANALYTICS_REFRESH_EVERY = 6
let _refreshCount = 0

const aggregate = computed(() => aggregateDirectorDashboardSnapshots(
  snapshots.value.filter(snapshot => props.activeDirectors.includes(snapshot.director))
))
const hasAnalyticsWidgets = computed(() => props.dashboard.widgets.some(widget => (
  widget.type.startsWith('analytics-')
)))

async function fetchAnalyticsData(credentials, requestId, directors) {
  if (!hasAnalyticsWidgets.value) {
    if (requestId === _latestAnalyticsRequestId) {
      analyticsResult.value = { jobs: [], directorErrors: [], directors }
      analyticsLoading.value = false
    }
    return
  }

  analyticsLoading.value = true
  try {
    const result = await fetchAggregatedAnalytics(credentials, directors)
    if (requestId === _latestAnalyticsRequestId) {
      analyticsResult.value = { ...result, directors }
    }
  } catch (error) {
    if (requestId === _latestAnalyticsRequestId) {
      analyticsResult.value = {
        jobs: [],
        directors,
        directorErrors: [{ director: '', message: error?.message ?? String(error) }],
      }
    }
  } finally {
    if (requestId === _latestAnalyticsRequestId) analyticsLoading.value = false
  }
}

async function fetchData({ forcePools = false, forceAnalytics = false } = {}) {
  const requestId = ++_latestFetchRequestId
  const credentials = auth.getCredentials()
  const directors = [...props.activeDirectors]
  if (!credentials || directors.length === 0) {
    _latestPoolRequestId += 1
    _latestAnalyticsRequestId += 1
    if (requestId === _latestFetchRequestId) {
      snapshots.value = []
      snapshotErrors.value = []
      poolErrors.value = []
      pools.value = []
      analyticsResult.value = { jobs: [], directorErrors: [], directors: [] }
      analyticsLoading.value = false
    }
    return
  }

  _refreshCount += 1
  const includePools = forcePools || _refreshCount % POOL_REFRESH_EVERY === 1
  const includeAnalytics = forceAnalytics || _refreshCount % ANALYTICS_REFRESH_EVERY === 1
  const poolRequestId = includePools ? ++_latestPoolRequestId : null
  const analyticsRequestId = includeAnalytics ? ++_latestAnalyticsRequestId : null

  _dataRequestsInFlight += 1
  loading.value = true
  if (includePools) {
    _poolRequestsInFlight += 1
    poolLoading.value = true
  }
  try {
    if (includeAnalytics) void fetchAnalyticsData(credentials, analyticsRequestId, directors)
    const results = await Promise.allSettled(
      directors.map(d =>
        fetchDirectorDashboardSnapshot({ ...credentials, director: d }, { includePools })
      )
    )
    const fresh = results.map((result, index) => result.status === 'fulfilled'
      ? result.value
      : {
          director: directors[index],
          catalogStatus: {
            director: directors[index],
            status: 'unavailable',
            errors: [result.reason?.message ?? t('Catalog status unavailable')],
          },
        })

    if (includePools && poolRequestId === _latestPoolRequestId) {
      poolErrors.value = results.flatMap(result => result.status === 'fulfilled'
        ? (result.value.errors ?? []).filter(error => error.message.startsWith('llist pools:')
          || error.message.startsWith('llist volumes:'))
        : [])
      pools.value = aggregateDirectorDashboardSnapshots(fresh).pools
      poolRefreshToken.value += 1
      const freshPoolsByDir = Object.fromEntries(
        fresh.map(s => [s.director, s.pools ?? []])
      )
      snapshots.value = snapshots.value.map(s => ({
        ...s,
        pools: freshPoolsByDir[s.director] ?? [],
      }))
    }

    // Ignore stale completions for the fast-changing snapshot channel.
    if (requestId !== _latestFetchRequestId) return

    snapshotErrors.value = results.flatMap((result, index) => (
      result.status === 'rejected'
        ? [{ director: directors[index], message: result.reason?.message ?? t('Failed to load dashboard data.') }]
        : (result.value.errors ?? []).filter(error => !error.message.startsWith('llist pools:')
          && !error.message.startsWith('llist volumes:'))
    ))
    const prevPoolsByDir = Object.fromEntries(
      snapshots.value.map(s => [s.director, s.pools ?? []])
    )
    snapshots.value = fresh.map(s => ({
      ...s,
      pools: includePools && poolRequestId === _latestPoolRequestId
        ? s.pools ?? []
        : prevPoolsByDir[s.director] ?? [],
    }))
    refreshToken.value += 1
  } finally {
    _dataRequestsInFlight = Math.max(0, _dataRequestsInFlight - 1)
    loading.value = _dataRequestsInFlight > 0
    if (includePools) {
      _poolRequestsInFlight = Math.max(0, _poolRequestsInFlight - 1)
      poolLoading.value = _poolRequestsInFlight > 0
    }
  }
}

function refresh() { fetchData() }

watch(() => props.activeDirectors.join('\0'), () => fetchData({ forcePools: true, forceAnalytics: true }), { immediate: true })
watch(hasAnalyticsWidgets, () => fetchData({ forcePools: true, forceAnalytics: true }))

provide(DASHBOARD_CONTEXT_KEY, {
  aggregate,
  pools: scopedPools,
  loading,
  poolLoading,
  refresh,
  refreshToken,
  poolRefreshToken,
  analyticsJobs,
  analyticsLoading,
  analyticsScopeMatches,
  activeDirectors: computed(() => props.activeDirectors),
  directorOptions: computed(() => props.directorOptions),
})

// ── layout ─────────────────────────────────────────────────────────────────
// grid-layout-plus needs a flat array of { i, x, y, w, h } objects.
const layoutModel = ref([])

function toLayoutItems(widgets) {
  return widgets.map(w => ({
    i: String(w.id),
    x: w.layout.x,
    y: w.layout.y,
    w: w.layout.w,
    h: w.layout.h,
  }))
}

function isSameLayout(a, b) {
  if (a.length !== b.length) return false
  return a.every((item, idx) => {
    const other = b[idx]
    return other
      && String(item.i) === String(other.i)
      && item.x === other.x
      && item.y === other.y
      && item.w === other.w
      && item.h === other.h
  })
}

const layout = computed(() => layoutModel.value)

// Keep a reactive map so GridItem props stay in sync with drag/resize
const layoutMap = reactive({})

watch(
  () => props.dashboard.widgets,
  (widgets) => {
    layoutModel.value = toLayoutItems(widgets)
    widgets.forEach(w => {
      layoutMap[w.id] = { x: w.layout.x, y: w.layout.y, w: w.layout.w, h: w.layout.h }
    })
    // Remove stale entries
    const ids = new Set(widgets.map(w => w.id))
    for (const id of Object.keys(layoutMap)) {
      if (!ids.has(id)) delete layoutMap[id]
    }
  },
  { immediate: true, deep: true }
)

function onLayoutUpdated(newLayout) {
  if (!props.editMode) return
  const normalized = newLayout.map(item => ({
    i: String(item.i),
    x: item.x,
    y: item.y,
    w: item.w,
    h: item.h,
  }))
  if (isSameLayout(layoutModel.value, normalized)) return
  layoutModel.value = normalized
  normalized.forEach(item => {
    layoutMap[item.i] = { x: item.x, y: item.y, w: item.w, h: item.h }
  })
}

function updateDraftLayoutItem(id, patch) {
  if (!props.editMode) return
  const key = String(id)
  const current = layoutMap[key]
  if (!current) return
  layoutMap[key] = { ...current, ...patch }
  layoutModel.value = layoutModel.value.map(item =>
    String(item.i) === key ? { ...item, ...patch } : item
  )
}

function onItemResize(id, h, w) {
  interactionActive.value = true
  updateDraftLayoutItem(id, { h, w })
}

function onItemMove(id, x, y) {
  interactionActive.value = true
  updateDraftLayoutItem(id, { x, y })
}

function commitDraftLayout() {
  if (!props.editMode) return
  const normalized = layoutModel.value.map(item => ({
    i: String(item.i),
    x: item.x,
    y: item.y,
    w: item.w,
    h: item.h,
  }))
  const current = new Map(
    props.dashboard.widgets.map(w => [
      String(w.id),
      { x: w.layout.x, y: w.layout.y, w: w.layout.w, h: w.layout.h },
    ])
  )
  const unchanged =
    normalized.length === current.size
    && normalized.every(item => {
      const c = current.get(item.i)
      return c
        && c.x === item.x
        && c.y === item.y
        && c.w === item.w
        && c.h === item.h
    })
  if (unchanged) return
  dashboardStore.updateWidgetLayouts(props.dashboard.id, normalized)
}

function onItemResized(id, h, w) {
  updateDraftLayoutItem(id, { h, w })
  commitDraftLayout()
  interactionActive.value = false
  scheduleInteractionClassReset()
}

function onItemMoved(id, x, y) {
  updateDraftLayoutItem(id, { x, y })
  commitDraftLayout()
  interactionActive.value = false
  scheduleInteractionClassReset()
}

function resetInteractionClasses() {
  const root = gridRoot.value
  if (!root) return
  root.querySelectorAll('.vgl-item--resizing, .vgl-item--dragging').forEach(el => {
    el.classList.remove('vgl-item--resizing', 'vgl-item--dragging')
  })
}

function scheduleInteractionClassReset() {
  nextTick(() => {
    resetInteractionClasses()
  })
}

watch(
  () => props.editMode,
  (isEditMode) => {
    if (isEditMode) return
    interactionActive.value = false
    commitDraftLayout()
    scheduleInteractionClassReset()
  }
)

function onPointerRelease() {
  if (!props.editMode) return
  interactionActive.value = false
  scheduleInteractionClassReset()
}

onMounted(() => {
  window.addEventListener('mouseup', onPointerRelease, true)
  window.addEventListener('pointerup', onPointerRelease, true)
  window.addEventListener('touchend', onPointerRelease, true)
})

onUnmounted(() => {
  window.removeEventListener('mouseup', onPointerRelease, true)
  window.removeEventListener('pointerup', onPointerRelease, true)
  window.removeEventListener('touchend', onPointerRelease, true)
})

// ── widget helpers ─────────────────────────────────────────────────────────
function defaultTitle(type) {
  return getWidgetDefinition(type)?.defaultTitle ?? type
}

// Widget titles are stored as plain (English) strings, either the widget's
// default title or a user-supplied custom title. Run them through t() so
// the built-in default titles get translated; t() falls back to the
// original string for unknown keys, so custom user titles are unaffected.
function widgetTitle(widget) {
  return t(widget.title || defaultTitle(widget.type))
}

// Widget descriptions come from the registry (English), translated the same
// way as titles, and shown as a hover tooltip on the widget's title bar.
function widgetDescription(widget) {
  const description = getWidgetDefinition(widget.type)?.description
  return description ? t(description) : ''
}

function resolveWidgetComponent(type) {
  return getWidgetDefinition(type)?.component ?? null
}

const configuringWidget = ref(null)
const showConfigDialog  = ref(false)

function openConfig(widget) {
  configuringWidget.value = widget
  showConfigDialog.value  = true
}

function onConfigSave({ title, props: newProps }) {
  if (!configuringWidget.value) return
  dashboardStore.updateWidgetTitle(props.dashboard.id, configuringWidget.value.id, title)
  dashboardStore.updateWidgetProps(props.dashboard.id, configuringWidget.value.id, newProps)
}

function removeWidget(widget) {
  $q.dialog({
    title: t('Remove Widget'),
    message: t('Remove "{title}" from this dashboard?', {
      title: widgetTitle(widget),
    }),
    ok:     { label: t('Remove'), color: 'negative', flat: true },
    cancel: { label: t('Cancel'), flat: true },
  }).onOk(() => dashboardStore.removeWidget(props.dashboard.id, widget.id))
}

defineExpose({ refresh, fetchData, loading })
</script>

<style scoped>
.dashboard-grid-root :deep(.vgl-item--placeholder) {
  display: none !important;
}

.dashboard-grid-root.grid-interacting :deep(.vgl-item--placeholder) {
  display: block !important;
}

@media (max-width: 599px) {
  :deep(.vgl-layout) {
    --vgl-resizer-size: 18px;
    --vgl-resizer-border-width: 3px;
  }

  /* Keep page scrolling usable in mobile edit mode. */
  :deep(.vgl-item--no-touch) {
    touch-action: pan-y !important;
  }
}
</style>
