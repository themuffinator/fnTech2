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

layout(std430, set = 3, binding = 0) readonly buffer Md5Weights {
    md5_weight_t weights[];
};

layout(std430, set = 3, binding = 1) readonly buffer Md5Joints {
    md5_joint_t joints[];
};

// Static mesh data: bind-pose normal/UV plus its global static weight range.
layout(location = 0) in vec3 in_bind_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in uint in_weight_offset;
layout(location = 3) in uint in_weight_count;

// Current-frame instance data: the CPU resolves the small joint palette while
// the vertex stage performs every weighted position/normal reconstruction.
layout(location = 4) in vec3 in_origin;
layout(location = 5) in uint in_joint_palette_offset;
layout(location = 6) in vec4 in_scaled_axis0;
layout(location = 7) in vec4 in_scaled_axis1;
layout(location = 8) in vec4 in_scaled_axis2;
layout(location = 9) in vec4 in_normal_axis0;
layout(location = 10) in vec4 in_normal_axis1;
layout(location = 11) in vec4 in_normal_axis2;
layout(location = 12) in vec4 in_shell;
layout(location = 13) in vec4 in_color;
layout(location = 14) in uint in_flags;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec2 out_lm_uv;
layout(location = 2) out vec4 out_color;
layout(location = 3) flat out uint out_flags;
layout(location = 4) out vec3 out_world_pos;
layout(location = 5) out vec3 out_normal;
layout(location = 13) noperspective out vec2 out_uv_affine;
layout(location = 14) flat out vec4 out_colorize;

vec3 rotate_by_joint(vec3 value, md5_joint_t joint) {
    return vec3(dot(value, joint.axis0.xyz),
                dot(value, joint.axis1.xyz),
                dot(value, joint.axis2.xyz));
}

#define VK_ENTITY_VERTEX_ITEM_COLORIZE 256u
#define VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE 512u
#define VK_ENTITY_VERTEX_DOTSHADING 2097152u

void main() {
    const uint both_colorize =
        VK_ENTITY_VERTEX_ITEM_COLORIZE | VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    const bool single_pass_colorize = (in_flags & both_colorize) == both_colorize;

    vec3 local_pos = vec3(0.0);
    vec3 local_normal = vec3(0.0);
    for (uint i = 0u; i < in_weight_count; i++) {
        md5_weight_t weight = weights[in_weight_offset + i];
        md5_joint_t joint = joints[in_joint_palette_offset + weight.joint_index];
        vec3 rotated_pos = rotate_by_joint(weight.pos_bias.xyz, joint);
        local_pos += weight.pos_bias.w *
            (joint.pos_scale.xyz + joint.pos_scale.w * rotated_pos);
        local_normal += weight.pos_bias.w * rotate_by_joint(in_bind_normal, joint);
    }
    if (!single_pass_colorize) {
        local_pos += in_shell.x * local_normal;
    }

    vec3 world_pos = in_origin +
        local_pos.x * in_scaled_axis0.xyz +
        local_pos.y * in_scaled_axis1.xyz +
        local_pos.z * in_scaled_axis2.xyz;
    vec3 world_normal = normalize(
        local_normal.x * in_normal_axis0.xyz +
        local_normal.y * in_normal_axis1.xyz +
        local_normal.z * in_normal_axis2.xyz);

    vec4 vert_color = in_color;
    if (!single_pass_colorize && (in_flags & VK_ENTITY_VERTEX_DOTSHADING) != 0u) {
        float nlen = length(local_normal);
        vec3 unit_local = (nlen > 1e-5) ? (local_normal / nlen) : vec3(0.0, 0.0, 1.0);
        float d = dot(unit_local, in_shell.yzw);
        if (d < 0.0) {
            d *= 0.3;
        }
        vert_color.rgb = clamp(vert_color.rgb * (d + 1.0), 0.0, 1.0);
    }

    vec4 clip = push_data.view_proj * vec4(world_pos, 1.0);
    if (RETRO_3D_SPEC != 0 && shadow_glowmap_tuning.y > 0.5 && clip.w > 0.0001) {
        vec2 snap_grid = shadow_glowmap_tuning.yz * 0.5;
        clip.xy = floor((clip.xy / clip.w) * snap_grid + 0.5) / snap_grid * clip.w;
    }
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    out_uv = in_uv;
    out_uv_affine = in_uv;
    out_lm_uv = vec2(0.0);
    out_color = vert_color;
    out_flags = in_flags & ~VK_ENTITY_VERTEX_DOTSHADING;
    out_world_pos = world_pos;
    out_normal = world_normal;
    out_colorize = single_pass_colorize ? in_shell : vec4(0.0);
}
