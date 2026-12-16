#version 450

layout(set = 0, binding = 0) uniform sampler2D scene_sampler;
layout(set = 0, binding = 1) uniform sampler2D lut_sampler;
layout(set = 0, binding = 2) uniform sampler2D bloom_sampler;
layout(set = 1, binding = 1) uniform sampler2D auto_exposure_sampler;
layout(set = 1, binding = 2) uniform sampler2D scene_depth_sampler;
layout(set = 1, binding = 3) uniform sampler3D vol_froxel_sampler;
layout(set = 1, binding = 4) uniform sampler2D vol_raymarch_sampler;
layout(set = 1, binding = 5) uniform sampler2D temporal_hist_sampler;

// The symmetric paired Gaussian weights occupy the first 26 vec4s in the
// shared per-frame post-process UBO. Only the final pass consumes the trailing
// HDR controls.
layout(std140, set = 1, binding = 0) uniform PostControls {
    vec4 offset_weight[26];
    vec4 hdr;
    vec4 auto_exposure;
    vec4 hdr_precomputed;
    vec4 voodoo;
    vec4 voodoo2;
    vec4 hdr_out;      // x = linear_pipeline (0/1), y = output_dither (0/1), z = calibration (0..2), w = hdr_out_mode (0=SDR,1=scRGB,2=HDR10)
    vec4 hdr_out2;     // x = paper_white_nits, y = max_nits, z = gamma_ui (0/1), w = pad
    vec4 present_fx;   // xy = motion_blur_vel, z = cel_world (0..1), w = uw_blend (0..1)
    vec4 present_fx2;  // rgb = uw_absorption, a = uw_dispersion
    vec4 present_fx3;  // x = uw_vignette, yz = crop_origin_px, w = uw_warp_speed_rad
    vec4 ssao;         // x = mode (0..2), y = strength, z = radius, w = tan_half_fov_y
    vec4 ssao_depth;   // x = z_near, y = z_far, z = scene_w, w = scene_h
    vec4 vol;          // x = eff_mode (0/1/2), y = debug_mode (0..2), z = vol_near, w = vol_far
    vec4 vol2;         // x = log_scale, y = log_bias, z = total_limit, w = sky_preserve
    vec4 r18_grade;    // x = scotopic, y = cas_sharpness, z = contact_strength, w = contact_dist
    vec4 r14_contact;  // xyz = view_space_light_dir, w = contact_on (0/1)
    vec4 r14_ssr;      // x = ssr_mode (0/1/2), y = max_rough, z = thickness, w = ssr_hist_valid
    vec4 r19_taa;      // x = taa_on, y = hist_valid, z = taa_sharpness, w = pad
    mat4 r19_reproj;   // prev_vp * inv(cur_vp)
    vec4 uw_warp;      // xy = amp_x/amp_y, zw = phase_x/phase_y
    vec4 motion_blur;  // x = shutter_scale, y = max_radius, z = sample_count, w = depth_reproj (0/1)
    vec4 uw_inscatter;
} post_controls;

layout(push_constant) uniform Push {
    float time;
    float waterwarp;
    float color_enabled;
    float brightness;
    float contrast;
    float saturation;
    vec2 output_size;
    vec4 tint;
    vec4 split_params;
    vec4 split_shadow;
    vec4 split_highlight;
    vec4 lut_params;
    vec4 bloom_final;
} push_data;

layout(location = 0) out vec4 out_color;

vec3 sanitize_hdr(vec3 c) {
    bvec3 bad = bvec3(isnan(c.r) || isinf(c.r),
                      isnan(c.g) || isinf(c.g),
                      isnan(c.b) || isinf(c.b));
    c = mix(c, vec3(0.0), bad);
    return clamp(c, vec3(0.0), vec3(65000.0));
}

float calc_luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 srgb_to_linear_iec(vec3 s) {
    s = max(s, vec3(0.0));
    bvec3 lo = lessThanEqual(s, vec3(0.04045));
    vec3 lin_lo = s / 12.92;
    vec3 lin_hi = pow((s + vec3(0.055)) / 1.055, vec3(2.4));
    return mix(lin_hi, lin_lo, lo);
}

vec3 linear_to_srgb_iec(vec3 l) {
    l = max(l, vec3(0.0));
    bvec3 lo = lessThanEqual(l, vec3(0.0031308));
    vec3 srgb_lo = l * 12.92;
    vec3 srgb_hi = 1.055 * pow(max(l, vec3(1e-12)), vec3(1.0 / 2.4)) - vec3(0.055);
    return mix(srgb_hi, srgb_lo, lo);
}

vec3 scene_to_linear(vec3 c, float hdr_gamma) {
    c = max(c, vec3(0.0));
    if (hdr_gamma <= 1.0001) {
        return c;
    }
    if (abs(hdr_gamma - 2.2) < 0.005) {
        return min(srgb_to_linear_iec(c), vec3(65000.0));
    }
    return min(mix(vec3(0.0), pow(max(c, vec3(1e-12)), vec3(hdr_gamma)),
                   greaterThan(c, vec3(0.0))),
               vec3(65000.0));
}

vec3 linear_to_display(vec3 c, float hdr_gamma, float inv_hdr_gamma) {
    c = clamp(c, 0.0, 1.0);
    if (hdr_gamma <= 1.0001) {
        return c;
    }
    if (abs(hdr_gamma - 2.2) < 0.005) {
        return clamp(linear_to_srgb_iec(c), 0.0, 1.0);
    }
    return mix(vec3(0.0), pow(max(c, vec3(1e-12)), vec3(inv_hdr_gamma)),
               greaterThan(c, vec3(0.0)));
}

vec3 nits_to_pq(vec3 nits) {
    vec3 y = clamp(max(nits, vec3(0.0)) / 10000.0, vec3(0.0), vec3(1.0));
    const float m1 = 2610.0 / 16384.0;
    const float m2 = (2523.0 / 4096.0) * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = (2413.0 / 4096.0) * 32.0;
    const float c3 = (2392.0 / 4096.0) * 32.0;
    vec3 ym1 = pow(max(y, vec3(0.0)), vec3(m1));
    vec3 num = vec3(c1) + c2 * ym1;
    vec3 den = vec3(1.0) + c3 * ym1;
    return clamp(pow(max(num / max(den, vec3(1e-6)), vec3(0.0)), vec3(m2)), vec3(0.0), vec3(1.0));
}

vec3 rec709_to_rec2020(vec3 c) {
    c = max(c, vec3(0.0));
    return vec3(
        0.6274040 * c.r + 0.3292820 * c.g + 0.0433136 * c.b,
        0.0690970 * c.r + 0.9195400 * c.g + 0.0113612 * c.b,
        0.0163916 * c.r + 0.0880132 * c.g + 0.8955950 * c.b);
}

vec3 compress_peak_nits(vec3 lin_scene, float paper_white, float max_nits) {
    float pw = clamp(paper_white, 80.0, 500.0);
    float peak = max(clamp(max_nits, 250.0, 10000.0), pw * 1.25);
    vec3 nits = max(lin_scene, vec3(0.0)) * pw;
    float knee = pw * 0.85;
    float headroom = max(peak - knee, 1.0);
    vec3 over = max(nits - vec3(knee), vec3(0.0));
    vec3 shoulder = vec3(knee) + headroom * (over / (over + vec3(headroom)));
    return mix(nits, shoulder, greaterThan(nits, vec3(knee)));
}

vec3 tonemap_aces(vec3 x, float inv_white) {
    x = max(x, vec3(0.0));
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    vec3 mapped = clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
    return clamp(mapped * inv_white, 0.0, 1.0);
}

