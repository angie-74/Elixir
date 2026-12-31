import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

const button = (root, name) => root.getByRole('button', { name, exact: true })
const check = (page, name) => page.getByRole('checkbox', { name, exact: true })
const dialog = (page, action) => button(page.getByRole('dialog'), action).click()
const calls = (page, action) => page.evaluate(key => window.requests.filter(r => r.action === key), action)
const sent = (page, action) => page.waitForFunction(key => window.requests.some(r => r.action === key), action)

function config() {
  return {
    graphics: { renderer: 'vulkan', gpu_id: '', gpu_name: '', resolution_scale: 1, stretch: 0, shader_cache: true },
    audio: { input_device_id: '', input_device_name: '', output_device_id: '', output_device_name: '' },
    windows: { background_fps: 15, background_fps_on: false, background_mute: false, memory_limit_mb: 2048, memory_limit_on: false },
    performance: { high_priority: false, disable_power_throttling: false, timer_resolution_1ms: false, mmcss: true },
    mods: { enabled: true },
    integrations: { activity_history: true, discord_rich_presence: false, discord_show_game: false, discord_join_button: false, discord_allow_game_presence: false },
    updates: { auto_update: true }, roblox: { auto_update: true },
  }
}

async function developer(t, replies = {}, state = {}) {
  const page = await launch(t, { width: 960, height: 650, state: { config: config(), ...state }, replies })
  await button(page, 'Settings').click()
  await page.getByRole('navigation', { name: 'Settings sections' }).getByRole('button', { name: 'Developer', exact: true }).click()
  await button(page, 'Choose APK').waitFor()
  return page
}

test('Developer holds the unofficial APK policy, confirms the exact file and Installation offers an official reinstall', async t => {
  const abi = 'x86_64'
  const digest = '0123456789abcdef'.repeat(4)
  const signer = 'fedcba9876543210'.repeat(4)
  const page = await developer(t, {
    'install-read': (_, state) => state.info,
    'install-local-policy': ({ enabled }, state) => {
      state.info.allowLocalApks = enabled
      return state.info
    },
    'install-validate': (_, state) => {
      Object.assign(state.info, { file: 'signed.apk', validated: '2.7', validatedCode: 7, validatedUnofficial: true })
      return state.info
    },
    'install-local': (_, state) => {
      Object.assign(state.info, { code: 7, installed: '2.7', installedUnofficial: true, validatedCode: 0 })
      return state.info
    },
    'install-version': (_, state) => {
      state.info.installedUnofficial = false
      return state.info
    },
  }, { info: { abi, versions: [{ code: 7, name: '2.7', date: '2026-12-01' }],
    canValidate: true, canDownload: true, launcherStage: 'current', validatedSha256: digest, validatedSigner: signer } })
  const policy = check(page, 'Allow unofficial APKs')
  assert.equal(await policy.isChecked(), false)
  await policy.click()
  await dialog(page, 'Cancel')
  assert.deepEqual(await calls(page, 'install-local-policy'), [])
  await policy.click()
  await dialog(page, 'Allow unofficial APKs')
  await sent(page, 'install-local-policy')
  assert.deepEqual((await calls(page, 'install-local-policy'))[0], { action: 'install-local-policy', abi, enabled: true })
  await page.evaluate(() => { window.apkPath = 'C:\\fixtures\\signed.apk' })
  await button(page, 'Choose APK').click()
  await page.getByText('Unofficial APK', { exact: true }).waitFor()
  await page.getByText(/Signer fedcba9876543210/).waitFor()
  await button(page, 'Install file').click()
  const warning = page.locator('dialog[open]')
  assert.match(await warning.innerText(), /Windows permissions and access local data/)
  assert.ok((await warning.innerText()).includes(digest))
  await dialog(page, 'Cancel')
  assert.deepEqual(await calls(page, 'install-local'), [])
  await button(page, 'Install file').click()
  await dialog(page, 'Install APK')
  await sent(page, 'install-local')
  assert.deepEqual((await calls(page, 'install-local'))[0], { action: 'install-local', code: 7, abi, approvedSha256: digest })
  await page.getByText('Roblox 2.7  ·  Unofficial').waitFor()
  await policy.click()
  await page.getByText(/unofficial APK is still installed/).waitFor()
  assert.equal(await policy.isChecked(), false)
  assert.equal((await calls(page, 'install-local-policy'))[1].enabled, false)
  await page.getByRole('navigation', { name: 'Settings sections' }).getByRole('button', { name: 'Installation', exact: true }).click()
  await button(page, 'Install official Roblox 2.7').click()
  await sent(page, 'install-version')
  assert.deepEqual((await calls(page, 'install-version'))[0], { action: 'install-version', code: 7, abi })
  await button(page, 'Install Roblox 2.7').waitFor()
  assert.ok(await button(page, 'Install Roblox 2.7').isDisabled())
})

