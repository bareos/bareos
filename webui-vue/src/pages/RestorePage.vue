<template>
  <q-page class="q-pa-md">
    <DirectorErrorsBanner :errors="directorErrors" />

    <q-card flat bordered class="bareos-panel">
      <q-card-section class="panel-header">{{ t('Restore Files') }}</q-card-section>
      <q-card-section>
        <div class="row q-gutter-sm q-mb-md" aria-label="Restore steps">
          <q-chip v-for="(label, index) in restoreStepLabels" :key="label"
            :color="restoreStep === index + 1 ? 'primary' : 'grey-3'"
            :text-color="restoreStep === index + 1 ? 'white' : 'dark'">
            {{ index + 1 }}. {{ label }}
          </q-chip>
        </div>

        <!-- Source + Destination -->
        <div v-show="restoreStep === 1 || restoreStep === 3" class="row q-col-gutter-md q-mb-md">

          <!-- Source -->
          <div v-show="restoreStep === 1" class="col-12">
            <q-card flat bordered>
                <q-card-section class="text-subtitle2 q-pb-xs">{{ t('Source') }}</q-card-section>
                <q-card-section class="q-pt-none q-gutter-sm">
                  <q-select
                    v-if="isCommonRestore"
                    v-model="commonSourceDirector"
                    :options="commonSourceDirectorOptions"
                    :label="t('Source Director')"
                    outlined dense emit-value map-options
                    :hint="t('Restore jobs and destination clients come from the selected director')"
                    data-testid="restore-source-director"
                  />
                  <q-select
                    v-model="sourceTupleKey"
                    :options="sourceOptions"
                    :label="t('Backup source')"
                    outlined dense emit-value map-options
                    :loading="loadingSources"
                    :hint="t('Select a backup source')"
                    data-testid="restore-source"
                    @update:model-value="onSourceChange"
                  />
                  <q-select
                    v-model="form.jobid"
                    :options="backupOptions"
                    option-label="label"
                    option-value="value"
                    :label="t('Backup Job')"
                    outlined dense emit-value map-options
                    :loading="loadingBackups"
                    :disable="!form.client || loadingBackups"
                    no-error-icon
                    :hint="t('Select a completed backup job')"
                    data-testid="restore-backup-job"
                    @update:model-value="initBrowser"
                  >
                    <template #selected-item="scope">
                      <div class="row items-center no-wrap restore-backup-option restore-backup-option--selected">
                        <template v-if="selectedBackupOption || scope.opt">
                          <JobLevelBadge
                            v-if="(selectedBackupOption ?? scope.opt)?.levelCode"
                            :level="(selectedBackupOption ?? scope.opt).levelCode"
                            class="q-mr-sm"
                          />
                          <q-avatar
                            v-else
                            color="grey-6"
                            text-color="white"
                            size="24px"
                            font-size="12px"
                            class="q-mr-sm"
                            style="font-weight:700; user-select:none"
                          >
                            {{ (selectedBackupOption ?? scope.opt)?.level || '?' }}
                          </q-avatar>
                          <div class="column">
                            <span class="text-body2">{{ (selectedBackupOption ?? scope.opt)?.name || (selectedBackupOption ?? scope.opt)?.label || '' }}</span>
                            <span class="text-caption text-grey-6">{{ (selectedBackupOption ?? scope.opt)?.secondary || '' }}</span>
                          </div>
                        </template>
                        <span v-else>{{ scope.opt?.label || '' }}</span>
                      </div>
                    </template>
                    <template #option="scope">
                      <q-item v-bind="scope.itemProps">
                        <q-item-section avatar>
                          <JobLevelBadge
                            v-if="scope.opt?.levelCode"
                            :level="scope.opt.levelCode"
                          />
                          <q-avatar
                            v-else
                            color="grey-6"
                            text-color="white"
                            size="24px"
                            font-size="12px"
                            style="font-weight:700; user-select:none"
                          >
                            {{ scope.opt?.level || '?' }}
                          </q-avatar>
                        </q-item-section>
                        <q-item-section>
                          <q-item-label>{{ scope.opt?.name || scope.opt?.label || '' }}</q-item-label>
                          <q-item-label caption>{{ scope.opt?.secondary || '' }}</q-item-label>
                        </q-item-section>
                      </q-item>
                    </template>
                  </q-select>
                  <q-checkbox
                    v-model="form.mergeJobs"
                    :label="t('Include related jobs up to the last full backup')"
                    dense
                  />
                  <q-checkbox
                    v-model="form.mergeFilesets"
                    :label="t('Include all client filesets')"
                    dense
                    :disable="!form.mergeJobs"
                  />
                  <div v-if="browserError" class="text-negative">
                    {{ browserError }}
                    <q-btn flat dense :label="t('Retry')" @click="retryBrowser" />
                  </div>
              </q-card-section>
            </q-card>
          </div>

          <!-- Destination -->
          <div v-show="restoreStep === 3" class="col-12">
            <q-card flat bordered>
              <q-card-section class="text-subtitle2 q-pb-xs">{{ t('Destination') }}</q-card-section>
              <q-card-section class="q-pt-none q-gutter-sm">
                <q-select
                  v-model="form.restoreclient"
                  :options="restoreClientOptions"
                  :label="t('Restore to Client')"
                  outlined dense emit-value map-options
                  :loading="loadingClients"
                  :disable="!sourceDirector"
                  data-testid="restore-target-client"
                />
                <q-select
                  v-model="form.restorejob"
                  :options="restoreJobOptions"
                  :label="t('Restore Job')"
                  outlined dense emit-value map-options
                  :loading="loadingRestoreJobs"
                  :disable="!sourceDirector"
                  data-testid="restore-job"
                />
                <q-input
                  v-model="form.where"
                  :label="t('Restore to (Where)')"
                  outlined dense
                  placeholder="/ or /tmp/bareos-restores"
                  data-testid="restore-where"
                />
                <q-select
                  v-model="form.replace"
                  :options="replaceOptions"
                  :label="t('Replace Policy')"
                  outlined dense emit-value map-options
                  data-testid="restore-replace-policy"
                />
                <PluginRestoreInfoPanel
                  :plugin-restore-info="pluginRestoreInfo"
                  :plugin-hints="pluginHints"
                />
                <q-input
                  v-if="showPluginOptions"
                  v-model="form.pluginoptions"
                  :label="t('Plugin Options')"
                  type="textarea"
                  autogrow
                  outlined dense
                  :hint="pluginOptionsHint"
                  :placeholder="pluginOptionsPlaceholder"
                  data-testid="restore-plugin-options"
                />
              </q-card-section>
            </q-card>
          </div>
        </div>

        <!-- File Browser -->
        <q-card v-show="restoreStep === 2" flat bordered class="q-mb-md">
          <q-card-section class="panel-header q-py-xs q-px-md">
            <div class="row items-center justify-between">
                <span class="text-body2">{{ t('Browse Files') }}</span>
              <div class="row items-center q-gutter-sm">
                <span v-if="selectedFiles.size || selectedDirs.size" class="text-caption text-grey-5">
                  <q-icon name="description" size="14px" class="q-mr-xs" />
                  {{ selectedFiles.size }}
                  <q-icon name="folder" size="14px" class="q-mx-xs" />
                  {{ selectedDirs.size }}
                </span>
                <q-btn
                  flat dense round size="sm"
                  :icon="versionCheckEnabled ? 'history' : 'history_toggle_off'"
                  color="white"
                  :style="versionCheckEnabled ? '' : 'opacity:0.45'"
                  @click="toggleVersionCheck"
                >
                  <q-tooltip>{{
                    versionCheckEnabled
                      ? t('Version check enabled – click to disable (improves performance)')
                      : t('Version check disabled – click to enable')
                  }}</q-tooltip>
                </q-btn>
                <q-spinner v-if="loadingBrowser && !browserReady" size="20px" color="primary" />
              </div>
            </div>
          </q-card-section>

          <!-- Breadcrumbs -->
          <q-card-section v-if="browserReady" class="q-py-sm q-px-md">
            <div class="row items-center q-gutter-xs text-caption">
              <q-icon name="storage" size="16px" color="grey-7" />
              <template v-for="(crumb, i) in navStack" :key="i">
                <q-btn
                  flat dense no-caps size="sm"
                  :label="crumb.label"
                  :class="i === navStack.length - 1 ? 'text-dark text-weight-medium' : 'text-primary'"
                  class="q-px-xs"
                  @click="navigateTo(i)"
                />
                <q-icon v-if="i < navStack.length - 1" name="chevron_right" size="14px" color="grey-7" />
              </template>
            </div>
          </q-card-section>

          <!-- Browser table -->
          <template v-if="browserReady">
            <q-table
              :rows="currentEntries"
              :columns="browserCols"
              row-key="key"
              flat dense
              ref="restoreBrowserTable"
              :loading="loadingBrowser"
              :pagination="{ rowsPerPage: 200, sortBy: 'name' }"
              style="min-height: 260px"
              data-testid="restore-browser"
            >
              <template #header-cell-sel="props">
                <q-th :props="props" style="width:36px">
                  <q-checkbox
                    dense size="sm"
                    :model-value="allCurrentSelected"
                    @update:model-value="toggleSelectAll"
                  />
                </q-th>
              </template>
              <template #body="props">
                <q-tr :props="props">
                  <q-td style="width:36px">
                    <q-checkbox
                      dense size="sm"
                      :model-value="isSelected(props.row)"
                      @update:model-value="(v) => toggleItem(props.row, v)"
                    />
                  </q-td>
                  <q-td style="width:28px">
                    <q-icon
                      :name="props.row.isDir ? 'folder' : fileIcon(props.row.name)"
                      :color="props.row.isDir ? 'amber-6' : 'blue-grey-4'"
                      size="18px"
                    />
                  </q-td>
                  <q-td>
                    <span
                      v-if="props.row.isDir"
                      class="cursor-pointer text-primary"
                      @click="navigateInto(props.row)"
                    >{{ props.row.name }}</span>
                    <span v-else>{{ props.row.name }}</span>
                    <template v-if="!props.row.isDir">
                      <q-btn
                        v-if="hasMultipleVersions(props.row.fileId)"
                        flat dense round size="xs"
                        :color="hasVersionOverride(props.row.fileId) ? 'orange' : 'grey-5'"
                        icon="history"
                        class="q-ml-xs"
                        @click.stop="openVersions(props.row)"
                      >
                        <q-tooltip>{{
                          hasVersionOverride(props.row.fileId)
                            ? 'Specific version selected – click to change'
                            : `Browse file versions – ${versionCount(props.row.fileId)} available`
                        }}</q-tooltip>
                      </q-btn>
                    </template>
                  </q-td>
                  <q-td class="text-caption text-grey-6 text-mono" style="width:90px">
                    {{ props.row.mode }}
                  </q-td>
                  <q-td class="text-caption text-grey-6" style="width:80px">
                    {{ props.row.user }}
                  </q-td>
                  <q-td class="text-caption text-grey-6" style="width:80px">
                    {{ props.row.group }}
                  </q-td>
                  <q-td class="text-right text-caption text-grey-6" style="width:90px">
                    {{ props.row.isDir ? '' : formatBytes(props.row.size) }}
                  </q-td>
                  <q-td class="text-caption text-grey-6" style="width:160px">
                    {{ props.row.mtime ? formatMtime(props.row.mtime) : '' }}
                  </q-td>
                </q-tr>
              </template>
            </q-table>
          </template>
          <template v-else>
            <div class="text-center text-grey q-py-xl">
              <template v-if="browserPlaceholder === 'error'">
                <q-icon name="error_outline" size="48px" color="negative" /><br />
                <div class="text-caption text-negative q-mt-sm q-mb-md">{{ browserError }}</div>
                <q-btn flat dense color="primary" :label="t('Retry')" icon="refresh" @click="retryBrowser" :loading="loadingBrowser" />
              </template>
              <template v-else-if="browserPlaceholder === 'loading'">
                <q-spinner size="48px" color="primary" /><br />
                <span class="text-caption q-mt-sm">{{ t('Loading file list...') }}</span>
              </template>
              <template v-else>
                <q-icon name="folder_open" size="48px" /><br />
                <span class="text-caption q-mt-sm">{{ t('Select a client and backup job above to browse files') }}</span>
              </template>
            </div>
          </template>
        </q-card>

        <q-markup-table v-if="restoreStep === 4" dense flat bordered class="q-mb-md">
          <tbody>
            <tr v-for="row in restoreConfirmSummaryRows" :key="row.label">
              <td class="text-weight-medium">{{ row.label }}</td>
              <td>{{ row.value }}</td>
            </tr>
          </tbody>
        </q-markup-table>

        <!-- Action row -->
        <div class="row items-center q-gutter-sm">
          <q-btn v-if="restoreStep > 1" flat :label="t('Back')" @click="restoreStep--" />
          <q-btn v-if="restoreStep < 4" color="primary" :label="t('Next')"
            :disable="!canAdvanceRestoreStep" data-testid="restore-next" @click="restoreStep++" />
          <q-btn
            v-if="restoreStep === 4"
            color="primary" :label="t('Restore')" icon="restore"
            :disable="!canRestore"
            :loading="loadingRestore"
            data-testid="restore-submit"
            @click="openRestoreConfirmDialog"
          />
          <q-btn flat :label="t('Reset')" @click="resetAll" />
          <q-space />
          <span v-if="!canRestore && form.jobid" class="text-caption text-grey-6">
            {{ t('Select at least one file or folder to restore') }}
          </span>
        </div>

        <!-- Result banner -->
        <q-banner
          v-if="restoreResult"
          :class="restoreResult.ok ? 'bg-positive text-white' : 'bg-negative text-white'"
          class="q-mt-md"
          rounded
          data-testid="restore-result"
        >
          <template #avatar>
            <q-icon :name="restoreResult.ok ? 'check_circle' : 'error'" />
          </template>
          {{ restoreResult.message }}
          <template v-if="restoreResult.jobid" #action>
            <router-link
              :to="{
                name: 'job-details',
                params: { id: restoreResult.jobid },
                query: buildRestoreJobDetailsQuery(),
              }"
              class="text-white"
            >
              {{ t('View Job') }} {{ restoreResult.jobid }}
            </router-link>
          </template>
        </q-banner>

        <q-card
          v-if="commandLogVisible"
          flat
          bordered
          class="bareos-panel q-mt-md"
        >
          <q-card-section class="row items-center q-pb-sm">
            <div class="col">
              <div class="text-subtitle1">{{ commandLogTitle || t('Command output') }}</div>
              <div class="text-caption text-grey-7 command-log-command">{{ commandLogCommand }}</div>
              <div v-if="commandStatusSummary" class="text-caption text-grey-7 q-mt-xs">
                {{ commandStatusSummary }}
              </div>
            </div>
            <q-badge
              v-if="commandRunning"
              :color="commandStatusColor"
              class="q-mr-sm"
            >
              <q-spinner size="14px" class="q-mr-xs" />
              {{ commandStatusLabel }}
            </q-badge>
            <q-badge v-else :color="commandStatusColor" class="q-mr-sm">{{ commandStatusLabel }}</q-badge>
            <q-btn
              flat
              round
              dense
              icon="delete_sweep"
              :disable="commandRunning"
              :title="t('Clear')"
              @click="clearCommandLog"
            />
          </q-card-section>
          <q-separator />
          <q-card-section class="q-pa-none">
            <q-scroll-area ref="commandLogScroll" style="height:220px">
              <pre class="command-log-text">{{ commandLogText }}</pre>
            </q-scroll-area>
          </q-card-section>
        </q-card>

      </q-card-section>
    </q-card>
  </q-page>

  <q-dialog
    v-model="confirmRestoreDialog"
    :persistent="confirmRestoreSubmitting || loadingRestore"
  >
    <q-card style="min-width: min(720px, 95vw);">
      <q-card-section class="row items-center">
        <div class="text-h6">{{ t('Confirm restore job submit') }}</div>
      </q-card-section>
      <q-card-section class="q-pt-none">
        <div class="q-mb-sm">
          {{ t('A restore job with the parameters given below will be scheduled.') }}
        </div>
        <q-markup-table dense flat bordered>
          <tbody>
            <tr v-for="row in restoreConfirmSummaryRows" :key="row.label">
              <td class="text-weight-medium" style="width: 45%;">{{ row.label }}</td>
              <td>{{ row.value }}</td>
            </tr>
          </tbody>
        </q-markup-table>
      </q-card-section>
      <q-card-actions align="right">
        <q-btn
          flat
          :label="t('Cancel')"
          :disable="confirmRestoreSubmitting || loadingRestore"
          @click="confirmRestoreDialog = false"
        />
        <q-btn
          color="primary"
          :label="t('OK')"
          :loading="confirmRestoreSubmitting || loadingRestore"
          :disable="!canRestore || confirmRestoreSubmitting || loadingRestore"
          @click="confirmRestoreAndRun"
        />
      </q-card-actions>
    </q-card>
  </q-dialog>

  <!-- File Versions Dialog -->
  <q-dialog
    v-model="versionsDialog.open"
    :maximized="$q.screen.lt.sm"
    transition-show="slide-up"
    transition-hide="slide-down"
  >
    <q-card class="versions-dialog-card">
      <q-card-section class="panel-header row items-center">
        <span class="versions-dialog__title">{{ t('Versions of') }} {{ versionsDialog.fname }}</span>
        <q-space />
        <q-btn flat round dense icon="close" color="white" v-close-popup />
      </q-card-section>
      <q-card-section>
        <div v-if="versionsDialog.error" class="text-negative">{{ versionsDialog.error }}</div>
        <div v-else-if="versionsDialog.loading" class="text-center text-grey q-py-xl">
          <q-spinner size="48px" color="primary" /><br />
          <span class="text-caption q-mt-sm">{{ t('Loading file list...') }}</span>
        </div>
        <q-table
          v-else
          flat dense
          :rows="versionsDialog.versions"
          :columns="versionsCols"
          row-key="fileid"
          hide-pagination
          :rows-per-page-options="[0]"
          :grid="$q.screen.lt.sm"
        >
          <template #item="props">
            <div class="col-12">
              <q-card
                flat
                bordered
                class="versions-dialog__card cursor-pointer"
                :class="versionsDialog.selectedFileId === props.row.fileid ? 'versions-dialog__card--selected' : ''"
                @click="selectVersion(props.row)"
              >
                <q-card-section class="q-py-sm q-px-md">
                  <div class="row items-start no-wrap q-gutter-sm">
                    <q-radio
                      dense
                      :model-value="versionsDialog.selectedFileId"
                      :val="props.row.fileid"
                      @update:model-value="selectVersion(props.row)"
                    />
                    <div class="col">
                      <div class="row justify-between items-center q-col-gutter-sm">
                        <div class="col-auto text-weight-medium">
                          {{ t('Job ID') }} {{ props.row.jobid }}
                        </div>
                        <div class="col-auto text-caption text-grey-7">
                          {{ formatBytes(props.row.stat?.size ?? 0) }}
                        </div>
                      </div>
                      <div class="text-caption text-grey-7 q-mt-xs">
                        {{ formatMtime(props.row.stat?.mtime) }}
                      </div>
                      <div class="text-caption q-mt-sm">
                        <span class="text-grey-7">{{ t('Volume') }}:</span>
                        <span class="versions-dialog__value">{{ props.row.volumename || '—' }}</span>
                      </div>
                      <div class="text-caption q-mt-xs">
                        <span class="text-grey-7">{{ t('MD5') }}:</span>
                        <span class="versions-dialog__value versions-dialog__value--break">
                          {{ props.row.md5 || '—' }}
                        </span>
                      </div>
                    </div>
                  </div>
                </q-card-section>
              </q-card>
            </div>
          </template>
          <template #body="props">
            <q-tr
              :props="props"
              :class="versionsDialog.selectedFileId === props.row.fileid ? 'bg-blue-1' : ''"
              class="cursor-pointer"
              @click="selectVersion(props.row)"
            >
              <q-td>
                <q-radio
                  dense
                  :model-value="versionsDialog.selectedFileId"
                  :val="props.row.fileid"
                  @update:model-value="selectVersion(props.row)"
                />
              </q-td>
              <q-td>{{ props.row.jobid }}</q-td>
              <q-td>{{ formatMtime(props.row.stat?.mtime) }}</q-td>
              <q-td class="text-right">{{ formatBytes(props.row.stat?.size ?? 0) }}</q-td>
              <q-td>{{ props.row.volumename }}</q-td>
              <q-td>{{ props.row.md5 }}</q-td>
            </q-tr>
          </template>
        </q-table>
      </q-card-section>
      <q-card-actions align="right">
        <q-btn flat :label="t('Cancel')" v-close-popup />
        <q-btn
          color="primary" :label="t('Use this version')"
          :disable="versionsDialog.selectedFileId === null"
          @click="applyVersion"
          v-close-popup
        />
      </q-card-actions>
    </q-card>
  </q-dialog>

