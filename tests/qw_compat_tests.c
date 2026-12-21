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

#include "q1/qw_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_defs.h"
#include "q1/q1_net.h"
#include "q1/q1_progs.h"
#include "q1/q1_server.h"
#include "q1/q1_world.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/mdfour.h"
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
 * Minimal standalone test harness stubs (QuakeWorld mode enabled)
 * ========================================================================= */

static jmp_buf g_err_jmp;
static bool    g_expect_err;
static char    g_last_err[512];
static bool    g_is_qw = true;
static char    g_fs_game_str[64] = "";
static cvar_t  g_fs_game_cvar = { .name = "game", .string = g_fs_game_str };
cvar_t        *fs_game = &g_fs_game_cvar;
cvar_t        *developer = NULL;
char           fs_gamedir[MAX_OSPATH] = "";

#include "common/game_profile.h"

fntech2_profile_id_t Com_ActiveGameProfileId(void) { return g_is_qw ? FNTECH2_PROFILE_QW : FNTECH2_PROFILE_Q1; }
bool Com_GameIsHexen2(void) { return false; }
bool Com_GameIsHexenWorld(void) { return false; }
bool Com_GameIsHexen2Family(void) { return false; }
bool Com_GameIsQW(void)     { return g_is_qw; }
bool Com_GameIsQ1(void)     { return false; }
void HW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
q1_builtin_t hw_pr_builtins[1] = { NULL };
const int hw_pr_numbuiltins = 1;

q1_server_static_t q1_svs;
q1_server_t        q1_sv;
cvar_t            *q1_skill;
cvar_t            *q1_deathmatch;
cvar_t            *q1_coop;
cvar_t            *q1_teamplay;
cvar_t            *q1_fraglimit;
cvar_t            *q1_timelimit;
cvar_t            *q1_nomonsters;
cvar_t            *q1_samelevel;
cvar_t            *q1_noexit;
cvar_t            *q1_registered;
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
cvar_t            *q1_sv_cheats;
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

/* Captured QW builtin observations for VM tests */
static int   g_bprint_level = -1;
static char  g_bprint_text[256];
static int   g_sprint_slot = -1;
static int   g_sprint_level = -1;
static char  g_sprint_text[256];
static int   g_multicast_to = -1;
static int   g_multicast_bytes = 0;
static byte  g_multicast_buf[256];
static sizebuf_t g_multicast_sb;
static int   g_logfrag_k = -1;
static int   g_logfrag_v = -1;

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

const char *Cvar_VariableString(const char *var_name)
{
    cvar_t *v = Cvar_FindVar(var_name);
    return v ? v->string : "";
}

int Cvar_VariableInteger(const char *var_name)
{
    cvar_t *v = Cvar_FindVar(var_name);
    return v ? v->integer : 0;
}

cmdbuf_t cmd_buffer;
void Cbuf_AddText(cmdbuf_t *buf, const char *text) { (void)buf; (void)text; }
bool Cmd_Exists(const char *cmd_name) { (void)cmd_name; return false; }
char *Cmd_AliasCommand(const char *name) { (void)name; return NULL; }
bool H2_UnpackSkinRGBA(const byte *src, int width, int height,
                       int mdl_flags, byte *dst_rgba, bool *out_has_alpha)
{
    (void)src; (void)width; (void)height; (void)mdl_flags; (void)dst_rgba;
    if (out_has_alpha) *out_has_alpha = false;
    return false;
}
int BSP_Load(const char *name, bsp_t **bsp_p) { (void)name; if (bsp_p) *bsp_p = NULL; return Q_ERR(ENOENT); }
void BSP_Free(bsp_t *bsp) { (void)bsp; }
void BSP_ClusterVis(const bsp_t *bsp, visrow_t *mask, int cluster, int vis)
{
    (void)bsp; (void)cluster; (void)vis;
    if (mask) memset(mask, 0xff, sizeof(*mask));
}
const mleaf_t *BSP_PointLeaf(const mnode_t *node, const vec3_t p)
{
    (void)node; (void)p;
    static mleaf_t dummy_leaf;
    return &dummy_leaf;
}
byte *BSP_GetPvs(bsp_t *bsp, int cluster)
{
    (void)bsp; (void)cluster;
    static visrow_t dummy_pvs;
    memset(&dummy_pvs, 0xff, sizeof(dummy_pvs));
    return dummy_pvs.b;
}
int  FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path; (void)flags; (void)tag;
    if (buffer) *buffer = NULL;
    return Q_ERR(ENOENT);
}
int  FS_WhichPack(const char *path, char *out, size_t out_size)
{
    (void)path;
    if (out && out_size) out[0] = '\0';
    return 0;
}
int64_t FS_OpenFile(const char *name, qhandle_t *f, unsigned mode)
{
    (void)name; (void)mode;
    if (f) *f = 0;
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
uint64_t FS_GetGeneration(void) { return 1; }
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
void Q1_SV_StartSound(q1_edict_t *e, int ch, const char *s, int vol, float att)
{
    (void)e; (void)ch; (void)s; (void)vol; (void)att;
}
void Q1_SV_StartParticle(const vec3_t org, const vec3_t dir, int color, int count)
{
    (void)org; (void)dir; (void)color; (void)count;
}
void Q1_SV_BroadcastPrintf(const char *fmt, ...) { (void)fmt; }
void Q1_SV_ClientPrintf(const char *fmt, ...) { (void)fmt; }
void Q1_SV_DropClient(bool crash) { (void)crash; }
void Q1_SV_ExecuteClientStringCmdDefault(const char *s) { (void)s; }
void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out) { if (out) memset(out, 0, sizeof(*out)); }
void Q1_NET_GetPlayerInfoCallback(int idx, char *n, size_t ns, int *c, int *f, int *ct, char *a, size_t as, bool *found)
{
    (void)idx; (void)n; (void)ns; (void)c; (void)f; (void)ct; (void)a; (void)as;
    if (found) *found = false;
}
void H2_Strings_Init(void) {}
void H2_Strings_Shutdown(void) {}
const char *H2_Strings_Get(int index) { (void)index; return ""; }
int H2_Strings_Count(void) { return 0; }
bool H2_MapList_IsMissionPack(const char *m) { (void)m; return false; }
const char *H2_MapList_ProgsForMap(const char *m) { (void)m; return "progs.dat"; }

