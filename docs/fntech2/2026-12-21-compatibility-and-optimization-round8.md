# Compatibility Gap Resolutions, Hardening, and Optimizations (Round 8)

- **Date**: 2026-12-21
- **Base commit**: `2012b55f` (`2012b55ff3ea4c924ecd2df73f5cdb0b535aac3d`)
- **Platform / Architectures**: Windows 11 (`x64` MSVC `19.50.35724` + `x86` MSVC `19.44.35222`, `RelWithDebInfo`)
- **Evidence levels**: Build, Unit, Live (`15 / 15` windowed client & Win32 dedicated-server probes, `11` visually verified `1280x720` PNG captures; Linux Wayland/POSIX paths verified by Source inspection)
- **Gate status changes**: None (hardening, ABI/protocol/renderer bug fixes, and stack/memory optimizations across existing profiles)

## Summary of Changes

### 1. Core Engine, Filesystem, Jobs, Networking, Bot & Server Hardening
- **Filesystem (`src/common/files.c`)**:
  - Fixed `get_seek_offset()` to honor negative `SEEK_END` offsets (`offset < -file->length` now returns `Q_ERR(EINVAL)` instead of miscomputing offsets).
  - Fixed `open_from_pack()` `fail2:` cleanup to close `fp` only when `IS_UNIQUE(file)` (preventing closing shared pack `FILE *` streams).
  - Hardened `FS_LoadFileMallocParallelEx()` to enforce `fs_hard_links` / `fs_soft_links` and check `get_fp_info()` so directories on POSIX skip cleanly rather than failing with `EFBIG`.
  - Refactored `add_game_dir_ex()` to format into a local `dirpath[MAX_OSPATH]` buffer before mutating `fs_gamedir`, preserving the primary game directory when mounting KMQuake2 `basegame*` fallback search paths.
- **Jobs, Net, BSP, Cmd & Field (`src/common/jobs.c`, `src/common/net/net.c`, `src/common/bsp.c`, `src/common/cmd.c`, `src/common/field.c`)**:
  - Fixed a `Jobs_Shutdown()` deadlock race when dependent job list `B` waits on active list `A`: workers now stay alive while `!shutting_down || active_lists > 0` and broadcast `work_cond` when `shutting_down && active_lists == 0`.
  - Dropped oversize `pkt_len > MAX_PACKETLEN` packets in `NET_PumpRelayPackets()`.
  - Replaced fatal `Q_assert` in `src/common/bsp.c` lump loading with overflow-checked `uint64_t` cumulative allocation validation returning `Q_ERR_INVALID_FORMAT`.
  - Guarded `Cmd_ArgsRange()` against `to < from` (`src/common/cmd.c`) and preserved NUL termination in `IF_CharEvent()` overstrike mode (`src/common/field.c`).
- **Bot Nav Spatial Grid (`src/bot/nav_mesh.hpp`, `src/bot/nav_mesh.cpp`, `src/bot/nav_graph.cpp`)**:
  - Changed `PolySpatialGrid::Build()` to return `bool`, validate finite/non-inverted polygon bounds, dynamically scale `cellSize_` when map spans exceed `255 * cellSize`, and enforce a 64-bit `16 Mi` entry cap to prevent 32-bit prefix-sum overflow or unbounded allocations on adversarial nav files.
