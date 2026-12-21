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
 * Isolated server game ABI proxy for Ritual Entertainment's SiN (1998)
 * v1.10/1.11 (GAME_API_VERSION 13) and SiN Gold (GAME_API_VERSION 14).
 *
 * Bridges all 90 sin_game_import_t slots and 29 sin_game_export_t fields into
 * fnTech2's engine-internal server, collision, model, alias, surface, and
 * savegame subsystems without altering classic Quake II or Q2RE paths.
 */

#include "../server.h"
#include "sin_proxy.h"
#include "format/sin.h"
#include "shared/base85.h"
#include "common/files.h"
#include "common/game3_convert.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#if HAVE_MALLOC_H
#include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#endif

#define SIN_MAX_SHADOW_CVARS    512
#define SIN_MAX_WRITE_OPS       1024
#define SIN_MAX_GLOBAL_ALIASES  512
#define SIN_MAX_DEBUG_LINES     256

typedef struct {
    sin_cvar_t  sin_cv;
    cvar_t      *real;
    int32_t     last_modified_count;
} sin_cvar_shadow_t;

typedef enum {
    SIN_OP_CHAR,
    SIN_OP_BYTE,
    SIN_OP_SHORT,
    SIN_OP_LONG,
    SIN_OP_FLOAT,
    SIN_OP_STRING,
    SIN_OP_POS,
    SIN_OP_DIR,
    SIN_OP_ANGLE
} sin_write_op_type_t;

typedef struct {
    sin_write_op_type_t type;
    int                 i;
    float               f;
    vec3_t              v;
    char                *s;
} sin_write_op_t;

typedef struct {
    char    alias[64];
    char    target[MAX_QPATH];
    float   weight;
} sin_alias_entry_t;

typedef struct {
    bool                attempted;
    sin_baked_model_t   *baked;
    sin_sinmdl_cmd_t    init_cmds;
    sin_sinmdl_cmd_t    frame_cmd_scratch;
    sin_alias_entry_t   *aliases;
    int                 num_aliases;
    int                 cap_aliases;
} sin_model_slot_t;

static game_import_t        game_import;
static sin_game_export_t    *sin_export;
static game_export_t        game_export;
static edict_t              *server_edicts;
static bool                 in_read_level;

static sin_cvar_shadow_t    shadow_cvars[SIN_MAX_SHADOW_CVARS];
static int                  num_shadow_cvars;

static sin_write_op_t       staged_ops[SIN_MAX_WRITE_OPS];
static int                  num_staged_ops;
static bool                 staged_overflow;

static sin_model_slot_t     model_slots[SIN_MAX_MODELS];

static sin_alias_entry_t    global_aliases[SIN_MAX_GLOBAL_ALIASES];
static int                  num_global_aliases;

static sin_csurface_t       *map_surfaces;
static int                  num_map_surfaces;

static sin_debugline_t      debug_lines_storage[SIN_MAX_DEBUG_LINES];
static sin_debugline_t      *debug_lines_ptr = debug_lines_storage;
static int                  num_debug_lines = 0;

static char                 sin_player_dir_buf[MAX_OSPATH];
static uint32_t             sin_rng_state = 0x51A7F00Du;
static char                 sin_soundtrack_name[MAX_QPATH];
static byte                 sin_last_music_mood;
static byte                 sin_last_fallback_mood;

#define SIN_EDICT_NUM(n)        ((sin_edict_t *)((byte *)sin_export->edicts + (size_t)sin_export->edict_size * (size_t)(n)))
#define NUM_FOR_SIN_EDICT(e)    ((int)(((byte *)(e) - (byte *)sin_export->edicts) / sin_export->edict_size))

static void sync_single_edict_server_to_game(int index);
static void sync_edicts_server_to_game(void);
static void sync_single_edict_game_to_server(int index);
static void sync_edicts_game_to_server(void);

static float sin_frand(void)
{
    sin_rng_state = sin_rng_state * 1664525u + 1013904223u;
    return (float)((sin_rng_state >> 8) & 0x00FFFFFFu) / (float)0x01000000u;
}

/* -------------------------------------------------------------------------
 * CRC-16-CCITT (init 0xFFFF, poly 0x1021)
 * ------------------------------------------------------------------------- */

uint16_t Sin_CalcCRC(const unsigned char *start, int count)
{
    uint16_t crc = 0xFFFFu;
    if (!start || count <= 0)
        return crc;

    for (int i = 0; i < count; i++) {
        crc ^= (uint16_t)start[i] << 8;
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000u)
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            else
                crc = (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* -------------------------------------------------------------------------
 * Configstring remapping
 * ------------------------------------------------------------------------- */

int Sin_RemapConfigstring(int sin_index, const cs_remap_t *csr)
{
    if (!csr || sin_index < 0)
        return -1;

    if (sin_index == SIN_CS_NAME)        return CS_NAME;
    if (sin_index == SIN_CS_CDTRACK)     return CS_CDTRACK;
    if (sin_index == SIN_CS_SKY)         return CS_SKY;
    if (sin_index == SIN_CS_SKYAXIS)     return CS_SKYAXIS;
    if (sin_index == SIN_CS_SKYROTATE)   return CS_SKYROTATE;
    if (sin_index == SIN_CS_MAXCLIENTS)  return csr->maxclients;
    if (sin_index == SIN_CS_MAPCHECKSUM) return csr->mapchecksum;

    if (sin_index >= SIN_CS_STATUSBAR && sin_index < SIN_CS_MAPCHECKSUM) {
        int off = sin_index - SIN_CS_STATUSBAR;
        return CS_STATUSBAR + off;
    }

    if (sin_index >= SIN_CS_MODELS && sin_index < SIN_CS_MODELS + SIN_MAX_MODELS) {
        int off = sin_index - SIN_CS_MODELS;
        return (off < csr->max_models) ? (csr->models + off) : -1;
    }

    if (sin_index >= SIN_CS_SOUNDS && sin_index < SIN_CS_SOUNDS + SIN_MAX_SOUNDS) {
        int off = sin_index - SIN_CS_SOUNDS;
        return (off < csr->max_sounds) ? (csr->sounds + off) : -1;
    }

    if (sin_index >= SIN_CS_IMAGES && sin_index < SIN_CS_IMAGES + SIN_MAX_IMAGES) {
        int off = sin_index - SIN_CS_IMAGES;
        return (off < csr->max_images) ? (csr->images + off) : -1;
    }

    if (sin_index >= SIN_CS_LIGHTS && sin_index < SIN_CS_LIGHTS + SIN_MAX_LIGHTSTYLES) {
        return csr->lights + (sin_index - SIN_CS_LIGHTS);
    }

    if (sin_index >= SIN_CS_ITEMS && sin_index < SIN_CS_ITEMS + SIN_MAX_ITEMS) {
        return csr->items + (sin_index - SIN_CS_ITEMS);
    }

    if (sin_index >= SIN_CS_PLAYERSKINS && sin_index < SIN_CS_PLAYERSKINS + SIN_MAX_CLIENTS) {
        return csr->playerskins + (sin_index - SIN_CS_PLAYERSKINS);
    }

    if (sin_index == SIN_CS_SOUNDTRACK) {
        return CS_CDTRACK;
    }

    /* Checkpoints and bikeskins have no Q2 wire equivalent; keep local. */
    return -1;
}

/* -------------------------------------------------------------------------
 * Shadow cvar_t bridge (fnTech2 cvar_t != sin_cvar_t layout)
 * ------------------------------------------------------------------------- */

static void sync_one_cvar_to_sin(sin_cvar_shadow_t *s)
{
    if (!s || !s->real)
        return;

    s->sin_cv.name           = s->real->name;
    s->sin_cv.string         = s->real->string;
    s->sin_cv.latched_string = s->real->latched_string;
    s->sin_cv.flags          = s->real->flags;
    s->sin_cv.value          = s->real->value;

    if (s->real->modified_count != s->last_modified_count) {
        s->sin_cv.modified = 1;
        s->last_modified_count = s->real->modified_count;
    }
}

static void sync_all_cvars_to_sin(void)
{
    for (int i = 0; i < num_shadow_cvars; i++)
        sync_one_cvar_to_sin(&shadow_cvars[i]);
}

static sin_cvar_t *find_or_create_shadow_cvar(cvar_t *real)
{
    if (!real)
        return NULL;

    for (int i = 0; i < num_shadow_cvars; i++) {
        if (shadow_cvars[i].real == real) {
            sync_one_cvar_to_sin(&shadow_cvars[i]);
            return &shadow_cvars[i].sin_cv;
        }
    }

    if (num_shadow_cvars >= SIN_MAX_SHADOW_CVARS) {
        Com_Error(ERR_DROP, "sin_proxy: exceeded %d shadow cvars", SIN_MAX_SHADOW_CVARS);
        return NULL;
    }

    sin_cvar_shadow_t *slot = &shadow_cvars[num_shadow_cvars++];
    memset(slot, 0, sizeof(*slot));
    slot->real = real;
    slot->last_modified_count = real->modified_count;
    if (num_shadow_cvars > 1)
        shadow_cvars[num_shadow_cvars - 2].sin_cv.next = &slot->sin_cv;
    sync_one_cvar_to_sin(slot);
    return &slot->sin_cv;
}

static sin_cvar_t *wrap_cvar(const char *var_name, const char *value, int flags)
{
    cvar_t *real = game_import.cvar(var_name, value, flags);
    return find_or_create_shadow_cvar(real);
}

static sin_cvar_t *wrap_cvar_set(const char *var_name, const char *value)
{
    cvar_t *real = game_import.cvar_set(var_name, value);
    return find_or_create_shadow_cvar(real);
}

static sin_cvar_t *wrap_cvar_forceset(const char *var_name, const char *value)
{
    cvar_t *real = game_import.cvar_forceset(var_name, value);
    return find_or_create_shadow_cvar(real);
}

/* -------------------------------------------------------------------------
 * Edict pointer translation
 * ------------------------------------------------------------------------- */

static edict_t *translate_edict_from_game(sin_edict_t *ent)
{
    if (!ent || !sin_export || !server_edicts || !sin_export->edicts ||
        sin_export->edict_size <= 0 || sin_export->max_edicts <= 0)
        return NULL;
    const byte *base = (const byte *)sin_export->edicts;
    const byte *ptr = (const byte *)ent;
    size_t sz = (size_t)sin_export->edict_size;
    if (ptr < base || ptr >= base + sz * (size_t)sin_export->max_edicts)
        return NULL;
    int idx = (int)((size_t)(ptr - base) / sz);
    if (idx < 0 || idx >= sin_export->max_edicts)
        return NULL;
    return &server_edicts[idx];
}

static sin_edict_t *translate_edict_to_game(edict_t *ent)
{
    if (!ent || !sin_export || !server_edicts)
        return NULL;
    ptrdiff_t idx = ent - server_edicts;
    if (idx < 0 || idx >= sin_export->max_edicts)
        return NULL;
    return SIN_EDICT_NUM((int)idx);
}

/* -------------------------------------------------------------------------
 * Server-side SDEF/SBM/SAM model & alias cache
 * ------------------------------------------------------------------------- */

static void sin_clear_model_cache(void)
{
    for (int i = 0; i < SIN_MAX_MODELS; i++) {
        if (model_slots[i].baked) {
            Sin_FreeBakedModel(model_slots[i].baked);
            model_slots[i].baked = NULL;
        }
        if (model_slots[i].aliases) {
            Z_Free(model_slots[i].aliases);
            model_slots[i].aliases = NULL;
        }
        model_slots[i].num_aliases = 0;
        model_slots[i].cap_aliases = 0;
        model_slots[i].attempted = false;
        memset(&model_slots[i].init_cmds, 0, sizeof(model_slots[i].init_cmds));
        memset(&model_slots[i].frame_cmd_scratch, 0, sizeof(model_slots[i].frame_cmd_scratch));
    }
}

static void sin_slot_add_alias(sin_model_slot_t *slot, const char *alias, const char *target, float weight)
{
    if (!slot || !alias || !alias[0] || !target || !target[0])
        return;
    if (weight <= 0.0f)
        weight = 1.0f;

    if (slot->num_aliases >= slot->cap_aliases) {
        int new_cap = slot->cap_aliases ? slot->cap_aliases * 2 : 16;
        sin_alias_entry_t *grown = Z_Malloc((size_t)new_cap * sizeof(*grown));
        if (slot->aliases && slot->num_aliases > 0)
            memcpy(grown, slot->aliases, (size_t)slot->num_aliases * sizeof(*grown));
        Z_Free(slot->aliases);
        slot->aliases = grown;
        slot->cap_aliases = new_cap;
    }

    sin_alias_entry_t *e = &slot->aliases[slot->num_aliases++];
    Q_strlcpy(e->alias, alias, sizeof(e->alias));
    Q_strlcpy(e->target, target, sizeof(e->target));
    e->weight = weight;
}

static void sin_populate_slot_from_baked(sin_model_slot_t *slot)
{
    if (!slot || !slot->baked)
        return;

    const sin_baked_model_t *m = slot->baked;
    slot->init_cmds.num_cmds = 0;
    for (int i = 0; i < m->num_cmds && slot->init_cmds.num_cmds < SIN_MDL_CMD_MAX_CMDS; i++) {
        const sin_baked_cmd_t *c = &m->cmds[i];
        if (c->anim_index != -1 || !c->is_server)
            continue;
        sin_sinmdl_singlecmd_t *dst = &slot->init_cmds.cmds[slot->init_cmds.num_cmds++];
        dst->num_args = min(c->num_args, SIN_MDL_CMD_MAX_ARGS);
        for (int a = 0; a < dst->num_args; a++)
            dst->args[a] = c->args[a];
    }

    for (int i = 0; i < m->num_aliases; i++) {
        if (m->aliases[i].is_server)
            sin_slot_add_alias(slot, m->aliases[i].alias, m->aliases[i].target, m->aliases[i].weight);
    }
}

static sin_model_slot_t *sin_get_model_slot(int modelindex)
{
    if (modelindex <= 0 || modelindex >= SIN_MAX_MODELS)
        return NULL;

    sin_model_slot_t *slot = &model_slots[modelindex];
    if (slot->attempted)
        return slot;

    slot->attempted = true;
    int cs_idx = svs.csr.models + modelindex;
    if (cs_idx < 0 || cs_idx >= svs.csr.end)
        return slot;

    const char *name = sv.configstrings[cs_idx];
    if (!name || !name[0] || name[0] == '*' || name[0] == '#')
        return slot;

    sin_baked_model_t *baked = NULL;
    if (Sin_LoadBakedModel(name, &baked)) {
        slot->baked = baked;
        sin_populate_slot_from_baked(slot);
    }
    return slot;
}

static sin_baked_model_t *sin_get_baked_model(int modelindex)
{
    sin_model_slot_t *slot = sin_get_model_slot(modelindex);
    return slot ? slot->baked : NULL;
}

static int sin_resolve_linear_frame(int modelindex, int anim, int frame)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || m->num_frames <= 0)
        return max(0, frame);

    if (anim >= 0 && anim < m->num_anims) {
        const sin_baked_anim_t *a = &m->anims[anim];
        if (a->num_frames > 0) {
            int f = Q_clip(frame, 0, a->num_frames - 1);
            return Q_clip(a->first_frame + f, 0, m->num_frames - 1);
        }
    }
    return Q_clip(frame, 0, m->num_frames - 1);
}

