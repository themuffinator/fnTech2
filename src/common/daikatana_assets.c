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
 * Clean-room Daikatana asset codecs:
 *   - 72-byte DK PAK byte-stream decompression (RLE / back-reference)
 *   - IBSP v41 surface & content flag translation
 *   - WAL v3 (version 3, 9 mip levels, embedded 768-byte RGB palette)
 *   - Windows BMP (8-bit paletted, 24-bit BGR, 32-bit BGRA)
 *   - DKF bitmap font headers (780 bytes)
 *   - VSC ("CVSC" XOR 0x96) and CSV table parsing
 */

#include "format/daikatana.h"
#include "common/intreadwrite.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define DK_MAX_IMAGE_DIM 4096

/*
 * 8-neighbor RGB bleed for transparent pixels (alpha == 0) so bilinear
 * filtering on alpha-tested textures does not pull palette-255 background
 * colors into visible edges.
 */
static void dk_bleed_transparent_rgb(byte *rgba, int w, int h)
{
    static const int dx[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
    static const int dy[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            size_t idx = ((size_t)y * (size_t)w + (size_t)x) * 4u;
            if (rgba[idx + 3] != 0)
                continue;
            unsigned r = 0, g = 0, b = 0, count = 0;
            for (int k = 0; k < 8; k++) {
                int nx = x + dx[k];
                int ny = y + dy[k];
                if (nx < 0 || nx >= w || ny < 0 || ny >= h)
                    continue;
                size_t nidx = ((size_t)ny * (size_t)w + (size_t)nx) * 4u;
                if (rgba[nidx + 3] != 0) {
                    r += rgba[nidx + 0];
                    g += rgba[nidx + 1];
                    b += rgba[nidx + 2];
                    count++;
                }
            }
            if (count > 0) {
                rgba[idx + 0] = (byte)(r / count);
                rgba[idx + 1] = (byte)(g / count);
                rgba[idx + 2] = (byte)(b / count);
            }
        }
    }
}

bool DK_DecompressPakEntry(const byte *in, size_t in_len,
                           byte *out, size_t out_len,
                           size_t *out_written)
{
    if (out_written)
        *out_written = 0;

    if (out_len == 0)
        return true;

    if (!in || !out)
        return false;

    size_t rpos = 0;
    size_t wpos = 0;

    while (rpos < in_len) {
        byte x = in[rpos++];

        if (x == 0xFFu) {
            break;
        } else if (x < 0x40u) {
            /* Literal run: x + 1 raw bytes */
            size_t cnt = (size_t)x + 1u;
            if (cnt > in_len - rpos || cnt > out_len - wpos)
                return false;
            memcpy(out + wpos, in + rpos, cnt);
            rpos += cnt;
            wpos += cnt;
        } else if (x < 0x80u) {
            /* Zero run: x - 62 zero bytes */
            size_t cnt = (size_t)x - 62u;
            if (cnt > out_len - wpos)
                return false;
            memset(out + wpos, 0, cnt);
            wpos += cnt;
        } else if (x < 0xC0u) {
            /* Byte repeat: next byte repeated x - 126 times */
            size_t cnt = (size_t)x - 126u;
            if (rpos >= in_len || cnt > out_len - wpos)
                return false;
            byte val = in[rpos++];
            memset(out + wpos, val, cnt);
            wpos += cnt;
        } else if (x < 0xFEu) {
            /* Back-reference: copy x - 190 bytes from wpos - (off + 2) */
            size_t cnt = (size_t)x - 190u;
            if (rpos >= in_len || cnt > out_len - wpos)
                return false;
            size_t dist = (size_t)in[rpos++] + 2u;
            if (dist > wpos)
                return false;
            size_t src = wpos - dist;
            for (size_t k = 0; k < cnt; k++) {
                out[wpos + k] = out[src + k];
            }
            wpos += cnt;
        } else {
            /* Opcode 0xFE is invalid in Daikatana PAK streams */
            return false;
        }
    }

    if (out_written)
        *out_written = wpos;

    return wpos == out_len;
}

