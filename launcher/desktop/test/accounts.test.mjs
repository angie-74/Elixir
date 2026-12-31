import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

const primary = {id:'101',username:'user_one',displayName:'One',status:'open'}
const other = {id:'202',username:'user_two',displayName:'Two',status:'saved'}
const game = {title:'River race',creator:'Racing Club',place:'9007199254740999',universe:'201',
  description:'Race down the river.',playing:false,day:'Today',duration:'4 min',rejoin:true}
const menu = page => page.getByRole('dialog',{name:'Roblox profiles'})
const profile = page => page.getByRole('button',{name:'Roblox profiles'})
const button = (root,name) => root.getByRole('button',{name,exact:true})
const row = (page,person) => menu(page).getByRole('button').filter({hasText:'@'+person.username})
const actions = page => page.evaluate(()=>window.requests.filter(r =>
  r.action && !['attach','accounts','state','activity'].includes(r.action)))
const selection = id => ({action:'select-profile',id})

function withProfiles(t, {state={},replies={},...rest}={}) {
  return launch(t,{
    ...rest,
    state:{activeProfile:primary,accounts:[primary,other],...state},
    replies:{
      accounts:(_,s)=>({accounts:s.accounts,activeProfile:s.activeProfile,signedInId:s.signedInId,profileChoice:s.profileChoice}),
      'select-profile':({id},s)=>{s.profileChoice=id;return {id}},
      ...replies,
    },
  })
}

async function select(page,person) {
  await profile(page).click()
  await row(page,person).click()
  await menu(page).waitFor({state:'hidden'})
  assert.equal(await profile(page).getAttribute('title'),'@'+person.username)
}

test('signing in opens a fresh client without launching a saved account',async t=>{
  const page=await withProfiles(t,{state:{running:true,signedInId:primary.id}})
  await profile(page).click()
  await button(menu(page),'Sign in with another account').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='add-account'))
  assert.deepEqual(await actions(page),[{action:'add-account'}])
  assert.equal(await menu(page).isVisible(),false)
})

test('first sign-in is explicit and never asks for a password in Elixir',async t=>{
  const page=await launch(t)
  await profile(page).click()
  assert.equal(await menu(page).locator('input').count(),0)
  await button(menu(page),'Sign in with Roblox').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='add-account'))
  assert.deepEqual(await actions(page),[{action:'add-account'}])
})

test('switching profiles twice changes the native selection without launching',async t=>{
  const page=await withProfiles(t)
  await select(page,other)
  await select(page,primary)
  assert.deepEqual(await actions(page),[selection(other.id),selection(primary.id)])
})

test('a sign-in becomes visible on focus and Open Roblox launches directly',async t=>{
  const page=await withProfiles(t,{state:{accounts:[],activeProfile:null}})
  await profile(page).getByText('Profiles',{exact:true}).waitFor()
  await page.evaluate(person=>{
    window.state.accounts=[person]
    window.state.signedInId=person.id
    window.dispatchEvent(new Event('focus'))
  },{...primary,status:'saved'})
  await profile(page).getByText('One').waitFor()
  await profile(page).click()
  await menu(page).getByText('Signed in').waitFor()
  assert.equal(await row(page,primary).getAttribute('aria-pressed'),'true')
  await button(menu(page),'Open Roblox').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await actions(page),[{action:'play'}])
  assert.equal(await page.locator('dialog[open]').count(),0)
})

test('the menu has only Roblox accounts, keeps active status and hides redundant labels',async t=>{
  const page=await withProfiles(t,{state:{config:{}}})
  await profile(page).click()
  assert.equal(await row(page,primary).getAttribute('aria-pressed'),'true')
  assert.equal(await menu(page).getByText('Local profile',{exact:true}).count(),0)
  assert.equal(await menu(page).getByText('Saved',{exact:true}).count(),0)
  await row(page,primary).getByText('Open',{exact:true}).waitFor()
  await row(page,other).getByText('@user_two').waitFor()
  await button(menu(page),'Install Roblox').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await actions(page),[{action:'play'}])
  assert.equal(await page.locator('dialog[open]').count(),0)
  await select(page,primary)
  assert.deepEqual(await actions(page),[{action:'play'},selection(primary.id)])
})

