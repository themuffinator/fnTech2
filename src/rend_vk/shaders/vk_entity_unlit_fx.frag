#version 450

// Lightweight unlit fragment shader for GPU particles, beams, flares, and
// planar shadows. Keeps shadow/dlight sampler arrays, dynamic-light SSBOs,
// lightmaps, glowmaps, rimlight, and N64 3-point sampling completely out of
// high-fillrate FX draws so GPUs stay at maximum SIMD occupancy.

#define VK_ENTITY_VERTEX_INTENSITY 32u
#define VK_ENTITY_VERTEX_DEFAULT_FLARE 64u
#define VK_ENTITY_VERTEX_NO_FOG 2048u
#define VK_ENTITY_VERTEX_BLOOM_SHELL 4096u
#define VK_FOG_GLOBAL 1u
#define VK_FOG_HEIGHT 2u
// Q2RE fog model: distance fog uses the Euclidean eye distance.
#define VK_FOG_RADIAL 8u

layout(constant_id = 1) const int RETRO_3D_SPEC = 0;
layout(constant_id = 2) const int VOL_BLEND_SPEC = 0;

#define VK_SHADOW_MAX_PAGES 64
#define VK_SHADOW_MAX_DLIGHTS 64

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

layout(set = 0, binding = 0) uniform sampler2D tex_sampler;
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
};
layout(set = 2, binding = 8) uniform sampler3D vol_froxel_sampler;

layout(location = 0) in vec2 in_uv;
layout(location = 2) in vec4 in_color;
layout(location = 3) flat in uint in_flags;
layout(location = 4) in vec3 in_world_pos;
layout(location = 13) noperspective in vec2 in_uv_affine;

layout(location = 0) out vec4 out_color;
#ifdef VK_ENTITY_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

float apply_fog(inout vec3 diffuse, bool no_fog) {
    if (no_fog) {
        return 1.0;
    }
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    float fog_atten = 1.0;
    if ((fog_flags & (VK_FOG_GLOBAL | VK_FOG_HEIGHT)) != 0u) {
        float frag_depth = ((fog_flags & VK_FOG_RADIAL) != 0u)
            ? length(in_world_pos - view_origin.xyz)
            : gl_FragCoord.z / max(gl_FragCoord.w, 1e-6);
        if ((fog_flags & VK_FOG_GLOBAL) != 0u) {
            float d = shadow_fog_color_density.a * frag_depth;
            float exp_d2 = exp(-(d * d));
            if (VOL_BLEND_SPEC == 2) {
                diffuse *= exp_d2;
            } else {
                diffuse = mix(diffuse, shadow_fog_color_density.rgb, 1.0 - exp_d2);
            }
            fog_atten *= exp_d2;
        }
        if ((fog_flags & VK_FOG_HEIGHT) != 0u) {
            vec3 hf_delta = in_world_pos - view_origin.xyz;
            float hf_dist = length(hf_delta);
            float eye = view_origin.z - shadow_heightfog_start.w;
            float pos = in_world_pos.z - shadow_heightfog_start.w;
            float hf_k = shadow_fog_params.y;
            float hf_m = clamp(-hf_k * min(eye, pos), -80.0, 40.0);
            float hf_u = hf_k * abs(hf_delta.z);
            float hf_ratio = (hf_u > 1e-3)
                ? ((1.0 - exp(-hf_u)) / hf_u)
                : (1.0 - hf_u * (0.5 - hf_u * (1.0 / 6.0)));
            float density = hf_dist * exp(hf_m) * hf_ratio;
            float extinction = 1.0 - exp(-max(density, 0.0));
            float hf_span = shadow_heightfog_end.w - shadow_heightfog_start.w;
            float fraction = (abs(hf_span) > 1e-4)
                ? clamp(pos / hf_span, 0.0, 1.0)
                : 0.0;
            vec3 fog_color = mix(shadow_heightfog_start.rgb,
                                 shadow_heightfog_end.rgb, fraction) * extinction;
            if ((fog_flags & 32u) != 0u) {
                vec3 hf_c = max(fog_color, vec3(0.0));
                fog_color = mix(hf_c * (1.0 / 12.92),
                                pow((hf_c + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)),
                                step(vec3(0.04045), hf_c));
            }
            float fog = (1.0 - exp(-(shadow_fog_params.x * frag_depth))) * extinction;
            float t_hf = 1.0 - fog;
            if (VOL_BLEND_SPEC == 2) {
                diffuse *= t_hf;
            } else {
                diffuse = mix(diffuse, fog_color, fog);
            }
            fog_atten *= t_hf;
        }
    }
    if (VOL_BLEND_SPEC != 0 && r12_vol.x > 1.5 && r12_vol.y < 0.5) {
        vec2 v_uv = clamp(gl_FragCoord.xy * r12_vol_depth.zw, vec2(0.001), vec2(0.999));
        float z_n = max(r12_vol_depth.x, 0.5);
        float z_f = max(r12_vol_depth.y, z_n + 16.0);
        float z_ndc = gl_FragCoord.z * 2.0 - 1.0;
        float v_lin = (2.0 * z_n * z_f) / max(z_f + z_n - z_ndc * (z_f - z_n), 1e-5);
        float v_slice = clamp(log2(max(v_lin, r12_vol.z)) * r12_vol2.x + r12_vol2.y, 0.0, 1.0);
        vec4 vol = texture(vol_froxel_sampler, vec3(v_uv, v_slice));
        float t = clamp(vol.a, 0.0, 1.0);
        vec3 s_vol = max(vol.rgb, vec3(0.0));
        if (r12_vol2.w < 0.0 && r12_vol2.z > 1e-6 && v_lin > r12_vol.w) {
            float extra_t = exp(-r12_vol2.z * (v_lin - r12_vol.w));
            s_vol += t * (1.0 - extra_t) * shadow_fog_color_density.rgb;
            t *= extra_t;
        }
        if (VOL_BLEND_SPEC == 2) {
            diffuse *= t;
        } else {
            diffuse = diffuse * t + s_vol;
        }
        fog_atten *= t;
    }
    return fog_atten;
}

