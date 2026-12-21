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

#include "format/anachronox.h"
#include "format/anox_model.h"
#include "format/md2.h"
#include "common/intreadwrite.h"

#include <zlib.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Stubs for standalone codec tests without linking common.c */
static char s_last_err[256];
void Com_SetLastError(const char *msg)
{
    Q_strlcpy(s_last_err, msg ? msg : "", sizeof(s_last_err));
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

void q_noreturn Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    (void)fmt;
    abort();
}

static uint32_t f32_bits(float v)
{
    uint32_t u = 0;
    memcpy(&u, &v, sizeof(u));
    return u;
}

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            return 1;                                                             \
        }                                                                         \
    } while (0)

static int test_adat_container(void)
{
    CHECK(strcmp(Anox_AdatVirtualPrefix("MAPS.dat"), "maps/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("textures.DAT"), "textures/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("MODELS.dat"), "models/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("GRAPHICS.dat"), "graphics/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("SOUND.dat"), "sound/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("GAMEFLOW.dat"), "gameflow/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("OBJECTS.dat"), "objects/") == 0);
    CHECK(strcmp(Anox_AdatVirtualPrefix("BATTLE.dat"), "battle/") == 0);
    CHECK(Anox_AdatVirtualPrefix("custom.dat") == NULL);

    byte hdr[16] = { 'A', 'D', 'A', 'T' };
    WL32(hdr + 4, 256u);
    WL32(hdr + 8, ANOX_ADAT_ENTRY_SIZE * 2u);
    WL32(hdr + 12, ANOX_ADAT_VERSION);

    uint32_t dofs = 0, dlen = 0, cnt = 0;
    CHECK(Anox_ValidateAdatHeader(hdr, 256u + ANOX_ADAT_ENTRY_SIZE * 2u, &dofs, &dlen, &cnt));
    CHECK(dofs == 256u && dlen == ANOX_ADAT_ENTRY_SIZE * 2u && cnt == 2u);

    /* Reject bad version, bad magic, unaligned dirlen, and truncated file */
    byte bad[16];
    memcpy(bad, hdr, 16);
    WL32(bad + 12, 8u);
    CHECK(!Anox_ValidateAdatHeader(bad, 1024u, &dofs, &dlen, &cnt));
    memcpy(bad, hdr, 16);
    bad[0] = 'X';
    CHECK(!Anox_ValidateAdatHeader(bad, 1024u, &dofs, &dlen, &cnt));
    memcpy(bad, hdr, 16);
    WL32(bad + 8, 100u);
    CHECK(!Anox_ValidateAdatHeader(bad, 1024u, &dofs, &dlen, &cnt));
    CHECK(!Anox_ValidateAdatHeader(hdr, 300u, &dofs, &dlen, &cnt));

    /* Directory entry validation */
    byte rec[ANOX_ADAT_ENTRY_SIZE];
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "whitendon\\snowpath.tga", 22);
    WL32(rec + 128, 16u);
    WL32(rec + 132, 128u);
    WL32(rec + 136, 64u);
    WL32(rec + 140, 0x12345678u);

    anox_adat_entry_t e;
    CHECK(Anox_ParseAdatEntry(rec, 256u, &e));
    CHECK(strcmp(e.name, "whitendon/snowpath.tga") == 0);
    CHECK(e.filepos == 16u && e.uncomp_len == 128u && e.comp_len == 64u);

    /* Reject out-of-bounds entry & path traversal */
    CHECK(!Anox_ParseAdatEntry(rec, 50u, &e));
    memset(rec, 0, 128);
    memcpy(rec, "../escape.tga", 13);
    CHECK(!Anox_ParseAdatEntry(rec, 256u, &e));

    /* Zlib round-trip & corrupt stream rejection */
    const char *payload = "Anachronox ADAT zlib compression verification payload 1234567890!";
    size_t plen = strlen(payload);
    byte zbuf[256];
    uLongf zlen = sizeof(zbuf);
    CHECK(compress(zbuf, &zlen, (const Bytef *)payload, (uLong)plen) == Z_OK);
    byte outbuf[256];
    memset(outbuf, 0, sizeof(outbuf));
    CHECK(Anox_DecompressZlib(zbuf, (size_t)zlen, outbuf, plen));
    CHECK(memcmp(outbuf, payload, plen) == 0);
    CHECK(!Anox_DecompressZlib(zbuf, (size_t)zlen, outbuf, plen + 5));
    zbuf[4] ^= 0xFFu;
    CHECK(!Anox_DecompressZlib(zbuf, (size_t)zlen, outbuf, plen));
    return 0;
}

