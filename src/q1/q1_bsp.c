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

#include "q1/q1_bsp.h"
#include "q1/h2_defs.h"
#include "q1/q1_wad.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/mdfour.h"
#include "common/relight.h"
#include "common/utils.h"
#include "common/zone.h"
#include "renderer/fog_params.h"
#include "system/hunk.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define Q1_BSP_ALIGN    64
#define Q1_QLIT_IDENT   MakeLittleLong('Q', 'L', 'I', 'T')
#define Q1_LIT2_VERSION 0x00010002u

#define Q1_ALLOC(size)  Hunk_Alloc(&bsp->hunk, (size), Q1_BSP_ALIGN)

#define Q1_ENSURE(cond, msg) \
    do { if (!(cond)) { Com_SetLastError(va("%s: %s", __func__, (msg))); ret = Q_ERR_INVALID_FORMAT; goto fail; } } while (0)

typedef enum {
    Q1_FMT_BSP29 = 0,
    Q1_FMT_2PSB  = 1,
    Q1_FMT_BSP2  = 2,
} q1_bsp_fmt_t;

typedef struct {
    uint32_t ofs;
    uint32_t len;
} q1_bspx_slice_t;

typedef struct {
    bool            found_header;
    q1_bspx_slice_t rgblighting;
    q1_bspx_slice_t lighting_e5bgr9;
    q1_bspx_slice_t decoupled_lm;
    q1_bspx_slice_t lmshift;
    q1_bspx_slice_t lightgrid;
    q1_bspx_slice_t brushlist;
    q1_bspx_slice_t facenormals;
    q1_bspx_slice_t deluxemap;
} q1_bspx_dir_t;

q1_liquid_type_t Q1_BSP_ClassifyLiquid(const char *texname)
{
    if (!texname || (texname[0] != '*' && texname[0] != '!')) {
        return Q1_LIQUID_NONE;
    }
    const char *n = texname + 1;
    if (Q_stristr(n, "lava")) {
        return Q1_LIQUID_LAVA;
    }
    if (Q_stristr(n, "slime")) {
        return Q1_LIQUID_SLIME;
    }
    if (Q_stristr(n, "tele")) {
        return Q1_LIQUID_TELE;
    }
    return Q1_LIQUID_WATER;
}

static const float k_rgb9e5_exp_scales[32] = {
    1.0f / 16777216.0f, 1.0f / 8388608.0f, 1.0f / 4194304.0f, 1.0f / 2097152.0f,
    1.0f / 1048576.0f,  1.0f / 524288.0f,  1.0f / 262144.0f,  1.0f / 131072.0f,
    1.0f / 65536.0f,    1.0f / 32768.0f,   1.0f / 16384.0f,   1.0f / 8192.0f,
    1.0f / 4096.0f,     1.0f / 2048.0f,    1.0f / 1024.0f,    1.0f / 512.0f,
    1.0f / 256.0f,      1.0f / 128.0f,     1.0f / 64.0f,      1.0f / 32.0f,
    1.0f / 16.0f,       1.0f / 8.0f,       1.0f / 4.0f,       1.0f / 2.0f,
    1.0f,               2.0f,              4.0f,              8.0f,
    16.0f,              32.0f,             64.0f,             128.0f
};

void Q1_BSP_DecodeRGB9E5Float(uint32_t packed, float out_rgb[3])
{
    const uint32_t rm = packed & 0x1ffu;
    const uint32_t gm = (packed >> 9) & 0x1ffu;
    const uint32_t bm = (packed >> 18) & 0x1ffu;
    const float scale = k_rgb9e5_exp_scales[(packed >> 27) & 0x1fu];

    out_rgb[0] = (float)rm * scale;
    out_rgb[1] = (float)gm * scale;
    out_rgb[2] = (float)bm * scale;
}

void Q1_BSP_DecodeRGB9E5(uint32_t packed, byte out_rgb[3])
{
    float rgb[3];
    Q1_BSP_DecodeRGB9E5Float(packed, rgb);

    float r = rgb[0] * 255.0f;
    float g = rgb[1] * 255.0f;
    float b = rgb[2] * 255.0f;

    float max_c = r;
    if (g > max_c) max_c = g;
    if (b > max_c) max_c = b;
    if (max_c > 255.0f) {
        float inv = 255.0f / max_c;
        r *= inv;
        g *= inv;
        b *= inv;
    }

    out_rgb[0] = (byte)Q_clip((int)(r + 0.5f), 0, 255);
    out_rgb[1] = (byte)Q_clip((int)(g + 0.5f), 0, 255);
    out_rgb[2] = (byte)Q_clip((int)(b + 0.5f), 0, 255);
}

static const char *Q1_WS_NextToken(const char *p, char *out, size_t out_sz)
{
    size_t len = 0;
    out[0] = '\0';
    if (!p) return NULL;

skip:
    while ((unsigned char)*p <= ' ') {
        if (!*p) return NULL;
        p++;
    }
    if (p[0] == '/' && p[1] == '/') {
        while (*p && *p != '\n') p++;
        goto skip;
    }
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (len + 1 < out_sz) out[len++] = *p;
            p++;
        }
        if (*p == '"') p++;
        out[len] = '\0';
        return p;
    }
    if (*p == '{' || *p == '}') {
        if (out_sz > 1) {
            out[0] = *p;
            out[1] = '\0';
        }
        return p + 1;
    }
    while ((unsigned char)*p > ' ' && *p != '{' && *p != '}') {
        if (len + 1 < out_sz) out[len++] = *p;
        p++;
    }
    out[len] = '\0';
    return p;
}

static const char *Q1_WS_NextTokenBounded(const char *p, const char *end,
                                          char *out, size_t out_sz)
{
    size_t len = 0;
    out[0] = '\0';
    if (!p || p >= end) return NULL;

skip:
    while (p < end && (unsigned char)*p <= ' ') {
        if (!*p) return NULL;
        p++;
    }
    if (p >= end || !*p) return NULL;
    if (p + 1 < end && p[0] == '/' && p[1] == '/') {
        while (p < end && *p && *p != '\n') p++;
        goto skip;
    }
    if (*p == '"') {
        p++;
        while (p < end && *p && *p != '"') {
            if (len + 1 < out_sz) out[len++] = *p;
            p++;
        }
        if (p < end && *p == '"') p++;
        out[len] = '\0';
        return p;
    }
    if (*p == '{' || *p == '}') {
        if (out_sz > 1) {
            out[0] = *p;
            out[1] = '\0';
        }
        return p + 1;
    }
    while (p < end && (unsigned char)*p > ' ' && *p != '{' && *p != '}') {
        if (len + 1 < out_sz) out[len++] = *p;
        p++;
    }
    out[len] = '\0';
    return p;
}

bool Q1_BSP_ValidateExternalEnt(const char *ent_data, size_t ent_len,
                                uint32_t num_models, int *out_bad_submodel)
{
    if (out_bad_submodel) {
        *out_bad_submodel = -1;
    }
    if (!ent_data || ent_len == 0 || num_models == 0) {
        return false;
    }

    const char *p = ent_data;
    const char *end = ent_data + ent_len;
    char key[256];
    char val[256];
    int entity_count = 0;

    for (;;) {
        p = Q1_WS_NextTokenBounded(p, end, key, sizeof(key));
        if (!p) {
            break;
        }
        if (strcmp(key, "{") != 0) {
            return false;
        }
        entity_count++;

        for (;;) {
            p = Q1_WS_NextTokenBounded(p, end, key, sizeof(key));
            if (!p) {
                return false;
            }
            if (strcmp(key, "}") == 0) {
                break;
            }
            if (strcmp(key, "{") == 0) {
                return false;
            }
            p = Q1_WS_NextTokenBounded(p, end, val, sizeof(val));
            if (!p || strcmp(val, "{") == 0 || strcmp(val, "}") == 0) {
                return false;
            }
            if (!Q_stricmp(key, "model") && val[0] == '*') {
                char *num_end = NULL;
                long sub = strtol(val + 1, &num_end, 10);
                if (!num_end || num_end == val + 1 || *num_end != '\0' ||
                    sub < 0 || (uint64_t)sub >= (uint64_t)num_models) {
                    if (out_bad_submodel && num_end && num_end != val + 1 &&
                        *num_end == '\0' && sub >= 0 && sub <= INT_MAX) {
                        *out_bad_submodel = (int)sub;
                    }
                    return false;
                }
            }
        }
    }

    return entity_count > 0;
}

void Q1_BSP_ParseWorldspawnMeta(const char *entitystring, q1_worldspawn_meta_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->wateralpha = 1.0f;
    out->lavaalpha = 1.0f;
    out->slimealpha = 1.0f;
    out->telealpha = 1.0f;
    out->skyfog = 0.5f;

    if (!entitystring || !entitystring[0]) return;

    char tok[256];
    const char *p = Q1_WS_NextToken(entitystring, tok, sizeof(tok));
    if (!p || tok[0] != '{') return;

    bool have_fog_key = false;
    bool have_fog_density = false;
    bool have_fog_colour = false;
    float ad_fog_density = 0.0f;
    vec3_t ad_fog_colour = { 0.3f, 0.3f, 0.3f };
    bool have_hf_density = false;
    bool have_hf_falloff = false;
    bool have_hf_start_col = false;
    bool have_hf_end_col = false;
    VectorSet(out->heightfog_start_color, 0.3f, 0.3f, 0.3f);
    VectorSet(out->heightfog_end_color, 0.3f, 0.3f, 0.3f);

    while ((p = Q1_WS_NextToken(p, tok, sizeof(tok))) != NULL) {
        if (tok[0] == '}') break;

        char key[128];
        Q_strlcpy(key, tok, sizeof(key));
        size_t klen = strlen(key);
        while (klen > 0 && key[klen - 1] == ' ') key[--klen] = '\0';

        char val[256];
        p = Q1_WS_NextToken(p, val, sizeof(val));
        if (!p || val[0] == '}') break;

        if (!Q_stricmp(key, "sky") || !Q_stricmp(key, "skyname")) {
            Q_strlcpy(out->sky, val, sizeof(out->sky));
        } else if (!Q_stricmp(key, "fog") || !Q_stricmp(key, "_fog")) {
            float d = 0.0f, r = 0.3f, g = 0.3f, b = 0.3f;
            int n = sscanf(val, "%f %f %f %f", &d, &r, &g, &b);
            if (n >= 1 && isfinite(d) && d >= 0.0f) {
                out->has_fog = true;
                have_fog_key = true;
                out->fog_density = d;
                if (n >= 4) {
                    R_Fog_NormalizeRgb(r, g, b, out->fog_color);
                    out->has_fog_color = true;
                } else {
                    VectorSet(out->fog_color, 0.3f, 0.3f, 0.3f);
                }
            }
        } else if (!Q_stricmp(key, "fog_density")) {
            float d = (float)atof(val);
            if (isfinite(d) && d >= 0.0f) {
                ad_fog_density = d;
                have_fog_density = true;
            }
        } else if (!Q_stricmp(key, "fog_colour") || !Q_stricmp(key, "fog_color")) {
            float r = 0.3f, g = 0.3f, b = 0.3f;
            if (sscanf(val, "%f %f %f", &r, &g, &b) == 3) {
                R_Fog_NormalizeRgb(r, g, b, ad_fog_colour);
                have_fog_colour = true;
            }
        } else if (!Q_stricmp(key, "skyfog") || !Q_stricmp(key, "_skyfog") ||
                   !Q_stricmp(key, "skyfog_density") || !Q_stricmp(key, "fog_sky_factor")) {
            float sf = (float)atof(val);
            if (isfinite(sf)) {
                out->has_skyfog = true;
                out->skyfog = Q_clipf(sf, 0.0f, 1.0f);
            }
        } else if (!Q_stricmp(key, "heightfog_density")) {
            float d = (float)atof(val);
            if (isfinite(d) && d >= 0.0f) {
                out->heightfog_density = d;
                have_hf_density = true;
            }
        } else if (!Q_stricmp(key, "heightfog_falloff")) {
            float f = (float)atof(val);
            if (isfinite(f) && f >= 0.0f) {
                out->heightfog_falloff = f;
                have_hf_falloff = true;
            }
        } else if (!Q_stricmp(key, "heightfog_start_color") ||
                   !Q_stricmp(key, "heightfog_start_colour")) {
            float r = 0.3f, g = 0.3f, b = 0.3f;
            if (sscanf(val, "%f %f %f", &r, &g, &b) == 3) {
                R_Fog_NormalizeRgb(r, g, b, out->heightfog_start_color);
                have_hf_start_col = true;
            }
        } else if (!Q_stricmp(key, "heightfog_start_dist")) {
            float dist = (float)atof(val);
            if (isfinite(dist)) {
                out->heightfog_start_dist = dist;
            }
        } else if (!Q_stricmp(key, "heightfog_end_color") ||
                   !Q_stricmp(key, "heightfog_end_colour")) {
            float r = 0.3f, g = 0.3f, b = 0.3f;
            if (sscanf(val, "%f %f %f", &r, &g, &b) == 3) {
                R_Fog_NormalizeRgb(r, g, b, out->heightfog_end_color);
                have_hf_end_col = true;
            }
        } else if (!Q_stricmp(key, "heightfog_end_dist")) {
            float dist = (float)atof(val);
            if (isfinite(dist)) {
                out->heightfog_end_dist = dist;
            }
        } else if (!Q_stricmp(key, "wateralpha") || !Q_stricmp(key, "water_alpha")) {
            out->has_wateralpha = true;
            out->wateralpha = Q_clipf((float)atof(val), 0.0f, 1.0f);
        } else if (!Q_stricmp(key, "lavaalpha") || !Q_stricmp(key, "lava_alpha")) {
            out->has_lavaalpha = true;
            out->lavaalpha = Q_clipf((float)atof(val), 0.0f, 1.0f);
        } else if (!Q_stricmp(key, "slimealpha") || !Q_stricmp(key, "slime_alpha")) {
            out->has_slimealpha = true;
            out->slimealpha = Q_clipf((float)atof(val), 0.0f, 1.0f);
        } else if (!Q_stricmp(key, "telealpha") || !Q_stricmp(key, "tele_alpha")) {
            out->has_telealpha = true;
            out->telealpha = Q_clipf((float)atof(val), 0.0f, 1.0f);
        } else if (!Q_stricmp(key, "midi")) {
            Q_strlcpy(out->midi, val, sizeof(out->midi));
        } else if (!Q_stricmp(key, "music")) {
            Q_strlcpy(out->music, val, sizeof(out->music));
        } else if (!Q_stricmp(key, "cd")) {
            out->cd_track = atoi(val);
        } else if (!Q_stricmp(key, "wad") || !Q_stricmp(key, "_wad")) {
            Q_strlcpy(out->wad, val, sizeof(out->wad));
        }
    }

    if (!have_fog_key) {
        if (have_fog_density) {
            out->has_fog = true;
            out->fog_density = ad_fog_density;
            if (have_fog_colour) {
                VectorCopy(ad_fog_colour, out->fog_color);
                out->has_fog_color = true;
            } else {
                VectorSet(out->fog_color, 0.3f, 0.3f, 0.3f);
            }
        } else if (have_fog_colour) {
            VectorCopy(ad_fog_colour, out->fog_color);
            out->has_fog_color = true;
        }
    }

    if (have_hf_density && have_hf_falloff &&
        out->heightfog_density > 0.0f && out->heightfog_falloff > 0.0f) {
        out->has_heightfog = true;
        if (have_hf_start_col && !have_hf_end_col) {
            VectorCopy(out->heightfog_start_color, out->heightfog_end_color);
        } else if (!have_hf_start_col && have_hf_end_col) {
            VectorCopy(out->heightfog_end_color, out->heightfog_start_color);
        }
    }
}

