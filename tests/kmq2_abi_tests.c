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

#define USE_CLIENT 1
#define USE_SERVER 1

#include "server/kmq2_proxy/kmq2_proxy.h"
#include "server/kmq2_proxy/gravitybone_save.h"
#include "shared/game3_shared.h"
#include "server/save_kmq2.h"
#include "common/arena.h"
#include "common/kmq2_script.h"
#include "refresh/refresh.h"
#include "renderer/program_key.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    va_list args;
    fprintf(stderr, "Com_Error(%d): ", (int)code);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
    exit(1);
}

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAILED (%s:%d): %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

static csurface_v3_t stub_surface = { "floor", 0, 0 };

static q_gameabi kmq2_trace_t stub_open_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
    (void)start;
    (void)mins;
    (void)maxs;
    kmq2_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    VectorCopy(end, tr.endpos);
    tr.surface = &stub_surface;
    return tr;
}

static int stub_pointcontents(vec3_t point)
{
    (void)point;
    return 0;
}

static void test_abi_layouts(void)
{
    CHECK(sizeof(kmq2_pmove_state_t) == 32);
    CHECK(sizeof(kmq2_usercmd_t) == 16);
    CHECK(sizeof(kmq2_entity_state_t) == 104);
    CHECK(sizeof(kmq2_std_entity_state_t) == 100);
    CHECK(offsetof(kmq2_std_entity_state_t, modelindex5) == 56);
    CHECK(offsetof(kmq2_std_entity_state_t, modelindex6) == 60);
    CHECK(offsetof(kmq2_std_entity_state_t, alpha) == 72);
    CHECK(offsetof(kmq2_std_entity_state_t, effects) == 76);
    CHECK(offsetof(kmq2_std_entity_state_t, attenuation) == 92);
    CHECK(offsetof(kmq2_std_entity_state_t, event) == 96);
    CHECK(sizeof(kmq2_player_state_t) == 672);
    CHECK(KMQ2_STD_TE_BLASTER_COLORED == 58);
    CHECK(KMQ2_STD_TE_RAILTRAIL_COLORED == 59);
    CHECK(KMQ2_TE_TUNNEL_STAIN == 80);
    CHECK(KMQ2_SVC_SKY == 22);
    CHECK(KMQ2_STAT_TIMER_RANGE == 251 && KMQ2_STAT_WEAPON == 255);
    CHECK(offsetof(kmq2_entity_state_t, alpha) == 80);
    CHECK(offsetof(kmq2_entity_state_t, effects) == 84);
    CHECK(offsetof(kmq2_player_state_t, gunskin) == 100);
    CHECK(offsetof(kmq2_player_state_t, maxspeed) == 116);
    CHECK(offsetof(kmq2_player_state_t, stats) == 160);
    CHECK(sizeof(kmq2_game_import_t) == 59 * sizeof(void *));
    CHECK(offsetof(kmq2_cvar_t, default_string) == offsetof(kmq2_cvar_t, next) + sizeof(void *));
    CHECK(offsetof(kmq2_cvar_t, integer) == offsetof(kmq2_cvar_t, default_string) + sizeof(void *));
    CHECK(KMQ2_FS_SEEK_CUR == 0 && KMQ2_FS_SEEK_SET == 1 && KMQ2_FS_SEEK_END == 2);

    /* SVF isolation: only classic Q2 SVF bits (0x01..0x04) cross into server edicts.
     * KMQuake2/Lazarus game-private bits (DAMAGEABLE=0x08, TRIGGER_CAMOWNER=0x10,
     * MUD=0x20, GIB=0x40) must not collide with fnTech2/KEX SVF_PLAYER/BOT/etc. */
    CHECK(KMQ2_SVF_ENGINE_MASK == (SVF_NOCLIENT | SVF_DEADMONSTER | SVF_MONSTER));
    CHECK((KMQ2_SVF_ENGINE_MASK & 0x08) == 0);
    CHECK((KMQ2_SVF_ENGINE_MASK & 0x10) == 0);
    CHECK((KMQ2_SVF_ENGINE_MASK & 0x20) == 0);
    CHECK((KMQ2_SVF_ENGINE_MASK & 0x40) == 0);
    CHECK((KMQ2_SVF_ENGINE_MASK & SVF_PLAYER) == 0);

    /* KMQuake2/Blendo events, muzzleflashes, renderfx, refdef, and temp entities */
    CHECK(KMQ2_EV_LOUDSTEP == 8);
    CHECK(KMQ2_EV_SLOSH == 9);
    CHECK(KMQ2_EV_WADE == 10);
    CHECK(KMQ2_EV_WADE_MUD == 11);
    CHECK(KMQ2_EV_CLIMB_LADDER == 12);
    CHECK(KMQ2_EV_PLAYER_TELEPORT2 == 13);

    CHECK(KMQ2_MZ_BLUEBLASTER == 40);
    CHECK(KMQ2_MZ_GREENHYPERBLASTER == 41);
    CHECK(KMQ2_MZ_REDBLASTER == 42);
    CHECK(KMQ2_MZ_REDHYPERBLASTER == 43);

    CHECK(KMQ2_RF_TRANS_ADDITIVE == 8192);
    CHECK(KMQ2_RF_MIRRORMODEL == 16384);
    CHECK(KMQ2_RF_NOSHADOW == 0x00080000);
    CHECK(KMQ2_RF_ENVMAP == 0x00100000);

    CHECK(KMQ2_RDF_BLOOM == 16);
    CHECK(KMQ2_RDF_CAMERAEFFECT == 16);
    CHECK(KMQ2_RDF_LETTERBOX == 32);

    CHECK(KMQ2_TE_REDBLASTER == 56);
    CHECK(KMQ2_TE_FREONHIT == 70);
    CHECK(KMQ2_TE_CIGSMOKE == 71);
    CHECK(KMQ2_TE_CIGBIGSMOKE == 72);
    CHECK(KMQ2_TE_BURPGAS == 73);
    CHECK(KMQ2_TE_WINEGLASSBREAK == 74);

    /* Particle extension flags and OpenGL envmap program key bit */
    CHECK(PART_FLAG_WORLD_SCALE != 0);
    CHECK(PART_FLAG_ADDITIVE != 0);
    CHECK(PART_FLAG_DECAL != 0);
    CHECK((PART_FLAG_WORLD_SCALE & PART_FLAG_ADDITIVE) == 0);
    CHECK((PART_FLAG_WORLD_SCALE & PART_FLAG_DECAL) == 0);
    CHECK((PART_FLAG_ADDITIVE & PART_FLAG_DECAL) == 0);
    particle_t default_part = { 0 };
    CHECK(default_part.image == 0 && default_part.flags == 0 && default_part.angle == 0.0f);
    CHECK(GLSEXT_MESH_ENVMAP == (1ULL << 11));
}

