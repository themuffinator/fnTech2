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
 * Clean-room Soldier of Fortune (2000) asset format definitions and
 * bounds-checked decoders:
 *   - IBSP v46 constants (22 lumps, 44-byte faces, 32-byte leaves, surface flags)
 *   - .m32 v4 32-bit RGBA 16-mip texture decoder (968-byte Raven M32 header)
 *   - .ifl animated texture list resolver
 *   - .ghb GHOUL model baker (0x198237FE; uncompressed exact triangle meshes +
 *     compressed multi-part hierarchy baking)
 *   - .adp Raven 4-bit IMA ADPCM audio decoder (high-nibble first)
 *   - pics/sky/<name>.txt 6-face skybox script parser
 *   - .fnt 224-glyph proportional bitmap font parser (6272 bytes)
 *   - .rof ROFF v1 motion script parser
 *   - .sp Strip localization string package parser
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
 * IBSP v46 (Soldier of Fortune) map format constants & surface flags
 * ------------------------------------------------------------------------- */
#define SOF_BSP_VERSION             46
#define SOF_BSP_HEADER_LUMPS        22
#define SOF_BSP_FACE_DISKSIZE       44u
#define SOF_BSP_LEAF_DISKSIZE       32u

#define SOF_SURF_LIGHT              0x00000001u
#define SOF_SURF_SLICK              0x00000002u
#define SOF_SURF_SKY                0x00000004u
#define SOF_SURF_WARP               0x00000008u
#define SOF_SURF_TRANS33            0x00000010u
#define SOF_SURF_TRANS66            0x00000020u
#define SOF_SURF_FLOWING            0x00000040u
#define SOF_SURF_NODRAW             0x00000080u
#define SOF_SURF_HINT               0x00000100u
#define SOF_SURF_SKIP               0x00000200u
#define SOF_SURF_ALPHA_TEXTURE      0x00000800u
#define SOF_SURF_ANIMSPEED          0x00001000u
#define SOF_SURF_MATERIAL_SHIFT     24
#define SOF_SURF_MATERIAL_MASK      0xFF000000u

/*
 * Normalize Soldier of Fortune IBSP v46 surface flags for the shared OpenGL
 * and Vulkan renderers: strip bits 24..31 (SoF material IDs, which otherwise
 * collide with Q2RE SURF_ALPHATEST/SURF_N64_*) and translate
 * SOF_SURF_ALPHA_TEXTURE (0x0800, e.g. catwalk grates/fences) into
 * SURF_ALPHATEST.
 */
static inline uint32_t SoF_NormalizeSurfFlags(uint32_t raw_flags)
{
    uint32_t flags = raw_flags & ~SOF_SURF_MATERIAL_MASK;
    /* Clear SoF-specific high bits 16..23 that are not Q2 draw flags */
    flags &= 0x0000FFFFu;
    if (raw_flags & SOF_SURF_ALPHA_TEXTURE)
        flags |= SURF_ALPHATEST;
    return flags;
}

static inline uint8_t SoF_MaterialFromSurfFlags(uint32_t raw_flags)
{
    return (uint8_t)((raw_flags >> SOF_SURF_MATERIAL_SHIFT) & 0xFFu);
}

const char *SoF_MaterialName(uint8_t material_id);

/* -------------------------------------------------------------------------
 * Raven .m32 (v4) 32-bit RGBA texture format (968-byte header)
 * ------------------------------------------------------------------------- */
#define SOF_M32_VERSION             4
#define SOF_M32_NAME_LENGTH         128
#define SOF_M32_MIPLEVELS           16
#define SOF_M32_HEADER_SIZE         968u
#define SOF_MAX_TEXTURE_DIM         4096u

typedef struct {
    int         width;
    int         height;
    uint32_t    flags;
    uint32_t    contents;
    uint32_t    value;
    bool        has_alpha;
    char        name[SOF_M32_NAME_LENGTH];
    char        animname[SOF_M32_NAME_LENGTH];
    char        damagename[SOF_M32_NAME_LENGTH];
    char        dt_name[SOF_M32_NAME_LENGTH];
} sof_m32_info_t;

int SoF_DecodeM32(const void *rawdata, size_t length,
                  byte **out_rgba, sof_m32_info_t *out_info);

bool SoF_ReadM32Dimensions(const void *rawdata, size_t length,
                           int *out_width, int *out_height);

/* Resolve the first valid image entry from a .ifl text list relative to dir. */
bool SoF_ResolveIFLFirstFrame(const char *ifl_text, size_t ifl_len,
                              const char *base_dir,
                              char *out_path, size_t out_size);

/* -------------------------------------------------------------------------
 * GHOUL .ghb model format (0x198237FE)
 * ------------------------------------------------------------------------- */
