/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "common/sidecar_pkg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(USE_ZLIB) && USE_ZLIB
#include <zlib.h>
#endif

static int g_failures = 0;

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        g_failures++; \
    } \
} while (0)

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

typedef struct {
    const char *name;
    const char *payload;
    bool        corrupt_crc;
    bool        is_symlink;
} test_zip_entry_t;

static bool write_stored_zip(const char *path, const test_zip_entry_t *entries, size_t count)
{
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return false;

    uint32_t offsets[16] = { 0 };
    uint32_t crcs[16] = { 0 };

    for (size_t i = 0; i < count && i < 16; i++) {
        offsets[i] = (uint32_t)ftell(fp);
        size_t nlen = strlen(entries[i].name);
        size_t plen = strlen(entries[i].payload);
        uint32_t crc = 0;
#if defined(USE_ZLIB) && USE_ZLIB
        crc = (uint32_t)crc32(0L, (const Bytef *)entries[i].payload, (uInt)plen);
#endif
        if (entries[i].corrupt_crc)
            crc ^= 0xDEADBEEFu;
        crcs[i] = crc;

        uint8_t lfh[30];
        memset(lfh, 0, sizeof(lfh));
        wr_le32(lfh + 0, 0x04034b50u);
        wr_le16(lfh + 4, 20u);
        wr_le16(lfh + 8, 0u); /* stored */
        wr_le32(lfh + 14, crc);
        wr_le32(lfh + 18, (uint32_t)plen);
        wr_le32(lfh + 22, (uint32_t)plen);
        wr_le16(lfh + 26, (uint16_t)nlen);
        fwrite(lfh, 1, sizeof(lfh), fp);
        fwrite(entries[i].name, 1, nlen, fp);
        fwrite(entries[i].payload, 1, plen, fp);
    }

    uint32_t cd_start = (uint32_t)ftell(fp);
    for (size_t i = 0; i < count && i < 16; i++) {
        size_t nlen = strlen(entries[i].name);
        size_t plen = strlen(entries[i].payload);
        uint8_t cdh[46];
        memset(cdh, 0, sizeof(cdh));
        wr_le32(cdh + 0, 0x02014b50u);
        wr_le16(cdh + 4, (3u << 8) | 20u);
        wr_le16(cdh + 6, 20u);
        wr_le16(cdh + 10, 0u);
        wr_le32(cdh + 16, crcs[i]);
        wr_le32(cdh + 20, (uint32_t)plen);
        wr_le32(cdh + 24, (uint32_t)plen);
        wr_le16(cdh + 28, (uint16_t)nlen);
        uint32_t mode = entries[i].is_symlink ? 0120777u : 0100644u;
        wr_le32(cdh + 38, mode << 16);
        wr_le32(cdh + 42, offsets[i]);
        fwrite(cdh, 1, sizeof(cdh), fp);
        fwrite(entries[i].name, 1, nlen, fp);
    }
    uint32_t cd_end = (uint32_t)ftell(fp);

    uint8_t eocd[22];
    memset(eocd, 0, sizeof(eocd));
    wr_le32(eocd + 0, 0x06054b50u);
    wr_le16(eocd + 8, (uint16_t)count);
    wr_le16(eocd + 10, (uint16_t)count);
    wr_le32(eocd + 12, cd_end - cd_start);
    wr_le32(eocd + 16, cd_start);
    fwrite(eocd, 1, sizeof(eocd), fp);
    fclose(fp);
    return true;
}

