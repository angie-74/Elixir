import { useEffect, useRef, useState } from 'react'
import { GameController, MagnifyingGlass, X } from '@phosphor-icons/react'
import { artwork, type Experience } from './bridge'

export function useCover(game: Experience | undefined, kind: 'icon' | 'banner') {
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

export function Cover({ game }: { game: Experience }) {
  const ref = useRef<HTMLSpanElement>(null)
  const [visible, setVisible] = useState(false)
  useEffect(() => {
    const observer = new IntersectionObserver(entries => {
      if (entries.some(e => e.isIntersecting)) {
        setVisible(true)
        observer.disconnect()
      }
    }, { rootMargin: '180px' })
    observer.observe(ref.current!)
    return () => observer.disconnect()
  }, [])
  const icon = useCover(visible ? game : undefined, 'icon')
  return <span className="cover" ref={ref}>
    {icon ? <img alt="" draggable={false} src={icon} /> : <><GameController size={22} /><span>{game.title}</span></>}
  </span>
}

export function SearchField({ value, onChange, placeholder, autoFocus = false }:
  { value: string; onChange: (value: string) => void; placeholder: string; autoFocus?: boolean }) {
  return <label className="search-field"><MagnifyingGlass size={18} />
    <input value={value} placeholder={placeholder} aria-label={placeholder} autoFocus={autoFocus}
      onChange={e => onChange(e.target.value)} />
    {value && <button type="button" className="bare" aria-label="Clear search" onClick={() => onChange('')}><X /></button>}
  </label>
}
