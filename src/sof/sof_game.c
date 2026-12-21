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

/*
 * Clean-room Soldier of Fortune (2000) built-in server game runtime.
 *
 * Implements:
 *   - 12-weapon SoF arsenal + 5 tactical equipment items (Flashpak, Grenade,
 *     C4, Medkit, NVG) with reloads, alt-fire, and sniper zoom.
 *   - Regional GHOUL-style hit-zone calculation (head/neck/chest/stomach/
 *     groin/arm/leg) with damage multipliers and HUD feedback.
 *   - Real Soldier of Fortune BSP entity spawning (worldspawn, func_door*,
 *     func_breakable_brush, func_button, func_wall, func_plat, triggers,
 *     target_changelevel, pickups, explosive barrels/tanks, hostages/SWAT,
 *     and hostile NPCs with patrol/chase/combat AI).
 *   - Cross-process JSON save/load and Deathmatch / Single-Player play.
 */

#include "sof/sof_game.h"
#include "format/sof.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/math.h"
#include "common/pmove.h"
#include "common/protocol.h"
#include "common/zone.h"
#include "shared/m_flash.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SOF_MAX_EDICTS      1024
#define SOF_MAX_CLIENTS     32
#define SOF_MAX_ENT_FIELDS  48

/* -------------------------------------------------------------------------
 * Weapon & equipment metadata tables
 * ------------------------------------------------------------------------- */
static const sof_weapon_def_t g_sof_weapons[SOF_WEAP_COUNT] = {
    { SOF_WEAP_NONE,       "None",            "NONE",   "",                        "",                                                     0,   0,   0,  200, 0, 0.00f, false, false },
    { SOF_WEAP_KNIFE,      "Combat Knife",    "KNIFE",  "menus/weapons/w_knife",   "ghoul/weapon/inview/knife/knife.ghb",                  0,   6,  45,  320, 1, 0.00f, false, false },
    { SOF_WEAP_PISTOL1,    "9mm Pistol",      "9MM",    "menus/weapons/w_pistol1", "ghoul/weapon/inview/pistol1/pistol1.ghb",             15, 120,  24,  220, 1, 0.015f, true, false },
    { SOF_WEAP_PISTOL2,    ".44 Magnum",      ".44",    "menus/weapons/w_pistol2", "ghoul/weapon/inview/pistol2/pistol2.ghb",              9,  72,  58,  420, 1, 0.012f, true, false },
    { SOF_WEAP_SHOTGUN,    "Combat Shotgun",  "SHOTGN", "menus/weapons/w_shotgun", "ghoul/weapon/inview/shotgun/shotgun.ghb",              8,  64,  16,  650, 8, 0.065f, true, false },
    { SOF_WEAP_SMG,        "Submachine Gun",  "SMG",    "menus/weapons/w_mpistol", "ghoul/weapon/inview/mpistol/mpistol.ghb",             30, 180,  18,   95, 1, 0.030f, true, false },
    { SOF_WEAP_ASSAULT,    "Assault Rifle",   "M-75",   "menus/weapons/w_assault", "ghoul/weapon/inview/assaultrifle/assaultrifle.ghb",   30, 210,  26,  110, 1, 0.020f, true, false },
    { SOF_WEAP_SNIPER,     "Sniper Rifle",    "SNIPER", "menus/weapons/w_sniper",  "ghoul/weapon/inview/sniperrifle/sniperrifle.ghb",      6,  48,  95,  850, 1, 0.002f, true, false },
    { SOF_WEAP_SLUGGER,    "Slugthrower",     "SLUGGR", "menus/weapons/w_slugger", "ghoul/weapon/inview/autoshotgun/autoshotgun.ghb",     12,  72,  48,  260, 1, 0.025f, true, true  },
    { SOF_WEAP_MPG,        "Microwave Gun",   "MPG",    "menus/weapons/w_mpg",     "ghoul/weapon/inview/mpg/mpg.ghb",                     50, 200,  34,  150, 1, 0.008f, true, false },
    { SOF_WEAP_FLAMEGUN,   "Flamegun",        "FLAME",  "menus/weapons/w_flamegun","ghoul/weapon/inview/flamegun/flamegun.ghb",           50, 200,  22,  100, 1, 0.045f, true, false },
    { SOF_WEAP_ROCKET,     "Rocket Launcher", "ROCKET", "menus/weapons/w_rocket",  "ghoul/weapon/inview/rocket/rocket.ghb",                4,  24, 120,  900, 1, 0.005f, true, true  },
    { SOF_WEAP_MACHINEGUN, "Heavy MG",        "HMG",    "menus/weapons/w_machinegun","ghoul/weapon/inview/machinegun/machinegun.ghb",     50, 250,  28,  100, 1, 0.028f, true, false },
};

typedef enum {
    SOF_WANIM_IDLE = 0,
    SOF_WANIM_FIRE,
    SOF_WANIM_RELOAD,
    SOF_WANIM_READY
} sof_wanim_kind_t;

typedef struct {
    uint32_t    idle_first,   idle_count;
    uint32_t    fire_first,   fire_count;
    uint32_t    reload_first, reload_count;
    uint32_t    ready_first,  ready_count;
} sof_weapon_anims_t;

static sof_weapon_anims_t g_sof_weapon_anims[SOF_WEAP_COUNT];

const sof_weapon_def_t *SoF_GetWeaponDef(sof_weapon_id_t id)
{
    if ((int)id < 0 || id >= SOF_WEAP_COUNT)
        return &g_sof_weapons[SOF_WEAP_NONE];
    return &g_sof_weapons[id];
}

const char *SoF_ItemName(sof_item_id_t id)
{
    switch (id) {
    case SOF_ITEM_FLASHPAK: return "Flashpak";
    case SOF_ITEM_GRENADE:  return "Grenade";
    case SOF_ITEM_C4:       return "C4 Explosive";
    case SOF_ITEM_MEDKIT:   return "Medkit";
    case SOF_ITEM_NVG:      return "Night Vision";
    default:                return "None";
    }
}

const char *SoF_ItemIcon(sof_item_id_t id)
{
    switch (id) {
    case SOF_ITEM_FLASHPAK: return "interface2/item_flash";
    case SOF_ITEM_GRENADE:  return "interface2/item_h_grenade";
    case SOF_ITEM_C4:       return "interface2/item_c4";
    case SOF_ITEM_MEDKIT:   return "interface2/item_medkit";
    case SOF_ITEM_NVG:      return "interface2/item_nightvision";
    default:                return "";
    }
}

const char *SoF_HitZoneName(sof_hitzone_t zone)
{
    switch (zone) {
    case SOF_HITZONE_HEAD:    return "HEADSHOT";
    case SOF_HITZONE_NECK:    return "THROAT";
    case SOF_HITZONE_CHEST:   return "CHEST";
    case SOF_HITZONE_STOMACH: return "GUT";
    case SOF_HITZONE_GROIN:   return "GROIN";
    case SOF_HITZONE_ARM:     return "ARM";
    case SOF_HITZONE_LEG:     return "LEG";
    default:                  return "";
    }
}

/* -------------------------------------------------------------------------
 * Server entity & client state structures
 * ------------------------------------------------------------------------- */
typedef enum {
    SOF_ENT_FREE = 0,
    SOF_ENT_WORLD,
    SOF_ENT_PLAYER,
    SOF_ENT_SPAWN_SP,
    SOF_ENT_SPAWN_DM,
    SOF_ENT_DOOR,
    SOF_ENT_DOOR_ROT,
    SOF_ENT_BUTTON,
    SOF_ENT_WALL,
    SOF_ENT_BREAKABLE,
    SOF_ENT_TRIGGER_ONCE,
    SOF_ENT_TRIGGER_MULT,
    SOF_ENT_TRIGGER_RELAY,
    SOF_ENT_TRIGGER_PUSH,
    SOF_ENT_CHANGELEVEL,
    SOF_ENT_PICKUP,
    SOF_ENT_EXPLOSIVE_PROP,
    SOF_ENT_PROP,
    SOF_ENT_ENEMY,
    SOF_ENT_HOSTAGE,
    SOF_ENT_FX_EMITTER
} sof_ent_kind_t;

typedef struct sof_client_s {
    gclient_t   gc; /* MUST be first member */
    bool        connected;
    bool        in_game;
    char        userinfo[MAX_INFO_STRING];
    char        netname[64];

    vec3_t      viewangles;
    vec3_t      last_cmd_angles;
    vec3_t      velocity;
    float       damage_alpha;
    float       flash_alpha;
    bool        nvg_active;
    bool        scoped;
    bool        show_objectives;
    bool        show_scoreboard;
    bool        god_mode;
    bool        noclip_mode;
    bool        notarget_mode;

    int         health;
    int         max_health;
    int         armor;
    int         frags;
    int         noise_level;

    sof_weapon_id_t weapon;
    uint32_t    owned_weapons;
    int         clip[SOF_WEAP_COUNT];
    int         reserve[SOF_WEAP_COUNT];
    int64_t     next_fire_ms;
    int64_t     reload_end_ms;
    int64_t     hitzone_clear_ms;
    sof_hitzone_t last_hitzone;

    sof_item_id_t active_item;
    int         item_counts[SOF_ITEM_COUNT];

    int         old_buttons;
    int         view_model_index;
    sof_wanim_kind_t wanim_kind;
    int64_t     wanim_start_ms;
    bool        pers_loaded;
    bool        level_loaded;
} sof_client_t;

typedef struct sof_edict_s {
    edict_t         e; /* MUST be first member */
    sof_ent_kind_t  kind;
    char            classname[64];
    char            target[64];
    char            targetname[64];
    char            message[128];
    char            map[64];
    char            model_path[MAX_QPATH];

    int             health;
    int             max_health;
    int             spawnflags;
    float           speed;
    float           wait_sec;
    float           lip;
    float           dmg;
    int             item_subtype; /* weapon id / item id / amount */

    vec3_t          pos1;
    vec3_t          pos2;
    vec3_t          ang1;
    vec3_t          ang2;
    vec3_t          movedir;
    int             mover_state; /* 0=closed, 1=opening, 2=open, 3=closing */
    int64_t         state_time_ms;
    int64_t         next_think_ms;
    int64_t         respawn_ms;
    bool            dead;
    bool            alerted;
} sof_edict_t;

typedef struct {
    game_import_t   gi;
    game_export_t   ge;
    sof_edict_t     *edicts;
    sof_client_t    *clients;
    int             max_clients;
    int             edict_alloc_hint;
    int64_t         time_ms;
    int             frame_num;

    char            mapname[MAX_QPATH];
    char            sky[64];
    char            musicset[64];
    bool            music_has_action;
    bool            music_in_action;
    int64_t         music_last_combat_ms;
    char            level_title[128];
    int             total_enemies;
    int             kills;
    int             hostages_lost;
    int             max_hostages;
    bool            is_deathmatch;

    int             snd_pistol;
    int             snd_shotgun;
    int             snd_rifle;
    int             snd_rocket;
    int             snd_knife;
    int             snd_reload;
    int             snd_pickup;
    int             snd_explode;
    int             snd_pain;
    int             snd_door;
    int             snd_glass;

    int             mdl_explode;
} sof_game_state_t;

static sof_game_state_t g_sof;

/* -------------------------------------------------------------------------
 * Helpers
 * ------------------------------------------------------------------------- */
static q_unused sof_edict_t *sof_edict(int num)
{
    if (num < 0 || num >= SOF_MAX_EDICTS || !g_sof.edicts)
        return NULL;
    return &g_sof.edicts[num];
}

static sof_edict_t *sof_alloc_edict(void)
{
    int first = g_sof.max_clients + 1;
    int start = g_sof.edict_alloc_hint;
    if (start < first || start >= SOF_MAX_EDICTS)
        start = first;

    for (int pass = 0; pass < 2; pass++) {
        int lo = (pass == 0) ? start : first;
        int hi = (pass == 0) ? SOF_MAX_EDICTS : start;
        for (int i = lo; i < hi; i++) {
            sof_edict_t *ent = &g_sof.edicts[i];
            if (!ent->e.inuse) {
                memset(ent, 0, sizeof(*ent));
                ent->e.inuse = true;
                ent->e.s.number = i;
                if (i >= g_sof.ge.num_edicts)
                    g_sof.ge.num_edicts = i + 1;
                g_sof.edict_alloc_hint = (i + 1 < SOF_MAX_EDICTS) ? (i + 1) : first;
                return ent;
            }
        }
    }
    return NULL;
}

static void sof_free_edict(sof_edict_t *ent)
{
    if (!ent)
        return;
    g_sof.gi.unlinkentity(&ent->e);
    int num = ent->e.s.number;
    memset(ent, 0, sizeof(*ent));
    ent->e.s.number = num;
    ent->e.inuse = false;
    if (num > g_sof.max_clients && num < g_sof.edict_alloc_hint)
        g_sof.edict_alloc_hint = num;
}

static int sof_try_modelindex(const char *path)
{
    if (!path || !path[0])
        return 0;
    if (path[0] == '*')
        return g_sof.gi.modelindex(path);
    if (!FS_FileExists(path))
        return 0;
    return g_sof.gi.modelindex(path);
}

static int sof_try_soundindex(const char *const *candidates)
{
    for (int i = 0; candidates[i]; i++) {
        char full[MAX_QPATH];
        Q_snprintf(full, sizeof(full), "sound/%s", candidates[i]);
        if (FS_FileExists(full))
            return g_sof.gi.soundindex(candidates[i]);
        /* Also check .adp twin */
        char alt[MAX_QPATH];
        COM_StripExtension(alt, full, sizeof(alt));
        Q_strlcat(alt, ".adp", sizeof(alt));
        if (FS_FileExists(alt))
            return g_sof.gi.soundindex(candidates[i]);
    }
    return 0;
}

