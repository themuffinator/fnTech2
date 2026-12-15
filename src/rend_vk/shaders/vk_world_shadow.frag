#version 450
#ifdef VK_WORLD_BINDLESS_MDI
#extension GL_EXT_nonuniform_qualifier : require
#endif

#define VK_WORLD_VERTEX_WARP 1u
#define VK_WORLD_VERTEX_FULLBRIGHT 2u
#define VK_WORLD_VERTEX_ALPHATEST 4u
#define VK_WORLD_VERTEX_FLOWING 8u
#define VK_WORLD_VERTEX_LIGHTMAPPED 16u
#define VK_WORLD_VERTEX_INTENSITY 32u
#define VK_WORLD_VERTEX_GLOWMAP 64u
#define VK_WORLD_VERTEX_SKY 128u
#define VK_WORLD_VERTEX_UNDERWATER 256u
#define VK_WORLD_VERTEX_REFLECT 512u
#define VK_WORLD_VERTEX_LIQUID_SLIME 1024u
#define VK_WORLD_VERTEX_LIQUID_LAVA 2048u
#define VK_WORLD_VERTEX_SCROLL_Y 4096u
#define VK_WORLD_VERTEX_SCROLL_FLIP 8192u
#define VK_FOG_GLOBAL 1u
#define VK_FOG_HEIGHT 2u
// Q2RE fog model: distance fog uses the Euclidean eye distance.
#define VK_FOG_RADIAL 8u
#define VK_FOG_SKY 4u
#define SHADOW_VISIBILITY_EXPONENT 2.0
#define VK_SHADOW_MAX_PAGES 64
#define VK_SHADOW_MAX_DLIGHTS 64
#define VK_SHADOW_RESOLUTION_POOL_COUNT 7
#define DLIGHT_CUTOFF 64.0

// Specialization constant for active shadow filter family:
// -1 = unspecialized dynamic dispatch, 0 = Hard, 1 = PCF,
//  2 = Moment (VSM/EVSM), 3 = PCSS (with PCF fallback for secondary lights).
layout(constant_id = 0) const int SHADOW_FILTER_SPEC = -1;
layout(constant_id = 1) const int RETRO_3D_SPEC = 0;
layout(constant_id = 2) const int VOL_BLEND_SPEC = 0;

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

#ifdef VK_WORLD_BINDLESS_MDI
layout(set = 0, binding = 0) uniform sampler2D tex_samplers[2048];
#else
layout(set = 0, binding = 0) uniform sampler2D tex_sampler;
#endif
layout(set = 1, binding = 0) uniform sampler2D lm_sampler;
layout(set = 2, binding = 0) uniform sampler2DArray shadow_sampler[VK_SHADOW_RESOLUTION_POOL_COUNT];
layout(set = 2, binding = 3) uniform sampler2DArrayShadow shadow_sampler_cmp[VK_SHADOW_RESOLUTION_POOL_COUNT];
layout(std140, set = 2, binding = 1) uniform ShadowPages {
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
    vec4 liquid_wave;
    vec4 liquid_optics;
    vec4 liquid_surface;
    vec4 liquid_bounds;
    vec4 liquid_flags;
    vec4 liquid_view_right;
    vec4 liquid_view_up;
};
layout(set = 2, binding = 2) uniform sampler2DArray shadow_moments[VK_SHADOW_RESOLUTION_POOL_COUNT];
layout(std430, set = 2, binding = 4) readonly buffer LightClusters {
    uvec4 masks[];
} light_clusters;
layout(std430, set = 2, binding = 5) readonly buffer LightTable {
    shadow_dlight_t lights[];
} light_table;
layout(std430, set = 2, binding = 6) readonly buffer ShadowPageTable {
    shadow_page_t pages[];
} shadow_page_table;
layout(std430, set = 2, binding = 7) readonly buffer GiGrid {
    vec4 cells[];
} gi_grid;
layout(set = 2, binding = 12) uniform sampler2DArray light_cookie_atlas;
#if !defined(VK_WORLD_OPAQUE) && !defined(VK_WORLD_BINDLESS_MDI) && !defined(VK_WORLD_LIGHTMAP_DEBUG) && !defined(VK_WORLD_FAST_LIT) && !defined(VK_WORLD_TEXTURE_REPLACE) && !defined(VK_WORLD_BLOOM_EXTRACT)
layout(set = 2, binding = 8) uniform sampler3D vol_froxel_sampler;
#endif
#ifdef VK_WORLD_BINDLESS_MDI
layout(set = 0, binding = 1) uniform sampler2D glow_samplers[2048];
#define VK_SAMPLE_DIFFUSE(uv) sample_retro_base(tex_samplers[nonuniformEXT(in_mat_index)], (uv))
#define VK_SAMPLE_GLOW(uv)    texture(glow_samplers[nonuniformEXT(in_mat_index)], (uv))
#else
layout(set = 0, binding = 1) uniform sampler2D glow_sampler;
#define VK_SAMPLE_DIFFUSE(uv) sample_retro_base(tex_sampler, (uv))
#define VK_SAMPLE_GLOW(uv)    texture(glow_sampler, (uv))
#endif
#if !defined(VK_WORLD_LIQUID) && !defined(VK_WORLD_BINDLESS_MDI) && !defined(VK_WORLD_STATIC_FAST_LIT) && !defined(VK_WORLD_STATIC_FAST_LIT_GLOWMAP) && !defined(VK_WORLD_TEXTURE_REPLACE) && !defined(VK_WORLD_MDI_FAST_LIT) && !defined(VK_WORLD_LIGHTMAP_DEBUG) && !defined(VK_WORLD_BLOOM_EXTRACT)
#define VK_WORLD_PBR_ENABLED 1
#endif
#ifdef VK_WORLD_PBR_ENABLED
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
layout(set = 0, binding = 2) uniform sampler2D normal_sampler;
layout(set = 0, binding = 3) uniform sampler2D orm_sampler;
layout(set = 1, binding = 1) uniform sampler2D deluxe_sampler;
layout(set = 2, binding = 9) uniform sampler2D pbr_brdf_lut;
layout(set = 2, binding = 10) uniform sampler2D pbr_ibl_env;
layout(std430, set = 2, binding = 11) readonly buffer PbrProbes {
    vec4 header;
    pbr_probe_t probes[32];
    pbr_ext_mat_t ext_mats[256];
} pbr_probes;
#endif
#ifdef VK_WORLD_ANIMATED
layout(set = 3, binding = 0) uniform sampler2D refract_sampler;
layout(set = 3, binding = 1) uniform sampler2D reflect_sampler;
#if defined(VK_WORLD_LIQUID) && !defined(VK_WORLD_NO_DISCARD)
layout(set = 3, binding = 2) uniform sampler2D liquid_depth_sampler;
#endif
#endif

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec2 in_lm_uv;
layout(location = 2) in vec4 in_color;
layout(location = 3) flat in uint in_flags;
layout(location = 4) in vec3 in_world_pos;
layout(location = 5) in vec3 in_normal;
#ifdef VK_WORLD_BINDLESS_MDI
layout(location = 6) flat in uint in_mat_index;
#endif
#ifdef VK_WORLD_ANIMATED
layout(location = 6) flat in float in_time;
layout(location = 7) flat in float in_refraction_scale;
layout(location = 8) flat in uint in_effects_enabled;
layout(location = 9) flat in uint in_refraction_enabled;
#endif
layout(location = 13) noperspective in vec2 in_uv_affine;

layout(location = 0) out vec4 out_color;
#ifdef VK_WORLD_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

vec4 r11_sample_gi_grid(vec3 world_pos) {
    if (r11_gi_mins.w <= 0.5) {
        return vec4(0.0, 0.0, 0.0, r11_gi_inv_size.w);
    }
    vec3 uvw = clamp((world_pos - r11_gi_mins.xyz) * r11_gi_inv_size.xyz,
                     vec3(0.0), vec3(1.0));
    vec3 p = clamp(uvw * vec3(16.0, 16.0, 8.0) - vec3(0.5),
                   vec3(0.0), vec3(15.0, 15.0, 7.0));
    ivec3 i0 = ivec3(floor(p));
    ivec3 i1 = min(i0 + ivec3(1), ivec3(15, 15, 7));
    vec3 f = p - vec3(i0);
    int y0 = i0.y * 16;
    int y1 = i1.y * 16;
    int z0 = i0.z * 256;
    int z1 = i1.z * 256;
    vec4 c000 = gi_grid.cells[i0.x + y0 + z0];
    vec4 c100 = gi_grid.cells[i1.x + y0 + z0];
    vec4 c010 = gi_grid.cells[i0.x + y1 + z0];
    vec4 c110 = gi_grid.cells[i1.x + y1 + z0];
    vec4 c001 = gi_grid.cells[i0.x + y0 + z1];
    vec4 c101 = gi_grid.cells[i1.x + y0 + z1];
    vec4 c011 = gi_grid.cells[i0.x + y1 + z1];
    vec4 c111 = gi_grid.cells[i1.x + y1 + z1];
    vec4 c00 = mix(c000, c100, f.x);
    vec4 c10 = mix(c010, c110, f.x);
    vec4 c01 = mix(c001, c101, f.x);
    vec4 c11 = mix(c011, c111, f.x);
    vec4 c0 = mix(c00, c10, f.y);
    vec4 c1 = mix(c01, c11, f.y);
    return mix(c0, c1, f.z);
}

int shadow_page_pool(int page) {
    return clamp(int(shadow_page_table.pages[page].location.y + 0.5), 0,
                 VK_SHADOW_RESOLUTION_POOL_COUNT - 1);
}

int shadow_page_layer(int page) {
    return max(int(shadow_page_table.pages[page].location.x + 0.5), 0) & 511;
}

int shadow_page_dyn_layer(int page) {
    return (max(int(shadow_page_table.pages[page].location.x + 0.5), 0) >> 9) - 1;
}

float shadow_compare_depth_pl(int pool, float layer, vec2 uv, float depth) {
    // Use hardware depth compare for hard/PCF paths; keep raw depth sampling
    // available for PCSS blocker search and moment filters.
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

vec4 shadow_gather_depth_pl(int pool, float layer, vec2 uv) {
    switch (pool) {
        case 0: return textureGather(shadow_sampler[0], vec3(uv, layer), 0);
        case 1: return textureGather(shadow_sampler[1], vec3(uv, layer), 0);
        case 2: return textureGather(shadow_sampler[2], vec3(uv, layer), 0);
        case 3: return textureGather(shadow_sampler[3], vec3(uv, layer), 0);
        case 4: return textureGather(shadow_sampler[4], vec3(uv, layer), 0);
        case 5: return textureGather(shadow_sampler[5], vec3(uv, layer), 0);
        default: return textureGather(shadow_sampler[6], vec3(uv, layer), 0);
    }
}

#define VK_SHADOW_MOMENT_5TAP(SAMPLER, TCXY, LAYER, LOD, O1, O2, OUT_M) \
    do { \
        (OUT_M) = \
            textureLod((SAMPLER), vec3((TCXY),        (LAYER)), (LOD)) * 0.28 + \
            textureLod((SAMPLER), vec3((TCXY) + (O1), (LAYER)), (LOD)) * 0.18 + \
            textureLod((SAMPLER), vec3((TCXY) - (O1), (LAYER)), (LOD)) * 0.18 + \
            textureLod((SAMPLER), vec3((TCXY) + (O2), (LAYER)), (LOD)) * 0.18 + \
            textureLod((SAMPLER), vec3((TCXY) - (O2), (LAYER)), (LOD)) * 0.18; \
    } while (false)

vec4 shadow_moment_lookup_pl(int pool, float layer, vec2 uv, float lod, float r) {
    vec2 o1 = vec2( r,  r * 0.5);
    vec2 o2 = vec2(-r * 0.5,  r);
    vec4 moments = vec4(1.0);
    switch (pool) {
        case 0: VK_SHADOW_MOMENT_5TAP(shadow_moments[0], uv, layer, lod, o1, o2, moments); break;
        case 1: VK_SHADOW_MOMENT_5TAP(shadow_moments[1], uv, layer, lod, o1, o2, moments); break;
        case 2: VK_SHADOW_MOMENT_5TAP(shadow_moments[2], uv, layer, lod, o1, o2, moments); break;
        case 3: VK_SHADOW_MOMENT_5TAP(shadow_moments[3], uv, layer, lod, o1, o2, moments); break;
        case 4: VK_SHADOW_MOMENT_5TAP(shadow_moments[4], uv, layer, lod, o1, o2, moments); break;
        case 5: VK_SHADOW_MOMENT_5TAP(shadow_moments[5], uv, layer, lod, o1, o2, moments); break;
        default: VK_SHADOW_MOMENT_5TAP(shadow_moments[6], uv, layer, lod, o1, o2, moments); break;
    }
    return moments;
}

const vec2 k_shadow_poisson[16] = vec2[16](
    vec2(-0.187,  0.104), vec2( 0.289, -0.237),
    vec2(-0.412, -0.356), vec2( 0.068,  0.491),
    vec2( 0.562,  0.198), vec2(-0.578,  0.264),
    vec2(-0.129, -0.648), vec2( 0.421, -0.589),
    vec2( 0.742, -0.258), vec2(-0.784, -0.142),
    vec2(-0.521,  0.662), vec2( 0.492,  0.678),
    vec2( 0.892,  0.341), vec2(-0.867,  0.419),
    vec2(-0.298, -0.918), vec2( 0.196,  0.942)
);

const vec2 k_shadow_vogel[12] = vec2[12](
    vec2( 0.2041,  0.0000), vec2(-0.2607,  0.2387),
    vec2( 0.0398, -0.4547), vec2( 0.3490,  0.4122),
    vec2(-0.6066, -0.0879), vec2( 0.5347, -0.4153),
    vec2(-0.1507,  0.7206), vec2(-0.3795, -0.6933),
    vec2( 0.8135,  0.0701), vec2(-0.7995,  0.3881),
    vec2( 0.3474, -0.8706), vec2( 0.3693,  0.9073)
);

float shadow_vogel_noise() {
    float bn = fract(52.9829189 *
                     fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
#ifdef VK_WORLD_PBR_ENABLED
    if (r18_shadow_fx.z > 0.5) {
        vec2 uv = (mod(floor(gl_FragCoord.xy), 64.0) + vec2(0.5)) * (1.0 / 64.0);
        bn = textureLod(pbr_brdf_lut, uv, 0.0).b;
    }
#endif
    return fract(bn + r18_shadow_fx.y);
}

mat2 shadow_disk_rotation() {
    float angle = (r18_shadow_fx.x > 0.5 ? shadow_vogel_noise()
        : fract(52.9829189 *
                fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))))) *
        6.28318530718;
    float s = sin(angle);
    float c = cos(angle);
    return mat2(c, -s, s, c);
}

