#version 450

/*
 * REND-22: Vulkan Enhanced FX & Gore FX fragment shader (exact 1:1 parity with OpenGL).
 */

#define VK_SHADOW_MAX_PAGES 64
#define VK_SHADOW_MAX_DLIGHTS 64
#define VK_SHADOW_RESOLUTION_POOL_COUNT 7
#define VK_FOG_GLOBAL 1u
#define VK_FOG_HEIGHT 2u
#define VK_FOG_RADIAL 8u

#define FX_MODE_BILLBOARD        0u
#define FX_MODE_VELOCITY_STRETCH 1u
#define FX_MODE_SURFACE_RING     2u
#define FX_MODE_RIBBON_SEGMENT   3u
#define FX_MODE_AXIS_CARD        4u
#define FX_FLAG_LIT              (1u << 0u)
#define FX_FLAG_FIRE_RAMP        (1u << 1u)
#define FX_FLAG_DISSOLVE         (1u << 2u)
#define FX_FLAG_SOFT_DEPTH       (1u << 3u)
#define FX_FLAG_PROCEDURAL_SPARK (1u << 4u)
#define FX_FLAG_PROCEDURAL_RING  (1u << 5u)
#define FX_FLAG_RIBBON_SCROLL    (1u << 6u)
#define FX_FLAG_DARK_VOID        (1u << 8u)
#define FX_FLAG_FLIPBOOK         (1u << 9u)
#define FX_FLAG_PROCEDURAL_BEAM  (1u << 10u)
#define FX_FLAG_PLASMA_ORB       (1u << 11u)
#define FX_FLAG_VIEW_MODEL       (1u << 12u)
#define FX_FLAG_WET_BLOOD        (1u << 13u)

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

layout(set = 0, binding = 0) uniform sampler2D u_fx_atlas;
layout(set = 0, binding = 1) uniform sampler2D u_fx_normal;
layout(set = 0, binding = 2) uniform sampler2D u_gore_atlas;
layout(set = 0, binding = 3) uniform sampler2D u_gore_normal;
layout(set = 0, binding = 7) uniform sampler2D u_scene_depth;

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
layout(set = 1, binding = 8) uniform sampler3D vol_froxel_sampler;

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in float v_eye_depth;
layout(location = 2) in vec4 v_uv_params;
layout(location = 3) in vec4 v_base_color;
layout(location = 4) in vec4 v_emissive;
layout(location = 5) in vec4 v_roll_ribbon;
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

float efx_lin_depth(float zn, float zf, float d) {
    return (2.0 * zn * zf) / max(zf + zn - (d * 2.0 - 1.0) * (zf - zn), 1e-4);
}

vec2 efx_tile_uv(uint ti, vec2 luv) {
    uint col = ti & 7u; uint row = (ti >> 3u) & 7u;
    vec2 ins = mix(vec2(0.005), vec2(0.995), luv);
    return (vec2(float(col), float(row)) + ins) * 0.125;
}

vec2 efx_gore_uv(uint ti, vec2 luv) {
    uint col = ti & 3u; uint row = (ti >> 2u) & 3u;
    vec2 ins = mix(vec2(0.004), vec2(0.996), luv);
    return (vec2(float(col), float(row)) + ins) * 0.25;
}

vec3 efx_blackbody(float temp) {
    float t = clamp(temp, 0.0, 1.0);
    vec3 c0 = vec3(0.06, 0.02, 0.01);
    vec3 c1 = vec3(1.05, 0.12, 0.01);
    vec3 c2 = vec3(1.88, 0.46, 0.04);
    vec3 c3 = vec3(2.55, 1.26, 0.26);
    vec3 c4 = vec3(3.15, 2.68, 1.92);
    if (t < 0.25) return mix(c0, c1, t * 4.0);
    if (t < 0.55) return mix(c1, c2, (t - 0.25) / 0.30);
    if (t < 0.85) return mix(c2, c3, (t - 0.55) / 0.30);
    return mix(c3, c4, (t - 0.85) / 0.15);
}

