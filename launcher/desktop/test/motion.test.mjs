import test from 'node:test'
import assert from 'node:assert/strict'
import { launchFlagEditor } from './helper.mjs'

test('launcher motion and setting menus stay animated when Windows motion is off',async t=>{
  const page=await launchFlagEditor(t)
  await page.emulateMedia({reducedMotion:'reduce'})
  const animation=locator=>locator.evaluate(n=>getComputedStyle(n).animationName)
  assert.notEqual(await animation(page.locator('.settings-layout')),'none')
  assert.notEqual(await animation(page.locator('.cfg-page')),'none')
  assert.equal(await page.locator('.cfg-body').evaluate(node=>{
    const event=new WheelEvent('wheel',{bubbles:true,cancelable:true,deltaY:120})
    node.dispatchEvent(event)
    return event.defaultPrevented
  }),true)
  await page.getByRole('button',{name:'Graphics',exact:true}).click()
  await page.getByRole('combobox',{name:'Renderer'}).click()
  assert.notEqual(await animation(page.getByRole('listbox')),'none')
  await page.keyboard.press('Escape')
  assert.ok(await page.getByRole('listbox').isHidden())
})
