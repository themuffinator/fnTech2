# Compatibility gap resolutions, renderer fixes, and performance optimizations

On 19 December 2026 fnTech2 completed a cross-subsystem round resolving
compatibility defects across Quake II Rerelease (`q2re`), Blendo KMQuake2
(`tfol` / `gravitybone`), QuakeWorld (`qw`), HexenWorld (`hw`), UFO: Alien
Invasion (`ufoai`), Paintball 2 (`paintball2`), and Soldier of Fortune (`sof`),
alongside OpenGL and Vulkan correctness fixes and CPU/GPU/VFS/VM/UI
optimizations. The [machine-readable record](2026-12-19-compatibility-and-optimization-round.json)
records the commands, targets, builds, and verification outcomes. No open
profile gate changes status in [COMPATIBILITY.md](COMPATIBILITY.md).

## Compatibility fixes

- **Q2RE (`q2re`), Blendo (`tfol`/`gravitybone`), and shared cgame/server**:
  - Added re-entrant UTF-8-safe scoped `basedir` working-directory helpers
    (`GameDll_PushBasedirCwd`, `GameDll_PopBasedirCwd`,
    `GameDll_RestoreBasedirCwdAll`) in `src/common/gamedll.c`, restored them on
    `Com_Error` / `PF_error` / `CG_Com_Error`, migrated `game3_proxy` onto the
    shared helpers, and wrapped Q2RE `game_x64.dll` and `cgame` lifecycle/frame
    callbacks so relative `maps/*.ent` and companion file opens resolve cleanly
    when `fntech2` is launched from outside `basedir`.
  - Tracked client `usercmd_t.lightlevel` per client on the server
    (`client_t.last_lightlevel`) and wired `SV_GetClientLightLevel` across
    `game3_proxy`, `kmq2_proxy`, `sin_proxy`, `heretic2_proxy`, and
    `kingpin_proxy`.
  - Fixed `CM_ClipBoxToBrush` (`src/common/cmodel.c`) `surface2` copy-paste
    assignment (`leadside[1]` instead of `leadside[0]`) and guarded KEX alias
    frame interpolation in `src/client/entities.c` against beams, flares,
    custom lights, and inline brush models.
  - Fixed `CG_SCR_DrawChar` scale handling (`R_DrawStretchChar`), unsigned byte
    indexing in `CG_MeasureKFontWidth` / `SCR_DrawKStringStretch`, UTF-8
    transliteration fallback in `CG_SCR_MeasureFontString` /
    `CG_SCR_DrawFontString`, per-line `UI_CENTER`/`UI_RIGHT` KFont alignment,
    `maxlen` newline accounting in multi-line draw helpers, `CG_CL_GetTextInput`
    via `Con_GetChatInput` with duplicate-draw suppression, and bounds checks
    in `CG_CL_GetWarnAmmoCount`.
  - Scoped `SCR_RegisterMedia`, `scr_crosshair_changed`, and `CGC_TouchPics`
    for `Com_GameIsBlendo()` so Blendo titles (`tfol` / `gravitybone`) no
    longer emit missing generic Quake II HUD image warnings (`pics/num_*`,
    `pics/inventory`, `pics/field_3`, `pics/damage_indicator`).
- **QuakeWorld (`qw`) and HexenWorld (`hw`)**:
  - Set profile-aware `cl_maxfps` defaults (`77` for `qw`, `72` for `hw`, `62`
    elsewhere), added decoupled `cl_physfps` (`77`) with exact fractional
    remainder cadence in `QW_CL_SendCmd` and `HW_CL_SendCmd`, and implemented
    high-refresh entity and player snapshot interpolation (`cl_nolerp`,
    128-unit teleport snap, `LerpAngle`, bounded `pushlatency`).
  - Added FTE/MVD `svc_serverdata` extension header parsing (`FTEX`, `FTE2`,
    `MVD1`) via `QW_ParseServerDataProtocol`, wired `Cmd_ExecTrigger` and
    `LOC_LoadLocationsForMap` in `qw_cl.c`, synced `q1_cl.inwater` for
    `cl_smartjump`, fixed `Q1_PlayerVis_BeginFrame` `spec_track` off-by-one for
    both `qw` and `hw`, forwarded demo speed/pause/seek/rewind/step commands to
    `qw` and `hw`, added dynamic profile default ports (`27500` QW, `26950` HW)
    in `q1_menu.c`, and wired QuakeWorld binary master queries (`c\n\0` to port
    `27000`) and response parsing (`QW_SList_ParseMasterReply`) in `q1_slist.c`.
