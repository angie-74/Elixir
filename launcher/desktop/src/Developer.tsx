import { useEffect, useRef, useState, type FormEvent, type KeyboardEvent as ReactKeyEvent } from 'react'
import { FileArrowUp, Trash } from '@phosphor-icons/react'
import { chooseApk, confirmAction, host } from './bridge'
import { Notice, Row, Section, Toggle, describe, type Data, type Notify } from './Controls'
import { ProgressBar } from './Progress'
import './developer.css'

type Props = { state: Data; notify: Notify; refresh: () => Promise<void> }

const details = (...fields: (string | false | undefined)[]) => fields.filter(Boolean).join('  ·  ')

type ShellLine = { kind: 'command' | 'output' | 'error' | 'system'; text: string }

function Shell() {
  const [lines, setLines] = useState<ShellLine[]>([])
  const [cwd, setCwd] = useState('/')
  const [command, setCommand] = useState('')
  const [running, setRunning] = useState(false)
  const [cursor, setCursor] = useState(-1)
  const history = useRef<string[]>([])
  const draft = useRef('')
  const log = useRef<HTMLDivElement>(null)
  const input = useRef<HTMLInputElement>(null)

  useEffect(() => {
    const box = log.current
    if (box) box.scrollTop = box.scrollHeight
  }, [lines, running])

  const append = (next: ShellLine[]) => setLines(current => [...current, ...next].slice(-400))

  async function execute(raw: string) {
    const line = raw.trim()
    if (!line) return
    if (line === 'clear' || line === 'cls') { setLines([]); return }
    append([{ kind: 'command', text: 'shell@elixir:' + cwd + ' $ ' + line }])
    if (history.current[history.current.length - 1] !== line) history.current.push(line)
    if (history.current.length > 200) history.current.shift()
    setCursor(-1)
    draft.current = ''
    if (line === 'exit' || line === 'logout') {
      append([{ kind: 'system', text: 'This shell runs inside Elixir. Close the Elixir window with X to exit.' }])
      return
    }
    setRunning(true)
    try {
      const reply = await host('dev-shell', { line, cwd })
      if (reply.clear) { setLines([]); return }
      const output = typeof reply.output === 'string' ? reply.output.replace(/\r/g, '').replace(/\n+$/, '') : ''
      const next: ShellLine[] = []
      if (output) next.push({ kind: reply.exitCode ? 'error' : 'output', text: output })
      if (typeof reply.cwd === 'string' && reply.cwd) setCwd(reply.cwd)
      if (next.length) append(next)
    } catch (err) {
      append([{ kind: 'error', text: describe(err) }])
    } finally {
      setRunning(false)
      requestAnimationFrame(() => input.current?.focus())
    }
  }

  function submit(event: FormEvent) {
    event.preventDefault()
    if (running) return
    const line = command
    setCommand('')
    setCursor(-1)
    void execute(line)
  }

  function keyDown(event: ReactKeyEvent<HTMLInputElement>) {
    if (event.ctrlKey && event.key.toLowerCase() === 'l') {
      event.preventDefault()
      setLines([])
      return
    }
    if (event.key === 'ArrowUp') {
      event.preventDefault()
      const items = history.current
      if (!items.length) return
      const next = cursor === -1 ? items.length - 1 : Math.max(0, cursor - 1)
      if (cursor === -1) draft.current = command
      setCursor(next)
      setCommand(items[next])
    } else if (event.key === 'ArrowDown') {
      event.preventDefault()
      const items = history.current
      if (cursor === -1) return
      const next = cursor + 1
      if (next >= items.length) { setCursor(-1); setCommand(draft.current) }
      else { setCursor(next); setCommand(items[next]) }
    }
  }

  return <section className="cfg-group">
    <div className="shell-heading">
      <h3>ADB shell</h3>
      <button type="button" className="shell-clear" onClick={() => { setLines([]); input.current?.focus() }}>
        <Trash size={14} /> Clear
      </button>
    </div>
    <div className="shell">
      <div className="shell-log" ref={log} role="log" aria-label="ADB shell output" tabIndex={0}
        onClick={event => { if (event.target === event.currentTarget) input.current?.focus() }}>
        {lines.map((line, index) => <div key={index} className={'shell-line ' + line.kind}>{line.text}</div>)}
        <form className="shell-form" onSubmit={submit}>
          <span className="shell-prompt">shell@elixir:{cwd} $</span>
          <input ref={input} className="shell-input" aria-label="Shell command" value={command} spellCheck={false}
            autoComplete="off" autoCapitalize="off" autoCorrect="off" disabled={running}
            placeholder={running ? 'Running…' : ''}
            onChange={event => { setCommand(event.target.value); setCursor(-1) }} onKeyDown={keyDown} />
        </form>
      </div>
    </div>
  </section>
}

