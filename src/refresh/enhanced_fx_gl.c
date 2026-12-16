/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

/*
 * REND-22: OpenGL 3D rendering passes for Unified Tiered Enhanced Effects:
 *   1. PBR Wet-Blood Surface Decals (GLSEXT_BLOOD_DECALS)
 *   2. Depth-Validated Refractive FX Distortion (GLSEXT_FX_DISTORTION, 0-cost skip)
 *   3. GPU-Instanced / Tier-1 VBO Premultiplied Enhanced FX & Gore FX (GLSEXT_ENHANCED_FX)
 */

#include "gl.h"
#include "renderer/enhanced_fx.h"
#include "renderer/decals.h"
#include "renderer/liquids.h"
#include "renderer/material.h"
#include "renderer/render_scale.h"
#include "renderer/view_setup.h"
#include "system/system.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static r_fx_frame_batch_t gl_efx_batch;
static r_effects_config_t gl_efx_cfg;
static bool               gl_efx_batch_ready;

static bool gl_efx_ensure_vbo(GLuint ring_bufs[GL_RING_FRAMES],
                              size_t ring_sizes[GL_RING_FRAMES],
                              size_t required_bytes,
                              GLuint *out_buf)
{
    if (!required_bytes || !out_buf)
        return false;
    const unsigned slot = glr.drawframe % GL_RING_FRAMES;
    if (!ring_bufs[0]) {
        qglGenBuffers(GL_RING_FRAMES, ring_bufs);
    }
    GLuint buf = ring_bufs[slot];
    if (!buf)
        return false;

    GL_BindBuffer(GL_ARRAY_BUFFER, buf);
    if (ring_sizes[slot] < required_bytes) {
        size_t alloc = max(required_bytes, (size_t)65536u);
        if (ring_sizes[slot] > 0 && alloc < ring_sizes[slot] * 2u)
            alloc = ring_sizes[slot] * 2u;
        qglBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)alloc, NULL, GL_STREAM_DRAW);
        ring_sizes[slot] = alloc;
    }
    *out_buf = buf;
    return true;
}

static void gl_efx_bind_vbo_attribs(GLuint vbo, GLsizei stride, int attr_count)
{
    GL_BindBuffer(GL_ARRAY_BUFFER, vbo);
    gls.currentva = VA_NONE;
    for (int i = 0; i < VERT_ATTR_COUNT; i++) {
        if (i < attr_count) {
            qglEnableVertexAttribArray((GLuint)i);
            qglVertexAttribPointer((GLuint)i, 4, GL_FLOAT, GL_FALSE, stride,
                                   VBO_OFS((size_t)i * 4u * sizeof(GLfloat)));
        } else {
            qglDisableVertexAttribArray((GLuint)i);
        }
    }
    gls.array_bits = GLA_NONE;
    for (int i = 0; i < attr_count && i < VERT_ATTR_COUNT; i++)
        gls.array_bits |= (glArrayBits_t)BIT(i);
}

static void gl_efx_restore_attribs(void)
{
    GL_ArrayBits(GLA_NONE);
    GL_BindBuffer(GL_ARRAY_BUFFER, 0);
    gls.currentva = VA_NONE;
}

