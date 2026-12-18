# Android architectures on Windows

Elixir runs on x64 Windows. Choose the Roblox package under **Settings → Installation → Architecture**.

| Choice | Android ABI | How it runs |
|---|---|---|
| **x86_64** (default) | x86_64 | Runs directly on an x64 CPU. Recommended for everyday use. |
| **ARM** (experimental) | arm64-v8a | Elixir translates 64-bit ARM code to x64 inside the game client using a Rust translator. Expect longer startup and extra memory use. |

## Switching

1. Close every Roblox window. Let pending installations or updates finish.
2. Change **Architecture**. The choice applies immediately. If the selected build is missing, choose **Install or update** or choose a signed APK package containing the selected engine.
3. Start Roblox normally. Return to **x86_64** at any time after you close the game.

Elixir verifies the APK signatures, version and engine architecture. A split installation needs the matching base and architecture split from the same release. The ARM split is named `split_config.arm64_v8a.apk`. The 32-bit `armeabi-v7a` build is unsupported.

Both installations can coexist. The active architecture selects the installed release, download list, update preference, and rollback record. Each installation keeps its own libraries and assets. Both choices use the same Elixir profile and existing account folders. Additional windows keep their existing per-instance data folders.

## Files

For a normal installation the data root is `%LOCALAPPDATA%\Elixir`. A portable setup uses the launcher's `data` folder.

| Use | Location relative to the data root |
|---|---|
| x86_64 APK files | `apps\com.roblox.client\<version>` |
| ARM64 APK files | `apps\com.roblox.client\arm64-v8a\<version>` |
| Internal app storage | `data\com.roblox.client` |
| External app storage | `sdcard\Android\data\com.roblox.client` |
| Expansion files | `sdcard\Android\obb\com.roblox.client` |

The Android layer creates app-specific files, cache, code cache, no-backup, expansion and custom folders when the app asks for them. It supports `File.mkdir()`, `mkdirs()` and file type queries. Folder requests use the virtual filesystem and honor the read-only installation mount. The paths are based on [Android app-specific storage](https://developer.android.com/training/data-storage/app-specific). Elixir supports signed Roblox packages. It does not provide a general Android sandbox.

## Translation

Elixir's Rust translator decodes ARM64 blocks and emits x64 code inside the Windows game client. Integer and branch instructions can run directly in generated code. More complex operations call Rust handlers. Windows fault handling, the Android runtime, JNI and the graphics bridge still use C++. The x86_64 package runs directly.

Threads share a bounded translation cache. Each thread keeps its own registers and a small table of recent blocks. Elixir retires translations when Android replaces or discards executable mappings. Bounded loop optimizations check for cancellation and cache invalidation. Guest reads, writes and atomic operations use the Windows fault handlers. Only selected, fixed-signature libc functions use the faster register calling path.

ARM is experimental. Some instruction extensions and Android interfaces are unsupported. If a build fails during translation, keep the error code and the guest location from the session log. Switch to **x86_64** if you need the direct execution path.

## Building and testing

The Windows build needs Rust for the x86_64-pc-windows-msvc target. CMake compiles the translator as a static library with optimization level 3, fat link-time optimization and one code generation unit. The Rust translator uses the standard library and Windows APIs. To build only the direct Android path, configure with `-DELIXIR_ARM64=OFF`.

Run `tests/windows/arm64/elf_fixture_build.ps1 -Output <fixture-folder> -Ndk <NDK-folder>` to generate the test libraries. Configure with `ELIXIR_GRAPHICS_CHECKS=ON` and `ELIXIR_ARM64_TEST_DIR=<fixture-folder>`. Build the ARM64 CPU, ELF, runtime, OpenSL and Android file check targets. Run each executable separately, including `elixir_translator_tests.exe`. The fixtures use real ARM instructions and contain no proprietary app code.

## Measuring startup

Run `tools/measure_startup.ps1` in PowerShell. Pass the game client, installed version directory, guest libraries, a fixed Android client-settings file and the matching version code. This example uses paths stored in PowerShell variables.

```powershell
./tools/measure_startup.ps1 -Client $client -AppDirectory $app -GuestRuntime $libraries -ClientSettings $settings -VersionCode $version -Abi arm64-v8a -Pairs 3
```

Each pair launches a fresh profile and then reopens it in another process. The OS file cache and display driver caches can stay warm across runs. The timer starts just before process creation. The harness checks the first-frame log every 80 ms. It reports the median and nearest-rank P95. Small samples make P95 sensitive to a single slow launch. Local logs and test data remain in the printed temporary directory. Keep those files private.

Use `-Trace` for separate diagnostic runs, or set `ELIXIR_STARTUP_TRACE=1` when starting the client. The game data directory receives `startup-<pid>.csv`. Timestamps and durations are in microseconds relative to runtime entry. Look for `vulkan.first_present` for the first successful presentation and `frame.reported` for the main loop's observation. Scopes on different threads can overlap, and nested scopes include child time. The cycle column is a delta for timed scopes without a minimum threshold. A zero in that column can mean no measurement. Process counters are cumulative. JIT counters are per-thread batches and can omit a partial final batch. Tracing adds overhead and disables chaining of newly compiled short loops while recording. Discard truncated traces marked `trace.overflow`. Thread stall sampling is separately available through `ELIXIR_STALL_PROFILER=1`.

The Vulkan cache directory uses a format version and checks vendor, device, driver, UUID and file integrity before use. Compatible empty guest caches can reuse previously compiled pipelines. Guest-supplied data and caches with special creation flags stay under the application's control. The shader caching setting controls disk persistence.
