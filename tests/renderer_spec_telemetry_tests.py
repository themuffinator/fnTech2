from __future__ import annotations

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def test_bsp_mface_statebits_is_64bit() -> None:
    bsp_h = (ROOT / "inc" / "common" / "bsp.h").read_text(encoding="utf-8")
    assert "uint64_t        statebits;" in bsp_h


def test_gl_shadow_fbo_draw_buffer_guard_and_dof_stencil() -> None:
    shader_c = (ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    assert "!glr.shadow_pass_active" in shader_c

    shadow_c = (ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    assert "glr.shadow_pass_active = true;" in shadow_c
    assert "glr.shadow_pass_active = false;" in shadow_c

    main_c = (ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("r_dof_allow_stencil", "1"' in main_c
    assert "const bool allow_world_postfx = !(glr.fd.rdflags & RDF_NOWORLDMODEL);" in main_c

    tex_c = (ROOT / "src" / "refresh" / "texture.c").read_text(encoding="utf-8")
    assert tex_c.index("GL_DEPTH24_STENCIL8") < tex_c.index("GL_DEPTH_COMPONENT24")


def test_vk_shadow_push_constants_within_128_bytes() -> None:
    vk_shadow_c = (ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    assert "_Static_assert(sizeof(vk_shadow_push_t) <= 128" in vk_shadow_c
    assert "Matrix_Multiply(proj_mat, view_mat, out_view_proj);" in vk_shadow_c

    vk_shadow_vert = (ROOT / "src" / "rend_vk" / "shaders" / "vk_shadow.vert").read_text(encoding="utf-8")
    assert "mat4 view_proj;" in vk_shadow_vert
    assert "push_data.view_proj * vec4(in_pos, 1.0)" in vk_shadow_vert


def test_vk_spec_sync_and_discrete_gpu_selection() -> None:
    vk_main_c = (ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    assert "VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU" in vk_main_c
    assert 'Cvar_Get("r_vk_device"' in vk_main_c
    assert "VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |" in vk_main_c
    assert "VK_PIPELINE_STAGE_TRANSFER_BIT" in vk_main_c
    assert 'vkWaitForFences(end registration)' in vk_main_c

    vk_entity_c = (ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    assert "flare_query_pools[VK_MAX_FRAMES_IN_FLIGHT]" in vk_entity_c

    vk_world_c = (ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "linear_scene_copy_descriptor_set" in vk_world_c


def test_unified_perf_telemetry_schema_and_gl_fixes() -> None:
    profile_c = (ROOT / "src" / "refresh" / "profile.c").read_text(encoding="utf-8")
    assert "Sys_Microseconds()" in profile_c
    assert 'Cvar_Get("gl_debug_markers", "0"' in profile_c
    assert 'FNTECH2_PERF_JSON ' in profile_c
    assert "used_this_frame" in profile_c

    surf_c = (ROOT / "src" / "refresh" / "surf.c").read_text(encoding="utf-8")
    push_idx = surf_c.index("void GL_PushLights(mface_t *surf)")
    clear_idx = surf_c.index("static void clear_dirty_region")
    assert "GL_ProfileCpuBegin" not in surf_c[push_idx:clear_idx]
    assert "any_dirty" in surf_c[clear_idx:clear_idx + 1200]

    vk_debug_c = (ROOT / "src" / "rend_vk" / "vk_debug.c").read_text(encoding="utf-8")
    assert 'FNTECH2_PERF_JSON ' in vk_debug_c
    assert 'Cvar_Get("r_perf_log"' in vk_debug_c


def test_perf02_stalls_and_persistent_rings_contract() -> None:
    vk_ui_c = (ROOT / "src" / "rend_vk" / "vk_ui.c").read_text(encoding="utf-8")
    assert "VK_UI_QueueImageSubRectUpload" in vk_ui_c
    assert "VK_UI_RecordPendingImageUploads" in vk_ui_c
    assert "VK_UI_UpdateImageRGBASubRectRows" in vk_ui_c

    vk_shadow_c = (ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    assert "VK_Shadow_RetireActiveResources" in vk_shadow_c
    assert "VK_Shadow_ReapRetiredResources" in vk_shadow_c

    vk_post_c = (ROOT / "src" / "rend_vk" / "vk_postprocess.c").read_text(encoding="utf-8")
    assert "auto_exposure_descriptor_sets[2]" in vk_post_c
    assert "frame->descriptor_hdr_auto_active = false;" not in vk_post_c.split("VK_PostProcess_RecordAutoExposure")[1]

    tess_c = (ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    assert "GL_RingInitOne" in tess_c
    assert "GL_RingUploadUniform" in tess_c
    assert "GL_MAP_PERSISTENT_BIT" in tess_c
    assert "if (surf->dlightframe == glr.active_dlightframe)" in tess_c

    draw_c = (ROOT / "src" / "refresh" / "draw.c").read_text(encoding="utf-8")
    raw_idx = draw_c.index("void GL_R_UpdateRawPic")
    assert "qglTexSubImage2D" in draw_c[raw_idx:raw_idx + 600]


def test_perf03_vram_allocator_caches_and_loading_contract() -> None:
    vk_alloc_c = (ROOT / "src" / "rend_vk" / "vk_alloc.c").read_text(encoding="utf-8")
    assert "VK_HANDLE_KEY" in vk_alloc_c
    assert "VK_Alloc_BindBufferTracked" in vk_alloc_c
    assert "VK_Alloc_BindImageTracked" in vk_alloc_c

    vk_main_c = (ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("r_vk_pipeline_cache"' in vk_main_c
    assert ("vk_pipeline_cache.bin" in vk_main_c or "vk_pipeline_cache_x64.bin" in vk_main_c)
    assert "VK_UI_BeginUploadBatch" in vk_main_c
    assert "VK_UI_FlushUploadBatch" in vk_main_c

    for name in ("vk_ui.c", "vk_world.c", "vk_entity.c", "vk_postprocess.c", "vk_shadow.c", "vk_debug.c"):
        src = (ROOT / "src" / "rend_vk" / name).read_text(encoding="utf-8")
        found_calls = 0
        for chunk in src.split("vkCreateGraphicsPipelines(")[1:]:
            call_args = chunk.split(")", 1)[0]
            if "," not in call_args:
                continue
            found_calls += 1
            assert "pipeline_cache" in call_args, f"Missing pipeline_cache in {name}: {call_args}"
            assert "VK_NULL_HANDLE" not in call_args, f"Uncached pipeline cache in {name}: {call_args}"
        assert found_calls > 0, f"Expected vkCreateGraphicsPipelines calls in {name}"

    vk_ui_c = (ROOT / "src" / "rend_vk" / "vk_ui.c").read_text(encoding="utf-8")
    assert "VK_UI_NameTable" in vk_ui_c
    assert "gamma_lut" in vk_ui_c or "lut[" in vk_ui_c

    shader_c = (ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("gl_shader_cache"' in shader_c
    assert "gl_program_cache.bin" in shader_c
    assert "qglMaxShaderCompilerThreadsKHR" in shader_c
    assert "UBO_BLUR" in shader_c
    blur_idx = shader_c.index("static void shader_update_blur(void)")
    blur_end = shader_c.index("static void gl_bloom_sigma_changed", blur_idx)
    assert "qglDeleteProgram" not in shader_c[blur_idx:blur_end]

    models_c = (ROOT / "src" / "refresh" / "models.c").read_text(encoding="utf-8")
    assert "hash_table" in models_c


def test_perf04_world_culling_indexed_batching_and_gl_buckets_contract() -> None:
    vk_world_c = (ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "VK_World_SetupFrustum" in vk_world_c
    assert "VK_World_MarkLeaves" in vk_world_c
    assert "VK_World_MarkLights" in vk_world_c
    assert "VK_World_WalkNode_r" in vk_world_c
    assert "VK_World_BuildVisibleLists" in vk_world_c
    assert "vkCmdBindIndexBuffer" in vk_world_c
    assert "vkCmdDrawIndexed" in vk_world_c
    assert "VK_Shadow_HasActiveSunLighting" in vk_world_c
    assert "texinfo_descriptor_sets" in vk_world_c

    surf_c = (ROOT / "src" / "refresh" / "surf.c").read_text(encoding="utf-8")
    assert "assign_surface_bucket" in surf_c
    assert "mdfour_begin" not in surf_c
    assert "gl_static.world.indices" in surf_c

    tess_c = (ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    assert "GL_ResetFaceBuckets" in tess_c
    assert "faces_active" in tess_c

    world_c = (ROOT / "src" / "refresh" / "world.c").read_text(encoding="utf-8")
    assert "GL_LightPointEx" in world_c
    assert "GL_DlightCullRadius" in world_c
    assert "GL_BoxIntersectsSphere" in world_c


def test_perf05_earlyz_culling_mrt_and_gl_postfx_contract() -> None:
    import re

    def count_spirv_discards(header_path: Path, symbol: str) -> int:
        text = header_path.read_text(encoding="utf-8")
        m = re.search(rf"static const uint32_t {symbol}\[\] = \{{(.*?)\}};", text, re.S)
        assert m is not None, f"missing SPIR-V symbol {symbol}"
        words = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{8})u", m.group(1))]
        idx = 5
        discards = 0
        while idx < len(words):
            wc = words[idx] >> 16
            op = words[idx] & 0xFFFF
            if op in (252, 4416, 5338):  # OpKill, OpTerminateInvocation, OpDemoteToHelperInvocation
                discards += 1
            idx += max(wc, 1)
        return discards

    vk_world_spv = ROOT / "src" / "rend_vk" / "vk_world_spv.h"
    for sym in (
        "vk_world_opaque_frag_spv",
        "vk_world_opaque_mrt_frag_spv",
        "vk_world_fast_lit_frag_spv",
        "vk_world_fast_lit_mrt_frag_spv",
        "vk_world_fast_lit_glowmap_frag_spv",
        "vk_world_fast_lit_glowmap_mrt_frag_spv",
    ):
        assert count_spirv_discards(vk_world_spv, sym) == 0, f"{sym} contains discard/OpKill"

    vk_entity_spv = ROOT / "src" / "rend_vk" / "vk_entity_spv.h"
    for sym in (
        "vk_entity_opaque_frag_spv",
        "vk_entity_opaque_mrt_frag_spv",
        "vk_entity_gpu_bmodel_fast_lit_frag_spv",
        "vk_entity_gpu_bmodel_fast_lit_mrt_frag_spv",
    ):
        assert count_spirv_discards(vk_entity_spv, sym) == 0, f"{sym} contains discard/OpKill"

    vk_main_c = (ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("r_vk_bloom_mrt"' in vk_main_c
    assert 'Cvar_Get("r_vk_direct_scene_sample"' in vk_main_c
    assert 'Cvar_Get("r_vk_cull_opaque"' in vk_main_c
    assert "VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT" in vk_main_c
    assert "VK_ATTACHMENT_STORE_OP_DONT_CARE" in vk_main_c
    assert "VK_MakeColorImageBarrier" in vk_main_c
    assert "bool ui_recorded = false;" in vk_main_c

    vk_world_c = (ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "pipeline_cutout" in vk_world_c
    assert "pipeline_depth_prepass" in vk_world_c
    assert 'Cvar_Get("r_depth_prepass"' in vk_world_c
    assert "opaque_cull" in vk_world_c

    vk_entity_c = (ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    assert "VK_ENTITY_BLEND_OPAQUE_ALPHATEST" in vk_entity_c
    assert "opaque_cullable" in vk_entity_c
    assert "VK_CULL_MODE_FRONT_BIT" in vk_entity_c

    vk_post_frag = (ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    assert "vec3 bloom = texture(bloom_sampler, tc).rgb;" not in vk_post_frag

    gl_h = (ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    assert "FBO_EXPOSURE_0" in gl_h and "FBO_EXPOSURE_1" in gl_h
    assert "#define VERTEX_SIZE             11" in gl_h
    assert "#define MESH_SHADE_VERTEX_SIZE  7" in gl_h
    assert "#define MESH_FLAT_VERTEX_SIZE   6" in gl_h

    gl_main_c = (ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    exp_idx = gl_main_c.index("static void GL_UpdateAutoExposure")
    exp_end = gl_main_c.index("static void GL_DrawPostProcess", exp_idx)
    assert "qglFramebufferTexture2D" not in gl_main_c[exp_idx:exp_end]

    gl_tess_c = (ROOT / "src" / "refresh" / "tess.c").read_text(encoding="utf-8")
    assert "has_sky_buckets" in gl_tess_c


def test_perf06_shadow_gpu_and_frontend_contract() -> None:
    # Planar shadow deduplication & early culling before ground traces.
    gl_shadow_c = (ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("r_shadowmaps_skip_planar", "1"' in gl_shadow_c
    assert 'Cvar_Get("r_shadow_cull", "1"' in gl_shadow_c
    assert 'Cvar_Get("r_shadow_gpu_casters", "1"' in gl_shadow_c
    assert "GL_Shadow_SuppressPlanar" in gl_shadow_c
    assert "GL_RG16F" in gl_shadow_c
    assert "GL_SHADOW_MAX_MOMENT_MIPS" in gl_shadow_c
    assert "GL_Shadow_CreateMd2Program" in gl_shadow_c
    assert "GL_Shadow_CreateMd5Program" in gl_shadow_c
    assert "GL_Shadow_FlushWorldGpuBatches" in gl_shadow_c
    assert "GL_Shadow_BlitStaticLayer" in gl_shadow_c
    assert "qglIsEnabled(GL_SCISSOR_TEST)" not in gl_shadow_c

    gl_mesh_c = (ROOT / "src" / "refresh" / "mesh.c").read_text(encoding="utf-8")
    assert "GL_Shadow_SuppressPlanar" in gl_mesh_c
    assert "bool color_ready = false;" in gl_mesh_c

    gl_h = (ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    assert "shadow_vertex_data" not in gl_h
    assert "shadow_index_data" not in gl_h

    gl_models_c = (ROOT / "src" / "refresh" / "models.c").read_text(encoding="utf-8")
    assert "shadow_vertex_data" not in gl_models_c
    assert "shadow_index_data" not in gl_models_c

    gl_main_c = (ROOT / "src" / "refresh" / "main.c").read_text(encoding="utf-8")
    assert "static shadow_frontend_state_t *gl_shadow_frontend;" in gl_main_c
    assert "ShadowFrontend_Reset(gl_shadow_frontend);" in gl_main_c

    # Shared frontend compaction, caching, face culling, LOD, and budgeting.
    frontend_c = (ROOT / "src" / "renderer" / "shadow_frontend.c").read_text(encoding="utf-8")
    assert "ShadowFrontend_Reset(" in frontend_c
    assert "ShadowFrontend_ProbeLightSphere(" in frontend_c
    assert "ShadowFrontend_PrepareLightWorldPvs(" in frontend_c
    assert "ShadowFrontend_CameraFrustumTouchesCubeFace(" in frontend_c
    assert "ShadowFrontend_ApplyDistanceLod(" in frontend_c
    assert "r_shadow_cull_faces" in frontend_c
    assert "r_shadow_lod" in frontend_c
    assert "r_shadow_update_budget" in frontend_c

    # Vulkan GPU-resident shadows, double-buffering, R16G16F, mip cap, and wait-idle removal.
    vk_main_c = (ROOT / "src" / "rend_vk" / "vk_main.c").read_text(encoding="utf-8")
    assert "static shadow_frontend_state_t *vk_shadow_frontend;" in vk_main_c
    assert "ShadowFrontend_Reset(vk_shadow_frontend);" in vk_main_c

    vk_entity_c = (ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    assert "VK_Shadow_SuppressPlanar" in vk_entity_c
    assert "VK_Entity_ResolveGpuShadowCaster" in vk_entity_c

    vk_world_c = (ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "VK_World_GetStaticVertexBuffer" in vk_world_c
    assert "VK_World_GetFaceShadowGeometry" in vk_world_c

    vk_shadow_c = (ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("r_shadowmaps_skip_planar", "1"' in vk_shadow_c
    assert 'Cvar_Get("r_shadow_cull", "1"' in vk_shadow_c
    assert 'Cvar_Get("r_shadow_gpu_casters", "1"' in vk_shadow_c
    assert 'Cvar_Get("r_vk_shadow_double_buffer", "1"' in vk_shadow_c
    assert "VK_FORMAT_R16G16_SFLOAT" in vk_shadow_c
    assert "VK_SHADOW_MAX_MOMENT_MIPS" in vk_shadow_c
    assert "VK_Shadow_CopyStaticLayer" in vk_shadow_c
    assert "vk_shadow_gpu_bmodel_vert_spv" in vk_shadow_c
    assert "vk_shadow_gpu_md2_vert_spv" in vk_shadow_c
    assert "vk_shadow_gpu_md5_vert_spv" in vk_shadow_c
    assert "VK_Shadow_RetireResourceBundle" in vk_shadow_c

    ensure_idx = vk_shadow_c.index("static bool VK_Shadow_EnsureResources(")
    ensure_end = vk_shadow_c.index("static bool VK_Shadow_EnsureCpuCapacity(", ensure_idx)
    assert "vkDeviceWaitIdle(" not in vk_shadow_c[ensure_idx:ensure_end]


def test_perf07_shader_alu_and_clustered_lights_contract() -> None:
    # 1. Pre-multiplied view_proj across all Vulkan 3D vertex shaders & OpenGL UBO.
    view_setup_h = (ROOT / "inc" / "renderer" / "view_setup.h").read_text(encoding="utf-8")
    assert "R_BuildWorldPush" in view_setup_h
    assert "R_BuildParticlePush" in view_setup_h
    assert "R_Mat4Mul" in view_setup_h

    vk_3d_verts = [
        "vk_debug.vert",
        "vk_world.vert",
        "vk_world_shadow.vert",
        "vk_world_texture_replace.vert",
        "vk_entity.vert",
        "vk_entity_gpu_beam.vert",
        "vk_entity_gpu_bmodel.vert",
        "vk_entity_gpu_bmodel_texture_replace.vert",
        "vk_entity_gpu_md2.vert",
        "vk_entity_gpu_md5.vert",
        "vk_entity_gpu_particle.vert",
    ]
    for name in vk_3d_verts:
        src = (ROOT / "src" / "rend_vk" / "shaders" / name).read_text(encoding="utf-8")
        assert "push_data.view_proj" in src, f"{name} must use pre-multiplied view_proj"
        assert "push_data.proj * push_data.view" not in src, f"{name} still multiplies proj * view"

    # 2. Vulkan shadow loop hoisting, filter specialization, sun cascade fix, UB fixes, clustered lights.
    for frag_name in ("vk_world_shadow.frag", "vk_entity.frag"):
        frag = (ROOT / "src" / "rend_vk" / "shaders" / frag_name).read_text(encoding="utf-8")
        assert "layout(constant_id = 0) const int SHADOW_FILTER_SPEC = -1;" in frag
        assert "VK_SHADOW_PCF_12" in frag
        assert "VK_SHADOW_PCSS_BLOCKERS_12" in frag
        assert "if (covered <= 0.0)" in frag
        assert "pow(clamp(result" not in frag
        assert "light_clusters.masks[" in frag
        assert "findLSB(" in frag

    vk_world_frag = (ROOT / "src" / "rend_vk" / "shaders" / "vk_world_shadow.frag").read_text(encoding="utf-8")
    assert "if (!fullbright && lightmapped)" in vk_world_frag

    vk_post_frag = (ROOT / "src" / "rend_vk" / "shaders" / "vk_postprocess.frag").read_text(encoding="utf-8")
    assert "post_controls.hdr_precomputed.x" in vk_post_frag
    assert "vec3(1e-12)" in vk_post_frag

    vk_crt_frag = (ROOT / "src" / "rend_vk" / "shaders" / "vk_crt.frag").read_text(encoding="utf-8")
    assert "pow(abs(" not in vk_crt_frag
    assert "crt_apply(" in vk_crt_frag

    vk_cluster_comp = (ROOT / "src" / "rend_vk" / "shaders" / "vk_light_cluster.comp").read_text(encoding="utf-8")
    assert "layout(local_size_x = 8, local_size_y = 4, local_size_z = 2) in;" in vk_cluster_comp
    assert "shared vec4 s_light_view" in vk_cluster_comp

    vk_shadow_c = (ROOT / "src" / "rend_vk" / "vk_shadow.c").read_text(encoding="utf-8")
    assert 'Cvar_Get("r_vk_shadow_filter_spec", "1"' in vk_shadow_c
    assert 'Cvar_Get("r_clustered_lights", "1"' in vk_shadow_c
    assert 'Cvar_Get("r_dlight_stress", "0"' in vk_shadow_c
    assert "VK_Shadow_RecordClusterCompute" in vk_shadow_c
    assert "vk_light_cluster_comp_spv" in vk_shadow_c

    vk_world_c = (ROOT / "src" / "rend_vk" / "vk_world.c").read_text(encoding="utf-8")
    assert "VK_World_EnsureShadowSpecPipelines" in vk_world_c
    assert "pipeline_opaque_spec" in vk_world_c

    vk_entity_c = (ROOT / "src" / "rend_vk" / "vk_entity.c").read_text(encoding="utf-8")
    assert "VK_Entity_EnsureShadowSpecPipelines" in vk_entity_c
    assert "pipeline_gpu_md2_opaque_spec" in vk_entity_c

    # 3. OpenGL hardware sampler2DArrayShadow, filter specialization, ALU/UB fixes, clustered compute.
    gl_h = (ROOT / "src" / "refresh" / "gl.h").read_text(encoding="utf-8")
    assert "QGL_CAP_SAMPLER_OBJECTS" in gl_h
    assert "QGL_CAP_COMPUTE_SHADER" in gl_h
    assert "GLS_SHADOW_FILTER_MASK" in gl_h
    assert "GLS_CLUSTERED_LIGHTS" in gl_h
    assert "TMU_SHADOW_CMP" in gl_h
    assert "SSBO_LIGHT_CLUSTERS" in gl_h

    gl_shader_c = (ROOT / "src" / "refresh" / "shader.c").read_text(encoding="utf-8")
    assert "sampler2DArrayShadow u_shadowmap_cmp" in gl_shader_c
    assert "GLS_SHADOW_FILTER_MASK" in gl_shader_c
    assert "b_light_clusters[" in gl_shader_c
    assert "qglDispatchCompute(" in gl_shader_c
    assert "GL_ClusteredLights_BeginFrame" in gl_shader_c
    assert "pow(abs(" not in gl_shader_c
    assert "pow(clamp(result" not in gl_shader_c

    gl_shadow_c = (ROOT / "src" / "refresh" / "shadow.c").read_text(encoding="utf-8")
    assert "GL_Shadow_CompareSampler" in gl_shadow_c
    assert "GL_COMPARE_REF_TO_TEXTURE" in gl_shadow_c
    assert "dummy_depth_array" in gl_shadow_c





