import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

const button = (root, name) => root.getByRole('button', { name, exact: true })
const check = (page, name) => page.getByRole('checkbox', { name, exact: true })
const combo = (page, name) => page.getByRole('combobox', { name, exact: true })
const option = (page, name) => page.getByRole('option', { name, exact: true })
const dialog = (page, action) => button(page.getByRole('dialog'), action).click()
const section = (page, name) => button(page.getByRole('navigation', { name: 'Settings sections' }), name).click()
const calls = (page, action) => page.evaluate(key => window.requests.filter(r => r.action === key), action)
const sent = (page, action) => page.waitForFunction(key => window.requests.some(r => r.action === key), action)

async function settings(t, replies = {}, providers = {}) {
  const config = {
    graphics: { renderer: 'vulkan', gpu_id: '', gpu_name: '', resolution_scale: 1, stretch: 0, shader_cache: true },
    audio: { input_device_id: '', input_device_name: '', output_device_id: '', output_device_name: '' },
    windows: { background_fps: 15, background_fps_on: false, background_mute: false, memory_limit_mb: 2048, memory_limit_on: false },
    performance: { high_priority: false, disable_power_throttling: false, timer_resolution_1ms: false, mmcss: true },
    mods: { enabled: true },
    integrations: { activity_history: true, discord_rich_presence: false,
      discord_show_game: false, discord_join_button: false, discord_allow_game_presence: false },
    updates: { auto_update: true },
    roblox: { auto_update: true },
  }
  const page = await launch(t, {
    width: 960, height: 650, state: { config, ...providers, cards: [{ id: 'card-1', name: 'Graphics adapter' }] },
    replies: {
      'global-read': { quality: 0, fps: -1, sensitivity: 1, textSize: 1, transparency: 0, readOnly: false },
      devices: { inputs: [{ id: 'input-2', name: 'Headset' }], outputs: [] },
      ...replies,
    },
  })
  await button(page, 'Settings').click()
  await page.getByLabel('Graphics quality').waitFor()
  return page
}

test('bundled renderers are selectable and identify the one-time Dozen download', async t => {
  const page = await settings(t, {}, { angleAvailable: true, dozenAvailable: true })
  const renderer = combo(page, 'Renderer')
  await renderer.click()
  assert.deepEqual(await page.getByRole('option').allTextContents(), [
    'Automatic', 'Vulkan', 'ANGLE Direct3D 11', 'ANGLE Vulkan', 'ANGLE WARP (software)',
    'Dozen · Direct3D 12 (experimental)',
  ])
  await option(page, 'Dozen · Direct3D 12 (experimental)').click()
  await page.getByText(/Downloads the Microsoft shader validator once/).waitFor()
  await page.keyboard.press('Control+s')
  await sent(page, 'save')
  assert.deepEqual((await calls(page, 'save'))[0].patch, { graphics: { renderer: 'dozen' } })
})

test('memory saver only changes the texture policy', async t => {
  const page = await settings(t)
  await combo(page, 'Texture decoding').click()
  await option(page, 'Memory saver').click()
  await page.getByText(/soften fine details/).waitFor()
  await page.keyboard.press('Control+s')
  await sent(page, 'save')
  assert.deepEqual((await calls(page, 'save'))[0].patch, { graphics: { texture_decoder: 'compressed' } })
  assert.equal((await calls(page, 'global-save')).length, 0)
})

test('graphics preferences save separately from Roblox quality settings', async t => {
  const page = await settings(t)
  assert.equal(await combo(page, 'Presentation').count(), 0)
  assert.equal(await combo(page, 'Maximum frame latency').count(), 0)
  for (const [name, choice] of [['Renderer', 'Automatic'], ['Texture decoding', 'Prefer GPU']]) {
    await combo(page, name).click()
    assert.equal(await option(page, 'ANGLE WARP (software)').count(), 0)
    assert.equal(await option(page, 'BC compression (experimental)').count(), 0)
    await option(page, choice).click()
  }
  await check(page, 'Shader cache').click()
  await page.keyboard.press('Control+s')
  await sent(page, 'save')
  assert.deepEqual((await calls(page, 'save'))[0].patch.graphics, {
    renderer: 'auto', texture_decoder: 'gpu', shader_cache: false,
  })
  assert.equal((await calls(page, 'global-save')).length, 0)
})

