# Compatibility gap resolutions, renderer fixes, and performance optimizations (Round 3)

On 19 December 2026 fnTech2 completed a third cross-subsystem compatibility and
optimization round resolving critical native-proxy ABI/pmove/trace/save defects,
Quake/QuakeWorld/Hexen II/HexenWorld VM/protocol/physics bugs, core engine
concurrency/VFS/antilag/CompMP/Unix/launcher issues, and OpenGL/Vulkan
correctness bugs, alongside targeted GPU/CPU/stack/memory optimizations across
OpenGL, Vulkan, ray tracing, nav A*, sidecar VFS, audio, RmlUi, and the
launcher. The
[machine-readable record](2026-12-19-compatibility-and-optimization-round3.json)
records the exact builds, unit tests, and live probe outcomes. No open profile
gate changes status in [COMPATIBILITY.md](COMPATIBILITY.md).

## Compatibility and correctness fixes

- **Native proxies & built-in game runtimes**:
  - **KMQuake2 / Blendo & Heretic II pmove ABI**
    (`src/server/kmq2_proxy/kmq2_pmove.c`, `src/server/heretic2_proxy/heretic2_pmove.c`,
    `src/server/heretic2_proxy/heretic2_proxy.c`): replaced KEX engine
    `PM_SPECTATOR`/`PM_DEAD`/`PM_GIB`/`PM_FREEZE` comparisons with classic
    `G3PM_*` constants (`G3PM_SPECTATOR=1`, `G3PM_DEAD=2`, `G3PM_GIB=3`,
    `G3PM_FREEZE=4`), converted Heretic II `pm_type`, `pm_flags`, and 8 ms
    `pm_time` at the proxy boundary, removed the 256-entity cap in
    `h2_pf_BoxEdicts`, and cleared staged ops on `h2_pf_error`.
  - **Heretic II shim temp-file lifecycle** (`src/common/h2_shim_host.c`):
    added double-close-safe `h2_cleanup_temp_files(bool force_close)` called
    from `H2_ShadowCvar_Shutdown()` and reclaimed free slots in
    `h2_shim_fs_fopen_file`.
  - **SiN movement, baked-model hit detection, and proxy safety**
    (`src/server/sin_proxy/sin_pmove.c`, `src/server/sin_proxy/sin_proxy.c`,
    `src/common/sin_model.c`): moved `sin_pm_check_special_movement` and
    `pm->onladder` ahead of movement so ladders and waterjumps work on the
    active tick; hardened `wrap_fulltrace` to clip against worldspawn and
    `SV_AreaEdicts` `SOLID_BSP` movers/doors before checking baked actors,
    added local ray-AABB early reject and single-pass `sin_fulltrace_verts`
    unpacking (freed on shutdown), cleared staged ops on `wrap_error`, clamped
    `num_edicts` and cleared trailing `inuse`, guarded `svs.client_pool` in
    `wrap_ClientChooseSlot`, replaced O(T×V) vertex dedup in
    `sin_parse_sbm_groups` (and `H2_BakeFM` in `src/common/heretic2_assets.c`)
    with open-addressed hash tables, and fixed a `.sam` leak on short files.
  - **KMQuake2 / Q2Test / Kingpin proxy hardening**
    (`src/server/kmq2_proxy/kmq2_proxy.c`, `src/server/q2test_proxy/q2test_proxy.c`,
    `src/server/kingpin_proxy/kingpin_proxy.c`, `src/client/kingpin_client.c`):
    cleared staged ops / `active_think_edict` / `in_read_level` / `kp_in_init`
    in `wrap_error`, clamped `num_edicts` and guarded `svs.client_pool`,
    delegated `kp_cwd_*` to UTF-8-safe `GameDll_PushBasedirCwd`/`Pop`/`RestoreAll`,
    gated `wrap_skinindex` trailing byte on `cl->state == cs_spawned`, bumped
    `KP_SV_WriteFrameToClient` headroom to 160 bytes with `false` on truncation,
    and translated `kps->pm_type` in `kp_mirror_ps_to_cl`.
  - **Soldier of Fortune, Daikatana, Anachronox, and UFO:AI**
    (`src/sof/sof_game.c`, `src/daikatana/dk_local.h`, `dk_weapons.c`,
    `dk_game.c`, `dk_entities.c`, `src/anachronox/anox_rpg.c`,
    `src/ufoai/client/renderer/r_fntech2.cpp`): serialized/deserialized SoF
    `max_health`, `clip[]`, `reserve[]`, and `item_counts[]` with legacy save
    fallback; split Daikatana `pers_loaded` vs `level_loaded` so level-entry
    autosaves spawn at `info_player_start` with carried stats, restored view
    weapon model via `DK_SetWeaponViewModel`, and fixed `DK_TriggerTeleportTouch`
    `delta_angles`; persisted Anachronox party `p0..2_atk`/`p0..2_def`;
    iterated all `mod->alias.num_meshes` in UFO:AI alias/particle draws and
    backed up procedural `R_LoadImageData`/`R_UploadTexture` RGBA for GL↔VK
    reloads without duplicating disk textures.
