#version 450

layout(location = 0) out vec4 out_color;
#ifdef VK_SKY3D_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

void main() {
    out_color = vec4(0.0);
#ifdef VK_SKY3D_BLOOM_MRT
    out_bloom = vec4(0.0);
#endif
}
