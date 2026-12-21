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

#include "q1/h2_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_defs.h"
#include "q1/q1_model.h"
#include "q1/q1_net.h"
#include "q1/q1_progs.h"
#include "q1/q1_server.h"
#include "q1/q1_wad.h"
#include "q1/q1_world.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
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

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

/* =========================================================================
 * Minimal standalone test harness stubs (Hexen II mode enabled)
 * ========================================================================= */

static jmp_buf g_err_jmp;
static bool    g_expect_err;
static char    g_last_err[512];
static bool    g_is_hexen2 = true;
static char    g_fs_game_str[64] = "data1";
static cvar_t  g_fs_game_cvar = { .name = "game", .string = g_fs_game_str };
cvar_t        *fs_game = &g_fs_game_cvar;

#include "common/game_profile.h"

fntech2_profile_id_t Com_ActiveGameProfileId(void) { return g_is_hexen2 ? FNTECH2_PROFILE_HEXEN2 : FNTECH2_PROFILE_Q1; }
bool Com_GameIsHexen2(void) { return g_is_hexen2; }
bool Com_GameIsHexenWorld(void) { return false; }
bool Com_GameIsHexen2Family(void) { return g_is_hexen2; }
bool Com_GameIsQW(void) { return false; }
void QW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
void HW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
q1_builtin_t qw_pr_builtins[1] = { NULL };
const int qw_pr_numbuiltins = 1;
q1_builtin_t hw_pr_builtins[1] = { NULL };
const int hw_pr_numbuiltins = 1;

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
cvar_t            *q1_sv_ticrate;
cvar_t            *q1_max_edicts;
cvar_t            *q1_hostname;
cvar_t            *q1_pausable;
cvar_t            *q1_hipnotic;
cvar_t            *q1_rogue;

double             q1_host_frametime = 0.05;
q1_client_t       *q1_host_client = NULL;
q1_edict_t        *q1_sv_player = NULL;

cvar_t *developer = NULL;
char fs_gamedir[MAX_OSPATH] = "";

#define TEST_MAX_CVARS 32
static cvar_t g_test_cvars[TEST_MAX_CVARS];
static char   g_test_cvar_names[TEST_MAX_CVARS][64];
static char   g_test_cvar_vals[TEST_MAX_CVARS][128];
static char   g_test_cvar_defs[TEST_MAX_CVARS][128];
static int    g_num_test_cvars = 0;

cvar_t *Cvar_FindVar(const char *var_name)
{
    if (!var_name) return NULL;
    for (int i = 0; i < g_num_test_cvars; i++) {
        if (!Q_stricmp(g_test_cvar_names[i], var_name)) return &g_test_cvars[i];
    }
    return NULL;
}

cvar_t *Cvar_Get(const char *var_name, const char *value, int flags)
{
    cvar_t *v = Cvar_FindVar(var_name);
    if (v) return v;
    if (g_num_test_cvars >= TEST_MAX_CVARS) return NULL;
    int idx = g_num_test_cvars++;
    v = &g_test_cvars[idx];
    memset(v, 0, sizeof(*v));
    Q_strlcpy(g_test_cvar_names[idx], var_name ? var_name : "", sizeof(g_test_cvar_names[idx]));
    Q_strlcpy(g_test_cvar_vals[idx], value ? value : "", sizeof(g_test_cvar_vals[idx]));
    Q_strlcpy(g_test_cvar_defs[idx], value ? value : "", sizeof(g_test_cvar_defs[idx]));
    v->name = g_test_cvar_names[idx];
    v->string = g_test_cvar_vals[idx];
    v->default_string = g_test_cvar_defs[idx];
    v->value = (float)atof(v->string);
    v->integer = atoi(v->string);
    v->flags = flags;
    return v;
}

cvar_t *Cvar_Set(const char *var_name, const char *value)
{
    cvar_t *v = Cvar_FindVar(var_name);
    if (!v) return Cvar_Get(var_name, value, 0);
    int idx = (int)(v - g_test_cvars);
    Q_strlcpy(g_test_cvar_vals[idx], value ? value : "", sizeof(g_test_cvar_vals[idx]));
    v->value = (float)atof(v->string);
    v->integer = atoi(v->string);
    return v;
}

float Cvar_VariableValue(const char *var_name)
{
    cvar_t *v = Cvar_FindVar(var_name);
    return v ? v->value : 0.0f;
}

int Cvar_VariableInteger(const char *var_name)
{
    cvar_t *v = Cvar_FindVar(var_name);
    return v ? v->integer : 0;
}

const char *Cvar_VariableString(const char *var_name)
{
    cvar_t *v = Cvar_FindVar(var_name);
    return v ? v->string : "";
}

cmdbuf_t cmd_buffer;
static char g_last_local_cmd[256];
void Cbuf_AddText(cmdbuf_t *buf, const char *text)
{
    (void)buf;
    if (text) Q_strlcpy(g_last_local_cmd, text, sizeof(g_last_local_cmd));
}
bool Cmd_Exists(const char *cmd_name) { (void)cmd_name; return false; }
char *Cmd_AliasCommand(const char *name) { (void)name; return NULL; }

/* In-memory VFS for loading progs.dat / strings.txt / etc. */
#define TEST_MAX_VFILES 16
typedef struct {
    bool   used;
    char   path[256];
    byte  *data;
    size_t len;
} test_vfile_t;
static test_vfile_t g_vfiles[TEST_MAX_VFILES];
static uint64_t     g_vfs_gen = 1;

static void test_vfs_reset(void)
{
    for (int i = 0; i < TEST_MAX_VFILES; i++) {
        free(g_vfiles[i].data);
        memset(&g_vfiles[i], 0, sizeof(g_vfiles[i]));
    }
    g_vfs_gen++;
}

static void test_vfs_put(const char *path, const void *data, size_t len)
{
    g_vfs_gen++;
    for (int i = 0; i < TEST_MAX_VFILES; i++) {
        if (g_vfiles[i].used && !Q_stricmp(g_vfiles[i].path, path)) {
            free(g_vfiles[i].data);
            g_vfiles[i].data = (byte *)malloc(len + 1);
            memcpy(g_vfiles[i].data, data, len);
            g_vfiles[i].data[len] = 0;
            g_vfiles[i].len = len;
            return;
        }
    }
    for (int i = 0; i < TEST_MAX_VFILES; i++) {
        if (!g_vfiles[i].used) {
            g_vfiles[i].used = true;
            Q_strlcpy(g_vfiles[i].path, path, sizeof(g_vfiles[i].path));
            g_vfiles[i].data = (byte *)malloc(len + 1);
            memcpy(g_vfiles[i].data, data, len);
            g_vfiles[i].data[len] = 0;
            g_vfiles[i].len = len;
            return;
        }
    }
}

int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)flags; (void)tag;
    for (int i = 0; i < TEST_MAX_VFILES; i++) {
        if (g_vfiles[i].used && path && !Q_stricmp(g_vfiles[i].path, path)) {
            if (!buffer) return (int)g_vfiles[i].len;
            byte *copy = (byte *)malloc(g_vfiles[i].len + 1);
            memcpy(copy, g_vfiles[i].data, g_vfiles[i].len);
            copy[g_vfiles[i].len] = 0;
            *buffer = copy;
            return (int)g_vfiles[i].len;
        }
    }
    if (buffer) *buffer = NULL;
    return Q_ERR(ENOENT);
}

