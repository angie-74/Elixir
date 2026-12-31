import {useCallback, useEffect, useRef, useState} from 'react'
import {createRoot} from 'react-dom/client'
import {ArrowRight, CaretDown, CaretUp, GearSix, MagnifyingGlass, X} from '@phosphor-icons/react'
import '@fontsource-variable/inter/index.css'
import './style.css'
import {Cover, SearchField} from './Games'
import Home from './Home'
import ProfilesMenu, {useAccounts} from './Profiles'
import {LaunchProgress} from './Progress'
import {smoothWheel} from './scroll'
import Settings, {hasUnsavedSettings, pages, saveSettings} from './Settings'
import {Dialog} from './Controls'
import {ask, chrome, host, startup, type Data, type Game, type Question, type Layout} from './bridge'

const aliases:Record<string,string> = {
  home:'Home', activity:'Home', install:'Installation', updates:'Installation',
  'global-settings':'Graphics', 'fast-flags':'Flags', flags:'Flags', shortcuts:'Integrations', 'crash-logs':'About',
  developer:'Developer', dev:'Developer', adb:'Developer', shell:'Developer', terminal:'Developer',
  audio:'Device', devices:'Device', mods:'Mods', display:'Display', graphics:'Graphics', performance:'Performance',
  integrations:'Integrations', installation:'Installation', about:'About', device:'Device',
}

function QuestionActions({question,answer}:{question:Question;answer:(index:number)=>void}) {
  const buttons = question.actions.map((action,i) =>
    <button key={i} data-focus={action.cancel || undefined} onClick={() => answer(i)}>
      {action.label}
    </button>)
  if (buttons.length <= 3) return <div className="choices">{buttons}</div>
  return <>
    <div className="question-list scroll">{buttons.filter((_,i) => !question.actions[i].cancel)}</div>
    {buttons.filter((_,i) => question.actions[i].cancel)}
  </>
}

function Search({games,select,go,close}:{
  games:Game[];select:(id:string)=>void;go:(page:string)=>void;close:()=>void
}) {
  const [query, set] = useState('')
  const match = (text:string) => text.toLowerCase().includes(query.trim().toLowerCase())
  const items = [
    ...games.filter(g => match(g.title + ' ' + g.creator)).slice(0,6).map(g =>
      ({label:g.title, icon:<Cover game={g}/>, kind:'Recent', run:()=>{select(g.place); go('Home')}})),
    ...pages.filter(([,title]) => match(title)).map(([id,title,Icon]) =>
      ({label:title as string, icon:<Icon/>, kind:'Settings', run:()=>go(id)})),
  ]
  const [index, highlight] = useState(0)
  const list = useRef<HTMLDivElement>(null)
  useEffect(() => {list.current?.children[index]?.scrollIntoView({block:'nearest'})}, [index])
  function run(i:number) {
    if (items[i]) {close(); items[i].run()}
  }
  return <Dialog close={close} name="Search Elixir">
    <div className="search-box" onKeyDown={e => {
      if (e.target instanceof HTMLButtonElement) return
      if (e.key === 'Enter') { e.preventDefault(); run(index) }
      if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
        e.preventDefault()
        highlight(Math.max(0, Math.min(items.length - 1, index + (e.key === 'ArrowUp' ? -1 : 1))))
      }
    }}>
      <SearchField value={query} onChange={s => {set(s);highlight(0)}} placeholder="Search recent games and settings"/>
      <div className="results scroll" ref={list}>
        {items.map(({label,kind,icon},i) => <button key={kind + label + i} className={index===i ? 'highlight' : ''}
          onMouseMove={() => highlight(i)} onClick={() => run(i)}>
          {icon}<strong>{label}</strong><small>{kind}</small><ArrowRight/>
        </button>)}
        {!items.length && <p className="empty">No matches found.</p>}
      </div>
    </div>
  </Dialog>
}

