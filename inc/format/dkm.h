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

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DKM_IDENT               MakeLittleLong('D', 'K', 'M', 'D')
#define DKM_VERSION_1           1u
#define DKM_VERSION_2           2u

#define DKM_HEADER_SIZE_MIN     80u
#define DKM_HEADER_SIZE_SEQ     88u
#define DKM_SKIN_NAME_LEN       64u
#define DKM_FRAME_NAME_LEN      16u
#define DKM_SURFACE_NAME_LEN    32u
#define DKM_SURFACE_SIZE        52u
#define DKM_SEQUENCE_NAME_LEN   16u
#define DKM_SEQUENCE_SIZE       24u
#define DKM_TRIANGLE_SIZE       16u

#define DKM_MAX_MESHES          64u
#define DKM_MAX_FRAMES          4096u
#define DKM_MAX_VERTS           16384u
#define DKM_MAX_TRIS            32768u
#define DKM_MAX_SKINS           64u
#define DKM_MAX_SURFACES        64u
#define DKM_MAX_SEQUENCES       256u

#define DKM_SRF_NODRAW          0x00000001u
#define DKM_SRF_TRANS33         0x00000002u
#define DKM_SRF_TRANS66         0x00000004u
#define DKM_SRF_ALPHA           0x00000008u
#define DKM_SRF_GLOW            0x00000010u
#define DKM_SRF_HARDPOINT       0x00000020u

typedef struct dkm_sequence_s {
    char        name[DKM_SEQUENCE_NAME_LEN + 1];
    int32_t     first_frame;
    int32_t     last_frame;
} dkm_sequence_t;

typedef struct dkm_baked_mesh_s {
    char        name[DKM_SURFACE_NAME_LEN + 1];
    uint32_t    flags;
    uint32_t    num_verts;
    uint32_t    num_tris;
    uint32_t    num_skins;
    char        skin_names[DKM_MAX_SKINS][MAX_QPATH];
    vec2_t      *tcoords;       /* [num_verts] */
    uint32_t    *indices;       /* [num_tris * 3] */
    vec3_t      *positions;     /* [num_frames * num_verts] */
    vec3_t      *normals;       /* [num_frames * num_verts] */
} dkm_baked_mesh_t;

typedef struct dkm_baked_s {
    uint32_t            version;
    uint32_t            num_frames;
    uint32_t            num_meshes;
    uint32_t            num_sequences;
    vec3_t              *frame_mins;    /* [num_frames] */
    vec3_t              *frame_maxs;    /* [num_frames] */
    float               *frame_radius;  /* [num_frames] */
    dkm_sequence_t      *sequences;     /* [num_sequences] */
    dkm_baked_mesh_t    *meshes;        /* [num_meshes] */
} dkm_baked_t;

/*
 * Pure buffer-to-buffer DKM v1/v2 multi-surface baker (no VFS dependency).
 * Decodes full 11-10-11 bit v2 vertex precision and splits geometry cleanly
 * per (surfaceIndex, skinIndex), omitting hardpoint (hp_* / hr_*) surfaces.
 */
int DKM_BakeFromBuffer(const char *model_name,
                       const void *raw_data, size_t raw_len,
                       dkm_baked_t *out);

void DKM_FreeBaked(dkm_baked_t *baked);

/*
 * Query a named animation sequence from a raw DKM buffer (first checks the
 * embedded sequence table, then falls back to frame-name prefix scanning).
 */
bool DKM_FindSequenceInBuffer(const void *raw_data, size_t raw_len,
                              const char *prefix,
                              int *out_first, int *out_last);

/*
 * Resolve a DKM skin path against the mounted VFS (handling Daikatana's
 * common .bmp -> .wal / .tga / .pcx / .png extension remapping).
 */
#ifndef FNTECH2_DKM_NO_VFS
void DKM_ResolveSkinPath(const char *model_path, const char *raw_skin,
                         char *out_path, size_t out_size);
int DKM_LoadBaked(const char *model_path, const void *raw_data, size_t raw_len,
                  dkm_baked_t *out);
#endif

#ifdef __cplusplus
}
#endif