static void test_configstring_remap(void)
{
    const cs_remap_t *csr = &cs_remap_q2pro_new;

    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_NAME, csr) == CS_NAME);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_CDTRACK, csr) == CS_CDTRACK);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_STATUSBAR, csr) == CS_STATUSBAR);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_AIRACCEL, csr) == csr->airaccel);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_MAXCLIENTS, csr) == csr->maxclients);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_MAPCHECKSUM, csr) == csr->mapchecksum);

    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_MODELS + 0, csr) == csr->models);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_MODELS + 100, csr) == csr->models + 100);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_MODELS + 8191, csr) == csr->models + 8191);

    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_SOUNDS + 0, csr) == csr->sounds);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_SOUNDS + 2047, csr) == csr->sounds + 2047);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_SOUNDS + 2048, csr) == -1);

    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_IMAGES + 0, csr) == csr->images);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_IMAGES + 2047, csr) == csr->images + 2047);

    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_LIGHTS + 5, csr) == csr->lights + 5);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_ITEMS + 12, csr) == csr->items + 12);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_PLAYERSKINS + 0, csr) == csr->playerskins);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_GENERAL + 3, csr) == csr->general + 3);

    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_HUDVARIANT, csr) == -1);
    CHECK(Kmq2_RemapConfigstring(KMQ2_CS_PAKFILE, csr) == -1);
    CHECK(Kmq2_RemapConfigstring(-1, csr) == -1);
    CHECK(Kmq2_RemapConfigstring(KMQ2_MAX_CONFIGSTRINGS, csr) == -1);
}

