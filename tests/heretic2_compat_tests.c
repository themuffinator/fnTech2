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

#include "format/heretic2.h"
#include "shared/game3_shared.h"
#include "shared/heretic2_game.h"
#include "common/heretic2_proto.h"
#include "common/error.h"
#include "common/intreadwrite.h"
#include "common/sizebuf.h"
#include "common/zone.h"
#include "server/save_classic.h"
#include "server/heretic2_proxy/heretic2_proxy.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Minimal standalone engine stubs for unit tests */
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

void *Z_TagMalloc(size_t size, memtag_t tag)
{
    (void)tag;
    void *p = malloc(size ? size : 1);
    if (!p) {
        fprintf(stderr, "OOM\n");
        exit(1);
    }
    return p;
}

void *Z_TagMallocz(size_t size, memtag_t tag)
{
    (void)tag;
    void *p = calloc(1, size ? size : 1);
    if (!p) {
        fprintf(stderr, "OOM\n");
        exit(1);
    }
    return p;
}

void *Z_Malloc(size_t size)
{
    return Z_TagMalloc(size, TAG_GENERAL);
}

void *Z_Mallocz(size_t size)
{
    return Z_TagMallocz(size, TAG_GENERAL);
}

void *Z_Realloc(void *ptr, size_t size)
{
    void *p = realloc(ptr, size ? size : 1);
    if (!p) {
        fprintf(stderr, "OOM\n");
        exit(1);
    }
    return p;
}

void Z_Free(void *ptr)
{
    free(ptr);
}

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

static void write_f32(byte *p, float v)
{
    uint32_t u = 0;
    memcpy(&u, &v, sizeof(u));
    WL32(p, u);
}

/* -------------------------------------------------------------------------
 * 1. .m8 and .m32 textures + dimension probe + bounds checks
 * ------------------------------------------------------------------------- */
