#version 450

layout(set = 0, binding = 0) uniform sampler2D src_sampler;

layout(std140, set = 1, binding = 0) uniform BloomKernel {
    // Symmetric bilinear-paired Gaussian: tap 0 is center (offset 0),
    // taps 1..count-1 are sampled symmetrically at +offset and -offset.
    vec4 offset_weight[26];
} bloom_kernel;

layout(push_constant) uniform BloomPush {
    // xy = dst_size, zw = src_inv_size.
    vec4 sizes;
    // x = symmetric tap count (1..26).
    vec4 params;
    vec4 aux;
} push_data;

layout(location = 0) out vec4 out_color;

void main() {
    vec2 dst_size = max(push_data.sizes.xy, vec2(1.0));
    vec2 tc = gl_FragCoord.xy / dst_size;
    vec2 texel = push_data.sizes.zw;
#ifdef VK_BLOOM_BLUR_HORIZONTAL
    vec2 direction = vec2(texel.x, 0.0);
#else
    vec2 direction = vec2(0.0, texel.y);
#endif
    int count = clamp(int(push_data.params.x + 0.5), 1, 26);
    vec3 sum = texture(src_sampler, tc).rgb * bloom_kernel.offset_weight[0].y;
    for (int i = 1; i < count; ++i) {
        vec2 tap = bloom_kernel.offset_weight[i].xy;
        vec2 ofs = direction * tap.x;
        sum += (texture(src_sampler, tc + ofs).rgb +
                texture(src_sampler, tc - ofs).rgb) * tap.y;
    }
    out_color = vec4(max(sum, vec3(0.0)), 1.0);
}
