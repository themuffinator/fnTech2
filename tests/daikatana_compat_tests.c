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

#include "format/daikatana.h"
#include "format/dkm.h"
#include "common/error.h"
#include "common/intreadwrite.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_last_err[256];

void Com_SetLastError(const char *msg)
{
    Q_strlcpy(g_last_err, msg ? msg : "", sizeof(g_last_err));
}

const char *Com_GetLastError(void)
{
    return g_last_err;
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    fprintf(stderr, "Com_Error: %s\n", fmt ? fmt : "");
    exit(1);
}

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

static int test_pak_decompression(void)
{
    /*
     * Construct a compressed stream exercising every opcode class:
     *   - raw literal run (c = 3 => 4 bytes: 'H','I','R','O')
     *   - zero run        (c = 66 => 66 - 62 = 4 zero bytes)
     *   - RLE repeat      (c = 129, 'A' => 129 - 126 = 3 'A' bytes)
     *   - back-ref copy   (c = 194, off = 9 => copy 4 bytes from out_pos - 9 - 2 = 0 => "HIRO")
     *   - end marker      (c = 255)
     * Expected output (15 bytes): "HIRO\0\0\0\0AAAHIRO"
     */
    const byte stream[] = {
        3, 'H', 'I', 'R', 'O',
        66,
        129, 'A',
        194, 9,
        255
    };
    const byte expected[15] = {
        'H', 'I', 'R', 'O',
        0, 0, 0, 0,
        'A', 'A', 'A',
        'H', 'I', 'R', 'O'
    };

    byte out[32];
    memset(out, 0xCC, sizeof(out));
    size_t produced = 0;
    CHECK(DK_DecompressPakEntry(stream, sizeof(stream), out, sizeof(expected), &produced));
    CHECK(produced == sizeof(expected));
    CHECK(memcmp(out, expected, sizeof(expected)) == 0);

    /* Reject output buffer overflow */
    CHECK(!DK_DecompressPakEntry(stream, sizeof(stream), out, 8, &produced));

    /* Reject truncated raw run */
    const byte bad_trunc[] = { 10, 'A', 'B' };
    CHECK(!DK_DecompressPakEntry(bad_trunc, sizeof(bad_trunc), out, 32, &produced));

    /* Reject negative back-reference */
    const byte bad_backref[] = { 1, 'X', 'Y', 192, 5, 255 };
    CHECK(!DK_DecompressPakEntry(bad_backref, sizeof(bad_backref), out, 32, &produced));

    /* Reject invalid opcode 254 */
    const byte bad_op[] = { 254, 255 };
    CHECK(!DK_DecompressPakEntry(bad_op, sizeof(bad_op), out, 32, &produced));

    return 0;
}

static int test_flags_mapping(void)
{
    /* DK_SURF_SAND must NOT collide with Q2 SURF_ALPHATEST */
    uint32_t sand = DK_MapSurfFlags(DK_SURF_SAND);
    CHECK((sand & SURF_ALPHATEST) == 0);

    /* DK_SURF_FULLBRIGHT must NOT collide with Q2 SURF_SLICK */
    uint32_t fb = DK_MapSurfFlags(DK_SURF_FULLBRIGHT);
    CHECK((fb & SURF_SLICK) == 0);

    /* DK_SURF_MIDTEXTURE maps to SURF_ALPHATEST */
    uint32_t mid = DK_MapSurfFlags(DK_SURF_MIDTEXTURE);
    CHECK((mid & SURF_ALPHATEST) != 0);

    /* Standard flags preserve semantics */
    uint32_t comb = DK_MapSurfFlags(DK_SURF_SKY | DK_SURF_WARP | DK_SURF_TRANS33 |
                                    DK_SURF_FLOWING | DK_SURF_NODRAW);
    CHECK((comb & SURF_SKY) != 0);
    CHECK((comb & SURF_WARP) != 0);
    CHECK((comb & SURF_TRANS33) != 0);
    CHECK((comb & SURF_FLOWING) != 0);
    CHECK((comb & SURF_NODRAW) != 0);

    /* Contents mapping */
    CHECK((DK_MapContentsFlags(DK_CONTENTS_SOLID) & CONTENTS_SOLID) != 0);
    CHECK((DK_MapContentsFlags(DK_CONTENTS_WATER) & CONTENTS_WATER) != 0);
    CHECK((DK_MapContentsFlags(DK_CONTENTS_CLEAR) & CONTENTS_SOLID) == 0);

    return 0;
}

