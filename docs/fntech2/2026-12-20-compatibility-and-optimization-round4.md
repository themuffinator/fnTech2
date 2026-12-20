# Compatibility gap resolutions, renderer fixes, and performance optimizations (Round 4)

On 20 December 2026 fnTech2 completed a fourth cross-subsystem compatibility and
optimization round resolving critical networking, protocol, HTTP, demo, classic
savegame, server-world re-entrancy, bot navigation, asset codec, audio/cinematic,
Win32 cursor/IME/display, RmlUi threading, profile-aware HUD layout, Quake/Hexen
II/HexenWorld VM/BSP/skin/VFS, and OpenGL/Vulkan/portal/stack-budget defects.
The
[machine-readable record](2026-12-20-compatibility-and-optimization-round4.json)
records the exact builds, unit tests, and live probe outcomes. No open profile
gate changes status in [COMPATIBILITY.md](COMPATIBILITY.md).

## Compatibility and correctness fixes

- **Networking, protocol, HTTP, demo, savegames, server world, and bot nav**:
  - **Client message parsing & bounds hardening** (`src/client/parse.c`,
    `src/client/entities.c`, `src/client/main.c`, `src/client/demo.c`):
    validated `playerstate->gunindex < cl.csr.max_models` in
    `apply_playerstate()`, validated `frame.clientNum` via
    `VALIDATE_CLIENTNUM(&cl.csr, frame.clientNum)` in `CL_ParseFrame()`, checked
    `err != Q2P_ERR_SUCCESS` (raising `ERR_DROP`) in both
    `CL_ParseServerMessage()` and `CL_SeekDemoMessage()`, added missing
    `Q2P_SVC_SETTING` handling in `CL_SeekDemoMessage()`, guarded
    `cl.frame.clientNum >= 0` in `CL_DeltaFrame()`, `check_player_lerp()`, and
    `get_player_entity()` so `-1` never reads/clobbers worldspawn entity `0`,
    clamped `viewheight_lerp` to `[0, 100]` in `CL_CalcViewValues()`, bounds-
    checked `gunindex` and `cl.csr.models + gunidx` in `CL_WeaponModel_m()`,
    and snapped `cl.prev_viewheight`/`cl.current_viewheight` on demo seek in
    `CL_DemoSeekTarget()`.
  - **`NETCHAN_NEW` fragmented reliable delivery** (`inc/common/net/chan.h`,
    `src/common/net/chan.c`): tracked `bool fragment_reliable` on `netchan_t`
    so every fragment of a split reliable packet carries the reliable sequence
    bit and clears `reliable_ack_pending` cleanly on final fragment completion.
  - **Relay socket routing isolation** (`src/common/net/net.c`): split relay
    inbound buffering into per-`netsrc_t` `relay_queues[2]` (`NET_PumpRelayPackets`)
    so default client/server channels (`0=NS_CLIENT`, `1=NS_SERVER`) route to
    their matching local socket without `NS_SERVER` stealing `NS_CLIENT`
    packets, normalizing default channels back to `net_from.port = 0` and
    sending on `(uint32_t)(sock ^ 1)` when `to->port == 0`.
  - **HTTP download error cleanup** (`src/client/http.c`): closed `dl->file`,
    removed partial `.tmp` output, and cleared `dl->path`/`dl->queue` on
    `start_download()` failure; cleared `download_current`, `download_percent`,
    and `download_position` in `HTTP_CleanupDownloads()` and `HTTP_SetServer()`.
  - **Reentrant `SV_AreaEdicts`** (`src/server/world.c`): replaced nine file-
    scope static globals with a stack-local `sv_area_query_t` passed to
    `SV_AreaEdicts_r(node, &q)`, eliminating re-entrancy corruption when game
    callbacks trigger nested area queries.
  - **Classic retail `.sv2` multi-slot `CS_STATUSBAR` preservation & save stack
    budget** (`src/server/save_classic.c`, `src/server/save.c`,
    `src/server/commands.c`): preserved the full contiguous 24-slot (`5..28`)
    `CS_STATUSBAR` layout string during `SV_ClassicSave_WriteLevelHeader()` and
    `SV_ClassicSave_ParseLevelHeader()` (fixing truncated classic HUDs after
    reload), reduced `copy_file()` stack buffer in `src/server/save.c` from
    64 KiB to 8 KiB, fixed `status d` (`dump_downloads`) local `size` shadowing
    UB, and appended a missing `\n` to `gamemap` in `SV_Map_f`.
  - **Bot jump-pad / `trigger_push` velocity** (`src/bot/nav_graph.cpp`):
    changed `trigger_push` launch velocity synthesis from `speed * 0.5f` to
    `std::clamp(speed * 10.0f, 100.0f, 3000.0f)` matching Quake II `trigger_push`
    physics.