vec2 shadow_receiver_plane_bias(mat4 m, vec4 clip, vec3 normal) {
    vec3 ndc = clip.xyz / clip.w;
    vec3 r0 = vec3(m[0][0], m[1][0], m[2][0]);
    vec3 r1 = vec3(m[0][1], m[1][1], m[2][1]);
    vec3 r2 = vec3(m[0][2], m[1][2], m[2][2]);
    vec3 r3 = vec3(m[0][3], m[1][3], m[2][3]);
    vec3 gu = r0 - ndc.x * r3;
    vec3 gv = r1 - ndc.y * r3;
    vec3 gz = r2 - ndc.z * r3;
    vec3 tu = cross(gv, normal);
    vec3 tv = cross(normal, gu);
    float denom = dot(gu, tu);
    float scale = length(gu) * length(gv);
    if (abs(denom) <= max(scale * 1e-3, 1e-12)) {
        return vec2(0.0);
    }
    return vec2(dot(gz, tu), dot(gz, tv)) / denom;
}

#define VK_SHADOW_PCF_12(SAMPLER, TCXY, LAYER, DEPTH, SCALED_ROT, RP_BIAS, MAX_RP, UV_MIN, UV_MAX, VOGEL_W, OUT_VAL) \
    do { \
        float _acc = 0.0; \
        for (int _i = 0; _i < 12; _i++) { \
            vec2 _tap = mix(k_shadow_poisson[_i], k_shadow_vogel[_i], (VOGEL_W)); \
            vec2 _uv = clamp((TCXY) + (SCALED_ROT) * _tap, (UV_MIN), (UV_MAX)); \
            float _tz = (DEPTH) + clamp(dot(_uv - (TCXY), (RP_BIAS)), -(MAX_RP), (MAX_RP) * 0.5); \
            _acc += texture((SAMPLER), vec4(_uv, (LAYER), _tz)); \
        } \
        (OUT_VAL) = _acc * (1.0 / 12.0); \
    } while (false)

#define VK_SHADOW_PCF_16(SAMPLER, TCXY, LAYER, DEPTH, SCALED_ROT, RP_BIAS, MAX_RP, UV_MIN, UV_MAX, OUT_VAL) \
    do { \
        float _acc = 0.0; \
        for (int _i = 0; _i < 16; _i++) { \
            vec2 _uv = clamp((TCXY) + (SCALED_ROT) * k_shadow_poisson[_i], (UV_MIN), (UV_MAX)); \
            float _tz = (DEPTH) + clamp(dot(_uv - (TCXY), (RP_BIAS)), -(MAX_RP), (MAX_RP) * 0.5); \
            _acc += texture((SAMPLER), vec4(_uv, (LAYER), _tz)); \
        } \
        (OUT_VAL) = _acc * (1.0 / 16.0); \
    } while (false)

#define VK_SHADOW_PCSS_BLOCKERS_12(SAMPLER, TCXY, LAYER, RECEIVER, SEARCH_ROT, RP_BIAS, MAX_RP, UV_MIN, UV_MAX, OUT_BLK, OUT_DEPTH) \
    do { \
        float _blk = 0.0; \
        float _dep = 0.0; \
        for (int _i = 0; _i < 12; _i++) { \
            vec2 _uv = clamp((TCXY) + (SEARCH_ROT) * k_shadow_poisson[_i], (UV_MIN), (UV_MAX)); \
            float _sd = texture((SAMPLER), vec3(_uv, (LAYER))).r; \
            float _rp = clamp(dot(_uv - (TCXY), (RP_BIAS)), -(MAX_RP), (MAX_RP) * 0.5); \
            if (_sd < (RECEIVER) + _rp) { \
                _dep += _sd - _rp; \
                _blk += 1.0; \
            } \
        } \
        (OUT_BLK) = _blk; \
        (OUT_DEPTH) = _dep; \
    } while (false)

