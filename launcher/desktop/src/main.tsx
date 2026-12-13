import {useCallback, useEffect, useLayoutEffect, useRef, useState, type ReactNode} from 'react'
import {createRoot} from 'react-dom/client'
import {ArrowUpRight, ArrowRight, CornersOut, DownloadSimple, MagnifyingGlass, Minus, UserPlus, X} from '@phosphor-icons/react'
import '@fontsource-variable/inter/index.css'
import './style.css'
import {GameBackdrop, Home, Library, Cover, SearchField} from './Games'
import {Charts, ChartShelf, GameDetails} from './Catalog'
import Friends, {Headshot, Pins, usePinned, profilePins, type Destination} from './Friends'
import ProfilesMenu, {useAccounts} from './Profiles'
import {LaunchProgress} from './Progress'
import {smoothWheel} from './scroll'
import News, {Source} from './News'
import Settings, {hasUnsavedSettings, pages, saveSettings} from './Settings'
import {ask, chrome, host, news, openLink, startup, type Data, type Game, type CatalogGame, type Story, type Question, type Layout} from './bridge'

const tabs = ['Home','Library','Charts','Friends','News','Settings']
const aliases:Record<string,string> = {activity:'Library', install:'Installation', updates:'Installation',
  'global-settings':'Graphics', 'fast-flags':'Flags', shortcuts:'Integrations', 'crash-logs':'About'}

function Dialog({children, close, name}: {children:ReactNode;close:()=>void;name:string}) {
  const ref = useRef<HTMLDialogElement>(null)
  useLayoutEffect(() => {
    const modal = ref.current!
    modal.showModal()
    modal.querySelector<HTMLElement>('[data-focus], input')?.focus()
    return () => modal.close()
  }, [])
  return <dialog ref={ref} aria-label={name} onCancel={e => { e.preventDefault(); close() }}
    onClick={e => {if (e.target === ref.current) close()}}><div className="dialog-inner">{children}</div></dialog>
}

function QuestionActions({question,answer}:{question:Question;answer:(index:number)=>void}) {
  const buttons = question.actions.map((action,i) =>
    <button key={i} data-focus={action.cancel || undefined} onClick={() => answer(i)}>
      {action.kind && <span className="profile-picture" aria-hidden="true">
        {action.kind === 'add-account' ? <UserPlus size={18}/> : <Headshot key={action.userId} id={action.userId}/>}
      </span>}
      {action.label}
    </button>)
  if (buttons.length <= 3 && !question.actions.some(action => action.kind)) return <div className="choices">{buttons}</div>
  return <>
    <div className="question-list scroll">{buttons.filter((_,i) => !question.actions[i].cancel)}</div>
    {buttons.filter((_,i) => question.actions[i].cancel)}
  </>
}

