/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Unit tests for Kingpin: Life of Crime (1999) compatibility:
  - Frozen 32-bit x86 ABI constants and struct layouts (kingpin_game.h)
  - Clean-room MDX (IDPX v4) multi-subobject model baker & bbox loader
  - Kingpin Protocol 31/32 entity/playerstate/sound wire codec round-trip
  - SV_SkinIndex 3-char non-spanning slot packing (KP_PackSkinIndex)
  - Clean-room Kingpin_Pmove (height, ducking, footsteps, runscale, walls)

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "shared/shared.h"
#include "shared/kingpin_game.h"
#include "common/error.h"
#include "common/intreadwrite.h"
#include "common/kingpin_proto.h"
#include "common/protocol.h"
#include "common/sizebuf.h"
#include "format/mdx.h"
#include "server/kingpin_proxy/kingpin_proxy.h"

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

void *Z_Malloc(size_t size)
{
    return malloc(size ? size : 1);
}

void *Z_Realloc(void *ptr, size_t size)
{
    return realloc(ptr, size ? size : 1);
}

void Z_Free(void *ptr)
{
    free(ptr);
}

size_t FS_NormalizePathBuffer(char *out, const char *in, size_t size)
{
    return Q_strlcpy(out, in ? in : "", size);
}

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

/* -------------------------------------------------------------------------
 * 1. ABI & constant contract checks
 * ------------------------------------------------------------------------- */

static int test_abi_constants(void)
{
    CHECK(PROTOCOL_VERSION_KINGPIN == 31);
    CHECK(PROTOCOL_VERSION_KINGPIN_EXT == 32);
    CHECK(KP_PORT_SERVER == 31510);
    CHECK(KP_GAME_API_VERSION == 3);
    CHECK(KP_MAX_EDICTS == 2048);
    CHECK(KP_MAX_MODELS == 256);
    CHECK(KP_MAX_SOUNDS == 384);
    CHECK(KP_MAX_IMAGES == 256);
    CHECK(KP_MAX_MODEL_PARTS == 8);
    CHECK(KP_MAX_MODELPART_OBJECTS == 8);
    CHECK(KP_MAX_CONFIGSTRINGS == 3104);
    CHECK(KP_CS_MODELS == 32);
    CHECK(KP_CS_SOUNDS == 288);
    CHECK(KP_CS_IMAGES == 672);
    CHECK(KP_CS_MODELSKINS == 928);
    CHECK(KP_CS_LIGHTS == 1184);
    CHECK(KP_CS_ITEMS == 1440);
    CHECK(KP_CS_PLAYERSKINS == 1696);
    CHECK(KP_CS_LIGHTFLARES == 1952);
    CHECK(KP_CS_JUNIORS == 2080);
    CHECK(KP_CS_GENERAL == 2592);
    CHECK(sizeof(dmdxheader_t) == 92u);
    CHECK(sizeof(dmdxtrivertx_t) == 4u);
    CHECK(sizeof(mdx_frame_bbox_t) == 24u);

    /* Kingpin SVF/RDF isolation: KP_SVF_PROP (0x08) must not cross into KEX SVF_PLAYER,
     * and Kingpin rdflags (PAUSED/NOLERP/SKINPLUS) must not cross into Q2 RDF_IR/UV/TELEPORT. */
    CHECK((KP_SVF_ENGINE_MASK & KP_SVF_PROP) == 0);
    CHECK(KP_SVF_ENGINE_MASK == (KP_SVF_NOCLIENT | KP_SVF_DEADMONSTER | KP_SVF_MONSTER));
    CHECK(KP_RDF_ENGINE_MASK == (RDF_UNDERWATER | RDF_NOWORLDMODEL));
    CHECK((KP_RDF_ENGINE_MASK & (KP_RDF_PAUSED | KP_RDF_NOLERP | KP_RDF_SKINPLUS)) == 0);
    return 0;
}

/* -------------------------------------------------------------------------
 * 2. Synthetic MDX (IDPX v4) builder, baker, bbox & fuzz tests
 * ------------------------------------------------------------------------- */

static void write_le32(byte *p, uint32_t v)
{
    WL32(p, v);
}

static void write_f32(byte *p, float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, sizeof(u));
    WL32(p, u);
}

