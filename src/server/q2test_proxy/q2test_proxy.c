/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Isolated server game ABI boundary proxy for the October 1997 Quake II
 * Technology Test (q2-test, gamex86.dll API v1, 42-slot game_import_t,
 * 20-field game_export_t, 80-byte entity_state_t, 168-byte player_state_t,
 * 24-byte QuakeWorld-style usercmd_t, and protocol 25 wire opcodes).
 */

#include "../server.h"
#include "q2test_proxy.h"
#include "shared/base85.h"

#include <errno.h>
#if HAVE_MALLOC_H
#include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>

#define Q2TEST_MAX_WRITE_OPS    1024

typedef enum {
    Q2T_OP_CHAR,
    Q2T_OP_BYTE,
    Q2T_OP_SHORT,
    Q2T_OP_LONG,
    Q2T_OP_FLOAT,
    Q2T_OP_STRING,
    Q2T_OP_POS,
    Q2T_OP_DIR,
    Q2T_OP_ANGLE
} q2test_write_op_type_t;

typedef struct {
    q2test_write_op_type_t  type;
    int                     i;
    float                   f;
    vec3_t                  v;
    char                    *s;
} q2test_write_op_t;

static game_import_t        game_import;
static q2test_game_export_t *q2test_export;
static game_export_t        game_export;
static edict_t              *server_edicts;
static bool                 q2test_loadgame_pending;
static bool                 q2test_in_read_level;
static char                 q2test_temp_save_dir[MAX_OSPATH];
static char                 q2test_temp_save_file[MAX_OSPATH];

static void q2test_cleanup_temp_save(void)
{
    if (q2test_temp_save_file[0]) {
        os_unlink(q2test_temp_save_file);
        q2test_temp_save_file[0] = '\0';
    }
    if (q2test_temp_save_dir[0]) {
        os_rmdir(q2test_temp_save_dir);
        q2test_temp_save_dir[0] = '\0';
    }
}

static q2test_write_op_t    staged_ops[Q2TEST_MAX_WRITE_OPS];
static int                  num_staged_ops;
static bool                 staged_overflow;

static csurface_v3_t        q2test_null_surface = { "", 0, 0 };

#define Q2T_EDICT_NUM(n)     ((q2test_edict_t *)((byte *)q2test_export->edicts + (size_t)q2test_export->edict_size * (size_t)(n)))
#define NUM_FOR_Q2T_EDICT(e) ((int)(((byte *)(e) - (byte *)q2test_export->edicts) / q2test_export->edict_size))

static void sync_single_edict_server_to_game(int index);
static void sync_single_edict_game_to_server(int index);
static void sync_edicts_server_to_game(void);
static void sync_edicts_game_to_server(void);

static int q2test_clamped_num_edicts(void)
{
    if (!q2test_export)
        return 0;
    int n = q2test_export->num_edicts;
    if (n < 0)
        return 0;
    if (n > Q2TEST_MAX_EDICTS)
        return Q2TEST_MAX_EDICTS;
    return n;
}

static edict_t *translate_edict_from_game(q2test_edict_t *gent)
{
    if (!gent || !q2test_export || !q2test_export->edicts || !server_edicts)
        return NULL;
    int esize = q2test_export->edict_size;
    if (esize <= 0)
        return NULL;
    const byte *base = (const byte *)q2test_export->edicts;
    const byte *ptr = (const byte *)gent;
    if (ptr < base)
        return NULL;
    size_t off = (size_t)(ptr - base);
    if (off % (size_t)esize != 0)
        return NULL;
    size_t idx = off / (size_t)esize;
    if (idx >= (size_t)Q2TEST_MAX_EDICTS)
        return NULL;
    return &server_edicts[idx];
}

static q2test_edict_t *translate_edict_to_game(edict_t *sent)
{
    if (!sent || !q2test_export || !q2test_export->edicts || !server_edicts)
        return NULL;
    int idx = (int)(sent - server_edicts);
    if (idx < 0 || idx >= Q2TEST_MAX_EDICTS)
        return NULL;
    return Q2T_EDICT_NUM(idx);
}

/* -------------------------------------------------------------------------
 * Staged Write* buffer with Q2Test -> engine protocol opcode translation
 * ------------------------------------------------------------------------- */

static void clear_staged_ops(void)
{
    for (int i = 0; i < num_staged_ops; i++) {
        if (staged_ops[i].s) {
            Z_Free(staged_ops[i].s);
            staged_ops[i].s = NULL;
        }
    }
    num_staged_ops = 0;
    staged_overflow = false;
}

static q2test_write_op_t *push_staged_op(q2test_write_op_type_t type)
{
    if (num_staged_ops >= Q2TEST_MAX_WRITE_OPS) {
        staged_overflow = true;
        return NULL;
    }
    q2test_write_op_t *op = &staged_ops[num_staged_ops++];
    memset(op, 0, sizeof(*op));
    op->type = type;
    return op;
}

static void emit_raw_op(const q2test_write_op_t *op)
{
    switch (op->type) {
    case Q2T_OP_CHAR:   game_import.WriteChar(op->i); break;
    case Q2T_OP_BYTE:   game_import.WriteByte(op->i); break;
    case Q2T_OP_SHORT:  game_import.WriteShort(op->i); break;
    case Q2T_OP_LONG:   game_import.WriteLong(op->i); break;
    case Q2T_OP_FLOAT:  game_import.WriteFloat(op->f); break;
    case Q2T_OP_STRING: game_import.WriteString(op->s ? op->s : ""); break;
    case Q2T_OP_POS:    game_import.WritePosition(op->v); break;
    case Q2T_OP_DIR:    game_import.WriteDir(op->v); break;
    case Q2T_OP_ANGLE:  game_import.WriteAngle(op->f); break;
    }
}