- **Asset codecs, audio, cinematics, and Win32 platform**:
  - **BSPX `FACENORMALS` 32-bit overflow hardening** (`src/common/bsp.c`):
    replaced multiplying overflow-prone size checks with division bounds checks
    in `BSP_ParseFaceNormalsHeader_()` and `BSP_ParseFaceNormals()`.
  - **UFO:AI BSP/RLE bounds & leak safety** (`src/ufoai/common/bsp.cpp`):
    validated header length and every `HEADER_LUMPS` range in `CM_AddMapTile()`
    (freeing `buf` before `Com_Error`), bounds-checked `planenum`/`texinfo` in
    `CMod_LoadNodes()` and `CMod_LoadBrushSides()`, added `srcEnd`/`dstCap`
    bounds checking to `CMod_DeCompressRouting()`, deferred `Mem_Alloc(sizeof(Routing))`
    and freed `tempMap` before `Com_Error` in `CMod_LoadRouting()`, and checked
    NUL termination and inline model index bounds in `CMod_LoadEntityString()`.
  - **SoF `.ghb` vertex-frame allocation cap** (`src/common/sof_ghoul.c`):
    capped total baked vertex-frame allocation at 128 MiB per model before
    `Z_Malloc`, rejecting malformed `.ghb` files with `Q_ERR_INVALID_FORMAT`.
  - **WAV 24-bit read, FFmpeg `sz_seek`, OGG pause/status, and cinematic row
    stride** (`src/client/sound/mem.c`, `src/client/sound/ogg.c`,
    `src/client/cin.c`): fixed 1-byte heap OOB read in 24-bit WAV truncation,
    handled `AVSEEK_SIZE` / `AVSEEK_FORCE` / signed offset bounds in `sz_seek()`,
    included `ogg_open_job_active` in `OGG_IsPlaying()` so async track opens are
    not cancelled prematurely, routed `OGG_Pause_f()` through `OGG_SetPaused()`
    to avoid stuck muted fades, and allocated video output frames with
    `av_frame_get_buffer(out, 1)` for tightly packed `width * 4` RGBA rows.
  - **Win32 cursor, display cache, and ANSI `WM_CHAR`** (`src/windows/client.c`):
    released `ClipCursor(NULL)` and restored system cursor visibility in
    `Win_FatalShutdown()` and `Win_Shutdown()`, invalidated cached display
    enumeration on exclusive display reset / `ChangeDisplaySettingsExA` /
    `WM_POWERBROADCAST` resume, and converted `CP_ACP` ANSI/DBCS `WM_CHAR`
    bytes (`0x80..0xFF`) via `MultiByteToWideChar` before UTF-16 decoding.
- **RmlUi threading, profile-aware HUD layouts, and classic menus**:
  - **Thread-safe RmlUi async VFS prefetch** (`src/client/ui_rmlui/rml_bridge.h`,
    `rml_runtime.hpp`, `rml_bridge.cpp`, `rml_host.c`, `rml_interfaces.cpp`):
    added `load_vfs_file_async` / `free_vfs_file_async` backed by thread-safe
    `FS_LoadFileMallocParallel()` + `free()` so worker-thread prefetches never
    touch main-thread `Z_TagMalloc` or `fs_open_files`.
  - **Settings catalog & profile-aware `CL_GetLayoutFlags()`**
    (`src/client/ui_rmlui/rml_settings_catalog.cpp`, `inc/client/client.h`,
    `src/client/main.c`, `src/client/keys.c`, `src/client/cgame_classic.c`,
    `src/client/comp_mp.c`, `src/client/ui_rmlui/rml_host.c`): cleared spurious
    `snd_restart = true` on `r_colorPipeline`, and added `CL_GetLayoutFlags()`
    mapping SiN to `SIN_STAT_LAYOUTS` (9) and Heretic II / Anachronox to `0` so
    unrelated stat slots (such as SiN shotgun shells or Heretic II mana) never
    hide the HUD or swallow `ESC`.
  - **Classic menu leaks, registration epoch, and monotonic countdown**
    (`src/client/ui/menu.c`, `src/client/ui/ui.c`): freed prior `itemnames` in
    `ImageSpinControl_Init()`, invalidated `Menu_DrawStartServerPreview()` pic
    cache via `CL_RefRegistrationEpoch()`, and switched
    `UI_DrawClassicDisplayConfirm()` to `Sys_Microseconds() / 1000ULL` matching
    `Presets_Frame()`.
