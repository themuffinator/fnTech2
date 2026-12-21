/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

Isolated Kingpin: Life of Crime (1999) server game ABI proxy (GetGameAPI v3)
and server-side Protocol 31/32 snapshot/messaging bridge.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "../server.h"
#include "kingpin_proxy.h"
#include "shared/base85.h"
#include "common/files.h"
#include "common/gamedll.h"
#include "common/game_profile.h"
#include "common/kingpin_proto.h"
#include "format/mdx.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#else
#include <unistd.h>
#endif

#define KP_MAX_SHADOW_CVARS     512
#define KP_MAX_OBJBOUNDS_FILES  KP_MAX_MODELS

typedef struct {
    kp_cvar_t   kp;
    cvar_t      *real;
    int32_t     last_modified_count;
} kp_cvar_shadow_t;

typedef struct {
    char                *filename;
    mdx_frame_bbox_t    *bboxes;
    int32_t             object_bounds[KP_MAX_MODELPART_OBJECTS];
} kp_objbounds_entry_t;

typedef struct {
    bool                    valid;
    int                     framenum;
    int                     areabytes;
    byte                    areabits[MAX_MAP_AREA_BYTES];
    kp_net_player_state_t   ps;
    unsigned                first_entity;
    int                     num_entities;
} kp_sv_client_frame_t;

typedef struct {
    kp_sv_client_frame_t    frames[UPDATE_BACKUP];
    kp_net_entity_t         *entities;
    unsigned                num_entities;
    unsigned                next_entity;
} kp_sv_client_state_t;

static game_import_t            game_import;
static kp_get_game_api_t        kp_get_api_fn;
static kp_game_export_t         *kp_export;
static game_export_t            game_export;
static edict_t                  *server_edicts;
static gclient_t                *server_clients;
static int                      server_max_clients;
static bool                     in_read_level;
static bool                     kp_in_init;
static bool                     kp_demo_import_abi;

static kp_cvar_shadow_t         shadow_cvars[KP_MAX_SHADOW_CVARS];
static int                      num_shadow_cvars;

static kp_csurface_t            kp_null_surface = { "", 0, 0 };

/* MDX object_bounds cache owned by the proxy and cleared on level/game shutdown */
static kp_objbounds_entry_t     objbounds_cache[KP_MAX_OBJBOUNDS_FILES];
static int                      num_objbounds_cache;

/* Server-side Kingpin wire baselines & per-client frame ring buffers */
static kp_net_entity_t          *kp_sv_baselines;
static kp_sv_client_state_t     *kp_sv_clients;
static int                      kp_sv_max_clients;

/* longjmp-safe scoped CWD guard delegating to shared UTF-8-safe gamedll stack */
static int                      kp_cwd_depth;
static bool                     kp_cwd_pushed[16];

static inline kp_edict_t *kp_edicts_ptr(void)
{
    if (!kp_export) return NULL;
    return kp_demo_import_abi ? ((const kp_game_export_demo_t *)kp_export)->edicts : kp_export->edicts;
}

static inline int32_t kp_edict_size_val(void)
{
    if (!kp_export) return 0;
    return kp_demo_import_abi ? ((const kp_game_export_demo_t *)kp_export)->edict_size : kp_export->edict_size;
}

static inline int32_t kp_num_edicts_val(void)
{
    if (!kp_export) return 0;
    return kp_demo_import_abi ? ((const kp_game_export_demo_t *)kp_export)->num_edicts : kp_export->num_edicts;
}

static inline int32_t kp_max_edicts_val(void)
{
    if (!kp_export) return 0;
    return kp_demo_import_abi ? ((const kp_game_export_demo_t *)kp_export)->max_edicts : kp_export->max_edicts;
}

#define KP_EDICT_NUM(n)         ((kp_edict_t *)((byte *)kp_edicts_ptr() + (size_t)kp_edict_size_val() * (size_t)(n)))
#define NUM_FOR_KP_EDICT(e)     ((int)(((byte *)(e) - (byte *)kp_edicts_ptr()) / kp_edict_size_val()))

static void sync_single_edict_game_to_server(int index);
static void sync_single_edict_server_to_game(int index);
static void sync_edicts_game_to_server(void);
static void sync_edicts_server_to_game(void);

/* -------------------------------------------------------------------------
 * longjmp-safe scoped basedir CWD guard
 * ------------------------------------------------------------------------- */

static void kp_cwd_restore_all(void)
{
    GameDll_RestoreBasedirCwdAll();
    kp_cwd_depth = 0;
}

static void kp_cwd_push_basedir(void)
{
    bool pushed = GameDll_PushBasedirCwd();
    if (kp_cwd_depth < (int)q_countof(kp_cwd_pushed))
        kp_cwd_pushed[kp_cwd_depth] = pushed;
    kp_cwd_depth++;
}

static void kp_cwd_pop(void)
{
    if (kp_cwd_depth <= 0) {
        kp_cwd_depth = 0;
        return;
    }
    kp_cwd_depth--;
    bool pushed = (kp_cwd_depth < (int)q_countof(kp_cwd_pushed)) ? kp_cwd_pushed[kp_cwd_depth] : true;
    GameDll_PopBasedirCwd(pushed);
}

/* -------------------------------------------------------------------------
 * Shadow cvar bridge
 * ------------------------------------------------------------------------- */

static void sync_one_cvar_to_kp(kp_cvar_shadow_t *s)
{
    if (!s || !s->real) {
        return;
    }
    s->kp.name = s->real->name;
    /* Retail/Demo Kingpin gamex86.dll copies basedir->string into fixed MAX_QPATH (64)
     * stack buffers when opening navdata/<map>.nav and maps.lst. Since the proxy always pushes
     * process CWD to basedir before entering the DLL, expose "." so long install paths
     * (e.g. SteamLibrary paths > 45 chars) never overflow gamex86.dll's stack buffers. */
    if (s->real->name && Q_stricmp(s->real->name, "basedir") == 0) {
        static char dot_basedir[] = ".";
        s->kp.string = dot_basedir;
    } else {
        s->kp.string = s->real->string;
    }
    s->kp.latched_string = s->real->latched_string;
    s->kp.flags = s->real->flags;
    s->kp.value = s->real->value;
    if (s->real->modified_count != s->last_modified_count) {
        s->kp.modified = 1;
        s->last_modified_count = s->real->modified_count;
    }
}

static void sync_all_cvars_to_kp(void)
{
    for (int i = 0; i < num_shadow_cvars; i++) {
        sync_one_cvar_to_kp(&shadow_cvars[i]);
    }
}

static kp_cvar_t *find_or_create_shadow_cvar(cvar_t *real)
{
    if (!real) {
        return NULL;
    }
    for (int i = 0; i < num_shadow_cvars; i++) {
        if (shadow_cvars[i].real == real) {
            sync_one_cvar_to_kp(&shadow_cvars[i]);
            return &shadow_cvars[i].kp;
        }
    }
    if (num_shadow_cvars >= KP_MAX_SHADOW_CVARS) {
        kp_cwd_restore_all();
        Com_Error(ERR_DROP, "kingpin_proxy: exceeded %d shadow cvars", KP_MAX_SHADOW_CVARS);
        return NULL;
    }
    kp_cvar_shadow_t *slot = &shadow_cvars[num_shadow_cvars++];
    memset(slot, 0, sizeof(*slot));
    slot->real = real;
    slot->last_modified_count = real->modified_count;
    if (num_shadow_cvars > 1) {
        shadow_cvars[num_shadow_cvars - 2].kp.next = &slot->kp;
    }
    sync_one_cvar_to_kp(slot);
    return &slot->kp;
}

static kp_cvar_t *wrap_cvar(const char *var_name, const char *value, int32_t flags)
{
    cvar_t *real = game_import.cvar(var_name, value, flags);
    return find_or_create_shadow_cvar(real);
}

static kp_cvar_t *wrap_cvar_set(const char *var_name, const char *value)
{
    cvar_t *real = game_import.cvar_set(var_name, value);
    return find_or_create_shadow_cvar(real);
}

static kp_cvar_t *wrap_cvar_forceset(const char *var_name, const char *value)
{
    cvar_t *real = game_import.cvar_forceset(var_name, value);
    return find_or_create_shadow_cvar(real);
}

/* -------------------------------------------------------------------------
 * Edict & client pointer translation + synchronization
 * ------------------------------------------------------------------------- */

static edict_t *translate_edict_from_game(kp_edict_t *ent)
{
    if (!ent || !kp_export || !server_edicts) {
        return NULL;
    }
    kp_edict_t *base_ent = kp_edicts_ptr();
    int32_t esize = kp_edict_size_val();
    int32_t max_ed = kp_max_edicts_val();
    if (!base_ent || esize <= 0 || max_ed <= 0) {
        return NULL;
    }
    const byte *base = (const byte *)base_ent;
    const byte *ptr = (const byte *)ent;
    if (ptr < base) {
        return NULL;
    }
    size_t off = (size_t)(ptr - base);
    if (off % (size_t)esize != 0) {
        return NULL;
    }
    size_t idx = off / (size_t)esize;
    if (idx >= (size_t)max_ed) {
        return NULL;
    }
    return &server_edicts[idx];
}

