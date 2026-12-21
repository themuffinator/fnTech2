/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "gl.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool        in_use;
    GLuint      vbo;
    GLuint      ebo;
    uint32_t    num_verts;
    uint32_t    num_indices;
} gl_mesh3d_geom_slot_t;

static struct {
    bool                    program_attempted;
    GLuint                  program;
    GLuint                  vao;
    GLuint                  dyn_vbo;
    GLuint                  dyn_ebo;
    size_t                  dyn_vbo_bytes;
    size_t                  dyn_ebo_bytes;
    size_t                  dyn_vbo_offset;
    size_t                  dyn_ebo_offset;
    unsigned                dyn_frame;
    bool                    dyn_frame_valid;

    GLint                   loc_mvp;
    GLint                   loc_model;
    GLint                   loc_color;
    GLint                   loc_light_dir;
    GLint                   loc_ambient;
    GLint                   loc_diffuse;
    GLint                   loc_flags;
    GLint                   loc_tex0;
    GLint                   loc_tex1;

    gl_mesh3d_geom_slot_t  *geoms;
    uint32_t                geom_capacity;

    bool                    in_view;
    r_mesh3d_view_t         view;
    float                   vp_matrix[16];

    /* Cached per-view GL state to avoid redundant binds/uniforms across draws */
    bool                    state_valid;
    uint32_t                last_flags;
    GLuint                  last_tex0;
    GLuint                  last_tex1;
    GLuint                  last_vbo;
    GLuint                  last_ebo;
    size_t                  last_vbo_offset;
    float                   last_color[4];
} gl_m3d;

static void M3D_Mat4Mul(float out[16], const float a[16], const float b[16])
{
    float r[16];
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    memcpy(out, r, sizeof(r));
}

static GLuint M3D_CompileShader(GLenum type, const char *header, const char *body)
{
    GLuint sh = qglCreateShader(type);
    if (!sh)
        return 0;
    const char *srcs[2] = { header, body };
    qglShaderSource(sh, 2, srcs, NULL);
    qglCompileShader(sh);
    GLint ok = 0;
    qglGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        qglGetShaderInfoLog(sh, sizeof(log), NULL, log);
        Com_WPrintf("GL Mesh3D shader compile failed: %s\n", log);
        qglDeleteShader(sh);
        return 0;
    }
    return sh;
}