static byte *build_test_mdx(size_t *out_len)
{
    /*
     * 2 frames, 2 subobjects, 2 skins, 6 vertices:
     *   subobj 0: triangle strip (+4 verts: 0,1,2,3) -> 2 tris
     *   subobj 1: triangle fan   (-4 verts: 2,3,4,5) -> 2 tris
     *   bbox frames: 2 subobjects * 2 frames = 4 mdx_frame_bbox_t
     */
    const uint32_t num_skins = 2;
    const uint32_t num_xyz = 6;
    const uint32_t num_tris = 4;
    const uint32_t num_frames = 2;
    const uint32_t num_subobjects = 2;
    const uint32_t framesize = (uint32_t)(MDX_FRAME_HEADER_SIZE + num_xyz * sizeof(dmdxtrivertx_t));

    /* glcmds layout per command: int32 count, int32 subobj, then |count| * (float s, float t, int32 vert), terminated by 0 */
    const uint32_t cmd0_words = 2u + 4u * 3u; /* 14 */
    const uint32_t cmd1_words = 2u + 4u * 3u; /* 14 */
    const uint32_t num_glcmds = cmd0_words + cmd1_words + 1u; /* 29 */

    const uint32_t ofs_skins = sizeof(dmdxheader_t);
    const uint32_t ofs_tris = ofs_skins + num_skins * MDX_MAX_SKINNAME;
    const uint32_t ofs_frames = ofs_tris;
    const uint32_t ofs_glcmds = ofs_frames + num_frames * framesize;
    const uint32_t ofs_bbox_frames = ofs_glcmds + num_glcmds * 4u;
    const uint32_t ofs_end = ofs_bbox_frames + num_subobjects * num_frames * sizeof(mdx_frame_bbox_t);

    byte *buf = (byte *)calloc(1, ofs_end);
    if (!buf) {
        return NULL;
    }

    uint32_t *hdr = (uint32_t *)buf;
    write_le32((byte *)&hdr[0], MDX_IDENT);
    write_le32((byte *)&hdr[1], MDX_VERSION);
    write_le32((byte *)&hdr[2], 256u); /* skinwidth */
    write_le32((byte *)&hdr[3], 256u); /* skinheight */
    write_le32((byte *)&hdr[4], framesize);
    write_le32((byte *)&hdr[5], num_skins);
    write_le32((byte *)&hdr[6], num_xyz);
    write_le32((byte *)&hdr[7], num_tris);
    write_le32((byte *)&hdr[8], num_glcmds);
    write_le32((byte *)&hdr[9], num_frames);
    write_le32((byte *)&hdr[10], 0u); /* num_sfx_defines */
    write_le32((byte *)&hdr[11], 0u); /* num_sfx_entries */
    write_le32((byte *)&hdr[12], num_subobjects);
    write_le32((byte *)&hdr[13], ofs_skins);
    write_le32((byte *)&hdr[14], ofs_tris);
    write_le32((byte *)&hdr[15], ofs_frames);
    write_le32((byte *)&hdr[16], ofs_glcmds);
    write_le32((byte *)&hdr[17], ofs_bbox_frames); /* ofs_vertex_info */
    write_le32((byte *)&hdr[18], ofs_bbox_frames); /* ofs_sfx_defines */
    write_le32((byte *)&hdr[19], ofs_bbox_frames); /* ofs_sfx_entries */
    write_le32((byte *)&hdr[20], ofs_bbox_frames);
    write_le32((byte *)&hdr[21], ofs_end);
    write_le32((byte *)&hdr[22], ofs_end);

    Q_strlcpy((char *)(buf + ofs_skins + 0u * MDX_MAX_SKINNAME), "models/actors/thug/head.tga", MDX_MAX_SKINNAME);
    Q_strlcpy((char *)(buf + ofs_skins + 1u * MDX_MAX_SKINNAME), "models/actors/thug/body.tga", MDX_MAX_SKINNAME);

    for (uint32_t f = 0; f < num_frames; f++) {
        byte *fp = buf + ofs_frames + f * framesize;
        write_f32(fp + 0, 1.0f);
        write_f32(fp + 4, 1.0f);
        write_f32(fp + 8, 1.0f);
        write_f32(fp + 12, (float)f * 2.0f);
        write_f32(fp + 16, 0.0f);
        write_f32(fp + 20, 0.0f);
        Q_strlcpy((char *)(fp + 24), f == 0 ? "stand01" : "run01", 16);
        dmdxtrivertx_t *verts = (dmdxtrivertx_t *)(fp + MDX_FRAME_HEADER_SIZE);
        for (uint32_t v = 0; v < num_xyz; v++) {
            verts[v].v[0] = (uint8_t)(v * 10u);
            verts[v].v[1] = (uint8_t)(v * 5u + f);
            verts[v].v[2] = (uint8_t)(v * 2u);
            verts[v].lightnormalindex = (uint8_t)(v + 1u);
        }
    }

    byte *gp = buf + ofs_glcmds;
    /* Command 0: triangle strip of 4 verts on subobject 0 */
    write_le32(gp, 4u); gp += 4;
    write_le32(gp, 0u); gp += 4;
    for (uint32_t i = 0; i < 4; i++) {
        write_f32(gp, (float)i * 0.25f); gp += 4;
        write_f32(gp, 0.5f); gp += 4;
        write_le32(gp, i); gp += 4;
    }

    /* Command 1: triangle fan of 4 verts (-4) on subobject 1 */
    write_le32(gp, (uint32_t)(-4)); gp += 4;
    write_le32(gp, 1u); gp += 4;
    for (uint32_t i = 0; i < 4; i++) {
        write_f32(gp, 0.125f * (float)i); gp += 4;
        write_f32(gp, 0.75f); gp += 4;
        write_le32(gp, i + 2u); gp += 4;
    }

    /* Terminator */
    write_le32(gp, 0u);

    /* Object bounds: [subobj * num_frames + frame] */
    byte *bp = buf + ofs_bbox_frames;
    for (uint32_t s = 0; s < num_subobjects; s++) {
        for (uint32_t f = 0; f < num_frames; f++) {
            float base = (float)(s * 100u + f * 10u);
            write_f32(bp + 0, -base - 1.0f);
            write_f32(bp + 4, -base - 2.0f);
            write_f32(bp + 8, -base - 3.0f);
            write_f32(bp + 12, base + 4.0f);
            write_f32(bp + 16, base + 5.0f);
            write_f32(bp + 20, base + 6.0f);
            bp += sizeof(mdx_frame_bbox_t);
        }
    }

    *out_len = ofs_end;
    return buf;
}

