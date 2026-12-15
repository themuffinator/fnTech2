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
#include "renderer/ktx2.h"
#include "renderer/load_profiler.h"
#include "renderer/tex_lru.h"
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

int main(void)
{
    test_vfs_dir_index();
    test_ktx2_valid_and_corrupt();
    test_cross_map_lru_retention();
    test_concurrent_decompression_determinism();
    test_load_profiler_lockfree_atomics();
    test_blue_noise_baked_table();

    if (g_failures) {
        fprintf(stderr, "perf_loading_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("perf_loading_tests: ALL PASSED\n");
    return 0;
}
