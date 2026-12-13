#version 450

layout(set = 0, binding = 0) uniform sampler2D src_sampler;

layout(push_constant) uniform BloomPush {
    // xy = dst_size, zw = src_inv_size (1 / src_w, 1 / src_h).
    vec4 sizes;
    // x = tent_radius (in source texels), y = scatter_alpha.
    vec4 params;
    vec4 aux;
} push_data;

layout(location = 0) out vec4 out_color;

void main() {
    vec2 dst_size = max(push_data.sizes.xy, vec2(1.0));
    vec2 tc = gl_FragCoord.xy / dst_size;
    vec2 d = push_data.sizes.zw * push_data.params.x;

    vec3 sum = texture(src_sampler, tc).rgb * 4.0;
    sum += (texture(src_sampler, tc + vec2(-d.x,  0.0)).rgb +
            texture(src_sampler, tc + vec2( d.x,  0.0)).rgb +
            texture(src_sampler, tc + vec2( 0.0, -d.y)).rgb +
            texture(src_sampler, tc + vec2( 0.0,  d.y)).rgb) * 2.0;
    sum += texture(src_sampler, tc + vec2(-d.x, -d.y)).rgb +
           texture(src_sampler, tc + vec2( d.x, -d.y)).rgb +
           texture(src_sampler, tc + vec2(-d.x,  d.y)).rgb +
           texture(src_sampler, tc + vec2( d.x,  d.y)).rgb;
    out_color = vec4(max(sum * 0.0625, vec3(0.0)), push_data.params.y);
}