static void sof_precache_sounds(void)
{
    static const char *const kPistol[]  = { "weapons/pistol1/fire.wav", "weapons/pistol/fire.wav", "weapons/pistol1/pistol1.wav", NULL };
    static const char *const kShotgun[] = { "weapons/shotgun/fire.wav", "weapons/shotgun/shotgun.wav", NULL };
    static const char *const kRifle[]   = { "weapons/assault/fire.wav", "weapons/mpistol/fire.wav", "weapons/machinegun/fire.wav", NULL };
    static const char *const kRocket[]  = { "weapons/rocket/fire.wav", "weapons/rocket/rocket.wav", NULL };
    static const char *const kKnife[]   = { "weapons/knife/swing.wav", "weapons/knife/slash.wav", NULL };
    static const char *const kReload[]  = { "weapons/pistol1/reload.wav", "weapons/reload.wav", NULL };
    static const char *const kPickup[]  = { "items/pickup.wav", "misc/pickup.wav", "ambient/buttons/hitech/bleep2.wav", NULL };
    static const char *const kExplode[] = { "weapons/explosion/explode1.wav", "effects/explosion/exp1.wav", NULL };
    static const char *const kPain[]    = { "player/pain1.wav", "enemy/pain1.wav", NULL };
    static const char *const kDoor[]    = { "ambient/doors/hitech/blast/mtlhvy1/opn.wav", "ambient/buttons/hitech/elevator1.wav", NULL };
    static const char *const kGlass[]   = { "impact/glass/break1.wav", "impact/glass/glass1.wav", NULL };

    g_sof.snd_pistol  = sof_try_soundindex(kPistol);
    g_sof.snd_shotgun = sof_try_soundindex(kShotgun);
    g_sof.snd_rifle   = sof_try_soundindex(kRifle);
    g_sof.snd_rocket  = sof_try_soundindex(kRocket);
    g_sof.snd_knife   = sof_try_soundindex(kKnife);
    g_sof.snd_reload  = sof_try_soundindex(kReload);
    g_sof.snd_pickup  = sof_try_soundindex(kPickup);
    g_sof.snd_explode = sof_try_soundindex(kExplode);
    g_sof.snd_pain    = sof_try_soundindex(kPain);
    g_sof.snd_door    = sof_try_soundindex(kDoor);
    g_sof.snd_glass   = sof_try_soundindex(kGlass);

    g_sof.mdl_explode = sof_try_modelindex("ghoul/effects/explosion/explode20.ghb");
}

static void sof_set_movedir(vec3_t angles, vec3_t movedir)
{
    if (angles[1] == -1.0f) {
        VectorSet(movedir, 0, 0, 1);
    } else if (angles[1] == -2.0f) {
        VectorSet(movedir, 0, 0, -1);
    } else {
        AngleVectors(angles, movedir, NULL, NULL);
    }
    VectorClear(angles);
}

static void sof_play_sound(sof_edict_t *ent, int channel, int sound_idx, float vol)
{
    if (!ent || sound_idx <= 0)
        return;
    g_sof.gi.sound(&ent->e, channel, sound_idx, vol, ATTN_NORM, 0.0f);
}

static bool sof_find_first_seq(const void *raw, size_t len,
                               const char *const *names,
                               uint32_t *out_first, uint32_t *out_count)
{
    for (int i = 0; names[i]; i++) {
        if (SoF_GHBReadSequence(raw, len, names[i], out_first, out_count) && *out_count > 0)
            return true;
    }
    return false;
}

static bool     g_sof_weapon_anims_cached;
static uint64_t g_sof_weapon_anims_fs_gen;

static void sof_precache_weapon_anims(void)
{
    static const char *const kIdle[]   = { "IDLE_B", "IDLE_A", "IDLE", NULL };
    static const char *const kFire[]   = { "FIRE1_B", "FIRE1_A", "FIRE1", "FIRE1_1A", "FIRE1_1", "FIRE2_1", NULL };
    static const char *const kReload[] = { "RELOAD_B", "RELOAD_A", "RELOAD", "RELOAD_1", NULL };
    static const char *const kReady[]  = { "READY_A", "READY", NULL };

    uint64_t fs_gen = FS_GetGeneration();
    bool need_parse = !g_sof_weapon_anims_cached || (g_sof_weapon_anims_fs_gen != fs_gen);
    if (need_parse) {
        memset(g_sof_weapon_anims, 0, sizeof(g_sof_weapon_anims));
    }

    for (int w = 1; w < SOF_WEAP_COUNT; w++) {
        const char *path = g_sof_weapons[w].view_model;
        if (!path || !path[0])
            continue;
        sof_try_modelindex(path);

        if (!need_parse)
            continue;

        void *raw = NULL;
        int len = FS_LoadFile(path, &raw);
        if (!raw || len <= 0) {
            if (raw) FS_FreeFile(raw);
            continue;
        }
        sof_weapon_anims_t *a = &g_sof_weapon_anims[w];
        sof_find_first_seq(raw, (size_t)len, kIdle,   &a->idle_first,   &a->idle_count);
        sof_find_first_seq(raw, (size_t)len, kFire,   &a->fire_first,   &a->fire_count);
        sof_find_first_seq(raw, (size_t)len, kReload, &a->reload_first, &a->reload_count);
        sof_find_first_seq(raw, (size_t)len, kReady,  &a->ready_first,  &a->ready_count);
        FS_FreeFile(raw);
    }

    g_sof_weapon_anims_cached = true;
    g_sof_weapon_anims_fs_gen = fs_gen;
}

static bool sof_is_safe_map_name(const char *name)
{
    if (!name || !name[0])
        return false;
    for (const char *p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '_' || c == '-' || c == '/'))
            return false;
        if (p[0] == '.' && p[1] == '.')
            return false;
    }
    return true;
}

static void sof_set_weapon_anim(sof_client_t *cl, sof_wanim_kind_t kind)
{
    if (!cl || cl->weapon < SOF_WEAP_NONE || cl->weapon >= SOF_WEAP_COUNT)
        return;
    cl->wanim_kind = kind;
    cl->wanim_start_ms = g_sof.time_ms;
    const sof_weapon_anims_t *a = &g_sof_weapon_anims[cl->weapon];
    switch (kind) {
    case SOF_WANIM_FIRE:
        cl->gc.ps.gunframe = (int)(a->fire_count ? a->fire_first : a->idle_first);
        break;
    case SOF_WANIM_RELOAD:
        cl->gc.ps.gunframe = (int)(a->reload_count ? a->reload_first : a->idle_first);
        break;
    case SOF_WANIM_READY:
        cl->gc.ps.gunframe = (int)(a->ready_count ? a->ready_first : a->idle_first);
        break;
    default:
        cl->gc.ps.gunframe = (int)a->idle_first;
        break;
    }
}

static void sof_step_weapon_anim(sof_client_t *cl)
{
    if (!cl || cl->weapon <= SOF_WEAP_NONE || cl->weapon >= SOF_WEAP_COUNT)
        return;
    const sof_weapon_anims_t *a = &g_sof_weapon_anims[cl->weapon];
    int64_t elapsed = g_sof.time_ms - cl->wanim_start_ms;
    if (elapsed < 0)
        elapsed = 0;
    uint32_t step = (uint32_t)((elapsed * 15) / 1000);

    uint32_t first = a->idle_first;
    uint32_t count = a->idle_count;
    bool loop = true;

    if (cl->wanim_kind == SOF_WANIM_FIRE && a->fire_count > 0) {
        first = a->fire_first;
        count = a->fire_count;
        loop = false;
    } else if (cl->wanim_kind == SOF_WANIM_RELOAD && a->reload_count > 0) {
        first = a->reload_first;
        count = a->reload_count;
        loop = false;
    } else if (cl->wanim_kind == SOF_WANIM_READY && a->ready_count > 0) {
        first = a->ready_first;
        count = a->ready_count;
        loop = false;
    }

    if (count == 0) {
        cl->gc.ps.gunframe = 0;
        return;
    }

    if (loop) {
        cl->gc.ps.gunframe = (int)(first + (step % count));
    } else if (step >= count) {
        cl->wanim_kind = SOF_WANIM_IDLE;
        cl->wanim_start_ms = g_sof.time_ms;
        cl->gc.ps.gunframe = (int)a->idle_first;
    } else {
        cl->gc.ps.gunframe = (int)(first + step);
    }
}

static void sof_update_viewmodel(sof_client_t *cl)
{
    const sof_weapon_def_t *w = SoF_GetWeaponDef(cl->weapon);
    cl->view_model_index = sof_try_modelindex(w->view_model);
    cl->gc.ps.gunindex = cl->view_model_index;
    sof_set_weapon_anim(cl, SOF_WANIM_IDLE);
}

static void sof_select_weapon(sof_client_t *cl, sof_weapon_id_t id)
{
    if (id <= SOF_WEAP_NONE || id >= SOF_WEAP_COUNT)
        return;
    if (!(cl->owned_weapons & (1u << (unsigned)id)))
        return;
    if (cl->weapon == id)
        return;
    cl->weapon = id;
    cl->scoped = false;
    cl->reload_end_ms = 0;
    cl->next_fire_ms = g_sof.time_ms + 180;
    sof_update_viewmodel(cl);
}

static void sof_select_best_weapon(sof_client_t *cl, bool allow_explosive)
{
    static const sof_weapon_id_t kOrder[] = {
        SOF_WEAP_ROCKET, SOF_WEAP_SLUGGER, SOF_WEAP_MPG, SOF_WEAP_FLAMEGUN,
        SOF_WEAP_MACHINEGUN, SOF_WEAP_SNIPER, SOF_WEAP_ASSAULT, SOF_WEAP_SHOTGUN,
        SOF_WEAP_SMG, SOF_WEAP_PISTOL2, SOF_WEAP_PISTOL1, SOF_WEAP_KNIFE
    };
    for (size_t i = 0; i < q_countof(kOrder); i++) {
        sof_weapon_id_t id = kOrder[i];
        if (!(cl->owned_weapons & (1u << (unsigned)id)))
            continue;
        const sof_weapon_def_t *def = SoF_GetWeaponDef(id);
        if (!allow_explosive && def->is_explosive)
            continue;
        if (!def->uses_ammo || cl->clip[id] > 0 || cl->reserve[id] > 0) {
            sof_select_weapon(cl, id);
            return;
        }
    }
    sof_select_weapon(cl, SOF_WEAP_KNIFE);
}

static void sof_start_reload(sof_edict_t *player, sof_client_t *cl)
{
    const sof_weapon_def_t *def = SoF_GetWeaponDef(cl->weapon);
    if (!def->uses_ammo || def->clip_size <= 0)
        return;
    if (cl->clip[cl->weapon] >= def->clip_size || cl->reserve[cl->weapon] <= 0)
        return;
    if (cl->reload_end_ms > g_sof.time_ms)
        return;
    cl->reload_end_ms = g_sof.time_ms + 750;
    cl->next_fire_ms = cl->reload_end_ms;
    sof_set_weapon_anim(cl, SOF_WANIM_RELOAD);
    sof_play_sound(player, CHAN_WEAPON, g_sof.snd_reload, 0.85f);
}

static void sof_finish_reload(sof_client_t *cl)
{
    if (!cl->reload_end_ms || g_sof.time_ms < cl->reload_end_ms)
        return;
    cl->reload_end_ms = 0;
    const sof_weapon_def_t *def = SoF_GetWeaponDef(cl->weapon);
    if (def->uses_ammo && def->clip_size > 0) {
        int need = def->clip_size - cl->clip[cl->weapon];
        if (need > cl->reserve[cl->weapon])
            need = cl->reserve[cl->weapon];
        if (need > 0) {
            cl->clip[cl->weapon] += need;
            cl->reserve[cl->weapon] -= need;
        }
    }
}

/* -------------------------------------------------------------------------
 * Regional hit-zone calculation & damage system
 * ------------------------------------------------------------------------- */
static sof_hitzone_t sof_classify_hitzone(const sof_edict_t *target, const vec3_t hit_pos,
                                          float *out_mult)
{
    float zmin = target->e.s.origin[2] + target->e.mins[2];
    float zmax = target->e.s.origin[2] + target->e.maxs[2];
    float height = zmax - zmin;
    if (height < 4.0f)
        height = 56.0f;
    float frac = (hit_pos[2] - zmin) / height;

    /* Lateral distance from torso centerline detects arm hits */
    float dx = hit_pos[0] - target->e.s.origin[0];
    float dy = hit_pos[1] - target->e.s.origin[1];
    float radial = sqrtf(dx * dx + dy * dy);

    if (frac >= 0.84f) {
        *out_mult = 3.0f;
        return SOF_HITZONE_HEAD;
    }
    if (frac >= 0.76f) {
        *out_mult = 2.0f;
        return SOF_HITZONE_NECK;
    }
    if (frac >= 0.54f) {
        if (radial > 11.0f) {
            *out_mult = 0.75f;
            return SOF_HITZONE_ARM;
        }
        *out_mult = 1.25f;
        return SOF_HITZONE_CHEST;
    }
    if (frac >= 0.40f) {
        *out_mult = 1.0f;
        return SOF_HITZONE_STOMACH;
    }
    if (frac >= 0.30f) {
        *out_mult = 1.15f;
        return SOF_HITZONE_GROIN;
    }
    *out_mult = 0.70f;
    return SOF_HITZONE_LEG;
}

static void sof_activate_targets(const char *target_name, sof_edict_t *activator);

static void sof_send_te_pos(int te, const vec3_t pos)
{
    g_sof.gi.WriteByte(svc_temp_entity);
    g_sof.gi.WriteByte(te);
    g_sof.gi.WritePosition(pos);
    g_sof.gi.multicast(pos, MULTICAST_PVS, false);
}

static void sof_send_te_pos_dir(int te, const vec3_t pos, const vec3_t dir)
{
    vec3_t ndir = { 0.0f, 0.0f, 1.0f };
    if (dir && VectorLength(dir) > 0.01f) {
        VectorCopy(dir, ndir);
        VectorNormalize(ndir);
    }
    g_sof.gi.WriteByte(svc_temp_entity);
    g_sof.gi.WriteByte(te);
    g_sof.gi.WritePosition(pos);
    g_sof.gi.WriteDir(ndir);
    g_sof.gi.multicast(pos, MULTICAST_PVS, false);
}

static void sof_send_te_beam(int te, const vec3_t start, const vec3_t end)
{
    g_sof.gi.WriteByte(svc_temp_entity);
    g_sof.gi.WriteByte(te);
    g_sof.gi.WritePosition(start);
    g_sof.gi.WritePosition(end);
    g_sof.gi.multicast(start, MULTICAST_PHS, false);
}

static void sof_send_te_magic(int subcode, const vec3_t pos, const vec3_t dir)
{
    vec3_t ndir = { 0.0f, 0.0f, 1.0f };
    if (dir && VectorLength(dir) > 0.01f) {
        VectorCopy(dir, ndir);
        VectorNormalize(ndir);
    }
    g_sof.gi.WriteByte(svc_temp_entity);
    g_sof.gi.WriteByte(TE_SPLASH);
    g_sof.gi.WriteByte(subcode);
    g_sof.gi.WritePosition(pos);
    g_sof.gi.WriteDir(ndir);
    g_sof.gi.WriteByte(SOF_TE_SPLASH_MAGIC);
    g_sof.gi.multicast(pos, MULTICAST_PVS, false);
}

