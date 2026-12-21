/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/q1_csqc.h"
#include "q1/q1_progs.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/zone.h"

#if USE_CLIENT
#include "q1/q1_client.h"
#include "q1/q1_server.h"
#include "q1/q1_wad.h"
#include "refresh/refresh.h"
#endif

#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define Q1_CSQC_MAX_RUNAWAY     500000
#define Q1_CSQC_MAX_STACK       64
#define Q1_CSQC_LOCALSTACK      8192
#define Q1_CSQC_TEMP_STRINGS    64
#define Q1_CSQC_TEMP_STRLEN     1024
#define Q1_CSQC_MAX_PICS        512
#define Q1_CSQC_MAX_TOKENS      64
#define Q1_CSQC_MAX_CMDS        64
#define Q1_CSQC_MAX_EDICTS      512
#define Q1_CSQC_MAX_BUILTINS    700

/* Standard EXT_CSQC view property IDs */
#define Q1_VF_MIN               1
#define Q1_VF_MIN_X             2
#define Q1_VF_MIN_Y             3
#define Q1_VF_SIZE              4
#define Q1_VF_SIZE_X            5
#define Q1_VF_SIZE_Y            6
#define Q1_VF_VIEWPORT          7
#define Q1_VF_FOV               8
#define Q1_VF_FOVX              9
#define Q1_VF_FOVY              10
#define Q1_VF_ORIGIN            11
#define Q1_VF_ANGLES            15
#define Q1_VF_DRAWENGINESBAR    20
#define Q1_VF_DRAWCROSSHAIR     21

typedef struct {
    int             s;
    q1_dfunction_t  *f;
} q1_cs_stack_t;

typedef struct {
    char            name[MAX_QPATH];
    qhandle_t       handle;
    int             width;
    int             height;
    bool            loaded;
} q1_cs_pic_t;

typedef struct {
    bool            active;
    bool            faulted;
    char            source_name[MAX_QPATH];

    q1_dprograms_t      header;
    q1_dstatement32_t   *statements;
    q1_ddef32_t         *globaldefs;
    q1_ddef32_t         *fielddefs;
    q1_dfunction_t      *functions;
    char                *strings;
    int                 strings_size;
    float               *globals;
    int                 num_globals;

    /* Isolated CSQC edict storage */
    float               *edicts;
    bool                *edict_used;
    int                 edict_words;
    int                 max_edicts;
    int                 num_edicts;

    /* Dynamic/zoned string table (negative indices -1, -2, ...) */
    char                **known_strings;
    byte                *known_zoned;
    int                 num_known;
    int                 max_known;

    /* Scratch ring buffer for temp string returns */
    char                temp_strings[Q1_CSQC_TEMP_STRINGS][Q1_CSQC_TEMP_STRLEN];
    int                 temp_idx;

    /* VM execution state */
    q1_cs_stack_t       stack[Q1_CSQC_MAX_STACK];
    int                 depth;
    int32_t             localstack[Q1_CSQC_LOCALSTACK];
    int                 localstack_used;
    q1_dfunction_t      *xfunction;
    int                 xstatement;
    int                 argc;
    bool                in_exec;
    jmp_buf             abort_jmp;

    /* Tokenize state */
    char                tok_buf[4096];
    const char          *tok_argv[Q1_CSQC_MAX_TOKENS];
    int                 tok_argc;

    /* Entry point function indices (0 = absent) */
    q1_func_t           fn_Init;
    q1_func_t           fn_UpdateView;
    q1_func_t           fn_DrawHud;
    q1_func_t           fn_DrawScores;
    q1_func_t           fn_InputEvent;
    q1_func_t           fn_ConsoleCommand;
    q1_func_t           fn_Parse_Event;
    q1_func_t           fn_Parse_Print;
    q1_func_t           fn_Parse_Damage;

    /* Named global offsets (-1 = absent) */
    int                 ofs_time;
    int                 ofs_frametime;
    int                 ofs_cltime;
    int                 ofs_intermission;
    int                 ofs_sb_showscores;
    int                 ofs_coop;
    int                 ofs_deathmatch;
    int                 ofs_maxclients;
    int                 ofs_player_localnum;
    int                 ofs_player_localentnum;
    int                 ofs_view_angles;
    int                 ofs_pmove_org;
    int                 ofs_v_forward;
    int                 ofs_v_right;
    int                 ofs_v_up;

    /* Virtual 2D canvas & scene state for the current UpdateView call */
    int                 fb_w;
    int                 fb_h;
    float               virt_w;
    float               virt_h;
    bool                draw_engine_sbar;
    bool                draw_crosshair;
    bool                scene_rendered;
    int                 draw_calls;

    /* Pic cache */
    q1_cs_pic_t         pics[Q1_CSQC_MAX_PICS];
    int                 num_pics;

    /* Registered console commands */
    char                reg_cmds[Q1_CSQC_MAX_CMDS][64];
    int                 num_reg_cmds;
} q1_csqc_vm_t;

static q1_csqc_vm_t q1_csqc;
static int          q1_csqc_test_stats[Q1_MAX_CL_STATS];
static char         q1_csqc_test_stat_strs[Q1_MAX_CL_STATS][128];

#define CS_G_FLOAT(o)    (q1_csqc.globals[(o)])
#define CS_G_INT(o)      (*(int32_t *)&q1_csqc.globals[(o)])
#define CS_G_VECTOR(o)   (&q1_csqc.globals[(o)])

static void Q1_CS_Fault(const char *fmt, ...) q_printf(1, 2);
static void Q1_CS_Fault(const char *fmt, ...)
{
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    Com_WPrintf("Q1 CSQC fault (%s): %s — disabling CSQC for this map\n",
                q1_csqc.source_name[0] ? q1_csqc.source_name : "csprogs.dat", msg);
    q1_csqc.faulted = true;
    q1_csqc.active = false;
    if (q1_csqc.in_exec) {
        longjmp(q1_csqc.abort_jmp, 1);
    }
}

/* =========================================================================
 * 64-bit-safe isolated string table
 * ========================================================================= */

static const char *Q1_CS_GetString(q1_string_t num)
{
    if (num == 0) {
        return "";
    }
    if (num > 0) {
        if (q1_csqc.strings && num < q1_csqc.strings_size) {
            return q1_csqc.strings + num;
        }
        return "";
    }
    int idx = (-num) - 1;
    if (idx >= 0 && idx < q1_csqc.num_known && q1_csqc.known_strings[idx]) {
        return q1_csqc.known_strings[idx];
    }
    return "";
}

static q1_string_t Q1_CS_SetEngineString(const char *s)
{
    if (!s || !s[0]) return 0;
    if (q1_csqc.strings && s >= q1_csqc.strings && s < q1_csqc.strings + q1_csqc.strings_size) {
        return (q1_string_t)(s - q1_csqc.strings);
    }
    for (int i = 0; i < q1_csqc.num_known; i++) {
        if (q1_csqc.known_strings[i] == s) {
            return -(i + 1);
        }
    }
    if (q1_csqc.num_known >= q1_csqc.max_known) {
        int new_max = q1_csqc.max_known ? q1_csqc.max_known * 2 : 256;
        q1_csqc.known_strings = Z_Realloc(q1_csqc.known_strings, (size_t)new_max * sizeof(char *));
        q1_csqc.known_zoned   = Z_Realloc(q1_csqc.known_zoned, (size_t)new_max * sizeof(byte));
        q1_csqc.max_known = new_max;
    }
    int idx = q1_csqc.num_known++;
    q1_csqc.known_strings[idx] = (char *)s;
    q1_csqc.known_zoned[idx] = 0;
    return -(idx + 1);
}

static q1_string_t Q1_CS_TempString(const char *s)
{
    char *dst = q1_csqc.temp_strings[q1_csqc.temp_idx];
    q1_csqc.temp_idx = (q1_csqc.temp_idx + 1) % Q1_CSQC_TEMP_STRINGS;
    Q_strlcpy(dst, s ? s : "", Q1_CSQC_TEMP_STRLEN);
    return Q1_CS_SetEngineString(dst);
}

static q1_string_t Q1_CS_ZoneString(const char *src)
{
    char *copy = Z_CopyString(src ? src : "");
    for (int i = 0; i < q1_csqc.num_known; i++) {
        if (!q1_csqc.known_strings[i]) {
            q1_csqc.known_strings[i] = copy;
            q1_csqc.known_zoned[i] = 1;
            return -(i + 1);
        }
    }
    q1_string_t h = Q1_CS_SetEngineString(copy);
    if (h < 0) {
        q1_csqc.known_zoned[(-h) - 1] = 1;
    } else {
        Z_Free(copy);
    }
    return h;
}

static void Q1_CS_UnzoneString(q1_string_t num)
{
    if (num >= 0) return;
    int idx = (-num) - 1;
    if (idx >= 0 && idx < q1_csqc.num_known && q1_csqc.known_zoned[idx]) {
        Z_Freep(&q1_csqc.known_strings[idx]);
        q1_csqc.known_zoned[idx] = 0;
    }
}

#define CS_G_STRING(o) Q1_CS_GetString(CS_G_INT(o))

/* =========================================================================
 * Pic cache & virtual-to-framebuffer 2D drawing helpers
 * ========================================================================= */

static q1_cs_pic_t *Q1_CS_FindOrLoadPic(const char *name, bool load_now)
{
    if (!name || !name[0]) return NULL;

    for (int i = 0; i < q1_csqc.num_pics; i++) {
        if (!Q_stricmp(q1_csqc.pics[i].name, name)) {
            if (q1_csqc.pics[i].loaded || !load_now) {
                return &q1_csqc.pics[i];
            }
            /* Re-register after renderer reload */
#if USE_CLIENT
            qhandle_t h = 0;
            if (strstr(name, ".lmp") || strchr(name, '/')) {
                h = Q1_RegisterLmpPic(name, false);
                if (!h && !strchr(name, '.')) {
                    char with_lmp[MAX_QPATH];
                    Q_snprintf(with_lmp, sizeof(with_lmp), "%s.lmp", name);
                    h = Q1_RegisterLmpPic(with_lmp, false);
                }
            }
            if (!h) {
                const char *wadname = !Q_strncasecmp(name, "gfx/", 4) ? (name + 4) : name;
                h = Q1_RegisterWadPic(wadname, false);
            }
            if (!h) h = R_RegisterImage(name, IT_PIC, IF_NOSCRAP | IF_OPTIONAL);
            q1_csqc.pics[i].handle = h;
            if (h) {
                R_GetPicSize(&q1_csqc.pics[i].width, &q1_csqc.pics[i].height, h);
            }
            q1_csqc.pics[i].loaded = true;
#endif
            return &q1_csqc.pics[i];
        }
    }

    if (!load_now || q1_csqc.num_pics >= Q1_CSQC_MAX_PICS) {
        return NULL;
    }

    q1_cs_pic_t *slot = &q1_csqc.pics[q1_csqc.num_pics++];
    memset(slot, 0, sizeof(*slot));
    Q_strlcpy(slot->name, name, sizeof(slot->name));

#if USE_CLIENT
    qhandle_t h = 0;
    if (strstr(name, ".lmp") || strchr(name, '/')) {
        h = Q1_RegisterLmpPic(name, false);
        if (!h && !strchr(name, '.')) {
            char with_lmp[MAX_QPATH];
            Q_snprintf(with_lmp, sizeof(with_lmp), "%s.lmp", name);
            h = Q1_RegisterLmpPic(with_lmp, false);
        }
    }
    if (!h) {
        const char *wadname = !Q_strncasecmp(name, "gfx/", 4) ? (name + 4) : name;
        h = Q1_RegisterWadPic(wadname, false);
    }
    if (!h) {
        h = R_RegisterImage(name, IT_PIC, IF_NOSCRAP | IF_OPTIONAL);
    }
    slot->handle = h;
    if (h) {
        R_GetPicSize(&slot->width, &slot->height, h);
    }
    slot->loaded = true;
#else
    slot->handle = q1_csqc.num_pics;
    slot->width = 32;
    slot->height = 32;
    slot->loaded = true;
#endif
    return slot;
}

