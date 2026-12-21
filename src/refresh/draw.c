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
#include "common/aspect.h"

drawStatic_t draw;

// the final process in drawing any pic
static inline void GL_DrawPic(
    vec2_t vertices[4], vec2_t texcoords[4],
    color_t color, int texnum, int flags)
{
    glVertexDesc2D_t *dst_vert;
    glIndex_t *dst_indices;

    if (tess.numverts + 4 > TESS_MAX_VERTICES ||
        tess.numindices + 6 > TESS_MAX_INDICES ||
        (tess.numverts && (tess.texnum[TMU_TEXTURE] != texnum ||
                           (tess.flags & (GLS_BLEND_PREMUL | GLS_BLEND_ADD)))))
        GL_Flush2D();

    tess.texnum[TMU_TEXTURE] = texnum;

    dst_vert = ((glVertexDesc2D_t *) tess.vertices) + tess.numverts;

    for (int i = 0; i < 4; i++, dst_vert++) {
        Vector2Copy(vertices[i], dst_vert->xy);
        Vector2Copy(texcoords[i], dst_vert->st);
        dst_vert->c = color.u32;
    }

    dst_indices = tess.indices + tess.numindices;
    dst_indices[0] = tess.numverts + 0;
    dst_indices[1] = tess.numverts + 2;
    dst_indices[2] = tess.numverts + 3;
    dst_indices[3] = tess.numverts + 0;
    dst_indices[4] = tess.numverts + 1;
    dst_indices[5] = tess.numverts + 2;

    if (flags & IF_TRANSPARENT) {
        if ((flags & IF_PALETTED) && draw.scale == 1)
            tess.flags |= GLS_ALPHATEST_ENABLE;
        else
            tess.flags |= GLS_BLEND_BLEND;
    }

    if (color.a != 255)
        tess.flags |= GLS_BLEND_BLEND;

    tess.numverts += 4;
    tess.numindices += 6;
}

static inline void GL_StretchPic_(
    float x, float y, float w, float h,
    float s1, float t1, float s2, float t2,
    color_t color, int texnum, int flags)
{
    vec2_t vertices[4], texcoords[4];

    Vector2Set(vertices[0], x,     y    );
    Vector2Set(vertices[1], x + w, y    );
    Vector2Set(vertices[2], x + w, y + h);
    Vector2Set(vertices[3], x,     y + h);

    Vector2Set(texcoords[0], s1, t1);
    Vector2Set(texcoords[1], s2, t1);
    Vector2Set(texcoords[2], s2, t2);
    Vector2Set(texcoords[3], s1, t2);

    GL_DrawPic(vertices, texcoords, color, texnum, flags);
}

#define GL_StretchPic(x,y,w,h,s1,t1,s2,t2,color,image) \
    GL_StretchPic_(x,y,w,h,s1,t1,s2,t2,color,(image)->texnum,(image)->flags)

static inline void GL_StretchRotatePic_(
    float x, float y, float w, float h,
    float s1, float t1, float s2, float t2,
    float angle, float pivot_x, float pivot_y,
    color_t color, int texnum, int flags)
{
    vec2_t vertices[4], texcoords[4];

    float hw = w / 2.0f;
    float hh = h / 2.0f;

    Vector2Set(vertices[0], -hw + pivot_x, -hh + pivot_y);
    Vector2Set(vertices[1],  hw + pivot_x, -hh + pivot_y);
    Vector2Set(vertices[2],  hw + pivot_x,  hh + pivot_y);
    Vector2Set(vertices[3], -hw + pivot_x,  hh + pivot_y);

    Vector2Set(texcoords[0], s1, t1);
    Vector2Set(texcoords[1], s2, t1);
    Vector2Set(texcoords[2], s2, t2);
    Vector2Set(texcoords[3], s1, t2);

    float s = sinf(angle);
    float c = cosf(angle);

    for (int i = 0; i < 4; i++) {
        float vert_x = vertices[i][0];
        float vert_y = vertices[i][1];
        
        vertices[i][0] = (vert_x * c - vert_y * s) + x;
        vertices[i][1] = (vert_x * s + vert_y * c) + y;
    }

    GL_DrawPic(vertices, texcoords, color, texnum, flags);
}

#define GL_StretchRotatePic(x,y,w,h,s1,t1,s2,t2,angle,px,py,color,image) \
    GL_StretchRotatePic_(x,y,w,h,s1,t1,s2,t2,angle,px,py,color,(image)->texnum,(image)->flags)

static void GL_DrawVignette(float frac, color_t outer, color_t inner)
{
    static const byte indices[24] = {
        0, 5, 4, 0, 1, 5, 1, 6, 5, 1, 2, 6, 6, 2, 3, 6, 3, 7, 0, 7, 3, 0, 4, 7
    };
    vec_t *dst_vert;
    glIndex_t *dst_indices;

    if (tess.numverts + 8 > TESS_MAX_VERTICES ||
        tess.numindices + 24 > TESS_MAX_INDICES ||
        (tess.numverts && (tess.texnum[TMU_TEXTURE] != TEXNUM_WHITE ||
                           tess.flags != (GLS_BLEND_BLEND | GLS_SHADE_SMOOTH))))
        GL_Flush2D();

    tess.texnum[TMU_TEXTURE] = TEXNUM_WHITE;

    int x = glr.fd.x, y = glr.fd.y;
    int w = glr.fd.width, h = glr.fd.height;
    int distance = min(w, h) * frac;

    // outer vertices
    dst_vert = tess.vertices + tess.numverts * 5;
    Vector4Set(dst_vert,      x,     y,     0, 0);
    Vector4Set(dst_vert +  5, x + w, y,     0, 0);
    Vector4Set(dst_vert + 10, x + w, y + h, 0, 0);
    Vector4Set(dst_vert + 15, x,     y + h, 0, 0);

    WN32(dst_vert +  4, outer.u32);
    WN32(dst_vert +  9, outer.u32);
    WN32(dst_vert + 14, outer.u32);
    WN32(dst_vert + 19, outer.u32);

    // inner vertices
    x += distance;
    y += distance;
    w -= distance * 2;
    h -= distance * 2;

    dst_vert += 20;
    Vector4Set(dst_vert,      x,     y,     0, 0);
    Vector4Set(dst_vert +  5, x + w, y,     0, 0);
    Vector4Set(dst_vert + 10, x + w, y + h, 0, 0);
    Vector4Set(dst_vert + 15, x,     y + h, 0, 0);

    WN32(dst_vert +  4, inner.u32);
    WN32(dst_vert +  9, inner.u32);
    WN32(dst_vert + 14, inner.u32);
    WN32(dst_vert + 19, inner.u32);

    /*
    0             1
        4     5

        7     6
    3             2
    */

    dst_indices = tess.indices + tess.numindices;
    for (int i = 0; i < 24; i++)
        dst_indices[i] = tess.numverts + indices[i];

    tess.flags |= GLS_BLEND_BLEND | GLS_SHADE_SMOOTH;

    tess.numverts += 8;
    tess.numindices += 24;
}