static int test_bsp_surface_flags_and_texinfo(void)
{
    /* High bits colliding with Q2RE SURF_N64_UV / SCROLL must be stripped */
    uint32_t raw_grate = 0x10000000u | 0x40000000u | 0x00000400u | SURF_LIGHT;
    uint32_t clean = Anox_SanitizeSurfFlags(raw_grate, "levant/grate3");
    CHECK((clean & (SURF_N64_UV | SURF_N64_SCROLL_X | SURF_N64_SCROLL_Y)) == 0u);
    CHECK((clean & SURF_LIGHT) != 0u);

    /* whitendon/Sky (0x84 = SURF_NODRAW | SURF_SKY) must clear SURF_NODRAW */
    uint32_t sky = Anox_SanitizeSurfFlags(SURF_NODRAW | SURF_SKY, "whitendon/Sky");
    CHECK((sky & SURF_SKY) != 0u);
    CHECK((sky & SURF_NODRAW) == 0u);

    /* clip / clear / null faces must become SURF_NODRAW */
    CHECK((Anox_SanitizeSurfFlags(0u, "baseanox/clear") & SURF_NODRAW) != 0u);
    CHECK((Anox_SanitizeSurfFlags(0u, "WARSHIPBAY/CLIP") & SURF_NODRAW) != 0u);
    CHECK((Anox_SanitizeSurfFlags(0u, "baseanox/null") & SURF_NODRAW) != 0u);

    /* textureinfo.dat parsing (#material section headers) */
    const char *ti_text =
        "#snow\n"
        "whitendon/snowpath\n"
        "#metal\n"
        "levant/grate3\n"
        "#stone\n"
        "bricks/cobble\n";
    anox_texinfo_table_t tbl;
    CHECK(Anox_ParseTextureInfo(ti_text, strlen(ti_text), &tbl));
    CHECK(tbl.count == 3u);
    CHECK(Anox_LookupTextureMaterial(&tbl, "whitendon/snowpath") == ANOX_MAT_SNOW);
    CHECK(Anox_LookupTextureMaterial(&tbl, "levant/grate3") == ANOX_MAT_METAL);
    CHECK(Anox_LookupTextureMaterial(&tbl, "bricks/cobble") == ANOX_MAT_STONE);
    CHECK(Anox_LookupTextureMaterial(&tbl, "missing/tex") == ANOX_MAT_DEFAULT);
    Anox_FreeTextureInfo(&tbl);

    /* Surface-flag material classification */
    CHECK(Anox_MaterialFromSurfFlags(0x00008000u) == ANOX_MAT_SNOW);
    CHECK(Anox_MaterialFromSurfFlags(0x00000400u) == ANOX_MAT_WOOD);
    CHECK(Anox_MaterialFromSurfFlags(0x00000800u) == ANOX_MAT_METAL);
    CHECK(Anox_MaterialFromSurfFlags(0x00001000u) == ANOX_MAT_STONE);
    CHECK(Anox_MaterialFromSurfFlags(SURF_WARP) == ANOX_MAT_WATER);
    CHECK(Anox_MaterialFromSurfFlags(0u) == ANOX_MAT_DEFAULT);
    return 0;
}

static bool mock_atd_rgba_loader(const char *vpath, byte **out_rgba, int *out_w, int *out_h, void *user)
{
    (void)user;
    int w = 4, h = 4;
    if (strstr(vpath, "pal")) {
        w = 16; h = 16;
    }
    byte *px = (byte *)malloc((size_t)w * (size_t)h * 4u);
    if (!px) return false;
    for (int i = 0; i < w * h; i++) {
        px[i * 4 + 0] = (byte)(strstr(vpath, "pal") ? (i & 255) : 120);
        px[i * 4 + 1] = (byte)(strstr(vpath, "mother") ? 60 : 180);
        px[i * 4 + 2] = 40;
        px[i * 4 + 3] = 255;
    }
    *out_rgba = px;
    *out_w = w;
    *out_h = h;
    return true;
}

