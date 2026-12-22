/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "shared/shared.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/fs_index.h"
#include "common/jobs.h"
#include "renderer/blue_noise.h"
#include "renderer/dds.h"
#include "renderer/ktx2.h"
#include "renderer/load_profiler.h"
#include "renderer/md5_loader.h"
#include "renderer/tex_lru.h"
#include "format/md2.h"
#include "system/system.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if USE_ZLIB
#include <zlib.h>
#endif

static int g_failures;

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

void Com_SetLastError(const char *msg)
{
    (void)msg;
}

q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    (void)fmt;
    abort();
}

static cvar_t g_test_cvar;
cvar_t *Cvar_Get(const char *var_name, const char *value, int flags)
{
    (void)var_name;
    (void)value;
    (void)flags;
    return &g_test_cvar;
}

static uint64_t g_test_clock_us = 1000000ULL;
uint64_t Sys_Microseconds(void)
{
    g_test_clock_us += 10ULL;
    return g_test_clock_us;
}

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg));  \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

static void *test_alloc(size_t sz) { return malloc(sz); }
static void  test_free(void *p)    { free(p); }

static void write_u32(byte *p, uint32_t v)
{
    p[0] = (byte)(v & 0xffu);
    p[1] = (byte)((v >> 8) & 0xffu);
    p[2] = (byte)((v >> 16) & 0xffu);
    p[3] = (byte)((v >> 24) & 0xffu);
}

static void write_u64(byte *p, uint64_t v)
{
    write_u32(p, (uint32_t)(v & 0xffffffffULL));
    write_u32(p + 4, (uint32_t)(v >> 32));
}

static void test_vfs_dir_index(void)
{
    fs_dir_index_t *idx = FS_DirIndex_Create(16);
    CHECK(idx != NULL && FS_DirIndex_IsValid(idx), "FS_DirIndex_Create succeeds");

    CHECK(FS_DirIndex_Insert(idx, "Textures\\E1U1\\Wall01.DDS"), "insert uppercase/backslash DDS");
    CHECK(FS_DirIndex_Insert(idx, "textures/e1u1/wall01.wal"), "insert WAL");
    CHECK(FS_DirIndex_Insert(idx, "textures/e1u1/wall01_glow.tga"), "insert glow TGA");
    CHECK(FS_DirIndex_Insert(idx, "textures/e1u1/wall01.ktx2"), "insert KTX2");
    CHECK(FS_DirIndex_Insert(idx, "sound/weapons/blast.ogg"), "insert OGG");

    CHECK(FS_DirIndex_Count(idx) == 5u, "count matches 5 unique paths");
    CHECK(FS_DirIndex_Contains(idx, "textures/e1u1/wall01.dds"), "case-insensitive normalized hit");
    CHECK(FS_DirIndex_Contains(idx, "/TEXTURES/E1U1//WALL01.KTX2"), "leading/dup slash normalized hit");
    CHECK(!FS_DirIndex_Contains(idx, "textures/e1u1/wall01.png"), "missing extension O(1) miss");

    uint32_t exts = FS_DirIndex_QueryStemExts(idx, "textures/e1u1/wall01");
    CHECK((exts & FS_EXT_BIT_DDS) != 0, "stem has DDS");
    CHECK((exts & FS_EXT_BIT_WAL) != 0, "stem has WAL");
    CHECK((exts & FS_EXT_BIT_KTX2) != 0, "stem has KTX2");
    CHECK((exts & FS_EXT_BIT_PNG) == 0, "stem does not have PNG");

    FS_DirIndex_Invalidate(idx);
    CHECK(!FS_DirIndex_IsValid(idx), "invalidation marks index invalid");
    CHECK(!FS_DirIndex_Contains(idx, "textures/e1u1/wall01.dds"), "invalidated index returns false");
    CHECK(!FS_DirIndex_Insert(idx, "logs/console.log"), "insert into invalidated index is rejected");
    CHECK(!FS_DirIndex_IsValid(idx), "insert must not re-validate invalidated index");

    FS_DirIndex_Clear(idx);
    CHECK(FS_DirIndex_Count(idx) == 0 && FS_DirIndex_IsValid(idx), "clear resets valid empty index");
    FS_DirIndex_Destroy(idx);
}

static size_t build_test_ktx2(byte *buf, size_t cap,
                              uint32_t vk_fmt, uint32_t w, uint32_t h,
                              uint32_t levels, uint32_t supercomp)
{
    static const byte magic[12] = {
        0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A
    };
    memset(buf, 0, cap);
    memcpy(buf, magic, 12);
    write_u32(buf + 12, vk_fmt);
    write_u32(buf + 16, 1); /* typeSize */
    write_u32(buf + 20, w);
    write_u32(buf + 24, h);
    write_u32(buf + 28, 0); /* depth */
    write_u32(buf + 32, 0); /* layers */
    write_u32(buf + 36, 1); /* faces */
    write_u32(buf + 40, levels);
    write_u32(buf + 44, supercomp);

    size_t data_ofs = 80u + (size_t)levels * 24u;
    uint32_t mw = w, mh = h;
    r_tex_compressed_fmt_t fmt = (vk_fmt == 131) ? R_TEX_FMT_BC1_RGB
        : (vk_fmt == 145) ? R_TEX_FMT_BC7 : R_TEX_FMT_RGBA8;

    for (uint32_t l = 0; l < levels; l++) {
        size_t sz = 0;
        R_CompressedFormat_CalcMipSize(fmt, mw, mh, &sz);
        byte *raw = (byte *)malloc(sz);
        for (size_t i = 0; i < sz; i++) {
            raw[i] = (byte)((i + l * 17u) & 0xffu);
        }
        size_t stored_len = sz;
#if USE_ZLIB
        if (supercomp == 3u) {
            uLongf clen = (uLongf)(cap - data_ofs);
            if (compress2(buf + data_ofs, &clen, raw, (uLong)sz, Z_BEST_SPEED) == Z_OK) {
                stored_len = (size_t)clen;
            }
        } else
#endif
        {
            memcpy(buf + data_ofs, raw, sz);
        }
        free(raw);

        byte *entry = buf + 80u + (size_t)l * 24u;
        write_u64(entry + 0, (uint64_t)data_ofs);
        write_u64(entry + 8, (uint64_t)stored_len);
        write_u64(entry + 16, (uint64_t)sz);
        data_ofs += stored_len;

        if (mw > 1) mw >>= 1;
        if (mh > 1) mh >>= 1;
    }
    return data_ofs;
}