static void sof_send_muzzleflash(sof_edict_t *player, sof_weapon_id_t weap, bool alt_fire)
{
    int mz = -1;
    switch (weap) {
    case SOF_WEAP_PISTOL1:    mz = MZ_MACHINEGUN; break;
    case SOF_WEAP_PISTOL2:    mz = MZ_SHOTGUN; break;
    case SOF_WEAP_SHOTGUN:    mz = MZ_SSHOTGUN; break;
    case SOF_WEAP_SMG:        mz = MZ_MACHINEGUN | MZ_SILENCED; break;
    case SOF_WEAP_ASSAULT:    mz = alt_fire ? MZ_GRENADE : MZ_CHAINGUN2; break;
    case SOF_WEAP_SNIPER:     mz = MZ_RAILGUN | MZ_SILENCED; break;
    case SOF_WEAP_SLUGGER:    mz = MZ_SSHOTGUN; break;
    case SOF_WEAP_MPG:        mz = MZ_HYPERBLASTER; break;
    case SOF_WEAP_FLAMEGUN:   mz = MZ_HEATBEAM; break;
    case SOF_WEAP_ROCKET:     mz = MZ_ROCKET; break;
    case SOF_WEAP_MACHINEGUN: mz = MZ_CHAINGUN3; break;
    default: return;
    }
    g_sof.gi.WriteByte(svc_muzzleflash);
    g_sof.gi.WriteShort(player->e.s.number);
    g_sof.gi.WriteByte(mz);
    g_sof.gi.multicast(player->e.s.origin, MULTICAST_PVS, false);
}

static void sof_damage_entity(sof_edict_t *target, sof_edict_t *attacker,
                              int base_dmg, const vec3_t hit_pos, bool explosive)
{
    if (!target || !target->e.inuse || base_dmg <= 0)
        return;

    if (target->kind == SOF_ENT_PLAYER) {
        sof_client_t *cl = (sof_client_t *)target->e.client;
        if (!cl || cl->god_mode)
            return;
        int dmg = base_dmg;
        if (cl->armor > 0) {
            int absorbed = (dmg * 2) / 3;
            if (absorbed > cl->armor)
                absorbed = cl->armor;
            cl->armor -= absorbed;
            dmg -= absorbed;
        }
        cl->health -= dmg;
        cl->damage_alpha = min(cl->damage_alpha + 0.45f, 0.85f);
        sof_play_sound(target, CHAN_VOICE, g_sof.snd_pain, 0.9f);
        if (cl->health <= 0) {
            cl->health = 100;
            cl->armor = 25;
            g_sof.gi.Client_Print(&target->e, PRINT_HIGH, "You were neutralized! Respawning...\n");
            /* Respawn at first spawn point */
            for (int i = g_sof.max_clients + 1; i < g_sof.ge.num_edicts; i++) {
                sof_edict_t *sp = &g_sof.edicts[i];
                if (sp->e.inuse && (sp->kind == SOF_ENT_SPAWN_SP || sp->kind == SOF_ENT_SPAWN_DM)) {
                    VectorCopy(sp->e.s.origin, target->e.s.origin);
                    target->e.s.origin[2] += 8.0f;
                    VectorCopy(target->e.s.origin, target->e.s.old_origin);
                    VectorCopy(sp->e.s.angles, cl->viewangles);
                    VectorClear(cl->velocity);
                    VectorCopy(target->e.s.origin, cl->gc.ps.pmove.origin);
                    VectorClear(cl->gc.ps.pmove.velocity);
                    VectorCopy(cl->viewangles, cl->gc.ps.viewangles);
                    for (int a = 0; a < 3; a++)
                        cl->gc.ps.pmove.delta_angles[a] = anglemod(cl->viewangles[a] - cl->last_cmd_angles[a]);
                    cl->gc.ps.pmove.pm_flags ^= PMF_TELEPORT_BIT;
                    target->e.s.event = EV_PLAYER_TELEPORT;
                    g_sof.gi.linkentity(&target->e);
                    break;
                }
            }
        }
        return;
    }

    if (target->kind == SOF_ENT_BREAKABLE) {
        target->health -= base_dmg;
        if (target->health <= 0) {
            vec3_t center;
            VectorAvg(target->e.absmin, target->e.absmax, center);
            sof_send_te_magic(SOF_TE_SPLASH_GLASS, center, NULL);
            sof_send_te_pos_dir(TE_SPARKS, center, NULL);
            sof_play_sound(target, CHAN_AUTO, g_sof.snd_glass, 0.9f);
            if (target->target[0])
                sof_activate_targets(target->target, attacker);
            sof_free_edict(target);
        }
        return;
    }

    if (target->kind == SOF_ENT_EXPLOSIVE_PROP) {
        target->health -= base_dmg;
        if (target->health <= 0) {
            vec3_t origin;
            VectorCopy(target->e.s.origin, origin);
            sof_send_te_pos(TE_ROCKET_EXPLOSION, origin);
            sof_play_sound(target, CHAN_AUTO, g_sof.snd_explode, 1.0f);
            sof_free_edict(target);
            /* Splash damage to nearby entities */
            for (int i = 1; i < g_sof.ge.num_edicts; i++) {
                sof_edict_t *other = &g_sof.edicts[i];
                if (!other->e.inuse || other == target)
                    continue;
                if (other->kind != SOF_ENT_ENEMY && other->kind != SOF_ENT_HOSTAGE &&
                    other->kind != SOF_ENT_BREAKABLE && other->kind != SOF_ENT_EXPLOSIVE_PROP &&
                    other->kind != SOF_ENT_PLAYER)
                    continue;
                float dist = Distance(origin, other->e.s.origin);
                if (dist < 180.0f) {
                    int sd = (int)((1.0f - dist / 180.0f) * 110.0f);
                    if (sd > 0)
                        sof_damage_entity(other, attacker, sd, other->e.s.origin, true);
                }
            }
        }
        return;
    }

    if (target->kind == SOF_ENT_ENEMY || target->kind == SOF_ENT_HOSTAGE) {
        if (target->dead)
            return;
        float mult = 1.0f;
        sof_hitzone_t zone = SOF_HITZONE_CHEST;
        if (!explosive && hit_pos)
            zone = sof_classify_hitzone(target, hit_pos, &mult);
        int final_dmg = (int)lroundf((float)base_dmg * mult);
        if (final_dmg < 1)
            final_dmg = 1;

        target->health -= final_dmg;
        target->alerted = true;

        /* Regional GHOUL arterial gore burst (head/neck/lethal triggers heavier spray) */
        vec3_t bpos, bdir;
        if (hit_pos)
            VectorCopy(hit_pos, bpos);
        else {
            VectorCopy(target->e.s.origin, bpos);
            bpos[2] += 18.0f;
        }
        if (attacker) {
            VectorSubtract(bpos, attacker->e.s.origin, bdir);
            VectorNormalize(bdir);
        } else {
            VectorSet(bdir, 0.0f, 0.0f, 1.0f);
        }
        bool heavy_gore = (zone == SOF_HITZONE_HEAD || zone == SOF_HITZONE_NECK || target->health <= 0);
        sof_send_te_pos_dir(heavy_gore ? TE_MOREBLOOD : TE_BLOOD, bpos, bdir);

        if (attacker && attacker->kind == SOF_ENT_PLAYER && attacker->e.client) {
            sof_client_t *acl = (sof_client_t *)attacker->e.client;
            acl->last_hitzone = zone;
            acl->hitzone_clear_ms = g_sof.time_ms + 1400;
        }

        if (target->health <= 0) {
            target->dead = true;
            target->e.solid = SOLID_NOT;
            target->e.s.angles[0] = 85.0f; /* fallen posture */
            target->e.s.origin[2] -= 18.0f;
            g_sof.gi.linkentity(&target->e);
            sof_play_sound(target, CHAN_VOICE, g_sof.snd_pain, 0.9f);

            if (target->kind == SOF_ENT_ENEMY) {
                g_sof.kills++;
                if (attacker && attacker->kind == SOF_ENT_PLAYER && attacker->e.client) {
                    sof_client_t *acl = (sof_client_t *)attacker->e.client;
                    acl->frags++;
                }
            } else {
                g_sof.hostages_lost++;
                if (attacker && attacker->kind == SOF_ENT_PLAYER) {
                    g_sof.gi.Center_Print(&attacker->e, va("CIVILIAN CASUALTY (%d / %d)\n",
                                          g_sof.hostages_lost, g_sof.max_hostages));
                }
            }
            if (target->target[0])
                sof_activate_targets(target->target, attacker);
        }
    }
}

static void sof_activate_targets_r(const char *target_name, sof_edict_t *activator, int depth)
{
    if (!target_name || !target_name[0] || depth >= 16)
        return;
    for (int i = g_sof.max_clients + 1; i < g_sof.ge.num_edicts; i++) {
        sof_edict_t *t = &g_sof.edicts[i];
        if (!t->e.inuse || Q_stricmp(t->targetname, target_name))
            continue;
        if (t->kind == SOF_ENT_DOOR || t->kind == SOF_ENT_DOOR_ROT) {
            if (t->mover_state == 0 || t->mover_state == 3) {
                t->mover_state = 1;
                t->state_time_ms = g_sof.time_ms;
                sof_play_sound(t, CHAN_VOICE, g_sof.snd_door, 0.9f);
            }
        } else if (t->kind == SOF_ENT_BREAKABLE) {
            sof_free_edict(t);
        } else if (t->kind == SOF_ENT_TRIGGER_RELAY) {
            if (t->target[0])
                sof_activate_targets_r(t->target, activator, depth + 1);
        } else if (t->kind == SOF_ENT_CHANGELEVEL && t->map[0]) {
            if (sof_is_safe_map_name(t->map))
                g_sof.gi.AddCommandString(va("map \"%s\"\n", t->map));
            return;
        }
    }
}

static void sof_activate_targets(const char *target_name, sof_edict_t *activator)
{
    sof_activate_targets_r(target_name, activator, 0);
}

/* -------------------------------------------------------------------------
 * Weapon firing & equipment use
 * ------------------------------------------------------------------------- */
static void sof_fire_weapon(sof_edict_t *player, sof_client_t *cl, bool alt_fire)
{
    if (g_sof.time_ms < cl->next_fire_ms)
        return;

    const sof_weapon_def_t *def = SoF_GetWeaponDef(cl->weapon);
    if (def->id == SOF_WEAP_NONE)
        return;

    /* Sniper alt-fire toggles zoom scope */
    if (alt_fire && def->id == SOF_WEAP_SNIPER) {
        cl->scoped = !cl->scoped;
        cl->next_fire_ms = g_sof.time_ms + 250;
        return;
    }

    if (def->uses_ammo) {
        if (cl->clip[def->id] <= 0) {
            if (cl->reserve[def->id] > 0)
                sof_start_reload(player, cl);
            else
                sof_select_best_weapon(cl, false);
            return;
        }
        cl->clip[def->id]--;
    }

    cl->next_fire_ms = g_sof.time_ms + def->fire_ms;
    cl->noise_level = (def->id == SOF_WEAP_KNIFE) ? 20 : 95;
    sof_set_weapon_anim(cl, SOF_WANIM_FIRE);

    /* Sound feedback */
    int snd = g_sof.snd_pistol;
    if (def->id == SOF_WEAP_KNIFE) snd = g_sof.snd_knife;
    else if (def->id == SOF_WEAP_SHOTGUN) snd = g_sof.snd_shotgun;
    else if (def->id == SOF_WEAP_ROCKET || (alt_fire && def->id == SOF_WEAP_ASSAULT)) snd = g_sof.snd_rocket;
    else if (def->id >= SOF_WEAP_SMG) snd = g_sof.snd_rifle;
    sof_play_sound(player, CHAN_WEAPON, snd, 0.9f);
    sof_send_muzzleflash(player, def->id, alt_fire);

    /* Raycast fire (hitscan / melee / explosive impact) */
    vec3_t forward, right, up, start, end;
    AngleVectors(cl->viewangles, forward, right, up);
    VectorCopy(player->e.s.origin, start);
    start[2] += cl->gc.ps.viewoffset[2];

    if (def->id == SOF_WEAP_FLAMEGUN) {
        vec3_t nozzle;
        VectorMA(start, 22.0f, forward, nozzle);
        sof_send_te_magic(SOF_TE_SPLASH_FLAME, nozzle, forward);
    }

    float range = (def->id == SOF_WEAP_KNIFE && !alt_fire) ? 72.0f :
                  (def->id == SOF_WEAP_FLAMEGUN ? 320.0f : 4096.0f);
    bool is_explosive = def->is_explosive || (alt_fire && def->id == SOF_WEAP_ASSAULT);
    int pellets = def->pellets > 0 ? def->pellets : 1;

    for (int p = 0; p < pellets; p++) {
        vec3_t dir;
        VectorCopy(forward, dir);
        if (def->spread > 0.0f && !cl->scoped) {
            float sx = ((float)(rand() % 2001) / 1000.0f - 1.0f) * def->spread;
            float sy = ((float)(rand() % 2001) / 1000.0f - 1.0f) * def->spread;
            VectorMA(dir, sx, right, dir);
            VectorMA(dir, sy, up, dir);
            VectorNormalize(dir);
        }
        VectorMA(start, range, dir, end);

        trace_t tr = g_sof.gi.trace(start, vec3_origin, vec3_origin, end, &player->e, MASK_SHOT);
        if (def->id == SOF_WEAP_MPG) {
            vec3_t muzzle;
            VectorMA(start, 18.0f, forward, muzzle);
            sof_send_te_beam(TE_DEBUGTRAIL, muzzle, tr.endpos);
        }
        if (tr.fraction < 1.0f) {
            if (is_explosive) {
                sof_send_te_pos(def->id == SOF_WEAP_ROCKET ? TE_ROCKET_EXPLOSION : TE_GRENADE_EXPLOSION,
                                tr.endpos);
                sof_play_sound(player, CHAN_AUTO, g_sof.snd_explode, 1.0f);
                for (int i = 1; i < g_sof.ge.num_edicts; i++) {
                    sof_edict_t *other = &g_sof.edicts[i];
                    if (!other->e.inuse)
                        continue;
                    float dist = Distance(tr.endpos, other->e.s.origin);
                    if (dist < 160.0f) {
                        int sd = (int)((1.0f - dist / 160.0f) * (float)def->damage);
                        if (sd > 0)
                            sof_damage_entity(other, player, sd, tr.endpos, true);
                    }
                }
            } else if (tr.ent && tr.ent != &g_sof.edicts[0].e) {
                sof_edict_t *hit = (sof_edict_t *)tr.ent;
                sof_damage_entity(hit, player, def->damage, tr.endpos, false);
            } else if (!(tr.surface && (tr.surface->flags & SURF_SKY))) {
                if (def->id == SOF_WEAP_KNIFE) {
                    sof_send_te_pos_dir(TE_SPARKS, tr.endpos, tr.plane.normal);
                } else if (def->id == SOF_WEAP_FLAMEGUN) {
                    sof_send_te_magic(SOF_TE_SPLASH_FLAME, tr.endpos, tr.plane.normal);
                } else if (def->id == SOF_WEAP_MPG) {
                    sof_send_te_pos_dir(TE_ELECTRIC_SPARKS, tr.endpos, tr.plane.normal);
                } else {
                    sof_send_te_pos_dir(pellets > 1 ? TE_SHOTGUN : TE_GUNSHOT, tr.endpos, tr.plane.normal);
                }
            }
        }
    }

    if (def->uses_ammo && cl->clip[def->id] == 0 && cl->reserve[def->id] > 0)
        sof_start_reload(player, cl);
}

