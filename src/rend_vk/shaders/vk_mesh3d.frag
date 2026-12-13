#version 450

layout(set = 0, binding = 0) uniform Mesh3DParams {
    mat4 mvp;
    mat4 model;
    vec4 color;
    vec4 light_dir_flags;
    vec4 ambient;
    vec4 diffuse;
} u;

layout(set = 1, binding = 0) uniform sampler2D tex0;
layout(set = 2, binding = 0) uniform sampler2D tex1;

layout(location = 0) in vec3 in_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec2 in_lm_uv;
layout(location = 3) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    int flags = int(u.light_dir_flags.w + 0.5);
    vec4 c = texture(tex0, in_uv) * in_color * u.color;
    if ((flags & 512) != 0 && c.a < 0.5)
        discard;
    if ((flags & 128) != 0) {
        vec3 lm = texture(tex1, in_lm_uv).rgb;
        if ((flags & 2048) != 0)
            lm *= 2.0;
        c.rgb *= lm;
    }
    if ((flags & 4096) != 0) {
        c.a *= texture(tex1, in_lm_uv).a;
    }
    if ((flags & 256) != 0) {
        float ndl = max(dot(normalize(in_normal), normalize(u.light_dir_flags.xyz)), 0.0);
        c.rgb *= (u.ambient.rgb + u.diffuse.rgb * ndl);
    }
    out_color = c;
}