static int test_m8_and_m32(void)
{
    /* Build valid 4x4 .m8 texture (version 2, 1040-byte header + 16 pixels). */
    byte m8[H2_M8_HEADER_SIZE + 16];
    memset(m8, 0, sizeof(m8));
    WL32(m8 + 0, H2_M8_VERSION);
    Q_strlcpy((char *)(m8 + 4), "test_m8", 32);
    WL32(m8 + 36, 4u);  /* width[0] */
    WL32(m8 + 100, 4u); /* height[0] */
    WL32(m8 + 164, H2_M8_HEADER_SIZE); /* offsets[0] */
    Q_strlcpy((char *)(m8 + 228), "next_anim", 32);
    /* Palette at offset 260 (256 * 3 = 768 bytes) */
    m8[260 + 0 * 3 + 0] = 0;   m8[260 + 0 * 3 + 1] = 0;   m8[260 + 0 * 3 + 2] = 0;
    m8[260 + 1 * 3 + 0] = 200; m8[260 + 1 * 3 + 1] = 100; m8[260 + 1 * 3 + 2] = 50;
    m8[260 + 255 * 3 + 0] = 156; m8[260 + 255 * 3 + 1] = 1; m8[260 + 255 * 3 + 2] = 4;
    /* flags, contents, value at 1028, 1032, 1036 */
    WL32(m8 + 1028, H2_SURF_ALPHA_TEXTURE | (2u << H2_SURF_MATERIAL_SHIFT));
    WL32(m8 + 1032, CONTENTS_SOLID);
    WL32(m8 + 1036, 77u);
    /* Pixel 0 = index 0 (transparent key), pixel 1 = index 1, pixel 2 = index 255 (opaque!) */
    m8[H2_M8_HEADER_SIZE + 0] = 0;
    m8[H2_M8_HEADER_SIZE + 1] = 1;
    m8[H2_M8_HEADER_SIZE + 2] = 255;

    int dw = 0, dh = 0;
    CHECK(H2_ReadTextureDimensions(m8, sizeof(m8), false, &dw, &dh));
    CHECK(dw == 4 && dh == 4);

    /* Alpha-keyed mode (icons/sprites/alpha textures): index 0 is transparent, index 255 is opaque */
    byte *rgba = NULL;
    h2_tex_info_t info;
    CHECK(H2_DecodeM8(m8, sizeof(m8), true, &rgba, &info) == Q_ERR_SUCCESS);
    CHECK(rgba != NULL);
    CHECK(info.width == 4 && info.height == 4 && info.has_alpha);
    CHECK(strcmp(info.animname, "next_anim") == 0);
    CHECK(rgba[0 * 4 + 3] == 0);
    CHECK(rgba[1 * 4 + 0] == 200 && rgba[1 * 4 + 1] == 100 && rgba[1 * 4 + 2] == 50 && rgba[1 * 4 + 3] == 255);
    CHECK(rgba[2 * 4 + 0] == 156 && rgba[2 * 4 + 1] == 1 && rgba[2 * 4 + 2] == 4 && rgba[2 * 4 + 3] == 255);
    Z_Free(rgba);

    /* Opaque mode (sky/solid walls): index 0 remains opaque when H2_SURF_ALPHA_TEXTURE is clear */
    WL32(m8 + 1028, 0u);
    rgba = NULL;
    CHECK(H2_DecodeM8(m8, sizeof(m8), false, &rgba, &info) == Q_ERR_SUCCESS);
    CHECK(!info.has_alpha);
    CHECK(rgba[0 * 4 + 3] == 255);
    Z_Free(rgba);

    /* Malformed .m8 rejections */
    CHECK(H2_DecodeM8(m8, 100, true, &rgba, &info) < 0);
    byte bad_m8[sizeof(m8)];
    memcpy(bad_m8, m8, sizeof(m8));
    WL32(bad_m8 + 0, 99u); /* wrong version */
    CHECK(H2_DecodeM8(bad_m8, sizeof(bad_m8), true, &rgba, &info) < 0);
    memcpy(bad_m8, m8, sizeof(m8));
    WL32(bad_m8 + 164, 99999u); /* out-of-bounds offset */
    CHECK(H2_DecodeM8(bad_m8, sizeof(bad_m8), true, &rgba, &info) < 0);
    memcpy(bad_m8, m8, sizeof(m8));
    WL32(bad_m8 + 36, H2_MAX_TEXTURE_DIM + 1u); /* oversize dim */
    CHECK(H2_DecodeM8(bad_m8, sizeof(bad_m8), true, &rgba, &info) < 0);

    /* Build valid 2x2 .m32 texture (version 4, 968-byte header + 16 bytes RGBA) */
    byte m32[H2_M32_HEADER_SIZE + 16];
    memset(m32, 0, sizeof(m32));
    WL32(m32 + 0, H2_M32_VERSION);
    Q_strlcpy((char *)(m32 + 4), "font1", 128);
    /* Layout in .m32: version(4) + name(128) + altname(128) + animname(128) + damagename(128) = 516 */
    WL32(m32 + 516, 2u); /* width[0] */
    WL32(m32 + 580, 2u); /* height[0] */
    WL32(m32 + 644, H2_M32_HEADER_SIZE); /* offsets[0] */
    m32[H2_M32_HEADER_SIZE + 0] = 10;
    m32[H2_M32_HEADER_SIZE + 1] = 20;
    m32[H2_M32_HEADER_SIZE + 2] = 30;
    m32[H2_M32_HEADER_SIZE + 3] = 128;
    m32[H2_M32_HEADER_SIZE + 4] = 250;
    m32[H2_M32_HEADER_SIZE + 5] = 240;
    m32[H2_M32_HEADER_SIZE + 6] = 230;
    m32[H2_M32_HEADER_SIZE + 7] = 255;

    CHECK(H2_ReadTextureDimensions(m32, sizeof(m32), true, &dw, &dh));
    CHECK(dw == 2 && dh == 2);

    rgba = NULL;
    CHECK(H2_DecodeM32(m32, sizeof(m32), &rgba, &info) == Q_ERR_SUCCESS);
    CHECK(info.width == 2 && info.height == 2 && info.has_alpha);
    CHECK(rgba[0] == 10 && rgba[1] == 20 && rgba[2] == 30 && rgba[3] == 128);
    CHECK(rgba[4] == 250 && rgba[5] == 240 && rgba[6] == 230 && rgba[7] == 255);
    Z_Free(rgba);

    /* Malformed .m32 rejections */
    CHECK(H2_DecodeM32(m32, H2_M32_HEADER_SIZE + 8, &rgba, &info) < 0);
    WL32(m32 + 0, 3u);
    CHECK(H2_DecodeM32(m32, sizeof(m32), &rgba, &info) < 0);
    return 0;
}

/* -------------------------------------------------------------------------
 * 2. .fm Flex Model baking (with 16 mesh nodes including empty weapon nodes)
 * ------------------------------------------------------------------------- */
static void append_fm_chunk(byte *buf, size_t *pos, const char *ident, int32_t ver,
                            const byte *payload, uint32_t payload_size)
{
    byte *hdr = buf + *pos;
    memset(hdr, 0, H2_FM_CHUNK_HDR_SIZE);
    Q_strlcpy((char *)hdr, ident, 32);
    WL32(hdr + 32, (uint32_t)ver);
    WL32(hdr + 36, payload_size);
    *pos += H2_FM_CHUNK_HDR_SIZE;
    if (payload && payload_size) {
        memcpy(buf + *pos, payload, payload_size);
        *pos += payload_size;
    }
}

