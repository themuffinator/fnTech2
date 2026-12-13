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
 * Clean-room unit tests for Soldier of Fortune (2000) asset codecs,
 * IBSP v46 surface flag normalization, GHOUL .ghb baking, Raven .m32 v4,
 * .adp IMA ADPCM, .ifl, pics/sky/*.txt, .fnt, .rof, and .sp Strip packages.
 */

#include "format/sof.h"
#include "common/error.h"
#include "common/files.h"
#include "common/zone.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Minimal engine stubs for standalone unit testing */
void *Z_Malloc(size_t size) { return malloc(size ? size : 1); }
void *Z_Mallocz(size_t size) { return calloc(1, size ? size : 1); }
void *Z_TagMalloc(size_t size, memtag_t tag) { (void)tag; return malloc(size ? size : 1); }
void *Z_TagMallocz(size_t size, memtag_t tag) { (void)tag; return calloc(1, size ? size : 1); }
void Z_Free(void *ptr) { free(ptr); }

int FS_LoadFileEx(const char *path, void **buf, unsigned flags, memtag_t tag)
{
    (void)path;
    (void)flags;
    (void)tag;
    if (buf)
        *buf = NULL;
    return Q_ERR(ENOENT);
}

void **FS_ListFiles(const char *path, const char *filter, unsigned flags, int *count_p)
{
    (void)path; (void)filter; (void)flags;
    if (count_p)
        *count_p = 0;
    return NULL;
}

void FS_FreeList(void **list)
{
    (void)list;
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type; (void)fmt;
}

void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code; (void)fmt;
    abort();
}

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_f32(uint8_t *p, float v)
{
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    put_u32(p, bits);
}

static int test_surface_flags_and_materials(void)
{
    uint32_t raw_metal_alpha = (2u << SOF_SURF_MATERIAL_SHIFT) | SOF_SURF_ALPHA_TEXTURE | SURF_WARP;
    CHECK(SoF_MaterialFromSurfFlags(raw_metal_alpha) == 2u);
    CHECK(strcmp(SoF_MaterialName(2u), "metal") == 0);
    CHECK(strcmp(SoF_MaterialName(6u), "snow") == 0);

    uint32_t norm = SoF_NormalizeSurfFlags(raw_metal_alpha);
    CHECK((norm & SURF_ALPHATEST) != 0);
    CHECK((norm & SURF_WARP) != 0);
    /* Material bits in 24..31 must be stripped except translated SURF_ALPHATEST */
    CHECK((norm & (SOF_SURF_MATERIAL_MASK & ~SURF_ALPHATEST)) == 0);
    CHECK((norm & SURF_N64_UV) == 0);

    uint32_t raw_sky_trans = (5u << SOF_SURF_MATERIAL_SHIFT) | SURF_SKY | SURF_TRANS33;
    uint32_t norm2 = SoF_NormalizeSurfFlags(raw_sky_trans);
    CHECK((norm2 & SURF_SKY) != 0);
    CHECK((norm2 & SURF_TRANS33) != 0);
    CHECK((norm2 & SURF_ALPHATEST) == 0);
    return 0;
}

static int test_m32_codec(void)
{
    /* Build a valid 2x2 M32 v4 image (968 B header + 16 B RGBA) */
    uint8_t buf[SOF_M32_HEADER_SIZE + 16];
    memset(buf, 0, sizeof(buf));
    put_u32(buf + 0, SOF_M32_VERSION);
    strcpy((char *)(buf + 4), "textures/test/brick");
    put_u32(buf + 516, 2); /* width[0] */
    put_u32(buf + 580, 2); /* height[0] */
    put_u32(buf + 644, SOF_M32_HEADER_SIZE); /* offsets[0] */
    put_u32(buf + 708, SOF_SURF_ALPHA_TEXTURE); /* flags */

    uint8_t *px = buf + SOF_M32_HEADER_SIZE;
    px[0] = 255; px[1] = 10; px[2] = 20; px[3] = 255;
    px[4] = 30;  px[5] = 40; px[6] = 50; px[7] = 128;
    px[8] = 60;  px[9] = 70; px[10] = 80; px[11] = 0;
    px[12] = 90; px[13] = 100; px[14] = 110; px[15] = 255;

    int w = 0, h = 0;
    CHECK(SoF_ReadM32Dimensions(buf, sizeof(buf), &w, &h));
    CHECK(w == 2 && h == 2);

    byte *rgba = NULL;
    sof_m32_info_t info;
    CHECK(SoF_DecodeM32(buf, sizeof(buf), &rgba, &info) == Q_ERR_SUCCESS);
    CHECK(rgba != NULL && info.width == 2 && info.height == 2);
    CHECK(info.flags == SOF_SURF_ALPHA_TEXTURE && info.has_alpha);
    CHECK(rgba[0] == 255 && rgba[3] == 255);
    CHECK(rgba[4] == 30 && rgba[7] == 128);
    CHECK(rgba[11] == 0);
    Z_Free(rgba);

    /* Reject wrong version */
    put_u32(buf + 0, 99);
    CHECK(SoF_DecodeM32(buf, sizeof(buf), &rgba, &info) < 0);

    /* Reject truncated payload */
    put_u32(buf + 0, SOF_M32_VERSION);
    CHECK(SoF_DecodeM32(buf, SOF_M32_HEADER_SIZE + 8, &rgba, &info) < 0);

    /* Reject oversized dimensions */
    put_u32(buf + 516, 16384);
    CHECK(SoF_DecodeM32(buf, sizeof(buf), &rgba, &info) < 0);
    return 0;
}

