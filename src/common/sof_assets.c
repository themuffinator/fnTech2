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
 * Clean-room Soldier of Fortune (2000) asset decoders:
 *   - .m32 v4 (968-byte Raven M32 RGBA mipmap texture)
 *   - .ifl animated image list
 *   - .adp Raven 4-bit IMA ADPCM audio (high-nibble first)
 *   - pics/sky/<name>.txt 6-face skybox script
 *   - .fnt 224-glyph proportional bitmap font
 *   - .rof ROFF v1 motion script
 *   - .sp Strip localization string package
 */

#include "format/sof.h"
#include "common/error.h"
#include "common/intreadwrite.h"
#include "common/zone.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t sof_u32(const byte *p)
{
    return RL32(p);
}

static int32_t sof_i32(const byte *p)
{
    return (int32_t)RL32(p);
}

static float sof_f32(const byte *p)
{
    return LongToFloat(RL32(p));
}

const char *SoF_MaterialName(uint8_t material_id)
{
    /* Soldier of Fortune surface material categories (bits 24..31). */
    switch (material_id & 0x0Fu) {
    case 0:  return "default";
    case 1:  return "gravel";
    case 2:  return "metal";
    case 3:  return "stone";
    case 4:  return "wood";
    case 5:  return "glass";
    case 6:  return "snow";
    case 7:  return "dirt";
    case 8:  return "sand";
    case 9:  return "water";
    case 10: return "grass";
    case 11: return "flesh";
    case 12: return "tile";
    case 13: return "carpet";
    default: return "concrete";
    }
}

/* -------------------------------------------------------------------------
 * Raven .m32 (v4) 32-bit RGBA texture decoder
 * Layout (968 bytes):
 *   0x000: int32 version (4)
 *   0x004: char name[128]
 *   0x084: char altname[128]
 *   0x104: char animname[128]
 *   0x184: char damagename[128]
 *   0x204: uint32 width[16]
 *   0x244: uint32 height[16]
 *   0x284: uint32 offsets[16]
 *   0x2C4: uint32 flags, contents, value
 *   0x2D0: float scale_x, scale_y; int32 mip_scale
 *   0x2DC: char dt_name[128]
 *   0x35C: float dt_scale_x, dt_scale_y, dt_u, dt_v, dt_alpha; int32 src, dst
 *   0x378: int32 unused[20]
 * ------------------------------------------------------------------------- */
bool SoF_ReadM32Dimensions(const void *rawdata, size_t length,
                           int *out_width, int *out_height)
{
    if (!rawdata || length < SOF_M32_HEADER_SIZE)
        return false;

    const byte *p = (const byte *)rawdata;
    if (sof_i32(p + 0) != SOF_M32_VERSION)
        return false;

    uint32_t w = sof_u32(p + 516);
    uint32_t h = sof_u32(p + 580);
    if (w == 0 || h == 0 || w > SOF_MAX_TEXTURE_DIM || h > SOF_MAX_TEXTURE_DIM)
        return false;

    if (out_width)
        *out_width = (int)w;
    if (out_height)
        *out_height = (int)h;
    return true;
}

