# Graphics in Elixir 0.1.58

Choose **Settings → Graphics → Renderer → Automatic** for normal use. New profiles start here. Native Vulkan is the first choice. Elixir checks for a usable graphics adapter and a presentation queue. If that probe fails, it can request OpenGL ES from a compatible Android build. This cannot turn a Vulkan-only game into a GLES application.

The launcher no longer offers Presentation or Maximum frame latency. Old configuration values are ignored and disappear the next time the launcher saves settings. Elixir follows the display refresh rate and the game frame cap. The launcher no longer enables Vulkan present-wait extensions or inserts a queued-frame limit. Resolution scale and the game's frame cap still work independently.

ANGLE Vulkan requests a swap interval of zero when creating or rebinding a window surface. This lets frames present faster than the monitor refresh rate. The game’s own frame cap and the background limit still apply. Android callbacks can run above the monitor rate when requested, with a scheduling ceiling of 1,000 callbacks per second. Monitor scanout stays at its actual refresh rate.

## Graphics memory recovery

If you see a graphics memory crash, select **Settings → Graphics → Texture decoding → Memory saver** and restart the game. This asks Elixir to store supported emulated Android textures in BC7, BC4 or BC5 blocks. It can reduce memory use and soften fine details. Hardware with native ETC2 support keeps its usual path. Some overrides, upscaling and unsupported graphics devices require the original decoder.

**Automatic** checks the last 64 KiB of the previous local session log for Roblox's `OutOfMemoryGraphics` crash message. If present, it requests Memory saver for that launch. It leaves saved preferences alone. This requires session logging and a recorded error. Choose Memory saver directly if another session has already replaced that log. CPU and Prefer GPU take precedence over automatic recovery.

At startup, the game client limits its video memory estimate using the selected adapter's remaining [Windows video memory budget](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_4/ns-dxgi1_4-dxgi_query_video_memory_info) when available. During play, supported Vulkan allocation failures trigger reclamation of idle upload memory on the same device. The client retries a guest request once if it released memory. It keeps the original memory type and allocation parameters. Under pressure, internal uploads can also use a smaller allocation or another compatible memory type. Failed command resets retain data needed for resubmission.

The runtime records the failing operation, reclaimed byte count and retry result. An allocation can still fail when the game needs more than the system can provide. A game-side allocator that fails before reaching Vulkan cannot be retried by this hook.

In a Radeon 780M test, a 256 × 256 ETC2 RGBA8 texture with nine mip levels required 352,256 bytes in RGBA8 and 90,112 bytes in BC7. Savings depend on the texture and device. A separate failure-injection test exhausted an allocation pool, recovered 1 MiB of idle upload memory and completed a 384 KiB allocation without releasing active uploads.

## Renderer choices

| Renderer | When to use it |
|---|---|
| Automatic | Start here and let Elixir check the graphics driver. |
| Vulkan | Use the system Vulkan driver directly. |
| ANGLE Direct3D 11 | Try this with a GLES-capable game if the native graphics driver has issues. |
| ANGLE Vulkan | Run an OpenGL ES guest through ANGLE's Vulkan backend. |
| ANGLE WARP | Diagnose rendering problems with software rendering. Expect lower frame rates. |
| Dozen · Direct3D 12 | Try the experimental Vulkan driver on a Direct3D 12 GPU. Dozen reports that its Vulkan implementation is non-conformant. |

Elixir.exe includes the 64-bit ANGLE libraries, a fallback Vulkan loader and Mesa Dozen. The system Vulkan loader takes precedence. The first time you select Dozen, Elixir downloads a 32 MB archive directly from [Microsoft](https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.9.2609) and keeps only the verified shader validator and its license files. It reuses this copy offline. If setup or the adapter probe fails, Elixir logs the failure and tries automatic selection. The driver choice applies only to the game process. No system driver installation or registry edits are needed.

The cache lives in `%LOCALAPPDATA%\Elixir\Renderers`. Each provider has a versioned directory. Elixir checks SHA-256 digests before use and replaces damaged files atomically. A normal native Vulkan launch does not need to unpack ANGLE or Dozen. The GLES provider and Mesa notices are also embedded in the executable.

