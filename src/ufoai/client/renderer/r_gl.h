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

/*
 * Portable renderer scalar typedefs & enum constants replacing SDL_opengl.h.
 * Zero direct OpenGL calls exist in src/ufoai/ — all 2D & 3D rendering goes
 * through fnTech2's refexport_t (R_UI_* and R_Mesh3D_*) for full OpenGL and
 * Vulkan parity.
 */

#pragma once

#include "../../ufoai_platform.h"

namespace ufoai {

typedef uint32_t GLuint;
typedef int32_t  GLint;
typedef uint32_t GLenum;
typedef float    GLfloat;
typedef double   GLdouble;
typedef uint32_t GLsizei;
typedef uint8_t  GLboolean;
typedef int16_t  GLshort;
typedef uint16_t GLushort;
typedef uint8_t  GLubyte;
typedef void     GLvoid;
typedef int32_t  glElementIndex_t;

#ifndef GL_TRUE
#define GL_TRUE  1
#define GL_FALSE 0
#endif

#ifndef GL_ZERO
#define GL_ZERO                     0
#define GL_ONE                      1
#define GL_SRC_COLOR                0x0300
#define GL_ONE_MINUS_SRC_COLOR      0x0301
#define GL_SRC_ALPHA                0x0302
#define GL_ONE_MINUS_SRC_ALPHA      0x0303
#define GL_DST_ALPHA                0x0304
#define GL_ONE_MINUS_DST_ALPHA      0x0305
#define GL_DST_COLOR                0x0306
#define GL_ONE_MINUS_DST_COLOR      0x0307
#define GL_MODULATE                 0x2100
#define GL_DECAL                    0x2101
#define GL_REPLACE                  0x1E01
#define GL_ADD                      0x0104
#define GL_TEXTURE0                 0x84C0
#define GL_TEXTURE1                 0x84C1
#define GL_TEXTURE2                 0x84C2
#define GL_TEXTURE3                 0x84C3
#define GL_TEXTURE4                 0x84C4
#define GL_TEXTURE5                 0x84C5
#define GL_FLOAT                    0x1406
#define GL_SHORT                    0x1402
#define GL_UNSIGNED_SHORT           0x1403
#define GL_UNSIGNED_INT             0x1405
#define GL_UNSIGNED_BYTE            0x1401
#define GL_VERTEX_ARRAY             0x8074
#define GL_NORMAL_ARRAY             0x8075
#define GL_COLOR_ARRAY              0x8076
#define GL_TEXTURE_COORD_ARRAY      0x8078
#define GL_ARRAY_BUFFER             0x8892
#define GL_ELEMENT_ARRAY_BUFFER     0x8893
#define GL_STATIC_DRAW              0x88E4
#define GL_LINEAR                   0x2601
#define GL_NEAREST                  0x2600
#define GL_RGBA                     0x1908
#define GL_RGB                      0x1907
#define GL_VERTEX_SHADER            0x8B31
#define GL_FRAGMENT_SHADER          0x8B30
#endif

/* No-op OpenGL check macro */
#define R_CheckError() ((void)0)

/* Buffer object stubs used only by r_model_brush.cpp (CPU arrays are used directly) */
static inline void qglGenBuffers(GLsizei n, GLuint* buffers) {
    if (buffers) {
        for (GLsizei i = 0; i < n; ++i) buffers[i] = 0;
    }
}
static inline void qglDeleteBuffers(GLsizei /*n*/, const GLuint* /*buffers*/) {}
static inline void qglBindBuffer(GLenum /*target*/, GLuint /*buffer*/) {}
static inline void qglBufferData(GLenum /*target*/, ptrdiff_t /*size*/, const void* /*data*/, GLenum /*usage*/) {}

} // namespace ufoai
