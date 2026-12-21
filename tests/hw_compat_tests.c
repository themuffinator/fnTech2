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

#include "q1/hw_defs.h"
#include "q1/h2_defs.h"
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
 * Minimal standalone test harness stubs (HexenWorld mode enabled)
 * ========================================================================= */

static jmp_buf g_err_jmp;
static bool    g_expect_err;
static char    g_last_err[512];
static bool    g_is_hw = true;
static char    g_fs_game_str[64] = "hw";
static cvar_t  g_fs_game_cvar = { .name = "game", .string = g_fs_game_str };
cvar_t        *fs_game = &g_fs_game_cvar;
cvar_t        *developer = NULL;
char           fs_gamedir[MAX_OSPATH] = "";

#include "common/game_profile.h"

fntech2_profile_id_t Com_ActiveGameProfileId(void) { return g_is_hw ? FNTECH2_PROFILE_HEXENWORLD : FNTECH2_PROFILE_Q1; }
bool Com_GameIsHexen2(void)       { return false; }
bool Com_GameIsHexenWorld(void)   { return g_is_hw; }
bool Com_GameIsHexen2Family(void) { return g_is_hw; }
bool Com_GameIsQW(void)           { return false; }
bool Com_GameIsQ1(void)           { return false; }

q1_builtin_t qw_pr_builtins[1] = { NULL };
const int    qw_pr_numbuiltins = 1;
void QW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
void HW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }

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

/* Captured HexenWorld builtin observations for VM tests */
static int      g_bprint_level = -1;
static char     g_bprint_text[256];
static int      g_siege_team_ent = -1;
static int      g_siege_team_val = -1;
static int      g_siege_info_calls = 0;
static int      g_seed_val = 0;
static int      g_meid_counter = 1;
static byte     g_mcast_buf[256];
static sizebuf_t g_mcast_sb;
static int      g_mcast_to = -1;
static int      g_mcast_bytes = 0;

/* Minimal cvar/cmd/mem/fs stubs */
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
void Cbuf_InsertText(cmdbuf_t *buf, const char *text) { (void)buf; (void)text; }
bool Cmd_Exists(const char *cmd_name) { (void)cmd_name; return false; }
char *Cmd_AliasCommand(const char *name) { (void)name; return NULL; }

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

void Hunk_Begin(memhunk_t *hunk, size_t maxsize)
{
    memset(hunk, 0, sizeof(*hunk));
    hunk->maxsize = maxsize + 64;
    hunk->base = calloc(1, hunk->maxsize);
}
void *Hunk_TryAlloc(memhunk_t *hunk, size_t size, size_t align)
{
    if (!align) align = 16;
    size_t pos = (hunk->cursize + align - 1u) & ~(align - 1u);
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
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_last_err, sizeof(g_last_err), fmt, args);
    va_end(args);
    if (g_expect_err) {
        longjmp(g_err_jmp, 1);
    }
    fprintf(stderr, "UNEXPECTED Com_Error(%d): %s\n", (int)code, g_last_err);
    exit(1);
}

const char *Q_ErrorString(int error) { (void)error; return "err"; }
void Com_SetLastError(const char *msg) { (void)msg; }
int strnatcasecmp(const char *s1, const char *s2) { return Q_stricmp(s1, s2); }
unsigned Sys_Milliseconds(void) { return 1000u; }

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
int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path; (void)flags; (void)tag;
    if (buffer) *buffer = NULL;
    return Q_ERR(ENOENT);
}
int FS_WhichPack(const char *path, char *out, size_t out_size)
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
const char *FS_ServerGameDir(void) { return "hw"; }

/* Server hook stubs for hw_pr_cmds.c */
sizebuf_t *HW_SV_WriteDest(int dest) { (void)dest; return &g_mcast_sb; }
void HW_SV_Multicast(const vec3_t origin, int to)
{
    (void)origin;
    g_mcast_to = to;
    g_mcast_bytes = (int)g_mcast_sb.cursize;
    SZ_Clear(&g_mcast_sb);
}
void HW_SV_StartSound(q1_edict_t *e, int ch, const char *s, int v, float a) { (void)e;(void)ch;(void)s;(void)v;(void)a; }
void HW_SV_StopSound(q1_edict_t *e, int ch) { (void)e; (void)ch; }
void HW_SV_UpdateSoundPos(q1_edict_t *e, int ch) { (void)e; (void)ch; }
void HW_SV_BroadcastPrint(int level, const char *text)
{
    g_bprint_level = level;
    Q_strlcpy(g_bprint_text, text ? text : "", sizeof(g_bprint_text));
}
void HW_SV_ClientPrint(int slot, int level, const char *text) { (void)slot; (void)level; (void)text; }
void HW_SV_IndexedPrint(int slot, int level, int idx, bool bc) { (void)slot; (void)level; (void)idx; (void)bc; }
void HW_SV_NamePrint(int slot, int level, int name_slot, bool bc) { (void)slot; (void)level; (void)name_slot; (void)bc; }
void HW_SV_StuffCmd(int slot, const char *text) { (void)slot; (void)text; }
void HW_SV_CenterPrint(int slot, const char *text) { (void)slot; (void)text; }
void HW_SV_BroadcastCenterPrint(const char *text) { (void)text; }
void HW_SV_PlaqueDraw(int slot, int idx) { (void)slot; (void)idx; }
void HW_SV_ChangeLevel(const char *mapname) { (void)mapname; }
void HW_SV_SetSpawnParms(q1_edict_t *ent) { (void)ent; }
void HW_SV_LogFrag(q1_edict_t *k, q1_edict_t *v) { (void)k; (void)v; }
const char *HW_SV_InfoKey(q1_edict_t *ent, const char *key)
{
    (void)ent;
    if (key && !strcmp(key, "team")) return "defenders";
    return "";
}
void HW_SV_MakeStatic(q1_edict_t *ent) { (void)ent; }
void HW_SV_AmbientSound(const vec3_t pos, const char *s, float v, float a) { (void)pos;(void)s;(void)v;(void)a; }
void HW_SV_SetPlayerClass(q1_edict_t *ent, int pc) { (void)ent; (void)pc; }
void HW_SV_SetSiegeTeam(q1_edict_t *ent, int team)
{
    g_siege_team_ent = ent ? Q1_NUM_FOR_EDICT(ent) : -1;
    g_siege_team_val = team;
}
void HW_SV_UpdateSiegeInfo(void) { g_siege_info_calls++; }
void HW_SV_SendParticleExplosion(const vec3_t org, int col, int rad, int cnt) { (void)org;(void)col;(void)rad;(void)cnt; }
void HW_SV_SendParticle2(const vec3_t o, const vec3_t mn, const vec3_t mx, int c, int t, int n) { (void)o;(void)mn;(void)mx;(void)c;(void)t;(void)n; }
void HW_SV_SendParticle3(const vec3_t o, const vec3_t b, int c, int t, int n) { (void)o;(void)b;(void)c;(void)t;(void)n; }
void HW_SV_SendParticle4(const vec3_t o, float r, int c, int t, int n) { (void)o;(void)r;(void)c;(void)t;(void)n; }
void HW_SV_SendRainEffect(const vec3_t o, const vec3_t s, float x, float y, int c, int n) { (void)o;(void)s;(void)x;(void)y;(void)c;(void)n; }
void HW_SV_SetSeed(int seed) { g_seed_val = seed; }
float HW_SV_SeedRand(void) { g_seed_val = g_seed_val * 1103515245 + 12345; return 0.375f; }
int  HW_SV_GetMultiEffectId(void) { return g_meid_counter++; }
void HW_SV_StartEffectFromMulticast(void) { SZ_Clear(&g_mcast_sb); }
void HW_SV_EndEffect(int idx) { (void)idx; }
void HW_SV_TurnEffect(int idx, const vec3_t p, const vec3_t v) { (void)idx;(void)p;(void)v; }
void HW_SV_UpdateEffect(int idx, int t, int f, const vec3_t p, const vec3_t v) { (void)idx;(void)t;(void)f;(void)p;(void)v; }
void HW_SV_MultiEffect(void) { SZ_Clear(&g_mcast_sb); }

