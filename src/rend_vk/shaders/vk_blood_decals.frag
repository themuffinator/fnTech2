#version 450

/*
 * REND-22: Vulkan PBR Wet-Blood Surface Decals fragment shader (exact 1:1 parity with OpenGL).
 */

#define VK_SHADOW_MAX_PAGES 64
#define VK_SHADOW_MAX_DLIGHTS 64
#define VK_SHADOW_RESOLUTION_POOL_COUNT 7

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
layout(std430, set = 1, binding = 4) readonly buffer LightClusters {
    uvec4 masks[];
} light_clusters;
layout(std430, set = 1, binding = 5) readonly buffer LightTable {
    shadow_dlight_t lights[];
} light_table;
layout(std430, set = 1, binding = 7) readonly buffer GiGrid {
    vec4 cells[];
} gi_grid;
layout(set = 1, binding = 8) uniform sampler3D vol_froxel_sampler;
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
    float F = F0 + (1.0 - F0) * pow(1.0 - vdh, 5.0);
    float k = (rough + 1.0); k = (k * k) * 0.125;
    float Gv = ndv / (ndv * (1.0 - k) + k);
    float Gl = ndl / (ndl * (1.0 - k) + k);
    return min((D * F * Gv * Gl) / max(4.0 * ndv * ndl, 0.001) * ndl, 6.0);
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

vec3 bld_sample_env(vec3 wp, vec3 R, vec3 room_l, float rough, float tier) {
    float up = clamp(R.z * 0.5 + 0.5, 0.0, 1.0);
    vec3 grad = mix(room_l * 0.32, room_l * 0.95 + vec3(0.08), pow(up, 0.7));
    if (tier < 1.5) return grad;
    int cnt = int(pbr_probes.header.x + 0.5);
    vec3 psum = vec3(0.0); float wsum = 0.0;
    for (int i = 0; i < 32; ++i) {
        if (i >= cnt) break;
        vec3 c = pbr_probes.probes[i].center_radius.xyz;
        float rad = max(pbr_probes.probes[i].center_radius.w, 16.0);
        float d = length(wp - c);
        if (d >= rad * 1.6) continue;
        float w = clamp(1.0 - d / (rad * 1.6), 0.0, 1.0); w *= w;
        vec3 sq = R * R;
        vec3 col = sq.x * (R.x >= 0.0 ? pbr_probes.probes[i].faces[0].rgb : pbr_probes.probes[i].faces[1].rgb)
                 + sq.y * (R.y >= 0.0 ? pbr_probes.probes[i].faces[2].rgb : pbr_probes.probes[i].faces[3].rgb)
                 + sq.z * (R.z >= 0.0 ? pbr_probes.probes[i].faces[4].rgb : pbr_probes.probes[i].faces[5].rgb);
        psum += col * w; wsum += w;
    }
    vec3 d = normalize(R);
    vec2 iuv = vec2(atan(d.y, d.x) * (0.5 / 3.14159265) + 0.5, acos(clamp(d.z, -1.0, 1.0)) / 3.14159265);
    vec3 sky = textureLod(pbr_ibl_env, iuv, clamp(rough, 0.0, 1.0) * 4.0).rgb;
    vec3 env = (wsum > 1e-4) ? mix(sky, psum / wsum, clamp(wsum, 0.0, 1.0)) : sky;
    float rlum = clamp(max(room_l.r, max(room_l.g, room_l.b)) * 1.15, 0.0, 1.0);
    return mix(grad, env * (0.35 + 0.65 * rlum), 0.52);
}

void bld_eval_dlight(shadow_dlight_t dl, vec3 N, vec3 V, float rough, float F0, float wet,
                     inout vec3 dacc, inout vec3 sacc) {
    vec3 to_l = dl.position_radius.xyz - v_world_pos;
    float r = max(dl.position_radius.w, 1.0);
    float d2 = dot(to_l, to_l);
    if (d2 >= r * r) return;
    float dist = sqrt(max(d2, 1.0));
    float atten = clamp(1.0 - dist / r, 0.0, 1.0); atten *= atten;
    if (atten <= 0.001) return;
    vec3 L = to_l / dist;
    float spot = 1.0;
    if (dl.cone.w != 0.0) {
        float mag = -dot(L, dl.cone.xyz);
        float cc = clamp(dl.cone.w, -1.0, 0.9999);
        spot = clamp((mag - cc) / max(1.0 - cc, 1e-4), 0.0, 1.0);
        if (spot <= 0.0) return;
    }
    vec3 lcol = max(dl.color_intensity.rgb, vec3(0.0)) * (max(dl.color_intensity.a, 0.0) * atten * spot);
    float ndl = clamp(dot(N, L) * 0.72 + 0.28, 0.0, 1.0);
    dacc += lcol * (ndl * 1.35);
    sacc += lcol * (bld_spec(N, V, L, rough, F0) * wet * 1.45);
}