static int test_mdx_baker_and_bounds(void)
{
    size_t len = 0;
    byte *raw = build_test_mdx(&len);
    CHECK(raw != NULL && len > sizeof(dmdxheader_t));

    mdx_baked_t baked;
    CHECK(MDX_BakeFromBuffer("models/test/thug.mdx", raw, len, &baked) == Q_ERR_SUCCESS);
    CHECK(baked.num_frames == 2u);
    CHECK(baked.num_subobjects == 2u);
    CHECK(baked.num_skins == 2u);
    CHECK(strcmp(baked.skin_names[0], "models/actors/thug/head.tga") == 0);
    CHECK(strcmp(baked.skin_names[1], "models/actors/thug/body.tga") == 0);
    CHECK(strcmp(baked.frames[0].name, "stand01") == 0);
    CHECK(strcmp(baked.frames[1].name, "run01") == 0);
    CHECK(baked.meshes[0].num_tris == 2u);
    CHECK(baked.meshes[0].num_verts == 4u);
    CHECK(baked.meshes[1].num_tris == 2u);
    CHECK(baked.meshes[1].num_verts == 4u);
    CHECK_NEAR(baked.meshes[0].tcoords[2][0], 0.5f, 1e-5f);
    CHECK_NEAR(baked.meshes[1].tcoords[3][1], 0.75f, 1e-5f);
    CHECK(baked.frames[0].radius > 0.0f);
    MDX_FreeBaked(&baked);

    mdx_object_bounds_t bounds;
    CHECK(MDX_LoadObjectBoundsFromBuffer(raw, len, &bounds) == Q_ERR_SUCCESS);
    CHECK(bounds.num_frames == 2u);
    CHECK(bounds.num_subobjects == 2u);
    CHECK_NEAR(bounds.bboxes[0].mins[0], -1.0f, 1e-5f);
    CHECK_NEAR(bounds.bboxes[0].maxs[2], 6.0f, 1e-5f);
    CHECK_NEAR(bounds.bboxes[3].mins[0], -111.0f, 1e-5f);
    CHECK_NEAR(bounds.bboxes[3].maxs[2], 116.0f, 1e-5f);
    MDX_FreeObjectBounds(&bounds);

    /* Malformed / adversarial inputs */
    CHECK(MDX_BakeFromBuffer("bad.mdx", NULL, 0, &baked) != Q_ERR_SUCCESS);
    CHECK(MDX_BakeFromBuffer("bad.mdx", raw, sizeof(dmdxheader_t) - 1, &baked) != Q_ERR_SUCCESS);
    CHECK(MDX_LoadObjectBoundsFromBuffer(raw, sizeof(dmdxheader_t) - 1, &bounds) != Q_ERR_SUCCESS);

    byte *mut = (byte *)malloc(len);
    CHECK(mut != NULL);

    /* Wrong magic */
    memcpy(mut, raw, len);
    write_le32(mut + 0, MakeLittleLong('I', 'D', 'P', '2'));
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) == Q_ERR_UNKNOWN_FORMAT);
    CHECK(MDX_LoadObjectBoundsFromBuffer(mut, len, &bounds) == Q_ERR_UNKNOWN_FORMAT);

    /* Wrong version */
    memcpy(mut, raw, len);
    write_le32(mut + 4, 3u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) == Q_ERR_UNKNOWN_FORMAT);

    /* Zero subobjects */
    memcpy(mut, raw, len);
    write_le32(mut + 12 * 4, 0u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) != Q_ERR_SUCCESS);

    /* Subobjects > MDX_MAX_SUBOBJECTS */
    memcpy(mut, raw, len);
    write_le32(mut + 12 * 4, MDX_MAX_SUBOBJECTS + 1u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) != Q_ERR_SUCCESS);

    /* Framesize too small */
    memcpy(mut, raw, len);
    write_le32(mut + 4 * 4, 16u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) != Q_ERR_SUCCESS);

    /* Overflowing ofs_glcmds */
    memcpy(mut, raw, len);
    write_le32(mut + 16 * 4, 0xFFFFFFF0u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) != Q_ERR_SUCCESS);

    /* Overflowing ofs_bbox_frames */
    memcpy(mut, raw, len);
    write_le32(mut + 20 * 4, (uint32_t)(len - 4));
    CHECK(MDX_LoadObjectBoundsFromBuffer(mut, len, &bounds) != Q_ERR_SUCCESS);

    /* Invalid subobject index inside glcmds */
    memcpy(mut, raw, len);
    uint32_t ofs_glcmds = RL32(raw + 16 * 4);
    write_le32(mut + ofs_glcmds + 4, 9u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) != Q_ERR_SUCCESS);

    /* Out-of-bounds vertex index inside glcmds */
    memcpy(mut, raw, len);
    write_le32(mut + ofs_glcmds + 8 + 8, 99u);
    CHECK(MDX_BakeFromBuffer("bad.mdx", mut, len, &baked) != Q_ERR_SUCCESS);

    /* Truncated glcmds */
    CHECK(MDX_BakeFromBuffer("bad.mdx", raw, ofs_glcmds + 16, &baked) != Q_ERR_SUCCESS);

    free(mut);
    free(raw);
    return 0;
}

