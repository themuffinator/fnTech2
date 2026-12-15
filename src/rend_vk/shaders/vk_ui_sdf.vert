#version 450

layout(push_constant) uniform UiSdfPC {
    vec4 rect;
    vec4 params;
    uvec4 colors;
} pc;

layout(location = 0) out vec2 out_local;

void main()
{
    vec2 uv = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    float pad = ((pc.colors.z >> 24u) != 0u) ? 6.0 : 1.5;
    vec2 pos = pc.rect.xy - vec2(pad) + uv * (pc.rect.zw + vec2(pad * 2.0));
    vec2 inv_vp = vec2(1.0) / max(pc.params.xy, vec2(1.0));
    vec2 ndc = vec2(pos.x * inv_vp.x * 2.0 - 1.0, 1.0 - pos.y * inv_vp.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    out_local = pos - (pc.rect.xy + pc.rect.zw * 0.5);
}
