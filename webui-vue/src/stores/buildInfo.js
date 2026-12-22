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
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
 */

import { computed, onScopeDispose, ref } from 'vue'
import { defineStore } from 'pinia'
import {
  BUILD_KINDS,
  classifyBinaryInfo,
  loadCachedBuildKind,
  loadNoticesHidden,
  loadRibbonDismissalExpiry,
  shouldPromote,
  storeBuildKind,
  storeNoticesHidden,
  storeRibbonDismissalExpiry,
  summariseBuildKinds,
} from '../utils/commercialOffering.js'

/*
 * Build kind of the connected directors, fed from "status director"
 * results the WebUI fetches anyway, so no extra director connections
 * are opened for it.
 */
export const useBuildInfoStore = defineStore('build-info', () => {
  const kindsByDirector = ref({})
  const reportedDirectors = ref({})
  const cachedKind = ref(loadCachedBuildKind())
  const noticesHidden = ref(loadNoticesHidden())
  let ribbonDismissalExpiry = loadRibbonDismissalExpiry()
  const ribbonDismissed = ref(ribbonDismissalExpiry > 0)
  let ribbonTimer

  const kinds = computed(() => Object.values(kindsByDirector.value))
  const kind = computed(() => (
    kinds.value.length ? summariseBuildKinds(kinds.value) : cachedKind.value
  ))
  const promote = computed(() => (
    kinds.value.length ? shouldPromote(kinds.value) : shouldPromote([cachedKind.value])
  ))

  /** Unsupported build notices and offerings, unless the proxy hides them. */
  const showNotices = computed(() => promote.value && !noticesHidden.value)

  function setNoticesHidden(hidden) {
    noticesHidden.value = hidden === true
    storeNoticesHidden(noticesHidden.value)
  }

  function cacheReportedBuildKind() {
    const reportedKinds = Object.keys(reportedDirectors.value)
      .map(director => kindsByDirector.value[director])
      .filter(kind => kind !== undefined)
    if (!reportedKinds.length) return

    cachedKind.value = summariseBuildKinds(reportedKinds)
    storeBuildKind(cachedKind.value)
  }

  function record(director, binaryInfo) {
    if (!director || binaryInfo === undefined) return
    const next = classifyBinaryInfo(binaryInfo)
    if (
      kindsByDirector.value[director] === next
      && reportedDirectors.value[director] === true
    ) return
    kindsByDirector.value = { ...kindsByDirector.value, [director]: next }
    reportedDirectors.value = { ...reportedDirectors.value, [director]: true }
    cacheReportedBuildKind()
  }

  function recordStatus(director, status) {
    record(director, status?.header?.binary_info)
  }

  /** Forget directors that are no longer part of the session. */
  function retain(directors) {
    const keep = new Set(directors ?? [])
    const next = Object.fromEntries([...keep].map(name => [
      name,
      kindsByDirector.value[name] ?? BUILD_KINDS.unknown,
    ]))
    const nextReportedDirectors = Object.fromEntries(
      [...keep]
        .filter(name => reportedDirectors.value[name] === true)
        .map(name => [name, true])
    )
    if (
      Object.keys(next).length !== kinds.value.length
      || Object.entries(next).some(([name, kind]) => kindsByDirector.value[name] !== kind)
      || Object.keys(nextReportedDirectors).length !== Object.keys(reportedDirectors.value).length
    ) {
      kindsByDirector.value = next
      reportedDirectors.value = nextReportedDirectors
      cacheReportedBuildKind()
    }
  }

  function setRibbonDismissed(dismissed) {
    ribbonDismissalExpiry = dismissed ? Date.now() + 24 * 60 * 60 * 1000 : 0
    storeRibbonDismissalExpiry(ribbonDismissalExpiry)
    updateRibbonDismissal()
  }

  function updateRibbonDismissal() {
    clearTimeout(ribbonTimer)
    const remaining = ribbonDismissalExpiry - Date.now()
    ribbonDismissed.value = remaining > 0
    if (ribbonDismissed.value) {
      ribbonTimer = setTimeout(updateRibbonDismissal, Math.min(remaining, 2147483647))
    } else {
      ribbonDismissalExpiry = 0
      storeRibbonDismissalExpiry(0)
    }
  }

  function refreshRibbonDismissal() {
    if (ribbonDismissalExpiry) updateRibbonDismissal()
  }

  if (ribbonDismissed.value) updateRibbonDismissal()
  document.addEventListener('visibilitychange', refreshRibbonDismissal)
  window.addEventListener('pageshow', refreshRibbonDismissal)
  onScopeDispose(() => {
    clearTimeout(ribbonTimer)
    document.removeEventListener('visibilitychange', refreshRibbonDismissal)
    window.removeEventListener('pageshow', refreshRibbonDismissal)
  })

  return {
    kindsByDirector, kind, promote, ribbonDismissed, noticesHidden, showNotices,
    record, recordStatus, retain, setRibbonDismissed, setNoticesHidden,
  }
})