static void test_ktx2_valid_and_corrupt(void)
{
    byte buf[4096];

    /* Valid 8x8 BC1 with 3 mip levels */
    size_t len = build_test_ktx2(buf, sizeof(buf), 131u /* BC1_RGB */, 8, 8, 3, 0);
    r_compressed_image_t img;
    int ret = R_ParseKTX2(buf, len, &img, test_alloc, test_free);
    CHECK(ret == Q_ERR_SUCCESS, "valid BC1 3-mip KTX2 parses");
    CHECK(img.format == R_TEX_FMT_BC1_RGB && img.width == 8 && img.height == 8 && img.mip_count == 3,
          "KTX2 metadata matches 8x8 BC1 3 mips");

    byte *rgba = NULL;
    bool has_alpha = false;
    CHECK(R_DecodeCompressedToRGBA(&img, &rgba, &has_alpha, test_alloc) == Q_ERR_SUCCESS,
          "BC1 software fallback decode succeeds");
    free(rgba);
    R_FreeCompressedImage(&img, test_free);

    /* Valid 8x8 BC7 with 2 mip levels */
    len = build_test_ktx2(buf, sizeof(buf), 145u /* BC7_UNORM */, 8, 8, 2, 0);
    ret = R_ParseKTX2(buf, len, &img, test_alloc, test_free);
    CHECK(ret == Q_ERR_SUCCESS && img.format == R_TEX_FMT_BC7 && img.mip_count == 2,
          "valid BC7 2-mip KTX2 parses");
    R_FreeCompressedImage(&img, test_free);

#if USE_ZLIB
    /* Valid ZLIB-compressed KTX2 */
    len = build_test_ktx2(buf, sizeof(buf), 37u /* RGBA8 */, 8, 8, 2, 3u);
    ret = R_ParseKTX2(buf, len, &img, test_alloc, test_free);
    CHECK(ret == Q_ERR_SUCCESS && img.format == R_TEX_FMT_RGBA8 && img.mip_count == 2,
          "ZLIB supercompressed KTX2 parses cleanly");
    R_FreeCompressedImage(&img, test_free);
#endif

    /* Corrupt / truncated / out-of-bounds KTX2 rejection */
    CHECK(R_ParseKTX2(buf, 32, &img, test_alloc, test_free) != Q_ERR_SUCCESS,
          "truncated KTX2 header rejected");
    buf[0] ^= 0xffu;
    CHECK(R_ParseKTX2(buf, len, &img, test_alloc, test_free) != Q_ERR_SUCCESS,
          "bad magic KTX2 rejected");

    /* Out-of-bounds level offset rejected */
    len = build_test_ktx2(buf, sizeof(buf), 131u, 8, 8, 1, 0);
    write_u64(buf + 80u, 999999ULL);
    CHECK(R_ParseKTX2(buf, len, &img, test_alloc, test_free) != Q_ERR_SUCCESS,
          "OOB level offset rejected");

    /* Oversized dimension rejected */
    len = build_test_ktx2(buf, sizeof(buf), 131u, 8, 8, 1, 0);
    write_u32(buf + 20u, 65536u);
    CHECK(R_ParseKTX2(buf, len, &img, test_alloc, test_free) != Q_ERR_SUCCESS,
          "oversized KTX2 dimension rejected");
}

static void test_cross_map_lru_retention(void)
{
    r_lru_candidate_t cands[4] = {
        { .item_index = 0, .last_registration_seq = 1, .estimated_bytes = 400 },
        { .item_index = 1, .last_registration_seq = 3, .estimated_bytes = 300 },
        { .item_index = 2, .last_registration_seq = 2, .estimated_bytes = 300 },
        { .item_index = 3, .last_registration_seq = 4, .estimated_bytes = 300 },
    };
    uint32_t retained = 0, evicted = 0;
    uint64_t used = R_TexLru_SelectRetained(cands, 4, 650, &retained, &evicted);
    CHECK(retained == 2 && evicted == 2 && used == 600,
          "LRU retains 2 newest items (seq 4 and 3) within 650B budget");
    CHECK(cands[0].item_index == 3 && cands[0].keep, "seq 4 kept");
    CHECK(cands[1].item_index == 1 && cands[1].keep, "seq 3 kept");
    CHECK(!cands[2].keep && !cands[3].keep, "older seq 2 and 1 evicted");

    uint64_t gen0 = R_TexLru_GetFsGeneration();
    R_TexLru_BumpFsGeneration();
    CHECK(R_TexLru_GetFsGeneration() == gen0 + 1, "FS generation increments on restart");

    CHECK(R_TexLru_DefaultBudgetBytes(false, 8192) <= 64ULL * 1024ULL * 1024ULL,
          "32-bit VA LRU budget capped at <= 64 MiB");
}

