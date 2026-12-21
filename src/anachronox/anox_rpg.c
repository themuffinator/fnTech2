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

#define JSMN_HEADER
#include "common/jsmn.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const anox_mystech_names[4] = {
    "Heal Aura",
    "Firebolt",
    "Cryo Shard",
    "Ion Surge"
};

static const int anox_mystech_costs[4] = { 12, 10, 14, 18 };

void Anox_InitDefaultParty(anox_client_t *cl)
{
    if (!cl)
        return;

    /* Seed canonical 3-member Anachronox party (Boots, PAL-18, Stiletto),
     * reading real base stats from objects/playerparty.gdb when available. */
    static const struct {
        anox_char_id_t id;
        const char *name;
        const char *short_name;
        const char *gdb_key;
        const char *model_path;
        int hp, nrg, atk, def;
    } defaults[ANOX_PARTY_SLOTS] = {
        { ANOX_CHAR_BOOTS,    "Sylvester 'Boots' Bucelli", "Boots",    "boots",    "models/newface/boots/boots.mda",       120, 45, 22, 14 },
        { ANOX_CHAR_PAL,      "PAL-18",                    "PAL-18",   "pal",      "models/pal/pal.mda",                   110, 60, 18, 16 },
        { ANOX_CHAR_STILETTO, "Stiletto Anyway",           "Stiletto", "stiletto", "models/newface/stiletto/stiletto.mda", 105, 50, 26, 12 }
    };

    for (int i = 0; i < ANOX_PARTY_SLOTS; i++) {
        anox_party_member_t *m = &cl->party[i];
        memset(m, 0, sizeof(*m));
        m->id = defaults[i].id;
        Q_strlcpy(m->name, defaults[i].name, sizeof(m->name));
        Q_strlcpy(m->short_name, defaults[i].short_name, sizeof(m->short_name));
        Q_strlcpy(m->model_path, defaults[i].model_path, sizeof(m->model_path));

        const anox_gdb_object_t *rec = Anox_FindGdbByName(&anox_level.gdb_table, defaults[i].gdb_key);
        m->max_hp  = (rec && rec->maxhp > 20) ? rec->maxhp : defaults[i].hp;
        m->hp      = m->max_hp;
        m->max_nrg = (rec && rec->maxenergy > 10) ? rec->maxenergy : defaults[i].nrg;
        m->nrg     = m->max_nrg;
        m->atk     = defaults[i].atk;
        m->def     = defaults[i].def;
        m->level   = 1;
        m->xp      = 0;
    }

    cl->leader_idx = 0;
    cl->money = 250;
    cl->potions = 3;
    cl->mystech_idx = 1; /* Firebolt */
    cl->shield_ticks = 0;
    cl->camera_mode = 0;
    cl->fatstat_open = false;
    cl->dialogue_open = false;
    cl->companion_ents[0] = 0;
    cl->companion_ents[1] = 0;
    cl->companion_model_missing[0] = false;
    cl->companion_model_missing[1] = false;
}

static void anox_wrap_two_lines(const char *text, char *line1, size_t sz1, char *line2, size_t sz2)
{
    line1[0] = '\0';
    line2[0] = '\0';
    if (!text || !*text)
        return;

    const size_t max_col = 52;
    size_t len = strlen(text);
    if (len <= max_col) {
        Q_strlcpy(line1, text, sz1);
        return;
    }

    size_t split = max_col;
    while (split > 24 && text[split] != ' ')
        split--;
    if (text[split] != ' ')
        split = max_col;

    size_t c1 = min(split, sz1 - 1);
    memcpy(line1, text, c1);
    line1[c1] = '\0';

    const char *rest = text + split;
    while (*rest == ' ')
        rest++;
    Q_strlcpy(line2, rest, sz2);
}

void Anox_OpenDialogue(anox_client_t *cl, const char *speaker, const char *text, float duration)
{
    if (!cl)
        return;
    Q_strlcpy(cl->dlg_speaker, speaker ? speaker : "Fatima", sizeof(cl->dlg_speaker));
    anox_wrap_two_lines(text ? text : "", cl->dlg_line1, sizeof(cl->dlg_line1),
                        cl->dlg_line2, sizeof(cl->dlg_line2));
    cl->dialogue_open = true;
    cl->dialogue_until = anox_level.time + (duration > 0.0f ? duration : 7.0f);

    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_DLG_SPEAKER, cl->dlg_speaker);
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_DLG_LINE1, cl->dlg_line1);
    anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_DLG_LINE2, cl->dlg_line2);
}

static void anox_award_xp_and_loot(anox_edict_t *player, int xp, int money)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;

    cl->money += money;
    for (int i = 0; i < ANOX_PARTY_SLOTS; i++) {
        anox_party_member_t *m = &cl->party[i];
        if (m->level < 1)
            m->level = 1;
        m->xp += xp;
        while (m->level < 99 && m->xp >= 200 * m->level) {
            m->xp -= 200 * m->level;
            m->level++;
            m->max_hp += 18;
            m->max_nrg += 8;
            m->hp = m->max_hp;
            m->nrg = m->max_nrg;
            m->atk += 4;
            m->def += 3;
            anox_gi.Client_Print(&player->base, PRINT_HIGH,
                                 va("%s reached Level %d!\n", m->short_name, m->level));
        }
    }
}

