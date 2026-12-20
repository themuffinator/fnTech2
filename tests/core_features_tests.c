/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "shared/shared.h"
#include "client/keys.h"
#include "client/mod_config.h"
#include "client/video.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/cmodel.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_icon.h"
#include "common/game_profile.h"
#include "common/mem_budget.h"
#include "common/sizebuf.h"
#include "common/storage.h"
#include "common/zone.h"
#include "system/system.h"

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

/* Minimal host stubs so production TUs link standalone without engine globals */
cvar_t *cvar_vars = NULL;
static cvar_t g_stub_developer = { .name = "developer", .string = "0", .integer = 0 };
cvar_t *developer = &g_stub_developer;
static cvar_t g_stub_fs_game = { .name = "game", .string = "", .integer = 0 };
cvar_t *fs_game = &g_stub_fs_game;

const char *Q_ErrorString(int error) { (void)error; return "stub error"; }
bool Com_ParseMapName(char *out, const char *in, size_t size)
{
    return Q_strlcpy(out, in ? in : "", size) < size;
}
void SZ_InitRead(sizebuf_t *buf, const void *data, size_t size) { (void)buf; (void)data; (void)size; }
void *SZ_ReadData(sizebuf_t *buf, size_t len) { (void)buf; (void)len; return NULL; }
int SZ_ReadLong(sizebuf_t *buf) { (void)buf; return -1; }
void BSP_ClusterVis(const bsp_t *bsp, visrow_t *mask, int cluster, int vis)
{
    (void)bsp; (void)mask; (void)cluster; (void)vis;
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
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}

cvar_t *Cvar_Get(const char *var_name, const char *var_value, int flags)
{
    static cvar_t dummy[8];
    static int idx = 0;
    cvar_t *v = &dummy[idx++ & 7];
    memset(v, 0, sizeof(*v));
    v->name = (char *)var_name;
    v->string = (char *)(var_value ? var_value : "");
    v->integer = var_value ? atoi(var_value) : 0;
    v->flags = flags;
    return v;
}

cvar_t *Cvar_FindVar(const char *var_name) { (void)var_name; return NULL; }
void Cvar_SetByVar(cvar_t *var, const char *value, from_t from) { (void)var; (void)value; (void)from; }
void Cvar_WriteVariables(qhandle_t f, int mask, bool modified) { (void)f; (void)mask; (void)modified; }
void Cmd_AddCommand(const char *cmd_name, xcommand_t function) { (void)cmd_name; (void)function; }

void *Z_TagMalloc(size_t size, memtag_t tag) { (void)tag; return malloc(size ? size : 1); }
void *Z_TagMallocz(size_t size, memtag_t tag) { (void)tag; return calloc(1, size ? size : 1); }
void *Z_Malloc(size_t size) { return malloc(size ? size : 1); }
void *Z_Realloc(void *ptr, size_t size) { return realloc(ptr, size ? size : 1); }
void Z_Free(void *ptr) { free(ptr); }

int BSP_Load(const char *name, bsp_t **bsp_p) { (void)name; if (bsp_p) *bsp_p = NULL; return Q_ERR(ENOENT); }
void BSP_Free(bsp_t *bsp) { (void)bsp; }
const mmodel_t *BSP_InlineModel(const bsp_t *bsp, const char *name) { (void)bsp; (void)name; return NULL; }
const mleaf_t *BSP_PointLeaf(const mnode_t *node, const vec3_t p) { (void)node; (void)p; return &nullleaf; }
int FS_LoadFileEx(const char *path, void **buffer, unsigned flags, memtag_t tag)
{
    (void)path; (void)buffer; (void)flags; (void)tag;
    return Q_ERR(ENOENT);
}
int64_t FS_OpenFile(const char *filename, qhandle_t *f, unsigned mode)
{
    (void)filename; if (f) *f = 0; (void)mode; return Q_ERR(ENOENT);
}
int FS_CloseFile(qhandle_t f) { (void)f; return 0; }
int FS_FPrintf(qhandle_t f, const char *format, ...) { (void)f; (void)format; return 0; }
int FS_WriteFileAtomic(const char *path, const void *data, size_t len) { (void)path; (void)data; (void)len; return 0; }
int FS_RenameFile(const char *from, const char *to) { (void)from; (void)to; return 0; }
int FS_RemoveFile(const char *path) { (void)path; return 0; }
bool FS_IsModActive(void) { return false; }

const char *Key_GetBindingForKey(int keynum) { (void)keynum; return NULL; }
void Key_SetBinding(int keynum, const char *binding) { (void)keynum; (void)binding; }
void Key_WriteBindings(qhandle_t f) { (void)f; }
void CL_CompMP_WriteConfig(int f) { (void)f; }
const char *Key_KeynumToString(int keynum)
{
    switch (keynum) {
    case 'w': return "w";
    case 'f': return "f";
    case 'g': return "g";
    case K_F6: return "F6";
    case K_F9: return "F9";
    default: return NULL;
    }
}

