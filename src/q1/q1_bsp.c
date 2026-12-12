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
#include "q1/q1_wad.h"
#include "common/common.h"
#include "common/error.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/mdfour.h"
#include "common/utils.h"
#include "common/zone.h"
#include "system/hunk.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define Q1_BSP_ALIGN    64
#define Q1_QLIT_IDENT   MakeLittleLong('Q', 'L', 'I', 'T')

#define Q1_ALLOC(size)  Hunk_Alloc(&bsp->hunk, (size), Q1_BSP_ALIGN)

#define Q1_ENSURE(cond, msg) \
    do { if (!(cond)) { Com_SetLastError(va("%s: %s", __func__, (msg))); ret = Q_ERR_INVALID_FORMAT; goto fail; } } while (0)

typedef enum {
    Q1_FMT_BSP29 = 0,
    Q1_FMT_2PSB  = 1,
    Q1_FMT_BSP2  = 2,
} q1_bsp_fmt_t;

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

static void Q1_LoadMiptex(q1_bsp_data_t *q1, const byte *lump, uint32_t lumplen)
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

        const uint32_t w = RL32(m + 16);
        const uint32_t h = RL32(m + 20);
        const uint32_t mip0_ofs = RL32(m + 24);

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

        const uint64_t pix_count = (uint64_t)w * (uint64_t)h;
        const bool have_pixels = (mip0_ofs >= 40 && (uint64_t)ofs + (uint64_t)mip0_ofs + pix_count <= lumplen);
        const byte *src = have_pixels ? (m + mip0_ofs) : NULL;

        if (mt->is_sky && src && w == 256 && h == 128) {
            // Pack Q1 horizontal 256x128 sky (left 128x128 = alpha clouds, idx 0 trans;
            // right 128x128 = opaque background) into 128x256 vertical [alpha; solid]
            // matching fnTech2's IF_CLASSIC_SKY contract in OpenGL and Vulkan.
            mt->rgba = Z_Malloc(128 * 256 * 4);
            uint32_t *alpha_dst = (uint32_t *)mt->rgba;                 // top 128x128 (alpha clouds)
            uint32_t *solid_dst = (uint32_t *)mt->rgba + (128 * 128);   // bottom 128x128 (opaque sky)

            for (int y = 0; y < 128; y++) {
                const byte *row = src + y * 256;
                for (int x = 0; x < 128; x++) {
                    byte p = row[x];
                    if (p == 0) {
                        alpha_dst[y * 128 + x] = COLOR_RGBA(0, 0, 0, 0).u32;
                    } else {
                        alpha_dst[y * 128 + x] = pal_opaque[p];
                    }
                    solid_dst[y * 128 + x] = pal_opaque[row[x + 128]];
                }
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
}

static void Q1_BuildTexinfoAnimations(bsp_t *bsp, q1_bsp_data_t *q1)
{
#if USE_REF
    // Build Quake 1 +0..+9 primary and +a..+j alternate texture animation rings.
    for (int i = 0; i < bsp->numtexinfo; i++) {
        mtexinfo_t *ti = &bsp->texinfo[i];
        const char *name = ti->name;
        if (name[0] != '+' || !name[1]) {
            continue;
        }

        const char ch = (char)tolower((unsigned char)name[1]);
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'j'))) {
            continue;
        }

        mtexinfo_t *anims[10] = { 0 };
        mtexinfo_t *alts[10] = { 0 };
        int max_anim = 0;
        int max_alt = 0;

        for (int j = 0; j < bsp->numtexinfo; j++) {
            mtexinfo_t *tj = &bsp->texinfo[j];
            if (tj->name[0] != '+' || !tj->name[1]) {
                continue;
            }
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
    }

    const size_t node_disk_sz     = (fmt == Q1_FMT_BSP29) ? 24 : (fmt == Q1_FMT_2PSB ? 32 : 44);
    const size_t clipnode_disk_sz = (fmt == Q1_FMT_BSP29) ? 8 : 12;
    const size_t leaf_disk_sz     = (fmt == Q1_FMT_BSP29) ? 28 : (fmt == Q1_FMT_2PSB ? 32 : 44);
    const size_t face_disk_sz     = (fmt == Q1_FMT_BSP29) ? 20 : 28;
    const size_t edge_disk_sz     = (fmt == Q1_FMT_BSP29) ? 4 : 8;
    const size_t mark_disk_sz     = (fmt == Q1_FMT_BSP29) ? 2 : 4;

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
        (lump_len[Q1_LUMP_MODELS]       % 64) != 0) {
        Com_SetLastError("BSP_LoadQ1: lump has invalid alignment/size");
        return Q_ERR_INVALID_FORMAT;
    }

    const uint32_t num_planes    = lump_len[Q1_LUMP_PLANES] / 20;
    const uint32_t num_nodes     = (uint32_t)(lump_len[Q1_LUMP_NODES] / node_disk_sz);
    const uint32_t num_texinfo   = lump_len[Q1_LUMP_TEXINFO] / 40;
    const uint32_t num_clipnodes = (uint32_t)(lump_len[Q1_LUMP_CLIPNODES] / clipnode_disk_sz);
    const uint32_t num_leafs     = (uint32_t)(lump_len[Q1_LUMP_LEAFS] / leaf_disk_sz);
    const uint32_t num_models    = lump_len[Q1_LUMP_MODELS] / 64;
    const uint32_t num_entchars  = lump_len[Q1_LUMP_ENTITIES];