void Anox_SyncPartyCompanions(anox_edict_t *player, float dt)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl || !cl->in_game)
        return;

    /* On black.bsp title showcase, omit party companions so the Anachronox logo stays center stage. */
    if (!Q_stricmp(anox_level.mapname, "black"))
        return;

    vec3_t fwd, right;
    vec3_t flat_ang = { 0.0f, cl->view_angles[YAW], 0.0f };
    AngleVectors(flat_ang, fwd, right, NULL);

    int slot_idx = 0;
    for (int p = 0; p < ANOX_PARTY_SLOTS && slot_idx < 2; p++) {
        if (p == cl->leader_idx)
            continue;

        const anox_party_member_t *member = &cl->party[p];
        int ent_num = cl->companion_ents[slot_idx];
        anox_edict_t *comp = NULL;

        if (ent_num > anox_maxclients && ent_num < (int)anox_ge.num_edicts &&
            anox_edicts[ent_num].base.inuse &&
            anox_edicts[ent_num].kind == ANOX_ENT_COMPANION) {
            comp = &anox_edicts[ent_num];
        } else if (!cl->companion_model_missing[slot_idx]) {
            if (FS_FileExists(member->model_path)) {
                int midx = anox_gi.modelindex(member->model_path);
                if (midx > 0) {
                    comp = Anox_SpawnEdict();
                    if (comp) {
                        comp->kind = ANOX_ENT_COMPANION;
                        Q_strlcpy(comp->classname, "anox_companion", sizeof(comp->classname));
                        Q_strlcpy(comp->display_name, member->name, sizeof(comp->display_name));
                        Q_strlcpy(comp->model_path, member->model_path, sizeof(comp->model_path));
                        comp->base.s.modelindex = midx;
                        comp->base.solid = SOLID_NOT;
                        VectorSet(comp->base.mins, -14.0f, -14.0f, 0.0f);
                        VectorSet(comp->base.maxs, 14.0f, 14.0f, 64.0f);

                        /* Place beside/slightly ahead-side initially so companions are immediately visible */
                        float side = (slot_idx == 0) ? -52.0f : 52.0f;
                        VectorMA(player->base.s.origin, -48.0f, fwd, comp->base.s.origin);
                        VectorMA(comp->base.s.origin, side, right, comp->base.s.origin);
                        comp->base.s.origin[2] -= 24.0f;
                        comp->base.s.angles[YAW] = cl->view_angles[YAW];

                        /* Scan animation ranges from basemodel */
                        void *raw = NULL;
                        int len = FS_LoadFile(member->model_path, &raw);
                        if (len > 4 && raw) {
                            anox_mda_desc_t desc;
                            if (Anox_ParseMDA((const char *)raw, (size_t)len, &desc) && desc.basemodel[0]) {
                                void *mraw = NULL;
                                int mlen = FS_LoadFile(desc.basemodel, &mraw);
                                if (mlen > 0 && mraw) {
                                    Anox_ScanMD2AnimRanges(mraw, (size_t)mlen, &comp->anim);
                                    FS_FreeFile(mraw);
                                }
                            }
                            FS_FreeFile(raw);
                        }
                        cl->companion_ents[slot_idx] = comp->base.s.number;
                        anox_gi.linkentity(&comp->base);
                    }
                } else {
                    cl->companion_model_missing[slot_idx] = true;
                }
            } else {
                cl->companion_model_missing[slot_idx] = true;
            }
        }

        if (comp) {
            /* Update companion model if party leader switched */
            if (Q_stricmp(comp->model_path, member->model_path) != 0 && FS_FileExists(member->model_path)) {
                int midx = anox_gi.modelindex(member->model_path);
                if (midx > 0) {
                    comp->base.s.modelindex = midx;
                    Q_strlcpy(comp->model_path, member->model_path, sizeof(comp->model_path));
                    Q_strlcpy(comp->display_name, member->name, sizeof(comp->display_name));
                    memset(&comp->anim, 0, sizeof(comp->anim));
                    void *raw = NULL;
                    int len = FS_LoadFile(member->model_path, &raw);
                    if (len > 4 && raw) {
                        anox_mda_desc_t desc;
                        if (Anox_ParseMDA((const char *)raw, (size_t)len, &desc) && desc.basemodel[0]) {
                            void *mraw = NULL;
                            int mlen = FS_LoadFile(desc.basemodel, &mraw);
                            if (mlen > 0 && mraw) {
                                Anox_ScanMD2AnimRanges(mraw, (size_t)mlen, &comp->anim);
                                FS_FreeFile(mraw);
                            }
                        }
                        FS_FreeFile(raw);
                    }
                    comp->base.s.frame = (comp->anim.idle_count > 0) ? comp->anim.idle_first : 0;
                }
            }

            /* Smooth follow behind left/right shoulder */
            float side = (slot_idx == 0) ? -56.0f : 56.0f;
            vec3_t goal;
            VectorMA(player->base.s.origin, -64.0f, fwd, goal);
            VectorMA(goal, side, right, goal);
            goal[2] = player->base.s.origin[2] - 24.0f;

            /* Drop to ground via short trace */
            vec3_t trace_start = { goal[0], goal[1], goal[2] + 48.0f };
            vec3_t trace_end   = { goal[0], goal[1], goal[2] - 96.0f };
            trace_t tr = anox_gi.trace(trace_start, vec3_origin, vec3_origin, trace_end,
                                       &player->base, MASK_SOLID);
            if (!tr.startsolid && tr.fraction < 1.0f)
                goal[2] = tr.endpos[2];

            vec3_t delta;
            VectorSubtract(goal, comp->base.s.origin, delta);
            float dist = VectorLength(delta);
            bool moving = false;

            if (dist > 360.0f) {
                VectorCopy(goal, comp->base.s.origin);
            } else if (dist > 14.0f) {
                float speed = min(dist, 220.0f * dt);
                VectorScale(delta, speed / dist, delta);
                VectorAdd(comp->base.s.origin, delta, comp->base.s.origin);
                comp->base.s.angles[YAW] = atan2f(delta[1], delta[0]) * (180.0f / M_PIf);
                moving = true;
            } else {
                comp->base.s.angles[YAW] = cl->view_angles[YAW];
            }

            int first = moving ? comp->anim.walk_first : comp->anim.idle_first;
            int count = moving ? comp->anim.walk_count : comp->anim.idle_count;
            if (count > 1) {
                comp->anim_accum += dt * (moving ? 12.0f : 7.0f);
                comp->base.s.frame = first + (((int)comp->anim_accum) % count);
            } else {
                comp->base.s.frame = first;
            }
            anox_gi.linkentity(&comp->base);
        }

        slot_idx++;
    }
}

