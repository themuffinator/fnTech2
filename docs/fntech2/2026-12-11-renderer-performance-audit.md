# 2026-12-11 — Renderer GPU utilization, CPU bottleneck & optimization audit

Machine-readable companion:
[`2026-12-11-renderer-performance-audit.json`](2026-12-11-renderer-performance-audit.json).

## Summary

Static source-level audit (`Source` evidence) of fnTech2 `0.1.0` at commit
`4f837f738e36bf7a6c86552c63ca2e57c3f92c64` across the **OpenGL backend**
(`src/refresh/`), **Vulkan backend and 29 GLSL shaders** (`src/rend_vk/`,
`src/rend_vk/shaders/`), **shared renderer & shadow frontend**
(`src/renderer/`, `inc/renderer/`), **client scene submission**
(`src/client/view.c`, `src/client/entities.c`, `src/client/effects.c`), and
**platform presentation/vsync drivers** (`src/windows/wgl.c`,
`src/unix/video/sdl.c`, `src/unix/video/x11.c`, `src/unix/video/wayland.c`).

Observed code facts are recorded separately from projected performance impact.
No runtime benchmarks were collected in this audit; repeatable GPU/CPU
frame-time baselines and declared budgets are planned under
[`PERF-01`](roadmap/renderer-performance.md#perf-task-evidence-and-acceptance).
All optimization recommendations are planned into
[`roadmap/renderer-performance.md`](roadmap/renderer-performance.md) and
[`roadmap/rendering.md`](roadmap/rendering.md), including clean-room GPU-driven
and CPU-offloading techniques inspired by
[Ironwail](https://github.com/andrei-drexler/ironwail) (GPL-2.0-or-later,
architectural reference only).

## Critical findings (active under default settings)

Default cvars enable `gl_shaders 1`, `gl_per_pixel_lighting 1`,
`r_shadowmaps 1` (6 lights, 512 px, PCF), `gl_shadows 2`, `gl_bloom 1` /
`vk_bloom 1`, `gl_color_correction 1`, `r_dof 1`, `gl_warp_refraction 0.1`,
`gl_debug_markers 1`, `vk_md2_gpu_lerp 1`, and `vk_md5_gpu_skinning 1`. Under
these defaults, ten structural bottlenecks dominate CPU and GPU cost:

| Severity | Subsystem | Observed code fact | Planned owner |
| --- | --- | --- | --- |
| **Critical** | Vulkan world (`src/rend_vk/vk_world.c`) | Registers `gl_novis`, `gl_lockpvs`, and `gl_cull_nodes` (`3302-3310`) but never reads them and ignores `fd->areabits`. `VK_World_BuildMesh` (`2618-2819`) expands every BSP face into non-indexed triangles in raw file order (no material sorting); `VK_World_RecordOpaque` (`4261-4355`) draws 100% of the map every frame. Any single active dlight/sun drops every opaque world batch off `fast_lit` onto the full uber-shader (`4234-4330`). | `PERF-04` |
| **Critical** | Vulkan lightmap & raw upload sync (`src/rend_vk/vk_world.c`, `vk_ui.c`) | `VK_World_UpdateLightmapStyles` (`vk_world.c:2110-2237`) updates flickering lightstyles (~10 Hz) through `VK_UI_UpdateImageRGBASubRect` -> `VK_UI_EndImmediate` (`vk_ui.c:1098-1124`), allocating a fresh staging buffer + one-time command buffer and calling **`vkQueueWaitIdle` mid-frame**, collapsing 2-frame pipelining. Raw cinematics (`VK_UI_UpdateRawPic`) hit the same stall every video frame. | `PERF-02`, `PERF-08` |
| **Critical** | OpenGL stale `surf->dlightbits` (`src/refresh/tess.c`, `world.c`, `surf.c`) | In per-pixel lighting mode (`gl_per_pixel_lighting 1`), `GL_PushLights` (`surf.c:300`) skips clearing `dlightframe`, while `GL_DrawFace` (`tess.c:840`) unconditionally ORs `surf->dlightbits` without checking `surf->dlightframe == glr.dlightframe`. Surfaces permanently accumulate stale dlight bits, forcing `GLS_DYNAMIC_LIGHTS`, UBO churn, and fragment dlight loops even after lights expire. | `PERF-02` |
| **Critical** | Hardware Early-Z & culling disabled (`vk_world_shadow.frag`, `vk_entity.frag`, `vk_world.c`, `vk_entity.c`, `tess.c`) | Vulkan's general `vk_world_shadow.frag:465` and `vk_entity.frag:442-455` emit `discard` on opaque geometry while running with `VK_CULL_MODE_NONE` (`vk_world.c:3545-3612`, `vk_entity.c:8088`) and zero depth pre-pass. OpenGL's 256-bucket MD4 face hash (`surf.c:862-883`, `tess.c:855-859`) scrambles global front-to-back traversal order and fragments batches on collisions. | `PERF-04`, `PERF-05` |
| **Critical** | Redundant default `gl_shadows 2` CPU planar shadows (`mesh.c`, `vk_entity.c`) | Default `gl_shadows 2` runs full CPU `GL_LightPoint` / `VK_World_GroundPoint` traces **before frustum culling** and CPU-skins/lerps MD2/MD3/MD5 planar shadows every frame—even for frustum-culled entities and even while `r_shadowmaps 1` and GPU skinning/lerp are active (`mesh.c:565-614, 662-703, 1276`; `vk_entity.c:6635-7112, 9565-9613`). | `PERF-06` |
| **Critical** | Per-shadow-view CPU geometry rebuilding (`shadow.c`, `vk_shadow.c`, `shadow_frontend.c`) | Despite static BSP and MD2/MD3/MD5 buffers already residing in GPU VRAM, both `GL_Shadow_DrawWorldDepth` / `GL_Shadow_DrawSkeletalCaster` (`shadow.c:755-1545`) and `VK_Shadow_RenderView` (`vk_shadow.c:2270-3471`) CPU-tessellate world faces and CPU-skin/lerp models into unindexed triangle soup for every dirty shadow view, with `GLS_CULL_DISABLE` / `VK_CULL_MODE_NONE`. OpenGL also switches programs twice per individual alpha-tested face (`shadow.c:855-886`) and keeps 100% duplicate CPU copies of model VBO/EBOs (`models.c:1493-1535`). | `PERF-06` |
| **Critical** | Brute-force 64-dlight loops & shadow sampling ALU (`shader.c`, `vk_world_shadow.frag`, `vk_entity.frag`) | Both backends iterate up to `MAX_DLIGHTS = 64` per pixel with no spatial light clustering. OpenGL lacks hardware `sampler2DArrayShadow` (`shadow.c:600-604`) and compiles all 4 filter modes into one monolithic shader (`shader.c:139-257`); Vulkan keeps an unhoisted 5-way `switch (pool)` inside its 12-tap PCF / 24-tap PCSS loops (`vk_world_shadow.frag:80-171`). Both compute left-associative `m_proj * m_view * pos` per vertex and use `pow(x, 2.0)` instead of `x * x`. | `PERF-07` |
| **Critical** | Single-sampled GL `FBO_SCENE` vs. MSAA (`#25`) & VK bloom pass explosion (`main.c`, `texture.c`, `vk_main.c`, `vk_postprocess.c`) | OpenGL binds single-sampled `FBO_SCENE` (`texture.c:1683-1765`) whenever `gl_bloom 1` or `gl_color_correction 1` is on (default), discarding 3D MSAA while still paying MRT bloom writes. Vulkan `vk_bloom 1` runs 7–10+ passes including a full-res 2nd geometry replay (`bloom_extract_render_pass`), full-res `vkCmdCopyImage`, `LOAD_OP_LOAD` final composite, and a separate UI pass that clears/stores unused `presentation_depth`. | `REND-03`, `PERF-05` |
| **High** | Streaming upload churn, zero `VkPipelineCache`, zero VRAM suballocator (`tess.c`, `shader.c`, `vk_*.c`) | OpenGL issues variable-size `qglBufferData(..., GL_STREAM_DRAW)` per draw (`tess.c:593, 626`) and non-orphaned `qglBufferSubData(0, ...)` on monolithic 688 B `Uniforms` and 5,136 B `DynamicLights` UBOs (`shader.c:1590, 1661`), with synchronous on-demand shader compiles (`shader.c:1364-1522`). Vulkan allocates 1 `VkDeviceMemory` per image/buffer (risking `maxMemoryAllocationCount`), passes `VK_NULL_HANDLE` to all ~88–147 `vkCreateGraphicsPipelines` calls, and calls `vkDeviceWaitIdle` on shadow pool grow/shrink (`vk_shadow.c:1855, 3181`). | `PERF-02`, `PERF-03` |
| **High** | Shadow frontend CPU rework, dual 21 MiB BSS, & texture decode bloat (`shadow_frontend.c`, `dds.c`, `vk_ui.c`) | `shadow_frontend_state_t` embeds `2048 × visrow_t` (~21 MiB per backend = **~42 MiB static BSS**), copies an 8.4 KiB `shadow_light_desc_t` onto the stack per view (`shadow_frontend.c:2180`), runs 16 `Q_strcasestr` scans per entity per frame (`1400-1441`), uses order-dependent `caster_hash` invalidated by `qsort` instability (`view.c:917`), and has no static/dynamic caster split, cube-face frustum culling, update budget, or distance LOD. Neither backend supports GPU BCn DDS textures (`dds.c:454-686` CPU-decodes BC1–BC3 to RGBA8 and drops pre-authored mips). | `PERF-06`, `PERF-08` |

## Detailed audit breakdown

### 1. OpenGL backend (`src/refresh/`)

- **Observed facts**:
  - **Streaming & UBOs**: `GL_LockArrays` (`tess.c:593`) and `GL_DrawIndexed` (`tess.c:626`) call variable-size `qglBufferData(..., GL_STREAM_DRAW)` per batch/draw; `GL_DrawFace` (`tess.c:825-832`) rebuilds fan-to-triangle indices on CPU every frame. `shader_load_uniforms` (`shader.c:1590`) and `shader_load_lights` (`shader.c:1661`) update offset `0` in-place via `qglBufferSubData` without orphaning or ring-buffering. `mesh.c:1146` orphans all 16,384 B (`256` joints) of `skeleton_buffer` regardless of `model->num_joints`.
  - **Shader compilation & FBO thrash**: `shader_init` precaches only `GLS_DEFAULT` (`shader.c:1866`); neither `GL_ARB_get_program_binary` nor `GL_KHR_parallel_shader_compile` is loaded (`qgl.c`). `shader_update_blur` (`shader.c:1797-1824`) synchronously deletes and recompiles Gaussian blur programs on any `render_height` or `gl_bloom_downscale` change. `GL_BindFramebuffer` (`main.c:1621-1624`) does not exclude `RDF_NOWORLDMODEL` from `postfx_enabled`, causing mixed world + 3D preview viewports to reallocate all 11 FBO textures and recompile blur shaders twice per frame.
  - **Shadow pass**: `GL_Shadow_RenderView` (`shadow.c:1668-1746`) calls synchronous `qglIsEnabled(GL_SCISSOR_TEST)`, binds/restores FBO per view, invalidates all cached GL state (`GL_Shadow_InvalidateState`), and calls `qglGenerateMipmap(GL_TEXTURE_2D_ARRAY)` over all `page_capacity` layers (`shadow.c:1770-1774`) into an `GL_RGBA16F` moment array (`shadow.c:609`, 2× the memory/bandwidth of `GL_RG16F`). A single shadow array ratchets resolution upward (`shadow.c:576-584`) and never shrinks back down.
  - **Entity & 2D paths**: `GL_ClassifyEntities` (`main.c:992-1039`) performs zero sorting by model/skin/shader. `RF_OUTLINE` calls `Cvar_FindVar("cl_player_outline_width")` per entity (`mesh.c:500`) and draws up to 4 passes; `RF_ITEM_COLORIZE` draws a 2nd full pass (`mesh.c:869-904`). `GL_DrawParticles` (`tess.c:59-139`) performs no frustum or behind-camera culling. `GL_R_UpdateRawPic` (`draw.c:370-374`) reallocates texture storage via `qglTexImage2D` every cinematic frame. `gl_debug_markers` defaults to `"1"` (`profile.c:89`), emitting per-entity `qglPushDebugGroup`/`qglPopDebugGroup` calls even for culled entities (`mesh.c:1242`).
  - **Vertex packing & VRAM**: `VA_3D` is 48 B/vert (8.3% padding), `VA_MESH_SHADE` is 48 B/vert (41.7% padding), `VA_MESH_FLAT` is 32 B/vert (25% padding). `TEXNUM_PP_REFRACT` (`texture.c:1716`) and `TEXNUM_PP_BLOOM_MIP` are allocated even when unused.
  - **Instrumentation (`profile.c`)**: Non-blocking 4-frame GPU query ring is sound, but shadow passes, opaque entities, skybox, flares, and 2D HUD have no GPU scopes; `GL_UploadLightmaps` collides on the same frame slot when bmodels draw; `GL_PushLights` (`surf.c:290`) calls `QueryPerformanceCounter`/`clock_gettime` twice *per visible face*; `GL_ProfileNowUsec` (`profile.c:57`) overflows `uint64_t` after ~21.35 days of Windows 10 MHz QPC uptime; adaptive `r_resolutionscale 2` (`main.c:554-565`) measures 1 ms integer CPU time instead of GPU time.

### 2. Vulkan backend & shaders (`src/rend_vk/`, `src/rend_vk/shaders/`)

- **Observed facts**:
  - **Device & memory management**: `VK_SelectPhysicalDevice` (`vk_main.c:1082-1094`) picks the first compatible adapter without preferring `VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`. Every buffer/image across `vk_*.c` calls individual `vkAllocateMemory` (including 1×1 `auto_exposure` targets, 64 B `world_frame_buffer`, and 3 allocations per MD2 mesh). All ~88 (0× MSAA) to ~147 (MSAA) pipelines compile synchronously with `VK_NULL_HANDLE` cache.
  - **Sync & barrier overhead**: Beyond the 10 Hz lightmap `vkQueueWaitIdle` (`vk_ui.c:1117`) and shadow pool grow/shrink `vkDeviceWaitIdle` (`vk_shadow.c:1855, 3181`), `VK_UI_SetImagePixels` (`vk_ui.c:2203`) calls `vkDeviceWaitIdle` on every new image; `VK_Entity_CreateMd5GpuResources` (`vk_entity.c:2713-2764`) destroys and re-uploads the entire global MD5 weight SSBO with `vkQueueWaitIdle` per registered model (`O(N^2)`). Shadow image arrays are not double-buffered per frame-in-flight (`vk_shadow.c:154-174`), serializing Frame N+1's shadow pass behind Frame N's scene pass. `VK_Shadow_GenerateMomentMips` (`vk_shadow.c:3674-3749`) blits all 10 mip levels (31 barriers/pool) even though shaders clamp `lod` to `[0.0, 2.0]`. `VK_ImageBarrier` (`vk_main.c:3998`) issues 1 barrier per image without batching.
  - **Render pass & attachment bandwidth**: MSAA color/depth attachments omit `VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT` and use `STORE_OP_STORE` (`vk_main.c:1579-1627`). `VK_PostProcess_RequiresSceneCopy` (`vk_postprocess.c:2855-2860`) forces a full-res `VK_LinearSceneCopy_Record` even when `linear_scene_image` is already `SAMPLED_BIT`. Auto-exposure (`vk_postprocess.c:780-947, 2644`) frees, allocates, and rewrites 9 descriptor sets every frame.
  - **Entity & UI CPU paths**: `VK_Entity_RenderFrame` (`vk_entity.c:9496`) does not sort entities before instancing/batching; `VK_Entity_CoalesceGpuBmodelBatches` (`vk_entity.c:3781-3808`) is `O(B^2)`; `VK_Entity_RecordPhase` (`10466-10898`) scans all batches up to 12+ times per phase and resets `last_set` on every compatible pipeline switch; MD5 SSBO set 3 is updated every frame (`8512-8558`) and rebound per batch (`10167`). `gl_dotshading 1` silently forces all MD2/MD3/MD5 models onto CPU interpolation/skinning (`2165, 6299`). `VK_UI_ApplyTextureGamma` (`vk_ui.c:284-323`) calls `pow()` 3× per pixel instead of a 256-entry LUT; `VK_UI_FindImageByName` (`1041`) is an `O(N)` linear scan; `VK_World_GetFaceShadowMaterial` (`vk_world.c:4814-4858`) formats path strings and calls `VK_UI_RegisterImage` per alpha-tested face.
  - **Shader ALU**: All 3D `.vert` shaders evaluate `(push_data.proj * push_data.view) * vec4(...)` (80 FMAs vs. 16 FMAs with CPU-premultiplied `view_proj`). `vk_world_shadow.frag:507` samples `lm_sampler` unconditionally even on fullbright faces; `vk_postprocess.frag:80-97` discards its first `bloom_sampler` fetch whenever `vk_bloom_levels > 1`; `vk_dof.frag` samples center depth per pixel for autofocus; `vk_crt.frag` executes 11 texture fetches + up to 33 `pow()` calls per pixel.
  - **Profiling (`vk_debug.c`)**: `VK_WaitForFrame` fence stalls occur before `vk_frame_begin_us` (`vk_main.c:5879-5885`), hiding GPU-bound wait time; timestamps written inside the active render pass overlap in `gpu_scene_ms`; no `VK_EXT_debug_utils` labels, no per-subsystem CPU phase timers, and no stall/allocation/bind counters.

### 3. Shared frontend, client submission & frame pacing

- **Observed facts**:
  - **Shadow frontend (`src/renderer/shadow_frontend.c`)**: Runs triple `ShadowFrontend_BoxLeafs` traversals per candidate light before selection (`767-1160`), runs `ShadowFrontend_CollectCasters` even when `selected_light_count == 0` or `SHADOW_CACHE_WORLD_ONLY` (`2396`), re-scans `O(394)` resident entries twice per rendered view (`2075, 2345`), and both GL (`shadow.c:1732`) and VK (`vk_shadow.c:3312, 3367`) re-run `ShadowFrontend_ViewCullTouchesBounds` on already-culled view casters.
  - **Client submission (`src/client/view.c`, `entities.c`)**: `V_RenderView` (`view.c:917`) runs in-place `qsort` over 152 B `entity_t` structs (recomputing `DistanceSquared` per comparison) and calls `Cvar_SetInteger` 6×/frame (`969-980`). `CL_AddPacketEntities` (`entities.c:1161, 1222`) runs `strcmp`/`Q_strcasecmp` per entity/frame. `V_AddEntity` overflow eviction (`view.c:252-260`) is `O(N^2)` above `MAX_ENTITIES`.
  - **Frame pacing & present**: `CL_Frame` (`src/client/main.c:3447`) returns `0` in async/timedemo modes, causing `common.c:1134-1155` to busy-spin at 100% CPU on a 1-core thread until `Sys_Milliseconds()` ticks; `r_maxfps` uses integer `1000 / fps` (`client/main.c:3166`). Both backends clamp `gl_swapinterval`/`r_vsync` to `0..1` (`src/refresh/main.c:2368`, `vk_main.c:1283`), disabling adaptive vsync (`-1`) despite WGL/SDL/X11 driver support; `wayland.c:828` hardcodes `eglSwapInterval(0)` and omits `.swap_interval`.
  - **Render-thread readiness**: Currently 100% synchronous single-threaded; `refdef_t` borrows live client arrays mutated in place (`ent->next`, `light->transformed`, `bsp->faces`), `V_SetLightLevel` calls `R_LightPoint` mid-frame, and `R_EndFrame` calls back into `SCR_DrawStats`.

## Ironwail-inspired modernization plan

[Ironwail](https://github.com/andrei-drexler/ironwail) (GPL-2.0-or-later) achieves
multi-hundred/thousand-FPS rendering on massive Quake maps by moving repetitive
per-frame CPU work (visibility, culling, lightmaps, dynamic lighting, draw
submission, buffer sync) onto the GPU. Below is how those architectural
patterns map onto fnTech2's dual OpenGL/Vulkan architecture while keeping exact
classic/low-tier hardware fallbacks:

| Ironwail-style pattern | Concrete fnTech2 application (GL & VK) | Roadmap task |
| --- | --- | --- |
| **Persistent coherent mapped ring buffers + fence sync** | Replace GL per-draw `glBufferData(..., GL_STREAM_DRAW)` and non-orphaned UBO `glBufferSubData(0)` with triple-buffered `GL_ARB_buffer_storage` (`GL_MAP_PERSISTENT_BIT \| GL_MAP_COHERENT_BIT`) + `glFenceSync`; route VK lightmap/raw/dynamic uploads through per-frame ring staging in the main command buffer (zero `vkQueueWaitIdle`). | `PERF-02` |
| **Clustered dynamic lighting (Compute 3D frustum grid)** | Replace the `O(pixels × 64)` forward dlight loop in `shader.c`, `vk_world_shadow.frag`, and `vk_entity.frag` with a compute-shader 3D view-frustum light-cluster grid + SSBO light-index list on GL 4.3+ and Vulkan, scaling cleanly to 64–256+ dlights while keeping the UBO loop as fallback. | `PERF-07` |
| **GPU-computed lightstyles / lightmaps** | Move animated lightstyle blending from CPU `update_dynamic_lightmap` (`surf.c`) / `VK_World_UpdateLightmapStyles` (`vk_world.c`) onto the GPU via 4-style lightmap arrays or compute lightmap compositing—eliminating the 64 MiB static `lm_buffer` and 10 Hz `glTexSubImage2D`/`vkQueueWaitIdle` stalls. | `PERF-08` |
| **Multi-Draw Indirect (MDI) + Bindless textures** | First land indexed, material-sorted, PVS+frustum-culled world batches (`PERF-04`); then layer `GL_ARB_bindless_texture` + `glMultiDrawElementsIndirect` (GL) and `VK_EXT_descriptor_indexing` + `vkCmdDrawIndexedIndirect[Count]` (VK) so visible opaque/cutout/warp world classes render in 1–4 indirect calls. | `PERF-04`, `PERF-09` |
| **GPU instancing & GPU-driven culling** | Sort & instance repeated MD2/MD3/MD5/bmodel/particle/beam entities across both GL and VK (`PERF-09`), reuse resident GPU buffers for shadow casting instead of CPU re-skinning (`PERF-06`), and add optional compute frustum/backface/Hi-Z culling feeding indirect draw buffers (`PERF-09`). | `PERF-06`, `PERF-09` |
| **Hardware Early-Z, clean MSAA & GPU-compressed textures** | Separate cutout `discard` shaders from opaque shaders (`PERF-05`), add MSAA FBO resolve on GL (`REND-03`), pass BC1–BC7 `.dds` directly to GPU with pre-authored mips (`PERF-08`), and decouple high-refresh pacing from busy-spin loops (`CORE-02`). | `PERF-05`, `PERF-08`, `REND-03`, `CORE-02` |

## Unrelated bugs, spec violations, and hazards discovered

The following defects were observed during the audit and are tracked directly
into their owning roadmap tasks so none are lost:

1. **OpenGL 32-bit `mface_t::statebits` truncates `GLS_REFRACT_ENABLE` (`inc/common/bsp.h:106` vs. `src/refresh/gl.h:783`)**: `int statebits` drops `BIT_ULL(38)`, silently disabling OpenGL liquid refraction while still allocating `TEXNUM_PP_REFRACT` (`REND-05`).
2. **OpenGL `shadow.c:1706` clobbers `gl_shadow.fbo`'s `GL_NONE` draw buffer**: `GL_StateBits(GLS_CULL_DISABLE)` sees `glr.framebuffer_bound == true` and invokes `qglDrawBuffers(1, { GL_COLOR_ATTACHMENT0 })` on the depth-only shadow FBO (`REND-05`).
3. **Vulkan shadow push constants exceed Vulkan 1.0 128-byte minimum (`src/rend_vk/vk_shadow.c:65-70, 1611`)**: `sizeof(vk_shadow_push_t) == 144` bytes without checking `maxPushConstantsSize` (`REND-05` / `PERF-07`).
4. **Vulkan `VK_R_EndRegistration` destroys in-flight model buffers without waiting (`src/rend_vk/vk_main.c:5613-5617`, `vk_entity.c:2309-2334, 9304-9320`)**: Potential GPU use-after-free on map change (`REND-05`).
5. **Vulkan single shared flare `VkQueryPool` across 2 frames-in-flight (`src/rend_vk/vk_entity.c:8496-8505, 9953-9978`)**: Frame N+1 resets query indices that Frame N may still execute (`REND-05`).
6. **Vulkan `VK_BlitScaledSceneToPresentation` semaphore wait-stage mismatch (`src/rend_vk/vk_main.c:4108-4112, 5195`)**: Waits on `image_available` at `COLOR_ATTACHMENT_OUTPUT_BIT` while transitioning/blitting in `TRANSFER_BIT` (`REND-05`).
7. **Vulkan scaled-scene postprocess/CRT/UI clipped to `scene_extent` (`src/rend_vk/vk_main.c:4672-4684, 4894-4933`)** and **`VK_RecreateSceneTargets` never resizes depth/MSAA attachments (`vk_main.c:5026-5073`)** (`REND-03`, `REND-04`).
8. **Vulkan DOF overwrites Bloom's shared `blur_kernel_buffer` in the same command buffer (`src/rend_vk/vk_postprocess.c:2094, 2774`)** (`REND-05`).
9. **Vulkan liquid refraction silently disabled on `linear_scene` without CRT (`src/rend_vk/vk_world.c:4487` vs. `vk_main.c:2880, 5080`)** (`REND-05`).
10. **Vulkan `vk_postprocess.c:1667` shader-module leak on `bloom_load_render_pass` failure** and **duplicate `VK_PostProcess_DestroySwapchainResources` calls (`vk_main.c:3496, 5931`)** (`REND-05`).
11. **Client `SCR_AddPOI` missing `return;` on full POI table (`src/client/screen.c:1838-1842`)**: Immediate NULL dereference crash when all keyed POI slots are occupied (`CORE-01`).
12. **Renderer cvars registered with `CVAR_USERINFO` / `CVAR_SERVERINFO` (`src/refresh/main.c:2652-2702`, `src/rend_vk/vk_main.c:5369-5388`)**: Local `r_resolutionscale*`, `r_dof*`, and `r_crt*` settings pollute classic/rerelease network infostrings (`CORE-01`).
13. **X11 adaptive-vsync bitmask bug (`src/unix/video/x11.c:122`)**: Tests macro `GLX_EXT_swap_control_tear` (`1`) instead of `QGLX_EXT_swap_control_tear` (`BIT(4)`) (`CORE-02`).
14. **OpenGL `GL_ProfileNowUsec` QPC `uint64_t` overflow (`src/refresh/profile.c:57`)** and **GLSL `pow(0.0, 2.0)` undefined behavior (`shader.c:255, 847, 1146`; `vk_world_shadow.frag:224`; `vk_crt.frag:42`)** (`PERF-01`, `PERF-07`).
15. **KFont scaling bugs (`src/client/cgame.c:238-285`)**: `CG_SCR_FontLineHeight(scale)` and `CG_MeasureKFontWidth()` omit `* scale`, misaligning scaled KFont text (`UXLN-02`, `#23`).
16. **Shadow frontend state not reset on `BeginRegistration` (`src/refresh/main.c:3279`, `src/rend_vk/vk_main.c:5569`)**: Reloading the same map (identical checksum) retains stale `resident[]` and `frozen_owner_ids[]` state (`PERF-06`).
17. **Minor hygiene items**: duplicate `gl_damageblend_frac` registration (`src/refresh/main.c:220, 325, 2599, 2760`), duplicate `"Total dlights"` line in `Draw_Stats_s` (`main.c:3038, 3043`), `CVAR_ARCHIVE | CVAR_NOARCHIVE` self-contradictory flags (`main.c:2677, 2681, 2704`), `mesh.c:1214` ignoring `glr.entscale` / `oldframenum` in `setup_lights`, unclamped `BIT_ULL(i)` shifts (`world.c:288, 303`; `mesh.c:1216`), double `R_DecodeDDS` fallback on unsupported DDS in Vulkan (`vk_ui.c:2507-2528`), duplicate `gun.backlerp` assignment (`entities.c:1557-1560`), and `Q_clipf` float-to-int truncation in `ShadowFrontend_PolicyFromCvars` (`shadow_frontend.c:576-590`).

## Scope & limits

- Evidence level: **`Source`** (static code audit of commit `4f837f738e36bf7a6c86552c63ca2e57c3f92c64`).
- **No compatibility gate or roadmap task closes from this record.** Projected
  speedups remain hypotheses until measured under `PERF-01`'s repeatable
  OpenGL/Vulkan benchmark harness.