static int test_wal_v3_codec(void)
{
    /* Build 2x2 WAL v3 (892-byte header + 4 pixels):
     *   [1, 255]
     *   [2, 1]
     * Palette: index 1 = (10, 200, 30), index 2 = (220, 40, 50), index 255 = (255, 0, 255)
     */
    byte buf[DK_WAL_HEADER_SIZE + 4];
    memset(buf, 0, sizeof(buf));
    buf[0] = DK_WAL_VERSION;
    memcpy(buf + 1, "test_wal", 8);
    WL32(buf + 36, 2);
    WL32(buf + 40, 2);
    WL32(buf + 44, DK_WAL_HEADER_SIZE);
    /* Embedded palette at offset 120 */
    buf[120 + 1 * 3 + 0] = 10;
    buf[120 + 1 * 3 + 1] = 200;
    buf[120 + 1 * 3 + 2] = 30;
    buf[120 + 2 * 3 + 0] = 220;
    buf[120 + 2 * 3 + 1] = 40;
    buf[120 + 2 * 3 + 2] = 50;
    buf[120 + 255 * 3 + 0] = 255;
    buf[120 + 255 * 3 + 1] = 0;
    buf[120 + 255 * 3 + 2] = 255;
    /* Pixels */
    buf[DK_WAL_HEADER_SIZE + 0] = 1;
    buf[DK_WAL_HEADER_SIZE + 1] = 255;
    buf[DK_WAL_HEADER_SIZE + 2] = 2;
    buf[DK_WAL_HEADER_SIZE + 3] = 1;

    CHECK(DK_IsWalV3(buf, sizeof(buf)));

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool has_alpha = false;
    uint32_t wflags = 0;
    CHECK(DK_DecodeWAL(buf, sizeof(buf), &rgba, &w, &h, &has_alpha, &wflags));
    CHECK(w == 2 && h == 2 && has_alpha && rgba != NULL);
    /* Pixel (0,0) = index 1 */
    CHECK(rgba[0] == 10 && rgba[1] == 200 && rgba[2] == 30 && rgba[3] == 255);
    /* Pixel (1,0) = index 255 => alpha 0, bled RGB from neighbor (not 255,0,255!) */
    CHECK(rgba[7] == 0);
    CHECK(!(rgba[4] == 255 && rgba[5] == 0 && rgba[6] == 255));
    /* Pixel (0,1) = index 2 */
    CHECK(rgba[8] == 220 && rgba[9] == 40 && rgba[10] == 50 && rgba[11] == 255);
    free(rgba);

    /* Reject classic Q2 WAL (byte 0 != 3) */
    buf[0] = 't';
    CHECK(!DK_IsWalV3(buf, sizeof(buf)));

    /* Reject truncated WAL v3 */
    buf[0] = DK_WAL_VERSION;
    CHECK(!DK_DecodeWAL(buf, DK_WAL_HEADER_SIZE + 2, &rgba, &w, &h, &has_alpha, NULL));

    return 0;
}