## Building and verifying

The default Windows launcher build uses Node.js and CMake to fetch two pinned archives from [Electron 43.9.2](https://github.com/electron/electron/releases/tag/v43.9.2) and [Mesa for Windows 26.3.1](https://github.com/pal1000/mesa-dist-win/releases/tag/26.3.1). The packer in `tools/pack_renderers.mjs` verifies the complete archives before extracting an allowlist of files. Set `ELIXIR_DRIVER_ARCHIVES` in CMake to share the build cache or use `ELIXIR_BUNDLE_RENDERERS=OFF` for a developer build without providers.

Configure with `BUILD_TESTING=OFF` and `ELIXIR_GRAPHICS_CHECKS=ON`. Build `elixir_graphics_checks` and run it with no external driver directories. Set `ELIXIR_GL_PROGRAM_CACHE=1` for the optional GLES program tests. To run all network and Dozen checks explicitly, run the following from the build directory.

```powershell
.\elixir_graphics_checks.exe --gtest_also_run_disabled_tests '--gtest_filter=BundledDrivers.*:DxilProviderTest.*'
```

The Radeon 780M test used the packaged drivers. D3D11, ANGLE Vulkan and WARP passed context creation, mapping, shader link, pixel readback, swap and teardown. Dozen exposed the Radeon adapter through Direct3D 12. Separate tests drew a triangle, checked all 64 sampled pixels, verified 16 ETC2 compute samples and presented to an offscreen Win32 window. These tests do not establish compatibility with a particular Roblox build, or verify NVIDIA or Intel hardware.

---

# Historical audit and measurements for 0.1.55

The following sections describe the previous version. The controls and installation instructions above apply to 0.1.58.

Baseline is Elixir v0.1.54 on Win32 x64. The comparison uses [Blox7 at 90cebba](https://github.com/Zephkek/Blox7/tree/90cebba546a6f594a07a78e8b187071313b10fa7) and [Nightcap at 75e708b](https://github.com/CoderDayton/nightcap/tree/75e708b4cde5cf3ec46704af2e7521dced1d138b). This is a scope checklist. See the verification section for release status.

## Audit

| Area | Reference design | Elixir baseline and decision |
|---|---|---|
| Window, EGL | Blox7's src/window/window.cc, win/bridge/sdl3_manual.c, win/test/anglefallback.cc and win/tools/dist.py select and deploy ANGLE alongside SDL. | Reuse the existing ANativeWindow registry, Win32 event pump and HWND ownership. Map only registered, live windows. Keep the Vulkan guest path independent. |
| GLES | Blox7's bionic_egl_bridge.cc validates an ELF export table. win/bridge/gen/gles_bridge.c forwards generated calls. gles_manual.c adds shader rewrites and caches. | Elixir installs synthetic libraries. Its initial 21 EGL and 74 GLES symbols cannot render. Generate native SysV entry points using the NDK headers, with explicit handling for window handles, callbacks and function pointers. Avoid changing shader source or returning a Windows ABI address to a guest. |
| Driver | Blox7 builds Chromium 109 ANGLE with D3D11 changes. Upstream [ANGLE](https://github.com/google/angle) implements multiple renderers. | Test a current implementation by capability, including mapping buffers, fast present and binary persistence. Use trusted, matched DLL pairs only. Verify license and deployment independently before bundling. Do not assume private 109 patches are present. |
| Vulkan | Blox7's bionic_vulkan_loader_adapter.cc, android_vulkan_wsi_adapter.cc and win/bridge/vulkan_manual.c translate Android surface and extension semantics. | Elixir already generates ABI thunks from [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers/tree/v1.4.356), specializes dispatch, chooses a GPU by ID, tracks surfaces and supports 25–100% rendering. Keep those paths. Check capability bits before requesting optional features. |
| Textures | Blox7's vulkan_etc2_emulation.cc, vulkan_etc2_gpu_decoder.cc, etc2_bc_encoder.cc and shaders handle formats, block geometry, compression and staging. | Native ETC2 takes priority. Check CPU decode cost and temporary allocation pressure first. Gate compute on device resources, queue capabilities and a validated upload layout. BC storage also requires correct partial updates, copy/readback, sampling, mips, sRGB and signed formats. |
| Persistence | Blox7 writes ANGLE blobs and GL program binaries off the draw path. | Leave guest caches alone. Validate cache size, identity and contents, bound disk use, defer writes, discard invalid entries and retry empty. |
| Presentation | Blox7's present_mode_policy.cc negotiates queues and supported modes. | Forward the actual launcher choice. Respect hardware minimums, application choices and fallback to supported presentation. Preserve the existing refresh-aware default, minimize handling and surface recovery. |

## Work order and gates

1. Record baseline CPU upload, cache and controller costs. Test isolated regressions before integration.
2. Build and run EGL through the Android exports. Exercise a real context, shader, framebuffer, mapping, swap, teardown and reinitialization on each accessible backend. A successful GLES smoke test alone does not certify a Vulkan-only game.
3. Add Vulkan pipeline persistence, staging and decode changes. Exercise corrupt data, unsupported paths, device destruction and parity against CPU textures.
4. Connect settings end to end. Keep unverified guest paths out of normal settings. Avoid retry loops, forced device reuse, changes to user graphics quality and extra waits on the normal presentation path.
5. Run the native, guest, launcher and packaging tests. Record measured results and remaining hardware gaps. Inspect and hash the distribution before publication.

## Shipping behavior in 0.1.55

Native Vulkan is the default. The launcher saves controls under **Settings → Graphics** and applies them next launch. Resolution scale and GPU selection still use the original Vulkan paths.

* **Automatic** checks the selected Vulkan adapter for graphics and presentation queues, independently of its reported memory budget. If the probe fails, the runtime can request OpenGL ES from a guest when a compatible provider is configured. GLES driver selection tries an explicitly configured native EGL provider, ANGLE D3D11, ANGLE Vulkan and WARP. Each candidate must initialize and create an ES 3 window-capable context. The selection is bounded and pinned for the process. The game decides which API it uses. A Vulkan guest cannot run Vulkan commands through ANGLE.
* **Texture decoding** leaves hardware ETC2 alone. Automatic uses compute for eligible uploads at least 512 KiB in size on compute-capable queues. Small transfers, unavailable pipelines and busy staging slots fall back to CPU. Prefer GPU lowers the threshold. CPU keeps the SIMD path. Larger CPU batches can split across four workers from 32,768 blocks. Reuse takes priority over trimming stale staging buffers. Retained staging has a 64 MiB ceiling.
* **Shader cache** supplies an internal cache for graphics and compute pipelines when the guest supplies none. Pipeline binary and capture requests pass through. Disk writes run in the background, with at most 16 MiB of payload per cache file. A version-specific directory and driver, adapter and cache header checks reject incompatible files. Atomic replacement and checksums protect against interrupted writes and corruption. A forced quit can lose the latest additions. The setting also controls EGL blobs. The driver and guest can independently maintain their own caches.
* APK decompression retains up to 128 verified entries within 8 MiB per archive. Loose-file overrides stay live. XInput scans disconnected slots across successive input ticks.

## Local measurements

Windows x64, AMD Radeon 780M, driver 32.0.32029.2010. The figures below are synthetic. System-wide CPU use varied from 64% to 71% during the presentation tests. Each sample used 50 warm-up frames and 2,000 timed frames clearing an offscreen 320 × 240 guest window with a queue idle wait every frame. The lows convert mean time of the slowest 1% and 0.1% of frames to FPS. CPU is the share of the whole 16-thread machine used by the test process.

| Policy and build | Average FPS | 1% low | 0.1% low | p99 interval | CPU | Working set | DXGI local |
|---|---:|---:|---:|---:|---:|---:|---:|
| Default 0.1.54 | 77.45 | 14.35 | 11.00 | 58.01 ms | 0.227% | 119.88 MiB | 26.18 MiB |
| Default revised | 76.34 | 12.73 | 8.13 | 59.08 ms | 0.239% | 119.72 MiB | 26.18 MiB |
| Uncapped 0.1.54 | 86.69 | 16.23 | 10.45 | 46.97 ms | 0.220% | 84.57 MiB | 28.24 MiB |
| Uncapped revised | 86.94 | 15.90 | 9.39 | 49.67 ms | 0.212% | 84.70 MiB | 28.24 MiB |

There was no consistent improvement in these frame tests. The long runs had worse tails with higher system load. Shorter paired tests varied in both directions. The previous uncapped buffer count was kept after reducing it slowed the test.

I repeated the same harness after compilation ended. System CPU use was 48–52%. The 3D column is the mean of three or four one-second samples from Windows GPU Engine counters for the test process. It excludes other processes and compute engines.

| Policy and build | Average FPS | 1% low | 0.1% low | p99 interval | CPU | 3D | DXGI local |
|---|---:|---:|---:|---:|---:|---:|---:|
| Default 0.1.54 | 259.82 | 69.97 | 48.56 | 12.20 ms | 0.545% | 4.55% | 26.18 MiB |
| Default revised | 265.97 | 75.36 | 67.92 | 12.35 ms | 0.689% | 4.37% | 26.18 MiB |
| Uncapped 0.1.54 | 428.54 | 82.82 | 69.97 | 10.56 ms | 0.962% | 7.43% | 28.24 MiB |
| Uncapped revised | 429.85 | 86.25 | 73.78 | 10.42 ms | 0.839% | 6.73% | 28.24 MiB |

The default mode used FIFO latest ready in the baseline and FIFO in the revision, as the device did not enable the latest-ready feature. These are presentation intervals of an offscreen test. They do not represent monitor scanout latency. Each comparison used one run per policy and build at each load level. The large variation across runs makes a general gain uncertain.

* Two 90-run 1024² RGBA8 CPU decoding tests measured median times of 597–605 µs before and 253–261 µs with the new parallel threshold. The decoded bytes matched.
* The separate single-thread comparison used the [Blox7 CPU decode function](https://github.com/Zephkek/Blox7/blob/90cebba546a6f594a07a78e8b187071313b10fa7/src/graphics/etc2_decoder.cc), Elixir's existing SSSE3 path and a portable reference. Clang-cl 21, /O2 /MT, random block seed 314159, two formats, seven sizes from 256² to 2048², three runs of 90 alternating trials per case (50 at 2048²). All outputs matched. Blox7 used 3.49–4.04 times as many median thread cycles depending on size and format. This comparison excludes Blox7's worker pool and both GPU paths. The SSSE3 advantage predates this release.
* Six paired rounds of 48 synthetic 1024² RGBA8 uploads on the 780M reduced the median of round median CPU submission times from 1.422 ms to 0.637 ms with compute. Median time through fence completion was 8.53 ms on CPU and 9.46 ms on GPU under concurrent load. Three rounds favored each path. The compute path can free the submitting thread earlier but can also shift work onto a busy GPU. Select CPU if frame delivery suffers.
* Vulkan Android guest sampling checked ten formats, 147,530 texels and 26 mip levels with zero CPU/compute mismatches. Separate compressed readback matched the CPU encoder over three layers, including partial blocks.
* 32 synthetic graphics pipelines took 600.76 ms cold and 2.29 ms when reloaded with 32/32 application-cache hits. AMD's warmed driver alone took 1.99 ms. A damaged file was rejected and rebuilt. The test demonstrates persistence, with no clear advantage over a warm driver here.
* With two attached controllers, peak scan median fell from 596.5 to 318.6 µs and p95 from 1082.5 to 677.9 µs. The work is distributed across ticks. New controller discovery can take three extra ticks.
* In one release smoke test the first EGL context was ready after 94 ms (D3D11), 485 ms (Vulkan) and 32 ms (WARP). The EGL smoke test passed on ANGLE D3D11, ANGLE Vulkan and WARP. Native EGL provider routing was exercised with ANGLE libraries. No independent hardware-native EGL driver or Mesa Dozen runtime was available. Dozen was absent in 0.1.55.

These tests do not measure live Roblox startup, sustained gameplay, input-to-display latency, VRR or total GPU utilization. Validation on NVIDIA, Intel, dedicated AMD cards and high-refresh monitor combinations remains open. The launcher does not promise that a Vulkan-only Android build can launch via GLES.
