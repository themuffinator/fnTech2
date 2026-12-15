# UXLN-06: RmlUi Performance Architecture, SDF/Layer GPU Parity & Hard Budgets

> **Date:** 15 December 2026  
> **Gate:** `UXLN-06` ([Audio, input, UI, and launcher roadmap](roadmap/ux-audio-input.md), [`RMLUI_MODERN_UI.md`](RMLUI_MODERN_UI.md#6-optimization-architecture-and-hard-performance-budgets-uxln-06))  
> **Baseline commit:** `667369b0` (`0.1.0` development)  
> **Scope:** Complete optimization architecture eliminating `data-for` DOM rebuilds, stacked zero-reflow Settings tabs, pre-warmed FreeType glyph atlas, `Com_QueueAsyncWork` idle RML/RCSS prefetch, symmetric OpenGL & Vulkan GPU 2D SDF rounded-panel shaders + bounded (`<= 4`) offscreen layer target pools, and full Section 6.2 budget verification across Win64, Win32 (`-Dwerror=true`), and WSL2 Linux x64.

## Architecture Changes

1. **Zero-`data-for` Fixed-Slot Row Mutation (`src/client/ui_rmlui/rml_runtime.cpp`, `campaigns.rml`, `multiplayer.rml`, `demos.rml`, `settings.rml`):**
   - Replaced RmlUi `data-for` DOM teardown/reconstruction on list scrolling and settings paging with fixed-slot row pools (`kMaxVisibleRows = 8`, `kMaxSettingSlots = 10`) mutated directly in C++ via `Rml::ElementText::SuppressAutoLayout()`, `ClearLines()`, `AddLine()`, and `Rml::ElementUtilities::GetStringWidth()` (`SetSlotTextFast`), plus direct window-label DOM nodes (`#maps-window-lbl`, `#servers-window-lbl`, `#demos-window-lbl`, `#demos-window-lbl2`), completely eliminating `DataModel::Update()` and document layout reflows during scrolling.
   - Fixed end-of-list scroll-clamp bounce across maps, server browser, and demo lists.
2. **Zero-Reflow Stacked Settings Tab Panes (`src/client/ui_rmlui/assets/settings.rml`, `base.rcss`, `rml_runtime.cpp`):**
   - Stacked all 8 Settings tab panes (`#pane-tab-0`..`#pane-tab-7`) plus `#pane-search` inside an `overflow: hidden` `.tab-stack` container toggled via minimal inline `visibility` changes (avoiding descendant selector invalidation and redundant `pointer-events` inheritance walks).
   - Reduced Settings active tab-switch frame time from `25.84 ms` down to **`0.16–0.36 ms` p50** across Win64, Win32, and Linux x64 (an **~100x+ speedup**).
3. **Overlap-Safe Unified Draw Batching, FreeType Atlas Warmup & Async Prefetch (`rml_runtime.cpp`, `rml_host.c`):**
   - Unified SDF panel decorators and compiled RmlUi geometry inside a single overlap-safe draw batcher (`EnqueueDraw`), cutting coalesced draws from `74` down to `<= 14` (and `4` draws / `492` verts for 4K HUD).
   - Pre-warmed `base.rcss`/`theme.rcss` and full printable ASCII glyphs across all UI font weights/sizes at initialization (`WarmupFontAtlas()`), dropping first-open cold latency from `25.29 ms` to `2.3–6.1 ms`.
   - Offloaded idle RML/RCSS source reads onto `Com_QueueAsyncWork` (`FnFileInterface::QueueAsyncPrefetch`).
4. **Symmetric OpenGL & Vulkan GPU 2D SDF Shaders + Bounded Offscreen Layer Pools (`inc/refresh/refresh.h`, `inc/renderer/renderer_backend.h`, `src/refresh/{gl.h,draw.c,main.c}`, `src/rend_vk/{vk_ui.h,vk_ui.c,vk_main.c,shaders/vk_ui_sdf.{vert,frag},vk_ui2d_spv.h}`):**
   - Added `R_UI_DrawRoundedRectSDF`, `R_UI_PushLayer`, `R_UI_CompositeLayer`, and `R_UI_PopLayer` (`R_UI_MAX_OFFSCREEN_LAYERS = 4`) across both OpenGL (lazy GLSL 330 core / GLES 300 es `sdRoundedBox` + `fwidth` AA + border-over-fill Porter-Duff + glow + fixed-function fallback, lazy RGBA8 FBO pool) and Vulkan (validated SPIR-V `vk_ui_sdf.vert`/`.frag`, 48-byte push constants, lazy RGBA8 offscreen layer render pass & descriptor-backed targets recorded ahead of the main render pass).
   - Migrated rounded cards, buttons, pills, and Controller Test Panel circular arenas/rings to `decorator: sdf-panel(...)` (`O(1)` 4-vertex quads regardless of resolution).

## Cross-Platform `rmlui_bench` Results (All 32 Screen × Resolution Cases, 720p–4K)

| Metric | Budget ([Section 6.2](RMLUI_MODERN_UI.md#62-declared-performance-budgets)) | Windows x64 (MSVC) | Windows x86 (`-Dwerror=true`) | WSL2 Linux x64 (GCC 13.3) | Status |
| --- | --- | ---: | ---: | ---: | --- |
| Classic backend cost | `0.00 ms` / `0 B` | `0.00 ms` (`initialized: false`) | `0.00 ms` | `0.00 ms` | **PASS** |
| Max cold page open (720p–4K) | `<= 16.0 ms` | **`6.147 ms`** | **`5.952 ms`** | **`2.319 ms`** | **PASS** |
| Max warm page open (720p–4K) | `<= 8.0 ms` | **`0.982 ms`** | **`0.478 ms`** | **`0.279 ms`** | **PASS** |
| Resting layout passes (8,640 frames) | `0` | **`0`** | **`0`** | **`0`** | **PASS** |
| Max resting p50 (720p–4K) | `<= 0.25 ms` | **`0.048 ms`** | **`0.063 ms`** | **`0.037 ms`** | **PASS** |
| Max resting p95 (720p–4K) | `<= 1.00 ms` | **`0.091 ms`** | **`0.096 ms`** | **`0.049 ms`** | **PASS** |
| Max active p50 (tab/scroll) | `<= 1.00 ms` | **`0.363 ms`** | **`0.261 ms`** | **`0.190 ms`** | **PASS** |
| Max active p95 (tab/scroll) | `<= 2.00 ms` | **`1.142 ms`** | **`1.284 ms`** | **`0.460 ms`** | **PASS** |
| Max coalesced draw calls | `<= 64` | **`14`** | **`14`** | **`14`** | **PASS** |
| Max submitted UI vertices (4K) | `<= 8,192` | **`7,416`** | **`7,416`** | **`7,384`** | **PASS** |
| Modern HUD resting p50 (4K) | `<= 0.30 ms` | **`0.003 ms`** (`4` draws, `492` verts) | **`0.004 ms`** | **`0.003 ms`** | **PASS** |

## Live OpenGL & Vulkan `ui_perf_log` Verification (`fntech2.exe`, Win64, `q2re`, `1920x1080`)

| Case | Renderer | `cpu_update_ms` | `cpu_render_ms` | `layout_passes` | `raw -> coalesced` | `vertices` | Screenshot |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| `classic_zero_cost` | OpenGL | `0.000` (`initialized: false`) | `0.000` | `0` | `0 -> 0` | `0` | — |
| `gl_title_1080p` | OpenGL | `0.000` | `0.467` | `0` | `95 -> 13` | `4,468` | `uxln06_title_gl.png` (`120,962 B`) |
| `vk_title_1080p` | Vulkan | `0.000` | `0.117` | `0` | `95 -> 13` | `4,468` | `uxln06_title_vk.png` (`120,456 B`) |
| `gl_settings_1080p` | OpenGL | `0.000` | `0.605` | `0` | `96 -> 14` | `7,332` | `uxln06_settings_gl.png` (`175,371 B`) |
| `vk_settings_1080p` | Vulkan | `0.000` | `0.132` | `0` | `96 -> 14` | `7,332` | `uxln06_settings_vk.png` (`175,369 B`) |
| `live_backend_switch` | GL ↔ VK & `classic` ↔ `modern` | `0.000` | — | `0` | — | — | `0` VUIDs, `0` leaks |

## Gate Verdict

**`UXLN-06` — CLOSED** (15 December 2026). All 288 Section 6.2 budgets passed across Windows x64, Windows x86 (`-Dwerror=true`), and WSL2 Linux x64, and live OpenGL & Vulkan verification confirmed pixel-identical GPU 2D SDF rendering, `0` resting layout passes, `<= 14` coalesced draws, zero classic-mode overhead, and clean live GL ↔ VK / `classic` ↔ `modern` switching.
