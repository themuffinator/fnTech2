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

#include "anox_local.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

game_import_t  anox_gi;
game_export_t  anox_ge;
anox_edict_t  *anox_edicts;
anox_client_t *anox_clients;
int            anox_maxclients;
anox_level_t   anox_level;

static anox_edict_t *anox_pm_passent;

static trace_t q_gameabi anox_pm_trace(const vec3_t start, const vec3_t mins,
                                       const vec3_t maxs, const vec3_t end,
                                       const edict_t *passent, contents_t contentmask)
{
    edict_t *pass = passent ? (edict_t *)passent : (anox_pm_passent ? &anox_pm_passent->base : NULL);
    return anox_gi.trace(start, mins, maxs, end, pass, contentmask ? contentmask : MASK_PLAYERSOLID);
}

static trace_t q_gameabi anox_pm_clip(const vec3_t start, const vec3_t mins,
                                      const vec3_t maxs, const vec3_t end,
                                      contents_t contentmask)
{
    return anox_gi.clip(&anox_edicts[0].base, start, mins, maxs, end, contentmask ? contentmask : MASK_SOLID);
}

static contents_t q_gameabi anox_pm_pointcontents(const vec3_t point)
{
    return anox_gi.pointcontents(point);
}

static void Anox_PreInit(void)
{
    anox_gi.cvar("maxclients", "1", CVAR_SERVERINFO | CVAR_LATCH);
}

static void Anox_Init(void)
{
    cvar_t *mc = anox_gi.cvar("maxclients", "1", CVAR_SERVERINFO | CVAR_LATCH);
    anox_maxclients = mc ? Q_clip(mc->integer, 1, ANOX_MAX_CLIENTS) : 1;

    anox_edicts = (anox_edict_t *)anox_gi.TagMalloc(sizeof(anox_edict_t) * ANOX_MAX_EDICTS, ANOX_TAG_GAME);
    anox_clients = (anox_client_t *)anox_gi.TagMalloc(sizeof(anox_client_t) * (size_t)anox_maxclients, ANOX_TAG_GAME);
    memset(&anox_level, 0, sizeof(anox_level));

    Anox_LoadStaticTables();

    for (int i = 0; i < ANOX_MAX_EDICTS; i++)
        anox_edicts[i].base.s.number = i;
    for (int i = 0; i < anox_maxclients; i++) {
        anox_edicts[i + 1].base.client = &anox_clients[i].base;
        anox_clients[i].base.clientNum = i;
        Anox_InitDefaultParty(&anox_clients[i]);
    }

    anox_ge.edicts = &anox_edicts[0].base;
    anox_ge.edict_size = sizeof(anox_edict_t);
    anox_ge.max_edicts = ANOX_MAX_EDICTS;
    anox_ge.num_edicts = (uint32_t)anox_maxclients + 1u;

    Com_Printf("Anachronox clean-room built-in runtime initialized (maxclients=%d).\n", anox_maxclients);
}

static void Anox_Shutdown(void)
{
    Anox_FreeMapTables();
    Anox_FreeStaticTables();
    anox_gi.FreeTags(ANOX_TAG_LEVEL);
    anox_gi.FreeTags(ANOX_TAG_GAME);
    anox_edicts = NULL;
    anox_clients = NULL;
    anox_maxclients = 0;
    anox_ge.edicts = NULL;
    anox_ge.num_edicts = 0;
}

static bool Anox_CanSave(void)
{
    return anox_edicts != NULL && anox_level.mapname[0] != '\0';
}

static edict_t *Anox_ClientChooseSlot(const char *userinfo, const char *social_id,
                                      bool isBot, edict_t **ignore, size_t num_ignore,
                                      bool cinematic)
{
    (void)userinfo;
    (void)social_id;
    (void)isBot;
    (void)cinematic;

    for (int i = 0; i < anox_maxclients; i++) {
        edict_t *cand = &anox_edicts[i + 1].base;
        if (cand->inuse)
            continue;
        bool skip = false;
        for (size_t j = 0; j < num_ignore; j++) {
            if (ignore && ignore[j] == cand) {
                skip = true;
                break;
            }
        }
        if (!skip)
            return cand;
    }
    return NULL;
}

static bool Anox_ClientConnect(edict_t *ent, char *userinfo, const char *social_id, bool isBot)
{
    (void)social_id;
    (void)isBot;
    anox_edict_t *ae = (anox_edict_t *)ent;
    anox_client_t *cl = (anox_client_t *)ent->client;
    if (!cl)
        return false;

    cl->connected = true;
    cl->in_game = false;
    cl->base.clientNum = ent->s.number - 1;
    if (userinfo) {
        anox_gi.Info_ValueForKey(userinfo, "name", cl->netname, sizeof(cl->netname));
    }
    if (!cl->netname[0])
        Q_strlcpy(cl->netname, "Boots", sizeof(cl->netname));
    if (cl->party[0].max_hp <= 0)
        Anox_InitDefaultParty(cl);
    ae->kind = ANOX_ENT_PLAYER;
    return true;
}