float shadow_pcf_depth_pl(int pool, float layer, float texel_size, vec3 tc,
                          float bias, float radius_texels, mat2 rot,
                          vec2 rp_bias, int tap_count) {
    float depth = tc.z - bias;
    float radius_uv = texel_size * radius_texels * 1.6;
    float max_rp_shift = min(bias * 2.5, 0.0015);
    vec2 uv_min = vec2(0.5 * texel_size);
    vec2 uv_max = vec2(1.0 - 0.5 * texel_size);
    float result = 0.0;
    mat2 scaled_rot = rot * radius_uv;
    float vogel_w = step(0.5, r18_shadow_fx.x);
    if (tap_count > 12) {
        switch (pool) {
            case 0: VK_SHADOW_PCF_16(shadow_sampler_cmp[0], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
            case 1: VK_SHADOW_PCF_16(shadow_sampler_cmp[1], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
            case 2: VK_SHADOW_PCF_16(shadow_sampler_cmp[2], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
            case 3: VK_SHADOW_PCF_16(shadow_sampler_cmp[3], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
            case 4: VK_SHADOW_PCF_16(shadow_sampler_cmp[4], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
            case 5: VK_SHADOW_PCF_16(shadow_sampler_cmp[5], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
            default: VK_SHADOW_PCF_16(shadow_sampler_cmp[6], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, result); break;
        }
    } else {
        switch (pool) {
            case 0: VK_SHADOW_PCF_12(shadow_sampler_cmp[0], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
            case 1: VK_SHADOW_PCF_12(shadow_sampler_cmp[1], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
            case 2: VK_SHADOW_PCF_12(shadow_sampler_cmp[2], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
            case 3: VK_SHADOW_PCF_12(shadow_sampler_cmp[3], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
            case 4: VK_SHADOW_PCF_12(shadow_sampler_cmp[4], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
            case 5: VK_SHADOW_PCF_12(shadow_sampler_cmp[5], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
            default: VK_SHADOW_PCF_12(shadow_sampler_cmp[6], tc.xy, layer, depth, scaled_rot, rp_bias, max_rp_shift, uv_min, uv_max, vogel_w, result); break;
        }
    }
    return result;
}

float shadow_pcss_depth_pl(int page, int pool, float layer, float texel_size,
                           vec3 tc, float bias, vec2 rp_bias) {
    float receiver = tc.z - bias;
    // REND-11: Bilinear textureGather center probe reused for blocker search & fast lit early-out.
    vec4 g_depths = shadow_gather_depth_pl(pool, layer, tc.xy);
    vec2 g_frac = fract(tc.xy / max(texel_size, 1e-6) - vec2(0.5));
    vec4 g_lit = step(vec4(receiver), g_depths);
    float center_vis = mix(mix(g_lit.w, g_lit.z, g_frac.x),
                           mix(g_lit.x, g_lit.y, g_frac.x), g_frac.y);
    mat2 rot = shadow_disk_rotation();
    float search_uv = texel_size * 4.5;
    float max_rp_shift = min(bias * 3.5, 0.0020);
    vec2 uv_min = vec2(0.5 * texel_size);
    vec2 uv_max = vec2(1.0 - 0.5 * texel_size);
    mat2 search_rot = rot * search_uv;
    float blockers = 0.0;
    float blocker_depth = 0.0;
    switch (pool) {
        case 0: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[0], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
        case 1: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[1], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
        case 2: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[2], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
        case 3: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[3], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
        case 4: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[4], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
        case 5: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[5], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
        default: VK_SHADOW_PCSS_BLOCKERS_12(shadow_sampler[6], tc.xy, layer, receiver, search_rot, rp_bias, max_rp_shift, uv_min, uv_max, blockers, blocker_depth); break;
    }
    vec4 g_occ = vec4(1.0) - g_lit;
    float center_occ = dot(g_occ, vec4(1.0));
    if (center_occ > 0.0) {
        blocker_depth += dot(g_depths, g_occ) * 0.25;
        blockers += center_occ * 0.25;
    }
    if (blockers <= 0.0) {
        return center_vis;
    }
    blocker_depth = min(blocker_depth / blockers, receiver);
    mat4 m = shadow_page_table.pages[page].matrix;
    vec3 w_row = vec3(m[0][3], m[1][3], m[2][3]);
    float penumbra_ratio;
    if (dot(w_row, w_row) > 0.25) {
        float proj_a = 0.5 * (1.0 + length(vec3(m[0][2], m[1][2], m[2][2])));
        penumbra_ratio = (receiver - blocker_depth) /
                         max(proj_a - receiver, 0.0005) * 10.0;
    } else {
        float inv_ortho = 0.5 * length(vec3(m[0][0], m[1][0], m[2][0]));
        float inv_depth = max(0.5 * length(vec3(m[0][2], m[1][2], m[2][2])), 1e-6);
        float world_dist = (receiver - blocker_depth) / inv_depth;
        float sun_tan = (r11_sun_dir.w > 1e-5) ? r11_sun_dir.w : 0.015;
        penumbra_ratio = world_dist * (sun_tan * 2.0) * inv_ortho / max(texel_size, 1e-6);
    }
    float penumbra = clamp(penumbra_ratio, 0.45, 6.0);
    penumbra = min(penumbra * max(shadow_global.z, 0.25), 9.0);
    return shadow_pcf_depth_pl(pool, layer, texel_size, tc, bias, penumbra, rot,
                               rp_bias, 16);
}

float shadow_chebyshev(vec2 moments, float t, float min_var, float bleed) {
    if (t <= moments.x) {
        return 1.0;
    }
    float variance = max(moments.y - moments.x * moments.x, min_var);
    float d = t - moments.x;
    float p = variance / (variance + d * d);
    return clamp((p - bleed) / (1.0 - bleed), 0.0, 1.0);
}

float shadow_moment_factor_pl(int page, int pool, float layer, float texel_size,
                              vec3 tc, float clip_w, float bias,
                              float filter_mode) {
    float near_z = shadow_page_table.pages[page].location.z;
    float inv_range = shadow_page_table.pages[page].location.w;
    float depth;
    if (inv_range > 0.0) {
        float lin_bias = max(0.0004, inv_range * 0.25);
        depth = clamp((clip_w - near_z) * inv_range - lin_bias, 0.0, 1.0);
    } else {
        depth = clamp(tc.z - min(bias, 0.0012), 0.0, 1.0);
    }
    float softness = max(shadow_global.z, 0.25);
    float lod = clamp(log2(max(softness, 1.0)) * 0.5, 0.0, 1.5);
    float r = texel_size * softness * 0.85;
    vec4 moments = shadow_moment_lookup_pl(pool, layer, tc.xy, lod, r);
    float min_var_scale = max(shadow_moment_tuning.x, 1e-6);
    float fp_eps = (min_var_scale < 0.00001) ? 0.000002 : 0.0015;
    if (filter_mode > 2.5) {
        float e = max(shadow_moment_tuning.y, 1.0);
        float x = 2.0 * depth - 1.0;
        float pos = exp(clamp(e * x, -e, e));
        float neg = -exp(clamp(-e * x, -e, e));
        float pos_var = max(fp_eps * pos * pos, min_var_scale * e * e * pos * pos);
        float neg_var = max(fp_eps * neg * neg, min_var_scale * e * e * neg * neg);
        float p_pos = shadow_chebyshev(moments.xy, pos, pos_var, 0.22);
        float p_neg = shadow_chebyshev(moments.zw, neg, neg_var, 0.22);
        return min(p_pos, p_neg);
    }
    float vsm_min_var = max(min_var_scale, fp_eps * 0.12);
    return shadow_chebyshev(moments.xy, depth, vsm_min_var, 0.30);
}

bool shadow_project_page(int page, vec3 world_pos, vec3 normal,
                         out vec4 out_clip, out vec3 out_tc, out float out_covered) {
    out_covered = 0.0;
    if (page < 0 || page >= int(shadow_global.x)) {
        return false;
    }

    float n_off = shadow_page_table.pages[page].params.w;
    if (shadow_page_table.pages[page].location.w <= 0.0 && n_off > 0.0) {
        float sc = clamp(dot(normal, -r11_sun_dir.xyz), 0.0, 1.0);
        float sin_theta = sqrt(max(1.0 - sc * sc, 0.0));
        n_off *= mix(0.25, 1.0, sin_theta);
    }
    vec3 sample_pos = world_pos + normal * n_off;
    vec4 clip = shadow_page_table.pages[page].matrix * vec4(sample_pos, 1.0);
    if (clip.w <= 0.0) {
        return false;
    }

    float inv_w = 0.5 / clip.w;
    vec3 tc = clip.xyz * inv_w + vec3(0.5);
    if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) {
        return false;
    }

    out_clip = clip;
    out_tc = tc;
    out_covered = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));
    return true;
}

float shadow_filter_page(int page, vec4 clip, vec3 tc, vec3 normal, bool allow_dual_cube) {
    int pool = shadow_page_pool(page);
    float layer = float(shadow_page_layer(page));
    float texel_size = shadow_page_table.pages[page].params.y;
    float raw_bias = shadow_page_table.pages[page].params.z;
    float near_z = shadow_page_table.pages[page].location.z;
    float inv_range = shadow_page_table.pages[page].location.w;
    vec2 rp_bias = shadow_receiver_plane_bias(shadow_page_table.pages[page].matrix,
                                              clip, normal);
    float bias;
    if (inv_range > 0.0 && raw_bias > 0.0) {
        float persp_scale = near_z / max(clip.w * clip.w, near_z * near_z);
        float edge_margin = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));
        float seam_boost = mix(1.6, 1.0, smoothstep(0.0, texel_size * 4.0, edge_margin));
        float slope_extra = clamp(length(rp_bias) * texel_size * 0.75, 0.0, 0.0015);
        bias = clamp(raw_bias * persp_scale * seam_boost + slope_extra, 0.000004, 0.0045);
    } else {
        bias = raw_bias;
    }
    float filter_mode = shadow_page_table.pages[page].params.x;
    float result;
    if (SHADOW_FILTER_SPEC == 0) {
        result = shadow_compare_depth_pl(pool, layer, tc.xy, tc.z - bias);
    } else if (SHADOW_FILTER_SPEC == 1) {
        result = shadow_pcf_depth_pl(pool, layer, texel_size, tc, bias,
                                     max(shadow_global.z, 0.25),
                                     shadow_disk_rotation(), rp_bias, 12);
    } else if (SHADOW_FILTER_SPEC == 2) {
        result = shadow_moment_factor_pl(page, pool, layer, texel_size, tc,
                                         clip.w, bias, filter_mode);
    } else if (SHADOW_FILTER_SPEC == 3) {
        if (filter_mode < 1.5) {
            result = shadow_pcf_depth_pl(pool, layer, texel_size, tc, bias,
                                         max(shadow_global.z, 0.25),
                                         shadow_disk_rotation(), rp_bias, 12);
        } else {
            result = shadow_pcss_depth_pl(page, pool, layer, texel_size, tc,
                                          bias, rp_bias);
        }
    } else {
        if (filter_mode < 0.5) {
            result = shadow_compare_depth_pl(pool, layer, tc.xy, tc.z - bias);
        } else if (filter_mode < 1.5) {
            result = shadow_pcf_depth_pl(pool, layer, texel_size, tc, bias,
                                         max(shadow_global.z, 0.25),
                                         shadow_disk_rotation(), rp_bias, 12);
        } else if (filter_mode < 3.5) {
            result = shadow_moment_factor_pl(page, pool, layer, texel_size, tc,
                                             clip.w, bias, filter_mode);
        } else {
            result = shadow_pcss_depth_pl(page, pool, layer, texel_size, tc,
                                          bias, rp_bias);
        }
    }
    if (allow_dual_cube && SHADOW_FILTER_SPEC != 2 && result > 0.001) {
        int dyn_layer = shadow_page_dyn_layer(page);
        if (dyn_layer >= 0) {
            float dlay = float(dyn_layer);
            float dref = tc.z - bias;
            float dyn_vis;
            if (SHADOW_FILTER_SPEC == 0 || filter_mode < 0.5) {
                dyn_vis = shadow_compare_depth_pl(pool, dlay, tc.xy, dref);
            } else {
                vec2 dr = vec2(texel_size * clamp(shadow_global.z * 0.65, 0.5, 2.5));
                dyn_vis = 0.25 * (
                    shadow_compare_depth_pl(pool, dlay, tc.xy + vec2(-dr.x, -dr.y), dref) +
                    shadow_compare_depth_pl(pool, dlay, tc.xy + vec2( dr.x, -dr.y), dref) +
                    shadow_compare_depth_pl(pool, dlay, tc.xy + vec2(-dr.x,  dr.y), dref) +
                    shadow_compare_depth_pl(pool, dlay, tc.xy + vec2( dr.x,  dr.y), dref));
            }
            result = min(result, dyn_vis);
        }
    }
    result = clamp(result, 0.0, 1.0);
    return mix(1.0, result, clamp(shadow_global.y, 0.0, 1.0));
}

float shadow_sun_factor(vec3 world_pos, vec3 normal) {
    if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) {
        return 1.0;
    }
    if (dot(r11_view_dir.xyz, r11_view_dir.xyz) > 0.5 &&
        dot(world_pos - view_origin.xyz, r11_view_dir.xyz) < -32.0) {
        return 1.0;
    }
    int first_page = int(shadow_sun.x + 0.5);
    int page_count = int(shadow_sun.y + 0.5);
    int p0 = -1;
    int p1 = -1;
    vec4 clip0 = vec4(0.0);
    vec4 clip1 = vec4(0.0);
    vec3 tc0 = vec3(0.0);
    vec3 tc1 = vec3(0.0);
    float cov0 = 0.0;
    for (int i = 0; i < 4; i++) {
        if (i >= page_count) {
            break;
        }
        vec4 c;
        vec3 t;
        float covered = 0.0;
        shadow_project_page(first_page + i, world_pos, normal, c, t, covered);
        if (covered <= 0.0) {
            if (p0 >= 0) {
                break;
            }
            continue;
        }
        if (p0 < 0) {
            p0 = first_page + i;
            clip0 = c;
            tc0 = t;
            cov0 = covered;
            if (cov0 > 0.12 || i + 1 >= page_count) {
                break;
            }
        } else {
            p1 = first_page + i;
            clip1 = c;
            tc1 = t;
            break;
        }
    }
    if (p0 < 0) {
        return 1.0;
    }
    float f0 = shadow_filter_page(p0, clip0, tc0, normal, false);
    if (p1 >= 0) {
        float f1 = shadow_filter_page(p1, clip1, tc1, normal, false);
        return mix(f1, f0, smoothstep(0.0, 0.12, cov0));
    }
    if (cov0 > 0.12 && p0 + 1 < first_page + page_count) {
        return f0;
    }
    float outer_fade = (r11_sky_ambient.a > 0.5) ? 0.05 : 0.10;
    return mix(1.0, f0, smoothstep(0.0, outer_fade, cov0));
}

float shadow_sample_page(int page, vec3 world_pos, vec3 normal) {
    vec4 clip;
    vec3 tc;
    float covered = 0.0;
    if (!shadow_project_page(page, world_pos, normal, clip, tc, covered)) {
        return 1.0;
    }
    return shadow_filter_page(page, clip, tc, normal, true);
}

float shadow_point_page(vec4 pages0, vec4 pages1, vec3 light_to_frag) {
    vec3 adir = abs(light_to_frag);
    int face;
    if (adir.x >= adir.y && adir.x >= adir.z) {
        face = light_to_frag.x >= 0.0 ? 0 : 1;
    } else if (adir.y >= adir.z) {
        face = light_to_frag.y >= 0.0 ? 2 : 3;
    } else {
        face = light_to_frag.z >= 0.0 ? 4 : 5;
    }
    return face < 4 ? pages0[face] : pages1[face - 4];
}

float shadow_factor_for_light(int i, vec3 light_pos, vec3 world_pos,
                              vec3 normal) {
    if (shadow_global.x <= 0.0) {
        return 1.0;
    }
    vec4 pages1 = light_table.lights[i].shadow_pages1;
    float kind = pages1.z;
    if (kind < 0.5) {
        return 1.0;
    }

    vec4 pages0 = light_table.lights[i].shadow_pages0;
    float page = kind < 1.5
        ? shadow_point_page(pages0, pages1, world_pos - light_pos)
        : pages0.x;
    // int() truncates toward zero, so the -1 "no page" sentinel would
    // otherwise alias to page 0.
    if (page < 0.0) {
        return 1.0;
    }
    return shadow_sample_page(int(page + 0.5), world_pos, normal);
}

#ifdef VK_WORLD_PBR_ENABLED
bool  g_pbr_spec_active = false;
vec3  g_pbr_V = vec3(0.0, 0.0, 1.0);
vec3  g_pbr_f0 = vec3(0.04);
float g_pbr_rough = 0.85;
vec3  g_pbr_k_ms = vec3(1.0);
vec3  g_pbr_dlight_spec = vec3(0.0);

float pbr_d_ggx(float ndh, float a) {
    float a2 = max(a * a, 1e-4);
    float d = (ndh * ndh) * (a2 - 1.0) + 1.0;
    return a2 / max(3.14159265 * d * d, 1e-6);
}
float pbr_v_smith(float ndv, float ndl, float a) {
    float a2 = max(a * a, 1e-4);
    float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-5);
}
vec3 pbr_f_schlick(float vdh, vec3 f0) {
    float f = pow(clamp(1.0 - vdh, 0.0, 1.0), 5.0);
    return f0 + (vec3(1.0) - f0) * f;
}
vec3 pbr_eval_direct_spec(vec3 N, vec3 V, vec3 L, vec3 f0, float rough, vec3 k_ms) {
    float ndl = max(dot(N, L), 0.0);
    float ndv = max(dot(N, V), 1e-4);
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(V + L);
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float a = max(rough * rough, 0.0025);
    return (pbr_d_ggx(ndh, a) * pbr_v_smith(ndv, ndl, a)) * pbr_f_schlick(vdh, f0) * k_ms * ndl;
}
vec3 pbr_rain_ripple_normal(vec3 world_pos, vec3 N, vec3 ng, float wet_mask, float t) {
    float up_mask = smoothstep(0.55, 0.90, ng.z) * wet_mask;
    if (up_mask <= 0.01) return N;
    vec2 p = world_pos.xy * 0.055;
    vec2 cell = floor(p);
    vec2 f = fract(p) - vec2(0.5);
    float h1 = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
    float phase = fract(t * 0.85 + h1);
    float d = length(f);
    float ring = sin((d - phase * 0.65) * 28.0) * exp(-abs(d - phase * 0.65) * 9.0) * (1.0 - phase);
    vec2 grad = (d > 1e-3 ? f / d : vec2(0.0)) * (ring * 0.14 * up_mask);
    return normalize(N + vec3(grad.x, grad.y, 0.0));
}
vec3 pbr_eval_sss(vec3 N, vec3 V, vec3 L, vec3 albedo, float metal, float sss_str, vec3 sss_col) {
    float s = clamp(sss_str, 0.0, 1.0) * (1.0 - metal);
    if (s <= 0.001) return vec3(0.0);
    float ndl = dot(N, L);
    float wrap = 0.45 * s;
    float ndl_w = max((ndl + wrap) / (1.0 + wrap), 0.0);
    float wrap_extra = max(ndl_w / (1.0 + wrap) - max(ndl, 0.0), 0.0);
    vec3 hb = normalize(-L + N * 0.35);
    float back = pow(clamp(dot(V, hb), 0.0, 1.0), 3.0) * clamp(0.35 - ndl * 0.5, 0.0, 1.0);
    return albedo * sss_col * (s * (wrap_extra + back * 0.45));
}
float pbr_eval_clearcoat_spec(vec3 N, vec3 V, vec3 L, float cc_str, float cc_rough, out float fc_out) {
    fc_out = 0.0;
    float ndl = max(dot(N, L), 0.0);
    float ndv = max(dot(N, V), 1e-4);
    if (cc_str <= 0.001 || ndl <= 0.0) return 0.0;
    vec3 H = normalize(V + L);
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float a = max(cc_rough * cc_rough, 0.0025);
    float D = pbr_d_ggx(ndh, a);
    float Vis = pbr_v_smith(ndv, ndl, a);
    float schlick = pow(clamp(1.0 - vdh, 0.0, 1.0), 5.0);
    float F = 0.04 + 0.96 * schlick;
    fc_out = cc_str * F;
    return cc_str * (D * Vis) * F * ndl;
}
#endif

vec3 eval_light_cookie(vec4 cone, vec4 pages1, vec3 light_to_pos) {
    if (r15_cookies.x < 0.5) {
        return vec3(1.0);
    }
    int pkd = int(floor(pages1.w + 0.5));
    int cidx = (pkd >> 1) & 31;
    if (cidx <= 0 || float(cidx) >= r15_cookies.y) {
        return vec3(1.0);
    }
    float dist = length(light_to_pos);
    if (dist <= 1e-4) {
        return vec3(1.0);
    }
    vec3 dir = light_to_pos / dist;
    float rot_rad = float((pkd >> 6) & 63) * (6.28318530718 / 64.0);
    if (cidx == 4) {
        rot_rad += r15_cookies.z * 1.8;
    }
    vec2 uv;
    if (cone.w != 0.0 && cidx != 3 && cidx != 4 && cidx != 7) {
        vec3 fwd = normalize(cone.xyz);
        vec3 up_ref = (abs(fwd.z) < 0.92) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec3 right = normalize(cross(fwd, up_ref));
        vec3 up = cross(right, fwd);
        float z = max(dot(dir, fwd), 0.05);
        float tan_half = sqrt(max(1.0 - cone.w * cone.w, 0.01)) / max(cone.w, 0.08);
        vec2 p = vec2(dot(dir, right), dot(dir, up)) / (z * tan_half);
        float c = cos(rot_rad), s = sin(rot_rad);
        p = vec2(p.x * c - p.y * s, p.x * s + p.y * c);
        uv = clamp(p * 0.5 + vec2(0.5), vec2(0.01), vec2(0.99));
    } else {
        float c = cos(rot_rad), s = sin(rot_rad);
        vec3 rdir = vec3(dir.x * c - dir.y * s, dir.x * s + dir.y * c, dir.z);
        vec3 a = abs(rdir);
        vec2 oct = rdir.xy / max(a.x + a.y + a.z, 1e-5);
        if (rdir.z < 0.0) {
            oct = (vec2(1.0) - abs(oct.yx)) * vec2(oct.x >= 0.0 ? 1.0 : -1.0,
                                                   oct.y >= 0.0 ? 1.0 : -1.0);
        }
        uv = clamp(oct * 0.5 + vec2(0.5), vec2(0.004), vec2(0.996));
    }
    return texture(light_cookie_atlas, vec3(uv, float(cidx))).rgb;
}

vec3 eval_dynamic_light(int i, vec3 world_pos, vec3 normal) {
    // Stage SSBO loads behind distance/facing/cone culls to cut bandwidth and VGPRs.
    vec4 pos_rad = light_table.lights[i].position_radius;
    vec3 light_dir = pos_rad.xyz - world_pos;
    float light_radius = pos_rad.w;
    float dist2 = dot(light_dir, light_dir);
    if (dist2 >= light_radius * light_radius) {
        return vec3(0.0);
    }
    float dist = sqrt(dist2);
    float atten;
    if (r11_lighting.x > 1.5) {
        float norm_d = clamp(dist / max(light_radius, 1.0), 0.0, 1.0);
        float win = max(1.0 - norm_d * norm_d, 0.0);
        float soft = max(light_radius * 0.35, 48.0);
        atten = (win * win) * (soft * soft) / (dist2 + soft * soft) * 1.65;
    } else {
        float radius = light_radius + DLIGHT_CUTOFF;
        atten = max(light_radius - dist, 0.0) / radius;
    }
    if (atten <= 0.0) {
        return vec3(0.0);
    }

    vec4 col_int = light_table.lights[i].color_intensity;
    vec3 dir = light_dir / max(dist, 1.0);
    float lambert;
    if (col_int.r < 0.0) {
        lambert = 1.0;
    } else {
        lambert = max(dot(normal, dir), 0.0);
        if (lambert <= 0.0) {
            return vec3(0.0);
        }
    }

    vec3 result = col_int.rgb * (col_int.a * atten * lambert);

    vec4 cone = light_table.lights[i].cone;
    if (cone.w != 0.0) {
        float mag = -dot(dir, cone.xyz);
        float cone_cos = clamp(cone.w, -1.0, 0.9999);
        float spot = clamp((mag - cone_cos) /
                           max(1.0 - cone_cos, 0.0001), 0.0, 1.0);
        if (spot <= 0.0) {
            return vec3(0.0);
        }
        result *= spot;
    }

    if (dot(result, result) < 1e-6) {
        return vec3(0.0);
    }

    vec4 pages1_ck = light_table.lights[i].shadow_pages1;
    result *= eval_light_cookie(cone, pages1_ck, world_pos - pos_rad.xyz);
    vec3 shaded = result * shadow_factor_for_light(i, pos_rad.xyz, world_pos, normal);
#ifdef VK_WORLD_PBR_ENABLED
    if (g_pbr_spec_active && col_int.r >= 0.0) {
        float ndv = max(dot(normal, g_pbr_V), 1e-4);
        vec3 H = normalize(g_pbr_V + dir);
        float ndh = max(dot(normal, H), 0.0);
        float vdh = max(dot(g_pbr_V, H), 0.0);
        float a = max(g_pbr_rough * g_pbr_rough, 0.0025);
        g_pbr_dlight_spec += shaded * (pbr_d_ggx(ndh, a) * pbr_v_smith(ndv, lambert, a)) *
                             pbr_f_schlick(vdh, g_pbr_f0) * g_pbr_k_ms;
    }
#endif
    return shaded;
}

vec3 calc_dynamic_lights(vec3 world_pos, vec3 normal) {
    int count = int(shadow_dlight_count.x + 0.5);
    if (count <= 0) {
        return vec3(0.0);
    }

    uvec4 m0 = uvec4(0u);
    uvec4 m1 = uvec4(0u);
    if (cluster_view_origin.w > 0.5) {
        int tx = clamp(int((gl_FragCoord.x - cluster_viewport.x) *
                           cluster_viewport.z * 16.0), 0, 15);
        int ty = clamp(int((gl_FragCoord.y - cluster_viewport.y) *
                           cluster_viewport.w * 8.0), 0, 7);
        float depth = 1.0 / max(gl_FragCoord.w, 1e-6);
        int tz = clamp(int(floor(log2(max(depth, cluster_depth.x)) *
                                 cluster_depth.z + cluster_depth.w)), 0, 23);
        int base = (tx + ty * 16 + tz * 128) * 2;
        m0 = light_clusters.masks[base];
        m1 = light_clusters.masks[base + 1];
    } else {
        uint c = uint(clamp(count, 0, VK_SHADOW_MAX_DLIGHTS));
        m0.x = (c >= 32u) ? 0xFFFFFFFFu : ((1u << c) - 1u);
        m0.y = (c > 32u) ? ((c >= 64u) ? 0xFFFFFFFFu : ((1u << (c - 32u)) - 1u)) : 0u;
    }

    vec3 shade = vec3(0.0);
    while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u) {
        int idx;
        if (m0.x != 0u)      { idx =       findLSB(m0.x); m0.x &= m0.x - 1u; }
        else if (m0.y != 0u) { idx =  32 + findLSB(m0.y); m0.y &= m0.y - 1u; }
        else if (m0.z != 0u) { idx =  64 + findLSB(m0.z); m0.z &= m0.z - 1u; }
        else if (m0.w != 0u) { idx =  96 + findLSB(m0.w); m0.w &= m0.w - 1u; }
        else if (m1.x != 0u) { idx = 128 + findLSB(m1.x); m1.x &= m1.x - 1u; }
        else if (m1.y != 0u) { idx = 160 + findLSB(m1.y); m1.y &= m1.y - 1u; }
        else if (m1.z != 0u) { idx = 192 + findLSB(m1.z); m1.z &= m1.z - 1u; }
        else                 { idx = 224 + findLSB(m1.w); m1.w &= m1.w - 1u; }
        shade += eval_dynamic_light(idx, world_pos, normal);
    }

    return shade;
}

float apply_fog(inout vec3 diffuse, bool sky) {
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    if (sky) {
        if ((fog_flags & VK_FOG_SKY) != 0u) {
            diffuse = mix(diffuse, shadow_fog_color_density.rgb,
                          shadow_fog_params.z);
        }
        return 1.0;
    }

    if ((fog_flags & (VK_FOG_GLOBAL | VK_FOG_HEIGHT)) == 0u) {
        return 1.0;
    }
    float fog_atten = 1.0;
    float frag_depth = ((fog_flags & VK_FOG_RADIAL) != 0u)
        ? length(in_world_pos - view_origin.xyz)
        : gl_FragCoord.z / max(gl_FragCoord.w, 1e-6);
    if ((fog_flags & VK_FOG_GLOBAL) != 0u) {
        float d = shadow_fog_color_density.a * frag_depth;
        float exp_d2 = exp(-(d * d));
        float fog = 1.0 - exp_d2;
        diffuse = mix(diffuse, shadow_fog_color_density.rgb, fog);
        fog_atten *= exp_d2;
    }
    if ((fog_flags & VK_FOG_HEIGHT) != 0u) {
        // Preserve the rerelease height-fog equation, including its
        // directional epsilon, while evaluating from native world data.
        float dir_z = normalize(in_world_pos - view_origin.xyz).z;
        float s = sign(dir_z);
        dir_z += 0.00001 * (1.0 - s * s);
        float eye = view_origin.z - shadow_heightfog_start.w;
        float pos = in_world_pos.z - shadow_heightfog_start.w;
        float density =
            (exp(-shadow_fog_params.y * eye) -
             exp(-shadow_fog_params.y * pos)) /
            (shadow_fog_params.y * dir_z);
        float extinction = 1.0 - clamp(exp(-density), 0.0, 1.0);
        float fraction = clamp((pos - shadow_heightfog_start.w) /
                                   (shadow_heightfog_end.w -
                                    shadow_heightfog_start.w),
                               0.0, 1.0);
        vec3 fog_color = mix(shadow_heightfog_start.rgb,
                             shadow_heightfog_end.rgb, fraction) * extinction;
        float fog = (1.0 - exp(-(shadow_fog_params.x * frag_depth))) * extinction;
        diffuse = mix(diffuse, fog_color, fog);
        fog_atten *= 1.0 - fog;
    }
#if !defined(VK_WORLD_OPAQUE) && !defined(VK_WORLD_BINDLESS_MDI) && !defined(VK_WORLD_LIGHTMAP_DEBUG) && !defined(VK_WORLD_FAST_LIT) && !defined(VK_WORLD_TEXTURE_REPLACE) && !defined(VK_WORLD_BLOOM_EXTRACT)
    if (VOL_BLEND_SPEC != 0 && r12_vol.x > 1.5 && r12_vol.y < 0.5) {
        vec2 v_uv = clamp(gl_FragCoord.xy * r12_vol_depth.zw, vec2(0.001), vec2(0.999));
        float z_n = max(r12_vol_depth.x, 0.5);
        float z_f = max(r12_vol_depth.y, z_n + 16.0);
        float z_ndc = gl_FragCoord.z * 2.0 - 1.0;
        float v_lin = (2.0 * z_n * z_f) / max(z_f + z_n - z_ndc * (z_f - z_n), 1e-5);
        float v_slice = clamp(log2(max(v_lin, r12_vol.z)) * r12_vol2.x + r12_vol2.y, 0.0, 1.0);
        vec4 vol = texture(vol_froxel_sampler, vec3(v_uv, v_slice));
        float t = clamp(vol.a, 0.0, 1.0);
        if (VOL_BLEND_SPEC == 2) {
            diffuse *= t;
        } else {
            diffuse = diffuse * t + max(vol.rgb, vec3(0.0));
        }
        fog_atten *= t;
    }
#endif
    return fog_atten;
}

void apply_fog_attenuation(inout vec3 emission) {
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    float frag_depth = ((fog_flags & VK_FOG_RADIAL) != 0u)
        ? length(in_world_pos - view_origin.xyz)
        : gl_FragCoord.z / max(gl_FragCoord.w, 1e-6);
    if ((fog_flags & VK_FOG_GLOBAL) != 0u) {
        float d = shadow_fog_color_density.a * frag_depth;
        emission *= exp(-(d * d));
    }
    if ((fog_flags & VK_FOG_HEIGHT) != 0u) {
        float dir_z = normalize(in_world_pos - view_origin.xyz).z;
        float s = sign(dir_z);
        dir_z += 0.00001 * (1.0 - s * s);
        float eye = view_origin.z - shadow_heightfog_start.w;
        float pos = in_world_pos.z - shadow_heightfog_start.w;
        float density =
            (exp(-shadow_fog_params.y * eye) -
             exp(-shadow_fog_params.y * pos)) /
            (shadow_fog_params.y * dir_z);
        float extinction = 1.0 - clamp(exp(-density), 0.0, 1.0);
        float fog = (1.0 - exp(-(shadow_fog_params.x * frag_depth))) * extinction;
        emission *= 1.0 - fog;
    }
}

vec2 retro_resolve_uv(vec2 persp_uv, vec2 aff_uv, float packed_mode) {
    if (RETRO_3D_SPEC == 0) {
        return persp_uv;
    }
    float affine_amt = (packed_mode >= 1.5) ? (packed_mode - 2.0) : packed_mode;
    if (affine_amt > 0.001) {
        return persp_uv + clamp(aff_uv - persp_uv, vec2(-0.5), vec2(0.5)) * affine_amt;
    }
    return persp_uv;
}

vec4 sample_n64_3point(sampler2D tex, vec2 uv) {
    vec2 tex_size = vec2(textureSize(tex, 0));
    vec2 dx = dFdx(uv);
    vec2 dy = dFdy(uv);
    vec2 texel = uv * tex_size - vec2(0.5);
    vec2 base = floor(texel);
    vec2 f = texel - base;
    vec2 inv_size = vec2(1.0) / max(tex_size, vec2(1.0));
    vec2 uv00 = (base + vec2(0.5)) * inv_size;
    vec2 uv10 = (base + vec2(1.5, 0.5)) * inv_size;
    vec2 uv01 = (base + vec2(0.5, 1.5)) * inv_size;
    vec2 uv11 = (base + vec2(1.5, 1.5)) * inv_size;
    if (f.x + f.y > 1.0) {
        vec4 c11 = textureGrad(tex, uv11, dx, dy);
        vec4 c10 = textureGrad(tex, uv10, dx, dy);
        vec4 c01 = textureGrad(tex, uv01, dx, dy);
        return c11 + (1.0 - f.x) * (c01 - c11) + (1.0 - f.y) * (c10 - c11);
    }
    vec4 c00 = textureGrad(tex, uv00, dx, dy);
    vec4 c10 = textureGrad(tex, uv10, dx, dy);
    vec4 c01 = textureGrad(tex, uv01, dx, dy);
    return c00 + f.x * (c10 - c00) + f.y * (c01 - c00);
}

vec4 sample_retro_base(sampler2D tex, vec2 uv) {
    if (RETRO_3D_SPEC == 0) {
        return texture(tex, uv);
    }
    return (shadow_glowmap_tuning.w >= 1.5) ? sample_n64_3point(tex, uv)
                                            : texture(tex, uv);
}

vec3 decode_lm_linear(vec3 lm) {
    if (present_world.x > 0.5 && present_world.y < 0.5) {
        vec3 s = max(lm, vec3(0.0));
        bvec3 lo = lessThanEqual(s, vec3(0.04045));
        return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);
    }
    return lm;
}

#ifdef VK_WORLD_STATIC_FAST_LIT
// Selected only for ordinary opaque lightmapped world batches while no sun or
// dynamic receiver lighting is active.  Keep the lightmap/intensity/fog
// equation byte-for-byte analogous to the general receiver path without
// material, warp, fullbright, and shadow control flow.
void main() {
    vec2 uv = retro_resolve_uv(in_uv, in_uv_affine, shadow_glowmap_tuning.w);
    vec4 base = sample_retro_base(tex_sampler, uv);
    vec4 lm = texture(lm_sampler, in_lm_uv);
    vec3 lighting = max((decode_lm_linear(lm.rgb) + vec3(shadow_dlight_count.z)) *
                        max(shadow_dlight_count.y, 0.0), vec3(0.0));
    vec4 color = base * vec4(lighting, 1.0) * in_color;
    if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
        color.rgb *= max(shadow_moment_tuning.z, 1.0);
    }
#ifndef VK_WORLD_STATIC_FAST_LIT_NO_FOG
    apply_fog(color.rgb, false);
#endif
    if (r14_ssr.x > 0.5) {
        color.a = 0.0;
    }
    out_color = color;
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = vec4(0.0, 0.0, 0.0, 1.0);
#endif
}
#elif defined(VK_WORLD_STATIC_FAST_LIT_GLOWMAP)
// The glow-map companion for the static-light receiver.  Authored glow maps
// raise the lightmap toward white even when bloom output is disabled, so this
// remains a distinct receiver class instead of treating it as texture-replace.
// It preserves that material equation while omitting unavailable sun/dlight
// receiver work.
void main() {
    vec2 uv = retro_resolve_uv(in_uv, in_uv_affine, shadow_glowmap_tuning.w);
    vec4 base = sample_retro_base(tex_sampler, uv);
    vec4 lm = texture(lm_sampler, in_lm_uv);
    float glow_sample = texture(glow_sampler, uv).a;
    float glow_scale = shadow_glowmap_tuning.x;
    if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
        glow_scale *= max(shadow_moment_tuning.z, 1.0);
    }
    lm.rgb = mix(lm.rgb, vec3(1.0), glow_sample * glow_scale);
    vec3 lighting = max((decode_lm_linear(lm.rgb) + vec3(shadow_dlight_count.z)) *
                        max(shadow_dlight_count.y, 0.0), vec3(0.0));
    vec4 color = base * vec4(lighting, 1.0) * in_color;
    if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
        color.rgb *= max(shadow_moment_tuning.z, 1.0);
    }
#ifndef VK_WORLD_STATIC_FAST_LIT_GLOWMAP_NO_FOG
    float fog_atten = apply_fog(color.rgb, false);
#else
    float fog_atten = 1.0;
#endif
    out_color = (r14_ssr.x > 0.5) ? vec4(color.rgb, 0.0) : color;
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = vec4(base.rgb * (glow_sample * glow_scale * fog_atten), base.a);
#endif
}
#elif defined(VK_WORLD_TEXTURE_REPLACE)
// Mirrors the OpenGL GLS_TEXTURE_REPLACE opaque-wall path.  Non-lightmapped
// opaque BSP faces bypass the receiver lighting equation entirely: the base
// texture is authoritative, with only the shared intensity and fog effects.
// This is deliberately independent of sun/dlight state because OpenGL does
// not light texture-replace walls with either source.
void main() {
    vec2 uv = retro_resolve_uv(in_uv, in_uv_affine, shadow_glowmap_tuning.w);
    vec4 color = sample_retro_base(tex_sampler, uv);
    if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
        color.rgb *= max(shadow_moment_tuning.z, 1.0);
    }
