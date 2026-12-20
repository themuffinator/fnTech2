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
 * Isolated server game ABI boundary proxy for Heretic II (API v3, 75-slot
 * game_import_t, 25-field game_export_t, 1680-byte Win32 x86 edict_t,
 * 428-byte entity_state_t with 16-node fmnodeinfo, 36-byte usercmd_t,
 * 1860-slot configstrings, and Client Effects wire bridge).
 */

#include "../server.h"
#include "shared/game3_shared.h"
#include "heretic2_proxy.h"
#include "common/h2_quake2_shim.h"
#include "format/heretic2.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#define H2_MAX_WRITE_OPS        1024

typedef enum {
    H2_OP_CHAR,
    H2_OP_BYTE,
    H2_OP_SHORT,
    H2_OP_LONG,
    H2_OP_FLOAT,
    H2_OP_STRING,
    H2_OP_POS,
    H2_OP_DIR,
    H2_OP_ANGLE
} h2_write_op_type_t;

typedef struct {
    h2_write_op_type_t  type;
    int                 i;
    float               f;
    vec3_t              v;
    char                *s;
} h2_write_op_t;

typedef struct {
    bool        active;
    int         ent_num;
    int         fx_type;
    int         fx_flags;
    vec3_t      origin;
    uint8_t     param_b;
    int16_t     param_s;
    vec3_t      param_v;
} h2_persistant_fx_t;

static game_import_t        engine_import;
static h2_game_import_t     h2_import;
static h2_game_export_t     *h2_export;
static game_export_t        proxy_export;

static edict_t              *server_edicts;
static gclient_t            h2_clients[H2_MAX_CLIENTS];

static char                 h2_raw_configstrings[H2_MAX_CONFIGSTRINGS][64];
static h2_csurface_t        h2_null_surface = { "", 0, 0 };
static h2_csurface_t        h2_trace_surfaces[64];
static unsigned             h2_trace_surface_cursor;

static h2_write_op_t        h2_staged_ops[H2_MAX_WRITE_OPS];
static int                  h2_num_staged_ops;
static bool                 h2_staged_overflow;

static h2_persistant_fx_t   h2_persistant_fx[H2_MAX_PERSISTANT_EFFECTS];
static byte                 h2_persistant_fx_wire_buf[1024 * 256];

static char                 *h2_gamemsg_buf;
static size_t               h2_gamemsg_len;
static char                 *h2_levelmsg_buf;
static size_t               h2_levelmsg_len;

static char                 h2_userdir_buf[MAX_OSPATH];
static uint16_t             h2_extra_client_buttons[H2_MAX_CLIENTS];

#if defined(_WIN32)
static HMODULE              h2_player_dll;
#endif

static int h2_clamped_num_edicts(void)
{
    if (!h2_export)
        return 0;
    int n = h2_export->num_edicts;
    if (n < 0)
        return 0;
    if (n > H2_MAX_EDICTS)
        return H2_MAX_EDICTS;
    return n;
}

static h2_edict_t *h2_edict_num(int idx)
{
    if (!h2_export || !h2_export->edicts || idx < 0 || idx >= H2_MAX_EDICTS)
        return NULL;
    return (h2_edict_t *)((byte *)h2_export->edicts + (size_t)h2_export->edict_size * (size_t)idx);
}

static int h2_num_for_edict(const h2_edict_t *gent)
{
    if (!gent || !h2_export || !h2_export->edicts || h2_export->edict_size <= 0)
        return -1;
    ptrdiff_t diff = (const byte *)gent - (const byte *)h2_export->edicts;
    if (diff < 0)
        return -1;
    int idx = (int)(diff / h2_export->edict_size);
    if (idx < 0 || idx >= H2_MAX_EDICTS)
        return -1;
    return idx;
}

static edict_t *h2_to_server_edict(const h2_edict_t *gent)
{
    int idx = h2_num_for_edict(gent);
    if (idx < 0 || !server_edicts)
        return NULL;
    return &server_edicts[idx];
}

static h2_edict_t *server_to_h2_edict(const edict_t *sent)
{
    if (!sent || !server_edicts)
        return NULL;
    int idx = (int)(sent - server_edicts);
    if (idx < 0 || idx >= H2_MAX_EDICTS)
        return NULL;
    return h2_edict_num(idx);
}

/* -------------------------------------------------------------------------
 * Raw 1860-slot Heretic II configstring table & remapping
 * ------------------------------------------------------------------------- */

int Heretic2_RemapConfigstringToEngine(int h2_index, const cs_remap_t *csr)
{
    if (!csr || h2_index < 0 || h2_index >= H2_MAX_CONFIGSTRINGS)
        return -1;

    switch (h2_index) {
    case H2_CS_NAME:        return CS_NAME;
    case H2_CS_CDTRACK:     return CS_CDTRACK;
    case H2_CS_SKY:         return CS_SKY;
    case H2_CS_SKYAXIS:     return CS_SKYAXIS;
    case H2_CS_SKYROTATE:   return CS_SKYROTATE;
    case H2_CS_LEVEL_NUMBER:return csr->airaccel; /* carries level number in Heretic II */
    case H2_CS_MAXCLIENTS:  return csr->maxclients;
    case H2_CS_MAPCHECKSUM: return csr->mapchecksum;
    default:
        break;
    }

    if (h2_index >= H2_CS_STATUSBAR && h2_index < H2_CS_STATUSBAR + H2_CS_STATUSBAR_COUNT)
        return CS_STATUSBAR + (h2_index - H2_CS_STATUSBAR);

    if (h2_index >= H2_CS_MODELS && h2_index < H2_CS_MODELS + H2_MAX_MODELS)
        return csr->models + (h2_index - H2_CS_MODELS);

    if (h2_index >= H2_CS_SOUNDS && h2_index < H2_CS_SOUNDS + H2_MAX_SOUNDS)
        return csr->sounds + (h2_index - H2_CS_SOUNDS);

    if (h2_index >= H2_CS_IMAGES && h2_index < H2_CS_IMAGES + H2_MAX_IMAGES)
        return csr->images + (h2_index - H2_CS_IMAGES);

    if (h2_index >= H2_CS_LIGHTS && h2_index < H2_CS_LIGHTS + H2_MAX_LIGHTSTYLES)
        return csr->lights + (h2_index - H2_CS_LIGHTS);

    if (h2_index >= H2_CS_ITEMS && h2_index < H2_CS_ITEMS + H2_MAX_ITEMS)
        return csr->items + (h2_index - H2_CS_ITEMS);

    if (h2_index >= H2_CS_PLAYERSKINS && h2_index < H2_CS_PLAYERSKINS + H2_MAX_CLIENTS)
        return csr->playerskins + (h2_index - H2_CS_PLAYERSKINS);

    if (h2_index >= H2_CS_WELCOME && h2_index < H2_MAX_CONFIGSTRINGS)
        return csr->general + (h2_index - H2_CS_WELCOME);

    return -1;
}

const char *Heretic2_GetRawConfigstring(int h2_index)
{
    if (h2_index < 0 || h2_index >= H2_MAX_CONFIGSTRINGS)
        return "";
    return h2_raw_configstrings[h2_index];
}

void Heretic2_SetRawConfigstring(int h2_index, const char *val)
{
    if (h2_index < 0 || h2_index >= H2_MAX_CONFIGSTRINGS)
        return;
    const char *src = val ? val : "";
    if (h2_index == H2_CS_STATUSBAR) {
        size_t max_bytes = sizeof(h2_raw_configstrings[0]) * H2_CS_STATUSBAR_COUNT;
        memset(h2_raw_configstrings[H2_CS_STATUSBAR], 0, max_bytes);
        Q_strlcpy(h2_raw_configstrings[H2_CS_STATUSBAR], src, max_bytes);
        return;
    }
    Q_strlcpy(h2_raw_configstrings[h2_index], src, sizeof(h2_raw_configstrings[0]));
}

void Heretic2_ClearRawConfigstrings(void)
{
    memset(h2_raw_configstrings, 0, sizeof(h2_raw_configstrings));
}

/* -------------------------------------------------------------------------
 * Localization helpers (gamemsg.txt & levelmsg.txt)
 * ------------------------------------------------------------------------- */

static uint64_t h2_msg_tables_fs_gen;
static bool     h2_msg_tables_loaded;

static void h2_free_msg_tables(void)
{
    if (h2_gamemsg_buf) {
        FS_FreeFile(h2_gamemsg_buf);
        h2_gamemsg_buf = NULL;
        h2_gamemsg_len = 0;
    }
    if (h2_levelmsg_buf) {
        FS_FreeFile(h2_levelmsg_buf);
        h2_levelmsg_buf = NULL;
        h2_levelmsg_len = 0;
    }
    h2_msg_tables_loaded = false;
    h2_msg_tables_fs_gen = 0;
}

