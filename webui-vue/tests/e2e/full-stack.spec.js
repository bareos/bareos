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

import { test, expect } from '@playwright/test'
import { readFile, rm, mkdir } from 'node:fs/promises'
import { basename, dirname, relative, sep, join } from 'node:path'

const profile = process.env.BAREOS_WEBUI_PROFILE ?? 'admin'
const username = process.env.BAREOS_WEBUI_USERNAME ?? 'admin'
const password = process.env.BAREOS_WEBUI_PASSWORD ?? 'admin'
const expectedDirectorTransport
  = process.env.BAREOS_WEBUI_EXPECTED_DIRECTOR_TRANSPORT
const expectedPackageBuildKind = process.env.BAREOS_WEBUI_EXPECTED_BUILD_KIND
const isReadonlyProfile = profile === 'readonly'
const isMultiDirectorProfile
  = process.env.BAREOS_WEBUI_PROXY_ENABLE_MULTI_DIRECTOR === '1'
const LOGIN_ATTEMPTS = 3
const LOGIN_RESULT_TIMEOUT_MS = 10_000

test('temporarily previews subscription links in a non-subscription package', async ({ page }) => {
  await page.clock.install({ time: new Date('2026-12-03T12:00:00Z') })
  await page.goto('/bareos/')
  await expect(page.getByTestId('login-form')).toBeVisible()
  test.skip(await page.getByTestId('login-subscription-offering').count() > 0,
    'Requires a non-subscription WebUI package')
  await expect(page.getByTestId('login-commercial-offering')).toBeVisible()

  await page.goto('/bareos/?foo=bar&preview=subscription#/login')
  await expect(page.getByTestId('login-subscription-offering')).toBeVisible()
  await expect(page.getByTestId('subscription-preview')).toBeVisible()
  await expect(page).not.toHaveURL(/preview=subscription/)
  await expect(page).toHaveURL(/foo=bar/)
  await page.clock.fastForward(30_000)
  await page.reload()
  await expect(page.getByTestId('login-subscription-offering')).toBeVisible()
  await page.clock.fastForward(30_001)
  await expect(page.getByTestId('login-commercial-offering')).toBeVisible()
  await expect(page.getByTestId('subscription-preview')).toHaveCount(0)
  await page.goto('/bareos/?preview=subscription')
  await expect(page.getByTestId('subscription-preview')).toBeVisible()
})

test('keeps the preview through login and restores menus when it expires', async ({ page }) => {
  async function expectPreviewUnobstructed() {
    const banner = page.getByTestId('subscription-preview')
    await expect(banner).toBeVisible()
    await expect(banner).toBeInViewport()
    expect(await banner.evaluate((element) => {
      const rect = element.getBoundingClientRect()
      const topElement = document.elementFromPoint(rect.left + rect.width / 2, rect.top + rect.height / 2)
      return element.contains(topElement)
    })).toBe(true)
  }

  await page.clock.install({ time: new Date('2026-12-03T12:00:00Z') })
  let authenticated = false
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok' }))
      } else if (message.type === 'command') {
        socket.send(JSON.stringify({
          type: 'response',
          id: message.id,
          data: { header: { binary_info: 'Bareos community', version: '26.0.0' } },
        }))
      }
    })
  })

  await page.goto('/bareos/')
  await expect(page.getByTestId('login-form')).toBeVisible()
  test.skip(await page.getByTestId('login-subscription-offering').count() > 0,
    'Requires a non-subscription WebUI package')
  await page.goto('/bareos/?preview=subscription')
  await expect(page.getByTestId('login-subscription-offering')).toBeVisible()
  await page.getByRole('textbox', { name: 'Username' }).fill('admin')
  await page.getByRole('textbox', { name: 'Password' }).fill('admin')
  await page.getByTestId('login-submit').click()
  await expect(page.getByTestId('director-status-label')).toContainText('Connected')
  await expectPreviewUnobstructed()
  await expect(page.getByTestId('unsupported-build-ribbon')).toBeVisible()
  await page.getByTestId('account-menu').click()
  await expect(page.getByTestId('menu-offering-support-center')).toBeVisible()
  await page.keyboard.press('Escape')
  await page.setViewportSize({ width: 390, height: 844 })
  await expectPreviewUnobstructed()
  await page.getByTestId('mobile-drawer-toggle').click()
  await expect(page.getByTestId('drawer-offering-support-center')).toBeVisible()
  await page.clock.fastForward(60_001)
  await expect(page.getByTestId('subscription-preview')).toHaveCount(0)
  await expect(page.getByTestId('drawer-offering-evaluation')).toBeVisible()
  await expect(page.getByTestId('drawer-offering-support-center')).toHaveCount(0)
  await expect(page.getByTestId('unsupported-build-ribbon')).toBeVisible()
  await page.locator('.q-drawer__backdrop').click({
    position: { x: 380, y: 100 },
  })
  await expect(page.locator('.q-drawer')).toBeHidden()
  await expect(page.locator('.q-drawer__backdrop')).toBeHidden()
  await page.setViewportSize({ width: 1280, height: 720 })
  await expect(page.locator('.q-drawer__backdrop')).toBeHidden()
  await page.getByTestId('account-menu').click()
  await expect(page.getByTestId('menu-offering-evaluation')).toBeVisible()
  await expect(page.getByTestId('menu-offering-support-center')).toHaveCount(0)
})

test('subscription packages remain subscription packages when preview is requested', async ({ page }) => {
  await page.goto('/bareos/')
  await expect(page.getByTestId('login-form')).toBeVisible()
  test.skip(await page.getByTestId('login-subscription-offering').count() === 0,
    'Requires a subscription WebUI package')
  await page.goto('/bareos/?preview=subscription')
  await expect(page.getByTestId('login-subscription-offering')).toBeVisible()
  await expect(page.getByTestId('subscription-preview')).toHaveCount(0)
})

test('expires the preview when a suspended tab becomes visible', async ({ page }) => {
  await page.clock.install({ time: new Date('2026-12-03T12:00:00Z') })
  await page.goto('/bareos/')
  await expect(page.getByTestId('login-form')).toBeVisible()
  test.skip(await page.getByTestId('login-subscription-offering').count() > 0,
    'Requires a non-subscription WebUI package')
  await page.goto('/bareos/?preview=subscription')
  await expect(page.getByTestId('subscription-preview')).toBeVisible()
  await page.clock.setSystemTime(new Date('2026-12-03T12:01:01Z'))
  await page.evaluate(() => document.dispatchEvent(new Event('visibilitychange')))
  await expect(page.getByTestId('login-commercial-offering')).toBeVisible()
  await expect(page.getByTestId('subscription-preview')).toHaveCount(0)
})

test('does not renew the preview on reload when tab storage is unavailable', async ({ page }) => {
  await page.addInitScript(() => {
    const getItem = Storage.prototype.getItem
    const setItem = Storage.prototype.setItem
    Storage.prototype.getItem = function (key) {
      if (key === 'bareos-webui.subscriptionPreviewExpiry') throw new Error('Storage unavailable')
      return getItem.call(this, key)
    }
    Storage.prototype.setItem = function (key, value) {
      if (key === 'bareos-webui.subscriptionPreviewExpiry') throw new Error('Storage unavailable')
      return setItem.call(this, key, value)
    }
  })
  await page.goto('/bareos/')
  await expect(page.getByTestId('login-form')).toBeVisible()
  test.skip(await page.getByTestId('login-subscription-offering').count() > 0,
    'Requires a non-subscription WebUI package')
  await page.goto('/bareos/?preview=subscription#/dashboard')
  await expect(page.getByTestId('login-subscription-offering')).toBeVisible()
  await page.reload()
  await expect(page.getByTestId('login-commercial-offering')).toBeVisible()
  await expect(page.getByTestId('subscription-preview')).toHaveCount(0)
})

