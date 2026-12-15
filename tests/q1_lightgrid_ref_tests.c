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

#include "q1/q1_bsp.h"
#include "q1/q1_defs.h"
#include "common/bsp.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/zone.h"

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                            \
        }                                                                        \
    } while (0)

cvar_t *developer = NULL;
cvar_t *fs_game = NULL;
char fs_gamedir[MAX_OSPATH] = "";
bool Com_GameIsHexen2(void) { return false; }
bool Com_GameIsHexenWorld(void) { return false; }
bool Com_GameIsHexen2Family(void) { return false; }

void *Z_Malloc(size_t size) { return malloc(size ? size : 1); }
void *Z_Mallocz(size_t size) { return calloc(1, size ? size : 1); }
void *Z_TagMalloc(size_t size, memtag_t tag) { (void)tag; return malloc(size ? size : 1); }
void *Z_TagMallocz(size_t size, memtag_t tag) { (void)tag; return calloc(1, size ? size : 1); }
void *Z_Realloc(void *ptr, size_t size) { return realloc(ptr, size ? size : 1); }
void  Z_Free(void *ptr) { free(ptr); }
void  Z_Freep(void *ptr) { void **p = (void **)ptr; if (p && *p) { free(*p); *p = NULL; } }
char *Z_TagCopyString(const char *in, memtag_t tag)
{
    (void)tag;
    if (!in) return NULL;
    size_t n = strlen(in) + 1;
    char *out = malloc(n);
    if (out) memcpy(out, in, n);
    return out;
}

void Hunk_Begin(memhunk_t *hunk, size_t maxsize)
{
    memset(hunk, 0, sizeof(*hunk));
    hunk->maxsize = maxsize + 64;
    hunk->base = calloc(1, hunk->maxsize);
}

void *Hunk_TryAlloc(memhunk_t *hunk, size_t size, size_t align)
{
    if (!align) align = 16;
    size_t pos = (hunk->cursize + align - 1) & ~(align - 1);
    if (pos + size > hunk->maxsize) return NULL;
    hunk->cursize = pos + size;
    return (byte *)hunk->base + pos;
}

void *Hunk_Alloc(memhunk_t *hunk, size_t size, size_t align)
{
    void *p = Hunk_TryAlloc(hunk, size, align);
    if (!p) {
        fprintf(stderr, "Hunk_Alloc overflow\n");
        exit(2);
    }
    return p;
}

void Hunk_End(memhunk_t *hunk) { (void)hunk; }
void Hunk_Free(memhunk_t *hunk)
{
    if (hunk && hunk->base) {
        free(hunk->base);
        hunk->base = NULL;
    }
}

void Com_LPrintf(print_type_t type, const char *fmt, ...) { (void)type; (void)fmt; }
q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(2);
}

const char *Q_ErrorString(int error) { (void)error; return "err"; }
void Com_SetLastError(const char *msg) { (void)msg; }
int strnatcasecmp(const char *s1, const char *s2) { return Q_stricmp(s1, s2); }
unsigned Com_BlockChecksum(const void *buffer, size_t len)
{
    const byte *p = (const byte *)buffer;
    unsigned h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path; (void)flags; (void)tag;
    if (buffer) *buffer = NULL;
    return Q_ERR(ENOENT);
}
uint64_t FS_GetGeneration(void) { return 1; }
bool FS_HasAnyFileWithExt(uint32_t ext_mask, unsigned flags) { (void)flags; return ext_mask != 0u; }
uint32_t FS_QueryStemExts(const char *stem, unsigned flags) { (void)stem; (void)flags; return UINT32_MAX; }
void FS_RefreshDirtyDirIndices(void) {}
void **FS_ListFiles(const char *path, const char *filter, unsigned flags, int *count_p)
{
    (void)path; (void)filter; (void)flags;
    if (count_p) *count_p = 0;
    return NULL;
}
void FS_FreeList(void **list) { (void)list; }

cvar_t *Cvar_FindVar(const char *var_name) { (void)var_name; return NULL; }
cvar_t *Cvar_Get(const char *var_name, const char *value, int flags)
{
    (void)var_name; (void)value; (void)flags;
    return NULL;
}