/* -------------------------------------------------------------------------
 * 3. Protocol 31/32 wire codec round-trip tests
 * ------------------------------------------------------------------------- */

static int test_protocol_roundtrip(void)
{
    byte buf[4096];
    sizebuf_t sb;

    /* 3a. Full entity delta with model_parts, renderfx2, scale, model_lighting, high sound */
    kp_net_entity_t baseline, target, decoded;
    memset(&baseline, 0, sizeof(baseline));
    memset(&target, 0, sizeof(target));
    target.number = 312;
    target.origin[0] = 128.5f;
    target.origin[1] = -64.25f;
    target.origin[2] = 48.0f;
    target.angles[0] = 45.0f;
    target.angles[1] = 180.0f;
    target.angles[2] = 90.0f;
    target.old_origin[0] = 120.0f;
    target.old_origin[1] = -60.0f;
    target.old_origin[2] = 48.0f;
    target.modelindex = 14;
    target.frame = 305;
    target.skinnum = 0x12345;
    target.effects = 0x00020040u;
    target.renderfx = RF_GLOW;
    target.renderfx2 = KP_RF2_DIR_LIGHTS | KP_RF2_NOSHADOW;
    target.solid = 0x1234u;
    target.sound = 312u;
    target.event = KP_EV_FOOTSTEP3;
    target.scale = 0.5f;
    target.num_parts = 3;
    target.model_parts[0].modelindex = 21;
    target.model_parts[0].invisible_objects = 0x04;
    target.model_parts[0].skinnum[0] = 3;
    target.model_parts[0].skinnum[1] = 9;
    target.model_parts[1].modelindex = 22;
    target.model_parts[1].invisible_objects = 0x00;
    target.model_parts[1].skinnum[0] = 6;
    target.model_parts[2].modelindex = 23;
    target.model_parts[2].invisible_objects = 0x12;
    target.model_parts[2].skinnum[2] = 15;
    target.model_lighting.num_dir_lights = 3;
    target.model_lighting.light_indexes[0] = 5;
    target.model_lighting.light_indexes[1] = 42;
    target.model_lighting.light_indexes[2] = 129;

    SZ_Init(&sb, buf, sizeof(buf), "kp_ent");
    KP_WriteDeltaEntity(&sb, &baseline, &target, true, true);
    CHECK(sb.cursize > 0);

    sizebuf_t rd = sb;
    rd.readcount = 0;
    uint32_t bits = 0;
    int entnum = KP_ReadEntityBits(&rd, &bits);
    CHECK(entnum == 312);
    CHECK(KP_ReadDeltaEntity(&rd, &baseline, &decoded, entnum, bits));
    CHECK(rd.readcount == sb.cursize);

    CHECK(decoded.number == 312);
    CHECK_NEAR(decoded.origin[0], 128.5f, 0.25f);
    CHECK_NEAR(decoded.origin[1], -64.25f, 0.25f);
    CHECK_NEAR(decoded.origin[2], 48.0f, 0.25f);
    CHECK(decoded.modelindex == 14);
    CHECK(decoded.frame == 305);
    CHECK(decoded.skinnum == 0x12345);
    CHECK(decoded.effects == 0x00020040u);
    CHECK(decoded.renderfx == RF_GLOW);
    CHECK(decoded.renderfx2 == (KP_RF2_DIR_LIGHTS | KP_RF2_NOSHADOW));
    CHECK(decoded.solid == 0x1234u);
    CHECK(decoded.sound == 312u);
    CHECK(decoded.event == KP_EV_FOOTSTEP3);
    CHECK_NEAR(decoded.scale, 0.5f, 0.05f);
    CHECK(decoded.num_parts == 3);
    CHECK(decoded.model_parts[0].modelindex == 21);
    CHECK(decoded.model_parts[0].invisible_objects == 0x04);
    CHECK(decoded.model_parts[0].skinnum[0] == 3);
    CHECK(decoded.model_parts[0].skinnum[1] == 9);
    CHECK(decoded.model_parts[2].modelindex == 23);
    CHECK(decoded.model_parts[2].invisible_objects == 0x12);
    CHECK(decoded.model_parts[2].skinnum[2] == 15);
    CHECK(decoded.model_lighting.num_dir_lights == 3);
    CHECK(decoded.model_lighting.light_indexes[0] == 5);
    CHECK(decoded.model_lighting.light_indexes[1] == 42);
    CHECK(decoded.model_lighting.light_indexes[2] == 129);

    /* 3b. Incremental entity delta (only 1 part's invisible_objects + skinnum changes) */
    kp_net_entity_t delta_to = decoded;
    delta_to.model_parts[2].invisible_objects = 0x16;
    delta_to.model_parts[2].skinnum[2] = 24;
    SZ_Init(&sb, buf, sizeof(buf), "kp_ent_inc");
    KP_WriteDeltaEntity(&sb, &decoded, &delta_to, false, false);
    rd = sb;
    rd.readcount = 0;
    entnum = KP_ReadEntityBits(&rd, &bits);
    CHECK(entnum == 312);
    kp_net_entity_t inc_out;
    CHECK(KP_ReadDeltaEntity(&rd, &decoded, &inc_out, entnum, bits));
    CHECK(rd.readcount == sb.cursize);
    CHECK(inc_out.model_parts[0].modelindex == 21);
    CHECK(inc_out.model_parts[2].invisible_objects == 0x16);
    CHECK(inc_out.model_parts[2].skinnum[2] == 24);
    CHECK(inc_out.sound == 312u);

    /* 3c. Truncated entity delta must fail cleanly */
    rd = sb;
    rd.readcount = 0;
    rd.cursize = sb.cursize > 2 ? sb.cursize - 2 : 1;
    entnum = KP_ReadEntityBits(&rd, &bits);
    if (entnum > 0) {
        CHECK(!KP_ReadDeltaEntity(&rd, &decoded, &inc_out, entnum, bits));
    }

    /* 3d. Remove entity marker */
    SZ_Init(&sb, buf, sizeof(buf), "kp_rem");
    KP_WriteRemoveEntity(&sb, 419);
    rd = sb;
    rd.readcount = 0;
    entnum = KP_ReadEntityBits(&rd, &bits);
    CHECK(entnum == 419);
    CHECK((bits & KP_U_REMOVE) != 0u);

    /* 3e. Playerstate delta round-trip (16-bit viewoffset[2], runscale, viewmodel model_parts) */
    kp_net_player_state_t ps_from, ps_to, ps_out;
    memset(&ps_from, 0, sizeof(ps_from));
    memset(&ps_to, 0, sizeof(ps_to));
    ps_to.pm_type = KP_PM_NORMAL;
    ps_to.origin[0] = 800;
    ps_to.origin[1] = -400;
    ps_to.origin[2] = 192;
    ps_to.velocity[0] = 120;
    ps_to.pm_flags = PMF_ON_GROUND;
    ps_to.gravity = 800;
    ps_to.runscale = 160;
    ps_to.viewangles[0] = -10.0f;
    ps_to.viewangles[1] = 90.0f;
    ps_to.viewoffset[0] = 0.0f;
    ps_to.viewoffset[1] = 0.0f;
    ps_to.viewoffset[2] = 36.0f; /* Kingpin standing viewheight > 31.75! */
    ps_to.gunindex = 18;
    ps_to.gunframe = 7;
    ps_to.fov = 90.0f;
    ps_to.stats[KP_STAT_HEALTH] = 100;
    ps_to.stats[KP_STAT_CASH] = 250;
    ps_to.stats[KP_STAT_CLIP] = 10;
    ps_to.model_parts[0].modelindex = 19;
    ps_to.model_parts[0].invisible_objects = 0x02;
    ps_to.model_parts[0].skinnum[0] = 4;
    ps_to.model_parts[3].modelindex = 25;
    ps_to.model_parts[3].skinnum[1] = 7;

    SZ_Init(&sb, buf, sizeof(buf), "kp_ps");
    KP_WriteDeltaPlayerstate(&sb, &ps_from, &ps_to);
    rd = sb;
    rd.readcount = 0;
    const byte *ps_svc = (const byte *)SZ_ReadData(&rd, 1);
    CHECK(ps_svc && *ps_svc == KP_SVC_PLAYERINFO);
    CHECK(KP_ReadDeltaPlayerstate(&rd, &ps_from, &ps_out));
    CHECK(rd.readcount == sb.cursize);
    CHECK(ps_out.origin[0] == 800 && ps_out.origin[2] == 192);
    CHECK(ps_out.runscale == 160);
    CHECK_NEAR(ps_out.viewoffset[2], 36.0f, 0.25f);
    CHECK(ps_out.gunindex == 18 && ps_out.gunframe == 7);
    CHECK(ps_out.stats[KP_STAT_HEALTH] == 100);
    CHECK(ps_out.stats[KP_STAT_CASH] == 250);
    CHECK(ps_out.stats[KP_STAT_CLIP] == 10);
    CHECK(ps_out.model_parts[0].modelindex == 19);
    CHECK(ps_out.model_parts[0].invisible_objects == 0x02);
    CHECK(ps_out.model_parts[0].skinnum[0] == 4);
    CHECK(ps_out.model_parts[3].modelindex == 25);
    CHECK(ps_out.model_parts[3].skinnum[1] == 7);

    /* Truncated playerstate must fail cleanly */
    rd = sb;
    rd.readcount = 1;
    rd.cursize = sb.cursize - 3;
    CHECK(!KP_ReadDeltaPlayerstate(&rd, &ps_from, &ps_out));

    /* 3f. Sound round-trip (soundindex >= 256 + voice_pitch) */
    kp_net_sound_t snd_in, snd_out;
    memset(&snd_in, 0, sizeof(snd_in));
    snd_in.flags = KP_SND_VOLUME | KP_SND_ATTENUATION | KP_SND_ENT | KP_SND_POS | KP_SND_OFFSET;
    snd_in.soundindex = 327;
    snd_in.volume = 0.8f;
    snd_in.attenuation = 1.5f;
    snd_in.timeofs = 0.05f;
    snd_in.entity = 17;
    snd_in.channel = 2;
    snd_in.pos[0] = 10.0f;
    snd_in.pos[1] = -20.0f;
    snd_in.pos[2] = 30.0f;
    snd_in.voice_pitch = 1.25f;

    SZ_Init(&sb, buf, sizeof(buf), "kp_snd");
    KP_WriteSound(&sb, &snd_in);
    rd = sb;
    rd.readcount = 0;
    const byte *svc = (const byte *)SZ_ReadData(&rd, 1);
    CHECK(svc && *svc == KP_SVC_SOUND);
    CHECK(KP_ReadSound(&rd, &snd_out));
    CHECK(rd.readcount == sb.cursize);
    CHECK(snd_out.soundindex == 327u);
    CHECK((snd_out.flags & KP_SND_INDEX16) != 0u);
    CHECK((snd_out.flags & KP_SND_PITCH) != 0u);
    CHECK_NEAR(snd_out.volume, 0.8f, 0.01f);
    CHECK_NEAR(snd_out.attenuation, 1.5f, 0.02f);
    CHECK_NEAR(snd_out.timeofs, 0.05f, 0.002f);
    CHECK(snd_out.has_ent && snd_out.entity == 17 && snd_out.channel == 2);
    CHECK(snd_out.has_pos);
    CHECK_NEAR(snd_out.pos[0], 10.0f, 0.25f);
    CHECK_NEAR(snd_out.pos[1], -20.0f, 0.25f);
    CHECK_NEAR(snd_out.pos[2], 30.0f, 0.25f);
    CHECK_NEAR(snd_out.voice_pitch, 1.25f, 0.02f);

    return 0;
}