static void sof_use_item(sof_edict_t *player, sof_client_t *cl)
{
    sof_item_id_t item = cl->active_item;
    if (item <= SOF_ITEM_NONE || item >= SOF_ITEM_COUNT)
        return;

    if (item == SOF_ITEM_NVG) {
        if (cl->item_counts[SOF_ITEM_NVG] <= 0)
            return;
        cl->nvg_active = !cl->nvg_active;
        g_sof.gi.Client_Print(&player->e, PRINT_HIGH, va("Night Vision %s\n",
                              cl->nvg_active ? "ON" : "OFF"));
        return;
    }

    if (cl->item_counts[item] <= 0)
        return;

    if (item == SOF_ITEM_MEDKIT) {
        if (cl->health >= cl->max_health)
            return;
        cl->health = min(cl->max_health, cl->health + 35);
        cl->item_counts[item]--;
        sof_play_sound(player, CHAN_ITEM, g_sof.snd_pickup, 0.9f);
    } else if (item == SOF_ITEM_FLASHPAK) {
        cl->item_counts[item]--;
        vec3_t forward, fpos;
        AngleVectors(cl->viewangles, forward, NULL, NULL);
        VectorMA(player->e.s.origin, 110.0f, forward, fpos);
        fpos[2] += 16.0f;
        sof_send_te_magic(SOF_TE_SPLASH_FLASHPAK, fpos, NULL);
        sof_play_sound(player, CHAN_AUTO, g_sof.snd_explode, 0.8f);
        for (int i = g_sof.max_clients + 1; i < g_sof.ge.num_edicts; i++) {
            sof_edict_t *other = &g_sof.edicts[i];
            if (other->e.inuse && other->kind == SOF_ENT_ENEMY && !other->dead &&
                Distance(player->e.s.origin, other->e.s.origin) < 320.0f) {
                other->next_think_ms = g_sof.time_ms + 4000;
            }
        }
    } else if (item == SOF_ITEM_GRENADE || item == SOF_ITEM_C4) {
        cl->item_counts[item]--;
        vec3_t forward, blast;
        AngleVectors(cl->viewangles, forward, NULL, NULL);
        VectorMA(player->e.s.origin, 140.0f, forward, blast);
        sof_send_te_pos(item == SOF_ITEM_C4 ? TE_EXPLOSION1_BIG : TE_GRENADE_EXPLOSION, blast);
        sof_play_sound(player, CHAN_AUTO, g_sof.snd_explode, 1.0f);
        for (int i = 1; i < g_sof.ge.num_edicts; i++) {
            sof_edict_t *other = &g_sof.edicts[i];
            if (!other->e.inuse)
                continue;
            float dist = Distance(blast, other->e.s.origin);
            if (dist < 180.0f) {
                int sd = (int)((1.0f - dist / 180.0f) * 140.0f);
                if (sd > 0)
                    sof_damage_entity(other, player, sd, blast, true);
            }
        }
    }
}

/* -------------------------------------------------------------------------
 * BSP Entity String Parser & Spawner
 * ------------------------------------------------------------------------- */
typedef struct {
    char key[64];
    char val[256];
} sof_kv_t;

static const char *sof_kv_get(const sof_kv_t *kvs, int count, const char *key)
{
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp(kvs[i].key, key))
            return kvs[i].val;
    }
    return NULL;
}

static void sof_parse_vec3(const char *s, vec3_t out)
{
    VectorClear(out);
    if (s)
        sscanf(s, "%f %f %f", &out[0], &out[1], &out[2]);
}

static void sof_spawn_entity(const sof_kv_t *kvs, int kv_count)
{
    const char *cn = sof_kv_get(kvs, kv_count, "classname");
    if (!cn || !cn[0])
        return;

    if (!Q_stricmp(cn, "worldspawn")) {
        const char *sky = sof_kv_get(kvs, kv_count, "sky");
        const char *mus = sof_kv_get(kvs, kv_count, "musicset");
        const char *msg = sof_kv_get(kvs, kv_count, "message");
        const char *maxh = sof_kv_get(kvs, kv_count, "maxDeadHostages");
        if (sky && sky[0])
            Q_strlcpy(g_sof.sky, sky, sizeof(g_sof.sky));
        if (mus && mus[0])
            Q_strlcpy(g_sof.musicset, mus, sizeof(g_sof.musicset));
        if (msg && msg[0])
            Q_strlcpy(g_sof.level_title, msg, sizeof(g_sof.level_title));
        if (maxh && maxh[0])
            g_sof.max_hostages = atoi(maxh);
        if (g_sof.max_hostages <= 0)
            g_sof.max_hostages = 3;
        return;
    }

    /* Skip non-runtime compiler / waypoint entities */
    if (!Q_stricmp(cn, "light") || !Q_stricmp(cn, "func_group") ||
        !Q_stricmp(cn, "info_null") || !Q_stricmp(cn, "info_notnull") ||
        !Q_stricmp(cn, "point_combat") || !Q_stricmp(cn, "path_corner") ||
        !Q_stricmp(cn, "script_runner") || !Q_stricmp(cn, "func_remote_camera") ||
        !Q_stricmp(cn, "func_ambientset") || !Q_stricmp(cn, "func_fade") ||
        !Q_stricmp(cn, "func_camerashake") || cn[0] == '_') {
        return;
    }

    sof_edict_t *ent = sof_alloc_edict();
    if (!ent)
        return;

    Q_strlcpy(ent->classname, cn, sizeof(ent->classname));

    const char *s_origin = sof_kv_get(kvs, kv_count, "origin");
    const char *s_angles = sof_kv_get(kvs, kv_count, "angles");
    const char *s_angle  = sof_kv_get(kvs, kv_count, "angle");
    const char *s_model  = sof_kv_get(kvs, kv_count, "model");
    const char *s_target = sof_kv_get(kvs, kv_count, "target");
    const char *s_tname  = sof_kv_get(kvs, kv_count, "targetname");
    const char *s_msg    = sof_kv_get(kvs, kv_count, "message");
    const char *s_map    = sof_kv_get(kvs, kv_count, "map");
    const char *s_health = sof_kv_get(kvs, kv_count, "health");
    const char *s_speed  = sof_kv_get(kvs, kv_count, "speed");
    const char *s_wait   = sof_kv_get(kvs, kv_count, "wait");
    const char *s_lip    = sof_kv_get(kvs, kv_count, "lip");
    const char *s_sf     = sof_kv_get(kvs, kv_count, "spawnflags");

    if (s_origin) sof_parse_vec3(s_origin, ent->e.s.origin);
    if (s_angles) sof_parse_vec3(s_angles, ent->e.s.angles);
    else if (s_angle) ent->e.s.angles[1] = (float)atof(s_angle);
    if (s_target) Q_strlcpy(ent->target, s_target, sizeof(ent->target));
    if (s_tname)  Q_strlcpy(ent->targetname, s_tname, sizeof(ent->targetname));
    if (s_msg)    Q_strlcpy(ent->message, s_msg, sizeof(ent->message));
    if (s_map)    Q_strlcpy(ent->map, s_map, sizeof(ent->map));
    ent->spawnflags = s_sf ? atoi(s_sf) : 0;
    ent->speed = s_speed ? (float)atof(s_speed) : 100.0f;
    ent->wait_sec = s_wait ? (float)atof(s_wait) : 3.0f;
    ent->lip = s_lip ? (float)atof(s_lip) : 8.0f;

    /* Spawn points */
    if (!Q_stricmp(cn, "info_player_start")) {
        ent->kind = SOF_ENT_SPAWN_SP;
        return;
    }
    if (!Q_stricmp(cn, "info_player_deathmatch")) {
        ent->kind = SOF_ENT_SPAWN_DM;
        return;
    }

    /* Brush entities */
    if (s_model && s_model[0] == '*') {
        g_sof.gi.setmodel(&ent->e, s_model);
        if (!Q_stricmp(cn, "func_door")) {
            ent->kind = SOF_ENT_DOOR;
            ent->e.solid = SOLID_BSP;
            sof_set_movedir(ent->e.s.angles, ent->movedir);
            VectorCopy(ent->e.s.origin, ent->pos1);
            vec3_t size;
            VectorSubtract(ent->e.maxs, ent->e.mins, size);
            float dist = fabsf(ent->movedir[0]) * size[0] +
                         fabsf(ent->movedir[1]) * size[1] +
                         fabsf(ent->movedir[2]) * size[2] - ent->lip;
            if (dist < 16.0f) dist = 64.0f;
            VectorMA(ent->pos1, dist, ent->movedir, ent->pos2);
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "func_door_rotating") || !Q_stricmp(cn, "func_door_rotating_smart")) {
            ent->kind = SOF_ENT_DOOR_ROT;
            ent->e.solid = SOLID_BSP;
            VectorCopy(ent->e.s.angles, ent->ang1);
            VectorCopy(ent->e.s.angles, ent->ang2);
            ent->ang2[1] += 90.0f;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "func_breakable_brush")) {
            ent->kind = SOF_ENT_BREAKABLE;
            ent->e.solid = SOLID_BSP;
            ent->health = s_health ? atoi(s_health) : 40;
            if (ent->health <= 0) ent->health = 40;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "func_button")) {
            ent->kind = SOF_ENT_BUTTON;
            ent->e.solid = SOLID_BSP;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "func_wall") || !Q_stricmp(cn, "func_plat") || !Q_stricmp(cn, "func_train")) {
            ent->kind = SOF_ENT_WALL;
            ent->e.solid = SOLID_BSP;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "trigger_once")) {
            ent->kind = SOF_ENT_TRIGGER_ONCE;
            ent->e.solid = SOLID_TRIGGER;
            ent->e.svflags = SVF_NOCLIENT;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "trigger_multiple")) {
            ent->kind = SOF_ENT_TRIGGER_MULT;
            ent->e.solid = SOLID_TRIGGER;
            ent->e.svflags = SVF_NOCLIENT;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "trigger_push")) {
            ent->kind = SOF_ENT_TRIGGER_PUSH;
            ent->e.solid = SOLID_TRIGGER;
            ent->e.svflags = SVF_NOCLIENT;
            sof_set_movedir(ent->e.s.angles, ent->movedir);
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        if (!Q_stricmp(cn, "target_changelevel")) {
            ent->kind = SOF_ENT_CHANGELEVEL;
            ent->e.solid = SOLID_TRIGGER;
            ent->e.svflags = SVF_NOCLIENT;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        sof_free_edict(ent);
        return;
    }

    if (!Q_stricmp(cn, "trigger_relay")) {
        ent->kind = SOF_ENT_TRIGGER_RELAY;
        return;
    }
    if (!Q_stricmp(cn, "target_changelevel")) {
        ent->kind = SOF_ENT_CHANGELEVEL;
        return;
    }

    /* Pickups: health, armor, weapons, ammo, equipment */
    if (!Q_strncasecmp(cn, "item_", 5)) {
        ent->kind = SOF_ENT_PICKUP;
        const char *mdl = "ghoul/items/pick-ups/ammo/box.ghb";
        if (!Q_stricmp(cn, "item_health_small")) {
            mdl = "ghoul/items/pick-ups/healthsm/health.ghb";
            ent->item_subtype = 100 + 15;
        } else if (!Q_stricmp(cn, "item_health_large")) {
            mdl = "ghoul/items/pick-ups/healthbig/health.ghb";
            ent->item_subtype = 100 + 35;
        } else if (!Q_stricmp(cn, "item_equip_armor")) {
            mdl = "ghoul/items/pick-ups/armor/armor.ghb";
            ent->item_subtype = 200 + 50;
        } else if (!Q_stricmp(cn, "item_equip_c4")) {
            ent->item_subtype = 300 + SOF_ITEM_C4;
        } else if (!Q_stricmp(cn, "item_equip_flashpack")) {
            ent->item_subtype = 300 + SOF_ITEM_FLASHPAK;
        } else if (!Q_stricmp(cn, "item_equip_grenade")) {
            ent->item_subtype = 300 + SOF_ITEM_GRENADE;
        } else if (!Q_stricmp(cn, "item_equip_medkit")) {
            mdl = "ghoul/items/pick-ups/healthbig/health.ghb";
            ent->item_subtype = 300 + SOF_ITEM_MEDKIT;
        } else if (!Q_stricmp(cn, "item_equip_nightvision")) {
            ent->item_subtype = 300 + SOF_ITEM_NVG;
        } else if (!Q_stricmp(cn, "item_weapon_pistol2")) {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_9mm.ghb";
            ent->item_subtype = 400 + SOF_WEAP_PISTOL2;
        } else if (!Q_stricmp(cn, "item_weapon_shotgun")) {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_shotgun.ghb";
            ent->item_subtype = 400 + SOF_WEAP_SHOTGUN;
        } else if (!Q_stricmp(cn, "item_weapon_assault_rifle")) {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_556.ghb";
            ent->item_subtype = 400 + SOF_WEAP_ASSAULT;
        } else if (!Q_stricmp(cn, "item_weapon_sniper")) {
            ent->item_subtype = 400 + SOF_WEAP_SNIPER;
        } else if (!Q_stricmp(cn, "item_weapon_rocket")) {
            ent->item_subtype = 400 + SOF_WEAP_ROCKET;
        } else if (!Q_stricmp(cn, "item_weapon_machinegun") || !Q_stricmp(cn, "item_weapon_mpistol")) {
            ent->item_subtype = 400 + SOF_WEAP_SMG;
        } else if (strstr(cn, "shotgun")) {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_shotgun.ghb";
            ent->item_subtype = 500 + SOF_WEAP_SHOTGUN;
        } else if (strstr(cn, "pistol2")) {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_9mm.ghb";
            ent->item_subtype = 500 + SOF_WEAP_PISTOL2;
        } else if (strstr(cn, "pistol")) {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_9mm.ghb";
            ent->item_subtype = 500 + SOF_WEAP_PISTOL1;
        } else if (strstr(cn, "rocket")) {
            ent->item_subtype = 500 + SOF_WEAP_ROCKET;
        } else {
            mdl = "ghoul/items/pick-ups/ammo_single/ammo_556.ghb";
            ent->item_subtype = 500 + SOF_WEAP_ASSAULT;
        }

        ent->e.s.modelindex = sof_try_modelindex(mdl);
        ent->e.s.effects |= EF_ROTATE;
        VectorSet(ent->e.mins, -14, -14, -12);
        VectorSet(ent->e.maxs,  14,  14,  16);
        ent->e.solid = SOLID_TRIGGER;
        g_sof.gi.linkentity(&ent->e);
        return;
    }

    /* Explosive & decorative props */
    if (!Q_strncasecmp(cn, "misc_", 5)) {
        const char *mdl = NULL;
        bool explosive = false;
        if (strstr(cn, "barrel")) {
            mdl = "ghoul/objects/generic/barrel_chemical/barrel.ghb";
            if (!FS_FileExists(mdl))
                mdl = "ghoul/objects/generic/barrel_burning/barrel.ghb";
            explosive = (strstr(cn, "chemical") != NULL || strstr(cn, "burning") != NULL);
        } else if (strstr(cn, "propane") || strstr(cn, "tank")) {
            mdl = "ghoul/objects/generic/tank_propane/tank.ghb";
            explosive = true;
        } else if (strstr(cn, "trashcan")) {
            mdl = "ghoul/objects/newyork/trashcan/trashcan.ghb";
        } else if (strstr(cn, "bench")) {
            mdl = "ghoul/objects/generic/bench/bench.ghb";
        } else if (strstr(cn, "nuke")) {
            mdl = "ghoul/objects/uganda/nuke/nuke.ghb";
        } else if (strstr(cn, "truck")) {
            mdl = "ghoul/objects/bosnia/truck_old/truck.ghb";
        } else if (strstr(cn, "tv_ceiling")) {
            mdl = "ghoul/objects/generic/tv_ceiling/tv.ghb";
        }

        int midx = mdl ? sof_try_modelindex(mdl) : 0;
        if (midx > 0) {
            ent->kind = explosive ? SOF_ENT_EXPLOSIVE_PROP : SOF_ENT_PROP;
            ent->e.s.modelindex = midx;
            ent->health = explosive ? 30 : 0;
            VectorSet(ent->e.mins, -14, -14, 0);
            VectorSet(ent->e.maxs,  14,  14, 36);
            ent->e.solid = SOLID_BBOX;
            g_sof.gi.linkentity(&ent->e);
            return;
        }
        sof_free_edict(ent);
        return;
    }

    /* Ambient map weather / fire / steam / spark emitters (fx_*) */
    if (!Q_strncasecmp(cn, "fx_", 3)) {
        if (strstr(cn, "rain"))        ent->item_subtype = SOF_TE_SPLASH_RAIN;
        else if (strstr(cn, "snow"))   ent->item_subtype = SOF_TE_SPLASH_SNOW;
        else if (strstr(cn, "fire") || strstr(cn, "flame")) ent->item_subtype = SOF_TE_SPLASH_FLAME;
        else if (strstr(cn, "steam") || strstr(cn, "smoke")) ent->item_subtype = SOF_TE_SPLASH_STEAM;
        else                           ent->item_subtype = 0;
        if (ent->item_subtype > 0 || strstr(cn, "spark")) {
            ent->kind = SOF_ENT_FX_EMITTER;
            ent->e.svflags = SVF_NOCLIENT;
            ent->next_think_ms = g_sof.time_ms + 400 + (ent->e.s.number & 7) * 70;
            return;
        }
    }

    /* Enemies, SWAT allies, and civilian hostages (m_*) */
    if (!Q_strncasecmp(cn, "m_", 2)) {
        bool is_hostage = (strstr(cn, "tourist") != NULL ||
                           strstr(cn, "politician") != NULL ||
                           strstr(cn, "swat") != NULL ||
                           strstr(cn, "msam") != NULL ||
                           strstr(cn, "mcharacter") != NULL);
        ent->kind = is_hostage ? SOF_ENT_HOSTAGE : SOF_ENT_ENEMY;
        ent->health = is_hostage ? 60 : (strstr(cn, "boss") ? 220 : 85);
        ent->max_health = ent->health;

        const char *mdl = "ghoul/enemy/meso/meso_menu1.ghb";
        if (!FS_FileExists(mdl))
            mdl = "ghoul/enemy/meso/meso_tut1.ghb";
        ent->e.s.modelindex = sof_try_modelindex(mdl);
        VectorSet(ent->e.mins, -16, -16, -24);
        VectorSet(ent->e.maxs,  16,  16,  32);
        ent->e.solid = SOLID_BBOX;
        ent->e.clipmask = MASK_MONSTERSOLID;
        if (ent->kind == SOF_ENT_ENEMY)
            g_sof.total_enemies++;
        g_sof.gi.linkentity(&ent->e);
        return;
    }

    sof_free_edict(ent);
}

