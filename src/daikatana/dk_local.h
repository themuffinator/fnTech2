/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include "daikatana/dk_game.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/pmove.h"
#include "common/protocol.h"
#include "common/zone.h"
#include "format/daikatana.h"
#include "format/dkm.h"

#define DK_TAG_GAME             765
#define DK_MAX_EDICTS           2048
#define DK_MAX_CLIENTS          64
#define DK_MAX_AI_DEFS          128
#define DK_MAX_DECO_DEFS        512
#define DK_MAX_MAPNAMES         128
#define DK_MAX_SEQ_CACHE        256
#define DK_MAX_KV_PAIRS         64

#define DK_FRAMETIME            0.1f

typedef enum {
    DK_ENT_NONE = 0,
    DK_ENT_WORLD,
    DK_ENT_PLAYER,
    DK_ENT_DECO,
    DK_ENT_DOOR,
    DK_ENT_DOOR_ROTATE,
    DK_ENT_PLAT,
    DK_ENT_BUTTON,
    DK_ENT_ROTATE,
    DK_ENT_WALL,
    DK_ENT_EXPLOSIVE,
    DK_ENT_AREAPORTAL,
    DK_ENT_TRIGGER_ONCE,
    DK_ENT_TRIGGER_MULTIPLE,
    DK_ENT_TRIGGER_RELAY,
    DK_ENT_TRIGGER_SECRET,
    DK_ENT_TRIGGER_TELEPORT,
    DK_ENT_TRIGGER_PUSH,
    DK_ENT_TRIGGER_HURT,
    DK_ENT_TRIGGER_CHANGELEVEL,
    DK_ENT_TELEPORT_DEST,
    DK_ENT_TIMER,
    DK_ENT_AMBIENT,
    DK_ENT_ITEM,
    DK_ENT_HEALTHTREE,
    DK_ENT_MONSTER,
    DK_ENT_SIDEKICK,
    DK_ENT_PROJECTILE,
    DK_ENT_SPAWN_POINT,
    DK_ENT_WEATHER
} dk_ent_kind_t;

typedef enum {
    DK_MOVE_BOTTOM = 0,
    DK_MOVE_TOP,
    DK_MOVE_UP,
    DK_MOVE_DOWN
} dk_mover_state_t;

typedef enum {
    DK_WEAP_STATE_READY = 0,
    DK_WEAP_STATE_RAISE,
    DK_WEAP_STATE_FIRE,
    DK_WEAP_STATE_LOWER
} dk_weap_state_t;

typedef enum {
    DK_AI_IDLE = 0,
    DK_AI_CHASE,
    DK_AI_ATTACK,
    DK_AI_PAIN,
    DK_AI_DEAD
} dk_ai_state_t;

typedef enum {
    DK_ITEM_HEALTH_25 = 1,
    DK_ITEM_HEALTH_50,
    DK_ITEM_MEGAHEALTH,
    DK_ITEM_GOLDENSOUL,
    DK_ITEM_SAVEGEM,
    DK_ITEM_ARMOR,
    DK_ITEM_WEAPON,
    DK_ITEM_AMMO,
    DK_ITEM_BOOST_POWER,
    DK_ITEM_BOOST_ATTACK,
    DK_ITEM_BOOST_SPEED,
    DK_ITEM_BOOST_ACRO,
    DK_ITEM_BOOST_VITALITY
} dk_item_kind_t;

typedef struct {
    int     start;
    int     end;
} dk_seq_range_t;

typedef struct {
    char            model_path[MAX_QPATH];
    int             num_frames;
    dk_seq_range_t  amba;
    dk_seq_range_t  walka;
    dk_seq_range_t  runa;
    dk_seq_range_t  ataka;
    dk_seq_range_t  hita;
    dk_seq_range_t  diea;
    dk_seq_range_t  ready;
    dk_seq_range_t  away;
    dk_seq_range_t  shoota;
    dk_seq_range_t  stand;
} dk_model_seqs_t;

typedef struct {
    char    classname[64];
    char    model_path[MAX_QPATH];
    char    sight_sound[MAX_QPATH];
    int     health;
    vec3_t  mins;
    vec3_t  maxs;
    float   scale;
    float   walk_speed;
    float   run_speed;
    float   attack_dist;
    bool    flying;
    bool    sidekick;
} dk_ai_def_t;