for (const [description, binaryInfo, promoted] of [
  ['community', ['Bareos community', 'Bareos community'], true],
  ['mixed', ['Bareos community', 'Bareos subscription'], true],
  ['subscription', ['Bareos subscription', 'Bareos subscription'], false],
]) {
  test(`shows commercial offerings for ${description} directors`, async ({ page }) => {
    await page.clock.install({ time: new Date('2026-12-03T12:00:00Z') })
    let authenticated = false
    const directors = ['bareos-dir', 'bareos-dir-2']
    async function mockDirectorConnection(targetPage) {
      await targetPage.route('**/api/**', async (route) => {
        const url = new URL(route.request().url())
        if (url.pathname.endsWith('/directors')) {
          await route.fulfill({ json: { type: 'director_list', directors } })
        } else if (url.pathname.endsWith('/session') && authenticated) {
          await route.fulfill({
            json: { authenticatedDirectors: directors.map(director => ({ director, username: 'admin' })) },
          })
        } else {
          await route.fulfill({ status: 401, json: {} })
        }
      })
      await targetPage.routeWebSocket('**/ws', (socket) => {
        let director = ''
        socket.onMessage((data) => {
          const message = JSON.parse(data)
          if (message.type === 'session') {
            director = message.director
            socket.send(JSON.stringify({ type: 'auth_ok' }))
          } else if (message.type === 'command') {
            const header = {
              binary_info: binaryInfo[directors.indexOf(director)],
              version: '26.0.0',
            }
            socket.send(JSON.stringify({ type: 'response', id: message.id, data: { header } }))
          }
        })
      })
    }
    async function expectSupportTooltip(prefix) {
      const link = page.getByTestId(`${prefix}-offering-support-center`)
      const tooltip = page.getByRole('tooltip').filter({ hasText: 'Support contract required.' })
      await link.hover()
      await expect(tooltip).toBeVisible()
      await expect(link).toHaveAttribute('aria-describedby', await tooltip.getAttribute('id'))
      await page.getByTestId(`${prefix}-offering-subscription-repository`).hover()
      await expect(tooltip).toHaveCount(0)
      await page.keyboard.press('Tab')
      await link.focus()
      await expect(tooltip).toBeVisible()
      await expect(link).toHaveAttribute('aria-describedby', await tooltip.getAttribute('id'))
      await page.keyboard.press('Escape')
      await expect(tooltip).toHaveCount(0)
    }
    await mockDirectorConnection(page)

    await page.goto('/bareos/')
    await expect(page.getByTestId('login-form')).toBeVisible()
    const subscriptionPackage = expectedPackageBuildKind
      ? expectedPackageBuildKind === 'subscription'
      : await page.getByTestId('login-subscription-offering').count() > 0
    const expectedOfferings = !subscriptionPackage
      ? [
          ['evaluation', 'https://www.bareos.com/try/'],
          ['subscription', 'https://www.bareos.com/product/subscription/'],
          ['support', 'https://www.bareos.com/product/support/'],
          ['expert-circle', 'https://www.bareos.com/meet/'],
        ]
      : [
          ['support-center', 'https://servicedesk.bareos.com/'],
          ['subscription-repository', 'https://download.bareos.com/bareos/'],
          ['subscription-faq', 'https://servicedesk.bareos.com/help/en-us/3-subscription'],
          ['training', 'https://www.bareos.com/learn/training/'],
          ['expert-circle', 'https://www.bareos.com/meet/'],
        ]
    const securityWarning = page.locator('.q-banner.bg-warning[role="alert"]')
    if (subscriptionPackage) {
      await expect(page.getByTestId('login-subscription-offering')).toBeVisible()
      await expect(page.getByTestId('login-commercial-offering')).toHaveCount(0)
      for (const [id, url] of expectedOfferings) {
        await expect(page.getByTestId(`login-offering-${id}`)).toHaveAttribute('href', url)
        await expect(page.getByTestId(`login-offering-${id}`)).toHaveCSS('border-radius', '6px')
        await expect(page.getByTestId(`login-offering-${id}`)).toHaveCSS('border-top-width', '1px')
      }
      const supportLink = page.getByTestId('login-offering-support-center')
      const supportTooltip = page.getByRole('tooltip').filter({ hasText: 'Support contract required.' })
      await expect(supportTooltip).toHaveCount(0)
      await supportLink.hover()
      await expect(supportTooltip).toBeVisible()
      await expect(supportLink).toHaveAttribute('aria-describedby', await supportTooltip.getAttribute('id'))
      await page.getByTestId('login-offering-subscription-repository').hover()
      await expect(supportTooltip).toHaveCount(0)
      await page.keyboard.press('Tab')
      await supportLink.focus()
      await expect(supportTooltip).toBeVisible()
      await expect(supportLink).toHaveAttribute('aria-describedby', await supportTooltip.getAttribute('id'))
      await page.keyboard.press('Escape')
      await expect(supportTooltip).toHaveCount(0)
      await page.setViewportSize({ width: 390, height: 844 })
      await page.getByTestId('login-offering-support-center').scrollIntoViewIfNeeded()
      await expect(page.getByTestId('login-offering-support-center')).toBeInViewport()
      await page.setViewportSize({ width: 1280, height: 720 })
    } else {
      await expect(page.getByTestId('login-commercial-offering')).toBeVisible()
      await expect(page.getByTestId('login-subscription-offering')).toHaveCount(0)
      await page.getByTestId('commercial-offering-support').hover()
      await expect(page.getByRole('tooltip').filter({ hasText: 'Support contract required.' })).toHaveCount(0)
    }
    await expect(securityWarning).toBeVisible()
    await expect(page.getByTestId('unsupported-build-sash')).toHaveCount(0)
    authenticated = true
    await page.reload()
    await expect(page.getByTestId('director-status-label')).toContainText('Connected')
    await expect.poll(() => page.evaluate(() => localStorage.getItem('bareos-webui.buildKind')))
      .toBe(promoted ? 'community' : 'subscription')

    await page.getByTestId('account-menu').click()
    const accountMenu = page.locator('.q-menu')
    await expect(accountMenu.getByText('Documentation')).toBeVisible()
    await expect(accountMenu.getByText('Issue Tracker')).toBeVisible()
    await expect(accountMenu.locator('[data-testid^="menu-offering-"]'))
      .toHaveCount(expectedOfferings.length)
    for (const [id, url] of expectedOfferings) {
      await expect(page.getByTestId(`menu-offering-${id}`))
        .toHaveAttribute('href', url)
    }
    if (subscriptionPackage) await expectSupportTooltip('menu')

    await page.keyboard.press('Escape')
    await page.setViewportSize({ width: 390, height: 844 })
    await page.getByTestId('mobile-drawer-toggle').click()
    const drawer = page.locator('.q-drawer')
    await expect(drawer.getByText('Documentation')).toBeVisible()
    await expect(drawer.getByText('Issue Tracker')).toBeVisible()
    await expect(drawer.locator('[data-testid^="drawer-offering-"]'))
      .toHaveCount(expectedOfferings.length)
    for (const [id, url] of expectedOfferings) {
      await expect(page.getByTestId(`drawer-offering-${id}`))
        .toHaveAttribute('href', url)
    }
    if (subscriptionPackage) await expectSupportTooltip('drawer')
    await page.locator('.q-drawer__backdrop').click({
      position: { x: 380, y: 100 },
    })
    await expect(drawer).toBeHidden()
    await expect(page.locator('.q-drawer__backdrop')).toBeHidden()
    await page.setViewportSize({ width: 1280, height: 720 })
    await expect(page.locator('.q-drawer__backdrop')).toBeHidden()

    const ribbon = page.getByTestId('unsupported-build-ribbon')
    const statusbar = page.getByTestId('statusbar-commercial-offering')
    await expect(page).toHaveTitle(promoted ? 'Bareos WebUI (unsupported build)' : 'Bareos WebUI')
    if (promoted) {
      await expect(ribbon).toContainText('not for production use')
      await expect(statusbar).toBeVisible()
      const ribbonBox = await ribbon.boundingBox()
      const warningBox = await securityWarning.boundingBox()
      expect(ribbonBox.x).toBeCloseTo(warningBox.x, 0)
      expect(ribbonBox.width).toBeCloseTo(warningBox.width, 0)
      await page.setViewportSize({ width: 390, height: 844 })
      const narrowRibbonBox = await ribbon.boundingBox()
      const narrowWarningBox = await securityWarning.boundingBox()
      expect(narrowRibbonBox.x).toBeCloseTo(narrowWarningBox.x, 0)
      expect(narrowRibbonBox.width).toBeCloseTo(narrowWarningBox.width, 0)
      await page.setViewportSize({ width: 1280, height: 720 })
      await page.getByTestId('unsupported-build-ribbon-close').click()
      await expect(ribbon).toHaveCount(0)
      await expect(page.locator('.q-notification')).toHaveCount(0)
      await page.reload()
      await expect(page.getByTestId('director-status-label')).toContainText('Connected')
      await expect(ribbon).toHaveCount(0)
      const newTab = await page.context().newPage()
      await mockDirectorConnection(newTab)
      await newTab.goto('/bareos/')
      await expect(newTab.getByTestId('unsupported-build-ribbon')).toBeVisible()
      await newTab.close()
      await page.goto('/bareos/#/login?mode=add&director=bareos-dir')
      await expect(page.getByTestId('login-form')).toBeVisible()
      await page.goto('/bareos/#/dashboard')
      await expect(page.getByTestId('director-status-label')).toContainText('Connected')
      await expect(ribbon).toHaveCount(0)
    } else {
      await expect(ribbon).toHaveCount(0)
      await expect(statusbar).toHaveCount(0)
    }

    await page.goto('/bareos/#/director?tab=subscription')
    await expect(page.getByTestId('commercial-offering-card')).toHaveCount(promoted ? 1 : 0)
    authenticated = false
    await page.goto('/bareos/')
    await expect(page.getByTestId('login-commercial-offering'))
      .toHaveCount(subscriptionPackage ? 0 : 1)
    await expect(page.getByTestId('login-subscription-offering'))
      .toHaveCount(subscriptionPackage ? 1 : 0)
    if (subscriptionPackage) {
      for (const [id, url] of expectedOfferings) {
        await expect(page.getByTestId(`login-offering-${id}`)).toHaveAttribute('href', url)
      }
    }
    if (promoted) {
      authenticated = true
      await page.reload()
      await expect(page.getByTestId('director-status-label')).toContainText('Connected')
      await expect(ribbon).toHaveCount(0)
      await page.clock.fastForward('24:00:00')
      await expect(ribbon).toBeVisible()
    }
  })
}

async function expectConnected(page) {
  await expect(page.locator('[data-testid="director-status-label"]')).toContainText(
    'Connected'
  )

  if (expectedDirectorTransport) {
    await page.locator('[data-testid="director-scope-control"]').click()
    await expect(
      page.locator('[data-testid="director-scope-menu"]')
    ).toContainText(expectedDirectorTransport)
    await page.keyboard.press('Escape')
  }
}