#ifndef VK_WORLD_TEXTURE_REPLACE_NO_FOG
    apply_fog(color.rgb, false);
#endif
    if (r14_ssr.x > 0.5) {
        color.a = 0.0;
    }
    out_color = color;
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = vec4(0.0, 0.0, 0.0, 1.0);
#endif
}
#elif defined(VK_WORLD_MDI_FAST_LIT)
// Fast-lit companion for descriptor-indexed bindless world MDI when neither
// dynamic/sun receiver lighting nor debug overrides are active.
// Matches the general receiver lighting equation (including per-surface
// fullbright, lightmap modulate/brightness, glowmap, intensity, and optional
// fog/bloom MRT) without compiling shadow-map or clustered-dlight code so
// integrated GPUs keep full SIMD occupancy.
void main() {
    vec2 uv = retro_resolve_uv(in_uv, in_uv_affine, shadow_glowmap_tuning.w);
    vec4 base = VK_SAMPLE_DIFFUSE(uv);
    float ssr_mat_weight = 0.0;
    bool fullbright = shadow_moment_tuning.w > 0.5 ||
                      (in_flags & VK_WORLD_VERTEX_FULLBRIGHT) != 0u;
    bool lightmapped = (in_flags & VK_WORLD_VERTEX_LIGHTMAPPED) != 0u;
    float glow_sample = 0.0;
    float glow_scale = 0.0;
    vec3 lighting = vec3(1.0);
    if (!fullbright && lightmapped) {
        lighting = texture(lm_sampler, in_lm_uv).rgb;
        if ((in_flags & VK_WORLD_VERTEX_GLOWMAP) != 0u) {
            glow_sample = VK_SAMPLE_GLOW(uv).a;
            glow_scale = shadow_glowmap_tuning.x;
            if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
                glow_scale *= max(shadow_moment_tuning.z, 1.0);
            }
            lighting = mix(lighting, vec3(1.0), glow_sample * glow_scale);
        }
        lighting = max((decode_lm_linear(lighting) + vec3(shadow_dlight_count.z)) *
                       max(shadow_dlight_count.y, 0.0), vec3(0.0));
    }
    vec4 color = base * vec4(lighting, 1.0) * in_color;
    if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
        color.rgb *= max(shadow_moment_tuning.z, 1.0);
    }
