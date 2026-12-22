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
 * REND-23: OpenGL 3D Portal Sky Renderer
 *
 * Implements:
 *  - Indoor zero-cost early-out (skips completely when 0 SURF_SKY faces visible)
 *  - 4-step stencil-masked portal pass (SURF_SKY stencil mark -> masked depth clear
 *    -> backdrop/clouds + animated PBR/unlit/HDR glTF scene -> masked depth restore
 *    + stencil cleanup) keeping world transparents, volumetrics, SSR, DOF, and TAA exact
 *  - Non-stencil offscreen-FBO fallback when stencilbits == 0
 *  - 6-face HDR cubemap bake feeding REND-10 GGX IBL & r_sky3d 1 Low Power mode
 */

#include "sky3d_gl.h"
#include "common/game_profile.h"
#include "renderer/sky3d.h"
#include "renderer/image_codec.h"
#include "renderer/ktx2.h"
#include "renderer/material.h"
#include "renderer/taa.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GL_SKY3D_MAX_LOCAL_LIGHTS 4

typedef struct {
    GLuint vao;
    GLuint vbo;
    GLuint ebo;
    uint32_t num_indices;
    uint64_t vram_bytes;
} gl_sky3d_prim_t;

typedef struct {
    GLuint albedo_tex;
    GLuint normal_tex;
    GLuint mr_tex;
    GLuint occ_tex;
    GLuint emissive_tex;
    bool   has_normal;
    bool   has_mr;
    bool   has_occ;
    bool   has_emissive;
    uint64_t vram_bytes;
} gl_sky3d_mat_t;

typedef struct {
    bool     initialized;
    bool     shaders_ready;
    uint32_t shader_failure_gen;
    uint32_t uploaded_gen;
    bool     ibl_baked_for_gen;
    bool     baked_cube_uploaded;
    bool     last_linear_pipeline;

    GLuint   prog_mask;
    GLuint   prog_mask_composite;
    GLuint   prog_depth;
    GLuint   prog_backdrop;
    GLuint   prog_backdrop_mrt;
    GLuint   prog_mesh;
    GLuint   prog_mesh_mrt;

    GLuint   dummy_vao;
    GLuint   white_tex;
    GLuint   flat_normal_tex;
    GLuint   portal_vao;
    GLuint   portal_vbo;
    size_t   portal_vbo_cap;

    /* Collected visible SURF_SKY triangles for the current frame */
    float   *portal_verts;
    uint32_t portal_vert_count;
    uint32_t portal_vert_cap;

    /* Uploaded glTF primitives & materials */
    gl_sky3d_prim_t *prims;
    uint32_t         num_prims;
    gl_sky3d_mat_t  *mats;
    uint32_t         num_mats;
    uint64_t         scene_vram_bytes;

    /* Non-stencil fallback offscreen target (lazy: 0 B when stencil present) */
    GLuint   fb_fbo;
    GLuint   fb_color;
    GLuint   fb_depth;
    int      fb_w;
    int      fb_h;
    uint64_t fb_vram_bytes;

    r_sky3d_draw_item_t *draw_scratch;
    uint32_t             draw_scratch_cap;
} gl_sky3d_state_t;

static gl_sky3d_state_t gl_s3d;

/* Declared in src/refresh/pbr.c */
extern void GL_PBR_UpdateSkyIblFromFaces(const byte *const faces_rgba[6],
                                         const int face_w[6],
                                         const int face_h[6]);

/* =========================================================================
 * Shader Compilation
 * ========================================================================= */

static const char *const k_sky3d_mask_vs =
    "layout(location = 0) in vec3 in_pos;\n"
    "uniform mat4 u_view_proj;\n"
    "void main() {\n"
    "    gl_Position = u_view_proj * vec4(in_pos, 1.0);\n"
    "}\n";

static const char *const k_sky3d_mask_fs =
    "out vec4 out_color;\n"
    "void main() {\n"
    "    out_color = vec4(0.0);\n"
    "}\n";

static const char *const k_sky3d_comp_fs =
    "uniform sampler2D u_sky_tex;\n"
    "uniform vec4 u_inv_vp;\n"
    "out vec4 out_color;\n"
    "void main() {\n"
    "    vec2 uv = (gl_FragCoord.xy - u_inv_vp.zw) * u_inv_vp.xy;\n"
    "    out_color = texture(u_sky_tex, uv);\n"
    "}\n";

static const char *const k_sky3d_depth_vs =
    "void main() {\n"
    "    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,\n"
    "                  (gl_VertexID == 2) ? 3.0 : -1.0);\n"
    "    gl_Position = vec4(p, 1.0, 1.0);\n"
    "}\n";

static const char *const k_sky3d_backdrop_vs =
    "out vec2 v_ndc;\n"
    "void main() {\n"
    "    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,\n"
    "                  (gl_VertexID == 2) ? 3.0 : -1.0);\n"
    "    v_ndc = p;\n"
    "    gl_Position = vec4(p, 1.0, 1.0);\n"
    "}\n";

static const char *const k_sky3d_backdrop_fs_body =
    "in vec2 v_ndc;\n"
    "uniform vec4 u_cam_fwd;      // xyz=fwd, w=time\n"
    "uniform vec4 u_cam_right;    // xyz=right, w=tan_half_fov_x\n"
    "uniform vec4 u_cam_up;       // xyz=up, w=tan_half_fov_y\n"
    "uniform vec4 u_cam_org;      // xyz=sky_org, w=backdrop_type\n"
    "uniform vec4 u_jitter;       // xy=ndc jitter, z=linear_hdr, w=debug_mode\n"
    "uniform vec4 u_zenith;       // rgb=zenith, w=turbidity\n"
    "uniform vec4 u_horizon;      // rgb=horizon, w=mie_strength\n"
    "uniform vec4 u_nadir;        // rgb=nadir, w=mie_g\n"
    "uniform vec4 u_sun_dir;      // xyz=dir toward sun, w=disk_size\n"
    "uniform vec4 u_sun_color;    // rgb=color, w=disk_intensity\n"
    "uniform vec4 u_atmo_extra;   // x=exposure, y=stars, z=cloud_mode, w=cloud_coverage\n"
    "uniform vec4 u_cloud_lit;    // rgb=lit, w=density\n"
    "uniform vec4 u_cloud_shadow; // rgb=shadow, w=altitude\n"
    "uniform vec4 u_cloud_wind;   // xy=wind, z=scale, w=silver_lining_g\n"
    "uniform vec4 u_world_fog;    // rgb=world_fog_color, w=world_fog_blend\n"
    "float s3d_hash21(vec2 p) {\n"
    "    p = fract(p * vec2(123.34, 456.21));\n"
    "    p += dot(p, p + 45.32);\n"
    "    return fract(p.x * p.y);\n"
    "}\n"
    "float s3d_hash31(vec3 p) {\n"
    "    p = fract(p * vec3(443.8975, 397.2973, 491.1871));\n"
    "    p += dot(p.zxy, p.yxz + 19.19);\n"
    "    return fract(p.x * p.y * p.z);\n"
    "}\n"
    "float s3d_noise(vec2 p) {\n"
    "    vec2 i = floor(p);\n"
    "    vec2 f = fract(p);\n"
    "    vec2 u = f * f * (3.0 - 2.0 * f);\n"
    "    float a = s3d_hash21(i);\n"
    "    float b = s3d_hash21(i + vec2(1.0, 0.0));\n"
    "    float c = s3d_hash21(i + vec2(0.0, 1.0));\n"
    "    float d = s3d_hash21(i + vec2(1.0, 1.0));\n"
    "    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);\n"
    "}\n"
    "float s3d_fbm(vec2 p) {\n"
    "    float v = 0.0;\n"
    "    float a = 0.5;\n"
    "    mat2 m = mat2(0.80, -0.60, 0.60, 0.80);\n"
    "    for (int i = 0; i < 5; ++i) {\n"
    "        v += a * s3d_noise(p);\n"
    "        p = m * p * 2.03 + vec2(17.1, 31.7);\n"
    "        a *= 0.5;\n"
    "    }\n"
    "    return v;\n"
    "}\n"
    "vec3 s3d_lin_to_srgb(vec3 c) {\n"
    "    vec3 lo = c * 12.92;\n"
    "    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;\n"
    "    return mix(lo, hi, step(vec3(0.0031308), c));\n"
    "}\n"
    "void main() {\n"
    "    vec2 uv = v_ndc - u_jitter.xy;\n"
    "    vec3 dir = normalize(u_cam_fwd.xyz +\n"
    "                         u_cam_right.xyz * (uv.x * u_cam_right.w) +\n"
    "                         u_cam_up.xyz * (uv.y * u_cam_up.w));\n"
    "    int btype = int(u_cam_org.w + 0.5);\n"
    "    vec3 col = u_nadir.rgb;\n"
    "    if (btype != 3) {\n"
    "        float up_t = clamp(dir.z, 0.0, 1.0);\n"
    "        if (dir.z >= 0.0) {\n"
    "            col = mix(u_horizon.rgb, u_zenith.rgb, pow(up_t, 0.55));\n"
    "        } else {\n"
    "            col = mix(u_horizon.rgb * 0.85, u_nadir.rgb, clamp(pow(-dir.z, 0.45), 0.0, 1.0));\n"
    "        }\n"
    "        if (btype == 0) {\n"
    "            float horiz = pow(1.0 - abs(dir.z), 4.0);\n"
    "            col += u_horizon.rgb * (0.18 * (u_zenith.w * 0.25) * horiz);\n"
    "            float cos_t = dot(dir, u_sun_dir.xyz);\n"
    "            float g = u_nadir.w;\n"
    "            float g2 = g * g;\n"
    "            float hg = (1.0 - g2) / (12.5663706 * pow(max(1.0 + g2 - 2.0 * g * cos_t, 0.001), 1.5));\n"
    "            col += u_sun_color.rgb * (u_horizon.w * hg * 0.45 * (0.4 + 0.6 * smoothstep(-0.1, 0.15, dir.z)));\n"
    "            float sr = max(u_sun_dir.w, 0.004);\n"
    "            float disk = smoothstep(cos(sr * 1.35), cos(sr * 0.72), cos_t);\n"
    "            col += u_sun_color.rgb * (u_sun_color.w * disk * smoothstep(-0.02, 0.04, dir.z));\n"
    "        }\n"
    "        if (u_atmo_extra.y > 0.001 && dir.z > -0.05) {\n"
    "            vec3 cell = floor(dir * 220.0);\n"
    "            float h = s3d_hash31(cell);\n"
    "            if (h > 0.9945) {\n"
    "                float tw = 0.75 + 0.25 * sin(u_cam_fwd.w * 2.5 + h * 100.0);\n"
    "                float star_b = smoothstep(0.9945, 0.9998, h) * tw * u_atmo_extra.y * smoothstep(-0.02, 0.25, dir.z);\n"
    "                col += vec3(0.92, 0.95, 1.0) * (star_b * 3.5);\n"
    "            }\n"
    "        }\n"
    "        int cmode = int(u_atmo_extra.z + 0.5);\n"
    "        if (cmode > 0 && dir.z > 0.015) {\n"
    "            float t_c = u_cloud_shadow.w / (dir.z + 0.12);\n"
    "            vec2 base_p = (u_cam_org.xy * 0.00045 + dir.xy * (t_c * 0.00038)) * u_cloud_wind.z;\n"
    "            vec2 p0 = base_p + u_cloud_wind.xy * u_cam_fwd.w;\n"
    "            vec2 p1 = base_p * 1.85 + u_cloud_wind.xy * (u_cam_fwd.w * 1.65) + vec2(4.7, -2.3);\n"
    "            float n0 = s3d_fbm(p0);\n"
    "            float n1 = s3d_fbm(p1);\n"
    "            float cov = clamp(u_atmo_extra.w, 0.0, 1.0);\n"
    "            float d0 = smoothstep(1.0 - cov, 1.0 - cov * 0.28, n0);\n"
    "            float d1 = smoothstep(1.0 - cov * 0.85, 1.0 - cov * 0.22, n1) * 0.55;\n"
    "            float dens = clamp((d0 + d1 * (1.0 - d0 * 0.5)) * u_cloud_lit.w, 0.0, 1.0);\n"
    "            float lit_f = 0.55;\n"
    "            if (cmode >= 2) {\n"
    "                vec2 sstep = u_sun_dir.xy * 0.18;\n"
    "                float s1 = s3d_fbm(p0 + sstep);\n"
    "                float s2 = s3d_fbm(p0 + sstep * 2.2);\n"
    "                float occ = clamp((s1 + s2) * 0.5, 0.0, 1.0);\n"
    "                lit_f = clamp(exp(-occ * 1.65) * 1.35, 0.08, 1.0);\n"
    "            } else {\n"
    "                lit_f = clamp(0.35 + 0.65 * (1.0 - d0 * 0.65), 0.15, 1.0);\n"
    "            }\n"
    "            float cg = u_cloud_wind.w;\n"
    "            float cos_c = dot(dir, u_sun_dir.xyz);\n"
    "            float hg_c = (1.0 - cg * cg) / (12.5663706 * pow(max(1.0 + cg * cg - 2.0 * cg * cos_c, 0.002), 1.5));\n"
    "            vec3 ccol = mix(u_cloud_shadow.rgb, u_cloud_lit.rgb, lit_f);\n"
    "            ccol += u_sun_color.rgb * (hg_c * 0.28 * (1.0 - dens * 0.65));\n"
    "            float hfade = smoothstep(0.015, 0.20, dir.z);\n"
    "            col = mix(col, ccol, dens * hfade);\n"
    "        }\n"
    "        col *= u_atmo_extra.x;\n"
    "    }\n"
    "    if (u_world_fog.w > 0.001) {\n"
    "        col = mix(col, u_world_fog.rgb, clamp(u_world_fog.w, 0.0, 1.0));\n"
    "    }\n"
    "    if (u_jitter.w > 0.5 && u_jitter.w < 1.5) {\n"
    "        col = mix(col, vec3(0.0, 1.0, 0.65), 0.22);\n"
    "    }\n"
    "    vec3 out_rgb = col;\n"
    "    if (u_jitter.z < 0.5) {\n"
    "        out_rgb = s3d_lin_to_srgb(col / (vec3(1.0) + max(col, vec3(0.0))));\n"
    "    }\n"
    "    out_color = vec4(out_rgb, 1.0);\n"
    "#ifdef SKY3D_BLOOM_MRT\n"
    "    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 bloom = col * smoothstep(1.0, 2.2, luma) * 0.45;\n"
    "    out_bloom = vec4(bloom, 1.0);\n"
    "#endif\n"
    "}\n";