static void gl_efx_setup_frame_uniforms(const r_effects_config_t *cfg,
                                        const r_fx_frame_batch_t *batch)
{
    const float znear = R_ClampZNear(gl_znear ? gl_znear->value : 2.0f);
    const float zfar = (glr.fd.rdflags & RDF_NOWORLDMODEL)
        ? 2048.0f : max(gl_static.world.size * 2.0f, 64.0f);
    const int rw = glr.framebuffer_bound ? glr.render_width : r_config.width;
    const int rh = glr.framebuffer_bound ? glr.render_height : r_config.height;

    gls.u_block.efx_params[0] = cfg->softness_scale;
    gls.u_block.efx_params[1] = (float)cfg->lighting_tier;
    gls.u_block.efx_params[2] = (float)cfg->quality;
    gls.u_block.efx_params[3] = cfg->lighting_enabled ? 1.0f : 0.0f;

    float vm_sx = 0.0f, vm_sy = 0.0f;
    if (batch && batch->has_viewmodel_fov &&
        batch->viewmodel_fov_x > 1.0f && batch->viewmodel_fov_y > 1.0f &&
        glr.fd.fov_x > 1.0f && glr.fd.fov_y > 1.0f) {
        const float tan_main_x = tanf(DEG2RAD(glr.fd.fov_x * 0.5f));
        const float tan_main_y = tanf(DEG2RAD(glr.fd.fov_y * 0.5f));
        const float tan_vm_x = tanf(DEG2RAD(batch->viewmodel_fov_x * 0.5f));
        const float tan_vm_y = tanf(DEG2RAD(batch->viewmodel_fov_y * 0.5f));
        if (tan_vm_x > 1e-4f && tan_vm_y > 1e-4f) {
            vm_sx = tan_main_x / tan_vm_x;
            vm_sy = tan_main_y / tan_vm_y;
        }
    }
    gls.u_block.efx_viewmodel[0] = vm_sx;
    gls.u_block.efx_viewmodel[1] = vm_sy;
    gls.u_block.efx_viewmodel[2] = cfg->distortion_chromatic ? 0.14f : 0.0f;
    gls.u_block.efx_viewmodel[3] = 0.036f;

    gls.u_block.efx_screen[0] = (rw > 0) ? (1.0f / (float)rw) : 0.0f;
    gls.u_block.efx_screen[1] = (rh > 0) ? (1.0f / (float)rh) : 0.0f;
    gls.u_block.efx_screen[2] = znear;
    gls.u_block.efx_screen[3] = zfar;

    /* Ensure view right/up and bounds are always valid even if Enhanced Liquids is Classic 0 */
    VectorNegate(glr.viewaxis[1], gls.u_block.liquid_view_right);
    VectorCopy(glr.viewaxis[2], gls.u_block.liquid_view_up);
    if (gls.u_block.liquid_bounds[2] <= gls.u_block.liquid_bounds[0] ||
        gls.u_block.liquid_bounds[3] <= gls.u_block.liquid_bounds[1]) {
        const float half_px_u = (rw > 0) ? (0.5f / (float)rw) : 0.0f;
        const float half_px_v = (rh > 0) ? (0.5f / (float)rh) : 0.0f;
        Vector4Set(gls.u_block.liquid_bounds,
                   half_px_u, half_px_v,
                   1.0f - half_px_u, 1.0f - half_px_v);
    }
    if (gls.u_block.liquid_surface[2] <= 1e-4f || gls.u_block.liquid_surface[3] <= 1e-4f) {
        const float tx = tanf(DEG2RAD(max(glr.fd.fov_x, 10.0f) * 0.5f));
        const float ty = tanf(DEG2RAD(max(glr.fd.fov_y, 10.0f) * 0.5f));
        gls.u_block.liquid_surface[2] = (tx > 1e-4f) ? (0.5f / tx) : 0.5f;
        gls.u_block.liquid_surface[3] = (ty > 1e-4f) ? (0.5f / ty) : 0.5f;
    }

    gls.u_block_dirty = true;
}

void GL_EnhancedFX_BeginFrame(void)
{
    gl_efx_batch_ready = false;
    memset(&gl_efx_batch, 0, sizeof(gl_efx_batch));
    R_EnhancedFX_GetConfig(&gl_efx_cfg);

    if (!gl_efx_cfg.enabled || !gl_static.use_shaders ||
        (glr.fd.rdflags & RDF_NOWORLDMODEL)) {
        if (!gl_efx_cfg.enabled && gl_static.efx_atlas_vram_bytes > 0) {
            GL_ReleaseEnhancedFXAtlases();
        }
        R_EnhancedFX_UpdateRenderStats(0, 0, 0, 0.0f, 0.0f, 0.0f);
        return;
    }

    const float znear = R_ClampZNear(gl_znear ? gl_znear->value : 2.0f);
    const float zfar = max(gl_static.world.size * 2.0f, 64.0f);
    R_EnhancedFX_BuildViewBatch(&glr.fd, znear, zfar, 0, glr.in_reflection_pass,
                                &gl_efx_batch);
    gl_efx_setup_frame_uniforms(&gl_efx_cfg, &gl_efx_batch);
    gl_efx_batch_ready = true;
}