static void sof_parse_entities_string(const char *entities)
{
    if (!entities)
        return;

    const char *p = entities;
    while (true) {
        char *tok = COM_Parse(&p);
        if (!tok[0])
            break;
        if (tok[0] != '{')
            break;

        sof_kv_t kvs[SOF_MAX_ENT_FIELDS];
        int kv_count = 0;
        while (true) {
            char *key = COM_Parse(&p);
            if (!key[0] || key[0] == '}')
                break;
            char kbuf[64];
            Q_strlcpy(kbuf, key, sizeof(kbuf));
            char *val = COM_Parse(&p);
            if (kv_count < SOF_MAX_ENT_FIELDS) {
                Q_strlcpy(kvs[kv_count].key, kbuf, sizeof(kvs[kv_count].key));
                Q_strlcpy(kvs[kv_count].val, val, sizeof(kvs[kv_count].val));
                kv_count++;
            }
        }
        sof_spawn_entity(kvs, kv_count);
    }
}

/* -------------------------------------------------------------------------
 * Client lifecycle & Player Movement
 * ------------------------------------------------------------------------- */
static void sof_give_default_loadout(sof_client_t *cl)
{
    cl->health = 100;
    cl->max_health = 100;
    cl->armor = 50;
    cl->owned_weapons = (1u << SOF_WEAP_KNIFE) |
                        (1u << SOF_WEAP_PISTOL1) |
                        (1u << SOF_WEAP_SHOTGUN) |
                        (1u << SOF_WEAP_ASSAULT) |
                        (1u << SOF_WEAP_SNIPER);

    for (int i = 1; i < SOF_WEAP_COUNT; i++) {
        const sof_weapon_def_t *def = SoF_GetWeaponDef((sof_weapon_id_t)i);
        if (cl->owned_weapons & (1u << (unsigned)i)) {
            cl->clip[i] = def->clip_size;
            cl->reserve[i] = def->clip_size * 3;
        } else {
            cl->clip[i] = 0;
            cl->reserve[i] = 0;
        }
    }

    cl->item_counts[SOF_ITEM_FLASHPAK] = 2;
    cl->item_counts[SOF_ITEM_GRENADE]  = 2;
    cl->item_counts[SOF_ITEM_C4]       = 1;
    cl->item_counts[SOF_ITEM_MEDKIT]   = 1;
    cl->item_counts[SOF_ITEM_NVG]      = 1;
    cl->active_item = SOF_ITEM_FLASHPAK;

    cl->weapon = SOF_WEAP_NONE;
    sof_select_weapon(cl, SOF_WEAP_PISTOL1);
}

static void sof_sync_player_stats(sof_edict_t *player, sof_client_t *cl)
{
    player_state_t *ps = &cl->gc.ps;
    memset(ps->stats, 0, sizeof(ps->stats));

    ps->stats[SOF_STAT_HEALTH]        = (int16_t)cl->health;
    ps->stats[SOF_STAT_ARMOR]         = (int16_t)cl->armor;
    int weap_idx = (cl->weapon >= SOF_WEAP_NONE && cl->weapon < SOF_WEAP_COUNT) ? (int)cl->weapon : 0;
    int item_idx = (cl->active_item >= 0 && cl->active_item < SOF_ITEM_COUNT) ? (int)cl->active_item : 0;
    ps->stats[SOF_STAT_WEAPON]        = (int16_t)weap_idx;
    ps->stats[SOF_STAT_CLIP]          = (int16_t)cl->clip[weap_idx];
    ps->stats[SOF_STAT_RESERVE]       = (int16_t)cl->reserve[weap_idx];
    ps->stats[SOF_STAT_ITEM]          = (int16_t)item_idx;
    ps->stats[SOF_STAT_ITEM_COUNT]    = (int16_t)cl->item_counts[item_idx];
    ps->stats[SOF_STAT_NOISE]         = (int16_t)cl->noise_level;
    ps->stats[SOF_STAT_KILLS]         = (int16_t)g_sof.kills;
    ps->stats[SOF_STAT_TOTAL_ENEMIES] = (int16_t)g_sof.total_enemies;
    ps->stats[SOF_STAT_HOSTAGES_LOST] = (int16_t)g_sof.hostages_lost;
    ps->stats[SOF_STAT_MAX_HOSTAGES]  = (int16_t)g_sof.max_hostages;
    ps->stats[SOF_STAT_FRAGS]         = (int16_t)cl->frags;
    ps->stats[SOF_STAT_OWNED_WEAPS]   = (int16_t)(cl->owned_weapons & 0x7FFFu);

    int flags = 0;
    if (cl->scoped) flags |= SOF_HUDFLAG_SCOPE;
    if (cl->nvg_active) flags |= SOF_HUDFLAG_NVG;
    if (cl->show_objectives) flags |= SOF_HUDFLAG_OBJECTIVES;
    if (cl->show_scoreboard) flags |= SOF_HUDFLAG_SCOREBOARD;
    if (cl->flash_alpha > 0.05f) flags |= SOF_HUDFLAG_FLASHED;
    if (cl->reload_end_ms > g_sof.time_ms) flags |= SOF_HUDFLAG_RELOADING;
    ps->stats[SOF_STAT_FLAGS] = (int16_t)flags;

    if (cl->hitzone_clear_ms > g_sof.time_ms)
        ps->stats[SOF_STAT_HITZONE] = (int16_t)cl->last_hitzone;
    else
        ps->stats[SOF_STAT_HITZONE] = 0;

    ps->fov = cl->scoped ? 30.0f : 90.0f;

    /* Screen blends: NVG green tint, damage flash, flashbang */
    Vector4Clear(ps->screen_blend);
    if (cl->nvg_active) {
        ps->screen_blend[0] = 0.05f;
        ps->screen_blend[1] = 0.45f;
        ps->screen_blend[2] = 0.08f;
        ps->screen_blend[3] = 0.30f;
    }
    if (cl->damage_alpha > 0.01f) {
        ps->screen_blend[0] = 0.75f;
        ps->screen_blend[1] = 0.05f;
        ps->screen_blend[2] = 0.05f;
        ps->screen_blend[3] = min(cl->damage_alpha, 0.65f);
    }
    if (cl->flash_alpha > 0.01f) {
        ps->screen_blend[0] = 1.0f;
        ps->screen_blend[1] = 1.0f;
        ps->screen_blend[2] = 1.0f;
        ps->screen_blend[3] = min(cl->flash_alpha, 0.90f);
    }

    (void)player;
}

static trace_t q_gameabi sof_pm_trace(const vec3_t start, const vec3_t mins,
                                      const vec3_t maxs, const vec3_t end,
                                      const edict_t *passent, contents_t contentmask)
{
    return g_sof.gi.trace(start, mins, maxs, end, (edict_t *)passent,
                          contentmask ? contentmask : MASK_PLAYERSOLID);
}

static contents_t sof_pm_pointcontents(const vec3_t point)
{
    return g_sof.gi.pointcontents(point);
}

static void sof_touch_pickups_and_triggers(sof_edict_t *player, sof_client_t *cl)
{
    for (int i = g_sof.max_clients + 1; i < g_sof.ge.num_edicts; i++) {
        sof_edict_t *ent = &g_sof.edicts[i];
        if (!ent->e.inuse)
            continue;
        if (ent->e.solid != SOLID_TRIGGER)
            continue;
        /* AABB overlap test */
        if (player->e.absmax[0] < ent->e.absmin[0] || player->e.absmin[0] > ent->e.absmax[0] ||
            player->e.absmax[1] < ent->e.absmin[1] || player->e.absmin[1] > ent->e.absmax[1] ||
            player->e.absmax[2] < ent->e.absmin[2] || player->e.absmin[2] > ent->e.absmax[2])
            continue;

        if (ent->kind == SOF_ENT_PICKUP) {
            if (ent->respawn_ms > g_sof.time_ms)
                continue;
            int cat = ent->item_subtype / 100;
            int val = ent->item_subtype % 100;
            bool taken = false;
            if (cat == 1 && cl->health < cl->max_health) {
                cl->health = min(cl->max_health, cl->health + val);
                taken = true;
            } else if (cat == 2 && cl->armor < 100) {
                cl->armor = min(100, cl->armor + val);
                taken = true;
            } else if (cat == 3 && val > 0 && val < SOF_ITEM_COUNT) {
                cl->item_counts[val]++;
                cl->active_item = (sof_item_id_t)val;
                taken = true;
            } else if (cat == 4 && val > 0 && val < SOF_WEAP_COUNT) {
                const sof_weapon_def_t *wd = SoF_GetWeaponDef((sof_weapon_id_t)val);
                cl->owned_weapons |= (1u << (unsigned)val);
                cl->clip[val] = wd->clip_size;
                cl->reserve[val] = min(wd->max_reserve, cl->reserve[val] + wd->clip_size * 2);
                taken = true;
            } else if (cat == 5 && val > 0 && val < SOF_WEAP_COUNT) {
                const sof_weapon_def_t *wd = SoF_GetWeaponDef((sof_weapon_id_t)val);
                if (cl->reserve[val] < wd->max_reserve) {
                    cl->reserve[val] = min(wd->max_reserve, cl->reserve[val] + wd->clip_size);
                    taken = true;
                }
            }
            if (taken) {
                sof_play_sound(player, CHAN_ITEM, g_sof.snd_pickup, 0.85f);
                if (g_sof.is_deathmatch) {
                    ent->respawn_ms = g_sof.time_ms + 15000;
                    ent->e.svflags |= SVF_NOCLIENT;
                } else {
                    sof_free_edict(ent);
                }
            }
        } else if (ent->kind == SOF_ENT_TRIGGER_ONCE || ent->kind == SOF_ENT_TRIGGER_MULT) {
            if (ent->state_time_ms > g_sof.time_ms)
                continue;
            if (ent->message[0])
                g_sof.gi.Center_Print(&player->e, va("%s\n", ent->message));
            if (ent->target[0])
                sof_activate_targets(ent->target, player);
            if (ent->kind == SOF_ENT_TRIGGER_ONCE)
                sof_free_edict(ent);
            else
                ent->state_time_ms = g_sof.time_ms + (int64_t)(ent->wait_sec * 1000.0f);
        } else if (ent->kind == SOF_ENT_TRIGGER_PUSH) {
            VectorScale(ent->movedir, ent->speed > 0 ? ent->speed : 400.0f, cl->velocity);
        } else if (ent->kind == SOF_ENT_CHANGELEVEL && ent->map[0]) {
            if (sof_is_safe_map_name(ent->map))
                g_sof.gi.AddCommandString(va("map \"%s\"\n", ent->map));
            return;
        }
    }
}

