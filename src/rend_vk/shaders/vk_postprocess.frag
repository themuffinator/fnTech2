#version 450

layout(set = 0, binding = 0) uniform sampler2D scene_sampler;
layout(set = 0, binding = 1) uniform sampler2D lut_sampler;
layout(set = 0, binding = 2) uniform sampler2D bloom_sampler;
layout(set = 1, binding = 1) uniform sampler2D auto_exposure_sampler;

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

vec4 grade_sample(vec2 base_tc) {
    vec2 tc = base_tc;
    if (push_data.waterwarp > 0.5) {
        // The copied scene is sampled in framebuffer coordinates, while
        // OpenGL's GLS_WARP_ENABLE evaluates its sine in the source render
        // target's texture orientation. Its top-origin 2D projection also
        // makes the texture-space Y offset point opposite framebuffer Y.
        vec2 warp_tc = vec2(tc.x, 1.0 - tc.y);
        vec2 warp_offset = 0.0025 * sin(
            warp_tc.yx * 31.41592653589793 + push_data.time);
        tc += warp_offset * vec2(1.0, -1.0);
    }

    vec4 color = texture(scene_sampler, tc);
    color.rgb = sanitize_hdr(color.rgb);
    if (post_controls.hdr.w > 0.5) {
        // Linearize scene first so HDR bloom adds physically in linear light
        // before exposure, tone mapping, and output gamma encoding.
        // hdr.y = 1 / ACES(white_point), hdr_precomputed.x = 1 / hdr_gamma,
        // hdr_precomputed.y = display_gamma, hdr_precomputed.z = tonemap mode,
        // hdr_precomputed.w = white_point.
        color.rgb = scene_to_linear(color.rgb, post_controls.hdr.z);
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
        color.rgb = max(color.rgb * current_exposure(), vec3(0.0));
        color.rgb = tonemap_apply(color.rgb, post_controls.hdr_precomputed.z,
                                  post_controls.hdr.y,
                                  post_controls.hdr_precomputed.w);
        color.rgb = linear_to_display(color.rgb, post_controls.hdr.z,
                                      post_controls.hdr_precomputed.x);
    } else if (push_data.bloom_final.w > 0.5) {
        float scene_luma = calc_luma(color.rgb);
        color.rgb = max(mix(vec3(scene_luma), color.rgb,
                            push_data.bloom_final.y), vec3(0.0));
        // The progressive downsample/upsample pyramid accumulates all active
        // octaves back into level zero, so the final composite needs only a
        // single mip-0 bilinear fetch regardless of vk_bloom_levels.
        if (push_data.bloom_final.x > 0.0) {
            vec3 bloom_tex = sanitize_hdr(textureLod(bloom_sampler, tc, 0.0).rgb);
            float bloom_luma = calc_luma(bloom_tex);
            bloom_tex = max(mix(vec3(bloom_luma), bloom_tex,
                                push_data.bloom_final.z), vec3(0.0));
            color.rgb += bloom_tex * push_data.bloom_final.x;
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
    if (push_data.lut_params.x > 0.0 && push_data.lut_params.y > 1.0) {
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
    color.rgb = apply_display_gamma(color.rgb, post_controls.hdr_precomputed.y);
    return color;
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
                s = scene_to_linear(s, post_controls.hdr.z);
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
    vec2 base_tc = gl_FragCoord.xy / output_size;
    vec4 color;
    if (post_controls.voodoo.x > 0.5) {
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
        vec4 s0 = grade_sample(uv0);
        vec3 retro_col;
        if (retro_mode < 1.5) {
            vec3 q0 = voodoo_quantize_rgb565(s0.rgb, v_px, v_dither);
            retro_col = q0;
            if (v_param > 0.001) {
                vec2 uvm2 = vec2(clamp((v_px.x - 1.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvm1 = vec2(clamp((v_px.x - 0.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvp1 = vec2(clamp((v_px.x + 1.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec2 uvp2 = vec2(clamp((v_px.x + 2.5) * v_inv.x, v_min_x, v_max_x), v_y);
                vec3 qm2 = voodoo_quantize_rgb565(grade_sample(uvm2).rgb, v_px + vec2(-2.0, 0.0), v_dither);
                vec3 qm1 = voodoo_quantize_rgb565(grade_sample(uvm1).rgb, v_px + vec2(-1.0, 0.0), v_dither);
                vec3 qp1 = voodoo_quantize_rgb565(grade_sample(uvp1).rgb, v_px + vec2( 1.0, 0.0), v_dither);
                vec3 qp2 = voodoo_quantize_rgb565(grade_sample(uvp2).rgb, v_px + vec2( 2.0, 0.0), v_dither);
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
                vec3 qm2 = n64_quantize_rgb555(grade_sample(uvm2).rgb, v_px + vec2(-2.0, 0.0), v_dither);
                vec3 qm1 = n64_quantize_rgb555(grade_sample(uvm1).rgb, v_px + vec2(-1.0, 0.0), v_dither);
                vec3 qp1 = n64_quantize_rgb555(grade_sample(uvp1).rgb, v_px + vec2( 1.0, 0.0), v_dither);
                vec3 qp2 = n64_quantize_rgb555(grade_sample(uvp2).rgb, v_px + vec2( 2.0, 0.0), v_dither);
                vec3 qup = n64_quantize_rgb555(grade_sample(vec2(uv0.x, v_y_up)).rgb, v_px + vec2(0.0, -1.0), v_dither);
                vec3 qdn = n64_quantize_rgb555(grade_sample(vec2(uv0.x, v_y_dn)).rgb, v_px + vec2(0.0,  1.0), v_dither);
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
        color = grade_sample(base_tc);
        if (push_data.split_params.z > 0.5) {
            vec2 bp = floor(mod(gl_FragCoord.xy, 4.0));
            float b2 = mod(bp.x, 2.0) * 2.0 + mod(bp.y, 2.0);
            float b4 = floor(bp.x * 0.5) * 2.0 + floor(bp.y * 0.5);
            float d = (mod(b2 * 3.0, 4.0) * 4.0 + mod(b4 * 3.0, 4.0) + 0.5) / 16.0 - 0.5;
            color.rgb = floor(clamp(color.rgb, 0.0, 1.0) * 31.0 + d + 0.5) / 31.0;
        }
    }
    out_color = vec4(clamp(sanitize_hdr(color.rgb), 0.0, 1.0), color.a);
}
