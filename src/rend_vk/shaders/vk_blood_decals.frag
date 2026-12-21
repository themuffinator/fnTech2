#version 450

/*
 * REND-22: Vulkan PBR Wet-Blood Surface Decals fragment shader (exact 1:1 parity with OpenGL).
 */

#define VK_SHADOW_MAX_PAGES 64
#define VK_SHADOW_MAX_DLIGHTS 64
#define VK_SHADOW_RESOLUTION_POOL_COUNT 7
#define VK_FOG_GLOBAL 1u
#define VK_FOG_HEIGHT 2u
#define VK_FOG_RADIAL 8u

#define BLOOD_STYLE_BURST   0u
#define BLOOD_STYLE_STREAK  1u
#define BLOOD_STYLE_DRIP    2u
#define BLOOD_STYLE_POOL    3u
#define BLOOD_STYLE_DROPLET 4u
#define BLOOD_STYLE_SKID    5u
#define BLOOD_FLAG_GREEN    (1u << 4u)
#define BLOOD_FLAG_OUTDOOR  (1u << 5u)
#define BLOOD_FLAG_PAINT    (1u << 6u)

struct shadow_page_t {
    mat4 matrix;
    vec4 params;
    vec4 location;
};

struct shadow_dlight_t {
    vec4 position_radius;
    vec4 color_intensity;
    vec4 cone;
    vec4 shadow_pages0;
    vec4 shadow_pages1;
};

struct pbr_probe_t {
    vec4 mins_weight;
    vec4 maxs_pad;
    vec4 center_radius;
    vec4 faces[6];
};

struct pbr_ext_mat_t {
    vec4 p0;
    vec4 p1;
    vec4 p2;
};

layout(set = 0, binding = 4) uniform sampler2D u_blood_atlas;
layout(set = 0, binding = 5) uniform sampler2D u_blood_normal;

layout(std140, set = 0, binding = 8) uniform EfxUniforms {
    mat4 view_proj;
    vec4 cam_org;
    vec4 cam_fwd;
    vec4 cam_right;
    vec4 cam_up;
    vec4 efx_params;
    vec4 efx_viewmodel;
    vec4 efx_screen;
    vec4 liquid_bounds;
    vec4 liquid_surface;
    vec4 view_flags;
} u_efx;

layout(std140, set = 1, binding = 1) uniform ShadowPages {
    vec4 shadow_global;
    vec4 shadow_sun;
    vec4 shadow_moment_tuning;
    vec4 shadow_glowmap_tuning;
    vec4 shadow_dlight_count;
    vec4 view_origin;
    vec4 shadow_fog_color_density;
    vec4 shadow_heightfog_start;
    vec4 shadow_heightfog_end;
    vec4 shadow_fog_params;
    vec4 cluster_view_right;
    vec4 cluster_view_up;
    vec4 cluster_view_forward;
    vec4 cluster_view_origin;
    vec4 cluster_viewport;
    vec4 cluster_depth;
    shadow_page_t shadow_pages[VK_SHADOW_MAX_PAGES];
    shadow_dlight_t shadow_dlights[VK_SHADOW_MAX_DLIGHTS];
    vec4 fx_params;
    mat4 reflect_vp;
    vec4 present_world;
    vec4 depth_fade_params;
    vec4 ripple_pos[4];
    vec4 ripple_params[4];
    vec4 r11_lighting;
    vec4 r11_sun_dir;
    vec4 r11_sun_color;
    vec4 r11_sky_ambient;
    vec4 r11_gi_mins;
    vec4 r11_gi_inv_size;
    vec4 r11_view_dir;
    vec4 r12_vol;
    vec4 r12_vol2;
    vec4 r12_vol_depth;
    vec4 r10_pbr;
    vec4 r10_pbr2;
    vec4 r16_pbr_ext;
    vec4 r18_shadow_fx;
    vec4 r15_cookies;
    vec4 r14_ssr;
    vec4 player_vis_rim_color[8];
    vec4 player_vis_rim_params[8];
};
layout(set = 1, binding = 3) uniform sampler2DArrayShadow shadow_sampler_cmp[VK_SHADOW_RESOLUTION_POOL_COUNT];
layout(std430, set = 1, binding = 4) readonly buffer LightClusters {
    uvec4 masks[];
} light_clusters;
layout(std430, set = 1, binding = 5) readonly buffer LightTable {
    shadow_dlight_t lights[];
} light_table;
layout(std430, set = 1, binding = 6) readonly buffer ShadowPageTable {
    shadow_page_t pages[];
} shadow_page_table;
layout(std430, set = 1, binding = 7) readonly buffer GiGrid {
    vec4 cells[];
} gi_grid;
layout(set = 1, binding = 10) uniform sampler2D pbr_ibl_env;
layout(std430, set = 1, binding = 11) readonly buffer PbrProbes {
    vec4 header;
    pbr_probe_t probes[32];
    pbr_ext_mat_t ext_mats[256];
} pbr_probes;

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in float v_weight;
layout(location = 2) in vec4 v_uv_local;
layout(location = 3) in vec4 v_normal_age;
layout(location = 4) in vec4 v_tangent_sign;
layout(location = 5) in vec3 v_baked_light;
layout(location = 6) flat in uint v_packed_meta;

