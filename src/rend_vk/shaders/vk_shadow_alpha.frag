#version 450

// Alpha-tested BSP casters use the same texture alpha threshold as the
// visible Vulkan world path.  This shader is selected only for material
// subdraws; opaque shadow geometry retains the depth-only fast pipeline.
layout(set = 0, binding = 0) uniform sampler2D tex_sampler;
layout(location = 0) in vec2 in_uv;

#ifdef VK_SHADOW_MOMENT
layout(push_constant) uniform Push {
    mat4 view_proj;
    float filter_mode;
    float evsm_exponent;
    float depth_near;
    float depth_inv_range;
} push_data;

layout(location = 0) out vec4 out_moment;
#endif

void main() {
#ifdef VK_SHADOW_MOMENT
    float d = (push_data.depth_inv_range > 0.0)
        ? clamp((1.0 / max(gl_FragCoord.w, 1e-6) - push_data.depth_near) *
                push_data.depth_inv_range, 0.0, 1.0)
        : clamp(gl_FragCoord.z, 0.0, 1.0);
    float dx = dFdx(d);
    float dy = dFdy(d);
#endif
    if (texture(tex_sampler, in_uv).a <= 0.666) {
        discard;
    }

#ifdef VK_SHADOW_MOMENT
    float dslope2 = dx * dx + dy * dy;
    if (int(push_data.filter_mode + 0.5) == 3) {
        float e = push_data.evsm_exponent;
        float x = 2.0 * d - 1.0;
        float pos = exp(clamp(e * x, -e, e));
        float neg = -exp(clamp(-e * x, -e, e));
        float var_factor = min(e * e * dslope2, 0.25);
        out_moment = vec4(pos, pos * pos * (1.0 + var_factor),
                          neg, neg * neg * (1.0 + var_factor));
    } else {
        float var_d = min(0.25 * dslope2, 0.01);
        out_moment = vec4(d, d * d + var_d, 0.0, 1.0);
    }
#endif
}
