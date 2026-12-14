# 2026-12-14 — REND-10: Unified Legacy + PBR Material System, Tangent Frames, and IBL/Indirect Lighting

- **Date:** 14 December 2026
- **Gate:** `REND-10` ([`docs/fntech2/roadmap/rendering.md`](roadmap/rendering.md))
- **Machine-readable companion:** [`2026-12-14-rend10-pbr-materials-and-ibl.json`](2026-12-14-rend10-pbr-materials-and-ibl.json)
- **Host / GPU:** Windows 11 x64 + x86 (MSVC 2022 / VS Insiders), NVIDIA GeForce RTX 4060 Laptop GPU, Vulkan SDK 1.4.313.1
- **Profiles verified:** `q2re` (Win64, `base1`), `q1` (Win64, `e1m1`), classic `q2` (Win32 x86, `base1`)
- **Status:** **Closed (Passed)** across OpenGL and Vulkan on Windows x64 and Windows x86 (`-Dwerror=true`).

## 1. Summary of Implementation

### 1.1 Shared Material Registry, Discovery, Synthesis, Tangents, & IBL (`inc/renderer/material.h`, `src/renderer/material.c`)
- **Gateable PBR modes (`r_pbr 0|1|2`, default `0`):**
  - `0` (`off`): Strictly zero companion probes, zero PBR GPU/VRAM allocations (`0 B`), byte-identical legacy shading rollback across OpenGL and Vulkan.
  - `1` (`authored`): Loads authored PBR companion packs, `.mat` JSON/key-value overrides (`R_Material_ParseMatBuffer`), and opt-in PBR `.script` directives (`inc/common/kmq2_script.h`, `src/common/kmq2_script.c`).
  - `2` (`heuristic`): Authored PBR packs plus bounded stock PBR synthesis (`R_Material_SynthesizeHeuristicRgba`) guided by `SURF_*` flags, `mtexinfo_t::step_id`, and texture-name material classification (`METAL`, `TECH`, `WOOD`, `GLASS`, `SNOW`, `DIRT`, `FLESH`, `CONCRETE`, `LIQUID`, `SLICK`, `EMISSIVE`), capped to `max_dim = 256` on 32-bit x86 and `512` on 64-bit hosts, job-parallelized across rows via `Jobs_ParallelFor`.
- **Zero-config companion discovery & negative caching:**
  - Auto-discovers `_nh`, `_n`, `_norm`, `_normal`, `_bump` (Sobel height-to-normal + optional DirectX Y-flip), `_h`/`_height`/`_disp`, `_orm`/`_arm`/`_rmo`/`_mrao`, `_ao`/`_occ`, `_rough`/`_roughness`, `_metal`/`_metallic`, `_spec`/`_specular`, `_gloss`/`_glossiness`, `_emissive`/`_glow`/`_luma` across `ktx2`, `dds`, `png`, `tga`, and `jpg`.
  - Maps internal Quake 1 BSP miptex names (`*q1tex_<crc>_<idx>_<mtname>`) to `textures/<mtname>` and guards against wildcard characters (`*`, `?`) entering `FS_FileExistsEx`/`FS_LoadFile`.
  - Generation-keyed open-addressed negative cache (`R_TexLru_GetFsGeneration()`) prevents repeated VFS misses.
- **Tangent frames & BSPX deluxemap:**
  - Job-parallelized orthogonalized tangent-frame helpers (`R_Tangent_ComputeBspVertex`, `R_Tangent_ComputeMesh`, `SNORM10_10_10_2` pack/unpack) plus zero-memory screen-space cotangent TBN (`dFdx`/`dFdy`) in GL/VK fragment shaders.
  - Added BSPX `DELUXEMAP` / `LIGHTINGDIR` parsing in `inc/common/bsp.h`, `src/common/bsp.c`, and `src/q1/q1_bsp.c`.
- **Precomputed IBL & load-time reflection probes:**
  - `128×128 RGBA16F` split-sum GGX BRDF LUT (`R_IBL_GenerateBrdfLut`), `128×64` 5-mip skybox GGX prefiltered equirectangular IBL (`R_IBL_GenerateEnvFromSkybox`), and load-time BSP area/face-averaged box-parallax reflection probes (`R_Probes_BuildFromBsp`, up to `32` probes, working across Q2RE decoupled lightmaps, classic Q2, and Quake 1 BSP29).
