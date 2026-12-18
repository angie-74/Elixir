import {useEffect, useRef, useState} from 'react'
import {invoke} from '@tauri-apps/api/core'
import {
  ArrowClockwise, CaretLeft, CaretRight, CheckCircle, GameController, MagnifyingGlass,
  PushPin, PushPinSlash, ShoppingBag, TShirt, Users, UsersThree, User, UserPlus, X
} from '@phosphor-icons/react'
import type {Account} from './Profiles'
import {Marketplace, PublicView} from './PublicView'
import {profileGames, saveLayout, type CatalogGame, type Layout} from './bridge'
import {GameList} from './Catalog'
import './friends.css'

type Person = {id:string;name:string;displayName:string;verified?:boolean}
type Profile = Person & {created:string;description:string;followers?:number;following?:number;count?:number}
type Member = Person & {image?:string}
type Pinned = {list:Member[];loading:boolean;error:string;refresh:()=>void}
export type Destination = {section:string;user?:string}
type Props = {
  target:Destination
  navigate:(where:Destination)=>void
  layout:Layout
  onLayout:(layout:Layout)=>void
  pinned:Pinned
  account?:Account
  switchProfile:()=>void
  localUser?:string
  installed:boolean
  busy:boolean
  openClient:()=>void
  pick:(game:CatalogGame)=>void
}
const sections = [
  ['connections','Connections',Users],
  ['people','Find people',MagnifyingGlass],
  ['avatar','Avatar',TShirt],
  ['communities','Communities',UsersThree],
  ['shop','Marketplace',ShoppingBag],
] as const

const errorText = (err:unknown) => err instanceof Error ? err.message : String(err)
const pictures = new Map<string,string>()
const requested = new Set<string>()
let batch: Promise<void> | undefined

function requestHeadshot(id:string) {
  if (pictures.has(id)) return Promise.resolve()
  requested.add(id)
  return batch ??= Promise.resolve().then(async () => {
    const ids = [...requested]
    requested.clear()
    batch = undefined
    for (let i = 0; i < ids.length; i += 40) await photos(ids.slice(i, i + 40))
  })
}

async function photos(ids:string[]) {
  const missing = ids.filter(id => !pictures.has(id))
  if (!missing.length) return
  const rows = await invoke<Array<{id:string;image:string}>>('avatars',{ids:missing})
  for (const row of rows) {
    if (pictures.size >= 80) pictures.delete(pictures.keys().next().value!)
    pictures.set(row.id,row.image)
  }
}

export function profilePins(layout:Layout,id?:string) {
  return (id ? layout.profilePins?.[id] : layout.pins) ?? []
}

function withPins(layout:Layout,id:string|undefined,pins:string[]):Layout {
  if (!id) return {...layout,pins}
  const profilePins = {...layout.profilePins}
  if (pins.length) profilePins[id] = pins
  else delete profilePins[id]
  return {...layout,profilePins}
}

function AccountSummary({account,visit,switchProfile}:{account?:Account;visit:()=>void;switchProfile:()=>void}) {
  const [info,set] = useState<Profile>()
  useEffect(()=>{
    if (!account) return
    let current = true
    invoke<Profile>('friends',{user:account.id}).then(row=>{
      if (current && row?.id === account.id) set(row)
    }).catch(()=>{})
    return ()=>{current=false}
  },[account?.id])
  return <div className="local-person">
    <button className="account-summary" onClick={account ? visit : switchProfile}>
      <span className="avatar"><Headshot id={account?.id}/></span>
      <span className="profile-label">
        <strong>{account ? account.displayName || account.username || account.id : 'Choose a Roblox account'}</strong>
        {account && <small>{account.username ? '@'+account.username : 'Roblox ID '+account.id}</small>}
      </span>
      {info?.id === account?.id && info?.count != null && <small>{info.count.toLocaleString()} connections on Roblox</small>}
    </button>
    {account && <button className="profile-switch" onClick={switchProfile}>Switch profile</button>}
  </div>
}