static int test_atd_and_bmp(void)
{
    /* 1. ATD1 animation (!bitmap section header format) */
    const char *atd_anim =
        "ATD1\n"
        "type = animation\n"
        "!bitmap\n"
        "file = \"boots1_01.tga\"\n";
    anox_atd_desc_t desc;
    CHECK(Anox_ParseATD(atd_anim, strlen(atd_anim), &desc));
    CHECK(desc.type == ANOX_ATD_ANIMATION);
    CHECK(strcmp(desc.primary_bitmap, "boots1_01.tga") == 0);
    byte *rgba = NULL;
    int w = 0, h = 0;
    bool has_alpha = false;
    CHECK(Anox_SynthesizeATD(&desc, mock_atd_rgba_loader, free, NULL, malloc, &rgba, &w, &h, &has_alpha));
    CHECK(rgba && w == 4 && h == 4 && !has_alpha);
    free(rgba);

    /* 2. ATD1 interform (e.g. proc_lava.atd) */
    const char *atd_inter =
        "ATD1\n"
        "type = interform\n"
        "mother = \"levant/lava_mother.png\"\n"
        "father = \"levant/lava_father.png\"\n"
        "palette = \"levant/lava_pal.png\"\n";
    CHECK(Anox_ParseATD(atd_inter, strlen(atd_inter), &desc));
    CHECK(desc.type == ANOX_ATD_INTERFORM);
    CHECK(Anox_SynthesizeATD(&desc, mock_atd_rgba_loader, free, NULL, malloc, &rgba, &w, &h, &has_alpha));
    CHECK(rgba && w == 64 && h == 64);
    free(rgba);

    /* 3. ATD1 whitenoise */
    const char *atd_noise = "ATD1\ntype = whitenoise\nwidth = 16\nheight = 16\n";
    CHECK(Anox_ParseATD(atd_noise, strlen(atd_noise), &desc));
    CHECK(desc.type == ANOX_ATD_WHITENOISE);
    CHECK(Anox_SynthesizeATD(&desc, NULL, NULL, NULL, malloc, &rgba, &w, &h, &has_alpha));
    CHECK(rgba && w == 16 && h == 16 && !has_alpha);
    free(rgba);

    /* 4. 24-bit bottom-up BMP decode */
    byte bmp[54 + 16]; /* 2x2 * 24-bit (row stride padded to 8 bytes -> 16 bytes) */
    memset(bmp, 0, sizeof(bmp));
    bmp[0] = 'B'; bmp[1] = 'M';
    WL32(bmp + 2, (uint32_t)sizeof(bmp));
    WL32(bmp + 10, 54u);
    WL32(bmp + 14, 40u);
    WL32(bmp + 18, 2u);
    WL32(bmp + 22, 2u);
    WL16(bmp + 26, 1u);
    WL16(bmp + 28, 24u);
    /* Bottom row (y=1): blue pixel (BGR = 255,0,0), green pixel (BGR = 0,255,0) */
    bmp[54 + 0] = 255; bmp[54 + 1] = 0;   bmp[54 + 2] = 0;
    bmp[54 + 3] = 0;   bmp[54 + 4] = 255; bmp[54 + 5] = 0;
    /* Top row (y=0): red pixel (BGR = 0,0,255), white pixel */
    bmp[54 + 8] = 0;   bmp[54 + 9] = 0;   bmp[54 + 10] = 255;
    bmp[54 + 11] = 255; bmp[54 + 12] = 255; bmp[54 + 13] = 255;

    CHECK(Anox_DecodeBMP(bmp, sizeof(bmp), malloc, &rgba, &w, &h, &has_alpha));
    CHECK(w == 2 && h == 2 && !has_alpha);
    CHECK(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 255); /* top-left red */
    CHECK(rgba[8] == 0 && rgba[9] == 0 && rgba[10] == 255 && rgba[11] == 255); /* bottom-left blue */
    free(rgba);

    /* Reject truncated BMP */
    CHECK(!Anox_DecodeBMP(bmp, 30u, malloc, &rgba, &w, &h, &has_alpha));
    return 0;
}