/* -------------------------------------------------------------------------
 * 4. SV_SkinIndex 3-char slot packing tests
 * ------------------------------------------------------------------------- */

static int test_skin_index_packing(void)
{
    char cs[16];
    memset(cs, 0, sizeof(cs));
    bool changed = false;

    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "001", &changed) == 0);
    CHECK(changed);
    CHECK(strcmp(cs, "001") == 0);

    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "001", &changed) == 0);
    CHECK(!changed);

    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "002", &changed) == 3);
    CHECK(changed);
    CHECK(strcmp(cs, "001002") == 0);

    /* "100" spans indices 2..4 across "001"+"002": must NOT match offset 2! */
    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "100", &changed) == 6);
    CHECK(changed);
    CHECK(strcmp(cs, "001002100") == 0);

    /* Case-insensitive 3-char match */
    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "AbC", &changed) == 9);
    CHECK(changed);
    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "abc", &changed) == 9);
    CHECK(!changed);

    /* Capacity overflow check: len=12, adding 3 -> 15 < 16 succeeds; next must fail safely */
    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "009", &changed) == 12);
    CHECK(changed);
    CHECK(KP_PackSkinIndex(cs, sizeof(cs), "010", &changed) == 0);
    CHECK(!changed);
    CHECK(strlen(cs) == 15);

    return 0;
}

