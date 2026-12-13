import { useEffect, useId, useLayoutEffect, useRef, useState } from 'react'
import type { CSSProperties, KeyboardEvent as ReactKeyEvent, ReactNode } from 'react'
import { createPortal } from 'react-dom'
import {
  ArrowClockwise, CaretDown, Check, DownloadSimple, FileArrowUp, Flag, FolderOpen,
  Gauge, Info, MagnifyingGlass, Monitor, PencilSimple, PlugsConnected, Plus, SlidersHorizontal,
  Sparkle, SpeakerHigh, Trash, WarningCircle, Wrench, X,
} from '@phosphor-icons/react'
import { host, openLink, chooseJson, confirmAction, saveLayout, type Layout } from './bridge'
import Installation from './Installation'
import './settings.css'

type Data = Record<string, any>
type Value = string | number | boolean
type Edits = Record<string, Value>
type Choice = { id: string; name: string }
type Notify = (message: string) => void
type SettingsProps = {
  state: Data
  section: string
  layout: Layout
  onLayout: (layout: Layout) => void
  onSection: (page: string) => void
  notify: Notify
  refresh: () => Promise<void>
}

export const pages = [
  ['Graphics', 'Graphics', SlidersHorizontal],
  ['Display', 'Display', Monitor],
  ['Effects', 'Effects', Sparkle],
  ['Mods', 'Mods', Wrench],
  ['Performance', 'Performance', Gauge],
  ['Flags', 'Fast Flags', Flag],
  ['Device', 'Audio devices', SpeakerHigh],
  ['Integrations', 'Integrations', PlugsConnected],
  ['Installation', 'Installation', DownloadSimple],
  ['About', 'About', Info],
] as const

const effects = ['Sharpen', 'Vibrance', 'Contrast', 'Warmth', 'Vignette', 'Bloom', 'Motion blur',
  'Ambient occlusion', 'Reflections', 'Global illumination', 'Tone mapping', 'God rays', 'Contact shadows',
  'Depth of field', 'Lens flare', 'Fog']
const skies = ['Default', 'Clear', 'Clouds', 'Sunset', 'Dusk', 'Rain', 'Storm', 'Snow', 'Aurora']
const describe = (error: unknown) => error instanceof Error ? error.message : String(error)
const valueAt = (config: Data, path: string) => path.split('.').reduce<any>((obj, key) => obj?.[key], config)
const choices = (labels: string[]) => labels.map((name, i) => ({ id: String(i), name }))

function patchFor(edits: Edits) {
  const patch: Data = {}
  for (const [path, value] of Object.entries(edits)) {
    const parts = path.split('.')
    const key = parts.pop()!
    const block = parts.reduce((obj, part) => obj[part] ??= {}, patch)
    block[key] = value
  }
  return patch
}

function Section({ title, children }: { title: string; children: ReactNode }) {
  return <section className="cfg-group"><h3>{title}</h3><div className="cfg-rows">{children}</div></section>
}

function Row({ label, hint, children }: { label: string; hint?: string; children?: ReactNode }) {
  return <div className="cfg-row">
    <div className="cfg-name"><span>{label}</span>{hint && <small>{hint}</small>}</div>
    {children && <div className="cfg-actions">{children}</div>}
  </div>
}

function Checkmark() {
  return <svg className="cfg-mark" aria-hidden="true" viewBox="0 0 16 16" width={16} height={16}
    fill="none" stroke="currentColor" strokeWidth={2.1} strokeLinecap="round" strokeLinejoin="round">
    <path pathLength={1} d="M2.7 8.2 6.25 11.7 13.4 4.4" />
  </svg>
}

export function Toggle({ label, checked, onChange, disabled }: {
  label: string; checked: boolean; onChange: (next: boolean) => void; disabled?: boolean
}) {
  return <button type="button" role="checkbox" aria-label={label} aria-checked={checked} className="cfg-check"
    disabled={disabled} onClick={() => onChange(!checked)}><Checkmark /></button>
}