vec3 tonemap_agx(vec3 x) {
    x = max(x, vec3(0.0));
    const mat3 agx_inset = mat3(
        vec3(0.842479062253094, 0.0423282422610123, 0.0423756549057051),
        vec3(0.0784335999999992, 0.878468636469772, 0.0784336),
        vec3(0.0792237451477643, 0.0791661274605434, 0.879142973793104));
    const mat3 agx_outset = mat3(
        vec3(1.19687900512017, -0.0528968517574562, -0.0529716355144438),
        vec3(-0.0980208811401368, 1.15190312990417, -0.0980434501171241),
        vec3(-0.0990297440797205, -0.0989611768448433, 1.15107367264116));
    vec3 v = agx_inset * x;
    v = clamp((log2(max(v, vec3(1e-10))) - (-12.47393)) /
                  (4.026069 - (-12.47393)),
              0.0, 1.0);
    vec3 v2 = v * v;
    vec3 v4 = v2 * v2;
    v = 15.5 * v4 * v2 - 40.14 * v4 * v + 31.96 * v4 -
        6.868 * v2 * v + 0.4298 * v2 + 0.1191 * v - 0.00232;
    v = clamp(agx_outset * v, 0.0, 1.0);
    return srgb_to_linear_iec(v);
}

vec3 tonemap_pbr_neutral(vec3 color) {
    color = max(color, vec3(0.0));
    const float start_compression = 0.76;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? (x - 6.25 * x * x) : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak >= start_compression) {
        const float d = 1.0 - start_compression;
        float new_peak = 1.0 - (d * d) / (peak + d - start_compression);
        color *= new_peak / max(peak, 1e-6);
        float g = 1.0 / (desaturation * (peak - new_peak) + 1.0);
        color = mix(vec3(new_peak), color, g);
    }
    return clamp(color, 0.0, 1.0);
}

vec3 tonemap_reinhard(vec3 x, float white_point) {
    x = max(x, vec3(0.0));
    float w = max(white_point, 0.1);
    float inv_w2 = 1.0 / max(w * w, 1e-4);
    return clamp((x * (1.0 + x * inv_w2)) / (1.0 + x), 0.0, 1.0);
}

vec3 tonemap_apply(vec3 x, float mode, float inv_white, float white_point) {
    if (mode > 2.5) {
        return tonemap_reinhard(x, white_point);
    }
    if (mode > 1.5) {
        return tonemap_pbr_neutral(x);
    }
    if (mode > 0.5) {
        return tonemap_agx(x);
    }
    return tonemap_aces(x, inv_white);
}

float current_exposure() {
    float exposure = post_controls.hdr.x;
    if (post_controls.auto_exposure.x > 0.5) {
        float auto_exp = texture(auto_exposure_sampler, vec2(0.5)).r;
        if (!(isnan(auto_exp) || isinf(auto_exp)) && auto_exp > 0.0) {
            exposure = clamp(auto_exp, 0.05, 16.0);
        }
    }
    return exposure;
}

vec3 apply_display_gamma(vec3 color, float gamma_val) {
    vec3 clamped = clamp(color, 0.0, 1.0);
    if (abs(gamma_val - 1.0) > 0.0001) {
        clamped = mix(vec3(0.0),
                      pow(max(clamped, vec3(1e-12)), vec3(gamma_val)),
                      greaterThan(clamped, vec3(0.0)));
    }
    return clamped;
}

float voodoo_dither_threshold(vec2 px, float mode) {
    if (mode < 0.5) {
        return 0.5;
    }
    if (mode > 1.5) {
        vec2 p2 = floor(mod(px, 2.0));
        float v2 = (p2.y < 0.5) ? (p2.x * 2.0) : (3.0 - p2.x * 2.0);
        return (v2 + 0.5) * 0.25;
    }
    vec2 bp = floor(mod(px, 4.0));
    float b2 = mod(bp.x, 2.0) * 2.0 + mod(bp.y, 2.0);
    float b4 = floor(bp.x * 0.5) * 2.0 + floor(bp.y * 0.5);
    float bayer = mod(b2 * 3.0, 4.0) * 4.0 + mod(b4 * 3.0, 4.0);
    return (bayer + 0.5) * 0.0625;
}

vec3 voodoo_quantize_rgb565(vec3 c, vec2 px, float mode) {
    vec3 clamped = clamp(c, 0.0, 1.0);
    float t = voodoo_dither_threshold(px, mode);
    const vec3 levels = vec3(31.0, 63.0, 31.0);
    return min(floor(clamped * levels + vec3(t)), levels) / levels;
}

vec3 retro_quantize_rgb555(vec3 c, vec2 px, float mode) {
    vec3 clamped = clamp(c, 0.0, 1.0);
    float t = voodoo_dither_threshold(px, mode);
    return min(floor(clamped * 31.0 + vec3(t)), vec3(31.0)) / 31.0;
}

float n64_dither_threshold(vec2 px, float mode) {
    if (mode < 0.5) {
        return 0.5;
    }
    ivec2 p = ivec2(floor(mod(px, 4.0)));
    const float k_n64_magic[16] = float[16](
         0.0,  6.0,  9.0, 15.0,
         8.0, 14.0,  1.0,  7.0,
         7.0,  1.0, 14.0,  8.0,
        15.0,  9.0,  6.0,  0.0);
    return (k_n64_magic[p.y * 4 + p.x] + 0.5) * 0.0625;
}

vec3 n64_quantize_rgb555(vec3 c, vec2 px, float mode) {
    vec3 clamped = clamp(c, 0.0, 1.0);
    float t = n64_dither_threshold(px, mode);
    return min(floor(clamped * 31.0 + vec3(t)), vec3(31.0)) / 31.0;
}

vec3 retro_software_palette(vec3 c, vec2 px, float dither_mode,
                            float use_palette) {
    vec3 clamped = clamp(c, 0.0, 1.0);
    if (use_palette < 0.5) {
        return voodoo_quantize_rgb565(clamped, px, dither_mode);
    }
    float t = voodoo_dither_threshold(px, dither_mode);
    float peak = max(clamped.r, max(clamped.g, clamped.b));
    float amp = 0.0625 * min(1.0, peak * 16.0);
    vec3 cd = clamp(clamped + vec3((t - 0.5) * amp), 0.0, 1.0);
    ivec3 qi = ivec3(clamp(floor(cd * 31.0 + 0.5), 0.0, 31.0));
    return texelFetch(lut_sampler, ivec2(qi.b * 32 + qi.r, qi.g), 0).rgb;
}

float ssao_linearize_depth(float z_near, float z_far, float raw_depth) {
    float z = raw_depth * 2.0 - 1.0;
    return (2.0 * z_near * z_far) / max(z_far + z_near - z * (z_far - z_near), 1e-5);
}

vec3 ssao_view_pos(vec2 uv, float z_near, float z_far, float aspect, float tan_hy) {
    float raw_d = texture(scene_depth_sampler, uv).r;
    float lin_z = ssao_linearize_depth(z_near, z_far, raw_d);
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    return vec3(ndc.x * aspect * tan_hy * lin_z, ndc.y * tan_hy * lin_z, lin_z);
}

bool reconstruct_view_geom(vec2 uv, out vec3 p_c, out vec3 nrm,
                           out vec2 scene_sz, out vec2 px_step,
                           out float z_near, out float z_far,
                           out float aspect, out float tan_hy) {
    p_c = vec3(0.0);
    nrm = vec3(0.0, 0.0, 1.0);
    z_near = max(post_controls.ssao_depth.x, 0.5);
    z_far = max(post_controls.ssao_depth.y, z_near + 16.0);
    scene_sz = max(post_controls.ssao_depth.zw, vec2(1.0));
    aspect = scene_sz.x / scene_sz.y;
    tan_hy = max(post_controls.ssao.w, 0.25);
    px_step = max(vec2(1.0) / scene_sz, vec2(1.0 / 4096.0));
    float raw_c = texture(scene_depth_sampler, uv).r;
    if (raw_c <= 0.305 || raw_c >= 0.9998) {
        return false;
    }
    float lin_z = ssao_linearize_depth(z_near, z_far, raw_c);
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0);
    p_c = vec3(ndc.x * aspect * tan_hy * lin_z, ndc.y * tan_hy * lin_z, lin_z);
    vec3 p_r = ssao_view_pos(uv + vec2(px_step.x, 0.0), z_near, z_far, aspect, tan_hy);
    vec3 p_l = ssao_view_pos(uv - vec2(px_step.x, 0.0), z_near, z_far, aspect, tan_hy);
    vec3 p_u = ssao_view_pos(uv - vec2(0.0, px_step.y), z_near, z_far, aspect, tan_hy);
    vec3 p_d = ssao_view_pos(uv + vec2(0.0, px_step.y), z_near, z_far, aspect, tan_hy);
    vec3 ddx = (abs(p_r.z - p_c.z) < abs(p_l.z - p_c.z)) ? (p_r - p_c) : (p_c - p_l);
    vec3 ddy = (abs(p_u.z - p_c.z) < abs(p_d.z - p_c.z)) ? (p_u - p_c) : (p_c - p_d);
    nrm = cross(ddx, ddy);
    float n2 = dot(nrm, nrm);
    if (n2 <= 1e-10) {
        return false;
    }
    nrm *= inversesqrt(n2);
    if (dot(nrm, p_c) > 0.0) {
        nrm = -nrm;
    }
    return true;
}