static q_unused color_t Q1_CS_MakeColor(const float *rgb, float alpha)
{
    byte r = (byte)(Q_clipf(rgb ? rgb[0] : 1.0f, 0.0f, 1.0f) * 255.0f + 0.5f);
    byte g = (byte)(Q_clipf(rgb ? rgb[1] : 1.0f, 0.0f, 1.0f) * 255.0f + 0.5f);
    byte b = (byte)(Q_clipf(rgb ? rgb[2] : 1.0f, 0.0f, 1.0f) * 255.0f + 0.5f);
    byte a = (byte)(Q_clipf(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
    return COLOR_RGBA(r, g, b, a);
}

static q_unused void Q1_CS_ScaleRect(float vx, float vy, float vw, float vh,
                            int *ox, int *oy, int *ow, int *oh)
{
    float sx = (q1_csqc.virt_w > 0.0f && q1_csqc.fb_w > 0) ? ((float)q1_csqc.fb_w / q1_csqc.virt_w) : 1.0f;
    float sy = (q1_csqc.virt_h > 0.0f && q1_csqc.fb_h > 0) ? ((float)q1_csqc.fb_h / q1_csqc.virt_h) : 1.0f;
    int x0 = (int)floorf(vx * sx + 0.5f);
    int y0 = (int)floorf(vy * sy + 0.5f);
    int x1 = (int)floorf((vx + vw) * sx + 0.5f);
    int y1 = (int)floorf((vy + vh) * sy + 0.5f);
    *ox = x0;
    *oy = y0;
    *ow = max(1, x1 - x0);
    *oh = max(1, y1 - y0);
}

/* =========================================================================
 * Builtins (Core + Math/String + EXT_CSQC 2D/3D/Stat/Input)
 * ========================================================================= */

static void CS_PF_makevectors(void)
{
    vec3_t f, r, u;
    AngleVectors(CS_G_VECTOR(Q1_OFS_PARM0), f, r, u);
    if (q1_csqc.ofs_v_forward >= 0 && q1_csqc.ofs_v_forward + 2 < q1_csqc.num_globals)
        VectorCopy(f, &q1_csqc.globals[q1_csqc.ofs_v_forward]);
    if (q1_csqc.ofs_v_right >= 0 && q1_csqc.ofs_v_right + 2 < q1_csqc.num_globals)
        VectorCopy(r, &q1_csqc.globals[q1_csqc.ofs_v_right]);
    if (q1_csqc.ofs_v_up >= 0 && q1_csqc.ofs_v_up + 2 < q1_csqc.num_globals)
        VectorCopy(u, &q1_csqc.globals[q1_csqc.ofs_v_up]);
}

static void CS_PF_random(void)
{
    CS_G_FLOAT(Q1_OFS_RETURN) = (float)(rand() & 0x7fff) / 32768.0f;
}

static void CS_PF_error(void)
{
    Q1_CS_Fault("error(): %s", CS_G_STRING(Q1_OFS_PARM0));
}

static void CS_PF_vlen(void)
{
    const float *v = CS_G_VECTOR(Q1_OFS_PARM0);
    CS_G_FLOAT(Q1_OFS_RETURN) = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static void CS_PF_vectoyaw(void)
{
    const float *v = CS_G_VECTOR(Q1_OFS_PARM0);
    if (v[1] == 0.0f && v[0] == 0.0f) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
    } else {
        float yaw = atan2f(v[1], v[0]) * (180.0f / M_PIf);
        if (yaw < 0.0f) yaw += 360.0f;
        CS_G_FLOAT(Q1_OFS_RETURN) = yaw;
    }
}

static void CS_PF_vectoangles(void)
{
    const float *v = CS_G_VECTOR(Q1_OFS_PARM0);
    float yaw = 0.0f, pitch = 0.0f;
    if (v[1] == 0.0f && v[0] == 0.0f) {
        yaw = 0.0f;
        pitch = (v[2] > 0.0f) ? 90.0f : 270.0f;
    } else {
        yaw = atan2f(v[1], v[0]) * (180.0f / M_PIf);
        if (yaw < 0.0f) yaw += 360.0f;
        float fwd = sqrtf(v[0] * v[0] + v[1] * v[1]);
        pitch = atan2f(v[2], fwd) * (180.0f / M_PIf);
        if (pitch < 0.0f) pitch += 360.0f;
    }
    float *ret = CS_G_VECTOR(Q1_OFS_RETURN);
    ret[0] = pitch;
    ret[1] = yaw;
    ret[2] = 0.0f;
}

static void CS_PF_spawn(void)
{
    for (int i = 1; i < q1_csqc.max_edicts; i++) {
        if (!q1_csqc.edict_used[i]) {
            q1_csqc.edict_used[i] = true;
            memset(&q1_csqc.edicts[(size_t)i * q1_csqc.edict_words], 0,
                   (size_t)q1_csqc.edict_words * sizeof(float));
            if (i >= q1_csqc.num_edicts) q1_csqc.num_edicts = i + 1;
            CS_G_INT(Q1_OFS_RETURN) = i * q1_csqc.edict_words * 4;
            return;
        }
    }
    CS_G_INT(Q1_OFS_RETURN) = 0;
}

static void CS_PF_remove(void)
{
    int ofs = CS_G_INT(Q1_OFS_PARM0);
    int stride = q1_csqc.edict_words * 4;
    if (stride > 0 && ofs > 0) {
        int idx = ofs / stride;
        if (idx > 0 && idx < q1_csqc.max_edicts) {
            q1_csqc.edict_used[idx] = false;
        }
    }
}

static void CS_PF_ftos(void)
{
    float v = CS_G_FLOAT(Q1_OFS_PARM0);
    char buf[64];
    if (v == (float)(int)v) {
        Q_snprintf(buf, sizeof(buf), "%d", (int)v);
    } else {
        Q_snprintf(buf, sizeof(buf), "%5.1f", v);
    }
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_vtos(void)
{
    const float *v = CS_G_VECTOR(Q1_OFS_PARM0);
    char buf[96];
    Q_snprintf(buf, sizeof(buf), "'%5.1f %5.1f %5.1f'", v[0], v[1], v[2]);
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_rint(void)  { CS_G_FLOAT(Q1_OFS_RETURN) = floorf(CS_G_FLOAT(Q1_OFS_PARM0) + 0.5f); }
static void CS_PF_floor(void) { CS_G_FLOAT(Q1_OFS_RETURN) = floorf(CS_G_FLOAT(Q1_OFS_PARM0)); }
static void CS_PF_ceil(void)  { CS_G_FLOAT(Q1_OFS_RETURN) = ceilf(CS_G_FLOAT(Q1_OFS_PARM0)); }
static void CS_PF_fabs(void)  { CS_G_FLOAT(Q1_OFS_RETURN) = fabsf(CS_G_FLOAT(Q1_OFS_PARM0)); }
static void CS_PF_stof(void)  { CS_G_FLOAT(Q1_OFS_RETURN) = (float)atof(CS_G_STRING(Q1_OFS_PARM0)); }
static void CS_PF_pow(void)   { CS_G_FLOAT(Q1_OFS_RETURN) = powf(CS_G_FLOAT(Q1_OFS_PARM0), CS_G_FLOAT(Q1_OFS_PARM1)); }

static void CS_PF_mod(void)
{
    float a = CS_G_FLOAT(Q1_OFS_PARM0);
    float b = CS_G_FLOAT(Q1_OFS_PARM1);
    CS_G_FLOAT(Q1_OFS_RETURN) = (b != 0.0f) ? fmodf(a, b) : 0.0f;
}

static void CS_PF_min(void)
{
    float best = CS_G_FLOAT(Q1_OFS_PARM0);
    for (int i = 1; i < q1_csqc.argc; i++) {
        float v = CS_G_FLOAT(Q1_OFS_PARM0 + i * 3);
        if (v < best) best = v;
    }
    CS_G_FLOAT(Q1_OFS_RETURN) = best;
}

static void CS_PF_max(void)
{
    float best = CS_G_FLOAT(Q1_OFS_PARM0);
    for (int i = 1; i < q1_csqc.argc; i++) {
        float v = CS_G_FLOAT(Q1_OFS_PARM0 + i * 3);
        if (v > best) best = v;
    }
    CS_G_FLOAT(Q1_OFS_RETURN) = best;
}

static void CS_PF_bound(void)
{
    float lo = CS_G_FLOAT(Q1_OFS_PARM0);
    float val = CS_G_FLOAT(Q1_OFS_PARM1);
    float hi = CS_G_FLOAT(Q1_OFS_PARM2);
    if (val < lo) val = lo;
    if (val > hi) val = hi;
    CS_G_FLOAT(Q1_OFS_RETURN) = val;
}

static void CS_PF_cvar(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    cvar_t *cv = Cvar_FindVar(name);
    CS_G_FLOAT(Q1_OFS_RETURN) = cv ? cv->value : 0.0f;
}

static void CS_PF_cvar_string(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    cvar_t *cv = Cvar_FindVar(name);
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(cv ? cv->string : "");
}

static void CS_PF_cvar_set(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    const char *val  = CS_G_STRING(Q1_OFS_PARM1);
    if (name && name[0]) {
        Cvar_Set(name, val ? val : "");
    }
}

static void CS_PF_localcmd(void)
{
    const char *cmd = CS_G_STRING(Q1_OFS_PARM0);
    if (cmd && cmd[0]) {
#if USE_CLIENT
        Q1_CL_AddStuffText(cmd);
#endif
    }
}

static void CS_PF_clientcommand(void)
{
    const char *cmd = CS_G_STRING(Q1_OFS_PARM0);
    if (cmd && cmd[0]) {
#if USE_CLIENT
        if (q1_cls.state == Q1_CA_CONNECTED && !q1_cls.demoplayback) {
            SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
            SZ_WriteString(&q1_cls.message, cmd);
        }
#endif
    }
}

static void CS_PF_checkextension(void)
{
    const char *ext = CS_G_STRING(Q1_OFS_PARM0);
    bool ok = false;
    if (ext && ext[0]) {
        if (!Q_stricmp(ext, "EXT_CSQC") ||
            !Q_stricmp(ext, "DP_QC_STRING_FUNCTIONS") ||
            !Q_stricmp(ext, "DP_QC_SPRINTF") ||
            !Q_stricmp(ext, "DP_QC_MINMAXBOUND") ||
            !Q_stricmp(ext, "DP_QC_TOKENIZE_CONSOLE") ||
            !Q_stricmp(ext, "FTE_STRINGS") ||
            Q1_PR_HasExtension(ext)) {
            ok = true;
        }
    }
    CS_G_FLOAT(Q1_OFS_RETURN) = ok ? 1.0f : 0.0f;
}

static void CS_PF_strlen(void)
{
    CS_G_FLOAT(Q1_OFS_RETURN) = (float)strlen(CS_G_STRING(Q1_OFS_PARM0));
}

static void CS_PF_strcat(void)
{
    char buf[Q1_CSQC_TEMP_STRLEN];
    buf[0] = '\0';
    for (int i = 0; i < q1_csqc.argc; i++) {
        Q_strlcat(buf, CS_G_STRING(Q1_OFS_PARM0 + i * 3), sizeof(buf));
    }
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_substring(void)
{
    const char *s = CS_G_STRING(Q1_OFS_PARM0);
    int start = (int)CS_G_FLOAT(Q1_OFS_PARM1);
    int len   = (int)CS_G_FLOAT(Q1_OFS_PARM2);
    int slen  = (int)strlen(s);
    if (start < 0) start = slen + start;
    if (start < 0) start = 0;
    if (start >= slen || len == 0) {
        CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString("");
        return;
    }
    if (len < 0) len = slen - start + len + 1;
    if (len < 0) len = 0;
    if (start + len > slen) len = slen - start;
    if (len >= Q1_CSQC_TEMP_STRLEN) len = Q1_CSQC_TEMP_STRLEN - 1;
    char buf[Q1_CSQC_TEMP_STRLEN];
    memcpy(buf, s + start, (size_t)len);
    buf[len] = '\0';
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_stov(void)
{
    const char *s = CS_G_STRING(Q1_OFS_PARM0);
    vec3_t out = { 0.0f, 0.0f, 0.0f };
    while (*s == ' ' || *s == '\'' || *s == '"') s++;
    sscanf(s, "%f %f %f", &out[0], &out[1], &out[2]);
    VectorCopy(out, CS_G_VECTOR(Q1_OFS_RETURN));
}

static void CS_PF_strzone(void)
{
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_ZoneString(CS_G_STRING(Q1_OFS_PARM0));
}

static void CS_PF_strunzone(void)
{
    Q1_CS_UnzoneString(CS_G_INT(Q1_OFS_PARM0));
}

static void CS_PF_str2chr(void)
{
    const char *s = CS_G_STRING(Q1_OFS_PARM0);
    int idx = (int)CS_G_FLOAT(Q1_OFS_PARM1);
    int slen = (int)strlen(s);
    if (idx < 0) idx = slen + idx;
    if (idx < 0 || idx >= slen) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
    } else {
        CS_G_FLOAT(Q1_OFS_RETURN) = (float)(unsigned char)s[idx];
    }
}

static void CS_PF_chr2str(void)
{
    char buf[16];
    int n = 0;
    for (int i = 0; i < q1_csqc.argc && n < 8; i++) {
        int ch = (int)CS_G_FLOAT(Q1_OFS_PARM0 + i * 3) & 0xff;
        if (ch) buf[n++] = (char)ch;
    }
    buf[n] = '\0';
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_strconv(void)
{
    int ccase    = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    int redalpha = (int)CS_G_FLOAT(Q1_OFS_PARM1);
    int rednum   = (int)CS_G_FLOAT(Q1_OFS_PARM2);
    const char *src = CS_G_STRING(Q1_OFS_PARM3);

    char out[Q1_CSQC_TEMP_STRLEN];
    size_t i = 0;
    for (; src[i] && i + 1 < sizeof(out); i++) {
        unsigned char c = (unsigned char)src[i];
        unsigned char base = c & 0x7f;
        if (ccase == 1 && base >= 'A' && base <= 'Z') {
            c = (unsigned char)((c & 0x80) | (base - 'A' + 'a'));
            base = c & 0x7f;
        } else if (ccase == 2 && base >= 'a' && base <= 'z') {
            c = (unsigned char)((c & 0x80) | (base - 'a' + 'A'));
            base = c & 0x7f;
        }
        if ((base >= 'a' && base <= 'z') || (base >= 'A' && base <= 'Z')) {
            if (redalpha == 1)      c = base;
            else if (redalpha == 2) c = (unsigned char)(base | 0x80);
            else if (redalpha == 5) c = (unsigned char)(base | 0x80);
            else if (redalpha == 6) c = base;
        } else if (base >= '0' && base <= '9') {
            if (rednum == 1)      c = base;
            else if (rednum == 2) c = (unsigned char)(base | 0x80);
            else if (rednum == 3) c = (unsigned char)(18 + (base - '0'));
            else if (rednum == 4) c = (unsigned char)(146 + (base - '0'));
            else if (rednum == 5) c = (unsigned char)(18 + (base - '0'));
            else if (rednum == 6) c = (unsigned char)(146 + (base - '0'));
        }
        out[i] = (char)c;
    }
    out[i] = '\0';
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(out);
}

static void CS_PF_strpad(void)
{
    int pad = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    const char *src = CS_G_STRING(Q1_OFS_PARM1);
    char out[Q1_CSQC_TEMP_STRLEN];
    int slen = (int)strlen(src);
    int target = abs(pad);
    if (target >= Q1_CSQC_TEMP_STRLEN) target = Q1_CSQC_TEMP_STRLEN - 1;
    if (slen >= target) {
        Q_strlcpy(out, src, sizeof(out));
    } else if (pad < 0) {
        int spaces = target - slen;
        memset(out, ' ', (size_t)spaces);
        memcpy(out + spaces, src, (size_t)slen);
        out[target] = '\0';
    } else {
        memcpy(out, src, (size_t)slen);
        memset(out + slen, ' ', (size_t)(target - slen));
        out[target] = '\0';
    }
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(out);
}

static void CS_PF_sprintf(void)
{
    const char *fmt = CS_G_STRING(Q1_OFS_PARM0);
    char out[Q1_CSQC_TEMP_STRLEN];
    size_t oi = 0;
    int arg = 1;

    for (const char *p = fmt; *p && oi + 1 < sizeof(out); ) {
        if (*p != '%') {
            out[oi++] = *p++;
            continue;
        }
        p++;
        if (*p == '%') {
            out[oi++] = '%';
            p++;
            continue;
        }
        bool f_minus = false, f_plus = false, f_space = false, f_zero = false, f_hash = false;
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '0' || *p == '#') {
            if (*p == '-') f_minus = true;
            else if (*p == '+') f_plus = true;
            else if (*p == ' ') f_space = true;
            else if (*p == '0') f_zero = true;
            else if (*p == '#') f_hash = true;
            p++;
        }
        char width_buf[16];
        size_t wlen = 0;
        while (*p >= '0' && *p <= '9') {
            if (wlen + 1 < sizeof(width_buf)) width_buf[wlen++] = *p;
            p++;
        }
        width_buf[wlen] = '\0';
        bool has_prec = false;
        char prec_buf[16];
        size_t plen = 0;
        if (*p == '.') {
            has_prec = true;
            p++;
            while (*p >= '0' && *p <= '9') {
                if (plen + 1 < sizeof(prec_buf)) prec_buf[plen++] = *p;
                p++;
            }
        }
        prec_buf[plen] = '\0';

        char conv = *p ? *p++ : '\0';
        if (!conv) break;

        char spec[64];
        size_t si = 0;
        spec[si++] = '%';
        if (f_minus) spec[si++] = '-';
        if (conv == 'd' || conv == 'i' || conv == 'f' || conv == 'g' || conv == 'G' || conv == 'e' || conv == 'E') {
            if (f_plus) spec[si++] = '+';
            else if (f_space) spec[si++] = ' ';
        }
        if (f_hash && (conv == 'x' || conv == 'X' || conv == 'o' || conv == 'f' || conv == 'g' || conv == 'G' || conv == 'e' || conv == 'E')) {
            spec[si++] = '#';
        }
        if (f_zero && !f_minus && conv != 's' && conv != 'c' && conv != 'v') {
            spec[si++] = '0';
        }
        for (size_t wi = 0; wi < wlen && si + 2 < sizeof(spec); wi++) spec[si++] = width_buf[wi];
        if (has_prec && si + 2 < sizeof(spec)) {
            spec[si++] = '.';
            for (size_t pi = 0; pi < plen && si + 2 < sizeof(spec); pi++) spec[si++] = prec_buf[pi];
        }

        char piece[256];
        piece[0] = '\0';
        int ofs = Q1_OFS_PARM0 + arg * 3;
        bool has_arg = (arg < q1_csqc.argc);
        arg++;

        if (conv == 's') {
            spec[si++] = 's';
            spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, has_arg ? CS_G_STRING(ofs) : "");
        } else if (conv == 'd' || conv == 'i') {
            spec[si++] = 'd';
            spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, has_arg ? (int)CS_G_FLOAT(ofs) : 0);
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            spec[si++] = conv;
            spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, has_arg ? (unsigned)(int)CS_G_FLOAT(ofs) : 0u);
        } else if (conv == 'f' || conv == 'g' || conv == 'G' || conv == 'e' || conv == 'E') {
            spec[si++] = conv;
            spec[si] = '\0';
            Q_snprintf(piece, sizeof(piece), spec, has_arg ? (double)CS_G_FLOAT(ofs) : 0.0);
        } else if (conv == 'c') {
            piece[0] = has_arg ? (char)((int)CS_G_FLOAT(ofs) & 0xff) : ' ';
            piece[1] = '\0';
        } else if (conv == 'v') {
            const float *v = has_arg ? CS_G_VECTOR(ofs) : vec3_origin;
            Q_snprintf(piece, sizeof(piece), "%.1f %.1f %.1f", v[0], v[1], v[2]);
        } else {
            piece[0] = conv;
            piece[1] = '\0';
        }

        for (const char *q = piece; *q && oi + 1 < sizeof(out); q++) {
            out[oi++] = *q;
        }
    }
    out[oi] = '\0';
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(out);
}

static void CS_PF_tokenize_common(bool console_mode)
{
    const char *src = CS_G_STRING(Q1_OFS_PARM0);
    q1_csqc.tok_argc = 0;
    size_t bi = 0;
    const char *p = src;

    while (*p && q1_csqc.tok_argc < Q1_CSQC_MAX_TOKENS && bi + 1 < sizeof(q1_csqc.tok_buf)) {
        while (*p && (unsigned char)*p <= ' ') p++;
        if (!*p) break;
        if (console_mode && p[0] == '/' && p[1] == '/') break;

        if (*p == '"') {
            p++;
            q1_csqc.tok_argv[q1_csqc.tok_argc++] = &q1_csqc.tok_buf[bi];
            while (*p && *p != '"' && bi + 1 < sizeof(q1_csqc.tok_buf)) {
                q1_csqc.tok_buf[bi++] = *p++;
            }
            if (*p == '"') p++;
            q1_csqc.tok_buf[bi++] = '\0';
        } else {
            q1_csqc.tok_argv[q1_csqc.tok_argc++] = &q1_csqc.tok_buf[bi];
            while (*p && (unsigned char)*p > ' ' && bi + 1 < sizeof(q1_csqc.tok_buf)) {
                q1_csqc.tok_buf[bi++] = *p++;
            }
            q1_csqc.tok_buf[bi++] = '\0';
        }
    }
    CS_G_FLOAT(Q1_OFS_RETURN) = (float)q1_csqc.tok_argc;
}

static void CS_PF_tokenize(void)         { CS_PF_tokenize_common(false); }
static void CS_PF_tokenize_console(void) { CS_PF_tokenize_common(true); }

static void CS_PF_argv(void)
{
    int idx = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    if (idx < 0) idx = q1_csqc.tok_argc + idx;
    if (idx >= 0 && idx < q1_csqc.tok_argc) {
        CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(q1_csqc.tok_argv[idx]);
    } else {
        CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString("");
    }
}

/* --- CSQC Scene & Property builtins --- */

static void CS_PF_clearscene(void)
{
    q1_csqc.draw_engine_sbar = true;
    q1_csqc.draw_crosshair = true;
    q1_csqc.scene_rendered = false;
}

static void CS_PF_addentities(void)
{
    /* Engine already rendered all protocol entities in Q1_CL_RenderScene(). */
}

static void CS_PF_addentity(void)
{
    /* Additional custom CSQC entity draw hook (safe no-op for HUD-only CSQC). */
}

static void CS_PF_setproperty(void)
{
    int prop = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    switch (prop) {
    case Q1_VF_DRAWENGINESBAR:
        q1_csqc.draw_engine_sbar = (CS_G_FLOAT(Q1_OFS_PARM1) != 0.0f);
        break;
    case Q1_VF_DRAWCROSSHAIR:
        q1_csqc.draw_crosshair = (CS_G_FLOAT(Q1_OFS_PARM1) != 0.0f);
        break;
    default:
        break;
    }
}

static void CS_PF_getproperty(void)
{
    int prop = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    switch (prop) {
    case Q1_VF_MIN_X:
    case Q1_VF_MIN_Y:
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        break;
    case Q1_VF_SIZE_X:
        CS_G_FLOAT(Q1_OFS_RETURN) = q1_csqc.virt_w;
        break;
    case Q1_VF_SIZE_Y:
        CS_G_FLOAT(Q1_OFS_RETURN) = q1_csqc.virt_h;
        break;
    case Q1_VF_DRAWENGINESBAR:
        CS_G_FLOAT(Q1_OFS_RETURN) = q1_csqc.draw_engine_sbar ? 1.0f : 0.0f;
        break;
    case Q1_VF_DRAWCROSSHAIR:
        CS_G_FLOAT(Q1_OFS_RETURN) = q1_csqc.draw_crosshair ? 1.0f : 0.0f;
        break;
    default:
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        break;
    }
}

static void CS_PF_renderscene(void)
{
    q1_csqc.scene_rendered = true;
}

/* --- CSQC 2D Draw builtins --- */

static void CS_PF_iscachedpic(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    q1_cs_pic_t *p = Q1_CS_FindOrLoadPic(name, false);
    CS_G_FLOAT(Q1_OFS_RETURN) = (p && p->handle) ? 1.0f : 0.0f;
}

static void CS_PF_precache_pic(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    q1_cs_pic_t *p = Q1_CS_FindOrLoadPic(name, true);
    CS_G_INT(Q1_OFS_RETURN) = (p && p->handle) ? Q1_CS_TempString(p->name) : Q1_CS_TempString("");
}

static void CS_PF_freepic(void)
{
    /* Pic handles are managed by renderer registration sequences. */
}

static void CS_PF_draw_getimagesize(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    q1_cs_pic_t *p = Q1_CS_FindOrLoadPic(name, true);
    float *ret = CS_G_VECTOR(Q1_OFS_RETURN);
    if (p && p->handle) {
        ret[0] = (float)p->width;
        ret[1] = (float)p->height;
        ret[2] = 0.0f;
    } else {
        VectorClear(ret);
    }
}

static void CS_PF_drawcharacter(void)
{
    const float *pos  = CS_G_VECTOR(Q1_OFS_PARM0);
    int ch            = (int)CS_G_FLOAT(Q1_OFS_PARM1) & 0xff;
    const float *size = CS_G_VECTOR(Q1_OFS_PARM2);
    const float *rgb  = CS_G_VECTOR(Q1_OFS_PARM3);
    float alpha       = CS_G_FLOAT(Q1_OFS_PARM4);

    if (alpha <= 0.0f || size[0] <= 0.0f || size[1] <= 0.0f) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    q1_csqc.draw_calls++;
#if USE_CLIENT
    qhandle_t font = Q1_GetConcharsFont();
    if (font) {
        int x, y, w, h;
        Q1_CS_ScaleRect(pos[0], pos[1], size[0], size[1], &x, &y, &w, &h);
        R_DrawStretchChar(x, y, w, h, 0, ch, Q1_CS_MakeColor(rgb, alpha), font);
    }
#else
    (void)pos; (void)ch; (void)rgb;
#endif
    CS_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
}

static void CS_PF_drawstring_common(bool color_codes)
{
    const float *pos  = CS_G_VECTOR(Q1_OFS_PARM0);
    const char *text  = CS_G_STRING(Q1_OFS_PARM1);
    const float *size = CS_G_VECTOR(Q1_OFS_PARM2);
    const float *rgb  = CS_G_VECTOR(Q1_OFS_PARM3);
    float alpha       = CS_G_FLOAT(Q1_OFS_PARM4);

    if (!text || !text[0] || alpha <= 0.0f || size[0] <= 0.0f || size[1] <= 0.0f) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    q1_csqc.draw_calls++;
#if USE_CLIENT
    qhandle_t font = Q1_GetConcharsFont();
    if (font) {
        color_t col = Q1_CS_MakeColor(rgb, alpha);
        float cx = pos[0];
        float cy = pos[1];
        for (const char *p = text; *p; p++) {
            if (color_codes && p[0] == '^' && p[1] >= '0' && p[1] <= '9') {
                static const vec3_t q3_colors[10] = {
                    {0.1f,0.1f,0.1f}, {1.0f,0.2f,0.2f}, {0.2f,1.0f,0.2f}, {1.0f,1.0f,0.2f},
                    {0.3f,0.5f,1.0f}, {0.2f,1.0f,1.0f}, {1.0f,0.2f,1.0f}, {1.0f,1.0f,1.0f},
                    {0.7f,0.7f,0.7f}, {0.5f,0.5f,0.5f}
                };
                int ci = p[1] - '0';
                col = Q1_CS_MakeColor(q3_colors[ci], alpha);
                p++;
                continue;
            }
            if (*p == '\n') {
                cx = pos[0];
                cy += size[1];
                continue;
            }
            int x, y, w, h;
            Q1_CS_ScaleRect(cx, cy, size[0], size[1], &x, &y, &w, &h);
            R_DrawStretchChar(x, y, w, h, 0, (unsigned char)*p, col, font);
            cx += size[0];
        }
    }
#else
    (void)color_codes; (void)pos; (void)rgb;
#endif
    CS_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
}

static void CS_PF_drawstring(void)           { CS_PF_drawstring_common(false); }
static void CS_PF_drawcolorcodedstring(void) { CS_PF_drawstring_common(true); }

static void CS_PF_drawpic(void)
{
    const float *pos  = CS_G_VECTOR(Q1_OFS_PARM0);
    const char *pic   = CS_G_STRING(Q1_OFS_PARM1);
    const float *size = CS_G_VECTOR(Q1_OFS_PARM2);
    const float *rgb  = CS_G_VECTOR(Q1_OFS_PARM3);
    float alpha       = CS_G_FLOAT(Q1_OFS_PARM4);

    if (alpha <= 0.0f) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    q1_cs_pic_t *p = Q1_CS_FindOrLoadPic(pic, true);
    if (!p || !p->handle) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    float vw = (size[0] > 0.0f) ? size[0] : (float)p->width;
    float vh = (size[1] > 0.0f) ? size[1] : (float)p->height;
    q1_csqc.draw_calls++;
#if USE_CLIENT
    int x, y, w, h;
    Q1_CS_ScaleRect(pos[0], pos[1], vw, vh, &x, &y, &w, &h);
    R_DrawStretchPic(x, y, w, h, Q1_CS_MakeColor(rgb, alpha), p->handle);
#else
    (void)pos; (void)rgb; (void)vw; (void)vh;
#endif
    CS_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
}

static void CS_PF_drawsubpic(void)
{
    const float *pos     = CS_G_VECTOR(Q1_OFS_PARM0);
    const float *size    = CS_G_VECTOR(Q1_OFS_PARM1);
    const char *pic      = CS_G_STRING(Q1_OFS_PARM2);
    const float *srcpos  = CS_G_VECTOR(Q1_OFS_PARM3);
    const float *srcsize = CS_G_VECTOR(Q1_OFS_PARM4);
    const float *rgb     = CS_G_VECTOR(Q1_OFS_PARM5);
    float alpha          = CS_G_FLOAT(Q1_OFS_PARM6);

    if (alpha <= 0.0f) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    q1_cs_pic_t *p = Q1_CS_FindOrLoadPic(pic, true);
    if (!p || !p->handle) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    q1_csqc.draw_calls++;
#if USE_CLIENT
    int x, y, w, h;
    Q1_CS_ScaleRect(pos[0], pos[1], size[0], size[1], &x, &y, &w, &h);
    R_DrawStretchSubPic(x, y, w, h,
                        srcpos[0], srcpos[1],
                        srcpos[0] + srcsize[0], srcpos[1] + srcsize[1],
                        Q1_CS_MakeColor(rgb, alpha), p->handle);
#else
    (void)pos; (void)size; (void)srcpos; (void)srcsize; (void)rgb;
#endif
    CS_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
}

static void CS_PF_drawfill(void)
{
    const float *pos  = CS_G_VECTOR(Q1_OFS_PARM0);
    const float *size = CS_G_VECTOR(Q1_OFS_PARM1);
    const float *rgb  = CS_G_VECTOR(Q1_OFS_PARM2);
    float alpha       = CS_G_FLOAT(Q1_OFS_PARM3);

    if (alpha <= 0.0f || size[0] <= 0.0f || size[1] <= 0.0f) {
        CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
        return;
    }

    q1_csqc.draw_calls++;
#if USE_CLIENT
    int x, y, w, h;
    Q1_CS_ScaleRect(pos[0], pos[1], size[0], size[1], &x, &y, &w, &h);
    R_DrawFill32(x, y, w, h, Q1_CS_MakeColor(rgb, alpha));
#else
    (void)pos; (void)rgb;
#endif
    CS_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
}

static void CS_PF_drawline(void)
{
    /* Minimal horizontal/vertical segment fallback via R_DrawFill32 */
    float width       = max(1.0f, CS_G_FLOAT(Q1_OFS_PARM0));
    const float *p0   = CS_G_VECTOR(Q1_OFS_PARM1);
    const float *p1   = CS_G_VECTOR(Q1_OFS_PARM2);
    const float *rgb  = CS_G_VECTOR(Q1_OFS_PARM3);
    float alpha       = CS_G_FLOAT(Q1_OFS_PARM4);

    if (alpha <= 0.0f) return;
    q1_csqc.draw_calls++;
#if USE_CLIENT
    float x0 = min(p0[0], p1[0]), y0 = min(p0[1], p1[1]);
    float dw = max(width, fabsf(p1[0] - p0[0]));
    float dh = max(width, fabsf(p1[1] - p0[1]));
    int x, y, w, h;
    Q1_CS_ScaleRect(x0, y0, dw, dh, &x, &y, &w, &h);
    R_DrawFill32(x, y, w, h, Q1_CS_MakeColor(rgb, alpha));
#else
    (void)width; (void)p0; (void)p1; (void)rgb;
#endif
}

static void CS_PF_drawsetcliparea(void)
{
#if USE_CLIENT
    int x, y, w, h;
    Q1_CS_ScaleRect(CS_G_FLOAT(Q1_OFS_PARM0), CS_G_FLOAT(Q1_OFS_PARM1),
                    CS_G_FLOAT(Q1_OFS_PARM2), CS_G_FLOAT(Q1_OFS_PARM3),
                    &x, &y, &w, &h);
    clipRect_t clip = { x, y, x + w, y + h };
    R_SetClipRect(&clip);
#endif
}

static void CS_PF_drawresetcliparea(void)
{
#if USE_CLIENT
    R_SetClipRect(NULL);
#endif
}

static void CS_PF_stringwidth(void)
{
    const char *text = CS_G_STRING(Q1_OFS_PARM0);
    bool allow_colors = (CS_G_FLOAT(Q1_OFS_PARM1) != 0.0f);
    float char_w = (q1_csqc.argc >= 3 && CS_G_VECTOR(Q1_OFS_PARM2)[0] > 0.0f)
                       ? CS_G_VECTOR(Q1_OFS_PARM2)[0]
                       : 8.0f;
    int chars = 0;
    for (const char *p = text; *p; p++) {
        if (allow_colors && p[0] == '^' && p[1] >= '0' && p[1] <= '9') {
            p++;
            continue;
        }
        chars++;
    }
    CS_G_FLOAT(Q1_OFS_RETURN) = (float)chars * char_w;
}

/* --- CSQC Stat, Player, ServerInfo & Console builtins --- */

static int Q1_CS_ReadStatInt(int stat)
{
    if (stat < 0 || stat >= Q1_MAX_CL_STATS) return 0;
#if USE_CLIENT
    if (stat == 15) return q1_cl.items;
    if (stat == 16) return (int)q1_cl.viewheight;
    if (stat == 21) return 1;
    if (stat == 25) return (int)q1_cl.idealpitch;
    return q1_cl.stats[stat];
#else
    return q1_csqc_test_stats[stat];
#endif
}

static void CS_PF_getstati(void)
{
    int stat = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    int val = Q1_CS_ReadStatInt(stat);
    if (q1_csqc.argc >= 3) {
        int first = (int)CS_G_FLOAT(Q1_OFS_PARM1);
        int count = (int)CS_G_FLOAT(Q1_OFS_PARM2);
        if (first >= 0 && first < 32 && count > 0 && count <= 32) {
            uint32_t mask = (count == 32) ? 0xFFFFFFFFu : ((1u << count) - 1u);
            val = (int)(((uint32_t)val >> first) & mask);
        }
    }
    CS_G_FLOAT(Q1_OFS_RETURN) = (float)val;
}

static void CS_PF_getstatf(void)
{
    int stat = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    int32_t bits = Q1_CS_ReadStatInt(stat);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    CS_G_FLOAT(Q1_OFS_RETURN) = f;
}

static void CS_PF_getstats(void)
{
    int stat = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    if (stat < 0 || stat >= Q1_MAX_CL_STATS) {
        CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString("");
        return;
    }
#if USE_CLIENT
    /* String stats currently stored in q1_csqc_test_stat_strs / client stat strings */
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(q1_csqc_test_stat_strs[stat]);
#else
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(q1_csqc_test_stat_strs[stat]);
#endif
}

static void CS_PF_print(void)
{
    char out[1024];
    out[0] = '\0';
    for (int i = 0; i < q1_csqc.argc; i++) {
        Q_strlcat(out, CS_G_STRING(Q1_OFS_PARM0 + i * 3), sizeof(out));
    }
    Com_Printf("%s", out);
}

static void CS_PF_cprint(void)
{
    char out[1024];
    out[0] = '\0';
    for (int i = 0; i < q1_csqc.argc; i++) {
        Q_strlcat(out, CS_G_STRING(Q1_OFS_PARM0 + i * 3), sizeof(out));
    }
#if USE_CLIENT
    Q1_CL_CenterPrint(out);
#endif
}

static void CS_PF_getplayerkeyvalue(void)
{
    int slot = (int)CS_G_FLOAT(Q1_OFS_PARM0);
    const char *key = CS_G_STRING(Q1_OFS_PARM1);
    char buf[128] = "";
#if USE_CLIENT
    if (slot < 0) {
        /* Negative slot queries sorted scoreboard rank: map to active player */
        int target = (-slot) - 1;
        int seen = 0;
        slot = -1;
        for (int i = 0; i < q1_cl.maxclients && i < Q1_MAX_SCOREBOARD; i++) {
            if (q1_cl.scores[i].name[0]) {
                if (seen == target) {
                    slot = i;
                    break;
                }
                seen++;
            }
        }
    }
    if (slot >= 0 && slot < Q1_MAX_SCOREBOARD) {
        const q1_scoreboard_t *sc = &q1_cl.scores[slot];
        if (!Q_stricmp(key, "name")) {
            Q_strlcpy(buf, sc->name, sizeof(buf));
        } else if (!Q_stricmp(key, "frags")) {
            Q_snprintf(buf, sizeof(buf), "%d", sc->frags);
        } else if (!Q_stricmp(key, "topcolor")) {
            Q_snprintf(buf, sizeof(buf), "%d", (sc->colors >> 4) & 15);
        } else if (!Q_stricmp(key, "bottomcolor")) {
            Q_snprintf(buf, sizeof(buf), "%d", sc->colors & 15);
        } else if (!Q_stricmp(key, "colors")) {
            Q_snprintf(buf, sizeof(buf), "%d", sc->colors);
        } else if (!Q_stricmp(key, "ping")) {
            Q_strlcpy(buf, "0", sizeof(buf));
        } else if (!Q_stricmp(key, "viewentity")) {
            Q_snprintf(buf, sizeof(buf), "%d", slot + 1);
        }
    }
#else
    (void)slot; (void)key;
#endif
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_serverkey(void)
{
    const char *key = CS_G_STRING(Q1_OFS_PARM0);
    char buf[128] = "";
#if USE_CLIENT
    if (!Q_stricmp(key, "hostname")) {
        cvar_t *hn = Cvar_FindVar("hostname");
        Q_strlcpy(buf, hn ? hn->string : "fnTech2 Quake", sizeof(buf));
    } else if (!Q_stricmp(key, "mapname")) {
        Q_strlcpy(buf, q1_cl.levelname, sizeof(buf));
    } else if (!Q_stricmp(key, "maxclients")) {
        Q_snprintf(buf, sizeof(buf), "%d", q1_cl.maxclients);
    } else if (!Q_stricmp(key, "protocol")) {
        Q_snprintf(buf, sizeof(buf), "%d", q1_cl.protocol);
    }
#else
    (void)key;
#endif
    CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(buf);
}

static void CS_PF_registercommand(void)
{
    const char *name = CS_G_STRING(Q1_OFS_PARM0);
    if (!name || !name[0]) return;
    for (int i = 0; i < q1_csqc.num_reg_cmds; i++) {
        if (!Q_stricmp(q1_csqc.reg_cmds[i], name)) return;
    }
    if (q1_csqc.num_reg_cmds < Q1_CSQC_MAX_CMDS) {
        Q_strlcpy(q1_csqc.reg_cmds[q1_csqc.num_reg_cmds++], name, sizeof(q1_csqc.reg_cmds[0]));
    }
}

static void CS_PF_isserver(void)
{
#if USE_CLIENT
    CS_G_FLOAT(Q1_OFS_RETURN) = q1_sv.active ? 1.0f : 0.0f;
#else
    CS_G_FLOAT(Q1_OFS_RETURN) = 1.0f;
#endif
}

static void CS_PF_isdemo(void)
{
#if USE_CLIENT
    CS_G_FLOAT(Q1_OFS_RETURN) = q1_cls.demoplayback ? 1.0f : 0.0f;
#else
    CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f;
#endif
}

static void CS_PF_ReadZero(void)   { CS_G_FLOAT(Q1_OFS_RETURN) = 0.0f; }
static void CS_PF_ReadString(void) { CS_G_INT(Q1_OFS_RETURN) = Q1_CS_TempString(""); }

static void CS_PF_Noop(void)
{
    CS_G_INT(Q1_OFS_RETURN) = 0;
}

static q1_builtin_t q1_cs_builtins[Q1_CSQC_MAX_BUILTINS] = {
    [1]   = CS_PF_makevectors,
    [7]   = CS_PF_random,
    [10]  = CS_PF_error,
    [11]  = CS_PF_error,
    [12]  = CS_PF_vlen,
    [13]  = CS_PF_vectoyaw,
    [14]  = CS_PF_spawn,
    [15]  = CS_PF_remove,
    [26]  = CS_PF_ftos,
    [27]  = CS_PF_vtos,
    [36]  = CS_PF_rint,
    [37]  = CS_PF_floor,
    [38]  = CS_PF_ceil,
    [43]  = CS_PF_fabs,
    [45]  = CS_PF_cvar,
    [46]  = CS_PF_localcmd,
    [51]  = CS_PF_vectoangles,
    [72]  = CS_PF_cvar_set,
    [81]  = CS_PF_stof,
    [94]  = CS_PF_min,
    [95]  = CS_PF_max,
    [96]  = CS_PF_bound,
    [97]  = CS_PF_pow,
    [99]  = CS_PF_checkextension,
    [114] = CS_PF_strlen,
    [115] = CS_PF_strcat,
    [116] = CS_PF_substring,
    [117] = CS_PF_stov,
    [118] = CS_PF_strzone,
    [119] = CS_PF_strunzone,
    [222] = CS_PF_str2chr,
    [223] = CS_PF_chr2str,
    [224] = CS_PF_strconv,
    [225] = CS_PF_strpad,
    [245] = CS_PF_mod,
    [300] = CS_PF_clearscene,
    [301] = CS_PF_addentities,
    [302] = CS_PF_addentity,
    [303] = CS_PF_setproperty,
    [304] = CS_PF_renderscene,
    [309] = CS_PF_getproperty,
    [315] = CS_PF_drawline,
    [316] = CS_PF_iscachedpic,
    [317] = CS_PF_precache_pic,
    [318] = CS_PF_draw_getimagesize,
    [319] = CS_PF_freepic,
    [320] = CS_PF_drawcharacter,
    [321] = CS_PF_drawstring,
    [322] = CS_PF_drawpic,
    [323] = CS_PF_drawfill,
    [324] = CS_PF_drawsetcliparea,
    [325] = CS_PF_drawresetcliparea,
    [326] = CS_PF_drawcolorcodedstring,
    [327] = CS_PF_stringwidth,
    [328] = CS_PF_drawsubpic,
    [330] = CS_PF_getstati,
    [331] = CS_PF_getstatf,
    [332] = CS_PF_getstats,
    [338] = CS_PF_cprint,
    [339] = CS_PF_print,
    [348] = CS_PF_getplayerkeyvalue,
    [352] = CS_PF_registercommand,
    [354] = CS_PF_serverkey,
    [360] = CS_PF_ReadZero,
    [361] = CS_PF_ReadZero,
    [362] = CS_PF_ReadZero,
    [363] = CS_PF_ReadZero,
    [364] = CS_PF_ReadZero,
    [365] = CS_PF_ReadZero,
    [366] = CS_PF_ReadString,
    [367] = CS_PF_ReadZero,
    [440] = CS_PF_clientcommand,
    [441] = CS_PF_tokenize,
    [442] = CS_PF_argv,
    [443] = CS_PF_isserver,
    [444] = CS_PF_getplayerkeyvalue,
    [448] = CS_PF_cvar_string,
    [471] = CS_PF_isdemo,
    [514] = CS_PF_tokenize_console,
    [627] = CS_PF_sprintf,
};

/* =========================================================================
 * Bytecode Interpreter (Isolated CSQC VM)
 * ========================================================================= */

static int Q1_CS_EnterFunction(q1_dfunction_t *f)
{
    if (q1_csqc.depth >= Q1_CSQC_MAX_STACK) {
        Q1_CS_Fault("stack overflow");
    }
    q1_csqc.stack[q1_csqc.depth].s = q1_csqc.xstatement;
    q1_csqc.stack[q1_csqc.depth].f = q1_csqc.xfunction;
    q1_csqc.depth++;

    int c = f->locals;
    if (c < 0 || q1_csqc.localstack_used + c > Q1_CSQC_LOCALSTACK) {
        Q1_CS_Fault("localstack overflow");
    }
    if (f->parm_start < 0 || f->parm_start > q1_csqc.num_globals || c > q1_csqc.num_globals - f->parm_start) {
        Q1_CS_Fault("function local range out of bounds");
    }

    for (int i = 0; i < c; i++) {
        q1_csqc.localstack[q1_csqc.localstack_used + i] =
            ((int32_t *)q1_csqc.globals)[f->parm_start + i];
    }
    q1_csqc.localstack_used += c;

    int o = f->parm_start;
    for (int i = 0; i < f->numparms && i < Q1_MAX_PARMS; i++) {
        for (int j = 0; j < f->parm_size[i]; j++) {
            if (o < q1_csqc.num_globals && (Q1_OFS_PARM0 + i * 3 + j) < q1_csqc.num_globals) {
                ((int32_t *)q1_csqc.globals)[o] =
                    ((int32_t *)q1_csqc.globals)[Q1_OFS_PARM0 + i * 3 + j];
            }
            o++;
        }
    }

    q1_csqc.xfunction = f;
    return f->first_statement - 1;
}

static int Q1_CS_LeaveFunction(void)
{
    if (q1_csqc.depth <= 0) {
        Q1_CS_Fault("stack underflow");
    }
    q1_dfunction_t *f = q1_csqc.xfunction;
    int c = f->locals;
    q1_csqc.localstack_used -= c;
    if (q1_csqc.localstack_used < 0) {
        Q1_CS_Fault("localstack underflow");
    }
    for (int i = 0; i < c; i++) {
        ((int32_t *)q1_csqc.globals)[f->parm_start + i] =
            q1_csqc.localstack[q1_csqc.localstack_used + i];
    }
    q1_csqc.depth--;
    q1_csqc.xfunction = q1_csqc.stack[q1_csqc.depth].f;
    return q1_csqc.stack[q1_csqc.depth].s;
}

static q_unused q1_eval_t *Q1_CS_GlobalPtr(int32_t ofs)
{
    if (ofs < 0 || ofs >= q1_csqc.num_globals) {
        Q1_CS_Fault("global offset %d out of range [0..%d)", ofs, q1_csqc.num_globals);
    }
    return (q1_eval_t *)&q1_csqc.globals[ofs];
}

static q1_eval_t *Q1_CS_EdictFieldPtr(int32_t ent_byte_ofs, int32_t field_word_ofs, int need_words)
{
    int stride_bytes = q1_csqc.edict_words * 4;
    if (stride_bytes <= 0 || ent_byte_ofs < 0 || (ent_byte_ofs % stride_bytes) != 0) {
        Q1_CS_Fault("invalid CSQC entity handle %d", ent_byte_ofs);
    }
    int ent_idx = ent_byte_ofs / stride_bytes;
    if (ent_idx < 0 || ent_idx >= q1_csqc.max_edicts ||
        field_word_ofs < 0 || field_word_ofs + need_words > q1_csqc.edict_words) {
        Q1_CS_Fault("CSQC entity field out of bounds (ent=%d field=%d)", ent_idx, field_word_ofs);
    }
    return (q1_eval_t *)&q1_csqc.edicts[(size_t)ent_idx * q1_csqc.edict_words + field_word_ofs];
}

static q1_eval_t *Q1_CS_FieldAddrPtr(int32_t byte_ptr, int need_words)
{
    int word_ofs = byte_ptr / 4;
    int total_words = q1_csqc.max_edicts * q1_csqc.edict_words;
    if (byte_ptr < 0 || (byte_ptr & 3) != 0 || word_ofs + need_words > total_words) {
        Q1_CS_Fault("CSQC field pointer %d out of bounds", byte_ptr);
    }
    if (q1_csqc.edict_words > 0 && (word_ofs % q1_csqc.edict_words) + need_words > q1_csqc.edict_words) {
        Q1_CS_Fault("CSQC field pointer %d crosses edict boundary", byte_ptr);
    }
    return (q1_eval_t *)&q1_csqc.edicts[word_ofs];
}

static bool Q1_CS_ExecuteProgram(q1_func_t fnum)
{
    if (!q1_csqc.active || q1_csqc.faulted) return false;
    if (fnum <= 0 || fnum >= q1_csqc.header.numfunctions) return false;

    q1_dfunction_t *f = &q1_csqc.functions[fnum];
    if (f->first_statement < 0) return false;

    int exitdepth = q1_csqc.depth;
    q1_csqc.in_exec = true;
    if (setjmp(q1_csqc.abort_jmp) != 0) {
        q1_csqc.in_exec = false;
        q1_csqc.depth = 0;
        q1_csqc.localstack_used = 0;
        return false;
    }

    int s = Q1_CS_EnterFunction(f);
    int runaway = Q1_CSQC_MAX_RUNAWAY;

    for (;;) {
        s++;
        if (s < 0 || s >= q1_csqc.header.numstatements) {
            Q1_CS_Fault("statement index %d out of range", s);
        }
        if (--runaway <= 0) {
            Q1_CS_Fault("runaway loop counter exceeded");
        }

        q1_csqc.xstatement = s;
        const q1_dstatement32_t *st = &q1_csqc.statements[s];
        uint32_t op = st->op;

        /* Fast bounds check for standard operand pointers */
        q1_eval_t *a = (st->a >= 0 && st->a < q1_csqc.num_globals) ? (q1_eval_t *)&q1_csqc.globals[st->a] : NULL;
        q1_eval_t *b = (st->b >= 0 && st->b < q1_csqc.num_globals) ? (q1_eval_t *)&q1_csqc.globals[st->b] : NULL;
        q1_eval_t *c = (st->c >= 0 && st->c < q1_csqc.num_globals) ? (q1_eval_t *)&q1_csqc.globals[st->c] : NULL;
        const bool av = (a && st->a + 2 < q1_csqc.num_globals);
        const bool bv = (b && st->b + 2 < q1_csqc.num_globals);
        const bool cv = (c && st->c + 2 < q1_csqc.num_globals);

        switch (op) {
        case Q1_OP_DONE:
        case Q1_OP_RETURN:
            if (a) {
                q1_csqc.globals[Q1_OFS_RETURN + 0] = a->vector[0];
                if (st->a + 2 < q1_csqc.num_globals) {
                    q1_csqc.globals[Q1_OFS_RETURN + 1] = a->vector[1];
                    q1_csqc.globals[Q1_OFS_RETURN + 2] = a->vector[2];
                }
            }
            s = Q1_CS_LeaveFunction();
            if (q1_csqc.depth == exitdepth) {
                q1_csqc.in_exec = false;
                return true;
            }
            break;

        case Q1_OP_ADD_F: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = a->_float + b->_float; break;
        case Q1_OP_ADD_V: if (!av || !bv || !cv) Q1_CS_Fault("bad opnd"); VectorAdd(a->vector, b->vector, c->vector); break;
        case Q1_OP_SUB_F: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = a->_float - b->_float; break;
        case Q1_OP_SUB_V: if (!av || !bv || !cv) Q1_CS_Fault("bad opnd"); VectorSubtract(a->vector, b->vector, c->vector); break;
        case Q1_OP_MUL_F: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = a->_float * b->_float; break;
        case Q1_OP_MUL_V: if (!av || !bv || !c) Q1_CS_Fault("bad opnd"); c->_float = DotProduct(a->vector, b->vector); break;
        case Q1_OP_MUL_FV: if (!a || !bv || !cv) Q1_CS_Fault("bad opnd"); VectorScale(b->vector, a->_float, c->vector); break;
        case Q1_OP_MUL_VF: if (!av || !b || !cv) Q1_CS_Fault("bad opnd"); VectorScale(a->vector, b->_float, c->vector); break;
        case Q1_OP_DIV_F: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (b->_float != 0.0f) ? (a->_float / b->_float) : 0.0f; break;
        case Q1_OP_DIV_VF: if (!av || !b || !cv) Q1_CS_Fault("bad opnd"); {
            float inv = (b->_float != 0.0f) ? (1.0f / b->_float) : 0.0f;
            VectorScale(a->vector, inv, c->vector);
            break;
        }
        case Q1_OP_BITAND: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (float)((int)a->_float & (int)b->_float); break;
        case Q1_OP_BITOR:  if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (float)((int)a->_float | (int)b->_float); break;

        case Q1_OP_GE: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float >= b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_LE: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float <= b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_GT: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float >  b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_LT: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float <  b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_AND: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float && b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_OR:  if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float || b->_float) ? 1.0f : 0.0f; break;

        case Q1_OP_NOT_F:   if (!a || !c) Q1_CS_Fault("bad opnd"); c->_float = (!a->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_NOT_V:   if (!av || !c) Q1_CS_Fault("bad opnd"); c->_float = (!a->vector[0] && !a->vector[1] && !a->vector[2]) ? 1.0f : 0.0f; break;
        case Q1_OP_NOT_S:   if (!a || !c) Q1_CS_Fault("bad opnd"); c->_float = (!a->string || !Q1_CS_GetString(a->string)[0]) ? 1.0f : 0.0f; break;
        case Q1_OP_NOT_FNC:
        case Q1_OP_NOT_ENT: if (!a || !c) Q1_CS_Fault("bad opnd"); c->_float = (!a->_int) ? 1.0f : 0.0f; break;

        case Q1_OP_EQ_F:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float == b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_EQ_V:   if (!av || !bv || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->vector[0] == b->vector[0] && a->vector[1] == b->vector[1] && a->vector[2] == b->vector[2]) ? 1.0f : 0.0f; break;
        case Q1_OP_EQ_S:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->string == b->string || !strcmp(Q1_CS_GetString(a->string), Q1_CS_GetString(b->string))) ? 1.0f : 0.0f; break;
        case Q1_OP_EQ_E:
        case Q1_OP_EQ_FNC: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_int == b->_int) ? 1.0f : 0.0f; break;

        case Q1_OP_NE_F:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_float != b->_float) ? 1.0f : 0.0f; break;
        case Q1_OP_NE_V:   if (!av || !bv || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->vector[0] != b->vector[0] || a->vector[1] != b->vector[1] || a->vector[2] != b->vector[2]) ? 1.0f : 0.0f; break;
        case Q1_OP_NE_S:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->string != b->string && strcmp(Q1_CS_GetString(a->string), Q1_CS_GetString(b->string)) != 0) ? 1.0f : 0.0f; break;
        case Q1_OP_NE_E:
        case Q1_OP_NE_FNC: if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_float = (a->_int != b->_int) ? 1.0f : 0.0f; break;

        case Q1_OP_STORE_F:
        case Q1_OP_STORE_ENT:
        case Q1_OP_STORE_FLD:
        case Q1_OP_STORE_S:
        case Q1_OP_STORE_FNC:
        case Q1_OP_STORE_I:
            if (!a || !b) Q1_CS_Fault("bad opnd");
            b->_int = a->_int;
            break;
        case Q1_OP_STORE_V:
            if (!av || !bv) Q1_CS_Fault("bad opnd");
            VectorCopy(a->vector, b->vector);
            break;

        case Q1_OP_STOREP_F:
        case Q1_OP_STOREP_ENT:
        case Q1_OP_STOREP_FLD:
        case Q1_OP_STOREP_S:
        case Q1_OP_STOREP_FNC:
        case Q1_OP_STOREP_I:
            if (!a || !b) Q1_CS_Fault("bad opnd");
            Q1_CS_FieldAddrPtr(b->_int, 1)->_int = a->_int;
            break;
        case Q1_OP_STOREP_V:
            if (!av || !b) Q1_CS_Fault("bad opnd");
            VectorCopy(a->vector, Q1_CS_FieldAddrPtr(b->_int, 3)->vector);
            break;

        case Q1_OP_ADDRESS:
            if (!a || !b || !c) Q1_CS_Fault("bad opnd");
            (void)Q1_CS_EdictFieldPtr(a->edict, b->_int, 1);
            c->_int = a->edict + b->_int * 4;
            break;

        case Q1_OP_LOAD_F:
        case Q1_OP_LOAD_FLD:
        case Q1_OP_LOAD_ENT:
        case Q1_OP_LOAD_S:
        case Q1_OP_LOAD_FNC:
        case Q1_OP_LOAD_I:
            if (!a || !b || !c) Q1_CS_Fault("bad opnd");
            c->_int = Q1_CS_EdictFieldPtr(a->edict, b->_int, 1)->_int;
            break;
        case Q1_OP_LOAD_V:
            if (!a || !b || !cv) Q1_CS_Fault("bad opnd");
            VectorCopy(Q1_CS_EdictFieldPtr(a->edict, b->_int, 3)->vector, c->vector);
            break;

        case Q1_OP_IFNOT:
            if (!a) Q1_CS_Fault("bad opnd");
            if (!a->_int) s += st->b - 1;
            break;
        case Q1_OP_IF:
            if (!a) Q1_CS_Fault("bad opnd");
            if (a->_int) s += st->b - 1;
            break;
        case Q1_OP_IFNOT_F:
            if (!a) Q1_CS_Fault("bad opnd");
            if (!a->_float) s += st->b - 1;
            break;
        case Q1_OP_IF_F:
            if (!a) Q1_CS_Fault("bad opnd");
            if (a->_float) s += st->b - 1;
            break;
        case Q1_OP_IFNOT_S:
            if (!a) Q1_CS_Fault("bad opnd");
            if (!a->string || !Q1_CS_GetString(a->string)[0]) s += st->b - 1;
            break;
        case Q1_OP_IF_S:
            if (!a) Q1_CS_Fault("bad opnd");
            if (a->string && Q1_CS_GetString(a->string)[0]) s += st->b - 1;
            break;
        case Q1_OP_GOTO:
            s += st->a - 1;
            break;

        case Q1_OP_CALL0:
        case Q1_OP_CALL1:
        case Q1_OP_CALL2:
        case Q1_OP_CALL3:
        case Q1_OP_CALL4:
        case Q1_OP_CALL5:
        case Q1_OP_CALL6:
        case Q1_OP_CALL7:
        case Q1_OP_CALL8: {
            if (!a) Q1_CS_Fault("bad call opnd");
            q1_csqc.argc = (int)(op - Q1_OP_CALL0);
            int fn = a->function;
            if (fn <= 0 || fn >= q1_csqc.header.numfunctions) {
                Q1_CS_Fault("NULL or out-of-range function call (%d)", fn);
            }
            q1_dfunction_t *nf = &q1_csqc.functions[fn];
            if (nf->first_statement < 0) {
                int bn = -nf->first_statement;
                q1_builtin_t bfn = (bn > 0 && bn < Q1_CSQC_MAX_BUILTINS) ? q1_cs_builtins[bn] : NULL;
                if (bfn) {
                    bfn();
                } else {
                    Com_DPrintf("Q1 CSQC: unimplemented builtin #%d (%s)\n", bn, Q1_CS_GetString(nf->s_name));
                    CS_PF_Noop();
                }
            } else {
                s = Q1_CS_EnterFunction(nf);
            }
            break;
        }

        /* Extended integer & compound-assignment FTE opcodes */
        case Q1_OP_ADD_I:      if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int + b->_int; break;
        case Q1_OP_SUB_I:      if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int - b->_int; break;
        case Q1_OP_MUL_I:      if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int * b->_int; break;
        case Q1_OP_DIV_I:
            if (!a || !b || !c) Q1_CS_Fault("bad opnd");
            if (b->_int == 0)
                c->_int = 0;
            else if (a->_int == INT32_MIN && b->_int == -1)
                c->_int = INT32_MIN;
            else
                c->_int = a->_int / b->_int;
            break;
        case Q1_OP_BITAND_I:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int & b->_int; break;
        case Q1_OP_BITOR_I:    if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int | b->_int; break;
        case Q1_OP_BITXOR_I:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int ^ b->_int; break;
        case Q1_OP_LSHIFT_I:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (int32_t)((uint32_t)a->_int << (b->_int & 31)); break;
        case Q1_OP_RSHIFT_I:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = a->_int >> (b->_int & 31); break;
        case Q1_OP_RSHIFT_U:   if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (int32_t)((uint32_t)a->_int >> (b->_int & 31)); break;
        case Q1_OP_CONV_ITOF:  if (!a || !c) Q1_CS_Fault("bad opnd"); c->_float = (float)a->_int; break;
        case Q1_OP_CONV_FTOI:  if (!a || !c) Q1_CS_Fault("bad opnd"); c->_int = (int32_t)a->_float; break;
        case Q1_OP_STORE_IF:   if (!a || !b) Q1_CS_Fault("bad opnd"); b->_float = (float)a->_int; break;
        case Q1_OP_STORE_FI:   if (!a || !b) Q1_CS_Fault("bad opnd"); b->_int = (int32_t)a->_float; break;
        case Q1_OP_EQ_I:       if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (a->_int == b->_int) ? 1 : 0; break;
        case Q1_OP_NE_I:       if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (a->_int != b->_int) ? 1 : 0; break;
        case Q1_OP_LE_I:       if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (a->_int <= b->_int) ? 1 : 0; break;
        case Q1_OP_GE_I:       if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (a->_int >= b->_int) ? 1 : 0; break;
        case Q1_OP_LT_I:       if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (a->_int <  b->_int) ? 1 : 0; break;
        case Q1_OP_GT_I:       if (!a || !b || !c) Q1_CS_Fault("bad opnd"); c->_int = (a->_int >  b->_int) ? 1 : 0; break;
        case Q1_OP_NOT_I:      if (!a || !c) Q1_CS_Fault("bad opnd"); c->_int = (!a->_int) ? 1 : 0; break;
        case Q1_OP_ADDSTORE_F: if (!a || !b) Q1_CS_Fault("bad opnd"); b->_float += a->_float; break;
        case Q1_OP_SUBSTORE_F: if (!a || !b) Q1_CS_Fault("bad opnd"); b->_float -= a->_float; break;
        case Q1_OP_MULSTORE_F: if (!a || !b) Q1_CS_Fault("bad opnd"); b->_float *= a->_float; break;
        case Q1_OP_DIVSTORE_F: if (!a || !b) Q1_CS_Fault("bad opnd"); if (a->_float != 0.0f) b->_float /= a->_float; break;
        case Q1_OP_ADDSTORE_V: if (!av || !bv) Q1_CS_Fault("bad opnd"); VectorAdd(b->vector, a->vector, b->vector); break;
        case Q1_OP_SUBSTORE_V: if (!av || !bv) Q1_CS_Fault("bad opnd"); VectorSubtract(b->vector, a->vector, b->vector); break;
        case Q1_OP_BITSETSTORE_F: if (!a || !b) Q1_CS_Fault("bad opnd"); b->_float = (float)((int)b->_float | (int)a->_float); break;
        case Q1_OP_BITCLRSTORE_F: if (!a || !b) Q1_CS_Fault("bad opnd"); b->_float = (float)((int)b->_float & ~(int)a->_float); break;
        case Q1_OP_BOUNDCHECK:
            if (!a) Q1_CS_Fault("bad opnd");
            if (a->_int < st->c || a->_int >= st->b) {
                Q1_CS_Fault("array boundcheck failed (%d not in [%d..%d))", a->_int, st->c, st->b);
            }
            break;

        default:
            Q1_CS_Fault("unsupported opcode %u at statement %d", op, s);
            break;
        }
    }
}