static void test_validators(void)
{
    char prof[64], gamedir[64], qpath[256];

    CHECK(FS_SidecarPkg_IsCanonicalProfile("q1"));
    CHECK(FS_SidecarPkg_IsCanonicalProfile("q2re"));
    CHECK(FS_SidecarPkg_IsCanonicalProfile("hw"));
    CHECK(FS_SidecarPkg_IsCanonicalProfile("ufoai"));
    CHECK(!FS_SidecarPkg_IsCanonicalProfile("quake2"));
    CHECK(!FS_SidecarPkg_IsCanonicalProfile("rerelease"));
    CHECK(!FS_SidecarPkg_IsCanonicalProfile(""));

    /* Allowed engine-owned sidecar paths */
    CHECK(FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/maps/base1.azb",
                                           prof, sizeof(prof), gamedir, sizeof(gamedir), qpath, sizeof(qpath)));
    CHECK(strcmp(prof, "q2") == 0);
    CHECK(strcmp(gamedir, "baseq2") == 0);
    CHECK(strcmp(qpath, "maps/base1.azb") == 0);

    CHECK(FS_SidecarPkg_ValidateMemberName("games/q2re/baseq2/maps/base1.lights.json", NULL, 0, NULL, 0, NULL, 0));
    CHECK(FS_SidecarPkg_ValidateMemberName("games/q1/id1/maps/e1m1.fog", NULL, 0, NULL, 0, NULL, 0));
    CHECK(FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/maps/jug13@7ed4.ent", NULL, 0, NULL, 0, NULL, 0));
    CHECK(FS_SidecarPkg_ValidateMemberName("games/q1re/id1/captions/q1re.json", NULL, 0, NULL, 0, NULL, 0));
    CHECK(FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/hud/fntech2-hud.json", NULL, 0, NULL, 0, NULL, 0));
    CHECK(FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/fntech2-hud.json", NULL, 0, NULL, 0, NULL, 0));

    /* Disallowed retail, unscoped, unhashed .ent, traversal, drive, and alias paths */
    CHECK(!FS_SidecarPkg_ValidateMemberName("baseq2/maps/base1.azb", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/quake2/baseq2/maps/base1.azb", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/maps/base1.ent", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/maps/base1.bsp", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/pak0.pak", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/gamex86.dll", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2/baseq2/fntech2config.cfg", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2/../q1/id1/maps/e1m1.azb", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("games/q2\\baseq2/maps/base1.azb", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("C:/games/q2/baseq2/maps/base1.azb", NULL, 0, NULL, 0, NULL, 0));
    CHECK(!FS_SidecarPkg_ValidateMemberName("/games/q2/baseq2/maps/base1.azb", NULL, 0, NULL, 0, NULL, 0));
}

static void test_archive_isolation_and_crc(void)
{
    const char *good_zip = "sidecar_pkg_test_good.fnz";
    const char *dup_zip = "sidecar_pkg_test_dup.fnz";

    const test_zip_entry_t entries[] = {
        { "games/q2/baseq2/captions/q2.json", "{\"version\":1,\"entries\":{}}", false, false },
        { "games/q2/baseq2/maps/base1.fog", "color 0.4 0.5 0.6\ndensity 0.002\n", false, false },
        { "games/q2/baseq2/maps/corrupt.fog", "density 0.001\n", true, false },
        { "games/q2/baseq2/maps/link.fog", "density 0.001\n", false, true },
        { "games/q2/baseq2/pak0.pak", "retail-forbidden", false, false },
    };
    CHECK(write_stored_zip(good_zip, entries, sizeof(entries) / sizeof(entries[0])));

    void *data = NULL;
    size_t sz = 0;
    char err[128] = { 0 };

    /* Valid lookup in matching profile succeeds */
    CHECK(FS_SidecarPkg_LoadFromArchive(good_zip, "q2", "baseq2", "captions/q2.json",
                                        &data, &sz, err, sizeof(err)));
    CHECK(data != NULL && sz == strlen("{\"version\":1,\"entries\":{}}"));
    CHECK(data && strcmp((const char *)data, "{\"version\":1,\"entries\":{}}") == 0);
    FS_SidecarPkg_Free(data);

    /* Strict cross-profile isolation: q2re cannot see q2's entry */
    CHECK(!FS_SidecarPkg_LoadFromArchive(good_zip, "q2re", "baseq2", "captions/q2.json",
                                         &data, &sz, err, sizeof(err)));
    CHECK(data == NULL);

    /* Symlink entry is ignored/rejected */
    CHECK(!FS_SidecarPkg_LoadFromArchive(good_zip, "q2", "baseq2", "maps/link.fog",
                                         &data, &sz, err, sizeof(err)));

    /* Non-sidecar retail entry is never exposed */
    CHECK(!FS_SidecarPkg_LoadFromArchive(good_zip, "q2", "baseq2", "pak0.pak",
                                         &data, &sz, err, sizeof(err)));

#if defined(USE_ZLIB) && USE_ZLIB
    /* Tampered CRC-32 payload is rejected */
    CHECK(!FS_SidecarPkg_LoadFromArchive(good_zip, "q2", "baseq2", "maps/corrupt.fog",
                                         &data, &sz, err, sizeof(err)));
    CHECK(data == NULL);
#endif

    /* Case-insensitive duplicate keys invalidate the entire archive */
    const test_zip_entry_t dup_entries[] = {
        { "games/q2/baseq2/maps/Base1.fog", "density 0.001\n", false, false },
        { "games/q2/baseq2/maps/base1.fog", "density 0.002\n", false, false },
    };
    CHECK(write_stored_zip(dup_zip, dup_entries, 2));
    CHECK(!FS_SidecarPkg_LoadFromArchive(dup_zip, "q2", "baseq2", "maps/base1.fog",
                                         &data, &sz, err, sizeof(err)));

    remove(good_zip);
    remove(dup_zip);
}

int main(void)
{
    test_validators();
    test_archive_isolation_and_crc();
    if (g_failures == 0) {
        printf("sidecar_pkg_tests: PASS\n");
        return 0;
    }
    fprintf(stderr, "sidecar_pkg_tests: %d failure(s)\n", g_failures);
    return 1;
}