static int anox_find_best_interactable(anox_edict_t *player, anox_interact_kind_t *out_kind)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (out_kind) *out_kind = ANOX_INTERACT_NONE;
    if (!cl) return 0;

    vec3_t fwd;
    AngleVectors(cl->view_angles, fwd, NULL, NULL);

    int best_idx = 0;
    float best_score = 1e9f;
    anox_interact_kind_t best_kind = ANOX_INTERACT_NONE;

    for (uint32_t i = (uint32_t)anox_maxclients + 1u; i < anox_ge.num_edicts; i++) {
        anox_edict_t *e = &anox_edicts[i];
        if (!e->base.inuse)
            continue;

        anox_interact_kind_t kind = ANOX_INTERACT_NONE;
        float max_dist = 150.0f;

        if (e->kind == ANOX_ENT_NPC) {
            kind = ANOX_INTERACT_TALK;
            max_dist = 160.0f;
        } else if (e->kind == ANOX_ENT_MONSTER && e->hp > 0) {
            kind = ANOX_INTERACT_BATTLE;
            max_dist = 280.0f;
        } else if (e->kind == ANOX_ENT_CHEST && !e->interacted) {
            kind = ANOX_INTERACT_OPEN;
            max_dist = 130.0f;
        } else if (e->kind == ANOX_ENT_DOOR) {
            kind = ANOX_INTERACT_OPEN;
            max_dist = 140.0f;
        } else if (e->kind == ANOX_ENT_PICKUP && !e->interacted) {
            kind = ANOX_INTERACT_PICKUP;
            max_dist = 120.0f;
        } else {
            continue;
        }

        vec3_t center;
        if (e->base.solid == SOLID_BSP) {
            VectorAdd(e->base.absmin, e->base.absmax, center);
            VectorScale(center, 0.5f, center);
        } else {
            VectorCopy(e->base.s.origin, center);
            center[2] += 32.0f;
        }

        vec3_t to_e;
        VectorSubtract(center, player->base.s.origin, to_e);
        float dist = VectorLength(to_e);
        if (dist > max_dist || dist < 1.0f)
            continue;

        VectorScale(to_e, 1.0f / dist, to_e);
        float dot = DotProduct(fwd, to_e);
        if (dot < 0.25f && dist > 80.0f)
            continue;

        float score = dist * (1.4f - 0.5f * max(0.0f, dot));
        if (score < best_score) {
            best_score = score;
            best_idx = (int)i;
            best_kind = kind;
        }
    }

    if (out_kind) *out_kind = best_kind;
    return best_idx;
}

void Anox_UpdateClientHudState(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;

    if (cl->dialogue_open && anox_level.time >= cl->dialogue_until) {
        cl->dialogue_open = false;
    }

    /* Update nearby interactable target & prompt string */
    anox_interact_kind_t ikind = ANOX_INTERACT_NONE;
    int target = anox_find_best_interactable(player, &ikind);
    cl->interact_ent = target;

    char prompt[128] = "";
    if (target > 0) {
        const anox_edict_t *te = &anox_edicts[target];
        if (ikind == ANOX_INTERACT_TALK)
            Q_snprintf(prompt, sizeof(prompt), "[SPACE] Talk: %s", te->display_name);
        else if (ikind == ANOX_INTERACT_BATTLE)
            Q_snprintf(prompt, sizeof(prompt), "[SPACE / LMB] Battle: %s (%d HP)", te->display_name, te->hp);
        else if (ikind == ANOX_INTERACT_OPEN)
            Q_snprintf(prompt, sizeof(prompt), "[SPACE] Open: %s", te->display_name);
        else if (ikind == ANOX_INTERACT_PICKUP)
            Q_snprintf(prompt, sizeof(prompt), "[SPACE] Take: %s", te->display_name);
    }
    if (strcmp(anox_gi.get_configstring(CS_GENERAL_EX + ANOX_CS_PROMPT), prompt) != 0)
        anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_PROMPT, prompt);

    /* Validate active combat target */
    anox_edict_t *enemy = NULL;
    if (cl->combat_ent > anox_maxclients && cl->combat_ent < (int)anox_ge.num_edicts) {
        anox_edict_t *ce = &anox_edicts[cl->combat_ent];
        if (ce->base.inuse && ce->kind == ANOX_ENT_MONSTER && ce->hp > 0 &&
            Distance(player->base.s.origin, ce->base.s.origin) < 640.0f) {
            enemy = ce;
        } else {
            cl->combat_ent = 0;
        }
    }
    if (!enemy && target > 0 && ikind == ANOX_INTERACT_BATTLE) {
        enemy = &anox_edicts[target];
    }

    const char *ename = enemy ? enemy->display_name : "";
    if (strcmp(anox_gi.get_configstring(CS_GENERAL_EX + ANOX_CS_ENEMY_NAME), ename) != 0)
        anox_gi.configstring(CS_GENERAL_EX + ANOX_CS_ENEMY_NAME, ename);

    /* Switch seamlessly between level soundtrack and battle music during active combat */
    if (anox_level.battle_music[0]) {
        bool in_battle = (cl->combat_ent != 0 && enemy != NULL);
        if (in_battle && !anox_level.battle_music_active) {
            anox_level.battle_music_active = true;
            anox_gi.configstring(CS_CDTRACK, anox_level.battle_music);
        } else if (!in_battle && anox_level.battle_music_active) {
            anox_level.battle_music_active = false;
            anox_gi.configstring(CS_CDTRACK, anox_level.music_track);
        }
    }

    /* Pack player_state_t::stats[] */
    player_state_t *ps = &cl->base.ps;
    ps->stats[ANOX_STAT_LEADER_ID]       = (short)cl->party[cl->leader_idx].id;
    ps->stats[ANOX_STAT_PARTY_COUNT]     = ANOX_PARTY_SLOTS;

    for (int i = 0; i < ANOX_PARTY_SLOTS; i++) {
        int base = ANOX_STAT_P0_ID + i * 6;
        ps->stats[base + 0] = (short)cl->party[i].id;
        ps->stats[base + 1] = (short)cl->party[i].hp;
        ps->stats[base + 2] = (short)cl->party[i].max_hp;
        ps->stats[base + 3] = (short)cl->party[i].nrg;
        ps->stats[base + 4] = (short)cl->party[i].max_nrg;
        ps->stats[base + 5] = (short)cl->party[i].level;
    }

    ps->stats[ANOX_STAT_MONEY]           = (short)min(cl->money, 32767);
    ps->stats[ANOX_STAT_XP]              = (short)min(cl->party[cl->leader_idx].xp, 32767);
    ps->stats[ANOX_STAT_MYSTECH]         = (short)cl->mystech_idx;
    ps->stats[ANOX_STAT_IN_COMBAT]       = enemy ? 1 : 0;
    ps->stats[ANOX_STAT_ENEMY_HP]        = enemy ? (short)enemy->hp : 0;
    ps->stats[ANOX_STAT_ENEMY_MAXHP]     = enemy ? (short)enemy->max_hp : 0;
    ps->stats[ANOX_STAT_DIALOGUE_ACTIVE] = cl->dialogue_open ? 1 : 0;
    ps->stats[ANOX_STAT_FATSTAT_OPEN]    = cl->fatstat_open ? 1 : 0;
    ps->stats[ANOX_STAT_POTIONS]         = (short)min(cl->potions, 99);
    ps->stats[ANOX_STAT_SHIELD]          = (short)min(cl->shield_ticks, 999);
    ps->stats[ANOX_STAT_CAMERA_MODE]     = (short)cl->camera_mode;
    ps->stats[ANOX_STAT_INTERACT_KIND]   = (short)ikind;
}