int SoF_DecodeM32(const void *rawdata, size_t length,
                  byte **out_rgba, sof_m32_info_t *out_info)
{
    if (!rawdata || !out_rgba)
        return Q_ERR(EINVAL);

    *out_rgba = NULL;
    if (out_info)
        memset(out_info, 0, sizeof(*out_info));

    if (length < SOF_M32_HEADER_SIZE)
        return Q_ERR_INVALID_FORMAT;

    const byte *p = (const byte *)rawdata;
    int32_t version = sof_i32(p + 0);
    if (version != SOF_M32_VERSION)
        return Q_ERR_INVALID_FORMAT;

    uint32_t width = sof_u32(p + 516);
    uint32_t height = sof_u32(p + 580);
    uint32_t ofs0 = sof_u32(p + 644);
    uint32_t flags = sof_u32(p + 708);
    uint32_t contents = sof_u32(p + 712);
    uint32_t value = sof_u32(p + 716);

    if (width == 0 || height == 0 ||
        width > SOF_MAX_TEXTURE_DIM || height > SOF_MAX_TEXTURE_DIM)
        return Q_ERR_INVALID_FORMAT;

    uint64_t npixels = (uint64_t)width * (uint64_t)height;
    uint64_t pixel_bytes = npixels * 4u;
    if (ofs0 < SOF_M32_HEADER_SIZE || ofs0 > length ||
        pixel_bytes > (uint64_t)(length - ofs0))
        return Q_ERR_INVALID_FORMAT;

    byte *rgba = Z_Malloc((size_t)pixel_bytes);
    if (!rgba)
        return Q_ERR(ENOMEM);

    memcpy(rgba, p + ofs0, (size_t)pixel_bytes);

    bool has_alpha = false;
    for (uint64_t i = 0; i < npixels; i++) {
        if (rgba[i * 4u + 3u] != 255u) {
            has_alpha = true;
            break;
        }
    }

    *out_rgba = rgba;
    if (out_info) {
        out_info->width = (int)width;
        out_info->height = (int)height;
        out_info->flags = flags;
        out_info->contents = contents;
        out_info->value = value;
        out_info->has_alpha = has_alpha;
        Q_strnlcpy(out_info->name, (const char *)(p + 4),
                   SOF_M32_NAME_LENGTH - 1, sizeof(out_info->name));
        Q_strnlcpy(out_info->animname, (const char *)(p + 260),
                   SOF_M32_NAME_LENGTH - 1, sizeof(out_info->animname));
        Q_strnlcpy(out_info->damagename, (const char *)(p + 388),
                   SOF_M32_NAME_LENGTH - 1, sizeof(out_info->damagename));
        Q_strnlcpy(out_info->dt_name, (const char *)(p + 732),
                   SOF_M32_NAME_LENGTH - 1, sizeof(out_info->dt_name));
    }
    return Q_ERR_SUCCESS;
}

/* -------------------------------------------------------------------------
 * .ifl animated texture list resolver
 * ------------------------------------------------------------------------- */
bool SoF_ResolveIFLFirstFrame(const char *ifl_text, size_t ifl_len,
                              const char *base_dir,
                              char *out_path, size_t out_size)
{
    if (!ifl_text || !ifl_len || !out_path || !out_size)
        return false;

    out_path[0] = '\0';
    size_t pos = 0;
    while (pos < ifl_len) {
        while (pos < ifl_len &&
               (ifl_text[pos] == ' ' || ifl_text[pos] == '\t' ||
                ifl_text[pos] == '\r' || ifl_text[pos] == '\n')) {
            pos++;
        }
        if (pos >= ifl_len)
            break;

        size_t start = pos;
        while (pos < ifl_len && ifl_text[pos] != '\r' && ifl_text[pos] != '\n')
            pos++;

        /* Skip comment lines */
        if (ifl_text[start] == ';' || ifl_text[start] == '#' ||
            (pos - start >= 2 && ifl_text[start] == '/' && ifl_text[start + 1] == '/'))
            continue;

        /* Take first whitespace-delimited token (optional duration may follow) */
        size_t tok_end = start;
        while (tok_end < pos &&
               ifl_text[tok_end] != ' ' && ifl_text[tok_end] != '\t') {
            tok_end++;
        }
        size_t tok_len = tok_end - start;
        if (tok_len == 0 || tok_len >= MAX_QPATH)
            continue;

        char entry[MAX_QPATH];
        for (size_t i = 0; i < tok_len; i++) {
            char c = ifl_text[start + i];
            entry[i] = (c == '\\') ? '/' : c;
        }
        entry[tok_len] = '\0';

        if (strstr(entry, "..") || entry[0] == '/' || strchr(entry, ':'))
            continue;

        if (base_dir && base_dir[0] && !strchr(entry, '/')) {
            size_t blen = strlen(base_dir);
            if (blen > 0 && base_dir[blen - 1] == '/')
                Q_snprintf(out_path, out_size, "%s%s", base_dir, entry);
            else
                Q_snprintf(out_path, out_size, "%s/%s", base_dir, entry);
        } else {
            Q_strlcpy(out_path, entry, out_size);
        }
        return true;
    }

    return false;
}