export function Select({ label, value, options, onChange, disabled, fallback = 'Unavailable' }: {
  label: string; value: string; options: Choice[]; onChange: (id: string) => void; disabled?: boolean; fallback?: string
}) {
  const id = useId()
  const control = useRef<HTMLButtonElement>(null)
  const menu = useRef<HTMLUListElement>(null)
  const typed = useRef({ text: '', at: 0 })
  const [cursor, move] = useState(-1)
  const selected = options.findIndex(option => option.id === value)
  const active = Math.min(cursor, options.length - 1)
  const open = active >= 0 && !disabled
  const title = options[selected]?.name ?? fallback

  function close() {
    move(-1)
    typed.current.text = ''
  }

  function choose(index: number) {
    const button = control.current
    close()
    if (!button || button.matches(':disabled')) return
    button.focus({ preventScroll: true })
    if (index !== selected && options[index]) onChange(options[index].id)
  }

  useLayoutEffect(() => {
    const button = control.current
    const list = menu.current
    if (!open || !button || !list) return
    const place = () => {
      const box = button.getBoundingClientRect()
      const bottom = window.innerHeight - box.bottom - 14
      const top = box.top - 14
      const style = list.style
      style.minWidth = Math.min(box.width, window.innerWidth - 16) + 'px'
      const above = bottom < Math.min(280, list.scrollHeight + 2) && top > bottom
      style.maxHeight = Math.min(280, above ? top : bottom) + 'px'
      style.left = Math.max(8, Math.min(box.left, window.innerWidth - list.offsetWidth - 8)) + 'px'
      style.top = (above ? box.top - list.offsetHeight - 6 : box.bottom + 6) + 'px'
      style.transformOrigin = above ? 'bottom' : 'top'
    }
    const outside = (event: Event) => {
      const path = event.composedPath()
      if (!path.includes(button) && !path.includes(list)) close()
    }
    const scroll = (event: Event) => {
      if (!(event.target instanceof Element) || !event.target.contains(button)) return
      const view = event.target.getBoundingClientRect()
      const box = button.getBoundingClientRect()
      if (box.bottom <= view.top || box.top >= view.bottom) close()
      else place()
    }
    const motions: Animation[] = []
    for (let parent = button.parentElement; parent; parent = parent.parentElement) {
      motions.push(...parent.getAnimations())
    }
    let frame = 0
    const follow = () => {
      place()
      if (motions.some(motion => motion.playState === 'running')) frame = requestAnimationFrame(follow)
    }
    follow()
    const observer = new ResizeObserver(place)
    observer.observe(button)
    window.addEventListener('resize', place)
    window.addEventListener('blur', close)
    document.addEventListener('pointerdown', outside, true)
    document.addEventListener('focusin', outside, true)
    document.addEventListener('scroll', scroll, true)
    return () => {
      cancelAnimationFrame(frame)
      observer.disconnect()
      window.removeEventListener('resize', place)
      window.removeEventListener('blur', close)
      document.removeEventListener('pointerdown', outside, true)
      document.removeEventListener('focusin', outside, true)
      document.removeEventListener('scroll', scroll, true)
    }
  }, [open, options.length])

  useLayoutEffect(() => {
    const list = menu.current
    if (!list) return
    const item = list.children[active] as HTMLElement
    if (!item) return
    if (item.offsetTop < list.scrollTop + 5) list.scrollTop = item.offsetTop - 5
    else if (item.offsetTop + item.offsetHeight + 5 > list.scrollTop + list.clientHeight)
      list.scrollTop = item.offsetTop + item.offsetHeight + 5 - list.clientHeight
  }, [active, open])

  function keyDown(event: ReactKeyEvent<HTMLButtonElement>) {
    const key = event.key
    if (key === 'Tab') { close(); return }
    if (event.metaKey || event.ctrlKey || (key === 'Escape' && !open)) return
    const current = open ? active : selected
    const end = options.length - 1
    if (key === 'Escape') close()
    else if (key === 'Enter' || key === ' ') {
      if (open) choose(active)
      else move(Math.max(0, selected))
    } else if (key === 'ArrowDown') move(Math.min(end, current + 1))
    else if (key === 'ArrowUp') move(Math.max(0, current - 1))
    else if (key === 'Home') move(0)
    else if (key === 'End') move(end)
    else if (key === 'PageUp') move(Math.max(0, current - 6))
    else if (key === 'PageDown') move(Math.min(end, current + 6))
    else if (key.length === 1 && !event.altKey) {
      const now = performance.now()
      const prefix = now - typed.current.at < 650 ? typed.current.text : ''
      const text = prefix + key.toLowerCase()
      typed.current = { text, at: now }
      const match = options.findIndex(option => option.name.toLowerCase().startsWith(text))
      if (match >= 0) move(match)
    } else return
    event.preventDefault()
    event.stopPropagation()
  }

  return <>
    <button ref={control} type="button" className="cfg-select" role="combobox" aria-label={label}
      aria-haspopup="listbox" aria-expanded={open} aria-controls={open ? id : undefined} title={title}
      aria-activedescendant={open ? id + '-' + active : undefined} disabled={disabled || !options.length}
      onClick={() => open ? close() : move(Math.max(0, selected))} onKeyDown={keyDown}>
      <span key={value}>{title}</span><CaretDown size={14} weight="bold" />
    </button>
    {open && createPortal(<ul ref={menu} id={id} role="listbox" className="cfg-menu" aria-label={label}
      onMouseDown={event => event.preventDefault()}>
      {options.map((option, index) => <li key={option.id} id={id + '-' + index} role="option" title={option.name}
        aria-selected={selected === index} data-active={active === index}
        onPointerMove={e => { if (e.pointerType === 'mouse') move(index) }} onClick={() => choose(index)}>
        <span>{option.name}</span>{selected === index && <Checkmark />}
      </li>)}
    </ul>, document.body)}
  </>
}

function Range({ label, value, min, max, step = 1, suffix = '%', text, disabled, onChange }: {
  label: string; value: number; min: number; max: number; step?: number; suffix?: string; text?: string
  disabled?: boolean; onChange: (next: number) => void
}) {
  const progress = Math.max(0, Math.min(100, (value - min) / Math.max(1, max - min) * 100))
  return <div className="cfg-slider">
    <input type="range" aria-label={label} aria-valuetext={text ?? value + suffix} value={value}
      min={min} max={max} step={step} disabled={disabled} onChange={e => onChange(e.target.valueAsNumber)}
      style={{ '--position': progress + '%' } as CSSProperties} />
    <output>{text ?? value + suffix}</output>
  </div>
}

function Notice({ children, action, label = 'Retry' }: { children: ReactNode; action?: () => void; label?: string }) {
  return <div className="cfg-notice" role="status"><WarningCircle size={18} /><span>{children}</span>
    {action && <button type="button" className="cfg-button" onClick={action}>{label}</button>}
  </div>
}

function useDetails(action: string, id?: string) {
  const [data, setData] = useState<Data>()
  const [error, setError] = useState('')
  const [version, setVersion] = useState(0)
  useEffect(() => {
    let active = true
    setError('')
    setData(undefined)
    if (action) host(action, id ? { id } : {}).then(reply => {
      if (active) setData(reply)
    }, e => { if (active) setError(describe(e)) })
    return () => { active = false }
  }, [action, id, version])
  const reload = () => setVersion(n => n + 1)
  const waiting = error ? <Notice action={reload}>{error}</Notice> : <div className="cfg-loading">Loading…</div>
  return { data, setData, reload, waiting }
}

