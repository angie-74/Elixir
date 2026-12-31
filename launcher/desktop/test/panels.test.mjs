import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

const tabs = [
  'Graphics', 'Display', 'Mods', 'Performance', 'Fast Flags', 'Audio devices',
  'Integrations', 'Installation', 'Developer', 'About',
]

test('Settings uses a compact sidebar layout and every section fits at 840×560 and 720×480', async t => {
  const activity = ['First game', 'Coastline'].map((title, i) => ({
    title, place: String(100 + i), universe: String(200 + i), creator: 'Studio', seconds: 60,
    duration: '1 min', day: 'Today', playing: false, rejoin: false,
  }))
  const page = await launch(t, {
    width: 840, height: 560, state: { activity },
    replies: {
      'global-read': { quality: 0, fps: -1, sensitivity: 1, textSize: 1, transparency: 0, readOnly: false },
      'about-read': { reports: [], credits: 'Elixir Project Authors', licenses: 'License' },
    },
  })
  await page.getByRole('button', { name: 'Coastline', exact: true }).click()
  assert.equal(await page.locator('.hero h1').innerText(), 'Coastline')
  const open = () => page.getByRole('button', { name: 'Settings', exact: true }).click()
  const dialog = page.getByRole('dialog', { name: 'Settings' })
  const heading = dialog.locator('.cfg-heading')
  await open()
  await dialog.waitFor({ state: 'visible' })
  const nav = dialog.getByRole('navigation', { name: 'Settings sections' })
  assert.deepEqual(await nav.getByRole('button').allTextContents(), tabs)
  for (const [width, height] of [[840, 560], [720, 480]]) {
    await page.setViewportSize({ width, height })
    const boxes = await nav.locator('.cfg-tab').evaluateAll(nodes => nodes.map(node => {
      const r = node.getBoundingClientRect()
      return { left: r.left, top: r.top, right: r.right, bottom: r.bottom, height: r.height }
    }))
    assert.ok(boxes.every(b => Math.abs(b.left - boxes[0].left) <= 1), 'tabs sit in one vertical column')
    for (let i = 1; i < boxes.length; i++) assert.ok(boxes[i].top >= boxes[i - 1].bottom - 1, 'tabs stack top to bottom')
    assert.ok(boxes.every(b => b.left >= 0 && b.top >= 0 && b.right <= width && b.bottom <= height),
      'every section tab fits at ' + width + '×' + height)
    assert.ok(boxes.every(b => b.height <= 34), 'tabs stay compact')
    const side = await dialog.locator('.cfg-side').boundingBox()
    assert.ok(side.width <= 190, 'sidebar stays compact')
    const body = await dialog.locator('.cfg-body').boundingBox()
    assert.ok(body.x >= side.x + side.width - 1 && body.x + body.width <= width + 1, 'content sits beside the sidebar')
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false)
  }
  await page.setViewportSize({ width: 840, height: 560 })
  assert.equal(await heading.innerText(), 'Graphics')
  await dialog.getByRole('button', { name: 'Next section', exact: true }).click()
  assert.equal(await heading.innerText(), 'Display')
  await dialog.getByRole('button', { name: 'Previous section', exact: true }).click()
  assert.equal(await heading.innerText(), 'Graphics')
  await dialog.getByRole('button', { name: 'Previous section', exact: true }).click()
  assert.equal(await heading.innerText(), 'About')
  for (const name of ['Developer', 'Installation', 'Fast Flags']) {
    await nav.getByRole('button', { name, exact: true }).click()
    assert.equal(await heading.innerText(), name)
    const box = await nav.getByRole('button', { name, exact: true }).boundingBox()
    assert.ok(box.x >= 0 && box.y >= 0 && box.x + box.width <= 840 && box.y + box.height <= 560, name + ' is visible')
  }
  await dialog.getByRole('button', { name: 'Back to Home', exact: true }).click()
  await dialog.waitFor({ state: 'hidden' })
  assert.equal(await page.locator('.hero h1').innerText(), 'Coastline')
  await page.keyboard.press('Escape')
  assert.equal(await page.locator('.hero h1').innerText(), 'Elixir')
  await open()
  await dialog.waitFor({ state: 'visible' })
  await page.keyboard.press('Escape')
  await dialog.waitFor({ state: 'hidden' })
  assert.equal(await page.locator('.hero h1').innerText(), 'Elixir')
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth > innerWidth)
  assert.equal(overflow, false)
})

test('compact Home controls and shelf fit at 960×640, 840×560 and 720×480', async t => {
  const page = await launch(t, { width: 960, height: 640 })
  const bar = page.locator('.topbar')
  const actions = []
  for (const [width, height] of [[720, 480], [840, 560], [960, 640]]) {
    await page.setViewportSize({ width, height })
    const header = await bar.boundingBox()
    assert.ok(header.height <= 50, 'top bar stays compact')
    const hero = await page.locator('.hero').boundingBox()
    assert.ok(hero.y >= header.y + header.height - 1)
    const buttons = bar.locator('.circle-btn')
    assert.equal(await buttons.count(), 4)
    let right = 0
    for (const name of ['Settings', 'Minimize', 'Maximize or restore', 'Close']) {
      const box = await bar.getByRole('button', { name, exact: true }).boundingBox()
      assert.ok(box.x >= right && box.x + box.width <= width, name + ' fits the header')
      right = box.x + box.width
      assert.ok(Math.abs(box.width - 30) <= 1 && Math.abs(box.height - 30) <= 1)
    }
    const profile = await bar.getByRole('button', { name: 'Roblox profiles' }).boundingBox()
    assert.ok(profile.x >= 0 && profile.x + profile.width < header.x + header.width)
    const shelf = await page.locator('.shelf, .recents-empty').first().boundingBox()
    assert.ok(shelf.y + shelf.height <= height, 'Continue shelf stays inside the window')
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth > innerWidth), false)
  }
  await page.setViewportSize({ width: 960, height: 640 })
  await page.getByRole('button', { name: 'Settings', exact: true }).click()
  await page.getByRole('button', { name: 'Back to Home', exact: true }).click()
  for (const name of ['Minimize', 'Maximize or restore', 'Close'])
    await page.getByRole('button', { name, exact: true }).click()
  actions.push('minimize', 'maximize', 'close')
  assert.deepEqual(await page.evaluate(() => window.requests.filter(r => r.command === 'window_action').map(r => r.action)), actions)
})