/* Core Q1 server stubs needed by q1_pr_cmds.c / h2_pr_cmds.c */
int  Q1_SV_ModelIndex(const char *name) { (void)name; return 1; }
int  Q1_SV_SoundIndex(const char *name) { (void)name; return 1; }
void Q1_SV_StartSound(q1_edict_t *e, int ch, const char *s, int v, float a) { (void)e;(void)ch;(void)s;(void)v;(void)a; }
void Q1_SV_StartParticle(const vec3_t o, const vec3_t d, int c, int n) { (void)o;(void)d;(void)c;(void)n; }
void Q1_SV_BroadcastPrintf(const char *fmt, ...) { (void)fmt; }
void Q1_SV_ClientPrintf(const char *fmt, ...) { (void)fmt; }
sizebuf_t *Q1_SV_SignonWriteBuf(size_t needed) { (void)needed; return &g_mcast_sb; }
void Q1_SV_DropClient(bool crash) { (void)crash; }
void Q1_SV_SaveSpawnparms(void) {}
bool Q1_SV_SpawnServer(const char *m) { (void)m; return false; }
void Q1_SV_ExecuteClientStringCmdDefault(const char *s) { (void)s; }
const bsp_t *Q1_SV_GetEntityBspModel(const q1_edict_t *ent, int *out_submodel)
{ (void)ent; if (out_submodel) *out_submodel = 0; return NULL; }
void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out) { if (out) memset(out, 0, sizeof(*out)); }
void Q1_NET_GetPlayerInfoCallback(int p, char *n, size_t nc, int *c, int *f, int *t, char *a, size_t ac, bool *found)
{ (void)p;(void)n;(void)nc;(void)c;(void)f;(void)t;(void)a;(void)ac; if (found) *found = false; }

/* =========================================================================
 * Test 1: Raven Static Huffman Packet Compression & Malformed Input Guards
 * ========================================================================= */