export function usePinned(ids:string[] = []) {
  const [revision,reload] = useState(0)
  const [pinned,set] = useState<Omit<Pinned,'refresh'> & {key:string}>({key:'',list:[],loading:false,error:''})
  const key = ids.join(',')
  useEffect(() => {
    let current = true
    if (!key) {
      set({key,list:[],loading:false,error:''})
      return
    }
    const pins = key.split(',')
    set(old => ({key,list:old.key===key ? old.list : [],loading:true,error:''}))
    Promise.all([invoke<Person[]>('profiles',{ids:pins}),photos(pins).catch(()=>{})]).then(([people]) => {
      if (current) set({key,list:people.map(p => ({...p,image:pictures.get(p.id)})),loading:false,error:''})
    }).catch(err => {
      if (current) set({key,list:[],loading:false,error:errorText(err)})
    })
    return () => {current=false}
  },[key,revision])
  return {...pinned,list:pinned.key===key ? pinned.list : [],refresh:()=>reload(r=>r+1)}
}

export function Headshot({id}:{id?:string}) {
  const [photo,set] = useState(id ? pictures.get(id) : undefined)
  useEffect(() => {
    let current = true
    set(id ? pictures.get(id) : undefined)
    if (id) requestHeadshot(id).then(() => { if (current) set(pictures.get(id)) }).catch(()=>{})
    return () => {current=false}
  },[id])
  return photo ? <img alt="" src={photo} onError={() => {
    if (id && pictures.get(id) === photo) pictures.delete(id)
    set(undefined)
  }}/> : <User size={17}/>
}

export function Pins({pinned,visit}:{pinned:Pinned;visit:(user?:string)=>void}) {
  if (!pinned.list.length) return null
  return <section className="pins">
    <div className="section-head">
      <h2>Pinned profiles</h2>
      <button className="link-btn" onClick={()=>visit()}>Find people <CaretRight/></button>
    </div>
    <div className="pin-list">
      {pinned.list.map(p => <button key={p.id} title={'@'+p.name} onClick={()=>visit(p.id)}>
        <span className="avatar">{p.image ? <img src={p.image} alt=""/> : <User size={24}/>}</span>
        <b>{p.displayName || p.name}</b>
      </button>)}
    </div>
  </section>
}

function ProfileGames({person,pick}:{person:Person;pick:Props['pick']}) {
  const [favorites,choose] = useState(false)
  const [games,set] = useState<CatalogGame[]>()
  const [error,fail] = useState('')
  const [version,reload] = useState(0)
  useEffect(() => {
    let active = true
    set(undefined)
    fail('')
    profileGames(person.id,favorites).then(result => {if (active) set(result)})
      .catch(err => {if (active) fail(errorText(err))})
    return () => {active=false}
  },[person.id,favorites,version])
  return <section className="public-games">
    <div className="profile-filters">
      <button aria-pressed={!favorites} onClick={()=>choose(false)}>Creations</button>
      <button aria-pressed={favorites} onClick={()=>choose(true)}>Favorites</button>
    </div>
    {games?.length === 0 && !error ? <p className="empty">{favorites ? 'No public favorites.' : 'No public experiences.'}</p> :
      <GameList result={games || error ? {term:'',list:games || [],error} : undefined} pick={pick} reload={()=>reload(version+1)}/>}
  </section>
}