void GL_Blend(void)
{
    if (glr.fd.screen_blend[3]) {
        color_t color;

        color.r = glr.fd.screen_blend[0] * 255;
        color.g = glr.fd.screen_blend[1] * 255;
        color.b = glr.fd.screen_blend[2] * 255;
        color.a = glr.fd.screen_blend[3] * 255;

        GL_StretchPic_(glr.fd.x, glr.fd.y, glr.fd.width, glr.fd.height, 0, 0, 1, 1,
                       color, TEXNUM_WHITE, 0);
    }

    if (glr.fd.damage_blend[3]) {
        color_t outer, inner;

        outer.r = glr.fd.damage_blend[0] * 255;
        outer.g = glr.fd.damage_blend[1] * 255;
        outer.b = glr.fd.damage_blend[2] * 255;
        outer.a = glr.fd.damage_blend[3] * 255;

        inner = COLOR_SETA_U8(outer, 0);

        if (gl_damageblend_frac->value > 0)
            GL_DrawVignette(Cvar_ClampValue(gl_damageblend_frac, 0, 0.5f), outer, inner);
        else
            GL_StretchPic_(glr.fd.x, glr.fd.y, glr.fd.width, glr.fd.height, 0, 0, 1, 1,
                           outer, TEXNUM_WHITE, 0);
    }
}

static bool gl_ui_scissor_active;
static clipRect_t gl_ui_scissor_rect;

void GL_R_SetClipRect(const clipRect_t *clip)
{
    clipRect_t rc;
    float scale;

    if (!clip && !draw.scissor && !gl_ui_scissor_active)
        return;

    GL_Flush2D();

    if (!clip) {
clear:
        if (R_CropActive()) {
            const int phys_h = R_PhysicalHeight();
            const int gl_crop_y = phys_h - (r_config.crop_y + r_config.height);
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
        gl_ui_scissor_active = false;
        return;
    }

    scale = 1 / draw.scale;

    rc.left = clip->left * scale;
    rc.top = clip->top * scale;
    rc.right = clip->right * scale;
    rc.bottom = clip->bottom * scale;

    if (rc.left < 0)
        rc.left = 0;
    if (rc.top < 0)
        rc.top = 0;
    if (rc.right > r_config.width)
        rc.right = r_config.width;
    if (rc.bottom > r_config.height)
        rc.bottom = r_config.height;
    if (rc.right < rc.left)
        goto clear;
    if (rc.bottom < rc.top)
        goto clear;

    const int phys_h = R_PhysicalHeight();
    const GLint sx = r_config.crop_x + rc.left;
    const GLint sy = phys_h - (r_config.crop_y + rc.bottom);
    const GLint sw = rc.right - rc.left;
    const GLint sh = rc.bottom - rc.top;
    qglEnable(GL_SCISSOR_TEST);
    qglScissor(sx, sy, sw, sh);
    draw.scissor = true;
    draw.scissor_box[0] = sx;
    draw.scissor_box[1] = sy;
    draw.scissor_box[2] = sw;
    draw.scissor_box[3] = sh;
    gl_ui_scissor_active = false;
}

float GL_R_ClampScale(cvar_t *var)
{
    if (!var)
        return 1.0f;

    int dpi_scale = (vid && vid->get_dpi_scale) ? vid->get_dpi_scale() : 1;
    float requested = 0.0f;

    if (var->value)
        requested = Cvar_ClampValue(var, 1.0f, 10.0f);

    return Aspect_ClampScale(r_config.width, r_config.height, dpi_scale, requested);
}

void GL_R_SetScale(float scale)
{
    if (draw.scale == scale)
        return;

    GL_Flush2D();

    GL_Ortho(0, r_config.width * scale,
             r_config.height * scale, 0, -1, 1);

    draw.scale = scale;
}

void GL_R_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    const image_t *image = IMG_ForHandle(pic);

    GL_StretchPic(x, y, w, h, image->sl, image->tl, image->sh, image->th,
                  color, image);
}

void GL_R_DrawStretchSubPic(int x, int y, int w, int h,
                            float s1, float t1, float s2, float t2,
                            color_t color, qhandle_t pic)
{
    const image_t *image = IMG_ForHandle(pic);
    float ds = image->sh - image->sl;
    float dt = image->th - image->tl;

    GL_StretchPic(x, y, w, h,
                  image->sl + (s1 * ds), image->tl + (t1 * dt),
                  image->sl + (s2 * ds), image->tl + (t2 * dt),
                  color, image);
}

void GL_R_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle, int pivot_x, int pivot_y, qhandle_t pic)
{
    image_t *image = IMG_ForHandle(pic);

    GL_StretchRotatePic(x, y, w, h, image->sl, image->tl, image->sh, image->th,
                        angle, pivot_x, pivot_y, color, image);
}

void GL_R_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    const image_t *image = IMG_ForHandle(pic);

    if (w <= 0 || h <= 0)
        return;

    float aspect = image->aspect;
    if (aspect <= 0.0f) {
        if (image->width > 0 && image->height > 0)
            aspect = (float)image->width / (float)image->height;
        else
            aspect = 1.0f;
    }

    float scale_w = (float)w;
    float scale_h = (float)h * aspect;
    float scale = max(scale_w, scale_h);

    float s = (1.0f - scale_w / scale) * 0.5f;
    float t = (1.0f - scale_h / scale) * 0.5f;

    float s1 = image->sl + (image->sh - image->sl) * s;
    float s2 = image->sl + (image->sh - image->sl) * (1.0f - s);
    float t1 = image->tl + (image->th - image->tl) * t;
    float t2 = image->tl + (image->th - image->tl) * (1.0f - t);

    GL_StretchPic(x, y, w, h, s1, t1, s2, t2, color, image);
}

void GL_R_DrawPic(int x, int y, color_t color, qhandle_t pic)
{
    const image_t *image = IMG_ForHandle(pic);

    GL_StretchPic(x, y, image->width, image->height,
                  image->sl, image->tl, image->sh, image->th, color, image);
}

void GL_R_DrawStretchRaw(int x, int y, int w, int h)
{
    GL_StretchPic_(x, y, w, h, 0, 0, 1, 1, COLOR_WHITE, TEXNUM_RAW, 0);
}

void GL_R_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic)
{
    if (!pic || pic_w <= 0 || pic_h <= 0)
        return;

    GL_ForceTexture(TMU_TEXTURE, TEXNUM_RAW);
    if (gl_static.raw_pic_width == pic_w && gl_static.raw_pic_height == pic_h) {
        qglTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, pic_w, pic_h, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    } else {
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, pic_w, pic_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pic);
        gl_static.raw_pic_width = pic_w;
        gl_static.raw_pic_height = pic_h;
    }
    c.texUploads++;
    c.textureUploadBytes += (uint64_t)pic_w * (uint64_t)pic_h * 4ULL;
}