static void anox_send_te_magic(int subcode, const vec3_t pos, const vec3_t dir)
{
    vec3_t ndir = { 0.0f, 0.0f, 1.0f };
    if (dir && VectorLength(dir) > 0.01f) {
        VectorCopy(dir, ndir);
        VectorNormalize(ndir);
    }
    anox_gi.WriteByte(svc_temp_entity);
    anox_gi.WriteByte(TE_SPLASH);
    anox_gi.WriteByte(subcode);
    anox_gi.WritePosition(pos);
    anox_gi.WriteDir(ndir);
    anox_gi.WriteByte(ANOX_TE_SPLASH_MAGIC);
    anox_gi.multicast(pos, MULTICAST_PVS, false);
}

static void anox_send_te_pos(int te, const vec3_t pos)
{
    anox_gi.WriteByte(svc_temp_entity);
    anox_gi.WriteByte(te);
    anox_gi.WritePosition(pos);
    anox_gi.multicast(pos, MULTICAST_PVS, false);
}

static void anox_send_te_pos_dir(int te, const vec3_t pos, const vec3_t dir)
{
    vec3_t ndir = { 0.0f, 0.0f, 1.0f };
    if (dir && VectorLength(dir) > 0.01f) {
        VectorCopy(dir, ndir);
        VectorNormalize(ndir);
    }
    anox_gi.WriteByte(svc_temp_entity);
    anox_gi.WriteByte(te);
    anox_gi.WritePosition(pos);
    anox_gi.WriteDir(ndir);
    anox_gi.multicast(pos, MULTICAST_PVS, false);
}

static void anox_send_te_beam(const vec3_t start, const vec3_t end)
{
    anox_gi.WriteByte(svc_temp_entity);
    anox_gi.WriteByte(TE_DEBUGTRAIL);
    anox_gi.WritePosition(start);
    anox_gi.WritePosition(end);
    anox_gi.multicast(start, MULTICAST_PHS, false);
}

static void anox_damage_monster(anox_edict_t *player, anox_edict_t *enemy, int dmg,
                                const char *verb, int shell_rf)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl || !enemy || enemy->hp <= 0)
        return;

    cl->combat_ent = enemy->base.s.number;
    enemy->hp = max(0, enemy->hp - dmg);
    enemy->hurt_flash = 0.25f;
    enemy->base.s.effects |= EF_COLOR_SHELL;
    enemy->base.s.renderfx = (renderfx_t)((enemy->base.s.renderfx & ~(RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE)) |
                                          (shell_rf ? shell_rf : RF_SHELL_RED));

    if (anox_level.sound_hit > 0)
        anox_gi.sound(&enemy->base, CHAN_BODY, anox_level.sound_hit, 0.9f, ATTN_NORM, 0.0f);

    anox_gi.Client_Print(&player->base, PRINT_HIGH,
                         va("%s uses %s on %s for %d damage! (%d/%d HP)\n",
                            cl->party[cl->leader_idx].short_name, verb,
                            enemy->display_name, dmg, enemy->hp, enemy->max_hp));

    if (enemy->hp <= 0) {
        /* Stylized non-gory holographic dissolve on enemy defeat */
        vec3_t fxpos;
        VectorCopy(enemy->base.s.origin, fxpos);
        fxpos[2] += 28.0f;
        anox_send_te_pos(TE_TELEPORT_EFFECT, fxpos);
        cl->combat_ent = 0;
        cl->defeated_count++;
        anox_award_xp_and_loot(player, enemy->xp_reward, enemy->money_reward);
        Anox_OpenDialogue(cl, "Battle Victory!",
                          va("Defeated %s! Gained %d XP and $%d.",
                             enemy->display_name, enemy->xp_reward, enemy->money_reward),
                          5.0f);
        Anox_FreeEdict(enemy);
    }
}