void bld_accum_dlights(vec3 N, vec3 V, float rough, float F0, float wet, float tier,
                       out vec3 dacc, out vec3 sacc) {
    dacc = vec3(0.0); sacc = vec3(0.0);
    if (tier >= 2.5 && r11_lighting.x > 0.5 && r11_sun_color.a > 0.001) {
        vec3 sdir = normalize(-r11_sun_dir.xyz);
        float sndl = clamp(dot(N, sdir) * 0.72 + 0.28, 0.0, 1.0);
        vec3 scol = r11_sun_color.rgb * (r11_sun_color.a * 0.65);
        dacc += scol * sndl;
        sacc += scol * (bld_spec(N, V, sdir, rough, F0) * wet * 1.15);
    }
    if (tier >= 2.5 && r11_lighting.y > 0.5) {
        dacc += bld_sample_gi(v_world_pos).rgb * (max(r11_lighting.z, 0.0) * 0.35);
    }
    uint nlights = uint(shadow_dlight_count.x + 0.5);
    if (nlights == 0u) return;

    bool use_clusters = (cluster_depth.w > 0.5 && cluster_viewport.z > 0.5 && cluster_viewport.w > 0.5);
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
                    bld_eval_dlight(light_table.lights[idx], N, V, rough, F0, wet, dacc, sacc);
                }
            }
        }
    } else {
        int nl = min(int(nlights), 16);
        for (int i = 0; i < 16; i++) {
            if (i >= nl) break;
            bld_eval_dlight(shadow_dlights[i], N, V, rough, F0, wet, dacc, sacc);
        }
    }
}

