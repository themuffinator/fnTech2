#version 450

layout(push_constant) uniform Push {
    mat4 view_proj;
} push_data;

// Device-local inline brush model vertices remain in model space (stride 48,
// pos @ 0, uv @ 12); binding 1 supplies the per-entity transform instance.
layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_origin;
layout(location = 3) in vec4 in_axis0;
layout(location = 4) in vec4 in_axis1;
layout(location = 5) in vec4 in_axis2;

layout(location = 0) out vec2 out_uv;

void main() {
    vec3 world_pos = in_origin.xyz +
        in_pos.x * in_axis0.xyz +
        in_pos.y * in_axis1.xyz +
        in_pos.z * in_axis2.xyz;
    vec4 clip = push_data.view_proj * vec4(world_pos, 1.0);
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    out_uv = in_uv;
}
