# Quake 1 (`q1`) mega-map limits, BSPX/LIT2/.ent pipeline, and OpenGL/Vulkan visual, audio & 72 Hz physics parity (`Q1-02`, `Q1-03`)

- **Date**: 2026-12-12
- **Base commit**: `f608448369d056b6d671c82a212728c1c497c4da`
- **Submodule (`q2proto`)**: `17cdce41baa1032dee9e79cfe2f110a90f7b13e8`
- **Scope**: Closes roadmap tasks `Q1-02` and `Q1-03` ([roadmap/quake1.md](roadmap/quake1.md)), adds Architecture Invariant #13 (universal system inclusivity) to [`AGENTS.md`](../../AGENTS.md), and verifies live Arcane Dimensions 1.80 (`E:\Games\Quake\ad`) and retail `id1` parity across Windows x64 (`win64-dev`) and Windows x86 (`win32-dev`), OpenGL (Intel Iris Xe) and Vulkan (NVIDIA RTX 4060).
- **Host**: Windows 11, MSVC 19.50 (x64) / MSVC 19.44 (x86), Intel(R) Iris(R) Xe Graphics (OpenGL), NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan), OpenAL Soft WASAPI.

## Summary of implemented changes

### `Q1-02` — Mega-map limits, auto-promoting Protocol `15 → 666 → 999`, and `BSPX` / `LIT2` / `.ent` pipeline

1. **Raised on-demand engine limits (`inc/q1/q1_defs.h`, `inc/q1/q1_server.h`, `inc/q1/q1_client.h`)**:
   - Raised model and sound precache caps to `Q1_MAX_MODELS = 4096` and `Q1_MAX_SOUNDS = 4096`.
   - Dynamic `max_edicts` cvar (default `8192`, auto-scales up to `32768` based on map entity block count) and dynamically growable client entity (`q1_cl.entities`), PVS-culled static entity (`q1_cl.static_entities`, up to `16384`), and static sound (`1024`) pools so lower-memory systems only pay for what a map needs.
   - Chunked dynamic signon buffers (`q1_signon_chunk_t`, `32000` B chunks streamed across `prespawn` messages), eliminating the 64 KiB NetQuake signon overflow on massive maps (`ad_sepulcher` streams 2 signon chunks cleanly).
2. **Auto-promoting server protocol (`src/q1/q1_sv_main.c`, `src/q1/q1_cl_parse.c`)**:
   - Default `sv_protocol 0` (auto): retail BSP29 maps stay on strict NetQuake Protocol `15`, explicit `sv_protocol 15` locks strict `15` for retail wire interop, BSP2 / `> 255` models/sounds promote to FitzQuake `666`, world bounds `> ±4000` or `scale` fields promote to RMQ `999` (`Q1_PRFL_24BITCOORD | Q1_PRFL_SHORTANGLE | Q1_PRFL_EDICTSCALE`), and bounds `> ±32700` promote to `Q1_PRFL_FLOATCOORD`.
   - Full `scale` (`Q1_B_SCALE` / `Q1_U_SCALE` / `DP_ENT_SCALE`) and `Q1_SU_WEAPONALPHA` server/client wire and renderer plumbing.
3. **BSPX, HDR `LIT2`, `.ent`, external textures, and `ad_tears` thin-submodel fix (`inc/q1/q1_bsp.h`, `src/q1/q1_bsp.c`)**:
   - Restored retail `Mod_LoadSubmodels` `-1.0f / +1.0f` bounds spread (with midpoint guard for degenerate hulls), resolving `qbsp` 1-unit-shrunk thin planar submodels that triggered `backwards mins/maxs` in Arcane Dimensions `ad_tears` (`func_illusionary_on`).
   - External `maps/<map>.ent` entity lump override.
   - Bounds-checked `BSPX` directory parser (`RGBLIGHTING`, `LIGHTING_E5BGR9`, `DECOUPLED_LM`, `LMSHIFT`, `LIGHTGRID_OCTREE`, `BRUSHLIST`), rejecting truncated or out-of-bounds directories safely.
   - HDR `LIT2` (`QLIT` v`0x00010002` / v`2` `E5B9G9R9`) decoder (`Q1_BSP_DecodeRGB9E5`) with automatic exposure scaling.
   - External texture and `_glow`/`_luma` override probing (`textures/<map>/<safe>.*` and `textures/<safe>.*`, sanitizing `*` → `#`) preserving original miptex UV dimensions.
   - Worldspawn metadata parsing (`sky`/`skyname`, `fog`, `fog_density`/`fog_colour`, `skyfog`/`skyfog_density`, `wateralpha`/`water_alpha`, `lavaalpha`/`lava_alpha`, `slimealpha`/`slime_alpha`, `telealpha`/`tele_alpha`) and `Q1_BSP_ClassifyLiquid`.