static void put_le32(byte *p, uint32_t v)
{
    p[0] = (byte)(v & 0xffu);
    p[1] = (byte)((v >> 8) & 0xffu);
    p[2] = (byte)((v >> 16) & 0xffu);
    p[3] = (byte)((v >> 24) & 0xffu);
}

static void put_f32(byte *p, float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    put_le32(p, u);
}

/* Build a minimal valid BSP2 with a custom BSPX LIGHTGRID_OCTREE payload. */
static size_t build_bsp2_with_lightgrid(byte *out, size_t cap,
                                        const byte *lg_payload, size_t lg_len)
{
    memset(out, 0, cap);
    put_le32(out + 0, Q1_BSP2VERSION_BSP2);
    size_t pos = 4 + Q1_HEADER_LUMPS * 8;

    /* Entities */
    const char *ent_str = "{ \"classname\" \"worldspawn\" }\n";
    size_t ent_len = strlen(ent_str) + 1;
    memcpy(out + pos, ent_str, ent_len);
    put_le32(out + 4 + Q1_LUMP_ENTITIES * 8 + 0, (uint32_t)pos);
    put_le32(out + 4 + Q1_LUMP_ENTITIES * 8 + 4, (uint32_t)ent_len);
    pos = (pos + ent_len + 3u) & ~3u;

    /* Planes (1 plane) */
    size_t plane_ofs = pos;
    put_f32(out + pos + 8, 1.0f);
    put_le32(out + pos + 16, 2);
    pos += 20;
    put_le32(out + 4 + Q1_LUMP_PLANES * 8 + 0, (uint32_t)plane_ofs);
    put_le32(out + 4 + Q1_LUMP_PLANES * 8 + 4, 20);

    /* Vertices (3) */
    size_t vert_ofs = pos;
    pos += 36;
    put_le32(out + 4 + Q1_LUMP_VERTEXES * 8 + 0, (uint32_t)vert_ofs);
    put_le32(out + 4 + Q1_LUMP_VERTEXES * 8 + 4, 36);

    /* Nodes (1 BSP2 node = 44 bytes) */
    size_t node_ofs = pos;
    put_le32(out + pos + 4, (uint32_t)-1);
    put_le32(out + pos + 8, (uint32_t)-2);
    pos += 44;
    put_le32(out + 4 + Q1_LUMP_NODES * 8 + 0, (uint32_t)node_ofs);
    put_le32(out + 4 + Q1_LUMP_NODES * 8 + 4, 44);

    /* Leafs (2 BSP2 leafs = 88 bytes) */
    size_t leaf_ofs = pos;
    put_le32(out + pos + 0, (uint32_t)Q1_CONTENTS_SOLID);
    put_le32(out + pos + 4, (uint32_t)-1);
    pos += 44;
    put_le32(out + pos + 0, (uint32_t)Q1_CONTENTS_EMPTY);
    put_le32(out + pos + 4, (uint32_t)-1);
    pos += 44;
    put_le32(out + 4 + Q1_LUMP_LEAFS * 8 + 0, (uint32_t)leaf_ofs);
    put_le32(out + 4 + Q1_LUMP_LEAFS * 8 + 4, 88);

    /* Models (1 world model = 64 bytes) */
    size_t mod_ofs = pos;
    put_f32(out + pos + 0, -256.0f); put_f32(out + pos + 4, -256.0f); put_f32(out + pos + 8, -256.0f);
    put_f32(out + pos + 12, 256.0f); put_f32(out + pos + 16, 256.0f); put_f32(out + pos + 20, 256.0f);
    pos += 64;
    put_le32(out + 4 + Q1_LUMP_MODELS * 8 + 0, (uint32_t)mod_ofs);
    put_le32(out + 4 + Q1_LUMP_MODELS * 8 + 4, 64);

    pos = (pos + 3u) & ~3u;

    /* BSPX table with 1 lump: LIGHTGRID_OCTREE */
    size_t bspx_hdr = pos;
    put_le32(out + pos + 0, BSPXHEADER);
    put_le32(out + pos + 4, 1);
    pos += 8 + 32;

    size_t lg_ofs = pos;
    if (lg_len > 0) {
        memcpy(out + pos, lg_payload, lg_len);
        pos += lg_len;
    }

    byte *ent0 = out + bspx_hdr + 8;
    memcpy(ent0, "LIGHTGRID_OCTREE", 16);
    put_le32(ent0 + 24, (uint32_t)lg_ofs);
    put_le32(ent0 + 28, (uint32_t)lg_len);

    return pos;
}

