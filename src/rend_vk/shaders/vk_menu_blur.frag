#version 450

// Native Vulkan in-game menu soft-focus pyramid shader (downsample, 3-tap
// linear-sampling binomial-5 separable blur, and alpha-blended composite).
layout(set = 0, binding = 0) uniform sampler2D src_sampler;

layout(push_constant) uniform MenuBlurPush {
    // xy = viewport origin (px), zw = viewport size (px)
    vec4 rect;
    // xy = UV tap step (0 for plain bilinear downsample/composite), z = alpha, w = reserved
    vec4 params;
} push_data;

layout(location = 0) out vec4 out_color;

void main()
{
    vec2 dst_size = max(push_data.rect.zw, vec2(1.0));
    vec2 tc = clamp((gl_FragCoord.xy - push_data.rect.xy) / dst_size,
                    vec2(0.0), vec2(1.0));
    vec2 step_uv = push_data.params.xy;
    vec3 color = texture(src_sampler, tc - step_uv).rgb * 0.3125
               + texture(src_sampler, tc).rgb * 0.375
               + texture(src_sampler, tc + step_uv).rgb * 0.3125;
    out_color = vec4(max(color, vec3(0.0)), push_data.params.z);
}