### `Q1-03` — Visual, audio, and decoupled `72 Hz` physics parity (OpenGL & Vulkan)

1. **OpenGL & Vulkan presentation parity**:
   - Authentic `gl_overbright` (`1` = `2x` lightmap modulation default, `0` = classic GLQuake `1x`, live-togglable) across OpenGL (`src/refresh/shader.c`, `src/refresh/main.c`) and Vulkan (`src/rend_vk/vk_world.c`, `src/rend_vk/vk_shadow.c`).
   - Pixel-art texture filtering default (`r_q1_pixelart 1` → `GL_NEAREST_MIPMAP_LINEAR` with anisotropy) across OpenGL (`src/refresh/texture.c`) and Vulkan (`src/rend_vk/vk_ui.c`).
   - Full EXP2 global fog (`worldspawn`, `Q1_SVC_FOG` timed blends, `fog` command, `r_skyfog`) matching FitzQuake/QuakeSpasm `exp(-(density/64 * dist)^2)` across OpenGL and Vulkan.
   - 6-face custom skyboxes (`gfx/env/<name>{rt,bk,lf,ft,up,dn}`) on OpenGL (`src/refresh/sky.c`, `src/refresh/tess.c`) and Vulkan (`src/rend_vk/vk_world.c`).
   - Per-map & cvar liquid translucency (`wateralpha`/`lavaalpha`/`slimealpha`/`telealpha` + `r_*alpha`), Q1 inline brush-model (`*N`) embedded/external miptex + glowmap + `SURF_ALPHATEST` cutout + liquid alpha resolution on Vulkan (`src/rend_vk/vk_entity.c`), underwater screen warp (`r_waterwarp`), optional `scr_sbaralpha`, and opt-in `q1_r_dlight_shadows`.
   - Portable opt-in `r_dither` (4×4 Bayer quantization) and `r_scale` (`1..8` bridged to `r_resolutionscale`) across OpenGL (`src/refresh/shader.c`) and Vulkan (`src/rend_vk/vk_postprocess.c`, `src/rend_vk/shaders/vk_postprocess.frag` + regenerated `vk_postprocess_spv.h`).
2. **Audio & soundtrack (`inc/client/sound/sound.h`, `src/client/sound/ogg.c`, `src/client/main.c`, `src/q1/q1_cl_main.c`)**:
   - `OGG_PlayTrackByName` and `OGG_SetPaused` streaming both loose files and VFS `.pak` tracks (`music/trackNN.*`, verified playing `ad/pak0.pak` `music/track180.ogg` on `ad_tears`), plus `cd` / `music` commands and `bgmvolume`.
   - BSP `leaf_ambients[4]` ambient sound mixer (`ambient_level`, `ambient_fade`) and `CL_Q1_SetUnderwater` driving automatic OpenAL Soft EFX / DMA underwater low-pass filtering.
3. **Decoupled `72 Hz` physics (`src/q1/q1_sv_main.c`)**:
   - Fixed-step physics accumulator (`sv_ticrate`, default `1/72s = 0.0138889`, bounded to 3 substeps/frame) keeping QuakeC jump, stair, air-control, and waterjump behavior deterministic across 60 / 144 / 240+ Hz rendering.

## Verification evidence

### Clean builds & automated suites