/* Hook implementations for qw_pr_cmds.c in standalone test binary */
void QW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
void QW_SV_StartSound(q1_edict_t *e, int ch, const char *s, int v, float a) { (void)e; (void)ch; (void)s; (void)v; (void)a; }
void QW_SV_BroadcastPrint(int level, const char *text)
{
    g_bprint_level = level;
    Q_strlcpy(g_bprint_text, text ? text : "", sizeof(g_bprint_text));
}
void QW_SV_ClientPrint(int slot, int level, const char *text)
{
    g_sprint_slot = slot;
    g_sprint_level = level;
    Q_strlcpy(g_sprint_text, text ? text : "", sizeof(g_sprint_text));
}
void QW_SV_StuffCmd(int slot, const char *text) { (void)slot; (void)text; }
void QW_SV_CenterPrint(int slot, const char *text) { (void)slot; (void)text; }
void QW_SV_Multicast(const vec3_t origin, int to)
{
    (void)origin;
    g_multicast_to = to;
    g_multicast_bytes = (int)g_multicast_sb.cursize;
    SZ_Clear(&g_multicast_sb);
}
sizebuf_t *QW_SV_WriteDest(int dest)
{
    (void)dest;
    return &g_multicast_sb;
}
void QW_SV_ChangeLevel(const char *mapname) { (void)mapname; }
void QW_SV_SetSpawnParms(q1_edict_t *ent) { (void)ent; }
void QW_SV_LogFrag(q1_edict_t *killer, q1_edict_t *victim)
{
    g_logfrag_k = killer ? Q1_NUM_FOR_EDICT(killer) : -1;
    g_logfrag_v = victim ? Q1_NUM_FOR_EDICT(victim) : -1;
}
const char *QW_SV_InfoKey(q1_edict_t *ent, const char *key)
{
    int n = ent ? Q1_NUM_FOR_EDICT(ent) : 0;
    if (n == 0 && !strcmp(key, "map")) return "dm4";
    if (n == 1 && !strcmp(key, "team")) return "red";
    if (n == 1 && !strcmp(key, "name")) return "Ranger";
    return "";
}
bool QW_SV_ClientNoAim(const q1_edict_t *ent) { (void)ent; return false; }
void QW_SV_MakeStatic(q1_edict_t *ent) { (void)ent; }
void QW_SV_AmbientSound(const vec3_t pos, const char *s, float v, float a) { (void)pos; (void)s; (void)v; (void)a; }
void QW_SV_AddBaseline(q1_edict_t *ent) { (void)ent; }

/* =========================================================================
 * Test 1: Exact QW Protocol 28 clc_move BlockSequenceCRCByte
 * ========================================================================= */

static int test_block_sequence_crc(void)
{
    const byte sample[8] = { 0x00, 0x05, 0x10, 0x20, 0x30, 0x40, 0x50, 0x19 };
    byte c1 = QW_BlockSequenceCRCByte(sample, (int)sizeof(sample), 1);
    byte c2 = QW_BlockSequenceCRCByte(sample, (int)sizeof(sample), 1);
    byte c3 = QW_BlockSequenceCRCByte(sample, (int)sizeof(sample), 2);
    CHECK(c1 == c2);
    CHECK(c1 != c3);

    /* Verify exact reference byte against qw_chktbl[1] = {0xd2, 0x94, 0xe3, 0x41}:
     * chkb[8..11] = { 1^0xd2, 0x94, 0^0xe3, 0x41 } = { 0xd3, 0x94, 0xe3, 0x41 } */
    byte expected_buf[12];
    memcpy(expected_buf, sample, 8);
    expected_buf[8]  = (byte)(1u ^ 0xd2u);
    expected_buf[9]  = 0x94u;
    expected_buf[10] = (byte)(0u ^ 0xe3u);
    expected_buf[11] = 0x41u;
    byte expected_crc = (byte)(CRC_Block(expected_buf, 12) & 0xffu);
    CHECK(c1 == expected_crc);

    /* Verify 60-byte clamp: bytes past 60 must not change CRC */
    byte big1[80], big2[80];
    for (int i = 0; i < 80; i++) {
        big1[i] = (byte)(i * 3 + 1);
        big2[i] = (i < 60) ? big1[i] : (byte)(0xff - i);
    }
    CHECK(QW_BlockSequenceCRCByte(big1, 80, 42) == QW_BlockSequenceCRCByte(big2, 80, 42));
    return 0;
}

/* =========================================================================
 * Test 2: Info-string operations & bounds safety
 * ========================================================================= */

static int test_info_strings(void)
{
    char info[QW_MAX_INFO_STRING];
    info[0] = '\0';

    CHECK(QW_Info_SetValueForKey(info, "name", "Ranger", sizeof(info)));
    CHECK(QW_Info_SetValueForKey(info, "team", "blue", sizeof(info)));
    CHECK(QW_Info_SetValueForKey(info, "topcolor", "4", sizeof(info)));
    CHECK(QW_Info_SetValueForKey(info, "_secret", "hide", sizeof(info)));
    CHECK(!QW_Info_SetValueForKey(info, "*spectator", "1", sizeof(info))); /* user cannot set '*' */
    CHECK(QW_Info_SetValueForStarKey(info, "*spectator", "1", sizeof(info)));
    CHECK(!QW_Info_SetValueForKey(info, "bad\\key", "x", sizeof(info)));
    CHECK(!QW_Info_SetValueForKey(info, "bad", "x\"y", sizeof(info)));

    CHECK(!strcmp(QW_Info_ValueForKey(info, "name"), "Ranger"));
    CHECK(!strcmp(QW_Info_ValueForKey(info, "team"), "blue"));
    CHECK(!strcmp(QW_Info_ValueForKey(info, "*spectator"), "1"));
    CHECK(!strcmp(QW_Info_ValueForKey(info, "_secret"), "hide"));
    CHECK(!strcmp(QW_Info_ValueForKey(info, "missing"), ""));

    QW_Info_RemovePrefixedKeys(info, '_');
    CHECK(!strcmp(QW_Info_ValueForKey(info, "_secret"), ""));
    CHECK(!strcmp(QW_Info_ValueForKey(info, "name"), "Ranger"));

    QW_Info_RemoveKey(info, "team");
    CHECK(!strcmp(QW_Info_ValueForKey(info, "team"), ""));

    /* Small buffer overflow rejection */
    char tiny[12] = "";
    CHECK(!QW_Info_SetValueForKey(tiny, "longkey", "longvalue", sizeof(tiny)));
    return 0;
}

/* =========================================================================
 * Test 3: Delta usercmd wire codec & 24-byte .qwd usercmd codec
 * ========================================================================= */

static int test_usercmd_codecs(void)
{
    qw_usercmd_t base;
    memset(&base, 0, sizeof(base));
    qw_usercmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.msec = 13;
    cmd.angles[0] = -15.0f;
    cmd.angles[1] = 135.0f;
    cmd.angles[2] = 0.0f;
    cmd.forwardmove = 320;
    cmd.sidemove = -200;
    cmd.upmove = 50;
    cmd.buttons = Q1_BUTTON_ATTACK | Q1_BUTTON_JUMP;
    cmd.impulse = 7;

    byte wire[64];
    sizebuf_t sb;
    SZ_InitWrite(&sb, wire, sizeof(wire));
    QW_MSG_WriteDeltaUsercmd(&sb, &base, &cmd);

    qw_usercmd_t out;
    sb.readcount = 0;
    QW_MSG_ReadDeltaUsercmd(&sb, &base, &out);

    CHECK(out.msec == 13);
    CHECK_NEAR(out.angles[0], -15.0f, 0.02f);
    CHECK_NEAR(out.angles[1], 135.0f, 0.02f);
    CHECK_NEAR(out.angles[2], 0.0f, 0.02f);
    CHECK(out.forwardmove == 320);
    CHECK(out.sidemove == -200);
    CHECK(out.upmove == 50);
    CHECK(out.buttons == (Q1_BUTTON_ATTACK | Q1_BUTTON_JUMP));
    CHECK(out.impulse == 7);

    /* 24-byte .qwd serialization round-trip */
    byte disk[24];
    QW_WriteDemoUsercmd(disk, &cmd);
    qw_usercmd_t dout;
    QW_ReadDemoUsercmd(disk, &dout);
    CHECK(dout.msec == 13);
    CHECK_NEAR(dout.angles[0], -15.0f, 1e-5f);
    CHECK_NEAR(dout.angles[1], 135.0f, 1e-5f);
    CHECK(dout.forwardmove == 320);
    CHECK(dout.sidemove == -200);
    CHECK(dout.upmove == 50);
    CHECK(dout.buttons == cmd.buttons);
    CHECK(dout.impulse == 7);
    return 0;
}