#ifndef VK_WORLD_MDI_FAST_LIT_NO_FOG
    float fog_atten = apply_fog(color.rgb, false);
#else
    float fog_atten = 1.0;
#endif
    out_color = (r14_ssr.x > 0.5) ? vec4(color.rgb, 0.0) : color;
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = (glow_sample > 0.0)
        ? vec4(base.rgb * (glow_sample * glow_scale * fog_atten), base.a)
        : vec4(0.0, 0.0, 0.0, 1.0);
#endif
}
#else
#ifdef VK_WORLD_PBR_ENABLED
vec3 pbr_srgb_to_lin(vec3 c) {
    vec3 s = max(c, vec3(0.0));
    bvec3 lo = lessThanEqual(s, vec3(0.04045));
    return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);
}
vec3 pbr_lin_to_srgb(vec3 c) {
    vec3 s = max(c, vec3(0.0));
    bvec3 lo = lessThanEqual(s, vec3(0.0031308));
    return mix(1.055 * pow(s, vec3(1.0 / 2.4)) - vec3(0.055), s * 12.92, lo);
}
mat3 pbr_cotangent_frame(vec3 N, vec3 p, vec2 uv) {
    vec3 dp1 = dFdx(p);
    vec3 dp2 = dFdy(p);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = max(dot(T, T), dot(B, B));
    if (invmax < 1e-12) {
        vec3 ref = (abs(N.z) > 0.99) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);
        vec3 t0 = normalize(cross(ref, N));
        return mat3(t0, cross(N, t0), N);
    }
    float s = inversesqrt(invmax);
    return mat3(T * s, B * s, N);
}
vec2 pbr_parallax_uv(vec2 uv, vec2 uv_dx, vec2 uv_dy, vec3 V_ts, float scale, int mode, out float self_shadow) {
    self_shadow = 1.0;
    if (mode <= 0 || scale <= 1e-4) return uv;
    int steps = (mode >= 2) ? 10 : 6;
    float layer_depth = 1.0 / float(steps);
    vec2 delta_uv = (V_ts.xy / max(abs(V_ts.z) + 0.42, 0.42)) * (scale / float(steps));
    vec2 cur_uv = uv;
    float cur_layer = 0.0;
    float cur_h = 1.0 - textureGrad(normal_sampler, cur_uv, uv_dx, uv_dy).a;
    float prev_h = cur_h;
    vec2 prev_uv = cur_uv;
    for (int i = 0; i < steps; ++i) {
        if (cur_layer >= cur_h) break;
        prev_uv = cur_uv;
        prev_h = cur_h;
        cur_uv -= delta_uv;
        cur_h = 1.0 - textureGrad(normal_sampler, cur_uv, uv_dx, uv_dy).a;
        cur_layer += layer_depth;
    }
    float after_d = cur_h - cur_layer;
    float before_d = prev_h - (cur_layer - layer_depth);
    float denom = after_d - before_d;
    float w = (abs(denom) > 1e-5) ? clamp(after_d / denom, 0.0, 1.0) : 0.0;
    vec2 final_uv = mix(cur_uv, prev_uv, w);
    if (mode >= 2) {
        float h0 = textureGrad(normal_sampler, final_uv, uv_dx, uv_dy).a;
        float h1 = textureGrad(normal_sampler, final_uv + delta_uv * 2.0, uv_dx, uv_dy).a;
        float occ = clamp((h1 - h0) * 2.2, 0.0, 0.55);
        self_shadow = 1.0 - occ;
    }
    return final_uv;
}
vec3 pbr_multi_bounce_ao(float ao, vec3 albedo) {
    vec3 a =  2.0404 * albedo - vec3(0.3324);
    vec3 b = -4.7951 * albedo + vec3(0.6417);
    vec3 c =  2.7552 * albedo + vec3(0.6903);
    return max(vec3(ao), ((ao * a + b) * ao + c) * ao);
}
float pbr_specular_ao(float ndv, float ao, float rough) {
    return clamp(pow(max(ndv + ao, 1e-4), exp2(-16.0 * rough - 1.0)) - 1.0 + ao, 0.0, 1.0);
}
vec3 pbr_sample_sky_ibl(vec3 dir, float rough) {
    vec3 d = normalize(dir);
    float u = atan(d.y, d.x) * (0.5 / 3.14159265) + 0.5;
    float v = acos(clamp(d.z, -1.0, 1.0)) / 3.14159265;
    return textureLod(pbr_ibl_env, vec2(u, v), clamp(rough, 0.0, 1.0) * 4.0).rgb;
}
vec3 pbr_box_parallax_dir(vec3 pos, vec3 R, vec3 bmin, vec3 bmax, vec3 center) {
    vec3 inv_r = vec3(
        abs(R.x) > 1e-5 ? 1.0 / R.x : 1e5,
        abs(R.y) > 1e-5 ? 1.0 / R.y : 1e5,
        abs(R.z) > 1e-5 ? 1.0 / R.z : 1e5);
    vec3 t1 = (bmax - pos) * inv_r;
    vec3 t2 = (bmin - pos) * inv_r;
    vec3 tmax = max(t1, t2);
    float t = min(tmax.x, min(tmax.y, tmax.z));
    if (t <= 0.0) return R;
    vec3 hit = pos + R * t;
    vec3 corr = hit - center;
    float l2 = dot(corr, corr);
    return (l2 > 1e-6) ? corr * inversesqrt(l2) : R;
}
vec3 pbr_eval_probes(vec3 pos, vec3 R, out float probe_weight) {
    probe_weight = 0.0;
    int cnt = min(int(pbr_probes.header.x + 0.5), 32);
    if (cnt <= 0 || r10_pbr2.z < 0.5) return vec3(0.0);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int i = 0; i < cnt; ++i) {
        vec3 c = pbr_probes.probes[i].center_radius.xyz;
        float rad = max(pbr_probes.probes[i].center_radius.w, 16.0);
        float d = length(pos - c);
        if (d >= rad * 1.6) continue;
        float w = clamp(1.0 - d / (rad * 1.6), 0.0, 1.0);
        w = w * w;
        vec3 rp = pbr_box_parallax_dir(pos, R, pbr_probes.probes[i].mins_weight.xyz,
                                       pbr_probes.probes[i].maxs_pad.xyz, c);
        vec3 sq = rp * rp;
        vec3 col = sq.x * (rp.x >= 0.0 ? pbr_probes.probes[i].faces[0].rgb : pbr_probes.probes[i].faces[1].rgb)
                 + sq.y * (rp.y >= 0.0 ? pbr_probes.probes[i].faces[2].rgb : pbr_probes.probes[i].faces[3].rgb)
                 + sq.z * (rp.z >= 0.0 ? pbr_probes.probes[i].faces[4].rgb : pbr_probes.probes[i].faces[5].rgb);
        sum += col * w;
        wsum += w;
    }
    probe_weight = clamp(wsum, 0.0, 1.0);
    return (wsum > 1e-4) ? (sum / wsum) : vec3(0.0);
}
#endif

#ifdef VK_WORLD_LIQUID
void eval_liquid_wave_field(vec3 wp, vec3 ng, float time_sec, float freq, float speed,
                            int kind, out vec2 wave_2d, out vec3 wave_grad, out float wave_h) {
    float kscale = (kind == 2) ? 0.80 : ((kind == 1) ? 0.72 : 1.00);
    float sscale = (kind == 2) ? 0.55 : ((kind == 1) ? 0.65 : 1.00);
    vec3 p = wp * (freq * kscale);
    float t = time_sec * speed * sscale;
    const vec3 k1 = vec3( 1.00,  0.37,  0.21);
    const vec3 k2 = vec3(-0.43,  1.00,  0.63);
    const vec3 k3 = vec3( 0.31, -1.00,  0.47);
    const vec3 k4 = vec3( 1.00,  0.79, -0.28);
    const vec3 k5 = vec3(-1.85, -1.25,  0.73);
    const vec3 k6 = vec3( 2.45, -1.95,  0.55);
    float ph1 = dot(p, k1) + t * 1.15;
    float ph2 = dot(p, k2) + t * 1.83;
    float ph3 = dot(p, k3) + t * 1.41;
    float ph4 = dot(p, k4) + t * 2.27;
    float ph5 = dot(p, k5) + t * 3.17;
    float ph6 = dot(p, k6) - t * 3.91;
    float s1 = sin(ph1), s2 = sin(ph2), s3 = sin(ph3), s4 = sin(ph4);
    float c1 = cos(ph1), c2 = cos(ph2), c3 = cos(ph3), c4 = cos(ph4);
    float c5 = cos(ph5), c6 = cos(ph6);
    wave_2d = vec2(s1 + 0.5 * s2, s3 + 0.5 * s4) * (1.0 / 1.5);
    wave_h = (s1 + 0.60 * s2 + 0.50 * s3 + 0.30 * s4) * (1.0 / 2.40);
    vec3 g = k1 * c1 + k2 * (0.58 * c2) + k3 * (0.85 * c3) + k4 * (0.48 * c4) +
             k5 * (0.20 * c5) + k6 * (0.14 * c6);
    wave_grad = (g - ng * dot(g, ng)) * (1.0 / 1.45);
}

#ifndef VK_WORLD_NO_DISCARD
float liquid_linearize_depth(float z_near, float z_far, float raw_depth) {
    float z_ndc = raw_depth * 2.0 - 1.0;
    return (2.0 * z_near * z_far) / max(z_far + z_near - z_ndc * (z_far - z_near), 1e-5);
}

vec2 liquid_valid_refract_uv(vec2 base_uv, vec2 ofs, float water_d, float base_thick,
                             float z_near, float z_far, out float sample_thick) {
    vec2 uv = clamp(base_uv + ofs, liquid_bounds.xy, liquid_bounds.zw);
    sample_thick = base_thick;
    if (liquid_flags.x > 0.5) {
        float sd = liquid_linearize_depth(z_near, z_far, texture(liquid_depth_sampler, uv).r);
        if (sd < water_d - 1.5) {
            return base_uv;
        }
        sample_thick = max(sd - water_d, 0.0);
    }
    return uv;
}
#endif
#endif

void main() {
    vec2 uv = retro_resolve_uv(in_uv, in_uv_affine, shadow_glowmap_tuning.w);
    bool is_warp = (in_flags & VK_WORLD_VERTEX_WARP) != 0u;
#ifdef VK_WORLD_PBR_ENABLED
    float pbr_pom_shadow = 1.0;
    bool pbr_on = false;
    int pbr_mat_mask = 0;
    float pbr_f0_dielectric = 0.04;
    float pbr_mat_sss_s = 0.0;
    vec3  pbr_mat_sss_c = vec3(1.0, 0.35, 0.22);
    float pbr_mat_cc_s = 0.0;
    float pbr_mat_cc_r = 0.12;
    float pbr_mat_wet_s = 1.0;
    vec3 pbr_ng = (dot(in_normal, in_normal) > 1e-6) ? normalize(in_normal) : vec3(0.0, 0.0, 1.0);
    vec3 pbr_v = normalize(view_origin.xyz - in_world_pos);
    mat3 pbr_tbn = mat3(1.0);
    vec4 pbr_orm_raw = vec4(1.0, 0.85, 0.0, 0.0);
    if (r10_pbr.x > 0.5 && (in_flags & VK_WORLD_VERTEX_LIGHTMAPPED) != 0u &&
        (in_flags & VK_WORLD_VERTEX_SKY) == 0u && !is_warp) {
        pbr_orm_raw = texture(orm_sampler, uv);
        int ext_idx = clamp(int(pbr_orm_raw.a * 255.0 + 0.5), 0, 255);
        if (ext_idx > 0) {
            pbr_ext_mat_t em = pbr_probes.ext_mats[ext_idx];
            pbr_mat_mask = int(em.p2.x + 0.5);
            pbr_f0_dielectric = clamp(em.p0.x, 0.02, 0.25);
            pbr_mat_sss_s = clamp(em.p0.y, 0.0, 1.0);
            pbr_mat_cc_s  = clamp(em.p0.z, 0.0, 1.0);
            pbr_mat_cc_r  = clamp(em.p0.w, 0.04, 1.0);
            pbr_mat_sss_c = clamp(em.p1.rgb, vec3(0.0), vec3(1.0));
            pbr_mat_wet_s = clamp(em.p1.w, 0.0, 2.0);
        }
        pbr_on = ((pbr_mat_mask & 8) != 0);
        if (pbr_on) {
            pbr_tbn = pbr_cotangent_frame(pbr_ng, in_world_pos, uv);
            if (r10_pbr.w > 0.5 && (pbr_mat_mask & 4) != 0) {
                float pbr_cam_d = length(view_origin.xyz - in_world_pos);
                float pbr_fade = 1.0 - smoothstep(96.0, 320.0, pbr_cam_d);
                if (pbr_fade > 0.01) {
                    vec3 v_ts = transpose(pbr_tbn) * pbr_v;
                    uv = pbr_parallax_uv(uv, dFdx(uv), dFdy(uv), v_ts, r10_pbr2.x * pbr_fade,
                                         int(r10_pbr.w + 0.5), pbr_pom_shadow);
                    pbr_orm_raw = texture(orm_sampler, uv);
                }
            }
        }
    }
#endif
#ifdef VK_WORLD_LIQUID
    if (in_effects_enabled != 0u && is_warp) {
        // Keep turbulent warp per-fragment, as in the OpenGL shader. Doing
        // this in the vertex stage flattens the sine wave over large faces.
        vec2 warp_ofs = 0.0625 * sin(uv.yx * 4.0 + in_time);
        if (present_world.w > 0.5) {
            for (int ri = 0; ri < 4; ++ri) {
                if (ripple_params[ri].w > 0.5) {
                    float dz = abs(in_world_pos.z - ripple_pos[ri].z);
                    float z_atten = exp(-dz * (1.0 / 48.0));
                    vec2 dxy = in_world_pos.xy - ripple_pos[ri].xy;
                    float rdist = length(dxy);
                    float age = ripple_pos[ri].w;
                    float rad = max(ripple_params[ri].x, 4.0);
                    float ring = age * rad * 1.15;
                    float env = exp(-abs(rdist - ring) / max(rad * 0.28, 8.0)) *
                                max(1.0 - age * ripple_params[ri].z, 0.0) * z_atten;
                    float wave = sin((rdist - ring) * 0.22) * env * ripple_params[ri].y;
                    vec2 rdir = dxy / max(rdist, 1.0);
                    warp_ofs += rdir * (wave * 0.055);
                }
            }
        }
        uv += warp_ofs;
    }
#elif defined(VK_WORLD_ANIMATED)
    if (in_effects_enabled != 0u && is_warp) {
        uv += 0.0625 * sin(uv.yx * 4.0 + in_time);
    }
#endif
    vec4 base = VK_SAMPLE_DIFFUSE(uv);
    float ssr_mat_weight = 0.0;
#ifdef VK_WORLD_LIGHTMAP_DEBUG
    // r_lightmap mirrors OpenGL's diagnostic view: render the combined
    // authored lightmap on a white base without material emission or scene
    // intensity changing the sampled values.
    base = vec4(1.0);
#endif
#if !defined(VK_WORLD_NO_DISCARD) && !defined(VK_WORLD_LIQUID)
    if ((in_flags & VK_WORLD_VERTEX_ALPHATEST) != 0u && base.a <= 0.666) {
        discard;
    }
#endif

#ifdef VK_WORLD_BLOOM_EXTRACT
    // OpenGL's bloom MRT stores authored wall emission separately from the
    // ordinary scene: diffuse RGB multiplied by the glow-map alpha, before
    // lightmaps, dynamic lighting, modulation, or scene thresholding.  Keep
    // that contract in a bloom-only native pass so the standard scene pass
    // never pays for another color attachment.
    float glow_alpha = 0.0;
    if ((in_flags & VK_WORLD_VERTEX_GLOWMAP) != 0u) {
        glow_alpha = texture(glow_sampler, uv).a * shadow_glowmap_tuning.x;
        if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
            glow_alpha *= max(shadow_moment_tuning.z, 1.0);
        }
    }
    vec3 emission = base.rgb * glow_alpha;
    apply_fog_attenuation(emission);
    out_color = vec4(emission, base.a);
    return;
