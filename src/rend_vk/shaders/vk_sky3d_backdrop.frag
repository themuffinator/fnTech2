#version 450

layout(std140, set = 0, binding = 0) uniform Sky3DBackdropUBO {
    vec4 cam_fwd;      // xyz=fwd, w=time
    vec4 cam_right;    // xyz=right, w=tan_half_fov_x
    vec4 cam_up;       // xyz=up, w=tan_half_fov_y
    vec4 cam_org;      // xyz=sky_org, w=backdrop_type
    vec4 jitter;       // xy=ndc jitter, z=linear_hdr, w=debug_mode
    vec4 zenith;       // rgb=zenith, w=turbidity
    vec4 horizon;      // rgb=horizon, w=mie_strength
    vec4 nadir;        // rgb=nadir, w=mie_g
    vec4 sun_dir;      // xyz=dir toward sun, w=disk_size
    vec4 sun_color;    // rgb=color, w=disk_intensity
    vec4 atmo_extra;   // x=exposure, y=stars, z=cloud_mode, w=cloud_coverage
    vec4 cloud_lit;    // rgb=lit, w=density
    vec4 cloud_shadow; // rgb=shadow, w=altitude
    vec4 cloud_wind;   // xy=wind, z=scale, w=silver_lining_g
    vec4 world_fog;    // rgb=world_fog_color, w=world_fog_blend
} ubo;

layout(location = 0) in vec2 in_ndc;
layout(location = 0) out vec4 out_color;
#ifdef VK_SKY3D_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

float s3d_hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float s3d_hash31(vec3 p) {
    p = fract(p * vec3(443.8975, 397.2973, 491.1871));
    p += dot(p.zxy, p.yxz + 19.19);
    return fract(p.x * p.y * p.z);
}

float s3d_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = s3d_hash21(i);
    float b = s3d_hash21(i + vec2(1.0, 0.0));
    float c = s3d_hash21(i + vec2(0.0, 1.0));
    float d = s3d_hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float s3d_fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 m = mat2(0.80, -0.60, 0.60, 0.80);
    for (int i = 0; i < 5; ++i) {
        v += a * s3d_noise(p);
        p = m * p * 2.03 + vec2(17.1, 31.7);
        a *= 0.5;
    }
    return v;
}

