import {useEffect, useRef, useState, type ReactNode} from 'react'
import {ArrowClockwise, ArrowRight, ArrowSquareOut, CaretLeft, CaretRight, Clock, GameController, GearSix, ThumbsUp, Users,
  Info, Play, Timer, Trash, User, X, MagnifyingGlass, CalendarBlank, ArrowsDownUp} from '@phosphor-icons/react'
import {artwork, confirmAction, openLink, gameStats, type Data, type Game, type GameStats, type Experience} from './bridge'
import {Stories} from './News'
import type {Story} from './bridge'

type GamesProps = {
  games: Game[]
  state: Data
  go: (page:string) => void
  send: (action:string, extra?:Data) => Promise<void>
  select: (id:string) => void
}

export function useCover(game:Experience | undefined, kind:'icon' | 'banner') {
  const [url, set] = useState<string | null>(null)
  useEffect(() => {
    set(null)
    if (!game) return
    let current = true
    artwork(game, kind).then(src => { if (current) set(src) })
    return () => { current = false }
  }, [game?.place, game?.universe, kind])
  return url
}

export function Cover({game}: {game:Experience}) {
  const ref = useRef<HTMLSpanElement>(null)
  const [visible, setVisible] = useState(false)
  useEffect(() => {
    const observer = new IntersectionObserver(entries => {
      if (entries.some(e => e.isIntersecting)) {
        setVisible(true)
        observer.disconnect()
      }
    }, {rootMargin:'180px'})
    observer.observe(ref.current!)
    return () => observer.disconnect()
  }, [])
  const icon = useCover(visible ? game : undefined, 'icon')
  return <span className="cover" ref={ref}>
    {icon ? <img alt="" draggable={false} src={icon}/> : <><GameController size={28}/><span>{game.title}</span></>}
  </span>
}

function PlayButton({game, state, send}: Pick<GamesProps,'state'|'send'> & {game?:Game}) {
  const installed = !!state.config?.installed?.version_name
  const replay = installed && game
  const newWindow = !replay && state.running
  return <button className="play-button" disabled={state.busy}
      onClick={() => replay ? send('replay', {place:replay.place}) : send('play')}>
    <Play size={18} weight="fill" color="#09090b"/>
    {state.busy ? 'Working…' : newWindow ? 'New Roblox window' : installed ? 'Play' : 'Install & play'}
  </button>
}

const playerCount = new Intl.NumberFormat('en',{notation:'compact',maximumFractionDigits:1})

export function Metrics({stats,fallback}:{stats?:GameStats;fallback?:string}) {
  return <span className="metrics">
    {stats?.rating != null && <span title="Positive ratings"><ThumbsUp/>{stats.rating}%</span>}
    {stats?.playing != null && <span title={stats.playing.toLocaleString() + ' playing now'}><Users/>{playerCount.format(stats.playing)}</span>}
    {stats?.rating == null && stats?.playing == null && fallback}
  </span>
}

let statsCache:{key:string;expires:number;request:Promise<GameStats[]>} | undefined

function useStats(games:Game[]) {
  const [stats, setStats] = useState(new Map<string,GameStats>())
  const key = games.slice(0,20).map(g => g.universe).filter(id => id && id !== '0').join(',')
  useEffect(() => {
    if (!key) return
    let active = true
    if (statsCache?.key !== key || Date.now() >= statsCache.expires) {
      statsCache = {key,expires:Date.now()+90000,request:gameStats(key.split(','))}
    }
    statsCache.request.then(rows => {
      if (active) setStats(new Map(rows.map(row => [row.universe,row])))
    }).catch(() => {if (statsCache?.key === key) statsCache = undefined})
    return () => {active=false}
  },[key])
  return stats
}

