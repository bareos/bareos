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

import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { createPinia, disposePinia, getActivePinia, setActivePinia } from 'pinia'
import {
  BUILD_KINDS,
  BUILD_KIND_STORAGE_KEY,
  COMMERCIAL_OFFERINGS,
  EVALUATION_URL,
  EXPERT_CIRCLE_URL,
  MENU_OFFERINGS,
  SERVICES_URL,
  SUBSCRIPTION_URL,
  SUBSCRIPTION_MENU_OFFERINGS,
  SUPPORT_URL,
  UNSUPPORTED_BUILD_TEXT,
  buildKindLabel,
  classifyBinaryInfo,
  RIBBON_DISMISSED_STORAGE_KEY,
  formatDocumentTitle,
  loadRibbonDismissalExpiry,
  storeRibbonDismissalExpiry,
  loadCachedBuildKind,
  loadNoticesHidden,
  shouldPromote,
  storeBuildKind,
  summariseBuildKinds,
} from '../../src/utils/commercialOffering.js'
import { useBuildInfoStore } from '../../src/stores/buildInfo.js'

function memoryStorage(initial = {}) {
  const data = { ...initial }
  return {
    data,
    getItem: key => (key in data ? data[key] : null),
    setItem: (key, value) => { data[key] = String(value) },
    removeItem: (key) => { delete data[key] },
  }
}

