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

layout(location = 0) in vec4 a_efx_0; /* pos_spawn (R32G32B32A32_SFLOAT) */
layout(location = 1) in vec4 a_efx_1; /* uv_life_meta (R16G16B16A16_UNORM) */
layout(location = 2) in vec4 a_efx_2; /* normal_sign (R8G8B8A8_SNORM) */
layout(location = 3) in vec4 a_efx_3; /* tangent_wet (R8G8B8A8_SNORM) */
layout(location = 4) in vec4 a_efx_4; /* light_alpha (R8G8B8A8_UNORM) */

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
    uint meta16 = uint(a_efx_1.w * 65535.0 + 0.5);
    uint alpha_u8 = uint(clamp(a_efx_4.a, 0.0, 1.0) * 255.0 + 0.5);
    uint wet_u8 = uint(clamp(a_efx_3.w, 0.0, 1.0) * 255.0 + 0.5);
    uint pkd = (meta16 & 0xFFFFu) | (alpha_u8 << 16u) | (wet_u8 << 24u);
    uint style = meta16 & 0xFu;
    float seed = float((meta16 >> 8u) & 0xFFu) * (1.0 / 255.0);
    float age = max(u_efx.cam_org.w - a_efx_0.w, 0.0);
    float life = a_efx_1.z * 600.0;
    float fade = 1.0;
    if (life > 0.005) {
        float fade_win = min(6.0, life * 0.2);
        float rem = life - age;
        fade = (fade_win > 0.01) ? clamp(rem / fade_win, 0.0, 1.0) : step(0.0, rem);
    }
    float anim_t = 1.0;
    float prog = 1.0;
    if (style == 3u) {
        anim_t = clamp(age / (1.55 + seed * 1.15), 0.0, 1.0);
        prog = 0.14 + 0.88 * (1.0 - pow(1.0 - anim_t, 2.55));
    } else if (style == 2u) {
        anim_t = clamp(age / (2.20 + seed * 2.15), 0.0, 1.0);
        prog = 0.14 + 0.88 * (1.0 - pow(1.0 - anim_t, 1.95));
    } else {
        float dur = (style == 1u || style == 5u) ? 0.10 : 0.06;
        anim_t = clamp(age / dur, 0.0, 1.0);
        prog = 0.22 + 0.82 * anim_t;
    }
    v_weight = fade;
    v_uv_local = vec4(a_efx_1.xy, prog, anim_t);
    v_normal_age = vec4(normalize(a_efx_2.xyz), age);
    v_tangent_sign = vec4(normalize(a_efx_3.xyz), a_efx_2.w >= 0.0 ? 1.0 : -1.0);
    v_baked_light = a_efx_4.rgb * 2.0;
    v_packed_meta = pkd;
}
