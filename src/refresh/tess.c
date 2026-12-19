/*
Copyright (C) 2003-2006 Andrey Nazarov

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "gl.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/decals.h"
#include "renderer/fx_atlas.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/render_scale.h"
#include "q1/q1_bsp.h"
#include "q1/q1_client.h"

tesselator_t tess;

static mface_t  **faces_head;
static mface_t  ***faces_next;
static uint32_t *faces_active;
static uint32_t faces_active_count;
static uint32_t faces_bucket_count;
static uint32_t faces_bucket_capacity;
static mface_t  *faces_alpha;
static bool     tess_const_color;
static float    tess_const_alpha = 1.0f;
static image_t *tess_pbr_image;
static surfflags_t tess_pbr_surf_flags;
static int      tess_pbr_step_id;
static GLuint   tess_deluxe_tex;
static float    tess_liquid_kind;

typedef struct {
    const mface_t *face;
    float          dist2;
} gl_alpha_sort_t;

static gl_alpha_sort_t *alpha_sort_buf;
static uint32_t         alpha_sort_cap;

void GL_ResetFaceBuckets(uint32_t num_buckets)
{
    faces_active_count = 0;
    if (num_buckets == 0) {
        Z_Free(faces_head);
        Z_Free(faces_next);
        Z_Free(faces_active);
        faces_head = NULL;
        faces_next = NULL;
        faces_active = NULL;
        faces_bucket_count = 0;
        faces_bucket_capacity = 0;
        return;
    }

    if (num_buckets > faces_bucket_capacity) {
        Z_Free(faces_head);
        Z_Free(faces_next);
        Z_Free(faces_active);
        faces_head = R_Mallocz(num_buckets * sizeof(*faces_head));
        faces_next = R_Mallocz(num_buckets * sizeof(*faces_next));
        faces_active = R_Mallocz(num_buckets * sizeof(*faces_active));
        faces_bucket_capacity = num_buckets;
    } else if (faces_head) {
        memset(faces_head, 0, num_buckets * sizeof(*faces_head));
    }

    faces_bucket_count = num_buckets;
    for (uint32_t i = 0; i < num_buckets; i++)
        faces_next[i] = &faces_head[i];
}

void GL_Flush2D(void)
{
    glStateBits_t bits;

    if (!tess.numverts)
        return;

    bits = GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE | tess.flags;
    if (bits & (GLS_BLEND_BLEND | GLS_BLEND_PREMUL | GLS_BLEND_ADD))
        bits &= ~GLS_ALPHATEST_ENABLE;

    Scrap_Upload();

    GL_BindTexture(TMU_TEXTURE, tess.texnum[TMU_TEXTURE]);
    GL_BindArrays(VA_2D);
    GL_StateBits(bits);
    GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);
    GL_DrawIndexed(SHOWTRIS_PIC);

    c.batchesDrawn2D++;

    tess.numindices = 0;
    tess.numverts = 0;
    tess.texnum[TMU_TEXTURE] = 0;
    tess.flags = 0;
}

#define PARTICLE_SIZE   (1 + M_SQRT1_2f)
#define PARTICLE_SCALE  (1 / (2 * PARTICLE_SIZE))

static void GL_FlushCustomParticles(GLuint texnum, glStateBits_t state, bool decal, bool depth_fade, int numverts)
{
    if (!numverts)
        return;

    if (decal && depth_fade)
        GL_ExtBits(GLSEXT_NONE);

    GL_BindTexture(TMU_TEXTURE, texnum);
    GL_StateBits(state);
    GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);

    if (decal) {
        qglEnable(GL_POLYGON_OFFSET_FILL);
        qglPolygonOffset(-1.0f, -2.0f);
    }

    GL_LockArrays(numverts);
    qglDrawArrays(GL_TRIANGLES, 0, numverts);
    if (gl_showtris->integer & SHOWTRIS_FX)
        GL_DrawOutlines(numverts, 0, NULL);
    GL_UnlockArrays();

    if (decal) {
        qglDisable(GL_POLYGON_OFFSET_FILL);
        if (depth_fade)
            GL_ExtBits(GLSEXT_DEPTH_FADE);
    }

    c.trisDrawn += numverts / 3;
    c.batchesDrawn++;
}

static void GL_DrawCustomParticles(bool depth_fade)
{
    GLuint cur_tex = 0;
    glStateBits_t cur_state = 0;
    bool cur_decal = false;
    int numverts = 0;
    vec_t *dst_vert = tess.vertices;

    for (int i = 0; i < glr.fd.num_particles; i++) {
        const particle_t *p = &glr.fd.particles[i];
        if (!p->image && !p->flags)
            continue;
        if (p->alpha <= 0.0f || p->scale <= 0.0f)
            continue;

        color_t color;
        if (p->color == -1)
            color = p->rgba;
        else
            color.u32 = d_8to24table[p->color & 0xff];
        if (p->brightness > 0.0f && p->brightness != 1.0f) {
            color.r = (byte)min(255, (int)(color.r * p->brightness + 0.5f));
            color.g = (byte)min(255, (int)(color.g * p->brightness + 0.5f));
            color.b = (byte)min(255, (int)(color.b * p->brightness + 0.5f));
        }
        color.a = (byte)Q_clipf((float)color.a * Q_clipf(p->alpha, 0.0f, 1.0f), 0.0f, 255.0f);
        if (!color.a)
            continue;

        GLuint texnum = TEXNUM_PARTICLE;
        if (p->image) {
            const image_t *img = IMG_ForHandle(p->image);
            if (img && img != R_NOTEXTURE)
                texnum = img->texnum;
        }

        const bool decal = (p->flags & PART_FLAG_DECAL) != 0;
        const bool additive = (p->flags & PART_FLAG_ADDITIVE) != 0;
        glStateBits_t state = (additive ? GLS_BLEND_ADD : GLS_BLEND_BLEND) |
                              GLS_DEPTHMASK_FALSE | glr.fog_bits;
        if (decal)
            state |= GLS_CULL_DISABLE;

        if (numverts && (texnum != cur_tex || state != cur_state || decal != cur_decal ||
                         numverts + 6 > TESS_MAX_VERTICES)) {
            GL_FlushCustomParticles(cur_tex, cur_state, cur_decal, depth_fade, numverts);
            numverts = 0;
            dst_vert = tess.vertices;
        }

        cur_tex = texnum;
        cur_state = state;
        cur_decal = decal;

        vec3_t origin, right, up;
        VectorCopy(p->origin, origin);

        float half;
        if (p->flags & (PART_FLAG_WORLD_SCALE | PART_FLAG_DECAL)) {
            half = max(p->scale, 0.1f) * 0.75f;
        } else {
            vec3_t transformed;
            VectorSubtract(p->origin, glr.fd.vieworg, transformed);
            float dist = DotProduct(transformed, glr.viewaxis[0]);
            float scale = 1.0f;
            if (dist > 20.0f)
                scale += dist * 0.004f;
            half = scale * gl_partscale->value * p->scale * 0.5f;
        }

        if (decal) {
            vec3_t n, ref, t1, t2;
            VectorCopy(p->dir, n);
            if (VectorNormalize(n) < 0.001f)
                VectorSet(n, 0.0f, 0.0f, 1.0f);
            VectorMA(origin, 0.5f, n, origin);
            if (fabsf(n[2]) > 0.9f)
                VectorSet(ref, 1.0f, 0.0f, 0.0f);
            else
                VectorSet(ref, 0.0f, 0.0f, 1.0f);
            CrossProduct(n, ref, t1);
            VectorNormalize(t1);
            CrossProduct(n, t1, t2);
            if (p->angle != 0.0f) {
                float rad = DEG2RAD(p->angle);
                float cs = cosf(rad), sn = sinf(rad);
                for (int j = 0; j < 3; j++) {
                    right[j] = (t1[j] * cs + t2[j] * sn) * half;
                    up[j]    = (-t1[j] * sn + t2[j] * cs) * half;
                }
            } else {
                VectorScale(t1, half, right);
                VectorScale(t2, half, up);
            }
        } else {
            /* viewaxis[1] is left, viewaxis[2] is up */
            vec3_t base_r, base_u;
            VectorNegate(glr.viewaxis[1], base_r);
            VectorCopy(glr.viewaxis[2], base_u);
            if (p->angle != 0.0f) {
                float rad = DEG2RAD(p->angle);
                float cs = cosf(rad), sn = sinf(rad);
                for (int j = 0; j < 3; j++) {
                    right[j] = (base_r[j] * cs + base_u[j] * sn) * half;
                    up[j]    = (-base_r[j] * sn + base_u[j] * cs) * half;
                }
            } else {
                VectorScale(base_r, half, right);
                VectorScale(base_u, half, up);
            }
        }

        vec3_t v0, v1, v2, v3;
        for (int j = 0; j < 3; j++) {
            v0[j] = origin[j] - right[j] - up[j]; /* bottom-left  (0, 1) */
            v1[j] = origin[j] - right[j] + up[j]; /* top-left     (0, 0) */
            v2[j] = origin[j] + right[j] + up[j]; /* top-right    (1, 0) */
            v3[j] = origin[j] + right[j] - up[j]; /* bottom-right (1, 1) */
        }

        /* Triangle 0: v0, v1, v2 */
        VectorCopy(v0, dst_vert +  0); dst_vert[ 3] = 0.0f; dst_vert[ 4] = 1.0f; WN32(dst_vert +  5, color.u32);
        VectorCopy(v1, dst_vert +  6); dst_vert[ 9] = 0.0f; dst_vert[10] = 0.0f; WN32(dst_vert + 11, color.u32);
        VectorCopy(v2, dst_vert + 12); dst_vert[15] = 1.0f; dst_vert[16] = 0.0f; WN32(dst_vert + 17, color.u32);
        /* Triangle 1: v0, v2, v3 */
        VectorCopy(v0, dst_vert + 18); dst_vert[21] = 0.0f; dst_vert[22] = 1.0f; WN32(dst_vert + 23, color.u32);
        VectorCopy(v2, dst_vert + 24); dst_vert[27] = 1.0f; dst_vert[28] = 0.0f; WN32(dst_vert + 29, color.u32);
        VectorCopy(v3, dst_vert + 30); dst_vert[33] = 1.0f; dst_vert[34] = 1.0f; WN32(dst_vert + 35, color.u32);

        dst_vert += 36;
        numverts += 6;
    }

    GL_FlushCustomParticles(cur_tex, cur_state, cur_decal, depth_fade, numverts);
}

