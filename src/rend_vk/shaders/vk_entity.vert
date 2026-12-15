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
    vec4 shadow_dlight_count;
    vec4 view_origin;
};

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
layout(location = 13) noperspective out vec2 out_uv_affine;
layout(location = 14) flat out vec4 out_colorize;

#define VK_ENTITY_VERTEX_ITEM_COLORIZE 256u
#define VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE 512u
#define VK_ENTITY_VERTEX_OUTLINE_SHELL 4194304u

void main() {
    vec4 clip = push_data.view_proj * vec4(in_pos, 1.0);
    if ((in_flags & VK_ENTITY_VERTEX_OUTLINE_SHELL) != 0u && clip.w > 0.01) {
        vec4 dclip = push_data.view_proj * vec4(in_normal, 0.0);
        vec2 clip_n = dclip.xy * clip.w - clip.xy * dclip.w;
        vec2 inv_vp2 = max(in_lm_uv, vec2(1e-6));
        vec2 px_n = clip_n / inv_vp2;
        float len2 = dot(px_n, px_n);
        if (len2 > 1e-10) {
            vec2 dir_px = px_n * inversesqrt(len2);
            float w_px = in_uv.x;
            if (in_uv.y > 0.5) {
                float cam_dist = length(in_pos - view_origin.xyz);
                float fade = clamp((cam_dist - 320.0) * (1.0 / 1280.0), 0.0, 1.0);
                w_px = mix(w_px, max(1.0, w_px * 0.45), fade);
            }
            clip.xy += dir_px * (w_px * inv_vp2 * clip.w);
        }
    }
    if (RETRO_3D_SPEC != 0 && shadow_glowmap_tuning.y > 0.5 && clip.w > 0.0001) {
        vec2 snap_grid = shadow_glowmap_tuning.yz * 0.5;
        clip.xy = floor((clip.xy / clip.w) * snap_grid + 0.5) / snap_grid * clip.w;
    }
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    out_uv = in_uv;
    out_uv_affine = in_uv;
    out_lm_uv = in_lm_uv;
    out_color = in_color;
    out_flags = in_flags;
    out_world_pos = in_pos;
    out_normal = in_normal;
    const uint both_colorize =
        VK_ENTITY_VERTEX_ITEM_COLORIZE | VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    if ((in_flags & both_colorize) == both_colorize) {
        uint p0 = uint(in_lm_uv.x + 0.5);
        uint p1 = uint(in_lm_uv.y + 0.5);
        out_colorize = vec4(float(p0 & 255u), float((p0 >> 8u) & 255u),
                            float(p1 & 255u), float((p1 >> 8u) & 255u)) * (1.0 / 255.0);
    } else {
        out_colorize = vec4(0.0);
    }
}
