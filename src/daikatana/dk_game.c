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

#include "dk_local.h"

#define JSMN_STATIC
#include "common/jsmn.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

game_import_t   dk_gi;
game_export_t   dk_ge;
dk_game_t       dk_game;
dk_level_t      dk_level;

cvar_t          *dk_deathmatch;
cvar_t          *dk_coop;
cvar_t          *dk_skill;
cvar_t          *dk_gravity;
cvar_t          *dk_maxclients;

static bool dk_music_file_exists(const char *stem)
{
    if (!stem || !stem[0])
        return false;
    static const char *const exts[] = { ".mp3", ".ogg", ".opus", ".flac", ".wav" };
    char p[MAX_QPATH];
    for (size_t i = 0; i < q_countof(exts); i++) {
        if (Q_snprintf(p, sizeof(p), "music/%s%s", stem, exts[i]) < sizeof(p) &&
            FS_FileExists(p))
            return true;
    }
    return false;
}

static char    *dk_vsc_cached_text;
static uint64_t dk_vsc_cached_fs_gen;
static bool     dk_vsc_cached_valid;

static void dk_free_vsc_cache(void)
{
    free(dk_vsc_cached_text);
    dk_vsc_cached_text = NULL;
    dk_vsc_cached_valid = false;
    dk_vsc_cached_fs_gen = 0;
}

static const char *dk_get_vsc_text(void)
{
    uint64_t fs_gen = FS_GetGeneration();
    if (dk_vsc_cached_valid && dk_vsc_cached_fs_gen == fs_gen)
        return dk_vsc_cached_text;

    dk_free_vsc_cache();
    dk_vsc_cached_fs_gen = fs_gen;
    dk_vsc_cached_valid = true;

    void *raw = NULL;
    int raw_len = FS_LoadFile("music/music.vsc", &raw);
    if (raw_len <= 0 || !raw) {
        if (raw) FS_FreeFile(raw);
        raw = NULL;
        raw_len = FS_LoadFile("music.vsc", &raw);
    }
    if (raw_len > 0 && raw) {
        char *text = NULL;
        size_t text_len = 0;
        if (DK_DecodeVSC((const byte *)raw, (size_t)raw_len, &text, &text_len) && text) {
            dk_vsc_cached_text = text;
        } else {
            free(text);
        }
        FS_FreeFile(raw);
    }
    return dk_vsc_cached_text;
}

void DK_SetWorldMusic(int episode, bool dm)
{
    static const char *const ep_tracks[4][3] = {
        { "E1A", "DM1_modern_muck", "menu_01" },
        { "E2B", "E2A",             "DM2_titans" },
        { "E3B", "E3A",             "DM3_death" },
        { "E4B", "E4A",             "DM2_titans" },
    };
    static const char *const dm_tracks[3] = {
        "DM1_modern_muck", "DM2_titans", "DM3_death"
    };

    /* 1. Authoritative retail/demo music/music.vsc lookup by mapname (cached across maps) */
    char vsc_track[MAX_QPATH] = { 0 };
    const char *vsc_text = dk_get_vsc_text();
    if (vsc_text &&
        DK_LookupMapMusicFromVsc(vsc_text, dk_level.mapname, vsc_track, sizeof(vsc_track)) &&
        dk_music_file_exists(vsc_track)) {
        dk_gi.configstring(CS_CDTRACK, vsc_track);
        return;
    }

    /* 2. Fallback to installed episode / DM tracks (e.g. demo subset) */
    const char *chosen = NULL;
    if (dm) {
        int idx = Q_clip(episode - 1, 0, 2);
        for (int n = 0; n < 3; n++) {
            const char *cand = dm_tracks[(idx + n) % 3];
            if (dk_music_file_exists(cand)) {
                chosen = cand;
                break;
            }
        }
    } else {
        int idx = Q_clip(episode, 1, 4) - 1;
        for (int n = 0; n < 3; n++) {
            const char *cand = ep_tracks[idx][n];
            if (dk_music_file_exists(cand)) {
                chosen = cand;
                break;
            }
        }
    }

    dk_gi.configstring(CS_CDTRACK, chosen ? chosen : "");
}

/* ---------- Pmove Bridge ---------- */

static trace_t q_gameabi DK_PmoveTrace(const vec3_t start, const vec3_t mins, const vec3_t maxs,
                                       const vec3_t end, const edict_t *passent, contents_t mask)
{
    return dk_gi.trace(start, mins, maxs, end, (edict_t *)passent, mask ? mask : MASK_PLAYERSOLID);
}

static contents_t DK_PmovePointContents(const vec3_t point)
{
    return dk_gi.pointcontents(point);
}

static void DK_PmoveExport(pmove_t *pmove)
{
    Pmove(pmove, &dk_game.pmp);
}

/* ---------- Player Stats & Lifecycle ---------- */

