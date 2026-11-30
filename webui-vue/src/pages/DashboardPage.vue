<!--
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
-->
<template>
  <q-page class="q-px-md q-pt-xs q-pb-md">

    <!-- ── Top toolbar ───────────────────────────────────────────────────── -->
    <div class="row items-center q-mb-xs q-gutter-sm no-wrap">

      <!-- Dashboard tabs -->
      <q-tabs
        v-model="activeDashboardId"
        dense no-caps align="left"
        class="col"
        style="min-width:0"
      >
        <q-route-tab
          v-for="db in dashStore.dashboards"
          :key="db.id"
          :name="db.id"
          :label="db.name"
          :to="{ path: `/dashboard/${slugFor(db.id)}` }"
          replace
        >
          <!-- Rename / delete buttons shown in edit mode -->
          <div v-if="editMode" class="row items-center no-wrap q-ml-xs">
            <q-btn
              flat round dense
              icon="edit"
              size="xs"
              :title="t('Rename dashboard')" :aria-label="t('Rename dashboard')"
              @click.stop="startRename(db)"
            />
            <q-btn
              v-if="dashStore.dashboards.length > 1"
              flat round dense
              icon="delete_outline"
              color="negative"
              size="xs"
              :title="t('Delete dashboard')" :aria-label="t('Delete dashboard')"
              @click.stop="deleteDashboard(db)"
            />
          </div>
        </q-route-tab>

        <!-- Add dashboard tab -->
        <q-btn
          flat dense
          icon="add"
          size="xs"
          :title="t('Add dashboard')" :aria-label="t('Add dashboard')"
          @click="addDashboard"
          data-testid="dashboard-add"
        />

        <template v-if="editMode">
          <q-btn
            flat dense icon="file_download" size="xs"
            class="q-ml-xs"
            :title="t('Backup dashboards and settings')" :aria-label="t('Backup dashboards and settings')"
            @click="backupDashboards"
          />
          <q-btn
            flat dense icon="file_upload" size="xs"
            :title="t('Restore dashboards and settings')" :aria-label="t('Restore dashboards and settings')"
            @click="triggerRestoreFilePicker"
          />
          <q-separator vertical inset class="q-mx-xs" />
          <q-btn
            flat dense
            icon="delete_forever"
            color="negative"
            size="xs"
            :title="t('Reset all dashboards')" :aria-label="t('Reset all dashboards')"
            @click="resetAllDashboards"
          />
        </template>
      </q-tabs>

      <!-- Right side controls -->
      <div class="row items-center q-gutter-xs no-wrap" style="flex-shrink:0">
        <!-- refresh countdown -->
        <span class="text-caption text-grey-6 panel-refresh-countdown">
          <span class="panel-refresh-countdown__value">{{ countdown }}s</span>
        </span>
        <q-btn flat round dense icon="refresh" size="xs" :loading="gridRef?.loading"
               :title="t('Refresh')" :aria-label="t('Refresh')" @click="manualRefresh" />

        <template v-if="editMode">
          <q-btn flat round dense icon="add_circle_outline" color="primary" size="xs"
                 :title="t('Add widget')" :aria-label="t('Add widget')" @click="showPicker = true" data-testid="dashboard-add-widget" />
          <q-btn color="primary" dense no-caps size="xs" :label="t('Done')"
                 @click="editMode = false" data-testid="dashboard-edit-done" />
        </template>
        <q-btn v-else flat round dense icon="edit" size="xs"
               :title="t('Edit layout')" :aria-label="t('Edit layout')" @click="editMode = true" data-testid="dashboard-edit-layout" />
      </div>
    </div>

    <q-banner v-if="dashStore.saveFailed" class="bg-negative text-white q-mb-sm" rounded dense>
      {{ t('Dashboard changes could not be saved.') }}
    </q-banner>

    <!-- Edit mode banner -->
    <q-banner v-if="editMode" class="bg-blue-1 text-blue-9 q-mb-sm" rounded dense>
      <template #avatar><q-icon name="info" color="blue-9" /></template>
      <span v-if="!isMobile">
        {{ t('Drag widgets to reposition. Resize from the bottom-right corner. Click the gear icon to configure a widget.') }}
      </span>
      <span v-else>
        {{ t('Resize from the bottom-right corner. Tap the gear icon to configure a widget.') }}
      </span>
    </q-banner>

    <!-- ── Dashboard grid ─────────────────────────────────────────────────── -->
    <DashboardGrid
      v-if="currentDashboard"
      ref="gridRef"
      :dashboard="currentDashboard"
      :edit-mode="editMode"
      :active-directors="activeDirectors"
      :director-options="directorOptions"
    />

    <!-- ── Widget picker ──────────────────────────────────────────────────── -->
    <WidgetPickerDialog
      v-model="showPicker"
      @pick="onWidgetPicked"
    />

    <!-- ── Widget initial config (required props) ─────────────────────────── -->
    <WidgetConfigDialog
      v-if="pendingWidget"
      v-model="showInitialConfig"
      :widget="pendingWidget"
      :required-only="true"
      :active-directors="activeDirectors"
      @save="onInitialConfigSave"
      @update:model-value="onInitialConfigClose"
    />

    <!-- ── Rename dashboard dialog ────────────────────────────────────────── -->
    <q-dialog v-model="showRenameDialog">
      <q-card style="min-width:320px">
        <q-card-section class="panel-header row items-center">
          <span>{{ t('Rename Dashboard') }}</span>
          <q-space />
          <q-btn flat round dense icon="close" color="white" :title="t('Close')" :aria-label="t('Close')" @click="showRenameDialog = false" />
        </q-card-section>
        <q-card-section>
          <q-input
            v-model="renameValue"
            dense outlined autofocus
            :label="t('Dashboard name')"
            @keyup.enter="confirmRename"
            data-testid="dashboard-rename-input"
          />
        </q-card-section>
        <q-card-actions align="right" class="q-pb-md q-pr-md">
          <q-btn flat :label="t('Cancel')" @click="showRenameDialog = false" />
          <q-btn color="primary" :label="t('Rename')" :disable="!renameValue.trim()" @click="confirmRename" data-testid="dashboard-rename-confirm" />
        </q-card-actions>
      </q-card>
    </q-dialog>

    <!-- Hidden file input used to pick a backup JSON file to restore -->
    <input
      ref="restoreFileInput"
      type="file"
      accept="application/json,.json"
      style="display:none"
      @change="onRestoreFileSelected"
    />

    <!-- ── Reset all dashboards dialog ──────────────────────────────────────── -->
    <q-dialog v-model="showResetDialog">
      <q-card style="min-width:360px">
        <q-card-section class="panel-header row items-center">
          <span>{{ t('Reset All Dashboards') }}</span>
          <q-space />
          <q-btn flat round dense icon="close" color="white" :title="t('Close')" :aria-label="t('Close')" @click="showResetDialog = false" />
        </q-card-section>
        <q-card-section>
          {{ t('Delete all dashboards and widgets and restore the default Operations and System Overview dashboards? This cannot be undone.') }}
        </q-card-section>
        <q-card-actions align="right" class="q-pb-md q-pr-md q-gutter-xs">
          <q-btn flat :label="t('Cancel')" @click="showResetDialog = false" />
          <q-btn flat color="negative" :label="t('Reset without backup')" @click="confirmReset(false)" />
          <q-btn color="negative" :label="t('Backup & Reset')" @click="confirmReset(true)" />
        </q-card-actions>
      </q-card>
    </q-dialog>

  </q-page>
