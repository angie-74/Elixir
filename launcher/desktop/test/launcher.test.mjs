import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

const button = (page,name) => page.getByRole('button',{name,exact:true})
const activity = [
  {place:'9007199254740999',universe:'100',title:'[UPDATE] First game',creator:'Studio A',seconds:60,duration:'1 min',day:'Today',rejoin:true},
  {place:'200',universe:'201',title:'Second game',creator:'Studio B',seconds:540,duration:'9 min',day:'Yesterday'}
]
const calls = (page,key) => page.evaluate(k => window.requests.filter(r => r.action === k),key)
const search = page => page.getByPlaceholder('Search recent games and settings',{exact:true})

test('Home shows the Elixir hero and local history drives Play, search and rejoin', async t => {
  const page = await launch(t,{width:840,height:560,state:{activity,
    config:{installed:{version_name:'2.750.2046',installed_at:'2026-12-24T10:00:00Z'}}}})
  await page.locator('.hero h1').waitFor()
  assert.equal(await page.locator('.hero h1').innerText(),'Elixir')
  assert.equal(await page.locator('.hero-line').innerText(),'Stable 0.1.69')
  assert.match(await page.locator('.hero-meta').innerText(),/^Roblox 2\.750\.2046 · updated .*2026/)
  assert.deepEqual(await page.locator('.hero-actions button').allTextContents(),['Play','Join'])
  await page.getByRole('heading',{name:/^Continue/}).waitFor()
  await button(page,'Play').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await calls(page,'play'),[{action:'play'}])
  await button(page,'Second game').click()
  assert.equal(await page.locator('.hero h1').innerText(),'Second game')
  assert.equal(await button(page,'Second game').getAttribute('aria-pressed'),'true')
  await button(page,'Play').click()
  assert.deepEqual((await calls(page,'replay')).at(-1),{action:'replay',place:'200'})
  await page.keyboard.press('Escape')
  assert.equal(await page.locator('.hero h1').innerText(),'Elixir')
  await button(page,'Second game').click()
  await button(page,'Elixir home').click()
  assert.equal(await page.locator('.hero h1').innerText(),'Elixir')
  await page.keyboard.press('Control+k')
  await search(page).fill('studio a')
  await search(page).press('Enter')
  await search(page).waitFor({state:'hidden'})
  assert.equal(await page.locator('.hero h1').innerText(),'First game')
  await button(page,'Rejoin server').click()
  assert.deepEqual((await calls(page,'replay')).at(-1),{action:'replay',place:activity[0].place,sameServer:true})
  await button(page,'Open Roblox').click()
  assert.deepEqual((await calls(page,'play')).at(-1),{action:'play'})
})

test('the full recent game rail is selectable and spans the Elixir hero at the minimum window size', async t => {
  const games=Array.from({length:25},(_,i)=>({...activity[1],title:'Game '+i,place:String(300+i),universe:String(400+i)}))
  const page = await launch(t,{width:840,height:560,state:{activity:games}})
  await button(page,'Game 24').click()
  assert.equal(await page.locator('.hero h1').innerText(),'Game 24')
  await button(page,'Play').click()
  assert.deepEqual(await calls(page,'replay'),[{action:'replay',place:'324'}])
  const bounds = await page.evaluate(() => ({
    shelf: document.querySelector('.shelf').getBoundingClientRect().bottom,
    height: innerHeight,
    overflow: document.documentElement.scrollWidth > innerWidth,
  }))
  assert.ok(!bounds.overflow)
  assert.ok(bounds.shelf <= bounds.height)
})