vec4 efx_sample_gi(vec3 wp) {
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

float efx_shadow_compare_pl(int pool, float layer, vec2 uv, float depth) {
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

float efx_shadow_page_fast(float page_value, vec3 wp, vec3 N, out float covered) {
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
    float res = efx_shadow_compare_pl(pool, layer, uv, ref_z);
    if (dyn_layer >= 0 && res > 0.001) {
        res = min(res, efx_shadow_compare_pl(pool, float(dyn_layer), uv, ref_z));
    }
    return mix(1.0, clamp(res, 0.0, 1.0), clamp(shadow_global.y, 0.0, 1.0));
}

float efx_shadow_point_page(shadow_dlight_t dl, vec3 ltf) {
    vec3 a = abs(ltf);
    int face;
    if (a.x >= a.y && a.x >= a.z) face = (ltf.x >= 0.0) ? 0 : 1;
    else if (a.y >= a.z)          face = (ltf.y >= 0.0) ? 2 : 3;
    else                          face = (ltf.z >= 0.0) ? 4 : 5;
    return (face < 4) ? dl.shadow_pages0[face] : dl.shadow_pages1[face - 4];
}

float efx_shadow_light_fast(shadow_dlight_t dl, vec3 wp, vec3 N) {
    float kind = dl.shadow_pages1.z;
    if (kind < 0.5) return 1.0;
    float page = (kind < 1.5) ? efx_shadow_point_page(dl, wp - dl.position_radius.xyz) : dl.shadow_pages0.x;
    float cov = 0.0;
    return efx_shadow_page_fast(page, wp, N, cov);
}

float efx_shadow_sun_fast(vec3 wp, vec3 N) {
    if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;
    int first_page = int(shadow_sun.x + 0.5);
    int page_count = int(shadow_sun.y + 0.5);
    for (int i = 0; i < 4; i++) {
        if (i >= page_count) break;
        float cov = 0.0;
        float v = efx_shadow_page_fast(float(first_page + i), wp, N, cov);
        if (cov > 0.0) return mix(1.0, v, smoothstep(0.0, 0.08, cov));
    }
    return 1.0;
}

void efx_eval_dlight_single(shadow_dlight_t dl, vec3 N, vec3 V, vec3 cam_fwd,
                            float tier, bool wet, float thickness, float sss_mask,
                            float spec_pow, float spec_gain, bool use_shad,
                            inout vec3 diff_acc, inout vec3 spec_acc) {
    vec3 to_l = dl.position_radius.xyz - v_world_pos;
    float r = max(dl.position_radius.w, 1.0);
    float d2 = dot(to_l, to_l);
    if (d2 >= r * r) return;
    float inv_d = inversesqrt(max(d2, 1.0));
    float atten = clamp(1.0 - (d2 * inv_d) / r, 0.0, 1.0);
    atten *= atten;
    if (atten <= 0.001) return;
    vec3 L = to_l * inv_d;
    float spot = 1.0;
    if (dl.cone.w != 0.0) {
        float mag = -dot(L, dl.cone.xyz);
        float cc = clamp(dl.cone.w, -1.0, 0.9999);
        spot = clamp((mag - cc) / max(1.0 - cc, 1e-4), 0.0, 1.0);
        if (spot <= 0.0) return;
    }
    float vis = use_shad ? efx_shadow_light_fast(dl, v_world_pos, N) : 1.0;
    vec3 lcol = max(dl.color_intensity.rgb, vec3(0.0)) * (max(dl.color_intensity.a, 0.0) * atten * spot * vis);
    if (wet) {
        float wrap = (tier >= 0.5) ? clamp(dot(N, L) * 0.58 + 0.42, 0.0, 1.0) : 0.72;
        float bscat = (tier >= 1.5) ? (pow(clamp(dot(-V, L), 0.0, 1.0), 2.2) * sss_mask * 0.90) : (sss_mask * 0.22);
        diff_acc += lcol * ((wrap * 1.35 + bscat) * 1.15);
        if (tier >= 0.5) {
            vec3 H = normalize(V + L);
            spec_acc += lcol * (pow(clamp(dot(N, H), 0.0, 1.0), spec_pow) * spec_gain * 1.45);
        }
    } else {
        float wrap = (tier >= 0.5) ? clamp(dot(N, L) * 0.55 + 0.45, 0.0, 1.0) : 0.75;
        float rim = (tier >= 1.5) ? (clamp(dot(-cam_fwd, L) * 0.5 + 0.5, 0.0, 1.0) * (1.0 - thickness) * 0.45) : 0.0;
        diff_acc += lcol * ((wrap + rim) * 1.45);
    }
}

void efx_accum_dlights(vec3 N, vec3 V, vec3 cam_fwd, float tier, bool wet, bool allow_shad,
                       float thickness, float sss_mask, float spec_pow, float spec_gain,
                       out vec3 diff_acc, out vec3 spec_acc) {
    diff_acc = vec3(0.0); spec_acc = vec3(0.0);
    bool use_shad = allow_shad && (tier >= 2.5);
    if (use_shad && shadow_sun.y > 0.5 && r11_sun_color.a > 0.001) {
        vec3 sdir = normalize(-r11_sun_dir.xyz);
        float svis = efx_shadow_sun_fast(v_world_pos, N);
        float swrap = clamp(dot(N, sdir) * 0.55 + 0.45, 0.0, 1.0);
        diff_acc += r11_sun_color.rgb * (r11_sun_color.a * swrap * svis * 0.55);
    }
    if (use_shad && r11_lighting.y > 0.5) {
        vec4 gi = efx_sample_gi(v_world_pos);
        diff_acc += gi.rgb * (max(r11_lighting.z, 0.0) * 0.40);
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
                    efx_eval_dlight_single(light_table.lights[idx], N, V, cam_fwd, tier, wet,
                                           thickness, sss_mask, spec_pow, spec_gain, use_shad, diff_acc, spec_acc);
                }
            }
        }
    } else {
        int nl = min(int(nlights), 16);
        for (int i = 0; i < 16; i++) {
            if (i >= nl) break;
            efx_eval_dlight_single(shadow_dlights[i], N, V, cam_fwd, tier, wet,
                                   thickness, sss_mask, spec_pow, spec_gain, use_shad, diff_acc, spec_acc);
        }
    }
}