function Rail({games, game, select, go}: Pick<GamesProps, 'games'|'select'|'go'> & {game:Game}) {
  const stats = useStats(games)
  const rail = useRef<HTMLDivElement>(null)
  const [bounds, set] = useState({left:false, right:false})
  useEffect(() => {
    const box = rail.current!
    const update = () => set({left:box.scrollLeft > 1, right:box.scrollWidth > box.clientWidth + box.scrollLeft + 1})
    const watch = new ResizeObserver(update)
    watch.observe(box)
    box.addEventListener('scroll', update)
    update()
    return () => {watch.disconnect(); box.removeEventListener('scroll', update)}
  }, [games.length])
  const scroll = (dir:number) => rail.current!.scrollBy({left:dir * rail.current!.clientWidth * .75})
  return <section className="recent">
    <div className="section-head">
      <h2>Continue <small>On this PC</small></h2>
      <div className="rail-actions">
        {(bounds.left || bounds.right) && <>
          <button aria-label="Previous games" className="bare" onClick={() => scroll(-1)} disabled={!bounds.left}><CaretLeft/></button>
          <button aria-label="More games" className="bare" onClick={() => scroll(1)} disabled={!bounds.right}><CaretRight/></button>
        </>}
        <button className="link-btn" onClick={() => go('Library')}>See all <CaretRight/></button>
      </div>
    </div>
    <div className="shelf" ref={rail} onKeyDown={e => {
      const next = e.key === 'ArrowRight' ? 1 : e.key === 'ArrowLeft' ? -1 : 0
      if (next) {
        e.preventDefault()
        const card = next > 0 ? (e.target as HTMLElement).nextElementSibling : (e.target as HTMLElement).previousElementSibling
        if (card instanceof HTMLButtonElement) {card.focus({preventScroll:true}); card.click()}
      }
    }}>
      {games.slice(0, 20).map((item, i) =>
        <button className="poster" key={item.place} aria-label={item.title} title={item.title} aria-pressed={item.place === game.place}
          style={{animationDelay:Math.min(i, 9)*30 + 'ms'}}
          onClick={e => {
            select(item.place)
            e.currentTarget.scrollIntoView({block:'nearest',inline:'nearest'})
          }}>
          <Cover game={item}/>
          <strong>{item.title}</strong>
          <Metrics stats={stats.get(item.universe)} fallback={item.duration}/>
        </button>)}
    </div>
  </section>
}

export function GameBackdrop({game}:{game?:Game}) {
  const banner = useCover(game, 'banner')
  const fallback = useCover(game, 'icon')
  const art = banner || fallback
  return <div className="backdrop" aria-hidden="true">
    {art ? <img src={art} key={game?.place + (banner ? 'banner' : 'icon')} alt="" className={banner ? 'hero-image' : 'hero-image muted-image'}/>
      : <div className="empty-art"><img src="/elixir.png" alt=""/></div>}
  </div>
}

export function Home(props: GamesProps & {current?:Game; stories:Story[]; loading:boolean; showNews:boolean;children:ReactNode}) {
  const {games, state, go, send, current:game, stories, loading, showNews} = props
  const details = useRef<HTMLDivElement>(null)
  const label = game?.title.match(/^\[([^\]]+)\]\s*(.+)$/u)
  const title = label?.[2] || game?.title || 'Roblox'
  const installed = state.config.installed?.version_name
  return <main className="scroll home" onScroll={event => {
    const view = event.currentTarget
    view.classList.toggle('reading',view.scrollTop > view.clientHeight * .15)
  }}>
    <div className={'stage' + (game ? '' : ' no-game')}>
      <section key={game?.place} className="hero">
        {label && <strong className="edition">{label[1]}</strong>}
        <h1 title={game?.title} className={title.length > 29 ? 'long' : title.length > 16 ? 'medium' : ''}>{title}</h1>
        <div className="stats">
          <b>{game ? 'Roblox' : 'Android'}</b>
          {game ? <>
            <span><Timer/>{game.duration}</span>
            <span><Clock/>{game.playing ? 'Playing now' : game.day}</span>
            {game.creator && <span><User/>{game.creator}</span>}
          </> : <span>{installed ? 'Version ' + installed : 'Ready to install'}</span>}
        </div>
        <div className="hero-actions">
          <PlayButton game={game} state={state} send={send}/>
          {game ? <>
            <button className="round-btn" aria-label="Open game on Roblox" title="Open game on Roblox"
              onClick={() => openLink('https://www.roblox.com/games/' + game.place)}><ArrowSquareOut size={20}/></button>
            <button className="link-btn" onClick={() => details.current?.scrollIntoView()}><Info size={18}/>Details</button>
          </> : <button className="link-btn" onClick={() => go('Installation')}><GearSix size={18}/>Installation</button>}
        </div>
      </section>
      {game && <Rail {...props} game={game}/>}
    </div>
    <div className="below" ref={details}>
      {game && <div className="details">
        <Cover game={game}/>
        <div className="description"><h2>{game.title}</h2>
          <p>{game.creator || 'Roblox'} <span>·</span> {game.duration} played <span>·</span> {game.day}</p>
        </div>
        {game.rejoin && installed && <button disabled={state.busy} onClick={() => send('replay', {place:game.place, sameServer:true})}><ArrowClockwise/>Rejoin server</button>}
        <button disabled={state.busy} onClick={() => send('play')}><GameController/>{state.running ? 'New window' : 'Open Roblox'}</button>
        <button onClick={() => go('Library')}>Activity <ArrowRight/></button>
      </div>}
      {props.children}
      {showNews && <><div className="section-head"><h2>Latest news</h2><button className="link-btn" onClick={() => go('News')}>All news <CaretRight/></button></div>
      <Stories stories={stories.slice(0,3)} loading={loading}/></>}
    </div>
  </main>
}

