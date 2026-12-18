import { useEffect, useId, useRef, useState, type ReactNode } from 'react'
import { ArrowClockwise, ArrowCounterClockwise, CaretDown, CaretLeft, CaretRight, DownloadSimple, FileArrowUp, WarningCircle } from '@phosphor-icons/react'
import { host, chooseApk, confirmAction } from './bridge'
import type { Select, Toggle } from './Settings'
import {ProgressBar} from './Progress'
import './installation.css'

type Data = Record<string, any>
type Props = { state: Data; notify: (text: string) => void; refresh: () => Promise<void>; Toggle: typeof Toggle; Select: typeof Select }
type UpdateKey = 'roblox' | 'updates'
type Build = { name: string; code: number; date: string; bytes: number }
type Release = { version: string; name: string; date: string; notes: string; installed: boolean; prerelease: boolean }
const pageSize = 4
const details = (...fields: (string | false | undefined)[]) => fields.filter(Boolean).join('  ·  ')
const describe = (err: unknown) => err instanceof Error ? err.message : String(err)
const dates = new Intl.DateTimeFormat(undefined, { year: 'numeric', month: 'short', day: 'numeric', timeZone: 'UTC' })

function date(input: string) {
  const stamp = Date.parse(input)
  return Number.isFinite(stamp) ? dates.format(stamp) : input
}

function Row({ title, hint, children }: { title: string; hint?: string; children?: ReactNode }) {
  return <div className="cfg-row">
    <div className="cfg-name"><span>{title}</span>{hint && <small>{hint}</small>}</div>
    {children && <div className="cfg-actions">{children}</div>}
  </div>
}

function Catalog<T>({ title, items, loading, locked, reload, note, children }: {
  title: string; items: T[]; loading: boolean; locked: boolean; reload: () => void
  note?: string; children: (item: T) => ReactNode
}) {
  const [requested, setPage] = useState(0)
  const count = Math.ceil(items.length / pageSize)
  const page = Math.max(0, Math.min(requested, count - 1))
  const label = 'Refresh ' + title.toLowerCase()
  return <section className="cfg-group">
    <h3 className="install-catalog">{title}
      <small>{loading ? 'Checking…' : items.length || ''}</small>
      <div className="install-pages">
        {count > 1 && <>
          <span aria-live="polite">{page + 1} / {count}</span>
          <button type="button" className="cfg-button" aria-label={'Previous page of ' + title}
            disabled={page === 0} onClick={() => setPage(page - 1)}><CaretLeft size={15} /></button>
          <button type="button" className="cfg-button" aria-label={'Next page of ' + title}
            disabled={page + 1 === count} onClick={() => setPage(page + 1)}><CaretRight size={15} /></button>
        </>}
        <button type="button" className="cfg-button" aria-label={label} title={label}
          disabled={loading || locked} onClick={() => { setPage(0); reload() }}><ArrowClockwise size={16} /></button>
      </div>
    </h3>
    {note && <div className="install-info" role="status">{note}</div>}
    <div className="cfg-rows install-entries" key={page}>
      {items.slice(page * pageSize, (page + 1) * pageSize).map(children)}
      {!items.length && !note && <div className="cfg-loading">{loading ? 'Checking for releases…' : 'No releases found. Try refreshing.'}</div>}
    </div>
  </section>
}

function ReleaseRow({ item }: { item: Release }) {
  const [shown, show] = useState(false)
  const notes = useId()
  const title = item.name?.includes(item.version) ? item.name : details('Elixir ' + item.version, item.name)
  return <div className="install-release">
    <Row title={title} hint={details(date(item.date), item.prerelease && 'Preview', item.installed && 'Current')}>
      {!!item.notes?.trim() && <button type="button" className="cfg-button" aria-expanded={shown} aria-controls={notes}
        aria-label={(shown ? 'Hide' : 'Show') + ' notes for ' + item.version} onClick={() => show(!shown)}>
        {shown ? 'Hide notes' : 'Release notes'} <CaretDown size={14} />
      </button>}
    </Row>
    {!!item.notes?.trim() && <div id={notes} className="install-notes" aria-hidden={!shown}>
      <div><div>{item.notes}</div></div>
    </div>}
  </div>
}