static void h2_load_msg_tables(void)
{
    uint64_t fs_gen = FS_GetGeneration();
    if (h2_msg_tables_loaded && h2_msg_tables_fs_gen == fs_gen)
        return;

    h2_free_msg_tables();
    void *buf = NULL;
    int len = FS_LoadFile("gamemsg.txt", &buf);
    if (len > 0 && buf) {
        h2_gamemsg_buf = (char *)buf;
        h2_gamemsg_len = (size_t)len;
    }
    buf = NULL;
    len = FS_LoadFile("levelmsg.txt", &buf);
    if (len > 0 && buf) {
        h2_levelmsg_buf = (char *)buf;
        h2_levelmsg_len = (size_t)len;
    }
    h2_msg_tables_fs_gen = fs_gen;
    h2_msg_tables_loaded = true;
}

static void h2_get_player_name(int client_ent_num, char *out, size_t out_sz)
{
    Q_strlcpy(out, "Corvus", out_sz);
    int slot = client_ent_num - 1;
    if (slot < 0 || slot >= H2_MAX_CLIENTS)
        return;
    const char *ps = h2_raw_configstrings[H2_CS_PLAYERSKINS + slot];
    if (!ps[0])
        return;
    const char *bs = strchr(ps, '\\');
    if (bs && bs > ps)
        Q_strnlcpy(out, ps, (size_t)(bs - ps), out_sz);
    else
        Q_strlcpy(out, ps, out_sz);
}

/* -------------------------------------------------------------------------
 * Entity & player state marshaling
 * ------------------------------------------------------------------------- */

static void sync_single_edict_game_to_server(int idx)
{
    if (!server_edicts || idx < 0 || idx >= H2_MAX_EDICTS)
        return;

    h2_edict_t *g = h2_edict_num(idx);
    edict_t *s = &server_edicts[idx];
    if (!g)
        return;

    s->s.number = idx;
    VectorCopy(g->s.origin, s->s.origin);
    VectorCopy(g->s.angles, s->s.angles);
    VectorCopy(g->s.old_origin, s->s.old_origin);

    s->s.modelindex = g->s.modelindex;
    s->s.modelindex2 = 0;

    /* Pack Heretic II 16-node fmnodeinfo NO_DRAW bitmask into modelindex3/4. */
    uint16_t hidden_mask = 0;
    for (int n = 0; n < H2_MAX_FM_MESH_NODES; n++) {
        if (g->s.fmnodeinfo[n].flags & H2_FMNI_NO_DRAW)
            hidden_mask |= (uint16_t)(1u << n);
    }
    s->s.modelindex3 = (int)(hidden_mask & 0xFFu);
    s->s.modelindex4 = (int)((hidden_mask >> 8) & 0xFFu);

    s->s.frame = g->s.frame;
    s->s.skinnum = g->s.skinnum;
    /* Heretic II's s.effects bitmask does not match Q2's EF_* semantics (it
     * drives every visual effect via CreateEffect/PersistantEffect). Keep Q2
     * s.effects clear so actors/props never sprout spurious Q2 trails or shells. */
    s->s.effects = (effects_t)0;
    s->s.renderfx = g->s.renderfx;
    s->s.solid = g->s.solid;
    s->s.sound = g->s.sound;
    s->s.event = g->s.event;
    s->s.scale = (g->s.scale > 0.0f && g->s.scale != 1.0f) ? g->s.scale : 0.0f;
    s->s.alpha = 0.0f;

    s->inuse = (g->inuse != 0);
    s->linkcount = g->linkcount;
    s->svflags = (svflags_t)(g->svflags & (SVF_NOCLIENT | SVF_DEADMONSTER | SVF_MONSTER));
    s->solid = (solid_t)g->solid;
    s->clipmask = g->clipmask;
    VectorCopy(g->mins, s->mins);
    VectorCopy(g->maxs, s->maxs);
    VectorCopy(g->absmin, s->absmin);
    VectorCopy(g->absmax, s->absmax);
    VectorCopy(g->size, s->size);
    s->owner = g->owner ? h2_to_server_edict(g->owner) : NULL;

    if (idx >= 1 && idx <= H2_MAX_CLIENTS && g->client) {
        gclient_t *cl = &h2_clients[idx - 1];
        const h2_player_state_t *gps = &g->client->ps;
        player_state_t *dps = &cl->ps;

        memset(dps, 0, sizeof(*dps));
        dps->pmove.pm_type = pmtype_from_game3((game3_pmtype_t)gps->pmove.pm_type);
        for (int k = 0; k < 3; k++) {
            dps->pmove.origin[k] = gps->pmove.origin[k] * 0.125f;
            dps->pmove.velocity[k] = gps->pmove.velocity[k] * 0.125f;
            dps->pmove.delta_angles[k] = SHORT2ANGLE(gps->pmove.delta_angles[k]);
        }
        dps->pmove.pm_flags = pmflags_from_game3(gps->pmove.pm_flags, false);
        dps->pmove.pm_time = (uint16_t)gps->pmove.pm_time * 8u;
        dps->pmove.gravity = gps->pmove.gravity ? gps->pmove.gravity : H2_DEFAULT_GRAVITY;

        VectorCopy(gps->viewangles, dps->viewangles);
        VectorCopy(gps->viewoffset, dps->viewoffset);
        VectorCopy(gps->offsetangles, dps->kick_angles);
        dps->fov = (gps->fov > 1.0f && gps->fov < 179.0f) ? gps->fov : 90.0f;
        dps->rdflags = (refdef_flags_t)(gps->rdflags & (RDF_UNDERWATER | RDF_NOWORLDMODEL));
        memcpy(dps->screen_blend, gps->blend, sizeof(dps->screen_blend));
        memcpy(dps->stats, gps->stats, sizeof(gps->stats));

        cl->ping = g->client->ping;
        cl->clientNum = idx - 1;
        s->client = cl;
    } else {
        s->client = NULL;
    }
}

static void sync_single_edict_server_to_game(int idx)
{
    if (!server_edicts || idx < 0 || idx >= H2_MAX_EDICTS)
        return;

    h2_edict_t *g = h2_edict_num(idx);
    const edict_t *s = &server_edicts[idx];
    if (!g)
        return;

    g->linkcount = s->linkcount;
    g->areanum = s->areanum;
    g->areanum2 = s->areanum2;
    VectorCopy(s->absmin, g->absmin);
    VectorCopy(s->absmax, g->absmax);
    VectorCopy(s->size, g->size);
    if (s->solid == SOLID_BSP)
        g->s.solid = PACKED_BSP;
    else if (s->solid == SOLID_BBOX && !(s->svflags & SVF_DEADMONSTER) && !VectorCompare(s->mins, s->maxs))
        g->s.solid = (int32_t)q2proto_pack_solid_16(s->mins, s->maxs);
    else
        g->s.solid = 0;

    if (idx >= 1 && idx <= H2_MAX_CLIENTS && g->client && s->client) {
        g->client->ping = s->client->ping;
    }
}

static void sync_all_game_to_server(void)
{
    int count = h2_clamped_num_edicts();
    proxy_export.num_edicts = count;
    for (int i = 0; i < count; i++)
        sync_single_edict_game_to_server(i);
}

static void sync_clients_server_to_game(void)
{
    int maxcl = min(svs.maxclients, H2_MAX_CLIENTS);
    for (int i = 1; i <= maxcl; i++)
        sync_single_edict_server_to_game(i);
}

/* -------------------------------------------------------------------------
 * Client Effects wire bridge (CreateEffect / RemoveEffects / PersistantEffect)
 * ------------------------------------------------------------------------- */

static void h2_decode_fx_varargs(const char *format, va_list ap,
                                 uint8_t *out_b, int16_t *out_s, vec3_t out_v)
{
    *out_b = 0;
    *out_s = 0;
    VectorClear(out_v);
    if (!format)
        return;

    bool got_b = false;
    bool got_s = false;
    bool got_v = false;

    for (const char *p = format; *p; p++) {
        switch (*p) {
        case 'b':
        case 'c': {
            int val = va_arg(ap, int);
            if (!got_b) {
                *out_b = (uint8_t)(val & 0xFF);
                got_b = true;
            }
            break;
        }
        case 's': {
            int val = va_arg(ap, int);
            if (!got_s) {
                *out_s = (int16_t)val;
                got_s = true;
            }
            break;
        }
        case 'i': {
            int val = va_arg(ap, int);
            if (!got_s) {
                *out_s = (int16_t)val;
                got_s = true;
            }
            break;
        }
        case 'f': {
            double val = va_arg(ap, double);
            if (!got_s) {
                *out_s = (int16_t)val;
                got_s = true;
            }
            break;
        }
        case 'v':
        case 'd':
        case 'p':
        case 'u':
        case 't': {
            const float *vec = va_arg(ap, const float *);
            if (vec && !got_v) {
                VectorCopy(vec, out_v);
                got_v = true;
            }
            break;
        }
        case 'x': {
            (void)va_arg(ap, int);
            break;
        }
        default:
            break;
        }
    }
}