static int test_flex_model(void)
{
    byte buf[16384];
    size_t pos = 0;

    /* 1. header chunk (40 bytes): 3 verts, 1 tri, 2 frames, 1 skin, 3 mesh nodes (node 1 empty!) */
    byte hdr_data[40];
    memset(hdr_data, 0, sizeof(hdr_data));
    WL32(hdr_data + 0, 256u); /* skinwidth */
    WL32(hdr_data + 4, 256u); /* skinheight */
    WL32(hdr_data + 8, 40u + 3u * 4u); /* framesize = 52 */
    WL32(hdr_data + 12, 1u);  /* num_skins */
    WL32(hdr_data + 16, 3u);  /* num_xyz */
    WL32(hdr_data + 20, 3u);  /* num_st */
    WL32(hdr_data + 24, 1u);  /* num_tris */
    WL32(hdr_data + 28, 0u);  /* num_glcmds */
    WL32(hdr_data + 32, 2u);  /* num_frames */
    WL32(hdr_data + 36, 3u);  /* num_mesh_nodes */
    append_fm_chunk(buf, &pos, "header", H2_FM_HEADER_VER, hdr_data, sizeof(hdr_data));

    /* 2. skin chunk (64 bytes) */
    byte skin_data[64];
    memset(skin_data, 0, sizeof(skin_data));
    Q_strlcpy((char *)skin_data, "players/male/Corvus.m8", sizeof(skin_data));
    append_fm_chunk(buf, &pos, "skin", H2_FM_SKIN_VER, skin_data, sizeof(skin_data));

    /* 3. st coord chunk (3 * 4 bytes) */
    byte st_data[12];
    WL16(st_data + 0, 0);   WL16(st_data + 2, 0);
    WL16(st_data + 4, 128); WL16(st_data + 6, 0);
    WL16(st_data + 8, 128); WL16(st_data + 10, 128);
    append_fm_chunk(buf, &pos, "st coord", H2_FM_ST_VER, st_data, sizeof(st_data));

    /* 4. tris chunk (1 * 12 bytes) */
    byte tri_data[12];
    WL16(tri_data + 0, 0); WL16(tri_data + 2, 1); WL16(tri_data + 4, 2);
    WL16(tri_data + 6, 0); WL16(tri_data + 8, 1); WL16(tri_data + 10, 2);
    append_fm_chunk(buf, &pos, "tris", H2_FM_TRIS_VER, tri_data, sizeof(tri_data));

    /* 5. frames chunk (2 * 52 bytes) */
    byte frame_data[2 * 52];
    memset(frame_data, 0, sizeof(frame_data));
    for (int f = 0; f < 2; f++) {
        byte *fp = frame_data + f * 52;
        write_f32(fp + 0, 1.0f); write_f32(fp + 4, 1.0f); write_f32(fp + 8, 1.0f);
        write_f32(fp + 12, (float)(f * 10)); write_f32(fp + 16, 0.0f); write_f32(fp + 20, 0.0f);
        Q_snprintf((char *)(fp + 24), 16, "frame%d", f);
        /* 3 verts (x, y, z, normalindex) */
        fp[40] = 0;  fp[41] = 0;  fp[42] = 0; fp[43] = 0;
        fp[44] = 10; fp[45] = 0;  fp[46] = 0; fp[47] = 1;
        fp[48] = 0;  fp[49] = 10; fp[50] = 0; fp[51] = 2;
    }
    append_fm_chunk(buf, &pos, "frames", H2_FM_FRAMES_VER, frame_data, sizeof(frame_data));

    /* 6. mesh nodes chunk (3 * 516 bytes): node 0 has tri 0, node 1 is EMPTY (weapon node), node 2 has tri 0 */
    byte nodes_data[3 * H2_FM_MESH_NODE_SIZE];
    memset(nodes_data, 0, sizeof(nodes_data));
    nodes_data[0 * H2_FM_MESH_NODE_SIZE + 0] = 0x01; /* bit 0 set in tris[256] */
    nodes_data[2 * H2_FM_MESH_NODE_SIZE + 0] = 0x01; /* bit 0 set */
    append_fm_chunk(buf, &pos, "mesh nodes", H2_FM_MESH_NODES_VER, nodes_data, sizeof(nodes_data));

    CHECK(H2_IsFlexModelBuffer(buf, pos));
    CHECK(!H2_IsFlexModelBuffer("IDP2xxxx", 8));

    h2_baked_fm_t baked;
    CHECK(H2_BakeFM(buf, pos, &baked) == Q_ERR_SUCCESS);
    CHECK(baked.num_frames == 2);
    CHECK(baked.num_skins == 1);
    CHECK(baked.num_meshes == 3);
    CHECK(strcmp(baked.skins[0], "players/male/Corvus.m8") == 0);
    CHECK(baked.meshes[0].num_tris == 1 && baked.meshes[0].num_verts == 3);
    CHECK(baked.meshes[1].num_tris == 0 && baked.meshes[1].num_verts == 0); /* empty node preserved! */
    CHECK(baked.meshes[2].num_tris == 1 && baked.meshes[2].num_verts == 3);
    CHECK_NEAR(baked.meshes[0].positions[1 * 3 + 0][0], 10.0f, 0.01f); /* frame 1 translate X=10 */
    H2_FreeBakedFM(&baked);

    /* Reject truncated FM buffer */
    CHECK(H2_BakeFM(buf, 20, &baked) < 0);
    return 0;
}

/* -------------------------------------------------------------------------
 * 3. .fnt font, .bk tiled book, path decompression, messages, surf flags
 * ------------------------------------------------------------------------- */
