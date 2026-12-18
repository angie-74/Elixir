import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

test('launcher animations, menu portals and scrolling stay enabled with Windows motion off', async t=>{
  const page = await launch(t,{width:840,height:560,state:{activity:Array.from({length:20},(_,i)=>({place:String(i+1),universe:String(i+1),title:'Game '+i}))}})
  const click = name=>page.getByRole('navigation',{name:'Main'}).getByText(name,{exact:true}).click()
  await click('Library')
  assert.equal(await page.locator('.library-list .game-row').first().evaluate(n=>getComputedStyle(n).animationName),'row-in')
  assert.equal(await page.locator('.library-list .game-row').last().evaluate(n=>getComputedStyle(n).animationName),'none')
  await page.emulateMedia({reducedMotion:'reduce'})
  const wheel=()=>page.locator('.panel-body').evaluate(n=>{const e=new WheelEvent('wheel',{bubbles:true,cancelable:true,deltaY:120});n.dispatchEvent(e);return e.defaultPrevented})
  assert.equal(await wheel(),true)
  assert.notEqual(await page.locator('.tab-panel').evaluate(n=>getComputedStyle(n).animationName),'none')
  await click('Settings')
  await page.getByRole('combobox',{name:'Renderer'}).click()
  assert.notEqual(await page.getByRole('listbox').evaluate(n=>getComputedStyle(n).animationName),'none')
  await page.keyboard.press('Escape')
  await page.emulateMedia({reducedMotion:'no-preference'})
  await click('Library')
  assert.equal(await wheel(),true)
})