bool GL_R_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic)
{
    if (!handle || !pic)
        return false;

    image_t *image = IMG_ForHandle(handle);
    if (!image || !image->texnum || (image->flags & IF_SCRAP))
        return false;

    if (image->upload_width != width || image->upload_height != height)
        return false;

    GL_ForceTexture(TMU_TEXTURE, image->texnum);
    qglTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    c.texUploads++;
    c.textureUploadBytes += (uint64_t)width * (uint64_t)height * 4ULL;
    return true;
}

bool GL_R_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width, int height, const byte *pic)
{
    if (!handle || !pic || x < 0 || y < 0 || width <= 0 || height <= 0)
        return false;

    image_t *image = IMG_ForHandle(handle);
    if (!image || !image->texnum || (image->flags & IF_SCRAP))
        return false;

    if (x + width > image->upload_width || y + height > image->upload_height)
        return false;

    GL_ForceTexture(TMU_TEXTURE, image->texnum);
    qglTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pic);
    c.texUploads++;
    c.textureUploadBytes += (uint64_t)width * (uint64_t)height * 4ULL;
    return true;
}

typedef struct {
    bool in_use;
    r_ui_vertex_t *verts;
    uint32_t num_verts;
    uint32_t *indices;
    uint32_t num_indices;
} gl_ui_geom_slot_t;

static gl_ui_geom_slot_t *gl_ui_geoms;
static uint32_t gl_ui_geom_capacity;

static int gl_ui_layer_sp;
static bool gl_ui_scissor_offscreen;

static void GL_UI_SetTargetViewport(bool offscreen)
{
    if (offscreen) {
        qglViewport(0, 0, max(r_config.width, 1), max(r_config.height, 1));
    } else {
        const int phys_h = R_PhysicalHeight();
        const int gl_crop_y = phys_h - (r_config.crop_y + r_config.height);
        qglViewport(r_config.crop_x, gl_crop_y, max(r_config.width, 1), max(r_config.height, 1));
    }
}

static void GL_UI_ApplyPhysicalScissorForTarget(const clipRect_t *scissor_px, bool offscreen)
{
    const int target_h = offscreen ? max(r_config.height, 1) : R_PhysicalHeight();
    const int crop_x = offscreen ? 0 : r_config.crop_x;
    const int crop_y = offscreen ? 0 : r_config.crop_y;

    if (!scissor_px) {
        if (!offscreen && R_CropActive()) {
            const int gl_crop_y = target_h - (crop_y + r_config.height);
            if (gl_ui_scissor_active || !draw.scissor || gl_ui_scissor_offscreen) {
                GL_Flush2D();
                qglEnable(GL_SCISSOR_TEST);
                qglScissor(crop_x, gl_crop_y, r_config.width, r_config.height);
                draw.scissor = true;
                draw.scissor_box[0] = crop_x;
                draw.scissor_box[1] = gl_crop_y;
                draw.scissor_box[2] = r_config.width;
                draw.scissor_box[3] = r_config.height;
                gl_ui_scissor_active = false;
                gl_ui_scissor_offscreen = false;
            }
        } else if (draw.scissor || gl_ui_scissor_active) {
            GL_Flush2D();
            qglDisable(GL_SCISSOR_TEST);
            draw.scissor = false;
            gl_ui_scissor_active = false;
            gl_ui_scissor_offscreen = offscreen;
        }
        return;
    }

    clipRect_t rc;
    rc.left = max(0, scissor_px->left);
    rc.top = max(0, scissor_px->top);
    rc.right = min(r_config.width, scissor_px->right);
    rc.bottom = min(r_config.height, scissor_px->bottom);

    if (gl_ui_scissor_active && draw.scissor &&
        gl_ui_scissor_offscreen == offscreen &&
        rc.left == gl_ui_scissor_rect.left &&
        rc.top == gl_ui_scissor_rect.top &&
        rc.right == gl_ui_scissor_rect.right &&
        rc.bottom == gl_ui_scissor_rect.bottom) {
        return;
    }

    GL_Flush2D();
    int w = max(0, rc.right - rc.left);
    int h = max(0, rc.bottom - rc.top);
    int y_gl = max(0, target_h - (crop_y + rc.bottom));
    qglEnable(GL_SCISSOR_TEST);
    qglScissor(crop_x + rc.left, y_gl, w, h);
    draw.scissor = true;
    draw.scissor_box[0] = crop_x + rc.left;
    draw.scissor_box[1] = y_gl;
    draw.scissor_box[2] = w;
    draw.scissor_box[3] = h;
    gl_ui_scissor_active = true;
    gl_ui_scissor_offscreen = offscreen;
    gl_ui_scissor_rect = rc;
}

static void GL_UI_ApplyPhysicalScissor(const clipRect_t *scissor_px)
{
    GL_UI_ApplyPhysicalScissorForTarget(scissor_px, gl_ui_layer_sp > 0);
}

static inline glStateBits_t GL_UI_BlendBits(r_ui_blend_t blend)
{
    switch (blend) {
    case R_UI_BLEND_PREMUL: return GLS_BLEND_PREMUL;
    case R_UI_BLEND_ADD:    return GLS_BLEND_ADD;
    default:                return GLS_BLEND_BLEND;
    }
}

static inline void GL_UI_TransformPoint(float x, float y, float tx, float ty,
                                        const float *m, float *ox, float *oy)
{
    float lx = x + tx;
    float ly = y + ty;
    if (!m) {
        *ox = lx;
        *oy = ly;
        return;
    }
    /* Column-major 4x4 matrix (matching Rml::Matrix4f default). */
    float px = m[0] * lx + m[4] * ly + m[12];
    float py = m[1] * lx + m[5] * ly + m[13];
    float pw = m[3] * lx + m[7] * ly + m[15];
    if (pw != 0.0f && pw != 1.0f) {
        float inv_w = 1.0f / pw;
        px *= inv_w;
        py *= inv_w;
    }
    *ox = px;
    *oy = py;
}

static uint32_t *gl_ui_free_slots;
static uint32_t  gl_ui_free_count;
static uint32_t  gl_ui_free_cap;
static uint32_t  gl_ui_next_fresh = 1;