static int test_huffman_codec(void)
{
    HW_Huff_Init();

    /* 1a. Typical OOB connect packet lossless round-trip */
    const char *oob = "\xff\xff\xff\xff" "connect 1 \"\\name\\Paladin\\playerclass\\1\\*cap\\c\"\n";
    int oob_len = (int)strlen(oob);
    byte enc[512], dec[512];
    int enc_len = 0, dec_len = 0;

    CHECK(HW_Huff_Encode((const byte *)oob, oob_len, enc, (int)sizeof(enc), &enc_len));
    CHECK(enc_len > 0 && enc_len <= oob_len + 1);
    CHECK(enc[0] <= 7 || enc[0] == 0xff);
    CHECK(HW_Huff_Decode(enc, enc_len, dec, (int)sizeof(dec), &dec_len));
    CHECK(dec_len == oob_len);
    CHECK(memcmp(dec, oob, (size_t)oob_len) == 0);

    /* 1a2. Realistic binary delta snapshot packet MUST compress strictly smaller */
    byte snap[96];
    memset(snap, 0, sizeof(snap));
    snap[0] = 0x01; snap[4] = 0x01; snap[8] = HW_SVC_PLAYERINFO;
    snap[9] = 0; snap[10] = 0x13; snap[11] = 0x00; snap[16] = HW_SVC_PACKETENTITIES;
    snap[17] = 0x22; snap[18] = 0x01; snap[24] = 0x04; snap[32] = 0x02;
    CHECK(HW_Huff_Encode(snap, (int)sizeof(snap), enc, (int)sizeof(enc), &enc_len));
    CHECK(enc_len > 0 && enc_len < (int)sizeof(snap));
    CHECK(enc[0] <= 7);
    CHECK(HW_Huff_Decode(enc, enc_len, dec, (int)sizeof(dec), &dec_len));
    CHECK(dec_len == (int)sizeof(snap) && memcmp(dec, snap, sizeof(snap)) == 0);

    /* 1b. All-zero delta snapshot packet (very high frequency of byte 0x00) */
    byte zeros[128];
    memset(zeros, 0, sizeof(zeros));
    CHECK(HW_Huff_Encode(zeros, (int)sizeof(zeros), enc, (int)sizeof(enc), &enc_len));
    CHECK(enc_len < 64);
    CHECK(HW_Huff_Decode(enc, enc_len, dec, (int)sizeof(dec), &dec_len));
    CHECK(dec_len == (int)sizeof(zeros));
    CHECK(memcmp(dec, zeros, sizeof(zeros)) == 0);

    /* 1c. Full 256-byte alphabet round-trip */
    byte allbytes[256];
    for (int i = 0; i < 256; i++) allbytes[i] = (byte)i;
    CHECK(HW_Huff_Encode(allbytes, 256, enc, (int)sizeof(enc), &enc_len));
    CHECK(HW_Huff_Decode(enc, enc_len, dec, (int)sizeof(dec), &dec_len));
    CHECK(dec_len == 256);
    CHECK(memcmp(dec, allbytes, 256) == 0);

    /* 1d. Uncompressed 0xff escape path (rare symbols that expand > original) */
    byte rare[16];
    for (int i = 0; i < 16; i++) rare[i] = (byte)(180 + i);
    CHECK(HW_Huff_Encode(rare, 16, enc, (int)sizeof(enc), &enc_len));
    CHECK(HW_Huff_Decode(enc, enc_len, dec, (int)sizeof(dec), &dec_len));
    CHECK(dec_len == 16 && memcmp(dec, rare, 16) == 0);

    /* Explicit 0xff escape frame decode */
    byte raw_escape[5] = { 0xff, 'H', 'W', '2', '6' };
    CHECK(HW_Huff_Decode(raw_escape, 5, dec, (int)sizeof(dec), &dec_len));
    CHECK(dec_len == 4 && memcmp(dec, "HW26", 4) == 0);

    /* 1e. Malformed / hostile inputs must fail cleanly without overflow */
    byte bad_pad[4] = { 8, 0xaa, 0xbb, 0xcc }; /* pad_bits > 7 and != 0xff */
    CHECK(!HW_Huff_Decode(bad_pad, 4, dec, (int)sizeof(dec), &dec_len));
    byte bad_pad2[4] = { 42, 0x00, 0x00, 0x00 };
    CHECK(!HW_Huff_Decode(bad_pad2, 4, dec, (int)sizeof(dec), &dec_len));
    CHECK(!HW_Huff_Decode(enc, 0, dec, (int)sizeof(dec), &dec_len));
    CHECK(!HW_Huff_Decode(enc, enc_len, dec, 2, &dec_len)); /* output buffer too small */
    return 0;
}

/* =========================================================================
 * Test 2: HexenWorld Usercmd (Char*4 + light_level) & 28-byte .qwd Codec
 * ========================================================================= */

static int test_usercmd_and_missiles(void)
{
    hw_usercmd_t in, out;
    memset(&in, 0, sizeof(in));
    in.msec        = 14;
    in.angles[0]   = 15.0f;
    in.angles[1]   = 135.0f;
    in.angles[2]   = -2.0f;
    in.forwardmove = 200;   /* multiple of 4 -> exact Char*4 round-trip */
    in.sidemove    = -160;
    in.upmove      = 80;
    in.buttons     = 5;     /* attack (1) + crouch (4) */
    in.impulse     = 22;
    in.light_level = 197;

    byte buf[64];
    sizebuf_t sb;
    SZ_InitWrite(&sb, buf, sizeof(buf));
    HW_MSG_WriteUsercmd(&sb, &in, false);
    HW_MSG_WriteUsercmd(&sb, &in, true);

    sb.readcount = 0;
    HW_MSG_ReadUsercmd(&sb, &out, false);
    CHECK(out.msec == 14);
    CHECK(out.forwardmove == 200 && out.sidemove == -160 && out.upmove == 80);
    CHECK(out.buttons == 5 && out.impulse == 22 && out.light_level == 0);
    CHECK_NEAR(out.angles[0], 15.0f, 0.02f);
    CHECK_NEAR(out.angles[1], 135.0f, 0.02f);

    HW_MSG_ReadUsercmd(&sb, &out, true);
    CHECK(out.light_level == 197);
    CHECK(out.forwardmove == 200 && out.sidemove == -160 && out.upmove == 80);
    CHECK(out.buttons == 5 && out.impulse == 22);

    /* 28-byte .qwd demo usercmd layout */
    byte raw_demo[HW_DEMO_USERCMD_BYTES];
    HW_WriteDemoUsercmd(raw_demo, &in);
    hw_usercmd_t demo_out;
    HW_ReadDemoUsercmd(raw_demo, &demo_out);
    CHECK(demo_out.msec == 14);
    CHECK_NEAR(demo_out.angles[0], 15.0f, 1e-4f);
    CHECK_NEAR(demo_out.angles[1], 135.0f, 1e-4f);
    CHECK_NEAR(demo_out.angles[2], -2.0f, 1e-4f);
    CHECK(demo_out.forwardmove == 200 && demo_out.sidemove == -160 && demo_out.upmove == 80);
    CHECK(demo_out.buttons == 5 && demo_out.impulse == 22 && demo_out.light_level == 197);

    /* 40-bit svc_packmissile round-trip (2-unit precision over [-4096, 4094]) */
    vec3_t morg = { -512.0f, 1024.0f, 180.0f };
    byte mbits[5];
    HW_PackMissileBits(morg, 2, mbits);
    vec3_t munp;
    int mtype = 0;
    HW_UnpackMissileBits(mbits, munp, &mtype);
    CHECK(mtype == 2);
    CHECK_NEAR(munp[0], -512.0f, 2.0f);
    CHECK_NEAR(munp[1], 1024.0f, 2.0f);
    CHECK_NEAR(munp[2], 180.0f, 2.0f);
    return 0;
}