async function login(
  page,
  {
    loginUsername = username,
    loginPassword = password,
    shouldSucceed = true,
  } = {}
) {
  const loginForm = page.locator('[data-testid="login-form"]')
  const loginError = page.locator('[data-testid="login-error"]')

  for (let attempt = 1; attempt <= LOGIN_ATTEMPTS; attempt += 1) {
    await page.goto('/bareos/')
    await page.waitForFunction(() => (
      window.location.hash === '#/dashboard'
      || document.querySelector('[data-testid="login-form"]')
    ), { timeout: LOGIN_RESULT_TIMEOUT_MS })

    if (page.url().endsWith('/#/dashboard')) {
      if (!shouldSucceed) {
        throw new Error('Invalid credentials unexpectedly restored a session')
      }
      await expectConnected(page)
      return
    }

    await expect(loginForm).toBeVisible()
    await page.getByLabel('Username').fill(loginUsername)
    await page.getByLabel('Password').fill(loginPassword)
    await page.getByRole('button', { name: 'Login' }).click()

    await page.waitForFunction(() => (
      window.location.hash === '#/dashboard'
      || document.querySelector('[data-testid="login-error"]')?.textContent?.trim()
    ), { timeout: LOGIN_RESULT_TIMEOUT_MS })

    if (!shouldSucceed) {
      await expect(loginError).toBeVisible()
      await expect(page).toHaveURL(/#\/login$/)
      return
    }

    if (page.url().endsWith('/#/dashboard')) {
      await expectConnected(page)
      return
    }

    const message = (await loginError.textContent())?.trim() || 'Unknown error'
    const transientConnectionError
      = /connection error|websocket connection failed|could not connect to director/i.test(message)
    if (!transientConnectionError || attempt === LOGIN_ATTEMPTS) {
      throw new Error(`Login failed: ${message}`)
    }

    await page.waitForTimeout(1_000)
  }
}

async function openNav(page, testId, urlPattern) {
  await page.locator(`[data-testid="${testId}"]`).click()
  await page.waitForURL(urlPattern)
}

async function openConsole(page) {
  const consoleOutput = page.locator('[data-testid="console-output"]')
  await page.goto('/bareos/#/console-popup')
  await expect(consoleOutput).toBeVisible()

  for (let attempt = 0; attempt < 2; attempt += 1) {
    try {
      await expect(consoleOutput).toContainText('Connected to bareos-dir', {
        timeout: 5000,
      })
      return consoleOutput
    } catch {
      await page.getByTitle('Reconnect').click()
    }
  }

  await expect(consoleOutput).toContainText('Connected to bareos-dir')
  return consoleOutput
}

async function selectFirstQOption(
  page,
  testId,
  {
    optionTimeoutMs = 5000,
    selected,
    hasText,
  } = {}
) {
  const field = page.locator(`[data-testid="${testId}"]`)
    .locator('xpath=ancestor::*[contains(@class,"q-field")]')
    .first()
  const combobox = field.getByRole('combobox')
  await expect(field).toBeVisible({ timeout: 20000 })

  for (let attempt = 0; attempt < 3; attempt += 1) {
    try {
      await combobox.click()
      const listboxId = await combobox.getAttribute('aria-controls')
      if (!listboxId) {
        throw new Error(`Could not find the option list for ${testId}`)
      }
      let options = page.locator(`[id="${listboxId}"]`).getByRole('option')
      if (hasText) {
        options = options.filter({ hasText })
      }
      const option = options.first()
      await expect(option).toBeVisible({ timeout: optionTimeoutMs })
      await option.click()
      if (selected) {
        await selected()
      }
      return
    } catch {
      await page.keyboard.press('Escape')
      await page.waitForTimeout(300)
    }
  }

  throw new Error(`Could not open option menu for ${testId}`)
}

async function waitForQSelectReady(page, testId) {
  const field = page.locator(`[data-testid="${testId}"]`)
    .locator('xpath=ancestor::*[contains(@class,"q-field")]')
    .first()
  await expect(field).toBeVisible({ timeout: 20000 })
  await expect(field).not.toHaveClass(/q-field--loading/, { timeout: 20000 })
  await expect(field).not.toHaveClass(/q-field--disabled/, { timeout: 20000 })
}

test('logs in and shows the dashboard', async ({ page }) => {
  await login(page)
  const recentJobsCard = page.locator('.q-card').filter({
    hasText: 'Most recent job status per job name',
  })
  const totalsCard = page.locator('.q-card').filter({
    hasText: 'Job Totals',
  })

  await expect(page.getByText('Running Jobs', { exact: true })).toBeVisible()
  await expect(recentJobsCard).toBeVisible()
  await expect(recentJobsCard).not.toContainText('No data available')
  await expect(recentJobsCard).toContainText('backup-bareos-fd')
  await expect(totalsCard).not.toContainText('Total Jobs0')
  await expect(totalsCard).not.toContainText('Total Bytes0 B')
})

test('shows a login error for invalid credentials', async ({ page }) => {
  await login(page, {
    loginPassword: `${password}-invalid`,
    shouldSucceed: false,
  })
  await expect(page.locator('[data-testid="login-error"]')).toContainText(
    /Authentication failed|Connection error|Could not log in to any configured director/i
  )
})

test('shows all configured directors in multi-director login mode', async ({
  page,
}) => {
  test.skip(
    !isMultiDirectorProfile,
    'multi-director login checks only apply to multi-director smoke'
  )

  await page.goto('/bareos/')
  await expect(page.locator('[data-testid="login-form"]')).toBeVisible()

  const targetDirectors = page.locator('[data-testid="login-target-directors"]')
  await expect(targetDirectors).toBeVisible()
  await expect(targetDirectors).toContainText('bareos-dir')
  await expect(targetDirectors).toContainText('bareos-dir-2')
  await expect(targetDirectors).toContainText('Not yet logged in')
  await expect(page.locator('[data-testid="login-director"]')).toHaveCount(0)

  await page.getByLabel('Username').fill(username)
  await page.getByLabel('Password').fill(password)
  await page.getByRole('button', { name: 'Login' }).click()
  await page.waitForURL(/#\/dashboard$/)
  await expectConnected(page)
})

test('reconnects the console session on demand', async ({ page }) => {
  await login(page)

  const consoleOutput = await openConsole(page)

  await page.getByTitle('Reconnect').click()
  await expect(consoleOutput).toContainText('Console disconnected.')
  await expect(consoleOutput).toContainText('Connected to bareos-dir')
})

test('reconnects the console after typing exit', async ({ page }) => {
  await login(page)

  const consoleOutput = await openConsole(page)

  await consoleOutput.click()
  await page.keyboard.type('exit')
  await page.keyboard.press('Enter')
  await expect(consoleOutput).toContainText('Console disconnected.')

  await page.getByTitle('Reconnect').click()
  await expect(consoleOutput).toContainText('Connected to bareos-dir')

  await consoleOutput.click()
  await page.keyboard.type('status director')
  await page.keyboard.press('Enter')
  await expect(consoleOutput).toContainText('status director')
})

test('lets slow jobs requests finish before automatic refresh', async ({ page }) => {
  await page.clock.install()
  let authenticated = false
  let holdCounts = false
  let holdFilteredCounts = false
  let jobName = 'initial-job'
  const counts = []
  const delayedCounts = []
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok' }))
      } else if (message.type === 'command') {
        let jobs = []
        if (message.command.startsWith('list jobs count')) {
          counts.push(message.command)
          if (holdCounts && (message.command === 'list jobs count' || holdFilteredCounts)) {
            delayedCounts.push({ socket, id: message.id })
            return
          }
          jobs = [{ count: '1' }]
        } else if (message.command.startsWith('llist jobs reverse')) {
          jobs = [{ jobid: '1', name: jobName, jobstatus: message.command.includes('jobstatus=') ? 'E' : 'T' }]
        }
        socket.send(JSON.stringify({
          type: 'response',
          id: message.id,
          data: { jobs, header: { binary_info: 'Bareos community', version: '26.0.0' } },
        }))
      }
    })
  })

  await page.goto('/bareos/')
  await page.getByLabel('Username').fill('admin')
  await page.getByLabel('Password').fill('admin')
  await page.getByRole('button', { name: 'Login' }).click()
  await expect(page.getByTestId('director-status-label')).toContainText('Connected')
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await expect(page.locator('tbody').getByText('initial-job', { exact: true })).toBeVisible()

  await page.clock.pauseAt((await page.evaluate(() => Date.now())) + 1_000)
  holdCounts = true
  jobName = 'slow-result'
  await page.locator('.jobs-list-header__actions button').click()
  await expect.poll(() => delayedCounts.length).toBe(1)
  await page.clock.runFor(11_000)
  delayedCounts[0].socket.send(JSON.stringify({
    type: 'response',
    id: delayedCounts[0].id,
    data: { jobs: [{ count: '1' }] },
  }))
  await expect(page.locator('tbody').getByText('slow-result', { exact: true })).toBeVisible()
  expect(delayedCounts).toHaveLength(1)

  holdCounts = false
  jobName = 'automatic-result'
  const previousCounts = counts.length
  await page.clock.runFor(9_000)
  await expect.poll(() => counts.length).toBe(previousCounts + 1)
  await expect(page.locator('tbody').getByText('automatic-result', { exact: true })).toBeVisible()

  holdCounts = true
  await page.locator('.jobs-list-header__actions button').click()
  await expect.poll(() => delayedCounts.length).toBe(2)
  jobName = 'filtered-result'
  await page.getByLabel('Status', { exact: true }).click()
  await page.getByRole('option', { name: 'Failure', exact: true }).click()
  await page.keyboard.press('Escape')
  await expect.poll(() => counts.includes('list jobs count jobstatus=E,e,f')).toBe(true)
  await expect(page.locator('tbody').getByText('filtered-result', { exact: true })).toBeVisible()
  holdFilteredCounts = true
  await page.locator('.jobs-list-header__actions button').click()
  await expect.poll(() => delayedCounts.length).toBe(3)
  jobName = 'filtered-refresh-result'
  delayedCounts[1].socket.send(JSON.stringify({
    type: 'error',
    id: delayedCounts[1].id,
    message: 'Old count failed',
  }))
  delayedCounts[2].socket.send(JSON.stringify({
    type: 'response',
    id: delayedCounts[2].id,
    data: { jobs: [{ count: '1' }] },
  }))
  await expect(page.locator('tbody').getByText('filtered-refresh-result', { exact: true })).toBeVisible()
  await expect(page.getByText('Old count failed', { exact: true })).toHaveCount(0)
})