static int test_fnt_bk_paths_messages_surfflags(void)
{
    /* .fnt: 224 * 28 = 6272 bytes */
    byte fnt_buf[H2_FNT_FILE_SIZE];
    memset(fnt_buf, 0, sizeof(fnt_buf));
    /* Glyph 'A' = ASCII 65 -> index 65 - 32 = 33 */
    byte *gA = fnt_buf + 33u * H2_FNT_ENTRY_SIZE;
    write_f32(gA + 0, 0.125f);
    write_f32(gA + 4, 0.25f);
    write_f32(gA + 8, 0.25f);
    write_f32(gA + 12, 0.5f);
    WL32(gA + 16, 12u);
    WL32(gA + 20, 16u);
    WL32(gA + 24, 2u);

    h2_font_t font;
    CHECK(H2_ParseFNT(fnt_buf, sizeof(fnt_buf), &font) == Q_ERR_SUCCESS);
    CHECK(font.valid);
    CHECK(font.glyphs[33].width == 12 && font.glyphs[33].height == 16 && font.glyphs[33].y_offset == 2);
    CHECK_NEAR(font.glyphs[33].u1, 0.125f, 1e-4f);
    CHECK(H2_ParseFNT(fnt_buf, sizeof(fnt_buf) - 1, &font) < 0);

    /* .bk: 20-byte header (magic, ver, count, total_w, total_h) + 2 * 80-byte tiles */
    byte bk_buf[H2_BK_HEADER_SIZE + 2 * H2_BK_TILE_SIZE];
    memset(bk_buf, 0, sizeof(bk_buf));
    bk_buf[0] = 'B'; bk_buf[1] = 'O'; bk_buf[2] = 'O'; bk_buf[3] = 'K';
    WL32(bk_buf + 4, H2_BK_VERSION);
    WL32(bk_buf + 8, 2u);
    WL32(bk_buf + 12, 640u);
    WL32(bk_buf + 16, 480u);
    byte *t0 = bk_buf + H2_BK_HEADER_SIZE;
    WL32(t0 + 0, 0); WL32(t0 + 4, 0); WL32(t0 + 8, 256); WL32(t0 + 12, 256);
    Q_strlcpy((char *)(t0 + 16), "Back/b_conback8_00.m8", 64);
    byte *t1 = t0 + H2_BK_TILE_SIZE;
    WL32(t1 + 0, 256); WL32(t1 + 4, 0); WL32(t1 + 8, 256); WL32(t1 + 12, 256);
    Q_strlcpy((char *)(t1 + 16), "Back/b_conback8_01.m8", 64);

    h2_bk_t bk;
    CHECK(H2_ParseBK(bk_buf, sizeof(bk_buf), &bk) == Q_ERR_SUCCESS);
    CHECK(bk.width == 640 && bk.height == 480 && bk.num_tiles == 2);
    CHECK(strcmp(bk.tiles[1].name, "Back/b_conback8_01.m8") == 0 && bk.tiles[1].x == 256);
    CHECK(H2_ParseBK(bk_buf, sizeof(bk_buf) - 10, &bk) < 0);
    WL32(bk_buf + 8, H2_BK_MAX_TILES + 1u);
    CHECK(H2_ParseBK(bk_buf, sizeof(bk_buf), &bk) < 0);

    /* Path token expansion */
    char out[MAX_QPATH];
    const char tok_model[] = { (char)0xFD, 'p', 'l', 'a', 'g', 'u', 'e', 'e', 'l', 'f', (char)0xFE, 0 };
    H2_ExpandModelPath(tok_model, out, sizeof(out));
    CHECK(strcmp(out, "models/monsters/plagueelf/tris.fm") == 0);

    const char tok_sound[] = { (char)0xF8, 'p', 'a', 'i', 'n', '1', (char)0xFE, 0 };
    H2_ExpandSoundPath(tok_sound, out, sizeof(out));
    CHECK(strcmp(out, "player/pain1.wav") == 0);

    /* Localization message lookup (1-based lines with optional #wav) */
    const char *msg_table =
        "Silverspring Docks\r\n"
        "A plague has fallen upon Silverspring#corvus/nar1.wav\r\n"
        "You found the Red Staff\n";
    char text[128], wav[64];
    CHECK(H2_LookupMessageLine(msg_table, strlen(msg_table), 1, text, sizeof(text), wav, sizeof(wav)));
    CHECK(strcmp(text, "Silverspring Docks") == 0 && wav[0] == '\0');
    CHECK(H2_LookupMessageLine(msg_table, strlen(msg_table), 2, text, sizeof(text), wav, sizeof(wav)));
    CHECK(strcmp(text, "A plague has fallen upon Silverspring") == 0);
    CHECK(strcmp(wav, "corvus/nar1.wav") == 0);
    CHECK(!H2_LookupMessageLine(msg_table, strlen(msg_table), 0, text, sizeof(text), wav, sizeof(wav)));
    CHECK(!H2_LookupMessageLine(msg_table, strlen(msg_table), 99, text, sizeof(text), wav, sizeof(wav)));

    /* Surface flag normalization: material bit 25 MUST NOT become SURF_ALPHATEST! */
    uint32_t stone_surf = (2u << H2_SURF_MATERIAL_SHIFT) | SURF_LIGHT; /* bit 25 set! */
    uint32_t norm_stone = H2_NormalizeSurfFlags(stone_surf);
    CHECK((norm_stone & SURF_ALPHATEST) == 0);
    CHECK((norm_stone & SURF_LIGHT) != 0);
    CHECK(strcmp(H2_MaterialNameForSurfFlags(stone_surf), "stone") == 0);

    uint32_t alpha_surf = H2_SURF_ALPHA_TEXTURE | (3u << H2_SURF_MATERIAL_SHIFT);
    uint32_t norm_alpha = H2_NormalizeSurfFlags(alpha_surf);
    CHECK((norm_alpha & SURF_ALPHATEST) != 0);
    CHECK((norm_alpha & H2_SURF_MATERIAL_MASK) == SURF_ALPHATEST);
    CHECK(strcmp(H2_MaterialNameForSurfFlags(alpha_surf), "wood") == 0);
    return 0;
}