static bool M3D_EnsureProgram(void)
{
    if (gl_m3d.program)
        return true;
    if (gl_m3d.program_attempted)
        return false;
    gl_m3d.program_attempted = true;

    if (!qglCreateProgram || !qglCreateShader || !qglGenBuffers || !qglBufferData)
        return false;

    const bool use_es = gl_config.ver_es >= QGL_VER(3, 0);
    const char *glsl_ver = use_es
        ? "#version 300 es\nprecision highp float;\n"
        : (gl_config.ver_sl >= QGL_VER(1, 50)
               ? "#version 150\n"
               : (gl_config.ver_sl >= QGL_VER(1, 40) ? "#version 140\n" : "#version 130\n"));
    const char *vs_src = use_es ?
        "layout(location = 0) in vec3 a_pos;\n"
        "layout(location = 1) in vec3 a_normal;\n"
        "layout(location = 2) in vec2 a_uv;\n"
        "layout(location = 3) in vec2 a_lm_uv;\n"
        "layout(location = 4) in vec4 a_color;\n"
        "uniform mat4 u_mvp;\n"
        "uniform mat4 u_model;\n"
        "out vec3 v_normal;\n"
        "out vec2 v_uv;\n"
        "out vec2 v_lm_uv;\n"
        "out vec4 v_color;\n"
        "void main() {\n"
        "  gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
        "  vec3 n = mat3(u_model) * a_normal;\n"
        "  float nl = length(n);\n"
        "  v_normal = (nl > 1e-5) ? (n / nl) : vec3(0.0, 0.0, 1.0);\n"
        "  v_uv = a_uv;\n"
        "  v_lm_uv = a_lm_uv;\n"
        "  v_color = a_color;\n"
        "}\n"
        :
        "in vec3 a_pos;\n"
        "in vec3 a_normal;\n"
        "in vec2 a_uv;\n"
        "in vec2 a_lm_uv;\n"
        "in vec4 a_color;\n"
        "uniform mat4 u_mvp;\n"
        "uniform mat4 u_model;\n"
        "out vec3 v_normal;\n"
        "out vec2 v_uv;\n"
        "out vec2 v_lm_uv;\n"
        "out vec4 v_color;\n"
        "void main() {\n"
        "  gl_Position = u_mvp * vec4(a_pos, 1.0);\n"
        "  vec3 n = mat3(u_model) * a_normal;\n"
        "  float nl = length(n);\n"
        "  v_normal = (nl > 1e-5) ? (n / nl) : vec3(0.0, 0.0, 1.0);\n"
        "  v_uv = a_uv;\n"
        "  v_lm_uv = a_lm_uv;\n"
        "  v_color = a_color;\n"
        "}\n";

    const char *fs_src =
        "in vec3 v_normal;\n"
        "in vec2 v_uv;\n"
        "in vec2 v_lm_uv;\n"
        "in vec4 v_color;\n"
        "uniform sampler2D u_tex0;\n"
        "uniform sampler2D u_tex1;\n"
        "uniform vec4 u_color;\n"
        "uniform vec3 u_light_dir;\n"
        "uniform vec3 u_ambient;\n"
        "uniform vec3 u_diffuse;\n"
        "uniform int u_flags;\n"
        "out vec4 o_color;\n"
        "void main() {\n"
        "  vec4 c = texture(u_tex0, v_uv) * v_color * u_color;\n"
        "  if ((u_flags & 512) != 0 && c.a < 0.5) discard;\n"
        "  if ((u_flags & 128) != 0) {\n"
        "    vec3 lm = texture(u_tex1, v_lm_uv).rgb;\n"
        "    if ((u_flags & 2048) != 0) lm *= 2.0;\n"
        "    c.rgb *= lm;\n"
        "  }\n"
        "  if ((u_flags & 4096) != 0) {\n"
        "    c.a *= texture(u_tex1, v_lm_uv).a;\n"
        "  }\n"
        "  if ((u_flags & 256) != 0) {\n"
        "    float ndl = max(dot(normalize(v_normal), normalize(u_light_dir)), 0.0);\n"
        "    c.rgb *= (u_ambient + u_diffuse * ndl);\n"
        "  }\n"
        "  o_color = c;\n"
        "}\n";

    GLuint vs = M3D_CompileShader(GL_VERTEX_SHADER, glsl_ver, vs_src);
    GLuint fs = M3D_CompileShader(GL_FRAGMENT_SHADER, glsl_ver, fs_src);
    if (!vs || !fs) {
        if (vs) qglDeleteShader(vs);
        if (fs) qglDeleteShader(fs);
        return false;
    }

    GLuint prog = qglCreateProgram();
    qglAttachShader(prog, vs);
    qglAttachShader(prog, fs);
    qglBindAttribLocation(prog, 0, "a_pos");
    qglBindAttribLocation(prog, 1, "a_normal");
    qglBindAttribLocation(prog, 2, "a_uv");
    qglBindAttribLocation(prog, 3, "a_lm_uv");
    qglBindAttribLocation(prog, 4, "a_color");
    qglLinkProgram(prog);
    qglDeleteShader(vs);
    qglDeleteShader(fs);

    GLint ok = 0;
    qglGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        qglGetProgramInfoLog(prog, sizeof(log), NULL, log);
        Com_WPrintf("GL Mesh3D program link failed: %s\n", log);
        qglDeleteProgram(prog);
        return false;
    }

    gl_m3d.program = prog;
    gl_m3d.loc_mvp = qglGetUniformLocation(prog, "u_mvp");
    gl_m3d.loc_model = qglGetUniformLocation(prog, "u_model");
    gl_m3d.loc_color = qglGetUniformLocation(prog, "u_color");
    gl_m3d.loc_light_dir = qglGetUniformLocation(prog, "u_light_dir");
    gl_m3d.loc_ambient = qglGetUniformLocation(prog, "u_ambient");
    gl_m3d.loc_diffuse = qglGetUniformLocation(prog, "u_diffuse");
    gl_m3d.loc_flags = qglGetUniformLocation(prog, "u_flags");
    gl_m3d.loc_tex0 = qglGetUniformLocation(prog, "u_tex0");
    gl_m3d.loc_tex1 = qglGetUniformLocation(prog, "u_tex1");

    if (qglGenVertexArrays)
        qglGenVertexArrays(1, &gl_m3d.vao);
    qglGenBuffers(1, &gl_m3d.dyn_vbo);
    qglGenBuffers(1, &gl_m3d.dyn_ebo);
    return true;
}

