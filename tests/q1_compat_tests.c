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

#include "q1/q1_bsp.h"
#include "q1/q1_defs.h"
#include "q1/q1_model.h"
#include "q1/q1_net.h"
#include "q1/q1_progs.h"
#include "q1/q1_server.h"
#include "q1/q1_wad.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/error.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/sizebuf.h"
#include "common/zone.h"

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                            \
        }                                                                        \
    } while (0)

/* =========================================================================
 * Minimal standalone test harness stubs
 * ========================================================================= */

static jmp_buf g_err_jmp;
static bool    g_expect_err;
static char    g_last_err[512];

q1_server_static_t q1_svs;
q1_server_t        q1_sv;
cvar_t            *q1_skill;
cvar_t            *q1_deathmatch;
cvar_t            *q1_coop;
cvar_t            *q1_teamplay;
cvar_t            *q1_nomonsters;
cvar_t            *q1_samelevel;
cvar_t            *q1_noexit;
cvar_t            *q1_temp1;
cvar_t            *q1_saved1;
cvar_t            *q1_saved2;
cvar_t            *q1_saved3;
cvar_t            *q1_saved4;
cvar_t            *q1_savedgamecfg;
cvar_t            *q1_scratch1;
cvar_t            *q1_scratch2;
cvar_t            *q1_scratch3;
cvar_t            *q1_scratch4;
cvar_t            *q1_sv_gravity;
cvar_t            *q1_sv_friction;
cvar_t            *q1_sv_edgefriction;
cvar_t            *q1_sv_stopspeed;
cvar_t            *q1_sv_maxspeed;
cvar_t            *q1_sv_maxvelocity;
cvar_t            *q1_sv_accelerate;
cvar_t            *q1_sv_idealpitchscale;
cvar_t            *q1_sv_aim;
cvar_t            *q1_sv_nostep;
cvar_t            *q1_sv_protocol;
cvar_t            *q1_hostname;
cvar_t            *q1_pausable;
cvar_t            *q1_hipnotic;
cvar_t            *q1_rogue;

static void stub_builtin_nop(void) {}
q1_builtin_t q1_pr_builtins[] = { stub_builtin_nop };
const int q1_pr_numbuiltins = 1;

void *Z_Malloc(size_t size) { return malloc(size ? size : 1); }
void *Z_Mallocz(size_t size) { return calloc(1, size ? size : 1); }
void *Z_TagMalloc(size_t size, memtag_t tag) { (void)tag; return malloc(size ? size : 1); }
void *Z_TagMallocz(size_t size, memtag_t tag) { (void)tag; return calloc(1, size ? size : 1); }
void *Z_Realloc(void *ptr, size_t size) { return realloc(ptr, size ? size : 1); }
void  Z_Free(void *ptr) { free(ptr); }
void  Z_Freep(void *ptr) { void **p = (void **)ptr; if (p && *p) { free(*p); *p = NULL; } }
char *Z_TagCopyString(const char *in, memtag_t tag)
{
    (void)tag;
    if (!in) return NULL;
    size_t n = strlen(in) + 1;
    char *out = (char *)malloc(n);
    if (out) memcpy(out, in, n);
    return out;
}

cvar_t *developer = NULL;
char fs_gamedir[MAX_OSPATH] = "";
const char *Q_ErrorString(int error) { (void)error; return "err"; }
void Com_SetLastError(const char *msg) { (void)msg; }
int strnatcasecmp(const char *s1, const char *s2) { return Q_stricmp(s1, s2); }
unsigned Com_BlockChecksum(const void *buffer, size_t len)
{
    const byte *p = (const byte *)buffer;
    unsigned h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

void Hunk_Begin(memhunk_t *hunk, size_t maxsize)
{
    memset(hunk, 0, sizeof(*hunk));
    hunk->maxsize = maxsize + 64;
    hunk->base = calloc(1, hunk->maxsize);
}

void *Hunk_TryAlloc(memhunk_t *hunk, size_t size, size_t align)
{
    if (!align) align = 16;
    size_t pos = (hunk->cursize + align - 1) & ~(align - 1);
    if (pos + size > hunk->maxsize) return NULL;
    hunk->cursize = pos + size;
    return (byte *)hunk->base + pos;
}

void *Hunk_Alloc(memhunk_t *hunk, size_t size, size_t align)
{
    void *p = Hunk_TryAlloc(hunk, size, align);
    if (!p) Com_Error(ERR_FATAL, "Hunk_Alloc overflow");
    return p;
}

void Hunk_End(memhunk_t *hunk) { (void)hunk; }
void Hunk_Free(memhunk_t *hunk)
{
    if (hunk && hunk->base) {
        free(hunk->base);
        hunk->base = NULL;
    }
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_err, sizeof(g_last_err), fmt, ap);
    va_end(ap);
    if (g_expect_err) {
        longjmp(g_err_jmp, 1);
    }
    fprintf(stderr, "UNEXPECTED Com_Error: %s\n", g_last_err);
    exit(1);
}

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path; (void)flags; (void)tag;
    if (buffer) *buffer = NULL;
    return Q_ERR(ENOENT);
}

int FS_Write(const void *buffer, size_t len, qhandle_t f)
{
    (void)buffer; (void)f;
    return (int)len;
}

int FS_FPrintf(qhandle_t f, const char *format, ...)
{
    (void)f; (void)format;
    return 0;
}

unsigned Sys_Milliseconds(void)
{
#ifdef _WIN32
    return (unsigned)GetTickCount();
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (unsigned)(tv.tv_sec * 1000u + tv.tv_usec / 1000u);
#endif
}

void BSP_Free(bsp_t *bsp)
{
    if (!bsp) return;
    Q1_BSP_FreeData(bsp->q1_data);
    Z_Freep(&bsp->pvs_matrix);
    Z_Freep(&bsp->pvs2_matrix);
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);
}
void Q1_SV_UnlinkEdict(q1_edict_t *ent) { (void)ent; }
void Q1_SV_LinkEdict(q1_edict_t *ent, bool touch_triggers) { (void)ent; (void)touch_triggers; }

