// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Shared RtFrameUbo (512 bytes, std140) and color/reprojection helpers used by
// all Vulkan RT trace, temporal denoiser, A-Trous wavelet, and composite shaders.

#ifndef VK_RT_UBO_GLSL
#define VK_RT_UBO_GLSL

const uint RT_FLAG_REFLECTIONS  = 1u << 0;
const uint RT_FLAG_GI           = 1u << 1;
const uint RT_FLAG_DENOISE      = 1u << 2;
const uint RT_FLAG_ACCUMULATE   = 1u << 3;
const uint RT_FLAG_LIQUIDS      = 1u << 4;
const uint RT_FLAG_PBR          = 1u << 5;
const uint RT_FLAG_HIST_VALID   = 1u << 6;
const uint RT_FLAG_HAS_DYN      = 1u << 7;
const uint RT_FLAG_SUN_ACTIVE   = 1u << 8;
const uint RT_FLAG_LINEAR_SCENE = 1u << 9;
const uint RT_FLAG_POST_HDR     = 1u << 10;
const uint RT_FLAG_FOG_ACTIVE   = 1u << 11;
const uint RT_FLAG_RASTER_LIQUIDS = 1u << 12;

layout(std140, set = 0, binding = 0) uniform RtFrameUbo {
    mat4  view_proj;
    mat4  inv_view_proj;
    mat4  prev_view_proj;
    vec4  camera_origin;     // xyz = eye, w = time_sec
    vec4  camera_forward;    // xyz = fwd, w = z_near
    vec4  camera_right;      // xyz = right, w = z_far
    vec4  camera_up;         // xyz = up, w = fov_y_rad
    vec4  sun_dir_radius;    // xyz = unit dir TOWARD sun, w = sin(angular_radius)
    vec4  sun_color_int;     // rgb = linear color, w = intensity
    vec4  sky_ambient_scale; // rgb = linear sky ambient, w = sky radiance scale
    vec4  rt_params0;        // x = max_bounces, y = gi_strength, z = emissive_scale, w = direct_scale
    vec4  rt_params1;        // x = exposure_scale, y = hybrid_ambient_floor, z = shadow_floor, w = sky_has_cubemap
    uvec4 resolution;        // x = w, y = h, z = frame_index, w = still_frames
    uvec4 counts;            // x = world_tris, y = dyn_tris, z = lights, w = materials
    uvec4 bvh_counts;        // x = world_nodes, y = dyn_nodes, z = tex_count, w = world_opaque_tris
    uvec4 flags;             // x = feature_bits, y = mode (1=hybrid,2=full), z = debug_view, w = packed(dyn_opaque, quality, live_dlights)
    vec4  jitter_prev;       // xy = subpixel jitter px, z = cam_delta, w = hist_valid
    vec4  fog_color_density; // rgb = linear fog color, w = density
    vec4  sky_axis0;         // xyz = rot row 0, w = lightmap_is_hdr
    vec4  sky_axis1;         // xyz = rot row 1, w = pbr_enabled
    vec4  sky_axis2;         // xyz = rot row 2, w = lightmap_modulate
    vec4  gi_grid_mins;      // xy = output_res, zw = inv_output_res
    vec4  gi_grid_inv_size;  // x = rt_scale, y = rt_w/out_w, z = rt_h/out_h, w = pad
} u_frame;

uint rt_quality() {
    return (u_frame.flags.w >> 24u) & 3u;
}

uint rt_live_dlight_count() {
    return (u_frame.flags.w >> 26u) & 63u;
}

uint rt_world_opaque_tris() {
    return u_frame.bvh_counts.w;
}

uint rt_dyn_opaque_tris() {
    return u_frame.flags.w & 0x00FFFFFFu;
}

ivec2 rt_output_dims() {
    vec2 od = u_frame.gi_grid_mins.xy;
    return (od.x > 0.5 && od.y > 0.5) ? ivec2(od + 0.5) : ivec2(u_frame.resolution.xy);
}

float rt_luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 rt_sanitize(vec3 c) {
    bvec3 bad = bvec3(isnan(c.r) || isinf(c.r),
                      isnan(c.g) || isinf(c.g),
                      isnan(c.b) || isinf(c.b));
    return clamp(mix(c, vec3(0.0), bad), vec3(0.0), vec3(64.0));
}

vec3 rt_srgb_to_linear(vec3 s) {
    s = max(s, vec3(0.0));
    bvec3 lo = lessThanEqual(s, vec3(0.04045));
    return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);
}

vec3 rt_linear_to_srgb(vec3 l) {
    l = max(l, vec3(0.0));
    bvec3 lo = lessThanEqual(l, vec3(0.0031308));
    return mix(1.055 * pow(max(l, vec3(1e-12)), vec3(1.0 / 2.4)) - vec3(0.055), l * 12.92, lo);
}

vec3 rt_tonemap_aces_filmic(vec3 x) {
    x = max(x, vec3(0.0));
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 rt_unproject_depth(vec2 uv, float raw_d) {
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, -(uv.y * 2.0 - 1.0));
    vec4 w4 = u_frame.inv_view_proj * vec4(ndc.x, ndc.y, raw_d * 2.0 - 1.0, 1.0);
    float s = (w4.w >= 0.0) ? 1.0 : -1.0;
    return w4.xyz / (max(abs(w4.w), 1e-6) * s);
}

vec3 rt_camera_ray_dir(vec2 uv) {
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, -(uv.y * 2.0 - 1.0));
    vec4 far4 = u_frame.inv_view_proj * vec4(ndc.x, ndc.y, 1.0, 1.0);
    float s = (far4.w >= 0.0) ? 1.0 : -1.0;
    vec3 far_p = far4.xyz / (max(abs(far4.w), 1e-6) * s);
    return normalize(far_p - u_frame.camera_origin.xyz);
}

vec2 rt_project_prev_uv(vec3 world_pos, out float prev_clip_w) {
    vec4 pclip = u_frame.prev_view_proj * vec4(world_pos, 1.0);
    prev_clip_w = pclip.w;
    if (pclip.w <= 1e-5) {
        return vec2(-2.0);
    }
    vec2 pndc = pclip.xy / pclip.w;
    return vec2(pndc.x * 0.5 + 0.5, 0.5 - pndc.y * 0.5);
}

#endif // VK_RT_UBO_GLSL