void GL_DrawParticles(void)
{
    glCpuProfileGuard_t cpu = GL_ProfileCpuBegin(GL_CPU_PROFILE_PARTICLES);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("particles");
    const particle_t *p;
    int total, count;
    vec3_t transformed;
    vec_t scale, scale2, dist;
    color_t color;
    int numverts;
    vec_t *dst_vert;
    glStateBits_t bits;

    if (!glr.fd.num_particles) {
        GL_DebugGroupEnd(&debug_group);
        GL_ProfileCpuEnd(&cpu);
        return;
    }

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_LoadUniforms();
    GL_BindArrays(VA_EFFECT);

    const bool depth_fade = r_depthFade && r_depthFade->integer &&
        gl_static.use_shaders && glr.framebuffer_bound &&
        gl_static.postfx_dof && !(gl_showtris->integer & SHOWTRIS_FX) &&
        GL_CopySceneDepthForFX();
    const uint64_t df_ext = depth_fade ? GLSEXT_DEPTH_FADE : GLSEXT_NONE;
    if (depth_fade) {
        GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
            ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
        GL_BindTexture(TMU_REFLECT, depth_tex);
        GL_ExtBits(df_ext);
    }

    int std_count = 0;
    int custom_count = 0;
    for (int i = 0; i < glr.fd.num_particles; i++) {
        if (glr.fd.particles[i].image || glr.fd.particles[i].flags)
            custom_count++;
        else
            std_count++;
    }

    bits = (gl_partstyle->integer ? GLS_BLEND_ADD : GLS_BLEND_BLEND) | GLS_DEPTHMASK_FALSE | glr.fog_bits;

    if (std_count > 0) {
        const int pstyle = r_particles_style
            ? R_Particles_ClampStyle(r_particles_style->integer)
            : R_PARTICLES_CLASSIC;
        if (pstyle >= R_PARTICLES_ENHANCED && !(gl_showtris->integer & SHOWTRIS_FX)) {
            GL_EnsureParticleAtlas();
            const bool cam_underwater = (glr.fd.rdflags & RDF_UNDERWATER) != 0;
            r_rend18_params_t r18_p;
            R_BlueNoise_GetParams(&r18_p);
            const r_gi_grid_t *smoke_gi = r18_p.smoke_lighting ? R_MapLights_GetGiGrid() : NULL;
            for (int pass = 0; pass < 2; pass++) {
                const bool want_add = (pass == 1);
                const glStateBits_t pbits =
                    (want_add ? GLS_BLEND_ADD : GLS_BLEND_BLEND) |
                    GLS_DEPTHMASK_FALSE | glr.fog_bits;
                GL_BindTexture(TMU_TEXTURE, TEXNUM_PARTICLE_ATLAS);
                GL_StateBits(pbits);
                GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);

                dst_vert = tess.vertices;
                numverts = 0;
                p = glr.fd.particles;
                for (int i = 0; i < glr.fd.num_particles; i++, p++) {
                    if (p->image || p->flags)
                        continue;
                    if (p->color == -1)
                        color = p->rgba;
                    else
                        color.u32 = d_8to24table[p->color & 0xff];

                    r_particle_tile_t tile;
                    bool is_add = false;
                    float smult = 1.0f;
                    R_Particle_ClassifyEnhanced(color, p->alpha, cam_underwater,
                                                &tile, &is_add, &smult);
                    if (is_add != want_add)
                        continue;

                    if (numverts + 6 > TESS_MAX_VERTICES) {
                        GL_LockArrays(numverts);
                        qglDrawArrays(GL_TRIANGLES, 0, numverts);
                        GL_UnlockArrays();
                        c.trisDrawn += numverts / 3;
                        c.batchesDrawn++;
                        dst_vert = tess.vertices;
                        numverts = 0;
                    }

                    VectorSubtract(p->origin, glr.fd.vieworg, transformed);
                    dist = DotProduct(transformed, glr.viewaxis[0]);
                    scale = 1.0f;
                    if (dist > 20.0f)
                        scale += dist * 0.004f;
                    scale *= gl_partscale->value * p->scale * smult * 0.65f;

                    vec3_t ax_r, ax_u;
                    if (tile == R_PART_TILE_SPARK) {
                        /* Stretch spark along deterministic screen-space streak angle */
                        float ang = (float)((i * 73) & 255) * (2.0f * M_PIf / 256.0f);
                        float ca = cosf(ang), sa = sinf(ang);
                        for (int k = 0; k < 3; k++) {
                            ax_r[k] = (glr.viewaxis[1][k] * ca + glr.viewaxis[2][k] * sa) * (scale * 1.45f);
                            ax_u[k] = (-glr.viewaxis[1][k] * sa + glr.viewaxis[2][k] * ca) * (scale * 0.72f);
                        }
                    } else {
                        VectorScale(glr.viewaxis[1], scale, ax_r);
                        VectorScale(glr.viewaxis[2], scale, ax_u);
                    }

                    const float u0 = (float)tile * 0.25f + (1.0f / (float)R_PARTICLE_ATLAS_WIDTH);
                    const float u1 = (float)(tile + 1) * 0.25f - (1.0f / (float)R_PARTICLE_ATLAS_WIDTH);
                    color.a = (byte)Q_clip((int)(color.a * p->alpha), 0, 255);
                    if (r18_p.smoke_lighting && !is_add &&
                        R_Rend18_IsSmokeParticle(p->color, (tile == R_PART_TILE_SMOKE) ? 1 : 0)) {
                        vec3_t env_l = { 0.45f, 0.45f, 0.48f };
                        if (smoke_gi && smoke_gi->valid) {
                            float sky_w = 0.0f;
                            R_MapLights_SampleGiGridCpu(smoke_gi, p->origin, env_l, &sky_w);
                        } else {
                            GL_LightPointEx(p->origin, env_l, false);
                        }
                        for (int k = 0; k < 3; ++k) {
                            env_l[k] = Q_clipf(env_l[k] * 0.95f + 0.22f, 0.15f, 1.15f);
                        }
                        float env_lum = 0.2126f * env_l[0] + 0.7152f * env_l[1] + 0.0722f * env_l[2];
                        float absorb = Q_clipf(0.35f + env_lum * 0.75f, 0.20f, 1.0f);
                        color.u8[0] = (byte)Q_clip((int)lroundf((float)color.u8[0] * env_l[0]), 0, 255);
                        color.u8[1] = (byte)Q_clip((int)lroundf((float)color.u8[1] * env_l[1]), 0, 255);
                        color.u8[2] = (byte)Q_clip((int)lroundf((float)color.u8[2] * env_l[2]), 0, 255);
                        color.a = (byte)Q_clip((int)lroundf((float)color.a * absorb), 0, 255);
                    }

                    vec3_t q0, q1, q2, q3;
                    for (int k = 0; k < 3; k++) {
                        q0[k] = p->origin[k] - ax_r[k] - ax_u[k];
                        q1[k] = p->origin[k] + ax_r[k] - ax_u[k];
                        q2[k] = p->origin[k] + ax_r[k] + ax_u[k];
                        q3[k] = p->origin[k] - ax_r[k] + ax_u[k];
                    }

                    VectorCopy(q0, dst_vert +  0); dst_vert[ 3] = u0; dst_vert[ 4] = 1.0f; WN32(dst_vert +  5, color.u32);
                    VectorCopy(q1, dst_vert +  6); dst_vert[ 9] = u1; dst_vert[10] = 1.0f; WN32(dst_vert + 11, color.u32);
                    VectorCopy(q2, dst_vert + 12); dst_vert[15] = u1; dst_vert[16] = 0.0f; WN32(dst_vert + 17, color.u32);
                    VectorCopy(q0, dst_vert + 18); dst_vert[21] = u0; dst_vert[22] = 1.0f; WN32(dst_vert + 23, color.u32);
                    VectorCopy(q2, dst_vert + 24); dst_vert[27] = u1; dst_vert[28] = 0.0f; WN32(dst_vert + 29, color.u32);
                    VectorCopy(q3, dst_vert + 30); dst_vert[33] = u0; dst_vert[34] = 0.0f; WN32(dst_vert + 35, color.u32);

                    dst_vert += 36;
                    numverts += 6;
                }

                if (numverts > 0) {
                    GL_LockArrays(numverts);
                    qglDrawArrays(GL_TRIANGLES, 0, numverts);
                    GL_UnlockArrays();
                    c.trisDrawn += numverts / 3;
                    c.batchesDrawn++;
                }
            }
            goto draw_custom;
        }

        /* PERF-09: GPU-instanced particle path (1 draw call, zero CPU billboard expansion) */
        if (r_gl_instancing && r_gl_instancing->integer && gl_static.use_shaders &&
            (gl_config.caps & (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED)) ==
                (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED) &&
            qglDrawArraysInstanced && qglBindBufferRange && !(gl_showtris->integer & SHOWTRIS_FX)) {
            const size_t hdr_bytes = sizeof(glParticleHeader_t);
            const size_t total_bytes = hdr_bytes + (size_t)std_count * sizeof(glParticleInstance_t);
            static byte stack_buf[sizeof(glParticleHeader_t) + 1024u * sizeof(glParticleInstance_t)];
            byte *staging = (total_bytes <= sizeof(stack_buf)) ? stack_buf : malloc(total_bytes);
            if (staging) {
                glParticleHeader_t *hdr = (glParticleHeader_t *)staging;
                VectorCopy(glr.viewaxis[1], hdr->view_right);
                hdr->view_right[3] = gl_partscale->value;
                VectorCopy(glr.viewaxis[2], hdr->view_up);
                hdr->view_up[3] = 0.0f;
                VectorCopy(glr.viewaxis[0], hdr->view_forward);
                hdr->view_forward[3] = 0.0f;
                VectorCopy(glr.fd.vieworg, hdr->view_origin);
                hdr->view_origin[3] = 0.0f;

                glParticleInstance_t *dst = (glParticleInstance_t *)(staging + hdr_bytes);
                p = glr.fd.particles;
                for (int i = 0; i < glr.fd.num_particles; i++, p++) {
                    if (p->image || p->flags)
                        continue;
                    VectorCopy(p->origin, dst->origin_scale);
                    dst->origin_scale[3] = p->scale;
                    if (p->color == -1)
                        color = p->rgba;
                    else
                        color.u32 = d_8to24table[p->color & 0xff];
                    dst->color[0] = color.r * (1.0f / 255.0f);
                    dst->color[1] = color.g * (1.0f / 255.0f);
                    dst->color[2] = color.b * (1.0f / 255.0f);
                    dst->color[3] = (color.a * p->alpha) * (1.0f / 255.0f);
                    dst++;
                }

                GLuint inst_ssbo = 0;
                GLintptr inst_offset = 0;
                const bool uploaded = GL_AllocInstanceSsbo(staging, total_bytes,
                                                           &inst_ssbo, &inst_offset);
                if (staging != stack_buf)
                    free(staging);

                if (uploaded) {
                    qglBindBufferRange(GL_SHADER_STORAGE_BUFFER, SSBO_INSTANCE_DATA,
                                       inst_ssbo, inst_offset, (GLsizeiptr)total_bytes);

                    GL_BindTexture(TMU_TEXTURE, TEXNUM_PARTICLE);
                    GL_ExtBits(GLSEXT_INSTANCED_PARTICLE | df_ext);
                    GL_StateBits(bits);
                    GL_ArrayBits(GLA_NONE);
                    GL_LoadUniforms();
                    qglDrawArraysInstanced(GL_TRIANGLES, 0, 3, std_count);
                    GL_ExtBits(df_ext);

                    c.trisDrawn += std_count;
                    c.batchesDrawn++;
                    goto draw_custom;
                }
            }
        }

        p = glr.fd.particles;
        total = glr.fd.num_particles;
        int idx = 0;
        while (idx < total) {
            GL_BindTexture(TMU_TEXTURE, TEXNUM_PARTICLE);
            GL_StateBits(bits);
            GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);

            dst_vert = tess.vertices;
            numverts = 0;
            count = TESS_MAX_VERTICES / 3;
            while (idx < total && count > 0) {
                const particle_t *cur = &p[idx++];
                if (cur->image || cur->flags)
                    continue;

                VectorSubtract(cur->origin, glr.fd.vieworg, transformed);
                dist = DotProduct(transformed, glr.viewaxis[0]);

                scale = 1.0f;
                if (dist > 20)
                    scale += dist * 0.004f;
                scale *= gl_partscale->value * cur->scale;
                scale2 = scale * PARTICLE_SCALE;

                VectorMA(cur->origin, scale2, glr.viewaxis[1], dst_vert);
                VectorMA(dst_vert, -scale2, glr.viewaxis[2], dst_vert);
                VectorMA(dst_vert,  scale,  glr.viewaxis[2], dst_vert +  6);
                VectorMA(dst_vert, -scale,  glr.viewaxis[1], dst_vert + 12);

                dst_vert[ 3] = 0;               dst_vert[ 4] = 0;
                dst_vert[ 9] = 0;               dst_vert[10] = PARTICLE_SIZE;
                dst_vert[15] = PARTICLE_SIZE;   dst_vert[16] = 0;

                if (cur->color == -1)
                    color = cur->rgba;
                else
                    color.u32 = d_8to24table[cur->color & 0xff];
                color.a *= cur->alpha;

                WN32(dst_vert +  5, color.u32);
                WN32(dst_vert + 11, color.u32);
                WN32(dst_vert + 17, color.u32);

                dst_vert += 18;
                numverts += 3;
                count--;
            }

            if (numverts > 0) {
                GL_LockArrays(numverts);
                qglDrawArrays(GL_TRIANGLES, 0, numverts);

                if (gl_showtris->integer & SHOWTRIS_FX)
                    GL_DrawOutlines(numverts, 0, NULL);

                GL_UnlockArrays();
            }
        }
    }

draw_custom:
    if (custom_count > 0)
        GL_DrawCustomParticles(depth_fade);
    if (depth_fade)
        GL_ExtBits(GLSEXT_NONE);

    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
}

/* REND-15: Depth-occluded HDR light coronas (soft additive billboards with GPU depth-fade). */
void GL_DrawCoronas(void)
{
    if ((glr.fd.rdflags & RDF_NOWORLDMODEL) || !gl_static.use_shaders) {
        return;
    }
    uint32_t ml_count = 0;
    const r_map_light_t *mls = R_MapLights_GetExtractedLights(&ml_count);
    r_corona_draw_t coronas[R_CORONA_MAX_DRAW];
    uint32_t count = R_Coronas_Collect(&glr.fd, mls, ml_count, coronas, R_CORONA_MAX_DRAW);
    if (count == 0) {
        return;
    }

    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-15 HDR Coronas");
    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_LoadUniforms();
    GL_BindArrays(VA_EFFECT);
    const bool depth_fade = gl_static.use_shaders && glr.framebuffer_bound &&
                            gl_static.postfx_dof && !(gl_showtris->integer & SHOWTRIS_FX) &&
                            GL_CopySceneDepthForFX();
    if (depth_fade) {
        GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
            ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
        GL_BindTexture(TMU_REFLECT, depth_tex);
        GL_ExtBits(GLSEXT_DEPTH_FADE);
    }

    GL_BindTexture(TMU_TEXTURE, TEXNUM_PARTICLE);
    glStateBits_t state = GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE | glr.fog_bits;
    if (glr.framebuffer_bound && gl_bloom->integer && gl_static.postfx_bloom_mrt) {
        state |= GLS_BLOOM_GENERATE | GLS_BLOOM_SHELL;
    }
    GL_StateBits(state);
    GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);

    vec_t *dst_vert = tess.vertices;
    uint32_t emitted = 0;
    for (uint32_t i = 0; i < count && emitted < R_CORONA_MAX_DRAW; ++i) {
        const r_corona_draw_t *co = &coronas[i];
        float r = co->radius;
        color_t c;
        c.r = (byte)Q_clip((int)lroundf(co->color[0] * 255.0f), 0, 255);
        c.g = (byte)Q_clip((int)lroundf(co->color[1] * 255.0f), 0, 255);
        c.b = (byte)Q_clip((int)lroundf(co->color[2] * 255.0f), 0, 255);
        c.a = (byte)Q_clip((int)lroundf(Q_clipf(co->intensity * 0.42f, 0.0f, 1.0f) * 255.0f), 0, 255);
        if (c.a == 0) {
            continue;
        }
        vec3_t right, up;
        VectorScale(glr.viewaxis[1], r, right);
        VectorScale(glr.viewaxis[2], r, up);
        vec3_t q0, q1, q2, q3;
        for (int k = 0; k < 3; ++k) {
            q0[k] = co->origin[k] - right[k] - up[k];
            q1[k] = co->origin[k] + right[k] - up[k];
            q2[k] = co->origin[k] + right[k] + up[k];
            q3[k] = co->origin[k] - right[k] + up[k];
        }
        VectorCopy(q0, dst_vert +  0); dst_vert[ 3] = 0.0f; dst_vert[ 4] = 1.0f; WN32(dst_vert +  5, c.u32);
        VectorCopy(q1, dst_vert +  6); dst_vert[ 9] = 1.0f; dst_vert[10] = 1.0f; WN32(dst_vert + 11, c.u32);
        VectorCopy(q2, dst_vert + 12); dst_vert[15] = 1.0f; dst_vert[16] = 0.0f; WN32(dst_vert + 17, c.u32);
        VectorCopy(q0, dst_vert + 18); dst_vert[21] = 0.0f; dst_vert[22] = 1.0f; WN32(dst_vert + 23, c.u32);
        VectorCopy(q2, dst_vert + 24); dst_vert[27] = 1.0f; dst_vert[28] = 0.0f; WN32(dst_vert + 29, c.u32);
        VectorCopy(q3, dst_vert + 30); dst_vert[33] = 0.0f; dst_vert[34] = 0.0f; WN32(dst_vert + 35, c.u32);
        dst_vert += 36;
        emitted++;
    }

    if (emitted > 0) {
        GL_LockArrays((int)(emitted * 6u));
        qglDrawArrays(GL_TRIANGLES, 0, (GLsizei)(emitted * 6u));
        GL_UnlockArrays();
        c.trisDrawn += emitted * 2u;
        c.batchesDrawn++;
    }

    if (depth_fade) {
        GL_ExtBits(GLSEXT_NONE);
    }
    GL_DebugGroupEnd(&dbg);
}

static void GL_FlushBeamSegments(void)
{
    if (!tess.numindices)
        return;

    glStateBits_t state = GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE | glr.fog_bits;
    glArrayBits_t array = GLA_VERTEX | GLA_COLOR;
    GLuint texnum = TEXNUM_BEAM;

    if (gl_beamstyle->integer)
        texnum = TEXNUM_WHITE;
    else
        array |= GLA_TC;

    if (glr.framebuffer_bound && gl_bloom->integer && gl_static.postfx_bloom_mrt)
        state |= GLS_BLOOM_GENERATE | GLS_BLOOM_SHELL;

    GL_BindTexture(TMU_TEXTURE, texnum);
    GL_StateBits(state);
    GL_ArrayBits(array);
    GL_DrawIndexed(SHOWTRIS_FX);

    tess.numverts = tess.numindices = 0;
}

#define BEAM_POINTS   12

static void GL_DrawPolyBeam(const vec3_t *segments, int num_segments, color_t color, float width)
{
    int i, j, k, firstvert;
    vec3_t points[BEAM_POINTS];
    vec3_t dir, right, up;
    vec_t *dst_vert;
    glIndex_t *dst_indices;

    VectorSubtract(segments[num_segments], segments[0], dir);
    if (VectorNormalize(dir) < 0.1f)
        return;

    MakeNormalVectors(dir, right, up);
    VectorScale(right, width, right);

    if (q_unlikely(tess.numverts + BEAM_POINTS * (num_segments + 1) > TESS_MAX_VERTICES ||
                   tess.numindices + BEAM_POINTS * 6 * num_segments > TESS_MAX_INDICES))
        GL_FlushBeamSegments();

    dst_vert = tess.vertices + tess.numverts * 4;

    for (i = 0; i < BEAM_POINTS; i++) {
        RotatePointAroundVector(points[i], dir, right, (360.0f / BEAM_POINTS) * i);
        VectorAdd(points[i], segments[0], dst_vert);
        WN32(dst_vert + 3, color.u32);
        dst_vert += 4;
    }

    dst_indices = tess.indices + tess.numindices;
    firstvert = tess.numverts;

    for (i = 1; i <= num_segments; i++) {
        for (j = 0; j < BEAM_POINTS; j++) {
            VectorAdd(points[j], segments[i], dst_vert);
            WN32(dst_vert + 3, color.u32);
            dst_vert += 4;

            k = (j + 1) % BEAM_POINTS;
            dst_indices[0] = firstvert + j;
            dst_indices[1] = firstvert + j + BEAM_POINTS;
            dst_indices[2] = firstvert + k + BEAM_POINTS;
            dst_indices[3] = firstvert + j;
            dst_indices[4] = firstvert + k + BEAM_POINTS;
            dst_indices[5] = firstvert + k;
            dst_indices += 6;
        }
        firstvert += BEAM_POINTS;
    }

    tess.numverts += BEAM_POINTS * (num_segments + 1);
    tess.numindices += BEAM_POINTS * 6 * num_segments;
}

