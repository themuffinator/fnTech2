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
 * Exact C ABI mirror of fnTech2's inc/refresh/refresh.h UI & Mesh3D entry points
 * for src/ufoai/client/renderer/r_fntech2.cpp (avoids include-path shadowing of
 * shared/shared.h between inc/ and src/ufoai/).
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

extern "C" {

typedef int qhandle_t;
typedef uint8_t fntech2_byte_t;

typedef struct {
    int left, right, top, bottom;
} clipRect_t;

typedef enum {
    IF_NONE             = 0,
    IF_PERMANENT        = (1u << 0),
    IF_TRANSPARENT      = (1u << 1),
    IF_PALETTED         = (1u << 2),
    IF_UPSCALED         = (1u << 3),
    IF_SCRAP            = (1u << 4),
    IF_TURBULENT        = (1u << 5),
    IF_REPEAT           = (1u << 6),
    IF_NEAREST          = (1u << 7),
    IF_OPAQUE           = (1u << 8),
    IF_DEFAULT_FLARE    = (1u << 9),
    IF_CUBEMAP          = (1u << 10),
    IF_CLASSIC_SKY      = (1u << 11),
    IF_SPECIAL          = (1u << 12),
    IF_SRGB             = (1u << 13),
    IF_FAKE_EMISSIVE    = (1u << 14),
    IF_EXACT            = (1u << 15),
    IF_OPTIONAL         = (1u << 16),
    IF_KEEP_EXTENSION   = (1u << 17),
    IF_NO_COLOR_ADJUST  = (1u << 22),
    IF_NOSCRAP          = (1u << 23),
    IF_LINEAR           = (1u << 24),
} imageflags_t;

typedef enum {
    IT_PIC,
    IT_FONT,
    IT_SKIN,
    IT_SPRITE,
    IT_WALL,
    IT_SKY,
    IT_MAX
} imagetype_t;

qhandle_t R_RegisterRawImage(const char *name, int width, int height, fntech2_byte_t *pic,
                             imagetype_t type, imageflags_t flags);
void      R_UnregisterImage(qhandle_t handle);
bool      R_UpdateImageRGBA(qhandle_t handle, int width, int height, const fntech2_byte_t *pic);

typedef struct {
    float       pos[2];
    float       uv[2];
    uint32_t    rgba;
} r_ui_vertex_t;

typedef enum {
    R_UI_BLEND_ALPHA  = 0,
    R_UI_BLEND_PREMUL = 1,
    R_UI_BLEND_ADD    = 2,
} r_ui_blend_t;

typedef struct {
    uint32_t    handle;
} r_ui_geom_t;

void R_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                       const uint32_t *indices, uint32_t num_indices,
                       float tx, float ty, const float *transform_4x4,
                       qhandle_t texture, r_ui_blend_t blend,
                       const clipRect_t *scissor_px);

typedef struct {
    float       pos[3];
    float       normal[3];
    float       uv[2];
    float       lm_uv[2];
    uint32_t    rgba;
} r_mesh3d_vertex_t;

typedef enum {
    R_M3D_NONE         = 0,
    R_M3D_DEPTH_TEST   = (1u << 0),
    R_M3D_DEPTH_WRITE  = (1u << 1),
    R_M3D_CULL_BACK    = (1u << 2),
    R_M3D_CULL_FRONT   = (1u << 3),
    R_M3D_BLEND_ALPHA  = (1u << 4),
    R_M3D_BLEND_ADD    = (1u << 5),
    R_M3D_BLEND_FILTER = (1u << 6),
    R_M3D_LIGHTMAP     = (1u << 7),
    R_M3D_LIT          = (1u << 8),
    R_M3D_ALPHA_TEST   = (1u << 9),
    R_M3D_LINES        = (1u << 10),
    R_M3D_DOUBLE_LIGHT = (1u << 11),
    R_M3D_SECOND_ALPHA = (1u << 12),
} r_mesh3d_flags_t;

typedef struct {
    int         x, y, width, height;
    float       proj_matrix[16];
    float       view_matrix[16];
    float       light_dir[3];
    float       ambient_rgb[3];
    float       diffuse_rgb[3];
    bool        clear_color;
    bool        clear_depth;
    float       clear_rgba[4];
    bool        enable_scissor;
    clipRect_t  scissor_px;
} r_mesh3d_view_t;

typedef struct {
    uint32_t    handle;
} r_mesh3d_geom_t;

void            R_Mesh3D_BeginView(const r_mesh3d_view_t *view);
r_mesh3d_geom_t R_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                 const uint32_t *indices, uint32_t num_indices);
void            R_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                                      qhandle_t texture, qhandle_t lightmap,
                                      uint32_t flags, const float color[4]);
void            R_Mesh3D_Release(r_mesh3d_geom_t geom);
void            R_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                       const uint32_t *indices, uint32_t num_indices,
                                       const float *model_mat4, qhandle_t texture,
                                       qhandle_t lightmap, uint32_t flags,
                                       const float color[4]);
void            R_Mesh3D_EndView(void);

bool            R_EnhancedFX_IsEnabled(void);
bool            R_EnhancedFX_GoreEnabled(void);

} // extern "C"
