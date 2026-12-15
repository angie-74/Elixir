param(
  [Parameter(Mandatory=$true)][string]$BuildDir
)
$ErrorActionPreference = 'Stop'
$launcher = Get-Item -LiteralPath (Join-Path $BuildDir 'Elixir.exe')
$source = Get-Item -LiteralPath (Join-Path $BuildDir 'game\ElixirGameClient.exe')
$expected = (Get-FileHash -LiteralPath $source.FullName).Hash
$version = $launcher.VersionInfo.ProductVersion
$testRoot = Join-Path $BuildDir ('client check ' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $testRoot | Out-Null
$client = Join-Path $testRoot "bundled\client\$version\ElixirGameClient.exe"

function Start-ClientCheck([string]$Program, [string]$Name, [string[]]$Options) {
  $parameters = $Options + @('--data-dir', ('"' + $testRoot + '"'))
  Start-Process -PassThru -WindowStyle Hidden -FilePath $Program -WorkingDirectory $BuildDir -ArgumentList $parameters -RedirectStandardOutput "$testRoot\$Name.out" -RedirectStandardError "$testRoot\$Name.err"
}

function Confirm-ClientExit($Process) {
  if (!$Process.WaitForExit(30000) -or $Process.ExitCode -ne 0) {
    throw "Client check failed for PID $($Process.Id) in $testRoot"
  }
}

$jobs = foreach ($i in 1..3) {
  Start-ClientCheck $launcher.FullName "start$i" @('--elixir-runtime','--version')
}
foreach ($job in $jobs) { Confirm-ClientExit $job }
if ((Get-FileHash -LiteralPath $client).Hash -ne $expected) { throw 'Embedded game client mismatch' }
$info = (Get-Item -LiteralPath $client).VersionInfo
if ($info.FileDescription -ne 'Elixir Game Client' -or $info.OriginalFilename -ne 'ElixirGameClient.exe' -or $info.ProductVersion -ne $version) {
  throw 'Wrong game client identity'
}
if (!(Select-String -LiteralPath "$testRoot\start1.out" -SimpleMatch "elixir-runtime $version" -Quiet)) {
  throw 'Legacy runtime output failed'
}
$direct = Start-ClientCheck $client 'direct' @('--print-runtime-flags','--renderer','angle-vulkan','--frame-rate-cap','500')
if (!$direct.HasExited -and $direct.ProcessName -ne 'ElixirGameClient') { throw 'Wrong running image' }
Confirm-ClientExit $direct
if (!(Get-Content -LiteralPath "$testRoot\direct.out" -Raw | ConvertFrom-Json)) { throw 'Missing runtime settings' }
[IO.File]::WriteAllText($client, 'invalid test copy')
Confirm-ClientExit (Start-ClientCheck $launcher.FullName 'repair' @('--elixir-runtime','--version'))
if ((Get-FileHash -LiteralPath $client).Hash -ne $expected) { throw 'Client repair failed' }
"Elixir Game Client $version verified in $testRoot"