typedef struct {
    int     episode;
    char    name[64];
    char    model_path[MAX_QPATH];
    bool    solid_bbox;
    bool    exploding;
    int     hitpoints;
    vec3_t  mins;
    vec3_t  maxs;
    int     anim_start;
    int     anim_end;
} dk_deco_def_t;

typedef struct {
    char    map[32];
    char    title[96];
} dk_mapname_def_t;

typedef struct {
    dk_weapon_static_t  info;
    int                 ammo_max;
    int                 ammo_per_use;
    int                 initial_ammo;
    int                 damage;
    float               speed;
    float               range;
    float               lifetime;
} dk_weapon_runtime_t;

typedef struct {
    char    key[64];
    char    val[256];
} dk_kv_t;

typedef struct dk_edict_s dk_edict_t;
typedef struct dk_client_s dk_client_t;

struct dk_client_s {
    gclient_t       base;   /* MUST BE FIRST: engine ABI header */

    bool            connected;
    bool            pers_loaded;
    bool            level_loaded;
    char            netname[32];
    char            userinfo[MAX_INFO_STRING];

    int             health;
    int             max_health;
    int             armor;
    int             max_armor;
    int             frags;
    int             savegems;

    int             xp;
    int             xp_level;
    int             boost_points;
    int             boost_power;
    int             boost_attack;
    int             boost_speed;
    int             boost_acro;
    int             boost_vitality;

    uint32_t        owned_weapons;
    int             ammo[DK_WEAP_COUNT];
    int             weapon;
    int             pending_weapon;
    dk_weap_state_t weapon_state;
    float           weapon_time;
    int             weapon_frame;
    int             weapon_seq_start;
    int             weapon_seq_end;

    int             sidekick_cmd;       /* 0=come, 1=stay, 2=attack */
    bool            godmode;
    bool            noclip;
    bool            notarget;

    button_t        old_buttons;
    vec3_t          v_angle;
    vec3_t          last_cmd_angles;
    float           damage_alpha;
    float           bonus_alpha;
    float           respawn_time;
    float           footstep_time;
    float           pain_sound_time;
    bool            dead;
    bool            show_scores;
};

struct dk_edict_s {
    edict_t         e;      /* MUST BE FIRST: engine ABI header */

    dk_ent_kind_t   kind;
    char            classname[64];
    char            target[64];
    char            targetname[64];
    char            map_target[64];
    char            message[128];
    char            model_name[MAX_QPATH];

    int             spawnflags;
    int             health;
    int             max_health;
    int             damage;
    int             count;
    float           speed;
    float           wait;
    float           lip;
    float           distance;
    float           delay;
    float           volume;
    float           scale;
    float           yaw_speed;
    int             areaportal;
    bool            portal_open;
    bool            takedamage;
    bool            triggered;

    vec3_t          velocity;
    vec3_t          avelocity;
    vec3_t          movedir;
    vec3_t          pos1;
    vec3_t          pos2;
    vec3_t          angles1;
    vec3_t          angles2;
    dk_mover_state_t mover_state;
    float           mover_wait_until;

    /* Sound handles */
    int             snd_open;
    int             snd_open_end;
    int             snd_close;
    int             snd_close_end;
    int             snd_sight;

    /* Item / pickup fields */
    dk_item_kind_t  item_kind;
    int             item_weapon_id;
    int             item_amount;
    float           respawn_at;

    /* Healthtree */
    int             fruit_count;
    int             max_fruit;
    float           recharge_rate;
    float           next_recharge;

    /* Animation / AI */
    const dk_model_seqs_t *seqs;
    dk_ai_state_t   ai_state;
    int             anim_start;
    int             anim_end;
    float           anim_next;
    float           ai_attack_next;
    float           ai_pain_until;
    float           ai_walk_speed;
    float           ai_run_speed;
    float           ai_attack_dist;
    bool            ai_flying;
    bool            ai_is_superfly;
    bool            ai_is_mikiko;
    bool            ai_alerted;
    dk_edict_t      *enemy;
    dk_edict_t      *attacker;

    /* Projectile / lifetime */
    float           remove_time;
    float           splash_radius;
    int             proj_weapon_id;
    int             bounces_left;

