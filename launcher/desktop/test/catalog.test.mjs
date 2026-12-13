import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

const chart = { title: 'River race', creator: 'Racing Club', place: '101', universe: '201',
  description: 'Race down the river.', playing: 10, rating: 90 }
const match = { ...chart, title: 'Island adventure', place: '9007199254740999', universe: '202' }
const button = (root, name) => root.getByRole('button', { name, exact: true })
const charts = page => button(page.getByRole('navigation', { name: 'Main' }), 'Charts').click()
const played = page => page.evaluate(() => window.requests.filter(r => r.action === 'play-place'))

test('Continue uses local history and shows public stats without a separate Roblox Home button',async t => {
  const game = {title:'Ocean ride',creator:'Water park',universe:'903',place:'648',duration:'15 min',day:'Today'}
  const page = await launch(t,{state:{activity:[game]},replies:{
    game_stats:[{universe:'903',rating:86,playing:10400}],catalog:[chart],
  }})
  const resume = button(page,game.title)
  await resume.getByText('86%').waitFor()
  assert.match(await resume.innerText(),/10\.4K/)
  const requests = () => page.evaluate(() => window.requests.filter(item => item.command))
  assert.deepEqual((await requests()).find(item => item.command === 'game_stats').universes,['903'])
  assert.equal(await button(page,'Roblox Home').count(),0)
  assert.equal(await page.locator('iframe').count(),0)
  assert.ok(!(await requests()).some(r => r.command === 'roblox_site' || r.command === 'open_external'))
  await button(page,'Play').click()
  assert.equal(await page.evaluate(() => window.requests.find(item => item.action === 'replay').place),'648')
})

test('global search sends a game query only when the Roblox search action is chosen',async t => {
  const page = await launch(t,{replies:{catalog:[match]}})
  await page.keyboard.press('Control+k')
  await page.getByRole('textbox').fill('island')
  const queries = () => page.evaluate(() => window.requests.filter(r => r.command === 'catalog' && r.query))
  assert.equal((await queries()).length,0)
  await page.getByRole('button',{name:/Search Roblox for/}).click()
  await button(page,match.title).waitFor()
  assert.equal((await queries())[0].query,'island')
  await page.keyboard.press('Control+f')
  assert.ok(await page.getByPlaceholder('Search Roblox games').evaluate(n => document.activeElement === n))
})

test('Charts lists games, searches Roblox and plays the selected place without rounding its ID', async t => {
  const page = await launch(t, {
    state: { chart, match },
    replies: { catalog: ({ query }, state) => [query ? state.match : state.chart] },
  })
  await charts(page)
  await button(page, chart.title).waitFor()
  const search = page.getByPlaceholder('Search Roblox games')
  await search.fill('island')
  await button(page, match.title).waitFor()
  assert.ok(await button(page, chart.title).isHidden())
  const queries = await page.evaluate(() => window.requests.filter(r => r.command === 'catalog').map(r => r.query))
  assert.ok(queries.includes(''))
  assert.equal(queries.at(-1), 'island')
  await button(page, match.title).click()
  await button(page.getByRole('dialog'), 'Play').click()
  await page.waitForFunction(() => window.requests.some(r => r.action === 'play-place'))
  assert.deepEqual(await played(page), [{ action: 'play-place', place: match.place }])
})

test('a delayed Charts response cannot replace the newer search result', async t => {
  const page = await launch(t, {
    state: { chart, match },
    replies: {
      catalog: async ({ query }, state) => {
        if (query === 'river') await new Promise(resolve => { window.finishRiver = resolve })
        return [query === 'island' ? state.match : state.chart]
      },
    },
  })
  await charts(page)
  const search = page.getByPlaceholder('Search Roblox games')
  await search.fill('river')
  await page.waitForFunction(() => typeof window.finishRiver === 'function')
  await search.fill('island')
  await button(page, match.title).waitFor()
  await page.evaluate(() => {
    window.finishRiver()
    return new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))
  })
  assert.ok(await button(page, match.title).isVisible())
  assert.ok(await button(page, chart.title).isHidden())
})

test('Charts directs an uninstalled profile to Installation without starting a place', async t => {
  const page = await launch(t, {
    state: { config: {} },
    replies: { catalog: [chart], 'install-read': { code: 0, versions: [], versionsLoading: true, launcherStage: 'current' } },
  })
  await charts(page)
  await button(page, chart.title).click()
  await button(page.getByRole('dialog'), 'Install Roblox').click()
  await page.getByRole('heading', { name: 'Installation', exact: true }).waitFor()
  await page.waitForFunction(() => window.requests.some(r => r.action === 'install-read'))
  assert.deepEqual(await played(page), [])
})