- **Cvars, commands, presets, & UI:**
  - Cvars: `r_pbr`, `r_pbr_normal_scale`, `r_pbr_ibl_strength`, `r_pbr_spec_aa`, `r_parallax`, `r_parallax_scale`, `r_pbr_probes`, `r_pbr_deluxemap`, `r_pbr_debug` (`0..6`).
  - Diagnostics: `r_material_info [filter|all]`, `gfxinfo` `PBR(REND-10): ...` summary, and `FNTECH2_PERF_JSON` `"pbr":{...}` telemetry in both OpenGL (`src/refresh/profile.c`) and Vulkan (`src/rend_vk/vk_debug.c`).
  - Wired into all 14 presets (`src/client/presets.c`: `Vanilla`/Retro/`Low Power`/`Competitive` = `0/0`; `Balanced` = `1/0`; `Quality` = `2/1`; `Ultra` = `2/2`) and both Classic (`src/client/ui/q2pro.menu`) and RmlUi (`src/client/ui_rmlui/rml_runtime.cpp`) menus.

### 1.2 OpenGL & Vulkan Backend Parity
- **OpenGL (`src/refresh/pbr.c`, `shader.c`, `images.c`, `surf.c`, `tess.c`, `mesh.c`, `sky.c`, `main.c`, `profile.c`):**
  - Keeps TMUs strictly `< 16` (`TMU_BRDF_LUT = 5`, `TMU_IBL_ENV = 6`, `TMU_NORMALMAP = 13`, `TMU_ORMMAP = 14`, `TMU_DELUXEMAP = 15`), uploads parallel BSPX deluxemap atlases when present, manages `UBO_PBR_PROBES` (binding 6), decodes diffuse via `IMG_DecodeRgbaForPbr()` + Q1 miptex fallback without `glGetTexImage`, and releases all PBR GPU resources on `r_pbr 0` (`0 B` VRAM).
- **Vulkan (`src/rend_vk/vk_pbr.c`, `vk_ui.c`, `vk_shadow.c`, `vk_world.c`, `vk_main.c`, `vk_debug.c`, `vk_world_shadow.frag`, `vk_entity.frag`):**
  - Extends material descriptor sets to 4 bindings (`tex`, `glow`, `normal`, `orm`) and shadow/receiver descriptor set 2 to 12 bindings (`9=pbr_brdf_lut`, `10=pbr_ibl_env`, `11=PbrProbes` SSBO).
  - Packs per-material feature flags and quantized dielectric `F0` into the constant ORM alpha channel (`((f0_code << 4) | mask4)`), requiring zero push-constant expansion or batch breaks.
  - Fuses PBR direct specular inside `eval_dynamic_light` (sharing clustered light culling and single-evaluation shadow visibility) and reuses `sun_vis` from `shadow_sun_factor`, using `textureGrad`-based POM for clean derivative handling.
  - Bypasses static fast-lit pipelines cleanly when `R_Material_IsActive()` so classic-lighting maps (`r_lighting_mode 0`, e.g., Quake 1 `e1m1` and classic Q2) render full PBR identically to OpenGL.
  - Validates all `93/93` SPIR-V modules across 10 headers via `scripts/gen_vk_shaders.py --check`.

## 2. Automated Verification

| Suite | Platform / Config | Result |
| --- | --- | --- |
| `renderer_tests.exe` | Win64 (`win64-dev`) | **Passed** (incl. `test_rend10_pbr_materials_tangents_and_ibl`: white-furnace `< 1%` energy loss, GGX/Smith/Schlick, Toksvig AA, multi-bounce/specular/horizon AO, legacy↔PBR irradiance continuity, `.mat` JSON/KV parsing, ORM/spec-gloss packing, Sobel bump-to-normal + DX Y-flip, heuristic classification/synthesis, tangents + SNORM10, BRDF LUT, skybox IBL, box-parallax probes) |
| `presets_tests.exe` | Win64 (`win64-dev`) | **Passed** (`r_pbr` / `r_parallax` assertions across all 14 presets) |
| `renderer_tests.exe` & `presets_tests.exe` | Win32 x86 (`win32-dev`, `/WX` = `-Dwerror=true`) | **Passed** (`0` warnings, `0` errors) |
| `pytest tests/renderer_source_tests.py` | Repo source + SPIR-V validator | **17/17 Passed** (`93/93` SPIR-V modules validated, `test_rend10_pbr_materials_tangents_and_ibl_parity` passed) |