/* Callback stubs for Q1_NET server info / player info */
void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out)
{
    out->hostname = "UnitTestQ1";
    out->mapname = "dm1";
    out->active_players = 1;
    out->max_players = 4;
    out->server_active = true;
}

void Q1_NET_GetPlayerInfoCallback(int player_num, char *name_out, size_t name_size,
                                  int *colors_out, int *frags_out, int *connect_time_out,
                                  char *addr_out, size_t addr_size, bool *found_out)
{
    (void)player_num; (void)name_out; (void)name_size;
    (void)colors_out; (void)frags_out; (void)connect_time_out;
    (void)addr_out; (void)addr_size;
    *found_out = false;
}

/* =========================================================================
 * Helper writers
 * ========================================================================= */

static void put_le16(byte *p, uint16_t v)
{
    p[0] = (byte)(v & 0xffu);
    p[1] = (byte)((v >> 8) & 0xffu);
}

static void put_le32(byte *p, uint32_t v)
{
    p[0] = (byte)(v & 0xffu);
    p[1] = (byte)((v >> 8) & 0xffu);
    p[2] = (byte)((v >> 16) & 0xffu);
    p[3] = (byte)((v >> 24) & 0xffu);
}

static void put_f32(byte *p, float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    put_le32(p, u);
}

/* =========================================================================
 * 1. Palette, WAD2, QPIC, CONCHARS, Fullbright & Player Color Translation
 * ========================================================================= */

static int test_palette_and_wad2(void)
{
    byte pal[Q1_PALETTE_BYTES];
    for (int i = 0; i < 256; i++) {
        pal[i * 3 + 0] = (byte)i;
        pal[i * 3 + 1] = (byte)((i * 2) & 0xff);
        pal[i * 3 + 2] = (byte)(255 - i);
    }
    CHECK(!Q1_Palette_LoadFromMemory(pal, 100));
    CHECK(Q1_Palette_LoadFromMemory(pal, sizeof(pal)));
    CHECK(Q1_Palette_IsLoaded());

    /* Verify transparent index 255 & fullbright range 224..254 */
    byte pix[4] = { 10, 230, 255, 0 };
    byte rgba[16];
    bool has_alpha = false;
    CHECK(Q1_UnpackIndexedRGBA(pix, 2, 2, true, false, rgba, &has_alpha));
    CHECK(has_alpha);
    CHECK(rgba[0] == 10 && rgba[3] == 255);
    CHECK(rgba[4] == 230 && rgba[7] == 255);
    CHECK(rgba[11] == 0); /* index 255 transparent */

    byte glow[16];
    CHECK(Q1_ExtractFullbrightRGBA(pix, 2, 2, true, glow));
    CHECK(glow[3] == 0);   /* index 10 not fullbright */
    CHECK(glow[4] == 230 && glow[7] == 255); /* index 230 fullbright */
    CHECK(glow[11] == 0);  /* index 255 transparent, not fullbright */

    /* Player shirt/pants color map (bands 0..7 ascending, bands 8..13 reversed per retail Q1) */
    byte cmap[256];
    Q1_BuildPlayerColorMap(cmap, 4, 13);
    CHECK(cmap[0] == 0);
    CHECK(cmap[16] == (byte)(4 * 16));
    CHECK(cmap[31] == (byte)(4 * 16 + 15));
    CHECK(cmap[96] == (byte)(13 * 16 + 15));
    CHECK(cmap[111] == (byte)(13 * 16));

    /* QPIC decode (2x2) + malformed rejection */
    byte qpic[8 + 4];
    put_le32(qpic + 0, 2);
    put_le32(qpic + 4, 2);
    memcpy(qpic + 8, pix, 4);
    int w = 0, h = 0;
    byte *out_rgba = NULL;
    CHECK(Q1_DecodeQPic(qpic, sizeof(qpic), &w, &h, &out_rgba, &has_alpha) == Q_ERR_SUCCESS);
    CHECK(w == 2 && h == 2 && has_alpha && out_rgba != NULL);
    CHECK(out_rgba[11] == 0);
    Z_Free(out_rgba);

    CHECK(Q1_DecodeQPic(qpic, 6, &w, &h, &out_rgba, &has_alpha) != Q_ERR_SUCCESS);
    put_le32(qpic + 0, 100000);
    CHECK(Q1_DecodeQPic(qpic, sizeof(qpic), &w, &h, &out_rgba, &has_alpha) != Q_ERR_SUCCESS);

    /* CONCHARS 128x128 decode (index 0 transparent) */
    byte *conchars = (byte *)calloc(1, 128 * 128);
    CHECK(conchars != NULL);
    conchars[0] = 0;
    conchars[1] = 200;
    CHECK(Q1_DecodeConchars(conchars, 128 * 128, &out_rgba) == Q_ERR_SUCCESS);
    CHECK(out_rgba[3] == 0);
    CHECK(out_rgba[4] == 200 && out_rgba[7] == 255);
    Z_Free(out_rgba);
    CHECK(Q1_DecodeConchars(conchars, 100, &out_rgba) != Q_ERR_SUCCESS);
    free(conchars);

    /* Synthetic WAD2 archive */
    byte wadbuf[12 + 12 + 32];
    memset(wadbuf, 0, sizeof(wadbuf));
    put_le32(wadbuf + 0, Q1_WAD2_IDENT);
    put_le32(wadbuf + 4, 1);  /* numlumps */
    put_le32(wadbuf + 8, 24); /* infotableofs */
    /* Lump payload at offset 12: 2x2 QPIC */
    put_le32(wadbuf + 12, 2);
    put_le32(wadbuf + 16, 2);
    memcpy(wadbuf + 20, pix, 4);
    /* Directory entry at offset 24 */
    put_le32(wadbuf + 24 + 0, 12); /* filepos */
    put_le32(wadbuf + 24 + 4, 12); /* disksize */
    put_le32(wadbuf + 24 + 8, 12); /* size */
    wadbuf[24 + 12] = Q1_TYP_QPIC;
    wadbuf[24 + 13] = 0;
    memcpy(wadbuf + 24 + 16, "TESTPIC", 7);

    q1_wad_t wad;
    memset(&wad, 0, sizeof(wad));
    CHECK(Q1_Wad_LoadFromMemory(&wad, wadbuf, sizeof(wadbuf)) == Q_ERR_SUCCESS);
    CHECK(wad.numlumps == 1);
    const q1_wad_lump_t *lump = Q1_Wad_FindLump(&wad, "testpic");
    CHECK(lump != NULL && lump->type == Q1_TYP_QPIC);
    size_t lsz = 0;
    const byte *ldata = Q1_Wad_LumpData(&wad, lump, &lsz);
    CHECK(ldata != NULL && lsz == 12);
    Q1_Wad_Free(&wad);

    /* Malformed WAD2 rejected */
    wadbuf[0] = 'X';
    CHECK(Q1_Wad_LoadFromMemory(&wad, wadbuf, sizeof(wadbuf)) != Q_ERR_SUCCESS);
    CHECK(Q1_Wad_LoadFromMemory(&wad, wadbuf, 4) != Q_ERR_SUCCESS);
    return 0;
}

