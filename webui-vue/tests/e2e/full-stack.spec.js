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

test.describe('run job review regressions', () => {
  test.use({ locale: 'en-US' })

  async function mockRunJobs(page, options = {}) {
    let authenticated = false
    const commands = []
    const pending = []
    const directors = options.multipleDirectors ? ['bareos-dir', 'other-dir'] : ['bareos-dir']
    const authenticatedDirectors = directors.map(director => ({ director, username: 'admin' }))
    await page.route('**/api/**', async (route) => {
      const path = new URL(route.request().url()).pathname
      if (path.endsWith('/directors')) {
        await route.fulfill({ json: { type: 'director_list', directors } })
      } else if (path.endsWith('/login')) {
        authenticated = true
        await route.fulfill({ json: { authenticatedDirectors } })
      } else if (path.endsWith('/session') && authenticated) {
        await route.fulfill({ json: { authenticatedDirectors } })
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
          const command = message.command
          commands.push(command)
          if (options.denyShow && command.startsWith('show ')) {
            socket.send(JSON.stringify({ type: 'error', id: message.id, message: 'show denied' }))
            return
          }
          let result = {}
          if (command === 'show jobs' || command === 'show jobs verbose') {
            result = { jobs: options.emptyShow
              ? []
              : options.hiddenDefs && command === 'show jobs'
              ? [{ name: 'CopyJob', jobdefs: 'DefaultCopy' }, { name: 'BackupJob', jobdefs: 'DefaultBackup' }]
              : [
                  { name: 'CopyJob', type: 'Copy', storage: ['StorageA'], priority: 5 },
                  { name: 'BackupJob', type: 'Backup', storage: ['StorageA'], priority: 5 },
                ] }
          } else if (command === 'show jobdefs') {
            result = { jobdefs: {} }
          } else if (command === '.jobs') {
            result = { jobs: [{ name: 'CopyJob', enabled: true }, { name: 'BackupJob', enabled: true }] }
          } else if (command === '.jobs type=R') {
            result = { jobs: [] }
          } else if (command === '.clients') {
            result = { clients: [] }
          } else if (command === '.filesets') {
            result = { filesets: [] }
          } else if (command === '.pools') {
            result = { pools: [] }
          } else if (command === '.storage') {
            result = { storages: [{ name: 'StorageA' }, { name: 'StorageB' }, { name: 'StorageC' }] }
          } else if (command.startsWith('.defaults job=')) {
            result = { defaults: {
              type: command.includes('CopyJob') ? 'Copy' : 'Backup',
              level: 'Full',
              storage: 'StorageB',
            } }
          } else if (command.startsWith('run job=')) {
            result = { run: { jobid: 1 } }
          }
          const send = () => socket.send(JSON.stringify({ type: 'response', id: message.id, data: result }))
          if (options.delay?.(command)) {
            pending.push({ command, send })
          } else {
            send()
          }
        }
      })
    })

    await page.goto('/bareos/')
    await page.getByLabel('Username').fill('admin')
    await page.getByLabel('Password').fill('admin')
    await page.getByTestId('login-submit').click()
    await page.waitForURL(/#\/dashboard$/)
    return { commands, pending }
  }

  test('Quick Start submits the prepared job level even when another job is open', async ({ page }) => {
    const { commands } = await mockRunJobs(page)
    await page.goto('/bareos/#/jobs?action=actions')
    const copyRow = page.getByRole('row').filter({ hasText: 'CopyJob' })
    await copyRow.getByRole('button', { name: 'Customize & Start' }).click()
    await expect(page.getByRole('dialog')).toBeVisible()
    await page.getByRole('dialog').getByRole('button', { name: 'Close' }).click()
    await page.getByTestId('jobdef-run-BackupJob').click()
    await page.getByRole('dialog').getByRole('button', { name: 'Run Job' }).click()
    await expect.poll(() => commands.find(command => command.startsWith('run job='))).toContain('level="Full"')
  })

  test('does not prepare a job for a different Director after the scope changes', async ({ page }) => {
    let holdShow = false
    const { pending } = await mockRunJobs(page, {
      multipleDirectors: true,
      delay: command => holdShow && command === 'show jobs verbose',
    })
    await page.goto('/bareos/#/jobs?action=actions')
    await expect(page.getByRole('row').filter({ hasText: 'other-dir' })
      .getByTestId('jobdef-run-BackupJob')).toBeVisible()
    holdShow = true
    await page.getByRole('row').filter({ hasText: 'bareos-dir' })
      .getByTestId('jobdef-run-BackupJob').click()
    await expect.poll(() => pending.length).toBe(1)
    holdShow = false
    await page.getByTestId('director-scope-control').click()
    const menu = page.getByTestId('director-scope-menu')
    await menu.getByRole('button', { name: 'Select all' }).click()
    await menu.getByText('bareos-dir', { exact: true }).first().click()
    await expect(page.getByText(
      /Could not load job defaults: Director changed while preparing job/
    )).toBeVisible()
    await expect(page.getByRole('dialog')).not.toBeVisible()
  })

  test('a completed run does not close a newer customization dialog', async ({ page }) => {
    const { pending } = await mockRunJobs(page, {
      delay: command => command.startsWith('run job='),
    })
    await page.goto('/bareos/#/jobs?action=actions')
    const copyRow = page.getByRole('row').filter({ hasText: 'CopyJob' })
    const backupRow = page.getByRole('row').filter({ hasText: 'BackupJob' })
    await copyRow.getByRole('button', { name: 'Customize & Start' }).click()
    await page.getByRole('dialog').getByTestId('run-job-submit').click()
    await expect.poll(() => pending.length).toBe(1)
    await page.getByRole('dialog').getByRole('button', { name: 'Close' }).click()
    await backupRow.getByRole('button', { name: 'Customize & Start' }).click()
    await expect(page.getByRole('dialog')).toContainText('BackupJob')
    pending[0].send()
    await expect(page.getByText('Job started — ID 1')).toBeVisible()
    await page.waitForTimeout(500)
    await expect(page.getByRole('dialog')).toBeVisible()
    await expect(page.getByRole('dialog')).toContainText('BackupJob')
  })

  test('a successful run closes its own customization dialog', async ({ page }) => {
    await mockRunJobs(page)
    await page.goto('/bareos/#/jobs?action=actions')
    await page.getByRole('row').filter({ hasText: 'BackupJob' })
      .getByRole('button', { name: 'Customize & Start' }).click()
    await page.getByRole('dialog').getByTestId('run-job-submit').click()
    await expect(page.getByRole('dialog')).not.toBeVisible()
    await expect(page.getByText('Job started — ID 1')).toBeVisible()
  })

  test('refreshes the displayed and submitted storage for a selected job', async ({ page }) => {
    const { commands, pending } = await mockRunJobs(page, {
      delay: command => command.startsWith('.defaults job=') && command.includes('CopyJob'),
    })
    await page.goto('/bareos/#/jobs?action=actions')
    const backupRow = page.getByRole('row').filter({ hasText: 'BackupJob' })
    await backupRow.getByRole('button', { name: 'Customize & Start' }).click()
    const dialog = page.getByRole('dialog')
    await dialog.getByRole('combobox', { name: 'Job *' }).fill('CopyJob')
    await page.getByRole('option', { name: 'CopyJob', exact: true }).click()
    await expect.poll(() => pending.length).toBe(1)
    const storageRow = dialog.getByRole('row').filter({ hasText: 'Storage' })
    await expect(storageRow).toContainText('StorageA')
    pending[0].send()
    await expect(storageRow).toContainText('StorageB')
    await dialog.getByTestId('run-job-submit').click()
    await expect.poll(() => commands.find(command => command.startsWith('run job=')))
      .toContain('storage="StorageB"')
  })

  test('a late defaults response does not overwrite a newer selection or user edit', async ({ page }) => {
    const { pending } = await mockRunJobs(page, {
      delay: command => command.startsWith('.defaults job=') && command.includes('CopyJob'),
    })
    await page.goto('/bareos/#/jobs?action=actions')
    await page.getByRole('row').filter({ hasText: 'BackupJob' })
      .getByRole('button', { name: 'Customize & Start' }).click()
    const dialog = page.getByRole('dialog')
    const jobField = dialog.getByRole('combobox', { name: 'Job *' })
    await jobField.fill('CopyJob')
    await page.getByRole('option', { name: 'CopyJob', exact: true }).click()
    await expect.poll(() => pending.length).toBe(1)
    await dialog.getByRole('combobox', { name: 'Storage' }).fill('StorageC')
    await page.getByRole('option', { name: 'StorageC', exact: true }).click()
    pending[0].send()
    await page.waitForTimeout(100)
    await expect(dialog.getByRole('row').filter({ hasText: 'Storage' })).toContainText('StorageC')

    await jobField.fill('BackupJob')
    await page.getByRole('option', { name: 'BackupJob', exact: true }).click()
    await jobField.fill('CopyJob')
    await page.getByRole('option', { name: 'CopyJob', exact: true }).click()
    await expect.poll(() => pending.length).toBe(2)
    await jobField.fill('BackupJob')
    await page.getByRole('option', { name: 'BackupJob', exact: true }).click()
    await expect(dialog.getByRole('row').filter({ hasText: 'Job' })).toContainText('BackupJob')
    pending[1].send()
    await page.waitForTimeout(100)
    await expect(dialog.getByRole('row').filter({ hasText: 'Storage' })).toContainText('StorageB')
    await expect(dialog.getByRole('row').filter({ hasText: 'Type' })).toContainText('Backup')
  })

  test('runs an authorized job when show is denied without overriding unknown priority', async ({ page }) => {
    const { commands } = await mockRunJobs(page, { denyShow: true })
    await page.goto('/bareos/#/jobs?action=run')
    await expect(page.getByText(/Could not load job definitions: show denied/).first()).toBeVisible()
    const jobField = page.getByRole('combobox', { name: 'Job *' })
    await jobField.fill('BackupJob')
    await page.getByRole('option', { name: 'BackupJob', exact: true }).click()
    await expect(page.getByRole('combobox', { name: 'Level' })).toHaveValue('Full')
    await expect(page.getByRole('spinbutton', { name: 'Priority' })).toBeEmpty()
    await page.getByTestId('run-job-submit').click()
    await expect.poll(() => commands.find(command => command.startsWith('run job=')))
      .toContain('level="Full"')
    expect(commands.find(command => command.startsWith('run job='))).not.toContain('priority=')
  })

  test('uses inherited settings when JobDefs are not authorized', async ({ page }) => {
    const { commands } = await mockRunJobs(page, { hiddenDefs: true })
    await page.goto('/bareos/#/jobs?action=actions')
    const backupRow = page.getByRole('row').filter({ hasText: 'BackupJob' })
    await expect(backupRow).toContainText('Backup')
    await backupRow.getByRole('button', { name: 'Customize & Start' }).click()
    const dialog = page.getByRole('dialog')
    await expect(dialog.getByRole('row').filter({ hasText: 'Type' })).toContainText('Backup')
    await expect(dialog.getByRole('spinbutton', { name: 'Priority' })).toHaveValue('5')
    await dialog.getByTestId('run-job-submit').click()
    await expect.poll(() => commands.find(command => command.startsWith('run job=')))
      .toContain('priority=5')
  })

  test('uses Director defaults in Customize & Start when job metadata is empty', async ({ page }) => {
    const { commands } = await mockRunJobs(page, { emptyShow: true })
    await page.goto('/bareos/#/jobs?action=actions')
    await page.getByRole('row').filter({ hasText: 'BackupJob' })
      .getByRole('button', { name: 'Customize & Start' }).click()
    const dialog = page.getByRole('dialog')
    await expect(dialog.getByRole('row').filter({ hasText: 'Type' })).toContainText('Backup')
    await expect(dialog.getByRole('combobox', { name: 'Level' })).toHaveValue('Full')
    await expect(dialog.getByRole('spinbutton', { name: 'Priority' })).toBeEmpty()
    await dialog.getByTestId('run-job-submit').click()
    await expect.poll(() => commands.find(command => command.startsWith('run job=')))
      .toContain('level="Full"')
  })
})