static void Anox_ClientBegin(edict_t *ent)
{
    anox_edict_t *ae = (anox_edict_t *)ent;
    anox_client_t *cl = (anox_client_t *)ent->client;
    if (!cl)
        return;

    ae->base.inuse = true;
    ae->kind = ANOX_ENT_PLAYER;
    Q_strlcpy(ae->classname, "player", sizeof(ae->classname));
    ae->base.solid = SOLID_BBOX;
    ae->base.svflags = SVF_PLAYER;
    ae->base.clipmask = MASK_PLAYERSOLID;
    VectorSet(ae->base.mins, -16.0f, -16.0f, -24.0f);
    VectorSet(ae->base.maxs, 16.0f, 16.0f, 32.0f);

    vec3_t spawn_org, spawn_ang;
    if (cl->has_saved_pos) {
        VectorCopy(cl->saved_origin, spawn_org);
        VectorCopy(cl->saved_angles, spawn_ang);
        cl->has_saved_pos = false;
    } else {
        Anox_FindSpawnPoint(NULL, spawn_org, spawn_ang);
    }

    VectorCopy(spawn_org, ae->base.s.origin);
    VectorCopy(spawn_org, ae->base.s.old_origin);
    VectorCopy(spawn_ang, cl->view_angles);
    VectorClear(cl->velocity);

    player_state_t *ps = &cl->base.ps;
    uint16_t teleport_bit = (ps->pmove.pm_flags & PMF_TELEPORT_BIT) ^ PMF_TELEPORT_BIT;
    memset(ps, 0, sizeof(*ps));
    ps->pmove.pm_type = PM_NORMAL;
    ps->pmove.pm_flags = teleport_bit;
    VectorCopy(spawn_org, ps->pmove.origin);
    VectorClear(ps->pmove.velocity);
    ps->pmove.gravity = 800;
    ps->pmove.viewheight = 22;
    for (int k = 0; k < 3; k++)
        ps->pmove.delta_angles[k] = anglemod(spawn_ang[k] - cl->last_cmd_angles[k]);
    VectorSet(ps->viewoffset, 0.0f, 0.0f, 22.0f);
    VectorCopy(spawn_ang, ps->viewangles);
    ps->fov = 90.0f;

    cl->in_game = true;
    cl->companion_ents[0] = 0;
    cl->companion_ents[1] = 0;

    anox_gi.linkentity(&ae->base);
    Anox_SyncPartyCompanions(ae, 0.0f);
    Anox_UpdateClientHudState(ae);

    /* Brief atmospheric welcome banner for the current map */
    Anox_OpenDialogue(cl, "Fatima",
                      va("Arrived at %s. [SPACE] Talk, [LMB] Attack, [M] MysTech, [TAB] Party, [F] FatStat.",
                         anox_level.location_title),
                      6.0f);
}

static void Anox_ClientUserinfoChanged(edict_t *ent, const char *userinfo)
{
    anox_client_t *cl = (anox_client_t *)ent->client;
    if (!cl || !userinfo)
        return;
    anox_gi.Info_ValueForKey(userinfo, "name", cl->netname, sizeof(cl->netname));
    if (!cl->netname[0])
        Q_strlcpy(cl->netname, "Boots", sizeof(cl->netname));
}

static void Anox_ClientDisconnect(edict_t *ent)
{
    anox_edict_t *ae = (anox_edict_t *)ent;
    anox_client_t *cl = (anox_client_t *)ent->client;
    if (cl) {
        for (int i = 0; i < 2; i++) {
            int ce = cl->companion_ents[i];
            if (ce > anox_maxclients && ce < (int)anox_ge.num_edicts && anox_edicts[ce].base.inuse)
                Anox_FreeEdict(&anox_edicts[ce]);
            cl->companion_ents[i] = 0;
        }
        cl->connected = false;
        cl->in_game = false;
    }
    anox_gi.unlinkentity(&ae->base);
    ae->base.inuse = false;
}

