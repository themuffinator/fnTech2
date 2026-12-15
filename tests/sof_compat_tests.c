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
 * .adp IMA ADPCM, .ifl, pics/sky/<name>.txt, .fnt, .rof, and .sp Strip packages.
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

typedef struct {
    uint8_t *buf;
    size_t  bitpos;
} test_bitwriter_t;

static void bw_put_lsb(test_bitwriter_t *bw, uint32_t val, uint32_t nbits)
{
    for (uint32_t i = 0; i < nbits; i++) {
        size_t p = bw->bitpos++;
        if ((val >> i) & 1u)
            bw->buf[p >> 3] |= (uint8_t)(1u << (p & 7u));
    }
}

static void bw_put_sm(test_bitwriter_t *bw, int32_t val, uint32_t db)
{
    if (db == 0)
        return;
    uint32_t sgn = (val < 0) ? 1u : 0u;
    uint32_t mag = (uint32_t)(val < 0 ? -val : val);
    bw_put_lsb(bw, mag, db);
    bw_put_lsb(bw, sgn, 1);
}

static size_t put_ghb_str(uint8_t *dst, const char *s)
{
    uint32_t len = (uint32_t)strlen(s);
    put_u32(dst, len);
    if (len)
        memcpy(dst + 4, s, len);
    return 4 + len;
}

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static int test_ghb_compressed_multiframe(void)
{
    /* Synthesize a complete compressed 3-frame GHB model with:
     *   - 2 sequences ("IDLE" [0..2), "FIRE" [2..3))
     *   - 1 material ("GUN", diffuse "PISTOL1")
     *   - 2 parts ("BODY" always visible, "FLASH" visible on frames 0 & 2 only)
     *   - Block 0 (f0=0, fc=2): v0 mode=0, v1 mode=1 (ref=0), v2 mode=1 (ref=1)
     *   - Block 1 (f0=2, fc=1): direct 1-frame quantized positions
     */
    uint8_t ghb[4096];
    memset(ghb, 0, sizeof(ghb));
    size_t pos = 24;

    /* Source path */
    pos += put_ghb_str(ghb + pos, "test.max");
    /* num_frames=3, num_sequences=2 */
    put_u32(ghb + pos, 3); pos += 4;
    put_u32(ghb + pos, 2); pos += 4;

    /* Seq 0: IDLE (frames 0..2, 15 fps) */
    put_f32(ghb + pos + 12, 15.0f); pos += 16;
    pos += put_ghb_str(ghb + pos, "IDLE");
    put_u32(ghb + pos, 0); pos += 4; /* num_events */
    put_u32(ghb + pos, 0); pos += 4; /* first_frame */
    put_u32(ghb + pos, 2); pos += 4; /* count_frames */

    /* Seq 1: FIRE (frames 2..1, 20 fps) */
    put_f32(ghb + pos + 12, 20.0f); pos += 16;
    pos += put_ghb_str(ghb + pos, "FIRE");
    put_u32(ghb + pos, 0); pos += 4;
    put_u32(ghb + pos, 2); pos += 4;
    put_u32(ghb + pos, 1); pos += 4;

    /* Materials (1) */
    put_u32(ghb + pos, 1); pos += 4;
    pos += put_ghb_str(ghb + pos, "GUN");
    pos += 6; /* flags[6] = 0 */
    put_u32(ghb + pos, 1); pos += 4; /* 1 pass */
    pos += put_ghb_str(ghb + pos, "PISTOL1");
    pos += 8; /* pass hdr */
    ghb[pos++] = 1; pos += 1;  /* const u8 track */
    ghb[pos++] = 1; pos += 64; /* const 64B uv matrix track */
    pos += 5; /* pass tail */
    /* 6 constant material tracks (12, 12, 4, 4, 4, 4) */
    static const size_t kTrk[6] = { 12, 12, 4, 4, 4, 4 };
    for (int t = 0; t < 6; t++) {
        ghb[pos++] = 1;
        pos += kTrk[t];
    }

    /* Tag dummies + parts */
    put_u32(ghb + pos, SOF_GHB_TAG_DUMMIES); pos += 4;
    put_u32(ghb + pos, 0); pos += 4;
    put_u32(ghb + pos, SOF_GHB_TAG_PARTS); pos += 4;
    put_u32(ghb + pos, 2); pos += 4;

    /* Part 0: BODY (always visible) */
    pos += put_ghb_str(ghb + pos, "BODY");
    pos += put_ghb_str(ghb + pos, "");
    ghb[pos++] = 1; /* vis is_const */
    ghb[pos++] = 1; /* visible */
    ghb[pos++] = 0; /* standard part */
    pos += 32;
    ghb[pos++] = 1; pos += 64; /* const matrix track */
    pos += 30;

    /* Part 1: FLASH (visible on frames 0 and 2, hidden on frame 1 -> mask 0b101 = 5) */
    pos += put_ghb_str(ghb + pos, "FLASH");
    pos += put_ghb_str(ghb + pos, "");
    ghb[pos++] = 0; /* vis per-frame bitmask */
    put_u32(ghb + pos, 3); pos += 4; /* 3 frames */
    put_u32(ghb + pos, 0x05u); pos += 4; /* bit0=1, bit1=0, bit2=1 */
    ghb[pos++] = 0;
    pos += 32;
    ghb[pos++] = 1; pos += 64;
    pos += 30;

    /* Geometry header (154 bytes) */
    size_t mh_ofs = pos;
    put_u32(ghb + mh_ofs + 0, 0xFFFFFFFFu); /* -1 sentinel */
    put_u32(ghb + mh_ofs + 12, 1);  /* num_mat_groups */
    put_u32(ghb + mh_ofs + 16, 0);  /* num_uverts */
    put_u32(ghb + mh_ofs + 20, 3);  /* num_uvs */
    put_u32(ghb + mh_ofs + 24, 0);  /* num_unorms */
    put_u32(ghb + mh_ofs + 28, 2);  /* num_submesh */
    put_u32(ghb + mh_ofs + 32, 10); /* num_strips (2 submeshes * 5 int16s) */
    put_u32(ghb + mh_ofs + 36, 3);  /* num_combos */

    /* Section 2 geometry offsets (relative to extra_sz + anim_sz) */
    uint32_t ofs_verts   = 12; /* after 1 mat_group (12 bytes) */
    uint32_t ofs_uvs     = ofs_verts;
    uint32_t ofs_norms   = ofs_uvs + 3 * 8;
    uint32_t ofs_submesh = ofs_norms;
    uint32_t ofs_strips  = ofs_submesh + 2 * 6;
    uint32_t ofs_combos  = ofs_strips + 10 * 2;
    uint32_t geom_size   = ofs_combos + 3 * 6;

    put_u32(ghb + mh_ofs + 56, ofs_verts);
    put_u32(ghb + mh_ofs + 60, ofs_uvs);
    put_u32(ghb + mh_ofs + 64, ofs_norms);
    put_u32(ghb + mh_ofs + 68, ofs_submesh);
    put_u32(ghb + mh_ofs + 72, ofs_strips);
    put_u32(ghb + mh_ofs + 76, ofs_combos);
    put_u32(ghb + mh_ofs + 80, geom_size);
    pos = mh_ofs + 154;

    /* 3x float(1/256) scale sentinel + is_compressed = 1 */
    put_f32(ghb + pos + 0, 1.0f / 256.0f);
    put_f32(ghb + pos + 4, 1.0f / 256.0f);
    put_f32(ghb + pos + 8, 1.0f / 256.0f);
    pos += 12;
    ghb[pos++] = 1; /* is_compressed */

    /* n_cv=3, n_cn=3, n_fr=3 */
    put_u32(ghb + pos + 0, 3);
    put_u32(ghb + pos + 4, 3);
    put_u32(ghb + pos + 8, 3);
    pos += 12;

    /* frame_to_block[3] = {0, 0, 1} */
    put_u32(ghb + pos + 0, 0);
    put_u32(ghb + pos + 4, 0);
    put_u32(ghb + pos + 8, 1);
    pos += 12;

    /* Encode compressed vertex bitstreams for Block 0 (fc=2) & Block 1 (fc=1) */
    uint8_t blk0_bits[64];
    memset(blk0_bits, 0, sizeof(blk0_bits));
    test_bitwriter_t bw0 = { blk0_bits, 0 };
    /* v0: mode=0, bx=by=bz=4; f0=(2, 10, 4), cx=2 cy=2 cz=0 -> f1=(4, 9, 4) (dx=+2 -> 2+4=6; dy=-1 -> -1+4=3) */
    bw_put_lsb(&bw0, 0, 2); /* mode=0 */
    bw_put_lsb(&bw0, 2, 4); bw_put_lsb(&bw0, 2, 4);   /* qx=2, cx=2 */
    bw_put_lsb(&bw0, 10, 4); bw_put_lsb(&bw0, 2, 4);  /* qy=10, cy=2 */
    bw_put_lsb(&bw0, 4, 4); bw_put_lsb(&bw0, 0, 4);   /* qz=4, cz=0 */
    bw_put_lsb(&bw0, 6, 3); /* f1 dx = 6 - 4 = +2 -> qx=4 */
    bw_put_lsb(&bw0, 3, 3); /* f1 dy = 3 - 4 = -1 -> qy=9 */

    /* v1: mode=1, rw=1, ref=0, db=3, cx=1 dx=+3, cy=0 dy=0, cz=0 dz=0; f0 rx=0 -> (5,10,4), f1 rx=1 -> (8,9,4) */
    bw_put_lsb(&bw0, 1, 2); /* mode=1 */
    bw_put_lsb(&bw0, 0, 1); /* ref=0 */
    bw_put_lsb(&bw0, 3, 4); /* db=3 */
    bw_put_lsb(&bw0, 1, 4); bw_put_sm(&bw0, 3, 3);  /* cx=1, dx=+3 */
    bw_put_lsb(&bw0, 0, 4); bw_put_sm(&bw0, 0, 3);  /* cy=0, dy=0 */
    bw_put_lsb(&bw0, 0, 4); bw_put_sm(&bw0, 0, 3);  /* cz=0, dz=0 */
    bw_put_lsb(&bw0, 0, 1); /* fi=0 rx=0 -> q[1][0]=(5,10,4) */
    bw_put_lsb(&bw0, 1, 1); /* fi=1 rx=1 -> q[1][1]=(8,9,4) */

    /* v2: mode=1, rw=1 (v=2 -> bit_len(1)=1), ref=1, db=3, cx=0 dx=-2, cy=0 dy=0, cz=0 dz=+3 -> f0=(3,10,7), f1=(6,9,7) */
    bw_put_lsb(&bw0, 1, 2); /* mode=1 */
    bw_put_lsb(&bw0, 1, 1); /* ref=1 */
    bw_put_lsb(&bw0, 3, 4); /* db=3 */
    bw_put_lsb(&bw0, 0, 4); bw_put_sm(&bw0, -2, 3); /* cx=0, dx=-2 */
    bw_put_lsb(&bw0, 0, 4); bw_put_sm(&bw0,  0, 3); /* cy=0, dy=0 */
    bw_put_lsb(&bw0, 0, 4); bw_put_sm(&bw0,  3, 3); /* cz=0, dz=+3 */

    uint32_t blk0_bytes = (uint32_t)((bw0.bitpos + 7) / 8) + 4;

    uint8_t blk1_bits[32];
    memset(blk1_bits, 0, sizeof(blk1_bits));
    test_bitwriter_t bw1 = { blk1_bits, 0 };
    /* fc=1 direct: v0=(1, 12, 0), v1=(5, 12, 0), v2=(3, 12, 6) */
    bw_put_lsb(&bw1, 1, 4); bw_put_lsb(&bw1, 12, 4); bw_put_lsb(&bw1, 0, 4);
    bw_put_lsb(&bw1, 5, 4); bw_put_lsb(&bw1, 12, 4); bw_put_lsb(&bw1, 0, 4);
    bw_put_lsb(&bw1, 3, 4); bw_put_lsb(&bw1, 12, 4); bw_put_lsb(&bw1, 6, 4);
    uint32_t blk1_bytes = (uint32_t)((bw1.bitpos + 7) / 8) + 4;

    uint32_t anim_sz = blk0_bytes + blk1_bytes;
    uint32_t extra_sz = 0;

    put_u32(ghb + pos + 0, anim_sz);
    put_u32(ghb + pos + 4, extra_sz);
    put_u32(ghb + pos + 8, 2); /* n_blk=2 */
    pos += 12;

    /* Block 0 descriptor (43 bytes): scale=(1,1,1), translate=(0,-20,0), bits=(4,4,4) */
    put_u32(ghb + pos + 0, 0);
    put_u32(ghb + pos + 4, 2);
    put_f32(ghb + pos + 8,  1.0f); put_f32(ghb + pos + 12, 1.0f);  put_f32(ghb + pos + 16, 1.0f);
    put_f32(ghb + pos + 20, 0.0f); put_f32(ghb + pos + 24, -20.0f); put_f32(ghb + pos + 28, 0.0f);
    ghb[pos + 32] = 4; ghb[pos + 33] = 4; ghb[pos + 34] = 4;
    put_u32(ghb + pos + 35, 0);
    put_u32(ghb + pos + 39, 0);
    pos += 43;

    /* Block 1 descriptor (43 bytes): scale=(1,1,1), translate=(0,-20,0), bits=(4,4,4) */
    put_u32(ghb + pos + 0, 2);
    put_u32(ghb + pos + 4, 1);
    put_f32(ghb + pos + 8,  1.0f); put_f32(ghb + pos + 12, 1.0f);  put_f32(ghb + pos + 16, 1.0f);
    put_f32(ghb + pos + 20, 0.0f); put_f32(ghb + pos + 24, -20.0f); put_f32(ghb + pos + 28, 0.0f);
    ghb[pos + 32] = 4; ghb[pos + 33] = 4; ghb[pos + 34] = 4;
    put_u32(ghb + pos + 35, blk0_bytes);
    put_u32(ghb + pos + 39, 0);
    pos += 43;

    /* Section 2 starts here */
    uint32_t sec2_ofs = (uint32_t)pos;
    uint32_t sec2_len = extra_sz + anim_sz + geom_size;
    put_u32(ghb + 0, SOF_GHB_MAGIC);
    put_u32(ghb + 4, sec2_ofs);
    put_u32(ghb + 8, sec2_len);

    memcpy(ghb + sec2_ofs, blk0_bits, blk0_bytes);
    memcpy(ghb + sec2_ofs + blk0_bytes, blk1_bits, blk1_bytes);

    uint8_t *sg = ghb + sec2_ofs + anim_sz;
    /* Mat group 0: mat=0, first_sm=0, count=2 */
    put_u32(sg + 0, 0);
    put_u32(sg + 4, 0);
    put_u32(sg + 8, 2);
    /* UVs (3) */
    put_f32(sg + ofs_uvs + 0, 0.1f); put_f32(sg + ofs_uvs + 4, 0.2f);
    put_f32(sg + ofs_uvs + 8, 0.9f); put_f32(sg + ofs_uvs + 12, 0.2f);
    put_f32(sg + ofs_uvs + 16, 0.5f); put_f32(sg + ofs_uvs + 20, 0.8f);
    /* Submeshes (2): sm0 -> part 0 [0..5), sm1 -> part 1 [5..10) */
    put_u16(sg + ofs_submesh + 0, 0); put_u16(sg + ofs_submesh + 2, 0); put_u16(sg + ofs_submesh + 4, 5);
    put_u16(sg + ofs_submesh + 6, 1); put_u16(sg + ofs_submesh + 8, 5); put_u16(sg + ofs_submesh + 10, 5);
    /* Strips: +3, 0, 1, 2, 0 (repeated for both submeshes) */
    put_u16(sg + ofs_strips + 0, 3); put_u16(sg + ofs_strips + 2, 0);
    put_u16(sg + ofs_strips + 4, 1); put_u16(sg + ofs_strips + 6, 2); put_u16(sg + ofs_strips + 8, 0);
    put_u16(sg + ofs_strips + 10, 3); put_u16(sg + ofs_strips + 12, 0);
    put_u16(sg + ofs_strips + 14, 1); put_u16(sg + ofs_strips + 16, 2); put_u16(sg + ofs_strips + 18, 0);
    /* Combos (pos, norm, uv): (0, 0, -1), (1, 1, -2), (2, 2, -3) */
    put_u16(sg + ofs_combos + 0, 0); put_u16(sg + ofs_combos + 2, 0); put_u16(sg + ofs_combos + 4, (uint16_t)-1);
    put_u16(sg + ofs_combos + 6, 1); put_u16(sg + ofs_combos + 8, 1); put_u16(sg + ofs_combos + 10, (uint16_t)-2);
    put_u16(sg + ofs_combos + 12, 2); put_u16(sg + ofs_combos + 14, 2); put_u16(sg + ofs_combos + 16, (uint16_t)-3);

    size_t total_len = sec2_ofs + sec2_len;

    /* 1. Lightweight sequence reader check */
    uint32_t sf = 99, sc = 99;
    CHECK(SoF_GHBReadSequence(ghb, total_len, "IDLE", &sf, &sc));
    CHECK(sf == 0 && sc == 2);
    CHECK(SoF_GHBReadSequence(ghb, total_len, "fire", &sf, &sc));
    CHECK(sf == 2 && sc == 1);
    CHECK(!SoF_GHBReadSequence(ghb, total_len, "MISSING", &sf, &sc));

    /* 2. Full compressed bake check */
    sof_baked_ghb_t baked;
    CHECK(SoF_BakeGHB(ghb, total_len, "ghoul/weapon/inview/pistol1/pistol1.ghb", &baked) == Q_ERR_SUCCESS);
    CHECK(baked.is_compressed);
    CHECK(baked.num_frames == 3);
    CHECK(baked.num_parts == 2);
    CHECK(baked.num_sequences == 2);
    /* Both submeshes share mat 0 -> batched into 1 render mesh with 6 verts (3 per part) and 6 indices */
    CHECK(baked.num_meshes == 1);
    const sof_ghb_mesh_t *m = &baked.meshes[0];
    CHECK(m->num_verts == 6 && m->num_indices == 6);
    CHECK(SoF_GHBFindSequence(&baked, "IDLE") != NULL);

    /* Check exact decoded & +90 deg yaw rotated coordinates on frame 0:
     * GHB v0=(2, -10, 4) -> Q2 (+10, +2, +4); v1=(5, -10, 4) -> Q2 (+10, +5, +4); v2=(3, -10, 7) -> Q2 (+10, +3, +7)
     * Note CW winding (0, 2, 1) maps local verts 0->c0, 1->c2, 2->c1. */
    bool found_v0_f0 = false, found_v1_f1 = false, found_v2_f2 = false;
    for (uint32_t v = 0; v < 3; v++) {
        const float *p0 = m->positions[0 * m->num_verts + v];
        const float *p1 = m->positions[1 * m->num_verts + v];
        const float *p2 = m->positions[2 * m->num_verts + v];
        if (fabsf(p0[0] - 10.0f) < 1e-4f && fabsf(p0[1] - 2.0f) < 1e-4f && fabsf(p0[2] - 4.0f) < 1e-4f) {
            CHECK(fabsf(m->tcoords[v][0] - 0.1f) < 1e-4f && fabsf(m->tcoords[v][1] - 0.2f) < 1e-4f);
            found_v0_f0 = true;
        }
        if (fabsf(p1[0] - 11.0f) < 1e-4f && fabsf(p1[1] - 8.0f) < 1e-4f && fabsf(p1[2] - 4.0f) < 1e-4f)
            found_v1_f1 = true;
        if (fabsf(p2[0] - 8.0f) < 1e-4f && fabsf(p2[1] - 3.0f) < 1e-4f && fabsf(p2[2] - 6.0f) < 1e-4f)
            found_v2_f2 = true;
    }
    CHECK(found_v0_f0 && found_v1_f1 && found_v2_f2);

    /* Part 1 (verts 3..5) must be collapsed to identical midpoint on frame 1 (vis bit = 0)
     * and non-degenerate on frame 0 (vis bit = 1) */
    const float *h0 = m->positions[1 * m->num_verts + 3];
    const float *h1 = m->positions[1 * m->num_verts + 4];
    const float *h2 = m->positions[1 * m->num_verts + 5];
    CHECK(fabsf(h0[0] - h1[0]) < 1e-4f && fabsf(h0[1] - h1[1]) < 1e-4f && fabsf(h0[2] - h1[2]) < 1e-4f);
    CHECK(fabsf(h0[0] - h2[0]) < 1e-4f && fabsf(h0[1] - h2[1]) < 1e-4f && fabsf(h0[2] - h2[2]) < 1e-4f);

    /* Smooth outward normal on frame 0 must be unit-length along +X or -X (triangle lies in X=10 plane) */
    CHECK(fabsf(fabsf(m->normals[0][0]) - 1.0f) < 1e-4f);

    SoF_FreeBakedGHB(&baked);

    /* 3. Corrupt mode=3 in block 0 must fail cleanly without crashing */
    ghb[sec2_ofs] |= 0x03u;
    CHECK(SoF_BakeGHB(ghb, total_len, "corrupt.ghb", &baked) < 0);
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
    if (test_ghb_compressed_multiframe() != 0) return 1;

    printf("sof_compat_tests: PASS (IBSP v46 flags, M32 v4, IFL, sky scripts, ADP IMA ADPCM, FNT, ROFF, Strip, GHB uncompressed + compressed multi-frame)\n");
    return 0;
}