void GL_DrawBloodDecals(void)
{
    const bool has_paint = R_BloodDecals_HasPaint();
    if (!gl_efx_batch_ready || !gl_efx_cfg.enabled ||
        (!gl_efx_cfg.gore_enabled && !has_paint) ||
        !gl_static.use_shaders || !gl_static.world.cache || glr.in_reflection_pass ||
        (glr.fd.rdflags & RDF_NOWORLDMODEL) || (!R_Decals_Enabled() && !has_paint)) {
        return;
    }

    const r_blood_decal_vertex_t *blood_verts = gl_efx_batch.blood_verts;
    const uint32_t vcount = min(gl_efx_batch.blood_vert_count, R_FX_MAX_BLOOD_VERTICES);
    if (!blood_verts || vcount < 3u)
        return;

    const uint64_t t0 = Sys_Microseconds();
    GL_Flush3D();
    GL_EnsureEnhancedFXAtlases(false, false, true, false);
    if (!TEXNUM_BLOOD_ATLAS_COLOR || !TEXNUM_BLOOD_ATLAS_NORMAL)
        return;

    GLuint vbo = 0;
    const size_t bytes = (size_t)vcount * sizeof(r_blood_decal_vertex_t);
    if (!gl_efx_ensure_vbo(gl_static.efx_blood_vbo, gl_static.efx_blood_vbo_size, bytes, &vbo))
        return;
    qglBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, blood_verts);
    c.streamedVertexBytes += bytes;

    GL_PBR_BindLiquidIBL();

    const bool use_dlights = glr.ppl_bits &&
                             (glr.fd.num_dlights > 0 || glr.clustered_lights_active || GL_Lighting_HasActivePass());
    if (use_dlights) {
        const int nl = min(64, glr.fd.num_dlights);
        glr.ppl_dlight_bits = (nl >= 64) ? ~0ULL : (nl > 0 ? (BIT_ULL(nl) - 1ULL) : 0ULL);
        glr.ppl_dlight_receiver_key = 0;
        GL_LoadLights();
    }

    const bool use_bloom = glr.framebuffer_bound && gl_bloom && gl_bloom->integer &&
                           gl_static.postfx_bloom_mrt && gl_efx_cfg.bloom_mrt_enabled;
    const bool use_vol = gl_efx_cfg.volumetric_fog_enabled && gls.volumetric_fog_active && qglTexImage3D;

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    gl_efx_setup_frame_uniforms(&gl_efx_cfg, &gl_efx_batch);
    GL_LoadUniforms();

    GL_BindTexture(TMU_BLOOD_ATLAS, TEXNUM_BLOOD_ATLAS_COLOR);
    GL_BindSampler(TMU_BLOOD_ATLAS, 0);
    GL_BindTexture(TMU_BLOOD_NORMAL, TEXNUM_BLOOD_ATLAS_NORMAL);
    GL_BindSampler(TMU_BLOOD_NORMAL, 0);
    if (use_vol)
        GL_Volumetrics_BindForScene();

    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-22 PBR blood decals");
    const uint64_t saved_ext = gls.ext_bits;
    GL_ExtBits(GLSEXT_BLOOD_DECALS | (use_vol ? GLSEXT_VOLUMETRIC_FOG : 0ULL));
    GL_StateBits(GLS_BLEND_PREMUL | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE |
                 glr.fog_bits | (use_dlights ? glr.ppl_bits : 0ULL) |
                 (use_bloom ? GLS_BLOOM_GENERATE : 0ULL));

    gl_efx_bind_vbo_attribs(vbo, (GLsizei)sizeof(r_blood_decal_vertex_t), 5);
    qglEnable(GL_POLYGON_OFFSET_FILL);
    qglPolygonOffset(-1.0f, -2.0f);
    qglDrawArrays(GL_TRIANGLES, 0, (GLsizei)vcount);
    qglDisable(GL_POLYGON_OFFSET_FILL);

    c.trisDrawn += (int)(vcount / 3u);
    c.batchesDrawn++;

    gl_efx_restore_attribs();
    GL_ExtBits(saved_ext);
    GL_BindArrays(VA_3D);
    GL_DebugGroupEnd(&dbg);

    const float ms = (float)((double)(Sys_Microseconds() - t0) / 1000.0);
    r_fx_telemetry_t cur;
    R_EnhancedFX_GetTelemetry(&cur);
    R_EnhancedFX_UpdateRenderStats(cur.submitted_fx_instances,
                                   cur.submitted_distort_instances,
                                   vcount, cur.gpu_fx_ms, cur.gpu_distort_ms, ms);
}