int64_t FS_OpenFile(const char *filename, qhandle_t *f, unsigned mode)
{
    (void)filename; (void)f; (void)mode;
    return Q_ERR(ENOENT);
}
int FS_CloseFile(qhandle_t f) { (void)f; return 0; }
int FS_Read(void *buffer, size_t len, qhandle_t f) { (void)buffer; (void)len; (void)f; return 0; }
int FS_Write(const void *buffer, size_t len, qhandle_t f) { (void)buffer; (void)len; (void)f; return 0; }
int FS_FPrintf(qhandle_t f, const char *format, ...) { (void)f; (void)format; return 0; }
int FS_ReadLine(qhandle_t f, char *buffer, size_t size) { (void)f; (void)buffer; (void)size; return 0; }
int FS_RemoveFile(const char *path) { (void)path; return 0; }
void **FS_ListFiles(const char *path, const char *filter, unsigned flags, int *count_p)
{
    (void)path; (void)filter; (void)flags;
    if (count_p) *count_p = 0;
    return NULL;
}
void FS_FreeList(void **list) { (void)list; }
uint64_t FS_GetGeneration(void) { return g_vfs_gen; }
bool FS_HasAnyFileWithExt(uint32_t ext_mask, unsigned flags) { (void)flags; return ext_mask != 0u; }
uint32_t FS_QueryStemExts(const char *stem, unsigned flags) { (void)stem; (void)flags; return UINT32_MAX; }
void FS_RefreshDirtyDirIndices(void) {}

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

const char *Q_ErrorString(int error) { (void)error; return "err"; }
void Com_SetLastError(const char *msg) { (void)msg; }
int strnatcasecmp(const char *s1, const char *s2) { return Q_stricmp(s1, s2); }
unsigned Com_BlockChecksum(const void *buffer, size_t len)
{
    const byte *p = (const byte *)buffer;
    unsigned h = 2166136261u;
    for (size_t i = 0; i < len; i++) { h ^= p[i]; h *= 16777619u; }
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
void Hunk_Free(memhunk_t *hunk) { if (hunk && hunk->base) { free(hunk->base); hunk->base = NULL; } }

void Com_LPrintf(print_type_t type, const char *fmt, ...) { (void)type; (void)fmt; }
q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_err, sizeof(g_last_err), fmt, ap);
    va_end(ap);
    if (g_expect_err) longjmp(g_err_jmp, 1);
    fprintf(stderr, "UNEXPECTED Com_Error: %s\n", g_last_err);
    exit(1);
}

unsigned Sys_Milliseconds(void) { return 1000u; }
sizebuf_t *Q1_SV_SignonWriteBuf(size_t needed_bytes) { (void)needed_bytes; return &q1_sv.reliable_datagram; }
const bsp_t *Q1_SV_GetEntityBspModel(const q1_edict_t *ent, int *out_submodel)
{
    if (out_submodel) *out_submodel = 0;
    if (ent == Q1_EDICT_NUM(0)) return q1_sv.worldmodel;
    return NULL;
}
int Q1_SV_ModelIndex(const char *name)
{
    if (!name || !name[0]) return 0;
    for (int i = 1; i < Q1_MAX_MODELS && q1_sv.model_precache[i][0]; i++) {
        if (!strcmp(q1_sv.model_precache[i], name)) return i;
    }
    return 0;
}
int Q1_SV_SoundIndex(const char *name)
{
    if (!name || !name[0]) return 0;
    for (int i = 1; i < Q1_MAX_SOUNDS && q1_sv.sound_precache[i][0]; i++) {
        if (!strcmp(q1_sv.sound_precache[i], name)) return i;
    }
    return 0;
}
void Q1_SV_StartSound(q1_edict_t *e, int ch, const char *s, int v, float a)
{
    (void)e; (void)ch; (void)s; (void)v; (void)a;
}
void Q1_SV_StartParticle(const vec3_t o, const vec3_t d, int c, int n)
{
    (void)o; (void)d; (void)c; (void)n;
}
void Q1_SV_BroadcastPrintf(const char *fmt, ...) { (void)fmt; }
void Q1_SV_ClientPrintf(const char *fmt, ...) { (void)fmt; }
void Q1_SV_ExecuteClientStringCmdDefault(const char *s) { (void)s; }
void Q1_SV_DropClient(bool crash) { (void)crash; }
int BSP_Load(const char *name, bsp_t **bsp_p) { (void)name; if (bsp_p) *bsp_p = NULL; return Q_ERR(ENOENT); }
const mleaf_t *BSP_PointLeaf(const mnode_t *node, const vec3_t p) { (void)node; (void)p; return NULL; }
byte *BSP_GetPvs(bsp_t *bsp, int cluster) { (void)bsp; (void)cluster; return NULL; }
void BSP_ClusterVis(const bsp_t *bsp, visrow_t *mask, int cluster, int vis)
{
    (void)bsp; (void)cluster; (void)vis;
    if (mask) memset(mask, 0xff, sizeof(*mask));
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
void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out) { if (out) memset(out, 0, sizeof(*out)); }
void Q1_NET_GetPlayerInfoCallback(int p, char *n, size_t nc, int *c, int *f, int *t,
                                  char *a, size_t ac, bool *found)
{
    (void)p; (void)n; (void)nc; (void)c; (void)f; (void)t; (void)a; (void)ac;
    if (found) *found = false;
}

/* =========================================================================
 * Helper: Build a valid synthetic Hexen II 8-hull BSP29 buffer in memory
 * ========================================================================= */

