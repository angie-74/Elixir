param(
  [Parameter(Mandatory=$true)][string]$Source,
  [Parameter(Mandatory=$true)][string]$Build,
  [string]$AndroidSdk=$env:ANDROID_HOME,
  [string]$NdkBin,
  [string]$Jdk=$env:JAVA_HOME,
  [string]$WorkRoot=[System.IO.Path]::GetTempPath()
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version 3
$src=(Resolve-Path -LiteralPath $Source).Path
$buildDir=(Resolve-Path -LiteralPath $Build).Path
if (!$AndroidSdk) { $AndroidSdk=$env:ANDROID_SDK_ROOT }
if (!$AndroidSdk) { $AndroidSdk=Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$AndroidSdk=(Resolve-Path -LiteralPath $AndroidSdk).Path
if (!$NdkBin) {
  $ndk=Get-ChildItem -LiteralPath "$AndroidSdk\ndk" -Directory | Where-Object Name -Match '^\d+(\.\d+){1,3}$' | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
  if (!$ndk) { throw 'Specify -NdkBin with the NDK LLVM toolchain bin directory.' }
  $NdkBin=Join-Path $ndk.FullName 'toolchains\llvm\prebuilt\windows-x86_64\bin'
}
$NdkBin=(Resolve-Path -LiteralPath $NdkBin).Path
if (!$Jdk) { $Jdk=Split-Path (Split-Path (Get-Command keytool.exe).Source -Parent) -Parent }
$Jdk=(Resolve-Path -LiteralPath $Jdk).Path
$compiler=Join-Path $NdkBin 'clang-cl.exe'
$linker=(Get-Command link.exe).Source
$python=Get-Command py.exe -ErrorAction SilentlyContinue
$pythonArgs=@()
if (!$python) { $python=Get-Command python.exe } else { $pythonArgs=@('-3') }
$test=Join-Path $PSScriptRoot 'test.cc'
$fixtures=Join-Path $PSScriptRoot 'fixture'
$flags=@('/nologo','/std:c++17','/MT','/EHsc','/O2','/Gw','/Gy','/utf-8','/DNDEBUG','/DNOMINMAX','/DWIN32_LEAN_AND_MEAN','/DUNICODE','/D_UNICODE','/D_WIN32_WINNT=0x0A00','/DELIXIR_HAS_ARM64=1','/DELIXIR_WITH_ROBLOX_DOWNLOAD=1',"/I$src\include","/I$src\src","/I$src\launcher","/I$src\tools\apk_tool")
$links=@('/nologo','/ENTRY:wmainCRTStartup','/OPT:REF','/OPT:ICF',"/LIBPATH:$buildDir","/LIBPATH:$buildDir\_deps\zlib-build",'elixir_apk.lib','elixir_minizip.lib','zlibstatic.lib','bcrypt.lib','crypt32.lib','kernel32.lib','user32.lib','shell32.lib','advapi32.lib','ole32.lib','oleaut32.lib','propsys.lib','uuid.lib','gdi32.lib')
$work=Join-Path (Resolve-Path -LiteralPath $WorkRoot).Path ('apk-'+[guid]::NewGuid().ToString('N').Substring(0,10))
New-Item -ItemType Directory -Path $work | Out-Null
Push-Location -LiteralPath $work
try {
  Write-Output "Test output in $work"
  '#define ELIXIR_VERSION "test"' | Set-Content -LiteralPath testversion.h -Encoding ascii
  & $compiler @flags /FItestversion.h /c "$src\tools\apk_tool\main.cc" "$src\launcher\core\apk_component.cc" "$src\launcher\core\roblox_download.cc" $test
  if ($LASTEXITCODE) { throw 'Compilation failed.' }
  & $linker main.obj elixir_apk_tool_lib.lib /OUT:fixture_tool.exe @links
  if ($LASTEXITCODE) { throw 'APK tool link failed.' }
  & $linker test.obj apk_component.obj roblox_download.obj elixir_launcher_core.lib elixir_roblox_launch_link.lib elixir_apk_download.lib winhttp.lib dxgi.lib shlwapi.lib xmllite.lib windowscodecs.lib version.lib /OUT:verify_fixtures.exe @links
  if ($LASTEXITCODE) { throw 'Tests failed to link.' }
  & $python.Source @pythonArgs -B "$PSScriptRoot\fixtures.py" $AndroidSdk $NdkBin $Jdk $fixtures "$work\synthetic"
  if ($LASTEXITCODE) { throw 'Fixture generation failed.' }
  & "$work\verify_fixtures.exe"
  if ($LASTEXITCODE) { throw 'APK verification regression.' }
} finally {
  Pop-Location
}
