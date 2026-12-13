#version 450

// Native Vulkan final-pass CRT + composable REND-13 analog/display signal
// stages (NTSC Composite / S-Video, 1998 TFT/LCD, Monochrome Amber/Green/White
// CRT phosphor with temporal history).
// CRT base adapted from fnTech3 (GPL-2.0-or-later):
// https://github.com/themuffinator/fnTech3
layout(set = 0, binding = 0) uniform sampler2D scene_sampler;
layout(set = 1, binding = 0) uniform sampler2D history_sampler;

layout(push_constant) uniform CrtPush {
    vec4 params;         // amount, scanline strength, mask strength, curvature
    vec4 params2;        // chromatic, time seconds, inv width, inv height
    vec4 texel;          // inv width, inv height, width, height
    vec4 precomputed;    // xy = crop_origin_px, zw = reserved
    vec4 signal_params;  // x = ntsc mode (0..2), y = ntsc strength, z = lcd enable, w = lcd grid
    vec4 display_params; // x = lcd ghosting, y = mono mode (0..3), z = mono persist, w = frame_mod4
} push_data;

layout(location = 0) out vec4 out_color;

vec2 crt_inv_tex_size()
{
    return vec2(max(push_data.params2.z, 0.000001),
                max(push_data.params2.w, 0.000001));
}

vec3 display_rgb_to_yiq(vec3 c)
{
    return vec3(dot(c, vec3(0.299, 0.587, 0.114)),
                dot(c, vec3(0.595716, -0.274453, -0.321263)),
                dot(c, vec3(0.211456, -0.522591, 0.311135)));
}

vec3 display_yiq_to_rgb(vec3 yiq)
{
    return vec3(yiq.x + 0.9563 * yiq.y + 0.6210 * yiq.z,
                yiq.x - 0.2721 * yiq.y - 0.6474 * yiq.z,
                yiq.x - 1.1070 * yiq.y + 1.7046 * yiq.z);
}

vec3 display_ntsc_sample(vec2 uv, vec2 pos)
{
    float mode = push_data.signal_params.x;
    float strength = clamp(push_data.signal_params.y, 0.0, 1.0);
    vec3 base = texture(scene_sampler, clamp(uv, 0.0, 1.0)).rgb;
    if (mode < 0.5 || strength <= 0.001)
        return base;

    vec2 dx = vec2(crt_inv_tex_size().x, 0.0);
    vec3 yiq0 = display_rgb_to_yiq(base);
    vec3 yiq_m1 = display_rgb_to_yiq(texture(scene_sampler, clamp(uv - dx, 0.0, 1.0)).rgb);
    vec3 yiq_p1 = display_rgb_to_yiq(texture(scene_sampler, clamp(uv + dx, 0.0, 1.0)).rgb);
    vec3 yiq_m2 = display_rgb_to_yiq(texture(scene_sampler, clamp(uv - dx * 2.0, 0.0, 1.0)).rgb);
    vec3 yiq_p2 = display_rgb_to_yiq(texture(scene_sampler, clamp(uv + dx * 2.0, 0.0, 1.0)).rgb);
    vec3 yiq_m3 = display_rgb_to_yiq(texture(scene_sampler, clamp(uv - dx * 3.0, 0.0, 1.0)).rgb);
    vec3 yiq_p3 = display_rgb_to_yiq(texture(scene_sampler, clamp(uv + dx * 3.0, 0.0, 1.0)).rgb);

    float Y = yiq0.x * 0.70 + (yiq_m1.x + yiq_p1.x) * 0.15;
    float I = yiq0.y * 0.34 + (yiq_m1.y + yiq_p1.y) * 0.23 +
              (yiq_m2.y + yiq_p2.y) * 0.10;
    float Q = yiq0.z * 0.24 + (yiq_m1.z + yiq_p1.z) * 0.19 +
              (yiq_m2.z + yiq_p2.z) * 0.13 + (yiq_m3.z + yiq_p3.z) * 0.06;

    if (mode > 1.5) {
        float luma_edge = yiq_p1.x - yiq_m1.x;
        float chroma_edge = (yiq_p1.y - yiq_m1.y) + (yiq_p1.z - yiq_m1.z);
        float phase = pos.x * 1.5707963 + pos.y * 3.14159265 +
                      push_data.display_params.w * 1.5707963;
        float cph = cos(phase);
        float sph = sin(phase);
        Y += chroma_edge * cph * 0.075;
        I += luma_edge * cph * 0.26;
        Q += luma_edge * sph * 0.22;
    }

    vec3 ntsc_rgb = clamp(display_yiq_to_rgb(vec3(Y, I, Q)), 0.0, 1.0);
    return mix(base, ntsc_rgb, strength);
}

