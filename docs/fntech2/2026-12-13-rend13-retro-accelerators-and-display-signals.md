# REND-13: Era-Authentic Retro Hardware Accelerators, Consoles, & Composable Analog / LCD / Phosphor Display Signal Stages

> **Development status:** This record verifies the closure of post-1.0 roadmap
> task `REND-13` across Windows x64 (`q2re`, `q1`) and Windows x86 (classic
> `q2`, `-Dwerror=true`) on both OpenGL and Vulkan. Physical AMD GPU and native
> Linux hardware driver breadth remain tracked in `REND-05` and `PLAT-01`.

- **Date:** 13 December 2026
- **Task closed:** `REND-13`
- **Platforms & architectures verified:**
  - Windows 11 x64 (`fntech2.exe`, `-Dwerror=true`, `q2re` & `q1`)
  - Windows 11 x86 (`fntech2.exe`, VS 2022 x86 `-Dwerror=true`, classic `q2`)
- **GPU / drivers verified:**
  - NVIDIA GeForce RTX 4060 Laptop GPU (OpenGL 4.6 debug + Vulkan API `1.4.325` under `VK_LAYER_KHRONOS_validation`)

## Summary of implementation

All `REND-13` retro hardware modes, accelerator presets, and composable analog/LCD/phosphor display signal stages are strictly opt-in, incur zero runtime overhead and zero temporal history VRAM when disabled, and reset cleanly whenever switching to *Vanilla*, *Low Power*, *Competitive*, *Balanced*, *Quality*, or *Ultra*.

1. **Shared Display Signal Contracts ([`inc/renderer/crt_params.h`](../../inc/renderer/crt_params.h), [`inc/renderer/retro_params.h`](../../inc/renderer/retro_params.h)):**
   - Added `r_display_signal_params_t`, mode constants (`R_SIGNAL_NTSC_OFF` / `SVIDEO` / `COMPOSITE`, `R_DISPLAY_MONO_OFF` / `AMBER` / `GREEN` / `WHITE`), sanitization/clamp helpers, and `R_DisplaySignal_BuildParams()` alongside `R_Crt_BuildParams()`, `R_Voodoo_BuildParams()`, `R_Retro_Build3DParams()`, and `R_Retro_BuildPostParams()`.
2. **Early 1996–1997 Non-3dfx Accelerator Presets ([`inc/client/presets.h`](../../inc/client/presets.h), [`src/client/presets.c`](../../src/client/presets.c)):**
   - Added three curated era-authentic presets expanding the shared preset ladder from 11 to **14 tiers**, composed cleanly from shared retro building blocks:
     - **Rendition Verité (`verite` / `rendition` / `vquake`, 1996):** crisp 480p bilinear mipmaps, 16-bit RGB565 4×4 ordered dither without 3dfx analog DAC blur (`r_voodoo_filter 0.0`), and rich `1.05` contrast.
     - **Matrox Mystique (`mystique` / `matrox`, 1996–1997):** sharp point-sampled `GL_NEAREST` textures paired with smooth Gouraud lightmaps and crisp 480p 16-bit RGB565 (`r_voodoo_filter 0.0`, `r_voodoo_gamma 1.0`).
     - **PowerVR PCX2 (`powervr` / `pcx2` / `videologic`, 1997):** tile-deferred 480p bilinear mipmaps, 2×2 RGB565 tile dither without analog blur (`r_voodoo_dither 2`, `r_voodoo_filter 0.0`), and clean `1.12` gamma.
   - All 14 presets cleanly reset `r_signal_ntsc`, `r_display_lcd`, and `r_display_mono` to `0`.