static void h2_emit_fx_packet(uint8_t op, int ent_num, int fx_type, int fx_flags,
                              const vec3_t origin, uint8_t pb, int16_t ps,
                              const vec3_t pv, edict_t *unicast_target)
{
    if (sv.state != ss_game)
        return;

    vec3_t pos = { 0.0f, 0.0f, 0.0f };
    if (origin)
        VectorCopy(origin, pos);
    else if (ent_num > 0 && ent_num < H2_MAX_EDICTS) {
        h2_edict_t *ge = h2_edict_num(ent_num);
        if (ge)
            VectorCopy(ge->s.origin, pos);
    }

    vec3_t aux = { 0.0f, 0.0f, 0.0f };
    if (pv && (pv[0] != 0.0f || pv[1] != 0.0f || pv[2] != 0.0f)) {
        VectorCopy(pv, aux);
    } else if (pb || ps) {
        aux[0] = (float)pb;
        aux[1] = (float)ps;
        aux[2] = 0.0f;
    }

    int16_t packed_e1 = (int16_t)(((op & 0x0Fu) << 12) | ((unsigned)ent_num & 0x0FFFu));
    int16_t packed_e2 = (int16_t)((((unsigned)fx_type & 0xFFu) << 8) | ((unsigned)fx_flags & 0xFFu));

    engine_import.WriteByte(svc_temp_entity);
    engine_import.WriteByte(TE_LIGHTNING);
    engine_import.WriteShort(packed_e1);
    engine_import.WriteShort(packed_e2);
    engine_import.WritePosition(pos);
    engine_import.WritePosition(aux);

    if (unicast_target) {
        engine_import.unicast(unicast_target, true, 0);
    } else if (op == H2_FX_OP_CREATE_PERSISTANT || op == H2_FX_OP_REMOVE_PERSISTANT ||
               op == H2_FX_OP_CLEAR_ALL) {
        engine_import.multicast(pos, MULTICAST_ALL, true);
    } else {
        engine_import.multicast(pos, MULTICAST_PVS, false);
    }
}

void Heretic2_SendPersistantEffectsToClient(edict_t *ent)
{
    if (!ent)
        return;
    for (int i = 0; i < H2_MAX_PERSISTANT_EFFECTS; i++) {
        const h2_persistant_fx_t *fx = &h2_persistant_fx[i];
        if (!fx->active)
            continue;
        h2_emit_fx_packet(H2_FX_OP_CREATE_PERSISTANT, fx->ent_num, fx->fx_type,
                          fx->fx_flags, fx->origin, fx->param_b, fx->param_s,
                          fx->param_v, ent);
    }
}

/* -------------------------------------------------------------------------
 * Staged Write* buffer (translates H2_SVC_LAYOUT -> svc_layout, etc.)
 * ------------------------------------------------------------------------- */

static void h2_clear_staged_ops(void)
{
    for (int i = 0; i < h2_num_staged_ops; i++) {
        if (h2_staged_ops[i].s) {
            Z_Free(h2_staged_ops[i].s);
            h2_staged_ops[i].s = NULL;
        }
    }
    h2_num_staged_ops = 0;
    h2_staged_overflow = false;
}

static h2_write_op_t *h2_push_staged_op(h2_write_op_type_t type)
{
    if (h2_num_staged_ops >= H2_MAX_WRITE_OPS) {
        h2_staged_overflow = true;
        return NULL;
    }
    h2_write_op_t *op = &h2_staged_ops[h2_num_staged_ops++];
    memset(op, 0, sizeof(*op));
    op->type = type;
    return op;
}

static void h2_emit_raw_op(const h2_write_op_t *op)
{
    switch (op->type) {
    case H2_OP_CHAR:   engine_import.WriteChar(op->i); break;
    case H2_OP_BYTE:   engine_import.WriteByte(op->i); break;
    case H2_OP_SHORT:  engine_import.WriteShort(op->i); break;
    case H2_OP_LONG:   engine_import.WriteLong(op->i); break;
    case H2_OP_FLOAT:  engine_import.WriteFloat(op->f); break;
    case H2_OP_STRING: engine_import.WriteString(op->s ? op->s : ""); break;
    case H2_OP_POS:    engine_import.WritePosition(op->v); break;
    case H2_OP_DIR:    engine_import.WriteDir(op->v); break;
    case H2_OP_ANGLE:  engine_import.WriteAngle(op->f); break;
    }
}

static bool h2_flush_staged_ops(void)
{
    if (h2_staged_overflow || h2_num_staged_ops <= 0) {
        h2_clear_staged_ops();
        return false;
    }

    if (h2_staged_ops[0].type == H2_OP_BYTE) {
        int h2_svc = h2_staged_ops[0].i;
        switch (h2_svc) {
        case H2_SVC_LAYOUT:
            engine_import.WriteByte(svc_layout);
            for (int i = 1; i < h2_num_staged_ops; i++)
                h2_emit_raw_op(&h2_staged_ops[i]);
            h2_clear_staged_ops();
            return true;
        case H2_SVC_INVENTORY:
            engine_import.WriteByte(svc_inventory);
            for (int i = 1; i < h2_num_staged_ops; i++)
                h2_emit_raw_op(&h2_staged_ops[i]);
            h2_clear_staged_ops();
            return true;
        case H2_SVC_STUFFTEXT:
            engine_import.WriteByte(svc_stufftext);
            for (int i = 1; i < h2_num_staged_ops; i++)
                h2_emit_raw_op(&h2_staged_ops[i]);
            h2_clear_staged_ops();
            return true;
        case H2_SVC_PRINT:
            engine_import.WriteByte(svc_print);
            for (int i = 1; i < h2_num_staged_ops; i++)
                h2_emit_raw_op(&h2_staged_ops[i]);
            h2_clear_staged_ops();
            return true;
        case H2_SVC_CENTERPRINT:
            engine_import.WriteByte(svc_centerprint);
            for (int i = 1; i < h2_num_staged_ops; i++)
                h2_emit_raw_op(&h2_staged_ops[i]);
            h2_clear_staged_ops();
            return true;
        default:
            break;
        }
    }

    for (int i = 0; i < h2_num_staged_ops; i++)
        h2_emit_raw_op(&h2_staged_ops[i]);
    h2_clear_staged_ops();
    return true;
}

/* -------------------------------------------------------------------------
 * 75-slot h2_game_import_t implementations
 * ------------------------------------------------------------------------- */

static void h2_pf_bprintf(int printlevel, const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    va_end(ap);
    engine_import.Broadcast_Print(printlevel, msg);
}

static void h2_pf_bcaption(int printlevel, int16_t stringid)
{
    char text[512], wav[MAX_QPATH];
    if (h2_levelmsg_buf &&
        H2_LookupMessageLine(h2_levelmsg_buf, h2_levelmsg_len, (int)stringid,
                             text, sizeof(text), wav, sizeof(wav)) && text[0]) {
        engine_import.Broadcast_Print(printlevel, va("%s\n", text));
    }
}

static void h2_pf_obituary(int printlevel, int16_t stringid, int16_t c1, int16_t c2)
{
    char text[512], wav[MAX_QPATH];
    if (!h2_gamemsg_buf ||
        !H2_LookupMessageLine(h2_gamemsg_buf, h2_gamemsg_len, (int)stringid,
                              text, sizeof(text), wav, sizeof(wav)) || !text[0]) {
        return;
    }

    char name1[64], name2[64], formatted[512];
    h2_get_player_name(c1, name1, sizeof(name1));
    h2_get_player_name(c2, name2, sizeof(name2));

    /* Safe substitution for up to two %s placeholders (never pass untrusted fmt to printf). */
    size_t out = 0;
    int subst = 0;
    for (size_t i = 0; text[i] && out + 1 < sizeof(formatted); i++) {
        if (text[i] == '%' && text[i + 1] == 's') {
            const char *rep = (subst == 0) ? name1 : name2;
            subst++;
            for (size_t j = 0; rep[j] && out + 1 < sizeof(formatted); j++)
                formatted[out++] = rep[j];
            i++;
        } else {
            formatted[out++] = text[i];
        }
    }
    formatted[out] = '\0';
    engine_import.Broadcast_Print(printlevel, va("%s\n", formatted));
}

static void h2_pf_dprintf(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    va_end(ap);
    Com_DPrintf("%s", msg);
}

static void h2_pf_cprintf(h2_edict_t *ent, int printlevel, const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    va_end(ap);
    edict_t *sent = h2_to_server_edict(ent);
    if (sent)
        engine_import.Client_Print(sent, printlevel, msg);
    else
        Com_Printf("%s", msg);
}

static void h2_pf_clprintf(h2_edict_t *ent, h2_edict_t *from, int color, const char *fmt, ...)
{
    (void)from;
    (void)color;
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    va_end(ap);
    edict_t *sent = h2_to_server_edict(ent);
    if (sent)
        engine_import.Client_Print(sent, PRINT_CHAT, msg);
    else
        Com_Printf("%s", msg);
}

static void h2_pf_centerprintf(h2_edict_t *ent, const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    va_end(ap);
    edict_t *sent = h2_to_server_edict(ent);
    if (sent)
        engine_import.Center_Print(sent, msg);
}

static void h2_pf_gamemsg_centerprintf(h2_edict_t *ent, int16_t msg)
{
    edict_t *sent = h2_to_server_edict(ent);
    if (!sent || !h2_gamemsg_buf)
        return;
    char text[512], wav[MAX_QPATH];
    if (H2_LookupMessageLine(h2_gamemsg_buf, h2_gamemsg_len, (int)msg,
                             text, sizeof(text), wav, sizeof(wav)) && text[0]) {
        engine_import.Center_Print(sent, text);
    }
}

