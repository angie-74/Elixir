import { useEffect, useLayoutEffect, useRef, useState, type ReactNode } from 'react'
import {
  ArrowClockwise, CaretDown, CaretUp, Check, DiscordLogo, DownloadSimple, FileArrowUp, Flag, FolderOpen,
  Gauge, Info, MagnifyingGlass, Monitor, PencilSimple, PlugsConnected, Plus, SlidersHorizontal,
  SpeakerHigh, TerminalWindow, Trash, Wrench, X,
} from '@phosphor-icons/react'
import { host, chooseJson, confirmAction, saveLayout, type Layout } from './bridge'
import {
  Notice, Range, Row, Section, Select, Stepper, Toggle, choices, describe,
  type Choice, type Data, type Notify, type Value,
} from './Controls'
import Installation from './Installation'
import Developer from './Developer'
import './settings.css'

type Edits = Record<string, Value>
type SettingsProps = {
  state: Data
  section: string
  layout: Layout
  onLayout: (layout: Layout) => void
  onSection: (page: string) => void
  onClose: () => void
  notify: Notify
  refresh: () => Promise<void>
}

export const pages = [
  ['Graphics', 'Graphics', SlidersHorizontal],
  ['Display', 'Display', Monitor],
  ['Mods', 'Mods', Wrench],
  ['Performance', 'Performance', Gauge],
  ['Flags', 'Fast Flags', Flag],
  ['Device', 'Audio devices', SpeakerHigh],
  ['Integrations', 'Integrations', PlugsConnected],
  ['Installation', 'Installation', DownloadSimple],
  ['Developer', 'Developer', TerminalWindow],
  ['About', 'About', Info],
] as const

const valueAt = (config: Data, path: string) => path.split('.').reduce<any>((obj, key) => obj?.[key], config)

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

const presenceLabels = {
  starting: 'Starting Roblox',
  idle: 'Waiting for an experience',
  connecting: 'Connecting to Discord',
  waiting: 'Open Discord on this PC',
  connected: 'Connected to Discord',
  active: 'Discord accepted your activity',
  fallback: 'Discord accepted text-only activity',
  rejected: 'Discord rejected the update',
  retrying: 'Reconnecting to Discord',
  unavailable: 'Live status unavailable',
  stopping: 'Closing Roblox',
  off: 'Off for this session',
  closed: 'Roblox is closed',
}