static void Q1_ScanBSPX(const byte *buf, size_t filelen, uint64_t max_lump_end, q1_bspx_dir_t *out)
{
    memset(out, 0, sizeof(*out));
    uint64_t pos = (max_lump_end + 3ULL) & ~3ULL;
    if (pos >= filelen || filelen - pos < 8ULL) {
        return;
    }
    if (RL32(buf + pos) != BSPXHEADER) {
        return;
    }
    uint32_t num_lumps = RL32(buf + pos + 4);
    pos += 8;
    if (num_lumps == 0 || (uint64_t)num_lumps > (filelen - pos) / 32ULL) {
        Com_WPrintf("BSP_LoadQ1: malformed BSPX header (%u lumps)\n", num_lumps);
        return;
    }

    out->found_header = true;
    for (uint32_t i = 0; i < num_lumps; i++) {
        const byte *e = buf + pos + (size_t)i * 32;
        char lname[25];
        memcpy(lname, e, 24);
        lname[24] = '\0';
        uint32_t lofs = RL32(e + 24);
        uint32_t llen = RL32(e + 28);

        if (llen == 0 || (uint64_t)lofs + (uint64_t)llen > (uint64_t)filelen) {
            Com_DPrintf("BSP_LoadQ1: ignoring invalid/OOB BSPX lump '%s'\n", lname);
            continue;
        }

        q1_bspx_slice_t *dst = NULL;
        if (!strcmp(lname, "RGBLIGHTING"))          dst = &out->rgblighting;
        else if (!strcmp(lname, "LIGHTING_E5BGR9")) dst = &out->lighting_e5bgr9;
        else if (!strcmp(lname, "DECOUPLED_LM"))    dst = &out->decoupled_lm;
        else if (!strcmp(lname, "LMSHIFT"))         dst = &out->lmshift;
        else if (!strcmp(lname, "LIGHTGRID_OCTREE")) dst = &out->lightgrid;
        else if (!strcmp(lname, "BRUSHLIST"))       dst = &out->brushlist;
        else if (!strcmp(lname, "FACENORMALS"))     dst = &out->facenormals;
        else if (!strcmp(lname, "DELUXEMAP") || !strcmp(lname, "LIGHTINGDIR"))
                                                    dst = &out->deluxemap;

        if (dst && dst->len == 0) {
            dst->ofs = lofs;
            dst->len = llen;
        }
    }
}

#if USE_REF
#define Q1_LG_FLAG_OCCLUDED BIT(30)
#define Q1_LG_FLAG_LEAF     BIT(31)
#define Q1_LG_HEADER_SIZE   45u

#define Q1_LIGHTGRID_MAX_DEPTH 64

static bool Q1_ValidateLightgrid_r(lightgrid_t *grid, uint32_t nodenum, int depth)
{
    if (depth >= Q1_LIGHTGRID_MAX_DEPTH)
        return false;
    if (nodenum & Q1_LG_FLAG_OCCLUDED)
        return true;

    if (nodenum & Q1_LG_FLAG_LEAF)
        return (nodenum & ~Q1_LG_FLAG_LEAF) < grid->numleafs;

    if (nodenum >= grid->numnodes)
        return false;

    lightgrid_node_t *node = &grid->nodes[nodenum];
    /* point[0] is zero-initialized prior to loading points; use as visited marker */
    if (node->point[0])
        return false;
    node->point[0] = 1;

    for (int i = 0; i < 8; i++) {
        if (!Q1_ValidateLightgrid_r(grid, node->children[i], depth + 1))
            return false;
    }

    return true;
}

static size_t Q1_LightgridHunkBytes(const byte *in, size_t len)
{
    if (!in || len < Q1_LG_HEADER_SIZE) return 0;

    for (int i = 0; i < 3; i++) {
        float step = LongToFloat(RL32(in + i * 4));
        if (!isfinite(step) || step <= 0.0f) return 0;
        if (RL32(in + 12 + i * 4) == 0) return 0;
        if (!isfinite(LongToFloat(RL32(in + 24 + i * 4)))) return 0;
    }

    const uint32_t numstyles = in[36];
    if (numstyles == 0 || numstyles > MAX_LIGHTMAPS) return 0;

    const uint32_t numnodes = RL32(in + 41);
    if (numnodes > (len - Q1_LG_HEADER_SIZE) / 44) return 0;

    size_t pos = Q1_LG_HEADER_SIZE + (size_t)numnodes * 44;
    if (pos + 4 > len) return 0;

    const uint32_t numleafs = RL32(in + pos);
    pos += 4;
    if (numleafs == 0 || numleafs > (len - pos) / 24 || numleafs > (1u << 20)) return 0;

    uint64_t total_cells = 0;
    for (uint32_t i = 0; i < numleafs; i++) {
        if (pos + 24 > len) return 0;
        uint32_t sx = RL32(in + pos + 12);
        uint32_t sy = RL32(in + pos + 16);
        uint32_t sz = RL32(in + pos + 20);
        pos += 24;
        if (sx > 1024 || sy > 1024 || sz > 1024) return 0;
        uint64_t cells = (uint64_t)sx * (uint64_t)sy * (uint64_t)sz;
        if (cells > (1ULL << 22) || cells > (uint64_t)UINT32_MAX - total_cells) return 0;
        total_cells += cells;
        if (total_cells * (uint64_t)numstyles > (1ULL << 26)) return 0;
        for (uint64_t c = 0; c < cells; c++) {
            if (pos >= len) return 0;
            byte cnt = in[pos++];
            if (cnt == LIGHTGRID_STYLE_OCCLUDED) continue;
            if (cnt > numstyles) return 0;
            if ((uint64_t)cnt * 4ULL > len - pos) return 0;
            pos += (size_t)cnt * 4;
        }
    }

    const uint64_t total_slots = total_cells * (uint64_t)numstyles;
    return Q_ALIGN((size_t)numnodes * sizeof(lightgrid_node_t), Q1_BSP_ALIGN) +
           Q_ALIGN((size_t)numleafs * sizeof(lightgrid_leaf_t), Q1_BSP_ALIGN) +
           Q_ALIGN((size_t)total_slots * sizeof(lightgrid_sample_t), Q1_BSP_ALIGN) + 256;
}

static bool Q1_ParseLightgridOctree(bsp_t *bsp, const byte *in, size_t len)
{
    if (!in || len < Q1_LG_HEADER_SIZE) return false;
    lightgrid_t *grid = &bsp->lightgrid;
    memset(grid, 0, sizeof(*grid));

    for (int i = 0; i < 3; i++) {
        float step = LongToFloat(RL32(in + i * 4));
        float minv = LongToFloat(RL32(in + 24 + i * 4));
        uint32_t sz = RL32(in + 12 + i * 4);
        if (!isfinite(step) || step <= 0.0f || !isfinite(minv) || sz == 0) {
            memset(grid, 0, sizeof(*grid));
            return false;
        }
        grid->scale[i] = 1.0f / step;
        grid->size[i]  = sz;
        grid->mins[i]  = minv;
    }

    grid->numstyles = in[36];
    if (grid->numstyles == 0 || grid->numstyles > MAX_LIGHTMAPS) {
        memset(grid, 0, sizeof(*grid));
        return false;
    }
    grid->rootnode = RL32(in + 37);
    grid->numnodes = RL32(in + 41);
    if (grid->numnodes > (len - Q1_LG_HEADER_SIZE) / 44) {
        memset(grid, 0, sizeof(*grid));
        return false;
    }

    size_t pos = Q1_LG_HEADER_SIZE;
    if (grid->numnodes > 0) {
        grid->nodes = Q1_ALLOC((size_t)grid->numnodes * sizeof(lightgrid_node_t));
        memset(grid->nodes, 0, (size_t)grid->numnodes * sizeof(lightgrid_node_t));
        /* Load child links first so Q1_ValidateLightgrid_r can use point[0] as visited mark */
        for (uint32_t i = 0; i < grid->numnodes; i++) {
            for (int k = 0; k < 8; k++)
                grid->nodes[i].children[k] = RL32(in + pos + 12 + k * 4);
            pos += 44;
        }
    }

    if (pos + 4 > len) {
        memset(grid, 0, sizeof(*grid));
        return false;
    }
    grid->numleafs = RL32(in + pos);
    pos += 4;
    if (grid->numleafs == 0 || grid->numleafs > (len - pos) / 24 || grid->numleafs > (1u << 20)) {
        memset(grid, 0, sizeof(*grid));
        return false;
    }

    if (!Q1_ValidateLightgrid_r(grid, grid->rootnode, 0)) {
        Com_WPrintf("Q1 BSPX: bad LIGHTGRID_OCTREE structure\n");
        memset(grid, 0, sizeof(*grid));
        return false;
    }

    /* Populate node split points now that cycle validation is complete */
    if (grid->numnodes > 0) {
        size_t node_pos = Q1_LG_HEADER_SIZE;
        for (uint32_t i = 0; i < grid->numnodes; i++) {
            for (int k = 0; k < 3; k++)
                grid->nodes[i].point[k] = RL32(in + node_pos + k * 4);
            node_pos += 44;
        }
    }

    /* Count total cells and validate leaf payload bounds before allocating */
    size_t scan = pos;
    uint64_t total_cells = 0;
    for (uint32_t i = 0; i < grid->numleafs; i++) {
        if (scan + 24 > len) { memset(grid, 0, sizeof(*grid)); return false; }
        uint32_t sx = RL32(in + scan + 12);
        uint32_t sy = RL32(in + scan + 16);
        uint32_t sz = RL32(in + scan + 20);
        scan += 24;
        if (sx > 1024 || sy > 1024 || sz > 1024) { memset(grid, 0, sizeof(*grid)); return false; }
        uint64_t cells = (uint64_t)sx * (uint64_t)sy * (uint64_t)sz;
        if (cells > (1ULL << 22) || cells > (uint64_t)UINT32_MAX - total_cells) {
            memset(grid, 0, sizeof(*grid));
            return false;
        }
        total_cells += cells;
        if (total_cells * (uint64_t)grid->numstyles > (1ULL << 26)) {
            memset(grid, 0, sizeof(*grid));
            return false;
        }
        for (uint64_t c = 0; c < cells; c++) {
            if (scan >= len) { memset(grid, 0, sizeof(*grid)); return false; }
            byte cnt = in[scan++];
            if (cnt == LIGHTGRID_STYLE_OCCLUDED) continue;
            if (cnt > grid->numstyles) { memset(grid, 0, sizeof(*grid)); return false; }
            if ((uint64_t)cnt * 4ULL > len - scan) { memset(grid, 0, sizeof(*grid)); return false; }
            scan += (size_t)cnt * 4;
        }
    }

    /* grid->numsamples stores total cell count (matching src/common/bsp.c and BSP_LookupLightgrid) */
    grid->numsamples = (uint32_t)total_cells;
    size_t sample_bytes = (size_t)(total_cells * (uint64_t)grid->numstyles) * sizeof(lightgrid_sample_t);
    grid->leafs = Q1_ALLOC((size_t)grid->numleafs * sizeof(lightgrid_leaf_t));
    grid->samples = Q1_ALLOC(sample_bytes);
    memset(grid->samples, LIGHTGRID_STYLE_OCCLUDED, sample_bytes);

    uint32_t sample_cursor = 0;
    for (uint32_t i = 0; i < grid->numleafs; i++) {
        lightgrid_leaf_t *lf = &grid->leafs[i];
        for (int k = 0; k < 3; k++) lf->mins[k] = RL32(in + pos + k * 4);
        for (int k = 0; k < 3; k++) lf->size[k] = RL32(in + pos + 12 + k * 4);
        pos += 24;
        uint32_t cells = lf->size[0] * lf->size[1] * lf->size[2];
        lf->numsamples = cells;
        lf->firstsample = sample_cursor;

        for (uint32_t c = 0; c < cells; c++) {
            byte cnt = in[pos++];
            lightgrid_sample_t *dst = &grid->samples[sample_cursor];
            if (cnt == 0) {
                dst[0].style = LIGHTGRID_STYLE_UNLIT;
                dst[0].rgb[0] = dst[0].rgb[1] = dst[0].rgb[2] = 0;
            } else if (cnt != LIGHTGRID_STYLE_OCCLUDED) {
                for (byte s = 0; s < cnt; s++) {
                    dst[s].style  = in[pos + 0];
                    dst[s].rgb[0] = in[pos + 1];
                    dst[s].rgb[1] = in[pos + 2];
                    dst[s].rgb[2] = in[pos + 3];
                    pos += 4;
                }
            }
            sample_cursor += grid->numstyles;
        }
    }

    return true;
}

static bool Q1_ProbeImageFile(const char *stem, char *out_path, size_t out_sz)
{
    static const char *const exts[] = { ".png", ".tga", ".jpg", ".dds" };
    for (size_t i = 0; i < q_countof(exts); i++) {
        char cand[MAX_QPATH];
        if (Q_snprintf(cand, sizeof(cand), "%s%s", stem, exts[i]) < sizeof(cand) &&
            FS_FileExists(cand)) {
            Q_strlcpy(out_path, cand, out_sz);
            return true;
        }
    }
    return false;
}

bool Q1_BSP_AllowExternalTextures(void)
{
    cvar_t *ov = Cvar_FindVar("r_override_textures");
    if (ov && !ov->integer) {
        return false;
    }
    cvar_t *l24 = Cvar_FindVar("gl_load24bit");
    if (l24 && !l24->integer) {
        return false;
    }
    return true;
}

static bool Q1_VfsHasExternalTexturesDir(void)
{
    static uint64_t cached_gen = UINT64_MAX;
    static bool cached_has = false;
    const uint64_t gen = FS_GetGeneration();
    if (cached_gen != gen) {
        int count = 0;
        void **list = FS_ListFiles("textures", NULL, FS_SEARCH_RECURSIVE, &count);
        cached_has = (list != NULL && count > 0);
        if (list) {
            FS_FreeList(list);
        }
        cached_gen = gen;
    }
    return cached_has;
}

static void Q1_ProbeExternalTexture(const char *map_bare, q1_miptex_t *mt)
{
    if (!mt) {
        return;
    }
    mt->ext_path[0] = '\0';
    mt->ext_glow_path[0] = '\0';
    mt->ext_sky_solid_path[0] = '\0';
    mt->ext_sky_alpha_path[0] = '\0';

    if (!fs_gamedir[0] || !mt->name[0] || !Q1_BSP_AllowExternalTextures() ||
        !Q1_VfsHasExternalTexturesDir()) {
        return;
    }

    char safe[32];
    size_t j = 0;
    for (size_t i = 0; mt->name[i] && j + 1 < sizeof(safe); i++) {
        char c = mt->name[i];
        if (c == '*') c = '#';
        else if (c == '/' || c == '\\' || c == ':') continue;
        safe[j++] = c;
    }
    safe[j] = '\0';
    if (!safe[0]) return;

    char stem[MAX_QPATH];
    if (map_bare && map_bare[0]) {
        if (Q_snprintf(stem, sizeof(stem), "textures/%s/%s", map_bare, safe) < sizeof(stem)) {
            Q1_ProbeImageFile(stem, mt->ext_path, sizeof(mt->ext_path));
        }
    }
    if (!mt->ext_path[0]) {
        if (Q_snprintf(stem, sizeof(stem), "textures/%s", safe) < sizeof(stem)) {
            Q1_ProbeImageFile(stem, mt->ext_path, sizeof(mt->ext_path));
        }
    }

    if (mt->is_sky) {
        /* Probe optional external 24-bit classic sky _solid / _alpha layer pairs (#55) */
        for (int pass = 0; pass < 2 && !mt->ext_sky_solid_path[0]; pass++) {
            if (pass == 0 && (!map_bare || !map_bare[0])) continue;
            int n = (pass == 0)
                        ? Q_snprintf(stem, sizeof(stem), "textures/%s/%s_solid", map_bare, safe)
                        : Q_snprintf(stem, sizeof(stem), "textures/%s_solid", safe);
            if (n > 0 && (size_t)n < sizeof(stem)) {
                Q1_ProbeImageFile(stem, mt->ext_sky_solid_path, sizeof(mt->ext_sky_solid_path));
            }
        }
        for (int pass = 0; pass < 2 && !mt->ext_sky_alpha_path[0]; pass++) {
            if (pass == 0 && (!map_bare || !map_bare[0])) continue;
            int n = (pass == 0)
                        ? Q_snprintf(stem, sizeof(stem), "textures/%s/%s_alpha", map_bare, safe)
                        : Q_snprintf(stem, sizeof(stem), "textures/%s_alpha", safe);
            if (n > 0 && (size_t)n < sizeof(stem)) {
                Q1_ProbeImageFile(stem, mt->ext_sky_alpha_path, sizeof(mt->ext_sky_alpha_path));
            }
        }
        return;
    }

    // Probe optional _glow / _luma fullbright override
    static const char *const glow_sufs[] = { "_glow", "_luma" };
    for (int pass = 0; pass < 2 && !mt->ext_glow_path[0]; pass++) {
        if (pass == 0 && (!map_bare || !map_bare[0])) continue;
        for (size_t s = 0; s < q_countof(glow_sufs) && !mt->ext_glow_path[0]; s++) {
            int n = (pass == 0)
                        ? Q_snprintf(stem, sizeof(stem), "textures/%s/%s%s", map_bare, safe, glow_sufs[s])
                        : Q_snprintf(stem, sizeof(stem), "textures/%s%s", safe, glow_sufs[s]);
            if (n > 0 && (size_t)n < sizeof(stem)) {
                Q1_ProbeImageFile(stem, mt->ext_glow_path, sizeof(mt->ext_glow_path));
            }
        }
    }
}