- **Quake, QuakeWorld, Hexen II, and HexenWorld**:
  - **HexenWorld native builtins #5 & #48** (`src/q1/hw_pr_cmds.c`): implemented
    `HW_PF_lightstylestatic()` (routing via `HW_SV_WriteDest(Q1_MSG_ALL)` +
    `HW_SVC_LIGHTSTYLE`, eliminating NULL deref on `q1_svs.clients`) and
    `HW_PF_particle()` (routing `HW_SVC_PARTICLE` via `HW_SV_WriteDest(QW_MSG_MULTICAST)`
    + `HW_SV_Multicast(..., QW_MULTICAST_PVS)`, eliminating `ERR_FATAL` on
    uninitialized `q1_sv.datagram`).
  - **Q1 BSP unvised & `visofs == -1` visibility fallback** (`src/q1/q1_bsp.c`):
    kept `bsp->vis == NULL` when `raw_vis_len == 0` so `BSP_ClusterVis()` fills
    all-`0xff`, and appended a `rowsize`-byte all-`0xff` fallback row for vised
    maps so leaves with `visofs == -1` or out-of-range offsets decompress to
    all-visible instead of aliasing cluster `0`'s PVS.
  - **Hexen II T4A4/T7G1 skin preservation** (`src/q1/q1_model.c`): skipped Q1
    fullbright glowmap extraction/diffuse masking on `H2_MF_SPECIAL_TRANS`
    (T4A4) and `H2_MF_TRANSPARENT` (T7G1) skins where bytes `>= 224` encode
    translucent palette/alpha nibbles rather than opaque Q1 fullbrights.
  - **Player skin MD5/LMP VFS probe cache** (`src/q1/q1_cl_main.c`): added a
    32-entry LRU cache (`q1_md5_skin_probe_t`) keyed by `(model_name, skin_index,
    FS_GetGeneration(), r_q1_md5)` so `Q1_CL_ApplyPlayerSkins()` performs zero
    `FS_FileExistsEx()` calls on steady-state frames.
- **OpenGL, Vulkan, PBR, portals, and renderer stack budgets**:
  - **Vulkan volumetric LRU usage, UI shutdown order, OOM heap fallback, PBR
    ext-table reset, and menu-blur descriptor preservation**
    (`src/rend_vk/vk_volumetrics.c`, `src/rend_vk/vk_ui.c`,
    `src/rend_vk/vk_alloc.c`, `src/rend_vk/vk_pbr.c`,
    `src/rend_vk/vk_postprocess.c`): added `VK_IMAGE_USAGE_TRANSFER_DST_BIT` to
    Tier 1 volumetric raymarch LRU images (fixing `VUID-vkCmdClearColorImage-image-00002`),
    flushed `VK_UI_FlushUploadBatch()` before `vkDeviceWaitIdle` and cleared
    `vk_img_miss_cache` in `VK_UI_Shutdown()`, added
    `VK_Alloc_FindFallbackMemoryType()` excluding `DEVICE_LOCAL` and the
    exhausted heap during Step 3 VRAM OOM fallback, reset `vk_pbr.ext_mats_gen`
    on PBR disable/re-enable transitions, and stopped
    `VK_PostProcess_DestroyExternalDescriptors()` from destroying live
    `menu_blur_*` descriptors mid-frame.
  - **OpenGL GPU lightmap latch, cached sampler binding, and volumetric state
    restoration** (`src/refresh/surf.c`, `src/refresh/volumetrics.c`): added a
    `build_attempted` latch to `gl_gpu_lm_state_t` to stop per-frame rebuild
    retries on unsupported/overflowed maps, routed `GL_UpdateLightmapFilter()`
    through `GL_BindSampler(TMU_LIGHTMAP, ...)`, restored
    `gls.currentbuffer[GLB_UBO]` in `GL_Vol_EnsureUbo()`, and restored
    `glr.framebuffer_bound ? FBO_SCENE : 0` on incomplete FBO in
    `GL_Volumetrics_RenderRaymarch()`.
  - **Liquid stack reductions & perspective-correct camera portal FOV**
    (`src/renderer/liquids.c`, `src/renderer/portals.c`): moved ~40 KiB of
    `R_Liquids_BuildLavaHazeMap()` scratch arrays to file-static storage and
    16 KiB `vhash_head[4096]` in `R_Liquids_SubdividePoly()` to heap storage,
    and fixed `R_PORTAL_KIND_CAMERA` vertical FOV derivation to
    `2 * atan(tan(fov_x / 2) * (h / w))`.