/* =========================================================================
 * Test 4: Protocol 28 Netchan loopback reliable + unreliable + drop
 * ========================================================================= */

static int test_netchan_loopback(void)
{
    QW_NET_Init();
    QW_NET_ClearLoopback();

    qw_netadr_t loop_adr;
    memset(&loop_adr, 0, sizeof(loop_adr));
    loop_adr.type = QW_NA_LOOPBACK;

    qw_netchan_t cl_chan, sv_chan;
    QW_Netchan_Setup(QW_NS_CLIENT, &cl_chan, &loop_adr, 0x1234);
    QW_Netchan_Setup(QW_NS_SERVER, &sv_chan, &loop_adr, 0x1234);

    /* Client sends reliable stringcmd + unreliable payload */
    SZ_WriteByte(&cl_chan.message, QW_CLC_STRINGCMD);
    SZ_WriteString(&cl_chan.message, "new");
    const byte unreli[2] = { QW_CLC_NOP, QW_CLC_NOP };
    QW_Netchan_Transmit(&cl_chan, 2, unreli, 1.0);

    byte rx_buf[QW_MAX_MSGLEN];
    sizebuf_t rx;
    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    qw_netadr_t from;
    CHECK(QW_NET_GetPacket(QW_NS_SERVER, &from, &rx));
    CHECK(from.type == QW_NA_LOOPBACK);
    CHECK(QW_Netchan_Process(&sv_chan, &rx, 1.0));
    CHECK(sv_chan.dropped == 0);
    CHECK(SZ_ReadByte(&rx) == QW_CLC_STRINGCMD);
    char str[32];
    Q1_MSG_ReadString(&rx, str, sizeof(str));
    CHECK(!strcmp(str, "new"));
    CHECK(SZ_ReadByte(&rx) == QW_CLC_NOP);
    CHECK(SZ_ReadByte(&rx) == QW_CLC_NOP);

    /* Server replies acknowledging client's reliable */
    SZ_WriteByte(&sv_chan.message, QW_SVC_NOP);
    QW_Netchan_Transmit(&sv_chan, 0, NULL, 1.05);

    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    CHECK(QW_NET_GetPacket(QW_NS_CLIENT, &from, &rx));
    CHECK(QW_Netchan_Process(&cl_chan, &rx, 1.05));
    CHECK(cl_chan.reliable_length == 0); /* reliable acknowledged & cleared */
    CHECK(SZ_ReadByte(&rx) == QW_SVC_NOP);

    /* Duplicate/stale packet must be rejected */
    CHECK(!QW_Netchan_Process(&cl_chan, &rx, 1.06));

    QW_NET_Shutdown();
    return 0;
}

/* =========================================================================
 * Test 5: Shared QW_PlayerMove physics (ground, jump, air, spectator)
 * ========================================================================= */

static int test_qw_pmove(void)
{
    /* Synthesize a flat infinite floor hull at z = 0 (plane normal (0,0,1), dist 0) */
    static cplane_t floor_plane;
    static q1_clipnode_t floor_node;
    static bsp_t fake_bsp;
    static q1_bsp_data_t fake_q1;
    static q1_submodel_t fake_sub;

    memset(&floor_plane, 0, sizeof(floor_plane));
    floor_plane.type = 2; /* Z axis */
    floor_plane.normal[2] = 1.0f;
    floor_plane.dist = 0.0f;

    floor_node.planenum = 0;
    floor_node.children[0] = Q1_CONTENTS_EMPTY;
    floor_node.children[1] = Q1_CONTENTS_SOLID;

    memset(&fake_sub, 0, sizeof(fake_sub));
    fake_sub.hulls[0].clipnodes = &floor_node;
    fake_sub.hulls[0].planes = &floor_plane;
    fake_sub.hulls[0].firstclipnode = 0;
    fake_sub.hulls[0].lastclipnode = 0;
    fake_sub.hulls[1] = fake_sub.hulls[0];

    memset(&fake_q1, 0, sizeof(fake_q1));
    fake_q1.num_submodels = 1;
    fake_q1.submodels = &fake_sub;

    memset(&fake_bsp, 0, sizeof(fake_bsp));
    fake_bsp.q1_data = &fake_q1;

    qw_movevars_t mv;
    QW_Pmove_DefaultMovevars(&mv);

    qw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    VectorSet(pm.origin, 0.0f, 0.0f, 0.5f);
    pm.numphysent = 1;
    pm.physents[0].bsp = &fake_bsp;
    pm.physents[0].submodel = 0;

    /* Ground acceleration forward */
    pm.cmd.msec = 20;
    pm.cmd.forwardmove = 320;
    for (int i = 0; i < 20; i++) {
        QW_PlayerMove(&pm, &mv);
    }
    CHECK(pm.onground == 0);
    CHECK(pm.origin[0] > 50.0f);
    CHECK(pm.velocity[0] > 200.0f);

    /* Jump launches upward (+270) and leaves ground */
    pm.cmd.buttons = Q1_BUTTON_JUMP;
    QW_PlayerMove(&pm, &mv);
    CHECK(pm.onground == -1);
    CHECK(pm.velocity[2] > 200.0f);

    /* Spectator free-fly moves along look direction and coasts cleanly */
    memset(&pm, 0, sizeof(pm));
    VectorSet(pm.origin, 0.0f, 0.0f, 64.0f);
    pm.spectator = true;
    pm.cmd.msec = 50;
    pm.cmd.forwardmove = 500;
    QW_PlayerMove(&pm, &mv);
    float x1 = pm.origin[0];
    CHECK(x1 > 1.0f);
    pm.cmd.forwardmove = 0;
    QW_PlayerMove(&pm, &mv);
    CHECK(pm.origin[0] > x1); /* coasting bug from QW 2.30 must NOT regress */

    /* QW_PM_PlayerMove: startsolid endpos must be initialized and fraction ties must preserve startsolid/allsolid */
    memset(&pm, 0, sizeof(pm));
    pm.numphysent = 2;
    /* physent 0: floor at z=0 (start at z=-10 is inside solid, fraction=1.0 allsolid) */
    pm.physents[0].bsp = &fake_bsp;
    pm.physents[0].submodel = 0;
    /* physent 1: solid bbox overlapping z=0..32 */
    VectorSet(pm.physents[1].origin, 0.0f, 0.0f, 16.0f);
    VectorSet(pm.physents[1].mins, -32.0f, -32.0f, -16.0f);
    VectorSet(pm.physents[1].maxs,  32.0f,  32.0f,  16.0f);
    {
        vec3_t s_solid = { 0.0f, 0.0f, -10.0f };
        vec3_t e_solid = { 32.0f, 0.0f, -10.0f };
        qw_pmtrace_t tr = QW_PM_PlayerMove(&pm, s_solid, e_solid);
        CHECK(tr.startsolid && tr.allsolid);
        CHECK_NEAR(tr.endpos[0], e_solid[0], 1e-3f);
        CHECK_NEAR(tr.endpos[1], e_solid[1], 1e-3f);
        CHECK_NEAR(tr.endpos[2], e_solid[2], 1e-3f);

        /* Start inside physent 1 (z=10, above floor z=0): physent 0 yields clean fraction=1.0,
         * physent 1 yields allsolid/startsolid with fraction=1.0 (tie!) — must propagate startsolid! */
        vec3_t s_tie = { 0.0f, 0.0f, 10.0f };
        vec3_t e_tie = { 16.0f, 0.0f, 10.0f };
        tr = QW_PM_PlayerMove(&pm, s_tie, e_tie);
        CHECK(tr.startsolid && tr.allsolid);
    }
    return 0;
}