void Q1_BSP_RefreshExternalTextures(const bsp_t *bsp)
{
    if (!bsp || !bsp->q1_data || !bsp->q1_data->miptex) {
        return;
    }
    char map_bare[64];
    const char *base = COM_SkipPath(bsp->name);
    COM_StripExtension(map_bare, base, sizeof(map_bare));
    q1_bsp_data_t *q1 = bsp->q1_data;
    for (int i = 0; i < q1->num_miptex; i++) {
        Q1_ProbeExternalTexture(map_bare, &q1->miptex[i]);
    }
}
#else
bool Q1_BSP_AllowExternalTextures(void)
{
    cvar_t *ov = Cvar_FindVar("r_override_textures");
    if (ov && !ov->integer) {
        return false;
    }
    cvar_t *l24 = Cvar_FindVar("gl_load24bit");
    if (l24 && !l24->integer) {
        return false;
    }
    return true;
}

void Q1_BSP_RefreshExternalTextures(const bsp_t *bsp)
{
    (void)bsp;
}
#endif

bool BSP_IsQ1Header(const byte *buf, size_t len)
{
    if (!buf || len < 4 + Q1_HEADER_LUMPS * 8) {
        return false;
    }
    const uint32_t ver = RL32(buf);
    return ver == Q1_BSPVERSION ||
           ver == Q1_BSP2VERSION_2PSB ||
           ver == Q1_BSP2VERSION_BSP2;
}

static int Q1_ContentsToQ2(int q1_contents)
{
    switch (q1_contents) {
    case Q1_CONTENTS_SOLID:
    case Q1_CONTENTS_CLIP:
        return CONTENTS_SOLID;
    case Q1_CONTENTS_WATER:
        return CONTENTS_WATER;
    case Q1_CONTENTS_SLIME:
        return CONTENTS_SLIME;
    case Q1_CONTENTS_LAVA:
        return CONTENTS_LAVA;
    case Q1_CONTENTS_SKY:
        return CONTENTS_SOLID;
    default:
        return 0;
    }
}

void Q1_BSP_FreeData(q1_bsp_data_t *data)
{
    if (!data) {
        return;
    }
    if (data->miptex) {
        for (int i = 0; i < data->num_miptex; i++) {
            Z_Freep(&data->miptex[i].rgba);
            Z_Freep(&data->miptex[i].glow_rgba);
        }
        Z_Freep(&data->miptex);
    }
    Z_Freep(&data->texinfo_miptex);
    Z_Freep(&data->texinfo_alt);
    Z_Freep(&data->clipnodes);
    Z_Freep(&data->hull0_nodes);
    Z_Freep(&data->submodels);
    Z_Freep(&data->leaf_contents);
    Z_Freep(&data->leaf_ambients);
#if !USE_REF
    Z_Freep(&data->ded_surfaces);
    Z_Freep(&data->ded_verts);
    Z_Freep(&data->ded_nodes);
#endif
    Z_Free(data);
}

static void Q1_MakeCheckerboardRGBA(byte *dst, int w, int h)
{
    uint32_t *out = (uint32_t *)dst;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            bool checker = ((x >> 3) ^ (y >> 3)) & 1;
            *out++ = checker ? COLOR_RGBA(160, 48, 160, 255).u32
                             : COLOR_RGBA(32, 32, 32, 255).u32;
        }
    }
}

#define Q1_MAX_MAP_WADS 8

int Q1_BSP_ParseWadList(const char *wad_str, char out_names[][64], int max_names)
{
    if (!wad_str || !wad_str[0] || !out_names || max_names <= 0) {
        return 0;
    }
    int count = 0;
    const char *p = wad_str;
    while (*p && count < max_names) {
        while (*p == ';' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *seg = p;
        while (*p && *p != ';') p++;
        size_t len = (size_t)(p - seg);
        while (len > 0 && (seg[len - 1] == ' ' || seg[len - 1] == '\t')) len--;
        if (len == 0) continue;

        /* Reject explicit parent-directory traversal segments (..) */
        bool has_dotdot = false;
        for (size_t i = 0; i + 1 < len; i++) {
            if (seg[i] == '.' && seg[i + 1] == '.' &&
                (i == 0 || seg[i - 1] == '/' || seg[i - 1] == '\\') &&
                (i + 2 == len || seg[i + 2] == '/' || seg[i + 2] == '\\')) {
                has_dotdot = true;
                break;
            }
        }
        if (has_dotdot) continue;

        /* Strip mapper host path prefixes (C:\quake\wads\foo.wad -> foo.wad) */
        const char *base = seg;
        for (size_t i = 0; i < len; i++) {
            if (seg[i] == '/' || seg[i] == '\\' || seg[i] == ':') {
                base = seg + i + 1;
            }
        }
        size_t blen = (size_t)((seg + len) - base);
        if (blen < 5 || blen >= 64) continue;
        if (Q_stricmpn(base + blen - 4, ".wad", 4) != 0) continue;

        bool ok = true;
        for (size_t i = 0; i < blen; i++) {
            unsigned char c = (unsigned char)base[i];
            if (c < 0x20u || c == 0x7fu || c == '/' || c == '\\' || c == ':') {
                ok = false;
                break;
            }
        }
        if (!ok || (base[0] == '.' && base[1] == '.')) continue;

        char clean[64];
        memcpy(clean, base, blen);
        clean[blen] = '\0';
        bool dup = false;
        for (int k = 0; k < count; k++) {
            if (!Q_stricmp(out_names[k], clean)) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            Q_strlcpy(out_names[count++], clean, 64);
        }
    }
    return count;
}

static bool Q1_LoadExternalWadMiptex(const q1_wad_t *wads, int num_wads,
                                     const char *texname, uint32_t *out_w, uint32_t *out_h,
                                     const byte **out_pixels)
{
    for (int wi = 0; wi < num_wads; wi++) {
        const q1_wad_lump_t *lump = Q1_Wad_FindLump(&wads[wi], texname);
        if (!lump || lump->type != Q1_TYP_MIPTEX) continue;
        size_t lsz = 0;
        const byte *ldata = Q1_Wad_LumpData(&wads[wi], lump, &lsz);
        if (!ldata || lsz < 40) continue;
        uint32_t ww = RL32(ldata + 16);
        uint32_t hh = RL32(ldata + 20);
        uint32_t mo = RL32(ldata + 24);
        if (ww == 0 || hh == 0 || ww > 4096 || hh > 4096) continue;
        uint64_t px = (uint64_t)ww * (uint64_t)hh;
        if (mo < 40 || (uint64_t)mo + px > (uint64_t)lsz) continue;
        *out_w = ww;
        *out_h = hh;
        *out_pixels = ldata + mo;
        return true;
    }
    return false;
}

static void Q1_LoadMiptex(q1_bsp_data_t *q1, const char *map_bare, const byte *lump, uint32_t lumplen)
{
    if (!lump || lumplen < 4) {
        return;
    }

    if (!Q1_Palette_IsLoaded()) {
        Q1_Palette_Load();
    }

    const int32_t num_miptex = (int32_t)RL32(lump);
    if (num_miptex <= 0 || num_miptex > 16384) {
        return;
    }
    if (4ULL + (uint64_t)num_miptex * 4ULL > lumplen) {
        return;
    }

    /* Optional external WAD resolution via worldspawn "wad" key (r_wadtextures; #100) */
    cvar_t *rw = Cvar_FindVar("r_wadtextures");
    const int wad_mode = rw ? rw->integer : 1;
    q1_wad_t map_wads[Q1_MAX_MAP_WADS];
    int num_map_wads = 0;
    if (wad_mode > 0 && q1->worldspawn.wad[0]) {
        char wad_names[Q1_MAX_MAP_WADS][64];
        int nnames = Q1_BSP_ParseWadList(q1->worldspawn.wad, wad_names, Q1_MAX_MAP_WADS);
        static const char *const dirs[] = { "", "gfx/", "textures/", "maps/" };
        for (int wi = 0; wi < nnames && num_map_wads < Q1_MAX_MAP_WADS; wi++) {
            for (size_t di = 0; di < q_countof(dirs); di++) {
                char probe[MAX_QPATH];
                if (Q_snprintf(probe, sizeof(probe), "%s%s", dirs[di], wad_names[wi]) >= sizeof(probe))
                    continue;
                byte *wbuf = NULL;
                int wlen = FS_LoadFile(probe, (void **)&wbuf);
                if (wbuf && wlen > 12) {
                    if (Q1_Wad_LoadFromMemory(&map_wads[num_map_wads], wbuf, (size_t)wlen) == Q_ERR_SUCCESS) {
                        num_map_wads++;
                    }
                    FS_FreeFile(wbuf);
                    break;
                }
                if (wbuf) FS_FreeFile(wbuf);
            }
        }
    }

    q1->num_miptex = num_miptex;
    q1->miptex = Z_Mallocz(sizeof(q1_miptex_t) * (size_t)num_miptex);

    const uint32_t *pal_opaque = Q1_Palette_RGBA_Opaque();

    for (int i = 0; i < num_miptex; i++) {
        q1_miptex_t *mt = &q1->miptex[i];
        const int32_t ofs = (int32_t)RL32(lump + 4 + i * 4);
        if (ofs < 0 || (uint64_t)ofs + 40ULL > lumplen) {
            Q_snprintf(mt->name, sizeof(mt->name), "missing_%d", i);
            mt->width = 16;
            mt->height = 16;
            mt->rgba = Z_Malloc(16 * 16 * 4);
            Q1_MakeCheckerboardRGBA(mt->rgba, 16, 16);
            continue;
        }

        const byte *m = lump + ofs;
        memcpy(mt->name, m, 15);
        mt->name[15] = '\0';
        for (int c = 0; c < 15 && mt->name[c]; c++) {
            mt->name[c] = (char)tolower((unsigned char)mt->name[c]);
        }
        /* Synthesize unnamed<index> fallback for empty miptex names (#70, FitzQuake/QSS parity) */
        if (!mt->name[0]) {
            Q_snprintf(mt->name, sizeof(mt->name), "unnamed%d", i);
        }

        uint32_t w = RL32(m + 16);
        uint32_t h = RL32(m + 20);
        const uint32_t mip0_ofs = RL32(m + 24);

        const uint64_t embedded_px = (uint64_t)w * (uint64_t)h;
        const bool have_embedded = (w > 0 && h > 0 && w <= 4096 && h <= 4096 &&
                                    mip0_ofs >= 40 && (uint64_t)ofs + (uint64_t)mip0_ofs + embedded_px <= lumplen);
        const byte *src = have_embedded ? (m + mip0_ofs) : NULL;

        if (num_map_wads > 0 && (!src || wad_mode >= 2)) {
            uint32_t ww = 0, hh = 0;
            const byte *wsrc = NULL;
            if (Q1_LoadExternalWadMiptex(map_wads, num_map_wads, mt->name, &ww, &hh, &wsrc)) {
                w = ww;
                h = hh;
                src = wsrc;
            }
        }

        if (w == 0 || h == 0 || w > 4096 || h > 4096) {
            mt->width = 16;
            mt->height = 16;
            mt->rgba = Z_Malloc(16 * 16 * 4);
            Q1_MakeCheckerboardRGBA(mt->rgba, 16, 16);
            continue;
        }

        mt->width = (int)w;
        mt->height = (int)h;
        mt->is_sky = (Q_stricmpn(mt->name, "sky", 3) == 0);
        mt->is_warp = (mt->name[0] == '*' || mt->name[0] == '!');
        mt->is_fence = (mt->name[0] == '{');
        mt->liquid_type = mt->is_warp ? Q1_BSP_ClassifyLiquid(mt->name) : Q1_LIQUID_NONE;

#if USE_REF
        Q1_ProbeExternalTexture(map_bare, mt);
#else
        (void)map_bare;
#endif

        const uint64_t pix_count = (uint64_t)w * (uint64_t)h;

        if (mt->is_sky && src) {
            if (w == 2 * h && h >= 8 && h <= 2048) {
                // Pack Q1 horizontal 2:1 classic sky (left h x h = alpha clouds, idx 0 trans;
                // right h x h = opaque background) into h x (2*h) vertical [alpha; solid]
                // matching fnTech2's IF_CLASSIC_SKY contract across arbitrary dimensions (#55).
                const uint32_t lw = h;
                const uint32_t lh = h;
                const size_t layer_px = (size_t)lw * (size_t)lh;
                mt->sky_layer_w = (int)lw;
                mt->sky_layer_h = (int)lh;
                mt->rgba = Z_Malloc(layer_px * 2u * 4u);
                uint32_t *alpha_dst = (uint32_t *)mt->rgba;
                uint32_t *solid_dst = (uint32_t *)mt->rgba + layer_px;

                for (uint32_t y = 0; y < lh; y++) {
                    const byte *row = src + (size_t)y * (size_t)w;
                    for (uint32_t x = 0; x < lw; x++) {
                        byte p = row[x];
                        alpha_dst[(size_t)y * lw + x] =
                            (p == 0) ? COLOR_RGBA(0, 0, 0, 0).u32 : pal_opaque[p];
                        solid_dst[(size_t)y * lw + x] = pal_opaque[row[x + lw]];
                    }
                }
            } else {
                // Graceful single-layer classic sky for non-2:1 dimensions (e.g. 128x128):
                // transparent top layer + opaque bottom layer in w x (2*h) layout (#55).
                const size_t layer_px = (size_t)w * (size_t)h;
                mt->sky_layer_w = (int)w;
                mt->sky_layer_h = (int)h;
                mt->rgba = Z_Mallocz(layer_px * 2u * 4u);
                Q1_UnpackIndexedRGBA(src, (int)w, (int)h, false, false,
                                     mt->rgba + layer_px * 4u, NULL);
            }
            if (q1->sky_miptex_index < 0) {
                q1->sky_miptex_index = i;
            }
        } else if (src) {
            mt->rgba = Z_Malloc((size_t)pix_count * 4);
            Q1_UnpackIndexedRGBA(src, (int)w, (int)h, mt->is_fence, false, mt->rgba, NULL);

            // Extract fullbright glow pixels (224..254) for solid lit walls
            if (!mt->is_sky && !mt->is_warp) {
                byte *glow = Z_Malloc((size_t)pix_count * 4);
                if (Q1_ExtractFullbrightRGBA(src, (int)w, (int)h, mt->is_fence, glow)) {
                    mt->glow_rgba = glow;
                    mt->has_fullbright = true;
                } else {
                    Z_Free(glow);
                }
            }
        } else {
            mt->rgba = Z_Malloc((size_t)pix_count * 4);
            Q1_MakeCheckerboardRGBA(mt->rgba, (int)w, (int)h);
        }
    }

    for (int wi = 0; wi < num_map_wads; wi++) {
        Q1_Wad_Free(&map_wads[wi]);
    }
}

static void Q1_BuildTexinfoAnimations(bsp_t *bsp, q1_bsp_data_t *q1)
{
#if USE_REF
    // Collect '+' animated texinfos first so ring construction is O(T + K^2)
    // instead of O(T^2) across thousands of static texinfos.
    int anim_count = 0;
    for (int i = 0; i < bsp->numtexinfo; i++) {
        const char *name = bsp->texinfo[i].name;
        if (name[0] != '+' || !name[1]) {
            continue;
        }
        const char ch = (char)tolower((unsigned char)name[1]);
        if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'j')) {
            anim_count++;
        }
    }

    if (anim_count > 0) {
        int *anim_ids = Z_Malloc(sizeof(*anim_ids) * (size_t)anim_count);
        int out_k = 0;
        for (int i = 0; i < bsp->numtexinfo && out_k < anim_count; i++) {
            const char *name = bsp->texinfo[i].name;
            if (name[0] != '+' || !name[1]) {
                continue;
            }
            const char ch = (char)tolower((unsigned char)name[1]);
            if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'j')) {
                anim_ids[out_k++] = i;
            }
        }

        for (int ai = 0; ai < out_k; ai++) {
            int i = anim_ids[ai];
            mtexinfo_t *ti = &bsp->texinfo[i];
            const char *name = ti->name;
            const char ch = (char)tolower((unsigned char)name[1]);

            mtexinfo_t *anims[10] = { 0 };
            mtexinfo_t *alts[10] = { 0 };
            int max_anim = 0;
            int max_alt = 0;

            for (int aj = 0; aj < out_k; aj++) {
                mtexinfo_t *tj = &bsp->texinfo[anim_ids[aj]];
                if (Q_stricmp(name + 2, tj->name + 2) != 0) {
                    continue;
                }
                const char cj = (char)tolower((unsigned char)tj->name[1]);
                if (cj >= '0' && cj <= '9') {
                    int idx = cj - '0';
                    if (!anims[idx]) {
                        anims[idx] = tj;
                        if (idx + 1 > max_anim) max_anim = idx + 1;
                    }
                } else if (cj >= 'a' && cj <= 'j') {
                    int idx = cj - 'a';
                    if (!alts[idx]) {
                        alts[idx] = tj;
                        if (idx + 1 > max_alt) max_alt = idx + 1;
                    }
                }
            }

            // Link primary cycle for this texinfo
            if (ch >= '0' && ch <= '9' && max_anim > 1) {
                int cur = ch - '0';
                int next = (cur + 1) % max_anim;
                if (anims[next]) {
                    ti->next = anims[next];
                }
            } else if (ch >= 'a' && ch <= 'j' && max_alt > 1) {
                int cur = ch - 'a';
                int next = (cur + 1) % max_alt;
                if (alts[next]) {
                    ti->next = alts[next];
                }
            }

            if (q1->texinfo_alt) {
                if (ch >= '0' && ch <= '9' && alts[0]) {
                    q1->texinfo_alt[i] = alts[0];
                } else if (ch >= 'a' && ch <= 'j' && anims[0]) {
                    q1->texinfo_alt[i] = anims[0];
                }
            }
        }
        Z_Free(anim_ids);
    }

    // Compute numframes for each animation chain (same invariant as Q2 BSP_LoadTexinfo)
    for (int i = 0; i < bsp->numtexinfo; i++) {
        mtexinfo_t *ti = &bsp->texinfo[i];
        ti->numframes = 1;
        for (mtexinfo_t *step = ti->next; step && step != ti; step = step->next) {
            if (ti->numframes >= bsp->numtexinfo) {
                ti->next = NULL;
                ti->numframes = 1;
                break;
            }
            ti->numframes++;
        }
    }
