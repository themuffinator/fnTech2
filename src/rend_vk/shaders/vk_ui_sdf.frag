#version 450

layout(push_constant) uniform UiSdfPC {
    vec4 rect;
    vec4 params;
    uvec4 colors;
} pc;

layout(location = 0) in vec2 in_local;

layout(location = 0) out vec4 out_color;

float sdRoundedBox(vec2 p, vec2 b, float r)
{
    float rr = clamp(r, 0.0, min(b.x, b.y));
    vec2 q = abs(p) - b + vec2(rr);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rr;
}

void main()
{
    vec2 half_sz = pc.rect.zw * 0.5;
    float d = sdRoundedBox(in_local, half_sz, pc.params.z);
    float aa = max(fwidth(d), 0.75);

    float outer_cov = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d);
    vec4 fill = unpackUnorm4x8(pc.colors.x);
    vec4 border = unpackUnorm4x8(pc.colors.y);
    vec4 glow = unpackUnorm4x8(pc.colors.z);

    vec4 fill_pm = vec4(fill.rgb * fill.a, fill.a);
    vec4 col = fill_pm;

    float bw = max(pc.params.w, 0.0);
    if (bw > 0.001 && border.a > 0.001) {
        float inner_cov = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d + bw);
        float border_mask = clamp(1.0 - inner_cov, 0.0, 1.0);
        vec4 b_pm = vec4(border.rgb * border.a, border.a) * border_mask;
        col = b_pm + fill_pm * (1.0 - b_pm.a);
    }

    col *= outer_cov;

    if (glow.a > 0.001 && d > 0.0) {
        float g_cov = exp(-d * 0.55) * (1.0 - outer_cov);
        vec4 g_pm = vec4(glow.rgb * glow.a, glow.a) * g_cov;
        col += g_pm * (1.0 - col.a);
    }

    if (col.a <= 0.001) {
        discard;
    }

    out_color = col;
}