static void M3D_BindVertexLayout(GLuint vbo, GLuint ebo, size_t vbo_offset)
{
    if (gl_m3d.state_valid && gl_m3d.last_vbo == vbo &&
        gl_m3d.last_ebo == ebo && gl_m3d.last_vbo_offset == vbo_offset)
        return;

    if (gl_m3d.vao && qglBindVertexArray)
        qglBindVertexArray(gl_m3d.vao);
    qglBindBuffer(GL_ARRAY_BUFFER, vbo);
    qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);

    const GLsizei stride = (GLsizei)sizeof(r_mesh3d_vertex_t);
    qglEnableVertexAttribArray(0);
    qglVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (const void *)(vbo_offset + offsetof(r_mesh3d_vertex_t, pos)));
    qglEnableVertexAttribArray(1);
    qglVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, (const void *)(vbo_offset + offsetof(r_mesh3d_vertex_t, normal)));
    qglEnableVertexAttribArray(2);
    qglVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (const void *)(vbo_offset + offsetof(r_mesh3d_vertex_t, uv)));
    qglEnableVertexAttribArray(3);
    qglVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, stride, (const void *)(vbo_offset + offsetof(r_mesh3d_vertex_t, lm_uv)));
    qglEnableVertexAttribArray(4);
    qglVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, (const void *)(vbo_offset + offsetof(r_mesh3d_vertex_t, rgba)));
    gl_m3d.last_vbo = vbo;
    gl_m3d.last_ebo = ebo;
    gl_m3d.last_vbo_offset = vbo_offset;
}

