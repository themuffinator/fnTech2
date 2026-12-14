# Peer id Tech 1/2 Renderer Comparison & Post-1.0 Enhancement Plan

> **Development status:** Architectural review and roadmap scoping against committed fnTech2 source (`2cd6e974`, `0.1.0` development). Evidence level: **`Source`** (static inspection of fnTech2 renderer resource budgets plus comparative review of peer open-source id Tech 1/2 renderers: **Quake2XP**, **Quetoo**, **Warfork / QFusion**, **Alien Arena / CRX**, and **DarkPlaces / Nexuiz / Xonotic**). Strictly scoped to rendering and visual authoring capabilities — game-title compatibility for those standalone engines is intentionally excluded. No compatibility gates close from this review; accepted enhancements enter [`ROADMAP.md`](ROADMAP.md) under explicit post-1.0 tasks (`REND-14`, `REND-15`, `REND-16`, `REND-17`) and an expanded live lookdev workflow inside `UXLN-09`.

Machine-readable companion:
[`2026-12-14-peer-renderer-enhancements-review.json`](2026-12-14-peer-renderer-enhancements-review.json).

---

## 1. Scope and architectural constraints verified in source

Before adopting any capability observed in peer engines, each candidate was checked against `AGENTS.md` Invariants 4, 11, and 13 and fnTech2's current OpenGL (`src/refresh/`) and Vulkan (`src/rend_vk/`) resource boundaries:

1. **OpenGL 16-TMU hardware floor (`src/refresh/gl.h:1190-1215`):** Fragment TMUs `0..15` (`TMU_TEXTURE` through `TMU_DELUXEMAP`) are already at `16 / 16` (the OpenGL 3.2/3.3 and OpenGL ES 3.0 `GL_MAX_TEXTURE_IMAGE_UNITS` floor). New world/entity samplers must **alias non-overlapping slots** rather than exceeding 16 TMUs (`TMU_VOLUMETRIC_2D` at slot 12 is strictly postfx-only, mirroring how `REND-10` aliased `TMU_BRDF_LUT`/`TMU_IBL_ENV` onto `TMU_EXPOSURE`/`TMU_LUT`).
2. **Clustered Forward+ MSAA & PBR energy conservation (`REND-03`, `REND-10`, `REND-11`):** fnTech2 preserves continuous hardware MSAA + Alpha-to-Coverage through linear HDR post-processing and already evaluates skybox IBL + box-parallax reflection probes during opaque shading. Any screen-space reflection (SSR) pass must **never double-count IBL specular** and must allocate zero extra MRT attachments or VRAM when disabled.
3. **Vulkan descriptor set 2 & ORM packing (`vk_world_shadow.frag:130-132`, `inc/renderer/material.h:78-170`):** Descriptor set 2 currently occupies bindings `0..11` (`9=pbr_brdf_lut`, `10=pbr_ibl_env`, `11=PbrProbes`), leaving `binding = 12+` cleanly available. Per-material PBR extensions (`subsurface`, `clearcoat`, `wetness`) must preserve zero push-constant expansion and `0 B` overhead when `r_pbr 0`, using a compact per-material parameter UBO/SSBO or packed material table rather than overflowing the 8-bit ORM alpha byte.
4. **Existing Hi-Z, sky-exposure, GI grid, and oblique-reflection foundations:**
   - Hi-Z depth pyramids already exist in both backends (`GL_WorldMdi_BuildHiZ` in `src/refresh/surf.c:1285` and `PERF-09` Vulkan Hi-Z).
   - Per-face/per-luxel sky-exposure masking (`lm.a`) and the `16×16×8` 3D irradiance grid (`r_gi_grid_t`, `inc/renderer/map_lights.h:63-94`) already exist across OpenGL (`TMU_GI_GRID`) and Vulkan (GI SSBO).
   - Lengyel oblique near-plane clipping (`inc/renderer/planar_reflect.h`) and LRU-pooled transient targets (`src/renderer/render_graph.c`) already exist for single-bounce planar reflections (`REND-06`).