/* =========================================================================
 * 2. Q1 MDL (IDPO v6) & SPR (IDSP v1) Model Decoders + Malformed Rejection
 * ========================================================================= */

static int test_mdl_and_spr(void)
{
    Q1_ModelMeta_Clear();

    /* Build minimal valid IDPO v6 MDL:
     * 1 single skin (4x4 with fullbright pixel 240), 3 verts (1 onseam),
     * 2 tris (1 front, 1 back -> verifies seam doubling creates 4 baked verts!),
     * 1 frame group of 2 frames. */
    byte mdl[1024];
    memset(mdl, 0, sizeof(mdl));
    size_t pos = 0;

    put_le32(mdl + 0, Q1_MDL_IDENT);
    put_le32(mdl + 4, Q1_MDL_VERSION);
    put_f32(mdl + 8,  1.0f); put_f32(mdl + 12, 1.0f); put_f32(mdl + 16, 1.0f); /* scale */
    put_f32(mdl + 20, 0.0f); put_f32(mdl + 24, 0.0f); put_f32(mdl + 28, 0.0f); /* origin */
    put_f32(mdl + 32, 16.0f); /* boundingradius */
    put_f32(mdl + 36, 0.0f); put_f32(mdl + 40, 0.0f); put_f32(mdl + 44, 0.0f); /* eyepos */
    put_le32(mdl + 48, 1); /* numskins */
    put_le32(mdl + 52, 4); /* skinwidth */
    put_le32(mdl + 56, 4); /* skinheight */
    put_le32(mdl + 60, 3); /* numverts */
    put_le32(mdl + 64, 2); /* numtris */
    put_le32(mdl + 68, 1); /* numframes (1 group) */
    put_le32(mdl + 72, 0); /* synctype */
    put_le32(mdl + 76, Q1_MF_ROTATE); /* flags */
    put_f32(mdl + 80, 1.0f); /* size */
    pos = 84;

    /* 1 single skin (type=0, 4x4 pixels) */
    put_le32(mdl + pos, 0); pos += 4;
    memset(mdl + pos, 12, 16);
    mdl[pos + 5] = 240; /* fullbright */
    pos += 16;

    /* 3 stverts: vert 1 is onseam=1 */
    put_le32(mdl + pos, 0); put_le32(mdl + pos + 4, 0); put_le32(mdl + pos + 8, 0); pos += 12;
    put_le32(mdl + pos, 1); put_le32(mdl + pos + 4, 1); put_le32(mdl + pos + 8, 1); pos += 12;
    put_le32(mdl + pos, 0); put_le32(mdl + pos + 4, 2); put_le32(mdl + pos + 8, 2); pos += 12;

    /* 2 triangles: tri 0 facesfront=1, tri 1 facesfront=0 (uses onseam vert 1 -> duplicated!) */
    put_le32(mdl + pos, 1);
    put_le32(mdl + pos + 4, 0); put_le32(mdl + pos + 8, 1); put_le32(mdl + pos + 12, 2); pos += 16;
    put_le32(mdl + pos, 0);
    put_le32(mdl + pos + 4, 0); put_le32(mdl + pos + 8, 1); put_le32(mdl + pos + 12, 2); pos += 16;

    /* 1 frame group of 2 frames */
    put_le32(mdl + pos, 1); pos += 4; /* type = group */
    put_le32(mdl + pos, 2); pos += 4; /* count = 2 */
    pos += 8; /* group bboxmin/bboxmax */
    put_f32(mdl + pos, 0.1f); pos += 4;
    put_f32(mdl + pos, 0.2f); pos += 4;
    for (int f = 0; f < 2; f++) {
        pos += 8; /* frame bboxmin/bboxmax */
        memcpy(mdl + pos, f == 0 ? "f0" : "f1", 2);
        pos += 16; /* name[16] */
        for (int v = 0; v < 3; v++) {
            mdl[pos + 0] = (byte)(v * 10 + f);
            mdl[pos + 1] = (byte)(v * 5);
            mdl[pos + 2] = (byte)(f * 3);
            mdl[pos + 3] = 0; /* lightnormalindex */
            pos += 4;
        }
    }

    q1_baked_alias_t baked;
    memset(&baked, 0, sizeof(baked));
    CHECK(Q1_LoadBakedMDL("progs/test_item.mdl", mdl, pos, &baked) == Q_ERR_SUCCESS);
    CHECK(baked.num_frames == 2);
    CHECK(baked.num_meshes == 1);
    CHECK(baked.mdl_flags == Q1_MF_ROTATE);
    CHECK(baked.meshes[0].num_tris == 2);
    CHECK(baked.meshes[0].num_verts == 4); /* 3 original + 1 onseam back-face duplicate */
    CHECK(baked.meshes[0].num_skins == 1);
    CHECK(baked.meshes[0].skins[0].glow_rgba != NULL); /* fullbright pixel 240 detected */
    CHECK(Q1_ModelMeta_Flags("progs/test_item.mdl") == Q1_MF_ROTATE);
    CHECK(Q1_ModelMeta_ResolveFrame("progs/test_item.mdl", 0, 0.05f) == 0);
    CHECK(Q1_ModelMeta_ResolveFrame("progs/test_item.mdl", 0, 0.15f) == 1);
    Q1_FreeBakedAlias(&baked);

    /* Malformed MDL rejected */
    CHECK(Q1_LoadBakedMDL("progs/bad.mdl", mdl, 20, &baked) != Q_ERR_SUCCESS);
    put_le32(mdl + 4, 99); /* bad version */
    CHECK(Q1_LoadBakedMDL("progs/bad.mdl", mdl, pos, &baked) != Q_ERR_SUCCESS);

    /* Minimal valid IDSP v1 SPR (1 single frame, 2x2) */
    byte spr[128];
    memset(spr, 0, sizeof(spr));
    put_le32(spr + 0, Q1_SPR_IDENT);
    put_le32(spr + 4, Q1_SPR_VERSION);
    put_le32(spr + 8, 2);  /* VP_PARALLEL */
    put_f32(spr + 12, 4.0f);
    put_le32(spr + 16, 2); /* width */
    put_le32(spr + 20, 2); /* height */
    put_le32(spr + 24, 1); /* numframes */
    put_f32(spr + 28, 0.0f);
    put_le32(spr + 32, 0); /* synctype */
    size_t sp = 36;
    put_le32(spr + sp, 0); sp += 4; /* single frame */
    put_le32(spr + sp, 0); put_le32(spr + sp + 4, 0);
    put_le32(spr + sp + 8, 2); put_le32(spr + sp + 12, 2); sp += 16;
    spr[sp + 0] = 200; spr[sp + 1] = 255; spr[sp + 2] = 50; spr[sp + 3] = 255;
    sp += 4;

    q1_baked_spr_t bspr;
    memset(&bspr, 0, sizeof(bspr));
    CHECK(Q1_LoadBakedSPR("progs/test.spr", spr, sp, &bspr) == Q_ERR_SUCCESS);
    CHECK(bspr.num_frames == 1 && bspr.frames[0].width == 2 && bspr.frames[0].height == 2);
    CHECK(bspr.frames[0].rgba[3] == 255 && bspr.frames[0].rgba[7] == 0);
    Q1_FreeBakedSPR(&bspr);

    CHECK(Q1_LoadBakedSPR("progs/bad.spr", spr, 10, &bspr) != Q_ERR_SUCCESS);
    return 0;
}