static int test_bmp_codec(void)
{
    /* 1. 8-bit paletted 2x2 bottom-up BMP (4-byte padded rows -> 8 bytes pixels) */
    const size_t bmp8_ofs = 14 + 40 + 256 * 4;
    const size_t bmp8_size = bmp8_ofs + 8;
    byte *bmp8 = (byte *)calloc(1, bmp8_size);
    CHECK(bmp8 != NULL);
    bmp8[0] = 'B'; bmp8[1] = 'M';
    WL32(bmp8 + 2, (uint32_t)bmp8_size);
    WL32(bmp8 + 10, (uint32_t)bmp8_ofs);
    WL32(bmp8 + 14, 40);
    WL32(bmp8 + 18, 2);
    WL32(bmp8 + 22, 2);
    WL16(bmp8 + 26, 1);
    WL16(bmp8 + 28, 8);
    /* Palette BGRA: index 5 = RGB(12, 34, 56), index 191 = magenta RGB(255, 0, 255), index 255 = RGB(255, 0, 255) */
    bmp8[54 + 5 * 4 + 0] = 56;
    bmp8[54 + 5 * 4 + 1] = 34;
    bmp8[54 + 5 * 4 + 2] = 12;
    bmp8[54 + 191 * 4 + 0] = 255;
    bmp8[54 + 191 * 4 + 1] = 0;
    bmp8[54 + 191 * 4 + 2] = 255;
    bmp8[54 + 255 * 4 + 0] = 255;
    bmp8[54 + 255 * 4 + 1] = 0;
    bmp8[54 + 255 * 4 + 2] = 255;
    /* Bottom row (y=1): [5, 191]; Top row (y=0): [5, 255] */
    bmp8[bmp8_ofs + 0] = 5; bmp8[bmp8_ofs + 1] = 191;
    bmp8[bmp8_ofs + 4] = 5; bmp8[bmp8_ofs + 5] = 255;

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool has_alpha = false;
    CHECK(DK_DecodeBMP(bmp8, bmp8_size, true, &rgba, &w, &h, &has_alpha));
    CHECK(w == 2 && h == 2 && has_alpha && rgba != NULL);
    CHECK(rgba[0] == 12 && rgba[1] == 34 && rgba[2] == 56 && rgba[3] == 255);
    CHECK(rgba[7] == 0);   /* index 255 transparent */
    CHECK(rgba[15] == 0);  /* index 191 RGB(255,0,255) magenta chroma-key transparent */
    free(rgba);

    byte pal[768];
    CHECK(DK_ExtractBmpPalette(bmp8, bmp8_size, pal));
    CHECK(pal[5 * 3 + 0] == 12 && pal[5 * 3 + 1] == 34 && pal[5 * 3 + 2] == 56);
    free(bmp8);

    /* 2. 24-bit top-down 2x1 BMP (height = -1, row stride = 8) */
    byte bmp24[54 + 8];
    memset(bmp24, 0, sizeof(bmp24));
    bmp24[0] = 'B'; bmp24[1] = 'M';
    WL32(bmp24 + 2, sizeof(bmp24));
    WL32(bmp24 + 10, 54);
    WL32(bmp24 + 14, 40);
    WL32(bmp24 + 18, 2);
    WL32(bmp24 + 22, (uint32_t)(int32_t)-1);
    WL16(bmp24 + 26, 1);
    WL16(bmp24 + 28, 24);
    /* BGR pixel 0 = (B=10, G=20, R=30), pixel 1 = (B=40, G=50, R=60) */
    bmp24[54 + 0] = 10; bmp24[54 + 1] = 20; bmp24[54 + 2] = 30;
    bmp24[54 + 3] = 40; bmp24[54 + 4] = 50; bmp24[54 + 5] = 60;

    CHECK(DK_DecodeBMP(bmp24, sizeof(bmp24), false, &rgba, &w, &h, &has_alpha));
    CHECK(w == 2 && h == 1 && !has_alpha && rgba != NULL);
    CHECK(rgba[0] == 30 && rgba[1] == 20 && rgba[2] == 10 && rgba[3] == 255);
    CHECK(rgba[4] == 60 && rgba[5] == 50 && rgba[6] == 40 && rgba[7] == 255);
    free(rgba);

    /* Reject corrupt magic */
    bmp24[0] = 'X';
    CHECK(!DK_DecodeBMP(bmp24, sizeof(bmp24), false, &rgba, &w, &h, &has_alpha));

    return 0;
}

