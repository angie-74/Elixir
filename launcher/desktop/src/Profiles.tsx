import {useCallback, useEffect, useLayoutEffect, useRef, useState} from 'react'
import {ArrowClockwise, CaretDown, Check, GameController, User, UserPlus, X} from '@phosphor-icons/react'
import {host,type Data} from './bridge'
import {invoke} from '@tauri-apps/api/core'
import './profiles.css'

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

function Headshot({id}:{id?:string}) {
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

type Account = {
  id:string
  displayName:string
  username:string
  status:'open'|'in-game'|'saved'
}
type Directory = {accounts:Account[];activeProfile:Account|null;signedInId?:string}

const accountName = (row:Account) => row.displayName || row.username || 'Roblox user ' + row.id

export function useAccounts(state:Data) {
  const [directory,set] = useState<Directory>({accounts:[],activeProfile:null})
  const [choice,setChoice] = useState('')
  const [saving,setSaving] = useState(false)
  const [selectionError,setSelectionError] = useState('')
  const revision = useRef(0)
  const choose = useCallback(async (id:string) => {
    ++revision.current
    setSaving(true)
    setSelectionError('')
    try {
      await host('select-profile',{id})
      setChoice(id)
      return true
    } catch (err) {
      setSelectionError(err instanceof Error ? err.message : String(err))
      return false
    } finally {
      ++revision.current
      setSaving(false)
    }
  },[])
  const [error,fail] = useState('')
  const [open,show] = useState(false)
  useEffect(() => {if (!open) setSelectionError('')},[open])
  const reading = useRef(false)
  const refresh = useCallback(async () => {
    if (reading.current) return
    reading.current = true
    const started = revision.current
    try {
      const reply = await host('accounts')
      const accounts:Account[] = Array.isArray(reply.accounts) ? reply.accounts : []
      set({accounts,activeProfile:reply.activeProfile ?? null,signedInId:reply.signedInId})
      if (started === revision.current && typeof reply.profileChoice === 'string') setChoice(reply.profileChoice)
      fail('')
    } catch (err) {fail(err instanceof Error ? err.message : String(err))}
    finally {reading.current=false}
  },[])
  const ready = !!state.config
  const live = state.activeProfile as Account | null | undefined
  useEffect(() => {
    if (!ready) return
    void refresh()
    const onFocus = () => {void refresh()}
    window.addEventListener('focus',onFocus)
    const timer = (state.running || open) && window.setInterval(onFocus,4000)
    return () => {window.removeEventListener('focus',onFocus); if (timer) window.clearInterval(timer)}
  },[ready,state.running,open,live?.id,refresh])
  const rows = directory.accounts
  const signed = rows.find(row=>row.id === directory.signedInId)
  const selected = choice ? rows.find(row=>row.id === choice) : signed || live || directory.activeProfile || undefined
  const unavailable = !!choice && !selected
  return {rows,selected,choice,choose,open,show,refresh,error,selectionError,saving,unavailable,signedId:directory.signedInId}
}

type Profiles = ReturnType<typeof useAccounts>
type Props = {profiles:Profiles;state:Data;play:()=>void;add:()=>void}

export default function ProfilesMenu({profiles,state,play,add}:Props) {
  const {selected,open,show,rows,choose,signedId,refresh,error,selectionError,saving,unavailable} = profiles
  const anchor = useRef<HTMLButtonElement>(null)
  const panel = useRef<HTMLDialogElement>(null)
  const installed = !!state.config?.installed?.version_name
  const name = selected ? accountName(selected) : rows.length || unavailable ? 'Choose profile' : 'Profiles'
  useLayoutEffect(()=>{
    if (!open) return
    const box = panel.current!
    const trigger = anchor.current!
    function place() {
      const pos = trigger.getBoundingClientRect()
      box.style.left = Math.max(12,Math.min(window.innerWidth-box.offsetWidth-12,pos.right-box.offsetWidth))+'px'
      box.style.top = pos.bottom+9+'px'
    }
    box.showModal()
    place()
    const watcher = new ResizeObserver(place)
    watcher.observe(trigger)
    window.addEventListener('resize',place)
    const active = box.querySelector<HTMLElement>('[aria-pressed=true]')
    active?.focus({preventScroll:true})
    active?.scrollIntoView({block:'nearest'})
    return () => {
      watcher.disconnect()
      window.removeEventListener('resize',place)
      box.close()
    }
  },[open])
  async function selectProfile(id:string) {
    if (saving || !await choose(id)) return
    show(false)
  }
  return <>
    <button ref={anchor} className="pill profile" aria-haspopup="dialog" aria-expanded={open}
      title={selected?.username ? '@'+selected.username : 'Roblox profiles'} aria-label="Roblox profiles" onClick={()=>show(true)}>
      <span className="profile-picture"><Headshot key={selected?.id} id={selected?.id}/></span>
      <b>{name}</b><CaretDown size={12}/>
    </button>
    {open && <dialog className="profile-menu" aria-label="Roblox profiles" ref={panel} aria-busy={saving}
      onCancel={e=>{e.preventDefault();if (!saving) show(false)}} onClick={e=>{if (!saving && e.target===panel.current) show(false)}}>
      <div className="profile-sheet">
        <div className="profile-heading">
          <h2>Roblox profiles</h2>
          <button className="bare" aria-label="Refresh profiles" onClick={refresh}><ArrowClockwise/></button>
          <button className="bare" disabled={saving} aria-label="Close profiles" onClick={()=>show(false)}><X/></button>
        </div>
        <div className="profile-rows scroll">
          {rows.map(row=>{
            const status = row.status === 'in-game' ? 'In game' : row.status === 'open' ? 'Open' : row.id===signedId ? 'Signed in' : ''
            return <button key={row.id} disabled={saving} aria-pressed={selected?.id===row.id} onClick={()=>selectProfile(row.id)}>
              <span className="profile-picture"><Headshot id={row.id}/></span>
              <span className="profile-label"><strong>{accountName(row)}</strong>
                {row.username && <small>@{row.username}</small>}
              </span>
              {status && <small>{status}</small>}
              {selected?.id===row.id && <Check/>}
            </button>
          })}
          {installed && <button className="profile-add" disabled={saving || state.busy} onClick={()=>{show(false);add()}}>
            <UserPlus size={19}/>{rows.length || state.running ? 'Sign in with another account' : 'Sign in with Roblox'}
          </button>}
        </div>
        {selectionError || error || unavailable ?
          <p role="alert">{selectionError || error || 'That account is unavailable. Select another profile.'}</p> :
          !rows.length && <p>Sign in through Roblox to add an account here.</p>}
        {(selected || !installed || rows.length > 0 || state.running) && <div className="profile-actions">
          <button className="profile-play" disabled={saving || state.busy || unavailable}
            onClick={()=>{show(false);play()}}><GameController size={17}/>{installed ? 'Open Roblox' : 'Install Roblox'}</button>
        </div>}
      </div>
    </dialog>}
  </>
}