#else
    (void)bsp;
    (void)q1;
#endif
}

static void Q1_DecompressPVSRow(const byte *vis_base, size_t vis_len, int visofs,
                                byte *out_row, int row_bytes)
{
    if (!vis_base || visofs < 0 || (size_t)visofs >= vis_len) {
        memset(out_row, 0xff, (size_t)row_bytes);
        return;
    }

    const byte *in = vis_base + visofs;
    const byte *in_end = vis_base + vis_len;
    byte *out = out_row;
    byte *out_end = out_row + row_bytes;

    while (out < out_end) {
        if (in >= in_end) {
            memset(out, 0, (size_t)(out_end - out));
            break;
        }
        if (*in) {
            *out++ = *in++;
            continue;
        }
        if (in + 1 >= in_end) {
            memset(out, 0, (size_t)(out_end - out));
            break;
        }
        int c = in[1];
        in += 2;
        if (c > out_end - out) {
            c = (int)(out_end - out);
        }
        memset(out, 0, (size_t)c);
        out += c;
    }
}

static void Q1_SetTreeParents(bsp_t *bsp, mnode_t *node)
{
    if (!node || !node->plane) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        mnode_t *child = node->children[i];
        if (!child) {
            continue;
        }
        // In Q1 BSP29, solid leaf 0 is shared across many branches; leave its parent NULL.
        if (child == (mnode_t *)&bsp->leafs[0]) {
            continue;
        }
        if (!child->parent) {
            child->parent = node;
            if (child->plane) {
                Q1_SetTreeParents(bsp, child);
            }
        }
    }
}

