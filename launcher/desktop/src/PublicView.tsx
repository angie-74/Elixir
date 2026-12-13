import {useEffect, useLayoutEffect, useRef, useState} from 'react'
import {invoke} from '@tauri-apps/api/core'
import {ArrowClockwise, ArrowLeft, CaretRight, MagnifyingGlass, TShirt, UsersThree, X} from '@phosphor-icons/react'
import {SearchField} from './Games'
import {Select, Toggle} from './Settings'

type Item = {id:string;name:string;kind:string;creator?:string;price?:number|null}
type Appearance = {image?:string;items:Item[]}
type Community = {id:string;name:string;role:string;members?:number;description?:string}
type Picture = {id:string;image:string}

const images = new Map<string,string>()
const describe = (err:unknown) => err instanceof Error ? err.message : String(err)

function usePictures(items:{id:string}[],command:'community_images'|'item_images') {
  const ids = [...new Set(items.map(item=>item.id))].join(',')
  const [,refresh] = useState(0)
  useEffect(() => {
    if (!ids) return
    let current = true
    const missing = ids.split(',').filter(id=>!images.has(command+id))
    async function load() {
      for (let i=0; i<missing.length && current; i+=20) {
        try {
          const results = await invoke<Picture[]>(command,{ids:missing.slice(i,i+20)})
          for (const row of results) {
            if (images.size >= 120) images.delete(images.keys().next().value!)
            images.set(command+row.id,row.image)
          }
          if (current) refresh(value=>value+1)
        } catch {
          return
        }
      }
    }
    void load()
    return () => {current=false}
  },[command,ids])
  return (id:string) => images.get(command+id)
}

function Price({item}:{item:Item}) {
  const price = item.price
  if (price == null) return <span>{price === null ? 'Off sale' : item.kind.replace(/([a-z])([A-Z])/g,'$1 $2')}</span>
  return <span>{price === 0 ? 'Free' : price.toLocaleString() + ' Robux'}</span>
}

function Inspect({item,src,close}:{item:Item;src?:string;close:()=>void}) {
  const panel = useRef<HTMLDialogElement>(null)
  useLayoutEffect(()=>{
    const box = panel.current!
    box.showModal()
    return ()=>box.close()
  },[])
  return <dialog aria-label={item.name} ref={panel} className="asset-dialog"
    onCancel={close} onClick={event=>{if (event.target===panel.current) close()}}>
    <article>
      <button className="social-icon" aria-label="Close item" onClick={close}><X/></button>
      <div className="asset-image">{src ? <img alt="" src={src}/> : <TShirt size={58}/>}</div>
      <h2>{item.name}</h2>
      {item.creator && <p>By {item.creator}</p>}
      <div className="asset-meta">
        {item.price !== undefined && <small>{item.kind}</small>}
        <Price item={item}/>
        <small className="asset-id">ID {item.id}</small>
      </div>
    </article>
  </dialog>
}

function Items({rows}:{rows:Item[]}) {
  const [item,pick] = useState<Item>()
  const picture = usePictures(rows,'item_images')
  return <div className="asset-list">
    {rows.map((row,i)=><button key={row.id} aria-label={row.name} title={row.name} className="asset-card"
      style={{animationDelay: Math.min(7,i)*20+'ms'}} onClick={()=>pick(row)}>
      <span className="asset-image">{picture(row.id) ? <img alt="" src={picture(row.id)}/> : <TShirt size={26}/>}</span>
      <strong>{row.name}</strong><Price item={row}/>
    </button>)}
    {item && <Inspect item={item} src={picture(item.id)} close={()=>pick(undefined)}/>}
  </div>
}

function Loading({message}:{message:string}) {
  return <div role="status" className="social-loading"><ArrowClockwise className="spinner" size={18}/>{message}</div>
}