float eval_ssao(vec2 uv, vec3 p_c, vec3 nrm, vec2 scene_sz, vec2 px_step,
                float z_near, float z_far, float aspect, float tan_hy) {
    float mode = post_controls.ssao.x;
    float strength = clamp(post_controls.ssao.y, 0.0, 2.0);
    if (mode < 0.5 || strength <= 0.001) {
        return 1.0;
    }
    float world_rad = clamp(post_controls.ssao.z, 4.0, 64.0);
    float rad_uv = clamp(world_rad / max(p_c.z * tan_hy * 2.0, 1.0),
                         px_step.y * 2.0, 0.065);
    vec2 jitter_px = uv * scene_sz;
    float ang0 = fract(52.9829189 * fract(dot(jitter_px, vec2(0.06711056, 0.00583715)))) * 6.2831853;
    int steps = (mode > 1.5) ? 4 : 2;
    float occ = 0.0;
    float total_w = 0.0;
    for (int d = 0; d < 4; ++d) {
        float a = ang0 + float(d) * 1.5707963;
        vec2 dir_uv = vec2(cos(a) / aspect, sin(a));
        float max_h = 0.0;
        for (int s = 1; s <= steps; ++s) {
            float frac = (float(s) - 0.35) / float(steps);
            vec2 s_uv = uv + dir_uv * (rad_uv * frac);
            if (s_uv.x <= 0.001 || s_uv.x >= 0.999 || s_uv.y <= 0.001 || s_uv.y >= 0.999) {
                continue;
            }
            vec3 p_s = ssao_view_pos(s_uv, z_near, z_far, aspect, tan_hy);
            vec3 diff = p_s - p_c;
            float dist = length(diff);
            if (dist > 0.25 && dist < world_rad * 2.2) {
                float horiz = dot(diff / dist, nrm);
                float falloff = clamp(1.0 - dist / (world_rad * 2.2), 0.0, 1.0);
                max_h = max(max_h, clamp(horiz - 0.12, 0.0, 1.0) * falloff);
            }
        }
        occ += max_h;
        total_w += 1.0;
    }
    float ao = 1.0 - clamp((occ / max(total_w, 1.0)) * strength * 1.25, 0.0, 0.78);
    float dist_fade = smoothstep(2400.0, 600.0, p_c.z);
    return mix(1.0, ao, dist_fade);
}

// REND-14: Short-range screen-space contact shadow raymarch along primary light direction.
// Excludes viewmodels (raw_c <= 0.305) and sky (raw_c >= 0.9998).
float eval_contact_shadow(vec2 uv, vec3 p_c, vec3 nrm, vec2 scene_sz,
                          float z_near, float z_far, float aspect, float tan_hy) {
    if (post_controls.r14_contact.w < 0.5 || post_controls.r18_grade.z <= 0.001) {
        return 1.0;
    }
    float dist_fade = smoothstep(1800.0, 480.0, p_c.z) * smoothstep(4.0, 20.0, p_c.z);
    if (dist_fade <= 0.01) {
        return 1.0;
    }
    vec3 ldir = post_controls.r14_contact.xyz;
    float l2 = dot(ldir, ldir);
    if (l2 < 1e-6) {
        return 1.0;
    }
    ldir *= inversesqrt(l2);
    float ndl = dot(nrm, ldir);
    if (ndl <= 0.04) {
        return 1.0;
    }
    float max_dist = clamp(post_controls.r18_grade.w, 4.0, 96.0);
    float thickness = clamp(2.5 + p_c.z * 0.018, 2.5, 16.0);
    float jitter = fract(52.9829189 *
                         fract(dot(uv * scene_sz, vec2(0.06711056, 0.00583715))));
    float occ = 0.0;
    const int k_steps = 8;
    for (int s = 0; s < k_steps; ++s) {
        float t = (float(s) + 0.35 + 0.55 * jitter) / float(k_steps);
        vec3 p_step = p_c + ldir * (t * max_dist);
        if (p_step.z <= z_near + 0.5) {
            break;
        }
        vec2 ndc = vec2(p_step.x / (p_step.z * aspect * tan_hy),
                        p_step.y / (p_step.z * tan_hy));
        vec2 suv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (suv.x <= 0.002 || suv.x >= 0.998 || suv.y <= 0.002 || suv.y >= 0.998) {
            break;
        }
        float raw_s = texture(scene_depth_sampler, suv).r;
        if (raw_s <= 0.305 || raw_s >= 0.9998) {
            continue;
        }
        float z_s = ssao_linearize_depth(z_near, z_far, raw_s);
        float dz = p_step.z - z_s;
        if (dz > 0.35 && dz < thickness) {
            float edge_fade = 1.0 - smoothstep(thickness * 0.55, thickness, dz);
            occ = max(occ, edge_fade * (1.0 - t * 0.35));
        }
    }
    float strength = clamp(post_controls.r18_grade.z, 0.0, 1.0);
    float ndl_gate = smoothstep(0.04, 0.24, ndl);
    return 1.0 - occ * strength * dist_fade * ndl_gate * 0.68;
}

// REND-19: Contrast-Adaptive Sharpening (CAS) upscale/refinement filter.
vec3 eval_cas(vec2 tc, vec3 center, float sharp_in) {
    float sharp = clamp(sharp_in, 0.0, 1.0);
    if (sharp <= 0.001) {
        return center;
    }
    vec2 scene_sz = max(post_controls.ssao_depth.zw, vec2(1.0));
    vec2 px = max(vec2(1.0) / scene_sz, vec2(1.0 / 4096.0));
    vec3 n = sanitize_hdr(texture(scene_sampler, clamp(tc + vec2(0.0, -px.y), vec2(0.001), vec2(0.999))).rgb);
    vec3 s = sanitize_hdr(texture(scene_sampler, clamp(tc + vec2(0.0,  px.y), vec2(0.001), vec2(0.999))).rgb);
    vec3 w = sanitize_hdr(texture(scene_sampler, clamp(tc + vec2(-px.x, 0.0), vec2(0.001), vec2(0.999))).rgb);
    vec3 e = sanitize_hdr(texture(scene_sampler, clamp(tc + vec2( px.x, 0.0), vec2(0.001), vec2(0.999))).rgb);
    vec3 mn = min(center, min(min(n, s), min(w, e)));
    vec3 mx = max(center, max(max(n, s), max(w, e)));
    vec3 rcp_mx = vec3(1.0) / max(mx, vec3(1e-4));
    vec3 amp = sqrt(clamp(min(mn, vec3(2.0) - mx) * rcp_mx, vec3(0.0), vec3(1.0)));
    float peak = -1.0 / mix(8.0, 5.0, sharp);
    vec3 weight = amp * peak;
    vec3 num = (n + s + w + e) * weight + center;
    vec3 den = vec3(1.0) + 4.0 * weight;
    return clamp(num / max(den, vec3(1e-4)), vec3(0.0), vec3(65000.0));
}