- **Server, Saves & World (`src/server/server.h`, `send.c`, `user.c`, `game.c`, `save.c`, `save_kmq2.c`, `world.c`, `bot_bridge.c`)**:
  - Raised `MAX_SOUND_PACKET` from `15` to `24` and guarded `write_reliables_old()` against `msg_write.cursize >= client->netchan.maxpacketlen`.
  - Guarded `SV_UpdateUserinfo()` with `client->state > cs_zombie` and fixed `PF_LocalSound()` to bounds-check against `svs.maxclients`.
  - Exported `SV_InvalidateConfigstringIndex()` and cleared stale `sv.configstrings[]` before restoring enhanced savegames, invalidating the configstring hash index on both classic and enhanced level loads.
  - Rejected embedded `\0` bytes in ZIP central-directory entry names in `src/server/save_kmq2.c` and returned `false` cleanly (freeing owned buffers) instead of silently dropping entry `#63` when `KMQ2_SAVZ_MAX_ENTRIES` (`64`) is exceeded.
  - Eliminated the 8 KiB stack `touch[MAX_EDICTS_OLD]` array (and 1024-edict truncation) in `SV_PointContents()` by streaming via a `BoxEdictsFilter_t` callback, and eliminated the 8 KiB `visrow_t` stack buffer in `src/server/bot_bridge.c::bridge_in_vis()` by checking `CM_AreasConnected()` first and calling `BSP_ClusterInVis()`.
- **Native Game Module Proxies (`game3_proxy.c`, `q2test_proxy.c`, `kmq2_proxy.c`, `kingpin_proxy.c`, `sin_proxy.c`)**:
  - Removed redundant `game_edict->owner` writebacks in `sync_single_edict_server_to_game()` across `game3_proxy`, `kmq2_proxy`, and `sin_proxy`.
  - Clamped `game3_num_edicts_val()` in `game3_proxy.c` and unlinked/cleared stale `server_edicts[]` slots when `num_edicts` shrinks.
  - Added longjmp-safe temp-save file/directory tracking and cleanup in `wrap_error()` / `wrap_Shutdown()` across `game3_proxy` and `q2test_proxy`.
  - Hardened `translate_edict_from_game()` pointer alignment and bounds checks in `q2test_proxy` and `kingpin_proxy`.
  - Restored areaportal occlusion (`true`) in `kingpin_proxy` `wrap_inPVS`/`wrap_inPHS` and clamped `wrap_BoxEdicts` `maxcount` to `game_export.max_edicts`.
  - Fixed `sin_proxy.c::wrap_fulltrace()` to replace coarse baked-mesh AABB hits with the winning world/SOLID_BSP geometry trace before triangle refinement so corner misses return world/open-air instead of phantom `damage_multiplier == 0.0f` hits.

### 2. Client UI, Demos, Q1/Hexen II/QW/HW, Audio & Licensee Fixes
- **Classic UI Server & Demo Browsers (`src/client/ui/ui.h`, `ui.c`, `servers.c`, `demos.c`)**:
  - Fixed deterministic heap use-after-free in `servers.c` (`UI_StatusEvent`, `UI_ErrorEvent`, `PingSelected`) by deferring `FreeSlot(old_slot)` until after `RebuildFilteredList()`.
  - Added `menuFrameWork_t::char_event` dispatch in `UI_CharEvent()` with activation-character suppression so shifted characters (`:`, `_`, international layouts) type cleanly in server direct-connect / filter and demo filter boxes, and sanitized `m_servers.direct_addr` before `Cbuf_AddText`.
  - Cached unfiltered demo entries in `m_demos.all_items` so `/` filtering operates instantaneously in memory without calling `S_StopAllSounds()` or rescanning disk / rehashing MD4, while recomputing `total_bytes` over matching entries and keeping `.democache` complete.
- **Kingpin Demos (`src/client/demo.c`)**:
  - Implemented Kingpin Protocol 31/32 support in `resume_record()` (via `KP_WriteConfigstring` with post-precache `KP_CS_MODELSKINS` trailing byte parity) and `CL_GetDemoInfo()` so Kingpin `.dm2` demos report Map and POV accurately.