| Suite | Build / platform | Result |
| --- | --- | --- |
| `meson compile -C meson/build/win64-dev` + `meson test` | Windows x64 (MSVC) | **14 / 14 PASS** (including extended `q1_compat_tests`) |
| `meson compile -C meson/build/win32-dev` + `meson test` | Windows x86 (MSVC) | **14 / 14 PASS** (including extended `q1_compat_tests`) |
| `python -m pytest` | Windows Python 3.11 | **71 / 71 PASS** |
| `python scripts/gen_vk_shaders.py --write` | Vulkan SPIR-V codegen | **72 / 72 modules valid** |

`tests/q1_compat_tests.c` links `src/q1/q1_bsp.c` directly and verifies raised limits, worldspawn metadata parsing, liquid classification, `LIT2` `RGB9E5` decoding, synthetic `BSP2` + thin planar submodel `-1/+1` spread, valid & malformed `BSPX` lump handling, `±4351` / `±40000` RMQ coordinates, and `72 Hz` fixed-step accumulator determinism across simulated 60 / 144 / 240 Hz frame intervals.

### Live Arcane Dimensions 1.80 (`E:\Games\Quake\ad`) & retail `id1` probes

1. **Arcane Dimensions 1.80 dedicated server (`fntech2.ded.exe`, Win64)**:
   - `start`: Protocol `999` (`flags 0x2a`), `587/8192` edicts, `257` models, `211` sounds, `1` signon chunk — `0` QuakeC errors.
   - `ad_sepulcher` (`197,573` faces): Protocol `999` (`flags 0x2a`), `3727/18574` edicts, `1358` models, `372` sounds, `2` signon chunks — `0` QuakeC errors.
   - `ad_tears` (`194,802` faces, `±4351` bounds): Protocol `999` (`flags 0x2a`), `3466/8956` edicts, `1042` models, `441` sounds, `1` signon chunk — `0` QuakeC errors.
2. **Arcane Dimensions 1.80 client OpenGL (Intel Iris Xe) & Vulkan (NVIDIA RTX 4060)** (`+set vid_fullscreen 0 +set vid_geometry 1280x720`):
   - Visually inspected engine `screenshotpng` captures of `start`, `ad_sepulcher`, and `ad_tears` on both OpenGL and Vulkan: `moonrise_` 6-face skybox, purple/green/blue EXP2 fog, warm colored `.lit` + `2x` overbright, crisp pixel-art texels, alpha-tested hanging vines and floating `"TEARS OF THE FALSE GOD"` carved inline-bmodel letters (zero magenta bmodels, crisp cutout edges), translucent `water_alpha 0.5` pool showing tiled basin floor, glowing cyan waterfall, and AD battle-axe/shotgun viewmodels + HUD.
   - Verified live mid-level **Vulkan (RTX 4060) → OpenGL (Iris Xe) → Vulkan (RTX 4060)** renderer switching on `ad_tears` (`+r_renderer opengl +vid_restart force` then `+r_renderer vulkan +vid_restart force`), capturing clean screenshots on every transition with `ExitCode = 0`.
3. **Retail `id1` feature matrix & Win32 x86 verification**:
   - Verified live `gl_overbright 1` vs `gl_overbright 0` brightness toggle, opt-in `r_dither 1` + `r_scale 2` retro rendering on both OpenGL and Vulkan, and `playdemo demo1` playback on Vulkan (`ExitCode = 0`).
   - Verified Win32 x86 `fntech2.exe` launching retail `id1` `start` cleanly (`ExitCode = 0`).
4. **Non-regression (`fntech2.ded.exe`)**:
   - `q2` (Win32 x86, retail `E:\Games\q2Clean\baseq2\gamex86.dll`, `base1`): `PASS`.
   - `q2-test` (Win32 x86, retail Oct 1997 `E:\Games\Q2TEST\gamex86.dll`, `demo1`): `PASS`.
   - `q2re` (Win64 x64, retail Steam `rerelease\baseq2\game_x64.dll`, `Q2Game.kpf`, `base1`): `PASS`.

## Observed unrelated issues

- On Arcane Dimensions `ad_sepulcher`, `sound/swampling/pain3.wav` and `sound/swampling/spit4.wav` logged `Couldn't load ...: Unsupported sample rate` in fnTech2's shared WAV loader (`src/client/sound/mem.c`).
- On Intel Iris Xe OpenGL, `Texture u_shadowmap_cmp not found` was logged once during dynamic resolution-scale shader reload.
