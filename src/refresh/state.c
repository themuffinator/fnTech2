/*
Copyright (C) 2003-2006 Andrey Nazarov

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "gl.h"
#include "renderer/render_scale.h"
#include "renderer/taa.h"

glState_t gls;

const glbackend_t *gl_backend;

const mat4_t gl_identity = { [0] = 1, [5] = 1, [10] = 1, [15] = 1 };

static inline GLenum GL_TextureTarget(glTmu_t tmu)
{
    if (tmu == TMU_SHADOW || tmu == TMU_SHADOW_MOMENT || tmu == TMU_SHADOW_CMP) {
        return GL_TEXTURE_2D_ARRAY;
    }
    if (tmu == TMU_GI_GRID || tmu == TMU_VOLUMETRIC_3D) {
        return GL_TEXTURE_3D;
    }
    return GL_TEXTURE_2D;
}

// for uploading
void GL_ForceTexture(glTmu_t tmu, GLuint texnum)
{
    GL_ActiveTexture(tmu);

    if (gls.texnums[tmu] == texnum)
        return;

    qglBindTexture(GL_TextureTarget(tmu), texnum);
    gls.texnums[tmu] = texnum;

    c.texSwitches++;
}

// for drawing
void GL_BindTexture(glTmu_t tmu, GLuint texnum)
{
#if USE_DEBUG
    if (gl_nobind->integer && tmu == TMU_TEXTURE)
        texnum = TEXNUM_DEFAULT;
#endif

    if (gls.texnums[tmu] == texnum)
        return;

    if (qglBindTextureUnit) {
        qglBindTextureUnit(tmu, texnum);
    } else {
        GL_ActiveTexture(tmu);
        qglBindTexture(GL_TextureTarget(tmu), texnum);
    }
    gls.texnums[tmu] = texnum;

    c.texSwitches++;
}

void GL_ForgetTexture(GLuint texnum)
{
    if (!texnum)
        return;

    for (int i = 0; i < MAX_TMUS; i++) {
        if (gls.texnums[i] == texnum)
            gls.texnums[i] = 0;
    }
    if (gls.texnumcube == texnum)
        gls.texnumcube = 0;
}

void GL_ForceCubemap(GLuint texnum)
{
    GL_ActiveTexture(TMU_TEXTURE);

    if (gls.texnumcube == texnum)
        return;

    qglBindTexture(GL_TEXTURE_CUBE_MAP, texnum);
    gls.texnumcube = texnum;

    c.texSwitches++;
}

void GL_BindCubemap(GLuint texnum)
{
    if (!gl_drawsky->integer || (r_fastsky && r_fastsky->integer))
        texnum = TEXNUM_CUBEMAP_BLACK;

    if (gls.texnumcube == texnum)
        return;

    if (qglBindTextureUnit) {
        qglBindTextureUnit(TMU_TEXTURE, texnum);
    } else {
        GL_ActiveTexture(TMU_TEXTURE);
        qglBindTexture(GL_TEXTURE_CUBE_MAP, texnum);
    }
    gls.texnumcube = texnum;

    c.texSwitches++;
}

void GL_DeleteBuffers(GLsizei n, const GLuint *buffers)
{
    int i, j;

    for (i = 0; i < n; i++)
        if (buffers[i])
            break;
    if (i == n)
        return;

    Q_assert(qglDeleteBuffers);
    qglDeleteBuffers(n, buffers);

    // invalidate bindings
    for (i = 0; i < n; i++)
        for (j = 0; j < GLB_COUNT; j++)
            if (gls.currentbuffer[j] == buffers[i])
                gls.currentbuffer[j] = 0;
}

static bool gl_alpha_to_coverage_enabled;

void GL_CommonStateBits(glStateBits_t bits)
{
    glStateBits_t diff = bits ^ gls.state_bits;

    if (diff & GLS_BLEND_MASK) {
        if (bits & GLS_BLEND_MASK) {
            qglEnable(GL_BLEND);
            if (bits & GLS_BLEND_PREMUL)
                qglBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            else if (bits & GLS_BLEND_MOD2X)
                qglBlendFunc(GL_DST_COLOR, GL_SRC_COLOR);
            else if (bits & GLS_BLEND_BLEND)
                qglBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            else if (bits & GLS_BLEND_ADD)
                qglBlendFunc(GL_SRC_ALPHA, GL_ONE);
            else if (bits & GLS_BLEND_MODULATE)
                qglBlendFunc(GL_DST_COLOR, GL_ONE);
        } else {
            qglDisable(GL_BLEND);
        }
    }

    if (diff & GLS_DEPTHMASK_FALSE) {
        if (bits & GLS_DEPTHMASK_FALSE)
            qglDepthMask(GL_FALSE);
        else
            qglDepthMask(GL_TRUE);
    }

    if (diff & GLS_DEPTHTEST_DISABLE) {
        if (bits & GLS_DEPTHTEST_DISABLE)
            qglDisable(GL_DEPTH_TEST);
        else
            qglEnable(GL_DEPTH_TEST);
    }

    if (diff & GLS_CULL_DISABLE) {
        if (bits & GLS_CULL_DISABLE)
            qglDisable(GL_CULL_FACE);
        else
            qglEnable(GL_CULL_FACE);
    }

    const bool want_a2c = r_ext_alpha_to_coverage && r_ext_alpha_to_coverage->integer &&
                          gl_static.postfx_msaa_samples >= 2 && (bits & GLS_ALPHATEST_ENABLE);
    if (want_a2c != gl_alpha_to_coverage_enabled) {
        if (want_a2c)
            qglEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        else
            qglDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        gl_alpha_to_coverage_enabled = want_a2c;
    }
}

void GL_ScrollPos(vec2_t scroll, glStateBits_t bits)
{
    float speed = 1.6f;

    if (bits & (GLS_SCROLL_X | GLS_SCROLL_Y))
        speed = 0.78125f;
    else if (bits & GLS_SCROLL_SLOW)
        speed = 0.5f;

    if (bits & GLS_SCROLL_FLIP)
        speed = -speed;

    speed *= glr.fd.time;

    if (bits & GLS_SCROLL_Y) {
        scroll[0] = 0;
        scroll[1] = speed;
    } else {
        scroll[0] = -speed;
        scroll[1] = 0;
    }
}

void GL_Ortho(GLfloat xmin, GLfloat xmax, GLfloat ymin, GLfloat ymax, GLfloat znear, GLfloat zfar)
{
    GLfloat width, height, depth;
    mat4_t matrix;

    width  = xmax - xmin;
    height = ymax - ymin;
    depth  = zfar - znear;

    matrix[ 0] = 2 / width;
    matrix[ 4] = 0;
    matrix[ 8] = 0;
    matrix[12] = -(xmax + xmin) / width;

    matrix[ 1] = 0;
    matrix[ 5] = 2 / height;
    matrix[ 9] = 0;
    matrix[13] = -(ymax + ymin) / height;

    matrix[ 2] = 0;
    matrix[ 6] = 0;
    matrix[10] = -2 / depth;
    matrix[14] = -(zfar + znear) / depth;

    matrix[ 3] = 0;
    matrix[ 7] = 0;
    matrix[11] = 0;
    matrix[15] = 1;

    gl_backend->load_matrix(GL_PROJECTION, matrix, gl_identity);
}

static void GL_Update2DView(void)
{
    draw.base_scale = 1.0f;
    draw.virtual_width = (float)max(r_config.width, 1);
    draw.virtual_height = (float)max(r_config.height, 1);
}

void GL_Setup2D(void)
{
    const int phys_h = R_PhysicalHeight();
    const int gl_crop_y = phys_h - (r_config.crop_y + r_config.height);
    qglViewport(r_config.crop_x, gl_crop_y, r_config.width, r_config.height);

    GL_Update2DView();

    GL_Ortho(0, draw.virtual_width, draw.virtual_height, 0, -1, 1);
    draw.scale = 1;

    if (R_CropActive()) {
        qglEnable(GL_SCISSOR_TEST);
        qglScissor(r_config.crop_x, gl_crop_y, r_config.width, r_config.height);
        draw.scissor = true;
        draw.scissor_box[0] = r_config.crop_x;
        draw.scissor_box[1] = gl_crop_y;
        draw.scissor_box[2] = r_config.width;
        draw.scissor_box[3] = r_config.height;
    } else if (draw.scissor) {
        qglDisable(GL_SCISSOR_TEST);
        draw.scissor = false;
    }

    if (gl_backend->setup_2d)
        gl_backend->setup_2d();

    GL_UpdateRetro3DUniforms(false);
    gls.volumetric_fog_active = false;
    gl_backend->load_matrix(GL_MODELVIEW, gl_identity, gl_identity);
}

void GL_Frustum(GLfloat fov_x, GLfloat fov_y, GLfloat reflect_x)
{
    mat4_t matrix;

    float znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT), zfar;

    if (glr.fd.rdflags & RDF_NOWORLDMODEL)
        zfar = 2048;
    else
        zfar = gl_static.world.size * 2;

    Matrix_Frustum(fov_x, fov_y, reflect_x, znear, zfar, matrix);
    if (!(glr.fd.rdflags & RDF_NOWORLDMODEL) && reflect_x > 0.0f && !glr.in_reflection_pass) {
        float jx = 0.0f, jy = 0.0f;
        R_TAA_GetActiveJitter(&jx, &jy);
        if (jx != 0.0f || jy != 0.0f) {
            R_TAA_ApplyProjectionJitter(matrix, jx, jy);
        }
    }
    gl_backend->load_matrix(GL_PROJECTION, matrix, gl_identity);
}

static void GL_RotateForViewer(void)
{
    GLfloat *matrix = glr.viewmatrix;

    AnglesToAxis(glr.fd.viewangles, glr.viewaxis);

    Matrix_FromOriginAxis(glr.fd.vieworg, glr.viewaxis, matrix);

    GL_ForceMatrix(glr.entmatrix, matrix);
}

void GL_Setup3D(void)
{
    GLint viewport[4];
    if (glr.framebuffer_bound) {
        if (draw.scissor) {
            qglDisable(GL_SCISSOR_TEST);
            draw.scissor = false;
        }
        viewport[0] = 0;
        viewport[1] = 0;
        viewport[2] = glr.render_width;
        viewport[3] = glr.render_height;
        qglViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    } else {
        const int phys_h = R_PhysicalHeight();
        const int gl_y = phys_h - (r_config.crop_y + glr.fd.y + glr.fd.height);
        viewport[0] = r_config.crop_x + glr.fd.x;
        viewport[1] = gl_y;
        viewport[2] = glr.fd.width;
        viewport[3] = glr.fd.height;
        qglViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        if (R_CropActive()) {
            const int gl_crop_y = phys_h - (r_config.crop_y + r_config.height);
            qglEnable(GL_SCISSOR_TEST);
            qglScissor(r_config.crop_x, gl_crop_y, r_config.width, r_config.height);
            draw.scissor = true;
            draw.scissor_box[0] = r_config.crop_x;
            draw.scissor_box[1] = gl_crop_y;
            draw.scissor_box[2] = r_config.width;
            draw.scissor_box[3] = r_config.height;
        }
    }

    if (gl_backend->setup_3d)
        gl_backend->setup_3d();

    GL_UpdateRetro3DUniforms(!(glr.fd.rdflags & RDF_NOWORLDMODEL));
    GL_Frustum(glr.fd.fov_x, glr.fd.fov_y, 1.0f);

    GL_RotateForViewer();

    // enable depth writes before clearing
    GL_StateBits(GLS_DEFAULT);

    // clear both wanted & active dlight bits
    gls.dlight_bits = GL_Lighting_HasActivePass() ? UINT64_MAX : 0;
    gls.dlight_receiver_key = 0;
    glr.ppl_dlight_bits = 0;
    glr.ppl_dlight_receiver_key = 0;

    GLbitfield clear_bits = GL_DEPTH_BUFFER_BIT | gl_static.stencil_buffer_bit;
    if (glr.fd.rdflags & RDF_NOWORLDMODEL) {
        clear_bits |= GL_COLOR_BUFFER_BIT;
        if (viewport[2] > 0 && viewport[3] > 0) {
            const bool scissor_enabled = draw.scissor;
            if (!scissor_enabled)
                qglEnable(GL_SCISSOR_TEST);
            qglScissor(viewport[0], viewport[1], viewport[2], viewport[3]);
            qglClear(clear_bits);
            if (scissor_enabled) {
                qglScissor(draw.scissor_box[0], draw.scissor_box[1],
                           draw.scissor_box[2], draw.scissor_box[3]);
            } else {
                qglDisable(GL_SCISSOR_TEST);
            }
            return;
        }
    }

    qglClear(clear_bits);
}

void GL_DrawOutlines(GLsizei count, GLenum type, const void *indices)
{
    GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);
    GL_StateBits(GLS_DEPTHMASK_FALSE | GLS_TEXTURE_REPLACE | (gls.state_bits & GLS_MESH_MASK));
    if (gls.currentva)
        GL_ArrayBits(GLA_VERTEX);
    GL_DepthRange(0, 0);

    if (qglPolygonMode) {
        qglPolygonMode(GL_FRONT_AND_BACK, GL_LINE);

        if (type)
            qglDrawElements(GL_TRIANGLES, count, type, indices);
        else
            qglDrawArrays(GL_TRIANGLES, 0, count);

        qglPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    } else if (type) {
        uintptr_t base = (uintptr_t)indices;
        uintptr_t size = 0;

        switch (type) {
        case GL_UNSIGNED_INT:
            size = 4 * 3;
            break;
        case GL_UNSIGNED_SHORT:
            size = 2 * 3;
            break;
        default:
            Q_assert(!"bad type");
        }

        for (int i = 0; i < count / 3; i++, base += size)
            qglDrawElements(GL_LINE_LOOP, 3, type, VBO_OFS(base));
    } else {
        for (int i = 0; i < count / 3; i++)
            qglDrawArrays(GL_LINE_LOOP, i * 3, 3);
    }

    GL_DepthRange(0, 1);
}

void GL_ClearState(void)
{
    qglClearColor(Vector4Unpack(gl_static.clearcolor));
    GL_ClearDepth(1);
    qglClearStencil(0);

    qglEnable(GL_DEPTH_TEST);
    qglDepthFunc(GL_LEQUAL);
    GL_DepthRange(0, 1);
    qglDepthMask(GL_TRUE);
    qglDisable(GL_BLEND);
    qglFrontFace(GL_CW);
    qglCullFace(GL_BACK);
    qglEnable(GL_CULL_FACE);
    qglDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    gl_alpha_to_coverage_enabled = false;

    // unbind buffers
    if (qglBindBuffer) {
        qglBindBuffer(GL_ARRAY_BUFFER, 0);
        qglBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    gl_backend->clear_state();

    qglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | gl_static.stencil_buffer_bit);

    memset(&gls, 0, sizeof(gls));
    memcpy(gls.view_matrix, gl_identity, sizeof(gls.view_matrix));
    memcpy(gls.proj_matrix, gl_identity, sizeof(gls.proj_matrix));
    memcpy(gls.u_block.m_model, gl_identity, sizeof(gls.u_block.m_model));
    memcpy(gls.u_block.m_view_proj, gl_identity, sizeof(gls.u_block.m_view_proj));
    memcpy(gls.u_block.m_mvp, gl_identity, sizeof(gls.u_block.m_mvp));
    GL_ShowErrors(__func__);
}

extern const glbackend_t backend_legacy;
extern const glbackend_t backend_shader;

void GL_InitState(void)
{
    gl_static.use_shaders = gl_shaders->integer > 0;

    if (gl_static.use_shaders) {
        if (!(gl_config.caps & QGL_CAP_SHADER)) {
            Com_WPrintf("GLSL rendering backend not available.\n");
            gl_static.use_shaders = false;
            Cvar_Set("gl_shaders", "0");
        }
    } else {
        if (!(gl_config.caps & QGL_CAP_LEGACY)) {
            Com_WPrintf("Legacy rendering backend not available.\n");
            gl_static.use_shaders = true;
            Cvar_Set("gl_shaders", "1");
        }
    }

    gl_shaders_modified = gl_shaders->modified_count;

    gl_backend = gl_static.use_shaders ? &backend_shader : &backend_legacy;
    gl_backend->init();

    Com_Printf("Using %s rendering backend.\n", gl_backend->name);
}

void GL_ShutdownState(void)
{
    if (gl_backend) {
        gl_backend->shutdown();
        gl_backend = NULL;
    }
}