5. **Clean-room `GPL-2.0-or-later` provenance:** All adopted capabilities are designed clean-room from public graphics literature and fnTech2's existing architecture — zero code imported from Quake2XP, Quetoo, QFusion/Warfork, CRX/Alien Arena, or DarkPlaces.

---

## 2. Adopted enhancements (mapped to roadmap tasks)

| Task ID | Priority | Peer Inspiration | Adopted Capability & Key fnTech2 Design Decision |
| --- | --- | --- | --- |
| **`REND-14`** | `P2` (After 1.0) | Quake2XP (`SSLR`) + modern Forward+ shadowing | **Hi-Z Screen-Space Reflections (`r_ssr 0\|1\|2`) & Screen-Space Contact Shadows (`r_contact_shadows 0\|1`):** Lazy thin normal/roughness MRT allocated *only* when `r_ssr > 0`, paired with a deferred indirect-specular split (`mix(probe_ibl_spec, ssr_hit, hit_conf)`) so Forward+ MSAA stays intact and PBR specular never double-counts. Half-res Hi-Z raymarch against previous-frame linear HDR color + roughness-cone filtering + temporal reprojection with disocclusion clamping; Tier 1 degrades cleanly to `REND-10` probes. Contact shadows run a 6–8 step IGN-jittered depth raymarch along Sun/hero-light direction gated by `N·L`, sky-exposure/direct-lit mask, short-range (`0..96 u`) fade, and viewmodel depth exclusion (`raw_d <= 0.305`). |
| **`REND-15`** | `P2` (After 1.0) | DarkPlaces (cubemap light filters, `r_shadow_bouncegrid`) & Quake2XP (projected light filters, coronas) | **Projected Light Cookies / Octahedral Gobo Atlas (`r_light_cookies`), Depth-Occluded Coronas (`r_coronas`), & Dynamic Visibility-Aware Multi-Bounce GI (`r_realtime_gi 3`):** Pack 2D spotlight cookies (flashlight lens, grates, projectors) and 360° octahedral-encoded omnidirectional gobos (cages, rotating hazard beacons, stained glass, overhead caustics) into one `sampler2DArray` atlas aliased onto OpenGL `TMU_LIGHT_COOKIES = TMU_VOLUMETRIC_2D` (`<= 16` TMUs) and Vulkan set 2 `binding = 12`, sampled by both surface lighting (`REND-11`) and volumetric froxels/raymarch (`REND-12`). Add GPU depth-tested HDR coronas from `map_lights.c` and a Tier 2/3 player-centered 3D irradiance cascade fed by budgeted `PERF-12` parallel BSP bounce rays for dynamic moving lights, explosions, lava, and Sun CSM. |
| **`REND-16`** | `P2` (After 1.0) | Quake2XP (`SSS`, extended materials) & Alien Arena (organic/foliage look) | **Extended PBR Surface Shading (Sub-Surface Scattering `r_pbr_sss`, Clearcoat `r_pbr_clearcoat`, & Dynamic Outdoor Weather Wetness `r_weather_wetness`):** Extend `r_material_t` + `.mat`/`.script` overrides with compact zero-push-constant parameters for wrap-diffuse/back-lit sub-surface transmission (`R_MAT_CLASS_FLESH`, foliage, banners, slime, crystals), energy-conserving clearcoat (wet stone, visors, painted sci-fi metal), and sky-exposed (`lm.a > 0`) outdoor rain wetness (darkened albedo, reduced roughness, clearcoat sheen, subtle animated ripple normal perturbation — indoor surfaces stay dry). |
| **`REND-17`** | `P3` (After 1.0, optional) | Quetoo (security cameras, portals), Warfork & DarkPlaces (portals/mirrors) | **Generalized 1-Bounce Render-to-Texture Portals, Mirrors & Security Cameras (`r_portals`):** Generalize `planar_reflect.h` and `REND-06`'s single-bounce reflection pass into a bounded, LRU-pooled 1-bounce subview system (`max_subviews` cap, PVS rooted at portal/camera destination, oblique near-plane clipping, `0` overhead when no portal/camera surface is in PVS) bindable via `.mat`/`.script` and map triggers. |
| **`UXLN-09`** *(expanded)* | `P2` (After 1.0) | Quake2XP & DarkPlaces (in-game interactive light editors) | **Live Lookdev / Lighting, Fog Volume & Material Authoring Mode inside `UXLN-09`:** Extend the planned Dear ImGui 3D Entity Editor (`maps/<map>.ent`) with a live Lighting & Material tab authoring `maps/<map>.lights.json` (lights, cones, cookies, shadows, Sun angle/color), oriented `fog_volume` boxes, and `.mat` PBR overrides (roughness, metallic, SSS, clearcoat, normal/parallax scale) with instant viewport preview and safe `homedir/` export. |