static void GL_DrawSimpleBeam(const vec3_t start, const vec3_t end, color_t color, float width)
{
    vec3_t d1, d2, d3;
    vec_t *dst_vert;
    glIndex_t *dst_indices;

    VectorSubtract(end, start, d1);
    VectorSubtract(glr.fd.vieworg, start, d2);
    CrossProduct(d1, d2, d3);
    if (VectorNormalize(d3) < 0.1f)
        return;
    VectorScale(d3, width, d3);

    if (q_unlikely(tess.numverts + 4 > TESS_MAX_VERTICES ||
                   tess.numindices + 6 > TESS_MAX_INDICES))
        GL_FlushBeamSegments();

    dst_vert = tess.vertices + tess.numverts * 6;
    VectorAdd(start, d3, dst_vert);
    VectorSubtract(start, d3, dst_vert + 6);
    VectorSubtract(end, d3, dst_vert + 12);
    VectorAdd(end, d3, dst_vert + 18);

    dst_vert[ 3] = 0; dst_vert[ 4] = 0;
    dst_vert[ 9] = 1; dst_vert[10] = 0;
    dst_vert[15] = 1; dst_vert[16] = 1;
    dst_vert[21] = 0; dst_vert[22] = 1;

    WN32(dst_vert +  5, color.u32);
    WN32(dst_vert + 11, color.u32);
    WN32(dst_vert + 17, color.u32);
    WN32(dst_vert + 23, color.u32);

    dst_indices = tess.indices + tess.numindices;
    dst_indices[0] = tess.numverts + 0;
    dst_indices[1] = tess.numverts + 2;
    dst_indices[2] = tess.numverts + 3;
    dst_indices[3] = tess.numverts + 0;
    dst_indices[4] = tess.numverts + 1;
    dst_indices[5] = tess.numverts + 2;

    tess.numverts += 4;
    tess.numindices += 6;
}

#define MIN_LIGHTNING_SEGMENTS      3
#define MAX_LIGHTNING_SEGMENTS      7
#define MIN_SEGMENT_LENGTH          16

static void GL_DrawLightningBeam(const vec3_t start, const vec3_t end, color_t color, float width)
{
    vec3_t dir, segments[MAX_LIGHTNING_SEGMENTS + 1];
    vec3_t right, up;
    vec_t length, segment_length;
    int i, num_segments, max_segments;

    VectorSubtract(end, start, dir);
    length = VectorNormalize(dir);

    max_segments = Q_clip(length / MIN_SEGMENT_LENGTH, 1, MAX_LIGHTNING_SEGMENTS);

    if (max_segments <= MIN_LIGHTNING_SEGMENTS)
        num_segments = max_segments;
    else
        num_segments = MIN_LIGHTNING_SEGMENTS + Com_SlowRand() % (max_segments - MIN_LIGHTNING_SEGMENTS + 1);

    if (num_segments > 1)
        MakeNormalVectors(dir, right, up);

    segment_length = length / num_segments;
    for (i = 1; i < num_segments; i++) {
        vec3_t point;
        float offs;

        VectorMA(start, i * segment_length, dir, point);

        offs = Com_SlowCrand() * (segment_length * 0.35f);
        VectorMA(point, offs, right, point);

        offs = Com_SlowCrand() * (segment_length * 0.35f);
        VectorMA(point, offs, up, segments[i]);
    }

    VectorCopy(start, segments[0]);
    VectorCopy(end, segments[i]);

    if (gl_beamstyle->integer) {
        GL_DrawPolyBeam(segments, num_segments, color, width);
    } else {
        for (i = 0; i < num_segments; i++)
            GL_DrawSimpleBeam(segments[i], segments[i + 1], color, width);
    }
}

void GL_DrawBeams(void)
{
    glCpuProfileGuard_t cpu = GL_ProfileCpuBegin(GL_CPU_PROFILE_BEAMS);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("beams");
    vec3_t segs[2];
    color_t color;
    float width, scale;
    const entity_t *ent;

    if (!glr.ents.beams) {
        GL_DebugGroupEnd(&debug_group);
        GL_ProfileCpuEnd(&cpu);
        return;
    }

    GL_LoadMatrix(gl_identity, glr.viewmatrix);

    if (gl_beamstyle->integer) {
        GL_BindArrays(VA_NULLMODEL);
        scale = 0.5f;
    } else {
        GL_BindArrays(VA_EFFECT);
        scale = 1.2f;
    }

    for (ent = glr.ents.beams; ent; ent = ent->next) {
        VectorCopy(ent->origin, segs[0]);
        VectorCopy(ent->oldorigin, segs[1]);

        if (ent->skinnum == -1)
            color = ent->rgba;
        else
            color.u32 = d_8to24table[ent->skinnum & 0xff];
        color.a *= ent->alpha;

        width = abs((int16_t)ent->frame) * scale;

        if (ent->flags & RF_GLOW)
            GL_DrawLightningBeam(segs[0], segs[1], color, width);
        else if (gl_beamstyle->integer)
            GL_DrawPolyBeam(segs, 1, color, width);
        else
            GL_DrawSimpleBeam(segs[0], segs[1], color, width);
    }

    GL_FlushBeamSegments();
    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
}

static void GL_FlushFlares(void)
{
    if (!tess.numindices)
        return;

    GL_BindTexture(TMU_TEXTURE, tess.texnum[TMU_TEXTURE]);
    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE | GLS_BLEND_ADD |
                 glr.fog_bits | tess.flags);
    GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);
    GL_DrawIndexed(SHOWTRIS_FX);

    tess.numverts = tess.numindices = 0;
    tess.texnum[TMU_TEXTURE] = 0;
    tess.flags = 0;
}

void GL_DrawFlares(void)
{
    static const byte indices[12] = { 0, 2, 3, 0, 3, 4, 0, 4, 1, 0, 1, 2 };
    static const float tcoords[10] = { 0.5f, 0.5f, 0, 1, 0, 0, 1, 0, 1, 1 };
    vec3_t up, down, left, right;
    color_t inner, outer;
    vec_t *dst_vert;
    glIndex_t *dst_indices;
    GLuint result;
    const entity_t *ent;
    const image_t *image;
    glquery_t *q;
    float scale;
    bool def;
    int i;

    if (!glr.ents.flares)
        return;

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_BindArrays(VA_EFFECT);

    for (ent = glr.ents.flares; ent; ent = ent->next) {
        q = HashMap_Lookup(glquery_t, gl_static.queries, &ent->skinnum);
        if (!q)
            continue;

        if (q->pending && q->timestamp != com_eventTime) {
            if (gl_config.caps & QGL_CAP_QUERY_RESULT_NO_WAIT) {
                result = -1;
                qglGetQueryObjectuiv(q->query, GL_QUERY_RESULT_NO_WAIT, &result);
                if (result != -1) {
                    q->visible = result;
                    q->pending = false;
                }
            } else {
                qglGetQueryObjectuiv(q->query, GL_QUERY_RESULT_AVAILABLE, &result);
                if (result) {
                    qglGetQueryObjectuiv(q->query, GL_QUERY_RESULT, &result);
                    q->visible = result;
                    q->pending = false;
                }
            }
        }

        GL_AdvanceValue(&q->frac, q->visible, gl_flarespeed->value);
        if (!q->frac)
            continue;

        image = IMG_ForHandle(ent->skin);

        if (q_unlikely(tess.numverts + 5 > TESS_MAX_VERTICES ||
                       tess.numindices + 12 > TESS_MAX_INDICES) ||
            (tess.numindices && tess.texnum[TMU_TEXTURE] != image->texnum))
            GL_FlushFlares();

        tess.texnum[TMU_TEXTURE] = image->texnum;

        def = image->flags & IF_DEFAULT_FLARE;
        if (def)
            tess.flags |= GLS_DEFAULT_FLARE;

        scale = (25 << def) * (ent->scale[0] * q->frac);

        if (ent->flags & RF_FLARE_LOCK_ANGLE) {
            VectorScale(glr.viewaxis[1],  scale, left);
            VectorScale(glr.viewaxis[1], -scale, right);
            VectorScale(glr.viewaxis[2], -scale, down);
            VectorScale(glr.viewaxis[2],  scale, up);
        } else {
            vec3_t dir, r, u;
            VectorSubtract(ent->origin, glr.fd.vieworg, dir);
            VectorNormalize(dir);
            MakeNormalVectors(dir, r, u);
            VectorScale(r, -scale, left);
            VectorScale(r,  scale, right);
            VectorScale(u, -scale, down);
            VectorScale(u,  scale, up);
        }

        dst_vert = tess.vertices + tess.numverts * 6;

        VectorCopy(ent->origin, dst_vert);
        VectorAdd3(ent->origin, down, left,  dst_vert +  6);
        VectorAdd3(ent->origin, up,   left,  dst_vert + 12);
        VectorAdd3(ent->origin, up,   right, dst_vert + 18);
        VectorAdd3(ent->origin, down, right, dst_vert + 24);

        for (i = 0; i < 5; i++) {
            dst_vert[i * 6 + 3] = tcoords[i * 2 + 0];
            dst_vert[i * 6 + 4] = tcoords[i * 2 + 1];
        }

        inner.u32 = ent->rgba.u32;
        inner.a = (128 + def * 32) * (ent->alpha * q->frac);
        outer.u32 = inner.u32;

        if (ent->flags & (RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE)) {
            VectorClear(outer.u8);
            if (ent->flags & RF_SHELL_RED)
                outer.r = 255;
            if (ent->flags & RF_SHELL_GREEN)
                outer.g = 255;
            if (ent->flags & RF_SHELL_BLUE)
                outer.b = 255;
            tess.flags |= GLS_SHADE_SMOOTH;
        }

        WN32(dst_vert +  5, inner.u32);
        WN32(dst_vert + 11, outer.u32);
        WN32(dst_vert + 17, outer.u32);
        WN32(dst_vert + 23, outer.u32);
        WN32(dst_vert + 29, outer.u32);

        dst_indices = tess.indices + tess.numindices;
        for (i = 0; i < 12; i++)
            dst_indices[i] = tess.numverts + indices[i];

        tess.numverts += 5;
        tess.numindices += 12;
    }

    GL_FlushFlares();
}

#define ATTR_FLOAT(a, b, c) { a, false, b * sizeof(GLfloat), c * sizeof(GLfloat) }
#define ATTR_UBYTE(a, b, c) { a, true,  b * sizeof(GLfloat), c * sizeof(GLfloat) }

static const glVaDesc_t arraydescs[VA_TOTAL][VERT_ATTR_COUNT] = {
    [VA_SPRITE] = {
        [VERT_ATTR_POS] = ATTR_FLOAT(3, 5, 0),
        [VERT_ATTR_TC]  = ATTR_FLOAT(2, 5, 3),
    },
    [VA_EFFECT] = {
        [VERT_ATTR_POS]   = ATTR_FLOAT(3, 6, 0),
        [VERT_ATTR_TC]    = ATTR_FLOAT(2, 6, 3),
        [VERT_ATTR_COLOR] = ATTR_UBYTE(4, 6, 5),
    },
    [VA_NULLMODEL] = {
        [VERT_ATTR_POS]   = ATTR_FLOAT(3, 4, 0),
        [VERT_ATTR_COLOR] = ATTR_UBYTE(4, 4, 3),
    },
    [VA_OCCLUDE] = {
        [VERT_ATTR_POS] = ATTR_FLOAT(3, 3, 0),
    },
    [VA_SHADOW_ALPHA] = {
        [VERT_ATTR_POS] = ATTR_FLOAT(3, 5, 0),
        [VERT_ATTR_TC] = ATTR_FLOAT(2, 5, 3),
    },
    [VA_POSTPROCESS] = {
        [VERT_ATTR_POS] = ATTR_FLOAT(2, 4, 0),
        [VERT_ATTR_TC]  = ATTR_FLOAT(2, 4, 2),
    },
    [VA_MESH_SHADE] = {
        [VERT_ATTR_POS]   = ATTR_FLOAT(3, MESH_SHADE_VERTEX_SIZE, 0),
        [VERT_ATTR_COLOR] = ATTR_FLOAT(4, MESH_SHADE_VERTEX_SIZE, 3),
    },
    [VA_MESH_FLAT] = {
        [VERT_ATTR_POS]    = ATTR_FLOAT(3, MESH_FLAT_VERTEX_SIZE, 0),
        [VERT_ATTR_NORMAL] = ATTR_FLOAT(3, MESH_FLAT_VERTEX_SIZE, 3),
    },
    [VA_2D] = {
        [VERT_ATTR_POS]   = ATTR_FLOAT(2, 5, 0),
        [VERT_ATTR_TC]    = ATTR_FLOAT(2, 5, 2),
        [VERT_ATTR_COLOR] = ATTR_UBYTE(4, 5, 4),
    },
    [VA_3D] = {
        [VERT_ATTR_POS]    = ATTR_FLOAT(3, VERTEX_SIZE, 0),
        [VERT_ATTR_TC]     = ATTR_FLOAT(2, VERTEX_SIZE, 4),
        [VERT_ATTR_LMTC]   = ATTR_FLOAT(2, VERTEX_SIZE, 6),
        [VERT_ATTR_COLOR]  = ATTR_UBYTE(4, VERTEX_SIZE, 3),
        [VERT_ATTR_NORMAL] = ATTR_FLOAT(3, VERTEX_SIZE, 8),
    },
    [VA_DECAL] = {
        [VERT_ATTR_POS]    = ATTR_FLOAT(3, VERTEX_SIZE, 0),
        [VERT_ATTR_TC]     = ATTR_FLOAT(2, VERTEX_SIZE, 4),
        [VERT_ATTR_LMTC]   = ATTR_FLOAT(2, VERTEX_SIZE, 6),
        [VERT_ATTR_COLOR]  = ATTR_UBYTE(4, VERTEX_SIZE, 3),
        [VERT_ATTR_NORMAL] = ATTR_FLOAT(3, VERTEX_SIZE, 8),
    },
};

static GLsync gl_ring_fences[GL_RING_FRAMES];
static unsigned gl_ring_slot;
static bool gl_ring_used_this_frame;
static bool gl_vertex_ring_bound;

static inline bool GL_RingEnabled(void)
{
    return !gl_persistent_buffers || gl_persistent_buffers->integer != 0;
}

static void GL_RingInitOne(glStreamRing_t *ring, GLenum target, GLsizeiptr slot_size)
{
    memset(ring, 0, sizeof(*ring));
    if (!qglFenceSync || !qglClientWaitSync || !qglDeleteSync)
        return;
    if (!(gl_config.caps & QGL_CAP_MAP_BUFFER_RANGE) || !qglMapBufferRange || !qglUnmapBuffer)
        return;

    ring->target = target;
    ring->slot_size = slot_size;
    ring->total_size = slot_size * GL_RING_FRAMES;
    qglGenBuffers(1, &ring->buffer);
    if (!ring->buffer)
        return;

    GL_BindBuffer(target, ring->buffer);
    if ((gl_config.caps & QGL_CAP_BUFFER_STORAGE) && qglBufferStorage) {
        const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        qglBufferStorage(target, ring->total_size, NULL, flags);
        ring->mapped = (byte *)qglMapBufferRange(target, 0, ring->total_size, flags);
        if (ring->mapped) {
            ring->persistent = true;
            ring->active = true;
            return;
        }
        // Buffer storage mapping failed; fall back cleanly to mutable buffer.
        qglDeleteBuffers(1, &ring->buffer);
        ring->buffer = 0;
        qglGenBuffers(1, &ring->buffer);
        if (!ring->buffer)
            return;
        GL_BindBuffer(target, ring->buffer);
    }

    qglBufferData(target, ring->total_size, NULL, GL_STREAM_DRAW);
    ring->persistent = false;
    ring->active = true;
}