r_ui_geom_t GL_R_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                    const uint32_t *indices, uint32_t num_indices)
{
    r_ui_geom_t out = { 0 };
    if (!verts || !indices || !num_verts || !num_indices || (num_indices % 3) != 0)
        return out;

    uint32_t slot_idx = 0;
    if (gl_ui_free_count > 0) {
        slot_idx = gl_ui_free_slots[--gl_ui_free_count];
    } else {
        if (gl_ui_next_fresh >= gl_ui_geom_capacity) {
            uint32_t new_cap = gl_ui_geom_capacity ? gl_ui_geom_capacity * 2 : 256;
            gl_ui_geom_slot_t *grown = realloc(gl_ui_geoms, new_cap * sizeof(*grown));
            if (!grown)
                return out;
            memset(grown + gl_ui_geom_capacity, 0,
                   (new_cap - gl_ui_geom_capacity) * sizeof(*grown));
            gl_ui_geoms = grown;
            gl_ui_geom_capacity = new_cap;
        }
        slot_idx = gl_ui_next_fresh++;
    }

    r_ui_vertex_t *vcopy = malloc((size_t)num_verts * sizeof(*vcopy));
    uint32_t *icopy = malloc((size_t)num_indices * sizeof(*icopy));
    if (!vcopy || !icopy) {
        free(vcopy);
        free(icopy);
        if (gl_ui_free_count < gl_ui_free_cap)
            gl_ui_free_slots[gl_ui_free_count++] = slot_idx;
        return out;
    }
    memcpy(vcopy, verts, (size_t)num_verts * sizeof(*vcopy));
    memcpy(icopy, indices, (size_t)num_indices * sizeof(*icopy));

    gl_ui_geoms[slot_idx].in_use = true;
    gl_ui_geoms[slot_idx].verts = vcopy;
    gl_ui_geoms[slot_idx].num_verts = num_verts;
    gl_ui_geoms[slot_idx].indices = icopy;
    gl_ui_geoms[slot_idx].num_indices = num_indices;
    out.handle = slot_idx;
    return out;
}

void GL_R_UI_ReleaseGeometry(r_ui_geom_t geom)
{
    if (!geom.handle || geom.handle >= gl_ui_geom_capacity)
        return;
    gl_ui_geom_slot_t *slot = &gl_ui_geoms[geom.handle];
    if (!slot->in_use)
        return;
    free(slot->verts);
    free(slot->indices);
    memset(slot, 0, sizeof(*slot));
    if (gl_ui_free_count >= gl_ui_free_cap) {
        uint32_t new_cap = gl_ui_free_cap ? gl_ui_free_cap * 2 : 256;
        uint32_t *grown = realloc(gl_ui_free_slots, new_cap * sizeof(*grown));
        if (grown) {
            gl_ui_free_slots = grown;
            gl_ui_free_cap = new_cap;
        }
    }
    if (gl_ui_free_count < gl_ui_free_cap)
        gl_ui_free_slots[gl_ui_free_count++] = geom.handle;
}

typedef struct {
    bool tried;
    bool ready;
    GLuint prog;
    GLuint vao;
    GLint u_rect;
    GLint u_params;
    GLint u_fill;
    GLint u_border;
    GLint u_glow;
} gl_ui_sdf_state_t;

typedef struct {
    GLuint fbo;
    GLuint tex;
    int width;
    int height;
    bool active;
} gl_ui_layer_slot_t;

static gl_ui_sdf_state_t gl_ui_sdf;
static gl_ui_layer_slot_t gl_ui_layers[R_UI_MAX_OFFSCREEN_LAYERS];
static uint32_t gl_ui_layer_stack[R_UI_MAX_OFFSCREEN_LAYERS];
static int gl_ui_layer_sp;
static GLint gl_ui_layer_base_fbo;

static void GL_UI_ShutdownSdfAndLayers(void)
{
    if (gl_ui_sdf.prog && qglDeleteProgram) {
        qglDeleteProgram(gl_ui_sdf.prog);
    }
    if (gl_ui_sdf.vao && qglDeleteVertexArrays) {
        qglDeleteVertexArrays(1, &gl_ui_sdf.vao);
    }
    memset(&gl_ui_sdf, 0, sizeof(gl_ui_sdf));

    for (uint32_t i = 0; i < R_UI_MAX_OFFSCREEN_LAYERS; ++i) {
        if (gl_ui_layers[i].fbo && qglDeleteFramebuffers) {
            qglDeleteFramebuffers(1, &gl_ui_layers[i].fbo);
        }
        if (gl_ui_layers[i].tex && qglDeleteTextures) {
            GL_ForgetTexture(gl_ui_layers[i].tex);
            qglDeleteTextures(1, &gl_ui_layers[i].tex);
        }
        memset(&gl_ui_layers[i], 0, sizeof(gl_ui_layers[i]));
    }
    gl_ui_layer_sp = 0;
    gl_ui_layer_base_fbo = 0;
}

static GLuint GL_UI_CompileSdfShader(GLenum type, const char *src)
{
    GLuint sh = qglCreateShader(type);
    if (!sh)
        return 0;
    qglShaderSource(sh, 1, &src, NULL);
    qglCompileShader(sh);
    GLint ok = 0;
    qglGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        qglDeleteShader(sh);
        return 0;
    }
    return sh;
}

