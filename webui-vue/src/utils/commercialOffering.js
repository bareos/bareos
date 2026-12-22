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

import { messageId } from '../i18n/messageId.js'

/*
 * The director reports how it was built in "status director" ->
 * header.binary_info. The value comes from the build definitions used for
 * the packages (see core/src/lib/version.cc for the self-compiled default).
 */
export const BUILD_KINDS = Object.freeze({
  subscription: 'subscription',
  community: 'community',
  prerelease: 'prerelease',
  selfcompiled: 'selfcompiled',
  unknown: 'unknown',
})

export const WEBUI_BUILD_KIND = import.meta.env.VITE_BAREOS_BUILD_KIND || BUILD_KINDS.selfcompiled

export const BUILD_KIND_STORAGE_KEY = 'bareos-webui.buildKind'
export const NOTICES_HIDDEN_STORAGE_KEY = 'bareos-webui.subscriptionNoticesHidden'
export const RIBBON_DISMISSED_STORAGE_KEY = 'bareos-webui.unsupportedRibbonDismissed'

export const SERVICES_URL = 'https://www.bareos.com/services/'
export const EVALUATION_URL = 'https://www.bareos.com/try/'
export const SUBSCRIPTION_URL = 'https://www.bareos.com/product/subscription/'
export const SUPPORT_URL = 'https://www.bareos.com/product/support/'
export const EXPERT_CIRCLE_URL = 'https://www.bareos.com/meet/'
export const SUPPORT_CENTER_URL = 'https://servicedesk.bareos.com/'
export const SUBSCRIPTION_REPOSITORY_URL = 'https://download.bareos.com/bareos/'
export const SUBSCRIPTION_FAQ_URL = 'https://servicedesk.bareos.com/help/en-us/3-subscription'

export const SUBSCRIPTION_ONLY_PLUGINS = ['Proxmox', 'Hyper-V', 'Barri']

export const UNSUPPORTED_BUILD_TEXT = messageId('Unsupported build – not for production use')

export const COMMERCIAL_OFFERINGS = Object.freeze([
  {
    id: 'evaluation',
    icon: 'rocket_launch',
    label: messageId('Try the subscription release'),
    description: messageId('Request free trial access to the tested subscription packages and plugins for your evaluation.'),
    url: EVALUATION_URL,
    highlight: true,
  },
  {
    id: 'subscription',
    icon: 'verified',
    label: messageId('Subscription packages'),
    description: messageId('Maintained and tested packages for all major platforms, plus subscription-only plugins.'),
    url: SUBSCRIPTION_URL,
  },
  {
    id: 'support',
    icon: 'support_agent',
    label: messageId('Professional support'),
    description: messageId('Direct help from the Bareos developers for production and regulated environments.'),
    url: SUPPORT_URL,
  },
  {
    id: 'training',
    icon: 'school',
    label: messageId('Training'),
    description: messageId('Administration courses and workshops for daily operation and restore workflows.'),
    url: 'https://www.bareos.com/learn/training/',
  },
  {
    id: 'consulting',
    icon: 'engineering',
    label: messageId('Consulting'),
    description: messageId('Migration support, setup reviews and best practices for stable operations.'),
    url: 'https://www.bareos.com/contact/',
  },
  {
    id: 'development',
    icon: 'extension',
    label: messageId('Sponsored development'),
    description: messageId('Get the feature, integration, plugin or platform support you need.'),
    url: 'https://www.bareos.com/contact/',
  },
  {
    id: 'expert-circle',
    icon: 'groups',
    label: messageId('Bareos Expert Circle'),
    description: messageId('Meet users, customers and Bareos experts online, discuss real use cases and get an early look at new features.'),
    url: EXPERT_CIRCLE_URL,
  },
])

/** Short list for the menus, most important first. */
export const MENU_OFFERINGS = Object.freeze(
  ['evaluation', 'subscription', 'support', 'expert-circle']
    .map(id => COMMERCIAL_OFFERINGS.find(offering => offering.id === id)),
)

export const SUBSCRIPTION_MENU_OFFERINGS = Object.freeze([
  {
    id: 'support-center',
    icon: 'support_agent',
    label: messageId('Support Center'),
    url: SUPPORT_CENTER_URL,
    tooltip: messageId('Support contract required.'),
  },
  {
    id: 'subscription-repository',
    icon: 'download',
    label: messageId('Subscription Repository'),
    url: SUBSCRIPTION_REPOSITORY_URL,
  },
  {
    id: 'subscription-faq',
    icon: 'help_outline',
    label: messageId('Subscription FAQ'),
    url: SUBSCRIPTION_FAQ_URL,
  },
  ...COMMERCIAL_OFFERINGS.filter(
    offering => ['training', 'expert-circle'].includes(offering.id),
  ),
])