uint32_t DK_MapSurfFlags(uint32_t dk_flags)
{
    uint32_t out = 0;

    if (dk_flags & DK_SURF_LIGHT)
        out |= SURF_LIGHT;
    if (dk_flags & DK_SURF_SKY)
        out |= SURF_SKY;
    if (dk_flags & DK_SURF_WARP)
        out |= SURF_WARP;
    if (dk_flags & DK_SURF_TRANS33)
        out |= SURF_TRANS33;
    if (dk_flags & DK_SURF_TRANS66)
        out |= SURF_TRANS66;
    if (dk_flags & DK_SURF_FLOWING)
        out |= SURF_FLOWING;
    if (dk_flags & (DK_SURF_NODRAW | DK_SURF_HINT | DK_SURF_SKIP))
        out |= SURF_NODRAW;
    if (dk_flags & DK_SURF_ALPHACHAN)
        out |= SURF_ALPHATEST;
    /*
     * Daikatana midtexture surfaces use NODRAW on back sides and MIDTEXTURE
     * on grate/fence faces that carry palette-255 alpha cutouts.
     */
    if ((dk_flags & DK_SURF_MIDTEXTURE) && !(dk_flags & DK_SURF_NODRAW))
        out |= SURF_ALPHATEST;

    return out;
}

uint32_t DK_MapContentsFlags(uint32_t dk_contents)
{
    uint32_t out = 0;

    if (dk_contents & DK_CONTENTS_SOLID)
        out |= CONTENTS_SOLID;
    if (dk_contents & DK_CONTENTS_WINDOW)
        out |= CONTENTS_WINDOW;
    if (dk_contents & DK_CONTENTS_AUX)
        out |= CONTENTS_AUX;
    if (dk_contents & DK_CONTENTS_LAVA)
        out |= CONTENTS_LAVA;
    if (dk_contents & DK_CONTENTS_SLIME)
        out |= CONTENTS_SLIME;
    if (dk_contents & (DK_CONTENTS_WATER | DK_CONTENTS_NITRO))
        out |= CONTENTS_WATER;
    if (dk_contents & DK_CONTENTS_MIST)
        out |= CONTENTS_MIST;
    if (dk_contents & DK_CONTENTS_AREAPORTAL)
        out |= CONTENTS_AREAPORTAL;
    if (dk_contents & DK_CONTENTS_PLAYERCLIP)
        out |= CONTENTS_PLAYERCLIP;
    if (dk_contents & (DK_CONTENTS_MONSTERCLIP | DK_CONTENTS_NPCCLIP))
        out |= CONTENTS_MONSTERCLIP;
    if (dk_contents & DK_CONTENTS_ORIGIN)
        out |= CONTENTS_ORIGIN;
    if (dk_contents & DK_CONTENTS_MONSTER)
        out |= CONTENTS_MONSTER;
    if (dk_contents & DK_CONTENTS_DEADMONSTER)
        out |= CONTENTS_DEADMONSTER;
    if (dk_contents & DK_CONTENTS_DETAIL)
        out |= CONTENTS_DETAIL;
    if (dk_contents & DK_CONTENTS_TRANSLUCENT)
        out |= CONTENTS_TRANSLUCENT;
    if (dk_contents & DK_CONTENTS_LADDER)
        out |= CONTENTS_LADDER;

    /* Preserve Q2 water current bits (0x40000 .. 0x800000 match directly) */
    out |= (dk_contents & 0x00FC0000u);

    /* Daikatana CLEAR/NOTSOLID brushes should not block player movement */
    if (dk_contents & DK_CONTENTS_NOTSOLID)
        out &= ~CONTENTS_SOLID;

    return out;
}

bool DK_IsWalV3(const byte *raw, size_t raw_len)
{
    if (!raw || raw_len < DK_WAL_HEADER_SIZE)
        return false;
    if (raw[0] != DK_WAL_VERSION)
        return false;

    uint32_t width = RL32(raw + 36);
    uint32_t height = RL32(raw + 40);
    uint32_t ofs0 = RL32(raw + 44);

    if (width == 0 || height == 0 || width > DK_MAX_IMAGE_DIM || height > DK_MAX_IMAGE_DIM)
        return false;
    if (ofs0 < DK_WAL_HEADER_SIZE)
        return false;
    if ((uint64_t)ofs0 + (uint64_t)width * (uint64_t)height > raw_len)
        return false;

    return true;
}