layout(location = 0) out vec4 o_color;
#ifdef VK_FX_BLOOM_MRT
layout(location = 1) out vec4 o_bloom;
#endif

vec3 efx_srgb_to_lin(vec3 c) {
    vec3 a = max(c, vec3(0.0));
    return mix(a * (1.0 / 12.92), pow((a + 0.055) * (1.0 / 1.055), vec3(2.4)),
               step(vec3(0.04045), a));
}

float bld_ggx(float ndh, float rough) {
    float a = rough * rough; float a2 = a * a;
    float d = (ndh * ndh) * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * d * d, 1e-4);
}

float bld_spec(vec3 N, vec3 V, vec3 L, float rough, float F0) {
    float ndl = clamp(dot(N, L), 0.0, 1.0);
    if (ndl <= 1e-4) return 0.0;
    vec3 H = normalize(V + L);
    float ndh = clamp(dot(N, H), 0.0, 1.0);
    float vdh = clamp(dot(V, H), 0.0, 1.0);
    float ndv = max(dot(N, V), 0.04);
    float D = bld_ggx(ndh, rough);
    float f1 = 1.0 - vdh; float f2 = f1 * f1;
    float F = F0 + (1.0 - F0) * (f2 * f2 * f1);
    float k = (rough + 1.0); k = (k * k) * 0.125;
    float dv = ndv * (1.0 - k) + k;
    float dl_k = ndl * (1.0 - k) + k;
    return min((D * F * ndl) / max(4.0 * dv * dl_k, 0.001), 3.5);
}

vec4 bld_sample_gi(vec3 wp) {
    if (r11_gi_mins.w <= 0.5) {
        return vec4(0.0, 0.0, 0.0, r11_gi_inv_size.w);
    }
    vec3 uvw = clamp((wp - r11_gi_mins.xyz) * r11_gi_inv_size.xyz, vec3(0.0), vec3(1.0));
    vec3 p = clamp(uvw * vec3(16.0, 16.0, 8.0) - vec3(0.5), vec3(0.0), vec3(15.0, 15.0, 7.0));
    ivec3 i0 = ivec3(floor(p));
    ivec3 i1 = min(i0 + ivec3(1), ivec3(15, 15, 7));
    vec3 f = p - vec3(i0);
    int y0 = i0.y * 16, y1 = i1.y * 16;
    int z0 = i0.z * 256, z1 = i1.z * 256;
    vec4 c00 = mix(gi_grid.cells[i0.x + y0 + z0], gi_grid.cells[i1.x + y0 + z0], f.x);
    vec4 c10 = mix(gi_grid.cells[i0.x + y1 + z0], gi_grid.cells[i1.x + y1 + z0], f.x);
    vec4 c01 = mix(gi_grid.cells[i0.x + y0 + z1], gi_grid.cells[i1.x + y0 + z1], f.x);
    vec4 c11 = mix(gi_grid.cells[i0.x + y1 + z1], gi_grid.cells[i1.x + y1 + z1], f.x);
    return mix(mix(c00, c10, f.y), mix(c01, c11, f.y), f.z);
}

