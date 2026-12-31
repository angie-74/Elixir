import { useId, useLayoutEffect, useRef, useState, type CSSProperties, type KeyboardEvent as ReactKeyEvent, type ReactNode } from 'react'
import { createPortal } from 'react-dom'
import { CaretDown, Minus, Plus, WarningCircle } from '@phosphor-icons/react'

export type Data = Record<string, any>
export type Value = string | number | boolean
export type Choice = { id: string; name: string }
export type Notify = (message: string) => void

export const describe = (error: unknown) => error instanceof Error ? error.message : String(error)
export const choices = (labels: string[]) => labels.map((name, i) => ({ id: String(i), name }))

export function Dialog({ children, close, name }: { children: ReactNode; close: () => void; name: string }) {
  const ref = useRef<HTMLDialogElement>(null)
  useLayoutEffect(() => {
    const modal = ref.current!
    modal.showModal()
    modal.querySelector<HTMLElement>('[data-focus], input')?.focus()
    return () => modal.close()
  }, [])
  return <dialog ref={ref} aria-label={name} onCancel={e => { e.preventDefault(); close() }}
    onClick={e => { if (e.target === ref.current) close() }}><div className="dialog-inner">{children}</div></dialog>
}

export function Section({ title, children }: { title: string; children: ReactNode }) {
  return <section className="cfg-group"><h3>{title}</h3><div className="cfg-rows">{children}</div></section>
}

export function Row({ label, hint, children, className }: {
  label: string; hint?: ReactNode; children?: ReactNode; className?: string
}) {
  return <div className={className ? 'cfg-row ' + className : 'cfg-row'}>
    <div className="cfg-name"><span>{label}</span>{hint && <small>{hint}</small>}</div>
    {children && <div className="cfg-actions">{children}</div>}
  </div>
}

export function Notice({ children, action, label = 'Retry' }: { children: ReactNode; action?: () => void; label?: string }) {
  return <div className="cfg-notice" role="status"><WarningCircle size={18} /><span>{children}</span>
    {action && <button type="button" className="cfg-button" onClick={action}>{label}</button>}
  </div>
}

export function Checkmark() {
  return <svg className="cfg-mark" aria-hidden="true" viewBox="0 0 16 16" width={16} height={16}
    fill="none" stroke="currentColor" strokeWidth={2.1} strokeLinecap="round" strokeLinejoin="round">
    <path pathLength={1} d="M2.7 8.2 6.25 11.7 13.4 4.4" />
  </svg>
}

export function Toggle({ label, checked, onChange, disabled }: {
  label: string; checked: boolean; onChange: (next: boolean) => void; disabled?: boolean
}) {
  return <button type="button" role="checkbox" aria-label={label} aria-checked={checked} className="cfg-switch"
    disabled={disabled} onClick={() => onChange(!checked)}>
    <span className="cfg-switch-knob"><Checkmark /></span>
  </button>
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
      <span key={value}>{title}</span><CaretDown size={13} weight="bold" />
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

export function Range({ label, value, min, max, step = 1, suffix = '%', text, disabled, onChange }: {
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

export function Stepper({ label, value, min, max, step = 1, suffix = '', text, disabled, onChange }: {
  label: string; value: number; min: number; max: number; step?: number; suffix?: string; text?: string
  disabled?: boolean; onChange: (next: number) => void
}) {
  return <div className="cfg-stepper" role="group" aria-label={label}>
    <output aria-live="polite">{text ?? value + suffix}</output>
    <button type="button" className="cfg-step" aria-label={'Decrease ' + label} title={'Decrease ' + label}
      disabled={disabled || value <= min} onClick={() => onChange(Math.max(min, value - step))}><Minus size={15} weight="bold" /></button>
    <button type="button" className="cfg-step" aria-label={'Increase ' + label} title={'Increase ' + label}
      disabled={disabled || value >= max} onClick={() => onChange(Math.min(max, value + step))}><Plus size={15} weight="bold" /></button>
  </div>
}