- **Quake / Hexen II / QuakeWorld / HexenWorld (`q1_pr_cmds.c`, `q1_sv_main.c`, `q1_cl_parse.c`, `hw_sv.c`, `qw_sv.c`, `hw_cl.c`)**:
  - Emitted Hexen II's 17-byte `Q1_SVC_SPAWNSTATIC` (16-bit modelindex + scale/drawflags/abslight) in `Q1_PF_makestatic`, guarded FitzQuake `!= Q1_PROTOCOL_NETQUAKE` checks in `Q1_PF_ambientsound` and `Q1_SV_WriteSoundToMsg` against Hexen II protocols, preserved Hexen II static entity `drawflags`/`abslight`/`scale`/`H2_DRF_TRANSLUCENT` in `Q1_CL_ParseServerMessage`, and added `else` resets for `viewheight`, `idealpitch`, `punchangle`, and `mvelocity` in Hexen II `Q1_CL_ParseClientdata`.
  - Raised `HW_MAX_SIGNON_BUFFERS` and `QW_MAX_SIGNON_BUFFERS` from `16` to `64` and made signon overflow fail safely (warn once, skip excess writes) instead of crashing or wiping buffer `[15]`.
  - Finalized `HW_SVC_DOWNLOAD` in `hw_cl.c` by renaming `.tmp` to the target path via `FS_RenameFile()` on completion and cleaning up partial `.tmp` files on error.
- **Audio, SoF, Anachronox, SKM & Client (`ogg.c`, `mem.c`, `sof_game.c`, `anox_local.h`, `anox_game.c`, `anox_model.c`, `skm.c`, `skm.h`, `view.c`, `precache.c`)**:
  - Scaled `want` by `ogg.sof_left.rate / S_GetSampleRate()` in `ogg_update_custom_stream()` so 22 kHz -> 44.1/48 kHz SoF `.adp` streams never drop tail samples during resampling.
  - Added WAV chunk minimum-length checks (`fmt >= 16`, `cue >= 28`, `LIST >= 24`) and 0-sample OGG rejection in `src/client/sound/mem.c`.
  - Cleared per-frame `e.s.event = EV_NONE` in `SoF_PrepFrame()`.
  - Tracked `last_cmd_angles` in Anachronox (`Anox_ClientThink` / `Anox_ClientBegin`) with `PMF_TELEPORT_BIT` toggling, zeroed unused `out->skins` slots in `Anox_ParseMDA()`, and moved the 16 KiB `strip_v[4096]` scratch buffer off the stack in `Anox_LoadMD2Baked()`.
  - Removed premature `break` in `SKM_ApplySkinBuffer()` (`src/common/skm.c`) so all duplicate-shader submeshes receive `.skin` overrides.
  - Removed the early `r_numdlights < MAX_DLIGHTS` loop cutoff in `src/client/view.c` so `V_ReserveDlightSlot()` can evict lower-priority lights for closer RLIT lights, and replaced the 13 KiB `fields[13][1024]` stack buffer in `src/client/precache.c` with in-place splitting on a single `CS_MAX_STRING_LENGTH` buffer.

### 3. Renderer, Platform & Launcher Fixes
- **Vulkan & OpenGL (`vk_volumetrics.c`, `vk_ui.c`, `pbr.c`, `gl.h`, `mesh.c`, `texture.c`, `mesh3d.c`)**:
  - Required full `image && view && framebuffer` validity in `VK_Volumetrics_NeedsSafeResourceUpdate()` and switched `active_lru_slot` with generation bump on Tier-1 raymarch LRU hits in `VK_Volumetrics_PrepareFrame()`.
  - Synchronized GPU idle (`VK_Debug_RecordWaitIdle(true); vkDeviceWaitIdle(...)`) before unregistering `vk_ui.raw_image` on resize.
  - Preserved authored PBR metadata (`clear_mat_meta = false`) across runtime `r_pbr` mode transitions in `src/refresh/pbr.c` while still clearing on full resource shutdown.
  - Moved OpenGL envmap cache into `gl_static` with `texnum`/`registration_sequence` validation (`src/refresh/gl.h`, `mesh.c`), clamped POT picmip dimensions to `>= 1` in `GL_Upload32()` (`texture.c`), and invalidated `gl_m3d` VBO/EBO cache and restored active VAO in `GL_R_Mesh3D_Compile` / `GL_R_Mesh3D_Release` (`mesh3d.c`).
