#version 450
#extension GL_GOOGLE_include_directive : require

#include "../../renderer/blendo_bloom.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene_sampler;
layout(set = 0, binding = 1) uniform sampler2D emission_sampler;

layout(push_constant) uniform BloomPush {
    // xy = dst_size, zw = src_inv_size (1 / scene_w, 1 / scene_h).
    vec4 sizes;
    // x = threshold, y = knee, z = firefly clamp, w = prefilter sample step.
    vec4 params;
    // x > 0.5 when binding 1 carries authored MRT / extract emission.
    // y = HDR input gamma (> 1.0 when HDR linear-light bloom is active).
    vec4 aux;
} push_data;

layout(location = 0) out vec4 out_color;

vec3 sanitize_bloom(vec3 c) {
    bvec3 bad = bvec3(isnan(c.r) || isinf(c.r),
                      isnan(c.g) || isinf(c.g),
                      isnan(c.b) || isinf(c.b));
    c = mix(c, vec3(0.0), bad);
    return clamp(c, vec3(0.0), vec3(65000.0));
}

vec3 srgb_to_linear_iec(vec3 s) {
    s = max(s, vec3(0.0));
    bvec3 lo = lessThanEqual(s, vec3(0.04045));
    vec3 lin_lo = s / 12.92;
    vec3 lin_hi = pow((s + vec3(0.055)) / 1.055, vec3(2.4));
    return mix(lin_hi, lin_lo, lo);
}

vec3 bloom_to_linear(vec3 c, float hdr_gamma) {
    c = sanitize_bloom(c);
    if (hdr_gamma > 1.0001) {
        if (abs(hdr_gamma - 2.2) < 0.005) {
            c = min(srgb_to_linear_iec(c), vec3(65000.0));
        } else {
            c = min(mix(vec3(0.0), pow(max(c, vec3(1e-12)), vec3(hdr_gamma)),
                        greaterThan(c, vec3(0.0))),
                    vec3(65000.0));
        }
    }
    return c;
}

vec3 clamp_firefly(vec3 c, float firefly) {
    if (firefly > 0.0) {
        float br = max(c.r, max(c.g, c.b));
        if (br > firefly) {
            c *= firefly / max(br, 1e-5);
        }
    }
    return c;
}

vec3 prefilter_color(vec3 c, float threshold, float knee_param, float firefly) {
    c = clamp_firefly(sanitize_bloom(c), firefly);
    float br = max(c.r, max(c.g, c.b));
    float knee = threshold * knee_param;
    float rq = clamp(br - threshold + knee, 0.0, 2.0 * knee);
    float soft = (knee > 1e-5) ? (rq * rq) / (4.0 * knee) : 0.0;
    float contribution = max(br - threshold, soft);
    return c * (contribution / max(br, 1e-5));
}

float karis_weight(vec3 c) {
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + max(luma, 0.0));
}