bool DK_DecodeWAL(const byte *raw, size_t raw_len,
                  byte **out_rgba, int *out_w, int *out_h,
                  bool *out_has_alpha, uint32_t *out_flags)
{
    if (out_rgba) *out_rgba = NULL;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (out_has_alpha) *out_has_alpha = false;
    if (out_flags) *out_flags = 0;

    if (!DK_IsWalV3(raw, raw_len))
        return false;

    uint32_t width = RL32(raw + 36);
    uint32_t height = RL32(raw + 40);
    uint32_t ofs0 = RL32(raw + 44);
    uint32_t flags = RL32(raw + 112);
    const byte *palette = raw + 120;

    size_t num_pixels = (size_t)width * (size_t)height;
    byte *rgba = malloc(num_pixels * 4u);
    if (!rgba)
        return false;

    const byte *src = raw + ofs0;
    bool has_alpha = false;
    for (size_t i = 0; i < num_pixels; i++) {
        byte idx = src[i];
        rgba[i * 4u + 0] = palette[(size_t)idx * 3u + 0];
        rgba[i * 4u + 1] = palette[(size_t)idx * 3u + 1];
        rgba[i * 4u + 2] = palette[(size_t)idx * 3u + 2];
        if (idx == 255u) {
            rgba[i * 4u + 3] = 0;
            has_alpha = true;
        } else {
            rgba[i * 4u + 3] = 255;
        }
    }

    if (has_alpha)
        dk_bleed_transparent_rgb(rgba, (int)width, (int)height);

    if (out_rgba)
        *out_rgba = rgba;
    else
        free(rgba);

    if (out_w) *out_w = (int)width;
    if (out_h) *out_h = (int)height;
    if (out_has_alpha) *out_has_alpha = has_alpha;
    if (out_flags) *out_flags = flags;
    return true;
}

bool DK_ExtractBmpPalette(const byte *raw, size_t raw_len, byte out_palette[768])
{
    if (!raw || !out_palette || raw_len < 54)
        return false;
    if (raw[0] != 'B' || raw[1] != 'M')
        return false;

    uint32_t dib_size = RL32(raw + 14);
    if (dib_size < 40 || 14u + (uint64_t)dib_size > raw_len)
        return false;

    uint16_t bpp = RL16(raw + 28);
    if (bpp != 8)
        return false;

    uint32_t colors_used = RL32(raw + 46);
    if (colors_used == 0 || colors_used > 256)
        colors_used = 256;

    size_t pal_ofs = 14u + (size_t)dib_size;
    if ((uint64_t)pal_ofs + (uint64_t)colors_used * 4u > raw_len)
        return false;

    memset(out_palette, 0, 768);
    for (uint32_t i = 0; i < colors_used; i++) {
        const byte *entry = raw + pal_ofs + (size_t)i * 4u;
        out_palette[i * 3u + 0] = entry[2]; // R
        out_palette[i * 3u + 1] = entry[1]; // G
        out_palette[i * 3u + 2] = entry[0]; // B
    }
    return true;
}