static int test_ifl_and_sky_scripts(void)
{
    const char *ifl = "// comment\n\nneon_01.m32\nneon_02.m32\n";
    char first[128];
    CHECK(SoF_ResolveIFLFirstFrame(ifl, strlen(ifl), "textures/nyc", first, sizeof(first)));
    CHECK(strcmp(first, "textures/nyc/neon_01.m32") == 0);
    CHECK(!SoF_ResolveIFLFirstFrame("   \n// only comment\n", 18, "textures/nyc", first, sizeof(first)));

    const char *sky_txt =
        "textures/sky/ny_rt\r\n"
        "textures/sky/ny_bk\r\n"
        "textures/sky/ny_lf\r\n"
        "textures/sky/ny_ft\r\n"
        "textures/sky/ny_up\r\n"
        "none\r\n";
    sof_sky_script_t sky;
    CHECK(SoF_ParseSkyScript(sky_txt, strlen(sky_txt), &sky));
    CHECK(sky.valid);
    CHECK(strcmp(sky.faces[0], "textures/sky/ny_rt") == 0);
    CHECK(strcmp(sky.faces[4], "textures/sky/ny_up") == 0);
    CHECK(sky.faces[5][0] == '\0'); /* "none" cleared */

    /* Reject incomplete sky script */
    CHECK(!SoF_ParseSkyScript("a\nb\nc\n", 6, &sky));
    return 0;
}

static int test_adp_codec(void)
{
    /* 22050 Hz + 8 ADPCM bytes => 16 PCM16 mono samples */
    uint8_t adp[4 + 8];
    put_u32(adp, 22050);
    adp[4]  = 0x25;
    adp[5]  = 0x7A;
    adp[6]  = 0x13;
    adp[7]  = 0x8F;
    adp[8]  = 0x04;
    adp[9]  = 0xC1;
    adp[10] = 0x36;
    adp[11] = 0x92;

    int16_t *pcm = NULL;
    int samples = 0;
    int rate = 0;
    CHECK(SoF_DecodeADP(adp, sizeof(adp), &rate, &samples, &pcm) == Q_ERR_SUCCESS);
    CHECK(pcm != NULL && rate == 22050 && samples == 16);
    int nonzero = 0;
    for (int i = 0; i < samples; i++) {
        if (pcm[i] != 0)
            nonzero++;
    }
    CHECK(nonzero >= 8);
    Z_Free(pcm);

    /* Reject bad sample rate and empty stream */
    put_u32(adp, 0);
    CHECK(SoF_DecodeADP(adp, sizeof(adp), &rate, &samples, &pcm) < 0);
    put_u32(adp, 22050);
    CHECK(SoF_DecodeADP(adp, 4, &rate, &samples, &pcm) < 0);
    return 0;
}

