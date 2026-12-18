import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

const first={id:'101',username:'sky_one',displayName:'Sky',status:'open'}
const second={id:'202',username:'sea_two',displayName:'Sea',status:'saved'}
const button=(root,name)=>root.getByRole('button',{name,exact:true})
const calls=(page,command)=>page.evaluate(key=>window.requests.filter(r=>r.command===key),command)
const grid=page=>page.getByRole('region',{name:'Roblox connections'})

async function connections(t,replies={},clock=false,layout) {
  const page=await launch(t,{
    layout,state:{activeProfile:first},replies:{
      accounts:{activeProfile:first,accounts:[first,second]},
      'select-profile':({id})=>({id}),
      profiles:({ids})=>ids.map(id=>({id,name:'player_'+id,displayName:'Player '+id})),
      ...replies,
    },
  })
  if (clock) await page.clock.install()
  await button(page,'Friends').click()
  await grid(page).waitFor()
  return page
}

test('no account asks for a Roblox profile without invoking sync',async t=>{
  const page=await launch(t)
  await button(page,'Friends').click()
  await button(page,'Choose a Roblox account').waitFor()
  assert.equal(await button(page,'Sync connections').count(),0)
  assert.deepEqual(await calls(page,'connections'),[])
  assert.deepEqual(await calls(page,'sync_connections'),[])
})

test('automatic sync searches every batch and requests only visible headshots',async t=>{
  const ids=Array.from({length:84},(_,i)=>String(1000+i))
  const page=await connections(t,{
    sync_connections:[...ids,ids[0]],
    profiles:({ids})=>ids.filter(id=>id!=='1002').reverse().map(id=>({id,name:'player_'+id,displayName:'Player '+id})),
  })
  assert.equal(await button(page,'Sync connections').count(),0)
  assert.deepEqual(await calls(page,'connections'),[{command:'connections',user:first.id}])
  assert.equal(await button(page,'Sign in on Roblox').count(),0)
  await grid(page).getByText('@player_1000').waitFor()
  await page.locator('.synced-connections[aria-busy=false]').waitFor()
  assert.deepEqual(await calls(page,'sync_connections'),[{command:'sync_connections',user:first.id,interactive:false}])
  const batches=await calls(page,'profiles')
  assert.deepEqual(batches.map(r=>r.ids.length),[40,40,4])
  assert.deepEqual(batches.flatMap(r=>r.ids),ids)
  assert.equal(await grid(page).locator('.connection-card').count(),12)
  await grid(page).getByText('ID 1002').waitFor()
  const photos=new Set((await calls(page,'avatars')).flatMap(r=>r.ids).filter(id=>ids.includes(id)))
  assert.ok(photos.size>0 && photos.size<=12)
  await button(page,'Next connections').click()
  await grid(page).getByText('@player_1012').waitFor()
  await page.getByPlaceholder('Search connections and pins').fill('@player_1083')
  await grid(page).getByText('@player_1083').click()
  await page.waitForFunction(()=>window.requests.some(r=>r.command==='friends' && r.user==='1083'))
  assert.deepEqual(await calls(page,'save_layout'),[])
})

test('sync failure keeps the cached list and pins separate',async t=>{
  const page=await connections(t,{
    connections:['901'],
    sync_connections:async()=>{throw 'Sign in to the selected Roblox account.'},
  },false,{animations:true,news:true,profilePins:{'101':['902']}})
  await grid(page).getByText('@player_901').waitFor()
  assert.equal(await button(page,'Import').count(),0)
  assert.equal(await page.locator('#profile-ids').count(),0)
  await page.getByText('Pinned on this PC').waitFor()
  await page.getByText('@player_902').waitFor()
  await grid(page).getByRole('alert').waitFor()
  assert.equal(await grid(page).getByRole('alert').innerText(),'Sign in to the selected Roblox account.')
  assert.equal(await grid(page).locator('.connection-card').count(),1)
  assert.equal(await grid(page).getByText('@player_902').count(),0)
  assert.ok(await grid(page).getByText('@player_901').isVisible())
  assert.deepEqual(await calls(page,'save_layout'),[])
})

test('a late sync cannot replace a different account’s connections',async t=>{
  const page=await connections(t,{
    connections:({user})=>user==='101' ? ['301'] : ['302'],
    sync_connections:({user})=>user==='101' ? new Promise(resolve=>{window.finishSync=()=>resolve(['999'])}) : ['302'],
  })
  await grid(page).getByText('@player_301').waitFor()
  await page.waitForFunction(()=>typeof window.finishSync==='function')
  assert.equal(await grid(page).getAttribute('aria-busy'),'true')
  await button(page,'Switch profile').click()
  await page.getByRole('dialog',{name:'Roblox profiles'}).getByText('@sea_two').click()
  await grid(page).getByText('@player_302').waitFor()
  await page.evaluate(()=>{
    window.finishSync()
    return new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)))
  })
  assert.deepEqual((await calls(page,'connections')).map(r=>r.user),[first.id,second.id])
  assert.equal(await grid(page).getByText('@player_301').count(),0)
  assert.equal(await grid(page).getByText('@player_999').count(),0)
  assert.ok(await grid(page).getByText('@player_302').isVisible())
})

test('sign-in is offered only after a silent check returns null and preserves the cache',async t=>{
  const page=await connections(t,{
    connections:['501'],
    sync_connections:({interactive})=>interactive ? ['501','502'] : null,
  })
  await grid(page).getByText('@player_501').waitFor()
  const login=button(page,'Sign in on Roblox')
  await login.waitFor()
  assert.equal(await button(page,'Sync connections').count(),0)
  assert.deepEqual(await calls(page,'sync_connections'),[{command:'sync_connections',user:'101',interactive:false}])
  await login.click()
  await grid(page).getByText('@player_502').waitFor()
  assert.ok(await login.isHidden())
  assert.deepEqual((await calls(page,'sync_connections')).at(-1),{command:'sync_connections',user:'101',interactive:true})
  assert.deepEqual((await calls(page,'profiles')).map(r=>r.ids),[['501'],['502']])
})

test('visible refreshes run once every three minutes and stale hidden lists resume on focus',async t=>{
  const page=await connections(t,{connections:['401'],sync_connections:['401']},true)
  await grid(page).getByText('@player_401').waitFor()
  await page.locator('.synced-connections[aria-busy=false]').waitFor()
  const count=()=>calls(page,'sync_connections').then(rows=>rows.length)
  assert.equal(await count(),1)
  await page.clock.fastForward(180100)
  await page.waitForFunction(()=>window.requests.filter(r=>r.command==='sync_connections').length===2)
  await page.evaluate(()=>Object.defineProperty(document,'hidden',{configurable:true,value:true}))
  await page.clock.fastForward(180100)
  assert.equal(await count(),2)
  await page.evaluate(()=>{
    delete document.hidden
    window.dispatchEvent(new Event('focus'))
    window.dispatchEvent(new Event('focus'))
  })
  await page.waitForFunction(()=>window.requests.filter(r=>r.command==='sync_connections').length===3)
  assert.equal((await calls(page,'profiles')).length,1)
  assert.ok((await calls(page,'sync_connections')).every(req=>req.interactive===false))
  await button(page,'Home').click()
  await page.clock.fastForward(180100)
  assert.equal(await count(),3)
})