static void h2_pf_levelmsg_centerprintf(h2_edict_t *ent, int16_t msg)
{
    edict_t *sent = h2_to_server_edict(ent);
    if (!sent || !h2_levelmsg_buf)
        return;
    char text[512], wav[MAX_QPATH];
    if (H2_LookupMessageLine(h2_levelmsg_buf, h2_levelmsg_len, (int)msg,
                             text, sizeof(text), wav, sizeof(wav))) {
        if (text[0])
            engine_import.Center_Print(sent, text);
        if (wav[0]) {
            int sidx = engine_import.soundindex(wav);
            if (sidx > 0)
                engine_import.sound(sent, CHAN_VOICE, sidx, 1.0f, ATTN_NONE, 0.0f);
        }
    }
}

static void h2_pf_msgvar_centerprintf(h2_edict_t *ent, int16_t msg, int vari)
{
    edict_t *sent = h2_to_server_edict(ent);
    if (!sent || !h2_gamemsg_buf)
        return;
    char text[512], wav[MAX_QPATH], out[512];
    if (H2_LookupMessageLine(h2_gamemsg_buf, h2_gamemsg_len, (int)msg,
                             text, sizeof(text), wav, sizeof(wav)) && text[0]) {
        char num[32];
        Q_snprintf(num, sizeof(num), "%d", vari);
        size_t o = 0;
        for (size_t i = 0; text[i] && o + 1 < sizeof(out); i++) {
            if (text[i] == '%' && (text[i + 1] == 'd' || text[i + 1] == 'i')) {
                for (size_t j = 0; num[j] && o + 1 < sizeof(out); j++)
                    out[o++] = num[j];
                i++;
            } else {
                out[o++] = text[i];
            }
        }
        out[o] = '\0';
        engine_import.Center_Print(sent, out);
    }
}

static void h2_pf_msgdual_centerprintf(h2_edict_t *ent, int16_t msg1, int16_t msg2)
{
    edict_t *sent = h2_to_server_edict(ent);
    if (!sent || !h2_gamemsg_buf)
        return;
    char t1[256] = {0}, t2[256] = {0}, wav[MAX_QPATH];
    H2_LookupMessageLine(h2_gamemsg_buf, h2_gamemsg_len, (int)msg1, t1, sizeof(t1), wav, sizeof(wav));
    H2_LookupMessageLine(h2_gamemsg_buf, h2_gamemsg_len, (int)msg2, t2, sizeof(t2), wav, sizeof(wav));
    if (t1[0] || t2[0])
        engine_import.Center_Print(sent, va("%s %s", t1, t2));
}

static void h2_pf_captionprintf(h2_edict_t *ent, int16_t msg)
{
    h2_pf_levelmsg_centerprintf(ent, msg);
}

static float h2_clamp_sound_param(float v, float lo, float hi)
{
    if (!(v >= lo))
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static void h2_pf_sound(h2_edict_t *ent, int channel, int soundindex,
                        float volume, float attenuation, float timeofs)
{
    edict_t *sent = h2_to_server_edict(ent);
    if (!sent || soundindex <= 0 || soundindex >= H2_MAX_SOUNDS)
        return;
    volume      = h2_clamp_sound_param(volume, 0.0f, 1.0f);
    attenuation = h2_clamp_sound_param(attenuation, 0.0f, 4.0f);
    timeofs     = h2_clamp_sound_param(timeofs, 0.0f, 0.255f);
    engine_import.sound(sent, channel, soundindex, volume, attenuation, timeofs);
}

static void h2_pf_soundevent(uint8_t event_id, float leveltime, float *origin, int entnum,
                             int channel, int soundindex, float volume, float attenuation,
                             float timeofs)
{
    (void)event_id;
    (void)leveltime;
    if (soundindex <= 0 || soundindex >= H2_MAX_SOUNDS)
        return;
    volume      = h2_clamp_sound_param(volume, 0.0f, 1.0f);
    attenuation = h2_clamp_sound_param(attenuation, 0.0f, 4.0f);
    timeofs     = h2_clamp_sound_param(timeofs, 0.0f, 0.255f);
    edict_t *sent = (server_edicts && entnum >= 0 && entnum < H2_MAX_EDICTS) ? &server_edicts[entnum] : NULL;
    if (origin) {
        if (!sent && server_edicts)
            sent = &server_edicts[0];
        if (!sent)
            return;
        engine_import.positioned_sound(origin, sent, channel, soundindex, volume, attenuation, timeofs);
    } else if (sent) {
        engine_import.sound(sent, channel, soundindex, volume, attenuation, timeofs);
    }
}

static void h2_pf_positioned_sound(vec3_t origin, h2_edict_t *ent, int channel,
                                   int soundindex, float volume, float attenuation,
                                   float timeofs)
{
    if (soundindex <= 0 || soundindex >= H2_MAX_SOUNDS)
        return;
    volume      = h2_clamp_sound_param(volume, 0.0f, 1.0f);
    attenuation = h2_clamp_sound_param(attenuation, 0.0f, 4.0f);
    timeofs     = h2_clamp_sound_param(timeofs, 0.0f, 0.255f);
    edict_t *sent = h2_to_server_edict(ent);
    if (!sent && origin && server_edicts)
        sent = &server_edicts[0];
    if (!sent)
        return;
    engine_import.positioned_sound(origin, sent, channel, soundindex, volume, attenuation, timeofs);
}

static void h2_pf_configstring(int num, const char *string)
{
    if (num < 0 || num >= H2_MAX_CONFIGSTRINGS)
        return;

    const char *src = string ? string : "";
    char expanded[MAX_QPATH * 2];

    if (num >= H2_CS_MODELS && num < H2_CS_MODELS + H2_MAX_MODELS && src[0]) {
        H2_ExpandModelPath(src, expanded, sizeof(expanded));
        src = expanded;
    } else if (num >= H2_CS_SOUNDS && num < H2_CS_SOUNDS + H2_MAX_SOUNDS && src[0]) {
        H2_ExpandSoundPath(src, expanded, sizeof(expanded));
        src = expanded;
    }

    Heretic2_SetRawConfigstring(num, src);

    int engine_idx = Heretic2_RemapConfigstringToEngine(num, &svs.csr);
    if (engine_idx >= 0 && engine_idx < svs.csr.end) {
        engine_import.configstring(engine_idx, src);
    }
}

static void h2_pf_error(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt ? fmt : "", ap);
    va_end(ap);
    h2_clear_staged_ops();
    engine_import.Com_Error(msg);
}

static void h2_pf_cleanlevel(void)
{
    memset(h2_persistant_fx, 0, sizeof(h2_persistant_fx));
    memset(h2_persistant_fx_wire_buf, 0, sizeof(h2_persistant_fx_wire_buf));
}

static void h2_pf_noop(void)
{
}

static void h2_pf_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                        h2_edict_t *passent, int contentmask, h2_trace_t *out_tr);

static int h2_pf_reserved_35(vec3_t mins, vec3_t maxs, vec3_t out, int mode)
{
    (void)mins;
    (void)maxs;
    (void)out;
    (void)mode;
    return 0;
}

static int h2_pf_trace_box(h2_trace_box_t *box)
{
    if (!box || !box->start || !box->end)
        return 0;
    h2_pf_trace(box->start, box->mins, box->maxs, box->end,
                box->passent, box->contentmask, &box->trace);
    return (box->trace.fraction < 1.0f || box->trace.startsolid || box->trace.allsolid) ? 1 : 0;
}

static int h2_find_raw_index(const char *name, int start, int max, int skip)
{
    if (!name || !name[0])
        return 0;

    char expanded[MAX_QPATH * 2];
    if (start == H2_CS_MODELS) {
        H2_ExpandModelPath(name, expanded, sizeof(expanded));
        name = expanded;
    } else if (start == H2_CS_SOUNDS) {
        H2_ExpandSoundPath(name, expanded, sizeof(expanded));
        name = expanded;
    }

    for (int i = 1; i < max; i++) {
        if (i == skip)
            continue;
        const char *cur = h2_raw_configstrings[start + i];
        if (!cur[0]) {
            h2_pf_configstring(start + i, name);
            return i;
        }
        if (!Q_stricmp(cur, name))
            return i;
    }

    Com_DPrintf("Heretic2 index overflow (%s, base=%d)\n", name, start);
    return 0;
}

static int h2_pf_modelindex(const char *name)
{
    return h2_find_raw_index(name, H2_CS_MODELS, H2_MAX_MODELS, MODELINDEX_PLAYER);
}

static void h2_pf_modelremove(const char *name)
{
    (void)name;
}

static int h2_pf_soundindex(const char *name)
{
    return h2_find_raw_index(name, H2_CS_SOUNDS, H2_MAX_SOUNDS, 0);
}

static void h2_pf_soundremove(const char *name)
{
    (void)name;
}

static int h2_pf_imageindex(const char *name)
{
    return h2_find_raw_index(name, H2_CS_IMAGES, H2_MAX_IMAGES, 0);
}

