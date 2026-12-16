# Enhanced liquids on OpenGL and Vulkan

On 2026-12-16 the Windows x64 Quake II Rerelease and x86 Quake II clients
completed 57 paired views on an NVIDIA GeForce RTX 4060 Laptop GPU. The
[scripts and measurements](2026-12-16-liquid-scene.json) cover 114 engine
PNG captures with the matching local game modules. The visual comparison
informed the design. All effects use engine-generated assets and original
implementation code. No compatibility gate changes follow from these tests.

## Changes by quality level

The existing `r_liquid_quality` setting still defaults to Medium. Classic
uses the original warp and skips the enhanced scene preparation. Low
retains the two-layer wave and refraction path.

1. Medium varies roughness, transmission and wave strength with local light
   and flow. High also tracks the nearest 16 exposed bank segments for wet
   contact, foam and heat spill. Interior edges do not create false shorelines.
2. Medium gives slime a shifting film with gas pockets and lava a cooling
   crust with hot fissures. High adds vapor and embers.
3. Waterfall sheets follow gravity from Medium up. High adds mist, spray,
   droplet impacts and wakes from the camera and nearby moving entities.
   Extra particles share a cap of 96 on High and 192 on Ultra. Existing game
   particles have priority.
4. High supports two active 128×128 ripple fields. Ultra supports four
   256×256 fields, with impulses in flowing channels. Connected horizontal
   world faces share a field. Dry cells block waves. The solver runs at
   60 Hz and reuses idle or least recently touched fields when needed.
5. High attenuates light along the submerged part of the view ray and adds
   scattered light with depth. Ultra adds suspended particles, rising
   bubbles and deferred caustics.

Both backends use shared surface, ripple and medium shader sources.
Vulkan now recognizes warp and flow flags stored on texture metadata.
OpenGL binds the normal attribute on unlit warp surfaces and refreshes
legacy sky faces when a different map has overwritten the shared cubemap.
Reflection probe generations now advance across level loads.

## Live results

The main x64 run covered `fact1 → waste1 → q2dm3 → q2dm1 → cool1 → fact1`.
The table shows full-frame mean absolute differences per RGB channel on
a 0–255 scale. The captures use the linear pipeline, 1024×576 resolution
and fixed 16 ms steps. The two sessions run independently.

| View | Medium | Ultra |
| --- | ---: | ---: |
| `fact1` waterfall | 1.332 | 1.419 |
| `waste1` slime | 1.558 | 1.664 |
| `q2dm3` lava | 1.369 | 1.540 |
| `q2dm1` shallow pool | 0.637 | 0.635 |
| `cool1` surface | 0.937 | 1.046 |
| `cool1` looking up underwater | 0.721 | 0.737 |
| `cool1` deep view | 0.567 | 0.625 |

- Visual inspection confirmed aligned lava fissures, slime bubbles, reflected
  lights, waterfall streaks and spray, an expanding foam ring after impact,
  and refraction through the surface from below.
- For each backend a paused Classic → Ultra → Classic cycle restored every
  RGB value in four scenes. Classic itself has differences across renderers,
  particularly in lava and slime brightness (4.326 and 5.873 in the main run).
  The round trip checks for leaked state within one renderer.
- In a separate crossing sequence the mean difference during the underwater
  fade was 3.563 and dropped to 0.692 after settling. Moving particles and
  reflection detail can differ between frames.
- In the `cool1 → q2dm1 → cool1` loop the first and return sky views differed
  by 0.021 on OpenGL and 0.022 on Vulkan. The submerged views used
  `cool1` after BSP checks showed that the initially proposed deep
  `q2dm1` positions were inside solid geometry.
- The x86 retail run used an isolated spawn override for `cool1`. The
  differences at Classic, Medium and Ultra were 0.940, 0.754 and 0.785.
- Renderer and preset tests passed on both Windows architectures. The
  synthetic BSP tests cover a shared diagonal, stacked and separate
  pools, dry space inside a bounding box, a bad edge, tier changes,
  splash particles and the underwater toggle. Forty-eight Python tests
  passed and all 106 embedded Vulkan modules passed the shader check.

## Reproduction and limits

Use each profile's executable and matching installation from the companion
JSON. Set `FNTECH2_HEADLESS=1` and create a fresh home under `.tmp/` for each
renderer and run. Write the selected `audit_cfg` lines to
`<home>/baseq2/audit.cfg`. For x86 also write the supplied synthetic
`probe/cool1.ent` lines under `<home>/baseq2/`. Substitute the full paths
and renderer name in the command template. Compare the PNGs under
`<home>/baseq2/screenshots/`.

Waterfall detection uses orientation, material names and flow flags.
Static pool connectivity requires matching BSP edges and excludes moving
brushes. Maps without static pool polygons use a volume fallback. These
checks do not establish performance on lower-end GPUs, other operating
systems or behavior across all registered profiles.