static const char *const k_sky3d_mesh_vs =
    "layout(location = 0) in vec3 in_pos;\n"
    "layout(location = 1) in vec3 in_normal;\n"
    "layout(location = 2) in vec4 in_tangent;\n"
    "layout(location = 3) in vec2 in_uv;\n"
    "uniform mat4 u_view_proj;\n"
    "uniform mat4 u_model;\n"
    "uniform mat4 u_normal_mat;\n"
    "uniform vec4 u_uv_xform; // xy=offset, zw=scale\n"
    "uniform vec4 u_uv_rot;   // x=rotation\n"
    "out vec3 v_world_pos;\n"
    "out vec3 v_normal;\n"
    "out vec4 v_tangent;\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    vec4 wp = u_model * vec4(in_pos, 1.0);\n"
    "    v_world_pos = wp.xyz;\n"
    "    mat3 nm = mat3(u_normal_mat);\n"
    "    v_normal = normalize(nm * in_normal);\n"
    "    vec3 t = normalize(nm * in_tangent.xyz);\n"
    "    v_tangent = vec4(t, in_tangent.w);\n"
    "    vec2 uv = in_uv * u_uv_xform.zw;\n"
    "    if (abs(u_uv_rot.x) > 1e-5) {\n"
    "        float c = cos(u_uv_rot.x), s = sin(u_uv_rot.x);\n"
    "        uv = vec2(c * uv.x - s * uv.y, s * uv.x + c * uv.y);\n"
    "    }\n"
    "    v_uv = uv + u_uv_xform.xy;\n"
    "    gl_Position = u_view_proj * wp;\n"
    "}\n";