test('multiple open accounts without a signed-in preference require an explicit choice',async t=>{
  const page=await withProfiles(t,{state:{activeProfile:null,running:true,accounts:[primary,{...other,status:'in-game'}]}})
  await profile(page).getByText('Choose profile',{exact:true}).waitFor()
  await profile(page).click()
  assert.equal(await menu(page).getByText('Follow active account',{exact:true}).count(),0)
  assert.equal(await menu(page).locator('[aria-pressed=true]').count(),0)
  await row(page,other).click()
  await profile(page).getByText('Two').waitFor()
  await profile(page).click()
  assert.equal(await row(page,other).getAttribute('aria-pressed'),'true')
  await button(menu(page),'Refresh profiles').click()
  await page.keyboard.press('Escape')
  await profile(page).getByText('Two').waitFor()
  assert.deepEqual(await actions(page),[selection(other.id)])
})

test('an unavailable launch opens only the profile menu and waits for a selection',async t=>{
  const page=await withProfiles(t,{state:{activeProfile:null,activity:[game]},replies:{
    replay:(_,state)=>({...state,profilesRequested:true}),
  }})
  await button(page,game.title).click()
  await button(page,'Play').click()
  await menu(page).waitFor()
  assert.equal(await page.locator('dialog[open]').count(),1)
  assert.equal(await menu(page).locator('[aria-pressed=true]').count(),0)
  await row(page,other).click()
  await menu(page).waitFor({state:'hidden'})
  assert.deepEqual(await actions(page),[{action:'replay',place:game.place},selection(other.id)])
})

test('a selection must be acknowledged before it becomes the launch profile',async t=>{
  const page=await withProfiles(t,{replies:{
    'select-profile':({id})=>new Promise(resolve=>{window.acknowledge=()=>resolve({id})}),
  }})
  await profile(page).click()
  await row(page,other).click()
  await page.waitForFunction(()=>typeof window.acknowledge==='function')
  assert.ok(await menu(page).isVisible())
  assert.ok(await button(menu(page),'Open Roblox').isDisabled())
  assert.deepEqual(await actions(page),[selection(other.id)])
  await page.evaluate(()=>window.acknowledge())
  await menu(page).waitFor({state:'hidden'})
  await profile(page).getByText('Two').waitFor()
  await profile(page).click()
  await button(menu(page),'Open Roblox').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await actions(page),[selection(other.id),{action:'play'}])
})

test('a rejected selection leaves the menu open and the current profile unchanged',async t=>{
  const page=await withProfiles(t,{replies:{'select-profile':{error:'That profile is unavailable.'}}})
  await profile(page).click()
  await row(page,other).click()
  await menu(page).getByText('That profile is unavailable.',{exact:true}).waitFor()
  assert.ok(await menu(page).isVisible())
  await page.keyboard.press('Escape')
  await profile(page).getByText('One').waitFor()
  assert.deepEqual(await actions(page),[selection(other.id)])
})

test('removing a chosen profile cannot silently switch to the active account',async t=>{
  const page=await withProfiles(t)
  await select(page,other)
  await profile(page).click()
  await page.evaluate(person=>{window.state.accounts=[person]}, {...primary,username:'refreshed_one'})
  await button(menu(page),'Refresh profiles').click()
  await menu(page).getByText('@refreshed_one').waitFor()
  await menu(page).getByRole('alert').waitFor()
  assert.ok(await button(menu(page),'Open Roblox').isDisabled())
  assert.equal(await row(page,{username:'refreshed_one'}).getAttribute('aria-pressed'),'false')
  assert.deepEqual(await actions(page),[selection(other.id)])
  await page.keyboard.press('Escape')
  await menu(page).waitFor({state:'hidden'})
  assert.notEqual((await profile(page).innerText()).trim(),'One')
  await profile(page).click()
  await row(page,{username:'refreshed_one'}).click()
  await profile(page).getByText('One').waitFor()
  assert.deepEqual(await actions(page),[selection(other.id),selection(primary.id)])
})