    /* Generic think */
    float           nextthink;
    void            (*think)(dk_edict_t *self);
    void            (*use)(dk_edict_t *self, dk_edict_t *other, dk_edict_t *activator);
    void            (*touch)(dk_edict_t *self, dk_edict_t *other);
    void            (*die)(dk_edict_t *self, dk_edict_t *attacker, int dmg);
};

typedef struct {
    char            mapname[64];
    char            title[128];
    char            sky[64];
    int             episode;
    float           time;
    int             framenum;
    int             secrets_total;
    int             secrets_found;
    int             monsters_total;
    int             monsters_killed;
    bool            intermission;
    char            nextmap[64];
    float           changelevel_time;
} dk_level_t;

typedef struct {
    bool                initialized;
    int                 maxclients;
    dk_edict_t          *edicts;
    dk_client_t         *clients;
    pmoveParams_t       pmp;

    dk_weapon_runtime_t weapons[DK_WEAP_COUNT];
    dk_ai_def_t         ai_defs[DK_MAX_AI_DEFS];
    int                 num_ai_defs;
    dk_deco_def_t       deco_defs[DK_MAX_DECO_DEFS];
    int                 num_deco_defs;
    dk_mapname_def_t    mapnames[DK_MAX_MAPNAMES];
    int                 num_mapnames;
    dk_model_seqs_t     seq_cache[DK_MAX_SEQ_CACHE];
    int                 num_seq_cache;
} dk_game_t;

extern game_import_t    dk_gi;
extern game_export_t    dk_ge;
extern dk_game_t        dk_game;
extern dk_level_t       dk_level;
extern cvar_t           *dk_deathmatch;
extern cvar_t           *dk_coop;
extern cvar_t           *dk_skill;
extern cvar_t           *dk_gravity;
extern cvar_t           *dk_maxclients;

/* dk_tables.c */
void DK_LoadTables(void);
void DK_FreeTables(void);
const dk_ai_def_t *DK_FindAIDef(const char *classname);
const dk_deco_def_t *DK_FindDecoDef(int episode, const char *modelname);
const char *DK_FindMapTitle(const char *mapname);
const dk_model_seqs_t *DK_GetModelSeqs(const char *model_path);
void DK_NormalizeAssetPath(char *dst, size_t dst_size, const char *src);
int DK_SafeSoundIndex(const char *path);
int DK_SafeModelIndex(const char *path);

/* dk_entities.c */
dk_edict_t *DK_SpawnEdict(void);
void DK_FreeEdict(dk_edict_t *ent);
dk_edict_t *DK_EdictAt(int index);
void DK_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint);
void DK_RunEntities(void);
void DK_UseTargets(dk_edict_t *ent, dk_edict_t *activator);
void DK_TouchTriggers(dk_edict_t *ent);
void DK_Damage(dk_edict_t *targ, dk_edict_t *inflictor, dk_edict_t *attacker,
               const vec3_t dir, const vec3_t point, int dmg, float knockback);
void DK_RadiusDamage(dk_edict_t *inflictor, dk_edict_t *attacker, float dmg,
                     dk_edict_t *ignore, float radius);
void DK_RadiusDamageAt(const vec3_t origin, dk_edict_t *inflictor, dk_edict_t *attacker,
                       float dmg, dk_edict_t *ignore, float radius);
dk_edict_t *DK_FindSpawnPoint(bool deathmatch, const char *targetname);
void DK_SpawnSidekicksNear(dk_edict_t *player);
void DK_UpdateSidekickStats(dk_client_t *cl);

/* dk_weapons.c */
void DK_SetWeaponViewModel(dk_edict_t *player, int weapon_id);
void DK_GiveDefaultWeapons(dk_edict_t *player, int episode);
void DK_SelectWeapon(dk_edict_t *player, int weapon_id);
void DK_CycleWeapon(dk_edict_t *player, int dir);
void DK_SelectSlot(dk_edict_t *player, int slot);
void DK_ThinkWeapon(dk_edict_t *player, bool attack_held);
void DK_GiveAllWeapons(dk_edict_t *player);
void DK_AwardXP(dk_edict_t *player, int amount);
void DK_ApplyBoost(dk_edict_t *player, const char *stat_name);

/* dk_game.c */
void DK_SetClientStats(dk_edict_t *player);
void DK_PlayerRespawn(dk_edict_t *player);
void DK_PlayerDie(dk_edict_t *self, dk_edict_t *attacker, int dmg);
void DK_SetWorldMusic(int episode, bool dm);
