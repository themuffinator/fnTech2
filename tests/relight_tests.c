/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "shared/shared.h"
#include "common/bsp.h"
#include "common/common.h"
#include "common/error.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/mdfour.h"
#include "common/relight.h"
#include "common/zone.h"
#include "format/bsp.h"
#include "q1/q1_bsp.h"
#include "q1/q1_defs.h"

#if USE_ZLIB
#include <zlib.h>
#endif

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

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

/* =========================================================================
 * Minimal engine stubs + in-memory VFS for standalone testing
 * ========================================================================= */

typedef struct {
    const char *path;
    const byte *data;
    size_t      len;
} mem_vfs_entry_t;

static mem_vfs_entry_t vfs_entries[16];
static int vfs_count = 0;
static uint64_t vfs_gen = 1;

static void vfs_reset(void)
{
    vfs_count = 0;
    vfs_gen++;
}

static void vfs_add(const char *path, const byte *data, size_t len)
{
    if (vfs_count < (int)q_countof(vfs_entries)) {
        vfs_entries[vfs_count].path = path;
        vfs_entries[vfs_count].data = data;
        vfs_entries[vfs_count].len  = len;
        vfs_count++;
        vfs_gen++;
    }
}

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

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)flags; (void)tag;
    if (!path || !buffer) return Q_ERR(ENOENT);
    *buffer = NULL;
    for (int i = 0; i < vfs_count; i++) {
        if (Q_stricmp(vfs_entries[i].path, path) == 0) {
            byte *copy = malloc(vfs_entries[i].len ? vfs_entries[i].len : 1);
            if (!copy) return Q_ERR(ENOMEM);
            if (vfs_entries[i].len > 0) {
                memcpy(copy, vfs_entries[i].data, vfs_entries[i].len);
            }
            *buffer = copy;
            return (int)vfs_entries[i].len;
        }
    }
    return Q_ERR(ENOENT);
}

uint64_t FS_GetGeneration(void)
{
    return vfs_gen;
}
bool FS_HasAnyFileWithExt(uint32_t ext_mask, unsigned flags) { (void)flags; return ext_mask != 0u; }
uint32_t FS_QueryStemExts(const char *stem, unsigned flags) { (void)stem; (void)flags; return UINT32_MAX; }
void FS_RefreshDirtyDirIndices(void) {}

void **FS_ListFiles(const char *path, const char *filter, unsigned flags, int *count_p)
{
    (void)path;
    (void)flags;
    void **list = calloc((size_t)(vfs_count + 1), sizeof(void *));
    int n = 0;
    if (list) {
        size_t flen = filter ? strlen(filter) : 0;
        for (int i = 0; i < vfs_count; i++) {
            const char *p = vfs_entries[i].path;
            if (!p) continue;
            if (flen > 0) {
                size_t plen = strlen(p);
                if (plen < flen || Q_stricmp(p + plen - flen, filter) != 0)
                    continue;
            }
            list[n++] = Z_TagCopyString(p, TAG_GENERAL);
        }
        list[n] = NULL;
    }
    if (count_p) *count_p = n;
    if (n == 0) {
        free(list);
        return NULL;
    }
    return list;
}

void FS_FreeList(void **list)
{
    if (!list) return;
    for (int i = 0; list[i]; i++) free(list[i]);
    free(list);
}

/* =========================================================================
 * Dynamic byte buffer builder for synthetic BSPs & RLIT files
 * ========================================================================= */

typedef struct {
    byte  *data;
    size_t len;
    size_t cap;
} buf_t;