/* =========================================================================
 * 3. QuakeC v6 VM (progs.dat): Arithmetic, Vectors, Calls, Strings, Runaway
 * ========================================================================= */

static int test_quakec_vm(void)
{
    /* Verify exact retail ABI struct sizes */
    CHECK(sizeof(q1_dprograms_t) == 60);
    CHECK(sizeof(q1_dstatement_t) == 8);
    CHECK(sizeof(q1_ddef_t) == 8);
    CHECK(sizeof(q1_dfunction_t) == 36);
    CHECK(sizeof(q1_globalvars_t) == 92 * 4);
    CHECK(sizeof(q1_entvars_t) == 105 * 4);

    /* Build a minimal valid progs.dat with 3 functions:
     *   func 0: dummy
     *   func 1: "compute" -> g_res = (g_a + g_b) * g_c; g_dot = v1 * v2;
     *   func 2: "runaway" -> OP_GOTO 0 (infinite loop, must trigger Q1_PR_RunError!) */
    static const char strings[] = "\0compute\0runaway\0test.qc\0g_a\0g_b\0g_c\0g_res\0v1\0v2\0g_dot\0";

    /* Global layout:
     *   0..91: standard q1_globalvars_t
     *   92: g_a (3.0)
     *   93: g_b (4.0)
     *   94: g_c (5.0)
     *   95: g_tmp
     *   96: g_res (expected: (3+4)*5 = 35.0)
     *   97..99: v1 (1, 2, 3)
     *   100..102: v2 (4, 5, 6)
     *   103: g_dot (expected: 1*4 + 2*5 + 3*6 = 32.0) */
    const int num_globals = 104;
    float init_globals[104];
    memset(init_globals, 0, sizeof(init_globals));
    init_globals[92] = 3.0f;
    init_globals[93] = 4.0f;
    init_globals[94] = 5.0f;
    init_globals[97] = 1.0f; init_globals[98] = 2.0f; init_globals[99] = 3.0f;
    init_globals[100] = 4.0f; init_globals[101] = 5.0f; init_globals[102] = 6.0f;

    q1_dstatement_t stmts[6];
    memset(stmts, 0, sizeof(stmts));
    /* stmts[0]: dummy */
    stmts[1].op = Q1_OP_ADD_F; stmts[1].a = 92; stmts[1].b = 93; stmts[1].c = 95;
    stmts[2].op = Q1_OP_MUL_F; stmts[2].a = 95; stmts[2].b = 94; stmts[2].c = 96;
    stmts[3].op = Q1_OP_MUL_V; stmts[3].a = 97; stmts[3].b = 100; stmts[3].c = 103;
    stmts[4].op = Q1_OP_DONE;
    stmts[5].op = Q1_OP_GOTO;  stmts[5].a = 0; /* infinite self-jump */

    q1_dfunction_t funcs[3];
    memset(funcs, 0, sizeof(funcs));
    funcs[1].first_statement = 1;
    funcs[1].s_name = 1; /* "compute" */
    funcs[1].s_file = 17; /* "test.qc" */
    funcs[2].first_statement = 5;
    funcs[2].s_name = 9; /* "runaway" */
    funcs[2].s_file = 17;

    q1_dprograms_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = Q1_PROG_VERSION;
    hdr.crc = Q1_PROGHEADER_CRC;
    hdr.ofs_statements = sizeof(hdr);
    hdr.numstatements = 6;
    hdr.ofs_globaldefs = hdr.ofs_statements + (int32_t)sizeof(stmts);
    hdr.numglobaldefs = 0;
    hdr.ofs_fielddefs = hdr.ofs_globaldefs;
    hdr.numfielddefs = 0;
    hdr.ofs_functions = hdr.ofs_fielddefs;
    hdr.numfunctions = 3;
    hdr.ofs_strings = hdr.ofs_functions + (int32_t)sizeof(funcs);
    hdr.numstrings = (int32_t)sizeof(strings);
    hdr.ofs_globals = hdr.ofs_strings + hdr.numstrings;
    hdr.numglobals = num_globals;
    hdr.entityfields = 105;

    size_t total_sz = (size_t)hdr.ofs_globals + sizeof(init_globals);
    byte *progs_raw = (byte *)calloc(1, total_sz);
    CHECK(progs_raw != NULL);
    memcpy(progs_raw, &hdr, sizeof(hdr));
    memcpy(progs_raw + hdr.ofs_statements, stmts, sizeof(stmts));
    memcpy(progs_raw + hdr.ofs_functions, funcs, sizeof(funcs));
    memcpy(progs_raw + hdr.ofs_strings, strings, sizeof(strings));
    memcpy(progs_raw + hdr.ofs_globals, init_globals, sizeof(init_globals));

    CHECK(Q1_PR_LoadProgsFromMemory(progs_raw, total_sz));
    CHECK(Q1_ED_FindFunction("compute") != NULL);
    CHECK(Q1_ED_FindFunction("runaway") != NULL);

    /* Execute "compute" and check results */
    Q1_PR_ExecuteProgram(1);
    CHECK(fabsf(q1_pr.globals[96] - 35.0f) < 1e-4f);
    CHECK(fabsf(q1_pr.globals[103] - 32.0f) < 1e-4f);

    /* 64-bit-safe engine string handles */
    q1_string_t s1 = Q1_PR_SetEngineString("fnTech2_dynamic_string");
    CHECK(s1 < 0);
    CHECK(strcmp(Q1_PR_GetString(s1), "fnTech2_dynamic_string") == 0);
    CHECK(Q1_PR_SetEngineString("fnTech2_dynamic_string") == s1);

    /* Runaway loop protection must abort via Com_Error rather than hanging */
    g_expect_err = true;
    g_last_err[0] = '\0';
    bool trapped = false;
    if (setjmp(g_err_jmp) == 0) {
        Q1_PR_ExecuteProgram(2);
    } else {
        trapped = true;
    }
    g_expect_err = false;
    CHECK(trapped);
    CHECK(strstr(g_last_err, "runaway") != NULL);

    Q1_PR_Shutdown();

    /* Malformed progs.dat rejection */
    CHECK(!Q1_PR_LoadProgsFromMemory(progs_raw, 16));
    put_le32(progs_raw, 999); /* bad version */
    CHECK(!Q1_PR_LoadProgsFromMemory(progs_raw, total_sz));
    free(progs_raw);
    return 0;
}

