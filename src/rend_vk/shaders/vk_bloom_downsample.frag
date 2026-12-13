#version 450

layout(set = 0, binding = 0) uniform sampler2D src_sampler;

layout(push_constant) uniform BloomPush {
    // xy = dst_size, zw = src_inv_size (1 / src_w, 1 / src_h).
    vec4 sizes;
    vec4 params;
    vec4 aux;
} push_data;

layout(location = 0) out vec4 out_color;

void main() {
    vec2 dst_size = max(push_data.sizes.xy, vec2(1.0));
    vec2 tc = gl_FragCoord.xy / dst_size;
    vec2 d = push_data.sizes.zw;

    vec3 a  = texture(src_sampler, tc + vec2(-2.0, -2.0) * d).rgb;
    vec3 b  = texture(src_sampler, tc + vec2( 0.0, -2.0) * d).rgb;
    vec3 c  = texture(src_sampler, tc + vec2( 2.0, -2.0) * d).rgb;
    vec3 d0 = texture(src_sampler, tc + vec2(-2.0,  0.0) * d).rgb;
    vec3 e  = texture(src_sampler, tc).rgb;
    vec3 f  = texture(src_sampler, tc + vec2( 2.0,  0.0) * d).rgb;
    vec3 g  = texture(src_sampler, tc + vec2(-2.0,  2.0) * d).rgb;
    vec3 h  = texture(src_sampler, tc + vec2( 0.0,  2.0) * d).rgb;
    vec3 i  = texture(src_sampler, tc + vec2( 2.0,  2.0) * d).rgb;
    vec3 j  = texture(src_sampler, tc + vec2(-1.0, -1.0) * d).rgb;
    vec3 k  = texture(src_sampler, tc + vec2( 1.0, -1.0) * d).rgb;
    vec3 l  = texture(src_sampler, tc + vec2(-1.0,  1.0) * d).rgb;
    vec3 m  = texture(src_sampler, tc + vec2( 1.0,  1.0) * d).rgb;

    vec3 sum = e * 0.125;
    sum += (a + c + g + i) * 0.03125;
    sum += (b + d0 + f + h) * 0.0625;
    sum += (j + k + l + m) * 0.125;
    out_color = vec4(max(sum, vec3(0.0)), 1.0);
}
