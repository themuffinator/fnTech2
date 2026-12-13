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

/*
 * Clean-room format definitions for Ritual Entertainment's SiN (1998) /
 * SiN Gold and SiN Reloaded asset containers (.sin SPAK/SRPK, RBSP v1,
 * .swl textures, .sbm/.sam/.def models, .spr text sprites, .mus soundtracks).
 */

/* Archive magic numbers */
#define SIN_SPAK_IDENT      MakeLittleLong('S', 'P', 'A', 'K')
#define SIN_SRPK_IDENT      MakeLittleLong('S', 'R', 'P', 'K')

#define SIN_SPAK_NAME_LEN   120
#define SIN_SPAK_ENTRY_SIZE 128
#define SIN_SRPK_HEADER_SIZE 32
#define SIN_SRPK_ENTRY_SIZE 16
#define SIN_MAX_PACK_FILES  65536u

typedef struct sin_spak_header_s {
    uint32_t    ident;
    uint32_t    dirofs;
    uint32_t    dirlen;
} sin_spak_header_t;

typedef struct sin_spak_entry_s {
    char        name[SIN_SPAK_NAME_LEN];
    uint32_t    filepos;
    uint32_t    filelen;
} sin_spak_entry_t;

/* RBSP v1 map format */
#define SIN_RBSP_IDENT          MakeLittleLong('R', 'B', 'S', 'P')
#define SIN_RBSP_VERSION        1
#define SIN_BSP_HEADER_LUMPS    20
#define SIN_BSP_LUMP_LIGHTINFO  19

#define SIN_BSP_TEXINFO_SIZE    180
#define SIN_BSP_FACE_SIZE       36
#define SIN_BSP_BRUSHSIDE_SIZE  8
#define SIN_BSP_LIGHTINFO_SIZE  60
#define SIN_BSP_MAX_LIGHTMAPS   16

/* SiN surface flags (RBSP texinfo & SWL) */
#define SIN_SURF_LIGHT          0x00000001u
#define SIN_SURF_SLICK          0x00000002u
#define SIN_SURF_SKY            0x00000004u
#define SIN_SURF_WARP           0x00000008u
#define SIN_SURF_NONLIT         0x00000010u
#define SIN_SURF_NOFILTER       0x00000020u
#define SIN_SURF_CONVEYOR       0x00000040u
#define SIN_SURF_NODRAW         0x00000080u
#define SIN_SURF_WAVY           0x00000400u
#define SIN_SURF_RICOCHET       0x00000800u
#define SIN_SURF_PRELIT         0x00001000u
#define SIN_SURF_CONSOLE        0x00004000u
#define SIN_SURF_HARDWAREONLY   0x00010000u
#define SIN_SURF_DAMAGE         0x00020000u
#define SIN_SURF_WEAK           0x00040000u
#define SIN_SURF_NORMAL         0x00080000u
#define SIN_SURF_ADD            0x00100000u
#define SIN_SURF_ENVMAPPED      0x00200000u
#define SIN_SURF_RANDOMANIMATE  0x00400000u
#define SIN_SURF_ANIMATE        0x00800000u
#define SIN_SURF_RNDTIME        0x01000000u
#define SIN_SURF_TRANSLATE      0x02000000u
#define SIN_SURF_NOMERGE        0x04000000u

/* SiN SWL texture format */
#define SIN_SWL_HEADER_SIZE     1236
#define SIN_SWL_NAME_LEN        64
#define SIN_SWL_MIPLEVELS       4
#define SIN_SWL_PALETTE_OFS     72
#define SIN_SWL_PALCRC_OFS      1096
#define SIN_SWL_OFFSETS_OFS     1100
#define SIN_SWL_ANIMNAME_OFS    1116
#define SIN_SWL_PROPS_OFS       1180
#define SIN_SWL_FLAG_MASKED     0x00000002u