function People({target,navigate,layout,onLayout,pinned,pick,account}:Props) {
  const [input,type] = useState('')
  const [profile,set] = useState<Profile>()
  const [pending,wait] = useState(false)
  const [saving,save] = useState(false)
  const [error,fail] = useState('')
  const [revision,retry] = useState(0)
  useEffect(() => {
    let active = true
    set(undefined)
    fail('')
    wait(!!target.user)
    if (target.user) invoke<Profile>('friends',{user:target.user}).then(result => {
      if (active) set(result)
    }).catch(err => {if (active) fail(errorText(err))})
      .finally(() => {if (active) wait(false)})
    return () => {active=false}
  },[target.user,revision])
  const pins = profilePins(layout,account?.id)
  const marked = !!profile && pins.includes(profile.id)
  async function pin() {
    if (!profile || saving) return
    if (!marked && pins.length >= 40) {fail('Unpin a profile to make room for another.'); return}
    const next = withPins(layout,account?.id,marked ? pins.filter(id => id !== profile.id) : [profile.id,...pins])
    save(true)
    fail('')
    try {await saveLayout(next); onLayout(next)}
    catch (err) {fail(errorText(err))}
    finally {save(false)}
  }
  function visit(user?:string) {
    type('')
    if (user === target.user) retry(revision+1)
    else navigate({section:'people',user})
  }
  return <div className="people">
    <form className="profile-search" onSubmit={event => {
      event.preventDefault()
      if (input.trim()) visit(input.trim())
    }}>
      <label className="search-field"><MagnifyingGlass size={18}/>
        <input aria-label="Username or user ID" placeholder="Username or user ID" value={input} maxLength={32} onChange={e=>type(e.target.value)}/>
      </label>
      <button disabled={!input.trim()}>Search</button>
    </form>
    <div className="scroll people-body" key={target.user}>
      {target.user && <button className="link-btn" onClick={()=>visit()}>All profiles</button>}
      {error && <p className="social-error" role="alert">{error}</p>}
      {pending && <p className="empty">Loading profile…</p>}
      {profile && <>
        <section className="person">
          <span className="avatar"><Headshot id={profile.id}/></span>
          <div className="person-name">
            <h2>{profile.displayName || profile.name}{profile.verified && <CheckCircle aria-label="Verified" size={18}/>}</h2>
            <p>@{profile.name}</p>
          </div>
          <button className="profile-action" disabled={saving} onClick={pin}>
            {marked ? <><PushPinSlash/>Unpin profile</> : <><PushPin/>Pin profile</>}
          </button>
        </section>
        <div className="person-stats">
          {profile.count != null && <span><b>{profile.count.toLocaleString()}</b> Connections</span>}
          {profile.followers != null && <span><b>{profile.followers.toLocaleString()}</b> Followers</span>}
          {profile.following != null && <span><b>{profile.following.toLocaleString()}</b> Following</span>}
          {profile.created && <span>Joined {profile.created}</span>}
        </div>
        <div className="person-views"><button className="link-btn" onClick={()=>navigate({section:'avatar',user:profile.id})}><TShirt/>Avatar</button>
          <button className="link-btn" onClick={()=>navigate({section:'communities',user:profile.id})}><UsersThree/>Communities</button></div>
        {profile.description && <p className="person-bio">{profile.description}</p>}
        <ProfileGames person={profile} pick={pick}/>
      </>}
      {!target.user && <>
        <Pins pinned={pinned} visit={visit}/>
        {pinned.error ? <p role="alert">{pinned.error}</p> : !pinned.list.length &&
          <p className="empty">{pinned.loading ? 'Loading pinned profiles…' : 'Look up a Roblox username or ID. Pin a profile to show it on Home.'}</p>}
      </>}
    </div>
  </div>
}