test('filters all failure statuses as one selection', async ({ page }) => {
  const commandSessions = []
  const failureJobs = ['E', 'e', 'f'].map((status, index) => ({
    jobid: String(index + 1),
    name: `failure-${status}`,
    clientname: 'client-a',
    jobstatus: status,
    starttime: '2026-12-28 12:00:00',
  }))
  let authenticated = false
  let countBehavior = 'success'
  const delayedCounts = []
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    const commands = []
    commandSessions.push(commands)
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok' }))
      } else if (message.type === 'command') {
        commands.push(message.command)
        const status = message.command.match(/(?:^| )jobstatus=([A-Za-z,]+)(?: |$)/)?.[1]
        const selectedJobs = failureJobs.filter((job) => status?.split(',').includes(job.jobstatus))
        if (message.command === 'list jobs count jobstatus=E,e,f') {
          if (countBehavior === 'fail') {
            socket.send(JSON.stringify({ type: 'error', id: message.id, message: 'Count unavailable' }))
            return
          }
          if (countBehavior === 'delay') {
            delayedCounts.push({ socket, id: message.id, commands })
            return
          }
        }
        let jobs = []
        if (message.command.startsWith('list jobs count')) {
          jobs = [{ count: String(selectedJobs.length) }]
        } else if (message.command === 'llist jobs days=1') {
          jobs = failureJobs
        } else if (message.command.startsWith('llist jobs') && status) {
          jobs = selectedJobs
        }
        socket.send(JSON.stringify({
          type: 'response',
          id: message.id,
          data: { jobs, header: { binary_info: 'Bareos community', version: '26.0.0' } },
        }))
      }
    })
  })

  await page.goto('/bareos/')
  await page.getByLabel('Username').fill('admin')
  await page.getByLabel('Password').fill('admin')
  await page.getByRole('button', { name: 'Login' }).click()
  await expect(page.getByTestId('director-status-label')).toContainText('Connected')
  const failed = page.getByRole('link').filter({ has: page.locator('.stat-label', { hasText: 'Failed' }) })
  await expect(failed.locator('.stat-number')).toHaveText('3')
  await failed.click()
  await expect.poll(() => new URLSearchParams(page.url().split('?')[1]).get('status'))
    .toBe('E,e,f')
  for (const label of ['Terminated with errors', 'Non-fatal error', 'Fatal error']) {
    await expect(page.locator('tbody').getByText(label, { exact: true })).toBeVisible()
  }

  await page.goto('/bareos/#/jobs?status=f')
  const previousSessions = commandSessions.length
  await page.reload()

  const failureChip = page.locator('.q-chip').filter({ hasText: 'Status: Failure' })
  await expect(failureChip).toHaveCount(1)
  await expect.poll(() => commandSessions.slice(previousSessions).some((commands) => (
    commands.includes('list jobs count jobstatus=E,e,f')
      && commands.includes('llist jobs reverse limit=3 offset=0 jobstatus=E,e,f')
  ))).toBe(true)
  for (const label of ['Terminated with errors', 'Non-fatal error', 'Fatal error']) {
    await expect(page.locator('tbody').getByText(label, { exact: true })).toBeVisible()
  }

  const refresh = page.locator('.jobs-list-header__actions button')
  countBehavior = 'fail'
  await refresh.click()
  await expect(page.getByText('Count unavailable', { exact: true })).toBeVisible()
  await expect(page.locator('tbody').getByText('Fatal error', { exact: true })).toHaveCount(0)
  countBehavior = 'success'
  await refresh.click()
  await expect(page.getByText('Count unavailable', { exact: true })).toHaveCount(0)
  await expect(page.locator('tbody').getByText('Fatal error', { exact: true })).toBeVisible()

  countBehavior = 'delay'
  await refresh.click()
  await expect.poll(() => delayedCounts.length).toBe(1)
  countBehavior = 'success'
  const directCommands = delayedCounts[0].commands
  const priorLists = directCommands.filter(command => command.startsWith('llist jobs reverse limit=3')).length
  await refresh.click()
  await expect.poll(() => directCommands.filter(
    command => command.startsWith('llist jobs reverse limit=3')
  ).length).toBeGreaterThan(priorLists)
  countBehavior = 'delay'
  await refresh.click()
  await expect.poll(() => delayedCounts.length).toBe(2)
  const latestLists = directCommands.filter(command => command.startsWith('llist jobs reverse limit=3')).length
  delayedCounts[0].socket.send(JSON.stringify({
    type: 'error',
    id: delayedCounts[0].id,
    message: 'Old count failed',
  }))
  delayedCounts[1].socket.send(JSON.stringify({
    type: 'response',
    id: delayedCounts[1].id,
    data: { jobs: [{ count: '3' }] },
  }))
  await expect.poll(() => directCommands.filter(
    command => command.startsWith('llist jobs reverse limit=3')
  ).length).toBeGreaterThan(latestLists)
  await expect(page.getByText('Old count failed', { exact: true })).toHaveCount(0)
  await expect(page.locator('tbody').getByText('Fatal error', { exact: true })).toBeVisible()

  countBehavior = 'success'
  failureJobs.push(...Array.from({ length: 25 }, (_, index) => ({
    jobid: String(index + 4),
    name: `failure-extra-${index}`,
    clientname: 'client-a',
    jobstatus: 'E',
    starttime: '2026-12-28 12:00:00',
  })), {
    jobid: '29',
    name: 'fallback-newest',
    clientname: 'client-a',
    jobstatus: 'f',
    starttime: '',
    endtime: '2027-01-01 12:00:00',
  })
  await refresh.click()
  await expect(page.locator('tbody tr')).toHaveCount(25)
  await expect(page.locator('tbody tr').first()).toContainText('fallback-newest')
  await page.getByRole('button', { name: 'Next page' }).click()
  await expect(page.locator('tbody tr')).toHaveCount(4)
  await expect(page.locator('tbody tr').last()).toContainText('failure-E')
  await page.getByTestId('jobs-results-search').fill('fallback-newest')
  await expect(page.locator('tbody tr')).toHaveCount(1)
  await expect(page.locator('tbody tr').first()).toContainText('fallback-newest')
  await page.getByTestId('jobs-results-search').clear()

  await failureChip.locator('.q-chip__icon--remove').click()
  await expect(failureChip).toHaveCount(0)
  await page.getByLabel('Status', { exact: true }).click()
  const failureOption = page.getByRole('option', { name: 'Failure', exact: true })
  await expect(failureOption).toHaveCount(1)
  await failureOption.click()
  await expect(failureChip).toHaveCount(1)
  await expect.poll(() => new URLSearchParams(page.url().split('?')[1]).get('status'))
    .toBe('E,e,f')

  await page.keyboard.press('Escape')
  await page.getByLabel('Status', { exact: true }).click()
  await page.getByRole('option', { name: 'OK', exact: true }).click()
  await page.keyboard.press('Escape')
  await expect.poll(() => commandSessions.slice(previousSessions).some(commands => (
    commands.includes('list jobs count jobstatus=E,e,f,T')
  ))).toBe(true)
  await failureChip.locator('.q-chip__icon--remove').click()
  await expect(failureChip).toHaveCount(0)
  await expect.poll(() => new URLSearchParams(page.url().split('?')[1]).get('status'))
    .toBe('T')
})

test('marks multi-director job totals incomplete when a count fails', async ({ page }) => {
  let authenticated = false
  let failureMessage = 'Count unavailable'
  const directors = [
    { director: 'bareos-dir', username: 'admin' },
    { director: 'other-dir', username: 'admin' },
  ]
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: directors.map(item => item.director) } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: directors } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: directors } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    let target
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        target = message.director
        socket.send(JSON.stringify({ type: 'auth_ok' }))
      } else if (message.type === 'command') {
        if (target === 'other-dir' && message.command.startsWith('list jobs count')) {
          socket.send(JSON.stringify({ type: 'error', id: message.id, message: failureMessage }))
          return
        }
        let jobs = []
        if (message.command.startsWith('list jobs count')) {
          jobs = [{ count: '1' }]
        } else if (message.command.startsWith('llist jobs')) {
          jobs = [{ jobid: '1', name: 'successful-director-job', jobstatus: 'T' }]
        }
        socket.send(JSON.stringify({
          type: 'response',
          id: message.id,
          data: { jobs, header: { binary_info: 'Bareos community', version: '26.0.0' } },
        }))
      }
    })
  })
  await page.goto('/bareos/')
  await page.getByLabel('Username').fill('admin')
  await page.getByLabel('Password').fill('admin')
  await page.getByRole('button', { name: 'Login' }).click()
  await expect(page.getByTestId('director-status-label')).toContainText('Connected')
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').getByRole('button', { name: 'Select all' }).click()
  await page.keyboard.press('Escape')
  const warning = page.getByTestId('jobs-incomplete')
  await expect(warning).toContainText('Jobs and totals exclude directors that could not be loaded.')
  await expect(warning).toContainText('other-dir')
  await expect(warning).toContainText('Count unavailable')
  await expect(page.locator('tbody').getByText('successful-director-job', { exact: true })).toBeVisible()
  failureMessage = 'Please log in to director "other-dir" first.'
  await page.locator('.jobs-list-header__actions button').click()
  await expect(warning).toContainText(failureMessage)
})