/* -------------------------------------------------------------------------
 * Map surface table (Surf_NumSurfaces / Surf_Surfaces / CreateSurfaces)
 * ------------------------------------------------------------------------- */

static void sin_free_map_surfaces(void)
{
    if (map_surfaces) {
        Z_Free(map_surfaces);
        map_surfaces = NULL;
    }
    num_map_surfaces = 0;
}

static void sin_build_map_surfaces(void)
{
    sin_free_map_surfaces();

    const bsp_t *bsp = sv.cm.cache;
    if (!bsp || bsp->numtexinfo <= 0)
        return;

    num_map_surfaces = bsp->numtexinfo;
    map_surfaces = Z_Mallocz((size_t)num_map_surfaces * sizeof(*map_surfaces));

    for (int i = 0; i < num_map_surfaces; i++) {
        sin_csurface_t *dst = &map_surfaces[i];
        dst->upload_width  = 64.0f;
        dst->upload_height = 64.0f;
        dst->numframes     = 1;

        if (bsp->is_sin_rbsp && bsp->sin_texinfo) {
            const sin_bsp_texinfo_t *st = &bsp->sin_texinfo[i];
            Q_strlcpy(dst->groupname, st->groupname[0] ? st->groupname : bsp->texinfo[i].name,
                      sizeof(dst->groupname));
            dst->flags        = (int)st->raw_flags;
            dst->trans_mag    = st->trans_mag;
            dst->trans_angle  = st->trans_angle;
            dst->translucence = st->translucence;
            dst->animtime     = st->animtime;
            dst->nonlit       = st->nonlit;
            VectorCopy(st->color, dst->color);
        } else {
            Q_strlcpy(dst->groupname, bsp->texinfo[i].name, sizeof(dst->groupname));
            dst->flags = bsp->texinfo[i].c.flags;
        }

        if (i + 1 < num_map_surfaces)
            dst->next = &map_surfaces[i + 1];
    }
}

static sin_csurface_t *sin_map_trace_surface(const csurface_t *surf)
{
    if (!surf || !map_surfaces || !sv.cm.cache || !sv.cm.cache->texinfo)
        return NULL;

    const byte *base = (const byte *)sv.cm.cache->texinfo;
    const byte *ptr  = (const byte *)surf;
    const byte *end  = base + (size_t)sv.cm.cache->numtexinfo * sizeof(mtexinfo_t);
    if (ptr < base || ptr >= end)
        return NULL;

    size_t idx = (size_t)(ptr - base) / sizeof(mtexinfo_t);
    if ((int)idx >= num_map_surfaces)
        return NULL;
    return &map_surfaces[idx];
}

/* -------------------------------------------------------------------------
 * Staged Write* queue + translation for SiN svc/TE messages
 * ------------------------------------------------------------------------- */

static void clear_staged_ops(void)
{
    for (int i = 0; i < num_staged_ops; i++) {
        if (staged_ops[i].type == SIN_OP_STRING && staged_ops[i].s) {
            Z_Free(staged_ops[i].s);
            staged_ops[i].s = NULL;
        }
    }
    num_staged_ops = 0;
    staged_overflow = false;
}

static sin_write_op_t *push_staged_op(sin_write_op_type_t type)
{
    if (num_staged_ops >= SIN_MAX_WRITE_OPS) {
        staged_overflow = true;
        return NULL;
    }
    sin_write_op_t *op = &staged_ops[num_staged_ops++];
    memset(op, 0, sizeof(*op));
    op->type = type;
    return op;
}

static void wrap_WriteChar(int c)    { sin_write_op_t *op = push_staged_op(SIN_OP_CHAR);  if (op) op->i = c; }
static void wrap_WriteByte(int c)    { sin_write_op_t *op = push_staged_op(SIN_OP_BYTE);  if (op) op->i = c; }
static void wrap_WriteShort(int c)   { sin_write_op_t *op = push_staged_op(SIN_OP_SHORT); if (op) op->i = c; }
static void wrap_WriteLong(int c)    { sin_write_op_t *op = push_staged_op(SIN_OP_LONG);  if (op) op->i = c; }
static void wrap_WriteFloat(float f) { sin_write_op_t *op = push_staged_op(SIN_OP_FLOAT); if (op) op->f = f; }
static void wrap_WriteAngle(float f) { sin_write_op_t *op = push_staged_op(SIN_OP_ANGLE); if (op) op->f = f; }

static void wrap_WriteString(const char *s)
{
    sin_write_op_t *op = push_staged_op(SIN_OP_STRING);
    if (op)
        op->s = Z_CopyString(s ? s : "");
}

static void wrap_WritePosition(vec3_t pos)
{
    sin_write_op_t *op = push_staged_op(SIN_OP_POS);
    if (op) {
        if (pos)
            VectorCopy(pos, op->v);
        else
            VectorClear(op->v);
    }
}

static void wrap_WriteDir(vec3_t dir)
{
    sin_write_op_t *op = push_staged_op(SIN_OP_DIR);
    if (op) {
        if (dir)
            VectorCopy(dir, op->v);
        else
            VectorClear(op->v);
    }
}

static bool flush_staged_ops_to_engine(void)
{
    if (staged_overflow || num_staged_ops <= 0) {
        clear_staged_ops();
        return false;
    }

    if (staged_ops[0].type != SIN_OP_BYTE) {
        clear_staged_ops();
        return false;
    }

    int svc = staged_ops[0].i;

    if (svc == SIN_SVC_MUZZLEFLASH || svc == SIN_SVC_MUZZLEFLASH2) {
        if (num_staged_ops >= 3 && staged_ops[1].type == SIN_OP_SHORT && staged_ops[2].type == SIN_OP_BYTE) {
            int raw_mz = staged_ops[2].i;
            int out_mz = raw_mz;
            if (svc == SIN_SVC_MUZZLEFLASH) {
                /* Remap SiN weapon flash indices that collide with Q2 teleport/nuke/special IDs
                 * (MZ_LOGIN 14..MZ_RESPAWN 16, MZ_NUKE1 25..28) to authentic weapon flash styles. */
                int silenced = raw_mz & MZ_SILENCED;
                int base_mz = raw_mz & ~MZ_SILENCED;
                if (base_mz == MZ_LOGIN || base_mz == MZ_LOGOUT || base_mz == MZ_RESPAWN)
                    base_mz = MZ_MACHINEGUN;
                else if (base_mz >= MZ_NUKE1 && base_mz <= MZ_NUKE8)
                    base_mz = MZ_BFG;
                else if (base_mz > MZ_TRACKER)
                    base_mz = MZ_HYPERBLASTER;
                out_mz = base_mz | silenced;
            }
            game_import.WriteByte(svc == SIN_SVC_MUZZLEFLASH ? svc_muzzleflash : svc_muzzleflash2);
            game_import.WriteShort(staged_ops[1].i);
            game_import.WriteByte(out_mz);
            clear_staged_ops();
            return true;
        }
        clear_staged_ops();
        return false;
    }

    if (svc == SIN_SVC_LAYOUT) {
        if (num_staged_ops >= 2 && staged_ops[1].type == SIN_OP_STRING) {
            game_import.WriteByte(svc_layout);
            game_import.WriteString(staged_ops[1].s ? staged_ops[1].s : "");
            clear_staged_ops();
            return true;
        }
        clear_staged_ops();
        return false;
    }

    if (svc == SIN_SVC_INVENTORY) {
        game_import.WriteByte(svc_inventory);
        for (int i = 1; i < num_staged_ops; i++) {
            if (staged_ops[i].type == SIN_OP_SHORT)
                game_import.WriteShort(staged_ops[i].i);
        }
        clear_staged_ops();
        return true;
    }

    if (svc == SIN_SVC_CONSOLE_COMMAND) {
        /* Drop SiN-specific 3D computer console commands safely on Q2 wire. */
        clear_staged_ops();
        return false;
    }

    if (svc == SIN_SVC_TEMP_ENTITY && num_staged_ops >= 2 && staged_ops[1].type == SIN_OP_BYTE) {
        int te = staged_ops[1].i;
        vec3_t default_up = { 0.0f, 0.0f, 1.0f };

        if (te == SIN_TE_GUNSHOT && num_staged_ops >= 4 &&
            staged_ops[2].type == SIN_OP_POS && staged_ops[3].type == SIN_OP_DIR) {
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_GUNSHOT);
            game_import.WritePosition(staged_ops[2].v);
            game_import.WriteDir(staged_ops[3].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_BULLET_SPRAY && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            const float *dir = (num_staged_ops >= 4 && staged_ops[3].type == SIN_OP_DIR)
                ? staged_ops[3].v : default_up;
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_SHOTGUN);
            game_import.WritePosition(staged_ops[2].v);
            game_import.WriteDir(dir);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_ROCKET_EXPLOSION && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_ROCKET_EXPLOSION);
            game_import.WritePosition(staged_ops[2].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_BOW_EXPLOSION && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_GRENADE_EXPLOSION);
            game_import.WritePosition(staged_ops[2].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_PULSE_EXPLOSION && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_PLASMA_EXPLOSION);
            game_import.WritePosition(staged_ops[2].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_NUKE_EXPLOSION && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_NUKEBLAST);
            game_import.WritePosition(staged_ops[2].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_SCALED_EXPLOSION && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            bool is_big = (num_staged_ops >= 4 && staged_ops[3].type == SIN_OP_BYTE && staged_ops[3].i >= 140);
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(is_big ? TE_EXPLOSION1_BIG : TE_EXPLOSION1);
            game_import.WritePosition(staged_ops[2].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_TELEPORT_EFFECT && num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_TELEPORT_EFFECT);
            game_import.WritePosition(staged_ops[2].v);
            clear_staged_ops();
            return true;
        }
        if ((te == SIN_TE_LASER || te == SIN_TE_BEAM) &&
            num_staged_ops >= 4 &&
            staged_ops[2].type == SIN_OP_POS && staged_ops[3].type == SIN_OP_POS) {
            /* Forward SiN laser/energy beams via TE_DEBUGTRAIL (Protocol 34 pos1+pos2,
             * decoded into styled SiN energy beams in tent.c without BFG-green coloring). */
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_DEBUGTRAIL);
            game_import.WritePosition(staged_ops[2].v);
            game_import.WritePosition(staged_ops[3].v);
            clear_staged_ops();
            return true;
        }
        if (te == SIN_TE_TRACER && num_staged_ops >= 4 &&
            staged_ops[2].type == SIN_OP_POS && staged_ops[3].type == SIN_OP_POS) {
            vec3_t tdir;
            VectorSubtract(staged_ops[3].v, staged_ops[2].v, tdir);
            if (VectorNormalize(tdir) < 0.01f)
                VectorCopy(default_up, tdir);
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_SPARKS);
            game_import.WritePosition(staged_ops[3].v);
            game_import.WriteDir(tdir);
            clear_staged_ops();
            return true;
        }
        if ((te == SIN_TE_FLAMETHROWER || te == SIN_TE_FLAMETHROWERROW ||
             te == SIN_TE_FLAMETHROWERHIT || te == SIN_TE_FLAME ||
             te == SIN_TE_HOVERBOOSTER || te == SIN_TE_BURNWALL ||
             te == SIN_TE_DAMAGE_WALL || te == SIN_TE_DLIGHT ||
             te == SIN_TE_PARTICLES || te == SIN_TE_RANDOM_PARTICLES ||
             te == SIN_TE_SIZED_PARTICLES || te == SIN_TE_RANDOM_SIZED_PARTICLES ||
             te == SIN_TE_PARTICLES_FULL || te == SIN_TE_RANDOM_PARTICLES_FULL ||
             te == SIN_TE_TESSELATE || te == SIN_TE_STRIKE) &&
            num_staged_ops >= 3 && staged_ops[2].type == SIN_OP_POS) {
            int sub = SIN_TE_SPLASH_PARTICLES;
            if (te == SIN_TE_FLAMETHROWER || te == SIN_TE_FLAMETHROWERROW ||
                te == SIN_TE_FLAMETHROWERHIT || te == SIN_TE_FLAME)
                sub = SIN_TE_SPLASH_FLAME;
            else if (te == SIN_TE_HOVERBOOSTER)
                sub = SIN_TE_SPLASH_HOVER;
            else if (te == SIN_TE_BURNWALL)
                sub = SIN_TE_SPLASH_BURNWALL;
            else if (te == SIN_TE_DAMAGE_WALL)
                sub = SIN_TE_SPLASH_DAMAGEWALL;
            else if (te == SIN_TE_DLIGHT)
                sub = SIN_TE_SPLASH_DLIGHT;

            vec3_t dir;
            VectorCopy(default_up, dir);
            for (int oi = 3; oi < num_staged_ops; oi++) {
                if (staged_ops[oi].type == SIN_OP_DIR) {
                    VectorCopy(staged_ops[oi].v, dir);
                    break;
                }
                if (staged_ops[oi].type == SIN_OP_POS && oi == 3) {
                    VectorSubtract(staged_ops[oi].v, staged_ops[2].v, dir);
                    if (VectorNormalize(dir) < 0.01f)
                        VectorCopy(default_up, dir);
                    break;
                }
            }
            game_import.WriteByte(svc_temp_entity);
            game_import.WriteByte(TE_SPLASH);
            game_import.WriteByte(sub);
            game_import.WritePosition(staged_ops[2].v);
            game_import.WriteDir(dir);
            game_import.WriteByte(SIN_TE_SPLASH_MAGIC);
            clear_staged_ops();
            return true;
        }
        /* Discard remaining SiN-only tempmodels cleanly rather than corrupting q2proto. */
        clear_staged_ops();
        return false;
    }

    clear_staged_ops();
    return false;
}