static const char *const k_sky3d_mesh_fs_body =
    "in vec3 v_world_pos;\n"
    "in vec3 v_normal;\n"
    "in vec4 v_tangent;\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_albedo;\n"
    "uniform sampler2D u_normal;\n"
    "uniform sampler2D u_mr;\n"
    "uniform sampler2D u_occ;\n"
    "uniform sampler2D u_emissive;\n"
    "uniform vec4 u_base_color;\n"
    "uniform vec4 u_emissive_factor; // rgb=factor, w=emissive_strength\n"
    "uniform vec4 u_mat_params;      // x=roughness, y=metallic, z=normal_scale, w=alpha_cutoff\n"
    "uniform vec4 u_mat_flags;       // x=unlit, y=alpha_mask, z=has_normal, w=linear_hdr\n"
    "uniform vec4 u_cam_org;         // xyz=sky_org, w=debug_mode\n"
    "uniform vec4 u_sun_dir;         // xyz=dir toward sun, w=sun_intensity\n"
    "uniform vec4 u_sun_color;       // rgb=color, w=num_local_lights\n"
    "uniform vec4 u_amb_sky;         // rgb=sky ambient, w=has_mr\n"
    "uniform vec4 u_amb_ground;      // rgb=ground ambient, w=has_occ\n"
    "uniform vec4 u_sky_fog;         // rgb=color, w=density (negative => disabled)\n"
    "uniform vec4 u_sky_fog2;        // x=start, yzw=world_fog_rgb\n"
    "uniform vec4 u_world_fog_blend; // x=blend, y=has_emissive\n"
    "uniform vec4 u_light_pos[4];    // xyz=pos, w=range\n"
    "uniform vec4 u_light_col[4];    // rgb=color, w=intensity\n"
    "vec3 s3d_srgb_to_lin(vec3 c) {\n"
    "    vec3 lo = c / 12.92;\n"
    "    vec3 hi = pow((max(c, vec3(0.0)) + 0.055) / 1.055, vec3(2.4));\n"
    "    return mix(lo, hi, step(vec3(0.04045), c));\n"
    "}\n"
    "vec3 s3d_lin_to_srgb(vec3 c) {\n"
    "    vec3 lo = c * 12.92;\n"
    "    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;\n"
    "    return mix(lo, hi, step(vec3(0.0031308), c));\n"
    "}\n"
    "vec3 s3d_eval_ggx(vec3 N, vec3 V, vec3 L, vec3 albedo, float rough, float metal, vec3 radiance) {\n"
    "    float ndl = max(dot(N, L), 0.0);\n"
    "    if (ndl <= 0.0) return vec3(0.0);\n"
    "    float ndv = max(dot(N, V), 0.001);\n"
    "    vec3 H = normalize(V + L);\n"
    "    float ndh = max(dot(N, H), 0.0);\n"
    "    float vdh = max(dot(V, H), 0.0);\n"
    "    float a = max(rough * rough, 0.02);\n"
    "    float a2 = a * a;\n"
    "    float denom = ndh * ndh * (a2 - 1.0) + 1.0;\n"
    "    float D = a2 / max(3.14159265 * denom * denom, 1e-5);\n"
    "    float k = (rough + 1.0);\n"
    "    k = (k * k) * 0.125;\n"
    "    float G = (ndv / (ndv * (1.0 - k) + k)) * (ndl / (ndl * (1.0 - k) + k));\n"
    "    vec3 f0 = mix(vec3(0.04), albedo, metal);\n"
    "    vec3 F = f0 + (vec3(1.0) - f0) * pow(1.0 - vdh, 5.0);\n"
    "    vec3 spec = (D * G * F) / max(4.0 * ndv * ndl, 1e-4);\n"
    "    vec3 kd = (vec3(1.0) - F) * (1.0 - metal);\n"
    "    return (kd * albedo * 0.31830989 + spec) * radiance * ndl;\n"
    "}\n"
    "void main() {\n"
    "    vec4 tex = texture(u_albedo, v_uv);\n"
    "    vec4 bc = vec4(s3d_srgb_to_lin(tex.rgb), tex.a) * u_base_color;\n"
    "    if (u_mat_flags.y > 0.5 && bc.a < u_mat_params.w) discard;\n"
    "    vec3 em = u_emissive_factor.rgb * u_emissive_factor.w;\n"
    "    if (u_world_fog_blend.y > 0.5) {\n"
    "        em *= s3d_srgb_to_lin(texture(u_emissive, v_uv).rgb);\n"
    "    }\n"
    "    vec3 col = vec3(0.0);\n"
    "    if (u_mat_flags.x > 0.5) {\n"
    "        col = bc.rgb + em;\n"
    "    } else {\n"
    "        vec3 N = normalize(v_normal);\n"
    "        if (!gl_FrontFacing) N = -N;\n"
    "        if (u_mat_flags.z > 0.5) {\n"
    "            vec3 T = normalize(v_tangent.xyz - N * dot(N, v_tangent.xyz));\n"
    "            vec3 B = cross(N, T) * v_tangent.w;\n"
    "            vec3 tn = texture(u_normal, v_uv).xyz * 2.0 - 1.0;\n"
    "            tn.xy *= u_mat_params.z;\n"
    "            N = normalize(T * tn.x + B * tn.y + N * tn.z);\n"
    "        }\n"
    "        float rough = u_mat_params.x;\n"
    "        float metal = u_mat_params.y;\n"
    "        if (u_amb_sky.w > 0.5) {\n"
    "            vec4 mr = texture(u_mr, v_uv);\n"
    "            rough *= mr.g;\n"
    "            metal *= mr.b;\n"
    "        }\n"
    "        rough = clamp(rough, 0.04, 1.0);\n"
    "        metal = clamp(metal, 0.0, 1.0);\n"
    "        float ao = (u_amb_ground.w > 0.5) ? texture(u_occ, v_uv).r : 1.0;\n"
    "        vec3 V = normalize(u_cam_org.xyz - v_world_pos);\n"
    "        vec3 sun_rad = u_sun_color.rgb * u_sun_dir.w;\n"
    "        col += s3d_eval_ggx(N, V, normalize(u_sun_dir.xyz), bc.rgb, rough, metal, sun_rad);\n"
    "        int nlights = int(u_sun_color.w + 0.5);\n"
    "        for (int i = 0; i < 4; ++i) {\n"
    "            if (i >= nlights) break;\n"
    "            vec3 to_l = u_light_pos[i].xyz - v_world_pos;\n"
    "            float d2 = max(dot(to_l, to_l), 1.0);\n"
    "            float d = sqrt(d2);\n"
    "            float atten = 1.0 / d2;\n"
    "            if (u_light_pos[i].w > 0.001) {\n"
    "                float r = clamp(1.0 - pow(d / u_light_pos[i].w, 4.0), 0.0, 1.0);\n"
    "                atten *= r * r;\n"
    "            }\n"
    "            col += s3d_eval_ggx(N, V, to_l / d, bc.rgb, rough, metal, u_light_col[i].rgb * (u_light_col[i].w * atten));\n"
    "        }\n"
    "        vec3 hemi = mix(u_amb_ground.rgb, u_amb_sky.rgb, N.z * 0.5 + 0.5);\n"
    "        vec3 f0 = mix(vec3(0.04), bc.rgb, metal);\n"
    "        vec3 Fv = f0 + (max(vec3(1.0 - rough), f0) - f0) * pow(1.0 - max(dot(N, V), 0.0), 5.0);\n"
    "        vec3 R = reflect(-V, N);\n"
    "        vec3 env_r = mix(u_amb_ground.rgb, u_amb_sky.rgb * 1.45, clamp(R.z * 0.5 + 0.5, 0.0, 1.0));\n"
    "        col += (bc.rgb * (1.0 - metal) * hemi + Fv * env_r) * ao;\n"
    "        col += em;\n"
    "    }\n"
    "    if (u_sky_fog.w > 0.0) {\n"
    "        float dist = max(length(v_world_pos - u_cam_org.xyz) - u_sky_fog2.x, 0.0);\n"
    "        float ff = 1.0 - exp(-dist * u_sky_fog.w);\n"
    "        col = mix(col, u_sky_fog.rgb, clamp(ff, 0.0, 1.0));\n"
    "    }\n"
    "    if (u_world_fog_blend.x > 0.001) {\n"
    "        col = mix(col, u_sky_fog2.yzw, clamp(u_world_fog_blend.x, 0.0, 1.0));\n"
    "    }\n"
    "    if (u_cam_org.w > 0.5 && u_cam_org.w < 1.5) {\n"
    "        col = mix(col, vec3(0.0, 1.0, 0.65), 0.22);\n"
    "    }\n"
    "    vec3 out_rgb = col;\n"
    "    if (u_mat_flags.w < 0.5) {\n"
    "        out_rgb = s3d_lin_to_srgb(col / (vec3(1.0) + max(col, vec3(0.0))));\n"
    "    }\n"
    "    out_color = vec4(out_rgb, bc.a);\n"
    "#ifdef SKY3D_BLOOM_MRT\n"
    "    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));\n"
    "    vec3 bloom = (em * 0.65) + col * smoothstep(1.1, 2.5, luma) * 0.45;\n"
    "    out_bloom = vec4(bloom, bc.a);\n"
    "#endif\n"
    "}\n";

