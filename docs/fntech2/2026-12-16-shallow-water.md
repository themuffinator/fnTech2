# Shallow-water simulation and motion checks

High and Ultra now use a shared 60 Hz shallow-water simulation for interactive
liquids. Classic retains the original warp. The default preset stays at Medium.
The [run record](2026-12-16-shallow-water.json) includes executable and module
hashes, launch arguments, camera sequences and measurements.

## What the renderer simulates

Each active grid stores surface elevation and foam at cell centers, with one
horizontal velocity on each shared face. A pressure gradient accelerates the
water. Upwind transport moves momentum, total depth and foam. Solid boundaries
block normal flow. Vorticity confinement helps the rotating wake survive
numerical diffusion. The wet mask comes from connected BSP polygons.

A wading camera or tracked model moves a submerged footprint along its path.
The solver transfers volume from the stern to the bow and deflects water
sideways. Initial entry still produces a splash. Flowing surfaces drive
currents along their authored texture axes. Waterfalls feed their receiving
pools with a time-varying discharge and transverse jets. The water level
in open reaches relaxes locally toward the mapped plane. A tile-wide drain
was rejected after a barrier test showed that it coupled separated water.

OpenGL and Vulkan sample one shared atlas layout. Red and green carry slope,
blue carries elevation and alpha carries foam density. Elevated water alone
does not whiten a pool. Both backends use the same shader includes for
displacement and foam coverage.

These are bounded surface effects. The solver uses a nominal depth of ten
world units, caps height excursions at 2.4 units and approximates bodies by
round footprints. It does not calculate three-dimensional flow, deform the
vertical sheet, change collision hulls or move a gameplay waterline. Lava
retains its thermal material. High supports two local 128 × 128 grids and
Ultra supports four 256 × 256 grids. The renderer allocates grids on demand.

## Live evidence

The Windows x64 `q2re` client loaded the Steam rerelease module on an NVIDIA
GeForce RTX 4060 Laptop GPU. Each renderer wrote 48 consecutive sampled
frames per Ultra scene with simulation enabled and another 48 with
`r_liquidRipples 0`. The High runs sampled nine frames per scene. All
measurements use the engine's `screenshotpng` output at 1024 × 576. The
camera paths used scripted positions with `fixedtime 16` and `cl_async 0`.

| Scene | Motion seen in the enabled sequence | Ultra mean RGB difference | Disabled mean RGB difference |
| --- | --- | ---: | ---: |
| `cool1` | The wake splits, weakens and leaves the overhead reflections visible. | 1.21 | 0.95 |
| `waste2` | A transverse trail travels down the channel toward the camera. | 1.33 | 1.15 |
| `fact1` | Foam spreads outward from the landing strip while the jet feeds the pool. | 1.61 | 1.56 |

Differences are mean absolute OpenGL versus Vulkan channel differences on
a 0–255 scale. Across 144 enabled Ultra pairs the mean was 1.38. The nine
High pairs per scene averaged 1.49 on `cool1`, 1.41 on `waste2` and 1.78 on
`fact1`. The renderers ran in separate processes. All 288 frames decoded
from the six local Ultra animations matched their engine PNGs exactly.

In the channel, the
centroid of pixels brightened by more than 18 levels moved down by 33.3
pixels on OpenGL and 34.1 on Vulkan over the first 16 intervals. The
waterfall's brightened area grew to over 23,000 pixels on both. This
measurement also includes changes in spray and reflections. The automated
tracer test measures transport independently of lighting.

Switching from Classic to Ultra and back while paused restored every pixel
for water, slime, lava and the waterfall on both renderers. Against the
[earlier capture set](2026-12-16-liquid-scene.md), the Classic waterfall,
slime and lava views matched exactly. In `cool1` the largest changes were
on a background actor. Every pixel from row 280 down matched.

The original Windows x86 `q2` module treated the scripted teleport as chat.
A test-home entity override placed the viewpoint over `cool1` for the
Classic, Medium and Ultra comparison. That probe covers static rendering.
All runtime probes used isolated homes, windowed headless mode and disabled
input. No other profiles, platforms or GPU vendors were exercised.

## Regression checks

Both Windows architectures passed `renderer_tests` and `presets_tests`.
The solver tests cover volume transfer, signed circulation, tracer transport
and decay, wall isolation, waterfall pooling and drainage, a rotated stream,
actor and camera motion, tile scrolling, stacked pools and frame rates from
30 to 240 Hz. The targeted Python suites passed 48 tests and the Vulkan
shader check validated 106 embedded modules. No compatibility gate changed.