- **Quake, QuakeWorld, Hexen II, and HexenWorld**:
  - **Lossless float save & reflection serialization** (`src/q1/q1_progs.c`,
    `src/q1/q1_pr_cmds.c`): upgraded `Q1_PR_UglyValueString` and
    `Q1_PF_getentityfieldstring` from `%g` to `%.9g` so high-bit `EV_FLOAT`
    bitmasks (`>= IT_INVULNERABILITY`/`IT_QUAD`) round-trip losslessly, and
    cached `pr_checkextension` in `Q1_PF_vectoangles`.
  - **Hexen II & HexenWorld** (`src/q1/h2_pr_cmds.c`, `src/q1/q1_save.c`,
    `src/q1/q1_cl_parse.c`, `src/q1/q1_world.c`, `src/q1/h2_effects.c`,
    `src/q1/hw_cl.c`, `src/q1/hw_sv.c`): converted degree arguments to radians
    in `H2_PF_cos`/`H2_PF_sin`, preserved `spawn_parms`/`serverflags` across
    Hexen II hub revisits, pushed back unread opcode in
    `H2_CL_ParseReferenceEntities`, stopped `H2_SVC_UPDATECLASS` slot 0 from
    overwriting other MP players' `H2_STAT_PLAYERCLASS`, fixed Portal of
    Praevus pentacle `hull[4]` threshold (`<= 16.1f`), cached `chase_active`,
    updated `hw_cl.oldparsecount` during `.qwd` playback, validated delta frame
    ring sequence/aliasing, dropped overflowed HW datagrams, and routed
    delta-tracked `HW_SVC_UPDATESTAT*`/`HW_SV_WriteInventory` over reliable
    delivery.
  - **QuakeWorld, CSQC, and 32-bit stack safety** (`src/q1/qw_sv.c`,
    `src/q1/qw_cl.c`, `src/q1/qw_pmove.c`, `src/q1/hw_pmove.c`,
    `src/q1/q1_csqc.c`, `src/q1/q1_sv_main.c`, `src/q1/q1_net.c`): added
    `sent_seq`/`valid` delta-ring validation in `qw_sv.c`, reset
    `qw_cl.validsequence` on demo record and `frame->invalid` on packet entity
    parse, initialized `trace.endpos` and unconditionally propagated
    `startsolid`/`allsolid` on fraction ties in `QW_PM_PlayerMove`, fixed CSQC
    zone-string leak / `IF_OPTIONAL` / tokenizer bounds / IEEE-754 `getstatf` /
    3-word `_V` bounds checks, and hoisted 4× 64 KB Q1 network/server stack
    buffers to `static` (-135 KB peak 32-bit stack).