## 3. Live Windowed OpenGL vs Vulkan Verification (`1280×720`)

All live captures ran windowed (`+set vid_fullscreen 0 +set vid_geometry 1280x720`) via `.agents/temp/verify_rend10.py` with OpenGL error checking (`gl_showerrors 2`) and Vulkan validation layers (`vk_validation 1` on visual/rollback cases, `0` on `PERF-01` timing runs).

- **Validation hygiene:** `0` GL errors, `0` Vulkan validation VUIDs, `0` shader compile/link errors across all 25 runs.
- **Byte-identical rollback (`r_pbr 0 -> 2 -> 0` on paused `q2re` `base1`):**
  - OpenGL: **`byte_identical = true`** (`mean_abs_diff = 0.0`, `max_diff = 0`), PBR VRAM transitions `0.00 MB -> 51.18 MB -> 0.00 MB`.
  - Vulkan: **`byte_identical = true`** (`mean_abs_diff = 0.0`, `max_diff = 0`), PBR VRAM transitions `0.00 MB -> 222.10 MB -> 0.00 MB`.
- **Visual parity & active material counts:**
  - Q2RE `base1` `r_pbr 2` vs `r_pbr 0`: GL `mean_abs_diff = 14.78` (`225` heuristic materials, `3` probes, `sky_ibl=1`) | VK `mean_abs_diff = 14.26` (`351` heuristic materials, `3` probes, `sky_ibl=1`).
  - Q2RE `base1` `r_pbr 1 + r_parallax 2` (137-texture synthetic authored `.mat` + `_n`/`_h`/`_orm` pack): GL `mean_abs_diff = 14.69` (`35` visible authored materials, `5.83 MB` VRAM) | VK `mean_abs_diff = 15.41` (`137` authored materials, `22.83 MB` VRAM), matching 3D beveled panels, rivets, and POM self-shadowing across both backends.
  - Q2RE `base1` debug views (`r_pbr_debug 2` world normals, `r_pbr_debug 6` skybox IBL + box-parallax probes): visually verified identical between OpenGL and Vulkan.
  - Quake 1 `e1m1` `r_pbr 2` vs `r_pbr 0`: GL `mean_abs_diff = 3.96` (`47/47` heuristic materials, `1` probe, `10.69 MB` VRAM) | VK `mean_abs_diff = 3.93` (`47/47` heuristic materials, `1` probe, `10.82 MB` VRAM), `q1_pbr2_gl_vs_vk mean_abs_diff = 2.63`.
  - Win32 x86 classic `q2` `base1` `r_pbr 2`: GL `94` heuristic materials, `2` probes, `11.51 MB` PBR VRAM; VK `185` heuristic materials, `2` probes, `16.04 MB` PBR VRAM — well within 32-bit VA budgets thanks to the `max_dim = 256` synthesis cap.

## 4. `PERF-01` GPU / CPU Timings (`q2re` `base1`, `1280×720`, RTX 4060 Laptop GPU)

| Mode | OpenGL CPU (median) | OpenGL GPU (median) | OpenGL PBR VRAM | Vulkan CPU (median) | Vulkan GPU (median) | Vulkan PBR VRAM |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `r_pbr 0` (Off / Legacy) | `1.835 ms` | `0.755 ms` | `0 B` | `0.776 ms` | `0.939 ms` | `0 B` |
| `r_pbr 1 + r_parallax 1` (Authored Pack) | `1.343 ms` | `1.304 ms` | `5.83 MB` | `0.982 ms` | `1.436 ms` | `22.83 MB` |
| `r_pbr 2 + r_parallax 1` (Heuristic Stock) | `1.275 ms` | `1.393 ms` | `137.66 MB` | `1.361 ms` | `1.619 ms` | `222.10 MB` |

All modes stay comfortably under `1.7 ms` GPU frame time at `1280×720` (`> 600 FPS` GPU headroom) with `0 B` overhead when `r_pbr 0`.
