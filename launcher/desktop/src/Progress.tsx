import './progress.css'

export function ProgressBar({value,label}:{value?:number; label:string}) {
  const percent = value != null && Number.isFinite(value) && value >= 0 ? Math.min(100,value) : undefined
  return <div className="progress-track" role="progressbar" aria-label={label}
      aria-valuemin={0} aria-valuemax={100} aria-valuenow={percent}>
    {percent === undefined ? <span className="sweep"/> :
      <span className="progress-fill" style={{transform:'scaleX(' + percent/100 + ')'}}/>}
  </div>
}

export function LaunchProgress({message,value,cancel}:{message:string;value?:number;cancel?:()=>void}) {
  return <aside className="launch-progress" aria-live="polite" aria-label="Launcher status">
    <img src="/elixir.png" alt=""/>
    <div className="progress-content">
      <div className="progress-title">
        <span>{message}</span>
        {value != null && value >= 0 && !message.includes('%') && <small>{Math.min(100,Math.round(value))}%</small>}
      </div>
      <ProgressBar value={value} label={message}/>
    </div>
    {cancel && <button onClick={cancel}>Cancel</button>}
  </aside>
}