</template>

<script setup>
import { ref, computed, watch, onMounted, nextTick } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { useQuasar } from 'quasar'
import { directorCollection } from '../composables/useDirectorFetch.js'
import { fetchAggregatedClients } from '../composables/clientsAggregate.js'
import { useDirectorScope } from '../composables/useDirectorScope.js'
import { useAuthStore } from '../stores/auth.js'
import { useDirectorStore } from '../stores/director.js'
import { useSettingsStore } from '../stores/settings.js'
import { formatBytes } from '../mock/index.js'
import { quoteDirectorString } from '../utils/directorStrings.js'
import {
  buildRestoreBackupOption,
  buildRestoreBvfsRestoreCommand,
  buildRestoreBvfsJobidsCommand,
  canNavigateRestoreBrowser,
  buildRestoreSourceQuery,
  buildRestorePluginFilesetMap,
  buildRestorePluginFilesetDetails,
  decorateRestoreBackupsWithPluginJobs,
  filterRestoreVersionsByJobids,
  getRestoreVersionsLookupJobId,
  getRestorePluginInfo,
  getRestorePluginHints,
  getRestoreBrowserPlaceholder,
  areRestoreEntriesSelected,
  toggleRestoreEntriesSelection,
  normaliseRestoreToggle,
  pushRestoreBreadcrumb,
  resolveRestoreBackupOption,
  resolveRestoreSourceClient,
  resolveRestoreSourceDirector,
  shouldShowRestorePluginOptions,
  truncateRestoreBreadcrumbs,
} from '../utils/restore.js'
import { buildJobDetailsQuery } from '../utils/jobs.js'
import DirectorErrorsBanner from '../components/DirectorErrorsBanner.vue'
import JobLevelBadge from '../components/JobLevelBadge.vue'
import PluginRestoreInfoPanel from '../components/PluginRestoreInfoPanel.vue'