static void Anox_ClientCommand(edict_t *ent)
{
    anox_edict_t *ae = (anox_edict_t *)ent;
    anox_client_t *cl = (anox_client_t *)ent->client;
    if (!cl || !cl->in_game)
        return;

    const char *cmd = anox_gi.argv(0);
    if (!cmd || !*cmd)
        return;

    if (!Q_stricmp(cmd, "selectforward") || !Q_stricmp(cmd, "interact") ||
        !Q_stricmp(cmd, "use") || !Q_stricmp(cmd, "+use")) {
        Anox_ClientInteract(ae);
    } else if (!Q_stricmp(cmd, "attack") || !Q_stricmp(cmd, "+lmb")) {
        Anox_ClientAttack(ae);
    } else if (!Q_stricmp(cmd, "castmystech") || !Q_stricmp(cmd, "mystech") || !Q_stricmp(cmd, "+rmb")) {
        Anox_ClientCastMysTech(ae);
    } else if (!Q_stricmp(cmd, "cyclemystech") || !Q_stricmp(cmd, "weapnext")) {
        Anox_ClientCycleMysTech(ae);
    } else if (!Q_stricmp(cmd, "switchparty") || !Q_stricmp(cmd, "weapprev")) {
        Anox_ClientSwitchParty(ae);
    } else if (!Q_stricmp(cmd, "heal") || !Q_stricmp(cmd, "useitem")) {
        Anox_ClientUsePotion(ae);
    } else if (!Q_stricmp(cmd, "fatstat") || !Q_stricmp(cmd, "inven") || !Q_stricmp(cmd, "help")) {
        Anox_ClientToggleFatStat(ae);
    } else if (!Q_stricmp(cmd, "anox_cam") || !Q_stricmp(cmd, "caminit")) {
        Anox_ClientToggleCamera(ae);
    } else if (!Q_stricmp(cmd, "invoke")) {
        /* Retail default.cfg binds TAB to 'invoke 980:1' (party switch) */
        const char *arg1 = anox_gi.argc() > 1 ? anox_gi.argv(1) : "";
        if (!Q_stricmp(arg1, "980:1"))
            Anox_ClientSwitchParty(ae);
        else
            Anox_ClientInteract(ae);
    } else if (!Q_stricmp(cmd, "noclip")) {
        cl->noclip = !cl->noclip;
        anox_gi.Client_Print(ent, PRINT_HIGH, cl->noclip ? "noclip ON\n" : "noclip OFF\n");
    } else if (!Q_stricmp(cmd, "god")) {
        cl->godmode = !cl->godmode;
        anox_gi.Client_Print(ent, PRINT_HIGH, cl->godmode ? "godmode ON\n" : "godmode OFF\n");
    } else if (!Q_stricmp(cmd, "give")) {
        cl->money += 500;
        cl->potions += 5;
        for (int i = 0; i < ANOX_PARTY_SLOTS; i++) {
            cl->party[i].hp = cl->party[i].max_hp;
            cl->party[i].nrg = cl->party[i].max_nrg;
        }
        anox_gi.Client_Print(ent, PRINT_HIGH, "Granted +$500, +5 Heal Boosters, and full party HP/NRG.\n");
    } else if (!Q_stricmp(cmd, "mainmenu") || !Q_stricmp(cmd, "gamevar") ||
               !Q_stricmp(cmd, "-lmb") || !Q_stricmp(cmd, "-rmb")) {
        /* Benign retail config/bind aliases — accept silently */
    }
}

static void Anox_Pmove(pmove_t *pm)
{
    pmoveParams_t pmp;
    PmoveInit(&pmp);
    pmp.airaccelerate = false;
    Pmove(pm, &pmp);
}

static void Anox_ClientThink(edict_t *ent, usercmd_t *ucmd)
{
    anox_edict_t *ae = (anox_edict_t *)ent;
    anox_client_t *cl = (anox_client_t *)ent->client;
    if (!cl || !cl->in_game || !ucmd)
        return;

    player_state_t *ps = &cl->base.ps;
    for (int k = 0; k < 3; k++)
        cl->last_cmd_angles[k] = SHORT2ANGLE(ucmd->angles[k]);
    ps->pmove.pm_type = cl->noclip ? PM_SPECTATOR : PM_NORMAL;
    ps->pmove.gravity = 800;

    pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s = ps->pmove;
    VectorCopy(ae->base.s.origin, pm.s.origin);
    VectorCopy(cl->velocity, pm.s.velocity);
    pm.cmd = *ucmd;
    pm.trace = anox_pm_trace;
    pm.clip = anox_pm_clip;
    pm.pointcontents = anox_pm_pointcontents;
    pm.s.viewheight = 22;

    anox_pm_passent = ae;
    Anox_Pmove(&pm);
    anox_pm_passent = NULL;

    ps->pmove = pm.s;
    VectorCopy(pm.s.origin, ae->base.s.origin);
    VectorCopy(pm.s.velocity, cl->velocity);
    VectorCopy(pm.mins, ae->base.mins);
    VectorCopy(pm.maxs, ae->base.maxs);
    VectorCopy(pm.viewangles, cl->view_angles);
    VectorCopy(pm.viewangles, ps->viewangles);
    ps->viewoffset[0] = 0.0f;
    ps->viewoffset[1] = 0.0f;
    ps->viewoffset[2] = (float)pm.s.viewheight;

    ae->base.s.angles[PITCH] = 0.0f;
    ae->base.s.angles[YAW] = pm.viewangles[YAW];
    ae->base.s.angles[ROLL] = 0.0f;

    anox_gi.linkentity(&ae->base);

    /* Edge-triggered attack & use buttons */
    int newly_pressed = ucmd->buttons & ~cl->old_buttons;
    cl->old_buttons = ucmd->buttons;
    if (newly_pressed & BUTTON_ATTACK) {
        Anox_ClientAttack(ae);
    }
    if (newly_pressed & BUTTON_USE) {
        Anox_ClientInteract(ae);
    }
}