void DK_SetClientStats(dk_edict_t *player)
{
    if (!player || !player->e.client)
        return;
    dk_client_t *cl = (dk_client_t *)player->e.client;
    player_state_t *ps = &cl->base.ps;

    const dk_weapon_runtime_t *w = (cl->weapon > DK_WEAP_NONE && cl->weapon < DK_WEAP_COUNT)
        ? &dk_game.weapons[cl->weapon]
        : &dk_game.weapons[DK_WEAP_NONE];

    ps->stats[STAT_HEALTH]          = (short)max(0, cl->health);
    ps->stats[STAT_AMMO]            = (short)(w->info.ammo_classname ? cl->ammo[cl->weapon] : 0);
    ps->stats[STAT_ARMOR]           = (short)max(0, cl->armor);
    ps->stats[STAT_FRAGS]           = (short)cl->frags;
    ps->stats[STAT_LAYOUTS]         = cl->show_scores ? 1 : 0;

    ps->stats[DK_STAT_EPISODE]      = (short)Q_clip(dk_level.episode, 1, 4);
    ps->stats[DK_STAT_WEAPON_ID]    = (short)cl->weapon;
    ps->stats[DK_STAT_WEAPON_SLOT]  = (short)w->info.slot;
    ps->stats[DK_STAT_WEAPONS_LO]   = (short)(cl->owned_weapons & 0xFFFFu);
    ps->stats[DK_STAT_WEAPONS_HI]   = (short)((cl->owned_weapons >> 16) & 0xFFFFu);
    ps->stats[DK_STAT_MAX_HEALTH]   = (short)cl->max_health;
    ps->stats[DK_STAT_MAX_ARMOR]    = (short)cl->max_armor;
    ps->stats[DK_STAT_XP]           = (short)Q_clip(cl->xp, 0, 32767);
    ps->stats[DK_STAT_XP_LEVEL]     = (short)cl->xp_level;
    ps->stats[DK_STAT_BOOST_POINTS] = (short)cl->boost_points;
    ps->stats[DK_STAT_BOOST_POWER]  = (short)cl->boost_power;
    ps->stats[DK_STAT_BOOST_ATTACK] = (short)cl->boost_attack;
    ps->stats[DK_STAT_BOOST_SPEED]  = (short)cl->boost_speed;
    ps->stats[DK_STAT_BOOST_ACRO]   = (short)cl->boost_acro;
    ps->stats[DK_STAT_BOOST_VITALITY] = (short)cl->boost_vitality;
    ps->stats[DK_STAT_SAVEGEMS]     = (short)cl->savegems;
    ps->stats[DK_STAT_SECRETS_FOUND]   = (short)dk_level.secrets_found;
    ps->stats[DK_STAT_SECRETS_TOTAL]   = (short)dk_level.secrets_total;
    ps->stats[DK_STAT_MONSTERS_KILLED] = (short)dk_level.monsters_killed;
    ps->stats[DK_STAT_MONSTERS_TOTAL]  = (short)dk_level.monsters_total;
    ps->stats[DK_STAT_DEATHMATCH]   = (short)((dk_deathmatch && dk_deathmatch->integer) ? 1 : 0);

    DK_UpdateSidekickStats(cl);
}

void DK_PlayerDie(dk_edict_t *self, dk_edict_t *attacker, int dmg)
{
    (void)dmg;
    if (!self || !self->e.client)
        return;
    dk_client_t *cl = (dk_client_t *)self->e.client;
    if (cl->dead)
        return;

    cl->dead = true;
    cl->health = 0;
    self->health = 0;
    cl->respawn_time = dk_level.time + 1.5f;
    cl->base.ps.pmove.pm_type = PM_DEAD;
    cl->base.ps.gunindex = 0;
    cl->damage_alpha = 0.65f;
    self->e.solid = SOLID_NOT;
    self->e.svflags |= SVF_DEADMONSTER;
    dk_gi.linkentity(&self->e);

    if (attacker && attacker->kind == DK_ENT_PLAYER && attacker != self && attacker->e.client) {
        ((dk_client_t *)attacker->e.client)->frags++;
    } else if (attacker == self) {
        cl->frags--;
    }

    dk_gi.Center_Print(&self->e, "You have died. Press Fire or Jump to respawn.");
}

static void DK_PutClientInServer(dk_edict_t *ent, bool preserve_inventory)
{
    dk_client_t *cl = (dk_client_t *)ent->e.client;
    if (!cl)
        return;

    bool is_dm = (dk_deathmatch && dk_deathmatch->integer != 0);
    dk_edict_t *spot = DK_FindSpawnPoint(is_dm, "primary");

    vec3_t spawn_origin = { 0.0f, 0.0f, 32.0f };
    vec3_t spawn_angles = { 0.0f, 0.0f, 0.0f };
    if (spot) {
        VectorCopy(spot->e.s.origin, spawn_origin);
        spawn_origin[2] += 10.0f;
        VectorCopy(spot->e.s.angles, spawn_angles);
    }

    if (!preserve_inventory) {
        cl->max_health = 100 + cl->boost_vitality * 20;
        cl->health = cl->max_health;
        cl->max_armor = 100;
        cl->armor = 0;
        cl->owned_weapons = 0;
        memset(cl->ammo, 0, sizeof(cl->ammo));
        if (cl->savegems < 1)
            cl->savegems = 1;
    }

    cl->dead = false;
    cl->damage_alpha = 0.0f;
    cl->bonus_alpha = 0.0f;
    cl->show_scores = false;

    ent->kind = DK_ENT_PLAYER;
    Q_strlcpy(ent->classname, "player", sizeof(ent->classname));
    ent->e.inuse = true;
    ent->e.solid = SOLID_BBOX;
    ent->e.svflags = SVF_PLAYER;
    ent->e.clipmask = MASK_PLAYERSOLID;
    ent->takedamage = true;
    ent->health = cl->health;
    ent->max_health = cl->max_health;
    VectorSet(ent->e.mins, -16.0f, -16.0f, -24.0f);
    VectorSet(ent->e.maxs,  16.0f,  16.0f,  32.0f);
    VectorCopy(spawn_origin, ent->e.s.origin);
    VectorCopy(spawn_origin, ent->e.s.old_origin);
    VectorCopy(spawn_angles, ent->e.s.angles);
    ent->e.s.modelindex = DK_SafeModelIndex("models/global/m_hiro.dkm");
    if (!ent->e.s.modelindex)
        ent->e.s.modelindex = MODELINDEX_PLAYER;
    ent->e.s.skinnum = ent->e.s.number - 1;
    ent->e.s.event = (dk_deathmatch && dk_deathmatch->integer) ? EV_PLAYER_TELEPORT : EV_NONE;

    memset(&cl->base.ps, 0, sizeof(cl->base.ps));
    cl->base.ps.pmove.pm_type = PM_NORMAL;
    VectorCopy(spawn_origin, cl->base.ps.pmove.origin);
    VectorClear(cl->base.ps.pmove.velocity);
    cl->base.ps.pmove.gravity = (int16_t)(dk_gravity ? dk_gravity->integer : 800);
    cl->base.ps.pmove.viewheight = 22;
    VectorSet(cl->base.ps.viewoffset, 0.0f, 0.0f, 22.0f);
    VectorCopy(spawn_angles, cl->base.ps.viewangles);
    VectorCopy(spawn_angles, cl->v_angle);
    for (int a = 0; a < 3; a++)
        cl->base.ps.pmove.delta_angles[a] = anglemod(spawn_angles[a] - cl->last_cmd_angles[a]);
    cl->base.ps.fov = 90.0f;
    cl->base.clientNum = ent->e.s.number - 1;

    if (!preserve_inventory || cl->weapon == DK_WEAP_NONE) {
        DK_GiveDefaultWeapons(ent, dk_level.episode);
    } else {
        DK_SelectWeapon(ent, cl->weapon);
        const dk_weapon_static_t *ws = DK_GetStaticWeaponInfo(cl->weapon);
        if (ws && ws->view_model)
            cl->base.ps.gunindex = DK_SafeModelIndex(ws->view_model);
    }

    dk_gi.linkentity(&ent->e);
    DK_SetClientStats(ent);
}