/* =========================================================================
 * Loader & Public Lifecycle
 * ========================================================================= */

static bool Q1_CS_IsBranchOp(uint32_t op)
{
    return op == Q1_OP_GOTO || op == Q1_OP_IF || op == Q1_OP_IFNOT ||
           op == Q1_OP_IF_F || op == Q1_OP_IFNOT_F ||
           op == Q1_OP_IF_S || op == Q1_OP_IFNOT_S;
}

static q1_func_t Q1_CS_FindFunc(const char *name)
{
    for (int i = 1; i < q1_csqc.header.numfunctions; i++) {
        const char *fn = Q1_CS_GetString(q1_csqc.functions[i].s_name);
        if (!strcmp(fn, name)) {
            return i;
        }
    }
    return 0;
}

static int Q1_CS_FindGlobal(const char *name)
{
    for (int i = 0; i < q1_csqc.header.numglobaldefs; i++) {
        const char *gn = Q1_CS_GetString(q1_csqc.globaldefs[i].s_name);
        if (!strcmp(gn, name)) {
            int ofs = (int)q1_csqc.globaldefs[i].ofs;
            return (ofs >= 0 && ofs < q1_csqc.num_globals) ? ofs : -1;
        }
    }
    return -1;
}

void Q1_CSQC_Shutdown(void)
{
    for (int i = 0; i < q1_csqc.num_known; i++) {
        if (q1_csqc.known_zoned && q1_csqc.known_zoned[i] && q1_csqc.known_strings[i]) {
            Z_Free(q1_csqc.known_strings[i]);
        }
    }
    Z_Freep(&q1_csqc.known_strings);
    Z_Freep(&q1_csqc.known_zoned);
    Z_Freep(&q1_csqc.statements);
    Z_Freep(&q1_csqc.globaldefs);
    Z_Freep(&q1_csqc.fielddefs);
    Z_Freep(&q1_csqc.functions);
    Z_Freep(&q1_csqc.strings);
    Z_Freep(&q1_csqc.globals);
    Z_Freep(&q1_csqc.edicts);
    Z_Freep(&q1_csqc.edict_used);
    memset(&q1_csqc, 0, sizeof(q1_csqc));
}