int BSP_LoadQ1(const char *name, const byte *buf, size_t filelen, bsp_t **bsp_p)
{
    bsp_t *bsp = NULL;
    q1_bsp_data_t *q1 = NULL;
    int32_t *leaf_visofs = NULL;
    int ret = Q_ERR_INVALID_FORMAT;

    if (!name || !buf || !bsp_p || filelen < 4 + Q1_HEADER_LUMPS * 8) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const uint32_t ver = RL32(buf);
    q1_bsp_fmt_t fmt;
    if (ver == Q1_BSPVERSION) {
        fmt = Q1_FMT_BSP29;
    } else if (ver == Q1_BSP2VERSION_2PSB) {
        fmt = Q1_FMT_2PSB;
    } else if (ver == Q1_BSP2VERSION_BSP2) {
        fmt = Q1_FMT_BSP2;
    } else {
        return Q_ERR_UNKNOWN_FORMAT;
    }

    uint32_t lump_ofs[Q1_HEADER_LUMPS];
    uint32_t lump_len[Q1_HEADER_LUMPS];
    uint64_t max_lump_end = 4 + Q1_HEADER_LUMPS * 8;
    for (int i = 0; i < Q1_HEADER_LUMPS; i++) {
        lump_ofs[i] = RL32(buf + 4 + i * 8);
        lump_len[i] = RL32(buf + 4 + i * 8 + 4);
        if ((uint64_t)lump_ofs[i] + (uint64_t)lump_len[i] > (uint64_t)filelen) {
            if (i == Q1_LUMP_ENTITIES && lump_ofs[i] < filelen) {
                lump_len[i] = (uint32_t)(filelen - lump_ofs[i]);
            } else {
                Com_SetLastError(va("BSP_LoadQ1: lump %d out of bounds", i));
                return Q_ERR_INVALID_FORMAT;
            }
        }
        uint64_t end = (uint64_t)lump_ofs[i] + (uint64_t)lump_len[i];
        if (end > max_lump_end) {
            max_lump_end = end;
        }
    }

    q1_bspx_dir_t bspx;
    Q1_ScanBSPX(buf, filelen, max_lump_end, &bspx);

    const size_t node_disk_sz     = (fmt == Q1_FMT_BSP29) ? 24 : (fmt == Q1_FMT_2PSB ? 32 : 44);
    const size_t clipnode_disk_sz = (fmt == Q1_FMT_BSP29) ? 8 : 12;
    const size_t leaf_disk_sz     = (fmt == Q1_FMT_BSP29) ? 28 : (fmt == Q1_FMT_2PSB ? 32 : 44);
    const size_t face_disk_sz     = (fmt == Q1_FMT_BSP29) ? 20 : 28;
    const size_t edge_disk_sz     = (fmt == Q1_FMT_BSP29) ? 4 : 8;
    const size_t mark_disk_sz     = (fmt == Q1_FMT_BSP29) ? 2 : 4;

    bool is_hexen2_bsp = false;
    if (lump_len[Q1_LUMP_MODELS] >= 80 && (lump_len[Q1_LUMP_MODELS] % 80) == 0) {
        const byte *m0 = buf + lump_ofs[Q1_LUMP_MODELS];
        const uint32_t q1_numfaces_slot = RL32(m0 + 60);
        const uint32_t h2_numfaces_slot = RL32(m0 + 76);
        if ((lump_len[Q1_LUMP_MODELS] % 64) != 0) {
            is_hexen2_bsp = true;
        } else if (Com_GameIsHexen2Family() && h2_numfaces_slot > 0) {
            is_hexen2_bsp = true;
        } else if (q1_numfaces_slot == 0 && h2_numfaces_slot > 0) {
            is_hexen2_bsp = true;
        }
    }
    const size_t model_disk_sz = is_hexen2_bsp ? H2_DMODEL_DISK_SIZE : 64u;

    if ((lump_len[Q1_LUMP_PLANES]       % 20) != 0 ||
        (lump_len[Q1_LUMP_VERTEXES]     % 12) != 0 ||
        (lump_len[Q1_LUMP_NODES]        % node_disk_sz) != 0 ||
        (lump_len[Q1_LUMP_TEXINFO]      % 40) != 0 ||
        (lump_len[Q1_LUMP_FACES]        % face_disk_sz) != 0 ||
        (lump_len[Q1_LUMP_CLIPNODES]    % clipnode_disk_sz) != 0 ||
        (lump_len[Q1_LUMP_LEAFS]        % leaf_disk_sz) != 0 ||
        (lump_len[Q1_LUMP_MARKSURFACES] % mark_disk_sz) != 0 ||
        (lump_len[Q1_LUMP_EDGES]        % edge_disk_sz) != 0 ||
        (lump_len[Q1_LUMP_SURFEDGES]    % 4) != 0 ||
        (lump_len[Q1_LUMP_MODELS]       % model_disk_sz) != 0) {
        Com_SetLastError("BSP_LoadQ1: lump has invalid alignment/size");
        return Q_ERR_INVALID_FORMAT;
    }

    const uint32_t num_planes    = lump_len[Q1_LUMP_PLANES] / 20;
    const uint32_t num_nodes     = (uint32_t)(lump_len[Q1_LUMP_NODES] / node_disk_sz);
    const uint32_t num_texinfo   = lump_len[Q1_LUMP_TEXINFO] / 40;
    const uint32_t num_clipnodes = (uint32_t)(lump_len[Q1_LUMP_CLIPNODES] / clipnode_disk_sz);
    const uint32_t num_leafs     = (uint32_t)(lump_len[Q1_LUMP_LEAFS] / leaf_disk_sz);
    const uint32_t num_models    = (uint32_t)(lump_len[Q1_LUMP_MODELS] / model_disk_sz);
    const uint32_t num_entchars  = lump_len[Q1_LUMP_ENTITIES];
    const uint32_t num_verts     = lump_len[Q1_LUMP_VERTEXES] / 12;
    const uint32_t num_faces     = (uint32_t)(lump_len[Q1_LUMP_FACES] / face_disk_sz);
    const uint32_t num_edges     = (uint32_t)(lump_len[Q1_LUMP_EDGES] / edge_disk_sz);
    const uint32_t num_surfedges = lump_len[Q1_LUMP_SURFEDGES] / 4;
#if USE_REF
    const uint32_t num_marks     = (uint32_t)(lump_len[Q1_LUMP_MARKSURFACES] / mark_disk_sz);
    const uint32_t raw_light_len = lump_len[Q1_LUMP_LIGHTING];
#endif

    if (num_planes == 0 || num_nodes == 0 || num_leafs == 0 || num_models == 0) {
        Com_SetLastError("BSP_LoadQ1: empty geometry or models");
        return Q_ERR_INVALID_FORMAT;
    }
    if (num_models > 8190) {
        Com_SetLastError("BSP_LoadQ1: too many submodels");
        return Q_ERR_INVALID_FORMAT;
    }

    // Bare map name (without maps/ prefix or .bsp suffix) for external texture overrides
    char map_bare[MAX_QPATH];
    {
        const char *p = name;
        if (!Q_strncasecmp(p, "maps/", 5) || !Q_strncasecmp(p, "maps\\", 5)) {
            p += 5;
        }
        COM_StripExtension(map_bare, p, sizeof(map_bare));
    }

    // Optional external maps/<map>.ent entity override (QuakeSpasm/Ironwail compatible).
    // Respect external_ents cvar, keep mod BSPs isolated from base id1 .ent overrides,
    // and validate all inline submodel references (*N < num_models) before accepting.
    char *ext_ent_data = NULL;
    uint32_t ext_ent_len = 0;
    cvar_t *ext_ents_cv = Cvar_FindVar("external_ents");
    bool allow_external_ents = !ext_ents_cv || ext_ents_cv->integer != 0;
    if (allow_external_ents && fs_gamedir[0]) {
        char ent_path[MAX_QPATH];
        COM_StripExtension(ent_path, name, sizeof(ent_path));
        if (Q_strlcat(ent_path, ".ent", sizeof(ent_path)) < sizeof(ent_path)) {
            unsigned ent_flags = 0;
            cvar_t *game_cv = Cvar_FindVar("game");
            if (game_cv && game_cv->string[0] && FS_FileExistsEx(name, FS_PATH_GAME)) {
                ent_flags = FS_PATH_GAME;
            }
            int elen = FS_LoadFileEx(ent_path, (void **)&ext_ent_data, ent_flags, TAG_FILESYSTEM);
            if (ext_ent_data && elen > 0 && elen <= 16 * 1024 * 1024) {
                int bad_sub = -1;
                if (Q1_BSP_ValidateExternalEnt(ext_ent_data, (size_t)elen, num_models, &bad_sub)) {
                    ext_ent_len = (uint32_t)elen;
                    Com_DPrintf("BSP_LoadQ1: loaded external entities %s (%u bytes)\n", ent_path, ext_ent_len);
                } else {
                    if (bad_sub >= 0) {
                        Com_WPrintf("BSP_LoadQ1: ignoring incompatible external entities %s "
                                    "(references *%d, %s has %u models)\n",
                                    ent_path, bad_sub, name, num_models);
                    } else {
                        Com_WPrintf("BSP_LoadQ1: ignoring malformed external entities %s\n", ent_path);
                    }
                    FS_FreeFile(ext_ent_data);
                    ext_ent_data = NULL;
                }
            } else if (ext_ent_data) {
                FS_FreeFile(ext_ent_data);
                ext_ent_data = NULL;
            }
        }
    }
    const uint32_t final_entchars = ext_ent_data ? ext_ent_len : num_entchars;

    // Optional external .lit2 / .lit RGB or HDR RGB9E5 lightmap
    byte *lit_data = NULL;
    bool lit_is_hdr = false;
#if USE_REF
    int lit_len = 0;
    uint32_t num_luxels = raw_light_len;
    if (num_luxels == 0 && bspx.rgblighting.len > 0 && (bspx.rgblighting.len % 3) == 0) {
        num_luxels = bspx.rgblighting.len / 3;
    } else if (num_luxels == 0 && bspx.lighting_e5bgr9.len > 0 && (bspx.lighting_e5bgr9.len % 4) == 0) {
        num_luxels = bspx.lighting_e5bgr9.len / 4;
    }
    if (num_luxels > 0 && fs_gamedir[0]) {
        static const char *const lit_exts[] = { ".lit2", ".lit" };
        for (size_t li = 0; li < q_countof(lit_exts) && !lit_data; li++) {
            char lit_path[MAX_QPATH];
            COM_StripExtension(lit_path, name, sizeof(lit_path));
            if (Q_strlcat(lit_path, lit_exts[li], sizeof(lit_path)) >= sizeof(lit_path)) {
                continue;
            }
            lit_len = FS_LoadFile(lit_path, (void **)&lit_data);
            if (!lit_data || lit_len < 8 || RL32(lit_data) != Q1_QLIT_IDENT) {
                if (lit_data) { FS_FreeFile(lit_data); lit_data = NULL; }
                continue;
            }
            const uint32_t lit_ver = RL32(lit_data + 4);
            if (lit_ver == 1 && (uint64_t)lit_len == 8ULL + (uint64_t)num_luxels * 3ULL) {
                lit_is_hdr = false;
                Com_DPrintf("BSP_LoadQ1: loaded RGB lightmap %s\n", lit_path);
            } else if ((lit_ver == Q1_LIT2_VERSION || lit_ver == 2u) &&
                       (uint64_t)lit_len == 8ULL + (uint64_t)num_luxels * 4ULL) {
                lit_is_hdr = true;
                Com_DPrintf("BSP_LoadQ1: loaded HDR LIT2 lightmap %s\n", lit_path);
            } else {
                FS_FreeFile(lit_data);
                lit_data = NULL;
            }
        }
    }
#endif

    // Compute exact hunk requirement
    const uint32_t num_clusters = (num_leafs > 1) ? (num_leafs - 1) : 1;
    const uint32_t vis_row_size = (num_clusters + 7) >> 3;
#if USE_REF
    const size_t rgb_light_bytes = (size_t)num_luxels * 3;
    const bool has_hdr_lightmap =
        (num_luxels > 0) &&
        ((lit_data && lit_is_hdr) ||
         (!lit_data && bspx.lighting_e5bgr9.len == (uint64_t)num_luxels * 4ULL));
    const size_t hdr_light_bytes = has_hdr_lightmap ? ((size_t)num_luxels * sizeof(uint32_t)) : 0;
#endif
    const size_t synth_vis_bytes = sizeof(dvis_t) + (size_t)num_clusters * 8 + (size_t)lump_len[Q1_LUMP_VISIBILITY] + 64;
#if USE_REF
    const size_t lightgrid_bytes = bspx.lightgrid.len
                                       ? Q1_LightgridHunkBytes(buf + bspx.lightgrid.ofs, bspx.lightgrid.len)
                                       : 0;
#endif

    size_t memsize = 0;
    memsize += Q_ALIGN((size_t)num_planes * sizeof(cplane_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_texinfo, 1u) * sizeof(mtexinfo_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_nodes * sizeof(mnode_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_leafs * sizeof(mleaf_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_models * sizeof(mmodel_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)final_entchars + 1, Q1_BSP_ALIGN);
    memsize += Q_ALIGN(2 * sizeof(marea_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN(synth_vis_bytes, Q1_BSP_ALIGN);
#if USE_REF
    memsize += Q_ALIGN(rgb_light_bytes + 16, Q1_BSP_ALIGN);
    if (hdr_light_bytes > 0) {
        memsize += Q_ALIGN(hdr_light_bytes + 16, Q1_BSP_ALIGN);
    }
    memsize += Q_ALIGN(lightgrid_bytes, Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_verts, 1u) * sizeof(mvertex_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_edges, 1u) * sizeof(medge_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_surfedges, 1u) * sizeof(msurfedge_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_faces, 1u) * sizeof(mface_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_marks, 1u) * sizeof(mface_t *), Q1_BSP_ALIGN);
#endif
    memsize += 4096;

    const size_t namelen = strlen(name);
    bsp = Z_Mallocz(sizeof(*bsp) + namelen + 1);
    memcpy(bsp->name, name, namelen + 1);
    bsp->refcount = 1;
    bsp->checksum = Com_BlockChecksum(buf, filelen);
    if (bspx.found_header) {
        bsp->has_bspx = true;
    }

    q1 = Z_Mallocz(sizeof(*q1));
    q1->version = (int)fmt;
    q1->bsp_version_raw = ver;
    q1->sky_miptex_index = -1;
    q1->has_external_ent = (ext_ent_data != NULL);
    q1->has_lit2 = lit_is_hdr;

    // Compute QuakeWorld lump checksums (MD4 XOR over non-entity lumps)
    for (int i = 0; i < Q1_HEADER_LUMPS; i++) {
        if (i == Q1_LUMP_ENTITIES) {
            continue;
        }
        uint32_t lump_crc = Com_BlockChecksum(buf + lump_ofs[i], lump_len[i]);
        q1->qw_checksum ^= lump_crc;
        if (i == Q1_LUMP_VISIBILITY || i == Q1_LUMP_LEAFS || i == Q1_LUMP_NODES) {
            continue;
        }
        q1->qw_checksum2 ^= lump_crc;
    }
    q1->has_bspx_brushlist = (bspx.brushlist.len > 0);
    bsp->q1_data = q1;

    Hunk_Begin(&bsp->hunk, memsize);

    // 1. Entities (external .ent override takes precedence over embedded lump)
    bsp->numentitychars = (int)final_entchars;
    bsp->entitystring = Q1_ALLOC(final_entchars + 1);
    if (ext_ent_data) {
        memcpy(bsp->entitystring, ext_ent_data, final_entchars);
    } else if (final_entchars > 0) {
        memcpy(bsp->entitystring, buf + lump_ofs[Q1_LUMP_ENTITIES], final_entchars);
    }
    bsp->entitystring[final_entchars] = '\0';
    Q1_BSP_ParseWorldspawnMeta(bsp->entitystring, &q1->worldspawn);

    // 2. Planes
    bsp->numplanes = (int)num_planes;
    bsp->planes = Q1_ALLOC(sizeof(cplane_t) * num_planes);
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_PLANES];
        for (uint32_t i = 0; i < num_planes; i++, in += 20) {
            cplane_t *p = &bsp->planes[i];
            p->normal[0] = LongToFloat(RL32(in + 0));
            p->normal[1] = LongToFloat(RL32(in + 4));
            p->normal[2] = LongToFloat(RL32(in + 8));
            p->dist      = LongToFloat(RL32(in + 12));
            SetPlaneType(p);
            SetPlaneSignbits(p);
        }
    }

    // 3. Embedded MIPTEX textures (+ external override probes)
    Q1_LoadMiptex(q1, map_bare, buf + lump_ofs[Q1_LUMP_TEXTURES], lump_len[Q1_LUMP_TEXTURES]);

    // 4. Texinfo
    bsp->numtexinfo = (int)num_texinfo;
    bsp->texinfo = Q1_ALLOC(sizeof(mtexinfo_t) * max(num_texinfo, 1u));
    q1->texinfo_miptex = Z_Mallocz(sizeof(int) * max(num_texinfo, 1u));
    q1->texinfo_alt = Z_Mallocz(sizeof(mtexinfo_t *) * max(num_texinfo, 1u));
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_TEXINFO];
        for (uint32_t i = 0; i < num_texinfo; i++, in += 40) {
            mtexinfo_t *out = &bsp->texinfo[i];
#if USE_REF
            out->axis[0][0] = LongToFloat(RL32(in + 0));
            out->axis[0][1] = LongToFloat(RL32(in + 4));
            out->axis[0][2] = LongToFloat(RL32(in + 8));
            out->offset[0]  = LongToFloat(RL32(in + 12));
            out->axis[1][0] = LongToFloat(RL32(in + 16));
            out->axis[1][1] = LongToFloat(RL32(in + 20));
            out->axis[1][2] = LongToFloat(RL32(in + 24));
            out->offset[1]  = LongToFloat(RL32(in + 28));
#endif
            const int32_t miptex_idx = (int32_t)RL32(in + 32);
            const int32_t q1_flags   = (int32_t)RL32(in + 36);

            out->c.id = (int)(i + 1);
            out->c.value = 0;
            out->c.flags = 0;

            if (miptex_idx >= 0 && miptex_idx < q1->num_miptex) {
                const q1_miptex_t *mt = &q1->miptex[miptex_idx];
                q1->texinfo_miptex[i] = miptex_idx;
                Q_strlcpy(out->name, mt->name, sizeof(out->name));
                Q_strlcpy(out->c.name, mt->name, sizeof(out->c.name));
                if (mt->is_sky) {
                    out->c.flags |= SURF_SKY;
                } else if (mt->is_warp) {
                    out->c.flags |= SURF_WARP;
                } else if (mt->is_fence) {
                    out->c.flags |= SURF_ALPHATEST;
                }
            } else {
                q1->texinfo_miptex[i] = -1;
                Q_snprintf(out->name, sizeof(out->name), "missing_%u", i);
                Q_strlcpy(out->c.name, out->name, sizeof(out->c.name));
            }
            if ((q1_flags & Q1_TEX_SPECIAL) && !(out->c.flags & (SURF_SKY | SURF_WARP))) {
                out->c.flags |= SURF_WARP;
            }
#if USE_REF
            out->draw_flags = out->c.flags;
#endif
        }
    }
    Q1_BuildTexinfoAnimations(bsp, q1);

    // 5. Areas (Q1 has no areaportals; keep 2 trivial open areas so areabits never cull)
    bsp->numareas = 2;
    bsp->areas = Q1_ALLOC(sizeof(marea_t) * 2);

#if USE_REF
    // 6. Lightmaps (external .lit2/.lit > BSPX LIGHTING_E5BGR9 > BSPX RGBLIGHTING > monochrome)
    if (num_luxels > 0) {
        bsp->numlightmapbytes = (int)rgb_light_bytes;
        bsp->lightmap = Q1_ALLOC(rgb_light_bytes);
        if (lit_data && lit_is_hdr) {
            const byte *src = lit_data + 8;
            byte *dst = bsp->lightmap;
            bsp->numlightmap_hdr_luxels = (int)num_luxels;
            bsp->lightmap_hdr = Q1_ALLOC((size_t)num_luxels * sizeof(uint32_t));
            for (uint32_t i = 0; i < num_luxels; i++, src += 4, dst += 3) {
                const uint32_t packed = RL32(src);
                bsp->lightmap_hdr[i] = packed;
                Q1_BSP_DecodeRGB9E5(packed, dst);
            }
        } else if (lit_data) {
            memcpy(bsp->lightmap, lit_data + 8, rgb_light_bytes);
        } else if (bspx.lighting_e5bgr9.len == (uint64_t)num_luxels * 4ULL) {
            const byte *src = buf + bspx.lighting_e5bgr9.ofs;
            byte *dst = bsp->lightmap;
            bsp->numlightmap_hdr_luxels = (int)num_luxels;
            bsp->lightmap_hdr = Q1_ALLOC((size_t)num_luxels * sizeof(uint32_t));
            for (uint32_t i = 0; i < num_luxels; i++, src += 4, dst += 3) {
                const uint32_t packed = RL32(src);
                bsp->lightmap_hdr[i] = packed;
                Q1_BSP_DecodeRGB9E5(packed, dst);
            }
            q1->has_lit2 = true;
            q1->has_bspx_rgblighting = true;
        } else if (bspx.rgblighting.len == rgb_light_bytes) {
            memcpy(bsp->lightmap, buf + bspx.rgblighting.ofs, rgb_light_bytes);
            q1->has_bspx_rgblighting = true;
        } else if (raw_light_len == num_luxels) {
            const byte *src = buf + lump_ofs[Q1_LUMP_LIGHTING];
            byte *dst = bsp->lightmap;
            for (uint32_t i = 0; i < num_luxels; i++) {
                const byte v = src[i];
                dst[0] = v;
                dst[1] = v;
                dst[2] = v;
                dst += 3;
            }
        } else {
            memset(bsp->lightmap, 255, rgb_light_bytes);
        }
        if (bspx.deluxemap.len >= rgb_light_bytes) {
            bsp->deluxemap = Z_Malloc(rgb_light_bytes);
            memcpy(bsp->deluxemap, buf + bspx.deluxemap.ofs, rgb_light_bytes);
            bsp->numdeluxemapbytes = (int)rgb_light_bytes;
        }
    }

    // 7. Vertices
    bsp->numvertices = (int)num_verts;
    bsp->vertices = Q1_ALLOC(sizeof(mvertex_t) * max(num_verts, 1u));
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_VERTEXES];
        for (uint32_t i = 0; i < num_verts; i++, in += 12) {
            bsp->vertices[i].point[0] = LongToFloat(RL32(in + 0));
            bsp->vertices[i].point[1] = LongToFloat(RL32(in + 4));
            bsp->vertices[i].point[2] = LongToFloat(RL32(in + 8));
        }
    }

    // 8. Edges
    bsp->numedges = (int)num_edges;
    bsp->edges = Q1_ALLOC(sizeof(medge_t) * max(num_edges, 1u));
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_EDGES];
        for (uint32_t i = 0; i < num_edges; i++) {
            uint32_t v0, v1;
            if (fmt == Q1_FMT_BSP29) {
                v0 = RL16(in + 0);
                v1 = RL16(in + 2);
                in += 4;
            } else {
                v0 = RL32(in + 0);
                v1 = RL32(in + 4);
                in += 8;
            }
            Q1_ENSURE(v0 < num_verts && v1 < num_verts, "Bad edge vertex index");
            bsp->edges[i].v[0] = v0;
            bsp->edges[i].v[1] = v1;
        }
    }

    // 9. Surfedges
    bsp->numsurfedges = (int)num_surfedges;
    bsp->surfedges = Q1_ALLOC(sizeof(msurfedge_t) * max(num_surfedges, 1u));
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_SURFEDGES];
        for (uint32_t i = 0; i < num_surfedges; i++, in += 4) {
            int32_t idx = (int32_t)RL32(in);
            uint32_t vert = 0;
            uint32_t edge = (uint32_t)idx;
            if (idx < 0) {
                vert = 1;
                edge = (uint32_t)(-(int64_t)idx);
            }
            Q1_ENSURE(edge < num_edges, "Bad surfedge index");
            bsp->surfedges[i].edge = edge;
            bsp->surfedges[i].vert = vert;
        }
    }

    // 10. Faces
    bsp->numfaces = (int)num_faces;
    bsp->faces = Q1_ALLOC(sizeof(mface_t) * max(num_faces, 1u));
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_FACES];
        for (uint32_t i = 0; i < num_faces; i++) {
            mface_t *out = &bsp->faces[i];
            uint32_t planenum, side, firstedge, numedges, texinfo;
            byte styles[4];
            int32_t lightofs;

            if (fmt == Q1_FMT_BSP29) {
                planenum  = RL16(in + 0);
                side      = RL16(in + 2);
                firstedge = RL32(in + 4);
                numedges  = RL16(in + 8);
                texinfo   = RL16(in + 10);
                memcpy(styles, in + 12, 4);
                lightofs  = (int32_t)RL32(in + 16);
                in += 20;
            } else {
                planenum  = RL32(in + 0);
                side      = RL32(in + 4);
                firstedge = RL32(in + 8);
                numedges  = RL32(in + 12);
                texinfo   = RL32(in + 16);
                memcpy(styles, in + 20, 4);
                lightofs  = (int32_t)RL32(in + 24);
                in += 28;
            }

            Q1_ENSURE(planenum < num_planes, "Bad face planenum");
            Q1_ENSURE(numedges >= 3 && numedges <= 4096 &&
                      (uint64_t)firstedge + (uint64_t)numedges <= num_surfedges, "Bad face surfedges");
            Q1_ENSURE(texinfo < num_texinfo, "Bad face texinfo");

            out->plane = bsp->planes + planenum;
            out->drawflags = side ? DSURF_PLANEBACK : 0;
            out->firstsurfedge = bsp->surfedges + firstedge;
            out->numsurfedges = (uint16_t)numedges;
            out->texinfo = bsp->texinfo + texinfo;

            int s = 0;
            for (; s < MAX_LIGHTMAPS && styles[s] != 255; s++) {
                out->styles[s] = styles[s];
            }
            out->numstyles = (byte)s;
            for (; s < MAX_LIGHTMAPS; s++) {
                out->styles[s] = 255;
            }

            if (lightofs < 0 || !bsp->lightmap ||
                (out->texinfo->c.flags & (SURF_SKY | SURF_WARP)) ||
                (uint64_t)lightofs * 3ULL >= (uint64_t)bsp->numlightmapbytes) {
                out->lightmap = NULL;
                out->lightmap_hdr = NULL;
                out->deluxemap = NULL;
            } else {
                out->lightmap = bsp->lightmap + (size_t)lightofs * 3;
                out->lightmap_hdr = (bsp->lightmap_hdr &&
                    (uint64_t)lightofs < (uint64_t)bsp->numlightmap_hdr_luxels)
                    ? (bsp->lightmap_hdr + (size_t)lightofs) : NULL;
                out->deluxemap = (bsp->deluxemap &&
                    (uint64_t)lightofs * 3ULL < (uint64_t)bsp->numdeluxemapbytes)
                    ? (bsp->deluxemap + (size_t)lightofs * 3) : NULL;
            }
        }
    }

    // 10b. BSPX DECOUPLED_LM / LMSHIFT / LIGHTGRID_OCTREE
    if (bspx.decoupled_lm.len > 0 && (bspx.decoupled_lm.len % 40u) == 0 &&
        bspx.decoupled_lm.len / 40u >= num_faces) {
        const byte *in = buf + bspx.decoupled_lm.ofs;
        bool valid_dlm = true;
        for (uint32_t i = 0; i < num_faces; i++, in += 40) {
            mface_t *out = &bsp->faces[i];
            const uint16_t lm_w = RL16(in + 0);
            const uint16_t lm_h = RL16(in + 2);
            const int32_t lm_ofs = (int32_t)RL32(in + 4);

            out->lm_width = lm_w;
            out->lm_height = lm_h;
            for (int j = 0; j < 2; j++) {
                out->lm_axis[j][0] = LongToFloat(RL32(in + 8 + j * 16 + 0));
                out->lm_axis[j][1] = LongToFloat(RL32(in + 8 + j * 16 + 4));
                out->lm_axis[j][2] = LongToFloat(RL32(in + 8 + j * 16 + 8));
                out->lm_offset[j]  = LongToFloat(RL32(in + 8 + j * 16 + 12));
            }

            uint64_t face_luxels = (uint64_t)lm_w * (uint64_t)lm_h *
                                   (uint64_t)max((int)out->numstyles, 1);
            if (lm_ofs < 0 || lm_w == 0 || lm_h == 0 || !bsp->lightmap ||
                (out->texinfo->c.flags & SURF_SKY)) {
                out->lightmap = NULL;
                out->lightmap_hdr = NULL;
                out->deluxemap = NULL;
            } else if ((uint64_t)lm_ofs * 3ULL < (uint64_t)bsp->numlightmapbytes &&
                       face_luxels * 3ULL <= (uint64_t)bsp->numlightmapbytes - (uint64_t)lm_ofs * 3ULL) {
                out->lightmap = bsp->lightmap + (size_t)lm_ofs * 3;
                out->lightmap_hdr = (bsp->lightmap_hdr &&
                    (uint64_t)lm_ofs < (uint64_t)bsp->numlightmap_hdr_luxels &&
                    face_luxels <= (uint64_t)bsp->numlightmap_hdr_luxels - (uint64_t)lm_ofs)
                    ? (bsp->lightmap_hdr + (size_t)lm_ofs) : NULL;
                out->deluxemap = (bsp->deluxemap &&
                    (uint64_t)lm_ofs * 3ULL < (uint64_t)bsp->numdeluxemapbytes &&
                    face_luxels * 3ULL <= (uint64_t)bsp->numdeluxemapbytes - (uint64_t)lm_ofs * 3ULL)
                    ? (bsp->deluxemap + (size_t)lm_ofs * 3) : NULL;
            } else {
                out->lightmap = NULL;
                out->lightmap_hdr = NULL;
                out->deluxemap = NULL;
                valid_dlm = false;
            }
        }
        if (!valid_dlm) {
            Com_WPrintf("BSP_LoadQ1: DECOUPLED_LM had out-of-range offsets in %s\n", name);
        }
        bsp->lm_decoupled = true;
        q1->has_bspx_decoupled_lm = true;
    } else if (bspx.lmshift.len >= num_faces) {
        const byte *shifts = buf + bspx.lmshift.ofs;
        for (uint32_t i = 0; i < num_faces; i++) {
            mface_t *out = &bsp->faces[i];
            const mtexinfo_t *ti = out->texinfo;
            const int sh = Q_clip((int)shifts[i], 0, 7);
            const double inv_step = 1.0 / (double)(1 << sh);

            double mins[2] = { 999999.0, 999999.0 };
            double maxs[2] = { -999999.0, -999999.0 };
            for (uint16_t e = 0; e < out->numsurfedges; e++) {
                const msurfedge_t *se = &out->firstsurfedge[e];
                const vec_t *pt = bsp->vertices[bsp->edges[se->edge].v[se->vert]].point;
                for (int a = 0; a < 2; a++) {
                    double val = (double)pt[0] * (double)ti->axis[a][0]
                               + (double)pt[1] * (double)ti->axis[a][1]
                               + (double)pt[2] * (double)ti->axis[a][2]
                               + (double)ti->offset[a];
                    if (val < mins[a]) mins[a] = val;
                    if (val > maxs[a]) maxs[a] = val;
                }
            }
            int bmin0 = (int)floor(mins[0] * inv_step);
            int bmax0 = (int)ceil(maxs[0] * inv_step);
            int bmin1 = (int)floor(mins[1] * inv_step);
            int bmax1 = (int)ceil(maxs[1] * inv_step);

            VectorScale(ti->axis[0], (float)inv_step, out->lm_axis[0]);
            VectorScale(ti->axis[1], (float)inv_step, out->lm_axis[1]);
            out->lm_offset[0] = (float)((double)ti->offset[0] * inv_step - (double)bmin0);
            out->lm_offset[1] = (float)((double)ti->offset[1] * inv_step - (double)bmin1);
            out->lm_width  = (uint16_t)Q_clip(bmax0 - bmin0 + 1, 1, 256);
            out->lm_height = (uint16_t)Q_clip(bmax1 - bmin1 + 1, 1, 256);
        }
        bsp->lm_decoupled = true;
        q1->has_bspx_lmshift = true;
    }

    if (bspx.lightgrid.len > 0 && lightgrid_bytes > 0) {
        if (Q1_ParseLightgridOctree(bsp, buf + bspx.lightgrid.ofs, bspx.lightgrid.len)) {
            q1->has_bspx_lightgrid = true;
        }
    }

    if (bspx.facenormals.len >= 4) {
        const byte *fn = buf + bspx.facenormals.ofs;
        const size_t fn_len = bspx.facenormals.len;
        const uint32_t num_n = RL32(fn);
        size_t num_idx = 0;
        for (int fi = 0; fi < bsp->numfaces; fi++) {
            num_idx += bsp->faces[fi].numsurfedges;
        }
        if (num_n > 0 &&
            (uint64_t)num_n * 12ull + 4ull <= (uint64_t)fn_len &&
            (uint64_t)num_n * 12ull + 4ull + (uint64_t)num_idx * 12ull <= (uint64_t)fn_len) {
            vec3_t *normals = Z_Malloc((size_t)num_n * sizeof(vec3_t));
            uint32_t *indices = num_idx ? Z_Malloc(num_idx * sizeof(uint32_t)) : NULL;
            size_t off = 4u;
            for (uint32_t ni = 0; ni < num_n; ni++, off += 12u) {
                normals[ni][0] = LongToFloat(RL32(fn + off + 0));
                normals[ni][1] = LongToFloat(RL32(fn + off + 4));
                normals[ni][2] = LongToFloat(RL32(fn + off + 8));
            }
            bool ok = true;
            for (size_t k = 0; k < num_idx; k++, off += 12u) {
                uint32_t idx = RL32(fn + off);
                if (idx >= num_n) {
                    ok = false;
                    break;
                }
                indices[k] = idx;
            }
            if (ok) {
                bsp->normals.num_normals = num_n;
                bsp->normals.normals = normals;
                bsp->normals.normal_indices = indices;
            } else {
                Z_Free(normals);
                Z_Free(indices);
            }
        }
    }

    // 11. Marksurfaces -> LeafFaces
    bsp->numleaffaces = (int)num_marks;
    bsp->leaffaces = Q1_ALLOC(sizeof(mface_t *) * max(num_marks, 1u));
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_MARKSURFACES];
        for (uint32_t i = 0; i < num_marks; i++) {
            uint32_t facenum = (fmt == Q1_FMT_BSP29) ? RL16(in) : RL32(in);
            in += mark_disk_sz;
            Q1_ENSURE(facenum < num_faces, "Bad marksurface facenum");
            bsp->leaffaces[i] = bsp->faces + facenum;
        }
    }