static int test_lightgrid_octree_45byte_header_and_cells(void)
{
    /* Build a valid 45-byte header + 0 nodes + 1 leaf (2x2x1 = 4 cells), numstyles = 2:
     *   cell 0: occluded (cnt = 0xff) -> LIGHTGRID_STYLE_OCCLUDED (255)
     *   cell 1: unlit    (cnt = 0)    -> LIGHTGRID_STYLE_UNLIT    (254)
     *   cell 2: 1 style  (cnt = 1)    -> style 0 = (120, 80, 40), slot 1 = 255
     *   cell 3: 2 styles (cnt = 2)    -> style 0 = (10, 20, 30), style 1 = (200, 150, 100)
     */
    byte lg[512];
    memset(lg, 0, sizeof(lg));
    size_t p = 0;

    /* +0: step[3] */
    put_f32(lg + p, 16.0f); p += 4;
    put_f32(lg + p, 16.0f); p += 4;
    put_f32(lg + p, 16.0f); p += 4;
    /* +12: size[3] */
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 1); p += 4;
    /* +24: mins[3] */
    put_f32(lg + p, 0.0f); p += 4;
    put_f32(lg + p, 0.0f); p += 4;
    put_f32(lg + p, 0.0f); p += 4;
    /* +36: numstyles (1 byte!) */
    lg[p++] = 2;
    /* +37: rootnode (uint32: leaf 0 = BIT(31) | 0) */
    put_le32(lg + p, BIT(31) | 0u); p += 4;
    /* +41: numnodes (0) */
    put_le32(lg + p, 0); p += 4;
    CHECK(p == 45u);

    /* numleafs = 1 */
    put_le32(lg + p, 1); p += 4;
    /* leaf 0: mins[3] = (0,0,0), size[3] = (2,2,1) */
    put_le32(lg + p, 0); p += 4;
    put_le32(lg + p, 0); p += 4;
    put_le32(lg + p, 0); p += 4;
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 1); p += 4;

    /* Cell 0: occluded */
    lg[p++] = 0xff;
    /* Cell 1: unlit (0 styles) */
    lg[p++] = 0;
    /* Cell 2: 1 style */
    lg[p++] = 1;
    lg[p++] = 0; lg[p++] = 120; lg[p++] = 80; lg[p++] = 40;
    /* Cell 3: 2 styles */
    lg[p++] = 2;
    lg[p++] = 0; lg[p++] = 10;  lg[p++] = 20;  lg[p++] = 30;
    lg[p++] = 1; lg[p++] = 200; lg[p++] = 150; lg[p++] = 100;

    byte bsp_buf[4096];
    size_t bsp_len = build_bsp2_with_lightgrid(bsp_buf, sizeof(bsp_buf), lg, p);
    bsp_t *bsp = NULL;
    CHECK(BSP_LoadQ1("maps/test_lg_valid.bsp", bsp_buf, bsp_len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    CHECK(bsp->q1_data->has_bspx_lightgrid);
    CHECK(bsp->lightgrid.numstyles == 2);
    CHECK(bsp->lightgrid.numleafs == 1);
    CHECK(bsp->lightgrid.numsamples == 4);
    CHECK(bsp->lightgrid.samples != NULL);

    /* Cell 0 (occluded) -> slot 0 style == LIGHTGRID_STYLE_OCCLUDED (255) */
    CHECK(bsp->lightgrid.samples[0].style == LIGHTGRID_STYLE_OCCLUDED);
    /* Cell 1 (unlit) -> slot 0 style == LIGHTGRID_STYLE_UNLIT (254), rgb=(0,0,0), slot 1 == 255 */
    CHECK(bsp->lightgrid.samples[2].style == LIGHTGRID_STYLE_UNLIT);
    CHECK(bsp->lightgrid.samples[2].rgb[0] == 0 && bsp->lightgrid.samples[2].rgb[1] == 0 &&
          bsp->lightgrid.samples[2].rgb[2] == 0);
    CHECK(bsp->lightgrid.samples[3].style == LIGHTGRID_STYLE_OCCLUDED);
    /* Cell 2 (1 lit style) */
    CHECK(bsp->lightgrid.samples[4].style == 0 && bsp->lightgrid.samples[4].rgb[0] == 120 &&
          bsp->lightgrid.samples[4].rgb[1] == 80 && bsp->lightgrid.samples[4].rgb[2] == 40);
    CHECK(bsp->lightgrid.samples[5].style == LIGHTGRID_STYLE_OCCLUDED);
    /* Cell 3 (2 lit styles) */
    CHECK(bsp->lightgrid.samples[6].style == 0 && bsp->lightgrid.samples[6].rgb[0] == 10);
    CHECK(bsp->lightgrid.samples[7].style == 1 && bsp->lightgrid.samples[7].rgb[0] == 200);

    Q1_BSP_FreeData(bsp->q1_data);
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);
    return 0;
}