static bool GL_UI_EnsureSdfProgram(void)
{
    if (gl_ui_sdf.ready)
        return true;
    if (gl_ui_sdf.tried)
        return false;
    gl_ui_sdf.tried = true;

    if (!gl_static.use_shaders || !qglCreateShader || !qglShaderSource ||
        !qglCompileShader || !qglGetShaderiv || !qglCreateProgram ||
        !qglAttachShader || !qglLinkProgram || !qglGetProgramiv ||
        !qglDeleteShader || !qglDeleteProgram || !qglUseProgram ||
        !qglGetUniformLocation || !qglUniform4f || !qglDrawArrays) {
        return false;
    }

    const bool is_es = gl_config.ver_es >= QGL_VER(3, 0);
    if (!is_es && gl_config.ver_gl < QGL_VER(3, 3)) {
        return false;
    }

    const char *vsrc = is_es
        ? "#version 300 es\n"
          "precision highp float;\n"
          "uniform vec4 u_rect;\n"
          "uniform vec4 u_params;\n"
          "uniform vec4 u_glow;\n"
          "out vec2 v_local;\n"
          "void main() {\n"
          "    vec2 uv = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));\n"
          "    float pad = (u_glow.a > 0.001) ? 6.0 : 1.5;\n"
          "    vec2 pos = u_rect.xy - vec2(pad) + uv * (u_rect.zw + vec2(pad * 2.0));\n"
          "    vec2 inv_vp = vec2(1.0) / max(u_params.xy, vec2(1.0));\n"
          "    vec2 ndc = vec2(pos.x * inv_vp.x * 2.0 - 1.0, 1.0 - pos.y * inv_vp.y * 2.0);\n"
          "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
          "    v_local = pos - (u_rect.xy + u_rect.zw * 0.5);\n"
          "}\n"
        : "#version 330 core\n"
          "uniform vec4 u_rect;\n"
          "uniform vec4 u_params;\n"
          "uniform vec4 u_glow;\n"
          "out vec2 v_local;\n"
          "void main() {\n"
          "    vec2 uv = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));\n"
          "    float pad = (u_glow.a > 0.001) ? 6.0 : 1.5;\n"
          "    vec2 pos = u_rect.xy - vec2(pad) + uv * (u_rect.zw + vec2(pad * 2.0));\n"
          "    vec2 inv_vp = vec2(1.0) / max(u_params.xy, vec2(1.0));\n"
          "    vec2 ndc = vec2(pos.x * inv_vp.x * 2.0 - 1.0, 1.0 - pos.y * inv_vp.y * 2.0);\n"
          "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
          "    v_local = pos - (u_rect.xy + u_rect.zw * 0.5);\n"
          "}\n";

    const char *fsrc = is_es
        ? "#version 300 es\n"
          "precision highp float;\n"
          "uniform vec4 u_rect;\n"
          "uniform vec4 u_params;\n"
          "uniform vec4 u_fill;\n"
          "uniform vec4 u_border;\n"
          "uniform vec4 u_glow;\n"
          "in vec2 v_local;\n"
          "out vec4 o_color;\n"
          "float sdRoundedBox(vec2 p, vec2 b, float r) {\n"
          "    float rr = clamp(r, 0.0, min(b.x, b.y));\n"
          "    vec2 q = abs(p) - b + vec2(rr);\n"
          "    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rr;\n"
          "}\n"
          "void main() {\n"
          "    vec2 half_sz = u_rect.zw * 0.5;\n"
          "    float d = sdRoundedBox(v_local, half_sz, u_params.z);\n"
          "    float aa = max(fwidth(d), 0.75);\n"
          "    float outer_cov = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d);\n"
          "    vec4 fill_pm = vec4(u_fill.rgb * u_fill.a, u_fill.a);\n"
          "    vec4 col = fill_pm;\n"
          "    float bw = max(u_params.w, 0.0);\n"
          "    if (bw > 0.001 && u_border.a > 0.001) {\n"
          "        float inner_cov = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d + bw);\n"
          "        float border_mask = clamp(1.0 - inner_cov, 0.0, 1.0);\n"
          "        vec4 b_pm = vec4(u_border.rgb * u_border.a, u_border.a) * border_mask;\n"
          "        col = b_pm + fill_pm * (1.0 - b_pm.a);\n"
          "    }\n"
          "    col *= outer_cov;\n"
          "    if (u_glow.a > 0.001 && d > 0.0) {\n"
          "        float g_cov = exp(-d * 0.55) * (1.0 - outer_cov);\n"
          "        vec4 g_pm = vec4(u_glow.rgb * u_glow.a, u_glow.a) * g_cov;\n"
          "        col += g_pm * (1.0 - col.a);\n"
          "    }\n"
          "    if (col.a <= 0.001) discard;\n"
          "    o_color = col;\n"
          "}\n"
        : "#version 330 core\n"
          "uniform vec4 u_rect;\n"
          "uniform vec4 u_params;\n"
          "uniform vec4 u_fill;\n"
          "uniform vec4 u_border;\n"
          "uniform vec4 u_glow;\n"
          "in vec2 v_local;\n"
          "out vec4 o_color;\n"
          "float sdRoundedBox(vec2 p, vec2 b, float r) {\n"
          "    float rr = clamp(r, 0.0, min(b.x, b.y));\n"
          "    vec2 q = abs(p) - b + vec2(rr);\n"
          "    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rr;\n"
          "}\n"
          "void main() {\n"
          "    vec2 half_sz = u_rect.zw * 0.5;\n"
          "    float d = sdRoundedBox(v_local, half_sz, u_params.z);\n"
          "    float aa = max(fwidth(d), 0.75);\n"
          "    float outer_cov = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d);\n"
          "    vec4 fill_pm = vec4(u_fill.rgb * u_fill.a, u_fill.a);\n"
          "    vec4 col = fill_pm;\n"
          "    float bw = max(u_params.w, 0.0);\n"
          "    if (bw > 0.001 && u_border.a > 0.001) {\n"
          "        float inner_cov = 1.0 - smoothstep(-aa * 0.5, aa * 0.5, d + bw);\n"
          "        float border_mask = clamp(1.0 - inner_cov, 0.0, 1.0);\n"
          "        vec4 b_pm = vec4(u_border.rgb * u_border.a, u_border.a) * border_mask;\n"
          "        col = b_pm + fill_pm * (1.0 - b_pm.a);\n"
          "    }\n"
          "    col *= outer_cov;\n"
          "    if (u_glow.a > 0.001 && d > 0.0) {\n"
          "        float g_cov = exp(-d * 0.55) * (1.0 - outer_cov);\n"
          "        vec4 g_pm = vec4(u_glow.rgb * u_glow.a, u_glow.a) * g_cov;\n"
          "        col += g_pm * (1.0 - col.a);\n"
          "    }\n"
          "    if (col.a <= 0.001) discard;\n"
          "    o_color = col;\n"
          "}\n";

    GLuint vs = GL_UI_CompileSdfShader(GL_VERTEX_SHADER, vsrc);
    GLuint fs = GL_UI_CompileSdfShader(GL_FRAGMENT_SHADER, fsrc);
    if (!vs || !fs) {
        if (vs) qglDeleteShader(vs);
        if (fs) qglDeleteShader(fs);
        return false;
    }

    GLuint prog = qglCreateProgram();
    qglAttachShader(prog, vs);
    qglAttachShader(prog, fs);
    qglLinkProgram(prog);
    qglDeleteShader(vs);
    qglDeleteShader(fs);

    GLint linked = 0;
    qglGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        qglDeleteProgram(prog);
        return false;
    }

    if (qglGenVertexArrays) {
        qglGenVertexArrays(1, &gl_ui_sdf.vao);
    }

    gl_ui_sdf.prog = prog;
    gl_ui_sdf.u_rect = qglGetUniformLocation(prog, "u_rect");
    gl_ui_sdf.u_params = qglGetUniformLocation(prog, "u_params");
    gl_ui_sdf.u_fill = qglGetUniformLocation(prog, "u_fill");
    gl_ui_sdf.u_border = qglGetUniformLocation(prog, "u_border");
    gl_ui_sdf.u_glow = qglGetUniformLocation(prog, "u_glow");
    gl_ui_sdf.ready = true;
    return true;
}

void GL_UI_ShutdownGeometry(void)
{
    GL_UI_ShutdownSdfAndLayers();
    if (gl_ui_geoms) {
        for (uint32_t i = 1; i < gl_ui_geom_capacity; i++) {
            if (gl_ui_geoms[i].in_use) {
                free(gl_ui_geoms[i].verts);
                free(gl_ui_geoms[i].indices);
            }
        }
        free(gl_ui_geoms);
        gl_ui_geoms = NULL;
        gl_ui_geom_capacity = 0;
    }
    free(gl_ui_free_slots);
    gl_ui_free_slots = NULL;
    gl_ui_free_count = 0;
    gl_ui_free_cap = 0;
    gl_ui_next_fresh = 1;
    gl_ui_scissor_active = false;
}