test('an existing native choice stays selected when the signed-in account differs',async t=>{
  const page=await withProfiles(t,{state:{signedInId:primary.id,profileChoice:other.id}})
  await profile(page).getByText('Two').waitFor()
  await profile(page).click()
  assert.equal(await row(page,other).getAttribute('aria-pressed'),'true')
  assert.equal(await row(page,primary).getAttribute('aria-pressed'),'false')
  await button(menu(page),'Open Roblox').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play'))
  assert.deepEqual(await actions(page),[{action:'play'}])
})

test('a long list scrolls inside the profile menu and retains the selected ID',async t=>{
  const accounts=Array.from({length:22},(_,i)=>({
    id:String(100+i),username:'player_'+(i+1),displayName:'Player '+(i+1),status:'saved'
  }))
  const page=await withProfiles(t,{width:840,height:560,state:{accounts,activeProfile:null}})
  await profile(page).click()
  const list=menu(page).locator('.profile-rows')
  await row(page,accounts.at(-1)).waitFor({state:'attached'})
  assert.ok(await list.evaluate(el=>el.scrollHeight>el.clientHeight))
  await list.hover()
  await page.mouse.wheel(0,1000)
  await page.waitForFunction(()=>document.querySelector('.profile-rows').scrollTop>0)
  await row(page,accounts.at(-1)).click()
  await menu(page).waitFor({state:'hidden'})
  assert.equal(await profile(page).getAttribute('title'),'@player_22')
  await profile(page).click()
  assert.equal(await row(page,accounts.at(-1)).getAttribute('aria-pressed'),'true')
  assert.ok(await list.evaluate(el=>el.scrollTop>0))
  assert.deepEqual(await actions(page),[selection(accounts.at(-1).id)])
})

test('one profile choice applies to direct opens, replay and rejoin',async t=>{
  const page=await withProfiles(t,{width:840,height:560,state:{running:true,activity:[game]}})
  await select(page,other)
  await button(page,game.title).click()
  await button(page,'Play').click()
  await button(page,'Open Roblox').click()
  await button(page,'Rejoin server').click()
  assert.deepEqual(await actions(page),[
    selection(other.id),
    {action:'replay',place:game.place},
    {action:'play'},
    {action:'replay',place:game.place,sameServer:true},
  ])
  assert.equal(await page.locator('dialog[open]').count(),0)
})

test('oversized profile photos stay circular and fit the toolbar and dropdown at both widths',async t=>{
  const page=await withProfiles(t,{layout:{animations:false},replies:{
    avatars:[{id:primary.id,image:'/elixir.png'},{id:other.id,image:'/elixir.png#other'}],
  }})
  const pill=page.locator('.profile.pill')
  async function check(photo,size,src) {
    await photo.waitFor({state:'visible'})
    await photo.evaluate(img=>img.decode())
    assert.equal(await photo.getAttribute('src'),src)
    const metrics=await photo.evaluate(img=>{
      const holder=img.parentElement
      const box=img.getBoundingClientRect()
      const frame=holder.getBoundingClientRect()
      const outer=holder.closest('button').getBoundingClientRect()
      const round=node=>{
        const radius=getComputedStyle(node).borderRadius
        return parseFloat(radius)>=(radius.endsWith('%') ? 50 : frame.width/2)
      }
      return {
        oversized:img.naturalWidth>frame.width && img.naturalHeight>frame.height,
        size:[box.width,box.height,frame.width,frame.height],
        aligned:box.x===frame.x && box.y===frame.y,
        inside:box.left>=outer.left && box.top>=outer.top && box.right<=outer.right && box.bottom<=outer.bottom,
        circular:round(img) || (round(holder) && ['hidden','clip'].includes(getComputedStyle(holder).overflow)),
      }
    })
    assert.deepEqual(metrics,{oversized:true,size:[size,size,size,size],aligned:true,inside:true,circular:true})
  }
  for (const [width,current,next] of [[1200,primary,other],[840,other,primary]]) {
    await page.setViewportSize({width,height:650})
    await page.mouse.move(1,1)
    const image=person=>person===primary ? '/elixir.png' : '/elixir.png#other'
    await check(pill.locator('img'),26,image(current))
    if (width===1200) {
      const name=await pill.locator('b').boundingBox()
      const photo=await pill.locator('img').boundingBox()
      assert.ok(name && name.x>=photo.x+photo.width)
    }
    await profile(page).click()
    await check(row(page,next).locator('.profile-picture img'),36,image(next))
    await row(page,next).click()
    await menu(page).waitFor({state:'hidden'})
    await check(pill.locator('img'),26,image(next))
  }
})