// REND-18: Scotopic dark-adaptation (Purkinje shift in linear light, GL/VK unified).
vec3 apply_scotopic(vec3 lin_rgb, float amount, float exp_v, bool use_adapt) {
    float sc_str = clamp(amount, 0.0, 1.0);
    if (sc_str <= 0.001) {
        return lin_rgb;
    }
    float adapt_dark = 1.0;
    if (use_adapt) {
        float adapt_luma = clamp(0.18 / max(exp_v, 0.05), 0.005, 4.0);
        adapt_dark = 1.0 - clamp((adapt_luma - 0.02) / 0.24, 0.0, 1.0);
    }
    float pix_luma = calc_luma(lin_rgb);
    float rod_luma = max(dot(lin_rgb, vec3(0.058, 0.562, 0.380)), 0.0);
    float pix_dark = 1.0 - clamp((pix_luma - 0.01) / 0.16, 0.0, 1.0);
    float mix_w = clamp(sc_str * adapt_dark * pix_dark * 0.72, 0.0, 0.85);
    float bn_n = fract(52.9829189 * fract(dot(gl_FragCoord.xy + vec2(push_data.time * 17.0), vec2(0.06711056, 0.00583715))));
    float grain = (bn_n - 0.5) * (0.018 * sc_str * adapt_dark);
    return max(mix(lin_rgb, vec3(rod_luma) * vec3(0.78, 0.90, 1.14), mix_w) + vec3(grain), vec3(0.0));
}

vec3 rgb_to_ycocg(vec3 c) {
    return vec3( 0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
                 0.50 * c.r             - 0.50 * c.b,
                -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

vec3 ycocg_to_rgb(vec3 y) {
    float tmp = y.x - y.z;
    return max(vec3(tmp + y.y, y.x + y.z, tmp - y.y), vec3(0.0));
}

// REND-14: Energy-conserving Forward+ Hi-Z SSR (roughness-gated, zero specular double-counting).
vec3 eval_ssr(vec2 uv, vec3 base_rgb, float ssr_mat_w, vec3 p_c, vec3 nrm,
              vec2 scene_sz, vec2 px_step, float z_near, float z_far, float aspect, float tan_hy) {
    if (post_controls.r14_ssr.x < 0.5 || ssr_mat_w <= 0.005) {
        return base_rgb;
    }
    vec3 vdir = normalize(-p_c);
    vec3 rdir = normalize(reflect(-vdir, nrm));
    if (rdir.z < -0.35) {
        return base_rgb;
    }
    float thick = clamp(post_controls.r14_ssr.z, 1.0, 64.0);
    float max_ray = min(480.0, max(120.0, p_c.z * 1.25));
    float jitter = fract(52.9829189 *
                         fract(dot(uv * scene_sz + vec2(push_data.time * 13.0), vec2(0.06711056, 0.00583715))));
    bool hit = false;
    vec2 hit_uv = uv;
    float hit_t = 1.0;
    float prev_t = 0.0;
    for (int s = 1; s <= 18; ++s) {
        float frac = (float(s) - 0.35 + jitter * 0.65) / 18.0;
        float t = max_ray * (frac * frac);
        vec3 sp = p_c + rdir * t;
        if (sp.z <= z_near + 0.5) break;
        vec2 ndc = vec2(sp.x / (sp.z * aspect * tan_hy), sp.y / (sp.z * tan_hy));
        vec2 suv = vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (suv.x <= 0.002 || suv.x >= 0.998 || suv.y <= 0.002 || suv.y >= 0.998) break;
        float sraw = texture(scene_depth_sampler, suv).r;
        if (sraw <= 0.305 || sraw >= 0.9998) { prev_t = t; continue; }
        float sz = ssao_linearize_depth(z_near, z_far, sraw);
        float dz = sp.z - sz;
        if (dz > 0.35 && dz < thick + sp.z * 0.025) {
            float lo = prev_t, hi = t;
            for (int b = 0; b < 4; ++b) {
                float mid = 0.5 * (lo + hi);
                vec3 mp = p_c + rdir * mid;
                vec2 mndc = vec2(mp.x / (mp.z * aspect * tan_hy), mp.y / (mp.z * tan_hy));
                vec2 muv = vec2(mndc.x * 0.5 + 0.5, 0.5 - mndc.y * 0.5);
                float mraw = texture(scene_depth_sampler, clamp(muv, vec2(0.002), vec2(0.998))).r;
                float mz = ssao_linearize_depth(z_near, z_far, mraw);
                if (mp.z > mz) { hi = mid; hit_uv = muv; } else { lo = mid; }
            }
            hit = true;
            hit_t = frac;
            break;
        }
        prev_t = t;
    }
    if (!hit) {
        return base_rgb;
    }
    vec2 edge = min(hit_uv, vec2(1.0) - hit_uv);
    float edge_fade = smoothstep(0.0, 0.12, min(edge.x, edge.y));
    float back_fade = smoothstep(-0.35, 0.25, rdir.z);
    float ray_fade = smoothstep(1.0, 0.35, hit_t);
    vec3 refl = sanitize_hdr(texture(scene_sampler, hit_uv).rgb);
    if (post_controls.r14_ssr.x > 1.5) {
        vec2 cone = px_step * (1.0 + hit_t * 2.5);
        refl = refl * 0.4 + 0.15 * (
            sanitize_hdr(texture(scene_sampler, clamp(hit_uv + vec2(cone.x, 0.0), vec2(0.002), vec2(0.998))).rgb) +
            sanitize_hdr(texture(scene_sampler, clamp(hit_uv - vec2(cone.x, 0.0), vec2(0.002), vec2(0.998))).rgb) +
            sanitize_hdr(texture(scene_sampler, clamp(hit_uv + vec2(0.0, cone.y), vec2(0.002), vec2(0.998))).rgb) +
            sanitize_hdr(texture(scene_sampler, clamp(hit_uv - vec2(0.0, cone.y), vec2(0.002), vec2(0.998))).rgb));
        if (post_controls.r14_ssr.w > 0.5) {
            vec3 hrefl = sanitize_hdr(texture(temporal_hist_sampler, hit_uv).rgb);
            refl = mix(refl, hrefl, 0.25);
        }
    }
    float w = clamp(edge_fade * back_fade * ray_fade * ssr_mat_w, 0.0, 0.78);
    return mix(base_rgb, refl, w);
}

// REND-19: Opt-in Halton-jittered TAA with YCoCg variance clamping & sharpening.
vec3 eval_taa(vec2 uv, vec3 cur_rgb) {
    if (post_controls.r19_taa.x < 0.5 || post_controls.r19_taa.y < 0.5) {
        return cur_rgb;
    }
    float raw_c = texture(scene_depth_sampler, uv).r;
    if (raw_c <= 0.305) {
        return cur_rgb;
    }
    vec4 clip_c = vec4(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0, raw_c * 2.0 - 1.0, 1.0);
    vec4 clip_p = post_controls.r19_reproj * clip_c;
    if (abs(clip_p.w) < 1e-5) {
        return cur_rgb;
    }
    vec3 pndc = clip_p.xyz / clip_p.w;
    if (pndc.z < -1.0 || pndc.z > 1.0) {
        return cur_rgb;
    }
    vec2 prev_uv = vec2(pndc.x * 0.5 + 0.5, 0.5 - pndc.y * 0.5);
    if (prev_uv.x <= 0.001 || prev_uv.x >= 0.999 || prev_uv.y <= 0.001 || prev_uv.y >= 0.999) {
        return cur_rgb;
    }
    vec2 scene_sz = max(post_controls.ssao_depth.zw, vec2(1.0));
    vec2 tx = max(vec2(1.0) / scene_sz, vec2(1.0 / 4096.0));
    vec3 m1 = vec3(0.0), m2 = vec3(0.0);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 nuv = clamp(uv + vec2(float(dx), float(dy)) * tx, vec2(0.001), vec2(0.999));
            vec3 nc = rgb_to_ycocg(sanitize_hdr(texture(scene_sampler, nuv).rgb));
            m1 += nc;
            m2 += nc * nc;
        }
    }
    vec3 mu = m1 * (1.0 / 9.0);
    vec3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mu * mu, vec3(0.0)));
    float vel = length(prev_uv - uv);
    float vel_w = clamp(vel * 24.0, 0.0, 1.0);
    float gamma = mix(1.25, 0.75, vel_w);
    vec3 hist_y = rgb_to_ycocg(sanitize_hdr(texture(temporal_hist_sampler, prev_uv).rgb));
    vec3 clamped_h = ycocg_to_rgb(clamp(hist_y, mu - sigma * gamma, mu + sigma * gamma));
    float alpha = mix(0.86, 0.25, vel_w);
    vec3 resolved = mix(cur_rgb, clamped_h, alpha);
    if (post_controls.r19_taa.z > 0.001) {
        resolved = eval_cas(uv, resolved, post_controls.r19_taa.z * 0.6);
    }
    return resolved;
}