- **Core engine, jobs, VFS, antilag, CompMP, Unix, and launcher**:
  - **Jobs & parallel ZIP VFS** (`src/common/jobs.c`, `src/common/files.c`):
    fixed `Jobs_Shutdown` inline-worker shutdown race (`shutting_down` barrier
    waiting for `active_lists == 0 && running_workers == 0 && inline_active == 0`
    while clearing cvar callbacks only on final shutdown); stored validated ZIP
    local-header `data_ofs` atomically in `entry->coherent_state` with acquire
    semantics and encryption bit rejection so parallel loads are data-race-free.
  - **Server antilag** (`inc/server/antilag.h`, `src/server/antilag.c`,
    `init.c`, `main.c`, `user.c`): added teleporter/respawn discontinuity snap
    (`> 256` units), preserved corpse hitboxes (`player_die`) and teleports in
    `SV_Antilag_Restore`, and reset history on map spawn, client drop, and
    client begin.
  - **CompMP, audio, input, HUD, Unix hunk, and launcher**
    (`inc/client/sound/sound.h`, `src/client/sound/main.c`, `inc/client/comp_mp.h`,
    `src/client/comp_mp.c`, `src/client/main.c`, `src/client/client.h`,
    `src/client/entities.c`, `src/client/input.c`, `src/client/effects.c`,
    `src/client/mumble_link.c`, `src/client/screen.c`, `src/client/console.c`,
    `src/client/heretic2_client.c`, `src/client/ui/servers.c`,
    `src/client/ui_rmlui/rml_host.c`, `rml_runtime.cpp`, `src/unix/hunk.c`,
    `src/launcher/launcher_servers.cpp`): added `S_RegisterPCM` so CompMP
    hitsounds/killsounds play as cached SFX instead of clobbering `S_RawSamples`
    music/cinematics; sanitized/quoted addresses and map names before
    `Cbuf_AddText`; preserved pre-zoom `cl.base_fov_x` for zoom sensitivity and
    coordinated `m_autosens`; clamped negative `cl.time` in HUD/lightstyles/CompMP;
    fixed RmlUi HUD ping calculation; validated POSIX Mumble shm size via
    `fstat` with retry throttle; handled `newsize == 0` in Unix `Hunk_End`;
    added `[ipv6]:port`, `std::call_once(WSAStartup)`, and POSIX `poll()` in
    `launcher_servers.cpp`; and added `IF_OPTIONAL` + epoch-keyed caches for
    Blendo/H2/DK fallback pics.
- **OpenGL & Vulkan correctness**:
  - **OpenGL** (`src/refresh/models.c`, `shader.c`, `main.c`, `texture.c`):
    stopped `MOD_EnsureMD2Loaded` from inflating `model->hunk.mapped` when
    `!gl_static.use_gpu_lerp` (preventing Unix `munmap` SIGSEGV) and included
    `md2_hunk` in residency/free accounting; bound optional dynamic-light
    samplers (`u_gi_grid`, `u_light_cookies`, shadowmaps) with
    `bind_texture_unit_opt` (eliminating Q1 liquid uniform error spam); unified
    `shader_canonicalize_key`; released PBR resources in `GL_R_Shutdown` before
    `GL_ShutdownImages` regardless of `total` (fixing soft `r_reload`); and
    reset `liquid_haze_dim`/`liquid_haze_gen` in `GL_ShutdownImages`.
  - **Vulkan** (`src/rend_vk/vk_main.c`, `vk_volumetrics.c`, `vk_rt.c`):
    ordered `VK_Volumetrics_RecordRaymarch` ahead of auto-exposure, transitioned
    fresh raymarch/froxel images out of `UNDEFINED` before early returns, gated
    `rt_compute_supported` on `max_bindless_sampled_images >= 2064` and
    `BLIT_SRC`, disabled non-linear RT under `R_CropActive()`, completed
    reverse-order `VK_R_Init` error teardown, and tracked
    `vk_rt.img_output_layout` separately from `images_layout_initialized`.

## Renderer, CPU, memory, and stack optimizations

- **OpenGL & Vulkan rendering** (`src/refresh/mesh.c`, `tess.c`, `main.c`,
  `texture.c`, `src/rend_vk/vk_rt_bvh.h`, `vk_rt_bvh.c`, `vk_rt.c`,
  `vk_world.c`, `vk_shadow.c`, `vk_entity.c`):
  - Consolidated double/triple `GL_LoadUniforms()` per opaque alias draw into 1
    upload; avoided inline-bmodel ground raytraces per enhanced smoke particle
    via `GL_LightPointEx(..., false)`; added bit-exact `i += j` skyline skips in
    `GL_AllocBlock` and `VK_World_AllocAtlasBlock` plus required-area pre-sum in
    `VK_World_BuildLightmapAtlas`; cached camera-monitor portal projection on
    `vk_world`; hoisted 64 KB `IMG_ResampleTexture` tables and ~66 KB of
    `vk_shadow.c` per-frame barrier/blit/task/sec-cmd arrays to `static`;
    rewrote `GL_MipStreamDownsampleToCeiling` to downsample directly into a
    quarter-sized buffer and shrink in-place (-75% peak RAM); moved `vk_entity.c`
    coalesce/sort/record scratch buffers to persistent grow-only pools on
    `vk_entity` (freed in `VK_Entity_ShutdownInternal`) and hoisted
    `cand_indices[MAX_MODELS]` to `static`; persisted `vk_rt_bvh_t.scratch_prims`,
    added O(1) MRU material/texture caches, pre-allocated parity RT denoiser
    descriptor sets (eliminating per-frame 6-write `vkUpdateDescriptorSets`),
    cached per-slot RT set0/set1 bindings (invalidated on world/full rebuild),
    and bound only set 2 on A-Trous iterations `it > 0`.