void DK_PlayerRespawn(dk_edict_t *player)
{
    DK_PutClientInServer(player, false);
}

static void DK_TryPlayerUse(dk_edict_t *player)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl)
        return;

    vec3_t forward, start, end;
    AngleVectors(cl->v_angle, forward, NULL, NULL);
    VectorCopy(player->e.s.origin, start);
    start[2] += cl->base.ps.viewoffset[2];
    VectorMA(start, 96.0f, forward, end);

    trace_t tr = dk_gi.trace(start, NULL, NULL, end, &player->e, MASK_SHOT);
    if (tr.fraction < 1.0f && tr.ent) {
        dk_edict_t *hit = (dk_edict_t *)tr.ent;
        if (hit->e.inuse && hit->use) {
            hit->use(hit, player, player);
            return;
        }
    }

    /* Check nearby interactables (healthtrees, buttons, doors) */
    vec3_t emin, emax;
    for (int k = 0; k < 3; k++) {
        emin[k] = player->e.s.origin[k] - 64.0f;
        emax[k] = player->e.s.origin[k] + 64.0f;
    }
    edict_t *list[32];
    size_t n = dk_gi.BoxEdicts(emin, emax, list, q_countof(list), AREA_SOLID, NULL, NULL);
    for (size_t i = 0; i < n; i++) {
        dk_edict_t *hit = (dk_edict_t *)list[i];
        if (hit->e.inuse && hit != player && hit->use) {
            hit->use(hit, player, player);
            return;
        }
    }
}

/* ---------- game_export_t Callbacks ---------- */

static void DK_PreInit(void)
{
    dk_deathmatch = dk_gi.cvar("deathmatch", "0", CVAR_LATCH);
    dk_coop       = dk_gi.cvar("coop", "0", CVAR_LATCH);
    dk_skill      = dk_gi.cvar("skill", "1", CVAR_LATCH);
    dk_gravity    = dk_gi.cvar("sv_gravity", "800", 0);
    dk_maxclients = dk_gi.cvar("maxclients", "4", CVAR_SERVERINFO | CVAR_LATCH);
}

static void DK_Init(void)
{
    memset(&dk_game, 0, sizeof(dk_game));
    memset(&dk_level, 0, sizeof(dk_level));

    int mc = dk_maxclients ? dk_maxclients->integer : 4;
    if (mc < 1) mc = 1;
    if (mc > DK_MAX_CLIENTS) mc = DK_MAX_CLIENTS;
    dk_game.maxclients = mc;

    dk_game.edicts = dk_gi.TagMalloc(sizeof(dk_edict_t) * DK_MAX_EDICTS, DK_TAG_GAME);
    dk_game.clients = dk_gi.TagMalloc(sizeof(dk_client_t) * mc, DK_TAG_GAME);
    for (int i = 0; i < DK_MAX_EDICTS; i++)
        dk_game.edicts[i].e.s.number = i;
    for (int i = 0; i < mc; i++)
        dk_game.edicts[i + 1].e.client = &dk_game.clients[i].base;

    PmoveInit(&dk_game.pmp);
    PmoveEnableExt(&dk_game.pmp);
    dk_game.pmp.extended_server_ver = 2;

    dk_ge.edicts = &dk_game.edicts[0].e;
    dk_ge.edict_size = sizeof(dk_edict_t);
    dk_ge.num_edicts = (uint32_t)(mc + 1);
    dk_ge.max_edicts = DK_MAX_EDICTS;

    DK_LoadTables();
    dk_game.initialized = true;
}