static void GL_RingShutdownOne(glStreamRing_t *ring)
{
    if (!ring->buffer) {
        memset(ring, 0, sizeof(*ring));
        return;
    }
    if (ring->persistent && ring->mapped && qglUnmapBuffer) {
        GL_BindBuffer(ring->target, ring->buffer);
        qglUnmapBuffer(ring->target);
    }
    GL_BindBuffer(ring->target, 0);
    qglDeleteBuffers(1, &ring->buffer);
    memset(ring, 0, sizeof(*ring));
}

static bool GL_RingUpload(glStreamRing_t *ring, const void *data,
                          GLsizeiptr copy_size, GLsizeiptr alloc_size,
                          GLsizeiptr align, GLintptr *out_offset)
{
    if (!ring->active || !GL_RingEnabled() || !data || copy_size <= 0 || alloc_size < copy_size)
        return false;

    if (align < 1)
        align = 1;
    GLsizeiptr aligned = (ring->offset + (align - 1)) & ~(align - 1);
    if (aligned + alloc_size > ring->slot_size)
        return false;

    GLintptr byte_offset = (GLintptr)gl_ring_slot * ring->slot_size + aligned;
    if (ring->persistent && ring->mapped) {
        memcpy(ring->mapped + byte_offset, data, (size_t)copy_size);
    } else {
        GL_BindBuffer(ring->target, ring->buffer);
        void *ptr = qglMapBufferRange(ring->target, byte_offset, copy_size,
                                      GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
        if (!ptr)
            return false;
        memcpy(ptr, data, (size_t)copy_size);
        qglUnmapBuffer(ring->target);
    }

    ring->offset = aligned + alloc_size;
    gl_ring_used_this_frame = true;
    *out_offset = byte_offset;
    return true;
}

void GL_RingBeginFrame(void)
{
    if (!gl_static.vertex_ring.active && !gl_static.index_ring.active &&
        !gl_static.uniform_ring.active)
        return;

    gl_ring_slot = (gl_ring_slot + 1) % GL_RING_FRAMES;
    GLsync fence = gl_ring_fences[gl_ring_slot];
    if (fence) {
        GLenum res = GL_TIMEOUT_EXPIRED;
        while (res == GL_TIMEOUT_EXPIRED) {
            res = qglClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
            if (res == GL_WAIT_FAILED)
                break;
        }
        qglDeleteSync(fence);
        gl_ring_fences[gl_ring_slot] = 0;
    }

    gl_static.vertex_ring.offset = 0;
    gl_static.index_ring.offset = 0;
    gl_static.uniform_ring.offset = 0;
    gl_ring_used_this_frame = false;
}

void GL_RingEndFrame(void)
{
    if (!gl_ring_used_this_frame || !qglFenceSync)
        return;

    if (gl_ring_fences[gl_ring_slot]) {
        qglDeleteSync(gl_ring_fences[gl_ring_slot]);
        gl_ring_fences[gl_ring_slot] = 0;
    }
    gl_ring_fences[gl_ring_slot] = qglFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    gl_ring_used_this_frame = false;
}

void GL_RingUploadUniform(GLuint binding_slot, GLuint fallback_buffer,
                          const void *data, GLsizeiptr copy_size,
                          GLsizeiptr block_size)
{
    if (!data || copy_size <= 0)
        return;
    if (block_size < copy_size)
        block_size = copy_size;

    GLintptr offset = 0;
    GLsizeiptr align = gl_config.ubo_align > 0 ? gl_config.ubo_align : 256;
    if (qglBindBufferRange &&
        GL_RingUpload(&gl_static.uniform_ring, data, copy_size, block_size,
                      align, &offset)) {
        GL_BindBufferRange(GL_UNIFORM_BUFFER, binding_slot,
                           gl_static.uniform_ring.buffer, offset, block_size);
        return;
    }

    if (!fallback_buffer)
        return;
    GL_BindBufferBase(GL_UNIFORM_BUFFER, binding_slot, fallback_buffer);
    if (binding_slot == UBO_SKELETON)
        qglBufferData(GL_UNIFORM_BUFFER, block_size, NULL, GL_STREAM_DRAW);
    qglBufferSubData(GL_UNIFORM_BUFFER, 0, copy_size, data);
}

void GL_BindArrays(glVertexArray_t va_type)
{
    if (gls.currentva == va_type)
        return;

    if (va_type != VA_NONE) {
        const GLfloat *ptr = tess.vertices;
        GLuint buffer = 0;

        if (va_type == VA_3D && !gl_static.world.vertices) {
            buffer = gl_static.world.buffer;
            ptr = NULL;
        } else if (!(gl_config.caps & QGL_CAP_CLIENT_VA)) {
            buffer = gl_static.vertex_buffer;
            ptr = NULL;
        }

        GL_BindBuffer(GL_ARRAY_BUFFER, buffer);
        gl_backend->array_pointers(arraydescs[va_type], ptr);
    }

    gl_vertex_ring_bound = false;
    gls.currentva = va_type;
    c.vertexArrayBinds++;
}

void GL_LockArrays(GLsizei count)
{
    if (gls.currentva == VA_NONE)
        return;
    if (gls.currentva == VA_3D && !gl_static.world.vertices)
        return;
    if (gl_config.caps & QGL_CAP_CLIENT_VA) {
        if (qglLockArraysEXT)
            qglLockArraysEXT(0, count);
    } else {
        const glVaDesc_t *desc = &arraydescs[gls.currentva][VERT_ATTR_POS];
        GLsizeiptr bytes = count * desc->stride;
        GLintptr offset = 0;
        if (GL_RingUpload(&gl_static.vertex_ring, tess.vertices, bytes, bytes,
                          16, &offset)) {
            GL_BindBuffer(GL_ARRAY_BUFFER, gl_static.vertex_ring.buffer);
            gl_backend->array_pointers(arraydescs[gls.currentva],
                                       (const GLfloat *)(uintptr_t)offset);
            gl_vertex_ring_bound = true;
            c.streamedVertexBytes += (uint64_t)bytes;
            return;
        }
        GL_BindBuffer(GL_ARRAY_BUFFER, gl_static.vertex_buffer);
        if (gl_vertex_ring_bound) {
            gl_backend->array_pointers(arraydescs[gls.currentva], NULL);
            gl_vertex_ring_bound = false;
        }
        qglBufferData(GL_ARRAY_BUFFER, bytes, NULL, GL_STREAM_DRAW);
        qglBufferSubData(GL_ARRAY_BUFFER, 0, bytes, tess.vertices);
        c.streamedVertexBytes += (uint64_t)bytes;
    }
}

void GL_UnlockArrays(void)
{
    if (gls.currentva == VA_NONE)
        return;
    if (gls.currentva == VA_3D && !gl_static.world.vertices)
        return;
    if (!(gl_config.caps & QGL_CAP_CLIENT_VA))
        return;
    if (qglUnlockArraysEXT)
        qglUnlockArraysEXT();
}

void GL_DrawIndexed(showtris_t showtris)
{
    const glIndex_t *indices = tess.indices;

    Q_assert(gls.currentva != VA_NONE);

    GL_LoadUniforms();
    GL_LoadLights();

    GL_LockArrays(tess.numverts);

    if (gl_config.caps & QGL_CAP_CLIENT_VA) {
        GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    } else {
        GLsizeiptr bytes = tess.numindices * sizeof(indices[0]);
        GLintptr offset = 0;
        if (GL_RingUpload(&gl_static.index_ring, indices, bytes, bytes,
                          sizeof(indices[0]), &offset)) {
            GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_static.index_ring.buffer);
            indices = (const glIndex_t *)(uintptr_t)offset;
        } else {
            GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_static.index_buffer);
            qglBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes, NULL, GL_STREAM_DRAW);
            qglBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, bytes, indices);
            indices = NULL;
        }
        c.streamedIndexBytes += (uint64_t)bytes;
    }

    qglDrawElements(GL_TRIANGLES, tess.numindices, QGL_INDEX_TYPE, indices);
    c.trisDrawn += tess.numindices / 3;

    if (gl_showtris->integer & showtris)
        GL_DrawOutlines(tess.numindices, QGL_INDEX_TYPE, indices);

    GL_UnlockArrays();
}

void GL_DrawWorldIndexSlice(const glIndex_t *indices, GLsizei num_indices)
{
    if (!indices || num_indices <= 0)
        return;

    const glIndex_t *draw_ptr = indices;
    if (gl_config.caps & QGL_CAP_CLIENT_VA) {
        GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    } else {
        GLsizeiptr bytes = (GLsizeiptr)num_indices * (GLsizeiptr)sizeof(glIndex_t);
        GLintptr offset = 0;
        if (GL_RingUpload(&gl_static.index_ring, indices, bytes, bytes,
                          sizeof(glIndex_t), &offset)) {
            GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_static.index_ring.buffer);
            draw_ptr = (const glIndex_t *)(uintptr_t)offset;
        } else {
            GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_static.index_buffer);
            qglBufferData(GL_ELEMENT_ARRAY_BUFFER, bytes, NULL, GL_STREAM_DRAW);
            qglBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, bytes, indices);
            draw_ptr = NULL;
        }
        c.streamedIndexBytes += (uint64_t)bytes;
    }

    qglDrawElements(GL_TRIANGLES, num_indices, QGL_INDEX_TYPE, draw_ptr);
    c.trisDrawn += num_indices / 3;
    c.batchesDrawn++;
}

void GL_InitArrays(void)
{
    if (gl_config.caps & QGL_CAP_CLIENT_VA)
        return;

    qglGenVertexArrays(1, &gl_static.array_object);
    qglBindVertexArray(gl_static.array_object);

    qglGenBuffers(1, &gl_static.index_buffer);
    qglGenBuffers(1, &gl_static.vertex_buffer);

    memset(gl_ring_fences, 0, sizeof(gl_ring_fences));
    gl_ring_slot = 0;
    gl_ring_used_this_frame = false;
    gl_vertex_ring_bound = false;

    GL_RingInitOne(&gl_static.vertex_ring, GL_ARRAY_BUFFER, 4 * 1024 * 1024);
    GL_RingInitOne(&gl_static.index_ring, GL_ELEMENT_ARRAY_BUFFER, 2 * 1024 * 1024);
    if (gl_config.caps & QGL_CAP_SHADER) {
        GL_RingInitOne(&gl_static.uniform_ring, GL_UNIFORM_BUFFER, 4 * 1024 * 1024);
    }
    GL_BindBuffer(GL_ARRAY_BUFFER, 0);
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (gl_config.caps & QGL_CAP_SHADER) {
        GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
    }
}

void GL_ShutdownArrays(void)
{
    GL_ResetFaceBuckets(0);
    Z_Freep(&alpha_sort_buf);
    alpha_sort_cap = 0;

    if (gl_config.caps & QGL_CAP_CLIENT_VA)
        return;

    for (int i = 0; i < GL_RING_FRAMES; i++) {
        if (gl_ring_fences[i]) {
            qglDeleteSync(gl_ring_fences[i]);
            gl_ring_fences[i] = 0;
        }
    }
    gl_ring_slot = 0;
    gl_ring_used_this_frame = false;
    gl_vertex_ring_bound = false;

    GL_RingShutdownOne(&gl_static.vertex_ring);
    GL_RingShutdownOne(&gl_static.index_ring);
    GL_RingShutdownOne(&gl_static.uniform_ring);

    qglDeleteVertexArrays(1, &gl_static.array_object);
    qglDeleteBuffers(1, &gl_static.index_buffer);
    qglDeleteBuffers(1, &gl_static.vertex_buffer);
}

static bool GL_TexnumsSparse(const GLuint *texnum)
{
    bool saw_zero = false;

    for (int i = 0; i < MAX_TMUS; i++) {
        if (!texnum[i]) {
            saw_zero = true;
        } else if (saw_zero) {
            return true;
        }
    }

    return false;
}