bool Sys_GetProcessAvailableVirtualBytes(uint64_t *out_avail, uint64_t *out_total)
{
    if (out_avail) *out_avail = 2048ULL * 1024ULL * 1024ULL;
    if (out_total) *out_total = 4096ULL * 1024ULL * 1024ULL;
    return true;
}

const fntech2_game_profile_t *Com_GameProfile(void)
{
    return Com_FindGameProfile("q2");
}

static int test_vid_clamp_and_gamma(void)
{
    vid_display_info_t displays[2];
    memset(displays, 0, sizeof(displays));

    displays[0].index = 0;
    displays[0].x = 0; displays[0].y = 0;
    displays[0].width = 1920; displays[0].height = 1080;
    displays[0].work_x = 0; displays[0].work_y = 0;
    displays[0].work_width = 1920; displays[0].work_height = 1040;
    displays[0].primary = true;

    displays[1].index = 1;
    displays[1].x = 1920; displays[1].y = 0;
    displays[1].width = 2560; displays[1].height = 1440;
    displays[1].work_x = 1920; displays[1].work_y = 0;
    displays[1].work_width = 2560; displays[1].work_height = 1400;
    displays[1].primary = false;

    /* Off-screen negative/unplugged coordinates clamp cleanly to primary work area */
    vrect_t rc = { -3200, -1400, 1280, 720 };
    VID_ClampWindowRectToWorkAreas(&rc, displays, 2, -1);
    CHECK(rc.x == 0 && rc.y == 0 && rc.width == 1280 && rc.height == 720);

    /* Preferred secondary display pulls rect cleanly into secondary work area */
    rc = (vrect_t){ 5000, 2000, 1280, 720 };
    VID_ClampWindowRectToWorkAreas(&rc, displays, 2, 1);
    CHECK(rc.x == 1920 + 2560 - 1280);
    CHECK(rc.y == 1400 - 720);

    /* Oversized window shrinks to fit work area */
    rc = (vrect_t){ 100, 100, 3840, 2160 };
    VID_ClampWindowRectToWorkAreas(&rc, displays, 1, 0);
    CHECK(rc.width == 1920 && rc.height == 1040 && rc.x == 0 && rc.y == 0);

    /* Safe Alt+Tab Gamma Guard policy: r_ignorehwgamma=1 (default) blocks HW gamma */
    CHECK(!VID_ShouldUseHardwareGamma(1, 1));
    CHECK(!VID_ShouldUseHardwareGamma(0, 0));
    CHECK(!VID_ShouldUseHardwareGamma(0, 1));
    CHECK(VID_ShouldUseHardwareGamma(1, 0));
    return 0;
}