static void DK_Shutdown(void)
{
    dk_free_vsc_cache();
    DK_FreeTables();
    dk_gi.FreeTags(DK_TAG_GAME);
    memset(&dk_game, 0, sizeof(dk_game));
    memset(&dk_level, 0, sizeof(dk_level));
    dk_ge.edicts = NULL;
    dk_ge.num_edicts = 0;
}

static bool DK_CanSave(void)
{
    if (dk_deathmatch && dk_deathmatch->integer)
        return false;
    return dk_game.initialized && dk_level.mapname[0] != '\0';
}

static edict_t *DK_ClientChooseSlot(const char *userinfo, const char *social_id,
                                    bool isBot, edict_t **ignore, size_t num_ignore,
                                    bool cinematic)
{
    (void)userinfo;
    (void)social_id;
    (void)isBot;
    (void)cinematic;

    for (int i = 0; i < dk_game.maxclients; i++) {
        dk_edict_t *ent = &dk_game.edicts[i + 1];
        if (dk_game.clients[i].connected)
            continue;
        bool skip = false;
        for (size_t j = 0; j < num_ignore; j++) {
            if (ignore && ignore[j] == &ent->e) {
                skip = true;
                break;
            }
        }
        if (!skip)
            return &ent->e;
    }
    return NULL;
}

static void DK_ClientUserinfoChanged(edict_t *ent_base, const char *userinfo)
{
    if (!ent_base || !ent_base->client || !userinfo)
        return;
    dk_client_t *cl = (dk_client_t *)ent_base->client;
    Q_strlcpy(cl->userinfo, userinfo, sizeof(cl->userinfo));

    char name[32];
    dk_gi.Info_ValueForKey(userinfo, "name", name, sizeof(name));
    if (!name[0])
        Q_strlcpy(name, "Hiro", sizeof(name));
    Q_strlcpy(cl->netname, name, sizeof(cl->netname));

    int idx = ent_base->s.number - 1;
    if (idx >= 0 && idx < dk_game.maxclients) {
        dk_gi.configstring(CS_PLAYERSKINS_EX + idx, va("%s\\male/grunt", cl->netname));
    }
}

static bool DK_ClientConnect(edict_t *ent_base, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    if (!ent_base)
        return false;
    int idx = ent_base->s.number - 1;
    if (idx < 0 || idx >= dk_game.maxclients)
        return false;

    dk_client_t *cl = &dk_game.clients[idx];
    if (!cl->pers_loaded && !cl->level_loaded) {
        memset(cl, 0, sizeof(*cl));
        cl->max_health = 100;
        cl->health = 100;
        cl->max_armor = 100;
        cl->savegems = 1;
    }
    cl->connected = true;
    cl->base.clientNum = idx;
    ent_base->client = &cl->base;
    DK_ClientUserinfoChanged(ent_base, userinfo);
    return true;
}

static void DK_ClientBegin(edict_t *ent_base)
{
    if (!ent_base || !ent_base->client)
        return;
    dk_edict_t *ent = (dk_edict_t *)ent_base;
    dk_client_t *cl = (dk_client_t *)ent_base->client;

    bool restore_level = cl->level_loaded;
    bool preserve_pers = cl->pers_loaded;
    cl->level_loaded = false;
    cl->pers_loaded = false;
    if (restore_level && cl->health > 0) {
        ent->kind = DK_ENT_PLAYER;
        ent->e.inuse = true;
        ent->e.solid = SOLID_BBOX;
        ent->e.svflags = SVF_PLAYER;
        ent->e.clipmask = MASK_PLAYERSOLID;
        ent->takedamage = true;
        ent->health = cl->health;
        ent->max_health = cl->max_health > 0 ? cl->max_health : 100;
        VectorSet(ent->e.mins, -16.0f, -16.0f, -24.0f);
        VectorSet(ent->e.maxs,  16.0f,  16.0f,  32.0f);
        ent->e.s.modelindex = DK_SafeModelIndex("models/global/m_hiro.dkm");
        if (!ent->e.s.modelindex)
            ent->e.s.modelindex = MODELINDEX_PLAYER;
        VectorCopy(cl->base.ps.pmove.origin, ent->e.s.origin);
        VectorCopy(cl->base.ps.pmove.origin, ent->e.s.old_origin);
        VectorCopy(cl->v_angle, cl->base.ps.viewangles);
        for (int a = 0; a < 3; a++)
            cl->base.ps.pmove.delta_angles[a] = anglemod(cl->v_angle[a] - cl->last_cmd_angles[a]);
        cl->base.ps.pmove.pm_type = PM_NORMAL;
        cl->base.ps.pmove.gravity = (int16_t)(dk_gravity ? dk_gravity->integer : 800);
        cl->base.ps.pmove.viewheight = 22;
        VectorSet(cl->base.ps.viewoffset, 0.0f, 0.0f, 22.0f);
        cl->base.ps.fov = 90.0f;
        DK_SetWeaponViewModel(ent, cl->weapon);
        dk_gi.linkentity(&ent->e);
        DK_SetClientStats(ent);
    } else if (preserve_pers && cl->health > 0) {
        DK_PutClientInServer(ent, true);
        DK_SetWeaponViewModel(ent, cl->weapon);
    } else {
        DK_PutClientInServer(ent, false);
    }

    dk_gi.Broadcast_Print(PRINT_HIGH, va("%s entered %s\n", cl->netname, dk_level.title));
}

static void DK_ClientDisconnect(edict_t *ent_base)
{
    if (!ent_base || !ent_base->client)
        return;
    dk_edict_t *ent = (dk_edict_t *)ent_base;
    dk_client_t *cl = (dk_client_t *)ent_base->client;
    dk_gi.unlinkentity(&ent->e);
    ent->e.inuse = false;
    ent->e.solid = SOLID_NOT;
    cl->connected = false;
}