void GL_R_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                          const uint32_t *indices, uint32_t num_indices,
                          float tx, float ty, const float *transform_4x4,
                          qhandle_t texture, r_ui_blend_t blend,
                          const clipRect_t *scissor_px)
{
    if (!verts || !indices || !num_verts || !num_indices || (num_indices % 3) != 0)
        return;

    if (scissor_px && (scissor_px->right <= scissor_px->left ||
                       scissor_px->bottom <= scissor_px->top))
        return;

    GL_R_SetScale(1.0f);
    GL_UI_ApplyPhysicalScissor(scissor_px);

    int texnum = TEXNUM_WHITE;
    float sl = 0.0f, tl = 0.0f, ds = 1.0f, dt = 1.0f;
    if (texture) {
        const image_t *img = IMG_ForHandle(texture);
        if (img && img->texnum) {
            texnum = img->texnum;
            sl = img->sl;
            tl = img->tl;
            ds = img->sh - img->sl;
            dt = img->th - img->tl;
        }
    }

    glStateBits_t blend_bits = GL_UI_BlendBits(blend);

    if (num_verts <= TESS_MAX_VERTICES && num_indices <= TESS_MAX_INDICES) {
        if (tess.numverts &&
            (tess.texnum[TMU_TEXTURE] != texnum ||
             (tess.flags & GLS_BLEND_MASK) != blend_bits ||
             (uint32_t)tess.numverts + num_verts > TESS_MAX_VERTICES ||
             (uint32_t)tess.numindices + num_indices > TESS_MAX_INDICES)) {
            GL_Flush2D();
        }

        tess.texnum[TMU_TEXTURE] = texnum;
        tess.flags = (tess.flags & ~GLS_BLEND_MASK) | blend_bits;

        int base_vert = tess.numverts;
        glVertexDesc2D_t *dst_v = ((glVertexDesc2D_t *)tess.vertices) + base_vert;
        for (uint32_t i = 0; i < num_verts; i++, dst_v++) {
            GL_UI_TransformPoint(verts[i].pos[0], verts[i].pos[1], tx, ty,
                                 transform_4x4, &dst_v->xy[0], &dst_v->xy[1]);
            dst_v->st[0] = sl + verts[i].uv[0] * ds;
            dst_v->st[1] = tl + verts[i].uv[1] * dt;
            dst_v->c = verts[i].rgba;
        }

        glIndex_t *dst_i = tess.indices + tess.numindices;
        for (uint32_t i = 0; i < num_indices; i++) {
            uint32_t idx = indices[i] < num_verts ? indices[i] : 0;
            dst_i[i] = (glIndex_t)(base_vert + idx);
        }

        tess.numverts += (int)num_verts;
        tess.numindices += (int)num_indices;
        return;
    }

    /* Fallback triangle chunking for oversized meshes (> TESS_MAX_VERTICES). */
    for (uint32_t i = 0; i + 2 < num_indices; i += 3) {
        if (tess.numverts &&
            (tess.texnum[TMU_TEXTURE] != texnum ||
             (tess.flags & GLS_BLEND_MASK) != blend_bits ||
             tess.numverts + 3 > TESS_MAX_VERTICES ||
             tess.numindices + 3 > TESS_MAX_INDICES)) {
            GL_Flush2D();
        }
        tess.texnum[TMU_TEXTURE] = texnum;
        tess.flags = (tess.flags & ~GLS_BLEND_MASK) | blend_bits;
        int base_vert = tess.numverts;
        glVertexDesc2D_t *dst_v = ((glVertexDesc2D_t *)tess.vertices) + base_vert;
        for (uint32_t k = 0; k < 3; k++, dst_v++) {
            uint32_t vi = indices[i + k] < num_verts ? indices[i + k] : 0;
            GL_UI_TransformPoint(verts[vi].pos[0], verts[vi].pos[1], tx, ty,
                                 transform_4x4, &dst_v->xy[0], &dst_v->xy[1]);
            dst_v->st[0] = sl + verts[vi].uv[0] * ds;
            dst_v->st[1] = tl + verts[vi].uv[1] * dt;
            dst_v->c = verts[vi].rgba;
            tess.indices[tess.numindices + k] = (glIndex_t)(base_vert + k);
        }
        tess.numverts += 3;
        tess.numindices += 3;
    }
}

void GL_R_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                            const float *transform_4x4, qhandle_t texture,
                            r_ui_blend_t blend, const clipRect_t *scissor_px)
{
    if (!geom.handle || geom.handle >= gl_ui_geom_capacity)
        return;
    const gl_ui_geom_slot_t *slot = &gl_ui_geoms[geom.handle];
    if (!slot->in_use)
        return;
    GL_R_UI_DrawGeometry(slot->verts, slot->num_verts,
                         slot->indices, slot->num_indices,
                         tx, ty, transform_4x4, texture, blend, scissor_px);
}

void GL_R_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel,
                                const clipRect_t *scissor_px)
{
    if (!panel || panel->w <= 0.5f || panel->h <= 0.5f)
        return;
    if (scissor_px && (scissor_px->right <= scissor_px->left ||
                       scissor_px->bottom <= scissor_px->top))
        return;

    GL_R_SetScale(1.0f);
    GL_UI_ApplyPhysicalScissor(scissor_px);

    if (!GL_UI_EnsureSdfProgram()) {
        color_t fill_col = COLOR_U32(panel->fill_rgba);
        GL_StretchPic_(panel->x, panel->y, panel->w, panel->h,
                       0.0f, 0.0f, 1.0f, 1.0f, fill_col, TEXNUM_WHITE,
                       (fill_col.a < 255) ? IF_TRANSPARENT : 0);
        return;
    }

    GL_Flush2D();
    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_CULL_DISABLE | GLS_BLEND_PREMUL);

    if (gl_ui_sdf.vao && qglBindVertexArray)
        qglBindVertexArray(gl_ui_sdf.vao);
    qglUseProgram(gl_ui_sdf.prog);

    const float inv255 = 1.0f / 255.0f;
    const uint32_t fc = panel->fill_rgba;
    const uint32_t bc = panel->border_rgba;
    const uint32_t gc = panel->glow_rgba;

    if (gl_ui_sdf.u_rect >= 0)
        qglUniform4f(gl_ui_sdf.u_rect, panel->x, panel->y, panel->w, panel->h);
    if (gl_ui_sdf.u_params >= 0)
        qglUniform4f(gl_ui_sdf.u_params,
                     (float)max(r_config.width, 1),
                     (float)max(r_config.height, 1),
                     panel->radius, panel->border_width);
    if (gl_ui_sdf.u_fill >= 0)
        qglUniform4f(gl_ui_sdf.u_fill,
                     (fc & 0xFFu) * inv255, ((fc >> 8) & 0xFFu) * inv255,
                     ((fc >> 16) & 0xFFu) * inv255, ((fc >> 24) & 0xFFu) * inv255);
    if (gl_ui_sdf.u_border >= 0)
        qglUniform4f(gl_ui_sdf.u_border,
                     (bc & 0xFFu) * inv255, ((bc >> 8) & 0xFFu) * inv255,
                     ((bc >> 16) & 0xFFu) * inv255, ((bc >> 24) & 0xFFu) * inv255);
    if (gl_ui_sdf.u_glow >= 0)
        qglUniform4f(gl_ui_sdf.u_glow,
                     (gc & 0xFFu) * inv255, ((gc >> 8) & 0xFFu) * inv255,
                     ((gc >> 16) & 0xFFu) * inv255, ((gc >> 24) & 0xFFu) * inv255);

    qglDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (qglBindVertexArray)
        qglBindVertexArray(gl_static.array_object);
    GL_RestoreShaderProgram();
    c.batchesDrawn2D++;
}