static void M3D_DrawBuffers(GLuint vbo, GLuint ebo, size_t vbo_offset,
                            size_t ebo_offset, uint32_t num_indices,
                            const float *model_mat4, qhandle_t texture,
                            qhandle_t lightmap, uint32_t flags,
                            const float color[4])
{
    if (!gl_m3d.in_view || !num_indices || !M3D_EnsureProgram())
        return;

    const float *model = model_mat4 ? model_mat4 : gl_identity;
    float mvp[16];
    M3D_Mat4Mul(mvp, gl_m3d.vp_matrix, model);

    float col[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    if (color) {
        col[0] = color[0];
        col[1] = color[1];
        col[2] = color[2];
        col[3] = color[3];
    }

    if (!gl_m3d.state_valid) {
        qglUseProgram(gl_m3d.program);
        if (gl_m3d.loc_light_dir >= 0) qglUniform3fv(gl_m3d.loc_light_dir, 1, gl_m3d.view.light_dir);
        if (gl_m3d.loc_ambient >= 0) qglUniform3fv(gl_m3d.loc_ambient, 1, gl_m3d.view.ambient_rgb);
        if (gl_m3d.loc_diffuse >= 0) qglUniform3fv(gl_m3d.loc_diffuse, 1, gl_m3d.view.diffuse_rgb);
        if (gl_m3d.loc_tex0 >= 0) qglUniform1i(gl_m3d.loc_tex0, 0);
        if (gl_m3d.loc_tex1 >= 0) qglUniform1i(gl_m3d.loc_tex1, 1);
    }

    if (gl_m3d.loc_mvp >= 0) qglUniformMatrix4fv(gl_m3d.loc_mvp, 1, GL_FALSE, mvp);
    if (gl_m3d.loc_model >= 0) qglUniformMatrix4fv(gl_m3d.loc_model, 1, GL_FALSE, model);
    if (!gl_m3d.state_valid || memcmp(gl_m3d.last_color, col, sizeof(col)) != 0) {
        if (gl_m3d.loc_color >= 0) qglUniform4fv(gl_m3d.loc_color, 1, col);
        memcpy(gl_m3d.last_color, col, sizeof(col));
    }

    GLuint tex0 = TEXNUM_WHITE;
    if (texture) {
        const image_t *img = IMG_ForHandle(texture);
        if (img && img->texnum)
            tex0 = img->texnum;
    }
    GLuint tex1 = TEXNUM_WHITE;
    if (lightmap) {
        const image_t *img = IMG_ForHandle(lightmap);
        if (img && img->texnum)
            tex1 = img->texnum;
    }

    if (!gl_m3d.state_valid) {
        GL_BindSampler(TMU_TEXTURE, 0);
        GL_BindSampler(TMU_LIGHTMAP, 0);
    }
    if (!gl_m3d.state_valid || gl_m3d.last_tex0 != tex0) {
        qglActiveTexture(GL_TEXTURE0);
        qglBindTexture(GL_TEXTURE_2D, tex0);
        gls.texnums[TMU_TEXTURE] = tex0;
        gls.server_tmu = TMU_TEXTURE;
        gl_m3d.last_tex0 = tex0;
    }
    if (!gl_m3d.state_valid || gl_m3d.last_tex1 != tex1) {
        qglActiveTexture(GL_TEXTURE1);
        qglBindTexture(GL_TEXTURE_2D, tex1);
        gls.texnums[TMU_LIGHTMAP] = tex1;
        qglActiveTexture(GL_TEXTURE0);
        gls.server_tmu = TMU_TEXTURE;
        gl_m3d.last_tex1 = tex1;
    }

    const uint32_t diff = gl_m3d.state_valid ? (flags ^ gl_m3d.last_flags) : ~0u;
    if (diff) {
        if (gl_m3d.loc_flags >= 0) qglUniform1i(gl_m3d.loc_flags, (GLint)flags);
        if (diff & R_M3D_DEPTH_TEST) {
            if (flags & R_M3D_DEPTH_TEST) {
                qglEnable(GL_DEPTH_TEST);
                qglDepthFunc(GL_LEQUAL);
            } else {
                qglDisable(GL_DEPTH_TEST);
            }
        }
        if (diff & R_M3D_DEPTH_WRITE)
            qglDepthMask((flags & R_M3D_DEPTH_WRITE) ? GL_TRUE : GL_FALSE);

        if (diff & (R_M3D_CULL_BACK | R_M3D_CULL_FRONT)) {
            if (flags & (R_M3D_CULL_BACK | R_M3D_CULL_FRONT)) {
                qglEnable(GL_CULL_FACE);
                qglCullFace((flags & R_M3D_CULL_FRONT) ? GL_FRONT : GL_BACK);
            } else {
                qglDisable(GL_CULL_FACE);
            }
        }

        if (diff & (R_M3D_BLEND_ALPHA | R_M3D_BLEND_ADD | R_M3D_BLEND_FILTER)) {
            if (flags & R_M3D_BLEND_ALPHA) {
                qglEnable(GL_BLEND);
                qglBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            } else if (flags & R_M3D_BLEND_ADD) {
                qglEnable(GL_BLEND);
                qglBlendFunc(GL_SRC_ALPHA, GL_ONE);
            } else if (flags & R_M3D_BLEND_FILTER) {
                qglEnable(GL_BLEND);
                qglBlendFunc(GL_DST_COLOR, GL_ZERO);
            } else {
                qglDisable(GL_BLEND);
            }
        }
        gl_m3d.last_flags = flags;
    }

    M3D_BindVertexLayout(vbo, ebo, vbo_offset);
    gl_m3d.state_valid = true;
    GLenum mode = (flags & R_M3D_LINES) ? GL_LINES : GL_TRIANGLES;
    qglDrawElements(mode, (GLsizei)num_indices, GL_UNSIGNED_INT, (const void *)ebo_offset);
}

void GL_R_Mesh3D_BeginView(const r_mesh3d_view_t *view)
{
    if (!view || view->width <= 0 || view->height <= 0)
        return;

    GL_Flush2D();

    gl_m3d.view = *view;
    if (VectorLength(gl_m3d.view.light_dir) < 1e-4f) {
        gl_m3d.view.light_dir[0] = 0.4f;
        gl_m3d.view.light_dir[1] = 0.6f;
        gl_m3d.view.light_dir[2] = 0.7f;
    }
    M3D_Mat4Mul(gl_m3d.vp_matrix, gl_m3d.view.proj_matrix, gl_m3d.view.view_matrix);
    gl_m3d.in_view = true;
    gl_m3d.state_valid = false;
    gl_m3d.last_vbo = 0;
    gl_m3d.last_ebo = 0;
    gl_m3d.last_vbo_offset = 0;

    const int phys_h = R_PhysicalHeight();
    const int gl_y = phys_h - (r_config.crop_y + view->y + view->height);
    qglViewport(r_config.crop_x + view->x, gl_y, view->width, view->height);

    if (view->enable_scissor) {
        int sx = max(0, view->scissor_px.left);
        int sy_top = max(0, view->scissor_px.top);
        int sw = max(0, min(r_config.width, view->scissor_px.right) - sx);
        int sh = max(0, min(r_config.height, view->scissor_px.bottom) - sy_top);
        qglEnable(GL_SCISSOR_TEST);
        qglScissor(r_config.crop_x + sx,
                   phys_h - (r_config.crop_y + sy_top + sh), sw, sh);
    } else {
        qglEnable(GL_SCISSOR_TEST);
        qglScissor(r_config.crop_x + view->x, gl_y, view->width, view->height);
    }

    qglFrontFace(GL_CW);
    GL_DepthRange(0.0f, 1.0f);

    GLbitfield clear_mask = 0;
    if (view->clear_color) {
        qglClearColor(view->clear_rgba[0], view->clear_rgba[1],
                      view->clear_rgba[2], view->clear_rgba[3]);
        clear_mask |= GL_COLOR_BUFFER_BIT;
    }
    if (view->clear_depth) {
        qglDepthMask(GL_TRUE);
        GL_ClearDepth(1.0f);
        clear_mask |= GL_DEPTH_BUFFER_BIT;
    }
    if (clear_mask)
        qglClear(clear_mask);
}

r_mesh3d_geom_t GL_R_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                    const uint32_t *indices, uint32_t num_indices)
{
    r_mesh3d_geom_t out = { 0 };
    if (!verts || !indices || !num_verts || !num_indices || !M3D_EnsureProgram())
        return out;

    uint32_t handle = 0;
    for (uint32_t i = 1; i < gl_m3d.geom_capacity; i++) {
        if (!gl_m3d.geoms[i].in_use) {
            handle = i;
            break;
        }
    }
    if (!handle) {
        uint32_t new_cap = gl_m3d.geom_capacity ? gl_m3d.geom_capacity * 2u : 64u;
        gl_mesh3d_geom_slot_t *next = realloc(gl_m3d.geoms, new_cap * sizeof(*next));
        if (!next)
            return out;
        memset(next + gl_m3d.geom_capacity, 0,
               (new_cap - gl_m3d.geom_capacity) * sizeof(*next));
        gl_m3d.geoms = next;
        handle = gl_m3d.geom_capacity ? gl_m3d.geom_capacity : 1u;
        gl_m3d.geom_capacity = new_cap;
    }

    gl_mesh3d_geom_slot_t *slot = &gl_m3d.geoms[handle];
    qglGenBuffers(1, &slot->vbo);
    qglGenBuffers(1, &slot->ebo);
    if (gl_m3d.vao && qglBindVertexArray)
        qglBindVertexArray(gl_m3d.vao);
    qglBindBuffer(GL_ARRAY_BUFFER, slot->vbo);
    qglBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(num_verts * sizeof(*verts)), verts, GL_STATIC_DRAW);
    qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, slot->ebo);
    qglBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(num_indices * sizeof(*indices)), indices, GL_STATIC_DRAW);
    if (gl_m3d.vao && qglBindVertexArray)
        qglBindVertexArray(gl_m3d.in_view ? gl_m3d.vao : gl_static.array_object);
    qglBindBuffer(GL_ARRAY_BUFFER, 0);
    qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    gl_m3d.last_vbo = 0;
    gl_m3d.last_ebo = 0;
    gl_m3d.last_vbo_offset = (size_t)-1;
    gls.currentbuffer[GLB_VBO] = 0;
    gls.currentbuffer[GLB_EBO] = 0;
    gls.currentva = VA_NONE;

    slot->in_use = true;
    slot->num_verts = num_verts;
    slot->num_indices = num_indices;
    out.handle = handle;
    return out;
}

