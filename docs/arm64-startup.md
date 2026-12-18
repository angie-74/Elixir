# ARM64 startup measurements

On the test PC, Elixir 0.1.60 reduced median time from launch to the first frame by **55.8% cold** and **53.7% warm** compared with 0.1.59. The library loaded in under one second in each measured run. The client missed the first-frame targets of 5 seconds cold and 3 seconds warm.

## Timing from process launch

| Profile | 0.1.59 median | 0.1.60 median | 0.1.59 P95 | 0.1.60 P95 |
|---|---:|---:|---:|---:|
| Fresh | 42.673 s | 18.876 s | 43.260 s | 19.142 s |
| Reused | 41.171 s | 19.066 s | 41.661 s | 19.188 s |

Three paired launches per build are enough to see a large change. With only three samples per condition, nearest-rank P95 is just the maximum. A small cold versus warm difference is inconclusive.

| Stage or resource, median | Old cold | New cold | Old warm | New warm |
|---|---:|---:|---:|---:|
| Load libroblox.so | 8.969 s | 0.828 s | 8.672 s | 0.844 s |
| JNI_OnLoad | 0.813 s | 0.375 s | 0.812 s | 0.391 s |
| All 18 Android startup steps | 13.484 s | 6.390 s | 13.859 s | 6.328 s |
| Start Lua app data model, within those steps | 5.219 s | 4.157 s | 5.094 s | 4.109 s |
| Window creation to first frame | 32.562 s | 17.375 s | 31.250 s | 17.516 s |
| Process CPU time through first frame | 83.03 s | 33.83 s | 78.44 s | 26.03 s |
| Peak sampled working set through first frame | 1,350 MiB | 1,018 MiB | 1,356 MiB | 1,019 MiB |

Timers overlap. CPU time sums work across threads. Earlier exploratory measurements of 9.42 s and 1.25 s referred only to library loading. The early Rust result of 39.5 s started at window creation.

## Where time went

A separate instrumented fresh launch recorded the following spans in milliseconds relative to runtime entry. A matching repeat run accepted the persisted Vulkan cache. Both runs used high-resolution Windows timers, process CPU and I/O counters and per-thread tracing.

| Event | Start | End | Observation |
|---|---:|---:|---|
| ELF mapping and parsing | 171 | 263 | 91 ms |
| Relocations | 263 | 280 | 18 ms |
| Guest constructors | 280 | 1,052 | 771 ms |
| JNI setup and load | 1,052 | 1,466 | 11 ms setup and 404 ms in JNI_OnLoad |
| Client settings wait | 1,466 | 1,466 | 0.01 ms waiting for the parallel fetch |
| Native startup calls | 1,591 | 8,127 | Includes 1,175 ms applying client settings and 4,227 ms starting the Lua data model |
| Vulkan instance and device | 7,527 | 7,626 | 62 ms and 26 ms |
| Surface creation | 7,635 | 7,635 | 0.02 ms |
| Shader module creation | 7,802 | 8,007 | 1,316 calls totaling 112 ms across threads |
| Swapchain creation | 7,636 | 19,243 | Two calls totaling 180 ms, separated by other work |
| First successful submit | 19,363 | 19,363 | Three submits took 0.34 ms in total |
| First successful present | 19,396 | 19,400 | 4.3 ms |

The warm trace reached the first successful submit at 19.884 s and presented at 19.928 s. The managed compute pipeline took 0.52 ms cold and 0.37 ms warm. Creation of the four guest graphics pipelines took 1.00 ms cold and 0.89 ms warm in these traces. GPU driver caches can survive profile changes. Vulkan API timing includes work the driver finishes inside the call. It cannot isolate every internal shader compilation. Both device-idle calls together took about 0.01 ms in the fresh trace.

The fresh trace recorded about 575 million translated block executions. One worker accounted for about 271 million and spent 0.40 s in recorded futex waits. Compiling new blocks took 0.24 s cumulatively. Lock acquisition on translation cache lookups took 0.47 s summed across threads. The client created 50 threads in 3.6 ms of combined creation calls. Windows reported 29.70 s of user CPU, 6.36 s of kernel CPU and 16.6 MB of process reads by first presentation. The I/O counters include more than disk traffic. Thread wait durations overlap and must not be added to wall time.

Roblox logged a startup rendering throttle on all six candidate launches. Its safety timeout occurred 10.009 to 10.017 seconds after activation. During this interval other threads continued executing guest code. In the traced cold run, shader module creation ended more than 11 seconds before the first submit. One HTTP response in that session took 5 seconds. The warm run had no similarly long HTTP response and still hit the rendering timeout. An earlier diagnostic run sampled the client’s Windows 3D engine utilization below 0.5% before first presentation. These observations point to translated application startup and the client's rendering schedule. They do not establish that a particular network call caused the wait. Elixir leaves the guest's clock, readiness checks and rendering throttle intact.

## Reproduction and limits

The PC used an AMD Ryzen 9 8945HS and Radeon 780M on x64 Windows. Both builds ran the same signed Android ARM64 Roblox package, version code 25104, with Vulkan, the same client settings JSON and fresh signed-out data folders. Each new profile was immediately reused for its second launch. Windows and driver caches remained active. See [the measurement procedure](arm64.md#measuring-startup).

The untraced timer started immediately before creating the client process. The harness checked the first-frame message every 80 ms. The game continued until the diagnostic stop timer fired. Its post-initialization limit was 70 seconds for the original and 26.5 seconds for the candidate. All measured launches reached the first frame before their stop timers. One additional exploratory 0.1.59 run failed before the paired series began with an ARM64 exception. All 12 paired launches exited successfully. This was a shared PC, and background activity, including other GPU work and part of a launcher build, varied. No OS cache flush, frame simulation or splash-screen milestone was used.

| Pair | Original cold | Original warm | Candidate cold | Candidate warm |
|---|---:|---:|---:|---:|
| 1 | 42.673 s | 41.661 s | 17.863 s | 17.938 s |
| 2 | 43.260 s | 41.171 s | 19.142 s | 19.066 s |
| 3 | 33.304 s | 32.200 s | 18.876 s | 19.188 s |

One untraced x86_64 smoke pair took 3.094 s cold and 2.910 s warm on the original build and 2.960 s cold and 2.787 s warm on the candidate. This is a compatibility check. There is no signed-in gameplay FPS or long-session stability result in this report. ARM remains experimental.