static GLuint gl_sky3d_compile_shader(GLenum stage, const char *header,
                                      const char *defines, const char *body)
{
    GLuint sh = qglCreateShader(stage);
    if (!sh) return 0;
    const GLchar *parts[3] = { header, defines ? defines : "", body };
    qglShaderSource(sh, 3, parts, NULL);
    qglCompileShader(sh);
    GLint ok = 0;
    qglGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = { 0 };
        qglGetShaderInfoLog(sh, sizeof(log), NULL, log);
        Com_WPrintf("GL_Sky3D: shader compile error: %s\n", log);
        qglDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint gl_sky3d_link_program(const char *vs_body, const char *fs_defs, const char *fs_body)
{
    const char *hdr = gl_config.ver_es
        ? "#version 300 es\nprecision highp float;\n"
        : "#version 330 core\n";
    GLuint vs = gl_sky3d_compile_shader(GL_VERTEX_SHADER, hdr, "", vs_body);
    GLuint fs = gl_sky3d_compile_shader(GL_FRAGMENT_SHADER, hdr, fs_defs, fs_body);
    if (!vs || !fs) {
        if (vs) qglDeleteShader(vs);
        if (fs) qglDeleteShader(fs);
        return 0;
    }
    GLuint prog = qglCreateProgram();
    if (!prog) {
        qglDeleteShader(vs);
        qglDeleteShader(fs);
        return 0;
    }
    qglAttachShader(prog, vs);
    qglAttachShader(prog, fs);
    qglLinkProgram(prog);
    qglDeleteShader(vs);
    qglDeleteShader(fs);
    GLint ok = 0;
    qglGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = { 0 };
        qglGetProgramInfoLog(prog, sizeof(log), NULL, log);
        Com_WPrintf("GL_Sky3D: program link error: %s\n", log);
        qglDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static void gl_sky3d_free_programs(void)
{
    GLuint *programs[] = {
        &gl_s3d.prog_mask, &gl_s3d.prog_mask_composite, &gl_s3d.prog_depth,
        &gl_s3d.prog_backdrop, &gl_s3d.prog_backdrop_mrt,
        &gl_s3d.prog_mesh, &gl_s3d.prog_mesh_mrt,
    };
    for (size_t i = 0; i < q_countof(programs); ++i) {
        if (*programs[i]) qglDeleteProgram(*programs[i]);
        *programs[i] = 0;
    }
    gl_s3d.shaders_ready = false;
}

static bool gl_sky3d_ensure_shaders(void)
{
    if (gl_s3d.shaders_ready) return true;
    if (gl_s3d.shader_failure_gen == R_Sky3D_GetGeneration()) return false;
    if (!gl_static.use_shaders || !qglCreateProgram || !qglGenVertexArrays) {
        return false;
    }

    static const char *const out_single =
        "layout(location = 0) out vec4 out_color;\n";
    static const char *const out_mrt =
        "#define SKY3D_BLOOM_MRT 1\n"
        "layout(location = 0) out vec4 out_color;\n"
        "layout(location = 1) out vec4 out_bloom;\n";

    gl_s3d.prog_mask           = gl_sky3d_link_program(k_sky3d_mask_vs, "", k_sky3d_mask_fs);
    gl_s3d.prog_mask_composite = gl_sky3d_link_program(k_sky3d_mask_vs, "", k_sky3d_comp_fs);
    gl_s3d.prog_depth          = gl_sky3d_link_program(k_sky3d_depth_vs, "", k_sky3d_mask_fs);
    gl_s3d.prog_backdrop       = gl_sky3d_link_program(k_sky3d_backdrop_vs, out_single, k_sky3d_backdrop_fs_body);
    gl_s3d.prog_backdrop_mrt   = gl_sky3d_link_program(k_sky3d_backdrop_vs, out_mrt, k_sky3d_backdrop_fs_body);
    gl_s3d.prog_mesh           = gl_sky3d_link_program(k_sky3d_mesh_vs, out_single, k_sky3d_mesh_fs_body);
    gl_s3d.prog_mesh_mrt       = gl_sky3d_link_program(k_sky3d_mesh_vs, out_mrt, k_sky3d_mesh_fs_body);

    if (!gl_s3d.prog_mask || !gl_s3d.prog_depth ||
        !gl_s3d.prog_backdrop || !gl_s3d.prog_mesh) {
        gl_sky3d_free_programs();
        /* Retry on sky reload, never once per view on unsupported drivers. */
        gl_s3d.shader_failure_gen = R_Sky3D_GetGeneration();
        return false;
    }

    if (!gl_s3d.dummy_vao) qglGenVertexArrays(1, &gl_s3d.dummy_vao);
    if (!gl_s3d.portal_vao) {
        qglGenVertexArrays(1, &gl_s3d.portal_vao);
        qglGenBuffers(1, &gl_s3d.portal_vbo);
        qglBindVertexArray(gl_s3d.portal_vao);
        qglBindBuffer(GL_ARRAY_BUFFER, gl_s3d.portal_vbo);
        qglEnableVertexAttribArray(0);
        qglVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
        qglBindVertexArray(gl_static.array_object);
        qglBindBuffer(GL_ARRAY_BUFFER, gls.currentbuffer[GLB_VBO]);
    }

    if (!gl_s3d.white_tex) {
        static const byte white[4] = { 255, 255, 255, 255 };
        qglGenTextures(1, &gl_s3d.white_tex);
        qglBindTexture(GL_TEXTURE_2D, gl_s3d.white_tex);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    if (!gl_s3d.flat_normal_tex) {
        static const byte flat[4] = { 128, 128, 255, 255 };
        qglGenTextures(1, &gl_s3d.flat_normal_tex);
        qglBindTexture(GL_TEXTURE_2D, gl_s3d.flat_normal_tex);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, flat);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    qglBindTexture(GL_TEXTURE_2D, gls.texnums[gls.server_tmu]);

    gl_s3d.shaders_ready = true;
    return true;
}

/* =========================================================================
 * glTF Scene GPU Upload & Teardown
 * ========================================================================= */

static void gl_sky3d_free_fallback_fbo(void)
{
    if (gl_s3d.fb_fbo)   { qglDeleteFramebuffers(1, &gl_s3d.fb_fbo); gl_s3d.fb_fbo = 0; }
    if (gl_s3d.fb_color) { qglDeleteTextures(1, &gl_s3d.fb_color);   gl_s3d.fb_color = 0; }
    if (gl_s3d.fb_depth) { qglDeleteRenderbuffers(1, &gl_s3d.fb_depth); gl_s3d.fb_depth = 0; }
    gl_s3d.fb_w = gl_s3d.fb_h = 0;
    gl_s3d.fb_vram_bytes = 0;
}

static void gl_sky3d_free_scene_gpu(void)
{
    if (gl_s3d.prims) {
        for (uint32_t i = 0; i < gl_s3d.num_prims; ++i) {
            if (gl_s3d.prims[i].vao) qglDeleteVertexArrays(1, &gl_s3d.prims[i].vao);
            if (gl_s3d.prims[i].vbo) qglDeleteBuffers(1, &gl_s3d.prims[i].vbo);
            if (gl_s3d.prims[i].ebo) qglDeleteBuffers(1, &gl_s3d.prims[i].ebo);
        }
        free(gl_s3d.prims);
        gl_s3d.prims = NULL;
        gl_s3d.num_prims = 0;
    }
    if (gl_s3d.mats) {
        for (uint32_t i = 0; i < gl_s3d.num_mats; ++i) {
            GLuint texs[5] = {
                gl_s3d.mats[i].albedo_tex,
                gl_s3d.mats[i].normal_tex,
                gl_s3d.mats[i].mr_tex,
                gl_s3d.mats[i].occ_tex,
                gl_s3d.mats[i].emissive_tex
            };
            for (int t = 0; t < 5; ++t) {
                if (texs[t] && texs[t] != gl_s3d.white_tex && texs[t] != gl_s3d.flat_normal_tex) {
                    qglDeleteTextures(1, &texs[t]);
                }
            }
        }
        free(gl_s3d.mats);
        gl_s3d.mats = NULL;
        gl_s3d.num_mats = 0;
    }
    gl_s3d.scene_vram_bytes = 0;
    gl_s3d.uploaded_gen = 0;
    gl_s3d.ibl_baked_for_gen = false;
    gl_s3d.baked_cube_uploaded = false;
}

static GLuint gl_sky3d_upload_rgba_tex(const byte *rgba, int w, int h, uint64_t *out_bytes)
{
    if (!rgba || w <= 0 || h <= 0) return 0;
    GLuint tex = 0;
    qglGenTextures(1, &tex);
    if (!tex) return 0;
    qglBindTexture(GL_TEXTURE_2D, tex);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (qglGenerateMipmap) {
        qglGenerateMipmap(GL_TEXTURE_2D);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    } else {
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    qglBindTexture(GL_TEXTURE_2D, 0);
    if (out_bytes) {
        *out_bytes += (uint64_t)w * (uint64_t)h * 4u * 4u / 3u;
    }
    return tex;
}

static GLuint gl_sky3d_load_gltf_image(const r_gltf_model_t *gm,
                                       const char *uri,
                                       int emb_idx,
                                       uint64_t *out_bytes)
{
    const byte *raw = NULL;
    size_t raw_len = 0;
    void *vfs_raw = NULL;
    const char *ext_hint = NULL;

    if (emb_idx >= 0 && (uint32_t)emb_idx < gm->num_embedded_images) {
        raw = gm->embedded_images[emb_idx].data;
        raw_len = gm->embedded_images[emb_idx].size;
        const char *mime = gm->embedded_images[emb_idx].mime_type;
        if (Q_stristr(mime, "ktx2"))     ext_hint = ".ktx2";
        else if (Q_stristr(mime, "png")) ext_hint = ".png";
        else if (Q_stristr(mime, "jpeg") || Q_stristr(mime, "jpg")) ext_hint = ".jpg";
        else if (Q_stristr(mime, "tga")) ext_hint = ".tga";
    } else if (uri && uri[0]) {
        char rel[MAX_QPATH];
        if (R_Gltf_ResolveUriPath(gm->source_path, uri, rel, sizeof(rel))) {
            int flen = FS_LoadFile(rel, &vfs_raw);
            if (flen > 0 && vfs_raw) {
                raw = (const byte *)vfs_raw;
                raw_len = (size_t)flen;
                ext_hint = COM_FileExtension(rel);
            }
        }
    }

    if (!raw || raw_len < 8) {
        if (vfs_raw) FS_FreeFile(vfs_raw);
        return 0;
    }

    GLuint tex = 0;
    /* Check KTX2 magic first (supports BC1-BC7 + HDR BC6H via software decode fallback) */
    static const byte ktx2_magic[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
    if (raw_len >= 12 && !memcmp(raw, ktx2_magic, 12)) {
        r_compressed_image_t cimg;
        memset(&cimg, 0, sizeof(cimg));
        if (R_ParseKTX2(raw, raw_len, &cimg, malloc, free) == Q_ERR_SUCCESS) {
            byte *rgba = NULL;
            bool has_alpha = false;
            if (R_DecodeCompressedToRGBA(&cimg, &rgba, &has_alpha, malloc) == Q_ERR_SUCCESS && rgba) {
                tex = gl_sky3d_upload_rgba_tex(rgba, (int)cimg.width, (int)cimg.height, out_bytes);
                free(rgba);
            }
            R_FreeCompressedImage(&cimg, free);
        }
    } else {
        int w = 0, h = 0;
        byte *rgba = NULL;
        if (R_ImageCodec_DecodeMemoryMalloc(raw, raw_len, ext_hint, &w, &h, &rgba, NULL) && rgba) {
            tex = gl_sky3d_upload_rgba_tex(rgba, w, h, out_bytes);
            free(rgba);
        }
    }

    if (vfs_raw) FS_FreeFile(vfs_raw);
    return tex;
}

static void gl_sky3d_upload_scene(const r_sky3d_scene_t *sc)
{
    gl_sky3d_free_scene_gpu();
    if (!sc || !sc->active) return;

    if (sc->has_gltf_scene && sc->model.num_primitives > 0) {
        const r_gltf_model_t *gm = &sc->model;

        const uint32_t needed = R_Sky3D_CountDraws(sc);
        if (needed > gl_s3d.draw_scratch_cap) {
            r_sky3d_draw_item_t *grown = (r_sky3d_draw_item_t *)realloc(
                gl_s3d.draw_scratch, (size_t)needed * sizeof(*grown));
            if (grown) {
                gl_s3d.draw_scratch = grown;
                gl_s3d.draw_scratch_cap = needed;
            }
        }

        gl_s3d.prims = (gl_sky3d_prim_t *)calloc(gm->num_primitives, sizeof(gl_sky3d_prim_t));
        if (gl_s3d.prims) {
            gl_s3d.num_prims = gm->num_primitives;
            for (uint32_t i = 0; i < gm->num_primitives; ++i) {
                const r_gltf_primitive_t *src = &gm->primitives[i];
                gl_sky3d_prim_t *dst = &gl_s3d.prims[i];
                if (!src->vertices || !src->indices || !src->num_vertices || !src->num_indices) {
                    continue;
                }
                qglGenVertexArrays(1, &dst->vao);
                qglGenBuffers(1, &dst->vbo);
                qglGenBuffers(1, &dst->ebo);
                qglBindVertexArray(dst->vao);

                size_t vbytes = (size_t)src->num_vertices * sizeof(r_gltf_vertex_t);
                size_t ibytes = (size_t)src->num_indices * sizeof(uint32_t);
                qglBindBuffer(GL_ARRAY_BUFFER, dst->vbo);
                qglBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)vbytes, src->vertices, GL_STATIC_DRAW);
                qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, dst->ebo);
                qglBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ibytes, src->indices, GL_STATIC_DRAW);

                qglEnableVertexAttribArray(0);
                qglVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(r_gltf_vertex_t),
                                       (void *)offsetof(r_gltf_vertex_t, pos));
                qglEnableVertexAttribArray(1);
                qglVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(r_gltf_vertex_t),
                                       (void *)offsetof(r_gltf_vertex_t, normal));
                qglEnableVertexAttribArray(2);
                qglVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(r_gltf_vertex_t),
                                       (void *)offsetof(r_gltf_vertex_t, tangent));
                qglEnableVertexAttribArray(3);
                qglVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(r_gltf_vertex_t),
                                       (void *)offsetof(r_gltf_vertex_t, uv));

                qglBindVertexArray(gl_static.array_object);
                qglBindBuffer(GL_ARRAY_BUFFER, gls.currentbuffer[GLB_VBO]);
                qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gls.currentbuffer[GLB_EBO]);

                dst->num_indices = src->num_indices;
                dst->vram_bytes = (uint64_t)vbytes + (uint64_t)ibytes;
                gl_s3d.scene_vram_bytes += dst->vram_bytes;
            }
        }

        if (gm->num_materials > 0) {
            gl_s3d.mats = (gl_sky3d_mat_t *)calloc(gm->num_materials, sizeof(gl_sky3d_mat_t));
            if (gl_s3d.mats) {
                gl_s3d.num_mats = gm->num_materials;
                for (uint32_t i = 0; i < gm->num_materials; ++i) {
                    const r_gltf_material_t *sm = &gm->materials[i];
                    gl_sky3d_mat_t *dm = &gl_s3d.mats[i];
                    dm->albedo_tex = gl_sky3d_load_gltf_image(gm, sm->base_color_uri, sm->base_color_img_idx, &dm->vram_bytes);
                    if (!dm->albedo_tex) dm->albedo_tex = gl_s3d.white_tex;

                    dm->normal_tex = gl_sky3d_load_gltf_image(gm, sm->normal_uri, sm->normal_img_idx, &dm->vram_bytes);
                    dm->has_normal = (dm->normal_tex != 0);
                    if (!dm->normal_tex) dm->normal_tex = gl_s3d.flat_normal_tex;

                    dm->mr_tex = gl_sky3d_load_gltf_image(gm, sm->mr_uri, sm->mr_img_idx, &dm->vram_bytes);
                    dm->has_mr = (dm->mr_tex != 0);
                    if (!dm->mr_tex) dm->mr_tex = gl_s3d.white_tex;

                    dm->occ_tex = gl_sky3d_load_gltf_image(gm, sm->occlusion_uri, sm->occlusion_img_idx, &dm->vram_bytes);
                    dm->has_occ = (dm->occ_tex != 0);
                    if (!dm->occ_tex) dm->occ_tex = gl_s3d.white_tex;

                    dm->emissive_tex = gl_sky3d_load_gltf_image(gm, sm->emissive_uri, sm->emissive_img_idx, &dm->vram_bytes);
                    dm->has_emissive = (dm->emissive_tex != 0);
                    if (!dm->emissive_tex) dm->emissive_tex = gl_s3d.white_tex;

                    gl_s3d.scene_vram_bytes += dm->vram_bytes;
                }
            }
        }
    }

    qglBindTexture(GL_TEXTURE_2D, gls.texnums[gls.server_tmu]);
    gl_s3d.uploaded_gen = sc->generation;
    gl_s3d.ibl_baked_for_gen = false;
    gl_s3d.baked_cube_uploaded = false;
}