static void wrap_multicast(vec3_t origin, multicast_t to)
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

static void wrap_unicast(sin_edict_t *gent, sin_qboolean_t reliable)
{
    if (!flush_staged_ops_to_engine())
        return;

    edict_t *ent = translate_edict_from_game(gent);
    game_import.unicast(ent, reliable != 0, 0);
}

/* -------------------------------------------------------------------------
 * Print / Error / Sound / Configstring / Precache imports
 * ------------------------------------------------------------------------- */

static void wrap_bprintf(int printlevel, const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (len >= sizeof(msg))
        return;
    game_import.Broadcast_Print(printlevel, msg);
}

static void wrap_dprintf(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (len >= sizeof(msg))
        return;
    game_import.Com_Print(msg);
}

static void wrap_printf(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (len >= sizeof(msg))
        return;
    game_import.Com_Print(msg);
}

static void wrap_cprintf(sin_edict_t *gent, int level, const char *fmt, ...)
{
    edict_t *ent = translate_edict_from_game(gent);
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (len >= sizeof(msg))
        return;
    game_import.Client_Print(ent, level, msg);
}

static void wrap_centerprintf(sin_edict_t *gent, const char *fmt, ...)
{
    edict_t *ent = translate_edict_from_game(gent);
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    size_t len = Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (len >= sizeof(msg))
        return;
    game_import.Center_Print(ent, msg);
}

static char sin_active_temp_file[MAX_OSPATH];
static char sin_active_temp_dir[MAX_OSPATH];

static void sin_cleanup_active_temp_save(void)
{
    if (sin_active_temp_file[0]) {
        os_unlink(sin_active_temp_file);
        sin_active_temp_file[0] = '\0';
    }
    if (sin_active_temp_dir[0]) {
        os_rmdir(sin_active_temp_dir);
        sin_active_temp_dir[0] = '\0';
    }
}

static int sin_clamped_num_edicts(void)
{
    if (!sin_export)
        return 0;
    int max_e = min(sin_export->max_edicts, game_export.max_edicts);
    if (max_e < 0)
        max_e = 0;
    return Q_clip(sin_export->num_edicts, 0, max_e);
}

static q_noreturn void wrap_error(const char *fmt, ...)
{
    char msg[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    clear_staged_ops();
    sin_cleanup_active_temp_save();
    in_read_level = false;
    game_import.Com_Error(msg);
}

static void wrap_sound(sin_edict_t *gent, int channel, int soundindex, float volume,
                       float attenuation, float timeofs, float pitch, float fadetime, int flags)
{
    (void)pitch;
    (void)fadetime;
    (void)flags;

    if (soundindex <= 0 || soundindex >= svs.csr.max_sounds)
        return;

    edict_t *ent = translate_edict_from_game(gent);
    if (!ent)
        return;

    float v = Q_clipf(volume, 0.0f, 1.0f);
    float a = Q_clipf(attenuation, 0.0f, 4.0f);
    float t = Q_clipf(timeofs, 0.0f, 0.255f);
    game_import.sound(ent, (soundchan_t)(channel & 0x1F), soundindex, v, a, t);
}

static void wrap_positioned_sound(vec3_t origin, sin_edict_t *gent, int channel, int soundindex,
                                  float volume, float attenuation, float timeofs, float pitch,
                                  float fadetime, int flags)
{
    (void)pitch;
    (void)fadetime;
    (void)flags;

    if (soundindex <= 0 || soundindex >= svs.csr.max_sounds)
        return;

    edict_t *ent = translate_edict_from_game(gent);
    if (!ent && server_edicts)
        ent = &server_edicts[0];
    if (!ent)
        return;

    float v = Q_clipf(volume, 0.0f, 1.0f);
    float a = Q_clipf(attenuation, 0.0f, 4.0f);
    float t = Q_clipf(timeofs, 0.0f, 0.255f);
    game_import.positioned_sound(origin, ent, (soundchan_t)(channel & 0x1F), soundindex, v, a, t);
}

static void wrap_configstring(int num, const char *str)
{
    const char *val = str ? str : "";
    if (num == SIN_CS_SOUNDTRACK) {
        Q_strlcpy(sin_soundtrack_name, val, sizeof(sin_soundtrack_name));
        sin_last_music_mood = 0;
        sin_last_fallback_mood = 0;
    } else if (num == SIN_CS_CDTRACK && sin_soundtrack_name[0] &&
               (!val[0] || !strcmp(val, "0"))) {
        /* Do not let an empty/zero CD track overwrite an active SiN .mus soundtrack. */
        return;
    }

    int mapped = Sin_RemapConfigstring(num, &svs.csr);
    if (mapped < 0)
        return;
    game_import.configstring(mapped, val);
}

static int wrap_modelindex(const char *name)
{
    if (!name || !name[0])
        return 0;

    int idx = game_import.modelindex(name);
    if (idx > 0 && idx < SIN_MAX_MODELS)
        (void)sin_get_model_slot(idx);
    return idx;
}

static int wrap_soundindex(const char *name)
{
    if (!name || !name[0])
        return 0;
    return game_import.soundindex(name);
}

static int wrap_imageindex(const char *name)
{
    if (!name || !name[0])
        return 0;
    return game_import.imageindex(name);
}

static int wrap_itemindex(const char *name)
{
    if (!name || !name[0])
        return 0;

    int start = svs.csr.items;
    for (int i = 1; i < SIN_MAX_ITEMS; i++) {
        const char *existing = sv.configstrings[start + i];
        if (!existing[0]) {
            game_import.configstring(start + i, name);
            return i;
        }
        if (!strcmp(existing, name))
            return i;
    }
    return 0;
}

static void wrap_setmodel(sin_edict_t *gent, const char *name)
{
    if (!gent || !name || !sin_export)
        return;

    game_export.num_edicts = Q_clip(sin_export->num_edicts, 0, sin_export->max_edicts);
    edict_t *sent = translate_edict_from_game(gent);
    if (!sent)
        return;
    int ent_idx = NUM_FOR_SIN_EDICT(gent);
    sync_single_edict_game_to_server(ent_idx);

    int midx = wrap_modelindex(name);
    sent->s.modelindex = midx;
    if (name[0] == '*') {
        const mmodel_t *mod = CM_InlineModel(&sv.cm, name);
        if (mod) {
            VectorCopy(mod->mins, sent->mins);
            VectorCopy(mod->maxs, sent->maxs);
            game_import.linkentity(sent);
        }
    }

    sync_single_edict_server_to_game(ent_idx);
    gent->s.modelindex = midx;

    const sin_baked_model_t *baked = sin_get_baked_model(midx);
    if (baked) {
        float sc = (gent->s.scale > 0.0f) ? gent->s.scale : 1.0f;
        VectorScale(baked->mins, sc, gent->fullmins);
        VectorScale(baked->maxs, sc, gent->fullmaxs);
        gent->fullradius = baked->radius * sc;
        VectorAvg(gent->fullmins, gent->fullmaxs, gent->centroid);
    }
}

/* -------------------------------------------------------------------------
 * Collision: trace & fulltrace (with Moller-Trumbore triangle hit-location)
 * ------------------------------------------------------------------------- */

static void server_trace_to_sin(sin_trace_t *out, const trace_t *in, const vec3_t start, const vec3_t end)
{
    memset(out, 0, sizeof(*out));
    out->allsolid   = in->allsolid ? 1 : 0;
    out->startsolid = in->startsolid ? 1 : 0;
    out->fraction   = in->fraction;
    VectorCopy(in->endpos, out->endpos);
    VectorCopy(in->plane.normal, out->plane.normal);
    out->plane.dist     = in->plane.dist;
    out->plane.type     = in->plane.type;
    out->plane.signbits = in->plane.signbits;
    out->surface    = sin_map_trace_surface(in->surface);
    out->contents   = (int)in->contents;
    out->ent        = translate_edict_to_game(in->ent);

    if (start && end) {
        VectorSubtract(end, start, out->dir);
        VectorNormalize(out->dir);
    }
}

static q_gameabi sin_trace_t wrap_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                                        sin_edict_t *passedict, int contentmask)
{
    trace_t str = game_import.trace(start, mins, maxs, end,
                                    translate_edict_from_game(passedict),
                                    (contents_t)contentmask);
    sin_trace_t tr;
    server_trace_to_sin(&tr, &str, start, end);
    return tr;
}

static bool sin_ray_triangle_intersect(const vec3_t orig, const vec3_t dir, float max_t,
                                       const vec3_t v0, const vec3_t v1, const vec3_t v2,
                                       float *out_t, vec3_t out_normal)
{
    vec3_t e1, e2, pvec, tvec, qvec;
    VectorSubtract(v1, v0, e1);
    VectorSubtract(v2, v0, e2);
    CrossProduct(dir, e2, pvec);
    float det = DotProduct(e1, pvec);
    if (fabsf(det) < 1e-6f)
        return false;

    float inv_det = 1.0f / det;
    VectorSubtract(orig, v0, tvec);
    float u = DotProduct(tvec, pvec) * inv_det;
    if (u < 0.0f || u > 1.0f)
        return false;

    CrossProduct(tvec, e1, qvec);
    float v = DotProduct(dir, qvec) * inv_det;
    if (v < 0.0f || u + v > 1.0f)
        return false;

    float t = DotProduct(e2, qvec) * inv_det;
    if (t < 0.0f || t > max_t)
        return false;

    *out_t = t;
    CrossProduct(e1, e2, out_normal);
    VectorNormalize(out_normal);
    return true;
}

static vec3_t *sin_fulltrace_verts;
static int sin_fulltrace_verts_cap;

static bool sin_ray_aabb_intersect(const vec3_t orig, const vec3_t dir, float max_t,
                                   const vec3_t mins, const vec3_t maxs)
{
    float tmin = 0.0f;
    float tmax = max_t;
    for (int i = 0; i < 3; i++) {
        if (fabsf(dir[i]) < 1e-8f) {
            if (orig[i] < mins[i] || orig[i] > maxs[i])
                return false;
        } else {
            float inv_d = 1.0f / dir[i];
            float t1 = (mins[i] - orig[i]) * inv_d;
            float t2 = (maxs[i] - orig[i]) * inv_d;
            if (t1 > t2) {
                float tmp = t1;
                t1 = t2;
                t2 = tmp;
            }
            if (t1 > tmin)
                tmin = t1;
            if (t2 < tmax)
                tmax = t2;
            if (tmin > tmax)
                return false;
        }
    }
    return true;
}