bool DK_DecodeBMP(const byte *raw, size_t raw_len,
                  bool index255_transparent,
                  byte **out_rgba, int *out_w, int *out_h,
                  bool *out_has_alpha)
{
    if (out_rgba) *out_rgba = NULL;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (out_has_alpha) *out_has_alpha = false;

    if (!raw || raw_len < 54)
        return false;
    if (raw[0] != 'B' || raw[1] != 'M')
        return false;

    uint32_t data_ofs = RL32(raw + 10);
    uint32_t dib_size = RL32(raw + 14);
    if (dib_size < 40 || 14u + (uint64_t)dib_size > raw_len)
        return false;

    int32_t signed_w = (int32_t)RL32(raw + 18);
    int32_t signed_h = (int32_t)RL32(raw + 22);
    uint16_t planes = RL16(raw + 26);
    uint16_t bpp = RL16(raw + 28);
    uint32_t compression = RL32(raw + 30);

    if (planes != 1)
        return false;
    if (compression != 0 && !(compression == 3 && bpp == 32))
        return false;
    if (signed_w <= 0 || signed_w > DK_MAX_IMAGE_DIM)
        return false;
    if (signed_h == 0 || signed_h == INT32_MIN)
        return false;

    bool top_down = signed_h < 0;
    uint32_t width = (uint32_t)signed_w;
    uint32_t height = (uint32_t)(top_down ? -signed_h : signed_h);
    if (height == 0 || height > DK_MAX_IMAGE_DIM)
        return false;

    if (bpp != 8 && bpp != 24 && bpp != 32)
        return false;

    byte palette[768];
    if (bpp == 8) {
        if (!DK_ExtractBmpPalette(raw, raw_len, palette))
            return false;
    }

    uint64_t row_bytes = (((uint64_t)width * bpp + 31u) / 32u) * 4u;
    if (data_ofs > raw_len || row_bytes * (uint64_t)height > raw_len - data_ofs)
        return false;

    byte *rgba = malloc((size_t)width * (size_t)height * 4u);
    if (!rgba)
        return false;

    bool has_alpha = false;
    bool any_nonzero_alpha = false;
    for (uint32_t y = 0; y < height; y++) {
        uint32_t dst_y = top_down ? y : (height - 1u - y);
        const byte *src_row = raw + data_ofs + (size_t)y * (size_t)row_bytes;
        byte *dst_row = rgba + (size_t)dst_y * (size_t)width * 4u;

        if (bpp == 8) {
            for (uint32_t x = 0; x < width; x++) {
                byte idx = src_row[x];
                byte r = palette[(size_t)idx * 3u + 0];
                byte g = palette[(size_t)idx * 3u + 1];
                byte b = palette[(size_t)idx * 3u + 2];
                dst_row[x * 4u + 0] = r;
                dst_row[x * 4u + 1] = g;
                dst_row[x * 4u + 2] = b;
                if (index255_transparent &&
                    (idx == 255u || (r == 255u && g == 0u && b == 255u))) {
                    dst_row[x * 4u + 3] = 0;
                    has_alpha = true;
                } else {
                    dst_row[x * 4u + 3] = 255;
                }
            }
        } else if (bpp == 24) {
            for (uint32_t x = 0; x < width; x++) {
                dst_row[x * 4u + 0] = src_row[x * 3u + 2];
                dst_row[x * 4u + 1] = src_row[x * 3u + 1];
                dst_row[x * 4u + 2] = src_row[x * 3u + 0];
                dst_row[x * 4u + 3] = 255;
            }
        } else { /* 32-bit BGRA */
            for (uint32_t x = 0; x < width; x++) {
                dst_row[x * 4u + 0] = src_row[x * 4u + 2];
                dst_row[x * 4u + 1] = src_row[x * 4u + 1];
                dst_row[x * 4u + 2] = src_row[x * 4u + 0];
                dst_row[x * 4u + 3] = src_row[x * 4u + 3];
                if (src_row[x * 4u + 3] != 0)
                    any_nonzero_alpha = true;
                if (src_row[x * 4u + 3] < 255)
                    has_alpha = true;
            }
        }
    }

    if (bpp == 32 && !any_nonzero_alpha) {
        size_t total_px = (size_t)width * (size_t)height;
        for (size_t i = 0; i < total_px; i++)
            rgba[i * 4u + 3] = 255;
        has_alpha = false;
    }

    if (has_alpha && bpp == 8)
        dk_bleed_transparent_rgb(rgba, (int)width, (int)height);

    if (out_rgba)
        *out_rgba = rgba;
    else
        free(rgba);

    if (out_w) *out_w = (int)width;
    if (out_h) *out_h = (int)height;
    if (out_has_alpha) *out_has_alpha = has_alpha;
    return true;
}