static void Anox_RunFrame(bool main_loop)
{
    (void)main_loop;
    float dt = anox_gi.frame_time_s > 0.0f ? anox_gi.frame_time_s : 0.1f;
    anox_level.framenum++;
    anox_level.time += dt;

    Anox_RunWorldEntities(dt);

    for (int i = 0; i < anox_maxclients; i++) {
        anox_edict_t *pe = &anox_edicts[i + 1];
        anox_client_t *cl = &anox_clients[i];
        if (!pe->base.inuse || !cl->in_game)
            continue;

        if (cl->attack_cd > 0.0f)
            cl->attack_cd -= dt;
        if (cl->shield_ticks > 0)
            cl->shield_ticks--;

        /* Gentle out-of-combat NRG regeneration */
        if ((anox_level.framenum % 30u) == 0u) {
            for (int p = 0; p < ANOX_PARTY_SLOTS; p++) {
                if (cl->party[p].nrg < cl->party[p].max_nrg)
                    cl->party[p].nrg++;
            }
        }

        Anox_SyncPartyCompanions(pe, dt);
        Anox_UpdateClientHudState(pe);
    }
}

static void Anox_PrepFrame(void)
{
    for (uint32_t i = 0; i < anox_ge.num_edicts; i++) {
        if (anox_edicts[i].base.inuse)
            anox_edicts[i].base.s.event = 0;
    }
}

static void Anox_ServerCommand(void)
{
    const char *cmd = anox_gi.argc() > 1 ? anox_gi.argv(1) : "";
    if (!Q_stricmp(cmd, "info")) {
        Com_Printf("Anachronox runtime: map='%s' (%s), entity.dat=%zu, gdb=%zu, ape=%zu\n",
                   anox_level.mapname, anox_level.location_title,
                   anox_level.entity_table.count,
                   anox_level.gdb_table.count,
                   anox_level.ape_data.num_dialogues);
    }
}

static bool Anox_Entity_IsVisibleToPlayer(edict_t *ent, edict_t *player)
{
    (void)ent;
    (void)player;
    return true;
}

static const shadow_light_data_t *Anox_GetShadowLightData(int32_t entity_number)
{
    (void)entity_number;
    return NULL;
}

const game_export_t *Anox_GetGameAPI(const game_import_t *import)
{
    if (!import)
        return NULL;

    anox_gi = *import;
    memset(&anox_ge, 0, sizeof(anox_ge));

    anox_ge.apiversion            = GAME_API_VERSION;
    anox_ge.PreInit               = Anox_PreInit;
    anox_ge.Init                  = Anox_Init;
    anox_ge.Shutdown              = Anox_Shutdown;
    anox_ge.SpawnEntities         = Anox_SpawnMapEntities;
    anox_ge.WriteGameJson         = Anox_SerializeGameJson;
    anox_ge.ReadGameJson          = Anox_DeserializeGameJson;
    anox_ge.WriteLevelJson        = Anox_SerializeLevelJson;
    anox_ge.ReadLevelJson         = Anox_DeserializeLevelJson;
    anox_ge.CanSave               = Anox_CanSave;
    anox_ge.ClientChooseSlot      = Anox_ClientChooseSlot;
    anox_ge.ClientConnect         = Anox_ClientConnect;
    anox_ge.ClientBegin           = Anox_ClientBegin;
    anox_ge.ClientUserinfoChanged = Anox_ClientUserinfoChanged;
    anox_ge.ClientDisconnect      = Anox_ClientDisconnect;
    anox_ge.ClientCommand         = Anox_ClientCommand;
    anox_ge.ClientThink           = Anox_ClientThink;
    anox_ge.RunFrame              = Anox_RunFrame;
    anox_ge.PrepFrame             = Anox_PrepFrame;
    anox_ge.ServerCommand         = Anox_ServerCommand;
    anox_ge.Pmove                 = Anox_Pmove;
    anox_ge.Entity_IsVisibleToPlayer = Anox_Entity_IsVisibleToPlayer;
    anox_ge.GetShadowLightData    = Anox_GetShadowLightData;

    return &anox_ge;
}
