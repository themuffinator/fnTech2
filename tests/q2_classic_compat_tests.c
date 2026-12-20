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

#ifndef USE_NEW_GAME_API
#define USE_NEW_GAME_API 1
#endif

#include "shared/shared.h"
#include "shared/game.h"
#include "shared/game3_shared.h"
#include "shared/game3.h"
#include "shared/q2test_game.h"
#include "common/intreadwrite.h"
#include "common/q2proto_shared.h"
#include "client/demo_q2test.h"
#include "server/save_classic.h"

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Minimal engine/q2protoio stubs for standalone unit test binary */
void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code; (void)fmt;
    abort();
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type; (void)fmt;
}

void *Z_Malloc(size_t size) { return malloc(size ? size : 1); }
void *Z_TagMalloc(size_t size, memtag_t tag) { (void)tag; return malloc(size ? size : 1); }
void *Z_Realloc(void *ptr, size_t size) { return realloc(ptr, size ? size : 1); }
void Z_Free(void *ptr) { free(ptr); }

uint8_t q2protoio_read_u8(uintptr_t io_arg) { (void)io_arg; return 0; }
uint16_t q2protoio_read_u16(uintptr_t io_arg) { (void)io_arg; return 0; }
uint32_t q2protoio_read_u32(uintptr_t io_arg) { (void)io_arg; return 0; }
uint64_t q2protoio_read_u64(uintptr_t io_arg) { (void)io_arg; return 0; }
q2proto_string_t q2protoio_read_string(uintptr_t io_arg) { (void)io_arg; q2proto_string_t s = { "", 0 }; return s; }
const void *q2protoio_read_raw(uintptr_t io_arg, size_t size, size_t *readcount) { (void)io_arg; (void)size; if (readcount) *readcount = 0; return NULL; }
size_t q2protoio_read_available(uintptr_t io_arg) { (void)io_arg; return 0; }
void q2protoio_write_u8(uintptr_t io_arg, uint8_t x) { (void)io_arg; (void)x; }
void q2protoio_write_u16(uintptr_t io_arg, uint16_t x) { (void)io_arg; (void)x; }
void q2protoio_write_u32(uintptr_t io_arg, uint32_t x) { (void)io_arg; (void)x; }
void q2protoio_write_u64(uintptr_t io_arg, uint64_t x) { (void)io_arg; (void)x; }
void *q2protoio_write_reserve_raw(uintptr_t io_arg, size_t size) { (void)io_arg; (void)size; return NULL; }
void q2protoio_write_raw(uintptr_t io_arg, const void *data, size_t size, size_t *written) { (void)io_arg; (void)data; (void)size; if (written) *written = 0; }
size_t q2protoio_write_available(uintptr_t io_arg) { (void)io_arg; return 0; }
q2proto_error_t q2protoio_inflate_begin(uintptr_t io_arg, q2proto_inflate_deflate_header_mode_t header_mode, uintptr_t *inflate_io_arg) { (void)io_arg; (void)header_mode; (void)inflate_io_arg; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoio_inflate_data(uintptr_t io_arg, uintptr_t inflate_io_arg, size_t compressed_size) { (void)io_arg; (void)inflate_io_arg; (void)compressed_size; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoio_inflate_stream_ended(uintptr_t inflate_io_arg, bool *stream_end) { (void)inflate_io_arg; if (stream_end) *stream_end = true; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoio_inflate_end(uintptr_t inflate_io_arg) { (void)inflate_io_arg; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoio_deflate_begin(q2protoio_deflate_args_t *deflate_args, size_t max_deflated, q2proto_inflate_deflate_header_mode_t header_mode, uintptr_t *deflate_io_arg) { (void)deflate_args; (void)max_deflated; (void)header_mode; (void)deflate_io_arg; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoio_deflate_get_data(uintptr_t deflate_io_arg, q2proto_deflate_stream_mode_t stream_mode, size_t *in_size, const void **out, size_t *out_size) { (void)deflate_io_arg; (void)stream_mode; (void)in_size; (void)out; (void)out_size; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoio_deflate_end(uintptr_t deflate_io_arg) { (void)deflate_io_arg; return Q2P_ERR_NOT_IMPLEMENTED; }
q2proto_error_t q2protoerr_client_read(uintptr_t io_arg, q2proto_error_t err, const char *msg, ...) { (void)io_arg; (void)msg; return err; }
q2proto_error_t q2protoerr_client_write(uintptr_t io_arg, q2proto_error_t err, const char *msg, ...) { (void)io_arg; (void)msg; return err; }
q2proto_error_t q2protoerr_server_write(uintptr_t io_arg, q2proto_error_t err, const char *msg, ...) { (void)io_arg; (void)msg; return err; }
q2proto_error_t q2protoerr_server_read(uintptr_t io_arg, q2proto_error_t err, const char *msg, ...) { (void)io_arg; (void)msg; return err; }
bool q2protodbg_shownet_check(uintptr_t io_arg, int level) { (void)io_arg; (void)level; return false; }
void q2protodbg_shownet(uintptr_t io_arg, int level, int offset, const char *msg, ...) { (void)io_arg; (void)level; (void)offset; (void)msg; }

static int g_failures = 0;

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            g_failures++;                                                         \
        }                                                                         \
    } while (0)

static void append_u8(byte *buf, size_t *pos, uint8_t v) { buf[(*pos)++] = v; }
static void append_u16(byte *buf, size_t *pos, uint16_t v) { WL16(buf + *pos, v); *pos += 2; }
static void append_i16(byte *buf, size_t *pos, int16_t v) { WL16(buf + *pos, (uint16_t)v); *pos += 2; }
static void append_u32(byte *buf, size_t *pos, uint32_t v) { WL32(buf + *pos, v); *pos += 4; }
static void append_i32(byte *buf, size_t *pos, int32_t v) { WL32(buf + *pos, (uint32_t)v); *pos += 4; }
static void append_str(byte *buf, size_t *pos, const char *s)
{
    size_t n = strlen(s) + 1;
    memcpy(buf + *pos, s, n);
    *pos += n;
}

static void test_q2test_abi_layouts_and_translations(void)
{
    CHECK(sizeof(q2test_entity_state_t) == 80);
    CHECK(sizeof(q2test_player_state_t) == 168);
    CHECK(sizeof(q2test_usercmd_t) == 24);

    CHECK(offsetof(q2test_player_state_t, viewangles) == 0);
    CHECK(offsetof(q2test_player_state_t, delta_angles) == 12);
    CHECK(offsetof(q2test_player_state_t, origin) == 24);
    CHECK(offsetof(q2test_player_state_t, gunoffset) == 36);
    CHECK(offsetof(q2test_player_state_t, gunangles) == 48);
    CHECK(offsetof(q2test_player_state_t, gunindex) == 60);
    CHECK(offsetof(q2test_player_state_t, gunframe) == 64);
    CHECK(offsetof(q2test_player_state_t, blend) == 76);
    CHECK(offsetof(q2test_player_state_t, fov) == 92);
    CHECK(offsetof(q2test_player_state_t, rdflags) == 100);
    CHECK(offsetof(q2test_player_state_t, stats) == 104);

#if UINTPTR_MAX == 0xffffffffu
    CHECK(sizeof(q2test_edict_t) == 256);
    CHECK(sizeof(q2test_game_import_t) == 42 * 4);
    CHECK(sizeof(q2test_game_export_t) == 20 * 4);
    CHECK(offsetof(q2test_game_export_t, edicts) == 17 * 4);
    CHECK(offsetof(q2test_game_export_t, edict_size) == 18 * 4);
    CHECK(offsetof(q2test_game_export_t, num_edicts) == 19 * 4);
#endif

    /* Effects: strip Q2Test moving/dynamic bit 0x80 while preserving standard bits */
    CHECK(Q2Test_TranslateEffects(Q2TEST_EF_DYNAMIC_BIT) == 0u);
    CHECK(Q2Test_TranslateEffects(Q2TEST_EF_DYNAMIC_BIT | EF_ROCKET | EF_ROTATE) == (EF_ROCKET | EF_ROTATE));

    /* Renderfx: remap Q2Test RF_GLOW (0x800) to retail RF_GLOW (0x200) */
    CHECK(Q2Test_TranslateRenderfx(Q2TEST_RF_GLOW) == RF_GLOW);
    CHECK(Q2Test_TranslateRenderfx(Q2TEST_RF_GLOW | RF_FRAMELERP) == (RF_GLOW | RF_FRAMELERP));
    CHECK(Q2Test_TranslateRenderfx(RF_BEAM) == RF_BEAM);

    /* Svflags: remap pre-retail bit positions without leaking FL_FLY (0x1) into SVF_NOCLIENT */
    CHECK(Q2Test_TranslateSvflags(0x0001) == 0);
    CHECK(Q2Test_TranslateSvflags(0x0021) == SVF_MONSTER);
    CHECK(Q2Test_TranslateSvflags(Q2TEST_SVF_NOCLIENT) == SVF_NOCLIENT);
    CHECK(Q2Test_TranslateSvflags(Q2TEST_SVF_DEADMONSTER | Q2TEST_SVF_MONSTER) == (SVF_DEADMONSTER | SVF_MONSTER));
    CHECK(Q2Test_TranslateSvflags(0x1000) == 0);

    /* Temp entity enum remapping */
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_GUNSHOT) == TE_GUNSHOT);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_BLOOD) == TE_BLOOD);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_BLASTER) == TE_BLASTER);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_SHOTGUN) == TE_SHOTGUN);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_EXPLOSION1) == TE_EXPLOSION1);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_EXPLOSION2) == TE_EXPLOSION2);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_ROCKET_EXPLOSION) == TE_ROCKET_EXPLOSION);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_SPARKS) == TE_SPARKS);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_SPLASH) == TE_SPLASH);
    CHECK(Q2Test_TranslateTempEntity(Q2T_TE_BULLET_SPARKS) == TE_BULLET_SPARKS);
    CHECK(Q2Test_TranslateTempEntity(255) == -1);

    /* Classic API v1/v2 (game3_export_legacy_t) vs API v3 (game3_export_t) layout */
    CHECK(offsetof(game3_export_legacy_t, RunFrame) == offsetof(game3_export_t, RunFrame));
    CHECK(offsetof(game3_export_legacy_t, edicts) == offsetof(game3_export_t, ServerCommand));
    CHECK(offsetof(game3_export_legacy_t, max_edicts) < offsetof(game3_export_t, max_edicts));
}