void Anox_ClientInteract(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;

    if (cl->dialogue_open) {
        cl->dialogue_open = false;
        return;
    }

    anox_interact_kind_t ikind = ANOX_INTERACT_NONE;
    int target = anox_find_best_interactable(player, &ikind);
    if (target <= 0)
        return;

    anox_edict_t *ent = &anox_edicts[target];
    if (ent->kind == ANOX_ENT_DOOR) {
        ent->door_open = !ent->door_open;
        int snd = ent->door_open ? ent->sound_open : ent->sound_close;
        if (snd > 0)
            anox_gi.sound(&ent->base, CHAN_AUTO, snd, 0.9f, ATTN_NORM, 0.0f);
        anox_gi.Client_Print(&player->base, PRINT_HIGH,
                             ent->door_open ? "Door opened.\n" : "Door closed.\n");
    } else if (ent->kind == ANOX_ENT_CHEST || ent->kind == ANOX_ENT_PICKUP) {
        ent->interacted = true;
        cl->opened_count++;
        cl->money += ent->money_reward;
        cl->potions++;
        if (anox_level.sound_pickup > 0)
            anox_gi.sound(&player->base, CHAN_ITEM, anox_level.sound_pickup, 0.9f, ATTN_NONE, 0.0f);
        anox_send_te_magic(ANOX_TE_SPLASH_CHIME, ent->base.s.origin, NULL);
        Anox_OpenDialogue(cl, ent->display_name,
                          va("Found $%d and a Heal Booster inside %s!",
                             ent->money_reward, ent->display_name),
                          5.0f);
        if (ent->kind == ANOX_ENT_PICKUP)
            Anox_FreeEdict(ent);
    } else if (ent->kind == ANOX_ENT_NPC) {
        if (anox_level.sound_interact > 0)
            anox_gi.sound(&player->base, CHAN_VOICE, anox_level.sound_interact, 0.8f, ATTN_NONE, 0.0f);
        const anox_ape_dialogue_t *dlg = NULL;
        if (ent->has_seq_id)
            dlg = Anox_FindApeDialogue(&anox_level.ape_data, ent->seq_id);
        if (!dlg && anox_level.ape_data.num_dialogues > 0) {
            size_t idx = ((size_t)ent->base.s.number + (size_t)anox_level.framenum) % anox_level.ape_data.num_dialogues;
            dlg = &anox_level.ape_data.dialogues[idx];
        }
        const char *line = (dlg && dlg->text[0]) ? dlg->text
            : "Stay sharp out there, Boots. MysTech readings across Sunder have been spiking all week.";
        Anox_OpenDialogue(cl, ent->display_name, line, 8.0f);
        anox_gi.Client_Print(&player->base, PRINT_CHAT, va("%s: %s\n", ent->display_name, line));
    } else if (ent->kind == ANOX_ENT_MONSTER) {
        Anox_ClientAttack(player);
    }
}

void Anox_ClientAttack(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl || cl->attack_cd > 0.0f)
        return;

    cl->attack_cd = 0.45f;
    anox_edict_t *target = NULL;
    if (cl->combat_ent > anox_maxclients && cl->combat_ent < (int)anox_ge.num_edicts &&
        anox_edicts[cl->combat_ent].base.inuse && anox_edicts[cl->combat_ent].hp > 0 &&
        Distance(player->base.s.origin, anox_edicts[cl->combat_ent].base.s.origin) < 360.0f) {
        target = &anox_edicts[cl->combat_ent];
    } else {
        anox_interact_kind_t ik = ANOX_INTERACT_NONE;
        int idx = anox_find_best_interactable(player, &ik);
        if (idx > 0 && ik == ANOX_INTERACT_BATTLE)
            target = &anox_edicts[idx];
    }

    if (!target) {
        /* If facing a talkable NPC or chest/door, interact smoothly */
        anox_interact_kind_t ik = ANOX_INTERACT_NONE;
        int idx = anox_find_best_interactable(player, &ik);
        if (idx > 0 && ik != ANOX_INTERACT_NONE) {
            Anox_ClientInteract(player);
        }
        return;
    }

    const anox_party_member_t *ldr = &cl->party[cl->leader_idx];
    int dmg = ldr->atk + ldr->level * 4;
    const char *weapon = (ldr->id == ANOX_CHAR_BOOTS) ? "Pistol Shot" :
                         (ldr->id == ANOX_CHAR_PAL)   ? "Arc Zap" : "Twin Daggers";
    vec3_t src, dst, to_t;
    VectorCopy(player->base.s.origin, src);
    src[2] += 26.0f;
    VectorCopy(target->base.s.origin, dst);
    dst[2] += 28.0f;
    VectorSubtract(src, dst, to_t);
    VectorNormalize(to_t);

    int shell_rf = RF_SHELL_RED;
    if (ldr->id == ANOX_CHAR_BOOTS) {
        anox_gi.WriteByte(svc_muzzleflash);
        anox_gi.WriteShort(player->base.s.number);
        anox_gi.WriteByte(MZ_BLASTER);
        anox_gi.multicast(player->base.s.origin, MULTICAST_PVS, false);
        anox_send_te_pos_dir(TE_BLASTER, dst, to_t);
    } else if (ldr->id == ANOX_CHAR_PAL) {
        anox_send_te_beam(src, dst);
        anox_send_te_pos_dir(TE_ELECTRIC_SPARKS, dst, to_t);
        shell_rf = RF_SHELL_BLUE;
    } else {
        anox_send_te_pos_dir(TE_SPARKS, dst, to_t);
        shell_rf = RF_SHELL_GREEN;
    }
    anox_damage_monster(player, target, dmg, weapon, shell_rf);
}

