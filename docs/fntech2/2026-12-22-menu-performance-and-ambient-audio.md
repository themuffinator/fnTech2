# Menu performance and ambient sound recovery

On December 22, 2026, both Windows builds of `2cb28280` passed all 47 Meson
tests. All 190 Python tests passed. The [run record](2026-12-22-menu-performance-and-ambient-audio.json)
includes the commands, installations, measurements and missed budgets. The
comparison starts at `290c0e66`, following the [first round of checks](2026-12-22-robustness-and-performance.md).

## Opening the title screen and using Settings

The menus share a parsed stylesheet, skip an extra layout during loading and
read just the PNG header to size a custom logo. The settings menu reuses
unchanged rows and animates the visible group as a unit. Switching tabs
by keyboard, button or console now refreshes settings and device information
the same way. Editing a search returns to the first page. Background loading no longer
overwrites the visible page's opening time in `ui_profile`.

| Headless CPU measurement | Windows x86 | Windows x64 |
| --- | ---: | ---: |
| Median cold title open, before → after | 5.43 → 3.46 ms | 5.14 → 3.03 ms |
| Cold title CPU cycles | −42.4% | −43.5% |
| Repeated settings button handler CPU cycles | −65.6% | −64.1% |
| Repeated click, update and render CPU cycles | −21.0% | −17.7% |
| Standard settings test, median of active p95 times | 0.457 → 0.589 ms | 0.512 → 0.611 ms |

The default benchmark ran three times before and six times after the changes,
at 720p, 1080p, 1440p and 4K. Title and settings draw counts and vertex
counts matched, with zero resting layout passes. All six x64 runs and four
of six x86 runs met every budget. On x86, settings took 2.539 ms at 1440p
and 2.452 ms at 720p against a 2 ms p95 budget. Campaigns also took 18.93 ms
to open at 1440p in the first of those runs.

The standard settings test calls `SetSettingsTab` directly. The old shortcut
could skip refreshing prefetched rows. We also measured CPU cycles for
RmlUi button clicks in eight pairs of runs per architecture, alternating
which build ran first. Run `rmlui_bench --settings-clicks` to measure
elapsed time from a click through rendering. Across both builds and four
resolutions, the 95th percentile ranged from 0.29 to 0.42 ms for repeated
clicks. These tests use a stub renderer.

In five additional pairs per architecture on one logical processor, the
median settings p95 fell from 0.992 to 0.771 ms on x86 and from 0.967 to
0.815 ms on x64. One x86 title opening reached 16.67 ms against a 16 ms
budget. Both versions had occasional spikes on other pages too. Worst-case
times remain variable.

The x86 `q2` and x64 `q2re` clients opened the title and all nine settings
tabs on OpenGL and Vulkan at 1280×720. All 44 resting samples submitted
draws with zero layout passes. Changing theme and high contrast together
can still hitch. In a separate x64 test, batching stylesheet reloads and
releasing hidden rows reduced the median time for both changes and the
next title frame from 91.8 to 54.6 ms.

## Ambient sound under memory pressure

In the original merged OpenAL runs, `world/amb8.wav` stayed evicted after
ambient sound was turned back on in `base1`. With a 1 MiB sample budget,
the corrected mixer restored it in all six runs. The table shows cumulative
loop reloads 60 and 180 frames after re-enabling ambience.

| Mixer | x86 `q2` | x64 `q2re` |
| --- | ---: | ---: |
| OpenAL, merged | 4 → 4 | 3 → 3 |
| OpenAL, individual | 4 → 4 | 3 → 3 |
| Software mixer, SDL | 3 → 3 | 2 → 2 |

The loop stayed active. Resident samples were within budget at each check.
Map preload temporarily exceeded the budget, and the stream ring is counted
separately. Recovery protects active and pending sounds, loads at most one
audible sample every 32 ms and waits a second before retrying the same
sample. The read still runs synchronously after mixing, so slow storage can
delay a frame. The music check confirmed playback, pause, resume and device
restart using OpenAL Soft's No Output device.

## First-frame lighting and other findings

The x64 rerelease client crashed twice at the `base1$base2` spawn. An
effect queried OpenGL lighting before the first frame supplied light styles.
Early queries now use unit weights. Both renderers discard cached lighting
state on map registration. All four OpenGL and Vulkan runs with the light
grid enabled and disabled recovered `world/amb2.wav` and reloaded the map.

The x86 dedicated server loaded `q2` and `q2-test` with their respective
`gamex86.dll` modules. The x64 server loaded `q2re` with `game_x64.dll`.
All three passed `jobsSelfTest` and logged cleanly with redirected output.
The rerelease module still warned about a `base1` timer and skipped offline
player configuration without a stable social ID. One earlier x86 OpenGL
launch exited with `0xC0000008` before audio started. The retry and all six
final audio runs passed. The cause remains unknown.

These checks used silent audio devices and headless clients. Audible
quality, physical input, visual parity, other operating systems and retail
network interoperability remain unverified. No compatibility gate changed.