static void build_synthetic_anox_md2(uint32_t ver_hi, byte **out_buf, size_t *out_len)
{
    /* 2-surface MD2 v15 with 6 vertices (2 triangles, 1 per surface) and 2 frames */
    const uint32_t num_skins = 2u;
    const uint32_t num_xyz = 6u;
    const uint32_t num_frames = 2u;
    const uint32_t vbytes = (ver_hi == 0u) ? 5u : ((ver_hi == 1u) ? 6u : 8u);
    const uint32_t framesize = 40u + num_xyz * vbytes;

    /* 2 glcmd strips (each 3 verts = 1 + 3*3 = 10 dwords) + terminator (1 dword) = 21 dwords */
    const uint32_t num_glcmds = 21u;
    const uint32_t ofs_skins = ANOX_MD2_HEADER_SIZE;
    const uint32_t ofs_frames = ofs_skins + num_skins * 64u;
    const uint32_t ofs_glcmds = ofs_frames + num_frames * framesize;
    const uint32_t ofs_surfaces = ofs_glcmds + num_glcmds * 4u;
    const uint32_t total = ofs_surfaces + 2u * 2u;

    byte *buf = (byte *)calloc(1, total);
    WL32(buf + 0, MD2_IDENT);
    WL32(buf + 4, (ver_hi << 16) | ANOX_MD2_VERSION);
    WL32(buf + 8, 64u);
    WL32(buf + 12, 64u);
    WL32(buf + 16, framesize);
    WL32(buf + 20, num_skins);
    WL32(buf + 24, num_xyz);
    WL32(buf + 28, 0u);
    WL32(buf + 32, 2u);
    WL32(buf + 36, num_glcmds);
    WL32(buf + 40, num_frames);
    WL32(buf + 44, ofs_skins);
    WL32(buf + 48, ofs_frames);
    WL32(buf + 52, ofs_frames);
    WL32(buf + 56, ofs_frames);
    WL32(buf + 60, ofs_glcmds);
    WL32(buf + 64, total);
    WL32(buf + 68, 2u); /* num_surfaces */
    WL32(buf + 72, ofs_surfaces);

    memcpy(buf + ofs_skins + 0, "head.bmp", 8);
    memcpy(buf + ofs_skins + 64, "torso.bmp", 9);

    const float pts[6][3] = {
        { 0.0f, 0.0f, 0.0f }, { 0.0f, 10.0f, 0.0f }, { 10.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 20.0f }, { 0.0f, 10.0f, 20.0f }, { 10.0f, 0.0f, 20.0f }
    };
    const char *fnames[2] = { "amb_a_001", "walk_001" };

    for (uint32_t f = 0; f < num_frames; f++) {
        byte *fp = buf + ofs_frames + f * framesize;
        WL32(fp + 0, f32_bits(1.0f));
        WL32(fp + 4, f32_bits(1.0f));
        WL32(fp + 8, f32_bits(1.0f));
        WL32(fp + 12, f32_bits(0.0f));
        WL32(fp + 16, f32_bits(0.0f));
        WL32(fp + 20, f32_bits((float)f * 2.0f));
        memcpy(fp + 24, fnames[f], strlen(fnames[f]));

        byte *vp = fp + 40;
        for (uint32_t v = 0; v < num_xyz; v++, vp += vbytes) {
            uint32_t ix = (uint32_t)pts[v][0];
            uint32_t iy = (uint32_t)pts[v][1];
            uint32_t iz = (uint32_t)pts[v][2];
            if (ver_hi == 0u) {
                vp[0] = (byte)ix; vp[1] = (byte)iy; vp[2] = (byte)iz;
            } else if (ver_hi == 1u) {
                uint32_t p = (ix & 0x7FFu) | ((iy & 0x3FFu) << 11) | ((iz & 0x7FFu) << 21);
                WL32(vp, p);
            } else {
                WL16(vp + 0, (uint16_t)ix);
                WL16(vp + 2, (uint16_t)iy);
                WL16(vp + 4, (uint16_t)iz);
            }
        }
    }

    byte *gp = buf + ofs_glcmds;
    for (uint32_t s = 0; s < 2u; s++) {
        WL32(gp, 3u); gp += 4;
        for (uint32_t k = 0; k < 3u; k++) {
            WL32(gp + 0, f32_bits(k == 2 ? 1.0f : 0.0f));
            WL32(gp + 4, f32_bits(k == 1 ? 1.0f : 0.0f));
            WL32(gp + 8, s * 3u + k);
            gp += 12;
        }
    }
    WL32(gp, 0u);

    WL16(buf + ofs_surfaces + 0, 1u);
    WL16(buf + ofs_surfaces + 2, 1u);

    *out_buf = buf;
    *out_len = total;
}