typedef struct sin_swl_info_s {
    char        name[SIN_SWL_NAME_LEN];
    char        animname[SIN_SWL_NAME_LEN];
    uint32_t    width;
    uint32_t    height;
    uint32_t    offsets[SIN_SWL_MIPLEVELS];
    uint32_t    flags;
    uint32_t    contents;
    uint32_t    value;
    float       animtime;
    float       nonlit;
    float       translucence;
    float       friction;
    float       restitution;
    float       trans_mag;
    vec3_t      color;
    bool        has_alpha;
} sin_swl_info_t;

/* Decode SWL header (no pixel allocation). Returns true on valid header. */
bool Sin_ParseSWLHeader(const byte *rawdata, size_t rawlen, sin_swl_info_t *out_info);

/* Decode SWL mip0 into newly allocated RGBA (width*height*4) buffer via Z_Malloc.
 * Caller frees *out_rgba with Z_Free. Returns true on success. */
bool Sin_DecodeSWL(const byte *rawdata, size_t rawlen, sin_swl_info_t *out_info, byte **out_rgba);

/* Read SWL logical width/height from VFS (for HD .dds/.tga override scaling). */
bool Sin_GetSWLDimensions(const char *path_or_stem, int *out_width, int *out_height);

/* Check if a raw buffer begins with RBSP v1 magic/version. */
bool BSP_IsSiNHeader(const byte *buf, size_t len);

/* Load a SiN RBSP v1 map into fnTech2's bsp_t representation. */
struct bsp_s;
int BSP_LoadSiN(const char *name, const byte *buf, size_t filelen, struct bsp_s **bsp_p);

/*
 * SiN SBM (base mesh) + SAM (vertex animation) + SDEF (.def script) + SPRT (.spr)
 */
#define SIN_SBM_IDENT           MakeLittleLong('S', 'B', 'M', ' ')
#define SIN_SBM_VERSION         1
#define SIN_SBM_HEADER_SIZE     28
#define SIN_SBM_GROUP_SIZE      24
#define SIN_SBM_TRI_SIZE        16

#define SIN_SDEF_IDENT          MakeLittleLong('S', 'D', 'E', 'F')
#define SIN_SPRT_IDENT          MakeLittleLong('S', 'P', 'R', 'T')

#define SIN_SAM_IDENT           MakeLittleLong('S', 'A', 'M', ' ')
#define SIN_SAM_VERSION         1
#define SIN_SAM_HEADER_SIZE     128
#define SIN_SAM_FRAME_SIZE      44

#define SIN_MAX_MODEL_GROUPS    24
#define SIN_MAX_MODEL_SKINS     32
#define SIN_MAX_MODEL_ANIMS     256
#define SIN_MAX_MODEL_BONES     64
#define SIN_MAX_MODEL_ALIASES   256
#define SIN_MAX_FRAME_CMDS      128
#define SIN_MAX_CMD_ARGS        32

typedef struct sin_baked_mesh_s {
    int         group_id;
    char        group_name[64];
    int         group_flags;
    float       damage_multiplier;
    int         num_verts;
    int         num_tris;
    int         num_indices;
    uint16_t    *indices;       /* num_indices = num_tris * 3 */
    float       *texcoords;     /* num_verts * 2 (u, v) */
    uint16_t    *vert_map;      /* num_verts -> index in SBM xyz [0..num_xyz-1] */
    uint16_t    *raw_tris_xyz;  /* num_tris * 3 raw SBM xyz indices (for bones/fulltrace) */
} sin_baked_mesh_t;

typedef struct sin_baked_frame_s {
    vec3_t      delta;
    float       time;
    vec3_t      scale;
    vec3_t      translate;
    vec3_t      mins;
    vec3_t      maxs;
    float       radius;
    byte        *packed_verts;  /* num_xyz * 4 bytes: x, y, z, normal_idx */
} sin_baked_frame_t;

typedef struct sin_baked_anim_s {
    char        name[64];
    char        sam_path[MAX_QPATH];
    int         first_frame;
    int         num_frames;
    float       total_time;
    vec3_t      delta;
} sin_baked_anim_t;

typedef struct sin_baked_skin_s {
    char        name[64];
    char        path[MAX_QPATH];
} sin_baked_skin_t;

typedef struct sin_baked_bone_s {
    char        name[64];
    char        group_name[64];
    int         group_index;
    int         tri_num;
    vec3_t      orientation;
} sin_baked_bone_t;

