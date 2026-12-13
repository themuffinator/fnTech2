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

#define ANOX_MD2_VERSION       15u
#define ANOX_MD2_HEADER_SIZE   96u
#define ANOX_MDA_IDENT         MakeLittleLong('M', 'D', 'A', '1')
#define ANOX_MDA_MAX_SKINS     16u

typedef struct {
    char     map_path[MAX_QPATH];
    bool     alpha_test;
    bool     additive;
    bool     no_cull;
} anox_mda_skin_t;

typedef struct {
    char            basemodel[MAX_QPATH];
    int             headtri[3];
    bool            has_headtri;
    uint32_t        num_skins;
    anox_mda_skin_t skins[ANOX_MDA_MAX_SKINS];
} anox_mda_desc_t;

typedef struct {
    uint32_t  num_verts;
    uint32_t  num_tris;
    uint32_t  num_skins;
    char     (*skin_names)[MAX_QPATH];
    vec3_t   *positions; /* num_frames * num_verts */
    vec3_t   *normals;   /* num_frames * num_verts */
    vec2_t   *tcoords;   /* num_verts */
    uint32_t *indices;   /* num_tris * 3 */
    bool      alpha_test;
    bool      additive;
    bool      no_cull;
} anox_baked_mesh_t;

typedef struct {
    uint32_t           num_frames;
    uint32_t           num_meshes;
    vec3_t            *frame_mins;
    vec3_t            *frame_maxs;
    float             *frame_radius;
    anox_baked_mesh_t *meshes;
} anox_baked_model_t;

typedef struct {
    int total_frames;
    int idle_first, idle_count;
    int walk_first, walk_count;
    int run_first, run_count;
    int attack_first, attack_count;
} anox_anim_ranges_t;

/* Resolve an Anachronox model skin reference (often with .bmp or no extension)
 * to an existing VFS path (.atd, .tga, .png, .pcx, .bmp) when possible. */
void Anox_ResolveModelSkinPath(const char *raw_skin, const char *model_path,
                               char *out, size_t out_size);

/* Parse MDA1 text header/profile/skin passes (stops before $ANIP/$BONE/$MRPH). */
bool Anox_ParseMDA(const char *text, size_t len, anox_mda_desc_t *out);

/* Load and bake an Anachronox MD2 v15 model (ver_hi 0/1/2 + multi-surface glcmds). */
int Anox_LoadMD2Baked(const char *model_path, const void *raw, size_t len,
                      anox_baked_model_t *out);

/* Load an MDA1 model definition, its referenced MD2 v15 basemodel via VFS, and
 * apply the primary profile's per-surface skin overrides. */
int Anox_LoadMDABaked(const char *mda_path, const void *raw, size_t len,
                      anox_baked_model_t *out);

void Anox_FreeBakedModel(anox_baked_model_t *baked);

/* Scan frame names inside raw MD2 v15 data to locate idle/walk/run/attack ranges. */
bool Anox_ScanMD2AnimRanges(const void *raw, size_t len, anox_anim_ranges_t *out);

#ifdef __cplusplus
}
#endif