static int test_md2_v15_and_mda(void)
{
    for (uint32_t ver_hi = 0u; ver_hi <= 2u; ver_hi++) {
        byte *raw = NULL;
        size_t len = 0;
        build_synthetic_anox_md2(ver_hi, &raw, &len);

        anox_baked_model_t baked;
        CHECK(Anox_LoadMD2Baked("models/test/hero.md2", raw, len, &baked) == 0);
        CHECK(baked.num_frames == 2u);
        CHECK(baked.num_meshes == 2u);
        CHECK(baked.meshes[0].num_tris == 1u && baked.meshes[1].num_tris == 1u);
        /* Verify frame 1 Z translation (+2) and outward normal (+Z for CW triangle) */
        CHECK(fabsf(baked.frame_maxs[0][2] - 20.0f) < 0.01f);
        CHECK(fabsf(baked.frame_maxs[1][2] - 22.0f) < 0.01f);
        CHECK(baked.meshes[0].normals[0][2] > 0.9f);

        anox_anim_ranges_t anim;
        CHECK(Anox_ScanMD2AnimRanges(raw, len, &anim));
        CHECK(anim.total_frames == 2);
        CHECK(anim.idle_first == 0 && anim.idle_count == 1);
        CHECK(anim.walk_first == 1 && anim.walk_count == 1);

        Anox_FreeBakedModel(&baked);
        free(raw);
    }

    /* Corrupt/truncated MD2 v15 must fail cleanly */
    byte tiny[16] = { 'I', 'D', 'P', '2' };
    anox_baked_model_t bad;
    CHECK(Anox_LoadMD2Baked("bad.md2", tiny, sizeof(tiny), &bad) < 0);

    /* MDA1 parsing (including multiple skins, alphafunc, and trailing $ANIP blob) */
    const char *mda =
        "MDA1\n"
        "basemodel models\\newface\\boots\\model\\boots.md2\n"
        "headtri 677 623 624\n"
        "profile DFLT\n"
        "{\n"
        "  skin { pass { map \"models/newface/boots/skin/boots1\" alphafunc ge128 } }\n"
        "  skin { pass { map \"models/newface/boots/skin/boots_torso\" } }\n"
        "}\n"
        "$ANIP\nBINARY_GARBAGE_SHOULD_BE_IGNORED\n";
    anox_mda_desc_t mdesc;
    CHECK(Anox_ParseMDA(mda, strlen(mda), &mdesc));
    CHECK(strcmp(mdesc.basemodel, "models/newface/boots/model/boots.md2") == 0);
    CHECK(mdesc.has_headtri && mdesc.headtri[0] == 677);
    CHECK(mdesc.num_skins == 2u);
    CHECK(strcmp(mdesc.skins[0].map_path, "models/newface/boots/skin/boots1") == 0);
    CHECK(mdesc.skins[0].alpha_test);
    CHECK(strcmp(mdesc.skins[1].map_path, "models/newface/boots/skin/boots_torso") == 0);

    /* Round 8: DFLT profile with fewer skins than an earlier profile must zero trailing slots */
    {
        const char *mda_two_profiles =
            "MDA1\n"
            "basemodel models/boots.md2\n"
            "profile ALT1\n"
            "{\n"
            "  skin { pass { map \"skin_a\" } }\n"
            "  skin { pass { map \"skin_b\" } }\n"
            "  skin { pass { map \"skin_c\" } }\n"
            "}\n"
            "profile DFLT\n"
            "{\n"
            "  skin { pass { map \"dflt_a\" } }\n"
            "}\n";
        anox_mda_desc_t d2;
        memset(&d2, 0xAA, sizeof(d2));
        CHECK(Anox_ParseMDA(mda_two_profiles, strlen(mda_two_profiles), &d2));
        CHECK(d2.num_skins == 1u);
        CHECK(strcmp(d2.skins[0].map_path, "dflt_a") == 0);
        CHECK(d2.skins[1].map_path[0] == '\0');
        CHECK(d2.skins[2].map_path[0] == '\0');
    }
    return 0;
}