bool Q1_CSQC_LoadFromMemory(const byte *raw, size_t len, const char *source_name)
{
    Q1_CSQC_Shutdown();
    if (!raw || len < sizeof(q1_dprograms_t)) {
        return false;
    }

    q1_dprograms_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));
    hdr.version        = (int32_t)RL32(raw + 0);
    hdr.crc            = (int32_t)RL32(raw + 4);
    hdr.ofs_statements = (int32_t)RL32(raw + 8);
    hdr.numstatements  = (int32_t)RL32(raw + 12);
    hdr.ofs_globaldefs = (int32_t)RL32(raw + 16);
    hdr.numglobaldefs  = (int32_t)RL32(raw + 20);
    hdr.ofs_fielddefs  = (int32_t)RL32(raw + 24);
    hdr.numfielddefs   = (int32_t)RL32(raw + 28);
    hdr.ofs_functions  = (int32_t)RL32(raw + 32);
    hdr.numfunctions   = (int32_t)RL32(raw + 36);
    hdr.ofs_strings    = (int32_t)RL32(raw + 40);
    hdr.numstrings     = (int32_t)RL32(raw + 44);
    hdr.ofs_globals    = (int32_t)RL32(raw + 48);
    hdr.numglobals     = (int32_t)RL32(raw + 52);
    hdr.entityfields   = (int32_t)RL32(raw + 56);

    if (hdr.version != 6 && hdr.version != 7) {
        Com_WPrintf("Q1_CSQC: unsupported bytecode version %d in %s\n",
                    hdr.version, source_name ? source_name : "csprogs.dat");
        return false;
    }

    if (hdr.numstatements <= 0 || hdr.numstatements > 2000000 ||
        hdr.numfunctions <= 0 || hdr.numfunctions > 65536 ||
        hdr.numglobaldefs < 0 || hdr.numglobaldefs > 262144 ||
        hdr.numfielddefs < 0 || hdr.numfielddefs > 65536 ||
        hdr.numstrings <= 0 || hdr.numstrings > 16777216 ||
        hdr.numglobals < 28 || hdr.numglobals > 1048576 ||
        hdr.entityfields < 0 || hdr.entityfields > 4096) {
        Com_WPrintf("Q1_CSQC: invalid header counts in %s\n",
                    source_name ? source_name : "csprogs.dat");
        return false;
    }

    bool is_32bit = false;
    if (hdr.version == 7 && len >= sizeof(q1_dprograms_t) + 12) {
        uint32_t sec_ver = RL32(raw + sizeof(q1_dprograms_t) + 4);
        if (sec_ver == 1 || sec_ver == 2) {
            is_32bit = true;
        }
    }

    size_t st_elem  = is_32bit ? sizeof(q1_dstatement32_t) : sizeof(q1_dstatement_t);
    size_t def_elem = is_32bit ? sizeof(q1_ddef32_t) : sizeof(q1_ddef_t);

    if (hdr.ofs_statements < 0 || (uint64_t)hdr.ofs_statements + (uint64_t)hdr.numstatements * st_elem > len ||
        hdr.ofs_globaldefs < 0 || (uint64_t)hdr.ofs_globaldefs + (uint64_t)hdr.numglobaldefs * def_elem > len ||
        hdr.ofs_fielddefs  < 0 || (uint64_t)hdr.ofs_fielddefs  + (uint64_t)hdr.numfielddefs  * def_elem > len ||
        hdr.ofs_functions  < 0 || (uint64_t)hdr.ofs_functions  + (uint64_t)hdr.numfunctions  * sizeof(q1_dfunction_t) > len ||
        hdr.ofs_strings    < 0 || (uint64_t)hdr.ofs_strings    + (uint64_t)hdr.numstrings > len ||
        hdr.ofs_globals    < 0 || (uint64_t)hdr.ofs_globals    + (uint64_t)hdr.numglobals    * 4ULL > len) {
        Com_WPrintf("Q1_CSQC: truncated section in %s\n",
                    source_name ? source_name : "csprogs.dat");
        return false;
    }

    q1_csqc.header = hdr;
    Q_strlcpy(q1_csqc.source_name, source_name ? source_name : "csprogs.dat", sizeof(q1_csqc.source_name));

    q1_csqc.statements = Z_Malloc((size_t)hdr.numstatements * sizeof(q1_dstatement32_t));
    for (int i = 0; i < hdr.numstatements; i++) {
        if (is_32bit) {
            const byte *p = raw + hdr.ofs_statements + (size_t)i * 16;
            q1_csqc.statements[i].op = RL32(p + 0);
            q1_csqc.statements[i].a  = (int32_t)RL32(p + 4);
            q1_csqc.statements[i].b  = (int32_t)RL32(p + 8);
            q1_csqc.statements[i].c  = (int32_t)RL32(p + 12);
        } else {
            const byte *p = raw + hdr.ofs_statements + (size_t)i * 8;
            uint16_t op = RL16(p + 0);
            uint16_t ua = RL16(p + 2);
            uint16_t ub = RL16(p + 4);
            uint16_t uc = RL16(p + 6);
            q1_csqc.statements[i].op = op;
            if (op == Q1_OP_GOTO) {
                q1_csqc.statements[i].a = (int16_t)ua;
                q1_csqc.statements[i].b = ub;
                q1_csqc.statements[i].c = uc;
            } else if (Q1_CS_IsBranchOp(op)) {
                q1_csqc.statements[i].a = ua;
                q1_csqc.statements[i].b = (int16_t)ub;
                q1_csqc.statements[i].c = uc;
            } else {
                q1_csqc.statements[i].a = ua;
                q1_csqc.statements[i].b = ub;
                q1_csqc.statements[i].c = uc;
            }
        }
    }

    q1_csqc.globaldefs = hdr.numglobaldefs
        ? Z_Malloc((size_t)hdr.numglobaldefs * sizeof(q1_ddef32_t))
        : NULL;
    for (int i = 0; i < hdr.numglobaldefs; i++) {
        if (is_32bit) {
            const byte *p = raw + hdr.ofs_globaldefs + (size_t)i * 12;
            q1_csqc.globaldefs[i].type   = RL32(p + 0);
            q1_csqc.globaldefs[i].ofs    = RL32(p + 4);
            q1_csqc.globaldefs[i].s_name = (int32_t)RL32(p + 8);
        } else {
            const byte *p = raw + hdr.ofs_globaldefs + (size_t)i * 8;
            q1_csqc.globaldefs[i].type   = RL16(p + 0);
            q1_csqc.globaldefs[i].ofs    = RL16(p + 2);
            q1_csqc.globaldefs[i].s_name = (int32_t)RL32(p + 4);
        }
    }

    q1_csqc.fielddefs = hdr.numfielddefs
        ? Z_Malloc((size_t)hdr.numfielddefs * sizeof(q1_ddef32_t))
        : NULL;
    for (int i = 0; i < hdr.numfielddefs; i++) {
        if (is_32bit) {
            const byte *p = raw + hdr.ofs_fielddefs + (size_t)i * 12;
            q1_csqc.fielddefs[i].type   = RL32(p + 0);
            q1_csqc.fielddefs[i].ofs    = RL32(p + 4);
            q1_csqc.fielddefs[i].s_name = (int32_t)RL32(p + 8);
        } else {
            const byte *p = raw + hdr.ofs_fielddefs + (size_t)i * 8;
            q1_csqc.fielddefs[i].type   = RL16(p + 0);
            q1_csqc.fielddefs[i].ofs    = RL16(p + 2);
            q1_csqc.fielddefs[i].s_name = (int32_t)RL32(p + 4);
        }
    }

    q1_csqc.functions = Z_Malloc((size_t)hdr.numfunctions * sizeof(q1_dfunction_t));
    for (int i = 0; i < hdr.numfunctions; i++) {
        const byte *p = raw + hdr.ofs_functions + (size_t)i * sizeof(q1_dfunction_t);
        q1_dfunction_t *f = &q1_csqc.functions[i];
        f->first_statement = (int32_t)RL32(p + 0);
        f->parm_start      = (int32_t)RL32(p + 4);
        f->locals          = (int32_t)RL32(p + 8);
        f->profile         = (int32_t)RL32(p + 12);
        f->s_name          = (int32_t)RL32(p + 16);
        f->s_file          = (int32_t)RL32(p + 20);
        f->numparms        = (int32_t)RL32(p + 24);
        memcpy(f->parm_size, p + 28, Q1_MAX_PARMS);
    }

    q1_csqc.strings = Z_Malloc((size_t)hdr.numstrings + 1);
    memcpy(q1_csqc.strings, raw + hdr.ofs_strings, (size_t)hdr.numstrings);
    q1_csqc.strings[hdr.numstrings] = '\0';
    q1_csqc.strings_size = hdr.numstrings;

    q1_csqc.num_globals = hdr.numglobals;
    q1_csqc.globals = Z_Malloc((size_t)hdr.numglobals * sizeof(float));
    for (int i = 0; i < hdr.numglobals; i++) {
        uint32_t w = RL32(raw + hdr.ofs_globals + (size_t)i * 4);
        memcpy(&q1_csqc.globals[i], &w, 4);
    }

    q1_csqc.edict_words = max(128, hdr.entityfields);
    q1_csqc.max_edicts  = Q1_CSQC_MAX_EDICTS;
    q1_csqc.num_edicts  = 1;
    q1_csqc.edicts      = Z_Mallocz((size_t)q1_csqc.max_edicts * q1_csqc.edict_words * sizeof(float));
    q1_csqc.edict_used  = Z_Mallocz((size_t)q1_csqc.max_edicts * sizeof(bool));
    q1_csqc.edict_used[0] = true;

    q1_csqc.fn_Init           = Q1_CS_FindFunc("CSQC_Init");
    q1_csqc.fn_UpdateView     = Q1_CS_FindFunc("CSQC_UpdateView");
    q1_csqc.fn_DrawHud        = Q1_CS_FindFunc("CSQC_DrawHud");
    q1_csqc.fn_DrawScores     = Q1_CS_FindFunc("CSQC_DrawScores");
    q1_csqc.fn_InputEvent     = Q1_CS_FindFunc("CSQC_InputEvent");
    q1_csqc.fn_ConsoleCommand = Q1_CS_FindFunc("CSQC_ConsoleCommand");
    q1_csqc.fn_Parse_Event    = Q1_CS_FindFunc("CSQC_Parse_Event");
    q1_csqc.fn_Parse_Print    = Q1_CS_FindFunc("CSQC_Parse_Print");
    q1_csqc.fn_Parse_Damage   = Q1_CS_FindFunc("CSQC_Parse_Damage");

    q1_csqc.ofs_time               = Q1_CS_FindGlobal("time");
    q1_csqc.ofs_frametime          = Q1_CS_FindGlobal("frametime");
    q1_csqc.ofs_cltime             = Q1_CS_FindGlobal("cltime");
    q1_csqc.ofs_intermission       = Q1_CS_FindGlobal("intermission");
    q1_csqc.ofs_sb_showscores      = Q1_CS_FindGlobal("sb_showscores");
    q1_csqc.ofs_coop               = Q1_CS_FindGlobal("coop");
    q1_csqc.ofs_deathmatch         = Q1_CS_FindGlobal("deathmatch");
    q1_csqc.ofs_maxclients         = Q1_CS_FindGlobal("maxclients");
    q1_csqc.ofs_player_localnum    = Q1_CS_FindGlobal("player_localnum");
    q1_csqc.ofs_player_localentnum = Q1_CS_FindGlobal("player_localentnum");
    q1_csqc.ofs_view_angles        = Q1_CS_FindGlobal("view_angles");
    q1_csqc.ofs_pmove_org          = Q1_CS_FindGlobal("pmove_org");
    q1_csqc.ofs_v_forward          = Q1_CS_FindGlobal("v_forward");
    q1_csqc.ofs_v_right            = Q1_CS_FindGlobal("v_right");
    q1_csqc.ofs_v_up               = Q1_CS_FindGlobal("v_up");

    q1_csqc.active = true;
    q1_csqc.faulted = false;
    q1_csqc.draw_engine_sbar = true;
    q1_csqc.draw_crosshair = true;

    if (q1_csqc.fn_Init) {
        CS_G_FLOAT(Q1_OFS_PARM0) = 0.0f; /* apilevel */
        CS_G_INT(Q1_OFS_PARM1)   = Q1_CS_TempString("fnTech2");
        CS_G_FLOAT(Q1_OFS_PARM2) = 1.0f; /* engineversion */
        if (!Q1_CS_ExecuteProgram(q1_csqc.fn_Init)) {
            return false;
        }
    }

    Com_Printf("Q1 CSQC loaded %s (%d funcs, %d stmts)\n",
               q1_csqc.source_name, hdr.numfunctions, hdr.numstatements);
    return true;
}