#else
    if (bspx.rgblighting.len > 0 && (bspx.rgblighting.len % 3u) == 0) {
        q1->has_bspx_rgblighting = true;
    }
    if (bspx.lighting_e5bgr9.len > 0 && (bspx.lighting_e5bgr9.len % 4u) == 0) {
        q1->has_lit2 = true;
        q1->has_bspx_rgblighting = true;
    }
    if (bspx.decoupled_lm.len > 0 && (bspx.decoupled_lm.len % 40u) == 0 &&
        bspx.decoupled_lm.len / 40u >= num_faces) {
        q1->has_bspx_decoupled_lm = true;
    }
    if (bspx.lmshift.len >= num_faces) {
        q1->has_bspx_lmshift = true;
    }
#if !USE_REF
    if (bspx.lightgrid.len >= 45 &&
        buf[bspx.lightgrid.ofs + 36] >= 1 &&
        buf[bspx.lightgrid.ofs + 36] <= MAX_LIGHTMAPS) {
        q1->has_bspx_lightgrid = true;
    }
#endif

    // Build lightweight headless surface geometry so dedicated servers support DP_QC_GETSURFACE
    if (num_faces > 0 && num_verts > 0 && num_edges > 0 && num_surfedges > 0) {
        q1->num_ded_surfaces = (int)num_faces;
        q1->ded_surfaces = Z_Mallocz(sizeof(*q1->ded_surfaces) * num_faces);
        q1->num_ded_verts = (int)num_surfedges;
        q1->ded_verts = Z_Mallocz(sizeof(*q1->ded_verts) * num_surfedges);

        const byte *v_base  = buf + lump_ofs[Q1_LUMP_VERTEXES];
        const byte *e_base  = buf + lump_ofs[Q1_LUMP_EDGES];
        const byte *se_base = buf + lump_ofs[Q1_LUMP_SURFEDGES];
        const byte *f_in    = buf + lump_ofs[Q1_LUMP_FACES];
        uint32_t v_cursor   = 0;

        for (uint32_t i = 0; i < num_faces; i++) {
            uint32_t planenum, side, firstedge, numedges, texinfo;
            if (fmt == Q1_FMT_BSP29) {
                planenum  = RL16(f_in + 0);
                side      = RL16(f_in + 2);
                firstedge = RL32(f_in + 4);
                numedges  = RL16(f_in + 8);
                texinfo   = RL16(f_in + 10);
                f_in += 20;
            } else {
                planenum  = RL32(f_in + 0);
                side      = RL32(f_in + 4);
                firstedge = RL32(f_in + 8);
                numedges  = RL32(f_in + 12);
                texinfo   = RL32(f_in + 16);
                f_in += 28;
            }
            if (planenum >= num_planes || texinfo >= num_texinfo ||
                numedges < 3 || numedges > 4096 ||
                (uint64_t)firstedge + (uint64_t)numedges > num_surfedges ||
                v_cursor + numedges > num_surfedges) {
                continue;
            }
            q1_ded_surface_t *ds = &q1->ded_surfaces[i];
            VectorCopy(bsp->planes[planenum].normal, ds->normal);
            ds->dist = bsp->planes[planenum].dist;
            if (side) {
                VectorNegate(ds->normal, ds->normal);
                ds->dist = -ds->dist;
            }
            ds->miptex_index = (q1->texinfo_miptex && texinfo < num_texinfo)
                                   ? q1->texinfo_miptex[texinfo] : -1;
            ds->first_vert = v_cursor;
            ds->num_verts = (uint16_t)numedges;
            for (uint32_t k = 0; k < numedges; k++) {
                int32_t se_idx = (int32_t)RL32(se_base + (firstedge + k) * 4);
                uint32_t edge_i = (se_idx < 0) ? (uint32_t)(-(int64_t)se_idx) : (uint32_t)se_idx;
                uint32_t v_which = (se_idx < 0) ? 1u : 0u;
                if (edge_i >= num_edges) {
                    VectorClear(q1->ded_verts[v_cursor]);
                    v_cursor++;
                    continue;
                }
                uint32_t vi;
                if (fmt == Q1_FMT_BSP29) {
                    vi = RL16(e_base + edge_i * 4 + v_which * 2);
                } else {
                    vi = RL32(e_base + edge_i * 8 + v_which * 4);
                }
                if (vi >= num_verts) {
                    VectorClear(q1->ded_verts[v_cursor]);
                    v_cursor++;
                    continue;
                }
                const byte *vp = v_base + vi * 12;
                q1->ded_verts[v_cursor][0] = LongToFloat(RL32(vp + 0));
                q1->ded_verts[v_cursor][1] = LongToFloat(RL32(vp + 4));
                q1->ded_verts[v_cursor][2] = LongToFloat(RL32(vp + 8));
                v_cursor++;
            }
        }
    }
#endif

    // 12. Leafs + Q1 leaf contents/ambient + PVS
    bsp->numleafs = (int)num_leafs;
    bsp->leafs = Q1_ALLOC(sizeof(mleaf_t) * num_leafs);
    q1->leaf_contents = Z_Mallocz(sizeof(int) * num_leafs);
    q1->leaf_ambients = Z_Mallocz(sizeof(*q1->leaf_ambients) * num_leafs);

    leaf_visofs = Z_Malloc(sizeof(int32_t) * num_leafs);
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_LEAFS];
        for (uint32_t i = 0; i < num_leafs; i++) {
            mleaf_t *out = &bsp->leafs[i];
            int32_t q1_contents = (int32_t)RL32(in + 0);
            int32_t visofs      = (int32_t)RL32(in + 4);
            float mins[3], maxs[3];
            uint32_t firstmark, nummark;
            const byte *amb;

            if (fmt == Q1_FMT_BSP29) {
                for (int k = 0; k < 3; k++) mins[k] = (int16_t)RL16(in + 8 + k * 2);
                for (int k = 0; k < 3; k++) maxs[k] = (int16_t)RL16(in + 14 + k * 2);
                firstmark = RL16(in + 20);
                nummark   = RL16(in + 22);
                amb       = in + 24;
                in += 28;
            } else if (fmt == Q1_FMT_2PSB) {
                for (int k = 0; k < 3; k++) mins[k] = (int16_t)RL16(in + 8 + k * 2);
                for (int k = 0; k < 3; k++) maxs[k] = (int16_t)RL16(in + 14 + k * 2);
                firstmark = RL32(in + 20);
                nummark   = RL32(in + 24);
                amb       = in + 28;
                in += 32;
            } else {
                for (int k = 0; k < 3; k++) mins[k] = LongToFloat(RL32(in + 8 + k * 4));
                for (int k = 0; k < 3; k++) maxs[k] = LongToFloat(RL32(in + 20 + k * 4));
                firstmark = RL32(in + 32);
                nummark   = RL32(in + 36);
                amb       = in + 40;
                in += 44;
            }

            out->plane = NULL;
            out->parent = NULL;
            out->contents[0] = out->contents[1] = Q1_ContentsToQ2(q1_contents);
            out->cluster = (i == 0) ? -1 : (int)(i - 1);
            out->area = (i == 0) ? 0 : 1;
            q1->leaf_contents[i] = q1_contents;
            memcpy(q1->leaf_ambients[i], amb, Q1_NUM_AMBIENTS);
            leaf_visofs[i] = visofs;

#if USE_REF
            VectorCopy(mins, out->mins);
            VectorCopy(maxs, out->maxs);
            Q1_ENSURE((uint64_t)firstmark + (uint64_t)nummark <= num_marks, "Bad leaf marksurfaces");
            out->firstleafface = bsp->leaffaces + firstmark;
            out->numleaffaces = (int)nummark;
            out->visframe = -1;
#else
            (void)mins;
            (void)maxs;
            (void)firstmark;
            (void)nummark;
#endif
        }
    }

    // 13. Nodes + synthesized hull 0 clipnodes
    bsp->numnodes = (int)num_nodes;
    bsp->nodes = Q1_ALLOC(sizeof(mnode_t) * num_nodes);
    q1->num_hull0_nodes = (int)num_nodes;
    q1->hull0_nodes = Z_Mallocz(sizeof(q1_clipnode_t) * num_nodes);