static size_t BuildHexen2BSP29(byte *buf, size_t cap, const char *ent_str)
{
    memset(buf, 0, cap);
    WL32(buf + 0, Q1_BSPVERSION);

    size_t cursor = 4 + Q1_HEADER_LUMPS * 8;
    /* Write lumps manually (ISO C11) */
    size_t ent_ofs = cursor;
    size_t ent_len = strlen(ent_str) + 1;
    memcpy(buf + ent_ofs, ent_str, ent_len);
    cursor = (ent_ofs + ent_len + 3u) & ~3u;

    /* 1 Plane: z = 0 (normal +Z, dist 0) */
    size_t planes_ofs = cursor;
    float pnorm[3] = { 0.0f, 0.0f, 1.0f };
    float pdist = 0.0f;
    memcpy(buf + planes_ofs + 0, pnorm, 12);
    memcpy(buf + planes_ofs + 12, &pdist, 4);
    WL32(buf + planes_ofs + 16, 2); /* axial Z */
    cursor += 20;

    /* 1 Texture (16x16 miptex) */
    size_t tex_ofs = cursor;
    WL32(buf + tex_ofs + 0, 1); /* nummiptex */
    WL32(buf + tex_ofs + 4, 8); /* offset to miptex 0 */
    byte *mt = buf + tex_ofs + 8;
    strcpy((char *)mt, "stone01");
    WL32(mt + 16, 16);
    WL32(mt + 20, 16);
    WL32(mt + 24, 40);
    WL32(mt + 28, 40 + 256);
    WL32(mt + 32, 40 + 256 + 64);
    WL32(mt + 36, 40 + 256 + 64 + 16);
    memset(mt + 40, 32, 256 + 64 + 16 + 4);
    cursor += 8 + 40 + 340;
    cursor = (cursor + 3u) & ~3u;

    /* 4 Vertices forming a floor quad at z = 0 */
    size_t verts_ofs = cursor;
    const float vcoords[4][3] = {
        { -256.0f, -256.0f, 0.0f },
        {  256.0f, -256.0f, 0.0f },
        {  256.0f,  256.0f, 0.0f },
        { -256.0f,  256.0f, 0.0f },
    };
    memcpy(buf + verts_ofs, vcoords, sizeof(vcoords));
    cursor += sizeof(vcoords);

    /* 1 Byte Vis */
    size_t vis_ofs = cursor;
    buf[vis_ofs] = 0xff;
    cursor += 4;

    /* 1 Node: plane 0, child0 = leaf 1 (~1 = -2), child1 = leaf 0 (~0 = -1) */
    size_t nodes_ofs = cursor;
    WL32(buf + nodes_ofs + 0, 0); /* planenum */
    WL16(buf + nodes_ofs + 4, (uint16_t)(int16_t)-2); /* front = leaf 1 (empty) */
    WL16(buf + nodes_ofs + 6, (uint16_t)(int16_t)-1); /* back = leaf 0 (solid) */
    WL16(buf + nodes_ofs + 8,  (uint16_t)(int16_t)-256);
    WL16(buf + nodes_ofs + 10, (uint16_t)(int16_t)-256);
    WL16(buf + nodes_ofs + 12, (uint16_t)(int16_t)-256);
    WL16(buf + nodes_ofs + 14, (uint16_t)(int16_t)256);
    WL16(buf + nodes_ofs + 16, (uint16_t)(int16_t)256);
    WL16(buf + nodes_ofs + 18, (uint16_t)(int16_t)256);
    WL16(buf + nodes_ofs + 20, 0);
    WL16(buf + nodes_ofs + 22, 1);
    cursor += 24;

    /* 1 Texinfo */
    size_t texinfo_ofs = cursor;
    float svec[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
    float tvec[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
    memcpy(buf + texinfo_ofs + 0, svec, 16);
    memcpy(buf + texinfo_ofs + 16, tvec, 16);
    WL32(buf + texinfo_ofs + 32, 0);
    WL32(buf + texinfo_ofs + 36, 0);
    cursor += 40;

    /* 1 Face */
    size_t faces_ofs = cursor;
    WL16(buf + faces_ofs + 0, 0); /* planenum */
    WL16(buf + faces_ofs + 2, 0); /* side */
    WL32(buf + faces_ofs + 4, 0); /* firstedge */
    WL16(buf + faces_ofs + 8, 4); /* numedges */
    WL16(buf + faces_ofs + 10, 0); /* texinfo */
    buf[faces_ofs + 12] = 0;
    buf[faces_ofs + 13] = 255;
    buf[faces_ofs + 14] = 255;
    buf[faces_ofs + 15] = 255;
    WL32(buf + faces_ofs + 16, (uint32_t)-1); /* lightofs */
    cursor += 20;

    /* 1 Clipnode: plane 0, front = EMPTY (-1), back = SOLID (-2) */
    size_t clipnodes_ofs = cursor;
    WL32(buf + clipnodes_ofs + 0, 0);
    WL16(buf + clipnodes_ofs + 4, (uint16_t)(int16_t)Q1_CONTENTS_EMPTY);
    WL16(buf + clipnodes_ofs + 6, (uint16_t)(int16_t)Q1_CONTENTS_SOLID);
    cursor += 8;

    /* 2 Leafs: leaf 0 = SOLID, leaf 1 = EMPTY with 1 marksurface */
    size_t leafs_ofs = cursor;
    WL32(buf + leafs_ofs + 0, (uint32_t)Q1_CONTENTS_SOLID);
    WL32(buf + leafs_ofs + 4, (uint32_t)-1);
    WL32(buf + leafs_ofs + 28 + 0, (uint32_t)Q1_CONTENTS_EMPTY);
    WL32(buf + leafs_ofs + 28 + 4, 0); /* visofs */
    WL16(buf + leafs_ofs + 28 + 8,  (uint16_t)(int16_t)-256);
    WL16(buf + leafs_ofs + 28 + 10, (uint16_t)(int16_t)-256);
    WL16(buf + leafs_ofs + 28 + 12, (uint16_t)(int16_t)0);
    WL16(buf + leafs_ofs + 28 + 14, (uint16_t)(int16_t)256);
    WL16(buf + leafs_ofs + 28 + 16, (uint16_t)(int16_t)256);
    WL16(buf + leafs_ofs + 28 + 18, (uint16_t)(int16_t)256);
    WL16(buf + leafs_ofs + 28 + 20, 0); /* firstmarksurface */
    WL16(buf + leafs_ofs + 28 + 22, 1); /* nummarksurfaces */
    cursor += 56;

    /* 1 Marksurface */
    size_t marksurf_ofs = cursor;
    WL16(buf + marksurf_ofs, 0);
    cursor += 4;

    /* 5 Edges (edge 0 unused, edges 1..4) */
    size_t edges_ofs = cursor;
    WL16(buf + edges_ofs + 4, 0);  WL16(buf + edges_ofs + 6, 1);
    WL16(buf + edges_ofs + 8, 1);  WL16(buf + edges_ofs + 10, 2);
    WL16(buf + edges_ofs + 12, 2); WL16(buf + edges_ofs + 14, 3);
    WL16(buf + edges_ofs + 16, 3); WL16(buf + edges_ofs + 18, 0);
    cursor += 20;

    /* 4 Surfedges */
    size_t surfedges_ofs = cursor;
    WL32(buf + surfedges_ofs + 0, 1);
    WL32(buf + surfedges_ofs + 4, 2);
    WL32(buf + surfedges_ofs + 8, 3);
    WL32(buf + surfedges_ofs + 12, 4);
    cursor += 16;

    /* 1 Hexen II 80-byte dmodel_t (8 headnodes!) */
    size_t models_ofs = cursor;
    float mmins[3] = { -256.0f, -256.0f, -256.0f };
    float mmaxs[3] = {  256.0f,  256.0f,  256.0f };
    memcpy(buf + models_ofs + 0,  mmins, 12);
    memcpy(buf + models_ofs + 12, mmaxs, 12);
    /* origin = 0,0,0 at +24..35 */
    /* headnode[8] at +36..67: all point to node/clipnode 0 */
    for (int h = 0; h < 8; h++) {
        WL32(buf + models_ofs + 36 + (size_t)h * 4u, 0);
    }
    WL32(buf + models_ofs + 68, 1); /* visleafs */
    WL32(buf + models_ofs + 72, 0); /* firstface */
    WL32(buf + models_ofs + 76, 1); /* numfaces */
    cursor += 80;

    /* Write lump directory table */
    const uint32_t lumps[Q1_HEADER_LUMPS][2] = {
        [Q1_LUMP_ENTITIES]     = { (uint32_t)ent_ofs,       (uint32_t)ent_len },
        [Q1_LUMP_PLANES]       = { (uint32_t)planes_ofs,    20u },
        [Q1_LUMP_TEXTURES]     = { (uint32_t)tex_ofs,       8u + 40u + 340u },
        [Q1_LUMP_VERTEXES]     = { (uint32_t)verts_ofs,     48u },
        [Q1_LUMP_VISIBILITY]   = { (uint32_t)vis_ofs,       1u },
        [Q1_LUMP_NODES]        = { (uint32_t)nodes_ofs,     24u },
        [Q1_LUMP_TEXINFO]      = { (uint32_t)texinfo_ofs,   40u },
        [Q1_LUMP_FACES]        = { (uint32_t)faces_ofs,     20u },
        [Q1_LUMP_LIGHTING]     = { 0u,                      0u },
        [Q1_LUMP_CLIPNODES]    = { (uint32_t)clipnodes_ofs, 8u },
        [Q1_LUMP_LEAFS]        = { (uint32_t)leafs_ofs,     56u },
        [Q1_LUMP_MARKSURFACES] = { (uint32_t)marksurf_ofs,  2u },
        [Q1_LUMP_EDGES]        = { (uint32_t)edges_ofs,     20u },
        [Q1_LUMP_SURFEDGES]    = { (uint32_t)surfedges_ofs, 16u },
        [Q1_LUMP_MODELS]       = { (uint32_t)models_ofs,    80u },
    };
    for (int i = 0; i < Q1_HEADER_LUMPS; i++) {
        WL32(buf + 4 + (size_t)i * 8u,     lumps[i][0]);
        WL32(buf + 4 + (size_t)i * 8u + 4, lumps[i][1]);
    }
    return cursor;
}

/* =========================================================================
 * Test 1: Hexen II 8-hull BSP29 + worldspawn MIDI/CD + base vs portals hull 4
 * ========================================================================= */

static int test_hexen2_bsp29(void)
{
    byte buf[4096];
    const char *ents = "{\n\"classname\" \"worldspawn\"\n\"message\" \"Blackmarsh\"\n\"MIDI\" \"casa1\"\n\"CD\" \"3\"\n}\n";
    size_t len = BuildHexen2BSP29(buf, sizeof(buf), ents);

    /* Base Hexen II hull 4 = [-40,-40,-42]..[40,40,42] */
    Q_strlcpy(g_fs_game_str, "data1", sizeof(g_fs_game_str));
    bsp_t *bsp = NULL;
    CHECK(BSP_LoadQ1("maps/demo1.bsp", buf, len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL);
    CHECK(bsp->q1_data->is_hexen2 == true);
    CHECK(strcmp(bsp->q1_data->worldspawn.midi, "casa1") == 0);
    CHECK(bsp->q1_data->worldspawn.cd_track == 3);
    CHECK_NEAR(bsp->q1_data->submodels[0].hulls[1].clip_mins[2], -24.0f, 0.01f);
    CHECK_NEAR(bsp->q1_data->submodels[0].hulls[4].clip_mins[0], -40.0f, 0.01f);
    CHECK_NEAR(bsp->q1_data->submodels[0].hulls[4].clip_maxs[2],  42.0f, 0.01f);
    CHECK_NEAR(bsp->q1_data->submodels[0].hulls[5].clip_mins[0], -48.0f, 0.01f);
    BSP_Free(bsp);

    /* Portal of Praevus (portals) hull 4 = [-8,-8,-8]..[8,8,8] */
    Q_strlcpy(g_fs_game_str, "portals", sizeof(g_fs_game_str));
    bsp = NULL;
    CHECK(BSP_LoadQ1("maps/keep1.bsp", buf, len, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp->q1_data->is_hexen2 == true);
    CHECK_NEAR(bsp->q1_data->submodels[0].hulls[4].clip_mins[0], -8.0f, 0.01f);
    CHECK_NEAR(bsp->q1_data->submodels[0].hulls[4].clip_maxs[2],  8.0f, 0.01f);
    BSP_Free(bsp);
    Q_strlcpy(g_fs_game_str, "data1", sizeof(g_fs_game_str));

    /* Malformed/truncated BSP must fail cleanly */
    bsp = NULL;
    CHECK(BSP_LoadQ1("maps/bad.bsp", buf, 32, &bsp) != Q_ERR_SUCCESS);
    CHECK(bsp == NULL);
    return 0;
}

/* =========================================================================
 * Test 2: Hexen II RAPO v50 MDL + T7G1/T4A4/HOLEY transparency + IDSP v2
 * ========================================================================= */

static int test_hexen2_rapo_and_skins(void)
{
    /* Build minimal RAPO v50 MDL with 1 skin (4x4), 3 verts, 4 stverts, 1 triangle, 1 frame */
    byte buf[1024];
    memset(buf, 0, sizeof(buf));
    WL32(buf + 0, H2_MDL_IDENT);
    WL32(buf + 4, H2_MDL_VERSION);
    float scale[3] = { 1.0f, 1.0f, 1.0f };
    float trans[3] = { 0.0f, 0.0f, 0.0f };
    float rad = 16.0f;
    memcpy(buf + 8,  scale, 12);
    memcpy(buf + 20, trans, 12);
    memcpy(buf + 32, &rad, 4);
    /* eyepos = 0,0,0 at +36..47 */
    WL32(buf + 48, 1);  /* numskins */
    WL32(buf + 52, 4);  /* skinwidth */
    WL32(buf + 56, 4);  /* skinheight */
    WL32(buf + 60, 3);  /* numverts */
    WL32(buf + 64, 1);  /* numtris */
    WL32(buf + 68, 1);  /* numframes */
    WL32(buf + 72, 0);  /* synctype */
    WL32(buf + 76, H2_MF_HOLEY | H2_MF_FACE_VIEW); /* flags */
    float size = 1.0f;
    memcpy(buf + 80, &size, 4);
    WL32(buf + 84, 4);  /* num_st (unique to RAPO v50!) */

    size_t p = 88;
    /* Skin 0: single skin (type=0) + 16 pixels (pixel 0 = 0 transparent hole, others = 12) */
    WL32(buf + p, 0); p += 4;
    memset(buf + p, 12, 16);
    buf[p] = 0; /* holey index 0 */
    p += 16;

    /* 4 stverts (12 bytes each) */
    for (int i = 0; i < 4; i++) {
        WL32(buf + p + 0, 0);
        WL32(buf + p + 4, (uint32_t)(i & 1) * 3u);
        WL32(buf + p + 8, (uint32_t)(i >> 1) * 3u);
        p += 12;
    }

    /* 1 Hexen II dnewtriangle_t: facesfront (4) + vertindex[3] (6) + stindex[3] (6) = 16 bytes */
    WL32(buf + p + 0, 1);
    WL16(buf + p + 4, 0); WL16(buf + p + 6, 1); WL16(buf + p + 8, 2);
    WL16(buf + p + 10, 0); WL16(buf + p + 12, 1); WL16(buf + p + 14, 3);
    p += 16;

    /* 1 single frame (type=0, bboxmin[4], bboxmax[4], name[16], 3 triverts[4]) */
    WL32(buf + p, 0); p += 4;
    buf[p + 0] = 0; buf[p + 1] = 0; buf[p + 2] = 0; buf[p + 3] = 0; p += 4;
    buf[p + 0] = 10; buf[p + 1] = 10; buf[p + 2] = 10; buf[p + 3] = 0; p += 4;
    strcpy((char *)(buf + p), "idle1"); p += 16;
    buf[p + 0] = 0;  buf[p + 1] = 0;  buf[p + 2] = 0; buf[p + 3] = 0; p += 4;
    buf[p + 0] = 10; buf[p + 1] = 0;  buf[p + 2] = 0; buf[p + 3] = 0; p += 4;
    buf[p + 0] = 0;  buf[p + 1] = 10; buf[p + 2] = 0; buf[p + 3] = 0; p += 4;

    q1_baked_alias_t mdl;
    memset(&mdl, 0, sizeof(mdl));
    CHECK(Q1_LoadBakedMDL("models/test_rapo.mdl", buf, p, &mdl) == Q_ERR_SUCCESS);
    CHECK(mdl.num_frames == 1);
    CHECK(mdl.num_meshes == 1);
    CHECK(mdl.meshes[0].num_tris == 1);
    CHECK(mdl.meshes[0].num_skins == 1);
    CHECK(mdl.mdl_flags == (int)(H2_MF_HOLEY | H2_MF_FACE_VIEW));
    CHECK(mdl.meshes[0].skins[0].transparent == true);
    CHECK(mdl.meshes[0].skins[0].rgba[3] == 0);   /* pixel 0 was holey index 0 -> alpha 0 */
    CHECK(mdl.meshes[0].skins[0].rgba[7] == 255); /* pixel 1 was opaque */
    Q1_FreeBakedAlias(&mdl);

    /* T4A4 (H2_MF_SPECIAL_TRANS) and T7G1 (H2_MF_TRANSPARENT) skins with raw bytes >= 224
     * must preserve diffuse RGB and skip Q1 fullbright glowmap extraction. */
    WL32(buf + 76, H2_MF_SPECIAL_TRANS);
    memset(buf + 92, 0xE5, 16); /* hi=14 (kColorIndex[14]=0xDF), lo=5 (alpha=127) */
    memset(&mdl, 0, sizeof(mdl));
    CHECK(Q1_LoadBakedMDL("models/test_t4a4.mdl", buf, p, &mdl) == Q_ERR_SUCCESS);
    CHECK(mdl.meshes[0].skins[0].glow_rgba == NULL);
    CHECK(mdl.meshes[0].skins[0].rgba[3] == 127);
    CHECK((mdl.meshes[0].skins[0].rgba[0] | mdl.meshes[0].skins[0].rgba[1] |
           mdl.meshes[0].skins[0].rgba[2]) != 0);
    Q1_FreeBakedAlias(&mdl);

    WL32(buf + 76, H2_MF_TRANSPARENT);
    memset(buf + 92, 0xF2, 16);
    buf[92] = 0xE5; /* odd >= 224 -> 50% alpha, must keep RGB & no glowmap */
    memset(&mdl, 0, sizeof(mdl));
    CHECK(Q1_LoadBakedMDL("models/test_t7g1.mdl", buf, p, &mdl) == Q_ERR_SUCCESS);
    CHECK(mdl.meshes[0].skins[0].glow_rgba == NULL);
    CHECK(mdl.meshes[0].skins[0].rgba[3] == 128);
    CHECK((mdl.meshes[0].skins[0].rgba[0] | mdl.meshes[0].skins[0].rgba[1] |
           mdl.meshes[0].skins[0].rgba[2]) != 0);
    CHECK(mdl.meshes[0].skins[0].rgba[7] == 255);
    Q1_FreeBakedAlias(&mdl);

    /* Test T7G1 and T4A4 transparency helpers directly */
    byte pix[4] = { 0, 10, 255, 160 };
    byte rgba[16];
    bool has_alpha = false;
    CHECK(H2_UnpackSkinRGBA(pix, 4, 1, H2_MF_TRANSPARENT, rgba, &has_alpha));
    CHECK(has_alpha == true);
    CHECK(rgba[0 * 4 + 3] == 0);   /* index 0 transparent in T7G1 */
    CHECK(rgba[1 * 4 + 3] == 255); /* even non-zero opaque in T7G1 */

    has_alpha = false;
    CHECK(H2_UnpackSkinRGBA(pix, 4, 1, H2_MF_SPECIAL_TRANS, rgba, &has_alpha));
    CHECK(has_alpha == true);
    CHECK(rgba[0 * 4 + 3] == 25);  /* lo nibble 0 -> 25 */
    CHECK(rgba[1 * 4 + 3] == 191); /* lo nibble 10 -> 191 */
    CHECK(rgba[2 * 4 + 3] == 247); /* lo nibble 15 -> 247 */

    /* Truncated RAPO must fail cleanly */
    memset(&mdl, 0, sizeof(mdl));
    CHECK(Q1_LoadBakedMDL("models/bad_rapo.mdl", buf, 64, &mdl) != Q_ERR_SUCCESS);
    return 0;
}

/* =========================================================================
 * Test 3: strings.txt, puzzles.txt, infolist.txt, maplist.txt, Armor Class
 * ========================================================================= */

static int test_hexen2_text_tables_and_armor(void)
{
    const char *strings_data = "The Door is Locked\nYou need the Sun Key\nPraise Eidolon\n";
    CHECK(H2_Strings_LoadFromMemory(strings_data, strlen(strings_data)));
    CHECK(H2_Strings_Count() == 3);
    CHECK(strcmp(H2_Strings_Get(0), "The Door is Locked") == 0);
    CHECK(strcmp(H2_Strings_Get(1), "You need the Sun Key") == 0);
    CHECK(strcmp(H2_Strings_Get(99), "") == 0);

    const char *puzzles_data = "cscepter Crystal Scepter\neye Eye of Horus\n";
    CHECK(H2_Puzzles_LoadFromMemory(puzzles_data, strlen(puzzles_data)));
    CHECK(strcmp(H2_Puzzles_GetDisplayName("cscepter"), "Crystal Scepter") == 0);
    CHECK(strcmp(H2_Puzzles_GetDisplayName("eye"), "Eye of Horus") == 0);
    CHECK(strcmp(H2_Puzzles_GetDisplayName("unknown"), "unknown") == 0);

    const char *info_data = "Find the Mill Key\nDestroy the Star of Chaos\n";
    CHECK(H2_InfoList_LoadFromMemory(info_data, strlen(info_data)));
    CHECK(H2_InfoList_Count() == 2);
    CHECK(strcmp(H2_InfoList_Get(1), "Destroy the Star of Chaos") == 0);

    const char *maplist_data = "3\nkeep1\nkeep2\ntibet1\n";
    CHECK(H2_MapList_LoadFromMemory(maplist_data, strlen(maplist_data)));
    /* Without progs2.dat in VFS, falls back safely to progs.dat */
    CHECK(strcmp(H2_MapList_ProgsForMap("keep1"), "progs.dat") == 0);
    /* With progs2.dat present in VFS, routes keep1/tibet1 to progs2.dat */
    test_vfs_put("progs2.dat", "H2", 2);
    CHECK(strcmp(H2_MapList_ProgsForMap("keep1"), "progs2.dat") == 0);
    CHECK(strcmp(H2_MapList_ProgsForMap("tibet1"), "progs2.dat") == 0);
    CHECK(strcmp(H2_MapList_ProgsForMap("demo1"), "progs.dat") == 0);
    test_vfs_reset();

    CHECK(strcmp(H2_ClassName(H2_CLASS_PALADIN), "Paladin") == 0);
    CHECK(strcmp(H2_ClassName(H2_CLASS_DEMONESS), "Demoness") == 0);
    CHECK(strcmp(H2_DifficultyName(H2_CLASS_NECROMANCER, 3), "Lich King") == 0);
    CHECK(strcmp(H2_DifficultyName(H2_CLASS_PALADIN, 3), "Lord") == 0);

    /* Paladin favors helmet+amulet (8/6) vs Necromancer (2/4) */
    int helm_only[4] = { 100, 0, 0, 0 };
    int pal_ac = H2_CalcArmorValue(H2_CLASS_PALADIN, helm_only);
    int nec_ac = H2_CalcArmorValue(H2_CLASS_NECROMANCER, helm_only);
    CHECK(pal_ac > nec_ac && pal_ac == 28 && nec_ac == 22);

    H2_Strings_Shutdown();
    return 0;
}

/* =========================================================================
 * Test 4: HexenC VM (CRC 38488, field remapping, CALL1H, FETCH_GBL, CSTATE, builtins)
 * ========================================================================= */

static size_t BuildHexenCProgs(byte *buf, size_t cap)
{
    memset(buf, 0, cap);

    /* Strings table */
    char strings[512];
    memset(strings, 0, sizeof(strings));
    int str_cursor = 1;
    /* Helper macro to intern string */
#define ADD_STR(var, lit) \
    int var = str_cursor; \
    strcpy(strings + str_cursor, (lit)); \
    str_cursor += (int)strlen(lit) + 1

    ADD_STR(s_self, "self");
    ADD_STR(s_time, "time");
    ADD_STR(s_cycle_wrapped, "cycle_wrapped");
    ADD_STR(s_frame, "frame");
    ADD_STR(s_nextthink, "nextthink");
    ADD_STR(s_think, "think");
    ADD_STR(s_health, "health");
    ADD_STR(s_drawflags, "drawflags");
    ADD_STR(s_playerclass, "playerclass");
    ADD_STR(s_hull, "hull");
    ADD_STR(s_movechain, "movechain");
    ADD_STR(s_chainmoved, "chainmoved");
    ADD_STR(s_scale, "scale");
    ADD_STR(s_abslight, "abslight");
    ADD_STR(s_arr, "g_arr");
    ADD_STR(s_fn_helper, "helper_fn");
    ADD_STR(s_fn_test, "h2_test_main");
    ADD_STR(s_fn_vhlen, "vhlen");
    ADD_STR(s_fn_adv, "AdvanceFrame");
    ADD_STR(s_fn_getstr, "getstring");
    ADD_STR(s_fn_plaque, "updateinfoplaque");
    ADD_STR(s_fn_lsv, "lightstylevalue");
    ADD_STR(s_fn_lss, "lightstylestatic");
    ADD_STR(s_file, "test_h2.hc");
#undef ADD_STR

    /* Field defs: deliberately put drawflags BEFORE health/frame to verify H2_PR_RemapFields! */
    q1_ddef_t fielddefs[] = {
        { Q1_EV_FLOAT,  0, s_drawflags },
        { Q1_EV_FLOAT,  1, s_playerclass },
        { Q1_EV_FLOAT,  2, s_hull },
        { Q1_EV_FLOAT,  3, s_frame },
        { Q1_EV_FLOAT,  4, s_nextthink },
        { Q1_EV_FUNCTION, 5, s_think },
        { Q1_EV_FLOAT,  6, s_health },
        { Q1_EV_ENTITY, 7, s_movechain },
        { Q1_EV_FUNCTION, 8, s_chainmoved },
        { Q1_EV_FLOAT,  9, s_scale },
        { Q1_EV_FLOAT, 10, s_abslight },
    };
    const int num_fields = (int)q_countof(fielddefs);

    /* Globals layout (word offsets):
     * 0..27: standard OFS_NULL/OFS_RETURN/OFS_PARM0..7
     * 28: self
     * 29: time
     * 30: cycle_wrapped
     * 32..35: g_arr[0..3] = { 10, 20, 30, 40 }
     * 40: const 2.0f (index)
     * 41: const 7.0f (arg0 for CALL1H)
     * 42: const 5.0f (start frame)
     * 43: const 6.0f (end frame)
     * 44: const 3.0f, 4.0f, 99.0f (vector for vhlen -> horizontal len = 5.0!)
     * 47: const 0.0f (string idx 0)
     * 48: const 5.0f (plaque bit 5)
     * 49: const 1.0f (lightstyle 1)
     * 50: const 12.0f (lightstyle value 'm' = 12)
     * 51: out_call1h
     * 52: out_fetch
     * 53: out_vhlen
     * 54: out_str
     * 55: out_lsv
     * 56: out_rand
     * 57: fn_helper
     * 58: fn_vhlen
     * 59: fn_adv
     * 60: fn_getstr
     * 61: fn_plaque
     * 62: fn_lsv
     * 63: fn_lss
     * 64: local temp
     */
    const int num_globals = 72;
    float globals[72];
    memset(globals, 0, sizeof(globals));
    globals[29] = 10.0f; /* time = 10.0 */
    ((int32_t *)globals)[31] = 3;  /* HexenC array upper bound at (a - 1) for g_arr[0..3] */
    globals[32] = 10.0f; globals[33] = 20.0f; globals[34] = 30.0f; globals[35] = 40.0f;
    globals[40] = 2.0f;
    globals[41] = 7.0f;
    globals[42] = 5.0f;
    globals[43] = 6.0f;
    globals[44] = 3.0f; globals[45] = 4.0f; globals[46] = 99.0f;
    globals[47] = 1.0f; /* 1-based getstring(1) -> H2_Strings_Get(0) */
    globals[48] = 5.0f;
    globals[49] = 1.0f;
    globals[50] = 12.0f;
    ((int32_t *)globals)[57] = 1; /* fn_helper */
    ((int32_t *)globals)[58] = 3; /* builtin vhlen */
    ((int32_t *)globals)[59] = 4; /* builtin AdvanceFrame */
    ((int32_t *)globals)[60] = 5; /* builtin getstring */
    ((int32_t *)globals)[61] = 6; /* builtin updateinfoplaque */
    ((int32_t *)globals)[62] = 7; /* builtin lightstylevalue */
    ((int32_t *)globals)[63] = 8; /* builtin lightstylestatic */

    q1_ddef_t globaldefs[] = {
        { Q1_EV_ENTITY, 28, s_self },
        { Q1_EV_FLOAT,  29, s_time },
        { Q1_EV_FLOAT,  30, s_cycle_wrapped },
        { Q1_EV_FLOAT,  32, s_arr },
    };

    /* Statements:
     * 0: OP_DONE
     * 1..2: helper_fn(float x): return x + x (reads PARM0=4 -> adds to itself -> returns)
     * 3..18: h2_test_main():
     *   3: OP_CALL1 (fn_helper=57, arg0=41(7.0), 0)  -> normalized to H2_OP_CALL1H! returns 14.0
     *   4: OP_STORE_F (OFS_RETURN=1, out_call1h=51, 0)
     *   5: H2_OP_FETCH_GBL_F (g_arr=32, idx=40(2.0), out_fetch=52) -> 30.0
     *   6: H2_OP_CWSTATE (start=42(5.0), think=57(helper_fn), end=43(6.0)) -> sets frame=5, nextthink=10.05!
     *   7: OP_CALL1 (fn_vhlen=58, arg0=44(3,4,99), 0) -> returns 5.0
     *   8: OP_STORE_F (1, out_vhlen=53, 0)
     *   9: OP_CALL1 (fn_getstr=60, arg0=47(0), 0) -> returns H2_Strings_Get(0)
     *  10: OP_STORE_S (1, out_str=54, 0)
     *  11: OP_CALL1 (fn_plaque=61, arg0=48(5), 0) -> sets h2_info_plaque bit 5
     *  12: OP_CALL2 (fn_lss=63, arg0=49(1), arg1=50(12)) -> lightstylestatic(1, 12)
     *  13: OP_CALL1 (fn_lsv=62, arg0=49(1), 0) -> lightstylevalue(1) == 12
     *  14: OP_STORE_F (1, out_lsv=55, 0)
     *  15: H2_OP_RAND0 (0, 0, 0) -> writes [0..1] to OFS_RETURN (c==0 quirk!)
     *  16: OP_STORE_F (1, out_rand=56, 0)
     *  17: OP_DONE
     */
    q1_dstatement_t stmts[] = {
        { Q1_OP_DONE, 0, 0, 0 },
        /* helper_fn: */
        { Q1_OP_ADD_F, Q1_OFS_PARM0, Q1_OFS_PARM0, Q1_OFS_RETURN },
        { Q1_OP_RETURN, Q1_OFS_RETURN, 0, 0 },
        /* h2_test_main: */
        { Q1_OP_CALL1, 57, 41, 0 },
        { Q1_OP_STORE_F, Q1_OFS_RETURN, 51, 0 },
        { H2_OP_FETCH_GBL_F, 32, 40, 52 },
        { H2_OP_CSTATE, 42, 43, 0 },
        { Q1_OP_CALL1, 58, 44, 0 },
        { Q1_OP_STORE_F, Q1_OFS_RETURN, 53, 0 },
        { Q1_OP_CALL1, 60, 47, 0 },
        { Q1_OP_STORE_S, Q1_OFS_RETURN, 54, 0 },
        { Q1_OP_CALL2, 61, 48, 49 },
        { Q1_OP_CALL2, 63, 49, 50 },
        { Q1_OP_CALL1, 62, 49, 0 },
        { Q1_OP_STORE_F, Q1_OFS_RETURN, 55, 0 },
        { Q1_OP_RAND0, 0, 0, 0 },
        { Q1_OP_STORE_F, Q1_OFS_RETURN, 56, 0 },
        { Q1_OP_DONE, 0, 0, 0 },
    };

    q1_dfunction_t funcs[] = {
        { 0, 0, 0, 0, 0, s_file, 0, { 0 } },
        { 1, 64, 1, 0, s_fn_helper, s_file, 1, { 1 } },
        { 3, 64, 0, 0, s_fn_test,   s_file, 0, { 0 } },
        { -50, 0, 0, 0, s_fn_vhlen,  s_file, 1, { 3 } },
        { -63, 0, 0, 0, s_fn_adv,    s_file, 2, { 1, 1 } },
        { -92, 0, 0, 0, s_fn_getstr, s_file, 1, { 1 } },
        { -100, 0, 0, 0, s_fn_plaque, s_file, 1, { 1 } },
        { -71, 0, 0, 0, s_fn_lsv,    s_file, 1, { 1 } },
        { -5,  0, 0, 0, s_fn_lss,    s_file, 2, { 1, 1 } },
    };

    q1_dprograms_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = Q1_PROG_VERSION;
    hdr.crc     = H2_PROGHEADER_CRC_111;

    size_t cursor = sizeof(hdr);
    hdr.ofs_statements = (int32_t)cursor;
    hdr.numstatements  = (int32_t)q_countof(stmts);
    memcpy(buf + cursor, stmts, sizeof(stmts));
    cursor += sizeof(stmts);

    hdr.ofs_globaldefs = (int32_t)cursor;
    hdr.numglobaldefs  = (int32_t)q_countof(globaldefs);
    memcpy(buf + cursor, globaldefs, sizeof(globaldefs));
    cursor += sizeof(globaldefs);

    hdr.ofs_fielddefs = (int32_t)cursor;
    hdr.numfielddefs  = num_fields;
    memcpy(buf + cursor, fielddefs, sizeof(fielddefs));
    cursor += sizeof(fielddefs);

    hdr.ofs_functions = (int32_t)cursor;
    hdr.numfunctions  = (int32_t)q_countof(funcs);
    memcpy(buf + cursor, funcs, sizeof(funcs));
    cursor += sizeof(funcs);

    hdr.ofs_strings = (int32_t)cursor;
    hdr.numstrings  = str_cursor;
    memcpy(buf + cursor, strings, (size_t)str_cursor);
    cursor += (size_t)str_cursor;
    cursor = (cursor + 3u) & ~3u;

    hdr.ofs_globals = (int32_t)cursor;
    hdr.numglobals  = num_globals;
    memcpy(buf + cursor, globals, sizeof(globals));
    cursor += sizeof(globals);

    hdr.entityfields = 16;
    memcpy(buf, &hdr, sizeof(hdr));
    return cursor;
}

static int test_hexenc_vm_and_builtins(void)
{
    test_vfs_reset();
    const char *strings_data = "Hello Hexen II\nSecond String\n";
    CHECK(H2_Strings_LoadFromMemory(strings_data, strlen(strings_data)));

    byte progs_buf[4096];
    size_t progs_len = BuildHexenCProgs(progs_buf, sizeof(progs_buf));
    test_vfs_put("progs.dat", progs_buf, progs_len);

    CHECK(Q1_PR_LoadProgs("progs.dat"));
    CHECK(q1_pr.is_hexen2 == true);
    /* Verify canonical field remapping placed frame/nextthink/health into q1_entvars_t offsets */
    CHECK(q1_pr.h2_f.drawflags >= (int)(sizeof(q1_entvars_t) / 4));
    CHECK(q1_pr.h2_f.hull >= (int)(sizeof(q1_entvars_t) / 4));

    /* Allocate edicts */
    memset(&q1_sv, 0, sizeof(q1_sv));
    SZ_InitWrite(&q1_sv.datagram, q1_sv.datagram_buf, sizeof(q1_sv.datagram_buf));
    SZ_InitWrite(&q1_sv.reliable_datagram, q1_sv.reliable_datagram_buf, sizeof(q1_sv.reliable_datagram_buf));
    q1_sv.max_edicts = 16;
    q1_sv.num_edicts = 4;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);

    q1_edict_t *self = Q1_EDICT_NUM(1);
    self->v.frame = 6.0f; /* at end of [5..6] so CWSTATE wraps to 5 and sets cycle_wrapped=1! */
    ((int32_t *)q1_pr.globals)[28] = Q1_EDICT_TO_PROG(self);
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(self);
    q1_pr.global_struct->time = 10.0f;

    Q1_PR_ExecuteProgram(2); /* h2_test_main */

    CHECK_NEAR(q1_pr.globals[51], 14.0f, 0.001f); /* CALL1H(7) -> 14 */
    CHECK_NEAR(q1_pr.globals[52], 30.0f, 0.001f); /* FETCH_GBL_F g_arr[2] -> 30 */
    CHECK_NEAR(self->v.frame, 5.0f, 0.001f);      /* CWSTATE wrapped 6 -> 5 */
    CHECK_NEAR(self->v.nextthink, 10.05f, 0.001f);/* 20 Hz (0.05s) Hexen II think */
    CHECK_NEAR(q1_pr.globals[30], 1.0f, 0.001f);  /* cycle_wrapped == 1 */
    CHECK_NEAR(q1_pr.globals[53], 5.0f, 0.001f);  /* vhlen((3,4,99)) == 5 */
    const char *got_str = Q1_PR_GetString(((int32_t *)q1_pr.globals)[54]);
    CHECK(got_str && strcmp(got_str, "Hello Hexen II") == 0);
    CHECK((q1_pr.h2_info_plaque[0] & (1u << 5)) != 0u);
    CHECK_NEAR(q1_pr.globals[55], 12.0f, 0.001f); /* lightstylevalue(1) == 12 */
    CHECK(q1_pr.globals[56] >= 0.0f && q1_pr.globals[56] <= 1.0f); /* RAND0 -> OFS_RETURN */

    /* Raven HexenC cos (#61) & sin (#62) take degrees (NOT radians) */
    CHECK(q1_pr.active_builtins && q1_pr.active_numbuiltins > 62);
    Q1_G_FLOAT(Q1_OFS_PARM0) = 0.0f;
    q1_pr.active_builtins[61]();
    CHECK_NEAR(Q1_G_FLOAT(Q1_OFS_RETURN), 1.0f, 1e-4f);
    Q1_G_FLOAT(Q1_OFS_PARM0) = 90.0f;
    q1_pr.active_builtins[61]();
    CHECK_NEAR(Q1_G_FLOAT(Q1_OFS_RETURN), 0.0f, 1e-4f);
    q1_pr.active_builtins[62]();
    CHECK_NEAR(Q1_G_FLOAT(Q1_OFS_RETURN), 1.0f, 1e-4f);
    Q1_G_FLOAT(Q1_OFS_PARM0) = 180.0f;
    q1_pr.active_builtins[61]();
    CHECK_NEAR(Q1_G_FLOAT(Q1_OFS_RETURN), -1.0f, 1e-4f);
    q1_pr.active_builtins[62]();
    CHECK_NEAR(Q1_G_FLOAT(Q1_OFS_RETURN), 0.0f, 1e-4f);
    Q1_G_FLOAT(Q1_OFS_PARM0) = 270.0f;
    q1_pr.active_builtins[62]();
    CHECK_NEAR(Q1_G_FLOAT(Q1_OFS_RETURN), -1.0f, 1e-4f);

    /* Test Hexen II movechain propagation + H2_FL_MOVECHAIN_ANGLE */
    q1_edict_t *parent = Q1_EDICT_NUM(2);
    q1_edict_t *child  = Q1_EDICT_NUM(3);
    VectorSet(parent->v.origin, 100.0f, 50.0f, 20.0f);
    VectorSet(child->v.origin,  100.0f, 50.0f, 40.0f);
    VectorSet(child->v.angles,  0.0f, 10.0f, 0.0f);
    child->v.flags = (float)H2_FL_MOVECHAIN_ANGLE;
    H2_E_SetInt(parent, q1_pr.h2_f.movechain, Q1_EDICT_TO_PROG(child));

    /* Simulate MOVETYPE_FOLLOW / movechain via Q1_SV_Physics step */
    parent->v.movetype = Q1_MOVETYPE_NOCLIP;
    VectorSet(parent->v.velocity, 200.0f, 0.0f, 0.0f);
    VectorSet(parent->v.avelocity, 0.0f, 90.0f, 0.0f);
    q1_host_frametime = 0.1;
    q1_sv.time = 10.0;
    Q1_SV_Physics();
    /* Parent moved +20 X and rotated +9 yaw -> child should follow! */
    CHECK_NEAR(parent->v.origin[0], 120.0f, 0.1f);
    CHECK_NEAR(child->v.origin[0],  120.0f, 0.1f);
    CHECK_NEAR(child->v.angles[1],  19.0f,  0.1f);

    /* Test H2_SOLID_PHASE pass-through vs SOLID_BBOX */
    byte bsp_buf[4096];
    size_t bsp_len = BuildHexen2BSP29(bsp_buf, sizeof(bsp_buf), "{\"classname\" \"worldspawn\"}\n");
    CHECK(BSP_LoadQ1("maps/t.bsp", bsp_buf, bsp_len, &q1_sv.worldmodel) == Q_ERR_SUCCESS);
    Q1_SV_ClearWorld();
    q1_edict_t *blocker = Q1_EDICT_NUM(2);
    blocker->v.solid = H2_SOLID_PHASE;
    VectorSet(blocker->v.origin, 50.0f, 0.0f, 32.0f);
    VectorSet(blocker->v.mins, -16.0f, -16.0f, -16.0f);
    VectorSet(blocker->v.maxs,  16.0f,  16.0f,  16.0f);
    Q1_SV_LinkEdict(blocker, false);

    q1_edict_t *mover = Q1_EDICT_NUM(3);
    mover->v.flags = (float)Q1_FL_MONSTER;
    vec3_t start = { 0.0f, 0.0f, 32.0f };
    vec3_t end   = { 100.0f, 0.0f, 32.0f };
    q1_trace_t tr = Q1_SV_Move(start, vec3_origin, vec3_origin, end, Q1_MOVE_NORMAL, mover);
    /* Monster passes right through H2_SOLID_PHASE! */
    CHECK_NEAR(tr.fraction, 1.0f, 0.01f);

    /* Verify retail Hexen II wire framing for particle3 (#86), particle4 (#110), and CE_WHITE_SMOKE (#88) */
    CHECK(q1_pr.active_numbuiltins > 110);
    SZ_Clear(&q1_sv.datagram);
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM0), 10.0f, 20.0f, 30.0f);
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM1), 8.0f, 8.0f, 8.0f);
    Q1_G_FLOAT(Q1_OFS_PARM2) = 300.0f; /* color > 255 -> requires Short */
    Q1_G_FLOAT(Q1_OFS_PARM3) = 7.0f;   /* effect */
    Q1_G_FLOAT(Q1_OFS_PARM4) = 12.0f;  /* count */
    q1_pr.active_builtins[86]();
    CHECK(q1_sv.datagram.cursize == 14u);
    CHECK(q1_sv.datagram.data[0] == H2_SVC_PARTICLE3);
    CHECK((int16_t)(q1_sv.datagram.data[10] | (q1_sv.datagram.data[11] << 8)) == 300);
    CHECK(q1_sv.datagram.data[12] == 12 && q1_sv.datagram.data[13] == 7);

    SZ_Clear(&q1_sv.datagram);
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM0), 10.0f, 20.0f, 30.0f);
    Q1_G_FLOAT(Q1_OFS_PARM1) = 16.0f;  /* radius */
    Q1_G_FLOAT(Q1_OFS_PARM2) = 300.0f; /* color */
    Q1_G_FLOAT(Q1_OFS_PARM3) = 5.0f;   /* effect */
    Q1_G_FLOAT(Q1_OFS_PARM4) = 9.0f;   /* count */
    q1_pr.active_builtins[110]();
    CHECK(q1_sv.datagram.cursize == 12u);
    CHECK(q1_sv.datagram.data[0] == H2_SVC_PARTICLE4);
    CHECK((int16_t)(q1_sv.datagram.data[8] | (q1_sv.datagram.data[9] << 8)) == 300);
    CHECK(q1_sv.datagram.data[10] == 9 && q1_sv.datagram.data[11] == 5);

    SZ_Clear(&q1_sv.datagram);
    Q1_G_FLOAT(Q1_OFS_PARM0) = (float)H2_CE_WHITE_SMOKE;
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM1), 1.0f, 2.0f, 3.0f);
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM2), 0.0f, 0.0f, 10.0f);
    Q1_G_FLOAT(Q1_OFS_PARM3) = 0.05f;
    q1_pr.active_builtins[88]();
    /* 1(svc) + 1(handle) + 1(type) + 6(org coords) + 20(vel[3]+framelength+frame floats) = 29 bytes */
    CHECK(q1_sv.datagram.cursize == 29u);
    CHECK(q1_sv.datagram.data[0] == H2_SVC_START_EFFECT && q1_sv.datagram.data[2] == H2_CE_WHITE_SMOKE);

    /* Round 8: Hexen II makestatic (#69) must emit 17-byte H2 Q1_SVC_SPAWNSTATIC
     * (16-bit modelindex + scale/drawflags/abslight) and ambientsound (#74) must
     * emit Q1_SVC_SPAWNSTATICSOUND (never FitzQuake Q1_SVC_SPAWNSTATICSOUND2). */
    q1_sv.protocol = H2_PROTOCOL_RAVEN_112;
    q1_sv.protocol_flags = 0;
    SZ_InitWrite(&q1_sv.reliable_datagram, q1_sv.reliable_datagram_buf, sizeof(q1_sv.reliable_datagram_buf));
    for (int i = 1; i < 300; i++) {
        if (!q1_sv.model_precache[i][0])
            Q_strlcpy(q1_sv.model_precache[i], "m", sizeof(q1_sv.model_precache[i]));
    }
    Q_strlcpy(q1_sv.model_precache[300], "models/h2_statue.mdl", sizeof(q1_sv.model_precache[300]));
    for (int i = 1; i < 260; i++) {
        if (!q1_sv.sound_precache[i][0])
            Q_strlcpy(q1_sv.sound_precache[i], "s", sizeof(q1_sv.sound_precache[i]));
    }
    Q_strlcpy(q1_sv.sound_precache[260], "ambience/h2_high.wav", sizeof(q1_sv.sound_precache[260]));
    {
        q1_edict_t *st = Q1_EDICT_NUM(4);
        memset(st, 0, q1_pr.edict_size);
        st->v.model = Q1_PR_SetEngineString("models/h2_statue.mdl");
        st->v.frame = 3.0f;
        st->v.colormap = 2.0f;
        st->v.skin = 1.0f;
        VectorSet(st->v.origin, 16.0f, 32.0f, 48.0f);
        VectorSet(st->v.angles, 0.0f, 90.0f, 0.0f);
        H2_E_SetFloat(st, q1_pr.h2_f.scale, 1.5f);
        H2_E_SetFloat(st, q1_pr.h2_f.drawflags, (float)H2_DRF_TRANSLUCENT);
        H2_E_SetFloat(st, q1_pr.h2_f.abslight, 0.5f);

        Q1_G_INT(Q1_OFS_PARM0) = Q1_EDICT_TO_PROG(st);
        q1_pr.active_builtins[69]();
        /* 1(svc) + 2(model) + 1(frame) + 1(cmap) + 1(skin) + 3(scale/df/abslight) + 9(3*(coord+angle)) = 18 bytes */
        CHECK(q1_sv.reliable_datagram.cursize == 18u);
        CHECK(q1_sv.reliable_datagram.data[0] == Q1_SVC_SPAWNSTATIC);
        CHECK((uint16_t)(q1_sv.reliable_datagram.data[1] | (q1_sv.reliable_datagram.data[2] << 8)) == 300u);
        CHECK(q1_sv.reliable_datagram.data[3] == 3u && q1_sv.reliable_datagram.data[4] == 2u &&
              q1_sv.reliable_datagram.data[5] == 1u);
        CHECK(q1_sv.reliable_datagram.data[6] == 150u);
        CHECK(q1_sv.reliable_datagram.data[7] == (byte)H2_DRF_TRANSLUCENT);
        CHECK(q1_sv.reliable_datagram.data[8] == 127u);

        SZ_Clear(&q1_sv.reliable_datagram);
        VectorSet(Q1_G_VECTOR(Q1_OFS_PARM0), 10.0f, 20.0f, 30.0f);
        Q1_G_INT(Q1_OFS_PARM1) = Q1_PR_SetEngineString("ambience/h2_high.wav");
        Q1_G_FLOAT(Q1_OFS_PARM2) = 1.0f;
        Q1_G_FLOAT(Q1_OFS_PARM3) = 1.0f;
        q1_pr.active_builtins[74]();
        CHECK(q1_sv.reliable_datagram.cursize == 10u);
        CHECK(q1_sv.reliable_datagram.data[0] == Q1_SVC_SPAWNSTATICSOUND);
    }

    BSP_Free(q1_sv.worldmodel);
    q1_sv.worldmodel = NULL;
    Z_Freep(&q1_sv.edicts);
    Q1_PR_Shutdown();
    H2_Strings_Shutdown();
    test_vfs_reset();
    return 0;
}

int main(void)
{
    if (test_hexen2_bsp29() != 0) return 1;
    if (test_hexen2_rapo_and_skins() != 0) return 1;
    if (test_hexen2_text_tables_and_armor() != 0) return 1;
    if (test_hexenc_vm_and_builtins() != 0) return 1;

    printf("hexen2_compat_tests: PASS (8-hull BSP29, RAPO v50 MDL, T7G1/T4A4/HOLEY skins, strings/puzzles/infolist/maplist, HexenC VM & builtins, movechain, SOLID_PHASE)\n");
    return 0;
}