- **Nav A*, sidecar VFS, audio, RmlUi, and launcher** (`src/server/nav.c`,
  `src/common/sidecar_pkg.c`, `src/client/sound/dma.c`, `al.c`,
  `src/client/ui_rmlui/*`, `src/launcher/launcher_app.*`):
  - Rewrote `src/server/nav.c` A* open set from an O(V²) linked list with O(V)
    per-query resets to a naturally aligned flat indexed binary min-heap with
    `uint32_t search_stamp` / `visited_stamp[]`, and replaced per-node `sqrtf`
    with squared distance in `Nav_ClosestNodeTo`.
  - Replaced O(N²) duplicate-key scanning in `FS_SidecarPkg_Mount` with a
    power-of-2 open-addressed lowercase FNV-1a hash table.
  - Hoisted `dma.c` `paintbuffer` and `sounds[MAX_EDICTS]` to `static` and
    reused `ch->cached_al_pos` / `ch->al_pos_cache_valid` epsilon checks in
    `AL_MergeLoopSounds`.
  - Added zero-allocation `con_fill_notify_lines` into `RetainedConsoleOsk`'s
    persistent `notify_scratch` vector and guarded RmlUi HUD `ping_ms` /
    `speed_ups` label formatting behind `last_hud_ping` / `last_hud_speed`.
  - Cached `AllGroups()`, eliminated O(L²) per-character string allocations in
    `WrapAnywhere`, and cached wrapped launch command lines in `App::EditState`.

## Verification

- **Builds & automated tests** (base commit `b6c6d6b0`):
  - Windows x64 `RelWithDebInfo` (`meson/build/win64-dev`, MSVC `19.50.35724`):
    `0` warnings/errors, **45 / 45** Meson tests passed (including new tests in
    `q1_compat_tests`, `hexen2_compat_tests`, `qw_compat_tests`,
    `kmq2_abi_tests`, `heretic2_compat_tests`, and `sin_compat_tests`).
  - Windows x86 `RelWithDebInfo` (`meson/build/win32-dev`, MSVC `19.44.35222`):
    `0` warnings/errors, **45 / 45** Meson tests passed.
  - Python test suite (`pytest tests/ -q`): **188 passed**, `0` failed.
- **Live windowed Vulkan & Win32 dedicated-server probes** (`1280×720`,
  `+set vid_fullscreen 0`, isolated `.tmp/compat_opt_round3*` homes):
  - Win64 `q2re` Vulkan (`q2dm1`): `r_volumetrics 1` (raymarch),
    `r_volumetrics 2` (froxels), and `r_lighting_mode rt_hybrid` (compute SAH
    BVH, `10074` world tris, `23052` dyn tris, `22` lights, `84` materials, `99`
    textures, `2` bounces, `3` denoise iters, `138.24 MiB` VRAM) — `rc=0`, `0`
    VK errors, 3 screenshots visually verified.
  - Win64 `q1` (`start`) and `qw` (`start`) Vulkan — `rc=0`, `0` VK errors,
    screenshots visually verified.
  - Win32 `q2` Vulkan (`base1` SP + `+save r3sp` / `+load r3sp` with retail
    `gamex86.dll`) — `rc=0`, `0` VK errors, pre/post-load screenshots verified.
  - Win32 `tfol` (`bar1`), `paintball2` (`castle1`), and `heretic2` (`ssdocks`,
    retail `gamex86.dll` at 56 FPS) Vulkan — `rc=0`, `0` VK errors, screenshots
    visually verified.
  - Win32 dedicated servers (`fntech2.ded.exe`): `q2` (`base1`), `paintball2`
    (`castle1`), `tfol` (`bar1`), `heretic2` (`ssdocks`, 93 buoys), and
    `q2-test` (`demo1`, October 1997 `gamex86.dll`) — all `rc=0`, clean init
    and shutdown.
  - **OpenGL host-session limitation noted honestly**: during the live probe
    run on this host, Windows WGL reported `No hardware OpenGL acceleration
    detected` and fell back to `GL_RENDERER: GDI Generic` (software OpenGL 1.1)
    due to desktop/session lock state; consequently, hardware OpenGL GLSL live
    probes (`q1` liquid uniform check and `q2re` `r_reload` PBR retention) were
    not runtime-verified on hardware OpenGL in this session and are recorded at
    `Build` + `Unit` level until re-probed on an active unlocked desktop.