test('unofficial files stay disabled without a valid SHA-256 digest or when permission is off', async t => {
  const info = { launcherStage: 'current', versionsLoading: true, canValidate: true, validatedUnofficial: true,
    file: 'sample.apk', validatedCode: 7, validated: '2.7', validatedSha256: 'ab'.repeat(32) }
  const page = await developer(t, {
    'install-read': info, 'install-local-policy': { ...info, allowLocalApks: true, validatedSha256: 'incomplete' },
  })
  assert.ok(await button(page, 'Install file').isDisabled())
  await check(page, 'Allow unofficial APKs').click()
  await dialog(page, 'Allow unofficial APKs')
  await page.getByText(/Choose the APK again/).waitFor()
  assert.ok(await button(page, 'Install file').isDisabled())
  assert.deepEqual(await calls(page, 'install-local'), [])
})

test('the ADB shell is a plain interactive shell with history, clear and running state', async t => {
  const page = await developer(t, {
    'install-read': { launcherStage: 'current', canValidate: true, versionsLoading: false },
    'dev-shell': ({ line, cwd }) => {
      if (line === 'slow') return new Promise(resolve => { window.releaseSlow = () => resolve({ output: 'finished', cwd, exitCode: 0 }) })
      if (line === 'adb shell am start -n com.roblox.client/.startup.LauncherAliasMain')
        return { output: 'Starting: Intent { cmp=com.roblox.client/.startup.LauncherAliasMain }\nLaunched Roblox.', cwd, exitCode: 0 }
      if (line === 'cd /sdcard') return { output: '', cwd: '/sdcard', exitCode: 0 }
      if (line === 'ls') return { output: 'Android  Download  Roblox', cwd, exitCode: 0 }
      if (line === 'badcmd') return { output: 'badcmd: command not found', cwd, exitCode: 127 }
      return { output: 'ok', cwd, exitCode: 0 }
    },
  })
  const shell = page.locator('.shell')
  const input = page.getByLabel('Shell command')
  const log = page.getByRole('log', { name: 'ADB shell output' })
  await log.waitFor()
  assert.equal(await log.locator('.shell-line').count(), 0, 'no banner or examples')
  assert.equal(await shell.locator('.shell-lights, .shell-example, .shell-head').count(), 0)
  assert.equal(await shell.locator('.shell-prompt').innerText(), 'shell@elixir:/ $')
  await input.fill('adb shell am start -n com.roblox.client/.startup.LauncherAliasMain')
  await input.press('Enter')
  await log.getByText(/Launched Roblox/).waitFor()
  assert.deepEqual((await calls(page, 'dev-shell'))[0], { action: 'dev-shell', line: 'adb shell am start -n com.roblox.client/.startup.LauncherAliasMain', cwd: '/' })
  await input.fill('cd /sdcard')
  await input.press('Enter')
  await page.waitForFunction(() => document.querySelector('.shell-prompt').textContent === 'shell@elixir:/sdcard $')
  await input.fill('ls')
  await input.press('Enter')
  await log.getByText('Android  Download  Roblox').waitFor()
  assert.equal((await calls(page, 'dev-shell'))[2].cwd, '/sdcard')
  await input.fill('badcmd')
  await input.press('Enter')
  await log.locator('.shell-line.error').getByText('badcmd: command not found').waitFor()
  assert.equal(await input.inputValue(), '')
  await input.press('ArrowUp')
  assert.equal(await input.inputValue(), 'badcmd')
  await input.press('ArrowUp')
  assert.equal(await input.inputValue(), 'ls')
  await input.press('ArrowUp')
  assert.equal(await input.inputValue(), 'cd /sdcard')
  await input.press('ArrowDown')
  assert.equal(await input.inputValue(), 'ls')
  await input.press('ArrowDown')
  assert.equal(await input.inputValue(), 'badcmd')
  await input.press('ArrowDown')
  assert.equal(await input.inputValue(), '')
  await input.fill('slow')
  await input.press('Enter')
  await page.waitForFunction(() => document.querySelector('.shell-input').disabled)
  assert.equal(await input.getAttribute('placeholder'), 'Running…')
  await page.evaluate(() => window.releaseSlow())
  await page.waitForFunction(() => !document.querySelector('.shell-input').disabled)
  await log.getByText('finished').waitFor()
  await input.fill('clear')
  await input.press('Enter')
  await page.waitForFunction(() => document.querySelectorAll('.shell-line').length === 0)
  await input.fill('help')
  await input.press('Enter')
  await log.getByText('ok').waitFor()
  await button(page, 'Clear').click()
  assert.equal(await log.locator('.shell-line').count(), 0)
  assert.equal(await log.evaluate(el => getComputedStyle(el).userSelect), 'text')
})