static void test_q2test_proto25_decoder(void)
{
    byte pkt[2048];
    size_t len = 0;

    /* Build a valid Q2Test protocol 25 packet containing serverdata, configstring,
     * spawnbaseline, sound, muzzleflash, temp_entity, and frame+playerinfo+packetentities */
    append_u8(pkt, &len, Q2T_SVC_SERVERDATA);
    append_i32(pkt, &len, Q2TEST_PROTOCOL_VERSION);
    append_i32(pkt, &len, 42);       /* servercount */
    append_u8(pkt, &len, 1);         /* attractloop */
    append_str(pkt, &len, "");       /* gamedir */
    append_i16(pkt, &len, 0);        /* clientnum */
    append_str(pkt, &len, "Outer Base");

    append_u8(pkt, &len, Q2T_SVC_CONFIGSTRING);
    append_u16(pkt, &len, CS_MODELS_OLD + 1);
    append_str(pkt, &len, "maps/demo1.bsp");

    /* spawnbaseline for ent 5 with model=10, effects=0x88 (dynamic+blaster), rf=0x800 (glow), pos=(8,16,24) */
    append_u8(pkt, &len, Q2T_SVC_SPAWNBASELINE);
    uint16_t w0 = (uint16_t)((5u << 6) | 0x20u | 0x01u | 0x02u | 0x04u);
    uint16_t hi = (uint16_t)(0x0008u | 0x0040u | 0x0200u); /* model + effects8 + rf16 */
    append_u16(pkt, &len, w0);
    append_u16(pkt, &len, hi);
    append_u8(pkt, &len, 10);            /* model */
    append_u8(pkt, &len, 0x88);          /* effects: dynamic(0x80) | blaster(0x08) */
    append_u16(pkt, &len, Q2TEST_RF_GLOW); /* rf16 */
    append_i16(pkt, &len, 64);           /* x = 8.0 */
    append_i16(pkt, &len, 128);          /* y = 16.0 */
    append_i16(pkt, &len, 192);          /* z = 24.0 */

    /* muzzleflash (silenced blaster on ent 1) */
    append_u8(pkt, &len, Q2T_SVC_MUZZLEFLASH);
    append_i16(pkt, &len, 1);
    append_u8(pkt, &len, 0x80 | MZ_BLASTER);

    /* temp entity: blaster impact (pos + dir) */
    append_u8(pkt, &len, Q2T_SVC_TEMP_ENTITY);
    append_u8(pkt, &len, Q2T_TE_BLASTER);
    append_i16(pkt, &len, 80);
    append_i16(pkt, &len, 160);
    append_i16(pkt, &len, 240);
    append_u8(pkt, &len, 0);

    /* temp entity: rocket explosion (pos only) */
    append_u8(pkt, &len, Q2T_SVC_TEMP_ENTITY);
    append_u8(pkt, &len, Q2T_TE_ROCKET_EXPLOSION);
    append_i16(pkt, &len, -80);
    append_i16(pkt, &len, 0);
    append_i16(pkt, &len, 320);

    /* frame 100 + playerinfo + packetentities */
    append_u8(pkt, &len, Q2T_SVC_FRAME);
    append_i32(pkt, &len, 100);
    append_u8(pkt, &len, 2);
    append_u8(pkt, &len, 0xff);
    append_u8(pkt, &len, 0x0f);

    append_u8(pkt, &len, Q2T_SVC_PLAYERINFO);
    append_u16(pkt, &len, 0x001du); /* blend | gunindex | gunframe | delta_angles */
    append_i16(pkt, &len, 800);  append_i16(pkt, &len, 1600); append_i16(pkt, &len, -400); /* origin */
    append_i16(pkt, &len, 1024); append_i16(pkt, &len, 2048); append_i16(pkt, &len, 0);    /* viewangles */
    append_i16(pkt, &len, 0);    append_i16(pkt, &len, -32768); append_i16(pkt, &len, 0);  /* delta_angles */
    append_u16(pkt, &len, 74);   /* gunindex */
    append_u8(pkt, &len, 12);    /* gunframe */
    append_u8(pkt, &len, 3);     /* recoil */
    append_u8(pkt, &len, 0); append_u8(pkt, &len, 0); append_u8(pkt, &len, 0); /* gunangles */
    append_u8(pkt, &len, 4); append_u8(pkt, &len, 0xfc); append_u8(pkt, &len, 8); /* gunoffset */
    append_u8(pkt, &len, 255); append_u8(pkt, &len, 128); append_u8(pkt, &len, 64); append_u8(pkt, &len, 127); /* blend */
    append_u32(pkt, &len, (1u << STAT_HEALTH));
    append_i16(pkt, &len, 100);

    append_u8(pkt, &len, Q2T_SVC_PACKETENTITIES);
    /* ent 1 with frame8=7 */
    append_u16(pkt, &len, (uint16_t)((1u << 6) | 0x08u));
    append_u8(pkt, &len, 7);
    /* terminator */
    append_u16(pkt, &len, 0);

    CHECK(Q2TestDemo_IsProtocol25Packet(pkt, len));
    CHECK(!Q2TestDemo_IsProtocol25Packet(pkt, 4));
    byte bad_proto[8] = { Q2T_SVC_SERVERDATA, 26, 0, 0, 0 };
    CHECK(!Q2TestDemo_IsProtocol25Packet(bad_proto, sizeof(bad_proto)));

    q2test_demo_ctx_t ctx;
    Q2TestDemo_Init(&ctx);
    sizebuf_t sz;
    SZ_InitRead(&sz, pkt, len);
    q2proto_svc_message_t msg;

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_SERVERDATA);
    CHECK(msg.serverdata.protocol == 25);
    CHECK(msg.serverdata.servercount == 42);
    CHECK(msg.serverdata.attractloop == true);
    CHECK(msg.serverdata.clientnum == 0);
    CHECK(msg.serverdata.levelname.len == 10 && memcmp(msg.serverdata.levelname.str, "Outer Base", 10) == 0);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_CONFIGSTRING);
    CHECK(msg.configstring.index == CS_MODELS_OLD + 1);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_SPAWNBASELINE);
    CHECK(msg.spawnbaseline.entnum == 5);
    CHECK(msg.spawnbaseline.delta_state.modelindex == 10);
    CHECK(msg.spawnbaseline.delta_state.effects == EF_BLASTER);
    CHECK(msg.spawnbaseline.delta_state.renderfx == RF_GLOW);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_MUZZLEFLASH);
    CHECK(msg.muzzleflash.entity == 1 && msg.muzzleflash.weapon == MZ_BLASTER && msg.muzzleflash.silenced);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_TEMP_ENTITY && msg.temp_entity.type == TE_BLASTER);
    CHECK(fabsf(msg.temp_entity.position1[0] - 10.0f) < 0.01f);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_TEMP_ENTITY && msg.temp_entity.type == TE_ROCKET_EXPLOSION);
    CHECK(fabsf(msg.temp_entity.position1[2] - 40.0f) < 0.01f);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_FRAME);
    CHECK(msg.frame.serverframe == 100);
    CHECK(msg.frame.deltaframe == -1);
    CHECK(msg.frame.areabits_len == 2);
    CHECK(msg.frame.playerstate.fov == 90);
    CHECK(msg.frame.playerstate.pm_flags == G3PMF_NO_PREDICTION);
    CHECK(msg.frame.playerstate.gunindex == 74);
    CHECK(msg.frame.playerstate.gunframe == 12);
    CHECK(msg.frame.playerstate.stats[STAT_HEALTH] == 100);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_FRAME_ENTITY_DELTA && msg.frame_entity_delta.newnum == 1);
    CHECK(msg.frame_entity_delta.entity_delta.frame == 7);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_SUCCESS);
    CHECK(msg.type == Q2P_SVC_FRAME_ENTITY_DELTA && msg.frame_entity_delta.newnum == 0);

    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_NO_MORE_INPUT);

    /* Malformed / adversarial inputs must be rejected cleanly */
    byte trunc_svdata[6] = { Q2T_SVC_SERVERDATA, 25, 0, 0, 0, 1 };
    Q2TestDemo_Init(&ctx);
    SZ_InitRead(&sz, trunc_svdata, sizeof(trunc_svdata));
    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_BAD_DATA);

    byte bad_cs[8] = { Q2T_SVC_CONFIGSTRING, 0xff, 0x7f, 'a', 0 };
    Q2TestDemo_Init(&ctx);
    SZ_InitRead(&sz, bad_cs, 5);
    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_BAD_DATA);

    byte bad_ab[8] = { Q2T_SVC_FRAME, 1, 0, 0, 0, 99, 0, 0 };
    Q2TestDemo_Init(&ctx);
    SZ_InitRead(&sz, bad_ab, sizeof(bad_ab));
    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_BAD_DATA);

    byte bad_dir[16] = { Q2T_SVC_TEMP_ENTITY, Q2T_TE_BLASTER, 0, 0, 0, 0, 0, 0, 200 };
    Q2TestDemo_Init(&ctx);
    SZ_InitRead(&sz, bad_dir, 9);
    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_BAD_DATA);

    byte bad_op[2] = { 99, 0 };
    Q2TestDemo_Init(&ctx);
    SZ_InitRead(&sz, bad_op, sizeof(bad_op));
    CHECK(Q2TestDemo_ReadMessage(&ctx, &sz, &msg) == Q2P_ERR_BAD_DATA);
}