static kp_edict_t *translate_edict_to_game(edict_t *ent)
{
    if (!ent || !kp_export || !server_edicts) {
        return NULL;
    }
    ptrdiff_t idx = ent - server_edicts;
    if (idx < 0 || idx >= kp_max_edicts_val()) {
        return NULL;
    }
    return KP_EDICT_NUM((int)idx);
}

static pmtype_t kp_pmtype_to_engine(int32_t kp_type)
{
    switch (kp_type) {
    case KP_PM_SPECTATOR: return PM_SPECTATOR;
    case KP_PM_DEAD:      return PM_DEAD;
    case KP_PM_GIB:       return PM_GIB;
    case KP_PM_FREEZE:    return PM_FREEZE;
    default:              return PM_NORMAL;
    }
}

static void sync_single_edict_game_to_server(int index)
{
    if (!kp_export || !server_edicts || index < 0 || index >= kp_max_edicts_val()) {
        return;
    }

    kp_edict_t *ke = KP_EDICT_NUM(index);
    edict_t *se = &server_edicts[index];
    kp_gclient_t *kclient = NULL;

    se->s.number = index;
    se->s.modelindex2 = 0;
    se->s.modelindex3 = 0;
    se->s.modelindex4 = 0;

    if (kp_demo_import_abi) {
        const kp_edict_demo_t *de = (const kp_edict_demo_t *)ke;
        VectorCopy(de->s.origin, se->s.origin);
        VectorCopy(de->s.angles, se->s.angles);
        VectorCopy(de->s.old_origin, se->s.old_origin);
        se->s.modelindex = de->s.modelindex;
        if (se->s.modelindex == 0 && de->s.num_parts > 0) {
            for (int p = 0; p < KP_MAX_MODEL_PARTS; p++) {
                if (de->s.model_parts[p].modelindex > 0) {
                    se->s.modelindex = de->s.model_parts[p].modelindex;
                    break;
                }
            }
        }
        se->s.frame = de->s.frame;
        se->s.skinnum = de->s.skinnum;
        se->s.effects = (effects_t)(uint32_t)de->s.effects;
        se->s.renderfx = (renderfx_t)de->s.renderfx;
        se->s.solid = de->s.solid;
        se->s.sound = de->s.sound;
        se->s.event = (entity_event_t)de->s.event;

        se->inuse = de->inuse != 0;
        /* Keep Kingpin KP_SVF_PROP (0x08) private to game DLL so it never collides with KEX SVF_PLAYER. */
        se->svflags = (svflags_t)((uint32_t)de->svflags & KP_SVF_ENGINE_MASK);
        VectorCopy(de->mins, se->mins);
        VectorCopy(de->maxs, se->maxs);
        VectorCopy(de->absmin, se->absmin);
        VectorCopy(de->absmax, se->absmax);
        VectorCopy(de->size, se->size);
        se->solid = (solid_t)de->solid;
        se->clipmask = (contents_t)de->clipmask;
        se->owner = translate_edict_from_game((kp_edict_t *)de->owner);
        kclient = de->client;
    } else {
        VectorCopy(ke->s.origin, se->s.origin);
        VectorCopy(ke->s.angles, se->s.angles);
        VectorCopy(ke->s.old_origin, se->s.old_origin);
        se->s.modelindex = ke->s.modelindex;

        // Multi-part MDX entities often keep s.modelindex == 0 while populating
        // s.model_parts[]. Populate shadow se->s.modelindex with the first active
        // part so SV_BuildClientFrame never culls multi-part NPCs as empty entities.
        if (se->s.modelindex == 0 && ke->s.num_parts > 0) {
            for (int p = 0; p < KP_MAX_MODEL_PARTS; p++) {
                if (ke->s.model_parts[p].modelindex > 0) {
                    se->s.modelindex = ke->s.model_parts[p].modelindex;
                    break;
                }
            }
        }

        se->s.frame = ke->s.frame;
        se->s.skinnum = ke->s.skinnum;
        se->s.effects = (effects_t)(uint32_t)ke->s.effects;
        se->s.renderfx = (renderfx_t)ke->s.renderfx;
        se->s.solid = ke->s.solid;
        se->s.sound = ke->s.sound;
        se->s.event = (entity_event_t)ke->s.event;

        se->inuse = ke->inuse != 0;
        /* Keep Kingpin KP_SVF_PROP (0x08) private to game DLL so it never collides with KEX SVF_PLAYER. */
        se->svflags = (svflags_t)((uint32_t)ke->svflags & KP_SVF_ENGINE_MASK);
        VectorCopy(ke->mins, se->mins);
        VectorCopy(ke->maxs, se->maxs);
        VectorCopy(ke->absmin, se->absmin);
        VectorCopy(ke->absmax, se->absmax);
        VectorCopy(ke->size, se->size);
        se->solid = (solid_t)ke->solid;
        se->clipmask = (contents_t)ke->clipmask;
        se->owner = translate_edict_from_game(ke->owner);
        kclient = ke->client;
    }

    if (index >= 1 && index <= server_max_clients && kclient && server_clients) {
        gclient_t *sc = &server_clients[index - 1];
        const kp_player_state_t *kps = &kclient->ps;
        se->client = sc;
        sc->ps.pmove.pm_type = kp_pmtype_to_engine(kps->pmove.pm_type);
        for (int i = 0; i < 3; i++) {
            sc->ps.pmove.origin[i] = (float)kps->pmove.origin[i] * (1.0f / 8.0f);
            sc->ps.pmove.velocity[i] = (float)kps->pmove.velocity[i] * (1.0f / 8.0f);
            sc->ps.pmove.delta_angles[i] = SHORT2ANGLE(kps->pmove.delta_angles[i]);
        }
        sc->ps.pmove.pm_flags = kps->pmove.pm_flags;
        sc->ps.pmove.pm_time = kps->pmove.pm_time;
        sc->ps.pmove.gravity = kps->pmove.gravity;
        VectorCopy(kps->viewangles, sc->ps.viewangles);
        VectorCopy(kps->viewoffset, sc->ps.viewoffset);
        VectorCopy(kps->kick_angles, sc->ps.kick_angles);
        VectorCopy(kps->gunangles, sc->ps.gunangles);
        VectorCopy(kps->gunoffset, sc->ps.gunoffset);
        sc->ps.gunindex = kps->gunindex;
        sc->ps.gunframe = kps->gunframe;
        Vector4Copy(kps->blend, sc->ps.screen_blend);
        sc->ps.fov = kps->fov;
        /* Strip Kingpin-private rdflags (PAUSED=4, NOLERP=8, SKINPLUS=16) so they never
         * collide with Q2/KEX RDF_IRGOGGLES, RDF_UVGOGGLES, or RDF_TELEPORT_BIT. */
        sc->ps.rdflags = (refdef_flags_t)(kps->rdflags & KP_RDF_ENGINE_MASK);
        for (int i = 0; i < KP_MAX_STATS; i++) {
            sc->ps.stats[i] = kps->stats[i];
        }
        sc->ping = kclient->ping;
    } else if (index >= 1 && index <= server_max_clients && !kclient) {
        se->client = NULL;
    }
}

static void sync_single_edict_server_to_game(int index)
{
    if (!kp_export || !server_edicts || index < 0 || index >= kp_max_edicts_val()) {
        return;
    }

    kp_edict_t *ke = KP_EDICT_NUM(index);
    const edict_t *se = &server_edicts[index];
    kp_gclient_t *kclient = NULL;

    if (kp_demo_import_abi) {
        kp_edict_demo_t *de = (kp_edict_demo_t *)ke;
        de->inuse = se->inuse ? 1 : 0;
        de->linkcount = se->linkcount;
        de->areanum = se->areanum;
        de->areanum2 = se->areanum2;
        VectorCopy(se->absmin, de->absmin);
        VectorCopy(se->absmax, de->absmax);
        VectorCopy(se->size, de->size);
        de->s.solid = se->s.solid;
        kclient = de->client;
    } else {
        ke->inuse = se->inuse ? 1 : 0;
        ke->linkcount = se->linkcount;
        ke->areanum = se->areanum;
        ke->areanum2 = se->areanum2;
        VectorCopy(se->absmin, ke->absmin);
        VectorCopy(se->absmax, ke->absmax);
        VectorCopy(se->size, ke->size);
        ke->s.solid = se->s.solid;
        kclient = ke->client;
    }

    if (index >= 1 && index <= server_max_clients && kclient && se->client) {
        kclient->ping = se->client->ping;
    }
}

static void sync_edicts_game_to_server(void)
{
    if (!kp_export || !server_edicts) {
        return;
    }
    int count = Q_clip(kp_num_edicts_val(), 0, kp_max_edicts_val());
    game_export.num_edicts = count;
    for (int i = 0; i < count; i++) {
        sync_single_edict_game_to_server(i);
    }
}