static void DK_ClientThink(edict_t *ent_base, usercmd_t *cmd)
{
    if (!ent_base || !ent_base->client || !cmd)
        return;

    dk_edict_t *ent = (dk_edict_t *)ent_base;
    dk_client_t *cl = (dk_client_t *)ent_base->client;

    VectorCopy(cmd->angles, cl->last_cmd_angles);

    if (cl->dead) {
        if (dk_level.time >= cl->respawn_time &&
            ((cmd->buttons & (BUTTON_ATTACK | BUTTON_JUMP)) || (cmd->buttons & BUTTON_USE))) {
            DK_PlayerRespawn(ent);
        }
        DK_SetClientStats(ent);
        return;
    }

    pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s = cl->base.ps.pmove;
    pm.s.pm_type = cl->noclip ? PM_SPECTATOR : PM_NORMAL;
    pm.s.gravity = (int16_t)(dk_gravity ? dk_gravity->integer : 800);
    pm.cmd = *cmd;
    pm.trace = DK_PmoveTrace;
    pm.pointcontents = DK_PmovePointContents;
    pm.player = &ent->e;

    /* Apply Speed & Acro boost modifiers cleanly */
    pmoveParams_t pmp = dk_game.pmp;
    pmp.maxspeed = 300.0f * (1.0f + 0.08f * (float)Q_clip(cl->boost_speed, 0, 5));

    Pmove(&pm, &pmp);

    if (pm.jump_sound && cl->boost_acro > 0) {
        pm.s.velocity[2] += 28.0f * (float)Q_clip(cl->boost_acro, 0, 5);
    }

    cl->base.ps.pmove = pm.s;
    VectorCopy(pm.s.origin, ent->e.s.origin);
    VectorCopy(pm.mins, ent->e.mins);
    VectorCopy(pm.maxs, ent->e.maxs);
    VectorCopy(pm.viewangles, cl->v_angle);
    VectorCopy(pm.viewangles, cl->base.ps.viewangles);
    ent->e.s.angles[PITCH] = pm.viewangles[PITCH] / 3.0f;
    ent->e.s.angles[YAW]   = pm.viewangles[YAW];
    ent->e.s.angles[ROLL]  = 0.0f;

    VectorSet(cl->base.ps.viewoffset, 0.0f, 0.0f, (float)pm.s.viewheight);

    /* Underwater tint / lava damage */
    if (pm.waterlevel >= 3) {
        if (pm.watertype & CONTENTS_LAVA) {
            cl->base.ps.screen_blend[0] = 0.8f;
            cl->base.ps.screen_blend[1] = 0.25f;
            cl->base.ps.screen_blend[2] = 0.05f;
            cl->base.ps.screen_blend[3] = 0.45f;
        } else if (pm.watertype & CONTENTS_SLIME) {
            cl->base.ps.screen_blend[0] = 0.1f;
            cl->base.ps.screen_blend[1] = 0.55f;
            cl->base.ps.screen_blend[2] = 0.1f;
            cl->base.ps.screen_blend[3] = 0.4f;
        } else {
            cl->base.ps.screen_blend[0] = 0.08f;
            cl->base.ps.screen_blend[1] = 0.22f;
            cl->base.ps.screen_blend[2] = 0.35f;
            cl->base.ps.screen_blend[3] = 0.35f;
        }
    } else if (cl->damage_alpha > 0.01f) {
        cl->base.ps.screen_blend[0] = 0.7f;
        cl->base.ps.screen_blend[1] = 0.05f;
        cl->base.ps.screen_blend[2] = 0.05f;
        cl->base.ps.screen_blend[3] = min(0.55f, cl->damage_alpha);
    } else if (cl->bonus_alpha > 0.01f) {
        cl->base.ps.screen_blend[0] = 0.85f;
        cl->base.ps.screen_blend[1] = 0.75f;
        cl->base.ps.screen_blend[2] = 0.25f;
        cl->base.ps.screen_blend[3] = min(0.25f, cl->bonus_alpha);
    } else {
        Vector4Clear(cl->base.ps.screen_blend);
    }

    dk_gi.linkentity(&ent->e);

    if (!cl->noclip)
        DK_TouchTriggers(ent);

    /* Use key edge trigger */
    if ((cmd->buttons & BUTTON_USE) && !(cl->old_buttons & BUTTON_USE))
        DK_TryPlayerUse(ent);

    cl->old_buttons = cmd->buttons;
    DK_SetClientStats(ent);
}