typedef enum {
    Q2T_TE_SHAPE_UNKNOWN = 0,
    Q2T_TE_SHAPE_POS,                   /* [POS] */
    Q2T_TE_SHAPE_POS_DIR,               /* [POS, DIR] */
    Q2T_TE_SHAPE_POS_POS,               /* [POS, POS] */
    Q2T_TE_SHAPE_BYTE_POS_DIR_BYTE,     /* [BYTE count, POS, DIR, BYTE color] */
    Q2T_TE_SHAPE_SHORT_POS_POS,         /* [SHORT ent, POS, POS] */
} q2test_te_shape_t;

static q2test_te_shape_t q2test_classify_staged_te_shape(void)
{
    int n = num_staged_ops - 2;
    if (n == 1 && staged_ops[2].type == Q2T_OP_POS)
        return Q2T_TE_SHAPE_POS;
    if (n == 2 && staged_ops[2].type == Q2T_OP_POS && staged_ops[3].type == Q2T_OP_DIR)
        return Q2T_TE_SHAPE_POS_DIR;
    if (n == 2 && staged_ops[2].type == Q2T_OP_POS && staged_ops[3].type == Q2T_OP_POS)
        return Q2T_TE_SHAPE_POS_POS;
    if (n == 4 &&
        staged_ops[2].type == Q2T_OP_BYTE &&
        staged_ops[3].type == Q2T_OP_POS &&
        staged_ops[4].type == Q2T_OP_DIR &&
        staged_ops[5].type == Q2T_OP_BYTE)
        return Q2T_TE_SHAPE_BYTE_POS_DIR_BYTE;
    if (n == 3 &&
        staged_ops[2].type == Q2T_OP_SHORT &&
        staged_ops[3].type == Q2T_OP_POS &&
        staged_ops[4].type == Q2T_OP_POS)
        return Q2T_TE_SHAPE_SHORT_POS_POS;
    return Q2T_TE_SHAPE_UNKNOWN;
}

static q2test_te_shape_t q2test_retail_te_shape(int retail_te)
{
    switch (retail_te) {
    case TE_EXPLOSION1:
    case TE_EXPLOSION2:
    case TE_ROCKET_EXPLOSION:
    case TE_GRENADE_EXPLOSION:
    case TE_BFG_EXPLOSION:
    case TE_BFG_BIGEXPLOSION:
    case TE_BOSSTPORT:
    case TE_ROCKET_EXPLOSION_WATER:
    case TE_GRENADE_EXPLOSION_WATER:
        return Q2T_TE_SHAPE_POS;
    case TE_GUNSHOT:
    case TE_BLOOD:
    case TE_BLASTER:
    case TE_SHOTGUN:
    case TE_SPARKS:
    case TE_BULLET_SPARKS:
    case TE_SCREEN_SPARKS:
    case TE_SHIELD_SPARKS:
        return Q2T_TE_SHAPE_POS_DIR;
    case TE_RAILTRAIL:
    case TE_BUBBLETRAIL:
    case TE_BFG_LASER:
        return Q2T_TE_SHAPE_POS_POS;
    case TE_SPLASH:
    case TE_LASER_SPARKS:
    case TE_WELDING_SPARKS:
        return Q2T_TE_SHAPE_BYTE_POS_DIR_BYTE;
    case TE_PARASITE_ATTACK:
    case TE_MEDIC_CABLE_ATTACK:
        return Q2T_TE_SHAPE_SHORT_POS_POS;
    default:
        return Q2T_TE_SHAPE_UNKNOWN;
    }
}

static bool flush_staged_ops(void)
{
    if (staged_overflow || num_staged_ops <= 0) {
        clear_staged_ops();
        return false;
    }

    if (staged_ops[0].type != Q2T_OP_BYTE) {
        for (int i = 0; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        clear_staged_ops();
        return true;
    }

    int q2t_svc = staged_ops[0].i;
    switch (q2t_svc) {
    case Q2T_SVC_MUZZLEFLASH:
        game_import.WriteByte(svc_muzzleflash);
        for (int i = 1; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        break;

    case Q2T_SVC_MUZZLEFLASH2:
        game_import.WriteByte(svc_muzzleflash2);
        for (int i = 1; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        break;

    case Q2T_SVC_TEMP_ENTITY:
        if (num_staged_ops < 2 || staged_ops[1].type != Q2T_OP_BYTE) {
            clear_staged_ops();
            return false;
        }
        {
            int q2t_te = staged_ops[1].i;
            q2test_te_shape_t actual_shape = q2test_classify_staged_te_shape();
            int retail_te = Q2Test_TranslateTempEntity(q2t_te);
            if (retail_te < 0 || q2test_retail_te_shape(retail_te) != actual_shape) {
                switch (actual_shape) {
                case Q2T_TE_SHAPE_POS:
                    retail_te = TE_EXPLOSION1;
                    break;
                case Q2T_TE_SHAPE_POS_DIR:
                    retail_te = TE_SPARKS;
                    break;
                case Q2T_TE_SHAPE_POS_POS:
                    retail_te = TE_BUBBLETRAIL;
                    break;
                case Q2T_TE_SHAPE_BYTE_POS_DIR_BYTE:
                    retail_te = (staged_ops[5].i >= 0 && staged_ops[5].i <= SPLASH_BLOOD)
                                    ? TE_SPLASH
                                    : TE_LASER_SPARKS;
                    break;
                case Q2T_TE_SHAPE_SHORT_POS_POS:
                    retail_te = TE_PARASITE_ATTACK;
                    break;
                default:
                    Com_DWPrintf("q2test_proxy: dropping unrecognized Q2Test TE %d (ops=%d)\n",
                                 q2t_te, num_staged_ops - 2);
                    clear_staged_ops();
                    return false;
                }
            }
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(retail_te);
            for (int i = 2; i < num_staged_ops; i++)
                emit_raw_op(&staged_ops[i]);
        }
        break;

    case Q2T_SVC_LAYOUT:
        game_import.WriteByte(svc_layout);
        for (int i = 1; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        break;

    case Q2T_SVC_INVENTORY: {
        game_import.WriteByte(svc_inventory);
        int written = 0;
        for (int i = 1; i < num_staged_ops && written < MAX_ITEMS; i++) {
            if (staged_ops[i].type == Q2T_OP_SHORT) {
                game_import.WriteShort(staged_ops[i].i);
                written++;
            }
        }
        while (written < MAX_ITEMS) {
            game_import.WriteShort(0);
            written++;
        }
        break;
    }

    case Q2T_SVC_PRINT:
        game_import.WriteByte(svc_print);
        for (int i = 1; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        break;

    case Q2T_SVC_STUFFTEXT:
        game_import.WriteByte(svc_stufftext);
        for (int i = 1; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        break;

    case Q2T_SVC_CENTERPRINT:
        game_import.WriteByte(svc_centerprint);
        for (int i = 1; i < num_staged_ops; i++)
            emit_raw_op(&staged_ops[i]);
        break;

    default:
        Com_DWPrintf("q2test_proxy: dropping unrecognized Q2Test svc opcode %d\n", q2t_svc);
        clear_staged_ops();
        return false;
    }

    clear_staged_ops();
    return true;
}

static void wrap_WriteChar(int c)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_CHAR);
    if (op) op->i = c;
}

static void wrap_WriteByte(int c)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_BYTE);
    if (op) op->i = c;
}

static void wrap_WriteShort(int c)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_SHORT);
    if (op) op->i = c;
}

