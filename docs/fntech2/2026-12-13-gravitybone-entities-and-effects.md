# 2026-12-13 — Gravity Bone (`gravitybone`) full entity and effect parity verification

Machine-readable companion:
[`2026-12-13-gravitybone-entities-and-effects.json`](2026-12-13-gravitybone-entities-and-effects.json).

## Summary

Completed an exhaustive audit and implementation pass for all Blendo Games
*Gravity Bone* (`gravitybone`) entities, temporary entities (`TE_*`), entity
effects (`EF_*`), render flags (`RF_*`), entity events (`EV_*`), muzzle flashes
(`MZ_*`/`MZ2_*`), `SVF_*`/`RDF_*` proxy isolation, textured particles, surface
decals, beams, and KMQuake2 `.script` material shaders across both the **OpenGL**
and **Vulkan** renderers, verified against the official GPL-2.0-or-later Gravity
Bone source and a read-only local retail Steam installation (`baseq2/pak0.pk3`,
544 files, `kmq2gamex86.dll`).

## Key implementation facts

### 1. Server ABI & refdef flag isolation (`inc/shared/kmq2_game.h`, `src/server/kmq2_proxy/kmq2_proxy.c`, `src/client/screen.c`)

- Isolated KMQuake2/Lazarus `svflags` at the `kmq2_proxy` boundary with
  `KMQ2_SVF_ENGINE_MASK` (`SVF_NOCLIENT | SVF_DEADMONSTER | SVF_MONSTER`),
  preserving game-private flags (`SVF_DAMAGEABLE=0x08`,
  `SVF_TRIGGER_CAMOWNER=0x10`, `SVF_MUD=0x20`, `SVF_GIB=0x40`) inside game
  edicts so they never collide with fnTech2/KEX `SVF_PLAYER`/`SVF_BOT`/
  `SVF_NOBOTS`/`SVF_RESPAWNING`.
- Masked `gps->rdflags` in `kmq2_client_to_server` by profile: Gravity Bone
  (`!kmq2_is_tfol`) strips bit 4 (`KMQ2_RDF_BLOOM=16`) so it never collides with
  `RDF_TELEPORT_BIT`/`RDF_NO_WEAPON_LERP` or TFoL's `KMQ2_RDF_CAMERAEFFECT`.
- Guarded the `KMQ2_RDF_LETTERBOX | KMQ2_RDF_CAMERAEFFECT` crosshair suppression
  in `SCR_DrawCrosshair` (`src/client/screen.c`) with `is_tfol` so Gravity Bone
  crosshairs and `+use` prompts remain visible.

### 2. Textured particle & surface decal rendering parity (`inc/refresh/refresh.h`, `src/refresh/tess.c`, `src/rend_vk/vk_entity.c`)

- Extended `particle_t` with zero-default optional fields (`image`, `flags`,
  `dir`, `angle`) and flags (`PART_FLAG_WORLD_SCALE`, `PART_FLAG_ADDITIVE`,
  `PART_FLAG_DECAL`). Standard particles keep the unmodified GPU-instanced fast
  path on both OpenGL and Vulkan.
- Implemented textured, rotated, world-scaled (`half = scale * 0.75f`),
  additive/alpha-blended billboard quads and surface-oriented `PART_FLAG_DECAL`
  quads (with `GL_POLYGON_OFFSET_FILL` + `GLS_CULL_DISABLE` in OpenGL and
  tangent-plane quads via `VK_Entity_EmitTriBlend` in Vulkan).

### 3. OpenGL & Vulkan entity/material parity (`inc/renderer/program_key.h`, `src/refresh/{main,mesh,shader}.c`, `src/rend_vk/vk_entity.c`)

- Added `GLS_SCROLL_ENABLE` UV offset (`v_tc = a_tc + u_scroll;`) to
  `write_mesh_shader` so `tcmod scroll` animates on OpenGL MD2 models (fixing
  `models/objects/windows/win_32x64.script` scrolling rain windows).
- Added `GLSEXT_MESH_ENVMAP` (`1ULL << 11`) view-space `GL_SPHERE_MAP` spherical
  reflection UVs in OpenGL `write_mesh_shader` / `draw_alias_mesh` and matched
  the same view-space spherical reflection UVs and alpha blend in Vulkan
  `VK_Entity_AddAliasMesh`.
- Added CPU backface culling in Vulkan `VK_Entity_AddAliasMesh` for scripted
  translucent meshes that do not declare `twosided` (matching OpenGL's default
  `GL_CULL_FACE` so `win_32x64.md2` rain windows render identically on OpenGL
  and Vulkan).
- Added full `RF_MIRRORMODEL` support (negated Y axis + reversed triangle
  winding) and zero-size `.sp2` elision (`width <= 0 || height <= 0` for
  `sprites/point.sp2` and `sprites/freonparticle.sp2`) in both OpenGL and
  Vulkan, plus `RF_TRANS_ADDITIVE` alpha bucketing in `GL_DrawEntities`.

### 4. Gravity Bone client entities, effects, events, and audio (`src/client/{client.h,effects.c,entities.c,newfx.c,tent.c,view.c}`)

