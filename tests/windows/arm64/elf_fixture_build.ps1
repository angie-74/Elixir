param([Parameter(Mandatory=$true)][string]$Output, [string]$Ndk = $env:ELIXIR_NDK)
$ErrorActionPreference = 'Stop'
if (!$Ndk) { throw 'Set ELIXIR_NDK or pass -Ndk.' }
$clang = Join-Path $Ndk 'toolchains\llvm\prebuilt\windows-x86_64\bin\clang.exe'
$source = Join-Path $PSScriptRoot 'elf_fixture.c'
$definition = Join-Path $PSScriptRoot 'elf_provider.map'
New-Item -ItemType Directory -Path $Output -Force | Out-Null
$provider = Join-Path $Output 'libprovider.so'
$target = @('--target=aarch64-linux-android31', '-O2', '-fPIC', '-nostdlib', '-shared', '-Wl,-z,relro,-z,now', '-fno-stack-protector')
& $clang @target $source '-DPROVIDER=1' '-Wl,--hash-style=sysv,-soname,libprovider.so' "-Wl,--version-script=$definition" -o $provider
if ($LASTEXITCODE) { throw 'Provider fixture build failed' }
foreach ($mode in 'none','android','relr','mixed','legacy') {
  $pack = switch ($mode) {
    'legacy' { '-Wl,--pack-dyn-relocs=android+relr,--use-android-relr-tags' }
    'mixed' { '-Wl,--pack-dyn-relocs=android+relr,--no-use-android-relr-tags' }
    'relr' { '-Wl,--pack-dyn-relocs=relr,--no-use-android-relr-tags' }
    default { "-Wl,--pack-dyn-relocs=$mode" }
  }
  $file = Join-Path $Output "lib$mode.so"
  & $clang @target $source '-Wl,--hash-style=gnu,-soname,libconsumer.so' $pack $provider '-Wl,--strip-all' -o $file
  if ($LASTEXITCODE) { throw "Consumer fixture build failed ($mode)" }
}

$armRuntime = Join-Path $PSScriptRoot 'android_fixture.c'
& $clang '--target=aarch64-linux-android31' -fPIC -shared -O2 -fno-builtin '-Wl,--pack-dyn-relocs=android+relr' '-Wl,-soname,libarmfixture.so' $armRuntime -o (Join-Path $Output 'libarmfixture.so') -lm -ldl
if ($LASTEXITCODE) { throw 'ARM64 Android fixture build failed' }
$sl = Join-Path $PSScriptRoot 'opensl_fixture.c'
& $clang '--target=aarch64-linux-android29' -O2 -fPIC -shared -nostdlib -fno-stack-protector '-Wl,--pack-dyn-relocs=android+relr,-soname,libopensl_fixture.so' $sl -lOpenSLES -o (Join-Path $Output 'libopensl_fixture.so')
if ($LASTEXITCODE) { throw 'ARM64 OpenSL fixture build failed' }