static void test_classic_retail_savegames(void)
{
    classic_server_save_t in;
    memset(&in, 0, sizeof(in));
    Q_strlcpy(in.comment, "ENTERING Outer Base", sizeof(in.comment));
    Q_strlcpy(in.mapcmd, "*demo1", sizeof(in.mapcmd));
    in.num_cvars = 5;
    Q_strlcpy(in.cvars[0].name, "skill", sizeof(in.cvars[0].name));
    Q_strlcpy(in.cvars[0].value, "1", sizeof(in.cvars[0].value));
    Q_strlcpy(in.cvars[1].name, "coop", sizeof(in.cvars[1].name));
    Q_strlcpy(in.cvars[1].value, "0", sizeof(in.cvars[1].value));
    Q_strlcpy(in.cvars[2].name, "deathmatch", sizeof(in.cvars[2].name));
    Q_strlcpy(in.cvars[2].value, "0", sizeof(in.cvars[2].value));
    Q_strlcpy(in.cvars[3].name, "cheats", sizeof(in.cvars[3].name));
    Q_strlcpy(in.cvars[3].value, "0", sizeof(in.cvars[3].value));
    Q_strlcpy(in.cvars[4].name, "maxclients", sizeof(in.cvars[4].name));
    Q_strlcpy(in.cvars[4].value, "1", sizeof(in.cvars[4].value));

    byte buf[4096];
    size_t written = SV_ClassicSave_WriteServer(&in, buf, sizeof(buf));
    /* Matches observed retail Q2TEST save0/server.ssv size (160 + 5 * 256 = 1440) */
    CHECK(written == 1440);

    classic_server_save_t out;
    CHECK(SV_ClassicSave_ParseServer(buf, written, &out));
    CHECK(strcmp(out.comment, "ENTERING Outer Base") == 0);
    CHECK(strcmp(out.mapcmd, "*demo1") == 0);
    CHECK(out.is_autosave == true);
    CHECK(out.num_cvars == 5);
    CHECK(strcmp(out.cvars[0].name, "skill") == 0 && strcmp(out.cvars[0].value, "1") == 0);
    CHECK(strcmp(out.cvars[4].name, "maxclients") == 0 && strcmp(out.cvars[4].value, "1") == 0);

    /* Manual save must NOT set is_autosave */
    Q_strlcpy(in.comment, "12:34  5/ 6  Outer Base", sizeof(in.comment));
    written = SV_ClassicSave_WriteServer(&in, buf, sizeof(buf));
    CHECK(SV_ClassicSave_ParseServer(buf, written, &out));
    CHECK(out.is_autosave == false);

    /* Malformed server.ssv rejections */
    CHECK(!SV_ClassicSave_ParseServer(buf, 159, &out));           /* truncated header */
    CHECK(!SV_ClassicSave_ParseServer(buf, 160 + 100, &out));     /* misaligned cvar block */
    byte bad_mapcmd[160];
    memset(bad_mapcmd, 0, sizeof(bad_mapcmd));
    CHECK(!SV_ClassicSave_ParseServer(bad_mapcmd, sizeof(bad_mapcmd), &out)); /* empty mapcmd */
    memset(bad_mapcmd, 'A', sizeof(bad_mapcmd));
    CHECK(!SV_ClassicSave_ParseServer(bad_mapcmd, sizeof(bad_mapcmd), &out)); /* unterminated */

    /* Level .sv2 round-trip (137,216 bytes) */
    static char cs_in[CLASSIC_SAVE_MAX_CONFIGSTRINGS][96];
    static char cs_out[CLASSIC_SAVE_MAX_CONFIGSTRINGS][96];
    memset(cs_in, 0, sizeof(cs_in));
    memset(cs_out, 0, sizeof(cs_out));
    Q_strlcpy(cs_in[CS_NAME], "Outer Base", sizeof(cs_in[0]));
    /* Multi-slot CS_STATUSBAR (>63 bytes spanning slots 5..28) must survive classic .sv2 round-trip */
    const char *long_sb =
        "yb -24 xv 0 hnum xv 50 pic 0 if 2 xv 100 anum xv 150 pic 2 endif "
        "if 4 xv 200 rnum xv 250 pic 4 endif if 6 xv 296 pic 6 endif "
        "yb -50 if 7 xv 0 pic 7 xv 26 yb -42 stat_string 8 yb -50 endif "
        "if 9 xv 262 num 2 10 xv 296 pic 9 endif if 11 xv 148 pic 11 endif";
    CHECK(strlen(long_sb) > 200 && strlen(long_sb) < 24 * sizeof(cs_in[0]));
    memcpy(cs_in[CS_STATUSBAR], long_sb, strlen(long_sb) + 1);
    Q_strlcpy(cs_in[CS_AIRACCEL_OLD], "2", sizeof(cs_in[0]));
    Q_strlcpy(cs_in[CS_MODELS_OLD + 1], "maps/base1.bsp", sizeof(cs_in[0]));
    Q_strlcpy(cs_in[CS_SOUNDS_OLD + 1], "weapons/blastf1a.wav", sizeof(cs_in[0]));

    byte pbits_in[CLASSIC_SAVE_PORTAL_BYTES];
    byte pbits_out[CLASSIC_SAVE_PORTAL_BYTES];
    memset(pbits_in, 0, sizeof(pbits_in));
    Q_SetBit(pbits_in, 3);
    Q_SetBit(pbits_in, 42);
    Q_SetBit(pbits_in, 511);

    byte *sv2 = malloc(CLASSIC_SAVE_SV2_SIZE);
    CHECK(sv2 != NULL);
    CHECK(SV_ClassicSave_WriteLevelHeader((const char *)cs_in, CLASSIC_SAVE_MAX_CONFIGSTRINGS,
                                          sizeof(cs_in[0]), pbits_in, sizeof(pbits_in),
                                          sv2, CLASSIC_SAVE_SV2_SIZE));
    CHECK(SV_ClassicSave_ParseLevelHeader(sv2, CLASSIC_SAVE_SV2_SIZE,
                                          (char *)cs_out, CLASSIC_SAVE_MAX_CONFIGSTRINGS,
                                          sizeof(cs_out[0]), pbits_out, sizeof(pbits_out)));
    CHECK(strcmp(cs_out[CS_NAME], "Outer Base") == 0);
    CHECK(strcmp(cs_out[CS_STATUSBAR], long_sb) == 0);
    CHECK(strcmp(cs_out[CS_AIRACCEL_OLD], "2") == 0);
    CHECK(strcmp(cs_out[CS_MODELS_OLD + 1], "maps/base1.bsp") == 0);
    CHECK(strcmp(cs_out[CS_SOUNDS_OLD + 1], "weapons/blastf1a.wav") == 0);
    CHECK(Q_IsBitSet(pbits_out, 3));
    CHECK(Q_IsBitSet(pbits_out, 42));
    CHECK(Q_IsBitSet(pbits_out, 511));
    CHECK(!Q_IsBitSet(pbits_out, 4));

    /* Malformed .sv2 rejections */
    CHECK(!SV_ClassicSave_ParseLevelHeader(sv2, CLASSIC_SAVE_SV2_SIZE - 4,
                                           (char *)cs_out, CLASSIC_SAVE_MAX_CONFIGSTRINGS,
                                           sizeof(cs_out[0]), pbits_out, sizeof(pbits_out)));
    WL32(sv2 + CLASSIC_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE + 8, 99u);
    CHECK(!SV_ClassicSave_ParseLevelHeader(sv2, CLASSIC_SAVE_SV2_SIZE,
                                           (char *)cs_out, CLASSIC_SAVE_MAX_CONFIGSTRINGS,
                                           sizeof(cs_out[0]), pbits_out, sizeof(pbits_out)));
    free(sv2);
}