static bool GL_UI_EnsureLayerTarget(gl_ui_layer_slot_t *slot, int w, int h)
{
    if (!slot || w <= 0 || h <= 0)
        return false;
    if (slot->fbo && slot->tex && slot->width == w && slot->height == h)
        return true;

    if (!slot->tex)
        qglGenTextures(1, &slot->tex);
    if (!slot->fbo)
        qglGenFramebuffers(1, &slot->fbo);
    if (!slot->tex || !slot->fbo)
        return false;

    GL_ForceTexture(TMU_TEXTURE, slot->tex);
    qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    qglBindFramebuffer(GL_FRAMEBUFFER, slot->fbo);
    qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, slot->tex, 0);
    GLenum status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        return false;
    }
    slot->width = w;
    slot->height = h;
    return true;
}

uint32_t GL_R_UI_PushLayer(const clipRect_t *scissor_px)
{
    if (!qglGenFramebuffers || !qglBindFramebuffer || !qglFramebufferTexture2D ||
        !qglCheckFramebufferStatus || !qglGenTextures ||
        gl_ui_layer_sp >= R_UI_MAX_OFFSCREEN_LAYERS) {
        return 0u;
    }

    GL_Flush2D();

    uint32_t slot_idx = R_UI_MAX_OFFSCREEN_LAYERS;
    for (uint32_t i = 0; i < R_UI_MAX_OFFSCREEN_LAYERS; ++i) {
        if (!gl_ui_layers[i].active) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx >= R_UI_MAX_OFFSCREEN_LAYERS)
        return 0u;

    if (gl_ui_layer_sp == 0) {
        gl_ui_layer_base_fbo = glr.framebuffer_bound ? (GLint)FBO_SCENE : 0;
    }

    const int w = max(r_config.width, 1);
    const int h = max(r_config.height, 1);
    gl_ui_layer_slot_t *slot = &gl_ui_layers[slot_idx];
    if (!GL_UI_EnsureLayerTarget(slot, w, h)) {
        GLuint restore = (gl_ui_layer_sp > 0)
            ? gl_ui_layers[gl_ui_layer_stack[gl_ui_layer_sp - 1]].fbo
            : (GLuint)gl_ui_layer_base_fbo;
        qglBindFramebuffer(GL_FRAMEBUFFER, restore);
        return 0u;
    }

    slot->active = true;
    gl_ui_layer_stack[gl_ui_layer_sp++] = slot_idx;
    qglBindFramebuffer(GL_FRAMEBUFFER, slot->fbo);
    GL_UI_SetTargetViewport(true);
    GL_UI_ApplyPhysicalScissorForTarget(NULL, true);
    qglClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    qglClear(GL_COLOR_BUFFER_BIT);
    qglClearColor(Vector4Unpack(gl_static.clearcolor));
    if (scissor_px)
        GL_UI_ApplyPhysicalScissorForTarget(scissor_px, true);

    return slot_idx + 1u;
}

void GL_R_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                            r_ui_blend_t blend, float opacity,
                            const clipRect_t *scissor_px)
{
    if (!src_layer || src_layer > R_UI_MAX_OFFSCREEN_LAYERS || !qglBindFramebuffer)
        return;
    const gl_ui_layer_slot_t *src = &gl_ui_layers[src_layer - 1u];
    if (!src->tex || src->width <= 0 || src->height <= 0)
        return;

    GL_Flush2D();

    GLuint dst_fbo = (GLuint)gl_ui_layer_base_fbo;
    if (dst_layer && dst_layer <= R_UI_MAX_OFFSCREEN_LAYERS &&
        gl_ui_layers[dst_layer - 1u].fbo) {
        dst_fbo = gl_ui_layers[dst_layer - 1u].fbo;
    } else if (gl_ui_layer_sp > 1) {
        dst_fbo = gl_ui_layers[gl_ui_layer_stack[gl_ui_layer_sp - 2]].fbo;
    }

    const bool dst_offscreen = (dst_fbo != (GLuint)gl_ui_layer_base_fbo);
    qglBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
    GL_UI_SetTargetViewport(dst_offscreen);
    GL_R_SetScale(1.0f);
    GL_UI_ApplyPhysicalScissorForTarget(scissor_px, dst_offscreen);

    float op = Q_clipf(opacity, 0.0f, 1.0f);
    uint8_t a8 = (uint8_t)(op * 255.0f + 0.5f);
    color_t col = COLOR_RGBA(a8, a8, a8, a8);

    tess.texnum[TMU_TEXTURE] = (int)src->tex;
    if (blend == R_UI_BLEND_ADD)
        tess.flags = GLS_BLEND_ADD;
    else if (blend == R_UI_BLEND_ALPHA)
        tess.flags = GLS_BLEND_BLEND;
    else
        tess.flags = GLS_BLEND_PREMUL;

    vec2_t verts[4], uvs[4];
    Vector2Set(verts[0], 0.0f, 0.0f);
    Vector2Set(verts[1], (float)r_config.width, 0.0f);
    Vector2Set(verts[2], (float)r_config.width, (float)r_config.height);
    Vector2Set(verts[3], 0.0f, (float)r_config.height);
    Vector2Set(uvs[0], 0.0f, 1.0f);
    Vector2Set(uvs[1], 1.0f, 1.0f);
    Vector2Set(uvs[2], 1.0f, 0.0f);
    Vector2Set(uvs[3], 0.0f, 0.0f);

    glVertexDesc2D_t *dst_v = ((glVertexDesc2D_t *)tess.vertices) + tess.numverts;
    for (int i = 0; i < 4; ++i, ++dst_v) {
        Vector2Copy(verts[i], dst_v->xy);
        Vector2Copy(uvs[i], dst_v->st);
        dst_v->c = col.u32;
    }
    glIndex_t *dst_i = tess.indices + tess.numindices;
    dst_i[0] = (glIndex_t)(tess.numverts + 0);
    dst_i[1] = (glIndex_t)(tess.numverts + 2);
    dst_i[2] = (glIndex_t)(tess.numverts + 3);
    dst_i[3] = (glIndex_t)(tess.numverts + 0);
    dst_i[4] = (glIndex_t)(tess.numverts + 1);
    dst_i[5] = (glIndex_t)(tess.numverts + 2);
    tess.numverts += 4;
    tess.numindices += 6;
    GL_Flush2D();

    GLuint restore = (gl_ui_layer_sp > 0)
        ? gl_ui_layers[gl_ui_layer_stack[gl_ui_layer_sp - 1]].fbo
        : (GLuint)gl_ui_layer_base_fbo;
    const bool restore_offscreen = (gl_ui_layer_sp > 0);
    qglBindFramebuffer(GL_FRAMEBUFFER, restore);
    GL_UI_SetTargetViewport(restore_offscreen);
    GL_UI_ApplyPhysicalScissorForTarget(NULL, restore_offscreen);
}