#endif

    // shadow_moment_tuning.w carries the global r_fullbright state. Keep the
    // authored per-surface fullbright flag in the same branch so runtime cvar
    // changes do not require rebuilding or re-uploading the static world.
    bool fullbright = shadow_moment_tuning.w > 0.5 ||
                      (in_flags & VK_WORLD_VERTEX_FULLBRIGHT) != 0u;
    bool lightmapped = (in_flags & VK_WORLD_VERTEX_LIGHTMAPPED) != 0u &&
                       (!is_warp || liquid_flags.y > 0.5);
    float glow_sample = 0.0;
    bool has_glowmap = false;
    vec3 lighting = vec3(1.0);
    // Match GL: shadows, dynamic lights, brightness add and modulate apply
    // only to lightmapped surfaces; unlit faces (classic warp water, sky, or
    // fullbright) skip the lightmap fetch and receiver lighting entirely.
    // Lightmap atlas alpha is always 1.0. shadow_dlight_count.y/z carry
    // gl_modulate*gl_modulate_world and gl_brightness.
    if (!fullbright && lightmapped) {
        vec4 lm_sample = texture(lm_sampler, in_lm_uv);
        lighting = lm_sample.rgb;
        float r11_glow_mask = 0.0;
        if ((in_flags & VK_WORLD_VERTEX_GLOWMAP) != 0u) {
#ifndef VK_WORLD_LIGHTMAP_DEBUG
            // GL's wall glow map uses alpha, not RGB, to raise the authored
            // lightmap toward white before dynamic lighting/modulate is applied.
            glow_sample = VK_SAMPLE_GLOW(uv).a;
            has_glowmap = true;
            float glow_scale = shadow_glowmap_tuning.x;
            if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
                glow_scale *= max(shadow_moment_tuning.z, 1.0);
            }
            r11_glow_mask = clamp(glow_sample * glow_scale, 0.0, 1.0);
            lighting = mix(lighting, vec3(1.0), glow_sample * glow_scale);
#endif
        }
        vec3 normal = normalize(in_normal);
#ifdef VK_WORLD_PBR_ENABLED
        vec3 pbr_N = normal;
        float pbr_ao = 1.0;
        float pbr_rough = 0.85;
        float pbr_metal = 0.0;
        vec3 pbr_albedo_lin = vec3(0.0);
        vec3 pbr_f0 = vec3(0.04);
        vec2 pbr_dfg = vec2(0.0, 1.0);
        vec3 pbr_k_ms = vec3(1.0);
        float pbr_sun_vis = 1.0;
        bool pbr_scene_lin = (present_world.x > 0.5);
        g_pbr_spec_active = false;
        g_pbr_dlight_spec = vec3(0.0);
        if (pbr_on) {
            if ((pbr_mat_mask & 2) != 0) {
                pbr_ao = clamp(pbr_orm_raw.r, 0.0, 1.0);
                pbr_rough = clamp(pbr_orm_raw.g, 0.05, 1.0);
                pbr_metal = clamp(pbr_orm_raw.b, 0.0, 1.0);
            }
            if ((pbr_mat_mask & 1) != 0) {
                vec3 ts_n = texture(normal_sampler, uv).xyz * 2.0 - 1.0;
                float raw_len = length(ts_n);
                ts_n.xy *= r10_pbr.y;
                ts_n.z = sqrt(max(1.0 - dot(ts_n.xy, ts_n.xy), 0.01));
                pbr_N = normalize(pbr_tbn * ts_n);
                if (r10_pbr2.y > 0.5 && raw_len < 0.995) {
                    float tok = clamp((1.0 - raw_len) / max(raw_len, 0.1), 0.0, 0.35);
                    pbr_rough = sqrt(clamp(pbr_rough * pbr_rough + tok, 0.0025, 1.0));
                }
            }
            if (r10_pbr2.y > 0.5) {
                vec3 dndu = dFdx(pbr_N);
                vec3 dndv = dFdy(pbr_N);
                float geom_var = min(2.0 * max(dot(dndu, dndu), dot(dndv, dndv)), 0.18);
                pbr_rough = sqrt(clamp(pbr_rough * pbr_rough + geom_var, 0.0025, 1.0));
            }
            normal = pbr_N;
            pbr_albedo_lin = pbr_scene_lin ? max(base.rgb, vec3(0.0)) : pbr_srgb_to_lin(base.rgb);
            pbr_f0 = mix(vec3(pbr_f0_dielectric), pbr_albedo_lin, pbr_metal);
            float ndv0 = clamp(dot(pbr_N, pbr_v), 1e-4, 1.0);
            pbr_dfg = texture(pbr_brdf_lut, vec2(ndv0, pbr_rough)).rg;
            float e_ss0 = max(pbr_dfg.x + pbr_dfg.y, 0.05);
            pbr_k_ms = vec3(1.0) + pbr_f0 * (1.0 / e_ss0 - 1.0);
            g_pbr_spec_active = true;
            g_pbr_V = pbr_v;
            g_pbr_f0 = pbr_f0;
            g_pbr_rough = pbr_rough;
            g_pbr_k_ms = pbr_k_ms;
        }
#endif
        if (r11_lighting.x < 0.5) {
            if (shadow_sun.y > 0.5) {
                float sky_exp = clamp(lm_sample.a, 0.0, 1.0);
                float sun_ndotl = max(dot(normal, -r11_sun_dir.xyz), 0.0);
                if (sky_exp > 0.02 && sun_ndotl > 0.01) {
                    float sun_vis = shadow_sun_factor(in_world_pos, normal);
                    float shadow_floor = (shadow_sun.z > 0.05) ? clamp(shadow_sun.z, 0.24, 0.75) : 0.42;
                    float sun_ref = (shadow_sun.w > 0.05) ? clamp(shadow_sun.w, 0.25, 1.50) : 0.72;
                    float lm_luma = dot(lighting, vec3(0.2126, 0.7152, 0.0722));
                    float hemi_scale = mix(0.68, 1.0, clamp(normal.z * 0.5 + 0.5, 0.0, 1.0));
                    float amb_luma = sun_ref * shadow_floor * hemi_scale;
                    float excess = clamp((lm_luma - amb_luma * 0.85) / max(lm_luma, 0.001), 0.0, 1.0 - shadow_floor);
                    float sun_share = smoothstep(0.02, 0.40, sky_exp) * smoothstep(0.01, 0.28, sun_ndotl) * excess;
                    vec3 shadowed_lm = lighting * (1.0 - sun_share);
                    lighting = mix(shadowed_lm, lighting, sun_vis);
                }
            }
            lighting += calc_dynamic_lights(in_world_pos, normal);
        } else {
            float sky_exp = clamp(lm_sample.a, 0.0, 1.0);
            float direct_scale = max(r11_lighting.w, 0.05);
            float gi_strength = max(r11_lighting.z, 0.0);
            float sun_int = r11_sun_color.a;
            float shadow_floor = (shadow_sun.z > 0.05) ? clamp(shadow_sun.z, 0.24, 0.75) : 0.42;
            float sun_ref = (shadow_sun.w > 0.05) ? clamp(shadow_sun.w, 0.25, 1.50) : 0.72;
            vec3 local_direct = calc_dynamic_lights(in_world_pos, normal) * direct_scale;
            vec4 gi_sample = (r11_lighting.y > 0.5) ? r11_sample_gi_grid(in_world_pos) : vec4(0.0);
            float hemi = 0.5 + 0.5 * normal.z;
            if (r11_lighting.x < 1.5) {
                vec3 lm_base = lighting;
                if (sun_int > 0.001 && sky_exp > 0.02) {
                    float sun_ndotl = max(dot(normal, -r11_sun_dir.xyz), 0.0);
                    float sky_mask = smoothstep(0.02, 0.45, sky_exp);
                    float sun_facing = smoothstep(0.01, 0.28, sun_ndotl);
                    float lm_luma = dot(lm_base, vec3(0.2126, 0.7152, 0.0722));
                    float hemi_scale = mix(0.68, 1.0, clamp(normal.z * 0.5 + 0.5, 0.0, 1.0));
                    float amb_luma = sun_ref * shadow_floor * hemi_scale;
                    float excess = clamp((lm_luma - amb_luma * 0.85) / max(lm_luma, 0.001), 0.0, 1.0 - shadow_floor);
                    float sun_share = sky_mask * sun_facing * excess;
                    float sun_vis = (sun_ndotl > 0.001) ? shadow_sun_factor(in_world_pos, normal) : 0.0;
#ifdef VK_WORLD_PBR_ENABLED
                    pbr_sun_vis = sun_vis;
#endif
                    vec3 lm_ambient = lm_base * (1.0 - sun_share);
                    vec3 baked_sun = lm_base * sun_share;
                    vec3 analytic_sun = r11_sun_color.rgb *
                                        (sun_ref * (1.0 - shadow_floor) * sun_int * direct_scale * sky_mask * sun_ndotl);
                    vec3 sun_direct = mix(baked_sun, analytic_sun, 0.35) * sun_vis;
                    vec3 gi_fill = (r11_lighting.y > 0.5)
                        ? (gi_sample.rgb * (0.06 * sky_mask * gi_strength))
                        : vec3(0.0);
                    lm_base = lm_ambient + sun_direct + gi_fill;
                }
                lighting = lm_base + local_direct;
            } else {
                vec3 sun_direct = vec3(0.0);
                if (sky_exp > 0.004 && sun_int > 0.001) {
                    float sun_ndotl = max(dot(normal, -r11_sun_dir.xyz), 0.0);
                    if (sun_ndotl > 0.001) {
                        float sun_vis = shadow_sun_factor(in_world_pos, normal);
#ifdef VK_WORLD_PBR_ENABLED
                        pbr_sun_vis = sun_vis;
#endif
                        float rt_gain = clamp(sun_ref * 1.25, 0.75, 1.35);
                        sun_direct = r11_sun_color.rgb *
                                     (sun_int * rt_gain * direct_scale * sky_exp * sun_ndotl * sun_vis);
                    }
                }
                vec3 base_indirect = (r11_lighting.y > 0.5)
                    ? (lighting * mix(0.24, 0.14, sky_exp))
                    : (lighting * 0.12);
                vec3 sky_fill = r11_sky_ambient.rgb *
                                (0.28 * max(sky_exp, gi_sample.a * 0.45) * mix(0.45, 1.0, hemi));
                vec3 gi_indirect = (r11_lighting.y > 0.5)
                    ? ((gi_sample.rgb * 0.34 + sky_fill) * gi_strength)
                    : vec3(0.0);
                lighting = base_indirect + gi_indirect + sun_direct + local_direct;
            }
            if (r11_glow_mask > 0.001) {
                lighting = max(lighting, vec3(r11_glow_mask));
            }
        }
        if (present_world.x > 0.5 && present_world.y < 0.5) {
            vec3 lm_s = max(lighting, vec3(0.0));
            bvec3 lm_lo = lessThanEqual(lm_s, vec3(0.04045));
            lighting = mix(pow((lm_s + vec3(0.055)) / 1.055, vec3(2.4)),
                           lm_s / 12.92, lm_lo);
        }
        lighting = max((lighting + vec3(shadow_dlight_count.z)) *
                       max(shadow_dlight_count.y, 0.0), vec3(0.0));
