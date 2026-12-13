#version 450

/*
 * PERF-09: Vulkan Bindless Multi-Draw Indirect static opaque world vertex shader.
 * Uses only binding 0 (per-vertex) so gl_InstanceIndex (= firstInstance from the
 * indirect draw command) carries the bindless material index cleanly without any
 * per-instance vertex buffer fetch.
 */

layout(push_constant) uniform Push {
    mat4 view_proj;
    mat4 sky_view_proj;
} push_data;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) in vec4 in_color;
layout(location = 4) in uint in_flags;
layout(location = 5) in vec3 in_normal;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec2 out_lm_uv;
layout(location = 2) out vec4 out_color;
layout(location = 3) flat out uint out_flags;
layout(location = 4) out vec3 out_world_pos;
layout(location = 5) out vec3 out_normal;
layout(location = 6) flat out uint out_mat_index;
layout(location = 13) noperspective out vec2 out_uv_affine;

void main() {
    vec4 clip = push_data.view_proj * vec4(in_pos, 1.0);
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    out_uv = in_uv;
    out_uv_affine = in_uv;
    out_lm_uv = in_lm_uv;
    out_color = in_color;
    out_flags = in_flags;
    out_world_pos = in_pos;
    out_normal = in_normal;
    out_mat_index = uint(gl_InstanceIndex);
}