- Registered retail Gravity Bone `gfx/particles/*.tga` (including 7-frame
  `r_explod_1..7.tga`, `smoke.tga`, `basic.tga`, `freonbasic.tga`,
  `glass.tga`/`glass2.tga`, `blood*.tga`, `bubble.tga`, `blaster.tga`,
  `r_flash.tga`) and `gfx/decals/*.tga` (`blood_1..5.tga`, `bulletmark.tga`,
  `shadow.tga`) plus Blendo event sounds (`misc/fhit3.wav`, `player/land0.wav`,
  slosh/wade/mud/ladder sounds).
- Implemented Gravity Bone temp entities and entity effects:
  - `TE_EXPLOSION1_NP` waterfall (`CL_BlendoWaterfallParticles`) enabled for all
    `Com_GameIsBlendo()` profiles (fixing `parlo1` waterfall at `8 416 344`).
  - `TE_FLECHETTE` lava plume (`CL_BlendoLavaParticles`) for `func_lavashooter`
    in `hof1`.
  - `TE_FREONHIT` crisp cyan mist + 2-layer `freonbasic.tga` frost decals
    (`CL_BlendoFreonParticles`) and `models/objects/laser/tris.md2` Freon trail
    routing (`CL_BlendoFreonTrail`).
  - Particle-based explosions (`CL_BlendoExplosion` with 7-frame `r_explod`
    flipbook, flash, sparks, dynamic light, scorch decal), bullet/shotgun
    gunsmoke + sparks + `bulletmark.tga`, blood hits + deferred solid-surface
    `blood_1..5.tga` splat decals, `TE_STEAM` (`CL_BlendoSteamParticles` across
    all 26 `hof1` vents), `TE_BURPGAS`/`TE_CIGSMOKE`/`TE_CIGBIGSMOKE`,
    `TE_WINEGLASSBREAK` (`glass.tga` + `glass2.tga`), and sinusoidal beam sway.
  - Airplane contrails (`DT_GRENADE` white growing `smoke.tga` in
    `CL_DiminishingTrail`), KMQuake2 overloaded `EF_*` blaster combos,
    `KMQ2_EV_LOUDSTEP`..`KMQ2_EV_PLAYER_TELEPORT2` audio dispatch,
    `KMQ2_MZ_BLUEBLASTER`..`KMQ2_MZ_REDHYPERBLASTER`, and `CL_MuzzleFlash2`
    gunner/tank sound suppression matching retail `gravitybone/client/cl_lights.c`.

## Verification

- **Host environment**: Windows 11, GPU `NVIDIA GeForce RTX 4060 Laptop GPU`.
- **Base commit**: `e2fe806d6f9655653018a6e3a45e5995d400d9de`.
- **Clean builds & automated tests**:
  - `meson/build/win32-dev` (x86, Visual Studio 2022 MSVC `19.44.35222`, `/W2 /WX`):
    `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, and **23/23**
    `meson test` passing (including expanded `kmq2_abi_tests`).
  - `meson/build/win64-dev` (x64, Visual Studio 2026 MSVC `19.50.35724`):
    `fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, and **23/23**
    `meson test` passing.
  - `python -m pytest`: **113/113 passed** (including new Gravity Bone ABI,
    event, HUD, and OpenGL/Vulkan parity regression checks in
    `tests/game_profile_source_tests.py`).
- **Live windowed retail Gravity Bone verification (`win32-dev/fntech2.exe`, `1280x720`, `+set vid_fullscreen 0`, isolated `.tmp/gb-entities-verify/{gl,vk}`)**:
  - `parlo1` on **OpenGL** and **Vulkan** (`ExitCode=0`, zero shader/model/sound
    errors): verified opening elevator & title card, Saturday Club rooftop party
    & champagne-tray waiter (`modelindex2`), flying `model_train` airplanes with
    smooth `EF_GRENADE` white smoke contrails, cascading `TE_EXPLOSION1_NP`
    waterfall mist/torrent/droplets, and Freon mist + frost decals.
  - `hof1` on **OpenGL** and **Vulkan** (`ExitCode=0`, zero shader/model/sound
    errors): verified elevator descent to 70th-floor directory, animated
    `win_32x64.md2` rain windows (`tcmod scroll` + `tcmod turb` + spherical
    `envmap` matching identically across OpenGL and Vulkan between `t1` and
    `t2`), chrome `item_doorknob` spherical `envmap`, Freon mist +
    `freonbasic.tga` frost decals, Ball-Peen Hammer, and Single-Lens Reflex
    Camera viewfinder HUD.
- **Dedicated server & non-regression probes (`ExitCode=0` on all three)**:
  - `gravitybone` Win32 (`fntech2.ded.exe`, retail `kmq2gamex86.dll`, `parlo1` + `hof1`).
  - `q2` Win32 (`fntech2.ded.exe`, `E:\Games\q2Clean\baseq2\gamex86.dll`, `base1`).
  - `q2re` Win64 (`fntech2.ded.exe`, Steam `rerelease\baseq2\game_x64.dll`, `base1`).

## Remaining open items

- Full end-to-end manual playthrough of `parlo1` and `hof1` (including
  subjective OpenAL audio mix listening and all late-`hof1` scripted sequences)
  remains `PARTIAL`.