static void buf_free(buf_t *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static void buf_reserve(buf_t *b, size_t need)
{
    if (b->len + need <= b->cap) return;
    size_t nc = b->cap ? b->cap * 2 : 512;
    while (nc < b->len + need) nc *= 2;
    b->data = realloc(b->data, nc);
    b->cap = nc;
}

static void buf_append(buf_t *b, const void *src, size_t n)
{
    buf_reserve(b, n);
    if (n > 0) memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void buf_pad(buf_t *b, size_t align)
{
    size_t rem = b->len % align;
    if (rem) {
        size_t pad = align - rem;
        buf_reserve(b, pad);
        memset(b->data + b->len, 0, pad);
        b->len += pad;
    }
}

static void buf_u8(buf_t *b, uint8_t v) { buf_append(b, &v, 1); }
static void buf_u16(buf_t *b, uint16_t v) { byte t[2]; WL16(t, v); buf_append(b, t, 2); }
static void buf_u32(buf_t *b, uint32_t v) { byte t[4]; WL32(t, v); buf_append(b, t, 4); }
static void buf_i32(buf_t *b, int32_t v) { buf_u32(b, (uint32_t)v); }
static q_unused void buf_u64(buf_t *b, uint64_t v) { buf_u32(b, (uint32_t)(v & 0xFFFFFFFFu)); buf_u32(b, (uint32_t)(v >> 32)); }
static uint32_t f32_bits(float v) { uint32_t u; memcpy(&u, &v, 4); return u; }
static void buf_f32(buf_t *b, float v) { buf_u32(b, f32_bits(v)); }

/* =========================================================================
 * Synthetic BSP builder supporting ALL 9 slopmap2 BSP families
 * ========================================================================= */

static void build_synthetic_bsp(buf_t *out, rlit_bsp_family_t fam,
                                const char *ent_str, int plane_type_override,
                                float vert0_x_offset)
{
    memset(out, 0, sizeof(*out));
    bool is_q2 = (fam == RLIT_BSP_Q2_IBSP38 || fam == RLIT_BSP_Q2_QBISM38);
    bool is_wide = (fam == RLIT_BSP_Q1_BSP2 || fam == RLIT_BSP_Q1_BSP2RMQ ||
                    fam == RLIT_BSP_H2_BSP2 || fam == RLIT_BSP_H2_BSP2RMQ ||
                    fam == RLIT_BSP_Q2_QBISM38);
    bool is_h2 = (fam == RLIT_BSP_H2_BSP29 || fam == RLIT_BSP_H2_BSP2 || fam == RLIT_BSP_H2_BSP2RMQ);

    uint32_t ident = 0;
    int32_t version = 0;
    switch (fam) {
    case RLIT_BSP_Q1_BSP29:   case RLIT_BSP_H2_BSP29:   ident = 29u; break;
    case RLIT_BSP_Q1_BSP2:    case RLIT_BSP_H2_BSP2:    ident = MakeLittleLong('B','S','P','2'); break;
    case RLIT_BSP_Q1_BSP2RMQ: case RLIT_BSP_H2_BSP2RMQ: ident = MakeLittleLong('2','P','S','B'); break;
    case RLIT_BSP_HL_BSP30:   ident = 30u; break;
    case RLIT_BSP_Q2_IBSP38:  ident = IDBSPHEADER; version = BSPVERSION; break;
    case RLIT_BSP_Q2_QBISM38: ident = MakeLittleLong('Q', 'B', 'S', 'P'); version = BSPVERSION; break;
    default: break;
    }

    int nlumps = is_q2 ? 19 : 15;
    size_t hdr_bytes = (is_q2 ? 8u : 4u) + (size_t)nlumps * 8u;
    buf_reserve(out, hdr_bytes + 512);
    out->len = hdr_bytes;
    memset(out->data, 0, hdr_bytes);
    WL32(out->data + 0, ident);
    if (is_q2) WL32(out->data + 4, (uint32_t)version);

    size_t lump_tbl = is_q2 ? 8u : 4u;
    int l_ent = 0;
    int l_planes = 1;
    int l_verts = is_q2 ? 2 : 3;
    int l_faces = is_q2 ? 6 : 7;
    int l_edges = is_q2 ? 11 : 12;
    int l_surfedges = is_q2 ? 12 : 13;
    int l_models = is_q2 ? 13 : 14;

    /* Entities */
    const char *es = ent_str ? ent_str : "{\"classname\" \"worldspawn\"}\n";
    uint32_t ofs = (uint32_t)out->len;
    buf_append(out, es, strlen(es) + 1);
    WL32(out->data + lump_tbl + l_ent * 8, ofs);
    WL32(out->data + lump_tbl + l_ent * 8 + 4, (uint32_t)(strlen(es) + 1));
    buf_pad(out, 4);

    /* 1 Plane: normal (0,0,1), dist 0, type = plane_type_override */
    ofs = (uint32_t)out->len;
    buf_f32(out, 0.0f); buf_f32(out, 0.0f); buf_f32(out, 1.0f);
    buf_f32(out, 0.0f);
    buf_i32(out, plane_type_override);
    WL32(out->data + lump_tbl + l_planes * 8, ofs);
    WL32(out->data + lump_tbl + l_planes * 8 + 4, 20u);

    /* 4 Vertices: 64x64 quad on Z=0 */
    ofs = (uint32_t)out->len;
    const float vtx[4][3] = {
        { vert0_x_offset, 0.0f, 0.0f },
        { 64.0f, 0.0f, 0.0f },
        { 64.0f, 64.0f, 0.0f },
        { 0.0f, 64.0f, 0.0f },
    };
    for (int i = 0; i < 4; i++) {
        buf_f32(out, vtx[i][0]); buf_f32(out, vtx[i][1]); buf_f32(out, vtx[i][2]);
    }
    WL32(out->data + lump_tbl + l_verts * 8, ofs);
    WL32(out->data + lump_tbl + l_verts * 8 + 4, 4u * 12u);

    /* 5 Edges (edge 0 unused, edges 1..4) */
    ofs = (uint32_t)out->len;
    const uint32_t edg[5][2] = { {0,0}, {0,1}, {1,2}, {2,3}, {3,0} };
    for (int i = 0; i < 5; i++) {
        if (is_wide) { buf_u32(out, edg[i][0]); buf_u32(out, edg[i][1]); }
        else         { buf_u16(out, (uint16_t)edg[i][0]); buf_u16(out, (uint16_t)edg[i][1]); }
    }
    WL32(out->data + lump_tbl + l_edges * 8, ofs);
    WL32(out->data + lump_tbl + l_edges * 8 + 4, (uint32_t)(5u * (is_wide ? 8u : 4u)));

    /* 4 Surfedges */
    ofs = (uint32_t)out->len;
    for (int32_t i = 1; i <= 4; i++) buf_i32(out, i);
    WL32(out->data + lump_tbl + l_surfedges * 8, ofs);
    WL32(out->data + lump_tbl + l_surfedges * 8 + 4, 16u);

    /* 1 Face */
    ofs = (uint32_t)out->len;
    if (is_wide) {
        buf_u32(out, 0u);  /* planenum */
        buf_i32(out, 0);   /* side */
        buf_i32(out, 0);   /* firstedge */
        buf_i32(out, 4);   /* numedges */
        buf_i32(out, 0);   /* texinfo */
    } else {
        buf_u16(out, 0u);
        buf_u16(out, 0u);
        buf_i32(out, 0);
        buf_u16(out, 4u);
        buf_u16(out, 0u);
    }
    buf_u8(out, 0); buf_u8(out, 255); buf_u8(out, 255); buf_u8(out, 255); /* styles */
    buf_i32(out, 0); /* lightofs */
    WL32(out->data + lump_tbl + l_faces * 8, ofs);
    WL32(out->data + lump_tbl + l_faces * 8 + 4, is_wide ? 28u : 20u);

    /* 1 Model */
    ofs = (uint32_t)out->len;
    buf_f32(out, 0.0f); buf_f32(out, 0.0f); buf_f32(out, 0.0f);     /* mins */
    buf_f32(out, 64.0f); buf_f32(out, 64.0f); buf_f32(out, 64.0f);  /* maxs */
    buf_f32(out, 0.0f); buf_f32(out, 0.0f); buf_f32(out, 0.0f);     /* origin */
    if (is_q2) {
        buf_i32(out, 0); /* headnode */
        buf_i32(out, 0); /* firstface */
        buf_i32(out, 1); /* numfaces */
    } else if (is_h2) {
        for (int h = 0; h < 8; h++) buf_i32(out, 0); /* 8 headnodes */
        buf_i32(out, 1); /* visleafs */
        buf_i32(out, 0); /* firstface */
        buf_i32(out, 1); /* numfaces */
    } else {
        for (int h = 0; h < 4; h++) buf_i32(out, 0); /* 4 headnodes */
        buf_i32(out, 1); /* visleafs */
        buf_i32(out, 0); /* firstface */
        buf_i32(out, 1); /* numfaces */
    }
    WL32(out->data + lump_tbl + l_models * 8, ofs);
    WL32(out->data + lump_tbl + l_models * 8 + 4, (uint32_t)(out->len - ofs));
}

/* =========================================================================
 * Synthetic RLIT v1.0+ container builder for exhaustive testing
 * ========================================================================= */

typedef struct {
    const char *name;
    const byte *payload;
    size_t      payload_len;
    uint32_t    flags;
    uint16_t    lump_version;
    uint16_t    min_lump_version;
    bool        compress_zlib;
} rlit_build_lump_t;

typedef struct {
    uint16_t version_major;
    uint16_t version_minor;
    uint16_t min_reader_major;
    uint16_t min_reader_minor;
    uint32_t header_size;
    uint32_t lump_entry_size;
    uint64_t flags;
    uint64_t required_features;
    const char *creator;
} rlit_build_opts_t;

static bool build_rlit_file(buf_t *out, const rlit_bsp_info_t *info,
                            const rlit_build_lump_t *lumps, uint32_t num_lumps,
                            const rlit_build_opts_t *opts_in)
{
    memset(out, 0, sizeof(*out));
    rlit_build_opts_t opts = {
        .version_major    = 1,
        .version_minor    = 0,
        .min_reader_major = 1,
        .min_reader_minor = 0,
        .header_size      = RLIT_HEADER_MIN_SIZE,
        .lump_entry_size  = RLIT_LUMP_ENTRY_MIN_SIZE,
        .flags            = 0,
        .required_features = 0,
        .creator          = "slopmap2",
    };
    if (opts_in) opts = *opts_in;

    uint64_t lump_table_ofs = opts.header_size;
    uint64_t payload_ofs = lump_table_ofs + (uint64_t)num_lumps * opts.lump_entry_size;
    payload_ofs = (payload_ofs + 7ull) & ~7ull;

    byte **stored_bufs = calloc(num_lumps ? num_lumps : 1, sizeof(byte *));
    size_t *stored_lens = calloc(num_lumps ? num_lumps : 1, sizeof(size_t));
    uint32_t *final_flags = calloc(num_lumps ? num_lumps : 1, sizeof(uint32_t));
    uint64_t *lump_offsets = calloc(num_lumps ? num_lumps : 1, sizeof(uint64_t));

    uint64_t cur_ofs = payload_ofs;
    for (uint32_t i = 0; i < num_lumps; i++) {
        final_flags[i] = lumps[i].flags;
        if (lumps[i].compress_zlib) {
#if USE_ZLIB
            uLongf dst_len = compressBound((uLong)lumps[i].payload_len);
            stored_bufs[i] = malloc(dst_len ? dst_len : 16);
            int zr = compress2(stored_bufs[i], &dst_len, lumps[i].payload,
                               (uLong)lumps[i].payload_len, Z_DEFAULT_COMPRESSION);
            if (zr != Z_OK) {
                free(stored_bufs); free(stored_lens); free(final_flags); free(lump_offsets);
                return false;
            }
            stored_lens[i] = (size_t)dst_len;
            final_flags[i] = (final_flags[i] & ~RLIT_LUMP_CODEC_MASK) | RLIT_CODEC_ZLIB;
            opts.required_features |= RLIT_REQ_ZLIB_COMPRESSION;
            opts.flags |= RLIT_FLAG_HAS_COMPRESSED_LUMPS;
#else
            return false;
#endif
        } else {
            stored_lens[i] = lumps[i].payload_len;
            if (stored_lens[i] > 0) {
                stored_bufs[i] = malloc(stored_lens[i]);
                memcpy(stored_bufs[i], lumps[i].payload, stored_lens[i]);
            }
        }
        cur_ofs = (cur_ofs + 7ull) & ~7ull;
        lump_offsets[i] = stored_lens[i] > 0 ? cur_ofs : 0ull;
        cur_ofs += stored_lens[i];
    }

    uint64_t total_size = cur_ofs;
    buf_reserve(out, (size_t)total_size);
    out->len = (size_t)total_size;
    memset(out->data, 0, out->len);

    /* Write header */
    byte *h = out->data;
    WL32(h + 0, RLIT_MAGIC_U32);
    WL16(h + 4, opts.version_major);
    WL16(h + 6, opts.version_minor);
    WL16(h + 8, opts.min_reader_major);
    WL16(h + 10, opts.min_reader_minor);
    WL32(h + 12, opts.header_size);
    WL32(h + 16, opts.lump_entry_size);
    WL32(h + 20, num_lumps);
    WL32(h + 24, (uint32_t)(lump_table_ofs & 0xFFFFFFFFu));
    WL32(h + 28, (uint32_t)(lump_table_ofs >> 32));
    WL32(h + 32, (uint32_t)(total_size & 0xFFFFFFFFu));
    WL32(h + 36, (uint32_t)(total_size >> 32));
    WL32(h + 40, (uint32_t)(opts.flags & 0xFFFFFFFFu));
    WL32(h + 44, (uint32_t)(opts.flags >> 32));
    WL32(h + 48, (uint32_t)(opts.required_features & 0xFFFFFFFFu));
    WL32(h + 52, (uint32_t)(opts.required_features >> 32));
    WL32(h + 56, info->ident);
    WL32(h + 60, (uint32_t)info->version);
    WL32(h + 64, (uint32_t)info->family);
    WL32(h + 68, info->md4_checksum);
    WL32(h + 72, (uint32_t)(info->file_size & 0xFFFFFFFFu));
    WL32(h + 76, (uint32_t)(info->file_size >> 32));
    WL32(h + 80, info->face_count);
    WL32(h + 84, info->vertex_count);
    WL32(h + 88, info->model_count);
    WL32(h + 92, 0u);
    memcpy(h + 96, info->bsp_sha256, 32);
    memcpy(h + 128, info->geom_sha256, 32);
    if (opts.creator) {
        size_t clen = min(strlen(opts.creator), (size_t)RLIT_CREATOR_SIZE);
        memcpy(h + 160, opts.creator, clen);
    }
    /* Compute header CRC-32 with [92..96) zeroed */
    uint32_t hcrc = RLIT_Crc32(h, opts.header_size);
    WL32(h + 92, hcrc);

    /* Write directory & payloads */
    for (uint32_t i = 0; i < num_lumps; i++) {
        byte *ep = out->data + lump_table_ofs + (size_t)i * opts.lump_entry_size;
        Q_strlcpy((char *)ep, lumps[i].name, RLIT_LUMP_NAME_SIZE);
        WL32(ep + 32, (uint32_t)(lump_offsets[i] & 0xFFFFFFFFu));
        WL32(ep + 36, (uint32_t)(lump_offsets[i] >> 32));
        uint64_t sl64 = (uint64_t)stored_lens[i];
        uint64_t ul64 = (uint64_t)lumps[i].payload_len;
        WL32(ep + 40, (uint32_t)(sl64 & 0xFFFFFFFFu));
        WL32(ep + 44, (uint32_t)(sl64 >> 32));
        WL32(ep + 48, (uint32_t)(ul64 & 0xFFFFFFFFu));
        WL32(ep + 52, (uint32_t)(ul64 >> 32));
        WL32(ep + 56, final_flags[i]);
        uint32_t pcrc = RLIT_Crc32(lumps[i].payload ? lumps[i].payload : (const byte *)"",
                                   lumps[i].payload_len);
        WL32(ep + 60, pcrc);
        WL16(ep + 64, lumps[i].lump_version ? lumps[i].lump_version : 1u);
        WL16(ep + 66, lumps[i].min_lump_version ? lumps[i].min_lump_version : 1u);
        if (stored_lens[i] > 0) {
            memcpy(out->data + lump_offsets[i], stored_bufs[i], stored_lens[i]);
        }
        free(stored_bufs[i]);
    }

    free(stored_bufs);
    free(stored_lens);
    free(final_flags);
    free(lump_offsets);
    return true;
}

/* Helper: build a 1-leaf 2x2x2 octree lightgrid subgrid */
static void append_lg_subgrid(buf_t *b, float step, float minx, float miny, float minz,
                              bool is_hdr, bool is_dir,
                              const float cube_rgb[6][3], bool occlude_corner0)
{
    /* header (41 bytes) */
    buf_f32(b, step); buf_f32(b, step); buf_f32(b, step);
    buf_i32(b, 2); buf_i32(b, 2); buf_i32(b, 2);
    buf_f32(b, minx); buf_f32(b, miny); buf_f32(b, minz);
    buf_u8(b, 1);                        /* numstyles */
    buf_u32(b, (1u << 31) | 0u);         /* rootnode = leaf 0 */

    buf_u32(b, 0u); /* numnodes = 0 */
    buf_u32(b, 1u); /* numleafs = 1 */

    /* Leaf 0: mins (0,0,0), size (2,2,2) => 8 cells */
    buf_i32(b, 0); buf_i32(b, 0); buf_i32(b, 0);
    buf_i32(b, 2); buf_i32(b, 2); buf_i32(b, 2);

    for (int c = 0; c < 8; c++) {
        if (occlude_corner0 && c == 0) {
            buf_u8(b, 0xFFu); /* occluded */
            continue;
        }
        buf_u8(b, 1u); /* 1 style */
        buf_u8(b, 0u); /* style 0 */
        int nsides = is_dir ? 6 : 1;
        for (int s = 0; s < nsides; s++) {
            const float *rgb = cube_rgb[s];
            if (is_hdr) {
                float scaled[3] = { rgb[0] / RLIT_HDR_ONE, rgb[1] / RLIT_HDR_ONE, rgb[2] / RLIT_HDR_ONE };
                buf_u32(b, RLIT_PackRGB9E5(scaled));
            } else {
                buf_u8(b, (uint8_t)Q_clip((int)(rgb[0] + 0.5f), 0, 255));
                buf_u8(b, (uint8_t)Q_clip((int)(rgb[1] + 0.5f), 0, 255));
                buf_u8(b, (uint8_t)Q_clip((int)(rgb[2] + 0.5f), 0, 255));
            }
        }
    }
}

/* =========================================================================
 * Test 1: Known cryptographic & E5BGR9 vectors
 * ========================================================================= */

static int test_crypto_and_hdr(void)
{
    CHECK(RLIT_Crc32("123456789", 9) == 0xCBF43926u);
    CHECK(RLIT_Crc32("", 0) == 0x00000000u);

    uint8_t digest[32];
    char hex[65];

    RLIT_Sha256("abc", 3, digest);
    RLIT_HexFormat(digest, 32, hex, sizeof(hex));
    CHECK(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    RLIT_Sha256("", 0, digest);
    RLIT_HexFormat(digest, 32, hex, sizeof(hex));
    CHECK(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

    /* E5BGR9 roundtrip & HDR scaling */
    const float hdr_in[3] = { 2.0f, 1.0f, 0.5f }; /* slopmap2 color = (256, 128, 64) */
    uint32_t pk = RLIT_PackRGB9E5(hdr_in);
    float unpacked[3];
    RLIT_UnpackRGB9E5(pk, unpacked);
    CHECK_NEAR(unpacked[0], 2.0f, 0.02f);
    CHECK_NEAR(unpacked[1], 1.0f, 0.02f);
    CHECK_NEAR(unpacked[2], 0.5f, 0.02f);

    uint32_t scaled_pk = RLIT_ScaleRGB9E5(pk, RLIT_HDR_TO_ATLAS_SCALE);
    RLIT_UnpackRGB9E5(scaled_pk, unpacked);
    CHECK_NEAR(unpacked[0], 256.0f / 255.0f, 0.02f);
    CHECK_NEAR(unpacked[1], 128.0f / 255.0f, 0.02f);
    CHECK_NEAR(unpacked[2],  64.0f / 255.0f, 0.02f);

    return 0;
}

/* =========================================================================
 * Test 2: All 9 BSP families & SLOP_GEOM_V1 strict vs geom matching
 * ========================================================================= */

static int test_all_bsp_families(void)
{
    const rlit_bsp_family_t families[] = {
        RLIT_BSP_Q1_BSP29, RLIT_BSP_Q1_BSP2, RLIT_BSP_Q1_BSP2RMQ,
        RLIT_BSP_H2_BSP29, RLIT_BSP_H2_BSP2, RLIT_BSP_H2_BSP2RMQ,
        RLIT_BSP_HL_BSP30, RLIT_BSP_Q2_IBSP38, RLIT_BSP_Q2_QBISM38,
    };

    for (size_t i = 0; i < q_countof(families); i++) {
        rlit_bsp_family_t fam = families[i];
        bool is_h2 = (fam == RLIT_BSP_H2_BSP29 || fam == RLIT_BSP_H2_BSP2 || fam == RLIT_BSP_H2_BSP2RMQ);

        buf_t bsp1, bsp_ent_edit, bsp_geom_edit, bsp_plane_type_edit;
        build_synthetic_bsp(&bsp1, fam, "{\"classname\" \"worldspawn\"}\n", 2, 0.0f);
        build_synthetic_bsp(&bsp_ent_edit, fam, "{\"classname\" \"worldspawn\" \"message\" \"edited\"}\n", 2, 0.0f);
        build_synthetic_bsp(&bsp_geom_edit, fam, "{\"classname\" \"worldspawn\"}\n", 2, 1.0f);
        build_synthetic_bsp(&bsp_plane_type_edit, fam, "{\"classname\" \"worldspawn\"}\n", 5, 0.0f);

        rlit_bsp_info_t i1, i2, i3, i4;
        char err[256];
        CHECK(RLIT_InspectRawBsp(bsp1.data, bsp1.len, is_h2, &i1, err, sizeof(err)));
        CHECK(i1.family == fam);
        CHECK(i1.face_count == 1 && i1.vertex_count == 4 && i1.model_count == 1);

        CHECK(RLIT_InspectRawBsp(bsp_ent_edit.data, bsp_ent_edit.len, is_h2, &i2, err, sizeof(err)));
        CHECK(memcmp(i1.bsp_sha256, i2.bsp_sha256, 32) != 0);
        CHECK(memcmp(i1.geom_sha256, i2.geom_sha256, 32) == 0); /* Entities don't affect SLOP_GEOM_V1 */

        CHECK(RLIT_InspectRawBsp(bsp_geom_edit.data, bsp_geom_edit.len, is_h2, &i3, err, sizeof(err)));
        CHECK(memcmp(i1.geom_sha256, i3.geom_sha256, 32) != 0); /* Vertex change mutates SLOP_GEOM_V1 */

        CHECK(RLIT_InspectRawBsp(bsp_plane_type_edit.data, bsp_plane_type_edit.len, is_h2, &i4, err, sizeof(err)));
        CHECK(memcmp(i1.geom_sha256, i4.geom_sha256, 32) != 0); /* Raw on-disk plane.type affects SLOP_GEOM_V1 */

        /* Verify strict rejects entity-edited BSP while geom accepts it */
        buf_t rl_buf;
        const char *meta = "{\"schema\":\"slopstudio.relight.metadata\",\"schema_version\":1,\"title\":\"T\"}";
        rlit_build_lump_t l = { "METADATA", (const byte *)meta, strlen(meta), 0, 1, 1, false };
        CHECK(build_rlit_file(&rl_buf, &i1, &l, 1, NULL));

        rlit_parsed_file_t parsed;
        CHECK(RLIT_ParseBytes(rl_buf.data, rl_buf.len, &parsed, err, sizeof(err)));
        CHECK(RLIT_VerifyAgainstBsp(&parsed, &i1, RLIT_VERIFY_STRICT, err, sizeof(err)));
        CHECK(!RLIT_VerifyAgainstBsp(&parsed, &i2, RLIT_VERIFY_STRICT, err, sizeof(err)));
        CHECK(RLIT_VerifyAgainstBsp(&parsed, &i2, RLIT_VERIFY_GEOM, err, sizeof(err)));
        CHECK(!RLIT_VerifyAgainstBsp(&parsed, &i3, RLIT_VERIFY_GEOM, err, sizeof(err)));
        RLIT_FreeParsed(&parsed);

        buf_free(&rl_buf);
        buf_free(&bsp1);
        buf_free(&bsp_ent_edit);
        buf_free(&bsp_geom_edit);
        buf_free(&bsp_plane_type_edit);
    }

    return 0;
}

/* =========================================================================
 * Test 3: Container forward compatibility, zlib compression & corruption
 * ========================================================================= */

static int test_container_and_forward_compat(void)
{
    buf_t bsp;
    build_synthetic_bsp(&bsp, RLIT_BSP_Q2_IBSP38, NULL, 2, 0.0f);
    rlit_bsp_info_t info;
    char err[256];
    CHECK(RLIT_InspectRawBsp(bsp.data, bsp.len, false, &info, err, sizeof(err)));

    /* Forward-compatible v1.2 file with extended header (208B), extended lump entry (88B),
     * unknown advisory header & lump flags, zlib compressed known lump, and unknown optional
     * lump with unknown codec 99 & min_lump_version 9! */
    const char *meta = "{\"schema\":\"slopstudio.relight.metadata\",\"schema_version\":1,\"title\":\"Forward Compat Test\",\"variant\":\"night\",\"author\":\"fnTech2\"}";
    const byte future_data[16] = { 0xDE, 0xAD, 0xBE, 0xEF, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };

    rlit_build_lump_t lumps[2] = {
        { "METADATA", (const byte *)meta, strlen(meta), (1u << 24), 2, 1, USE_ZLIB ? true : false },
        { "FUTURE_OPT", future_data, sizeof(future_data), 99u | (1u << 25), 9, 9, false },
    };
    rlit_build_opts_t opts = {
        .version_major     = 1,
        .version_minor     = 2,
        .min_reader_major  = 1,
        .min_reader_minor  = 0,
        .header_size       = 208,
        .lump_entry_size   = 88,
        .flags             = RLIT_FLAG_HAS_METADATA | (1ull << 60),
        .required_features = 0,
        .creator           = "slopmap2",
    };

    buf_t rl;
    CHECK(build_rlit_file(&rl, &info, lumps, 2, &opts));

    rlit_parsed_file_t parsed;
    CHECK(RLIT_ParseBytes(rl.data, rl.len, &parsed, err, sizeof(err)));
    CHECK(parsed.header.version_major == 1 && parsed.header.version_minor == 2);
    CHECK(RLIT_FindLump(&parsed, "METADATA") != NULL);
    CHECK(RLIT_FindLump(&parsed, "FUTURE_OPT") == NULL); /* cleanly skipped */
    CHECK(parsed.lumps[1].skipped);
    CHECK(RLIT_VerifyAgainstBsp(&parsed, &info, RLIT_VERIFY_STRICT, err, sizeof(err)));
    const size_t meta_offset = (size_t)parsed.lumps[0].offset;
    const size_t meta_stored = (size_t)parsed.lumps[0].stored_length;
    CHECK(meta_stored > 0 && meta_offset + meta_stored <= rl.len);
    RLIT_FreeParsed(&parsed);

    /* Negative: trailing byte */
    buf_t bad;
    memset(&bad, 0, sizeof(bad));
    buf_append(&bad, rl.data, rl.len);
    buf_u8(&bad, 0);
    CHECK(!RLIT_ParseBytes(bad.data, bad.len, &parsed, err, sizeof(err)));
    buf_free(&bad);

    /* Negative: corrupted header byte (CRC-32 mismatch) */
    buf_append(&bad, rl.data, rl.len);
    bad.data[160] ^= 0x01;
    CHECK(!RLIT_ParseBytes(bad.data, bad.len, &parsed, err, sizeof(err)));
    buf_free(&bad);

    /* Negative: corrupted payload byte */
    buf_append(&bad, rl.data, rl.len);
    bad.data[meta_offset + meta_stored / 2] ^= 0xFF; /* flip byte inside METADATA payload */
    CHECK(!RLIT_ParseBytes(bad.data, bad.len, &parsed, err, sizeof(err)));
    buf_free(&bad);

    /* Negative: min_reader 1.1 rejected */
    opts.min_reader_minor = 1;
    buf_free(&rl);
    CHECK(build_rlit_file(&rl, &info, lumps, 1, &opts));
    CHECK(!RLIT_ParseBytes(rl.data, rl.len, &parsed, err, sizeof(err)));
    opts.min_reader_minor = 0;

    /* Negative: unknown required_features bit rejected */
    opts.required_features = (1ull << 3);
    buf_free(&rl);
    CHECK(build_rlit_file(&rl, &info, lumps, 1, &opts));
    CHECK(!RLIT_ParseBytes(rl.data, rl.len, &parsed, err, sizeof(err)));
    opts.required_features = 0;

    /* Negative: unknown required lump rejected */
    lumps[1].flags = RLIT_LUMP_FLAG_REQUIRED;
    buf_free(&rl);
    CHECK(build_rlit_file(&rl, &info, lumps, 2, &opts));
    CHECK(!RLIT_ParseBytes(rl.data, rl.len, &parsed, err, sizeof(err)));

    /* Negative: unknown critical lump flag rejected */
    lumps[0].flags = (1u << 9);
    buf_free(&rl);
    CHECK(build_rlit_file(&rl, &info, lumps, 1, &opts));
    CHECK(!RLIT_ParseBytes(rl.data, rl.len, &parsed, err, sizeof(err)));

    /* Negative: known lump requiring min_lump_version 2 rejected */
    lumps[0].flags = 0;
    lumps[0].lump_version = 2;
    lumps[0].min_lump_version = 2;
    buf_free(&rl);
    CHECK(build_rlit_file(&rl, &info, lumps, 1, &opts));
    CHECK(!RLIT_ParseBytes(rl.data, rl.len, &parsed, err, sizeof(err)));

    buf_free(&rl);
    buf_free(&bsp);
    return 0;
}

/* =========================================================================
 * Test 4: Full runtime application of ALL lumps + Q1 vs Q2 offsets + >4 styles
 *         + 4 lightgrid formats + reflection probes + -onlyents + variants
 * ========================================================================= */

static int test_full_runtime_lumps_and_lightgrids(void)
{
    /* Build a minimal mock bsp_t matching our 1-face Q2 IBSP38 synthetic map */
    buf_t raw_q2;
    build_synthetic_bsp(&raw_q2, RLIT_BSP_Q2_IBSP38, NULL, 2, 0.0f);
    rlit_bsp_info_t q2_info;
    char err[256];
    CHECK(RLIT_InspectRawBsp(raw_q2.data, raw_q2.len, false, &q2_info, err, sizeof(err)));

    /* Allocate mock bsp_t with 1 face (4 verts, 2x2 decoupled LM, 6 styles!) */
    bsp_t *bsp = Z_Mallocz(sizeof(*bsp) + 16);
    strcpy(bsp->name, "maps/test.bsp");
    bsp->checksum = q2_info.md4_checksum;
    bsp->numvertices = 4;
    bsp->vertices = Z_Mallocz(sizeof(mvertex_t) * 4);
    VectorSet(bsp->vertices[0].point, 0, 0, 0);
    VectorSet(bsp->vertices[1].point, 64, 0, 0);
    VectorSet(bsp->vertices[2].point, 64, 64, 0);
    VectorSet(bsp->vertices[3].point, 0, 64, 0);

    bsp->numedges = 5;
    bsp->edges = Z_Mallocz(sizeof(medge_t) * 5);
    bsp->edges[1].v[0] = 0; bsp->edges[1].v[1] = 1;
    bsp->edges[2].v[0] = 1; bsp->edges[2].v[1] = 2;
    bsp->edges[3].v[0] = 2; bsp->edges[3].v[1] = 3;
    bsp->edges[4].v[0] = 3; bsp->edges[4].v[1] = 0;

    bsp->numsurfedges = 4;
    bsp->surfedges = Z_Mallocz(sizeof(msurfedge_t) * 4);
    for (int i = 0; i < 4; i++) { bsp->surfedges[i].edge = (uint32_t)(i + 1); bsp->surfedges[i].vert = 0; }

    bsp->numtexinfo = 1;
    bsp->texinfo = Z_Mallocz(sizeof(mtexinfo_t));
    Q_strlcpy(bsp->texinfo[0].name, "e1u1/lamp", sizeof(bsp->texinfo[0].name));
    VectorSet(bsp->texinfo[0].axis[0], 1, 0, 0);
    VectorSet(bsp->texinfo[0].axis[1], 0, 1, 0);

    bsp->numfaces = 1;
    bsp->faces = Z_Mallocz(sizeof(mface_t));
    bsp->faces[0].firstsurfedge = bsp->surfedges;
    bsp->faces[0].numsurfedges = 4;
    bsp->faces[0].texinfo = &bsp->texinfo[0];
    byte orig_lm[12] = { 10, 20, 30, 10, 20, 30, 10, 20, 30, 10, 20, 30 };
    bsp->lightmap = orig_lm;
    bsp->numlightmapbytes = sizeof(orig_lm);
    bsp->faces[0].lightmap = orig_lm;
    bsp->faces[0].numstyles = 1;
    bsp->faces[0].styles[0] = 0;

    /* Prepare 6 styles * (2x2 = 4 luxels) = 24 luxels, placed at Q2 byte offset 3 (luxel 1)! */
    const size_t total_lux = 1 + 24;
    byte rgb[25 * 3];
    byte irgb[25 * 3];
    byte dir[25 * 3];
    uint32_t hdr[25];
    uint32_t ihdr[25];
    memset(rgb, 0, sizeof(rgb));
    memset(irgb, 0, sizeof(irgb));
    memset(dir, 128, sizeof(dir));
    memset(hdr, 0, sizeof(hdr));
    memset(ihdr, 0, sizeof(ihdr));

    for (size_t i = 1; i < total_lux; i++) {
        rgb[i * 3 + 0] = 200; rgb[i * 3 + 1] = 100; rgb[i * 3 + 2] = 50;
        irgb[i * 3 + 0] = 40; irgb[i * 3 + 1] = 60; irgb[i * 3 + 2] = 80;
        dir[i * 3 + 0] = 255; dir[i * 3 + 1] = 128; dir[i * 3 + 2] = 255;
        float hc[3] = { 4.0f, 2.0f, 1.0f }; /* color = (512, 256, 128) */
        float ic[3] = { 0.5f, 0.75f, 1.0f };
        WL32(&hdr[i], RLIT_PackRGB9E5(hc));
        WL32(&ihdr[i], RLIT_PackRGB9E5(ic));
    }

    /* DECOUPLED_LM: 2x2, Q2 byte offset = 3 (luxel 1) */
    buf_t dec_buf;
    memset(&dec_buf, 0, sizeof(dec_buf));
    buf_u16(&dec_buf, 2); buf_u16(&dec_buf, 2);
    buf_i32(&dec_buf, 3); /* Q2 byte offset = 3 => luxel 1 */
    buf_f32(&dec_buf, 1.0f / 32.0f); buf_f32(&dec_buf, 0); buf_f32(&dec_buf, 0); buf_f32(&dec_buf, 0);
    buf_f32(&dec_buf, 0); buf_f32(&dec_buf, 1.0f / 32.0f); buf_f32(&dec_buf, 0); buf_f32(&dec_buf, 0);

    /* LMSTYLE16: 6 styles per face (exceeds classic MAX_LIGHTMAPS=4!) */
    buf_t st16_buf;
    memset(&st16_buf, 0, sizeof(st16_buf));
    uint16_t st_vals[6] = { 0, 1, 2, 3, 32, 300 };
    for (int i = 0; i < 6; i++) buf_u16(&st16_buf, st_vals[i]);

    /* FACENORMALS: 3 basis vectors (normal, tangent, bitangent) + 4 vertex triples */
    buf_t fn_buf;
    memset(&fn_buf, 0, sizeof(fn_buf));
    buf_u32(&fn_buf, 3);
    buf_f32(&fn_buf, 0); buf_f32(&fn_buf, 0); buf_f32(&fn_buf, 1); /* 0: N */
    buf_f32(&fn_buf, 1); buf_f32(&fn_buf, 0); buf_f32(&fn_buf, 0); /* 1: T */
    buf_f32(&fn_buf, 0); buf_f32(&fn_buf, 1); buf_f32(&fn_buf, 0); /* 2: B */
    for (int v = 0; v < 4; v++) { buf_u32(&fn_buf, 0); buf_u32(&fn_buf, 1); buf_u32(&fn_buf, 2); }

    /* LIGHTGRIDS_HDR: 2 subgrids (coarse step=64, fine step=16 covering [0..16])
     * Fine subgrid strongly lit from +X (512, 256, 128) vs -X (0, 0, 0), corner 0 occluded */
    buf_t lg_buf;
    memset(&lg_buf, 0, sizeof(lg_buf));
    buf_u32(&lg_buf, 2u); /* 2 subgrids */
    const float coarse_cube[6][3] = {
        { 32, 32, 32 }, { 32, 32, 32 }, { 32, 32, 32 }, { 32, 32, 32 }, { 32, 32, 32 }, { 32, 32, 32 }
    };
    const float fine_cube[6][3] = {
        { 512, 256, 128 }, { 0, 0, 0 }, { 64, 64, 64 }, { 64, 64, 64 }, { 64, 64, 64 }, { 64, 64, 64 }
    };
    append_lg_subgrid(&lg_buf, 64.0f, 0.0f, 0.0f, 0.0f, true, true, coarse_cube, false);
    append_lg_subgrid(&lg_buf, 16.0f, 0.0f, 0.0f, 0.0f, true, true, fine_cube, true);

    const char *ls_json =
        "{\"schema\":\"slopstudio.relight.lightstyles\",\"schema_version\":1,"
        "\"preserved_bsp_styles\":true,\"styles\":[{\"style\":32,\"kind\":\"custom\","
        "\"targetname\":\"strobe\",\"start_off\":false,\"pattern\":\"azaz\",\"used_by_surfaces\":true}]}";
    const char *el_json =
        "{\"schema\":\"slopstudio.relight.entity-lights\",\"schema_version\":1,"
        "\"worldspawn\":{\"ambient\":[16,16,24]},"
        "\"lights\":[{\"kind\":\"spot\",\"bake_mode\":\"realtime\",\"origin\":[10,20,30],"
        "\"color\":[255,128,64],\"intensity\":400,\"radius\":350,\"style\":32,"
        "\"direction\":[0,0,-1],\"cone_inner_deg\":25,\"cone_outer_deg\":45,\"cookie\":\"cookies/grate\"}],"
        "\"models\":[{\"model_index\":1,\"minlight\":32,\"cast_shadows\":false}]}";
    const char *ent_txt = "{\"classname\" \"worldspawn\"}\n{\"classname\" \"light\" \"origin\" \"10 20 30\"}\n";
    const char *cp_json =
        "{\"schema\":\"slopstudio.relight.color-pipeline\",\"schema_version\":1,"
        "\"colorspace\":\"linear\",\"lightmap_gamma\":1.0,\"overbright_scale\":1.0,"
        "\"exposure\":1.0,\"compensation\":0.5,\"whitepoint\":4.0,\"sdr_tonemap\":\"agx\","
        "\"lightgrid_scale\":2.0,\"lightgrid_ambient_scale\":0.5,\"hdr_encoding\":\"e5bgr9\"}";
    const char *atm_json =
        "{\"schema\":\"slopstudio.relight.atmosphere\",\"schema_version\":1,"
        "\"sky\":{\"skybox\":\"space1\",\"rotation_axis\":[0,0,1],\"rotation_speed\":5.0,"
        "\"sun_direction\":[0.2,0.4,-0.8],\"sun_color\":[1.0,0.9,0.7],\"sun_intensity\":250},"
        "\"fog\":{\"enabled\":true,\"color\":[0.1,0.2,0.3],\"density\":0.015,\"sky_factor\":0.4},"
        "\"height_fog\":{\"enabled\":true,\"start_color\":[0.1,0.1,0.2],\"start_dist\":0,"
        "\"end_color\":[0.3,0.2,0.2],\"end_dist\":512,\"density\":0.02,\"falloff\":1.5},"
        "\"liquid_fog\":{\"water\":{\"color\":[0.0,0.2,0.4],\"density\":0.05}},"
        "\"post_process\":{\"bloom_threshold\":0.85,\"bloom_intensity\":1.25}}";
    const char *mat_json =
        "{\"schema\":\"slopstudio.relight.surface-materials\",\"schema_version\":1,"
        "\"materials\":[{\"name\":\"e1u1/lamp\",\"emissive_intensity\":400,\"roughness\":0.25}],"
        "\"movers\":[{\"model_index\":1,\"dynamic_lightgrid\":true,\"cast_shadows\":false}]}";
    const char *prb_json =
        "{\"schema\":\"slopstudio.relight.reflection-probes\",\"schema_version\":1,"
        "\"probes\":["
        "{\"name\":\"low\",\"origin\":[200,200,200],\"radius\":100,\"priority\":0,\"irradiance_rgb\":[0.1,0.1,0.1]},"
        "{\"name\":\"hi\",\"origin\":[200,200,200],\"radius\":100,\"priority\":5,\"irradiance_rgb\":[0.2,0.4,0.8]}"
        "]}";
    const char *meta_json =
        "{\"schema\":\"slopstudio.relight.metadata\",\"schema_version\":1,"
        "\"title\":\"Test Relight\",\"variant\":\"night\",\"author\":\"fnTech2\",\"license\":\"GPL-2.0-or-later\"}";

    rlit_build_lump_t lumps[] = {
        { "RGBLIGHTING",          rgb, sizeof(rgb), 0, 1, 1, false },
        { "LIGHTING_E5BGR9",      (const byte *)hdr, sizeof(hdr), 0, 1, 1, false },
        { "INDIRECT_RGBLIGHTING", irgb, sizeof(irgb), 0, 1, 1, false },
        { "INDIRECT_HDRLIGHTING", (const byte *)ihdr, sizeof(ihdr), 0, 1, 1, false },
        { "LIGHTINGDIR",          dir, sizeof(dir), 0, 1, 1, false },
        { "DECOUPLED_LM",         dec_buf.data, dec_buf.len, 0, 1, 1, false },
        { "LMSTYLE16",            st16_buf.data, st16_buf.len, 0, 1, 1, false },
        { "FACENORMALS",          fn_buf.data, fn_buf.len, 0, 1, 1, false },
        { "LIGHTGRIDS_HDR",       lg_buf.data, lg_buf.len, 0, 1, 1, USE_ZLIB ? true : false },
        { "LIGHTSTYLES",          (const byte *)ls_json, strlen(ls_json), 0, 1, 1, false },
        { "ENTITY_LIGHTS",        (const byte *)el_json, strlen(el_json), 0, 1, 1, false },
        { "LIGHTING_ENTITIES",    (const byte *)ent_txt, strlen(ent_txt), 0, 1, 1, false },
        { "COLOR_PIPELINE",       (const byte *)cp_json, strlen(cp_json), 0, 1, 1, false },
        { "ATMOSPHERE",           (const byte *)atm_json, strlen(atm_json), 0, 1, 1, false },
        { "SURFACE_MATERIALS",    (const byte *)mat_json, strlen(mat_json), 0, 1, 1, false },
        { "REFLECTION_PROBES",    (const byte *)prb_json, strlen(prb_json), 0, 1, 1, false },
        { "METADATA",             (const byte *)meta_json, strlen(meta_json), 0, 1, 1, false },
    };

    buf_t rl_file;
    CHECK(build_rlit_file(&rl_file, &q2_info, lumps, (uint32_t)q_countof(lumps), NULL));

    /* Test variant VFS discovery: maps/test.night.relight beats maps/test.relight */
    vfs_reset();
    vfs_add("maps/test.bsp", raw_q2.data, raw_q2.len);
    vfs_add("maps/test.night.relight", rl_file.data, rl_file.len);

    rlit_config_t cfg = *RLIT_GetConfig();
    cfg.enabled = true;
    cfg.verify_mode = RLIT_VERIFY_STRICT;
    Q_strlcpy(cfg.variant, "night", sizeof(cfg.variant));
    cfg.use_indirect = false;
    cfg.use_color_pipeline = true;
    cfg.use_atmosphere = true;
    cfg.use_deluxemap = true;
    RLIT_SetConfig(&cfg);

    CHECK(RLIT_TryLoadForBsp(bsp, "maps/test.bsp", raw_q2.data, raw_q2.len, false));
    CHECK(bsp->relight != NULL);
    CHECK(strcmp(bsp->relight->source_path, "maps/test.night.relight") == 0);
    CHECK(bsp->checksum == q2_info.md4_checksum); /* Checksum MUST NOT change */

    /* Verify >4 styles/face via LMSTYLE16 */
    CHECK(bsp->relight->any_face_exceeds_4_styles);
    CHECK(RLIT_FaceStyleCount(bsp, 0) == 6);
    CHECK(RLIT_FaceStyleAt(bsp, 0, 4) == 32);
    CHECK(RLIT_FaceStyleAt(bsp, 0, 5) == 300);

    /* Verify direct vs indirect toggle via r_relight_indirect */
    const byte *d_rgb = RLIT_FaceLightmapRGB(bsp, 0);
    CHECK(d_rgb != NULL && d_rgb[0] == 200 && d_rgb[1] == 100 && d_rgb[2] == 50);
    const uint32_t *d_hdr = RLIT_FaceLightmapHDR(bsp, 0);
    CHECK(d_hdr != NULL);
    float hdr_val[3];
    RLIT_UnpackRGB9E5(d_hdr[0], hdr_val);
    CHECK_NEAR(hdr_val[0], 512.0f / 255.0f, 0.03f); /* Preserves HDR > 1.0! */

    cfg.use_indirect = true;
    RLIT_SetConfig(&cfg);
    const byte *i_rgb = RLIT_FaceLightmapRGB(bsp, 0);
    CHECK(i_rgb != NULL && i_rgb[0] == 40 && i_rgb[1] == 60 && i_rgb[2] == 80);
    const uint32_t *i_hdr = RLIT_FaceLightmapHDR(bsp, 0);
    CHECK(i_hdr != NULL);
    RLIT_UnpackRGB9E5(i_hdr[0], hdr_val);
    CHECK_NEAR(hdr_val[0], 64.0f / 255.0f, 0.02f);
    cfg.use_indirect = false;
    RLIT_SetConfig(&cfg);

    /* Verify deluxemap & FACENORMALS tangent basis */
    const byte *dlx = RLIT_FaceDeluxemap(bsp, 0);
    CHECK(dlx != NULL && dlx[0] == 255 && dlx[1] == 128 && dlx[2] == 255);
    CHECK(bsp->normals.num_normals == 3 && bsp->normals.normal_indices != NULL);
    CHECK(bsp->relight->tangent_indices != NULL && bsp->relight->tangent_indices[0] == 1);
    CHECK(bsp->relight->bitangent_indices != NULL && bsp->relight->bitangent_indices[0] == 2);

    /* Verify multi-subgrid LIGHTGRIDS_HDR sampling + directional vector + COLOR_PIPELINE scale */
    CHECK(bsp->relight->lightgrid.type == RLIT_LG_CUBE_HDR);
    CHECK(bsp->relight->lightgrid.num_subgrids == 2);
    vec3_t lg_amb, lg_dir;
    float lg_cube[6][3];
    vec3_t fine_pt = { 8.0f, 8.0f, 8.0f };
    CHECK(RLIT_SampleLightgrid(bsp->relight, fine_pt, NULL, 0, lg_amb, lg_dir, lg_cube));
    /* Dominant direction must point strongly along +X */
    CHECK(lg_dir[0] > 0.95f && fabsf(lg_dir[1]) < 0.05f && fabsf(lg_dir[2]) < 0.05f);
    /* COLOR_PIPELINE lightgrid_scale=2.0, lightgrid_ambient_scale=0.5 => net ambient scale=1.0;
     * fine cube average R = (512 + 0 + 64*4)/6 = 128.0 */
    CHECK_NEAR(lg_amb[0], 128.0f, 2.0f);
    /* Fine cube +X R scaled by lightgrid_scale=2.0 => 1024.0 */
    CHECK_NEAR(lg_cube[0][0], 1024.0f, 8.0f);

    /* Coarse subgrid outside fine [0..16] */
    vec3_t coarse_pt = { 48.0f, 48.0f, 48.0f };
    CHECK(RLIT_SampleLightgrid(bsp->relight, coarse_pt, NULL, 0, lg_amb, lg_dir, NULL));
    CHECK_NEAR(lg_amb[0], 32.0f, 1.0f);

    /* Verify all JSON metadata structs */
    CHECK(bsp->relight->has_lightstyles && bsp->relight->num_lightstyles == 1);
    CHECK(bsp->relight->lightstyles[0].style == 32 && strcmp(bsp->relight->lightstyles[0].pattern, "azaz") == 0);
    CHECK(bsp->relight->has_entity_lights && bsp->relight->num_lights == 1);
    CHECK(bsp->relight->lights[0].kind == RLIT_LIGHT_SPOT && bsp->relight->lights[0].bake_mode == RLIT_BAKE_REALTIME);
    CHECK(strcmp(bsp->relight->lights[0].cookie, "cookies/grate") == 0);
    CHECK(RLIT_FindModelOverride(bsp->relight, 1) != NULL && !RLIT_FindModelOverride(bsp->relight, 1)->cast_shadows);
    CHECK(bsp->relight->color_pipeline.present && strcmp(bsp->relight->color_pipeline.sdr_tonemap, "agx") == 0);
    CHECK(bsp->relight->atmosphere.present && strcmp(bsp->relight->atmosphere.skybox, "space1") == 0);
    CHECK(bsp->relight->atmosphere.has_fog && bsp->relight->atmosphere.has_height_fog && bsp->relight->atmosphere.water_fog.present);
    CHECK(bsp->relight->atmosphere.has_post_process && fabsf(bsp->relight->atmosphere.bloom_threshold - 0.85f) < 0.001f);
    CHECK(RLIT_FindSurfaceMaterial(bsp->relight, "E1U1/LAMP") != NULL);
    CHECK(RLIT_FindMoverOverride(bsp->relight, 1) != NULL && RLIT_FindMoverOverride(bsp->relight, 1)->dynamic_lightgrid);
    CHECK(bsp->relight->metadata.present && strcmp(bsp->relight->metadata.variant, "night") == 0);

    /* Verify REFLECTION_PROBES priority selection (priority 5 overrides priority 0) */
    vec3_t prb_pt = { 210.0f, 200.0f, 200.0f };
    vec3_t prb_irr;
    const rlit_reflection_probe_t *primary = NULL;
    CHECK(RLIT_SampleReflectionProbes(bsp->relight, prb_pt, prb_irr, &primary));
    CHECK(primary != NULL && strcmp(primary->name, "hi") == 0);
    CHECK_NEAR(prb_irr[2], 0.8f, 0.01f);

    /* Verify RLIT_CheckFiles command helper */
    char report[512];
    CHECK(RLIT_CheckFiles("maps/test.bsp", "maps/test.night.relight", RLIT_VERIFY_STRICT, false, report, sizeof(report)));
    CHECK(strncmp(report, "OK:", 3) == 0);

    /* Verify -onlyents .relight preserves original BSP lightmaps untouched! */
    bsp->lightmap = orig_lm;
    bsp->numlightmapbytes = sizeof(orig_lm);
    bsp->faces[0].lightmap = orig_lm;
    bsp->faces[0].lightmap_hdr = NULL;
    rlit_build_lump_t onlyents_lumps[] = {
        { "ENTITY_LIGHTS", (const byte *)el_json, strlen(el_json), 0, 1, 1, false },
        { "METADATA",      (const byte *)meta_json, strlen(meta_json), 0, 1, 1, false },
    };
    buf_t oe_buf;
    CHECK(build_rlit_file(&oe_buf, &q2_info, onlyents_lumps, 2, NULL));
    rlit_parsed_file_t oe_parsed;
    CHECK(RLIT_ParseBytes(oe_buf.data, oe_buf.len, &oe_parsed, err, sizeof(err)));
    CHECK(RLIT_VerifyAgainstBsp(&oe_parsed, &q2_info, RLIT_VERIFY_STRICT, err, sizeof(err)));
    CHECK(RLIT_ApplyToBsp(bsp, &oe_parsed, &q2_info, "maps/test.oe.relight", RLIT_VERIFY_STRICT, err, sizeof(err)) != NULL);
    CHECK(!bsp->relight->has_surface_lightmaps);
    CHECK(bsp->lightmap == orig_lm);
    CHECK(bsp->faces[0].lightmap == orig_lm);
    CHECK(bsp->relight->has_entity_lights);
    RLIT_FreeParsed(&oe_parsed);
    buf_free(&oe_buf);

    /* Verify Q1 BSP29 luxel-offset convention (offset=1 means luxel 1 => RGB byte 3!) */
    buf_t raw_q1;
    build_synthetic_bsp(&raw_q1, RLIT_BSP_Q1_BSP29, NULL, 2, 0.0f);
    rlit_bsp_info_t q1_info;
    CHECK(RLIT_InspectRawBsp(raw_q1.data, raw_q1.len, false, &q1_info, err, sizeof(err)));
    byte q1_rgb[5 * 3] = { 0,0,0,  11,22,33, 44,55,66, 77,88,99, 12,34,56 };
    byte q1_dec[40];
    memset(q1_dec, 0, sizeof(q1_dec));
    WL16(q1_dec + 0, 2); WL16(q1_dec + 2, 2);
    WL32(q1_dec + 4, 1u); /* Q1 luxel offset = 1 (NOT byte offset 3!) */
    WL32(q1_dec + 8, f32_bits(1.0f / 32.0f));
    WL32(q1_dec + 28, f32_bits(1.0f / 32.0f));
    byte q1_st[4] = { 0, 255, 255, 255 };
    rlit_build_lump_t q1_lumps[] = {
        { "RGBLIGHTING",  q1_rgb, sizeof(q1_rgb), 0, 1, 1, false },
        { "DECOUPLED_LM", q1_dec, sizeof(q1_dec), 0, 1, 1, false },
        { "LMSTYLE",      q1_st,  sizeof(q1_st),  0, 1, 1, false },
    };
    buf_t q1_rl;
    CHECK(build_rlit_file(&q1_rl, &q1_info, q1_lumps, 3, NULL));
    rlit_parsed_file_t q1_parsed;
    CHECK(RLIT_ParseBytes(q1_rl.data, q1_rl.len, &q1_parsed, err, sizeof(err)));
    CHECK(RLIT_VerifyAgainstBsp(&q1_parsed, &q1_info, RLIT_VERIFY_STRICT, err, sizeof(err)));
    CHECK(RLIT_ApplyToBsp(bsp, &q1_parsed, &q1_info, "maps/q1test.relight", RLIT_VERIFY_STRICT, err, sizeof(err)) != NULL);
    const byte *q1_face_rgb = RLIT_FaceLightmapRGB(bsp, 0);
    CHECK(q1_face_rgb != NULL && q1_face_rgb[0] == 11 && q1_face_rgb[1] == 22 && q1_face_rgb[2] == 33);
    RLIT_FreeParsed(&q1_parsed);
    buf_free(&q1_rl);
    buf_free(&raw_q1);

    /* Verify cyclic lightgrid octree (0 -> 1 -> 0) terminates cleanly without infinite loop */
    {
        buf_t cyc_lg;
        memset(&cyc_lg, 0, sizeof(cyc_lg));
        buf_u32(&cyc_lg, 1u); /* 1 subgrid */
        buf_f32(&cyc_lg, 16.0f); buf_f32(&cyc_lg, 16.0f); buf_f32(&cyc_lg, 16.0f);
        buf_i32(&cyc_lg, 4); buf_i32(&cyc_lg, 4); buf_i32(&cyc_lg, 4);
        buf_f32(&cyc_lg, 0.0f); buf_f32(&cyc_lg, 0.0f); buf_f32(&cyc_lg, 0.0f);
        buf_u8(&cyc_lg, 1u);   /* numstyles */
        buf_u32(&cyc_lg, 0u);  /* rootnode = internal node 0 */
        buf_u32(&cyc_lg, 2u);  /* numnodes = 2 */
        /* Node 0: mid (2,2,2), all 8 children -> node 1 */
        buf_u32(&cyc_lg, 2u); buf_u32(&cyc_lg, 2u); buf_u32(&cyc_lg, 2u);
        for (int c = 0; c < 8; c++) buf_u32(&cyc_lg, 1u);
        /* Node 1: mid (2,2,2), all 8 children -> node 0 (cycle!) */
        buf_u32(&cyc_lg, 2u); buf_u32(&cyc_lg, 2u); buf_u32(&cyc_lg, 2u);
        for (int c = 0; c < 8; c++) buf_u32(&cyc_lg, 0u);
        buf_u32(&cyc_lg, 0u);  /* numleafs = 0 */

        rlit_build_lump_t cyc_lumps[] = {
            { "LIGHTGRIDS_HDR", cyc_lg.data, cyc_lg.len, 0, 1, 1, false },
        };
        buf_t cyc_rl;
        CHECK(build_rlit_file(&cyc_rl, &q2_info, cyc_lumps, 1, NULL));
        rlit_parsed_file_t cyc_parsed;
        CHECK(RLIT_ParseBytes(cyc_rl.data, cyc_rl.len, &cyc_parsed, err, sizeof(err)));
        CHECK(RLIT_VerifyAgainstBsp(&cyc_parsed, &q2_info, RLIT_VERIFY_STRICT, err, sizeof(err)));
        CHECK(RLIT_ApplyToBsp(bsp, &cyc_parsed, &q2_info, "maps/cyc.relight", RLIT_VERIFY_STRICT, err, sizeof(err)) != NULL);
        vec3_t cyc_pt = { 16.0f, 16.0f, 16.0f };
        vec3_t cyc_amb = { 0 }, cyc_dir = { 0 };
        CHECK(!RLIT_SampleLightgrid(bsp->relight, cyc_pt, NULL, 0, cyc_amb, cyc_dir, NULL));
        RLIT_FreeParsed(&cyc_parsed);
        buf_free(&cyc_rl);
        buf_free(&cyc_lg);
    }

    /* Cleanup */
    RLIT_Free(bsp->relight);
    Z_Free(bsp->normals.normals);
    Z_Free(bsp->normals.normal_indices);
    Z_Free(bsp->faces);
    Z_Free(bsp->texinfo);
    Z_Free(bsp->surfedges);
    Z_Free(bsp->edges);
    Z_Free(bsp->vertices);
    Z_Free(bsp);
    buf_free(&dec_buf);
    buf_free(&st16_buf);
    buf_free(&fn_buf);
    buf_free(&lg_buf);
    buf_free(&rl_file);
    buf_free(&raw_q2);
    return 0;
}

static int test_reflection_probe_single_pass_priority_and_weights(void)
{
    rlit_reflection_probe_t probes[5];
    memset(probes, 0, sizeof(probes));

    /* Probe 0: low priority (0), covers origin, radius 200 */
    probes[0].has_irradiance = true;
    probes[0].priority = 0;
    probes[0].radius = 200.0f;
    VectorSet(probes[0].origin, 0.0f, 0.0f, 0.0f);
    VectorSet(probes[0].irradiance_rgb, 1.0f, 0.0f, 0.0f);

    /* Probe 1: high priority (5), closer to origin (d=25, r=100 -> w=(0.75)^2=0.5625) */
    probes[1].has_irradiance = true;
    probes[1].priority = 5;
    probes[1].radius = 100.0f;
    VectorSet(probes[1].origin, 25.0f, 0.0f, 0.0f);
    VectorSet(probes[1].irradiance_rgb, 0.0f, 1.0f, 0.0f);

    /* Probe 2: same high priority (5), farther (d=50, r=100 -> w=(0.50)^2=0.25) */
    probes[2].has_irradiance = true;
    probes[2].priority = 5;
    probes[2].radius = 100.0f;
    VectorSet(probes[2].origin, 0.0f, 50.0f, 0.0f);
    VectorSet(probes[2].irradiance_rgb, 0.0f, 0.0f, 1.0f);

    /* Probe 3: higher priority (10), but OUTSIDE radius (d=300 > r=50) — must be rejected */
    probes[3].has_irradiance = true;
    probes[3].priority = 10;
    probes[3].radius = 50.0f;
    VectorSet(probes[3].origin, 300.0f, 0.0f, 0.0f);
    VectorSet(probes[3].irradiance_rgb, 1.0f, 1.0f, 1.0f);

    /* Probe 4: lower priority (2) after higher priority — must be ignored */
    probes[4].has_irradiance = true;
    probes[4].priority = 2;
    probes[4].radius = 500.0f;
    VectorSet(probes[4].origin, 0.0f, 0.0f, 0.0f);
    VectorSet(probes[4].irradiance_rgb, 1.0f, 1.0f, 0.0f);

    bsp_relight_t rl;
    memset(&rl, 0, sizeof(rl));
    rl.has_reflection_probes = true;
    rl.reflection_probes = probes;
    rl.num_reflection_probes = 5;

    vec3_t origin = { 0.0f, 0.0f, 0.0f };
    vec3_t irr = { 0.0f, 0.0f, 0.0f };
    const rlit_reflection_probe_t *primary = NULL;
    CHECK(RLIT_SampleReflectionProbes(&rl, origin, irr, &primary));
    CHECK(primary == &probes[1]);

    const float w1 = 0.75f * 0.75f;
    const float w2 = 0.50f * 0.50f;
    const float exp_g = w1 / (w1 + w2);
    const float exp_b = w2 / (w1 + w2);
    CHECK(fabsf(irr[0]) < 1e-5f);
    CHECK(fabsf(irr[1] - exp_g) < 1e-4f);
    CHECK(fabsf(irr[2] - exp_b) < 1e-4f);

    /* Out-of-range point returns false */
    vec3_t far_pt = { 5000.0f, 5000.0f, 5000.0f };
    CHECK(!RLIT_SampleReflectionProbes(&rl, far_pt, irr, &primary));
    CHECK(primary == NULL);
    return 0;
}

static int test_round6_relight_face_span_bounds(void)
{
    /* Face requires 4x4 * 2 styles = 32 luxels starting at offset 8 (needs 40 total).
     * When buffers only hold 20 luxels (offset 8 < 20, but 8 + 32 > 20), all three
     * RLIT_Face* accessors MUST reject with NULL rather than returning an under-sized span. */
    mface_t face;
    memset(&face, 0, sizeof(face));
    face.lm_width = 4;
    face.lm_height = 4;
    face.numstyles = 2;

    rlit_face_info_t finfo;
    memset(&finfo, 0, sizeof(finfo));
    finfo.luxel_offset = 8u;
    finfo.num_styles = 2u;

    byte rgb_buf[20 * 3];
    uint32_t hdr_buf[20];
    byte dlx_buf[20 * 3];
    memset(rgb_buf, 0x77, sizeof(rgb_buf));
    memset(hdr_buf, 0, sizeof(hdr_buf));
    memset(dlx_buf, 0x80, sizeof(dlx_buf));

    bsp_relight_t rl;
    memset(&rl, 0, sizeof(rl));
    rl.has_surface_lightmaps = true;
    rl.has_deluxemap = true;
    rl.num_faces = 1;
    rl.face_info = &finfo;
    rl.direct_rgb = rgb_buf;
    rl.direct_rgb_bytes = sizeof(rgb_buf);
    rl.direct_hdr = hdr_buf;
    rl.direct_hdr_luxels = 20u;
    rl.deluxemap = dlx_buf;
    rl.deluxemap_bytes = sizeof(dlx_buf);

    bsp_t bsp;
    memset(&bsp, 0, sizeof(bsp));
    bsp.numfaces = 1;
    bsp.faces = &face;
    bsp.relight = &rl;

    rlit_config_t cfg = *RLIT_GetConfig();
    cfg.use_indirect = false;
    cfg.use_deluxemap = true;
    RLIT_SetConfig(&cfg);

    CHECK(RLIT_FaceLightmapRGB(&bsp, 0) == NULL);
    CHECK(RLIT_FaceLightmapHDR(&bsp, 0) == NULL);
    CHECK(RLIT_FaceDeluxemap(&bsp, 0) == NULL);

    /* Shrink face to 2x2 * 2 styles = 8 luxels (8 + 8 = 16 <= 20): all three succeed */
    face.lm_width = 2;
    face.lm_height = 2;
    CHECK(RLIT_FaceLightmapRGB(&bsp, 0) == rgb_buf + 8u * 3u);
    CHECK(RLIT_FaceLightmapHDR(&bsp, 0) == hdr_buf + 8u);
    CHECK(RLIT_FaceDeluxemap(&bsp, 0) == dlx_buf + 8u * 3u);
    return 0;
}

int main(void)
{
    if (test_crypto_and_hdr() != 0) return 1;
    if (test_all_bsp_families() != 0) return 1;
    if (test_container_and_forward_compat() != 0) return 1;
    if (test_full_runtime_lumps_and_lightgrids() != 0) return 1;
    if (test_reflection_probe_single_pass_priority_and_weights() != 0) return 1;
    if (test_round6_relight_face_span_bounds() != 0) return 1;

    printf("relight_tests: ALL PASSED\n");
    return 0;
}