function AudioDevices({ select }: { select: (label: string, path: string, items: Choice[]) => ReactNode }) {
  const { data, waiting } = useDetails('devices')
  const system = { id: '', name: 'Windows default' }
  return <Section title="Playback and input">
    {data ? <>
      {select('Speakers or headphones', 'audio.output_device_id', [system, ...data.outputs])}
      {select('Microphone', 'audio.input_device_id', [system, ...data.inputs])}
    </> : waiting}
  </Section>
}

function Reports({ reports }: { reports: { id: string; date: string }[] }) {
  const [id, setId] = useState(reports[0]?.id)
  const { data, waiting } = useDetails(id ? 'about-report' : '', id)
  if (!reports.length) return <Row label="No saved reports for this profile" />
  return <>
    <Row label="Saved reports" hint="Most recent first">
      <Select label="Crash report" options={reports.map(report => ({ id: report.id, name: report.date }))}
        value={id} onChange={setId} />
    </Row>
    {data ? <pre className="cfg-reader">{data.text}</pre> : waiting}
  </>
}

function About() {
  const { data, waiting } = useDetails('about-read')
  if (!data) return waiting
  return <>
    <Section title="Crash reports"><Reports reports={data.reports} /></Section>
    <Section title="Credits">
      {String(data.credits).trim().split(/\r?\n\r?\n/).map(block => {
        const [label, ...rest] = block.split(/\r?\n/)
        return <Row key={label} label={label} hint={rest.join(' ')} />
      })}
    </Section>
    <Section title="Licenses"><pre className="cfg-reader" tabIndex={0}>{data.licenses}</pre></Section>
  </>
}

type Shortcut = { name: string; place: string; automatic: boolean }

function Shortcuts({ notify }: { notify: Notify }) {
  const [data, setData] = useState<Data>()
  const [error, setError] = useState('')
  const [busy, setBusy] = useState(false)
  const [link, setLink] = useState('')
  const [editing, setEditing] = useState<Shortcut>()
  const [name, setName] = useState('')
  const serial = useRef(0)

  async function run(action = 'shortcuts-read', request?: Data) {
    const ticket = ++serial.current
    setBusy(true)
    setError('')
    try {
      const deadline = Date.now() + 45000
      let result = await host(action, request)
      while (result.busy) {
        if (Date.now() > deadline) throw new Error('Shortcuts are still updating. Refresh the list in a moment.')
        await new Promise(resolve => setTimeout(resolve, 220))
        if (serial.current !== ticket) return
        result = await host('shortcuts-poll')
      }
      if (serial.current !== ticket) return
      if (!Array.isArray(result.games)) throw new Error('Could not read the shortcut list.')
      setData(result)
      if (result.message) notify(result.message)
      else if (action === 'shortcuts-add') setLink('')
      setEditing(undefined)
    } catch (e) {
      if (serial.current === ticket) setError(describe(e))
    } finally {
      if (serial.current === ticket) setBusy(false)
    }
  }
  useEffect(() => { void run(); return () => { serial.current++ } }, [])

  async function remove(title: string, body: string, action: string, request: Data) {
    if (await confirmAction(title, body, 'Remove')) await run(action, { ...request, confirmed: true })
  }

  return <fieldset className="cfg-fields" disabled={busy}>
    <Section title="Elixir shortcuts">
      {error && <Notice action={() => void run()}>{error}</Notice>}
      {busy && <div className="cfg-loading" role="status">Updating shortcuts…</div>}
      {data && [['desktop', 'Desktop shortcut'], ['startMenu', 'Start menu shortcut']].map(([location, label]) =>
        <Row label={label} key={location}>
          <Toggle label={label} checked={data[location]} onChange={enabled => {
            const request = { location, enabled }
            if (enabled) void run('shortcuts-app', request)
            else void remove('Remove the ' + label.toLowerCase() + '?', 'Only the Elixir shortcut will be removed.',
              'shortcuts-app', request).catch(e => notify(describe(e)))
          }} />
        </Row>)}
    </Section>
    {data && <Section title="Game shortcuts">
      <Row label="Game link or place ID" hint="Create a desktop shortcut with the game’s name and icon.">
        <form onSubmit={e => { e.preventDefault(); if (link.trim()) void run('shortcuts-add', { link: link.trim() }) }}>
          <input aria-label="Game link or place ID" className="cfg-input" value={link} maxLength={2048}
            placeholder="Roblox link or ID" onChange={e => setLink(e.target.value)} />
          <button type="submit" className="cfg-button" disabled={!link.trim()}><Plus size={14} /> Add</button>
        </form>
      </Row>
      {data.games.map((game: Shortcut) => {
        const request = { name: game.name, place: game.place }
        return <Row key={game.place + game.name} label={game.name}
          hint={'Place ' + game.place + ' · ' + (game.automatic ? 'Automatic name' : 'Custom name')}>
          {editing === game ? <form onSubmit={e => {
            e.preventDefault()
            void run('shortcuts-rename', { ...request, newName: name.trim() })
          }}>
            <input className="cfg-input" autoFocus aria-label="Shortcut name" value={name} maxLength={180}
              placeholder="Automatic name" onChange={e => setName(e.target.value)}
              onKeyDown={e => { if (e.key === 'Escape') setEditing(undefined) }} />
            <button className="cfg-button" type="submit">Save name</button>
            <button className="cfg-button" type="button" aria-label="Cancel rename" onClick={() => setEditing(undefined)}><X /></button>
          </form> : <>
            <button type="button" className="cfg-button" onClick={() => { setEditing(game); setName(game.name) }}>
              <PencilSimple size={14} /> Rename
            </button>
            <button type="button" aria-label={'Remove ' + game.name} className="cfg-button" onClick={() =>
              void remove('Remove game shortcut?', 'Remove “' + game.name + '” from your desktop?', 'shortcuts-remove', request)
                .catch(e => notify(describe(e)))}><Trash size={16} /></button>
          </>}
        </Row>
      })}
      <div className="cfg-tools"><button type="button" className="cfg-button" onClick={() => void run()}>
        <ArrowClockwise size={15} /> Refresh shortcuts
      </button></div>
    </Section>}
  </fieldset>
}