void Anox_ClientCastMysTech(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;

    anox_party_member_t *ldr = &cl->party[cl->leader_idx];
    int m = cl->mystech_idx & 3;
    int cost = anox_mystech_costs[m];
    if (ldr->nrg < cost) {
        anox_gi.Client_Print(&player->base, PRINT_HIGH,
                             va("Not enough NRG for %s (need %d, have %d).\n",
                                anox_mystech_names[m], cost, ldr->nrg));
        return;
    }

    if (m == 0) {
        /* Heal Aura restores full party HP + brief shield */
        ldr->nrg -= cost;
        cl->shield_ticks = 80;
        for (int i = 0; i < ANOX_PARTY_SLOTS; i++)
            cl->party[i].hp = min(cl->party[i].max_hp, cl->party[i].hp + 50);
        if (anox_level.sound_mystech > 0)
            anox_gi.sound(&player->base, CHAN_ITEM, anox_level.sound_mystech, 0.9f, ATTN_NONE, 0.0f);
        anox_send_te_magic(ANOX_TE_SPLASH_HEAL, player->base.s.origin, NULL);
        anox_gi.Client_Print(&player->base, PRINT_HIGH, "MysTech Heal Aura restored party HP and raised Shield!\n");
        return;
    }

    anox_edict_t *target = NULL;
    if (cl->combat_ent > anox_maxclients && cl->combat_ent < (int)anox_ge.num_edicts &&
        anox_edicts[cl->combat_ent].base.inuse && anox_edicts[cl->combat_ent].hp > 0) {
        target = &anox_edicts[cl->combat_ent];
    } else {
        anox_interact_kind_t ik = ANOX_INTERACT_NONE;
        int idx = anox_find_best_interactable(player, &ik);
        if (idx > 0 && ik == ANOX_INTERACT_BATTLE)
            target = &anox_edicts[idx];
    }

    if (!target) {
        anox_gi.Client_Print(&player->base, PRINT_HIGH,
                             va("No enemy in range for MysTech %s.\n", anox_mystech_names[m]));
        return;
    }

    ldr->nrg -= cost;
    int dmg = 34 + m * 10 + ldr->level * 6;
    if (anox_level.sound_mystech > 0)
        anox_gi.sound(&player->base, CHAN_WEAPON, anox_level.sound_mystech, 0.9f, ATTN_NORM, 0.0f);

    vec3_t src, dst;
    VectorCopy(player->base.s.origin, src);
    src[2] += 26.0f;
    VectorCopy(target->base.s.origin, dst);
    dst[2] += 28.0f;

    int shell_rf = RF_SHELL_RED;
    if (m == 1) {
        /* Firebolt: incandescent cyberpunk fire blast */
        anox_send_te_magic(ANOX_TE_SPLASH_FIREBOLT, dst, NULL);
        shell_rf = RF_SHELL_RED;
    } else if (m == 2) {
        /* Cryo Shard: crystalline arcane frost burst */
        anox_send_te_magic(ANOX_TE_SPLASH_CRYO, dst, NULL);
        shell_rf = RF_SHELL_BLUE;
    } else {
        /* Ion Surge: high-voltage cyan beam + plasma arc */
        anox_send_te_beam(src, dst);
        anox_send_te_magic(ANOX_TE_SPLASH_ION, dst, NULL);
        shell_rf = RF_SHELL_BLUE | RF_SHELL_GREEN;
    }
    anox_damage_monster(player, target, dmg, anox_mystech_names[m], shell_rf);
}

void Anox_ClientUsePotion(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;
    if (cl->potions <= 0) {
        anox_gi.Client_Print(&player->base, PRINT_HIGH, "No Heal Boosters remaining.\n");
        return;
    }
    cl->potions--;
    for (int i = 0; i < ANOX_PARTY_SLOTS; i++) {
        cl->party[i].hp = cl->party[i].max_hp;
        cl->party[i].nrg = cl->party[i].max_nrg;
    }
    if (anox_level.sound_pickup > 0)
        anox_gi.sound(&player->base, CHAN_ITEM, anox_level.sound_pickup, 0.9f, ATTN_NONE, 0.0f);
    anox_send_te_magic(ANOX_TE_SPLASH_HEAL, player->base.s.origin, NULL);
    anox_gi.Client_Print(&player->base, PRINT_HIGH,
                         va("Used Heal Booster! Party fully restored (%d left).\n", cl->potions));
}

void Anox_ClientSwitchParty(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;
    cl->leader_idx = (cl->leader_idx + 1) % ANOX_PARTY_SLOTS;
    if (anox_level.sound_interact > 0)
        anox_gi.sound(&player->base, CHAN_AUTO, anox_level.sound_interact, 0.8f, ATTN_NONE, 0.0f);
    anox_gi.Client_Print(&player->base, PRINT_HIGH,
                         va("Party leader switched to %s.\n", cl->party[cl->leader_idx].name));
}

void Anox_ClientCycleMysTech(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;
    cl->mystech_idx = (cl->mystech_idx + 1) & 3;
    anox_gi.Client_Print(&player->base, PRINT_HIGH,
                         va("Active MysTech: %s (%d NRG).\n",
                            anox_mystech_names[cl->mystech_idx],
                            anox_mystech_costs[cl->mystech_idx]));
}

void Anox_ClientToggleFatStat(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;
    cl->fatstat_open = !cl->fatstat_open;
    if (cl->fatstat_open) {
        anox_gi.Client_Print(&player->base, PRINT_HIGH,
                             va("FatStat: Leader=%s | Money=$%d | Boosters=%d | MysTech=%s\n",
                                cl->party[cl->leader_idx].short_name, cl->money,
                                cl->potions, anox_mystech_names[cl->mystech_idx & 3]));
    }
}

void Anox_ClientToggleCamera(anox_edict_t *player)
{
    anox_client_t *cl = (anox_client_t *)player->base.client;
    if (!cl)
        return;
    cl->camera_mode = !cl->camera_mode;
    anox_gi.Client_Print(&player->base, PRINT_HIGH,
                         cl->camera_mode ? "Camera: Tactical Over-Shoulder View\n"
                                         : "Camera: First-Person Exploration View\n");
}

/* =========================================================================
 * Cross-Process JSON Savegame Serialization / Deserialization
 * ========================================================================= */

