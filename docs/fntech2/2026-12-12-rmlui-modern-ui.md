# 2026-12-12 — Vanilla-to-Modern Experience Presets & RmlUi 6.3 Modern UI (`UXLN-04`–`UXLN-07`)

## Scope

Implemented fnTech2's clean-room vanilla-to-modern experience preset &
transactional settings engine (`UXLN-04`), pinned MIT `RmlUi 6.3` core runtime
and symmetric OpenGL/Vulkan `refexport_t` 2D geometry bridge (`UXLN-05`),
initial optimization pillars & `rmlui_bench` telemetry (`UXLN-06`), and
9-screen modern RmlUi UI + profile themes + opt-in modern HUD (`UXLN-07`),
informed strictly as architectural/UX inspiration by openQ4 with zero copied
source code or assets.

All changes were developed and verified in isolated worktree branch
`feat/rmlui-modern-ui` (based on `f608448369d056b6d671c82a212728c1c497c4da`).
Default `ui_backend` remains `"classic"` with zero RmlUi initialization,
allocations, or per-frame overhead.

## Implemented architecture

1. **Dependencies & Meson build isolation (`-Drmlui=auto|enabled|disabled`)**
   - Added pinned wraps [`subprojects/rmlui.wrap`](../../subprojects/rmlui.wrap)
     (`RmlUi 6.3`, MIT License, SHA-256 verified) with clean-room Meson build
     [`subprojects/packagefiles/rmlui/meson.build`](../../subprojects/packagefiles/rmlui/meson.build)
     (`RMLUI_STATIC_LIB`, `RMLUI_NO_THIRDPARTY_CONTAINERS`,
     `RMLUI_FONT_ENGINE_FREETYPE`) and
     [`subprojects/freetype2.wrap`](../../subprojects/freetype2.wrap)
     (`freetype-2.15.0`, FTL / GPL-2.0-or-later, minimal lean build with
     zlib/bzip2/brotli/harfbuzz/png/tests disabled).
   - Added `rmlui` feature option in [`meson_options.txt`](../../meson_options.txt)
     and wired `fntech2_rmlui` + embedded UI asset generation
     ([`scripts/pack_rmlui_assets.py`](../../scripts/pack_rmlui_assets.py))
     exclusively into `fntech2` (`USE_RMLUI`). Verified that `fntech2.ded.exe`
     and `-Drmlui=disabled` `fntech2.exe` contain zero RmlUi or FreeType code.
2. **Vanilla-to-modern experience presets & transactional settings (`UXLN-04`)**
   - Added [`inc/client/presets.h`](../../inc/client/presets.h) and
     [`src/client/presets.c`](../../src/client/presets.c): 7-tier immutable
     preset ladder (`vanilla`/`purist`, `retro_crt`, `low_power`,
     `competitive`, `balanced`, `quality`, `ultra`), profile-aware `q1`
     pixel-art filtering override, truthful live hardware auto-detect
     (`Presets_AutoDetect`), 15-second Keep-or-Revert transactional display
     guard (`SettingsTx_*`, coalescing `vid_restart force` / `snd_restart`),
     per-row preset modification/reset marks (`Presets_IsRowModified`,
     `Presets_ResetRow`), dependent-row capability gates
     (`Settings_EvaluateDependencyWithHost`), `ui_experience_preset` cvar
     binding, and `preset` / `settings_confirm` / `settings_revert` commands.
   - Exposed `menu style`, `HUD style`, and `experience preset` controls inside
     classic [`src/client/ui/q2pro.menu`](../../src/client/ui/q2pro.menu) so
     classic and modern UIs stay synchronized on one settings source of truth.