/* =========================================================================
 * Test 6: BSP29 qw_checksum & qw_checksum2 (MD4 lump XOR contract)
 * ========================================================================= */

static int test_bsp_qw_checksums(void)
{
    /* Construct minimal valid BSP29 in memory */
    const char *ent_str1 = "{ \"classname\" \"worldspawn\" }\n";
    const char *ent_str2 = "{ \"classname\" \"worldspawn\" \"message\" \"Arena\" }\n";

    struct {
        byte plane[20];
        byte vert[12];
        byte node[24];
        byte leaf[28];
        byte vis[4];
        byte model[64];
    } payload;
    memset(&payload, 0, sizeof(payload));

    /* Plane: normal=(0,0,1), dist=0, type=2 */
    float one = 1.0f;
    uint32_t one_u = 0;
    memcpy(&one_u, &one, 4);
    WL32(payload.plane + 8, one_u);
    WL32(payload.plane + 16, 2);

    /* Node: plane 0, children -1/-1 (leaf 0) */
    WL32(payload.node + 0, 0);
    WL16(payload.node + 4, (uint16_t)-1);
    WL16(payload.node + 6, (uint16_t)-1);

    /* Leaf 0: contents = CONTENTS_SOLID (-2), visofs = -1 */
    WL32(payload.leaf + 0, (uint32_t)-2);
    WL32(payload.leaf + 4, (uint32_t)-1);

    /* Vis lump */
    payload.vis[0] = 0xff;

    auto_build:;
    byte bsp_buf[4096];
    uint32_t c1_a = 0, c2_a = 0, c1_b = 0, c2_b = 0, c1_c = 0, c2_c = 0;

    for (int pass = 0; pass < 3; pass++) {
        memset(bsp_buf, 0, sizeof(bsp_buf));
        WL32(bsp_buf + 0, Q1_BSPVERSION);
        uint32_t cursor = 4 + Q1_HEADER_LUMPS * 8;

        const char *es = (pass == 1) ? ent_str2 : ent_str1;
        uint32_t es_len = (uint32_t)strlen(es) + 1u;
        if (pass == 2) {
            payload.vis[0] = 0x55; /* mutate visibility lump only */
        }

        uint32_t ofs[Q1_HEADER_LUMPS] = { 0 };
        uint32_t len[Q1_HEADER_LUMPS] = { 0 };

        #define ADD_LUMP(id, src, sz) do { \
            ofs[id] = cursor; len[id] = (uint32_t)(sz); \
            memcpy(bsp_buf + cursor, src, sz); \
            cursor = (cursor + (uint32_t)(sz) + 3u) & ~3u; \
        } while (0)

        ADD_LUMP(Q1_LUMP_ENTITIES, es, es_len);
        ADD_LUMP(Q1_LUMP_PLANES, payload.plane, sizeof(payload.plane));
        ADD_LUMP(Q1_LUMP_VERTEXES, payload.vert, sizeof(payload.vert));
        ADD_LUMP(Q1_LUMP_VISIBILITY, payload.vis, sizeof(payload.vis));
        ADD_LUMP(Q1_LUMP_NODES, payload.node, sizeof(payload.node));
        ADD_LUMP(Q1_LUMP_LEAFS, payload.leaf, sizeof(payload.leaf));
        ADD_LUMP(Q1_LUMP_MODELS, payload.model, sizeof(payload.model));
        #undef ADD_LUMP

        for (int i = 0; i < Q1_HEADER_LUMPS; i++) {
            WL32(bsp_buf + 4 + i * 8, ofs[i]);
            WL32(bsp_buf + 4 + i * 8 + 4, len[i]);
        }

        bsp_t *bsp = NULL;
        CHECK(BSP_LoadQ1("maps/testqw.bsp", bsp_buf, cursor, &bsp) == Q_ERR_SUCCESS);
        CHECK(bsp != NULL && bsp->q1_data != NULL);
        if (pass == 0) {
            c1_a = bsp->q1_data->qw_checksum;
            c2_a = bsp->q1_data->qw_checksum2;
        } else if (pass == 1) {
            c1_b = bsp->q1_data->qw_checksum;
            c2_b = bsp->q1_data->qw_checksum2;
        } else {
            c1_c = bsp->q1_data->qw_checksum;
            c2_c = bsp->q1_data->qw_checksum2;
        }
        Q1_BSP_FreeData(bsp->q1_data);
        Hunk_Free(&bsp->hunk);
        Z_Free(bsp);
    }

    (void)0;
    /* Modifying LUMP_ENTITIES must NOT change checksum or checksum2 */
    CHECK(c1_a != 0 && c2_a != 0);
    CHECK(c1_a == c1_b && c2_a == c2_b);
    /* Modifying LUMP_VISIBILITY MUST change checksum, MUST NOT change checksum2 */
    CHECK(c1_c != c1_a);
    CHECK(c2_c == c2_a);
    if (0) goto auto_build;
    return 0;
}

/* =========================================================================
 * Test 7: Synthetic qwprogs.dat (CRC 54730) field remapping & QW builtins
 * ========================================================================= */