export default function Installation({ state, notify, refresh, Toggle, Select }: Props) {
  const [info, setInfo] = useState<Data>()
  const [pending, setPending] = useState(false)
  const [error, setError] = useState('')
  const [attempt, setAttempt] = useState(0)
  const serial = useRef(0)
  const callbacks = useRef({ notify, refresh })
  callbacks.current = { notify, refresh }

  useEffect(() => {
    const ticket = ++serial.current
    async function load() {
      let value = await host('install-read')
      if (ticket !== serial.current) return
      if (!value.versions?.length && !value.versionsLoading && !value.versionsError)
        value = await host('install-versions')
      if (ticket !== serial.current) return
      if (value.launcherStage === 'idle') value = await host('install-releases')
      if (ticket === serial.current) setInfo(value)
    }
    setError('')
    void load().catch(err => { if (ticket === serial.current) setError(describe(err)) })
    return () => { ++serial.current }
  }, [attempt])

  useEffect(() => {
    if (!info || pending || error) return
    const ticket = serial.current
    let stopped = false
    const busy = info.busy || info.versionsLoading || info.launcherStage === 'checking'
    async function poll() {
      let next = await host('install-read', { compact: true })
      if (stopped || ticket !== serial.current) return
      const versionsReady = info!.versionsLoading && !next.versionsLoading
      const finished = info!.busy && !next.busy
      if (versionsReady || finished || (info!.launcherStage === 'checking' && next.launcherStage !== 'checking'))
        next = await host('install-read')
      if (stopped || ticket !== serial.current) return
      setInfo({ ...info, ...next })
      if (finished) await callbacks.current.refresh()
      if (versionsReady && !next.pinned && !next.versionsError && next.code && next.versions?.length)
        callbacks.current.notify(next.versions.some((v: Build) => v.code > next.code)
          ? 'A newer Roblox build is available.' : 'Roblox is up to date.')
    }
    const timer = window.setTimeout(() => {
      void poll().catch(err => { if (!stopped && ticket === serial.current) setError(describe(err)) })
    }, busy ? 450 : 4000)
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

  const abi = info?.abi ?? 'x86_64'
  const arm = abi === 'arm64-v8a'
  const send = (command: string, args?: Data) => run(() => host('install-' + command, { abi, ...args }))
  const retry = <button type="button" className="cfg-button" onClick={() => setAttempt(attempt + 1)}>Retry</button>
  if (!info) return error ? <Row title="Installation unavailable" hint={error}>{retry}</Row>
    : <div className="cfg-loading" role="status">Loading installation details…</div>

  const builds: Build[] = info.versions ?? []
  const releases: Release[] = info.releases ?? []
  const current = Number(info.code || 0)
  const staged = Number(info.stagedCode || 0)
  const unofficial = !!info.installedUnofficial
  const allowLocal = info.allowLocalApks === true
  const localWarning = info.validatedUnofficial === true
  const digest = typeof info.validatedSha256 === 'string' && /^[a-f0-9]{64}$/i.test(info.validatedSha256)
    ? info.validatedSha256 : ''
  const signer = typeof info.validatedSigner === 'string' ? info.validatedSigner : ''
  const localAllowed = !localWarning || (allowLocal && !!digest)
  const latest = builds.reduce((max, v) => Math.max(max, v.code), 0)
  const outdated = !info.pinned && latest > current
  const restore = unofficial && !outdated ? builds.find(build => build.code === current) : undefined
  const checking = current > 0 && !outdated && !restore
  const running = info.running ?? state.running
  const locked = !!info.busy || pending
  const blocked = locked || !!staged
  const stage = info.launcherStage
  const launcherBusy = stage === 'downloading' || stage === 'installing'
  const progress = launcherBusy ? info.launcherProgress : info.progress
  const launcherStatus: Record<string, string> = {
    checking: 'Checking for updates…', current: 'Up to date', available: 'Version ' + info.launcherVersion + ' is available',
    downloading: 'Downloading Elixir…', installing: 'Restarting Elixir…', failed: info.launcherError || 'Could not check for updates.'
  }

  function automatic(key: UpdateKey, label: string, description: string) {
    const checked = !!(key === 'roblox' ? info!.autoUpdate : info!.launcherAutoUpdate)
    return <Row title={label} hint={description}>
      <Toggle label={label} checked={checked}
        disabled={locked || (key === 'updates' && !info!.launcherInstalled)}
        onChange={enabled => run(async () => {
          await host('save', { patch: { [key]: { auto_update: enabled } } })
          return host('install-read')
        })} />
    </Row>
  }

  const changePolicy = (enabled: boolean) => run(async () => {
    if (enabled && !await confirmAction('Allow unofficial APKs?',
      'Elixir will accept locally selected APKs signed by other publishers. Their native code can run with your Windows permissions and access local data. Only choose files from a source you trust.',
      'Allow unofficial APKs')) return null
    return host('install-local-policy', { abi, enabled })
  })

  const install = (kind: 'local' | 'version', code: number, name: string) => run(async () => {
    if (code < Math.max(current, latest) && info.autoUpdate && !await confirmAction('Install Roblox ' + name + '?',
      'This is an older build. Elixir will pause automatic Roblox updates after switching versions.', 'Install version')) return null
    if (kind === 'local' && localWarning) {
      if (!localAllowed) return null
      const message = [
        'Elixir doesn’t recognize this signer. Native libraries in this APK can run with your Windows permissions and access local data.',
        details(info.file, name, 'Build ' + code),
        signer && 'Signer  ' + signer,
        'SHA-256  ' + digest,
      ].filter(Boolean).join('\n\n')
      if (!await confirmAction('Install this unofficial APK?', message, 'Install APK')) return null
      return host('install-local', { code, abi, approvedSha256: digest })
    }
    return host('install-' + kind, { code, abi })
  })

  return <div className="installation">
    {error && <div className="install-error" role="alert"><WarningCircle size={18} /> <span>{error}</span>{retry}</div>}
    <section className="cfg-group">
      <h3>Roblox for Android</h3>
      <div className="cfg-rows">
        {info.armAvailable && <Row title="Architecture" hint={running
          ? 'Close all Roblox windows before switching architectures.'
          : staged ? 'Finish applying the staged update before switching architectures.'
            : arm ? 'Experimental. Elixir translates the ARM64 Android client on this PC.'
              : 'Run the x86_64 Android client directly. Each architecture has its own installation.'}>
          <Select label="Architecture" value={abi} disabled={blocked || running}
            options={[{ id: 'x86_64', name: 'x86_64' }, { id: 'arm64-v8a', name: 'ARM' }]}
            onChange={abi => send('abi', { abi })} />
        </Row>}
        <Row title={current ? details('Roblox ' + info.installed, unofficial && 'Unofficial') : 'Not installed'}
          hint={details(arm ? 'Android ARM64' : 'Android x86-64', !!current && 'Build ' + current, running && 'Running')}>
          {info.canCancel ? <button type="button" className="cfg-button" disabled={pending} onClick={() => send('cancel')}>Cancel</button>
            : <>
              <button type="button" className="cfg-button" disabled={blocked || !info.canValidate}
                title="Select an APK, APKM or XAPK file" onClick={() => run(async () => {
                  const path = await chooseApk()
                  return path ? host('install-validate', { path, abi }) : null
                })}><FileArrowUp size={16} />Choose APK</button>
              <button type="button" className="cfg-button cfg-primary"
                disabled={blocked || !info.canDownload || ((checking || !!restore) && info.versionsLoading)}
                onClick={() => restore ? install('version', restore.code, restore.name) : send(checking ? 'versions' : 'latest')}>
                {checking ? <ArrowClockwise size={16} /> : <DownloadSimple size={16} />}
                {restore ? 'Install official' : !current ? 'Install Roblox' : outdated ? 'Update' : 'Check for updates'}
              </button>
            </>}
        </Row>
        {info.busy && <div className="install-progress" role="status">
          <span>{launcherBusy ? launcherStatus[stage] : info.status || 'Installing Roblox…'}</span>
          <ProgressBar value={progress} label="Installation progress"/>
          {progress >= 0 && <span>{progress}%</span>}
        </div>}
        {staged > 0 && <Row title="Update ready" hint={'Roblox ' + info.staged + ' will be applied after Roblox closes.'} />}
        {info.problem && <div className="install-error" role="alert"><WarningCircle size={18}/><span>{info.problem}</span></div>}
        <Row title="Allow unofficial APKs" hint={unofficial && !allowLocal
          ? 'The unofficial APK is still installed. This setting only affects new installations.'
          : 'Accept signed local APKs from unrecognized publishers. Extra files are kept.'}>
          <Toggle label="Allow unofficial APKs" checked={allowLocal} disabled={blocked} onChange={changePolicy} />
        </Row>
        {info.validatedCode > 0 && <Row title={localWarning ? 'Unofficial APK' : 'Verified package'}
          hint={details(info.file, info.validated, 'Build ' + info.validatedCode,
            localWarning && (signer ? 'Signer ' + signer.slice(0, 16) + '…' : digest ? 'SHA-256 ' + digest.slice(0, 16) + '…' : 'Choose the APK again'),
            localWarning && !allowLocal && 'Unofficial APKs are disabled')}>
          <button type="button" className="cfg-button cfg-primary" disabled={blocked || !localAllowed}
            onClick={() => install('local', info.validatedCode, info.validated)}>Install file</button>
        </Row>}
        {automatic('roblox', 'Automatic Roblox updates', 'Install new signed Android builds when Elixir starts.')}
        {info.previousCode > 0 && <Row title={'Previous version · ' + info.previous}
          hint={running ? 'Close Roblox to roll back.' : info.previousRestoresData ? 'Data backup available' : 'Keeps current game data'}>
          <button type="button" className="cfg-button" disabled={blocked || running} onClick={() => run(async () => {
            const message = info.previousRestoresData
              ? 'Elixir will back up the current game data and restore the data saved before the update.'
              : 'Your game data will stay as it is.'
            const pause = info.previousCode < current && info.autoUpdate ? ' Automatic Roblox updates will pause.' : ''
            return await confirmAction('Switch back to Roblox ' + info.previous + '?', message + pause, 'Roll back')
              ? host('install-rollback', { code: info.previousCode, abi }) : null
          })}><ArrowCounterClockwise size={16} />Roll back</button>
        </Row>}
      </div>
    </section>
    <Catalog key={abi} title="Roblox versions" items={builds} loading={!!info.versionsLoading} locked={locked}
      reload={() => send('versions')} note={info.versionsError || (info.pinned ? 'The live list is unavailable. Showing the bundled release.' : '')}>
      {build => <Row key={build.code} title={details(build.name, build.code === latest && !info.pinned && 'Latest')}
        hint={details('Build ' + build.code, date(build.date), build.bytes > 0 && (build.bytes / 1048576).toFixed(1) + ' MB')}>
        <button type="button" className="cfg-button" aria-label={(build.code === current && unofficial ? 'Install official Roblox ' : 'Install Roblox ') + build.name}
          disabled={blocked || !info.canDownload || info.versionsLoading || (build.code === current && !unofficial)}
          onClick={() => install('version', build.code, build.name)}>
          {build.code === current ? (unofficial ? 'Install official' : 'Installed') : build.code === staged ? 'Ready' : 'Install'}
        </button>
      </Row>}
    </Catalog>
    <section className="cfg-group">
      <h3>Elixir</h3>
      <div className="cfg-rows">
        <Row title={'Elixir ' + info.currentVersion} hint={details(launcherStatus[stage], !info.launcherInstalled && 'Standalone copy')}>
          {stage === 'available' && info.launcherInstalled && <button type="button" disabled={running || locked}
            className="cfg-button cfg-primary" onClick={() => run(async () =>
              await confirmAction('Update to Elixir ' + info.launcherVersion + '?',
                'Elixir will restart after downloading the update.', 'Update & restart') ? host('install-update') : null
            )}>Update &amp; restart</button>}
        </Row>
        {automatic('updates', 'Automatic Elixir updates', info.launcherInstalled
          ? 'Check for launcher updates at startup.' : 'Self-updates require an installed copy of Elixir.')}
      </div>
    </section>
    <Catalog title="Release history" items={releases} loading={stage === 'checking'} locked={locked}
      reload={() => send('releases', { fresh: true })}>
      {release => <ReleaseRow key={release.version} item={release} />}
    </Catalog>
  </div>
}
