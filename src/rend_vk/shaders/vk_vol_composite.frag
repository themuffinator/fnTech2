#version 450

/* Pre-transparent bilateral depth-aware 3D froxel opaque volumetric composite.
 * Blends with (ONE, ONE_MINUS_SRC_ALPHA) directly onto scene color + bloom MRT
 * before transparents and liquid refraction so opaque and transparent geometry
 * each receive volumetric fog exactly once at their true depths. */

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    layout(offset = 96)    vec4 shadow_fog_color_density;
    layout(offset = 11872) vec4 r12_vol;
    layout(offset = 11888) vec4 r12_vol2;
    layout(offset = 11904) vec4 r12_vol_depth;
    layout(offset = 12320) vec4 liquid_bounds;
};
layout(set = 2, binding = 8) uniform sampler3D vol_froxel_sampler;
layout(set = 3, binding = 2) uniform sampler2D liquid_depth_sampler;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_color;
#ifdef VK_WORLD_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

float vol_lin_depth(float zn, float zf, float raw_d) {
    float z = raw_d * 2.0 - 1.0;
    return (2.0 * zn * zf) / max(zf + zn - z * (zf - zn), 1e-5);
}

void main() {
    if (r12_vol.x < 1.5 || r12_vol.y > 0.5) {
        discard;
    }
    vec2 uv_min = liquid_bounds.xy;
    vec2 uv_max = (liquid_bounds.z > liquid_bounds.x && liquid_bounds.w > liquid_bounds.y)
        ? liquid_bounds.zw : vec2(1.0);
    vec2 uv = clamp(in_uv, uv_min, uv_max);
    float raw_c = texture(liquid_depth_sampler, uv).r;
    if (raw_c <= 0.305) {
        discard;
    }
    bool is_sky = (raw_c >= 0.9998);
    bool fog_replace = (r12_vol2.w < 0.0);
    if (is_sky && fog_replace) {
        discard;
    }

    float z_near = max(r12_vol_depth.x, 0.5);
    float z_far = max(r12_vol_depth.y, z_near + 16.0);
    float lin_c = is_sky ? r12_vol.w : vol_lin_depth(z_near, z_far, raw_c);
    float sigma_z = max(lin_c * 0.14, 16.0);
    vec2 px = max(r12_vol_depth.zw, vec2(1.0 / 4096.0));

    float slice_c = clamp(log2(max(lin_c, r12_vol.z)) * r12_vol2.x + r12_vol2.y, 0.0, 1.0);
    vec4 acc = texture(vol_froxel_sampler, vec3(uv, slice_c));
    float wsum = 1.0;
    vec2 step_uv = px * 1.5;
    vec2 offs[4] = vec2[4](vec2(step_uv.x, 0.0), vec2(-step_uv.x, 0.0),
                           vec2(0.0, step_uv.y), vec2(0.0, -step_uv.y));
    for (int ti = 0; ti < 4; ++ti) {
        vec2 tuv = clamp(uv + offs[ti], uv_min, uv_max);
        float raw_t = texture(liquid_depth_sampler, tuv).r;
        if (raw_t <= 0.305) continue;
        bool t_sky = (raw_t >= 0.9998);
        if (t_sky != is_sky) continue;
        float lin_t = t_sky ? r12_vol.w : vol_lin_depth(z_near, z_far, raw_t);
        float st = clamp(log2(max(lin_t, r12_vol.z)) * r12_vol2.x + r12_vol2.y, 0.0, 1.0);
        float wz = 0.5 * exp(-abs(lin_t - lin_c) / sigma_z);
        acc += texture(vol_froxel_sampler, vec3(tuv, st)) * wz;
        wsum += wz;
    }
    vec4 vol = acc / max(wsum, 1e-4);

    if (is_sky) {
        vol.a = mix(1.0, vol.a, abs(r12_vol2.w));
        vol.rgb *= 0.65;
    } else if (fog_replace && r12_vol2.z > 1e-6 && lin_c > r12_vol.w) {
        float extra_d = lin_c - r12_vol.w;
        float extra_t = exp(-r12_vol2.z * extra_d);
        vol.rgb += clamp(vol.a, 0.0, 1.0) * (1.0 - extra_t) * shadow_fog_color_density.rgb;
        vol.a = clamp(vol.a, 0.0, 1.0) * extra_t;
    }

    float inv_t = 1.0 - clamp(vol.a, 0.0, 1.0);
    out_color = vec4(max(vol.rgb, vec3(0.0)), inv_t);
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = vec4(0.0, 0.0, 0.0, inv_t);
#endif
}