static void sync_edicts_server_to_game(void)
{
    if (!kp_export || !server_edicts) {
        return;
    }
    int count = Q_clip(kp_num_edicts_val(), 0, kp_max_edicts_val());
    for (int i = 0; i < count; i++) {
        sync_single_edict_server_to_game(i);
    }
}

/* -------------------------------------------------------------------------
 * MDX_GetObjectBounds / MDX_ClearObjectBoundsCached
 * ------------------------------------------------------------------------- */

static void free_objbounds_cache(void)
{
    for (int i = 0; i < num_objbounds_cache; i++) {
        Z_Free(objbounds_cache[i].filename);
        free(objbounds_cache[i].bboxes);
        memset(&objbounds_cache[i], 0, sizeof(objbounds_cache[i]));
    }
    num_objbounds_cache = 0;
}

static void wrap_ClearObjectBoundsCached(void)
{
    free_objbounds_cache();
}

static void wrap_GetObjectBounds(const char *mdx_filename, kp_model_part_t *model_part)
{
    if (!model_part) {
        return;
    }
    memset(model_part->object_bounds, 0, sizeof(model_part->object_bounds));
    model_part->objectbounds_filename = NULL;

    if (!mdx_filename || !mdx_filename[0] || !kp_export ||
        !kp_export->GetNumObjectBounds || !kp_export->GetObjectBoundsPointer) {
        return;
    }

    for (int i = 0; i < num_objbounds_cache; i++) {
        if (objbounds_cache[i].filename &&
            Q_stricmp(objbounds_cache[i].filename, mdx_filename) == 0) {
            memcpy(model_part->object_bounds, objbounds_cache[i].object_bounds,
                   sizeof(model_part->object_bounds));
            model_part->objectbounds_filename = objbounds_cache[i].filename;
            return;
        }
    }

    if (num_objbounds_cache >= KP_MAX_OBJBOUNDS_FILES) {
        Com_WPrintf("Kingpin GetObjectBounds: cache full for %s\n", mdx_filename);
        return;
    }

    void *raw = NULL;
    int filelen = FS_LoadFile(mdx_filename, &raw);
    if (!raw || filelen <= 0) {
        if (raw) {
            FS_FreeFile(raw);
        }
        Com_DPrintf("Kingpin GetObjectBounds: couldn't load %s\n", mdx_filename);
        return;
    }

    mdx_object_bounds_t bounds;
    int ret = MDX_LoadObjectBoundsFromBuffer(raw, (size_t)filelen, &bounds);
    FS_FreeFile(raw);
    if (ret < 0) {
        Com_WPrintf("Kingpin GetObjectBounds: invalid MDX %s (%s)\n",
                    mdx_filename, Com_GetLastError());
        return;
    }

    int32_t *num_ptr = kp_export->GetNumObjectBounds();
    void **ptr_table = (void **)kp_export->GetObjectBoundsPointer();
    if (!num_ptr || !ptr_table ||
        *num_ptr < 0 || *num_ptr + (int32_t)bounds.num_subobjects >= KP_MAX_OBJECT_BOUNDS) {
        Com_WPrintf("Kingpin GetObjectBounds: object bounds table exhausted for %s\n", mdx_filename);
        MDX_FreeObjectBounds(&bounds);
        return;
    }

    kp_objbounds_entry_t *entry = &objbounds_cache[num_objbounds_cache++];
    memset(entry, 0, sizeof(*entry));
    entry->filename = Z_CopyString(mdx_filename);
    entry->bboxes = bounds.bboxes; /* transfer ownership */

    for (uint32_t s = 0; s < bounds.num_subobjects && s < KP_MAX_MODELPART_OBJECTS; s++) {
        ptr_table[*num_ptr] = &entry->bboxes[(size_t)s * (size_t)bounds.num_frames];
        entry->object_bounds[s] = ++(*num_ptr); /* 1-based index into g_objbnds[] */
    }

    memcpy(model_part->object_bounds, entry->object_bounds, sizeof(model_part->object_bounds));
    model_part->objectbounds_filename = entry->filename;
}

static void kp_build_import_table(kp_game_import_t *dst, bool demo_48_slot);

static kp_cvar_t *wrap_StopRender_or_demo_cvar(const char *var_name, const char *value, int32_t flags)
{
    if (kp_in_init && !kp_demo_import_abi && kp_get_api_fn) {
        static kp_game_import_t kgi_demo;
        kp_demo_import_abi = true;
        kp_build_import_table(&kgi_demo, true);
        Com_DPrintf("Kingpin Demo 48-slot game_import_t ABI detected (no StopRender slot)\n");
        kp_export = kp_get_api_fn(&kgi_demo);
        return wrap_cvar(var_name, value, flags);
    }
    return NULL;
}

static void wrap_SaveCurrentGame(void)
{
    if (svs.maxclients <= 1 && sv.state == ss_game) {
        Cbuf_AddText(&cmd_buffer, "save current\n");
    }
}

/* -------------------------------------------------------------------------
 * Print / sound / configstring / collision / networking import wrappers
 * ------------------------------------------------------------------------- */