3. **Composable Analog & Display Signal Passes (OpenGL & Vulkan Parity):**
   - **OpenGL** ([`src/refresh/gl.h`](../../src/refresh/gl.h), [`src/refresh/texture.c`](../../src/refresh/texture.c), [`src/refresh/shader.c`](../../src/refresh/shader.c), [`src/refresh/main.c`](../../src/refresh/main.c)) and **Vulkan** ([`src/rend_vk/shaders/vk_crt.frag`](../../src/rend_vk/shaders/vk_crt.frag), [`src/rend_vk/vk_crt_spv.h`](../../src/rend_vk/vk_crt_spv.h), [`src/rend_vk/vk_postprocess.h`](../../src/rend_vk/vk_postprocess.h), [`src/rend_vk/vk_postprocess.c`](../../src/rend_vk/vk_postprocess.c), [`src/rend_vk/vk_local.h`](../../src/rend_vk/vk_local.h), [`src/rend_vk/vk_main.c`](../../src/rend_vk/vk_main.c)):
     - **Analog Video Signal (`r_signal_ntsc 0|1|2`, `r_signal_ntsc_strength`):** FCC RGB↔YIQ chroma subsampling (`S-Video`, mode `1`) and animated 3.58 MHz subcarrier cross-color / dot-crawl modulation along sharp luma/chroma edges (`NTSC Composite`, mode `2`).
     - **1998 TFT/LCD Panel (`r_display_lcd`, `r_display_lcd_grid`, `r_display_lcd_ghosting`):** temporal+spatial 4×4 Bayer 18-bit RGB666 FRC dithering, vintage TN contrast/CCFL warmth, RGB vertical subpixel triad + inter-pixel gate matrix grid, and temporal motion ghosting against the lazily-allocated previous-frame history buffer.
     - **Monochrome CRT Phosphor (`r_display_mono 0|1|2|3`, `r_display_mono_persistence`):** authentic Amber (P3), Green (P1/P31), and White (P4) phosphor tone curves with real temporal peak/exponential phosphor persistence trails and automatic neutral shadow-mask handling when composed with `r_crt 1`.
     - **Lazy Temporal History Buffers:** OpenGL (`TEXNUM_PP_CRT_HIST` / `FBO_CRT_HIST`) and Vulkan (`display_history_image`, dedicated 2-set `crt_pipeline_layout`, `VK_DisplayHistoryCopy_Record`) allocate zero VRAM and execute zero copies unless ghosting or persistence is active.
4. **Pre-existing Vulkan Live-Preset Sampler-Lifetime Fix ([`src/rend_vk/vk_ui.c`](../../src/rend_vk/vk_ui.c)):**
   - Kept `sampler_repeat`, `sampler_clamp`, `sampler_nearest_repeat`, and `sampler_nearest_clamp` immutable for the device lifetime and restricted `VK_UI_RecreateSamplers` strictly to `sampler_material_repeat` (`IT_WALL`/`IT_SKIN`), eliminating `VUID-vkCmdDraw-None-08114` / `VUID-vkCmdDrawIndexed-None-08114` when switching presets or changing `gl_texturemode`/`gl_anisotropy` live under Vulkan.
5. **Menus & Automated Contracts:**
   - Exposed `verite`, `mystique`, `powervr`, and all 7 display signal controls across Classic ([`src/client/ui/q2pro.menu`](../../src/client/ui/q2pro.menu)) and Modern RmlUi ([`src/client/ui_rmlui/rml_runtime.cpp`](../../src/client/ui_rmlui/rml_runtime.cpp), [`settings.rml`](../../src/client/ui_rmlui/assets/settings.rml), [`title.rml`](../../src/client/ui_rmlui/assets/title.rml)).
   - Extended [`tests/renderer_tests.c`](../../tests/renderer_tests.c), [`tests/presets_tests.c`](../../tests/presets_tests.c), and [`tests/renderer_source_tests.py`](../../tests/renderer_source_tests.py).

## Verification evidence

### Build, shader validation, & automated unit tests

- `python scripts/gen_vk_shaders.py --write` — **89 / 89 SPIR-V modules validated cleanly** (`vk_crt.frag: 20436 bytes`).
- Win64 (`-Dwerror=true`) & Win32 x86 (`-Dwerror=true`) builds — **PASS** (`0` warnings/errors).
- `renderer_tests.exe` & `presets_tests.exe` — **PASS** on both Win64 and Win32 x86.
- `python -m pytest -q` — **`123 passed`** (including expanded `renderer_source_tests.py`, `renderer_spec_telemetry_tests.py`, `roadmap_contract_tests.py`, and `generate_docs_tests.py`).