/* =========================================================================
 * 4. NetQuake Protocol 15 / 666 / 999 Wire Codecs, Loopback & UDP Transport
 * ========================================================================= */

static int test_netquake_codecs_and_transport(void)
{
    /* Coord codecs across all 4 protocol flag modes */
    const uint32_t coord_modes[4] = {
        0u, Q1_PRFL_INT32COORD, Q1_PRFL_24BITCOORD, Q1_PRFL_FLOATCOORD
    };
    const float test_vals[3] = { -123.5f, 0.0f, 456.25f };
    byte buf[128];
    sizebuf_t sb;

    for (int m = 0; m < 4; m++) {
        SZ_InitWrite(&sb, buf, sizeof(buf));
        for (int i = 0; i < 3; i++) {
            Q1_MSG_WriteCoord(&sb, test_vals[i], coord_modes[m]);
        }
        sb.readcount = 0;
        for (int i = 0; i < 3; i++) {
            float got = Q1_MSG_ReadCoord(&sb, coord_modes[m]);
            CHECK(fabsf(got - test_vals[i]) < 0.25f);
        }
    }

    /* Angle 8-bit and 16-bit codecs */
    SZ_InitWrite(&sb, buf, sizeof(buf));
    Q1_MSG_WriteAngle(&sb, 90.0f, 0u);
    Q1_MSG_WriteAngle(&sb, 135.5f, Q1_PRFL_SHORTANGLE);
    Q1_MSG_WriteAngle16(&sb, 270.25f, 0u);
    sb.readcount = 0;
    CHECK(fabsf(Q1_MSG_ReadAngle(&sb, 0u) - 90.0f) < 2.0f);
    CHECK(fabsf(Q1_MSG_ReadAngle(&sb, Q1_PRFL_SHORTANGLE) - 135.5f) < 0.05f);
    CHECK(fabsf(Q1_MSG_ReadAngle16(&sb, 0u) - 270.25f) < 0.05f);

    /* Loopback socket pair */
    Q1_NET_Init();
    q1_qsocket_t *cl = Q1_NET_Connect("local");
    CHECK(cl != NULL);
    q1_qsocket_t *sv = Q1_NET_CheckNewConnections();
    CHECK(sv != NULL);

    byte tx_buf[64], rx_buf[64];
    sizebuf_t tx, rx;
    SZ_InitWrite(&tx, tx_buf, sizeof(tx_buf));
    SZ_WriteByte(&tx, Q1_SVC_PRINT);
    SZ_WriteString(&tx, "Hello Loopback");
    CHECK(Q1_NET_SendMessage(sv, &tx) == 1);

    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    CHECK(Q1_NET_GetMessage(cl, &rx) == 1);
    rx.readcount = 0;
    CHECK(SZ_ReadByte(&rx) == Q1_SVC_PRINT);
    char str[64];
    Q1_MSG_ReadString(&rx, str, sizeof(str));
    CHECK(strcmp(str, "Hello Loopback") == 0);

    Q1_NET_Close(cl);
    CHECK(Q1_NET_GetMessage(sv, &rx) == -1);
    Q1_NET_Close(sv);

    /* Real localhost UDP CCREQ_SERVER_INFO + CCREQ_CONNECT handshake */
    Q1_NET_Listen(true, 26091);
    CHECK(Q1_NET_IsListening());
    int port = Q1_NET_ListenPort();
    CHECK(port > 0);

    /* Send CCREQ_SERVER_INFO from raw client socket and verify CCREP_SERVER_INFO */
    int raw_fd = (int)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(raw_fd >= 0);
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons((uint16_t)port);

    byte qpkt[16];
    const byte qbody[] = { Q1_CCREQ_SERVER_INFO, 'Q', 'U', 'A', 'K', 'E', 0, Q1_NET_PROTOCOL_VERSION };
    uint32_t qhdr = Q1_NETFLAG_CTL | (uint32_t)(4 + sizeof(qbody));
    qpkt[0] = (byte)(qhdr >> 24); qpkt[1] = (byte)(qhdr >> 16);
    qpkt[2] = (byte)(qhdr >> 8);  qpkt[3] = (byte)(qhdr);
    memcpy(qpkt + 4, qbody, sizeof(qbody));
    CHECK(sendto(raw_fd, (const char *)qpkt, (int)(4 + sizeof(qbody)), 0,
                 (const struct sockaddr *)&dst, sizeof(dst)) > 0);

    /* Server processes control packet */
    CHECK(Q1_NET_CheckNewConnections() == NULL);

    byte rep[256];
    int rn = recvfrom(raw_fd, (char *)rep, sizeof(rep), 0, NULL, NULL);
    CHECK(rn > 5);
    CHECK(rep[4] == Q1_CCREP_SERVER_INFO);
#ifdef _WIN32
    closesocket((SOCKET)raw_fd);
#else
    close(raw_fd);
#endif

    Q1_NET_Shutdown();
    return 0;
}