test('settings preserve edits across sections, unlock first and save only changed fields', async t => {
  const page = await settings(t, {
    'global-read': { quality: 0, fps: -1, sensitivity: 1, textSize: 1, transparency: 0, readOnly: true },
    'global-save': req => ({ [req.field]: req.value, readOnly: false }),
  })
  assert.ok(await page.getByLabel('Graphics quality').isDisabled())
  await section(page, 'Display')
  await check(page, 'Read-only').click()
  await section(page, 'Graphics')
  await page.getByLabel('Graphics quality').press('End')
  await page.getByLabel('Frame rate cap in FPS').fill('165')
  await combo(page, 'Graphics card').click()
  await option(page, 'Graphics adapter').click()
  await section(page, 'Mods')
  await check(page, 'Enable local mods').click()
  await section(page, 'Audio devices')
  await combo(page, 'Microphone').press('Space')
  await page.keyboard.press('ArrowDown')
  await page.keyboard.press('Enter')
  await section(page, 'Performance')
  await check(page, 'High process priority').click()
  await button(page, 'Home').click()
  await dialog(page, 'Cancel')
  assert.equal((await calls(page, 'save')).length, 0)
  await page.keyboard.press('Control+s')
  await sent(page, 'save')
  assert.deepEqual((await calls(page, 'global-save')).map(r => [r.field, r.value]),
    [['readOnly', false], ['quality', 10], ['fps', '165']])
  assert.deepEqual((await calls(page, 'save'))[0].patch, {
    graphics: { gpu_id: 'card-1', gpu_name: 'Graphics adapter' },
    mods: { enabled: false },
    audio: { input_device_id: 'input-2', input_device_name: 'Headset' },
    performance: { high_priority: true },
  })
  await button(page, 'Save changes').waitFor({ state: 'hidden' })
})

test('settings list the available sections and save activity history independently', async t => {
  const page = await settings(t, { 'shortcuts-read': { shortcuts: [] } })
  const sections = page.getByRole('navigation', { name: 'Settings sections' })
  assert.deepEqual(await sections.getByRole('button').allTextContents(), [
    'Graphics', 'Display', 'Mods', 'Performance', 'Fast Flags', 'Audio devices', 'Integrations', 'Installation', 'About',
  ])
  await section(page, 'Integrations')
  const history = check(page, 'Activity history')
  assert.equal(await history.getAttribute('aria-checked'), 'true')
  await history.click()
  await button(page, 'Save changes').click()
  await sent(page, 'save')
  assert.deepEqual((await calls(page, 'save'))[0].patch, { integrations: { activity_history: false } })
})

test('checkmarks draw and erase for keyboard and installation actions, then respect Interface animations', async t => {
  const page = await settings(t, {
    'install-read': (_, state) => ({ versionsLoading: true, launcherStage: 'current', autoUpdate: state.config.roblox.auto_update }),
    save: ({ patch }, state) => {
      if (patch.roblox) state.config.roblox.auto_update = patch.roblox.auto_update
      return state
    },
  })
  await page.evaluate(() => {
    window.marks = []
    document.addEventListener('transitionend', event => {
      const box = event.target.closest('[role=checkbox]')
      if (box && event.propertyName === 'stroke-dashoffset')
        window.marks.push([box.getAttribute('aria-label'), parseFloat(getComputedStyle(event.target).strokeDashoffset)])
    })
  })
  await section(page, 'Performance')
  const priority = check(page, 'High process priority')
  await priority.press('Space')
  await page.waitForFunction(() => window.marks.length >= 1)
  assert.equal(await priority.getAttribute('aria-checked'), 'true')
  await priority.press('Enter')
  await page.waitForFunction(() => window.marks.length >= 2)
  assert.equal(await priority.getAttribute('aria-checked'), 'false')
  await section(page, 'Installation')
  await check(page, 'Automatic Roblox updates').click()
  await page.waitForFunction(() => window.marks.length >= 3)
  const marks = await page.evaluate(() => window.marks)
  assert.deepEqual(marks[0], ['High process priority', 0])
  assert.ok(marks[1][1] > 1)
  assert.equal(marks[2][0], 'Automatic Roblox updates')
  assert.ok(marks[2][1] > 1)
  await section(page, 'Display')
  await check(page, 'Interface animations').click()
  await button(page, 'Save changes').click()
  await page.locator('.app[data-motion=false]').waitFor()
  const news = check(page, 'Latest news on Home')
  await news.press('Space')
  assert.equal(await news.getAttribute('aria-checked'), 'false')
  assert.ok(await news.evaluate(node => node.getAnimations({ subtree: true }).length === 0 &&
    parseFloat(getComputedStyle(node.querySelector('path')).strokeDashoffset) > 1))
})