void GL_Flush3D(void)
{
    glStateBits_t state = tess.flags;
    glArrayBits_t array = GLA_VERTEX | GLA_TC;

    if (!tess.numindices)
        return;

    if (q_unlikely(state & GLS_SKY_MASK)) {
        array = GLA_VERTEX;
    } else {
        if (q_likely(tess.texnum[TMU_LIGHTMAP])) {
            state |= GLS_LIGHTMAP_ENABLE;
            array |= GLA_LMTC;

            if (q_unlikely(gl_lightmap->integer))
                state &= ~GLS_INTENSITY_ENABLE;

            if (tess.texnum[TMU_GLOWMAP])
                state |= GLS_GLOWMAP_ENABLE;
        }

        const bool liquid_quality_dlights =
            (state & GLS_WARP_ENABLE) && R_Liquids_GetQuality() >= R_LIQUID_QUALITY_MEDIUM;
        const bool allow_dlight_receiver =
            !((state & GLS_WARP_ENABLE) && !tess.texnum[TMU_LIGHTMAP]) || liquid_quality_dlights;
        if (allow_dlight_receiver &&
            (tess.dlight_bits || glr.clustered_lights_active || GL_Lighting_HasActivePass() ||
             gls.pbr_active || (liquid_quality_dlights && glr.fd.num_dlights > 0)) && glr.ppl_bits) {
            uint64_t dl_mask = tess.dlight_bits;
            if (liquid_quality_dlights && !dl_mask && glr.fd.num_dlights > 0) {
                dl_mask = (glr.fd.num_dlights >= 64)
                    ? UINT64_MAX : ((1ULL << glr.fd.num_dlights) - 1ULL);
            }
            glr.ppl_dlight_bits = glr.clustered_lights_active ? UINT64_MAX : dl_mask;
            glr.ppl_dlight_receiver_key = 0;
            state |= glr.ppl_bits;
        }
        array |= GLA_NORMAL;
    }

    if (glr.framebuffer_bound && !glr.in_reflection_pass && gl_bloom->integer && gl_static.postfx_bloom_mrt)
        state |= GLS_BLOOM_GENERATE;

    if (!(state & GLS_TEXTURE_REPLACE)) {
        if (tess_const_color) {
            GL_Color(1.0f, 1.0f, 1.0f, tess_const_alpha);
        } else {
            array |= GLA_COLOR;
        }
    }

    if (state & GLS_SKY_MASK)
        state |= glr.fog_bits_sky_brush;
    else
        state |= glr.fog_bits;

    GL_StateBits(state);
    GL_ArrayBits(array);

    if (state & GLS_DEFAULT_SKY) {
        GL_BindCubemap(tess.texnum[TMU_TEXTURE]);
    } else if (qglBindTextures && !GL_TexnumsSparse(tess.texnum)) {
#if USE_DEBUG
        if (q_unlikely(gl_nobind->integer))
            tess.texnum[TMU_TEXTURE] = TEXNUM_DEFAULT;
#endif
        int count = 0;
        for (int i = 0; i < MAX_TMUS && tess.texnum[i]; i++) {
            if (gls.texnums[i] != tess.texnum[i]) {
                gls.texnums[i] = tess.texnum[i];
                count = i + 1;
                c.texSwitches++;
            }
        }
        if (count)
            qglBindTextures(0, count, tess.texnum);
    } else {
        for (int i = 0; i < MAX_TMUS; i++) {
            if (tess.texnum[i])
                GL_BindTexture(i, tess.texnum[i]);
        }
    }

    if ((state & GLS_WARP_ENABLE) && gl_static.use_shaders && gls.u_block.liquid_optics[3] > 0.5f) {
        if (fabsf(gls.u_block.liquid_flags[3] - tess_liquid_kind) > 0.01f) {
            gls.u_block.liquid_flags[3] = tess_liquid_kind;
            gls.u_block_dirty = true;
        }
        GL_EnsureLiquidAtlas();
        if (TEXNUM_LIQUID_ATLAS && qglTexImage3D) {
            GL_ActiveTexture(TMU_LIQUID_ATLAS);
            qglBindTexture(GL_TEXTURE_2D_ARRAY, TEXNUM_LIQUID_ATLAS);
            GL_BindSampler(TMU_LIQUID_ATLAS, 0);
            gls.texnums[TMU_LIQUID_ATLAS] = 0;
        }
        GL_EnsureLiquidRippleTexture();
        if (TEXNUM_LIQUID_RIPPLE) {
            GL_BindTexture(TMU_LIQUID_RIPPLE, TEXNUM_LIQUID_RIPPLE);
            GL_BindSampler(TMU_LIQUID_RIPPLE, 0);
        }
        if (state & GLS_REFRACT_ENABLE) {
            GL_BindSampler(TMU_REFRACT, 0);
        }
        GL_PBR_BindLiquidIBL();
    } else if ((state & GLS_CAUSTICS_ENABLE) && !(state & GLS_WARP_ENABLE) && gl_static.use_shaders) {
        GL_EnsureLiquidAtlas();
        if (TEXNUM_LIQUID_ATLAS && qglTexImage3D) {
            GL_ActiveTexture(TMU_CAUSTIC_TILE);
            qglBindTexture(GL_TEXTURE_2D_ARRAY, TEXNUM_LIQUID_ATLAS);
            GL_BindSampler(TMU_CAUSTIC_TILE, 0);
            gls.texnums[TMU_CAUSTIC_TILE] = 0;
        }
    }

    if (gls.pbr_active && !(state & (GLS_SKY_MASK | GLS_WARP_ENABLE)) && (state & GLS_LIGHTMAP_ENABLE)) {
        GL_PBR_BindMaterial(tess_pbr_image, tess_deluxe_tex,
                            tess_pbr_surf_flags, tess_pbr_step_id, NULL);
    }
    if (gls.u_block_dirty)
        GL_LoadUniforms();

    GL_DrawIndexed(SHOWTRIS_WORLD);

    c.batchesDrawn++;

    memset(tess.texnum, 0, sizeof(tess.texnum));
    tess.numindices = 0;
    tess.numverts = 0;
    tess.flags = 0;
    tess.dlight_bits = 0;
    tess_const_color = false;
    tess_const_alpha = 1.0f;
    tess_pbr_image = NULL;
    tess_pbr_surf_flags = 0;
    tess_pbr_step_id = 0;
    tess_deluxe_tex = 0;
}

static int GL_CopyVerts(const mface_t *surf)
{
    int firstvert;

    if (tess.numverts + surf->numsurfedges > TESS_MAX_VERTICES)
        GL_Flush3D();

    memcpy(tess.vertices + tess.numverts * VERTEX_SIZE,
           gl_static.world.vertices + surf->firstvert * VERTEX_SIZE,
           surf->numsurfedges * VERTEX_SIZE * sizeof(GLfloat));

    firstvert = tess.numverts;
    tess.numverts += surf->numsurfedges;
    return firstvert;
}

static const image_t *GL_TextureAnimation(const mtexinfo_t *tex)
{
    const bsp_t *bsp = gl_static.world.cache;
    if (q_unlikely(bsp && bsp->q1_data)) {
        if (glr.ent && glr.ent != &gl_world && glr.ent->frame != 0 &&
            bsp->q1_data->texinfo_alt) {
            int ti = (int)(tex - bsp->texinfo);
            if (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_alt[ti])
                tex = bsp->q1_data->texinfo_alt[ti];
        }
        if (tex->next && tex->numframes > 1) {
            int c = (int)(glr.fd.time * 5.0f) % tex->numframes;
            if (c < 0)
                c = 0;
            while (c-- && tex->next)
                tex = tex->next;
        }
        return tex->image;
    }

    if (q_unlikely(tex->next)) {
        int c = glr.ent->frame % tex->numframes;
        while (c--)
            tex = tex->next;
    }

    return tex->image;
}

static void GL_DrawScriptedFace(const mface_t *surf, const gl_world_mat_script_t *wms,
                                const image_t *image, glStateBits_t state, float alpha)
{
    const bsp_t *bsp = gl_static.world.cache;
    const kmq2_skin_script_t *sc = wms ? wms->sc : NULL;
    if (!bsp || !surf || !sc || surf->numsurfedges < 3 || !surf->firstsurfedge)
        return;

    const int numtris = surf->numsurfedges - 2;
    const int tri_verts = numtris * 3;
    if (tri_verts <= 0 || tri_verts > TESS_MAX_VERTICES)
        return;

    GL_Flush3D();
    GL_BindArrays(VA_DECAL);
    if (gls.pbr_active)
        GL_PBR_BindMaterial(NULL, 0, 0, 0, NULL);
    GL_LoadUniforms();

    const mtexinfo_t *texinfo = surf->texinfo;
    const image_t *dim_img = (texinfo && texinfo->image) ? texinfo->image : image;
    float inv_w = (dim_img && dim_img->width > 0) ? (1.0f / (float)dim_img->width) : (1.0f / 64.0f);
    float inv_h = (dim_img && dim_img->height > 0) ? (1.0f / (float)dim_img->height) : (1.0f / 64.0f);
    if (surf->drawflags & SURF_N64_UV) {
        inv_w *= 0.5f;
        inv_h *= 0.5f;
    }

    vec3_t fnorm = { 0.0f, 0.0f, 1.0f };
    if (surf->plane) {
        VectorCopy(surf->plane->normal, fnorm);
        if (surf->drawflags & DSURF_PLANEBACK)
            VectorNegate(fnorm, fnorm);
    }

    const bool has_lm = surf->light_m != NULL && lm.scale > 0.0f &&
                        !gl_fullbright->integer && !sc->fullbright;
    const GLuint lm_tex = has_lm ? lm.texnums[surf->light_m - lm.lightmaps] : 0;

    /* Helper macro to build vertex fan triangles into tess.vertices */
    const msurfedge_t *se0 = &surf->firstsurfedge[0];
    if ((int)se0->edge >= bsp->numedges) {
        GL_BindArrays(VA_3D);
        return;
    }
    uint32_t vidx0 = bsp->edges[se0->edge].v[se0->vert];
    if ((int)vidx0 >= bsp->numvertices) {
        GL_BindArrays(VA_3D);
        return;
    }

    vec3_t pos_arr[256];
    float base_u[256], base_v[256], lm_u[256], lm_v[256];
    int nverts = min((int)surf->numsurfedges, 256);
    for (int k = 0; k < nverts; k++) {
        const msurfedge_t *se = &surf->firstsurfedge[k];
        uint32_t vi = ((int)se->edge < bsp->numedges) ? bsp->edges[se->edge].v[se->vert] : 0;
        const vec_t *pt = ((int)vi < bsp->numvertices) ? bsp->vertices[vi].point : vec3_origin;
        VectorCopy(pt, pos_arr[k]);
        float s = DotProduct(pt, texinfo->axis[0]) + texinfo->offset[0];
        float t = DotProduct(pt, texinfo->axis[1]) + texinfo->offset[1];
        base_u[k] = s * inv_w;
        base_v[k] = t * inv_h;
        if (has_lm) {
            float lm_inv = (lm.block_size > 0) ? (1.0f / (float)lm.block_size) : (1.0f / 256.0f);
            lm_u[k] = (DotProduct(pt, surf->lm_axis[0]) + surf->lm_offset[0] + 0.5f + (float)surf->light_s) * lm_inv;
            lm_v[k] = (DotProduct(pt, surf->lm_axis[1]) + surf->lm_offset[1] + 0.5f + (float)surf->light_t) * lm_inv;
        } else {
            lm_u[k] = 0.0f;
            lm_v[k] = 0.0f;
        }
    }

    const int draw_tris = nverts - 2;
    const int draw_verts = draw_tris * 3;
    const byte alpha_b = (byte)Q_clipf(alpha * 255.0f + 0.5f, 0.0f, 255.0f);
    const color_t base_col = COLOR_RGBA(255, 255, 255, alpha_b);
    const glStateBits_t cull_bit = sc->twosided ? GLS_CULL_DISABLE : 0;

    /* Pass 1: Base diffuse (+ optional lightmap / warp / alphatest / reflect) */
    if (!sc->nodiffuse && image) {
        vec_t *dst = tess.vertices;
        for (int t = 1; t + 1 < nverts; t++) {
            const int idxs[3] = { 0, t, t + 1 };
            for (int c_i = 0; c_i < 3; c_i++) {
                int k = idxs[c_i];
                float su, sv;
                Kmq2Script_EvalUV(sc, glr.fd.time, base_u[k], base_v[k], &su, &sv);
                VectorCopy(pos_arr[k], dst);
                WN32(dst + 3, base_col.u32);
                dst[4] = su;
                dst[5] = sv;
                dst[6] = lm_u[k];
                dst[7] = lm_v[k];
                VectorCopy(fnorm, dst + 8);
                dst += VERTEX_SIZE;
            }
        }

        glStateBits_t pass_state = (state & ~(GLS_SCROLL_MASK | GLS_TEXTURE_REPLACE | GLS_GLOWMAP_ENABLE)) |
                                   cull_bit | glr.fog_bits;
        if (has_lm && lm_tex) {
            pass_state |= GLS_LIGHTMAP_ENABLE;
            GL_BindTexture(TMU_LIGHTMAP, lm_tex);
        } else {
            pass_state &= ~GLS_LIGHTMAP_ENABLE;
        }
        if ((pass_state & GLS_REFLECT_ENABLE) && glr.reflect_valid && !glr.in_reflection_pass) {
            GL_BindTexture(TMU_REFLECT, TEXNUM_PP_REFLECT);
        }
        GL_BindTexture(TMU_TEXTURE, image->texnum);
        GL_StateBits(pass_state);
        GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL | (has_lm ? GLA_LMTC : 0));
        GL_LockArrays(draw_verts);
        qglDrawArrays(GL_TRIANGLES, 0, draw_verts);
        GL_UnlockArrays();
        c.trisDrawn += draw_tris;
        c.batchesDrawn++;
    }

    qglEnable(GL_POLYGON_OFFSET_FILL);
    qglPolygonOffset(-0.5f, -1.0f);

    /* Pass 2: Tiled detail texture overlay (multiplicative 2x: DST_COLOR, SRC_COLOR) */
    if (wms->detail_image) {
        vec_t *dst = tess.vertices;
        for (int t = 1; t + 1 < nverts; t++) {
            const int idxs[3] = { 0, t, t + 1 };
            for (int c_i = 0; c_i < 3; c_i++) {
                int k = idxs[c_i];
                float su, sv;
                Kmq2Script_EvalUV(sc, glr.fd.time, base_u[k], base_v[k], &su, &sv);
                VectorCopy(pos_arr[k], dst);
                WN32(dst + 3, COLOR_WHITE.u32);
                dst[4] = su * sc->detail_scale[0];
                dst[5] = sv * sc->detail_scale[1];
                dst[6] = 0.0f;
                dst[7] = 0.0f;
                VectorCopy(fnorm, dst + 8);
                dst += VERTEX_SIZE;
            }
        }
        glStateBits_t det_state = GLS_BLEND_MOD2X | GLS_DEPTHMASK_FALSE | cull_bit |
                                  (sc->alphatest ? GLS_ALPHATEST_ENABLE : 0) | glr.fog_bits;
        GL_BindTexture(TMU_TEXTURE, wms->detail_image->texnum);
        GL_StateBits(det_state);
        GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL);
        GL_LockArrays(draw_verts);
        qglDrawArrays(GL_TRIANGLES, 0, draw_verts);
        GL_UnlockArrays();
        c.trisDrawn += draw_tris;
        c.batchesDrawn++;
    }

    /* Pass 3: Additive animated glow overlay */
    if (wms->glow_image) {
        float wave = Kmq2Script_EvalWave(&sc->glow_wave, glr.fd.time);
        if (wave > 0.005f) {
            byte wb = (byte)Q_clipf(wave * 255.0f + 0.5f, 0.0f, 255.0f);
            color_t gcol = COLOR_RGBA(wb, wb, wb, alpha_b);
            vec_t *dst = tess.vertices;
            for (int t = 1; t + 1 < nverts; t++) {
                const int idxs[3] = { 0, t, t + 1 };
                for (int c_i = 0; c_i < 3; c_i++) {
                    int k = idxs[c_i];
                    float su, sv;
                    Kmq2Script_EvalUV(sc, glr.fd.time, base_u[k], base_v[k], &su, &sv);
                    VectorCopy(pos_arr[k], dst);
                    WN32(dst + 3, gcol.u32);
                    dst[4] = su;
                    dst[5] = sv;
                    dst[6] = 0.0f;
                    dst[7] = 0.0f;
                    VectorCopy(fnorm, dst + 8);
                    dst += VERTEX_SIZE;
                }
            }
            glStateBits_t glow_state = GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE | cull_bit |
                                       (sc->has_tcmod_turb ? GLS_WARP_ENABLE : 0) | glr.fog_bits;
            GL_BindTexture(TMU_TEXTURE, wms->glow_image->texnum);
            GL_StateBits(glow_state);
            GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL);
            GL_LockArrays(draw_verts);
            qglDrawArrays(GL_TRIANGLES, 0, draw_verts);
            GL_UnlockArrays();
            c.trisDrawn += draw_tris;
            c.batchesDrawn++;
        }
    }

    /* Pass 4: View-space spherical envmap overlay */
    if (sc->envmap > 0.0f && wms->env_image) {
        float env_a = Q_clipf(sc->envmap * alpha, 0.0f, 1.0f);
        byte eb = (byte)Q_clipf(env_a * 255.0f + 0.5f, 0.0f, 255.0f);
        color_t ecol = COLOR_RGBA(255, 255, 255, eb);
        vec_t *dst = tess.vertices;
        for (int t = 1; t + 1 < nverts; t++) {
            const int idxs[3] = { 0, t, t + 1 };
            for (int c_i = 0; c_i < 3; c_i++) {
                int k = idxs[c_i];
                vec3_t view_dir, refl;
                VectorSubtract(pos_arr[k], glr.fd.vieworg, view_dir);
                VectorNormalize(view_dir);
                float ndotv = 2.0f * DotProduct(view_dir, fnorm);
                VectorMA(view_dir, -ndotv, fnorm, refl);
                float rx = DotProduct(refl, glr.viewaxis[1]);
                float ry = DotProduct(refl, glr.viewaxis[2]);
                float rz = DotProduct(refl, glr.viewaxis[0]);
                float m = 2.0f * sqrtf(rx * rx + ry * ry + (rz + 1.0f) * (rz + 1.0f));
                if (m < 1e-4f)
                    m = 1.0f;
                float eu = 0.5f + rx / m;
                float ev = 0.5f - ry / m;
                VectorCopy(pos_arr[k], dst);
                WN32(dst + 3, ecol.u32);
                dst[4] = eu;
                dst[5] = ev;
                dst[6] = 0.0f;
                dst[7] = 0.0f;
                VectorCopy(fnorm, dst + 8);
                dst += VERTEX_SIZE;
            }
        }
        glStateBits_t env_state = GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE | cull_bit | glr.fog_bits;
        GL_BindTexture(TMU_TEXTURE, wms->env_image->texnum);
        GL_StateBits(env_state);
        GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL);
        GL_LockArrays(draw_verts);
        qglDrawArrays(GL_TRIANGLES, 0, draw_verts);
        GL_UnlockArrays();
        c.trisDrawn += draw_tris;
        c.batchesDrawn++;
    }

    qglDisable(GL_POLYGON_OFFSET_FILL);
    GL_BindArrays(VA_3D);
    c.facesTris += draw_tris;
    c.facesDrawn++;
}