static q_gameabi sin_trace_t wrap_fulltrace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                                            float radius, sin_edict_t *passedict, int contentmask)
{
    (void)radius;
    sin_trace_t best = wrap_trace(start, mins, maxs, end, passedict, contentmask);

    if (!sin_export || !start || !end)
        return best;

    vec3_t ray_vec;
    VectorSubtract(end, start, ray_vec);
    float ray_len = VectorLength(ray_vec);
    if (ray_len < 1e-4f)
        return best;

    vec3_t ray_dir;
    VectorScale(ray_vec, 1.0f / ray_len, ray_dir);

    if (!(contentmask & (CONTENTS_SOLID | CONTENTS_MONSTER | CONTENTS_DEADMONSTER)))
        return best;

    float best_t = best.fraction * ray_len;
    const sin_baked_model_t *hit_baked = (best.ent && best.ent != SIN_EDICT_NUM(0) &&
                                          best.ent->solid != SIN_SOLID_BSP &&
                                          best.ent->s.modelindex > 0)
        ? sin_get_baked_model(best.ent->s.modelindex)
        : NULL;
    if (hit_baked && hit_baked->num_groups > 0 && hit_baked->num_frames > 0 && hit_baked->num_xyz > 0) {
        /* Allow triangle refinement on a baked-mesh entity hit by the coarse
         * bbox trace, while clamping max distance to worldspawn and any
         * SOLID_BSP brush entities (doors, glass, movers) so rays never pass
         * through solid geometry behind the coarse bbox — and replace `best`
         * with the winning world/BSP geometry trace so rays that miss every
         * triangle in the coarse AABB corner never return a phantom bbox hit
         * with damage_multiplier == 0.0f. */
        const vec_t *tmins = mins ? mins : vec3_origin;
        const vec_t *tmaxs = maxs ? maxs : vec3_origin;
        trace_t geom_tr;
        memset(&geom_tr, 0, sizeof(geom_tr));
        geom_tr.fraction = 1.0f;
        VectorCopy(end, geom_tr.endpos);
        if (sv.cm.cache && sv.cm.cache->nodes) {
            CM_BoxTrace(&geom_tr, start, end, tmins, tmaxs,
                        sv.cm.cache->nodes, contentmask, svs.csr.extended);
            if (geom_tr.fraction < 1.0f && server_edicts)
                geom_tr.ent = &server_edicts[0];
        }

        vec3_t ray_mins, ray_maxs;
        for (int a = 0; a < 3; a++) {
            ray_mins[a] = min(start[a], end[a]) + tmins[a] - 1.0f;
            ray_maxs[a] = max(start[a], end[a]) + tmaxs[a] + 1.0f;
        }
        edict_t *bsp_list[256];
        size_t bsp_count = SV_AreaEdicts(ray_mins, ray_maxs, bsp_list,
                                         q_countof(bsp_list), AREA_SOLID,
                                         NULL, NULL);
        edict_t *pass_sv = translate_edict_from_game(passedict);
        for (size_t bi = 0; bi < bsp_count; bi++) {
            edict_t *be = bsp_list[bi];
            if (!be || be->solid != SOLID_BSP)
                continue;
            if (pass_sv && (be == pass_sv || be->owner == pass_sv || pass_sv->owner == be))
                continue;
            trace_t btr = game_import.clip(be, start, tmins, tmaxs, end, contentmask);
            if (btr.fraction < geom_tr.fraction) {
                if (!btr.ent)
                    btr.ent = be;
                geom_tr = btr;
            }
        }

        server_trace_to_sin(&best, &geom_tr, start, end);
        best_t = geom_tr.fraction * ray_len;
    }

    int count = sin_clamped_num_edicts();
    for (int i = 1; i < count; i++) {
        sin_edict_t *ent = SIN_EDICT_NUM(i);
        if (!ent->inuse || (passedict && (ent == passedict || ent->owner == passedict || passedict->owner == ent)))
            continue;
        if ((ent->svflags & SIN_SVF_DEADMONSTER) && !(contentmask & CONTENTS_DEADMONSTER))
            continue;
        if (ent->solid != SIN_SOLID_BBOX && !(ent->svflags & SIN_SVF_SHOOTABLE))
            continue;
        if (ent->s.modelindex <= 0)
            continue;

        const sin_baked_model_t *m = sin_get_baked_model(ent->s.modelindex);
        if (!m || m->num_groups <= 0 || m->num_frames <= 0 || m->num_xyz <= 0)
            continue;

        /* Quick bounding sphere rejection around entity origin */
        float sc = (ent->s.scale > 0.0f) ? ent->s.scale : 1.0f;
        float r = (ent->fullradius > 0.0f ? ent->fullradius : m->radius * sc) + 16.0f;
        vec3_t center, oc;
        VectorAdd(ent->s.origin, ent->centroid, center);
        VectorSubtract(center, start, oc);
        float proj = DotProduct(oc, ray_dir);
        if (proj < -r || proj > best_t + r)
            continue;
        float dist2 = DotProduct(oc, oc) - proj * proj;
        if (dist2 > r * r)
            continue;

        /* Transform ray into entity local space */
        vec3_t axis[3];
        AnglesToAxis(ent->s.angles, axis);
        vec3_t rel_start, local_orig, local_dir;
        VectorSubtract(start, ent->s.origin, rel_start);
        local_orig[0] = DotProduct(rel_start, axis[0]);
        local_orig[1] = DotProduct(rel_start, axis[1]);
        local_orig[2] = DotProduct(rel_start, axis[2]);
        local_dir[0]  = DotProduct(ray_dir, axis[0]);
        local_dir[1]  = DotProduct(ray_dir, axis[1]);
        local_dir[2]  = DotProduct(ray_dir, axis[2]);

        int frame_idx = sin_resolve_linear_frame(ent->s.modelindex, ent->s.anim, ent->s.frame);
        if (frame_idx < 0 || frame_idx >= m->num_frames)
            frame_idx = 0;
        const sin_baked_frame_t *fr = &m->frames[frame_idx];
        if (!fr->packed_verts)
            continue;

        /* Reject against scaled entity-local AABB before unpacking vertices.
         * fr->mins / fr->maxs already incorporate m->scale and m->origin from
         * sin_append_sam_frames(), so apply only entity scale sc here. */
        float total_scale = m->scale * sc;
        vec3_t lmins, lmaxs;
        for (int a = 0; a < 3; a++) {
            float lo = fr->mins[a] * sc;
            float hi = fr->maxs[a] * sc;
            lmins[a] = min(lo, hi) - 1.0f;
            lmaxs[a] = max(lo, hi) + 1.0f;
        }
        if (!sin_ray_aabb_intersect(local_orig, local_dir, best_t, lmins, lmaxs))
            continue;

        /* Unpack each frame vertex once instead of 3x per triangle */
        if (m->num_xyz > sin_fulltrace_verts_cap) {
            Z_Free(sin_fulltrace_verts);
            sin_fulltrace_verts = Z_Malloc((size_t)m->num_xyz * sizeof(vec3_t));
            sin_fulltrace_verts_cap = m->num_xyz;
        }
        vec3_t eff_scale, eff_trans;
        for (int a = 0; a < 3; a++) {
            eff_scale[a] = fr->scale[a] * total_scale;
            eff_trans[a] = (fr->translate[a] * m->scale + m->origin[a]) * sc;
        }
        for (int vi = 0; vi < m->num_xyz; vi++) {
            const byte *pv = fr->packed_verts + (size_t)vi * 4u;
            sin_fulltrace_verts[vi][0] = (float)pv[0] * eff_scale[0] + eff_trans[0];
            sin_fulltrace_verts[vi][1] = (float)pv[1] * eff_scale[1] + eff_trans[1];
            sin_fulltrace_verts[vi][2] = (float)pv[2] * eff_scale[2] + eff_trans[2];
        }

        for (int g = 0; g < m->num_groups; g++) {
            const sin_baked_mesh_t *gm = &m->groups[g];
            if (!gm->raw_tris_xyz)
                continue;

            for (int t = 0; t < gm->num_tris; t++) {
                uint16_t i0 = gm->raw_tris_xyz[t * 3 + 0];
                uint16_t i1 = gm->raw_tris_xyz[t * 3 + 1];
                uint16_t i2 = gm->raw_tris_xyz[t * 3 + 2];
                if (i0 >= (uint16_t)m->num_xyz || i1 >= (uint16_t)m->num_xyz || i2 >= (uint16_t)m->num_xyz)
                    continue;
                vec3_t hit_n;
                float hit_t = 0.0f;
                if (sin_ray_triangle_intersect(local_orig, local_dir, best_t,
                                               sin_fulltrace_verts[i0],
                                               sin_fulltrace_verts[i1],
                                               sin_fulltrace_verts[i2],
                                               &hit_t, hit_n)) {
                    best_t = hit_t;
                    best.fraction = Q_clipf(hit_t / ray_len, 0.0f, 1.0f);
                    VectorMA(start, hit_t, ray_dir, best.endpos);
                    best.ent = ent;
                    best.contents = CONTENTS_SOLID;

                    vec3_t world_n;
                    world_n[0] = hit_n[0] * axis[0][0] + hit_n[1] * axis[1][0] + hit_n[2] * axis[2][0];
                    world_n[1] = hit_n[0] * axis[0][1] + hit_n[1] * axis[1][1] + hit_n[2] * axis[2][1];
                    world_n[2] = hit_n[0] * axis[0][2] + hit_n[1] * axis[1][2] + hit_n[2] * axis[2][2];
                    VectorNormalize(world_n);
                    VectorCopy(world_n, best.plane.normal);
                    best.plane.dist = DotProduct(best.endpos, world_n);

                    best.intersect.valid             = 1;
                    best.intersect.group             = g;
                    best.intersect.parentgroup       = g;
                    best.intersect.tri_num           = t;
                    VectorCopy(best.endpos, best.intersect.position);
                    VectorCopy(world_n, best.intersect.normal);
                    best.intersect.damage_multiplier = gm->damage_multiplier;
                }
            }
        }
    }

    return best;
}

static int wrap_pointcontents(vec3_t point)
{
    return (int)game_import.pointcontents(point);
}

static sin_qboolean_t wrap_inPVS(vec3_t p1, vec3_t p2)
{
    return game_import.inPVS(p1, p2, true) ? 1 : 0;
}

static sin_qboolean_t wrap_inPHS(vec3_t p1, vec3_t p2)
{
    return game_import.inPHS(p1, p2, true) ? 1 : 0;
}

static void wrap_SetAreaPortalState(int portalnum, sin_qboolean_t open)
{
    game_import.SetAreaPortalState(portalnum, open != 0);
}

static sin_qboolean_t wrap_AreasConnected(int area1, int area2)
{
    return game_import.AreasConnected(area1, area2) ? 1 : 0;
}

static void wrap_linkentity(sin_edict_t *ent)
{
    if (!ent || !sin_export)
        return;
    game_export.num_edicts = Q_clip(sin_export->num_edicts, 0, sin_export->max_edicts);
    edict_t *sent = translate_edict_from_game(ent);
    if (!sent)
        return;
    int ent_idx = NUM_FOR_SIN_EDICT(ent);
    sync_single_edict_game_to_server(ent_idx);
    game_import.linkentity(sent);
    sync_single_edict_server_to_game(ent_idx);
}

static void wrap_unlinkentity(sin_edict_t *ent)
{
    if (!ent || !sin_export)
        return;
    edict_t *sent = translate_edict_from_game(ent);
    if (!sent)
        return;
    int ent_idx = NUM_FOR_SIN_EDICT(ent);
    sync_single_edict_game_to_server(ent_idx);
    game_import.unlinkentity(sent);
    sync_single_edict_server_to_game(ent_idx);
}

static int wrap_BoxEdicts(vec3_t mins, vec3_t maxs, sin_edict_t **glist, int maxcount, int areatype)
{
    if (maxcount <= 0 || !glist)
        return 0;
    size_t cap = (size_t)maxcount;
    if (sin_export && sin_export->max_edicts > 0 && cap > (size_t)sin_export->max_edicts)
        cap = (size_t)sin_export->max_edicts;
    if (cap > MAX_EDICTS)
        cap = MAX_EDICTS;

    edict_t *stack_list[256];
    edict_t **list = (cap <= q_countof(stack_list)) ? stack_list : Z_Malloc(cap * sizeof(edict_t *));
    size_t num = game_import.BoxEdicts(mins, maxs, list, cap, areatype, NULL, NULL);
    size_t count = min(num, cap);
    for (size_t i = 0; i < count; i++)
        glist[i] = translate_edict_to_game(list[i]);
    if (list != stack_list)
        Z_Free(list);
    return (int)count;
}

static void wrap_Pmove(sin_pmove_t *pmove)
{
    Sin_Pmove(pmove);
}

/* -------------------------------------------------------------------------
 * Memory, commands, filesystem, sound length
 * ------------------------------------------------------------------------- */

