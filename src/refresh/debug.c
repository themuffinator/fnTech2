/*
Copyright (C) 1997-2001 Id Software, Inc.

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
#include "refresh/debug.h"
#include "common/prompt.h"
#include "system/system.h"

#define DEBUG_VERTEX_SIZE   4 // 3*float coord + 1 u32 color
#define GL_MAX_BATCH_VERTS  ((int)(q_countof(tess.vertices) / DEBUG_VERTEX_SIZE))
#define MAX_DEBUG_TEXTS     1024

typedef struct {
    list_t          entry;
    vec3_t          origin, angles;
    float           size;
    color_t         color;
    uint32_t        time;
    glStateBits_t   bits;
    char            text[128];
} debug_text_t;

static debug_text_t debug_texts[MAX_DEBUG_TEXTS];
static list_t debug_texts_free;
static list_t debug_texts_active;

static enum {
    DEBUG_TEXT_TEXTURE,
    DEBUG_TEXT_LINES
} debug_text_style;

static cvar_t *gl_debug_linewidth;
static cvar_t *gl_debug_distfrac;
static cvar_t *gl_debug_text_style;

static inline uint32_t GL_DebugCurrentTime(void)
{
    return com_eventTime ? com_eventTime : Sys_Milliseconds();
}

static void GL_AddDebugTextInternal(const vec3_t origin, const vec3_t angles, const char *text,
                                    size_t len, float size, color_t color, uint32_t time, bool depth_test)
{
    debug_text_t *t = LIST_FIRST(debug_text_t, &debug_texts_free, entry);

    if (LIST_EMPTY(&debug_texts_free)) {
        if (LIST_EMPTY(&debug_texts_active)) {
            for (int i = 0; i < MAX_DEBUG_TEXTS; i++)
                List_Append(&debug_texts_free, &debug_texts[i].entry);
        } else {
            debug_text_t *next;
            LIST_FOR_EACH_SAFE(debug_text_t, t, next, &debug_texts_active, entry) {
                if (R_DebugTimeExpired(t->time)) {
                    List_Remove(&t->entry);
                    List_Insert(&debug_texts_free, &t->entry);
                    break;
                }
            }
        }

        if (LIST_EMPTY(&debug_texts_free))
            t = LIST_FIRST(debug_text_t, &debug_texts_active, entry);
        else
            t = LIST_FIRST(debug_text_t, &debug_texts_free, entry);
    }

    List_Remove(&t->entry);
    List_Append(&debug_texts_active, &t->entry);

    VectorCopy(origin, t->origin);
    if (angles)
        VectorCopy(angles, t->angles);
    t->size = size * 8;
    t->color = color;
    t->time = time ? (GL_DebugCurrentTime() + time) : 0;
    t->bits = GLS_DEPTHMASK_FALSE | GLS_BLEND_BLEND;
    if (!depth_test)
        t->bits |= GLS_DEPTHTEST_DISABLE;
    if (angles)
        t->bits |= GLS_CULL_DISABLE;
    Q_strlcpy(t->text, text, min(len + 1, sizeof(t->text)));
}

static void GL_AddDebugTextTexture(const vec3_t origin, const vec3_t angles, const char *text,
                                   float size, color_t color, uint32_t time, bool depth_test)
{
    vec3_t pos, down;
    const char *s, *p;

    if (!angles) {
        GL_AddDebugTextInternal(origin, angles, text, strlen(text), size, color, time, depth_test);
        return;
    }

    AngleVectors(angles, NULL, NULL, down);
    VectorScale(down, -size * 8, down);
    VectorCopy(origin, pos);

    s = text;
    while (*s) {
        p = strchr(s, '\n');
        if (!p) {
            GL_AddDebugTextInternal(pos, angles, s, strlen(s), size, color, time, depth_test);
            break;
        }
        GL_AddDebugTextInternal(pos, angles, s, (size_t)(p - s), size, color, time, depth_test);
        VectorAdd(pos, down, pos);
        s = p + 1;
    }
}

void GL_R_AddDebugText(const vec3_t origin, const vec3_t angles, const char *text,
                       float size, color_t color, uint32_t time, bool depth_test)
{
    if (debug_text_style == DEBUG_TEXT_LINES)
        R_AddDebugText_Lines(glr.fd.vieworg, origin, angles, text, size, color, time, depth_test);
    else
        GL_AddDebugTextTexture(origin, angles, text, size, color, time, depth_test);
}

static void GL_DrawDebugLines(void)
{
    glStateBits_t bits = (glStateBits_t)-1;
    r_debug_line_t *l, *next;
    GLfloat *dst_vert;
    int numverts;

    if (LIST_EMPTY(&r_debug_lines_active))
        return;

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_LoadUniforms();
    GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);
    GL_BindArrays(VA_NULLMODEL);
    GL_ArrayBits(GLA_VERTEX | GLA_COLOR);

    if (qglLineWidth) {
        float lw = gl_debug_linewidth ? gl_debug_linewidth->value : 1.0f;
        if (!isfinite(lw) || lw < 1.0f)
            lw = 1.0f;
        if (!(gl_config.caps & QGL_CAP_LEGACY) && lw > 1.0f)
            lw = 1.0f;
        qglLineWidth(lw);
    }

    if (gl_config.caps & QGL_CAP_LINE_SMOOTH)
        qglEnable(GL_LINE_SMOOTH);

    dst_vert = tess.vertices;
    numverts = 0;
    LIST_FOR_EACH_SAFE(r_debug_line_t, l, next, &r_debug_lines_active, entry) {
        glStateBits_t line_bits = GLS_DEPTHMASK_FALSE | GLS_BLEND_BLEND;
        if (!l->depth_test)
            line_bits |= GLS_DEPTHTEST_DISABLE;

        if (bits != line_bits || numverts + 2 > GL_MAX_BATCH_VERTS) {
            if (numverts) {
                GL_LockArrays(numverts);
                qglDrawArrays(GL_LINES, 0, numverts);
                GL_UnlockArrays();
            }

            if (bits != line_bits) {
                GL_StateBits(line_bits);
                bits = line_bits;
            }

            dst_vert = tess.vertices;
            numverts = 0;
        }

        VectorCopy(l->start, dst_vert);
        VectorCopy(l->end, dst_vert + 4);
        WN32(dst_vert + 3, l->color.u32);
        WN32(dst_vert + 7, l->color.u32);
        dst_vert += 8;

        numverts += 2;

        if (!l->time) { // one-frame render
            List_Remove(&l->entry);
            List_Insert(&r_debug_lines_free, &l->entry);
        }
    }

    if (numverts) {
        GL_LockArrays(numverts);
        qglDrawArrays(GL_LINES, 0, numverts);
        GL_UnlockArrays();
    }

    if (gl_config.caps & QGL_CAP_LINE_SMOOTH)
        qglDisable(GL_LINE_SMOOTH);

    if (qglLineWidth)
        qglLineWidth(1.0f);
}

static void GL_FlushDebugChars(void)
{
    if (!tess.numindices)
        return;

    GL_BindTexture(TMU_TEXTURE, IMG_ForHandle(r_charset)->texnum);
    GL_StateBits(tess.flags);
    GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);
    GL_DrawIndexed(SHOWTRIS_NONE);

    tess.numverts = tess.numindices = 0;
    tess.flags = 0;
}

static void GL_DrawDebugChar(const vec3_t pos, const vec3_t right, const vec3_t down,
                             glStateBits_t bits, color_t color, int c)
{
    GLfloat *dst_vert;
    glIndex_t *dst_indices;
    float s, t;

    if ((c & 127) == 32)
        return;

    if (q_unlikely(tess.numverts + 4 > TESS_MAX_VERTICES ||
                   tess.numindices + 6 > TESS_MAX_INDICES) ||
        (tess.numindices && bits != tess.flags))
        GL_FlushDebugChars();

    dst_vert = tess.vertices + tess.numverts * 6;

    VectorCopy(pos, dst_vert);
    VectorAdd(dst_vert, right, dst_vert + 6);
    VectorAdd(dst_vert + 6, down, dst_vert + 12);
    VectorAdd(dst_vert, down, dst_vert + 18);

    s = (c & 15) * 0.0625f;
    t = (c >> 4) * 0.0625f;

    dst_vert[ 3] = s;
    dst_vert[ 4] = t;
    dst_vert[ 9] = s + 0.0625f;
    dst_vert[10] = t;
    dst_vert[15] = s + 0.0625f;
    dst_vert[16] = t + 0.0625f;
    dst_vert[21] = s;
    dst_vert[22] = t + 0.0625f;

    WN32(dst_vert +  5, color.u32);
    WN32(dst_vert + 11, color.u32);
    WN32(dst_vert + 17, color.u32);
    WN32(dst_vert + 23, color.u32);

    dst_indices = tess.indices + tess.numindices;
    dst_indices[0] = tess.numverts + 0;
    dst_indices[1] = tess.numverts + 2;
    dst_indices[2] = tess.numverts + 3;
    dst_indices[3] = tess.numverts + 0;
    dst_indices[4] = tess.numverts + 1;
    dst_indices[5] = tess.numverts + 2;

    tess.numverts += 4;
    tess.numindices += 6;
    tess.flags = bits;
}

static void GL_DrawDebugTextLine(const vec3_t origin, const vec3_t right, const vec3_t down,
                                 const debug_text_t *text, const char *s, size_t len)
{
    float radius = text->size * 0.5f * (float)len;
    for (int i = 0; i < 4; i++)
        if (PlaneDiff(origin, &glr.frustumPlanes[i]) < -radius)
            return;

    vec3_t pos;
    VectorMA(origin, -0.5f * (float)len, right, pos);
    while (*s && len--) {
        byte c = (byte)*s++;
        GL_DrawDebugChar(pos, right, down, text->bits, text->color, c);
        VectorAdd(pos, right, pos);
    }
}

static void GL_DrawDebugTexts(void)
{
    debug_text_t *text, *next;

    if (LIST_EMPTY(&debug_texts_active))
        return;

    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_BindArrays(VA_EFFECT);

    LIST_FOR_EACH_SAFE(debug_text_t, text, next, &debug_texts_active, entry) {
        vec3_t right, down, pos;
        const char *s, *p;

        VectorSubtract(text->origin, glr.fd.vieworg, pos);
        if (text->size < DotProduct(pos, glr.viewaxis[0]) * gl_debug_distfrac->value) {
            if (!text->time) {
                List_Remove(&text->entry);
                List_Insert(&debug_texts_free, &text->entry);
            }
            continue;
        }

        if (text->bits & GLS_CULL_DISABLE) { // oriented
            vec3_t up;
            AngleVectors(text->angles, NULL, right, up);
            VectorScale(right, text->size, right);
            VectorScale(up, -text->size, down);
        } else {
            VectorScale(glr.viewaxis[1], -text->size, right);
            VectorScale(glr.viewaxis[2], -text->size, down);
        }
        VectorCopy(text->origin, pos);

        s = text->text;
        while (*s) {
            p = strchr(s, '\n');
            if (!p) {
                GL_DrawDebugTextLine(pos, right, down, text, s, strlen(s));
                break;
            }
            GL_DrawDebugTextLine(pos, right, down, text, s, (size_t)(p - s));
            VectorAdd(pos, down, pos);
            s = p + 1;
        }

        if (!text->time) {
            List_Remove(&text->entry);
            List_Insert(&debug_texts_free, &text->entry);
        }
    }

    GL_FlushDebugChars();
}

static void GL_ExpireDebugTexts(void)
{
    debug_text_t *text, *next;

    if (LIST_EMPTY(&debug_texts_active))
        return;

    LIST_FOR_EACH_SAFE(debug_text_t, text, next, &debug_texts_active, entry) {
        if (R_DebugTimeExpired(text->time)) {
            List_Remove(&text->entry);
            List_Insert(&debug_texts_free, &text->entry);
        }
    }
}

void GL_DrawDebugObjects(void)
{
    GL_DrawDebugLines();
    GL_DrawDebugTexts();
}

void GL_R_ExpireDebugObjects(void)
{
    R_ExpireDebugLines();
    GL_ExpireDebugTexts();
}

static void gl_debug_text_style_changed(cvar_t *cvar)
{
    if (Q_strcasecmp(cvar->string, "lines") == 0) {
        debug_text_style = DEBUG_TEXT_LINES;
    } else if (Q_strcasecmp(cvar->string, "texture") == 0) {
        debug_text_style = DEBUG_TEXT_TEXTURE;
    } else {
        Com_WPrintf("unknown debug text style: %s\n", cvar->string);
    }
}

static void gl_debug_text_style_generator(struct genctx_s *gen)
{
    Prompt_AddMatch(gen, "lines");
    Prompt_AddMatch(gen, "texture");
}

static void GL_ClearDebugObjects_f(void)
{
    R_ClearDebugLines();
    List_Init(&debug_texts_free);
    List_Init(&debug_texts_active);
}

void GL_InitDebugDraw(void)
{
    GL_ClearDebugObjects_f();

    gl_debug_linewidth = Cvar_Get("gl_debug_linewidth", "2", 0);
    gl_debug_distfrac = Cvar_Get("gl_debug_distfrac", "0.004", 0);

    gl_debug_text_style = Cvar_Get("gl_debug_text_style", "lines", 0);
    gl_debug_text_style->changed = gl_debug_text_style_changed;
    gl_debug_text_style->generator = gl_debug_text_style_generator;
    gl_debug_text_style_changed(gl_debug_text_style);

    R_InitDebugText();

    Cmd_AddCommand("cleardebuglines", GL_ClearDebugObjects_f);
}

void GL_ShutdownDebugDraw(void)
{
    if (gl_debug_text_style) {
        gl_debug_text_style->changed = NULL;
        gl_debug_text_style->generator = NULL;
    }
    Cmd_RemoveCommand("cleardebuglines");
}