static int test_qw_progs_vm_and_builtins(void)
{
    /* Build a minimal v6 qwprogs.dat (CRC 54730) with:
     * - lastruntime inserted after ltime (shifting health/frags by +1 vs NQ!)
     * - globaldefs for self, time, newmis, and local temp globals
     * - functions calling QW builtins: stof(#81), infokey(#80), bprint(#23),
     *   sprint(#24), logfrag(#79), WriteByte(#52)+multicast(#82), plus SpectatorConnect!
     */
    byte buf[8192];
    memset(buf, 0, sizeof(buf));

    char strings[1024];
    size_t str_len = 1; /* offset 0 = "" */
    strings[0] = '\0';
    #define ADD_STR(s) (int32_t)({ size_t _o = str_len; size_t _l = strlen(s) + 1; memcpy(strings + _o, s, _l); str_len += _l; _o; })
    /* Portable C helper via inline array indexing instead of GNU statement expr */
    #undef ADD_STR

    int32_t s_ltime, s_lastruntime, s_movetype, s_health, s_frags, s_maxspeed;
    int32_t s_self, s_time, s_newmis, s_valstr, s_msg, s_key_team, s_spec_fn, s_test_fn;
    int32_t s_b_stof, s_b_infokey, s_b_bprint, s_b_sprint, s_b_logfrag, s_b_wb, s_b_mcast;

    #define PUSH_STR(dst, lit) do { \
        dst = (int32_t)str_len; \
        size_t _l = strlen(lit) + 1u; \
        memcpy(strings + str_len, lit, _l); \
        str_len += _l; \
    } while (0)

    PUSH_STR(s_ltime, "ltime");
    PUSH_STR(s_lastruntime, "lastruntime");
    PUSH_STR(s_movetype, "movetype");
    PUSH_STR(s_health, "health");
    PUSH_STR(s_frags, "frags");
    PUSH_STR(s_maxspeed, "maxspeed");
    PUSH_STR(s_self, "self");
    PUSH_STR(s_time, "time");
    PUSH_STR(s_newmis, "newmis");
    PUSH_STR(s_valstr, "42.5");
    PUSH_STR(s_msg, "qw-hello");
    PUSH_STR(s_key_team, "team");
    PUSH_STR(s_spec_fn, "SpectatorConnect");
    PUSH_STR(s_test_fn, "qw_test_entry");
    PUSH_STR(s_b_stof, "stof");
    PUSH_STR(s_b_infokey, "infokey");
    PUSH_STR(s_b_bprint, "bprint");
    PUSH_STR(s_b_sprint, "sprint");
    PUSH_STR(s_b_logfrag, "logfrag");
    PUSH_STR(s_b_wb, "WriteByte");
    PUSH_STR(s_b_mcast, "multicast");
    #undef PUSH_STR

    /* Field defs with QW layout: ltime@7, lastruntime@8, movetype@9, health@10, frags@11, maxspeed@12 */
    q1_ddef_t fdefs[6];
    memset(fdefs, 0, sizeof(fdefs));
    fdefs[0] = (q1_ddef_t){ Q1_EV_FLOAT,  7, s_ltime };
    fdefs[1] = (q1_ddef_t){ Q1_EV_FLOAT,  8, s_lastruntime };
    fdefs[2] = (q1_ddef_t){ Q1_EV_FLOAT,  9, s_movetype };
    fdefs[3] = (q1_ddef_t){ Q1_EV_FLOAT, 10, s_health };
    fdefs[4] = (q1_ddef_t){ Q1_EV_FLOAT, 11, s_frags };
    fdefs[5] = (q1_ddef_t){ Q1_EV_FLOAT, 12, s_maxspeed };

    /* Globals layout (numglobals = 64):
     *   0..27: reserved (OFS_RETURN=1, PARM0=4, PARM1=7, PARM2=10)
     *   28: self (EV_ENTITY)
     *   29: time (EV_FLOAT)
     *   30: newmis (EV_ENTITY)
     *   31: fld_health (EV_FIELD -> old offset 10!)
     *   32: const_str_42_5 (EV_STRING)
     *   33: const_str_msg (EV_STRING)
     *   34: const_str_team (EV_STRING)
     *   35: const_float_print_high (2.0f)
     *   36: const_float_msg_mcast (4.0f)
     *   37: const_float_te_byte (23.0f)
     *   38: const_float_mcast_all (0.0f)
     *   39: const_vec_zero (39,40,41)
     *   42: fn_stof (1)
     *   43: fn_infokey (2)
     *   44: fn_bprint (3)
     *   45: fn_sprint (4)
     *   46: fn_logfrag (5)
     *   47: fn_wb (6)
     *   48: fn_mcast (7)
     *   49: result_stof (float)
     *   50: result_infokey (string)
     *   51: tmp_ptr
     *   52: const_float_77 (77.0f)
     */
    float globals[64];
    memset(globals, 0, sizeof(globals));
    int32_t *gi = (int32_t *)globals;
    gi[31] = 10; /* old field offset of health before remapping! */
    gi[32] = s_valstr;
    gi[33] = s_msg;
    gi[34] = s_key_team;
    globals[35] = (float)QW_PRINT_HIGH;
    globals[36] = (float)QW_MSG_MULTICAST;
    globals[37] = 23.0f;
    globals[38] = (float)QW_MULTICAST_ALL;
    gi[42] = 1; gi[43] = 2; gi[44] = 3; gi[45] = 4; gi[46] = 5; gi[47] = 6; gi[48] = 7;
    globals[52] = 77.0f;

    q1_ddef_t gdefs[4];
    memset(gdefs, 0, sizeof(gdefs));
    gdefs[0] = (q1_ddef_t){ Q1_EV_ENTITY, 28, s_self };
    gdefs[1] = (q1_ddef_t){ Q1_EV_FLOAT,  29, s_time };
    gdefs[2] = (q1_ddef_t){ Q1_EV_ENTITY, 30, s_newmis };
    gdefs[3] = (q1_ddef_t){ Q1_EV_FIELD,  31, s_health };

    /* Functions:
     * 0: null
     * 1: stof (#81)
     * 2: infokey (#80)
     * 3: bprint (#23)
     * 4: sprint (#24)
     * 5: logfrag (#79)
     * 6: WriteByte (#52)
     * 7: multicast (#82)
     * 8: SpectatorConnect (stmt 1)
     * 9: qw_test_entry (stmt 2)
     */
    q1_dfunction_t funcs[10];
    memset(funcs, 0, sizeof(funcs));
    funcs[1] = (q1_dfunction_t){ -81, 0, 0, 0, s_b_stof,    0, 1, { 1 } };
    funcs[2] = (q1_dfunction_t){ -80, 0, 0, 0, s_b_infokey, 0, 2, { 1, 1 } };
    funcs[3] = (q1_dfunction_t){ -23, 0, 0, 0, s_b_bprint,  0, 2, { 1, 1 } };
    funcs[4] = (q1_dfunction_t){ -24, 0, 0, 0, s_b_sprint,  0, 3, { 1, 1, 1 } };
    funcs[5] = (q1_dfunction_t){ -79, 0, 0, 0, s_b_logfrag, 0, 2, { 1, 1 } };
    funcs[6] = (q1_dfunction_t){ -52, 0, 0, 0, s_b_wb,      0, 2, { 1, 1 } };
    funcs[7] = (q1_dfunction_t){ -82, 0, 0, 0, s_b_mcast,   0, 2, { 3, 1 } };
    funcs[8] = (q1_dfunction_t){   1, 56, 0, 0, s_spec_fn,  0, 0, { 0 } };
    funcs[9] = (q1_dfunction_t){   2, 56, 0, 0, s_test_fn,  0, 0, { 0 } };

    q1_dstatement_t stmts[32];
    memset(stmts, 0, sizeof(stmts));
    int ns = 1;
    /* stmt 1: SpectatorConnect -> DONE */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_DONE, 0, 0, 0 };
    /* stmt 2: qw_test_entry:
     *   self.health = 77.0f; (tests lastruntime field remap into canonical q1_entvars_t.health!) */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_ADDRESS, 28, 31, 51 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STOREP_F, 52, 51, 0 };
    /*   result_stof = stof("42.5") */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_S, 32, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL1, 42, 0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, Q1_OFS_RETURN, 49, 0 };
    /*   result_infokey = infokey(self, "team") */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_ENT, 28, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_S, 34, Q1_OFS_PARM1, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 43, 0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_S, Q1_OFS_RETURN, 50, 0 };
    /*   bprint(PRINT_HIGH, "qw-hello") */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, 35, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_S, 33, Q1_OFS_PARM1, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 44, 0, 0 };
    /*   sprint(self, PRINT_HIGH, "qw-hello") */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_ENT, 28, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, 35, Q1_OFS_PARM1, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_S, 33, Q1_OFS_PARM2, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL3, 45, 0, 0 };
    /*   logfrag(self, self) */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_ENT, 28, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_ENT, 28, Q1_OFS_PARM1, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 46, 0, 0 };
    /*   WriteByte(MSG_MULTICAST, 23); multicast(vec_zero, MULTICAST_ALL) */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, 36, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, 37, Q1_OFS_PARM1, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 47, 0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_V, 39, Q1_OFS_PARM0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, 38, Q1_OFS_PARM1, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 48, 0, 0 };
    /*   newmis = self; DONE */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_ENT, 28, 30, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_DONE, 0, 0, 0 };

    /* Pack binary qwprogs.dat */
    size_t cur = sizeof(q1_dprograms_t);
    q1_dprograms_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = Q1_PROG_VERSION;
    hdr.crc = (int32_t)QW_PROGHEADER_CRC;
    hdr.entityfields = 16;

    hdr.ofs_statements = (int32_t)cur; hdr.numstatements = ns;
    memcpy(buf + cur, stmts, sizeof(stmts[0]) * (size_t)ns);
    cur += sizeof(stmts[0]) * (size_t)ns;

    hdr.ofs_globaldefs = (int32_t)cur; hdr.numglobaldefs = 4;
    memcpy(buf + cur, gdefs, sizeof(gdefs));
    cur += sizeof(gdefs);

    hdr.ofs_fielddefs = (int32_t)cur; hdr.numfielddefs = 6;
    memcpy(buf + cur, fdefs, sizeof(fdefs));
    cur += sizeof(fdefs);

    hdr.ofs_functions = (int32_t)cur; hdr.numfunctions = 10;
    memcpy(buf + cur, funcs, sizeof(funcs));
    cur += sizeof(funcs);

    hdr.ofs_strings = (int32_t)cur; hdr.numstrings = (int32_t)str_len;
    memcpy(buf + cur, strings, str_len);
    cur = (cur + str_len + 3u) & ~3u;

    hdr.ofs_globals = (int32_t)cur; hdr.numglobals = 64;
    memcpy(buf + cur, globals, sizeof(globals));
    cur += sizeof(globals);

    memcpy(buf, &hdr, sizeof(hdr));

    /* Load into VM & run */
    SZ_InitWrite(&g_multicast_sb, g_multicast_buf, sizeof(g_multicast_buf));
    CHECK(Q1_PR_LoadProgsFromMemory(buf, cur));
    CHECK(q1_pr.is_qw);
    CHECK(!q1_pr.is_hexen2);
    CHECK(q1_pr.fn_SpectatorConnect == 8);
    CHECK(q1_pr.ofs_maxspeed >= 0);
    CHECK(q1_pr.ofs_lastruntime >= 0);

    q1_sv.max_edicts = 16;
    q1_sv.num_edicts = 4;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);

    q1_edict_t *player = Q1_EDICT_NUM(1);
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(player);
    q1_pr.global_struct->time = 12.5f;
    q1_pr.qw_newmis = 0;

    Q1_PR_ExecuteProgram(9);

    /* Verify field remapping landed health in canonical q1_entvars_t.health! */
    CHECK_NEAR(player->v.health, 77.0f, 1e-4f);
    CHECK_NEAR(q1_pr.globals[49], 42.5f, 1e-4f);
    CHECK(!strcmp(Q1_PR_GetString(((int32_t *)q1_pr.globals)[50]), "red"));
    CHECK(g_bprint_level == QW_PRINT_HIGH && !strcmp(g_bprint_text, "qw-hello"));
    CHECK(g_sprint_slot == 0 && g_sprint_level == QW_PRINT_HIGH && !strcmp(g_sprint_text, "qw-hello"));
    CHECK(g_logfrag_k == 1 && g_logfrag_v == 1);
    CHECK(g_multicast_to == QW_MULTICAST_ALL && g_multicast_bytes == 1);
    CHECK(q1_pr.qw_newmis == Q1_EDICT_TO_PROG(player));

    Z_Freep(&q1_sv.edicts);
    Q1_PR_Shutdown();
    return 0;
}