// Depth-reprojected camera-only motion blur with viewmodel exclusion,
// soft tent weighting, and IGN-stratified jitter.
vec3 eval_motion_blur(vec2 uv, vec3 cur_rgb, vec2 frag_px) {
    float mb_scale = post_controls.motion_blur.x;
    float mb_max = post_controls.motion_blur.y;
    int mb_taps = int(post_controls.motion_blur.z + 0.5);
    bool mb_depth = (post_controls.motion_blur.w > 0.5);
    if (mb_taps <= 0 || mb_scale <= 1e-6 || mb_max <= 1e-6) {
        return cur_rgb;
    }
    vec2 vel = vec2(0.0);
    if (mb_depth) {
        float raw_c = texture(scene_depth_sampler, uv).r;
        if (raw_c <= 0.305) {
            return cur_rgb;
        }
        vec4 clip_c = vec4(uv.x * 2.0 - 1.0, (1.0 - uv.y) * 2.0 - 1.0,
                           raw_c * 2.0 - 1.0, 1.0);
        vec4 clip_p = post_controls.r19_reproj * clip_c;
        if (clip_p.w > 1e-4) {
            vec2 pndc = clip_p.xy / clip_p.w;
            vec2 prev_uv = vec2(pndc.x * 0.5 + 0.5, 0.5 - pndc.y * 0.5);
            vel = (uv - prev_uv) * mb_scale;
        } else {
            vel = post_controls.present_fx.xy;
        }
    } else {
        vel = post_controls.present_fx.xy;
    }
    if (any(isnan(vel)) || any(isinf(vel))) {
        return cur_rgb;
    }
    float vlen = length(vel);
    if (vlen < 0.00025) {
        return cur_rgb;
    }
    if (vlen > mb_max) {
        vel *= (mb_max / vlen);
    }
    float ign = fract(52.9829189 * fract(dot(frag_px, vec2(0.06711056, 0.00583715)))) - 0.5;
    float inv_n = 1.0 / float(mb_taps);
    vec3 acc = sanitize_hdr(cur_rgb);
    float wsum = 1.0;
    for (int i = 0; i < 16; ++i) {
        if (i >= mb_taps) {
            break;
        }
        float t = ((float(i) + 0.5 + ign) * inv_n) * 2.0 - 1.0;
        vec2 suv = clamp(uv + vel * t, vec2(0.001), vec2(0.999));
        if (mb_depth) {
            float sraw = texture(scene_depth_sampler, suv).r;
            if (sraw <= 0.305) {
                continue;
            }
        }
        float w = 1.0 - 0.4 * abs(t);
        acc += sanitize_hdr(texture(scene_sampler, suv).rgb) * w;
        wsum += w;
    }
    return acc / max(wsum, 1e-4);
}

vec3 apply_volumetrics(vec3 src_rgb, vec2 uv) {
    float vmode = post_controls.vol.x;
    if (vmode < 0.5) {
        return src_rgb;
    }
    float vdbg = post_controls.vol.y;
    float raw_c = texture(scene_depth_sampler, uv).r;
    if (raw_c <= 0.305) {
        return (vdbg > 0.5) ? vec3(0.0) : src_rgb;
    }
    bool is_sky = (raw_c >= 0.9998);
    float z_near = max(post_controls.ssao_depth.x, 0.5);
    float z_far = max(post_controls.ssao_depth.y, z_near + 16.0);
    float lin_c = is_sky ? post_controls.vol.w : ssao_linearize_depth(z_near, z_far, raw_c);
    float sigma_z = max(lin_c * 0.14, 16.0);
    vec2 scene_sz = max(post_controls.ssao_depth.zw, vec2(1.0));
    vec2 px = max(vec2(1.0) / scene_sz, vec2(1.0 / 4096.0));
    vec4 vol = vec4(0.0, 0.0, 0.0, 1.0);
    if (vmode > 1.5) {
        float slice_c = clamp(log2(max(lin_c, post_controls.vol.z)) * post_controls.vol2.x + post_controls.vol2.y, 0.0, 1.0);
        vec4 acc = texture(vol_froxel_sampler, vec3(uv, slice_c));
        float wsum = 1.0;
        vec2 step_uv = px * 1.5;
        vec2 offs[4] = vec2[4](vec2(step_uv.x, 0.0), vec2(-step_uv.x, 0.0),
                               vec2(0.0, step_uv.y), vec2(0.0, -step_uv.y));
        for (int ti = 0; ti < 4; ++ti) {
            vec2 tuv = clamp(uv + offs[ti], vec2(0.001), vec2(0.999));
            float raw_t = texture(scene_depth_sampler, tuv).r;
            if (raw_t <= 0.305) continue;
            bool t_sky = (raw_t >= 0.9998);
            if (t_sky != is_sky) continue;
            float lin_t = t_sky ? post_controls.vol.w : ssao_linearize_depth(z_near, z_far, raw_t);
            float st = clamp(log2(max(lin_t, post_controls.vol.z)) * post_controls.vol2.x + post_controls.vol2.y, 0.0, 1.0);
            float wz = 0.5 * exp(-abs(lin_t - lin_c) / sigma_z);
            acc += texture(vol_froxel_sampler, vec3(tuv, st)) * wz;
            wsum += wz;
        }
        vol = acc / max(wsum, 1e-4);
        if (is_sky && vdbg < 0.5) {
            if (post_controls.vol2.w < 0.0) {
                vol = vec4(0.0, 0.0, 0.0, 1.0);
            } else {
                vol.a = mix(1.0, vol.a, post_controls.vol2.w);
                vol.rgb *= 0.65;
            }
        }
    } else {
        vec4 acc = vec4(0.0);
        float wsum = 0.0;
        vec2 step_uv = px * 2.0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                vec2 tuv = clamp(uv + vec2(float(dx), float(dy)) * step_uv, vec2(0.001), vec2(0.999));
                float raw_t = texture(scene_depth_sampler, tuv).r;
                if (raw_t <= 0.305) continue;
                bool t_sky = (raw_t >= 0.9998);
                if (t_sky != is_sky) continue;
                float lin_t = t_sky ? post_controls.vol.w : ssao_linearize_depth(z_near, z_far, raw_t);
                float ws = exp(-0.5 * float(dx * dx + dy * dy));
                float wz = exp(-abs(lin_t - lin_c) / sigma_z);
                float w = ws * wz;
                acc += texture(vol_raymarch_sampler, tuv) * w;
                wsum += w;
            }
        }
        vol = (wsum > 1e-4) ? (acc / wsum) : texture(vol_raymarch_sampler, uv);
    }
    if (vdbg > 0.5) {
        vec3 dbg_lin = clamp(max(vol.rgb, vec3(0.0)), 0.0, 1.0);
        return pow(dbg_lin, vec3(1.0 / 2.2));
    }
    return src_rgb * clamp(vol.a, 0.0, 1.0) + max(vol.rgb, vec3(0.0));
}

vec2 postfx_warp_tc(vec2 base_tc) {
    vec2 tc = base_tc;
    if (push_data.waterwarp > 0.5) {
        // The copied scene is sampled in framebuffer coordinates, while
        // OpenGL's GLS_WARP_ENABLE evaluates its sine in the source render
        // target's texture orientation. Its top-origin 2D projection also
        // makes the texture-space Y offset point opposite framebuffer Y.
        vec2 amp = post_controls.uw_warp.xy;
        vec2 phase = post_controls.uw_warp.zw;
        float t = push_data.time * post_controls.present_fx3.w;
        vec2 uw_inset = clamp(amp, vec2(0.0), vec2(0.045));
        tc = tc * (vec2(1.0) - 2.0 * uw_inset) + uw_inset;
        vec2 warp_tc = vec2(tc.x, 1.0 - tc.y);
        vec2 warp_offset = amp * sin(warp_tc.yx * phase + t);
        tc = clamp(tc + warp_offset * vec2(1.0, -1.0), vec2(0.001), vec2(0.999));
    }
    return tc;
}