void GL_DrawFXDistortion(void)
{
    /* Zero-cost skip when no distortion primitives exist or tier < Medium */
    if (!gl_efx_batch_ready || !gl_efx_cfg.enabled || !gl_efx_cfg.distortion_enabled ||
        !gl_static.use_shaders || !glr.framebuffer_bound || glr.in_reflection_pass ||
        (glr.fd.rdflags & RDF_NOWORLDMODEL) ||
        !gl_efx_batch.distort_instances || gl_efx_batch.distort_count == 0) {
        return;
    }

    const int w = glr.render_width;
    const int h = glr.render_height;
    if (w <= 0 || h <= 0)
        return;

    const uint64_t t0 = Sys_Microseconds();
    const uint32_t count = min(gl_efx_batch.distort_count, R_FX_MAX_GPU_DISTORT);

    GL_Flush3D();

    /* Capture post-liquid scene color (mip 0) and fresh scene depth */
    GL_EnsureRefractionTexture(w, h);
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_REFRACT);
    if (gl_static.postfx_msaa_samples > 0) {
        GL_ResolveSceneFramebuffer(true, false, false);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_SCENE_RESOLVE);
        if (qglReadBuffer)
            qglReadBuffer(GL_COLOR_ATTACHMENT0);
        qglCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_SCENE);
    } else {
        qglCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    }
    if (!GL_CopySceneDepthForFX())
        return;
    glr.refract_depth_valid = true;

    const bool use_ssbo = ((gl_config.caps & (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED)) ==
                           (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED)) &&
                          (qglDrawArraysInstanced != NULL);
    GLuint vbo = 0;
    if (use_ssbo) {
        const size_t bytes = (size_t)count * sizeof(r_gpu_fx_distort_instance_t);
        if (!GL_EnsureInstanceSsbo(bytes))
            return;
        GLuint ssbo = GL_CurrentInstanceSsbo();
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
        qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)bytes,
                         gl_efx_batch.distort_instances);
        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_INSTANCE_DATA, ssbo);
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        c.streamedVertexBytes += bytes;
    } else {
        const size_t bytes = (size_t)count * 6u * sizeof(r_gpu_fx_distort_instance_t);
        r_gpu_fx_distort_instance_t *expanded = (r_gpu_fx_distort_instance_t *)malloc(bytes);
        if (!expanded)
            return;
        for (uint32_t i = 0; i < count; i++) {
            for (int k = 0; k < 6; k++)
                expanded[i * 6u + (uint32_t)k] = gl_efx_batch.distort_instances[i];
        }
        bool ok = gl_efx_ensure_vbo(gl_static.efx_vbo, gl_static.efx_vbo_size, bytes, &vbo);
        if (ok) {
            qglBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, expanded);
            c.streamedVertexBytes += bytes;
        }
        free(expanded);
        if (!ok)
            return;
    }

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    gl_efx_setup_frame_uniforms(&gl_efx_cfg, &gl_efx_batch);
    GL_LoadUniforms();

    GL_BindTexture(TMU_REFRACT, TEXNUM_PP_REFRACT);
    GL_BindSampler(TMU_REFRACT, 0);
    GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
        ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
    GL_BindTexture(TMU_LIQUID_DEPTH, depth_tex);
    GL_BindSampler(TMU_LIQUID_DEPTH, 0);

    const bool use_bloom = glr.framebuffer_bound && gl_bloom && gl_bloom->integer &&
                           gl_static.postfx_bloom_mrt && gl_efx_cfg.bloom_mrt_enabled;

    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-22 FX distortion");
    const uint64_t saved_ext = gls.ext_bits;
    GL_ExtBits(GLSEXT_FX_DISTORTION);
    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE |
                 GLS_BLEND_PREMUL | (use_bloom ? GLS_BLOOM_GENERATE : 0ULL));

    if (use_ssbo) {
        GL_ArrayBits(GLA_NONE);
        qglDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)count);
    } else {
        gl_efx_bind_vbo_attribs(vbo, (GLsizei)sizeof(r_gpu_fx_distort_instance_t), 4);
        qglDrawArrays(GL_TRIANGLES, 0, (GLsizei)(count * 6u));
        gl_efx_restore_attribs();
    }

    c.trisDrawn += (int)(count * 2u);
    c.batchesDrawn++;

    GL_ExtBits(saved_ext);
    GL_BindArrays(VA_3D);
    GL_DebugGroupEnd(&dbg);

    const float ms = (float)((double)(Sys_Microseconds() - t0) / 1000.0);
    r_fx_telemetry_t cur;
    R_EnhancedFX_GetTelemetry(&cur);
    R_EnhancedFX_UpdateRenderStats(cur.submitted_fx_instances, count,
                                   cur.submitted_blood_verts,
                                   cur.gpu_fx_ms, ms, cur.gpu_blood_ms);
}

