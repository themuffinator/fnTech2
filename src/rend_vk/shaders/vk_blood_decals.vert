#version 450

/*
 * REND-22: Vulkan PBR Wet-Blood Surface Decals vertex shader (exact 1:1 parity with OpenGL).
 */

layout(std140, set = 0, binding = 8) uniform EfxUniforms {
    mat4 view_proj;
    vec4 cam_org;
    vec4 cam_fwd;
    vec4 cam_right;
    vec4 cam_up;
    vec4 efx_params;
    vec4 efx_viewmodel;
    vec4 efx_screen;
    vec4 liquid_bounds;
    vec4 liquid_surface;
    vec4 view_flags;
} u_efx;

layout(location = 0) in vec4 a_efx_0; /* pos_weight */
layout(location = 1) in vec4 a_efx_1; /* uv_local */
layout(location = 2) in vec4 a_efx_2; /* normal_age */
layout(location = 3) in vec4 a_efx_3; /* tangent_sign */
layout(location = 4) in vec4 a_efx_4; /* light_meta */

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out float v_weight;
layout(location = 2) out vec4 v_uv_local;
layout(location = 3) out vec4 v_normal_age;
layout(location = 4) out vec4 v_tangent_sign;
layout(location = 5) out vec3 v_baked_light;
layout(location = 6) flat out uint v_packed_meta;

void main() {
    vec4 clip = u_efx.view_proj * vec4(a_efx_0.xyz, 1.0);
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;

    v_world_pos = a_efx_0.xyz;
    v_weight = a_efx_0.w;
    uint pkd = floatBitsToUint(a_efx_4.w);
    uint style = pkd & 0xFu;
    float seed = float((pkd >> 8u) & 0xFFu) * (1.0 / 255.0);
    float age = max(a_efx_2.w, 0.0);
    float anim_t = 1.0;
    float prog = 1.0;
    if (style == 3u) {
        anim_t = clamp(age / (1.35 + seed * 0.95), 0.0, 1.0);
        prog = 0.16 + 0.86 * (1.0 - pow(1.0 - anim_t, 2.35));
    } else if (style == 2u) {
        anim_t = clamp(age / (1.95 + seed * 1.85), 0.0, 1.0);
        prog = 0.15 + 0.87 * (1.0 - pow(1.0 - anim_t, 1.85));
    } else {
        float dur = (style == 1u || style == 5u) ? 0.11 : 0.065;
        anim_t = clamp(age / dur, 0.0, 1.0);
        prog = 0.22 + 0.82 * anim_t;
    }
    v_uv_local = vec4(a_efx_1.xy, prog, anim_t);
    v_normal_age = a_efx_2;
    v_tangent_sign = a_efx_3;
    v_baked_light = a_efx_4.rgb;
    v_packed_meta = pkd;
}