test('opens jobs and job details through the real director connection', async ({
  page,
}) => {
  await login(page)
  await openNav(page, 'nav-jobs', /#\/jobs/)

  await page.getByLabel('Search in results').fill('backup-bareos-fd')
  const firstRow = page.locator('tbody tr').first()
  await expect(firstRow).toContainText('backup-bareos-fd')

  const jobId = (await firstRow.locator('a.text-primary').first().textContent())?.trim()
  await firstRow.locator('a.text-primary').first().click()

  await expect(page).toHaveURL(/#\/jobs\/\d+/)
  await expect(page.getByText(`Job #${jobId}`, { exact: false })).toBeVisible()
  await expect(page.getByText('Job Summary', { exact: true })).toBeVisible()
  await expect(page.getByText('Job Log', { exact: true })).toBeVisible()
})

test('loads the restore workflow selections', async ({ page }) => {
  test.setTimeout(90000)

  await login(page)
  await openNav(page, 'nav-restore', /#\/restore/)

  await waitForQSelectReady(page, 'restore-source-client')
  await selectFirstQOption(page, 'restore-source-client', {
    selected: () => waitForQSelectReady(page, 'restore-backup-job'),
  })
  await expect(page.locator('[data-testid="restore-backup-job"]')).toBeVisible()
  await waitForQSelectReady(page, 'restore-backup-job')
  await selectFirstQOption(page, 'restore-backup-job', { optionTimeoutMs: 8000 })
  await expect(page.locator('[data-testid="restore-target-client"]')).toBeVisible()
  await expect(page.locator('[data-testid="restore-job"]')).toBeVisible()
  await expect(page.getByText('Browse Files', { exact: true })).toBeVisible()
  await expect(page.locator('[data-testid="restore-submit"]')).toBeDisabled()
})

test('keeps backup loading bound to the latest source selection', async ({ page }) => {
  let authenticated = false
  let failBackups = false
  let holdNextAuth = false
  let holdSourceClients = false
  let pendingSourceClients
  let pendingAuth
  const pending = []
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        if (holdNextAuth) {
          holdNextAuth = false
          pendingAuth = { closed: false }
          socket.onClose(() => { pendingAuth.closed = true })
        } else {
          socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
        }
        return
      }
      if (message.type === 'ping') {
        socket.send(JSON.stringify({ type: 'pong' }))
        return
      }
      if (message.type !== 'command') return
      const reply = (data) => socket.send(JSON.stringify({ type: 'response', id: message.id, data }))
      if (message.command === 'list clients') {
        if (holdSourceClients) {
          holdSourceClients = false
          pendingSourceClients = { reply, socket, commands: [] }
        } else {
          reply({ clients: [{ name: 'client-a' }, { name: 'client-b' }] })
        }
      } else if (message.command.startsWith('llist backups')) {
        if (pendingSourceClients?.socket === socket) pendingSourceClients.commands.push(message.command)
        if (failBackups) {
          reply({ error: { message: 'Backup lookup failed' } })
        } else {
          const request = { command: message.command, reply, closed: false }
          pending.push(request)
          socket.onClose(() => { request.closed = true })
        }
      } else if (message.command === '.jobs type=R') {
        if (pendingSourceClients?.socket === socket) pendingSourceClients.commands.push(message.command)
        reply({ jobs: [{ name: 'RestoreFiles' }] })
      } else if (message.command === 'list filesets') {
        reply({ filesets: { PluginFS: { include: [{ plugin: 'bpipe:file=/data' }] } } })
      } else {
        reply({})
      }
    })
  })

  await login(page)
  await openNav(page, 'nav-restore', /#\/restore/)
  await waitForQSelectReady(page, 'restore-source-client')
  holdSourceClients = true
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'client-a' })
  await expect.poll(() => Boolean(pendingSourceClients)).toBe(true)
  await page.waitForTimeout(200)
  expect(pendingSourceClients.commands).toEqual([])
  pendingSourceClients.reply({ clients: [{ name: 'client-a' }, { name: 'client-b' }] })
  await expect.poll(() => pending.length).toBe(1)
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'client-b' })
  await expect.poll(() => pending.length).toBe(2)
  await expect.poll(() => pending[0].closed).toBe(true)
  await expect(page.getByTestId('restore-backup-job')
    .locator('xpath=ancestor::*[contains(@class,"q-field")]').first()).toHaveClass(/q-field--disabled/)
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'client-a' })
  await expect.poll(() => pending[1].closed).toBe(true)
  await expect.poll(() => pending.length).toBe(3)
  pending[2].reply({ backups: [{ jobid: 42, name: 'Latest A', level: 'F', fileset: 'PluginFS' }] })
  await waitForQSelectReady(page, 'restore-backup-job')
  await selectFirstQOption(page, 'restore-backup-job', { hasText: 'Latest A' })
  await expect(page.getByTestId('restore-plugin-info')).toBeVisible()
  await expect(page.getByTestId('restore-plugin-options')).toBeVisible()
  expect(await page.getByTestId('restore-plugin-options').evaluate((input) => (
    !!(input.compareDocumentPosition(document.querySelector('[data-testid="restore-plugin-info"]'))
      & Node.DOCUMENT_POSITION_FOLLOWING)
  ))).toBe(true)

  failBackups = true
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'client-b' })
  await expect(page.getByTestId('restore-source-error')).toContainText('Backup lookup failed')
  failBackups = false
  await page.getByTestId('restore-source-error').getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => pending.length).toBe(4)
  pending[3].reply({ backups: [{ jobid: 43, name: 'Retry B', level: 'F' }] })
  await waitForQSelectReady(page, 'restore-backup-job')
  await expect(page.getByTestId('restore-source-error')).toHaveCount(0)

  holdNextAuth = true
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'client-a' })
  await expect.poll(() => Boolean(pendingAuth)).toBe(true)
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await expect.poll(() => pendingAuth.closed).toBe(true)

  await openNav(page, 'nav-restore', /#\/restore/)
  const mergeJobs = page.getByLabel('Include related jobs up to the last full backup')
  const mergeFilesets = page.getByLabel('Include all client filesets')
  await expect(mergeJobs).toBeChecked()
  await expect(mergeFilesets).toBeChecked()
  await mergeJobs.click()
  await page.reload()
  await expect(mergeJobs).not.toBeChecked()
  await expect(mergeFilesets).toBeChecked()
  await expect(mergeFilesets).toBeDisabled()
  await mergeJobs.click()
  await expect(mergeFilesets).toBeChecked()
  await mergeFilesets.click()
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await openNav(page, 'nav-restore', /#\/restore/)
  await expect(mergeJobs).toBeChecked()
  await expect(mergeFilesets).not.toBeChecked()
  await mergeJobs.click()
  await page.reload()
  await expect(mergeJobs).not.toBeChecked()
  await expect(mergeFilesets).not.toBeChecked()
  await expect(mergeFilesets).toBeDisabled()
  await page.goto('/bareos/#/restore?mergejobs=1&mergefilesets=1')
  await page.reload()
  await expect(mergeJobs).toBeChecked()
  await expect(mergeFilesets).toBeChecked()
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await page.goto('/bareos/#/restore?client=client-a&director=bareos-dir&jobid=42')
  await expect.poll(() => pending.length).toBe(5)
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=client-b&director=bareos-dir&jobid=43'
  })
  await expect.poll(() => pending.length).toBe(6)
  pending[5].reply({ backups: [{ jobid: 43, name: 'Retry B', level: 'F' }] })
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('Retry B')
  await expect(page).toHaveURL(/jobid=43/)
})

test('retries client and routed backup loads without losing the requested job', async ({ page }) => {
  let authenticated = false
  let failClients = true
  let failBackups = true
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
      } else if (message.type === 'command') {
        let result = {}
        if (message.command === 'list clients') {
          result = failClients ? { error: { message: 'Client lookup failed' } } : { clients: [{ name: 'client-a' }] }
        } else if (message.command === '.jobs type=R') {
          result = { jobs: [{ name: 'RestoreFiles' }] }
        } else if (message.command.startsWith('llist backups')) {
          result = failBackups ? { error: { message: 'Backup lookup failed' } }
            : { backups: [{ jobid: 42, name: 'Backup 42', level: 'F' }] }
        } else if (message.command.startsWith('.bvfs_get_jobids')) {
          result = { jobids: [{ id: 42 }] }
        } else if (message.command.startsWith('.bvfs_lsdirs')) {
          result = { directories: [] }
        } else if (message.command.startsWith('.bvfs_lsfiles')) {
          result = { files: [] }
        }
        socket.send(JSON.stringify({ type: 'response', id: message.id, data: result }))
      } else if (message.type === 'ping') {
        socket.send(JSON.stringify({ type: 'pong' }))
      }
    })
  })

  await login(page)
  await page.goto('/bareos/#/restore?client=client-a&director=bareos-dir&jobid=42')
  await expect(page.getByTestId('restore-clients-error')).toBeVisible()
  await expect(page).toHaveURL(/jobid=42/)
  failClients = false
  await page.getByTestId('restore-clients-error').getByRole('button', { name: 'Retry' }).click()
  await expect(page.getByTestId('restore-source-error')).toContainText('Backup lookup failed')
  await expect(page).toHaveURL(/jobid=42/)
  failBackups = false
  await page.getByTestId('restore-source-error').getByRole('button', { name: 'Retry' }).click()
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('Backup 42')
  await expect(page).toHaveURL(/jobid=42/)
})

test('applies the latest restore route after clients finish loading', async ({ page }) => {
  let authenticated = false
  let holdClients = false
  let failClients = false
  let pendingClients
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
      } else if (message.type === 'ping') {
        socket.send(JSON.stringify({ type: 'pong' }))
      } else if (message.type === 'command') {
        const reply = (data) => socket.send(JSON.stringify({ type: 'response', id: message.id, data }))
        if (message.command === 'list clients' && holdClients && !pendingClients) {
          pendingClients = reply
        } else if (message.command === 'list clients' && failClients) {
          reply({ error: { message: 'Client lookup failed' } })
        } else if (message.command === 'list clients') {
          reply({ clients: [{ name: 'client-a' }, { name: 'client-b' }] })
        } else if (message.command.startsWith('llist backups')) {
          reply({ backups: [
            { jobid: 42, name: 'Backup A', level: 'F' },
            { jobid: 43, name: 'Backup B', level: 'F' },
          ] })
        } else if (message.command.startsWith('.bvfs_get_jobids')) {
          reply({ jobids: [{ id: message.command.includes('jobid=42') ? 42 : 43 }] })
        } else {
          reply({})
        }
      }
    })
  })

  await login(page)
  holdClients = true
  await page.goto('/bareos/#/restore?client=client-a&director=bareos-dir&jobid=42')
  await expect.poll(() => Boolean(pendingClients)).toBe(true)
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=client-b&director=bareos-dir&jobid=43'
  })
  await expect(page).toHaveURL(/client=client-b.*jobid=43/)
  await page.evaluate(() => new Promise(requestAnimationFrame))
  pendingClients({ clients: [{ name: 'client-a' }, { name: 'client-b' }] })
  await expect(page.getByTestId('restore-source-client')).toHaveValue('client-b')
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('Backup B')
  await expect(page).toHaveURL(/jobid=43/)

  await openNav(page, 'nav-jobs', /#\/jobs/)
  holdClients = false
  failClients = true
  await page.goto('/bareos/#/restore?client=client-b&director=bareos-dir&jobid=43')
  await expect(page.getByTestId('restore-clients-error')).toBeVisible()
  failClients = false
  holdClients = true
  pendingClients = null
  await page.getByTestId('restore-clients-error').getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => Boolean(pendingClients)).toBe(true)
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=client-a&director=bareos-dir&jobid=42'
  })
  await expect(page).toHaveURL(/client=client-a.*jobid=42/)
  await page.evaluate(() => new Promise(requestAnimationFrame))
  pendingClients({ clients: [{ name: 'client-a' }, { name: 'client-b' }] })
  await expect(page.getByTestId('restore-source-client')).toHaveValue('client-a')
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('Backup A')
  await expect(page).toHaveURL(/jobid=42/)
})