static void h2_pf_setmodel(h2_edict_t *ent, const char *name)
{
    if (!ent || !name)
        return;

    int idx = h2_num_for_edict(ent);
    int midx = h2_pf_modelindex(name);
    ent->s.modelindex = (uint8_t)(midx & 0xFF);

    if (name[0] == '*') {
        const mmodel_t *mod = CM_InlineModel(&sv.cm, name);
        if (mod) {
            VectorCopy(mod->mins, ent->mins);
            VectorCopy(mod->maxs, ent->maxs);
        }
    }

    if (idx >= 0 && server_edicts) {
        sync_single_edict_game_to_server(idx);
        engine_import.linkentity(&server_edicts[idx]);
        sync_single_edict_server_to_game(idx);
    }
}

static void h2_pf_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                        h2_edict_t *passent, int contentmask, h2_trace_t *out_tr)
{
    if (!out_tr)
        return;
    memset(out_tr, 0, sizeof(*out_tr));
    out_tr->fraction = 1.0f;
    if (end)
        VectorCopy(end, out_tr->endpos);

    edict_t *pass = passent ? h2_to_server_edict(passent) : NULL;
    trace_t tr = engine_import.trace(start, mins, maxs, end, pass, (contents_t)contentmask);

    out_tr->allsolid = tr.allsolid ? 1 : 0;
    out_tr->startsolid = tr.startsolid ? 1 : 0;
    out_tr->fraction = tr.fraction;
    VectorCopy(tr.endpos, out_tr->endpos);
    out_tr->plane = tr.plane;
    out_tr->contents = (int32_t)tr.contents;

    if (tr.surface) {
        h2_csurface_t *surf = &h2_trace_surfaces[(h2_trace_surface_cursor++) & 63u];
        Q_strlcpy(surf->name, tr.surface->name, sizeof(surf->name));
        surf->flags = (int32_t)tr.surface->flags;
        surf->value = tr.surface->value;
        out_tr->surface = surf;
    } else {
        out_tr->surface = &h2_null_surface;
    }

    out_tr->ent = tr.ent ? server_to_h2_edict(tr.ent) : NULL;
}

static int h2_pf_pointcontents(vec3_t point)
{
    return (int)engine_import.pointcontents(point);
}

static int h2_pf_inPVS(vec3_t p1, vec3_t p2)
{
    return engine_import.inPVS(p1, p2, true) ? 1 : 0;
}

static int h2_pf_inPHS(vec3_t p1, vec3_t p2)
{
    return engine_import.inPHS(p1, p2, true) ? 1 : 0;
}

static void h2_pf_SetAreaPortalState(int portalnum, int open)
{
    engine_import.SetAreaPortalState(portalnum, open != 0);
}

static int h2_pf_AreasConnected(int area1, int area2)
{
    return engine_import.AreasConnected(area1, area2) ? 1 : 0;
}

static void h2_pf_linkentity(h2_edict_t *ent)
{
    int idx = h2_num_for_edict(ent);
    if (idx < 0 || !server_edicts)
        return;
    sync_single_edict_game_to_server(idx);
    engine_import.linkentity(&server_edicts[idx]);
    sync_single_edict_server_to_game(idx);
}

static void h2_pf_unlinkentity(h2_edict_t *ent)
{
    int idx = h2_num_for_edict(ent);
    if (idx < 0 || !server_edicts)
        return;
    engine_import.unlinkentity(&server_edicts[idx]);
    sync_single_edict_server_to_game(idx);
}

static int h2_pf_BoxEdicts(vec3_t mins, vec3_t maxs, h2_edict_t **list,
                           int maxcount, int areatype)
{
    if (!list || maxcount <= 0)
        return 0;

    int cap = min(maxcount, H2_MAX_EDICTS);
    edict_t *stack_list[256];
    edict_t **tmp_list = (cap <= (int)q_countof(stack_list))
        ? stack_list
        : (edict_t **)Z_Malloc((size_t)cap * sizeof(*tmp_list));

    int count = (int)engine_import.BoxEdicts(mins, maxs, tmp_list, (size_t)cap,
                                             areatype, NULL, NULL);
    int out = 0;
    for (int i = 0; i < count; i++) {
        h2_edict_t *ge = server_to_h2_edict(tmp_list[i]);
        if (ge)
            list[out++] = ge;
    }
    if (tmp_list != stack_list)
        Z_Free(tmp_list);
    return out;
}

static void h2_pf_multicast(vec3_t origin, int to)
{
    if (h2_flush_staged_ops()) {
        bool reliable = (to >= 3);
        multicast_t target = (multicast_t)(to % 3);
        if (target < MULTICAST_ALL || target > MULTICAST_PVS)
            target = MULTICAST_ALL;
        engine_import.multicast(origin, target, reliable);
    }
}

static void h2_pf_unicast(h2_edict_t *ent, int reliable)
{
    edict_t *sent = h2_to_server_edict(ent);
    if (sent && h2_flush_staged_ops())
        engine_import.unicast(sent, reliable != 0, 0);
    else
        h2_clear_staged_ops();
}

static void h2_pf_WriteChar(int c)    { h2_write_op_t *op = h2_push_staged_op(H2_OP_CHAR);   if (op) op->i = c; }
static void h2_pf_WriteByte(int c)    { h2_write_op_t *op = h2_push_staged_op(H2_OP_BYTE);   if (op) op->i = c; }
static void h2_pf_WriteShort(int c)   { h2_write_op_t *op = h2_push_staged_op(H2_OP_SHORT);  if (op) op->i = c; }
static void h2_pf_WriteLong(int c)    { h2_write_op_t *op = h2_push_staged_op(H2_OP_LONG);   if (op) op->i = c; }
static void h2_pf_WriteFloat(float f) { h2_write_op_t *op = h2_push_staged_op(H2_OP_FLOAT);  if (op) op->f = f; }
static void h2_pf_WriteString(const char *s)
{
    h2_write_op_t *op = h2_push_staged_op(H2_OP_STRING);
    if (op)
        op->s = Z_CopyString(s ? s : "");
}
static void h2_pf_WritePosition(vec3_t pos)
{
    h2_write_op_t *op = h2_push_staged_op(H2_OP_POS);
    if (op && pos)
        VectorCopy(pos, op->v);
}
static void h2_pf_WriteDir(vec3_t dir)
{
    h2_write_op_t *op = h2_push_staged_op(H2_OP_DIR);
    if (op && dir)
        VectorCopy(dir, op->v);
}
static void h2_pf_WriteAngle(float f)
{
    h2_write_op_t *op = h2_push_staged_op(H2_OP_ANGLE);
    if (op)
        op->f = f;
}

static void h2_pf_CreateEffect(h2_entity_state_t *ent, int type, int flags,
                               vec3_t origin, const char *format, ...)
{
    uint8_t pb = 0;
    int16_t ps = 0;
    vec3_t pv = { 0, 0, 0 };
    va_list ap;
    va_start(ap, format);
    h2_decode_fx_varargs(format, ap, &pb, &ps, pv);
    va_end(ap);

    int ent_num = ent ? (int)ent->number : 0;
    const float *pos = origin ? origin : (ent ? ent->origin : NULL);
    h2_emit_fx_packet(H2_FX_OP_CREATE, ent_num, type, flags, pos, pb, ps, pv, NULL);
}

static void h2_pf_RemoveEffects(h2_entity_state_t *ent, int type)
{
    int ent_num = ent ? (int)ent->number : 0;
    const float *pos = ent ? ent->origin : NULL;
    h2_emit_fx_packet(H2_FX_OP_REMOVE, ent_num, type, 0, pos, 0, 0, NULL, NULL);
}

static void h2_pf_CreateEffectEvent(uint8_t event_id, h2_entity_state_t *ent, int type,
                                    int flags, vec3_t origin, const char *format, ...)
{
    (void)event_id;
    uint8_t pb = 0;
    int16_t ps = 0;
    vec3_t pv = { 0, 0, 0 };
    va_list ap;
    va_start(ap, format);
    h2_decode_fx_varargs(format, ap, &pb, &ps, pv);
    va_end(ap);

    int ent_num = ent ? (int)ent->number : 0;
    const float *pos = origin ? origin : (ent ? ent->origin : NULL);
    h2_emit_fx_packet(H2_FX_OP_CREATE, ent_num, type, flags, pos, pb, ps, pv, NULL);
}

static void h2_pf_RemoveEffectsEvent(uint8_t event_id, h2_entity_state_t *ent, int type)
{
    (void)event_id;
    h2_pf_RemoveEffects(ent, type);
}