bool Q1_CSQC_Init(void)
{
    Q1_CSQC_Shutdown();
    cvar_t *nocsqc = Cvar_FindVar("cl_nocsqc");
    if (nocsqc && nocsqc->integer) {
        return false;
    }

    byte *raw = NULL;
    int len = FS_LoadFile("csprogs.dat", (void **)&raw);
    if (!raw || len <= 0) {
        if (raw) FS_FreeFile(raw);
        return false;
    }

    bool ok = Q1_CSQC_LoadFromMemory(raw, (size_t)len, "csprogs.dat");
    FS_FreeFile(raw);
    return ok;
}

bool Q1_CSQC_IsActive(void)
{
    cvar_t *nocsqc = Cvar_FindVar("cl_nocsqc");
    if (nocsqc && nocsqc->integer) return false;
    return q1_csqc.active && !q1_csqc.faulted;
}

bool Q1_CSQC_Faulted(void)
{
    return q1_csqc.faulted;
}

void Q1_CSQC_InvalidatePics(void)
{
    for (int i = 0; i < q1_csqc.num_pics; i++) {
        q1_csqc.pics[i].handle = 0;
        q1_csqc.pics[i].loaded = false;
    }
}

static void Q1_CS_SyncGlobals(void)
{
#if USE_CLIENT
    const int ng = q1_csqc.num_globals;
    if (q1_csqc.ofs_time >= 0 && q1_csqc.ofs_time < ng)                             q1_csqc.globals[q1_csqc.ofs_time] = (float)q1_cl.time;
    if (q1_csqc.ofs_cltime >= 0 && q1_csqc.ofs_cltime < ng)                         q1_csqc.globals[q1_csqc.ofs_cltime] = (float)q1_cl.time;
    if (q1_csqc.ofs_frametime >= 0 && q1_csqc.ofs_frametime < ng)                   q1_csqc.globals[q1_csqc.ofs_frametime] = (float)(q1_cl.time - q1_cl.oldtime);
    if (q1_csqc.ofs_intermission >= 0 && q1_csqc.ofs_intermission < ng)             q1_csqc.globals[q1_csqc.ofs_intermission] = (float)q1_cl.intermission;
    if (q1_csqc.ofs_sb_showscores >= 0 && q1_csqc.ofs_sb_showscores < ng)           q1_csqc.globals[q1_csqc.ofs_sb_showscores] = q1_cl.showscores ? 1.0f : 0.0f;
    if (q1_csqc.ofs_coop >= 0 && q1_csqc.ofs_coop < ng)                             q1_csqc.globals[q1_csqc.ofs_coop] = (q1_cl.gametype == Q1_GAME_COOP && q1_cl.maxclients > 1) ? 1.0f : 0.0f;
    if (q1_csqc.ofs_deathmatch >= 0 && q1_csqc.ofs_deathmatch < ng)                 q1_csqc.globals[q1_csqc.ofs_deathmatch] = (q1_cl.gametype == Q1_GAME_DEATHMATCH) ? 1.0f : 0.0f;
    if (q1_csqc.ofs_maxclients >= 0 && q1_csqc.ofs_maxclients < ng)                 q1_csqc.globals[q1_csqc.ofs_maxclients] = (float)q1_cl.maxclients;
    if (q1_csqc.ofs_player_localnum >= 0 && q1_csqc.ofs_player_localnum < ng)       q1_csqc.globals[q1_csqc.ofs_player_localnum] = (float)max(0, q1_cl.viewentity - 1);
    if (q1_csqc.ofs_player_localentnum >= 0 && q1_csqc.ofs_player_localentnum < ng) q1_csqc.globals[q1_csqc.ofs_player_localentnum] = (float)q1_cl.viewentity;
    if (q1_csqc.ofs_view_angles >= 0 && q1_csqc.ofs_view_angles + 2 < ng)
        VectorCopy(q1_cl.refdef_viewangles, &q1_csqc.globals[q1_csqc.ofs_view_angles]);
    if (q1_csqc.ofs_pmove_org >= 0 && q1_csqc.ofs_pmove_org + 2 < ng)
        VectorCopy(q1_cl.refdef_vieworg, &q1_csqc.globals[q1_csqc.ofs_pmove_org]);
#endif
}