#if !USE_REF
    q1->num_ded_nodes = (int)num_nodes;
    q1->ded_nodes = Z_Mallocz(sizeof(q1_ded_node_t) * num_nodes);
#endif
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_NODES];
        for (uint32_t i = 0; i < num_nodes; i++) {
            mnode_t *out = &bsp->nodes[i];
            uint32_t planenum = RL32(in + 0);
            int32_t child[2];
            float mins[3], maxs[3];
            uint32_t firstface, numface;

            if (fmt == Q1_FMT_BSP29) {
                child[0]  = (int16_t)RL16(in + 4);
                child[1]  = (int16_t)RL16(in + 6);
                for (int k = 0; k < 3; k++) mins[k] = (int16_t)RL16(in + 8 + k * 2);
                for (int k = 0; k < 3; k++) maxs[k] = (int16_t)RL16(in + 14 + k * 2);
                firstface = RL16(in + 20);
                numface   = RL16(in + 22);
                in += 24;
            } else if (fmt == Q1_FMT_2PSB) {
                child[0]  = (int32_t)RL32(in + 4);
                child[1]  = (int32_t)RL32(in + 8);
                for (int k = 0; k < 3; k++) mins[k] = (int16_t)RL16(in + 12 + k * 2);
                for (int k = 0; k < 3; k++) maxs[k] = (int16_t)RL16(in + 18 + k * 2);
                firstface = RL32(in + 24);
                numface   = RL32(in + 28);
                in += 32;
            } else {
                child[0]  = (int32_t)RL32(in + 4);
                child[1]  = (int32_t)RL32(in + 8);
                for (int k = 0; k < 3; k++) mins[k] = LongToFloat(RL32(in + 12 + k * 4));
                for (int k = 0; k < 3; k++) maxs[k] = LongToFloat(RL32(in + 24 + k * 4));
                firstface = RL32(in + 36);
                numface   = RL32(in + 40);
                in += 44;
            }

            Q1_ENSURE(planenum < num_planes, "Bad node planenum");
            out->plane = bsp->planes + planenum;
            out->parent = NULL;

            q1->hull0_nodes[i].planenum = (int)planenum;

            for (int c = 0; c < 2; c++) {
                if (child[c] < 0) {
                    uint32_t leaf_idx = (uint32_t)(-(child[c] + 1));
                    Q1_ENSURE(leaf_idx < num_leafs, "Bad node leaf child");
                    out->children[c] = (mnode_t *)(bsp->leafs + leaf_idx);
                    q1->hull0_nodes[i].children[c] = q1->leaf_contents[leaf_idx];
                } else {
                    Q1_ENSURE((uint32_t)child[c] < num_nodes, "Bad node child");
                    out->children[c] = bsp->nodes + child[c];
                    q1->hull0_nodes[i].children[c] = child[c];
                }
            }

#if USE_REF
            VectorCopy(mins, out->mins);
            VectorCopy(maxs, out->maxs);
            Q1_ENSURE((uint64_t)firstface + (uint64_t)numface <= num_faces, "Bad node faces");
            out->firstface = bsp->faces + firstface;
            out->numfaces = (int)numface;
            out->visframe = -1;
#else
            Q1_ENSURE((uint64_t)firstface + (uint64_t)numface <= num_faces, "Bad node faces");
            VectorCopy(mins, q1->ded_nodes[i].mins);
            VectorCopy(maxs, q1->ded_nodes[i].maxs);
            q1->ded_nodes[i].firstface = firstface;
            q1->ded_nodes[i].numfaces = numface;
#endif
        }
    }

    // 14. Clipnodes
    q1->num_clipnodes = (int)num_clipnodes;
    if (num_clipnodes > 0) {
        q1->clipnodes = Z_Mallocz(sizeof(q1_clipnode_t) * num_clipnodes);
        const byte *in = buf + lump_ofs[Q1_LUMP_CLIPNODES];
        for (uint32_t i = 0; i < num_clipnodes; i++) {
            uint32_t planenum = RL32(in + 0);
            int32_t c0, c1;
            if (fmt == Q1_FMT_BSP29) {
                c0 = (int16_t)RL16(in + 4);
                c1 = (int16_t)RL16(in + 6);
                in += 8;
            } else {
                c0 = (int32_t)RL32(in + 4);
                c1 = (int32_t)RL32(in + 8);
                in += 12;
            }
            Q1_ENSURE(planenum < num_planes, "Bad clipnode planenum");
            Q1_ENSURE(c0 < 0 || (uint32_t)c0 < num_clipnodes, "Bad clipnode child 0");
            Q1_ENSURE(c1 < 0 || (uint32_t)c1 < num_clipnodes, "Bad clipnode child 1");
            q1->clipnodes[i].planenum = (int)planenum;
            q1->clipnodes[i].children[0] = c0;
            q1->clipnodes[i].children[1] = c1;
        }
    }

    // 15. Submodels + hull setup
    q1->is_hexen2 = is_hexen2_bsp;
    bsp->nummodels = (int)num_models;
    bsp->models = Q1_ALLOC(sizeof(mmodel_t) * num_models);
    q1->num_submodels = (int)num_models;
    q1->submodels = Z_Mallocz(sizeof(q1_submodel_t) * num_models);
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_MODELS];
        const int disk_hulls = is_hexen2_bsp ? H2_MAX_MAP_HULLS : 4;
        const size_t tail_ofs = is_hexen2_bsp ? 68u : 52u;
        const bool is_h2_mp = is_hexen2_bsp && fs_game && !Q_stricmp(fs_game->string, "portals");

        for (uint32_t i = 0; i < num_models; i++, in += model_disk_sz) {
            mmodel_t *m = &bsp->models[i];
            q1_submodel_t *sm = &q1->submodels[i];

            for (int k = 0; k < 3; k++) {
                // Match retail Quake Mod_LoadSubmodels: spread disk mins/maxs by 1 unit
                // so thin planar brush entities (e.g. func_illusionary) never invert bounds.
                float lo = LongToFloat(RL32(in + k * 4)) - 1.0f;
                float hi = LongToFloat(RL32(in + 12 + k * 4)) + 1.0f;
                if (lo > hi) {
                    float mid = 0.5f * (lo + hi);
                    lo = hi = mid;
                }
                sm->mins[k] = lo;
                sm->maxs[k] = hi;
                sm->origin[k] = LongToFloat(RL32(in + 24 + k * 4));
                m->mins[k] = lo;
                m->maxs[k] = hi;
                m->origin[k] = sm->origin[k];
            }
            for (int h = 0; h < disk_hulls; h++) {
                sm->headnode[h] = (int32_t)RL32(in + 36 + h * 4);
            }
            for (int h = disk_hulls; h < Q1_MAX_MAP_HULLS; h++) {
                sm->headnode[h] = 0;
            }
            sm->visleafs  = (int32_t)RL32(in + tail_ofs + 0);
            sm->firstface = (int32_t)RL32(in + tail_ofs + 4);
            sm->numfaces  = (int32_t)RL32(in + tail_ofs + 8);

            if (sm->headnode[0] < 0) {
                uint32_t lf = (uint32_t)(-(sm->headnode[0] + 1));
                Q1_ENSURE(lf < num_leafs, "Bad model headleaf");
                m->headnode = (mnode_t *)(bsp->leafs + lf);
            } else {
                Q1_ENSURE((uint32_t)sm->headnode[0] < num_nodes, "Bad model headnode");
                m->headnode = bsp->nodes + sm->headnode[0];
            }

            // Hull 0: point hull (from BSP nodes)
            sm->hulls[0].clipnodes = q1->hull0_nodes;
            sm->hulls[0].planes = bsp->planes;
            sm->hulls[0].firstclipnode = sm->headnode[0];
            sm->hulls[0].lastclipnode = q1->num_hull0_nodes - 1;
            VectorClear(sm->hulls[0].clip_mins);
            VectorClear(sm->hulls[0].clip_maxs);

            for (int h = 1; h < Q1_MAX_MAP_HULLS; h++) {
                sm->hulls[h].clipnodes = q1->clipnodes;
                sm->hulls[h].planes = bsp->planes;
                sm->hulls[h].firstclipnode = sm->headnode[h];
                sm->hulls[h].lastclipnode = q1->num_clipnodes - 1;
                VectorClear(sm->hulls[h].clip_mins);
                VectorClear(sm->hulls[h].clip_maxs);
            }

            if (is_hexen2_bsp) {
                // Hexen II 6 active collision hulls
                VectorSet(sm->hulls[1].clip_mins, -16, -16, -24);
                VectorSet(sm->hulls[1].clip_maxs,  16,  16,  32);

                VectorSet(sm->hulls[2].clip_mins, -24, -24, -20);
                VectorSet(sm->hulls[2].clip_maxs,  24,  24,  20);

                VectorSet(sm->hulls[3].clip_mins, -16, -16, -12);
                VectorSet(sm->hulls[3].clip_maxs,  16,  16,  16);

                if (is_h2_mp) {
                    // Portal of Praevus pentacle hull [-8,-8,-8]..[8,8,8]
                    VectorSet(sm->hulls[4].clip_mins, -8, -8, -8);
                    VectorSet(sm->hulls[4].clip_maxs,  8,  8,  8);
                } else {
                    // Original Hexen II hydra/boss hull [-40,-40,-42]..[40,40,42]
                    VectorSet(sm->hulls[4].clip_mins, -40, -40, -42);
                    VectorSet(sm->hulls[4].clip_maxs,  40,  40,  42);
                }

                VectorSet(sm->hulls[5].clip_mins, -48, -48, -50);
                VectorSet(sm->hulls[5].clip_maxs,  48,  48,  50);
            } else {
                // Quake 1 hulls
                VectorSet(sm->hulls[1].clip_mins, -16, -16, -24);
                VectorSet(sm->hulls[1].clip_maxs,  16,  16,  32);

                VectorSet(sm->hulls[2].clip_mins, -32, -32, -24);
                VectorSet(sm->hulls[2].clip_maxs,  32,  32,  64);
            }

#if USE_REF
            if (i > 0) {
                Q1_ENSURE(sm->firstface >= 0 && sm->numfaces >= 0 &&
                          (uint64_t)sm->firstface + (uint64_t)sm->numfaces <= num_faces,
                          "Bad submodel faces");
                m->firstface = bsp->faces + sm->firstface;
                m->numfaces = sm->numfaces;
                m->radius = RadiusFromBounds(m->mins, m->maxs);
            }
#endif
        }
    }

    // Set parent pointers on world BSP tree (skipping shared solid leaf 0)
    Q1_SetTreeParents(bsp, bsp->models[0].headnode);

    // 16. Build PVS & PVS2 matrices + synthetic dvis_t for OpenGL/Vulkan/Shadow frontend
    if (num_clusters > 0 && num_clusters <= MAX_MAP_CLUSTERS) {
        const size_t rowsize = vis_row_size;
        const size_t hdrsize = 4 + (size_t)num_clusters * 8;
        const size_t raw_vis_len = lump_len[Q1_LUMP_VISIBILITY];

        bsp->visrowsize = (int)rowsize;
        bsp->numvisibility = (int)(hdrsize + raw_vis_len);
        bsp->vis = Q1_ALLOC(hdrsize + raw_vis_len);
        bsp->vis->numclusters = num_clusters;

        if (raw_vis_len > 0) {
            memcpy((byte *)bsp->vis + hdrsize, buf + lump_ofs[Q1_LUMP_VISIBILITY], raw_vis_len);
        }
        for (uint32_t c = 0; c < num_clusters; c++) {
            int32_t vofs = leaf_visofs[c + 1];
            uint32_t mapped = (vofs >= 0 && (uint32_t)vofs < raw_vis_len)
                                  ? (uint32_t)(hdrsize + (size_t)vofs)
                                  : (uint32_t)hdrsize;
            bsp->vis->bitofs[c][DVIS_PVS] = mapped;
            bsp->vis->bitofs[c][DVIS_PHS] = mapped;
        }

        /* Keep dense PVS/PVS2 tables bounded for mega-maps (e.g. ad_azad's 35k clusters)
         * and 32-bit/low-RAM systems: BSP_ClusterVis decompresses bsp->vis RLE on demand
         * in microseconds whenever pvs_matrix or pvs2_matrix is omitted. */
        const size_t max_dense_pvs_bytes = 16u * 1024u * 1024u;
        if (rowsize <= SIZE_MAX / num_clusters &&
            rowsize * num_clusters <= max_dense_pvs_bytes) {
            const size_t matrix_size = rowsize * num_clusters;
            byte *pvs_matrix = Z_Mallocz(matrix_size);
            const byte *raw_vis = raw_vis_len ? (buf + lump_ofs[Q1_LUMP_VISIBILITY]) : NULL;

            for (uint32_t c = 0; c < num_clusters; c++) {
                byte *row = pvs_matrix + rowsize * c;
                Q1_DecompressPVSRow(raw_vis, raw_vis_len, leaf_visofs[c + 1], row, (int)rowsize);
                // Always ensure a leaf sees itself
                Q_SetBit(row, c);
            }
            bsp->pvs_matrix = pvs_matrix;

            // 2-hop PVS2 union with 64-bit word ORs (only when cluster count is modest)
            if (num_clusters <= 4096) {
                byte *pvs2_matrix = Z_Mallocz(matrix_size);
                for (uint32_t c = 0; c < num_clusters; c++) {
                    const byte *src = pvs_matrix + rowsize * c;
                    byte *dst = pvs2_matrix + rowsize * c;
                    memcpy(dst, src, rowsize);

                    for (size_t byte_idx = 0; byte_idx < rowsize; byte_idx++) {
                        uint32_t bits = src[byte_idx];
                        while (bits) {
                            unsigned bit = 0;
                            uint32_t low = bits & (0u - bits);
                            while ((low >> bit) > 1u) bit++;
                            bits &= bits - 1u;
                            uint32_t other = (uint32_t)(byte_idx * 8u + bit);
                            if (other >= num_clusters || other == c) continue;
                            const byte *other_row = pvs_matrix + rowsize * other;
                            size_t j = 0;
                            for (; j + sizeof(uint64_t) <= rowsize; j += sizeof(uint64_t)) {
                                uint64_t a, b;
                                memcpy(&a, dst + j, sizeof(a));
                                memcpy(&b, other_row + j, sizeof(b));
                                a |= b;
                                memcpy(dst + j, &a, sizeof(a));
                            }
                            for (; j < rowsize; j++) {
                                dst[j] |= other_row[j];
                            }
                        }
                    }
                }
                bsp->pvs2_matrix = pvs2_matrix;
            }
        }
    }

    // Detect cross-liquid visibility (water-vised heuristic, #54)
    q1->has_liquid_leafs = false;
    if (q1->leaf_contents) {
        for (int li = 1; li < bsp->numleafs; li++) {
            int c = q1->leaf_contents[li];
            if (c == Q1_CONTENTS_WATER || c == Q1_CONTENTS_SLIME || c == Q1_CONTENTS_LAVA) {
                q1->has_liquid_leafs = true;
                break;
            }
        }
    }
    q1->is_watervised = Q1_BSP_DetectWaterVis(bsp, q1);

    Z_Free(leaf_visofs);
    if (ext_ent_data) {
        FS_FreeFile(ext_ent_data);
    }
    if (lit_data) {
        FS_FreeFile(lit_data);
    }

    Hunk_End(&bsp->hunk);

    // Optional SlopStudio slopmap2 external relight (.relight / RLIT v1.0)
    // Loaded strictly after bsp->checksum so multiplayer/demo checksums never change.
    RLIT_TryLoadForBsp(bsp, name, buf, filelen, is_hexen2_bsp);

    *bsp_p = bsp;
    return Q_ERR_SUCCESS;

fail:
    Z_Free(leaf_visofs);
    if (ext_ent_data) {
        FS_FreeFile(ext_ent_data);
    }
    if (lit_data) {
        FS_FreeFile(lit_data);
    }
    if (bsp) {
        RLIT_Free(bsp->relight);
        bsp->relight = NULL;
        Q1_BSP_FreeData(bsp->q1_data);
        bsp->q1_data = NULL;
#if USE_REF
        Z_Freep(&bsp->deluxemap);
        Z_Freep(&bsp->normals.normals);
        Z_Freep(&bsp->normals.normal_indices);
#endif
        Z_Freep(&bsp->pvs_matrix);
        Z_Freep(&bsp->pvs2_matrix);
        Hunk_Free(&bsp->hunk);
        Z_Free(bsp);
    }
    return ret;
}

