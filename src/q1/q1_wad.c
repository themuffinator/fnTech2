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

#include "q1/q1_wad.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/zone.h"

#include <ctype.h>
#include <string.h>

#define Q1_MAX_PIC_DIM 4096

static byte     q1_pal_rgb[Q1_PALETTE_BYTES];
static uint32_t q1_pal_rgba_opaque[256];
static uint32_t q1_pal_rgba_alpha[256];
static uint32_t q1_pal_rgba_fullbright[256];
static bool     q1_fullbright_mask[256];
static bool     q1_pal_loaded;
static uint32_t q1_pal_generation;

static byte     q1_colormap[Q1_COLORMAP_BYTES];
static bool     q1_colormap_loaded;
static uint64_t q1_colormap_hash;

static uint64_t Q1_HashColormapBytes(const byte *cm)
{
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < Q1_COLORMAP_BYTES; i++) {
        h ^= (uint64_t)cm[i];
        h *= UINT64_C(1099511628211);
    }
    return h ? h : 1u;
}

static q1_wad_t q1_default_wad;
static bool     q1_default_wad_loaded;
static bool     q1_default_wad_attempted;

static void Q1_RebuildFullbrightMask(void)
{
    if (q1_colormap_loaded) {
        /* Detect fullbright indices directly from gfx/colormap.lmp (#114):
         * non-black entries that remain invariant across light->dark shade rows. */
        for (int i = 0; i < 256; i++) {
            if (i == Q1_TRANSPARENT_IDX) {
                q1_fullbright_mask[i] = false;
                continue;
            }
            const byte r = q1_pal_rgb[i * 3 + 0];
            const byte g = q1_pal_rgb[i * 3 + 1];
            const byte b = q1_pal_rgb[i * 3 + 2];
            if ((r | g | b) == 0) {
                q1_fullbright_mask[i] = false;
                continue;
            }
            bool invariant = true;
            static const int check_rows[5] = { 0, 16, 32, 48, 63 };
            for (int k = 0; k < 5; k++) {
                if (q1_colormap[check_rows[k] * 256 + i] != (byte)i) {
                    invariant = false;
                    break;
                }
            }
            q1_fullbright_mask[i] = invariant;
        }
    } else {
        for (int i = 0; i < 256; i++) {
            q1_fullbright_mask[i] = (i >= Q1_FULLBRIGHT_FIRST && i <= Q1_FULLBRIGHT_LAST);
        }
    }
}

static void Q1_RebuildPaletteTables(void)
{
    Q1_RebuildFullbrightMask();
    for (int i = 0; i < 256; i++) {
        const byte r = q1_pal_rgb[i * 3 + 0];
        const byte g = q1_pal_rgb[i * 3 + 1];
        const byte b = q1_pal_rgb[i * 3 + 2];

        q1_pal_rgba_opaque[i] = COLOR_RGBA(r, g, b, 255).u32;
        q1_pal_rgba_alpha[i]  = (i == Q1_TRANSPARENT_IDX)
                                    ? COLOR_RGBA(0, 0, 0, 0).u32
                                    : COLOR_RGBA(r, g, b, 255).u32;

        if (q1_fullbright_mask[i]) {
            q1_pal_rgba_fullbright[i] = COLOR_RGBA(r, g, b, 255).u32;
        } else {
            q1_pal_rgba_fullbright[i] = COLOR_RGBA(0, 0, 0, 255).u32;
        }
    }
    q1_pal_generation++;
}

static void Q1_EnsureFallbackPalette(void)
{
    if (q1_pal_loaded) {
        return;
    }
    for (int i = 0; i < 256; i++) {
        q1_pal_rgb[i * 3 + 0] = (byte)i;
        q1_pal_rgb[i * 3 + 1] = (byte)i;
        q1_pal_rgb[i * 3 + 2] = (byte)i;
    }
    Q1_RebuildPaletteTables();
}

bool Q1_Palette_LoadFromMemory(const byte *raw, size_t len)
{
    if (!raw || len < Q1_PALETTE_BYTES) {
        return false;
    }
    memcpy(q1_pal_rgb, raw, Q1_PALETTE_BYTES);
    Q1_RebuildPaletteTables();
    q1_pal_loaded = true;
    return true;
}

bool Q1_Colormap_LoadFromMemory(const byte *raw, size_t len)
{
    if (!raw || len < Q1_COLORMAP_BYTES) {
        return false;
    }
    memcpy(q1_colormap, raw, Q1_COLORMAP_BYTES);
    q1_colormap_loaded = true;
    q1_colormap_hash = Q1_HashColormapBytes(q1_colormap);
    Q1_RebuildPaletteTables();
    return true;
}

