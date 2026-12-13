import test from 'node:test'
import assert from 'node:assert/strict'
import { launch } from './helper.mjs'

const button = (root, name) => root.getByRole('button', {name, exact:true})
const tab = (page, name) => button(page.getByRole('navigation', {name:'Main'}), name)
const requests = (page, command) => page.evaluate(key => window.requests.filter(r => r.command === key), command)

async function noWebsite(page) {
  assert.equal(await page.locator('iframe').count(),0)
  assert.deepEqual(await requests(page,'roblox_site'),[])
  assert.deepEqual(await requests(page,'open_external'),[])
}

test('Friends shows local Connections without opening a website', async t => {
  const page = await launch(t)
  await tab(page, 'Friends').click()
  const panel = page.getByRole('dialog', {name:'Friends', exact:true})
  await panel.getByRole('heading', {name:'Connections', exact:true}).waitFor()
  await button(panel,'Import').waitFor()
  await panel.getByPlaceholder('Search saved profiles').waitFor()
  await noWebsite(page)
  assert.deepEqual(await requests(page, 'friends'), [])
  assert.deepEqual(await requests(page, 'profiles'), [])
  await button(panel, 'Back to Home').click()
  await panel.waitFor({state:'hidden'})
  await noWebsite(page)
  assert.equal(await tab(page, 'Home').getAttribute('aria-current'), 'page')
})

test('Import accepts IDs and Roblox profile links and pins each public profile once', async t => {
  const profiles = [
    {id:'1',name:'Roblox',displayName:'Roblox',verified:true},
    {id:'42',name:'ForestRunner',displayName:'Forest Runner',verified:false},
  ]
  const page = await launch(t,{replies:{
    profiles, avatars:({ids}) => ids.map(id => ({id,image:'/elixir.png'})),
  }})
  await tab(page,'Friends').click()
  const panel = page.getByRole('dialog',{name:'Friends',exact:true})
  await button(panel,'Import').click()
  const field = panel.getByLabel('Paste user IDs or Roblox profile links, one per line.',{exact:true})
  await field.fill('https://example.org/users/42/profile')
  await button(panel,'Pin profiles').click()
  await panel.getByRole('alert').waitFor()
  assert.deepEqual(await requests(page,'profiles'),[])
  await field.fill('1\nhttps://www.roblox.com/users/42/profile\n1')
  await button(panel,'Pin profiles').click()
  const cards = panel.locator('.connection-card')
  await cards.filter({hasText:'@ForestRunner'}).waitFor()
  assert.equal(await cards.count(),2)
  assert.deepEqual((await requests(page,'profiles'))[0].ids,['1','42'])
  assert.deepEqual((await requests(page,'save_layout')).at(-1).layout.pins,['1','42'])
  await panel.getByPlaceholder('Search saved profiles').fill('forest')
  await cards.filter({hasText:'@Roblox'}).waitFor({state:'hidden'})
  assert.equal(await cards.count(),1)
  await noWebsite(page)
})

test('Marketplace debounces searches, loads asset images and filters off-sale items', async t => {
  const page = await launch(t,{replies:{
    marketplace:({query}) => query ? [
      {id:'1001',name:'Wizard hood',creator:'Studio',price:55,kind:'Hat'},
      {id:'1002',name:'Wizard glasses',creator:'Studio',price:null,kind:'Face accessory'},
    ] : [{id:'1003',name:'Canvas cap',creator:'Roblox',price:0,kind:'Hat'}],
    item_images:({ids}) => ids.map(id => ({id,image:'/elixir.png'})),
  }})
  await tab(page,'Friends').click()
  const panel = page.getByRole('dialog',{name:'Friends',exact:true})
  await button(panel,'Marketplace').click()
  await button(panel,'Canvas cap').getByText('Free',{exact:true}).waitFor()
  const search = panel.getByPlaceholder('Search Marketplace')
  await search.fill('wiz')
  await search.fill('wizard')
  const hood = button(panel,'Wizard hood')
  await hood.getByText('55 Robux',{exact:true}).waitFor()
  assert.deepEqual((await requests(page,'marketplace')).map(r => r.query).filter(Boolean),['wizard'])
  await hood.locator('img').waitFor()
  assert.ok((await requests(page,'item_images')).some(r => r.ids.includes('1001')))
  const sale = panel.getByRole('checkbox',{name:'For sale only',exact:true})
  const retired = button(panel,'Wizard glasses')
  assert.equal(await sale.isChecked(),false)
  await retired.waitFor()
  await sale.click()
  await retired.waitFor({state:'hidden'})
  assert.ok(await hood.isVisible())
  await hood.click()
  const item = page.getByRole('dialog',{name:'Wizard hood',exact:true})
  await item.getByText('ID 1001',{exact:true}).waitFor()
  await button(item,'Close item').click()
  await noWebsite(page)
})

