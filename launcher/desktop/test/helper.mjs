import {createServer} from 'node:http'
import {readFile} from 'node:fs/promises'
import {extname} from 'node:path'
import {chromium} from 'playwright-core'
import assert from 'node:assert/strict'

export async function launch(t, {width=1200, height=768, state={}, replies={}, media={}, layout, initialPage='home'}={}) {
  const mime = {'.js':'text/javascript','.css':'text/css','.html':'text/html','.png':'image/png','.woff2':'font/woff2','.ico':'image/x-icon'}
  const server = createServer(async (req, res) => {
    try {
      const name = req.url === '/' ? 'index.html' : req.url.slice(1)
      if (!/^(assets\/)?[\w.-]+$/.test(name) || !mime[extname(name)]) throw new Error()
      const body = await readFile(new URL('../dist/' + name, import.meta.url))
      res.setHeader('Content-Type',mime[extname(name)])
      res.end(body)
    } catch {res.writeHead(404).end()}
  })
  await new Promise(resolve => server.listen(0,'127.0.0.1',resolve))
  t.after(() => server.close())
  const browser = await chromium.launch(process.env.CHROME_PATH ? {executablePath:process.env.CHROME_PATH} : {channel:'chrome'})
  const errors = []
  t.after(async () => { await browser.close(); assert.deepEqual(errors,[]) })
  const page = await browser.newPage({viewport:{width,height}})
  page.setDefaultTimeout(5000)
  page.on('pageerror', e => errors.push(e.message))
  await page.addInitScript(({state, initialPage, media, layout}) => {
    window.requests = []
    window.state = {activity:[], config:{installed:{version_name:'1.0'}}, ...state}
    window.__TAURI_INTERNALS__ = {
      async invoke(command, args) {
        if (command === 'startup') return {version:'0.1.68',page:initialPage,layout}
        if (command === 'artwork') return media[args.kind + args.universe] || null
        if (command === 'import_flags') return window.importFlags ?? null
        if (command === 'pick_apk') return window.apkPath ?? null
        if (command === 'host') {
          const request = args.request
          window.requests.push(request)
          const reply = window.replies[request.action]
          if (request.action==='accounts' && !reply) return {accounts:[],activeProfile:null}
          return structuredClone(typeof reply === 'function' ? await reply(request,window.state) : reply ?? window.state)
        }
        window.requests.push({command, ...args})
        if (command === 'avatars' || command === 'game_stats') {
          const reply = window.replies[command]
          return structuredClone(typeof reply === 'function' ? await reply(args,window.state) : reply ?? [])
        }
      }
    }
  },{state, initialPage, media, layout})
  let fixture = 'window.replies = {};'
  for (const [action, reply] of Object.entries(replies)) {
    const source = typeof reply === 'function' ? reply.toString() : JSON.stringify(reply)
    fixture += 'window.replies[' + JSON.stringify(action) + ']=(' + source + ');'
  }
  await page.addInitScript({content:fixture})
  await page.goto('http://127.0.0.1:' + server.address().port)
  await page.waitForSelector('main')
  return page
}

export async function launchFlagEditor(t) {
  const available=Array.from({length:32},(_,i)=>({name:'DFIntTest'+i,type:'int',group:'Quality'}))
  const page=await launch(t,{width:840,height:560,replies:{
    'flags-read':{enabled:true,revision:'test',flags:{},available,presets:[]},
    'global-read':{quality:0,fps:-1,sensitivity:1},
  }})
  await page.getByRole('button',{name:'Settings',exact:true}).click()
  await page.getByRole('navigation',{name:'Settings sections'}).getByRole('button',{name:'Fast Flags'}).click()
  await page.locator('#flag-search').waitFor()
  await page.waitForFunction(()=>{
    const pane=document.querySelector('.cfg-body')
    return pane && pane.scrollHeight-pane.clientHeight>=120
  })
  return page
}