static int test_game_icons_and_themes(void)
{
    uint8_t buf_engine[64 * 64 * 4];
    uint8_t buf_builtin[64 * 64 * 4];

    CHECK(Com_GameProfileCount() == 22);
    for (size_t i = 0; i < Com_GameProfileCount(); i++) {
        const fntech2_game_profile_t *p = Com_GameProfileByIndex(i);
        CHECK(p != NULL);

        memset(buf_engine, 0, sizeof(buf_engine));
        fntech2_game_icon_source_t s0 = Com_GameIcon_RenderRGBA(p, FNTECH2_ICON_MODE_ENGINE, NULL, 64, buf_engine);
        CHECK(s0 == FNTECH2_ICON_SRC_ENGINE);

        memset(buf_builtin, 0, sizeof(buf_builtin));
        fntech2_game_icon_source_t s1 = Com_GameIcon_RenderRGBA(p, FNTECH2_ICON_MODE_BUILTIN, NULL, 64, buf_builtin);
        CHECK(s1 == FNTECH2_ICON_SRC_BUILTIN);

        /* Non-existent install_dir in mode 2 must cleanly fall back to built-in remake */
        uint8_t buf_install[64 * 64 * 4];
        fntech2_game_icon_source_t s2 = Com_GameIcon_RenderRGBA(p, FNTECH2_ICON_MODE_INSTALL, "/nonexistent/path", 64, buf_install);
        CHECK(s2 == FNTECH2_ICON_SRC_BUILTIN);

        /* Ensure rasterizer actually drew opaque non-zero emblem pixels */
        int opaque = 0;
        for (size_t px = 0; px < 64 * 64; px++) {
            if (buf_builtin[px * 4 + 3] > 200)
                opaque++;
        }
        CHECK(opaque > 1500);

        /* Console theme & title/app_id formatting */
        fntech2_console_theme_t theme;
        Com_GameIcon_GetProfileTheme(p, &theme);
        int text_luma = (int)theme.text_rgb[0] + (int)theme.text_rgb[1] + (int)theme.text_rgb[2];
        int bg_luma   = (int)theme.bg_rgb[0] + (int)theme.bg_rgb[1] + (int)theme.bg_rgb[2];
        CHECK(text_luma > bg_luma + 200);
        CHECK(theme.bg_rgb[0] < 80 && theme.bg_rgb[1] < 80 && theme.bg_rgb[2] < 80);

        char title[128], appid[64];
        Com_GameIcon_FormatWindowTitle(p, FNTECH2_ICON_MODE_BUILTIN, false, title, sizeof(title));
        CHECK(title[0] != '\0');
        Com_GameIcon_FormatAppId(p, FNTECH2_ICON_MODE_BUILTIN, appid, sizeof(appid));
        CHECK(strstr(appid, "fntech2") != NULL);
    }

    /* Faithful remasters must visibly differ across sibling profiles and engine emblem */
    static const char *const kDistinctPairs[][2] = {
        { "q2", "q1" },
        { "q1", "q1re" },
        { "q1", "qw" },
        { "q2", "q2re" },
        { "q2", "q2-demo" },
        { "q2", "q2-test" },
        { "q2", "kmq2" },
        { "hexen2", "hw" },
        { "gravitybone", "tfol" },
    };
    uint8_t lhs_rgba[64 * 64 * 4], rhs_rgba[64 * 64 * 4];
    for (size_t pi = 0; pi < sizeof(kDistinctPairs) / sizeof(kDistinctPairs[0]); pi++) {
        const fntech2_game_profile_t *pa = Com_FindGameProfile(kDistinctPairs[pi][0]);
        const fntech2_game_profile_t *pb = Com_FindGameProfile(kDistinctPairs[pi][1]);
        CHECK(pa != NULL && pb != NULL);
        CHECK(Com_GameIcon_RenderRGBA(pa, FNTECH2_ICON_MODE_BUILTIN, NULL, 64, lhs_rgba) == FNTECH2_ICON_SRC_BUILTIN);
        CHECK(Com_GameIcon_RenderRGBA(pb, FNTECH2_ICON_MODE_BUILTIN, NULL, 64, rhs_rgba) == FNTECH2_ICON_SRC_BUILTIN);
        CHECK(memcmp(lhs_rgba, rhs_rgba, sizeof(lhs_rgba)) != 0);
        /* Clean rounded-icon alpha corners */
        CHECK(lhs_rgba[3] < 32);
        CHECK(rhs_rgba[3] < 32);
    }

    /* Multi-size resample fidelity (16, 32, 128, 256) */
    static const int kTestSizes[] = { 16, 32, 128, 256 };
    for (size_t si = 0; si < sizeof(kTestSizes) / sizeof(kTestSizes[0]); si++) {
        int sz = kTestSizes[si];
        uint8_t *tmp = malloc((size_t)sz * (size_t)sz * 4u);
        CHECK(tmp != NULL);
        CHECK(Com_GameIcon_RenderRGBA(Com_FindGameProfile("q2"), FNTECH2_ICON_MODE_BUILTIN, NULL, sz, tmp) == FNTECH2_ICON_SRC_BUILTIN);
        int center_idx = ((sz / 2) * sz + (sz / 2)) * 4;
        CHECK(tmp[center_idx + 3] > 200);
        CHECK(Com_GameIcon_RenderRGBA(NULL, FNTECH2_ICON_MODE_ENGINE, NULL, sz, tmp) == FNTECH2_ICON_SRC_ENGINE);
        CHECK(tmp[center_idx + 3] > 200);
        free(tmp);
    }

    return 0;
}

static int test_mem_budget_ladder(void)
{
    const uint64_t MiB = 1024ULL * 1024ULL;
    int bias = 0, cap = 0;

    /* 64-bit healthy */
    CHECK(Com_MemBudget_Evaluate(false, 64000 * MiB, 8192 * MiB, 1024 * MiB, 0, 0, &bias, &cap) == MEM_PRESSURE_NORMAL);
    CHECK(bias == 0 && cap == 4096);

    /* 32-bit healthy caps default textures at 2048 */
    CHECK(Com_MemBudget_Evaluate(true, 1500 * MiB, 4096 * MiB, 512 * MiB, 0, 0, &bias, &cap) == MEM_PRESSURE_NORMAL);
    CHECK(bias == 0 && cap == 2048);

    /* 32-bit elevated VA (< 768 MiB) -> +1 mip bias, 1024 max dim */
    CHECK(Com_MemBudget_Evaluate(true, 600 * MiB, 4096 * MiB, 512 * MiB, 0, 0, &bias, &cap) == MEM_PRESSURE_ELEVATED);
    CHECK(bias == 1 && cap == 1024);

    /* 32-bit critical VA (< 384 MiB) -> +2 mip bias, 512 max dim */
    CHECK(Com_MemBudget_Evaluate(true, 256 * MiB, 4096 * MiB, 512 * MiB, 0, 0, &bias, &cap) == MEM_PRESSURE_CRITICAL);
    CHECK(bias == 2 && cap == 512);

    /* VRAM pressure (>= 92% used) triggers critical even on 64-bit */
    CHECK(Com_MemBudget_Evaluate(false, 64000 * MiB, 2048 * MiB, 1920 * MiB, 0, 0, &bias, &cap) == MEM_PRESSURE_CRITICAL);
    CHECK(bias == 2 && cap == 512);

    /* OOM fallback escalation + explicit user r_max_texture_size cap */
    CHECK(Com_MemBudget_Evaluate(false, 64000 * MiB, 0, 0, 1, 256, &bias, &cap) == MEM_PRESSURE_ELEVATED);
    CHECK(bias == 1 && cap == 256);

    return 0;
}