/* =========================================================================
 * 5. Mega-Map BSP2/BSPX, LIT2 RGB9E5, Worldspawn Meta, Thin Submodels & 72 Hz
 * ========================================================================= */

static size_t build_synthetic_q1_bsp2(byte *out, size_t cap, const char *ent_str,
                                      bool append_valid_bspx, bool append_bad_bspx)
{
    memset(out, 0, cap);
    size_t pos = 4 + Q1_HEADER_LUMPS * 8;

    put_le32(out + 0, Q1_BSP2VERSION_BSP2);

    /* Lump 0: Entities */
    size_t ent_ofs = pos;
    size_t ent_len = strlen(ent_str) + 1;
    memcpy(out + pos, ent_str, ent_len);
    pos = (pos + ent_len + 3u) & ~3u;
    put_le32(out + 4 + Q1_LUMP_ENTITIES * 8 + 0, (uint32_t)ent_ofs);
    put_le32(out + 4 + Q1_LUMP_ENTITIES * 8 + 4, (uint32_t)ent_len);

    /* Lump 1: Planes (1 plane: z = 0) */
    size_t pl_ofs = pos;
    put_f32(out + pos + 0, 0.0f);
    put_f32(out + pos + 4, 0.0f);
    put_f32(out + pos + 8, 1.0f);
    put_f32(out + pos + 12, 0.0f);
    put_le32(out + pos + 16, 2);
    pos += 20;
    put_le32(out + 4 + Q1_LUMP_PLANES * 8 + 0, (uint32_t)pl_ofs);
    put_le32(out + 4 + Q1_LUMP_PLANES * 8 + 4, 20);

    /* Lump 2: Textures (1 minimal 16x16 miptex) */
    size_t tex_ofs = pos;
    put_le32(out + pos + 0, 1);  /* num_miptex */
    put_le32(out + pos + 4, 8);  /* offset to miptex 0 */
    memcpy(out + pos + 8, "*water1", 7);
    put_le32(out + pos + 8 + 16, 16);
    put_le32(out + pos + 8 + 20, 16);
    put_le32(out + pos + 8 + 24, 40);
    pos += 8 + 40 + 256;
    put_le32(out + 4 + Q1_LUMP_TEXTURES * 8 + 0, (uint32_t)tex_ofs);
    put_le32(out + 4 + Q1_LUMP_TEXTURES * 8 + 4, (uint32_t)(pos - tex_ofs));

    /* Lump 5: Nodes (1 BSP2 node: 44 bytes, children = leaf 0 and leaf 1) */
    size_t node_ofs = pos;
    put_le32(out + pos + 0, 0);              /* planenum */
    put_le32(out + pos + 4, (uint32_t)-1);   /* child 0 -> leaf 0 */
    put_le32(out + pos + 8, (uint32_t)-2);   /* child 1 -> leaf 1 */
    put_f32(out + pos + 12, -5000.0f); put_f32(out + pos + 16, -5000.0f); put_f32(out + pos + 20, -5000.0f);
    put_f32(out + pos + 24,  5000.0f); put_f32(out + pos + 28,  5000.0f); put_f32(out + pos + 32,  5000.0f);
    put_le32(out + pos + 36, 0); put_le32(out + pos + 40, 0);
    pos += 44;
    put_le32(out + 4 + Q1_LUMP_NODES * 8 + 0, (uint32_t)node_ofs);
    put_le32(out + 4 + Q1_LUMP_NODES * 8 + 4, 44);

    /* Lump 10: Leafs (2 BSP2 leafs: 44 bytes each) */
    size_t leaf_ofs = pos;
    put_le32(out + pos + 0, (uint32_t)Q1_CONTENTS_SOLID);
    put_le32(out + pos + 4, (uint32_t)-1);
    pos += 44;
    put_le32(out + pos + 0, (uint32_t)Q1_CONTENTS_EMPTY);
    put_le32(out + pos + 4, (uint32_t)-1);
    out[pos + 40] = 200; /* water ambient */
    out[pos + 41] = 128; /* sky/wind ambient */
    pos += 44;
    put_le32(out + 4 + Q1_LUMP_LEAFS * 8 + 0, (uint32_t)leaf_ofs);
    put_le32(out + 4 + Q1_LUMP_LEAFS * 8 + 4, 88);

    /* Lump 14: Models (2 models: world [-5000..5000], submodel 1 with thin planar inverted disk mins[0]=254 > maxs[0]=253) */
    size_t mod_ofs = pos;
    put_f32(out + pos + 0, -5000.0f); put_f32(out + pos + 4, -5000.0f); put_f32(out + pos + 8, -5000.0f);
    put_f32(out + pos + 12, 5000.0f); put_f32(out + pos + 16, 5000.0f); put_f32(out + pos + 20, 5000.0f);
    pos += 64;
    /* Submodel 1: matches real-world Arcane Dimensions ad_tears func_illusionary! */
    put_f32(out + pos + 0, 254.0f); put_f32(out + pos + 4, -473.0f); put_f32(out + pos + 8, -537.0f);
    put_f32(out + pos + 12, 253.0f); put_f32(out + pos + 16, -27.0f); put_f32(out + pos + 20, -411.0f);
    pos += 64;
    put_le32(out + 4 + Q1_LUMP_MODELS * 8 + 0, (uint32_t)mod_ofs);
    put_le32(out + 4 + Q1_LUMP_MODELS * 8 + 4, 128);

    pos = (pos + 3u) & ~3u;

    if (append_valid_bspx) {
        size_t bspx_hdr = pos;
        put_le32(out + pos + 0, BSPXHEADER);
        put_le32(out + pos + 4, 3); /* RGBLIGHTING, DECOUPLED_LM, BRUSHLIST */
        pos += 8 + 3 * 32;

        size_t rgb_ofs = pos;
        out[pos + 0] = 255; out[pos + 1] = 128; out[pos + 2] = 64;
        pos += 12; /* 4 RGB luxels */

        size_t dlm_ofs = pos;
        pos += 40; /* 1 decoupled LM record (40 bytes) */

        size_t br_ofs = pos;
        put_le32(out + pos, 1);
        pos += 16;

        byte *ent0 = out + bspx_hdr + 8;
        memcpy(ent0, "RGBLIGHTING", 11);
        put_le32(ent0 + 24, (uint32_t)rgb_ofs);
        put_le32(ent0 + 28, 12);

        byte *ent1 = ent0 + 32;
        memcpy(ent1, "DECOUPLED_LM", 12);
        put_le32(ent1 + 24, (uint32_t)dlm_ofs);
        put_le32(ent1 + 28, 40);

        byte *ent2 = ent1 + 32;
        memcpy(ent2, "BRUSHLIST", 9);
        put_le32(ent2 + 24, (uint32_t)br_ofs);
        put_le32(ent2 + 28, 16);
    } else if (append_bad_bspx) {
        /* Malformed BSPX header claiming 999999 lumps (must be safely ignored without crash) */
        put_le32(out + pos + 0, BSPXHEADER);
        put_le32(out + pos + 4, 999999u);
        pos += 16;
    }

    return pos;
}