export function SearchField({value, onChange, placeholder, autoFocus=false}:
    {value:string;onChange:(value:string)=>void;placeholder:string;autoFocus?:boolean}) {
  return <label className="search-field"><MagnifyingGlass size={18}/>
    <input value={value} placeholder={placeholder} aria-label={placeholder} autoFocus={autoFocus} onChange={e => onChange(e.target.value)}/>
    {value && <button className="bare" aria-label="Clear search" onClick={() => onChange('')}><X/></button>}
  </label>
}

export function Library({games, state, send, select, go}:GamesProps) {
  const [query, set] = useState('')
  const [managing, manage] = useState(false)
  const [most, sort] = useState(false)
  const list = games.filter(g => (g.title + ' ' + g.creator).toLowerCase().includes(query.trim().toLowerCase()))
  if (most) list.sort((a,b) => b.seconds - a.seconds)
  return <main className="subpage">
    <div className="page-head">
      <h1>Library</h1>
      {managing && <button onClick={async () => {
        if (await confirmAction('Clear activity history?', 'Remove all recent games and play times from this profile.', 'Clear history')) {
          await send('history-clear'); manage(false)
        }
      }}><Trash/>Clear history</button>}
      <button disabled={!games.length} onClick={() => manage(!managing)}>{managing ? 'Done' : 'Manage history'}</button>
      <button onClick={() => send('activity')} title="Refresh activity" aria-label="Refresh activity"><ArrowClockwise/></button>
    </div>
    <div className="toolbar">
      <SearchField value={query} onChange={set} placeholder="Search games or creators"/>
      <button onClick={() => sort(!most)}><ArrowsDownUp/>{most ? 'Most played' : 'Recently played'}</button>
    </div>
    <div className="scroll panel-body" key={String(most) + query}>
    <div className="library-list">
      {list.map(g => <article className="game-row" key={g.place}>
        <button className="game-title" onClick={() => { select(g.place); go('Home') }}>
          <Cover game={g}/>
          <div className="description"><h3>{g.title}</h3><p><CalendarBlank/>{g.playing ? 'Playing now' : g.day}<span>·</span>{g.duration}{g.creator && '  ·  ' + g.creator}</p></div>
        </button>
        {managing ? <button onClick={async () => {
          if (await confirmAction('Remove from history?', g.title, 'Remove')) await send('history-remove',{place:g.place})
        }}><Trash/>Remove</button> : <>
          {g.rejoin && state.config.installed && <button disabled={state.busy} onClick={() => send('replay',{place:g.place,sameServer:true})}>Rejoin server</button>}
          <PlayButton game={g} state={state} send={send}/>
        </>}
      </article>)}
    </div>
    {!list.length && <div className="empty">{query ? 'No matching games.' : state.config.integrations?.activity_history === false ?
      'Activity history is off.' : 'Games you play will appear here.'}</div>}
    </div>
  </main>
}