test('Avatar and Communities show public details inside Friends', async t => {
  const page = await launch(t,{replies:{
    avatar:{image:'/elixir.png',items:[{id:'701',name:'Blue scarf',kind:'Neck accessory'}]},
    item_images:[{id:'701',image:'/elixir.png'}],
    communities:[{id:'801',name:'Forest Club',role:'Member',description:'Meet at the trailhead.'}],
    community_images:[{id:'801',image:'/elixir.png'}],
  }})
  await tab(page,'Friends').click()
  const panel = page.getByRole('dialog',{name:'Friends',exact:true})
  await button(panel,'Avatar').click()
  const search = panel.getByPlaceholder('Username or user ID')
  await search.fill('Roblox')
  await search.press('Enter')
  await panel.getByAltText('Roblox avatar').waitFor()
  await button(panel,'Blue scarf').locator('img').waitFor()
  assert.equal((await requests(page,'avatar')).at(-1).user,'Roblox')
  await button(panel,'Communities').click()
  const group = panel.getByRole('button',{name:/Forest Club/})
  await group.locator('img').waitFor()
  assert.equal((await requests(page,'communities')).at(-1).user,'Roblox')
  assert.deepEqual((await requests(page,'community_images')).at(-1).ids,['801'])
  await group.click()
  await panel.getByText('Meet at the trailhead.',{exact:true}).waitFor()
  await noWebsite(page)
})

test('Find people looks up a public username and saves only the pinned profile ID', async t => {
  const person = {id:'1',name:'Roblox',displayName:'Roblox',verified:true,created:'2006-02-27',description:''}
  const page = await launch(t, {state:{person}, replies:{
    friends:({user}, state) => user === state.person.name ? state.person : null,
    profiles:({ids}, state) => ids.includes(state.person.id) ? [state.person] : [],
    avatars:({ids}) => ids.map(id => ({id,image:'/elixir.png'})),
    profile_games:[],
  }})
  await tab(page, 'Friends').click()
  const panel = page.getByRole('dialog', {name:'Friends', exact:true})
  await button(panel, 'Find people').click()
  const field = panel.getByPlaceholder('Username or user ID')
  await field.fill('Roblox')
  await field.press('Enter')
  await panel.getByText('@Roblox', {exact:true}).waitFor()
  assert.deepEqual((await requests(page, 'friends')).map(r => r.user), ['Roblox'])
  assert.deepEqual(await requests(page, 'profiles'), [])
  await button(panel, 'Pin profile').click()
  await button(panel, 'Unpin profile').waitFor()
  await page.waitForFunction(() => window.requests.some(r => r.command === 'profiles'))
  assert.deepEqual((await requests(page, 'save_layout')).at(-1).layout.pins, ['1'])
  assert.deepEqual((await requests(page, 'profiles')).at(-1).ids, ['1'])
  assert.ok((await requests(page, 'avatars')).some(r => r.ids.includes('1')))
  await noWebsite(page)
  await button(panel, 'Back to Home').click()
  await page.getByRole('heading', {name:'Pinned profiles'}).waitFor()
  await page.getByTitle('@Roblox', {exact:true}).waitFor()
})

test('Charts switches from all categories to only the selected chart', async t => {
  const games = {
    'top-playing-now': {title:'River race', place:'101', universe:'201'},
    'top-trending': {title:'Beacon run', place:'102', universe:'202'},
    'up-and-coming': {title:'Island trails', place:'103', universe:'203'},
  }
  const page = await launch(t, {state:{games}, replies:{
    chart_categories:[{id:'top-trending',name:'Top Trending'}, {id:'up-and-coming',name:'Up-and-Coming'}],
    catalog:({category}, state) => [{...state.games[category],creator:'Studio',playing:100,rating:90}],
  }})
  await tab(page, 'Charts').click()
  const panel = page.getByRole('dialog', {name:'Charts', exact:true})
  for (const game of Object.values(games)) await button(panel, game.title).waitFor()
  const choices = panel.getByRole('combobox', {name:'Chart category'})
  await choices.click()
  await page.getByRole('option', {name:'Top Trending',exact:true}).click()
  await panel.getByRole('heading', {name:'Top Trending',exact:true}).waitFor()
  await button(panel, 'Beacon run').waitFor()
  assert.equal(await choices.getAttribute('title'), 'Top Trending')
  assert.ok((await requests(page, 'catalog')).some(r => r.category === 'top-trending' && r.query === ''))
  assert.ok(await button(panel, 'River race').isHidden())
  assert.ok(await button(panel, 'Island trails').isHidden())
})