/* =========================================================================
 * Test 8: .qwd / .mvd demo frame header parsing & download path containment
 * ========================================================================= */

static int test_demo_and_download_validation(void)
{
    /* Valid .qwd dem_read header */
    byte qwd_hdr[5];
    float t = 3.25f;
    uint32_t tu = 0;
    memcpy(&tu, &t, 4);
    WL32(qwd_hdr, tu);
    qwd_hdr[4] = QW_DEM_READ;

    double out_t = 0.0;
    int out_type = -1;
    size_t hdr_sz = 0;
    CHECK(QW_ParseDemoFrameHeader(qwd_hdr, 5, false, &out_t, &out_type, NULL, &hdr_sz));
    CHECK_NEAR((float)out_t, 3.25f, 1e-4f);
    CHECK(out_type == QW_DEM_READ);
    CHECK(hdr_sz == 5);

    /* Corrupt .qwd: invalid type, truncated, NaN timestamp */
    qwd_hdr[4] = 99;
    CHECK(!QW_ParseDemoFrameHeader(qwd_hdr, 5, false, &out_t, &out_type, NULL, &hdr_sz));
    CHECK(!QW_ParseDemoFrameHeader(qwd_hdr, 4, false, &out_t, &out_type, NULL, &hdr_sz));
    WL32(qwd_hdr, 0x7fc00000u); /* NaN */
    qwd_hdr[4] = QW_DEM_READ;
    CHECK(!QW_ParseDemoFrameHeader(qwd_hdr, 5, false, &out_t, &out_type, NULL, &hdr_sz));

    /* Valid .mvd dem_multiple header (msec=13, type=3, mask=0x00000005) */
    byte mvd_hdr[6] = { 13, QW_DEM_MULTIPLE, 0x05, 0x00, 0x00, 0x00 };
    uint32_t mask = 0;
    CHECK(QW_ParseDemoFrameHeader(mvd_hdr, 6, true, &out_t, &out_type, &mask, &hdr_sz));
    CHECK_NEAR((float)out_t, 13.0f, 1e-4f);
    CHECK(out_type == QW_DEM_MULTIPLE);
    CHECK(mask == 5u);
    CHECK(hdr_sz == 6);
    CHECK(!QW_ParseDemoFrameHeader(mvd_hdr, 5, true, &out_t, &out_type, &mask, &hdr_sz)); /* truncated mask */

    /* Valid .mvd dem_single header (player slot 4 -> (4 << 3) | QW_DEM_SINGLE) */
    byte mvd_single[2] = { 20, (byte)((4 << 3) | QW_DEM_SINGLE) };
    CHECK(QW_ParseDemoFrameHeader(mvd_single, 2, true, &out_t, &out_type, &mask, &hdr_sz));
    CHECK(out_type == QW_DEM_SINGLE && mask == 4u && hdr_sz == 2);

    /* Download path containment */
    CHECK(QW_ValidateDownloadPath("maps/dm4.bsp"));
    CHECK(QW_ValidateDownloadPath("skins/base.pcx"));
    CHECK(QW_ValidateDownloadPath("sound/misc/talk.wav"));
    CHECK(QW_ValidateDownloadPath("progs/player.mdl"));
    CHECK(!QW_ValidateDownloadPath("../id1/pak0.pak"));
    CHECK(!QW_ValidateDownloadPath("maps/../server.cfg"));
    CHECK(!QW_ValidateDownloadPath("qwprogs.dat"));
    CHECK(!QW_ValidateDownloadPath("maps/evil.dll"));
    CHECK(!QW_ValidateDownloadPath("maps/evil.exe"));
    CHECK(!QW_ValidateDownloadPath("/etc/passwd"));
    CHECK(!QW_ValidateDownloadPath("C:/Windows/win.ini"));
    CHECK(!QW_ValidateDownloadPath(""));
    return 0;
}

