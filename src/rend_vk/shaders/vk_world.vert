#version 450

layout(constant_id = 1) const int RETRO_3D_SPEC = 0;

layout(push_constant) uniform Push {
    mat4 view_proj;
    mat4 sky_view_proj;
} push_data;

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    vec4 shadow_global;
    vec4 shadow_sun;
    vec4 shadow_moment_tuning;
    vec4 shadow_glowmap_tuning;
};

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

void main() {
    const uint VK_WORLD_VERTEX_SKY = 128u;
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
        clip = push_data.view_proj * vec4(in_pos, 1.0);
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