type FlagValues = Record<string, string>
type Preset = {
  id: string; group: string; title: string; description: string; note: string; control: string
  options: string[]; keys: string[]; values: FlagValues[]
}
type FlagSnapshot = {
  available: { name: string; type: string; group: string }[]
  presets: Preset[]
  flags: FlagValues
  revision: string
  enabled: boolean
}
type FlagDraft = {
  original: FlagSnapshot
  enabled: boolean
  values: FlagValues
  raw?: string
  error?: string
}

function snapshot(reply: Data): FlagDraft {
  if (!reply.revision || !reply.flags || typeof reply.enabled !== 'boolean' ||
      !Array.isArray(reply.available) || !Array.isArray(reply.presets)) throw new Error('Incomplete Fast Flag settings.')
  return { original: reply as FlagSnapshot, enabled: reply.enabled, values: reply.flags }
}

function flagPatch(draft: FlagDraft) {
  const before = draft.original.flags
  const changes: Record<string, string | null> = {}
  for (const name of new Set([...Object.keys(before), ...Object.keys(draft.values)])) {
    if (before[name] !== draft.values[name]) changes[name] = draft.values[name] ?? null
  }
  return changes
}

const flagsDirty = (draft?: FlagDraft) => !!draft && (!!draft.error || draft.enabled !== draft.original.enabled ||
  Object.keys(flagPatch(draft)).length > 0)

function parseFlags(draft: FlagDraft, text: string, merge = false) {
  if (new TextEncoder().encode(text).length > 4 * 1024 * 1024) throw new Error('Choose a JSON file under 4 MB.')
  const input = JSON.parse(text.replace(/^\uFEFF/, '').replace(/"(?:[^"\\]|\\.)*"|\/\/[^\r\n]*|\/\*[\s\S]*?\*\//g,
    part => part.startsWith('"') ? part : ' '))
  if (!input || Array.isArray(input) || typeof input !== 'object') throw new Error('Enter a JSON object of flag names and values.')
  const allowed = new Set(draft.original.available.map(item => item.name))
  const next: FlagValues = merge ? { ...draft.values } : {}
  for (const [key, value] of Object.entries(input)) {
    if (!allowed.has(key)) throw new Error(key.slice(0, 100) + ' is not a locally editable flag.')
    if (typeof value === 'boolean') next[key] = value ? 'True' : 'False'
    else if (typeof value === 'number' && Number.isInteger(value) && value >= -2147483648 && value <= 2147483647)
      next[key] = String(value)
    else if (typeof value === 'string') next[key] = value
    else throw new Error('Use a string, integer or boolean for ' + key + '.')
  }
  return next
}