/* =========================================================================
 * Core 3D Sky Geometry + Backdrop Draw Helper
 * ========================================================================= */

static void gl_sky3d_draw_contents(const r_sky3d_scene_t *sc,
                                   const r_sky3d_camera_t *cam,
                                   float time_sec,
                                   float jitter_x, float jitter_y,
                                   bool linear_hdr,
                                   bool use_mrt,
                                   bool allow_world_fog,
                                   int debug_mode,
                                   uint32_t ndraws,
                                   uint32_t *out_draws,
                                   uint32_t *out_tris)
{
    const r_sky3d_desc_t *d = &sc->desc;
    const float tan_hx = tanf(cam->fov_x * (M_PIf / 360.0f));
    const float tan_hy = tanf(cam->fov_y * (M_PIf / 360.0f));

    vec3_t wfog_col = { 0.0f, 0.0f, 0.0f };
    float wfog_blend = 0.0f;
    if (allow_world_fog && (glr.fog_bits_sky & GLS_FOG_SKY)) {
        VectorCopy(gls.u_block.fog_color, wfog_col);
        wfog_blend = Q_clipf(gls.u_block.fog_sky_factor * d->lighting.world_fog_influence, 0.0f, 1.0f);
    }

    int eff_cloud_mode = (int)d->backdrop.clouds.mode;
    int max_cloud_q = R_Sky3D_GetCloudQuality();
    if (eff_cloud_mode > max_cloud_q) eff_cloud_mode = max_cloud_q;

    /* 1. Backdrop + Analytic Atmosphere + Cloud Dome */
    if (d->backdrop.type != R_SKY3D_BACKDROP_NONE) {
        GLuint bp = (use_mrt && gl_s3d.prog_backdrop_mrt) ? gl_s3d.prog_backdrop_mrt : gl_s3d.prog_backdrop;
        qglUseProgram(bp);
        qglDisable(GL_DEPTH_TEST);
        qglDepthMask(GL_FALSE);
        qglDisable(GL_BLEND);
        qglDisable(GL_CULL_FACE);

        qglUniform4f(qglGetUniformLocation(bp, "u_cam_fwd"),
                     cam->forward[0], cam->forward[1], cam->forward[2], time_sec);
        qglUniform4f(qglGetUniformLocation(bp, "u_cam_right"),
                     cam->right[0], cam->right[1], cam->right[2], tan_hx);
        qglUniform4f(qglGetUniformLocation(bp, "u_cam_up"),
                     cam->up[0], cam->up[1], cam->up[2], tan_hy);
        qglUniform4f(qglGetUniformLocation(bp, "u_cam_org"),
                     cam->origin[0], cam->origin[1], cam->origin[2], (float)d->backdrop.type);
        qglUniform4f(qglGetUniformLocation(bp, "u_jitter"),
                     jitter_x, jitter_y, linear_hdr ? 1.0f : 0.0f, (float)debug_mode);
        qglUniform4f(qglGetUniformLocation(bp, "u_zenith"),
                     d->backdrop.zenith_color[0], d->backdrop.zenith_color[1], d->backdrop.zenith_color[2],
                     d->backdrop.turbidity);
        qglUniform4f(qglGetUniformLocation(bp, "u_horizon"),
                     d->backdrop.horizon_color[0], d->backdrop.horizon_color[1], d->backdrop.horizon_color[2],
                     d->backdrop.mie_strength);
        qglUniform4f(qglGetUniformLocation(bp, "u_nadir"),
                     d->backdrop.nadir_color[0], d->backdrop.nadir_color[1], d->backdrop.nadir_color[2],
                     d->backdrop.mie_g);
        qglUniform4f(qglGetUniformLocation(bp, "u_sun_dir"),
                     sc->effective_sun_dir[0], sc->effective_sun_dir[1], sc->effective_sun_dir[2],
                     d->backdrop.sun_disk_size);
        qglUniform4f(qglGetUniformLocation(bp, "u_sun_color"),
                     sc->effective_sun_color[0], sc->effective_sun_color[1], sc->effective_sun_color[2],
                     d->backdrop.sun_disk_intensity);
        qglUniform4f(qglGetUniformLocation(bp, "u_atmo_extra"),
                     d->backdrop.exposure, d->backdrop.stars_intensity,
                     (float)eff_cloud_mode, d->backdrop.clouds.coverage);
        qglUniform4f(qglGetUniformLocation(bp, "u_cloud_lit"),
                     d->backdrop.clouds.color_lit[0], d->backdrop.clouds.color_lit[1],
                     d->backdrop.clouds.color_lit[2], d->backdrop.clouds.density);
        qglUniform4f(qglGetUniformLocation(bp, "u_cloud_shadow"),
                     d->backdrop.clouds.color_shadow[0], d->backdrop.clouds.color_shadow[1],
                     d->backdrop.clouds.color_shadow[2], d->backdrop.clouds.altitude);
        qglUniform4f(qglGetUniformLocation(bp, "u_cloud_wind"),
                     d->backdrop.clouds.wind[0], d->backdrop.clouds.wind[1],
                     d->backdrop.clouds.scale, d->backdrop.clouds.silver_lining_g);
        qglUniform4f(qglGetUniformLocation(bp, "u_world_fog"),
                     wfog_col[0], wfog_col[1], wfog_col[2], wfog_blend);

        qglBindVertexArray(gl_s3d.dummy_vao);
        qglDrawArrays(GL_TRIANGLES, 0, 3);
        if (out_draws) (*out_draws)++;
        if (out_tris)  (*out_tris)++;
    }

    /* 2. 3D glTF Scene Meshes (Opaque/Masked -> Sorted Alpha-Blended) */
    if (ndraws == 0) return;

    GLuint mp = (use_mrt && gl_s3d.prog_mesh_mrt) ? gl_s3d.prog_mesh_mrt : gl_s3d.prog_mesh;
    qglUseProgram(mp);
    qglEnable(GL_DEPTH_TEST);
    qglDepthFunc(GL_LEQUAL);
    qglFrontFace(GL_CCW); /* glTF 2.0 right-handed CCW winding */
    qglCullFace(GL_BACK);

    /* Bind sampler units 0..4 */
    qglUniform1i(qglGetUniformLocation(mp, "u_albedo"),   0);
    qglUniform1i(qglGetUniformLocation(mp, "u_normal"),   1);
    qglUniform1i(qglGetUniformLocation(mp, "u_mr"),       2);
    qglUniform1i(qglGetUniformLocation(mp, "u_occ"),      3);
    qglUniform1i(qglGetUniformLocation(mp, "u_emissive"), 4);

    /* Frame uniforms */
    qglUniformMatrix4fv(qglGetUniformLocation(mp, "u_view_proj"), 1, GL_FALSE, cam->view_proj);
    qglUniform4f(qglGetUniformLocation(mp, "u_cam_org"),
                 cam->origin[0], cam->origin[1], cam->origin[2], (float)debug_mode);
    qglUniform4f(qglGetUniformLocation(mp, "u_sun_dir"),
                 sc->effective_sun_dir[0], sc->effective_sun_dir[1], sc->effective_sun_dir[2],
                 sc->effective_sun_intensity);

    float lpos[GL_SKY3D_MAX_LOCAL_LIGHTS * 4] = { 0 };
    float lcol[GL_SKY3D_MAX_LOCAL_LIGHTS * 4] = { 0 };
    int nlocal = 0;
    for (uint32_t li = 0; li < sc->num_lights && nlocal < GL_SKY3D_MAX_LOCAL_LIGHTS; ++li) {
        if (sc->lights[li].kind == R_GLTF_LIGHT_DIRECTIONAL) continue;
        lpos[nlocal * 4 + 0] = sc->lights[li].position[0];
        lpos[nlocal * 4 + 1] = sc->lights[li].position[1];
        lpos[nlocal * 4 + 2] = sc->lights[li].position[2];
        lpos[nlocal * 4 + 3] = sc->lights[li].range;
        lcol[nlocal * 4 + 0] = sc->lights[li].color[0];
        lcol[nlocal * 4 + 1] = sc->lights[li].color[1];
        lcol[nlocal * 4 + 2] = sc->lights[li].color[2];
        lcol[nlocal * 4 + 3] = sc->lights[li].intensity;
        nlocal++;
    }
    qglUniform4f(qglGetUniformLocation(mp, "u_sun_color"),
                 sc->effective_sun_color[0], sc->effective_sun_color[1], sc->effective_sun_color[2],
                 (float)nlocal);
    qglUniform4fv(qglGetUniformLocation(mp, "u_light_pos"), GL_SKY3D_MAX_LOCAL_LIGHTS, lpos);
    qglUniform4fv(qglGetUniformLocation(mp, "u_light_col"), GL_SKY3D_MAX_LOCAL_LIGHTS, lcol);

    qglUniform4f(qglGetUniformLocation(mp, "u_sky_fog"),
                 d->lighting.sky_fog_color[0], d->lighting.sky_fog_color[1], d->lighting.sky_fog_color[2],
                 d->lighting.sky_fog_enabled ? d->lighting.sky_fog_density : -1.0f);
    qglUniform4f(qglGetUniformLocation(mp, "u_sky_fog2"),
                 d->lighting.sky_fog_start, wfog_col[0], wfog_col[1], wfog_col[2]);

    const GLint loc_model   = qglGetUniformLocation(mp, "u_model");
    const GLint loc_nmat    = qglGetUniformLocation(mp, "u_normal_mat");
    const GLint loc_uvx     = qglGetUniformLocation(mp, "u_uv_xform");
    const GLint loc_uvr     = qglGetUniformLocation(mp, "u_uv_rot");
    const GLint loc_bc      = qglGetUniformLocation(mp, "u_base_color");
    const GLint loc_em      = qglGetUniformLocation(mp, "u_emissive_factor");
    const GLint loc_mpar    = qglGetUniformLocation(mp, "u_mat_params");
    const GLint loc_mflg    = qglGetUniformLocation(mp, "u_mat_flags");
    const GLint loc_asky    = qglGetUniformLocation(mp, "u_amb_sky");
    const GLint loc_agnd    = qglGetUniformLocation(mp, "u_amb_ground");
    const GLint loc_wfog    = qglGetUniformLocation(mp, "u_world_fog_blend");

    const r_sky3d_draw_item_t *prev = NULL;
    for (uint32_t i = 0; i < ndraws; ++i) {
        const r_sky3d_draw_item_t *it = &gl_s3d.draw_scratch[i];
        if (it->primitive_index >= gl_s3d.num_prims) continue;
        const gl_sky3d_prim_t *gp = &gl_s3d.prims[it->primitive_index];
        if (!gp->vao || !gp->num_indices) continue;

        /* Instances share material state and geometry. Only their transforms
         * need to be sent for every draw. */
        if (!prev || it->material_index != prev->material_index) {
            if (it->alpha_blend) {
                qglEnable(GL_BLEND);
                qglBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                qglDepthMask(GL_FALSE);
            } else {
                qglDisable(GL_BLEND);
                qglDepthMask(GL_TRUE);
            }
            if (it->double_sided) qglDisable(GL_CULL_FACE);
            else                  qglEnable(GL_CULL_FACE);

            const r_gltf_material_t *sm = (it->material_index >= 0 &&
                                           (uint32_t)it->material_index < sc->model.num_materials)
                ? &sc->model.materials[it->material_index] : NULL;
            const gl_sky3d_mat_t *gm = (it->material_index >= 0 &&
                                        (uint32_t)it->material_index < gl_s3d.num_mats)
                ? &gl_s3d.mats[it->material_index] : NULL;

            qglActiveTexture(GL_TEXTURE0); qglBindTexture(GL_TEXTURE_2D, gm ? gm->albedo_tex : gl_s3d.white_tex);
            qglActiveTexture(GL_TEXTURE1); qglBindTexture(GL_TEXTURE_2D, gm ? gm->normal_tex : gl_s3d.flat_normal_tex);
            qglActiveTexture(GL_TEXTURE2); qglBindTexture(GL_TEXTURE_2D, gm ? gm->mr_tex : gl_s3d.white_tex);
            qglActiveTexture(GL_TEXTURE3); qglBindTexture(GL_TEXTURE_2D, gm ? gm->occ_tex : gl_s3d.white_tex);
            qglActiveTexture(GL_TEXTURE4); qglBindTexture(GL_TEXTURE_2D, gm ? gm->emissive_tex : gl_s3d.white_tex);

            if (sm) {
                qglUniform4f(loc_uvx, sm->uv_offset[0], sm->uv_offset[1], sm->uv_scale[0], sm->uv_scale[1]);
                qglUniform4f(loc_uvr, sm->uv_rotation, 0.0f, 0.0f, 0.0f);
                qglUniform4f(loc_bc, sm->base_color_factor[0], sm->base_color_factor[1],
                             sm->base_color_factor[2], sm->base_color_factor[3]);
                qglUniform4f(loc_em, sm->emissive_factor[0], sm->emissive_factor[1],
                             sm->emissive_factor[2], sm->emissive_strength);
                qglUniform4f(loc_mpar, sm->roughness_factor, sm->metallic_factor,
                             sm->normal_scale, sm->alpha_cutoff);
                qglUniform4f(loc_mflg, sm->unlit ? 1.0f : 0.0f, sm->alpha_mask ? 1.0f : 0.0f,
                             (gm && gm->has_normal) ? 1.0f : 0.0f, linear_hdr ? 1.0f : 0.0f);
            } else {
                qglUniform4f(loc_uvx, 0.0f, 0.0f, 1.0f, 1.0f);
                qglUniform4f(loc_uvr, 0.0f, 0.0f, 0.0f, 0.0f);
                qglUniform4f(loc_bc, 1.0f, 1.0f, 1.0f, 1.0f);
                qglUniform4f(loc_em, 0.0f, 0.0f, 0.0f, 1.0f);
                qglUniform4f(loc_mpar, 0.8f, 0.0f, 1.0f, 0.5f);
                qglUniform4f(loc_mflg, 0.0f, 0.0f, 0.0f, linear_hdr ? 1.0f : 0.0f);
            }
            qglUniform4f(loc_asky, d->lighting.ambient_sky[0], d->lighting.ambient_sky[1],
                         d->lighting.ambient_sky[2], (gm && gm->has_mr) ? 1.0f : 0.0f);
            qglUniform4f(loc_agnd, d->lighting.ambient_ground[0], d->lighting.ambient_ground[1],
                         d->lighting.ambient_ground[2], (gm && gm->has_occ) ? 1.0f : 0.0f);
            qglUniform4f(loc_wfog, wfog_blend, (gm && gm->has_emissive) ? 1.0f : 0.0f, 0.0f, 0.0f);
        }

        qglUniformMatrix4fv(loc_model, 1, GL_FALSE, it->model_mat);
        {
            float nm4[16] = {
                it->normal_mat[0], it->normal_mat[1], it->normal_mat[2], 0.0f,
                it->normal_mat[3], it->normal_mat[4], it->normal_mat[5], 0.0f,
                it->normal_mat[6], it->normal_mat[7], it->normal_mat[8], 0.0f,
                0.0f,              0.0f,              0.0f,              1.0f
            };
            qglUniformMatrix4fv(loc_nmat, 1, GL_FALSE, nm4);
        }

        if (!prev || it->primitive_index != prev->primitive_index)
            qglBindVertexArray(gp->vao);
        prev = it;
        qglDrawElements(GL_TRIANGLES, (GLsizei)gp->num_indices, GL_UNSIGNED_INT, (void *)0);
        if (out_draws) (*out_draws)++;
        if (out_tris)  (*out_tris) += gp->num_indices / 3u;
    }
}