vec4 grade_sample_color(vec2 tc, vec4 color) {
    if (post_controls.present_fx.w > 0.001) {
        float uw_b = clamp(post_controls.present_fx.w, 0.0, 1.0);
        vec2 uw_dir = (tc - vec2(0.5)) * (post_controls.present_fx2.a * uw_b);
        float uw_r = texture(scene_sampler, clamp(tc + uw_dir, vec2(0.001), vec2(0.999))).r;
        float uw_bch = texture(scene_sampler, clamp(tc - uw_dir, vec2(0.001), vec2(0.999))).b;
        color.rgb = vec3(mix(color.rgb.r, uw_r, 0.75 * uw_b),
                         color.rgb.g,
                         mix(color.rgb.b, uw_bch, 0.75 * uw_b));
        color.rgb *= mix(vec3(1.0), post_controls.present_fx2.rgb, uw_b);
        color.rgb += post_controls.uw_inscatter.rgb * (uw_b * (post_controls.hdr_out.x > 0.5 ? 1.0 : 2.2));
    }
    color.rgb = sanitize_hdr(color.rgb);
    if (post_controls.hdr.w > 0.5) {
        if (post_controls.hdr_out.x < 0.5) {
            color.rgb = scene_to_linear(color.rgb, post_controls.hdr.z);
        }
        if (push_data.bloom_final.w > 0.5) {
            float scene_luma = calc_luma(color.rgb);
            color.rgb = max(mix(vec3(scene_luma), color.rgb,
                                push_data.bloom_final.y), vec3(0.0));
            if (push_data.bloom_final.x > 0.0) {
                vec3 bloom_tex = sanitize_hdr(textureLod(bloom_sampler, tc, 0.0).rgb);
                float bloom_luma = calc_luma(bloom_tex);
                bloom_tex = max(mix(vec3(bloom_luma), bloom_tex,
                                    push_data.bloom_final.z), vec3(0.0));
                color.rgb += bloom_tex * push_data.bloom_final.x;
            }
        }
        float exp_v = current_exposure();
        color.rgb = max(color.rgb * exp_v, vec3(0.0));
        if (post_controls.r18_grade.x > 0.001) {
            color.rgb = apply_scotopic(color.rgb, post_controls.r18_grade.x, exp_v, true);
        }
        if (post_controls.hdr_out.w < 0.5) {
            color.rgb = tonemap_apply(color.rgb, post_controls.hdr_precomputed.z,
                                      post_controls.hdr.y,
                                      post_controls.hdr_precomputed.w);
            color.rgb = linear_to_display(color.rgb, post_controls.hdr.z,
                                          post_controls.hdr_precomputed.x);
        }
    } else {
        if (push_data.bloom_final.w > 0.5) {
            float scene_luma = calc_luma(color.rgb);
            color.rgb = max(mix(vec3(scene_luma), color.rgb,
                                push_data.bloom_final.y), vec3(0.0));
            if (push_data.bloom_final.x > 0.0) {
                vec3 bloom_tex = sanitize_hdr(textureLod(bloom_sampler, tc, 0.0).rgb);
                float bloom_luma = calc_luma(bloom_tex);
                bloom_tex = max(mix(vec3(bloom_luma), bloom_tex,
                                    push_data.bloom_final.z), vec3(0.0));
                color.rgb += bloom_tex * push_data.bloom_final.x;
            }
        }
        if (post_controls.r18_grade.x > 0.001) {
            vec3 lin_sc = (post_controls.hdr_out.x > 0.5)
                ? max(color.rgb, vec3(0.0))
                : scene_to_linear(max(color.rgb, vec3(0.0)), post_controls.hdr.z);
            lin_sc = apply_scotopic(lin_sc, post_controls.r18_grade.x, 1.0, false);
            color.rgb = (post_controls.hdr_out.x > 0.5)
                ? lin_sc
                : linear_to_srgb_iec(clamp(lin_sc, 0.0, 1.0));
        }
        if (post_controls.hdr_out.x > 0.5 && post_controls.hdr_out.w < 0.5) {
            color.rgb = linear_to_srgb_iec(clamp(color.rgb, 0.0, 1.0));
        }
    }
    if (push_data.color_enabled > 0.5) {
        // Keep the OpenGL color-correction order: contrast, brightness,
        // saturation, then tint. Alpha remains the copied scene alpha.
        color.rgb = (color.rgb - vec3(0.5)) * push_data.contrast + vec3(0.5);
        color.rgb += push_data.brightness;
        float luma = calc_luma(color.rgb);
        color.rgb = mix(vec3(luma), color.rgb, push_data.saturation);
        color.rgb *= push_data.tint.rgb;
    }
    if (push_data.split_params.x > 0.0) {
        // Match OpenGL's postfx split-toning order after colour correction.
        float luma = calc_luma(color.rgb);
        float balance = clamp(push_data.split_params.y, -1.0, 1.0);
        float pivot = 0.5 + balance * 0.5;
        float weight = smoothstep(pivot - 0.25, pivot + 0.25, luma);
        vec3 toned = mix(color.rgb * push_data.split_shadow.rgb,
                         color.rgb * push_data.split_highlight.rgb, weight);
        color.rgb = mix(color.rgb, toned, push_data.split_params.x);
    }
    if (push_data.lut_params.x > 0.0 && push_data.lut_params.y > 1.0 &&
        post_controls.hdr_out.w < 0.5) {
        // Match OpenGL's 2D NxN LUT strip interpolation after split toning.
        vec3 lut_color = clamp(color.rgb, 0.0, 1.0);
        float size = push_data.lut_params.y;
        float slice = lut_color.b * (size - 1.0);
        float slice0 = floor(slice);
        float slice1 = min(slice0 + 1.0, size - 1.0);
        float t = slice - slice0;
        // These are texel-space coordinates within a single NxN slice.
        // Divide only after adding the slice origin, matching OpenGL's
        // post-process shader for both horizontal and vertical LUT strips.
        float u = lut_color.r * (size - 1.0) + 0.5;
        float v = lut_color.g * (size - 1.0) + 0.5;
        vec2 uv0;
        vec2 uv1;
        if (push_data.lut_params.z < push_data.lut_params.w) {
            uv0 = vec2((slice0 * size + u) * push_data.lut_params.z,
                       v * push_data.lut_params.w);
            uv1 = vec2((slice1 * size + u) * push_data.lut_params.z,
                       v * push_data.lut_params.w);
        } else {
            uv0 = vec2(u * push_data.lut_params.z,
                       (slice0 * size + v) * push_data.lut_params.w);
            uv1 = vec2(u * push_data.lut_params.z,
                       (slice1 * size + v) * push_data.lut_params.w);
        }
        vec3 graded = mix(texture(lut_sampler, uv0).rgb,
                           texture(lut_sampler, uv1).rgb, t);
        color.rgb = mix(color.rgb, graded, push_data.lut_params.x);
    }
    if (post_controls.hdr_out.w < 0.5) {
        color.rgb = apply_display_gamma(color.rgb, post_controls.hdr_precomputed.y);
    }
    return color;
}

vec4 grade_sample_retro(vec2 base_tc) {
    vec2 tc = postfx_warp_tc(base_tc);
    return grade_sample_color(tc, texture(scene_sampler, tc));
}