bool Q1_BSP_DetectWaterVis(const bsp_t *bsp, const q1_bsp_data_t *q1)
{
    if (!bsp || !q1 || !q1->leaf_contents || !bsp->vis || bsp->numleafs <= 1) {
        return true;
    }

    int num_clusters = (int)bsp->vis->numclusters;
    if (num_clusters <= 0 || bsp->visrowsize <= 0) {
        return true;
    }

    /* Only inspect world visleafs (1..max_visleaf); inline submodel leafs beyond
     * world visleafs have visofs == -1 and decompress to all-0xFF PVS rows (#54). */
    int max_visleaf = bsp->numleafs - 1;
    if (q1->num_submodels > 0 && q1->submodels &&
        q1->submodels[0].visleafs > 0 && q1->submodels[0].visleafs < max_visleaf) {
        max_visleaf = q1->submodels[0].visleafs;
    }

    /* Track which world visleaf clusters are liquid vs empty air */
    bool any_liquid = false;
    bool any_air = false;
    for (int i = 1; i <= max_visleaf; i++) {
        int c = q1->leaf_contents[i];
        int cl = bsp->leafs[i].cluster;
        if (cl < 0 || cl >= num_clusters) continue;
        if (c == Q1_CONTENTS_WATER || c == Q1_CONTENTS_SLIME || c == Q1_CONTENTS_LAVA) {
            any_liquid = true;
        } else if (c == Q1_CONTENTS_EMPTY) {
            any_air = true;
        }
    }
    if (!any_liquid || !any_air) {
        return true;
    }

    /* Build compact bitset of liquid clusters so each air leaf check is O(visrowsize / 8) */
    size_t rowsize = (size_t)bsp->visrowsize;
    byte *liquid_mask = Z_Mallocz(rowsize);
    for (int i = 1; i <= max_visleaf; i++) {
        int c = q1->leaf_contents[i];
        int cl = bsp->leafs[i].cluster;
        if (cl >= 0 && cl < num_clusters &&
            (c == Q1_CONTENTS_WATER || c == Q1_CONTENTS_SLIME || c == Q1_CONTENTS_LAVA)) {
            Q_SetBit(liquid_mask, cl);
        }
    }

    byte *row_scratch = bsp->pvs_matrix ? NULL : Z_Malloc(rowsize);
    const byte *vis_base = (const byte *)bsp->vis;
    const size_t vis_total = (size_t)bsp->numvisibility;
    bool found_cross_vis = false;

    for (int i = 1; i <= max_visleaf && !found_cross_vis; i++) {
        if (q1->leaf_contents[i] != Q1_CONTENTS_EMPTY) {
            continue;
        }
        int cl = bsp->leafs[i].cluster;
        if (cl < 0 || cl >= num_clusters) {
            continue;
        }
        const byte *pvs = NULL;
        if (bsp->pvs_matrix) {
            pvs = bsp->pvs_matrix + rowsize * (size_t)cl;
        } else {
            uint32_t ofs = bsp->vis->bitofs[cl][DVIS_PVS];
            if (ofs < vis_total) {
                Q1_DecompressPVSRow(vis_base + ofs, vis_total - ofs, 0, row_scratch, (int)rowsize);
                pvs = row_scratch;
            }
        }
        if (!pvs) {
            continue;
        }
        for (size_t b = 0; b < rowsize; b++) {
            if (pvs[b] & liquid_mask[b]) {
                found_cross_vis = true;
                break;
            }
        }
    }

    Z_Free(row_scratch);
    Z_Free(liquid_mask);
    return found_cross_vis;
}

bool Q1_BSP_ShouldBypassPVSForUnvisedWater(const bsp_t *bsp)
{
    if (!bsp || !bsp->q1_data || bsp->q1_data->is_watervised || !bsp->q1_data->has_liquid_leafs) {
        return false;
    }
    cvar_t *policy = Cvar_FindVar("r_q1_unvised_water");
    if (!policy || !policy->integer) {
        return false;
    }
    const q1_worldspawn_meta_t *ws = &bsp->q1_data->worldspawn;
    static const char *const cvars[3] = { "r_wateralpha", "r_slimealpha", "r_lavaalpha" };
    const bool ws_has[3] = { ws->has_wateralpha, ws->has_slimealpha, ws->has_lavaalpha };
    const float ws_val[3] = { ws->wateralpha, ws->slimealpha, ws->lavaalpha };
    for (int i = 0; i < 3; i++) {
        cvar_t *cv = Cvar_FindVar(cvars[i]);
        float alpha = 1.0f;
        if (cv && (cv->flags & CVAR_MODIFIED)) {
            alpha = cv->value;
        } else if (ws_has[i]) {
            alpha = ws_val[i];
        } else if (cv) {
            alpha = cv->value;
        }
        if (alpha < 0.99f) {
            return true;
        }
    }
    return false;
}

bool Q1_BSP_PackSkySheetRGBA(const byte *src_rgba, int src_w, int src_h,
                             int *out_layer_w, int *out_layer_h, byte **out_packed)
{
    if (!src_rgba || src_w <= 0 || src_h <= 0 || src_w > 4096 || src_h > 4096 ||
        !out_layer_w || !out_layer_h || !out_packed) {
        return false;
    }

    if (src_w == 2 * src_h && src_h >= 8) {
        const int lw = src_h;
        const int lh = src_h;
        const size_t layer_bytes = (size_t)lw * (size_t)lh * 4u;
        byte *packed = Z_Malloc(layer_bytes * 2u);
        byte *alpha_dst = packed;
        byte *solid_dst = packed + layer_bytes;

        for (int y = 0; y < lh; y++) {
            const byte *row = src_rgba + (size_t)y * (size_t)src_w * 4u;
            memcpy(alpha_dst + (size_t)y * (size_t)lw * 4u, row, (size_t)lw * 4u);
            memcpy(solid_dst + (size_t)y * (size_t)lw * 4u, row + (size_t)lw * 4u, (size_t)lw * 4u);
        }
        /* If the external 24-bit left half is opaque RGB (all alpha==255), treat pure black
         * texels (rgb==0) as transparent sky holes matching Quake 1 palette index 0. */
        bool has_any_alpha = false;
        const size_t layer_px = (size_t)lw * (size_t)lh;
        for (size_t i = 0; i < layer_px; i++) {
            if (alpha_dst[i * 4u + 3u] < 255u) {
                has_any_alpha = true;
                break;
            }
        }
        if (!has_any_alpha) {
            for (size_t i = 0; i < layer_px; i++) {
                byte *px = alpha_dst + i * 4u;
                if (px[0] == 0 && px[1] == 0 && px[2] == 0) {
                    px[3] = 0;
                }
            }
        }
        *out_layer_w = lw;
        *out_layer_h = lh;
        *out_packed = packed;
        return true;
    }

    /* Non-2:1 external sky: treat as single opaque background layer with transparent top layer */
    const size_t layer_bytes = (size_t)src_w * (size_t)src_h * 4u;
    byte *packed = Z_Mallocz(layer_bytes * 2u);
    memcpy(packed + layer_bytes, src_rgba, layer_bytes);
    *out_layer_w = src_w;
    *out_layer_h = src_h;
    *out_packed = packed;
    return true;
}

bool Q1_BSP_PackSkyLayersRGBA(const byte *solid_rgba, int solid_w, int solid_h,
                              const byte *alpha_rgba, int alpha_w, int alpha_h,
                              int *out_layer_w, int *out_layer_h, byte **out_packed)
{
    if (!solid_rgba || solid_w <= 0 || solid_h <= 0 || solid_w > 4096 || solid_h > 4096 ||
        !out_layer_w || !out_layer_h || !out_packed) {
        return false;
    }
    const size_t layer_bytes = (size_t)solid_w * (size_t)solid_h * 4u;
    byte *packed = Z_Mallocz(layer_bytes * 2u);
    memcpy(packed + layer_bytes, solid_rgba, layer_bytes);
    if (alpha_rgba && alpha_w > 0 && alpha_h > 0) {
        if (alpha_w == solid_w && alpha_h == solid_h) {
            memcpy(packed, alpha_rgba, layer_bytes);
        } else {
            /* Nearest-neighbor resample alpha layer to match solid layer dimensions */
            for (int y = 0; y < solid_h; y++) {
                int sy = (y * alpha_h) / solid_h;
                for (int x = 0; x < solid_w; x++) {
                    int sx = (x * alpha_w) / solid_w;
                    memcpy(packed + ((size_t)y * (size_t)solid_w + (size_t)x) * 4u,
                           alpha_rgba + ((size_t)sy * (size_t)alpha_w + (size_t)sx) * 4u, 4u);
                }
            }
        }
    }
    *out_layer_w = solid_w;
    *out_layer_h = solid_h;
    *out_packed = packed;
    return true;
}

bool Q1_BSP_SynthesizeSkyCubemap(const q1_miptex_t *mt, int face_size,
                                 byte *out_faces[6])
{
    if (!mt || !mt->rgba || !mt->is_sky || face_size <= 0 || face_size > 512 || !out_faces) {
        return false;
    }

    // Must match vk_world_sky_st_to_vec / st_to_vec face orientation in vk_world_sky.frag!
    static const int8_t st_to_vec[6][3] = {
        {  3, -1,  2 },
        { -3,  1,  2 },
        {  1,  3,  2 },
        { -1, -3,  2 },
        { -2, -1,  3 },
        {  2, -1, -3 },
    };

    const int lw = (mt->sky_layer_w > 0) ? mt->sky_layer_w : 128;
    const int lh = (mt->sky_layer_h > 0) ? mt->sky_layer_h : 128;
    const size_t layer_bytes = (size_t)lw * (size_t)lh * 4u;
    const byte *fg = mt->rgba;                  // lw x lh alpha clouds
    const byte *bg = mt->rgba + layer_bytes;    // lw x lh solid sky
    const float u_ratio = (float)lw / 128.0f;
    const float v_ratio = (float)lh / 128.0f;

    for (int f = 0; f < 6; f++) {
        byte *dst = out_faces[f];
        if (!dst) {
            return false;
        }
        for (int y = 0; y < face_size; y++) {
            // Note: in vk_world_sky.frag, uv.y = 1 - (t + 1)*0.5, so t = 1 - 2*(y+0.5)/face_size
            const float t = 1.0f - 2.0f * ((float)y + 0.5f) / (float)face_size;
            for (int x = 0; x < face_size; x++) {
                const float s = 2.0f * ((float)x + 0.5f) / (float)face_size - 1.0f;
                const float b[3] = { s, t, 1.0f };
                vec3_t dir;
                for (int j = 0; j < 3; j++) {
                    int k = st_to_vec[f][j];
                    dir[j] = (k < 0) ? -b[-k - 1] : b[k - 1];
                }

                // Classic Quake 1 flattened sky hemisphere projection (z *= 3)
                dir[2] *= 3.0f;
                float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                if (len < 1e-6f) len = 1.0f;
                const float scale = (6.0f * 63.0f) / len;
                const float su = dir[0] * scale;
                const float sv = dir[1] * scale;

                int bu = ((int)floorf(su * u_ratio)) % lw;
                if (bu < 0) bu += lw;
                int bv = ((int)floorf(sv * v_ratio)) % lh;
                if (bv < 0) bv += lh;
                int fu = ((int)floorf((su + 24.0f) * u_ratio)) % lw;
                if (fu < 0) fu += lw;
                int fv = ((int)floorf((sv + 16.0f) * v_ratio)) % lh;
                if (fv < 0) fv += lh;

                const byte *bpx = bg + ((size_t)bv * (size_t)lw + (size_t)bu) * 4u;
                const byte *fpx = fg + ((size_t)fv * (size_t)lw + (size_t)fu) * 4u;

                byte *out = dst + ((size_t)y * (size_t)face_size + (size_t)x) * 4u;
                if (fpx[3] >= 255) {
                    out[0] = fpx[0];
                    out[1] = fpx[1];
                    out[2] = fpx[2];
                    out[3] = 255;
                } else if (fpx[3] > 0) {
                    unsigned a = fpx[3];
                    unsigned inv = 255u - a;
                    out[0] = (byte)((fpx[0] * a + bpx[0] * inv) / 255u);
                    out[1] = (byte)((fpx[1] * a + bpx[1] * inv) / 255u);
                    out[2] = (byte)((fpx[2] * a + bpx[2] * inv) / 255u);
                    out[3] = 255;
                } else {
                    out[0] = bpx[0];
                    out[1] = bpx[1];
                    out[2] = bpx[2];
                    out[3] = 255;
                }
            }
        }
    }
    return true;
}

#if USE_REF
static bool Q1_BSP_RecursiveLightPoint(lightpoint_t *point, int nolm_mask,
                                       const mnode_t *node, float p1f, float p2f,
                                       const vec3_t p1, const vec3_t p2)
{
    while (node && node->plane) {
        vec_t d1 = PlaneDiffFast(p1, node->plane);
        vec_t d2 = PlaneDiffFast(p2, node->plane);
        int side = (d1 < 0);

        if ((d2 < 0) == side) {
            node = node->children[side];
            continue;
        }

        vec_t frac = d1 / (d1 - d2);
        vec_t midf = p1f + (p2f - p1f) * frac;
        vec3_t mid;
        LerpVector(p1, p2, frac, mid);

        if (Q1_BSP_RecursiveLightPoint(point, nolm_mask, node->children[side], p1f, midf, p1, mid)) {
            return true;
        }

        mface_t *surf = node->firstface;
        for (int i = 0; i < node->numfaces; i++, surf++) {
            if (!surf->lightmap) {
                continue;
            }
            if (Q1_BSP_ShouldSkipLightPointFace(surf->drawflags, side, nolm_mask)) {
                continue;
            }

            vec_t s = DotProduct(surf->lm_axis[0], mid) + surf->lm_offset[0];
            vec_t t = DotProduct(surf->lm_axis[1], mid) + surf->lm_offset[1];
            if (s < 0 || s > surf->lm_width - 1) {
                continue;
            }
            if (t < 0 || t > surf->lm_height - 1) {
                continue;
            }

            point->surf = surf;
            point->plane = *surf->plane;
            point->s = s;
            point->t = t;
            point->fraction = midf;
            return true;
        }

        return Q1_BSP_RecursiveLightPoint(point, nolm_mask, node->children[side ^ 1], midf, p2f, mid, p2);
    }
    return false;
}

void Q1_BSP_LightPoint(lightpoint_t *point, const vec3_t start, const vec3_t end,
                       const mnode_t *headnode, int nolm_mask)
{
    point->surf = NULL;
    point->fraction = 1.0f;
    Q1_BSP_RecursiveLightPoint(point, nolm_mask, headnode, 0.0f, 1.0f, start, end);
    LerpVector(start, end, point->fraction, point->pos);
}

void Q1_BSP_TransformedLightPoint(lightpoint_t *point, const vec3_t start, const vec3_t end,
                                  const mnode_t *headnode, int nolm_mask,
                                  const vec3_t origin, const vec3_t angles)
{
    vec3_t start_l, end_l;
    vec3_t axis[3];

    point->surf = NULL;
    point->fraction = 1.0f;

    VectorSubtract(start, origin, start_l);
    VectorSubtract(end, origin, end_l);

    if (angles) {
        AnglesToAxis(angles, axis);
        RotatePoint(start_l, axis);
        RotatePoint(end_l, axis);
    }

    if (!Q1_BSP_RecursiveLightPoint(point, nolm_mask, headnode, 0.0f, 1.0f, start_l, end_l)) {
        return;
    }

    if (angles) {
        TransposeAxis(axis);
        RotatePoint(point->plane.normal, axis);
    }
    point->plane.dist += DotProduct(point->plane.normal, origin);
    LerpVector(start, end, point->fraction, point->pos);
}
#endif