static int test_dkf_and_vsc(void)
{
    /* DKF font (780 bytes) */
    byte dkf[DK_FONT_FILE_SIZE];
    memset(dkf, 0, sizeof(dkf));
    memcpy(dkf, "dkf ", 4);
    WL32(dkf + 4, 1);  /* version */
    WL32(dkf + 8, 16); /* height */
    dkf[12 + 'A'] = 10;
    dkf[12 + 256 + 'A'] = 32;
    dkf[12 + 512 + 'A'] = 48;

    dk_font_t font;
    CHECK(DK_ParseFont(dkf, sizeof(dkf), &font));
    CHECK(font.version == 1);
    CHECK(font.height == 16);
    CHECK(font.char_width['A'] == 10);
    CHECK(font.char_x['A'] == 32);
    CHECK(font.char_y['A'] == 48);

    dkf[0] = 'X';
    CHECK(!DK_ParseFont(dkf, sizeof(dkf), &font));
    CHECK(!DK_ParseFont(dkf, 100, &font));

    /* VSC XOR 0x96 */
    const char *plain = "weapon_ionblaster, 200 , 100 , 1\r\n";
    size_t plen = strlen(plain);
    byte *enc = (byte *)malloc(4 + plen);
    CHECK(enc != NULL);
    memcpy(enc, "CVSC", 4);
    for (size_t i = 0; i < plen; i++)
        enc[4 + i] = (byte)plain[i] ^ DK_VSC_XOR_KEY;

    char *dec = NULL;
    size_t declen = 0;
    CHECK(DK_DecodeVSC(enc, 4 + plen, &dec, &declen));
    CHECK(declen == plen && strcmp(dec, plain) == 0);

    char *fields[8];
    int nf = DK_SplitCsvLine(dec, fields, 8);
    CHECK(nf == 4);
    CHECK(strcmp(fields[0], "weapon_ionblaster") == 0);
    CHECK(strcmp(fields[1], "200") == 0);
    CHECK(strcmp(fields[2], "100") == 0);
    CHECK(strcmp(fields[3], "1") == 0);

    free(dec);
    free(enc);
    return 0;
}

static uint32_t pack_v2_xyz(uint32_t x, uint32_t y, uint32_t z)
{
    return ((x & 0x7FFu) << 21) | ((y & 0x3FFu) << 11) | (z & 0x7FFu);
}

