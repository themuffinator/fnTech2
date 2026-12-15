#version 450

layout(constant_id = 1) const int RETRO_3D_SPEC = 0;

layout(push_constant) uniform Push {
    mat4 view_proj;
} push_data;

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    vec4 shadow_global;
    vec4 shadow_sun;
    vec4 shadow_moment_tuning;
    vec4 shadow_glowmap_tuning;
};

// Device-local inline-BSP geometry remains in model space. The current frame
// contributes only the model transform and lighting classification, avoiding
// the former CPU expansion of every visible face.
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) in vec3 in_normal;
layout(location = 4) in float in_face_alpha;
layout(location = 5) in uint in_face_flags;
layout(location = 6) in vec3 in_origin;
layout(location = 7) in vec4 in_scaled_axis0;
layout(location = 8) in vec4 in_scaled_axis1;
layout(location = 9) in vec4 in_scaled_axis2;
layout(location = 10) in vec4 in_normal_axis0;
layout(location = 11) in vec4 in_normal_axis1;
layout(location = 12) in vec4 in_normal_axis2;
layout(location = 13) in vec4 in_color;
layout(location = 14) in uint in_entity_flags;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec2 out_lm_uv;
layout(location = 2) out vec4 out_color;
layout(location = 3) flat out uint out_flags;
layout(location = 4) out vec3 out_world_pos;
layout(location = 5) out vec3 out_normal;
layout(location = 13) noperspective out vec2 out_uv_affine;
layout(location = 14) flat out vec4 out_colorize;

const uint VK_ENTITY_VERTEX_LIGHTMAP = 4u;

void main() {
    vec3 world_pos = in_origin +
        in_pos.x * in_scaled_axis0.xyz +
        in_pos.y * in_scaled_axis1.xyz +
        in_pos.z * in_scaled_axis2.xyz;
    vec3 world_normal = normalize(
        in_normal.x * in_normal_axis0.xyz +
        in_normal.y * in_normal_axis1.xyz +
        in_normal.z * in_normal_axis2.xyz);

    vec4 clip = push_data.view_proj * vec4(world_pos, 1.0);
    if (RETRO_3D_SPEC != 0 && shadow_glowmap_tuning.y > 0.5 && clip.w > 0.0001) {
        vec2 snap_grid = shadow_glowmap_tuning.yz * 0.5;
        clip.xy = floor((clip.xy / clip.w) * snap_grid + 0.5) / snap_grid * clip.w;
    }
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    out_uv = in_uv;
    out_uv_affine = in_uv;
    out_lm_uv = in_lm_uv;
    out_color = vec4(
        (in_face_flags & VK_ENTITY_VERTEX_LIGHTMAP) != 0u
            ? vec3(1.0) : in_color.rgb,
        min(in_color.a, in_face_alpha));
    out_flags = in_face_flags | in_entity_flags;
    out_world_pos = world_pos;
    out_normal = world_normal;
    out_colorize = vec4(0.0);
}