vec3 bld_sample_env(vec3 wp, vec3 R, vec3 room_l, float rough, float tier, bool is_lin) {
    float up = clamp(R.z * 0.5 + 0.5, 0.0, 1.0);
    vec3 grad = mix(room_l * 0.28, room_l * 0.88 + vec3(is_lin ? 0.014 : 0.055), pow(up, 0.75));
    if (tier < 1.5) return grad;
    int cnt = int(pbr_probes.header.x + 0.5);
    vec3 psum = vec3(0.0); float wsum = 0.0;
    vec3 sq = R * R;
    for (int i = 0; i < 32; ++i) {
        if (i >= cnt) break;
        vec3 c = pbr_probes.probes[i].center_radius.xyz;
        float rmax = max(pbr_probes.probes[i].center_radius.w, 16.0) * 1.6;
        float rmax2 = rmax * rmax;
        vec3 dv = wp - c;
        float d2 = dot(dv, dv);
        if (d2 >= rmax2) continue;
        float w = max(1.0 - d2 / rmax2, 0.0); w *= w;
        vec3 col = sq.x * (R.x >= 0.0 ? pbr_probes.probes[i].faces[0].rgb : pbr_probes.probes[i].faces[1].rgb)
                 + sq.y * (R.y >= 0.0 ? pbr_probes.probes[i].faces[2].rgb : pbr_probes.probes[i].faces[3].rgb)
                 + sq.z * (R.z >= 0.0 ? pbr_probes.probes[i].faces[4].rgb : pbr_probes.probes[i].faces[5].rgb);
        psum += col * w; wsum += w;
    }
    vec3 env;
    if (wsum >= 0.999) {
        env = psum / wsum;
    } else {
        vec3 d = normalize(R);
        vec2 iuv = vec2(atan(d.y, d.x) * (0.5 / 3.14159265) + 0.5, acos(clamp(d.z, -1.0, 1.0)) / 3.14159265);
        vec3 sky = textureLod(pbr_ibl_env, iuv, clamp(rough, 0.0, 1.0) * 4.0).rgb;
        env = (wsum > 1e-4) ? mix(sky, psum / wsum, clamp(wsum, 0.0, 1.0)) : sky;
    }
    float rlum = clamp(max(room_l.r, max(room_l.g, room_l.b)) * 1.15, 0.0, 1.0);
    return mix(grad, env * (0.35 + 0.65 * rlum), 0.52);
}

float bld_shadow_compare_pl(int pool, float layer, vec2 uv, float depth) {
    switch (pool) {
        case 0: return texture(shadow_sampler_cmp[0], vec4(uv, layer, depth));
        case 1: return texture(shadow_sampler_cmp[1], vec4(uv, layer, depth));
        case 2: return texture(shadow_sampler_cmp[2], vec4(uv, layer, depth));
        case 3: return texture(shadow_sampler_cmp[3], vec4(uv, layer, depth));
        case 4: return texture(shadow_sampler_cmp[4], vec4(uv, layer, depth));
        case 5: return texture(shadow_sampler_cmp[5], vec4(uv, layer, depth));
        default: return texture(shadow_sampler_cmp[6], vec4(uv, layer, depth));
    }
}

float bld_shadow_page_fast(float page_value, vec3 wp, vec3 N, out float covered) {
    covered = 0.0;
    if (page_value < 0.0) return 1.0;
    int page = int(page_value + 0.5);
    if (page < 0 || page >= int(shadow_global.x)) return 1.0;
    shadow_page_t sp = shadow_page_table.pages[page];
    vec4 clip = sp.matrix * vec4(wp + N * sp.params.w, 1.0);
    if (clip.w <= 0.0) return 1.0;
    vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);
    if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) return 1.0;
    covered = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));
    int pool = clamp(int(sp.location.y + 0.5), 0, VK_SHADOW_RESOLUTION_POOL_COUNT - 1);
    int lp = max(int(sp.location.x + 0.5), 0);
    float layer = float(lp & 511);
    int dyn_layer = (lp >> 9) - 1;
    float texel = sp.params.y;
    vec2 uv = clamp(tc.xy, vec2(0.5 * texel), vec2(1.0 - 0.5 * texel));
    float bias = sp.params.z;
    if (sp.location.w > 0.0 && bias > 0.0) {
        float nz = sp.location.z;
        bias = clamp(bias * (nz / max(clip.w * clip.w, nz * nz)), 0.000004, 0.0045);
    }
    float ref_z = tc.z - bias;
    float res = bld_shadow_compare_pl(pool, layer, uv, ref_z);
    if (dyn_layer >= 0 && res > 0.001) {
        res = min(res, bld_shadow_compare_pl(pool, float(dyn_layer), uv, ref_z));
    }
    return mix(1.0, clamp(res, 0.0, 1.0), clamp(shadow_global.y, 0.0, 1.0));
}