const auth = useAuthStore()
const director = useDirectorStore()
const settings = useSettingsStore()
const route    = useRoute()
const router   = useRouter()
const $q       = useQuasar()
const { t } = useI18n()
const restoreStep = ref(1)
const restoreStepLabels = computed(() => [
  t('Source'), t('Browse Files'), t('Destination'), t('Review'),
])

// ── Form state ──────────────────────────────────────────────────────────────
const form = ref({
  client:        '',
  restoreclient: '',
  restorejob:    '',
  jobid:         null,
  where:         '/tmp/bareos-restores',
  replace:       'Always',
  pluginoptions: '',
  mergeJobs:     true,
  mergeFilesets: true,
})

const sourceClientKey = ref('')
const sourceTupleKey = ref('')
const sourceFileset = ref('')
const restoreSources = ref([])
const loadingSources = ref(false)
let sourceLoadRequest = 0

const {
  directorOptions,
  selectedDirectorsModel,
  activeDirectors,
  isCommonScope: isCommonRestore,
  scopeLabel: restoreScopeLabel,
  syncSelectedDirectors,
  ensureScopeDirector,
} = useDirectorScope({ t })

const commonSourceDirector = ref('')
const commonSourceDirectorOptions = computed(() => (
  activeDirectors.value.map(value => ({ label: value, value }))
))

const replaceOptions = computed(() => [
  { label: t('Always'), value: 'Always' },
  { label: t('If Newer'), value: 'IfNewer' },
  { label: t('If Older'), value: 'IfOlder' },
  { label: t('Never'), value: 'Never' },
])

// ── Clients ─────────────────────────────────────────────────────────────────
const sourceClients   = ref([])
const restoreClients  = ref([])
const directorErrors  = ref([])
const loadingClients = ref(false)

const selectedSourceClient = computed(() => (
  sourceClients.value.find(client => client.scopeKey === sourceClientKey.value) ?? null
))
const sourceDirector = computed(() => (
  selectedSourceClient.value?.director
    ?? (isCommonRestore.value ? commonSourceDirector.value : null)
    ?? (activeDirectors.value.length === 1 ? activeDirectors.value[0] : null)
))
const sourceClientName = computed(() => selectedSourceClient.value?.name ?? '')

const sourceOptions = computed(() => restoreSources.value.map(source => ({
  label: `${source.fileset}@${source.client}`,
  value: JSON.stringify([source.client, source.fileset]),
})))

const restoreClientOptions = computed(() =>
  restoreClients.value.map(client => ({ label: client.name, value: client.name }))
)

async function ensureSelectedSourceDirector() {
  await ensureScopeDirector(sourceDirector.value)
}

function buildRestoreJobDetailsQuery() {
  return buildJobDetailsQuery({
    director: sourceDirector.value,
    restoreClient: sourceClientName.value,
    restoreDirector: sourceDirector.value,
    restoreJobid: form.value.jobid,
  })
}

function extractQueuedJobId(value) {
  if (value == null) {
    return null
  }

  if (typeof value === 'number' && Number.isFinite(value)) {
    return String(value)
  }

  if (typeof value === 'string') {
    const match = value.match(/jobid["=: ]+("?)(\d+)/i)
      ?? value.match(/queued[^0-9]*(\d+)/i)
    return match ? match[2] ?? match[1] : null
  }

  if (Array.isArray(value)) {
    for (const entry of value) {
      const nested = extractQueuedJobId(entry)
      if (nested) {
        return nested
      }
    }
    return null
  }

  if (typeof value === 'object') {
    for (const [key, nestedValue] of Object.entries(value)) {
      if (/jobid/i.test(key)) {
        const direct = extractQueuedJobId(nestedValue)
        if (direct) {
          return direct
        }
      }
    }

    for (const nestedValue of Object.values(value)) {
      const nested = extractQueuedJobId(nestedValue)
      if (nested) {
        return nested
      }
    }
  }

  return null
}