static void test_kmq2_pmove_large_coords_and_fly_mult(void)
{
    kmq2_pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = G3PM_SPECTATOR;
    /* 10000 units * 8 = 80000 (overflows classic 16-bit short!) */
    pm.s.origin[0] = 80000;
    pm.s.origin[1] = -96000;
    pm.s.origin[2] = 0;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 200;
    pm.trace = stub_open_trace;
    pm.pointcontents = stub_pointcontents;

    kmq2_pmove_params_t gb_params = {
        .maxspeed = 200.0f,
        .duckspeed = 100.0f,
        .waterspeed = 400.0f,
        .accelerate = 10.0f,
        .stopspeed = 100.0f,
        .fly_speed_mult = 1.0f,
        .airaccelerate = 0.0f,
    };

    Kmq2_Pmove(&pm, &gb_params);
    int gb_delta = pm.s.origin[0] - 80000;
    CHECK(gb_delta > 0);
    CHECK(pm.s.origin[1] == -96000);

    /* TFoL spectator/noclip moves 4x faster */
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = G3PM_SPECTATOR;
    pm.s.origin[0] = 80000;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 200;
    pm.trace = stub_open_trace;
    pm.pointcontents = stub_pointcontents;

    kmq2_pmove_params_t tfol_params = gb_params;
    tfol_params.fly_speed_mult = 4.0f;

    Kmq2_Pmove(&pm, &tfol_params);
    int tfol_delta = pm.s.origin[0] - 80000;
    CHECK(tfol_delta >= gb_delta * 3);

    /* Classic G3PM_FREEZE (4) must freeze movement completely (cutscenes/intermission) */
    memset(&pm, 0, sizeof(pm));
    pm.s.pm_type = G3PM_FREEZE;
    pm.s.origin[0] = 800;
    pm.cmd.msec = 100;
    pm.cmd.forwardmove = 300;
    pm.cmd.upmove = 200;
    pm.trace = stub_open_trace;
    pm.pointcontents = stub_pointcontents;
    Kmq2_Pmove(&pm, &gb_params);
    CHECK(pm.s.origin[0] == 800 && pm.s.origin[1] == 0 && pm.s.origin[2] == 0);

    /* Classic G3PM_DEAD (2) and G3PM_GIB (3) must zero movement inputs and not spectator-fly */
    const int dead_types[2] = { G3PM_DEAD, G3PM_GIB };
    for (int di = 0; di < 2; di++) {
        memset(&pm, 0, sizeof(pm));
        pm.s.pm_type = dead_types[di];
        pm.s.origin[0] = 800;
        pm.cmd.msec = 100;
        pm.cmd.forwardmove = 300;
        pm.cmd.sidemove = 200;
        pm.cmd.upmove = 200;
        pm.trace = stub_open_trace;
        pm.pointcontents = stub_pointcontents;
        Kmq2_Pmove(&pm, &gb_params);
        CHECK(pm.cmd.forwardmove == 0 && pm.cmd.sidemove == 0 && pm.cmd.upmove == 0);
        CHECK(pm.s.origin[0] == 800);
    }

    /* Upward & downward pitch must clamp symmetrically to [-89, +89] */
    {
        kmq2_pmove_t pm;
        memset(&pm, 0, sizeof(pm));
        pm.s.pm_type = PM_NORMAL;
        pm.cmd.msec = 50;
        pm.cmd.angles[PITCH] = (short)ANGLE2SHORT(-120.0f);
        pm.trace = stub_open_trace;
        pm.pointcontents = stub_pointcontents;
        Kmq2_Pmove(&pm, &gb_params);
        CHECK(fabsf(pm.viewangles[PITCH] - (-89.0f)) < 0.05f);

        pm.cmd.angles[PITCH] = (short)ANGLE2SHORT(120.0f);
        Kmq2_Pmove(&pm, &gb_params);
        CHECK(fabsf(pm.viewangles[PITCH] - 89.0f) < 0.05f);
    }
}