bool Q1_Colormap_Load(void)
{
    byte *data = NULL;
    int ret = FS_LoadFile("gfx/colormap.lmp", (void **)&data);
    if (!data || ret < Q1_COLORMAP_BYTES) {
        if (data) {
            FS_FreeFile(data);
            data = NULL;
        }
        ret = FS_LoadFile("colormap.lmp", (void **)&data);
    }

    if (data && ret >= Q1_COLORMAP_BYTES) {
        bool ok = Q1_Colormap_LoadFromMemory(data, (size_t)ret);
        FS_FreeFile(data);
        return ok;
    }
    if (data) {
        FS_FreeFile(data);
    }
    q1_colormap_loaded = false;
    q1_colormap_hash = 0;
    Q1_RebuildPaletteTables();
    return false;
}

bool Q1_Colormap_IsLoaded(void)
{
    return q1_colormap_loaded;
}

const byte *Q1_Colormap_Data(void)
{
    return q1_colormap_loaded ? q1_colormap : NULL;
}

uint64_t Q1_Colormap_Hash(void)
{
    return q1_colormap_loaded ? q1_colormap_hash : 0u;
}

bool Q1_Palette_IsFullbright(byte idx)
{
    Q1_EnsureFallbackPalette();
    return q1_fullbright_mask[idx];
}

uint32_t Q1_Palette_Generation(void)
{
    return q1_pal_generation;
}

bool Q1_Palette_Load(void)
{
    byte *data = NULL;
    int ret = FS_LoadFile("gfx/palette.lmp", (void **)&data);
    if (!data || ret < Q1_PALETTE_BYTES) {
        if (data) {
            FS_FreeFile(data);
            data = NULL;
        }
        ret = FS_LoadFile("palette.lmp", (void **)&data);
    }

    if (data && ret >= Q1_PALETTE_BYTES) {
        bool ok = Q1_Palette_LoadFromMemory(data, (size_t)ret);
        FS_FreeFile(data);
        Q1_Colormap_Load();
        return ok;
    }

    if (data) {
        FS_FreeFile(data);
    }

    Q1_EnsureFallbackPalette();
    Q1_Colormap_Load();
    return false;
}

bool Q1_Palette_Reload(void)
{
    q1_pal_loaded = false;
    q1_colormap_loaded = false;
    q1_colormap_hash = 0;
    return Q1_Palette_Load();
}

bool Q1_Palette_IsLoaded(void)
{
    return q1_pal_loaded;
}

const byte *Q1_Palette_RGB(void)
{
    Q1_EnsureFallbackPalette();
    return q1_pal_rgb;
}

const uint32_t *Q1_Palette_RGBA_Opaque(void)
{
    Q1_EnsureFallbackPalette();
    return q1_pal_rgba_opaque;
}

const uint32_t *Q1_Palette_RGBA_Alpha(void)
{
    Q1_EnsureFallbackPalette();
    return q1_pal_rgba_alpha;
}

const uint32_t *Q1_Palette_RGBA_Fullbright(void)
{
    Q1_EnsureFallbackPalette();
    return q1_pal_rgba_fullbright;
}

void Q1_BuildPlayerColorMap(byte out_map[256], int top_color, int bottom_color)
{
    for (int i = 0; i < 256; i++) {
        out_map[i] = (byte)i;
    }

    top_color = Q_clip(top_color, 0, 13);
    bottom_color = Q_clip(bottom_color, 0, 13);

    const int top = top_color * 16;
    const int bottom = bottom_color * 16;

    // Bands 8..13 are reversed brightness ramps in retail Quake 1 palette.
    if (top < 128) {
        for (int j = 0; j < 16; j++) {
            out_map[Q1_TOP_RANGE + j] = (byte)(top + j);
        }
    } else {
        for (int j = 0; j < 16; j++) {
            out_map[Q1_TOP_RANGE + j] = (byte)(top + 15 - j);
        }
    }

    if (bottom < 128) {
        for (int j = 0; j < 16; j++) {
            out_map[Q1_BOTTOM_RANGE + j] = (byte)(bottom + j);
        }
    } else {
        for (int j = 0; j < 16; j++) {
            out_map[Q1_BOTTOM_RANGE + j] = (byte)(bottom + 15 - j);
        }
    }
}