static int test_lightgrid_octree_malformed_and_cyclic_rejection(void)
{
    /* 1. Cyclic octree (node 0 child[0] points back to node 0) must be rejected cleanly */
    byte lg[256];
    memset(lg, 0, sizeof(lg));
    size_t p = 0;
    put_f32(lg + p, 16.0f); p += 4;
    put_f32(lg + p, 16.0f); p += 4;
    put_f32(lg + p, 16.0f); p += 4;
    put_le32(lg + p, 4); p += 4;
    put_le32(lg + p, 4); p += 4;
    put_le32(lg + p, 4); p += 4;
    put_f32(lg + p, 0.0f); p += 4;
    put_f32(lg + p, 0.0f); p += 4;
    put_f32(lg + p, 0.0f); p += 4;
    lg[p++] = 1;            /* numstyles */
    put_le32(lg + p, 0u); p += 4; /* rootnode = node 0 */
    put_le32(lg + p, 1u); p += 4; /* numnodes = 1 */
    /* Node 0: mid=(2,2,2), child[0]=0 (SELF CYCLE!), others occluded */
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 2); p += 4;
    put_le32(lg + p, 0u); p += 4;
    for (int c = 1; c < 8; c++) {
        put_le32(lg + p, BIT(30)); p += 4;
    }
    put_le32(lg + p, 0u); p += 4; /* numleafs = 0 */

    byte bsp_buf[4096];
    size_t bsp_len = build_bsp2_with_lightgrid(bsp_buf, sizeof(bsp_buf), lg, p);
    bsp_t *bsp = NULL;
    CHECK(BSP_LoadQ1("maps/test_lg_cycle.bsp", bsp_buf, bsp_len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    /* Cyclic lightgrid MUST be cleanly rejected without setting has_bspx_lightgrid */
    CHECK(!bsp->q1_data->has_bspx_lightgrid);
    CHECK(bsp->lightgrid.samples == NULL && bsp->lightgrid.numleafs == 0);
    Q1_BSP_FreeData(bsp->q1_data);
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);

    /* 2. Truncated < 45 byte lump must be cleanly rejected */
    bsp_len = build_bsp2_with_lightgrid(bsp_buf, sizeof(bsp_buf), lg, 40);
    bsp = NULL;
    CHECK(BSP_LoadQ1("maps/test_lg_short.bsp", bsp_buf, bsp_len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    CHECK(!bsp->q1_data->has_bspx_lightgrid);
    CHECK(bsp->lightgrid.samples == NULL);
    Q1_BSP_FreeData(bsp->q1_data);
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);

    return 0;
}

static int test_lmshift_double_precision_boundary(void)
{
    /* Construct a minimal valid BSP2 with 1 face + BSPX LMSHIFT (shift=4 -> step=16)
     * using exact powers of two where 32-bit float intermediate rounding loses -2^-14
     * against 2048.0 (giving lm_width=1), while IEEE 64-bit double preserves -2^-14
     * and computes bmin0=-1, bmax0=0 -> lm_width=2 (matching OpenGL & Vulkan). */
    byte bsp_buf[4096];
    memset(bsp_buf, 0, sizeof(bsp_buf));
    put_le32(bsp_buf + 0, Q1_BSP2VERSION_BSP2);
    size_t pos = 4 + Q1_HEADER_LUMPS * 8;

    const char *ent_str = "{ \"classname\" \"worldspawn\" }\n";
    size_t ent_len = strlen(ent_str) + 1;
    memcpy(bsp_buf + pos, ent_str, ent_len);
    put_le32(bsp_buf + 4 + Q1_LUMP_ENTITIES * 8 + 0, (uint32_t)pos);
    put_le32(bsp_buf + 4 + Q1_LUMP_ENTITIES * 8 + 4, (uint32_t)ent_len);
    pos = (pos + ent_len + 3u) & ~3u;

    /* Planes (1) */
    size_t plane_ofs = pos;
    put_f32(bsp_buf + pos + 0, 1.0f);
    put_le32(bsp_buf + pos + 16, 0);
    pos += 20;
    put_le32(bsp_buf + 4 + Q1_LUMP_PLANES * 8 + 0, (uint32_t)plane_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_PLANES * 8 + 4, 20);

    /* Vertices (3): v0=(2048,-1,0), v1=(2048,0,16), v2=(2048,0,0) */
    size_t vert_ofs = pos;
    put_f32(bsp_buf + pos + 0, 2048.0f); put_f32(bsp_buf + pos + 4, -1.0f); put_f32(bsp_buf + pos + 8, 0.0f); pos += 12;
    put_f32(bsp_buf + pos + 0, 2048.0f); put_f32(bsp_buf + pos + 4, 0.0f);  put_f32(bsp_buf + pos + 8, 16.0f); pos += 12;
    put_f32(bsp_buf + pos + 0, 2048.0f); put_f32(bsp_buf + pos + 4, 0.0f);  put_f32(bsp_buf + pos + 8, 0.0f); pos += 12;
    put_le32(bsp_buf + 4 + Q1_LUMP_VERTEXES * 8 + 0, (uint32_t)vert_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_VERTEXES * 8 + 4, 36);

    /* Nodes (1 BSP2 node = 44 bytes) */
    size_t node_ofs = pos;
    put_le32(bsp_buf + pos + 4, (uint32_t)-1);
    put_le32(bsp_buf + pos + 8, (uint32_t)-2);
    pos += 44;
    put_le32(bsp_buf + 4 + Q1_LUMP_NODES * 8 + 0, (uint32_t)node_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_NODES * 8 + 4, 44);

    /* Texinfo (1 = 40 bytes): axis[0]=(1, 2^-14, 0), offset[0]=-2048; axis[1]=(0,0,1), offset[1]=0 */
    size_t ti_ofs = pos;
    put_f32(bsp_buf + pos + 0, 1.0f);
    put_f32(bsp_buf + pos + 4, 0.00006103515625f);
    put_f32(bsp_buf + pos + 8, 0.0f);
    put_f32(bsp_buf + pos + 12, -2048.0f);
    put_f32(bsp_buf + pos + 16, 0.0f);
    put_f32(bsp_buf + pos + 20, 0.0f);
    put_f32(bsp_buf + pos + 24, 1.0f);
    put_f32(bsp_buf + pos + 28, 0.0f);
    pos += 40;
    put_le32(bsp_buf + 4 + Q1_LUMP_TEXINFO * 8 + 0, (uint32_t)ti_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_TEXINFO * 8 + 4, 40);

    /* Edges (4 BSP2 edges = 32 bytes: edge 0 unused, edges 1..3 form triangle 0->1->2->0) */
    size_t edge_ofs = pos;
    pos += 8; /* edge 0 */
    put_le32(bsp_buf + pos + 0, 0); put_le32(bsp_buf + pos + 4, 1); pos += 8;
    put_le32(bsp_buf + pos + 0, 1); put_le32(bsp_buf + pos + 4, 2); pos += 8;
    put_le32(bsp_buf + pos + 0, 2); put_le32(bsp_buf + pos + 4, 0); pos += 8;
    put_le32(bsp_buf + 4 + Q1_LUMP_EDGES * 8 + 0, (uint32_t)edge_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_EDGES * 8 + 4, 32);

    /* Surfedges (3 int32 = 12 bytes) */
    size_t se_ofs = pos;
    put_le32(bsp_buf + pos + 0, 1);
    put_le32(bsp_buf + pos + 4, 2);
    put_le32(bsp_buf + pos + 8, 3);
    pos += 12;
    put_le32(bsp_buf + 4 + Q1_LUMP_SURFEDGES * 8 + 0, (uint32_t)se_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_SURFEDGES * 8 + 4, 12);

    /* Faces (1 BSP2 face = 28 bytes) */
    size_t face_ofs = pos;
    put_le32(bsp_buf + pos + 0, 0);   /* planenum */
    put_le32(bsp_buf + pos + 4, 0);   /* side */
    put_le32(bsp_buf + pos + 8, 0);   /* firstedge */
    put_le32(bsp_buf + pos + 12, 3);  /* numedges */
    put_le32(bsp_buf + pos + 16, 0);  /* texinfo */
    bsp_buf[pos + 20] = 0; bsp_buf[pos + 21] = 255; bsp_buf[pos + 22] = 255; bsp_buf[pos + 23] = 255;
    put_le32(bsp_buf + pos + 24, (uint32_t)-1); /* lightofs */
    pos += 28;
    put_le32(bsp_buf + 4 + Q1_LUMP_FACES * 8 + 0, (uint32_t)face_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_FACES * 8 + 4, 28);

    /* Leafs (2 BSP2 leafs = 88 bytes) */
    size_t leaf_ofs = pos;
    put_le32(bsp_buf + pos + 0, (uint32_t)Q1_CONTENTS_SOLID);
    put_le32(bsp_buf + pos + 4, (uint32_t)-1);
    pos += 44;
    put_le32(bsp_buf + pos + 0, (uint32_t)Q1_CONTENTS_EMPTY);
    put_le32(bsp_buf + pos + 4, (uint32_t)-1);
    pos += 44;
    put_le32(bsp_buf + 4 + Q1_LUMP_LEAFS * 8 + 0, (uint32_t)leaf_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_LEAFS * 8 + 4, 88);

    /* Models (1 world model = 64 bytes) */
    size_t mod_ofs = pos;
    put_f32(bsp_buf + pos + 0, -4096.0f); put_f32(bsp_buf + pos + 4, -4096.0f); put_f32(bsp_buf + pos + 8, -4096.0f);
    put_f32(bsp_buf + pos + 12, 4096.0f); put_f32(bsp_buf + pos + 16, 4096.0f); put_f32(bsp_buf + pos + 20, 4096.0f);
    put_le32(bsp_buf + pos + 56, 0); /* firstface */
    put_le32(bsp_buf + pos + 60, 1); /* numfaces */
    pos += 64;
    put_le32(bsp_buf + 4 + Q1_LUMP_MODELS * 8 + 0, (uint32_t)mod_ofs);
    put_le32(bsp_buf + 4 + Q1_LUMP_MODELS * 8 + 4, 64);

    pos = (pos + 3u) & ~3u;

    /* BSPX table with 1 lump: LMSHIFT (1 byte = 4) */
    size_t bspx_hdr = pos;
    put_le32(bsp_buf + pos + 0, BSPXHEADER);
    put_le32(bsp_buf + pos + 4, 1);
    pos += 8 + 32;
    size_t lmshift_ofs = pos;
    bsp_buf[pos++] = 4;

    byte *ent0 = bsp_buf + bspx_hdr + 8;
    memcpy(ent0, "LMSHIFT", 7);
    put_le32(ent0 + 24, (uint32_t)lmshift_ofs);
    put_le32(ent0 + 28, 1);

    bsp_t *bsp = NULL;
    CHECK(BSP_LoadQ1("maps/test_lmshift_fp64.bsp", bsp_buf, pos, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    CHECK(bsp->q1_data->has_bspx_lmshift);
    CHECK(bsp->numfaces == 1);
    /* Double precision yields bmin0=-1, bmax0=0 -> lm_width=2 (32-bit float would have yielded 1). */
    CHECK(bsp->faces[0].lm_width == 2);
    CHECK(bsp->faces[0].lm_height == 2);

    Q1_BSP_FreeData(bsp->q1_data);
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);
    return 0;
}

int main(void)
{
    if (test_lightgrid_octree_45byte_header_and_cells() != 0) return 1;
    if (test_lightgrid_octree_malformed_and_cyclic_rejection() != 0) return 1;
    if (test_lmshift_double_precision_boundary() != 0) return 1;
    printf("q1_lightgrid_ref_tests: PASS (45-byte LIGHTGRID_OCTREE header, occluded/unlit/lit cells, cycle/truncation rejection, and FP64 LMSHIFT verified)\n");
    return 0;
}
