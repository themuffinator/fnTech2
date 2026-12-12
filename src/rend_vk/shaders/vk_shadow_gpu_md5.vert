#version 450

layout(push_constant) uniform Push {
    mat4 view_proj;
} push_data;

struct md5_weight_t {
    vec4 pos_bias;
    uint joint_index;
};

struct md5_joint_t {
    vec4 pos_scale;
    vec4 axis0;
    vec4 axis1;
    vec4 axis2;
};

layout(std430, set = 1, binding = 0) readonly buffer Md5Weights {
    md5_weight_t weights[];
};

layout(std430, set = 1, binding = 1) readonly buffer Md5Joints {
    md5_joint_t joints[];
};

// Static MD5 mesh vertex attributes (stride 28, weight_offset @ 20, count @ 24)
// plus a 64-byte per-entity instance transform and joint palette offset.
layout(location = 0) in uint in_weight_offset;
layout(location = 1) in uint in_weight_count;
layout(location = 2) in vec3 in_origin;
layout(location = 3) in vec4 in_axis0;
layout(location = 4) in vec4 in_axis1;
layout(location = 5) in vec4 in_axis2;
layout(location = 6) in uint in_joint_palette_offset;

vec3 rotate_by_joint(vec3 value, md5_joint_t joint) {
    return vec3(dot(value, joint.axis0.xyz),
                dot(value, joint.axis1.xyz),
                dot(value, joint.axis2.xyz));
}

void main() {
    vec3 local_pos = vec3(0.0);
    for (uint i = 0u; i < in_weight_count; i++) {
        md5_weight_t weight = weights[in_weight_offset + i];
        md5_joint_t joint = joints[in_joint_palette_offset + weight.joint_index];
        vec3 rotated_pos = rotate_by_joint(weight.pos_bias.xyz, joint);
        local_pos += weight.pos_bias.w *
            (joint.pos_scale.xyz + joint.pos_scale.w * rotated_pos);
    }
    vec3 world_pos = in_origin +
        local_pos.x * in_axis0.xyz +
        local_pos.y * in_axis1.xyz +
        local_pos.z * in_axis2.xyz;
    vec4 clip = push_data.view_proj * vec4(world_pos, 1.0);
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