void main() {
#ifdef VK_ENTITY_UNLIT_FX_NO_DISCARD
    vec4 color = in_color;
    apply_fog(color.rgb, (in_flags & VK_ENTITY_VERTEX_NO_FOG) != 0u);
    out_color = color;
#ifdef VK_ENTITY_BLOOM_MRT
    out_bloom = vec4(0.0, 0.0, 0.0, color.a);
#endif
#else
    vec2 uv = in_uv;
    if (RETRO_3D_SPEC != 0) {
        float packed_mode = shadow_glowmap_tuning.w;
        float affine_amt = (packed_mode >= 1.5) ? (packed_mode - 2.0) : packed_mode;
        if (affine_amt > 0.001) {
            uv = in_uv + clamp(in_uv_affine - in_uv, vec2(-0.5), vec2(0.5)) * affine_amt;
        }
    }
    vec4 base = texture(tex_sampler, uv);
    if (base.a < 0.01) {
        discard;
    }
    if ((in_flags & VK_ENTITY_VERTEX_DEFAULT_FLARE) != 0u) {
        base.rgb *= (base.r + base.g + base.b) * (1.0 / 3.0);
        base.rgb *= in_color.a;
    }
    vec4 color = vec4(base.rgb * in_color.rgb, base.a * in_color.a);
    if (depth_fade_params.x > 0.0001) {
        float cam_d = max(length(in_world_pos - view_origin.xyz) - depth_fade_params.y, 0.0);
        float near_fade = clamp(cam_d * depth_fade_params.x, 0.0, 1.0);
        color.a *= near_fade;
    }
    float texture_intensity = max(shadow_moment_tuning.z, 1.0);
    if ((in_flags & VK_ENTITY_VERTEX_INTENSITY) != 0u) {
        color.rgb *= texture_intensity;
    }
    float fog_atten = apply_fog(color.rgb, (in_flags & VK_ENTITY_VERTEX_NO_FOG) != 0u);
    out_color = color;
#ifdef VK_ENTITY_BLOOM_MRT
    vec3 mrt_emission = vec3(0.0);
    if ((in_flags & VK_ENTITY_VERTEX_BLOOM_SHELL) != 0u) {
        mrt_emission = base.rgb * in_color.rgb;
        if ((in_flags & VK_ENTITY_VERTEX_INTENSITY) != 0u) {
            mrt_emission *= texture_intensity;
        }
        mrt_emission *= fog_atten;
    }
    out_bloom = vec4(mrt_emission, color.a);
#endif
#endif
}
