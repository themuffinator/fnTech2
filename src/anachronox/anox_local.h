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

#pragma once

#include "anachronox/anox_game.h"
#include "format/anachronox.h"
#include "format/anox_model.h"
#include "common/common.h"
#include "common/files.h"
#include "common/pmove.h"
#include "common/protocol.h"

#define ANOX_MAX_EDICTS       4096
#define ANOX_MAX_CLIENTS      16
#define ANOX_PARTY_SLOTS      3
#define ANOX_TAG_GAME         765
#define ANOX_TAG_LEVEL        766

typedef enum {
    ANOX_ENT_NONE = 0,
    ANOX_ENT_WORLD,
    ANOX_ENT_PLAYER,
    ANOX_ENT_COMPANION,
    ANOX_ENT_PROP,
    ANOX_ENT_NPC,
    ANOX_ENT_MONSTER,
    ANOX_ENT_CHEST,
    ANOX_ENT_PICKUP,
    ANOX_ENT_DOOR,
    ANOX_ENT_ROTATING,
    ANOX_ENT_TRIGGER,
    ANOX_ENT_SPEAKER,
    ANOX_ENT_PATH,
    ANOX_ENT_SPAWN,
    ANOX_ENT_FOGZONE
} anox_ent_kind_t;

typedef struct {
    edict_t            base; /* MUST remain first member for server ABI */
    anox_ent_kind_t    kind;
    char               classname[64];
    char               targetname[64];
    char               target[64];
    char               display_name[64];
    char               model_path[MAX_QPATH];
    char               noise_open[MAX_QPATH];
    char               noise_close[MAX_QPATH];
    uint32_t           seq_id;
    bool               has_seq_id;
    anox_anim_ranges_t anim;
    float              anim_accum;
    float              scale;
    float              speed;
    float              lip;
    int                hp;
    int                max_hp;
    int                atk;
    int                xp_reward;
    int                money_reward;
    bool               interacted;
    bool               door_open;
    float              door_frac;
    vec3_t             pos1;
    vec3_t             pos2;
    vec3_t             movedir;
    vec3_t             home_origin;
    vec3_t             avelocity;
    float              next_think;
    float              attack_cd;
    float              hurt_flash;
    int                patrol_idx;
    int                sound_open;
    int                sound_close;
    float              fog_density;
    vec3_t             fog_color;
} anox_edict_t;

typedef struct {
    anox_char_id_t id;
    char           name[32];
    char           short_name[16];
    char           model_path[MAX_QPATH];
    int            hp;
    int            max_hp;
    int            nrg;
    int            max_nrg;
    int            level;
    int            xp;
    int            atk;
    int            def;
} anox_party_member_t;

typedef struct {
    gclient_t           base; /* MUST remain first member for server ABI */
    bool                connected;
    bool                in_game;
    char                netname[32];
    anox_party_member_t party[ANOX_PARTY_SLOTS];
    int                 leader_idx;
    int                 money;
    int                 potions;
    int                 mystech_idx;
    int                 shield_ticks;
    int                 camera_mode;
    bool                fatstat_open;
    bool                dialogue_open;
    float               dialogue_until;
    char                dlg_speaker[64];
    char                dlg_line1[128];
    char                dlg_line2[128];
    int                 interact_ent;
    int                 combat_ent;
    float               attack_cd;
    int                 old_buttons;
    vec3_t              view_angles;
    vec3_t              last_cmd_angles;
    vec3_t              velocity;
    bool                noclip;
    bool                godmode;
    bool                has_saved_pos;
    vec3_t              saved_origin;
    vec3_t              saved_angles;
    int                 companion_ents[2];
    bool                companion_model_missing[2];
    int                 defeated_count;
    int                 opened_count;
} anox_client_t;

typedef struct {
    char                 mapname[64];
    char                 location_title[64];
    char                 objective[128];
    char                 music_track[MAX_QPATH];
    char                 battle_music[MAX_QPATH];
    bool                 battle_music_active;
    char                 sky_name[64];
    bool                 has_fog;
    float                fog_density;
    vec3_t               fog_color;
    uint32_t             framenum;
    float                time;
    anox_entity_table_t  entity_table;
    anox_texinfo_table_t texinfo_table;
    anox_gdb_table_t     gdb_table;
    anox_ape_data_t      ape_data;
    anox_bed_arena_t     bed_arena;
    bool                 assets_loaded;
    int                  spawn_ents[16];
    int                  num_spawns;
    int                  num_npcs;
    int                  num_monsters;
    int                  num_props;
    int                  sound_interact;
    int                  sound_hit;
    int                  sound_mystech;
    int                  sound_pickup;
    int                  sound_victory;
} anox_level_t;

extern game_import_t  anox_gi;
extern game_export_t  anox_ge;
extern anox_edict_t  *anox_edicts;
extern anox_client_t *anox_clients;
extern int            anox_maxclients;
extern anox_level_t   anox_level;

/* anox_entities.c */
void          Anox_LoadStaticTables(void);
void          Anox_FreeStaticTables(void);
void          Anox_LoadMapTables(const char *mapname);
void          Anox_FreeMapTables(void);
anox_edict_t *Anox_SpawnEdict(void);
void          Anox_FreeEdict(anox_edict_t *ent);
void          Anox_SpawnMapEntities(const char *mapname, const char *entstring, const char *spawnpoint);
void          Anox_RunWorldEntities(float dt);
void          Anox_NormalizeSoundPath(const char *raw, char *out, size_t out_sz);
void          Anox_FormatDisplayName(const char *classname, const char *desc, char *out, size_t out_sz);
bool          Anox_FindSpawnPoint(const char *spawnpoint, vec3_t out_org, vec3_t out_ang);

/* anox_rpg.c */
void  Anox_InitDefaultParty(anox_client_t *cl);
void  Anox_SyncPartyCompanions(anox_edict_t *player, float dt);
void  Anox_UpdateClientHudState(anox_edict_t *player);
void  Anox_ClientInteract(anox_edict_t *player);
void  Anox_ClientAttack(anox_edict_t *player);
void  Anox_ClientCastMysTech(anox_edict_t *player);
void  Anox_ClientUsePotion(anox_edict_t *player);
void  Anox_ClientSwitchParty(anox_edict_t *player);
void  Anox_ClientCycleMysTech(anox_edict_t *player);
void  Anox_ClientToggleFatStat(anox_edict_t *player);
void  Anox_ClientToggleCamera(anox_edict_t *player);
void  Anox_OpenDialogue(anox_client_t *cl, const char *speaker, const char *text, float duration);
char *Anox_SerializeGameJson(bool autosave, size_t *out_size);
void  Anox_DeserializeGameJson(const char *json);
char *Anox_SerializeLevelJson(bool transition, size_t *out_size);
void  Anox_DeserializeLevelJson(const char *json);