static void gl_sky3d_restore_engine_state(void)
{
    /* Restore fixed-function & shader state back to exact cached gls state so
     * subsequent engine passes (decals, alpha entities, HUD, postfx) see zero drift. */
    qglDisable(GL_STENCIL_TEST);
    qglStencilMask(0xFF);
    qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    const glStateBits_t bits = gls.state_bits;
    if (bits & GLS_DEPTHTEST_DISABLE) qglDisable(GL_DEPTH_TEST);
    else                              qglEnable(GL_DEPTH_TEST);
    qglDepthFunc(GL_LEQUAL);
    qglDepthMask((bits & GLS_DEPTHMASK_FALSE) ? GL_FALSE : GL_TRUE);

    if (bits & GLS_BLEND_MASK) {
        qglEnable(GL_BLEND);
        if (bits & GLS_BLEND_PREMUL)       qglBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        else if (bits & GLS_BLEND_MOD2X)   qglBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
        else if (bits & GLS_BLEND_BLEND)   qglBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        else if (bits & GLS_BLEND_ADD)     qglBlendFunc(GL_SRC_ALPHA, GL_ONE);
        else if (bits & GLS_BLEND_MODULATE)qglBlendFunc(GL_DST_COLOR, GL_ONE);
    } else {
        qglDisable(GL_BLEND);
    }

    if (bits & GLS_CULL_DISABLE) qglDisable(GL_CULL_FACE);
    else                         qglEnable(GL_CULL_FACE);
    qglFrontFace(glr.in_reflection_flip_cull ? GL_CCW : GL_CW);
    qglCullFace(GL_BACK);
    qglClearColor(Vector4Unpack(gl_static.clearcolor));

    if (qglDrawBuffers && glr.framebuffer_bound &&
        !glr.shadow_pass_active && !glr.in_reflection_pass) {
        static const GLenum bufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
        qglDrawBuffers((bits & GLS_BLOOM_GENERATE) ? 2 : 1, bufs);
    }

    for (int t = 4; t >= 0; --t) {
        qglActiveTexture(GL_TEXTURE0 + t);
        qglBindTexture(GL_TEXTURE_2D, gls.texnums[t]);
    }
    qglActiveTexture(GL_TEXTURE0 + gls.server_tmu);

    qglBindVertexArray(gl_static.array_object);
    qglBindBuffer(GL_ARRAY_BUFFER, gls.currentbuffer[GLB_VBO]);
    qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gls.currentbuffer[GLB_EBO]);
    qglUseProgram(gls.current_program);
}

/* =========================================================================
 * 6-Face Cubemap Bake (REND-10 IBL + r_sky3d 1 Low Power Baked Cubemap)
 * ========================================================================= */

