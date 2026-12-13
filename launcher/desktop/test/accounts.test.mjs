import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

const primary = {id:'101',username:'user_one',displayName:'One',status:'open'}
const other = {id:'202',username:'user_two',displayName:'Two',status:'saved'}
const menu = page => page.getByRole('dialog',{name:'Roblox profiles'})
const profile = page => page.getByRole('button',{name:'Roblox profiles'})
const button = (root,name) => root.getByRole('button',{name,exact:true})

test('sign-in requests a fresh Roblox window without selecting a saved account',async t=>{
  const page=await launch(t,{state:{activeProfile:primary,running:true},
    replies:{accounts:{accounts:[primary],activeProfile:primary,signedInId:primary.id}}})
  await profile(page).click()
  await button(menu(page),'Sign in with another account').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='add-account'))
  assert.deepEqual(await page.evaluate(()=>window.requests.filter(r=>['play','account-picker','add-account'].includes(r.action))),[{action:'add-account'}])
  assert.equal(await menu(page).isVisible(),false)
})

test('first sign-in is explicit and never asks for a password in Elixir',async t=>{
  const page=await launch(t)
  await profile(page).click()
  assert.equal(await menu(page).locator('input').count(),0)
  await button(menu(page),'Sign in with Roblox').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.action==='add-account'))
})

test('follows the active identity, accepts a manual view and keeps profile pins separate',async t => {
  const page = await launch(t,{
    state:{activeProfile:primary,accounts:[primary,other]},
    replies:{
      accounts:(_,s)=>({accounts:s.accounts,activeProfile:s.activeProfile}),
      friends:({user})=>({id:user,name:'public_'+user,displayName:'Visitor',count:24}),
      profiles:({ids})=>ids.map(id=>({id,name:'public_'+id,displayName:'Visitor'})),
    }
  })
  await profile(page).getByText('One').waitFor()
  await button(page,'Friends').click()
  await page.getByText('24 connections on Roblox').waitFor()
  await button(page,'Import').click()
  await page.locator('#profile-ids').fill('300')
  await button(page,'Pin profiles').click()
  await page.locator('.connection-card').waitFor()
  assert.deepEqual(await page.evaluate(()=>window.requests.find(r=>r.command==='save_layout').layout.profilePins),{'101':['300']})
  await button(page,'Switch profile').click()
  await menu(page).getByText('@user_two').click()
  await profile(page).getByText('Two').waitFor()
  await page.getByText('No pinned profiles yet').waitFor()
  assert.equal(await page.locator('.connection-card').count(),0)
  await profile(page).click()
  await menu(page).getByText('Follow active account').click()
  await profile(page).getByText('One').waitFor()
  await page.locator('.connection-card').waitFor()
  assert.deepEqual(await page.evaluate(()=>window.requests.filter(r=>['play','replay','account-picker'].includes(r.action))),[])
})

test('a sign-in becomes visible on focus and the normal play prompt can be cancelled',async t=>{
  const page=await launch(t,{
    state:{accounts:[]},
    replies:{
      accounts:(_,s)=>({accounts:s.accounts,signedInId:s.signedInId}),
      'account-picker':(_,s)=>({...s,prompt:{serial:44,title:'Choose an account',actions:[{label:'One'},{label:'Add account'},{label:'Cancel',cancel:true}]}}),
    }
  })
  await profile(page).getByText('Profiles',{exact:true}).waitFor()
  await page.evaluate(person=>{
    window.state.accounts=[person]
    window.state.signedInId=person.id
    window.dispatchEvent(new Event('focus'))
  },{...primary,status:'saved'})
  await profile(page).getByText('One').waitFor()
  await profile(page).click()
  await menu(page).getByText('Signed in').waitFor()
  await button(menu(page),'Choose account to play').click()
  const prompt=page.getByRole('dialog',{name:'Choose an account'})
  await button(prompt,'Add account').waitFor()
  await button(prompt,'Cancel').click()
  assert.deepEqual(await page.evaluate(()=>window.requests.filter(r=>r.action==='prompt')),[{action:'prompt',serial:44,index:2}])
  assert.equal(await page.evaluate(()=>window.requests.some(r=>r.action==='play')),false)
})

test('a running client allows another window without changing the social profile',async t=>{
  const page=await launch(t,{
    state:{activeProfile:primary,running:true,serial:40},
    replies:{
      accounts:{accounts:[primary,other],activeProfile:primary,signedInId:primary.id},
      'account-picker':(_,s)=>({...s,prompt:{serial:++s.serial,title:'Choose an account',actions:[
        {label:'One · Already open'},{label:'Two · New window'},{label:'Add account'},{label:'Cancel',cancel:true}]}})
    }
  })
  await profile(page).click()
  await menu(page).getByText('@user_two').click()
  await profile(page).getByText('Two').waitFor()
  await profile(page).click()
  await button(menu(page),'Choose account to play').click()
  const picker=page.getByRole('dialog',{name:'Choose an account'})
  await button(picker,'Two · New window').waitFor()
  await page.keyboard.press('Escape')
  await profile(page).getByText('Two').waitFor()
  await button(page,'New Roblox window').click()
  await button(page,'Friends').click()
  await button(page,'New window').click()
  await button(picker,'Two · New window').click()
  const calls=await page.evaluate(()=>window.requests.filter(r=>['play','account-picker','prompt','add-account'].includes(r.action)))
  assert.deepEqual(calls,[{action:'account-picker'},{action:'prompt',serial:41,index:3},{action:'play'},
    {action:'account-picker'},{action:'prompt',serial:42,index:1}])
})