#ifdef VK_WORLD_PBR_ENABLED
        if (pbr_on) {
            vec3 albedo_lin = pbr_albedo_lin;
            vec3 lm_lin = pbr_scene_lin ? lighting : pbr_srgb_to_lin(lighting);
            float pbr_sss_s = (r16_pbr_ext.x > 0.5) ? pbr_mat_sss_s : 0.0;
            float pbr_cc_s  = (r16_pbr_ext.y > 0.5) ? pbr_mat_cc_s : 0.0;
            float pbr_cc_r  = pbr_mat_cc_r;
            if (r16_pbr_ext.z > 0.001 && lm_sample.a > 0.02 && pbr_mat_wet_s > 0.001) {
                float pbr_wet = clamp(smoothstep(0.02, 0.40, lm_sample.a) * r16_pbr_ext.z * pbr_mat_wet_s, 0.0, 1.0);
                albedo_lin *= mix(1.0, mix(0.58, 0.85, pbr_metal), pbr_wet);
                pbr_rough = mix(pbr_rough, min(pbr_rough, 0.14), pbr_wet);
                pbr_cc_s = max(pbr_cc_s, pbr_wet * 0.72 * (1.0 - pbr_metal * 0.5));
                pbr_cc_r = mix(pbr_cc_r, 0.06, pbr_wet);
                pbr_N = pbr_rain_ripple_normal(in_world_pos, pbr_N, pbr_ng, pbr_wet, r16_pbr_ext.w);
            }
            float ndv = clamp(dot(pbr_N, pbr_v), 1e-4, 1.0);
            vec3 f0 = mix(vec3(pbr_f0_dielectric), albedo_lin, pbr_metal);
            vec3 diff_col = albedo_lin * (1.0 - pbr_metal);
            vec2 dfg = texture(pbr_brdf_lut, vec2(ndv, pbr_rough)).rg;
            float e_ss = max(dfg.x + dfg.y, 0.05);
            float e_ms = max(1.0 - e_ss, 0.0);
            vec3 f_avg = f0 + (vec3(1.0) - f0) * (1.0 / 21.0);
            vec3 f_ms = e_ss * f_avg / max(vec3(1.0) - f_avg * e_ms, vec3(1e-4));
            vec3 k_ms = vec3(1.0) + f0 * (1.0 / e_ss - 1.0);
            vec3 ao_mb = pbr_multi_bounce_ao(pbr_ao, albedo_lin);
            float spec_ao = pbr_specular_ao(ndv, pbr_ao, pbr_rough);
            vec3 R = reflect(-pbr_v, pbr_N);
            float horiz = clamp(1.0 + dot(R, pbr_ng), 0.0, 1.0);
            horiz *= horiz;
            vec3 dom_L;
            vec4 dlx = (pbr_probes.header.y > 0.5) ? texture(deluxe_sampler, in_lm_uv) : vec4(0.0);
            if (dlx.a > 0.5) {
                dom_L = normalize(dlx.rgb * 2.0 - 1.0);
            } else if (r11_lighting.x > 0.5 && r11_sun_color.a > 0.001 && lm_sample.a > 0.05) {
                dom_L = normalize(-r11_sun_dir.xyz);
            } else {
                dom_L = normalize(pbr_ng * 0.65 + vec3(0.25, 0.15, 0.70));
            }
            float ng_l = max(dot(pbr_ng, dom_L), 0.25);
            float n_l = max(dot(pbr_N, dom_L), 0.0);
            float relief = mix(1.0, clamp(n_l / ng_l, 0.35, 1.55), 0.65);
            vec3 indirect_diff = diff_col * lm_lin * ao_mb * relief * pbr_pom_shadow;
            vec3 dom_spec = lm_lin * pbr_eval_direct_spec(pbr_N, pbr_v, dom_L, f0, pbr_rough, k_ms) *
                            (1.15 * spec_ao * pbr_pom_shadow);
            vec3 direct_spec = g_pbr_dlight_spec * (max(shadow_dlight_count.y, 0.0) * spec_ao * pbr_pom_shadow);
            if (r11_lighting.x > 0.5 && r11_sun_color.a > 0.001 && lm_sample.a > 0.004) {
                vec3 sL = normalize(-r11_sun_dir.xyz);
                direct_spec += r11_sun_color.rgb * (r11_sun_color.a * lm_sample.a * pbr_sun_vis * max(shadow_dlight_count.y, 0.0)) *
                               pbr_eval_direct_spec(pbr_N, pbr_v, sL, f0, pbr_rough, k_ms) * spec_ao;
            }
            vec3 sky_env = pbr_sample_sky_ibl(R, pbr_rough);
            float pw = 0.0;
            vec3 probe_env = pbr_eval_probes(in_world_pos, R, pw);
            float lm_luma = max(dot(lm_lin, vec3(0.2126, 0.7152, 0.0722)), 0.02);
            vec3 env_spec = mix(sky_env * clamp(lm_luma * 1.15, 0.08, 2.0), probe_env, pw * 0.75);
            vec3 ibl_spec = env_spec * (f0 * dfg.x + vec3(dfg.y) + f_ms * e_ms) *
                            (r10_pbr.z * spec_ao * horiz);
            vec3 sss_add = (pbr_sss_s > 0.001)
                               ? (lm_lin * pbr_eval_sss(pbr_N, pbr_v, dom_L, albedo_lin, pbr_metal, pbr_sss_s, pbr_mat_sss_c) * ao_mb)
                               : vec3(0.0);
            vec3 lit_lin = indirect_diff + sss_add + dom_spec + direct_spec + ibl_spec;
            if (pbr_cc_s > 0.001) {
                float fc_dom = 0.0;
                float cc_dom = pbr_eval_clearcoat_spec(pbr_N, pbr_v, dom_L, pbr_cc_s, pbr_cc_r, fc_dom);
                vec2 dfg_cc = texture(pbr_brdf_lut, vec2(ndv, pbr_cc_r)).rg;
                float fc_ibl = pbr_cc_s * (0.04 + 0.96 * pow(1.0 - ndv, 5.0));
                vec3 cc_env = mix(pbr_sample_sky_ibl(R, pbr_cc_r) * clamp(lm_luma * 1.15, 0.08, 2.0), probe_env, pw * 0.65);
                vec3 cc_ibl = cc_env * (0.04 * dfg_cc.x + dfg_cc.y) * (pbr_cc_s * r10_pbr.z * spec_ao * horiz);
                lit_lin = lit_lin * (1.0 - max(fc_dom, fc_ibl)) + lm_lin * (cc_dom * spec_ao) + cc_ibl;
            }
            if (r14_ssr.x > 0.5) {
                float ssr_max_r = clamp(r14_ssr.y, 0.05, 0.95);
                float ssr_base_w = 1.0 - smoothstep(ssr_max_r * 0.55, ssr_max_r, pbr_rough);
                float ssr_f0 = max(dot(f0, vec3(0.3333)), 0.04);
                float ssr_fres = ssr_f0 + (1.0 - ssr_f0) * pow(1.0 - ndv, 5.0);
                float ssr_cc_w = (pbr_cc_s > 0.001)
                    ? (pbr_cc_s * (1.0 - smoothstep(ssr_max_r * 0.55, ssr_max_r, pbr_cc_r)) *
                       (0.04 + 0.96 * pow(1.0 - ndv, 5.0)))
                    : 0.0;
                ssr_mat_weight = clamp(max(ssr_base_w * ssr_fres * (0.45 + 0.55 * pbr_metal), ssr_cc_w) * spec_ao, 0.0, 0.85);
            }
            int dbg = int(r10_pbr2.w + 0.5);
            if (dbg == 1)      lit_lin = albedo_lin;
            else if (dbg == 2) lit_lin = pbr_N * 0.5 + 0.5;
            else if (dbg == 3) lit_lin = vec3(pbr_rough);
            else if (dbg == 4) lit_lin = vec3(pbr_metal);
            else if (dbg == 5) lit_lin = vec3(pbr_ao);
            else if (dbg == 6) lit_lin = ibl_spec;
            base.rgb = (pbr_scene_lin || dbg == 2 || dbg == 3 || dbg == 4 || dbg == 5)
                           ? lit_lin : pbr_lin_to_srgb(lit_lin);
            lighting = vec3(1.0);
        }
#endif
    }
    vec4 color = base * vec4(lighting, 1.0) * in_color;
#ifndef VK_WORLD_LIGHTMAP_DEBUG
    if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
        color.rgb *= max(shadow_moment_tuning.z, 1.0);
    }
#ifndef VK_WORLD_LIQUID
    if (fx_params.x > 0.001 && (in_flags & VK_WORLD_VERTEX_UNDERWATER) != 0u) {
        vec2 cp = in_world_pos.xy * 0.036 + vec2(in_world_pos.z * 0.014, -in_world_pos.z * 0.011);
        float ct = fx_params.y * 1.25;
        float a1 = sin(cp.x * 2.1 + ct + sin(cp.y * 1.7 - ct * 0.72));
        float b1 = cos(cp.y * 2.3 - ct * 0.81 + cos(cp.x * 1.9 + ct * 0.63));
        float a2 = sin((cp.x - cp.y) * 1.85 - ct * 0.93 + cos((cp.x + cp.y) * 1.55 + ct * 0.55));
        float r_f = pow(clamp(1.0 - abs(a1 * 0.62 + b1 * 0.38 + a2 * 0.25), 0.0, 1.0), 4.0);
        float g_f = pow(clamp(1.0 - abs(sin((cp.x + 0.08) * 2.1 + ct + sin(cp.y * 1.7 - ct * 0.72)) * 0.62 + b1 * 0.38 + a2 * 0.25), 0.0, 1.0), 4.0);
        float b_f = pow(clamp(1.0 - abs(sin((cp.x - 0.08) * 2.1 + ct + sin((cp.y + 0.06) * 1.7 - ct * 0.72)) * 0.62 + b1 * 0.38 + a2 * 0.25), 0.0, 1.0), 4.0);
        vec3 cpat = vec3(r_f, g_f, b_f);
        vec3 wn = normalize(in_normal);
        float up_w = mix(0.40, 1.0, smoothstep(-0.25, 0.85, wn.z));
        float cam_dist = length(view_origin.xyz - in_world_pos);
        float dist_fade = clamp(1.0 - cam_dist * (1.0 / 1200.0), 0.18, 1.0);
        color.rgb += color.rgb * cpat * vec3(0.85, 1.05, 1.20) *
                     (fx_params.x * 0.95 * up_w * dist_fade);
    }
#ifdef VK_WORLD_ANIMATED
    if (abs(fx_params.w) > 0.001 &&
        (in_flags & VK_WORLD_VERTEX_REFLECT) != 0u) {
        vec4 rclip = reflect_vp * vec4(in_world_pos, 1.0);
        if (rclip.w > 0.001) {
            vec2 ruv = (rclip.xy / rclip.w) * 0.5 + 0.5;
            ruv.y = 1.0 - ruv.y;
            if (fx_params.w > 0.0) {
                vec2 ripple = vec2(sin(in_world_pos.y * 0.045 + fx_params.y * 2.2),
                                   cos(in_world_pos.x * 0.045 - fx_params.y * 1.9)) * 0.012;
                vec3 vdir = normalize(view_origin.xyz - in_world_pos);
                vec3 wn = normalize(in_normal);
                float ndv = clamp(abs(dot(wn, vdir)), 0.0, 1.0);
                ruv = clamp(ruv + ripple, vec2(0.004), vec2(0.996));
                vec3 refl = texture(reflect_sampler, ruv).rgb;
                float fresnel = mix(0.14, 0.82, pow(1.0 - ndv, 3.5)) * clamp(fx_params.w, 0.0, 1.0);
                color.rgb = mix(color.rgb, refl, fresnel);
            } else {
                ruv = clamp(ruv, vec2(0.002), vec2(0.998));
                vec3 refl = texture(reflect_sampler, ruv).rgb;
                color.rgb = mix(color.rgb, refl, clamp(-fx_params.w, 0.0, 1.0));
            }
        }
    }
#endif
#endif
#endif
    float orig_alpha = color.a;
    float fog_atten = apply_fog(color.rgb, (in_flags & VK_WORLD_VERTEX_SKY) != 0u);