/* -------------------------------------------------------------------------
 * 4. Protocol 51 wire & .dm2 codec round-trips + bounds checks
 * ------------------------------------------------------------------------- */
static int test_protocol_51_codec(void)
{
    byte storage[8192];
    sizebuf_t sb;

    /* ServerData round-trip */
    SZ_Init(&sb, storage, sizeof(storage), "h2_sd");
    h2_proto_serverdata_t sd_in, sd_out;
    memset(&sd_in, 0, sizeof(sd_in));
    sd_in.protocol = H2_PROTOCOL_VERSION;
    sd_in.servercount = 42;
    sd_in.attractloop = 1;
    Q_strlcpy(sd_in.gamedir, "base", sizeof(sd_in.gamedir));
    sd_in.playernum = 0;
    Q_strlcpy(sd_in.levelname, "Silverspring Docks", sizeof(sd_in.levelname));
    CHECK(H2_Proto_WriteServerData(&sb, &sd_in));
    sb.readcount = 0;
    CHECK(H2_Proto_ReadServerData(&sb, &sd_out));
    CHECK(sd_out.protocol == H2_PROTOCOL_VERSION && sd_out.servercount == 42);
    CHECK(strcmp(sd_out.gamedir, "base") == 0 && strcmp(sd_out.levelname, "Silverspring Docks") == 0);

    /* Reject bad protocol */
    SZ_Clear(&sb);
    sd_in.protocol = 34;
    CHECK(H2_Proto_WriteServerData(&sb, &sd_in));
    sb.readcount = 0;
    CHECK(!H2_Proto_ReadServerData(&sb, &sd_out));

    /* 1860-slot configstrings */
    SZ_Clear(&sb);
    CHECK(H2_Proto_WriteConfigstring(&sb, H2_MAX_CONFIGSTRINGS - 1, "last_slot"));
    CHECK(!H2_Proto_WriteConfigstring(&sb, H2_MAX_CONFIGSTRINGS, "oob_slot"));
    sb.readcount = 0;
    int cs_idx = -1;
    char cs_val[128] = { 0 };
    CHECK(H2_Proto_ReadConfigstring(&sb, &cs_idx, cs_val, sizeof(cs_val)));
    CHECK(cs_idx == H2_MAX_CONFIGSTRINGS - 1 && strcmp(cs_val, "last_slot") == 0);

    /* Entity delta with 16-node fmnodeinfo + scale */
    h2_entity_state_t e_from, e_to, e_dec;
    memset(&e_from, 0, sizeof(e_from));
    memset(&e_to, 0, sizeof(e_to));
    e_to.number = 7;
    VectorSet(e_to.origin, 128.5f, -64.25f, 32.0f);
    VectorSet(e_to.angles, 10.0f, 180.0f, 0.0f);
    e_to.modelindex = 255;
    e_to.frame = 14;
    e_to.skinnum = 2;
    e_to.scale = 1.25f;
    e_to.fmnodeinfo[3].flags = H2_FMNI_NO_DRAW;
    e_to.fmnodeinfo[15].flags = H2_FMNI_USE_SKIN | H2_FMNI_NO_DRAW;
    e_to.fmnodeinfo[15].skin = 5;
    e_to.fmnodeinfo[15].frame = 9;
    e_to.fmnodeinfo[15].color = COLOR_RGBA(255, 0, 0, 200).u32;

    SZ_Clear(&sb);
    CHECK(H2_Proto_WriteEntityDelta(&sb, &e_from, &e_to, true, false));
    sb.readcount = 0;
    bool removed = true;
    CHECK(H2_Proto_ReadEntityDelta(&sb, &e_from, &e_dec, &removed));
    CHECK(!removed && e_dec.number == 7 && e_dec.modelindex == 255 && e_dec.frame == 14);
    CHECK_NEAR(e_dec.origin[0], 128.5f, 0.01f);
    CHECK_NEAR(e_dec.scale, 1.25f, 0.01f);
    CHECK(e_dec.fmnodeinfo[3].flags == H2_FMNI_NO_DRAW);
    CHECK(e_dec.fmnodeinfo[15].skin == 5 && e_dec.fmnodeinfo[15].frame == 9 &&
          e_dec.fmnodeinfo[15].color == COLOR_RGBA(255, 0, 0, 200).u32);

    /* Player state delta with 64 stats (including stats[34] armor & stats[63]) */
    h2_player_state_t ps_from, ps_to, ps_dec;
    memset(&ps_from, 0, sizeof(ps_from));
    memset(&ps_to, 0, sizeof(ps_to));
    ps_to.pmove.pm_type = PM_NORMAL;
    ps_to.pmove.origin[0] = 800; ps_to.pmove.origin[1] = -400; ps_to.pmove.origin[2] = 160;
    ps_to.pmove.gravity = H2_DEFAULT_GRAVITY;
    ps_to.fov = 90.0f;
    ps_to.stats[1] = 100;  /* health */
    ps_to.stats[34] = 12;  /* armor icon */
    ps_to.stats[35] = 75;  /* armor value */
    ps_to.stats[63] = 512; /* highest stat */

    SZ_Clear(&sb);
    CHECK(H2_Proto_WritePlayerStateDelta(&sb, &ps_from, &ps_to));
    sb.readcount = 0;
    CHECK(H2_Proto_ReadPlayerStateDelta(&sb, &ps_from, &ps_dec));
    CHECK(ps_dec.pmove.gravity == H2_DEFAULT_GRAVITY && ps_dec.pmove.origin[0] == 800);
    CHECK(ps_dec.stats[1] == 100 && ps_dec.stats[34] == 12 && ps_dec.stats[35] == 75 && ps_dec.stats[63] == 512);

    /* Client Effects packet */
    h2_proto_effect_t fx_in, fx_out;
    memset(&fx_in, 0, sizeof(fx_in));
    fx_in.op = H2_SVC_PERSISTANT_EFFECT;
    fx_in.ent_num = 19;
    fx_in.fx_type = H2_FX_TORCH_FLAME;
    fx_in.fx_flags = 0x05;
    VectorSet(fx_in.origin, 10.0f, 20.0f, 30.0f);
    fx_in.param_b = 7;
    fx_in.param_s = -42;
    VectorSet(fx_in.param_v, 0.0f, 0.0f, 1.0f);

    SZ_Clear(&sb);
    CHECK(H2_Proto_WriteEffect(&sb, &fx_in));
    sb.readcount = 0;
    CHECK(H2_Proto_ReadEffect(&sb, &fx_out));
    CHECK(fx_out.op == H2_SVC_PERSISTANT_EFFECT && fx_out.ent_num == 19 && fx_out.fx_type == H2_FX_TORCH_FLAME);
    CHECK(fx_out.param_b == 7 && fx_out.param_s == -42);

    /* 36-byte usercmd delta */
    h2_usercmd_t u_from, u_to, u_dec;
    memset(&u_from, 0, sizeof(u_from));
    memset(&u_to, 0, sizeof(u_to));
    u_to.msec = 16;
    u_to.buttons = H2_BUTTON_ATTACK | H2_BUTTON_DEFEND | H2_BUTTON_ACTION;
    u_to.angles[1] = 16384;
    u_to.aimangles[0] = -2048;
    u_to.forwardmove = 400;
    u_to.sidemove = -200;
    u_to.upmove = 100;
    u_to.lightlevel = 128;

    SZ_Clear(&sb);
    CHECK(H2_Proto_WriteUsercmdDelta(&sb, &u_from, &u_to));
    sb.readcount = 0;
    CHECK(H2_Proto_ReadUsercmdDelta(&sb, &u_from, &u_dec));
    CHECK(u_dec.msec == 16 && u_dec.buttons == u_to.buttons);
    CHECK(u_dec.angles[1] == 16384 && u_dec.aimangles[0] == -2048);
    CHECK(u_dec.forwardmove == 400 && u_dec.sidemove == -200 && u_dec.lightlevel == 128);

    /* .dm2 demo block framing */
    SZ_Clear(&sb);
    const byte payload[5] = { 1, 2, 3, 4, 5 };
    CHECK(H2_Proto_WriteDemoBlock(&sb, payload, sizeof(payload)));
    sb.readcount = 0;
    byte read_payload[16] = { 0 };
    uint32_t read_len = 0;
    CHECK(H2_Proto_ReadDemoBlock(&sb, read_payload, sizeof(read_payload), &read_len));
    CHECK(read_len == sizeof(payload) && memcmp(read_payload, payload, sizeof(payload)) == 0);
    /* Reject oversize / truncated demo block */
    SZ_Clear(&sb);
    byte bogus_hdr[4];
    WL32(bogus_hdr, H2_PROTO_MAX_DEMO_BLOCK + 1u);
    SZ_Write(&sb, bogus_hdr, 4);
    sb.readcount = 0;
    CHECK(!H2_Proto_ReadDemoBlock(&sb, read_payload, sizeof(read_payload), &read_len));
    return 0;
}