static void *wrap_TagMalloc(int size, int tag)
{
    if (size < 0)
        size = 0;
    return game_import.TagMalloc((size_t)size, tag);
}

static void wrap_TagFree(void *block)
{
    game_import.TagFree(block);
}

static void wrap_FreeTags(int tag)
{
    game_import.FreeTags(tag);
}

static int wrap_argc(void)
{
    return game_import.argc();
}

static const char *wrap_argv(int n)
{
    return game_import.argv(n);
}

static const char *wrap_args(void)
{
    return game_import.args();
}

static void wrap_AddCommandString(const char *text)
{
    game_import.AddCommandString(text);
}

static void wrap_DebugGraph(float value, int color)
{
    game_import.DebugGraph(value, color);
}

static int wrap_LoadFile(const char *path, void **buffer, int tag)
{
    if (buffer)
        *buffer = NULL;
    if (!path || !path[0])
        return -1;

    void *raw = NULL;
    int len = FS_LoadFile(path, buffer ? &raw : NULL);
    if (len < 0)
        return -1;

    if (buffer) {
        void *copy = game_import.TagMalloc((size_t)len + 1u, tag);
        if (len > 0 && raw)
            memcpy(copy, raw, (size_t)len);
        ((byte *)copy)[len] = 0;
        if (raw)
            FS_FreeFile(raw);
        *buffer = copy;
    }
    return len;
}

static const char *wrap_GameDir(void)
{
    return fs_gamedir;
}

static const char *wrap_PlayerDir(void)
{
    Q_strlcpy(sin_player_dir_buf, fs_gamedir, sizeof(sin_player_dir_buf));
    return sin_player_dir_buf;
}

static void wrap_CreatePath(const char *path)
{
    if (!path || !path[0])
        return;
    char buf[MAX_OSPATH];
    Q_strlcpy(buf, path, sizeof(buf));
    FS_CreatePath(buf);
}

#define SIN_SNDLEN_CACHE_SIZE 512u /* power of two */
typedef struct {
    char  path[MAX_QPATH];
    float duration;
    bool  used;
} sin_sndlen_cache_entry_t;

static sin_sndlen_cache_entry_t sin_sndlen_cache[SIN_SNDLEN_CACHE_SIZE];
static uint64_t                 sin_sndlen_cache_fs_gen;

static uint32_t sin_sndlen_hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c + ('a' - 'A'));
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

static float sin_read_wav_duration_stream(qhandle_t f, int64_t file_len)
{
    /* Fast path: read the leading 512 bytes (covers RIFF + fmt + data header on
     * almost all retail WAV files without touching the PCM sample payload). */
    byte hdr[512];
    int64_t to_read = (file_len < (int64_t)sizeof(hdr)) ? file_len : (int64_t)sizeof(hdr);
    if (to_read < 44)
        return 0.0f;
    if (FS_Read(hdr, (size_t)to_read, f) != (int)to_read)
        return 0.0f;
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0)
        return 0.0f;

    uint32_t byte_rate = 0;
    uint32_t data_size = 0;
    int64_t pos = 12;

    while (pos + 8 <= file_len) {
        byte chdr[8];
        if (pos + 8 <= to_read) {
            memcpy(chdr, hdr + pos, 8);
        } else {
            if (FS_Seek(f, pos, SEEK_SET) != Q_ERR_SUCCESS)
                break;
            if (FS_Read(chdr, 8, f) != 8)
                break;
        }
        uint32_t csz = RL32(chdr + 4);
        int64_t rem = file_len - (pos + 8);
        if ((int64_t)csz > rem)
            break;

        if (!memcmp(chdr, "fmt ", 4) && csz >= 16) {
            byte fmt_body[16];
            if (pos + 24 <= to_read) {
                memcpy(fmt_body, hdr + pos + 8, 16);
                byte_rate = RL32(fmt_body + 8);
            } else {
                if (FS_Seek(f, pos + 8, SEEK_SET) != Q_ERR_SUCCESS)
                    break;
                if (FS_Read(fmt_body, 16, f) != 16)
                    break;
                byte_rate = RL32(fmt_body + 8);
            }
        } else if (!memcmp(chdr, "data", 4)) {
            data_size = csz;
        }

        if (byte_rate > 0 && data_size > 0)
            return (float)data_size / (float)byte_rate;

        int64_t step = (int64_t)csz + (int64_t)(csz & 1u);
        if (step > rem)
            break;
        pos += 8 + step;
    }

    return (byte_rate > 0 && data_size > 0) ? ((float)data_size / (float)byte_rate) : 0.0f;
}

static float wrap_SoundLength(const char *path)
{
    if (!path || !path[0])
        return 0.0f;

    uint64_t fs_gen = FS_GetGeneration();
    if (sin_sndlen_cache_fs_gen != fs_gen) {
        memset(sin_sndlen_cache, 0, sizeof(sin_sndlen_cache));
        sin_sndlen_cache_fs_gen = fs_gen;
    }

    const uint32_t mask = SIN_SNDLEN_CACHE_SIZE - 1u;
    uint32_t slot = sin_sndlen_hash(path) & mask;
    uint32_t free_slot = UINT32_MAX;
    for (uint32_t probe = 0; probe < SIN_SNDLEN_CACHE_SIZE; probe++) {
        uint32_t idx = (slot + probe) & mask;
        if (!sin_sndlen_cache[idx].used) {
            free_slot = idx;
            break;
        }
        if (!Q_stricmp(sin_sndlen_cache[idx].path, path)) {
            return sin_sndlen_cache[idx].duration;
        }
    }

    qhandle_t f = 0;
    int64_t len = FS_OpenFile(path, &f, FS_MODE_READ);
    if (len < 44 || !f) {
        if (f) {
            FS_CloseFile(f);
            f = 0;
        }
        char full[MAX_QPATH];
        if (Q_snprintf(full, sizeof(full), "sound/%s", path) < sizeof(full))
            len = FS_OpenFile(full, &f, FS_MODE_READ);
    }

    float duration = 0.0f;
    if (len >= 44 && f) {
        duration = sin_read_wav_duration_stream(f, len);
    }
    if (f) {
        FS_CloseFile(f);
    }

    if (free_slot != UINT32_MAX) {
        Q_strlcpy(sin_sndlen_cache[free_slot].path, path, sizeof(sin_sndlen_cache[free_slot].path));
        sin_sndlen_cache[free_slot].duration = duration;
        sin_sndlen_cache[free_slot].used = true;
    }

    return duration;
}

/* -------------------------------------------------------------------------
 * 23 Model, Animation, Frame, Skin, Group, and Bone queries
 * ------------------------------------------------------------------------- */

static sin_qboolean_t wrap_IsModel(int index)
{
    return sin_get_baked_model(index) != NULL ? 1 : 0;
}

static int wrap_NumAnims(int modelindex)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    return m ? m->num_anims : 0;
}

static int wrap_NumSkins(int modelindex)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    return m ? m->num_skins : 0;
}

static int wrap_NumGroups(int modelindex)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    return m ? m->num_groups : 0;
}

static sin_sinmdl_cmd_t *wrap_InitCommands(int modelindex)
{
    sin_model_slot_t *slot = sin_get_model_slot(modelindex);
    if (!slot || !slot->baked || slot->init_cmds.num_cmds <= 0)
        return NULL;
    return &slot->init_cmds;
}

static void wrap_CalculateBounds(int modelindex, float scale, vec3_t mins, vec3_t maxs)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m) {
        if (mins) VectorSet(mins, -16.0f, -16.0f, 0.0f);
        if (maxs) VectorSet(maxs,  16.0f,  16.0f, 32.0f);
        return;
    }
    float sc = (scale > 0.0f) ? scale : 1.0f;
    if (mins) VectorScale(m->mins, sc, mins);
    if (maxs) VectorScale(m->maxs, sc, maxs);
}

static const char *wrap_Anim_NameForNum(int modelindex, int animnum)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || animnum < 0 || animnum >= m->num_anims)
        return NULL;
    return m->anims[animnum].name;
}

static int wrap_Anim_NumForName(int modelindex, const char *name)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || !name || !name[0])
        return -1;
    for (int i = 0; i < m->num_anims; i++) {
        if (!Q_stricmp(m->anims[i].name, name))
            return i;
    }
    return -1;
}

static int wrap_Anim_Random(int modelindex, const char *name)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || !name || !name[0])
        return -1;

    size_t nlen = strlen(name);
    int matches[SIN_MAX_MODEL_ANIMS];
    int count = 0;
    for (int i = 0; i < m->num_anims && count < SIN_MAX_MODEL_ANIMS; i++) {
        if (!Q_strncasecmp(m->anims[i].name, name, nlen)) {
            char next = m->anims[i].name[nlen];
            if (next == '\0' || isdigit((unsigned char)next) || next == '_')
                matches[count++] = i;
        }
    }
    if (count == 0)
        return wrap_Anim_NumForName(modelindex, name);

    int pick = (int)(sin_frand() * (float)count);
    if (pick >= count)
        pick = count - 1;
    return matches[pick];
}

static int wrap_Anim_NumFrames(int modelindex, int animnum)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || animnum < 0 || animnum >= m->num_anims)
        return 0;
    return m->anims[animnum].num_frames;
}

static float wrap_Anim_Time(int modelindex, int animnum)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || animnum < 0 || animnum >= m->num_anims)
        return 0.0f;
    return m->anims[animnum].total_time;
}

static void wrap_Anim_Delta(int modelindex, int animnum, vec3_t delta)
{
    if (!delta)
        return;
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || animnum < 0 || animnum >= m->num_anims) {
        VectorClear(delta);
        return;
    }
    VectorCopy(m->anims[animnum].delta, delta);
}

static sin_sinmdl_cmd_t *wrap_Frame_Commands(int modelindex, int animnum, int framenum)
{
    sin_model_slot_t *slot = sin_get_model_slot(modelindex);
    if (!slot || !slot->baked)
        return NULL;

    const sin_baked_model_t *m = slot->baked;
    if (animnum < 0 || animnum >= m->num_anims)
        return NULL;

    slot->frame_cmd_scratch.num_cmds = 0;
    for (int i = 0; i < m->num_cmds && slot->frame_cmd_scratch.num_cmds < SIN_MDL_CMD_MAX_CMDS; i++) {
        const sin_baked_cmd_t *c = &m->cmds[i];
        if (!c->is_server || c->anim_index != animnum)
            continue;
        if (c->frame_index != -1 && c->frame_index != framenum)
            continue;

        sin_sinmdl_singlecmd_t *dst = &slot->frame_cmd_scratch.cmds[slot->frame_cmd_scratch.num_cmds++];
        dst->num_args = min(c->num_args, SIN_MDL_CMD_MAX_ARGS);
        for (int a = 0; a < dst->num_args; a++)
            dst->args[a] = c->args[a];
    }

    return (slot->frame_cmd_scratch.num_cmds > 0) ? &slot->frame_cmd_scratch : NULL;
}

static void wrap_Frame_Delta(int modelindex, int animnum, int framenum, vec3_t delta)
{
    if (!delta)
        return;
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || animnum < 0 || animnum >= m->num_anims) {
        VectorClear(delta);
        return;
    }
    const sin_baked_anim_t *a = &m->anims[animnum];
    if (framenum < 0 || framenum >= a->num_frames) {
        VectorClear(delta);
        return;
    }
    int idx = a->first_frame + framenum;
    if (idx < 0 || idx >= m->num_frames) {
        VectorClear(delta);
        return;
    }
    VectorCopy(m->frames[idx].delta, delta);
}

static float wrap_Frame_Time(int modelindex, int animnum, int framenum)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || animnum < 0 || animnum >= m->num_anims)
        return SIN_FRAMETIME;
    const sin_baked_anim_t *a = &m->anims[animnum];
    if (framenum < 0 || framenum >= a->num_frames)
        return SIN_FRAMETIME;
    int idx = a->first_frame + framenum;
    if (idx < 0 || idx >= m->num_frames)
        return SIN_FRAMETIME;
    return m->frames[idx].time;
}

static const char *wrap_Skin_NameForNum(int modelindex, int skinnum)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || skinnum < 0 || skinnum >= m->num_skins)
        return NULL;
    return m->skins[skinnum].name;
}

static int wrap_Skin_NumForName(int modelindex, const char *name)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || !name || !name[0])
        return -1;
    for (int i = 0; i < m->num_skins; i++) {
        if (!Q_stricmp(m->skins[i].name, name))
            return i;
    }
    return -1;
}

static int wrap_Group_NameToNum(int modelindex, const char *name)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || !name || !name[0])
        return -1;
    for (int i = 0; i < m->num_groups; i++) {
        if (!Q_stricmp(m->groups[i].group_name, name))
            return i;
    }
    return -1;
}

static const char *wrap_Group_NumToName(int modelindex, int num)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || num < 0 || num >= m->num_groups)
        return NULL;
    return m->groups[num].group_name;
}

static float wrap_Group_DamageMultiplier(int modelindex, int num)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || num < 0 || num >= m->num_groups)
        return 1.0f;
    return m->groups[num].damage_multiplier;
}