/* -------------------------------------------------------------------------
 * Raven .adp IMA ADPCM audio decoder
 * Binary layout:
 *   0x00: uint32_t sample_rate (e.g. 22050 Hz)
 *   0x04..end: 4-bit IMA ADPCM mono stream, high nibble first,
 *              initial predictor = 0, step_index = 0.
 * ------------------------------------------------------------------------- */
static const int16_t sof_ima_step_table[89] = {
        7,     8,     9,    10,    11,    12,    13,    14,
       16,    17,    19,    21,    23,    25,    28,    31,
       34,    37,    41,    45,    50,    55,    60,    66,
       73,    80,    88,    97,   107,   118,   130,   143,
      157,   173,   190,   209,   230,   253,   279,   307,
      337,   371,   408,   449,   494,   544,   598,   658,
      724,   796,   876,   963,  1060,  1166,  1282,  1411,
     1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,
     3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,
     7132,  7845,  8630,  9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767
};

static const int8_t sof_ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

int SoF_DecodeADP(const void *rawdata, size_t length,
                  int *out_rate, int *out_samples,
                  int16_t **out_pcm)
{
    if (!rawdata || !out_pcm || !out_rate || !out_samples)
        return Q_ERR(EINVAL);

    *out_pcm = NULL;
    *out_rate = 0;
    *out_samples = 0;

    if (length <= 4)
        return Q_ERR_INVALID_FORMAT;

    const byte *p = (const byte *)rawdata;
    uint32_t rate = sof_u32(p);
    if (rate < SOF_ADP_MIN_RATE || rate > SOF_ADP_MAX_RATE)
        return Q_ERR_INVALID_FORMAT;

    size_t data_bytes = length - 4;
    if (data_bytes > (size_t)(INT_MAX / 4))
        return Q_ERR_INVALID_FORMAT;

    size_t total_samples = data_bytes * 2u;
    int16_t *pcm = Z_Malloc(total_samples * sizeof(int16_t));
    if (!pcm)
        return Q_ERR(ENOMEM);

    int32_t predictor = 0;
    int step_index = 0;
    size_t out_idx = 0;

    for (size_t i = 4; i < length; i++) {
        uint8_t b = p[i];
        uint8_t nibs[2] = { (uint8_t)((b >> 4) & 0x0Fu), (uint8_t)(b & 0x0Fu) };
        for (int n = 0; n < 2; n++) {
            uint8_t code = nibs[n];
            int32_t step = sof_ima_step_table[step_index];
            int32_t diff = step >> 3;
            if (code & 4u) diff += step;
            if (code & 2u) diff += step >> 1;
            if (code & 1u) diff += step >> 2;
            if (code & 8u)
                predictor -= diff;
            else
                predictor += diff;
            if (predictor > 32767) predictor = 32767;
            else if (predictor < -32768) predictor = -32768;

            pcm[out_idx++] = (int16_t)predictor;

            step_index += sof_ima_index_table[code];
            if (step_index < 0) step_index = 0;
            else if (step_index > 88) step_index = 88;
        }
    }

    *out_rate = (int)rate;
    *out_samples = (int)total_samples;
    *out_pcm = pcm;
    return Q_ERR_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Skybox script parser (pics/sky/<name>.txt -> 6 face paths)
 * ------------------------------------------------------------------------- */
bool SoF_ParseSkyScript(const char *text, size_t length, sof_sky_script_t *out)
{
    if (!text || !length || !out)
        return false;

    memset(out, 0, sizeof(*out));
    int face = 0;
    size_t pos = 0;

    while (pos < length && face < 6) {
        while (pos < length &&
               (text[pos] == ' ' || text[pos] == '\t' ||
                text[pos] == '\r' || text[pos] == '\n')) {
            pos++;
        }
        if (pos >= length)
            break;

        size_t start = pos;
        while (pos < length && text[pos] != '\r' && text[pos] != '\n')
            pos++;

        size_t end = pos;
        while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t'))
            end--;

        size_t len = end - start;
        if (len == 0)
            continue;
        if (text[start] == ';' || text[start] == '#' ||
            (len >= 2 && text[start] == '/' && text[start + 1] == '/'))
            continue;

        char line[MAX_QPATH];
        if (len >= sizeof(line))
            len = sizeof(line) - 1;
        for (size_t i = 0; i < len; i++) {
            char c = text[start + i];
            line[i] = (c == '\\') ? '/' : c;
        }
        line[len] = '\0';

        if (!Q_stricmp(line, "none") || !Q_stricmp(line, "null")) {
            out->faces[face][0] = '\0';
        } else if (!strstr(line, "..") && line[0] != '/' && !strchr(line, ':')) {
            Q_strlcpy(out->faces[face], line, sizeof(out->faces[face]));
        }
        face++;
    }

    out->valid = (face >= 5);
    return out->valid;
}

/* -------------------------------------------------------------------------
 * Raven .fnt proportional bitmap font (224 * 28 = 6272 bytes)
 * ------------------------------------------------------------------------- */
int SoF_ParseFNT(const void *rawdata, size_t length, sof_font_t *out)
{
    if (!rawdata || !out)
        return Q_ERR(EINVAL);

    memset(out, 0, sizeof(*out));
    if (length < SOF_FNT_FILE_SIZE)
        return Q_ERR_INVALID_FORMAT;

    const byte *p = (const byte *)rawdata;
    for (int i = 0; i < SOF_FNT_NUM_CHARS; i++) {
        const byte *e = p + (size_t)i * SOF_FNT_ENTRY_SIZE;
        sof_fnt_glyph_t *g = &out->glyphs[i];
        g->u1       = sof_f32(e + 0);
        g->v1       = sof_f32(e + 4);
        g->u2       = sof_f32(e + 8);
        g->v2       = sof_f32(e + 12);
        g->width    = sof_i32(e + 16);
        g->height   = sof_i32(e + 20);
        g->y_offset = sof_i32(e + 24);
        if (!isfinite(g->u1) || !isfinite(g->v1) ||
            !isfinite(g->u2) || !isfinite(g->v2) ||
            g->width < 0 || g->width > 512 ||
            g->height < 0 || g->height > 512) {
            memset(out, 0, sizeof(*out));
            return Q_ERR_INVALID_FORMAT;
        }
    }

    out->valid = true;
    return Q_ERR_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Raven ROFF v1 (.rof) motion script
 * Header (16 bytes):
 *   0x00: char ident[4] = "ROFF"
 *   0x04: uint32 version = 1
 *   0x08: float fps (or duration / count)
 *   0x0C: uint32 num_frames (or reserved)
 * Note: SoF ROFF v1 frames are 6 floats (origin_delta[3], angle_delta[3]) = 24B.
 * ------------------------------------------------------------------------- */
int SoF_ParseROFF(const void *rawdata, size_t length, sof_roff_t *out)
{
    if (!rawdata || !out)
        return Q_ERR(EINVAL);

    memset(out, 0, sizeof(*out));
    if (length < 16)
        return Q_ERR_INVALID_FORMAT;

    const byte *p = (const byte *)rawdata;
    if (memcmp(p, SOF_ROFF_MAGIC, 4) != 0)
        return Q_ERR_INVALID_FORMAT;

    uint32_t ver = sof_u32(p + 4);
    if (ver != SOF_ROFF_VERSION)
        return Q_ERR_INVALID_FORMAT;

    float fps = sof_f32(p + 8);
    if (!isfinite(fps) || fps <= 0.0f || fps > 1000.0f)
        fps = 16.0f;

    /* Header is 16 bytes or 48 bytes depending on variant; derive frame count
     * cleanly from payload when reserved/count at offset 12 is zero. */
    uint32_t hdr_frames = sof_u32(p + 12);
    size_t data_ofs = 16;
    uint32_t num_frames = hdr_frames;
    if (num_frames == 0) {
        if (length >= 48 && ((length - 48) % 24u) == 0) {
            data_ofs = 48;
            num_frames = (uint32_t)((length - 48) / 24u);
        } else {
            num_frames = (uint32_t)((length - 16) / 24u);
        }
    }
    if (num_frames > SOF_ROFF_MAX_FRAMES ||
        data_ofs + (size_t)num_frames * 24u > length)
        return Q_ERR_INVALID_FORMAT;

    if (num_frames > 0) {
        out->frames = Z_Malloc((size_t)num_frames * sizeof(*out->frames));
        if (!out->frames)
            return Q_ERR(ENOMEM);
        for (uint32_t i = 0; i < num_frames; i++) {
            const byte *fp = p + data_ofs + (size_t)i * 24u;
            for (int a = 0; a < 3; a++) {
                float od = sof_f32(fp + a * 4);
                float ad = sof_f32(fp + 12 + a * 4);
                out->frames[i].origin_delta[a] = isfinite(od) ? od : 0.0f;
                out->frames[i].angle_delta[a]  = isfinite(ad) ? ad : 0.0f;
            }
        }
    }

    out->fps = fps;
    out->num_frames = num_frames;
    return Q_ERR_SUCCESS;
}

void SoF_FreeROFF(sof_roff_t *roff)
{
    if (!roff)
        return;
    Z_Free(roff->frames);
    memset(roff, 0, sizeof(*roff));
}

/* -------------------------------------------------------------------------
 * Raven Strip (.sp) localization string package parser
 * ------------------------------------------------------------------------- */
static void sof_extract_quoted(const char *line, char *dst, size_t dst_size)
{
    dst[0] = '\0';
    const char *q1 = strchr(line, '"');
    if (!q1)
        return;
    q1++;
    size_t out = 0;
    while (*q1 && *q1 != '"' && out + 1 < dst_size) {
        if (*q1 == '\\' && q1[1]) {
            q1++;
            if (*q1 == 'n') dst[out++] = '\n';
            else if (*q1 == 't') dst[out++] = '\t';
            else dst[out++] = *q1;
            q1++;
        } else {
            dst[out++] = *q1++;
        }
    }
    dst[out] = '\0';
}

int SoF_ParseStripPackage(const char *text, size_t length, sof_strip_pkg_t *out)
{
    if (!text || !out)
        return Q_ERR(EINVAL);

    memset(out, 0, sizeof(*out));
    if (length == 0)
        return Q_ERR_INVALID_FORMAT;

    /* Copy into NUL-terminated scratch buffer for clean line scanning */
    char *buf = Z_Malloc(length + 1);
    if (!buf)
        return Q_ERR(ENOMEM);
    memcpy(buf, text, length);
    buf[length] = '\0';

    bool saw_version = false;
    bool in_entry = false;
    uint32_t capacity = 0;
    sof_strip_entry_t cur;
    memset(&cur, 0, sizeof(cur));

    char *p = buf;
    while (*p) {
        char *eol = p;
        while (*eol && *eol != '\r' && *eol != '\n')
            eol++;
        char saved = *eol;
        *eol = '\0';

        char *s = p;
        while (*s == ' ' || *s == '\t')
            s++;

        if (!Q_strncasecmp(s, "VERSION", 7) && (s[7] == ' ' || s[7] == '\t')) {
            saw_version = true;
        } else if (!in_entry && !Q_strncasecmp(s, "ID", 2) && (s[2] == ' ' || s[2] == '\t')) {
            out->id = atoi(s + 2);
        } else if (!in_entry && !Q_strncasecmp(s, "REFERENCE", 9) && (s[9] == ' ' || s[9] == '\t')) {
            char *r = s + 9;
            while (*r == ' ' || *r == '\t') r++;
            Q_strlcpy(out->reference, r, sizeof(out->reference));
        } else if (!Q_strncasecmp(s, "INDEX", 5) && (s[5] == ' ' || s[5] == '\t')) {
            memset(&cur, 0, sizeof(cur));
            cur.index = atoi(s + 5);
            in_entry = true;
        } else if (in_entry && s[0] == '}') {
            if (out->count < SOF_STRIP_MAX_ENTRIES) {
                if (out->count >= capacity) {
                    uint32_t new_cap = capacity ? capacity * 2u : 16u;
                    if (new_cap > SOF_STRIP_MAX_ENTRIES)
                        new_cap = SOF_STRIP_MAX_ENTRIES;
                    sof_strip_entry_t *grown = Z_Malloc((size_t)new_cap * sizeof(*grown));
                    if (out->entries) {
                        memcpy(grown, out->entries, (size_t)out->count * sizeof(*grown));
                        Z_Free(out->entries);
                    }
                    out->entries = grown;
                    capacity = new_cap;
                }
                out->entries[out->count++] = cur;
            }
            in_entry = false;
        } else if (in_entry) {
            if (!Q_strncasecmp(s, "REFERENCE", 9) && (s[9] == ' ' || s[9] == '\t')) {
                char *r = s + 9;
                while (*r == ' ' || *r == '\t') r++;
                /* Trim trailing whitespace */
                size_t rlen = strlen(r);
                while (rlen > 0 && (r[rlen - 1] == ' ' || r[rlen - 1] == '\t'))
                    r[--rlen] = '\0';
                Q_strlcpy(cur.reference, r, sizeof(cur.reference));
            } else if (!Q_strncasecmp(s, "TEXT_ENGLISH", 12)) {
                sof_extract_quoted(s + 12, cur.text, sizeof(cur.text));
            } else if (!cur.text[0] && !Q_strncasecmp(s, "TEXT_LANGUAGE1", 14)) {
                sof_extract_quoted(s + 14, cur.text, sizeof(cur.text));
            }
        }

        if (!saved)
            break;
        p = eol + 1;
        if (saved == '\r' && *p == '\n')
            p++;
    }

    Z_Free(buf);

    if (!saw_version) {
        SoF_FreeStripPackage(out);
        return Q_ERR_INVALID_FORMAT;
    }
    return Q_ERR_SUCCESS;
}

void SoF_FreeStripPackage(sof_strip_pkg_t *pkg)
{
    if (!pkg)
        return;
    Z_Free(pkg->entries);
    memset(pkg, 0, sizeof(*pkg));
}

const char *SoF_LookupStripString(const sof_strip_pkg_t *pkg, const char *reference)
{
    if (!pkg || !reference || !reference[0])
        return NULL;
    for (uint32_t i = 0; i < pkg->count; i++) {
        if (!Q_stricmp(pkg->entries[i].reference, reference))
            return pkg->entries[i].text;
    }
    return NULL;
}

/* -------------------------------------------------------------------------
 * Raven .dms Dynamic Music Script & Streaming Split-Stereo .adp Decoder
 * ------------------------------------------------------------------------- */
static bool sof_dms_validate_path(const char *src, char *dst, size_t dst_size)
{
    if (!src || !src[0] || !dst || dst_size < 4)
        return false;

    size_t len = strlen(src);
    if (len == 0 || len >= dst_size)
        return false;

    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        if ((unsigned char)c < 0x20 || c == ':')
            return false;
        dst[i] = (c == '\\') ? '/' : c;
    }
    dst[len] = '\0';

    if (dst[0] == '/' || strstr(dst, ".."))
        return false;
    return true;
}

int SoF_ParseDMS(const void *rawdata, size_t length, sof_dms_t *out)
{
    if (!out)
        return Q_ERR(EINVAL);
    memset(out, 0, sizeof(*out));
    if (!rawdata || length < 9u)
        return Q_ERR_INVALID_FORMAT;

    const byte *p = (const byte *)rawdata;
    uint8_t ver = p[0];
    uint32_t count = (uint32_t)p[1] | ((uint32_t)p[2] << 8) | ((uint32_t)p[3] << 16);
    if (ver == 0 || ver > 32 || count == 0 || count > SOF_DMS_MAX_TRACKS)
        return Q_ERR_INVALID_FORMAT;

    out->version = ver;
    memcpy(out->header_params, p + 4, sizeof(out->header_params));

    size_t pos = 9u;
    for (uint32_t i = 0; i < count; i++) {
        const byte *z1 = memchr(p + pos, '\0', length - pos);
        if (!z1)
            return Q_ERR_INVALID_FORMAT;
        size_t l1 = (size_t)(z1 - (p + pos));
        if (l1 == 0 || l1 >= MAX_QPATH)
            return Q_ERR_INVALID_FORMAT;
        const char *left_raw = (const char *)(p + pos);
        pos += l1 + 1u;

        if (pos >= length)
            return Q_ERR_INVALID_FORMAT;
        const byte *z2 = memchr(p + pos, '\0', length - pos);
        if (!z2)
            return Q_ERR_INVALID_FORMAT;
        size_t l2 = (size_t)(z2 - (p + pos));
        if (l2 == 0 || l2 >= MAX_QPATH)
            return Q_ERR_INVALID_FORMAT;
        const char *right_raw = (const char *)(p + pos);
        pos += l2 + 1u;

        if (length - pos < SOF_DMS_META_SIZE)
            return Q_ERR_INVALID_FORMAT;

        sof_dms_track_t *tr = &out->tracks[i];
        if (!sof_dms_validate_path(left_raw, tr->left_path, sizeof(tr->left_path)) ||
            !sof_dms_validate_path(right_raw, tr->right_path, sizeof(tr->right_path))) {
            return Q_ERR_INVALID_FORMAT;
        }

        tr->mood_type = p[pos + 0];
        tr->script_id = p[pos + 1];
        /* Dynamic tension (1) and action (3) moods always loop; scripted tracks
         * (mood_type == 0) honor meta[2] (0 = one-shot intro/explosion, 1 = loop). */
        tr->loop = (tr->mood_type != 0) ? true : (p[pos + 2] != 0);
        tr->volume = p[pos + 3];
        pos += SOF_DMS_META_SIZE;
    }

    out->num_tracks = count;
    return Q_ERR_SUCCESS;
}

sof_music_mood_t SoF_MusicMoodFromName(const char *name)
{
    if (!name || !name[0])
        return SOF_MUSIC_MOOD_DEFAULT;
    if (!Q_stricmp(name, "intro"))
        return SOF_MUSIC_MOOD_INTRO;
    if (!Q_stricmp(name, "tension") || !Q_stricmp(name, "normal") || !Q_stricmp(name, "calm"))
        return SOF_MUSIC_MOOD_TENSION;
    if (!Q_stricmp(name, "action") || !Q_stricmp(name, "combat"))
        return SOF_MUSIC_MOOD_ACTION;
    return SOF_MUSIC_MOOD_DEFAULT;
}

int SoF_DMS_SelectTrack(const sof_dms_t *dms, sof_music_mood_t mood)
{
    if (!dms || dms->num_tracks == 0)
        return -1;

    if (mood == SOF_MUSIC_MOOD_INTRO) {
        for (uint32_t i = 0; i < dms->num_tracks; i++) {
            const sof_dms_track_t *tr = &dms->tracks[i];
            if (tr->mood_type == 0 && !tr->loop &&
                (tr->script_id == 1 || Q_stristr(tr->left_path, "intro"))) {
                return (int)i;
            }
        }
        /* Fall through to tension if no dedicated intro track exists */
        mood = SOF_MUSIC_MOOD_TENSION;
    }

    if (mood == SOF_MUSIC_MOOD_ACTION) {
        for (uint32_t i = 0; i < dms->num_tracks; i++) {
            if (dms->tracks[i].mood_type == 3)
                return (int)i;
        }
        for (uint32_t i = 0; i < dms->num_tracks; i++) {
            if (Q_stristr(dms->tracks[i].left_path, "action") ||
                Q_stristr(dms->tracks[i].left_path, "boss")) {
                return (int)i;
            }
        }
        mood = SOF_MUSIC_MOOD_TENSION;
    }

    if (mood == SOF_MUSIC_MOOD_TENSION || mood == SOF_MUSIC_MOOD_DEFAULT) {
        for (uint32_t i = 0; i < dms->num_tracks; i++) {
            if (dms->tracks[i].mood_type == 1)
                return (int)i;
        }
        for (uint32_t i = 0; i < dms->num_tracks; i++) {
            if (Q_stristr(dms->tracks[i].left_path, "tension"))
                return (int)i;
        }
        for (uint32_t i = 0; i < dms->num_tracks; i++) {
            if (dms->tracks[i].loop)
                return (int)i;
        }
    }

    return 0;
}

int SoF_ADPStream_Init(sof_adp_stream_t *st, const void *rawdata, size_t length)
{
    if (!st)
        return Q_ERR(EINVAL);
    memset(st, 0, sizeof(*st));
    if (!rawdata || length <= 4u)
        return Q_ERR_INVALID_FORMAT;

    const byte *p = (const byte *)rawdata;
    uint32_t rate = sof_u32(p);
    if (rate < SOF_ADP_MIN_RATE || rate > SOF_ADP_MAX_RATE)
        return Q_ERR_INVALID_FORMAT;

    st->data = p;
    st->length = length;
    st->rate = (int)rate;
    st->byte_pos = 4u;
    st->nibble_pos = 0;
    st->predictor = 0;
    st->step_index = 0;
    return Q_ERR_SUCCESS;
}

void SoF_ADPStream_Reset(sof_adp_stream_t *st)
{
    if (!st)
        return;
    st->byte_pos = 4u;
    st->nibble_pos = 0;
    st->predictor = 0;
    st->step_index = 0;
}

static inline bool sof_adp_next_sample(sof_adp_stream_t *st, int16_t *out_sample)
{
    if (!st || !st->data || st->byte_pos >= st->length)
        return false;

    uint8_t b = st->data[st->byte_pos];
    uint8_t code = (st->nibble_pos == 0) ? (uint8_t)((b >> 4) & 0x0Fu) : (uint8_t)(b & 0x0Fu);
    if (st->nibble_pos == 0) {
        st->nibble_pos = 1;
    } else {
        st->nibble_pos = 0;
        st->byte_pos++;
    }

    int32_t step = sof_ima_step_table[st->step_index];
    int32_t diff = step >> 3;
    if (code & 4u) diff += step;
    if (code & 2u) diff += step >> 1;
    if (code & 1u) diff += step >> 2;
    if (code & 8u)
        st->predictor -= diff;
    else
        st->predictor += diff;
    if (st->predictor > 32767) st->predictor = 32767;
    else if (st->predictor < -32768) st->predictor = -32768;

    st->step_index += sof_ima_index_table[code];
    if (st->step_index < 0) st->step_index = 0;
    else if (st->step_index > 88) st->step_index = 88;

    *out_sample = (int16_t)st->predictor;
    return true;
}

int SoF_ADPStream_DecodeStereo(sof_adp_stream_t *left,
                               sof_adp_stream_t *right,
                               int16_t *out_interleaved,
                               int max_frames)
{
    if (!left || !out_interleaved || max_frames <= 0)
        return 0;

    int frames = 0;
    while (frames < max_frames) {
        int16_t ls = 0, rs = 0;
        bool has_l = sof_adp_next_sample(left, &ls);
        bool has_r = false;
        if (right && right->data) {
            has_r = sof_adp_next_sample(right, &rs);
        } else if (has_l) {
            rs = ls;
            has_r = true;
        }
        if (!has_l && !has_r)
            break;
        out_interleaved[frames * 2 + 0] = ls;
        out_interleaved[frames * 2 + 1] = rs;
        frames++;
    }
    return frames;
}