bool Q1_UnpackIndexedRGBA(const byte *src, int width, int height,
                          bool transparent_255, bool transparent_0,
                          byte *dst_rgba, bool *out_has_alpha)
{
    if (!src || !dst_rgba || width <= 0 || height <= 0 ||
        width > Q1_MAX_PIC_DIM || height > Q1_MAX_PIC_DIM) {
        return false;
    }

    Q1_EnsureFallbackPalette();
    uint32_t *out = (uint32_t *)dst_rgba;
    bool has_alpha = false;

    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            const byte idx = src[y * width + x];
            const bool is_trans = (transparent_255 && idx == Q1_TRANSPARENT_IDX) ||
                                  (transparent_0 && idx == 0);
            if (is_trans) {
                has_alpha = true;
                // Sample a non-transparent neighbor to eliminate bilerp alpha haloing.
                int p = -1;
                static const int dx[8] = { 0, 0, -1, 1, -1, 1, -1, 1 };
                static const int dy[8] = { -1, 1, 0, 0, -1, -1, 1, 1 };
                for (int k = 0; k < 8; k++) {
                    int nx = x + dx[k];
                    int ny = y + dy[k];
                    if (nx < 0 || nx >= width || ny < 0 || ny >= height) {
                        continue;
                    }
                    byte nidx = src[ny * width + nx];
                    bool ntrans = (transparent_255 && nidx == Q1_TRANSPARENT_IDX) ||
                                  (transparent_0 && nidx == 0);
                    if (!ntrans) {
                        p = nidx;
                        break;
                    }
                }
                if (p >= 0) {
                    *out++ = COLOR_SETA_U8(COLOR_U32(q1_pal_rgba_opaque[p]), 0).u32;
                } else {
                    *out++ = COLOR_RGBA(0, 0, 0, 0).u32;
                }
            } else {
                *out++ = q1_pal_rgba_opaque[idx];
            }
        }
    }

    if (out_has_alpha) {
        *out_has_alpha = has_alpha;
    }
    return true;
}

bool Q1_ExtractFullbrightRGBA(const byte *src, int width, int height,
                              bool transparent_255, byte *dst_glow_rgba)
{
    if (!src || !dst_glow_rgba || width <= 0 || height <= 0 ||
        width > Q1_MAX_PIC_DIM || height > Q1_MAX_PIC_DIM) {
        return false;
    }

    Q1_EnsureFallbackPalette();
    const size_t pixels = (size_t)width * (size_t)height;
    uint32_t *out = (uint32_t *)dst_glow_rgba;
    bool has_fullbright = false;

    for (size_t i = 0; i < pixels; i++) {
        const byte idx = src[i];
        if (q1_fullbright_mask[idx] &&
            (!transparent_255 || idx != Q1_TRANSPARENT_IDX)) {
            out[i] = q1_pal_rgba_opaque[idx];
            has_fullbright = true;
        } else {
            out[i] = COLOR_RGBA(0, 0, 0, 0).u32;
        }
    }

    return has_fullbright;
}

void Q1_MaskFullbrightDiffuseRGBA(const byte *src, int width, int height,
                                  bool transparent_255, byte *dst_diffuse_rgba)
{
    if (!src || !dst_diffuse_rgba || width <= 0 || height <= 0 ||
        width > Q1_MAX_PIC_DIM || height > Q1_MAX_PIC_DIM) {
        return;
    }

    Q1_EnsureFallbackPalette();
    const size_t pixels = (size_t)width * (size_t)height;
    uint32_t *out = (uint32_t *)dst_diffuse_rgba;
    for (size_t i = 0; i < pixels; i++) {
        const byte idx = src[i];
        if (q1_fullbright_mask[idx] &&
            (!transparent_255 || idx != Q1_TRANSPARENT_IDX)) {
            /* Keep alpha intact while zeroing lit diffuse RGB so additive glowmap
             * yields exact (1-t)*(D*L) + t*F linear filtering with zero edge bleed (#114). */
            out[i] = COLOR_RGBA(0, 0, 0, COLOR_U32(out[i]).a).u32;
        }
    }
}