async function syncRouteToSourceSelection() {
  const query = buildRestoreSourceQuery(route.query, {
    clientName: sourceClientName.value,
    directorName: sourceDirector.value,
    jobid: form.value.jobid,
    mergeJobs: form.value.mergeJobs,
    mergeFilesets: form.value.mergeFilesets,
  })

  const currentClient = typeof route.query.client === 'string' ? route.query.client : undefined
  const currentDirector = typeof route.query.director === 'string' ? route.query.director : undefined
  const currentJobid = typeof route.query.jobid === 'string' ? route.query.jobid : undefined
  const currentMergeJobs = typeof route.query.mergejobs === 'string' ? route.query.mergejobs : undefined
  const currentMergeFilesets = typeof route.query.mergefilesets === 'string' ? route.query.mergefilesets : undefined

  if (
    currentClient === query.client
    && currentDirector === query.director
    && currentJobid === query.jobid
    && currentMergeJobs === query.mergejobs
    && currentMergeFilesets === query.mergefilesets
  ) {
    return
  }

  await router.replace({
    path: route.path,
    query,
  })
}

async function applyRouteSourceSelection() {
  const qClient = typeof route.query.client === 'string' ? route.query.client : ''
  const qDirector = typeof route.query.director === 'string' ? route.query.director : ''
  const qJobid = typeof route.query.jobid === 'string' ? route.query.jobid : ''
  form.value.mergeJobs = normaliseRestoreToggle(route.query.mergejobs, true)
  form.value.mergeFilesets = form.value.mergeJobs
    ? normaliseRestoreToggle(route.query.mergefilesets, true)
    : false
  const resolvedDirector = resolveRestoreSourceDirector(activeDirectors.value, qDirector)

  if (resolvedDirector) {
    commonSourceDirector.value = resolvedDirector
  } else {
    syncCommonSourceDirector()
  }

  if (qClient) {
    const resolvedClient = resolveRestoreSourceClient(sourceClients.value, {
      clientName: qClient,
      directorName: resolvedDirector,
      currentDirector: auth.user?.director || settings.directorName,
    })

    if (resolvedClient) {
      if (sourceClientKey.value !== resolvedClient.scopeKey) {
        sourceFileset.value = ''
        sourceTupleKey.value = ''
        sourceClientKey.value = resolvedClient.scopeKey
        await onClientChange(resolvedClient.scopeKey)
      }
      if (qJobid) {
        const nextJobid = Number(qJobid)
        const selectedBackup = backups.value.find(backup => Number(backup.jobid) === nextJobid)
        if (selectedBackup?.fileset) {
          sourceFileset.value = selectedBackup.fileset
          sourceTupleKey.value = JSON.stringify([resolvedClient.name, selectedBackup.fileset])
        }
        if (form.value.jobid !== nextJobid) {
          form.value.jobid = nextJobid
          await initBrowser()
        }
      } else if (form.value.jobid !== null) {
        form.value.jobid = null
        browserReady.value = false
        clearBrowserState()
      }
      return
    }
  }

  if (sourceClientKey.value || form.value.client || form.value.jobid !== null) {
    sourceClientKey.value = ''
    clearSelectedSourceData()
  }

  if (sourceDirector.value) {
    await Promise.all([
      loadRestoreClients(),
      loadRestoreJobs(),
    ])
  } else {
    restoreClients.value = []
    restoreJobs.value = []
    form.value.restoreclient = ''
    form.value.restorejob = ''
  }
}

function syncCommonSourceDirector() {
  if (!isCommonRestore.value) {
    commonSourceDirector.value = ''
    return
  }

  const validDirectors = activeDirectors.value
  if (!validDirectors.length) {
    commonSourceDirector.value = ''
    return
  }

  const selectedDirector = selectedSourceClient.value?.director
  if (selectedDirector && validDirectors.includes(selectedDirector)) {
    commonSourceDirector.value = selectedDirector
    return
  }

  if (validDirectors.includes(commonSourceDirector.value)) {
    return
  }

  commonSourceDirector.value = validDirectors[0]
}

function clearSelectedSourceData({ keepRestoreClient = false } = {}) {
  backupRequest++
  loadingBackups.value = false
  form.value.client = ''
  sourceTupleKey.value = ''
  sourceFileset.value = ''
  form.value.jobid = null
  form.value.restorejob = ''
  if (!keepRestoreClient) {
    form.value.restoreclient = ''
  }
  backups.value = []
  restoreJobs.value = []
  browserReady.value = false
  clearBrowserState()
}

async function loadClients() {
  loadingClients.value = true
  directorErrors.value = []
  try {
    if (activeDirectors.value.length === 0) {
      sourceClients.value = []
      restoreClients.value = []
      sourceClientKey.value = ''
      clearSelectedSourceData()
      return
    }

    if (isCommonRestore.value) {
      const credentials = auth.getCredentials()
      if (!credentials?.password) {
        throw new Error(t('Not logged in.'))
      }

      const result = await fetchAggregatedClients(credentials, activeDirectors.value)
      sourceClients.value = result.clients
      directorErrors.value = result.directorErrors
    } else {
      const currentDirector = activeDirectors.value[0]
      await ensureScopeDirector(currentDirector)
      const r = await director.call('list clients')
      sourceClients.value = directorCollection(r?.clients)
        .map(client => ({
          ...client,
          director: currentDirector,
          scopeKey: `${currentDirector}:${client.name}`,
        }))
        .sort((left, right) => String(left.name ?? '').localeCompare(String(right.name ?? '')))
      restoreClients.value = sourceClients.value
    }

    if (!sourceClients.value.some(client => client.scopeKey === sourceClientKey.value)) {
      sourceClientKey.value = ''
      clearSelectedSourceData()
    }
  } catch (error) {
    sourceClients.value = []
    restoreClients.value = []
    sourceClientKey.value = ''
    clearSelectedSourceData()
    $q.notify({ type: 'negative', message: error.message || t('Failed to load clients.') })
  } finally {
    loadingClients.value = false
  }
}

// ── Restore jobs ─────────────────────────────────────────────────────────────
const restoreJobs        = ref([])
const loadingRestoreJobs = ref(false)
let restoreJobsRequest = 0
let restoreClientsRequest = 0

const restoreJobOptions = computed(() =>
  restoreJobs.value.map(j => ({ label: j.name, value: j.name }))
)

async function loadRestoreJobs() {
  const request = ++restoreJobsRequest
  const scope = sourceDirector.value
  if (!scope) {
    restoreJobs.value = []
    form.value.restorejob = ''
    loadingRestoreJobs.value = false
    return
  }

  loadingRestoreJobs.value = true
  try {
    await ensureScopeDirector(scope)
    if (request !== restoreJobsRequest || scope !== sourceDirector.value) return
    const r = await director.call('.jobs type=R')
    if (request !== restoreJobsRequest || scope !== sourceDirector.value) return
    restoreJobs.value = directorCollection(r?.jobs)
    if (!restoreJobs.value.some(job => job.name === form.value.restorejob)) {
      form.value.restorejob = ''
    }
    if (restoreJobs.value.length && !form.value.restorejob) {
      form.value.restorejob = restoreJobs.value[0].name
    }
  } catch (error) {
    if (request === restoreJobsRequest && scope === sourceDirector.value) {
      restoreJobs.value = []
      form.value.restorejob = ''
      $q.notify({ type: 'negative', message: error.message || t('Failed to load restore jobs.') })
    }
  } finally {
    if (request === restoreJobsRequest) loadingRestoreJobs.value = false
  }
}

async function loadRestoreClients() {
  const request = ++restoreClientsRequest
  const scope = sourceDirector.value
  if (!scope) {
    restoreClients.value = []
    form.value.restoreclient = ''
    return
  }

  try {
    await ensureScopeDirector(scope)
    if (request !== restoreClientsRequest || scope !== sourceDirector.value) return
    const r = await director.call('list clients')
    if (request !== restoreClientsRequest || scope !== sourceDirector.value) return
    restoreClients.value = directorCollection(r?.clients)
      .map(client => ({
        ...client,
        director: scope,
        scopeKey: `${scope}:${client.name}`,
      }))
      .sort((left, right) => String(left.name ?? '').localeCompare(String(right.name ?? '')))
    if (!restoreClients.value.some(client => client.name === form.value.restoreclient)) {
      form.value.restoreclient = sourceClientName.value || ''
    }
  } catch (error) {
    if (request === restoreClientsRequest && scope === sourceDirector.value) {
      restoreClients.value = []
      form.value.restoreclient = ''
      $q.notify({ type: 'negative', message: error.message || t('Failed to load restore clients.') })
    }
  }
}

// ── Backups for selected client ──────────────────────────────────────────────
const backups        = ref([])
const loadingBackups = ref(false)
const pluginFilesets = ref(new Map())
let backupRequest = 0