export function Marketplace() {
  const [text,type] = useState('')
  const [query,search] = useState('')
  const [sale,filter] = useState(false)
  const [sort,choose] = useState('rank')
  const [items,set] = useState<Item[]>()
  const [error,fail] = useState('')
  const term = text.trim()
  useEffect(()=>{
    let current = true
    const timer = setTimeout(async ()=>{
      try {
        const result = await invoke<Item[]>('marketplace',{query:term})
        if (current) {set(result); fail(''); search(term)}
      } catch(err) {
        if (current) {fail(describe(err)); search(term)}
      }
    },term ? 350 : 0)
    return ()=>{current=false; clearTimeout(timer)}
  },[term])
  const visible = items?.filter(i=>!sale || i.price != null) ?? []
  if (sort !== 'rank') visible.sort((a,b)=>{
    if (a.price == null) return b.price == null ? 0 : 1
    if (b.price == null) return -1
    return (a.price-b.price) * (sort === 'asc' ? 1 : -1)
  })
  return <div className="market">
    <div className="market-controls">
      <SearchField placeholder="Search Marketplace" value={text} onChange={type}/>
      <Select label="Order items" value={sort} onChange={choose}
        options={[{id:'rank',name:term ? 'Relevance' : 'Popular'}, {id:'asc',name:'Lowest price'}, {id:'desc',name:'Highest price'}]}/>
    </div>
    <div className="market-filters">
      <h3>{term ? 'Search results' : 'Popular this week'}</h3>
      <label><Toggle label="For sale only" checked={sale} onChange={filter}/>For sale only</label>
    </div>
    <div className="market-body scroll" key={term + sort + sale}>
      {query!==term || (!items && !error) ? <Loading message="Loading items…"/> :
        error ? <p role="alert" className="social-error">{error}</p> :
        visible.length ? <Items rows={visible}/> : <p className="empty">No matching items.</p>}
    </div>
  </div>
}

function Groups({rows}:{rows:Community[]}) {
  const [count,more] = useState(20)
  const [selected,select] = useState('')
  const visible = rows.slice(0,count)
  const picture = usePictures(visible,'community_images')
  return <div className="community-list">
    {visible.map(row => <div className="community" key={row.id}>
      <button onClick={()=>select(selected===row.id ? '' : row.id)} aria-expanded={selected===row.id}>
        <span className="community-logo">{picture(row.id) ? <img src={picture(row.id)} alt=""/> : <UsersThree size={24}/>}</span>
        <span className="community-text"><strong>{row.name}</strong><small>{row.role || 'Member'}</small></span>
        {row.members!=null && <small>{row.members.toLocaleString()} members</small>}<CaretRight size={16}/>
      </button>
      {selected===row.id && <p>{row.description || 'Community ID ' + row.id}</p>}
    </div>)}
    {count < rows.length && <button className="link-btn" onClick={()=>more(count+20)}>Show more</button>}
    {!rows.length && <p className="empty">No public communities found.</p>}
  </div>
}

export function PublicView({section,user,onUser,profile}:{
  section:'avatar'|'communities';user?:string;onUser:(user:string)=>void;profile:(user:string)=>void
}) {
  const [text,type] = useState('')
  const [groups,setGroups] = useState<Community[]>()
  const [look,setLook] = useState<Appearance>()
  const [error,fail] = useState('')
  const [pending,wait] = useState(false)
  const [revision,retry] = useState(0)
  useEffect(()=>{
    let active = true
    fail('')
    setGroups(undefined)
    setLook(undefined)
    if (user) {
      wait(true)
      const request = section === 'avatar' ? invoke<Appearance>('avatar',{user}).then(look=>{if (active) setLook(look)})
        : invoke<Community[]>('communities',{user}).then(groups=>{if (active) setGroups(groups)})
      request.catch(err=>{if (active) fail(describe(err))}).finally(()=>{if (active) wait(false)})
    }
    return ()=>{active=false}
  },[section,user,revision])
  return <div className="public-panel">
    <form className="profile-search" onSubmit={event=>{
      event.preventDefault()
      if (!text.trim()) return
      if (text.trim() === user) retry(n=>n+1)
      else onUser(text.trim())
      type('')
    }}>
      <label className="search-field"><MagnifyingGlass size={17}/>
        <input placeholder="Username or user ID" aria-label="Username or user ID" value={text}
          maxLength={32} onChange={event=>type(event.target.value)}/>
      </label>
      <button type="submit" disabled={!text.trim()}>Look up</button>
    </form>
    <div className="scroll public-body" key={user}>
      {user && <button className="link-btn" onClick={()=>profile(user)}><ArrowLeft/>Profile · {user}</button>}
      {!user ? <div className="connections-empty">
        {section === 'avatar' ? <TShirt size={38}/> : <UsersThree size={38}/>}
        <h3>{section==='avatar' ? 'See what someone is wearing' : 'Browse memberships'}</h3>
        <p>Enter a Roblox username or ID to view their public {section === 'avatar' ? 'avatar' : 'communities'}.</p>
      </div> : pending ? <Loading message="Loading profile…"/> :
        error ? <p className="social-error" role="alert">{error}</p> :
        groups ? <Groups rows={groups}/> : look && <div className="outfit">
          <div className="outfit-preview">{look.image ? <img src={look.image} alt="Roblox avatar"/> : <p className="empty">Avatar preview unavailable.</p>}</div>
          <div className="worn"><h3>Currently wearing</h3>
            {look.items.length ? <Items rows={look.items}/> : <p>No public items.</p>}
          </div>
        </div>}
    </div>
  </div>
}