function useConnections(user?:string) {
  const [rows,setRows] = useState<Person[]>([])
  const [loading,setLoading] = useState(!!user)
  const [error,fail] = useState('')
  const [needsLogin,requireLogin] = useState(false)
  const login = useRef(()=>{})
  useEffect(()=>{
    if (!user) return
    const interval = 180000
    const profiles = new Map<string,Person>()
    let active = true
    let busy = false
    let timer = 0
    let due = 0
    let shown: string | undefined
    let cached = Promise.resolve()
    async function display(values:string[]) {
      const ids = [...new Set(values)]
      const key = ids.join(',')
      if (!active || key === shown) return
      const missing = ids.filter(id=>!profiles.has(id))
      let next = 0
      let incomplete = false
      async function resolveBatch() {
        while (active && next < missing.length) {
          const batch = missing.slice(next,next+40)
          next += 40
          try {
            const people = await invoke<Person[]>('profiles',{ids:batch})
            for (const person of people) profiles.set(person.id,person)
          } catch {incomplete = true}
        }
      }
      await Promise.all([resolveBatch(),resolveBatch()])
      if (!active) return
      if (incomplete) fail('Some profiles could not be loaded. Refresh to try again.')
      shown = incomplete ? undefined : key
      setRows(ids.map(id=>profiles.get(id) ?? {id,displayName:'Roblox user '+id,name:''}))
    }
    async function refresh(interactive:boolean) {
      if (!active || busy || (!interactive && document.hidden)) return
      window.clearTimeout(timer)
      busy = true
      setLoading(true)
      fail('')
      try {
        const ids = await invoke<string[]|null>('sync_connections',{user,interactive})
        await cached
        if (!active) return
        requireLogin(ids === null)
        if (ids !== null) await display(ids)
      } catch (err) {
        if (active) fail(errorText(err))
      } finally {
        if (active) {
          busy = false
          setLoading(false)
          due = Date.now()+interval
          timer = window.setTimeout(()=>void refresh(false),interval)
        }
      }
    }
    const resume = () => {if (Date.now() >= due) void refresh(false)}
    login.current = ()=>void refresh(true)
    async function open() {
      const ids = await invoke<string[]>('connections',{user}).catch(()=>[])
      if (!active) return
      cached = display(ids)
      document.addEventListener('visibilitychange',resume)
      window.addEventListener('focus',resume)
      void refresh(false)
    }
    void open()
    return ()=>{
      active = false
      window.clearTimeout(timer)
      document.removeEventListener('visibilitychange',resume)
      window.removeEventListener('focus',resume)
    }
  },[user])
  return {rows,loading,error,needsLogin,login:()=>login.current()}
}

function ConnectionGrid({people,visit,term}:{people:Person[];visit:(id:string)=>void;term:string}) {
  const [page,changePage] = useState(0)
  const size = 12
  const pages = Math.ceil(people.length/size)
  const current = Math.min(page,Math.max(0,pages-1))
  useEffect(()=>changePage(0),[term])
  return <>
    {pages > 1 && <div className="connection-pages">
      <button className="bare" aria-label="Previous connections" disabled={!current} onClick={()=>changePage(current-1)}><CaretLeft/></button>
      <span aria-live="polite">{current+1} / {pages}</span>
      <button className="bare" aria-label="Next connections" disabled={current+1>=pages} onClick={()=>changePage(current+1)}><CaretRight/></button>
    </div>}
    <div className="connection-grid">
      {people.slice(current*size,(current+1)*size).map(person=>
        <button key={person.id} onClick={()=>visit(person.id)} className="connection-card">
          <span className="avatar"><Headshot id={person.id}/></span>
          <span><strong>{person.displayName || person.name}</strong><small>{person.name ? '@'+person.name : 'ID '+person.id}</small></span>
          <CaretRight size={15}/>
        </button>)}
    </div>
  </>
}