const backupOptions = computed(() =>
  backups.value
    .filter(backup => !sourceFileset.value || backup.fileset === sourceFileset.value)
    .map(backup => buildRestoreBackupOption(backup, { formatBytes }))
)
const selectedBackupOption = computed(() => (
  resolveRestoreBackupOption(backupOptions.value, form.value.jobid)
))
const showPluginOptions = computed(() => shouldShowRestorePluginOptions({
  backups: backups.value,
  selectedJobId: form.value.jobid,
  mergedJobids: mergedJobids.value,
  mergeJobs: form.value.mergeJobs,
}))
const pluginRestoreInfo = computed(() => getRestorePluginInfo({
  backups: backups.value,
  pluginFilesets: pluginFilesets.value,
  selectedJobId: form.value.jobid,
  mergedJobids: mergedJobids.value,
  mergeJobs: form.value.mergeJobs,
}))
const pluginHints = computed(() => getRestorePluginHints(pluginRestoreInfo.value))
const pluginOptionsPlaceholder = computed(() => {
  const example = pluginHints.value[0]?.example
  if (example) {
    return `e.g. ${example}`
  }

  if (pluginRestoreInfo.value?.optionKeys?.length > 0) {
    return `e.g. ${pluginRestoreInfo.value.optionKeys.slice(0, 2).map(key => `${key}=...`).join(':')}`
  }

  return 'e.g. option=value:other=value'
})
const pluginOptionsHint = computed(() => {
  if (!pluginRestoreInfo.value) {
    return ''
  }

  if (pluginHints.value.length > 0) {
    return 'Enter the raw Bareos pluginoptions string. The option table above is a best-effort frontend hint.'
  }

  if (pluginRestoreInfo.value.optionKeys.length > 0) {
    return `Detected backup definition options: ${pluginRestoreInfo.value.optionKeys.join(', ')}`
  }

  return 'Enter the restore plugin options string expected by the plugin.'
})

async function loadRestoreSources() {
  const request = ++sourceLoadRequest
  const scope = isCommonRestore.value ? commonSourceDirector.value : activeDirectors.value[0]
  restoreSources.value = []
  if (!scope) {
    loadingSources.value = false
    return
  }

  loadingSources.value = true
  try {
    await ensureScopeDirector(scope)
    if (request !== sourceLoadRequest) return
    const result = await director.call('.restoresources')
    if (request !== sourceLoadRequest) return
    restoreSources.value = directorCollection(result?.restoresources)
      .filter(source => source.client && source.fileset)
  } catch (error) {
    if (request === sourceLoadRequest) {
      $q.notify({ type: 'negative', message: error.message || t('Failed to load backup sources.') })
    }
  } finally {
    if (request === sourceLoadRequest) loadingSources.value = false
  }
}

async function onSourceChange(key) {
  const source = restoreSources.value.find(item => JSON.stringify([item.client, item.fileset]) === key)
  const scope = isCommonRestore.value ? commonSourceDirector.value : activeDirectors.value[0]
  const client = sourceClients.value.find(item => item.name === source?.client && item.director === scope)
  if (!client || !source) {
    sourceClientKey.value = ''
    clearSelectedSourceData()
    return
  }
  sourceFileset.value = source.fileset
  sourceClientKey.value = client.scopeKey
  await onClientChange(client.scopeKey)
}

async function onClientChange(clientName) {
  const request = ++backupRequest
  loadingBackups.value = false
  form.value.jobid = null
  browserReady.value = false
  clearBrowserState()
  backups.value = []
  pluginFilesets.value = new Map()

  const selectedClient = sourceClients.value.find(client => client.scopeKey === clientName) ?? null
  form.value.client = selectedClient?.name ?? ''
  form.value.restoreclient = selectedClient?.name ?? ''
  if (selectedClient?.director && selectedClient.director !== commonSourceDirector.value) {
    commonSourceDirector.value = selectedClient.director
  }

  if (!selectedClient) {
    if (sourceDirector.value) {
      await Promise.all([
        loadRestoreClients(),
        loadRestoreJobs(),
      ])
    } else {
      restoreClients.value = []
      restoreJobs.value = []
      form.value.restorejob = ''
    }
    return
  }

  await Promise.all([
    loadRestoreClients(),
    loadRestoreJobs(),
  ])
  if (request !== backupRequest || clientName !== sourceClientKey.value) return
  await loadBackups(selectedClient)
}

async function loadBackups(client) {
  const request = ++backupRequest
  loadingBackups.value = true
  try {
    await ensureScopeDirector(client.director)
    if (request !== backupRequest) return
    const [r, filesets] = await Promise.all([
      director.call(`llist jobs client=${quoteDirectorString(client.name)} jobtype=B jobstatus=T,W`),
      director.call('list filesets'),
    ])
    if (request !== backupRequest) return
    const pluginFilesetFlags = buildRestorePluginFilesetMap(filesets?.filesets)
    pluginFilesets.value = buildRestorePluginFilesetDetails(filesets?.filesets)
    backups.value = decorateRestoreBackupsWithPluginJobs(
      directorCollection(r?.jobs),
      pluginFilesetFlags
    )
      .sort((a, b) => Number(b.jobid) - Number(a.jobid))
  } catch (error) {
    if (request === backupRequest) {
      backups.value = []
      pluginFilesets.value = new Map()
      $q.notify({ type: 'negative', message: error.message || t('Failed to load backups.') })
    }
  } finally {
    if (request === backupRequest) loadingBackups.value = false
  }
}

// ── BVFS browser ─────────────────────────────────────────────────────────────
const browserReady    = ref(false)
const loadingBrowser  = ref(false)
const browserError    = ref('')
const mergedJobids    = ref('')  // comma-separated job IDs for BVFS commands
let browserRequest = 0
let failedDirectory = null

// Navigation breadcrumb stack:  [{ label, pathId }]  pathId=null means root (path='')
const navStack = ref([{ label: '/', pathId: null }])

// Current directory contents: mixed dirs + files
const currentEntries = ref([])
const restoreBrowserTable = ref(null)
const currentPageEntries = computed(
  () => restoreBrowserTable.value?.computedRows ?? []
)
const browserPlaceholder = computed(() => getRestoreBrowserPlaceholder({
  browserError: browserError.value,
  loadingBrowser: loadingBrowser.value,
  hasSelectedJob: !!form.value.jobid,
}))

// Selection: Map<key, {FileId or PathId, name, isDir}>
const selectedFiles = ref(new Map())  // key = FileId
const selectedDirs  = ref(new Map())  // key = PathId

const browserCols = computed(() => [
  { name: 'sel',   label: '',            field: 'sel',   align: 'center', style: 'width:36px' },
  { name: 'icon',  label: '',            field: 'isDir', align: 'center', style: 'width:28px' },
  { name: 'name',  label: t('Name'),     field: 'name',  align: 'left',   sortable: true },
  { name: 'mode',  label: t('Mode'),     field: 'mode',  align: 'left',   style: 'width:90px', sortable: true },
  { name: 'user',  label: t('User'),     field: 'user',  align: 'left',   style: 'width:80px', sortable: true },
  { name: 'group', label: t('Group'),    field: 'group', align: 'left',   style: 'width:80px', sortable: true },
  { name: 'size',  label: t('Size'),     field: 'size',  align: 'right',  style: 'width:90px', sortable: true },
  { name: 'mtime', label: t('Modified'), field: 'mtime', align: 'left',   style: 'width:160px', sortable: true },
])

async function initBrowser() {
  if (!form.value.jobid) return
  clearBrowserState()
  const request = ++browserRequest
  failedDirectory = null
  loadingBrowser.value = true
  browserReady.value   = false
  browserError.value   = ''
  try {
    await ensureSelectedSourceDirector()
    const command = buildRestoreBvfsJobidsCommand(form.value.jobid, {
      mergeJobs: form.value.mergeJobs,
      mergeFilesets: form.value.mergeFilesets,
    })
    const gjr = command ? await director.call(command) : null
    if (request !== browserRequest) return
    const ids = directorCollection(gjr?.jobids).map(j => j.id).filter(Boolean).join(',')
    if (command && !ids) throw new Error(t('Failed to resolve backup chain.'))
    mergedJobids.value = command ? ids : String(form.value.jobid)
    await director.call(`.bvfs_update jobid=${mergedJobids.value}`)
    if (request !== browserRequest) return

    navStack.value = [{ label: '/', pathId: null }]
    failedDirectory = { pathId: null, stack: navStack.value }
    await fetchDir(null, request)
    if (request !== browserRequest) return
    failedDirectory = null
    browserReady.value = true
  } catch (e) {
    if (request === browserRequest) browserError.value = e.message || t('Failed to load file tree')
  } finally {
    if (request === browserRequest) loadingBrowser.value = false
  }
}