static void gl_sky3d_bake_cubemap_and_ibl(const r_sky3d_scene_t *sc)
{
    if (!sc || !sc->active || !qglGenFramebuffers || !qglReadPixels) return;

    const int side = Q_clip((int)sc->desc.lighting.ibl_resolution, 64, 256);

    GLint prev_fbo = 0;
    GLint prev_vp[4] = { 0, 0, 1, 1 };
    qglGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    qglGetIntegerv(GL_VIEWPORT, prev_vp);

    GLuint fbo = 0, col_tex = 0, dep_rbo = 0;
    qglGenFramebuffers(1, &fbo);
    qglGenTextures(1, &col_tex);
    qglGenRenderbuffers(1, &dep_rbo);

    qglBindTexture(GL_TEXTURE_2D, col_tex);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, side, side, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    qglBindRenderbuffer(GL_RENDERBUFFER, dep_rbo);
    qglRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, side, side);

    qglBindFramebuffer(GL_FRAMEBUFFER, fbo);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, col_tex, 0);
    qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, dep_rbo);

    if (qglCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        /* R_Sky3D_ComputeCubemapFaceCamera produces Q2 faces:
         * [0]=+X(rt), [1]=-X(lf), [2]=+Y(bk), [3]=-Y(ft), [4]=+Z(up), [5]=-Z(dn). */
        byte *q2_faces[6] = { NULL };
        int fw[6] = { side, side, side, side, side, side };
        int fh[6] = { side, side, side, side, side, side };
        byte *row_tmp = (byte *)malloc((size_t)side * 4u);
        bool all_ok = (row_tmp != NULL);

        qglViewport(0, 0, side, side);
        qglDisable(GL_STENCIL_TEST);
        qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

        /* All faces share the anchor and animation time, including alpha sort order. */
        uint32_t ndraws = R_Sky3D_BuildDrawList(sc, sc->resolved_anchor, 0.0f, false,
                                                gl_s3d.draw_scratch, gl_s3d.draw_scratch_cap);
        for (int face = 0; face < 6 && all_ok; ++face) {
            r_sky3d_camera_t fcam;
            R_Sky3D_ComputeCubemapFaceCamera(sc, face, false, &fcam);

            qglDepthMask(GL_TRUE);
            qglClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            qglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            gl_sky3d_draw_contents(sc, &fcam, 0.0f, 0.0f, 0.0f,
                                   false, false, false, 0, ndraws, NULL, NULL);

            q2_faces[face] = (byte *)malloc((size_t)side * (size_t)side * 4u);
            if (!q2_faces[face]) {
                all_ok = false;
                break;
            }
            qglReadPixels(0, 0, side, side, GL_RGBA, GL_UNSIGNED_BYTE, q2_faces[face]);
            /* Flip Y from GL bottom-left readback to top-left skybox face orientation */
            for (int y = 0; y < side / 2; ++y) {
                byte *top = q2_faces[face] + (size_t)y * (size_t)side * 4u;
                byte *bot = q2_faces[face] + (size_t)(side - 1 - y) * (size_t)side * 4u;
                memcpy(row_tmp, top, (size_t)side * 4u);
                memcpy(top, bot, (size_t)side * 4u);
                memcpy(bot, row_tmp, (size_t)side * 4u);
            }
        }

        if (all_ok) {
            /* R_IBL_GenerateEnvFromSkybox expects: [0]=+X, [1]=-Y, [2]=-X, [3]=+Y, [4]=+Z, [5]=-Z */
            const byte *const ibl_faces[6] = {
                q2_faces[0], q2_faces[3], q2_faces[1],
                q2_faces[2], q2_faces[4], q2_faces[5]
            };
            GL_PBR_UpdateSkyIblFromFaces(ibl_faces, fw, fh);
            gl_s3d.ibl_baked_for_gen = true;

            if (R_Sky3D_IsBakedCubeActive() && gl_static.use_cubemaps) {
                /* GL_UploadSoFSkyFace expects: [0]=rt(+X), [1]=bk(+Y), [2]=lf(-X), [3]=ft(-Y), [4]=up(+Z), [5]=dn(-Z) */
                static const int sof_from_q2[6] = { 0, 2, 1, 3, 4, 5 };
                for (int si = 0; si < 6; ++si) {
                    GL_UploadSoFSkyFace(si, q2_faces[sof_from_q2[si]], side, side);
                }
                R_SKYTEXTURE->texnum = TEXNUM_CUBEMAP_DEFAULT;
                if (Com_GameUsesQ1Runtime()) {
                    gl_static.q1_custom_skybox = true;
                }
                gl_s3d.baked_cube_uploaded = true;
            }
        }

        free(row_tmp);
        for (int i = 0; i < 6; ++i) free(q2_faces[i]);
    }

    qglBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);
    qglViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    qglDeleteRenderbuffers(1, &dep_rbo);
    qglDeleteTextures(1, &col_tex);
    qglDeleteFramebuffers(1, &fbo);
    gl_sky3d_restore_engine_state();
}

/* =========================================================================
 * Public OpenGL Lifecycle & Portal Pass
 * ========================================================================= */

void GL_Sky3D_Init(void)
{
    memset(&gl_s3d, 0, sizeof(gl_s3d));
    gl_s3d.initialized = true;
}

void GL_Sky3D_Shutdown(void)
{
    gl_sky3d_free_scene_gpu();
    gl_sky3d_free_fallback_fbo();
    gl_sky3d_free_programs();
    if (gl_s3d.dummy_vao)           qglDeleteVertexArrays(1, &gl_s3d.dummy_vao);
    if (gl_s3d.portal_vao)          qglDeleteVertexArrays(1, &gl_s3d.portal_vao);
    if (gl_s3d.portal_vbo)          qglDeleteBuffers(1, &gl_s3d.portal_vbo);
    if (gl_s3d.white_tex)           qglDeleteTextures(1, &gl_s3d.white_tex);
    if (gl_s3d.flat_normal_tex)     qglDeleteTextures(1, &gl_s3d.flat_normal_tex);
    free(gl_s3d.portal_verts);
    free(gl_s3d.draw_scratch);
    memset(&gl_s3d, 0, sizeof(gl_s3d));
}

void GL_Sky3D_BeginFrame(void)
{
    if (!gl_s3d.initialized) return;
    /* GL_DrawWorld can be skipped for a view with no world model. */
    GL_Sky3D_ClearFaces();

    if (!R_Sky3D_IsActive()) {
        if (gl_s3d.num_prims > 0 || gl_s3d.num_mats > 0 || gl_s3d.fb_fbo) {
            gl_sky3d_free_scene_gpu();
            gl_sky3d_free_fallback_fbo();
            r_sky3d_stats_t zero = { 0 };
            R_Sky3D_SetRuntimeStats(&zero);
        }
        return;
    }

    if (!gl_sky3d_ensure_shaders()) return;

    const r_sky3d_scene_t *sc = R_Sky3D_GetScene();
    if (!sc || !sc->active) return;

    if (gl_s3d.uploaded_gen != sc->generation) {
        gl_sky3d_upload_scene(sc);
    }

    const bool need_bake = !gl_s3d.ibl_baked_for_gen ||
                           (gl_static.use_cubemaps && R_Sky3D_IsBakedCubeActive() && !gl_s3d.baked_cube_uploaded);
    if (need_bake) {
        gl_sky3d_bake_cubemap_and_ibl(sc);
    }
}

void GL_Sky3D_ClearFaces(void)
{
    gl_s3d.portal_vert_count = 0;
}

static bool gl_sky3d_has_stencil(void)
{
    return gl_config.stencilbits >= 8 && !glr.in_reflection_pass &&
           (!glr.framebuffer_bound || gl_static.postfx_msaa_samples == 0 ||
            gl_static.postfx_msaa_depth_stencil);
}

bool GL_Sky3D_AddFace(const mface_t *face)
{
    if (!gl_s3d.shaders_ready || gl_s3d.uploaded_gen != R_Sky3D_GetGeneration() ||
        !face || face->numsurfedges < 3 || !gl_static.world.cache ||
        (!gl_sky3d_has_stencil() && (!gl_s3d.prog_mask_composite || !qglGenFramebuffers))) {
        return false;
    }
    const bsp_t *bsp = gl_static.world.cache;
    const uint32_t ntris = (uint32_t)(face->numsurfedges - 2);
    /* Both GLsizei and GLsizeiptr have signed ranges, including on Win32. */
    const uint32_t limit = (uint32_t)min((size_t)INT32_MAX, (size_t)PTRDIFF_MAX / (3u * sizeof(float)));
    if (ntris > (limit - gl_s3d.portal_vert_count) / 3u) return false;
    const uint32_t needed = gl_s3d.portal_vert_count + ntris * 3u;

    if (needed > gl_s3d.portal_vert_cap) {
        uint32_t ncap = max(gl_s3d.portal_vert_cap, 1024u);
        while (ncap < needed) ncap = min(ncap * 2u, limit);
        float *grown = (float *)realloc(gl_s3d.portal_verts, (size_t)ncap * 3u * sizeof(float));
        if (!grown) return false;
        gl_s3d.portal_verts = grown;
        gl_s3d.portal_vert_cap = ncap;
    }

    const msurfedge_t *se0 = face->firstsurfedge;
    const mvertex_t *v0 = bsp->vertices + bsp->edges[se0->edge].v[se0->vert];

    float *dst = gl_s3d.portal_verts + (size_t)gl_s3d.portal_vert_count * 3u;
    for (int i = 1; i < face->numsurfedges - 1; ++i) {
        const msurfedge_t *se1 = face->firstsurfedge + i;
        const msurfedge_t *se2 = face->firstsurfedge + i + 1;
        const mvertex_t *v1 = bsp->vertices + bsp->edges[se1->edge].v[se1->vert];
        const mvertex_t *v2 = bsp->vertices + bsp->edges[se2->edge].v[se2->vert];
        VectorCopy(v0->point, dst + 0);
        VectorCopy(v1->point, dst + 3);
        VectorCopy(v2->point, dst + 6);
        dst += 9;
    }
    gl_s3d.portal_vert_count = needed;
    return true;
}

bool GL_Sky3D_HasCollectedFaces(void)
{
    return gl_s3d.portal_vert_count > 0;
}

