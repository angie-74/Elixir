# ARM64 rendering and cache checks for 0.1.61

The test PC ran the same signed Roblox ARM64 package, version code 25104, under Vulkan on Windows with a Ryzen 9 8945HS and Radeon 780M. Each build ran three fresh profiles. Each fresh launch was followed by a repeat using the same test profile. Every launch in this comparison was signed out. A different locally selected, unofficial APK was checked for eligibility only. It was never used for timing.

## Startup results

| Metric | 0.1.60 fresh | 0.1.61 fresh | 0.1.60 repeat | 0.1.61 repeat |
|---|---:|---:|---:|---:|
| Launch to first presentation, median | 19.151 s | 8.109 s | 18.837 s | 7.809 s |
| Launch to first presentation, P95 | 19.210 s | 9.169 s | 19.442 s | 9.863 s |
| Library loading, median | 750 ms | 453 ms | 781 ms | 469 ms |
| JNI_OnLoad, median | 391 ms | 156 ms | 375 ms | 157 ms |
| Android startup calls, median | 6.313 s | 2.688 s | 6.641 s | 2.656 s |
| Lua data model startup, median | 3.906 s | 1.281 s | 4.250 s | 1.281 s |
| Throttle activation to render scheduling, median | 10.438 s | 4.223 s | 10.412 s | 4.125 s |
| Startup safety timeouts | 3 of 3 | 0 of 3 | 3 of 3 | 0 of 3 |
| CPU time through first frame, median | 32.734 s | 13.891 s | 25.906 s | 11.688 s |
| Peak sampled working set per run, median | 1,066 MiB | 1,145 MiB | 1,065 MiB | 1,292 MiB |

The measured first-frame times exceed the targets of 5 seconds fresh and 3 seconds on repeat. P95 is the maximum for three observations. The harness polls for the first-frame message at 80 ms intervals. CPU time sums activity on multiple cores. Timers overlap. Driver and Windows caches stayed active. Background activity varied between runs. The test stop timer began after Android startup and ran for 24 seconds on 0.1.60 and 18 seconds on 0.1.61. The sampled peaks cover the whole session. See [the test procedure](arm64.md#measuring-startup).

| Pair | 0.1.60 fresh | 0.1.60 repeat | 0.1.61 fresh | 0.1.61 repeat |
|---|---:|---:|---:|---:|
| 1 | 19.151 s | 19.442 s | 9.169 s | 9.863 s |
| 2 | 18.452 s | 18.837 s | 8.109 s | 7.809 s |
| 3 | 19.210 s | 18.448 s | 7.992 s | 7.761 s |

## Why the throttle expired

Roblox enables a startup rendering throttle during application initialization. The x86_64 Android control scheduled its first render while the throttle was still active. On 0.1.60 the ARM64 renderer waited on other work while two threads were busy executing translated code. One diagnostic run recorded about 522 million dispatched blocks, with 229 ms of cumulative compilation time. GPU submission and presentation took milliseconds. The long wait happened before those operations.

In the final six ARM64 runs, Roblox scheduled rendering 4.0–4.5 seconds after enabling the throttle. It released the throttle after 6.6–7.0 seconds without hitting its ten-second safety timeout. The translator changes address the CPU work behind that delay. They preserve the guest clock, safety checks and initialization order. An earlier development build still timed out under load. Slower hardware or heavier workloads can still miss the deadline.

## Frame stalls

A synthetic stress test exercised a 175 MiB translated working set containing 819,200 distinct blocks on one Windows thread. The original 128 MiB cache recompiled every block on both repeat traversals. With a 512 MiB reservation, the new allocator committed 2 MiB initially and 176 MiB after the first traversal. The next two traversals required zero new compilations. Repeat thread CPU time fell from 469–516 ms to 188 ms. Peak process working set increased from 280 to 374 MiB in that experiment.

The signed-out runs used 93–95 MiB of generated code and recorded zero capacity or code-change resets. The logs distinguish these causes for future gameplay testing. The older client did not record those counters, so its page faults alone cannot establish why a particular session stalled. No signed-in FPS or extended gameplay stability result is claimed.