void GL_DrawEnhancedFX(void)
{
    r_fx_frame_batch_t local_batch;
    const r_fx_frame_batch_t *batch = &gl_efx_batch;
    if (glr.in_reflection_pass) {
        R_EnhancedFX_GetConfig(&gl_efx_cfg);
        if (!gl_efx_cfg.enabled || !gl_static.use_shaders ||
            (glr.fd.rdflags & RDF_NOWORLDMODEL)) {
            return;
        }
        const float znear = R_ClampZNear(gl_znear ? gl_znear->value : 2.0f);
        const float zfar = max(gl_static.world.size * 2.0f, 64.0f);
        R_EnhancedFX_BuildViewBatch(&glr.fd, znear, zfar, 1, true, &local_batch);
        batch = &local_batch;
    } else if (!gl_efx_batch_ready || !gl_efx_cfg.enabled || !gl_static.use_shaders ||
               (glr.fd.rdflags & RDF_NOWORLDMODEL)) {
        return;
    }

    if (!batch->fx_instances || batch->fx_count == 0)
        return;

    const uint64_t t0 = Sys_Microseconds();
    const uint32_t count = min(batch->fx_count, R_FX_MAX_GPU_INSTANCES);

    GL_Flush3D();
    GL_EnsureEnhancedFXAtlases(true, gl_efx_cfg.gore_enabled, false, false);
    if (!TEXNUM_FX_ATLAS_COLOR || !TEXNUM_FX_ATLAS_NORMAL)
        return;

    /* Copy scene depth for soft depth fade & manual world/viewmodel depth test */
    bool depth_ok = false;
    if (glr.framebuffer_bound && !glr.in_reflection_pass && gl_static.postfx_dof) {
        if (!glr.refract_depth_valid) {
            glr.refract_depth_valid = GL_CopySceneDepthForFX();
        }
        depth_ok = glr.refract_depth_valid;
    }

    const bool use_ssbo = ((gl_config.caps & (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED)) ==
                           (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED)) &&
                          (qglDrawArraysInstanced != NULL);
    GLuint vbo = 0;
    if (use_ssbo) {
        const size_t bytes = (size_t)count * sizeof(r_gpu_fx_instance_t);
        if (!GL_EnsureInstanceSsbo(bytes))
            return;
        GLuint ssbo = GL_CurrentInstanceSsbo();
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, ssbo);
        qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)bytes,
                         batch->fx_instances);
        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_INSTANCE_DATA, ssbo);
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        c.streamedVertexBytes += bytes;
    } else {
        const size_t bytes = (size_t)count * 6u * sizeof(r_gpu_fx_instance_t);
        r_gpu_fx_instance_t *expanded = (r_gpu_fx_instance_t *)malloc(bytes);
        if (!expanded)
            return;
        for (uint32_t i = 0; i < count; i++) {
            for (int k = 0; k < 6; k++)
                expanded[i * 6u + (uint32_t)k] = batch->fx_instances[i];
        }
        bool ok = gl_efx_ensure_vbo(gl_static.efx_vbo, gl_static.efx_vbo_size, bytes, &vbo);
        if (ok) {
            qglBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)bytes, expanded);
            c.streamedVertexBytes += bytes;
        }
        free(expanded);
        if (!ok)
            return;
    }

    const bool use_dlights = gl_efx_cfg.lighting_enabled && glr.ppl_bits &&
                             (glr.fd.num_dlights > 0 || glr.clustered_lights_active || GL_Lighting_HasActivePass());
    if (use_dlights) {
        const int nl = min(64, glr.fd.num_dlights);
        glr.ppl_dlight_bits = (nl >= 64) ? ~0ULL : (nl > 0 ? (BIT_ULL(nl) - 1ULL) : 0ULL);
        glr.ppl_dlight_receiver_key = 0;
        GL_LoadLights();
    }

    const bool use_bloom = glr.framebuffer_bound && !glr.in_reflection_pass &&
                           gl_bloom && gl_bloom->integer &&
                           gl_static.postfx_bloom_mrt && gl_efx_cfg.bloom_mrt_enabled;
    const bool use_vol = gl_efx_cfg.volumetric_fog_enabled && !glr.in_reflection_pass &&
                         gls.volumetric_fog_active && qglTexImage3D;

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    gl_efx_setup_frame_uniforms(&gl_efx_cfg, batch);
    gls.u_block.liquid_flags[0] = depth_ok ? 1.0f : 0.0f;
    gls.u_block_dirty = true;
    GL_LoadUniforms();

    GL_BindTexture(TMU_FX_ATLAS, TEXNUM_FX_ATLAS_COLOR);
    GL_BindSampler(TMU_FX_ATLAS, 0);
    GL_BindTexture(TMU_FX_NORMAL, TEXNUM_FX_ATLAS_NORMAL);
    GL_BindSampler(TMU_FX_NORMAL, 0);
    GL_BindTexture(TMU_GORE_ATLAS,
                   (gl_efx_cfg.gore_enabled && gl_static.efx_atlas_gen[R_FX_ATLAS_GORE_COLOR])
                       ? TEXNUM_GORE_ATLAS_COLOR : TEXNUM_FX_ATLAS_COLOR);
    GL_BindSampler(TMU_GORE_ATLAS, 0);
    GL_BindTexture(TMU_GORE_NORMAL,
                   (gl_efx_cfg.gore_enabled && gl_static.efx_atlas_gen[R_FX_ATLAS_GORE_NORMAL])
                       ? TEXNUM_GORE_ATLAS_NORMAL : TEXNUM_FX_ATLAS_NORMAL);
    GL_BindSampler(TMU_GORE_NORMAL, 0);
    if (depth_ok) {
        GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
            ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
        GL_BindTexture(TMU_FX_DEPTH, depth_tex);
        GL_BindSampler(TMU_FX_DEPTH, 0);
    } else {
        GL_BindTexture(TMU_FX_DEPTH, TEXNUM_WHITE);
        GL_BindSampler(TMU_FX_DEPTH, 0);
    }
    if (use_vol)
        GL_Volumetrics_BindForScene();

    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-22 Enhanced FX");
    const uint64_t saved_ext = gls.ext_bits;
    GL_ExtBits(GLSEXT_ENHANCED_FX | (use_vol ? GLSEXT_VOLUMETRIC_FOG : 0ULL));
    GL_StateBits((depth_ok ? GLS_DEPTHTEST_DISABLE : 0ULL) |
                 GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE | GLS_BLEND_PREMUL |
                 glr.fog_bits | (use_dlights ? glr.ppl_bits : 0ULL) |
                 (use_bloom ? GLS_BLOOM_GENERATE : 0ULL));

    if (use_ssbo) {
        GL_ArrayBits(GLA_NONE);
        qglDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)count);
    } else {
        gl_efx_bind_vbo_attribs(vbo, (GLsizei)sizeof(r_gpu_fx_instance_t), 5);
        qglDrawArrays(GL_TRIANGLES, 0, (GLsizei)(count * 6u));
        gl_efx_restore_attribs();
    }

    c.trisDrawn += (int)(count * 2u);
    c.batchesDrawn++;

    GL_ExtBits(saved_ext);
    GL_BindArrays(VA_3D);
    GL_DebugGroupEnd(&dbg);

    if (!glr.in_reflection_pass) {
        const float ms = (float)((double)(Sys_Microseconds() - t0) / 1000.0);
        r_fx_telemetry_t cur;
        R_EnhancedFX_GetTelemetry(&cur);
        R_EnhancedFX_UpdateRenderStats(count, cur.submitted_distort_instances,
                                       cur.submitted_blood_verts,
                                       ms, cur.gpu_distort_ms, cur.gpu_blood_ms);
    }
}

void GL_EnhancedFX_Shutdown(void)
{
    GL_DeleteBuffers(GL_RING_FRAMES, gl_static.efx_vbo);
    memset(gl_static.efx_vbo, 0, sizeof(gl_static.efx_vbo));
    memset(gl_static.efx_vbo_size, 0, sizeof(gl_static.efx_vbo_size));
    GL_DeleteBuffers(GL_RING_FRAMES, gl_static.efx_blood_vbo);
    memset(gl_static.efx_blood_vbo, 0, sizeof(gl_static.efx_blood_vbo));
    memset(gl_static.efx_blood_vbo_size, 0, sizeof(gl_static.efx_blood_vbo_size));
    GL_ReleaseEnhancedFXAtlases();
    gl_efx_batch_ready = false;
}