typedef struct {
    const byte *packed_src;
    size_t      packed_len;
    uint32_t    expected_crc;
    uint32_t   *out_crcs;
} parallel_decomp_ctx_t;

static uint32_t simple_checksum(const byte *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void parallel_decomp_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    parallel_decomp_ctx_t *p = (parallel_decomp_ctx_t *)user;
    (void)ctx;
    for (uint32_t i = begin; i < end; i++) {
#if USE_ZLIB
        byte out[4096];
        uLongf out_len = sizeof(out);
        if (uncompress(out, &out_len, p->packed_src, (uLong)p->packed_len) == Z_OK) {
            p->out_crcs[i] = simple_checksum(out, (size_t)out_len);
        } else {
            p->out_crcs[i] = 0;
        }
#else
        p->out_crcs[i] = simple_checksum(p->packed_src, p->packed_len);
#endif
    }
}

static void test_concurrent_decompression_determinism(void)
{
    byte plain[2048];
    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (byte)((i * 37u + 11u) & 0xffu);
    }
    uint32_t expected = simple_checksum(plain, sizeof(plain));

    byte packed[4096];
    size_t packed_len = sizeof(plain);
#if USE_ZLIB
    uLongf clen = sizeof(packed);
    CHECK(compress2(packed, &clen, plain, sizeof(plain), Z_DEFAULT_COMPRESSION) == Z_OK,
          "prepare compressed payload");
    packed_len = (size_t)clen;
#else
    memcpy(packed, plain, sizeof(plain));
#endif

    uint32_t crcs_mt[64] = { 0 };
    uint32_t crcs_st[64] = { 0 };
    parallel_decomp_ctx_t ctx_mt = { packed, packed_len, expected, crcs_mt };
    parallel_decomp_ctx_t ctx_st = { packed, packed_len, expected, crcs_st };

    job_system_config_t cfg_mt = { .enable = true, .deterministic = false, .worker_threads = 4, .queue_capacity = 32 };
    CHECK(Jobs_InitEx(&cfg_mt), "init threaded jobs for concurrent decompression");
    CHECK(Jobs_ParallelFor("decomp_mt", 64u, 4u, JOB_PRIORITY_NORMAL, parallel_decomp_range, &ctx_mt, NULL),
          "threaded decompression succeeds");
    Jobs_Shutdown();

    job_system_config_t cfg_st = { .enable = true, .deterministic = true, .worker_threads = 4, .queue_capacity = 32 };
    CHECK(Jobs_InitEx(&cfg_st), "init deterministic inline jobs");
    CHECK(Jobs_ParallelFor("decomp_st", 64u, 4u, JOB_PRIORITY_NORMAL, parallel_decomp_range, &ctx_st, NULL),
          "deterministic decompression succeeds");
    Jobs_Shutdown();

    for (int i = 0; i < 64; i++) {
        CHECK(crcs_mt[i] == expected && crcs_st[i] == expected,
              "concurrent threaded & deterministic single-thread decompression bit-exact");
    }
}

static void parallel_loadperf_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    (void)user;
    (void)ctx;
    for (uint32_t i = begin; i < end; ++i) {
        R_LoadPerf_RecordVfsHit((i & 1u) == 0u);
        R_LoadPerf_RecordLruHit((i & 3u) == 0u);
        R_LoadPerf_AddStageUsec(LOAD_STAGE_IMAGE_DECODE, 5u);
        R_LoadPerf_RecordParallelJob();
    }
}

static void test_load_profiler_lockfree_atomics(void)
{
    /* Inactive fast-path must return 0 and ignore recordings without mutating last report. */
    CHECK(R_LoadPerf_BeginStage() == 0ULL, "inactive BeginStage returns 0");
    R_LoadPerf_RecordVfsHit(true);
    R_LoadPerf_AddStageUsec(LOAD_STAGE_BSP_LOAD, 999u);

    R_LoadPerf_BeginMap("test_map", "vk");
    uint64_t st = R_LoadPerf_BeginStage();
    CHECK(st != 0ULL, "active BeginStage returns nonzero timestamp");
    R_LoadPerf_EndStage(LOAD_STAGE_BSP_LOAD, st);

    job_system_config_t cfg = { .enable = true, .deterministic = false, .worker_threads = 4, .queue_capacity = 32 };
    CHECK(Jobs_InitEx(&cfg), "init threaded jobs for lock-free load profiler");
    CHECK(Jobs_ParallelFor("lp_mt", 1024u, 32u, JOB_PRIORITY_NORMAL, parallel_loadperf_range, NULL, NULL),
          "concurrent atomic load-profiler updates succeed");
    Jobs_Shutdown();

    R_LoadPerf_EndMap();

    r_load_perf_report_t rep;
    R_LoadPerf_GetLastReport(&rep);
    CHECK(strcmp(rep.map_name, "test_map") == 0 && strcmp(rep.backend, "vk") == 0,
          "load profiler captured map and backend");
    CHECK(rep.vfs_index_hits == 512u && rep.vfs_index_misses == 512u,
          "concurrent atomic VFS hit/miss counts are exact");
    CHECK(rep.lru_texture_hits == 256u && rep.lru_texture_misses == 768u,
          "concurrent atomic LRU hit/miss counts are exact");
    CHECK(rep.stage_calls[LOAD_STAGE_IMAGE_DECODE] == 1024u &&
          rep.stage_us[LOAD_STAGE_IMAGE_DECODE] == 5120ULL,
          "concurrent atomic stage timing sum is exact");
    CHECK(rep.parallel_jobs == 1024u, "concurrent atomic parallel job count is exact");
    CHECK(rep.stage_calls[LOAD_STAGE_BSP_LOAD] == 1u && rep.stage_us[LOAD_STAGE_BSP_LOAD] > 0ULL,
          "BSP stage timing recorded once");

    char json[1024];
    R_LoadPerf_FormatJson(&rep, json, sizeof(json));
    CHECK(strstr(json, "\"map\":\"test_map\"") != NULL && strstr(json, "\"vfs_index_hits\":512") != NULL,
          "formatted JSON contains exact atomic counters");
}