- **UFO: Alien Invasion (`ufoai`), Paintball 2 (`paintball2`), and Soldier of
  Fortune (`sof`)**:
  - Removed double `viddef.rx`/`viddef.ry` scaling in `R_Transform` and added
    interpolated `alias.frames[].translate` offsets in `draw_alias_mesh_m3d`
    (`src/ufoai/client/renderer/r_fntech2.cpp`), and hoisted `autoScale` /
    `autoCenter` storage out of inner block scope in `ui_node_model.cpp`.
  - Parsed Paintball 2 `CS_SKY` `fog`/`fogd` tokens into `V_FogParamsChanged`,
    loaded `pics/char_colors.tga` into `SCR_PB2_ColorLookup`, preserved inline
    `136 <code_byte>` / `133` color spans through Paintball 2 HUD/chat
    sanitization and rendering, and added `Aspect_VisibleStringLengthEx` for
    profile-gated Paintball 2 visible-length calculations.
  - Normalized SoF OpenGL cubemap face sizes (`src/refresh/sky.c`), cached
    per-directory `.tga`/`.m32` fallback listings once per `SoF_BakeGHB`
    (`src/common/sof_ghoul.c`), and added symmetric SoF `.ifl` first-frame
    world texture resolution on OpenGL (`src/refresh/images.c`) and Vulkan
    (`src/rend_vk/vk_ui.c`).

## Renderer fixes and engine optimizations

- **OpenGL**:
  - Fixed `GL_TryDrawInstancedAliasRun` O(K²) tail re-rendering (bool return +
    `out_next`) and same-frame `SSBO_INSTANCE_DATA` offset-0 collisions between
    alias runs and instanced particles via per-frame aligned bump allocation
    (`GL_AllocInstanceSsbo` + `qglBindBufferRange`).
  - Removed synchronous `qglGetIntegerv`/`qglIsEnabled` pipeline stalls from
    `GL_Setup3D` (`RDF_NOWORLDMODEL` tracked viewport/scissor state) and
    `GL_R_UI_PushLayer` (`glr.framebuffer_bound`).
  - Converted OpenGL volumetrics UBO to `GL_RingUploadUniform`, `GL_R_Mesh3D`
    immediate buffers to per-frame append cursors, and reflection+main
    `GL_DrawEnhancedFX` uploads to safe same-frame orphaning.
- **Vulkan**:
  - Replaced O(N²) per-entity full-entity scans in `VK_World_LightPointInternal`
    and `VK_World_GroundPoint` with a lazily populated per-frame bmodel index
    cache and cached per-frame relight lightstyle weights.
  - Removed 10 hot-path `FS_RefreshDirtyDirIndices()` calls from non-VFS draw
    and descriptor lookup routines in `src/rend_vk/vk_ui.c`.
  - Added `R_Material_CopyExtTableIfChanged` to skip per-frame 12.3 KB PBR
    table copies in `vk_pbr.c`, guarded liquid IBL retries with
    `!vk_pbr.ibl_upload_failed`, moved `VK_Shadow_UpdateDlights` staging buffer
    to `static`, early-exited `VK_Entity_CoalesceGpuBmodelBatches` when `<= 1`
    bmodel instance exists, cached `vk_entity.showtris_any` per frame, and
    hoisted loop-invariant shadow/material/filter queries in `vk_world.c`.
