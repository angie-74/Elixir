import test from 'node:test'
import assert from 'node:assert/strict'
import {launch} from './helper.mjs'

test('wheel scrolls Home and each panel in steps without a scrollbar',async t => {
  const activity = Array.from({length:18},(_,i)=>({
    place:String(i+1), universe:String(i+1), title:'Game ' + i, duration:'10 min', day:'Today', creator:'Studio'
  }))
  const stories = activity.map((game,i)=>({source:'DevForum',title:'Story '+i,url:'https://devforum.roblox.com/t/'+i}))
  const page = await launch(t,{width:840,height:560,state:{activity},stories})
  for (const [name,selector] of [['Home','.home'],['Library','.panel-body'],['News','.panel-body'],['Settings','.cfg-body']]) {
    if (name !== 'Home') await page.getByRole('navigation',{name:'Main'}).getByText(name,{exact:true}).click()
    if (name === 'Settings') await page.getByRole('button',{name:'Display',exact:true}).click()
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
    assert.ok(result.intercepted && result.first > result.top && result.first < result.top + result.travel, name + ' ' + JSON.stringify(result))
    await page.waitForFunction(({selector,end}) => Math.abs(document.querySelector(selector).scrollTop - end) <= 1,
      {selector,end:result.top+result.travel})
    await body.evaluate(node => node.dispatchEvent(new WheelEvent('wheel',{bubbles:true,cancelable:true,deltaY:-120})))
    await page.waitForFunction(selector => document.querySelector(selector).scrollTop === 0,selector)
  }
  assert.equal(await page.locator('.topbar').evaluate(n=>getComputedStyle(n).borderBottomWidth),'0px')
})