static void test_blue_noise_baked_table(void)
{
    const float *tbl = R_BlueNoise_GetTable64();
    CHECK(tbl != NULL, "baked 64x64 blue-noise table is non-NULL");
    uint8_t seen[R_BLUE_NOISE_TEXELS];
    memset(seen, 0, sizeof(seen));
    for (int i = 0; i < R_BLUE_NOISE_TEXELS; ++i) {
        CHECK(tbl[i] > 0.0f && tbl[i] < 1.0f, "blue-noise value in (0, 1)");
        int rank = (int)floorf(tbl[i] * (float)R_BLUE_NOISE_TEXELS);
        CHECK(rank >= 0 && rank < R_BLUE_NOISE_TEXELS && !seen[rank],
              "baked blue-noise table is a strict permutation of 0..4095");
        if (rank >= 0 && rank < R_BLUE_NOISE_TEXELS) {
            seen[rank] = 1;
        }
    }
    /* Secondary channel uses toroidal offset (23, 41) and must match table directly. */
    CHECK(R_BlueNoise_Sample(0, 0, 0) == tbl[0], "channel 0 (0,0) matches table[0]");
    CHECK(R_BlueNoise_Sample(0, 0, 1) == tbl[41 * R_BLUE_NOISE_SIZE + 23],
          "channel 1 (0,0) matches toroidal offset (23,41)");
}

typedef struct {
    uint32_t count;
    uint32_t stop_at;
} walk_counter_t;

static bool test_walk_cb(const char *rel_path, size_t len, void *user)
{
    walk_counter_t *wc = (walk_counter_t *)user;
    if (!rel_path || len == 0 || strlen(rel_path) != len)
        return false;
    wc->count++;
    if (wc->stop_at > 0 && wc->count >= wc->stop_at)
        return false;
    return true;
}

static void test_vfs_dir_index_r2(void)
{
    fs_dir_index_t *idx = FS_DirIndex_Create(16);
    CHECK(idx != NULL, "FS_DirIndex_Create r2 succeeds");
    CHECK(FS_DirIndex_AllExtMask(idx) == 0u, "empty index AllExtMask is 0");

    CHECK(FS_DirIndex_Insert(idx, "models/props/crate.glb"), "insert GLB");
    CHECK(FS_DirIndex_Insert(idx, "gfx/palette.lmp"), "insert LMP");
    CHECK(FS_DirIndex_Insert(idx, "textures/ui/btn.bmp"), "insert BMP");
    CHECK(FS_DirIndex_Insert(idx, "textures/h2/wall.m8"), "insert M8");
    CHECK(FS_DirIndex_Insert(idx, "textures/h2/wall.m32"), "insert M32");
    CHECK(FS_DirIndex_Insert(idx, "models/monsters/soldier/tris.md5mesh"), "insert MD5MESH");
    CHECK(FS_DirIndex_Insert(idx, "models/monsters/soldier/tris.md5anim"), "insert MD5ANIM");
    CHECK(FS_DirIndex_Insert(idx, "models/monsters/soldier/tris.md5scale"), "insert MD5SCALE");

    uint32_t all = FS_DirIndex_AllExtMask(idx);
    uint32_t expected_all = FS_EXT_BIT_GLB | FS_EXT_BIT_LMP | FS_EXT_BIT_BMP |
                            FS_EXT_BIT_M8 | FS_EXT_BIT_M32 | FS_EXT_BIT_MD5 |
                            FS_EXT_BIT_MD5ANIM | FS_EXT_BIT_MD5SCALE;
    CHECK((all & expected_all) == expected_all, "AllExtMask contains all Round 2 extension bits");
    CHECK((all & FS_EXT_BIT_KTX2) == 0u, "AllExtMask excludes absent extensions");

    char norm[MAX_QPATH];
    uint64_t h = 0;
    size_t nlen = FS_DirIndex_NormalizeAndHash("Models\\Monsters\\Soldier\\Tris.MD5ANIM", norm, sizeof(norm), &h);
    CHECK(nlen > 0 && FS_DirIndex_ContainsPrehashed(idx, norm, nlen, h),
          "ContainsPrehashed matches normalized uppercase path");

    size_t slen = FS_DirIndex_NormalizeAndHash("models/monsters/soldier/tris", norm, sizeof(norm), &h);
    uint32_t stem_mask = FS_DirIndex_QueryStemExtsPrehashed(idx, norm, slen, h);
    CHECK(stem_mask == (FS_EXT_BIT_MD5 | FS_EXT_BIT_MD5ANIM | FS_EXT_BIT_MD5SCALE),
          "QueryStemExtsPrehashed returns exact MD5 trio mask");
    CHECK(stem_mask == FS_DirIndex_QueryStemExts(idx, "models/monsters/soldier/tris"),
          "QueryStemExtsPrehashed matches QueryStemExts");

    walk_counter_t wc_all = { 0, 0 };
    FS_DirIndex_Walk(idx, test_walk_cb, &wc_all);
    CHECK(wc_all.count == 8u, "FS_DirIndex_Walk visits all 8 inserted entries");

    walk_counter_t wc_stop = { 0, 3 };
    FS_DirIndex_Walk(idx, test_walk_cb, &wc_stop);
    CHECK(wc_stop.count == 3u, "FS_DirIndex_Walk honors early-stop callback");

    FS_DirIndex_Destroy(idx);
}