static bool gl_sky3d_ensure_fallback_fbo(int w, int h)
{
    if (w <= 0 || h <= 0 || !qglGenFramebuffers) return false;
    if (gl_s3d.fb_fbo && gl_s3d.fb_w == w && gl_s3d.fb_h == h) return true;

    gl_sky3d_free_fallback_fbo();
    qglGenFramebuffers(1, &gl_s3d.fb_fbo);
    qglGenTextures(1, &gl_s3d.fb_color);
    qglGenRenderbuffers(1, &gl_s3d.fb_depth);

    qglBindTexture(GL_TEXTURE_2D, gl_s3d.fb_color);
    const GLint ifmt = GL_IsLinearPipeline() ? GL_RGBA16F : GL_RGBA8;
    qglTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, GL_RGBA,
                  GL_IsLinearPipeline() ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    qglBindRenderbuffer(GL_RENDERBUFFER, gl_s3d.fb_depth);
    qglRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);

    GLint prev_fbo = 0;
    qglGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
    qglBindFramebuffer(GL_FRAMEBUFFER, gl_s3d.fb_fbo);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl_s3d.fb_color, 0);
    qglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, gl_s3d.fb_depth);
    bool ok = (qglCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    qglBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);

    if (!ok) {
        gl_sky3d_free_fallback_fbo();
        return false;
    }
    gl_s3d.fb_w = w;
    gl_s3d.fb_h = h;
    gl_s3d.fb_vram_bytes = (uint64_t)w * (uint64_t)h * (GL_IsLinearPipeline() ? 12u : 8u);
    return true;
}

void GL_Sky3D_RenderScene(void)
{
    if (!gl_s3d.initialized || !R_Sky3D_IsLivePortalActive()) return;
    if (glr.in_reflection_pass && !R_Sky3D_WantsLiveReflections()) return;
    if (!gl_drawsky->integer || (r_fastsky && r_fastsky->integer)) return;

    const r_sky3d_scene_t *sc = R_Sky3D_GetScene();
    if (!sc || !sc->active) return;

    r_sky3d_stats_t stats = {
        .active = true,
        .effective_mode = (int)R_Sky3D_GetEffectiveMode(),
        .ibl_baked = gl_s3d.ibl_baked_for_gen,
        .vram_bytes = gl_s3d.scene_vram_bytes + gl_s3d.fb_vram_bytes
    };

    /* Indoor zero-cost early-out */
    if (gl_s3d.portal_vert_count == 0) {
        stats.skipped_indoors = true;
        R_Sky3D_SetRuntimeStats(&stats);
        return;
    }

    if (!gl_sky3d_ensure_shaders()) return;

    /* Upload visible SURF_SKY triangles for this frame inside our own VAO */
    size_t pbytes = (size_t)gl_s3d.portal_vert_count * 3u * sizeof(float);
    qglBindVertexArray(gl_s3d.portal_vao);
    qglBindBuffer(GL_ARRAY_BUFFER, gl_s3d.portal_vbo);
    if (pbytes > gl_s3d.portal_vbo_cap) {
        size_t ncap = max(pbytes, (size_t)65536u);
        qglBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)ncap, NULL, GL_STREAM_DRAW);
        gl_s3d.portal_vbo_cap = ncap;
    }
    qglBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)pbytes, gl_s3d.portal_verts);

    /* Main world view_proj for SURF_SKY stencil masking */
    mat4_t world_vp;
    memcpy(world_vp, gls.u_block.m_view_proj, sizeof(world_vp));

    float jx = 0.0f, jy = 0.0f;
    if (!glr.in_reflection_pass) {
        R_TAA_GetActiveJitter(&jx, &jy);
    }
    float sky_rot = 0.0f;
    bool sky_auto = false;
    vec3_t sky_axis = { 0.0f, 0.0f, 1.0f };
    R_Sky3D_GetWorldSkyRotation(&sky_rot, &sky_auto, sky_axis);

    r_sky3d_camera_t scam;
    R_Sky3D_ComputeCamera(sc, glr.fd.vieworg, glr.fd.viewangles,
                          glr.fd.fov_x, glr.fd.fov_y,
                          jx, jy, R_Sky3D_GetParallaxMultiplier(),
                          sky_rot, sky_auto, sky_axis, glr.fd.time,
                          false, &scam);

    const bool linear_hdr = GL_IsLinearPipeline();
    const bool use_mrt = glr.framebuffer_bound && !glr.in_reflection_pass &&
                         gl_bloom->integer && gl_static.postfx_bloom_mrt;
    const bool has_stencil = gl_sky3d_has_stencil();

    uint32_t ndraws = R_Sky3D_BuildDrawList(sc, scam.origin, glr.fd.time, R_Sky3D_IsAnimEnabled(),
                                            gl_s3d.draw_scratch, gl_s3d.draw_scratch_cap);
    uint32_t draws = 0, tris = 0;

    if (has_stencil) {
        stats.used_stencil_path = true;

        /* Pass 1: Stencil-mark visible SURF_SKY windows against opaque world depth */
        qglEnable(GL_STENCIL_TEST);
        qglColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        qglEnable(GL_DEPTH_TEST);
        qglDepthFunc(GL_LEQUAL);
        qglDepthMask(GL_FALSE);
        qglDisable(GL_CULL_FACE);
        qglDisable(GL_BLEND);
        qglStencilMask(R_SKY3D_STENCIL_BIT);
        qglStencilFunc(GL_ALWAYS, R_SKY3D_STENCIL_BIT, R_SKY3D_STENCIL_BIT);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

        qglUseProgram(gl_s3d.prog_mask);
        qglUniformMatrix4fv(qglGetUniformLocation(gl_s3d.prog_mask, "u_view_proj"),
                            1, GL_FALSE, world_vp);
        qglBindVertexArray(gl_s3d.portal_vao);
        qglDrawArrays(GL_TRIANGLES, 0, (GLsizei)gl_s3d.portal_vert_count);

        /* Pass 2: Reset depth strictly inside masked sky pixels to z = 1.0 */
        qglDepthFunc(GL_ALWAYS);
        qglDepthMask(GL_TRUE);
        qglStencilMask(0x00);
        qglStencilFunc(GL_EQUAL, R_SKY3D_STENCIL_BIT, R_SKY3D_STENCIL_BIT);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);

        qglUseProgram(gl_s3d.prog_depth);
        qglBindVertexArray(gl_s3d.dummy_vao);
        qglDrawArrays(GL_TRIANGLES, 0, 3);

        /* Pass 3: Render 3D portal sky scene strictly inside stencil == R_SKY3D_STENCIL_BIT */
        if (qglDrawBuffers && glr.framebuffer_bound && !glr.in_reflection_pass) {
            static const GLenum bufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
            qglDrawBuffers(use_mrt ? 2 : 1, bufs);
        }
        qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl_sky3d_draw_contents(sc, &scam, glr.fd.time, jx, jy,
                               linear_hdr, use_mrt, true,
                               R_Sky3D_GetDebugMode(), ndraws, &draws, &tris);

        /* Pass 4: Restore sky depth to z = 1.0 (optical infinity) AND clear R_SKY3D_STENCIL_BIT */
        qglColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        qglEnable(GL_DEPTH_TEST);
        qglDepthFunc(GL_ALWAYS);
        qglDepthMask(GL_TRUE);
        qglDisable(GL_CULL_FACE);
        qglDisable(GL_BLEND);
        qglStencilMask(R_SKY3D_STENCIL_BIT);
        qglStencilFunc(GL_EQUAL, R_SKY3D_STENCIL_BIT, R_SKY3D_STENCIL_BIT);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_ZERO);

        qglUseProgram(gl_s3d.prog_depth);
        qglBindVertexArray(gl_s3d.dummy_vao);
        qglDrawArrays(GL_TRIANGLES, 0, 3);
    } else {
        /* Non-stencil fallback: offscreen sky target composited through SURF_SKY faces */
        stats.used_stencil_path = false;
        GLint prev_fbo = 0;
        GLint prev_vp[4] = { 0, 0, 1, 1 };
        qglGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
        qglGetIntegerv(GL_VIEWPORT, prev_vp);
        if (gl_sky3d_ensure_fallback_fbo(prev_vp[2], prev_vp[3])) {
            qglBindFramebuffer(GL_FRAMEBUFFER, gl_s3d.fb_fbo);
            qglViewport(0, 0, prev_vp[2], prev_vp[3]);
            qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            qglDepthMask(GL_TRUE);
            qglClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            qglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            gl_sky3d_draw_contents(sc, &scam, glr.fd.time, jx, jy,
                                   linear_hdr, false, true,
                                   R_Sky3D_GetDebugMode(), ndraws, &draws, &tris);

            qglBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fbo);
            qglViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
            qglEnable(GL_DEPTH_TEST);
            qglDepthFunc(GL_LEQUAL);
            qglDepthMask(GL_FALSE);
            qglDisable(GL_CULL_FACE);
            qglDisable(GL_BLEND);

            qglUseProgram(gl_s3d.prog_mask_composite);
            qglUniformMatrix4fv(qglGetUniformLocation(gl_s3d.prog_mask_composite, "u_view_proj"),
                                1, GL_FALSE, world_vp);
            qglUniform4f(qglGetUniformLocation(gl_s3d.prog_mask_composite, "u_inv_vp"),
                         1.0f / (float)max(prev_vp[2], 1), 1.0f / (float)max(prev_vp[3], 1),
                         (float)prev_vp[0], (float)prev_vp[1]);
            qglUniform1i(qglGetUniformLocation(gl_s3d.prog_mask_composite, "u_sky_tex"), 0);
            qglActiveTexture(GL_TEXTURE0);
            qglBindTexture(GL_TEXTURE_2D, gl_s3d.fb_color);
            qglBindVertexArray(gl_s3d.portal_vao);
            qglDrawArrays(GL_TRIANGLES, 0, (GLsizei)gl_s3d.portal_vert_count);
        }
    }

    gl_sky3d_restore_engine_state();

    stats.draws_this_frame = draws;
    stats.triangles_this_frame = tris;
    stats.vram_bytes = gl_s3d.scene_vram_bytes + gl_s3d.fb_vram_bytes;
    R_Sky3D_SetRuntimeStats(&stats);
}
