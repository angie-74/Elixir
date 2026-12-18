export function smoothWheel() {
  const reduced = window.matchMedia('(prefers-reduced-motion: reduce)')
  let active: HTMLElement | undefined
  let frame = 0
  let target = 0
  let previous = 0
  let lastTime = 0

  function stop() {
    cancelAnimationFrame(frame)
    active = undefined
    frame = 0
  }

  function step(now:number) {
    const pane = active
    if (reduced.matches || !pane?.isConnected || Math.abs(previous - pane.scrollTop) > 1) return stop()
    const distance = target - previous
    const elapsed = Math.max(1, Math.min(now - lastTime, 64))
    const next = Math.abs(distance) < 2 ? target : previous + distance * (1 - Math.exp(-elapsed / 58))
    pane.scrollTo({top:next, behavior:'instant'})
    lastTime = now
    if (next === target || pane.scrollTop === previous) {
      pane.scrollTo({top:target, behavior:'instant'})
      return stop()
    }
    previous = pane.scrollTop
    frame = requestAnimationFrame(step)
  }

  function wheel(event:WheelEvent) {
    if (reduced.matches || event.ctrlKey || event.shiftKey || event.defaultPrevented || !event.deltaY || event.deltaX) return
    if (event.deltaMode === 0 && Math.abs(event.deltaY) < 40) return stop()
    for (const pane of event.composedPath()) {
      if (!(pane instanceof HTMLElement)) continue
      if (pane instanceof HTMLTextAreaElement) return stop()
      const max = pane.scrollHeight - pane.clientHeight
      if (max < 1 || !/^(auto|scroll)$/.test(getComputedStyle(pane).overflowY)) continue
      const delta = event.deltaY * (event.deltaMode === 1 ? 18 : event.deltaMode === 2 ? pane.clientHeight : 1)
      if (active !== pane || (target - pane.scrollTop) * delta < 0) {
        stop()
        target = pane.scrollTop
      }
      target = Math.max(0, Math.min(max, target + delta))
      if (target === pane.scrollTop) return stop()
      event.preventDefault()
      if (!frame) {
        active = pane
        previous = pane.scrollTop
        lastTime = performance.now()
        frame = requestAnimationFrame(step)
      }
      return
    }
  }

  document.addEventListener('wheel',wheel,{passive:false})
  document.addEventListener('pointerdown',stop,true)
  document.addEventListener('keydown',stop,true)
  return () => {
    stop()
    document.removeEventListener('wheel',wheel)
    document.removeEventListener('pointerdown',stop,true)
    document.removeEventListener('keydown',stop,true)
  }
}