int Q1_DecodeQPic(const byte *raw, size_t len,
                  int *out_w, int *out_h,
                  byte **out_rgba, bool *out_has_alpha)
{
    if (!raw || !out_w || !out_h || !out_rgba) {
        return Q_ERR_INVALID_FORMAT;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;
    if (out_has_alpha) {
        *out_has_alpha = false;
    }

    if (len < 8) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const uint32_t w = RL32(raw);
    const uint32_t h = RL32(raw + 4);
    if (w == 0 || h == 0 || w > Q1_MAX_PIC_DIM || h > Q1_MAX_PIC_DIM) {
        return Q_ERR_INVALID_FORMAT;
    }

    const uint64_t expected = 8ULL + (uint64_t)w * (uint64_t)h;
    if (expected > (uint64_t)len) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const size_t rgba_bytes = (size_t)w * (size_t)h * 4;
    byte *rgba = Z_Malloc(rgba_bytes);
    if (!Q1_UnpackIndexedRGBA(raw + 8, (int)w, (int)h, true, false, rgba, out_has_alpha)) {
        Z_Free(rgba);
        return Q_ERR_INVALID_FORMAT;
    }

    *out_w = (int)w;
    *out_h = (int)h;
    *out_rgba = rgba;
    return Q_ERR_SUCCESS;
}

int Q1_DecodeLmpSkin(const byte *raw, size_t len,
                     int *out_w, int *out_h,
                     byte **out_rgba, byte **out_glow_rgba)
{
    if (!raw || !out_w || !out_h || !out_rgba) {
        return Q_ERR_INVALID_FORMAT;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;
    if (out_glow_rgba) {
        *out_glow_rgba = NULL;
    }

    if (len < 8) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const uint32_t w = RL32(raw);
    const uint32_t h = RL32(raw + 4);
    if (w == 0 || h == 0 || w > Q1_MAX_PIC_DIM || h > Q1_MAX_PIC_DIM) {
        return Q_ERR_INVALID_FORMAT;
    }

    const uint64_t expected = 8ULL + (uint64_t)w * (uint64_t)h;
    if (expected > (uint64_t)len) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const size_t rgba_bytes = (size_t)w * (size_t)h * 4;
    byte *rgba = Z_Malloc(rgba_bytes);
    if (!Q1_UnpackIndexedRGBA(raw + 8, (int)w, (int)h, false, false, rgba, NULL)) {
        Z_Free(rgba);
        return Q_ERR_INVALID_FORMAT;
    }

    if (out_glow_rgba) {
        byte *glow = Z_Malloc(rgba_bytes);
        if (Q1_ExtractFullbrightRGBA(raw + 8, (int)w, (int)h, false, glow)) {
            cvar_t *gm = Cvar_FindVar("r_glowmaps");
            if (!gm || gm->integer) {
                Q1_MaskFullbrightDiffuseRGBA(raw + 8, (int)w, (int)h, false, rgba);
            }
            *out_glow_rgba = glow;
        } else {
            Z_Free(glow);
        }
    }

    *out_w = (int)w;
    *out_h = (int)h;
    *out_rgba = rgba;
    return Q_ERR_SUCCESS;
}

int Q1_DecodeConchars(const byte *raw, size_t len, byte **out_rgba)
{
    if (!raw || !out_rgba) {
        return Q_ERR_INVALID_FORMAT;
    }
    *out_rgba = NULL;

    if (len < 128 * 128) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    byte *rgba = Z_Malloc(128 * 128 * 4);
    if (!Q1_UnpackIndexedRGBA(raw, 128, 128, false, true, rgba, NULL)) {
        Z_Free(rgba);
        return Q_ERR_INVALID_FORMAT;
    }

    *out_rgba = rgba;
    return Q_ERR_SUCCESS;
}

static void Q1_CleanupWadName(const char *in, char out[Q1_WAD_NAME_LEN + 1])
{
    int i;
    for (i = 0; i < Q1_WAD_NAME_LEN && in[i]; i++) {
        out[i] = (char)tolower((unsigned char)in[i]);
    }
    out[i] = '\0';
}

int Q1_Wad_LoadFromMemory(q1_wad_t *wad, const byte *data, size_t len)
{
    if (!wad || !data) {
        return Q_ERR_INVALID_FORMAT;
    }
    memset(wad, 0, sizeof(*wad));

    if (len < 12) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const uint32_t ident = RL32(data);
    const uint32_t numlumps = RL32(data + 4);
    const uint32_t infotableofs = RL32(data + 8);

    if (ident != Q1_WAD2_IDENT) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    if (numlumps == 0 || numlumps > Q1_WAD_MAX_LUMPS) {
        return Q_ERR_INVALID_FORMAT;
    }
    const uint64_t dir_bytes = (uint64_t)numlumps * 32ULL;
    if ((uint64_t)infotableofs + dir_bytes > (uint64_t)len) {
        return Q_ERR_INVALID_FORMAT;
    }

    wad->raw = Z_Malloc(len);
    memcpy(wad->raw, data, len);
    wad->raw_size = len;
    wad->lumps = Z_Mallocz(sizeof(q1_wad_lump_t) * numlumps);
    wad->numlumps = (int)numlumps;

    const byte *entry = data + infotableofs;
    for (uint32_t i = 0; i < numlumps; i++, entry += 32) {
        q1_wad_lump_t *l = &wad->lumps[i];
        l->filepos = RL32(entry + 0);
        l->disksize = RL32(entry + 4);
        l->size = RL32(entry + 8);
        l->type = entry[12];
        l->compression = entry[13];

        if ((uint64_t)l->filepos + (uint64_t)l->disksize > (uint64_t)len) {
            Q1_Wad_Free(wad);
            return Q_ERR_INVALID_FORMAT;
        }

        char raw_name[Q1_WAD_NAME_LEN + 1];
        memcpy(raw_name, entry + 16, Q1_WAD_NAME_LEN);
        raw_name[Q1_WAD_NAME_LEN] = '\0';
        Q1_CleanupWadName(raw_name, l->name);
    }

    return Q_ERR_SUCCESS;
}

void Q1_Wad_Free(q1_wad_t *wad)
{
    if (!wad) {
        return;
    }
    Z_Freep(&wad->raw);
    Z_Freep(&wad->lumps);
    wad->raw_size = 0;
    wad->numlumps = 0;
}

const q1_wad_lump_t *Q1_Wad_FindLump(const q1_wad_t *wad, const char *name)
{
    if (!wad || !wad->lumps || !name || !name[0]) {
        return NULL;
    }

    char clean[Q1_WAD_NAME_LEN + 1];
    Q1_CleanupWadName(name, clean);

    for (int i = 0; i < wad->numlumps; i++) {
        if (!strcmp(wad->lumps[i].name, clean)) {
            return &wad->lumps[i];
        }
    }
    return NULL;
}

const byte *Q1_Wad_LumpData(const q1_wad_t *wad, const q1_wad_lump_t *lump, size_t *out_size)
{
    if (out_size) {
        *out_size = 0;
    }
    if (!wad || !wad->raw || !lump) {
        return NULL;
    }
    if ((uint64_t)lump->filepos + (uint64_t)lump->disksize > (uint64_t)wad->raw_size) {
        return NULL;
    }
    if (out_size) {
        *out_size = lump->disksize;
    }
    return wad->raw + lump->filepos;
}

bool Q1_Wad_InitDefault(void)
{
    Q1_Wad_ShutdownDefault();
    Q1_Palette_Load();
    q1_default_wad_attempted = true;

    byte *data = NULL;
    int len = FS_LoadFile("gfx.wad", (void **)&data);
    if (!data || len <= 0) {
        if (data)
            FS_FreeFile(data);
        if (!Com_GameIsHexen2Family()) {
            Com_WPrintf("Q1_Wad_InitDefault: couldn't load gfx.wad (%s)\n", Q_ErrorString(len));
        }
        return false;
    }

    int ret = Q1_Wad_LoadFromMemory(&q1_default_wad, data, (size_t)len);
    FS_FreeFile(data);
    if (ret != Q_ERR_SUCCESS) {
        Com_WPrintf("Q1_Wad_InitDefault: invalid gfx.wad (%s)\n", Q_ErrorString(ret));
        return false;
    }

    q1_default_wad_loaded = true;
    Com_DPrintf("Q1_Wad_InitDefault: loaded gfx.wad (%d lumps)\n", q1_default_wad.numlumps);
    return true;
}

void Q1_Wad_ShutdownDefault(void)
{
    if (q1_default_wad_loaded) {
        Q1_Wad_Free(&q1_default_wad);
        q1_default_wad_loaded = false;
    }
    q1_default_wad_attempted = false;
}

const q1_wad_t *Q1_Wad_Default(void)
{
    return q1_default_wad_loaded ? &q1_default_wad : NULL;
}

bool Q1_Wad_DecodeLumpPic(const char *name, int *out_w, int *out_h,
                          byte **out_rgba, bool *out_has_alpha)
{
    if (!q1_default_wad_loaded && (q1_default_wad_attempted || !Q1_Wad_InitDefault())) {
        return false;
    }
    const q1_wad_lump_t *lump = Q1_Wad_FindLump(&q1_default_wad, name);
    if (!lump) {
        return false;
    }
    size_t sz = 0;
    const byte *raw = Q1_Wad_LumpData(&q1_default_wad, lump, &sz);
    if (!raw || sz == 0) {
        return false;
    }

    if (!Q_stricmp(name, "conchars")) {
        if (Q1_DecodeConchars(raw, sz, out_rgba) != Q_ERR_SUCCESS) {
            return false;
        }
        if (out_w) *out_w = 128;
        if (out_h) *out_h = 128;
        if (out_has_alpha) *out_has_alpha = true;
        return true;
    }

    return Q1_DecodeQPic(raw, sz, out_w, out_h, out_rgba, out_has_alpha) == Q_ERR_SUCCESS;
}