static void test_kmq2_script_parser(void)
{
    const char *sample =
        "md2mesh.0\n"
        "{\n"
        "    envmap 0.45\n"
        "    blendfunc blend\n"
        "    noshadow\n"
        "    twosided\n"
        "    tcmod scroll 0.0 0.6\n"
        "    tcmod turb 0 0.1 0.4 0.25\n"
        "}\n"
        "md2mesh.1\n"
        "{\n"
        "    trans 0.9\n"
        "    blendfunc add\n"
        "    fullbright\n"
        "    glow models/padlock2_glow.jpg wave sin 0.8 0.2 0 0.1\n"
        "}\n";

    kmq2_model_script_t script;
    Kmq2Script_ParseBuffer(sample, "md2mesh", &script);
    CHECK(script.loaded);

    const kmq2_skin_script_t *s0 = Kmq2Script_ForSkin(&script, 0);
    CHECK(s0 != NULL);
    CHECK(fabsf(s0->envmap - 0.45f) < 0.001f);
    CHECK(s0->blend_alpha && !s0->blend_add);
    CHECK(s0->noshadow && s0->twosided);
    CHECK(s0->has_tcmod_scroll && fabsf(s0->tcmod_scroll[1] - 0.6f) < 0.001f);
    CHECK(s0->has_tcmod_turb && fabsf(s0->tcmod_turb[1] - 0.1f) < 0.001f);

    const kmq2_skin_script_t *s1 = Kmq2Script_ForSkin(&script, 1);
    CHECK(s1 != NULL);
    CHECK(fabsf(s1->alpha - 0.9f) < 0.001f);
    CHECK(s1->blend_add && !s1->blend_alpha);
    CHECK(s1->fullbright);
    CHECK(!strcmp(s1->glow_image, "models/padlock2_glow.jpg"));
    CHECK(s1->glow_wave.type == KMQ2_WAVE_SIN);
    CHECK(fabsf(Kmq2Script_EvalWave(&s1->glow_wave, 0.0f) - 0.8f) < 0.001f);
    CHECK(fabsf(Kmq2Script_EvalWave(&s1->glow_wave, 2.5f) - 1.0f) < 0.001f);

    CHECK(Kmq2Script_ForSkin(&script, 2) == NULL);

    /* Q2CL-03 generalized world & model .script directives */
    const char *world_sample =
        "textures/e1u1/glass_window.wal\n"
        "{\n"
        "    lightmap\n"
        "    trans 0.5\n"
        "    twosided\n"
        "    noshadow\n"
        "    envmap 0.3\n"
        "    detail textures/e1u1/glass_detail.tga 4 4\n"
        "}\n"
        "e1u1/mirror_wall\n"
        "{\n"
        "    mirror\n"
        "    scroll 0.25 -0.5\n"
        "    tcmod rotate 90\n"
        "    tcmod scale 2 2\n"
        "}\n"
        "e1u1/neon_anim\n"
        "{\n"
        "    animmap 4 textures/e1u1/n0.tga textures/e1u1/n1.tga textures/e1u1/n2.tga\n"
        "    alphatest\n"
        "    glow textures/e1u1/neon_glow.tga wave noise 0.5 0.5 0 2\n"
        "}\n";

    kmq2_world_script_entry_t wentries[16];
    size_t wcount = 0;
    size_t parsed = Kmq2Script_ParseWorldBuffer(world_sample, wentries, 16, &wcount);
    CHECK(parsed == 3 && wcount == 3);
    CHECK(strcmp(wentries[0].name, "e1u1/glass_window") == 0);
    CHECK(wentries[0].material.lightmap && wentries[0].material.twosided && wentries[0].material.noshadow);
    CHECK(fabsf(wentries[0].material.alpha - 0.5f) < 0.001f);
    CHECK(fabsf(wentries[0].material.envmap - 0.3f) < 0.001f);
    CHECK(strcmp(wentries[0].material.detail_image, "textures/e1u1/glass_detail.tga") == 0);
    CHECK(fabsf(wentries[0].material.detail_scale[0] - 4.0f) < 0.001f);

    CHECK(strcmp(wentries[1].name, "e1u1/mirror_wall") == 0);
    CHECK(wentries[1].material.mirror);
    CHECK(wentries[1].material.has_tcmod_scroll);
    CHECK(wentries[1].material.has_tcmod_rotate && fabsf(wentries[1].material.tcmod_rotate - 90.0f) < 0.001f);
    CHECK(wentries[1].material.has_tcmod_scale && fabsf(wentries[1].material.tcmod_scale[0] - 2.0f) < 0.001f);
    float eu = 0.0f, ev = 0.0f;
    Kmq2Script_EvalUV(&wentries[1].material, 1.0f, 0.5f, 0.5f, &eu, &ev);
    CHECK(fabsf(eu - 1.25f) < 0.01f && fabsf(ev - (-0.5f)) < 0.01f);

    CHECK(strcmp(wentries[2].name, "e1u1/neon_anim") == 0);
    CHECK(wentries[2].material.alphatest);
    CHECK(wentries[2].material.anim_count == 3);
    CHECK(fabsf(wentries[2].material.anim_freq - 4.0f) < 0.001f);
    CHECK(strcmp(wentries[2].material.anim_images[2], "textures/e1u1/n2.tga") == 0);
    CHECK(wentries[2].material.glow_wave.type == KMQ2_WAVE_NOISE);
    float nw = Kmq2Script_EvalWave(&wentries[2].material.glow_wave, 1.25f);
    CHECK(nw >= 0.0f && nw <= 1.0f);
}

