# Settings, theme changes and Windows OpenGL startup

On Windows x86, the highest 95th-percentile time for an active Settings
frame fell from 1.580 to 0.871 ms in paired tests. The budget is 2 ms.
A typical theme change took 17 ms after the update, down from 67 ms.
An occasional switch can still take several frames at 60 Hz.

## Menu timings

Settings now prepares one hidden tab at a time while the menu is idle.
It builds the geometry without submitting draws or moving focus. Changing
the theme or high contrast updates the visible page first. Hidden pages
catch up during idle frames or when opened. The menu keeps the active
controls and rebuilds hidden rows on demand.

| CPU time in ms | x86 before | x86 after | x64 before | x64 after |
| --- | ---: | ---: | ---: | ---: |
| Settings active p95 | 0.518 | 0.335 | 0.564 | 0.381 |
| First tour of seven tabs, p50 | 0.535 | 0.298 | 0.509 | 0.319 |
| Repeat tab clicks, p95 | 0.351 | 0.367 | 0.393 | 0.351 |
| Theme change, p50 | 66.59 | 17.01 | 56.09 | 14.51 |
| High contrast change, p50 | 57.50 | 18.21 | 48.15 | 15.76 |
| Both changes and immediate return to title, p50 | 67.62 | 20.30 | 56.71 | 17.71 |

Each cell is the median of 12 measurements at the indicated percentile.
We ran three pairs at 720p, 1080p, 1440p and 4K, alternating which build
went first. Both versions used the same benchmark driver with stubbed draw
submission. The standard test calls `SetSettingsTab`. The click test uses
the menu buttons and measures through the first render. The new
`rmlui_bench --theme-switches` test times five switches per case through
the first render after the change. It includes the cost of leaving Settings
in the combined case.

All paired standard runs met the existing budgets on both builds. Timing
varied considerably. An earlier unpaired x86 baseline run reached 6.427 ms
at 4K. The paired runs did not reproduce that spike. Repeat clicks on x86
were slightly slower at p95. The slowest updated x86 combined switch took
45.80 ms, down from 100.97 ms in the paired baseline.

We also reproduced a blank Settings page when the host cancelled a pending
contrast change during navigation. Settings now restores its layout even
when the change is cancelled. The new test failed before the fix and passed
afterward.

We reran all three benchmarks on the final binaries. Settings active p95
peaked at 0.737 ms on x86 and 0.668 ms on x64. Both passed every standard
budget. Theme switching has no timing gate. One x64 switch took 47.80 ms
in this last pass.

## Client checks

The x86 `q2` and x64 `q2re` clients ran in hidden windows on an
NVIDIA GeForce RTX 4060 Laptop GPU using the local Steam installations.
Each build supports native Windows modules of its own architecture only.
No map or game module was needed for these checks.

On OpenGL and Vulkan, each client opened the title, visited all nine
Settings tabs, changed the theme and high contrast, reset both while
returning to the title, then reopened Settings. All 60 snapshots had
nonzero draws and vertices and zero layout passes after settling. The
page-open timer recorded 11.50–41.84 ms for the combined return to title.
It stops before the next render. This sweep preceded the fix for cancelled
contrast changes. We did not inspect pixels or test physical input.

## Windows OpenGL recovery

The driver now gets a private device context for each window. The probe
context stays current while the client uses its extension functions.
If setup fails, the client cleans up partial state and retries once on a
fresh window with a basic pixel format. Developer logs identify the stage
that failed.

We checked default startup, four-sample MSAA and a deliberately unsupported
`gl_profile gl99.0` request. Each process ran three `vid_restart force`
cycles. With the updated Windows code, both architectures passed all three
cases under a debugger and again on the final clients without a debugger.
That makes 12 starts and 36 restarts. All 16 deliberately rejected
requests recovered. The debugger checks preceded the final menu edits.

The [previous x86 exit](2026-12-22-menu-performance-and-ambient-audio.md)
with `0xC0000008` did not recur. The old x86 client also completed three
starts and nine restarts under the debugger. These results verify fallback
and cleanup on this driver. The cause of the intermittent exit remains open.

## Verification

Both Windows builds passed 47 of 47 Meson tests. All 192 Python tests
passed. No compatibility gate changed. The
[measurement record](2026-12-22-settings-theme-and-wgl.json) includes
the revisions, commands, test conditions and per-resolution results.