### Live windowed verification matrix (`24 / 24` PASS: `0` GL debug errors, `0` Vulkan VUIDs)

| Mode / Case | Profile / Map | Arch | OpenGL mean RGB | Vulkan mean RGB | Errors |
| --- | --- | --- | --- | --- | ---: |
| `rend13_voodoo2` (600p 22-bit DAC + 1.3 gamma) | `q2re` `base1` | Win64 | `[103.26, 70.62, 28.93]` | `[103.63, 70.96, 29.10]` | `0` |
| `rend13_psx` (240p GTE snap + affine + RGB555) | `q2re` `base1` | Win64 | `[84.28, 52.39, 16.52]` | `[84.66, 52.76, 16.68]` | `0` |
| `rend13_n64` (3-point barycentric + VI blur) | `q2re` `base1` | Win64 | `[82.34, 50.42, 15.94]` | `[83.67, 51.57, 16.40]` | `0` |
| `rend13_verite` (1996 `vQuake` 480p RGB565) | `q2re` `base1` | Win64 | `[86.88, 54.61, 18.33]` | `[87.24, 54.91, 18.48]` | `0` |
| `rend13_mystique` (1996 nearest + Gouraud 480p) | `q2re` `base1` | Win64 | `[83.30, 51.46, 16.09]` | `[83.64, 51.73, 16.22]` | `0` |
| `rend13_powervr` (1997 2×2 tile dither 480p) | `q2re` `base1` | Win64 | `[91.58, 59.32, 20.93]` | `[91.98, 59.66, 21.11]` | `0` |
| `rend13_ntsc_composite` (`voodoo2` + NTSC Composite + CRT) | `q2re` `base1` | Win64 | `[60.73, 41.67, 17.10]` | `[61.02, 41.85, 17.15]` | `0` |
| `rend13_ntsc_svideo` (`vanilla` + S-Video YIQ) | `q2re` `base1` | Win64 | `[83.30, 51.35, 16.34]` | `[83.58, 51.58, 16.41]` | `0` |
| `rend13_lcd_1998` (`verite` + 1998 TFT/LCD + motion ghosting) | `q2re` `base1` | Win64 | `[81.73, 52.46, 20.61]` | `[81.71, 52.38, 20.72]` | `0` |
| `rend13_mono_amber_crt` (`software` + Amber P3 + CRT + persistence) | `q2re` `base1` | Win64 | `[42.41, 27.44, 2.40]` | `[42.91, 27.79, 2.43]` | `0` |
| `rend13_mono_green_q1` (`software` + Green P1 + CRT + persistence) | `q1` `start` | Win64 | `[3.12, 22.75, 7.27]` | `[3.14, 22.90, 7.32]` | `0` |
| `rend13_win32_q2_mystique_ntsc` (`mystique` + NTSC Composite + CRT) | `q2` `base1` | Win32 | `[25.11, 13.33, 6.29]` | `[8.25, 3.98, 1.63]` | `0` |

### `PERF-01` disabled-vs-enabled overhead verification (`q2re` `base1`, `1280×720`, RTX 4060, vsync 0, validation off)

| Mode | Renderer | `timerefresh` (s) | FPS | Frame time (ms) |
| --- | --- | ---: | ---: | ---: |
| `vanilla_off` (all retro & display signals off) | OpenGL | `0.088` | `1454.5` | `0.688` |
| `lcd_ghost_on` (`verite` + 1998 TFT/LCD + ghosting history) | OpenGL | `0.098` | `1306.1` | `0.766` |
| `ntsc_crt_on` (`voodoo2` + NTSC Composite + CRT) | OpenGL | `0.104` | `1230.8` | `0.813` |
| `vanilla_off` (all retro & display signals off) | Vulkan | `0.099` | `1292.9` | `0.773` |
| `lcd_ghost_on` (`verite` + 1998 TFT/LCD + ghosting history) | Vulkan | `0.114` | `1122.8` | `0.891` |
| `ntsc_crt_on` (`voodoo2` + NTSC Composite + CRT) | Vulkan | `0.128` | `1000.0` | `1.000` |