void GL_R_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                              qhandle_t texture, qhandle_t lightmap,
                              uint32_t flags, const float color[4])
{
    if (!geom.handle || geom.handle >= gl_m3d.geom_capacity)
        return;
    const gl_mesh3d_geom_slot_t *slot = &gl_m3d.geoms[geom.handle];
    if (!slot->in_use || !slot->vbo || !slot->ebo)
        return;
    M3D_DrawBuffers(slot->vbo, slot->ebo, 0, 0, slot->num_indices,
                    model_mat4, texture, lightmap, flags, color);
}

void GL_R_Mesh3D_Release(r_mesh3d_geom_t geom)
{
    if (!geom.handle || geom.handle >= gl_m3d.geom_capacity)
        return;
    gl_mesh3d_geom_slot_t *slot = &gl_m3d.geoms[geom.handle];
    if (!slot->in_use)
        return;
    if (slot->vbo && slot->vbo == gl_m3d.last_vbo) {
        gl_m3d.last_vbo = 0;
        gl_m3d.last_vbo_offset = (size_t)-1;
    }
    if (slot->ebo && slot->ebo == gl_m3d.last_ebo) {
        gl_m3d.last_ebo = 0;
    }
    if (slot->vbo && qglDeleteBuffers)
        qglDeleteBuffers(1, &slot->vbo);
    if (slot->ebo && qglDeleteBuffers)
        qglDeleteBuffers(1, &slot->ebo);
    memset(slot, 0, sizeof(*slot));
}