test('profile headshots and selection use exact IDs even beyond JavaScript integer precision',async t=>{
  const first={...primary,id:'9007199254740992'}
  const saved={...other,id:'9007199254740993'}
  const noPhoto={id:'303',displayName:'No photo',username:'unpictured',status:'saved'}
  const page=await withProfiles(t,{state:{activeProfile:first,accounts:[first,saved,noPhoto]},replies:{
    avatars:[{id:saved.id,image:'/elixir.png#saved'},{id:first.id,image:'/elixir.png'}],
  }})
  await profile(page).click()
  for (const [person,src] of [[first,'/elixir.png'],[saved,'/elixir.png#saved']]) {
    const photo=row(page,person).locator('img')
    await photo.waitFor()
    assert.equal(await photo.getAttribute('src'),src)
    await photo.evaluate(img=>img.decode())
  }
  assert.equal(await row(page,noPhoto).locator('img').count(),0)
  assert.ok(await row(page,noPhoto).isEnabled())
  await row(page,saved).click()
  await profile(page).getByText('Two').waitFor()
  await profile(page).click()
  assert.equal(await button(menu(page),'View profile').count(),0)
  assert.equal(await row(page,saved).getAttribute('aria-pressed'),'true')
  assert.deepEqual(await actions(page),[selection(saved.id)])
})

test('a leave prompt still allows cancel and confirm without changing the selected profile',async t=>{
  const page=await withProfiles(t,{state:{running:true,activity:[game],serial:40},replies:{
    replay:(_,state)=>({...state,prompt:{serial:++state.serial,title:'Leave this game?',body:'Join the new game instead?',
      actions:[{label:'Leave and join'},{label:'Cancel',cancel:true}]}}),
  }})
  await select(page,other)
  const prompt=page.getByRole('dialog',{name:'Leave this game?'})
  await button(page,game.title).click()
  await button(page,'Play').click()
  await button(prompt,'Cancel').click()
  await prompt.waitFor({state:'hidden'})
  await button(page,'Play').click()
  await button(prompt,'Leave and join').click()
  await page.waitForFunction(()=>window.requests.filter(r=>r.action==='prompt').length===2)
  assert.deepEqual(await actions(page),[
    selection(other.id),
    {action:'replay',place:game.place},{action:'prompt',serial:41,index:1},
    {action:'replay',place:game.place},{action:'prompt',serial:42,index:0},
  ])
  await profile(page).getByText('Two').waitFor()
})

test('install and play preserves the selected history place',async t=>{
  const page=await withProfiles(t,{state:{config:{},activity:[game]}})
  await select(page,other)
  await button(page,game.title).click()
  await button(page,'Install & play').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='play-place'))
  assert.deepEqual(await actions(page),[selection(other.id),{action:'play-place',place:game.place}])
})