#define SOF_GHB_MAGIC               0x198237FEu
#define SOF_GHB_TAG_DUMMIES         0x05DC159Cu
#define SOF_GHB_TAG_HELPERS         0x05DC159Du
#define SOF_GHB_TAG_PARTS           0x05DC159Eu
#define SOF_GHB_TAG_END             0x05DC159Fu
#define SOF_GHB_MAX_MATERIALS       64u
#define SOF_GHB_MAX_PARTS           128u
#define SOF_GHB_MAX_VERTS           65536u
#define SOF_GHB_MAX_INDICES         131072u

typedef struct {
    uint32_t    num_verts;
    uint32_t    num_indices;
    float       (*positions)[3];    /* [num_verts][3] */
    float       (*normals)[3];      /* [num_verts][3] */
    float       (*tcoords)[2];      /* [num_verts][2] */
    uint16_t    *indices;           /* [num_indices] (triangle list) */
    char        skin[MAX_QPATH];    /* resolved VFS skin path */
    char        part_name[64];
} sof_ghb_mesh_t;

typedef struct {
    uint32_t        num_meshes;
    uint32_t        num_frames;
    uint32_t        num_parts;
    bool            is_compressed;
    vec3_t          mins;
    vec3_t          maxs;
    float           radius;
    sof_ghb_mesh_t  *meshes;
} sof_baked_ghb_t;

bool SoF_IsGHBBuffer(const void *rawdata, size_t length);

/*
 * Parse and bake a Soldier of Fortune .ghb model into renderable triangle
 * meshes with resolved skin paths. model_path is used to resolve relative
 * material skin references (e.g. "ghoul/items/pick-ups/ammo/box.ghb").
 */
int SoF_BakeGHB(const void *rawdata, size_t length,
                const char *model_path, sof_baked_ghb_t *out);
void SoF_FreeBakedGHB(sof_baked_ghb_t *baked);

/* -------------------------------------------------------------------------
 * Raven .adp IMA ADPCM audio format (uint32 sample_rate + high-nibble IMA)
 * ------------------------------------------------------------------------- */
#define SOF_ADP_MIN_RATE            4000u
#define SOF_ADP_MAX_RATE            192000u

int SoF_DecodeADP(const void *rawdata, size_t length,
                  int *out_rate, int *out_samples,
                  int16_t **out_pcm);

/* -------------------------------------------------------------------------
 * Skybox script (pics/sky/<name>.txt -> 6 face paths)
 * ------------------------------------------------------------------------- */
typedef struct {
    char    faces[6][MAX_QPATH];    /* rt, bk, lf, ft, up, dn ("none" -> empty) */
    bool    valid;
} sof_sky_script_t;

bool SoF_ParseSkyScript(const char *text, size_t length, sof_sky_script_t *out);

/* -------------------------------------------------------------------------
 * Raven .fnt proportional bitmap font (224 glyphs, ASCII 32..255, 6272 B)
 * ------------------------------------------------------------------------- */
#define SOF_FNT_FIRST_CHAR          32
#define SOF_FNT_NUM_CHARS           224
#define SOF_FNT_ENTRY_SIZE          28u
#define SOF_FNT_FILE_SIZE           (SOF_FNT_NUM_CHARS * SOF_FNT_ENTRY_SIZE)

typedef struct {
    float       u1, v1, u2, v2;
    int32_t     width;
    int32_t     height;
    int32_t     y_offset;
} sof_fnt_glyph_t;

typedef struct {
    sof_fnt_glyph_t glyphs[SOF_FNT_NUM_CHARS];
    bool            valid;
} sof_font_t;

int SoF_ParseFNT(const void *rawdata, size_t length, sof_font_t *out);

/* -------------------------------------------------------------------------
 * Raven ROFF v1 (.rof) motion script
 * ------------------------------------------------------------------------- */
#define SOF_ROFF_MAGIC              "ROFF"
#define SOF_ROFF_VERSION            1
#define SOF_ROFF_MAX_FRAMES         4096u

typedef struct {
    vec3_t      origin_delta;
    vec3_t      angle_delta;
} sof_roff_frame_t;

typedef struct {
    float               fps;
    uint32_t            num_frames;
    sof_roff_frame_t    *frames;
} sof_roff_t;

int SoF_ParseROFF(const void *rawdata, size_t length, sof_roff_t *out);
void SoF_FreeROFF(sof_roff_t *roff);

/* -------------------------------------------------------------------------
 * Raven Strip (.sp) localization string package
 * ------------------------------------------------------------------------- */
#define SOF_STRIP_MAX_ENTRIES       256u

typedef struct {
    int     index;
    char    reference[64];
    char    text[256];
} sof_strip_entry_t;

typedef struct {
    int                 id;
    char                reference[64];
    uint32_t            count;
    sof_strip_entry_t   *entries;
} sof_strip_pkg_t;

int SoF_ParseStripPackage(const char *text, size_t length, sof_strip_pkg_t *out);
void SoF_FreeStripPackage(sof_strip_pkg_t *pkg);
const char *SoF_LookupStripString(const sof_strip_pkg_t *pkg, const char *reference);

#ifdef __cplusplus
}
#endif