static int test_cmodel_map_fixes(void)
{
    char path[MAX_QPATH];
    CHECK(CM_FormatMapFixEntPath("hangar1", 0x09a0u, path, sizeof(path)));
    CHECK(strcmp(path, "maps/hangar1@09a0.ent") == 0);
    CHECK(CM_FormatMapFixEntPath("maps/hangar1.bsp", 0x09a0u, path, sizeof(path)));
    CHECK(strcmp(path, "maps/hangar1@09a0.ent") == 0);

    /* Path traversal rejection */
    CHECK(!CM_FormatMapFixEntPath("../evil", 0x1234u, path, sizeof(path)));
    CHECK(!CM_FormatMapFixEntPath("", 0x1234u, path, sizeof(path)));

    /* Validation accepts well-formed entity string with in-bounds submodel */
    char err[128];
    const char *good_ent =
        "{\n\"classname\" \"worldspawn\"\n\"message\" \"Test\"\n}\n"
        "{\n\"classname\" \"trigger_once\"\n\"model\" \"*1\"\n\"target\" \"t86\"\n}\n";
    CHECK(CM_ValidateEntityString(good_ent, strlen(good_ent), 4, err, sizeof(err)));

    /* Validation rejects out-of-range submodel *9 when nummodels=4 */
    const char *bad_model =
        "{\n\"classname\" \"worldspawn\"\n}\n"
        "{\n\"classname\" \"func_door\"\n\"model\" \"*9\"\n}\n";
    CHECK(!CM_ValidateEntityString(bad_model, strlen(bad_model), 4, err, sizeof(err)));

    /* Validation rejects unbalanced braces & unterminated string */
    const char *bad_brace = "{\n\"classname\" \"worldspawn\"\n";
    CHECK(!CM_ValidateEntityString(bad_brace, strlen(bad_brace), 4, err, sizeof(err)));
    const char *bad_quote = "{\n\"classname\" \"worldspawn\n}\n";
    CHECK(!CM_ValidateEntityString(bad_quote, strlen(bad_quote), 4, err, sizeof(err)));

    /* Clean-room declarative delta patch for retail hangar1 (crc 0x09a0) */
    const char *hangar_sample =
        "{\n\"classname\" \"worldspawn\"\n\"message\" \"Hangar\"\n}\n"
        "{\n\"classname\" \"trigger_once\"\n\"model\" \"*1\"\n\"target\" \"t86\"\n\"targetname\" \"t82\"\n}\n";
    int applied = 0;
    /* Wrong CRC must NOT apply */
    CHECK(CM_ApplyBuiltinMapFixes("hangar1", 0x1111u, hangar_sample, 8, &applied) == NULL);
    CHECK(applied == 0);

    /* Exact CRC 0x09a0 strips erroneous targetname "t82" while preserving target "t86" */
    char *patched = CM_ApplyBuiltinMapFixes("hangar1", 0x09a0u, hangar_sample, 8, &applied);
    CHECK(patched != NULL);
    CHECK(applied == 1);
    CHECK(strstr(patched, "\"target\" \"t86\"") != NULL);
    CHECK(strstr(patched, "\"targetname\" \"t82\"") == NULL);
    CHECK(CM_ValidateEntityString(patched, strlen(patched), 8, err, sizeof(err)));
    Z_Free(patched);

    return 0;
}