float bld_shadow_point_page(shadow_dlight_t dl, vec3 ltf) {
    vec3 a = abs(ltf);
    int face;
    if (a.x >= a.y && a.x >= a.z) face = (ltf.x >= 0.0) ? 0 : 1;
    else if (a.y >= a.z)          face = (ltf.y >= 0.0) ? 2 : 3;
    else                          face = (ltf.z >= 0.0) ? 4 : 5;
    return (face < 4) ? dl.shadow_pages0[face] : dl.shadow_pages1[face - 4];
}

float bld_shadow_light_fast(shadow_dlight_t dl, vec3 wp, vec3 N) {
    float kind = dl.shadow_pages1.z;
    if (kind < 0.5) return 1.0;
    float page = (kind < 1.5) ? bld_shadow_point_page(dl, wp - dl.position_radius.xyz) : dl.shadow_pages0.x;
    float cov = 0.0;
    return bld_shadow_page_fast(page, wp, N, cov);
}

float bld_shadow_sun_fast(vec3 wp, vec3 N) {
    if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;
    int first_page = int(shadow_sun.x + 0.5);
    int page_count = int(shadow_sun.y + 0.5);
    for (int i = 0; i < 4; i++) {
        if (i >= page_count) break;
        float cov = 0.0;
        float v = bld_shadow_page_fast(float(first_page + i), wp, N, cov);
        if (cov > 0.0) return mix(1.0, v, smoothstep(0.0, 0.08, cov));
    }
    return 1.0;
}

void bld_eval_dlight(shadow_dlight_t dl, vec3 N, vec3 V, float rough, float F0, float wet, bool use_shad,
                     inout vec3 dacc, inout vec3 sacc) {
    vec3 to_l = dl.position_radius.xyz - v_world_pos;
    float r = max(dl.position_radius.w, 1.0);
    float d2 = dot(to_l, to_l);
    if (d2 >= r * r) return;
    float inv_d = inversesqrt(max(d2, 1.0));
    float atten = clamp(1.0 - (d2 * inv_d) / r, 0.0, 1.0); atten *= atten;
    if (atten <= 0.001) return;
    vec3 L = to_l * inv_d;
    float spot = 1.0;
    if (dl.cone.w != 0.0) {
        float mag = -dot(L, dl.cone.xyz);
        float cc = clamp(dl.cone.w, -1.0, 0.9999);
        spot = clamp((mag - cc) / max(1.0 - cc, 1e-4), 0.0, 1.0);
        if (spot <= 0.0) return;
    }
    float vis = use_shad ? bld_shadow_light_fast(dl, v_world_pos, N) : 1.0;
    vec3 lcol = max(dl.color_intensity.rgb, vec3(0.0)) * (max(dl.color_intensity.a, 0.0) * atten * spot * vis);
    float ndl = clamp(dot(N, L) * 0.72 + 0.28, 0.0, 1.0);
    dacc += lcol * (ndl * 1.35);
    if (wet > 0.04) sacc += lcol * (bld_spec(N, V, L, rough, F0) * wet * 1.45);
}