async function fetchDir(pathId, request) {
  await ensureSelectedSourceDirector()
  const jids = mergedJobids.value
  const pathArg = pathId != null ? `pathid=${pathId}` : 'path='
  const [drPrimary, frPrimary] = await Promise.all([
    director.call(`.bvfs_lsdirs jobid=${jids} ${pathArg} limit=2000`),
    director.call(`.bvfs_lsfiles jobid=${jids} ${pathArg} limit=2000`),
  ])

  let dr = drPrimary
  let fr = frPrimary

  const rootDirsEmpty = pathId == null && (!Array.isArray(dr?.directories) || dr.directories.length === 0)
  const rootFilesEmpty = pathId == null && (!Array.isArray(fr?.files) || fr.files.length === 0)

  if (rootDirsEmpty && rootFilesEmpty) {
    const [drFallback, frFallback] = await Promise.all([
      director.call(`.bvfs_lsdirs jobid=${jids} path=@ limit=2000`),
      director.call(`.bvfs_lsfiles jobid=${jids} path=@ limit=2000`),
    ])

    if (rootDirsEmpty && Array.isArray(drFallback?.directories) && drFallback.directories.length > 0) {
      dr = drFallback
    }
    if (rootFilesEmpty && Array.isArray(frFallback?.files) && frFallback.files.length > 0) {
      fr = frFallback
    }
  }

  if (request !== browserRequest) return
  const dirs  = (dr?.directories ?? [])
    .filter(d => d.name && d.name !== '.' && d.name !== '..' && d.name !== './' && d.name !== '../')
    .map(d => ({
      key:    `d-${d.pathid}`,
      isDir:  true,
      name:   d.name.endsWith('/') ? d.name : d.name + '/',
      pathId: d.pathid,
      fileId: d.fileid,
      mode:   formatMode(d.stat?.mode ?? 0),
      user:   d.stat?.user ?? '',
      group:  d.stat?.group ?? '',
      size:   0,
      mtime:  d.stat?.mtime ?? 0,
    }))
  const files = (fr?.files ?? [])
    .map(f => ({
      key:    `f-${f.fileid}`,
      isDir:  false,
      name:   f.name,
      pathId: f.pathid,
      fileId: f.fileid,
      mode:   formatMode(f.stat?.mode ?? 0),
      user:   f.stat?.user ?? '',
      group:  f.stat?.group ?? '',
      size:   f.stat?.size ?? 0,
      mtime:  f.stat?.mtime ?? 0,
    }))
  currentEntries.value = [...dirs, ...files]

  // Reset version counts for the new directory and check in background.
  versionCheckDirKey++
  fileHasVersions.value = new Map()
  fileVersionsCache.value = new Map()
  const dirKey = versionCheckDirKey
  checkVersionsInBackground(files, dirKey)
}

async function navigateInto(row) {
  if (!canNavigateRestoreBrowser({
    browserReady: browserReady.value,
    loadingBrowser: loadingBrowser.value,
  })) {
    return
  }

  const nextStack = pushRestoreBreadcrumb(navStack.value, {
    label: row.name,
    pathId: row.pathId,
  })
  await openDirectory(row.pathId, nextStack)
}

async function navigateTo(index) {
  if (!canNavigateRestoreBrowser({
    browserReady: browserReady.value,
    loadingBrowser: loadingBrowser.value,
  }) || index === navStack.value.length - 1) {
    return
  }

  const nextStack = truncateRestoreBreadcrumbs(navStack.value, index)
  const pathId = nextStack[nextStack.length - 1].pathId
  await openDirectory(pathId, nextStack)
}

async function reloadCurrentDir() {
  if (!canNavigateRestoreBrowser({
    browserReady: browserReady.value,
    loadingBrowser: loadingBrowser.value,
  })) {
    return
  }

  await openDirectory(navStack.value[navStack.value.length - 1].pathId, navStack.value)
}

async function openDirectory(pathId, stack) {
  const request = ++browserRequest
  failedDirectory = { pathId, stack }
  loadingBrowser.value = true
  browserReady.value = false
  browserError.value = ''
  try {
    await fetchDir(pathId, request)
    if (request !== browserRequest) return
    navStack.value = stack
    failedDirectory = null
    browserReady.value = true
  } catch (e) {
    if (request === browserRequest) browserError.value = e.message || t('Failed to load file tree')
  } finally {
    if (request === browserRequest) loadingBrowser.value = false
  }
}

async function retryBrowser() {
  if (failedDirectory) {
    await openDirectory(failedDirectory.pathId, failedDirectory.stack)
  } else {
    await initBrowser()
  }
}
// ── Selection helpers ─────────────────────────────────────────────────────────
function isSelected(row) {
  return row.isDir ? selectedDirs.value.has(row.pathId) : selectedFiles.value.has(row.fileId)
}

function toggleItem(row, value) {
  if (row.isDir) {
    if (value) selectedDirs.value.set(row.pathId, row.name)
    else        selectedDirs.value.delete(row.pathId)
  } else {
    if (value) selectedFiles.value.set(row.fileId, row.name)
    else        selectedFiles.value.delete(row.fileId)
  }
  // force reactivity
  selectedFiles.value = new Map(selectedFiles.value)
  selectedDirs.value  = new Map(selectedDirs.value)
}

const allCurrentSelected = computed(() => {
  return areRestoreEntriesSelected(currentPageEntries.value, isSelected)
})

function toggleSelectAll(value) {
  toggleRestoreEntriesSelection(currentPageEntries.value, value, toggleItem)
}

function clearSelection() {
  selectedFiles.value = new Map()
  selectedDirs.value  = new Map()
}

// ── Restore execution ──────────────────────────────────────────────────────────
const loadingRestore = ref(false)
const restoreResult  = ref(null)
const confirmRestoreDialog = ref(false)
const confirmRestoreSubmitting = ref(false)
const commandRunning = ref(false)
const commandLogVisible = ref(false)
const commandLogTitle = ref('')
const commandLogCommand = ref('')
const commandLogText = ref('')
const commandStatus = ref('idle')
const commandStatusPrompt = ref('')
const commandStatusMessage = ref('')
const commandLogScroll = ref(null)

const canRestore = computed(() =>
  !!form.value.jobid &&
  browserReady.value &&
  !loadingBrowser.value &&
  !!form.value.client &&
  !!form.value.restoreclient &&
  !!form.value.restorejob &&
  !!form.value.where.trim() &&
  (selectedFiles.value.size > 0 || selectedDirs.value.size > 0)
)
const canAdvanceRestoreStep = computed(() => {
  if (restoreStep.value === 1) {
    return !!sourceTupleKey.value && !!form.value.jobid && browserReady.value && !loadingBrowser.value
  }
  if (restoreStep.value === 2) {
    return browserReady.value && !loadingBrowser.value
      && (selectedFiles.value.size > 0 || selectedDirs.value.size > 0)
  }
  return canRestore.value
})

const restoreSelectedFilesCount = computed(() => selectedFiles.value.size)
const restoreSelectedDirectoriesCount = computed(() => selectedDirs.value.size)
const restoreVersionOverridesCount = computed(() => (
  [...selectedFiles.value.keys()].reduce((count, fileId) => {
    const override = fileVersionOverrides.value.get(fileId)
    return override != null && override !== fileId ? count + 1 : count
  }, 0)
))
const restoreEffectiveClient = computed(() => (
  form.value.restoreclient || form.value.client || '—'
))
const restorePluginOptionsSummary = computed(() => {
  const pluginOptions = form.value.pluginoptions?.trim() ?? ''
  return pluginOptions || '—'
})
const restoreConfirmSummaryRows = computed(() => {
  const rows = [
    { label: t('Client'), value: form.value.client || '—' },
    { label: t('Restore to client'), value: restoreEffectiveClient.value },
    { label: t('Replace files on client'), value: form.value.replace || '—' },
    { label: t('Restore location on client'), value: form.value.where || '—' },
    { label: t('Plugin Options'), value: restorePluginOptionsSummary.value },
    { label: t('Directories selected'), value: String(restoreSelectedDirectoriesCount.value) },
    { label: t('Files selected'), value: String(restoreSelectedFilesCount.value) },
  ]

  if (restoreVersionOverridesCount.value > 0) {
    rows.push({
      label: t('Files with version overrides'),
      value: String(restoreVersionOverridesCount.value),
    })
  }

  return rows
})

function openRestoreConfirmDialog() {
  if (!canRestore.value || confirmRestoreSubmitting.value || loadingRestore.value) {
    return
  }
  confirmRestoreDialog.value = true
}

async function confirmRestoreAndRun() {
  if (!canRestore.value || confirmRestoreSubmitting.value || loadingRestore.value) {
    return
  }

  confirmRestoreSubmitting.value = true
  confirmRestoreDialog.value = false
  try {
    await doRestore()
  } finally {
    confirmRestoreSubmitting.value = false
  }
}

const commandStatusColor = computed(() => {
  switch (commandStatus.value) {
    case 'starting':
      return 'info'
    case 'running':
      return 'primary'
    case 'waiting_for_input':
      return 'warning'
    case 'failed':
      return 'negative'
    case 'completed':
      return 'positive'
    default:
      return 'grey-6'
  }
})

const commandStatusLabel = computed(() => {
  switch (commandStatus.value) {
    case 'starting':
      return t('Starting...')
    case 'running':
      return t('Running')
    case 'waiting_for_input':
      return t('Waiting for input')
    case 'failed':
      return t('Failed')
    case 'completed':
      return t('Completed')
    default:
      return t('Idle')
  }
})

