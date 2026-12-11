#version 450

layout(set = 0, binding = 0) uniform sampler2D scene_sampler;
layout(set = 0, binding = 1) uniform sampler2D blur_sampler;
layout(set = 0, binding = 2) uniform sampler2D depth_sampler;

layout(push_constant) uniform DofPush {
    // x = focus distance, y = blur range, z = transition strength,
    // w = OpenGL-style projection matrix [10].
    vec4 params;
    // x = OpenGL-style projection matrix [14].
    vec4 projection;
    // xy = min UV, zw = max UV in normalized [0..1] scene space.
    vec4 rect;
} push_data;

layout(location = 0) out vec4 out_color;

float linearize_depth(float depth) {
    float z = depth * 2.0 - 1.0;
    return abs(push_data.projection.x) / max(abs(z + push_data.params.w), 1e-6);
}

void dof_gather_tap(vec2 base_tc, vec2 offset_uv, float center_dist,
                    float center_coc, float focus_dist, float blur_range,
                    float strength, inout vec3 accum, inout float weight_sum) {
    vec2 sample_tc = clamp(base_tc + offset_uv, vec2(0.001), vec2(0.999));
    float s_dist = linearize_depth(texture(depth_sampler, sample_tc).r);
    float s_coc = clamp(abs(s_dist - focus_dist) / blur_range, 0.0, 1.0);
    s_coc = smoothstep(0.0, 1.0, s_coc) * strength;
    float w = (s_dist < center_dist) ? s_coc : center_coc;
    w = max(w, 0.05 * center_coc);
    accum += texture(scene_sampler, sample_tc).rgb * w;
    weight_sum += w;
}

void main() {
    vec2 output_size = max(vec2(textureSize(scene_sampler, 0)), vec2(1.0));
    vec2 tc = gl_FragCoord.xy / output_size;

    vec4 scene = texture(scene_sampler, tc);
    bool in_rect = tc.x >= push_data.rect.x && tc.x <= push_data.rect.z &&
                   tc.y >= push_data.rect.y && tc.y <= push_data.rect.w;
    float strength = clamp(push_data.params.z, 0.0, 1.0);
    if (!in_rect || strength <= 0.001) {
        out_color = scene;
        return;
    }

    float focus_dist = push_data.params.x;
    if (focus_dist <= 0.0) {
        focus_dist = linearize_depth(texture(depth_sampler, vec2(0.5)).r);
    }
    float blur_range = push_data.params.y;
    if (blur_range <= 0.0) {
        blur_range = max(64.0, focus_dist * 0.25);
    }

    float dist = linearize_depth(texture(depth_sampler, tc).r);
    float coc = clamp(abs(dist - focus_dist) / blur_range, 0.0, 1.0);
    coc = smoothstep(0.0, 1.0, coc) * strength;
    if (coc <= 0.001) {
        out_color = scene;
        return;
    }

    vec2 texel = vec2(1.0) / output_size;
    float res_scale = clamp(output_size.y / 1080.0, 0.5, 2.5);
    vec2 rad = (texel * res_scale) * (1.75 + 4.25 * coc);
    vec3 accum = scene.rgb * 0.5;
    float weight_sum = 0.5;
    dof_gather_tap(tc, vec2( 0.3536,  0.3536) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2(-0.3536,  0.3536) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2(-0.3536, -0.3536) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2( 0.3536, -0.3536) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2( 1.0000,  0.0000) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2( 0.0000,  1.0000) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2(-1.0000,  0.0000) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    dof_gather_tap(tc, vec2( 0.0000, -1.0000) * rad, dist, coc, focus_dist, blur_range, strength, accum, weight_sum);
    vec3 bokeh = accum / max(weight_sum, 1e-5);
    vec3 wide_blur = texture(blur_sampler, tc).rgb;
    float bokeh_mix = smoothstep(0.0, 0.45, coc);
    float wide_mix = smoothstep(0.25, 1.0, coc) * 0.92;
    vec3 mid = mix(scene.rgb, bokeh, bokeh_mix);
    out_color = vec4(mix(mid, wide_blur, wide_mix), scene.a);
}
