import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

const button = (page,name) => page.getByRole('button',{name,exact:true})
const activity = [
  {place:'9007199254740999',universe:'100',title:'[🎁 UPDATE] First game',creator:'Studio A',seconds:60,duration:'1 min',day:'Today',rejoin:true},
  {place:'200',universe:'201',title:'Second game',creator:'Studio B',seconds:540,duration:'9 min',day:'Yesterday'}
]
const calls = (page,key) => page.evaluate(k => window.requests.filter(r => r.action === k),key)
const search = page => page.getByPlaceholder('Search recent games and settings',{exact:true})

test('Home uses local history for Continue, search, play and rejoin',async t=>{
  const page=await launch(t,{width:840,height:560,state:{activity}})
  const nav=page.getByRole('navigation',{name:'Main'})
  assert.deepEqual(await nav.getByRole('button').allTextContents(),['Home','Settings'])
  await page.getByRole('heading',{name:/^Continue/}).waitFor()
  assert.equal(await button(page,'See all').count(),0)
  assert.equal(await page.locator('.hero h1').innerText(),'First game')
  await button(page,'Second game').click()
  assert.ok(await page.locator('.play-button svg path').first().evaluate(path=>path.isPointInFill(new DOMPoint(128,128))))
  await button(page,'Play').click()
  assert.deepEqual(await calls(page,'replay'),[{place:'200',action:'replay'}])
  await page.keyboard.press('Control+k')
  await search(page).fill('studio a')
  await search(page).press('Enter')
  await search(page).waitFor({state:'hidden'})
  assert.equal(await page.locator('.hero h1').innerText(),'First game')
  await button(page,'Details').click()
  await button(page,'Rejoin server').click()
  assert.deepEqual((await calls(page,'replay')).at(-1),{action:'replay',place:activity[0].place,sameServer:true})
})

test('the full recent game rail is selectable without leaving Home',async t=>{
  const games=Array.from({length:25},(_,i)=>({...activity[1],title:'Game '+i,place:String(300+i),universe:String(400+i)}))
  const page=await launch(t,{width:840,height:560,state:{activity:games}})
  await button(page,'Game 24').click()
  assert.equal(await page.locator('.hero h1').innerText(),'Game 24')
  await button(page,'Play').click()
  assert.deepEqual(await calls(page,'replay'),[{action:'replay',place:'324'}])
  assert.equal(await button(page,'Home').getAttribute('aria-current'),'page')
})

test('an empty profile launches directly without an extra dialog',async t=>{
  const page=await launch(t,{state:{config:{}}})
  await button(page,'Install & play').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await calls(page,'play'),[{action:'play'}])
  assert.deepEqual(await calls(page,'prompt'),[])
  assert.equal(await page.locator('dialog[open]').count(),0)
})

test('search opens Display and saves only launcher motion preferences',async t=>{
  const page=await launch(t,{state:{activity}})
  await page.keyboard.press('Control+k')
  await search(page).fill('Display')
  await search(page).press('Enter')
  await page.getByRole('checkbox',{name:'Interface animations'}).click()
  await button(page,'Save changes').click()
  await page.waitForSelector('[data-motion="false"]')
  assert.equal(await page.evaluate(()=>window.requests.find(r=>r.command==='save_layout').layout.animations),false)
  assert.deepEqual(await calls(page,'save'),[])
  await button(page,'Home').click()
  await button(page,'Details').click()
  await button(page,'Open Roblox').click()
  assert.deepEqual(await calls(page,'play'),[{action:'play'}])
})

test('Home and Settings manage history without loading retired tabs',async t=>{
  const page=await launch(t,{state:{activity},layout:{news:true,animations:true,pins:['23'],profilePins:{'7':['8']}}})
  await button(page,'Details').click()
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