## Verification

- **Clean Windows x64 (`RelWithDebInfo`, MSVC 19.50.35724)** (`meson/build/win64-dev`):
  `0` warnings/errors, **45 / 45** C/C++ Meson unit tests passed.
- **Clean Windows x86 (`RelWithDebInfo`, MSVC 19.44.35222)** (`meson/build/win32-dev`):
  `0` warnings/errors, **45 / 45** C/C++ Meson unit tests passed.
- **Python verification suite**: `pytest tests/ -q` — **188 / 188** passed.
- **New Round 4 regression unit tests** (all passing on both Win64 and Win32):
  - `tests/q2_classic_compat_tests.c`: multi-slot `CS_STATUSBAR` (>200 bytes)
    round-trip through `SV_ClassicSave_WriteLevelHeader()` /
    `SV_ClassicSave_ParseLevelHeader()` without corrupting `CS_AIRACCEL_OLD`.
  - `tests/hw_compat_tests.c`: post-load `HW_PF_lightstylestatic` (#5) and
    `HW_PF_particle` (#48) with `q1_svs.clients == NULL` and uninitialized
    `q1_sv.datagram`, verifying exact `HW_SVC_LIGHTSTYLE` / `HW_SVC_PARTICLE`
    output.
  - `tests/q1_compat_tests.c`: `test_round8_bsp_vis_fallback()` verifying
    unvised BSP2 (`raw_vis_len == 0` → `bsp->vis == NULL`) and vised BSP2 with
    a `visofs == -1` leaf pointing to the appended `0xff` fallback row.
  - `tests/hexen2_compat_tests.c`: `H2_MF_SPECIAL_TRANS` (T4A4) and
    `H2_MF_TRANSPARENT` (T7G1) `RAPO` v50 skins containing bytes `>= 224`
    preserve diffuse RGB and omit `glow_rgba`.
  - `tests/renderer_tests.c`: `R_PORTAL_KIND_CAMERA` with omitted `fov_y` on
    `1280×720` produces perspective-correct `58.7155°` (`fov_x = 90°`).
- **Live windowed `1280×720` client & Win32 dedicated-server probes** (isolated
  `.tmp/compat_opt_round4/` homes, `+set vid_fullscreen 0`, Vulkan on
  `Intel(R) Iris(R) Xe Graphics`):
  - Win64 Vulkan: `q2re` (`q2dm1`, `r_pbr 1 -> 0 -> 1`, `r_volumetrics 1` Tier 1
    raymarch LRU + `r_volumetrics 2` Tier 2 froxels), `q1` (`start`), and `qw`
    (`start`) — all exit code `0`, `0` Vulkan errors, visually verified via
    captured PNGs.
  - Win32 Vulkan: `q2` (`base1` SP `deathmatch 0` live `save r4test` -> `load r4test`
    with intact classic HUD), `heretic2` (`ssdocks` with `gamex86.dll` and full
    Corvus HUD), `tfol` (`bar1` with `kmq2gamex86.dll`), and `paintball2`
    (`castle1` with `gamex86.dll` + `dp_botlib.dll`) — all exit code `0`, `0`
    Vulkan errors, visually verified via captured PNGs.
  - Win32 dedicated servers (`fntech2.ded.exe`): `q2` (`base1`), `q2-test`
    (`demo1`), `heretic2` (`ssdocks`), `tfol` (`bar1`), and `paintball2`
    (`castle1`) — all spawned cleanly, reported `status`, and exited `0`.
  - OpenGL note: the OpenGL probe (`q1` on `start`) confirmed this Windows host
    session still exposes only Microsoft software `GL_RENDERER: GDI Generic`
    (OpenGL 1.1 without GLSL/multitexturing); OpenGL shader/UBO/FBO fixes are
    verified by clean Win64/Win32 compilation, unit tests, and source review,
    while hardware OpenGL live captures remain deferred to an interactive
    hardware-GL desktop session.
