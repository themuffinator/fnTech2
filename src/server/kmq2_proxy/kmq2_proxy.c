/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2001-2026 Knightmare (KMQuake2)
Copyright (C) 2008-2026 Blendo Games (Gravity Bone / Thirty Flights of Loving)
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Isolated KMQuake2 server game ABI proxy supporting:
 *   - Gravity Bone (kmq2gamex86.dll, 47 game_import_t entries, 104B entity_state_t)
 *   - Thirty Flights of Loving (kmq2gamex86.dll / kmq2gamex64.{dll,so,dylib},
 *     59 game_import_t entries, 104B entity_state_t)
 *   - Standard KMQuake2 0.20-0.21 / Lazarus (kmq2gamex86.dll / kmq2gamex64.dll /
 *     kmq2game*.so / .dylib, 59 game_import_t entries, 100B entity_state_t with
 *     LOOP_SOUND_ATTENUATION)
 */

#include "../server.h"
#include "kmq2_proxy.h"
#include "gravitybone_save.h"
#include "server/save_kmq2.h"
#include "shared/base85.h"
#include "common/game3_convert.h"
#include "common/files.h"

#include <assert.h>
#include <errno.h>
#if HAVE_MALLOC_H
#include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#endif

#define KMQ2_MAX_SHADOW_CVARS   512
#define KMQ2_MAX_WRITE_OPS      1024
#define KMQ2_MAX_OPEN_FILES     64

typedef struct {
    bool        in_use;
    bool        is_zip;
    bool        writable;
    qhandle_t   fs_handle;
    char        zip_os_path[MAX_OSPATH];
    char        entry_name[MAX_QPATH];
    byte        *mem_buf;
    size_t      mem_size;
    size_t      mem_cap;
    size_t      mem_pos;
} kmq2_open_file_t;

typedef struct {
    kmq2_cvar_t kmq2;
    cvar_t      *real;
    int32_t     last_modified_count;
} kmq2_cvar_shadow_t;

typedef enum {
    KMQ2_OP_CHAR,
    KMQ2_OP_BYTE,
    KMQ2_OP_SHORT,
    KMQ2_OP_LONG,
    KMQ2_OP_FLOAT,
    KMQ2_OP_STRING,
    KMQ2_OP_POS,
    KMQ2_OP_DIR,
    KMQ2_OP_ANGLE
} kmq2_write_op_type_t;

typedef struct {
    kmq2_write_op_type_t    type;
    int                     i;
    float                   f;
    vec3_t                  v;
    char                    *s;
} kmq2_write_op_t;

static game_import_t        game_import;
static kmq2_game_export_t   *kmq2_export;
static game_export_t        game_export;
static edict_t              *server_edicts;
static kmq2_abi_mode_t      kmq2_abi_mode;
static bool                 in_read_level;
static kmq2_edict_t         *active_think_edict;

static kmq2_cvar_shadow_t   shadow_cvars[KMQ2_MAX_SHADOW_CVARS];
static int                  num_shadow_cvars;

static kmq2_write_op_t      staged_ops[KMQ2_MAX_WRITE_OPS];
static int                  num_staged_ops;
static bool                 staged_overflow;

static kmq2_open_file_t     open_files[KMQ2_MAX_OPEN_FILES];

#define KMQ2_IS_TFOL()          (kmq2_abi_mode == KMQ2_ABI_TFOL)
#define KMQ2_IS_STANDARD()      (kmq2_abi_mode == KMQ2_ABI_STANDARD)
#define KMQ2_EDICT_NUM(n)       ((kmq2_edict_t *)((byte *)kmq2_export->edicts + (size_t)kmq2_export->edict_size * (size_t)(n)))
#define KMQ2_STD_EDICT_NUM(n)   ((kmq2_std_edict_t *)((byte *)kmq2_export->edicts + (size_t)kmq2_export->edict_size * (size_t)(n)))
#define NUM_FOR_KMQ2_EDICT(e)   ((int)(((byte *)(e) - (byte *)kmq2_export->edicts) / kmq2_export->edict_size))

static inline kmq2_gclient_t *kmq2_get_edict_client(kmq2_edict_t *ent)
{
    if (!ent)
        return NULL;
    return KMQ2_IS_STANDARD() ? ((kmq2_std_edict_t *)ent)->client : ent->client;
}

static void sync_single_edict_server_to_game(int index);
static void sync_edicts_server_to_game(void);
static void sync_single_edict_game_to_server(int index);
static void sync_edicts_game_to_server(void);

/* -------------------------------------------------------------------------
 * Shadow cvar_t bridge (fnTech2 cvar_t != kmq2_cvar_t layout)
 * ------------------------------------------------------------------------- */

static void sync_one_cvar_to_kmq2(kmq2_cvar_shadow_t *s)
{
    if (!s || !s->real)
        return;

    s->kmq2.name           = s->real->name;
    s->kmq2.string         = s->real->string;
    s->kmq2.latched_string = s->real->latched_string;
    s->kmq2.flags          = s->real->flags;
    s->kmq2.value          = s->real->value;
    s->kmq2.default_string = s->real->default_string;
    s->kmq2.integer        = s->real->integer;
    s->kmq2.description    = "";

    if (s->real->modified_count != s->last_modified_count) {
        s->kmq2.modified = true;
        s->last_modified_count = s->real->modified_count;
    }
}

static void sync_all_cvars_to_kmq2(void)
{
    for (int i = 0; i < num_shadow_cvars; i++)
        sync_one_cvar_to_kmq2(&shadow_cvars[i]);
}

static kmq2_cvar_t *find_or_create_shadow_cvar(cvar_t *real)
{
    if (!real)
        return NULL;

    for (int i = 0; i < num_shadow_cvars; i++) {
        if (shadow_cvars[i].real == real) {
            sync_one_cvar_to_kmq2(&shadow_cvars[i]);
            return &shadow_cvars[i].kmq2;
        }
    }

    if (num_shadow_cvars >= KMQ2_MAX_SHADOW_CVARS) {
        Com_Error(ERR_DROP, "kmq2_proxy: exceeded %d shadow cvars", KMQ2_MAX_SHADOW_CVARS);
        return NULL;
    }

    kmq2_cvar_shadow_t *slot = &shadow_cvars[num_shadow_cvars++];
    memset(slot, 0, sizeof(*slot));
    slot->real = real;
    slot->last_modified_count = real->modified_count;
    if (num_shadow_cvars > 1)
        shadow_cvars[num_shadow_cvars - 2].kmq2.next = &slot->kmq2;
    sync_one_cvar_to_kmq2(slot);
    return &slot->kmq2;
}

static kmq2_cvar_t *wrap_cvar(const char *var_name, const char *value, int flags)
{
    cvar_t *real = game_import.cvar(var_name, value, flags);
    return find_or_create_shadow_cvar(real);
}

static kmq2_cvar_t *wrap_cvar_set(const char *var_name, const char *value)
{
    cvar_t *real = game_import.cvar_set(var_name, value);
    return find_or_create_shadow_cvar(real);
}

static kmq2_cvar_t *wrap_cvar_forceset(const char *var_name, const char *value)
{
    cvar_t *real = game_import.cvar_forceset(var_name, value);
    return find_or_create_shadow_cvar(real);
}

/* -------------------------------------------------------------------------
 * Edict pointer translation
 * ------------------------------------------------------------------------- */

static edict_t *translate_edict_from_game(kmq2_edict_t *ent)
{
    if (!ent || !kmq2_export || !server_edicts || !kmq2_export->edicts ||
        kmq2_export->edict_size <= 0 || kmq2_export->max_edicts <= 0)
        return NULL;
    const byte *base = (const byte *)kmq2_export->edicts;
    const byte *ptr = (const byte *)ent;
    size_t sz = (size_t)kmq2_export->edict_size;
    if (ptr < base || ptr >= base + sz * (size_t)kmq2_export->max_edicts)
        return NULL;
    int idx = (int)((size_t)(ptr - base) / sz);
    if (idx < 0 || idx >= kmq2_export->max_edicts)
        return NULL;
    return &server_edicts[idx];
}

static kmq2_edict_t *translate_edict_to_game(edict_t *ent)
{
    if (!ent || !kmq2_export || !server_edicts)
        return NULL;
    ptrdiff_t idx = ent - server_edicts;
    if (idx < 0 || idx >= kmq2_export->max_edicts)
        return NULL;
    return KMQ2_EDICT_NUM((int)idx);
}

/* -------------------------------------------------------------------------
 * Staged Write* queue + translation for KMQ2 svc_fog & custom Blendo TEs
 * ------------------------------------------------------------------------- */

static void clear_staged_ops(void)
{
    for (int i = 0; i < num_staged_ops; i++) {
        if (staged_ops[i].type == KMQ2_OP_STRING && staged_ops[i].s) {
            Z_Free(staged_ops[i].s);
            staged_ops[i].s = NULL;
        }
    }
    num_staged_ops = 0;
    staged_overflow = false;
}

static kmq2_write_op_t *push_staged_op(kmq2_write_op_type_t type)
{
    if (num_staged_ops >= KMQ2_MAX_WRITE_OPS) {
        staged_overflow = true;
        return NULL;
    }
    kmq2_write_op_t *op = &staged_ops[num_staged_ops++];
    memset(op, 0, sizeof(*op));
    op->type = type;
    return op;
}

static void wrap_WriteChar(int c)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_CHAR);
    if (op) op->i = c;
}

static void wrap_WriteByte(int c)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_BYTE);
    if (op) op->i = c;
}

static void wrap_WriteShort(int c)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_SHORT);
    if (op) op->i = c;
}

static void wrap_WriteLong(int c)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_LONG);
    if (op) op->i = c;
}

static void wrap_WriteFloat(float f)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_FLOAT);
    if (op) op->f = f;
}

static void wrap_WriteString(const char *s)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_STRING);
    if (op) op->s = Z_CopyString(s ? s : "");
}

static void wrap_WritePosition(const vec3_t pos)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_POS);
    if (op) {
        if (pos)
            VectorCopy(pos, op->v);
        else
            VectorClear(op->v);
    }
}

static void wrap_WriteDir(const vec3_t dir)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_DIR);
    if (op) {
        if (dir)
            VectorCopy(dir, op->v);
        else
            VectorClear(op->v);
    }
}

static void wrap_WriteAngle(float f)
{
    kmq2_write_op_t *op = push_staged_op(KMQ2_OP_ANGLE);
    if (op) op->f = f;
}

