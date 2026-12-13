#version 450

layout(push_constant) uniform Push {
    mat4 view_proj;
    float filter_mode;
    float evsm_exponent;
    float depth_near;
    float depth_inv_range;
} push_data;

layout(location = 0) out vec4 out_moment;

void main() {
    float d = (push_data.depth_inv_range > 0.0)
        ? clamp((1.0 / max(gl_FragCoord.w, 1e-6) - push_data.depth_near) *
                push_data.depth_inv_range, 0.0, 1.0)
        : clamp(gl_FragCoord.z, 0.0, 1.0);
    float dx = dFdx(d);
    float dy = dFdy(d);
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
}