static void sof_try_use_world(sof_edict_t *player, sof_client_t *cl)
{
    vec3_t forward, start, end;
    AngleVectors(cl->viewangles, forward, NULL, NULL);
    VectorCopy(player->e.s.origin, start);
    start[2] += cl->gc.ps.viewoffset[2];
    VectorMA(start, 96.0f, forward, end);

    trace_t tr = g_sof.gi.trace(start, vec3_origin, vec3_origin, end, &player->e, MASK_SOLID);
    if (tr.fraction < 1.0f && tr.ent && tr.ent != &g_sof.edicts[0].e) {
        sof_edict_t *hit = (sof_edict_t *)tr.ent;
        if (hit->kind == SOF_ENT_DOOR || hit->kind == SOF_ENT_DOOR_ROT) {
            if (hit->mover_state == 0 || hit->mover_state == 3) {
                hit->mover_state = 1;
                hit->state_time_ms = g_sof.time_ms;
                sof_play_sound(hit, CHAN_VOICE, g_sof.snd_door, 0.9f);
            }
        } else if (hit->kind == SOF_ENT_BUTTON) {
            sof_play_sound(hit, CHAN_VOICE, g_sof.snd_pickup, 0.9f);
            if (hit->target[0])
                sof_activate_targets(hit->target, player);
        }
    }
}

/* -------------------------------------------------------------------------
 * game_export_t callbacks
 * ------------------------------------------------------------------------- */
static void SoF_PreInit(void)
{
}

static void SoF_Init(void)
{
    cvar_t *mc = g_sof.gi.cvar("maxclients", "1", CVAR_SERVERINFO | CVAR_LATCH);
    g_sof.max_clients = mc ? Q_clip(mc->integer, 1, SOF_MAX_CLIENTS) : 1;

    cvar_t *dm = g_sof.gi.cvar("deathmatch", "0", CVAR_LATCH);
    g_sof.is_deathmatch = (dm && dm->integer != 0) || (g_sof.max_clients > 1);

    g_sof.edicts  = Z_Mallocz(SOF_MAX_EDICTS * sizeof(sof_edict_t));
    g_sof.clients = Z_Mallocz((size_t)g_sof.max_clients * sizeof(sof_client_t));

    for (int i = 0; i < SOF_MAX_EDICTS; i++)
        g_sof.edicts[i].e.s.number = i;
    for (int i = 0; i < g_sof.max_clients; i++) {
        g_sof.edicts[i + 1].e.client = &g_sof.clients[i].gc;
    }

    g_sof.ge.edicts = &g_sof.edicts[0].e;
    g_sof.ge.edict_size = sizeof(sof_edict_t);
    g_sof.ge.num_edicts = g_sof.max_clients + 1;
    g_sof.ge.max_edicts = SOF_MAX_EDICTS;
}

static void SoF_Shutdown(void)
{
    Z_Free(g_sof.edicts);
    Z_Free(g_sof.clients);
    g_sof.edicts = NULL;
    g_sof.clients = NULL;
    g_sof.ge.edicts = NULL;
    g_sof.ge.num_edicts = 0;
}

static void SoF_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    (void)spawnpoint;

    /* Reset non-client edicts */
    for (int i = g_sof.max_clients + 1; i < SOF_MAX_EDICTS; i++) {
        memset(&g_sof.edicts[i], 0, sizeof(sof_edict_t));
        g_sof.edicts[i].e.s.number = i;
    }
    g_sof.ge.num_edicts = g_sof.max_clients + 1;
    g_sof.edict_alloc_hint = g_sof.max_clients + 1;
    g_sof.edicts[0].e.inuse = true;
    g_sof.edicts[0].kind = SOF_ENT_WORLD;
    g_sof.edicts[0].e.solid = SOLID_BSP;
    g_sof.edicts[0].e.s.modelindex = 1;

    g_sof.time_ms = 0;
    g_sof.frame_num = 0;
    g_sof.total_enemies = 0;
    g_sof.kills = 0;
    g_sof.hostages_lost = 0;
    g_sof.max_hostages = 3;
    Q_strlcpy(g_sof.mapname, mapname ? mapname : "", sizeof(g_sof.mapname));
    Q_strlcpy(g_sof.sky, "ny", sizeof(g_sof.sky));
    g_sof.musicset[0] = '\0';
    g_sof.music_has_action = false;
    g_sof.music_in_action = false;
    g_sof.music_last_combat_ms = 0;
    Q_strlcpy(g_sof.level_title, mapname ? mapname : "Soldier of Fortune", sizeof(g_sof.level_title));

    sof_precache_sounds();
    sof_parse_entities_string(entstring);

    /* Inspect .dms music script so dynamic Tension <-> Action mood transitions
     * only trigger on single-player maps whose .dms defines an Action track. */
    if (g_sof.musicset[0]) {
        char dms_path[MAX_QPATH];
        Q_snprintf(dms_path, sizeof(dms_path), "sound/music/%s.dms", g_sof.musicset);
        void *dms_raw = NULL;
        int dms_len = FS_LoadFile(dms_path, &dms_raw);
        if (dms_len > 0 && dms_raw) {
            sof_dms_t dms;
            if (SoF_ParseDMS(dms_raw, (size_t)dms_len, &dms) == Q_ERR_SUCCESS) {
                for (uint32_t ti = 0; ti < dms.num_tracks; ti++) {
                    if (dms.tracks[ti].mood_type == 3 ||
                        Q_stristr(dms.tracks[ti].left_path, "action") != NULL) {
                        g_sof.music_has_action = true;
                        break;
                    }
                }
            }
            FS_FreeFile(dms_raw);
        }
    }

    /* Configure sky, music, gravity, airaccel, and map title configstrings */
    g_sof.gi.configstring(CS_NAME, g_sof.level_title);
    g_sof.gi.configstring(CS_CDTRACK, g_sof.musicset);
    g_sof.gi.configstring(CS_SKY, g_sof.sky);
    g_sof.gi.configstring(CS_SKYROTATE, "0");
    g_sof.gi.configstring(CS_SKYAXIS, "0 0 1");
    g_sof.gi.configstring(CS_AIRACCEL, "2");
    g_sof.gi.configstring(CS_MAXCLIENTS, va("%d", g_sof.max_clients));

    /* Precache all weapon viewmodels and sequence ranges so switching is instantaneous */
    sof_precache_weapon_anims();

    Com_Printf("SoF: Spawned '%s' (sky=%s, enemies=%d, edicts=%d)\n",
               g_sof.mapname, g_sof.sky, g_sof.total_enemies, g_sof.ge.num_edicts);
}

static bool SoF_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    int idx = ent->s.number - 1;
    if (idx < 0 || idx >= g_sof.max_clients)
        return false;

    sof_client_t *cl = &g_sof.clients[idx];
    if (!cl->pers_loaded && !cl->level_loaded) {
        memset(cl, 0, sizeof(*cl));
        sof_give_default_loadout(cl);
    } else {
        /* Preserve saved health, armor, weapons, items, frags, viewangles, and
         * level_loaded across loadgame reconnect; reset transient fields only. */
        cl->in_game = false;
        cl->old_buttons = 0;
        cl->next_fire_ms = 0;
        cl->reload_end_ms = 0;
        cl->hitzone_clear_ms = 0;
        cl->last_hitzone = SOF_HITZONE_NONE;
        cl->wanim_kind = SOF_WANIM_IDLE;
        cl->wanim_start_ms = 0;
        VectorClear(cl->velocity);
        if (!cl->pers_loaded) {
            sof_give_default_loadout(cl);
        }
    }
    cl->connected = true;
    Q_strlcpy(cl->userinfo, userinfo ? userinfo : "", sizeof(cl->userinfo));
    const char *name = Info_ValueForKey(cl->userinfo, "name");
    Q_strlcpy(cl->netname, (name && name[0]) ? name : "John Mullins", sizeof(cl->netname));
    return true;
}

static void SoF_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    int idx = ent->s.number - 1;
    if (idx < 0 || idx >= g_sof.max_clients)
        return;
    sof_client_t *cl = &g_sof.clients[idx];
    Q_strlcpy(cl->userinfo, userinfo ? userinfo : "", sizeof(cl->userinfo));
    const char *name = Info_ValueForKey(cl->userinfo, "name");
    if (name && name[0])
        Q_strlcpy(cl->netname, name, sizeof(cl->netname));
}

static void SoF_ClientBegin(edict_t *ent)
{
    int idx = ent->s.number - 1;
    if (idx < 0 || idx >= g_sof.max_clients)
        return;

    sof_edict_t *player = &g_sof.edicts[idx + 1];
    sof_client_t *cl = &g_sof.clients[idx];
    cl->in_game = true;

    player->e.inuse = true;
    player->kind = SOF_ENT_PLAYER;
    player->e.client = &cl->gc;
    player->e.solid = SOLID_BBOX;
    player->e.clipmask = MASK_PLAYERSOLID;
    VectorSet(player->e.mins, -16, -16, -24);
    VectorSet(player->e.maxs,  16,  16,  32);

    if (!cl->level_loaded) {
        /* Find appropriate spawn point (DM spawn for DM maps or SP start) */
        sof_edict_t *chosen = NULL;
        sof_ent_kind_t want = g_sof.is_deathmatch ? SOF_ENT_SPAWN_DM : SOF_ENT_SPAWN_SP;
        int dm_pick = idx;
        for (int pass = 0; pass < 2 && !chosen; pass++) {
            for (int i = g_sof.max_clients + 1; i < g_sof.ge.num_edicts; i++) {
                sof_edict_t *sp = &g_sof.edicts[i];
                if (!sp->e.inuse)
                    continue;
                if ((pass == 0 && sp->kind == want) ||
                    (pass == 1 && (sp->kind == SOF_ENT_SPAWN_SP || sp->kind == SOF_ENT_SPAWN_DM))) {
                    chosen = sp;
                    if (want != SOF_ENT_SPAWN_DM || dm_pick-- <= 0)
                        break;
                }
            }
        }

        if (chosen) {
            VectorCopy(chosen->e.s.origin, player->e.s.origin);
            player->e.s.origin[2] += 8.0f;
            VectorCopy(chosen->e.s.angles, cl->viewangles);
        } else {
            VectorSet(player->e.s.origin, 0, 0, 32);
            VectorClear(cl->viewangles);
        }
    }
    cl->level_loaded = false;
    cl->pers_loaded = false;

    VectorClear(cl->velocity);
    VectorCopy(player->e.s.origin, cl->gc.ps.pmove.origin);
    VectorClear(cl->gc.ps.pmove.velocity);
    VectorSet(cl->gc.ps.viewoffset, 0, 0, 22);
    VectorCopy(cl->viewangles, cl->gc.ps.viewangles);
    for (int a = 0; a < 3; a++)
        cl->gc.ps.pmove.delta_angles[a] = anglemod(cl->viewangles[a] - cl->last_cmd_angles[a]);
    cl->gc.ps.pmove.gravity = 800;

    player->e.s.modelindex = MODELINDEX_PLAYER;
    sof_update_viewmodel(cl);
    sof_sync_player_stats(player, cl);
    g_sof.gi.linkentity(&player->e);

    g_sof.gi.Client_Print(&player->e, PRINT_HIGH,
                          va("Soldier of Fortune - %s (John Mullins deployed)\n",
                             g_sof.level_title));
}

static void SoF_ClientDisconnect(edict_t *ent)
{
    int idx = ent->s.number - 1;
    if (idx < 0 || idx >= g_sof.max_clients)
        return;
    g_sof.clients[idx].connected = false;
    g_sof.clients[idx].in_game = false;
    g_sof.gi.unlinkentity(ent);
    ent->inuse = false;
}

static void SoF_ClientThink(edict_t *ent, usercmd_t *ucmd)
{
    int idx = ent->s.number - 1;
    if (idx < 0 || idx >= g_sof.max_clients)
        return;
    sof_edict_t *player = &g_sof.edicts[idx + 1];
    sof_client_t *cl = &g_sof.clients[idx];
    if (!cl->in_game)
        return;

    VectorCopy(ucmd->angles, cl->last_cmd_angles);

    sof_finish_reload(cl);

    /* Decay screen feedback and noise meter */
    float dt = (float)ucmd->msec * 0.001f;
    if (cl->damage_alpha > 0.0f)
        cl->damage_alpha = max(0.0f, cl->damage_alpha - dt * 1.5f);
    if (cl->flash_alpha > 0.0f)
        cl->flash_alpha = max(0.0f, cl->flash_alpha - dt * 0.7f);
    if (cl->noise_level > 10)
        cl->noise_level = max(10, cl->noise_level - (int)(dt * 60.0f));

    /* Movement via engine Pmove (ucmd->angles are already degrees in vec3_t) */
    pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s = cl->gc.ps.pmove;
    pm.s.pm_type = cl->noclip_mode ? PM_SPECTATOR : PM_NORMAL;
    pm.s.gravity = 800;
    VectorCopy(player->e.s.origin, pm.s.origin);
    VectorCopy(cl->velocity, pm.s.velocity);
    pm.cmd = *ucmd;
    pm.player = &player->e;
    pm.trace = sof_pm_trace;
    pm.pointcontents = sof_pm_pointcontents;
    pm.snapinitial = false;

    pmoveParams_t pmp;
    PmoveInit(&pmp);
    Pmove(&pm, &pmp);

    cl->gc.ps.pmove = pm.s;
    VectorCopy(pm.s.origin, player->e.s.origin);
    VectorCopy(pm.s.velocity, cl->velocity);
    VectorCopy(pm.mins, player->e.mins);
    VectorCopy(pm.maxs, player->e.maxs);
    VectorCopy(pm.viewangles, cl->viewangles);
    VectorCopy(pm.viewangles, cl->gc.ps.viewangles);
    VectorSet(cl->gc.ps.viewoffset, 0, 0, pm.s.viewheight ? (float)pm.s.viewheight : 22.0f);

    player->e.s.angles[0] = 0.0f;
    player->e.s.angles[1] = cl->viewangles[1];
    player->e.s.angles[2] = 0.0f;

    float horiz_spd = sqrtf(cl->velocity[0] * cl->velocity[0] + cl->velocity[1] * cl->velocity[1]);
    if (horiz_spd > 150.0f && cl->noise_level < 45)
        cl->noise_level = 45;

    g_sof.gi.linkentity(&player->e);

    /* Handle buttons: attack, alt-attack (BUTTON_USE / secondary), use */
    if (ucmd->buttons & BUTTON_ATTACK) {
        sof_fire_weapon(player, cl, false);
    }
    if ((ucmd->buttons & BUTTON_USE) && !(cl->old_buttons & BUTTON_USE)) {
        sof_try_use_world(player, cl);
    }
    cl->old_buttons = ucmd->buttons;

    sof_touch_pickups_and_triggers(player, cl);
    sof_sync_player_stats(player, cl);
}