/* -------------------------------------------------------------------------
 * 5. Kingpin_Pmove tests (heights, ducking, footsteps, runscale, wall hit)
 * ------------------------------------------------------------------------- */

static kp_csurface_t g_test_floor_surf;
static kp_edict_t g_test_world_ent;
static bool g_test_wall_enabled = false;
static float g_test_wall_x = 20.0f;

static kp_trace_t test_pm_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
    kp_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);

    /* Flat floor at z = 0 (player bottom is origin.z + mins.z) */
    float start_z = start[2] + mins[2];
    float end_z = end[2] + mins[2];
    if (start_z >= -0.01f && end_z < 0.0f) {
        float denom = start_z - end_z;
        float frac = (denom > 1e-6f) ? (start_z / denom) : 0.0f;
        if (frac < 0.0f) frac = 0.0f;
        if (frac < tr.fraction) {
            tr.fraction = frac;
            for (int i = 0; i < 3; i++) {
                tr.endpos[i] = start[i] + frac * (end[i] - start[i]);
            }
            tr.endpos[2] = -mins[2];
            tr.plane.normal[0] = 0.0f;
            tr.plane.normal[1] = 0.0f;
            tr.plane.normal[2] = 1.0f;
            tr.surface = &g_test_floor_surf;
            tr.contents = CONTENTS_SOLID;
            tr.ent = &g_test_world_ent;
        }
    }

    /* Optional vertical wall at x = g_test_wall_x */
    if (g_test_wall_enabled) {
        float start_x = start[0] + maxs[0];
        float end_x = end[0] + maxs[0];
        if (start_x <= g_test_wall_x + 0.01f && end_x > g_test_wall_x) {
            float denom = end_x - start_x;
            float frac = (denom > 1e-6f) ? ((g_test_wall_x - start_x) / denom) : 0.0f;
            if (frac < 0.0f) frac = 0.0f;
            if (frac < tr.fraction) {
                tr.fraction = frac;
                for (int i = 0; i < 3; i++) {
                    tr.endpos[i] = start[i] + frac * (end[i] - start[i]);
                }
                tr.endpos[0] = g_test_wall_x - maxs[0];
                tr.plane.normal[0] = -1.0f;
                tr.plane.normal[1] = 0.0f;
                tr.plane.normal[2] = 0.0f;
                tr.surface = &g_test_floor_surf;
                tr.contents = CONTENTS_SOLID;
                tr.ent = &g_test_world_ent;
            }
        }
    }

    return tr;
}