static bool json_tok_eq(const char *json, const jsmntok_t *tok, const char *s)
{
    size_t slen = strlen(s);
    return tok->type == JSMN_STRING &&
           (size_t)(tok->end - tok->start) == slen &&
           strncmp(json + tok->start, s, slen) == 0;
}

static int json_tok_int(const char *json, const jsmntok_t *tok, int fallback)
{
    if (!tok || (tok->type != JSMN_PRIMITIVE && tok->type != JSMN_STRING))
        return fallback;
    char buf[32];
    size_t len = min((size_t)(tok->end - tok->start), sizeof(buf) - 1);
    memcpy(buf, json + tok->start, len);
    buf[len] = '\0';
    return atoi(buf);
}

static float json_tok_float(const char *json, const jsmntok_t *tok, float fallback)
{
    if (!tok || (tok->type != JSMN_PRIMITIVE && tok->type != JSMN_STRING))
        return fallback;
    char buf[32];
    size_t len = min((size_t)(tok->end - tok->start), sizeof(buf) - 1);
    memcpy(buf, json + tok->start, len);
    buf[len] = '\0';
    return (float)atof(buf);
}

char *Anox_SerializeGameJson(bool autosave, size_t *out_size)
{
    (void)autosave;
    const anox_client_t *cl = (anox_maxclients >= 1) ? &anox_clients[0] : NULL;
    char buf[2048];
    int n = 0;

    if (cl) {
        n = Q_snprintf(buf, sizeof(buf),
            "{\"format\":\"fntech2_anachronox_game\",\"version\":1,"
            "\"leader\":%d,\"money\":%d,\"potions\":%d,\"mystech\":%d,"
            "\"defeated\":%d,\"opened\":%d,"
            "\"p0_hp\":%d,\"p0_maxhp\":%d,\"p0_nrg\":%d,\"p0_maxnrg\":%d,\"p0_lvl\":%d,\"p0_xp\":%d,\"p0_atk\":%d,\"p0_def\":%d,"
            "\"p1_hp\":%d,\"p1_maxhp\":%d,\"p1_nrg\":%d,\"p1_maxnrg\":%d,\"p1_lvl\":%d,\"p1_xp\":%d,\"p1_atk\":%d,\"p1_def\":%d,"
            "\"p2_hp\":%d,\"p2_maxhp\":%d,\"p2_nrg\":%d,\"p2_maxnrg\":%d,\"p2_lvl\":%d,\"p2_xp\":%d,\"p2_atk\":%d,\"p2_def\":%d}",
            cl->leader_idx, cl->money, cl->potions, cl->mystech_idx,
            cl->defeated_count, cl->opened_count,
            cl->party[0].hp, cl->party[0].max_hp, cl->party[0].nrg, cl->party[0].max_nrg, cl->party[0].level, cl->party[0].xp, cl->party[0].atk, cl->party[0].def,
            cl->party[1].hp, cl->party[1].max_hp, cl->party[1].nrg, cl->party[1].max_nrg, cl->party[1].level, cl->party[1].xp, cl->party[1].atk, cl->party[1].def,
            cl->party[2].hp, cl->party[2].max_hp, cl->party[2].nrg, cl->party[2].max_nrg, cl->party[2].level, cl->party[2].xp, cl->party[2].atk, cl->party[2].def);
    } else {
        n = Q_snprintf(buf, sizeof(buf), "{\"format\":\"fntech2_anachronox_game\",\"version\":1}");
    }

    size_t len = (n > 0 && (size_t)n < sizeof(buf)) ? (size_t)n : strlen(buf);
    char *out = (char *)anox_gi.TagMalloc(len + 1, ANOX_TAG_GAME);
    memcpy(out, buf, len + 1);
    if (out_size) *out_size = len;
    return out;
}