void bld_accum_dlights(vec3 N, vec3 V, float rough, float F0, float wet, float tier,
                       out vec3 dacc, out vec3 sacc) {
    dacc = vec3(0.0); sacc = vec3(0.0);
    bool use_shad = (tier >= 2.5);
    if (use_shad && shadow_sun.y > 0.5 && r11_sun_color.a > 0.001) {
        vec3 sdir = normalize(-r11_sun_dir.xyz);
        float svis = bld_shadow_sun_fast(v_world_pos, N);
        float sndl = clamp(dot(N, sdir) * 0.72 + 0.28, 0.0, 1.0);
        vec3 scol = r11_sun_color.rgb * (r11_sun_color.a * svis * 0.65);
        dacc += scol * sndl;
        sacc += scol * (bld_spec(N, V, sdir, rough, F0) * wet * 1.15);
    }
    if (use_shad && r11_lighting.y > 0.5) {
        dacc += bld_sample_gi(v_world_pos).rgb * (max(r11_lighting.z, 0.0) * 0.35);
    }
    uint nlights = uint(shadow_dlight_count.x + 0.5);
    if (nlights == 0u) return;

    bool use_clusters = (cluster_view_origin.w > 0.5);
    if (use_clusters) {
        float vz = dot(v_world_pos - cluster_view_origin.xyz, cluster_view_forward.xyz);
        if (vz > 0.5) {
            int tx = clamp(int((gl_FragCoord.x - cluster_viewport.x) * cluster_viewport.z * 16.0), 0, 15);
            int ty = clamp(int((gl_FragCoord.y - cluster_viewport.y) * cluster_viewport.w * 8.0), 0, 7);
            int tz = clamp(int(floor(log2(max(vz, cluster_depth.x)) * cluster_depth.z + cluster_depth.w)), 0, 23);
            int base = (tx + ty * 16 + tz * 128) * 2;
            uvec4 m0 = light_clusters.masks[base];
            uvec4 m1 = light_clusters.masks[base + 1];
            while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u) {
                uint idx;
                if (m0.x != 0u)      { idx =        uint(findLSB(m0.x)); m0.x &= m0.x - 1u; }
                else if (m0.y != 0u) { idx =  32u + uint(findLSB(m0.y)); m0.y &= m0.y - 1u; }
                else if (m0.z != 0u) { idx =  64u + uint(findLSB(m0.z)); m0.z &= m0.z - 1u; }
                else if (m0.w != 0u) { idx =  96u + uint(findLSB(m0.w)); m0.w &= m0.w - 1u; }
                else if (m1.x != 0u) { idx = 128u + uint(findLSB(m1.x)); m1.x &= m1.x - 1u; }
                else if (m1.y != 0u) { idx = 160u + uint(findLSB(m1.y)); m1.y &= m1.y - 1u; }
                else if (m1.z != 0u) { idx = 192u + uint(findLSB(m1.z)); m1.z &= m1.z - 1u; }
                else                 { idx = 224u + uint(findLSB(m1.w)); m1.w &= m1.w - 1u; }
                if (idx < nlights) {
                    bld_eval_dlight(light_table.lights[idx], N, V, rough, F0, wet, use_shad, dacc, sacc);
                }
            }
        }
    } else {
        int nl = min(int(nlights), 16);
        for (int i = 0; i < 16; i++) {
            if (i >= nl) break;
            bld_eval_dlight(shadow_dlights[i], N, V, rough, F0, wet, use_shad, dacc, sacc);
        }
    }
}