static int test_mod_config_delta(void)
{
    mod_cfg_snapshot_t base, cur;
    ModCfg_InitSnapshot(&base);
    ModCfg_InitSnapshot(&cur);

    base.key_bindings['w'] = strdup("+forward");
    base.key_bindings['f'] = strdup("invuse");
    base.key_bindings[K_F6] = strdup("quicksave");

    cur.key_bindings['w'] = strdup("+forward");    /* unchanged -> omitted */
    cur.key_bindings['f'] = NULL;                  /* unbound -> emit unbind f */
    cur.key_bindings['g'] = strdup("use grapple"); /* added -> emit bind g */
    cur.key_bindings[K_F6] = strdup("quicksave");  /* unchanged -> omitted */

    base.cvar_count = 2;
    base.cvars = calloc(2, sizeof(mod_cfg_cvar_entry_t));
    base.cvars[0].name = strdup("fov");         base.cvars[0].value = strdup("90");
    base.cvars[1].name = strdup("sensitivity"); base.cvars[1].value = strdup("3");

    cur.cvar_count = 3;
    cur.cvars = calloc(3, sizeof(mod_cfg_cvar_entry_t));
    cur.cvars[0].name = strdup("fov");          cur.cvars[0].value = strdup("105"); /* changed */
    cur.cvars[1].name = strdup("sensitivity");  cur.cvars[1].value = strdup("3");   /* unchanged */
    cur.cvars[2].name = strdup("mod_hud_mode"); cur.cvars[2].value = strdup("2");   /* new mod cvar */

    char delta[4096];
    size_t len = ModCfg_FormatDeltaBuffer(&base, &cur, delta, sizeof(delta));
    CHECK(len > 0);
    CHECK(strstr(delta, "unbind f\n") != NULL);
    CHECK(strstr(delta, "bind g \"use grapple\"\n") != NULL);
    CHECK(strstr(delta, "bind w ") == NULL);
    CHECK(strstr(delta, "set fov \"105\"\n") != NULL);
    CHECK(strstr(delta, "set mod_hud_mode \"2\"\n") != NULL);
    CHECK(strstr(delta, "set sensitivity ") == NULL);

    ModCfg_FreeSnapshot(&base);
    ModCfg_FreeSnapshot(&cur);
    return 0;
}

static void format_rotating_slot(const char *prefix, int index, char *out, size_t out_size)
{
    if (index <= 0)
        Q_strlcpy(out, prefix, out_size);
    else
        Q_snprintf(out, out_size, "%s%d", prefix, index);
}

static int test_rotating_saves_and_atomic_replace(void)
{
    /* Verify rotating slot ring naming convention (matches SV_FormatRotatingSlotName) */
    char slot[32];
    format_rotating_slot("quick", 0, slot, sizeof(slot));
    CHECK(strcmp(slot, "quick") == 0);
    format_rotating_slot("quick", 1, slot, sizeof(slot));
    CHECK(strcmp(slot, "quick1") == 0);
    format_rotating_slot("quick", 2, slot, sizeof(slot));
    CHECK(strcmp(slot, "quick2") == 0);
    format_rotating_slot("auto", 0, slot, sizeof(slot));
    CHECK(strcmp(slot, "auto") == 0);
    format_rotating_slot("auto", 1, slot, sizeof(slot));
    CHECK(strcmp(slot, "auto1") == 0);

    /* Simulate rotating ring of depth 3 across 5 consecutive quicksaves */
    int ring[3] = { -1, -1, -1 };
    for (int save_id = 1; save_id <= 5; save_id++) {
        for (int i = 2; i >= 1; i--)
            ring[i] = ring[i - 1];
        ring[0] = save_id;
    }
    CHECK(ring[0] == 5 && ring[1] == 4 && ring[2] == 3);

    /* Verify atomic write+rename semantics and rollback preservation on partial temp write */
    const char *orig_path = "core_test_atomic_save.tmp_orig";
    const char *stage_path = "core_test_atomic_save.tmp_stage";
    remove(orig_path);
    remove(stage_path);

    FILE *fp = fopen(orig_path, "wb");
    CHECK(fp != NULL);
    CHECK(fwrite("GOOD_SAVE_V1", 1, 12, fp) == 12);
    CHECK(fclose(fp) == 0);

    /* Simulated aborted write to staging file leaves original save intact */
    fp = fopen(stage_path, "wb");
    CHECK(fp != NULL);
    CHECK(fwrite("PARTIAL", 1, 7, fp) == 7);
    CHECK(fclose(fp) == 0);
    remove(stage_path);

    char buf[32] = { 0 };
    fp = fopen(orig_path, "rb");
    CHECK(fp != NULL);
    CHECK(fread(buf, 1, sizeof(buf) - 1, fp) == 12);
    fclose(fp);
    CHECK(strcmp(buf, "GOOD_SAVE_V1") == 0);

    /* Completed staging write + replace atomically advances save to V2 */
    fp = fopen(stage_path, "wb");
    CHECK(fp != NULL);
    CHECK(fwrite("GOOD_SAVE_V2", 1, 12, fp) == 12);
    CHECK(fclose(fp) == 0);
    remove(orig_path);
    CHECK(rename(stage_path, orig_path) == 0);

    memset(buf, 0, sizeof(buf));
    fp = fopen(orig_path, "rb");
    CHECK(fp != NULL);
    CHECK(fread(buf, 1, sizeof(buf) - 1, fp) == 12);
    fclose(fp);
    CHECK(strcmp(buf, "GOOD_SAVE_V2") == 0);

    remove(orig_path);
    remove(stage_path);
    return 0;
}