static void replay_op_to_engine(const kmq2_write_op_t *op)
{
    switch (op->type) {
    case KMQ2_OP_CHAR:   game_import.WriteChar(op->i); break;
    case KMQ2_OP_BYTE:   game_import.WriteByte(op->i); break;
    case KMQ2_OP_SHORT:  game_import.WriteShort(op->i); break;
    case KMQ2_OP_LONG:   game_import.WriteLong(op->i); break;
    case KMQ2_OP_FLOAT:  game_import.WriteFloat(op->f); break;
    case KMQ2_OP_STRING: game_import.WriteString(op->s ? op->s : ""); break;
    case KMQ2_OP_POS:    game_import.WritePosition(op->v); break;
    case KMQ2_OP_DIR:    game_import.WriteDir(op->v); break;
    case KMQ2_OP_ANGLE:  game_import.WriteAngle(op->f); break;
    }
}

/*
 * Translates staged KMQuake2 writes into fnTech2 wire messages.
 * Returns true if a message was written into msg_write and should be sent;
 * returns false if the message should be discarded cleanly.
 */
static bool flush_staged_ops_to_engine(void)
{
    if (staged_overflow) {
        Com_DWPrintf("kmq2_proxy: staged message op queue overflowed\n");
        clear_staged_ops();
        return false;
    }

    if (num_staged_ops <= 0) {
        clear_staged_ops();
        return false;
    }

    if (staged_ops[0].type == KMQ2_OP_BYTE) {
        int svc = staged_ops[0].i;

        /* 1. KMQuake2 svc_fog (21) -> fnTech2 native svc_fog (27) */
        if (svc == KMQ2_SVC_FOG && num_staged_ops >= 9) {
            int enable   = staged_ops[1].i;
            int model    = staged_ops[2].i;
            int density  = staged_ops[3].i;
            int fog_near = staged_ops[4].i;
            int fog_far  = staged_ops[5].i;
            int r        = Q_clip(staged_ops[6].i, 0, 255);
            int g        = Q_clip(staged_ops[7].i, 0, 255);
            int b        = Q_clip(staged_ops[8].i, 0, 255);
            (void)fog_near;

            float density_f = 0.0f;
            if (enable) {
                if (model == 0) {
                    int span = fog_far - fog_near;
                    int denom = span > 64 ? span : (fog_far > 64 ? fog_far : 64);
                    density_f = 110.7f / (float)denom;
                } else if (model == 2) {
                    density_f = (float)Q_clip(density, 0, 100) * 0.0080f;
                } else {
                    density_f = (float)Q_clip(density, 0, 100) * 0.0064f;
                }
            }

            int sky_factor = enable ? Q_clip((int)(density_f * 255.0f), 0, 255) : 0;
            int bits = FOG_BIT_DENSITY | FOG_BIT_R | FOG_BIT_G | FOG_BIT_B | FOG_BIT_TIME;

            game_import.WriteByte(svc_fog);
            game_import.WriteByte(bits);
            game_import.WriteFloat(density_f);
            game_import.WriteByte(sky_factor);
            game_import.WriteByte(r);
            game_import.WriteByte(g);
            game_import.WriteByte(b);
            game_import.WriteShort(SV_FRAMETIME);

            clear_staged_ops();
            return true;
        }

        /* 1b. Optional KMQuake2 fork svc_sky (22) -> dynamic CS_SKY configstring */
        if (svc == KMQ2_SVC_SKY && num_staged_ops >= 2 && staged_ops[1].type == KMQ2_OP_STRING) {
            game_import.configstring(CS_SKY, staged_ops[1].s ? staged_ops[1].s : "");
            if (num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_FLOAT)
                game_import.configstring(CS_SKYROTATE, va("%f", staged_ops[2].f));
            if (num_staged_ops >= 4 && staged_ops[3].type == KMQ2_OP_POS)
                game_import.configstring(CS_SKYAXIS, va("%f %f %f",
                                         staged_ops[3].v[0], staged_ops[3].v[1], staged_ops[3].v[2]));
            clear_staged_ops();
            return false;
        }

        /* 2. Temp entities */
        if (svc == svc_temp_entity && num_staged_ops >= 2 && staged_ops[1].type == KMQ2_OP_BYTE) {
            int te = staged_ops[1].i;

            /* TE_FLAME (32) is unimplemented in q2proto; tunnel safely via TE_SPLASH */
            if (te == TE_FLAME) {
                vec3_t pos = { 0.0f, 0.0f, 0.0f };
                vec3_t dir = { 0.0f, 0.0f, 1.0f };
                if (num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_POS)
                    VectorCopy(staged_ops[2].v, pos);
                if (num_staged_ops >= 4 && staged_ops[3].type == KMQ2_OP_DIR)
                    VectorCopy(staged_ops[3].v, dir);
                game_import.WriteByte(svc_temp_entity);
                game_import.WriteByte(TE_SPLASH);
                game_import.WriteByte(TE_FLAME);
                game_import.WritePosition(pos);
                game_import.WriteDir(dir);
                game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                clear_staged_ops();
                return true;
            }

            /* TFoL hijacks TE_HEATBEAM (38) as single-pos music notes */
            if (KMQ2_IS_TFOL() && te == TE_HEATBEAM && num_staged_ops == 3 && staged_ops[2].type == KMQ2_OP_POS) {
                static const vec3_t up_dir = { 0.0f, 0.0f, 1.0f };
                game_import.WriteByte(svc_temp_entity);
                game_import.WriteByte(TE_SPLASH);
                game_import.WriteByte(te);
                game_import.WritePosition(staged_ops[2].v);
                game_import.WriteDir(up_dir);
                game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                clear_staged_ops();
                return true;
            }

            /* Shared KMQuake2 / Blendo red blaster & shockwave splash */
            if (te == KMQ2_TE_REDBLASTER || te == KMQ2_TE_SHOCKSPLASH) {
                vec3_t pos = { 0.0f, 0.0f, 0.0f };
                vec3_t dir = { 0.0f, 0.0f, 1.0f };
                if (num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_POS)
                    VectorCopy(staged_ops[2].v, pos);
                if (num_staged_ops >= 4 && staged_ops[3].type == KMQ2_OP_DIR)
                    VectorCopy(staged_ops[3].v, dir);

                game_import.WriteByte(svc_temp_entity);
                game_import.WriteByte(TE_SPLASH);
                game_import.WriteByte(te);
                game_import.WritePosition(pos);
                game_import.WriteDir(dir);
                game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                clear_staged_ops();
                return true;
            }

            if (KMQ2_IS_STANDARD()) {
                /* Standard KMQuake2 0.20-0.21: 58 = TE_BLASTER_COLORED, 59 = TE_RAILTRAIL_COLORED */
                if (te == KMQ2_STD_TE_BLASTER_COLORED && num_staged_ops >= 4 &&
                    staged_ops[2].type == KMQ2_OP_POS && staged_ops[3].type == KMQ2_OP_DIR) {
                    int r = (num_staged_ops >= 5) ? Q_clip(staged_ops[4].i, 0, 255) : 50;
                    int g = (num_staged_ops >= 6) ? Q_clip(staged_ops[5].i, 0, 255) : 235;
                    int b = (num_staged_ops >= 7) ? Q_clip(staged_ops[6].i, 0, 255) : 50;
                    int rgb332 = ((r >> 5) << 5) | ((g >> 5) << 2) | (b >> 6);
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_SPLASH);
                    game_import.WriteByte(rgb332);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WriteDir(staged_ops[3].v);
                    game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC_RGB);
                    clear_staged_ops();
                    return true;
                }

                if (te == KMQ2_STD_TE_RAILTRAIL_COLORED && num_staged_ops >= 4 &&
                    staged_ops[2].type == KMQ2_OP_POS && staged_ops[3].type == KMQ2_OP_POS) {
                    if (num_staged_ops >= 7) {
                        int r = Q_clip(staged_ops[4].i, 0, 255);
                        int g = Q_clip(staged_ops[5].i, 0, 255);
                        int b = Q_clip(staged_ops[6].i, 0, 255);
                        int rgb332 = ((r >> 5) << 5) | ((g >> 5) << 2) | (b >> 6);
                        static const vec3_t up_dir = { 0.0f, 0.0f, 1.0f };
                        game_import.WriteByte(svc_temp_entity);
                        game_import.WriteByte(TE_SPLASH);
                        game_import.WriteByte(rgb332);
                        game_import.WritePosition(staged_ops[2].v);
                        game_import.WriteDir(up_dir);
                        game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC_RAIL_RGB);
                    }
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_RAILTRAIL);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WritePosition(staged_ops[3].v);
                    clear_staged_ops();
                    return true;
                }

                if (te == KMQ2_TE_FLAMEBURST && num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_POS) {
                    vec3_t dir = { 0.0f, 0.0f, 1.0f };
                    if (num_staged_ops >= 4 && staged_ops[3].type == KMQ2_OP_DIR)
                        VectorCopy(staged_ops[3].v, dir);
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_SPLASH);
                    game_import.WriteByte(TE_FLAME);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WriteDir(dir);
                    game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                    clear_staged_ops();
                    return true;
                }

                if (te == KMQ2_TE_POWER_SPLASH && num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_POS) {
                    static const vec3_t up_dir = { 0.0f, 0.0f, 1.0f };
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_SPLASH);
                    game_import.WriteByte(KMQ2_TE_POWER_SPLASH);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WriteDir(up_dir);
                    game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                    clear_staged_ops();
                    return true;
                }

                /* Drop any unrecognized custom standard-KMQ2 TE >= 60 rather than breaking q2proto */
                if (te >= 60) {
                    clear_staged_ops();
                    return false;
                }
            } else {
                /* Blendo Games custom TEs (Gravity Bone / Thirty Flights of Loving) */
                if (te >= KMQ2_TE_FREONHIT && te <= KMQ2_TE_SHRED) {
                    vec3_t pos = { 0.0f, 0.0f, 0.0f };
                    vec3_t dir = { 0.0f, 0.0f, 1.0f };
                    if (num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_POS)
                        VectorCopy(staged_ops[2].v, pos);
                    if (num_staged_ops >= 4 && staged_ops[3].type == KMQ2_OP_DIR)
                        VectorCopy(staged_ops[3].v, dir);

                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_SPLASH);
                    game_import.WriteByte(te);
                    game_import.WritePosition(pos);
                    game_import.WriteDir(dir);
                    game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                    clear_staged_ops();
                    return true;
                }

                if (te == KMQ2_TE_STAIN && num_staged_ops >= 3 && staged_ops[2].type == KMQ2_OP_POS) {
                    vec3_t dir = { 0.0f, 0.0f, 1.0f };
                    if (num_staged_ops >= 4 && staged_ops[3].type == KMQ2_OP_DIR)
                        VectorCopy(staged_ops[3].v, dir);
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_SPLASH);
                    game_import.WriteByte(KMQ2_TE_TUNNEL_STAIN);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WriteDir(dir);
                    game_import.WriteByte(KMQ2_TE_SPLASH_MAGIC);
                    clear_staged_ops();
                    return true;
                }

                if (te == KMQ2_TE_BLASTER_COLORED && num_staged_ops >= 4 &&
                    staged_ops[2].type == KMQ2_OP_POS && staged_ops[3].type == KMQ2_OP_DIR) {
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_BLASTER2);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WriteDir(staged_ops[3].v);
                    clear_staged_ops();
                    return true;
                }

                if (te == KMQ2_TE_RAILTRAIL_COLORED && num_staged_ops >= 4 &&
                    staged_ops[2].type == KMQ2_OP_POS && staged_ops[3].type == KMQ2_OP_POS) {
                    game_import.WriteByte(svc_temp_entity);
                    game_import.WriteByte(TE_RAILTRAIL);
                    game_import.WritePosition(staged_ops[2].v);
                    game_import.WritePosition(staged_ops[3].v);
                    clear_staged_ops();
                    return true;
                }

                /* Drop unrecognized KMQuake2-only decorative TEs rather than breaking q2proto */
                if (te >= KMQ2_TE_SMOKEPUFF && te <= KMQ2_TE_WEATHERFX) {
                    clear_staged_ops();
                    return false;
                }
            }
        }
    }

    for (int i = 0; i < num_staged_ops; i++)
        replay_op_to_engine(&staged_ops[i]);

    clear_staged_ops();
    return true;
}

