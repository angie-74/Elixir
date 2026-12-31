import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

const tabs = [
  'Graphics', 'Display', 'Mods', 'Performance', 'Fast Flags', 'Audio devices',
  'Integrations', 'Installation', 'Developer', 'About',
]

test('Settings is a full Melon-style view with horizontal tabs, section stepping and back controls at 840×560', async t => {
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
  const strips = await nav.locator('.cfg-tab').evaluateAll(nodes => nodes.map(node => Math.round(node.getBoundingClientRect().top)))
  assert.ok(strips.every(top => Math.abs(top - strips[0]) <= 1), 'tabs sit in one horizontal row')
  assert.equal(await heading.innerText(), 'Graphics')
  await dialog.getByRole('button', { name: 'Next section', exact: true }).click()
  assert.equal(await heading.innerText(), 'Display')
  await dialog.getByRole('button', { name: 'Previous section', exact: true }).click()
  assert.equal(await heading.innerText(), 'Graphics')
  await dialog.getByRole('button', { name: 'Previous section', exact: true }).click()
  assert.equal(await heading.innerText(), 'About')
  for (const name of ['Developer', 'Installation']) {
    await nav.getByRole('button', { name, exact: true }).click()
    const box = await nav.getByRole('button', { name, exact: true }).boundingBox()
    assert.ok(box.x >= 0 && box.x + box.width <= 840, name + ' tab scrolls into view')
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

test('Home window controls stay reachable and the hero never overlaps the top bar at both window sizes', async t => {
  const page = await launch(t, { width: 1200, height: 768 })
  const bar = page.locator('.topbar')
  const actions = []
  for (const [width, height] of [[840, 560], [1200, 768]]) {
    await page.setViewportSize({ width, height })
    const header = await bar.boundingBox()
    const hero = await page.locator('.hero').boundingBox()
    assert.ok(hero.y >= header.y + header.height - 1)
    assert.ok(header.y >= 0 && header.x >= 0)
    const buttons = bar.locator('.circle-btn')
    assert.equal(await buttons.count(), 4)
    let right = 0
    for (const name of ['Settings', 'Minimize', 'Maximize or restore', 'Close']) {
      const box = await bar.getByRole('button', { name, exact: true }).boundingBox()
      assert.ok(box.x >= right && box.x + box.width <= width, name + ' fits the header')
      right = box.x + box.width
      assert.ok(Math.abs(box.width - 34) <= 1 && Math.abs(box.height - 34) <= 1)
    }
    const profile = await bar.getByRole('button', { name: 'Roblox profiles' }).boundingBox()
    assert.ok(profile.x >= 0 && profile.x + profile.width < header.x + header.width)
  }
  await page.getByRole('button', { name: 'Settings', exact: true }).click()
  await page.getByRole('button', { name: 'Back to Home', exact: true }).click()
  for (const name of ['Minimize', 'Maximize or restore', 'Close'])
    await page.getByRole('button', { name, exact: true }).click()
  actions.push('minimize', 'maximize', 'close')
  assert.deepEqual(await page.evaluate(() => window.requests.filter(r => r.command === 'window_action').map(r => r.action)), actions)
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth > innerWidth)
  assert.equal(overflow, false)
})
