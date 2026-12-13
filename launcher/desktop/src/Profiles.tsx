import {useCallback, useEffect, useLayoutEffect, useRef, useState} from 'react'
import {ArrowClockwise, CaretDown, Check, GameController, User, UserCircle, UserPlus, X} from '@phosphor-icons/react'
import {host,type Data} from './bridge'
import {Headshot} from './Friends'
import './profiles.css'

export type Account = {
  id:string
  displayName:string
  username:string
  status:'open'|'in-game'|'saved'
}
type Directory = {accounts:Account[];activeProfile:Account|null;signedInId?:string}

export const accountName = (row:Account) => row.displayName || row.username || 'Roblox user ' + row.id

export function useAccounts(state:Data) {
  const [directory,set] = useState<Directory>({accounts:[],activeProfile:null})
  const [choice,choose] = useState('auto')
  const [error,fail] = useState('')
  const [open,show] = useState(false)
  const reading = useRef(false)
  const refresh = useCallback(async () => {
    if (reading.current) return
    reading.current = true
    try {
      const reply = await host('accounts')
      const accounts:Account[] = Array.isArray(reply.accounts) ? reply.accounts : []
      set({accounts,activeProfile:reply.activeProfile ?? null,signedInId:reply.signedInId})
      choose(old => old === 'local' || old === 'auto' || accounts.some(p => p.id === old) ? old : 'auto')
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
  const current = live || directory.activeProfile || signed
  const selected = choice === 'auto' ? current : rows.find(row=>row.id === choice)
  return {rows,selected,choice,choose,open,show,refresh,error,signedId:directory.signedInId}
}

type Profiles = ReturnType<typeof useAccounts>
type Props = {switchView:()=>void;profiles:Profiles;state:Data;view:()=>void;play:()=>void;add:()=>void}

export default function ProfilesMenu({profiles,state,view,play,add,switchView}:Props) {
  const {selected,choice,open,show,rows,choose,signedId,refresh,error} = profiles
  const anchor = useRef<HTMLButtonElement>(null)
  const panel = useRef<HTMLDialogElement>(null)
  const installed = !!state.config?.installed?.version_name
  const name = selected ? accountName(selected) : choice === 'local' ? 'Local profile' : rows.length ? 'Choose profile' : 'Profiles'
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
    box.querySelector<HTMLElement>('[aria-pressed=true]')?.focus({preventScroll:true})
    return () => {
      watcher.disconnect()
      window.removeEventListener('resize',place)
      box.close()
    }
  },[open])
  function selectProfile(id:string) {
    choose(id)
    switchView()
    show(false)
  }
  return <>
    <button ref={anchor} className="pill profile" aria-haspopup="dialog" aria-expanded={open}
      title="Roblox profiles" aria-label="Roblox profiles" onClick={()=>show(true)}>
      <span><Headshot key={selected?.id} id={selected?.id}/></span>
      <b>{name}</b><CaretDown size={12}/>
    </button>
    {open && <dialog className="profile-menu" aria-label="Roblox profiles" ref={panel}
      onCancel={e=>{e.preventDefault();show(false)}} onClick={e=>{if (e.target===panel.current) show(false)}}>
      <div className="profile-sheet">
        <div className="profile-heading">
          <h2>Roblox profiles</h2>
          <button className="bare" aria-label="Refresh profiles" onClick={refresh}><ArrowClockwise/></button>
          <button className="bare" aria-label="Close profiles" onClick={()=>show(false)}><X/></button>
        </div>
        <p>Choose whose profile and pinned connections to show.</p>
        <div className="profile-rows scroll">
          <button aria-pressed={choice==='auto'} onClick={()=>selectProfile('auto')}><UserCircle size={21}/>Follow active account{choice==='auto' && <Check/>}</button>
          {rows.map(row=>{
            const status = row.status === 'in-game' ? 'In game' : row.status === 'open' ? 'Open' : row.id===signedId ? 'Signed in' : 'Saved'
            return <button key={row.id} aria-pressed={choice===row.id} onClick={()=>selectProfile(row.id)}>
              <span className="profile-picture"><Headshot id={row.id}/></span>
              <span className="profile-label"><strong>{accountName(row)}</strong>
                {row.username && <small>@{row.username}</small>}
              </span>
              <small>{status}</small>
              {choice===row.id && <Check/>}
            </button>
          })}
          <button aria-pressed={choice==='local'} onClick={()=>selectProfile('local')}><User size={19}/>Local profile{choice==='local' && <Check/>}</button>
        </div>
        {error ? <p role="alert">{error}</p> : !rows.length && <p>Sign in through Roblox to add an account here.</p>}
        {selected && <button className="profile-view" onClick={()=>{show(false);view()}}>View profile</button>}
        {installed && <button className={rows.length && !state.running ? 'profile-view' : 'profile-play'}
          disabled={state.busy} onClick={()=>{show(false);add()}}>
          <UserPlus size={17}/>{rows.length || state.running ? 'Sign in with another account' : 'Sign in with Roblox'}
        </button>}
        {(!installed || (rows.length > 0 && !state.running)) && <button className="profile-play" disabled={state.busy}
          onClick={()=>{show(false);play()}}><GameController size={17}/>{installed ? 'Choose account to play' : 'Install Roblox'}</button>}
      </div>
    </dialog>}
  </>
}