static void DK_ClientCommand(edict_t *ent_base)
{
    if (!ent_base || !ent_base->client)
        return;

    dk_edict_t *ent = (dk_edict_t *)ent_base;
    dk_client_t *cl = (dk_client_t *)ent_base->client;
    const char *cmd = dk_gi.argv(0);
    if (!cmd || !*cmd)
        return;

    if (!Q_stricmp(cmd, "weapnext")) {
        DK_CycleWeapon(ent, 1);
    } else if (!Q_stricmp(cmd, "weapprev")) {
        DK_CycleWeapon(ent, -1);
    } else if (!Q_stricmpn(cmd, "weapon_select_", 14)) {
        int slot = atoi(cmd + 14) - 1;
        DK_SelectSlot(ent, slot);
    } else if (!Q_stricmp(cmd, "use") || !Q_stricmp(cmd, "invuse")) {
        const char *arg = dk_gi.argv(1);
        if (arg && *arg) {
            int wid = DK_FindWeaponByClassname(arg);
            if (wid == DK_WEAP_NONE) {
                char buf[64];
                Q_snprintf(buf, sizeof(buf), "weapon_%s", arg);
                wid = DK_FindWeaponByClassname(buf);
            }
            if (wid != DK_WEAP_NONE)
                DK_SelectWeapon(ent, wid);
        } else {
            DK_TryPlayerUse(ent);
        }
    } else if (!Q_stricmp(cmd, "give")) {
        const char *arg = dk_gi.argv(1);
        if (!arg || !*arg || !Q_stricmp(arg, "all")) {
            DK_GiveAllWeapons(ent);
            dk_gi.Client_Print(&ent->e, PRINT_HIGH, "Gave all episode weapons, ammo, health, armor, and save gems.\n");
        } else if (!Q_stricmp(arg, "daikatana")) {
            cl->owned_weapons |= BIT(DK_WEAP_DAIKATANA);
            DK_SelectWeapon(ent, DK_WEAP_DAIKATANA);
        } else if (!Q_stricmp(arg, "xp")) {
            DK_AwardXP(ent, 100);
        } else if (!Q_stricmp(arg, "savegem")) {
            cl->savegems++;
        } else {
            int wid = DK_FindWeaponByClassname(arg);
            if (wid == DK_WEAP_NONE) {
                char buf[64];
                Q_snprintf(buf, sizeof(buf), "weapon_%s", arg);
                wid = DK_FindWeaponByClassname(buf);
            }
            if (wid != DK_WEAP_NONE) {
                cl->owned_weapons |= BIT(wid);
                if (dk_game.weapons[wid].ammo_max > 0)
                    cl->ammo[wid] = dk_game.weapons[wid].ammo_max;
                DK_SelectWeapon(ent, wid);
            }
        }
    } else if (!Q_stricmp(cmd, "god")) {
        cl->godmode = !cl->godmode;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, va("godmode %s\n", cl->godmode ? "ON" : "OFF"));
    } else if (!Q_stricmp(cmd, "noclip")) {
        cl->noclip = !cl->noclip;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, va("noclip %s\n", cl->noclip ? "ON" : "OFF"));
    } else if (!Q_stricmp(cmd, "notarget")) {
        cl->notarget = !cl->notarget;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, va("notarget %s\n", cl->notarget ? "ON" : "OFF"));
    } else if (!Q_stricmp(cmd, "kill")) {
        DK_PlayerDie(ent, ent, 999);
    } else if (!Q_stricmp(cmd, "boost")) {
        DK_ApplyBoost(ent, dk_gi.argv(1));
    } else if (!Q_stricmp(cmd, "sidekick_come")) {
        cl->sidekick_cmd = 0;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, "Sidekicks: Follow Hiro.\n");
    } else if (!Q_stricmp(cmd, "sidekick_stay")) {
        cl->sidekick_cmd = 1;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, "Sidekicks: Hold position.\n");
    } else if (!Q_stricmp(cmd, "sidekick_attack")) {
        cl->sidekick_cmd = 2;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, "Sidekicks: Attack on sight.\n");
    } else if (!Q_stricmp(cmd, "sidekick_backoff")) {
        cl->sidekick_cmd = 0;
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, "Sidekicks: Back off.\n");
    } else if (!Q_stricmp(cmd, "spawn_sidekicks")) {
        DK_SpawnSidekicksNear(ent);
        dk_gi.Client_Print(&ent->e, PRINT_HIGH, "Spawned Superfly Johnson & Mikiko Ebihara.\n");
    } else if (!Q_stricmp(cmd, "inven") || !Q_stricmp(cmd, "score") || !Q_stricmp(cmd, "scoreboard")) {
        cl->show_scores = !cl->show_scores;
    } else if (!Q_stricmp(cmd, "say")) {
        const char *text = dk_gi.args();
        if (text && *text)
            dk_gi.Broadcast_Print(PRINT_CHAT, va("%s: %s\n", cl->netname, text));
    }

    DK_SetClientStats(ent);
}

static void DK_RunFrame(bool main_loop)
{
    (void)main_loop;

    dk_level.framenum++;
    dk_level.time = (float)dk_level.framenum * DK_FRAMETIME;

    DK_RunEntities();

    for (int i = 1; i <= dk_game.maxclients; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (!ent->e.inuse || !ent->e.client)
            continue;
        dk_client_t *cl = (dk_client_t *)ent->e.client;
        if (!cl->connected)
            continue;

        if (cl->damage_alpha > 0.0f)
            cl->damage_alpha = max(0.0f, cl->damage_alpha - 0.15f);
        if (cl->bonus_alpha > 0.0f)
            cl->bonus_alpha = max(0.0f, cl->bonus_alpha - 0.10f);
        VectorScale(cl->base.ps.kick_angles, 0.5f, cl->base.ps.kick_angles);

        bool atk = (cl->old_buttons & BUTTON_ATTACK) != 0;
        DK_ThinkWeapon(ent, atk);
        DK_SetClientStats(ent);
    }
}

static void DK_PrepFrame(void)
{
    for (uint32_t i = 1; i < dk_ge.num_edicts; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (ent->e.inuse)
            ent->e.s.event = EV_NONE;
    }
}

static void DK_ServerCommand(void)
{
    const char *cmd = dk_gi.argv(1);
    if (!cmd)
        return;
    dk_gi.Com_Print(va("Daikatana server command: %s\n", cmd));
}

/* ---------- Clean-Room JSON Save / Load ---------- */