test('retries a retained restore client after a partial director refresh', async ({ page }) => {
  let authenticated = false
  let holdAggregates = false
  let failBackups = true
  const pendingAggregates = []
  const directors = [
    { director: 'bareos-dir', username: 'admin' },
    { director: 'other-dir', username: 'admin' },
  ]
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: directors.map(item => item.director) } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: directors } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: directors } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    let target
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        target = message.director
        socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
        return
      }
      if (message.type === 'ping') {
        socket.send(JSON.stringify({ type: 'pong' }))
        return
      }
      if (message.type !== 'command') return
      const reply = (data) => socket.send(JSON.stringify({ type: 'response', id: message.id, data }))
      if (message.command === 'llist clients' && holdAggregates) {
        pendingAggregates.push({ target, reply, fail: () => socket.send(JSON.stringify({
          type: 'error', id: message.id, message: 'Client lookup failed',
        })) })
      } else if (message.command === 'list clients' || message.command === 'llist clients' || message.command === '.clients') {
        reply({ clients: target === 'bareos-dir' ? [{ name: 'alpha-client' }, { name: 'retained-client' }] : [{ name: 'beta-client' }] })
      } else if (message.command.startsWith('llist backups')) {
        reply(failBackups ? { error: { message: 'Backup lookup failed' } }
          : { backups: [{ jobid: 42, name: 'Retained backup', level: 'F' }] })
      } else {
        reply({})
      }
    })
  })

  await login(page)
  await openNav(page, 'nav-restore', /#\/restore/)
  await waitForQSelectReady(page, 'restore-source-client')
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').locator('.q-item').filter({ hasText: 'other-dir' }).first().click()
  await page.keyboard.press('Escape')
  await waitForQSelectReady(page, 'restore-source-client')
  holdAggregates = true
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').getByRole('button', { name: 'Select all' }).click()
  await page.keyboard.press('Escape')
  await expect.poll(() => pendingAggregates.length).toBe(2)
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=retained-client&director=bareos-dir&jobid=42'
  })
  await expect(page.getByTestId('restore-source-error')).toContainText('Backup lookup failed')
  pendingAggregates.find(request => request.target === 'bareos-dir').fail()
  pendingAggregates.find(request => request.target === 'other-dir').reply({ clients: [{ name: 'beta-client' }] })
  await expect(page.getByTestId('restore-source-client')).toHaveValue('bareos-dir / retained-client')
  failBackups = false
  await page.getByTestId('restore-source-error').getByRole('button', { name: 'Retry' }).click()
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('Retained backup')
  await expect(page.getByTestId('restore-source-client')).toHaveValue('bareos-dir / retained-client')
})

for (const destination of ['restore', 'settings', 'another job']) {
  const description = destination === 'restore'
    ? 'opens restore for the selected job'
    : `does not open restore after navigating to ${destination} during reconnect`
  test(description, async ({ page }) => {
    let authenticated = false
    let activeSocket
    const pendingAuth = []
    let holdAuth = false
    await page.route('**/api/**', async (route) => {
      const url = new URL(route.request().url())
      if (url.pathname.endsWith('/directors')) {
        await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
      } else if (url.pathname.endsWith('/login')) {
        authenticated = true
        await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
      } else if (url.pathname.endsWith('/session') && authenticated) {
        await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
      } else {
        await route.fulfill({ status: 401, json: {} })
      }
    })
    await page.routeWebSocket('**/ws', (socket) => {
      socket.onMessage((data) => {
        const message = JSON.parse(data)
        if (message.type === 'session') {
          if (holdAuth) {
            const request = { closed: false, reply: () => socket.send(JSON.stringify({
              type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext',
            })) }
            socket.onClose(() => { request.closed = true })
            pendingAuth.push(request)
          } else {
            socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
          }
        } else if (message.type === 'ping') {
          socket.send(JSON.stringify({ type: 'pong' }))
        } else if (message.type === 'command') {
          let result = {}
          if (message.command.startsWith('llist jobid=')) {
            activeSocket = socket
            const jobid = Number(message.command.match(/jobid=(\d+)/)?.[1]) || 42
            result = { jobs: [{ jobid, name: 'Backup', client: 'client-a', type: 'B', jobstatus: 'T' }] }
          } else if (message.command === 'list clients') {
            result = { clients: [{ name: 'client-a' }] }
          } else if (message.command.startsWith('llist backups')) {
            result = { backups: [{ jobid: 42, name: 'Backup', level: 'F' }] }
          } else if (message.command.startsWith('.bvfs_get_jobids')) {
            result = { jobids: [{ id: 42 }] }
          }
          socket.send(JSON.stringify({ type: 'response', id: message.id, data: result }))
        }
      })
    })

    await login(page)
    await page.goto('/bareos/#/jobs/42?director=bareos-dir')
    await expect(page.getByTestId('job-details-restore')).toBeVisible()
    if (destination === 'restore') {
      await page.getByTestId('job-details-restore').click()
      await expect(page).toHaveURL(/#\/restore\?client=client-a&director=bareos-dir&jobid=42/)
      return
    }

    holdAuth = true
    activeSocket.close()
    await expect(page.getByTestId('director-status-label')).not.toContainText('Connected')
    await page.getByTestId('job-details-restore').click()
    await expect.poll(() => pendingAuth.some(request => !request.closed)).toBe(true)
    await page.goto(destination === 'settings'
      ? '/bareos/#/settings'
      : '/bareos/#/jobs/43?director=bareos-dir')
    holdAuth = false
    pendingAuth.filter(request => !request.closed).forEach(request => request.reply())
    await expect(page.getByTestId('director-status-label')).toContainText('Connected')
    await page.evaluate(() => new Promise(resolve => setTimeout(resolve, 300)))
    await expect(page).toHaveURL(destination === 'settings' ? /#\/settings$/ : /#\/jobs\/43\?/)
    if (destination === 'another job') {
      await expect(page.getByText('Job #43', { exact: false })).toBeVisible()
    }
    await expect(page.locator('.q-notification')).toHaveCount(0)
  })
}

test('allows browsing backups when restore-job access is denied', async ({ page }) => {
  let authenticated = false
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
      } else if (message.type === 'ping') {
        socket.send(JSON.stringify({ type: 'pong' }))
      } else if (message.type === 'command') {
        let result = {}
        if (message.command === 'list clients') result = { clients: [{ name: 'client-a' }] }
        if (message.command === '.jobs type=R') result = { error: { message: 'Access denied' } }
        if (message.command.startsWith('llist backups')) result = { backups: [{ jobid: 42, name: 'Backup 42', level: 'F' }] }
        if (message.command.startsWith('.bvfs_get_jobids')) result = { jobids: [{ id: 42 }] }
        if (message.command.startsWith('.bvfs_lsdirs')) result = { directories: [{ name: 'folder', pathid: 7 }] }
        if (message.command.startsWith('.bvfs_lsfiles')) result = { files: [] }
        socket.send(JSON.stringify({ type: 'response', id: message.id, data: result }))
      }
    })
  })
  await login(page)
  await page.goto('/bareos/#/restore?client=client-a&director=bareos-dir&jobid=42')
  await expect(page.getByTestId('restore-jobs-error')).toContainText('Access denied')
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('Backup 42')
  await expect(page.getByText('folder/', { exact: true })).toBeVisible()
  await page.getByText('folder/', { exact: true })
    .locator('xpath=ancestor::tr').locator('.q-checkbox').click()
  await expect(page.getByRole('button', { name: 'Restore', exact: true })).toBeDisabled()
})