void Anox_DeserializeGameJson(const char *json)
{
    if (!json || !*json || anox_maxclients < 1)
        return;

    jsmn_parser p;
    jsmntok_t toks[128];
    jsmn_init(&p);
    int r = jsmn_parse(&p, json, strlen(json), toks, q_countof(toks));
    if (r < 1 || toks[0].type != JSMN_OBJECT)
        return;

    anox_client_t *cl = &anox_clients[0];
    Anox_InitDefaultParty(cl);

    for (int i = 1; i + 1 < r; i += 2) {
        const jsmntok_t *k = &toks[i];
        const jsmntok_t *v = &toks[i + 1];
        if (json_tok_eq(json, k, "leader"))         cl->leader_idx = Q_clip(json_tok_int(json, v, 0), 0, ANOX_PARTY_SLOTS - 1);
        else if (json_tok_eq(json, k, "money"))     cl->money = max(0, json_tok_int(json, v, 250));
        else if (json_tok_eq(json, k, "potions"))   cl->potions = max(0, json_tok_int(json, v, 3));
        else if (json_tok_eq(json, k, "mystech"))   cl->mystech_idx = json_tok_int(json, v, 1) & 3;
        else if (json_tok_eq(json, k, "defeated"))  cl->defeated_count = max(0, json_tok_int(json, v, 0));
        else if (json_tok_eq(json, k, "opened"))    cl->opened_count = max(0, json_tok_int(json, v, 0));
        else if (json_tok_eq(json, k, "p0_hp"))     cl->party[0].hp = max(1, json_tok_int(json, v, 120));
        else if (json_tok_eq(json, k, "p0_maxhp"))  cl->party[0].max_hp = max(1, json_tok_int(json, v, 120));
        else if (json_tok_eq(json, k, "p0_nrg"))    cl->party[0].nrg = max(0, json_tok_int(json, v, 45));
        else if (json_tok_eq(json, k, "p0_maxnrg")) cl->party[0].max_nrg = max(1, json_tok_int(json, v, 45));
        else if (json_tok_eq(json, k, "p0_lvl"))    cl->party[0].level = max(1, json_tok_int(json, v, 1));
        else if (json_tok_eq(json, k, "p0_xp"))     cl->party[0].xp = max(0, json_tok_int(json, v, 0));
        else if (json_tok_eq(json, k, "p0_atk"))    cl->party[0].atk = max(1, json_tok_int(json, v, cl->party[0].atk));
        else if (json_tok_eq(json, k, "p0_def"))    cl->party[0].def = max(0, json_tok_int(json, v, cl->party[0].def));
        else if (json_tok_eq(json, k, "p1_hp"))     cl->party[1].hp = max(1, json_tok_int(json, v, 110));
        else if (json_tok_eq(json, k, "p1_maxhp"))  cl->party[1].max_hp = max(1, json_tok_int(json, v, 110));
        else if (json_tok_eq(json, k, "p1_nrg"))    cl->party[1].nrg = max(0, json_tok_int(json, v, 60));
        else if (json_tok_eq(json, k, "p1_maxnrg")) cl->party[1].max_nrg = max(1, json_tok_int(json, v, 60));
        else if (json_tok_eq(json, k, "p1_lvl"))    cl->party[1].level = max(1, json_tok_int(json, v, 1));
        else if (json_tok_eq(json, k, "p1_xp"))     cl->party[1].xp = max(0, json_tok_int(json, v, 0));
        else if (json_tok_eq(json, k, "p1_atk"))    cl->party[1].atk = max(1, json_tok_int(json, v, cl->party[1].atk));
        else if (json_tok_eq(json, k, "p1_def"))    cl->party[1].def = max(0, json_tok_int(json, v, cl->party[1].def));
        else if (json_tok_eq(json, k, "p2_hp"))     cl->party[2].hp = max(1, json_tok_int(json, v, 105));
        else if (json_tok_eq(json, k, "p2_maxhp"))  cl->party[2].max_hp = max(1, json_tok_int(json, v, 105));
        else if (json_tok_eq(json, k, "p2_nrg"))    cl->party[2].nrg = max(0, json_tok_int(json, v, 50));
        else if (json_tok_eq(json, k, "p2_maxnrg")) cl->party[2].max_nrg = max(1, json_tok_int(json, v, 50));
        else if (json_tok_eq(json, k, "p2_lvl"))    cl->party[2].level = max(1, json_tok_int(json, v, 1));
        else if (json_tok_eq(json, k, "p2_xp"))     cl->party[2].xp = max(0, json_tok_int(json, v, 0));
        else if (json_tok_eq(json, k, "p2_atk"))    cl->party[2].atk = max(1, json_tok_int(json, v, cl->party[2].atk));
        else if (json_tok_eq(json, k, "p2_def"))    cl->party[2].def = max(0, json_tok_int(json, v, cl->party[2].def));
    }
}

char *Anox_SerializeLevelJson(bool transition, size_t *out_size)
{
    (void)transition;
    const anox_edict_t *p = (anox_maxclients >= 1) ? &anox_edicts[1] : NULL;
    const anox_client_t *cl = (p && p->base.client) ? (const anox_client_t *)p->base.client : NULL;
    char buf[1024];
    int n = Q_snprintf(buf, sizeof(buf),
        "{\"format\":\"fntech2_anachronox_level\",\"version\":1,"
        "\"px\":%.3f,\"py\":%.3f,\"pz\":%.3f,"
        "\"pitch\":%.3f,\"yaw\":%.3f,\"roll\":%.3f,"
        "\"time\":%.3f}",
        p ? p->base.s.origin[0] : 0.0f,
        p ? p->base.s.origin[1] : 0.0f,
        p ? p->base.s.origin[2] : 0.0f,
        cl ? cl->view_angles[0] : 0.0f,
        cl ? cl->view_angles[1] : 0.0f,
        cl ? cl->view_angles[2] : 0.0f,
        anox_level.time);

    size_t len = (n > 0 && (size_t)n < sizeof(buf)) ? (size_t)n : strlen(buf);
    char *out = (char *)anox_gi.TagMalloc(len + 1, ANOX_TAG_LEVEL);
    memcpy(out, buf, len + 1);
    if (out_size) *out_size = len;
    return out;
}

void Anox_DeserializeLevelJson(const char *json)
{
    if (!json || !*json || anox_maxclients < 1)
        return;

    jsmn_parser p;
    jsmntok_t toks[64];
    jsmn_init(&p);
    int r = jsmn_parse(&p, json, strlen(json), toks, q_countof(toks));
    if (r < 1 || toks[0].type != JSMN_OBJECT)
        return;

    anox_client_t *cl = &anox_clients[0];
    vec3_t org = { 0, 0, 0 };
    vec3_t ang = { 0, 0, 0 };
    bool got_pos = false;

    for (int i = 1; i + 1 < r; i += 2) {
        const jsmntok_t *k = &toks[i];
        const jsmntok_t *v = &toks[i + 1];
        if (json_tok_eq(json, k, "px"))         { org[0] = json_tok_float(json, v, 0.0f); got_pos = true; }
        else if (json_tok_eq(json, k, "py"))    { org[1] = json_tok_float(json, v, 0.0f); }
        else if (json_tok_eq(json, k, "pz"))    { org[2] = json_tok_float(json, v, 0.0f); }
        else if (json_tok_eq(json, k, "pitch")) { ang[0] = json_tok_float(json, v, 0.0f); }
        else if (json_tok_eq(json, k, "yaw"))   { ang[1] = json_tok_float(json, v, 0.0f); }
        else if (json_tok_eq(json, k, "roll"))  { ang[2] = json_tok_float(json, v, 0.0f); }
        else if (json_tok_eq(json, k, "time"))  { anox_level.time = max(0.0f, json_tok_float(json, v, 0.0f)); }
    }

    if (got_pos) {
        VectorCopy(org, cl->saved_origin);
        VectorCopy(ang, cl->saved_angles);
        cl->has_saved_pos = true;
    }
}