static int wrap_Group_Flags(int modelindex, int num)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || num < 0 || num >= m->num_groups)
        return 0;
    return m->groups[num].group_flags;
}

static sin_qboolean_t wrap_GetBoneInfo(int modelindex, const char *bonename,
                                       int *groupindex, int *tri_num, vec3_t orientation)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || !bonename || !bonename[0])
        return 0;

    for (int i = 0; i < m->num_bones; i++) {
        if (!Q_stricmp(m->bones[i].name, bonename)) {
            if (groupindex)  *groupindex = m->bones[i].group_index;
            if (tri_num)     *tri_num    = m->bones[i].tri_num;
            if (orientation) VectorCopy(m->bones[i].orientation, orientation);
            return 1;
        }
    }
    return 0;
}

static const char *wrap_GetBoneGroupName(int modelindex, const char *bonename)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m || !bonename || !bonename[0])
        return NULL;

    for (int i = 0; i < m->num_bones; i++) {
        if (!Q_stricmp(m->bones[i].name, bonename))
            return m->bones[i].group_name;
    }
    return NULL;
}

static sin_qboolean_t wrap_GetBoneTransform(int modelindex, int groupindex, int tri_num,
                                            vec3_t orientation, int anim, int frame,
                                            float scale, vec3_t trans[3], vec3_t pos)
{
    const sin_baked_model_t *m = sin_get_baked_model(modelindex);
    if (!m)
        return 0;
    return Sin_ComputeBoneTransform(m, groupindex, tri_num, orientation,
                                    anim, frame, scale, trans, pos) ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * Per-model and global weighted-random alias systems
 * ------------------------------------------------------------------------- */

static const char *sin_alias_find_random_list(const sin_alias_entry_t *entries, int count, const char *alias)
{
    if (!entries || count <= 0 || !alias || !alias[0])
        return NULL;

    float total_weight = 0.0f;
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp(entries[i].alias, alias))
            total_weight += (entries[i].weight > 0.0f) ? entries[i].weight : 1.0f;
    }
    if (total_weight <= 0.0f)
        return NULL;

    float r = sin_frand() * total_weight;
    const char *last = NULL;
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp(entries[i].alias, alias)) {
            float w = (entries[i].weight > 0.0f) ? entries[i].weight : 1.0f;
            last = entries[i].target;
            if (r < w)
                return last;
            r -= w;
        }
    }
    return last;
}

static sin_qboolean_t wrap_Alias_Add(int modelindex, const char *alias, const char *name, float weight)
{
    sin_model_slot_t *slot = sin_get_model_slot(modelindex);
    if (!slot || !alias || !alias[0] || !name || !name[0])
        return 0;
    sin_slot_add_alias(slot, alias, name, weight);
    return 1;
}

static const char *wrap_Alias_FindRandom(int modelindex, const char *alias)
{
    sin_model_slot_t *slot = sin_get_model_slot(modelindex);
    if (!slot)
        return NULL;
    return sin_alias_find_random_list(slot->aliases, slot->num_aliases, alias);
}

static void wrap_Alias_Dump(int modelindex)
{
    sin_model_slot_t *slot = sin_get_model_slot(modelindex);
    if (!slot)
        return;
    for (int i = 0; i < slot->num_aliases; i++) {
        Com_DPrintf("sin alias[%d]: %s -> %s (%.2f)\n",
                    modelindex, slot->aliases[i].alias, slot->aliases[i].target, slot->aliases[i].weight);
    }
}

static void wrap_Alias_Clear(int modelindex)
{
    if (modelindex <= 0 || modelindex >= SIN_MAX_MODELS)
        return;
    model_slots[modelindex].num_aliases = 0;
}

static sin_qboolean_t wrap_GlobalAlias_Add(const char *alias, const char *name, float weight)
{
    if (!alias || !alias[0] || !name || !name[0])
        return 0;
    if (num_global_aliases >= SIN_MAX_GLOBAL_ALIASES)
        return 0;
    sin_alias_entry_t *e = &global_aliases[num_global_aliases++];
    Q_strlcpy(e->alias, alias, sizeof(e->alias));
    Q_strlcpy(e->target, name, sizeof(e->target));
    e->weight = (weight > 0.0f) ? weight : 1.0f;
    return 1;
}

static const char *wrap_GlobalAlias_FindRandom(const char *alias)
{
    return sin_alias_find_random_list(global_aliases, num_global_aliases, alias);
}

static void wrap_GlobalAlias_Dump(void)
{
    for (int i = 0; i < num_global_aliases; i++) {
        Com_DPrintf("sin global_alias: %s -> %s (%.2f)\n",
                    global_aliases[i].alias, global_aliases[i].target, global_aliases[i].weight);
    }
}

static void wrap_GlobalAlias_Clear(void)
{
    num_global_aliases = 0;
}

/* -------------------------------------------------------------------------
 * CRC, Surfaces, Status Count
 * ------------------------------------------------------------------------- */

static uint16_t wrap_CalcCRC(const unsigned char *start, int count)
{
    return Sin_CalcCRC(start, count);
}

static int wrap_Surf_NumSurfaces(void)
{
    if (!map_surfaces && sv.cm.cache)
        sin_build_map_surfaces();
    return num_map_surfaces;
}

static sin_csurface_t *wrap_Surf_Surfaces(void)
{
    if (!map_surfaces && sv.cm.cache)
        sin_build_map_surfaces();
    return map_surfaces;
}

static void wrap_IncrementStatusCount(int i)
{
    (void)i;
}

/* -------------------------------------------------------------------------
 * EntityState / PlayerState / Usercmd / Edict bidirectional syncing
 * ------------------------------------------------------------------------- */

static effects_t translate_sin_effects_to_server(int sin_ef)
{
    effects_t out = (effects_t)0;
    if (sin_ef & SIN_EF_ROTATE)
        out |= EF_ROTATE;
    if (sin_ef & (SIN_EF_ROCKET | SIN_EF_ANIMEROCKET))
        out |= EF_ROCKET;
    if (sin_ef & SIN_EF_GIB)
        out |= EF_GIB;
    if (sin_ef & (SIN_EF_FLAMES | SIN_EF_DEATHFLAMES))
        out |= EF_ROCKET;
    if (sin_ef & (SIN_EF_PLASMATRAIL1 | SIN_EF_PLASMATRAIL2))
        out |= EF_PLASMA | EF_ANIM_ALLFAST;
    if (sin_ef & SIN_EF_NUKETRAIL)
        out |= EF_BFG | EF_ANIM_ALLFAST;
    if (sin_ef & (SIN_EF_HOVERTHRUST | SIN_EF_HOVERTURBO))
        out |= EF_BLUEHYPERBLASTER;
    if (sin_ef & SIN_EF_BEAMEFFECT)
        out |= EF_HYPERBLASTER;
    return out;
}

static renderfx_t translate_sin_renderfx_to_server(int sin_rf)
{
    renderfx_t out = (renderfx_t)0;
    if (sin_rf & SIN_RF_MINLIGHT)     out |= RF_MINLIGHT;
    if (sin_rf & SIN_RF_VIEWERMODEL)  out |= RF_VIEWERMODEL;
    if (sin_rf & SIN_RF_WEAPONMODEL)  out |= RF_WEAPONMODEL;
    if (sin_rf & SIN_RF_FULLBRIGHT)   out |= RF_FULLBRIGHT;
    if (sin_rf & SIN_RF_TRANSLUCENT)  out |= RF_TRANSLUCENT;
    if (sin_rf & SIN_RF_FRAMELERP)    out |= RF_FRAMELERP;
    if (sin_rf & SIN_RF_BEAM)         out |= RF_BEAM;
    if (sin_rf & SIN_RF_CUSTOMSKIN)   out |= RF_CUSTOMSKIN;
    if (sin_rf & SIN_RF_GLOW)         out |= RF_GLOW;
    if (sin_rf & SIN_RF_ENVMAPPED)    out |= RF_ENVMAP;
    if (sin_rf & SIN_RF_XFLIP)        out |= RF_MIRRORMODEL;
    return out;
}

static svflags_t translate_sin_svflags_to_server(int sin_svf, int sin_rf, bool is_client)
{
    svflags_t out = (svflags_t)0;
    if (sin_svf & SIN_SVF_NOCLIENT)    out |= SVF_NOCLIENT;
    if (sin_svf & SIN_SVF_DEADMONSTER) out |= SVF_DEADMONSTER;
    if (sin_svf & SIN_SVF_MONSTER)     out |= SVF_MONSTER;
    if (sin_svf & SIN_SVF_PLAYERCLIP)  out |= SVF_PLAYER;
    if (!is_client && (sin_rf & SIN_RF_DONTDRAW))
        out |= SVF_NOCLIENT;
    return out;
}

static pmtype_t translate_sin_pmtype_to_server(sin_pmtype_t t)
{
    switch (t) {
    case SIN_PM_SPECTATOR: return PM_SPECTATOR;
    case SIN_PM_DEAD:      return PM_DEAD;
    case SIN_PM_GIB:       return PM_GIB;
    case SIN_PM_FREEZE:
    case SIN_PM_LOCKVIEW:
    case SIN_PM_MOVECAPTURED:
    case SIN_PM_ATTACHVIEW:
    case SIN_PM_INVEHICLE:
    case SIN_PM_INVEHICLE_ZOOM:
        return PM_FREEZE;
    default:
        return PM_NORMAL;
    }
}

static void sin_resolve_parent_attachment(const sin_entity_state_t *gs, vec3_t out_origin, vec3_t out_angles)
{
    VectorCopy(gs->origin, out_origin);
    VectorCopy(gs->angles, out_angles);

    if (!sin_export || gs->parent <= 0 || gs->parent >= sin_export->num_edicts)
        return;

    const sin_edict_t *parent = SIN_EDICT_NUM(gs->parent);
    if (!parent->inuse)
        return;

    vec3_t parent_axis[3];
    AnglesToAxis(parent->s.angles, parent_axis);

    const sin_baked_model_t *pm = sin_get_baked_model(parent->s.modelindex);
    if (pm && gs->bone.group_num >= 0 && gs->bone.tri_num >= 0) {
        vec3_t bone_trans[3], bone_pos;
        float pscale = (parent->s.scale > 0.0f) ? parent->s.scale : 1.0f;
        if (Sin_ComputeBoneTransform(pm, gs->bone.group_num, gs->bone.tri_num,
                                     gs->bone.orientation, parent->s.anim,
                                     parent->s.frame, pscale, bone_trans, bone_pos)) {
            vec3_t local_pos;
            VectorAdd(bone_pos, gs->origin, local_pos);
            for (int i = 0; i < 3; i++) {
                out_origin[i] = parent->s.origin[i]
                              + local_pos[0] * parent_axis[0][i]
                              + local_pos[1] * parent_axis[1][i]
                              + local_pos[2] * parent_axis[2][i];
            }
            VectorAdd(parent->s.angles, gs->angles, out_angles);
            return;
        }
    }

    for (int i = 0; i < 3; i++) {
        out_origin[i] = parent->s.origin[i]
                      + gs->origin[0] * parent_axis[0][i]
                      + gs->origin[1] * parent_axis[1][i]
                      + gs->origin[2] * parent_axis[2][i];
    }
    VectorAdd(parent->s.angles, gs->angles, out_angles);
}

static void sin_entity_state_to_server(entity_state_t *dst, const sin_entity_state_t *src)
{
    dst->number = src->number;
    sin_resolve_parent_attachment(src, dst->origin, dst->angles);
    VectorCopy(src->old_origin, dst->old_origin);

    dst->modelindex  = src->modelindex;
    dst->modelindex2 = 0;
    dst->modelindex3 = 0;
    dst->modelindex4 = 0;
    dst->frame       = sin_resolve_linear_frame(src->modelindex, src->anim, src->frame);
    dst->skinnum     = src->skinnum;
    dst->effects     = translate_sin_effects_to_server(src->effects);
    dst->renderfx    = translate_sin_renderfx_to_server(src->renderfx);
    dst->solid       = src->solid;
    dst->sound       = src->sound;
    dst->event       = (entity_event_t)src->event;
    dst->alpha       = (src->alpha > 0.0f && src->alpha < 1.0f) ? src->alpha : 0.0f;
    dst->scale       = (src->scale > 0.0f && fabsf(src->scale - 1.0f) > 1e-4f)
                           ? Q_clipf(src->scale, 0.0625f, 16.0f)
                           : 0.0f;
}

