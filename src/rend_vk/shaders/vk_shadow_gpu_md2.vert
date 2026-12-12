#version 450

layout(push_constant) uniform Push {
    mat4 view_proj;
} push_data;

// Two frame offsets into the immutable MD2/MD3 frame buffer (stride 24,
// pos @ 0) plus a compact 64-byte per-entity instance transform.
layout(location = 0) in vec3 in_new_pos;
layout(location = 1) in vec3 in_old_pos;
layout(location = 2) in vec4 in_origin_frontlerp;
layout(location = 3) in vec4 in_axis0;
layout(location = 4) in vec4 in_axis1;
layout(location = 5) in vec4 in_axis2;

void main() {
    float frontlerp = clamp(in_origin_frontlerp.w, 0.0, 1.0);
    vec3 local_pos = mix(in_old_pos, in_new_pos, frontlerp);
    vec3 world_pos = in_origin_frontlerp.xyz +
        local_pos.x * in_axis0.xyz +
        local_pos.y * in_axis1.xyz +
        local_pos.z * in_axis2.xyz;
    vec4 clip = push_data.view_proj * vec4(world_pos, 1.0);
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
