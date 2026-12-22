# Vanilla-to-Modern Experience Spectrum and RmlUi Modern UI Plan

> **Development status:** Active `0.1.0` implementation. **`UXLN-04`** (vanilla-to-modern experience presets & transactional settings engine), **`UXLN-05`** (MIT `RmlUi 6.3` + FreeType 2 runtime, `-Drmlui`, symmetric OpenGL/Vulkan `refexport_t` 2D geometry bridge, and zero-cost `ui_backend modern|classic` gate), **`UXLN-06`** (optimization budgets, prefetch, virtualization, and GPU SDF panels), and **`UXLN-11`** (shared 22-profile palette & `var(--ui-*)` tokenized theming across 5 visual families + `@media (theme: ...)`, compile-checked `fntech2_game_ui_spec_t` capability-gated game adaptations & 1–5 slot HUD schemas, `<template>` `shell.rml`, data-driven presets, `VirtualListController`, and modular C++ screen controllers) are implemented and verified ([2026-12-12 record](2026-12-12-rmlui-modern-ui.md), [2026-12-15 UXLN-06 record](2026-12-15-uxln06-rmlui-optimization-budgets.md), [2026-12-16 UXLN-11 record](2026-12-16-uxln11-game-adapted-themed-retained-ui.md)). **`ui_backend`** now defaults to `"modern"` (`ui_rmlui 1`, `con_retained 1`) on RmlUi-enabled builds while `ui_backend classic` remains permanently supported with zero overhead; remaining breadth items stay tracked in [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md).

## 1. Strategic goal: one id Tech 2 port for purists and modern players alike

fnTech2 aims to be the single, de facto modern source port across a broad,
growing catalog of id Tech 2 games — currently nineteen registered profiles
across seventeen titles: Quake (`q1`), Quake Rerelease (`q1re`), Hexen II
(`hexen2`), classic Quake II (`q2` + `xatrix`/`rogue`/`ctf`/*Zaero*/*Juggernaut*),
Quake II Demo (`q2-demo`), October 1997 `q2-test`, Quake II Rerelease (`q2re`),
commercial licensees (`sin`, `heretic2`, `kingpin`, `daikatana`, `sof`,
`anachronox`), and standalone indie/community titles (`gravitybone`, `tfol`,
`aqtion`, `dday`, `paintball2`, `ufoai`).

Being everything to everyone from an id Tech 2 perspective requires appealing
genuinely to **the full spectrum of players — from strict 1996–1998 purists to
modern high-refresh remaster enthusiasts — without forcing one aesthetic or
workflow on everyone**:

| Player cohort | Core expectations | How fnTech2 caters to them |
| --- | --- | --- |
| **Vanilla / Purist & Retro Hardware** | Authentic 1996–2001 look, feel, and low overhead; classic menus (`fntech2.menu` / Q1 `gfx/*.lmp` / Hexen II gothic menus) and classic HUD; unfiltered or crisp pixel-art textures; classic lighting without bloom/DOF/shadowmaps; optional 1997 Software, 3dfx Voodoo2, PSX, N64, or CRT hardware looks. | One-click **Vanilla / Purist**, **Retro CRT**, **Software (1997)**, **3dfx Voodoo2**, **PlayStation 1**, and **Nintendo 64** presets; `ui_backend classic` keeps RmlUi completely uninitialized (`0.00 ms` CPU, `0 B` GPU/RAM); classic menu/HUD/mod paths remain first-class forever. |
| **Constrained / Legacy / Portable** | Runs smoothly on older integrated GPUs, 32-bit x86 builds, low-RAM laptops, and battery-powered handhelds without requiring bleeding-edge extensions (`AGENTS.md` invariant 13). | **Low Power / Minimum** preset; dynamic pool growth; automatic OpenGL fallback when Vulkan is absent; opaque scrim fallback when offscreen blur/composition targets are disabled; optional `-Drmlui=disabled` build flag. |
| **Competitive / Speedrun** | Zero visual clutter, minimal input latency, high-refresh decoupled frame pacing (`CORE-02`), exact `72 Hz` Q1 / stock Q2 physics, raw input + CPI/power mouse acceleration, bright/clean HUD, multi-master filtered Server Browser, and `.dm2`/MVD/`.dem` demo scrubbing. | **Performance / Competitive** preset; zero UI animation overhead (`ui_reduced_motion 1`, opaque backing); virtualized high-speed server/demo browsers; competitive HUD/crosshair/netgraph/hitsound options; exact retail wire & demo parity. |
| **Balanced / Modern Default** | Plug-and-play polish matching modern PC and Steam Deck expectations: crisp HiDPI typography, responsive settings with search/descriptions/keep-or-revert safety, seamless KB/M ↔ SDL3 controller handoff with live button glyphs, modern shadows/audio/widescreen. | **Balanced** modern preset + opt-in-then-default **Modern RmlUi UI** (`ui_backend modern`, once all performance & parity gates close) with instant one-click rollback to `classic`. |
| **Enthusiast / Remastered & Mega-Map** | Maximum fidelity for `q2re`, *Call of the Machine*, Map-Center `QBSP`/`BSPX` jams, Quake 1 *Arcane Dimensions* / 2021 Remaster, and HD/MD5 packs: shadowmaps, clustered dynamic lights, MSAA/supersampling, HDR/LUT, EFX/HRTF audio, zero-authoring bots. | **Quality** and **Ultra / Remastered** presets; rich modern Campaign/Mod/Map/Save/Bot browsers with levelshots, save thumbnails, and live 3D player model preview; full 1440p/4K HiDPI crispness. |

Per [`AGENTS.md`](../../AGENTS.md) invariant 11, retail evidence remains authoritative for module ABIs, wire/demo/save formats, asset semantics, and gameplay timing — never as an obstacle to modern presentation — while vanilla-authentic presentation always remains an explicit, first-class, zero-regression option.

## 2. Clean-room provenance and licensing boundaries