/* =========================================================================
 * Test 9: FTE/MVD serverdata protocol extension tags & QW master reply parser
 * ========================================================================= */

static int test_qw_fte_extensions_and_master_reply(void)
{
    byte buf[128];
    sizebuf_t sb;
    int proto = 0;
    uint32_t fte1 = 0, fte2 = 0, mvd1 = 0;

    /* 1. Vanilla Protocol 28 */
    SZ_Init(&sb, buf, sizeof(buf), "qw_proto_vanilla");
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION);
    CHECK(QW_ParseServerDataProtocol(&sb, &proto, &fte1, &fte2, &mvd1));
    CHECK(proto == QW_PROTOCOL_VERSION && fte1 == 0 && fte2 == 0 && mvd1 == 0);

    /* 2. Combined FTEX + FTE2 + MVD1 + Protocol 28 */
    SZ_Init(&sb, buf, sizeof(buf), "qw_proto_fte");
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION_FTE1);
    SZ_WriteLong(&sb, 0x00001023);
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION_FTE2);
    SZ_WriteLong(&sb, 0x00000042);
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION_MVD1);
    SZ_WriteLong(&sb, 0x00000007);
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION);
    CHECK(QW_ParseServerDataProtocol(&sb, &proto, &fte1, &fte2, &mvd1));
    CHECK(proto == QW_PROTOCOL_VERSION);
    CHECK(fte1 == 0x00001023u && fte2 == 0x00000042u && mvd1 == 0x00000007u);

    /* 3. Non-28 protocol: parses proto=15 cleanly (caller validates == 28) */
    SZ_Init(&sb, buf, sizeof(buf), "qw_proto_other");
    SZ_WriteLong(&sb, 15);
    CHECK(QW_ParseServerDataProtocol(&sb, &proto, &fte1, &fte2, &mvd1));
    CHECK(proto == 15 && fte1 == 0 && fte2 == 0 && mvd1 == 0);

    /* 4. Malformed: truncated FTE tag without mask */
    SZ_Init(&sb, buf, sizeof(buf), "qw_proto_trunc");
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION_FTE1);
    CHECK(!QW_ParseServerDataProtocol(&sb, &proto, &fte1, &fte2, &mvd1));

    /* 5. Malformed: >8 consecutive FTE tags */
    SZ_Init(&sb, buf, sizeof(buf), "qw_proto_flood");
    for (int i = 0; i < 9; i++) {
        SZ_WriteLong(&sb, QW_PROTOCOL_VERSION_FTE1);
        SZ_WriteLong(&sb, 0);
    }
    SZ_WriteLong(&sb, QW_PROTOCOL_VERSION);
    CHECK(!QW_ParseServerDataProtocol(&sb, &proto, &fte1, &fte2, &mvd1));

    /* 6. Valid QW master server binary reply (\xff\xff\xff\xffd\n + 6-byte tuples) */
    const byte master_pkt[] = {
        0xff, 0xff, 0xff, 0xff, 'd', '\n',
        127, 0, 0, 1, 0x6b, 0x6c,        /* 127.0.0.1:27500 */
        0, 0, 0, 0, 0x6b, 0x6d,          /* 0.0.0.0 skipped */
        192, 168, 1, 42, 0x6b, 0x6d,     /* 192.168.1.42:27501 */
        10, 0, 0                         /* trailing partial tuple ignored */
    };
    qw_master_server_t servers[4];
    int n = QW_SList_ParseMasterReply(master_pkt, sizeof(master_pkt), servers, 4);
    CHECK(n == 2);
    CHECK(servers[0].ip[0] == 127 && servers[0].ip[1] == 0 && servers[0].ip[2] == 0 && servers[0].ip[3] == 1);
    CHECK(servers[0].port == 27500);
    CHECK(servers[1].ip[0] == 192 && servers[1].ip[1] == 168 && servers[1].ip[2] == 1 && servers[1].ip[3] == 42);
    CHECK(servers[1].port == 27501);

    /* 7. max_out cap and malformed header */
    CHECK(QW_SList_ParseMasterReply(master_pkt, sizeof(master_pkt), servers, 1) == 1);
    const byte bad_hdr[] = { 0xff, 0xff, 0xff, 0xff, 'c', '\n', 127, 0, 0, 1, 0x6b, 0x6c };
    CHECK(QW_SList_ParseMasterReply(bad_hdr, sizeof(bad_hdr), servers, 4) < 0);
    CHECK(QW_SList_ParseMasterReply(master_pkt, 5, servers, 4) < 0);
    return 0;
}

