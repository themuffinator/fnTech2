# 2026-12-13 — PERF-08 Texture Pipeline, Native GPU BC1–BC7 DDS & Compute Lightstyles

> **Development status:** This record captures measured Windows x64 and x86 verification for `PERF-08` against the `0.1.0` development tree. See [`COMPATIBILITY.md`](COMPATIBILITY.md) for overall profile status.

## Summary

`PERF-08` eliminates per-frame CPU lightmap recomposition and upload churn on modern OpenGL and Vulkan paths, adds native GPU BC1–BC7 `.dds` passthrough preserving pre-authored mip chains, consolidates duplicate image decoding onto shared `R_ImageCodec`, and eliminates fresh-image `vkDeviceWaitIdle` stalls:

1. **GPU Compute Lightstyles (`r_gpu_lightstyles 1`, rollback `0`):**
   - **OpenGL (`src/refresh/surf.c`):** Uploaded immutable per-face lightstyle luxels + face descriptors into static SSBOs and dispatched a GLSL 430 compute shader (`GL_GpuLm`) writing updated 8×8 lightmap atlas tiles directly via `imageStore` (`RGBA8` / `RGBA16F`), eliminating CPU `update_dynamic_lightmap` and runtime `glTexSubImage2D` lightmap uploads (`16,330` faces, `4,258` animated faces, `1,425,367` luxels on `q2re base1`).
   - **Vulkan (`src/rend_vk/vk_world.c`, `src/rend_vk/shaders/vk_lightmap_compose.comp`):** Uploaded static style luxels to device-local SSBOs, allocated the lightmap atlas with `VK_IMAGE_USAGE_STORAGE_BIT` (`VK_UI_RegisterLightmapAtlas`, falling back cleanly to `VK_UI_RegisterRawImageRGBA16F` / `VK_UI_RegisterRawImage` when compute pipelines are unavailable), and dispatched `VK_World_RecordLightmapCompute` inline in the frame command buffer with `SHADER_READ -> GENERAL -> SHADER_READ` barriers and zero staging copies.
2. **Native GPU BC1–BC7 `.dds` Passthrough & Codec Consolidation (`src/renderer/dds.c`, `src/renderer/image_codec.c`, `src/refresh/images.c`, `src/refresh/texture.c`, `src/rend_vk/vk_ui.c`):**
   - Extended `src/renderer/dds.c` to parse legacy DXT1/DXT3/DXT5 and DX10 BC1–BC7 headers, validate block-aligned mip chains, and upload compressed blocks directly via `glCompressedTexImage2D` (OpenGL, gated on `QGL_CAP_COMPRESSED_S3TC` / `RGTC` / `BPTC`) and `VK_FORMAT_BC*` (Vulkan, gated on `textureCompressionBC`), retaining CPU decode fallback when hardware lacks BCn support.
   - Consolidated OpenGL PNG/JPG/TGA decoding onto shared `R_ImageCodec` (`src/renderer/image_codec.c`), cached negative glowmap VFS probes, and eliminated fresh-image `vkDeviceWaitIdle` in `VK_UI_SetImagePixels`.

## Verification Evidence

- **Pixel Parity (`r_gpu_lightstyles 1` vs. `r_gpu_lightstyles 0` rollback, `q2re base1` `1280x720`):**
  - OpenGL (`Intel Iris Xe`): `MAE = 0.72` (animated lightstyles live in scene), `0` GL errors (`gl_showerrors 2`).
  - Vulkan (`NVIDIA RTX 4060`): `MAE = 0.047`, `0` Vulkan validation errors/warnings (`VK_LAYER_KHRONOS_validation`).
- **Automated Unit & Contract Tests:**
  - `renderer_tests` (BC1–BC7 DDS header/mip validation, malformed truncation rejection, codec parity), `20 / 20` Win64 & `20 / 20` Win32 Meson tests (`-Dwerror=true`), `91 / 91` `pytest`, and `79` SPIR-V modules validated.
- **Steady-State Wait-Idles:**
  - `q2re mine1` and `mgu2m2` Vulkan steady-state `queue_wait_idles`: `2 -> 0` (eliminated across all 12 `PERF-01` benchmark cases).

## Rollback & Fallbacks

- `r_gpu_lightstyles 0`: exact CPU lightmap compositing fallback on both OpenGL and Vulkan.
- Hardware lacking `QGL_CAP_COMPRESSED_*` / Vulkan `textureCompressionBC`: automatic software BC decode fallback in `dds.c`.
