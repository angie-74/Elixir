# Rendering audit and implementation plan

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
* **Presentation** keeps the previous refresh-aware behavior under Default. Automatic prefers Mailbox with FIFO fallback. VSync requests FIFO, Adaptive requests relaxed FIFO and Uncapped prefers Immediate. Driver support and the game's own frame limit still apply. Adaptive and Uncapped may tear. A minimized game targets 15 FPS or a lower configured cap. Restoring the window releases the throttle.
* **Maximum frame latency** requests one to three outstanding presents on surfaces supporting both KHR present ID 2 and present wait 2. It defaults to driver control. Timeouts are bounded. Driver errors, repeated timeouts, unsupported surfaces and guest-owned present IDs disable the extra wait. This does not guarantee an input-to-display time.
* **Texture decoding** leaves hardware ETC2 alone. Automatic uses compute for eligible uploads at least 512 KiB in size on compute-capable queues. Small transfers, unavailable pipelines and busy staging slots fall back to CPU. Prefer GPU lowers the threshold. CPU keeps the SIMD path. Larger CPU batches can split across four workers from 32,768 blocks. Reuse takes priority over trimming stale staging buffers. Retained staging has a 64 MiB ceiling.
* **Shader cache** supplies an internal cache for graphics and compute pipelines when the guest supplies none. Pipeline binary and capture requests pass through. Disk writes run in the background, with at most 16 MiB of payload per cache file. A version-specific directory and driver, adapter and cache header checks reject incompatible files. Atomic replacement and checksums protect against interrupted writes and corruption. A forced quit can lose the latest additions. The setting also controls EGL blobs. The driver and guest can independently maintain their own caches.
* APK decompression retains up to 128 verified entries within 8 MiB per archive. Loose-file overrides stay live. XInput scans disconnected slots across successive input ticks.

## Optional GLES providers

The release contains the bridge. Supply a trusted, matching 64-bit EGL and GLESv2 pair from your own [ANGLE build](https://github.com/google/angle/blob/main/doc/DevSetup.md) or a native EGL driver. Keep the provider's runtime dependencies together. The release does not redistribute a Chromium application, its DLLs or Mesa. Do not mix DLLs from different releases.

For a development session, set `ELIXIR_DEVELOPMENT_RENDERERS=1` and set `ELIXIR_ANGLE_DIR` or `ELIXIR_GLES_DIR` to an absolute local directory containing `libEGL.dll` and `libGLESv2.dll`. Launch Elixir from that environment. The graphics menu offers the corresponding provider choices. The driver still has to pass the runtime probe. D3D11 requests fast presentation only when advertised, then retries without it. Some Chromium ANGLE builds [load their Vulkan loader dynamically](https://github.com/google/angle/blob/e43cf6b8c0d4/src/libANGLE/renderer/vulkan/vk_renderer.cpp#L2454-L2461) from the provider directory. Test this packaging requirement with a matching loader. The tested ANGLE revision mapped buffers, swapped frames and supported the Android blob cache. This does not establish parity with Blox7's Chromium 109 performance patches.

A developer can enable `ELIXIR_GL_PROGRAM_CACHE=1` for eligible unshared ES 3 contexts without the EGL blob cache. The fallback only considers programs with verified shader and link status and skips ambiguous linkage state. The experimental BC option uses BC4/BC5 for EAC and BC7 for color. It trades image fidelity for storage. A correctly encoded BC block can still differ visually from its ETC source.

The Win32 host resolves live Android window handles to HWNDs. The driver owns context binding, synchronization and resources. Device and context failures are logged. Surface loss signals the window recovery path and EGL errors go back to the guest. Applications must recreate lost GPU resources. No automated restart loop, full guest state replay or external window library is involved. Unsupported callback and platform-specific host procedures are excluded from the ABI table. Regenerate it with `node tools/gen_gles_thunks.mjs` using the Windows NDK include tree set through `ELIXIR_NDK`. Run `py -3 tools/gen_vulkan_thunks.py --check` and `py -3 tools/gen_etc2_gpu.py --glslc <path-to-glslc.exe> --check` for Vulkan generated sources.

## Verification

Use the normal Windows build configuration with `-DBUILD_TESTING=OFF -DELIXIR_GRAPHICS_CHECKS=ON`. Build and run `elixir_graphics_checks`. The standalone checks cover texture formats, staging, presentation policies, driver cache handling, ABI routing and invalid handles. Set the provider directory and `ELIXIR_GLES_BACKEND` to `angle-d3d11`, `angle-vulkan` or `warp` in separate processes for hardware checks. These create a hidden Win32 window, bind through the Android exports, draw, check readback, map a buffer, link shaders, swap, tear down and repeat. Run the launcher tests from the desktop project with `node --test test/*.test.mjs` after building the frontend.

### Local measurements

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
* In one release smoke test the first EGL context was ready after 94 ms (D3D11), 485 ms (Vulkan) and 32 ms (WARP). The EGL smoke test passed on ANGLE D3D11, ANGLE Vulkan and WARP. Native EGL provider routing was exercised with ANGLE libraries. No independent hardware-native EGL driver or Mesa Dozen runtime was available. Dozen stays out of the menu.

These tests do not measure live Roblox startup, sustained gameplay, input-to-display latency, VRR or total GPU utilization. Validation on NVIDIA, Intel, dedicated AMD cards and high-refresh monitor combinations remains open. The launcher does not promise that a Vulkan-only Android build can launch via GLES.
