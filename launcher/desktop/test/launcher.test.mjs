import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

const button = (page,name) => page.getByRole('button',{name,exact:true})
const replies = { 'history-remove': (req, state) => {
  state.activity = state.activity.filter(g => g.place !== req.place)
  return state
}}
const activity = [
  {place:'9007199254740999',universe:'100',title:'[🎁 UPDATE] First game',creator:'Studio A',seconds:60,duration:'1 min',day:'Today',rejoin:true},
  {place:'200',universe:'201',title:'Second game',creator:'Studio B',seconds:540,duration:'9 min',day:'Yesterday'}
]
const calls = (page,key) => page.evaluate(k => window.requests.filter(r => r.action === k),key)

test('covers, search, replay and history retain place IDs as strings',async t => {
  const page = await launch(t,{width:840,height:560,state:{activity},replies})
  const title = page.locator('h1')
  assert.equal(await title.innerText(),'First game')
  await button(page,'Second game').click()
  assert.equal(await page.locator('.play-button svg path').first().evaluate(path => path.isPointInFill(new DOMPoint(128,128))),true)
  await button(page,'Play').click()
  assert.deepEqual(await calls(page,'replay'),[{place:'200',action:'replay'}])
  await page.keyboard.press('Control+k')
  const search = page.getByRole('dialog').getByRole('textbox')
  await search.fill('studio a')
  await search.press('Enter')
  await page.getByText('First game',{exact:true}).waitFor()
  await button(page,'See all').click()
  assert.equal(await page.locator('.play-button svg path').first().evaluate(path => path.isPointInFill(new DOMPoint(128,128))),true)
  await button(page,'Rejoin server').click()
  assert.deepEqual((await calls(page,'replay')).at(-1),{action:'replay',place:activity[0].place,sameServer:true})
  await button(page,'Recently played').click()
  assert.equal(await page.locator('article h3').first().textContent(),'Second game')
  await button(page,'Manage history').click()
  await button(page,'Remove').first().click()
  await page.keyboard.press('Escape')
  assert.deepEqual(await calls(page,'history-remove'),[])
  await button(page,'Remove').first().click()
  await button(page.getByRole('dialog',{name:'Remove from history?'}),'Remove').click()
  await page.getByText('Second game',{exact:true}).waitFor({state:'detached'})
  assert.equal((await calls(page,'history-remove'))[0].place,'200')
})

test('launches from an empty profile, routes prompts inline and filters news',async t => {
  const page = await launch(t,{state:{config:{}},stories:[
    {title:'First story',url:'https://devforum.roblox.com/t/1',source:'DevForum'},
    {title:'Second story',url:'https://status.roblox.com/',source:'Status'}
  ],replies:{play: (req,state) => ({...state,prompt:{title:'Choose an account',serial:42,
    actions:[{label:'Profile one'},{label:'Cancel',cancel:true}]}})}})
  await button(page,'Install & play').click()
  await button(page,'Profile one').click()
  assert.deepEqual(await calls(page,'prompt'),[{action:'prompt',serial:42,index:0}])
  await button(page,'All news').click()
  await button(page,'Status').click()
  assert.equal(await page.locator('.story').count(),1)
  await page.locator('.story').click()
  const links = await page.evaluate(() => window.requests.filter(r => r.command === 'open_external').map(r => r.url))
  assert.deepEqual(links,['https://status.roblox.com/'])
})

test('launcher display preferences are independent of Roblox graphics',async t => {
  const page = await launch(t,{initialPage:'display',state:{activity}})
  await page.getByRole('checkbox',{name:'Interface animations'}).click()
  await page.getByRole('checkbox',{name:'Latest news on Home'}).click()
  await button(page,'Save changes').click()
  await page.waitForSelector('[data-motion="false"]')
  assert.deepEqual(await page.evaluate(() => window.requests.find(r => r.command === 'save_layout').layout), {animations:false, news:false})
  assert.deepEqual(await calls(page,'save'),[])
  await button(page,'Home').click()
  await page.locator('.hero').waitFor()
  assert.equal(await page.locator('.story').count(),0)
  await button(page,'Details').click()
  await button(page,'Open Roblox').click()
  assert.equal((await calls(page,'play')).length,1)
})