static int test_rpg_data_parsers(void)
{
    /* entity.dat (canonical 24-column pipe-delimited row) */
    const char *ent_txt =
        "monster_golem|models/monsters/golem.md2|1.2|1.2|1.2|monster|-24|-24|0|24|24|88|shadow|1|60|120|90|0|0|75:2|0|0|75:1|Granite Golem\n"
        "ob_chest|models/objects/chest.md2|1|1|1|object|-16|-16|0|16|16|32|shadow|1|0|0|0|0|0||0|0||Supply Chest\n";
    anox_entity_table_t et;
    CHECK(Anox_ParseEntityTable(ent_txt, strlen(ent_txt), &et));
    CHECK(et.count == 2u);
    const anox_entity_def_t *gd = Anox_FindEntityDef(&et, "monster_golem");
    CHECK(gd != NULL);
    CHECK(strcmp(gd->model_path, "models/monsters/golem.md2") == 0);
    CHECK(fabsf(gd->scale[0] - 1.2f) < 0.01f);
    CHECK(strcmp(gd->target_seq, "75:2") == 0);
    CHECK(strcmp(gd->description, "Granite Golem") == 0);
    Anox_FreeEntityTable(&et);

    /* .gdb RPG database (#monster section format) */
    const char *gdb_txt =
        "#monster Granite Golem\n"
        "{\n"
        "  classname string monster_golem\n"
        "  maxhp int 220\n"
        "  maxenergy int 40\n"
        "  damage string 38\n"
        "  xp_shares float 4.0\n"
        "  buy_value int 80\n"
        "}\n";
    anox_gdb_table_t gt;
    memset(&gt, 0, sizeof(gt));
    CHECK(Anox_ParseGdb(gdb_txt, strlen(gdb_txt), &gt));
    const anox_gdb_object_t *rec = Anox_FindGdbByClass(&gt, "monster_golem");
    CHECK(rec != NULL && rec->maxhp == 220 && rec->maxenergy == 40 && rec->buy_value == 80);
    Anox_FreeGdb(&gt);

    /* APE sequence key & dialogue extraction */
    uint32_t seq_id = 0;
    CHECK(Anox_ParseApeSequenceKey("87:1", &seq_id) && seq_id == 870001u);
    CHECK(Anox_ParseApeSequenceKey("64:1001", &seq_id) && seq_id == 641001u);

    byte ape_blob[128];
    memset(ape_blob, 0, sizeof(ape_blob));
    WL32(ape_blob, 0x013Du); /* Compiled APE version 317 */
    const char *m_cmd = "playlevelmusic mp3/whitendon/whitendon.mp3";
    const char *d_str = "Welcome to Whitendon Village, Boots!";
    memcpy(ape_blob + 8, m_cmd, strlen(m_cmd));
    memcpy(ape_blob + 60, d_str, strlen(d_str));
    anox_ape_data_t ape;
    memset(&ape, 0, sizeof(ape));
    CHECK(Anox_ParseApe(ape_blob, sizeof(ape_blob), &ape));
    CHECK(strstr(ape.level_music, "whitendon") != NULL);
    CHECK(ape.num_dialogues >= 1u);
    Anox_FreeApe(&ape);

    /* .bed battle arena parser (info_battle_manager entity) */
    const char *bed_txt =
        "{\n"
        "\"classname\" \"info_battle_manager\"\n"
        "\"origin\" \"100 200 -64\"\n"
        "\"volumeradius\" \"512\"\n"
        "\"volumeheight\" \"320\"\n"
        "\"music\" \"mp3/hephaestus/levantbattle.mp3\"\n"
        "\"bosses\" \"1\"\n"
        "}\n";
    anox_bed_arena_t bed;
    CHECK(Anox_ParseBed(bed_txt, strlen(bed_txt), &bed));
    CHECK(fabsf(bed.origin[0] - 100.0f) < 0.01f);
    CHECK(fabsf(bed.radius - 512.0f) < 0.01f);
    CHECK(bed.is_boss);

    /* Round 6: .bed keys appearing BEFORE classname "info_battle_manager" must still parse,
     * and non-manager entities must not overwrite parsed arena properties. */
    const char *bed_reordered =
        "{\n"
        "\"origin\" \"999 999 999\"\n"
        "\"classname\" \"info_player_start\"\n"
        "}\n"
        "{\n"
        "\"origin\" \"-32 64 128\"\n"
        "\"angles\" \"0 90 0\"\n"
        "\"volumeradius\" \"640\"\n"
        "\"volumeheight\" \"384\"\n"
        "\"music\" \"mp3/sunder/boss.mp3\"\n"
        "\"bosses\" \"1\"\n"
        "\"classname\" \"info_battle_manager\"\n"
        "}\n";
    CHECK(Anox_ParseBed(bed_reordered, strlen(bed_reordered), &bed));
    CHECK(fabsf(bed.origin[0] - (-32.0f)) < 0.01f && fabsf(bed.origin[1] - 64.0f) < 0.01f);
    CHECK(fabsf(bed.angles[1] - 90.0f) < 0.01f);
    CHECK(fabsf(bed.radius - 640.0f) < 0.01f && fabsf(bed.height - 384.0f) < 0.01f);
    CHECK(strcmp(bed.music, "mp3/sunder/boss.mp3") == 0);
    CHECK(bed.is_boss);

    /* Round 6: 8-bit BMP with 32-bit wraparound hdr_size (14 + hdr_size) must be rejected safely */
    {
        byte bad_bmp[64];
        memset(bad_bmp, 0, sizeof(bad_bmp));
        bad_bmp[0] = 'B'; bad_bmp[1] = 'M';
        WL32(bad_bmp + 10, 54u);         /* data_ofs */
        WL32(bad_bmp + 14, 0xFFFFFFF2u); /* 14 + hdr_size wraps to 0 on 32-bit size_t */
        WL32(bad_bmp + 18, 1u);          /* width */
        WL32(bad_bmp + 22, 1u);          /* height */
        WL16(bad_bmp + 26, 1u);          /* planes */
        WL16(bad_bmp + 28, 8u);          /* bpp = 8 */
        WL32(bad_bmp + 30, 0u);          /* BI_RGB */
        WL32(bad_bmp + 46, 1u);          /* clr_used = 1 */
        byte *rgba = NULL;
        int w = 0, h = 0;
        bool has_alpha = false;
        CHECK(!Anox_DecodeBMP(bad_bmp, sizeof(bad_bmp), malloc, &rgba, &w, &h, &has_alpha));
        CHECK(rgba == NULL);
    }
    return 0;
}

int main(void)
{
    if (test_adat_container() != 0) return 1;
    if (test_bsp_surface_flags_and_texinfo() != 0) return 1;
    if (test_atd_and_bmp() != 0) return 1;
    if (test_md2_v15_and_mda() != 0) return 1;
    if (test_rpg_data_parsers() != 0) return 1;

    printf("anachronox_compat_tests: PASS (ADAT, zlib, IBSP flags, ATD1, BMP, MD2 v15 hi=0/1/2, MDA1, entity.dat, GDB, APE, BED)\n");
    return 0;
}
