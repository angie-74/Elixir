import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

test('Settings preserves the selected backdrop across every dismissal method at 840×560', async t => {
  const activity = ['First game', 'Coastline'].map((title, i) => ({
    title, place: String(100 + i), universe: String(200 + i), creator: 'Studio', seconds: 60,
    duration: '1 min', day: 'Today', playing: false, rejoin: false,
  }))
  const page = await launch(t, {
    width: 840, height: 560, state: { activity },
    media: { banner201: '/elixir.png' }, replies: { 'global-read': { quality: 0, fps: -1 } },
  })
  const tab = name => page.getByRole('navigation', { name: 'Main' }).getByRole('button', { name, exact: true })
  await page.getByRole('button', { name: 'Coastline', exact: true }).click()
  const image = page.locator('.backdrop .hero-image')
  await image.waitFor({ state: 'visible' })
  const original = await image.elementHandle()
  async function sameBackdrop() {
    assert.equal(await image.count(), 1)
    assert.ok(await image.evaluate((current, first) => current === first && current.isConnected, original))
  }
  for (const close of ['escape','button','outside']) {
    const name = 'Settings'
    await tab(name).click()
    const panel = page.getByRole('dialog', { name, exact: true })
    await panel.waitFor({ state: 'visible' })
    const back = panel.getByRole('button', { name: 'Back to Home', exact: true })
    await back.waitFor({ state: 'visible' })
    await sameBackdrop()
    if (close === 'escape') await page.keyboard.press('Escape')
    else if (close === 'button') await back.click()
    else await page.mouse.click(6, 300)
    await panel.waitFor({ state: 'hidden' })
    assert.equal(await tab('Home').getAttribute('aria-current'), 'page')
    assert.equal(await page.locator('.hero h1').innerText(), 'Coastline')
    await sameBackdrop()
  }
})

test('header pills and tab panel share the same blur without covering content or blocking window controls', async t => {
  const page = await launch(t, { width: 840, height: 560 })
  const bar = page.locator('.topbar')
  const actions = []
  const surface = async element => element.evaluate(async node => {
    await Promise.all(node.getAnimations().map(animation => animation.finished))
    const style = getComputedStyle(node)
    const color = document.createElement('canvas').getContext('2d')
    color.fillStyle = style.backgroundColor
    color.fillRect(0, 0, 1, 1)
    return { filter: style.backdropFilter, alpha: color.getImageData(0, 0, 1, 1).data[3] / 255 }
  })
  for (const [width, height] of [[840, 560], [1200, 768]]) {
    await page.setViewportSize({ width, height })
    const header = await bar.boundingBox()
    assert.ok((await page.locator('.hero').boundingBox()).y >= header.y + header.height)
    await bar.getByRole('button', { name: 'Settings', exact: true }).click()
    const panel = page.locator('.tab-panel')
    await panel.waitFor({ state: 'visible' })
    const glass = await surface(panel)
    assert.match(glass.filter, /blur\([1-9][\d.]*px\)/)
    assert.ok(glass.alpha > 0 && glass.alpha < 1)
    const bounds = await panel.boundingBox()
    assert.ok(bounds.y >= header.y + header.height && bounds.y + bounds.height <= height)
    const pills = await bar.locator('.pill').all()
    assert.equal(pills.length, 5)
    let right = 0
    for (const pill of pills) {
      const box = await pill.boundingBox()
      assert.ok(box.x >= right && box.x + box.width <= width)
      right = box.x + box.width
      const normal = await surface(pill)
      assert.equal(normal.filter, glass.filter)
      assert.ok(normal.alpha > 0 && normal.alpha < 1)
      if (await pill.evaluate(node => node.matches('button.pill'))) {
        await pill.hover()
        const hover = await surface(pill)
        assert.equal(hover.filter, glass.filter)
        assert.ok(hover.alpha > 0 && hover.alpha < 1)
      }
    }
    await page.keyboard.press('Escape')
    await panel.waitFor({ state: 'hidden' })
    for (const name of ['Minimize', 'Maximize or restore', 'Close'])
      await bar.getByRole('button', { name, exact: true }).click()
    actions.push('minimize', 'maximize', 'close')
    assert.deepEqual(await page.evaluate(() => window.requests.filter(r => r.command === 'window_action').map(r => r.action)), actions)
  }
})