static void GL_DrawFace(const mface_t *surf)
{
    if (glr.in_reflection_pass && (surf->drawflags & DSURF_REFLECT))
        return;

    const bool flat_fall = surf->subdiv_num_indices >= 3 && R_Liquids_UseFlatFall(surf);
    const bool use_subdiv = !gl_static.world.vertices && gl_static.world.indices &&
                            surf->subdiv_num_indices >= 3 && !flat_fall;
    const int numindices = use_subdiv ? (int)surf->subdiv_num_indices
                                      : (surf->numsurfedges - 2) * 3;
    const int numtris = numindices / 3;
    glIndex_t *dst_indices;
    int i, j;

    const bsp_t *bsp = gl_static.world.cache;
    const image_t *image = GL_TextureAnimation(surf->texinfo);
    glStateBits_t state = surf->statebits;
    GLuint texnum[MAX_TMUS] = { 0 };
    bool want_const_color = false;
    float want_const_alpha = 1.0f;

    const gl_world_mat_script_t *wms = NULL;
    if (q_unlikely(gl_static.world.mat_scripts && bsp && surf->texinfo)) {
        int ti = (int)(surf->texinfo - bsp->texinfo);
        if (ti >= 0 && ti < gl_static.world.num_mat_scripts &&
            gl_static.world.mat_scripts[ti].sc) {
            wms = &gl_static.world.mat_scripts[ti];
            if (wms->anim_count > 0) {
                int frame = (int)(glr.fd.time * wms->sc->anim_freq);
                if (frame < 0)
                    frame = 0;
                image = wms->anim_images[frame % wms->anim_count];
            }
        }
    }

    /* Honor entity-level translucency/additive on inline bmodels (#53) and
     * continuous Q1 liquid alpha (r_wateralpha / r_lavaalpha / etc.) */
    float base_alpha = 1.0f;
    if (bsp && bsp->q1_data && (surf->drawflags & SURF_WARP) && (surf->drawflags & SURF_TRANS_MASK)) {
        int ti = (int)(surf->texinfo - bsp->texinfo);
        int mt_idx = (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_miptex)
                         ? bsp->q1_data->texinfo_miptex[ti] : -1;
        q1_liquid_type_t lt = (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex)
                                  ? bsp->q1_data->miptex[mt_idx].liquid_type
                                  : Q1_LIQUID_WATER;
        base_alpha = Q1_CL_LiquidAlpha(lt);
        want_const_color = true;
        want_const_alpha = base_alpha;
        state &= ~GLS_TEXTURE_REPLACE;
    } else if (wms && wms->sc && wms->sc->alpha < 1.0f) {
        base_alpha = wms->sc->alpha;
        want_const_color = true;
        want_const_alpha = base_alpha;
        state &= ~GLS_TEXTURE_REPLACE;
    } else if (surf->drawflags & SURF_TRANS33) {
        base_alpha = 0.33f;
    } else if (surf->drawflags & SURF_TRANS66) {
        base_alpha = 0.66f;
    }

    if (q_unlikely(wms && wms->sc &&
                   (wms->sc->has_tcmod_scroll || wms->sc->has_tcmod_rotate ||
                    wms->sc->has_tcmod_scale || wms->sc->has_tcmod_stretch ||
                    wms->sc->nodiffuse || wms->detail_image ||
                    wms->glow_image || (wms->sc->envmap > 0.0f && wms->env_image)))) {
        float eff_alpha = base_alpha;
        if (glr.ent && glr.ent != &gl_world) {
            bool ent_trans = (glr.ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) != 0 ||
                             (glr.ent->alpha > 0.0f && glr.ent->alpha < 0.999f);
            if (ent_trans) {
                float ea = (glr.ent->alpha > 0.0f) ? Q_clipf(glr.ent->alpha, 0.0f, 1.0f) : 1.0f;
                eff_alpha = Q_clipf(base_alpha * ea, 0.0f, 1.0f);
            }
        }
        if (gl_static.use_shaders && glr.reflect_valid && !glr.in_reflection_pass &&
            (((surf->drawflags & DSURF_REFLECT) && glr.reflect_is_mirror) ||
             ((surf->drawflags & SURF_WARP) && !glr.reflect_is_mirror &&
              R_Liquids_WantsPlanarReflection()))) {
            state |= GLS_REFLECT_ENABLE;
        }
        GL_DrawScriptedFace(surf, wms, image, state, eff_alpha);
        return;
    }

    if (glr.ent && glr.ent != &gl_world) {
        bool ent_add = (glr.ent->flags & RF_TRANS_ADDITIVE) != 0;
        bool ent_trans = ent_add || (glr.ent->flags & RF_TRANSLUCENT) != 0 ||
                         (glr.ent->alpha > 0.0f && glr.ent->alpha < 0.999f);
        if (ent_trans) {
            float ea = (glr.ent->alpha > 0.0f) ? Q_clipf(glr.ent->alpha, 0.0f, 1.0f) : 1.0f;
            want_const_color = true;
            want_const_alpha = Q_clipf(base_alpha * ea, 0.0f, 1.0f);
            state &= ~(GLS_TEXTURE_REPLACE | GLS_BLEND_MASK);
            state |= (ent_add ? GLS_BLEND_ADD : GLS_BLEND_BLEND) | GLS_DEPTHMASK_FALSE;
        }
    }

    if ((state & GLS_CLASSIC_SKY) && gl_static.q1_custom_skybox) {
        state = (state & ~GLS_CLASSIC_SKY) | GLS_DEFAULT_SKY;
        texnum[TMU_TEXTURE] = R_SKYTEXTURE->texnum;
    } else {
        texnum[TMU_TEXTURE] = image->texnum;
    }
    const bool refract_on = gl_static.use_shaders &&
                            R_Liquids_RefractionActive(gl_warp_refraction->value);
    if (!refract_on) {
        state &= ~GLS_REFRACT_ENABLE;
    } else if (state & GLS_REFRACT_ENABLE) {
        texnum[TMU_REFRACT] = TEXNUM_PP_REFRACT;
        if (glr.refract_depth_valid) {
            texnum[TMU_LIQUID_DEPTH] = (gl_static.postfx_msaa_samples > 0)
                ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
        }
    }
    if (gl_static.use_shaders && R_Liquids_WantsForwardCaustics() &&
        (surf->drawflags & DSURF_UNDERWATER) && !glr.in_reflection_pass) {
        state |= GLS_CAUSTICS_ENABLE;
    }
    if (gl_static.use_shaders && glr.reflect_valid && !glr.in_reflection_pass &&
        (((surf->drawflags & DSURF_REFLECT) && glr.reflect_is_mirror) ||
         ((surf->drawflags & SURF_WARP) && !glr.reflect_is_mirror &&
          R_Liquids_WantsPlanarReflection()))) {
        state |= GLS_REFLECT_ENABLE;
        texnum[TMU_REFLECT] = TEXNUM_PP_REFLECT;
    }
    const bool allow_surf_lm = surf->light_m &&
        (!((surf->drawflags & SURF_WARP) != 0) || R_Liquids_LiquidLightmapsEnabled());
    if (q_likely(allow_surf_lm)) {
        texnum[TMU_LIGHTMAP] = lm.texnums[surf->light_m - lm.lightmaps];
        texnum[TMU_GLOWMAP ] = image->texnum2;

        if (q_unlikely(gl_lightmap->integer)) {
            texnum[TMU_TEXTURE] = TEXNUM_WHITE;
            texnum[TMU_GLOWMAP] = 0;
        }
    } else if (state & GLS_CLASSIC_SKY) {
        if (q_likely(gl_drawsky->integer)) {
            texnum[TMU_LIGHTMAP] = image->texnum2;
        } else {
            texnum[TMU_TEXTURE ] = TEXNUM_BLACK;
            state &= ~GLS_CLASSIC_SKY;
        }
    }

    const float want_liquid_kind = (surf->drawflags & SURF_WARP)
        ? (R_Liquids_IsWaterfall(surf) ? 5.0f :
           R_Liquids_KindToShaderFloat((r_liquid_type_t)surf->liquid_kind))
        : 0.0f;

    GLuint want_deluxe_tex = 0;
    if (gls.pbr_active && allow_surf_lm && !(surf->drawflags & SURF_WARP) &&
        lm.has_deluxemap && R_Material_UseDeluxemap()) {
        want_deluxe_tex = lm.deluxe_texnums[surf->light_m - lm.lightmaps];
    }

    if (memcmp(tess.texnum, texnum, sizeof(texnum)) ||
        tess.flags != state ||
        tess_const_color != want_const_color ||
        (want_const_color && fabsf(tess_const_alpha - want_const_alpha) > 0.002f) ||
        ((state & GLS_WARP_ENABLE) && fabsf(tess_liquid_kind - want_liquid_kind) > 0.01f) ||
        (gls.pbr_active && (tess_pbr_image != image || tess_deluxe_tex != want_deluxe_tex)) ||
        tess.numindices + numindices > TESS_MAX_INDICES) {
        GL_Flush3D();
    }
    tess_liquid_kind = want_liquid_kind;
    tess_const_color = want_const_color;
    tess_const_alpha = want_const_alpha;
    tess_pbr_image = (image_t *)image;
    if (R_MipStream_IsEnabled() && image >= &r_images[R_NUM_AUTO_IMG] &&
        image < &r_images[MAX_RIMAGES] && image->mip_touch_frame != glr.drawframe) {
        ((image_t *)image)->mip_touch_frame = glr.drawframe;
        float dist = 256.0f;
        const bsp_t *bsp = gl_static.world.cache;
        if (bsp && bsp->edges && bsp->vertices && surf->firstsurfedge && surf->numsurfedges > 0) {
            const msurfedge_t *se = surf->firstsurfedge;
            if ((int)se->edge < bsp->numedges) {
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx < bsp->numvertices)
                    dist = Distance(glr.fd.vieworg, bsp->vertices[vidx].point);
            }
        }
        R_MipStream_Touch((qhandle_t)(image - r_images), dist, glr.drawframe);
    }
    tess_pbr_surf_flags = surf->drawflags;
    tess_pbr_step_id = surf->texinfo ? surf->texinfo->step_id : 0;
    tess_deluxe_tex = want_deluxe_tex;

    if (q_likely(!gl_static.world.vertices && gl_static.world.indices && !flat_fall)) {
        memcpy(tess.indices + tess.numindices,
               gl_static.world.indices + surf->firstindex,
               (size_t)numindices * sizeof(glIndex_t));
    } else {
        if (q_unlikely(gl_static.world.vertices))
            j = GL_CopyVerts(surf);
        else
            j = surf->firstvert;

        dst_indices = tess.indices + tess.numindices;
        for (i = 0; i < numtris; i++) {
            dst_indices[0] = j;
            dst_indices[1] = j + (i + 1);
            dst_indices[2] = j + (i + 2);
            dst_indices += 3;
        }
    }
    tess.numindices += numindices;

    memcpy(tess.texnum, texnum, sizeof(texnum));
    tess.flags = state;

    c.facesTris += numtris;
    c.facesDrawn++;

    if (surf->dlightframe == glr.active_dlightframe)
        tess.dlight_bits |= surf->dlightbits;
}

void GL_ClearSolidFaces(void)
{
    for (uint32_t i = 0; i < faces_active_count; i++) {
        uint32_t b = faces_active[i];
        faces_head[b] = NULL;
        faces_next[b] = &faces_head[b];
    }
    faces_active_count = 0;
}

void GL_DrawSolidFaces(void)
{
    glCpuProfileGuard_t cpu =
        GL_ProfileCpuBegin(GL_CPU_PROFILE_DRAW_SOLID_FACES);
    tess.dlight_bits = 0;
    glr.active_dlightframe = glr.dlightframe;

    // Pass 1: draw pure opaque non-sky, non-alphatest buckets in front-to-back
    // first-seen BSP order (preserving front-to-back face order inside each
    // collision-free bucket) so hardware Early-Z rejects occluded walls,
    // alpha-tested cutouts, and sky portals.
    const bool use_mdi = (glr.ent == &gl_world) && !glr.in_reflection_pass &&
                         !gls.pbr_active && GL_WorldMdi_IsReady();
    if (use_mdi)
        GL_WorldMdi_BeginPass();

    bool has_cutout_buckets = false;
    bool has_sky_buckets = false;
    for (uint32_t i = 0; i < faces_active_count; i++) {
        uint32_t b = faces_active[i];
        const mface_t *head = faces_head[b];
        if (!head)
            continue;
        if (q_unlikely(head->statebits & GLS_SKY_MASK)) {
            has_sky_buckets = true;
            continue;
        }
        if (q_unlikely(head->statebits & GLS_ALPHATEST_ENABLE)) {
            has_cutout_buckets = true;
            continue;
        }
        if (use_mdi) {
            for (const mface_t *face = head; face; face = face->next) {
                int32_t mdi_idx = (face->drawflags & DSURF_REFLECT)
                    ? -1 : GL_WorldMdi_FaceIndex(face);
                if (mdi_idx >= 0)
                    GL_WorldMdi_AddFace(face, mdi_idx);
                else
                    GL_DrawFace(face);
            }
        } else {
            for (const mface_t *face = head; face; face = face->next)
                GL_DrawFace(face);
        }
        faces_head[b] = NULL;
        faces_next[b] = &faces_head[b];
    }

    if (use_mdi) {
        if (tess.numindices > 0)
            GL_Flush3D();
        GL_WorldMdi_FlushPass();
    }

    // Pass 2: draw alpha-tested cutout buckets after solid opaque walls fill Z.
    if (has_cutout_buckets) {
        for (uint32_t i = 0; i < faces_active_count; i++) {
            uint32_t b = faces_active[i];
            const mface_t *head = faces_head[b];
            if (!head || (head->statebits & GLS_SKY_MASK))
                continue;
            for (const mface_t *face = head; face; face = face->next)
                GL_DrawFace(face);
            faces_head[b] = NULL;
            faces_next[b] = &faces_head[b];
        }
    }

    // Pass 3: draw deferred sky buckets after opaque walls and cutouts fill Z.
    if (has_sky_buckets) {
        for (uint32_t i = 0; i < faces_active_count; i++) {
            uint32_t b = faces_active[i];
            const mface_t *head = faces_head[b];
            if (!head)
                continue;
            for (const mface_t *face = head; face; face = face->next)
                GL_DrawFace(face);
            faces_head[b] = NULL;
            faces_next[b] = &faces_head[b];
        }
    }
    faces_active_count = 0;
    GL_ProfileCpuEnd(&cpu);
}

static bool GL_AlphaFacesNeedRefraction(const mface_t *face)
{
    for (; face; face = face->next) {
        if (face->statebits & GLS_REFRACT_ENABLE)
            return true;
    }

    return false;
}

