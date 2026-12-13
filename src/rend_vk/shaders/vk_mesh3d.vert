#version 450

layout(set = 0, binding = 0) uniform Mesh3DParams {
    mat4 mvp;
    mat4 model;
    vec4 color;
    vec4 light_dir_flags;
    vec4 ambient;
    vec4 diffuse;
} u;

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec2 in_lm_uv;
layout(location = 4) in vec4 in_color;

layout(location = 0) out vec3 out_normal;
layout(location = 1) out vec2 out_uv;
layout(location = 2) out vec2 out_lm_uv;
layout(location = 3) out vec4 out_color;

void main()
{
    gl_Position = u.mvp * vec4(in_pos, 1.0);
    vec3 n = mat3(u.model) * in_normal;
    float nl = length(n);
    out_normal = (nl > 1e-5) ? (n / nl) : vec3(0.0, 0.0, 1.0);
    out_uv = in_uv;
    out_lm_uv = in_lm_uv;
    out_color = in_color;
}
