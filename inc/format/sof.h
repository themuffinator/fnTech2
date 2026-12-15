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
#define SOF_GHB_MAX_PARTS           256u
#define SOF_GHB_MAX_SUBMESHES       512u
#define SOF_GHB_MAX_SEQUENCES       256u
#define SOF_GHB_MAX_FRAMES          4096u
#define SOF_GHB_MAX_VERTS           65536u
#define SOF_GHB_MAX_INDICES         131072u

typedef struct {
    char        name[64];
    uint32_t    first_frame;
    uint32_t    num_frames;
    float       fps;
} sof_ghb_seq_t;

typedef struct {
    uint32_t    num_verts;
    uint32_t    num_indices;
    float       (*positions)[3];    /* [num_frames * num_verts][3] */
    float       (*normals)[3];      /* [num_frames * num_verts][3] */
    float       (*tcoords)[2];      /* [num_verts][2] */
    uint16_t    *indices;           /* [num_indices] (CW outward triangle list) */
    char        skin[MAX_QPATH];    /* resolved VFS skin path */
    char        part_name[64];
    bool        translucent;        /* material pass translucency flag */
} sof_ghb_mesh_t;

typedef struct {
    uint32_t        num_meshes;
    uint32_t        num_frames;
    uint32_t        num_parts;
    uint32_t        num_sequences;
    bool            is_compressed;
    vec3_t          mins;
    vec3_t          maxs;
    float           radius;
    vec3_t          *frame_mins;    /* [num_frames] */
    vec3_t          *frame_maxs;    /* [num_frames] */
    float           *frame_radius;  /* [num_frames] */
    sof_ghb_seq_t   *sequences;     /* [num_sequences] */
    sof_ghb_mesh_t  *meshes;        /* [num_meshes] */
} sof_baked_ghb_t;

bool SoF_IsGHBBuffer(const void *rawdata, size_t length);

/*
 * Parse and bake a Soldier of Fortune .ghb model (both uncompressed props and
 * compressed multi-frame animated characters / first-person viewmodels) into
 * renderable multi-frame triangle meshes with resolved skin paths, sequences,
 * per-frame bounds, and per-frame part visibility.
 */
int SoF_BakeGHB(const void *rawdata, size_t length,
                const char *model_path, sof_baked_ghb_t *out);
void SoF_FreeBakedGHB(sof_baked_ghb_t *baked);

const sof_ghb_seq_t *SoF_GHBFindSequence(const sof_baked_ghb_t *baked,
                                         const char *name);
bool SoF_GHBReadSequence(const void *rawdata, size_t length,
                         const char *seq_name,
                         uint32_t *out_first_frame,
                         uint32_t *out_num_frames);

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

/* -------------------------------------------------------------------------
 * Raven .dms Dynamic Music Script & Streaming Split-Stereo .adp Decoder
 *
 * Binary layout observed across all 30 retail Soldier of Fortune .dms scripts:
 *   0x00: uint8_t  version (0x0b = 11)
 *   0x01: uint24_t track_count (little-endian, 1..SOF_DMS_MAX_TRACKS)
 *   0x04: uint8_t  header_params[5]
 *   0x09..: track_count entries:
 *     - NUL-terminated left .adp VFS path
 *     - NUL-terminated right .adp VFS path
 *     - 12 bytes metadata:
 *         [0] mood_type  (0 = scripted/fixed, 1 = tension, 3 = action)
 *         [1] script_id  (1..N when mood_type == 0)
 *         [2] loop_flag  (1 = loop, 0 = play once for scripted tracks)
 *         [3] volume     (0..255 relative mix level)
 *         [4..11] reserved
 * ------------------------------------------------------------------------- */
#define SOF_DMS_MAX_TRACKS          16u
#define SOF_DMS_META_SIZE           12u

typedef enum {
    SOF_MUSIC_MOOD_INTRO = 0,
    SOF_MUSIC_MOOD_TENSION,
    SOF_MUSIC_MOOD_ACTION,
    SOF_MUSIC_MOOD_DEFAULT
} sof_music_mood_t;

typedef struct {
    char        left_path[MAX_QPATH];
    char        right_path[MAX_QPATH];
    uint8_t     mood_type;
    uint8_t     script_id;
    bool        loop;
    uint8_t     volume;
} sof_dms_track_t;

typedef struct {
    uint8_t         version;
    uint8_t         header_params[5];
    uint32_t        num_tracks;
    sof_dms_track_t tracks[SOF_DMS_MAX_TRACKS];
} sof_dms_t;

int SoF_ParseDMS(const void *rawdata, size_t length, sof_dms_t *out);
int SoF_DMS_SelectTrack(const sof_dms_t *dms, sof_music_mood_t mood);
sof_music_mood_t SoF_MusicMoodFromName(const char *name);

typedef struct {
    const uint8_t   *data;
    size_t          length;
    size_t          byte_pos;
    int             nibble_pos;
    int             rate;
    int32_t         predictor;
    int             step_index;
} sof_adp_stream_t;

int SoF_ADPStream_Init(sof_adp_stream_t *st, const void *rawdata, size_t length);
void SoF_ADPStream_Reset(sof_adp_stream_t *st);
/* Decodes up to max_frames stereo S16 samples from paired left/right .adp streams.
 * If right is NULL, duplicates left into both stereo channels.
 * Returns number of stereo frames written (0 at EOF). */
int SoF_ADPStream_DecodeStereo(sof_adp_stream_t *left,
                               sof_adp_stream_t *right,
                               int16_t *out_interleaved,
                               int max_frames);

#ifdef __cplusplus
}
#endif