static void test_savz_zip_roundtrip_and_security(void)
{
    /* Path traversal & malformed entry name rejections */
    CHECK(Kmq2Save_IsSafeEntryName("base1.sv2"));
    CHECK(Kmq2Save_IsSafeEntryName("sub/base1.sav"));
    CHECK(!Kmq2Save_IsSafeEntryName(""));
    CHECK(!Kmq2Save_IsSafeEntryName("../escape.sv2"));
    CHECK(!Kmq2Save_IsSafeEntryName("a/../escape.sv2"));
    CHECK(!Kmq2Save_IsSafeEntryName("/etc/passwd"));
    CHECK(!Kmq2Save_IsSafeEntryName("C:drive.sv2"));
    CHECK(!Kmq2Save_IsSafeEntryName("bad\\slash.sv2"));

    /* Round-trip deflate encode + decode of two entries (<map>.sv2 + <map>.sav) */
    byte sv2_payload[512];
    byte sav_payload[1024];
    for (size_t i = 0; i < sizeof(sv2_payload); i++)
        sv2_payload[i] = (byte)((i * 7u) & 0xFFu);
    for (size_t i = 0; i < sizeof(sav_payload); i++)
        sav_payload[i] = (byte)('A' + (i % 26u));

    const kmq2_zip_entry_in_t entries[2] = {
        { "base1.sv2", sv2_payload, sizeof(sv2_payload) },
        { "base1.sav", sav_payload, sizeof(sav_payload) },
    };
    byte *zip_buf = NULL;
    size_t zip_size = 0;
    CHECK(Kmq2Save_WriteZipBuffer(entries, 2, &zip_buf, &zip_size));
    CHECK(zip_buf != NULL && zip_size > 22 && zip_size < sizeof(sv2_payload) + sizeof(sav_payload));

    byte *out_sv2 = NULL, *out_sav = NULL;
    size_t out_sv2_sz = 0, out_sav_sz = 0;
    CHECK(Kmq2Save_ReadZipEntryFromBuffer(zip_buf, zip_size, "base1.sv2", &out_sv2, &out_sv2_sz));
    CHECK(out_sv2_sz == sizeof(sv2_payload) && memcmp(out_sv2, sv2_payload, sizeof(sv2_payload)) == 0);
    CHECK(Kmq2Save_ReadZipEntryFromBuffer(zip_buf, zip_size, "BASE1.SAV", &out_sav, &out_sav_sz));
    CHECK(out_sav_sz == sizeof(sav_payload) && memcmp(out_sav, sav_payload, sizeof(sav_payload)) == 0);
    free(out_sv2);
    free(out_sav);

    /* Corrupt a payload byte -> CRC-32 mismatch must reject */
    byte *corrupt = malloc(zip_size);
    CHECK(corrupt != NULL);
    memcpy(corrupt, zip_buf, zip_size);
    corrupt[45] ^= 0x55u;
    byte *bad_out = NULL;
    size_t bad_sz = 0;
    CHECK(!Kmq2Save_ReadZipEntryFromBuffer(corrupt, zip_size, "base1.sv2", &bad_out, &bad_sz));
    CHECK(bad_out == NULL);
    free(corrupt);

    /* Truncated buffer must fail cleanly */
    CHECK(!Kmq2Save_ReadZipEntryFromBuffer(zip_buf, 12, "base1.sv2", &bad_out, &bad_sz));
    CHECK(!Kmq2Save_ReadZipEntryFromBuffer(zip_buf, zip_size - 4, "base1.sv2", &bad_out, &bad_sz));

    /* Round 8: Central-directory entry containing embedded NUL byte must be rejected */
    {
        byte *nul_zip = malloc(zip_size);
        CHECK(nul_zip != NULL);
        memcpy(nul_zip, zip_buf, zip_size);
        /* Locate "base1.sv2" inside central directory (after local header + compressed payloads) */
        size_t cd_pos = 0;
        for (size_t k = 0; k + 46u + 9u <= zip_size; k++) {
            if (nul_zip[k] == 0x50 && nul_zip[k + 1] == 0x4b &&
                nul_zip[k + 2] == 0x01 && nul_zip[k + 3] == 0x02) {
                cd_pos = k;
                break;
            }
        }
        CHECK(cd_pos > 0);
        nul_zip[cd_pos + 46u + 4u] = '\0'; /* turn "base1.sv2" into "base\0.sv2" */
        CHECK(!Kmq2Save_ReadZipEntryFromBuffer(nul_zip, zip_size, "base", &bad_out, &bad_sz));
        CHECK(bad_out == NULL);
        free(nul_zip);
    }
    free(zip_buf);

    /* Round 8: Kmq2Save_UpsertZipEntryToOSFile must reject entry #65 cleanly instead
     * of silently dropping entry #63 when the 64-entry cap is reached. */
    {
        const char *tmp_savz = "kmq2_r8_cap_test.savz";
        remove(tmp_savz);
        byte payload[8] = { 'D', 'A', 'T', 'A', 1, 2, 3, 4 };
        kmq2_zip_entry_in_t bulk[63];
        char bulk_names[63][32];
        for (int i = 0; i < 63; i++) {
            snprintf(bulk_names[i], sizeof(bulk_names[i]), "lvl_%02d.sav", i);
            bulk[i].name = bulk_names[i];
            bulk[i].data = payload;
            bulk[i].size = sizeof(payload);
        }
        byte *init_zip = NULL;
        size_t init_sz = 0;
        CHECK(Kmq2Save_WriteZipBuffer(bulk, 63, &init_zip, &init_sz));
        FILE *fp = fopen(tmp_savz, "wb");
        CHECK(fp != NULL);
        CHECK(fwrite(init_zip, 1, init_sz, fp) == init_sz);
        fclose(fp);
        free(init_zip);

        /* 64th distinct entry fits exactly */
        CHECK(Kmq2Save_UpsertZipEntryToOSFile(tmp_savz, "lvl_63.sav", payload, sizeof(payload)));
        /* 65th distinct entry MUST fail cleanly and leave lvl_62.sav & lvl_63.sav intact */
        CHECK(!Kmq2Save_UpsertZipEntryToOSFile(tmp_savz, "lvl_64.sav", payload, sizeof(payload)));
        byte *chk = NULL;
        size_t chk_sz = 0;
        CHECK(Kmq2Save_ReadZipEntryFromOSFile(tmp_savz, "lvl_62.sav", &chk, &chk_sz));
        free(chk);
        chk = NULL;
        CHECK(Kmq2Save_ReadZipEntryFromOSFile(tmp_savz, "lvl_63.sav", &chk, &chk_sz));
        free(chk);
        remove(tmp_savz);
    }
}