#if USE_REF
    const uint32_t num_verts     = lump_len[Q1_LUMP_VERTEXES] / 12;
    const uint32_t num_faces     = (uint32_t)(lump_len[Q1_LUMP_FACES] / face_disk_sz);
    const uint32_t num_marks     = (uint32_t)(lump_len[Q1_LUMP_MARKSURFACES] / mark_disk_sz);
    const uint32_t num_edges     = (uint32_t)(lump_len[Q1_LUMP_EDGES] / edge_disk_sz);
    const uint32_t num_surfedges = lump_len[Q1_LUMP_SURFEDGES] / 4;
    const uint32_t raw_light_len = lump_len[Q1_LUMP_LIGHTING];
#endif

    if (num_planes == 0 || num_nodes == 0 || num_leafs == 0 || num_models == 0) {
        Com_SetLastError("BSP_LoadQ1: empty geometry or models");
        return Q_ERR_INVALID_FORMAT;
    }
    if (num_models > MAX_MODELS - 2) {
        Com_SetLastError("BSP_LoadQ1: too many submodels");
        return Q_ERR_INVALID_FORMAT;
    }

    // Optional external .lit RGB lightmap
    byte *lit_data = NULL;
#if USE_REF
    int lit_len = 0;
    if (raw_light_len > 0) {
        char lit_path[MAX_QPATH];
        COM_StripExtension(lit_path, name, sizeof(lit_path));
        if (Q_strlcat(lit_path, ".lit", sizeof(lit_path)) < sizeof(lit_path)) {
            lit_len = FS_LoadFile(lit_path, (void **)&lit_data);
            if (!lit_data || lit_len < 8 ||
                RL32(lit_data) != Q1_QLIT_IDENT ||
                RL32(lit_data + 4) != 1 ||
                (uint64_t)lit_len != 8ULL + (uint64_t)raw_light_len * 3ULL) {
                if (lit_data) {
                    FS_FreeFile(lit_data);
                    lit_data = NULL;
                }
            } else {
                Com_DPrintf("BSP_LoadQ1: loaded RGB lightmap %s\n", lit_path);
            }
        }
    }
#endif

    // Compute exact hunk requirement
    const uint32_t num_clusters = (num_leafs > 1) ? (num_leafs - 1) : 1;
    const uint32_t vis_row_size = (num_clusters + 7) >> 3;
#if USE_REF
    const size_t rgb_light_bytes = (size_t)raw_light_len * 3;
