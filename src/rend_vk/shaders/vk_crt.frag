#version 450

// Native Vulkan final-pass CRT emulation adapted from fnTech3 (GPL-2.0-or-later):
// https://github.com/themuffinator/fnTech3
// Samples the completed post-processed scene and writes the swapchain so
// HUD/menu overlays remain sharp.
layout(set = 0, binding = 0) uniform sampler2D scene_sampler;

layout(push_constant) uniform CrtPush {
    vec4 params;      // amount, scanline strength, mask strength, curvature
    vec4 params2;     // chromatic, time seconds, inv width, inv height
    vec4 texel;       // inv width, inv height, width, height
    vec4 precomputed; // reserved
} push_data;

layout(location = 0) out vec4 out_color;

vec2 crt_inv_tex_size()
{
    return vec2(max(push_data.params2.z, 0.000001),
                max(push_data.params2.w, 0.000001));
}

vec2 crt_warp_uv(vec2 uv)
{
    vec2 centered = uv * 2.0 - 1.0;
    vec2 squared = centered * centered;
    float curve = clamp(push_data.params.w, 0.0, 0.25);
    centered *= 1.0 + squared.yx * (curve * 1.6);
    centered.x *= 1.0 + squared.y * (curve * 0.25);
    centered.y *= 1.0 + squared.x * (curve * 0.20);
    return centered * 0.5 + 0.5;
}

float crt_screen_mask(vec2 uv)
{
    vec2 edge = min(uv, 1.0 - uv);
    float mask_x = smoothstep(0.0, 0.018, edge.x);
    float mask_y = smoothstep(0.0, 0.018, edge.y);
    return mask_x * mask_y;
}

vec3 crt_sample_horizontal_beam(vec2 uv)
{
    vec2 texel = vec2(crt_inv_tex_size().x, 0.0);
    return texture(scene_sampler, clamp(uv - texel * 2.0, 0.0, 1.0)).rgb * 0.08 +
           texture(scene_sampler, clamp(uv - texel, 0.0, 1.0)).rgb * 0.22 +
           texture(scene_sampler, clamp(uv, 0.0, 1.0)).rgb * 0.40 +
           texture(scene_sampler, clamp(uv + texel, 0.0, 1.0)).rgb * 0.22 +
           texture(scene_sampler, clamp(uv + texel * 2.0, 0.0, 1.0)).rgb * 0.08;
}

vec3 crt_sample_color(vec2 uv)
{
    vec3 beam = crt_sample_horizontal_beam(uv);
    vec2 radial = uv - 0.5;
    float spread = 1.0 + length(radial) * 2.25;
    float chroma = clamp(push_data.params2.x, 0.0, 8.0);
    vec2 inv_size = crt_inv_tex_size();
    vec2 offset = vec2(chroma * inv_size.x * spread,
                       chroma * inv_size.y * 0.35 * spread);
    vec3 color = beam;
    color.r = texture(scene_sampler, clamp(uv + offset, 0.0, 1.0)).r;
    color.b = texture(scene_sampler, clamp(uv - offset, 0.0, 1.0)).b;
    return mix(beam, color, clamp(0.35 + chroma * 0.12, 0.0, 1.0));
}

float crt_scanline_factor(vec3 color, float pos_y)
{
    float luma = clamp(dot(color, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    float phase = pos_y * 3.14159265 + sin(push_data.params2.y * 7.0) * 0.35;
    float wave = 0.5 + 0.5 * cos(phase);
    wave *= wave;
    float dark_floor = 0.22 + luma * 0.35;
    float line_value = mix(dark_floor, 1.0, wave);
    return mix(1.0, line_value, clamp(push_data.params.y, 0.0, 1.0));
}

vec3 crt_phosphor_mask(vec2 pos)
{
    float strength = clamp(push_data.params.z, 0.0, 1.0);
    float column = mod(floor(pos.x), 3.0);
    vec3 triad;
    if (column < 0.5)
        triad = vec3(1.18, 0.80, 0.80);
    else if (column < 1.5)
        triad = vec3(0.80, 1.18, 0.80);
    else
        triad = vec3(0.80, 0.80, 1.18);
    float slot = (mod(floor(pos.y), 2.0) < 0.5) ? 1.0 : 0.94;
    return mix(vec3(1.0), triad * slot, strength);
}

vec3 crt_apply(vec2 uv, vec2 pos)
{
    float amount = clamp(push_data.params.x, 0.0, 1.0);
    vec3 original = texture(scene_sampler, clamp(uv, 0.0, 1.0)).rgb;
    vec2 warped = crt_warp_uv(uv);
    float screen = crt_screen_mask(warped);
    vec3 crt_color = crt_sample_color(warped);
    crt_color *= crt_scanline_factor(crt_color, pos.y);
    crt_color *= crt_phosphor_mask(pos);
    float edge = dot(warped * 2.0 - 1.0, warped * 2.0 - 1.0);
    float vignette = clamp(1.0 - edge * 0.22, 0.0, 1.0);
    float shimmer = 0.985 + 0.015 * sin(pos.y * 0.35 + push_data.params2.y * 11.0);
    crt_color *= mix(1.0, vignette * shimmer, 0.85);
    crt_color *= screen;
    return clamp(max(mix(original, crt_color, amount), vec3(0.0)), 0.0, 1.0);
}

void main()
{
    vec2 uv = gl_FragCoord.xy * push_data.texel.xy;
    out_color = vec4(crt_apply(uv, gl_FragCoord.xy), 1.0);
}