static void test_arena_parser(void)
{
    const char *sample =
        "// Standard Q3 / KMQuake2 arena definition\n"
        "{\n"
        "    map        \"q2dm1\"\n"
        "    longname   \"^2The Edge\"\n"
        "    type       \"dm team duel\"\n"
        "    fraglimit  30\n"
        "    bots       \"grunt major\"\n"
        "}\n"
        "/* Multi-line comment */\n"
        "{\n"
        "    map        q2ctf1\n"
        "    longname   \"McKinley Revival\"\n"
        "    type       \"ctf 3tctf\"\n"
        "}\n"
        "{\n"
        "    map        \"q2dm1\"\n"
        "    longname   \"The Edge (HD)\"\n"
        "    type       \"ffa\"\n"
        "}\n";

    arena_info_t entries[16];
    size_t count = 0;
    size_t n = Arena_ParseBuffer(sample, entries, 16, &count);
    CHECK(n == 3 && count == 2); /* duplicate q2dm1 overrides earlier entry */
    CHECK(strcmp(entries[0].map, "q2dm1") == 0);
    CHECK(strcmp(entries[0].longname, "The Edge (HD)") == 0);
    CHECK((entries[0].types & ARENA_TYPE_DM) != 0u);
    CHECK(strcmp(entries[1].map, "q2ctf1") == 0);
    CHECK(strcmp(entries[1].longname, "McKinley Revival") == 0);
    CHECK((entries[1].types & (ARENA_TYPE_CTF | ARENA_TYPE_3TCTF)) == (ARENA_TYPE_CTF | ARENA_TYPE_3TCTF));

    char fmt[64];
    CHECK(Arena_FormatTypes(entries[1].types, fmt, sizeof(fmt)) > 0);
    CHECK(strstr(fmt, "CTF") != NULL && strstr(fmt, "3TCTF") != NULL);

    /* Empty quoted values (e.g. bots "") must not truncate subsequent block keys */
    {
        const char *empty_quoted =
            "{\n"
            "  map \"q2dm2\"\n"
            "  bots \"\"\n"
            "  longname \"Tokay's Towers\"\n"
            "  type \"dm ctf\"\n"
            "}\n";
        arena_info_t eq[2];
        size_t eq_count = 0;
        Arena_ParseBuffer(empty_quoted, eq, 2, &eq_count);
        CHECK(eq_count == 1);
        CHECK(strcmp(eq[0].map, "q2dm2") == 0);
        CHECK(strcmp(eq[0].longname, "Tokay's Towers") == 0);
        CHECK((eq[0].types & (ARENA_TYPE_DM | ARENA_TYPE_CTF)) == (ARENA_TYPE_DM | ARENA_TYPE_CTF));
    }

    /* Malformed / unclosed block must not crash or emit empty map */
    arena_info_t bad[4];
    size_t bcount = 0;
    Arena_ParseBuffer("{ longname \"No Map\" } { map \"\" }", bad, 4, &bcount);
    CHECK(bcount == 0);
}