static int h2_pf_CreatePersistantEffect(h2_entity_state_t *ent, int type, int flags,
                                        vec3_t origin, const char *format, ...)
{
    uint8_t pb = 0;
    int16_t ps = 0;
    vec3_t pv = { 0, 0, 0 };
    va_list ap;
    va_start(ap, format);
    h2_decode_fx_varargs(format, ap, &pb, &ps, pv);
    va_end(ap);

    int slot = -1;
    for (int i = 0; i < H2_MAX_PERSISTANT_EFFECTS; i++) {
        if (!h2_persistant_fx[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return -1;

    h2_persistant_fx_t *fx = &h2_persistant_fx[slot];
    memset(fx, 0, sizeof(*fx));
    fx->active = true;
    fx->ent_num = ent ? (int)ent->number : 0;
    fx->fx_type = type;
    fx->fx_flags = flags;
    if (origin)
        VectorCopy(origin, fx->origin);
    else if (ent)
        VectorCopy(ent->origin, fx->origin);
    fx->param_b = pb;
    fx->param_s = ps;
    VectorCopy(pv, fx->param_v);

    if (sv.state == ss_game) {
        h2_emit_fx_packet(H2_FX_OP_CREATE_PERSISTANT, fx->ent_num, fx->fx_type,
                          fx->fx_flags, fx->origin, fx->param_b, fx->param_s,
                          fx->param_v, NULL);
    }
    return slot;
}

static int h2_pf_RemovePersistantEffect(int to_remove, int call_from)
{
    (void)call_from;
    if (to_remove < 0 || to_remove >= H2_MAX_PERSISTANT_EFFECTS)
        return 0;
    if (!h2_persistant_fx[to_remove].active)
        return 0;

    h2_persistant_fx_t *fx = &h2_persistant_fx[to_remove];
    h2_emit_fx_packet(H2_FX_OP_REMOVE_PERSISTANT, fx->ent_num, fx->fx_type,
                      0, fx->origin, (uint8_t)to_remove, 0, NULL, NULL);
    fx->active = false;
    return 1;
}

static int h2_sanitize_tag(int tag)
{
    if (tag < 0 || tag > UINT16_MAX - TAG_MAX)
        return 0;
    return tag;
}

static void *h2_pf_TagMalloc(int size, int tag)
{
    if (size < 0)
        Com_Error(ERR_DROP, "Heretic2 TagMalloc: negative size %d", size);
    size_t alloc_size = size > 0 ? (size_t)size : 16u;
    return engine_import.TagMalloc(alloc_size, h2_sanitize_tag(tag));
}

static void h2_pf_TagFree(void *block)
{
    if (block)
        engine_import.TagFree(block);
}

static void h2_pf_FreeTags(int tag)
{
    engine_import.FreeTags(h2_sanitize_tag(tag));
}

static void h2_free_all_tags(void)
{
    engine_import.FreeTags(H2_TAG_LEVEL);
    engine_import.FreeTags(H2_TAG_GAME);
    engine_import.FreeTags(0);
}

static h2_cvar_t *h2_pf_cvar(const char *var_name, const char *value, int flags)
{
    return H2_ShadowCvar_Get(var_name, value, flags);
}

static h2_cvar_t *h2_pf_cvar_set(const char *var_name, const char *value)
{
    return H2_ShadowCvar_Set(var_name, value, false);
}

static h2_cvar_t *h2_pf_cvar_forceset(const char *var_name, const char *value)
{
    return H2_ShadowCvar_Set(var_name, value, true);
}

static float h2_pf_cvar_variablevalue(const char *var_name)
{
    return H2_ShadowCvar_VariableValue(var_name);
}

static int h2_pf_argc(void)
{
    return engine_import.argc();
}

static char *h2_pf_argv(int n)
{
    return (char *)engine_import.argv(n);
}

static char *h2_pf_args(void)
{
    return (char *)engine_import.args();
}

static void h2_pf_AddCommandString(const char *text)
{
    engine_import.AddCommandString(text);
}

static void h2_pf_DebugGraph(float value, int color)
{
    engine_import.DebugGraph(value, color);
}

static int h2_pf_FS_LoadFile(const char *name, void **buf)
{
    if (buf)
        *buf = NULL;
    if (!name || !name[0])
        return -1;
    void *data = NULL;
    int len = FS_LoadFile(name, &data);
    if (len < 0 || !data)
        return -1;
    if (buf)
        *buf = data;
    else
        FS_FreeFile(data);
    return len;
}

static void h2_pf_FS_FreeFile(void *buf)
{
    if (buf)
        FS_FreeFile(buf);
}

static char *h2_pf_FS_Userdir(void)
{
    Q_strlcpy(h2_userdir_buf, fs_gamedir, sizeof(h2_userdir_buf));
    return h2_userdir_buf;
}

static void h2_pf_FS_CreatePath(char *path)
{
    if (path && path[0])
        FS_CreatePath(path);
}

static void *h2_pf_Sys_LoadGameDll(const char *name, void **hinst, uint32_t chk)
{
    (void)chk;
    if (hinst)
        *hinst = NULL;

#if defined(_WIN32)
    if (!name || !name[0])
        return NULL;

    char dll_path[MAX_OSPATH];
    HMODULE mod = NULL;

    const char *bases[2] = { sys_basedir ? sys_basedir->string : "", fs_gamedir };
    for (int i = 0; i < 2 && !mod; i++) {
        if (!bases[i] || !bases[i][0])
            continue;
        if (Q_snprintf(dll_path, sizeof(dll_path), "%s\\%s\\%s.dll",
                       bases[i], FS_BaseGame(), name) < sizeof(dll_path)) {
            mod = LoadLibraryA(dll_path);
        }
        if (!mod && Q_snprintf(dll_path, sizeof(dll_path), "%s\\%s.dll",
                               bases[i], name) < sizeof(dll_path)) {
            mod = LoadLibraryA(dll_path);
        }
    }

    if (mod) {
        Com_DPrintf("Heretic2 loaded sub-DLL '%s' (%s)\n", name, dll_path);
        if (!Q_stricmp(name, "Player"))
            h2_player_dll = mod;
    } else {
        Com_WPrintf("Heretic2 failed to load sub-DLL '%s'\n", name);
    }

    if (hinst)
        *hinst = (void *)mod;
    return (void *)mod;
#else
    (void)name;
    return NULL;
#endif
}

static void h2_pf_Sys_UnloadGameDll(const char *name, void **hinst)
{
#if defined(_WIN32)
    HMODULE mod = hinst ? (HMODULE)(*hinst) : NULL;
    if (!mod && name && !Q_stricmp(name, "Player"))
        mod = h2_player_dll;
    if (mod) {
        FreeLibrary(mod);
        if (mod == h2_player_dll)
            h2_player_dll = NULL;
    }
    if (hinst)
        *hinst = NULL;
#else
    (void)name;
    (void)hinst;
#endif
}

/* -------------------------------------------------------------------------
 * Classic retail save extension (game.ssv & <map>.sav)
 * ------------------------------------------------------------------------- */

static void h2_save_write_game(const char *filename, bool autosave)
{
    if (!h2_export || !h2_export->WriteGame || !filename)
        return;
    H2_ShadowCvar_SyncAll();
    h2_export->WriteGame(filename, autosave ? 1 : 0);
}

static void h2_save_read_game(const char *filename)
{
    if (!h2_export || !h2_export->ReadGame || !filename)
        return;
    H2_ShadowCvar_SyncAll();
    h2_export->ReadGame(filename);
    sync_all_game_to_server();
}

static void h2_save_write_level(const char *filename)
{
    if (!h2_export || !h2_export->WriteLevel || !filename)
        return;
    H2_ShadowCvar_SyncAll();
    h2_export->WriteLevel(filename);
}

static void h2_save_read_level(const char *filename)
{
    if (!h2_export || !h2_export->ReadLevel || !filename)
        return;
    H2_ShadowCvar_SyncAll();
    h2_export->ReadLevel(filename);
    if (h2_export->ConstructEntities)
        h2_export->ConstructEntities();
    sync_all_game_to_server();
}

static const game_classic_save_t h2_classic_save_ext = {
    .WriteGameFile  = h2_save_write_game,
    .ReadGameFile   = h2_save_read_game,
    .WriteLevelFile = h2_save_write_level,
    .ReadLevelFile  = h2_save_read_level,
};

/* -------------------------------------------------------------------------
 * Engine-facing game_export_t wrapper callbacks
 * ------------------------------------------------------------------------- */

static void h2_ge_PreInit(void)
{
    h2_load_msg_tables();
}

static void h2_ge_Init(void)
{
    H2_ShadowCvar_SyncAll();
    Heretic2_ClearRawConfigstrings();
    memset(h2_persistant_fx, 0, sizeof(h2_persistant_fx));
    memset(h2_clients, 0, sizeof(h2_clients));
    memset(h2_extra_client_buttons, 0, sizeof(h2_extra_client_buttons));

    if (h2_export && h2_export->Init)
        h2_export->Init();

    sync_all_game_to_server();
}

static void h2_ge_Shutdown(void)
{
    if (h2_export && h2_export->Shutdown)
        h2_export->Shutdown();
    h2_export = NULL;

    h2_clear_staged_ops();
    h2_free_all_tags();
    h2_free_msg_tables();
    H2_ShadowCvar_Shutdown();

    if (server_edicts) {
        Z_Free(server_edicts);
        server_edicts = NULL;
    }
    proxy_export.edicts = NULL;
    proxy_export.num_edicts = 0;

#if defined(_WIN32)
    if (h2_player_dll) {
        FreeLibrary(h2_player_dll);
        h2_player_dll = NULL;
    }
#endif
}

static void h2_ge_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    H2_ShadowCvar_SyncAll();
    Heretic2_ClearRawConfigstrings();
    memset(h2_persistant_fx, 0, sizeof(h2_persistant_fx));
    h2_load_msg_tables();

    /* Mirror engine-seeded world & inline bmodel configstrings (*1..*N) so
     * h2_find_raw_index() never collides with index 1 (maps/<name>.bsp). */
    Heretic2_SetRawConfigstring(H2_CS_NAME, sv.configstrings[CS_NAME]);
    Heretic2_SetRawConfigstring(H2_CS_MAXCLIENTS, sv.configstrings[svs.csr.maxclients]);
    Heretic2_SetRawConfigstring(H2_CS_MAPCHECKSUM, sv.configstrings[svs.csr.mapchecksum]);
    for (int i = 1; i < H2_MAX_MODELS && i < svs.csr.max_models; i++) {
        if (i == MODELINDEX_PLAYER)
            continue;
        const char *m = sv.configstrings[svs.csr.models + i];
        if (!m[0])
            break;
        Heretic2_SetRawConfigstring(H2_CS_MODELS + i, m);
    }

    Com_DPrintf("Heretic2: SpawnEntities(%s) begin\n", mapname ? mapname : "");
    if (h2_export && h2_export->SpawnEntities)
        h2_export->SpawnEntities(mapname, entstring, spawnpoint);
    Com_DPrintf("Heretic2: SpawnEntities done (num_edicts=%d), ConstructEntities begin\n",
                h2_clamped_num_edicts());
    if (h2_export && h2_export->ConstructEntities)
        h2_export->ConstructEntities();
    Com_DPrintf("Heretic2: ConstructEntities done (num_edicts=%d)\n",
                h2_clamped_num_edicts());

    sync_all_game_to_server();
}

static char *h2_ge_WriteGameJson(bool autosave, size_t *out_size)
{
    (void)autosave;
    if (out_size)
        *out_size = 0;
    return NULL;
}

static void h2_ge_ReadGameJson(const char *jsonString)
{
    (void)jsonString;
}

static char *h2_ge_WriteLevelJson(bool transition, size_t *out_size)
{
    (void)transition;
    if (out_size)
        *out_size = 0;
    return NULL;
}

static void h2_ge_ReadLevelJson(const char *jsonString)
{
    (void)jsonString;
}

static bool h2_ge_CanSave(void)
{
    return true;
}

static void h2_sanitize_userinfo(const char *in, char *out, size_t out_sz)
{
    Q_strlcpy(out, in ? in : "", out_sz);

    /* Ensure Corvus default skin if client has a classic Q2 skin (e.g. male/grunt). */
    const char *skin = Info_ValueForKey(out, "skin");
    if (!skin || !skin[0] || !Q_stricmp(skin, "male/grunt")) {
        Info_SetValueForKey(out, "skin", "male/Corvus");
    }
    const char *name = Info_ValueForKey(out, "name");
    if (!name || !name[0]) {
        Info_SetValueForKey(out, "name", "Corvus");
    }

    /* Retail Heretic II Info_Validate rejects trailing backslashes. */
    size_t len = strlen(out);
    while (len > 0 && out[len - 1] == '\\')
        out[--len] = '\0';
}

static bool h2_ge_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    h2_edict_t *gent = server_to_h2_edict(ent);
    if (!gent || !h2_export || !h2_export->ClientConnect)
        return false;

    H2_ShadowCvar_SyncAll();
    char clean_ui[MAX_INFO_STRING];
    h2_sanitize_userinfo(userinfo, clean_ui, sizeof(clean_ui));
    int ok = h2_export->ClientConnect(gent, clean_ui);
    Q_strlcpy(userinfo, clean_ui, MAX_INFO_STRING);
    sync_all_game_to_server();
    return ok != 0;
}

static void h2_ge_ClientBegin(edict_t *ent)
{
    h2_edict_t *gent = server_to_h2_edict(ent);
    if (!gent || !h2_export || !h2_export->ClientBegin)
        return;

    H2_ShadowCvar_SyncAll();
    h2_export->ClientBegin(gent);
    sync_all_game_to_server();
    Heretic2_SendPersistantEffectsToClient(ent);
}

static void h2_ge_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    h2_edict_t *gent = server_to_h2_edict(ent);
    if (!gent || !h2_export || !h2_export->ClientUserinfoChanged)
        return;

    char clean_ui[MAX_INFO_STRING];
    h2_sanitize_userinfo(userinfo, clean_ui, sizeof(clean_ui));
    h2_export->ClientUserinfoChanged(gent, clean_ui);
    sync_all_game_to_server();
}