static void test_vfs_growth_and_collisions(const char *test_executable)
{
    CHECK(!FS_DirIndex_Create(UINT32_MAX), "reject unsupported table sizes before allocating");
    fs_dir_index_t *idx = FS_DirIndex_Create(64);
    CHECK(idx != NULL, "create small index");
    if (!idx)
        return;

    /* These two keys have equal low 32 bits of FNV-1a, including when
       identical suffixes are appended. Both tables must compare key bytes. */
    CHECK(FS_DirIndex_Insert(idx, "maps/11f5yb9.bsp") &&
          FS_DirIndex_Insert(idx, "maps/0cub0pw.bsp") &&
          FS_DirIndex_Insert(idx, "maps/11f5yb9.ent"), "insert colliding paths");
    CHECK(FS_DirIndex_Insert(idx, "models.v2/crate"), "a directory dot is not an extension");
    for (unsigned i = 0; i < 2048; ++i) {
        char path[64];
        snprintf(path, sizeof(path), "Textures/Map%04u/wall.v2.dds", i);
        CHECK(FS_DirIndex_Insert(idx, path) && FS_DirIndex_Insert(idx, path),
              "duplicate inserts succeed across table and pool growth");
    }
    CHECK(FS_DirIndex_Count(idx) == 2052 &&
          FS_DirIndex_Contains(idx, "maps/0cub0pw.bsp") &&
          !FS_DirIndex_Contains(idx, "maps/0cub0pw.ent") &&
          FS_DirIndex_QueryStemExts(idx, "maps/0cub0pw") == FS_EXT_BIT_BSP &&
          FS_DirIndex_QueryStemExts(idx, "maps/11f5yb9") == (FS_EXT_BIT_BSP | FS_EXT_BIT_ENT),
          "hash collisions keep distinct paths and extension masks after rehash");
    CHECK(FS_DirIndex_QueryStemExts(idx, "textures/map0000/wall.v2") == FS_EXT_BIT_DDS &&
          FS_DirIndex_QueryStemExts(idx, "textures/map2047/wall.v2") == FS_EXT_BIT_DDS &&
          !(FS_DirIndex_AllExtMask(idx) & FS_EXT_BIT_OTHER), "dotted stems retain their extensions");

    const char *key = "maps/11f5yb9.bsp";
    size_t len = strlen(key);
    uint64_t hash = FS_DirIndex_HashPreNormalized(key, len);
    CHECK(!FS_DirIndex_ContainsPrehashed(idx, key, len + 65536u, hash),
          "oversize prehashed lengths cannot alias short path lengths");
    key = "maps/11f5yb9";
    len = strlen(key);
    hash = FS_DirIndex_HashPreNormalized(key, len);
    CHECK(!FS_DirIndex_QueryStemExtsPrehashed(idx, key, len + 65536u, hash),
          "oversize prehashed lengths cannot alias short stem lengths");
    walk_counter_t counter = { 0 };
    FS_DirIndex_Walk(idx, test_walk_cb, &counter);
    CHECK(counter.count == 2052, "walk each unique path once after growth");
    CHECK(!FS_DirIndex_ScanDirectory(idx, "", 1) && !FS_DirIndex_IsValid(idx) &&
          FS_DirIndex_AllExtMask(idx) == UINT32_MAX, "failed rescan cannot expose stale negatives");
    FS_DirIndex_Clear(idx);
    CHECK(FS_DirIndex_Insert(idx, "new.wav"), "reuse cleared index");
    counter.count = 0;
    FS_DirIndex_Walk(idx, test_walk_cb, &counter);
    CHECK(counter.count == 1 && FS_DirIndex_AllExtMask(idx) == FS_EXT_BIT_WAV,
          "clearing a grown index purges all old paths");
    CHECK(!FS_DirIndex_ScanDirectory(idx, test_executable, 0) && !FS_DirIndex_IsValid(idx),
          "a regular file cannot be indexed as an empty directory");
    FS_DirIndex_Destroy(idx);
}