fnTech2 is strictly **`GPL-2.0-or-later`** and engine-only (`AGENTS.md` invariant 8):

- **RmlUi 6.3+ (`mikke89/RmlUi`)**: distributed under the **MIT License**, fully compatible with `GPL-2.0-or-later`. Integrated as a pinned Meson wrap (`subprojects/rmlui.wrap` + `subprojects/packagefiles/rmlui/meson.build`) compiled as a lean static core library (`RMLUI_STATIC_LIB`, `RMLUI_NO_THIRDPARTY_CONTAINERS`) with zero external backend/plugin dependencies.
- **FreeType 2 (`freetype2`)**: dual-licensed under the **FreeType License (FTL)** and **GPL-2.0-or-later**, integrated via Meson wrap or system dependency for crisp physical-pixel glyph rasterization.
- **Bundled UI font & vector icon assets**: strictly engine-owned, zero retail assets. Any shipped fallback UI fonts must carry a `GPL-2.0-or-later`-compatible open font license (such as SIL OFL 1.1 or Bitstream Vera / DejaVu), and all UI chrome/icons/controller glyphs are authored clean-room as vector data or procedural shaders. Installed game levelshots, banners, KFonts, and `conchars` are read read-only from the player's own installation at runtime.
- **Architectural inspiration from [openQ4](https://github.com/themuffinator/openQ4)**: openQ4's RmlUi retained UI architecture, transactional settings service, performance preset ladder, controller/accessibility ergonomics, and four measured optimization rounds inform this design strictly as **architectural, UX, and performance inspiration**. Because openQ4 contains GPL-3.0 engine code and Quake 4 SDK-EULA game code, **no source code, patches, shaders, or assets from openQ4 are copied into fnTech2**. All fnTech2 implementation code, Meson wrappers, RML/RCSS templates, and optional MIT-licensed RmlUi core patches are authored cleanly for fnTech2 under `GPL-2.0-or-later` (or MIT for upstream-style RmlUi wrap diffs).

## 3. High-level architecture and boundaries

The RmlUi modern UI alternative mirrors fnTech2's existing clean C/C++ isolation pattern (established by `inc/server/bot_api.h` + `src/bot/`):

```mermaid
flowchart TD
    subgraph ClientC["Client Core (C11)"]
        UI["src/client/ui/ui.c\nUI Router & ui_backend Gate"]
        Classic["Classic UI Backend\nfntech2.menu / Q1 q1_menu.c\n(Zero-overhead fallback)"]
        Settings["Settings & Preset Engine\nPresets, Draft/Apply,\nKeep/Revert, Capability Gates"]
        Input["Input / Gamepad / Screen\ninput.c, keys.c, gamepad.c,\nscreen.c, wheel.c"]
    end

    subgraph ModernCPP["Modern UI Subsystem (C++17/20, -Drmlui)"]
        Facade["extern C Facade\ninc/client/ui_modern.h"]
        Runtime["RmlUi Runtime & Dirty Tracker\nZero-layout-at-rest,\nPrefetch & Virtual Lists"]
        ViewModels["Data Models & Screens\nTitle, Pause, Settings, Campaigns,\nMods, Servers, Demos, Saves, Bots"]
        Services["Engine Interfaces\nVFS FileInterface, FreeType/KFont\nFontEngine, SDL3 SystemInterface"]
    end

    subgraph RenderBoundary["Modular Renderer Boundary (refexport_t)"]
        GL["OpenGL Backend\nsrc/refresh/draw.c\nPersistent Rings + VBO/IBO"]
        VK["Vulkan Backend\nsrc/rend_vk/vk_ui.c\nSlab Suballocator + Merged Pass"]
    end

    Input --> UI
    Settings --> Classic
    Settings --> ViewModels
    UI -->|"ui_backend classic\nor per-screen fallback"| Classic
    UI -->|"ui_backend modern"| Facade
    Facade --> Runtime
    Runtime --> ViewModels
    Runtime --> Services
    Runtime -->|"CompileGeometry2D /\nRenderCompiledGeometry2D /\nUpdateImageSubRect / Layers"| GL
    Runtime -->|"CompileGeometry2D /\nRenderCompiledGeometry2D /\nUpdateImageSubRect / Layers"| VK
```

### Architectural invariants

1. **Single runtime switch with zero classic overhead**: `ui_backend` (`classic` | `modern`, with archived cvar persistence and `ui_rmlui` 0/1 compatibility alias) gates the entire RmlUi runtime. When `ui_backend` is `classic`, zero RmlUi contexts, documents, font atlases, worker jobs, or offscreen render targets are allocated or ticked.
2. **Build-time opt-out & zero server footprint**: Meson option `-Drmlui` (`auto` / `enabled` / `disabled`) controls whether `src/client/ui_rmlui/` is compiled into `fntech2`. `fntech2.ded` never links RmlUi or FreeType.
3. **Strict profile and module-ABI isolation**: RmlUi lives exclusively in the client presentation layer (`src/client/ui_rmlui/`) behind `inc/client/ui_modern.h`. It never touches `inc/shared/game.h`, `game3_proxy`, `q2test_proxy`, `kmq2_proxy`, `q1_progs`, or `q2proto` wire formats.
4. **Automatic per-screen graceful fallback**: If a modern screen document is missing, fails parse/validation, cannot allocate a render target, or runs under a mod with incompatible custom menus, that screen falls back cleanly to its classic equivalent (`fntech2.menu` or `q1_menu.c`) with one diagnostic warning while other screens remain usable.
5. **Mod and game-DLL overlay precedence**: Game-owned in-world/HUD layouts (`STAT_LAYOUTS` scoreboards, mission computers, Q2 mod team/class menus in `aqtion`/`dday`/`paintball2`, `q2re` `cgame` overlays, and `q1` `csprogs.dat` CSQC HUDs/menus) always retain authority and are never occluded or broken by RmlUi.
6. **Live GL ↔ VK switching and resize safety**: `CL_RestartRefresh` and `R_ModeChanged` cleanly release and rebuild all RmlUi compiled GPU geometry handles, glyph atlas textures, and bounded composition targets with `0` `TAG_UI` / `TAG_RENDERER` leaks and `0` Vulkan validation VUIDs.

## 4. Vanilla-to-Modern experience presets and transactional settings engine (`UXLN-04`)

Inspired by openQ4's `PerformancePreset` + `SettingsTransaction` + `SettingsEffectPlan` architecture, fnTech2 centralizes configuration presets and safe settings editing in client core so **both** the classic menu/console and the modern RmlUi UI share one authoritative engine:

### 4.1 The 14-tier preset ladder

Every preset is an immutable, unit-tested data table (`inc/client/presets.h`, `src/client/presets.c`) mapping explicit engine cvars — never touching user keybinds, display resolution/monitor choice, or render scale unless explicitly reset:

| Preset | Target player & hardware | Key visual, audio & UI traits |
| --- | --- | --- |
| **Vanilla / Purist** | Original 1996–1998 aesthetic purists | `ui_backend classic`; classic 4:3 HUD (`conchars` / `gfx.wad`); crisp `GL_NEAREST` or `GL_NEAREST_MIPMAP_LINEAR` texture filtering; `r_shadowmaps 0` & classic planar/off shadows; bloom, HDR, LUT, and DOF off; classic lightmaps (`2x` overbright on `q1`); optional palette dithering & classic waterwarp; optional non-EFX audio. |
| **Retro CRT** | Classic aesthetic with CRT display character | Vanilla / Purist visual baseline paired with fnTech2's built-in full-screen post-UI CRT emulation (`r_crt*`), optional nearest-neighbor integer render scaling, and subtle curvature/scanline defaults. |
| **Software (1997)** | Authentic 1997 `ref_soft` CPU software-renderer look at modern framerates | GPU-emulated 256-color quantization driven by the active game's palette LUT (`r_retro_software*`), ordered 4×4/2×2 Bayer dithering, aspect-preserving virtual pixel grid, monochrome lightmaps, nearest mipmaps, and square particles across OpenGL & Vulkan. |
| **Rendition Verité (1996)** | Authentic 1996 `vQuake` early hardware-accelerated aesthetic | Crisp 480p bilinear mipmaps, 16-bit RGB565 4×4 ordered dither without 3dfx analog DAC blur (`r_voodoo_filter 0.0`), and rich `1.05` contrast. |
| **Matrox Mystique (1996)** | Authentic 1996–1997 Matrox Mystique point-sampled + Gouraud aesthetic | Sharp `GL_NEAREST` point-sampled textures paired with smooth Gouraud lightmaps and crisp 480p 16-bit RGB565 (`r_voodoo_filter 0.0`, `r_voodoo_gamma 1.0`). |
| **PowerVR PCX2 (1997)** | Authentic 1997 PowerVR PCX2 tile-deferred aesthetic | Crisp 480p bilinear mipmaps, 2×2 RGB565 tile dither without analog blur (`r_voodoo_dither 2`, `r_voodoo_filter 0.0`), and clean `1.12` gamma. |
| **3dfx Voodoo2** | 1997–1998 `3dfxgl` / Glide accelerator aesthetic | 16-bit RGB565 quantization with SST-2 ordered dithering, symmetric 22-bit 4×1 horizontal video DAC post-filter (`r_voodoo*`), 3dfx RAMDAC gamma lift, virtual Voodoo2 pixel grid (`480p`/`600p`/`768p` SLI) with crisp HUD, and non-anisotropic bilinear textures. |
| **PlayStation 1** | 1999 *Quake II PSX* / HammerHead console aesthetic | Clip-space GTE vertex snapping (`240p`), `noperspective` affine UV interpolation blend (`r_psx*`), RGB555 15-bit Bayer dithering, nearest unmipmapped textures, and keyframe animation stepping (`r_lerpmodels 0`). |
| **Nintendo 64** | 1999 *Quake II N64* / Midway console aesthetic | 3-point barycentric texture filtering (`r_n64*`), RDP Magic Square RGB555 dithering, VI anti-alias blur, and N64 atmospheric tuning. |
| **Low Power / Minimum** | Older integrated GPUs, low-RAM laptops, handheld battery life | Shadows off; bloom/DOF/MSAA off; low-memory texture/atlas ceilings; `r_clustered_lights` auto-gated; reduced UI layer pool & opaque backing; automatic OpenGL fallback where Vulkan is unsupported. |
| **Performance / Competitive** | Q2PRO / AQ2 / PB2 / QuakeDoneQuick competitive & speedrun play | High-FPS decoupled pacing; bloom, DOF, fog, screen-shake, and weapon bob off; clean visibility; high-contrast crosshair & optional minimal/competitive HUD, speedometer, netgraph, and hitsounds; `ui_reduced_motion 1` and opaque menu backing for instant menu transitions. |
| **Balanced** *(Modern default)* | Broad modern desktops & Steam Deck | Native resolution; `8x` anisotropy; medium GPU-resident shadow maps with static-layer reuse (`PERF-06`); clustered dynamic lighting (`PERF-07`); `2x` MSAA; subtle bloom + tone mapping; OpenAL Soft spatial audio + EFX reverb; Hor+/Vert+ widescreen; modern RmlUi UI (once qualified). |
| **Quality** | Mid-to-high discrete GPUs (`1080p`–`1440p`) | High shadow maps (PCF/EVSM), `16x` anisotropy, `4x` MSAA, full post-processing, HRTF/EFX audio, full modern UI effects. |
| **Ultra / Remastered** | High-end discrete GPUs (`1440p`–`4K`) | Maximum supported shadow resolution & filtering (PCSS/EVSM), MD5/HD override admission, optical bokeh DOF, HDR/wide-gamut output where supported, optional supersampling (`gl_resolution_scale > 1.0`). |

Every one of the nineteen startup profiles (`q1`, `q1re`, `hexen2`, `q2`, `q2-demo`, `q2-test`, `q2re`, `sin`, `heretic2`, `kingpin`, `daikatana`, `sof`, `anachronox`, `gravitybone`, `tfol`, `aqtion`, `dday`, `paintball2`, `ufoai`) selects profile-authentic defaults for profile-specific nuances (such as Q1's `2x` overbright and crisp pixel-art default vs. `q2re`'s shadowmaps, MD5 models, and weapon wheel) while keeping every preset from **Vanilla** and era-authentic retro modes through **Ultra** selectable in every profile.

### 4.2 Transactional editing, capability gating, and hardware auto-detect

- **Draft → Validate → Apply → Keep/Revert**: Display-disruptive changes (renderer backend `opengl`/`vulkan`, GPU device, window mode, resolution, refresh rate, MSAA, HDR swapchain) stage into a draft transaction. Applying executes one coalesced restart/plan and opens a **15-second Keep-or-Revert confirmation modal** that automatically rolls back the prior working configuration if the user does not confirm.
- **Immediate live-apply rows**: Non-disruptive controls (audio volume, sensitivity, FOV, bloom/CRT/HUD toggles, UI scale, accessibility switches) apply immediately and read back live cvar truth.
- **Per-row preset reset marks**: Any row diverging from the active preset displays a clean reset indicator (`↩`) and flips the preset badge to **Custom**; clicking a row's mark restores that row's preset value, and resetting the preset restores the full ladder entry.
- **Dependent-row capability gating**: Rows with no effect under current state (e.g., shadow quality when shadows are off, EFX reverb under software DMA, controller rumble when gamepad is disabled, HDR calibration on SDR/OpenGL, supersampling beyond hardware limits) are automatically dimmed/disabled with focus skip and an explanatory tooltip.
- **Truthful hardware auto-detect**: Inspects the live initialized renderer snapshot (Vulkan physical device class and dedicated device-local heap size; OpenGL renderer/extension capabilities) without fabricated GPU model tables, conservatively capping auto-detection at **Balanced** (or **Low Power** on constrained/unknown/UMA adapters) and refusing to mutate settings if observation fails.

## 5. Dual OpenGL and Vulkan renderer bridge and font engine (`UXLN-05`)

### 5.1 Narrow `refexport_t` 2D geometry & composition additions

fnTech2's existing [`inc/renderer/renderer_backend.h`](../../inc/renderer/renderer_backend.h), [`src/refresh/draw.c`](../../src/refresh/draw.c), and [`src/rend_vk/vk_ui.c`](../../src/rend_vk/vk_ui.c) already provide scissor clipping (`R_SetClipRect`), dynamic image registration/updates (`R_RegisterRawImage`, `R_UpdateImageRGBA`), pitched dirty-rect Vulkan staging uploads (`VK_UI_UpdateImageRGBASubRectRows`), and the `PERF-05` merged postprocess+UI pass on Vulkan.

To power RmlUi cleanly across **both** OpenGL (including older/integrated GPUs) and Vulkan 1.0 with exact visual parity, add a compact, orthogonal 2D geometry & layer slice to `refexport_t`:

| `refexport_t` primitive | Purpose | OpenGL implementation (`src/refresh/draw.c`) | Vulkan implementation (`src/rend_vk/vk_ui.c`) |
| --- | --- | --- | --- |
| `CompileGeometry2D` / `RenderCompiledGeometry2D` / `ReleaseCompiledGeometry2D` | Retain static/reused RmlUi triangle meshes (`pos[2]`, `uv[2]`, premultiplied `rgba8`) on GPU with per-draw translation/2D transform, texture, blend mode, and scissor. | Static VBO/IBO (or sub-allocated ring/arena) + persistent coherent streaming fallback (`PERF-02`). | Device-local suballocated vertex/index buffers (`vk_alloc.c`) + existing per-frame UI ring for dynamic draws; deferred frame-fenced free on release. |
| `DrawGeometry2D` | Immediate batched indexed 2D meshes for transient/dynamic quads & text runs. | Batched into `tess` / persistent coherent 2D ring. | Appended directly to `vk_ui.c` per-frame mapped vertex/index ring. |
| `UpdateImageSubRect` | Dirty-rectangle RGBA8 texture upload for glyph atlases and cached icons without full-texture stalls. | `glTexSubImage2D` (respecting `GL_UNPACK_ROW_LENGTH` / pitched rows). | Exposes existing `VK_UI_UpdateImageRGBASubRectRows` staged through per-frame upload ring (zero `vkQueueWaitIdle`). |
| `UI_PushLayer` / `UI_PopLayer` / `UI_CompositeLayer` *(optional capability)* | Bounded premultiplied RGBA8 offscreen target pool for isolated subtree opacity fades, vector/rounded alpha masks, and optional modal backdrop soft-focus blur (reusing `PERF-03` uniform separable blur). | Lazy FBO pool sized to UI viewport/bounds; separate straight-alpha vs. premultiplied blend state; automatically disabled on legacy/low-VRAM GL (falls back to opaque scrim). | Lazy slab-allocated `VkImage` pool with `LOAD_OP_CLEAR(0,0,0,0)` and attachment Y-origin normalization matching GL; deferred destruction on resize or `CL_RestartRefresh`. |
| `UI_DrawRoundedRectSDF` *(or shader decorator)* | GPU-signed-distance rounded boxes, crisp borders, and linear/radial gradients at constant `O(1)` quad vertex cost at any resolution (720p to 4K+). | Lightweight 2D SDF fragment shader permutation in `src/refresh/shader.c`. | Matching embedded SPIR-V 2D SDF pipeline in `src/rend_vk/vk_ui.c`. |

### 5.2 Engine-native RmlUi interfaces

- **`FileInterface`**: Routes exclusively through fnTech2's VFS (`FS_LoadFile` + embedded engine UI pack), honoring active profile search paths and strict path containment (rejecting `..`, drive roots, and host filesystem escapes).
- **`SystemInterface`**: Bridges `Sys_Microseconds()` for monotonic clocks, `Com_Printf` / `Com_DPrintf` for structured diagnostics, SDL3 clipboard (`SDL_GetClipboardText` / `SDL_SetClipboardText`), and `src/common/loc.c` (`$loc_*` / `$qc_*`) localization hooks.
- **`FontEngineInterface`**:
  - **Primary crisp vector text (FreeType)**: Rasterizes glyphs directly at **physical output pixel size** (`logical_px * display_dpi_scale * text_scale`) into dynamically grown, dirty-rect-updated R8/RGBA8 glyph atlases with bounded LRU page eviction — ensuring razor-sharp typography at 720p, 1080p, 1440p, 4K, and `100%–200%` accessibility text scaling across Latin, Cyrillic, and extended UTF-8 scripts.
  - **Optional native bitmap font bridges**: Exposes installed `q2re` **KFont** and classic **`conchars` / Q1 WAD2** bitmap fonts as selectable font families so purist-hybrid headings and profile accents work seamlessly without extracting or redistributing retail assets.

## 6. Optimization architecture and hard performance budgets (`UXLN-06`)

Drawing directly from the four measured RmlUi optimization rounds documented in openQ4 (frame costs, navigation hitches, page loads, and 1440p/4K vertex explosions), fnTech2 designs every critical optimization **in from day one** rather than retrofitting them later:

### 6.1 Core optimization pillars

1. **Zero-Layout-at-Rest (Event-Driven Dirty Tracking)**:
   - Never invoke full `Context::Update()` style/layout passes unconditionally every frame when a menu is idle.
   - Partition runtime updates into:
     - **State-dirty updates**: triggered strictly when bound cvars, server-scan rows, demo/save lists, or user inputs actually change (dirty-checked against cached formatted values before calling `Rml::DataModelHandle::DirtyVariable`, avoiding per-frame string/heap churn).
     - **Presentation-only frames**: active opacity/transform transitions, smooth scrolling (scheduled via `Context::GetNextUpdateDelay()`), blinking text-input caret while editing, held scrollbar/slider drags, or live 3D model preview spin.
   - Paint-only opacity and transform animations update layer composite alpha or 2D push-constant transforms without dirtying DOM layout.
   - Result: **0.00 layout passes/frame** on every resting screen (Main, Pause, Settings, Server Browser, Demos, Load/Save).
2. **GPU-Retained Compiled Geometry & Coalesced Draw Batching**:
   - Every static panel, border, text block, and icon sheet compiles once through `CompileGeometry2D` and stays resident in GPU memory until resized or invalidated.
   - Consecutive primitives sharing `(texture, blend_mode, scissor)` coalesce into single indexed draw calls; isolated layer caching is reserved for real compound fades/masks rather than per-icon wrappers.
3. **Resolution-Independent `O(1)` GPU Styling (Eliminating 1440p/4K Vertex Explosions)**:
   - Avoid CPU per-pixel-row analytic coverage tessellation for panels, rounded corners, glows, and borders (which scales linearly with pixel height and can emit hundreds of thousands of vertices at 1440p/4K).
   - Instead, render panels, chamfers, borders, subtle glows, and progress fills via **GPU 2D SDF shaders** (4 vertices / 2 triangles per widget at 720p, 1440p, and 4K alike!) and render sharp icons/controller glyphs via **multi-density / MSDF icon atlases**.
4. **Zero-Hitch Navigation, Background Prefetch, and Virtualized Lists**:
   - **Lazy startup**: Never parse all menu documents at engine boot; only load the entry screen when a menu actually opens so players launching directly into `+map` or `+playdemo` pay zero UI parse time.
   - **Idle worker prefetch**: Once the visible screen rests idle (`~300 ms` with no navigation input), `Com_QueueAsyncWork` parses and validates the reachable next pages' RML/RCSS off the main thread (e.g., Title → Single Player / Settings / Multiplayer; Settings → Display / Audio / Controls / Gameplay), handing pre-parsed structures to the main thread when opened.
   - **Compact templated documents**: Keep every screen's RML/RCSS compact (`< 50–150 KiB`) via shared stylesheets and RmlUi data-binding templates rather than megabyte-scale unrolled static markup.
   - **DOM Row Virtualization**: Large dynamic tables — Server Browser (`1,000+` servers), Map/Mod Browser (`500+` maps), Demo Browser (`200+` demos), Save Browser — instantiate DOM nodes strictly for the visible viewport window (`~25–40` rows + small overscan buffer), keeping DOM node count and memory constant regardless of library size.
   - **Cached hardware enumeration**: Display Settings and Audio Settings read the renderer/SDL3's already-cached GPU adapter, monitor/mode, and audio-device snapshots instead of creating throwaway Vulkan instances or blocking OS probes on every page open.
   - **Staggered dirty-rect atlas uploads**: Off-thread glyph/thumbnail decodes upload strictly changed sub-rects (`UpdateImageSubRect`) and stagger across frames when needed to prevent Vulkan transfer stalls.
5. **Smooth Pointer & Input Continuity**:
   - The pointer stays visible as you move between menus. It changes to an I-beam over editable fields, the console prompt and selectable console output. Buttons, scrollbars, completion suggestions and the on-screen keyboard use the arrow.
   - The arrow inset and the ends of the I-beam use your theme’s accent color. High contrast gives both cursors a white fill and a thicker dark outline.
   - To check the pointer in a screenshot, run `ui_pointerTest <x> <y>` with coordinates in pixels from the upper-left corner. This previews the pointer without moving the mouse or changing focus. Move the mouse or run `ui_pointerTest off` to clear the preview.
6. **Built-In Instrumentation & Headless Benchmark**:
   - Expose `ui_perf_log` / `ui_profile` emitting structured JSON metrics aligned with `PERF-01`'s `FNTECH2_PERF_JSON` schema: CPU update/layout/render ms, `layout_passes`, `geometry_compiles`, `draw_calls`, `vertices`, `atlas_uploads`, `layer_targets`, and `page_open_ms`.
   - Ship a standalone headless C++ microbenchmark (`rmlui_bench`, built via Meson alongside unit tests) that profiles every screen across `1280×720`, `1920×1080`, `2560×1440`, and `3840×2160` in resting, animated, scrolling, and filter-typing scenarios.

### 6.2 Declared performance budgets

| Workload | Metric | Hard budget |
| --- | --- | --- |
| `ui_backend classic` (disabled) | RmlUi CPU / RAM / VRAM | **0.00 ms / 0 B / 0 B** |
| Resting modern menu (`1080p`–`4K`) | CPU p50 / layout passes / geometry compiles / draws | **`<= 0.25 ms`** / **`0.00`** / **`0`** / **`<= 120` draws** (`<= 200` on full tables) |
| Active navigation, smooth scroll, or live search (`1080p`–`1440p`) | CPU p50 / p95 | **`<= 1.0 ms` p50** / **`<= 2.0 ms` p95** |
| Page open / transition (warm prefetched / cold worst case) | Main-thread hitch | **`<= 8 ms` warm** / **`<= 16 ms` cold** |
| Optional modern HUD overlay in live play (`ui_hud_mode modern`) | CPU p50 / draws / `PERF-01` tail impact | **`<= 0.30 ms`** / **`<= 40` draws** / **0 regression on `PERF-01` budgets** |
| Resource lifecycle (`CL_RestartRefresh`, resize, `ui_backend` toggle) | Leaks / GL errors / Vulkan VUIDs | **`0` leaks**, **`0` GL errors**, **`0` VUIDs** |

## 7. Modern user experience, screens, input, accessibility, and theming (`UXLN-07`)

### 7.1 Screen map and functionality

| Surface | Modern functionality & user expectations | Engine data source |
| --- | --- | --- |
| **Title & In-Game Pause** | Prominent **Continue** (latest save thumbnail, map name, difficulty, elapsed/save timestamp) or **Resume**; live blurred/dimmed background scene (or solid scrim in opaque/reduced-motion mode); clean quit/restart confirmations. | `SV_GetSaveInfo`, active profile metadata, `R_RenderFrame` / backdrop target. |
| **Campaign, Chapters & Map Browser** | Visual episode/unit cards with levelshots, BSP map titles, difficulty selector cards, and searchable custom-map grid across `q2re`, `q2`, `q1`, and mods. | `src/common/mapdb.c`, BSP title scanner, `FS_ListFiles`. |
| **Mods & Content Switcher** | Browse installed mods/mission packs (`xatrix`, `rogue`, `ctf`, `ad`, `alkaline`, `copper`, `dopa`, `mg1`, custom mod folders) with one-click switching where the active profile supports live `game <mod>` switching (`Q1-05`, `Q2CL-02`) without VFS/GPU leaks. | `FS_BaseGame()`, `Com_ProbeGameProfileMarkers`, profile mod scanner. |
| **Save / Load Manager** | Virtualized save grid/list with savegame screenshot previews, auto/quicksave badges, date/time, difficulty, search/filter, overwrite & delete confirmation modals. | `src/server/save.c`, `save_classic.c`, `q1_save.c`. |
| **Settings Suite** | Tabbed 2-column responsive layout (**Presets**, **Display & Graphics**, **Audio**, **Controls**, **Gameplay & HUD**, **Accessibility**) with live search bar, setting tooltips/descriptions, preset reset arrows, dependent-row dimming, and 15 s Keep-or-Revert display guard. | `UXLN-04` Transactional Settings & Preset Engine. |
| **Multiplayer Server Browser** | Virtualized sortable table (`Name`, `Map`, `Players`, `Ping`, `Mod`, `Protocol`, lock/anticheat badges), instant text search, filter chips (`Non-Empty`, `Not Full`, `Favorites`, `Recent`, `LAN`, ping ceiling, gametype), slide-out server detail pane (player roster, rules, levelshot, honest `r1ch.net` anticheat notice), Direct Connect, and Favorites with Undo toast. | `src/client/ui/servers.c` / `Q2MP-01` / `Q1-07` multi-master engine. |
| **Create Server & Bots** | Gametype & map-pool picker with thumbnails, Recast/Detour bot count, skill curve, play-style, and auto-fill controls (`BOT-02`), match rules, LAN/dedicated toggles. | `inc/server/bot_api.h`, server cvar catalog. |
| **Player Setup** | Name, model/skin picker, team colors, rail trail style/color preview, paired with a live interactive 3D `RDF_NOWORLDMODEL` player/weapon model viewport supporting mouse/stick rotation. | `src/client/ui/playerconfig.c`, `playermodels.c`. |
| **Demo Browser & Playback Bar** | Searchable `.dm2`/MVD/`.dem` browser with protocol/map/size metadata, plus an unobtrusive hover-revealed playback HUD bar (play/pause, timeline scrubber, rewind, speed selector, MVD POV switcher). | `src/client/ui/demos.c`, `Q2MP-01`, `Q1-07`. |
| **Optional Modern HUD & Loading** | Independent toggle (`ui_hud_mode` = `classic` \| `modern` \| `minimal` \| `competitive`, defaulting to `classic` until qualified): widescreen-anchored health/armor/ammo bar, wrapped chat & killfeed, damage direction ring, objective markers, weapon bar/wheel integration, and clean loading screen with levelshot + progress bar. Never overrides game-DLL `STAT_LAYOUTS` or `q1` CSQC HUDs. | `src/client/screen.c`, `cgame.c`, `wheel.c`, `q1_sbar.c`. |

### 7.2 Responsive layouts, input polish, and accessibility

- **Aspect ratios & safe areas**: Every screen adapts cleanly across `4:3`, `16:10` (Steam Deck `1280×800`), `16:9`, `21:9` / `32:9` ultrawide, and narrow/portrait windows (`< 4:3`), honoring configurable safe-area insets and `common/aspect.h` contracts without clipped or overlapping widgets.
- **Seamless Mouse ↔ Keyboard ↔ Controller handoff (`INP-01`)**:
  - Single active visual highlight rule: moving the pointer highlights only the hovered element (never leaving a stale keyboard/controller focus ring competing on another row).
  - Switching to keyboard arrows or SDL3 D-pad/left stick activates crisp directional focus traversal with menu wrapping, per-list focus memory, automatic scroll-into-view, shoulder-button tab switching, and trigger list paging.
  - Persistent bottom **Contextual Action Prompt Bar** renders crisp device-matched vector glyphs (`KB/M`, `Xbox`, `DualSense`, `Switch`, `Steam Deck` — auto-detected from active input device or manually selectable) whose verbs update dynamically for the focused control (`Select`, `Toggle`, `Adjust`, `Reset`, `Apply`, `Back`).
- **Accessibility first-class**:
  - Independent **UI Scale** and **Text Size (`100%–200%`)** with verified reflow and ellipsis truncation (zero cut-off text against dropdown chevrons or table columns).
  - **Reduced Motion** (`ui_reduced_motion`): suppresses transitions, parallax, and ambient UI animations immediately.
  - **Reduced Flashing** (`ui_reduced_flashing`): disables high-frequency UI/HUD flashes.
  - **Opaque Menu Backing / High Contrast** (`ui_opaque_backing`, `ui_high_contrast`): replaces transparent/blurred scene backdrops with high-legibility solid scrims and strengthened focus outlines.
  - **Menu Tooltips** toggle and readable wrapped chat/subtitles.

### 7.3 Profile-coherent visual themes and game-specific adaptations (zero retail assets)

All modern UI styling is designed around a shared RmlUi 6.3 RCSS design-token layer (`var(--ui-*)`, including inside `decorator: sdf-panel(...)` and `@media (theme: ...)` accessibility blocks) composed cleanly with five visual family archetypes (`industrial`, `gothic`, `noir_cyber`, `tactical`, `arcade_indie`) and per-profile palettes shared with `src/common/game_icon.cpp` — built strictly from clean-room CSS/SDF geometry, procedural high-DPI emblems (`emblem://profile`), and the player's own installed levelshots/portraits (planned unification & game-adaptation track: `UXLN-11` in [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md)):

- **Industrial** (`q2`, `q2-demo`, `q2-test`, `q2re`, `kmq2`): gunmetal/slate surfaces, crisp low-radius/chamfered panels, warm Strogg amber (or profile-tuned Q2RE/Q2Test/KMQ2) accents, and wide-tracked technical headers.
- **Gothic / Dark Fantasy** (`q1`, `q1re`, `hexen2`, `hw`, `heretic2`): deep stone/obsidian surfaces, heavier gilded/bronze/emerald/crimson borders and subtle SDF glow, plus capability-driven adaptations such as Hexen II/HexenWorld class selection (`gfx/menu/netp*.lmp` portraits) and Q1 shirt/pants setup.
- **Noir / Cyber, Tactical & Arcade/Indie Profiles** (`sin`, `kingpin`, `daikatana`, `anachronox`, `sof`, `dday`, `aqtion`, `ufoai`, `qw`, `paintball2`, `gravitybone`, `tfol`): distinct per-profile palettes derived with WCAG contrast safety and capability-gated screens/settings/HUD schemas (`game_ui_spec_t`) while letting native mod/game UIs (AQ2 teamplay, D-Day Team/Class, PB2 `.txt` menus, UFO:AI `.ufo` screens) operate unmodified.
- **Mod/user theme override**: Players and mods can select themes via `ui_theme` or drop a lightweight `ui/theme_override.rcss` token override into their mod/homedir without breaking layout contracts or engine security.

### 7.4 Retained In-Game Console and On-Screen Keyboard

When `ui_backend modern` is active and `con_retained 1` (archived, default `1`), fnTech2 presents a clean-room retained RmlUi pull-down console (`src/client/ui_rmlui/assets/console.rml`) and dual-target on-screen keyboard (`src/client/ui_rmlui/assets/keyboard.rml`) in dedicated RmlUi contexts (`fntech2_console` and `fntech2_osk`) while preserving `0.00 ms` / `0 B` zero-cost classic isolation when `ui_backend classic` is active and clean automatic fallback to the classic character console when `con_retained 0` or document initialization fails:

- **Retained Console (`con_retained`, `con_completionPopup`, `con_scrollSmooth`, `con_scrollSmoothSpeed`, `con_scrollLines`, `con_noPrint`, `con_height`, `con_clock`)**:
  - Smooth slide animation (`Shift+Esc` console toggle, `Shift+~` reduced-height open), exponentially damped smooth scrollback, dynamic viewport word-wrapping, up to 4 colored runs per row (`COLOR_INDEX_*`, `^0`–`^9`, high-bit alt color, muted timestamps), hover-widening scrollbar with thumb dragging, scrolled-back line pill, download/loading status progress bar, and translucent color-parsed top-of-screen notify bands when closed (`con_noPrint 0`).
  - The completion card follows the word at the caret. Prefixes take priority. If none match, type at least two characters for substring and fuzzy search, or use `*` and `?` as wildcards. Numeric arguments use prefix matching. The card shows current values, marks the active choice with `*`, and labels choices from Settings where available. Private variables show `<redacted>` and never suggest their values.
  - `Tab` fills a unique match or extends the shared prefix. Continue with `Tab` or `Shift+Tab` to cycle in either direction. `Up` and `Down` move the highlight without editing. Use `Tab`, `Enter`, or a click to accept that choice. `Right Arrow` accepts the inline suggestion at the end of the line. Completing a directory opens its contents.
  - `Enter` runs an exact or cycled choice immediately. It can fill an unfinished command or named choice first. Empty arguments, typed numbers and free-form text stay as entered. `Ctrl+Enter` submits the line as written. `Esc` dismisses the card and `Ctrl+Space` reopens it.
  - Set `con_completionPopup 0` for classic Tab completion. The classic and dedicated prompts keep their printed match lists and cycle with `Tab` and `Shift+Tab`. Both console styles preserve surrounding commands and arguments when completing in the middle of a line.
  - The client and dedicated consoles mask private values as you type and omit the entire line from history, including any other commands on that line. The submitted line appears as `]<redacted>`. With auto-chat enabled, prefix private commands with `/` to run them. The console blocks private input from going to chat.
  - [openQ4 at `846507f84`](https://github.com/themuffinator/openQ4/tree/846507f844ec6df2b13b8b62cc8a5c8091fc2e57) served as a behavioral reference for completion. fnTech2 implements the edits independently in `inc/common/completion.h` and uses its own command, variable and file generators.
  - The console uses the same arrow and I-beam as the menus. Select text across wrapped lines, extend the selection with `Shift+click`, or drag text to the prompt to insert it. The prompt supports `Ctrl+A`/`C`/`X`/`V`. Click outside the console to close it.
  - Use `conPointerTest <x> <y> [<endX> <endY>] | off` to test the console pointer and drag selection. Run `con_report` for diagnostics.
- **Retained On-Screen Keyboard (`ui_onScreenKeyboard`, `in_touchscreen`, `ui_osk` / `osk`)**:
  - Controlled by `ui_onScreenKeyboard` (`0` Never, `1` Auto on controller/touch when `!SDL_HasScreenKeyboardSupport()`, `2` Always) plus the console edit-line `KB` toggle button and SDL3 touchscreen finger routing (`in_touchscreen`).
  - **Console target (priority 1)**: Docks at the bottom while clamping the pull-down console above it without overlap; adds the 5-button console row (`COMPLETE`, `PREV`, `NEXT`, `PG UP`, `PG DN`); toggles strictly between Latin and Symbols; `RUN` executes while keeping console and OSK open; `Cancel` dismisses completion popup first, then closes the console.
  - **Modern UI `<input>` target (priority 2)**: Full UTF-8 Unicode entry across 5 layers of 4×11 keys (Latin, Western European, Central European, Cyrillic, Symbols) with one-shot Shift, automatic top/bottom docking so lower-half fields stay unobstructed, device-matched controller prompt badges (`Xbox`/`PlayStation`/`Nintendo`/`Steam Deck` with Nintendo East/South confirm/cancel swap), non-focus-stealing mouse/touch clicks, `Done` commit+blur, and `Cancel` pre-edit value restore.

## 8. Phased delivery and verification plan

The work is decomposed into four small, independently testable, contract-verified roadmap slices in [`roadmap/ux-audio-input.md`](roadmap/ux-audio-input.md):

1. **`UXLN-04` — Vanilla-to-Modern Experience Presets & Transactional Settings Engine**: shared preset ladder (`Vanilla` → `Ultra`), profile-aware defaults, hardware auto-detect, transactional draft/apply/15 s keep-or-revert, reset marks, and dependent-row rules wired first to console & classic UI, verified with `presets_tests`.
2. **`UXLN-05` — RmlUi 6.3 Core Runtime, Renderer Bridge & Font Engine**: pinned MIT `subprojects/rmlui.wrap`, `-Drmlui` option, narrow `extern "C"` facade, dual OpenGL/Vulkan `refexport_t` 2D geometry / sub-rect / bounded-layer primitives, FreeType physical-pixel + KFont/`conchars` font engine, `ui_backend classic|modern` zero-cost gate, and per-screen fallback, verified with `rmlui_core_tests` and GL/VK smoke captures (`0` VUIDs, `0` leaks across live GL ↔ VK switch).
3. **`UXLN-06` — RmlUi Optimization Architecture, Prefetch, Virtualization & Telemetry Budgets**: zero-layout-at-rest dirty tracking, GPU-retained compiled geometry & draw batching, GPU SDF rounded/gradient primitives, `Com_QueueAsyncWork` background prefetch, DOM row virtualization, cached hardware enumeration, `ui_perf_log`, and `rmlui_bench` enforcing every budget in Section 6.2.
4. **`UXLN-07` — Modern Menu Suite, Controller/Accessibility Polish, Profile Themes & Optional Modern HUD**: full modern menu catalog, seamless KB/M ↔ SDL3 controller glyph prompts, `100%–200%` text scaling & accessibility suite, live 3D Player Setup, modernized Server/Mod/Map/Save/Demo/Bot browsers, profile themes, and optional modern HUD/loading overlay, verified across `4:3`/`16:9`/`16:10`/`21:9`/`9:16` on OpenGL and Vulkan in a dated evidence report with `.json` companion.
5. **`UXLN-11` — Game-Adapted, Tokenized Per-Profile Themed & Streamlined Modular Retained UI**: shared 22-profile palette + tokenized `base.rcss` (`var(--ui-*)`, `@media (theme: ...)`, 5 visual family archetypes, `emblem://profile`, SDF `glow_rgba`), compile-checked `game_ui_spec_t` driving capability-gated screens/settings/skills/gametypes/sounds/demo extensions/HUD schemas, shared RmlUi `<template>` `shell.rml`, data-driven presets, unified `VirtualListController`, and modular C++ screen controllers preserving all `UXLN-06` budgets.

### Non-regression and graduation rule

`ui_backend` defaults to `modern` (retained RmlUi UI + retained console) on RmlUi-enabled builds, while **`ui_backend classic` remains permanently supported, zero-overhead, tested in CI, and one click away** for purist and constrained-hardware players.