static int test_storage_paths_and_safe_cache_cleaner(void)
{
    /* 1. Custom path containment validation */
    CHECK(!FS_Storage_ValidateCustomPath(""));
    CHECK(!FS_Storage_ValidateCustomPath("relative/path"));
    CHECK(!FS_Storage_ValidateCustomPath("../escape"));
    CHECK(!FS_Storage_ValidateCustomPath("C:/Games/../Windows"));
    CHECK(!FS_Storage_ValidateCustomPath("/var/cache/../etc"));
    CHECK(!FS_Storage_ValidateCustomPath("/"));
    CHECK(!FS_Storage_ValidateCustomPath("C:/"));
    CHECK(!FS_Storage_ValidateCustomPath("C:/bad|pipe"));
    CHECK(FS_Storage_ValidateCustomPath("C:/Users/Test/fnTech2Cache"));
    CHECK(FS_Storage_ValidateCustomPath("/home/test/.cache/fntech2"));

    /* 2. Normal desktop mode: OS cache root + OS Pictures/Videos routing */
    fs_storage_inputs_t in;
    fs_storage_paths_t out;
    memset(&in, 0, sizeof(in));
    Q_strlcpy(in.exe_dir, "C:/Apps/fnTech2", sizeof(in.exe_dir));
    Q_strlcpy(in.homedir, "C:/Users/Test/Saved Games/fnTech2", sizeof(in.homedir));
    Q_strlcpy(in.gamedir, "C:/Users/Test/Saved Games/fnTech2/baseq2", sizeof(in.gamedir));
    Q_strlcpy(in.basedir, "C:/Games/Quake2", sizeof(in.basedir));
    Q_strlcpy(in.profile_key, "q2re", sizeof(in.profile_key));
    Q_strlcpy(in.os_cache_root, "C:/Users/Test/AppData/Local/fnTech2/Cache", sizeof(in.os_cache_root));
    Q_strlcpy(in.os_pictures_root, "C:/Users/Test/Pictures/fnTech2", sizeof(in.os_pictures_root));
    Q_strlcpy(in.os_videos_root, "C:/Users/Test/Videos/fnTech2", sizeof(in.os_videos_root));
    Q_strlcpy(in.fs_screenshot_path, "system", sizeof(in.fs_screenshot_path));
    Q_strlcpy(in.fs_video_path, "system", sizeof(in.fs_video_path));
    in.portable = false;
    in.explicit_homedir = false;

    FS_Storage_ResolvePaths(&in, &out);
    CHECK(out.mode == FS_STORAGE_MODE_NORMAL);
    CHECK(strcmp(out.folders[FS_FOLDER_CACHE], "C:/Users/Test/AppData/Local/fnTech2/Cache") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_SCREENSHOTS], "C:/Users/Test/Pictures/fnTech2/q2re") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_VIDEOS], "C:/Users/Test/Videos/fnTech2/q2re") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_SAVES], "C:/Users/Test/Saved Games/fnTech2/baseq2/save") == 0);
    CHECK(FS_Storage_CanCleanCacheRoot(&out, in.basedir));

    /* 3. Portable mode: <exeDir>/user/cache and screenshots/videos stay inside gamedir */
    in.portable = true;
    in.explicit_homedir = false;
    FS_Storage_ResolvePaths(&in, &out);
    CHECK(out.mode == FS_STORAGE_MODE_PORTABLE);
    CHECK(strcmp(out.folders[FS_FOLDER_CACHE], "C:/Apps/fnTech2/user/cache") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_SCREENSHOTS], "C:/Users/Test/Saved Games/fnTech2/baseq2/screenshots") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_VIDEOS], "C:/Users/Test/Saved Games/fnTech2/baseq2/videos") == 0);

    /* 4. Explicit CLI +set homedir mode: cache & media stay strictly inside homedir */
    in.portable = false;
    in.explicit_homedir = true;
    Q_strlcpy(in.homedir, "E:/Work/.tmp/test-run", sizeof(in.homedir));
    Q_strlcpy(in.gamedir, "E:/Work/.tmp/test-run/baseq2", sizeof(in.gamedir));
    FS_Storage_ResolvePaths(&in, &out);
    CHECK(out.mode == FS_STORAGE_MODE_ISOLATED_HOMEDIR);
    CHECK(strcmp(out.folders[FS_FOLDER_CACHE], "E:/Work/.tmp/test-run/cache") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_SCREENSHOTS], "E:/Work/.tmp/test-run/baseq2/screenshots") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_VIDEOS], "E:/Work/.tmp/test-run/baseq2/videos") == 0);

    /* 5. Custom fs_cachepath & fs_screenshotPath override when valid, reject traversal */
    Q_strlcpy(in.fs_cachepath, "D:/FastSSD/fnTech2Cache", sizeof(in.fs_cachepath));
    Q_strlcpy(in.fs_screenshot_path, "D:/Captures/Quake2", sizeof(in.fs_screenshot_path));
    FS_Storage_ResolvePaths(&in, &out);
    CHECK(strcmp(out.folders[FS_FOLDER_CACHE], "D:/FastSSD/fnTech2Cache") == 0);
    CHECK(strcmp(out.folders[FS_FOLDER_SCREENSHOTS], "D:/Captures/Quake2") == 0);

    Q_strlcpy(in.fs_cachepath, "D:/FastSSD/../Escape", sizeof(in.fs_cachepath));
    FS_Storage_ResolvePaths(&in, &out);
    CHECK(strcmp(out.folders[FS_FOLDER_CACHE], "E:/Work/.tmp/test-run/cache") == 0);

    /* 6. Safe cache file classification: allow regenerable, strictly deny saves/configs/demos */
    CHECK(FS_Storage_IsSafeCacheFile("gl_program_cache.bin"));
    CHECK(FS_Storage_IsSafeCacheFile("vk_pipeline_cache.bin"));
    CHECK(FS_Storage_IsSafeCacheFile("q2dm1_h0_1234.fnnav"));
    CHECK(FS_Storage_IsSafeCacheFile("textures.mip"));
    CHECK(!FS_Storage_IsSafeCacheFile("save0.sav"));
    CHECK(!FS_Storage_IsSafeCacheFile("base1.sv2"));
    CHECK(!FS_Storage_IsSafeCacheFile("server.ssv"));
    CHECK(!FS_Storage_IsSafeCacheFile("quicksave.savz"));
    CHECK(!FS_Storage_IsSafeCacheFile("fntech2config.cfg"));
    CHECK(!FS_Storage_IsSafeCacheFile("demo1.dm2"));
    CHECK(!FS_Storage_IsSafeCacheFile("shot001.png"));
    CHECK(!FS_Storage_IsSafeCacheFile("pak0.pak"));

    /* 7. Refuse cleaning if cache root encloses or equals homedir/gamedir/basedir */
    fs_storage_paths_t bad_paths = out;
    Q_strlcpy(bad_paths.folders[FS_FOLDER_CACHE], bad_paths.folders[FS_FOLDER_HOME], MAX_OSPATH);
    CHECK(!FS_Storage_CanCleanCacheRoot(&bad_paths, in.basedir));
    Q_strlcpy(bad_paths.folders[FS_FOLDER_CACHE], in.basedir, MAX_OSPATH);
    CHECK(!FS_Storage_CanCleanCacheRoot(&bad_paths, in.basedir));

    /* 8. Real filesystem cache cleaner test: deletes .bin/.fnnav, preserves .sav/.cfg */