static void test_md5_fast_parsers_and_loader(void)
{
    /* Fast float parser parity */
    const char *s = "  -0.125 42.5 +1.5e-3 -2.25E+2 0 .75  ";
    const float expected[6] = { -0.125f, 42.5f, 1.5e-3f, -225.0f, 0.0f, 0.75f };
    for (int i = 0; i < 6; i++) {
        float v = 0.0f;
        CHECK(R_MD5_ParseFloatFast(&s, &v), "R_MD5_ParseFloatFast parses valid float");
        CHECK(fabsf(v - expected[i]) <= 1e-5f * (1.0f + fabsf(expected[i])),
              "R_MD5_ParseFloatFast matches expected float value");
    }
    const char *bad_f = "notanumber";
    float fv = 0.0f;
    CHECK(!R_MD5_ParseFloatFast(&bad_f, &fv), "R_MD5_ParseFloatFast rejects non-number");

    /* Fast uint / int parsers with bounds */
    const char *su = " 0 123 999 ";
    uint32_t uv = 0;
    CHECK(R_MD5_ParseUintFast(&su, 0, 1000, &uv) && uv == 0u, "ParseUintFast 0");
    CHECK(R_MD5_ParseUintFast(&su, 0, 1000, &uv) && uv == 123u, "ParseUintFast 123");
    CHECK(!R_MD5_ParseUintFast(&su, 0, 500, &uv), "ParseUintFast rejects > max");

    const char *si = " -1 7 ";
    int32_t iv = 0;
    CHECK(R_MD5_ParseIntFast(&si, -1, 10, &iv) && iv == -1, "ParseIntFast -1");
    CHECK(R_MD5_ParseIntFast(&si, -1, 10, &iv) && iv == 7, "ParseIntFast 7");

    /* Minimal valid MD5 mesh + anim + optional .md5scale */
    static const char *const kTestMesh =
        "MD5Version 10\n"
        "commandline \"\"\n"
        "numJoints 2\n"
        "numMeshes 1\n"
        "joints {\n"
        "  \"root\" -1 ( 0 0 0 ) ( 0 0 0 )\n"
        "  \"tip\" 0 ( 0 0 10 ) ( 0 0 0 )\n"
        "}\n"
        "mesh {\n"
        "  shader \"models/test/skin\"\n"
        "  numverts 3\n"
        "  vert 0 ( 0.0 0.0 ) 0 1\n"
        "  vert 1 ( 1.0 0.0 ) 1 1\n"
        "  vert 2 ( 0.0 1.0 ) 2 1\n"
        "  numtris 1\n"
        "  tri 0 0 1 2\n"
        "  numweights 3\n"
        "  weight 0 0 1.0 ( 0 0 0 )\n"
        "  weight 1 0 1.0 ( 16 0 0 )\n"
        "  weight 2 1 1.0 ( 0 16 0 )\n"
        "}\n";

    static const char *const kTestAnim =
        "MD5Version 10\n"
        "commandline \"\"\n"
        "numFrames 2\n"
        "numJoints 2\n"
        "frameRate 24\n"
        "numAnimatedComponents 1\n"
        "hierarchy {\n"
        "  \"root\" -1 0 0\n"
        "  \"tip\" 0 4 0\n"
        "}\n"
        "bounds {\n"
        "  ( 0 0 0 ) ( 16 16 10 )\n"
        "  ( 0 0 0 ) ( 16 16 12 )\n"
        "}\n"
        "baseframe {\n"
        "  ( 0 0 0 ) ( 0 0 0 )\n"
        "  ( 0 0 10 ) ( 0 0 0 )\n"
        "}\n"
        "frame 0 {\n"
        "  10.0\n"
        "}\n"
        "frame 1 {\n"
        "  12.0\n"
        "}\n";

    static const char *const kTestScale =
        "{\"tip\":{\"0\":1.5,\"1\":1.5}}\n";

    r_md5_parse_opts_t opts = {
        .max_verts = 65535u,
        .max_indices = 65535u * 3u,
        .max_weights = 8192u,
        .max_frames = 1024u,
        .subdiv_level = 0,
        .subdiv_crease_deg = 0.0f,
        .q1_split_player_weapons = false,
    };
    r_md5_parsed_t parsed;
    char err[256] = { 0 };
    CHECK(R_MD5_Parse(kTestMesh, kTestAnim, kTestScale, strlen(kTestScale), &opts, &parsed, err, sizeof(err)),
          "R_MD5_Parse succeeds on synthetic mesh+anim+scale");
    CHECK(parsed.num_meshes == 1u && parsed.num_joints == 2u && parsed.num_frames == 2u,
          "R_MD5_Parse counts match 1 mesh, 2 joints, 2 frames");
    if (parsed.num_meshes == 1u && parsed.meshes && parsed.skeleton_frames) {
        const r_md5_mesh_t *m = &parsed.meshes[0];
        CHECK(m->num_verts == 3u && m->num_indices == 3u && m->num_weights == 3u,
              "R_MD5_Parse mesh counts match");
        float nlen0 = VectorLength(m->vertices[0].normal);
        CHECK(fabsf(nlen0 - 1.0f) < 1e-3f, "R_MD5_Parse computed unit bind-pose normal");
        /* Frame 1 tip joint z animated to 12.0 and scaled to 1.5 by .md5scale */
        const r_md5_joint_t *tip_f1 = &parsed.skeleton_frames[1 * parsed.num_joints + 1];
        CHECK(fabsf(tip_f1->pos[2] - 12.0f) < 1e-4f, "R_MD5_Parse animated joint z component");
        CHECK(fabsf(tip_f1->scale - 1.5f) < 1e-4f, "R_MD5_Parse applied .md5scale override");
    }
    R_MD5_FreeParsed(&parsed);

    /* Corrupt MD5 rejection */
    CHECK(!R_MD5_Parse("MD5Version 99\n", kTestAnim, NULL, 0, &opts, &parsed, err, sizeof(err)),
          "R_MD5_Parse rejects unsupported MD5Version");
}