test('translucent choices stay in view, scroll to keyboard focus and dismiss without closing Settings', async t => {
  const inputs = Array.from({ length: 20 }, (_, i) => ({ id: String(i), name: 'Input ' + i }))
  const page = await settings(t, { devices: { inputs, outputs: [] } })
  await page.setViewportSize({ width: 840, height: 560 })
  await section(page, 'Audio devices')
  const trigger = combo(page, 'Microphone')
  const menu = page.getByRole('listbox', { name: 'Microphone' })
  await trigger.click()
  await menu.waitFor()
  assert.equal(await trigger.getAttribute('aria-controls'), await menu.getAttribute('id'))
  await page.waitForFunction(() => {
    const trigger = document.querySelector('button[role=combobox][aria-expanded=true]').getBoundingClientRect()
    const menu = document.querySelector('[role=listbox]').getBoundingClientRect()
    return Math.min(Math.abs(menu.top - trigger.bottom - 6), Math.abs(trigger.top - menu.bottom - 6)) < 1
  })
  await page.keyboard.press('End')
  const last = option(page, 'Input 19')
  assert.equal(await trigger.getAttribute('aria-activedescendant'), await last.getAttribute('id'))
  assert.ok(await menu.evaluate(list => {
    const box = list.getBoundingClientRect()
    const style = getComputedStyle(list)
    const item = list.lastElementChild.getBoundingClientRect()
    return list.scrollTop > 0 && box.top >= 0 && box.bottom <= innerHeight && item.bottom <= box.bottom &&
      style.backdropFilter.includes('blur(') && style.backgroundColor.startsWith('rgba(')
  }))
  await page.keyboard.press('Escape')
  await menu.waitFor({ state: 'hidden' })
  assert.ok(await page.getByRole('dialog', { name: 'Settings' }).isVisible())
  assert.equal(await trigger.innerText(), 'Windows default')
  await trigger.click()
  await page.getByRole('heading', { name: 'Audio devices' }).click()
  await menu.waitFor({ state: 'hidden' })
  await trigger.press('Enter')
  await page.keyboard.press('End')
  await page.keyboard.press('Enter')
  assert.equal(await trigger.innerText(), 'Input 19')
  assert.ok(await trigger.evaluate(button => document.activeElement === button))
})

test('Fast Flags combines presets, local search and validated JSON with revision-aware saving', async t => {
  const flags = {
    enabled: true, revision: 'first', flags: { DFIntQuality: '2' },
    available: [{ name: 'FFlagExample', type: 'bool', group: 'Geometry' }, { name: 'DFIntQuality', type: 'int', group: 'Quality' }],
    presets: [{ id: 'example', title: 'Example preset', group: 'Geometry', control: 'toggle', keys: ['FFlagExample'],
      options: ['Off', 'On'], values: [{}, { FFlagExample: 'True' }] }],
  }
  const page = await settings(t, {
    'flags-read': flags,
    'flags-save': { ...flags, revision: 'second', flags: { FFlagExample: 'True' } },
  })
  await section(page, 'Fast Flags')
  await check(page, 'Example preset').click()
  assert.equal(await check(page, 'Example preset').locator('path').getAttribute('pathLength'), '1')
  await page.keyboard.press('Control+f')
  assert.equal(await page.evaluate(() => document.activeElement.id), 'flag-search')
  await page.keyboard.type('geometry')
  assert.equal(await combo(page, 'FFlagExample').innerText(), 'True')
  assert.ok(await page.getByLabel('DFIntQuality').isHidden())
  await page.evaluate(() => { window.importFlags = '{"DFIntQuality":3}' })
  await button(page, 'Import JSON').click()
  await button(page, 'Edit JSON').click()
  const input = page.getByLabel('Fast Flags JSON')
  assert.deepEqual(JSON.parse(await input.inputValue()), { DFIntQuality: '3', FFlagExample: 'True' })
  await input.fill('{"Unknown":1}')
  assert.ok(await button(page, 'Save changes').isDisabled())
  await input.fill('{')
  assert.ok(await button(page, 'List view').isDisabled())
  assert.equal((await calls(page, 'flags-save')).length, 0)
  await input.fill('{"FFlagExample":true}')
  await button(page, 'Save changes').click()
  await sent(page, 'flags-save')
  const request = (await calls(page, 'flags-save'))[0]
  assert.equal(request.revision, 'first')
  assert.deepEqual(request.flags, { DFIntQuality: null, FFlagExample: 'True' })
})

