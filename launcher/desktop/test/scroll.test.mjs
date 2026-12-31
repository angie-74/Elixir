import test from 'node:test'
import assert from 'node:assert/strict'
import {launchFlagEditor} from './helper.mjs'

test('Fast Flags scrolls smoothly in both directions without a visible scrollbar',async t=>{
  const page=await launchFlagEditor(t)
  const selector='.cfg-body'
  const body = page.locator(selector)
  await body.waitFor()
  const result = await body.evaluate(async node => {
    const top = node.scrollTop
    const travel = Math.min(node.scrollHeight - node.clientHeight - top,120)
    const event = new WheelEvent('wheel',{bubbles:true,cancelable:true,deltaY:travel})
    node.dispatchEvent(event)
    const first = await new Promise(resolve => requestAnimationFrame(() => resolve(node.scrollTop)))
    return {first,top,travel, intercepted:event.defaultPrevented, scrollbar:getComputedStyle(node).scrollbarWidth}
  })
  assert.equal(result.scrollbar,'none')
  assert.ok(result.intercepted && result.first > result.top && result.first < result.top + result.travel, JSON.stringify(result))
  await page.waitForFunction(({selector,end}) => Math.abs(document.querySelector(selector).scrollTop - end) <= 1,
    {selector,end:result.top+result.travel})
  await body.evaluate(node => node.dispatchEvent(new WheelEvent('wheel',{bubbles:true,cancelable:true,deltaY:-120})))
  await page.waitForFunction(selector => document.querySelector(selector).scrollTop === 0,selector)
  assert.equal(await page.locator('.cfg-tabs').evaluate(n=>getComputedStyle(n).borderBottomWidth),'1px')
})