/* -------------------------------------------------------------------------
 * 5. Retail Heretic II server.ssv (64B comment) & <map>.sv2 (123,136 bytes)
 * ------------------------------------------------------------------------- */
static int test_heretic2_savegames(void)
{
    CHECK(H2_SAVE_SV2_SIZE == 123136u);

    h2_server_save_t in, out;
    memset(&in, 0, sizeof(in));
    Q_strlcpy(in.comment, "Silverspring Docks - QuickSave", sizeof(in.comment));
    Q_strlcpy(in.mapcmd, "ssdocks", sizeof(in.mapcmd));
    in.is_autosave = false;
    in.num_cvars = 2;
    Q_strlcpy(in.cvars[0].name, "skill", sizeof(in.cvars[0].name));
    Q_strlcpy(in.cvars[0].value, "1", sizeof(in.cvars[0].value));
    Q_strlcpy(in.cvars[1].name, "coop", sizeof(in.cvars[1].name));
    Q_strlcpy(in.cvars[1].value, "0", sizeof(in.cvars[1].value));

    byte ssv[4096];
    size_t ssv_len = SV_Heretic2Save_WriteServer(&in, ssv, sizeof(ssv));
    CHECK(ssv_len == H2_SAVE_HEADER_SIZE + 2u * CLASSIC_SAVE_CVAR_PAIR_SIZE);
    CHECK(SV_Heretic2Save_ParseServer(ssv, ssv_len, &out));
    CHECK(strcmp(out.comment, in.comment) == 0 && strcmp(out.mapcmd, "ssdocks") == 0);
    CHECK(out.num_cvars == 2 && strcmp(out.cvars[0].name, "skill") == 0 && strcmp(out.cvars[0].value, "1") == 0);
    /* Reject truncated server.ssv */
    CHECK(!SV_Heretic2Save_ParseServer(ssv, H2_SAVE_HEADER_SIZE - 1, &out));

    /* 123,136-byte .sv2 level header round-trip */
    char (*cs_in)[64] = calloc(H2_SAVE_MAX_CONFIGSTRINGS, 64);
    char (*cs_out)[64] = calloc(H2_SAVE_MAX_CONFIGSTRINGS, 64);
    byte *sv2 = calloc(1, H2_SAVE_SV2_SIZE);
    CHECK(cs_in && cs_out && sv2);

    Q_strlcpy(cs_in[H2_CS_NAME], "Silverspring Docks", 64);
    Q_strlcpy(cs_in[H2_CS_SKY], "ss", 64);
    Q_strlcpy(cs_in[H2_CS_MODELS + 1], "maps/ssdocks.bsp", 64);
    /* Verify multi-slot contiguous CS_STATUSBAR (>64 bytes) survives .sv2 round-trip intact */
    const char *long_sb =
        "yb -74 xl 16 bar 8 16 60 if 24 yb -64 xl 48 pic 24 endif "
        "yb -50 xr -52 pic 0 yb -28 xr -48 num 3 1 if 26 yb -64 xr -96 pic 26 endif";
    Q_strlcpy(&cs_in[H2_CS_STATUSBAR][0], long_sb, H2_CS_STATUSBAR_COUNT * 64u);
    Q_strlcpy(cs_in[H2_SAVE_MAX_CONFIGSTRINGS - 1], "tail_cs", 64);

    byte portals_in[CLASSIC_SAVE_PORTAL_BYTES];
    byte portals_out[CLASSIC_SAVE_PORTAL_BYTES];
    memset(portals_in, 0, sizeof(portals_in));
    portals_in[0] = 0x05; /* portals 0 & 2 open */
    portals_in[15] = 0x80;

    CHECK(SV_Heretic2Save_WriteLevelHeader(&cs_in[0][0], H2_SAVE_MAX_CONFIGSTRINGS, 64,
                                           portals_in, sizeof(portals_in), sv2, H2_SAVE_SV2_SIZE));
    CHECK(SV_Heretic2Save_ParseLevelHeader(sv2, H2_SAVE_SV2_SIZE,
                                           &cs_out[0][0], H2_SAVE_MAX_CONFIGSTRINGS, 64,
                                           portals_out, sizeof(portals_out)));
    CHECK(strcmp(cs_out[H2_CS_NAME], "Silverspring Docks") == 0);
    CHECK(strcmp(cs_out[H2_CS_MODELS + 1], "maps/ssdocks.bsp") == 0);
    CHECK(strcmp(&cs_out[H2_CS_STATUSBAR][0], long_sb) == 0);
    CHECK(strcmp(cs_out[H2_SAVE_MAX_CONFIGSTRINGS - 1], "tail_cs") == 0);
    CHECK(memcmp(portals_in, portals_out, sizeof(portals_in)) == 0);
    /* Reject wrong size */
    CHECK(!SV_Heretic2Save_ParseLevelHeader(sv2, H2_SAVE_SV2_SIZE - 4,
                                            &cs_out[0][0], H2_SAVE_MAX_CONFIGSTRINGS, 64,
                                            portals_out, sizeof(portals_out)));

    free(cs_in);
    free(cs_out);
    free(sv2);
    return 0;
}