export default function Developer({ state, notify, refresh }: Props) {
  const [info, setInfo] = useState<Data>()
  const [pending, setPending] = useState(false)
  const [error, setError] = useState('')
  const [attempt, setAttempt] = useState(0)
  const serial = useRef(0)
  const callbacks = useRef({ notify, refresh })
  callbacks.current = { notify, refresh }

  useEffect(() => {
    const ticket = ++serial.current
    let cancelled = false
    setError('')
    host('install-read').then(value => {
      if (!cancelled && ticket === serial.current) setInfo(value)
    }, err => {
      if (!cancelled && ticket === serial.current) setError(describe(err))
    })
    return () => { cancelled = true; ++serial.current }
  }, [attempt])

  useEffect(() => {
    if (!info || pending || error) return
    const ticket = serial.current
    let stopped = false
    const busy = !!info.busy
    async function poll() {
      try {
        const next = await host('install-read', { compact: true })
        if (stopped || ticket !== serial.current) return
        if (info!.busy && !next.busy) {
          const full = await host('install-read')
          if (stopped || ticket !== serial.current) return
          setInfo(full)
          await callbacks.current.refresh()
          return
        }
        setInfo(current => {
          if (!current) return current
          const merged = { ...current, ...next }
          return JSON.stringify(merged) === JSON.stringify(current) ? current : merged
        })
      } catch (err) {
        if (!stopped && ticket === serial.current) setError(describe(err))
      }
    }
    const timer = window.setTimeout(() => { void poll() }, busy ? 450 : 4000)
    return () => { stopped = true; window.clearTimeout(timer) }
  }, [info, pending, error])

  async function run(action: () => Promise<Data | null>) {
    if (pending) return
    const ticket = ++serial.current
    setPending(true)
    setError('')
    try {
      const next = await action()
      if (ticket !== serial.current || !next) return
      setInfo(current => ({ ...current, ...next }))
      if (!next.busy) await callbacks.current.refresh()
    } catch (err) {
      if (ticket === serial.current) setError(describe(err))
    } finally {
      if (ticket === serial.current) setPending(false)
    }
  }

  const abi = 'x86_64'
  const allowLocal = info?.allowLocalApks === true
  const unofficial = info?.installedUnofficial === true
  const localWarning = info?.validatedUnofficial === true
  const digest = typeof info?.validatedSha256 === 'string' && /^[a-f0-9]{64}$/i.test(info.validatedSha256)
    ? info.validatedSha256 : ''
  const signer = typeof info?.validatedSigner === 'string' ? info.validatedSigner : ''
  const localAllowed = !localWarning || (allowLocal && !!digest)
  const validatedCode = Number(info?.validatedCode || 0)
  const running = info?.running ?? state.running
  const locked = !!info?.busy || pending
  const busy = !!info?.busy
  const status = info?.status || ''

  const changePolicy = (enabled: boolean) => run(async () => {
    if (enabled && !await confirmAction('Allow unofficial APKs?',
      'Elixir will accept locally selected APKs signed by other publishers. Their native code can run with your Windows permissions and access local data. Only choose files from a source you trust.',
      'Allow unofficial APKs')) return null
    return host('install-local-policy', { abi, enabled })
  })

  const pickApk = () => run(async () => {
    const path = await chooseApk()
    return path ? host('install-validate', { path, abi }) : null
  })

  const installLocal = () => run(async () => {
    if (!validatedCode) return null
    const name = typeof info?.validated === 'string' ? info.validated : ''
    if (localWarning) {
      if (!localAllowed) return null
      const message = [
        'Elixir doesn’t recognize this signer. Native libraries in this APK can run with your Windows permissions and access local data.',
        details(info?.file, name, 'Build ' + validatedCode),
        signer && 'Signer  ' + signer,
        'SHA-256  ' + digest,
      ].filter(Boolean).join('\n\n')
      if (!await confirmAction('Install this unofficial APK?', message, 'Install APK')) return null
      return host('install-local', { code: validatedCode, abi, approvedSha256: digest })
    }
    return host('install-local', { code: validatedCode, abi })
  })

  return <div className="developer">
    {error && <Notice action={() => setAttempt(attempt + 1)}>{error}</Notice>}
    {!info ? <div className="cfg-loading" role="status">Loading developer tools…</div> : <>
      <Section title="Unsigned packages">
        <Row label="Allow unofficial APKs" hint={unofficial && !allowLocal
          ? 'The unofficial APK is still installed. This setting only affects new installations.'
          : 'Accept locally selected APKs from other publishers. Elixir still checks the package name, x86_64 engine, version and APK signature.'}>
          <Toggle label="Allow unofficial APKs" checked={allowLocal} disabled={locked} onChange={changePolicy} />
        </Row>
      </Section>
      <Section title="Custom Roblox APK">
        <Row label="Roblox package" hint="Choose a local APK, APKM or XAPK with the x86_64 engine.">
          <button type="button" className="cfg-button" disabled={locked || !info.canValidate}
            title="Select an APK, APKM or XAPK file" onClick={() => void pickApk()}>
            <FileArrowUp size={16} /> Choose APK
          </button>
        </Row>
        {busy && <div className="install-progress" role="status">
          <span>{status || 'Checking the package…'}</span>
          <ProgressBar value={info.progress} label="Custom APK progress" />
          {info.progress >= 0 && <span>{info.progress}%</span>}
        </div>}
        {!!info.problem && <div className="install-error" role="alert"><span>{info.problem}</span></div>}
        {validatedCode > 0 && <Row label={localWarning ? 'Unofficial APK' : 'Verified package'}
          hint={details(info.file, info.validated, 'Build ' + validatedCode,
            localWarning && (signer ? 'Signer ' + signer.slice(0, 16) + '…' : digest ? 'SHA-256 ' + digest.slice(0, 16) + '…' : 'Choose the APK again'),
            localWarning && !allowLocal && 'Unofficial APKs are disabled')}>
          <button type="button" className="cfg-button cfg-primary" disabled={locked || !localAllowed}
            onClick={() => void installLocal()}>Install file</button>
        </Row>}
        {!!info.code && <Row label="Installed" hint={details('Roblox ' + info.installed, unofficial && 'Unofficial', running && 'Running')} />}
      </Section>
      <Shell />
    </>}
  </div>
}