describe('commercial offering helpers', () => {
  it('classifies the binary_info values used by the build definitions', () => {
    expect(classifyBinaryInfo('Bareos subscription')).toBe(BUILD_KINDS.subscription)
    expect(classifyBinaryInfo('Bareos community')).toBe(BUILD_KINDS.community)
    expect(classifyBinaryInfo('Bareos pre-release')).toBe(BUILD_KINDS.prerelease)
    expect(classifyBinaryInfo('self-compiled')).toBe(BUILD_KINDS.selfcompiled)
    expect(classifyBinaryInfo('  BAREOS SUBSCRIPTION ')).toBe(BUILD_KINDS.subscription)
    expect(classifyBinaryInfo('')).toBe(BUILD_KINDS.unknown)
    expect(classifyBinaryInfo(undefined)).toBe(BUILD_KINDS.unknown)
    expect(classifyBinaryInfo('something else')).toBe(BUILD_KINDS.unknown)
  })

  it('promotes unless every director is a subscription build', () => {
    expect(shouldPromote([])).toBe(true)
    expect(shouldPromote([BUILD_KINDS.subscription])).toBe(false)
    expect(shouldPromote([BUILD_KINDS.subscription, BUILD_KINDS.subscription])).toBe(false)
    expect(shouldPromote([BUILD_KINDS.subscription, BUILD_KINDS.community])).toBe(true)
    expect(shouldPromote([BUILD_KINDS.unknown])).toBe(true)
  })

  it('describes a mixed setup by its least supported build', () => {
    expect(summariseBuildKinds([BUILD_KINDS.subscription, BUILD_KINDS.selfcompiled]))
      .toBe(BUILD_KINDS.selfcompiled)
    expect(summariseBuildKinds([BUILD_KINDS.community, BUILD_KINDS.prerelease]))
      .toBe(BUILD_KINDS.prerelease)
    expect(summariseBuildKinds([BUILD_KINDS.subscription])).toBe(BUILD_KINDS.subscription)
    expect(summariseBuildKinds([])).toBe(BUILD_KINDS.unknown)
  })

  it('caches the build kind and ignores invalid or unavailable storage', () => {
    const storage = memoryStorage()
    expect(loadCachedBuildKind(storage)).toBe(BUILD_KINDS.unknown)
    storeBuildKind(BUILD_KINDS.subscription, storage)
    expect(storage.data[BUILD_KIND_STORAGE_KEY]).toBe('subscription')
    expect(loadCachedBuildKind(storage)).toBe(BUILD_KINDS.subscription)
    expect(loadCachedBuildKind(memoryStorage({ [BUILD_KIND_STORAGE_KEY]: 'bogus' })))
      .toBe(BUILD_KINDS.unknown)
    expect(loadCachedBuildKind(null)).toBe(BUILD_KINDS.unknown)
    const throwing = { getItem() { throw new Error('denied') }, setItem() { throw new Error('denied') } }
    expect(loadCachedBuildKind(throwing)).toBe(BUILD_KINDS.unknown)
    expect(() => storeBuildKind(BUILD_KINDS.community, throwing)).not.toThrow()
  })

  it('links only to https pages on bareos.com and includes the Expert Circle', () => {
    const urls = [SERVICES_URL, EXPERT_CIRCLE_URL, EVALUATION_URL, SUBSCRIPTION_URL,
      SUPPORT_URL, ...COMMERCIAL_OFFERINGS.map(offering => offering.url)]
    for (const url of urls) {
      const parsed = new URL(url)
      expect(parsed.protocol).toBe('https:')
      expect(parsed.hostname).toBe('www.bareos.com')
      expect(parsed.search).toBe('')
    }
    const ids = COMMERCIAL_OFFERINGS.map(offering => offering.id)
    expect(ids).toEqual(expect.arrayContaining([
      'subscription', 'support', 'training', 'consulting', 'development', 'expert-circle',
    ]))
    expect(new Set(ids).size).toBe(ids.length)
  })

  it('leads with the evaluation program, then subscription packages', () => {
    expect(COMMERCIAL_OFFERINGS[0]).toMatchObject({ id: 'evaluation', url: EVALUATION_URL })
    expect(COMMERCIAL_OFFERINGS[1].id).toBe('subscription')
    expect(COMMERCIAL_OFFERINGS.filter(offering => offering.highlight).map(offering => offering.id))
      .toEqual(['evaluation'])
    expect(EVALUATION_URL).toBe('https://www.bareos.com/try/')
    expect(MENU_OFFERINGS.map(offering => offering.id))
      .toEqual(['evaluation', 'subscription', 'support', 'expert-circle'])
  })

  it('provides customer links for subscription menu surfaces', () => {
    expect(SUBSCRIPTION_MENU_OFFERINGS.map(offering => offering.id))
      .toEqual([
        'support-center',
        'subscription-repository',
        'subscription-faq',
        'training',
        'expert-circle',
      ])
    expect(SUBSCRIPTION_MENU_OFFERINGS.map(offering => offering.url))
      .toEqual([
        'https://servicedesk.bareos.com/',
        'https://download.bareos.com/bareos/',
        'https://servicedesk.bareos.com/help/en-us/3-subscription',
        'https://www.bareos.com/learn/training/',
        EXPERT_CIRCLE_URL,
      ])
  })

  it('does not name the company in user-facing texts', () => {
    const texts = [
      UNSUPPORTED_BUILD_TEXT,
      ...COMMERCIAL_OFFERINGS.flatMap(offering => [offering.label, offering.description]),
      ...Object.values(BUILD_KINDS).map(buildKindLabel),
    ]
    for (const text of texts) expect(text).not.toMatch(/GmbH/)
  })

  it('remembers a closed ribbon in the given storage', () => {
    const storage = memoryStorage()
    const expiresAt = Date.now() + 1000
    expect(loadRibbonDismissalExpiry(storage)).toBe(0)
    storeRibbonDismissalExpiry(expiresAt, storage)
    expect(loadRibbonDismissalExpiry(storage)).toBe(expiresAt)
    storeRibbonDismissalExpiry(0, storage)
    expect(loadRibbonDismissalExpiry(storage)).toBe(0)
    expect(loadRibbonDismissalExpiry(null)).toBe(0)
    const throwing = { getItem() { throw new Error('denied') }, setItem() { throw new Error('denied') } }
    expect(loadRibbonDismissalExpiry(throwing)).toBe(0)
    expect(() => storeRibbonDismissalExpiry(expiresAt, throwing)).not.toThrow()
  })

  it('says the build is not for production use', () => {
    expect(UNSUPPORTED_BUILD_TEXT).toMatch(/not for production use/)
  })

  it('marks the browser tab title for unsupported builds', () => {
    expect(formatDocumentTitle('Jobs')).toBe('Jobs - Bareos')
    expect(formatDocumentTitle('Jobs', true)).toBe('Jobs - Bareos (unsupported build)')
    expect(formatDocumentTitle(undefined)).toBe('Bareos WebUI')
    expect(formatDocumentTitle('', true)).toBe('Bareos WebUI (unsupported build)')
  })
})