static void sin_client_to_server(struct gclient_s *dst_client, const sin_edict_t *game_edict)
{
    const sin_gclient_t *src_client = game_edict->client;
    const sin_player_state_t *gps = &src_client->ps;
    player_state_t *sps = &dst_client->ps;

    sps->pmove.pm_type = translate_sin_pmtype_to_server(gps->pmove.pm_type);
    sps->pmove.origin[0]   = gps->pmove.origin[0] * 0.125f;
    sps->pmove.origin[1]   = gps->pmove.origin[1] * 0.125f;
    sps->pmove.origin[2]   = gps->pmove.origin[2] * 0.125f;
    sps->pmove.velocity[0] = gps->pmove.velocity[0] * 0.125f;
    sps->pmove.velocity[1] = gps->pmove.velocity[1] * 0.125f;
    sps->pmove.velocity[2] = gps->pmove.velocity[2] * 0.125f;
    sps->pmove.pm_flags    = pmflags_from_game3((uint8_t)(gps->pmove.pm_flags & 0xFF), true)
                           | PMF_NO_PREDICTION;
    sps->pmove.pm_time     = (uint16_t)(gps->pmove.pm_time * 8);
    sps->pmove.gravity     = (int16_t)(gps->pmove.gravity ? gps->pmove.gravity : 800);
    sps->pmove.delta_angles[0] = SHORT2ANGLE(gps->pmove.delta_angles[0]);
    sps->pmove.delta_angles[1] = SHORT2ANGLE(gps->pmove.delta_angles[1]);
    sps->pmove.delta_angles[2] = SHORT2ANGLE(gps->pmove.delta_angles[2]);
    sps->pmove.viewheight  = 0;

    VectorCopy(gps->viewangles, sps->viewangles);
    VectorCopy(gps->viewoffset, sps->viewoffset);
    /* SiN player origin is at feet (Z=0, eye Z=66 standing). Split excess Z
     * into pmove.origin[2] so viewoffset[2] never overflows 8-bit/classic bounds
     * while preserving exact world camera height origin + viewoffset. */
    if (sps->viewoffset[2] > 28.0f || sps->viewoffset[2] < -28.0f) {
        float shift = sps->viewoffset[2] - 22.0f;
        sps->pmove.origin[2] += shift;
        sps->viewoffset[2] = 22.0f;
    }

    VectorCopy(gps->kick_angles, sps->kick_angles);
    VectorCopy(gps->gunangles, sps->gunangles);
    for (int i = 0; i < 3; i++)
        sps->gunoffset[i] = Q_clipf(gps->gunoffset[i], -31.5f, 31.5f);

    /* SiN stores first-person weapon model/anim/frame on the player entity_state_t. */
    sps->gunindex = game_edict->s.gunmodelindex;
    sps->gunframe = sin_resolve_linear_frame(game_edict->s.gunmodelindex,
                                             game_edict->s.gunanim,
                                             game_edict->s.gunframe);
    sps->gunskin  = 0;
    sps->gunrate  = 0;

    Vector4Copy(gps->blend, sps->screen_blend);
    Vector4Clear(sps->damage_blend);
    sps->fov     = (gps->fov >= 10.0f && gps->fov <= 160.0f) ? gps->fov : 90.0f;
    sps->rdflags = (refdef_flags_t)(gps->rdflags & (RDF_UNDERWATER | RDF_NOWORLDMODEL));

    memset(sps->stats, 0, sizeof(sps->stats));
    memcpy(sps->stats, gps->stats, min(sizeof(sps->stats), sizeof(gps->stats)));

    dst_client->ping = src_client->ping;
    dst_client->clientNum = 0;

    /* Forward dynamic SiN .mus mood changes from primary player_state_t to CS_CDTRACK */
    if (sin_soundtrack_name[0] && game_edict == SIN_EDICT_NUM(1) &&
        gps->current_music_mood > 0 && gps->current_music_mood < SIN_MUSIC_MAX_MOODS &&
        (gps->current_music_mood != sin_last_music_mood ||
         gps->fallback_music_mood != sin_last_fallback_mood)) {
        static const char *const kMoodNames[SIN_MUSIC_MAX_MOODS] = {
            "none", "normal", "action", "suspense",
            "mystery", "success", "failure", "surprise",
            "special", "aux1", "aux2", "aux3",
            "aux4", "aux5", "aux6", "aux7"
        };
        sin_last_music_mood = gps->current_music_mood;
        sin_last_fallback_mood = gps->fallback_music_mood;
        const char *cur_name = kMoodNames[sin_last_music_mood];
        const char *fb_name = (sin_last_fallback_mood > 0 && sin_last_fallback_mood < SIN_MUSIC_MAX_MOODS)
                              ? kMoodNames[sin_last_fallback_mood]
                              : "normal";
        game_import.configstring(CS_CDTRACK, va("%s|%s|%s", sin_soundtrack_name, cur_name, fb_name));
    }
}

static void convert_to_sin_usercmd(sin_usercmd_t *out, const usercmd_t *in)
{
    memset(out, 0, sizeof(*out));
    out->msec = in->msec;

    byte buttons = 0;
    if (in->buttons & BUTTON_ATTACK)  buttons |= 1;
    if (in->buttons & BUTTON_USE)     buttons |= 2;
    if (in->buttons & BUTTON_HOLSTER) buttons |= 4;
    if (in->buttons & BUTTON_ANY)     buttons |= 128;
    out->buttons = buttons;

    out->angles[0] = (int16_t)ANGLE2SHORT(in->angles[0]);
    out->angles[1] = (int16_t)ANGLE2SHORT(in->angles[1]);
    out->angles[2] = (int16_t)ANGLE2SHORT(in->angles[2]);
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
    out->debris     = 0;
}

static void sync_single_edict_server_to_game(int index)
{
    edict_t *server_edict = &server_edicts[index];
    server_entity_t *sent = &sv.entities[index];
    sin_edict_t *game_edict = SIN_EDICT_NUM(index);

    bool server_inuse = server_edict->inuse || HAS_EFFECTS(server_edict);
    if (!server_inuse && !game_edict->inuse)
        return;

    game_edict->inuse = server_edict->inuse ? 1 : 0;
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

    VectorCopy(server_edict->mins, game_edict->mins);
    VectorCopy(server_edict->maxs, game_edict->maxs);
    VectorCopy(server_edict->absmin, game_edict->absmin);
    VectorCopy(server_edict->absmax, game_edict->absmax);
    VectorCopy(server_edict->size, game_edict->size);
}

static void sync_edicts_server_to_game(void)
{
    if (!sin_export || !server_edicts)
        return;
    for (int i = 0; i < game_export.num_edicts; i++)
        sync_single_edict_server_to_game(i);
    sin_export->num_edicts = game_export.num_edicts;
}