static void wrap_WriteLong(int c)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_LONG);
    if (op) op->i = c;
}

static void wrap_WriteFloat(float f)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_FLOAT);
    if (op) op->f = f;
}

static void wrap_WriteString(const char *s)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_STRING);
    if (op) op->s = Z_CopyString(s ? s : "");
}

static void wrap_WritePosition(const vec3_t pos)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_POS);
    if (op) {
        if (pos)
            VectorCopy(pos, op->v);
        else
            VectorClear(op->v);
    }
}

static void wrap_WriteDir(const vec3_t dir)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_DIR);
    if (op) {
        if (dir)
            VectorCopy(dir, op->v);
        else
            VectorClear(op->v);
    }
}

static void wrap_WriteAngle(float f)
{
    q2test_write_op_t *op = push_staged_op(Q2T_OP_ANGLE);
    if (op) op->f = f;
}

static void wrap_multicast(const vec3_t origin, multicast_t to)
{
    if (!flush_staged_ops())
        return;
    int raw = (int)to;
    bool reliable = (raw >= 3);
    multicast_t target = (multicast_t)(raw % 3);
    if (target < MULTICAST_ALL || target > MULTICAST_PVS)
        target = MULTICAST_ALL;
    game_import.multicast(origin, target, reliable);
}

static void wrap_unicast(q2test_edict_t *ent, qboolean reliable)
{
    if (!flush_staged_ops())
        return;
    game_import.unicast(translate_edict_from_game(ent), reliable != 0, 0);
}

/* -------------------------------------------------------------------------
 * Print / sound / world / cvar import wrappers
 * ------------------------------------------------------------------------- */

