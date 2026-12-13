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