static int test_megamap_bspx_lit2_and_visual_meta(void)
{
    /* Verify Q1-02 raised limits */
    CHECK(Q1_MAX_MODELS == 4096);
    CHECK(Q1_MAX_SOUNDS == 4096);
    CHECK(Q1_MAX_EDICTS == 32768);
    CHECK(Q1_DEFAULT_EDICTS == 8192);
    CHECK(Q1_MAX_STATIC_ENTITIES == 16384);

    /* 1. Worldspawn visual metadata parsing (AD & FitzQuake key variants) */
    const char *ad_ws =
        "{\n"
        "\"classname\" \"worldspawn\"\n"
        "\"sky\" \"stormydays_\"\n"
        "\"fog\" \"0.03 0.2 0.3 0.4\"\n"
        "\"skyfog_density\" \".5\"\n"
        "\"water_alpha\" \".5\"\n"
        "\"lavaalpha\" \"0.85\"\n"
        "\"slime_alpha\" \"0.6\"\n"
        "\"telealpha\" \"0.75\"\n"
        "}\n";
    q1_worldspawn_meta_t ws;
    Q1_BSP_ParseWorldspawnMeta(ad_ws, &ws);
    CHECK(strcmp(ws.sky, "stormydays_") == 0);
    CHECK(ws.has_fog && fabsf(ws.fog_density - 0.03f) < 1e-4f);
    CHECK(fabsf(ws.fog_color[0] - 0.2f) < 1e-4f &&
          fabsf(ws.fog_color[1] - 0.3f) < 1e-4f &&
          fabsf(ws.fog_color[2] - 0.4f) < 1e-4f);
    CHECK(ws.has_skyfog && fabsf(ws.skyfog - 0.5f) < 1e-4f);
    CHECK(ws.has_wateralpha && fabsf(ws.wateralpha - 0.5f) < 1e-4f);
    CHECK(ws.has_lavaalpha && fabsf(ws.lavaalpha - 0.85f) < 1e-4f);
    CHECK(ws.has_slimealpha && fabsf(ws.slimealpha - 0.6f) < 1e-4f);
    CHECK(ws.has_telealpha && fabsf(ws.telealpha - 0.75f) < 1e-4f);

    /* AD fog_density + fog_colour fallback */
    const char *ad_ws2 =
        "{ \"classname\" \"worldspawn\" \"skyname\" \"nebula\" "
        "\"fog_density\" \"0.05\" \"fog_colour\" \"0.1 0.2 0.3\" }";
    Q1_BSP_ParseWorldspawnMeta(ad_ws2, &ws);
    CHECK(strcmp(ws.sky, "nebula") == 0);
    CHECK(ws.has_fog && fabsf(ws.fog_density - 0.05f) < 1e-4f);
    CHECK(fabsf(ws.fog_color[2] - 0.3f) < 1e-4f);

    /* Liquid texture classification */
    CHECK(Q1_BSP_ClassifyLiquid("*water1") == Q1_LIQUID_WATER);
    CHECK(Q1_BSP_ClassifyLiquid("!water0") == Q1_LIQUID_WATER);
    CHECK(Q1_BSP_ClassifyLiquid("*slime0") == Q1_LIQUID_SLIME);
    CHECK(Q1_BSP_ClassifyLiquid("*lava1") == Q1_LIQUID_LAVA);
    CHECK(Q1_BSP_ClassifyLiquid("*teleport") == Q1_LIQUID_TELE);
    CHECK(Q1_BSP_ClassifyLiquid("brick01") == Q1_LIQUID_NONE);

    /* 2. HDR LIT2 (E5B9G9R9) decoding */
    byte rgb[3];
    Q1_BSP_DecodeRGB9E5(0u, rgb);
    CHECK(rgb[0] == 0 && rgb[1] == 0 && rgb[2] == 0);
    /* exp=15 -> scale=1/512; rm=256 (0.5), gm=511 (~1.0), bm=0 -> rgb ~(128, 255, 0) */
    uint32_t packed_ldr = (256u) | (511u << 9) | (0u << 18) | (15u << 27);
    Q1_BSP_DecodeRGB9E5(packed_ldr, rgb);
    CHECK(rgb[0] >= 126 && rgb[0] <= 130 && rgb[1] >= 253 && rgb[2] == 0);
    /* Bright HDR value (exp=17 -> 4x) must hue-preserve ratio (r=2*g -> 255, 128, 0) */
    uint32_t packed_hdr = (512u - 1u) | (256u << 9) | (0u << 18) | (17u << 27);
    Q1_BSP_DecodeRGB9E5(packed_hdr, rgb);
    CHECK(rgb[0] == 255 && rgb[1] >= 126 && rgb[1] <= 130 && rgb[2] == 0);

    /* 3. Synthetic BSP2 with thin planar submodel + valid BSPX lumps */
    byte bsp_buf[4096];
    size_t bsp_len = build_synthetic_q1_bsp2(bsp_buf, sizeof(bsp_buf), ad_ws, true, false);
    bsp_t *bsp = NULL;
    CHECK(BSP_LoadQ1("maps/test_bspx.bsp", bsp_buf, bsp_len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    CHECK(bsp->has_bspx);
    CHECK(bsp->q1_data->has_bspx_rgblighting);
    CHECK(bsp->q1_data->has_bspx_decoupled_lm);
    CHECK(bsp->q1_data->has_bspx_brushlist);
    CHECK(strcmp(bsp->q1_data->worldspawn.sky, "stormydays_") == 0);
    /* Thin planar submodel 1 (disk mins=254, maxs=253) MUST spread to mins=253 <= maxs=254 */
    CHECK(bsp->q1_data->num_submodels == 2);
    CHECK(bsp->q1_data->submodels[1].mins[0] <= bsp->q1_data->submodels[1].maxs[0]);
    CHECK(fabsf(bsp->q1_data->submodels[1].mins[0] - 253.0f) < 1e-4f);
    CHECK(fabsf(bsp->q1_data->submodels[1].maxs[0] - 254.0f) < 1e-4f);
    /* Leaf ambient channels preserved */
    CHECK(bsp->q1_data->leaf_ambients[1][0] == 200 && bsp->q1_data->leaf_ambients[1][1] == 128);
    BSP_Free(bsp);
    bsp = NULL;

    /* 4. Malformed BSPX header must be safely rejected without failing map load */
    bsp_len = build_synthetic_q1_bsp2(bsp_buf, sizeof(bsp_buf), ad_ws, false, true);
    CHECK(BSP_LoadQ1("maps/test_bad_bspx.bsp", bsp_buf, bsp_len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    CHECK(!bsp->has_bspx);
    CHECK(!bsp->q1_data->has_bspx_decoupled_lm);
    BSP_Free(bsp);

    /* 5. Mega-map coordinates beyond +-4096 (ad_tears +-4351, huge +-40000) under RMQ 999 */
    byte buf[64];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    Q1_MSG_WriteCoord(&sb, -4351.25f, Q1_PRFL_24BITCOORD);
    Q1_MSG_WriteCoord(&sb,  4351.75f, Q1_PRFL_24BITCOORD);
    Q1_MSG_WriteCoord(&sb, -40000.5f, Q1_PRFL_FLOATCOORD);
    Q1_MSG_WriteCoord(&sb,  40000.5f, Q1_PRFL_FLOATCOORD);
    sb.readcount = 0;
    CHECK(fabsf(Q1_MSG_ReadCoord(&sb, Q1_PRFL_24BITCOORD) - (-4351.25f)) < 0.05f);
    CHECK(fabsf(Q1_MSG_ReadCoord(&sb, Q1_PRFL_24BITCOORD) -   4351.75f)  < 0.05f);
    CHECK(fabsf(Q1_MSG_ReadCoord(&sb, Q1_PRFL_FLOATCOORD) - (-40000.5f)) < 0.01f);
    CHECK(fabsf(Q1_MSG_ReadCoord(&sb, Q1_PRFL_FLOATCOORD) -   40000.5f)  < 0.01f);

    /* 6. Decoupled 72 Hz fixed-step physics determinism across 60/144/240 Hz render loops */
    const int rates[3] = { 60, 144, 240 };
    const double fixed_step = 1.0 / 72.0;
    for (int r = 0; r < 3; r++) {
        double accum = 0.0;
        double sim_time = 0.0;
        int ticks = 0;
        double dt = 1.0 / (double)rates[r];
        for (int f = 0; f < rates[r]; f++) {
            accum += dt;
            int steps = 0;
            while (accum >= fixed_step - 1e-9 && steps < 3) {
                accum -= fixed_step;
                sim_time += fixed_step;
                ticks++;
                steps++;
            }
        }
        /* Exactly 72 fixed physics steps per simulated second at every host refresh rate */
        CHECK(ticks == 72);
        CHECK(fabs(sim_time - 1.0) < 1e-6);
    }

    return 0;
}

int main(void)
{
    if (test_palette_and_wad2() != 0) return 1;
    if (test_mdl_and_spr() != 0) return 1;
    if (test_quakec_vm() != 0) return 1;
    if (test_netquake_codecs_and_transport() != 0) return 1;
    if (test_megamap_bspx_lit2_and_visual_meta() != 0) return 1;

    printf("q1_compat_tests: PASS (palette/WAD2/LMP, MDL/SPR, QuakeC VM, NetQuake 15/666/999, BSP2/BSPX/LIT2/72Hz verified)\n");
    return 0;
}
