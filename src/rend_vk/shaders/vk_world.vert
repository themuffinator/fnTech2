#version 450

layout(constant_id = 1) const int RETRO_3D_SPEC = 0;

layout(push_constant) uniform Push {
    mat4 view_proj;
    mat4 sky_view_proj;
} push_data;

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    layout(offset = 48) vec4 shadow_glowmap_tuning;
    layout(offset = 11632) vec4 ripple_pos0;
    layout(offset = 12272) vec4 liquid_wave;
    layout(offset = 12352) vec4 liquid_view_right;
};
layout(set = 2, binding = 14) uniform sampler2D liquid_ripple_sampler;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) in vec4 in_color;
layout(location = 4) in uint in_flags;
layout(location = 5) in vec3 in_normal;
layout(location = 6) in float in_time;
layout(location = 7) in float in_refraction_scale;
layout(location = 8) in uint in_effects_enabled;
layout(location = 9) in uint in_refraction_enabled;
layout(location = 10) in vec4 in_sky_axis0;
layout(location = 11) in vec4 in_sky_axis1;
layout(location = 12) in vec4 in_sky_axis2;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec2 out_lm_uv;
layout(location = 2) out vec4 out_color;
layout(location = 3) flat out uint out_flags;
layout(location = 4) out vec3 out_world_pos;
layout(location = 5) out vec3 out_normal;
layout(location = 6) flat out float out_time;
layout(location = 7) flat out float out_refraction_scale;
layout(location = 8) flat out uint out_effects_enabled;
layout(location = 9) flat out uint out_refraction_enabled;
layout(location = 10) flat out vec3 out_sky_axis0;
layout(location = 11) flat out vec3 out_sky_axis1;
layout(location = 12) flat out vec3 out_sky_axis2;
layout(location = 13) noperspective out vec2 out_uv_affine;

float eval_liquid_wave_height(vec3 wp, float time_sec, float freq, float speed, float kind) {
    float kscale = (kind > 1.5 && kind < 2.5) ? 0.72 : ((kind > 0.5 && kind < 1.5) ? 0.68 : 1.00);
    float sscale = (kind > 1.5 && kind < 2.5) ? 0.42 : ((kind > 0.5 && kind < 1.5) ? 0.58 : 1.00);
    vec2 p = wp.xy * (freq * 0.62 * kscale);
    float t = time_sec * speed * sscale;
    float w1 = sin(dot(p, vec2( 1.00,  0.37)) + t * 1.15);
    float w2 = sin(dot(p, vec2(-0.43,  1.00)) + t * 1.73);
    float w3 = sin(dot(p, vec2( 0.31, -1.00)) + t * 1.37);
    float w4 = sin(dot(p, vec2( 0.89,  0.79)) + t * 2.11);
    return (w1 + 0.55 * w2 + 0.45 * w3 + 0.25 * w4) * (1.0 / 2.25);
}

void main() {
    const uint VK_WORLD_VERTEX_WARP = 1u;
    const uint VK_WORLD_VERTEX_SKY = 128u;
    const uint VK_WORLD_VERTEX_LIQUID_SLIME = 1024u;
    const uint VK_WORLD_VERTEX_LIQUID_LAVA = 2048u;
    const uint VK_WORLD_VERTEX_LIQUID_BLOOD = 16384u;
    const uint VK_WORLD_VERTEX_LIQUID_TELE = 32768u;
    vec3 world_pos = in_pos;
    vec4 clip;
    if ((in_flags & VK_WORLD_VERTEX_SKY) != 0u) {
        // Sky vertices are static local cube coordinates.  Apply the legacy
        // sky rotation here and cancel view translation so the cube remains
        // camera-relative without rebuilding it on the CPU each frame.
        vec3 sky_pos = vec3(dot(in_sky_axis0.xyz, in_pos),
                            dot(in_sky_axis1.xyz, in_pos),
                            dot(in_sky_axis2.xyz, in_pos));
        clip = push_data.sky_view_proj * vec4(sky_pos, 1.0);
        world_pos = sky_pos;
    } else {
        if ((in_flags & VK_WORLD_VERTEX_WARP) != 0u && in_effects_enabled != 0u &&
            (liquid_view_right.w > 0.001 || ripple_pos0.w > 0.001)) {
            float liq_wave_w = clamp(length(in_normal) - 1.0, 0.0, 1.0);
            if (liq_wave_w > 0.001) {
                float lk = ((in_flags & VK_WORLD_VERTEX_LIQUID_TELE) != 0u) ? 4.0
                         : (((in_flags & VK_WORLD_VERTEX_LIQUID_BLOOD) != 0u) ? 3.0
                         : (((in_flags & VK_WORLD_VERTEX_LIQUID_LAVA) != 0u) ? 2.0
                         : (((in_flags & VK_WORLD_VERTEX_LIQUID_SLIME) != 0u) ? 1.0 : 0.0)));
                float lh_scale = (lk > 1.5 && lk < 2.5) ? 0.70 : ((lk > 0.5 && lk < 1.5) ? 0.60 : 1.0);
                float h_disp = 0.0;
                if (liquid_view_right.w > 0.001) {
                    h_disp += eval_liquid_wave_height(world_pos, liquid_wave.x,
                                                      liquid_wave.z, liquid_wave.w, lk) *
                              liquid_view_right.w * lh_scale;
                }
                if (ripple_pos0.w > 0.001) {
                    vec2 ruv = (world_pos.xy - ripple_pos0.xy) * ripple_pos0.z;
                    if (ruv.x > 0.01 && ruv.x < 0.99 && ruv.y > 0.01 && ruv.y < 0.99) {
                        float rfade = smoothstep(0.0, 0.08,
                                                 min(min(ruv.x, 1.0 - ruv.x), min(ruv.y, 1.0 - ruv.y)));
                        float rh = (textureLod(liquid_ripple_sampler, ruv, 0.0).b * 2.0 - 1.0) *
                                   3.0 * ripple_pos0.w * rfade;
                        h_disp += rh;
                    }
                }
                world_pos.z += h_disp * liq_wave_w;
            }
        }
        clip = push_data.view_proj * vec4(world_pos, 1.0);
        if (RETRO_3D_SPEC != 0 && shadow_glowmap_tuning.y > 0.5 && clip.w > 0.0001) {
            vec2 snap_grid = shadow_glowmap_tuning.yz * 0.5;
            clip.xy = floor((clip.xy / clip.w) * snap_grid + 0.5) / snap_grid * clip.w;
        }
    }
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;

    vec2 uv = in_uv;
    if (in_effects_enabled != 0u) {
        if ((in_flags & 8u) != 0u) {
            float scroll_speed = (in_flags & 1u) != 0u ? 0.5 : 1.6;
            float scroll_dir = ((in_flags & 8192u) != 0u) ? -1.0 : 1.0;
            if ((in_flags & 4096u) != 0u) {
                uv.y -= scroll_speed * scroll_dir * in_time;
            } else {
                uv.x -= scroll_speed * scroll_dir * in_time;
            }
        }
    }

    out_uv = uv;
    out_uv_affine = uv;
    out_lm_uv = in_lm_uv;
    out_color = in_color;
    out_flags = in_flags;
    out_world_pos = world_pos;
    out_normal = in_normal;
    out_time = in_time;
    out_refraction_scale = in_refraction_scale;
    out_effects_enabled = in_effects_enabled;
    out_refraction_enabled = in_refraction_enabled;
    out_sky_axis0 = in_sky_axis0.xyz;
    out_sky_axis1 = in_sky_axis1.xyz;
    out_sky_axis2 = in_sky_axis2.xyz;
}