static int test_dkm_v1_and_v2_baker(void)
{
    /* Build a synthetic DKM v2 with 2 surfaces:
     *   surface 0: "body" (visible, 1 triangle)
     *   surface 1: "hp_muzzle" (hardpoint, 1 triangle — MUST be omitted!)
     * Plus 2 frames ("amba000", "amba001") and 1 sequence ("amba": 0..1).
     */
    const uint32_t num_skins = 1;
    const uint32_t num_xyz = 3;
    const uint32_t num_st = 3;
    const uint32_t num_tris = 2;
    const uint32_t num_frames = 2;
    const uint32_t num_surfaces = 2;
    const uint32_t num_sequences = 1;
    const uint32_t framesize = 40 + num_xyz * 5; /* v2: 4B packed xyz + 1B normal = 5B */

    /* glcmds:
     *   surf 0: count=3 (strip), skin=0, surf=0 + 3*(v, u, v) = 12 int32s
     *   surf 1: count=3 (strip), skin=0, surf=1 + 3*(v, u, v) = 12 int32s
     *   terminator: 0 = 1 int32
     *   total = 25 int32s
     */
    const uint32_t num_glcmds = 25;

    const uint32_t ofs_skins     = DKM_HEADER_SIZE_SEQ;
    const uint32_t ofs_st        = ofs_skins + num_skins * DKM_SKIN_NAME_LEN;
    const uint32_t ofs_tris      = ofs_st + num_st * 4;
    const uint32_t ofs_frames    = ofs_tris + num_tris * DKM_TRIANGLE_SIZE;
    const uint32_t ofs_glcmds    = ofs_frames + num_frames * framesize;
    const uint32_t ofs_surfaces  = ofs_glcmds + num_glcmds * 4;
    const uint32_t ofs_sequences = ofs_surfaces + num_surfaces * DKM_SURFACE_SIZE;
    const uint32_t ofs_end       = ofs_sequences + num_sequences * DKM_SEQUENCE_SIZE;

    byte *buf = (byte *)calloc(1, ofs_end);
    CHECK(buf != NULL);

    WL32(buf + 0,  DKM_IDENT);
    WL32(buf + 4,  DKM_VERSION_2);
    {
        float tr[3] = { 10.0f, 20.0f, 30.0f };
        memcpy(buf + 8, tr, 12);
    }
    WL32(buf + 20, framesize);
    WL32(buf + 24, num_skins);
    WL32(buf + 28, num_xyz);
    WL32(buf + 32, num_st);
    WL32(buf + 36, num_tris);
    WL32(buf + 40, num_glcmds);
    WL32(buf + 44, num_frames);
    WL32(buf + 48, num_surfaces);
    WL32(buf + 52, ofs_skins);
    WL32(buf + 56, ofs_st);
    WL32(buf + 60, ofs_tris);
    WL32(buf + 64, ofs_frames);
    WL32(buf + 68, ofs_glcmds);
    WL32(buf + 72, ofs_surfaces);
    WL32(buf + 76, ofs_end);
    WL32(buf + 80, num_sequences);
    WL32(buf + 84, ofs_sequences);

    Q_strlcpy((char *)(buf + ofs_skins), "skins/test.wal", DKM_SKIN_NAME_LEN);

    /* Surfaces (52 bytes each: 32B name + flags + skinindex + skinw + skinh + num_uvframes) */
    byte *s0 = buf + ofs_surfaces;
    Q_strlcpy((char *)s0, "body", DKM_SURFACE_NAME_LEN);
    WL32(s0 + 32, 0);
    WL32(s0 + 36, 0);
    WL32(s0 + 40, 64);
    WL32(s0 + 44, 64);
    WL32(s0 + 48, 1);

    byte *s1 = buf + ofs_surfaces + DKM_SURFACE_SIZE;
    Q_strlcpy((char *)s1, "hp_muzzle", DKM_SURFACE_NAME_LEN);
    WL32(s1 + 32, DKM_SRF_HARDPOINT);
    WL32(s1 + 36, 0);
    WL32(s1 + 40, 64);
    WL32(s1 + 44, 64);
    WL32(s1 + 48, 1);

    /* Frames: scale = (0.5, 1.0, 2.0), translate = (f*2, 0, 0) */
    for (uint32_t f = 0; f < num_frames; f++) {
        byte *fp = buf + ofs_frames + f * framesize;
        float sc[3] = { 0.5f, 1.0f, 2.0f };
        float ft[3] = { (float)f * 2.0f, 0.0f, 0.0f };
        memcpy(fp + 0, sc, 12);
        memcpy(fp + 12, ft, 12);
        Q_snprintf((char *)(fp + 24), 16, "amba%03u", f);

        /* 3 vertices with 11-10-11 packed coords + 1B normal index */
        uint32_t p0 = pack_v2_xyz(100, 50, 25);
        uint32_t p1 = pack_v2_xyz(200, 50, 25);
        uint32_t p2 = pack_v2_xyz(100, 150, 25);
        WL32(fp + 40 + 0 * 5, p0); fp[40 + 0 * 5 + 4] = 0;
        WL32(fp + 40 + 1 * 5, p1); fp[40 + 1 * 5 + 4] = 0;
        WL32(fp + 40 + 2 * 5, p2); fp[40 + 2 * 5 + 4] = 0;
    }

    /* GL commands */
    int32_t *gl = (int32_t *)(buf + ofs_glcmds);
    int k = 0;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 0.0f, u2 = 0.0f, v2 = 1.0f;
    /* Surface 0 (body) */
    gl[k++] = 3; gl[k++] = 0; gl[k++] = 0;
    gl[k++] = 0; memcpy(&gl[k++], &u0, 4); memcpy(&gl[k++], &v0, 4);
    gl[k++] = 1; memcpy(&gl[k++], &u1, 4); memcpy(&gl[k++], &v1, 4);
    gl[k++] = 2; memcpy(&gl[k++], &u2, 4); memcpy(&gl[k++], &v2, 4);
    /* Surface 1 (hp_muzzle — should be stripped) */
    gl[k++] = 3; gl[k++] = 0; gl[k++] = 1;
    gl[k++] = 0; memcpy(&gl[k++], &u0, 4); memcpy(&gl[k++], &v0, 4);
    gl[k++] = 1; memcpy(&gl[k++], &u1, 4); memcpy(&gl[k++], &v1, 4);
    gl[k++] = 2; memcpy(&gl[k++], &u2, 4); memcpy(&gl[k++], &v2, 4);
    gl[k++] = 0;
    CHECK((uint32_t)k == num_glcmds);

    /* Sequence (24 bytes: 16B name + int32 first_frame + int32 last_frame) */
    byte *seq = buf + ofs_sequences;
    Q_strlcpy((char *)seq, "amba", DKM_SEQUENCE_NAME_LEN);
    WL32(seq + 16, 0);
    WL32(seq + 20, 1);

    dkm_baked_t baked;
    CHECK(DKM_BakeFromBuffer("models/e1/test.dkm", buf, ofs_end, &baked) == Q_ERR_SUCCESS);
    CHECK(baked.num_frames == 2);
    CHECK(baked.num_meshes == 1); /* hp_muzzle omitted! */
    CHECK(baked.meshes[0].num_verts == 3);
    CHECK(baked.meshes[0].num_tris == 1);
    /* Check vertex 0 frame 0: (100 * 0.5 + 0, 50 * 1.0 + 0, 25 * 2.0 + 0) = (50, 50, 50)
     * (hdr.org is already baked into frame translate at compile time and must not be double-added) */
    CHECK_NEAR(baked.meshes[0].positions[0][0], 50.0f, 0.01f);
    CHECK_NEAR(baked.meshes[0].positions[0][1], 50.0f, 0.01f);
    CHECK_NEAR(baked.meshes[0].positions[0][2], 50.0f, 0.01f);
    /* Frame 1 shifts X by +2 */
    CHECK_NEAR(baked.meshes[0].positions[3][0], 52.0f, 0.01f);
    /* Unit normal length */
    float nlen = VectorLength(baked.meshes[0].normals[0]);
    CHECK_NEAR(nlen, 1.0f, 0.01f);
    DKM_FreeBaked(&baked);

    int seq_start = -1, seq_end = -1;
    CHECK(DKM_FindSequenceInBuffer(buf, ofs_end, "amba", &seq_start, &seq_end));
    CHECK(seq_start == 0 && seq_end == 1);
    CHECK(!DKM_FindSequenceInBuffer(buf, ofs_end, "nonexistent", &seq_start, &seq_end));

    /* Also test DKM v1 (8-bit xyz + 1B normal = 4 bytes/vert) */
    WL32(buf + 4, DKM_VERSION_1);
    for (uint32_t f = 0; f < num_frames; f++) {
        byte *fp = buf + ofs_frames + f * framesize;
        fp[40 + 0 * 4 + 0] = 100; fp[40 + 0 * 4 + 1] = 50;  fp[40 + 0 * 4 + 2] = 25; fp[40 + 0 * 4 + 3] = 0;
        fp[40 + 1 * 4 + 0] = 200; fp[40 + 1 * 4 + 1] = 50;  fp[40 + 1 * 4 + 2] = 25; fp[40 + 1 * 4 + 3] = 0;
        fp[40 + 2 * 4 + 0] = 100; fp[40 + 2 * 4 + 1] = 150; fp[40 + 2 * 4 + 2] = 25; fp[40 + 2 * 4 + 3] = 0;
    }
    CHECK(DKM_BakeFromBuffer("models/e1/test_v1.dkm", buf, ofs_end, &baked) == Q_ERR_SUCCESS);
    CHECK(baked.version == DKM_VERSION_1);
    CHECK_NEAR(baked.meshes[0].positions[0][0], 50.0f, 0.01f);
    CHECK_NEAR(baked.meshes[0].positions[0][1], 50.0f, 0.01f);
    CHECK_NEAR(baked.meshes[0].positions[0][2], 50.0f, 0.01f);
    DKM_FreeBaked(&baked);

    /* Reject bad magic */
    WL32(buf + 0, 0x12345678u);
    CHECK(DKM_BakeFromBuffer("models/e1/bad.dkm", buf, ofs_end, &baked) < 0);

    free(buf);
    return 0;
}