void GL_R_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                               const uint32_t *indices, uint32_t num_indices,
                               const float *model_mat4, qhandle_t texture,
                               qhandle_t lightmap, uint32_t flags,
                               const float color[4])
{
    if (!gl_m3d.in_view || !verts || !indices || !num_verts || !num_indices)
        return;
    if (!M3D_EnsureProgram())
        return;

    const size_t vbytes = (size_t)num_verts * sizeof(*verts);
    const size_t ibytes = (size_t)num_indices * sizeof(*indices);

    if (gl_m3d.vao && qglBindVertexArray)
        qglBindVertexArray(gl_m3d.vao);

    const bool new_frame = !gl_m3d.dyn_frame_valid || gl_m3d.dyn_frame != glr.drawframe;
    if (new_frame) {
        gl_m3d.dyn_frame = glr.drawframe;
        gl_m3d.dyn_frame_valid = true;
    }

    /* Per-frame append buffer for dyn_vbo: orphan once per frame or on wrap/growth. */
    size_t vbo_offset = new_frame ? 0 : ((gl_m3d.dyn_vbo_offset + 15u) & ~((size_t)15u));
    qglBindBuffer(GL_ARRAY_BUFFER, gl_m3d.dyn_vbo);
    if (vbytes > gl_m3d.dyn_vbo_bytes || vbo_offset + vbytes > gl_m3d.dyn_vbo_bytes || new_frame) {
        if (vbytes > gl_m3d.dyn_vbo_bytes) {
            size_t cap = max(vbytes, (size_t)262144u);
            cap = (cap + 65535u) & ~((size_t)65535u);
            gl_m3d.dyn_vbo_bytes = cap;
        } else if (gl_m3d.dyn_vbo_bytes < 262144u) {
            gl_m3d.dyn_vbo_bytes = 262144u;
        }
        qglBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)gl_m3d.dyn_vbo_bytes, NULL, GL_STREAM_DRAW);
        vbo_offset = 0;
    }
    qglBufferSubData(GL_ARRAY_BUFFER, (GLintptr)vbo_offset, (GLsizeiptr)vbytes, verts);
    gl_m3d.dyn_vbo_offset = vbo_offset + vbytes;

    /* Per-frame append buffer for dyn_ebo: orphan once per frame or on wrap/growth. */
    size_t ebo_offset = new_frame ? 0 : ((gl_m3d.dyn_ebo_offset + 3u) & ~((size_t)3u));
    qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_m3d.dyn_ebo);
    if (ibytes > gl_m3d.dyn_ebo_bytes || ebo_offset + ibytes > gl_m3d.dyn_ebo_bytes || new_frame) {
        if (ibytes > gl_m3d.dyn_ebo_bytes) {
            size_t cap = max(ibytes, (size_t)131072u);
            cap = (cap + 32767u) & ~((size_t)32767u);
            gl_m3d.dyn_ebo_bytes = cap;
        } else if (gl_m3d.dyn_ebo_bytes < 131072u) {
            gl_m3d.dyn_ebo_bytes = 131072u;
        }
        qglBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)gl_m3d.dyn_ebo_bytes, NULL, GL_STREAM_DRAW);
        ebo_offset = 0;
    }
    qglBufferSubData(GL_ELEMENT_ARRAY_BUFFER, (GLintptr)ebo_offset, (GLsizeiptr)ibytes, indices);
    gl_m3d.dyn_ebo_offset = ebo_offset + ibytes;

    gl_m3d.last_vbo = 0;
    gl_m3d.last_ebo = 0;
    gl_m3d.last_vbo_offset = 0;

    M3D_DrawBuffers(gl_m3d.dyn_vbo, gl_m3d.dyn_ebo, vbo_offset, ebo_offset,
                    num_indices, model_mat4, texture, lightmap, flags, color);
}

