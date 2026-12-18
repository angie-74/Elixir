import {useEffect, useRef, useState} from 'react'
import {ArrowClockwise, ArrowSquareOut, CaretRight, GameController, Play, X} from '@phosphor-icons/react'
import {Select} from './Settings'
import {catalog, categories, openLink, type ChartCategory, type CatalogGame, type Data} from './bridge'
import {Cover, Metrics, SearchField, useCover} from './Games'
import './catalog.css'

type PickGame = (game:CatalogGame)=>void
type Results = {term:string; list:CatalogGame[]; error?:string}
const cache = new Map<string,{until:number;list:Promise<CatalogGame[]>}>()

const popular = {id:'top-playing-now',name:'Top Playing Now'}
const cacheKey = (term:string,category:string) => term ? 'query:' + term.toLowerCase() : category

function request(term:string, refresh:boolean, category:string) {
  const key = cacheKey(term,category)
  const hit = cache.get(key)
  if (hit && hit.until > Date.now()) return hit.list
  const list = catalog(term,refresh,category).catch(error => {
    if (cache.get(key)?.list === list) cache.delete(key)
    throw error
  })
  if (cache.size >= 10) cache.delete(cache.keys().next().value!)
  cache.set(key,{until:Date.now()+90000,list})
  return list
}

function useCatalog(query:string,category=popular.id) {
  const term = query.trim()
  const key = cacheKey(term,category)
  const [attempt, retry] = useState(0)
  const [result, set] = useState<Results & {key:string}>()
  useEffect(() => {
    let active = true
    const timer = window.setTimeout(async () => {
      try {
        const list = await request(term,attempt > 0,category)
        if (active) set({key,term,list})
      } catch (error) {
        if (active) set({key,term,list:[],error:error instanceof Error ? error.message : String(error)})
      }
    },term ? 320 : 0)
    return () => {active=false; window.clearTimeout(timer)}
  },[term,attempt,category,key])
  return {
    result:result?.key === key ? result : undefined,
    reload:() => {cache.delete(key); set(undefined); retry(a => a+1)}
  }
}

export function GameList({result,pick,limit,reload}:{result?:Results;pick:PickGame;limit?:number;reload:()=>void}) {
  if (!result) return <div className="catalog-grid loading-games" role="status" aria-label="Loading games">
    {Array.from({length:7},(_,i) => <span key={i}/>)}
  </div>
  if (result.error || !result.list.length) return <div className="catalog-empty" role="status">
    {result.error || !result.term ? <>
      <GameController size={24}/><span>{result.error || 'No games available right now.'}</span>
      <button className="link-btn" onClick={reload}><ArrowClockwise/>Try again</button>
    </> : <>No games found for “{result.term}”.</>}
  </div>
  return <div className="catalog-grid">
    {result.list.slice(0,limit).map((game,i) =>
      <button className="catalog-card" key={game.universe} title={game.title} aria-label={game.title}
        onClick={() => pick(game)} style={{animationDelay:Math.min(i,8)*22+'ms'}}>
        <Cover game={game}/>
        <strong>{game.title}</strong>
        <Metrics stats={game} fallback={game.creator}/>
      </button>
    )}
  </div>
}

export function ChartShelf({pick,explore}:{pick:PickGame;explore:()=>void}) {
  const {result,reload} = useCatalog('')
  return <section className="chart-shelf">
    <div className="section-head">
      <h2>Top Playing Now</h2>
      <button className="link-btn" onClick={explore}>Browse charts <CaretRight/></button>
    </div>
    <GameList result={result} reload={reload} pick={pick} limit={7}/>
  </section>
}

function ChartRow({category,pick,choose}:{category:ChartCategory;pick:PickGame;choose:()=>void}) {
  const {result,reload} = useCatalog('',category.id)
  return <section className="chart-row">
    <h2><button onClick={choose}>{category.name} <CaretRight size={15} weight="bold"/></button></h2>
    <GameList result={result} reload={reload} pick={pick} limit={6}/>
  </section>
}

function ChartResults({query,category,pick,revision}:{query:string;category:ChartCategory;pick:PickGame;revision:number}) {
  const {result,reload} = useCatalog(query,category.id)
  const seen = useRef(revision)
  useEffect(() => {
    if (seen.current === revision) return
    seen.current = revision
    reload()
  },[revision])
  return <>
    <h2>{query.trim() ? 'Search results' : category.name}</h2>
    <GameList result={result} reload={reload} pick={pick}/>
  </>
}

export function Charts({pick,query,change}:{pick:PickGame;query:string;change:(text:string)=>void}) {
  const [groups,setGroups] = useState<ChartCategory[]>([popular])
  const [category,choose] = useState('all')
  const [revision,refresh] = useState(0)
  const body = useRef<HTMLDivElement>(null)
  useEffect(() => {
    let active = true
    categories().then(items => {
      if (active && items?.length) setGroups([popular,...items.filter(item=>item.id!==popular.id)])
    }).catch(() => {})
    return () => {active=false}
  },[revision])
  useEffect(() => {body.current?.scrollTo({top:0,behavior:'instant'})},[query,category])
  function select(id:string) {
    change('')
    choose(id)
  }
  const audience = groups.find(group=>group.id === category)
  const overview = !query.trim() && !audience
  return <main className="subpage charts">
    <div className="page-head">
      <h1>Charts</h1>
      <SearchField placeholder="Search Roblox games" value={query} onChange={change}/>
      <button className="refresh-games" title="Refresh games" aria-label="Refresh games" onClick={() => {
        if (overview) groups.forEach(group=>cache.delete(group.id))
        refresh(value=>value+1)
      }}><ArrowClockwise/></button>
    </div>
    <div className="chart-filters">
      <Select label="Chart category" value={category} options={[{id:'all',name:'All charts'},...groups]}
        onChange={select} disabled={!!query.trim()}/>
      {query.trim() ? <button className="link-btn" onClick={()=>change('')}>Clear search <X/></button>
        : audience && <button className="link-btn" onClick={()=>select('all')}>All charts <CaretRight/></button>}
    </div>
    <div className="scroll panel-body" ref={body}>
      {overview ? groups.map(group=><ChartRow key={group.id + revision} category={group} pick={pick} choose={()=>select(group.id)}/>) :
        <ChartResults query={query} category={audience || popular} pick={pick} revision={revision}/>}
    </div>
  </main>
}

export function GameDetails({game,state,close,play}:{
  game:CatalogGame;state:Data;close:()=>void;play:()=>void
}) {
  const banner = useCover(game,'banner')
  const icon = useCover(game,'icon')
  return <article className="experience">
    <div className="experience-banner">
      {(banner || icon) && <img src={banner || icon || undefined} alt="" className={banner ? '' : 'muted-image'}/>}
      <button aria-label="Close game details" className="round-btn" onClick={close}><X size={18}/></button>
    </div>
    <div className="experience-info">
      <h2>{game.title}</h2>
      {game.creator && <small>By {game.creator}</small>}
      <Metrics stats={game}/>
      {game.description && <p className="scroll">{game.description}</p>}
      <div className="hero-actions">
        <button className="play-button" disabled={state.busy} onClick={play}>
          <Play size={18} weight="fill"/>{state.busy ? 'Working…' : state.config.installed?.version_name ? 'Play' : 'Install & play'}
        </button>
        <button className="link-btn" onClick={() => openLink('https://www.roblox.com/games/'+game.place)}>
          Roblox <ArrowSquareOut size={17}/>
        </button>
      </div>
    </div>
  </article>
}