test('shortcut management polls and confirms removals, and About reads the selected report', async t => {
  const shortcuts = { desktop: true, startMenu: false, games: [{ name: 'Island', place: '189707', automatic: true }] }
  const page = await settings(t, {
    'shortcuts-read': { busy: true },
    'shortcuts-poll': shortcuts,
    'shortcuts-rename': { ...shortcuts, games: [{ name: 'Coast', place: '189707', automatic: false }] },
    'shortcuts-remove': { ...shortcuts, games: [] },
    'about-read': { reports: [{ id: 'recent', date: 'Today' }, { id: 'older', date: 'Yesterday' }],
      credits: 'Test contributors', licenses: 'License fixture' },
    'about-report': req => ({ text: 'Report for ' + req.id }),
  })
  await section(page, 'Integrations')
  await button(page, 'Rename').click()
  await page.getByLabel('Shortcut name').fill('Coast')
  await button(page, 'Save name').click()
  await button(page, 'Remove Coast').click()
  await dialog(page, 'Cancel')
  assert.equal((await calls(page, 'shortcuts-remove')).length, 0)
  await button(page, 'Remove Coast').click()
  await dialog(page, 'Remove')
  await sent(page, 'shortcuts-remove')
  assert.equal((await calls(page, 'shortcuts-rename'))[0].newName, 'Coast')
  const removal = (await calls(page, 'shortcuts-remove'))[0]
  assert.deepEqual([removal.confirmed, removal.name, removal.place], [true, 'Coast', '189707'])
  await section(page, 'About')
  await combo(page, 'Crash report').click()
  await option(page, 'Yesterday').click()
  await page.getByText('Report for older').waitFor()
  await page.getByText('License fixture').waitFor()
})

test('installation shows version pages and release notes, validates an APK and confirms older versions', async t => {
  const installed = {
    code: 5, installed: '2.5', canValidate: true, canDownload: true, autoUpdate: true,
    currentVersion: '0.1.45', launcherStage: 'current', launcherInstalled: true, launcherAutoUpdate: true,
    versions: [6, 5, 4, 3, 2].map(code => ({ code, name: '2.' + code, bytes: 1024, date: '2026-12-01' })),
    releases: [{ name: 'Elixir 0.1.45', version: '0.1.45', installed: true, notes: 'Sample release notes', date: '2026-12-02' }],
  }
  const page = await settings(t, {
    'install-read': installed,
    'install-validate': { validatedCode: 7, file: 'sample.apk', validated: '2.7' },
    'install-local': { ...installed, code: 7, installed: '2.7', validatedCode: 0 },
    'install-version': { ...installed, code: 2, installed: '2.2', autoUpdate: false },
  })
  await section(page, 'Installation')
  assert.ok(await button(page, 'Install Roblox 2.5').isDisabled())
  await button(page, 'Show notes for 0.1.45').click()
  await page.getByText('Sample release notes').waitFor()
  await button(page, 'Next page of Roblox versions').click()
  await button(page, 'Install Roblox 2.2').click()
  await dialog(page, 'Cancel')
  assert.equal((await calls(page, 'install-version')).length, 0)
  await button(page, 'Install Roblox 2.2').click()
  await dialog(page, 'Install version')
  await sent(page, 'install-version')
  assert.equal((await calls(page, 'install-version'))[0].code, 2)
  await page.evaluate(() => { window.apkPath = 'C:\\fixtures\\sample.apk' })
  await button(page, 'Choose APK').click()
  await button(page, 'Install file').click()
  await sent(page, 'install-local')
  assert.equal((await calls(page, 'install-validate'))[0].path, 'C:\\fixtures\\sample.apk')
  assert.equal((await calls(page, 'install-local'))[0].code, 7)
})

test('Installation targets x86_64 without a CPU selector', async t => {
  const page = await settings(t, {
    'install-read': (_, state) => state.info,
    'install-latest': (_, state) => state.info,
    'install-validate': (_, state) => ({ ...state.info, validated: '2.21', validatedCode: 21, file: 'sample.apk' }),
    'install-local': (_, state) => state.info,
  }, { info: { code: 0, launcherStage: 'current', canValidate: true, canDownload: true,
    versions: [{ code: 21, name: '2.21' }] } })
  await section(page, 'Installation')
  await page.getByText('Android x86-64', { exact: true }).waitFor()
  assert.equal(await combo(page, 'Architecture').count(), 0)
  await button(page, 'Install Roblox').click()
  await sent(page, 'install-latest')
  await page.evaluate(() => { window.apkPath = 'C:\\fixtures\\sample.apk' })
  await button(page, 'Choose APK').click()
  await button(page, 'Install file').click()
  await sent(page, 'install-local')
  for (const action of ['install-latest', 'install-validate', 'install-local'])
    assert.equal((await calls(page, action))[0].abi, 'x86_64')
})