static void sync_single_edict_game_to_server(int index)
{
    edict_t *server_edict = &server_edicts[index];
    server_entity_t *sent = &sv.entities[index];
    sin_edict_t *game_edict = SIN_EDICT_NUM(index);

    if (!in_read_level) {
        if (game_edict->client) {
            if (!server_edict->client)
                server_edict->client = Z_Mallocz(sizeof(struct gclient_s));
            sin_client_to_server(server_edict->client, game_edict);
            server_edict->client->clientNum = (index > 0) ? (index - 1) : 0;
        } else if (server_edict->client) {
            Z_Free(server_edict->client);
            server_edict->client = NULL;
        }
    }

    bool game_inuse = game_edict->inuse || (game_edict->s.event != 0) || (game_edict->s.effects != 0);
    if (!game_inuse && !server_edict->inuse)
        return;

    server_edict->inuse = game_edict->inuse != 0;
    sin_entity_state_to_server(&server_edict->s, &game_edict->s);
    if (!server_edict->inuse)
        return;

    if (!game_edict->area.next && !game_edict->area.prev && (sent->area.next || sent->area.prev))
        PF_UnlinkEdict(server_edict);

    server_edict->svflags  = translate_sin_svflags_to_server(game_edict->svflags,
                                                             game_edict->s.renderfx,
                                                             game_edict->client != NULL);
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
    if (!sin_export || !server_edicts)
        return;
    int max_e = game_export.max_edicts;
    int count = sin_export->num_edicts;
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
 * Save / Load JSON bridge (temp file + ASCII85)
 * ------------------------------------------------------------------------- */

static char *sin_make_temp_directory(void)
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
        if (Q_snprintf(temp_name, sizeof(temp_name), "%sfntech2_sin_%lu_%u",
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
    Q_strlcpy(temp_dir, "/tmp/fntech2-sin-XXXXXXXX", sizeof(temp_dir));
    if (!mkdtemp(temp_dir))
        return NULL;
    return Z_CopyString(temp_dir);
#endif
}

static char *sin_read_as_base85(const char *filename, size_t *result_size)
{
    FILE *f = fopen(filename, "rb");
    if (!f) {
        sin_cleanup_active_temp_save();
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
            sin_cleanup_active_temp_save();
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

static void sin_write_as_base85(const char *filename, const char *base85)
{
    FILE *f = fopen(filename, "wb");
    if (!f) {
        sin_cleanup_active_temp_save();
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
        sin_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "Error writing %s", filename);
    }
    fclose(f);
    ascii85_context_destroy(&ctx);
}

static char *wrap_WriteGameJson(bool autosave, size_t *json_size)
{
    sync_all_cvars_to_sin();
    sync_edicts_server_to_game();

    sin_cleanup_active_temp_save();
    char *save_dir = sin_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to save SiN game");

    Q_strlcpy(sin_active_temp_dir, save_dir, sizeof(sin_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(sin_active_temp_file, sizeof(sin_active_temp_file), "%s/game.ssv", sin_active_temp_dir);
    sin_export->WriteGame(sin_active_temp_file, autosave ? 1 : 0);

    char *result = sin_read_as_base85(sin_active_temp_file, json_size);
    sin_cleanup_active_temp_save();
    return result;
}

static bool sin_loadgame_pending;

static void wrap_ReadGameJson(const char *json)
{
    sync_all_cvars_to_sin();

    sin_cleanup_active_temp_save();
    char *save_dir = sin_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to load SiN game");

    Q_strlcpy(sin_active_temp_dir, save_dir, sizeof(sin_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(sin_active_temp_file, sizeof(sin_active_temp_file), "%s/game.ssv", sin_active_temp_dir);
    sin_write_as_base85(sin_active_temp_file, json);

    sin_export->ReadGame(sin_active_temp_file);
    sin_loadgame_pending = true;

    sin_cleanup_active_temp_save();
    sync_edicts_game_to_server();
}

static char *wrap_WriteLevelJson(bool transition, size_t *json_size)
{
    sync_all_cvars_to_sin();
    sync_edicts_server_to_game();

    sin_cleanup_active_temp_save();
    char *save_dir = sin_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to save SiN level");

    Q_strlcpy(sin_active_temp_dir, save_dir, sizeof(sin_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(sin_active_temp_file, sizeof(sin_active_temp_file), "%s/level.sav", sin_active_temp_dir);
    sin_export->WriteLevel(sin_active_temp_file, transition ? 1 : 0);

    char *result = sin_read_as_base85(sin_active_temp_file, json_size);
    sin_cleanup_active_temp_save();
    return result;
}

static void wrap_ReadLevelJson(const char *json)
{
    sync_all_cvars_to_sin();

    sin_cleanup_active_temp_save();
    char *save_dir = sin_make_temp_directory();
    if (!save_dir)
        Com_Error(ERR_DROP, "Couldn't create temp dir to load SiN level");

    Q_strlcpy(sin_active_temp_dir, save_dir, sizeof(sin_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(sin_active_temp_file, sizeof(sin_active_temp_file), "%s/level.sav", sin_active_temp_dir);
    sin_write_as_base85(sin_active_temp_file, json);

    in_read_level = true;
    sin_export->ReadLevel(sin_active_temp_file);
    in_read_level = false;
    sin_loadgame_pending = true;

    sin_cleanup_active_temp_save();
    sync_edicts_game_to_server();
}

static bool wrap_CanSave(void)
{
    if (sv_maxclients->integer == 1 &&
        svs.client_pool &&
        svs.client_pool[0].edict &&
        svs.client_pool[0].edict->client &&
        svs.client_pool[0].edict->client->ps.stats[SIN_STAT_HEALTH] <= 0) {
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
    wrap_cvar("sv_engine", "fnTech2-SiN", 0);
    wrap_cvar("dedicated", COM_DEDICATED ? "1" : "0", 0);
    sync_all_cvars_to_sin();

    sin_export->Init();

    PmoveEnableExt(&svs.pmp);
    svs.pmp.extended_server_ver = 2;

    if (sin_export->max_edicts <= 0 || sin_export->max_edicts > MAX_EDICTS)
        Com_Error(ERR_DROP, "sin_proxy: bad max_edicts %d", sin_export->max_edicts);

    server_edicts = Z_Mallocz(sizeof(edict_t) * (size_t)sin_export->max_edicts);
    game_export.edicts     = server_edicts;
    game_export.edict_size = sizeof(edict_t);
    game_export.max_edicts = sin_export->max_edicts;
    game_export.num_edicts = sin_export->num_edicts;

    sync_edicts_game_to_server();
}

static void wrap_Shutdown(void)
{
    clear_staged_ops();
    sin_cleanup_active_temp_save();
    Z_Free(sin_fulltrace_verts);
    sin_fulltrace_verts = NULL;
    sin_fulltrace_verts_cap = 0;
    sin_clear_model_cache();
    sin_free_map_surfaces();
    num_global_aliases = 0;
    num_debug_lines = 0;
    in_read_level = false;
    sin_soundtrack_name[0] = '\0';
    sin_last_music_mood = 0;
    sin_last_fallback_mood = 0;

    if (sin_export && sin_export->Shutdown)
        sin_export->Shutdown();

    if (server_edicts) {
        int max_edicts = sin_export ? sin_export->max_edicts : game_export.max_edicts;
        for (int i = 0; i < max_edicts; i++)
            Z_Free(server_edicts[i].client);
        Z_Free(server_edicts);
        server_edicts = NULL;
    }

    sin_export = NULL;
    num_shadow_cvars = 0;
}

static void wrap_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    sin_soundtrack_name[0] = '\0';
    sin_last_music_mood = 0;
    sin_last_fallback_mood = 0;
    sin_clear_model_cache();
    sin_build_map_surfaces();
    sync_all_cvars_to_sin();
    sync_edicts_server_to_game();

    if (sin_export->CreateSurfaces && map_surfaces && num_map_surfaces > 0)
        sin_export->CreateSurfaces(map_surfaces, num_map_surfaces);

    sin_export->SpawnEntities(mapname, entstring, spawnpoint);
    sync_edicts_game_to_server();
}

static bool sin_edict_ignored(edict_t *ent, edict_t **ignore, size_t num_ignore)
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
        if (!sin_edict_ignored(cl->edict, ignore, num_ignore) && cl->state == cs_free)
            return cl->edict;
    }
    return NULL;
}

static bool wrap_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    sync_all_cvars_to_sin();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    bool result = sin_export->ClientConnect(translate_edict_to_game(ent), userinfo) != 0;
    sync_single_edict_game_to_server(ent_idx);
    game_export.num_edicts = sin_clamped_num_edicts();
    return result;
}

static void wrap_ClientBegin(edict_t *ent)
{
    sync_all_cvars_to_sin();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    sin_export->ClientBegin(translate_edict_to_game(ent), sin_loadgame_pending ? 1 : 0);
    sin_loadgame_pending = false;
    sync_edicts_game_to_server();
}

static void wrap_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    sync_all_cvars_to_sin();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    sin_export->ClientUserinfoChanged(translate_edict_to_game(ent), userinfo);
    sync_single_edict_game_to_server(ent_idx);
    game_export.num_edicts = sin_clamped_num_edicts();
}

static void wrap_ClientDisconnect(edict_t *ent)
{
    sync_all_cvars_to_sin();
    int ent_idx = NUM_FOR_EDICT(ent);
    sync_single_edict_server_to_game(ent_idx);
    sin_export->ClientDisconnect(translate_edict_to_game(ent));
    sync_single_edict_game_to_server(ent_idx);
    game_export.num_edicts = sin_clamped_num_edicts();
}

static void wrap_ClientCommand(edict_t *ent)
{
    sync_all_cvars_to_sin();
    sync_edicts_server_to_game();
    sin_export->ClientCommand(translate_edict_to_game(ent));
    sync_edicts_game_to_server();
}

static void wrap_ClientThink(edict_t *ent, usercmd_t *cmd)
{
    sync_all_cvars_to_sin();
    sin_edict_t *gent = translate_edict_to_game(ent);
    if (!gent || !cmd)
        return;
    sync_single_edict_server_to_game(NUM_FOR_EDICT(ent));

    sin_usercmd_t game_cmd;
    convert_to_sin_usercmd(&game_cmd, cmd);
    game_cmd.lightlevel = SV_GetClientLightLevel(ent);
    sin_export->ClientThink(gent, &game_cmd);

    sync_edicts_game_to_server();
}

static void wrap_RunFrame(bool main_loop)
{
    (void)main_loop;
    sync_all_cvars_to_sin();
    sync_edicts_server_to_game();
    sin_export->RunFrame();
    sync_edicts_game_to_server();
}

static void wrap_PrepFrame(void)
{
    if (!sin_export || !server_edicts)
        return;
    int count = sin_clamped_num_edicts();
    for (int i = 1; i < count; i++) {
        SIN_EDICT_NUM(i)->s.event = 0;
        server_edicts[i].s.event = EV_NONE;
    }
}

static void wrap_ServerCommand(void)
{
    sync_all_cvars_to_sin();
    sync_edicts_server_to_game();
    sin_export->ServerCommand();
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

game_export_t *GetSinProxy(game_import_t *import, void *sin_entry, int *out_apiversion)
{
    game_import = *import;
    in_read_level = false;
    num_shadow_cvars = 0;
    num_global_aliases = 0;
    num_debug_lines = 0;
    clear_staged_ops();
    Z_Free(sin_fulltrace_verts);
    sin_fulltrace_verts = NULL;
    sin_fulltrace_verts_cap = 0;
    sin_clear_model_cache();
    sin_free_map_surfaces();

    sin_game_import_t sin_import;
    memset(&sin_import, 0, sizeof(sin_import));

    /* 1-7 */
    sin_import.bprintf                  = wrap_bprintf;
    sin_import.dprintf                  = wrap_dprintf;
    sin_import.printf                   = wrap_printf;
    sin_import.cprintf                  = wrap_cprintf;
    sin_import.centerprintf             = wrap_centerprintf;
    sin_import.sound                    = wrap_sound;
    sin_import.positioned_sound         = wrap_positioned_sound;

    /* 8-14 */
    sin_import.configstring             = wrap_configstring;
    sin_import.error                    = wrap_error;
    sin_import.modelindex               = wrap_modelindex;
    sin_import.soundindex               = wrap_soundindex;
    sin_import.imageindex               = wrap_imageindex;
    sin_import.itemindex                = wrap_itemindex;
    sin_import.setmodel                 = wrap_setmodel;

    /* 15-25 */
    sin_import.trace                    = wrap_trace;
    sin_import.fulltrace                = wrap_fulltrace;
    sin_import.pointcontents            = wrap_pointcontents;
    sin_import.inPVS                    = wrap_inPVS;
    sin_import.inPHS                    = wrap_inPHS;
    sin_import.SetAreaPortalState       = wrap_SetAreaPortalState;
    sin_import.AreasConnected           = wrap_AreasConnected;
    sin_import.linkentity               = wrap_linkentity;
    sin_import.unlinkentity             = wrap_unlinkentity;
    sin_import.BoxEdicts                = wrap_BoxEdicts;
    sin_import.Pmove                    = wrap_Pmove;

    /* 26-36 */
    sin_import.multicast                = wrap_multicast;
    sin_import.unicast                  = wrap_unicast;
    sin_import.WriteChar                = wrap_WriteChar;
    sin_import.WriteByte                = wrap_WriteByte;
    sin_import.WriteShort               = wrap_WriteShort;
    sin_import.WriteLong                = wrap_WriteLong;
    sin_import.WriteFloat               = wrap_WriteFloat;
    sin_import.WriteString              = wrap_WriteString;
    sin_import.WritePosition            = wrap_WritePosition;
    sin_import.WriteDir                 = wrap_WriteDir;
    sin_import.WriteAngle               = wrap_WriteAngle;

    /* 37-47 */
    sin_import.TagMalloc                = wrap_TagMalloc;
    sin_import.TagFree                  = wrap_TagFree;
    sin_import.FreeTags                 = wrap_FreeTags;
    sin_import.cvar                     = wrap_cvar;
    sin_import.cvar_set                 = wrap_cvar_set;
    sin_import.cvar_forceset            = wrap_cvar_forceset;
    sin_import.argc                     = wrap_argc;
    sin_import.argv                     = wrap_argv;
    sin_import.args                     = wrap_args;
    sin_import.AddCommandString         = wrap_AddCommandString;
    sin_import.DebugGraph               = wrap_DebugGraph;

    /* 48-52 */
    sin_import.LoadFile                 = wrap_LoadFile;
    sin_import.GameDir                  = wrap_GameDir;
    sin_import.PlayerDir                = wrap_PlayerDir;
    sin_import.CreatePath               = wrap_CreatePath;
    sin_import.SoundLength              = wrap_SoundLength;

    /* 53-76 */
    sin_import.IsModel                  = wrap_IsModel;
    sin_import.NumAnims                 = wrap_NumAnims;
    sin_import.NumSkins                 = wrap_NumSkins;
    sin_import.NumGroups                = wrap_NumGroups;
    sin_import.InitCommands             = wrap_InitCommands;
    sin_import.CalculateBounds          = wrap_CalculateBounds;
    sin_import.Anim_NameForNum          = wrap_Anim_NameForNum;
    sin_import.Anim_NumForName          = wrap_Anim_NumForName;
    sin_import.Anim_Random              = wrap_Anim_Random;
    sin_import.Anim_NumFrames           = wrap_Anim_NumFrames;
    sin_import.Anim_Time                = wrap_Anim_Time;
    sin_import.Anim_Delta               = wrap_Anim_Delta;
    sin_import.Frame_Commands           = wrap_Frame_Commands;
    sin_import.Frame_Delta              = wrap_Frame_Delta;
    sin_import.Frame_Time               = wrap_Frame_Time;
    sin_import.Skin_NameForNum          = wrap_Skin_NameForNum;
    sin_import.Skin_NumForName          = wrap_Skin_NumForName;
    sin_import.Group_NameToNum          = wrap_Group_NameToNum;
    sin_import.Group_NumToName          = wrap_Group_NumToName;
    sin_import.Group_DamageMultiplier   = wrap_Group_DamageMultiplier;
    sin_import.Group_Flags              = wrap_Group_Flags;
    sin_import.GetBoneInfo              = wrap_GetBoneInfo;
    sin_import.GetBoneGroupName         = wrap_GetBoneGroupName;
    sin_import.GetBoneTransform         = wrap_GetBoneTransform;

    /* 77-84 */
    sin_import.Alias_Add                = wrap_Alias_Add;
    sin_import.Alias_FindRandom         = wrap_Alias_FindRandom;
    sin_import.Alias_Dump               = wrap_Alias_Dump;
    sin_import.Alias_Clear              = wrap_Alias_Clear;
    sin_import.GlobalAlias_Add          = wrap_GlobalAlias_Add;
    sin_import.GlobalAlias_FindRandom   = wrap_GlobalAlias_FindRandom;
    sin_import.GlobalAlias_Dump         = wrap_GlobalAlias_Dump;
    sin_import.GlobalAlias_Clear        = wrap_GlobalAlias_Clear;

    /* 85-90 */
    sin_import.CalcCRC                  = wrap_CalcCRC;
    sin_import.Surf_NumSurfaces         = wrap_Surf_NumSurfaces;
    sin_import.Surf_Surfaces            = wrap_Surf_Surfaces;
    sin_import.IncrementStatusCount     = wrap_IncrementStatusCount;
    sin_import.DebugLines               = &debug_lines_ptr;
    sin_import.numDebugLines            = &num_debug_lines;

    sin_game_entry_t entry = (sin_game_entry_t)sin_entry;
    sin_export = entry(&sin_import);
    if (!sin_export)
        Com_Error(ERR_DROP, "SiN game library returned NULL exports");

    if (out_apiversion)
        *out_apiversion = sin_export->apiversion;

    if (sin_export->apiversion != SIN_GAME_API_VERSION_110 &&
        sin_export->apiversion != SIN_GAME_API_VERSION_GOLD) {
        sin_export = NULL;
        return NULL;
    }

    memset(&game_export, 0, sizeof(game_export));
    game_export.apiversion               = GAME_API_VERSION;
    game_export.PreInit                  = wrap_PreInit;
    game_export.Init                     = wrap_Init;
    game_export.Shutdown                 = wrap_Shutdown;
    game_export.SpawnEntities            = wrap_SpawnEntities;
    game_export.WriteGameJson            = wrap_WriteGameJson;
    game_export.ReadGameJson             = wrap_ReadGameJson;
    game_export.WriteLevelJson           = wrap_WriteLevelJson;
    game_export.ReadLevelJson            = wrap_ReadLevelJson;
    game_export.CanSave                  = wrap_CanSave;
    game_export.ClientChooseSlot         = wrap_ClientChooseSlot;
    game_export.ClientConnect            = wrap_ClientConnect;
    game_export.ClientBegin              = wrap_ClientBegin;
    game_export.ClientUserinfoChanged    = wrap_ClientUserinfoChanged;
    game_export.ClientDisconnect         = wrap_ClientDisconnect;
    game_export.ClientCommand            = wrap_ClientCommand;
    game_export.ClientThink              = wrap_ClientThink;
    game_export.RunFrame                 = wrap_RunFrame;
    game_export.PrepFrame                = wrap_PrepFrame;
    game_export.ServerCommand            = wrap_ServerCommand;
    game_export.Pmove                    = NULL;
    game_export.GetExtension             = wrap_GetExtension;
    game_export.Bot_SetWeapon            = wrap_Bot_SetWeapon;
    game_export.Bot_TriggerEdict         = wrap_Bot_TriggerEdict;
    game_export.Bot_UseItem              = wrap_Bot_UseItem;
    game_export.Bot_GetItemID            = wrap_Bot_GetItemID;
    game_export.Edict_ForceLookAtPoint   = wrap_Edict_ForceLookAtPoint;
    game_export.Bot_PickedUpItem         = wrap_Bot_PickedUpItem;
    game_export.Entity_IsVisibleToPlayer = wrap_Entity_IsVisibleToPlayer;
    game_export.GetShadowLightData       = wrap_GetShadowLightData;

    return &game_export;
}