static void SoF_ClientCommand(edict_t *ent)
{
    int idx = ent->s.number - 1;
    if (idx < 0 || idx >= g_sof.max_clients)
        return;
    sof_edict_t *player = &g_sof.edicts[idx + 1];
    sof_client_t *cl = &g_sof.clients[idx];
    const char *cmd = g_sof.gi.argv(0);
    if (!cmd || !cmd[0])
        return;

    if (!Q_stricmp(cmd, "weaponselect")) {
        int slot = (g_sof.gi.argc() >= 2) ? atoi(g_sof.gi.argv(1)) : 0;
        if (slot >= 1 && slot < SOF_WEAP_COUNT)
            sof_select_weapon(cl, (sof_weapon_id_t)slot);
    } else if (!Q_stricmp(cmd, "weapnext")) {
        for (int step = 1; step < SOF_WEAP_COUNT; step++) {
            int cand = ((int)cl->weapon + step) % SOF_WEAP_COUNT;
            if (cand > 0 && (cl->owned_weapons & (1u << (unsigned)cand))) {
                sof_select_weapon(cl, (sof_weapon_id_t)cand);
                break;
            }
        }
    } else if (!Q_stricmp(cmd, "weapprev")) {
        for (int step = 1; step < SOF_WEAP_COUNT; step++) {
            int cand = ((int)cl->weapon - step + SOF_WEAP_COUNT) % SOF_WEAP_COUNT;
            if (cand > 0 && (cl->owned_weapons & (1u << (unsigned)cand))) {
                sof_select_weapon(cl, (sof_weapon_id_t)cand);
                break;
            }
        }
    } else if (!Q_stricmp(cmd, "weaponbestsafe")) {
        sof_select_best_weapon(cl, false);
    } else if (!Q_stricmp(cmd, "weaponbestunsafe")) {
        sof_select_best_weapon(cl, true);
    } else if (!Q_stricmp(cmd, "reload")) {
        sof_start_reload(player, cl);
    } else if (!Q_stricmp(cmd, "+altattack") || !Q_stricmp(cmd, "altattack")) {
        sof_fire_weapon(player, cl, true);
    } else if (!Q_stricmp(cmd, "+use") || !Q_stricmp(cmd, "use_world")) {
        sof_try_use_world(player, cl);
    } else if (!Q_stricmp(cmd, "itemuse")) {
        sof_use_item(player, cl);
    } else if (!Q_stricmp(cmd, "itemnext")) {
        int next = ((int)cl->active_item % (SOF_ITEM_COUNT - 1)) + 1;
        cl->active_item = (sof_item_id_t)next;
    } else if (!Q_stricmp(cmd, "itemprev")) {
        int prev = (int)cl->active_item - 1;
        if (prev < 1) prev = SOF_ITEM_COUNT - 1;
        cl->active_item = (sof_item_id_t)prev;
    } else if (!Q_stricmp(cmd, "score")) {
        cl->show_scoreboard = !cl->show_scoreboard;
    } else if (!Q_stricmp(cmd, "menu") && g_sof.gi.argc() >= 2 &&
               !Q_stricmp(g_sof.gi.argv(1), "objectives")) {
        cl->show_objectives = !cl->show_objectives;
    } else if (!Q_stricmp(cmd, "god")) {
        cl->god_mode = !cl->god_mode;
        g_sof.gi.Client_Print(&player->e, PRINT_HIGH, va("godmode %s\n", cl->god_mode ? "ON" : "OFF"));
    } else if (!Q_stricmp(cmd, "noclip")) {
        cl->noclip_mode = !cl->noclip_mode;
        g_sof.gi.Client_Print(&player->e, PRINT_HIGH, va("noclip %s\n", cl->noclip_mode ? "ON" : "OFF"));
    } else if (!Q_stricmp(cmd, "notarget")) {
        cl->notarget_mode = !cl->notarget_mode;
        g_sof.gi.Client_Print(&player->e, PRINT_HIGH, va("notarget %s\n", cl->notarget_mode ? "ON" : "OFF"));
    } else if (!Q_stricmp(cmd, "give") && g_sof.gi.argc() >= 2 &&
               !Q_stricmp(g_sof.gi.argv(1), "all")) {
        cl->health = cl->max_health;
        cl->armor = 100;
        for (int w = 1; w < SOF_WEAP_COUNT; w++) {
            const sof_weapon_def_t *wd = SoF_GetWeaponDef((sof_weapon_id_t)w);
            cl->owned_weapons |= (1u << (unsigned)w);
            cl->clip[w] = wd->clip_size;
            cl->reserve[w] = wd->max_reserve;
        }
        for (int it = 1; it < SOF_ITEM_COUNT; it++)
            cl->item_counts[it] = 5;
        g_sof.gi.Client_Print(&player->e, PRINT_HIGH, "Full Soldier of Fortune arsenal granted.\n");
    } else if (!Q_stricmp(cmd, "say") || !Q_stricmp(cmd, "say_team")) {
        const char *args = g_sof.gi.args();
        g_sof.gi.Broadcast_Print(PRINT_CHAT, va("%s: %s\n", cl->netname, args ? args : ""));
    }

    sof_sync_player_stats(player, cl);
}

static void SoF_RunFrame(bool main_loop)
{
    (void)main_loop;
    float dt = g_sof.gi.frame_time_s > 0.0f ? g_sof.gi.frame_time_s : 0.1f;
    g_sof.time_ms += (int64_t)(dt * 1000.0f);
    g_sof.frame_num++;

    /* Step player viewmodel animation frames */
    for (int i = 0; i < g_sof.max_clients; i++) {
        if (g_sof.clients[i].in_game)
            sof_step_weapon_anim(&g_sof.clients[i]);
    }

    /* Find first active player for AI sight & door proximity */
    sof_edict_t *player = NULL;
    sof_client_t *pcl = NULL;
    for (int i = 0; i < g_sof.max_clients; i++) {
        if (g_sof.clients[i].in_game && g_sof.edicts[i + 1].e.inuse) {
            player = &g_sof.edicts[i + 1];
            pcl = &g_sof.clients[i];
            break;
        }
    }

    for (int i = g_sof.max_clients + 1; i < g_sof.ge.num_edicts; i++) {
        sof_edict_t *ent = &g_sof.edicts[i];
        if (!ent->e.inuse)
            continue;

        /* Respawn DM pickups */
        if (ent->kind == SOF_ENT_PICKUP && ent->respawn_ms > 0 && g_sof.time_ms >= ent->respawn_ms) {
            ent->respawn_ms = 0;
            ent->e.svflags &= ~SVF_NOCLIENT;
            g_sof.gi.linkentity(&ent->e);
        }

        /* Sliding doors */
        if (ent->kind == SOF_ENT_DOOR) {
            if (ent->mover_state == 0 && player && !ent->targetname[0]) {
                vec3_t center;
                VectorAvg(ent->e.absmin, ent->e.absmax, center);
                if (Distance(player->e.s.origin, center) < 96.0f) {
                    ent->mover_state = 1;
                    ent->state_time_ms = g_sof.time_ms;
                    sof_play_sound(ent, CHAN_VOICE, g_sof.snd_door, 0.85f);
                }
            }
            if (ent->mover_state == 1) {
                vec3_t delta;
                VectorSubtract(ent->pos2, ent->e.s.origin, delta);
                float dist = VectorNormalize(delta);
                float step = ent->speed * dt;
                if (dist <= step) {
                    VectorCopy(ent->pos2, ent->e.s.origin);
                    ent->mover_state = 2;
                    ent->state_time_ms = g_sof.time_ms + (int64_t)(ent->wait_sec * 1000.0f);
                } else {
                    VectorMA(ent->e.s.origin, step, delta, ent->e.s.origin);
                }
                g_sof.gi.linkentity(&ent->e);
            } else if (ent->mover_state == 2 && ent->wait_sec > 0.0f && g_sof.time_ms >= ent->state_time_ms) {
                ent->mover_state = 3;
                sof_play_sound(ent, CHAN_VOICE, g_sof.snd_door, 0.85f);
            } else if (ent->mover_state == 3) {
                vec3_t delta;
                VectorSubtract(ent->pos1, ent->e.s.origin, delta);
                float dist = VectorNormalize(delta);
                float step = ent->speed * dt;
                if (dist <= step) {
                    VectorCopy(ent->pos1, ent->e.s.origin);
                    ent->mover_state = 0;
                } else {
                    VectorMA(ent->e.s.origin, step, delta, ent->e.s.origin);
                }
                g_sof.gi.linkentity(&ent->e);
            }
        }

        /* Rotating doors */
        if (ent->kind == SOF_ENT_DOOR_ROT) {
            if (ent->mover_state == 1) {
                float diff = ent->ang2[1] - ent->e.s.angles[1];
                float step = 120.0f * dt;
                if (fabsf(diff) <= step) {
                    ent->e.s.angles[1] = ent->ang2[1];
                    ent->mover_state = 2;
                    ent->state_time_ms = g_sof.time_ms + (int64_t)(ent->wait_sec * 1000.0f);
                } else {
                    ent->e.s.angles[1] += (diff > 0 ? step : -step);
                }
                g_sof.gi.linkentity(&ent->e);
            } else if (ent->mover_state == 2 && ent->wait_sec > 0.0f && g_sof.time_ms >= ent->state_time_ms) {
                ent->mover_state = 3;
            } else if (ent->mover_state == 3) {
                float diff = ent->ang1[1] - ent->e.s.angles[1];
                float step = 120.0f * dt;
                if (fabsf(diff) <= step) {
                    ent->e.s.angles[1] = ent->ang1[1];
                    ent->mover_state = 0;
                } else {
                    ent->e.s.angles[1] += (diff > 0 ? step : -step);
                }
                g_sof.gi.linkentity(&ent->e);
            }
        }

        /* Hostile NPC AI */
        if (ent->kind == SOF_ENT_ENEMY && !ent->dead && player && pcl && !pcl->notarget_mode) {
            if (g_sof.time_ms >= ent->next_think_ms) {
                float dist = Distance(ent->e.s.origin, player->e.s.origin);
                if (dist < 640.0f) {
                    trace_t los = g_sof.gi.trace(ent->e.s.origin, vec3_origin, vec3_origin,
                                                 player->e.s.origin, &ent->e, MASK_OPAQUE);
                    if (los.fraction >= 0.99f) {
                        ent->alerted = true;
                        vec3_t to_p;
                        VectorSubtract(player->e.s.origin, ent->e.s.origin, to_p);
                        ent->e.s.angles[1] = atan2f(to_p[1], to_p[0]) * (180.0f / M_PIf);
                        g_sof.gi.linkentity(&ent->e);

                        if (dist < 520.0f) {
                            g_sof.music_last_combat_ms = g_sof.time_ms;
                            sof_play_sound(ent, CHAN_WEAPON, g_sof.snd_pistol, 0.7f);
                            g_sof.gi.WriteByte(svc_muzzleflash2);
                            g_sof.gi.WriteShort(ent->e.s.number);
                            g_sof.gi.WriteByte(MZ2_SOLDIER_MACHINEGUN_1);
                            g_sof.gi.multicast(ent->e.s.origin, MULTICAST_PVS, false);
                            if ((rand() % 100) < 35)
                                sof_damage_entity(player, ent, 6, player->e.s.origin, false);
                        }
                        ent->next_think_ms = g_sof.time_ms + 1100;
                    }
                }
            }
        }

        /* Ambient fire, burning barrels, steam, sparks, rain & snow */
        if ((ent->kind == SOF_ENT_FX_EMITTER ||
             (ent->kind == SOF_ENT_EXPLOSIVE_PROP && strstr(ent->classname, "burning"))) &&
            player && g_sof.time_ms >= ent->next_think_ms) {
            ent->next_think_ms = g_sof.time_ms + 320;
            if (Distance(ent->e.s.origin, player->e.s.origin) < 1200.0f) {
                int sub = (ent->kind == SOF_ENT_FX_EMITTER) ? ent->item_subtype : SOF_TE_SPLASH_FLAME;
                if (sub == SOF_TE_SPLASH_RAIN || sub == SOF_TE_SPLASH_SNOW) {
                    vec3_t wpos;
                    VectorCopy(player->e.s.origin, wpos);
                    wpos[2] += 180.0f;
                    vec3_t down = { 0.0f, 0.0f, -1.0f };
                    sof_send_te_magic(sub, wpos, down);
                } else if (sub > 0) {
                    vec3_t fpos;
                    VectorCopy(ent->e.s.origin, fpos);
                    if (ent->kind == SOF_ENT_EXPLOSIVE_PROP)
                        fpos[2] += 36.0f;
                    vec3_t up = { 0.0f, 0.0f, 1.0f };
                    sof_send_te_magic(sub, fpos, up);
                } else {
                    vec3_t up = { 0.0f, 0.0f, 1.0f };
                    sof_send_te_pos_dir(TE_SPARKS, ent->e.s.origin, up);
                }
            }
        }
    }

    /* Dynamic Soldier of Fortune Tension <-> Action soundtrack transitions */
    if (g_sof.musicset[0] && g_sof.music_has_action) {
        if (!g_sof.music_in_action && g_sof.music_last_combat_ms > 0 &&
            g_sof.time_ms - g_sof.music_last_combat_ms < 2000) {
            g_sof.music_in_action = true;
            g_sof.gi.configstring(CS_CDTRACK, va("%s|action", g_sof.musicset));
        } else if (g_sof.music_in_action &&
                   g_sof.time_ms - g_sof.music_last_combat_ms >= 10000) {
            g_sof.music_in_action = false;
            g_sof.gi.configstring(CS_CDTRACK, va("%s|tension", g_sof.musicset));
        }
    }
}

static void SoF_PrepFrame(void)
{
    if (!g_sof.edicts)
        return;
    for (uint32_t i = 0; i < g_sof.ge.num_edicts; i++) {
        g_sof.edicts[i].e.s.event = EV_NONE;
    }
}

static void SoF_ServerCommand(void)
{
}

/* -------------------------------------------------------------------------
 * Clean-room JSON cross-process save/load
 * ------------------------------------------------------------------------- */
static void SoF_WriteGame(const char *filename, bool autosave)
{
    (void)autosave;
    FILE *fp = fopen(filename, "wb");
    if (!fp)
        return;
    const sof_client_t *cl = &g_sof.clients[0];
    fprintf(fp,
            "{\n"
            "  \"format\": \"fntech2-sof-game-v1\",\n"
            "  \"health\": %d,\n"
            "  \"armor\": %d,\n"
            "  \"weapon\": %d,\n"
            "  \"owned_weapons\": %u,\n"
            "  \"active_item\": %d,\n"
            "  \"frags\": %d\n"
            "}\n",
            cl->health, cl->armor, (int)cl->weapon, cl->owned_weapons,
            (int)cl->active_item, cl->frags);
    fclose(fp);
}

