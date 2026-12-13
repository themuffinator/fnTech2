/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime MDX (IDPX v4) multi-subobject model format
definitions, baker, and per-subobject bounding-box loader.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MDX_IDENT               MakeLittleLong('I', 'D', 'P', 'X')
#define MDX_VERSION             4u

#define MDX_MAX_SUBOBJECTS      8u
#define MDX_MAX_FRAMES          2048u
#define MDX_MAX_VERTS           4096u
#define MDX_MAX_TRIS            8192u
#define MDX_MAX_SKINS           32u
#define MDX_MAX_SKINNAME        64u
#define MDX_MAX_GLCMDS          262144u

typedef struct {
    uint8_t     v[3];
    uint8_t     lightnormalindex;
} dmdxtrivertx_t;

typedef struct {
    float           scale[3];
    float           translate[3];
    char            name[16];
    dmdxtrivertx_t  verts[1];
} dmdxframe_t;

#define MDX_FRAME_HEADER_SIZE   (sizeof(float) * 6u + 16u)

typedef struct {
    uint32_t    ident;
    uint32_t    version;

    uint32_t    skinwidth;
    uint32_t    skinheight;
    uint32_t    framesize;

    uint32_t    num_skins;
    uint32_t    num_xyz;
    uint32_t    num_tris;
    uint32_t    num_glcmds;
    uint32_t    num_frames;
    uint32_t    num_sfx_defines;
    uint32_t    num_sfx_entries;
    uint32_t    num_subobjects;

    uint32_t    ofs_skins;
    uint32_t    ofs_tris;
    uint32_t    ofs_frames;
    uint32_t    ofs_glcmds;
    uint32_t    ofs_vertex_info;
    uint32_t    ofs_sfx_defines;
    uint32_t    ofs_sfx_entries;
    uint32_t    ofs_bbox_frames;
    uint32_t    ofs_dummy_end;
    uint32_t    ofs_end;
} dmdxheader_t;

typedef struct {
    vec3_t      mins;
    vec3_t      maxs;
} mdx_frame_bbox_t;

#ifndef __cplusplus
_Static_assert(sizeof(dmdxheader_t) == 23u * 4u, "dmdxheader_t must be 92 bytes");
_Static_assert(sizeof(dmdxtrivertx_t) == 4u, "dmdxtrivertx_t must be 4 bytes");
_Static_assert(sizeof(mdx_frame_bbox_t) == 24u, "mdx_frame_bbox_t must be 24 bytes");
#endif

typedef struct {
    vec3_t      scale;
    vec3_t      translate;
    vec3_t      mins;
    vec3_t      maxs;
    float       radius;
    char        name[16];
} mdx_baked_frame_t;

typedef struct {
    uint32_t        num_verts;
    uint32_t        num_tris;
    vec2_t          *tcoords;       /* [num_verts] */
    uint16_t        *indices;       /* [num_tris * 3] */
    dmdxtrivertx_t  *frame_verts;   /* [num_frames * num_verts] */
} mdx_baked_mesh_t;

typedef struct {
    uint32_t            num_frames;
    uint32_t            num_subobjects;
    uint32_t            num_skins;
    char                skin_names[MDX_MAX_SKINS][MAX_QPATH];
    mdx_baked_frame_t   *frames;    /* [num_frames] */
    mdx_baked_mesh_t    *meshes;    /* [num_subobjects] */
} mdx_baked_t;

typedef struct {
    uint32_t            num_frames;
    uint32_t            num_subobjects;
    mdx_frame_bbox_t    *bboxes;    /* [subobj * num_frames + frame] */
} mdx_object_bounds_t;

/* Pure buffer-to-buffer MDX (IDPX v4) parser and per-subobject mesh baker. */
int MDX_BakeFromBuffer(const char *model_name,
                       const void *rawdata, size_t length,
                       mdx_baked_t *out);
void MDX_FreeBaked(mdx_baked_t *baked);

/* Pure buffer-to-buffer loader for per-subobject per-frame hit/gib bounds. */
int MDX_LoadObjectBoundsFromBuffer(const void *rawdata, size_t length,
                                   mdx_object_bounds_t *out);
void MDX_FreeObjectBounds(mdx_object_bounds_t *bounds);

#ifdef __cplusplus
}
#endif
