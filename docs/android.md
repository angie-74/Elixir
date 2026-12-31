# The Android version of Roblox as an ordinary Windows process

Elixir runs the x86_64 Android client directly on x64 Windows. Open **Settings → Installation** to install Roblox, choose a release or restore a previous version.

If an earlier Elixir version used ARM, the launcher switches to the saved x86_64 installation and its rollback and update settings. If no compatible installation is recorded, choose **Install Roblox**. Existing account and game data stays in place. Elixir leaves old package files on disk.

## Choosing an APK

Roblox must include `lib/x86_64/libroblox.so`. A split package needs a matching base APK and `split_config.x86_64.apk` from the same release. Elixir checks signatures, version, package identity and engine architecture.

## Unofficial local APKs

**Settings → Developer → Allow unofficial APKs** is off by default. Enable it only for a local APK from a publisher you trust. Under **Custom Roblox APK**, select **Choose APK**, review the signer and SHA-256 file digest, then confirm **Install file**. The same verification runs for `adb install <file>`, `pm install <file>` and `elixir install <file>` typed in the Developer ADB shell; those commands start verification and the result appears in the Custom Roblox APK card.

Elixir still checks the Android package name, x86_64 engine, version and APK signature. A [valid Android signature](https://developer.android.com/studio/publish/app-signing) establishes who signed a file only if you can independently identify the certificate. Elixir labels other signers **Unofficial**. Added assets and changed native libraries remain in the package. Native code can use your Windows permissions and access local data, including data from your other Elixir installations. A separate installation folder provides no security isolation.

Approval applies to one file. If its bytes change, select it again. A local copy gets a directory with a digest suffix, and can coexist with the official release of the same version. To return to an official build, use **Install official** when available, select another official release or use rollback. Disabling the option affects future imports and leaves already installed files in place. Automatic downloads, split APKs, APKM and XAPK packages still require the official publisher.

Run the [local APK tests](../tests/windows/local-apk/README.md) to check the installer with generated packages without launching APK code.

## Files

Elixir runs as an installed app; its data root is `%LOCALAPPDATA%\Elixir`. `--data-dir <folder>` is available for development and testing; a `portable.txt` file beside `Elixir.exe` is ignored.

| Use | Location relative to the data root |
|---|---|
| x86_64 APK files | `apps\com.roblox.client\<version>` |
| Internal app storage | `data\com.roblox.client` |
| External app storage | `sdcard\Android\data\com.roblox.client` |
| Expansion files | `sdcard\Android\obb\com.roblox.client` |

The Android layer creates app-specific files, cache, code cache, no-backup, expansion and custom folders when the app asks for them. It supports `File.mkdir()`, `mkdirs()` and file type queries. Folder requests use the virtual filesystem and honor the read-only installation mount. The paths are based on [Android app-specific storage](https://developer.android.com/training/data-storage/app-specific). Elixir supports signed Roblox packages. It does not provide a general Android sandbox.

## Measuring startup

Run `tools/measure_startup.ps1` in PowerShell. Pass the game client, installed version directory, guest libraries, a fixed Android client-settings file and the matching version code. This example uses paths stored in PowerShell variables.

```powershell
./tools/measure_startup.ps1 -Client $client -AppDirectory $app -GuestRuntime $libraries -ClientSettings $settings -VersionCode $version -Pairs 3
```

Each pair launches a fresh profile and then reopens it in another process. The OS file cache and display driver caches can stay warm across runs. The timer starts just before process creation. The harness checks the first-frame log every 80 ms. It reports the median and nearest-rank P95. Small samples make P95 sensitive to a single slow launch. The Throttle column distinguishes a normal release from a safety timeout, a still-active throttle and a missing signal. ThrottleMs measures the interval between the first activation and deactivation in the Roblox log. A frame may be presented before deactivation. Local logs and test data remain in the printed temporary directory. Keep those files private.

Use `-Trace` for separate diagnostic runs, or set `ELIXIR_STARTUP_TRACE=1` when starting the client. The game data directory receives `startup-<pid>.csv`. Timestamps and durations are in microseconds relative to runtime entry. Look for `vulkan.first_present` for the first successful presentation and `frame.reported` for the main loop's observation. Scopes on different threads can overlap, and nested scopes include child time. The cycle column is a delta for timed scopes without a minimum threshold. A zero in that column can mean no measurement. Process counters are cumulative. Use untraced runs to compare launch speed. Discard truncated traces marked `trace.overflow`. Thread stall sampling is separately available through `ELIXIR_STALL_PROFILER=1`.

The Vulkan cache directory uses a format version and checks vendor, device, driver, UUID and file integrity before use. Compatible empty guest caches can reuse previously compiled pipelines. Guest-supplied data and caches with special creation flags stay under the application's control. The shader caching setting controls disk persistence.