static void test_gravitybone_level_effects(void)
{
    CHECK(GB_HasEffectLayout(KMQ2_ABI_GRAVITYBONE, 1892) == (sizeof(void *) == 4));
    CHECK(!GB_HasEffectLayout(KMQ2_ABI_TFOL, 1892));
    CHECK(!GB_HasEffectLayout(KMQ2_ABI_STANDARD, 1892));
    CHECK(!GB_HasEffectLayout(KMQ2_ABI_GRAVITYBONE, 1896));

    // Synthetic x86 records. Exercise the byte layout on x64 hosts too.
    uint32_t ent[4][1892 / 4] = { 0 }, expected[4][1892 / 4];
    kmq2_game_export_t game = {
        .edicts = (kmq2_edict_t *)ent, .edict_size = sizeof(ent[0]),
        .num_edicts = 4, .max_edicts = 4
    };
    gb_effects_t effects = { 0 };
    for (int i = 0; i < 4; i++) {
        ent[i][108 / 4] = i != 3;
        ent[i][280 / 4] = i ? 137 : 1;
        ent[i][768 / 4] = i == 1 ? 54 : 5;
        ent[i][556 / 4] = 0x1000 + i;
    }
    CHECK(GB_LevelEffects(&effects, &game, false));

    // Swap styles on load. Only active target_effect.play fields can change.
    ent[1][768 / 4] = 5;
    ent[2][768 / 4] = 54;
    for (int i = 0; i < 4; i++)
        ent[i][556 / 4] = 0xdeadbeef;
    memcpy(expected, ent, sizeof(ent));
    expected[1][556 / 4] = 0x1002;
    expected[2][556 / 4] = 0x1001;
    CHECK(GB_LevelEffects(&effects, &game, true));
    CHECK(!memcmp(expected, ent, sizeof(ent)));

    ent[1][768 / 4] = 55;
    CHECK(!GB_LevelEffects(&effects, &game, true));
    ent[1][768 / 4] = UINT32_MAX;
    CHECK(!GB_LevelEffects(&effects, &game, false));
    ent[1][768 / 4] = 5;
    game.num_edicts++;
    CHECK(!GB_LevelEffects(&effects, &game, true));
    game.num_edicts--;
    game.edict_size--;
    CHECK(!GB_LevelEffects(&effects, &game, false));
    game.edict_size++;
    game.edicts = NULL;
    CHECK(!GB_LevelEffects(&effects, &game, true));
}

int main(void)
{
    test_abi_layouts();
    test_gravitybone_level_effects();
    test_configstring_remap();
    test_kmq2_pmove_large_coords_and_fly_mult();
    test_kmq2_script_parser();
    test_savz_zip_roundtrip_and_security();
    test_arena_parser();
    printf("kmq2_abi_tests: ALL PASSED\n");
    return 0;
}