bool Q1_CSQC_UpdateView(int fb_width, int fb_height, bool not_menu,
                        bool *out_draw_engine_sbar, bool *out_draw_crosshair)
{
    if (out_draw_engine_sbar) *out_draw_engine_sbar = true;
    if (out_draw_crosshair)   *out_draw_crosshair = true;
    if (!Q1_CSQC_IsActive() || !q1_csqc.fn_UpdateView) {
        return false;
    }

    q1_csqc.fb_w = max(1, fb_width);
    q1_csqc.fb_h = max(1, fb_height);

    float scale = 1.0f;
    cvar_t *sbscale = Cvar_FindVar("scr_sbarscale");
    if (sbscale && sbscale->value > 0.0f) {
        scale = Q_clipf(sbscale->value, 1.0f, 8.0f);
    } else {
        scale = (float)max(1, q1_csqc.fb_h / 360);
    }
    q1_csqc.virt_w = (float)q1_csqc.fb_w / scale;
    q1_csqc.virt_h = (float)q1_csqc.fb_h / scale;

    q1_csqc.draw_engine_sbar = true;
    q1_csqc.draw_crosshair = true;
    q1_csqc.scene_rendered = false;

    Q1_CS_SyncGlobals();

    CS_G_FLOAT(Q1_OFS_PARM0) = q1_csqc.virt_w;
    CS_G_FLOAT(Q1_OFS_PARM1) = q1_csqc.virt_h;
    CS_G_FLOAT(Q1_OFS_PARM2) = not_menu ? 1.0f : 0.0f;

    bool ok = Q1_CS_ExecuteProgram(q1_csqc.fn_UpdateView);
#if USE_CLIENT
    R_SetClipRect(NULL);
#endif
    if (!ok) {
        return false;
    }

    if (out_draw_engine_sbar) *out_draw_engine_sbar = q1_csqc.draw_engine_sbar;
    if (out_draw_crosshair)   *out_draw_crosshair = q1_csqc.draw_crosshair;
    return true;
}