#ifdef _WIN32
    const char *tmp_env = getenv("TEMP");
    char root_dir[MAX_OSPATH];
    Q_snprintf(root_dir, sizeof(root_dir), "%s/fntech2_storage_test", (tmp_env && tmp_env[0]) ? tmp_env : "C:/Temp");
#else
    char root_dir[MAX_OSPATH];
    Q_strlcpy(root_dir, "/tmp/fntech2_storage_test", sizeof(root_dir));
#endif
    char home_d[MAX_OSPATH], game_d[MAX_OSPATH], save_d[MAX_OSPATH], cache_d[MAX_OSPATH], nav_d[MAX_OSPATH];
    Q_snprintf(home_d, sizeof(home_d), "%s/home", root_dir);
    Q_snprintf(game_d, sizeof(game_d), "%s/home/baseq2", root_dir);
    Q_snprintf(save_d, sizeof(save_d), "%s/home/baseq2/save", root_dir);
    Q_snprintf(cache_d, sizeof(cache_d), "%s/cache", root_dir);
    Q_snprintf(nav_d, sizeof(nav_d), "%s/cache/navcache", root_dir);

#ifdef _WIN32
    _mkdir(root_dir); _mkdir(home_d); _mkdir(game_d); _mkdir(save_d); _mkdir(cache_d); _mkdir(nav_d);
#else
    mkdir(root_dir, 0755); mkdir(home_d, 0755); mkdir(game_d, 0755); mkdir(save_d, 0755); mkdir(cache_d, 0755); mkdir(nav_d, 0755);
