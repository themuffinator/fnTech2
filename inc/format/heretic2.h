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
 * Clean-room Heretic II asset format definitions and bounds-checked decoders:
 *   - .m8  (v2 paletted 16-mip texture with embedded 256-color RGB palette)
 *   - .m32 (v4 32-bit RGBA 16-mip texture)
 *   - .fm  (Flex Model chunked format with up to 16 toggleable mesh nodes,
 *           reference points, and optional skeleton chunk)
 *   - .fnt (224-glyph proportional bitmap font UV/metrics table)
 *   - .bk  (BOOK v2 tiled fullscreen background/book image)
 *   - levelmsg.txt / gamemsg.txt localization tables
 *   - CS_MODELS / CS_SOUNDS high-byte path token decompression
 *
 * Format constants verified against GPL GtkRadiant/PicoModel documentation
 * and black-box inspection of retail Htic2-0.pak / Htic2-1.pak assets.
 */

#pragma once

#include "shared/shared.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * Surface flags unique to Heretic II IBSP v38 & .m8/.m32 textures
 * ------------------------------------------------------------------------- */
#define H2_SURF_TALL_WALL       0x00000400u
#define H2_SURF_ALPHA_TEXTURE   0x00000800u
#define H2_SURF_ANIMSPEED       0x00001000u
#define H2_SURF_UNDULATE        0x00002000u
#define H2_SURF_MATERIAL_SHIFT  24
#define H2_SURF_MATERIAL_MASK   0xFF000000u

/*
 * Normalize Heretic II IBSP v38 texinfo flags for the shared GL/VK renderers:
 * clear the material bits in bits 24..31 (which collide with SURF_ALPHATEST
 * and SURF_N64_*) and translate H2_SURF_ALPHA_TEXTURE into SURF_ALPHATEST.
 */
static inline uint32_t H2_NormalizeSurfFlags(uint32_t raw_flags)
{
    uint32_t flags = raw_flags & ~H2_SURF_MATERIAL_MASK;
    if (raw_flags & H2_SURF_ALPHA_TEXTURE)
        flags |= SURF_ALPHATEST;
    return flags;
}

/* -------------------------------------------------------------------------
 * .m8 (v2) and .m32 (v4) texture formats
 * ------------------------------------------------------------------------- */
#define H2_M8_VERSION           2
#define H2_M8_MIPLEVELS         16
#define H2_M8_HEADER_SIZE       1040u

#define H2_M32_VERSION          4
#define H2_M32_MIPLEVELS        16
#define H2_M32_HEADER_SIZE      968u

#define H2_MAX_TEXTURE_DIM      4096u

typedef struct {
    int         width;
    int         height;
    uint32_t    flags;
    uint32_t    contents;
    uint32_t    value;
    bool        has_alpha;
    char        animname[128];
} h2_tex_info_t;

/*
 * Decode an .m8 buffer into a newly Z_Malloc'd RGBA8888 buffer (*out_rgba).
 * When alpha_key_zero is true (e.g. IT_PIC/IT_FONT/IT_SPRITE or masked
 * textures), palette index 0 becomes transparent (alpha = 0) with RGB bleed
 * from opaque neighbors to prevent bilinear edge darkening.
 */
int H2_DecodeM8(const void *rawdata, size_t length, bool alpha_key_zero,
                byte **out_rgba, h2_tex_info_t *out_info);

/*
 * Convert an additive black-background Heretic II .m8 RGBA buffer (such as
 * sprites/fx/crosshair_0..2.m8 when drawn as a 2D HUD IT_PIC) into a
 * transparent alpha-blended pic by deriving alpha from peak channel intensity.
 * Returns true if any transparent pixels were produced.
 */
bool H2_ApplyAdditivePicAlpha(byte *rgba, int width, int height);

/* Decode an .m32 buffer into a newly Z_Malloc'd RGBA8888 buffer (*out_rgba). */
int H2_DecodeM32(const void *rawdata, size_t length,
                 byte **out_rgba, h2_tex_info_t *out_info);

/* Read logical width/height from an .m8 or .m32 header without decoding pixels. */
bool H2_ReadTextureDimensions(const void *rawdata, size_t length, bool is_m32,
                              int *out_width, int *out_height);

/* -------------------------------------------------------------------------
 * .fm Flex Model format
 * ------------------------------------------------------------------------- */
#define H2_FM_IDENT_0           'h'
#define H2_FM_IDENT_1           'e'
#define H2_FM_IDENT_2           'a'
#define H2_FM_IDENT_3           'd'
#define H2_FM_CHUNK_HDR_SIZE    40u
#define H2_FM_HEADER_VER        2
#define H2_FM_HEADER_SIZE       40u
#define H2_FM_SKIN_VER          1
#define H2_FM_ST_VER            1
#define H2_FM_TRIS_VER          1
#define H2_FM_FRAMES_VER        1
#define H2_FM_MESH_NODES_VER    3
#define H2_FM_MESH_NODE_SIZE    516u