/* -------------------------------------------------------------------------
 * 6. Heretic II Pmove sanity (gravity 675, movement integration)
 * ------------------------------------------------------------------------- */
static void dummy_h2_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end, h2_trace_t *tr)
{
    (void)start; (void)mins; (void)maxs;
    memset(tr, 0, sizeof(*tr));
    tr->fraction = 1.0f;
    VectorCopy(end, tr->endpos);
}

static int dummy_h2_pointcontents(vec3_t point)
{
    (void)point;
    return 0;
}

static int test_heretic2_pmove(void)
{
    h2_pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = PM_NORMAL;
    pm.s.gravity = H2_DEFAULT_GRAVITY;
    pm.s.origin[2] = 800; /* 100 units up */
    VectorSet(pm.mins, -14.0f, -14.0f, -34.0f);
    VectorSet(pm.maxs,  14.0f,  14.0f,  25.0f);
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 200;
    pm.trace = dummy_h2_trace;
    pm.pointcontents = dummy_h2_pointcontents;

    Heretic2_Pmove(&pm, 1);
    CHECK(pm.s.velocity[2] < 0); /* gravity pulled player down */
    CHECK(pm.s.origin[0] > 0 && pm.s.origin[2] < 800);

    /* Classic G3PM_FREEZE (4) must freeze movement completely */
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = G3PM_FREEZE;
    pm.s.gravity = H2_DEFAULT_GRAVITY;
    pm.s.origin[0] = 400;
    pm.s.origin[2] = 800;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 200;
    pm.trace = dummy_h2_trace;
    pm.pointcontents = dummy_h2_pointcontents;
    Heretic2_Pmove(&pm, 1);
    CHECK(pm.s.origin[0] == 400 && pm.s.origin[2] == 800);

    /* Classic G3PM_SPECTATOR (1) must free-fly forward without gravity drop */
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = G3PM_SPECTATOR;
    pm.s.gravity = H2_DEFAULT_GRAVITY;
    pm.s.origin[2] = 800;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 200;
    pm.trace = dummy_h2_trace;
    pm.pointcontents = dummy_h2_pointcontents;
    Heretic2_Pmove(&pm, 1);
    CHECK(pm.s.origin[0] > 0 && pm.s.origin[2] == 800);

    /* Signed int16 wrap and symmetric [-89, +89] pitch clamp */
    pm.cmd.angles[PITCH] = (int16_t)ANGLE2SHORT(-120.0f);
    pm.cmd.angles[YAW]   = 20000;
    pm.s.delta_angles[YAW] = 20000; /* wraps to (int16_t)40000 == -25536 (~-140.27 deg) */
    Heretic2_Pmove(&pm, 1);
    CHECK(fabsf(pm.viewangles[PITCH] - (-89.0f)) < 0.05f);
    CHECK(pm.viewangles[YAW] < -139.0f && pm.viewangles[YAW] > -141.0f);

    pm.cmd.angles[PITCH] = (int16_t)ANGLE2SHORT(120.0f);
    Heretic2_Pmove(&pm, 1);
    CHECK(fabsf(pm.viewangles[PITCH] - 89.0f) < 0.05f);
    return 0;
}