const commandStatusSummary = computed(() => {
  if (commandStatusMessage.value) {
    return commandStatusMessage.value
  }

  if (commandStatus.value === 'waiting_for_input') {
    if (commandStatusPrompt.value === 'select') {
      return t('The director is waiting for a numeric selection.')
    }

    if (commandStatusPrompt.value === 'sub') {
      return t('The director is waiting for additional input.')
    }

    return t('The director returned a non-final prompt.')
  }

  if (commandStatus.value === 'completed') {
    return t('The command finished and returned to the main prompt.')
  }

  return ''
})

async function scrollCommandLogToBottom() {
  await nextTick()
  commandLogScroll.value?.setScrollPosition('vertical', Number.MAX_SAFE_INTEGER, 0)
}

function clearCommandLog() {
  commandLogVisible.value = false
  commandLogTitle.value = ''
  commandLogCommand.value = ''
  commandLogText.value = ''
  commandStatus.value = 'idle'
  commandStatusPrompt.value = ''
  commandStatusMessage.value = ''
}

async function runRestoreCommands(title, commands) {
  if (commandRunning.value) {
    throw new Error(t('Another command is still running.'))
  }

  commandLogVisible.value = true
  commandLogTitle.value = title
  commandLogCommand.value = commands.join('\n')
  commandLogText.value += `${commandLogText.value ? '\n' : ''}$ ${commands.join('\n$ ')}\n\n`
  commandStatus.value = 'starting'
  commandStatusPrompt.value = ''
  commandStatusMessage.value = ''
  commandRunning.value = true
  await scrollCommandLogToBottom()

  let finalState = {
    status: 'starting',
    prompt: '',
    message: '',
  }

  const applyCommandState = (nextState) => {
    finalState = {
      ...finalState,
      ...nextState,
      status: nextState?.status || finalState.status,
    }

    commandStatus.value = finalState.status
    commandStatusPrompt.value = finalState.prompt ?? ''
    commandStatusMessage.value = finalState.message ?? ''
  }

  try {
    return await director.rawCallSequence(commands, {
      onChunk: (chunk) => {
        if (!chunk) {
          return
        }
        commandLogText.value += chunk
        void scrollCommandLogToBottom()
      },
      onStateChange: applyCommandState,
    })
  } catch (e) {
    commandLogText.value += `\nError: ${e.message}\n`
    applyCommandState({
      status: 'failed',
      message: e.message,
    })
    void scrollCommandLogToBottom()
    throw e
  } finally {
    commandRunning.value = false

    if (finalState.status === 'starting' || finalState.status === 'running') {
      applyCommandState({
        status: 'completed',
        prompt: 'main',
      })
    }
  }
}

async function doRestore() {
  if (!canRestore.value) return
  loadingRestore.value = true
  restoreResult.value  = null
  const rnd     = Math.floor(Math.random() * 1000000)
  const bvfsPath = `b2000${rnd}`
  // Apply per-file version overrides
  const fileids  = [...selectedFiles.value.keys()]
    .map(fid => fileVersionOverrides.value.get(fid) ?? fid)
    .join(',')
  const dirids   = [...selectedDirs.value.keys()].join(',')
  const jids     = mergedJobids.value

  try {
    await ensureSelectedSourceDirector()
    const prepareCommand = buildRestoreBvfsRestoreCommand({
      jobids: jids,
      fileids,
      dirids,
      path: quoteDirectorString(bvfsPath),
    })

    const src = form.value.client
    const dst = form.value.restoreclient || src
    const pluginOptions = form.value.pluginoptions.trim()
    const cmd = `restore file=?${bvfsPath}` +
      ` client=${quoteDirectorString(src)}` +
      ` restoreclient=${quoteDirectorString(dst)}` +
      ` restorejob=${quoteDirectorString(form.value.restorejob)}` +
      ` where=${quoteDirectorString(form.value.where)}` +
      ` replace=${quoteDirectorString(form.value.replace)}` +
      (pluginOptions ? ` pluginoptions=${quoteDirectorString(pluginOptions)}` : '') +
      ` yes`
    const result = await runRestoreCommands(
      t('Queue restore job'),
      [prepareCommand, cmd]
    )

    const jobid = extractQueuedJobId(result)
    if (!jobid) {
      throw new Error(t('The Director did not queue the restore job.'))
    }

    restoreResult.value = {
      ok:      true,
      message: jobid ? `Restore job queued with JobId ${jobid}.` : 'Restore job queued.',
      jobid,
    }

    await router.push({
      name: 'jobs',
      query: {},
    })
  } catch (e) {
    restoreResult.value = { ok: false, message: `Restore failed: ${e.message}`, jobid: null }
  } finally {
    loadingRestore.value = false
  }
}

// ── Helpers ──────────────────────────────────────────────────────────────────
function clearBrowserState() {
  browserRequest++
  failedDirectory = null
  loadingBrowser.value = false
  navStack.value      = [{ label: '/', pathId: null }]
  currentEntries.value = []
  selectedFiles.value  = new Map()
  selectedDirs.value   = new Map()
  fileVersionOverrides.value = new Map()
  fileHasVersions.value = new Map()
  fileVersionsCache.value = new Map()
  versionCheckDirKey++
  mergedJobids.value   = ''
  browserError.value   = ''
}

function resetAll() {
  restoreStep.value = 1
  sourceClientKey.value = ''
  clearSelectedSourceData()
  form.value.where = '/tmp/bareos-restores'
  form.value.replace = 'Always'
  form.value.pluginoptions = ''
  restoreResult.value = null
  pluginFilesets.value = new Map()
}

function formatMtime(ts) {
  if (!ts) return ''
  const d = new Date(ts * 1000)
  const yyyy = d.getFullYear()
  const mm   = (d.getMonth() + 1).toString().padStart(2, '0')
  const dd   = d.getDate().toString().padStart(2, '0')
  const hh   = d.getHours().toString().padStart(2, '0')
  const min  = d.getMinutes().toString().padStart(2, '0')
  const ss   = d.getSeconds().toString().padStart(2, '0')
  return `${yyyy}-${mm}-${dd} ${hh}:${min}:${ss}`
}

function formatMode(mode) {
  if (!mode) return ''
  const types = { 0o040000: 'd', 0o120000: 'l', 0o060000: 'b',
                  0o020000: 'c', 0o010000: 'p', 0o140000: 's' }
  let type = '-'
  for (const [mask, ch] of Object.entries(types)) {
    if ((mode & 0o170000) === Number(mask)) { type = ch; break }
  }
  const bits = 'rwxrwxrwx'
  let perms = ''
  for (let i = 8; i >= 0; i--) {
    perms += (mode >> i) & 1 ? bits[8 - i] : '-'
  }
  // setuid/setgid/sticky
  if (mode & 0o4000) perms = perms.slice(0, 2) + (perms[2] === 'x' ? 's' : 'S') + perms.slice(3)
  if (mode & 0o2000) perms = perms.slice(0, 5) + (perms[5] === 'x' ? 's' : 'S') + perms.slice(6)
  if (mode & 0o1000) perms = perms.slice(0, 8) + (perms[8] === 'x' ? 't' : 'T')
  return type + perms
}

function fileIcon(name) {
  if (!name) return 'insert_drive_file'
  const ext = name.split('.').pop().toLowerCase()
  if (['jpg','jpeg','png','gif','svg','webp','bmp'].includes(ext)) return 'image'
  if (['mp4','mkv','avi','mov','webm'].includes(ext))               return 'movie'
  if (['mp3','flac','ogg','wav'].includes(ext))                     return 'music_note'
  if (['zip','tar','gz','bz2','xz','7z','rar'].includes(ext))       return 'folder_zip'
  if (['pdf'].includes(ext))                                         return 'picture_as_pdf'
  if (['txt','md','rst','log'].includes(ext))                        return 'article'
  if (['sh','py','js','ts','php','c','cpp','h','go','rs'].includes(ext)) return 'code'
  if (['conf','cfg','ini','yaml','yml','toml','json'].includes(ext)) return 'settings'
  return 'insert_drive_file'
}

// ── File Version Browser ──────────────────────────────────────────────────────
const versionsDialog = ref({
  open:           false,
  loading:        false,
  error:          '',
  fname:          '',
  pathId:         null,
  fileId:         null,   // original fileId (latest)
  versions:       [],
  selectedFileId: null,
})

// Tracks per-file overrides: Map<originalFileId, overrideFileId>
const fileVersionOverrides = ref(new Map())
// Computed for template reactivity (Vue unwraps the ref but Map mutations
// don't trigger updates — we always replace the Map to force reactivity)
const hasVersionOverride = (fileId) => fileVersionOverrides.value.has(fileId)

// ── Version check toggle (persisted) ──────────────────────────────────────────
const PREF_KEY = 'bareos.restorePage.versionCheckEnabled'
const versionCheckEnabled = ref(
  localStorage.getItem(PREF_KEY) !== 'false'
)
function toggleVersionCheck() {
  versionCheckEnabled.value = !versionCheckEnabled.value
  localStorage.setItem(PREF_KEY, String(versionCheckEnabled.value))
  if (!versionCheckEnabled.value) {
    // Clear cached counts when disabling
    versionCheckDirKey++
    fileHasVersions.value = new Map()
    fileVersionsCache.value = new Map()
  }
}