static void h2_ge_ClientDisconnect(edict_t *ent)
{
    h2_edict_t *gent = server_to_h2_edict(ent);
    if (!gent || !h2_export || !h2_export->ClientDisconnect)
        return;

    h2_export->ClientDisconnect(gent);
    sync_all_game_to_server();
}

static void h2_ge_ClientCommand(edict_t *ent)
{
    h2_edict_t *gent = server_to_h2_edict(ent);
    if (!gent || !h2_export || !h2_export->ClientCommand)
        return;

    /* Handle fnTech2-forwarded Heretic II client button impulses cleanly. */
    const char *cmd = engine_import.argv(0);
    int cidx = (int)(ent - server_edicts) - 1;
    if (cmd && !Q_stricmp(cmd, "_h2btn") && cidx >= 0 && cidx < H2_MAX_CLIENTS) {
        h2_extra_client_buttons[cidx] = (uint16_t)Q_atoi(engine_import.argv(1));
        return;
    }

    H2_ShadowCvar_SyncAll();
    h2_export->ClientCommand(gent);
    sync_all_game_to_server();
}

static void h2_ge_ClientThink(edict_t *ent, usercmd_t *cmd)
{
    h2_edict_t *gent = server_to_h2_edict(ent);
    if (!gent || !cmd || !h2_export || !h2_export->ClientThink)
        return;

    sync_clients_server_to_game();

    h2_usercmd_t h2cmd;
    memset(&h2cmd, 0, sizeof(h2cmd));
    h2cmd.msec = cmd->msec;

    uint16_t btns = 0;
    if (cmd->buttons & BUTTON_ATTACK)
        btns |= H2_BUTTON_ATTACK;
    if (cmd->buttons & BUTTON_USE)
        btns |= H2_BUTTON_ACTION;
    if (cmd->buttons & BUTTON_ANY)
        btns |= H2_BUTTON_ANY;

    int cidx = (int)(ent - server_edicts) - 1;
    if (cidx >= 0 && cidx < H2_MAX_CLIENTS)
        btns |= h2_extra_client_buttons[cidx];
    h2cmd.buttons = btns;

    for (int i = 0; i < 3; i++) {
        h2cmd.angles[i] = (int16_t)ANGLE2SHORT(cmd->angles[i]);
        h2cmd.aimangles[i] = h2cmd.angles[i];
        h2cmd.camera_viewangles[i] = h2cmd.angles[i];
        h2cmd.camera_vieworigin[i] = (int16_t)(gent->s.origin[i] * 8.0f);
    }
    h2cmd.forwardmove = (int16_t)cmd->forwardmove;
    h2cmd.sidemove = (int16_t)cmd->sidemove;
    if (cmd->buttons & BUTTON_JUMP)
        h2cmd.upmove = 200;
    else if (cmd->buttons & BUTTON_CROUCH)
        h2cmd.upmove = -200;
    else
        h2cmd.upmove = 0;
    h2cmd.lightlevel = SV_GetClientLightLevel(ent);

    h2_export->ClientThink(gent, &h2cmd);
    sync_all_game_to_server();
}

static void h2_ge_RunFrame(bool main_loop)
{
    (void)main_loop;
    if (!h2_export || !h2_export->RunFrame)
        return;

    H2_ShadowCvar_SyncAll();
    sync_clients_server_to_game();
    h2_export->RunFrame();
    sync_all_game_to_server();
}

static void h2_ge_PrepFrame(void)
{
    if (!server_edicts)
        return;
    int count = h2_clamped_num_edicts();
    for (int i = 1; i < count; i++) {
        h2_edict_t *g = h2_edict_num(i);
        if (g)
            g->s.event = 0;
        server_edicts[i].s.event = 0;
    }
}

static void h2_ge_ServerCommand(void)
{
    if (!h2_export || !h2_export->ServerCommand)
        return;
    H2_ShadowCvar_SyncAll();
    h2_export->ServerCommand();
    sync_all_game_to_server();
}

static void *h2_ge_GetExtension(const char *name)
{
    if (name && !strcmp(name, game_classic_save_ext))
        return (void *)&h2_classic_save_ext;
    return NULL;
}

static void h2_ge_Bot_SetWeapon(edict_t *botEdict, int weaponIndex, bool instantSwitch)
{
    (void)botEdict; (void)weaponIndex; (void)instantSwitch;
}

static void h2_ge_Bot_TriggerEdict(edict_t *botEdict, edict_t *edict)
{
    (void)botEdict; (void)edict;
}

static void h2_ge_Bot_UseItem(edict_t *botEdict, int32_t itemID)
{
    (void)botEdict; (void)itemID;
}

static int32_t h2_ge_Bot_GetItemID(const char *classname)
{
    (void)classname;
    return 0;
}

static void h2_ge_Edict_ForceLookAtPoint(edict_t *edict, const vec3_t point)
{
    (void)edict; (void)point;
}

static bool h2_ge_Bot_PickedUpItem(edict_t *botEdict, edict_t *itemEdict)
{
    (void)botEdict; (void)itemEdict;
    return false;
}