function FlagEditor({ draft, update, reload, notify }: {
  draft: FlagDraft; update: (next: FlagDraft) => void; reload: () => void; notify: Notify
}) {
  const [query, setQuery] = useState('')
  const search = useRef<HTMLInputElement>(null)
  const { original, values, raw, error } = draft
  const terms = query.toLowerCase().trim().split(/\s+/)
  const filtered = original.available.filter(({ name, group }) =>
    terms.every(word => (name + ' ' + group).toLowerCase().includes(word)))
  const groups = new Map<string, Preset[]>()
  for (const preset of original.presets) {
    if (!groups.has(preset.group)) groups.set(preset.group, [])
    groups.get(preset.group)!.push(preset)
  }

  useEffect(() => {
    function find(e: KeyboardEvent) {
      if (search.current && e.ctrlKey && e.key.toLowerCase() === 'f') {
        e.preventDefault()
        e.stopPropagation()
        search.current.focus()
        search.current.select()
        search.current.scrollIntoView({ block: 'center' })
      }
    }
    window.addEventListener('keydown', find, true)
    return () => window.removeEventListener('keydown', find, true)
  }, [])

  function edit(keys: string[], set: FlagValues) {
    const next = { ...values }
    for (const key of keys) delete next[key]
    Object.assign(next, set)
    update({ ...draft, values: next, raw: raw === undefined ? undefined : JSON.stringify(next, null, 2), error: undefined })
  }

  async function importJson() {
    try {
      const text = await chooseJson()
      if (text !== null) edit([], parseFlags(draft, text, true))
    } catch (e) { notify(describe(e)) }
  }

  async function reloadFlags() {
    if (!flagsDirty(draft) || await confirmAction('Reload Fast Flags?', 'This discards your unsaved flag edits.', 'Reload')) reload()
  }

  function presetControl(preset: Preset) {
    const selected = preset.values.findIndex(option => preset.keys.every(key =>
      option[key]?.toLowerCase() === values[key]?.toLowerCase()))
    function choose(index: number) { edit(preset.keys, preset.values[index]) }
    if (selected < 0 || preset.control === 'choice')
      return <Select label={preset.title} value={String(selected)} options={choices(preset.options)} fallback="Custom"
        onChange={value => choose(Number(value))} />
    if (preset.control === 'toggle')
      return <Toggle label={preset.title} checked={selected === 1} onChange={yes => choose(yes ? 1 : 0)} />
    const toggle = preset.control === 'toggleSlider'
    return <>
      <Range label={preset.title} value={Math.max(toggle ? 1 : 0, selected)} min={toggle ? 1 : 0}
        max={preset.options.length - 1} onChange={choose} text={preset.options[selected]} disabled={toggle && !selected} />
      {toggle && <Toggle label={'Enable ' + preset.title} checked={selected > 0} onChange={yes => choose(yes ? 1 : 0)} />}
    </>
  }

  return <>
    <Row label="Use Fast Flags" hint="Apply your local overrides when Roblox starts.">
      <button type="button" className="cfg-button" onClick={() => void reloadFlags().catch(e => notify(describe(e)))}>
        <ArrowClockwise size={15} /> Reload
      </button>
      <Toggle label="Use Fast Flags" checked={draft.enabled} onChange={enabled => update({ ...draft, enabled })} />
    </Row>
    <fieldset className="cfg-fields" disabled={!!error}>
      {Array.from(groups, ([group, presets]) => <Section key={group} title={group}>
        {presets.map(preset => <Row key={preset.id} label={preset.title} hint={[preset.description, preset.note].filter(Boolean).join(' ')}>
          {presetControl(preset)}
        </Row>)}
      </Section>)}
    </fieldset>
    <Section title="Flag editor">
      <Row label="Local overrides" hint={raw !== undefined ? 'Remove a key to restore its default.' : 'Clear a value to use the Roblox default.'}>
        <button type="button" className="cfg-button" disabled={!!error}
          onClick={() => update({ ...draft, raw: raw === undefined ? JSON.stringify(values, null, 2) : undefined })}>
          {raw === undefined ? 'Edit JSON' : 'List view'}
        </button>
        <button type="button" className="cfg-button" disabled={!!error} onClick={() => void importJson()}>
          <FileArrowUp size={15} /> Import JSON
        </button>
      </Row>
      {raw !== undefined ? <>
        <textarea aria-label="Fast Flags JSON" className="cfg-json" spellCheck={false} value={raw}
          aria-invalid={!!error} onChange={e => {
            const text = e.target.value
            try { update({ ...draft, raw: text, values: parseFlags(draft, text), error: undefined }) }
            catch (problem) { update({ ...draft, raw: text, error: describe(problem) }) }
          }} />
        {error && <Notice>{error}</Notice>}
      </> : <>
        <label className="cfg-search"><MagnifyingGlass size={17} />
          <input id="flag-search" ref={search} type="search" placeholder="Search flags by name or group" aria-label="Search flags" value={query}
            onChange={e => setQuery(e.target.value)} /><span>{filtered.length}</span>
        </label>
        {!filtered.length && <div className="cfg-loading">No matching flags.</div>}
        {filtered.map(({ name, type, group }) => {
          const current = values[name] ?? ''
          const change = (value: string) => edit([name], value ? { [name]: value } : {})
          const value = /^(true|1)$/i.test(current) ? 'True' : /^(false|0)$/i.test(current) ? 'False' : current
          return <Row key={name} label={name} hint={group}>
            {type === 'bool' ? <Select label={name} value={value} options={[
              { id: '', name: 'Default' }, { id: 'True', name: 'True' }, { id: 'False', name: 'False' },
            ]} onChange={change} /> : <input className="cfg-input" aria-label={name} value={current} placeholder="Default"
              spellCheck={false} onChange={e => change(e.target.value)} />}
          </Row>
        })}
      </>}
    </Section>
  </>
}

let pendingSave: (() => Promise<void>) | undefined

export function hasUnsavedSettings() { return !!pendingSave }
export async function saveSettings() { await pendingSave?.() }

function OverlayShortcut({binding,update,disabled}:{binding:number;update:(value:number)=>void;disabled:boolean}) {
  const [listening,listen] = useState(false)
  const [invalid,flag] = useState(false)
  const key = binding & 255
  const modifiers = binding >> 8
  const text = [modifiers & 2 ? 'Ctrl' : '',modifiers & 4 ? 'Shift' : '',modifiers & 1 ? 'Alt' : '',
    key >= 112 ? 'F' + (key - 111) : String.fromCharCode(key)].filter(Boolean).join(' + ')
  function capture(event:ReactKeyEvent<HTMLButtonElement>) {
    if (!listening) return
    event.stopPropagation()
    event.preventDefault()
    if (event.key === 'Escape') {listen(false);flag(false);return}
    if (event.repeat || ['Control','Shift','Alt','Meta'].includes(event.key)) return
    const bits = (event.ctrlKey ? 2 : 0) | (event.altKey ? 1 : 0) | (event.shiftKey ? 4 : 0)
    const input = event.code.match(/^F([1-9]|1[0-9]|2[0-4])$/)
    const letter = event.code.match(/^(?:Key([A-Z])|Digit([0-9]))$/)
    if (event.metaKey || (!input && !(bits && letter)) || (event.altKey && event.code === 'F4')) {
      flag(true)
      return
    }
    update((bits << 8) | (input ? Number(input[1])+111 : (letter![1] || letter![2]).charCodeAt(0)))
    flag(false)
    listen(false)
  }
  return <Row label="In-game overlay" hint={disabled ? 'Change the shortcut in the overlay while Roblox is open.' :
    invalid ? 'Choose F1–F24 or a letter or digit with Ctrl, Shift or Alt.' :
    'Change skies, effects and your crosshair while playing.'}>
    <button type="button" className="cfg-button" aria-label="Overlay shortcut" disabled={disabled}
      aria-pressed={listening} onClick={()=>{flag(false);listen(!listening)}} onKeyDown={capture}
      onBlur={()=>{listen(false);flag(false)}}>
      {listening ? 'Press a shortcut…' : text}
    </button>
    {binding !== 113 && <button type="button" className="cfg-button" disabled={disabled} onClick={()=>update(113)}>Reset to F2</button>}
  </Row>
}