bool Q1_CSQC_ConsoleCommand(const char *cmd)
{
    if (!Q1_CSQC_IsActive() || !q1_csqc.fn_ConsoleCommand || !cmd || !cmd[0]) {
        return false;
    }
    Q1_CS_SyncGlobals();
    CS_G_INT(Q1_OFS_PARM0) = Q1_CS_TempString(cmd);
    if (!Q1_CS_ExecuteProgram(q1_csqc.fn_ConsoleCommand)) {
        return false;
    }
    return CS_G_FLOAT(Q1_OFS_RETURN) != 0.0f;
}

bool Q1_CSQC_InputEvent(int evtype, float scanx, float chary, int devid)
{
    if (!Q1_CSQC_IsActive() || !q1_csqc.fn_InputEvent) {
        return false;
    }
    Q1_CS_SyncGlobals();
    CS_G_FLOAT(Q1_OFS_PARM0) = (float)evtype;
    CS_G_FLOAT(Q1_OFS_PARM1) = scanx;
    CS_G_FLOAT(Q1_OFS_PARM2) = chary;
    CS_G_FLOAT(Q1_OFS_PARM3) = (float)devid;
    if (!Q1_CS_ExecuteProgram(q1_csqc.fn_InputEvent)) {
        return false;
    }
    return CS_G_FLOAT(Q1_OFS_RETURN) != 0.0f;
}

