import { useEffect, useRef, useState, type FormEvent } from 'react'
import {
  ArrowClockwise, ArrowSquareOut, CaretLeft, CaretRight, GameController, LinkSimple, MagnifyingGlass, Play, Trash,
} from '@phosphor-icons/react'
import { confirmAction, openLink, type Data, type Game } from './bridge'
import { Dialog } from './Controls'
import { Cover, useCover } from './Games'

type HomeProps = {
  games: Game[]
  state: Data
  version: string
  send: (action: string, extra?: Data) => Promise<void>
  select: (id: string) => void
  selection: string
  search: () => void
}

const dates = new Intl.DateTimeFormat(undefined, { day: 'numeric', month: 'short', year: 'numeric', timeZone: 'UTC' })

function formatDate(value?: string) {
  if (!value) return ''
  const stamp = Date.parse(value)
  return Number.isFinite(stamp) ? dates.format(stamp) : ''
}

/** Accepts a numeric place ID, a roblox.com game link or a roblox:// experiences link. */
export function placeFromInput(input: string) {
  const text = input.trim()
  if (/^[1-9][0-9]{0,18}$/.test(text)) return text
  const uri = text.match(/^roblox:\/\/experiences\/start\?(?:[^#]*&)?placeId=([1-9][0-9]{0,18})(?:&|$)/i)
  if (uri) return uri[1]
  const web = text.match(/^(?:https?:\/\/)?(?:www\.|m\.)?roblox\.com\/games\/([1-9][0-9]{0,18})(?:[/?#]|$)/i)
  if (web) return web[1]
  return null
}

function JoinDialog({ close, join }: { close: () => void; join: (place: string) => void }) {
  const [text, setText] = useState('')
  const [error, setError] = useState('')
  function submit(event: FormEvent) {
    event.preventDefault()
    const place = placeFromInput(text)
    if (!place) { setError('Enter a Roblox game link or a numeric place ID.'); return }
    join(place)
  }
  return <Dialog name="Join a game" close={close}>
    <form className="join-form" onSubmit={submit}>
      <h2>Join a game</h2>
      <p>Paste a Roblox game link or a place ID. Roblox opens and joins it with the selected profile.</p>
      <input className="join-input" aria-label="Roblox game link or place ID" aria-invalid={!!error} autoFocus
        value={text} placeholder="https://www.roblox.com/games/… or place ID" spellCheck={false} maxLength={2048}
        onChange={e => { setText(e.target.value); setError('') }} />
      {error && <small className="join-error" role="alert">{error}</small>}
      <div className="choices">
        <button type="submit" className="join-submit"><LinkSimple size={16} /> Join</button>
        <button type="button" onClick={close}>Cancel</button>
      </div>
    </form>
  </Dialog>
}

function Recents({ games, selection, select, search, state, send }: Pick<HomeProps, 'games' | 'selection' | 'select' | 'search' | 'state' | 'send'>) {
  const rail = useRef<HTMLDivElement>(null)
  const [bounds, set] = useState({ left: false, right: false })
  useEffect(() => {
    const box = rail.current
    if (!box) return
    const update = () => set({ left: box.scrollLeft > 1, right: box.scrollWidth > box.clientWidth + box.scrollLeft + 1 })
    const watch = new ResizeObserver(update)
    watch.observe(box)
    box.addEventListener('scroll', update, { passive: true })
    update()
    return () => { watch.disconnect(); box.removeEventListener('scroll', update) }
  }, [games.length])
  function scroll(direction: number) {
    const box = rail.current
    if (box) box.scrollBy({ left: direction * box.clientWidth * 0.7 })
  }
  async function remove(game: Game) {
    if (await confirmAction('Remove from history?', game.title, 'Remove')) await send('history-remove', { place: game.place })
  }
  return <section className="recents" aria-label="Continue">
    <div className="recents-head">
      <h2>Continue</h2>
      <div className="recents-tools">
        {(bounds.left || bounds.right) && <>
          <button type="button" className="round-mini" aria-label="Previous games" title="Previous games"
            disabled={!bounds.left} onClick={() => scroll(-1)}><CaretLeft size={16} /></button>
          <button type="button" className="round-mini" aria-label="More games" title="More games"
            disabled={!bounds.right} onClick={() => scroll(1)}><CaretRight size={16} /></button>
        </>}
        <button type="button" className="round-mini" aria-label="Search" title="Search  Ctrl+K" onClick={search}>
          <MagnifyingGlass size={16} />
        </button>
      </div>
    </div>
    {games.length ? <div className="shelf" ref={rail} onWheel={event => {
      const box = rail.current
      if (!box || Math.abs(event.deltaY) <= Math.abs(event.deltaX)) return
      if (box.scrollWidth > box.clientWidth) box.scrollLeft += event.deltaY
    }} onKeyDown={event => {
      const next = event.key === 'ArrowRight' ? 1 : event.key === 'ArrowLeft' ? -1 : 0
      if (!next) return
      event.preventDefault()
      const card = next > 0 ? (event.target as HTMLElement).nextElementSibling : (event.target as HTMLElement).previousElementSibling
      if (card instanceof HTMLButtonElement) { card.focus({ preventScroll: true }); card.click() }
    }}>
      {games.map((item, index) => <div className={'recent' + (item.place === selection ? ' selected' : '')} key={item.place}
        style={{ animationDelay: Math.min(index, 9) * 24 + 'ms' }}>
        <button type="button" className="recent-open" aria-label={item.title} title={item.title}
          aria-pressed={item.place === selection} onClick={event => {
            select(item.place === selection ? '' : item.place)
            event.currentTarget.scrollIntoView({ block: 'nearest', inline: 'nearest' })
          }}>
          <span className="recent-cover"><Cover game={item} /></span>
          <span className="recent-copy">
            <strong>{item.title}</strong>
            <small>{item.playing ? 'Playing now' : item.day + ' · ' + item.duration}</small>
          </span>
        </button>
        {item.place === selection && <button type="button" className="recent-remove" aria-label="Remove from history"
          title="Remove from history" onClick={() => void remove(item)}><Trash size={15} /></button>}
      </div>)}
    </div> : <p className="recents-empty">Games you open with Elixir appear here for quick access.</p>}
  </section>
}

export default function Home({ games, state, version, send, select, selection, search }: HomeProps) {
  const [joining, setJoining] = useState(false)
  const game = games.find(item => item.place === selection)
  const banner = useCover(game, 'banner')
  const icon = useCover(game, 'icon')
  const backdrop = banner || icon
  const installed = !!state.config?.installed?.version_name
  const label = game?.title.match(/^\[([^\]]+)\]\s*(.+)$/u)
  const title = game ? (label?.[2] || game.title) : 'Elixir'
  const installedAt = formatDate(state.config?.installed?.installed_at)
  const robloxLine = installed
    ? 'Roblox ' + state.config.installed.version_name + (installedAt ? ' · updated ' + installedAt : '')
    : 'Roblox is not installed yet'
  const titleClass = title.length > 26 ? ' long' : title.length > 13 ? ' medium' : ''
  const playLabel = state.busy ? 'Working…' : installed ? (!game && state.running ? 'Open Roblox' : 'Play') : 'Install & play'
  function play() {
    if (game) void send(installed ? 'replay' : 'play-place', { place: game.place })
    else void send('play')
  }
  return <main className={'home' + (game ? ' has-game' : '')}>
    {game && backdrop && <div className="home-backdrop" aria-hidden="true" key={game.place + (banner ? 'banner' : 'icon')}>
      <img src={backdrop} alt="" draggable={false} className={banner ? '' : 'icon-fallback'} />
    </div>}
    <section className={'hero' + (game ? ' has-game' : '')} key={game?.place || 'elixir'}>
      <div className="hero-copy">
        {label && <strong className="edition">{label[1]}</strong>}
        <h1 title={game?.title || 'Elixir'} className={'hero-title' + titleClass}>{title}</h1>
        <p className="hero-line">{game ? 'Played ' + game.duration + ' · ' + (game.playing ? 'Playing now' : game.day) : 'Stable ' + (version || '')}</p>
        <p className="hero-meta">{game ? (game.creator ? game.creator + ' · ' + robloxLine : robloxLine) : robloxLine}</p>
        <div className="hero-actions">
          <button type="button" className="play-button" disabled={state.busy} onClick={play}>
            <Play size={18} weight="fill" />{playLabel}
          </button>
          <button type="button" className="join-button" onClick={() => setJoining(true)}>
            <LinkSimple size={18} weight="bold" />Join
          </button>
        </div>
        {game && <div className="hero-links">
          {game.rejoin && installed && <button type="button" className="text-link" disabled={state.busy}
            onClick={() => void send('replay', { place: game.place, sameServer: true })}>
            <ArrowClockwise size={15} />Rejoin server
          </button>}
          <button type="button" className="text-link" onClick={() => void openLink('https://www.roblox.com/games/' + game.place)}>
            <ArrowSquareOut size={15} />Game page
          </button>
          <button type="button" className="text-link" disabled={state.busy} onClick={() => void send('play')}>
            <GameController size={15} />Open Roblox
          </button>
        </div>}
      </div>
    </section>
    <Recents games={games} selection={selection} select={select} search={search} state={state} send={send} />
    {joining && <JoinDialog close={() => setJoining(false)} join={place => {
      setJoining(false)
      void send('play-place', { place })
    }} />}
  </main>
}