describe('build info store', () => {
  beforeEach(() => {
    localStorage.clear()
    sessionStorage.clear()
    setActivePinia(createPinia())
  })

  afterEach(() => {
    disposePinia(getActivePinia())
  })

  it('promotes on a first visit before any director is known', () => {
    const store = useBuildInfoStore()
    expect(store.kind).toBe(BUILD_KINDS.unknown)
    expect(store.promote).toBe(true)
  })

  it('shows the notices unless the proxy configuration hides them', () => {
    const store = useBuildInfoStore()
    expect(store.noticesHidden).toBe(false)
    expect(store.showNotices).toBe(true)

    store.setNoticesHidden(true)
    expect(store.promote).toBe(true)
    expect(store.showNotices).toBe(false)
    expect(loadNoticesHidden()).toBe(true)

    setActivePinia(createPinia())
    const reloaded = useBuildInfoStore()
    expect(reloaded.showNotices).toBe(false)

    reloaded.setNoticesHidden(undefined)
    expect(reloaded.showNotices).toBe(true)
    expect(loadNoticesHidden()).toBe(false)
  })

  it('never shows the notices for subscription builds', () => {
    const store = useBuildInfoStore()
    store.record('bareos-dir', 'Bareos subscription binary')
    expect(store.showNotices).toBe(false)
  })

  it('hides the promotion once all directors are subscription builds and remembers it', () => {
    const store = useBuildInfoStore()
    store.recordStatus('dir-1', { header: { binary_info: 'Bareos subscription' } })
    expect(store.promote).toBe(false)
    expect(localStorage.getItem(BUILD_KIND_STORAGE_KEY)).toBe('subscription')

    store.$dispose()
    setActivePinia(createPinia())
    const reloaded = useBuildInfoStore()
    expect(reloaded.kind).toBe(BUILD_KINDS.subscription)
    expect(reloaded.promote).toBe(false)
  })

  it('promotes if any director is not a subscription build', () => {
    const store = useBuildInfoStore()
    store.recordStatus('dir-1', { header: { binary_info: 'Bareos subscription' } })
    store.recordStatus('dir-2', { header: { binary_info: 'Bareos community' } })
    expect(store.promote).toBe(true)
    expect(store.kind).toBe(BUILD_KINDS.community)

    store.retain(['dir-1'])
    expect(store.promote).toBe(false)
    expect(localStorage.getItem(BUILD_KIND_STORAGE_KEY)).toBe('subscription')
  })

  it('promotes while a newly connected director has not reported its build kind', () => {
    const store = useBuildInfoStore()
    store.recordStatus('dir-1', { header: { binary_info: 'Bareos subscription' } })
    expect(store.promote).toBe(false)

    store.retain(['dir-1', 'dir-2'])
    expect(store.kindsByDirector).toEqual({
      'dir-1': BUILD_KINDS.subscription,
      'dir-2': BUILD_KINDS.unknown,
    })
    expect(store.promote).toBe(true)
  })

  it('keeps the cached kind while a director build report is pending', () => {
    const store = useBuildInfoStore()
    store.recordStatus('dir-1', { header: { binary_info: 'Bareos subscription' } })
    store.retain(['dir-1', 'dir-2'])

    expect(store.promote).toBe(true)
    expect(localStorage.getItem(BUILD_KIND_STORAGE_KEY)).toBe('subscription')

    store.$dispose()
    setActivePinia(createPinia())
    const reloaded = useBuildInfoStore()
    expect(reloaded.kind).toBe(BUILD_KINDS.subscription)
    expect(reloaded.promote).toBe(false)
  })

  it('caches an unrecognized build kind once it is actually reported', () => {
    const store = useBuildInfoStore()
    store.retain(['dir-1'])
    store.recordStatus('dir-1', { header: { binary_info: 'Custom build' } })

    expect(localStorage.getItem(BUILD_KIND_STORAGE_KEY)).toBe(BUILD_KINDS.unknown)
  })

  it('keeps the ribbon closed for the session until it is reset', () => {
    const store = useBuildInfoStore()
    expect(store.ribbonDismissed).toBe(false)
    store.setRibbonDismissed(true)
    store.$dispose()
    setActivePinia(createPinia())
    expect(useBuildInfoStore().ribbonDismissed).toBe(true)
    useBuildInfoStore().setRibbonDismissed(false)
    expect(sessionStorage.getItem(RIBBON_DISMISSED_STORAGE_KEY)).toBeNull()
  })

  it('shows the ribbon again 24 hours after dismissal', () => {
    vi.useFakeTimers()
    try {
      const store = useBuildInfoStore()
      store.setRibbonDismissed(true)
      vi.advanceTimersByTime(24 * 60 * 60 * 1000 - 1)
      expect(store.ribbonDismissed).toBe(true)
      vi.advanceTimersByTime(1)
      expect(store.ribbonDismissed).toBe(false)
    } finally {
      vi.useRealTimers()
    }
  })

  it('preserves the original dismissal expiry after a reload', () => {
    vi.useFakeTimers()
    try {
      const store = useBuildInfoStore()
      store.setRibbonDismissed(true)
      store.$dispose()
      vi.advanceTimersByTime(23 * 60 * 60 * 1000)
      setActivePinia(createPinia())
      const reloaded = useBuildInfoStore()
      expect(reloaded.ribbonDismissed).toBe(true)
      vi.advanceTimersByTime(60 * 60 * 1000)
      expect(reloaded.ribbonDismissed).toBe(false)
      reloaded.$dispose()
    } finally {
      vi.useRealTimers()
    }
  })

  it('updates the ribbon when a suspended tab resumes after expiry', () => {
    vi.useFakeTimers()
    try {
      vi.setSystemTime(new Date('2026-12-03T12:00:00Z'))
      const store = useBuildInfoStore()
      store.setRibbonDismissed(true)
      vi.setSystemTime(new Date('2026-12-04T12:00:01Z'))
      document.dispatchEvent(new Event('visibilitychange'))
      expect(store.ribbonDismissed).toBe(false)
      store.$dispose()
    } finally {
      vi.useRealTimers()
    }
  })

  it('starts a new 24-hour dismissal when the ribbon is closed again', () => {
    vi.useFakeTimers()
    try {
      const store = useBuildInfoStore()
      store.setRibbonDismissed(true)
      vi.advanceTimersByTime(23 * 60 * 60 * 1000)
      store.setRibbonDismissed(true)
      vi.advanceTimersByTime(60 * 60 * 1000)
      expect(store.ribbonDismissed).toBe(true)
      vi.advanceTimersByTime(23 * 60 * 60 * 1000)
      expect(store.ribbonDismissed).toBe(false)
      store.$dispose()
    } finally {
      vi.useRealTimers()
    }
  })

  it.each(['invalid', '1', 'Infinity'])('ignores invalid or expired dismissal %s', (value) => {
    sessionStorage.setItem(RIBBON_DISMISSED_STORAGE_KEY, value)
    expect(useBuildInfoStore().ribbonDismissed).toBe(false)
  })

  it('still expires the dismissal when session storage is unavailable', () => {
    vi.useFakeTimers()
    const setItem = vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
      throw new Error('Storage unavailable')
    })
    try {
      const store = useBuildInfoStore()
      store.setRibbonDismissed(true)
      expect(store.ribbonDismissed).toBe(true)
      vi.advanceTimersByTime(24 * 60 * 60 * 1000)
      expect(store.ribbonDismissed).toBe(false)
      store.$dispose()
    } finally {
      setItem.mockRestore()
      vi.useRealTimers()
    }
  })

  it('ignores status results without a header', () => {
    const store = useBuildInfoStore()
    store.recordStatus('dir-1', {})
    store.recordStatus('', { header: { binary_info: 'Bareos subscription' } })
    expect(store.kindsByDirector).toEqual({})
    expect(store.promote).toBe(true)
  })
})