static char *DK_WriteGameJson(bool autosave, size_t *out_size)
{
    (void)autosave;
    const dk_client_t *cl = (dk_game.clients && dk_game.maxclients > 0) ? &dk_game.clients[0] : NULL;
    char buf[4096];
    size_t pos = Q_scnprintf(buf, sizeof(buf),
                             "{\"format\":\"fntech2_daikatana_game_v1\",\"maxclients\":%d",
                             dk_game.maxclients);
    if (cl) {
        pos += Q_scnprintf(buf + pos, sizeof(buf) - pos,
                           ",\"health\":%d,\"max_health\":%d,\"armor\":%d,\"max_armor\":%d"
                           ",\"savegems\":%d,\"xp\":%d,\"xp_level\":%d,\"boost_points\":%d"
                           ",\"boost_power\":%d,\"boost_attack\":%d,\"boost_speed\":%d"
                           ",\"boost_acro\":%d,\"boost_vitality\":%d"
                           ",\"owned_weapons\":%u,\"weapon\":%d,\"ammo\":[",
                           cl->health, cl->max_health, cl->armor, cl->max_armor,
                           cl->savegems, cl->xp, cl->xp_level, cl->boost_points,
                           cl->boost_power, cl->boost_attack, cl->boost_speed,
                           cl->boost_acro, cl->boost_vitality,
                           cl->owned_weapons, cl->weapon);
        for (int i = 0; i < DK_WEAP_COUNT; i++) {
            pos += Q_scnprintf(buf + pos, sizeof(buf) - pos,
                               "%s%d", i ? "," : "", cl->ammo[i]);
        }
        pos += Q_scnprintf(buf + pos, sizeof(buf) - pos, "]");
    }
    pos += Q_scnprintf(buf + pos, sizeof(buf) - pos, "}");

    char *out = dk_gi.TagMalloc(pos + 1, DK_TAG_GAME);
    memcpy(out, buf, pos + 1);
    if (out_size)
        *out_size = pos;
    return out;
}

static bool DK_JsonTokEq(const char *json, const jsmntok_t *t, const char *s)
{
    size_t len = strlen(s);
    return t->type == JSMN_STRING && (size_t)(t->end - t->start) == len &&
           memcmp(json + t->start, s, len) == 0;
}

static int DK_JsonSkip(const jsmntok_t *toks, int idx, int count)
{
    if (idx >= count)
        return count;
    int t = toks[idx].type;
    int sz = toks[idx].size;
    idx++;
    if (t == JSMN_OBJECT) {
        for (int i = 0; i < sz && idx < count; i++) {
            idx = DK_JsonSkip(toks, idx, count);
            idx = DK_JsonSkip(toks, idx, count);
        }
    } else if (t == JSMN_ARRAY) {
        for (int i = 0; i < sz && idx < count; i++)
            idx = DK_JsonSkip(toks, idx, count);
    }
    return idx;
}

static void DK_ReadGameJson(const char *json)
{
    if (!json || !dk_game.clients || dk_game.maxclients < 1)
        return;

    jsmn_parser parser;
    jsmntok_t toks[256];
    jsmn_init(&parser);
    int n = jsmn_parse(&parser, json, strlen(json), toks, q_countof(toks));
    if (n < 1 || toks[0].type != JSMN_OBJECT)
        return;

    dk_client_t *cl = &dk_game.clients[0];
    int i = 1;
    while (i + 1 < n) {
        const jsmntok_t *k = &toks[i];
        const jsmntok_t *v = &toks[i + 1];
        if (DK_JsonTokEq(json, k, "health"))            cl->health = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "max_health"))   cl->max_health = max(100, atoi(json + v->start));
        else if (DK_JsonTokEq(json, k, "armor"))        cl->armor = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "max_armor"))    cl->max_armor = max(100, atoi(json + v->start));
        else if (DK_JsonTokEq(json, k, "savegems"))     cl->savegems = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "xp"))           cl->xp = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "xp_level"))     cl->xp_level = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "boost_points")) cl->boost_points = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "boost_power"))  cl->boost_power = Q_clip(atoi(json + v->start), 0, 5);
        else if (DK_JsonTokEq(json, k, "boost_attack")) cl->boost_attack = Q_clip(atoi(json + v->start), 0, 5);
        else if (DK_JsonTokEq(json, k, "boost_speed"))  cl->boost_speed = Q_clip(atoi(json + v->start), 0, 5);
        else if (DK_JsonTokEq(json, k, "boost_acro"))   cl->boost_acro = Q_clip(atoi(json + v->start), 0, 5);
        else if (DK_JsonTokEq(json, k, "boost_vitality")) cl->boost_vitality = Q_clip(atoi(json + v->start), 0, 5);
        else if (DK_JsonTokEq(json, k, "owned_weapons")) cl->owned_weapons = (uint32_t)strtoul(json + v->start, NULL, 10);
        else if (DK_JsonTokEq(json, k, "weapon")) {
            int wid = atoi(json + v->start);
            cl->weapon = (wid > DK_WEAP_NONE && wid < DK_WEAP_COUNT) ? wid : DK_WEAP_NONE;
        }
        else if (DK_JsonTokEq(json, k, "ammo") && v->type == JSMN_ARRAY) {
            int cnt = min(v->size, (int)DK_WEAP_COUNT);
            for (int a = 0; a < cnt && (i + 2 + a) < n; a++)
                cl->ammo[a] = atoi(json + toks[i + 2 + a].start);
        }
        i = DK_JsonSkip(toks, i + 1, n);
    }
    cl->pers_loaded = true;
}

