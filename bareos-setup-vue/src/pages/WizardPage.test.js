/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation and included
   in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
   or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public
   License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
*/
import assert from 'node:assert/strict'
import { test } from 'node:test'
import { fileURLToPath } from 'node:url'
import { createPinia } from 'pinia'
import { createRenderer, nextTick, ssrContextKey } from 'vue'
import { createServer } from 'vite'
import vue from '@vitejs/plugin-vue'

async function mountWizard(t) {
  let socket
  class FakeWebSocket {
    static OPEN = 1
    static CLOSING = 2
    readyState = FakeWebSocket.OPEN
    sent = []
    constructor() { socket = this }
    addEventListener() {}
    send(message) { this.sent.push(JSON.parse(message)) }
    async receive(message) {
      this.onmessage({ data: JSON.stringify(message) })
      await nextTick()
    }
  }
  for (const [key, value] of Object.entries({
    WebSocket: FakeWebSocket,
    location: { search: '', protocol: 'http:', host: 'localhost' },
  })) {
    const original = Object.getOwnPropertyDescriptor(globalThis, key)
    Object.defineProperty(globalThis, key, { configurable: true, writable: true, value })
    t.after(() => {
      if (original) Object.defineProperty(globalThis, key, original)
      else delete globalThis[key]
    })
  }
  const server = await createServer({
    root: fileURLToPath(new URL('../..', import.meta.url)),
    configFile: false,
    optimizeDeps: { noDiscovery: true, include: [] },
    plugins: [vue()],
    server: { middlewareMode: true },
    appType: 'custom',
  })
  t.after(() => server.close())
  const { default: component } = await server.ssrLoadModule('/src/pages/WizardPage.vue')
  component.render = () => null
  const renderer = createRenderer({
    createComment: () => ({}),
    insert() {},
    remove() {},
  })
  const app = renderer.createApp(component)
  app.use(createPinia())
  app.provide(ssrContextKey, {})
  app.provide('_q_', { notify() {} })
  t.after(() => app.unmount())
  const state = app.mount({}).$.setupState
  return { state, socket }
}

test('Rollback keeps progress locked until it succeeds', async t => {
  const { state, socket } = await mountWizard(t)
  state.step = 'progress'
  state.start()
  await socket.receive({ type: 'done', step: 'repository', exit_code: 0 })
  await socket.receive({ type: 'done', step: 'packages', exit_code: 1 })

  state.rollback()
  assert.equal(state.busy, true)
  assert.equal(state.installStarted, true)
  assert.deepEqual(state.store.state.completed, ['repository'])
  assert.equal(socket.sent.at(-1).action, 'rollback')

  await socket.receive({ type: 'error', step: 'rollback', message: 'Rollback failed' })
  assert.equal(state.busy, false)
  assert.equal(state.failed, true)
  assert.equal(state.installStarted, true)
  assert.deepEqual(state.store.state.completed, ['repository'])
  state.retry()
  assert.equal(state.busy, true)
  assert.equal(socket.sent.at(-1).action, 'rollback')

  await socket.receive({ type: 'rollback_complete' })
  assert.equal(state.busy, false)
  assert.equal(state.failed, false)
  assert.equal(state.installStarted, false)
  assert.deepEqual(state.store.state.completed, [])
  state.back()
  assert.equal(state.step, 'repository')
})

test('Primary retry resumes the failed step without losing credentials', async t => {
  const { state, socket } = await mountWizard(t)
  state.step = 'progress'
  state.start()
  for (const step of ['repository', 'packages', 'catalog']) {
    await socket.receive({ type: 'done', step, exit_code: 0 })
  }
  const credentials = { type: 'admin_credentials', username: 'admin', password: 'secret' }
  await socket.receive(credentials)
  await socket.receive({ type: 'done', step: 'admin', exit_code: 0 })
  await socket.receive({ type: 'done', step: 'proxy', exit_code: 1 })

  assert.equal(state.primaryActionLabel, 'Retry')
  state.next()
  assert.equal(socket.sent.at(-1).step, 'proxy')
  assert.deepEqual(state.store.admin, credentials)
})

test('Reload requests credentials for a completed admin step', async t => {
  const { state, socket } = await mountWizard(t)
  await socket.receive({
    type: 'state', setup_version: 'test', completed: ['repository', 'packages', 'catalog', 'admin'],
    platform_supported: true,
  })
  assert.equal(socket.sent.at(-1).action, 'restore_admin_credentials')
  const credentials = { type: 'admin_credentials', username: 'admin', password: 'secret' }
  await socket.receive(credentials)
  assert.deepEqual(state.store.admin, credentials)
  state.start()
  assert.deepEqual(state.store.admin, credentials)
  await socket.receive({ type: 'done', step: 'repository', exit_code: 0 })
  assert.equal(socket.sent.at(-1).step, 'proxy')
  assert.deepEqual(state.store.admin, credentials)
  await socket.receive({
    type: 'state', setup_version: 'test', completed: ['repository', 'packages', 'catalog', 'admin'],
    platform_supported: true,
  })
  assert.equal(socket.sent.filter(message => message.action === 'restore_admin_credentials').length, 1)
})

test('A system without os-release can select a repository manually', async t => {
  const { state, socket } = await mountWizard(t)
  await socket.receive({
    type: 'state', setup_version: 'test', distro: '', version: '',
    platform_supported: false, package_manager_supported: true,
    known_repo_os_paths: ['Debian_13'], suggested_repo_os_paths: [],
    completed: [], finished: false,
  })
  state.step = 'platform'
  assert.equal(state.canContinue, false)
  state.store.repoOsPath = 'Debian_13'
  state.store.repoOsPathAcknowledged = true
  await nextTick()
  assert.equal(state.canContinue, true)
  state.next()
  state.start()
  assert.equal(socket.sent.at(-1).distro, '')
  assert.equal(socket.sent.at(-1).version, '')
  assert.equal(socket.sent.at(-1).repo_os_path, 'Debian_13')
})