static int32_t test_pm_pointcontents(vec3_t point)
{
    (void)point;
    return 0;
}

static int test_kingpin_pmove(void)
{
    kp_pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    memset(&g_test_floor_surf, 0, sizeof(g_test_floor_surf));
    g_test_wall_enabled = false;

    /* Standing on metal floor at z = 24 (mins.z = -24 -> bottom at z = 0) */
    g_test_floor_surf.flags = KP_SURF_METAL;
    pm.s.pm_type = KP_PM_NORMAL;
    pm.s.origin[2] = 24 * 8;
    pm.s.gravity = 800;
    pm.s.runscale = 128;
    pm.cmd.msec = 50;
    pm.trace = test_pm_trace;
    pm.pointcontents = test_pm_pointcontents;

    Kingpin_Pmove(&pm, 0.0f);
    CHECK_NEAR(pm.mins[2], -24.0f, 1e-4f);
    CHECK_NEAR(pm.maxs[2], 48.0f, 1e-4f);
    CHECK_NEAR(pm.viewheight, 36.0f, 1e-4f);
    CHECK(pm.groundentity == &g_test_world_ent);
    CHECK(pm.footsteptype == 3); /* KP_SURF_METAL -> 3 */

    /* Footstep surface classification spot checks */
    g_test_floor_surf.flags = KP_SURF_WOOD;
    Kingpin_Pmove(&pm, 0.0f);
    CHECK(pm.footsteptype == 7);

    g_test_floor_surf.flags = KP_SURF_GRAVEL;
    Kingpin_Pmove(&pm, 0.0f);
    CHECK(pm.footsteptype == 2);

    g_test_floor_surf.flags = KP_SURF_CONCRETE;
    Kingpin_Pmove(&pm, 0.0f);
    CHECK(pm.footsteptype == 0);

    /* Ducking shrinks maxs[2] to 24 and viewheight to 18 */
    pm.cmd.upmove = -100;
    Kingpin_Pmove(&pm, 0.0f);
    CHECK((pm.s.pm_flags & PMF_DUCKED) != 0);
    CHECK_NEAR(pm.maxs[2], 24.0f, 1e-4f);
    CHECK_NEAR(pm.viewheight, 18.0f, 1e-4f);

    /* Standing back up restores maxs[2]=48 and viewheight=36 */
    pm.cmd.upmove = 0;
    Kingpin_Pmove(&pm, 0.0f);
    CHECK((pm.s.pm_flags & PMF_DUCKED) == 0);
    CHECK_NEAR(pm.maxs[2], 48.0f, 1e-4f);
    CHECK_NEAR(pm.viewheight, 36.0f, 1e-4f);

    /* Runscale speed scaling comparison: runscale=64 (slow) vs 128 (1x) vs 192 (fast) */
    int16_t dist[3] = { 0, 0, 0 };
    const uint8_t scales[3] = { 64, 128, 192 };
    for (int s = 0; s < 3; s++) {
        memset(&pm, 0, sizeof(pm));
        pm.s.pm_type = KP_PM_NORMAL;
        pm.s.origin[2] = 24 * 8;
        pm.s.gravity = 800;
        pm.s.runscale = scales[s];
        pm.cmd.msec = 50;
        pm.cmd.forwardmove = 400;
        pm.trace = test_pm_trace;
        pm.pointcontents = test_pm_pointcontents;
        for (int step = 0; step < 10; step++) {
            Kingpin_Pmove(&pm, 0.0f);
        }
        dist[s] = pm.s.origin[0];
    }
    CHECK(dist[0] > 0);
    CHECK(dist[0] < dist[1]);
    CHECK(dist[1] < dist[2]);

    /* Wall collision detection */
    g_test_wall_enabled = true;
    g_test_wall_x = 20.0f;
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = KP_PM_NORMAL;
    pm.s.origin[0] = 0;
    pm.s.origin[2] = 24 * 8;
    pm.s.gravity = 800;
    pm.s.runscale = 128;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 400;
    pm.trace = test_pm_trace;
    pm.pointcontents = test_pm_pointcontents;
    Kingpin_Pmove(&pm, 0.0f);
    CHECK(pm.wall_collision != 0);

    /* Upward & downward pitch must clamp symmetrically to [-89, +89] */
    pm.cmd.angles[PITCH] = (int16_t)ANGLE2SHORT(-120.0f);
    Kingpin_Pmove(&pm, 0.0f);
    CHECK_NEAR(pm.viewangles[PITCH], -89.0f, 0.05f);
    pm.cmd.angles[PITCH] = (int16_t)ANGLE2SHORT(120.0f);
    Kingpin_Pmove(&pm, 0.0f);
    CHECK_NEAR(pm.viewangles[PITCH], 89.0f, 0.05f);

    return 0;
}

int main(void)
{
    if (test_abi_constants() != 0) return 1;
    if (test_mdx_baker_and_bounds() != 0) return 1;
    if (test_protocol_roundtrip() != 0) return 1;
    if (test_skin_index_packing() != 0) return 1;
    if (test_kingpin_pmove() != 0) return 1;

    printf("kingpin_compat_tests: PASS (ABI, MDX baker/bounds/fuzz, Proto 31/32, SkinIndex, Pmove verified)\n");
    return 0;
}