void main() {
    uint pkd = v_packed_meta;
    uint style = pkd & 0xFu;
    bool is_green = (pkd & BLOOD_FLAG_GREEN) != 0u;
    bool is_outdoor = (pkd & BLOOD_FLAG_OUTDOOR) != 0u;
    bool is_paint = (pkd & BLOOD_FLAG_PAINT) != 0u;
    float seed = float((pkd >> 8u) & 0xFFu) * (1.0 / 255.0);
    float dalpha = float((pkd >> 16u) & 0xFFu) * (1.0 / 255.0);
    float fweight = clamp(v_weight, 0.0, 1.0);
    if (fweight <= 0.003 || dalpha <= 0.003) discard;

    vec4 btex = texture(u_blood_atlas, v_uv_local.xy);
    vec4 ntex = texture(u_blood_normal, v_uv_local.xy);
    float thickness = btex.r; float mottle = btex.g; float arrival = btex.b; float ba = btex.a;
    if (ba < 0.008) discard;

    float u_time = u_efx.cam_org.w;
    float age = max(v_normal_age.w, 0.0);
    float fmask = 1.0; float lbead = 0.0; float lslope = 0.0; float fbead = 0.0;
    if (style == BLOOD_STYLE_POOL) {
        float dur = 1.35 + seed * 0.95;
        float t = clamp(age / dur, 0.0, 1.0);
        float prog = 0.16 + 0.86 * (1.0 - pow(1.0 - t, 2.35));
        fmask = smoothstep(prog + 0.04, prog - 0.05, arrival);
        fbead = smoothstep(0.085, 0.0, abs(arrival - prog)) * (1.0 - t) * step(0.15, arrival);
        thickness *= mix(0.55, 1.0, smoothstep(prog + 0.04, prog - 0.22, arrival));
    } else if (style == BLOOD_STYLE_DRIP) {
        float dur = 1.95 + seed * 1.85;
        float t = clamp(age / dur, 0.0, 1.0);
        float prog = 0.15 + 0.87 * (1.0 - pow(1.0 - t, 1.85));
        fmask = smoothstep(prog + 0.025, prog - 0.028, arrival);
        float td = prog - arrival;
        float mov = 1.0 - smoothstep(0.86, 1.0, t);
        float tofs = (td - 0.024) / 0.028;
        lbead = exp(-tofs * tofs) * step(0.15, arrival) * mov;
        lslope = clamp(-tofs, -1.0, 1.0) * lbead;
    } else {
        float dur = (style == BLOOD_STYLE_STREAK || style == BLOOD_STYLE_SKID) ? 0.11 : 0.065;
        float prog = 0.22 + 0.82 * clamp(age / dur, 0.0, 1.0);
        fmask = smoothstep(prog + 0.06, prog - 0.05, arrival);
    }

    float rain_w = (is_outdoor && u_efx.efx_params.z >= 3.5) ? clamp(r16_pbr_ext.z, 0.0, 1.0) : 0.0;
    float alpha = clamp(ba * fmask * fweight * dalpha * (1.0 - rain_w * 0.32), 0.0, 1.0);
    if (alpha < 0.008) discard;

    float dry_rate = mix(0.016, 0.082, ntex.a);
    float dry = clamp(age * dry_rate, 0.0, 1.0) * smoothstep(0.25, 2.6, age) * (1.0 - rain_w * 0.85);
    float odepth = clamp(thickness * (0.76 + 0.46 * mottle) + fbead * 0.26 + lbead * 0.36, 0.0, 1.0);

    vec3 albedo; vec3 acid_em = vec3(0.0);
    if (is_paint) {
        albedo = max(v_baked_light, vec3(0.08));
    } else if (is_green) {
        vec3 fy = mix(vec3(0.95, 0.90, 0.04), vec3(0.68, 0.62, 0.015), smoothstep(0.12, 0.86, odepth));
        albedo = mix(fy, vec3(0.46, 0.40, 0.025), dry * 0.74);
        float bp = 0.82 + 0.18 * sin(u_time * 3.8 + seed * 12.0 + mottle * 9.0);
        acid_em = vec3(0.58, 0.52, 0.015) * smoothstep(0.20, 0.84, odepth) * (1.0 - dry * 0.68) * bp;
    } else {
        float hs = (seed - 0.5) * 0.03;
        vec3 fr = mix(vec3(0.42 + hs, 0.014, 0.010), vec3(0.22 + hs * 0.25, 0.0055, 0.0045), smoothstep(0.14, 0.84, odepth));
        albedo = mix(fr, vec3(0.135, 0.015, 0.011), dry * 0.80);
        albedo *= mix(1.0, 0.78 + 0.40 * mottle, 0.30 + 0.35 * dry);
    }

    bool is_lin = (present_world.x > 0.5);
    if (is_lin) { albedo = efx_srgb_to_lin(albedo); acid_em = efx_srgb_to_lin(acid_em) * 1.4; }

    vec3 gn = normalize(v_normal_age.xyz);
    vec3 T = v_tangent_sign.xyz - gn * dot(v_tangent_sign.xyz, gn);
    float tl = length(T);
    T = tl > 1e-4 ? (T / tl) : normalize(cross(abs(gn.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0), gn));
    vec3 B = cross(gn, T) * (v_tangent_sign.w >= 0.0 ? 1.0 : -1.0);
    float imask = smoothstep(0.18, 0.58, thickness) * smoothstep(0.24, 0.72, alpha);
    vec2 nxy = (ntex.rg * 2.0 - 1.0) * (mix(0.76, 0.32, dry) * imask);
    nxy.y += lslope * 0.42 * smoothstep(0.18, 0.55, alpha);
    if (style == BLOOD_STYLE_POOL) {
        float pw = smoothstep(0.30, 0.78, thickness) * (1.0 - dry * 0.85);
        nxy += vec2(sin(v_world_pos.x * 0.22 + mottle * 6.2831), cos(v_world_pos.y * 0.22 - mottle * 4.7123)) * (0.09 * pw);
    }
    float nl2 = dot(nxy, nxy); if (nl2 > 0.49) nxy *= inversesqrt(nl2) * 0.70;
    vec3 N = normalize(T * nxy.x + B * nxy.y + gn * sqrt(clamp(1.0 - dot(nxy, nxy), 0.0, 1.0)));

    vec3 to_eye = u_efx.cam_org.xyz - v_world_pos;
    float el = length(to_eye);
    vec3 V = el > 1e-4 ? (to_eye / el) : gn;
    float fres_ndv = max(dot(normalize(mix(gn, N, 0.16)), V), 0.04);
    float tier = u_efx.efx_params.y;
    float wet = clamp((1.0 - dry * 0.86) * (0.36 + 0.64 * ntex.b) + lbead * 0.38 + fbead * 0.26 + rain_w * 0.45, 0.0, 1.0);
    float rough = mix(0.68, 0.14, wet);
    const float F0 = 0.028;

    vec3 room_l = is_paint ? vec3(0.85) : max(is_lin ? efx_srgb_to_lin(v_baked_light) : v_baked_light, vec3(0.02));
    float rlum = dot(room_l, vec3(0.299, 0.587, 0.114));
    vec3 kdir = normalize(vec3(0.24, 0.18, 0.95) + V * 0.22);
    vec3 diff_l = room_l * (0.78 + 0.22 * clamp(dot(N, kdir) * 0.6 + 0.4, 0.0, 1.0));
    float smask = (alpha * alpha) * smoothstep(0.28, 0.72, thickness) * fweight;
    vec3 sacc = room_l * (bld_spec(N, V, kdir, rough, F0) * wet * ((tier >= 1.5) ? 0.95 : 0.70));
    if (tier >= 0.5) {
        float fres = F0 + (1.0 - F0) * pow(1.0 - fres_ndv, 5.0);
        vec3 env = bld_sample_env(v_world_pos, reflect(-V, N), room_l, rough, tier);
        float eb = mix(0.03, 0.26, wet) * ((tier >= 1.5) ? 1.0 : 0.70);
        sacc += env * (fres * eb * imask * (0.40 + 0.60 * clamp(rlum * 2.0, 0.0, 1.0)));
    }
    if (u_efx.efx_params.w > 0.5) {
        vec3 dl_d, dl_s;
        bld_accum_dlights(N, V, rough, F0, wet, tier, dl_d, dl_s);
        diff_l += dl_d; sacc += dl_s;
    }

    vec3 wtint = is_paint ? vec3(0.95) : (is_green ? vec3(1.0, 0.97, 0.56) : vec3(0.92, 0.76, 0.74));
    float emask = alpha * smoothstep(0.14, 0.54, alpha);
    vec3 bloom_emit = acid_em * (emask * 0.75);
    vec4 out_col = vec4(albedo * diff_l * alpha + sacc * wtint * smask + acid_em * emask, alpha);

    /* Distance fog + REND-12 3D Volumetric Froxels */
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    if ((fog_flags & 1u) != 0u && shadow_fog_color_density.a > 1e-6) {
        float fd = shadow_fog_color_density.a * el;
        float ft = exp(-(fd * fd));
        vec3 fc = is_lin ? efx_srgb_to_lin(shadow_fog_color_density.rgb) : shadow_fog_color_density.rgb;
        out_col.rgb = out_col.rgb * ft + fc * ((1.0 - ft) * out_col.a);
        bloom_emit *= ft;
    }
    if (u_efx.view_flags.y > 0.5 && r12_vol.x > 0.5) {
        vec2 vuv = clamp(gl_FragCoord.xy * u_efx.efx_screen.xy, vec2(0.0), vec2(1.0));
        float dep = 1.0 / max(gl_FragCoord.w, 1e-6);
        float v_slice = clamp(log2(max(dep, r12_vol.z)) * r12_vol2.x + r12_vol2.y, 0.0, 1.0);
        vec4 vol = texture(vol_froxel_sampler, vec3(vuv, v_slice));
        float vt = clamp(vol.a, 0.0, 1.0);
        out_col.rgb = out_col.rgb * vt + vol.rgb * out_col.a;
        bloom_emit *= vt;
    }

    o_color = out_col;
#ifdef VK_FX_BLOOM_MRT
    o_bloom = vec4(max(bloom_emit, vec3(0.0)), 0.0);
#endif
}