function Search({games,stories,select,go,close,explore}:{
  explore:(term:string)=>void
  games:Game[];stories:Story[];select:(id:string)=>void;go:(page:string)=>void;close:()=>void
}) {
  const [query, set] = useState('')
  const match = (text:string) => text.toLowerCase().includes(query.trim().toLowerCase())
  const items = [
    ...games.filter(g => match(g.title + ' ' + g.creator)).slice(0,6).map(g =>
      ({label:g.title, icon:<Cover game={g}/>, kind:'Library', run:()=>{select(g.place); go('Home')}})),
    ...pages.filter(([,title]) => match(title)).map(([id,title,Icon]) =>
      ({label:title as string, icon:<Icon/>, kind:'Settings', run:()=>go(id)})),
    {label:query.trim() ? 'Search Roblox for “' + query.trim() + '”' : 'Search Roblox games', icon:<MagnifyingGlass/>,kind:'Charts',run:()=>explore(query.trim())},
    ...stories.filter(s => match(s.title + ' ' + s.source)).map(s =>
      ({label:s.title, icon:<Source name={s.source}/>, kind:'News', run:()=>openLink(s.url)}))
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
      <SearchField value={query} onChange={s => {set(s);highlight(0)}} placeholder="Search games, settings and news"/>
      <div className="results scroll" ref={list}>
        {items.map(({label,kind,icon},i) => <button key={kind + label + i} className={index===i ? 'highlight' : ''}
          onMouseMove={() => highlight(i)} onClick={() => run(i)}>
          {icon}<strong>{label}</strong><small>{kind}</small>{kind === 'News' ? <ArrowUpRight/> : <ArrowRight/>}
        </button>)}
        {!items.length && <p className="empty">No matches found.</p>}
      </div>
    </div>
  </Dialog>
}

function TabPanel({name, children, back}:{name:string; children:ReactNode; back:()=>void}) {
  const panel = useRef<HTMLElement>(null)
  useLayoutEffect(() => {
    panel.current?.focus({preventScroll:true})
  }, [name])
  return <div className="tab-layer" onClick={e => {if (e.target === e.currentTarget) back()}}>
    <section className="tab-panel" role="dialog" aria-label={name} tabIndex={-1} ref={panel}>
      {children}
      <button className="panel-close" onClick={back} aria-label="Back to Home" title="Back to Home (Esc)"><X size={17}/></button>
    </section>
  </div>
}

function App() {
  const [state, update] = useState<Data>({})
  const [page, show] = useState('Home')
  const [section, setSection] = useState('Graphics')
  const [version, setVersion] = useState('')
  const [selection, select] = useState('')
  const [layout,setLayout] = useState<Layout>({news:true,animations:true})
  const [destination,navigate] = useState<Destination>({section:'connections'})
  const profiles = useAccounts(state)
  const account = profiles.selected
  const pinned = usePinned(profilePins(layout, account?.id))
  const [stories,setStories] = useState<Story[]>([])
  const [loading,setLoading] = useState(true)
  const [search, setSearch] = useState(false)
  const [query, changeQuery] = useState('')
  const [picked, pick] = useState<CatalogGame>()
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
  const reload = useCallback(async (refresh=true) => {
    setLoading(true)
    try {setStories(await news(refresh))} catch (err) {report(err)} finally {setLoading(false)}
  }, [report])
  const go = useCallback(async (target:string) => {
    const name = target.toLowerCase()
    const route = aliases[name] || [...tabs,...pages.map(([id]) => id)].find(t => t.toLowerCase() === name)
    if (!route) return
    const next = tabs.includes(route) ? route : 'Settings'
    if (next !== 'Settings' && hasUnsavedSettings()) {
      const answer = await ask('Save changes?', 'You have unsaved settings.', [{label:'Save'},{label:'Discard'},{label:'Cancel',cancel:true}])
      if (answer === 2) return
      if (answer === 0) try {await saveSettings()} catch {return}
    }
    setSearch(false)
    pick(undefined)
    if (route !== next) setSection(route)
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
  }, [go,report])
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
      pick(undefined)
      queue(old => [...old,question])
    }
    function onError(e:PromiseRejectionEvent) {e.preventDefault(); report(e.reason)}
    window.addEventListener('elixir-question',onQuestion)
    window.addEventListener('unhandledrejection',onError)
    void start()
    void reload(false)
    return () => {
      window.removeEventListener('elixir-question',onQuestion)
      window.removeEventListener('unhandledrejection',onError)
    }
  },[start,reload,report])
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
      if (e.ctrlKey && ['f','k'].includes(e.key)) {
        e.preventDefault()
        const field = document.querySelector<HTMLInputElement>('#flag-search, .charts .search-field input, .social .search-field input')
        if (field && e.key === 'f') field.select()
        else setSearch(true)
      }
      if (e.key === 'Escape' && !e.defaultPrevented) void go('Home')
      if (e.ctrlKey && e.key === 's') { e.preventDefault(); void saveSettings().catch(report) }
      if (e.key === 'F5' || (e.key === 'r' && e.ctrlKey)) {
        e.preventDefault()
        if (page === 'Friends') document.querySelector<HTMLButtonElement>('.refresh-social')?.click()
        else if (page === 'Charts') document.querySelector<HTMLButtonElement>('.charts .refresh-games')?.click()
        else {
          if (page !== 'News') void send('activity')
          if (page !== 'Library') void reload()
        }
      }
    }
    window.addEventListener('keydown',key)
    return () => window.removeEventListener('keydown',key)
  },[page,send,go,report,reload])

  function explore(value:string) {
    changeQuery(value)
    void go('Charts')
  }
  function playPicked() {
    if (!picked) return
    pick(undefined)
    if (state.config.installed?.version_name) void send('play-place',{place:picked.place})
    else void go('Installation')
  }
  const games:Game[] = state.activity || []
  const current = games.find(g => g.place === selection) || games[0]
  function openSocial(section:string,user?:string) {
    navigate({section,user})
    void go('Friends')
  }
  const props = {games,state,go,send,select}
  const question = questions[0]
  const installed = !!state.config?.installed?.version_name
  async function addAccount() {
    profiles.choose('auto')
    await send('add-account')
    await profiles.refresh()
  }
  function chooseForPlay() {
    if (!installed) void go('Installation')
    else void send('account-picker')
  }
  const message = toast || (state.status !== dismissed || state.busy ? state.status : '')
  return <div className={'app ' + (page === 'Home' ? 'on-home' : '')} data-motion={layout.animations}>
    {ready && <GameBackdrop game={current}/>}
    <header className="topbar" data-tauri-drag-region="">
      <button title={'Elixir ' + version} aria-label="About Elixir" className="brand" onClick={() => go('About')}><img src="/elixir.png" alt="" draggable={false}/></button>
      <nav className="tabs pill" aria-label="Main">
        <span className="thumb" style={{width:'calc((100% - 8px) / ' + tabs.length + ')',transform:'translateX(' + tabs.indexOf(page)*100 + '%)'}}/>
        {tabs.map(tab => <button key={tab} aria-current={page===tab?'page':undefined} onClick={() => tab === 'Friends' ? openSocial('connections') : go(tab)}>{tab}</button>)}
      </nav>
      <div className="drag" data-tauri-drag-region=""/>
      <ProfilesMenu switchView={()=>{if (page==='Friends') navigate({section:'connections'})}} profiles={profiles} state={state} view={()=>openSocial('people',account?.id)} play={chooseForPlay} add={addAccount}/>
      <button className="pill utility" aria-label="Installation" title="Installation and updates" onClick={() => go('Installation')}><DownloadSimple size={18}/></button>
      <button className="pill utility" aria-label="Search" title="Search  Ctrl+K" onClick={() => setSearch(true)}><MagnifyingGlass size={18}/></button>
      <div className="pill window-controls">
        <button aria-label="Minimize" onClick={() => chrome('minimize')}><Minus/></button>
        <button aria-label="Maximize or restore" onClick={() => chrome('maximize')}><CornersOut/></button>
        <button aria-label="Close" onClick={close}><X/></button>
      </div>
    </header>
    {!ready ? <div className="boot" role="status">{failure ? <>{failure}<button onClick={start}>Retry</button></> : <img alt="Starting Elixir" src="/elixir.png"/>}</div> :
      page === 'Home' ? <Home {...props} showNews={layout.news} current={current} stories={stories} loading={loading}>
        <Pins pinned={pinned} visit={user=>openSocial('people',user)}/>
        <ChartShelf pick={pick} explore={() => explore('')}/>
      </Home> :
      <TabPanel name={page} back={() => go('Home')}>
      {page === 'Library' ? <Library {...props}/> :
      page === 'Charts' ? <Charts pick={pick} query={query} change={changeQuery}/> :
      page === 'Friends' ? <Friends key={account?.id || 'local'} layout={layout} onLayout={setLayout} target={destination} navigate={navigate}
        account={account} switchProfile={()=>profiles.show(true)}
        pinned={pinned} pick={pick} localUser={account?.id || (profiles.choice==='auto' ? state.lastProfileId : undefined)} running={!!state.running} busy={!!state.busy}
        installed={installed} openClient={chooseForPlay}/> :
      page === 'News' ? <News stories={stories} loading={loading} refresh={reload}/> :
      <main className="settings-frame"><Settings state={state} layout={layout} onLayout={setLayout} section={section} onSection={setSection} notify={notify} refresh={refresh}/></main>}
      </TabPanel>}
    {state.busy ? <LaunchProgress message={state.status || message || 'Working…'} value={state.progress}
      cancel={state.canCancelLaunch ? () => {void send('launch-cancel')} : undefined}/> : message &&
      <aside role="status" className="toast">
        <span>{message}</span>
        <button className="bare" aria-label="Dismiss" onClick={() => {setToast(''); dismiss(state.status)}}><X/></button>
      </aside>}
    {picked && <Dialog name={picked.title} close={() => pick(undefined)}>
      <GameDetails game={picked} state={state} close={() => pick(undefined)} play={playPicked}/>
    </Dialog>}
    {search && <Search explore={explore} games={games} stories={stories} select={select} go={go} close={() => setSearch(false)}/>}
    {question && <Dialog name={question.title} close={() => answer(question.actions.findIndex(a => a.cancel))}>
      <h2>{question.title}</h2><p>{question.body}</p>
      <QuestionActions question={question} answer={answer}/>
    </Dialog>}
  </div>
}

createRoot(document.querySelector('#root')!).render(<App/>)