/* =========================================================================
 * Test 3: 8-Byte Netchan + Huffman-Framed Loopback Transport & Drop Recovery
 * ========================================================================= */

static int test_netchan_loopback(void)
{
    HW_NET_Init();
    HW_NET_ClearLoopback();

    qw_netadr_t lo;
    memset(&lo, 0, sizeof(lo));
    lo.type = QW_NA_LOOPBACK;

    /* 3a. Connectionless OOB packet over Huffman loopback */
    HW_Netchan_OutOfBandPrint(QW_NS_CLIENT, &lo, "connect 1 \"\\name\\SiegeTester\"\n");
    byte rx_buf[HW_MAX_MSGLEN];
    sizebuf_t rx;
    qw_netadr_t from;
    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    CHECK(HW_NET_GetPacket(QW_NS_SERVER, &from, &rx));
    CHECK(from.type == QW_NA_LOOPBACK);
    CHECK(rx.cursize > 12 && (int32_t)RL32(rx.data) == -1);
    CHECK(strstr((const char *)rx.data + 4, "SiegeTester") != NULL);

    /* 3b. Connected 8-byte netchan (no qport) reliable delivery + drop detection */
    hw_netchan_t cl, sv;
    HW_Netchan_Setup(QW_NS_CLIENT, &cl, &lo);
    HW_Netchan_Setup(QW_NS_SERVER, &sv, &lo);

    SZ_WriteByte(&cl.message, HW_CLC_STRINGCMD);
    SZ_WriteString(&cl.message, "new");
    HW_Netchan_Transmit(&cl, 0, NULL, 1.0);

    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    CHECK(HW_NET_GetPacket(QW_NS_SERVER, &from, &rx));
    CHECK(HW_Netchan_Process(&sv, &rx, 1.01));
    CHECK(sv.dropped == 0);
    CHECK(SZ_ReadByte(&rx) == HW_CLC_STRINGCMD);
    char cmd[32];
    Q1_MSG_ReadString(&rx, cmd, sizeof(cmd));
    CHECK(strcmp(cmd, "new") == 0);

    /* Simulate a dropped packet (seq 2 lost, seq 3 arrives) */
    byte unrec[4] = { HW_CLC_NOP };
    HW_Netchan_Transmit(&cl, 1, unrec, 1.02); /* seq 2 */
    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    CHECK(HW_NET_GetPacket(QW_NS_SERVER, &from, &rx)); /* discard seq 2 */

    HW_Netchan_Transmit(&cl, 1, unrec, 1.04); /* seq 3 */
    SZ_InitWrite(&rx, rx_buf, sizeof(rx_buf));
    CHECK(HW_NET_GetPacket(QW_NS_SERVER, &from, &rx));
    CHECK(HW_Netchan_Process(&sv, &rx, 1.05));
    CHECK(sv.dropped == 1);

    HW_NET_Shutdown();
    return 0;
}

/* =========================================================================
 * Test 4: 6-Hull HW_PlayerMove (Standing vs Crouched Ceiling & Hasted Scale)
 * ========================================================================= */

