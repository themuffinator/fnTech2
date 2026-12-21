#version 450

layout(location = 0) out vec2 out_ndc;

void main() {
    vec2 p = vec2((gl_VertexIndex == 1) ? 3.0 : -1.0,
                  (gl_VertexIndex == 2) ? 3.0 : -1.0);
    out_ndc = p;
    gl_Position = vec4(p, 1.0, 1.0);
}