3. **Dual OpenGL & Vulkan `refexport_t` 2D geometry bridge & C/C++ boundary (`UXLN-05`)**
   - Extended [`inc/refresh/refresh.h`](../../inc/refresh/refresh.h),
     [`inc/renderer/renderer_backend.h`](../../inc/renderer/renderer_backend.h),
     and [`src/renderer/renderer.c`](../../src/renderer/renderer.c) with
     `IF_LINEAR = BIT(24)`, `r_ui_vertex_t`, `r_ui_blend_t`
     (`ALPHA` / `PREMUL` / `ADD`), `r_ui_geom_t`, and 5 hooks
     (`R_UpdateImageRGBASubRect`, `R_UI_CompileGeometry`, `R_UI_RenderGeometry`,
     `R_UI_ReleaseGeometry`, `R_UI_DrawGeometry`).
   - **OpenGL** ([`src/refresh/draw.c`](../../src/refresh/draw.c),
     [`state.c`](../../src/refresh/state.c), [`tess.c`](../../src/refresh/tess.c),
     [`texture.c`](../../src/refresh/texture.c), [`main.c`](../../src/refresh/main.c)):
     `GLS_BLEND_PREMUL` (`GL_ONE, GL_ONE_MINUS_SRC_ALPHA`), `IF_LINEAR`,
     `GL_R_UpdateImageRGBASubRect`, retained geometry slot pool + coalesced 2D
     triangle batching + physical scissor caching, and `GL_UI_ShutdownGeometry`.
   - **Vulkan** ([`src/rend_vk/vk_ui.h`](../../src/rend_vk/vk_ui.h),
     [`vk_ui.c`](../../src/rend_vk/vk_ui.c), [`vk_main.c`](../../src/rend_vk/vk_main.c)):
     `IF_LINEAR` linear sampler, premultiplied and additive UI pipelines
     (both swapchain and multisampled scene targets), blend-aware draw
     coalescing, and retained geometry slot pool cleanly torn down in
     `VK_UI_Shutdown`.
   - Clean C/C++ boundary split:
     [`inc/client/ui_modern.h`](../../inc/client/ui_modern.h),
     [`src/client/ui_rmlui/rml_bridge.h`](../../src/client/ui_rmlui/rml_bridge.h)
     (pure POD C ABI),
     [`src/client/ui_rmlui/rml_bridge.cpp`](../../src/client/ui_rmlui/rml_bridge.cpp)
     (C++17, mapping `K_*` and SDL3 `K_PAD0_*` to `Rml::Input`), and
     [`src/client/ui_rmlui/rml_host.c`](../../src/client/ui_rmlui/rml_host.c)
     (C11 host registering `ui_backend classic|modern`, `ui_rmlui`,
     `ui_hud_mode`, `ui_text_scale`, `ui_reduced_motion`,
     `ui_reduced_flashing`, `ui_opaque_backing`, `ui_high_contrast`,
     `ui_prompt_style`, `ui_perf_log`, `ui_modern_open`, `ui_profile`, zero-cost
     lazy init when `classic`, live 3D `RenderPlayerPreview3D`, and modern HUD
     honoring `STAT_LAYOUTS`).
