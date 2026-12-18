# Gravity Bone and Thirty Flights of Loving lighting and item framing

18 December 2026 · Windows x86 · OpenGL and Vulkan · Live, partial

The [measurement record](2026-12-18-blendo-lighting.json) identifies
the Steam executables, x86 modules, archives, fnTech2 builds, capture
commands, views and results. The local comparison is in
`.tmp/blendo-light/index.html`. The images and retail files stay local.

## Retail observations

Both games save model shading 2, stencil shadows with alpha 0.4, and
bloom enabled. Their stored settings and the images differ.

| Steam game | Base FOV | Bloom sample size | Darkening passes | Threshold | Intensity | Alpha |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Gravity Bone | 80° | 128 | 4 | 0.08 | 0.6 | 0.2 |
| Thirty Flights of Loving | 90° | 256 | 2 | 0.68 | 2 | 0.3 |

In the airport corridor (`lob1`), turning bloom off reduced the old
OpenGL build's mean absolute difference from retail from 23.03 to 1.96
and Vulkan's from 23.01 to 1.81. Increasing the lightmap scale would
also have changed the already similar unbloomed walls. The orange and
sleeves had a separate defect. The orange appeared as a flat silhouette
and the bright edges of the sleeves were missing. In `hof1`, the lift
and the world beneath it gave the held item different colours.

In standalone Gravity Bone, a fixed pose of the card in `hof1` lets us
measure framing without relying on the FOV printed by the console. At
44 pixels below the centre, the span from the first to the last pixel
whose red channel exceeds 160 changes as follows.

| Retail viewport | Automatic width | Fixed 80° width | Inferred automatic angle |
| --- | ---: | ---: | ---: |
| 960 × 720 | 596 px | 596 px | 80.0° |
| 1152 × 720 | 541 px | 715 px | 95.9° |
| 1280 × 720 | 498 px | 794 px | 106.4° |

The angle estimate is twice the arctangent of the fixed-to-automatic
width ratio times the tangent of 40°. The sweep supports scaling the
angle by the ratio of the viewport aspect to 4∶3 on wide screens.
fnTech2 limits this automatic angle to 160° for extreme ratios. That
limit is a safety choice. Thirty Flights keeps vertical FOV on wide
screens, including when running its bundled Gravity Bone story. Both
profiles default to `cl_gunfov 0` so items follow the camera. Saved
overrides and manual `cl_adjustfov` modes remain available.

## Rendering changes

- The standard SDR paths share a per-channel glow shader. It approximates
  the reduced image and repeated darkening using five samples and a
  bounded spread. Thirty Flights supplies extra intensity and alpha
  through player stats 44 and 45. The client bounds both values. Use
  `r_blendo_bloom 0` for the general bloom path, also used for linear
  and HDR rendering. The master bloom switch still applies.
- Models use directional shading with a 1.5 signed contribution and the
  game's minimum-light rule. On the stock maps the static world supplies
  a single lightmap sample. Moving brushes still receive the shadow.
  Relit maps retain their own light lookup. On horizontal floors the
  projected shadow extends towards negative world X by about 0.707
  units per unit of height. Ramps keep vertical projection.
- The bundled `parlo1` sky was black in OpenGL. The installed
  `mountains1` faces include 512 × 512 sides and 256 × 256 caps. The
  six-file loader now resamples mismatched faces to the first face's
  upload resolution so the cube is complete. Vulkan already drew the sky.

The public [Blendo GPL source](https://github.com/blendogames/thirtyflightsofloving/tree/245e73bb183396319d75d4ca79e4421670a73be3)
was a behavioural reference. The relevant paths are `client/cl_view.c`
(camera and stat units), `tfol/g_abel_target.c` (scripted bloom),
`renderer/r_bloom.c` (reduction and blending), `renderer/r_alias.c`
(normal shading and projection) and `renderer/r_light.c` (light sampling
and shadow direction). The implementations here use fnTech2's own
renderer paths. No external code or game data was incorporated.

## Measurements

Each pair below gives the original and updated average absolute
difference from the corresponding retail image per 8-bit RGB channel.
Lower is closer. Each view has equal weight. The eight standalone views
cover `parlo1` and `hof1` with the level view, card, hammer and tray. The
ten Thirty Flights views cover `lob1` and `bar1` with the level view,
camera and orange, plus the four club views in the bundled story.

| Game | Window | Views | OpenGL | Vulkan |
| --- | --- | ---: | ---: | ---: |
| Gravity Bone | 1280 × 1024 | 8 | 39.46 → 4.12 | 39.50 → 3.85 |
| Thirty Flights of Loving | 1280 × 720 | 10 | 20.70 → 2.91 | 16.44 → 3.08 |

The gallery also includes bloom-off and hidden-model diagnostics and
ten standalone 1280 × 720 comparisons. The earlier widescreen build
already had the lighting and base FOV changes. It isolates the remaining
projection error and is excluded from the original-build averages.
For example, the wide `hof1` hammer shot went from 12.25 to 1.62 on
OpenGL and 12.22 to 1.52 on Vulkan.

All frames came from in-engine screenshot commands, with fresh
windowed fnTech2 homes and isolated retail copies. Item studies use
`gun_model` and eight `gun_next` steps to match the pose. Only level
views represent natural spawn equipment. The 1280 × 1024 retail JPEGs
have a black strip at the top. All three engines' first 72 rows are
excluded from those measurements only. The images stay intact. There
is no geometric registration or colour adjustment. JPEG compression,
filtering, animated guests and the timing of the lift can affect
the differences. One bloom-off `bar1` diagnostic on Vulkan changed
from 0.62 to 0.64.

Separate live checks in `hof1` and `lob1` switched from the game glow
to standard bloom, disabled bloom, restored the game glow, then toggled
`gl_dotshading` off and on. Both switches visibly changed the images.
Each restored frame matched its initial RGB pixels exactly in all four
game and renderer combinations.

The Windows x86 and x64 builds passed 44 native tests each. The live
images use the supplied Windows x86 modules on an NVIDIA GeForce RTX
4060 Laptop GPU. The whole campaigns, every scripted flash, physical
HDR output, other GPUs and other platforms remain unverified by this
comparison. The module, save and network contracts are unchanged.