bool DK_ParseFont(const byte *raw, size_t raw_len, dk_font_t *out_font)
{
    if (!raw || !out_font || raw_len < DK_FONT_FILE_SIZE)
        return false;
    if (RL32(raw) != DK_FONT_MAGIC)
        return false;

    uint32_t version = RL32(raw + 4);
    uint32_t height = RL32(raw + 8);
    if (height == 0 || height > 256)
        return false;

    out_font->version = version;
    out_font->height = height;
    memcpy(out_font->char_width, raw + 12, 256);
    memcpy(out_font->char_x, raw + 268, 256);
    memcpy(out_font->char_y, raw + 524, 256);
    return true;
}

bool DK_DecodeVSC(const byte *raw, size_t raw_len, char **out_text, size_t *out_len)
{
    if (out_text) *out_text = NULL;
    if (out_len) *out_len = 0;
    if (!raw || raw_len == 0)
        return false;

    bool encoded = (raw_len >= 4 && memcmp(raw, "CVSC", 4) == 0);
    size_t start = encoded ? 4u : 0u;
    size_t len = raw_len - start;

    char *buf = malloc(len + 1u);
    if (!buf)
        return false;

    if (encoded) {
        for (size_t i = 0; i < len; i++)
            buf[i] = (char)(raw[start + i] ^ DK_VSC_XOR_KEY);
    } else {
        memcpy(buf, raw + start, len);
    }
    buf[len] = '\0';

    if (out_text)
        *out_text = buf;
    else
        free(buf);
    if (out_len)
        *out_len = len;
    return true;
}

int DK_SplitCsvLine(char *line, char **cols, int max_cols)
{
    if (!line || !cols || max_cols <= 0)
        return 0;

    int count = 0;
    char *p = line;

    while (*p && count < max_cols) {
        while (*p == ' ' || *p == '\t')
            p++;

        char *field_start = p;
        if (*p == '"') {
            p++;
            field_start = p;
            char *dst = p;
            while (*p) {
                if (*p == '"' && p[1] == '"') {
                    *dst++ = '"';
                    p += 2;
                } else if (*p == '"') {
                    p++;
                    break;
                } else {
                    *dst++ = *p++;
                }
            }
            *dst = '\0';
            while (*p && *p != ',')
                p++;
            if (*p == ',')
                p++;
            cols[count++] = field_start;
        } else {
            char *comma = strchr(p, ',');
            char *end;
            if (comma) {
                end = comma;
                *comma = '\0';
                p = comma + 1;
            } else {
                end = p + strlen(p);
                p = end;
            }
            while (end > field_start &&
                   (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) {
                *--end = '\0';
            }
            cols[count++] = field_start;
            if (!comma)
                break;
        }
    }

    return count;
}

bool DK_LookupMapMusicFromVsc(const char *vsc_text, const char *mapname,
                              char *out_track, size_t out_size)
{
    if (!vsc_text || !mapname || !mapname[0] || !out_track || out_size < 2)
        return false;
    out_track[0] = '\0';

    const char *p = vsc_text;
    while (*p) {
        while (*p == '\r' || *p == '\n')
            p++;
        if (!*p)
            break;

        const char *eol = p;
        while (*eol && *eol != '\r' && *eol != '\n')
            eol++;

        size_t line_len = (size_t)(eol - p);
        if (line_len > 0 && line_len < 256) {
            char line[256];
            memcpy(line, p, line_len);
            line[line_len] = '\0';

            char *cols[4] = { 0 };
            int ncols = DK_SplitCsvLine(line, cols, 4);
            if (ncols >= 2 && cols[0][0] && cols[1][0] &&
                cols[0][0] != ';' && cols[0][0] != '#' &&
                !(cols[0][0] == '/' && cols[0][1] == '/') &&
                !Q_stricmp(cols[0], mapname)) {
                Q_strlcpy(out_track, cols[1], out_size);
                return true;
            }
        }
        p = eol;
    }

    return false;
}

static const int8_t dk_ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static const int16_t dk_ima_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static int16_t dk_ima_step_nibble(uint8_t nibble, int32_t *predictor, int32_t *step_index)
{
    int32_t step = dk_ima_step_table[*step_index];
    int32_t diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8)
        *predictor -= diff;
    else
        *predictor += diff;

    if (*predictor > 32767)
        *predictor = 32767;
    else if (*predictor < -32768)
        *predictor = -32768;

    *step_index += dk_ima_index_table[nibble & 15];
    if (*step_index < 0)
        *step_index = 0;
    else if (*step_index > 88)
        *step_index = 88;

    return (int16_t)*predictor;
}