typedef struct sin_baked_alias_s {
    char        alias[64];
    char        target[MAX_QPATH];
    float       weight;
    bool        is_server;
} sin_baked_alias_t;

typedef struct sin_baked_cmd_s {
    int         anim_index;     /* -1 for !init commands */
    int         frame_index;    /* -1 for !init / every-frame */
    bool        is_server;
    int         num_args;
    char        *args[SIN_MAX_CMD_ARGS];
} sin_baked_cmd_t;

typedef struct sin_baked_model_s {
    char                name[MAX_QPATH];
    char                base_path[MAX_QPATH];
    char                sbm_path[MAX_QPATH];
    float               scale;
    vec3_t              origin;
    vec3_t              mins;
    vec3_t              maxs;
    float               radius;

    int                 num_xyz;
    int                 num_groups;
    sin_baked_mesh_t    *groups;

    int                 num_anims;
    sin_baked_anim_t    *anims;

    int                 num_frames;
    sin_baked_frame_t   *frames;

    int                 num_skins;
    sin_baked_skin_t    *skins;

    int                 num_bones;
    sin_baked_bone_t    *bones;

    int                 num_aliases;
    sin_baked_alias_t   *aliases;

    int                 num_cmds;
    sin_baked_cmd_t     *cmds;
} sin_baked_model_t;

/* Resolve a bare SiN model name ("mine.def") to a VFS path ("models/mine.def"). */
void Sin_ResolveModelPath(const char *name, char *out, size_t out_size);

/* Resolve a bare SiN sprite name ("bloodsplat.spr") to "sprites/bloodsplat.spr". */
void Sin_ResolveSpritePath(const char *name, char *out, size_t out_size);

/* Parse a standalone .sbm + optional .sam or full .def model from VFS. */
bool Sin_LoadBakedModel(const char *path, sin_baked_model_t **out_model);
bool Sin_LoadBakedModelFromMemory(const char *path, const byte *raw, size_t len, sin_baked_model_t **out_model);
void Sin_FreeBakedModel(sin_baked_model_t *model);

/* Compute decoded vertex position and normal for a baked model frame. */
void Sin_EvaluateVertex(const sin_baked_model_t *model, int frame_idx, int xyz_idx,
                        vec3_t out_pos, vec3_t out_normal);

/* Compute bone triangle transform matrix and position in model space. */
bool Sin_ComputeBoneTransform(const sin_baked_model_t *model, int group_idx, int tri_num,
                              const vec3_t orientation, int anim, int frame, float scale,
                              vec3_t out_trans[3], vec3_t out_pos);

/*
 * SiN SPRT text sprite descriptor
 */
#define SIN_SPRITE_MAX_FRAMES   128

typedef struct sin_sprite_data_s {
    char        path[MAX_QPATH];
    float       scale;
    int         type;           /* 0=vp_parallel, 1=parallel_oriented, 2=oriented */
    bool        glow;
    bool        decal;
    bool        worldlit;
    int         num_frames;
    char        frames[SIN_SPRITE_MAX_FRAMES][MAX_QPATH];
} sin_sprite_data_t;

bool Sin_ParseSpriteText(const byte *raw, size_t len, sin_sprite_data_t *out_sprite);

/*
 * SiN MUS dynamic soundtrack descriptor
 */
#define SIN_MUSIC_MAX_MOODS     16

typedef struct sin_music_track_s {
    char        path[MAX_QPATH];
    bool        loop;
    bool        interrupt;
    bool        restart;
    float       volume;
} sin_music_track_t;

typedef struct sin_music_script_s {
    char                base_path[MAX_QPATH];
    sin_music_track_t   moods[SIN_MUSIC_MAX_MOODS];
} sin_music_script_t;

bool Sin_ParseMusicScript(const char *text, size_t len, sin_music_script_t *out_script);
bool Sin_LoadMusicScript(const char *soundtrack_name, sin_music_script_t *out_script);
int  Sin_MusicMoodFromName(const char *name);

#ifdef __cplusplus
}
#endif