void Q1_CSQC_ParseDamage(int armor, int blood, const vec3_t from)
{
    if (!Q1_CSQC_IsActive() || !q1_csqc.fn_Parse_Damage) {
        return;
    }
    Q1_CS_SyncGlobals();
    CS_G_FLOAT(Q1_OFS_PARM0) = (float)armor;
    CS_G_FLOAT(Q1_OFS_PARM1) = (float)blood;
    VectorCopy(from, CS_G_VECTOR(Q1_OFS_PARM2));
    Q1_CS_ExecuteProgram(q1_csqc.fn_Parse_Damage);
}

bool Q1_CSQC_ParsePrint(const char *text, int level)
{
    if (!Q1_CSQC_IsActive() || !q1_csqc.fn_Parse_Print || !text) {
        return false;
    }
    Q1_CS_SyncGlobals();
    CS_G_INT(Q1_OFS_PARM0)   = Q1_CS_TempString(text);
    CS_G_FLOAT(Q1_OFS_PARM1) = (float)level;
    return Q1_CS_ExecuteProgram(q1_csqc.fn_Parse_Print);
}

int Q1_CSQC_DrawCallCount(void)
{
    return q1_csqc.draw_calls;
}

void Q1_CSQC_SetTestStat(int stat, int value)
{
    if (stat >= 0 && stat < Q1_MAX_CL_STATS) {
        q1_csqc_test_stats[stat] = value;
    }
}

void Q1_CSQC_SetTestStatString(int stat, const char *value)
{
    if (stat >= 0 && stat < Q1_MAX_CL_STATS) {
        Q_strlcpy(q1_csqc_test_stat_strs[stat], value ? value : "",
                  sizeof(q1_csqc_test_stat_strs[stat]));
    }
}
