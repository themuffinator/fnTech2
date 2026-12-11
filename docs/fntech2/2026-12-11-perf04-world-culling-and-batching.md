# PERF-04 — World BSP visibility culling, indexed static geometry, material sorting, and per-batch dlights

- **Date:** 2026-12-11
- **Status:** Closed (`PERF-04`)
- **Host:** Windows 11 (x64 & x86), NVIDIA GeForce RTX 4060 Laptop GPU (Vulkan 1.4) and Intel Iris Xe Graphics (OpenGL 4.6)
- **Builds verified:** `meson/build/win64-dev` (`10/10` Meson tests) and `meson/build/win32-dev` (`-Dwerror=true`, `10/10` Meson tests)
- **Machine-readable companion:** [`2026-12-11-perf04-world-culling-and-batching.json`](2026-12-11-perf04-world-culling-and-batching.json)

## Summary of changes

### Vulkan (`src/rend_vk/vk_world.c`, `vk_shadow.{h,c}`, `vk_debug.c`)
1. **Indexed static BSP geometry & sorted material table**:
   - `VK_World_BuildMesh` emits `face->numsurfedges` unique static vertices per face instead of expanded `(numsurfedges - 2) * 3` triangle soup (`110,991 -> 69,287` vertices on `q2re base1`, `-37.6%` vertex VRAM footprint), deduplicates `(descriptor_set, batch_flags, vertex_flags)` via an open-addressed hash table, and sorts `materials[]` once at map load by `(pipeline_class, vertex_flags, flags, descriptor_set)`.
   - Per-frame persistently mapped `uint32_t` visible index buffers (`frame->index_buffer`, suballocated from `vk_alloc`'s host-visible slab with zero extra `vkAllocateMemory` calls) feed `vkCmdBindIndexBuffer` + `vkCmdDrawIndexed` for sky portals, opaque world runs, bloom emission, and transparent runs (retiring the separate `sky_portal_vertex_buffer` copy).
2. **Full BSP PVS + `fd->areabits` + frustum culling & per-face dlight splitting**:
   - Implemented `VK_World_SetupFrustum`, `VK_World_MarkLeaves` (honoring `gl_novis` and `gl_lockpvs` with two-cluster `vieworg ± 16z` PVS merging), `VK_World_MarkLights` (clamped to `MAX_DLIGHTS`, spotlight `dl->sphere` radius, frustum-culled, PVS-pruned), and front-to-back `VK_World_WalkNode_r` (honoring `gl_cull_nodes` and `fd->areabits`).
   - Split visible faces per material into `unlit` (staying on `pipeline_fast_lit*` / `pipeline_fast_lit_no_fog*` whenever no directional sun is active) and `lit` (using `pipeline_opaque`), so a single local dynamic light no longer ejects 100% of world batches from fast-lit pipelines.
   - Culled transparent world faces by PVS + areabits + frustum *before* back-to-front `qsort`, coalescing adjacent visible alpha runs with matching materials.
   - Moved `VK_World_UpdateLightmapStyles` after `VK_World_BuildVisibleLists` using per-face `mface_t::stylecache` so off-screen animated lightmap faces skip CPU blending and staging uploads until they enter view.
   - Cached `has_bloom_emission_map` / per-frame `visible_bloom_emission` (O(1) `VK_World_HasBloomEmission`) and cached `texinfo_handles` / `texinfo_descriptor_sets` / `texinfo_inv_sizes` for O(1) `VK_World_GetFaceShadowMaterial` (eliminating per-face `VK_UI_RegisterImage` calls).
   - Fixed `VK_Debug_EmitPerfJson` triangle counting to accumulate per-draw `prim_verts` across mixed indexed and non-indexed domains.

### OpenGL (`inc/common/bsp.h`, `src/refresh/surf.c`, `tess.c`, `world.c`, `mesh.c`)
1. **Collision-free material buckets & pre-built static world indices**:
   - Replaced the 256-bucket 1-byte MD4 XOR `mface_t::hash` with a dense, collision-free `uint32_t` material-bucket ID assigned via `hash_map_t` over `(image, lightmap, statebits)` at map load, tracked via an `O(active)` `faces_active[]` list in `tess.c` (eliminating 256-slot clear/scan loops on every world and bmodel draw).
   - Pre-built `gl_static.world.indices` (`mface_t::firstindex`) at map load so `GL_DrawFace` copies pre-computed fan indices via `memcpy` instead of triangulating every face on CPU each frame.
2. **Clamped & culled dynamic light marking + lightgrid-first `GL_LightPointEx`**:
   - Clamped `GL_MarkLights` / `GL_TransformLights` to `MAX_DLIGHTS`, switched to `GL_DlightCullRadius` (spotlight `dl->sphere`), frustum-culled and PVS-pruned world light marking, and AABB/sphere-culled bmodel light marking.
   - Added `GL_LightPointEx(origin, color, need_ground_point)` so `GL_R_LightPoint` and non-planar-shadow entities (`RF_WEAPONMODEL`, `RF_TRANSLUCENT`, `RF_NOSHADOW`, or `gl_shadows 0`) sample the BSPX lightgrid first and skip full BSP + bmodel raytraces on hit.

## Measured verification

| Workload (1280×720 windowed) | Before (`PERF-02`/`03`) | After (`PERF-04`) | Improvement |
| --- | --- | --- | --- |
| `q2re base1` Vulkan Win64 (RTX 4060) | `5,287` world draws (`5,380` total), `gpu_med=2.639 ms`, `cpu_record≈3.8 ms` | **`40` world draws** (`129–130` total), **`gpu_med=1.813 ms`** (`gpu_world=0.919 ms`), **`cpu_record=0.461–0.530 ms`**, `vk_allocs=9` | **132× fewer world draws**, **-31.3% GPU**, **~7× faster recording** |
| `q2re base1` Vulkan culling check (`gl_novis 0` vs `gl_novis 1 + gl_cull_nodes 0`) | `198` world draws, `cpu_world=9.836 ms`, `gpu_world=2.399 ms`, `92,856` tris | **`40` world draws**, **`cpu_world=3.481 ms`**, **`gpu_world=1.240 ms`**, `73,037` tris | **4.95× fewer world draws**, **2.83× faster `cpu_world`**, **1.93× faster `gpu_world`** |
| `q2re mgu2m2` Vulkan Win64 (RTX 4060) | `9,637` world draws | **`78` world draws**, **`gpu_med=0.325–0.339 ms`**, **`gpu_world=0.053 ms`**, `cpu_med=1.736 ms` | **123.6× fewer world draws** |
| `q2 base1` Vulkan Win32 x86 (RTX 4060) | `2,952` total draws, `cpu_med=0.580 ms`, `gpu_med=0.167 ms` | **`32` world draws** (`67` total), **`cpu_med=0.446 ms`**, **`gpu_med=0.130 ms`** (`gpu_world=0.025 ms`), `vk_allocs=3–4` | **44× fewer total draws**, **-23.1% CPU**, **-22.2% GPU** |
| `q2re base1` OpenGL Win64 (Iris Xe) | `61` draws | **`58` draws**, `0` GL errors, `gpu_med=2.441 ms` | Collision-free material buckets, static index copy |
| `q2 base1` OpenGL Win32 x86 (Iris Xe) | `68` draws, `cpu_med=1.171 ms`, `gpu_med=0.460 ms` | **`65` draws**, **`cpu_med=0.492 ms`**, **`gpu_med=0.394 ms`**, `0` GL errors | **2.38× faster CPU**, **-14.3% GPU** |

- **Validation & parity:** `0` Vulkan validation VUIDs (`VK_LAYER_KHRONOS_validation` on Win64 `q2re base1` and Win32 `q2 base1`), `0` GL errors (`gl_showerrors 2`), `0` `queue_wait_idles`/`device_wait_idles`, and pixel-matched paired OpenGL/Vulkan screenshots verified across `q2re base1`, `q2re mgu2m2`, and `q2 base1`.