static void wrap_bprintf(int printlevel, const char *fmt, ...)
{
    va_list argptr;
    char msg[MAX_STRING_CHARS];
    va_start(argptr, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    game_import.Broadcast_Print(printlevel, msg);
}

static void wrap_dprintf(const char *fmt, ...)
{
    va_list argptr;
    char msg[MAX_STRING_CHARS];
    va_start(argptr, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    game_import.Com_Print(msg);
}

static void wrap_cprintf(q2test_edict_t *ent, int printlevel, const char *fmt, ...)
{
    va_list argptr;
    char msg[MAX_STRING_CHARS];
    va_start(argptr, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    game_import.Client_Print(translate_edict_from_game(ent), printlevel, msg);
}

static void wrap_centerprintf(q2test_edict_t *ent, const char *fmt, ...)
{
    va_list argptr;
    char msg[MAX_STRING_CHARS];
    va_start(argptr, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    game_import.Center_Print(translate_edict_from_game(ent), msg);
}

static void wrap_error(const char *fmt, ...)
{
    va_list argptr;
    char msg[MAX_STRING_CHARS];
    va_start(argptr, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, argptr);
    va_end(argptr);
    clear_staged_ops();
    q2test_in_read_level = false;
    q2test_cleanup_temp_save();
    game_import.Com_Error(msg);
}

static void wrap_sound(q2test_edict_t *gent, int channel, int soundindex,
                       float volume, float attenuation, float timeofs)
{
    game_import.sound(translate_edict_from_game(gent), channel, soundindex,
                      volume, attenuation, timeofs);
}

static void wrap_positioned_sound(const vec3_t origin, q2test_edict_t *gent,
                                  int channel, int soundindex,
                                  float volume, float attenuation, float timeofs)
{
    game_import.positioned_sound(origin, translate_edict_from_game(gent),
                                 channel, soundindex, volume, attenuation, timeofs);
}

static void wrap_configstring(int num, const char *str)
{
    game_import.configstring(num, str);
}

static void wrap_setmodel(q2test_edict_t *gent, const char *name)
{
    if (!gent)
        return;
    int idx = NUM_FOR_Q2T_EDICT(gent);
    if (idx < 0 || idx >= Q2TEST_MAX_EDICTS)
        return;
    sync_single_edict_game_to_server(idx);
    game_import.setmodel(&server_edicts[idx], name);
    sync_single_edict_server_to_game(idx);
}

static q_gameabi game3_trace_t wrap_trace(const vec3_t start, const vec3_t mins,
                                          const vec3_t maxs, const vec3_t end,
                                          q2test_edict_t *passent, int contentmask)
{
    trace_t str = game_import.trace(start, mins, maxs, end,
                                    translate_edict_from_game(passent),
                                    contentmask);
    game3_trace_t tr;
    tr.allsolid   = str.allsolid;
    tr.startsolid = str.startsolid;
    tr.fraction   = str.fraction;
    VectorCopy(str.endpos, tr.endpos);
    tr.plane      = str.plane;
    tr.surface    = str.surface ? &str.surface->surface_v3 : &q2test_null_surface;
    tr.contents   = str.contents;

    /* Q2Test ClientThink dereferences tr.ent unconditionally; fall back to world (edict 0). */
    q2test_edict_t *hit = translate_edict_to_game(str.ent);
    if (!hit && q2test_export && q2test_export->edicts)
        hit = Q2T_EDICT_NUM(0);
    tr.ent = (struct game3_edict_s *)hit;
    return tr;
}

static int wrap_pointcontents(const vec3_t point)
{
    return game_import.pointcontents(point);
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

static void wrap_linkentity(q2test_edict_t *gent)
{
    if (!gent)
        return;
    game_export.num_edicts = q2test_clamped_num_edicts();
    int idx = NUM_FOR_Q2T_EDICT(gent);
    if (idx < 0 || idx >= Q2TEST_MAX_EDICTS)
        return;
    sync_single_edict_game_to_server(idx);
    game_import.linkentity(&server_edicts[idx]);
    sync_single_edict_server_to_game(idx);
}

static void wrap_unlinkentity(q2test_edict_t *gent)
{
    if (!gent)
        return;
    int idx = NUM_FOR_Q2T_EDICT(gent);
    if (idx < 0 || idx >= Q2TEST_MAX_EDICTS)
        return;
    sync_single_edict_game_to_server(idx);
    game_import.unlinkentity(&server_edicts[idx]);
    sync_single_edict_server_to_game(idx);
}

static int wrap_BoxEdicts(const vec3_t mins, const vec3_t maxs,
                          q2test_edict_t **glist, int maxcount, int areatype)
{
    if (!glist || maxcount <= 0)
        return 0;
    size_t cap = (size_t)min(maxcount, Q2TEST_MAX_EDICTS);
    edict_t *stack_list[256];
    edict_t **list = (cap <= q_countof(stack_list)) ? stack_list : Z_Malloc(cap * sizeof(edict_t *));
    size_t num = game_import.BoxEdicts(mins, maxs, list, cap, areatype, NULL, NULL);
    int out = (int)min(num, cap);
    for (int i = 0; i < out; i++)
        glist[i] = translate_edict_to_game(list[i]);
    if (list != stack_list)
        Z_Free(list);
    return out;
}

static void *wrap_TagMalloc(int size, int tag)
{
    return game_import.TagMalloc((size_t)(size > 0 ? size : 1), tag);
}

static void wrap_FreeTags(int tag)
{
    game_import.FreeTags(tag);
}

static char *wrap_argv(int n)
{
    return (char *)game_import.argv(n);
}

static char *wrap_args(void)
{
    return (char *)game_import.args();
}

/* -------------------------------------------------------------------------
 * Bidirectional Edict / EntityState / PlayerState / Usercmd conversion
 * ------------------------------------------------------------------------- */

static void q2test_client_to_server(struct gclient_s *sclient, const q2test_gclient_t *gclient, int client_num)
{
    const q2test_player_state_t *gps = &gclient->ps;
    player_state_t *sps = &sclient->ps;

    memset(&sps->pmove, 0, sizeof(sps->pmove));
    sps->pmove.pm_type = (gps->stats[STAT_HEALTH] <= 0) ? PM_DEAD : PM_NORMAL;
    /* Q2Test runs all player movement server-side without gi.Pmove(). */
    sps->pmove.pm_flags = PMF_NO_PREDICTION;
    /* Q2Test ps.origin is already the eye position; leave viewoffset at zero. */
    VectorCopy(gps->origin, sps->pmove.origin);
    VectorCopy(gps->delta_angles, sps->pmove.delta_angles);

    VectorCopy(gps->viewangles, sps->viewangles);
    VectorClear(sps->viewoffset);
    VectorClear(sps->kick_angles);

    VectorCopy(gps->gunangles, sps->gunangles);
    VectorCopy(gps->gunoffset, sps->gunoffset);
    sps->gunindex = gps->gunindex;
    sps->gunframe = gps->gunframe;
    sps->gunskin  = 0;
    sps->gunrate  = 0;

    Vector4Copy(gps->blend, sps->screen_blend);
    Vector4Clear(sps->damage_blend);

    sps->fov     = (gps->fov > 1.0f && gps->fov < 179.0f) ? gps->fov : 90.0f;
    sps->rdflags = (refdef_flags_t)gps->rdflags;

    memset(sps->stats, 0, sizeof(sps->stats));
    memcpy(sps->stats, gps->stats, sizeof(gps->stats));

    sclient->ping      = gclient->ping;
    sclient->clientNum = client_num;
}

static void sync_single_edict_server_to_game(int index)
{
    edict_t *sent = &server_edicts[index];
    server_entity_t *svent = &sv.entities[index];
    q2test_edict_t *gent = Q2T_EDICT_NUM(index);

    if (!q2test_in_read_level && gent->client && sent->client)
        gent->client->ping = sent->client->ping;

    bool sent_inuse = sent->inuse || HAS_EFFECTS(sent);
    if (!sent_inuse && !gent->inuse)
        return;

    gent->inuse = sent->inuse ? 1 : 0;
    if (!gent->inuse)
        return;

    gent->s.number     = sent->s.number;
    VectorCopy(sent->s.old_origin, gent->s.old_origin);
    gent->s.modelindex = sent->s.modelindex;

    gent->linkcount    = sent->linkcount;
    gent->num_clusters = svent->num_clusters;
    memcpy(gent->clusternums, svent->clusternums, sizeof(gent->clusternums));
    gent->headnode     = svent->headnode;
    gent->areanum      = sent->areanum;
    gent->areanum2     = sent->areanum2;

    VectorCopy(sent->mins, gent->mins);
    VectorCopy(sent->maxs, gent->maxs);
    VectorCopy(sent->absmin, gent->absmin);
    VectorCopy(sent->absmax, gent->absmax);
    VectorCopy(sent->size, gent->size);
    gent->solid    = sent->solid;
    gent->clipmask = sent->clipmask;
}

static void sync_single_edict_game_to_server(int index)
{
    edict_t *sent = &server_edicts[index];
    server_entity_t *svent = &sv.entities[index];
    q2test_edict_t *gent = Q2T_EDICT_NUM(index);

    if (!q2test_in_read_level) {
        bool is_player_slot = (index >= 1 && sv_maxclients && index <= sv_maxclients->integer);
        if (gent->client) {
            if (!sent->client)
                sent->client = Z_TagMallocz(sizeof(*sent->client), TAG_SERVER);
            q2test_client_to_server(sent->client, gent->client, index > 0 ? index - 1 : 0);
        } else if (is_player_slot) {
            if (!sent->client) {
                sent->client = Z_TagMallocz(sizeof(*sent->client), TAG_SERVER);
                sent->client->clientNum = index - 1;
            }
        } else if (sent->client) {
            Z_Free(sent->client);
            sent->client = NULL;
        }
    }

    bool sent_inuse = sent->inuse || HAS_EFFECTS(sent);
    if (!sent_inuse && !gent->inuse)
        return;

    sent->inuse = gent->inuse != 0;
    if (!sent->inuse) {
        sent->s.modelindex = 0;
        sent->s.modelindex2 = 0;
        sent->s.modelindex3 = 0;
        sent->s.modelindex4 = 0;
        sent->s.effects = 0;
        sent->s.sound = 0;
        sent->s.event = EV_NONE;
        sent->s.solid = 0;
        return;
    }

    sent->s.number      = index;
    VectorCopy(gent->s.origin, sent->s.origin);
    VectorCopy(gent->s.angles, sent->s.angles);
    VectorCopy(gent->s.old_origin, sent->s.old_origin);
    sent->s.modelindex  = gent->s.modelindex;
    sent->s.modelindex2 = gent->s.modelindex2;
    sent->s.modelindex3 = gent->s.modelindex3;
    sent->s.modelindex4 = gent->s.modelindex4;
    sent->s.frame       = gent->s.frame;
    sent->s.skinnum     = gent->s.skinnum;
    sent->s.effects     = (effects_t)Q2Test_TranslateEffects(gent->s.effects);
    sent->s.renderfx    = (renderfx_t)Q2Test_TranslateRenderfx(gent->s.renderfx);
    sent->s.sound       = gent->s.sound;
    sent->s.event       = EV_NONE;
    sent->s.alpha       = 0.0f;
    sent->s.scale       = 0.0f;

    sent->linkcount     = gent->linkcount;
    svent->num_clusters = gent->num_clusters;
    memcpy(svent->clusternums, gent->clusternums, sizeof(svent->clusternums));
    svent->headnode     = gent->headnode;
    sent->areanum       = gent->areanum;
    sent->areanum2      = gent->areanum2;

    sent->svflags  = Q2Test_TranslateSvflags(gent->svflags);
    VectorCopy(gent->mins, sent->mins);
    VectorCopy(gent->maxs, sent->maxs);
    VectorCopy(gent->absmin, sent->absmin);
    VectorCopy(gent->absmax, sent->absmax);
    VectorCopy(gent->size, sent->size);
    sent->solid    = gent->solid;
    if (gent->solid == SOLID_NOT)
        sent->s.solid = 0;
    sent->clipmask = gent->clipmask;
    sent->owner    = q2test_in_read_level ? NULL : translate_edict_from_game(gent->owner);
}

static void sync_edicts_server_to_game(void)
{
    if (!q2test_export || !server_edicts)
        return;
    int count = max(q2test_clamped_num_edicts(), (int)game_export.num_edicts);
    for (int i = 0; i < count; i++)
        sync_single_edict_server_to_game(i);
}

static void sync_edicts_game_to_server(void)
{
    if (!q2test_export || !server_edicts)
        return;
    int num = q2test_clamped_num_edicts();
    int old_num = (int)game_export.num_edicts;
    game_export.num_edicts = (uint32_t)num;
    for (int i = 0; i < num; i++)
        sync_single_edict_game_to_server(i);
    for (int i = num; i < old_num && i < Q2TEST_MAX_EDICTS; i++) {
        server_edicts[i].inuse = false;
        server_edicts[i].s.modelindex = 0;
        server_edicts[i].s.modelindex2 = 0;
        server_edicts[i].s.modelindex3 = 0;
        server_edicts[i].s.modelindex4 = 0;
        server_edicts[i].s.effects = 0;
        server_edicts[i].s.sound = 0;
        server_edicts[i].s.event = EV_NONE;
        server_edicts[i].s.solid = 0;
    }
}

static void convert_to_q2test_usercmd(q2test_usercmd_t *out, const usercmd_t *in)
{
    memset(out, 0, sizeof(*out));
    out->msec = in->msec;
    VectorCopy(in->angles, out->angles);
    out->forwardmove = in->forwardmove;
    out->sidemove    = in->sidemove;
    if (in->buttons & BUTTON_JUMP)
        out->upmove = 200;
    else if (in->buttons & BUTTON_CROUCH)
        out->upmove = -200;
    else
        out->upmove = 0;

    byte buttons = 0;
    if (in->buttons & BUTTON_ATTACK)
        buttons |= BUTTON_ATTACK;
    if (in->buttons & BUTTON_USE)
        buttons |= BUTTON_USE;
    if (in->buttons & BUTTON_ANY)
        buttons |= BUTTON_ANY;
    out->buttons = buttons;
    out->impulse = 0;
}

/* -------------------------------------------------------------------------
 * Savegame temp-file helpers (base85 fallback + direct retail file hooks)
 * ------------------------------------------------------------------------- */

static char *make_temp_directory(void)
{
    static uint32_t counter = 0;
    char *dir_name = Z_TagMalloc(MAX_OSPATH, TAG_SERVER);
    Q_snprintf(dir_name, MAX_OSPATH, "%s/save/.q2test_tmp_%u", fs_gamedir, ++counter);
    if (FS_CreatePath(va("%s/placeholder", dir_name)) != 0) {
        Z_Free(dir_name);
        return NULL;
    }
    return dir_name;
}

static char *read_file_as_base85(const char *path, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        Com_Error(ERR_DROP, "q2test_proxy: couldn't open %s for reading", path);

    struct base85_context_t ctx;
    ascii85_context_init(&ctx);

    uint8_t buf[1024];
    while (!feof(f)) {
        size_t num_read = fread(buf, 1, sizeof(buf), f);
        if (num_read == 0 && ferror(f)) {
            fclose(f);
            ascii85_context_destroy(&ctx);
            Com_Error(ERR_DROP, "q2test_proxy: error reading %s", path);
        }
        ascii85_encode(buf, num_read, &ctx);
    }
    fclose(f);

    ascii85_encode_last(&ctx);

    const char *encoded_data = (const char *)ascii85_get_output(&ctx, out_size);
    char *result = Z_CopyString(encoded_data);
    ascii85_context_destroy(&ctx);
    return result;
}

static void write_file_from_base85(const char *path, const char *encoded)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        Com_Error(ERR_DROP, "q2test_proxy: couldn't open %s for writing", path);

    struct base85_context_t ctx;
    ascii85_context_init(&ctx);

    ascii85_decode((const uint8_t *)encoded, strlen(encoded), &ctx);
    ascii85_decode_last(&ctx);

    size_t data_size = 0;
    const uint8_t *data = ascii85_get_output(&ctx, &data_size);
    if (data_size > 0 && fwrite(data, 1, data_size, f) != data_size) {
        fclose(f);
        ascii85_context_destroy(&ctx);
        Com_Error(ERR_DROP, "q2test_proxy: error writing %s", path);
    }
    fclose(f);
    ascii85_context_destroy(&ctx);
}

static void wrap_WriteGameFile(const char *filename, bool autosave)
{
    (void)autosave;
    sync_edicts_server_to_game();
    q2test_export->WriteGame(filename);
}

static void wrap_ReadGameFile(const char *filename)
{
    q2test_export->ReadGame(filename);
    q2test_loadgame_pending = true;
    sync_edicts_game_to_server();
}

static void wrap_WriteLevelFile(const char *filename)
{
    sync_edicts_server_to_game();
    q2test_export->WriteLevel(filename);
}

static void wrap_ReadLevelFile(const char *filename)
{
    q2test_in_read_level = true;
    q2test_export->ReadLevel(filename);
    q2test_in_read_level = false;
    q2test_loadgame_pending = true;
    sync_edicts_game_to_server();
}

static const game_classic_save_t q2test_classic_save = {
    .WriteGameFile  = wrap_WriteGameFile,
    .ReadGameFile   = wrap_ReadGameFile,
    .WriteLevelFile = wrap_WriteLevelFile,
    .ReadLevelFile  = wrap_ReadLevelFile,
};

static char *wrap_WriteGameJson(bool autosave, size_t *json_size)
{
    (void)autosave;
    char *dir = make_temp_directory();
    if (!dir)
        Com_Error(ERR_DROP, "q2test_proxy: couldn't create temp dir for game save");
    Q_strlcpy(q2test_temp_save_dir, dir, sizeof(q2test_temp_save_dir));
    Z_Free(dir);
    Q_snprintf(q2test_temp_save_file, sizeof(q2test_temp_save_file), "%s/game.ssv", q2test_temp_save_dir);
    wrap_WriteGameFile(q2test_temp_save_file, autosave);
    char *res = read_file_as_base85(q2test_temp_save_file, json_size);
    q2test_cleanup_temp_save();
    return res;
}

static void wrap_ReadGameJson(const char *json)
{
    char *dir = make_temp_directory();
    if (!dir)
        Com_Error(ERR_DROP, "q2test_proxy: couldn't create temp dir for game load");
    Q_strlcpy(q2test_temp_save_dir, dir, sizeof(q2test_temp_save_dir));
    Z_Free(dir);
    Q_snprintf(q2test_temp_save_file, sizeof(q2test_temp_save_file), "%s/game.ssv", q2test_temp_save_dir);
    write_file_from_base85(q2test_temp_save_file, json);
    wrap_ReadGameFile(q2test_temp_save_file);
    q2test_cleanup_temp_save();
}

static char *wrap_WriteLevelJson(bool transition, size_t *json_size)
{
    (void)transition;
    char *dir = make_temp_directory();
    if (!dir)
        Com_Error(ERR_DROP, "q2test_proxy: couldn't create temp dir for level save");
    Q_strlcpy(q2test_temp_save_dir, dir, sizeof(q2test_temp_save_dir));
    Z_Free(dir);
    Q_snprintf(q2test_temp_save_file, sizeof(q2test_temp_save_file), "%s/level.sav", q2test_temp_save_dir);
    wrap_WriteLevelFile(q2test_temp_save_file);
    char *res = read_file_as_base85(q2test_temp_save_file, json_size);
    q2test_cleanup_temp_save();
    return res;
}

static void wrap_ReadLevelJson(const char *json)
{
    char *dir = make_temp_directory();
    if (!dir)
        Com_Error(ERR_DROP, "q2test_proxy: couldn't create temp dir for level load");
    Q_strlcpy(q2test_temp_save_dir, dir, sizeof(q2test_temp_save_dir));
    Z_Free(dir);
    Q_snprintf(q2test_temp_save_file, sizeof(q2test_temp_save_file), "%s/level.sav", q2test_temp_save_dir);
    write_file_from_base85(q2test_temp_save_file, json);
    wrap_ReadLevelFile(q2test_temp_save_file);
    q2test_cleanup_temp_save();
}

/* -------------------------------------------------------------------------
 * Exported game_export_t lifecycle & gameplay wrappers
 * ------------------------------------------------------------------------- */

static void wrap_PreInit(void) {}

static void wrap_Init(void)
{
    q2test_loadgame_pending = false;
    q2test_in_read_level = false;
    q2test_export->Init();

    if (!q2test_export->edicts || q2test_export->edict_size < (int)sizeof(q2test_edict_t)) {
        Com_Error(ERR_DROP, "q2test_proxy: game library returned invalid edicts table (size %d)",
                  q2test_export->edict_size);
    }

    server_edicts = Z_TagMallocz(Q2TEST_MAX_EDICTS * sizeof(edict_t), TAG_SERVER);
    game_export.edicts     = server_edicts;
    game_export.edict_size = sizeof(edict_t);
    game_export.max_edicts = Q2TEST_MAX_EDICTS;
    game_export.num_edicts = (uint32_t)q2test_clamped_num_edicts();
    if (sv_maxclients) {
        int maxcl = Q_clip(sv_maxclients->integer, 1, Q2TEST_MAX_EDICTS - 1);
        for (int i = 1; i <= maxcl; i++) {
            server_edicts[i].client = Z_TagMallocz(sizeof(*server_edicts[i].client), TAG_SERVER);
            server_edicts[i].client->clientNum = i - 1;
        }
    }
    sync_edicts_game_to_server();
}

static void wrap_Shutdown(void)
{
    clear_staged_ops();
    q2test_loadgame_pending = false;
    q2test_in_read_level = false;
    q2test_cleanup_temp_save();

    if (q2test_export && q2test_export->Shutdown)
        q2test_export->Shutdown();

    if (server_edicts) {
        for (int i = 0; i < Q2TEST_MAX_EDICTS; i++) {
            if (server_edicts[i].client) {
                Z_Free(server_edicts[i].client);
                server_edicts[i].client = NULL;
            }
        }
        Z_Free(server_edicts);
        server_edicts = NULL;
    }

    game_export.edicts     = NULL;
    game_export.num_edicts = 0;
    game_export.max_edicts = 0;
    q2test_export          = NULL;
}

static void wrap_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    (void)mapname;
    /* Q2Test SpawnEntities takes ONLY (entstring, spawnpoint). */
    q2test_export->SpawnEntities(entstring, spawnpoint);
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

static bool edict_ignored(edict_t *ent, edict_t **ignore, size_t num_ignore)
{
    for (size_t i = 0; i < num_ignore; i++) {
        if (ent == ignore[i])
            return true;
    }
    return false;
}

static edict_t *wrap_ClientChooseSlot(const char *userinfo, const char *social_id,
                                      bool isBot, edict_t **ignore, size_t num_ignore,
                                      bool cinematic)
{
    (void)userinfo; (void)social_id; (void)isBot; (void)cinematic;
    if (!svs.client_pool)
        return NULL;
    int maxcl = min(sv_maxclients->integer, svs.maxclients);
    for (int i = 0; i < maxcl; i++) {
        client_t *cl = &svs.client_pool[i];
        if (!edict_ignored(cl->edict, ignore, num_ignore) && cl->state == cs_free)
            return cl->edict;
    }
    return NULL;
}

static bool wrap_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id; (void)isBot;
    int idx = (int)(ent - server_edicts);
    sync_single_edict_server_to_game(idx);
    qboolean ok = q2test_export->ClientConnect(translate_edict_to_game(ent), userinfo,
                                               q2test_loadgame_pending ? 1 : 0);
    sync_single_edict_game_to_server(idx);
    game_export.num_edicts = (uint32_t)q2test_clamped_num_edicts();
    return ok != 0;
}

static void wrap_ClientBegin(edict_t *ent)
{
    int idx = (int)(ent - server_edicts);
    sync_single_edict_server_to_game(idx);
    q2test_export->ClientBegin(translate_edict_to_game(ent), q2test_loadgame_pending ? 1 : 0);
    q2test_loadgame_pending = false;
    sync_single_edict_game_to_server(idx);
    game_export.num_edicts = (uint32_t)q2test_clamped_num_edicts();
}

static void wrap_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    int idx = (int)(ent - server_edicts);
    sync_single_edict_server_to_game(idx);
    q2test_export->ClientUserinfoChanged(translate_edict_to_game(ent), (char *)userinfo);
    sync_single_edict_game_to_server(idx);
    game_export.num_edicts = (uint32_t)q2test_clamped_num_edicts();
}

static void wrap_ClientDisconnect(edict_t *ent)
{
    int idx = (int)(ent - server_edicts);
    sync_single_edict_server_to_game(idx);
    q2test_export->ClientDisconnect(translate_edict_to_game(ent));
    sync_single_edict_game_to_server(idx);
    game_export.num_edicts = (uint32_t)q2test_clamped_num_edicts();
}

static void wrap_ClientCommand(edict_t *ent)
{
    sync_edicts_server_to_game();
    q2test_export->ClientCommand(translate_edict_to_game(ent));
    sync_edicts_game_to_server();
}

static void wrap_ClientThink(edict_t *ent, usercmd_t *cmd)
{
    sync_edicts_server_to_game();
    q2test_usercmd_t q2t_cmd;
    convert_to_q2test_usercmd(&q2t_cmd, cmd);
    q2test_export->ClientThink(translate_edict_to_game(ent), &q2t_cmd);
    sync_edicts_game_to_server();
}

static void wrap_RunFrame(bool main_loop)
{
    (void)main_loop;
    sync_edicts_server_to_game();
    q2test_export->RunFrame();
    sync_edicts_game_to_server();
}

static void wrap_PrepFrame(void)
{
    if (!server_edicts)
        return;
    int num = q2test_clamped_num_edicts();
    for (int i = 1; i < num; i++)
        server_edicts[i].s.event = EV_NONE;
}

static void wrap_ServerCommand(void)
{
    /* Q2Test predates ServerCommand. */
}

static void *wrap_GetExtension_export(const char *name)
{
    if (name && strcmp(name, game_classic_save_ext) == 0)
        return (void *)&q2test_classic_save;
    return NULL;
}

static void wrap_Bot_SetWeapon(edict_t *botEdict, const int weaponIndex, const bool instantSwitch) { (void)botEdict; (void)weaponIndex; (void)instantSwitch; }
static void wrap_Bot_TriggerEdict(edict_t *botEdict, edict_t *edict) { (void)botEdict; (void)edict; }
static void wrap_Bot_UseItem(edict_t *botEdict, const int32_t itemID) { (void)botEdict; (void)itemID; }
static int32_t wrap_Bot_GetItemID(const char *classname) { (void)classname; return 0; }
static void wrap_Edict_ForceLookAtPoint(edict_t *edict, const vec3_t point) { (void)edict; (void)point; }
static bool wrap_Bot_PickedUpItem(edict_t *botEdict, edict_t *itemEdict) { (void)botEdict; (void)itemEdict; return false; }
static bool wrap_Entity_IsVisibleToPlayer(edict_t *ent, edict_t *player) { (void)ent; (void)player; return true; }
static const shadow_light_data_t *wrap_GetShadowLightData(int32_t entity_number) { (void)entity_number; return NULL; }

game_export_t *GetQ2TestProxy(game_import_t *import, void *q2test_entry, int *out_apiversion)
{
    game_import = *import;
    clear_staged_ops();

    q2test_game_import_t imp;
    memset(&imp, 0, sizeof(imp));

    imp.bprintf            = wrap_bprintf;
    imp.dprintf            = wrap_dprintf;
    imp.cprintf            = wrap_cprintf;
    imp.centerprintf       = wrap_centerprintf;
    imp.sound              = wrap_sound;
    imp.positioned_sound   = wrap_positioned_sound;

    imp.configstring       = wrap_configstring;
    imp.error              = wrap_error;

    imp.modelindex         = import->modelindex;
    imp.soundindex         = import->soundindex;
    imp.imageindex         = import->imageindex;

    imp.setmodel           = wrap_setmodel;

    imp.trace              = wrap_trace;
    imp.pointcontents      = wrap_pointcontents;
    imp.inPVS              = wrap_inPVS;
    imp.inPHS              = wrap_inPHS;
    imp.SetAreaPortalState = wrap_SetAreaPortalState;
    imp.AreasConnected     = import->AreasConnected;

    imp.linkentity         = wrap_linkentity;
    imp.unlinkentity       = wrap_unlinkentity;
    imp.BoxEdicts          = wrap_BoxEdicts;

    imp.multicast          = wrap_multicast;
    imp.unicast            = wrap_unicast;
    imp.WriteChar          = wrap_WriteChar;
    imp.WriteByte          = wrap_WriteByte;
    imp.WriteShort         = wrap_WriteShort;
    imp.WriteLong          = wrap_WriteLong;
    imp.WriteFloat         = wrap_WriteFloat;
    imp.WriteString        = wrap_WriteString;
    imp.WritePosition      = wrap_WritePosition;
    imp.WriteDir           = wrap_WriteDir;
    imp.WriteAngle         = wrap_WriteAngle;

    imp.TagMalloc          = wrap_TagMalloc;
    imp.TagFree            = import->TagFree;
    imp.FreeTags           = wrap_FreeTags;

    imp.cvar               = import->cvar;
    imp.cvar_set           = import->cvar_set;

    imp.argc               = import->argc;
    imp.argv               = wrap_argv;
    imp.args               = wrap_args;

    imp.AddCommandString   = import->AddCommandString;
    imp.DebugGraph         = import->DebugGraph;

    q2test_game_export_t *(*entry)(q2test_game_import_t *) =
        (q2test_game_export_t *(*)(q2test_game_import_t *))q2test_entry;

    q2test_export = entry(&imp);
    if (!q2test_export)
        Com_Error(ERR_DROP, "q2test_proxy: game library returned NULL exports");

    if (out_apiversion)
        *out_apiversion = q2test_export->apiversion;

    if (q2test_export->apiversion != Q2TEST_GAME_API_VERSION) {
        q2test_export = NULL;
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
    game_export.GetExtension          = wrap_GetExtension_export;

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