export function classifyBinaryInfo(binaryInfo) {
  const text = String(binaryInfo ?? '').trim().toLowerCase()
  if (!text) return BUILD_KINDS.unknown
  if (text.includes('subscription')) return BUILD_KINDS.subscription
  if (text.includes('pre-release') || text.includes('prerelease')) return BUILD_KINDS.prerelease
  if (text.includes('community')) return BUILD_KINDS.community
  if (text.includes('self-compiled') || text.includes('self compiled')) return BUILD_KINDS.selfcompiled
  return BUILD_KINDS.unknown
}

/** Promote unless every known director is a subscription build. */
export function shouldPromote(kinds) {
  const list = [...(kinds ?? [])]
  if (!list.length) return true
  return list.some(kind => kind !== BUILD_KINDS.subscription)
}

/** The kind to describe the setup with: anything unsupported wins. */
export function summariseBuildKinds(kinds) {
  const list = [...(kinds ?? [])]
  for (const kind of [BUILD_KINDS.selfcompiled, BUILD_KINDS.prerelease,
    BUILD_KINDS.community, BUILD_KINDS.unknown]) {
    if (list.includes(kind)) return kind
  }
  return list.length ? BUILD_KINDS.subscription : BUILD_KINDS.unknown
}

export function buildKindLabel(kind) {
  switch (kind) {
    case BUILD_KINDS.subscription: return messageId('Subscription build')
    case BUILD_KINDS.community: return messageId('Community build')
    case BUILD_KINDS.prerelease: return messageId('Pre-release build')
    case BUILD_KINDS.selfcompiled: return messageId('Self-compiled build')
    default: return messageId('Community build')
  }
}

/** Browser tab title, marked while an unsupported build is in use. */
export function formatDocumentTitle(pageTitle, unsupported = false) {
  const base = pageTitle ? `${pageTitle} - Bareos` : 'Bareos WebUI'
  return unsupported ? `${base} (unsupported build)` : base
}

function storage(storageImpl) {
  if (storageImpl !== undefined) return storageImpl
  try {
    return globalThis.localStorage ?? null
  } catch {
    return null
  }
}

export function loadCachedBuildKind(storageImpl) {
  try {
    const value = storage(storageImpl)?.getItem(BUILD_KIND_STORAGE_KEY)
    return Object.values(BUILD_KINDS).includes(value) ? value : BUILD_KINDS.unknown
  } catch {
    return BUILD_KINDS.unknown
  }
}

/*
 * The proxy reports "hide_subscription_notices" from the [webui] section of
 * its configuration together with the director list. It is remembered, so
 * pages do not show the notices until that list is loaded.
 */
export function loadNoticesHidden(storageImpl) {
  try {
    return storage(storageImpl)?.getItem(NOTICES_HIDDEN_STORAGE_KEY) === 'true'
  } catch {
    return false
  }
}

export function storeNoticesHidden(hidden, storageImpl) {
  try {
    const store = storage(storageImpl)
    if (hidden) store?.setItem(NOTICES_HIDDEN_STORAGE_KEY, 'true')
    else store?.removeItem(NOTICES_HIDDEN_STORAGE_KEY)
  } catch {
    /* Without storage, the notices show until the director list is loaded. */
  }
}

function sessionStore(storageImpl) {
  if (storageImpl !== undefined) return storageImpl
  try {
    return globalThis.sessionStorage ?? null
  } catch {
    return null
  }
}

export function loadRibbonDismissalExpiry(storageImpl) {
  try {
    const expiresAt = Number(sessionStore(storageImpl)?.getItem(RIBBON_DISMISSED_STORAGE_KEY))
    return Number.isSafeInteger(expiresAt) && expiresAt > Date.now() ? expiresAt : 0
  } catch {
    return 0
  }
}

export function storeRibbonDismissalExpiry(expiresAt, storageImpl) {
  try {
    const store = sessionStore(storageImpl)
    if (expiresAt) store?.setItem(RIBBON_DISMISSED_STORAGE_KEY, String(expiresAt))
    else store?.removeItem(RIBBON_DISMISSED_STORAGE_KEY)
  } catch {
    /* Without storage, dismissal lasts in memory until expiry or reload. */
  }
}

export function storeBuildKind(kind, storageImpl) {
  try {
    storage(storageImpl)?.setItem(BUILD_KIND_STORAGE_KEY, kind)
  } catch {
    // private mode or quota: the login note simply falls back to "unknown"
  }
}