void main() {
    /* Evaluate UV derivatives in uniform control flow BEFORE any discard so
     * normal-map LOD along blood meniscus boundaries is never corrupted. */
    vec2 uv_dx = dFdx(v_uv_local.xy);
    vec2 uv_dy = dFdy(v_uv_local.xy);
    uint pkd = v_packed_meta;
    uint style = pkd & 0xFu;
    bool is_green = (pkd & BLOOD_FLAG_GREEN) != 0u;
    bool is_outdoor = (pkd & BLOOD_FLAG_OUTDOOR) != 0u;
    bool is_paint = (pkd & BLOOD_FLAG_PAINT) != 0u;
    float seed = float((pkd >> 8u) & 0xFFu) * (1.0 / 255.0);
    float dalpha = float((pkd >> 16u) & 0xFFu) * (1.0 / 255.0);
    float wet_boost = float((pkd >> 24u) & 0xFFu) * (1.0 / 255.0);
    float fweight = clamp(v_weight, 0.0, 1.0);
    if (fweight <= 0.003 || dalpha <= 0.003) discard;

    vec4 btex = textureGrad(u_blood_atlas, v_uv_local.xy, uv_dx, uv_dy);
    float thickness = btex.r; float mottle = btex.g; float arrival = btex.b; float ba = btex.a;
    if (ba < 0.008) discard;

    float u_time = u_efx.cam_org.w;
    float age = max(v_normal_age.w, 0.0);
    float prog = v_uv_local.z; float anim_t = v_uv_local.w;
    float fmask = 1.0; float lbead = 0.0; float fbead = 0.0;
#ifndef VK_BLOOD_STAIN_PASS
    float lslope = 0.0;
#endif
    if (style == BLOOD_STYLE_POOL) {
        fmask = smoothstep(prog + 0.04, prog - 0.05, arrival);
        fbead = smoothstep(0.085, 0.0, abs(arrival - prog)) * (1.0 - anim_t) * step(0.15, arrival);
        thickness *= mix(0.55, 1.0, smoothstep(prog + 0.04, prog - 0.22, arrival));
    } else if (style == BLOOD_STYLE_DRIP) {
        fmask = smoothstep(prog + 0.025, prog - 0.028, arrival);
        float td = prog - arrival;
        float mov = 1.0 - smoothstep(0.86, 1.0, anim_t);
        float tofs = (td - 0.024) / 0.028;
        lbead = exp(-tofs * tofs) * step(0.15, arrival) * mov;
#ifndef VK_BLOOD_STAIN_PASS
        lslope = clamp(-tofs, -1.0, 1.0) * lbead;
#endif
    } else {
        fmask = smoothstep(prog + 0.06, prog - 0.05, arrival);
    }

    float rain_w = (is_outdoor && u_efx.efx_params.z >= 3.5) ? clamp(r16_pbr_ext.z, 0.0, 1.0) : 0.0;
    float alpha = clamp(ba * fmask * fweight * dalpha * (1.0 - rain_w * 0.32), 0.0, 1.0);
    if (alpha < 0.008) discard;

    vec4 ntex = textureGrad(u_blood_normal, v_uv_local.xy, uv_dx, uv_dy);
    float dry_rate = mix(0.013, 0.076, ntex.a);
    float dry = clamp(age * dry_rate, 0.0, 1.0) * smoothstep(0.35, 3.0, age) * (1.0 - rain_w * 0.85) * (1.0 - wet_boost * 0.72);
    /* World-space micro-variation breaks up smooth stamped pools into organic floor-crevice absorption */
    float wvar = 0.5 + 0.5 * sin(v_world_pos.x * 0.21 + v_world_pos.y * 0.17 + seed * 6.2831) *
                             cos(v_world_pos.y * 0.27 - v_world_pos.x * 0.13 + v_world_pos.z * 0.19);
    float odepth = clamp(thickness * (0.76 + 0.34 * mottle) * (0.86 + 0.28 * wvar) + wet_boost * 0.22 + fbead * 0.28 + lbead * 0.38, 0.0, 1.0);

    bool is_lin = (present_world.x > 0.5);

    /* Distance + height fog transmittance (attenuates both optical stain & wet specular cleanly into fog) */
    vec3 to_eye = u_efx.cam_org.xyz - v_world_pos;
    float el2 = dot(to_eye, to_eye);
    float fog_t = 1.0;
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    if ((fog_flags & (VK_FOG_GLOBAL | VK_FOG_HEIGHT)) != 0u) {
        float frag_depth = ((fog_flags & VK_FOG_RADIAL) != 0u)
            ? sqrt(el2)
            : (gl_FragCoord.z / max(gl_FragCoord.w, 1e-6));
        if ((fog_flags & VK_FOG_GLOBAL) != 0u && shadow_fog_color_density.a > 1e-6) {
            float fd = shadow_fog_color_density.a * frag_depth;
            fog_t *= exp(-(fd * fd));
        }
        if ((fog_flags & VK_FOG_HEIGHT) != 0u) {
            vec3 hfd = v_world_pos - u_efx.cam_org.xyz;
            float hdist = sqrt(el2);
            float heye = u_efx.cam_org.z - shadow_heightfog_start.w;
            float hpos = v_world_pos.z - shadow_heightfog_start.w;
            float hk = shadow_fog_params.y;
            float hm = clamp(-hk * min(heye, hpos), -80.0, 40.0);
            float hu = hk * abs(hfd.z);
            float hrat = (hu > 1e-3) ? ((1.0 - exp(-hu)) / hu) : (1.0 - hu * (0.5 - hu * (1.0 / 6.0)));
            float hext = 1.0 - exp(-max(hdist * exp(hm) * hrat, 0.0));
            float hfog = (1.0 - exp(-(shadow_fog_params.x * frag_depth))) * hext;
            fog_t *= (1.0 - hfog);
        }
    }

#ifdef VK_BLOOD_STAIN_PASS
    /* Pass 1 (Multiply: DST * SRC): Physically-based Beer-Lambert optical absorption & porous wet darkening.
     * Preserves 100% of underlying floor/wall texture, grout, lightmap shadows, PBR, and RT/PT lighting! */
    vec3 T_out;
    if (is_paint) {
        T_out = vec3(1.0 - alpha);
    } else {
        vec3 sigma = is_green
            ? mix(vec3(1.15, 0.85, 9.5), vec3(1.90, 1.50, 7.5), dry * 0.75)
            : mix(vec3(1.48, 11.4, 13.4), vec3(2.90, 8.4, 10.6), dry * 0.86);
        float opt = (0.30 + 1.24 * odepth) * alpha;
        vec3 T_lin = exp(-sigma * opt);
        /* Porous capillary moisture darkening around the soaked outer perimeter */
        float wet_rim = smoothstep(0.02, 0.28, alpha) * (1.0 - smoothstep(0.32, 0.76, odepth));
        T_lin *= mix(1.0, 0.66, wet_rim * (1.0 - dry * 0.65));
        /* Exact linear-light multiply even inside sRGB framebuffers: DST_srgb * T^(1/2.2) = (DST_lin * T)^(1/2.2) */
        T_out = is_lin ? T_lin : pow(max(T_lin, vec3(0.0)), vec3(1.0 / 2.2));
    }
    o_color = vec4(mix(vec3(1.0), T_out, fog_t), 1.0);
#ifdef VK_FX_BLOOM_MRT
    o_bloom = vec4(1.0);
#endif
#else
    /* Pass 2 (Additive: DST + SRC): Deep bulk hemoglobin scatter + multi-angle wet meniscus specular.
     * Zero uniform milky IBL haze over flat interiors; grounded in per-vertex BSP lightmaps & live lights. */
    vec3 albedo; vec3 acid_em = vec3(0.0);
    if (is_paint) {
        albedo = max(v_baked_light, vec3(0.08));
    } else if (is_green) {
        vec3 fy = mix(vec3(0.85, 0.80, 0.03), vec3(0.55, 0.50, 0.012), smoothstep(0.12, 0.86, odepth));
        albedo = mix(fy, vec3(0.36, 0.31, 0.02), dry * 0.74);
        float bp = 0.82 + 0.18 * sin(u_time * 3.8 + seed * 12.0 + mottle * 9.0);
        acid_em = vec3(0.46, 0.42, 0.012) * smoothstep(0.20, 0.84, odepth) * (1.0 - dry * 0.68) * bp;
        if (is_lin) acid_em = efx_srgb_to_lin(acid_em) * 1.35;
    } else {
        float hs = (seed - 0.5) * 0.018;
        vec3 fr = mix(vec3(0.28 + hs, 0.0052, 0.0036), vec3(0.140 + hs * 0.14, 0.0024, 0.0018), smoothstep(0.14, 0.82, odepth));
        albedo = mix(fr, vec3(0.052, 0.0072, 0.0052), dry * 0.86);
        albedo *= mix(1.0, 0.80 + 0.38 * mottle, 0.18 + 0.48 * dry);
    }
    if (is_lin) albedo = efx_srgb_to_lin(albedo);

    vec3 gn = normalize(v_normal_age.xyz);
    vec3 T = v_tangent_sign.xyz - gn * dot(v_tangent_sign.xyz, gn);
    float tl2 = dot(T, T);
    T = tl2 > 1e-8 ? (T * inversesqrt(tl2)) : normalize(cross(abs(gn.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0), gn));
    vec3 B = cross(gn, T) * (v_tangent_sign.w >= 0.0 ? 1.0 : -1.0);
    float imask = smoothstep(0.12, 0.46, thickness) * smoothstep(0.16, 0.58, alpha);
    vec2 nxy = (ntex.rg * 2.0 - 1.0) * (mix(0.95, 0.30, dry) * imask);
    nxy.y += lslope * 0.56 * smoothstep(0.14, 0.48, alpha);
    if (style == BLOOD_STYLE_POOL) {
        float pw = smoothstep(0.24, 0.76, thickness) * (1.0 - dry * 0.90) * (1.0 - smoothstep(2.5, 11.0, age) * 0.50);
        nxy += vec2(sin(v_world_pos.x * 0.24 + mottle * 6.2831), cos(v_world_pos.y * 0.24 - mottle * 4.7123)) * (0.042 * pw);
    }
    float nl2 = dot(nxy, nxy); if (nl2 > 0.5625) nxy *= inversesqrt(nl2) * 0.75;
    vec3 N = normalize(T * nxy.x + B * nxy.y + gn * sqrt(clamp(1.0 - dot(nxy, nxy), 0.0, 1.0)));

    vec3 V = el2 > 1e-8 ? (to_eye * inversesqrt(el2)) : gn;
    float fres_ndv = max(dot(normalize(mix(gn, N, 0.35)), V), 0.04);
    float tier = u_efx.efx_params.y;
    float wet = clamp((1.0 - dry * 0.90) * (0.44 + 0.56 * ntex.b) + wet_boost * 0.30 + lbead * 0.46 + fbead * 0.36 + rain_w * 0.45, 0.0, 1.0);
    float rough = mix(0.82, 0.045, wet);
    const float F0 = 0.026;

    vec3 room_l = is_paint ? (is_lin ? vec3(0.68) : vec3(0.85))
                           : max(is_lin ? efx_srgb_to_lin(v_baked_light) : v_baked_light, vec3(is_lin ? 0.008 : 0.03));
    float rlum = dot(room_l, vec3(0.299, 0.587, 0.114));
    vec3 kdir = normalize(vec3(0.28, 0.22, 0.93));
    vec3 kdir2 = normalize(vec3(-0.42, -0.35, 0.84));
    vec3 kdir_ov = normalize(vec3(V.x * 0.38, V.y * 0.38, 0.92));
    vec3 diff_l = room_l * (0.82 + 0.18 * clamp(dot(N, kdir) * 0.6 + 0.4, 0.0, 1.0));
    /* Preserve specular along the raised curved meniscus rim while feathering outer capillary stain */
    float smask = smoothstep(0.10, 0.44, alpha) * smoothstep(0.08, 0.36, thickness) * fweight;
    float edge_meniscus = clamp(length(nxy) * 2.9 + lbead * 1.15 + fbead * 0.85, 0.0, 1.0);
    /* Crisp multi-angle meniscus liquid glint (flat interiors stay deep glossy oxblood, never milky pink) */
    float amb_rough = mix(max(rough, 0.13), max(rough, 0.048), edge_meniscus);
    float amb_spec = (wet > 0.04) ? min(bld_spec(N, V, kdir, amb_rough, F0) * 0.85 +
                                        bld_spec(N, V, kdir2, amb_rough, F0) * 0.65 +
                                        bld_spec(N, V, kdir_ov, max(amb_rough, 0.065), F0) * 0.72 * edge_meniscus, 3.20) : 0.0;
    vec3 spec_l = mix(room_l, max(room_l, vec3(is_lin ? 0.045 : 0.14)),
                      smoothstep(is_lin ? 0.015 : 0.06, is_lin ? 0.08 : 0.22, rlum));
    vec3 sacc = spec_l * (amb_spec * wet * mix(0.12, 1.35, edge_meniscus) * ((tier >= 1.5) ? 1.0 : 0.78));
    if (tier >= 0.5 && wet > 0.05 && imask > 0.02) {
        float ff1 = 1.0 - fres_ndv; float ff2 = ff1 * ff1;
        float fres = min(F0 + (1.0 - F0) * (ff2 * ff2 * ff1), mix(0.10, 0.24, edge_meniscus));
        vec3 env = bld_sample_env(v_world_pos, reflect(-V, N), room_l, rough, tier, is_lin);
        /* Dark-contrast environment reflection so bright ceiling lights gleam; never washes flat centers pink */
        vec3 env_c = env * clamp(env * (is_lin ? 2.40 : 1.35), vec3(0.08), vec3(1.8));
        float eb = mix(0.020, 0.24, wet) * mix(0.45, 1.35, edge_meniscus) * ((tier >= 1.5) ? 1.0 : 0.72);
        sacc += env_c * (fres * eb * imask * clamp(rlum * (is_lin ? 3.8 : 1.65), 0.0, 1.0));
    }
    if (u_efx.efx_params.w > 0.5) {
        vec3 dl_d, dl_s;
        bld_accum_dlights(N, V, rough, F0, wet, tier, dl_d, dl_s);
        diff_l += dl_d; sacc += dl_s;
    }

    float red_abs = 1.0 - exp(-(mix(1.48, 2.90, dry * 0.86)) * (0.30 + 1.24 * odepth) * alpha);
    float scatter_w = is_paint ? alpha : (is_green ? (alpha * 0.82) : (red_abs * alpha));
    vec3 wtint = is_paint ? vec3(0.96) : (is_green ? vec3(1.0, 0.97, 0.58) : vec3(1.0, 0.96, 0.95));
    float emask = alpha * smoothstep(0.14, 0.54, alpha);
    vec3 bloom_emit = acid_em * (emask * 0.75) * fog_t;
    vec3 add_rgb = (albedo * diff_l * scatter_w + sacc * wtint * smask + acid_em * emask) * fog_t;

    o_color = vec4(max(add_rgb, vec3(0.0)), 0.0);
#ifdef VK_FX_BLOOM_MRT
    float bg = u_efx.view_flags.z;
    o_bloom = vec4(max(bloom_emit, vec3(0.0)) * bg, 0.0);
#endif
#endif
}