static int test_ima_adpcm_codec(void)
{
    /* 1 mono IMA ADPCM block: 4-byte header (pred=100, step_index=10, res=0) + 2 bytes (4 nibbles) = 5 samples */
    byte blk[8];
    memset(blk, 0, sizeof(blk));
    WL16(blk + 0, 100);
    blk[2] = 10; /* step = 19 */
    blk[3] = 0;
    /* Byte 0: low nibble=0 (+2 => 102, idx=9 step=17), high nibble=8 (-2 => 100, idx=8 step=16) */
    blk[4] = 0x80;
    /* Byte 1: low nibble=4 (+2+16=18 => 118, idx=10), high nibble=0 (+2 => 120) */
    blk[5] = 0x04;
    blk[6] = 0x00;
    blk[7] = 0x00;

    int16_t *pcm = NULL;
    int samples = 0;
    CHECK(DK_DecodeImaAdpcm(blk, sizeof(blk), 1, 8, &pcm, &samples));
    CHECK(pcm != NULL && samples == 9);
    CHECK(pcm[0] == 100);
    CHECK(pcm[1] == 102);
    CHECK(pcm[2] == 100);
    CHECK(pcm[3] == 118);
    free(pcm);

    /* Reject invalid parameters */
    CHECK(!DK_DecodeImaAdpcm(blk, sizeof(blk), 0, 8, &pcm, &samples));
    CHECK(!DK_DecodeImaAdpcm(blk, sizeof(blk), 1, 3, &pcm, &samples));
    CHECK(!DK_DecodeImaAdpcm(blk, 2, 1, 8, &pcm, &samples));

    return 0;
}