void main() {
    // Pass 1 of linear-light auto-exposure: reduce mip 0 of the scene into a
    // 16x16 log-luminance grid (64x64 = 4096 stratified viewport samples).
    // Each sample is linearized via scene_to_linear BEFORE log/averaging so
    // Jensen's inequality never biases high-contrast scenes.
    if (push_data.bloom_final.w < -2.5) {
        vec2 cell = floor(gl_FragCoord.xy) / 16.0;
        float luma_lo = max(post_controls.auto_exposure.y * 0.25, 1e-4);
        float luma_hi = max(post_controls.auto_exposure.z * 4.0, 1.0);
        float log_sum = 0.0;
        for (int sy = 0; sy < 4; ++sy) {
            for (int sx = 0; sx < 4; ++sx) {
                vec2 uv = cell + (vec2(float(sx), float(sy)) + vec2(0.5)) / 64.0;
                vec3 s = sanitize_hdr(textureLod(scene_sampler, uv, 0.0).rgb);
                if (post_controls.hdr_out.x < 0.5) {
                    s = scene_to_linear(s, post_controls.hdr.z);
                }
                float l = clamp(calc_luma(s), luma_lo, luma_hi);
                log_sum += log(l);
            }
        }
        // Bias by +10.0 so the stored log-luminance stays strictly positive
        // even on unsigned float targets (e.g. R11G11B10F).
        float avg_log = log_sum * 0.0625 + 10.0;
        out_color = vec4(avg_log, avg_log, avg_log, 1.0);
        return;
    }
    if (push_data.bloom_final.w < -1.5) {
        vec2 output_size = max(push_data.output_size, vec2(1.0));
        vec2 tc = gl_FragCoord.xy / output_size;
        // Match OpenGL's GLS_BLOOM_SHOW preview: display the completed
        // multi-level bloom buffer with bloom saturation and intensity applied,
        // tonemapped when HDR is enabled so linear bloom stays readable.
        vec3 bloom_vis = sanitize_hdr(textureLod(scene_sampler, tc, 0.0).rgb);
        float bloom_luma = calc_luma(bloom_vis);
        bloom_vis = max(mix(vec3(bloom_luma), bloom_vis,
                            push_data.bloom_final.z), vec3(0.0));
        bloom_vis *= push_data.bloom_final.x;
        if (post_controls.hdr.w > 0.5) {
            bloom_vis = max(bloom_vis * current_exposure(), vec3(0.0));
            bloom_vis = tonemap_apply(bloom_vis, post_controls.hdr_precomputed.z,
                                      post_controls.hdr.y,
                                      post_controls.hdr_precomputed.w);
            bloom_vis = linear_to_display(bloom_vis, post_controls.hdr.z,
                                          post_controls.hdr_precomputed.x);
        }
        bloom_vis = apply_display_gamma(bloom_vis, post_controls.hdr_precomputed.y);
        out_color = vec4(bloom_vis, 1.0);
        return;
    }
    // Pass 2 of linear-light auto-exposure: 8x8 bilinear taps across the 16x16
    // log-luminance target recover exact geometric-mean linear luminance.
    if (push_data.bloom_final.w < -0.5) {
        float log_sum = 0.0;
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 8; ++x) {
                vec2 uv = (vec2(float(x), float(y)) * 2.0 + vec2(1.0)) / 16.0;
                log_sum += textureLod(scene_sampler, uv, 0.0).r;
            }
        }
        float avg_log = (log_sum / 64.0) - 10.0;
        float luma = (isnan(avg_log) || isinf(avg_log))
            ? post_controls.auto_exposure.y : exp(avg_log);
        luma = clamp(luma, post_controls.auto_exposure.y,
                     post_controls.auto_exposure.z);
        float target = clamp((0.18 * post_controls.hdr.x) / max(luma, 1e-4),
                             0.05, 16.0);
        float previous = texture(lut_sampler, vec2(0.5)).r;
        float alpha = clamp(post_controls.auto_exposure.w, 0.0, 1.0);
        float exposure = target;
        if (!(isnan(previous) || isinf(previous)) && previous > 0.0 &&
            alpha < 0.9999) {
            float alpha_eff = (target < previous)
                ? (1.0 - pow(max(1.0 - alpha, 0.0), 1.5))
                : alpha;
            exposure = mix(previous, target, clamp(alpha_eff, 0.0, 1.0));
        }
        exposure = clamp(exposure, 0.05, 16.0);
        out_color = vec4(exposure, exposure, exposure, 1.0);
        return;
    }
    vec2 output_size = max(push_data.output_size, vec2(1.0));
    vec2 frag_local = gl_FragCoord.xy - post_controls.present_fx3.yz;
    vec2 base_tc = frag_local / output_size;
    vec4 color;
    if (post_controls.voodoo.x > 0.5 && post_controls.vol.y < 0.5) {
        float retro_mode = post_controls.voodoo.x;
        vec2 v_virt = max(post_controls.voodoo2.xy, vec2(1.0));
        vec2 v_inv = post_controls.voodoo2.zw;
        vec2 v_px = floor(base_tc * v_virt);
        float v_min_x = 0.5 * v_inv.x;
        float v_max_x = 1.0 - v_min_x;
        float v_min_y = 0.5 * v_inv.y;
        float v_max_y = 1.0 - v_min_y;
        float v_y = clamp((v_px.y + 0.5) * v_inv.y, v_min_y, v_max_y);
        float v_dither = post_controls.voodoo.y;
        float v_param = post_controls.voodoo.z;
        vec2 uv0 = vec2(clamp((v_px.x + 0.5) * v_inv.x, v_min_x, v_max_x), v_y);
        vec4 s0 = grade_sample_retro(uv0);
        vec3 retro_col;
        if (retro_mode < 1.5) {
            vec3 q0 = voodoo_quantize_rgb565(s0.rgb, v_px, v_dither);
            retro_col = q0;
            if (v_param > 0.001) {
                vec2 uvm2 = vec2(clamp((v_px.x - 1.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvm1 = vec2(clamp((v_px.x - 0.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvp1 = vec2(clamp((v_px.x + 1.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvp2 = vec2(clamp((v_px.x + 2.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec3 qm2 = voodoo_quantize_rgb565(grade_sample_retro(uvm2).rgb, v_px + vec2(-2.0, 0.0), v_dither);
                vec3 qm1 = voodoo_quantize_rgb565(grade_sample_retro(uvm1).rgb, v_px + vec2(-1.0, 0.0), v_dither);
                vec3 qp1 = voodoo_quantize_rgb565(grade_sample_retro(uvp1).rgb, v_px + vec2( 1.0, 0.0), v_dither);
                vec3 qp2 = voodoo_quantize_rgb565(grade_sample_retro(uvp2).rgb, v_px + vec2( 2.0, 0.0), v_dither);
                vec3 filtered = (qm2 + qp2) * 0.125 + (qm1 + q0 + qp1) * 0.25;
                retro_col = mix(q0, filtered, v_param);
            }
        } else if (retro_mode < 2.5) {
            retro_col = retro_software_palette(s0.rgb, v_px, v_dither, v_param);
        } else if (retro_mode < 3.5) {
            retro_col = retro_quantize_rgb555(s0.rgb, v_px, v_dither);
        } else {
            vec3 q0 = n64_quantize_rgb555(s0.rgb, v_px, v_dither);
            retro_col = q0;
            if (v_param > 0.001) {
                vec2 uvm2 = vec2(clamp((v_px.x - 1.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvm1 = vec2(clamp((v_px.x - 0.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvp1 = vec2(clamp((v_px.x + 1.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvp2 = vec2(clamp((v_px.x + 2.5) * v_inv.x, v_min_x, v_max_x), v_y);
                float v_y_up = clamp((v_px.y - 0.5) * v_inv.y, v_min_y, v_max_y);
                float v_y_dn = clamp((v_px.y + 1.5) * v_inv.y, v_min_y, v_max_y);
                vec3 qm2 = n64_quantize_rgb555(grade_sample_retro(uvm2).rgb, v_px + vec2(-2.0, 0.0), v_dither);
                vec3 qm1 = n64_quantize_rgb555(grade_sample_retro(uvm1).rgb, v_px + vec2(-1.0, 0.0), v_dither);
                vec3 qp1 = n64_quantize_rgb555(grade_sample_retro(uvp1).rgb, v_px + vec2( 1.0, 0.0), v_dither);
                vec3 qp2 = n64_quantize_rgb555(grade_sample_retro(uvp2).rgb, v_px + vec2( 2.0, 0.0), v_dither);
                vec3 qup = n64_quantize_rgb555(grade_sample_retro(vec2(uv0.x, v_y_up)).rgb, v_px + vec2(0.0, -1.0), v_dither);
                vec3 qdn = n64_quantize_rgb555(grade_sample_retro(vec2(uv0.x, v_y_dn)).rgb, v_px + vec2(0.0,  1.0), v_dither);
                vec3 h_filt = (qm2 + qp2) * 0.125 + (qm1 + q0 + qp1) * 0.25;
                vec3 vi_col = h_filt * 0.75 + (qup + qdn) * 0.125;
                retro_col = mix(q0, vi_col, v_param);
            }
        }
        if (abs(post_controls.voodoo.w - 1.0) > 0.0001) {
            retro_col = mix(vec3(0.0),
                             pow(max(retro_col, vec3(1e-12)), vec3(post_controls.voodoo.w)),
                             greaterThan(retro_col, vec3(0.0)));
        }
        color = vec4(retro_col, s0.a);
    } else {
        vec2 tc = postfx_warp_tc(base_tc);
        vec4 raw_c = texture(scene_sampler, tc);
        if (post_controls.motion_blur.z > 0.5 && post_controls.motion_blur.x > 1e-6) {
            raw_c.rgb = eval_motion_blur(tc, raw_c.rgb, frag_local);
        }
        if (post_controls.r19_taa.x > 0.5) {
            raw_c.rgb = eval_taa(tc, sanitize_hdr(raw_c.rgb));
        } else if (post_controls.r18_grade.y > 0.001) {
            raw_c.rgb = eval_cas(tc, sanitize_hdr(raw_c.rgb), post_controls.r18_grade.y);
        }
        float ssr_w = clamp(raw_c.a, 0.0, 1.0);
        bool need_ss_geom = (post_controls.r14_ssr.x > 0.5 && ssr_w > 0.005) ||
                            (post_controls.ssao.x > 0.5 && post_controls.ssao.y > 0.001) ||
                            (post_controls.r14_contact.w > 0.5 && post_controls.r18_grade.z > 0.001);
        if (need_ss_geom) {
            vec3 ss_p_c, ss_nrm;
            vec2 ss_scene_sz, ss_px_step;
            float ss_zn, ss_zf, ss_asp, ss_thy;
            if (reconstruct_view_geom(tc, ss_p_c, ss_nrm, ss_scene_sz, ss_px_step,
                                      ss_zn, ss_zf, ss_asp, ss_thy)) {
                if (post_controls.r14_ssr.x > 0.5) {
                    raw_c.rgb = eval_ssr(tc, sanitize_hdr(raw_c.rgb), ssr_w,
                                         ss_p_c, ss_nrm, ss_scene_sz, ss_px_step,
                                         ss_zn, ss_zf, ss_asp, ss_thy);
                }
                if (post_controls.ssao.x > 0.5) {
                    raw_c.rgb *= eval_ssao(tc, ss_p_c, ss_nrm, ss_scene_sz, ss_px_step,
                                           ss_zn, ss_zf, ss_asp, ss_thy);
                }
                if (post_controls.r14_contact.w > 0.5) {
                    raw_c.rgb *= eval_contact_shadow(tc, ss_p_c, ss_nrm, ss_scene_sz,
                                                     ss_zn, ss_zf, ss_asp, ss_thy);
                }
            }
        }
        if (post_controls.vol.x > 0.5) {
            raw_c.rgb = apply_volumetrics(raw_c.rgb, tc);
            if (post_controls.vol.y > 0.5) {
                out_color = vec4(clamp(sanitize_hdr(raw_c.rgb), 0.0, 1.0), 1.0);
                return;
            }
        }
        color = grade_sample_color(tc, raw_c);
        if (post_controls.present_fx.w > 0.001 && post_controls.present_fx3.x > 0.001) {
            vec2 vp = (base_tc - vec2(0.5)) * 2.0;
            float vig = clamp(1.0 - dot(vp, vp) * (0.38 * post_controls.present_fx3.x * post_controls.present_fx.w), 0.35, 1.0);
            color.rgb *= vig;
        }
        if (post_controls.present_fx.z > 0.001) {
            vec2 tx = 1.0 / output_size;
            vec3 cl = texture(scene_sampler, clamp(base_tc + vec2(-tx.x, 0.0), vec2(0.0), vec2(1.0))).rgb;
            vec3 cr = texture(scene_sampler, clamp(base_tc + vec2( tx.x, 0.0), vec2(0.0), vec2(1.0))).rgb;
            vec3 cu = texture(scene_sampler, clamp(base_tc + vec2(0.0, -tx.y), vec2(0.0), vec2(1.0))).rgb;
            vec3 cd = texture(scene_sampler, clamp(base_tc + vec2(0.0,  tx.y), vec2(0.0), vec2(1.0))).rgb;
            float edge = length(cl - cr) + length(cu - cd);
            float ink = smoothstep(0.18, 0.55, edge) * clamp(post_controls.present_fx.z, 0.0, 1.0);
            color.rgb *= (1.0 - 0.85 * ink);
        }
        if (push_data.split_params.z > 0.5) {
            vec2 bp = floor(mod(frag_local, 4.0));
            float b2 = mod(bp.x, 2.0) * 2.0 + mod(bp.y, 2.0);
            float b4 = floor(bp.x * 0.5) * 2.0 + floor(bp.y * 0.5);
            float d = (mod(b2 * 3.0, 4.0) * 4.0 + mod(b4 * 3.0, 4.0) + 0.5) / 16.0 - 0.5;
            color.rgb = floor(clamp(color.rgb, 0.0, 1.0) * 31.0 + d + 0.5) / 31.0;
        }
        if (post_controls.hdr_out.z > 0.5) {
            vec2 uv = base_tc;
            if (post_controls.hdr_out.z < 1.5) {
                float peak_norm = clamp(post_controls.hdr_out2.y / 1000.0, 0.25, 4.0);
                float pw_norm = clamp(post_controls.hdr_out2.x / 400.0, 0.2, 1.0);
                vec3 cal = vec3(0.08);
                if (uv.x < 0.5) {
                    float step_idx = floor(uv.y * 8.0);
                    cal = vec3(step_idx / 28.0);
                } else {
                    float bg = clamp(0.75 + 0.15 * peak_norm, 0.75, 0.96);
                    float patch_v = clamp(bg + 0.06, 0.82, 1.0);
                    bool in_patch = (uv.x > 0.62 && uv.x < 0.88 && uv.y > 0.25 && uv.y < 0.75);
                    cal = vec3(in_patch ? patch_v : bg);
                    if (uv.y < 0.12) {
                        cal = vec3(pw_norm);
                    }
                }
                color.rgb = cal;
            } else {
                float ramp = uv.x;
                if (uv.y < 0.33) {
                    color.rgb = vec3(linear_to_srgb_iec(vec3(ramp)).r);
                } else if (uv.y < 0.66) {
                    color.rgb = vec3(ramp);
                } else {
                    color.rgb = vec3(floor(ramp * 16.0) / 15.0);
                }
            }
        }
        if (post_controls.hdr_out.w > 1.5) {
            vec3 lin_in = (post_controls.hdr.w > 0.5 || post_controls.hdr_out.x > 0.5)
                ? max(color.rgb, vec3(0.0))
                : srgb_to_linear_iec(clamp(color.rgb, 0.0, 1.0));
            vec3 nits709 = compress_peak_nits(lin_in, post_controls.hdr_out2.x, post_controls.hdr_out2.y);
            color.rgb = nits_to_pq(rec709_to_rec2020(nits709));
        } else if (post_controls.hdr_out.w > 0.5) {
            vec3 lin_in = (post_controls.hdr.w > 0.5 || post_controls.hdr_out.x > 0.5)
                ? max(color.rgb, vec3(0.0))
                : srgb_to_linear_iec(clamp(color.rgb, 0.0, 1.0));
            vec3 nits709 = compress_peak_nits(lin_in, post_controls.hdr_out2.x, post_controls.hdr_out2.y);
            color.rgb = nits709 / 80.0;
        }
        if (post_controls.hdr_out.y > 0.5 && post_controls.hdr_out.w < 0.5) {
            vec2 dpx = frag_local;
            float ign1 = fract(52.9829189 * fract(dot(dpx, vec2(0.06711056, 0.00583715))));
            float ign2 = fract(52.9829189 * fract(dot(dpx + vec2(17.0, 31.0), vec2(0.06711056, 0.00583715))));
            color.rgb += ((ign1 + ign2) - 1.0) * (1.0 / 255.0);
        }
    }
    float out_a = (post_controls.r14_ssr.x > 0.5) ? 1.0 : color.a;
    if (post_controls.hdr_out.w > 0.5 && post_controls.hdr_out.w < 1.5) {
        out_color = vec4(sanitize_hdr(color.rgb), out_a);
    } else {
        out_color = vec4(clamp(sanitize_hdr(color.rgb), 0.0, 1.0), out_a);
    }
}
