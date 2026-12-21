/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

SKM1 skeletal model format definitions and baker, based on the GPL-2.0-or-later
SKM1 format from Victor Luchits (QFusion) and Digital Paint: Paintball 2.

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

#define SKM_IDENT           MakeLittleLong('S', 'K', 'M', '1')
#define SKM_MODELTYPE       2u
#define SKM_MAX_NAME        64
#define SKM_MAX_MESHES      32u
#define SKM_MAX_FRAMES      4096u
#define SKM_MAX_TRIS        32768u
#define SKM_MAX_VERTS       16384u
#define SKM_MAX_BONES       256u
#define SKM_MAX_VERT_BONES  32u
#define SKM_MAX_FILESIZE    (16u * 1024u * 1024u)
#define SKM_MAX_BAKED_SKINS 16u

typedef struct {
    uint32_t    ident;
    uint32_t    type;
    uint32_t    filesize;
    uint32_t    num_bones;
    uint32_t    num_meshes;
    uint32_t    ofs_meshes;
} dskmheader_t;

typedef struct {
    char        shadername[SKM_MAX_NAME];
    char        meshname[SKM_MAX_NAME];
    uint32_t    num_verts;
    uint32_t    num_tris;
    uint32_t    num_references;
    uint32_t    ofs_verts;
    uint32_t    ofs_texcoords;
    uint32_t    ofs_indices;
    uint32_t    ofs_references;
} dskmmesh_t;

typedef struct {
    float       origin[3];
    float       influence;
    float       normal[3];
    uint32_t    bonenum;
} dskmbonevert_t;

typedef struct {
    float       st[2];
} dskmcoord_t;

typedef struct {
    uint32_t    ident;
    uint32_t    type;
    uint32_t    filesize;
    uint32_t    num_bones;
    uint32_t    num_frames;
    uint32_t    ofs_bones;
    uint32_t    ofs_frames;
} dskpheader_t;

typedef struct {
    char        name[SKM_MAX_NAME];
    int32_t     parent;
    uint32_t    flags;
} dskpbone_t;

typedef struct {
    float       quat[4];
    float       origin[3];
} dskpbonepose_t;

typedef struct {
    char        name[SKM_MAX_NAME];
    uint32_t    ofs_bonepositions;
} dskpframe_t;

typedef struct skm_baked_mesh_s {
    char        name[SKM_MAX_NAME];
    char        shadername[SKM_MAX_NAME];
    uint32_t    num_verts;
    uint32_t    num_tris;
    uint32_t    num_skins;
    char        skin_names[SKM_MAX_BAKED_SKINS][MAX_QPATH];
    vec2_t      *tcoords;    /* [num_verts] */
    uint32_t    *indices;    /* [num_tris * 3] */
    vec3_t      *positions;  /* [num_frames * num_verts] */
    vec3_t      *normals;    /* [num_frames * num_verts] */
} skm_baked_mesh_t;

typedef struct skm_baked_s {
    uint32_t            num_frames;
    uint32_t            num_meshes;
    vec3_t              *frame_mins;    /* [num_frames] */
    vec3_t              *frame_maxs;    /* [num_frames] */
    float               *frame_radius;  /* [num_frames] */
    skm_baked_mesh_t    *meshes;        /* [num_meshes] */
} skm_baked_t;

/* Pure buffer-to-buffer SKM1 + SKP baker (no VFS dependency; unit-testable). */
int SKM_BakeFromBuffers(const char *model_name,
                        const void *skm_data, size_t skm_len,
                        const void *skp_data, size_t skp_len,
                        skm_baked_t *out);

/* Free all heap allocations owned by baked. */
void SKM_FreeBaked(skm_baked_t *baked);

/* Map Paintball 2 team skin names (pb2r/pb2b/pb2p/pb2y) to slot 0..3, or -1. */
int SKM_Paintball2TeamSkinIndex(const char *skin_name);

/* Resolve Paintball 2 hr4/ high-res sibling path into dst. Returns false if N/A. */
bool Paintball2_BuildHr4Path(const char *normalized_path, char *dst, size_t dst_size);

/* Apply Paintball 2 logical display dimensions (from scripts/hud.txt & gl_image.c). */
bool Paintball2_OverrideLogicalDimensions(const char *normalized_path, int *width, int *height);

/* Apply a Quake 3 / Paintball 2 .skin text buffer ("shader,image" lines) to all matching meshes. */
bool SKM_ApplySkinBuffer(const char *skin_text, uint32_t skin_slot, skm_baked_t *baked);

#ifndef FNTECH2_SKM_NO_VFS
/* Load companion .cfg/.skp and skin maps from VFS and bake all frames. */
int SKM_LoadBaked(const char *skm_path, const void *skm_data, size_t skm_len,
                  skm_baked_t *out);
#endif

#ifdef __cplusplus
}
#endif