static void GL_UpdateRefractionTexture(void)
{
    int w = glr.framebuffer_bound ? glr.render_width : r_config.width;
    int h = glr.framebuffer_bound ? glr.render_height : r_config.height;

    if (w <= 0 || h <= 0)
        return;

    GL_Flush3D();
    GL_EnsureRefractionTexture(w, h);
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_REFRACT);
    if (glr.framebuffer_bound && gl_static.postfx_msaa_samples > 0) {
        GL_ResolveSceneFramebuffer(true, false, false);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_SCENE_RESOLVE);
        if (qglReadBuffer)
            qglReadBuffer(GL_COLOR_ATTACHMENT0);
        qglCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, FBO_SCENE);
    } else {
        qglCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    }
    if (gl_static.refract_has_mips && qglGenerateMipmap) {
        qglGenerateMipmap(GL_TEXTURE_2D);
    }
    if (!glr.refract_depth_valid) {
        glr.refract_depth_valid = GL_CopySceneDepthForFX();
    }
    gls.u_block.liquid_flags[0] = glr.refract_depth_valid ? 1.0f : 0.0f;
    gls.u_block_dirty = true;
}

void GL_DrawDeferredCaustics(void)
{
    if (!gl_static.use_shaders || !glr.framebuffer_bound || glr.in_reflection_pass ||
        (glr.fd.rdflags & RDF_NOWORLDMODEL) || !R_Liquids_WantsMediumPass() ||
        !qglTexImage3D) {
        return;
    }

    const bool submerged = (glr.fd.rdflags & RDF_UNDERWATER) != 0;
    R_Liquids_EnsureCameraUnderwaterVolume(gl_static.world.cache, glr.fd.vieworg, submerged);

    int vol_count = 0;
    const r_liquid_volume_t *vols = R_Liquids_GetVisibleVolumes(&vol_count);

    /* Count non-lava volumes eligible for optical caustics */
    int active_vols = 0;
    for (int i = 0; i < vol_count && active_vols < R_LIQUID_MAX_VOLUMES; ++i) {
        if (vols[i].type == R_LIQUID_TYPE_LAVA || vols[i].type == R_LIQUID_TYPE_TELEPORTER)
            continue;
        VectorCopy(vols[i].mins, gls.u_block.liquid_vol_min[active_vols]);
        gls.u_block.liquid_vol_min[active_vols][3] = R_Liquids_KindToShaderFloat(vols[i].type);
        VectorCopy(vols[i].maxs, gls.u_block.liquid_vol_max[active_vols]);
        gls.u_block.liquid_vol_max[active_vols][3] = R_Liquids_KindToShaderFloat(vols[i].type);
        active_vols++;
    }
    if (active_vols <= 0 && gls.u_block.banks.info[0] <= 0.0f && gls.u_block.banks.info[3] <= 0.0f)
        return;

    mat4_t inv_vp;
    if (!R_Liquids_InvertMat4(gls.u_block.m_view_proj, inv_vp))
        return;

    if (!glr.refract_depth_valid) {
        glr.refract_depth_valid = GL_CopySceneDepthForFX();
    }
    if (!glr.refract_depth_valid)
        return;

    GL_Flush3D();
    GL_EnsureLiquidAtlas();
    if (!TEXNUM_LIQUID_ATLAS)
        return;

    const float znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
    const float zfar = max(gl_static.world.size * 2.0f, 64.0f);
    memcpy(gls.u_block.m_inv_view_proj, inv_vp, sizeof(gls.u_block.m_inv_view_proj));
    Vector4Set(gls.u_block.liquid_vol_info, (float)active_vols, znear, zfar,
               R_Liquids_WantsDeferredCaustics() ? 1.0f : 0.0f);
    gls.u_block_dirty = true;

    GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
        ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
    GL_BindTexture(TMU_LIQUID_DEPTH, depth_tex);
    GL_BindSampler(TMU_LIQUID_DEPTH, 0);

    GL_ActiveTexture(TMU_LIQUID_ATLAS);
    qglBindTexture(GL_TEXTURE_2D_ARRAY, TEXNUM_LIQUID_ATLAS);
    GL_BindSampler(TMU_LIQUID_ATLAS, 0);
    gls.texnums[TMU_LIQUID_ATLAS] = 0;

    glDebugGroup_t dbg = GL_DebugGroupBegin("deferred underwater caustics");
    GL_ExtBits(GLSEXT_DEFERRED_CAUSTICS);
    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE |
                 GLS_CULL_DISABLE | GLS_BLEND_MOD2X);
    GL_ArrayBits(GLA_NONE);
    GL_LoadUniforms();
    qglDrawArrays(GL_TRIANGLES, 0, 3);
    GL_ExtBits(GLSEXT_NONE);
    GL_BindArrays(VA_3D);
    GL_DebugGroupEnd(&dbg);
}

bool GL_Volumetrics_CompositeOpaque(void)
{
    if (!gl_static.use_shaders || !glr.framebuffer_bound || glr.in_reflection_pass ||
        (glr.fd.rdflags & RDF_NOWORLDMODEL) || !qglTexImage3D ||
        !GL_Volumetrics_IsActive() ||
        GL_Volumetrics_EffectiveMode() != R_VOL_MODE_FROXELS ||
        R_Volumetrics_GetDebugMode() != R_VOL_DEBUG_OFF ||
        gls.u_block.r12_vol[0] <= 1.5f) {
        return false;
    }

    if (!glr.refract_depth_valid) {
        glr.refract_depth_valid = GL_CopySceneDepthForFX();
    }
    if (!glr.refract_depth_valid) {
        return false;
    }

    GL_Flush3D();

    GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
        ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
    GL_BindTexture(TMU_LIQUID_DEPTH, depth_tex);
    GL_BindSampler(TMU_LIQUID_DEPTH, 0);
    GL_Volumetrics_BindForScene();

    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-12 opaque volumetric composite");
    GL_ExtBits(GLSEXT_VOLUMETRIC_OPAQUE);
    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE |
                 GLS_CULL_DISABLE | GLS_BLEND_PREMUL |
                 (gl_static.postfx_bloom_mrt ? GLS_BLOOM_GENERATE : 0));
    GL_ArrayBits(GLA_NONE);
    GL_LoadUniforms();
    qglDrawArrays(GL_TRIANGLES, 0, 3);
    GL_ExtBits(GLSEXT_NONE);
    GL_BindArrays(VA_3D);
    GL_DebugGroupEnd(&dbg);
    return true;
}

void GL_DrawLavaHeatHaze(void)
{
    if (!gl_static.use_shaders || !glr.framebuffer_bound || glr.in_reflection_pass ||
        (glr.fd.rdflags & RDF_NOWORLDMODEL) || !R_Liquids_WantsLavaHeatHaze() ||
        !R_Liquids_HasVisibleLava() || !qglTexImage3D) {
        return;
    }

    if (!R_Liquids_UpdateLavaHeatHaze(gl_static.world.cache, glr.fd.vieworg))
        return;

    vec4_t haze_grid, haze_params;
    int haze_dim = 0;
    const byte *haze_rgba = R_Liquids_GetLavaHeatHazeData(&haze_dim, NULL,
                                                          haze_grid, haze_params);
    if (!haze_rgba || haze_dim <= 0 || haze_params[3] <= 0.001f)
        return;

    mat4_t inv_vp;
    if (!R_Liquids_InvertMat4(gls.u_block.m_view_proj, inv_vp))
        return;

    const int w = glr.render_width;
    const int h = glr.render_height;
    if (w <= 0 || h <= 0)
        return;

    GL_Flush3D();
    GL_EnsureLiquidAtlas();
    GL_EnsureLiquidHazeTexture();
    if (!TEXNUM_LIQUID_ATLAS || !TEXNUM_LIQUID_HAZE)
        return;

    /* Copy post-liquid scene color (mip 0 only) and fresh depth (including lava depth) */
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

    const float znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
    const float zfar = max(gl_static.world.size * 2.0f, 64.0f);
    memcpy(gls.u_block.m_inv_view_proj, inv_vp, sizeof(gls.u_block.m_inv_view_proj));
    Vector4Set(gls.u_block.liquid_vol_info, 0.0f, 0.0f, znear, zfar);
    Vector4Copy(haze_grid, gls.u_block.liquid_haze_grid);
    Vector4Copy(haze_params, gls.u_block.liquid_haze_params);
    gls.u_block_dirty = true;

    GL_BindTexture(TMU_REFRACT, TEXNUM_PP_REFRACT);
    GL_BindSampler(TMU_REFRACT, 0);

    GLuint depth_tex = (gl_static.postfx_msaa_samples > 0)
        ? TEXNUM_PP_DEPTH : TEXNUM_PP_DEPTH_COPY;
    GL_BindTexture(TMU_LIQUID_DEPTH, depth_tex);
    GL_BindSampler(TMU_LIQUID_DEPTH, 0);

    GL_ActiveTexture(TMU_LIQUID_ATLAS);
    qglBindTexture(GL_TEXTURE_2D_ARRAY, TEXNUM_LIQUID_ATLAS);
    GL_BindSampler(TMU_LIQUID_ATLAS, 0);
    gls.texnums[TMU_LIQUID_ATLAS] = 0;

    GL_BindTexture(TMU_LIQUID_HAZE, TEXNUM_LIQUID_HAZE);
    GL_BindSampler(TMU_LIQUID_HAZE, 0);

    glDebugGroup_t dbg = GL_DebugGroupBegin("volumetric lava heat haze");
    GL_ExtBits(GLSEXT_LAVA_HEAT_HAZE);
    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE |
                 GLS_CULL_DISABLE | GLS_BLEND_BLEND);
    GL_ArrayBits(GLA_NONE);
    GL_LoadUniforms();
    qglDrawArrays(GL_TRIANGLES, 0, 3);
    GL_ExtBits(GLSEXT_NONE);
    GL_BindArrays(VA_3D);
    GL_DebugGroupEnd(&dbg);
}

static int GL_CompareAlphaFacesDesc(const void *a, const void *b)
{
    const gl_alpha_sort_t *ea = (const gl_alpha_sort_t *)a;
    const gl_alpha_sort_t *eb = (const gl_alpha_sort_t *)b;
    if (ea->dist2 < eb->dist2) return 1;
    if (ea->dist2 > eb->dist2) return -1;
    return 0;
}

static void GL_ComputeAlphaFaceCenter(const bsp_t *bsp, const mface_t *face, vec3_t out_center)
{
    VectorClear(out_center);
    if (bsp && bsp->edges && bsp->vertices && face && face->numsurfedges > 0 && face->firstsurfedge) {
        int count = 0;
        for (int i = 0; i < face->numsurfedges; i++) {
            const msurfedge_t *se = &face->firstsurfedge[i];
            if ((int)se->edge < bsp->numedges) {
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx < bsp->numvertices) {
                    VectorAdd(out_center, bsp->vertices[vidx].point, out_center);
                    count++;
                }
            }
        }
        if (count > 0) {
            VectorScale(out_center, 1.0f / (float)count, out_center);
        }
    }
    if (face && face->entity && face->entity != &gl_world) {
        if (!VectorEmpty(face->entity->angles)) {
            vec3_t axis[3], rot;
            AnglesToAxis(face->entity->angles, axis);
            rot[0] = out_center[0] * axis[0][0] + out_center[1] * axis[1][0] + out_center[2] * axis[2][0];
            rot[1] = out_center[0] * axis[0][1] + out_center[1] * axis[1][1] + out_center[2] * axis[2][1];
            rot[2] = out_center[0] * axis[0][2] + out_center[1] * axis[1][2] + out_center[2] * axis[2][2];
            VectorCopy(rot, out_center);
        }
        VectorAdd(out_center, face->entity->origin, out_center);
    }
}

void GL_DrawAlphaFaces(void)
{
    if (!faces_alpha)
        return;

    tess.dlight_bits = 0;
    glr.active_dlightframe = glr.world_dlightframe;

    glr.ent = NULL;

    GL_BindArrays(VA_3D);

    const bool has_liquid = gl_static.use_shaders && gls.u_block.liquid_optics[3] > 0.5f &&
                            GL_AlphaFacesNeedRefraction(faces_alpha);
    const bool want_refract = has_liquid && R_Liquids_RefractionActive(gl_warp_refraction->value);
    bool refract_captured = false;

    if (has_liquid && R_Liquids_WantsInteractiveRipples())
        GL_EnsureLiquidRippleTexture();

    /* Sort translucent world and inline-bmodel faces back-to-front (#53) */
    uint32_t count = 0;
    for (const mface_t *face = faces_alpha; face; face = face->next) {
        count++;
    }
    if (count > alpha_sort_cap) {
        uint32_t new_cap = max(count, alpha_sort_cap ? alpha_sort_cap * 2u : 128u);
        Z_Freep(&alpha_sort_buf);
        alpha_sort_buf = R_Malloc(sizeof(*alpha_sort_buf) * new_cap);
        alpha_sort_cap = new_cap;
    }

    const bsp_t *bsp = gl_static.world.cache;
    uint32_t idx = 0;
    for (const mface_t *face = faces_alpha; face; face = face->next) {
        vec3_t center;
        GL_ComputeAlphaFaceCenter(bsp, face, center);
        alpha_sort_buf[idx].face = face;
        alpha_sort_buf[idx].dist2 = DistanceSquared(center, glr.fd.vieworg);
        idx++;
    }
    if (count > 1) {
        qsort(alpha_sort_buf, count, sizeof(*alpha_sort_buf), GL_CompareAlphaFacesDesc);
    }

    const bool use_zfix = gl_zfix && gl_zfix->integer != 0;
    if (use_zfix) {
        qglEnable(GL_POLYGON_OFFSET_FILL);
        qglPolygonOffset(-0.5f, -1.0f);
    }

    for (uint32_t i = 0; i < count; i++) {
        const mface_t *face = alpha_sort_buf[i].face;
        if (want_refract && !refract_captured && (face->statebits & GLS_REFRACT_ENABLE)) {
            /* Capture opaque scene plus any submerged non-warp alpha faces
             * already drawn behind the first refractive liquid surface. */
            GL_UpdateRefractionTexture();
            refract_captured = true;
        }
        if (glr.ent != face->entity) {
            glr.ent = face->entity;
            GL_Flush3D();
            GL_SetEntityAxis();
            GL_RotateForEntity();
        }
        GL_DrawFace(face);
    }

    faces_alpha = NULL;

    GL_Flush3D();

    if (use_zfix) {
        qglDisable(GL_POLYGON_OFFSET_FILL);
    }
}