test('a selected recent game uses its own thumbnail as the full Home background', async t => {
  const banner = 'data:image/svg+xml,' + encodeURIComponent('<svg xmlns="http://www.w3.org/2000/svg" width="768" height="432"><rect width="768" height="432" fill="#2f7df6"/></svg>')
  const icon = 'data:image/svg+xml,' + encodeURIComponent('<svg xmlns="http://www.w3.org/2000/svg" width="150" height="150"><rect width="150" height="150" fill="#f0a23c"/></svg>')
  const page = await launch(t, {width:840, height:560, state:{activity},
    media:{banner100:banner, icon100:icon, icon201:icon}})
  assert.equal(await page.locator('.home-backdrop').count(), 0)
  await page.getByRole('button', {name: /First game/}).click()
  await page.locator('.home-backdrop img').waitFor()
  assert.equal(await page.locator('.home-backdrop img').getAttribute('src'), banner)
  const backdrop = await page.locator('.home-backdrop').boundingBox()
  assert.ok(backdrop.width >= 840 && backdrop.height >= 560, 'thumbnail fills the Home background')
  assert.equal(await page.locator('.home.has-game').count(), 1)
  await button(page,'Second game').click()
  await page.locator('.home-backdrop img').waitFor()
  assert.equal(await page.locator('.home-backdrop img').getAttribute('src'), icon)
  assert.ok(await page.locator('.home-backdrop img.icon-fallback').isVisible())
  await page.keyboard.press('Escape')
  await page.waitForFunction(() => !document.querySelector('.home-backdrop'))
  assert.equal(await page.locator('.home.has-game').count(), 0)
})

test('an empty profile launches directly without an extra dialog', async t => {
  const page=await launch(t,{state:{config:{}}})
  await button(page,'Install & play').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await calls(page,'play'),[{action:'play'}])
  assert.deepEqual(await calls(page,'prompt'),[])
  assert.equal(await page.locator('dialog[open]').count(),0)
})

test('Join accepts Roblox game links, roblox:// links and numeric place IDs', async t => {
  const page = await launch(t,{width:840,height:560,state:{activity}})
  await button(page,'Join').click()
  const dialog = page.getByRole('dialog',{name:'Join a game'})
  await dialog.waitFor()
  const input = dialog.getByLabel('Roblox game link or place ID')
  await input.fill('not a game')
  await dialog.getByRole('button',{name:'Join',exact:true}).click()
  await dialog.getByRole('alert').waitFor()
  assert.deepEqual(await calls(page,'play-place'),[])
  for (const [text,place] of [
    ['https://www.roblox.com/games/4483381587/Example?privateServerLinkCode=abc','4483381587'],
    ['roblox://experiences/start?placeId=123456','123456'],
    ['920587237','920587237'],
  ]) {
    await input.fill(text)
    await input.press('Enter')
    await dialog.waitFor({state:'hidden'})
    await page.waitForFunction(()=>window.requests.filter(r=>r.action==='play-place').length>0)
    assert.deepEqual((await calls(page,'play-place')).at(-1),{action:'play-place',place})
    if (place !== '920587237') { await button(page,'Join').click(); await dialog.waitFor() }
  }
})

test('search opens Display and saves only launcher motion preferences', async t => {
  const page=await launch(t,{state:{activity}})
  await page.keyboard.press('Control+k')
  await search(page).fill('Display')
  await search(page).press('Enter')
  await page.getByRole('checkbox',{name:'Interface animations'}).click()
  await button(page,'Save changes').click()
  await page.waitForSelector('[data-motion="false"]')
  assert.equal(await page.evaluate(()=>window.requests.find(r=>r.command==='save_layout').layout.animations),false)
  assert.deepEqual(await calls(page,'save'),[])
  await button(page,'Back to Home').click()
  await button(page,'Second game').click()
  await button(page,'Open Roblox').click()
  assert.deepEqual(await calls(page,'play'),[{action:'play'}])
})

test('Home and Settings manage history without loading retired tabs', async t => {
  const page=await launch(t,{state:{activity},layout:{news:true,animations:true,pins:['23'],profilePins:{'7':['8']}}})
  await page.getByRole('button',{name:/First game/}).click()
  await button(page,'Remove from history').click()
  await button(page.getByRole('dialog'),'Cancel').click()
  assert.deepEqual(await calls(page,'history-remove'),[])
  await button(page,'Remove from history').click()
  await button(page.getByRole('dialog'),'Remove').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='history-remove'))
  assert.deepEqual(await calls(page,'history-remove'),[{action:'history-remove',place:activity[0].place}])
  await button(page,'Settings').click()
  await button(page,'Integrations').click()
  await button(page,'Clear history').click()
  await button(page.getByRole('dialog',{name:'Clear activity history?'}),'Clear history').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='history-clear'))
  assert.deepEqual(await calls(page,'history-clear'),[{action:'history-clear'}])
  const commands=await page.evaluate(()=>window.requests.map(r=>r.command).filter(Boolean))
  for(const key of ['sync_connections','connections','friends','profiles','news','catalog','chart_categories','communities','marketplace']) assert.ok(!commands.includes(key),key)
})
