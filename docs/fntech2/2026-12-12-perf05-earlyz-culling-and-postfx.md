# PERF-05 — Hardware Early-Z restoration, backface culling, depth pre-pass evaluation, and post-processing bandwidth cuts

- **Date:** 2026-12-12
- **Status:** Closed (`PERF-05`)
- **Host:** Windows 11 (x64 & x86), NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan 1.4) and Intel(R) Iris(R) Xe Graphics (Vulkan 1.3 & OpenGL 4.6)
- **Builds verified:** `meson/build/win64-dev` (`10/10` Meson tests) and `meson/build/win32-dev` (`-Dwerror=true`, `10/10` Meson tests)
- **Machine-readable companion:** [`2026-12-12-perf05-earlyz-culling-and-postfx.json`](2026-12-12-perf05-earlyz-culling-and-postfx.json)

## Summary of changes

### Vulkan Early-Z, backface culling, sky order, and opt-in depth pre-pass (`src/rend_vk/shaders/`, `scripts/gen_vk_shaders.py`, `vk_world.c`, `vk_entity.c`)
1. **Zero-`discard` opaque shaders & dedicated cutout pipelines**:
   - Added `VK_WORLD_NO_DISCARD` (`vk_world_shadow.frag`) and `VK_ENTITY_OPAQUE_NO_DISCARD` (`vk_entity.frag`) so all opaque world (`pipeline_opaque`, `pipeline_fast_lit*`, `pipeline_texture_replace*`, `pipeline_sky_portal`) and opaque entity (`pipeline_opaque`, `pipeline_depthhack_opaque`, `pipeline_gpu_bmodel*`) SPIR-V fragment shaders emit **0 `OpKill` / `OpTerminateInvocation` / `OpDemoteToHelperInvocation` instructions**, restoring hardware Early-Z / Hi-Z rejection.
   - Split alpha-tested cutouts onto dedicated discard-capable pipelines (`pipeline_cutout` in `vk_world.c`, `VK_ENTITY_BLEND_OPAQUE_ALPHATEST` / `pipeline_opaque_alphatest` / `pipeline_depthhack_opaque_alphatest` / `pipeline_gpu_bmodel_alphatest` in `vk_entity.c`), splitting dynamic entity batch coalescing on `VK_ENTITY_VERTEX_ALPHATEST`.