static int test_q1_area_solid_edicts_query(void)
{
    /* Allocate minimal edict table and link solid, distant, trigger, and freed edicts */
    q1_pr.edict_size = (int)sizeof(q1_edict_t);
    q1_sv.max_edicts = 16;
    q1_sv.num_edicts = 6;
    q1_sv.worldmodel = NULL;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);

    Q1_SV_ClearWorld();

    /* Edict 1: nearby SOLID_BBOX at (32, 32, 0) */
    q1_edict_t *e1 = Q1_EDICT_NUM(1);
    e1->v.solid = Q1_SOLID_BBOX;
    VectorSet(e1->v.origin, 32.0f, 32.0f, 0.0f);
    VectorSet(e1->v.mins, -16.0f, -16.0f, -24.0f);
    VectorSet(e1->v.maxs,  16.0f,  16.0f,  32.0f);
    Q1_SV_LinkEdict(e1, false);

    /* Edict 2: nearby SOLID_BSP straddling origin */
    q1_edict_t *e2 = Q1_EDICT_NUM(2);
    e2->v.solid = Q1_SOLID_BSP;
    VectorSet(e2->v.origin, -40.0f, 10.0f, 0.0f);
    VectorSet(e2->v.mins, -32.0f, -32.0f, -32.0f);
    VectorSet(e2->v.maxs,  32.0f,  32.0f,  32.0f);
    Q1_SV_LinkEdict(e2, false);

    /* Edict 3: distant SOLID_BBOX at (2000, 2000, 0) — outside query box */
    q1_edict_t *e3 = Q1_EDICT_NUM(3);
    e3->v.solid = Q1_SOLID_BBOX;
    VectorSet(e3->v.origin, 2000.0f, 2000.0f, 0.0f);
    VectorSet(e3->v.mins, -16.0f, -16.0f, -16.0f);
    VectorSet(e3->v.maxs,  16.0f,  16.0f,  16.0f);
    Q1_SV_LinkEdict(e3, false);

    /* Edict 4: nearby SOLID_TRIGGER — must NOT appear in solid query */
    q1_edict_t *e4 = Q1_EDICT_NUM(4);
    e4->v.solid = Q1_SOLID_TRIGGER;
    VectorSet(e4->v.origin, 0.0f, 0.0f, 0.0f);
    VectorSet(e4->v.mins, -32.0f, -32.0f, -32.0f);
    VectorSet(e4->v.maxs,  32.0f,  32.0f,  32.0f);
    Q1_SV_LinkEdict(e4, false);

    /* Edict 5: linked then freed — must NOT appear */
    q1_edict_t *e5 = Q1_EDICT_NUM(5);
    e5->v.solid = Q1_SOLID_SLIDEBOX;
    VectorSet(e5->v.origin, 10.0f, 10.0f, 0.0f);
    VectorSet(e5->v.mins, -16.0f, -16.0f, -16.0f);
    VectorSet(e5->v.maxs,  16.0f,  16.0f,  16.0f);
    Q1_SV_LinkEdict(e5, false);
    e5->free = true;

    vec3_t qmin = { -256.0f, -256.0f, -256.0f };
    vec3_t qmax = {  256.0f,  256.0f,  256.0f };
    q1_edict_t *hits[16];
    int nhits = Q1_SV_AreaSolidEdicts(qmin, qmax, hits, 16);
    CHECK(nhits == 2);
    bool got1 = false, got2 = false;
    for (int i = 0; i < nhits; i++) {
        if (hits[i] == e1) got1 = true;
        if (hits[i] == e2) got2 = true;
        CHECK(hits[i] != e3 && hits[i] != e4 && hits[i] != e5);
    }
    CHECK(got1 && got2);

    /* Maxcount cap respected */
    CHECK(Q1_SV_AreaSolidEdicts(qmin, qmax, hits, 1) == 1);

    /* Distant query finds only e3 */
    vec3_t fmin = { 1900.0f, 1900.0f, -100.0f };
    vec3_t fmax = { 2100.0f, 2100.0f,  100.0f };
    nhits = Q1_SV_AreaSolidEdicts(fmin, fmax, hits, 16);
    CHECK(nhits == 1 && hits[0] == e3);

    Z_Free(q1_sv.edicts);
    q1_sv.edicts = NULL;
    q1_sv.num_edicts = 0;
    q1_sv.max_edicts = 0;
    return 0;
}

static int test_round7_qw_pmove_nudge_quantization(void)
{
    static cplane_t floor_plane;
    static q1_clipnode_t floor_node;
    static bsp_t fake_bsp;
    static q1_bsp_data_t fake_q1;
    static q1_submodel_t fake_sub;

    memset(&floor_plane, 0, sizeof(floor_plane));
    floor_plane.type = 2;
    floor_plane.normal[2] = 1.0f;
    floor_plane.dist = 0.0f;

    floor_node.planenum = 0;
    floor_node.children[0] = Q1_CONTENTS_EMPTY;
    floor_node.children[1] = Q1_CONTENTS_SOLID;

    memset(&fake_sub, 0, sizeof(fake_sub));
    fake_sub.hulls[0].clipnodes = &floor_node;
    fake_sub.hulls[0].planes = &floor_plane;
    fake_sub.hulls[0].firstclipnode = 0;
    fake_sub.hulls[0].lastclipnode = 0;
    fake_sub.hulls[1] = fake_sub.hulls[0];

    memset(&fake_q1, 0, sizeof(fake_q1));
    fake_q1.num_submodels = 1;
    fake_q1.submodels = &fake_sub;

    memset(&fake_bsp, 0, sizeof(fake_bsp));
    fake_bsp.q1_data = &fake_q1;

    qw_movevars_t mv;
    QW_Pmove_DefaultMovevars(&mv);
    mv.gravity = 0.0f;

    /* Unquantized fractional origin must be quantized to 1/8-unit grid by QW_PM_NudgePosition
     * (10.07 -> 10.0, -4.31 -> -4.25, 64.57 -> 64.5) instead of reverting to unquantized base. */
    qw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    VectorSet(pm.origin, 10.07f, -4.31f, 64.57f);
    pm.numphysent = 1;
    pm.physents[0].bsp = &fake_bsp;
    pm.physents[0].submodel = 0;
    pm.cmd.msec = 20;

    QW_PlayerMove(&pm, &mv);
    CHECK(fabsf(pm.origin[0] - 10.0f) < 1e-4f);
    CHECK(fabsf(pm.origin[1] - (-4.25f)) < 1e-4f);
    CHECK(fabsf(pm.origin[2] - 64.5f) < 1e-4f);
    return 0;
}

int main(void)
{
    if (test_block_sequence_crc() != 0) return 1;
    if (test_info_strings() != 0) return 1;
    if (test_usercmd_codecs() != 0) return 1;
    if (test_netchan_loopback() != 0) return 1;
    if (test_qw_pmove() != 0) return 1;
    if (test_bsp_qw_checksums() != 0) return 1;
    if (test_qw_progs_vm_and_builtins() != 0) return 1;
    if (test_demo_and_download_validation() != 0) return 1;
    if (test_qw_fte_extensions_and_master_reply() != 0) return 1;
    if (test_q1_area_solid_edicts_query() != 0) return 1;
    if (test_round7_qw_pmove_nudge_quantization() != 0) return 1;

    printf("qw_compat_tests: PASS (CRC, info, usercmd, netchan, pmove, BSP MD4 checksums, qwprogs VM/builtins, demos/downloads, FTE tags/master reply, area solid query verified)\n");
    return 0;
}
