import assert from 'node:assert/strict'
import test from 'node:test'
import {launch} from './helper.mjs'

test('launch progress sweeps while the start time is unknown and respects Cancel',async t=>{
  const page = await launch(t,{state:{busy:true,status:'Starting Roblox…',progress:-1,canCancelLaunch:true},
    replies:{'launch-cancel':(_,state)=>Object.assign(state,{busy:false,status:'',canCancelLaunch:false})}})
  const meter = page.getByRole('progressbar',{name:'Starting Roblox…'})
  await meter.waitFor()
  assert.equal(await meter.getAttribute('aria-valuenow'),null)
  assert.equal(await meter.evaluate(el=>getComputedStyle(el).height),'4px')
  assert.equal(await meter.locator('.sweep').evaluate(el=>getComputedStyle(el).animationName),'launch-sweep')
  await page.getByRole('button',{name:'Cancel',exact:true}).click()
  await meter.waitFor({state:'hidden'})
  assert.equal(await page.evaluate(()=>window.requests.filter(r=>r.action==='launch-cancel').length),1)
})

test('real progress uses one percentage and no animated sweep',async t=>{
  const page = await launch(t,{state:{busy:true,status:'Downloading Roblox… 63%',progress:63}})
  const meter=page.getByRole('progressbar')
  await meter.waitFor()
  assert.equal(await meter.getAttribute('aria-valuenow'),'63')
  assert.equal(await meter.locator('.sweep').count(),0)
  assert.equal(await page.locator('.progress-title').innerText(),'Downloading Roblox… 63%')
  assert.equal(await page.getByRole('button',{name:'Cancel',exact:true}).count(),0)
})