static char *DK_WriteLevelJson(bool transition, size_t *out_size)
{
    (void)transition;
    const dk_edict_t *p = (dk_game.edicts && dk_game.maxclients > 0) ? &dk_game.edicts[1] : NULL;
    const dk_client_t *cl = (p && p->e.client) ? (const dk_client_t *)p->e.client : NULL;

    vec3_t org = { 0.0f, 0.0f, 0.0f };
    vec3_t ang = { 0.0f, 0.0f, 0.0f };
    if (p && p->e.inuse)
        VectorCopy(p->e.s.origin, org);
    if (cl)
        VectorCopy(cl->v_angle, ang);

    char buf[2048];
    size_t pos = Q_scnprintf(buf, sizeof(buf),
                             "{\"format\":\"fntech2_daikatana_level_v1\","
                             "\"episode\":%d,\"time\":%.3f,\"secrets_found\":%d,\"monsters_killed\":%d,"
                             "\"player_org\":[%.3f,%.3f,%.3f],\"player_ang\":[%.3f,%.3f,%.3f]}",
                             dk_level.episode, dk_level.time,
                             dk_level.secrets_found, dk_level.monsters_killed,
                             org[0], org[1], org[2], ang[0], ang[1], ang[2]);

    char *out = dk_gi.TagMalloc(pos + 1, DK_TAG_GAME);
    memcpy(out, buf, pos + 1);
    if (out_size)
        *out_size = pos;
    return out;
}

static void DK_ReadLevelJson(const char *json)
{
    if (!json || !dk_game.clients || dk_game.maxclients < 1)
        return;

    jsmn_parser parser;
    jsmntok_t toks[128];
    jsmn_init(&parser);
    int n = jsmn_parse(&parser, json, strlen(json), toks, q_countof(toks));
    if (n < 1 || toks[0].type != JSMN_OBJECT)
        return;

    dk_client_t *cl = &dk_game.clients[0];
    int i = 1;
    while (i + 1 < n) {
        const jsmntok_t *k = &toks[i];
        const jsmntok_t *v = &toks[i + 1];
        if (DK_JsonTokEq(json, k, "secrets_found"))
            dk_level.secrets_found = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "monsters_killed"))
            dk_level.monsters_killed = atoi(json + v->start);
        else if (DK_JsonTokEq(json, k, "player_org") && v->type == JSMN_ARRAY && v->size >= 3 && i + 4 < n) {
            if (toks[i + 2].type == JSMN_PRIMITIVE && toks[i + 3].type == JSMN_PRIMITIVE && toks[i + 4].type == JSMN_PRIMITIVE) {
                float x = strtof(json + toks[i + 2].start, NULL);
                float y = strtof(json + toks[i + 3].start, NULL);
                float z = strtof(json + toks[i + 4].start, NULL);
                if (isfinite(x) && isfinite(y) && isfinite(z))
                    VectorSet(cl->base.ps.pmove.origin, x, y, z);
            }
        } else if (DK_JsonTokEq(json, k, "player_ang") && v->type == JSMN_ARRAY && v->size >= 3 && i + 4 < n) {
            if (toks[i + 2].type == JSMN_PRIMITIVE && toks[i + 3].type == JSMN_PRIMITIVE && toks[i + 4].type == JSMN_PRIMITIVE) {
                float p = strtof(json + toks[i + 2].start, NULL);
                float y = strtof(json + toks[i + 3].start, NULL);
                float r = strtof(json + toks[i + 4].start, NULL);
                if (isfinite(p) && isfinite(y) && isfinite(r))
                    VectorSet(cl->v_angle, p, y, r);
            }
        }
        i = DK_JsonSkip(toks, i + 1, n);
    }
    cl->level_loaded = true;
}

static bool DK_EntityIsVisibleToPlayer(edict_t *ent, edict_t *player)
{
    (void)ent;
    (void)player;
    return true;
}

static const shadow_light_data_t *DK_GetShadowLightData(int32_t entity_number)
{
    (void)entity_number;
    return NULL;
}

game_export_t *DK_GetGameAPI(game_import_t *import)
{
    dk_gi = *import;

    memset(&dk_ge, 0, sizeof(dk_ge));
    dk_ge.apiversion            = GAME_API_VERSION;
    dk_ge.PreInit               = DK_PreInit;
    dk_ge.Init                  = DK_Init;
    dk_ge.Shutdown              = DK_Shutdown;
    dk_ge.SpawnEntities         = DK_SpawnEntities;
    dk_ge.WriteGameJson         = DK_WriteGameJson;
    dk_ge.ReadGameJson          = DK_ReadGameJson;
    dk_ge.WriteLevelJson        = DK_WriteLevelJson;
    dk_ge.ReadLevelJson         = DK_ReadLevelJson;
    dk_ge.CanSave               = DK_CanSave;
    dk_ge.ClientChooseSlot      = DK_ClientChooseSlot;
    dk_ge.ClientConnect         = DK_ClientConnect;
    dk_ge.ClientBegin           = DK_ClientBegin;
    dk_ge.ClientUserinfoChanged = DK_ClientUserinfoChanged;
    dk_ge.ClientDisconnect      = DK_ClientDisconnect;
    dk_ge.ClientCommand         = DK_ClientCommand;
    dk_ge.ClientThink           = DK_ClientThink;
    dk_ge.RunFrame              = DK_RunFrame;
    dk_ge.PrepFrame             = DK_PrepFrame;
    dk_ge.ServerCommand         = DK_ServerCommand;
    dk_ge.Pmove                 = DK_PmoveExport;
    dk_ge.Entity_IsVisibleToPlayer = DK_EntityIsVisibleToPlayer;
    dk_ge.GetShadowLightData    = DK_GetShadowLightData;

    return &dk_ge;
}