function DiscordStatus({ state, enabled, pending }: { state: Data; enabled: boolean; pending: boolean }) {
  const token = state.discordStatus ?? 'closed'
  const running = token !== 'closed' && token !== 'stopping'
  const restart = running && (pending || state.discordRestartRequired)
  const label = token === 'closed'
    ? (enabled ? 'Ready for your next game' : 'Sharing is off')
    : Object.hasOwn(presenceLabels, token) ? presenceLabels[token as keyof typeof presenceLabels] : presenceLabels.unavailable
  const sent = token === 'active' || token === 'fallback'
  return <div className="cfg-row cfg-discord">
    <DiscordLogo size={23} aria-hidden="true" />
    <div className="cfg-name">
      <span role="status" aria-live="polite" key={label}>
        {sent && <Check size={15} weight="bold" aria-hidden="true" />}{label}
      </span>
      <small>Sign in to the Discord desktop app and enable activity sharing under User Settings → Activity Privacy.</small>
      {restart && <small className="cfg-discord-restart">
        {!enabled && token !== 'off' ? 'Sharing can continue until you close Roblox. ' : ''}
        {pending ? 'Save your changes and relaunch Roblox.' : 'Relaunch Roblox to apply your changes.'}
      </small>}
    </div>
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

function Reports({ reports = [] }: { reports?: { id: string; date: string }[] }) {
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
    <Section title="Crash reports"><Reports reports={data.reports ?? []} /></Section>
    <Section title="Credits">
      {String(data.credits ?? '').trim().split(/\r?\n\r?\n/).map(block => {
        const [label, ...rest] = block.split(/\r?\n/)
        return <Row key={label} label={label} hint={rest.join(' ')} />
      })}
    </Section>
    <Section title="Licenses"><pre className="cfg-reader" tabIndex={0}>{data.licenses ?? ''}</pre></Section>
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

// Friendly names for well-known Roblox flags. Roblox still receives the original
// flag keys; only the label shown in the editor changes.
const flagTitles: Record<string, string> = {
  DFIntCSGLevelOfDetailSwitchingDistance: 'Mesh detail distance (base)',
  DFIntCSGLevelOfDetailSwitchingDistanceL12: 'Mesh detail distance (levels 1-2)',
  DFIntCSGLevelOfDetailSwitchingDistanceL23: 'Mesh detail distance (levels 2-3)',
  DFIntCSGLevelOfDetailSwitchingDistanceL34: 'Mesh detail distance (levels 3-4)',
  FFlagHandleAltEnterFullscreenManually: 'Alt+Enter fullscreen',
  DFFlagTextureQualityOverrideEnabled: 'Texture quality override',
  DFIntTextureQualityOverride: 'Texture quality level',
  FIntDebugForceMSAASamples: 'MSAA sample count',
  DFFlagDisableDPIScale: 'Disable display scaling in Roblox',
  FFlagDebugGraphicsPreferD3D11: 'Prefer Direct3D 11',
  FFlagDebugSkyGray: 'Gray sky',
  DFFlagDebugPauseVoxelizer: 'Pause lighting updates',
  DFIntDebugFRMQualityLevelOverride: 'Graphics quality level override',
  FIntFRMMaxGrassDistance: 'Maximum grass distance',
  FIntFRMMinGrassDistance: 'Minimum grass distance',
  FIntGrassMovementReducedMotionFactor: 'Reduced grass motion',
}

// Descriptions follow the community Fast Flag list at
// https://github.com/Dantezz025/Roblox-Fast-Flags
const flagDescriptions: Record<string, string> = {
  DFIntCSGLevelOfDetailSwitchingDistance: 'Force LOD on meshes: base switching distance',
  DFIntCSGLevelOfDetailSwitchingDistanceL12: 'Force LOD on meshes: switching distance for levels 1-2',
  DFIntCSGLevelOfDetailSwitchingDistanceL23: 'Force LOD on meshes: switching distance for levels 2-3',
  DFIntCSGLevelOfDetailSwitchingDistanceL34: 'Force LOD on meshes: switching distance for levels 3-4',
  FFlagHandleAltEnterFullscreenManually: 'Exclusive fullscreen',
  DFFlagTextureQualityOverrideEnabled: 'High quality textures (levels 1-3)',
  DFIntTextureQualityOverride: 'Texture quality level (1-3, 3 is highest quality)',
  FIntDebugForceMSAASamples: 'Force MSAA (0, 1, 2, 4, 8 or 16 samples)',
  DFFlagDisableDPIScale: 'Preserve rendering quality with display setting',
  FFlagDebugGraphicsPreferD3D11: 'DirectX 11',
  FFlagDebugSkyGray: 'Gray sky: only applies to games with the default skybox',
  DFFlagDebugPauseVoxelizer: 'Pause Voxelizer / disable baked shadows',
  DFIntDebugFRMQualityLevelOverride: 'Graphics quality level, used for Low Graphics - High Render Distance',
  FIntFRMMaxGrassDistance: 'Remove grass: maximum grass distance (0 removes grass)',
  FIntFRMMinGrassDistance: 'Remove grass: minimum grass distance (0 removes grass)',
}

const flagTitle = (name: string) => flagTitles[name] ?? name
const flagDescription = (name: string) => flagDescriptions[name]

// Numeric flags with a natural range use a slider instead of a text box.
const flagSliders: Record<string, { min: number; max: number; step: number; fallback: number }> = {
  DFIntCSGLevelOfDetailSwitchingDistance: { min: 0, max: 1000, step: 50, fallback: 250 },
  DFIntCSGLevelOfDetailSwitchingDistanceL12: { min: 0, max: 1000, step: 50, fallback: 250 },
  DFIntCSGLevelOfDetailSwitchingDistanceL23: { min: 0, max: 1000, step: 50, fallback: 250 },
  DFIntCSGLevelOfDetailSwitchingDistanceL34: { min: 0, max: 1000, step: 50, fallback: 250 },
}

function FlagEditor({ draft, update, reload, notify }: {
  draft: FlagDraft; update: (next: FlagDraft) => void; reload: () => void; notify: Notify
}) {
  const [query, setQuery] = useState('')
  const search = useRef<HTMLInputElement>(null)
  const { original, values, raw, error } = draft
  const terms = query.toLowerCase().trim().split(/\s+/)
  const filtered = original.available.filter(({ name, group }) =>
    terms.every(word => (name + ' ' + flagTitle(name) + ' ' + flagDescription(name) + ' ' + group).toLowerCase().includes(word)))
  const groups = new Map<string, { presets: Preset[]; flags: typeof filtered }>()
  const group = (name: string) => {
    const key = name.trim() || 'Other'
    if (!groups.has(key)) groups.set(key, { presets: [], flags: [] })
    return groups.get(key)!
  }
  for (const preset of original.presets) group(preset.group).presets.push(preset)
  for (const item of filtered) group(item.group || '').flags.push(item)
  const named = Array.from(groups, ([name, entries]) => ({ name, ...entries }))
    .filter(entries => entries.presets.length || entries.flags.length)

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
    <Section title="Overrides">
      <Row label="Use Fast Flags" hint="Apply your local overrides when Roblox starts.">
        <button type="button" className="cfg-button" onClick={() => void reloadFlags().catch(e => notify(describe(e)))}>
          <ArrowClockwise size={15} /> Reload
        </button>
        <Toggle label="Use Fast Flags" checked={draft.enabled} onChange={enabled => update({ ...draft, enabled })} />
      </Row>
    </Section>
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
        </>}
    </Section>
    <fieldset className="cfg-fields" disabled={!!error}>
      {raw === undefined && named.map(entries => <Section key={entries.name} title={entries.name}>
        {entries.presets.map(preset => <Row key={preset.id} label={preset.title} hint={[preset.description, preset.note].filter(Boolean).join(' ')}>
          {presetControl(preset)}
        </Row>)}
        {entries.flags.map(({ name, type }) => {
          const current = values[name] ?? ''
          const change = (value: string) => edit([name], value ? { [name]: value } : {})
          const value = /^(true|1)$/i.test(current) ? 'True' : /^(false|0)$/i.test(current) ? 'False' : current
          const title = flagTitle(name)
          const description = flagDescription(name)
          const slider = flagSliders[name]
          const numeric = Number(current)
          const sliderValue = slider
            ? (current !== '' && Number.isFinite(numeric) ? Math.min(slider.max, Math.max(slider.min, numeric)) : slider.fallback)
            : 0
          return <Row key={name} label={title} hint={description}>
            {type === 'bool' ? <Select label={name} value={value} options={[
              { id: '', name: 'Default' }, { id: 'True', name: 'True' }, { id: 'False', name: 'False' },
            ]} onChange={change} /> : slider ? <Range label={name} value={sliderValue} min={slider.min} max={slider.max}
              step={slider.step} suffix="" text={current === '' ? 'Default' : current} onChange={next => change(String(next))} />
              : <input className="cfg-input" aria-label={name} value={current} placeholder="Default"
                spellCheck={false} onChange={e => change(e.target.value)} />}
          </Row>
        })}
      </Section>)}
    </fieldset>
  </>
}

let pendingSave: (() => Promise<void>) | undefined

export function hasUnsavedSettings() { return !!pendingSave }
export async function saveSettings() { await pendingSave?.() }

export default function Settings({ state, section, onSection, onClose, notify, refresh, layout, onLayout }: SettingsProps) {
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
  const tabs = useRef<HTMLElement>(null)
  const current = pages.find(([name]) => name === section) ?? pages[0]
  const page = current[0]
  const config: Data = { ...state.config, layout }
  const global = useDetails(page === 'Graphics' || page === 'Display' ? 'global-read' : '')
  const globalInfo = global.data ?? {}
  const dirty = flagsDirty(flags) || Object.keys(edits).length > 0 || Object.keys(globalEdits).length > 0
  const locked = saving || acting

  useLayoutEffect(() => {
    if (content.current) content.current.scrollTop = 0
    setError('')
  }, [page])

  useEffect(() => {
    const nav = tabs.current
    const active = nav?.querySelector<HTMLElement>('.cfg-tab[aria-current="page"]')
    if (!nav || !active) return
    const top = active.offsetTop - (nav.clientHeight - active.offsetHeight) / 2
    nav.scrollTo({ top: Math.max(0, top), behavior: 'smooth' })
  }, [page])

  useEffect(() => {
    if (page === 'Flags' && !flags) void loadFlags()
  }, [page])

  useLayoutEffect(() => {
    pendingSave = dirty || saving ? save : undefined
    return () => { pendingSave = undefined }
  })

  function step(direction: number) {
    const index = pages.findIndex(([name]) => name === page)
    const next = pages[(index + direction + pages.length) % pages.length]
    onSection(next[0])
  }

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
      const { layout: changes, ...patch } = patchFor(edits)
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
  function toggle(label: string, path: string, hint?: string, disabled = false) {
    return <Row label={label} hint={hint}><Toggle label={label} checked={!!read(path)} disabled={disabled} onChange={value => change(path, value)} /></Row>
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
      <Stepper label={label} value={Number(read(path) ?? min)} min={min} max={max} step={step} suffix={suffix}
        disabled={!enabled} onChange={value => change(path, value)} />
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
        <Section title="Rendering">
          <Row label="Renderer" hint={read('graphics.renderer') === 'dozen'
            ? 'Experimental. Downloads the Microsoft shader validator once (32 MB).'
            : ['angle-d3d11', 'angle-vulkan', 'warp'].includes(String(read('graphics.renderer')))
              ? 'Requires a game build that supports OpenGL ES.'
              : 'Automatic tries Vulkan first.'}>
            <Select label="Renderer" value={String(read('graphics.renderer') || 'auto')}
              options={[{ id: 'auto', name: 'Automatic' }, { id: 'vulkan', name: 'Vulkan' },
                ...(state.glesAvailable ? [{ id: 'native', name: 'Native OpenGL ES' }] : []),
                ...(state.angleAvailable ? [{ id: 'angle-d3d11', name: 'ANGLE Direct3D 11' },
                  { id: 'angle-vulkan', name: 'ANGLE Vulkan' }, { id: 'warp', name: 'ANGLE WARP (software)' }] : []),
                ...(state.dozenAvailable ? [{ id: 'dozen', name: 'Dozen · Direct3D 12 (experimental)' }] : [])]}
              onChange={id => change('graphics.renderer', id)} />
          </Row>
          {device('Graphics card', 'graphics.gpu_id', [{ id: '', name: 'Automatic' }, ...(state.cards ?? [])])}
          <Row label="Texture decoding" hint={read('graphics.texture_decoder') === 'compressed'
            ? 'Compress textures on supported graphics cards to save memory. This can soften fine details.'
            : 'Automatic tries memory saver after a graphics memory crash.'}>
            <Select label="Texture decoding" value={String(read('graphics.texture_decoder') ?? 'auto')}
              options={[{ id: 'auto', name: 'Automatic' }, { id: 'gpu', name: 'Prefer GPU' }, { id: 'cpu', name: 'CPU' },
                { id: 'compressed', name: 'Memory saver' }]}
              onChange={id => change('graphics.texture_decoder', id)} />
          </Row>
          {toggle('Shader cache', 'graphics.shader_cache', 'Reuse compiled pipelines between sessions on this graphics driver.')}
          <Row label="Resolution scale" hint="Reduce the scene resolution to lower GPU load.">
            <Range label="Resolution scale" min={25} max={100} value={Math.round(Number(read('graphics.resolution_scale') ?? 1) * 100)}
              onChange={v => change('graphics.resolution_scale', v / 100)} />
          </Row>
        </Section>
        {preferences()}
      </>
      case 'Display': return <>
        <Section title="Launcher">
          {toggle('Interface animations', 'layout.animations', 'Animate navigation, artwork and scrolling independently of Windows.')}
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
      case 'Mods': return <Section title="Local files">
        {toggle('Enable local mods', 'mods.enabled', 'Load custom assets from your Mods folder.')}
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
          <DiscordStatus state={state} enabled={!!read('integrations.discord_rich_presence')}
            pending={Object.keys(edits).some(key => key.startsWith('integrations.discord_'))} />
          {toggle('Rich Presence', 'integrations.discord_rich_presence',
            'Share games from your primary Roblox window only. Changes apply the next time you start Roblox.')}
          {toggle('Show experience name', 'integrations.discord_show_game', 'Include the game you’re playing.',
            !read('integrations.discord_rich_presence'))}
          {toggle('Show Join button', 'integrations.discord_join_button', 'Let friends join from your Discord profile.',
            !read('integrations.discord_rich_presence') || !read('integrations.discord_show_game'))}
          {toggle('Game presence', 'integrations.discord_allow_game_presence', 'Let experiences customize your activity text.',
            !read('integrations.discord_rich_presence') || !read('integrations.discord_show_game'))}
        </Section>
        <Section title="Activity">
          {toggle('Activity history', 'integrations.activity_history', 'Keep a local record of recent games.')}
          {!!state.activity?.length && <Row label="Recently played">
            <button type="button" className="cfg-button" disabled={acting} onClick={async () => {
              if (await confirmAction('Clear activity history?', 'Remove all recent games and play times from this profile.', 'Clear history')) {
                try { await host('history-clear'); await refresh() } catch (e) { notify(describe(e)) }
              }
            }}>Clear history</button>
          </Row>}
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
      case 'Installation': return <Installation state={state} notify={notify} refresh={refresh} openDeveloper={() => onSection('Developer')} />
      case 'Developer': return <Developer state={state} notify={notify} refresh={refresh} />
    }
  }

  return <div className="settings-layout" role="dialog" aria-label="Settings" tabIndex={-1}>
    <aside className="cfg-side">
      <div className="cfg-side-head" data-tauri-drag-region="">
        <img src="/elixir.png" alt="" draggable={false} />
        <strong>Settings</strong>
      </div>
      <nav ref={tabs} className="cfg-tabs" aria-label="Settings sections">
        {pages.map(([name, label, Icon]) => <button key={name} type="button" className="cfg-tab"
          aria-current={page === name ? 'page' : undefined} onClick={() => onSection(name)} title={label}>
          <Icon size={16} /><span>{label}</span>
        </button>)}
      </nav>
    </aside>
    <div className="cfg-main">
      <header className="cfg-topbar" data-tauri-drag-region="">
        <h2 key={page} className="cfg-heading">{current[1]}</h2>
        <div className="cfg-top-actions">
          <button type="button" className="cfg-round" aria-label="Previous section" title="Previous section" onClick={() => step(-1)}>
            <CaretUp size={15} weight="bold" />
          </button>
          <button type="button" className="cfg-round" aria-label="Next section" title="Next section" onClick={() => step(1)}>
            <CaretDown size={15} weight="bold" />
          </button>
          <button type="button" className="cfg-round cfg-close" aria-label="Back to Home" title="Back to Home (Esc)" onClick={onClose}>
            <X size={16} weight="bold" />
          </button>
        </div>
      </header>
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
