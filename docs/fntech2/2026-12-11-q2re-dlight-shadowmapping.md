# 2026-12-11 — Quake II Rerelease (`q2re`) dynamic lighting & shadowmapping parity and hardening

Machine-readable companion:
[`2026-12-11-q2re-dlight-shadowmapping.json`](2026-12-11-q2re-dlight-shadowmapping.json).

## Summary

Completed, hardened, and optimized the end-to-end **Quake II Rerelease
(`q2re`)** dynamic light and shadowmapping pipeline across BSP visibility,
server entity replication, client parsing/lighting/flashlight/temporary
entities, shared shadow frontend (`src/renderer/shadow_frontend.c`), OpenGL
(`src/refresh/`), and Vulkan (`src/rend_vk/`), informed by retail `q2re`
`pak0.pak` observations and [WORR](https://github.com/DarkMatter-Productions/WORR)
(`cae4f51b8c6a6cda5a18419ac54645c0a767adb9`, `GPL-2.0-or-later`), while
preserving non-regression on classic `q2` (`gamex86.dll`).

## Key implementation facts

- **BSP 2-hop PVS & server shadow-caster replication (`src/common/bsp.c`, `src/server/`)**:
  - `BSP_Load` computes real 2-hop `bsp->pvs2_matrix` via 64-bit word OR over
    `pvs_matrix` (previously left `NULL`).
  - Added `sv_shadow_strict_replication` (default `0`). In `SV_BuildClientFrame`,
    when `client->csr->extended` (`q2re`) and `!sv_shadow_strict_replication`,
    shadow-casting models (`modelindex && !(renderfx & RF_NOSHADOW)`) use
    `clientpvs2` so off-screen casters near doorways still project shadows into
    the player's view, while `RF_CASTSHADOW` remains on `clientphs` and classic
    non-extended profiles stay strictly on `clientpvs`.
- **Client `q2re` shadowlight, flashlight & dlight accuracy (`src/client/`)**:
  - Fixed `CS_SHADOWLIGHTS` off-by-one (`<=` into `CS_ITEMS` -> `<`) and
    hardened configstring parsing (`strtol`/`strtof`, clearing slots on empty
    or malformed updates, supporting both 12-field retail and 13-field
    `max_fade_dist` payloads, and accepting real retail `pak0.pak` ranges:
    cones up to `180°` in `mgu2m2`, inverted `fade_start > fade_end` in
    `biggun`/`mgu1trial`, resolutions `356`–`2048`).
  - Preserved `ent->serverframe == cl.frame.number` for retail `SVF_NOCLIENT`
    toggleable `dynamic_light` entities, interpolated moving shadowlights
    without teleport snapping or floating-point drift on static lights, and
    fixed `dl->die == dl->start` divide-by-zero NaN in `CL_AddDLights`.
  - Implemented torso-mounted `EF_FLASHLIGHT` (`radius=1024`, `intensity=6.0`,
    `coneangle=24°`, `resolution=512`, `+4` forward, `-18` up, solid-wall
    `CL_Trace` clamping, optional `cl_flashlight_torso_sway`), wired
    `ent.id` / `ent.owner_entity` / `gun.owner_entity` / `shadow_skip_effects`
    including the first-person shadow caster (`RF_VIEWERMODEL | RF_CASTSHADOW`),
    and added `RF_NOSHADOW` to transient visual-only effects (`tent.c`).
  - Implemented stable-key priority + 256-entry sticky hysteresis tracking and
    worst-slot eviction (`V_AddLightExVis` / `V_AddLightWithKey`), fixed
    `fade_distance_to_light` inverted ranges and `cone_to_bounding_sphere` for
    `>= 90°` cones, stopped evicting momentarily zero-flickered lightstyle
    lights, clamped `V_SetLightLevel` with `isfinite`, and exposed
    `cl_dlight_debug_*` telemetry cvars.
- **Shared shadow frontend (`inc/renderer/shadow_frontend.h`, `src/renderer/shadow_frontend.c`)**:
  - Added exact precomputed 6-plane AABB frustum culling (`shadow_view_cull_t`)
    and per-view caster dirty isolation (moving casters only dirty cube faces
    they intersect).
  - Promoted wide spotlights (`>= 85°`, such as `mgu2m2`'s `120°` fan light)
    automatically to 6-face cubemap shadow pages while preserving spotlight
    cone shading; added PCF guard band (`<= 176°`) for regular cones.
  - Replaced pessimistic `max_pages / 6` light clamping with exact
    page-budgeted selection (`1` page per spotlight, `6` per point/wide light).
  - Removed volatile `dl->intensity`, slot `index`, and ephemeral
    `caster->source_index` from cache ownership and caster hashes to eliminate
    flicker/slot-shift cache churn.
- **OpenGL & Vulkan backend parity, bug fixes & optimization (`src/refresh/`, `src/rend_vk/`)**:
  - **Vulkan active-pool bug fix (`src/rend_vk/vk_shadow.c`)**:
    `VK_Shadow_BeginFrame`'s shrink loop left `vk_shadow_active_resolution_pool`
    on idle pool `4` (`1024px`), causing `VK_Shadow_EndFrame`'s
    `vk_shadow.resources_ok` gate to evaluate false and disable all Vulkan
    shadows when only `512px` pools were allocated. Replaced with
    `VK_Shadow_AnyResolutionPoolResources()`, passed real `refdef_t *` to
    `VK_Entity_EmitShadowCaster`, allowed empty views (`vertex_count == 0`) to
    clear and succeed, and invalidated `vk_shadow_page_mappings` on pool
    shrink/destroy.
  - **OpenGL & Vulkan world/entity shadow optimization**: switched both
    backends from linear full-map face scans to top-down iterative BSP tree +
    light-PVS traversal (cutting shadow faces ~10x and fixing phantom rest-pose
    inline brush-model shadows), pre-skinned/pre-lerped MD5/MD2/MD3 shadow
    vertices once per vertex, shrank Vulkan shadow vertices from 64 to 20 bytes
    via a dedicated `src/rend_vk/shaders/vk_shadow.vert` (`49` embedded SPIR-V
    modules across 8 headers), added geometric OpenGL shadow array buckets
    (`1..64` pages) and cached uniforms, aligned `gl_dynamic 0` semantics, and
    added Vulkan `VK_ENTITY_VERTEX_WEAPON` (`BIT(20)`) / `shadow_pages1.w`
    held-weapon spotlight cone bypass parity.
  - **Shader quality & FP16 EVSM fix (`src/refresh/shader.c`, `vk_world_shadow.frag`, `vk_entity.frag`)**:
    added pre-`sqrt` `dist2` early-out, `90°` spotlight `cone.w` guard, 12-tap
    IGN-rotated Poisson PCF and 12+12 PCSS, explicit `textureLod(..., 0.0)`
    moment fetches inside dynamic branches, and depth-scaled FP16 EVSM
    `min_variance` (`depth_scale = 0.001 * evsm_exponent * depth; min_var = max(min_var, depth_scale * depth_scale)`),
    eliminating the `RGBA16F` exponent-boundary contour line across lit walls
    on both OpenGL and Vulkan.

## Verification

- **Host environment**: Windows 11, GPU `Intel(R) Iris(R) Xe Graphics`, Vulkan
  SDK `1.4.313.1` (`glslangValidator` + `spirv-val`), Windows x64 and x86.
- **Base commit**: `ff4d0fb6bb359afb3941b1f1d30ace103d5fffb4`.
- **Clean builds & automated tests**:
  - `meson/build/win64-dev` (x86_64): `fntech2.exe`, `fntech2.ded.exe`, and
    8/8 `meson test` passing (including new `renderer_tests` coverage for
    6-plane frustum culling, page-budgeted mixed cone/point + wide-cone
    cubemap fallback, per-face caster dirty isolation, and flicker/slot-shift
    cache reuse).
  - `meson/build/win32-dev` (x86): `fntech2.exe`, `fntech2.ded.exe`, and 8/8
    `meson test` passing.
  - `python -m pytest -q`: 37/37 passed, including
    `scripts/gen_vk_shaders.py --check` (`49` `spirv-val`-verified modules) and
    `test_q2re_dlight_and_shadowmapping_contracts`.
- **Windowed runtime & visual probes (`+set vid_fullscreen 0`, `960x540`,
  `+set s_enable 0`, isolated `+set homedir .tmp/shadow-verify/<case>`)**:
  - `q2re` `base1` PCF (`r_shadow_filter 1`, Win64): GL and VK visually
    matched (`selected=8 views=8 capacity=8 size=512`, BSP-pruned faces, clean
    static page reuse).
  - `q2re` `base1` EVSM (`r_shadow_filter 3`, Win64): GL and VK visually
    matched with FP16 contour line eliminated; `VK_LAYER_KHRONOS_validation`
    reported `0` VUIDs (`rc=0`).
  - `q2re` `base1` VSM (`r_shadow_filter 2`) & PCSS (`r_shadow_filter 4`,
    Win64): clean GL and VK parity (`rc=0`).
  - `q2re` `base1` Flashlight (`give flashlight; use flashlight`, Win64):
    torso-offset shadow parallax and `owner_weapon_spot` blaster illumination
    matched across GL and VK (`0` VUIDs on VK, `rc=0`).
  - `q2re` `mine1` (`r_shadowmap_lights 12`, Win64): GL and VK both selected
    `12` shadowlights (`views=12 pages=12 capacity=16`, `rc=0`).
  - `q2re` `mgu2m2` (`teleport 1160 3520 16`, `120°` `1024px` flickering fan
    shadowlight, Win64): GL and VK both rendered 6-face `1024px` cubemap fan
    shadows with stable cache ownership across lightstyle flicker (`0` VUIDs on
    VK, `rc=0`).
  - `q2re` `base1` `gl_dynamic 0` (Win64): GL and VK both reported
    `candidates=0 views=0` (`0` VUIDs on VK, `rc=0`).
  - Classic `q2` `base1` (Win32 x86, `E:\Games\q2Clean\baseq2\gamex86.dll`): GL
    and VK exited `0` with clean non-regressive screenshots.

## Scope & limits

- Advances evidence under the `q2re` `Rendering (MD5, KFont, per-pixel lighting), audio & input`
  gate (`PARTIAL`) and confirms non-regression on classic `q2` (`PARTIAL`).
  Full-campaign playthroughs, OpenAL EFX reverb, controller/input, demos,
  savegames, and peer interoperability remain open.