bool DK_DecodeImaAdpcm(const byte *in, size_t in_len,
                       int channels, int block_align,
                       int16_t **out_pcm, int *out_samples)
{
    if (out_pcm) *out_pcm = NULL;
    if (out_samples) *out_samples = 0;

    if (!in || in_len == 0 || (channels != 1 && channels != 2))
        return false;
    if (block_align < channels * 4 || (block_align % (channels * 4)) != 0)
        return false;

    size_t full_blocks = in_len / (size_t)block_align;
    size_t rem_bytes = in_len % (size_t)block_align;
    size_t total_blocks = full_blocks + (rem_bytes >= (size_t)(channels * 4) ? 1u : 0u);
    if (total_blocks == 0)
        return false;

    size_t samples_per_block = 1u + ((size_t)(block_align - channels * 4) * 2u) / (size_t)channels;
    uint64_t max_frames = (uint64_t)total_blocks * (uint64_t)samples_per_block;
    if (max_frames == 0 || max_frames > (uint64_t)(1u << 26))
        return false;

    int16_t *pcm = malloc((size_t)max_frames * (size_t)channels * sizeof(int16_t));
    if (!pcm)
        return false;

    size_t out_frames = 0;
    size_t pos = 0;

    for (size_t blk = 0; blk < total_blocks; blk++) {
        size_t blk_len = (blk < full_blocks) ? (size_t)block_align : rem_bytes;
        const byte *bp = in + pos;
        pos += blk_len;

        if (blk_len < (size_t)(channels * 4))
            break;

        int32_t pred[2] = { 0, 0 };
        int32_t sidx[2] = { 0, 0 };
        for (int c = 0; c < channels; c++) {
            pred[c] = (int16_t)RL16(bp + (size_t)c * 4u);
            sidx[c] = bp[(size_t)c * 4u + 2u];
            if (sidx[c] > 88)
                sidx[c] = 88;
            pcm[out_frames * (size_t)channels + (size_t)c] = (int16_t)pred[c];
        }
        out_frames++;

        const byte *dp = bp + (size_t)(channels * 4);
        size_t data_bytes = blk_len - (size_t)(channels * 4);

        if (channels == 1) {
            for (size_t i = 0; i < data_bytes; i++) {
                byte v = dp[i];
                pcm[out_frames++] = dk_ima_step_nibble(v & 0x0Fu, &pred[0], &sidx[0]);
                pcm[out_frames++] = dk_ima_step_nibble((v >> 4) & 0x0Fu, &pred[0], &sidx[0]);
            }
        } else {
            size_t words = data_bytes / 8u;
            for (size_t w = 0; w < words; w++) {
                const byte *c0 = dp + w * 8u;
                const byte *c1 = c0 + 4u;
                for (int b = 0; b < 4; b++) {
                    byte v0 = c0[b];
                    byte v1 = c1[b];
                    pcm[out_frames * 2u + 0u] = dk_ima_step_nibble(v0 & 0x0Fu, &pred[0], &sidx[0]);
                    pcm[out_frames * 2u + 1u] = dk_ima_step_nibble(v1 & 0x0Fu, &pred[1], &sidx[1]);
                    out_frames++;
                    pcm[out_frames * 2u + 0u] = dk_ima_step_nibble((v0 >> 4) & 0x0Fu, &pred[0], &sidx[0]);
                    pcm[out_frames * 2u + 1u] = dk_ima_step_nibble((v1 >> 4) & 0x0Fu, &pred[1], &sidx[1]);
                    out_frames++;
                }
            }
        }
    }

    if (out_frames == 0) {
        free(pcm);
        return false;
    }

    if (out_pcm)
        *out_pcm = pcm;
    else
        free(pcm);
    if (out_samples)
        *out_samples = (int)out_frames;
    return true;
}
