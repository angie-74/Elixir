import { invoke } from '@tauri-apps/api/core'

export type Data = Record<string, any>
export type Game = {
  place: string
  universe: string
  title: string
  creator: string
  day: string
  duration: string
  seconds: number
  playing: boolean
  rejoin: boolean
}
export type Experience = Pick<Game, 'universe' | 'place' | 'title' | 'creator'>
export type GameStats = {universe:string; playing?:number; rating?:number}
export type CatalogGame = Experience & GameStats & {description?:string}
export type Story = {source: string; title: string; url: string; urgent: boolean}
export type Choice = {label: string; cancel?: boolean; page?: string; kind?: 'account' | 'add-account'; userId?: string}
export type Question = {title: string; body: string; actions: Choice[]; reply: (index: number) => void}

export type Layout = {animations:boolean; news:boolean; compact?:boolean; pins?:string[]; profilePins?:Record<string,string[]>}
export const saveLayout = (layout:Layout) => invoke<void>('save_layout',{layout})
export const startup = () => invoke<{page: string; version: string; layout?:Layout}>('startup')
export const chrome = (action: string) => invoke<void>('window_action', {action})
export const chooseApk = () => invoke<string | null>('pick_apk')
export const chooseJson = () => invoke<string | null>('import_flags')
export const openLink = (url: string) => invoke<void>('open_external', {url})
export const news = (refresh=false) => invoke<Story[]>('news',{refresh})

export async function host(action: string, extra: Data = {}): Promise<Data> {
  const result = await invoke<Data>('host', {request: {...extra, action}})
  if (result.error) throw new Error(result.error)
  return result
}

export function ask(title: string, body: string, actions: Choice[]) {
  return new Promise<number>(reply => {
    window.dispatchEvent(new CustomEvent<Question>('elixir-question', {detail:{title, body, actions, reply}}))
  })
}

export async function confirmAction(title: string, body: string, label: string) {
  return await ask(title, body, [{label}, {label:'Cancel', cancel:true}]) === 0
}

export type ChartCategory = {id:string;name:string}
export const categories = () => invoke<ChartCategory[]>('chart_categories')
export const catalog = (query:string, refresh:boolean, category:string) => invoke<CatalogGame[]>('catalog',{query,refresh,category})
export const profileGames = (user:string, favorites:boolean) => invoke<CatalogGame[]>('profile_games',{user,favorites})
export const gameStats = (universes:string[]) => invoke<GameStats[]>('game_stats',{universes})

const images = new Map<string, Promise<string | null>>()
export function artwork(game: Experience, kind: 'banner' | 'icon') {
  const {universe, place} = game
  const key = kind + ':' + (universe || '0') + ':' + place
  const cached = images.get(key)
  if (cached) return cached
  const result = invoke<string | null>('artwork', {universe:universe || '0', place, kind:'duration' in game ? kind : 'catalog-' + kind})
    .catch(() => null)
    .then(url => {
      if (!url && images.get(key) === result) images.delete(key)
      return url
    })
  if (images.size >= 36) images.delete(images.keys().next().value!)
  images.set(key, result)
  return result
}