4. **Optimization runtime, screens & themes (`UXLN-06` & `UXLN-07` initial slice)**
   - [`src/client/ui_rmlui/rml_runtime.hpp`](../../src/client/ui_rmlui/rml_runtime.hpp)
     and [`rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp):
     zero-layout-at-rest `Tick()` gate, idle background document prefetch (1
     screen/frame after 250 ms idle), DOM row virtualization
     (`kMaxVisibleRows = 14`), draw coalescing, VFS path containment
     (`IsSafeVirtualPath`, enforcing `ui/` prefix), and `FNTECH2_UI_PERF_JSON`
     telemetry.
   - Clean-room embedded stylesheets and 9 screens under
     `src/client/ui_rmlui/assets/`: `base.rcss`, `theme_q2.rcss` (Stroggos
     Industrial), `theme_q1.rcss` (Gothic Slipgate), `theme_tactical.rcss`
     (Standalone/Tactical), and `title.rml`, `settings.rml`, `campaigns.rml`,
     `multiplayer.rml`, `saves.rml`, `demos.rml`, `mods.rml`, `player.rml`,
     `hud.rml`.

## Verification evidence

### 1. Builds & binary isolation (Windows x64, MSVC `19.50.35724`)

- `meson/build/win64-dev` (`-Drmlui=enabled`, full client + dedicated server +
  launcher + tests + `rmlui_bench`): clean build; `meson test` passed
  **`16 / 16`** (`presets_tests`, `rmlui_core_tests`, `game_profile_tests`,
  `q2_classic_compat_tests`, `kmq2_abi_tests`, `skm_tests`, `q1_compat_tests`,
  `input_policy_tests`, `aspect_tests`, `sdl3_tests`, `renderer_tests`,
  `launcher_core_tests`, `bot_core_tests`, `bot_nav_tests`, `bot_combat_tests`,
  `libpng:pngtest`).
- `meson/build/win64-normlui` (`-Drmlui=disabled`, `-Dbuild-server=false`):
  clean compile of `fntech2.exe` and `presets_tests.exe`; `presets_tests: all
  passed`.
- Python documentation & source contract suite: `python -m pytest -q` passed
  **`71 / 71`** (`roadmap_contract_tests.py`, `docs_links_tests.py`,
  `generate_docs_tests.py`, etc.).
- Binary string audit:
  - `meson/build/win64-dev/fntech2.ded.exe` (`2,318,848 B`): `RmlUi=False`,
    `FreeType=False`.
  - `meson/build/win64-normlui/fntech2.exe` (`10,461,696 B`): `RmlUi=False`,
    `FreeType=False`.

### 2. Automated C++ unit & headless benchmark suites

- `rmlui_core_tests.exe`: **PASSED** (`0` RmlUi errors across all 9 screens,
  all 3 themes, VFS path-containment rejections, `0` resting layout passes,
  idle prefetch, 2,000-server & 500-map virtualization, 6 aspect ratios
  `4:3`–`21:9`–`9:16`–`4K`, `100%`–`200%` text scaling, and simulated GL ↔ VK
  rebuild cycle with `0` leaked geometry/texture handles).
- `rmlui_bench.exe` (`720p`, `1080p`, `1440p`, `4K`, 32 screen×resolution runs +
  4 HUD runs, 240 resting frames + 60 active frames per run):
  - Summary:
    `FNTECH2_RMLUI_BENCH_JSON {"screens_measured":32,"max_rest_p95_ms":0.1620,"max_warm_open_ms":3.338,"max_coalesced_draws":64,"max_vertices":5512,"budgets_ok":true}`.
  - Representative measured rows:

| Screen | Resolution | Cold (ms) | Warm (ms) | Rest p50 (ms) | Rest p95 (ms) | Active p95 (ms) | Rest LP | Raw / Coal Draws | Verts |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `title` | `1920x1080` | 47.77 | 0.29 | 0.041 | 0.058 | 0.069 | 0 | 80 / 64 | 4,772 |
| `settings` | `1920x1080` | 2.64 | 0.19 | 0.040 | 0.064 | 23.900 | 0 | 70 / 59 | 5,212 |
| `multiplayer` (2,000 srv) | `1920x1080` | 11.96 | 3.34 | 0.067 | 0.098 | 10.035 | 0 | 94 / 51 | 3,740 |
| `hud` | `1920x1080` | — | — | 0.005 | 0.006 | — | 0 | 13 / 13 | 432 |
| `title` | `2560x1440` | 34.25 | 0.18 | 0.035 | 0.043 | 0.077 | 0 | 80 / 64 | 4,808 |
| `settings` | `2560x1440` | 1.65 | 0.13 | 0.027 | 0.035 | 20.073 | 0 | 70 / 59 | 5,232 |
| `multiplayer` (2,000 srv) | `2560x1440` | 8.46 | 2.77 | 0.047 | 0.073 | 7.138 | 0 | 94 / 51 | 3,764 |
| `hud` | `2560x1440` | — | — | 0.005 | 0.006 | — | 0 | 13 / 13 | 432 |
| `title` | `3840x2160` | 28.46 | 0.18 | 0.031 | 0.043 | 0.043 | 0 | 80 / 64 | 5,144 |
| `settings` | `3840x2160` | 2.85 | 0.65 | 0.040 | 0.084 | 19.020 | 0 | 70 / 59 | 5,512 |
| `multiplayer` (2,000 srv) | `3840x2160` | 4.15 | 2.50 | 0.049 | 0.076 | 3.751 | 0 | 94 / 51 | 4,116 |
| `hud` | `3840x2160` | — | — | 0.003 | 0.005 | — | 0 | 13 / 13 | 492 |

  - **Met budgets**: `0` resting layout passes across all 8,640 resting frames;
    resting p50 `0.003–0.067 ms` (`<= 0.25 ms`); warm opens `0.09–3.34 ms`
    (`<= 8 ms`); subsequent cold opens `0.42–11.96 ms` (`<= 16 ms`); coalesced
    draws `13` on HUD (`<= 40`) and `24–64` on full screens (`<= 120`); vertices
    `396–5,512` across 720p–4K.
  - **Open `UXLN-06` optimization items surfaced by `rmlui_bench`**:
    - Initial first-screen font-face rasterization on `title` cold open
      (`28.46–47.77 ms` > `16 ms` cold budget).
    - Active `data-for` DOM rebuild cost during rapid `settings` tab swaps
      (`18.46–23.90 ms` p95) and virtualized `multiplayer`/`campaigns`/`demos`
      scrolls (`2.71–19.98 ms` p95 > `2.0 ms` active p95 budget; fixed-slot
      in-place row updates will replace `data-for` rebuilds in the follow-up
      `UXLN-06` pass).

### 3. Live windowed OpenGL & Vulkan runtime verification

All runs used `+set vid_fullscreen 0 +set vid_geometry 1280x720+60+60` with
isolated `.tmp/rmlui-verify/` home directories and engine `screenshotpng`
captures visually inspected for rendering parity:

- **Classic zero-cost probe (`q2re`, OpenGL `Intel(R) Iris(R) Xe Graphics`)**:
  `FNTECH2_UI_PERF_JSON {"backend":"classic","initialized":false}` (`0` RmlUi
  initialization/allocations).
- **OpenGL `q2re` (`Intel(R) Iris(R) Xe Graphics`, retail Steam `rerelease/`)**:
  - Title at rest: `cpu_update_ms: 0.0000`, `cpu_render_ms: 0.9440`,
    `layout_passes: 0`, `geometry_compiles: 0`, `raw_draws: 80`,
    `coalesced_draws: 64`, `vertices: 4,560`.
  - Visually verified engine screenshots: Title (`gl_q2re_title.png`), Presets
    (`gl_q2re_presets.png`), Graphics (`gl_q2re_graphics.png`), Campaigns
    (`gl_q2re_campaigns.png`, showing 232 live `mapdb.json` maps virtualized
    `1–14 of 232`), Multiplayer (`gl_q2re_multiplayer.png`), Player Setup
    (`gl_q2re_player.png`, live rotating 3D `male/grunt` + `w_railgun.md2`), and
    Modern HUD on live `base1` (`gl_q2re_modern_hud.png`).
  - Live `ui_backend modern -> classic -> modern` round-trip verified cleanly
    with `{"backend":"classic","initialized":false}` while classic and `0`
    leaks/errors on re-entry.
- **Vulkan `q2re` (`NVIDIA GeForce RTX 4060 Laptop GPU`, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, `+set vk_validation 1`)**:
  - **`0` Vulkan validation VUIDs**, `0` RmlUi errors, `0` leaks.
  - Title at rest: `cpu_update_ms: 0.0000`, `cpu_render_ms: 0.1130`,
    `layout_passes: 0`, `geometry_compiles: 0`, `raw_draws: 80`,
    `coalesced_draws: 64`, `vertices: 4,560`.
  - Visually verified pixel-parity engine screenshots matching OpenGL: Title
    (`vk_q2re_title.png`), Presets (`vk_q2re_presets.png`), Graphics
    (`vk_q2re_graphics.png`), Player Setup (`vk_q2re_player.png`, live rotating
    3D `male/grunt` + `w_railgun.md2`), and Modern HUD on live `base1`
    (`vk_q2re_modern_hud.png`, `100 HEALTH / 0 ARMOR / 0 AMMO / 84 FPS`).
  - Live `r_renderer vulkan -> opengl -> vulkan` switch verified with **`0`
    VUIDs** and post-switch resting `cpu_update_ms: 0.0000`,
    `cpu_render_ms: 0.1590`, `layout_passes: 0`.
- **Quake 1 `q1` (`E:\Games\Quake`, Gothic Slipgate `theme_q1.rcss`)**:
  - Visually verified warm bronze/obsidian `theme_q1.rcss` parity across both
    OpenGL (`gl_q1_title.png`, `gl_q1_presets.png`) and Vulkan
    (`vk_q1_title.png`).

## Roadmap impact & honest open items

- **`UXLN-04` closed**: preset ladder, profile defaults, hardware auto-detect,
  15 s Keep-or-Revert transactional guard, reset marks, and dependent-row rules
  verified via `presets_tests` and live OpenGL/Vulkan runs.
- **`UXLN-05` closed**: pinned MIT `RmlUi 6.3` + FreeType wraps, `-Drmlui`
  isolation (verified zero RmlUi/FreeType in `fntech2.ded` and `-Drmlui=disabled`),
  narrow `extern "C"` facade, symmetric OpenGL & Vulkan `refexport_t` 2D
  geometry/sub-rect bridge, `ui_backend classic|modern` zero-cost gate, and
  live GL ↔ VK / `classic` ↔ `modern` switching verified with `0` VUIDs and `0`
  leaks.
- **`UXLN-06` remains Partial**: zero-layout-at-rest, draw coalescing, idle
  document prefetch, DOM virtualization, `ui_perf_log`, and `rmlui_bench`
  landed; open items are fixed-slot row mutation to bring active tab/scroll p95
  below `2.0 ms`, pre-warmed/staggered first-font-atlas rasterization (`<= 16 ms`
  cold open), GPU 2D SDF panel/border shader + bounded offscreen blur/layer
  target pool, and `Com_QueueAsyncWork` worker-thread RML/RCSS parsing.
- **`UXLN-07` remains Partial**: 9-screen RmlUi suite, 3 profile themes,
  accessibility toggles (`100%–200%` text scale, reduced motion/flashing,
  opaque backing, high contrast), contextual prompt bar, live 3D Player Setup
  on OpenGL & Vulkan, and opt-in Modern HUD landed and verified on Win64
  `q2re`/`q1`; open items are savegame screenshot thumbnails, physical gamepad
  hardware sign-off, Win32 x86 & Linux x64 builds/runs, mod overlay breadth
  (`q2`, `dday`, `aqtion`, `paintball2`), and graduating `ui_backend modern` to
  default (keeping `classic` permanently supported).