static void wrap_multicast(const vec3_t origin, multicast_t to)
{
    if (!flush_staged_ops_to_engine())
        return;

    int raw = (int)to;
    bool reliable = (raw >= 3);
    multicast_t target = (multicast_t)(raw % 3);
    if (target < MULTICAST_ALL || target > MULTICAST_PVS)
        target = MULTICAST_ALL;

    game_import.multicast(origin, target, reliable);
}

static void wrap_unicast(kmq2_edict_t *gent, qboolean reliable)
{
    if (!flush_staged_ops_to_engine())
        return;

    edict_t *ent = translate_edict_from_game(gent);
    game_import.unicast(ent, reliable != 0, 0);
}

/* -------------------------------------------------------------------------
 * Print / Error / Sound / Configstring / World / Pmove imports
 * ------------------------------------------------------------------------- */

static void wrap_bprintf(int printlevel, const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list argptr;
    va_start(argptr, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    if (len >= sizeof(msg)) {
        Com_WPrintf("%s: overflow\n", __func__);
        return;
    }
    game_import.Broadcast_Print(printlevel, msg);
}

static void wrap_dprintf(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list argptr;
    va_start(argptr, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    if (len >= sizeof(msg)) {
        Com_WPrintf("%s: overflow\n", __func__);
        return;
    }
    game_import.Com_Print(msg);
}

static void wrap_cprintf(kmq2_edict_t *gent, int level, const char *fmt, ...)
{
    edict_t *ent = translate_edict_from_game(gent);
    char msg[MAX_STRING_CHARS];
    va_list argptr;
    va_start(argptr, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    if (len >= sizeof(msg)) {
        Com_WPrintf("%s: overflow\n", __func__);
        return;
    }
    game_import.Client_Print(ent, level, msg);
}

static void wrap_centerprintf(kmq2_edict_t *gent, const char *fmt, ...)
{
    edict_t *ent = translate_edict_from_game(gent);
    char msg[MAX_STRING_CHARS];
    va_list argptr;
    va_start(argptr, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    if (len >= sizeof(msg)) {
        Com_WPrintf("%s: overflow\n", __func__);
        return;
    }
    game_import.Center_Print(ent, msg);
}

static char kmq2_active_temp_file[MAX_OSPATH];
static char kmq2_active_temp_dir[MAX_OSPATH];

static void kmq2_cleanup_active_temp_save(void)
{
    if (kmq2_active_temp_file[0]) {
        os_unlink(kmq2_active_temp_file);
        kmq2_active_temp_file[0] = '\0';
    }
    if (kmq2_active_temp_dir[0]) {
        os_rmdir(kmq2_active_temp_dir);
        kmq2_active_temp_dir[0] = '\0';
    }
}

static void abort_all_open_handles(void);

static int kmq2_clamped_num_edicts(void)
{
    if (!kmq2_export)
        return 0;
    int max_e = min(kmq2_export->max_edicts, game_export.max_edicts);
    if (max_e < 0)
        max_e = 0;
    return Q_clip(kmq2_export->num_edicts, 0, max_e);
}

static q_noreturn void wrap_error(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list argptr;
    va_start(argptr, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);

    if (len >= sizeof(msg))
        Com_WPrintf("%s: overflow\n", __func__);
    clear_staged_ops();
    abort_all_open_handles();
    kmq2_cleanup_active_temp_save();
    active_think_edict = NULL;
    in_read_level = false;
    game_import.Com_Error(msg);
}

static void wrap_sound(kmq2_edict_t *gent, int channel, int soundindex,
                       float volume, float attenuation, float timeofs)
{
    edict_t *ent = translate_edict_from_game(gent);
    game_import.sound(ent, channel, soundindex, volume, attenuation, timeofs);
}

static void wrap_positioned_sound(const vec3_t origin, kmq2_edict_t *gent, int channel,
                                  int soundindex, float volume, float attenuation, float timeofs)
{
    edict_t *ent = translate_edict_from_game(gent);
    game_import.positioned_sound(origin, ent, channel, soundindex, volume, attenuation, timeofs);
}

static void wrap_configstring(int index, const char *str)
{
    int mapped = Kmq2_RemapConfigstring(index, &svs.csr);
    if (mapped < 0)
        return;
    game_import.configstring(mapped, str);
}

static void wrap_setmodel(kmq2_edict_t *gent, const char *name)
{
    if (!kmq2_export)
        return;
    game_export.num_edicts = Q_clip(kmq2_export->num_edicts, 0, kmq2_export->max_edicts);
    edict_t *sent = translate_edict_from_game(gent);
    if (!sent)
        return;
    int ent_idx = NUM_FOR_KMQ2_EDICT(gent);
    sync_single_edict_game_to_server(ent_idx);
    game_import.setmodel(sent, name);
    sync_single_edict_server_to_game(ent_idx);
}

static void server_trace_to_kmq2(kmq2_trace_t *tr, const trace_t *str)
{
    tr->allsolid   = str->allsolid;
    tr->startsolid = str->startsolid;
    tr->fraction   = str->fraction;
    VectorCopy(str->endpos, tr->endpos);
    tr->plane      = str->plane;
    tr->surface    = str->surface ? &str->surface->surface_v3 : NULL;
    tr->contents   = (int)str->contents;
    tr->ent        = translate_edict_to_game(str->ent);
}

static q_gameabi kmq2_trace_t wrap_trace(const vec3_t start, const vec3_t mins,
                                         const vec3_t maxs, const vec3_t end,
                                         kmq2_edict_t *passedict, int contentmask)
{
    trace_t str = game_import.trace(start, mins, maxs, end,
                                    translate_edict_from_game(passedict),
                                    (contents_t)contentmask);
    kmq2_trace_t tr;
    server_trace_to_kmq2(&tr, &str);
    return tr;
}

static int wrap_pointcontents(const vec3_t point)
{
    return (int)game_import.pointcontents(point);
}

static qboolean wrap_inPVS(const vec3_t p1, const vec3_t p2)
{
    return game_import.inPVS(p1, p2, true);
}

static qboolean wrap_inPHS(const vec3_t p1, const vec3_t p2)
{
    return game_import.inPHS(p1, p2, true);
}

static void wrap_SetAreaPortalState(int portalnum, qboolean open)
{
    game_import.SetAreaPortalState(portalnum, open != 0);
}

static qboolean wrap_AreasConnected(int area1, int area2)
{
    return game_import.AreasConnected(area1, area2);
}

static void wrap_linkentity(kmq2_edict_t *ent)
{
    if (!kmq2_export)
        return;
    game_export.num_edicts = Q_clip(kmq2_export->num_edicts, 0, kmq2_export->max_edicts);
    edict_t *sent = translate_edict_from_game(ent);
    if (!sent)
        return;
    int ent_idx = NUM_FOR_KMQ2_EDICT(ent);
    sync_single_edict_game_to_server(ent_idx);
    game_import.linkentity(sent);
    sync_single_edict_server_to_game(ent_idx);
}

static void wrap_unlinkentity(kmq2_edict_t *ent)
{
    edict_t *sent = translate_edict_from_game(ent);
    if (!sent)
        return;
    int ent_idx = NUM_FOR_KMQ2_EDICT(ent);
    sync_single_edict_game_to_server(ent_idx);
    game_import.unlinkentity(sent);
    sync_single_edict_server_to_game(ent_idx);
}

static int wrap_BoxEdicts(const vec3_t mins, const vec3_t maxs, kmq2_edict_t **glist, int maxcount, int areatype)
{
    if (maxcount <= 0 || !glist)
        return 0;
    size_t cap = (size_t)maxcount;
    if (kmq2_export && kmq2_export->max_edicts > 0 && cap > (size_t)kmq2_export->max_edicts)
        cap = (size_t)kmq2_export->max_edicts;
    if (cap > MAX_EDICTS)
        cap = MAX_EDICTS;

    edict_t *stack_list[256];
    edict_t **list = (cap <= q_countof(stack_list)) ? stack_list : Z_Malloc(cap * sizeof(edict_t *));
    size_t num_edicts = game_import.BoxEdicts(mins, maxs, list, cap, areatype, NULL, NULL);
    size_t count = min(num_edicts, cap);
    for (size_t i = 0; i < count; i++)
        glist[i] = translate_edict_to_game(list[i]);
    if (list != stack_list)
        Z_Free(list);
    return (int)count;
}

static void wrap_Pmove(kmq2_pmove_t *pmove)
{
    kmq2_pmove_params_t params;
    memset(&params, 0, sizeof(params));

    kmq2_gclient_t *cl = kmq2_get_edict_client(active_think_edict);
    if (cl) {
        const kmq2_player_state_t *ps = &cl->ps;
        params.maxspeed   = (float)ps->maxspeed;
        params.duckspeed  = (float)ps->duckspeed;
        params.waterspeed = (float)ps->waterspeed;
        params.accelerate = (float)ps->accel;
        params.stopspeed  = (float)ps->stopspeed;
    }

    params.fly_speed_mult = KMQ2_IS_TFOL() ? 4.0f : 1.0f;
    if (sv.configstrings[svs.csr.airaccel][0])
        params.airaccelerate = (float)atof(sv.configstrings[svs.csr.airaccel]);

    Kmq2_Pmove(pmove, &params);
}

static void *wrap_TagMalloc(size_t size, int tag)
{
    return game_import.TagMalloc(size, tag);
}

static void wrap_FreeTags(int tag)
{
    game_import.FreeTags(tag);
}

static char *wrap_argv(int idx)
{
    return (char *)game_import.argv(idx);
}

static char *wrap_args(void)
{
    return (char *)game_import.args();
}

/* -------------------------------------------------------------------------
 * KMQuake2 / Blendo filesystem extension imports (entries 45..59)
 * ------------------------------------------------------------------------- */

static int alloc_open_file_slot(kmq2_open_file_t **out_slot)
{
    for (int i = 0; i < KMQ2_MAX_OPEN_FILES; i++) {
        if (!open_files[i].in_use) {
            memset(&open_files[i], 0, sizeof(open_files[i]));
            open_files[i].in_use = true;
            if (out_slot)
                *out_slot = &open_files[i];
            return i + 1;
        }
    }
    return 0;
}

static kmq2_open_file_t *lookup_open_file(kmq2_fileHandle_t f)
{
    if (f <= 0 || f > KMQ2_MAX_OPEN_FILES)
        return NULL;
    if (!open_files[f - 1].in_use)
        return NULL;
    return &open_files[f - 1];
}

static void close_open_file_slot(kmq2_open_file_t *slot)
{
    if (!slot || !slot->in_use)
        return;

    if (slot->is_zip) {
        if (slot->writable && slot->zip_os_path[0] && slot->entry_name[0]) {
            char dir_buf[MAX_OSPATH];
            Q_strlcpy(dir_buf, slot->zip_os_path, sizeof(dir_buf));
            FS_CreatePath(dir_buf);
            Kmq2Save_UpsertZipEntryToOSFile(slot->zip_os_path, slot->entry_name,
                                            slot->mem_buf ? slot->mem_buf : (const byte *)"",
                                            slot->mem_size);
        }
        Z_Free(slot->mem_buf);
    } else if (slot->fs_handle) {
        FS_CloseFile(slot->fs_handle);
    }

    memset(slot, 0, sizeof(*slot));
}

static void close_all_open_handles(void)
{
    for (int i = 0; i < KMQ2_MAX_OPEN_FILES; i++) {
        if (open_files[i].in_use)
            close_open_file_slot(&open_files[i]);
    }
}

static void abort_all_open_handles(void)
{
    for (int i = 0; i < KMQ2_MAX_OPEN_FILES; i++) {
        kmq2_open_file_t *slot = &open_files[i];
        if (!slot->in_use)
            continue;
        if (slot->is_zip) {
            Z_Free(slot->mem_buf);
        } else if (slot->fs_handle) {
            FS_CloseFile(slot->fs_handle);
        }
        memset(slot, 0, sizeof(*slot));
    }
}

static char **wrap_ListPak(const char *find, int *num)
{
    if (num)
        *num = 0;
    if (!find)
        return NULL;

    char dir[MAX_QPATH];
    char filter[MAX_QPATH];
    const char *slash = strrchr(find, '/');
    if (slash) {
        size_t dir_len = (size_t)(slash - find);
        if (dir_len >= sizeof(dir))
            dir_len = sizeof(dir) - 1;
        memcpy(dir, find, dir_len);
        dir[dir_len] = '\0';
        Q_snprintf(filter, sizeof(filter), "%s*", slash + 1);
    } else {
        dir[0] = '\0';
        Q_snprintf(filter, sizeof(filter), "%s*", find);
    }

    int count = 0;
    void **files = FS_ListFiles(dir, filter, FS_SEARCH_BYFILTER | FS_SEARCH_RECURSIVE | FS_SEARCH_SAVEPATH, &count);
    if (!files || count <= 0) {
        if (files)
            FS_FreeList(files);
        return NULL;
    }

    char **out = Z_Malloc((size_t)(count + 1) * sizeof(char *));
    for (int i = 0; i < count; i++)
        out[i] = Z_CopyString((const char *)files[i]);
    out[count] = NULL;
    FS_FreeList(files);

    if (num)
        *num = count;
    return out;
}

static int wrap_LoadFile(const char *name, void **buf)
{
    if (!name || !name[0]) {
        if (buf)
            *buf = NULL;
        return -1;
    }

    int ret = FS_LoadFile(name, buf);
    if (ret < 0) {
        if (buf)
            *buf = NULL;
        return -1;
    }
    return ret;
}

static void wrap_FreeFile(void *buf)
{
    if (buf)
        FS_FreeFile(buf);
}

static void wrap_FreeFileList(char **list, int n)
{
    if (!list)
        return;
    for (int i = 0; i < n; i++) {
        if (list[i])
            Z_Free(list[i]);
    }
    Z_Free(list);
}

static int wrap_OpenFile(const char *name, kmq2_fileHandle_t *f, kmq2_fsMode_t mode)
{
    if (f)
        *f = 0;
    if (!name || !name[0] || !f)
        return -1;

    unsigned fs_mode = FS_MODE_READ;
    switch (mode) {
    case KMQ2_FS_READ:   fs_mode = FS_MODE_READ; break;
    case KMQ2_FS_WRITE:  fs_mode = FS_MODE_WRITE; break;
    case KMQ2_FS_APPEND: fs_mode = FS_MODE_APPEND; break;
    default: return -1;
    }

    qhandle_t h = 0;
    int64_t ret = FS_OpenFile(name, &h, fs_mode);
    if (ret < 0 || !h)
        return -1;

    kmq2_open_file_t *slot_ptr = NULL;
    int slot = alloc_open_file_slot(&slot_ptr);
    if (!slot) {
        FS_CloseFile(h);
        return -1;
    }

    slot_ptr->is_zip = false;
    slot_ptr->fs_handle = h;
    *f = slot;
    return (int)ret;
}

static bool kmq2_resolve_zip_os_path(const char *zipName, char *out, size_t out_size)
{
    if (!zipName || !zipName[0] || !out || !out_size)
        return false;
    for (const char *p = zipName; *p; p++) {
        if ((unsigned char)*p < 0x20u || *p == 0x7f)
            return false;
        if (p[0] == '.' && p[1] == '.') {
            bool left_sep = (p == zipName) || p[-1] == '/' || p[-1] == '\\';
            bool right_sep = (p[2] == '\0') || p[2] == '/' || p[2] == '\\';
            if (left_sep && right_sep)
                return false;
        }
    }
#if defined(_WIN32)
    bool is_abs = (zipName[0] == '/' || zipName[0] == '\\' ||
                   (zipName[1] == ':' && (zipName[2] == '/' || zipName[2] == '\\')));
#else
    bool is_abs = (zipName[0] == '/');
#endif
    if (is_abs) {
        return Q_strlcpy(out, zipName, out_size) < out_size;
    }
    return Q_snprintf(out, out_size, "%s/%s", fs_gamedir, zipName) < out_size;
}

static int wrap_OpenCompressedFile(const char *zipName, const char *fileName,
                                   kmq2_fileHandle_t *f, kmq2_fsMode_t mode)
{
    if (f)
        *f = 0;
    if (!fileName || !fileName[0] || !f)
        return -1;
    if (!zipName || !zipName[0])
        return wrap_OpenFile(fileName, f, mode);
    if (!Kmq2Save_IsSafeEntryName(fileName))
        return -1;

    char zip_os[MAX_OSPATH];
    if (!kmq2_resolve_zip_os_path(zipName, zip_os, sizeof(zip_os)))
        return -1;

    if (mode == KMQ2_FS_READ) {
        byte *data = NULL;
        size_t size = 0;
        if (!Kmq2Save_ReadZipEntryFromOSFile(zip_os, fileName, &data, &size)) {
            if (!Kmq2Save_ReadSavzEntryVfs(zipName, fileName, 0, &data, &size))
                return wrap_OpenFile(fileName, f, mode);
        }
        kmq2_open_file_t *slot_ptr = NULL;
        int slot = alloc_open_file_slot(&slot_ptr);
        if (!slot) {
            Z_Free(data);
            return -1;
        }
        slot_ptr->is_zip = true;
        slot_ptr->writable = false;
        Q_strlcpy(slot_ptr->zip_os_path, zip_os, sizeof(slot_ptr->zip_os_path));
        Q_strlcpy(slot_ptr->entry_name, fileName, sizeof(slot_ptr->entry_name));
        slot_ptr->mem_buf = data;
        slot_ptr->mem_size = size;
        slot_ptr->mem_cap = size;
        slot_ptr->mem_pos = 0;
        *f = slot;
        return (int)size;
    }

    if (mode == KMQ2_FS_WRITE || mode == KMQ2_FS_APPEND) {
        kmq2_open_file_t *slot_ptr = NULL;
        int slot = alloc_open_file_slot(&slot_ptr);
        if (!slot)
            return -1;

        slot_ptr->is_zip = true;
        slot_ptr->writable = true;
        Q_strlcpy(slot_ptr->zip_os_path, zip_os, sizeof(slot_ptr->zip_os_path));
        Q_strlcpy(slot_ptr->entry_name, fileName, sizeof(slot_ptr->entry_name));

        if (mode == KMQ2_FS_APPEND) {
            byte *existing = NULL;
            size_t existing_sz = 0;
            if (Kmq2Save_ReadZipEntryFromOSFile(zip_os, fileName, &existing, &existing_sz)) {
                slot_ptr->mem_buf = existing;
                slot_ptr->mem_size = existing_sz;
                slot_ptr->mem_cap = existing_sz;
                slot_ptr->mem_pos = existing_sz;
            }
        }

        *f = slot;
        return (int)slot_ptr->mem_size;
    }

    return -1;
}

static void wrap_CloseFile(kmq2_fileHandle_t f)
{
    kmq2_open_file_t *slot = lookup_open_file(f);
    if (slot)
        close_open_file_slot(slot);
}

static int wrap_FRead(void *buffer, int size, kmq2_fileHandle_t f)
{
    kmq2_open_file_t *slot = lookup_open_file(f);
    if (!slot || !buffer || size <= 0)
        return 0;
    if (slot->is_zip) {
        if (slot->mem_pos >= slot->mem_size)
            return 0;
        size_t avail = slot->mem_size - slot->mem_pos;
        size_t to_copy = ((size_t)size < avail) ? (size_t)size : avail;
        memcpy(buffer, slot->mem_buf + slot->mem_pos, to_copy);
        slot->mem_pos += to_copy;
        return (int)to_copy;
    }
    int ret = FS_Read(buffer, (size_t)size, slot->fs_handle);
    return ret < 0 ? 0 : ret;
}

static int wrap_FWrite(const void *buffer, int size, kmq2_fileHandle_t f)
{
    kmq2_open_file_t *slot = lookup_open_file(f);
    if (!slot || !buffer || size <= 0)
        return 0;
    if (slot->is_zip) {
        if (!slot->writable)
            return 0;
        size_t end_pos = slot->mem_pos + (size_t)size;
        if (end_pos < slot->mem_pos || end_pos > KMQ2_SAVZ_MAX_UNCOMPRESSED)
            return 0;
        if (end_pos > slot->mem_cap) {
            size_t new_cap = slot->mem_cap ? slot->mem_cap * 2u : 4096u;
            while (new_cap < end_pos)
                new_cap *= 2u;
            if (new_cap > KMQ2_SAVZ_MAX_UNCOMPRESSED)
                new_cap = KMQ2_SAVZ_MAX_UNCOMPRESSED;
            byte *new_buf = Z_Malloc(new_cap);
            if (slot->mem_buf && slot->mem_size > 0)
                memcpy(new_buf, slot->mem_buf, slot->mem_size);
            Z_Free(slot->mem_buf);
            slot->mem_buf = new_buf;
            slot->mem_cap = new_cap;
        }
        memcpy(slot->mem_buf + slot->mem_pos, buffer, (size_t)size);
        slot->mem_pos = end_pos;
        if (end_pos > slot->mem_size)
            slot->mem_size = end_pos;
        return size;
    }
    int ret = FS_Write(buffer, (size_t)size, slot->fs_handle);
    return ret < 0 ? 0 : ret;
}

static char *wrap_GameDir(void)
{
    return fs_gamedir;
}

static char *wrap_SaveGameDir(void)
{
    return fs_gamedir;
}

static void wrap_CreatePath(const char *path)
{
    if (!path || !path[0])
        return;
    char buf[MAX_OSPATH];
    Q_strlcpy(buf, path, sizeof(buf));
    FS_CreatePath(buf);
}

static char **wrap_GetFileList(const char *path, const char *extension, int *num)
{
    if (num)
        *num = 0;

    int count = 0;
    void **files = FS_ListFiles(path ? path : "", extension, FS_SEARCH_SAVEPATH, &count);
    if (!files || count <= 0) {
        if (files)
            FS_FreeList(files);
        return NULL;
    }

    char **out = Z_Malloc((size_t)(count + 1) * sizeof(char *));
    for (int i = 0; i < count; i++)
        out[i] = Z_CopyString((const char *)files[i]);
    out[count] = NULL;
    FS_FreeList(files);

    if (num)
        *num = count;
    return out;
}

static void wrap_FSeek(kmq2_fileHandle_t f, int offset, kmq2_fsOrigin_t origin)
{
    kmq2_open_file_t *slot = lookup_open_file(f);
    if (!slot)
        return;

    if (slot->is_zip) {
        int64_t target = 0;
        switch (origin) {
        case KMQ2_FS_SEEK_SET: target = offset; break;
        case KMQ2_FS_SEEK_CUR: target = (int64_t)slot->mem_pos + offset; break;
        case KMQ2_FS_SEEK_END: target = (int64_t)slot->mem_size + offset; break;
        default: return;
        }
        if (target < 0)
            target = 0;
        if ((uint64_t)target > slot->mem_size)
            target = (int64_t)slot->mem_size;
        slot->mem_pos = (size_t)target;
        return;
    }

    int whence = SEEK_SET;
    switch (origin) {
    case KMQ2_FS_SEEK_SET: whence = SEEK_SET; break;
    case KMQ2_FS_SEEK_CUR: whence = SEEK_CUR; break;
    case KMQ2_FS_SEEK_END: whence = SEEK_END; break;
    default: return;
    }
    FS_Seek(slot->fs_handle, offset, whence);
}

static int wrap_FTell(kmq2_fileHandle_t f)
{
    kmq2_open_file_t *slot = lookup_open_file(f);
    if (!slot)
        return 0;
    if (slot->is_zip)
        return (int)slot->mem_pos;
    int64_t pos = FS_Tell(slot->fs_handle);
    return pos < 0 ? 0 : (int)pos;
}

/* -------------------------------------------------------------------------
 * Bidirectional Edict / EntityState / PlayerState / Usercmd conversion
 * ------------------------------------------------------------------------- */

static renderfx_t translate_kmq2_renderfx_to_server(int kmq2_rf)
{
    renderfx_t out = (renderfx_t)(kmq2_rf & ~(KMQ2_RF_TRANS_ADDITIVE |
                                              KMQ2_RF_MIRRORMODEL |
                                              KMQ2_RF_NOSHADOW |
                                              KMQ2_RF_ENVMAP));
    if (kmq2_rf & KMQ2_RF_TRANS_ADDITIVE)
        out |= RF_TRANS_ADDITIVE;
    if (kmq2_rf & KMQ2_RF_MIRRORMODEL)
        out |= RF_MIRRORMODEL;
    if (kmq2_rf & KMQ2_RF_NOSHADOW)
        out |= RF_NOSHADOW;
    if (kmq2_rf & KMQ2_RF_ENVMAP)
        out |= RF_ENVMAP;
    return out;
}

static void kmq2_entity_state_to_server(entity_state_t *server_state, const kmq2_entity_state_t *game_state)
{
    server_state->number      = game_state->number;
    VectorCopy(game_state->origin, server_state->origin);
    VectorCopy(game_state->angles, server_state->angles);
    VectorCopy(game_state->old_origin, server_state->old_origin);
    server_state->modelindex  = game_state->modelindex;
    server_state->modelindex2 = game_state->modelindex2;
    server_state->modelindex3 = game_state->modelindex3;
    server_state->modelindex4 = game_state->modelindex4;
    server_state->frame       = game_state->frame;
    server_state->skinnum     = game_state->skinnum;
    server_state->effects     = (effects_t)game_state->effects;
    server_state->renderfx    = translate_kmq2_renderfx_to_server(game_state->renderfx);
    server_state->solid       = game_state->solid;
    server_state->sound       = game_state->sound;
    server_state->event       = (entity_event_t)game_state->event;
    server_state->alpha       = (game_state->alpha > 0.0f) ? Q_clipf(game_state->alpha, 0.0f, 1.0f) : 0.0f;
    server_state->scale       = 0.0f;
    server_state->loop_attenuation = 0.0f;
}

static void kmq2_std_entity_state_to_server(entity_state_t *server_state, const kmq2_std_entity_state_t *game_state)
{
    server_state->number      = game_state->number;
    VectorCopy(game_state->origin, server_state->origin);
    VectorCopy(game_state->angles, server_state->angles);
    VectorCopy(game_state->old_origin, server_state->old_origin);
    server_state->modelindex  = game_state->modelindex;
    server_state->modelindex2 = game_state->modelindex2;
    server_state->modelindex3 = game_state->modelindex3;
    server_state->modelindex4 = game_state->modelindex4;
    server_state->frame       = game_state->frame;
    server_state->skinnum     = game_state->skinnum;
    server_state->effects     = (effects_t)game_state->effects;
    server_state->renderfx    = translate_kmq2_renderfx_to_server(game_state->renderfx);
    server_state->solid       = game_state->solid;
    server_state->sound       = game_state->sound;
    server_state->event       = (entity_event_t)game_state->event;
    server_state->alpha       = (game_state->alpha > 0.0f) ? Q_clipf(game_state->alpha, 0.0f, 1.0f) : 0.0f;
    server_state->scale       = 0.0f;
    server_state->loop_attenuation = (game_state->attenuation > 0.0f)
                                   ? Q_clipf(game_state->attenuation, 0.0f, 4.0f)
                                   : 0.0f;
}

static void kmq2_client_to_server(struct gclient_s *server_client, const kmq2_gclient_t *game_client)
{
    const kmq2_player_state_t *gps = &game_client->ps;
    player_state_t *sps = &server_client->ps;

    sps->pmove.pm_type = pmtype_from_game3((game3_pmtype_t)gps->pmove.pm_type);
    sps->pmove.origin[0]   = gps->pmove.origin[0] * 0.125f;
    sps->pmove.origin[1]   = gps->pmove.origin[1] * 0.125f;
    sps->pmove.origin[2]   = gps->pmove.origin[2] * 0.125f;
    sps->pmove.velocity[0] = gps->pmove.velocity[0] * 0.125f;
    sps->pmove.velocity[1] = gps->pmove.velocity[1] * 0.125f;
    sps->pmove.velocity[2] = gps->pmove.velocity[2] * 0.125f;
    sps->pmove.pm_flags    = pmflags_from_game3(gps->pmove.pm_flags, true);
    sps->pmove.pm_time     = (uint16_t)(gps->pmove.pm_time * 8);
    sps->pmove.gravity     = gps->pmove.gravity;
    sps->pmove.delta_angles[0] = SHORT2ANGLE(gps->pmove.delta_angles[0]);
    sps->pmove.delta_angles[1] = SHORT2ANGLE(gps->pmove.delta_angles[1]);
    sps->pmove.delta_angles[2] = SHORT2ANGLE(gps->pmove.delta_angles[2]);
    sps->pmove.viewheight  = 0;

    VectorCopy(gps->viewangles, sps->viewangles);
    VectorCopy(gps->viewoffset, sps->viewoffset);
    VectorCopy(gps->kick_angles, sps->kick_angles);
    VectorCopy(gps->gunangles, sps->gunangles);
    VectorCopy(gps->gunoffset, sps->gunoffset);
    sps->gunindex = gps->gunindex;
    sps->gunframe = gps->gunframe;
    sps->gunskin  = gps->gunskin;
    sps->gunrate  = 0;

    Vector4Copy(gps->blend, sps->screen_blend);
    Vector4Clear(sps->damage_blend);
    sps->fov     = gps->fov;
    if (KMQ2_IS_TFOL()) {
        sps->rdflags = (refdef_flags_t)(gps->rdflags & (RDF_UNDERWATER | RDF_NOWORLDMODEL |
                                                        RDF_IRGOGGLES | RDF_UVGOGGLES |
                                                        KMQ2_RDF_CAMERAEFFECT | KMQ2_RDF_LETTERBOX));
    } else {
        /* Gravity Bone uses bit 4 for RDF_BLOOM and standard KMQuake2 uses bits 4..5
         * for bloom/effects; keep standard refdef flags so they never collide with
         * fnTech2 RDF_TELEPORT_BIT or TFoL's KMQ2_RDF_CAMERAEFFECT. */
        sps->rdflags = (refdef_flags_t)(gps->rdflags & (RDF_UNDERWATER | RDF_NOWORLDMODEL |
                                                        RDF_IRGOGGLES | RDF_UVGOGGLES));
    }

    size_t copy_stats = min(sizeof(sps->stats), sizeof(gps->stats));
    memset(sps->stats, 0, sizeof(sps->stats));
    memcpy(sps->stats, gps->stats, copy_stats);

    if (KMQ2_IS_STANDARD()) {
        /* Map KMQuake2 high stats (251..255: TIMER_RANGE, MAXAMMO, MAXARMOR,
         * MAXHEALTH, WEAPON) into fnTech2 slots 56..60 (MAX_STATS = 64). */
        for (int k = 0; k < KMQ2_MAPPED_STAT_COUNT; k++) {
            sps->stats[KMQ2_MAPPED_STAT_BASE + k] = gps->stats[KMQ2_STAT_TIMER_RANGE + k];
        }
    }

    server_client->ping = game_client->ping;
    server_client->clientNum = 0;
}

static void convert_to_kmq2_usercmd(kmq2_usercmd_t *out, const usercmd_t *in)
{
    memset(out, 0, sizeof(*out));
    out->msec = in->msec;

    byte buttons = 0;
    if (in->buttons & BUTTON_ATTACK)
        buttons |= KMQ2_BUTTON_ATTACK;
    if (in->buttons & BUTTON_USE)
        buttons |= KMQ2_BUTTON_USE;
    if (in->buttons & BUTTON_HOLSTER)
        buttons |= KMQ2_BUTTON_ATTACK2;
    if (in->buttons & BUTTON_ANY)
        buttons |= KMQ2_BUTTON_ANY;
    out->buttons = buttons;

    out->angles[0] = (short)ANGLE2SHORT(in->angles[0]);
    out->angles[1] = (short)ANGLE2SHORT(in->angles[1]);
    out->angles[2] = (short)ANGLE2SHORT(in->angles[2]);
    out->forwardmove = in->forwardmove;
    out->sidemove    = in->sidemove;

    if (in->buttons & BUTTON_JUMP)
        out->upmove = 200;
    else if (in->buttons & BUTTON_CROUCH)
        out->upmove = -200;
    else
        out->upmove = 0;

    out->impulse    = 0;
    out->lightlevel = 128;
}

static void sync_single_edict_server_to_game(int index)
{
    edict_t *server_edict = &server_edicts[index];
    server_entity_t *sent = &sv.entities[index];

    if (KMQ2_IS_STANDARD()) {
        kmq2_std_edict_t *game_edict = KMQ2_STD_EDICT_NUM(index);

        bool server_edict_inuse = server_edict->inuse || HAS_EFFECTS(server_edict);
        if (!server_edict_inuse && !game_edict->inuse)
            return;

        game_edict->inuse = server_edict->inuse;
        if (!game_edict->inuse)
            return;

        game_edict->s.number     = server_edict->s.number;
        VectorCopy(server_edict->s.old_origin, game_edict->s.old_origin);
        game_edict->s.modelindex = server_edict->s.modelindex;
        game_edict->s.solid      = server_edict->s.solid;
        game_edict->s.event      = (int)server_edict->s.event;

        if (!in_read_level && game_edict->client && server_edict->client)
            game_edict->client->ping = server_edict->client->ping;

        game_edict->linkcount    = server_edict->linkcount;
        game_edict->area.next    = game_edict->area.prev = server_edict->linked ? &game_edict->area : NULL;
        game_edict->num_clusters = sent->num_clusters;
        memcpy(game_edict->clusternums, sent->clusternums, sizeof(game_edict->clusternums));
        game_edict->headnode     = sent->headnode;
        game_edict->areanum      = server_edict->areanum;
        game_edict->areanum2     = server_edict->areanum2;
        game_edict->svflags      = (game_edict->svflags & ~(int)KMQ2_SVF_ENGINE_MASK) |
                                   (int)(server_edict->svflags & KMQ2_SVF_ENGINE_MASK);

        VectorCopy(server_edict->mins, game_edict->mins);
        VectorCopy(server_edict->maxs, game_edict->maxs);
        VectorCopy(server_edict->absmin, game_edict->absmin);
        VectorCopy(server_edict->absmax, game_edict->absmax);
        VectorCopy(server_edict->size, game_edict->size);

        game_edict->owner = (kmq2_std_edict_t *)translate_edict_to_game(server_edict->owner);
        return;
    }

    kmq2_edict_t *game_edict = KMQ2_EDICT_NUM(index);

    bool server_edict_inuse = server_edict->inuse || HAS_EFFECTS(server_edict);
    if (!server_edict_inuse && !game_edict->inuse)
        return;

    game_edict->inuse = server_edict->inuse;
    if (!game_edict->inuse)
        return;

    game_edict->s.number     = server_edict->s.number;
    VectorCopy(server_edict->s.old_origin, game_edict->s.old_origin);
    game_edict->s.modelindex = server_edict->s.modelindex;
    game_edict->s.solid      = server_edict->s.solid;
    game_edict->s.event      = (int)server_edict->s.event;

    if (!in_read_level && game_edict->client && server_edict->client)
        game_edict->client->ping = server_edict->client->ping;

    game_edict->linkcount    = server_edict->linkcount;
    game_edict->area.next    = game_edict->area.prev = server_edict->linked ? &game_edict->area : NULL;
    game_edict->num_clusters = sent->num_clusters;
    memcpy(game_edict->clusternums, sent->clusternums, sizeof(game_edict->clusternums));
    game_edict->headnode     = sent->headnode;
    game_edict->areanum      = server_edict->areanum;
    game_edict->areanum2     = server_edict->areanum2;
    game_edict->svflags      = (game_edict->svflags & ~(int)KMQ2_SVF_ENGINE_MASK) |
                               (int)(server_edict->svflags & KMQ2_SVF_ENGINE_MASK);

    VectorCopy(server_edict->mins, game_edict->mins);
    VectorCopy(server_edict->maxs, game_edict->maxs);
    VectorCopy(server_edict->absmin, game_edict->absmin);
    VectorCopy(server_edict->absmax, game_edict->absmax);
    VectorCopy(server_edict->size, game_edict->size);

    game_edict->owner = translate_edict_to_game(server_edict->owner);
}

static void sync_edicts_server_to_game(void)
{
    if (!kmq2_export || !server_edicts)
        return;
    for (int i = 0; i < game_export.num_edicts; i++)
        sync_single_edict_server_to_game(i);
    kmq2_export->num_edicts = game_export.num_edicts;
}

static void sync_single_edict_game_to_server(int index)
{
    edict_t *server_edict = &server_edicts[index];
    server_entity_t *sent = &sv.entities[index];

    if (KMQ2_IS_STANDARD()) {
        kmq2_std_edict_t *game_edict = KMQ2_STD_EDICT_NUM(index);

        if (!in_read_level) {
            if (game_edict->client) {
                if (!server_edict->client)
                    server_edict->client = Z_Mallocz(sizeof(struct gclient_s));
                kmq2_client_to_server(server_edict->client, game_edict->client);
                server_edict->client->clientNum = (index > 0) ? (index - 1) : 0;
            } else if (server_edict->client) {
                Z_Free(server_edict->client);
                server_edict->client = NULL;
            }
        }

        bool game_edict_inuse = game_edict->inuse || HAS_EFFECTS(game_edict);
        if (!game_edict_inuse && !server_edict->inuse)
            return;

        server_edict->inuse = game_edict->inuse != 0;
        kmq2_std_entity_state_to_server(&server_edict->s, &game_edict->s);
        if (!server_edict->inuse)
            return;

        if (!game_edict->area.next && !game_edict->area.prev && (sent->area.next || sent->area.prev))
            PF_UnlinkEdict(server_edict);

        server_edict->svflags  = (svflags_t)((uint32_t)game_edict->svflags & KMQ2_SVF_ENGINE_MASK);
        VectorCopy(game_edict->mins, server_edict->mins);
        VectorCopy(game_edict->maxs, server_edict->maxs);
        VectorCopy(game_edict->absmin, server_edict->absmin);
        VectorCopy(game_edict->absmax, server_edict->absmax);
        VectorCopy(game_edict->size, server_edict->size);
        server_edict->solid    = (solid_t)game_edict->solid;
        server_edict->clipmask = (contents_t)game_edict->clipmask;
        server_edict->owner    = translate_edict_from_game((kmq2_edict_t *)game_edict->owner);
        return;
    }

    kmq2_edict_t *game_edict = KMQ2_EDICT_NUM(index);

    if (!in_read_level) {
        if (game_edict->client) {
            if (!server_edict->client)
                server_edict->client = Z_Mallocz(sizeof(struct gclient_s));
            kmq2_client_to_server(server_edict->client, game_edict->client);
            server_edict->client->clientNum = (index > 0) ? (index - 1) : 0;
        } else if (server_edict->client) {
            Z_Free(server_edict->client);
            server_edict->client = NULL;
        }
    }

    bool game_edict_inuse = game_edict->inuse || HAS_EFFECTS(game_edict);
    if (!game_edict_inuse && !server_edict->inuse)
        return;

    server_edict->inuse = game_edict->inuse != 0;
    kmq2_entity_state_to_server(&server_edict->s, &game_edict->s);
    if (!server_edict->inuse)
        return;

    if (!game_edict->area.next && !game_edict->area.prev && (sent->area.next || sent->area.prev))
        PF_UnlinkEdict(server_edict);

    /* Only expose shared Q2 SVF bits to the server so KMQuake2/Lazarus flags
     * (SVF_DAMAGEABLE=0x08, SVF_TRIGGER_CAMOWNER=0x10, SVF_MUD=0x20, SVF_GIB=0x40)
     * never collide with fnTech2/KEX SVF_PLAYER/SVF_BOT/SVF_NOBOTS/SVF_RESPAWNING. */
    server_edict->svflags  = (svflags_t)((uint32_t)game_edict->svflags & KMQ2_SVF_ENGINE_MASK);
    VectorCopy(game_edict->mins, server_edict->mins);
    VectorCopy(game_edict->maxs, server_edict->maxs);
    VectorCopy(game_edict->absmin, server_edict->absmin);
    VectorCopy(game_edict->absmax, server_edict->absmax);
    VectorCopy(game_edict->size, server_edict->size);
    server_edict->solid    = (solid_t)game_edict->solid;
    server_edict->clipmask = (contents_t)game_edict->clipmask;
    server_edict->owner    = translate_edict_from_game(game_edict->owner);
}

static void sync_edicts_game_to_server(void)
{
    if (!kmq2_export || !server_edicts)
        return;
    int max_e = game_export.max_edicts;
    int count = kmq2_export->num_edicts;
    if (count < 0)
        count = 0;
    if (count > max_e)
        count = max_e;
    int prev = game_export.num_edicts;
    if (prev > max_e)
        prev = max_e;
    for (int i = 0; i < count; i++)
        sync_single_edict_game_to_server(i);
    for (int i = count; i < prev; i++)
        server_edicts[i].inuse = false;
    game_export.num_edicts = count;
}

/* -------------------------------------------------------------------------
 * Save / Load JSON bridge (temp file + ASCII85, matching game3_proxy)
 * ------------------------------------------------------------------------- */

static char *kmq2_make_temp_directory(void)
{
#if defined(_WIN32)
    static unsigned int seq = 0;
    char base[MAX_OSPATH];
    DWORD base_len = GetTempPathA((DWORD)sizeof(base), base);
    if (base_len == 0 || base_len >= sizeof(base))
        Q_strlcpy(base, ".", sizeof(base));
    DWORD pid = GetCurrentProcessId();
    char temp_name[MAX_OSPATH];
    for (int attempt = 0; attempt < 256; attempt++) {
        seq++;
        if (Q_snprintf(temp_name, sizeof(temp_name), "%sfntech2_kmq2_%lu_%u",
                       base, (unsigned long)pid, seq) >= sizeof(temp_name))
            return NULL;
        if (_mkdir(temp_name) == 0)
            return Z_CopyString(temp_name);
        if (errno != EEXIST)
            return NULL;
    }
    return NULL;
#else
    char temp_dir[MAX_OSPATH];
    Q_strlcpy(temp_dir, "/tmp/fntech2-kmq2-XXXXXXXX", sizeof(temp_dir));
    if (!mkdtemp(temp_dir))
        return NULL;
    return Z_CopyString(temp_dir);
#endif
}

static char *kmq2_read_as_base85(const char *filename, size_t *result_size)
{
    FILE *f = fopen(filename, "rb");
    if (!f) {
        kmq2_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "Couldn't open %s", filename);
    }

    struct base85_context_t ctx;
    ascii85_context_init(&ctx);

    uint8_t buf[1024];
    while (!feof(f)) {
        size_t num_read = fread(buf, 1, sizeof(buf), f);
        if (num_read == 0 && ferror(f)) {
            fclose(f);
            ascii85_context_destroy(&ctx);
            kmq2_cleanup_active_temp_save();
            Com_Error(ERR_DROP, "Error reading %s", filename);
        }
        if (num_read > 0)
            ascii85_encode(buf, num_read, &ctx);
    }
    fclose(f);

    ascii85_encode_last(&ctx);

    const char *encoded_data = (const char *)ascii85_get_output(&ctx, result_size);
    char *result = Z_CopyString(encoded_data);
    ascii85_context_destroy(&ctx);
    return result;
}

static void kmq2_write_as_base85(const char *filename, const char *base85)
{
    FILE *f = fopen(filename, "wb");
    if (!f) {
        kmq2_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "Couldn't open %s", filename);
    }

    struct base85_context_t ctx;
    ascii85_context_init(&ctx);

    ascii85_decode((const uint8_t *)base85, strlen(base85), &ctx);
    ascii85_decode_last(&ctx);

    size_t data_size = 0;
    const uint8_t *data = ascii85_get_output(&ctx, &data_size);
    if (data_size > 0 && fwrite(data, 1, data_size, f) != data_size) {
        fclose(f);
        ascii85_context_destroy(&ctx);
        kmq2_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "Error writing %s", filename);
    }
    fclose(f);
    ascii85_context_destroy(&ctx);
}

static char *wrap_WriteGameJson(bool autosave, size_t *json_size)
{
    sync_all_cvars_to_kmq2();
    sync_edicts_server_to_game();

    kmq2_cleanup_active_temp_save();
    char *save_dir = kmq2_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to save game");

    Q_strlcpy(kmq2_active_temp_dir, save_dir, sizeof(kmq2_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kmq2_active_temp_file, sizeof(kmq2_active_temp_file), "%s/game.ssv", kmq2_active_temp_dir);
    kmq2_export->WriteGame(kmq2_active_temp_file, autosave);

    char *result = kmq2_read_as_base85(kmq2_active_temp_file, json_size);
    kmq2_cleanup_active_temp_save();
    return result;
}

static void wrap_ReadGameJson(const char *json)
{
    sync_all_cvars_to_kmq2();

    kmq2_cleanup_active_temp_save();
    char *save_dir = kmq2_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to load game");

    Q_strlcpy(kmq2_active_temp_dir, save_dir, sizeof(kmq2_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kmq2_active_temp_file, sizeof(kmq2_active_temp_file), "%s/game.ssv", kmq2_active_temp_dir);
    kmq2_write_as_base85(kmq2_active_temp_file, json);

    kmq2_export->ReadGame(kmq2_active_temp_file);

    kmq2_cleanup_active_temp_save();
    sync_edicts_game_to_server();
}

static char *wrap_WriteLevelJson(bool transition, size_t *json_size)
{
    (void)transition;
    sync_all_cvars_to_kmq2();
    sync_edicts_server_to_game();

    kmq2_cleanup_active_temp_save();
    char *save_dir = kmq2_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to save level");

    Q_strlcpy(kmq2_active_temp_dir, save_dir, sizeof(kmq2_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kmq2_active_temp_file, sizeof(kmq2_active_temp_file), "%s/level.sav", kmq2_active_temp_dir);
    kmq2_export->WriteLevel(kmq2_active_temp_file);

    char *result = kmq2_read_as_base85(kmq2_active_temp_file, json_size);
    kmq2_cleanup_active_temp_save();
    return result;
}

static void wrap_ReadLevelJson(const char *json)
{
    sync_all_cvars_to_kmq2();

    const bool restore_effects = GB_HasEffectLayout(kmq2_abi_mode, kmq2_export->edict_size);
    gb_effects_t effects = { 0 };
    if (restore_effects && !GB_LevelEffects(&effects, kmq2_export, false))
        Com_Error(ERR_DROP, "Gravity Bone: invalid map effects before level load");

    kmq2_cleanup_active_temp_save();
    char *save_dir = kmq2_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to load level");

    Q_strlcpy(kmq2_active_temp_dir, save_dir, sizeof(kmq2_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kmq2_active_temp_file, sizeof(kmq2_active_temp_file), "%s/level.sav", kmq2_active_temp_dir);
    kmq2_write_as_base85(kmq2_active_temp_file, json);

    in_read_level = true;
    kmq2_export->ReadLevel(kmq2_active_temp_file);
    in_read_level = false;

    kmq2_cleanup_active_temp_save();

    if (restore_effects && !GB_LevelEffects(&effects, kmq2_export, true))
        Com_Error(ERR_DROP, "Gravity Bone: saved effects do not match the spawned map");

    sync_edicts_game_to_server();
}

static bool wrap_CanSave(void)
{
    if (sv_maxclients->integer == 1 &&
        svs.client_pool &&
        svs.client_pool[0].edict &&
        svs.client_pool[0].edict->client &&
        svs.client_pool[0].edict->client->ps.stats[STAT_HEALTH] <= 0) {
        Com_Printf("Can't savegame while dead!\n");
        return false;
    }
    return true;
}

/* -------------------------------------------------------------------------
 * Exported fnTech2 game_export_t lifecycle callbacks
 * ------------------------------------------------------------------------- */

static void wrap_PreInit(void) { }

static void wrap_Init(void)
{
    /* Ensure KMQuake2 engine identity / fog / commentary cvars are synced before Init() */
    wrap_cvar("vid_ref", "gl", 0);
    wrap_cvar("gl_driver", "opengl32", 0);
    wrap_cvar("gl_driver_fog", "opengl32", 0);
    wrap_cvar("sv_engine", "KMQuake2", 0);
    wrap_cvar("sv_engine_version", "0.20", 0);
    wrap_cvar("commentary", "0", 0);

    sync_all_cvars_to_kmq2();
    kmq2_export->Init();

    PmoveEnableExt(&svs.pmp);
    svs.pmp.extended_server_ver = 2;

    if (kmq2_export->max_edicts <= 0 || kmq2_export->max_edicts > MAX_EDICTS)
        Com_Error(ERR_DROP, "kmq2_proxy: bad max_edicts %d", kmq2_export->max_edicts);

    server_edicts = Z_Mallocz(sizeof(edict_t) * (size_t)kmq2_export->max_edicts);
    game_export.edicts     = server_edicts;
    game_export.edict_size = sizeof(edict_t);
    game_export.max_edicts = kmq2_export->max_edicts;
    game_export.num_edicts = kmq2_export->num_edicts;

    sync_edicts_game_to_server();
}

static void wrap_Shutdown(void)
{
    clear_staged_ops();
    close_all_open_handles();
    kmq2_cleanup_active_temp_save();
    active_think_edict = NULL;
    in_read_level = false;

    if (kmq2_export && kmq2_export->Shutdown)
        kmq2_export->Shutdown();

    if (server_edicts) {
        int max_edicts = kmq2_export ? kmq2_export->max_edicts : game_export.max_edicts;
        for (int i = 0; i < max_edicts; i++)
            Z_Free(server_edicts[i].client);
        Z_Free(server_edicts);
        server_edicts = NULL;
    }

    kmq2_export = NULL;
    num_shadow_cvars = 0;
}

static void wrap_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    sync_all_cvars_to_kmq2();
    sync_edicts_server_to_game();
    kmq2_export->SpawnEntities(mapname, entstring, spawnpoint);
    sync_edicts_game_to_server();
}

static bool kmq2_edict_ignored(edict_t *ent, edict_t **ignore, size_t num_ignore)
{
    for (size_t i = 0; i < num_ignore; i++) {
        if (ent == ignore[i])
            return true;
    }
    return false;
}

static edict_t *wrap_ClientChooseSlot(const char *userinfo, const char *social_id, bool isBot,
                                      edict_t **ignore, size_t num_ignore, bool cinematic)
{
    (void)userinfo;
    (void)social_id;
    (void)isBot;
    (void)cinematic;

    if (!svs.client_pool)
        return NULL;

    int maxcl = min(sv_maxclients->integer, svs.maxclients);
    for (int i = 0; i < maxcl; i++) {
        client_t *cl = &svs.client_pool[i];
        if (!kmq2_edict_ignored(cl->edict, ignore, num_ignore) && cl->state == cs_free)
            return cl->edict;
    }
    return NULL;
}

static bool wrap_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    sync_all_cvars_to_kmq2();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    bool result = kmq2_export->ClientConnect(translate_edict_to_game(ent), userinfo) != 0;
    sync_single_edict_game_to_server(ent_idx);
    game_export.num_edicts = kmq2_clamped_num_edicts();
    return result;
}

static void wrap_ClientBegin(edict_t *ent)
{
    sync_all_cvars_to_kmq2();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    kmq2_export->ClientBegin(translate_edict_to_game(ent));
    sync_edicts_game_to_server();
}

static void wrap_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    sync_all_cvars_to_kmq2();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    kmq2_export->ClientUserinfoChanged(translate_edict_to_game(ent), (char *)userinfo);
    sync_single_edict_game_to_server(ent_idx);
    game_export.num_edicts = kmq2_clamped_num_edicts();
}

static void wrap_ClientDisconnect(edict_t *ent)
{
    sync_all_cvars_to_kmq2();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    kmq2_export->ClientDisconnect(translate_edict_to_game(ent));
    sync_single_edict_game_to_server(ent_idx);
    game_export.num_edicts = kmq2_clamped_num_edicts();
}

static void wrap_ClientCommand(edict_t *ent)
{
    sync_all_cvars_to_kmq2();
    sync_edicts_server_to_game();
    kmq2_export->ClientCommand(translate_edict_to_game(ent));
    sync_edicts_game_to_server();
}

static void wrap_ClientThink(edict_t *ent, usercmd_t *cmd)
{
    sync_all_cvars_to_kmq2();
    kmq2_edict_t *gent = translate_edict_to_game(ent);
    if (!gent || !cmd)
        return;
    sync_single_edict_server_to_game(NUM_FOR_EDICT(ent));

    kmq2_usercmd_t game_cmd;
    convert_to_kmq2_usercmd(&game_cmd, cmd);
    game_cmd.lightlevel = SV_GetClientLightLevel(ent);

    active_think_edict = gent;
    kmq2_export->ClientThink(gent, &game_cmd);
    active_think_edict = NULL;

    sync_edicts_game_to_server();
}

static void wrap_RunFrame(bool main_loop)
{
    (void)main_loop;
    sync_all_cvars_to_kmq2();
    sync_edicts_server_to_game();
    kmq2_export->RunFrame();
    sync_edicts_game_to_server();
}

static void wrap_PrepFrame(void)
{
    if (!kmq2_export || !server_edicts)
        return;
    int count = kmq2_clamped_num_edicts();
    for (int i = 1; i < count; i++) {
        if (KMQ2_IS_STANDARD())
            KMQ2_STD_EDICT_NUM(i)->s.event = 0;
        else
            KMQ2_EDICT_NUM(i)->s.event = 0;
        server_edicts[i].s.event = EV_NONE;
    }
}

static void wrap_ServerCommand(void)
{
    sync_all_cvars_to_kmq2();
    sync_edicts_server_to_game();
    kmq2_export->ServerCommand();
    sync_edicts_game_to_server();
}

static void *wrap_GetExtension(const char *name) { (void)name; return NULL; }
static void wrap_Bot_SetWeapon(edict_t *e, const int w, const bool i) { (void)e; (void)w; (void)i; }
static void wrap_Bot_TriggerEdict(edict_t *e, edict_t *t) { (void)e; (void)t; }
static void wrap_Bot_UseItem(edict_t *e, const int32_t id) { (void)e; (void)id; }
static int32_t wrap_Bot_GetItemID(const char *c) { (void)c; return 0; }
static void wrap_Edict_ForceLookAtPoint(edict_t *e, const vec3_t p) { (void)e; (void)p; }
static bool wrap_Bot_PickedUpItem(edict_t *e, edict_t *i) { (void)e; (void)i; return false; }
static bool wrap_Entity_IsVisibleToPlayer(edict_t *e, edict_t *p) { (void)e; (void)p; return true; }
static const shadow_light_data_t *wrap_GetShadowLightData(int32_t n) { (void)n; return NULL; }

/* -------------------------------------------------------------------------
 * Entry point
 * ------------------------------------------------------------------------- */

game_export_t *GetKmq2Proxy(game_import_t *import, void *kmq2_entry, kmq2_abi_mode_t abi_mode, int *out_apiversion)
{
    game_import = *import;
    kmq2_abi_mode = abi_mode;
    in_read_level = false;
    num_shadow_cvars = 0;
    clear_staged_ops();
    memset(open_files, 0, sizeof(open_files));

    /* Standard KMQuake2 0.20-0.21 DLLs (baseq2, missionpack, rogue, zaero)
     * call gi.cvar() inside GetGameAPI() before Init() to query renderer and
     * fog driver cvars. Pre-register them before invoking entry(). */
    wrap_cvar("vid_ref", "gl", 0);
    wrap_cvar("gl_driver", "opengl32", 0);
    wrap_cvar("gl_driver_fog", "opengl32", 0);
    wrap_cvar("sv_engine", "KMQuake2", 0);
    wrap_cvar("sv_engine_version", "0.20", 0);
    wrap_cvar("commentary", "0", 0);

    kmq2_game_import_t kmq2_import;
    memset(&kmq2_import, 0, sizeof(kmq2_import));

    kmq2_import.bprintf           = wrap_bprintf;
    kmq2_import.dprintf           = wrap_dprintf;
    kmq2_import.cprintf           = wrap_cprintf;
    kmq2_import.centerprintf      = wrap_centerprintf;
    kmq2_import.sound             = wrap_sound;
    kmq2_import.positioned_sound  = wrap_positioned_sound;
    kmq2_import.configstring      = wrap_configstring;
    kmq2_import.error             = wrap_error;
    kmq2_import.modelindex        = import->modelindex;
    kmq2_import.soundindex        = import->soundindex;
    kmq2_import.imageindex        = import->imageindex;
    kmq2_import.setmodel          = wrap_setmodel;
    kmq2_import.trace             = wrap_trace;
    kmq2_import.pointcontents     = wrap_pointcontents;
    kmq2_import.inPVS             = wrap_inPVS;
    kmq2_import.inPHS             = wrap_inPHS;
    kmq2_import.SetAreaPortalState = wrap_SetAreaPortalState;
    kmq2_import.AreasConnected    = wrap_AreasConnected;
    kmq2_import.linkentity        = wrap_linkentity;
    kmq2_import.unlinkentity      = wrap_unlinkentity;
    kmq2_import.BoxEdicts         = wrap_BoxEdicts;
    kmq2_import.Pmove             = wrap_Pmove;
    kmq2_import.multicast         = wrap_multicast;
    kmq2_import.unicast           = wrap_unicast;
    kmq2_import.WriteChar         = wrap_WriteChar;
    kmq2_import.WriteByte         = wrap_WriteByte;
    kmq2_import.WriteShort        = wrap_WriteShort;
    kmq2_import.WriteLong         = wrap_WriteLong;
    kmq2_import.WriteFloat        = wrap_WriteFloat;
    kmq2_import.WriteString       = wrap_WriteString;
    kmq2_import.WritePosition     = wrap_WritePosition;
    kmq2_import.WriteDir          = wrap_WriteDir;
    kmq2_import.WriteAngle        = wrap_WriteAngle;
    kmq2_import.TagMalloc         = wrap_TagMalloc;
    kmq2_import.TagFree           = import->TagFree;
    kmq2_import.FreeTags          = wrap_FreeTags;
    kmq2_import.cvar              = wrap_cvar;
    kmq2_import.cvar_set          = wrap_cvar_set;
    kmq2_import.cvar_forceset     = wrap_cvar_forceset;
    kmq2_import.argc              = import->argc;
    kmq2_import.argv              = wrap_argv;
    kmq2_import.args              = wrap_args;
    kmq2_import.AddCommandString  = import->AddCommandString;
    kmq2_import.DebugGraph        = import->DebugGraph;

    /* 45..47: Gravity Bone & TFoL extensions */
    kmq2_import.ListPak           = wrap_ListPak;
    kmq2_import.LoadFile          = wrap_LoadFile;
    kmq2_import.FreeFile          = wrap_FreeFile;

    /* 48..59: TFoL / KMQuake2 0.20 filesystem extensions */
    kmq2_import.FreeFileList       = wrap_FreeFileList;
    kmq2_import.OpenFile           = wrap_OpenFile;
    kmq2_import.OpenCompressedFile = wrap_OpenCompressedFile;
    kmq2_import.CloseFile          = wrap_CloseFile;
    kmq2_import.FRead              = wrap_FRead;
    kmq2_import.FWrite             = wrap_FWrite;
    kmq2_import.GameDir            = wrap_GameDir;
    kmq2_import.SaveGameDir        = wrap_SaveGameDir;
    kmq2_import.CreatePath         = wrap_CreatePath;
    kmq2_import.GetFileList        = wrap_GetFileList;
    kmq2_import.FSeek              = wrap_FSeek;
    kmq2_import.FTell              = wrap_FTell;

    kmq2_game_export_t *(*entry)(kmq2_game_import_t *) = kmq2_entry;
    kmq2_export = entry(&kmq2_import);
    if (!kmq2_export)
        Com_Error(ERR_DROP, "KMQuake2 game library returned NULL exports");

    if (out_apiversion)
        *out_apiversion = kmq2_export->apiversion;

    if (kmq2_export->apiversion != KMQ2_GAME_API_VERSION) {
        kmq2_export = NULL;
        return NULL;
    }

    memset(&game_export, 0, sizeof(game_export));
    game_export.apiversion            = GAME_API_VERSION;
    game_export.PreInit               = wrap_PreInit;
    game_export.Init                  = wrap_Init;
    game_export.Shutdown              = wrap_Shutdown;
    game_export.SpawnEntities         = wrap_SpawnEntities;
    game_export.WriteGameJson         = wrap_WriteGameJson;
    game_export.ReadGameJson          = wrap_ReadGameJson;
    game_export.WriteLevelJson        = wrap_WriteLevelJson;
    game_export.ReadLevelJson         = wrap_ReadLevelJson;
    game_export.CanSave               = wrap_CanSave;
    game_export.ClientChooseSlot      = wrap_ClientChooseSlot;
    game_export.ClientConnect         = wrap_ClientConnect;
    game_export.ClientBegin           = wrap_ClientBegin;
    game_export.ClientUserinfoChanged = wrap_ClientUserinfoChanged;
    game_export.ClientDisconnect      = wrap_ClientDisconnect;
    game_export.ClientCommand         = wrap_ClientCommand;
    game_export.ClientThink           = wrap_ClientThink;
    game_export.RunFrame              = wrap_RunFrame;
    game_export.PrepFrame             = wrap_PrepFrame;
    game_export.ServerCommand         = wrap_ServerCommand;
    game_export.Pmove                 = NULL;
    game_export.GetExtension          = wrap_GetExtension;
    game_export.Bot_SetWeapon         = wrap_Bot_SetWeapon;
    game_export.Bot_TriggerEdict      = wrap_Bot_TriggerEdict;
    game_export.Bot_UseItem           = wrap_Bot_UseItem;
    game_export.Bot_GetItemID         = wrap_Bot_GetItemID;
    game_export.Edict_ForceLookAtPoint = wrap_Edict_ForceLookAtPoint;
    game_export.Bot_PickedUpItem      = wrap_Bot_PickedUpItem;
    game_export.Entity_IsVisibleToPlayer = wrap_Entity_IsVisibleToPlayer;
    game_export.GetShadowLightData    = wrap_GetShadowLightData;

    return &game_export;
}