- **Shared Renderer (`ktx2.c`, `model_subdiv.c`, `render_graph.c`, `frame_snapshot.c`, `light_cookies.c`, `gltf_loader.c`)**:
  - Fixed KTX2 BC5 software decode to write `B = 0` (`ktx2.c:570`), matching DDS BC5 normal-Z reconstruction.
  - Propagated worker allocation failure in `src/renderer/model_subdiv.c` via `mf_job.failed` so OOM cleanly frees and returns `false`.
  - Made `R_RG_Compile()` idempotent across re-compiles, emitted WAW barriers for consecutive write passes, and tracked `slot_state[]` per physical alias slot (`render_graph.c`).
  - Invalidated cached `R_LightPoint` entries on each `R_RenderQueue_CaptureAndSubmit()` frame capture (`frame_snapshot.c`).
  - Added a per-map negative cache for missing/corrupt custom cookie & IES paths in `light_cookies.c`.
  - Replaced the ~28 KiB stack arrays in `R_Gltf_EvaluatePose()` with a `<= 32` joint stack fast-path + heap fallback, removed duplicate material-key parsing, and required `out_model->num_joints > 0` before marking primitives `has_skinning = true` (`gltf_loader.c`).
- **Platform & Launcher (`src/unix/video/wayland.c`, `src/windows/client.h`, `src/windows/client.c`, `src/launcher/launcher_catalog.cpp`, `src/launcher/launcher_servers.cpp`)**:
  - Fixed Wayland `handle_data_source_send()` to call `mime_type_priority(mime_type) >= 0` instead of non-existent `find_mime_type()` (Source-verified).
  - Moved Win32 `WM_CHAR` `dbcs_lead` state to `win.mouse.dbcs_lead`, cleared it on `Win_Activate()` focus transitions, and processed pending DBCS trail bytes (including `0x40..0x7E` in Shift-JIS/Big5/GBK) before the `< 0x80` ASCII branch.
  - Prevented `ExtractSafeZipToModDir()` from stripping single top-level game-asset directories (`maps/`, `textures/`, `models/`, etc.), rejected Windows reserved device names (`con`, `nul`, `prn`, `aux`, `com1..9`, `lpt1..9`) in `SanitizeModFolderName()`, and updated `QueryQuake2Server()` to iterate all `getaddrinfo()` addresses within a bounded total timeout budget.

## Build, Unit Test & Live Probe Verification

| Check | Result | Details |
| --- | --- | --- |
| Win64 `RelWithDebInfo` (`meson/build/win64-dev`) | **PASS (0 warnings)** | MSVC `19.50.35724`, all targets (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, 46 tests) |
| Win32 `RelWithDebInfo` (`meson/build/win32-dev`) | **PASS (0 warnings)** | MSVC `19.44.35222`, all targets (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, 46 tests) |
| Win64 Meson unit tests | **45 / 45 non-RmlUi PASS** | All 8 suites with new Round 8 regression tests PASS (`rmlui_core_tests` failed at line 1788 due to unrelated concurrent WIP in `src/client/ui_rmlui/*`) |
| Win32 Meson unit tests | **45 / 45 non-RmlUi PASS** | All 8 suites with new Round 8 regression tests PASS (`rmlui_core_tests` same unrelated concurrent WIP failure) |
| Python test suite (`python -m pytest tests/ -q`) | **188 / 190 PASS** | 2 `hud_subtitle_line` assertions in `tests/openal_source_tests.py` failed due to unrelated concurrent WIP in `src/client/ui_rmlui/assets/hud.rml` |
| Live windowed client & Win32 ded probes | **15 / 15 PASS (`rc=0`)** | `11` visually verified `1280x720` PNG captures on `NVIDIA GeForce RTX 4060 Laptop GPU` (Hardware OpenGL + Vulkan across `q2re`, `q1`, `qw`, `q2`, `heretic2`, `tfol`, `paintball2`) + 5 Win32 dedicated servers (`q2`, `q2-test`, `heretic2`, `tfol`, `paintball2`) |