float display_bayer4x4(vec2 p)
{
    int x = int(mod(floor(p.x), 4.0));
    int y = int(mod(floor(p.y), 4.0));
    int idx = y * 4 + x;
    float m = 0.0;
    if (idx == 0) m = 0.0; else if (idx == 1) m = 8.0; else if (idx == 2) m = 2.0; else if (idx == 3) m = 10.0;
    else if (idx == 4) m = 12.0; else if (idx == 5) m = 4.0; else if (idx == 6) m = 14.0; else if (idx == 7) m = 6.0;
    else if (idx == 8) m = 3.0; else if (idx == 9) m = 11.0; else if (idx == 10) m = 1.0; else if (idx == 11) m = 9.0;
    else if (idx == 12) m = 15.0; else if (idx == 13) m = 7.0; else if (idx == 14) m = 13.0; else m = 5.0;
    return (m + 0.5) / 16.0;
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

vec3 crt_sample_color(vec2 uv, vec2 pos)
{
    vec3 beam = (push_data.signal_params.x > 0.5)
        ? display_ntsc_sample(uv, pos)
        : crt_sample_horizontal_beam(uv);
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

vec3 display_lcd_apply(vec3 c, vec2 uv, vec2 pos)
{
    float frc = (display_bayer4x4(pos + vec2(push_data.display_params.w * 2.0,
                                             push_data.display_params.w)) - 0.5) / 63.0;
    vec3 q = floor(clamp(c + vec3(frc), 0.0, 1.0) * 63.0 + 0.5) / 63.0;
    q = clamp(vec3(0.022) + q * vec3(0.97, 0.96, 0.925), 0.0, 1.0);

    float col = mod(floor(pos.x), 3.0);
    vec3 sub;
    if (col < 0.5)
        sub = vec3(1.14, 0.86, 0.86);
    else if (col < 1.5)
        sub = vec3(0.86, 1.14, 0.86);
    else
        sub = vec3(0.86, 0.86, 1.14);
    float row_line = (mod(floor(pos.y), 2.0) < 0.5) ? 1.0 : 0.91;
    q *= mix(vec3(1.0), sub * row_line, clamp(push_data.signal_params.w, 0.0, 1.0));

    float ghost = clamp(push_data.display_params.x, 0.0, 0.95);
    if (ghost > 0.001) {
        vec3 prev = texture(history_sampler, clamp(uv, 0.0, 1.0)).rgb;
        q = mix(q, prev, ghost * 0.72);
    }
    return clamp(q, 0.0, 1.0);
}

vec3 display_mono_apply(vec3 c, vec2 uv, float mode)
{
    float luma = clamp(dot(c, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);
    float p = clamp(luma * (1.14 - 0.14 * luma), 0.0, 1.0);
    vec3 tint;
    if (mode < 1.5)
        tint = mix(vec3(0.030, 0.012, 0.000), vec3(1.00, 0.69, 0.06), p) +
               vec3(0.18, 0.16, 0.08) * (p * p * p);
    else if (mode < 2.5)
        tint = mix(vec3(0.000, 0.025, 0.005), vec3(0.18, 1.00, 0.36), p) +
               vec3(0.16, 0.10, 0.16) * (p * p * p);
    else
        tint = mix(vec3(0.015, 0.018, 0.022), vec3(0.94, 0.97, 1.00), p);
    tint = clamp(tint, 0.0, 1.0);

    float persist = clamp(push_data.display_params.z, 0.0, 0.95);
    if (persist > 0.001) {
        vec3 prev = texture(history_sampler, clamp(uv, 0.0, 1.0)).rgb;
        tint = mix(tint, max(tint, prev * persist), 0.88);
    }
    return clamp(tint, 0.0, 1.0);
}

vec3 crt_apply(vec2 uv, vec2 pos)
{
    float amount = clamp(push_data.params.x, 0.0, 1.0);
    vec3 base = display_ntsc_sample(uv, pos);
    vec3 color = base;
    if (amount > 0.001) {
        vec2 warped = crt_warp_uv(uv);
        float screen = crt_screen_mask(warped);
        vec3 crt_color = crt_sample_color(warped, pos);
        crt_color *= crt_scanline_factor(crt_color, pos.y);
        if (push_data.display_params.y < 0.5)
            crt_color *= crt_phosphor_mask(pos);
        float edge = dot(warped * 2.0 - 1.0, warped * 2.0 - 1.0);
        float vignette = clamp(1.0 - edge * 0.22, 0.0, 1.0);
        float shimmer = 0.985 + 0.015 * sin(pos.y * 0.35 + push_data.params2.y * 11.0);
        crt_color *= mix(1.0, vignette * shimmer, 0.85);
        crt_color *= screen;
        color = clamp(max(mix(base, crt_color, amount), vec3(0.0)), 0.0, 1.0);
    }
    if (push_data.signal_params.z > 0.5)
        color = display_lcd_apply(color, uv, pos);
    if (push_data.display_params.y > 0.5)
        color = display_mono_apply(color, uv, push_data.display_params.y);
    return clamp(color, 0.0, 1.0);
}

void main()
{
    vec2 frag_local = gl_FragCoord.xy - push_data.precomputed.xy;
    vec2 uv = frag_local * push_data.texel.xy;
    out_color = vec4(crt_apply(uv, frag_local), 1.0);
}