static bool h2_ge_Entity_IsVisibleToPlayer(edict_t *ent, edict_t *player)
{
    (void)ent; (void)player;
    return true;
}

static const shadow_light_data_t *h2_ge_GetShadowLightData(int32_t entity_number)
{
    (void)entity_number;
    return NULL;
}

/* -------------------------------------------------------------------------
 * Entry point: GetHeretic2Proxy
 * ------------------------------------------------------------------------- */

const game_export_t *GetHeretic2Proxy(const game_import_t *import,
                                      void *entry,
                                      int *out_apiversion)
{
    if (out_apiversion)
        *out_apiversion = 0;
    if (!import || !entry)
        return NULL;

    engine_import = *import;

    memset(&h2_import, 0, sizeof(h2_import));
    h2_import.bprintf               = h2_pf_bprintf;
    h2_import.bcaption              = h2_pf_bcaption;
    h2_import.Obituary              = h2_pf_obituary;
    h2_import.dprintf               = h2_pf_dprintf;
    h2_import.cprintf               = h2_pf_cprintf;
    h2_import.clprintf              = h2_pf_clprintf;
    h2_import.centerprintf          = h2_pf_centerprintf;
    h2_import.gamemsg_centerprintf  = h2_pf_gamemsg_centerprintf;
    h2_import.levelmsg_centerprintf = h2_pf_levelmsg_centerprintf;
    h2_import.msgvar_centerprintf   = h2_pf_msgvar_centerprintf;
    h2_import.msgdual_centerprintf  = h2_pf_msgdual_centerprintf;
    h2_import.captionprintf         = h2_pf_captionprintf;
    h2_import.sound                 = h2_pf_sound;
    h2_import.soundevent            = h2_pf_soundevent;
    h2_import.positioned_sound      = h2_pf_positioned_sound;
    h2_import.configstring          = h2_pf_configstring;
    h2_import.error                 = h2_pf_error;
    h2_import.cleanlevel            = h2_pf_cleanlevel;
    h2_import.reserved_18           = h2_pf_noop;
    h2_import.modelindex            = h2_pf_modelindex;
    h2_import.modelremove           = h2_pf_modelremove;
    h2_import.soundindex            = h2_pf_soundindex;
    h2_import.soundremove           = h2_pf_soundremove;
    h2_import.imageindex            = h2_pf_imageindex;
    h2_import.setmodel              = h2_pf_setmodel;
    h2_import.trace                 = h2_pf_trace;
    h2_import.pointcontents         = h2_pf_pointcontents;
    h2_import.inPVS                 = h2_pf_inPVS;
    h2_import.inPHS                 = h2_pf_inPHS;
    h2_import.SetAreaPortalState    = h2_pf_SetAreaPortalState;
    h2_import.AreasConnected        = h2_pf_AreasConnected;
    h2_import.linkentity            = h2_pf_linkentity;
    h2_import.unlinkentity          = h2_pf_unlinkentity;
    h2_import.BoxEdicts             = h2_pf_BoxEdicts;
    h2_import.Pmove                 = Heretic2_Pmove;
    h2_import.reserved_35           = h2_pf_reserved_35;
    h2_import.trace_box             = h2_pf_trace_box;
    h2_import.reserved_37           = h2_pf_noop;
    h2_import.reserved_38           = h2_pf_noop;
    h2_import.reserved_39           = h2_pf_noop;
    h2_import.multicast             = h2_pf_multicast;
    h2_import.unicast               = h2_pf_unicast;
    h2_import.WriteChar             = h2_pf_WriteChar;
    h2_import.WriteByte             = h2_pf_WriteByte;
    h2_import.WriteShort            = h2_pf_WriteShort;
    h2_import.WriteLong             = h2_pf_WriteLong;
    h2_import.WriteFloat            = h2_pf_WriteFloat;
    h2_import.WriteString           = h2_pf_WriteString;
    h2_import.WritePosition         = h2_pf_WritePosition;
    h2_import.WriteDir              = h2_pf_WriteDir;
    h2_import.WriteAngle            = h2_pf_WriteAngle;
    h2_import.CreateEffect          = h2_pf_CreateEffect;
    h2_import.RemoveEffects         = h2_pf_RemoveEffects;
    h2_import.CreateEffectEvent     = h2_pf_CreateEffectEvent;
    h2_import.RemoveEffectsEvent    = h2_pf_RemoveEffectsEvent;
    h2_import.CreatePersistantEffect= h2_pf_CreatePersistantEffect;
    h2_import.RemovePersistantEffect= h2_pf_RemovePersistantEffect;
    h2_import.TagMalloc             = h2_pf_TagMalloc;
    h2_import.TagFree               = h2_pf_TagFree;
    h2_import.FreeTags              = h2_pf_FreeTags;
    h2_import.cvar                  = h2_pf_cvar;
    h2_import.cvar_set              = h2_pf_cvar_set;
    h2_import.cvar_forceset         = h2_pf_cvar_forceset;
    h2_import.cvar_variablevalue    = h2_pf_cvar_variablevalue;
    h2_import.argc                  = h2_pf_argc;
    h2_import.argv                  = h2_pf_argv;
    h2_import.args                  = h2_pf_args;
    h2_import.AddCommandString      = h2_pf_AddCommandString;
    h2_import.DebugGraph            = h2_pf_DebugGraph;
    h2_import.FS_LoadFile           = h2_pf_FS_LoadFile;
    h2_import.FS_FreeFile           = h2_pf_FS_FreeFile;
    h2_import.FS_Userdir            = h2_pf_FS_Userdir;
    h2_import.FS_CreatePath         = h2_pf_FS_CreatePath;
    h2_import.Sys_LoadGameDll       = h2_pf_Sys_LoadGameDll;
    h2_import.Sys_UnloadGameDll     = h2_pf_Sys_UnloadGameDll;
    h2_import.ClearPersistantEffects = h2_pf_cleanlevel;
    memset(h2_persistant_fx_wire_buf, 0, sizeof(h2_persistant_fx_wire_buf));
    h2_import.PersistantEffects     = h2_persistant_fx_wire_buf;

    h2_game_entry_t h2_entry = (h2_game_entry_t)entry;
    h2_export = h2_entry(&h2_import);
    if (!h2_export)
        return NULL;

    if (out_apiversion)
        *out_apiversion = h2_export->apiversion;

    if (h2_export->apiversion != H2_GAME_API_VERSION) {
        h2_export = NULL;
        return NULL;
    }

    server_edicts = Z_TagMallocz(sizeof(edict_t) * H2_MAX_EDICTS, TAG_SERVER);

    memset(&proxy_export, 0, sizeof(proxy_export));
    proxy_export.apiversion             = GAME_API_VERSION;
    proxy_export.PreInit                = h2_ge_PreInit;
    proxy_export.Init                   = h2_ge_Init;
    proxy_export.Shutdown               = h2_ge_Shutdown;
    proxy_export.SpawnEntities          = h2_ge_SpawnEntities;
    proxy_export.WriteGameJson          = h2_ge_WriteGameJson;
    proxy_export.ReadGameJson           = h2_ge_ReadGameJson;
    proxy_export.WriteLevelJson         = h2_ge_WriteLevelJson;
    proxy_export.ReadLevelJson          = h2_ge_ReadLevelJson;
    proxy_export.CanSave                = h2_ge_CanSave;
    proxy_export.ClientChooseSlot       = NULL;
    proxy_export.ClientConnect          = h2_ge_ClientConnect;
    proxy_export.ClientBegin            = h2_ge_ClientBegin;
    proxy_export.ClientUserinfoChanged  = h2_ge_ClientUserinfoChanged;
    proxy_export.ClientDisconnect       = h2_ge_ClientDisconnect;
    proxy_export.ClientCommand          = h2_ge_ClientCommand;
    proxy_export.ClientThink            = h2_ge_ClientThink;
    proxy_export.RunFrame               = h2_ge_RunFrame;
    proxy_export.PrepFrame              = h2_ge_PrepFrame;
    proxy_export.ServerCommand          = h2_ge_ServerCommand;
    proxy_export.edicts                 = server_edicts;
    proxy_export.edict_size             = sizeof(edict_t);
    proxy_export.num_edicts             = 0;
    proxy_export.max_edicts             = H2_MAX_EDICTS;
    proxy_export.server_flags           = 0;
    proxy_export.GetExtension           = h2_ge_GetExtension;
    proxy_export.Bot_SetWeapon          = h2_ge_Bot_SetWeapon;
    proxy_export.Bot_TriggerEdict       = h2_ge_Bot_TriggerEdict;
    proxy_export.Bot_UseItem            = h2_ge_Bot_UseItem;
    proxy_export.Bot_GetItemID          = h2_ge_Bot_GetItemID;
    proxy_export.Edict_ForceLookAtPoint = h2_ge_Edict_ForceLookAtPoint;
    proxy_export.Bot_PickedUpItem       = h2_ge_Bot_PickedUpItem;
    proxy_export.Entity_IsVisibleToPlayer = h2_ge_Entity_IsVisibleToPlayer;
    proxy_export.GetShadowLightData     = h2_ge_GetShadowLightData;

    return &proxy_export;
}