static void test_md2_meta_and_bounds(void)
{
    /* Construct minimal valid IDP2 v8 binary with 2 skins, 2 frames, 3 verts */
    const uint32_t num_skins = 2;
    const uint32_t num_verts = 3;
    const uint32_t num_frames = 2;
    const uint32_t ofs_skins = (uint32_t)sizeof(dmd2header_t);
    const uint32_t framesize = (uint32_t)(offsetof(dmd2frame_t, verts) + num_verts * sizeof(dmd2trivertx_t));
    const uint32_t ofs_frames = ofs_skins + num_skins * MD2_MAX_SKINNAME;
    const uint32_t ofs_end = ofs_frames + num_frames * framesize;

    byte *buf = (byte *)calloc(1, ofs_end);
    CHECK(buf != NULL, "alloc synthetic MD2 buffer");

    dmd2header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.ident = LittleLong(MD2_IDENT);
    hdr.version = LittleLong(MD2_VERSION);
    hdr.skinwidth = LittleLong(64);
    hdr.skinheight = LittleLong(64);
    hdr.framesize = LittleLong(framesize);
    hdr.num_skins = LittleLong(num_skins);
    hdr.num_xyz = LittleLong(num_verts);
    hdr.num_st = LittleLong(3);
    hdr.num_tris = LittleLong(1);
    hdr.num_frames = LittleLong(num_frames);
    hdr.ofs_skins = LittleLong(ofs_skins);
    hdr.ofs_st = LittleLong(ofs_frames);
    hdr.ofs_tris = LittleLong(ofs_frames);
    hdr.ofs_frames = LittleLong(ofs_frames);
    hdr.ofs_end = LittleLong(ofs_end);
    memcpy(buf, &hdr, sizeof(hdr));

    memcpy(buf + ofs_skins, "models/test/skin0.pcx", 22);
    memcpy(buf + ofs_skins + MD2_MAX_SKINNAME, "models/test/skin1.pcx", 22);

    for (uint32_t f = 0; f < num_frames; f++) {
        dmd2frame_t *fr = (dmd2frame_t *)(buf + ofs_frames + f * framesize);
        fr->scale[0] = LittleFloat(0.5f);
        fr->scale[1] = LittleFloat(0.5f);
        fr->scale[2] = LittleFloat(1.0f);
        fr->translate[0] = LittleFloat(-10.0f);
        fr->translate[1] = LittleFloat(-10.0f);
        fr->translate[2] = LittleFloat((float)f * 2.0f);
        fr->verts[0].v[0] = 0;  fr->verts[0].v[1] = 0;  fr->verts[0].v[2] = 0;
        fr->verts[1].v[0] = 40; fr->verts[1].v[1] = 0;  fr->verts[1].v[2] = 0;
        fr->verts[2].v[0] = 0;  fr->verts[2].v[1] = 40; fr->verts[2].v[2] = 20;
    }

    r_md2_meta_t meta;
    CHECK(R_MD2_ParseMetaAndBounds(buf, ofs_end, &meta), "R_MD2_ParseMetaAndBounds parses valid MD2");
    CHECK(meta.num_skins == 2u && meta.num_frames == 2u, "MD2 meta skin/frame counts match");
    if (meta.skin_names && meta.frames && meta.num_skins == 2u && meta.num_frames == 2u) {
        CHECK(strcmp(meta.skin_names[0], "models/test/skin0.pcx") == 0 &&
              strcmp(meta.skin_names[1], "models/test/skin1.pcx") == 0,
              "MD2 meta skin names match");
        CHECK(fabsf(meta.frames[0].bounds[0][0] - (-10.0f)) < 1e-4f &&
              fabsf(meta.frames[0].bounds[1][0] - 10.0f) < 1e-4f &&
              fabsf(meta.frames[1].bounds[1][2] - 22.0f) < 1e-4f &&
              meta.frames[0].radius > 10.0f,
              "MD2 meta bounds and radius match");
    }
    R_MD2_FreeMeta(&meta);

    /* Reject truncated / bad magic */
    CHECK(!R_MD2_ParseMetaAndBounds(buf, 16, &meta), "R_MD2_ParseMetaAndBounds rejects truncated header");
    buf[0] ^= 0xffu;
    CHECK(!R_MD2_ParseMetaAndBounds(buf, ofs_end, &meta), "R_MD2_ParseMetaAndBounds rejects bad ident");
    free(buf);
}

static void test_load_profiler_map_lights(void)
{
    R_LoadPerf_BeginMap("ml_test", "gl");
    R_LoadPerf_AddStageUsec(LOAD_STAGE_MAP_LIGHTS, 1234ULL);
    R_LoadPerf_EndMap();

    r_load_perf_report_t rep;
    R_LoadPerf_GetLastReport(&rep);
    CHECK(rep.stage_calls[LOAD_STAGE_MAP_LIGHTS] == 1u &&
          rep.stage_us[LOAD_STAGE_MAP_LIGHTS] == 1234ULL,
          "LOAD_STAGE_MAP_LIGHTS counter and duration recorded");

    char json[1024];
    R_LoadPerf_FormatJson(&rep, json, sizeof(json));
    CHECK(strstr(json, "\"map_lights\":") != NULL,
          "R_LoadPerf_FormatJson includes map_lights stage");
}