// Tracks version counts per file: Map<fileId, number>
// Populated in background after each directory load.
const fileHasVersions = ref(new Map())
const fileVersionsCache = ref(new Map())
let versionCheckDirKey = 0  // incremented on each directory change to cancel stale checks
const versionsLookupJobId = computed(() => getRestoreVersionsLookupJobId(
  form.value.jobid,
  mergedJobids.value
))

function hasMultipleVersions(fileId) {
  return (fileHasVersions.value.get(fileId) ?? 0) > 1 || hasVersionOverride(fileId)
}

function versionCount(fileId) {
  return fileHasVersions.value.get(fileId) ?? 0
}

async function checkVersionsInBackground(files, dirKey) {
  if (!files.length || !versionCheckEnabled.value) return
  await ensureSelectedSourceDirector()
  const jids = mergedJobids.value
  const lookupJobId = versionsLookupJobId.value
  const client = sourceClientName.value
  await Promise.allSettled(
    files.map(async (f) => {
      if (dirKey !== versionCheckDirKey || !versionCheckEnabled.value) return
      try {
        const r = await director.call(
          `.bvfs_versions jobid=${lookupJobId} client="${client}" pathid=${f.pathId} fname=${f.name}`
        )
        if (dirKey !== versionCheckDirKey) return
        const versions = filterRestoreVersionsByJobids(
          directorCollection(r?.versions),
          jids
        )
        const count = versions.length
        if (count > 1) {
          const next = new Map(fileHasVersions.value)
          next.set(f.fileId, count)
          fileHasVersions.value = next

          const nextVersions = new Map(fileVersionsCache.value)
          nextVersions.set(f.fileId, versions)
          fileVersionsCache.value = nextVersions
        }
      } catch { /* ignore */ }
    })
  )
}

const versionsCols = [
  { name: 'sel',    label: '',        field: 'sel',                  align: 'center', style: 'width:36px' },
  { name: 'jobid',  label: 'Job ID',  field: 'jobid',                align: 'right',  style: 'width:70px', sortable: true },
  { name: 'mtime',  label: 'Date',    field: row => row.stat?.mtime, align: 'left', sortable: true },
  { name: 'size',   label: 'Size',    field: row => row.stat?.size,  align: 'right',  style: 'width:90px', sortable: true },
  { name: 'volume', label: 'Volume',  field: 'volumename',           align: 'left', sortable: true },
  { name: 'md5',    label: 'MD5',     field: 'md5',                  align: 'left', sortable: true },
]

async function openVersions(row) {
  versionsDialog.value = {
    open:           true,
    loading:        true,
    error:          '',
    fname:          row.name,
    pathId:         row.pathId,
    fileId:         row.fileId,
    versions:       [],
    selectedFileId: fileVersionOverrides.value.get(row.fileId) ?? row.fileId,
  }
  try {
    await ensureSelectedSourceDirector()
    const cachedVersions = fileVersionsCache.value.get(row.fileId)
    if (Array.isArray(cachedVersions) && cachedVersions.length > 0) {
      versionsDialog.value.versions = cachedVersions
    } else {
      const r = await director.call(
        `.bvfs_versions jobid=${versionsLookupJobId.value} client="${sourceClientName.value}" pathid=${row.pathId} fname=${row.name}`
      )
      const versions = filterRestoreVersionsByJobids(
        directorCollection(r?.versions),
        mergedJobids.value
      )
      versionsDialog.value.versions = versions
      if (versions.length > 1) {
        const nextVersions = new Map(fileVersionsCache.value)
        nextVersions.set(row.fileId, versions)
        fileVersionsCache.value = nextVersions
      }
    }
    if (!versionsDialog.value.versions.some(version => version.fileid === versionsDialog.value.selectedFileId)) {
      versionsDialog.value.selectedFileId = versionsDialog.value.versions.some(
        version => version.fileid === row.fileId
      )
        ? row.fileId
        : (versionsDialog.value.versions[0]?.fileid ?? null)
    }
  } catch (e) {
    versionsDialog.value.error = e.message
  } finally {
    versionsDialog.value.loading = false
  }
}

function selectVersion(ver) {
  versionsDialog.value.selectedFileId = ver.fileid
}

function applyVersion() {
  const orig     = versionsDialog.value.fileId
  const selected = versionsDialog.value.selectedFileId
  if (selected === null) return
  const overrides = new Map(fileVersionOverrides.value)
  if (selected === orig) {
    overrides.delete(orig)
  } else {
    overrides.set(orig, selected)
  }
  fileVersionOverrides.value = overrides
  // Keep the file selected for restore using the chosen version
  if (!selectedFiles.value.has(orig)) {
    selectedFiles.value = new Map(selectedFiles.value)
    selectedFiles.value.set(orig, versionsDialog.value.fname)
  }
}

// ── Init ─────────────────────────────────────────────────────────────────────
const initializing = ref(true)
let initPromise = null
async function init() {
  if (initPromise) return initPromise
  initializing.value = true
  initPromise = (async () => {
    await director.fetchAvailableDirectors().catch(() => {})
    syncSelectedDirectors()
    await loadClients()
    syncCommonSourceDirector()
    const routeDirector = resolveRestoreSourceDirector(activeDirectors.value, route.query.director)
    if (isCommonRestore.value && routeDirector) commonSourceDirector.value = routeDirector
    await loadRestoreSources()
    await applyRouteSourceSelection()
  })()
  try {
    await initPromise
  } finally {
    initializing.value = false
    initPromise = null
  }
}

onMounted(() => { if (director.isConnected) init() })
watch(() => director.isConnected, (connected) => { if (connected) init() })
watch(() => directorOptions.value, () => {
  syncSelectedDirectors()
  syncCommonSourceDirector()
})
watch(() => activeDirectors.value.join('\u0000'), async () => {
  if (initializing.value) return
  const previousClientKey = sourceClientKey.value
  await loadClients()
  syncCommonSourceDirector()
  await loadRestoreSources()
  if (previousClientKey && sourceClients.value.some(client => client.scopeKey === previousClientKey)) {
    sourceClientKey.value = previousClientKey
    await onClientChange(previousClientKey)
    return
  }

  await applyRouteSourceSelection()
})
watch(() => commonSourceDirector.value, async (next, previous) => {
  if (initializing.value || !isCommonRestore.value || next === previous) {
    return
  }

  if (selectedSourceClient.value && selectedSourceClient.value.director !== next) {
    sourceClientKey.value = ''
    clearSelectedSourceData()
  }

  if (!next) {
    sourceLoadRequest++
    restoreSources.value = []
    loadingSources.value = false
    restoreClients.value = []
    restoreJobs.value = []
    form.value.restoreclient = ''
    form.value.restorejob = ''
    return
  }

  await Promise.all([
    loadRestoreClients(),
    loadRestoreJobs(),
    loadRestoreSources(),
  ])
})

watch(() => [
  sourceClientKey.value,
  sourceDirector.value,
  form.value.jobid,
  form.value.mergeJobs,
  form.value.mergeFilesets,
], () => {
  if (!initializing.value) syncRouteToSourceSelection()
})

watch(() => form.value.mergeJobs, (enabled) => {
  if (!enabled && form.value.mergeFilesets) {
    form.value.mergeFilesets = false
  }
})

watch(() => [form.value.mergeJobs, form.value.mergeFilesets], async ([nextJobs, nextFilesets], [previousJobs, previousFilesets]) => {
  if (
    (nextJobs === previousJobs && nextFilesets === previousFilesets)
    || !form.value.jobid
  ) {
    return
  }

  await initBrowser()
})

watch(showPluginOptions, (visible) => {
  if (!visible) {
    form.value.pluginoptions = ''
  }
})

watch(() => [route.query.client, route.query.director, route.query.jobid, route.query.mergejobs, route.query.mergefilesets], async () => {
  if (!initializing.value) await applyRouteSourceSelection()
})
</script>

<style scoped>
.versions-dialog-card {
  width: min(700px, 95vw);
  max-width: 700px;
}

.versions-dialog__title {
  min-width: 0;
  overflow-wrap: anywhere;
}

.versions-dialog__card--selected {
  border-color: var(--q-primary);
  background: rgba(25, 118, 210, 0.08);
}

.versions-dialog__value {
  margin-left: 0.25rem;
}

.versions-dialog__value--break {
  overflow-wrap: anywhere;
}

.restore-backup-option {
  min-width: 0;
}

.restore-backup-option--selected {
  max-width: calc(100% - 24px);
}

.restore-backup-option .column {
  min-width: 0;
}

.command-log-command,
.command-log-text {
  font-family: monospace;
}

.command-log-text {
  margin: 0;
  padding: 16px;
  white-space: pre-wrap;
}

@media (max-width: 599px) {
  .versions-dialog-card {
    width: 100vw;
    max-width: none;
  }
}
</style>
