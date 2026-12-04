/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

   This program is free software; you can redistribute it and/or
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
import { BUILD_KINDS, WEBUI_BUILD_KIND } from '../utils/commercialOffering.js'

const STORAGE_KEY = 'bareos-webui.subscriptionPreviewExpiry'
const DURATION = 60_000

export const useSubscriptionPreviewStore = defineStore('subscription-preview', () => {
  const active = ref(false)
  let expiresAt = 0
  let timer

  function saveExpiry(value) {
    try {
      if (value) sessionStorage.setItem(STORAGE_KEY, String(value))
      else sessionStorage.removeItem(STORAGE_KEY)
    } catch (error) {
      console.warn('Unable to persist the subscription preview:', error)
    }
  }

  function refresh() {
    clearTimeout(timer)
    const remaining = expiresAt - Date.now()
    active.value = remaining > 0
    if (active.value) {
      timer = setTimeout(refresh, remaining)
    } else {
      expiresAt = 0
      saveExpiry(0)
    }
  }

  const url = new URL(window.location.href)
  const requested = url.searchParams.get('preview') === 'subscription'
  if (requested) {
    url.searchParams.delete('preview')
    window.history.replaceState(window.history.state, '', url)
  }
  if (WEBUI_BUILD_KIND !== BUILD_KINDS.subscription) {
    if (requested) {
      expiresAt = Date.now() + DURATION
      saveExpiry(expiresAt)
    } else {
      try {
        const stored = Number(sessionStorage.getItem(STORAGE_KEY))
        if (Number.isSafeInteger(stored) && stored > Date.now()
          && stored <= Date.now() + DURATION) expiresAt = stored
      } catch (error) {
        console.warn('Unable to restore the subscription preview:', error)
      }
    }
  }
  refresh()
  document.addEventListener('visibilitychange', refresh)
  window.addEventListener('pageshow', refresh)
  onScopeDispose(() => {
    clearTimeout(timer)
    document.removeEventListener('visibilitychange', refresh)
    window.removeEventListener('pageshow', refresh)
  })

  const showSubscription = computed(() => (
    WEBUI_BUILD_KIND === BUILD_KINDS.subscription || active.value
  ))
  return { active, showSubscription }
})