void GL_DrawDecals(void)
{
    if (!R_Decals_Enabled() || !gl_static.world.cache || glr.in_reflection_pass)
        return;

    const r_decal_poly_t *polys[512];
    float alphas[512];
    const uint32_t count = R_Decals_CollectActive(
        gl_static.world.cache, glr.fd.time, polys, alphas, q_countof(polys));
    if (count == 0)
        return;

    GL_EnsureDecalAtlas();
    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_BindArrays(VA_DECAL);
    if (gls.pbr_active) {
        GL_PBR_BindMaterial(NULL, 0, 0, 0, NULL);
    }
    GL_LoadUniforms();

    const bool use_dlights = gl_static.use_shaders && glr.ppl_bits &&
                             (glr.fd.num_dlights > 0 || glr.clustered_lights_active || GL_Lighting_HasActivePass());
    if (use_dlights) {
        const int nl = min(64, glr.fd.num_dlights);
        glr.ppl_dlight_bits = (nl >= 64) ? ~0ULL : (nl > 0 ? (BIT_ULL(nl) - 1ULL) : 0ULL);
        glr.ppl_dlight_receiver_key = 0;
        GL_LoadLights();
    }
    const glStateBits_t base_state =
        GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE | glr.fog_bits |
        (use_dlights ? glr.ppl_bits : 0);

    qglEnable(GL_POLYGON_OFFSET_FILL);
    qglPolygonOffset(-1.0f, -2.0f);

    const bsp_t *bsp = gl_static.world.cache;
    r_rend18_params_t r18_d;
    R_BlueNoise_GetParams(&r18_d);
    uint16_t vis_order[512];
    uint32_t vis_keys[512];
    uint32_t vis_count = 0;
    bool any_enhanced_decal = false;
    bool any_glow_decal = false;
    const bool allow_lm = (lm.scale > 0.0f && !gl_fullbright->integer);
    for (uint32_t i = 0; i < count; i++) {
        const r_decal_poly_t *dp = polys[i];
        if (!dp || dp->num_verts < 3u || dp->face_index >= (uint32_t)bsp->numfaces)
            continue;
        const mface_t *face = &bsp->faces[dp->face_index];
        if (glr.drawframe && face->drawframe != glr.drawframe)
            continue;
        if (dp->use_enhanced_atlas)
            any_enhanced_decal = true;
        if (dp->glow_seconds > 0.0f &&
            (glr.fd.time - dp->spawn_time) < dp->glow_seconds)
            any_glow_decal = true;
        const bool has_lm = allow_lm && face->light_m != NULL;
        const uint32_t lm_idx = has_lm ? (uint32_t)(face->light_m - lm.lightmaps) : 0u;
        const uint32_t key = ((uint32_t)(dp->use_enhanced_atlas ? 1u : 0u) << 17) |
                             ((uint32_t)(has_lm ? 1u : 0u) << 16) |
                             (lm_idx & 0xFFFFu);
        /* Stable insertion sort groups matching (atlas, lightmap) pairs into single
         * draw calls while preserving chronological spawn order on shared faces. */
        uint32_t pos = vis_count;
        while (pos > 0 && vis_keys[pos - 1] > key) {
            vis_keys[pos] = vis_keys[pos - 1];
            vis_order[pos] = vis_order[pos - 1];
            pos--;
        }
        vis_keys[pos] = key;
        vis_order[pos] = (uint16_t)i;
        vis_count++;
    }
    if (vis_count == 0) {
        qglDisable(GL_POLYGON_OFFSET_FILL);
        return;
    }
    if (any_enhanced_decal) {
        GL_EnsureEnhancedFXAtlases(false, false, false, true);
    }

    GLuint cur_tex = TEXNUM_DECAL_ATLAS;
    GLuint cur_lm = 0;
    bool cur_has_lm = false;
    int numverts = 0;
    vec_t *dst = tess.vertices;

    for (uint32_t v_i = 0; v_i < vis_count; v_i++) {
        const uint32_t i = vis_order[v_i];
        const r_decal_poly_t *dp = polys[i];
        const mface_t *face = &bsp->faces[dp->face_index];
        const bool has_lm = allow_lm && face->light_m != NULL;
        const GLuint lm_tex = has_lm ? lm.texnums[face->light_m - lm.lightmaps] : 0;
        const GLuint decal_tex = (dp->use_enhanced_atlas && gl_static.efx_atlas_gen[R_FX_ATLAS_DECAL_COLOR])
            ? TEXNUM_IMPACT_DECAL_ATLAS : TEXNUM_DECAL_ATLAS;
        const int tri_verts = (int)(dp->num_verts - 2u) * 3;
        if (tri_verts <= 0)
            continue;

        if (numverts > 0 && (decal_tex != cur_tex || lm_tex != cur_lm || has_lm != cur_has_lm ||
                             numverts + tri_verts > TESS_MAX_VERTICES)) {
            GL_BindTexture(TMU_TEXTURE, cur_tex);
            if (cur_has_lm && cur_lm)
                GL_BindTexture(TMU_LIGHTMAP, cur_lm);
            GL_StateBits(base_state | (cur_has_lm ? GLS_LIGHTMAP_ENABLE : 0));
            GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL |
                         (cur_has_lm ? GLA_LMTC : 0));
            GL_LockArrays(numverts);
            qglDrawArrays(GL_TRIANGLES, 0, numverts);
            GL_UnlockArrays();
            c.trisDrawn += numverts / 3;
            c.batchesDrawn++;
            numverts = 0;
            dst = tess.vertices;
        }

        cur_tex = decal_tex;
        cur_lm = lm_tex;
        cur_has_lm = has_lm;

        color_t col = dp->color;
        col.a = (byte)Q_clip((int)(col.a * alphas[i]), 0, 255);
        if (r18_d.reactive_decals) {
            float r_mod = 0.75f, m_mod = 0.2f, cc_mod = 0.0f;
            R_Rend18_ReactiveDecalMaterial((int)dp->kind, (float)col.a / 255.0f, &r_mod, &m_mod, &cc_mod);
            if (dp->kind == R_DECAL_BLOOD && dp->num_verts > 0) {
                /* Wet glossy Fresnel sheen on blood relative to camera angle */
                vec3_t to_cam;
                VectorSubtract(glr.fd.vieworg, dp->verts[0].pos, to_cam);
                if (VectorLength(to_cam) > 1e-4f) {
                    VectorNormalize(to_cam);
                    float ndv = Q_clipf(DotProduct(dp->normal, to_cam), 0.0f, 1.0f);
                    float fres = 0.04f + 0.96f * powf(1.0f - ndv, 4.0f);
                    float boost = 1.0f + fres * cc_mod * 0.85f;
                    col.u8[0] = (byte)Q_clip((int)lroundf((float)col.u8[0] * boost), 0, 255);
                    col.u8[1] = (byte)Q_clip((int)lroundf((float)col.u8[1] * (0.82f + fres * 0.65f)), 0, 255);
                    col.u8[2] = (byte)Q_clip((int)lroundf((float)col.u8[2] * (0.82f + fres * 0.65f)), 0, 255);
                }
            } else {
                /* Matte rough carbon grime masks specular metalness */
                float grime = Q_clipf(1.0f - (r_mod - 0.75f) * 0.65f, 0.72f, 1.0f);
                col.u8[0] = (byte)Q_clip((int)lroundf((float)col.u8[0] * grime), 0, 255);
                col.u8[1] = (byte)Q_clip((int)lroundf((float)col.u8[1] * grime), 0, 255);
                col.u8[2] = (byte)Q_clip((int)lroundf((float)col.u8[2] * grime), 0, 255);
            }
        }

        const r_decal_vert_t *v0 = &dp->verts[0];
        const float lm_s0 = has_lm ? (face->light_s + v0->lm_local[0]) * lm.scale : 0.0f;
        const float lm_t0 = has_lm ? (face->light_t + v0->lm_local[1]) * lm.scale : 0.0f;

        for (uint32_t t = 1; t + 1 < dp->num_verts; t++) {
            const r_decal_vert_t *v1 = &dp->verts[t];
            const r_decal_vert_t *v2 = &dp->verts[t + 1];
            const r_decal_vert_t *tri[3] = { v0, v1, v2 };
            const float lms[3] = {
                lm_s0,
                has_lm ? (face->light_s + v1->lm_local[0]) * lm.scale : 0.0f,
                has_lm ? (face->light_s + v2->lm_local[0]) * lm.scale : 0.0f,
            };
            const float lmt[3] = {
                lm_t0,
                has_lm ? (face->light_t + v1->lm_local[1]) * lm.scale : 0.0f,
                has_lm ? (face->light_t + v2->lm_local[1]) * lm.scale : 0.0f,
            };
            for (int k = 0; k < 3; k++) {
                VectorCopy(tri[k]->pos, dst);
                WN32(dst + 3, col.u32);
                dst[4] = tri[k]->tc[0];
                dst[5] = tri[k]->tc[1];
                dst[6] = lms[k];
                dst[7] = lmt[k];
                VectorCopy(dp->normal, dst + 8);
                dst += VERTEX_SIZE;
                numverts++;
            }
        }
    }

    if (numverts > 0) {
        GL_BindTexture(TMU_TEXTURE, cur_tex);
        if (cur_has_lm && cur_lm)
            GL_BindTexture(TMU_LIGHTMAP, cur_lm);
        GL_StateBits(base_state | (cur_has_lm ? GLS_LIGHTMAP_ENABLE : 0));
        GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL |
                     (cur_has_lm ? GLA_LMTC : 0));
        GL_LockArrays(numverts);
        qglDrawArrays(GL_TRIANGLES, 0, numverts);
        GL_UnlockArrays();
        c.trisDrawn += numverts / 3;
        c.batchesDrawn++;
    }

    /* REND-22: Additive cooling hot-ember glow overlay on fresh rail/blast/plasma burns */
    if (any_glow_decal) {
        const glStateBits_t glow_state =
            GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE | glr.fog_bits |
            ((glr.framebuffer_bound && gl_bloom && gl_bloom->integer && gl_static.postfx_bloom_mrt)
                 ? (GLS_BLOOM_GENERATE | GLS_BLOOM_SHELL) : 0ULL);
        const bool have_enh_tex = (gl_static.efx_atlas_gen[R_FX_ATLAS_DECAL_COLOR] != 0u);
        GLuint cur_gtex = 0;
        numverts = 0;
        dst = tess.vertices;
        for (uint32_t v_i = 0; v_i < vis_count; v_i++) {
            const uint32_t i = vis_order[v_i];
            const r_decal_poly_t *dp = polys[i];
            if (dp->glow_seconds <= 0.0f)
                continue;
            float age = glr.fd.time - dp->spawn_time;
            if (age < 0.0f || age >= dp->glow_seconds)
                continue;
            float heat = 1.0f - age / dp->glow_seconds;
            heat *= heat;
            if (heat <= 0.01f)
                continue;
            const int tri_verts = (int)(dp->num_verts - 2u) * 3;
            if (tri_verts <= 0)
                continue;
            const bool use_enh_glow = dp->use_enhanced_atlas && have_enh_tex;
            const GLuint gtex = use_enh_glow ? TEXNUM_IMPACT_DECAL_ATLAS : TEXNUM_DECAL_ATLAS;
            if (numverts > 0 && (cur_gtex != gtex || numverts + tri_verts > TESS_MAX_VERTICES)) {
                GL_BindTexture(TMU_TEXTURE, cur_gtex);
                GL_StateBits(glow_state);
                GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL);
                GL_LockArrays(numverts);
                qglDrawArrays(GL_TRIANGLES, 0, numverts);
                GL_UnlockArrays();
                c.trisDrawn += numverts / 3;
                c.batchesDrawn++;
                numverts = 0;
                dst = tess.vertices;
            }
            cur_gtex = gtex;
            /* Shift enhanced 4x4 impact decal UVs onto tile 12 (col=0, row=3 radial hot ember glow) */
            const float uv_du = use_enh_glow ? ((0.0f - (float)(dp->atlas_tile & 3u)) * 0.25f) : 0.0f;
            const float uv_dv = use_enh_glow ? ((3.0f - (float)(dp->atlas_tile >> 2u)) * 0.25f) : 0.0f;
            color_t gcol;
            gcol.u8[0] = (byte)Q_clip((int)(dp->glow_rgb[0] * heat * 255.0f), 0, 255);
            gcol.u8[1] = (byte)Q_clip((int)(dp->glow_rgb[1] * heat * 255.0f), 0, 255);
            gcol.u8[2] = (byte)Q_clip((int)(dp->glow_rgb[2] * heat * 255.0f), 0, 255);
            gcol.u8[3] = (byte)Q_clip((int)(heat * alphas[i] * 220.0f), 0, 255);
            const r_decal_vert_t *v0 = &dp->verts[0];
            for (uint32_t t = 1; t + 1 < dp->num_verts; t++) {
                const r_decal_vert_t *tri[3] = { v0, &dp->verts[t], &dp->verts[t + 1] };
                for (int k = 0; k < 3; k++) {
                    VectorCopy(tri[k]->pos, dst);
                    WN32(dst + 3, gcol.u32);
                    dst[4] = tri[k]->tc[0] + uv_du;
                    dst[5] = tri[k]->tc[1] + uv_dv;
                    dst[6] = 0.0f;
                    dst[7] = 0.0f;
                    VectorCopy(dp->normal, dst + 8);
                    dst += VERTEX_SIZE;
                    numverts++;
                }
            }
        }
        if (numverts > 0 && cur_gtex) {
            GL_BindTexture(TMU_TEXTURE, cur_gtex);
            GL_StateBits(glow_state);
            GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR | GLA_NORMAL);
            GL_LockArrays(numverts);
            qglDrawArrays(GL_TRIANGLES, 0, numverts);
            GL_UnlockArrays();
            c.trisDrawn += numverts / 3;
            c.batchesDrawn++;
        }
    }

    qglDisable(GL_POLYGON_OFFSET_FILL);
}

void GL_AddSolidFace(mface_t *face)
{
    uint32_t b = face->hash;
    if (q_unlikely(b >= faces_bucket_count))
        return;
    // preserve front-to-back ordering within each collision-free material bucket
    face->next = NULL;
    if (!faces_head[b]) {
        faces_next[b] = &faces_head[b];
        faces_active[faces_active_count++] = b;
    }
    *faces_next[b] = face;
    faces_next[b] = &face->next;
}

void GL_AddAlphaFace(mface_t *face)
{
    // Normalize per-entity dlight stamps onto the frame's world dlight stamp
    // so both world and inline-bmodel alpha faces preserve valid dynamic lights
    // while stale bits from earlier frames are never leaked.
    if (face->dlightframe == glr.dlightframe) {
        face->dlightframe = glr.world_dlightframe;
    } else {
        face->dlightframe = 0;
        face->dlightbits = 0;
    }
    // Track visible horizontal liquid surface AABBs for Ultra deferred caustics & 2D ripple Z
    if (!glr.in_reflection_pass && (face->drawflags & SURF_WARP) && face->plane &&
        gl_static.world.cache && gl_static.world.cache->edges &&
        gl_static.world.cache->vertices && face->firstsurfedge && face->numsurfedges >= 3) {
        vec3_t fn;
        VectorCopy(face->plane->normal, fn);
        if (face->drawflags & DSURF_PLANEBACK)
            VectorNegate(fn, fn);
        if (fabsf(fn[2]) > 0.70f) {
            const bsp_t *bsp = gl_static.world.cache;
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            for (int k = 0; k < face->numsurfedges; ++k) {
                const msurfedge_t *se = &face->firstsurfedge[k];
                if ((int)se->edge < bsp->numedges) {
                    uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                    if ((int)vidx < bsp->numvertices) {
                        vec3_t p;
                        VectorCopy(bsp->vertices[vidx].point, p);
                        if (glr.ent && glr.ent != &gl_world)
                            VectorAdd(p, glr.ent->origin, p);
                        AddPointToBounds(p, mins, maxs);
                    }
                }
            }
            if (mins[0] <= maxs[0]) {
                r_liquid_type_t ltype = R_Liquids_ClassifySurface(bsp, face);
                if (ltype != R_LIQUID_TYPE_LAVA || fn[2] > 0.70f) {
                    mins[2] = maxs[2] - 512.0f;
                    R_Liquids_AddVisibleVolume(mins, maxs, ltype,
                                               (face->drawflags & SURF_FLOWING) != 0);
                }
            }
        }
    }
    // draw back-to-front
    face->entity = glr.ent;
    face->next = faces_alpha;
    faces_alpha = face;
}
