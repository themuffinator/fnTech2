// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Shared GPU data layouts, PBR BRDF, skybox sampling, animated liquid waves,
// blue-noise RNG, and RIS direct-light sampling for fnTech2 Vulkan Ray Tracing
// (both Hybrid Raytracing and Full Path Tracing lighting modes).

#ifndef VK_RT_COMMON_GLSL
#define VK_RT_COMMON_GLSL

#include "vk_rt_ubo.glsl"

const float RT_PI     = 3.14159265359;
const float RT_INV_PI = 0.31830988618;
const float RT_TWO_PI = 6.28318530718;

// Material flags (must match VK_RT_MAT_* in vk_rt.h)
const uint RT_MAT_SKY         = 1u << 0;
const uint RT_MAT_ALPHATEST   = 1u << 1;
const uint RT_MAT_LIQUID      = 1u << 2;
const uint RT_MAT_EMISSIVE    = 1u << 3;
const uint RT_MAT_GLOWMAP     = 1u << 4;
const uint RT_MAT_SRGB        = 1u << 5;
const uint RT_MAT_HAS_NORMAL  = 1u << 6;
const uint RT_MAT_HAS_ORM     = 1u << 7;
const uint RT_MAT_WATER       = 1u << 8;
const uint RT_MAT_SLIME       = 1u << 9;
const uint RT_MAT_LAVA        = 1u << 10;
const uint RT_MAT_FULLBRIGHT  = 1u << 11;
const uint RT_MAT_TRANS       = 1u << 12;
const uint RT_MAT_TWOSIDED    = 1u << 13;
const uint RT_MAT_VIEWERBODY  = 1u << 14;
const uint RT_MAT_NOSHADOW    = 1u << 15;
const uint RT_MAT_LIGHTMAPPED = 1u << 16;
const uint RT_MAT_FLOWING     = 1u << 17;

const uint RT_MAT_SPECIAL_MASK =
    RT_MAT_SKY | RT_MAT_ALPHATEST | RT_MAT_LIQUID | RT_MAT_EMISSIVE |
    RT_MAT_WATER | RT_MAT_SLIME | RT_MAT_LAVA | RT_MAT_TRANS |
    RT_MAT_VIEWERBODY | RT_MAT_NOSHADOW;

struct RtVertex {
    vec4 pos_u;     // xyz = world pos, w = u
    vec4 norm_v;    // xyz = normal,    w = v
    vec4 lm_flags;  // x = lm_u, y = lm_v, z = color_u32 (bits), w = flags (bits)
};

struct RtTri {
    uvec4 data;     // x = i0, y = i1, z = i2, w = mat_id
};

struct RtMaterial {
    uvec4 tex_ids;      // x = albedo, y = normal, z = orm, w = glow
    vec4  emissive;     // rgb = tint, a = strength
    vec4  pbr_params;   // x = base_rough, y = base_metal, z = ior_or_kind, w = normal_scale
    uvec4 flags_pad;    // x = mat_flags, y = color_u32, z = surf_flags, w = pad
};

struct RtLight {
    vec4 pos_radius;      // xyz = origin, w = radius
    vec4 color_intensity; // rgb = linear color, w = intensity
    vec4 dir_cone;        // xyz = direction, w = cone_cos (or < -1.5 for omni)
    vec4 params;          // x = area_radius, y = kind (0=pt,1=spot,2=emissive,3=dyn), z = weight, w = flags
};

layout(std430, set = 0, binding = 1) readonly buffer WorldVerts { RtVertex verts[]; } u_world_verts;
layout(std430, set = 0, binding = 2) readonly buffer WorldTris  { RtTri    tris[];  } u_world_tris;
layout(std430, set = 0, binding = 3) readonly buffer DynVerts   { RtVertex verts[]; } u_dyn_verts;
layout(std430, set = 0, binding = 4) readonly buffer DynTris    { RtTri    tris[];  } u_dyn_tris;
layout(std430, set = 0, binding = 5) readonly buffer Materials  { RtMaterial mats[]; } u_materials;
layout(std430, set = 0, binding = 6) readonly buffer Lights     { RtLight lights[]; } u_lights;