static int test_dkm_round7_hash_dedup_and_vbuf_budget(void)
{
    /* 1. Hash-table vertex deduplication including -0.0f == +0.0f UV equivalence */
    {
        const uint32_t num_skins = 1, num_xyz = 4, num_frames = 1, num_surf = 1;
        const uint32_t framesize = 40 + num_xyz * 4u; /* DKM v1 */
        /* 2 triangles sharing 2 vertices (with -0.0f vs +0.0f on shared UV) -> 4 unique verts */
        const uint32_t num_glcmds = (3 + 3 * 3) * 2 + 1;
        const uint32_t ofs_skins  = DKM_HEADER_SIZE_MIN;
        const uint32_t ofs_surf   = ofs_skins + num_skins * DKM_SKIN_NAME_LEN;
        const uint32_t ofs_frames = ofs_surf + num_surf * DKM_SURFACE_SIZE;
        const uint32_t ofs_glcmds = ofs_frames + num_frames * framesize;
        const uint32_t ofs_end    = ofs_glcmds + num_glcmds * 4u;

        byte *buf = calloc(1, ofs_end);
        CHECK(buf != NULL);
        WL32(buf + 0,  DKM_IDENT);
        WL32(buf + 4,  DKM_VERSION_1);
        WL32(buf + 20, framesize);
        WL32(buf + 24, num_skins);
        WL32(buf + 28, num_xyz);
        WL32(buf + 40, num_glcmds);
        WL32(buf + 44, num_frames);
        WL32(buf + 48, num_surf);
        WL32(buf + 52, ofs_skins);
        WL32(buf + 64, ofs_frames);
        WL32(buf + 68, ofs_glcmds);
        WL32(buf + 72, ofs_surf);
        WL32(buf + 76, ofs_end);

        Q_strlcpy((char *)(buf + ofs_skins), "skins/test.wal", DKM_SKIN_NAME_LEN);
        Q_strlcpy((char *)(buf + ofs_surf), "body", DKM_SURFACE_NAME_LEN);

        byte *fp = buf + ofs_frames;
        float one_f = 1.0f;
        uint32_t one_bits = 0;
        memcpy(&one_bits, &one_f, sizeof(one_bits));
        WL32(fp + 0, one_bits);
        WL32(fp + 4, one_bits);
        WL32(fp + 8, one_bits);

        int32_t *gl = (int32_t *)(buf + ofs_glcmds);
        int k = 0;
        float pos_zero = 0.0f, neg_zero = -0.0f, one = 1.0f;
        /* Tri 0: (0, +0,+0), (1, 1,+0), (2, +0,1) */
        gl[k++] = 3; gl[k++] = 0; gl[k++] = 0;
        gl[k++] = 0; memcpy(&gl[k++], &pos_zero, 4); memcpy(&gl[k++], &pos_zero, 4);
        gl[k++] = 1; memcpy(&gl[k++], &one,      4); memcpy(&gl[k++], &pos_zero, 4);
        gl[k++] = 2; memcpy(&gl[k++], &pos_zero, 4); memcpy(&gl[k++], &one,      4);
        /* Tri 1: (1, 1,-0), (3, 1,1), (2, -0,1) -> verts 1 & 2 MUST deduplicate despite -0.0f */
        gl[k++] = 3; gl[k++] = 0; gl[k++] = 0;
        gl[k++] = 1; memcpy(&gl[k++], &one,      4); memcpy(&gl[k++], &neg_zero, 4);
        gl[k++] = 3; memcpy(&gl[k++], &one,      4); memcpy(&gl[k++], &one,      4);
        gl[k++] = 2; memcpy(&gl[k++], &neg_zero, 4); memcpy(&gl[k++], &one,      4);
        gl[k++] = 0;

        dkm_baked_t baked;
        CHECK(DKM_BakeFromBuffer("models/dedup.dkm", buf, ofs_end, &baked) == Q_ERR_SUCCESS);
        CHECK(baked.num_meshes == 1);
        CHECK(baked.meshes[0].num_verts == 4);
        CHECK(baked.meshes[0].num_tris == 2);
        DKM_FreeBaked(&baked);
        free(buf);
    }

    /* 2. Cumulative 128 MiB baked vertex-buffer budget rejects oversized (frames * verts) */
    {
        const uint32_t num_skins = 1, num_xyz = 3, num_frames = 4000, num_surf = 1;
        const uint32_t framesize = 40 + num_xyz * 4u; /* 52 bytes/frame -> 208 KB raw */
        const uint32_t tris = 1000; /* 3000 unique verts -> 4000 * 3000 * 24 = 288 MiB > 128 MiB */
        const uint32_t num_glcmds = tris * (3 + 3 * 3) + 1;
        const uint32_t ofs_skins  = DKM_HEADER_SIZE_MIN;
        const uint32_t ofs_surf   = ofs_skins + num_skins * DKM_SKIN_NAME_LEN;
        const uint32_t ofs_frames = ofs_surf + num_surf * DKM_SURFACE_SIZE;
        const uint32_t ofs_glcmds = ofs_frames + num_frames * framesize;
        const uint32_t ofs_end    = ofs_glcmds + num_glcmds * 4u;

        byte *buf = calloc(1, ofs_end);
        CHECK(buf != NULL);
        WL32(buf + 0,  DKM_IDENT);
        WL32(buf + 4,  DKM_VERSION_1);
        WL32(buf + 20, framesize);
        WL32(buf + 24, num_skins);
        WL32(buf + 28, num_xyz);
        WL32(buf + 40, num_glcmds);
        WL32(buf + 44, num_frames);
        WL32(buf + 48, num_surf);
        WL32(buf + 52, ofs_skins);
        WL32(buf + 64, ofs_frames);
        WL32(buf + 68, ofs_glcmds);
        WL32(buf + 72, ofs_surf);
        WL32(buf + 76, ofs_end);

        Q_strlcpy((char *)(buf + ofs_skins), "skins/big.wal", DKM_SKIN_NAME_LEN);
        Q_strlcpy((char *)(buf + ofs_surf), "body", DKM_SURFACE_NAME_LEN);

        int32_t *gl = (int32_t *)(buf + ofs_glcmds);
        int k = 0;
        for (uint32_t t = 0; t < tris; t++) {
            gl[k++] = 3; gl[k++] = 0; gl[k++] = 0;
            for (uint32_t c = 0; c < 3; c++) {
                float u = (float)(t * 3u + c) * (1.0f / 3000.0f);
                float v = 0.25f;
                gl[k++] = (int32_t)c;
                memcpy(&gl[k++], &u, 4);
                memcpy(&gl[k++], &v, 4);
            }
        }
        gl[k++] = 0;

        dkm_baked_t baked;
        CHECK(DKM_BakeFromBuffer("models/huge_vbuf.dkm", buf, ofs_end, &baked) == Q_ERR_INVALID_FORMAT);
        free(buf);
    }

    return 0;
}

int main(void)
{
    if (test_pak_decompression() != 0) return 1;
    if (test_flags_mapping() != 0)     return 1;
    if (test_wal_v3_codec() != 0)      return 1;
    if (test_bmp_codec() != 0)         return 1;
    if (test_dkf_and_vsc() != 0)       return 1;
    if (test_dkm_v1_and_v2_baker() != 0) return 1;
    if (test_dkm_round7_hash_dedup_and_vbuf_budget() != 0) return 1;
    if (test_ima_adpcm_codec() != 0)   return 1;

    printf("daikatana_compat_tests: PASS (PAK72 RLE/LZ, BSPv41 flags, WALv3, BMP 8/24+chroma, DKF, VSC XOR, DKM v1/v2, IMA ADPCM)\n");
    return 0;
}