---

## 3. Peer capabilities explicitly rejected (rationale)

| Rejected Peer Feature | Source Engine(s) | Why fnTech2 Rejects It |
| --- | --- | --- |
| **Legacy Deferred Lighting Pass (`r_shadow_deferred`)** | DarkPlaces | Breaks continuous hardware MSAA + Alpha-to-Coverage (`REND-03`, `REND-08`), inflates G-buffer VRAM/bandwidth on iGPUs and 32-bit Win32 builds, and complicates legacy/transparent coexistence. fnTech2's Clustered Forward+ (`PERF-07`, `REND-11`) already handles 256+ lights with full MSAA. |
| **Client-Side ODE Ragdoll Physics** | Alien Arena (CRX) | Violates `AGENTS.md` Invariant 4 (frozen game-module ABIs) and desynchronizes corpse/gib hitboxes, demos, and multiplayer parity across retail DLLs and QuakeC VMs. |
| **User-Editable Raw External GLSL Shaders** | Quake2XP | Breaks OpenGL ↔ Vulkan SPIR-V lockstep (`93/93` pre-validated SPIR-V modules) and creates brittle driver regressions. Extensibility stays strictly data-driven via `.mat`, `.script` (`Q2CL-03`), and `.lights.json`. |
| **Third Native Graphics Backend (`SDL_GPU` / `NRI` for DX12 & Metal)** | Quetoo, Warfork | Replacing or triplicating already-closed, validated OpenGL and Vulkan backends adds large maintenance cost without blocking capability; revisit only if `PLAT-02` macOS Apple Silicon encounters an unresolvable MoltenVK blocker. |
| **Quake III Curved Bézier Patches** | Quetoo, Warfork, DarkPlaces | Unnecessary unless a Q3-BSP engine profile is explicitly promoted from [`deferred-decisions.md`](roadmap/deferred-decisions.md) (`OPT-02`). |

---

## 4. Preset & rollback discipline

Every new rendering capability (`REND-14`–`REND-17`) obeys `AGENTS.md` Invariants 11 and 13:

- **Zero-overhead rollback:** *Vanilla / Purist*, *Software (1997)*, *Retro* presets (`voodoo2`, `psx`, `n64`, `verite`, `mystique`, `powervr`, `crt`), *Low Power*, and *Competitive* keep `r_ssr 0`, `r_contact_shadows 0`, `r_light_cookies 0`, `r_coronas 0`, `r_realtime_gi 0`, `r_pbr_sss 0`, `r_pbr_clearcoat 0`, `r_weather_wetness 0` (`0 B` extra VRAM, `0` extra GPU passes, byte-identical classic output).
- **Tiered defaults:** *Balanced* keeps screen-space raymarching off (`r_ssr 0`, `r_contact_shadows 0`) while allowing lightweight `r_light_cookies 1` when `hybrid` lighting is active; *Quality* enables `r_contact_shadows 1`, `r_ssr 1` (Tier 2/3), `r_light_cookies 1`, `r_pbr_sss 1`, `r_pbr_clearcoat 1`; *Ultra* enables `r_ssr 2`, `r_contact_shadows 1`, `r_light_cookies 1`, `r_coronas 1`, `r_realtime_gi 3` (Tier 2/3), `r_pbr_sss 1`, `r_pbr_clearcoat 1`, and `r_weather_wetness 1`.
- **Win32 x86 & Tier 1 safety:** Half-res SSR targets, cookie atlases (`<= 2–4 MiB` compressed/R8), and irradiance cascades obey `r_hw_caps_t` VA/VRAM caps with automatic idle release and graceful Tier 1 fallback.