vec3 s3d_lin_to_srgb(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

void main() {
    vec2 uv = in_ndc - ubo.jitter.xy;
    vec3 dir = normalize(ubo.cam_fwd.xyz +
                         ubo.cam_right.xyz * (uv.x * ubo.cam_right.w) +
                         ubo.cam_up.xyz * (uv.y * ubo.cam_up.w));
    int btype = int(ubo.cam_org.w + 0.5);
    vec3 col = ubo.nadir.rgb;
    if (btype != 3) {
        float up_t = clamp(dir.z, 0.0, 1.0);
        if (dir.z >= 0.0) {
            col = mix(ubo.horizon.rgb, ubo.zenith.rgb, pow(up_t, 0.55));
        } else {
            col = mix(ubo.horizon.rgb * 0.85, ubo.nadir.rgb, clamp(pow(-dir.z, 0.45), 0.0, 1.0));
        }
        if (btype == 0) {
            float horiz = pow(1.0 - abs(dir.z), 4.0);
            col += ubo.horizon.rgb * (0.18 * (ubo.zenith.w * 0.25) * horiz);
            float cos_t = dot(dir, ubo.sun_dir.xyz);
            float g = ubo.nadir.w;
            float g2 = g * g;
            float hg = (1.0 - g2) / (12.5663706 * pow(max(1.0 + g2 - 2.0 * g * cos_t, 0.001), 1.5));
            col += ubo.sun_color.rgb * (ubo.horizon.w * hg * 0.45 * (0.4 + 0.6 * smoothstep(-0.1, 0.15, dir.z)));
            float sr = max(ubo.sun_dir.w, 0.004);
            float disk = smoothstep(cos(sr * 1.35), cos(sr * 0.72), cos_t);
            col += ubo.sun_color.rgb * (ubo.sun_color.w * disk * smoothstep(-0.02, 0.04, dir.z));
        }
        if (ubo.atmo_extra.y > 0.001 && dir.z > -0.05) {
            vec3 cell = floor(dir * 220.0);
            float h = s3d_hash31(cell);
            if (h > 0.9945) {
                float tw = 0.75 + 0.25 * sin(ubo.cam_fwd.w * 2.5 + h * 100.0);
                float star_b = smoothstep(0.9945, 0.9998, h) * tw * ubo.atmo_extra.y * smoothstep(-0.02, 0.25, dir.z);
                col += vec3(0.92, 0.95, 1.0) * (star_b * 3.5);
            }
        }
        int cmode = int(ubo.atmo_extra.z + 0.5);
        if (cmode > 0 && dir.z > 0.015) {
            float t_c = ubo.cloud_shadow.w / (dir.z + 0.12);
            vec2 base_p = (ubo.cam_org.xy * 0.00045 + dir.xy * (t_c * 0.00038)) * ubo.cloud_wind.z;
            vec2 p0 = base_p + ubo.cloud_wind.xy * ubo.cam_fwd.w;
            vec2 p1 = base_p * 1.85 + ubo.cloud_wind.xy * (ubo.cam_fwd.w * 1.65) + vec2(4.7, -2.3);
            float n0 = s3d_fbm(p0);
            float n1 = s3d_fbm(p1);
            float cov = clamp(ubo.atmo_extra.w, 0.0, 1.0);
            float d0 = smoothstep(1.0 - cov, 1.0 - cov * 0.28, n0);
            float d1 = smoothstep(1.0 - cov * 0.85, 1.0 - cov * 0.22, n1) * 0.55;
            float dens = clamp((d0 + d1 * (1.0 - d0 * 0.5)) * ubo.cloud_lit.w, 0.0, 1.0);
            float lit_f = 0.55;
            if (cmode >= 2) {
                vec2 sstep = ubo.sun_dir.xy * 0.18;
                float s1 = s3d_fbm(p0 + sstep);
                float s2 = s3d_fbm(p0 + sstep * 2.2);
                float occ = clamp((s1 + s2) * 0.5, 0.0, 1.0);
                lit_f = clamp(exp(-occ * 1.65) * 1.35, 0.08, 1.0);
            } else {
                lit_f = clamp(0.35 + 0.65 * (1.0 - d0 * 0.65), 0.15, 1.0);
            }
            float cg = ubo.cloud_wind.w;
            float cos_c = dot(dir, ubo.sun_dir.xyz);
            float hg_c = (1.0 - cg * cg) / (12.5663706 * pow(max(1.0 + cg * cg - 2.0 * cg * cos_c, 0.002), 1.5));
            vec3 ccol = mix(ubo.cloud_shadow.rgb, ubo.cloud_lit.rgb, lit_f);
            ccol += ubo.sun_color.rgb * (hg_c * 0.28 * (1.0 - dens * 0.65));
            float hfade = smoothstep(0.015, 0.20, dir.z);
            col = mix(col, ccol, dens * hfade);
        }
        col *= ubo.atmo_extra.x;
    }
    if (ubo.world_fog.w > 0.001) {
        col = mix(col, ubo.world_fog.rgb, clamp(ubo.world_fog.w, 0.0, 1.0));
    }
    if (ubo.jitter.w > 0.5 && ubo.jitter.w < 1.5) {
        col = mix(col, vec3(0.0, 1.0, 0.65), 0.22);
    }
    vec3 out_rgb = col;
    if (ubo.jitter.z < 0.5) {
        out_rgb = s3d_lin_to_srgb(col / (vec3(1.0) + max(col, vec3(0.0))));
    }
    out_color = vec4(out_rgb, 1.0);
#ifdef VK_SKY3D_BLOOM_MRT
    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    vec3 bloom = col * smoothstep(1.0, 2.2, luma) * 0.45;
    out_bloom = vec4(bloom, 1.0);
#endif
}