2. **Backface culling (`r_vk_cull_opaque`, default `1`, rollback `0`)**:
   - Enabled `VK_CULL_MODE_FRONT_BIT` (exact backface cull under Vulkan's negative-height viewport with `VK_FRONT_FACE_COUNTER_CLOCKWISE`) across opaque world, `fast_lit*`, `texture_replace*`, `sky_portal`, `depth_prepass`, and non-depthhack opaque alias/bmodel entity pipelines. Kept `VK_CULL_MODE_NONE` for depthhack/left-handed view weapons, sprites, particles, beams, cutouts, translucent/additive passes, outlines, and planar shadows.
3. **Sky portals deferred after opaque world geometry**:
   - Moved `VK_World_RecordOpaque`'s sky portal draws after all opaque world draws so occluded sky pixels are rejected by hardware Early-Z.
4. **Opt-in opaque depth pre-pass (`r_depth_prepass`, default `0`, `CVAR_ARCHIVE`) & Reverse-Z evaluation**:
   - Added vertex-only (`stageCount = 1`) `pipeline_depth_prepass` in `vk_world.c` writing opaque world depth before color shading when `r_depth_prepass 1`.
   - **Depth pre-pass decision (kept opt-in default `0`):** On fragment-bound Intel Iris Xe, `r_depth_prepass 1` cut `world_opaque` GPU time by `-10%` to `-14%` (`q2re base1` `4.097 -> 3.585 ms`, `scene` `7.438 -> 6.752 ms`, `gpu_p25` `8.608 -> 8.015 ms`; `mgu2m2` `gpu` `1.318 -> 1.260 ms`). On NVIDIA RTX 4060, `r_depth_prepass 1` improved heavy `q2re base1` (`1.378 -> 1.250 ms`, `world_opaque` `0.441 -> 0.384 ms`), but on lighter / draw-bound maps (`q2 base1` `67 -> 99` draws, `0.149 -> 0.153 ms`) extra CPU recording overhead cancels or slightly exceeds GPU savings. Keeping `r_depth_prepass 0` by default preserves low draw-call overhead everywhere while giving iGPU users an immediate opt-in win.
   - **Reverse-Z evaluation (deferred):** Standard `D32_SFLOAT_S8_UINT` / `D24_UNORM_S8_UINT` already provides sub-millimeter precision across Quake II's modest `znear=2..4`, `zfar=4096..8192` range without Z-fighting. Converting to Reverse-Z would require inverting every depth compare/clear, bias sign, `depth_hack` weapon depth range, DOF/bloom depth reconstruction, and `GL_ARB_clip_control` fallback paths across GL and VK for zero measurable FPS gain; deferred cleanly.

### Vulkan post-processing & MSAA bandwidth cuts (`vk_local.h`, `vk_main.c`, `vk_postprocess.c`, `vk_debug.c`, `vk_postprocess.frag`)
1. **Direct offscreen scene sampling (`r_vk_direct_scene_sample`, default `1`, rollback `0`)**:
   - Samples `linear_scene_image` directly in final post-processing when auto-exposure mip reduction is inactive, eliminating full-resolution `VK_SceneCopy_Record` / `VK_LinearSceneCopy_Record` copies on default frames.
2. **Optional MRT bloom emission (`r_vk_bloom_mrt`, default `1`, rollback `0`)**:
   - Enabled `independentBlend` on logical device creation (`ctx->independent_blend_supported`) and added a 2nd color attachment (`bloom_emission_image`) to the single-sample `scene_render_pass` / `scene_load_render_pass`, retiring the 2nd full-resolution `bloom_extract_render_pass` geometry replay (`-10%` to `-18%` total draws on `q2re base1` and `mgu2m2`).
   - Reused `apply_fog`'s single multiplicative attenuation factor inside `vk_world_shadow.frag` and `vk_entity.frag` (zero duplicate global/height fog exponentials) and reused the single `glow_sampler` fetch across diffuse and MRT emission.
3. **Merged final postprocess + 2D UI pass, `DONT_CARE` / transient MSAA ops, shader cleanup, and batched barriers**:
   - Merged `VK_UI_Record` into `final_postprocess` / `crt_postprocess` (`presentation_load_render_pass`, fixing `final_info.renderArea.extent = ctx->swapchain.extent`), changed `presentation_load_render_pass` color `loadOp` to `LOAD_OP_DONT_CARE` (`initialLayout = UNDEFINED`) and unused depth/stencil to `LOAD_OP_DONT_CARE` / `STORE_OP_DONT_CARE`, and changed `presentation_overlay_render_pass` depth `storeOp` to `STORE_OP_DONT_CARE`.
   - Added `VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT` on `msaa_color_image` / `msaa_depth_image` and `STORE_OP_DONT_CARE` on resolved MSAA attachments in `scene_no_depth_resolve_render_pass`.
   - Removed the wasted unconditional `texture(bloom_sampler, tc)` fetch in `vk_postprocess.frag` when multi-level bloom overwrites it; verified `vk_dof.frag` already uses a 5-pass optical bokeh pipeline with no per-pixel center-depth fetch; batched adjacent `vkCmdPipelineBarrier` calls via `VK_MakeColorImageBarrier`.

### OpenGL ordering, lazy post-processing allocations, and packed vertex strides (`src/refresh/gl.h`, `texture.c`, `main.c`, `tess.c`, `mesh.c`)
1. **3-pass front-to-back opaque ordering**:
   - `GL_DrawSolidFaces` (`tess.c`) walks `faces_active[]` in BSP front-to-back first-seen bucket order across three passes: (1) pure opaque walls (`!(GLS_SKY_MASK | GLS_ALPHATEST_ENABLE)`), (2) alpha-tested cutouts (`GLS_ALPHATEST_ENABLE`), and (3) deferred sky portals (`GLS_SKY_MASK`).
2. **Lazy postfx textures & static exposure FBOs**:
   - Allocated `TEXNUM_PP_REFRACT` lazily only when `refract_active` (with on-demand fallback in `GL_UpdateRefractionTexture`) and `TEXNUM_PP_BLOOM_MIP` lazily only when `gl_bloom_levels > 1`.
   - Replaced single `FBO_EXPOSURE` + per-frame `qglFramebufferTexture2D` re-attachment with two static FBOs (`FBO_EXPOSURE_0`, `FBO_EXPOSURE_1`).
3. **Packed vertex strides**:
   - Reduced `VA_3D` `VERTEX_SIZE` from `12 -> 11` floats (`48 -> 44` B), `VA_MESH_SHADE` from `12 -> 7` floats (`48 -> 28` B), and `VA_MESH_FLAT` from `8 -> 6` floats (`32 -> 24` B).

## Measured verification

### Vulkan & OpenGL before/after (`1280×720` windowed, `r_vsync 0`, `r_maxfps 0`)

| Workload | Before (`PERF-04` / `all_off`) | After (`PERF-05` default) | Opt-in `r_depth_prepass 1` | Delta (`PERF-05` default vs. before) |
| --- | --- | --- | --- | --- |
| `q2re base1` Vulkan Win64 (RTX 4060) | `PERF-04`: `gpu=1.813 ms`, `wo=0.919 ms`, `draws=129` (`wd=40`); `legacy pf=0.052 ms` | **`gpu=1.378 ms`** (`p25=1.029 ms`), **`wo=0.441 ms`**, `en=0.058 ms`, `sc=0.504 ms`, **`pf=0.041 ms`**, **`draws=106` (`wd=36`)** | **`gpu=1.250 ms`** (`p25=0.972 ms`), **`wo=0.384 ms`**, `sc=0.447 ms`, `draws=142` | **-24.0% GPU**, **-52.0% `world_opaque`**, **-21.2% `postfx`**, **-17.8% draws** |
| `q2re mgu2m2` Vulkan Win64 (RTX 4060) | `PERF-04`: `gpu=0.325 ms`, `wd=78`; `all_off`: `cpu=3.003 ms`, `gpu=0.304 ms`, `sc=0.097 ms`, `pf=0.050 ms`, `draws=689` | **`cpu=2.076 ms`**, **`gpu=0.282 ms`** (`p25=0.257 ms`), `sc=0.088 ms`, **`pf=0.041 ms`**, **`draws=603` (`wd=69`)** | `gpu=0.276 ms`, `wo=0.045 ms`, `draws=756` | **-13.2% GPU vs `PERF-04`** (**-7.2% vs `all_off`**), **-18.0% `postfx`**, **-86 draws (-12.5%)** |
| `q2re mgu2m2` Vulkan Win64 (Iris Xe) | `all_off`: `cpu=4.539 ms`, `gpu=1.510 ms` (`p25=1.365 ms`), `sc=1.127 ms`, `pf=0.265 ms`, `draws=690` | **`cpu=2.752 ms`**, **`gpu=1.311 ms`** (`p25=1.226 ms`), **`sc=0.989 ms`**, **`pf=0.228 ms`**, **`draws=604`** | **`gpu=1.260 ms`** (`p25=1.132 ms`), **`wo=0.312 ms`**, `sc=0.953 ms` | **-39.4% CPU**, **-13.2% GPU**, **-12.2% scene**, **-14.0% `postfx`**, **-12.5% draws** |
| `q2re base1` Vulkan Win64 (Iris Xe) | `all_off`: `en=2.921 ms`, `wo=4.029 ms`, `sc=7.295 ms`, `draws=130` | **`en=2.395 ms`**, `sc=7.273 ms`, **`draws=107`** | **`wo=3.585 ms`**, **`sc=6.752 ms`**, **`gpu_p25=8.015 ms`** | **-18.0% `entities`**, **-17.7% draws** (`r_depth_prepass 1`: **-11.0% `wo`**, **-7.4% `scene`**) |
| `q2 base1` Vulkan Win32 x86 (RTX 4060) | `all_off`: `gpu=0.175 ms` (`p25=0.149 ms`), `pf=0.051 ms`, `draws=68` | `cull+direct`: **`gpu=0.149 ms` (`p25=0.122 ms`)**, **`pf=0.039 ms`**; default `all_on`: `pf=0.041 ms`, `draws=67` | `gpu=0.153 ms`, `draws=99` | **-19.6% `postfx`** (`-14.9%` GPU with `r_vk_bloom_mrt 0` on zero-glow classic `q2`) |
| `q2re base1` OpenGL Win64 (Iris Xe) | `PERF-04`: `gpu=2.441 ms`, `draws=58` | **`gpu=2.280 ms`** (`p10=2.094 ms`), `draws=58`, `0` GL errors (incl. `gl_hdr 1 + gl_hdr_auto_exposure 1 + gl_bloom_levels 4`) | N/A | **-6.6% GPU**, `0` GL errors, packed `VA_3D`/`VA_MESH` + static exposure FBOs |
| `q2re mgu2m2` OpenGL Win64 (Iris Xe) | Lazy `TEXNUM_PP_REFRACT` + 3-pass solid ordering | **`gpu=0.885 ms`** (`p25=0.826 ms`), `wo=0.176 ms`, `pf=0.165 ms`, `0` GL errors | N/A | Clean lazy refraction + packed strides |
| `q2 base1` OpenGL Win32 x86 (Iris Xe) | `gl_dotshading 1` & `0` packed mesh paths | **`gpu=0.444 ms`** (`p25=0.406 ms`), `draws=65`, `0` GL errors (`gl_dotshading 0`: `0.462 ms`, `0` GL errors) | N/A | Packed `VA_MESH_SHADE` (`7`f) & `VA_MESH_FLAT` (`6`f) verified |

### Validation, rollbacks, and screenshot parity
- **Vulkan validation (`VK_LAYER_KHRONOS_validation`):** `0` VUIDs across all 12 tested configurations (`q2re base1` default, full rollback `r_vk_bloom_mrt 0 + r_vk_direct_scene_sample 0 + r_vk_cull_opaque 0`, MSAA 4×, HDR + auto-exposure, `r_depth_prepass 1`, `r_crtmode 1`, `vk_bloom 0`, `mgu2m2` water refraction, `mgu2m2` MSAA 4×, `r_dof 1`, MSAA 4× + `r_dof 1`, and Win32 `q2 base1`).
- **Stalls & GL errors:** `0` steady-state `queue_wait_idles` / `device_wait_idles`, `0` OpenGL errors under `gl_showerrors 2`.
- **Clean HUD-only screenshot parity:**
  - `q2 base1` Win32 Vulkan `PERF-05` vs. legacy rollback: `MAE = 0.068`, `p99 = 1.0`.
  - `q2 base1` Win32 Vulkan vs. OpenGL: `MAE = 0.345`, `p99 = 8.0`.
  - `q2re mgu2m2` Vulkan `PERF-05` vs. legacy rollback: `MAE = 0.639` (animated objective typewriter text).
  - `q2re base1` Vulkan `PERF-05` vs. `r_depth_prepass 1`: `MAE = 1.173`; vs. legacy rollback: `MAE = 2.442` (animated drop-pod strobe phase); visually identical across sky portal, bloom, shadows, walls, view weapon, and merged HUD.
- **Unrelated pre-existing issue observed during inspection:** On `q2re mgu2m2`, `src/rend_vk/` does not yet apply `SURF_N64_UV` `0.5×` UV scaling (present in OpenGL `src/refresh/surf.c:689-692`), causing N64-UV doors to tile 2× in Vulkan relative to OpenGL (tracked outside `PERF-05` for `REND-05`).