test('loads restore choices from the selected director without switching the shared session', async ({ page }) => {
  let authenticated = false
  let holdList = false
  let pendingList
  let holdAggregates = false
  const pendingAggregates = []
  const pending = []
  const directors = [
    { director: 'bareos-dir', username: 'admin' },
    { director: 'other-dir', username: 'admin' },
  ]
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: directors.map(item => item.director) } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: directors } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: directors } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    let target
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        target = message.director
        socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
        return
      }
      if (message.type === 'ping') {
        socket.send(JSON.stringify({ type: 'pong' }))
        return
      }
      if (message.type !== 'command') return
      const reply = (data) => socket.send(JSON.stringify({ type: 'response', id: message.id, data }))
      const clientName = target === 'bareos-dir' ? 'alpha-client' : 'beta-client'
      if (message.command === 'list clients' || message.command === 'llist clients' || message.command === '.clients') {
        if (holdAggregates && message.command === 'llist clients') {
          const request = { closed: false }
          pendingAggregates.push(request)
          socket.onClose(() => { request.closed = true })
        } else if (holdList && target === 'other-dir' && message.command === 'list clients') {
          holdList = false
          pendingList = { closed: false, reply }
          socket.onClose(() => { pendingList.closed = true })
        } else {
          reply({ clients: [{ name: clientName }] })
        }
      } else if (message.command.startsWith('llist backups')) {
        const request = { target, command: message.command, reply, closed: false }
        pending.push(request)
        socket.onClose(() => { request.closed = true })
      } else if (message.command === '.jobs type=R') {
        reply({ jobs: [{ name: `Restore-${target}` }] })
      } else {
        reply({})
      }
    })
  })

  await login(page)
  await openNav(page, 'nav-restore', /#\/restore/)
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').getByRole('button', { name: 'Select all' }).click()
  await page.keyboard.press('Escape')
  await waitForQSelectReady(page, 'restore-source-client')
  holdList = true
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').locator('.q-item').filter({ hasText: 'bareos-dir' }).first().click()
  await expect.poll(() => Boolean(pendingList)).toBe(true)
  if (await page.getByTestId('director-scope-control').getAttribute('aria-expanded') !== 'true') {
    await page.getByTestId('director-scope-control').click()
  }
  await page.getByTestId('director-scope-menu').getByRole('button', { name: 'Select all' }).click()
  await expect(page.getByTestId('director-scope-control')).toContainText('2 directors')
  await expect.poll(() => pendingList.closed).toBe(true)
  await page.keyboard.press('Escape')
  await waitForQSelectReady(page, 'restore-source-client')
  const activeDirector = await page.evaluate(() => JSON.parse(localStorage.getItem('bareos_settings')).directorName)
  await selectFirstQOption(page, 'restore-source-director', { hasText: 'bareos-dir' })
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'alpha-client' })
  await expect.poll(() => pending.length).toBe(1)
  await selectFirstQOption(page, 'restore-source-director', { hasText: 'other-dir' })
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'beta-client' })
  await expect.poll(() => pending.length).toBe(2)
  await expect.poll(() => pending[0].closed).toBe(true)
  expect(pending[1].target).toBe('other-dir')
  expect(pending[1].command).toContain('beta-client')
  pending[1].reply({ backups: [{ jobid: 44, name: 'Other backup', level: 'F' }] })
  await waitForQSelectReady(page, 'restore-backup-job')
  await expect(page.getByTestId('restore-job')).toHaveValue('Restore-other-dir')
  expect(await page.evaluate(() => JSON.parse(localStorage.getItem('bareos_settings')).directorName))
    .toBe(activeDirector)
  await page.goto('/bareos/#/restore?client=beta-client&director=other-dir')
  await page.reload()
  await expect.poll(() => pending.length).toBe(3)
  expect(pending[2].target).toBe('other-dir')
  pending[2].reply({ backups: [{ jobid: 44, name: 'Other backup', level: 'F' }] })
  await waitForQSelectReady(page, 'restore-backup-job')
  await expect(page.getByTestId('restore-source-client')).toHaveValue('other-dir / beta-client')

  await selectFirstQOption(page, 'restore-source-director', { hasText: 'bareos-dir' })
  pendingList = null
  holdList = true
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').locator('.q-item').filter({ hasText: 'bareos-dir' }).first().click()
  await expect.poll(() => Boolean(pendingList)).toBe(true)
  await page.keyboard.press('Escape')
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=alpha-client&director=bareos-dir'
  })
  await expect(page.getByTestId('restore-source-client')).toHaveValue('')
  expect(pending).toHaveLength(3)
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=beta-client&director=other-dir'
  })
  await expect.poll(() => pending.length).toBe(4)
  pendingList.reply({ clients: [{ name: 'new-client' }] })
  await expect(page.getByTestId('restore-source-client')).toHaveValue('beta-client')
  pending[3].reply({ backups: [{ jobid: 44, name: 'Other backup', level: 'F' }] })
  await waitForQSelectReady(page, 'restore-backup-job')
  await selectFirstQOption(page, 'restore-source-client', { hasText: 'new-client' })
  await expect.poll(() => pending.length).toBe(5)

  holdAggregates = true
  await page.getByTestId('director-scope-control').click()
  await page.getByTestId('director-scope-menu').getByRole('button', { name: 'Select all' }).click()
  await expect.poll(() => pendingAggregates.length).toBe(2)
  await page.keyboard.press('Escape')
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await expect.poll(() => pendingAggregates.every(request => request.closed)).toBe(true)
})