static int test_hw_pmove_6hull(void)
{
    /* Build a minimal 8-hull Hexen II BSP29 with:
     *   Hull 1 (standing, clip_mins.z=-24): floor at Z=-24 (feet Z=0), low ceiling at Z=16 (feet Z=40 -> blocked if standing!)
     *   Hull 3 (crouched, clip_mins.z=-12): floor at Z=-12 (feet Z=0), ceiling at Z=48 (feet Z=60 -> plenty of clearance!)
     * Plus open space around X/Y so walking forward works cleanly.
     */
    byte bsp_buf[8192];
    memset(bsp_buf, 0, sizeof(bsp_buf));

    /* 4 planes:
     *   0: normal=(0,0,1), dist=-24 (standing floor: feet Z >= 0)
     *   1: normal=(0,0,1), dist=-12 (crouched floor: feet Z >= 0)
     *   2: normal=(0,0,1), dist=40  (standing ceiling: open below Z=40)
     *   3: normal=(1,0,0), dist=40  (step wall in standing hull only -> blocks X > 40 standing, open crouched!)
     */
    byte planes[4 * 20];
    memset(planes, 0, sizeof(planes));
    float vals[4][4] = {
        { 0.0f, 0.0f, 1.0f,  24.0f },
        { 0.0f, 0.0f, 1.0f,  12.0f },
        { 0.0f, 0.0f, 1.0f,  40.0f },
        { 1.0f, 0.0f, 0.0f,  40.0f },
    };
    int ptypes[4] = { 2, 2, 2, 0 };
    for (int i = 0; i < 4; i++) {
        for (int c = 0; c < 4; c++) {
            uint32_t u = 0;
            memcpy(&u, &vals[i][c], 4);
            WL32(planes + i * 20 + c * 4, u);
        }
        WL32(planes + i * 20 + 16, (uint32_t)ptypes[i]);
    }

    /* Clipnodes (8 bytes each: int32 planenum, int16 children[2]):
     *   Standing tree (headnode[1] = 0):
     *     cn 0: plane 0 (z=+24 -> world floor z=0): front -> cn 1, back -> SOLID (-2)
     *     cn 1: plane 3 (x=40):  front -> SOLID (-2) [low doorway blocks standing!], back -> EMPTY (-1)
     *   Crouched tree (headnode[3] = 2):
     *     cn 2: plane 1 (z=+12 -> world floor z=0): front -> EMPTY (-1) [crouched passes straight under doorway!], back -> SOLID (-2)
     */
    byte clipnodes[3 * 8];
    memset(clipnodes, 0, sizeof(clipnodes));
    WL32(clipnodes + 0, 0);  WL16(clipnodes + 4, 1);              WL16(clipnodes + 6, (uint16_t)-2);
    WL32(clipnodes + 8, 3);  WL16(clipnodes + 12, (uint16_t)-2);  WL16(clipnodes + 14, (uint16_t)-1);
    WL32(clipnodes + 16, 1); WL16(clipnodes + 20, (uint16_t)-1);  WL16(clipnodes + 22, (uint16_t)-2);

    /* Minimal valid node + 2 leafs + 80-byte Hexen II dmodel_t */
    byte node[24];
    memset(node, 0, sizeof(node));
    WL32(node + 0, 0);
    WL16(node + 4, (uint16_t)-2); /* leaf 1 = EMPTY */
    WL16(node + 6, (uint16_t)-1); /* leaf 0 = SOLID */

    byte leafs[2 * 28];
    memset(leafs, 0, sizeof(leafs));
    WL32(leafs + 0, (uint32_t)-2);  WL32(leafs + 4, (uint32_t)-1);
    WL32(leafs + 28, (uint32_t)-1); WL32(leafs + 32, (uint32_t)-1);

    byte vert[12] = { 0 };
    byte model[H2_DMODEL_DISK_SIZE];
    memset(model, 0, sizeof(model));
    /* headnode[0..7] at offset 36..67 (32 bytes) */
    WL32(model + 36 + 0 * 4, 0); /* hull 0 */
    WL32(model + 36 + 1 * 4, 0); /* hull 1 = standing */
    WL32(model + 36 + 3 * 4, 2); /* hull 3 = crouched */
    WL32(model + 76, 1);         /* numfaces > 0 to assert 80-byte H2 model */

    const char *ents = "{\"classname\" \"worldspawn\"}\n";
    WL32(bsp_buf, Q1_BSPVERSION);
    uint32_t cursor = 4 + Q1_HEADER_LUMPS * 8;
    uint32_t ofs[Q1_HEADER_LUMPS] = { 0 };
    uint32_t len[Q1_HEADER_LUMPS] = { 0 };
    #define ADD_LUMP(id, src, sz) do { \
        ofs[id] = cursor; len[id] = (uint32_t)(sz); \
        memcpy(bsp_buf + cursor, src, sz); \
        cursor = (cursor + (uint32_t)(sz) + 3u) & ~3u; \
    } while (0)
    ADD_LUMP(Q1_LUMP_ENTITIES, ents, strlen(ents) + 1u);
    ADD_LUMP(Q1_LUMP_PLANES, planes, sizeof(planes));
    ADD_LUMP(Q1_LUMP_VERTEXES, vert, sizeof(vert));
    ADD_LUMP(Q1_LUMP_NODES, node, sizeof(node));
    ADD_LUMP(Q1_LUMP_CLIPNODES, clipnodes, sizeof(clipnodes));
    ADD_LUMP(Q1_LUMP_LEAFS, leafs, sizeof(leafs));
    ADD_LUMP(Q1_LUMP_MODELS, model, sizeof(model));
    #undef ADD_LUMP

    for (int i = 0; i < Q1_HEADER_LUMPS; i++) {
        WL32(bsp_buf + 4 + i * 8, ofs[i]);
        WL32(bsp_buf + 4 + i * 8 + 4, len[i]);
    }

    bsp_t *bsp = NULL;
    CHECK(BSP_LoadQ1("maps/hw_pmove_test.bsp", bsp_buf, cursor, &bsp) == Q_ERR_SUCCESS);
    CHECK(bsp != NULL && bsp->q1_data != NULL && bsp->q1_data->is_hexen2);

    qw_movevars_t mv;
    HW_Pmove_DefaultMovevars(&mv);

    /* 4a. Standing walk toward X=40 doorway -> stopped at X <= 40 */
    hw_playermove_t pm;
    memset(&pm, 0, sizeof(pm));
    VectorSet(pm.origin, 10.0f, 0.0f, 1.0f);
    pm.movetype = Q1_MOVETYPE_WALK;
    pm.hasted = 1.0f;
    pm.crouched = false;
    pm.numphysent = 1;
    pm.physents[0].bsp = bsp;
    pm.physents[0].submodel = 0;
    pm.cmd.msec = 50;
    pm.cmd.forwardmove = 320;
    for (int step = 0; step < 15; step++) {
        HW_PlayerMove(&pm, &mv);
    }
    CHECK(pm.origin[0] <= 40.5f);
    CHECK(pm.onground != -1);

    /* 4b. Crouched walk (hull 3) passes right through X=40 doorway! */
    float start_x = pm.origin[0];
    pm.crouched = true;
    for (int step = 0; step < 15; step++) {
        HW_PlayerMove(&pm, &mv);
    }
    CHECK(pm.origin[0] > start_x + 40.0f);

    /* 4c. Hasted multiplier accelerates horizontal speed */
    hw_playermove_t pm_norm, pm_haste;
    memset(&pm_norm, 0, sizeof(pm_norm));
    VectorSet(pm_norm.origin, -100.0f, 0.0f, 0.1f);
    pm_norm.movetype = Q1_MOVETYPE_WALK;
    pm_norm.crouched = true;
    pm_norm.hasted = 1.0f;
    pm_norm.numphysent = 1;
    pm_norm.physents[0].bsp = bsp;
    pm_norm.cmd.msec = 50;
    pm_norm.cmd.forwardmove = 320;

    pm_haste = pm_norm;
    pm_haste.hasted = 1.6f;
    for (int step = 0; step < 10; step++) {
        HW_PlayerMove(&pm_norm, &mv);
        HW_PlayerMove(&pm_haste, &mv);
    }
    CHECK(pm_haste.origin[0] > pm_norm.origin[0] + 15.0f);

    /* 4d. MOVETYPE_NONE stays frozen; spectator flies smoothly along cmd.angles on first tick */
    hw_playermove_t pm_none = pm_norm;
    pm_none.movetype = Q1_MOVETYPE_NONE;
    vec3_t frozen_org;
    VectorCopy(pm_none.origin, frozen_org);
    HW_PlayerMove(&pm_none, &mv);
    CHECK_NEAR(pm_none.origin[0], frozen_org[0], 1e-4f);

    {
        hw_playermove_t pm_spec_turn;
        memset(&pm_spec_turn, 0, sizeof(pm_spec_turn));
        pm_spec_turn.spectator = true;
        pm_spec_turn.movetype = Q1_MOVETYPE_NOCLIP;
        pm_spec_turn.hasted = 1.0f;
        VectorSet(pm_spec_turn.angles, 0.0f, 0.0f, 0.0f);      /* stale previous yaw = 0 (+X) */
        VectorSet(pm_spec_turn.cmd.angles, 0.0f, 90.0f, 0.0f); /* command turns to yaw = 90 (+Y) */
        pm_spec_turn.cmd.msec = 50;
        pm_spec_turn.cmd.forwardmove = 320;
        HW_PlayerMove(&pm_spec_turn, &mv);
        CHECK_NEAR(pm_spec_turn.angles[YAW], 90.0f, 1e-3f);
        CHECK(pm_spec_turn.origin[1] > 1.0f);
        CHECK(fabsf(pm_spec_turn.origin[0]) < 1e-3f);
    }
    CHECK_NEAR(pm_none.origin[2], frozen_org[2], 1e-4f);

    hw_playermove_t pm_spec;
    memset(&pm_spec, 0, sizeof(pm_spec));
    pm_spec.spectator = true;
    pm_spec.movetype = Q1_MOVETYPE_NOCLIP;
    pm_spec.cmd.msec = 50;
    pm_spec.cmd.forwardmove = 400;
    pm_spec.cmd.upmove = 200;
    HW_PlayerMove(&pm_spec, &mv);
    CHECK(pm_spec.origin[0] > 5.0f && pm_spec.origin[2] > 2.0f);

    Q1_BSP_FreeData(bsp->q1_data);
    Hunk_Free(&bsp->hunk);
    Z_Free(bsp);
    return 0;
}