#endif
    const size_t synth_vis_bytes = sizeof(dvis_t) + (size_t)num_clusters * 8 + (size_t)lump_len[Q1_LUMP_VISIBILITY] + 64;

    size_t memsize = 0;
    memsize += Q_ALIGN((size_t)num_planes * sizeof(cplane_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_texinfo, 1u) * sizeof(mtexinfo_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_nodes * sizeof(mnode_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_leafs * sizeof(mleaf_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_models * sizeof(mmodel_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)num_entchars + 1, Q1_BSP_ALIGN);
    memsize += Q_ALIGN(2 * sizeof(marea_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN(synth_vis_bytes, Q1_BSP_ALIGN);
#if USE_REF
    memsize += Q_ALIGN(rgb_light_bytes + 16, Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_verts, 1u) * sizeof(mvertex_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_edges, 1u) * sizeof(medge_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_surfedges, 1u) * sizeof(msurfedge_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_faces, 1u) * sizeof(mface_t), Q1_BSP_ALIGN);
    memsize += Q_ALIGN((size_t)max(num_marks, 1u) * sizeof(mface_t *), Q1_BSP_ALIGN);
#endif
    memsize += 4096;

    const size_t namelen = strlen(name);
    bsp = Z_Mallocz(sizeof(*bsp) + namelen);
    memcpy(bsp->name, name, namelen + 1);
    bsp->refcount = 1;
    bsp->checksum = Com_BlockChecksum(buf, filelen);

    q1 = Z_Mallocz(sizeof(*q1));
    q1->version = (int)fmt;
    q1->bsp_version_raw = ver;
    q1->sky_miptex_index = -1;
    bsp->q1_data = q1;

    Hunk_Begin(&bsp->hunk, memsize);

    // 1. Entities
    bsp->numentitychars = (int)num_entchars;
    bsp->entitystring = Q1_ALLOC(num_entchars + 1);
    if (num_entchars > 0) {
        memcpy(bsp->entitystring, buf + lump_ofs[Q1_LUMP_ENTITIES], num_entchars);
    }
    bsp->entitystring[num_entchars] = '\0';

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

    // 3. Embedded MIPTEX textures
    Q1_LoadMiptex(q1, buf + lump_ofs[Q1_LUMP_TEXTURES], lump_len[Q1_LUMP_TEXTURES]);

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
        }
    }
    Q1_BuildTexinfoAnimations(bsp, q1);

    // 5. Areas (Q1 has no areaportals; keep 2 trivial open areas so areabits never cull)
    bsp->numareas = 2;
    bsp->areas = Q1_ALLOC(sizeof(marea_t) * 2);

#if USE_REF
    // 6. Lightmaps (expand 1-byte monochrome to 3-byte RGB, or copy external .lit RGB)
    if (raw_light_len > 0) {
        bsp->numlightmapbytes = (int)rgb_light_bytes;
        bsp->lightmap = Q1_ALLOC(rgb_light_bytes);
        if (lit_data) {
            memcpy(bsp->lightmap, lit_data + 8, rgb_light_bytes);
        } else {
            const byte *src = buf + lump_ofs[Q1_LUMP_LIGHTING];
            byte *dst = bsp->lightmap;
            for (uint32_t i = 0; i < raw_light_len; i++) {
                const byte v = src[i];
                dst[0] = v;
                dst[1] = v;
                dst[2] = v;
                dst += 3;
            }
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
                edge = (uint32_t)(-idx);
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
            } else {
                out->lightmap = bsp->lightmap + (size_t)lightofs * 3;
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
            (void)mins;
            (void)maxs;
            (void)firstface;
            (void)numface;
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
    bsp->nummodels = (int)num_models;
    bsp->models = Q1_ALLOC(sizeof(mmodel_t) * num_models);
    q1->num_submodels = (int)num_models;
    q1->submodels = Z_Mallocz(sizeof(q1_submodel_t) * num_models);
    {
        const byte *in = buf + lump_ofs[Q1_LUMP_MODELS];
        for (uint32_t i = 0; i < num_models; i++, in += 64) {
            mmodel_t *m = &bsp->models[i];
            q1_submodel_t *sm = &q1->submodels[i];

            for (int k = 0; k < 3; k++) {
                sm->mins[k] = LongToFloat(RL32(in + k * 4));
                sm->maxs[k] = LongToFloat(RL32(in + 12 + k * 4));
                sm->origin[k] = LongToFloat(RL32(in + 24 + k * 4));
                m->mins[k] = sm->mins[k] - 1.0f;
                m->maxs[k] = sm->maxs[k] + 1.0f;
                m->origin[k] = sm->origin[k];
            }
            for (int h = 0; h < Q1_MAX_MAP_HULLS; h++) {
                sm->headnode[h] = (int32_t)RL32(in + 36 + h * 4);
            }
            sm->visleafs  = (int32_t)RL32(in + 52);
            sm->firstface = (int32_t)RL32(in + 56);
            sm->numfaces  = (int32_t)RL32(in + 60);

            if (sm->headnode[0] < 0) {
                uint32_t lf = (uint32_t)(-(sm->headnode[0] + 1));
                Q1_ENSURE(lf < num_leafs, "Bad model headleaf");
                m->headnode = (mnode_t *)(bsp->leafs + lf);
            } else {
                Q1_ENSURE((uint32_t)sm->headnode[0] < num_nodes, "Bad model headnode");
                m->headnode = bsp->nodes + sm->headnode[0];
            }

            // Build the 4 Quake 1 collision hulls for this submodel
            // Hull 0: point hull (from BSP nodes)
            sm->hulls[0].clipnodes = q1->hull0_nodes;
            sm->hulls[0].planes = bsp->planes;
            sm->hulls[0].firstclipnode = sm->headnode[0];
            sm->hulls[0].lastclipnode = q1->num_hull0_nodes - 1;
            VectorClear(sm->hulls[0].clip_mins);
            VectorClear(sm->hulls[0].clip_maxs);

            // Hull 1: player / normal monster [-16,-16,-24]..[16,16,32]
            sm->hulls[1].clipnodes = q1->clipnodes;
            sm->hulls[1].planes = bsp->planes;
            sm->hulls[1].firstclipnode = sm->headnode[1];
            sm->hulls[1].lastclipnode = q1->num_clipnodes - 1;
            VectorSet(sm->hulls[1].clip_mins, -16, -16, -24);
            VectorSet(sm->hulls[1].clip_maxs, 16, 16, 32);

            // Hull 2: shambler / large monster [-32,-32,-24]..[32,32,64]
            sm->hulls[2].clipnodes = q1->clipnodes;
            sm->hulls[2].planes = bsp->planes;
            sm->hulls[2].firstclipnode = sm->headnode[2];
            sm->hulls[2].lastclipnode = q1->num_clipnodes - 1;
            VectorSet(sm->hulls[2].clip_mins, -32, -32, -24);
            VectorSet(sm->hulls[2].clip_maxs, 32, 32, 64);

            // Hull 3: unused in stock Q1 (some mods use crouched hull)
            sm->hulls[3].clipnodes = q1->clipnodes;
            sm->hulls[3].planes = bsp->planes;
            sm->hulls[3].firstclipnode = sm->headnode[3];
            sm->hulls[3].lastclipnode = q1->num_clipnodes - 1;
            VectorClear(sm->hulls[3].clip_mins);
            VectorClear(sm->hulls[3].clip_maxs);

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

        if (rowsize <= SIZE_MAX / num_clusters) {
            const size_t matrix_size = rowsize * num_clusters;
            byte *pvs_matrix = Z_Mallocz(matrix_size);
            byte *pvs2_matrix = Z_Mallocz(matrix_size);
            const byte *raw_vis = raw_vis_len ? (buf + lump_ofs[Q1_LUMP_VISIBILITY]) : NULL;

            for (uint32_t c = 0; c < num_clusters; c++) {
                byte *row = pvs_matrix + rowsize * c;
                Q1_DecompressPVSRow(raw_vis, raw_vis_len, leaf_visofs[c + 1], row, (int)rowsize);
                // Always ensure a leaf sees itself
                Q_SetBit(row, c);
            }

            // 2-hop PVS2 union for dynamic shadow casters around doorways/corners
            for (uint32_t c = 0; c < num_clusters; c++) {
                const byte *src = pvs_matrix + rowsize * c;
                byte *dst = pvs2_matrix + rowsize * c;
                memcpy(dst, src, rowsize);

                for (size_t byte_idx = 0; byte_idx < rowsize; byte_idx++) {
                    byte bits = src[byte_idx];
                    if (!bits) continue;
                    for (int bit = 0; bit < 8; bit++) {
                        if (!(bits & (1u << bit))) continue;
                        uint32_t other = (uint32_t)(byte_idx * 8 + (size_t)bit);
                        if (other >= num_clusters || other == c) continue;
                        const byte *other_row = pvs_matrix + rowsize * other;
                        for (size_t j = 0; j < rowsize; j++) {
                            dst[j] |= other_row[j];
                        }
                    }
                }
            }

            bsp->pvs_matrix = pvs_matrix;
            bsp->pvs2_matrix = pvs2_matrix;
        }
    }

    Z_Free(leaf_visofs);
    if (lit_data) {
        FS_FreeFile(lit_data);
    }

    Hunk_End(&bsp->hunk);
    *bsp_p = bsp;
    return Q_ERR_SUCCESS;

fail:
    Z_Free(leaf_visofs);
    if (lit_data) {
        FS_FreeFile(lit_data);
    }
    if (bsp) {
        Q1_BSP_FreeData(bsp->q1_data);
        bsp->q1_data = NULL;
        Z_Freep(&bsp->pvs_matrix);
        Z_Freep(&bsp->pvs2_matrix);
        Hunk_Free(&bsp->hunk);
        Z_Free(bsp);
    }
    return ret;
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

    const byte *fg = mt->rgba;                    // 128x128 alpha clouds
    const byte *bg = mt->rgba + (128 * 128 * 4);  // 128x128 solid sky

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

                const int bu = ((int)floorf(su)) & 127;
                const int bv = ((int)floorf(sv)) & 127;
                const int fu = ((int)floorf(su * 1.0f + 24.0f)) & 127;
                const int fv = ((int)floorf(sv * 1.0f + 16.0f)) & 127;

                const byte *bpx = bg + (bv * 128 + bu) * 4;
                const byte *fpx = fg + (fv * 128 + fu) * 4;

                byte *out = dst + (y * face_size + x) * 4;
                if (fpx[3] > 0) {
                    out[0] = fpx[0];
                    out[1] = fpx[1];
                    out[2] = fpx[2];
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