void GL_R_UI_PopLayer(void)
{
    if (gl_ui_layer_sp <= 0 || !qglBindFramebuffer)
        return;

    GL_Flush2D();
    uint32_t slot_idx = gl_ui_layer_stack[--gl_ui_layer_sp];
    if (slot_idx < R_UI_MAX_OFFSCREEN_LAYERS)
        gl_ui_layers[slot_idx].active = false;

    GLuint restore = (gl_ui_layer_sp > 0)
        ? gl_ui_layers[gl_ui_layer_stack[gl_ui_layer_sp - 1]].fbo
        : (GLuint)gl_ui_layer_base_fbo;
    const bool restore_offscreen = (gl_ui_layer_sp > 0);
    qglBindFramebuffer(GL_FRAMEBUFFER, restore);
    GL_UI_SetTargetViewport(restore_offscreen);
    GL_UI_ApplyPhysicalScissorForTarget(NULL, restore_offscreen);
}

#define DIV64 (1.0f / 64.0f)

void GL_R_TileClear(int x, int y, int w, int h, qhandle_t pic)
{
    GL_StretchPic(x, y, w, h, x * DIV64, y * DIV64,
                  (x + w) * DIV64, (y + h) * DIV64, COLOR_WHITE, IMG_ForHandle(pic));
}

void GL_R_DrawFill8(int x, int y, int w, int h, int c)
{
    if (!w || !h)
        return;
    GL_StretchPic_(x, y, w, h, 0, 0, 1, 1, COLOR_U32(d_8to24table[c & 0xff]), TEXNUM_WHITE, 0);
}

void GL_R_DrawFill32(int x, int y, int w, int h, color_t color)
{
    if (!w || !h)
        return;
    GL_StretchPic_(x, y, w, h, 0, 0, 1, 1, color, TEXNUM_WHITE, 0);
}

static inline void draw_char(int x, int y, int w, int h, int flags, int c, color_t color, const image_t *image)
{
    float s, t;

    if ((c & 127) == 32)
        return;

    if (Com_GameIsHeretic2()) {
        bool alt = ((flags & UI_ALTCOLOR) != 0) ^ ((flags & UI_XORCOLOR) != 0) ^ ((c & 0x80) != 0);
        if (alt && (c & 0x7f) >= 32) {
            c &= 0x7f;
            color = COLOR_RGBA(120, 235, 120, color.a);
        }
    } else {
        if (flags & UI_ALTCOLOR)
            c |= 0x80;

        if (flags & UI_XORCOLOR)
            c ^= 0x80;
    }

    s = (c & 15) * 0.0625f;
    t = (c >> 4) * 0.0625f;

    if (flags & UI_DROPSHADOW && c != 0x83) {
        color_t black = COLOR_A(color.a);

        GL_StretchPic(x + 1, y + 1, w, h, s, t,
                      s + 0.0625f, t + 0.0625f, black, image);

        if (gl_fontshadow->integer > 1)
            GL_StretchPic(x + 2, y + 2, w, h, s, t,
                          s + 0.0625f, t + 0.0625f, black, image);
    }

    if (c >> 7)
        color = COLOR_SETA_U8(COLOR_WHITE, color.a);

    GL_StretchPic(x, y, w, h, s, t,
                  s + 0.0625f, t + 0.0625f, color, image);
}

void GL_R_DrawChar(int x, int y, int flags, int c, color_t color, qhandle_t font)
{
    if (gl_fontshadow->integer > 0)
        flags |= UI_DROPSHADOW;

    draw_char(x, y, CONCHAR_WIDTH, CONCHAR_HEIGHT, flags, c & 255, color, IMG_ForHandle(font));
}

void GL_R_DrawStretchChar(int x, int y, int w, int h, int flags, int c, color_t color, qhandle_t font)
{
    draw_char(x, y, w, h, flags, c & 255, color, IMG_ForHandle(font));
}

int GL_R_DrawStringStretch(int x, int y, int scale, int flags, size_t maxlen, const char *s, color_t color, qhandle_t font)
{
    const image_t *image = IMG_ForHandle(font);

    if (gl_fontshadow->integer > 0)
        flags |= UI_DROPSHADOW;

    int sx = x;

    while (maxlen-- && *s) {
        byte c = *s++;

        if ((flags & UI_MULTILINE) && c == '\n') {
            y += CONCHAR_HEIGHT * scale + (1.0 / draw.scale);
            x = sx;
            continue;
        }

        draw_char(x, y, CONCHAR_WIDTH * scale, CONCHAR_HEIGHT * scale, flags, c, color, image);
        x += CONCHAR_WIDTH * scale;
    }

    return x;
}

static inline int draw_kfont_char(int x, int y, int scale, int flags, uint32_t codepoint, color_t color, const kfont_t *kfont)
{
    const kfont_char_t *ch = SCR_KFontLookup(kfont, codepoint);

    if (!ch)
        return 0;
    
    image_t *image = IMG_ForHandle(kfont->pic);

    float s = ch->x * kfont->sw;
    float t = ch->y * kfont->sh;
    
    float sw = ch->w * kfont->sw;
    float sh = ch->h * kfont->sh;

    int w = ch->w * scale;
    int h = ch->h * scale;

    int shadow_offset = 0;

    if ((flags & UI_DROPSHADOW) || gl_fontshadow->integer > 0) {
        shadow_offset = (1 * scale);
        
        color_t black = COLOR_A(color.a);

        GL_StretchPic(x + shadow_offset, y + shadow_offset, w, h, s, t,
                      s + sw, t + sh, black, image);

        if (gl_fontshadow->integer > 1)
            GL_StretchPic(x + (shadow_offset * 2), y + (shadow_offset * 2), w, h, s, t,
                          s + sw, t + sh, black, image);
    }

    GL_StretchPic(x, y, w, h, s, t,
                  s + sw, t + sh, color, image);

    return ch->w * scale;
}

int GL_R_DrawKFontChar(int x, int y, int scale, int flags, uint32_t codepoint, color_t color, const kfont_t *kfont)
{
    return draw_kfont_char(x, y, scale, flags, codepoint, color, kfont);
}

qhandle_t r_charset;

#if USE_DEBUG

void Draw_Lightmaps(void)
{
    int block = lm.block_size;
    int rows = 0, cols = 0;

    while (block) {
        rows = max(r_config.height / block, 1);
        cols = max(lm.nummaps / rows, 1);
        if (cols * block <= r_config.width)
            break;
        block >>= 1;
    }

    for (int i = 0; i < cols; i++) {
        for (int j = 0; j < rows; j++) {
            int k = j * cols + i;
            if (k < lm.nummaps)
                GL_StretchPic_(block * i, block * j, block, block,
                               0, 0, 1, 1, COLOR_WHITE, lm.texnums[k], 0);
        }
    }
}

void Draw_Scrap(void)
{
    GL_StretchPic_(0, 0, 256, 256,
                   0, 0, 1, 1, COLOR_WHITE, TEXNUM_SCRAP, IF_PALETTED | IF_TRANSPARENT);
}

#endif