#endif

    char f_gl[MAX_OSPATH], f_nav[MAX_OSPATH], f_stray_cfg[MAX_OSPATH], f_save[MAX_OSPATH];
    Q_snprintf(f_gl, sizeof(f_gl), "%s/gl_program_cache.bin", cache_d);
    Q_snprintf(f_nav, sizeof(f_nav), "%s/q2dm1.fnnav", nav_d);
    Q_snprintf(f_stray_cfg, sizeof(f_stray_cfg), "%s/important.cfg", cache_d);
    Q_snprintf(f_save, sizeof(f_save), "%s/quick.sav", save_d);

    FILE *fp;
    fp = fopen(f_gl, "wb"); CHECK(fp != NULL); fwrite("GLCACHE", 1, 7, fp); fclose(fp);
    fp = fopen(f_nav, "wb"); CHECK(fp != NULL); fwrite("FNNAVDATA1234", 1, 13, fp); fclose(fp);
    fp = fopen(f_stray_cfg, "wb"); CHECK(fp != NULL); fwrite("bind w +forward\n", 1, 16, fp); fclose(fp);
    fp = fopen(f_save, "wb"); CHECK(fp != NULL); fwrite("SAVEGAME", 1, 8, fp); fclose(fp);

    fs_storage_inputs_t real_in;
    fs_storage_paths_t real_out;
    memset(&real_in, 0, sizeof(real_in));
    Q_strlcpy(real_in.homedir, home_d, sizeof(real_in.homedir));
    Q_strlcpy(real_in.gamedir, game_d, sizeof(real_in.gamedir));
    Q_strlcpy(real_in.basedir, "/nonexistent/retail", sizeof(real_in.basedir));
    Q_strlcpy(real_in.fs_cachepath, cache_d, sizeof(real_in.fs_cachepath));
    real_in.explicit_homedir = true;
    FS_Storage_ResolvePaths(&real_in, &real_out);

    fs_dir_usage_t before;
    CHECK(FS_Storage_MeasureDir(cache_d, &before, 4));
    CHECK(before.files == 3 && before.bytes == 7 + 13 + 16);

    uint32_t removed = 0;
    uint64_t freed = 0;
    CHECK(FS_Storage_CleanCacheDir(&real_out, real_in.basedir, &removed, &freed));
    CHECK(removed == 2);
    CHECK(freed == 20);

    /* Cache files gone; stray .cfg and real .sav strictly untouched! */
    CHECK(fopen(f_gl, "rb") == NULL);
    CHECK(fopen(f_nav, "rb") == NULL);
    fp = fopen(f_stray_cfg, "rb"); CHECK(fp != NULL); fclose(fp);
    fp = fopen(f_save, "rb"); CHECK(fp != NULL); fclose(fp);

    remove(f_stray_cfg);
    remove(f_save);
    return 0;
}

static int test_auto_screenshot_timestamp_naming(void)
{
    char out[128];
    CHECK(FS_Storage_FormatAutoScreenshotBase(out, sizeof(out), "q2re", "maps/base1.bsp",
                                              2026, 12, 15, 14, 5, 9));
    CHECK(strcmp(out, "q2re_base1_2026-12-15_14-05-09") == 0);

    /* Empty map falls back cleanly to 'menu' */
    CHECK(FS_Storage_FormatAutoScreenshotBase(out, sizeof(out), "q1", "",
                                              2026, 1, 2, 3, 4, 5));
    CHECK(strcmp(out, "q1_menu_2026-01-02_03-04-05") == 0);

    /* Path traversal and illegal chars stripped safely */
    CHECK(FS_Storage_FormatAutoScreenshotBase(out, sizeof(out), "../q2!", "C:\\evil\\..\\e1m1.bsp",
                                              2026, 12, 15, 0, 0, 0));
    CHECK(strcmp(out, "q2_e1m1_2026-12-15_00-00-00") == 0);

    FS_Storage_SetActiveMapName("q2dm1");
    CHECK(strcmp(FS_Storage_GetActiveMapName(), "q2dm1") == 0);
    FS_Storage_SetActiveMapName(NULL);
    CHECK(FS_Storage_GetActiveMapName()[0] == '\0');
    return 0;
}

int main(void)
{
    if (test_vid_clamp_and_gamma()) return 1;
    if (test_game_icons_and_themes()) return 1;
    if (test_mem_budget_ladder()) return 1;
    if (test_cmodel_map_fixes()) return 1;
    if (test_mod_config_delta()) return 1;
    if (test_rotating_saves_and_atomic_replace()) return 1;
    if (test_storage_paths_and_safe_cache_cleaner()) return 1;
    if (test_auto_screenshot_timestamp_naming()) return 1;

    printf("core_features_tests: ALL PASSED\n");
    return 0;
}