/* =========================================================================
 * Test 5: Synthetic hwprogs.dat (CRC 25203) VM Load, Siege Globals & Builtins
 * ========================================================================= */

static int test_hw_progs_vm_and_builtins(void)
{
    byte buf[8192];
    memset(buf, 0, sizeof(buf));

    char strings[1024];
    size_t str_len = 1;
    strings[0] = '\0';

    int32_t s_health, s_siege_team, s_wpn_sound, s_playerclass;
    int32_t s_self, s_time, s_dmMode, s_defLosses, s_attLosses;
    int32_t s_valstr, s_msg, s_entry_fn, s_smite_fn;
    int32_t s_b_stof, s_b_bprint, s_b_setseed, s_b_seedrand, s_b_getmeid, s_b_siegeteam, s_b_siegeinfo;

    #define PUSH_STR(dst, lit) do { \
        dst = (int32_t)str_len; \
        size_t _l = strlen(lit) + 1u; \
        memcpy(strings + str_len, lit, _l); \
        str_len += _l; \
    } while (0)

    PUSH_STR(s_health,      "health");
    PUSH_STR(s_siege_team,  "siege_team");
    PUSH_STR(s_wpn_sound,   "wpn_sound");
    PUSH_STR(s_playerclass, "playerclass");
    PUSH_STR(s_self,        "self");
    PUSH_STR(s_time,        "time");
    PUSH_STR(s_dmMode,      "dmMode");
    PUSH_STR(s_defLosses,   "defLosses");
    PUSH_STR(s_attLosses,   "attLosses");
    PUSH_STR(s_valstr,      "19.75");
    PUSH_STR(s_msg,         "hw-siege-ok");
    PUSH_STR(s_entry_fn,    "hw_test_entry");
    PUSH_STR(s_smite_fn,    "SmitePlayer");
    PUSH_STR(s_b_stof,      "stof");
    PUSH_STR(s_b_bprint,    "bprint");
    PUSH_STR(s_b_setseed,   "setseed");
    PUSH_STR(s_b_seedrand,  "seedrand");
    PUSH_STR(s_b_getmeid,   "getmeid");
    PUSH_STR(s_b_siegeteam, "setsiegeteam");
    PUSH_STR(s_b_siegeinfo, "updateSiegeInfo");
    #undef PUSH_STR

    q1_ddef_t fdefs[4];
    memset(fdefs, 0, sizeof(fdefs));
    fdefs[0] = (q1_ddef_t){ Q1_EV_FLOAT,  6, s_health };
    fdefs[1] = (q1_ddef_t){ Q1_EV_FLOAT,  7, s_siege_team };
    fdefs[2] = (q1_ddef_t){ Q1_EV_FLOAT,  8, s_wpn_sound };
    fdefs[3] = (q1_ddef_t){ Q1_EV_FLOAT,  9, s_playerclass };

    float globals[64];
    memset(globals, 0, sizeof(globals));
    int32_t *gi = (int32_t *)globals;
    gi[33] = s_valstr;
    gi[34] = s_msg;
    globals[35] = (float)HW_PRINT_HIGH;
    globals[36] = 1337.0f;  /* seed */
    globals[37] = 2.0f;     /* siege team = attacker (2) */
    gi[40] = 1; /* stof (#101) */
    gi[41] = 2; /* bprint (#23) */
    gi[42] = 3; /* setseed (#105) */
    gi[43] = 4; /* seedrand (#106) */
    gi[44] = 5; /* getmeid (#108) */
    gi[45] = 6; /* setsiegeteam (#119) */
    gi[46] = 7; /* updateSiegeInfo (#120) */

    q1_ddef_t gdefs[5];
    memset(gdefs, 0, sizeof(gdefs));
    gdefs[0] = (q1_ddef_t){ Q1_EV_ENTITY, 28, s_self };
    gdefs[1] = (q1_ddef_t){ Q1_EV_FLOAT,  29, s_time };
    gdefs[2] = (q1_ddef_t){ Q1_EV_FLOAT,  30, s_dmMode };
    gdefs[3] = (q1_ddef_t){ Q1_EV_FLOAT,  31, s_defLosses };
    gdefs[4] = (q1_ddef_t){ Q1_EV_FLOAT,  32, s_attLosses };

    q1_dfunction_t funcs[10];
    memset(funcs, 0, sizeof(funcs));
    funcs[1] = (q1_dfunction_t){ -101, 0, 0, 0, s_b_stof,      0, 1, { 1 } };
    funcs[2] = (q1_dfunction_t){  -23, 0, 0, 0, s_b_bprint,    0, 2, { 1, 1 } };
    funcs[3] = (q1_dfunction_t){ -105, 0, 0, 0, s_b_setseed,   0, 1, { 1 } };
    funcs[4] = (q1_dfunction_t){ -106, 0, 0, 0, s_b_seedrand,  0, 0, { 0 } };
    funcs[5] = (q1_dfunction_t){ -108, 0, 0, 0, s_b_getmeid,   0, 0, { 0 } };
    funcs[6] = (q1_dfunction_t){ -119, 0, 0, 0, s_b_siegeteam, 0, 2, { 1, 1 } };
    funcs[7] = (q1_dfunction_t){ -120, 0, 0, 0, s_b_siegeinfo, 0, 0, { 0 } };
    funcs[8] = (q1_dfunction_t){    1, 56, 0, 0, s_smite_fn,   0, 0, { 0 } };
    funcs[9] = (q1_dfunction_t){    2, 56, 0, 0, s_entry_fn,   0, 0, { 0 } };

    q1_dstatement_t stmts[32];
    memset(stmts, 0, sizeof(stmts));
    int ns = 1;
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_DONE, 0, 0, 0 }; /* stmt 1: SmitePlayer */
    /* stmt 2: hw_test_entry (HexenC calling convention: CALL1/CALL2 pass b->PARM0, c->PARM1) */
    /* globals[48] = stof("19.75") */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL1, 40, 33, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, Q1_OFS_RETURN, 48, 0 };
    /* bprint(PRINT_HIGH, "hw-siege-ok") */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 41, 35, 34 };
    /* setseed(1337); globals[49] = seedrand() */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL1, 42, 36, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL0, 43, 0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, Q1_OFS_RETURN, 49, 0 };
    /* globals[50] = getmeid() */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL0, 44, 0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_STORE_F, Q1_OFS_RETURN, 50, 0 };
    /* setsiegeteam(self, 2); updateSiegeInfo() */
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL2, 45, 28, 37 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_CALL0, 46, 0, 0 };
    stmts[ns++] = (q1_dstatement_t){ Q1_OP_DONE, 0, 0, 0 };

    size_t cur = sizeof(q1_dprograms_t);
    q1_dprograms_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = Q1_PROG_VERSION;
    hdr.crc = (int32_t)HW_PROGS_V015_CRC; /* 25203 */
    hdr.entityfields = 16;

    hdr.ofs_statements = (int32_t)cur; hdr.numstatements = ns;
    memcpy(buf + cur, stmts, sizeof(stmts[0]) * (size_t)ns);
    cur += sizeof(stmts[0]) * (size_t)ns;

    hdr.ofs_globaldefs = (int32_t)cur; hdr.numglobaldefs = 5;
    memcpy(buf + cur, gdefs, sizeof(gdefs));
    cur += sizeof(gdefs);

    hdr.ofs_fielddefs = (int32_t)cur; hdr.numfielddefs = 4;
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

    SZ_InitWrite(&g_mcast_sb, g_mcast_buf, sizeof(g_mcast_buf));
    CHECK(Q1_PR_LoadProgsFromMemory(buf, cur));
    CHECK(q1_pr.is_hw);
    CHECK(q1_pr.is_hexen2);
    CHECK(!q1_pr.is_qw);
    CHECK(q1_pr.h2_g.dmMode == 30);
    CHECK(q1_pr.h2_g.defLosses == 31);
    CHECK(q1_pr.h2_g.attLosses == 32);
    CHECK(q1_pr.h2_g.fn_SmitePlayer == 8);
    CHECK(q1_pr.h2_f.siege_team >= 0);
    CHECK(q1_pr.h2_f.wpn_sound >= 0);
    CHECK(q1_pr.h2_f.playerclass >= 0);

    q1_sv.max_edicts = 16;
    q1_sv.num_edicts = 4;
    q1_sv.edicts = Z_Mallocz((size_t)q1_sv.max_edicts * (size_t)q1_pr.edict_size);

    q1_edict_t *player = Q1_EDICT_NUM(1);
    q1_pr.global_struct->self = Q1_EDICT_TO_PROG(player);
    q1_pr.global_struct->time = 5.0f;

    Q1_PR_ExecuteProgram(9);

    CHECK_NEAR(q1_pr.globals[48], 19.75f, 1e-4f);
    CHECK(g_bprint_level == HW_PRINT_HIGH && !strcmp(g_bprint_text, "hw-siege-ok"));
    CHECK_NEAR(q1_pr.globals[49], 0.375f, 1e-4f);
    CHECK_NEAR(q1_pr.globals[50], 1.0f, 1e-4f);
    CHECK(g_siege_team_ent == 1 && g_siege_team_val == 2);
    CHECK(g_siege_info_calls == 1);

    /* Post-load HexenWorld builtins #5 (lightstylestatic) and #48 (particle) must
     * route through HW_SV_WriteDest / HW_SV_Multicast without touching q1_svs.clients
     * or q1_sv.datagram (both NULL in HexenWorld server mode). */
    q1_sv.state = Q1_SS_ACTIVE;
    q1_svs.clients = NULL;
    q1_svs.maxclients = 8;
    memset(&q1_sv.datagram, 0, sizeof(q1_sv.datagram));

    SZ_Clear(&g_mcast_sb);
    Q1_G_FLOAT(Q1_OFS_PARM0) = 3.0f;
    Q1_G_FLOAT(Q1_OFS_PARM1) = 15.0f; /* 'a' + 15 = 'p' */
    q1_pr.active_builtins[5]();
    CHECK(strcmp(q1_sv.lightstyles[3], "p") == 0);
    CHECK(g_mcast_sb.cursize == 4u);
    CHECK(g_mcast_buf[0] == HW_SVC_LIGHTSTYLE && g_mcast_buf[1] == 3 &&
          g_mcast_buf[2] == 'p' && g_mcast_buf[3] == '\0');

    SZ_Clear(&g_mcast_sb);
    g_mcast_to = -1;
    g_mcast_bytes = 0;
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM0), 16.0f, 32.0f, 48.0f);
    VectorSet(Q1_G_VECTOR(Q1_OFS_PARM1), 1.0f, -2.0f, 0.5f);
    Q1_G_FLOAT(Q1_OFS_PARM2) = 240.0f; /* color */
    Q1_G_FLOAT(Q1_OFS_PARM3) = 12.0f;  /* count */
    q1_pr.active_builtins[48]();
    CHECK(g_mcast_to == QW_MULTICAST_PVS);
    CHECK(g_mcast_bytes == 12);
    CHECK(g_mcast_buf[0] == HW_SVC_PARTICLE);
    CHECK(g_mcast_buf[10] == 12 && g_mcast_buf[11] == 240);
    q1_sv.state = Q1_SS_LOADING;

    /* Verify all 5 official HexenWorld CRCs are recognized */
    const int official_crcs[5] = {
        (int)HW_PROGS_V015_CRC,
        (int)HW_PROGS_V014_CRC,
        (int)HW_PROGS_V012_CRC,
        (int)HW_PROGS_V011_CRC,
        (int)HW_PROGS_V009_CRC
    };
    for (int i = 0; i < 5; i++) {
        hdr.crc = official_crcs[i];
        memcpy(buf, &hdr, sizeof(hdr));
        CHECK(Q1_PR_LoadProgsFromMemory(buf, cur));
        CHECK(q1_pr.is_hw && q1_pr.is_hexen2);
        /* Round 6: v_factor (94), v_factorrange (95), and HexenWorld builtins 107..115
         * must have global-sync enabled so v_forward/self/other stay coherent. */
        CHECK(q1_pr.active_has_sync && q1_pr.active_builtin_sync != NULL);
        CHECK(q1_pr.active_builtin_sync[94] == 1);
        CHECK(q1_pr.active_builtin_sync[95] == 1);
        CHECK(q1_pr.active_builtin_sync[107] == 1);
        CHECK(q1_pr.active_builtin_sync[108] == 1);
        CHECK(q1_pr.active_builtin_sync[109] == 1);
        CHECK(q1_pr.active_builtin_sync[111] == 1);
        CHECK(q1_pr.active_builtin_sync[115] == 1);
    }

    Z_Freep(&q1_sv.edicts);
    Q1_PR_Shutdown();
    return 0;
}