static void test_round5_ktx2_bc7_and_md5_bounds(void)
{
    /* 1. R_DecodeCompressedToRGBA must reject truncated buffers, OOB offsets, and unknown formats */
    byte block16[16];
    memset(block16, 0, sizeof(block16));
    /* Mode 6 BC7 block (bit 6 set = 0x40): solid color endpoints with distinct RGB/A */
    block16[0] = 0x40u;
    block16[1] = 0xAAu;
    block16[2] = 0x55u;
    block16[3] = 0xCCu;
    block16[4] = 0x33u;
    block16[5] = 0xF0u;

    r_compressed_image_t img;
    memset(&img, 0, sizeof(img));
    img.format = R_TEX_FMT_BC7;
    img.width = 4;
    img.height = 4;
    img.mip_count = 1;
    img.data = block16;
    img.data_size = 8; /* truncated (< 16 bytes for 1 BC7 block) */
    img.mips[0].width = 4;
    img.mips[0].height = 4;
    img.mips[0].offset = 0;
    img.mips[0].size = 8;

    byte *rgba = NULL;
    bool has_alpha = false;
    CHECK(R_DecodeCompressedToRGBA(&img, &rgba, &has_alpha, malloc) < 0 && rgba == NULL,
          "R_DecodeCompressedToRGBA rejects truncated BC7 payload");

    img.data_size = 16;
    img.mips[0].offset = 20; /* offset beyond data_size */
    img.mips[0].size = 16;
    CHECK(R_DecodeCompressedToRGBA(&img, &rgba, &has_alpha, malloc) < 0 && rgba == NULL,
          "R_DecodeCompressedToRGBA rejects out-of-bounds mip offset");

    img.mips[0].offset = 0;
    img.format = R_TEX_FMT_UNKNOWN;
    CHECK(R_DecodeCompressedToRGBA(&img, &rgba, &has_alpha, malloc) < 0 && rgba == NULL,
          "R_DecodeCompressedToRGBA rejects unknown format without leaking");

    /* Valid BC7 decode must match R_DDS_DecodeBC7Block exactly */
    img.format = R_TEX_FMT_BC7;
    CHECK(R_DecodeCompressedToRGBA(&img, &rgba, &has_alpha, malloc) == Q_ERR_SUCCESS && rgba != NULL,
          "R_DecodeCompressedToRGBA decodes valid BC7 block");
    if (rgba) {
        uint8_t ref_blk[16][4];
        bool ref_alpha = false;
        R_DDS_DecodeBC7Block(block16, ref_blk, &ref_alpha);
        CHECK(memcmp(rgba, ref_blk, sizeof(ref_blk)) == 0 && has_alpha == ref_alpha,
              "KTX2 BC7 software decode matches Khronos R_DDS_DecodeBC7Block exactly");
        free(rgba);
        rgba = NULL;
    }

    /* 2. R_MD5_Parse duplicate triangle index leaves remaining slot zero-initialized (calloc) */
    static const char *const kDupTriMesh =
        "MD5Version 10\n"
        "commandline \"\"\n"
        "numJoints 1\n"
        "numMeshes 1\n"
        "joints {\n"
        "  \"root\" -1 ( 0 0 0 ) ( 0 0 0 )\n"
        "}\n"
        "mesh {\n"
        "  shader \"test\"\n"
        "  numverts 3\n"
        "  vert 0 ( 0 0 ) 0 1\n"
        "  vert 1 ( 1 0 ) 1 1\n"
        "  vert 2 ( 0 1 ) 2 1\n"
        "  numtris 2\n"
        "  tri 0 0 1 2\n"
        "  tri 0 0 1 2\n"
        "  numweights 3\n"
        "  weight 0 0 1.0 ( 0 0 0 )\n"
        "  weight 1 0 1.0 ( 8 0 0 )\n"
        "  weight 2 0 1.0 ( 0 8 0 )\n"
        "}\n";
    static const char *const kDupTriAnim =
        "MD5Version 10\n"
        "commandline \"\"\n"
        "numFrames 1\n"
        "numJoints 1\n"
        "frameRate 24\n"
        "numAnimatedComponents 0\n"
        "hierarchy {\n"
        "  \"root\" -1 0 0\n"
        "}\n"
        "bounds {\n"
        "  ( 0 0 0 ) ( 8 8 1 )\n"
        "}\n"
        "baseframe {\n"
        "  ( 0 0 0 ) ( 0 0 0 )\n"
        "}\n"
        "frame 0 {\n"
        "}\n";
    r_md5_parse_opts_t opts = {
        .max_verts = 65535u, .max_indices = 65535u * 3u,
        .max_weights = 8192u, .max_frames = 1024u,
    };
    r_md5_parsed_t parsed;
    char err[128] = { 0 };
    CHECK(R_MD5_Parse(kDupTriMesh, kDupTriAnim, NULL, 0, &opts, &parsed, err, sizeof(err)),
          "R_MD5_Parse handles duplicate tri index safely via calloc");
    if (parsed.num_meshes == 1u && parsed.meshes && parsed.meshes[0].indices) {
        CHECK(parsed.meshes[0].num_indices == 6u &&
              parsed.meshes[0].indices[3] == 0u &&
              parsed.meshes[0].indices[4] == 0u &&
              parsed.meshes[0].indices[5] == 0u,
              "Unwritten duplicate MD5 triangle slot stays safely zero-initialized");
    }
    R_MD5_FreeParsed(&parsed);
}

int main(int argc, char **argv)
{
    test_vfs_dir_index();
    test_vfs_dir_index_r2();
    test_vfs_growth_and_collisions(argc ? argv[0] : NULL);
    test_ktx2_valid_and_corrupt();
    test_cross_map_lru_retention();
    test_concurrent_decompression_determinism();
    test_load_profiler_lockfree_atomics();
    test_load_profiler_map_lights();
    test_blue_noise_baked_table();
    test_md5_fast_parsers_and_loader();
    test_md2_meta_and_bounds();
    test_round5_ktx2_bc7_and_md5_bounds();

    if (g_failures) {
        fprintf(stderr, "perf_loading_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("perf_loading_tests: ALL PASSED\n");
    return 0;
}
