/*
Copyright (C) 2018 Andrey Nazarov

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

#pragma once

#if USE_SDL
#if defined(__has_include)
#if __has_include(<SDL3/SDL_opengl.h>)
#include <SDL3/SDL_opengl.h>
#elif __has_include(<SDL_opengl.h>)
#include <SDL_opengl.h>
#else
#define QGL_FALLBACK_GL_HEADERS 1
#endif
#else
#include <SDL3/SDL_opengl.h>
#endif
#endif

#if !USE_SDL || defined(QGL_FALLBACK_GL_HEADERS)
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN 1
#include <windows.h>
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#ifndef QGLAPI
#define QGLAPI extern
#endif

#ifndef GL_VERSION_4_6
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#endif
#ifndef GL_TEXTURE_2D_ARRAY
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#endif
#ifndef GL_TEXTURE_COMPARE_MODE
#define GL_TEXTURE_COMPARE_MODE 0x884C
#endif
#ifndef GL_TEXTURE_COMPARE_FUNC
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#endif
#ifndef GL_COMPARE_REF_TO_TEXTURE
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#endif
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_MAP_WRITE_BIT
#define GL_MAP_WRITE_BIT 0x0002
#endif
#ifndef GL_MAP_UNSYNCHRONIZED_BIT
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020
#endif
#ifndef GL_MAP_PERSISTENT_BIT
#define GL_MAP_PERSISTENT_BIT 0x0040
#endif
#ifndef GL_MAP_COHERENT_BIT
#define GL_MAP_COHERENT_BIT 0x0080
#endif
#ifndef GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 0x8A34
#endif
#ifndef GL_TIME_ELAPSED
#define GL_TIME_ELAPSED 0x88BF
#endif
#ifndef GL_TIMESTAMP
#define GL_TIMESTAMP 0x8E28
#endif
#ifndef GL_QUERY_RESULT_NO_WAIT
#define GL_QUERY_RESULT_NO_WAIT 0x9194
#endif
#ifndef GL_DEBUG_SOURCE_APPLICATION
#define GL_DEBUG_SOURCE_APPLICATION 0x824A
#endif
#ifndef GL_R16F
#define GL_R16F 0x822D
#endif
#ifndef GL_R32F
#define GL_R32F 0x822E
#endif
#ifndef GL_PARAMETER_BUFFER
#define GL_PARAMETER_BUFFER 0x80EE
#endif
#ifndef GL_RG
#define GL_RG 0x8227
#endif
#ifndef GL_RG16F
#define GL_RG16F 0x822F
#endif
#ifndef GL_RG32F
#define GL_RG32F 0x8230
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_R11F_G11F_B10F
#define GL_R11F_G11F_B10F 0x8C3A
#endif
#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8 0x8C43
#endif
#ifndef GL_SAMPLE_ALPHA_TO_COVERAGE
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E
#endif
#ifndef GL_COMPRESSED_SRGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_S3TC_DXT1_EXT 0x8C4C
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT 0x8C4D
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT 0x8C4E
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#endif
#ifndef GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#endif
#ifndef GL_UNSIGNED_INT_10F_11F_11F_REV
#define GL_UNSIGNED_INT_10F_11F_11F_REV 0x8C3B
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#endif
#ifndef GL_MAX_SAMPLES
#define GL_MAX_SAMPLES 0x8D57
#endif
#ifndef GL_MAX_RENDERBUFFER_SIZE
#define GL_MAX_RENDERBUFFER_SIZE 0x84E8
#endif
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#endif
#ifndef GL_MULTISAMPLE
#define GL_MULTISAMPLE 0x809D
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL 0x813D
#endif
#ifndef GL_PROGRAM_BINARY_RETRIEVABLE_HINT
#define GL_PROGRAM_BINARY_RETRIEVABLE_HINT 0x8257
#endif
#ifndef GL_PROGRAM_BINARY_LENGTH
#define GL_PROGRAM_BINARY_LENGTH 0x8741
#endif
#ifndef GL_NUM_PROGRAM_BINARY_FORMATS
#define GL_NUM_PROGRAM_BINARY_FORMATS 0x87FE
#endif
#ifndef GL_PROGRAM_BINARY_FORMATS
#define GL_PROGRAM_BINARY_FORMATS 0x87FF
#endif
#ifndef GL_COMPUTE_SHADER
#define GL_COMPUTE_SHADER 0x91B9
#endif
#ifndef GL_SHADER_STORAGE_BUFFER
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#endif
#ifndef GL_SHADER_STORAGE_BARRIER_BIT
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#endif
#ifndef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#endif
#ifndef GL_TEXTURE_FETCH_BARRIER_BIT
#define GL_TEXTURE_FETCH_BARRIER_BIT 0x00000008
#endif
#ifndef GL_COMMAND_BARRIER_BIT
#define GL_COMMAND_BARRIER_BIT 0x00000040
#endif
#ifndef GL_DRAW_INDIRECT_BUFFER
#define GL_DRAW_INDIRECT_BUFFER 0x8F3F
#endif
#ifndef GL_MAX_UNIFORM_BLOCK_SIZE
#define GL_MAX_UNIFORM_BLOCK_SIZE 0x8A30
#endif
#ifndef GL_MAX_SHADER_STORAGE_BLOCK_SIZE
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE 0x90DE
#endif
#ifndef GL_READ_ONLY
#define GL_READ_ONLY 0x88B8
#endif
#ifndef GL_WRITE_ONLY
#define GL_WRITE_ONLY 0x88B9
#endif
#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_COMPRESSED_SRGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_SRGB_S3TC_DXT1_EXT 0x8C4C
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT 0x8C4D
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT 0x8C4E
#define GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT 0x8C4F
#endif
#ifndef GL_COMPRESSED_RED_RGTC1
#define GL_COMPRESSED_RED_RGTC1 0x8DBB
#define GL_COMPRESSED_RG_RGTC2 0x8DBD
#endif
#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#define GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM 0x8E8D
#define GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT 0x8E8E
#define GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT 0x8E8F
#endif

// GL 1.1
QGLAPI void (APIENTRYP qglBindTexture)(GLenum target, GLuint texture);
QGLAPI void (APIENTRYP qglBlendFunc)(GLenum sfactor, GLenum dfactor);
QGLAPI void (APIENTRYP qglClearColor)(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
QGLAPI void (APIENTRYP qglClear)(GLbitfield mask);
QGLAPI void (APIENTRYP qglClearStencil)(GLint s);
QGLAPI void (APIENTRYP qglColorMask)(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha);
QGLAPI void (APIENTRYP qglCopyTexSubImage2D)(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height);
QGLAPI void (APIENTRYP qglCullFace)(GLenum mode);
QGLAPI void (APIENTRYP qglDeleteTextures)(GLsizei n, const GLuint *textures);
QGLAPI void (APIENTRYP qglDepthFunc)(GLenum func);
QGLAPI void (APIENTRYP qglDepthMask)(GLboolean flag);
QGLAPI void (APIENTRYP qglDisable)(GLenum cap);
QGLAPI void (APIENTRYP qglDrawArrays)(GLenum mode, GLint first, GLsizei count);
QGLAPI void (APIENTRYP qglDrawElements)(GLenum mode, GLsizei count, GLenum type, const void *indices);
QGLAPI void (APIENTRYP qglEnable)(GLenum cap);
QGLAPI void (APIENTRYP qglFinish)(void);
QGLAPI void (APIENTRYP qglFrontFace)(GLenum mode);
QGLAPI void (APIENTRYP qglGenTextures)(GLsizei n, GLuint *textures);
QGLAPI GLenum (APIENTRYP qglGetError)(void);
QGLAPI void (APIENTRYP qglGetFloatv)(GLenum pname, GLfloat *data);
QGLAPI void (APIENTRYP qglGetIntegerv)(GLenum pname, GLint *data);
QGLAPI const GLubyte *(APIENTRYP qglGetString)(GLenum name);
QGLAPI GLboolean (APIENTRYP qglIsEnabled)(GLenum cap);
QGLAPI void (APIENTRYP qglLineWidth)(GLfloat width);
QGLAPI void (APIENTRYP qglPixelStorei)(GLenum pname, GLint param);
QGLAPI void (APIENTRYP qglPolygonOffset)(GLfloat factor, GLfloat units);
QGLAPI void (APIENTRYP qglReadBuffer)(GLenum mode);
QGLAPI void (APIENTRYP qglReadPixels)(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels);
QGLAPI void (APIENTRYP qglScissor)(GLint x, GLint y, GLsizei width, GLsizei height);
QGLAPI void (APIENTRYP qglStencilFunc)(GLenum func, GLint ref, GLuint mask);
QGLAPI void (APIENTRYP qglStencilMask)(GLuint mask);
QGLAPI void (APIENTRYP qglStencilOp)(GLenum fail, GLenum zfail, GLenum zpass);
QGLAPI void (APIENTRYP qglTexImage2D)(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels);
QGLAPI void (APIENTRYP qglTexParameterf)(GLenum target, GLenum pname, GLfloat param);
QGLAPI void (APIENTRYP qglTexParameteri)(GLenum target, GLenum pname, GLint param);
QGLAPI void (APIENTRYP qglTexSubImage2D)(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels);
QGLAPI void (APIENTRYP qglViewport)(GLint x, GLint y, GLsizei width, GLsizei height);

// GL 1.1, compat
QGLAPI void (APIENTRYP qglAlphaFunc)(GLenum func, GLclampf ref);
QGLAPI void (APIENTRYP qglColor4f)(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
QGLAPI void (APIENTRYP qglColorPointer)(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr);
QGLAPI void (APIENTRYP qglDisableClientState)(GLenum cap);
QGLAPI void (APIENTRYP qglEnableClientState)(GLenum cap);
QGLAPI void (APIENTRYP qglLoadIdentity)(void);
QGLAPI void (APIENTRYP qglLoadMatrixf)(const GLfloat *m);
QGLAPI void (APIENTRYP qglMatrixMode)(GLenum mode);
QGLAPI void (APIENTRYP qglMultMatrixf)(const GLfloat *m);
QGLAPI void (APIENTRYP qglScalef)(GLfloat x, GLfloat y, GLfloat z);
QGLAPI void (APIENTRYP qglShadeModel)(GLenum mode);
QGLAPI void (APIENTRYP qglTexCoordPointer)(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr);
QGLAPI void (APIENTRYP qglTexEnvf)(GLenum target, GLenum pname, GLfloat param);
QGLAPI void (APIENTRYP qglTranslatef)(GLfloat x, GLfloat y, GLfloat z);
QGLAPI void (APIENTRYP qglVertexPointer)(GLint size, GLenum type, GLsizei stride, const GLvoid *ptr);

// GL 1.1, not ES
QGLAPI void (APIENTRYP qglClearDepth)(GLdouble depth);
QGLAPI void (APIENTRYP qglDepthRange)(GLdouble near, GLdouble far);
QGLAPI void (APIENTRYP qglPolygonMode)(GLenum face, GLenum mode);

// GL 1.3
QGLAPI void (APIENTRYP qglActiveTexture)(GLenum texture);
QGLAPI void (APIENTRYP qglCompressedTexImage2D)(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const void *data);

// GL 1.3, compat
QGLAPI void (APIENTRYP qglClientActiveTexture)(GLenum texture);

// GL 1.5
QGLAPI void (APIENTRYP qglBindBuffer)(GLenum target, GLuint buffer);
QGLAPI void (APIENTRYP qglBufferData)(GLenum target, GLsizeiptr size, const void *data, GLenum usage);
QGLAPI void (APIENTRYP qglBufferSubData)(GLenum target, GLintptr offset, GLsizeiptr size, const void *data);
QGLAPI void (APIENTRYP qglDeleteBuffers)(GLsizei n, const GLuint *buffers);
QGLAPI void (APIENTRYP qglGenBuffers)(GLsizei n, GLuint *buffers);

// GL 1.5, ES 3.0
QGLAPI void (APIENTRYP qglBeginQuery)(GLenum target, GLuint id);
QGLAPI void (APIENTRYP qglDeleteQueries)(GLsizei n, const GLuint *ids);
QGLAPI void (APIENTRYP qglEndQuery)(GLenum target);
QGLAPI void (APIENTRYP qglGenQueries)(GLsizei n, GLuint *ids);
QGLAPI void (APIENTRYP qglGetQueryObjectuiv)(GLuint id, GLenum pname, GLuint *params);

// GL 3.3 / GL_ARB_timer_query
QGLAPI void (APIENTRYP qglGetQueryObjectui64v)(GLuint id, GLenum pname, GLuint64 *params);
QGLAPI void (APIENTRYP qglQueryCounter)(GLuint id, GLenum target);

// GL 3.3 / GL_ARB_sampler_objects
QGLAPI void (APIENTRYP qglGenSamplers)(GLsizei count, GLuint *samplers);
QGLAPI void (APIENTRYP qglDeleteSamplers)(GLsizei count, const GLuint *samplers);
QGLAPI void (APIENTRYP qglBindSampler)(GLuint unit, GLuint sampler);
QGLAPI void (APIENTRYP qglSamplerParameteri)(GLuint sampler, GLenum pname, GLint param);

// GL 2.0
QGLAPI void (APIENTRYP qglAttachShader)(GLuint program, GLuint shader);
QGLAPI void (APIENTRYP qglBindAttribLocation)(GLuint program, GLuint index, const GLchar *name);
QGLAPI void (APIENTRYP qglCompileShader)(GLuint shader);
QGLAPI GLuint (APIENTRYP qglCreateProgram)(void);
QGLAPI GLuint (APIENTRYP qglCreateShader)(GLenum type);
QGLAPI void (APIENTRYP qglDeleteProgram)(GLuint program);
QGLAPI void (APIENTRYP qglDeleteShader)(GLuint shader);
QGLAPI void (APIENTRYP qglDrawBuffers)(GLsizei n, const GLenum *bufs);
QGLAPI void (APIENTRYP qglDisableVertexAttribArray)(GLuint index);
QGLAPI void (APIENTRYP qglEnableVertexAttribArray)(GLuint index);
QGLAPI void (APIENTRYP qglGetProgramInfoLog)(GLuint program, GLsizei bufSize, GLsizei *length, GLchar *infoLog);
QGLAPI void (APIENTRYP qglGetProgramiv)(GLuint program, GLenum pname, GLint *params);
QGLAPI void (APIENTRYP qglGetShaderInfoLog)(GLuint shader, GLsizei bufSize, GLsizei *length, GLchar *infoLog);
QGLAPI void (APIENTRYP qglGetShaderiv)(GLuint shader, GLenum pname, GLint *params);
QGLAPI GLint (APIENTRYP qglGetUniformLocation)(GLuint program, const GLchar *name);
QGLAPI void (APIENTRYP qglLinkProgram)(GLuint program);
QGLAPI void (APIENTRYP qglShaderSource)(GLuint shader, GLsizei count, const GLchar *const*string, const GLint *length);
QGLAPI void (APIENTRYP qglUniform1i)(GLint location, GLint v0);
QGLAPI void (APIENTRYP qglUniform3fv)(GLint location, GLsizei count, const GLfloat *value);
QGLAPI void (APIENTRYP qglUniform4f)(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3);
QGLAPI void (APIENTRYP qglUniform4fv)(GLint location, GLsizei count, const GLfloat *value);
QGLAPI void (APIENTRYP qglUniformMatrix4fv)(GLint location, GLsizei count, GLboolean transpose, const GLfloat *value);
QGLAPI void (APIENTRYP qglUseProgram)(GLuint program);
QGLAPI void (APIENTRYP qglVertexAttrib4f)(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w);
QGLAPI void (APIENTRYP qglVertexAttribPointer)(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer);

// GL 3.0
QGLAPI void (APIENTRYP qglBindBufferBase)(GLenum target, GLuint index, GLuint buffer);
QGLAPI void (APIENTRYP qglBindBufferRange)(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size);
QGLAPI void (APIENTRYP qglBindFramebuffer)(GLenum target, GLuint framebuffer);
QGLAPI void (APIENTRYP qglBindRenderbuffer)(GLenum target, GLuint renderbuffer);
QGLAPI void (APIENTRYP qglBindVertexArray)(GLuint array);
QGLAPI void (APIENTRYP qglBlitFramebuffer)(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
QGLAPI GLenum (APIENTRYP qglCheckFramebufferStatus)(GLenum target);
QGLAPI void (APIENTRYP qglClearBufferfv)(GLenum buffer, GLint drawbuffer, const GLfloat *value);
QGLAPI void (APIENTRYP qglDeleteFramebuffers)(GLsizei n, const GLuint *framebuffers);
QGLAPI void (APIENTRYP qglDeleteRenderbuffers)(GLsizei n, const GLuint *renderbuffers);
QGLAPI void (APIENTRYP qglDeleteVertexArrays)(GLsizei n, const GLuint *arrays);
QGLAPI void (APIENTRYP qglFramebufferRenderbuffer)(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer);
QGLAPI void (APIENTRYP qglFramebufferTexture2D)(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
QGLAPI void (APIENTRYP qglFramebufferTextureLayer)(GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer);
QGLAPI void (APIENTRYP qglGenFramebuffers)(GLsizei n, GLuint *framebuffers);
QGLAPI void (APIENTRYP qglGenRenderbuffers)(GLsizei n, GLuint *renderbuffers);
QGLAPI void (APIENTRYP qglGenVertexArrays)(GLsizei n, GLuint *arrays);
QGLAPI void (APIENTRYP qglGenerateMipmap)(GLenum target);
QGLAPI void (APIENTRYP qglGetFramebufferAttachmentParameteriv)(GLenum target, GLenum attachment, GLenum pname, GLint *params);
QGLAPI const GLubyte *(APIENTRYP qglGetStringi)(GLenum name, GLuint index);
QGLAPI void *(APIENTRYP qglMapBufferRange)(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access);
QGLAPI GLboolean (APIENTRYP qglUnmapBuffer)(GLenum target);
QGLAPI void (APIENTRYP qglCopyTexSubImage3D)(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLint x, GLint y, GLsizei width, GLsizei height);
QGLAPI void (APIENTRYP qglRenderbufferStorage)(GLenum target, GLenum internalformat, GLsizei width, GLsizei height);
QGLAPI void (APIENTRYP qglRenderbufferStorageMultisample)(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height);
QGLAPI void (APIENTRYP qglTexImage3D)(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format, GLenum type, const void *pixels);
QGLAPI void (APIENTRYP qglTexSubImage3D)(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *pixels);
QGLAPI void (APIENTRYP qglVertexAttribIPointer)(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer);

// GL 3.0, not ES
QGLAPI void (APIENTRYP qglBindFragDataLocation)(GLuint program, GLuint colorNumber, const GLchar *name);

// GL 3.1
QGLAPI void (APIENTRYP qglDrawArraysInstanced)(GLenum mode, GLint first, GLsizei count, GLsizei instancecount);
QGLAPI void (APIENTRYP qglDrawElementsInstanced)(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount);
QGLAPI void (APIENTRYP qglGetActiveUniformBlockiv)(GLuint program, GLuint uniformBlockIndex, GLenum pname, GLint *params);
QGLAPI GLuint (APIENTRYP qglGetUniformBlockIndex)(GLuint program, const GLchar *uniformBlockName);
QGLAPI void (APIENTRYP qglTexBuffer)(GLenum target, GLenum internalformat, GLuint buffer);
QGLAPI void (APIENTRYP qglUniformBlockBinding)(GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding);

// GL 3.2
QGLAPI GLenum (APIENTRYP qglClientWaitSync)(GLsync sync, GLbitfield flags, GLuint64 timeout);
QGLAPI void (APIENTRYP qglDeleteSync)(GLsync sync);
QGLAPI GLsync (APIENTRYP qglFenceSync)(GLenum condition, GLbitfield flags);
QGLAPI void (APIENTRYP qglDrawElementsInstancedBaseVertex)(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instancecount, GLint basevertex);
QGLAPI void (APIENTRYP qglTexImage2DMultisample)(GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height, GLboolean fixedsamplelocations);

// GL 4.2 / ARB_shader_image_load_store
QGLAPI void (APIENTRYP qglBindImageTexture)(GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer, GLenum access, GLenum format);

// GL 4.3 / ARB_multi_draw_indirect & GL 4.6 / ARB_indirect_parameters
QGLAPI void (APIENTRYP qglMultiDrawElementsIndirect)(GLenum mode, GLenum type, const void *indirect, GLsizei drawcount, GLsizei stride);
QGLAPI void (APIENTRYP qglMultiDrawElementsIndirectCount)(GLenum mode, GLenum type, const void *indirect, GLintptr drawcount, GLsizei maxdrawcount, GLsizei stride);

// GL_ARB_bindless_texture
QGLAPI GLuint64 (APIENTRYP qglGetTextureHandleARB)(GLuint texture);
QGLAPI void (APIENTRYP qglMakeTextureHandleResidentARB)(GLuint64 handle);
QGLAPI void (APIENTRYP qglMakeTextureHandleNonResidentARB)(GLuint64 handle);
QGLAPI void (APIENTRYP qglUniformHandleui64ARB)(GLint location, GLuint64 value);

// GL 4.1
QGLAPI void (APIENTRYP qglClearDepthf)(GLfloat d);
QGLAPI void (APIENTRYP qglDepthRangef)(GLfloat n, GLfloat f);
QGLAPI void (APIENTRYP qglGetProgramBinary)(GLuint program, GLsizei bufSize, GLsizei *length, GLenum *binaryFormat, void *binary);
QGLAPI void (APIENTRYP qglProgramBinary)(GLuint program, GLenum binaryFormat, const void *binary, GLsizei length);
QGLAPI void (APIENTRYP qglProgramParameteri)(GLuint program, GLenum pname, GLint value);

// GL_KHR_parallel_shader_compile
QGLAPI void (APIENTRYP qglMaxShaderCompilerThreadsKHR)(GLuint count);

// GL 4.3
QGLAPI void (APIENTRYP qglDebugMessageCallback)(GLDEBUGPROC callback, const void *userParam);
QGLAPI void (APIENTRYP qglDebugMessageControl)(GLenum source, GLenum type, GLenum severity, GLsizei count, const GLuint *ids, GLboolean enabled);
QGLAPI void (APIENTRYP qglPushDebugGroup)(GLenum source, GLuint id, GLsizei length, const GLchar *message);
QGLAPI void (APIENTRYP qglPopDebugGroup)(void);
QGLAPI void (APIENTRYP qglDispatchCompute)(GLuint num_groups_x, GLuint num_groups_y, GLuint num_groups_z);
QGLAPI void (APIENTRYP qglMemoryBarrier)(GLbitfield barriers);

// GL 4.4
QGLAPI void (APIENTRYP qglBindTextures)(GLuint first, GLsizei count, const GLuint *textures);
QGLAPI void (APIENTRYP qglBufferStorage)(GLenum target, GLsizeiptr size, const void *data, GLbitfield flags);

// GL 4.5
QGLAPI void (APIENTRYP qglBindTextureUnit)(GLuint unit, GLuint texture);
QGLAPI void (APIENTRYP qglReadnPixels)(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, GLsizei bufSize, void *data);

// GL_ARB_fragment_program
QGLAPI void (APIENTRYP qglBindProgramARB)(GLenum target, GLuint program);
QGLAPI void (APIENTRYP qglDeleteProgramsARB)(GLsizei n, const GLuint *programs);
QGLAPI void (APIENTRYP qglGenProgramsARB)(GLsizei n, GLuint *programs);
QGLAPI void (APIENTRYP qglProgramLocalParameter4fvARB)(GLenum target, GLuint index, const GLfloat *params);
QGLAPI void (APIENTRYP qglProgramStringARB)(GLenum target, GLenum format, GLsizei len, const void *string);

// GL_EXT_compiled_vertex_array
QGLAPI void (APIENTRYP qglLockArraysEXT)(GLint first, GLsizei count);
QGLAPI void (APIENTRYP qglUnlockArraysEXT)(void);

bool QGL_Init(void);
void QGL_Shutdown(void);