static int test_fnt_roff_strip(void)
{
    /* .fnt (6272 B = 224 glyphs * 28 B) */
    uint8_t fnt_buf[SOF_FNT_FILE_SIZE];
    memset(fnt_buf, 0, sizeof(fnt_buf));
    uint8_t *gA = fnt_buf + (65 - 32) * 28;
    put_f32(gA + 0, 0.25f);
    put_f32(gA + 4, 0.125f);
    put_f32(gA + 8, 0.3125f);
    put_f32(gA + 12, 0.25f);
    put_u32(gA + 16, 12);
    put_u32(gA + 20, 16);
    put_u32(gA + 24, 1);

    sof_font_t fnt;
    CHECK(SoF_ParseFNT(fnt_buf, sizeof(fnt_buf), &fnt) == Q_ERR_SUCCESS);
    CHECK(fnt.valid && fnt.glyphs[33].width == 12 && fnt.glyphs[33].height == 16);
    CHECK(fabsf(fnt.glyphs[33].u1 - 0.25f) < 1e-5f);
    CHECK(SoF_ParseFNT(fnt_buf, 100, &fnt) < 0);

    /* .rof ROFF v1 (16 B header + 2 * 24 B frames) */
    uint8_t rof_buf[16 + 48];
    memset(rof_buf, 0, sizeof(rof_buf));
    memcpy(rof_buf, "ROFF", 4);
    put_u32(rof_buf + 4, SOF_ROFF_VERSION);
    put_f32(rof_buf + 8, 16.0f);
    put_u32(rof_buf + 12, 2);
    put_f32(rof_buf + 16, 1.5f);
    put_f32(rof_buf + 20, -2.0f);
    put_f32(rof_buf + 24, 3.25f);
    put_f32(rof_buf + 28, 0.0f);
    put_f32(rof_buf + 32, 90.0f);
    put_f32(rof_buf + 36, 0.0f);

    sof_roff_t roff;
    CHECK(SoF_ParseROFF(rof_buf, sizeof(rof_buf), &roff) == Q_ERR_SUCCESS);
    CHECK(roff.num_frames == 2);
    CHECK(fabsf(roff.frames[0].origin_delta[0] - 1.5f) < 1e-5f);
    CHECK(fabsf(roff.frames[0].angle_delta[1] - 90.0f) < 1e-5f);
    SoF_FreeROFF(&roff);
    CHECK(SoF_ParseROFF(rof_buf, 12, &roff) < 0);

    /* .sp Strip Package */
    const char *sp_txt =
        "VERSION 1\n"
        "CONFIG W_STRING\n"
        "ID 42\n"
        "REFERENCE TSR1\n"
        "DESCRIPTION \"Subway\"\n"
        "COUNT 2\n"
        "INDEX 0\n"
        "{\n"
        "   REFERENCE OBJECTIVE_1\n"
        "   TEXT_LANGUAGE1 \"Stop the terrorists in the subway.\"\n"
        "}\n"
        "INDEX 1\n"
        "{\n"
        "   REFERENCE OBJECTIVE_2\n"
        "   TEXT_LANGUAGE1 \"Rescue the hostages.\"\n"
        "}\n";
    sof_strip_pkg_t pkg;
    CHECK(SoF_ParseStripPackage(sp_txt, strlen(sp_txt), &pkg) == Q_ERR_SUCCESS);
    CHECK(pkg.id == 42 && strcmp(pkg.reference, "TSR1") == 0);
    CHECK(pkg.count == 2);
    const char *s0 = SoF_LookupStripString(&pkg, "OBJECTIVE_1");
    CHECK(s0 != NULL && strstr(s0, "subway") != NULL);
    const char *s1 = SoF_LookupStripString(&pkg, "OBJECTIVE_2");
    CHECK(s1 != NULL && strstr(s1, "hostages") != NULL);
    CHECK(SoF_LookupStripString(&pkg, "MISSING") == NULL);
    SoF_FreeStripPackage(&pkg);
    return 0;
}

static int test_ghb_compressed_and_malformed(void)
{
    /* Layout-only / header-bounded GHB with valid Section 1 bounds before SOF_GHB_TAG_DUMMIES */
    uint8_t comp[256];
    memset(comp, 0, sizeof(comp));
    size_t cpos = 28;
    /* 24-byte model bounding box immediately preceding SOF_GHB_TAG_DUMMIES */
    put_f32(comp + cpos, -8.0f); cpos += 4;
    put_f32(comp + cpos, -8.0f); cpos += 4;
    put_f32(comp + cpos, 0.0f);  cpos += 4;
    put_f32(comp + cpos, 8.0f);  cpos += 4;
    put_f32(comp + cpos, 8.0f);  cpos += 4;
    put_f32(comp + cpos, 48.0f); cpos += 4;
    put_u32(comp + cpos, SOF_GHB_TAG_DUMMIES); cpos += 4;
    put_u32(comp + cpos, SOF_GHB_TAG_END); cpos += 4;
    uint32_t cs2_ofs = (uint32_t)cpos;
    uint32_t cs2_len = 64;
    put_u32(comp + 0, SOF_GHB_MAGIC);
    put_u32(comp + 4, cs2_ofs);
    put_u32(comp + 8, cs2_len);

    CHECK(SoF_IsGHBBuffer(comp, cs2_ofs + cs2_len));

    sof_baked_ghb_t baked;
    CHECK(SoF_BakeGHB(comp, cs2_ofs + cs2_len, "ghoul/enemy/grunt.ghb", &baked) == Q_ERR_SUCCESS);
    CHECK(baked.num_meshes == 1);
    CHECK(baked.meshes[0].num_verts == 24 && baked.meshes[0].num_indices == 36);
    CHECK(baked.maxs[2] >= 47.9f);
    SoF_FreeBakedGHB(&baked);

    /* Reject bad magic and truncated GHB */
    put_u32(comp + 0, 0xDEADBEEFu);
    CHECK(!SoF_IsGHBBuffer(comp, cs2_ofs + cs2_len));
    CHECK(SoF_BakeGHB(comp, cs2_ofs + cs2_len, "bad.ghb", &baked) < 0);
    put_u32(comp + 0, SOF_GHB_MAGIC);
    CHECK(SoF_BakeGHB(comp, 8, "trunc.ghb", &baked) < 0);
    return 0;
}

int main(void)
{
    if (test_surface_flags_and_materials() != 0) return 1;
    if (test_m32_codec() != 0) return 1;
    if (test_ifl_and_sky_scripts() != 0) return 1;
    if (test_adp_codec() != 0) return 1;
    if (test_fnt_roff_strip() != 0) return 1;
    if (test_ghb_compressed_and_malformed() != 0) return 1;

    printf("sof_compat_tests: PASS (IBSP v46 flags, M32 v4, IFL, sky scripts, ADP IMA ADPCM, FNT, ROFF, Strip, GHB)\n");
    return 0;
}