static void wrap_bprintf(int32_t printlevel, const char *fmt, ...)
{
    char buf[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    game_import.Broadcast_Print((print_type_t)printlevel, buf);
}

static void wrap_dprintf(const char *fmt, ...)
{
    char buf[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    game_import.Com_Print(buf);
}

static void wrap_cprintf(kp_edict_t *ent, int32_t printlevel, const char *fmt, ...)
{
    char buf[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    game_import.Client_Print(translate_edict_from_game(ent), (print_type_t)printlevel, buf);
}

static void wrap_centerprintf(kp_edict_t *ent, const char *fmt, ...)
{
    char buf[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    game_import.Center_Print(translate_edict_from_game(ent), buf);
}

static char kp_active_temp_file[MAX_OSPATH];
static char kp_active_temp_dir[MAX_OSPATH];

static void kp_cleanup_active_temp_save(void)
{
    if (kp_active_temp_file[0]) {
        os_unlink(kp_active_temp_file);
        kp_active_temp_file[0] = '\0';
    }
    if (kp_active_temp_dir[0]) {
        os_rmdir(kp_active_temp_dir);
        kp_active_temp_dir[0] = '\0';
    }
}

static void wrap_error(const char *fmt, ...)
{
    char buf[MAX_STRING_CHARS];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    in_read_level = false;
    kp_in_init = false;
    kp_cleanup_active_temp_save();
    kp_cwd_restore_all();
    game_import.Com_Error(buf);
}

float KP_SV_GetEdictVoicePitch(int entnum)
{
    if (kp_demo_import_abi || !kp_export || !kp_edicts_ptr() || entnum < 0 || entnum >= kp_max_edicts_val()) {
        return 1.0f;
    }
    const kp_edict_t *ke = KP_EDICT_NUM(entnum);
    if (ke->voice_pitch > 0.05f && ke->voice_pitch <= 4.0f) {
        return ke->voice_pitch;
    }
    return 1.0f;
}

static void wrap_sound(kp_edict_t *ent, int32_t channel, int32_t soundindex,
                       float volume, float attenuation, float timeofs)
{
    edict_t *se = translate_edict_from_game(ent);
    if (!se) {
        return;
    }
    sync_single_edict_game_to_server(NUM_FOR_KP_EDICT(ent));
    KP_SV_StartSound(NULL, se, channel, soundindex, volume, attenuation, timeofs);
}

static void wrap_positioned_sound(vec3_t origin, kp_edict_t *ent, int32_t channel,
                                  int32_t soundindex, float volume, float attenuation, float timeofs)
{
    edict_t *se = translate_edict_from_game(ent);
    if (!se) {
        return;
    }
    sync_single_edict_game_to_server(NUM_FOR_KP_EDICT(ent));
    KP_SV_StartSound(origin, se, channel, soundindex, volume, attenuation, timeofs);
}

static void wrap_configstring(int32_t num, const char *string)
{
    // 1999 Kingpin Demo used MAX_SOUNDS=256 instead of Retail MAX_SOUNDS=384,
    // shifting all configstring ranges at/after CS_IMAGES (544 vs 672) by -128.
    // Normalize at the proxy boundary so engine storage and Protocol 31 wire
    // always use standard Retail Kingpin configstring indices (3104 total).
    if (kp_demo_import_abi && num >= (KP_CS_SOUNDS + 256)) {
        num += (KP_MAX_SOUNDS - 256);
    }
    if (num < 0 || num >= KP_MAX_CONFIGSTRINGS) {
        return;
    }
    game_import.configstring(num, string ? string : "");
}

static int32_t wrap_modelindex(const char *name)
{
    return game_import.modelindex(name);
}

static int32_t wrap_soundindex(const char *name)
{
    return game_import.soundindex(name);
}

static int32_t wrap_imageindex(const char *name)
{
    return game_import.imageindex(name);
}

static int32_t wrap_skinindex(int32_t modelindex, const char *name)
{
    if (modelindex <= 0 || modelindex >= KP_MAX_MODELS || !name || !name[0]) {
        return 0;
    }
    int cs_idx = KP_CS_MODELSKINS + modelindex;
    bool changed = false;
    int offset = KP_PackSkinIndex(sv.configstrings[cs_idx], CS_MAX_STRING_LENGTH_OLD, name, &changed);
    if (changed && sv.state != ss_loading) {
        size_t len = strlen(sv.configstrings[cs_idx]);
        SZ_Clear(&msg_write);
        KP_WriteConfigstring(&msg_write, cs_idx, sv.configstrings[cs_idx], len);
        // Retail Kingpin protocol appends the newly added skin token length byte
        // on dynamic post-load CS_MODELSKINS updates.
        MSG_WriteByte((int)strlen(name));
        client_t *cl;
        FOR_EACH_CLIENT(cl) {
            if (cl->state != cs_spawned) {
                continue;
            }
            SV_ClientAddMessage(cl, MSG_RELIABLE);
        }
        SZ_Clear(&msg_write);
    }
    return offset;
}

static void wrap_setmodel(kp_edict_t *ent, const char *name)
{
    edict_t *se = translate_edict_from_game(ent);
    if (!se) {
        return;
    }
    int idx = NUM_FOR_KP_EDICT(ent);
    sync_single_edict_game_to_server(idx);
    game_import.setmodel(se, name);
    if (kp_demo_import_abi) {
        kp_edict_demo_t *de = (kp_edict_demo_t *)ent;
        de->s.modelindex = se->s.modelindex;
        VectorCopy(se->mins, de->mins);
        VectorCopy(se->maxs, de->maxs);
    } else {
        ent->s.modelindex = se->s.modelindex;
        VectorCopy(se->mins, ent->mins);
        VectorCopy(se->maxs, ent->maxs);
    }
    sync_single_edict_server_to_game(idx);
}

static void server_trace_to_kp(kp_trace_t *tr, const trace_t *str)
{
    memset(tr, 0, sizeof(*tr));
    tr->allsolid = str->allsolid ? 1 : 0;
    tr->startsolid = str->startsolid ? 1 : 0;
    tr->fraction = str->fraction;
    VectorCopy(str->endpos, tr->endpos);
    VectorCopy(str->plane.normal, tr->plane.normal);
    tr->plane.dist = str->plane.dist;
    tr->plane.type = str->plane.type;
    tr->plane.signbits = str->plane.signbits;
    if (str->surface) {
        tr->surface = (kp_csurface_t *)&str->surface->surface_v3;
    } else {
        tr->surface = &kp_null_surface;
    }
    tr->contents = str->contents;
    tr->ent = translate_edict_to_game(str->ent);
}

static kp_trace_t wrap_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end,
                             kp_edict_t *passent, int32_t contentmask)
{
    trace_t str = game_import.trace(start, mins, maxs, end,
                                    translate_edict_from_game(passent),
                                    (contents_t)contentmask);
    kp_trace_t tr;
    server_trace_to_kp(&tr, &str);
    return tr;
}

static int32_t wrap_pointcontents(vec3_t point)
{
    return (int32_t)game_import.pointcontents(point);
}

static kp_qboolean_t wrap_inPVS(vec3_t p1, vec3_t p2)
{
    return game_import.inPVS(p1, p2, true) ? 1 : 0;
}

static kp_qboolean_t wrap_inPHS(vec3_t p1, vec3_t p2)
{
    return game_import.inPHS(p1, p2, true) ? 1 : 0;
}

static void wrap_SetAreaPortalState(int32_t portalnum, kp_qboolean_t open)
{
    game_import.SetAreaPortalState(portalnum, open != 0);
}

static kp_qboolean_t wrap_AreasConnected(int32_t area1, int32_t area2)
{
    return game_import.AreasConnected(area1, area2) ? 1 : 0;
}

static void wrap_linkentity(kp_edict_t *ent)
{
    edict_t *se = translate_edict_from_game(ent);
    if (!se) {
        return;
    }
    int idx = NUM_FOR_KP_EDICT(ent);
    sync_single_edict_game_to_server(idx);
    game_import.linkentity(se);
    sync_single_edict_server_to_game(idx);
    (void)in_read_level;
}

static void wrap_unlinkentity(kp_edict_t *ent)
{
    edict_t *se = translate_edict_from_game(ent);
    if (!se) {
        return;
    }
    game_import.unlinkentity(se);
    sync_single_edict_server_to_game(NUM_FOR_KP_EDICT(ent));
}

static int32_t wrap_BoxEdicts(vec3_t mins, vec3_t maxs, kp_edict_t **glist,
                              int32_t maxcount, int32_t areatype)
{
    if (!glist || maxcount <= 0) {
        return 0;
    }
    if (maxcount > (int32_t)game_export.max_edicts) {
        maxcount = (int32_t)game_export.max_edicts;
    }
    edict_t *stack_buf[256];
    edict_t **list = stack_buf;
    if (maxcount > (int32_t)q_countof(stack_buf)) {
        list = (edict_t **)Z_Malloc((size_t)maxcount * sizeof(*list));
    }
    size_t num = game_import.BoxEdicts(mins, maxs, list, (size_t)maxcount, areatype, NULL, NULL);
    int32_t out = (int32_t)min(num, (size_t)maxcount);
    for (int32_t i = 0; i < out; i++) {
        glist[i] = translate_edict_to_game(list[i]);
    }
    if (list != stack_buf) {
        Z_Free(list);
    }
    return out;
}

static void wrap_Pmove(kp_pmove_t *pmove)
{
    Kingpin_Pmove(pmove, sv_airaccelerate ? sv_airaccelerate->value : 0.0f);
}

static void kp_normalize_demo_svc_msg(void)
{
    if (!kp_demo_import_abi || msg_write.cursize < 2) {
        return;
    }
    // 1999 Kingpin Demo gamex86.dll predates Retail TE_GUNSHOT_VISIBLE (enum 1),
    // so Demo TE_BLOOD..TE_SFXFIRET (1..57) are shifted by -1 relative to Retail
    // Protocol 31 (2..58). Normalize at the proxy boundary so the wire/demo
    // stream stays standard Protocol 31.
    if (msg_write.data[0] == KP_SVC_TEMP_ENTITY &&
        msg_write.data[1] >= 1 && msg_write.data[1] < KP_TE_SFXFIRET) {
        msg_write.data[1]++;
    }
}

static void wrap_multicast(vec3_t origin, multicast_t to)
{
    kp_normalize_demo_svc_msg();
    bool reliable = false;
    if ((int)to >= 3) {
        reliable = true;
        to = (multicast_t)((int)to - 3);
    }
    game_import.multicast(origin, to, reliable);
}

static void wrap_unicast(kp_edict_t *ent, kp_qboolean_t reliable)
{
    edict_t *se = translate_edict_from_game(ent);
    if (!se) {
        SZ_Clear(&msg_write);
        return;
    }
    kp_normalize_demo_svc_msg();
    game_import.unicast(se, reliable != 0, 0);
}

static void wrap_WriteChar(int32_t c)        { game_import.WriteChar(c); }
static void wrap_WriteByte(int32_t c)        { game_import.WriteByte(c); }
static void wrap_WriteShort(int32_t c)       { game_import.WriteShort(c); }
static void wrap_WriteLong(int32_t c)        { game_import.WriteLong(c); }
static void wrap_WriteFloat(float f)         { game_import.WriteFloat(f); }
static void wrap_WriteString(const char *s)  { game_import.WriteString(s ? s : ""); }
static void wrap_WritePosition(vec3_t pos)
{
    vec3_t zero = { 0.0f, 0.0f, 0.0f };
    game_import.WritePosition(pos ? pos : zero);
}
static void wrap_WriteDir(vec3_t dir)
{
    vec3_t zero = { 0.0f, 0.0f, 0.0f };
    game_import.WriteDir(dir ? dir : zero);
}
static void wrap_WriteAngle(float f)         { game_import.WriteAngle(f); }

static void *wrap_TagMalloc(int32_t size, int32_t tag)
{
    return game_import.TagMalloc((size_t)max(size, 0), tag);
}

static void wrap_TagFree(void *block)        { game_import.TagFree(block); }
static void wrap_FreeTags(int32_t tag)       { game_import.FreeTags(tag); }

static int32_t wrap_argc(void)               { return game_import.argc(); }
static char *wrap_argv(int32_t n)            { return (char *)game_import.argv(n); }
static char *wrap_args(void)                 { return (char *)game_import.args(); }
static void wrap_AddCommandString(const char *text) { game_import.AddCommandString(text); }
static void wrap_DebugGraph(float value, int32_t color) { (void)value; (void)color; }

/* -------------------------------------------------------------------------
 * Base85 temp-file savegame wrappers (supports full 3104 configstrings)
 * ------------------------------------------------------------------------- */

static char *kp_make_temp_directory(void)
{
    char path[MAX_OSPATH];
    for (int attempt = 0; attempt < 64; attempt++) {
        Q_snprintf(path, sizeof(path), "%s/save/.kptmp_%u_%d",
                   fs_gamedir, (unsigned)Sys_Milliseconds(), attempt);
        if (FS_CreatePath(va("%s/x", path)) == 0) {
            return Z_CopyString(path);
        }
    }
    return NULL;
}

static char *kp_read_as_base85(const char *fn, size_t *out_size)
{
    FILE *f = fopen(fn, "rb");
    if (!f) {
        kp_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "kingpin_proxy: couldn't open %s for reading", fn);
    }

    struct base85_context_t ctx;
    ascii85_context_init(&ctx);

    uint8_t buf[1024];
    while (!feof(f)) {
        size_t num_read = fread(buf, 1, sizeof(buf), f);
        if (num_read == 0 && ferror(f)) {
            fclose(f);
            ascii85_context_destroy(&ctx);
            kp_cleanup_active_temp_save();
            Com_Error(ERR_DROP, "kingpin_proxy: read error on %s", fn);
        }
        if (num_read > 0) {
            ascii85_encode(buf, num_read, &ctx);
        }
    }
    fclose(f);

    ascii85_encode_last(&ctx);

    size_t enc_len = 0;
    const uint8_t *encoded = ascii85_get_output(&ctx, &enc_len);
    char *result = (char *)Z_Malloc(enc_len + 1u);
    if (enc_len > 0 && encoded) {
        memcpy(result, encoded, enc_len);
    }
    result[enc_len] = '\0';
    ascii85_context_destroy(&ctx);

    if (out_size) {
        *out_size = enc_len;
    }
    return result;
}

static void kp_write_from_base85(const char *fn, const char *b85)
{
    FILE *f = fopen(fn, "wb");
    if (!f) {
        kp_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "kingpin_proxy: couldn't open %s for writing", fn);
    }

    struct base85_context_t ctx;
    ascii85_context_init(&ctx);

    size_t len = b85 ? strlen(b85) : 0;
    if (len > 0) {
        ascii85_decode((const uint8_t *)b85, len, &ctx);
    }
    ascii85_decode_last(&ctx);

    size_t data_size = 0;
    const uint8_t *data = ascii85_get_output(&ctx, &data_size);
    if (data_size > 0 && fwrite(data, 1, data_size, f) != data_size) {
        fclose(f);
        ascii85_context_destroy(&ctx);
        kp_cleanup_active_temp_save();
        Com_Error(ERR_DROP, "kingpin_proxy: write error on %s", fn);
    }
    fclose(f);
    ascii85_context_destroy(&ctx);
}

/* -------------------------------------------------------------------------
 * game_export_t entry points wrapping Kingpin's kp_game_export_t
 * ------------------------------------------------------------------------- */

static void wrap_PreInit(void)
{
    sync_all_cvars_to_kp();
}

static void wrap_Init(void)
{
    sync_all_cvars_to_kp();
    kp_cwd_push_basedir();
    kp_in_init = true;
    kp_export->Init();
    kp_in_init = false;
    kp_cwd_pop();

    Com_DPrintf("Kingpin InitGame complete: edicts=%p edict_size=%d num_edicts=%d max_edicts=%d (demo_abi=%d)\n",
                (void *)kp_edicts_ptr(), kp_edict_size_val(),
                kp_num_edicts_val(), kp_max_edicts_val(), kp_demo_import_abi ? 1 : 0);

    int max_e = kp_max_edicts_val();
    if (max_e <= 0 || max_e > KP_MAX_EDICTS) {
        Com_Error(ERR_DROP, "kingpin_proxy: invalid max_edicts %d", max_e);
    }

    Z_Free(server_edicts);
    Z_Free(server_clients);
    server_edicts = (edict_t *)Z_TagMallocz((size_t)max_e * sizeof(*server_edicts), TAG_SERVER);
    server_max_clients = svs.maxclients;
    server_clients = (gclient_t *)Z_TagMallocz((size_t)max(server_max_clients, 1) * sizeof(*server_clients), TAG_SERVER);

    game_export.edicts = server_edicts;
    game_export.edict_size = (int)sizeof(edict_t);
    game_export.max_edicts = max_e;
    game_export.num_edicts = kp_num_edicts_val();

    for (int i = 0; i < max_e; i++) {
        server_edicts[i].s.number = i;
    }

    sync_edicts_game_to_server();
}

static void wrap_Shutdown(void)
{
    kp_cleanup_active_temp_save();
    kp_cwd_restore_all();
    if (kp_export && kp_export->Shutdown) {
        kp_cwd_push_basedir();
        kp_export->Shutdown();
        kp_cwd_pop();
    }
    free_objbounds_cache();
    KP_SV_ClearLevelState();

    Z_Free(server_edicts);
    server_edicts = NULL;
    Z_Free(server_clients);
    server_clients = NULL;
    server_max_clients = 0;

    memset(shadow_cvars, 0, sizeof(shadow_cvars));
    num_shadow_cvars = 0;
    kp_export = NULL;
}

static void wrap_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    sync_all_cvars_to_kp();
    sync_edicts_server_to_game();
    kp_cwd_push_basedir();
    kp_export->SpawnEntities(mapname, entstring, spawnpoint);
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static char *wrap_WriteGameJson(bool autosave, size_t *json_size)
{
    sync_all_cvars_to_kp();
    sync_edicts_server_to_game();

    kp_cleanup_active_temp_save();
    char *save_dir = kp_make_temp_directory();
    if (!save_dir) {
        Com_Error(ERR_DROP, "kingpin_proxy: couldn't create temp dir for WriteGame");
    }
    Q_strlcpy(kp_active_temp_dir, save_dir, sizeof(kp_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kp_active_temp_file, sizeof(kp_active_temp_file), "%s/game.ssv", kp_active_temp_dir);

    kp_cwd_push_basedir();
    kp_export->WriteGame(kp_active_temp_file, autosave ? 1 : 0);
    kp_cwd_pop();

    char *result = kp_read_as_base85(kp_active_temp_file, json_size);
    kp_cleanup_active_temp_save();
    return result;
}

static void wrap_ReadGameJson(const char *json)
{
    sync_all_cvars_to_kp();

    kp_cleanup_active_temp_save();
    char *save_dir = kp_make_temp_directory();
    if (!save_dir) {
        Com_Error(ERR_DROP, "kingpin_proxy: couldn't create temp dir for ReadGame");
    }
    Q_strlcpy(kp_active_temp_dir, save_dir, sizeof(kp_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kp_active_temp_file, sizeof(kp_active_temp_file), "%s/game.ssv", kp_active_temp_dir);
    kp_write_from_base85(kp_active_temp_file, json);

    kp_cwd_push_basedir();
    kp_export->ReadGame(kp_active_temp_file);
    kp_cwd_pop();

    kp_cleanup_active_temp_save();
    sync_edicts_game_to_server();
}

static char *wrap_WriteLevelJson(bool transition, size_t *json_size)
{
    (void)transition;
    sync_all_cvars_to_kp();
    sync_edicts_server_to_game();

    kp_cleanup_active_temp_save();
    char *save_dir = kp_make_temp_directory();
    if (!save_dir) {
        Com_Error(ERR_DROP, "kingpin_proxy: couldn't create temp dir for WriteLevel");
    }
    Q_strlcpy(kp_active_temp_dir, save_dir, sizeof(kp_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kp_active_temp_file, sizeof(kp_active_temp_file), "%s/level.sav", kp_active_temp_dir);

    kp_cwd_push_basedir();
    kp_export->WriteLevel(kp_active_temp_file);
    kp_cwd_pop();

    char *result = kp_read_as_base85(kp_active_temp_file, json_size);
    kp_cleanup_active_temp_save();
    return result;
}

static void wrap_ReadLevelJson(const char *json)
{
    sync_all_cvars_to_kp();

    kp_cleanup_active_temp_save();
    char *save_dir = kp_make_temp_directory();
    if (!save_dir) {
        Com_Error(ERR_DROP, "kingpin_proxy: couldn't create temp dir for ReadLevel");
    }
    Q_strlcpy(kp_active_temp_dir, save_dir, sizeof(kp_active_temp_dir));
    Z_Free(save_dir);
    Q_snprintf(kp_active_temp_file, sizeof(kp_active_temp_file), "%s/level.sav", kp_active_temp_dir);
    kp_write_from_base85(kp_active_temp_file, json);

    in_read_level = true;
    kp_cwd_push_basedir();
    kp_export->ReadLevel(kp_active_temp_file);
    kp_cwd_pop();
    in_read_level = false;

    kp_cleanup_active_temp_save();
    sync_edicts_game_to_server();
}

static bool wrap_CanSave(void)
{
    return true;
}

static bool wrap_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    sync_all_cvars_to_kp();
    kp_edict_t *ke = translate_edict_to_game(ent);
    if (!ke) {
        return false;
    }
    kp_cwd_push_basedir();
    kp_qboolean_t ok = kp_export->ClientConnect(ke, userinfo);
    kp_cwd_pop();
    sync_single_edict_game_to_server(NUM_FOR_KP_EDICT(ke));
    return ok != 0;
}

static void wrap_ClientBegin(edict_t *ent)
{
    sync_all_cvars_to_kp();
    kp_edict_t *ke = translate_edict_to_game(ent);
    if (!ke) {
        return;
    }
    kp_cwd_push_basedir();
    kp_export->ClientBegin(ke);
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static void wrap_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    sync_all_cvars_to_kp();
    kp_edict_t *ke = translate_edict_to_game(ent);
    if (!ke) {
        return;
    }
    char ui_copy[MAX_INFO_STRING];
    Q_strlcpy(ui_copy, userinfo ? userinfo : "", sizeof(ui_copy));
    kp_cwd_push_basedir();
    kp_export->ClientUserinfoChanged(ke, ui_copy);
    kp_cwd_pop();
    sync_single_edict_game_to_server(NUM_FOR_KP_EDICT(ke));
}

static void wrap_ClientDisconnect(edict_t *ent)
{
    sync_all_cvars_to_kp();
    kp_edict_t *ke = translate_edict_to_game(ent);
    if (!ke) {
        return;
    }
    kp_cwd_push_basedir();
    kp_export->ClientDisconnect(ke);
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static void wrap_ClientCommand(edict_t *ent)
{
    sync_all_cvars_to_kp();
    kp_edict_t *ke = translate_edict_to_game(ent);
    if (!ke) {
        return;
    }
    kp_cwd_push_basedir();
    kp_export->ClientCommand(ke);
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static void wrap_ClientThink(edict_t *ent, usercmd_t *cmd)
{
    sync_all_cvars_to_kp();
    kp_edict_t *ke = translate_edict_to_game(ent);
    if (!ke || !cmd) {
        return;
    }

    int idx = NUM_FOR_KP_EDICT(ke);
    sync_single_edict_server_to_game(idx);

    kp_usercmd_t kcmd;
    memset(&kcmd, 0, sizeof(kcmd));
    kcmd.msec = cmd->msec;
    kcmd.buttons = cmd->buttons & ~(BUTTON_JUMP | BUTTON_CROUCH);
    kcmd.angles[0] = (int16_t)ANGLE2SHORT(cmd->angles[0]);
    kcmd.angles[1] = (int16_t)ANGLE2SHORT(cmd->angles[1]);
    kcmd.angles[2] = (int16_t)ANGLE2SHORT(cmd->angles[2]);
    kcmd.forwardmove = (int16_t)Q_clipf(cmd->forwardmove, -32768.0f, 32767.0f);
    kcmd.sidemove = (int16_t)Q_clipf(cmd->sidemove, -32768.0f, 32767.0f);
    kcmd.upmove = 0;
    if (cmd->buttons & BUTTON_JUMP) {
        kcmd.upmove += 200;
    }
    if (cmd->buttons & BUTTON_CROUCH) {
        kcmd.upmove -= 200;
    }
    kcmd.impulse = 0;
    kcmd.lightlevel = SV_GetClientLightLevel(ent);

    kp_cwd_push_basedir();
    kp_export->ClientThink(ke, &kcmd);
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static void wrap_RunFrame(bool main_loop)
{
    (void)main_loop;
    sync_all_cvars_to_kp();
    sync_edicts_server_to_game();
    kp_cwd_push_basedir();
    kp_export->RunFrame();
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static void wrap_PrepFrame(void)
{
    if (!kp_export) {
        return;
    }
    int count = Q_clip(kp_num_edicts_val(), 0, kp_max_edicts_val());
    for (int i = 0; i < count; i++) {
        if (kp_demo_import_abi) {
            ((kp_edict_demo_t *)KP_EDICT_NUM(i))->s.event = 0;
        } else {
            KP_EDICT_NUM(i)->s.event = 0;
        }
        server_edicts[i].s.event = EV_NONE;
    }
}

static void wrap_ServerCommand(void)
{
    sync_all_cvars_to_kp();
    kp_cwd_push_basedir();
    kp_export->ServerCommand();
    kp_cwd_pop();
    sync_edicts_game_to_server();
}

static void *wrap_GetExtension(const char *name)
{
    (void)name;
    return NULL;
}

static void kp_build_import_table(kp_game_import_t *dst, bool demo_48_slot)
{
    memset(dst, 0, sizeof(*dst));
    dst->bprintf                 = wrap_bprintf;
    dst->dprintf                 = wrap_dprintf;
    dst->cprintf                 = wrap_cprintf;
    dst->centerprintf            = wrap_centerprintf;
    dst->sound                   = wrap_sound;
    dst->positioned_sound        = wrap_positioned_sound;
    dst->configstring            = wrap_configstring;
    dst->error                   = wrap_error;
    dst->modelindex              = wrap_modelindex;
    dst->soundindex              = wrap_soundindex;
    dst->imageindex              = wrap_imageindex;
    dst->skinindex               = wrap_skinindex;
    dst->setmodel                = wrap_setmodel;
    dst->trace                   = wrap_trace;
    dst->pointcontents           = wrap_pointcontents;
    dst->inPVS                   = wrap_inPVS;
    dst->inPHS                   = wrap_inPHS;
    dst->SetAreaPortalState      = wrap_SetAreaPortalState;
    dst->AreasConnected          = wrap_AreasConnected;
    dst->linkentity              = wrap_linkentity;
    dst->unlinkentity            = wrap_unlinkentity;
    dst->BoxEdicts               = wrap_BoxEdicts;
    dst->Pmove                   = wrap_Pmove;
    dst->multicast               = wrap_multicast;
    dst->unicast                 = wrap_unicast;
    dst->WriteChar               = wrap_WriteChar;
    dst->WriteByte               = wrap_WriteByte;
    dst->WriteShort              = wrap_WriteShort;
    dst->WriteLong               = wrap_WriteLong;
    dst->WriteFloat              = wrap_WriteFloat;
    dst->WriteString             = wrap_WriteString;
    dst->WritePosition           = wrap_WritePosition;
    dst->WriteDir                = wrap_WriteDir;
    dst->WriteAngle              = wrap_WriteAngle;
    dst->TagMalloc               = wrap_TagMalloc;
    dst->TagFree                 = wrap_TagFree;
    dst->FreeTags                = wrap_FreeTags;
    dst->ClearObjectBoundsCached = wrap_ClearObjectBoundsCached;

    if (demo_48_slot) {
        /* 1999 Kingpin Demo omitted StopRender (slot 38), shifting cvar..SaveCurrentGame down by 1 */
        void (**slots)(void) = (void (**)(void))dst;
        slots[38] = (void (*)(void))wrap_cvar;
        slots[39] = (void (*)(void))wrap_cvar_set;
        slots[40] = (void (*)(void))wrap_cvar_forceset;
        slots[41] = (void (*)(void))wrap_argc;
        slots[42] = (void (*)(void))wrap_argv;
        slots[43] = (void (*)(void))wrap_args;
        slots[44] = (void (*)(void))wrap_AddCommandString;
        slots[45] = (void (*)(void))wrap_DebugGraph;
        slots[46] = (void (*)(void))wrap_GetObjectBounds;
        slots[47] = (void (*)(void))wrap_SaveCurrentGame;
        slots[48] = NULL;
    } else {
        dst->StopRender          = (void (*)(void))wrap_StopRender_or_demo_cvar;
        dst->cvar                = wrap_cvar;
        dst->cvar_set            = wrap_cvar_set;
        dst->cvar_forceset       = wrap_cvar_forceset;
        dst->argc                = wrap_argc;
        dst->argv                = wrap_argv;
        dst->args                = wrap_args;
        dst->AddCommandString    = wrap_AddCommandString;
        dst->DebugGraph          = wrap_DebugGraph;
        dst->GetObjectBounds     = wrap_GetObjectBounds;
        dst->SaveCurrentGame     = wrap_SaveCurrentGame;
    }
}

game_export_t *GetKingpinProxy(game_import_t *import, void *kp_entry, int *out_apiversion)
{
    if (out_apiversion) {
        *out_apiversion = 0;
    }
    if (!import || !kp_entry) {
        return NULL;
    }

    game_import = *import;
    kp_get_api_fn = (kp_get_game_api_t)kp_entry;
    kp_in_init = false;
    kp_demo_import_abi = false;
    memset(shadow_cvars, 0, sizeof(shadow_cvars));
    num_shadow_cvars = 0;
    free_objbounds_cache();

    static kp_game_import_t kgi;
    kp_build_import_table(&kgi, false);

    kp_cwd_push_basedir();
    kp_export = kp_get_api_fn(&kgi);
    kp_cwd_pop();

    if (!kp_export) {
        return NULL;
    }
    if (out_apiversion) {
        *out_apiversion = kp_export->apiversion;
    }
    if (kp_export->apiversion != KP_GAME_API_VERSION) {
        kp_export = NULL;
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
    game_export.ClientConnect         = wrap_ClientConnect;
    game_export.ClientBegin           = wrap_ClientBegin;
    game_export.ClientUserinfoChanged = wrap_ClientUserinfoChanged;
    game_export.ClientDisconnect      = wrap_ClientDisconnect;
    game_export.ClientCommand         = wrap_ClientCommand;
    game_export.ClientThink           = wrap_ClientThink;
    game_export.RunFrame              = wrap_RunFrame;
    game_export.PrepFrame             = wrap_PrepFrame;
    game_export.ServerCommand         = wrap_ServerCommand;
    game_export.GetExtension          = wrap_GetExtension;

    return &game_export;
}

/* =========================================================================
 * Server-side Kingpin Protocol 31/32 snapshot & messaging bridge
 * ========================================================================= */

static void kp_sv_ensure_buffers(void)
{
    if (!kp_sv_baselines) {
        kp_sv_baselines = (kp_net_entity_t *)calloc(KP_MAX_EDICTS, sizeof(*kp_sv_baselines));
    }
    if (svs.maxclients > 0 && (!kp_sv_clients || kp_sv_max_clients != svs.maxclients)) {
        if (kp_sv_clients) {
            for (int i = 0; i < kp_sv_max_clients; i++) {
                free(kp_sv_clients[i].entities);
            }
            free(kp_sv_clients);
        }
        kp_sv_max_clients = svs.maxclients;
        kp_sv_clients = (kp_sv_client_state_t *)calloc((size_t)kp_sv_max_clients, sizeof(*kp_sv_clients));
        for (int i = 0; i < kp_sv_max_clients; i++) {
            kp_sv_clients[i].num_entities = MAX_PARSE_ENTITIES;
            kp_sv_clients[i].entities = (kp_net_entity_t *)calloc(MAX_PARSE_ENTITIES, sizeof(kp_net_entity_t));
        }
    }
}

void KP_SV_ClearLevelState(void)
{
    free(kp_sv_baselines);
    kp_sv_baselines = NULL;
    if (kp_sv_clients) {
        for (int i = 0; i < kp_sv_max_clients; i++) {
            free(kp_sv_clients[i].entities);
        }
        free(kp_sv_clients);
        kp_sv_clients = NULL;
        kp_sv_max_clients = 0;
    }
}

void KP_SV_CreateBaselines(client_t *client)
{
    (void)client;
    kp_sv_ensure_buffers();
    if (!kp_sv_baselines || !kp_export) {
        return;
    }
    memset(kp_sv_baselines, 0, KP_MAX_EDICTS * sizeof(*kp_sv_baselines));
    int count = Q_clip(kp_num_edicts_val(), 0, kp_max_edicts_val());
    for (int e = 1; e < count; e++) {
        const kp_edict_t *ke = KP_EDICT_NUM(e);
        if (kp_demo_import_abi) {
            const kp_edict_demo_t *de = (const kp_edict_demo_t *)ke;
            if (!de->inuse) {
                continue;
            }
            if (!de->s.modelindex && !de->s.sound && !de->s.effects && de->s.num_parts <= 0) {
                continue;
            }
            KP_EntityFromDemoABI(&kp_sv_baselines[e], &de->s);
        } else {
            if (!ke->inuse) {
                continue;
            }
            if (!ke->s.modelindex && !ke->s.sound && !ke->s.effects && ke->s.num_parts <= 0) {
                continue;
            }
            KP_EntityFromABI(&kp_sv_baselines[e], &ke->s);
        }
        kp_sv_baselines[e].number = e;
        VectorCopy(kp_sv_baselines[e].origin, kp_sv_baselines[e].old_origin);
    }
}

void KP_SV_WriteServerData(client_t *client)
{
    if (!client) {
        return;
    }
    int proto = (client->protocol == PROTOCOL_VERSION_KINGPIN_EXT)
                    ? PROTOCOL_VERSION_KINGPIN_EXT
                    : PROTOCOL_VERSION_KINGPIN;
    int clientnum = (sv.state == ss_pic || sv.state == ss_cinematic) ? -1 : client->infonum;
    SZ_Clear(&msg_write);
    KP_WriteServerData(&msg_write, proto, client->spawncount, false,
                       client->gamedir ? client->gamedir : "",
                       clientnum, client->configstrings[KP_CS_NAME]);
    SV_ClientAddMessage(client, MSG_RELIABLE | MSG_CLEAR);
}

void KP_SV_WriteGamestate(client_t *client)
{
    if (!client) {
        return;
    }
    kp_sv_ensure_buffers();

    // Flush configstrings in safe chunks that fit inside client->netchan.message
    SZ_Clear(&msg_write);
    for (int i = 0; i < KP_MAX_CONFIGSTRINGS; i++) {
        const char *str = client->configstrings[i];
        if (!str || !str[0]) {
            continue;
        }

        size_t len = 0;
        if (i == KP_CS_STATUSBAR) {
            size_t max_sb = Com_ConfigstringSize(client->csr, KP_CS_STATUSBAR);
            size_t cap = max_sb > 0 ? max_sb - 1 : 0;
            if (cap > MAX_PACKETLEN_WRITABLE_DEFAULT - 16) {
                cap = MAX_PACKETLEN_WRITABLE_DEFAULT - 16;
            }
            len = strnlen(str, cap);
        } else {
            len = Q_strnlen(str, CS_MAX_STRING_LENGTH_OLD - 1);
        }

        if (msg_write.cursize + len + 16 > MAX_PACKETLEN_WRITABLE_DEFAULT) {
            SV_ClientAddMessage(client, MSG_RELIABLE | MSG_CLEAR);
        }

        KP_WriteConfigstring(&msg_write, i, str, len);

        if (i == KP_CS_STATUSBAR) {
            // Skip spill slots 8..28 since slot 7 already transmitted full statusbar
            i = KP_CS_SERVER_VERSION - 1;
        }
    }

    if (kp_sv_baselines) {
        for (int e = 1; e < KP_MAX_EDICTS; e++) {
            if (!kp_sv_baselines[e].number) {
                continue;
            }
            if (msg_write.cursize + 256 > MAX_PACKETLEN_WRITABLE_DEFAULT) {
                SV_ClientAddMessage(client, MSG_RELIABLE | MSG_CLEAR);
            }
            KP_WriteSpawnBaseline(&msg_write, &kp_sv_baselines[e]);
        }
    }

    if (msg_write.cursize > 0) {
        SV_ClientAddMessage(client, MSG_RELIABLE | MSG_CLEAR);
    }
}

void KP_SV_BuildClientFrame(client_t *client, const client_frame_t *frame)
{
    if (!client || !frame || !kp_export) {
        return;
    }
    kp_sv_ensure_buffers();
    if (!kp_sv_clients || client->number < 0 || client->number >= kp_sv_max_clients) {
        return;
    }

    kp_sv_client_state_t *kcs = &kp_sv_clients[client->number];
    kp_sv_client_frame_t *kf = &kcs->frames[client->framenum & UPDATE_MASK];
    memset(kf, 0, sizeof(*kf));
    kf->valid = true;
    kf->framenum = client->framenum;
    kf->areabytes = Q_clip(frame->areabytes, 0, MAX_MAP_AREA_BYTES);
    if (kf->areabytes > 0) {
        memcpy(kf->areabits, frame->areabits, (size_t)kf->areabytes);
    }

    int cl_entnum = frame->clientNum + 1;
    if (cl_entnum >= 1 && cl_entnum < kp_max_edicts_val()) {
        const kp_edict_t *cl_ke = KP_EDICT_NUM(cl_entnum);
        const kp_gclient_t *cl_gc = kp_demo_import_abi ? ((const kp_edict_demo_t *)cl_ke)->client : cl_ke->client;
        if (cl_gc) {
            KP_PlayerStateFromABI(&kf->ps, &cl_gc->ps);
            if (kp_demo_import_abi) {
                int16_t ps_str = kf->ps.stats[KP_STAT_PICKUP_STRING];
                if (ps_str >= (KP_CS_SOUNDS + 256) && ps_str < KP_MAX_CONFIGSTRINGS - (KP_MAX_SOUNDS - 256)) {
                    kf->ps.stats[KP_STAT_PICKUP_STRING] = (int16_t)(ps_str + (KP_MAX_SOUNDS - 256));
                }
            }
        }
    }

    kf->first_entity = kcs->next_entity;
    kf->num_entities = 0;

    for (int i = 0; i < frame->num_entities; i++) {
        const server_entity_packed_t *pe =
            &client->entities[(frame->first_entity + (unsigned)i) & (client->num_entities - 1)];
        int e = pe->number;
        if (e <= 0 || e >= kp_max_edicts_val()) {
            continue;
        }
        const kp_edict_t *ke = KP_EDICT_NUM(e);
        kp_net_entity_t *dst = &kcs->entities[kcs->next_entity & (kcs->num_entities - 1)];
        const kp_edict_t *owner_ptr;
        if (kp_demo_import_abi) {
            const kp_edict_demo_t *de = (const kp_edict_demo_t *)ke;
            KP_EntityFromDemoABI(dst, &de->s);
            owner_ptr = (const kp_edict_t *)de->owner;
        } else {
            KP_EntityFromABI(dst, &ke->s);
            owner_ptr = ke->owner;
        }
        dst->number = e;
        if (e == frame->clientNum + 1 && ke != translate_edict_to_game(client->edict)) {
            dst->modelindex = 0;
        }
        if (owner_ptr == translate_edict_to_game(client->edict)) {
            dst->solid = 0;
        }
        kcs->next_entity++;
        kf->num_entities++;
    }
}

bool KP_SV_WriteFrameToClient(client_t *client, unsigned maxsize)
{
    if (!client) {
        return false;
    }
    kp_sv_ensure_buffers();
    if (!kp_sv_clients || client->number < 0 || client->number >= kp_sv_max_clients) {
        return false;
    }

    kp_sv_client_state_t *kcs = &kp_sv_clients[client->number];
    const kp_sv_client_frame_t *frame = &kcs->frames[client->framenum & UPDATE_MASK];
    const kp_sv_client_frame_t *oldframe = NULL;
    int lastframe = -1;

    if (client->lastframe > 0 && client->framenum - client->lastframe < UPDATE_BACKUP) {
        const kp_sv_client_frame_t *cand = &kcs->frames[client->lastframe & UPDATE_MASK];
        if (cand->valid && cand->framenum == client->lastframe &&
            kcs->next_entity - cand->first_entity < kcs->num_entities - 128u) {
            oldframe = cand;
            lastframe = client->lastframe;
        }
    }

    SZ_Clear(&msg_write);
    MSG_WriteByte(KP_SVC_FRAME);
    MSG_WriteLong(client->framenum);
    MSG_WriteLong(lastframe);
    MSG_WriteByte(client->suppress_count);
    client->suppress_count = 0;
    client->frameflags = 0;

    MSG_WriteByte(frame->areabytes);
    if (frame->areabytes > 0) {
        MSG_WriteData(frame->areabits, (size_t)frame->areabytes);
    }

    KP_WriteDeltaPlayerstate(&msg_write, oldframe ? &oldframe->ps : NULL, &frame->ps);

    MSG_WriteByte(KP_SVC_PACKETENTITIES);

    int from_num = oldframe ? oldframe->num_entities : 0;
    int oldindex = 0;
    int newindex = 0;
    const unsigned mask = kcs->num_entities - 1u;

    while (newindex < frame->num_entities || oldindex < from_num) {
        if (msg_write.cursize + 160 > maxsize) {
            return false;
        }

        const kp_net_entity_t *newent = NULL;
        const kp_net_entity_t *oldent = NULL;
        int newnum = 9999;
        int oldnum = 9999;

        if (newindex < frame->num_entities) {
            newent = &kcs->entities[(frame->first_entity + (unsigned)newindex) & mask];
            newnum = newent->number;
        }
        if (oldindex < from_num) {
            oldent = &kcs->entities[(oldframe->first_entity + (unsigned)oldindex) & mask];
            oldnum = oldent->number;
        }

        if (newnum == oldnum) {
            KP_WriteDeltaEntity(&msg_write, oldent, newent, false,
                                newent->number <= svs.maxclients);
            oldindex++;
            newindex++;
        } else if (newnum < oldnum) {
            const kp_net_entity_t *base = (kp_sv_baselines && newnum > 0 && newnum < KP_MAX_EDICTS)
                                              ? &kp_sv_baselines[newnum]
                                              : NULL;
            KP_WriteDeltaEntity(&msg_write, base, newent, true, true);
            newindex++;
        } else {
            KP_WriteRemoveEntity(&msg_write, oldnum);
            oldindex++;
        }
    }

    MSG_WriteShort(0);
    return !msg_write.overflowed && msg_write.cursize <= maxsize;
}

void KP_SV_WriteSvcMessage(client_t *client, const q2proto_svc_message_t *msg)
{
    (void)client;
    if (!msg) {
        return;
    }

    switch (msg->type) {
    case Q2P_SVC_NOP:
        KP_WriteNop(&msg_write);
        break;
    case Q2P_SVC_DISCONNECT:
        KP_WriteDisconnect(&msg_write);
        break;
    case Q2P_SVC_RECONNECT:
        KP_WriteReconnect(&msg_write);
        break;
    case Q2P_SVC_PRINT:
        KP_WritePrint(&msg_write, msg->print.level, msg->print.string.str, msg->print.string.len);
        break;
    case Q2P_SVC_CENTERPRINT:
        KP_WriteCenterprint(&msg_write, msg->centerprint.message.str, msg->centerprint.message.len);
        break;
    case Q2P_SVC_STUFFTEXT:
        KP_WriteStufftext(&msg_write, msg->stufftext.string.str, msg->stufftext.string.len);
        break;
    case Q2P_SVC_CONFIGSTRING:
        KP_WriteConfigstring(&msg_write, msg->configstring.index,
                             msg->configstring.value.str, msg->configstring.value.len);
        break;
    case Q2P_SVC_DOWNLOAD:
        KP_WriteDownload(&msg_write, msg->download.size, msg->download.percent, msg->download.data);
        break;
    case Q2P_SVC_SOUND: {
        kp_net_sound_t snd;
        memset(&snd, 0, sizeof(snd));
        snd.flags = msg->sound.flags & (KP_SND_VOLUME | KP_SND_ATTENUATION | KP_SND_POS | KP_SND_ENT | KP_SND_OFFSET);
        snd.soundindex = (uint16_t)msg->sound.index;
        snd.volume = (float)msg->sound.volume * (1.0f / 255.0f);
        snd.attenuation = (float)msg->sound.attenuation * (1.0f / 64.0f);
        snd.timeofs = (float)msg->sound.timeofs * 0.001f;
        snd.entity = msg->sound.entity;
        snd.channel = msg->sound.channel;
        snd.has_ent = (snd.flags & KP_SND_ENT) != 0;
        snd.has_pos = (snd.flags & KP_SND_POS) != 0;
        if (snd.has_pos) {
            q2proto_var_coords_get_float(&msg->sound.pos, snd.pos);
        }
        snd.voice_pitch = snd.has_ent ? KP_SV_GetEdictVoicePitch(snd.entity) : 1.0f;
        KP_WriteSound(&msg_write, &snd);
        break;
    }
    default:
        break;
    }
}

void KP_SV_StartSound(const vec3_t origin, edict_t *edict, int channel,
                      int soundindex, float volume, float attenuation, float timeofs)
{
    if (!edict || soundindex < 0 || soundindex >= KP_MAX_SOUNDS) {
        return;
    }
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    if (attenuation < 0.0f) attenuation = 0.0f;
    if (attenuation > 3.98f) attenuation = 3.98f;
    if (timeofs < 0.0f) timeofs = 0.0f;
    if (timeofs > 0.255f) timeofs = 0.255f;

    int entnum = NUM_FOR_EDICT(edict);
    bool use_phs = true;
    if ((channel & 8) || attenuation == 0.0f) {
        use_phs = false;
    }
    bool reliable = (channel & 16) != 0;

    vec3_t origin_v;
    const float *pos = origin;
    if (!pos) {
        if (edict->solid == SOLID_BSP) {
            for (int i = 0; i < 3; i++) {
                origin_v[i] = edict->s.origin[i] + 0.5f * (edict->mins[i] + edict->maxs[i]);
            }
        } else {
            VectorCopy(edict->s.origin, origin_v);
        }
        pos = origin_v;
    }

    kp_net_sound_t snd;
    memset(&snd, 0, sizeof(snd));
    snd.soundindex = (uint16_t)soundindex;
    snd.volume = volume;
    snd.attenuation = attenuation;
    snd.timeofs = timeofs;
    snd.entity = entnum;
    snd.channel = channel & 7;
    snd.voice_pitch = KP_SV_GetEdictVoicePitch(entnum);

    if (fabsf(volume - 1.0f) > 0.004f) {
        snd.flags |= KP_SND_VOLUME;
    }
    if (fabsf(attenuation - 1.0f) > 0.015f) {
        snd.flags |= KP_SND_ATTENUATION;
    }
    if (timeofs > 0.0f) {
        snd.flags |= KP_SND_OFFSET;
    }
    snd.flags |= KP_SND_ENT;
    snd.has_ent = true;
    if ((edict->svflags & SVF_NOCLIENT) || edict->solid == SOLID_BSP || origin != NULL) {
        snd.flags |= KP_SND_POS;
        snd.has_pos = true;
        VectorCopy(pos, snd.pos);
    }

    SZ_Clear(&msg_write);
    KP_WriteSound(&msg_write, &snd);
    SV_Multicast(pos, use_phs ? MULTICAST_PHS : MULTICAST_ALL, reliable);
}