void main() {
    vec2 dst_size = max(push_data.sizes.xy, vec2(1.0));
    vec2 tc = gl_FragCoord.xy / dst_size;
    if (push_data.aux.z > 0.5) {
        out_color = vec4(blendo_bloom(scene_sampler, tc, push_data.params), 1.0);
        return;
    }
    float threshold = max(push_data.params.x, 0.0);
    float knee_param = clamp(push_data.params.y, 0.0, 1.0);
    float firefly = push_data.params.z;
    float step_scale = push_data.params.w;
    float hdr_gamma = push_data.aux.y;

    vec3 bright = vec3(0.0);
    vec3 emission = vec3(0.0);

    if (step_scale <= 0.0) {
        bright = prefilter_color(
            bloom_to_linear(texture(scene_sampler, tc).rgb, hdr_gamma),
            threshold, knee_param, firefly);
        if (push_data.aux.x > 0.5) {
            emission = clamp_firefly(
                bloom_to_linear(texture(emission_sampler, tc).rgb, hdr_gamma),
                firefly);
        }
    } else {
        vec2 d = push_data.sizes.zw * step_scale;
        vec3 a  = bloom_to_linear(texture(scene_sampler, tc + vec2(-2.0, -2.0) * d).rgb, hdr_gamma);
        vec3 b  = bloom_to_linear(texture(scene_sampler, tc + vec2( 0.0, -2.0) * d).rgb, hdr_gamma);
        vec3 c  = bloom_to_linear(texture(scene_sampler, tc + vec2( 2.0, -2.0) * d).rgb, hdr_gamma);
        vec3 d0 = bloom_to_linear(texture(scene_sampler, tc + vec2(-2.0,  0.0) * d).rgb, hdr_gamma);
        vec3 e  = bloom_to_linear(texture(scene_sampler, tc).rgb, hdr_gamma);
        vec3 f  = bloom_to_linear(texture(scene_sampler, tc + vec2( 2.0,  0.0) * d).rgb, hdr_gamma);
        vec3 g  = bloom_to_linear(texture(scene_sampler, tc + vec2(-2.0,  2.0) * d).rgb, hdr_gamma);
        vec3 h  = bloom_to_linear(texture(scene_sampler, tc + vec2( 0.0,  2.0) * d).rgb, hdr_gamma);
        vec3 i  = bloom_to_linear(texture(scene_sampler, tc + vec2( 2.0,  2.0) * d).rgb, hdr_gamma);
        vec3 j  = bloom_to_linear(texture(scene_sampler, tc + vec2(-1.0, -1.0) * d).rgb, hdr_gamma);
        vec3 k  = bloom_to_linear(texture(scene_sampler, tc + vec2( 1.0, -1.0) * d).rgb, hdr_gamma);
        vec3 l  = bloom_to_linear(texture(scene_sampler, tc + vec2(-1.0,  1.0) * d).rgb, hdr_gamma);
        vec3 m  = bloom_to_linear(texture(scene_sampler, tc + vec2( 1.0,  1.0) * d).rgb, hdr_gamma);

        vec3 g0 = prefilter_color((j + k + l + m) * 0.25, threshold, knee_param, firefly);
        vec3 g1 = prefilter_color((a + b + d0 + e) * 0.25, threshold, knee_param, firefly);
        vec3 g2 = prefilter_color((b + c + e + f) * 0.25, threshold, knee_param, firefly);
        vec3 g3 = prefilter_color((d0 + e + g + h) * 0.25, threshold, knee_param, firefly);
        vec3 g4 = prefilter_color((e + f + h + i) * 0.25, threshold, knee_param, firefly);

        float w0 = 0.5   * karis_weight(g0);
        float w1 = 0.125 * karis_weight(g1);
        float w2 = 0.125 * karis_weight(g2);
        float w3 = 0.125 * karis_weight(g3);
        float w4 = 0.125 * karis_weight(g4);
        float wsum = max(w0 + w1 + w2 + w3 + w4, 1e-5);
        bright = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / wsum;

        if (push_data.aux.x > 0.5) {
            vec3 em = bloom_to_linear(texture(emission_sampler, tc).rgb, hdr_gamma) * 0.5;
            em += bloom_to_linear(texture(emission_sampler, tc + vec2(-1.0, -1.0) * d).rgb, hdr_gamma) * 0.125;
            em += bloom_to_linear(texture(emission_sampler, tc + vec2( 1.0, -1.0) * d).rgb, hdr_gamma) * 0.125;
            em += bloom_to_linear(texture(emission_sampler, tc + vec2(-1.0,  1.0) * d).rgb, hdr_gamma) * 0.125;
            em += bloom_to_linear(texture(emission_sampler, tc + vec2( 1.0,  1.0) * d).rgb, hdr_gamma) * 0.125;
            emission = clamp_firefly(em, firefly);
        }
    }

    out_color = vec4(clamp_firefly(bright + emission, firefly), 1.0);
}
