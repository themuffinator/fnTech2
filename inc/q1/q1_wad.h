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

#define Q1_WAD2_IDENT       MakeLittleLong('W', 'A', 'D', '2')
#define Q1_WAD_MAX_LUMPS    4096
#define Q1_WAD_NAME_LEN     16

#define Q1_TYP_PALETTE      64
#define Q1_TYP_QTEX         65
#define Q1_TYP_QPIC         66
#define Q1_TYP_SOUND        67
#define Q1_TYP_MIPTEX       68

#define Q1_PALETTE_BYTES    768
#define Q1_COLORMAP_BYTES   16384
#define Q1_FULLBRIGHT_FIRST 224
#define Q1_FULLBRIGHT_LAST  254
#define Q1_TRANSPARENT_IDX  255

#define Q1_TOP_RANGE        16
#define Q1_BOTTOM_RANGE     96

typedef struct {
    char        name[Q1_WAD_NAME_LEN + 1];
    uint32_t    filepos;
    uint32_t    disksize;
    uint32_t    size;
    uint8_t     type;
    uint8_t     compression;
} q1_wad_lump_t;

typedef struct {
    byte            *raw;
    size_t          raw_size;
    q1_wad_lump_t   *lumps;
    int             numlumps;
} q1_wad_t;

/* Palette & colormap management (768-byte gfx/palette.lmp + 16384-byte gfx/colormap.lmp). */
bool Q1_Palette_LoadFromMemory(const byte *raw, size_t len);
bool Q1_Palette_Load(void);
bool Q1_Palette_Reload(void);
bool Q1_Palette_IsLoaded(void);
uint32_t Q1_Palette_Generation(void);
const byte *Q1_Palette_RGB(void);
const uint32_t *Q1_Palette_RGBA_Opaque(void);
const uint32_t *Q1_Palette_RGBA_Alpha(void);
const uint32_t *Q1_Palette_RGBA_Fullbright(void);

bool Q1_Colormap_LoadFromMemory(const byte *raw, size_t len);
bool Q1_Colormap_Load(void);
bool Q1_Colormap_IsLoaded(void);
const byte *Q1_Colormap_Data(void);
uint64_t Q1_Colormap_Hash(void);
bool Q1_Palette_IsFullbright(byte idx);

/* Build 256-entry player shirt/pants translation map (top/bottom in 0..13). */
void Q1_BuildPlayerColorMap(byte out_map[256], int top_color, int bottom_color);

/* Unpack 8-bit paletted buffers to RGBA32 (allocated with Z_TagMalloc or caller buffer). */
bool Q1_UnpackIndexedRGBA(const byte *src, int width, int height,
                          bool transparent_255, bool transparent_0,
                          byte *dst_rgba, bool *out_has_alpha);

/* Extract fullbright pixels (derived from colormap.lmp or classic 224..254) to RGBA32 glow buffer.
 * Returns true if at least one fullbright pixel was present. */
bool Q1_ExtractFullbrightRGBA(const byte *src, int width, int height,
                              bool transparent_255, byte *dst_glow_rgba);

/* Zero RGB on fullbright texels in an unlightmapped alias/MDL diffuse skin when an
 * additive glowmap is attached, preventing double-brightening and GL_LINEAR edge bleed (#114). */
void Q1_MaskFullbrightDiffuseRGBA(const byte *src, int width, int height,
                                  bool transparent_255, byte *dst_diffuse_rgba);

/* Decode a Quake 1 qpic_t (.lmp or WAD2 TYP_QPIC) into RGBA32.
 * Caller owns *out_rgba (allocated via Z_Malloc). */
int Q1_DecodeQPic(const byte *raw, size_t len,
                  int *out_w, int *out_h,
                  byte **out_rgba, bool *out_has_alpha);

/* Decode an opaque Quake 1 Remaster .lmp model skin (width, height, 8-bit
 * paletted pixels) into RGBA32 + optional fullbright glowmap (indices 224..254).
 * Caller owns *out_rgba and (if non-NULL) *out_glow_rgba (allocated via Z_Malloc). */
int Q1_DecodeLmpSkin(const byte *raw, size_t len,
                     int *out_w, int *out_h,
                     byte **out_rgba, byte **out_glow_rgba);

/* Decode raw 128x128 CONCHARS (index 0 = transparent) into RGBA32. */
int Q1_DecodeConchars(const byte *raw, size_t len, byte **out_rgba);

/* WAD2 parsing and lookup. */
int Q1_Wad_LoadFromMemory(q1_wad_t *wad, const byte *data, size_t len);
void Q1_Wad_Free(q1_wad_t *wad);
const q1_wad_lump_t *Q1_Wad_FindLump(const q1_wad_t *wad, const char *name);
const byte *Q1_Wad_LumpData(const q1_wad_t *wad, const q1_wad_lump_t *lump, size_t *out_size);

/* Global active gfx.wad lifecycle. */
bool Q1_Wad_InitDefault(void);
void Q1_Wad_ShutdownDefault(void);
const q1_wad_t *Q1_Wad_Default(void);
bool Q1_Wad_DecodeLumpPic(const char *name, int *out_w, int *out_h,
                          byte **out_rgba, bool *out_has_alpha);

#ifdef __cplusplus
}
#endif
