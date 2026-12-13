import {useState} from 'react'
import {ArrowClockwise, ArrowUpRight, Bell, Pulse} from '@phosphor-icons/react'
import {type Story, openLink} from './bridge'

const logos:Record<string,string> = {'Google News':'google-news.png', Newsroom:'newsroom.png', DevForum:'studio.ico'}

export function Source({name}: {name:string}) {
  if (name === 'All') return null
  if (logos[name]) return <img className="source" src={'/' + logos[name]} alt=""/>
  return name === 'Status' ? <Pulse className="source status-mark"/> : <Bell className="source bell-mark"/>
}

type Props = {stories:Story[]; loading:boolean}

export function Stories({stories,loading}:Props) {
  if (!stories.length) return <p className="empty">{loading ? 'Loading news…' : 'No stories available.'}</p>
  return <div className="stories">
    {stories.map(({source, title, url, urgent}, i) =>
      <button className="story" key={url + i} title={title} onClick={() => openLink(url)} style={{animationDelay:Math.min(i, 5)*35 + 'ms'}}>
        <span><Source name={source}/>{urgent ? 'Service alert' : source}<ArrowUpRight/></span>
        <strong>{title}</strong>
      </button>
    )}
  </div>
}

export default function News({stories,loading,refresh}:Props & {refresh:()=>void}) {
  const [filter, set] = useState('All')
  return <main className="subpage">
    <div className="page-head">
      <h1>Latest news</h1>
      <button disabled={loading} onClick={() => refresh()}><ArrowClockwise className={loading ? 'spinner' : ''}/>Refresh</button>
    </div>
    <div className="toolbar filters">
      {['All','Newsroom','Announcements','DevForum','Status','Google News'].map(source =>
        <button key={source} aria-pressed={source === filter} onClick={() => set(source)}><Source name={source}/>{source}</button>
      )}
    </div>
    <div className="scroll panel-body" key={filter}>
      <Stories stories={filter === 'All' ? stories : stories.filter(s => s.source === filter)} loading={loading}/>
    </div>
  </main>
}