static void SoF_ReadGame(const char *filename)
{
    FILE *fp = fopen(filename, "rb");
    if (!fp)
        return;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    sof_client_t *cl = &g_sof.clients[0];
    int v = 0;
    unsigned u = 0;
    const char *p;
    if ((p = strstr(buf, "\"health\":")) != NULL && sscanf(p + 9, "%d", &v) == 1)
        cl->health = Q_clip(v, 1, 200);
    if ((p = strstr(buf, "\"armor\":")) != NULL && sscanf(p + 8, "%d", &v) == 1)
        cl->armor = Q_clip(v, 0, 200);
    if ((p = strstr(buf, "\"owned_weapons\":")) != NULL && sscanf(p + 16, "%u", &u) == 1)
        cl->owned_weapons = u | (1u << SOF_WEAP_KNIFE);
    if ((p = strstr(buf, "\"weapon\":")) != NULL && sscanf(p + 9, "%d", &v) == 1 &&
        v > 0 && v < SOF_WEAP_COUNT)
        cl->weapon = (sof_weapon_id_t)v;
    if ((p = strstr(buf, "\"active_item\":")) != NULL && sscanf(p + 14, "%d", &v) == 1 &&
        v >= 0 && v < SOF_ITEM_COUNT)
        cl->active_item = (sof_item_id_t)v;
    if ((p = strstr(buf, "\"frags\":")) != NULL && sscanf(p + 8, "%d", &v) == 1)
        cl->frags = v;
}

static void SoF_WriteLevel(const char *filename)
{
    FILE *fp = fopen(filename, "wb");
    if (!fp)
        return;
    const sof_edict_t *player = &g_sof.edicts[1];
    const sof_client_t *cl = &g_sof.clients[0];
    fprintf(fp,
            "{\n"
            "  \"format\": \"fntech2-sof-level-v1\",\n"
            "  \"map\": \"%s\",\n"
            "  \"kills\": %d,\n"
            "  \"hostages_lost\": %d,\n"
            "  \"origin\": [%.3f, %.3f, %.3f],\n"
            "  \"angles\": [%.3f, %.3f, %.3f]\n"
            "}\n",
            g_sof.mapname, g_sof.kills, g_sof.hostages_lost,
            player->e.s.origin[0], player->e.s.origin[1], player->e.s.origin[2],
            cl->viewangles[0], cl->viewangles[1], cl->viewangles[2]);
    fclose(fp);
}

static void SoF_ReadLevel(const char *filename)
{
    FILE *fp = fopen(filename, "rb");
    if (!fp)
        return;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    sof_edict_t *player = &g_sof.edicts[1];
    sof_client_t *cl = &g_sof.clients[0];
    const char *p;
    int v = 0;
    float a, b, c;
    if ((p = strstr(buf, "\"kills\":")) != NULL && sscanf(p + 8, "%d", &v) == 1)
        g_sof.kills = max(0, v);
    if ((p = strstr(buf, "\"hostages_lost\":")) != NULL && sscanf(p + 16, "%d", &v) == 1)
        g_sof.hostages_lost = max(0, v);
    if ((p = strstr(buf, "\"origin\":")) != NULL &&
        sscanf(p + 9, " [%f , %f , %f]", &a, &b, &c) == 3) {
        VectorSet(player->e.s.origin, a, b, c);
        VectorCopy(player->e.s.origin, cl->gc.ps.pmove.origin);
        g_sof.gi.linkentity(&player->e);
    }
    if ((p = strstr(buf, "\"angles\":")) != NULL &&
        sscanf(p + 9, " [%f , %f , %f]", &a, &b, &c) == 3) {
        VectorSet(cl->viewangles, a, b, c);
        VectorCopy(cl->viewangles, cl->gc.ps.viewangles);
        for (int axis = 0; axis < 3; axis++)
            cl->gc.ps.pmove.delta_angles[axis] = anglemod(cl->viewangles[axis] - cl->last_cmd_angles[axis]);
    }
    sof_update_viewmodel(cl);
    sof_sync_player_stats(player, cl);
}

static bool SoF_CanSave(void)
{
    return !g_sof.is_deathmatch;
}

static void sof_parse_int_array(const char *json, const char *key, int *out, int count, int minv, int maxv)
{
    const char *p = strstr(json, key);
    if (!p)
        return;
    p = strchr(p + strlen(key), '[');
    if (!p)
        return;
    p++;
    for (int i = 0; i < count; i++) {
        while (*p == ' ' || *p == '\t' || *p == ',')
            p++;
        if (*p == ']' || !*p)
            break;
        char *endp = NULL;
        long val = strtol(p, &endp, 10);
        if (endp == p)
            break;
        out[i] = Q_clip((int)val, minv, maxv);
        p = endp;
    }
}

static char *SoF_WriteGameJson(bool autosave, size_t *out_size)
{
    (void)autosave;
    const sof_client_t *cl = &g_sof.clients[0];
    const size_t cap = 1536;
    char *buf = g_sof.gi.TagMalloc(cap, 765);
    if (!buf)
        return NULL;
    size_t len = Q_scnprintf(buf, cap,
                             "{\"format\":\"fntech2-sof-game-v2\",\"health\":%d,\"max_health\":%d,\"armor\":%d,"
                             "\"weapon\":%d,\"owned_weapons\":%u,\"active_item\":%d,\"frags\":%d,\"clip\":[",
                             cl->health, cl->max_health > 0 ? cl->max_health : 100, cl->armor,
                             (int)cl->weapon, cl->owned_weapons,
                             (int)cl->active_item, cl->frags);
    for (int i = 0; i < SOF_WEAP_COUNT; i++)
        len += Q_scnprintf(buf + len, cap - len, "%s%d", i ? "," : "", cl->clip[i]);
    len += Q_scnprintf(buf + len, cap - len, "],\"reserve\":[");
    for (int i = 0; i < SOF_WEAP_COUNT; i++)
        len += Q_scnprintf(buf + len, cap - len, "%s%d", i ? "," : "", cl->reserve[i]);
    len += Q_scnprintf(buf + len, cap - len, "],\"item_counts\":[");
    for (int i = 0; i < SOF_ITEM_COUNT; i++)
        len += Q_scnprintf(buf + len, cap - len, "%s%d", i ? "," : "", cl->item_counts[i]);
    len += Q_scnprintf(buf + len, cap - len, "]}");
    if (out_size)
        *out_size = len;
    return buf;
}

static void SoF_ReadGameJson(const char *json)
{
    if (!json)
        return;
    sof_client_t *cl = &g_sof.clients[0];
    /* Seed default loadout first so older saves missing clip/reserve/item_counts/max_health remain playable */
    sof_give_default_loadout(cl);

    int v = 0;
    unsigned u = 0;
    const char *p;
    if ((p = strstr(json, "\"max_health\":")) != NULL && sscanf(p + 13, "%d", &v) == 1 && v > 0)
        cl->max_health = Q_clip(v, 1, 200);
    if (cl->max_health <= 0)
        cl->max_health = 100;
    if ((p = strstr(json, "\"health\":")) != NULL && sscanf(p + 9, "%d", &v) == 1)
        cl->health = Q_clip(v, 1, max(200, cl->max_health));
    if ((p = strstr(json, "\"armor\":")) != NULL && sscanf(p + 8, "%d", &v) == 1)
        cl->armor = Q_clip(v, 0, 200);
    if ((p = strstr(json, "\"owned_weapons\":")) != NULL && sscanf(p + 16, "%u", &u) == 1)
        cl->owned_weapons = u | (1u << SOF_WEAP_KNIFE);
    if ((p = strstr(json, "\"weapon\":")) != NULL && sscanf(p + 9, "%d", &v) == 1 &&
        v > 0 && v < SOF_WEAP_COUNT)
        cl->weapon = (sof_weapon_id_t)v;
    if ((p = strstr(json, "\"active_item\":")) != NULL && sscanf(p + 14, "%d", &v) == 1 &&
        v >= 0 && v < SOF_ITEM_COUNT)
        cl->active_item = (sof_item_id_t)v;
    if ((p = strstr(json, "\"frags\":")) != NULL && sscanf(p + 8, "%d", &v) == 1)
        cl->frags = v;
    sof_parse_int_array(json, "\"clip\":", cl->clip, SOF_WEAP_COUNT, 0, 999);
    sof_parse_int_array(json, "\"reserve\":", cl->reserve, SOF_WEAP_COUNT, 0, 9999);
    sof_parse_int_array(json, "\"item_counts\":", cl->item_counts, SOF_ITEM_COUNT, 0, 99);
    cl->pers_loaded = true;
}

static char *SoF_WriteLevelJson(bool transition, size_t *out_size)
{
    (void)transition;
    const sof_edict_t *player = &g_sof.edicts[1];
    const sof_client_t *cl = &g_sof.clients[0];
    char *buf = g_sof.gi.TagMalloc(512, 765);
    if (!buf)
        return NULL;
    size_t len = Q_scnprintf(buf, 512,
                             "{\"format\":\"fntech2-sof-level-v1\",\"map\":\"%s\","
                             "\"kills\":%d,\"hostages_lost\":%d,"
                             "\"origin\":[%.3f,%.3f,%.3f],\"angles\":[%.3f,%.3f,%.3f]}",
                             g_sof.mapname, g_sof.kills, g_sof.hostages_lost,
                             player->e.s.origin[0], player->e.s.origin[1], player->e.s.origin[2],
                             cl->viewangles[0], cl->viewangles[1], cl->viewangles[2]);
    if (out_size)
        *out_size = len;
    return buf;
}

static void SoF_ReadLevelJson(const char *json)
{
    if (!json)
        return;
    sof_edict_t *player = &g_sof.edicts[1];
    sof_client_t *cl = &g_sof.clients[0];
    const char *p;
    int v = 0;
    float a, b, c;
    if ((p = strstr(json, "\"kills\":")) != NULL && sscanf(p + 8, "%d", &v) == 1)
        g_sof.kills = max(0, v);
    if ((p = strstr(json, "\"hostages_lost\":")) != NULL && sscanf(p + 16, "%d", &v) == 1)
        g_sof.hostages_lost = max(0, v);
    if ((p = strstr(json, "\"origin\":")) != NULL &&
        sscanf(p + 9, " [%f , %f , %f]", &a, &b, &c) == 3 &&
        isfinite(a) && isfinite(b) && isfinite(c)) {
        VectorSet(player->e.s.origin, a, b, c);
        VectorCopy(player->e.s.origin, cl->gc.ps.pmove.origin);
        cl->level_loaded = true;
        g_sof.gi.linkentity(&player->e);
    }
    if ((p = strstr(json, "\"angles\":")) != NULL &&
        sscanf(p + 9, " [%f , %f , %f]", &a, &b, &c) == 3 &&
        isfinite(a) && isfinite(b) && isfinite(c)) {
        VectorSet(cl->viewangles, a, b, c);
        VectorCopy(cl->viewangles, cl->gc.ps.viewangles);
        for (int axis = 0; axis < 3; axis++)
            cl->gc.ps.pmove.delta_angles[axis] = anglemod(cl->viewangles[axis] - cl->last_cmd_angles[axis]);
    }
    sof_update_viewmodel(cl);
    sof_sync_player_stats(player, cl);
}

static void SoF_Pmove(pmove_t *pmove)
{
    pmoveParams_t pmp;
    PmoveInit(&pmp);
    Pmove(pmove, &pmp);
}

static void SoF_BotSetWeapon(edict_t *bot, int weapon_index, bool instant)
{
    (void)bot; (void)weapon_index; (void)instant;
}

static void SoF_BotTriggerEdict(edict_t *bot, edict_t *edict)
{
    (void)bot; (void)edict;
}

static void SoF_BotUseItem(edict_t *bot, int32_t item_id)
{
    (void)bot; (void)item_id;
}

static int32_t SoF_BotGetItemID(const char *classname)
{
    (void)classname;
    return 0;
}

static void SoF_EdictForceLookAtPoint(edict_t *edict, const vec3_t point)
{
    (void)edict; (void)point;
}

static bool SoF_BotPickedUpItem(edict_t *bot, edict_t *edict)
{
    (void)bot; (void)edict;
    return false;
}

static bool SoF_EntityIsVisibleToPlayer(edict_t *ent, edict_t *player)
{
    (void)ent; (void)player;
    return true;
}

static const shadow_light_data_t *SoF_GetShadowLightData(int32_t entity_number)
{
    (void)entity_number;
    return NULL;
}

static void *SoF_GetExtension(const char *name)
{
    (void)name;
    return NULL;
}

const game_export_t *GetSoFGameAPI(const game_import_t *import)
{
    memset(&g_sof, 0, sizeof(g_sof));
    g_sof.gi = *import;

    g_sof.ge.apiversion            = GAME_API_VERSION;
    g_sof.ge.PreInit               = SoF_PreInit;
    g_sof.ge.Init                  = SoF_Init;
    g_sof.ge.Shutdown              = SoF_Shutdown;
    g_sof.ge.SpawnEntities         = SoF_SpawnEntities;
    g_sof.ge.WriteGameJson         = SoF_WriteGameJson;
    g_sof.ge.ReadGameJson          = SoF_ReadGameJson;
    g_sof.ge.WriteLevelJson        = SoF_WriteLevelJson;
    g_sof.ge.ReadLevelJson         = SoF_ReadLevelJson;
    g_sof.ge.CanSave               = SoF_CanSave;
    g_sof.ge.ClientChooseSlot      = NULL;
    g_sof.ge.ClientConnect         = SoF_ClientConnect;
    g_sof.ge.ClientBegin           = SoF_ClientBegin;
    g_sof.ge.ClientUserinfoChanged = SoF_ClientUserinfoChanged;
    g_sof.ge.ClientDisconnect      = SoF_ClientDisconnect;
    g_sof.ge.ClientCommand         = SoF_ClientCommand;
    g_sof.ge.ClientThink           = SoF_ClientThink;
    g_sof.ge.RunFrame              = SoF_RunFrame;
    g_sof.ge.PrepFrame             = SoF_PrepFrame;
    g_sof.ge.ServerCommand         = SoF_ServerCommand;
    g_sof.ge.Pmove                 = SoF_Pmove;
    g_sof.ge.GetExtension          = SoF_GetExtension;
    g_sof.ge.Bot_SetWeapon         = SoF_BotSetWeapon;
    g_sof.ge.Bot_TriggerEdict      = SoF_BotTriggerEdict;
    g_sof.ge.Bot_UseItem           = SoF_BotUseItem;
    g_sof.ge.Bot_GetItemID         = SoF_BotGetItemID;
    g_sof.ge.Edict_ForceLookAtPoint = SoF_EdictForceLookAtPoint;
    g_sof.ge.Bot_PickedUpItem      = SoF_BotPickedUpItem;
    g_sof.ge.Entity_IsVisibleToPlayer = SoF_EntityIsVisibleToPlayer;
    g_sof.ge.GetShadowLightData    = SoF_GetShadowLightData;

    /* Also keep WriteGame/ReadGame helpers referenced so -Werror stays clean */
    (void)SoF_WriteGame;
    (void)SoF_ReadGame;
    (void)SoF_WriteLevel;
    (void)SoF_ReadLevel;

    return &g_sof.ge;
}