/* =========================================================================
 * Test 6: HexenWorld .qwd Demo Frame Header Parsing & Rejection
 * ========================================================================= */

static int test_hw_demo_headers(void)
{
    byte hdr[5];
    float t = 12.5f;
    uint32_t tu = 0;
    memcpy(&tu, &t, 4);
    WL32(hdr, tu);
    hdr[4] = HW_DEM_READ;

    double out_t = 0.0;
    int out_type = -1;
    size_t hsz = 0;
    CHECK(HW_ParseDemoFrameHeader(hdr, 5, &out_t, &out_type, &hsz));
    CHECK_NEAR((float)out_t, 12.5f, 1e-4f);
    CHECK(out_type == HW_DEM_READ && hsz == 5u);

    hdr[4] = HW_DEM_CMD;
    CHECK(HW_ParseDemoFrameHeader(hdr, 5, &out_t, &out_type, &hsz) && out_type == HW_DEM_CMD);
    hdr[4] = HW_DEM_SET;
    CHECK(HW_ParseDemoFrameHeader(hdr, 5, &out_t, &out_type, &hsz) && out_type == HW_DEM_SET);

    /* Reject unknown type, truncated buffer, and NaN/Inf timestamps */
    hdr[4] = 9;
    CHECK(!HW_ParseDemoFrameHeader(hdr, 5, &out_t, &out_type, &hsz));
    hdr[4] = HW_DEM_READ;
    CHECK(!HW_ParseDemoFrameHeader(hdr, 4, &out_t, &out_type, &hsz));
    WL32(hdr, 0x7fc00000u); /* NaN */
    CHECK(!HW_ParseDemoFrameHeader(hdr, 5, &out_t, &out_type, &hsz));
    WL32(hdr, 0x7f800000u); /* +Inf */
    CHECK(!HW_ParseDemoFrameHeader(hdr, 5, &out_t, &out_type, &hsz));

    /* Class name table includes 6th HexenWorld Siege class: Dwarf */
    CHECK(!strcmp(H2_ClassName(1), "Paladin"));
    CHECK(!strcmp(H2_ClassName(5), "Demoness"));
    CHECK(!strcmp(H2_ClassName(6), "Dwarf"));
    return 0;
}

int main(void)
{
    if (test_huffman_codec() != 0) return 1;
    if (test_usercmd_and_missiles() != 0) return 1;
    if (test_netchan_loopback() != 0) return 1;
    if (test_hw_pmove_6hull() != 0) return 1;
    if (test_hw_progs_vm_and_builtins() != 0) return 1;
    if (test_hw_demo_headers() != 0) return 1;

    printf("hw_compat_tests: PASS (Huffman, usercmd/28B .qwd, packed missiles, netchan loopback, 6-hull pmove, hwprogs VM/Siege builtins, demo headers verified)\n");
    return 0;
}