test('waits for the restore cache and reports errors before listing files', async ({ page }) => {
  await page.clock.install()
  let authenticated = false
  const updates = []
  const commands = []
  const pingSockets = []
  let failListing = true
  let failNavigation = true
  let failFallback = true
  let emptyFallback = false
  let validJobids = true
  let holdBackups = false
  let pendingBackups
  await page.route('**/api/**', async (route) => {
    const url = new URL(route.request().url())
    if (url.pathname.endsWith('/directors')) {
      await route.fulfill({ json: { type: 'director_list', directors: ['bareos-dir'] } })
    } else if (url.pathname.endsWith('/login')) {
      authenticated = true
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else if (url.pathname.endsWith('/session') && authenticated) {
      await route.fulfill({ json: { authenticatedDirectors: [{ director: 'bareos-dir', username: 'admin' }] } })
    } else {
      await route.fulfill({ status: 401, json: {} })
    }
  })
  await page.routeWebSocket('**/ws', (socket) => {
    socket.onMessage((data) => {
      const message = JSON.parse(data)
      if (message.type === 'session') {
        socket.send(JSON.stringify({ type: 'auth_ok', transport: expectedDirectorTransport || 'cleartext' }))
        return
      }
      if (message.type === 'ping') {
        pingSockets.push(socket)
        socket.send(JSON.stringify({ type: 'pong' }))
        return
      }
      if (message.type !== 'command') return
      commands.push(message.command)
      const reply = (data) => socket.send(JSON.stringify({ type: 'response', id: message.id, data }))
      if (message.command.startsWith('.bvfs_update')) {
        const update = { reply, socket, command: message, closed: false }
        updates.push(update)
        socket.onClose(() => { update.closed = true })
      } else if (message.command.startsWith('.bvfs_get_jobids')) {
        const jobid = message.command.match(/jobid=(\d+)/)?.[1]
        reply(validJobids === 'empty' ? { jobids: [] }
          : validJobids ? { jobids: [{ id: jobid }] } : {})
      } else if (message.command.startsWith('.bvfs_lsfiles')) {
        if (failNavigation && message.command.includes('pathid=7')) {
          reply({ error: { message: 'Navigation failed' } })
        } else if (failFallback && message.command.includes('path=@')) {
          reply({ error: { message: 'Fallback failed' } })
        } else if (failListing === 'invalid') {
          reply({})
        } else if (failListing) {
          reply({ jsonrpc: '2.0', error: { message: 'Listing failed' } })
        } else {
          reply({ files: [] })
        }
      } else if (message.command.startsWith('.bvfs_lsdirs')) {
        reply({ directories: message.command.includes('path=@') && !emptyFallback
          ? [{ name: 'folder', pathid: 7 }] : [] })
      } else if (message.command === 'list clients') {
        reply({ clients: [{ name: 'client-fd' }] })
      } else if (message.command.startsWith('llist backups')) {
        const result = { backups: [
          { jobid: 42, name: 'Backup 42', level: 'F' },
          { jobid: 41, name: 'Backup 41', level: 'F' },
        ] }
        if (holdBackups) {
          pendingBackups = () => reply(result)
        } else {
          reply(result)
        }
      } else if (message.command === '.jobs type=R') {
        reply({ jobs: [{ name: 'RestoreFiles' }] })
      } else {
        reply({})
      }
    })
  })

  await login(page)
  await openNav(page, 'nav-restore', /#\/restore/)
  await waitForQSelectReady(page, 'restore-source-client')
  await selectFirstQOption(page, 'restore-source-client', {
    selected: () => waitForQSelectReady(page, 'restore-backup-job'),
  })
  await selectFirstQOption(page, 'restore-backup-job', { hasText: 'Backup 42' })
  await expect.poll(() => updates.length).toBe(1)
  await page.clock.fastForward(31_000)
  expect(commands.some(command => command.startsWith('.bvfs_ls'))).toBe(false)
  expect(pingSockets.some(socket => socket !== updates[0].socket)).toBe(true)
  await expect(page.getByTestId('restore-cache-building')).toContainText('31s')
  expect(updates[0].closed).toBe(false)

  await selectFirstQOption(page, 'restore-backup-job', { hasText: 'Backup 41' })
  await expect.poll(() => updates.length).toBe(2)
  await expect.poll(() => updates[0].closed).toBe(true)
  updates[1].reply({ jsonrpc: '2.0', error: {
    message: 'Failed',
    data: { messages: { error: ['BVFS cache update failed'] } },
  } })
  await expect(page.getByText('BVFS cache update failed')).toBeVisible()
  expect(commands.some(command => command.startsWith('.bvfs_ls'))).toBe(false)

  await page.getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => updates.length).toBe(3)
  updates[2].reply({ ok: true })
  await expect(page.getByText('Listing failed')).toBeVisible()
  await expect(page.getByTestId('restore-browser')).toHaveCount(0)

  failListing = 'invalid'
  await page.getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => updates.length).toBe(4)
  updates[3].reply({ ok: true })
  await expect(page.getByText('Invalid response from director')).toBeVisible()

  failListing = false
  await page.getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => updates.length).toBe(5)
  updates[4].reply({ ok: true })
  await expect(page.getByTestId('restore-browser')).toBeVisible()
  await expect(page.getByTestId('restore-root-warning')).toContainText('may be incomplete')
  await expect(page.getByText('folder/', { exact: true })).toHaveCount(0)
  failFallback = false
  await page.getByTestId('restore-root-warning').getByRole('button', { name: 'Retry' }).click()
  await expect(page.getByTestId('restore-root-warning')).toHaveCount(0)
  expect(commands.some(command => command.includes('path=@'))).toBe(true)
  await page.getByText('folder/', { exact: true })
    .locator('xpath=ancestor::tr').locator('.q-checkbox').click()
  await expect(page.getByTestId('restore-submit')).toBeEnabled()
  await page.getByLabel('Include all client filesets').click()
  await expect(page.getByTestId('restore-submit')).toBeDisabled()
  await expect.poll(() => updates.length).toBe(6)
  updates[5].reply({ ok: true })
  await expect(page.getByTestId('restore-browser')).toBeVisible()
  await expect(page.getByTestId('restore-submit')).toBeDisabled()
  await page.getByText('folder/', { exact: true }).click()
  await expect(page.getByText('Navigation failed')).toBeVisible()
  failNavigation = false
  await page.getByRole('button', { name: 'Retry' }).click()
  await expect(page.getByTestId('restore-browser')).toBeVisible()
  expect(updates).toHaveLength(6)
  expect(commands.filter(command => command.includes('pathid=7'))).toHaveLength(4)

  validJobids = false
  await selectFirstQOption(page, 'restore-backup-job', { hasText: 'Backup 42' })
  await expect(page.getByTestId('restore-submit')).toBeDisabled()
  await expect(page.getByText('Invalid response from director')).toBeVisible()
  expect(updates).toHaveLength(6)
  validJobids = 'empty'
  const jobidLookups = commands.filter(command => command.startsWith('.bvfs_get_jobids')).length
  await page.getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => commands.filter(command => command.startsWith('.bvfs_get_jobids')).length)
    .toBe(jobidLookups + 1)
  await expect(page.getByText('Invalid response from director')).toBeVisible()
  expect(updates).toHaveLength(6)
  validJobids = true
  await page.getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => updates.length).toBe(7)
  updates[6].socket.close()
  await expect(page.getByText('WebSocket closed')).toBeVisible()
  await page.getByRole('button', { name: 'Retry' }).click()
  await expect.poll(() => updates.length).toBe(8)
  await openNav(page, 'nav-jobs', /#\/jobs/)
  await expect.poll(() => updates[7].closed).toBe(true)

  holdBackups = true
  await page.goto('/bareos/#/restore?client=client-fd&director=bareos-dir&jobid=42')
  await expect.poll(() => Boolean(pendingBackups)).toBe(true)
  await openNav(page, 'nav-jobs', /#\/jobs/)
  pendingBackups()
  await page.waitForTimeout(500)
  expect(updates).toHaveLength(8)

  pendingBackups = null
  await page.goto('/bareos/#/restore?client=client-fd&director=bareos-dir&jobid=42')
  await expect.poll(() => Boolean(pendingBackups)).toBe(true)
  await page.evaluate(() => {
    window.location.hash = '#/restore?client=client-fd&director=bareos-dir'
  })
  await expect(page).not.toHaveURL(/jobid=/)
  await page.clock.fastForward(100)
  pendingBackups()
  await page.clock.fastForward(100)
  expect(updates).toHaveLength(8)
  await expect(page.getByTestId('restore-backup-job')).toHaveValue('')
  await openNav(page, 'nav-jobs', /#\/jobs/)

  holdBackups = false
  emptyFallback = true
  await openNav(page, 'nav-restore', /#\/restore/)
  await waitForQSelectReady(page, 'restore-source-client')
  await selectFirstQOption(page, 'restore-source-client', {
    selected: () => waitForQSelectReady(page, 'restore-backup-job'),
  })
  await selectFirstQOption(page, 'restore-backup-job', { hasText: 'Backup 42' })
  await expect.poll(() => updates.length).toBe(9)
  updates[8].reply({ ok: true })
  await expect(page.getByTestId('restore-browser')).toBeVisible()
  await expect(page.getByTestId('restore-root-warning')).toHaveCount(0)
  await expect(page.getByText('folder/', { exact: true })).toHaveCount(0)
  await selectFirstQOption(page, 'restore-backup-job', { hasText: 'Backup 41' })
  await expect.poll(() => updates.length).toBe(10)
  await page.clock.fastForward(30_001)
  expect(updates[9].closed).toBe(false)
  updates[9].reply({ ok: true })
  await expect(page.getByTestId('restore-browser')).toBeVisible()
})

test('restores a real file from a backup', async ({ page }) => {
  test.skip(profile !== 'admin', 'Restore requires the admin profile')
  test.setTimeout(180000)

  const sourceFile = process.env.BAREOS_WEBUI_RESTORE_TEST_FILE
  const destination = process.env.BAREOS_WEBUI_RESTORE_TEST_DESTINATION
  if (!sourceFile || !destination) {
    throw new Error(
      'Restore test fixture is required: set '
      + 'BAREOS_WEBUI_RESTORE_TEST_FILE and '
      + 'BAREOS_WEBUI_RESTORE_TEST_DESTINATION'
    )
  }

  const restoredFile = join(destination, relative('/', sourceFile))
  const expectedContents = 'webui-vue real restore test\n'
  await rm(destination, { recursive: true, force: true })
  await mkdir(destination, { recursive: true })

  await login(page)
  await openNav(page, 'nav-restore', /#\/restore/)

  await waitForQSelectReady(page, 'restore-source-client')
  await selectFirstQOption(page, 'restore-source-client', {
    hasText: /(?:^|\/ )bareos-fd$/,
    selected: () => waitForQSelectReady(page, 'restore-backup-job'),
  })
  await waitForQSelectReady(page, 'restore-backup-job')
  await selectFirstQOption(page, 'restore-backup-job', {
    hasText: /backup-bareos-fd(?!-)/,
    optionTimeoutMs: 8000,
  })

  const browser = page.getByTestId('restore-browser')
  await expect(browser).toBeVisible({ timeout: 30000 })
  const rootDirectory = browser.getByText('/', { exact: true })
  if (await rootDirectory.count()) {
    await rootDirectory.click()
  }
  for (const directory of relative('/', dirname(sourceFile)).split(sep).filter(Boolean)) {
    const directoryEntry = browser.getByText(`${directory}/`, { exact: true })
    await expect(directoryEntry).toBeVisible()
    await directoryEntry.click()
  }

  const fileName = basename(sourceFile)
  const fileRow = browser.getByText(fileName, { exact: true })
    .locator('xpath=ancestor::tr')
  await expect(fileRow).toBeVisible()
  await fileRow.locator('.q-checkbox').click()

  await page.getByRole('textbox', { name: 'Restore to (Where)' }).fill(destination)
  await page.getByTestId('restore-submit').click()
  await page.getByRole('dialog').getByRole('button', { name: 'OK' }).click()
  await expect(page).toHaveURL(/#\/jobs/)

  await expect.poll(async () => {
    try {
      return await readFile(restoredFile, 'utf8')
    } catch {
      return null
    }
  }, { timeout: 120000 }).toBe(expectedContents)
})

test('navigates through client, pool, and volume detail pages', async ({
  page,
}) => {
  await login(page)

  await openNav(page, 'nav-clients', /#\/clients/)
  const firstClient = page.locator('tbody tr a.text-primary').first()
  const clientName = (await firstClient.textContent())?.trim()
  await firstClient.click()

  await expect(page).toHaveURL(/#\/clients\/.+/)
  await expect(page.locator('.q-page .text-h6').first()).toContainText(
    clientName ?? ''
  )
  await expect(page.getByText('Client Details', { exact: true })).toBeVisible()
  await page.goBack()

  await openNav(page, 'nav-storages', /#\/storages/)
  await page.getByRole('tab', { name: 'Pools' }).click()
  const firstPool = page.locator('tbody tr a.text-primary').first()
  const poolName = (await firstPool.textContent())?.trim()
  await firstPool.click()

  await expect(page).toHaveURL(/#\/storages\/pools\/.+/)
  await expect(page.locator('.q-page .text-h5').first()).toContainText(
    poolName ?? ''
  )
  await expect(page.getByText('Volumes', { exact: true })).toBeVisible()

  await page.goBack()
  await page.getByRole('tab', { name: 'Volumes' }).click()
  const firstVolume = page.locator('tbody tr a.text-primary').first()
  await firstVolume.click()
  await expect(page).toHaveURL(/#\/storages\/volumes\/.+/)
  await expect(page.getByText('Volume Properties', { exact: true })).toBeVisible()
})

test('covers schedules and director tabs through the director connection', async ({
  page,
}) => {
  await login(page)

  await openNav(page, 'nav-schedules', /#\/schedules/)
  await expect(page.getByText('Scheduler Jobs', { exact: true })).toBeVisible()
  await expect(page.getByText('Scheduler Preview', { exact: true })).toBeVisible()

  await page.getByRole('tab', { name: 'Show' }).click()
  await expect(
    page.locator('.q-tab-panel:visible').getByText('Schedules', { exact: true })
  ).toBeVisible()

  await openNav(page, 'nav-director', /#\/director/)
  await expect(page.getByText('Director Info', { exact: true })).toBeVisible()
  await expect(page.getByText('Scheduled Jobs', { exact: true })).toBeVisible()

  await page.getByRole('tab', { name: 'Messages' }).click()
  await expect(page.getByText('Director Messages', { exact: true })).toBeVisible()

  await page.getByRole('tab', { name: 'Catalog Maintenance' }).click()
  await expect(page.getByText('Jobs With No Data', { exact: true })).toBeVisible()
  await expect(page.getByText('Prune Expired Records', { exact: true })).toBeVisible()
})

test('shows readonly ACL restrictions for the restricted profile', async ({
  page,
}) => {
  test.skip(!isReadonlyProfile, 'restricted ACL checks only apply to readonly smoke')

  await login(page)
  await page.goto('/bareos/#/acls')
  await expect(page.getByText('User Command ACL', { exact: true })).toBeVisible()

  const deniedChip = page.locator('.q-chip').filter({ hasText: /denied/i }).first()
  await expect(deniedChip).toBeVisible()
  await expect(deniedChip).toContainText(/[1-9]\d*\s+denied/i)
})

test('keeps the console session when navigating away and back', async ({
  page,
}) => {
  await login(page)

  const consoleOutput = await openConsole(page)

  await page.getByText('status director', { exact: true }).click()
  await expect(consoleOutput).toContainText('Terminated Jobs:')

  await page.goto('/bareos/#/dashboard')
  await page.goto('/bareos/#/console-popup')
  await expect(consoleOutput).toContainText('status director')
  await expect(consoleOutput).toContainText('Terminated Jobs:')
})

test('restores the proxy-backed login after a page reload', async ({ page }) => {
  await login(page)

  // Reload clears the SPA state; /api/session must restore the proxy-backed
  // login from the session cookie so users stay signed in.
  await page.reload()
  await page.waitForURL(/#\/dashboard$/)
  await expectConnected(page)
})

test('opens the console and runs a raw command through the proxied director connection', async ({
  page,
}) => {
  await login(page)

  const consoleOutput = await openConsole(page)
  await page.getByText('status director', { exact: true }).click()
  await expect(consoleOutput).toContainText('Terminated Jobs:')
})