test('Installation keeps rollback available on an existing x86_64 profile', async t => {
  const page = await settings(t, {
    'install-read': { code: 21, installed: '2.21', previousCode: 20, previous: '2.20',
      launcherStage: 'current', versions: [{ code: 21, name: '2.21' }] },
  })
  await section(page, 'Installation')
  await button(page, 'Roll back').waitFor()
  assert.ok(await button(page, 'Install Roblox 2.21').isDisabled())
  assert.equal(await combo(page, 'Architecture').count(), 0)
})

test('local APK policy requires consent, confirms the exact file and offers an official reinstall', async t => {
  const abi = 'x86_64'
  const digest = '0123456789abcdef'.repeat(4)
  const signer = 'fedcba9876543210'.repeat(4)
  const page = await settings(t, {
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
  await section(page, 'Installation')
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
  await button(page, 'Install official Roblox 2.7').click()
  await sent(page, 'install-version')
  assert.deepEqual((await calls(page, 'install-version'))[0], { action: 'install-version', code: 7, abi })
  await button(page, 'Install Roblox 2.7').waitFor()
  assert.ok(await button(page, 'Install Roblox 2.7').isDisabled())
})

test('unofficial files stay disabled without a valid SHA-256 digest or when permission is off', async t => {
  const info = { launcherStage: 'current', versionsLoading: true, canValidate: true, validatedUnofficial: true,
    file: 'sample.apk', validatedCode: 7, validated: '2.7', validatedSha256: 'ab'.repeat(32) }
  const page = await settings(t, {
    'install-read': info, 'install-local-policy': { ...info, allowLocalApks: true, validatedSha256: 'incomplete' },
  })
  await section(page, 'Installation')
  assert.ok(await button(page, 'Install file').isDisabled())
  await check(page, 'Allow unofficial APKs').click()
  await dialog(page, 'Allow unofficial APKs')
  await page.getByText(/Choose the APK again/).waitFor()
  assert.ok(await button(page, 'Install file').isDisabled())
  assert.deepEqual(await calls(page, 'install-local'), [])
})

test('Discord sharing is opt-in and explains primary-window setup and restart', async t => {
  const page = await settings(t, {}, { running: true, discordStatus: 'off' })
  await section(page, 'Integrations')
  await page.getByText('Off for this session').waitFor()
  await page.getByText(/desktop app.*Activity Privacy/).waitFor()
  await page.getByText(/primary Roblox window only/).waitFor()
  assert.equal(await check(page, 'Rich Presence').isChecked(), false)
  assert.ok(await check(page, 'Show experience name').isDisabled())
  await check(page, 'Rich Presence').click()
  await page.getByText('Save your changes and relaunch Roblox.').waitFor()
  assert.ok(await check(page, 'Show experience name').isEnabled())
  assert.ok(await check(page, 'Show Join button').isDisabled())
  await check(page, 'Show experience name').click()
  assert.ok(await check(page, 'Show Join button').isEnabled())
  await page.keyboard.press('Control+s')
  await sent(page, 'save')
  assert.deepEqual((await calls(page, 'save'))[0].patch.integrations, {
    discord_rich_presence: true, discord_show_game: true,
  })
})

test('Discord reports acknowledgements only for the current primary window', async t => {
  const page = await settings(t, {}, { running: true, discordStatus: 'waiting' })
  await section(page, 'Integrations')
  await page.getByText('Open Discord on this PC').waitFor()
  const status = async (token, label, restart = false) => {
    await page.evaluate(({ token, restart }) => {
      window.state.discordStatus = token
      window.state.discordRestartRequired = restart
      window.state.config.integrations.discord_rich_presence = true
      window.dispatchEvent(new Event('focus'))
    }, { token, restart })
    await page.getByText(label, { exact: true }).waitFor()
  }
  await status('connecting', 'Connecting to Discord')
  await status('connected', 'Connected to Discord')
  assert.equal(await page.getByText('Discord accepted your activity').count(), 0)
  await status('active', 'Discord accepted your activity')
  await check(page, 'Rich Presence').click()
  await page.getByText(/Sharing can continue until you close Roblox/).waitFor()
  await button(page, 'Discard').click()
  await status('fallback', 'Discord accepted text-only activity')
  await status('rejected', 'Discord rejected the update')
  await status('retrying', 'Reconnecting to Discord')
  await status('idle', 'Waiting for an experience', true)
  await page.getByText('Relaunch Roblox to apply your changes.').waitFor()
  await status('unavailable', 'Live status unavailable')
  await status('closed', 'Ready for your next game')
  assert.equal(await page.getByText(/Discord accepted/).count(), 0)
  assert.equal(await page.getByText('Relaunch Roblox to apply your changes.').count(), 0)
  assert.deepEqual(await calls(page, 'save'), [])
})
