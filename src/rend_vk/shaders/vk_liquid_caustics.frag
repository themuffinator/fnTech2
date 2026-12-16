#version 450
#extension GL_GOOGLE_include_directive : require

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    layout(offset = 80)    vec4 view_origin;
    layout(offset = 11520) vec4 fx_params;
    layout(offset = 11776) vec4 r11_sun_dir;
    layout(offset = 11792) vec4 r11_sun_color;
    layout(offset = 12320) vec4 liquid_bounds;
    layout(offset = 12448) mat4 liquid_inv_view_proj;
    layout(offset = 12512) vec4 liquid_vol_min[8];
    layout(offset = 12640) vec4 liquid_vol_max[8];
    layout(offset = 12768) vec4 liquid_vol_info;
    layout(offset = 12816) vec4 bank_info;
    vec4 bank_edges[32];
};
layout(set = 2, binding = 13) uniform sampler2DArray liquid_atlas_sampler;
layout(set = 3, binding = 2)  uniform sampler2D liquid_depth_sampler;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_color;
#ifdef VK_WORLD_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

#define MEDIUM_EYE view_origin.xyz
#define MEDIUM_TIME fx_params.y
#define MEDIUM_Y -1.0
#include "../../renderer/liquid_medium.glsl"