static void test_vanilla_challenge_parsing(void)
{
    q2proto_challenge_t ch;
    const q2proto_protocol_t classic_accepted[] = { Q2P_PROTOCOL_Q2PRO, Q2P_PROTOCOL_R1Q2, Q2P_PROTOCOL_VANILLA };
    const q2proto_protocol_t q2re_accepted[]    = { Q2P_PROTOCOL_Q2REPRO, Q2P_PROTOCOL_KEX };

    /* Plain retail 3.20 challenge ("123456" with no "p=") must negotiate VANILLA when accepted */
    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("123456", classic_accepted, 3, &ch) == Q2P_ERR_SUCCESS);
    CHECK(ch.challenge == 123456);
    CHECK(ch.server_protocol == Q2P_PROTOCOL_VANILLA);

    /* Unsigned 32-bit (> INT32_MAX) and negative retail 3.20 challenges must not clamp */
    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("3000000000", classic_accepted, 3, &ch) == Q2P_ERR_SUCCESS);
    CHECK((uint32_t)ch.challenge == 3000000000u);
    CHECK(ch.server_protocol == Q2P_PROTOCOL_VANILLA);

    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("-42", classic_accepted, 3, &ch) == Q2P_ERR_SUCCESS);
    CHECK(ch.challenge == -42);
    CHECK(ch.server_protocol == Q2P_PROTOCOL_VANILLA);

    /* Unsigned 32-bit challenge with explicit p= still negotiates highest mutually supported */
    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("3000000000 p=36,35,34", classic_accepted, 3, &ch) == Q2P_ERR_SUCCESS);
    CHECK((uint32_t)ch.challenge == 3000000000u);
    CHECK(ch.server_protocol == Q2P_PROTOCOL_Q2PRO);

    /* Plain retail 3.20 challenge MUST be rejected when profile forbids VANILLA (e.g. q2re) */
    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("123456", q2re_accepted, 2, &ch) != Q2P_ERR_SUCCESS);

    /* Modern multi-protocol challenge with explicit p= still prefers highest mutually supported */
    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("77777 p=36,35,34", classic_accepted, 3, &ch) == Q2P_ERR_SUCCESS);
    CHECK(ch.challenge == 77777);
    CHECK(ch.server_protocol == Q2P_PROTOCOL_Q2PRO);

    /* Explicit incompatible p= must NOT fall back to VANILLA */
    memset(&ch, 0, sizeof(ch));
    CHECK(Q2PROTO_ParseChallenge("77777 p=1038", classic_accepted, 3, &ch) != Q2P_ERR_SUCCESS);

    /* Malformed / out-of-range / empty challenge rejected */
    CHECK(Q2PROTO_ParseChallenge("", classic_accepted, 3, &ch) != Q2P_ERR_SUCCESS);
    CHECK(Q2PROTO_ParseChallenge("notanumber", classic_accepted, 3, &ch) != Q2P_ERR_SUCCESS);
    CHECK(Q2PROTO_ParseChallenge("123abc", classic_accepted, 3, &ch) != Q2P_ERR_SUCCESS);
    CHECK(Q2PROTO_ParseChallenge("99999999999999", classic_accepted, 3, &ch) != Q2P_ERR_SUCCESS);
}

int main(void)
{
    test_q2test_abi_layouts_and_translations();
    test_q2test_proto25_decoder();
    test_classic_retail_savegames();
    test_vanilla_challenge_parsing();

    if (g_failures == 0) {
        printf("q2_classic_compat_tests: ALL PASSED\n");
        return 0;
    }
    fprintf(stderr, "q2_classic_compat_tests: %d FAILED\n", g_failures);
    return 1;
}