void GL_R_Mesh3D_EndView(void)
{
    if (!gl_m3d.in_view)
        return;
    gl_m3d.in_view = false;

    if (gl_m3d.vao && qglBindVertexArray) {
        qglBindVertexArray(gl_static.array_object);
    } else if (qglDisableVertexAttribArray) {
        for (GLuint i = 0; i < 5; i++)
            qglDisableVertexAttribArray(i);
    }
    if (qglBindBuffer) {
        qglBindBuffer(GL_ARRAY_BUFFER, 0);
        qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    qglDisable(GL_SCISSOR_TEST);
    qglDisable(GL_DEPTH_TEST);
    qglDepthMask(GL_TRUE);
    qglFrontFace(GL_CW);
    qglCullFace(GL_BACK);
    qglDisable(GL_CULL_FACE);
    qglDisable(GL_BLEND);
    qglClearColor(Vector4Unpack(gl_static.clearcolor));

    if (gl_backend && gl_backend->clear_state)
        gl_backend->clear_state();
    else if (qglUseProgram) {
        qglUseProgram(0);
        gls.current_program = 0;
    }

    // Re-sync fnTech2 GL state cache so subsequent 2D/3D passes never use stale bindings
    if (qglActiveTexture)
        qglActiveTexture(GL_TEXTURE0);
    gls.server_tmu = TMU_TEXTURE;
    gls.client_tmu = TMU_TEXTURE;
    gls.currentbuffer[GLB_VBO] = 0;
    gls.currentbuffer[GLB_EBO] = 0;
    gls.currentva = VA_NONE;
    gls.array_bits = 0;
    gls.state_bits = GLS_DEPTHTEST_DISABLE | GLS_CULL_DISABLE;
    memset(gls.texnums, 0, sizeof(gls.texnums));
    gls.texnumcube = 0;
    gls.currentmodelmatrix = NULL;
    gls.currentviewmatrix = NULL;
    gls.u_block_dirty = true;
    draw.scissor = false;

    GL_Setup2D();
}

void GL_Mesh3D_Shutdown(void)
{
    if (gl_m3d.geoms) {
        for (uint32_t i = 1; i < gl_m3d.geom_capacity; i++) {
            if (gl_m3d.geoms[i].in_use) {
                if (gl_m3d.geoms[i].vbo && qglDeleteBuffers)
                    qglDeleteBuffers(1, &gl_m3d.geoms[i].vbo);
                if (gl_m3d.geoms[i].ebo && qglDeleteBuffers)
                    qglDeleteBuffers(1, &gl_m3d.geoms[i].ebo);
            }
        }
        free(gl_m3d.geoms);
    }
    if (gl_m3d.dyn_vbo && qglDeleteBuffers)
        qglDeleteBuffers(1, &gl_m3d.dyn_vbo);
    if (gl_m3d.dyn_ebo && qglDeleteBuffers)
        qglDeleteBuffers(1, &gl_m3d.dyn_ebo);
    if (gl_m3d.vao && qglDeleteVertexArrays)
        qglDeleteVertexArrays(1, &gl_m3d.vao);
    if (gl_m3d.program && qglDeleteProgram)
        qglDeleteProgram(gl_m3d.program);

    memset(&gl_m3d, 0, sizeof(gl_m3d));
}
