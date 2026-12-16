/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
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

#ifdef __cplusplus
extern "C" {
#endif

#define Q1_MDL_IDENT        MakeLittleLong('I', 'D', 'P', 'O')
#define Q1_MDL_VERSION      6
#define Q1_SPR_IDENT        MakeLittleLong('I', 'D', 'S', 'P')
#define Q1_SPR_VERSION      1

/* Quake 1 MDL model flags (stored in mdl_t::flags) */
#define Q1_MF_ROCKET        1
#define Q1_MF_GRENADE       2
#define Q1_MF_GIB           4
#define Q1_MF_ROTATE        8
#define Q1_MF_TRACER        16
#define Q1_MF_ZOMGIB        32
#define Q1_MF_TRACER2       64
#define Q1_MF_TRACER3       128
#define Q1_MF_HOLEY         0x4000

typedef struct {
    int         width;
    int         height;
    byte        *rgba;          // width * height * 4
    byte        *glow_rgba;     // width * height * 4 (NULL if no fullbright pixels)
    bool        transparent;
} q1_baked_skin_t;

typedef struct {
    uint32_t        num_verts;
    uint32_t        num_tris;
    uint32_t        num_skins;
    vec3_t          *positions;     // [num_frames * num_verts]
    vec3_t          *normals;       // [num_frames * num_verts]
    vec2_t          *tcoords;       // [num_verts]
    uint32_t        *indices;       // [num_tris * 3]
    q1_baked_skin_t *skins;         // [num_skins]
} q1_baked_mesh_t;

typedef struct {
    uint32_t        num_frames;
    uint32_t        num_meshes;
    int             mdl_flags;
    q1_baked_mesh_t *meshes;
    vec3_t          *frame_mins;    // [num_frames]
    vec3_t          *frame_maxs;    // [num_frames]
    float           *frame_radius;  // [num_frames]
} q1_baked_alias_t;

typedef struct {
    int         width;
    int         height;
    int         origin_x;
    int         origin_y;
    byte        *rgba;          // width * height * 4
} q1_baked_spr_frame_t;

typedef struct {
    int                     spr_type;
    uint32_t                num_frames;
    q1_baked_spr_frame_t    *frames;
} q1_baked_spr_t;

/* Parse Quake 1 MDL (IDPO v6) into baked alias meshes/frames/skins. */
int Q1_LoadBakedMDL(const char *path, const byte *raw, size_t len, q1_baked_alias_t *out);

/* Parse standalone Quake 1 item BSP (e.g. maps/b_bh25.bsp) into baked multi-mesh alias. */
int Q1_LoadBakedBSPItem(const char *path, const byte *raw, size_t len, q1_baked_alias_t *out);

void Q1_FreeBakedAlias(q1_baked_alias_t *baked);

/* Parse Quake 1 SPR (IDSP v1) into baked sprite frames. */
int Q1_LoadBakedSPR(const char *path, const byte *raw, size_t len, q1_baked_spr_t *out);
void Q1_FreeBakedSPR(q1_baked_spr_t *spr);

/* Model metadata registry (frame groups, skin groups, flags, player skin). */
void Q1_ModelMeta_Clear(void);
int Q1_ModelMeta_Flags(const char *model_name);
int Q1_ModelMeta_ResolveFrame(const char *model_name, int pose, float time);
int Q1_ModelMeta_ResolveSkin(const char *model_name, int skin, float time);
bool Q1_ModelMeta_HasWeaponSubmeshes(const char *model_name, int *out_gun_mesh, int *out_axe_mesh);
bool Q1_ModelMeta_IsAxeFrame(const char *model_name, int flat_frame);
bool Q1_ModelMeta_IsDeathFrame(const char *model_name, int flat_frame);
bool Q1_ModelMeta_GetMuzzleTip(const char *model_name, vec3_t out_tip);

/* Build color-translated RGBA32 skin for any cached Q1 MDL and skin index (#57, #71). */
bool Q1_BuildTranslatedModelSkin(const char *model_name, int skin_index,
                                 int top_color, int bottom_color,
                                 int *out_w, int *out_h,
                                 byte **out_rgba, bool *out_transparent);

/* Build color-translated RGBA32 skin for progs/player.mdl skin 0 (caller frees via Z_Free). */
bool Q1_BuildTranslatedPlayerSkin(int top_color, int bottom_color,
                                  int *out_w, int *out_h, byte **out_rgba);

#ifdef __cplusplus
}
#endif