- **Shared systems, VMs, RmlUi, VFS, and launcher**:
  - Cached relight spotlight cookie handles per registration epoch, replaced
    per-frame 16 KB retro colormap hashing with an O(1) load-time hash
    (`Q1_Colormap_Hash`), eliminated Q1/Hexen II BSP map-load VFS probe storms
    (`FS_HasAnyFileWithExt` + `FS_QueryStemExts`), and refreshed dirty dir
    indices once in `BSP_LoadMaterials`.
  - Eliminated uncached per-frame `Cvar_FindVar`/`Cvar_VariableInteger` lookups
    across Q1/QW/H2, classic Q2, SoF HUD, screen, OpenGL, and Vulkan paths.
  - Pre-resolved QuakeC/HexenC VM builtin dispatch tables per progs load,
    optimized `Q1_PF_Find`, CSQC string equality, and `Q1_SV_FindTouchedLeafs`.
  - Split RmlUi console notify fade-out opacity updates from 8-span text
    rebuilds, trimmed `RenderHud` per-frame `std::string` allocations, and
    throttled Blendo title-screen `RefreshCareerControls` polling.
  - Replaced O(N²) pak directory deduplication in `FS_ListFiles`
    (`FS_SEARCH_DIRSONLY`) with a last-dir fast path + open-addressed hash
    table, avoided redundant hashing in `HashMap_Remove`, tightened
    `SV_LinkEdict` cluster dedup, and pre-filtered archive map entries with a
    zero-allocation `maps/*.bsp` check in `src/launcher/launcher_catalog.cpp`.

## Verification

- **Windows x64 (`meson/build/win64-dev`, RelWithDebInfo, MSVC 19.50)**:
  Clean build (`fntech2.exe`, `fntech2.ded.exe`, `fntech2-launcher.exe`, all
  tests), `44 / 44` Meson tests `PASS` (including new FTE/MVD serverdata, QW
  master reply, and Paintball 2 visible-length unit tests).
- **Windows x86 (`meson/build/win32-dev`, RelWithDebInfo, MSVC 19.44)**:
  Clean build, `44 / 44` Meson tests `PASS`.
- **Python test suite**: `187 / 187` `pytest tests/ -q` `PASS`.
- **Live windowed (`1280×720`, `vid_fullscreen 0`) OpenGL & Vulkan probes**:
  - `q2re` (Win64, retail `game_x64.dll`, `q2dm1`): OpenGL (`r_gl_instancing 1`
    vs `0` paused parity: `MAE = 0.0000`, `max_diff = 0`, `0` GL errors) and
    Vulkan (`0` VUIDs/errors).
  - `paintball2` (Win32, official `pball/gamex86.dll`, `castle1`): OpenGL and
    Vulkan (`public 0`), verified colored `char_colors.tga` HUD/MOTD rendering
    and zero GL/VK errors.
  - `tfol` (Win32, retail `kmq2gamex86.dll`, `newgame` → `bar1`): OpenGL and
    Vulkan, verified zero missing generic Quake II HUD image warnings and zero
    GL/VK errors.
  - `qw` (Win64, `start`): OpenGL and Vulkan, confirmed `cl_maxfps = 77` and
    `cl_physfps = 77` defaults with zero GL/VK errors.
  - `q2` (Win32, retail `3.20` `base1`): OpenGL (`r_gl_instancing 1`) and
    Vulkan non-regression check with zero GL/VK errors.

## Scope and limitations

Live verification covered bounded windowed startup, HUD/rendering parity, and
cvar checks on Windows x64 and x86. Full campaign playthroughs, live networked
peer tests against external QW/HW/PB2 servers, Linux/macOS CI re-runs, and
live retail `ufoai`/`sof` visual captures remain outside this record's scope
and keep all open gates at their existing status.
