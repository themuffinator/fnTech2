#version 450

layout(std140, set = 0, binding = 0) uniform Sky3DFrameUBO {
    mat4 view_proj;
    vec4 cam_org;        // xyz=sky_org, w=debug_mode
    vec4 sun_dir;        // xyz=dir toward sun, w=sun_intensity
    vec4 sun_color;      // rgb=color, w=num_local_lights
    vec4 amb_sky;        // rgb=sky ambient, w=linear_hdr
    vec4 amb_ground;     // rgb=ground ambient, w=world_fog_blend
    vec4 sky_fog;        // rgb=sky_fog_color, w=density (<0 disabled)
    vec4 sky_fog2;       // x=start, yzw=world_fog_rgb
    vec4 light_pos[4];   // xyz=pos, w=range
    vec4 light_col[4];   // rgb=color, w=intensity
} frame;

layout(std140, set = 1, binding = 0) uniform Sky3DDrawUBO {
    mat4 model;
    mat4 normal_mat;
    vec4 uv_xform;        // xy=offset, zw=scale
    vec4 uv_rot;          // x=rotation, y=has_mr, z=has_occ, w=has_emissive
    vec4 base_color;
    vec4 emissive_factor; // rgb=factor, w=emissive_strength
    vec4 mat_params;      // x=roughness, y=metallic, z=normal_scale, w=alpha_cutoff
    vec4 mat_flags;       // x=unlit, y=alpha_mask, z=has_normal, w=pad
} draw;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_tangent;
layout(location = 3) in vec2 in_uv;

layout(location = 0) out vec3 out_world_pos;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec4 out_tangent;
layout(location = 3) out vec2 out_uv;

void main() {
    vec4 wp = draw.model * vec4(in_pos, 1.0);
    out_world_pos = wp.xyz;
    mat3 nm = mat3(draw.normal_mat);
    out_normal = normalize(nm * in_normal);
    vec3 t = normalize(nm * in_tangent.xyz);
    out_tangent = vec4(t, in_tangent.w);
    vec2 uv = in_uv * draw.uv_xform.zw;
    if (abs(draw.uv_rot.x) > 1e-5) {
        float c = cos(draw.uv_rot.x);
        float s = sin(draw.uv_rot.x);
        uv = vec2(c * uv.x - s * uv.y, s * uv.x + c * uv.y);
    }
    out_uv = uv + draw.uv_xform.xy;
    gl_Position = frame.view_proj * wp;
}