#define H2_FM_MAX_TRIANGLES     2048u
#define H2_FM_MAX_VERTS         2048u
#define H2_FM_MAX_FRAMES        2048u
#define H2_FM_MAX_SKINS         64u
#define H2_FM_SKINNAME          64u
#define H2_FM_MAX_MESH_NODES    16u
#define H2_FM_NUM_VERTEX_NORMALS 162u

typedef struct {
    uint32_t    num_verts;
    uint32_t    num_tris;
    uint32_t    num_indices;
    float       (*tcoords)[2];      /* [num_verts][2], normalized [0..1] */
    uint16_t    *indices;           /* [num_indices] */
    /* Per-frame expanded vertices: [num_frames * num_verts][3] */
    float       (*positions)[3];
    float       (*normals)[3];
} h2_fm_baked_mesh_t;

typedef struct {
    vec3_t      bounds[2];
    float       radius;
    char        name[16];
} h2_fm_baked_frame_t;

typedef struct {
    uint32_t            num_frames;
    uint32_t            num_skins;
    uint32_t            num_meshes; /* 1..H2_FM_MAX_MESH_NODES, aligned to fmnodeinfo[0..15] */
    int                 skin_width;
    int                 skin_height;
    int                 skeletal_type;
    int                 num_ref_points;
    char                (*skins)[H2_FM_SKINNAME];
    h2_fm_baked_frame_t *frames;
    h2_fm_baked_mesh_t  *meshes;
} h2_baked_fm_t;

/* Quick check whether rawdata begins with a valid FM "header" chunk. */
bool H2_IsFlexModelBuffer(const void *rawdata, size_t length);

/* Parse and bake a Heretic II .fm model into per-node triangle meshes. */
int H2_BakeFM(const void *rawdata, size_t length, h2_baked_fm_t *out);
void H2_FreeBakedFM(h2_baked_fm_t *baked);

/* -------------------------------------------------------------------------
 * .fnt proportional bitmap font (224 glyphs, ASCII 32..255)
 * ------------------------------------------------------------------------- */
#define H2_FNT_FIRST_CHAR       32
#define H2_FNT_NUM_CHARS        224
#define H2_FNT_ENTRY_SIZE       28u
#define H2_FNT_FILE_SIZE        (H2_FNT_NUM_CHARS * H2_FNT_ENTRY_SIZE)

typedef struct {
    float       u1, v1, u2, v2;
    int32_t     width;
    int32_t     height;
    int32_t     y_offset;
} h2_fnt_glyph_t;

typedef struct {
    h2_fnt_glyph_t glyphs[H2_FNT_NUM_CHARS];
    bool           valid;
} h2_font_t;

int H2_ParseFNT(const void *rawdata, size_t length, h2_font_t *out);

/* -------------------------------------------------------------------------
 * .bk tiled book / fullscreen background image
 * ------------------------------------------------------------------------- */
#define H2_BK_MAGIC_0           'B'
#define H2_BK_MAGIC_1           'O'
#define H2_BK_MAGIC_2           'O'
#define H2_BK_MAGIC_3           'K'
#define H2_BK_VERSION           2
#define H2_BK_HEADER_SIZE       20u
#define H2_BK_TILE_SIZE         80u
#define H2_BK_MAX_TILES         64u

typedef struct {
    int32_t     x;
    int32_t     y;
    int32_t     w;
    int32_t     h;
    char        name[64];
} h2_bk_tile_t;

typedef struct {
    int32_t      width;
    int32_t      height;
    uint32_t     num_tiles;
    h2_bk_tile_t tiles[H2_BK_MAX_TILES];
} h2_bk_t;

int H2_ParseBK(const void *rawdata, size_t length, h2_bk_t *out);

/* -------------------------------------------------------------------------
 * Configstring path token expansion & localization tables
 * ------------------------------------------------------------------------- */

/* Expand high-byte compressed Heretic II CS_MODELS path tokens (0xFC..0xFE). */
size_t H2_ExpandModelPath(const char *src, char *dst, size_t dst_size);

/* Expand high-byte compressed Heretic II CS_SOUNDS path tokens (0xF7..0xFE). */
size_t H2_ExpandSoundPath(const char *src, char *dst, size_t dst_size);

/*
 * Parse a 1-based line table (levelmsg.txt or gamemsg.txt).
 * Line index 1 is the first line of the file. If a line contains '#',
 * out_text receives the text before '#' and out_wav receives the sound path
 * after '#'. Returns true if index is in range and non-empty.
 */
bool H2_LookupMessageLine(const char *file_text, size_t file_len,
                          int line_index_1based,
                          char *out_text, size_t text_size,
                          char *out_wav, size_t wav_size);

/* Map Heretic II surface material bits (24..27) to material name for footsteps. */
const char *H2_MaterialNameForSurfFlags(uint32_t surf_flags);

#ifdef __cplusplus
}
#endif