</template>

<script setup>
import { ref, computed, onMounted, onUnmounted, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { useQuasar } from 'quasar'
import { useRoute, useRouter } from 'vue-router'
import { useDashboardStore } from '../stores/dashboards.js'
import { useDirectorScope } from '../composables/useDirectorScope.js'
import { useBackupRestore } from '../composables/useBackupRestore.js'
import { useDirectorStore } from '../stores/director.js'
import { getWidgetDefinition } from '../dashboard/widgetRegistry.js'
import { useSettingsStore } from '../stores/settings.js'
import { dashboardSlugFor, resolveDashboardIdFromSlug } from '../utils/dashboardRoute.js'
import DashboardGrid from '../dashboard/DashboardGrid.vue'
import WidgetPickerDialog from '../dashboard/WidgetPickerDialog.vue'
import WidgetConfigDialog from '../dashboard/WidgetConfigDialog.vue'

const { t } = useI18n()
const $q = useQuasar()
const route = useRoute()
const router = useRouter()
const dashStore = useDashboardStore()
const director = useDirectorStore()
const settings = useSettingsStore()

// ── director scope ─────────────────────────────────────────────────────────
const {
  directorOptions,
  activeDirectors,
  syncSelectedDirectors,
} = useDirectorScope({ t, syncEmptySelection: 'all' })

async function loadAvailableDirectors() {
  try {
    await director.fetchAvailableDirectors()
  } catch { /* keep going */ }
}

// ── active dashboard ───────────────────────────────────────────────────────
const activeDashboardId = computed({
  get: () => dashStore.activeDashboardId ?? dashStore.dashboards[0]?.id,
  set: (id) => dashStore.setActiveDashboard(id),
})
const currentDashboard = computed(() => dashStore.activeDashboard())
const isMobile = computed(() => $q.screen.lt.sm)

// ── URL <-> active dashboard sync ────────────────────────────────────────
// The URL is the source of truth for which dashboard is shown: navigating
// to /dashboard/<slug> selects that dashboard, while switching tabs (or
// renaming/adding/deleting/resetting/importing dashboards) updates the URL
// to match. An unknown or missing slug (including bare /dashboard) falls
// back to the currently active dashboard, silently replacing the URL.
const currentSlug = computed(() => dashboardSlugFor(dashStore.dashboards, activeDashboardId.value))

function slugFor(id) {
  return dashboardSlugFor(dashStore.dashboards, id)
}

function syncActiveDashboardFromRoute() {
  const id = resolveDashboardIdFromSlug(dashStore.dashboards, route.params.slug)
  if (id) {
    if (id !== activeDashboardId.value) {
      dashStore.setActiveDashboard(id)
    }
    return
  }

  if (route.params.slug !== currentSlug.value) {
    router.replace({ path: `/dashboard/${currentSlug.value}` })
  }
}

watch(() => route.params.slug, syncActiveDashboardFromRoute, { immediate: true })

watch(currentSlug, (slug) => {
  if (route.params.slug !== slug) {
    router.replace({ path: `/dashboard/${slug}` })
  }
})


// ── edit mode ──────────────────────────────────────────────────────────────
const editMode = ref(false)

// ── grid ref (for refresh) ─────────────────────────────────────────────────
const gridRef = ref(null)

function manualRefresh() {
  // An explicit user-triggered refresh should always fetch everything
  // (including the throttled pool/analytics data), unlike the periodic
  // auto-refresh tick which only re-fetches the fast-changing job data.
  gridRef.value?.fetchData({ forcePools: true, forceAnalytics: true })
  countdown.value = settings.refreshInterval
}

// ── auto-refresh ───────────────────────────────────────────────────────────
const countdown = ref(settings.refreshInterval)
let _timer = null
let unmounted = false

function startAutoRefresh() {
  stopAutoRefresh()
  countdown.value = settings.refreshInterval
  _timer = setInterval(() => {
    countdown.value -= 1
    if (countdown.value <= 0) {
      gridRef.value?.refresh()
      countdown.value = settings.refreshInterval
    }
  }, 1000)
}

function stopAutoRefresh() {
  clearInterval(_timer)
  _timer = null
}

onMounted(async () => {
  await loadAvailableDirectors()
  if (unmounted) return
  syncSelectedDirectors()
  startAutoRefresh()
})
onUnmounted(() => {
  unmounted = true
  stopAutoRefresh()
})

watch(() => directorOptions.value, () => { syncSelectedDirectors() }, { deep: true })

// ── add widget flow ────────────────────────────────────────────────────────
const showPicker = ref(false)

// Pending widget: a partially built widget instance awaiting initial config.
const pendingWidget = ref(null)
const showInitialConfig = ref(false)

function onWidgetPicked(def) {
  const hasRequired = def.requiredProps?.length > 0
  const nextY = currentDashboard.value?.widgets?.reduce(
    (maxY, w) => Math.max(maxY, Number(w.layout?.y ?? 0) + Number(w.layout?.h ?? 0)),
    0
  ) ?? 0
  const newWidget = {
    id: `tmp-${Date.now()}`,
    type: def.type,
    title: def.defaultTitle,
    props: {},
    layout: { ...def.defaultLayout, x: 0, y: nextY },
  }

  if (hasRequired) {
    // Show the initial config dialog before placing the widget.
    pendingWidget.value = newWidget
    showInitialConfig.value = true
  } else {
    placeWidget(newWidget)
  }
}

function onInitialConfigSave({ title, props }) {
  if (!pendingWidget.value) return
  placeWidget({
    ...pendingWidget.value,
    title,
    props,
  })
  pendingWidget.value = null
}

function onInitialConfigClose(open) {
  if (!open) {
    // User cancelled — discard pending widget.
    pendingWidget.value = null
  }
}

function placeWidget(widget) {
  dashStore.addWidget(activeDashboardId.value, {
    type:   widget.type,
    title:  widget.title,
    props:  widget.props,
    layout: widget.layout,
  })
}

// ── dashboard management ───────────────────────────────────────────────────

function addDashboard() {
  $q.dialog({
    title: t('New Dashboard'),
    prompt: {
      model: t('My Dashboard'),
      label: t('Dashboard name'),
      type: 'text',
    },
    ok:     { label: t('Create'), color: 'primary' },
    cancel: true,
  }).onOk(name => {
    if (name?.trim()) dashStore.addDashboard(name.trim())
  })
}

function deleteDashboard(db) {
  const target = db ?? currentDashboard.value
  if (!target) return
  $q.dialog({
    title:   t('Delete Dashboard'),
    message: t('Delete dashboard "{name}"? This cannot be undone.', {
      name: target.name,
    }),
    ok:     { label: t('Delete'), color: 'negative', flat: true },
    cancel: { label: t('Cancel'), flat: true },
  }).onOk(() => {
    dashStore.removeDashboard(target.id)
    editMode.value = false
  })
}

function resetAllDashboards() {
  showResetDialog.value = true
}

const showResetDialog = ref(false)

function confirmReset(withBackup) {
  if (withBackup) downloadBackup()
  dashStore.resetAllDashboards()
  showResetDialog.value = false
  editMode.value = false
}

// ── backup / restore ────────────────────────────────────────────────────────
// Shared with the Settings page — see composables/useBackupRestore.js.
const {
  restoreFileInput,
  downloadBackup,
  triggerRestoreFilePicker,
  onRestoreFileSelected,
} = useBackupRestore({ t, $q, onRestored: () => { editMode.value = false } })

function backupDashboards() {
  downloadBackup()
}

// ── rename dashboard ───────────────────────────────────────────────────────
const showRenameDialog = ref(false)
const renameValue      = ref('')
const renamingId       = ref(null)

function startRename(db) {
  renamingId.value    = db.id
  renameValue.value   = db.name
  showRenameDialog.value = true
}

function confirmRename() {
  if (!renameValue.value.trim()) return
  dashStore.renameDashboard(renamingId.value, renameValue.value.trim())
  showRenameDialog.value = false
}
</script>