function Connections({pinned,navigate,layout,account,switchProfile}:Props) {
  const [filter,change] = useState('')
  const saved = profilePins(layout,account?.id)
  const term = filter.trim().toLowerCase().replace(/^@/,'')
  const connections = useConnections(account?.id)
  const matches = (p:Person) => [p.displayName,p.name,p.id].some(s => s.toLowerCase().includes(term))
  const members = pinned.list.filter(matches)
  const friends = connections.rows.filter(matches)
  const search = account ? 'Search connections and pins' : 'Search saved profiles'
  function find(user?:string) {navigate({section:'people',user})}
  return <div className="connections scroll">
    <div className="connections-tools">
      <label className="search-field"><MagnifyingGlass size={17}/>
        <input aria-label={search} placeholder={search} value={filter} onChange={e=>change(e.target.value)}/>
        {filter && <button aria-label="Clear search" className="bare" onClick={()=>change('')}><X/></button>}
      </label>
    </div>
    {pinned.error && <p className="social-error" role="alert">{pinned.error}</p>}
    <AccountSummary account={account} visit={()=>find(account?.id)} switchProfile={switchProfile}/>
    {account && <section className="synced-connections" aria-label="Roblox connections" aria-busy={connections.loading}>
      <div className="sync-heading">
        <h3>Roblox connections{connections.rows.length > 0 && <small>{connections.rows.length.toLocaleString()}</small>}</h3>
        {connections.needsLogin ? <p>
          <button className="connection-login" disabled={connections.loading} onClick={connections.login}>Sign in on Roblox</button>
          {' '}to update connections. This PC remembers your sign-in.
        </p> : connections.loading && !connections.rows.length ? <p role="status">Loading connections…</p> :
          !connections.rows.length && !connections.error && <p>No connections on Roblox yet.</p>}
      </div>
      {connections.error && <p className="social-error" role="alert">{connections.error}</p>}
      {friends.length ? <ConnectionGrid people={friends} visit={find} term={term}/> :
        term && !connections.loading && !!connections.rows.length && !members.length && <p className="empty">No matching connections or pins</p>}
    </section>}
    {!!saved.length && (!term || !!members.length) && <div className="pinned-caption"><h3>Pinned on this PC</h3><small>{saved.length}</small>
      <button className="link-btn" onClick={()=>find(filter.trim() || undefined)}><UserPlus size={16}/>Add profile</button></div>}
    {pinned.loading && !members.length ? <p className="empty">Loading profiles…</p> :
      members.length ? <div className="connection-grid">
        {members.map(person=><button key={person.id} onClick={()=>find(person.id)} className="connection-card">
          <span className="avatar">{person.image ? <img alt="" src={person.image}/> : <User size={28}/>}</span>
          <span><strong>{person.displayName}</strong><small>@{person.name}</small></span>
          <CaretRight size={15}/>
        </button>)}
      </div> :
      !pinned.error && !connections.rows.length && <div className="connections-empty">
        <div className="people-art"><User size={24}/><Users size={34}/><User size={24}/></div>
        <h3>{term ? 'No saved profiles found' : 'No pinned profiles yet'}</h3>
        <p>{term ? 'Look up this username on Roblox.' : 'Find someone by username or ID to pin them here.'}</p>
        <button className="profile-action primary-social" onClick={()=>find(filter.trim() || undefined)}>
          <UserPlus size={17}/>{term ? 'Search Roblox' : 'Add your first profile'}
        </button>
      </div>}
  </div>
}

export default function Friends(props:Props) {
  const {target,navigate,openClient,installed,localUser} = props
  const [revision,reload] = useState(0)
  const [key,title] = sections.find(([id])=>id===target.section) || sections[0]
  const targetId = target.user || localUser || props.pinned.list[0]?.id
  const index = sections.findIndex(([id])=>id===key)
  function choose(section:string) {
    const user = ['avatar','communities'].includes(section) ? targetId : undefined
    navigate({section,user})
  }
  return <main className="social">
    <nav className="social-nav scroll" aria-label="Friends sections">
      <h2>Friends</h2>
      <div className="social-index">
        <span className="section-cursor" style={{transform:'translateY(calc('+index+' * (100% + 4px)))'}}/>
        {sections.map(([id,label,Icon]) => <button key={id} aria-current={id === key ? 'page' : undefined} onClick={()=>choose(id)}>
          <Icon size={17}/>{label}
        </button>)}
      </div>
      <div className="open-client">
        <p>Open Roblox for friend requests and messages.</p>
        <button disabled={props.busy} onClick={openClient}><GameController size={17}/>{!installed ? 'Install Roblox' : 'Open Roblox'}</button>
      </div>
    </nav>
    <div className="social-content">
      <div className="social-heading">
        <h2 key={key}>{title}</h2>
        <button className="social-icon refresh-social" aria-label="Refresh" title="Refresh" onClick={()=>{
          if (key === 'connections') props.pinned.refresh()
          reload(revision+1)
        }}><ArrowClockwise/></button>
      </div>
      <div key={key + revision} className="social-page">
        {key === 'connections' ? <Connections key={props.account?.id} {...props}/> :
          key === 'people' ? <People {...props}/> :
          key === 'shop' ? <Marketplace/> :
          <PublicView section={key} user={targetId} onUser={user=>navigate({section:key,user})}
            profile={user=>navigate({section:'people',user})}/>}
      </div>
    </div>
  </main>
}