test('a long account picker scrolls independently and preserves the native choice index',async t=>{
  const actions=Array.from({length:22},(_,i)=>({label:'Player '+(i+1)+' · New window'}))
  actions.splice(1,0,{label:'Cancel',cancel:true})
  const page=await launch(t,{width:840,height:560,state:{running:true,actions},
    replies:{play:(_,s)=>({...s,prompt:{serial:45,title:'Choose an account',body:'Select a Roblox window.',actions:s.actions}})}})
  await button(page,'New Roblox window').click()
  const picker=page.getByRole('dialog',{name:'Choose an account'})
  const list=picker.locator('.question-list')
  await list.waitFor()
  assert.ok(await list.evaluate(el=>el.scrollHeight>el.clientHeight && el.scrollTop===0))
  const cancel=button(picker,'Cancel')
  assert.ok(await cancel.evaluate(el=>el===document.activeElement))
  await list.hover()
  await page.mouse.wheel(0,1000)
  await page.waitForFunction(()=>document.querySelector('.question-list').scrollTop>0)
  assert.ok(await cancel.evaluate(el=>el.getBoundingClientRect().bottom<=window.innerHeight))
  await button(picker,'Player 22 · New window').click()
  assert.deepEqual(await page.evaluate(()=>window.requests.filter(r=>r.action==='prompt')),[{action:'prompt',serial:45,index:22}])
})

test('running play, replay and same-server requests reach the native picker with exact place IDs',async t=>{
  const game={title:'River race',creator:'Racing Club',place:'9007199254740999',universe:'201',
    description:'Race down the river.',playing:false,day:'Today',duration:'4 min',rejoin:true}
  const chooser=(_,s)=>({...s,prompt:{serial:++s.serial,title:'Choose an account',actions:[
    {label:'Current window'},{label:'Two · New window'},{label:'Cancel',cancel:true}]}})
  const page=await launch(t,{width:840,height:560,state:{running:true,activity:[game],serial:50},
    replies:{catalog:[game],replay:chooser,'play-place':chooser,play:chooser}})
  const picker=page.getByRole('dialog',{name:'Choose an account'})
  const choose=()=>button(picker,'Two · New window').click()
  await button(page,'Play').click()
  await choose()
  await button(page,'New window').click()
  await choose()
  await button(page,'Library').click()
  await button(page,'Rejoin server').click()
  await choose()
  await button(page,'Charts').click()
  await button(page,game.title).click()
  await button(page.getByRole('dialog',{name:game.title}),'Play').click()
  await choose()
  const calls=await page.evaluate(()=>window.requests.filter(r=>['play','replay','play-place','prompt'].includes(r.action)))
  assert.deepEqual(calls,[
    {action:'replay',place:game.place},{action:'prompt',serial:51,index:1},
    {action:'play'},{action:'prompt',serial:52,index:1},
    {action:'replay',place:game.place,sameServer:true},{action:'prompt',serial:53,index:1},
    {action:'play-place',place:game.place},{action:'prompt',serial:54,index:1}
  ])
})

test('the account picker batches headshots by exact string ID and keeps unknown windows selectable',async t=>{
  const openId='9007199254740992', savedId='9007199254740993'
  const actions=[
    {label:'Current window',kind:'account',userId:openId},
    {label:'Window 2',kind:'account'},
    {label:'No photo',kind:'account',userId:'303'},
    {label:'Saved player',kind:'account',userId:savedId},
    {label:'Add account',kind:'add-account'},
    {label:'Cancel',cancel:true}
  ]
  const page=await launch(t,{width:840,height:560,state:{running:true,actions},replies:{
    play:(_,s)=>({...s,prompt:{title:'Choose an account',serial:61,actions:s.actions}}),
    avatars:[{id:savedId,image:'/newsroom.png'},{id:openId,image:'/elixir.png'}]
  }})
  await button(page,'New Roblox window').click()
  const picker=page.getByRole('dialog',{name:'Choose an account'})
  for (const [label,src] of [['Current window','/elixir.png'],['Saved player','/newsroom.png']]) {
    const photo=button(picker,label).locator('img[alt=""]')
    await photo.waitFor()
    assert.equal(await photo.getAttribute('src'),src)
    await photo.evaluate(img=>img.decode())
  }
  for (const label of ['Window 2','No photo']) {
    const row=button(picker,label)
    assert.equal(await row.locator('img').count(),0)
    assert.ok(await row.locator('svg').count()>0)
    assert.ok(await row.isEnabled())
  }
  const batches=await page.evaluate(()=>window.requests.filter(r=>r.command==='avatars').map(r=>r.ids))
  assert.equal(batches.length,1)
  assert.deepEqual(batches[0].sort(),[openId,savedId,'303'].sort())
  await button(picker,'Saved player').click()
  assert.deepEqual(await page.evaluate(()=>window.requests.filter(r=>r.action==='prompt')),
    [{action:'prompt',serial:61,index:3}])
})

test('a short account prompt uses the account list and preserves the Add account action',async t=>{
  const page=await launch(t,{replies:{
    play:(_,s)=>({...s,prompt:{title:'Choose an account',serial:62,actions:[
      {label:'Player one',kind:'account',userId:'101'},{label:'Add account',kind:'add-account'},{label:'Cancel',cancel:true}
    ]}}),
    avatars:[{id:'101',image:'/elixir.png'}]
  }})
  await button(page,'Play').click()
  const picker=page.getByRole('dialog',{name:'Choose an account'})
  const list=picker.locator('.question-list')
  await button(list,'Player one').locator('img[alt=""]').waitFor()
  assert.equal(await button(list,'Add account').locator('img').count(),0)
  await button(list,'Add account').click()
  assert.deepEqual(await page.evaluate(()=>window.requests.filter(r=>r.action==='prompt')),
    [{action:'prompt',serial:62,index:1}])
})