#if defined(VK_WORLD_LIQUID) && !defined(VK_WORLD_LIGHTMAP_DEBUG)
    // Localized tail-end liquid wave/optics/refraction evaluation: zero live
    // liquid registers span the PBR, shadow, dlight, or GI blocks above.
    if (is_warp && in_effects_enabled != 0u) {
        int liq_kind = ((in_flags & VK_WORLD_VERTEX_LIQUID_LAVA) != 0u)
            ? 2 : (((in_flags & VK_WORLD_VERTEX_LIQUID_SLIME) != 0u) ? 1 : 0);
        vec3 liq_ng = (dot(in_normal, in_normal) > 1e-6) ? normalize(in_normal) : vec3(0.0, 0.0, 1.0);
        vec3 liq_wp = in_world_pos;
        if ((in_flags & VK_WORLD_VERTEX_FLOWING) != 0u && liquid_surface.y > 0.001) {
            vec3 dPdx = dFdx(in_world_pos);
            vec3 dPdy = dFdy(in_world_pos);
            vec2 dTdx = dFdx(in_uv);
            vec2 dTdy = dFdy(in_uv);
            float fdet = dTdx.x * dTdy.y - dTdx.y * dTdy.x;
            float fsign = (fdet >= 0.0) ? 1.0 : -1.0;
            vec3 fdir = ((in_flags & VK_WORLD_VERTEX_SCROLL_Y) != 0u)
                ? (dPdy * dTdx.x - dPdx * dTdy.x) * fsign
                : (dPdx * dTdy.y - dPdy * dTdx.y) * fsign;
            float flen2 = dot(fdir, fdir);
            vec3 flow_vec = (flen2 > 1e-8)
                ? (fdir * inversesqrt(flen2))
                : ((abs(liq_ng.z) < 0.5) ? vec3(0.0, 0.0, -1.0) : vec3(1.0, 0.0, 0.0));
            if ((in_flags & VK_WORLD_VERTEX_SCROLL_FLIP) != 0u) {
                flow_vec = -flow_vec;
            }
            liq_wp -= flow_vec * (32.0 * liquid_surface.y * liquid_wave.x);
        }
        vec2 liq_wave_2d;
        vec3 liq_wave_grad;
        float liq_wave_h = 0.0;
        eval_liquid_wave_field(liq_wp, liq_ng, liquid_wave.x, liquid_wave.z,
                               liquid_wave.w, liq_kind, liq_wave_2d, liq_wave_grad, liq_wave_h);
        float liq_spec = 0.0;
        if (present_world.w > 0.5) {
            for (int ri = 0; ri < 4; ++ri) {
                if (ripple_params[ri].w > 0.5) {
                    float dz = abs(in_world_pos.z - ripple_pos[ri].z);
                    float z_atten = exp(-dz * (1.0 / 48.0));
                    vec2 dxy = in_world_pos.xy - ripple_pos[ri].xy;
                    float rdist = length(dxy);
                    float age = ripple_pos[ri].w;
                    float rad = max(ripple_params[ri].x, 4.0);
                    float ring = age * rad * 1.15;
                    float env = exp(-abs(rdist - ring) / max(rad * 0.28, 8.0)) *
                                max(1.0 - age * ripple_params[ri].z, 0.0) * z_atten;
                    float wave = sin((rdist - ring) * 0.22) * env * ripple_params[ri].y;
                    float slope = cos((rdist - ring) * 0.22) * env * ripple_params[ri].y;
                    vec2 rdir = dxy / max(rdist, 1.0);
                    vec3 rg3 = vec3(rdir * (slope * 1.35), 0.0);
                    liq_wave_grad += rg3 - liq_ng * dot(rg3, liq_ng);
                    liq_spec += max(wave, 0.0) * 0.55;
                }
            }
        }
        float liq_nscale = (liq_kind == 2) ? 0.48 : ((liq_kind == 1) ? 0.36 : 0.44);
        vec3 liq_N = normalize(liq_ng - liq_wave_grad * liq_nscale);
        float liq_luma = max(dot(color.rgb, vec3(0.2126, 0.7152, 0.0722)), 0.02);
        vec3 liq_V = normalize(view_origin.xyz - in_world_pos);
        vec3 liq_Nf = (dot(liq_N, liq_V) >= 0.0) ? liq_N : -liq_N;
        float liq_ndv = clamp(dot(liq_Nf, liq_V), 0.0, 1.0);
        bool liq_exit_to_air = (fx_params.z > 0.5) || (liq_ng.z < -0.25 && liq_V.z < 0.0);

        // Surface specular/glint/ripple highlight & Fresnel reflection layer
        vec3 surf_add = vec3(0.0);
        vec3 surf_refl_col = vec3(0.0);
        float surf_refl_w = 0.0;
        if (fx_params.w > 0.001) {
            vec4 rclip = reflect_vp * vec4(in_world_pos, 1.0);
            if (rclip.w > 0.001) {
                vec2 ruv = (rclip.xy / rclip.w) * 0.5 + 0.5;
                ruv.y = 1.0 - ruv.y;
                vec2 ripple = vec2(dot(liq_wave_grad, liquid_view_right.xyz),
                                   -dot(liq_wave_grad, liquid_view_up.xyz)) * 0.045;
                ruv = clamp(ruv + ripple, vec2(0.004), vec2(0.996));
                surf_refl_col = texture(reflect_sampler, ruv).rgb;
                surf_refl_w = mix(0.18, 0.86, pow(1.0 - liq_ndv, 3.2)) * clamp(fx_params.w, 0.0, 1.0);
            }
        }
        if (present_world.w > 0.5) {
            if (liq_spec > 0.001) {
                vec3 rip_tint = (liq_kind == 2) ? vec3(1.0, 0.52, 0.16)
                                                : ((liq_kind == 1) ? vec3(0.60, 1.0, 0.48) : vec3(0.88, 0.96, 1.0));
                float rip_lit = (liq_kind == 2) ? 1.0 : clamp(liq_luma * 1.75 + 0.10, 0.14, 1.45);
                surf_add += rip_tint * (clamp(liq_spec, 0.0, 0.85) * rip_lit);
            }
            if (liquid_optics.w > 0.001) {
                float f_str = liquid_optics.w;
                if (liq_kind == 2) {
                    float lava_crest = clamp(0.5 + 0.5 * liq_wave_h, 0.0, 1.0);
                    color.rgb *= mix(0.72, 1.24, lava_crest);
                    float ridge = pow(lava_crest, 2.2);
                    surf_add += vec3(1.0, 0.42, 0.06) * (ridge * 0.45 * f_str);
                } else {
                    vec3 dom_L = (r11_sun_color.a > 0.001)
                        ? normalize(-r11_sun_dir.xyz)
                        : normalize(vec3(0.28, 0.22, 0.93));
                    // Wave-slope relief and trough/crest shading so waves read clearly in every room
                    float slope_lit = 0.78 + 0.44 * clamp(dot(liq_Nf, dom_L), 0.0, 1.0);
                    float crest_lift = 1.0 + 0.16 * liq_wave_h;
                    color.rgb *= mix(1.0, slope_lit * crest_lift, clamp(f_str, 0.0, 1.2));

                    // Dual-lobe specular: directional sun/key glint + overhead ceiling-bounce wave sheen
                    vec3 liq_H = normalize(dom_L + liq_V);
                    vec3 ceil_L = normalize(vec3(-liq_V.x * 0.45, -liq_V.y * 0.45, 1.0));
                    vec3 ceil_H = normalize(ceil_L + liq_V);
                    float shininess = (liq_kind == 1) ? 42.0 : 84.0;
                    float glint_dir = pow(max(dot(liq_Nf, liq_H), 0.0), shininess);
                    float sheen_ceil = pow(max(dot(liq_Nf, ceil_H), 0.0), 18.0) * 0.28 +
                                       pow(max(dot(liq_Nf, ceil_H), 0.0), 72.0) * 0.48;
                    vec3 glint_col = (r11_sun_color.a > 0.001)
                        ? (r11_sun_color.rgb * clamp(r11_sun_color.a, 0.5, 2.0))
                        : ((liq_kind == 1) ? vec3(0.70, 1.0, 0.56) : vec3(0.92, 0.97, 1.0));
                    float lit_scale = clamp(liq_luma * 1.65 + 0.06, 0.08, 1.55);
                    surf_add += glint_col * ((glint_dir * 0.55 + sheen_ceil) * f_str * lit_scale);
                    if (surf_refl_w <= 0.001 && !liq_exit_to_air) {
                        float f0 = (liq_kind == 1) ? 0.05 : 0.035;
                        float schlick = f0 + (1.0 - f0) * pow(1.0 - liq_ndv, 3.6);
                        vec3 refl_R = reflect(-liq_V, liq_Nf);
                        float sky_h = clamp(refl_R.z * 0.6 + 0.45, 0.0, 1.0);
                        vec3 sky_tint = (dot(r11_sky_ambient.rgb, vec3(1.0)) > 0.05)
                            ? r11_sky_ambient.rgb
                            : ((liq_kind == 1) ? vec3(0.28, 0.44, 0.22) : vec3(0.42, 0.56, 0.68));
                        surf_refl_col = mix(color.rgb * 0.70, sky_tint * (lit_scale * 1.15), sky_h);
                        surf_refl_w = clamp(schlick * 0.58 * f_str, 0.0, 0.68);
                    }

                    // Dynamic light reflections across liquid wave slopes
                    int dl_n = min(int(shadow_dlight_count.x + 0.5), 8);
                    for (int di = 0; di < dl_n; ++di) {
                        vec4 dl_pr = light_table.lights[di].position_radius;
                        vec4 dl_ci = light_table.lights[di].color_intensity;
                        if (dl_ci.r < 0.0) {
                            continue;
                        }
                        vec3 dl_vec = dl_pr.xyz - in_world_pos;
                        float dl_r = max(dl_pr.w, 1.0);
                        float dl_d = length(dl_vec);
                        if (dl_d < dl_r) {
                            float dl_att = pow(1.0 - dl_d / dl_r, 2.0);
                            vec3 dl_L = dl_vec / max(dl_d, 1e-4);
                            vec3 dl_H = normalize(dl_L + liq_V);
                            float dl_sp = pow(max(dot(liq_Nf, dl_H), 0.0), 48.0);
                            surf_add += dl_ci.rgb * (dl_ci.a * dl_sp * dl_att * 0.85 * f_str);
                        }
                    }
                }
            }
        }

        bool did_refract = false;
#ifndef VK_WORLD_NO_DISCARD
        if (in_refraction_enabled != 0u && liquid_wave.y > 0.0) {
            did_refract = true;
            vec2 inv_sz = 1.0 / max(vec2(textureSize(refract_sampler, 0)), vec2(1.0));
            vec2 base_tc = clamp(gl_FragCoord.xy * inv_sz,
                                 liquid_bounds.xy, liquid_bounds.zw);
            float z_near = max(depth_fade_params.y, 0.5);
            float z_far = max(liquid_flags.z, z_near + 16.0);
            float water_d = liquid_linearize_depth(z_near, z_far, gl_FragCoord.z);
            float base_thick = 64.0;
            float shore_damp = 1.0;
            if (liquid_flags.x > 0.5) {
                float base_sd = liquid_linearize_depth(z_near, z_far,
                                                       texture(liquid_depth_sampler, base_tc).r);
                base_thick = max(base_sd - water_d, 0.0);
                shore_damp = smoothstep(0.0, 6.0, base_thick);
            }

            vec3 t_right = liquid_view_right.xyz - liq_ng * dot(liquid_view_right.xyz, liq_ng);
            vec3 t_up    = liquid_view_up.xyz    - liq_ng * dot(liquid_view_up.xyz,    liq_ng);
            float tr_len = length(t_right);
            float tu_len = length(t_up);
            t_right = (tr_len > 1e-4) ? (t_right / tr_len) : liquid_view_right.xyz;
            t_up    = (tu_len > 1e-4) ? (t_up    / tu_len) : liquid_view_up.xyz;
            // Vulkan framebuffer Y increases downward, so +view_up maps to -v.
            vec2 disp_view = vec2(dot(-liq_wave_grad, t_right),
                                  -dot(-liq_wave_grad, t_up));
            float clip_w = max(1.0 / max(gl_FragCoord.w, 1e-6), 1.0);
            vec2 offset = disp_view * (liquid_wave.y * shore_damp) * liquid_surface.zw / clip_w;
            float ofs_len = length(offset);
            if (ofs_len > liquid_optics.x && ofs_len > 1e-6) {
                offset *= liquid_optics.x / ofs_len;
            }

            float refr_thick = base_thick;
            vec2 uv_g = liquid_valid_refract_uv(base_tc, offset,
                                                water_d, base_thick, z_near, z_far, refr_thick);
            vec3 refr_rgb = textureLod(refract_sampler, uv_g, 0.0).rgb;
            if (liquid_optics.y > 0.001) {
                float t_unused;
                vec2 uv_r = liquid_valid_refract_uv(base_tc, offset * (1.0 - liquid_optics.y),
                                                    water_d, base_thick, z_near, z_far, t_unused);
                vec2 uv_b = liquid_valid_refract_uv(base_tc, offset * (1.0 + liquid_optics.y),
                                                    water_d, base_thick, z_near, z_far, t_unused);
                refr_rgb.r = textureLod(refract_sampler, uv_r, 0.0).r;
                refr_rgb.b = textureLod(refract_sampler, uv_b, 0.0).b;
            }

            float clamped_alpha = clamp(orig_alpha, 0.0, 1.0);
            float eff_alpha = clamped_alpha;
            if (present_world.w > 0.5) {
                bool is_lin = (present_world.x > 0.5);
                if (!liq_exit_to_air) {
                    if (liquid_optics.z > 0.001 && liquid_flags.x > 0.5 && refr_thick < z_far * 0.85) {
                        float abs_thick = min(refr_thick, 512.0);
                        vec3 sigma = (liq_kind == 2) ? vec3(0.010, 0.036, 0.080)
                                                     : ((liq_kind == 1) ? vec3(0.020, 0.0085, 0.030)
                                                                        : vec3(0.013, 0.0052, 0.0036));
                        vec3 deep_tint = (liq_kind == 2) ? vec3(0.55, 0.13, 0.02)
                                                         : ((liq_kind == 1) ? vec3(0.07, 0.22, 0.04)
                                                                            : vec3(0.04, 0.14, 0.20));
                        if (is_lin) {
                            deep_tint = pow(deep_tint, vec3(2.2));
                        }
                        float deep_lit = (liq_kind == 2) ? 1.0 : clamp(liq_luma * 1.25, 0.08, 1.4);
                        vec3 trans = exp(-abs_thick * sigma * liquid_optics.z);
                        refr_rgb = refr_rgb * trans + (deep_tint * deep_lit) * (1.0 - trans);
                        eff_alpha = mix(clamped_alpha * 0.58, clamped_alpha,
                                        smoothstep(0.0, 18.0, abs_thick));
                    }
                } else if (liquid_optics.w > 0.001) {
                    // Underwater looking up into air: Snell's window total internal reflection.
                    float tir = smoothstep(0.68, 0.44, liq_ndv) * clamp(liquid_optics.w * 0.72, 0.0, 0.82);
                    vec3 uw_tir = (liq_kind == 2) ? vec3(0.45, 0.10, 0.02)
                                                  : ((liq_kind == 1) ? vec3(0.06, 0.18, 0.04)
                                                                     : vec3(0.03, 0.12, 0.18));
                    if (is_lin) {
                        uw_tir = pow(uw_tir, vec3(2.2));
                    }
                    refr_rgb = mix(refr_rgb, uw_tir * max(liq_luma, 0.2), tir);
                }
            }

            vec3 desired = mix(refr_rgb, color.rgb, eff_alpha);

            if (surf_refl_w > 0.001) {
                desired = mix(desired, surf_refl_col, surf_refl_w * fog_atten);
            }
            desired += surf_add * fog_atten;

            if (present_world.w > 0.5 && !liq_exit_to_air &&
                liquid_surface.x > 0.001 && liquid_flags.x > 0.5 && base_thick < 28.0) {
                float shore_in  = 1.0 - smoothstep(0.0, 6.5, base_thick);
                float shore_out = (1.0 - smoothstep(3.0, 24.0, base_thick)) * smoothstep(0.0, 2.5, base_thick);
                float lap_pat = 0.5 + 0.5 * liq_wave_2d.x + 0.35 * liq_wave_2d.y;
                float foam_mask = shore_out * smoothstep(0.38, 0.76, lap_pat) * 0.65 +
                                  shore_in * (0.45 + 0.55 * smoothstep(0.15, 0.75, lap_pat));
                float foam_w = clamp(foam_mask * liquid_surface.x * 0.68 * fog_atten, 0.0, 0.85);
                vec3 foam_col = (liq_kind == 2) ? vec3(1.0, 0.48, 0.08)
                                                : ((liq_kind == 1) ? vec3(0.58, 0.92, 0.44)
                                                                   : vec3(0.88, 0.95, 0.99));
                float foam_lit = (liq_kind == 2) ? 1.0 : clamp(liq_luma * 1.75 + 0.14, 0.14, 1.35);
                desired = mix(desired, foam_col * foam_lit, foam_w);
            }

            // Exact zero-ghost HDR-preserving overwrite on attachment 0; out_bloom
            // keeps orig_alpha so background bloom remains intact.
            color = vec4(desired, 1.0);
        }
#endif
        if (!did_refract) {
            if (surf_refl_w > 0.001) {
                color.rgb = mix(color.rgb, surf_refl_col, surf_refl_w * fog_atten);
            }
            color.rgb += surf_add * fog_atten;
        }
    }
#endif
    out_color = color;
#if defined(VK_WORLD_NO_DISCARD)
    if (r14_ssr.x > 0.5 && (in_flags & VK_WORLD_VERTEX_SKY) == 0u) {
        out_color.a = ssr_mat_weight;
    }
#else
    if (r14_ssr.x > 0.5 && (in_flags & VK_WORLD_VERTEX_ALPHATEST) != 0u) {
        out_color.a = ssr_mat_weight;
    }
#endif
#ifdef VK_WORLD_BLOOM_MRT
#ifndef VK_WORLD_LIGHTMAP_DEBUG
    vec3 mrt_emission = vec3(0.0);
    if (has_glowmap) {
        float glow_alpha = glow_sample * shadow_glowmap_tuning.x;
        if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
            glow_alpha *= max(shadow_moment_tuning.z, 1.0);
        }
        mrt_emission = base.rgb * (glow_alpha * fog_atten);
    } else if ((in_flags & VK_WORLD_VERTEX_GLOWMAP) != 0u) {
        float glow_alpha = VK_SAMPLE_GLOW(uv).a * shadow_glowmap_tuning.x;
        if ((in_flags & VK_WORLD_VERTEX_INTENSITY) != 0u) {
            glow_alpha *= max(shadow_moment_tuning.z, 1.0);
        }
        mrt_emission = base.rgb * (glow_alpha * fog_atten);
    }
    out_bloom = vec4(mrt_emission, orig_alpha);
#else
    out_bloom = vec4(0.0, 0.0, 0.0, orig_alpha);
#endif
#endif
}
#endif