export default function Settings({ state, section, onSection, notify, refresh, layout, onLayout }: SettingsProps) {
  const [edits, setEdits] = useState<Edits>({})
  const [globalEdits, setGlobalEdits] = useState<Edits>({})
  const [flags, setFlags] = useState<FlagDraft>()
  const [flagError, setFlagError] = useState('')
  const [loadingFlags, setLoadingFlags] = useState(false)
  const [saving, setSaving] = useState(false)
  const [acting, setActing] = useState(false)
  const [error, setError] = useState('')
  const request = useRef<Promise<void> | null>(null)
  const content = useRef<HTMLDivElement>(null)
  const current = pages.find(([name]) => name === section) ?? pages[0]
  const page = current[0]
  const overlay = useDetails(page === 'Effects' ? 'overlay-read' : '')
  const config: Data = { ...state.config, layout, overlayKey:overlay.data?.binding ?? 113 }
  const global = useDetails(page === 'Graphics' || page === 'Display' ? 'global-read' : '')
  const globalInfo = global.data ?? {}
  const dirty = flagsDirty(flags) || Object.keys(edits).length > 0 || Object.keys(globalEdits).length > 0
  const locked = saving || acting

  useLayoutEffect(() => {
    if (content.current) content.current.scrollTop = 0
    setError('')
  }, [page])

  useEffect(() => {
    if (page === 'Flags' && !flags) void loadFlags()
  }, [page])

  useLayoutEffect(() => {
    pendingSave = dirty || saving ? save : undefined
    return () => { pendingSave = undefined }
  })

  async function loadFlags() {
    setLoadingFlags(true)
    setFlagError('')
    try { setFlags(snapshot(await host('flags-read'))) }
    catch (e) { setFlagError(describe(e)) }
    finally { setLoadingFlags(false) }
  }

  function change(path: string, value: Value) {
    setError('')
    setEdits(previous => {
      const next = { ...previous }
      if (valueAt(config, path) === value) delete next[path]
      else next[path] = value
      return next
    })
  }

  function changeGlobal(field: string, value: Value) {
    setError('')
    setGlobalEdits(previous => {
      const next = { ...previous }
      const initial = globalInfo[field]
      const unchanged = field === 'fps' ? String(initial == null || initial === -1 ? '' : initial) === value : initial === value
      if (unchanged) delete next[field]
      else next[field] = value
      return next
    })
  }

  async function commit() {
    if (flags?.error) throw new Error(flags.error)
    if (globalEdits.fps !== undefined && globalEdits.fps !== '' &&
      (!/^\d+$/.test(String(globalEdits.fps)) || +globalEdits.fps <= 0 || +globalEdits.fps > 2147483647))
      throw new Error('Enter a positive whole number for the frame rate or leave it blank.')
    if (flags && flagsDirty(flags)) {
      const update = { revision: flags.original.revision, enabled: flags.enabled, flags: flagPatch(flags) }
      if (new TextEncoder().encode(JSON.stringify(update)).length > (1 << 20) - 64)
        throw new Error('Reduce the Fast Flag changes to less than 1 MB.')
      const saved = snapshot(await host('flags-save', update))
      if (flags.raw !== undefined) saved.raw = JSON.stringify(saved.values, null, 2)
      setFlags(saved)
    }
    const keys = Object.keys(globalEdits).filter(key => key !== 'readOnly')
    if (globalEdits.readOnly === false) keys.unshift('readOnly')
    if (globalEdits.readOnly === true) keys.push('readOnly')
    for (const field of keys) {
      const result = await host('global-save', { field, value: globalEdits[field] })
      global.setData(result)
      setGlobalEdits(previous => {
        const next = { ...previous }
        delete next[field]
        return next
      })
    }
    if (Object.keys(edits).length) {
      const { layout: changes, overlayKey, ...patch } = patchFor(edits)
      if (overlayKey !== undefined) overlay.setData(await host('overlay-key', {binding:overlayKey}))
      if (Object.keys(patch).length) await host('save', { patch })
      if (changes) {
        const next = { ...layout, ...changes }
        await saveLayout(next)
        onLayout(next)
      }
      setEdits({})
    }
    await refresh()
    if (flagsDirty(flags) && !keys.length && global.data) global.reload()
    notify('Settings saved.')
  }

  function save(): Promise<void> {
    if (request.current) return request.current
    setError('')
    setSaving(true)
    request.current = commit().catch(e => {
      setError(describe(e))
      throw e
    }).finally(() => {
      request.current = null
      setSaving(false)
    })
    return request.current
  }

  function undo() {
    setError('')
    setEdits({})
    setGlobalEdits({})
    if (flags) setFlags(snapshot(flags.original))
  }

  async function modAction(action: string) {
    try {
      setActing(true)
      const result = await host(action)
      if (action !== 'mods' && result.fontMessage) notify(result.fontMessage)
      await refresh()
    } catch (e) { notify(describe(e)) }
    finally { setActing(false) }
  }

  const read = (path: string) => edits[path] ?? valueAt(config, path)
  const setting = (key: string) => globalEdits[key] ?? globalInfo[key]
  function toggle(label: string, path: string, hint?: string) {
    return <Row label={label} hint={hint}><Toggle label={label} checked={!!read(path)} onChange={value => change(path, value)} /></Row>
  }

  function device(label: string, path: string, options: Choice[]) {
    const namePath = path.slice(0, -2) + 'name'
    return <Row label={label}>
      <Select label={label} value={String(read(path) || '')} options={options} fallback={String(read(namePath) || 'Unavailable')}
        onChange={id => {
          change(path, id)
          change(namePath, id ? options.find(item => item.id === id)?.name ?? '' : '')
        }} />
    </Row>
  }

  function limited(label: string, hint: string, path: string, enabledPath: string, min: number, max: number, step: number, suffix: string) {
    const enabled = !!read(enabledPath)
    return <Row label={label} hint={hint}>
      <Range label={label} value={Number(read(path) ?? min)}
        min={min} max={max} step={step} suffix={suffix} disabled={!enabled}
        onChange={value => change(path, value)} />
      <Toggle label={'Enable ' + label} checked={enabled} onChange={value => change(enabledPath, value)} />
    </Row>
  }

  function preferences() {
    const graphics = page === 'Graphics'
    const reason = state.running || globalInfo.inUse ? 'Close Roblox to change these preferences.' : globalInfo.unavailable
    const readOnly = !!setting('readOnly')
    const quality = Number(setting('quality') || 0)
    const fps = setting('fps')
    const sensitivity = setting('sensitivity')
    return <Section title={graphics ? 'Roblox preferences' : 'Roblox interface'}>
      {!global.data ? global.waiting : <>
        {reason ? <Notice label="Refresh" action={global.reload}>{reason}</Notice>
          : readOnly && graphics && <Notice label="Display" action={() => onSection('Display')}>
            Turn off Read-only in Display to edit game preferences.
          </Notice>}
        <fieldset className="cfg-fields" disabled={!!reason || readOnly}>
          {graphics ? <>
            <Row label="Graphics quality" hint={globalInfo.qualityOverride ?
              'Fast Flags overrides this setting with level ' + globalInfo.qualityOverride + '.' : 'Auto lets Roblox choose a quality level.'}>
              <Range label="Graphics quality" min={0} max={10} value={quality} text={quality ? String(quality) : 'Auto'}
                onChange={v => changeGlobal('quality', v)} />
            </Row>
            <Row label="Frame rate cap" hint="Leave blank to use the Roblox default.">
              <label className="cfg-fps">
                <input type="text" aria-label="Frame rate cap in FPS" inputMode="numeric" pattern="[0-9]*"
                  placeholder="Default" maxLength={10} value={fps == null || fps === -1 ? '' : String(fps)}
                  onChange={e => changeGlobal('fps', e.target.value.trim())} />
                <span>FPS</span>
              </label>
            </Row>
            <Row label="Mouse sensitivity" hint="Adjust how quickly the camera turns.">
              <Range label="Mouse sensitivity" min={0} max={400} value={Math.round(Number(sensitivity ?? 0) * 100)}
                text={sensitivity == null ? 'Not set' : Number(sensitivity).toFixed(2)}
                onChange={v => changeGlobal('sensitivity', v / 100)} />
            </Row>
          </> : <>
            <Row label="Text size">
              <Select label="Text size" value={String(Number(setting('textSize') ?? 1) - 1)}
                options={choices(['Medium', 'Large', 'Larger', 'Largest'])} onChange={key => changeGlobal('textSize', +key + 1)} />
            </Row>
            <Row label="Background transparency">
              <Range label="Background transparency" min={0} max={100}
                value={Math.round(Number(setting('transparency') || 0) * 100)} onChange={v => changeGlobal('transparency', v / 100)} />
            </Row>
            <Row label="Reduced motion" hint="Use fewer animations in the Roblox interface.">
              <Toggle label="Reduced motion" checked={!!setting('reducedMotion')} onChange={v => changeGlobal('reducedMotion', v)} />
            </Row>
          </>}
        </fieldset>
        {!graphics && <Row label="Read-only" hint="Keep Roblox from overwriting these preferences.">
          <Toggle label="Read-only" checked={readOnly} disabled={!!reason} onChange={v => changeGlobal('readOnly', v)} />
        </Row>}
      </>}
    </Section>
  }

  function body() {
    switch (page) {
      case 'Graphics': return <>
        <Section title="Vulkan renderer">
          {device('Graphics card', 'graphics.gpu_id', [{ id: '', name: 'Automatic' }, ...(state.cards ?? [])])}
          <Row label="Resolution scale" hint="Reduce the scene resolution to lower GPU load.">
            <Range label="Resolution scale" min={25} max={100} value={Math.round(Number(read('graphics.resolution_scale') ?? 1) * 100)}
              onChange={v => change('graphics.resolution_scale', v / 100)} />
          </Row>
        </Section>
        {preferences()}
      </>
      case 'Display': return <>
        <Section title="Launcher">
          {toggle('Interface animations', 'layout.animations', 'Animate navigation, artwork and scrolling.')}
          {toggle('Latest news on Home', 'layout.news', 'Show headlines below recently played games.')}
        </Section>
        <Section title="Game window">
          <Row label="Horizontal stretch" hint="Widen the picture within the window.">
            <Range label="Horizontal stretch" min={0} max={50} value={Math.round(Number(read('graphics.stretch') || 0) * 100)}
              onChange={v => change('graphics.stretch', v / 100)} />
          </Row>
          {limited('Limit background frame rate', 'Reduce rendering when another app is in front.', 'windows.background_fps', 'windows.background_fps_on', 5, 60, 5, ' FPS')}
          {toggle('Mute in background', 'windows.background_mute', 'Silence Roblox when you switch windows.')}
        </Section>
        {preferences()}
      </>
      case 'Effects': return <>
        <Section title="Game bar">
          <OverlayShortcut binding={Number(read('overlayKey'))} update={value=>change('overlayKey',value)} disabled={!!state.running}/>
        </Section>
        <Section title="Sky and weather">
          <Row label="Sky"><Select label="Sky" value={String(read('mods.sky') || '')}
            options={skies.map((name, i) => ({ name, id: i ? name.toLowerCase() : '' }))} onChange={id => change('mods.sky', id)} /></Row>
          {toggle('Light from the sky', 'mods.sky_light', 'Match the scene lighting to the selected sky.')}
        </Section>
        <Section title="Visual effects">
          {effects.map(label => {
            const path = 'mods.shaders.' + label.replaceAll(' ', '').toLowerCase()
            const on = !!read(path + '.on')
            return <div key={path}>
              <Row label={label}>
                <Range label={label + ' strength'} min={1} max={100} value={Number(read(path + '.strength') ?? 50)}
                  onChange={value => change(path + '.strength', value)} disabled={!on} />
                <Toggle label={label} checked={on} onChange={value => change(path + '.on', value)} />
              </Row>
              {label === 'Reflections' && <Row label="Reflective surfaces">
                <Select label="Reflective surfaces" value={String(read('mods.reflect') || 'ground')}
                  options={[{ id: 'ground', name: 'Ground' }, { id: 'everything', name: 'All surfaces' }]}
                  onChange={value => change('mods.reflect', value)} />
              </Row>}
            </div>
          })}
        </Section>
      </>
      case 'Mods': return <Section title="Local files">
        {toggle('Enable local mods', 'mods.enabled', 'Load custom assets from your Mods folder. Sky and effect settings work independently.')}
        <Row label="Mods folder" hint="Add or remove replacement files here.">
          <button className="cfg-button" onClick={() => void modAction('mods')}><FolderOpen size={16} /> Open folder</button>
        </Row>
        <Row label="Custom font" hint="Use a font from this PC in Roblox.">
          <button className="cfg-button" onClick={() => void modAction('font-pick')}>Choose font</button>
          <button className="cfg-button" onClick={() => void modAction('font-remove')}>Remove font</button>
        </Row>
      </Section>
      case 'Performance': return <Section title="Windows scheduling">
        {toggle('High process priority', 'performance.high_priority', 'Give Roblox more CPU time when other programs are busy.')}
        {toggle('Disable power throttling', 'performance.disable_power_throttling', 'Keep Windows from slowing background work.')}
        {toggle('Fine timer resolution', 'performance.timer_resolution_1ms', 'Request a one millisecond timer while Roblox runs.')}
        {toggle('Multimedia scheduling', 'performance.mmcss', 'Use Windows game scheduling for frame delivery.')}
        {limited('Memory limit', 'Set the working memory limit per Roblox window.', 'windows.memory_limit_mb', 'windows.memory_limit_on', 512, 8192, 256, ' MB')}
      </Section>
      case 'Device': return <AudioDevices select={device} />
      case 'Integrations': return <>
        <Section title="Discord">
          {toggle('Rich Presence', 'integrations.discord_rich_presence', 'Share your Roblox activity on Discord.')}
          {toggle('Show experience name', 'integrations.discord_show_game', 'Include the game you’re playing.')}
          {toggle('Show Join button', 'integrations.discord_join_button', 'Let friends join from your Discord profile.')}
          {toggle('Game presence', 'integrations.discord_allow_game_presence', 'Let experiences customize your activity text.')}
        </Section>
        <Section title="Activity">
          {toggle('Activity history', 'integrations.activity_history', 'Keep a local record of recent games.')}
          <Row label="Show estimated server region" hint="Sends public place and server IDs to RoValra for the in-game overlay. Applies on the next launch.">
            <button className="cfg-button" onClick={()=>openLink('https://rovalra.com/')}>Powered by RoValra</button>
            <Toggle label="Show estimated server region" checked={!!read('integrations.overlay_region')} onChange={v=>change('integrations.overlay_region',v)}/>
          </Row>
        </Section>
        <Shortcuts notify={notify} />
      </>
      case 'Flags': return <>
        {flagError && <Notice action={() => void loadFlags()}>{flagError}</Notice>}
        {loadingFlags ? <div className="cfg-loading">Loading Fast Flags…</div>
          : flags && <FlagEditor draft={flags} update={draft => { setError(''); setFlags(draft) }}
            reload={() => void loadFlags()} notify={notify} />}
      </>
      case 'About': return <About />
      case 'Installation': return <Installation state={state} notify={notify} refresh={refresh} Toggle={Toggle} />
    }
  }

  return <div className="settings-layout">
    <nav className="cfg-nav" aria-label="Settings sections">
      <h2>Settings</h2>
      {pages.map(([name, label, Icon]) => <button key={name} type="button" className="cfg-tab"
        aria-current={page === name ? 'page' : undefined} onClick={() => onSection(name)} title={label}>
        <Icon size={18} /><span>{label}</span>
      </button>)}
    </nav>
    <div className="cfg-main">
      <h2 key={page} className="cfg-heading">{current[1]}</h2>
      <div ref={content} className="cfg-body">
        <div key={page} className="cfg-page">
          <fieldset className="cfg-fields" disabled={locked}>{body()}</fieldset>
        </div>
      </div>
      {(dirty || error || saving) && <footer className="cfg-footer">
        <span role="status" className={error || flags?.error ? 'cfg-error' : ''}>
          {error || flags?.error || (saving ? 'Saving…' : 'Unsaved changes')}
        </span>
        <button type="button" className="cfg-button" disabled={locked} onClick={undo}>Discard</button>
        <button type="button" className="cfg-button cfg-primary" disabled={locked || !dirty || !!flags?.error}
          onClick={() => void save().catch(() => {})}><Check size={16} weight="bold" /> Save changes</button>
      </footer>}
    </div>
  </div>
}
