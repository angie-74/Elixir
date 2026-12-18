param(
  [Parameter(Mandatory)][string]$Client,
  [Parameter(Mandatory)][string]$AppDirectory,
  [Parameter(Mandatory)][string]$GuestRuntime,
  [Parameter(Mandatory)][string]$ClientSettings,
  [Parameter(Mandatory)][string]$VersionCode,
  [ValidateSet('arm64-v8a','x86_64')][string]$Abi = 'arm64-v8a',
  [ValidateRange(1,100)][int]$Pairs = 3,
  [ValidateRange(1000,300000)][int]$StopAfter = 70000,
  [switch]$Trace
)
$ErrorActionPreference = 'Stop'
$clientPath = (Resolve-Path -LiteralPath $Client).Path
$app = (Resolve-Path -LiteralPath $AppDirectory).Path
$runtime = (Resolve-Path -LiteralPath $GuestRuntime).Path
$settingsFile = (Resolve-Path -LiteralPath $ClientSettings).Path
if ($VersionCode -notmatch '^\d+$') { throw 'VersionCode must be numeric.' }
$root = Join-Path ([IO.Path]::GetTempPath()) ('elixir-startup-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null
Write-Host "Local diagnostics in $root"
function Measure-ElixirClient([string]$Kind, [int]$Pair, [string]$Data) {
  $sample = Join-Path $root "$Pair-$Kind"
  New-Item -ItemType Directory -Path $sample | Out-Null
  $log = Join-Path $sample 'stderr.log'
  $argsList = @('--data-dir',('"' + $Data + '"'),'--app-dir',('"' + $app + '"'),
    '--package','com.roblox.client','--version-code',$VersionCode,'--abi',$Abi,
    '--guest-runtime',('"' + $runtime + '"'),'--stop-after',$StopAfter)
  $timer = [Diagnostics.Stopwatch]::StartNew()
  $process = Start-Process -PassThru -WindowStyle Hidden -FilePath $clientPath -ArgumentList $argsList -WorkingDirectory $sample -RedirectStandardError $log -RedirectStandardOutput "$sample\stdout.log"
  $first = $null
  $peak = 0
  $cpu = $null
  $reader = [IO.StreamReader]::new([IO.FileStream]::new($log,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite))
  try {
    $tail = ''
    while (!$process.WaitForExit(80)) {
      if (!$first) {
        $tail += $reader.ReadToEnd()
        if ($tail.Contains('first frame presented ')) {
          $first = $timer.ElapsedMilliseconds
          $cpu = [math]::Round($process.TotalProcessorTime.TotalMilliseconds)
        }
        if ($tail.Length -gt 1000) { $tail = $tail.Substring($tail.Length - 600) }
      }
      $process.Refresh()
      $peak = [math]::Max($peak, $process.WorkingSet64)
      if ($timer.ElapsedMilliseconds -gt $StopAfter + 180000) {
        throw "Test client $($process.Id) did not exit in time. See $log."
      }
    }
  } finally {
    $reader.Dispose()
  }
  $text = [IO.File]::ReadAllText($log)
  $active = [regex]::Match($text,'Z,([0-9]+\.[0-9]+),[^\r\n]*RenderJob::setStartupThrottle: true')
  $restored = [regex]::Match($text,'Z,([0-9]+\.[0-9]+),[^\r\n]*RenderJob::setStartupThrottle: false')
  $throttle = 'unobserved'
  $duration = $null
  if ($text.Contains('startup throttle safety timeout triggered')) {
    $throttle = 'timeout'
  } elseif ($active.Success -and $restored.Success -and $restored.Index -gt $active.Index) {
    $throttle = 'released'
  } elseif ($active.Success) {
    $throttle = 'pending'
  }
  if ($active.Success -and $restored.Success -and $restored.Index -gt $active.Index) {
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $duration = [math]::Round(1000 * ([double]::Parse($restored.Groups[1].Value,$culture) - [double]::Parse($active.Groups[1].Value,$culture)))
  }
  $row = [pscustomobject]@{
    Pair = $Pair
    Profile = $Kind
    Exit = $process.ExitCode
    FirstFrameMs = $first
    LibraryMs = [regex]::Match($text,'loaded libroblox.so in (\d+)').Groups[1].Value
    NativeInitMs = [regex]::Match($text,'steps in (\d+) ms').Groups[1].Value
    WindowToFrameMs = [regex]::Match($text,'first frame presented (\d+)').Groups[1].Value
    Throttle = $throttle
    ThrottleMs = $duration
    CpuToFrameMs = $cpu
    PeakWorkingMiB = [math]::Round($peak/1MB)
  }
  $format = if ($PSVersionTable.PSVersion.Major -lt 6) { @{NoTypeInformation=$true} } else { @{} }
  $row | Export-Csv -Path "$root\results.csv" -Append @format
  if ($row.Exit -ne 0 -or !$row.FirstFrameMs) { throw "Startup failed. See $log." }
  $row
}
$environment = @{
  MOCKTAIL_HEADLESS = '0'
  MOCKTAIL_FETCH_CLIENT_SETTINGS = '0'
  MOCKTAIL_CLIENT_SETTINGS_AUTO_UPDATE = '0'
  MOCKTAIL_CLIENT_SETTINGS_JSON_FILE = $settingsFile
  ELIXIR_STARTUP_TRACE = [int]$Trace.IsPresent
}
$previous = @{}
try {
  foreach ($key in $environment.Keys) {
    $previous[$key] = [Environment]::GetEnvironmentVariable($key)
    [Environment]::SetEnvironmentVariable($key,[string]$environment[$key])
  }
  $rows = foreach ($pair in 1..$Pairs) {
    $data = Join-Path $root "profile-$pair"
    Measure-ElixirClient cold $pair $data
    Measure-ElixirClient warm $pair $data
  }
} finally {
  foreach ($key in $previous.Keys) { [Environment]::SetEnvironmentVariable($key,$previous[$key]) }
}
$rows | Format-Table
foreach ($kind in 'cold','warm') {
  $values = @($rows | Where-Object Profile -eq $kind | Select-Object -ExpandProperty FirstFrameMs | Sort-Object)
  $median = ($values[[int][math]::Floor(($Pairs-1)/2)] + $values[[int][math]::Floor($Pairs/2)]) / 2
  $p95 = $values[[int][math]::Ceiling($Pairs*0.95)-1]
  Write-Host "$kind ($Pairs samples) median $median ms, P95 $p95 ms"
}