layout(set = 0, binding = 7)  uniform sampler2D u_sky_ibl;
layout(set = 0, binding = 8)  uniform sampler2D u_lightmap;
layout(set = 0, binding = 9)  uniform sampler2D u_blue_noise;
layout(set = 0, binding = 10) uniform sampler2D u_raster_color;
layout(set = 0, binding = 11) uniform sampler2D u_raster_depth;
layout(set = 0, binding = 12) uniform sampler2D u_sky_faces[6];
layout(set = 0, binding = 13) uniform sampler2D u_textures[2048];

// ============================================================================
// Spatiotemporal Blue Noise + PCG RNG
// ============================================================================

uint rt_pcg_next(inout uint state) {
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    state = state * 747796405u + 2891336453u;
    return (word >> 22u) ^ word;
}

uint rt_rng_init(uvec2 px, uint frame_idx, uint salt) {
    uint s = px.x * 1973u + px.y * 9277u + frame_idx * 26699u + salt * 1013904223u + 17u;
    rt_pcg_next(s);
    return s;
}

float rt_rand(inout uint state) {
    return float(rt_pcg_next(state) & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

// High-frequency spatial blue-noise-like dither (Interleaved Gradient Noise)
// paired with Martin Roberts' R2 plastic-constant low-discrepancy temporal sequence
// so adjacent pixels stratify cleanly for SVGF while still-camera accumulation is
// 100% uniform and unbiased on [0, 1)^2.
float rt_ign(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec2 rt_blue_noise2(uvec2 px, uint frame_idx, uint dim) {
    vec2 p = vec2(px);
    float d = float(dim);
    vec2 base = vec2(
        rt_ign(p + vec2(d * 13.71, d * 29.37)),
        rt_ign(p.yx + vec2(d * 41.13 + 7.0, d * 19.91 + 11.0))
    );
    float g = float((frame_idx + dim * 257u) & 4095u);
    return fract(base + vec2(0.7548776662 * g, 0.5698402909 * g));
}

// ============================================================================
// Orthonormal Basis, Ray Offset & BSDF Helpers
// ============================================================================

void rt_build_onb(vec3 n, out vec3 t, out vec3 b) {
    vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

vec3 rt_offset_ray(vec3 p, vec3 geo_n) {
    // Scale-adaptive epsilon prevents self-intersection on both close details
    // and large Quake/Q2 maps (coordinates up to +-8192).
    float s = max(max(abs(p.x), abs(p.y)), max(abs(p.z), 1.0));
    return p + geo_n * max(0.05, s * 1.2e-4);
}

vec3 rt_sample_cosine_hemisphere(vec3 n, vec2 u) {
    float phi = RT_TWO_PI * u.x;
    float r = sqrt(clamp(u.y, 0.0, 1.0));
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(1.0 - u.y, 0.0));
    vec3 t, b;
    rt_build_onb(n, t, b);
    return normalize(t * x + b * y + n * z);
}

vec3 rt_sample_cone(vec3 dir, float sin_radius, vec2 u) {
    if (sin_radius <= 1e-5) {
        return dir;
    }
    float phi = RT_TWO_PI * u.x;
    float r = sqrt(clamp(u.y, 0.0, 1.0)) * sin_radius;
    vec3 t, b;
    rt_build_onb(dir, t, b);
    return normalize(dir + (t * cos(phi) + b * sin(phi)) * r);
}

vec3 rt_fresnel_schlick(float cos_theta, vec3 f0) {
    float m = clamp(1.0 - cos_theta, 0.0, 1.0);
    float m2 = m * m;
    return f0 + (vec3(1.0) - f0) * (m2 * m2 * m);
}

float rt_ggx_d(float ndh, float alpha) {
    float a2 = alpha * alpha;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / max(RT_PI * d * d, 1e-6);
}

float rt_ggx_g1(float ndx, float alpha) {
    float a2 = alpha * alpha;
    return (2.0 * ndx) / max(ndx + sqrt(a2 + (1.0 - a2) * ndx * ndx), 1e-5);
}

// Heitz VNDF importance sampling for GGX microfacet reflection
vec3 rt_sample_ggx_vndf(vec3 V, vec3 N, float roughness, vec2 u) {
    float alpha = max(roughness * roughness, 0.004);
    vec3 T, B;
    rt_build_onb(N, T, B);
    vec3 Vl = vec3(dot(V, T), dot(V, B), max(dot(V, N), 0.001));
    vec3 Vh = normalize(vec3(alpha * Vl.x, alpha * Vl.y, Vl.z));
    float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
    vec3 T1 = lensq > 1e-7 ? vec3(-Vh.y, Vh.x, 0.0) * inversesqrt(lensq) : vec3(1.0, 0.0, 0.0);
    vec3 T2 = cross(Vh, T1);
    float r = sqrt(clamp(u.x, 0.0, 0.9999));
    float phi = RT_TWO_PI * u.y;
    float t1 = r * cos(phi);
    float t2 = r * sin(phi);
    float s = 0.5 * (1.0 + Vh.z);
    t2 = (1.0 - s) * sqrt(max(1.0 - t1 * t1, 0.0)) + s * t2;
    vec3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0, 1.0 - t1 * t1 - t2 * t2)) * Vh;
    vec3 H_local = normalize(vec3(alpha * Nh.x, alpha * Nh.y, max(Nh.z, 0.001)));
    vec3 H = normalize(T * H_local.x + B * H_local.y + N * H_local.z);
    return reflect(-V, H);
}

// Evaluate Cook-Torrance GGX specular & Lambert diffuse separated for demodulation
void rt_eval_direct_brdf(vec3 N, vec3 V, vec3 L, vec3 f0, float roughness,
                         out float diff_w, out vec3 spec_w) {
    float ndl = max(dot(N, L), 0.0);
    float ndv = max(dot(N, V), 1e-4);
    if (ndl <= 0.0) {
        diff_w = 0.0;
        spec_w = vec3(0.0);
        return;
    }
    vec3 H = normalize(V + L);
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float alpha = max(roughness * roughness, 0.004);
    float D = rt_ggx_d(ndh, alpha);
    float G = rt_ggx_g1(ndl, alpha) * rt_ggx_g1(ndv, alpha);
    vec3 F = rt_fresnel_schlick(vdh, f0);
    spec_w = (D * G * F) / max(4.0 * ndv, 1e-4);
    // Lambertian diffuse energy-conserved by (1 - avg F)
    float f_avg = dot(F, vec3(0.3333));
    diff_w = (1.0 - f_avg) * ndl * RT_INV_PI;
}

// ============================================================================
// Skybox Cubemap & Analytical Sun Sampling
// ============================================================================

vec3 rt_sample_sky_ibl(vec3 dir, float lod) {
    vec3 d = normalize(dir);
    float u = atan(d.y, d.x) * (0.5 * RT_INV_PI) + 0.5;
    float v = acos(clamp(d.z, -1.0, 1.0)) * RT_INV_PI;
    return textureLod(u_sky_ibl, vec2(u, v), lod).rgb;
}

vec3 rt_sample_sky(vec3 dir, bool include_sun) {
    vec3 d = normalize(dir);
    // Transform by inverse (transpose) of sky rotation axis
    vec3 sd = vec3(
        u_frame.sky_axis0.x * d.x + u_frame.sky_axis1.x * d.y + u_frame.sky_axis2.x * d.z,
        u_frame.sky_axis0.y * d.x + u_frame.sky_axis1.y * d.y + u_frame.sky_axis2.y * d.z,
        u_frame.sky_axis0.z * d.x + u_frame.sky_axis1.z * d.y + u_frame.sky_axis2.z * d.z
    );

    vec3 sky_col = u_frame.sky_ambient_scale.rgb;
    if (u_frame.rt_params1.w > 0.5) {
        // Project onto Quake II's 6 skybox faces matching vk_world_sky_st_to_vec:
        // 0: +X (rt), 1: -X (lf), 2: +Y (bk), 3: -Y (ft), 4: +Z (up), 5: -Z (dn)
        vec3 ad = abs(sd);
        int face = 0;
        float sc = 0.0, tc = 0.0, ma = 1.0;
        if (ad.x >= ad.y && ad.x >= ad.z) {
            ma = ad.x;
            if (sd.x >= 0.0) { face = 0; sc = -sd.y; tc = -sd.z; }
            else             { face = 1; sc =  sd.y; tc = -sd.z; }
        } else if (ad.y >= ad.x && ad.y >= ad.z) {
            ma = ad.y;
            if (sd.y >= 0.0) { face = 2; sc =  sd.x; tc = -sd.z; }
            else             { face = 3; sc = -sd.x; tc = -sd.z; }
        } else {
            ma = ad.z;
            if (sd.z >= 0.0) { face = 4; sc = -sd.y; tc = -sd.x; }
            else             { face = 5; sc = -sd.y; tc =  sd.x; }
        }
        vec2 suv = clamp(0.5 * (vec2(sc, tc) / max(ma, 1e-6) + 1.0), vec2(0.002), vec2(0.998));
        vec3 sraw = vec3(0.0);
        if (face == 0)      sraw = textureLod(u_sky_faces[0], suv, 0.0).rgb;
        else if (face == 1) sraw = textureLod(u_sky_faces[1], suv, 0.0).rgb;
        else if (face == 2) sraw = textureLod(u_sky_faces[2], suv, 0.0).rgb;
        else if (face == 3) sraw = textureLod(u_sky_faces[3], suv, 0.0).rgb;
        else if (face == 4) sraw = textureLod(u_sky_faces[4], suv, 0.0).rgb;
        else                sraw = textureLod(u_sky_faces[5], suv, 0.0).rgb;
        if ((u_frame.flags.x & RT_FLAG_LINEAR_SCENE) == 0u) {
            sraw = rt_srgb_to_linear(sraw);
        }
        sky_col = sraw * max(u_frame.sky_ambient_scale.w, 0.1);
    } else {
        vec3 ibl = rt_sample_sky_ibl(d, 0.0);
        if (dot(ibl, vec3(1.0)) > 0.001) {
            sky_col = ibl * max(u_frame.sky_ambient_scale.w, 0.5);
        } else {
            float up_t = clamp(d.z * 0.5 + 0.5, 0.0, 1.0);
            sky_col = mix(u_frame.sky_ambient_scale.rgb * 0.5, u_frame.sky_ambient_scale.rgb * 1.8, up_t);
        }
    }

    if (include_sun && (u_frame.flags.x & RT_FLAG_SUN_ACTIVE) != 0u && u_frame.sun_color_int.w > 0.001) {
        float cos_s = dot(d, u_frame.sun_dir_radius.xyz);
        float sun_r = max(u_frame.sun_dir_radius.w, 0.015);
        float disk = smoothstep(cos(sun_r * 1.4), cos(sun_r * 0.7), cos_s);
        float halo = pow(max(cos_s, 0.0), 48.0) * 0.35;
        sky_col += u_frame.sun_color_int.rgb * (u_frame.sun_color_int.w * (disk * 8.0 + halo));
    }
    return sky_col;
}

// ============================================================================
// Animated Procedural Liquid Wave Normals
// ============================================================================

vec3 rt_liquid_normal(vec3 wp, vec3 geo_n, float time_sec, uint mat_flags) {
    float scale = (mat_flags & RT_MAT_LAVA) != 0u ? 0.045 : ((mat_flags & RT_MAT_SLIME) != 0u ? 0.055 : 0.075);
    float speed = (mat_flags & RT_MAT_LAVA) != 0u ? 0.55  : ((mat_flags & RT_MAT_SLIME) != 0u ? 0.90  : 1.45);
    vec3 T, B;
    rt_build_onb(geo_n, T, B);
    vec2 p = vec2(dot(wp, T), dot(wp, B)) * scale;
    float t = time_sec * speed;
    vec2 g = vec2(0.0);
    g += vec2( 1.00,  0.37) * cos(dot(p, vec2( 1.00,  0.37)) + t * 1.15) * 0.40;
    g += vec2(-0.43,  1.00) * cos(dot(p, vec2(-0.43,  1.00)) + t * 1.73) * 0.32;
    g += vec2( 0.89, -0.79) * cos(dot(p * 1.7, vec2(0.89, -0.79)) - t * 2.05) * 0.22;
    g += vec2(-0.71, -0.63) * cos(dot(p * 2.6, vec2(-0.71, -0.63)) + t * 2.61) * 0.14;
    float amp = (mat_flags & RT_MAT_LAVA) != 0u ? 0.10 : ((mat_flags & RT_MAT_SLIME) != 0u ? 0.12 : 0.16);
    return normalize(geo_n + (T * g.x + B * g.y) * amp);
}

// ============================================================================
// Surface Hit Material Evaluation
// ============================================================================

struct RtHit {
    bool hit;
    float t;
    uint instance_id; // 0 = static world, 1 = dynamic entity
    uint tri_idx;
    vec2 bary;
    bool front_face;
};

struct RtSurface {
    vec3 pos;
    vec3 geo_n;
    vec3 shading_n;
    vec3 albedo;      // linear RGB
    vec3 emissive;    // linear HDR RGB
    vec2 uv;
    vec2 lm_uv;
    float roughness;
    float metallic;
    float ao;
    uint mat_id;
    uint mat_flags;
};

vec4 rt_sample_tex_raw_lod(uint tex_id, vec2 uv, float lod) {
    uint idx = min(tex_id, 2047u);
    return textureLod(u_textures[nonuniformEXT(idx)], uv, lod);
}

vec4 rt_sample_tex_raw(uint tex_id, vec2 uv) {
    return rt_sample_tex_raw_lod(tex_id, uv, 0.0);
}

vec4 rt_sample_tex_albedo_lod(uint tex_id, vec2 uv, uint mat_flags, float lod) {
    vec4 c = rt_sample_tex_raw_lod(tex_id, uv, lod);
    if ((mat_flags & RT_MAT_SRGB) == 0u) {
        c.rgb = rt_srgb_to_linear(c.rgb);
    }
    return c;
}

vec4 rt_sample_tex_albedo(uint tex_id, vec2 uv, uint mat_flags) {
    return rt_sample_tex_albedo_lod(tex_id, uv, mat_flags, 0.0);
}

void rt_fetch_tri_verts(uint instance_id, uint tri_idx,
                        out RtVertex v0, out RtVertex v1, out RtVertex v2,
                        out uint mat_id) {
    if (instance_id == 0u) {
        uvec4 t = u_world_tris.tris[tri_idx].data;
        v0 = u_world_verts.verts[t.x];
        v1 = u_world_verts.verts[t.y];
        v2 = u_world_verts.verts[t.z];
        mat_id = t.w;
    } else {
        uvec4 t = u_dyn_tris.tris[tri_idx].data;
        v0 = u_dyn_verts.verts[t.x];
        v1 = u_dyn_verts.verts[t.y];
        v2 = u_dyn_verts.verts[t.z];
        mat_id = t.w;
    }
}

// Evaluate ray hit material with ray-cone / distance-adaptive mip LOD.
// Pass base_lod < 0.0 for sharp primary hits, >= 0.0 for secondary reflection/GI cones.
void rt_eval_surface_lod(RtHit hit, vec3 ray_dir, float base_lod, out RtSurface s) {
    RtVertex v0, v1, v2;
    uint mat_id = 0u;
    rt_fetch_tri_verts(hit.instance_id, hit.tri_idx, v0, v1, v2, mat_id);
    float b1 = hit.bary.x;
    float b2 = hit.bary.y;
    float b0 = max(0.0, 1.0 - b1 - b2);

    vec3 p0 = v0.pos_u.xyz;
    vec3 p1 = v1.pos_u.xyz;
    vec3 p2 = v2.pos_u.xyz;
    s.pos = p0 * b0 + p1 * b1 + p2 * b2;

    vec3 e1 = p1 - p0;
    vec3 e2 = p2 - p0;
    vec3 gn = cross(e2, e1);
    float gn_len2 = dot(gn, gn);
    gn = gn_len2 > 1e-12 ? (gn * inversesqrt(gn_len2)) : vec3(0.0, 0.0, 1.0);

    vec3 sn = v0.norm_v.xyz * b0 + v1.norm_v.xyz * b1 + v2.norm_v.xyz * b2;
    float sn_len2 = dot(sn, sn);
    sn = sn_len2 > 1e-12 ? (sn * inversesqrt(sn_len2)) : gn;

    // Orient geometric & shading normals to face the incoming ray
    if (dot(gn, ray_dir) > 0.0) {
        gn = -gn;
    }
    if (dot(sn, gn) < 0.0) {
        sn = -sn;
    }
    s.geo_n = gn;
    s.shading_n = sn;

    vec2 uv0 = vec2(v0.pos_u.w, v0.norm_v.w);
    vec2 uv1 = vec2(v1.pos_u.w, v1.norm_v.w);
    vec2 uv2 = vec2(v2.pos_u.w, v2.norm_v.w);
    vec2 uv = uv0 * b0 + uv1 * b1 + uv2 * b2;
    s.lm_uv = v0.lm_flags.xy * b0 + v1.lm_flags.xy * b1 + v2.lm_flags.xy * b2;

    mat_id = min(mat_id, max(u_frame.counts.w, 1u) - 1u);
    RtMaterial mat = u_materials.mats[mat_id];
    s.mat_id = mat_id;
    s.mat_flags = mat.flags_pad.x;

    float time_sec = u_frame.camera_origin.w;
    if ((s.mat_flags & RT_MAT_FLOWING) != 0u) {
        uv.x -= ((s.mat_flags & RT_MAT_LIQUID) != 0u ? 0.5 : 1.6) * time_sec;
    }
    if ((s.mat_flags & RT_MAT_LIQUID) != 0u) {
        uv += 0.0625 * sin(uv.yx * 4.0 + time_sec);
    }
    s.uv = uv;

    vec2 duv1 = uv1 - uv0;
    vec2 duv2 = uv2 - uv0;
    float uv_det = duv1.x * duv2.y - duv1.y * duv2.x;

    // Exact triangle texel-density ray-cone mip LOD selection: keeps classic and 4x PBR
    // textures razor-sharp up close while preventing distant shimmering & improving cache hits.
    float tex_lod;
    if (base_lod < 0.0) {
        float px_ang = u_frame.camera_up.w / max(float(u_frame.resolution.y), 1.0);
        float ndr = max(abs(dot(gn, ray_dir)), 0.18);
        float foot_w = hit.t * px_ang * inversesqrt(ndr);
        uint alb_idx = min(mat.tex_ids.x, 2047u);
        vec2 tsz = vec2(textureSize(u_textures[nonuniformEXT(alb_idx)], 0));
        float world_a2 = max(sqrt(gn_len2), 1e-4);
        float tex_a2 = abs(uv_det) * tsz.x * tsz.y;
        float tpu = (tex_a2 > 1e-4) ? clamp(sqrt(tex_a2 / world_a2), 0.25, 16.0) : 1.0;
        tex_lod = clamp(log2(max(foot_w * tpu, 1e-4)) - 0.5, 0.0, 4.0);
    } else {
        tex_lod = clamp(base_lod + 0.35 * log2(1.0 + hit.t * 0.01), 0.0, 4.5);
    }

    vec4 alb = rt_sample_tex_albedo_lod(mat.tex_ids.x, uv, s.mat_flags, tex_lod);
    s.albedo = clamp(alb.rgb, vec3(0.005), vec3(1.0));
    s.roughness = clamp(mat.pbr_params.x, 0.04, 1.0);
    s.metallic = clamp(mat.pbr_params.y, 0.0, 1.0);
    s.ao = 1.0;

    if ((u_frame.flags.x & RT_FLAG_PBR) != 0u) {
        if ((s.mat_flags & RT_MAT_HAS_ORM) != 0u && mat.tex_ids.z > 0u) {
            vec3 orm = rt_sample_tex_raw_lod(mat.tex_ids.z, uv, tex_lod).rgb;
            s.ao = clamp(orm.r, 0.1, 1.0);
            s.roughness = clamp(orm.g, 0.05, 1.0);
            s.metallic = clamp(orm.b, 0.0, 1.0);
        }
        // Skip micro-normal TBN perturbation on diffuse secondary bounce cones (base_lod >= 2.0)
        if (base_lod < 2.0 && (s.mat_flags & RT_MAT_HAS_NORMAL) != 0u && mat.tex_ids.y > 0u) {
            if (abs(uv_det) > 1e-8) {
                float inv_det = 1.0 / uv_det;
                vec3 T = (e1 * duv2.y - e2 * duv1.y) * inv_det;
                vec3 B = (e2 * duv1.x - e1 * duv2.x) * inv_det;
                T = T - s.shading_n * dot(s.shading_n, T);
                float t2 = dot(T, T);
                if (t2 > 1e-8) {
                    T *= inversesqrt(t2);
                    float hand = (dot(cross(s.shading_n, T), B) < 0.0) ? -1.0 : 1.0;
                    B = cross(s.shading_n, T) * hand;
                    vec3 tsn = rt_sample_tex_raw_lod(mat.tex_ids.y, uv, tex_lod).xyz * 2.0 - 1.0;
                    tsn.xy *= max(mat.pbr_params.w, 0.0);
                    tsn.z = sqrt(max(1.0 - dot(tsn.xy, tsn.xy), 0.02));
                    vec3 pert = normalize(T * tsn.x + B * tsn.y + s.shading_n * tsn.z);
                    if (dot(pert, s.geo_n) > 0.05) {
                        s.shading_n = pert;
                    }
                }
            }
        }
    }

    if ((s.mat_flags & RT_MAT_LIQUID) != 0u && (u_frame.flags.x & RT_FLAG_LIQUIDS) != 0u) {
        s.shading_n = rt_liquid_normal(s.pos, s.geo_n, time_sec, s.mat_flags);
    }

    // Emissive radiance (SURF_LIGHT, glowmaps, lava, fullbright)
    s.emissive = vec3(0.0);
    float em_scale = max(u_frame.rt_params0.z, 0.0);
    if ((s.mat_flags & RT_MAT_LAVA) != 0u) {
        float luma = rt_luma(s.albedo);
        s.emissive = s.albedo * (2.6 + 3.0 * luma) * em_scale;
    } else if ((s.mat_flags & RT_MAT_SLIME) != 0u) {
        s.emissive = s.albedo * (0.45 * em_scale);
    }
    if ((s.mat_flags & RT_MAT_GLOWMAP) != 0u && mat.tex_ids.w > 0u) {
        vec4 gtex = rt_sample_tex_raw_lod(mat.tex_ids.w, uv, tex_lod);
        if ((s.mat_flags & RT_MAT_LIGHTMAPPED) != 0u) {
            s.emissive += s.albedo * (gtex.a * 2.4 * em_scale);
        } else {
            vec3 grgb = ((s.mat_flags & RT_MAT_SRGB) == 0u) ? rt_srgb_to_linear(gtex.rgb) : gtex.rgb;
            s.emissive += grgb * (2.2 * em_scale);
        }
    }
    if ((s.mat_flags & RT_MAT_EMISSIVE) != 0u && mat.emissive.a > 0.001) {
        s.emissive += s.albedo * mat.emissive.rgb * (mat.emissive.a * em_scale * 1.35);
    }
    if ((s.mat_flags & RT_MAT_FULLBRIGHT) != 0u) {
        s.emissive += s.albedo * 1.2;
    }
}

void rt_eval_surface(RtHit hit, vec3 ray_dir, out RtSurface s) {
    rt_eval_surface_lod(hit, ray_dir, -1.0, s);
}

vec3 rt_sample_lightmap_linear(vec2 lm_uv) {
    vec3 lm = textureLod(u_lightmap, lm_uv, 0.0).rgb;
    if (u_frame.sky_axis0.w < 0.5) {
        lm = rt_srgb_to_linear(lm);
    }
    return max(lm * max(u_frame.sky_axis2.w, 0.25), vec3(0.0));
}

// ============================================================================
// Physical Light Evaluation & Resampled Importance Sampling (RIS)
// ============================================================================

vec3 rt_eval_light_irradiance(RtLight lt, vec3 pos, vec3 N,
                              out vec3 L_dir, out float dist) {
    vec3 delta = lt.pos_radius.xyz - pos;
    float d2 = dot(delta, delta);
    float radius = max(lt.pos_radius.w, 8.0);
    if (d2 >= radius * radius || d2 < 1e-4) {
        L_dir = vec3(0.0, 0.0, 1.0);
        dist = 1.0;
        return vec3(0.0);
    }
    dist = sqrt(d2);
    L_dir = delta / dist;
    float ndl = dot(N, L_dir);
    if (ndl <= 0.001) {
        return vec3(0.0);
    }

    // Smooth physical-inspired finite-range falloff calibrated to Quake / Q2 light radii
    // and linear radiance flux (compensating for the 1/PI factor in Lambertian BRDF).
    float norm_d = dist / radius;
    float window = clamp(1.0 - norm_d * norm_d, 0.0, 1.0);
    window *= window;
    float soft = max(radius * 0.34, 44.0);
    float att = window * (soft * soft) / (d2 + soft * soft) * 7.5;

    // Spotlight / directional emissive cone falloff
    if (lt.dir_cone.w > -1.5) {
        float cos_a = dot(-L_dir, normalize(lt.dir_cone.xyz));
        float outer_c = lt.dir_cone.w;
        float inner_c = min(outer_c + 0.16, 0.999);
        float spot = smoothstep(outer_c, inner_c, cos_a);
        att *= spot;
    }
    if (att <= 1e-5) {
        return vec3(0.0);
    }
    return lt.color_intensity.rgb * (lt.color_intensity.w * att);
}

#endif // VK_RT_COMMON_GLSL