function App() {
  const [state, update] = useState<Data>({})
  const [page, show] = useState('Home')
  const [section, setSection] = useState('Graphics')
  const [version, setVersion] = useState('')
  const [selection, select] = useState('')
  const [layout,setLayout] = useState<Layout>({animations:true})
  const profiles = useAccounts(state)
  const showProfiles = profiles.show
  const [search, setSearch] = useState(false)
  const [questions, queue] = useState<Question[]>([])
  const [toast, setToast] = useState('')
  const [dismissed, dismiss] = useState('')
  const [failure, fail] = useState('')
  const timer = useRef<number>()
  const notify = useCallback((message:string) => {
    window.clearTimeout(timer.current)
    setToast(message)
    timer.current = window.setTimeout(() => setToast(''), 5200)
  }, [])
  const report = useCallback((err:unknown) => notify(err instanceof Error ? err.message : String(err)), [notify])
  const go = useCallback(async (target:string) => {
    const name = target.toLowerCase()
    if (name === 'settings') { setSearch(false); show('Settings'); return }
    const route = aliases[name] || ['Home', ...pages.map(([id]) => id)].find(t => t.toLowerCase() === name)
    if (!route) return
    const next = route === 'Home' ? 'Home' : 'Settings'
    if (next !== 'Settings' && hasUnsavedSettings()) {
      const answer = await ask('Save changes?', 'You have unsaved settings.', [{label:'Save'},{label:'Discard'},{label:'Cancel',cancel:true}])
      if (answer === 2) return
      if (answer === 0) try {await saveSettings()} catch {return}
    }
    setSearch(false)
    if (next === 'Settings') setSection(route)
    show(next)
    if (next === 'Home') document.querySelector('.home')?.scrollTo({top:0})
  }, [])
  const promptId = useRef(-1)
  const lastReply = useRef('')
  const send = useCallback(async function command(action:string, extra?:Data):Promise<void> {
    try {
      const reply = await host(action,extra)
      if (!reply.config) return
      if (reply.page) void go(reply.page)
      if (reply.profilesRequested) showProfiles(true)
      const snapshot = JSON.stringify(reply)
      if (snapshot !== lastReply.current) {lastReply.current = snapshot; update(reply)}
      const p = reply.prompt
      if (p?.actions?.length && promptId.current !== p.serial) {
        promptId.current = p.serial
        const index = await ask(p.title, [p.body,p.detail].filter(Boolean).join('\n\n'), p.actions)
        await command('prompt',{serial:p.serial,index})
        if (p.actions[index].page) void go(p.actions[index].page)
      }
    } catch (err) {
      if (action === 'prompt') promptId.current = -1
      if (action === 'attach') fail(String(err))
      else report(err)
    }
  }, [go,report,showProfiles])
  const refresh = useCallback(() => send('state'), [send])
  const start = useCallback(async () => {
    fail('')
    try {
      const info = await startup()
      setVersion(info.version)
      if (info.layout) setLayout(info.layout)
      if (info.page) void go(info.page)
      await send('attach')
    } catch(err) { fail(String(err)) }
  }, [go, send])
  useEffect(() => {
    function onQuestion(e:Event) {
      const question = (e as CustomEvent<Question>).detail
      setSearch(false)
      profiles.show(false)
      queue(old => [...old,question])
    }
    function onError(e:PromiseRejectionEvent) {e.preventDefault(); report(e.reason)}
    window.addEventListener('elixir-question',onQuestion)
    window.addEventListener('unhandledrejection',onError)
    void start()
    return () => {
      window.removeEventListener('elixir-question',onQuestion)
      window.removeEventListener('unhandledrejection',onError)
    }
  },[start,report])
  useEffect(() => {
    if (layout.animations) return smoothWheel()
  }, [layout.animations, page, section])
  const ready = !!state.config
  useEffect(() => {
    if (!ready) return
    let polling = false
    function poll() {
      if (polling) return
      polling = true
      refresh().finally(() => {polling = false})
    }
    const timer = setInterval(poll, state.busy ? 350 : state.running ? 1500 : 2300)
    window.addEventListener('focus', poll)
    return () => {window.clearInterval(timer);window.removeEventListener('focus',poll)}
  }, [ready, state.busy,state.running, refresh])
  useEffect(() => {
    if (!state.status) dismiss('')
  },[state.status])
  function answer(i:number) {
    if (i < 0) return
    questions[0].reply(i)
    queue(list => list.slice(1))
  }
  async function close() {
    if (hasUnsavedSettings()) {
      const result = await ask('Save before closing?', 'You have unsaved settings.', [{label:'Save'},{label:'Discard'},{label:'Cancel', cancel:true}])
      if (result === 2) return
      if (result === 0) try {await saveSettings()} catch {return}
    }
    await chrome('close')
  }
  useEffect(() => {
    function key(e:KeyboardEvent) {
      if (document.querySelector('dialog[open]')) return
      if (e.ctrlKey && ['f','k'].includes(e.key.toLowerCase())) {
        e.preventDefault()
        const field = document.querySelector<HTMLInputElement>('#flag-search')
        if (field && e.key.toLowerCase() === 'f') field.select()
        else setSearch(true)
      }
      if (e.ctrlKey && e.key === ',') {
        e.preventDefault()
        void go('Settings')
      }
      if (e.key === 'Escape' && !e.defaultPrevented) {
        if (page !== 'Home') void go('Home')
        else if (selection) select('')
      }
      if (e.ctrlKey && e.key.toLowerCase() === 's') { e.preventDefault(); void saveSettings().catch(report) }
      if (e.key === 'F5' || (e.key.toLowerCase() === 'r' && e.ctrlKey)) {
        e.preventDefault()
        void send('activity')
      }
    }
    window.addEventListener('keydown',key)
    return () => window.removeEventListener('keydown',key)
  },[send,go,report,page,selection])

  const games:Game[] = state.activity || []
  const question = questions[0]
  async function addAccount() {
    await send('add-account')
    await profiles.refresh()
  }
  function openRoblox() {
    void send('play')
  }
  const message = toast || (state.status !== dismissed || state.busy ? state.status : '')
  return <div className={'app ' + (page === 'Home' ? 'on-home' : 'on-settings')} data-motion={layout.animations}>
    {!ready ? <div className="boot" role="status">{failure ? <>{failure}<button className="cfg-button" onClick={start}>Retry</button></> : <img alt="Starting Elixir" src="/elixir.png"/>}</div> :
      page === 'Home' ? <>
        <header className="topbar" data-tauri-drag-region="">
          <button type="button" title={'Elixir ' + version} aria-label="Elixir home" className="brand"
            onClick={() => {select(''); void go('Home')}}><img src="/elixir.png" alt="" draggable={false}/></button>
          <ProfilesMenu profiles={profiles} state={state} play={openRoblox} add={addAccount}/>
          <div className="drag" data-tauri-drag-region=""/>
          <button type="button" className="circle-btn" aria-label="Settings" title="Settings  Ctrl+," onClick={() => void go('Settings')}><GearSix size={19}/></button>
          <button type="button" className="circle-btn" aria-label="Minimize" title="Minimize" onClick={() => chrome('minimize')}><CaretDown size={18} weight="bold"/></button>
          <button type="button" className="circle-btn" aria-label="Maximize or restore" title="Maximize or restore" onClick={() => chrome('maximize')}><CaretUp size={18} weight="bold"/></button>
          <button type="button" className="circle-btn close" aria-label="Close" title="Close" onClick={close}><X size={18} weight="bold"/></button>
        </header>
        <Home games={games} state={state} version={version} send={send} select={select} selection={selection} search={() => setSearch(true)}/>
      </> :
      <Settings state={state} layout={layout} onLayout={setLayout} section={section} onSection={setSection} onClose={() => void go('Home')} notify={notify} refresh={refresh}/>}
    {state.busy ? <LaunchProgress message={state.status || message || 'Working…'} value={state.progress}
      cancel={state.canCancelLaunch ? () => {void send('launch-cancel')} : undefined}/> : message &&
      <aside role="status" className="toast">
        <span>{message}</span>
        <button type="button" className="bare" aria-label="Dismiss" onClick={() => {setToast(''); dismiss(state.status)}}><X/></button>
      </aside>}
    {search && <Search games={games} select={select} go={go} close={() => setSearch(false)}/>}
    {question && <Dialog name={question.title} close={() => answer(question.actions.findIndex(a => a.cancel))}>
      <h2>{question.title}</h2><p>{question.body}</p>
      <QuestionActions question={question} answer={answer}/>
    </Dialog>}
  </div>
}

createRoot(document.querySelector('#root')!).render(<App/>)