static int test_heretic2_additive_crosshair_alpha(void)
{
    /* Simulate a 2x2 Heretic II additive crosshair_1.m8 (black background + dim red peak 78) */
    byte rgba[4 * 4] = {
        0,  0, 0, 255,   78, 0, 0, 255,
        39, 0, 0, 255,   0,  0, 0, 255,
    };
    CHECK(H2_ApplyAdditivePicAlpha(rgba, 2, 2));
    CHECK(rgba[0 * 4 + 3] == 0);   /* black background becomes transparent */
    CHECK(rgba[1 * 4 + 3] == 255); /* peak becomes opaque */
    CHECK(rgba[1 * 4 + 0] == 255); /* normalized peak red */
    CHECK(rgba[2 * 4 + 3] >= 126 && rgba[2 * 4 + 3] <= 129);
    CHECK(rgba[3 * 4 + 3] == 0);

    /* All-black buffer produces false without dividing by zero */
    byte empty[4] = { 0, 0, 0, 255 };
    CHECK(!H2_ApplyAdditivePicAlpha(empty, 1, 1));
    return 0;
}

int main(void)
{
    if (test_m8_and_m32() != 0) return 1;
    if (test_flex_model() != 0) return 1;
    if (test_fnt_bk_paths_messages_surfflags() != 0) return 1;
    if (test_protocol_51_codec() != 0) return 1;
    if (test_heretic2_savegames() != 0) return 1;
    if (test_heretic2_pmove() != 0) return 1;
    if (test_heretic2_additive_crosshair_alpha() != 0) return 1;

    printf("heretic2_compat_tests: PASS (.m8/.m32/.fm/.fnt/.bk, surf flags, Protocol 51, saves, pmove, additive crosshair verified)\n");
    return 0;
}