void main() {
    uint pkd = v_packed_meta;
    uint mode = pkd & 0xFu;
    uint tile0 = (pkd >> 4u) & 0xFFu;
    uint tile1 = (pkd >> 12u) & 0x3Fu;
    uint flags = ((pkd >> 20u) & 0xFFFu) | (((pkd >> 18u) & 0x3u) << 12u);
    vec2 luv = v_uv_params.xy;
    /* Evaluate screen-space UV derivatives in uniform control flow BEFORE any
     * discard or non-uniform branch so 2x2 quad helper lanes never corrupt LOD
     * selection (eliminating dotted quad-border bleed on smoke/fire/bones). */
    vec2 luv_dx = dFdx(luv);
    vec2 luv_dy = dFdy(luv);
    vec2 rib_dx = dFdx(vec2(v_roll_ribbon.z, luv.y));
    vec2 rib_dy = dFdy(vec2(v_roll_ribbon.z, luv.y));
    if ((flags & FX_FLAG_PROCEDURAL_RING) != 0u) {
        vec2 qp = luv * 2.0 - 1.0;
        if (dot(qp, qp) >= 1.0) discard;
    } else if ((flags & FX_FLAG_PROCEDURAL_BEAM) != 0u) {
        float qy = luv.y * 2.0 - 1.0;
        if (qy * qy >= 1.0) discard;
    }
    float age = clamp(v_uv_params.w, 0.0, 1.0);
    float u_time = u_efx.cam_org.w;
    bool is_lin = (present_world.x > 0.5);
    float z_near = max(u_efx.efx_screen.z, 0.5);
    float z_far = max(u_efx.efx_screen.w, z_near + 16.0);

    float soft_fade = 1.0;
    if (u_efx.view_flags.x > 0.5 && u_efx.view_flags.w < 0.5) {
        vec2 suv = clamp(gl_FragCoord.xy * u_efx.efx_screen.xy, vec2(0.0005), vec2(0.9995));
        float dev_d = texture(u_scene_depth, suv).r;
        float scene_d;
        if ((flags & FX_FLAG_VIEW_MODEL) != 0u) {
            if (dev_d <= 0.2505) {
                float gd = clamp(dev_d / 0.25, 0.0, 1.0);
                scene_d = efx_lin_depth(z_near, z_far, gd);
            } else { scene_d = z_far; }
        } else {
            scene_d = (dev_d <= 0.2505) ? (z_near * 0.5) : efx_lin_depth(z_near, z_far, dev_d);
        }
        float sbias = 0.0;
        if (mode == FX_MODE_BILLBOARD && v_roll_ribbon.w > 0.0) {
            vec2 q = luv * 2.0 - 1.0;
            sbias = min(v_roll_ribbon.w * 0.5, 14.0) * sqrt(max(0.0, 1.0 - min(dot(q, q), 1.0)));
        } else if ((flags & FX_FLAG_VIEW_MODEL) != 0u || mode == FX_MODE_AXIS_CARD) {
            sbias = 2.5;
        } else if (mode == FX_MODE_SURFACE_RING && v_roll_ribbon.w > 0.0) {
            sbias = v_roll_ribbon.w;
        }
        float ddiff = scene_d - (v_eye_depth - sbias);
        if (ddiff <= 0.0) discard;
        if ((flags & FX_FLAG_SOFT_DEPTH) != 0u && v_uv_params.z > 0.0 && u_efx.efx_params.x > 1e-4) {
            soft_fade = clamp((ddiff * v_uv_params.z) / u_efx.efx_params.x, 0.0, 1.0);
            soft_fade = soft_fade * soft_fade * (3.0 - 2.0 * soft_fade);
        }
    }

    vec3 base_rgb = v_base_color.rgb;
    vec3 emis_rgb = v_emissive.rgb;
    vec4 out_col = vec4(0.0);
    vec3 bloom_emit = vec3(0.0);

    if ((flags & FX_FLAG_PROCEDURAL_SPARK) != 0u) {
        vec2 p = luv * 2.0 - 1.0;
        float cd2 = p.x * p.x * 1.1025 + p.y * p.y * 2.1025;
        float streak = exp(-cd2 * 5.2);
        vec2 hp = vec2(p.x - 0.35, p.y * 1.8);
        float hhead = exp(-dot(hp, hp) * 12.0);
        float shp = clamp(streak + hhead * 0.9, 0.0, 1.0);
        if (shp < 0.01) discard;
        float a = clamp(v_base_color.a * shp * soft_fade, 0.0, 1.0);
        vec3 em = emis_rgb * ((shp + hhead * 0.65) * soft_fade);
        out_col = vec4(em + base_rgb * a, a * 0.35);
        bloom_emit = em * 0.65;
    } else if ((flags & FX_FLAG_PROCEDURAL_RING) != 0u) {
        vec2 p = luv * 2.0 - 1.0;
        float r = length(p);
        float rc = mix(0.54, 0.84, sqrt(age));
        float th = mix(0.22, 0.085, age);
        float d1 = (r - rc) / max(th, 0.02);
        float ring = exp(-d1 * d1 * 3.8);
        float d2 = (r - rc * 0.68) / max(th * 0.85, 0.02);
        float ring2 = exp(-d2 * d2 * 5.2) * 0.34 * (1.0 - age);
        float ig = clamp(1.0 - r, 0.0, 1.0) * 0.16 * (1.0 - age);
        float ang = atan(p.y, p.x);
        float rip = 0.86 + 0.14 * sin(ang * 7.0 + u_time * 10.0);
        float shp = clamp(((ring + ring2) * rip + ig) * (1.0 - r * r), 0.0, 1.0);
        if (shp < 0.005) discard;
        float a = clamp(v_base_color.a * shp * soft_fade, 0.0, 1.0);
        vec3 em = emis_rgb * (shp * soft_fade);
        out_col = vec4(em + base_rgb * a, a * 0.5);
        bloom_emit = em * 0.55;
    } else if ((flags & FX_FLAG_PROCEDURAL_BEAM) != 0u) {
        float y = luv.y * 2.0 - 1.0; float y2 = y * y;
        float halo = exp(-y2 * 4.0) * clamp(1.0 - y2, 0.0, 1.0);
        float core = exp(-y2 * 30.0);
        float rip = 0.90 + 0.10 * sin(v_roll_ribbon.z * 18.85 - u_time * 30.0);
        float shp = clamp(halo * rip + core, 0.0, 1.0);
        if (shp < 0.004) discard;
        float lum = dot(emis_rgb, vec3(0.3333));
        vec3 crgb = mix(emis_rgb, vec3(lum * 1.25), 0.8);
        float a = clamp(v_base_color.a * halo * soft_fade, 0.0, 1.0);
        vec3 em = (emis_rgb * halo * rip + crgb * core) * soft_fade;
        out_col = vec4(em + base_rgb * a, a);
        bloom_emit = em * 0.72;
    } else {
        bool is_wet = (flags & FX_FLAG_WET_BLOOD) != 0u;
        vec2 tscale = is_wet ? vec2(0.25) : vec2(0.125);
        vec2 suv = luv;
        if (mode == FX_MODE_RIBBON_SEGMENT) {
            float spd = is_wet ? 3.2 : 2.4;
            float scr = ((flags & FX_FLAG_RIBBON_SCROLL) != 0u) ? (u_time * spd) : 0.0;
            float ru = v_roll_ribbon.z - scr;
            suv.x = fract(ru);
        }
        vec2 duvx = ((mode == FX_MODE_RIBBON_SEGMENT) ? rib_dx : luv_dx) * tscale;
        vec2 duvy = ((mode == FX_MODE_RIBBON_SEGMENT) ? rib_dy : luv_dy) * tscale;
        bool do_flip = ((flags & FX_FLAG_FLIPBOOK) != 0u && tile1 != tile0);
        float fb = do_flip ? clamp(v_emissive.a, 0.0, 1.0) : 0.0;
        vec2 u0 = is_wet ? efx_gore_uv(tile0, suv) : efx_tile_uv(tile0, suv);
        vec2 u1 = do_flip ? (is_wet ? efx_gore_uv(tile1, suv) : efx_tile_uv(tile1, suv)) : u0;
        vec4 acol = is_wet ? textureGrad(u_gore_atlas, u0, duvx, duvy)
                           : textureGrad(u_fx_atlas, u0, duvx, duvy);
        if (do_flip) {
            vec4 acol1 = is_wet ? textureGrad(u_gore_atlas, u1, duvx, duvy)
                                : textureGrad(u_fx_atlas, u1, duvx, duvy);
            acol = mix(acol, acol1, fb);
        }
        if (mode == FX_MODE_RIBBON_SEGMENT) {
            float edge = 1.0 - abs(luv.y * 2.0 - 1.0);
            acol.a *= smoothstep(0.0, is_wet ? 0.06 : 0.14, edge);
            if ((flags & FX_FLAG_RIBBON_SCROLL) != 0u && !is_wet)
                acol.rgb *= 0.90 + 0.15 * sin(v_roll_ribbon.z * 9.0 - u_time * 18.0);
        } else {
            float qedge = min(min(luv.x, 1.0 - luv.x), min(luv.y, 1.0 - luv.y));
            acol.a *= smoothstep(0.0, 0.02, qedge);
        }
        if (acol.a * soft_fade < 0.004) discard;
        bool need_nrm = is_wet ||
            ((flags & (FX_FLAG_DISSOLVE | FX_FLAG_LIT | FX_FLAG_DARK_VOID |
                       FX_FLAG_FIRE_RAMP | FX_FLAG_PLASMA_ORB)) != 0u);
        vec4 anrm = vec4(0.5, 0.5, 0.5, 1.0);
        if (need_nrm) {
            anrm = is_wet ? textureGrad(u_gore_normal, u0, duvx, duvy)
                          : textureGrad(u_fx_normal, u0, duvx, duvy);
            if (do_flip) {
                vec4 anrm1 = is_wet ? textureGrad(u_gore_normal, u1, duvx, duvy)
                                    : textureGrad(u_fx_normal, u1, duvx, duvy);
                anrm = mix(anrm, anrm1, fb);
            }
        }
        float dm = 1.0;
        if ((flags & FX_FLAG_DISSOLVE) != 0u) {
            bool fball = (flags & FX_FLAG_FIRE_RAMP) != 0u;
            bool wmist = is_wet && tile0 <= 3u;
            if (wmist) {
                /* Silky wide-feather vapor dissipation: thins softly without shredding into confetti flakes */
                float erode = age * 0.72;
                float rdis = smoothstep(erode - 0.15, erode + 0.55, anrm.a);
                dm = mix(1.0, rdis, smoothstep(0.10, 0.65, age)) * (1.0 - age * 0.35);
            } else {
                bool wbead = is_wet && tile0 >= 4u;
                float erode = fball ? (age * age * age * 0.75) : (wbead ? (age * age * 0.88) : (age * age * 0.85));
                float sband = wbead ? 0.16 : 0.28;
                float rdis = smoothstep(erode, erode + sband, anrm.a * acol.a);
                float onset = fball ? smoothstep(0.35, 0.75, age) : smoothstep(0.14, 0.48, age);
                dm = mix(1.0, rdis, onset);
            }
        }
        float sa = acol.a * dm * soft_fade;
        if (sa < 0.004) discard;
        float thickness = anrm.b;
        float tier = u_efx.efx_params.y;
        vec3 cam_fwd = normalize(u_efx.cam_fwd.xyz);
        vec3 wn = -cam_fwd;
        if (is_wet || ((flags & FX_FLAG_LIT) != 0u && u_efx.efx_params.w > 0.5)) {
            vec3 cam_right = normalize(u_efx.cam_right.xyz);
            vec3 cam_up = normalize(u_efx.cam_up.xyz);
            vec2 nxy = anrm.xy * 2.0 - 1.0;
            vec2 rn = vec2(nxy.x * v_roll_ribbon.x - nxy.y * v_roll_ribbon.y,
                           nxy.x * v_roll_ribbon.y + nxy.y * v_roll_ribbon.x);
            float nz = sqrt(clamp(1.0 - dot(rn, rn), 0.0, 1.0));
            wn = normalize(cam_right * rn.x + cam_up * rn.y - cam_fwd * nz);
        }
        if (is_wet) {
            bool is_mist = tile0 <= 3u;
            bool is_chunk = (tile0 >= 10u && tile0 <= 14u);
            bool is_bone = (tile0 >= 13u && tile0 <= 14u);
            vec3 to_eye = u_efx.cam_org.xyz - v_world_pos;
            float el2 = dot(to_eye, to_eye);
            vec3 V = el2 > 1e-8 ? (to_eye * inversesqrt(el2)) : (-cam_fwd);
            float ndv = max(dot(wn, V), 0.001);
            vec3 al_tex = is_lin ? efx_srgb_to_lin(acol.rgb) : acol.rgb;
            vec3 alb = base_rgb * al_tex;
            if (!is_chunk) alb *= mix(is_mist ? 0.96 : 1.08, is_mist ? 0.48 : 0.42, smoothstep(0.14, 0.90, thickness));
            else if (!is_bone) alb *= mix(0.92, 0.58, thickness);
            vec3 kdir = normalize(vec3(0.26, 0.20, 0.94));
            vec3 kdir2 = normalize(vec3(-0.38, -0.32, 0.87));
            float kwrap = is_mist ? (0.72 + 0.28 * clamp(dot(wn, kdir) * 0.5 + 0.5, 0.0, 1.0))
                                  : (0.64 + 0.36 * clamp(dot(wn, kdir) * 0.6 + 0.4, 0.0, 1.0));
            vec3 dacc = alb * kwrap;
            float sss_m = is_mist ? (1.0 - thickness * 0.55) : (is_bone ? 0.05 : (is_chunk ? 0.12 : (1.0 - thickness * 0.72)));
            float spow = is_mist ? 16.0 : (is_chunk ? (is_bone ? 34.0 : 58.0) : 112.0);
            /* Aerosol blood mist has zero glossy plastic specular; droplets/ribbons/chunks get crisp wet sheen */
            float sgain = is_mist ? 0.0 : (is_bone ? 0.16 : (is_chunk ? 0.32 : 0.72));
            float kspec = (sgain > 0.001) ? ((pow(clamp(dot(wn, normalize(V + kdir)), 0.0, 1.0), spow) * 0.85 +
                                              pow(clamp(dot(wn, normalize(V + kdir2)), 0.0, 1.0), spow) * 0.55) * sgain) : 0.0;
            float fres = is_mist ? 0.0 : pow(clamp(1.0 - ndv, 0.0, 1.0), 4.4);
            float lum_floor = is_lin ? 0.035 : 0.12;
            float peak_c = max(base_rgb.r, max(base_rgb.g, base_rgb.b));
            float rlum = clamp(max(peak_c, lum_floor), lum_floor, is_lin ? 0.42 : 0.72);
            vec3 stin = is_bone ? vec3(1.0, 0.96, 0.92) : vec3(1.0, 0.88, 0.86);
            vec3 sacc = is_mist ? vec3(0.0)
                                : (stin * (rlum * (kspec * 0.48 + fres * (is_chunk ? 0.045 : 0.10))));
            if ((flags & FX_FLAG_LIT) != 0u && u_efx.efx_params.w > 0.5) {
                vec3 dl_d, dl_s;
                efx_accum_dlights(wn, V, cam_fwd, tier, true, !is_mist, thickness, sss_m, spow, sgain, dl_d, dl_s);
                vec3 dl_dc = dl_d / (vec3(1.0) + max(dl_d, vec3(0.0)) * 0.42);
                vec3 dl_sc = dl_s / (vec3(1.0) + max(dl_s, vec3(0.0)) * 0.45);
                dacc += alb * dl_dc;
                if (!is_mist) sacc += dl_sc * stin * (is_chunk ? 0.30 : 0.58);
            }
            float a = clamp(v_base_color.a * sa, 0.0, 1.0);
            float smask = smoothstep(0.08, 0.40, a) * soft_fade;
            vec3 em = emis_rgb * al_tex * sa;
            out_col = vec4(dacc * a + sacc * smask + em, a);
            bloom_emit = em * 0.45;
        } else {
            vec3 lit_col = base_rgb;
            if ((flags & FX_FLAG_LIT) != 0u && u_efx.efx_params.w > 0.5) {
                float hemi = 0.78 + 0.22 * (wn.z * 0.5 + 0.5);
                vec3 acc = base_rgb * hemi;
                vec3 dl_d, dl_s;
                efx_accum_dlights(wn, -cam_fwd, cam_fwd, tier, false, true, thickness, 0.0, 16.0, 0.0, dl_d, dl_s);
                acc += base_rgb * dl_d;
                lit_col = acc;
            }
            if ((flags & FX_FLAG_DARK_VOID) != 0u) {
                float a = clamp(v_base_color.a * sa, 0.0, 1.0);
                float rg = clamp((1.0 - thickness) * sa, 0.0, 1.0) * (1.0 - age);
                vec3 em = emis_rgb * (rg * 0.45);
                out_col = vec4(vec3(0.02, 0.01, 0.04) * a + em, a);
                bloom_emit = em * 0.55;
            } else if ((flags & FX_FLAG_FIRE_RAMP) != 0u) {
                float heat = acol.r; float soot = acol.g; float embers = acol.b;
                float cool = clamp(1.36 - age * 1.22, 0.0, 1.0);
                float temp = clamp(heat * cool, 0.0, 1.0);
                float fmask = smoothstep(0.06, 0.46, temp) * sa;
                vec3 frgb = efx_blackbody(temp) * emis_rgb * (fmask * 1.48);
                vec3 ergb = vec3(2.65, 1.20, 0.32) * emis_rgb * (embers * clamp(1.0 - age * 0.68, 0.0, 1.0) * sa);
                float sbody = smoothstep(0.05, 0.52, soot);
                float sramp = mix(0.85, 1.55, smoothstep(0.08, 0.42, age));
                float sa_s = clamp(sbody * sa * v_base_color.a * sramp, 0.0, 1.0);
                float iscat = (tier >= 0.5) ? (clamp(heat * 1.05 + (1.0 - thickness) * 0.38, 0.0, 1.0) *
                              clamp(1.05 - age * 0.96, 0.0, 1.0) * ((tier >= 1.5) ? 0.72 : 0.40)) : 0.0;
                vec3 wback = vec3(1.45, 0.28, 0.04) * emis_rgb * (iscat * sa_s);
                out_col = vec4(lit_col * sa_s + wback + frgb + ergb, sa_s);
                bloom_emit = (frgb + ergb) * 0.52;
            } else if ((flags & FX_FLAG_PLASMA_ORB) != 0u) {
                float energy = acol.r; float body = acol.g; float elec = acol.b;
                vec2 pn = anrm.xy * 2.0 - 1.0;
                float pnz = sqrt(clamp(1.0 - dot(pn, pn), 0.0, 1.0));
                float fres = pow(clamp(1.0 - pnz, 0.0, 1.0), 2.4);
                float ba = clamp(smoothstep(0.06, 0.65, body) * sa * v_base_color.a, 0.0, 1.0);
                vec3 brgb = lit_col * ((0.42 + 0.58 * pnz) * ba);
                float fis = smoothstep(0.14, 0.88, energy);
                float hc = energy * energy * energy;
                float pulse = 0.90 + 0.20 * age;
                float elum = max(dot(emis_rgb, vec3(0.299, 0.587, 0.114)), 0.25);
                vec3 dtint = emis_rgb * 0.85;
                vec3 hwhite = mix(emis_rgb, vec3(elum * 1.45), 0.55);
                vec3 prgb = (dtint * fis * (0.48 + 0.52 * thickness) + hwhite * hc * 0.65 +
                             emis_rgb * fres * (0.40 + 0.60 * body) * 0.42) * (sa * pulse);
                float emask = smoothstep(0.12, 0.86, elec);
                float ecore = smoothstep(0.58, 0.96, elec);
                vec3 ewhite = mix(emis_rgb, vec3(elum * 1.75), 0.72);
                vec3 ergb = (emis_rgb * (emask * 0.65) + ewhite * (ecore * 0.85)) * sa;
                out_col = vec4(brgb + prgb + ergb, ba);
                bloom_emit = (prgb + ergb) * 0.65;
            } else {
                vec3 al_tex = is_lin ? efx_srgb_to_lin(acol.rgb) : acol.rgb;
                float a = clamp(v_base_color.a * sa, 0.0, 1.0);
                vec3 em = emis_rgb * al_tex * sa;
                out_col = vec4(lit_col * al_tex * a + em, a);
                bloom_emit = em * 0.55;
            }
        }
    }

    /* Distance fog + Height fog + REND-12 3D Volumetric Froxels (premultiplied-safe) */
    if ((flags & FX_FLAG_VIEW_MODEL) == 0u) {
        uint fog_flags = uint(shadow_fog_params.w + 0.5);
        if ((fog_flags & (VK_FOG_GLOBAL | VK_FOG_HEIGHT)) != 0u) {
            float frag_depth = ((fog_flags & VK_FOG_RADIAL) != 0u)
                ? length(v_world_pos - u_efx.cam_org.xyz)
                : (gl_FragCoord.z / max(gl_FragCoord.w, 1e-6));
            if ((fog_flags & VK_FOG_GLOBAL) != 0u && shadow_fog_color_density.a > 1e-6) {
                float fd = shadow_fog_color_density.a * frag_depth;
                float ft = exp(-(fd * fd));
                out_col.rgb = out_col.rgb * ft + shadow_fog_color_density.rgb * ((1.0 - ft) * out_col.a);
                bloom_emit *= ft;
            }
            if ((fog_flags & VK_FOG_HEIGHT) != 0u) {
                vec3 hfd = v_world_pos - u_efx.cam_org.xyz;
                float hdist = length(hfd);
                float heye = u_efx.cam_org.z - shadow_heightfog_start.w;
                float hpos = v_world_pos.z - shadow_heightfog_start.w;
                float hk = shadow_fog_params.y;
                float hm = clamp(-hk * min(heye, hpos), -80.0, 40.0);
                float hu = hk * abs(hfd.z);
                float hrat = (hu > 1e-3) ? ((1.0 - exp(-hu)) / hu) : (1.0 - hu * (0.5 - hu * (1.0 / 6.0)));
                float hext = 1.0 - exp(-max(hdist * exp(hm) * hrat, 0.0));
                float hspan = shadow_heightfog_end.w - shadow_heightfog_start.w;
                float hfrac = (abs(hspan) > 1e-4) ? clamp(hpos / hspan, 0.0, 1.0) : 0.0;
                vec3 hcol = mix(shadow_heightfog_start.rgb, shadow_heightfog_end.rgb, hfrac) * hext;
                if ((fog_flags & 32u) != 0u) hcol = efx_srgb_to_lin(hcol);
                float hfog = (1.0 - exp(-(shadow_fog_params.x * frag_depth))) * hext;
                out_col.rgb = out_col.rgb * (1.0 - hfog) + hcol * (hfog * out_col.a);
                bloom_emit *= (1.0 - hfog);
            }
        }
        if (u_efx.view_flags.y > 0.5 && r12_vol.x > 1.5 && r12_vol.y < 0.5) {
            vec2 vuv = clamp(gl_FragCoord.xy * u_efx.efx_screen.xy, vec2(0.001), vec2(0.999));
            float v_slice = clamp(log2(max(v_eye_depth, r12_vol.z)) * r12_vol2.x + r12_vol2.y, 0.0, 1.0);
            vec4 vol = texture(vol_froxel_sampler, vec3(vuv, v_slice));
            float vt = clamp(vol.a, 0.0, 1.0);
            vec3 s_vol = max(vol.rgb, vec3(0.0));
            if (r12_vol2.w < 0.0 && r12_vol2.z > 1e-6 && v_eye_depth > r12_vol.w) {
                float extra_t = exp(-r12_vol2.z * (v_eye_depth - r12_vol.w));
                s_vol += vt * (1.0 - extra_t) * shadow_fog_color_density.rgb;
                vt *= extra_t;
            }
            out_col.rgb = out_col.rgb * vt + s_vol * out_col.a;
            bloom_emit *= vt;
        }
    }

    o_color = out_col;
#ifdef VK_FX_BLOOM_MRT
    float bg = u_efx.view_flags.z;
    o_bloom = vec4(max(bloom_emit, vec3(0.0)) * bg, out_col.a * bg);
#endif
}
