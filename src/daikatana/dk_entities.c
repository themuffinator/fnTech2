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

#include <math.h>
#include <stdlib.h>
#include <string.h>

dk_edict_t *DK_EdictAt(int index)
{
    if (!dk_game.edicts || index < 0 || index >= DK_MAX_EDICTS)
        return NULL;
    return &dk_game.edicts[index];
}

dk_edict_t *DK_SpawnEdict(void)
{
    if (!dk_game.edicts)
        return NULL;

    int start = dk_game.maxclients + 1;
    for (int i = start; i < DK_MAX_EDICTS; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (!ent->e.inuse) {
            memset(ent, 0, sizeof(*ent));
            ent->e.inuse = true;
            ent->e.s.number = i;
            ent->scale = 1.0f;
            if ((uint32_t)(i + 1) > dk_ge.num_edicts)
                dk_ge.num_edicts = (uint32_t)(i + 1);
            return ent;
        }
    }
    return NULL;
}

void DK_FreeEdict(dk_edict_t *ent)
{
    if (!ent)
        return;
    int idx = ent->e.s.number;
    if (idx <= dk_game.maxclients)
        return;
    dk_gi.unlinkentity(&ent->e);
    memset(ent, 0, sizeof(*ent));
    ent->e.s.number = idx;
}

static const char *DK_KvGet(const dk_kv_t *kvs, int count, const char *key)
{
    for (int i = 0; i < count; i++) {
        if (!Q_stricmp(kvs[i].key, key))
            return kvs[i].val;
    }
    return NULL;
}

static float DK_KvFloat(const dk_kv_t *kvs, int count, const char *key, float def_val)
{
    const char *v = DK_KvGet(kvs, count, key);
    return (v && *v) ? (float)atof(v) : def_val;
}

static int DK_KvInt(const dk_kv_t *kvs, int count, const char *key, int def_val)
{
    const char *v = DK_KvGet(kvs, count, key);
    return (v && *v) ? atoi(v) : def_val;
}

static void DK_KvVec3(const dk_kv_t *kvs, int count, const char *key, vec3_t out)
{
    VectorClear(out);
    const char *v = DK_KvGet(kvs, count, key);
    if (!v || !*v)
        return;
    sscanf(v, "%f %f %f", &out[0], &out[1], &out[2]);
}

static void DK_SetMoveDir(vec3_t angles, vec3_t movedir)
{
    if (angles[1] == -1.0f) {
        VectorSet(movedir, 0.0f, 0.0f, 1.0f);
    } else if (angles[1] == -2.0f) {
        VectorSet(movedir, 0.0f, 0.0f, -1.0f);
    } else {
        AngleVectors(angles, movedir, NULL, NULL);
    }
    VectorClear(angles);
}

static void DK_SetAnimSeq(dk_edict_t *ent, dk_seq_range_t r)
{
    ent->anim_start = r.start;
    ent->anim_end = r.end;
    if (ent->e.s.frame < r.start || ent->e.s.frame > r.end)
        ent->e.s.frame = r.start;
}

static void DK_StepAnim(dk_edict_t *ent, bool loop)
{
    if (ent->anim_end <= ent->anim_start)
        return;
    if (dk_level.time < ent->anim_next)
        return;
    ent->anim_next = dk_level.time + 0.1f;
    if (ent->e.s.frame < ent->anim_end) {
        ent->e.s.frame++;
    } else if (loop) {
        ent->e.s.frame = ent->anim_start;
    }
}

static bool DK_IsSafeMapName(const char *name)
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

static int dk_use_targets_depth;

void DK_UseTargets(dk_edict_t *ent, dk_edict_t *activator)
{
    if (!ent || !ent->target[0] || dk_use_targets_depth >= 16)
        return;

    dk_use_targets_depth++;
    for (uint32_t i = 1; i < dk_ge.num_edicts; i++) {
        dk_edict_t *t = &dk_game.edicts[i];
        if (!t->e.inuse || t == ent)
            continue;
        if (t->targetname[0] && !Q_stricmp(t->targetname, ent->target)) {
            if (t->use)
                t->use(t, ent, activator);
        }
    }
    dk_use_targets_depth--;
}

/* ---------- Damage & Explosions ---------- */

static bool DK_IsRoboticMonster(const char *classname)
{
    if (!classname || !classname[0])
        return false;
    return Q_stristr(classname, "robo") != NULL ||
           Q_stristr(classname, "cambot") != NULL ||
           Q_stristr(classname, "lasergat") != NULL ||
           Q_stristr(classname, "protopod") != NULL ||
           Q_stristr(classname, "ragemaster") != NULL ||
           Q_stristr(classname, "battleboar") != NULL ||
           Q_stristr(classname, "turret") != NULL ||
           Q_stristr(classname, "inmater") != NULL ||
           Q_stristr(classname, "sludge") != NULL;
}

static void DK_EmitHitBurst(const vec3_t pos, const vec3_t dir, bool robotic, bool heavy)
{
    vec3_t ndir;
    if (dir && VectorLength(dir) > 0.01f) {
        VectorScale(dir, -1.0f, ndir);
        VectorNormalize(ndir);
    } else {
        VectorSet(ndir, 0.0f, 0.0f, 1.0f);
    }
    dk_gi.WriteByte(svc_temp_entity);
    dk_gi.WriteByte(robotic ? TE_ELECTRIC_SPARKS : (heavy ? TE_MOREBLOOD : TE_BLOOD));
    dk_gi.WritePosition(pos);
    dk_gi.WriteDir(ndir);
    dk_gi.multicast(pos, MULTICAST_PVS, false);
}

void DK_Damage(dk_edict_t *targ, dk_edict_t *inflictor, dk_edict_t *attacker,
               const vec3_t dir, const vec3_t point, int dmg, float knockback)
{
    (void)inflictor;

    if (!targ || !targ->e.inuse || !targ->takedamage || dmg <= 0)
        return;

    vec3_t hit_pos;
    if (point)
        VectorCopy(point, hit_pos);
    else {
        VectorCopy(targ->e.s.origin, hit_pos);
        hit_pos[2] += 18.0f;
    }

    if (targ->kind == DK_ENT_PLAYER && targ->e.client) {
        dk_client_t *cl = (dk_client_t *)targ->e.client;
        if (cl->godmode || cl->dead)
            return;

        int save = 0;
        if (cl->armor > 0) {
            save = min(cl->armor, (dmg * 2) / 3);
            cl->armor -= save;
        }
        int take = max(1, dmg - save);
        cl->health -= take;
        targ->health = cl->health;
        cl->damage_alpha = min(1.0f, cl->damage_alpha + 0.35f);
        cl->base.ps.kick_angles[0] = -2.0f;

        if (dir && knockback > 0.0f)
            VectorMA(cl->base.ps.pmove.velocity, knockback, dir, cl->base.ps.pmove.velocity);

        if (cl->health <= 0) {
            DK_PlayerDie(targ, attacker, dmg);
        } else if (dk_level.time >= cl->pain_sound_time) {
            cl->pain_sound_time = dk_level.time + 0.6f;
            int snd = DK_SafeSoundIndex("global/m_puncha.wav");
            if (snd)
                dk_gi.sound(&targ->e, CHAN_VOICE, snd, 0.8f, ATTN_NORM, 0.0f);
        }
        return;
    }

    targ->health -= dmg;
    if (targ->kind == DK_ENT_MONSTER || targ->kind == DK_ENT_SIDEKICK) {
        bool robotic = (targ->kind == DK_ENT_MONSTER) && DK_IsRoboticMonster(targ->classname);
        DK_EmitHitBurst(hit_pos, dir, robotic, targ->health <= 0);
    }
    if (targ->kind == DK_ENT_MONSTER && attacker && attacker->kind == DK_ENT_PLAYER) {
        targ->enemy = attacker;
        if (targ->ai_state != DK_AI_DEAD && targ->health > 0) {
            targ->ai_state = DK_AI_PAIN;
            targ->ai_pain_until = dk_level.time + 0.35f;
            if (targ->seqs)
                DK_SetAnimSeq(targ, targ->seqs->hita);
        }
    }

    if (targ->health <= 0 && targ->die)
        targ->die(targ, attacker, dmg);
}

void DK_RadiusDamageAt(const vec3_t origin, dk_edict_t *inflictor, dk_edict_t *attacker,
                       float dmg, dk_edict_t *ignore, float radius)
{
    if (!origin || !inflictor || radius <= 0.0f || dmg <= 0.0f)
        return;

    for (uint32_t i = 1; i < dk_ge.num_edicts; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (!ent->e.inuse || !ent->takedamage || ent == ignore)
            continue;

        vec3_t center, delta;
        VectorAdd(ent->e.absmin, ent->e.absmax, center);
        VectorScale(center, 0.5f, center);
        VectorSubtract(center, origin, delta);
        float dist = VectorLength(delta);
        if (dist >= radius)
            continue;

        float points = dmg * (1.0f - dist / radius);
        if (ent == attacker)
            points *= 0.5f;
        if (points < 1.0f)
            continue;

        VectorNormalize(delta);
        DK_Damage(ent, inflictor, attacker, delta, center, (int)points, points * 1.5f);
    }
}

void DK_RadiusDamage(dk_edict_t *inflictor, dk_edict_t *attacker, float dmg,
                     dk_edict_t *ignore, float radius)
{
    if (!inflictor)
        return;
    DK_RadiusDamageAt(inflictor->e.s.origin, inflictor, attacker, dmg, ignore, radius);
}

/* ---------- Area Portal ---------- */

static void DK_AreaPortalUse(dk_edict_t *self, dk_edict_t *other, dk_edict_t *activator)
{
    (void)other;
    (void)activator;
    self->portal_open = !self->portal_open;
    if (self->areaportal > 0)
        dk_gi.SetAreaPortalState(self->areaportal, self->portal_open);
}

/* ---------- Doors, Rotating Doors, Plats, Buttons, Rotators ---------- */

static void DK_DoorThink(dk_edict_t *self)
{
    if (self->mover_state == DK_MOVE_UP) {
        vec3_t delta;
        VectorSubtract(self->pos2, self->e.s.origin, delta);
        float dist = VectorLength(delta);
        float step = self->speed * DK_FRAMETIME;
        if (dist <= step || dist < 0.5f) {
            VectorCopy(self->pos2, self->e.s.origin);
            self->mover_state = DK_MOVE_TOP;
            self->mover_wait_until = dk_level.time + (self->wait > 0.0f ? self->wait : 3.0f);
            self->e.s.sound = 0;
            if (self->snd_open_end)
                dk_gi.sound(&self->e, CHAN_NO_PHS_ADD | CHAN_VOICE, self->snd_open_end, 1.0f, ATTN_STATIC, 0.0f);
        } else {
            VectorScale(delta, step / dist, delta);
            VectorAdd(self->e.s.origin, delta, self->e.s.origin);
        }
        dk_gi.linkentity(&self->e);
        self->nextthink = dk_level.time + DK_FRAMETIME;
    } else if (self->mover_state == DK_MOVE_TOP) {
        if (self->wait >= 0.0f && dk_level.time >= self->mover_wait_until) {
            self->mover_state = DK_MOVE_DOWN;
            if (self->snd_close)
                self->e.s.sound = self->snd_close;
        }
        self->nextthink = dk_level.time + DK_FRAMETIME;
    } else if (self->mover_state == DK_MOVE_DOWN) {
        vec3_t delta;
        VectorSubtract(self->pos1, self->e.s.origin, delta);
        float dist = VectorLength(delta);
        float step = self->speed * DK_FRAMETIME;
        if (dist <= step || dist < 0.5f) {
            VectorCopy(self->pos1, self->e.s.origin);
            self->mover_state = DK_MOVE_BOTTOM;
            self->e.s.sound = 0;
            if (self->snd_close_end)
                dk_gi.sound(&self->e, CHAN_NO_PHS_ADD | CHAN_VOICE, self->snd_close_end, 1.0f, ATTN_STATIC, 0.0f);
            DK_UseTargets(self, self);
            self->nextthink = 0.0f;
        } else {
            VectorScale(delta, step / dist, delta);
            VectorAdd(self->e.s.origin, delta, self->e.s.origin);
            self->nextthink = dk_level.time + DK_FRAMETIME;
        }
        dk_gi.linkentity(&self->e);
    }
}

static void DK_DoorOpen(dk_edict_t *self, dk_edict_t *activator)
{
    if (self->mover_state == DK_MOVE_UP)
        return;
    if (self->mover_state == DK_MOVE_TOP) {
        self->mover_wait_until = dk_level.time + (self->wait > 0.0f ? self->wait : 3.0f);
        return;
    }
    if (self->mover_state == DK_MOVE_BOTTOM)
        DK_UseTargets(self, activator);
    self->mover_state = DK_MOVE_UP;
    if (self->snd_open)
        self->e.s.sound = self->snd_open;
    self->nextthink = dk_level.time + DK_FRAMETIME;
}

static void DK_DoorUse(dk_edict_t *self, dk_edict_t *other, dk_edict_t *activator)
{
    (void)other;
    DK_DoorOpen(self, activator);
}

static void DK_DoorTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || (other->kind != DK_ENT_PLAYER && other->kind != DK_ENT_SIDEKICK))
        return;
    if (self->targetname[0])
        return;
    DK_DoorOpen(self, other);
}

static void DK_DoorRotateThink(dk_edict_t *self)
{
    float step = max(self->speed, 60.0f) * DK_FRAMETIME;
    if (self->mover_state == DK_MOVE_UP) {
        vec3_t delta;
        VectorSubtract(self->angles2, self->e.s.angles, delta);
        float dist = VectorLength(delta);
        if (dist <= step || dist < 0.5f) {
            VectorCopy(self->angles2, self->e.s.angles);
            self->mover_state = DK_MOVE_TOP;
            self->mover_wait_until = dk_level.time + (self->wait > 0.0f ? self->wait : 4.0f);
            self->e.s.sound = 0;
            if (self->snd_open_end)
                dk_gi.sound(&self->e, CHAN_VOICE, self->snd_open_end, 1.0f, ATTN_STATIC, 0.0f);
        } else {
            VectorScale(delta, step / dist, delta);
            VectorAdd(self->e.s.angles, delta, self->e.s.angles);
        }
        dk_gi.linkentity(&self->e);
        self->nextthink = dk_level.time + DK_FRAMETIME;
    } else if (self->mover_state == DK_MOVE_TOP) {
        if (self->wait >= 0.0f && dk_level.time >= self->mover_wait_until)
            self->mover_state = DK_MOVE_DOWN;
        self->nextthink = dk_level.time + DK_FRAMETIME;
    } else if (self->mover_state == DK_MOVE_DOWN) {
        vec3_t delta;
        VectorSubtract(self->angles1, self->e.s.angles, delta);
        float dist = VectorLength(delta);
        if (dist <= step || dist < 0.5f) {
            VectorCopy(self->angles1, self->e.s.angles);
            self->mover_state = DK_MOVE_BOTTOM;
            self->e.s.sound = 0;
            if (self->snd_close_end)
                dk_gi.sound(&self->e, CHAN_VOICE, self->snd_close_end, 1.0f, ATTN_STATIC, 0.0f);
            DK_UseTargets(self, self);
            self->nextthink = 0.0f;
        } else {
            VectorScale(delta, step / dist, delta);
            VectorAdd(self->e.s.angles, delta, self->e.s.angles);
            self->nextthink = dk_level.time + DK_FRAMETIME;
        }
        dk_gi.linkentity(&self->e);
    }
}

static void DK_ButtonUse(dk_edict_t *self, dk_edict_t *other, dk_edict_t *activator)
{
    (void)other;
    if (dk_level.time < self->mover_wait_until)
        return;
    self->mover_wait_until = dk_level.time + max(self->wait, 1.0f);
    int snd = DK_SafeSoundIndex("global/new_button1.wav");
    if (snd)
        dk_gi.sound(&self->e, CHAN_VOICE, snd, 1.0f, ATTN_NORM, 0.0f);
    DK_UseTargets(self, activator ? activator : self);
}

static void DK_ButtonTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER)
        return;
    DK_ButtonUse(self, other, other);
}

static void DK_ButtonDie(dk_edict_t *self, dk_edict_t *attacker, int dmg)
{
    (void)dmg;
    self->health = max(1, self->max_health);
    DK_ButtonUse(self, attacker, attacker);
}

static void DK_RotateThink(dk_edict_t *self)
{
    VectorMA(self->e.s.angles, DK_FRAMETIME, self->avelocity, self->e.s.angles);
    for (int k = 0; k < 3; k++) {
        if (self->e.s.angles[k] >= 360.0f) self->e.s.angles[k] -= 360.0f;
        if (self->e.s.angles[k] < 0.0f)    self->e.s.angles[k] += 360.0f;
    }
    dk_gi.linkentity(&self->e);
    self->nextthink = dk_level.time + DK_FRAMETIME;
}

static void DK_ExplosiveDie(dk_edict_t *self, dk_edict_t *attacker, int dmg)
{
    (void)dmg;
    vec3_t center;
    VectorAdd(self->e.absmin, self->e.absmax, center);
    VectorScale(center, 0.5f, center);

    dk_gi.WriteByte(svc_temp_entity);
    dk_gi.WriteByte(TE_EXPLOSION1);
    dk_gi.WritePosition(center);
    dk_gi.multicast(center, MULTICAST_PVS, false);

    if (self->damage > 0)
        DK_RadiusDamage(self, attacker, (float)self->damage, self, 128.0f);
    DK_UseTargets(self, attacker);
    DK_FreeEdict(self);
}

static void DK_DecoThink(dk_edict_t *self)
{
    DK_StepAnim(self, true);
    self->nextthink = dk_level.time + DK_FRAMETIME;
}

static void DK_DecoDie(dk_edict_t *self, dk_edict_t *attacker, int dmg)
{
    (void)dmg;
    dk_gi.WriteByte(svc_temp_entity);
    dk_gi.WriteByte(TE_SPARKS);
    dk_gi.WritePosition(self->e.s.origin);
    vec3_t up = { 0.0f, 0.0f, 1.0f };
    dk_gi.WriteDir(up);
    dk_gi.multicast(self->e.s.origin, MULTICAST_PVS, false);

    if (self->damage > 0)
        DK_RadiusDamage(self, attacker, (float)self->damage, self, 110.0f);
    DK_UseTargets(self, attacker);
    DK_FreeEdict(self);
}

static void DK_TimerThink(dk_edict_t *self)
{
    DK_UseTargets(self, self);
    self->nextthink = dk_level.time + max(self->wait, 1.0f);
}

/* ---------- Triggers ---------- */

static void DK_TriggerOnceTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER || self->triggered)
        return;
    self->triggered = true;
    if (self->message[0])
        dk_gi.Center_Print(&other->e, self->message);
    DK_UseTargets(self, other);
    DK_FreeEdict(self);
}

static void DK_TriggerMultipleTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER)
        return;
    if (dk_level.time < self->mover_wait_until)
        return;
    self->mover_wait_until = dk_level.time + max(self->wait, 0.5f);
    if (self->message[0])
        dk_gi.Center_Print(&other->e, self->message);
    DK_UseTargets(self, other);
}

static void DK_TriggerRelayUse(dk_edict_t *self, dk_edict_t *other, dk_edict_t *activator)
{
    (void)other;
    DK_UseTargets(self, activator ? activator : self);
}

static void DK_TriggerSecretTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER || self->triggered)
        return;
    self->triggered = true;
    dk_level.secrets_found++;
    DK_AwardXP(other, 25);
    dk_gi.Center_Print(&other->e, self->message[0] ? self->message : "You found a secret area!");
    int snd = DK_SafeSoundIndex("global/skill_increase.wav");
    if (snd)
        dk_gi.sound(&other->e, CHAN_AUTO, snd, 1.0f, ATTN_NONE, 0.0f);
    DK_UseTargets(self, other);
    DK_FreeEdict(self);
}

static void DK_TriggerTeleportTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER || !other->e.client || !self->target[0])
        return;

    dk_edict_t *dest = NULL;
    for (uint32_t i = 1; i < dk_ge.num_edicts; i++) {
        dk_edict_t *cand = &dk_game.edicts[i];
        if (cand->e.inuse && cand->targetname[0] && !Q_stricmp(cand->targetname, self->target)) {
            dest = cand;
            break;
        }
    }
    if (!dest)
        return;

    dk_client_t *cl = (dk_client_t *)other->e.client;
    VectorCopy(dest->e.s.origin, other->e.s.origin);
    other->e.s.origin[2] += 10.0f;
    VectorCopy(other->e.s.origin, other->e.s.old_origin);
    VectorCopy(other->e.s.origin, cl->base.ps.pmove.origin);
    VectorClear(cl->base.ps.pmove.velocity);
    other->e.s.event = EV_PLAYER_TELEPORT;
    for (int k = 0; k < 3; k++) {
        float cmd_ang = cl->v_angle[k] - cl->base.ps.pmove.delta_angles[k];
        cl->base.ps.pmove.delta_angles[k] = dest->e.s.angles[k] - cmd_ang;
    }
    VectorCopy(dest->e.s.angles, cl->v_angle);
    VectorCopy(dest->e.s.angles, cl->base.ps.viewangles);
    dk_gi.linkentity(&other->e);

    int snd = DK_SafeSoundIndex("global/new_teleport1.wav");
    if (snd)
        dk_gi.sound(&other->e, CHAN_AUTO, snd, 1.0f, ATTN_NORM, 0.0f);
}

static void DK_TriggerPushTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER || !other->e.client)
        return;
    dk_client_t *cl = (dk_client_t *)other->e.client;
    VectorScale(self->movedir, max(self->speed, 300.0f), cl->base.ps.pmove.velocity);
}

static void DK_TriggerHurtTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || !other->takedamage)
        return;
    if (dk_level.time < self->mover_wait_until)
        return;
    self->mover_wait_until = dk_level.time + 0.5f;
    DK_Damage(other, self, self, NULL, other->e.s.origin, max(self->damage, 5), 0.0f);
}

static void DK_TriggerChangelevelTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER || !self->map_target[0])
        return;
    if (dk_level.intermission)
        return;

    if (!DK_IsSafeMapName(self->map_target))
        return;
    char bsp_path[MAX_QPATH];
    Q_snprintf(bsp_path, sizeof(bsp_path), "maps/%s.bsp", self->map_target);
    if (!FS_FileExists(bsp_path)) {
        if (dk_level.time >= self->mover_wait_until) {
            self->mover_wait_until = dk_level.time + 3.0f;
            dk_gi.Center_Print(&other->e, va("Next level '%s' is not installed in this data set.", self->map_target));
        }
        return;
    }

    dk_level.intermission = true;
    Q_strlcpy(dk_level.nextmap, self->map_target, sizeof(dk_level.nextmap));
    dk_level.changelevel_time = dk_level.time + 0.5f;
    dk_gi.Center_Print(&other->e, va("Advancing to %s...", self->map_target));
}

/* ---------- Pickups & Healthtree ---------- */

static void DK_ItemRespawnThink(dk_edict_t *self)
{
    self->e.svflags &= ~SVF_NOCLIENT;
    self->e.solid = SOLID_TRIGGER;
    self->e.s.event = EV_ITEM_RESPAWN;
    dk_gi.linkentity(&self->e);
    self->nextthink = 0.0f;
}

static void DK_ItemTouch(dk_edict_t *self, dk_edict_t *other)
{
    if (!other || other->kind != DK_ENT_PLAYER || !other->e.client)
        return;
    dk_client_t *cl = (dk_client_t *)other->e.client;
    if (cl->dead)
        return;

    bool taken = false;
    const char *msg = NULL;

    switch (self->item_kind) {
    case DK_ITEM_HEALTH_25:
    case DK_ITEM_HEALTH_50:
        if (cl->health < cl->max_health) {
            cl->health = min(cl->max_health, cl->health + self->item_amount);
            other->health = cl->health;
            msg = (self->item_kind == DK_ITEM_HEALTH_50) ? "Picked up +50 Health" : "Picked up +25 Health";
            taken = true;
        }
        break;
    case DK_ITEM_MEGAHEALTH:
    case DK_ITEM_GOLDENSOUL:
        if (cl->health < cl->max_health + 100) {
            cl->health = min(cl->max_health + 100, cl->health + self->item_amount);
            other->health = cl->health;
            msg = (self->item_kind == DK_ITEM_GOLDENSOUL) ? "Picked up Golden Soul (+100)" : "Picked up Mega Health";
            taken = true;
        }
        break;
    case DK_ITEM_SAVEGEM:
        cl->savegems++;
        msg = "Picked up Save Gem";
        taken = true;
        break;
    case DK_ITEM_ARMOR:
        if (cl->armor < cl->max_armor) {
            cl->armor = min(cl->max_armor, cl->armor + self->item_amount);
            msg = "Picked up Armor";
            taken = true;
        }
        break;
    case DK_ITEM_WEAPON: {
        int wid = self->item_weapon_id;
        if (wid > DK_WEAP_NONE && wid < DK_WEAP_COUNT) {
            const dk_weapon_runtime_t *w = &dk_game.weapons[wid];
            bool had = (cl->owned_weapons & BIT(wid)) != 0;
            if (!had || (w->ammo_max > 0 && cl->ammo[wid] < w->ammo_max)) {
                cl->owned_weapons |= BIT(wid);
                if (w->ammo_max > 0)
                    cl->ammo[wid] = min(w->ammo_max, cl->ammo[wid] + max(w->initial_ammo, 10));
                if (!had)
                    DK_SelectWeapon(other, wid);
                msg = va("Picked up %s", w->info.display_name);
                taken = true;
            }
        }
        break;
    }
    case DK_ITEM_AMMO: {
        int wid = self->item_weapon_id;
        if (wid > DK_WEAP_NONE && wid < DK_WEAP_COUNT) {
            const dk_weapon_runtime_t *w = &dk_game.weapons[wid];
            if (w->ammo_max > 0 && cl->ammo[wid] < w->ammo_max) {
                cl->ammo[wid] = min(w->ammo_max, cl->ammo[wid] + max(self->item_amount, 10));
                msg = va("Picked up %s ammo", w->info.display_name);
                taken = true;
            }
        }
        break;
    }
    case DK_ITEM_BOOST_POWER:
    case DK_ITEM_BOOST_ATTACK:
    case DK_ITEM_BOOST_SPEED:
    case DK_ITEM_BOOST_ACRO:
    case DK_ITEM_BOOST_VITALITY:
        cl->boost_points++;
        msg = "Picked up Boost Crystal (+1 Boost Point)";
        taken = true;
        break;
    default:
        break;
    }

    if (!taken)
        return;

    cl->bonus_alpha = 0.25f;
    if (msg)
        dk_gi.Client_Print(&other->e, PRINT_LOW, va("%s\n", msg));

    int snd = DK_SafeSoundIndex("global/skill_selector.wav");
    if (snd)
        dk_gi.sound(&other->e, CHAN_ITEM, snd, 0.85f, ATTN_NORM, 0.0f);

    if (dk_deathmatch && dk_deathmatch->integer) {
        self->e.svflags |= SVF_NOCLIENT;
        self->e.solid = SOLID_NOT;
        dk_gi.linkentity(&self->e);
        self->think = DK_ItemRespawnThink;
        self->nextthink = dk_level.time + 20.0f;
    } else {
        DK_FreeEdict(self);
    }
}

static void DK_HealthTreeThink(dk_edict_t *self)
{
    if (self->fruit_count < self->max_fruit && dk_level.time >= self->next_recharge) {
        self->fruit_count++;
        self->next_recharge = dk_level.time + max(self->recharge_rate, 10.0f);
    }
    self->nextthink = dk_level.time + 1.0f;
}

static void DK_HealthTreeUse(dk_edict_t *self, dk_edict_t *other, dk_edict_t *activator)
{
    (void)other;
    dk_edict_t *player = activator;
    if (!player || player->kind != DK_ENT_PLAYER || !player->e.client)
        return;
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (cl->dead || cl->health >= cl->max_health || self->fruit_count <= 0)
        return;

    self->fruit_count--;
    self->next_recharge = dk_level.time + max(self->recharge_rate, 10.0f);
    cl->health = min(cl->max_health, cl->health + 25);
    player->health = cl->health;
    cl->bonus_alpha = 0.2f;
    int snd = DK_SafeSoundIndex("global/skill_increase.wav");
    if (snd)
        dk_gi.sound(&self->e, CHAN_ITEM, snd, 0.9f, ATTN_NORM, 0.0f);
    dk_gi.Client_Print(&player->e, PRINT_LOW,
                       va("Golden Apple restored +25 health (%d remaining).\n", self->fruit_count));
}

/* ---------- Monster & Sidekick AI ---------- */

static dk_edict_t *DK_FindNearestPlayer(const vec3_t origin, float max_dist, bool check_notarget)
{
    dk_edict_t *best = NULL;
    float best_d2 = max_dist * max_dist;
    for (int i = 1; i <= dk_game.maxclients; i++) {
        dk_edict_t *p = &dk_game.edicts[i];
        if (!p->e.inuse || !p->e.client)
            continue;
        dk_client_t *cl = (dk_client_t *)p->e.client;
        if (!cl->connected || cl->dead)
            continue;
        if (check_notarget && cl->notarget)
            continue;
        vec3_t delta;
        VectorSubtract(p->e.s.origin, origin, delta);
        float d2 = DotProduct(delta, delta);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = p;
        }
    }
    return best;
}

static dk_edict_t *DK_FindNearestMonster(const vec3_t origin, float max_dist)
{
    dk_edict_t *best = NULL;
    float best_d2 = max_dist * max_dist;
    for (uint32_t i = (uint32_t)(dk_game.maxclients + 1); i < dk_ge.num_edicts; i++) {
        dk_edict_t *m = &dk_game.edicts[i];
        if (!m->e.inuse || m->kind != DK_ENT_MONSTER || m->ai_state == DK_AI_DEAD)
            continue;
        vec3_t delta;
        VectorSubtract(m->e.s.origin, origin, delta);
        float d2 = DotProduct(delta, delta);
        if (d2 < best_d2) {
            best_d2 = d2;
            best = m;
        }
    }
    return best;
}

static bool DK_HasLineOfSight(dk_edict_t *a, dk_edict_t *b)
{
    vec3_t p1, p2;
    VectorCopy(a->e.s.origin, p1);
    VectorCopy(b->e.s.origin, p2);
    p1[2] += 16.0f;
    p2[2] += 16.0f;
    trace_t tr = dk_gi.trace(p1, NULL, NULL, p2, &a->e, MASK_SOLID);
    return tr.fraction >= 0.99f;
}

static void DK_StepMoveAI(dk_edict_t *self, const vec3_t goal, float speed)
{
    vec3_t delta;
    VectorSubtract(goal, self->e.s.origin, delta);
    if (!self->ai_flying)
        delta[2] = 0.0f;
    float dist = VectorLength(delta);
    if (dist < 1.0f)
        return;

    /* Turn toward goal */
    float desired_yaw = atan2f(delta[1], delta[0]) * (180.0f / M_PIf);
    self->e.s.angles[YAW] = desired_yaw;

    vec3_t step_dir;
    VectorScale(delta, 1.0f / dist, step_dir);
    float move_len = min(dist, speed * DK_FRAMETIME);
    vec3_t dest;
    VectorMA(self->e.s.origin, move_len, step_dir, dest);

    if (self->ai_flying) {
        trace_t tr = dk_gi.trace(self->e.s.origin, self->e.mins, self->e.maxs,
                                 dest, &self->e, MASK_MONSTERSOLID);
        VectorCopy(tr.endpos, self->e.s.origin);
    } else {
        /* Try stepping up 18 units to climb stairs/ledges */
        vec3_t up_start, up_dest, down_dest;
        VectorCopy(self->e.s.origin, up_start);
        up_start[2] += 18.0f;
        VectorCopy(dest, up_dest);
        up_dest[2] += 18.0f;

        trace_t tr = dk_gi.trace(up_start, self->e.mins, self->e.maxs,
                                 up_dest, &self->e, MASK_MONSTERSOLID);
        VectorCopy(tr.endpos, down_dest);
        down_dest[2] -= 42.0f;
        trace_t drop = dk_gi.trace(tr.endpos, self->e.mins, self->e.maxs,
                                   down_dest, &self->e, MASK_MONSTERSOLID);
        if (!drop.startsolid && drop.fraction < 1.0f) {
            VectorCopy(drop.endpos, self->e.s.origin);
        }
    }

    dk_gi.linkentity(&self->e);
}

static void DK_MonsterDie(dk_edict_t *self, dk_edict_t *attacker, int dmg)
{
    (void)dmg;
    if (self->ai_state == DK_AI_DEAD)
        return;

    self->ai_state = DK_AI_DEAD;
    self->takedamage = false;
    self->e.solid = SOLID_NOT;
    self->e.svflags |= SVF_DEADMONSTER;
    if (self->seqs)
        DK_SetAnimSeq(self, self->seqs->diea);
    dk_gi.linkentity(&self->e);

    if (self->kind == DK_ENT_MONSTER) {
        if (DK_IsRoboticMonster(self->classname)) {
            vec3_t burst_pos;
            VectorCopy(self->e.s.origin, burst_pos);
            burst_pos[2] += 16.0f;
            dk_gi.WriteByte(svc_temp_entity);
            dk_gi.WriteByte(TE_EXPLOSION1);
            dk_gi.WritePosition(burst_pos);
            dk_gi.multicast(burst_pos, MULTICAST_PVS, false);
        }
        dk_level.monsters_killed++;
        if (attacker && attacker->kind == DK_ENT_PLAYER) {
            int xp = max(15, self->max_health / 2);
            DK_AwardXP(attacker, xp);
        }
    }
    DK_UseTargets(self, attacker);
}

static void DK_MonsterThink(dk_edict_t *self)
{
    if (self->ai_state == DK_AI_DEAD) {
        DK_StepAnim(self, false);
        self->nextthink = (self->e.s.frame < self->anim_end) ? dk_level.time + DK_FRAMETIME : 0.0f;
        return;
    }

    if (self->ai_state == DK_AI_PAIN) {
        DK_StepAnim(self, false);
        if (dk_level.time >= self->ai_pain_until)
            self->ai_state = DK_AI_CHASE;
        self->nextthink = dk_level.time + DK_FRAMETIME;
        return;
    }

    /* Validate current target or scan for one */
    if (!self->enemy || !self->enemy->e.inuse ||
        (self->enemy->e.client && ((dk_client_t *)self->enemy->e.client)->dead)) {
        self->enemy = NULL;
        dk_edict_t *p = DK_FindNearestPlayer(self->e.s.origin, 900.0f, true);
        if (p && DK_HasLineOfSight(self, p)) {
            self->enemy = p;
            if (!self->ai_alerted) {
                self->ai_alerted = true;
                if (self->snd_sight)
                    dk_gi.sound(&self->e, CHAN_VOICE, self->snd_sight, 1.0f, ATTN_NORM, 0.0f);
            }
            self->ai_state = DK_AI_CHASE;
            if (self->seqs)
                DK_SetAnimSeq(self, self->seqs->runa);
        }
    }

    if (!self->enemy) {
        if (self->seqs && self->ai_state != DK_AI_IDLE) {
            self->ai_state = DK_AI_IDLE;
            DK_SetAnimSeq(self, self->seqs->amba);
        }
        DK_StepAnim(self, true);
        self->nextthink = dk_level.time + DK_FRAMETIME;
        return;
    }

    vec3_t delta;
    VectorSubtract(self->enemy->e.s.origin, self->e.s.origin, delta);
    float dist = VectorLength(delta);
    float atk_range = max(self->ai_attack_dist, 72.0f);

    if (dist <= atk_range && DK_HasLineOfSight(self, self->enemy)) {
        self->e.s.angles[YAW] = atan2f(delta[1], delta[0]) * (180.0f / M_PIf);
        if (self->ai_state != DK_AI_ATTACK) {
            self->ai_state = DK_AI_ATTACK;
            if (self->seqs)
                DK_SetAnimSeq(self, self->seqs->ataka);
        }
        if (dk_level.time >= self->ai_attack_next) {
            self->ai_attack_next = dk_level.time + 1.1f;
            int dmg = max(6, min(22, self->max_health / 5));
            VectorNormalize(delta);
            DK_Damage(self->enemy, self, self, delta, self->enemy->e.s.origin, dmg, 40.0f);
        }
        DK_StepAnim(self, true);
    } else {
        if (self->ai_state != DK_AI_CHASE) {
            self->ai_state = DK_AI_CHASE;
            if (self->seqs)
                DK_SetAnimSeq(self, self->seqs->runa);
        }
        DK_StepMoveAI(self, self->enemy->e.s.origin, self->ai_run_speed);
        DK_StepAnim(self, true);
    }

    self->nextthink = dk_level.time + DK_FRAMETIME;
}

static void DK_SidekickThink(dk_edict_t *self)
{
    if (self->ai_state == DK_AI_DEAD) {
        DK_StepAnim(self, false);
        self->nextthink = (self->e.s.frame < self->anim_end) ? dk_level.time + DK_FRAMETIME : 0.0f;
        return;
    }

    dk_edict_t *owner = DK_FindNearestPlayer(self->e.s.origin, 4096.0f, false);
    int cmd = 0;
    if (owner && owner->e.client)
        cmd = ((dk_client_t *)owner->e.client)->sidekick_cmd;

    /* Engage nearby monsters when following or attacking */
    if (cmd != 1) {
        dk_edict_t *foe = DK_FindNearestMonster(self->e.s.origin, cmd == 2 ? 700.0f : 380.0f);
        if (foe && DK_HasLineOfSight(self, foe)) {
            vec3_t delta;
            VectorSubtract(foe->e.s.origin, self->e.s.origin, delta);
            float dist = VectorLength(delta);
            self->e.s.angles[YAW] = atan2f(delta[1], delta[0]) * (180.0f / M_PIf);
            if (dist > 180.0f) {
                if (self->seqs) DK_SetAnimSeq(self, self->seqs->runa);
                DK_StepMoveAI(self, foe->e.s.origin, 210.0f);
            } else if (dk_level.time >= self->ai_attack_next) {
                self->ai_attack_next = dk_level.time + 0.75f;
                if (self->seqs) DK_SetAnimSeq(self, self->seqs->ataka);
                VectorNormalize(delta);
                DK_Damage(foe, self, owner ? owner : self, delta, foe->e.s.origin, 18, 30.0f);
            }
            DK_StepAnim(self, true);
            self->nextthink = dk_level.time + DK_FRAMETIME;
            return;
        }
    }

    /* Follow Hiro if cmd == 0 (come) */
    if (owner && cmd == 0) {
        vec3_t delta;
        VectorSubtract(owner->e.s.origin, self->e.s.origin, delta);
        delta[2] = 0.0f;
        float dist = VectorLength(delta);
        if (dist > 96.0f && dist < 1400.0f) {
            if (self->seqs) DK_SetAnimSeq(self, self->seqs->runa);
            DK_StepMoveAI(self, owner->e.s.origin, 220.0f);
            DK_StepAnim(self, true);
            self->nextthink = dk_level.time + DK_FRAMETIME;
            return;
        }
    }

    if (self->seqs)
        DK_SetAnimSeq(self, self->seqs->amba);
    DK_StepAnim(self, true);
    self->nextthink = dk_level.time + DK_FRAMETIME;
}

void DK_SpawnSidekicksNear(dk_edict_t *player)
{
    if (!player)
        return;

    static const struct {
        const char *classname;
        const char *model;
        float       offset_right;
        bool        is_superfly;
    } defs[2] = {
        { "superfly", "models/global/m_superfly.dkm",  48.0f, true },
        { "mikiko",   "models/global/m_mikiko.dkm",   -48.0f, false },
    };

    vec3_t forward, right;
    AngleVectors(player->e.s.angles, forward, right, NULL);

    for (int i = 0; i < 2; i++) {
        /* Skip if already alive in the map */
        bool exists = false;
        for (uint32_t e = (uint32_t)(dk_game.maxclients + 1); e < dk_ge.num_edicts; e++) {
            dk_edict_t *cur = &dk_game.edicts[e];
            if (cur->e.inuse && cur->kind == DK_ENT_SIDEKICK &&
                ((defs[i].is_superfly && cur->ai_is_superfly) ||
                 (!defs[i].is_superfly && cur->ai_is_mikiko))) {
                exists = true;
                break;
            }
        }
        if (exists || !FS_FileExists(defs[i].model))
            continue;

        dk_edict_t *sk = DK_SpawnEdict();
        if (!sk)
            continue;

        sk->kind = DK_ENT_SIDEKICK;
        Q_strlcpy(sk->classname, defs[i].classname, sizeof(sk->classname));
        sk->ai_is_superfly = defs[i].is_superfly;
        sk->ai_is_mikiko = !defs[i].is_superfly;
        sk->max_health = sk->health = defs[i].is_superfly ? 150 : 100;
        sk->takedamage = true;
        sk->e.solid = SOLID_BBOX;
        sk->e.svflags = SVF_MONSTER;
        VectorSet(sk->e.mins, -14.0f, -14.0f, -24.0f);
        VectorSet(sk->e.maxs,  14.0f,  14.0f,  30.0f);
        VectorCopy(player->e.s.origin, sk->e.s.origin);
        vec3_t desired;
        VectorCopy(player->e.s.origin, desired);
        VectorMA(desired, 96.0f, forward, desired);
        VectorMA(desired, defs[i].offset_right, right, desired);
        desired[2] += 24.0f;
        trace_t tr = dk_gi.trace(player->e.s.origin, sk->e.mins, sk->e.maxs,
                                 desired, &player->e, MASK_MONSTERSOLID);
        vec3_t drop_end;
        VectorCopy(tr.endpos, drop_end);
        drop_end[2] -= 128.0f;
        trace_t tr_floor = dk_gi.trace(tr.endpos, sk->e.mins, sk->e.maxs,
                                       drop_end, &player->e, MASK_MONSTERSOLID);
        VectorCopy(tr_floor.endpos, sk->e.s.origin);
        VectorCopy(sk->e.s.origin, sk->e.s.old_origin);
        sk->e.s.angles[YAW] = anglemod(player->e.s.angles[YAW] + 180.0f);
        sk->e.s.modelindex = DK_SafeModelIndex(defs[i].model);
        sk->seqs = DK_GetModelSeqs(defs[i].model);
        if (sk->seqs)
            DK_SetAnimSeq(sk, sk->seqs->amba);
        sk->think = DK_SidekickThink;
        sk->die = DK_MonsterDie;
        sk->nextthink = dk_level.time + 0.2f;
        dk_gi.linkentity(&sk->e);
    }
}

void DK_UpdateSidekickStats(dk_client_t *cl)
{
    int sf_hp = 0;
    int mk_hp = 0;
    for (uint32_t i = (uint32_t)(dk_game.maxclients + 1); i < dk_ge.num_edicts; i++) {
        const dk_edict_t *ent = &dk_game.edicts[i];
        if (!ent->e.inuse || ent->kind != DK_ENT_SIDEKICK)
            continue;
        if (ent->ai_is_superfly)
            sf_hp = max(0, ent->health);
        if (ent->ai_is_mikiko)
            mk_hp = max(0, ent->health);
    }
    cl->base.ps.stats[DK_STAT_SUPERFLY_HP] = (short)sf_hp;
    cl->base.ps.stats[DK_STAT_MIKIKO_HP] = (short)mk_hp;
    cl->base.ps.stats[DK_STAT_SIDEKICK_CMD] = (short)cl->sidekick_cmd;
}

/* ---------- Entity Spawning ---------- */

static const char *DK_HealthModelForEpisode(int episode, bool large)
{
    static const char *const small_models[4] = {
        "models/e1/a1_hlth.dkm",
        "models/e2/a2_hlth.dkm",
        "models/e3/a3_hlth.dkm",
        "models/e4/a4_hlth.dkm",
    };
    static const char *const large_models[4] = {
        "models/e1/a1_hlth2.dkm",
        "models/e2/a2_hlth.dkm",
        "models/e3/a3_hlth2.dkm",
        "models/e4/a4_hlth2.dkm",
    };
    int idx = Q_clip(episode, 1, 4) - 1;
    const char *cand = large ? large_models[idx] : small_models[idx];
    if (FS_FileExists(cand))
        return cand;
    if (FS_FileExists("models/e1/a1_hlth.dkm"))
        return "models/e1/a1_hlth.dkm";
    return NULL;
}

static void DK_DropToFloor(dk_edict_t *ent)
{
    vec3_t start, end;
    VectorCopy(ent->e.s.origin, start);
    start[2] += 4.0f;
    VectorCopy(ent->e.s.origin, end);
    end[2] -= 128.0f;
    trace_t tr = dk_gi.trace(start, ent->e.mins, ent->e.maxs, end, &ent->e, MASK_SOLID);
    if (!tr.allsolid && !tr.startsolid && tr.fraction < 1.0f) {
        VectorCopy(tr.endpos, ent->e.s.origin);
        VectorCopy(tr.endpos, ent->e.s.old_origin);
    }
}

static void DK_WeatherThink(dk_edict_t *self)
{
    dk_edict_t *p = DK_FindNearestPlayer(self->e.s.origin, 1400.0f, false);
    if (p) {
        int sub = DK_TE_SPLASH_COMPLEX;
        if (!Q_stricmp(self->classname, "effect_rain"))
            sub = DK_TE_SPLASH_RAIN;
        else if (!Q_stricmp(self->classname, "effect_snow"))
            sub = DK_TE_SPLASH_SNOW;

        vec3_t pos;
        if (sub == DK_TE_SPLASH_RAIN || sub == DK_TE_SPLASH_SNOW) {
            VectorCopy(p->e.s.origin, pos);
            pos[2] += 180.0f;
        } else {
            VectorCopy(self->e.s.origin, pos);
        }
        vec3_t dir = { 0.0f, 0.0f, (sub == DK_TE_SPLASH_COMPLEX) ? 1.0f : -1.0f };
        dk_gi.WriteByte(svc_temp_entity);
        dk_gi.WriteByte(TE_SPLASH);
        dk_gi.WriteByte(sub);
        dk_gi.WritePosition(pos);
        dk_gi.WriteDir(dir);
        dk_gi.WriteByte(DK_TE_SPLASH_MAGIC);
        dk_gi.multicast(pos, MULTICAST_PVS, false);
    }
    self->nextthink = dk_level.time + 0.35f;
}

static void DK_SpawnSingleEntity(const dk_kv_t *kvs, int nkv)
{
    const char *classname = DK_KvGet(kvs, nkv, "classname");
    if (!classname || !*classname)
        return;

    /* Worldspawn handled into edict 0 */
    if (!Q_stricmp(classname, "worldspawn")) {
        dk_edict_t *world = &dk_game.edicts[0];
        memset(world, 0, sizeof(*world));
        world->e.inuse = true;
        world->e.s.number = 0;
        world->e.solid = SOLID_BSP;
        world->e.s.modelindex = 1;
        world->kind = DK_ENT_WORLD;
        Q_strlcpy(world->classname, "worldspawn", sizeof(world->classname));

        int ep = DK_KvInt(kvs, nkv, "episode", 0);
        if (ep < 1 || ep > 4) {
            if (dk_level.mapname[0] == 'e' || dk_level.mapname[0] == 'E') {
                int d = dk_level.mapname[1] - '0';
                if (d >= 1 && d <= 4)
                    ep = d;
            }
        }
        if (ep < 1 || ep > 4)
            ep = 1;
        dk_level.episode = ep;

        const char *title = DK_KvGet(kvs, nkv, "mapname");
        if (!title || !*title)
            title = DK_KvGet(kvs, nkv, "message");
        if (!title || !*title)
            title = DK_FindMapTitle(dk_level.mapname);
        if (!title || !*title)
            title = dk_level.mapname;
        Q_strlcpy(dk_level.title, title, sizeof(dk_level.title));

        const char *sky = DK_KvGet(kvs, nkv, "sky");
        if (!sky || !*sky)
            sky = (ep == 2) ? "e2m2" : (ep == 3) ? "e3m4" : "e1m1";
        Q_strlcpy(dk_level.sky, sky, sizeof(dk_level.sky));

        dk_gi.configstring(CS_NAME, dk_level.title);
        dk_gi.configstring(CS_SKY, dk_level.sky);
        dk_gi.configstring(CS_SKYROTATE, "0");
        dk_gi.configstring(CS_SKYAXIS, "0 0 1");
        dk_gi.configstring(CS_MAXCLIENTS, va("%i", dk_game.maxclients));
        dk_gi.configstring(CS_AIRACCEL_EX, "0");

        /* Standard id Tech 2 lightstyles */
        dk_gi.configstring(CS_LIGHTS_EX + 0,  "m");
        dk_gi.configstring(CS_LIGHTS_EX + 1,  "mmnmmommommnonmmonqnmmo");
        dk_gi.configstring(CS_LIGHTS_EX + 2,  "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba");
        dk_gi.configstring(CS_LIGHTS_EX + 3,  "mmmmmaaaaammmmmaaaaaabcdefgabcdefg");
        dk_gi.configstring(CS_LIGHTS_EX + 4,  "mamamamamama");
        dk_gi.configstring(CS_LIGHTS_EX + 5,  "jklmnopqrstuvwxyzyxwvutsrqponmlkj");
        dk_gi.configstring(CS_LIGHTS_EX + 6,  "nmonqnmomnmomomno");
        dk_gi.configstring(CS_LIGHTS_EX + 7,  "mmmaaaabcdefgmmmmaaaammmaamm");
        dk_gi.configstring(CS_LIGHTS_EX + 8,  "mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa");
        dk_gi.configstring(CS_LIGHTS_EX + 9,  "aaaaaaaazzzzzzzz");
        dk_gi.configstring(CS_LIGHTS_EX + 10, "mmamammmmammamamaaamammma");
        dk_gi.configstring(CS_LIGHTS_EX + 11, "abcdefghijklmnopqrrqponmlkjihgfedcba");

        bool is_dm = (dk_deathmatch && dk_deathmatch->integer != 0) ||
                     (Q_stristr(dk_level.mapname, "dm") != NULL);
        DK_SetWorldMusic(ep, is_dm);
        return;
    }

    /* Skip purely decorative/editor-only classes that have no runtime edict */
    if (!Q_stricmp(classname, "light") ||
        !Q_stricmpn(classname, "light_", 6) ||
        !Q_stricmp(classname, "info_null") ||
        !Q_stricmp(classname, "info_not_null") ||
        !Q_stricmp(classname, "monster_path_corner") ||
        !Q_stricmp(classname, "path_corner_train") ||
        !Q_stricmp(classname, "trigger_script") ||
        !Q_stricmp(classname, "func_event_generator")) {
        return;
    }

    dk_edict_t *ent = DK_SpawnEdict();
    if (!ent)
        return;

    Q_strlcpy(ent->classname, classname, sizeof(ent->classname));
    DK_KvVec3(kvs, nkv, "origin", ent->e.s.origin);
    VectorCopy(ent->e.s.origin, ent->e.s.old_origin);
    DK_KvVec3(kvs, nkv, "angles", ent->e.s.angles);
    if (DK_KvGet(kvs, nkv, "angle"))
        ent->e.s.angles[YAW] = DK_KvFloat(kvs, nkv, "angle", 0.0f);

    const char *v;
    if ((v = DK_KvGet(kvs, nkv, "target")) != NULL)
        Q_strlcpy(ent->target, v, sizeof(ent->target));
    if ((v = DK_KvGet(kvs, nkv, "targetname")) != NULL)
        Q_strlcpy(ent->targetname, v, sizeof(ent->targetname));
    if ((v = DK_KvGet(kvs, nkv, "map")) != NULL)
        Q_strlcpy(ent->map_target, v, sizeof(ent->map_target));
    if ((v = DK_KvGet(kvs, nkv, "message")) != NULL)
        Q_strlcpy(ent->message, v, sizeof(ent->message));

    ent->spawnflags = DK_KvInt(kvs, nkv, "spawnflags", 0);
    ent->health     = DK_KvInt(kvs, nkv, "health", 0);
    ent->damage     = DK_KvInt(kvs, nkv, "damage", 0);
    ent->speed      = DK_KvFloat(kvs, nkv, "speed", 0.0f);
    ent->wait       = DK_KvFloat(kvs, nkv, "wait", 0.0f);
    ent->lip        = DK_KvFloat(kvs, nkv, "lip", 8.0f);
    ent->distance   = DK_KvFloat(kvs, nkv, "distance", 90.0f);
    ent->volume     = DK_KvFloat(kvs, nkv, "volume", 1.0f);
    ent->scale      = DK_KvFloat(kvs, nkv, "scale", 1.0f);
    if (ent->scale <= 0.05f || ent->scale > 8.0f)
        ent->scale = 1.0f;

    const char *model_kv = DK_KvGet(kvs, nkv, "model");

    /* Spawn points & teleport destinations */
    if (!Q_stricmp(classname, "info_player_start") ||
        !Q_stricmp(classname, "info_player_deathmatch") ||
        !Q_stricmp(classname, "info_player_coop")) {
        ent->kind = DK_ENT_SPAWN_POINT;
        ent->e.svflags = SVF_NOCLIENT;
        return;
    }

    if (!Q_stricmp(classname, "info_teleport_destination")) {
        ent->kind = DK_ENT_TELEPORT_DEST;
        ent->e.svflags = SVF_NOCLIENT;
        return;
    }

    /* Atmospheric weather & complex particle emitters (rainy Tokyo 2455, snowy Norway, etc.) */
    if (!Q_stricmp(classname, "effect_rain") ||
        !Q_stricmp(classname, "effect_snow") ||
        !Q_stricmp(classname, "sfx_complex_particle")) {
        ent->kind = DK_ENT_WEATHER;
        ent->e.svflags = SVF_NOCLIENT;
        ent->think = DK_WeatherThink;
        ent->nextthink = dk_level.time + 0.4f + (float)(ent->e.s.number & 7) * 0.08f;
        return;
    }

    /* Decorations (deco_e1 .. deco_e4) */
    if (!Q_stricmpn(classname, "deco_e", 6) && model_kv && *model_kv) {
        int ep = classname[6] - '0';
        if (ep < 1 || ep > 4)
            ep = dk_level.episode;
        const dk_deco_def_t *def = DK_FindDecoDef(ep, model_kv);
        if (!def) {
            DK_FreeEdict(ent);
            return;
        }
        int midx = DK_SafeModelIndex(def->model_path);
        if (!midx) {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_DECO;
        ent->e.s.modelindex = midx;
        ent->e.s.scale = ent->scale;
        VectorScale(def->mins, ent->scale, ent->e.mins);
        VectorScale(def->maxs, ent->scale, ent->e.maxs);
        ent->e.solid = def->solid_bbox ? SOLID_BBOX : SOLID_NOT;
        if (def->hitpoints > 0) {
            ent->takedamage = true;
            ent->health = ent->max_health = def->hitpoints;
            ent->damage = def->exploding ? 65 : 0;
            ent->die = DK_DecoDie;
        }
        if (def->anim_end > def->anim_start) {
            ent->anim_start = def->anim_start;
            ent->anim_end = def->anim_end;
            ent->e.s.frame = def->anim_start;
            ent->think = DK_DecoThink;
            ent->nextthink = dk_level.time + 0.1f;
        }
        dk_gi.linkentity(&ent->e);
        return;
    }

    /* Brush entities */
    if (!Q_stricmp(classname, "func_wall") ||
        !Q_stricmp(classname, "func_debris") ||
        !Q_stricmp(classname, "func_debris_visible")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_WALL;
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_BSP;
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "func_explosive")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_EXPLOSIVE;
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_BSP;
        ent->takedamage = true;
        ent->health = ent->max_health = max(1, ent->health ? ent->health : 20);
        ent->die = DK_ExplosiveDie;
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "func_door") || !Q_stricmp(classname, "func_plat")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = !Q_stricmp(classname, "func_plat") ? DK_ENT_PLAT : DK_ENT_DOOR;
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_BSP;
        ent->e.svflags = SVF_DOOR;
        if (ent->kind == DK_ENT_PLAT) {
            VectorSet(ent->movedir, 0.0f, 0.0f, 1.0f);
        } else {
            DK_SetMoveDir(ent->e.s.angles, ent->movedir);
        }
        if (ent->speed <= 0.0f) ent->speed = 100.0f;
        if (ent->wait == 0.0f)  ent->wait = 3.0f;

        VectorCopy(ent->e.s.origin, ent->pos1);
        vec3_t abs_dir = { fabsf(ent->movedir[0]), fabsf(ent->movedir[1]), fabsf(ent->movedir[2]) };
        float move_dist = DotProduct(abs_dir, ent->e.size) - ent->lip;
        if (move_dist < 8.0f)
            move_dist = 64.0f;
        VectorMA(ent->pos1, move_dist, ent->movedir, ent->pos2);

        ent->snd_open      = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_opening"));
        ent->snd_open_end  = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_open_finish"));
        ent->snd_close     = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_closing"));
        ent->snd_close_end = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_close_finish"));

        ent->mover_state = DK_MOVE_BOTTOM;
        ent->think = DK_DoorThink;
        ent->use = DK_DoorUse;
        ent->touch = DK_DoorTouch;
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "func_door_rotate")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_DOOR_ROTATE;
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_BSP;
        ent->e.svflags = SVF_DOOR;
        if (ent->speed <= 0.0f) ent->speed = 90.0f;
        if (ent->wait == 0.0f)  ent->wait = 4.0f;
        VectorCopy(ent->e.s.angles, ent->angles1);
        VectorCopy(ent->e.s.angles, ent->angles2);
        ent->angles2[YAW] += ent->distance;

        ent->snd_open      = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_opening"));
        ent->snd_open_end  = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_open_finish"));
        ent->snd_close     = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_closing"));
        ent->snd_close_end = DK_SafeSoundIndex(DK_KvGet(kvs, nkv, "sound_close_finish"));

        ent->mover_state = DK_MOVE_BOTTOM;
        ent->think = DK_DoorRotateThink;
        ent->use = DK_DoorUse;
        ent->touch = DK_DoorTouch;
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "func_button")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_BUTTON;
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_BSP;
        ent->use = DK_ButtonUse;
        ent->touch = DK_ButtonTouch;
        if (ent->health > 0) {
            ent->takedamage = true;
            ent->max_health = ent->health;
            ent->die = DK_ButtonDie;
        }
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "func_rotate") || !Q_stricmp(classname, "func_rotating")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_ROTATE;
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_BSP;
        float spd = ent->speed != 0.0f ? ent->speed : 45.0f;
        if (ent->spawnflags & 4)      VectorSet(ent->avelocity, spd, 0.0f, 0.0f);
        else if (ent->spawnflags & 8) VectorSet(ent->avelocity, 0.0f, 0.0f, spd);
        else                          VectorSet(ent->avelocity, 0.0f, spd, 0.0f);
        ent->think = DK_RotateThink;
        ent->nextthink = dk_level.time + DK_FRAMETIME;
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "func_areaportal")) {
        ent->kind = DK_ENT_AREAPORTAL;
        ent->areaportal = DK_KvInt(kvs, nkv, "style", 0);
        ent->portal_open = false;
        ent->use = DK_AreaPortalUse;
        ent->e.svflags = SVF_NOCLIENT;
        return;
    }

    if (!Q_stricmp(classname, "func_timer")) {
        ent->kind = DK_ENT_TIMER;
        ent->e.svflags = SVF_NOCLIENT;
        ent->think = DK_TimerThink;
        ent->nextthink = dk_level.time + max(ent->wait, 1.0f);
        return;
    }

    /* Triggers */
    if (!Q_stricmp(classname, "trigger_once") ||
        !Q_stricmp(classname, "trigger_multiple") ||
        !Q_stricmp(classname, "trigger_secret") ||
        !Q_stricmp(classname, "trigger_teleport") ||
        !Q_stricmp(classname, "trigger_push") ||
        !Q_stricmp(classname, "trigger_hurt") ||
        !Q_stricmp(classname, "trigger_changelevel")) {
        if (!model_kv || model_kv[0] != '*') {
            DK_FreeEdict(ent);
            return;
        }
        dk_gi.setmodel(&ent->e, model_kv);
        ent->e.solid = SOLID_TRIGGER;
        ent->e.svflags = SVF_NOCLIENT;
        if (!Q_stricmp(classname, "trigger_once")) {
            ent->kind = DK_ENT_TRIGGER_ONCE;
            ent->touch = DK_TriggerOnceTouch;
        } else if (!Q_stricmp(classname, "trigger_multiple")) {
            ent->kind = DK_ENT_TRIGGER_MULTIPLE;
            ent->touch = DK_TriggerMultipleTouch;
        } else if (!Q_stricmp(classname, "trigger_secret")) {
            ent->kind = DK_ENT_TRIGGER_SECRET;
            ent->touch = DK_TriggerSecretTouch;
            dk_level.secrets_total++;
        } else if (!Q_stricmp(classname, "trigger_teleport")) {
            ent->kind = DK_ENT_TRIGGER_TELEPORT;
            ent->touch = DK_TriggerTeleportTouch;
        } else if (!Q_stricmp(classname, "trigger_push")) {
            ent->kind = DK_ENT_TRIGGER_PUSH;
            DK_SetMoveDir(ent->e.s.angles, ent->movedir);
            ent->touch = DK_TriggerPushTouch;
        } else if (!Q_stricmp(classname, "trigger_hurt")) {
            ent->kind = DK_ENT_TRIGGER_HURT;
            ent->touch = DK_TriggerHurtTouch;
        } else {
            ent->kind = DK_ENT_TRIGGER_CHANGELEVEL;
            ent->touch = DK_TriggerChangelevelTouch;
        }
        dk_gi.linkentity(&ent->e);
        return;
    }

    if (!Q_stricmp(classname, "trigger_relay")) {
        ent->kind = DK_ENT_TRIGGER_RELAY;
        ent->e.svflags = SVF_NOCLIENT;
        ent->use = DK_TriggerRelayUse;
        return;
    }

    /* Ambient sounds */
    if (!Q_stricmp(classname, "sound_ambient") || !Q_stricmp(classname, "target_speaker")) {
        const char *snd_name = DK_KvGet(kvs, nkv, "sound");
        if (!snd_name || !*snd_name)
            snd_name = DK_KvGet(kvs, nkv, "sound1");
        if (!snd_name || !*snd_name)
            snd_name = DK_KvGet(kvs, nkv, "noise");
        int sidx = DK_SafeSoundIndex(snd_name);
        if (!sidx) {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_AMBIENT;
        ent->e.s.sound = sidx;
        ent->e.s.loop_volume = Q_clipf(ent->volume, 0.05f, 1.0f);
        ent->e.s.loop_attenuation = 3.0f;
        dk_gi.linkentity(&ent->e);
        return;
    }

    /* Health tree */
    if (!Q_stricmp(classname, "misc_healthtree")) {
        int midx = DK_SafeModelIndex("models/e1/healthtree.dkm");
        if (!midx) {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = DK_ENT_HEALTHTREE;
        ent->e.s.modelindex = midx;
        ent->e.solid = SOLID_BBOX;
        VectorSet(ent->e.mins, -20.0f, -20.0f, -24.0f);
        VectorSet(ent->e.maxs,  20.0f,  20.0f,  64.0f);
        ent->max_fruit = max(1, DK_KvInt(kvs, nkv, "max_fruit", 4));
        ent->fruit_count = ent->max_fruit;
        ent->recharge_rate = DK_KvFloat(kvs, nkv, "recharge_rate", 15.0f);
        ent->use = DK_HealthTreeUse;
        ent->touch = NULL;
        ent->think = DK_HealthTreeThink;
        ent->nextthink = dk_level.time + 1.0f;
        dk_gi.linkentity(&ent->e);
        return;
    }

    /* Pickups: health, armor, savegem, boosts, weapons, ammo */
    {
        const char *item_model = NULL;
        dk_item_kind_t ik = 0;
        int iwid = DK_WEAP_NONE;
        int iamt = 0;

        if (!Q_stricmp(classname, "item_health_25")) {
            ik = DK_ITEM_HEALTH_25; iamt = 25;
            item_model = DK_HealthModelForEpisode(dk_level.episode, false);
        } else if (!Q_stricmp(classname, "item_health_50")) {
            ik = DK_ITEM_HEALTH_50; iamt = 50;
            item_model = DK_HealthModelForEpisode(dk_level.episode, true);
        } else if (!Q_stricmp(classname, "item_megahealth")) {
            ik = DK_ITEM_MEGAHEALTH; iamt = 100;
            item_model = "models/global/a_mega.dkm";
        } else if (!Q_stricmp(classname, "item_goldensoul")) {
            ik = DK_ITEM_GOLDENSOUL; iamt = 100;
            item_model = "models/global/a_gsoul.dkm";
        } else if (!Q_stricmp(classname, "item_savegem")) {
            ik = DK_ITEM_SAVEGEM; iamt = 1;
            item_model = "models/global/a_savegem.dkm";
        } else if (Q_stristr(classname, "armor")) {
            ik = DK_ITEM_ARMOR; iamt = 50;
            if (Q_stristr(classname, "chromatic"))      { iamt = 100; item_model = "models/e1/a_chromatic.dkm"; }
            else if (Q_stristr(classname, "plastisteel")) { iamt = 50;  item_model = "models/e1/a_plastile.dkm"; }
            else if (Q_stristr(classname, "black"))     { iamt = 100; item_model = "models/e3/a_blackchest.dkm"; }
            else                                         { iamt = 50;  item_model = "models/e3/a_chest.dkm"; }
            if (!FS_FileExists(item_model))
                item_model = "models/e1/a_chromatic.dkm";
        } else if (!Q_stricmp(classname, "item_power_boost")) {
            ik = DK_ITEM_BOOST_POWER; item_model = "models/global/a_pwrb.dkm";
        } else if (!Q_stricmp(classname, "item_attack_boost")) {
            ik = DK_ITEM_BOOST_ATTACK; item_model = "models/global/a_atkb.dkm";
        } else if (!Q_stricmp(classname, "item_speed_boost")) {
            ik = DK_ITEM_BOOST_SPEED; item_model = "models/global/a_spdb.dkm";
        } else if (!Q_stricmp(classname, "item_acro_boost")) {
            ik = DK_ITEM_BOOST_ACRO; item_model = "models/global/a_acrb.dkm";
        } else if (!Q_stricmp(classname, "item_vita_boost")) {
            ik = DK_ITEM_BOOST_VITALITY; item_model = "models/global/a_vtlb.dkm";
        } else if (!Q_stricmpn(classname, "weapon_", 7)) {
            int wid = DK_FindWeaponByClassname(classname);
            if (wid != DK_WEAP_NONE) {
                ik = DK_ITEM_WEAPON;
                iwid = wid;
                item_model = dk_game.weapons[wid].info.world_model;
            }
        } else if (!Q_stricmpn(classname, "ammo_", 5)) {
            int wid = DK_FindWeaponByAmmoClassname(classname);
            if (wid != DK_WEAP_NONE) {
                ik = DK_ITEM_AMMO;
                iwid = wid;
                iamt = max(8, dk_game.weapons[wid].initial_ammo / 2);
                item_model = dk_game.weapons[wid].info.ammo_model;
                if (!item_model || !FS_FileExists(item_model))
                    item_model = dk_game.weapons[wid].info.world_model;
            }
        }

        if (ik != 0 && item_model) {
            int midx = DK_SafeModelIndex(item_model);
            if (midx) {
                ent->kind = DK_ENT_ITEM;
                ent->item_kind = ik;
                ent->item_weapon_id = iwid;
                ent->item_amount = iamt;
                ent->e.s.modelindex = midx;
                ent->e.s.effects = EF_ROTATE;
                ent->e.solid = SOLID_TRIGGER;
                VectorSet(ent->e.mins, -16.0f, -16.0f, -16.0f);
                VectorSet(ent->e.maxs,  16.0f,  16.0f,  24.0f);
                ent->touch = DK_ItemTouch;
                dk_gi.linkentity(&ent->e);
                return;
            }
        }
    }

    /* Monsters & Sidekicks from aidata.vsc */
    if (!Q_stricmpn(classname, "monster_", 8) ||
        !Q_stricmp(classname, "superfly") ||
        !Q_stricmp(classname, "mikiko")) {
        const dk_ai_def_t *def = DK_FindAIDef(classname);
        if (!def) {
            DK_FreeEdict(ent);
            return;
        }
        int midx = DK_SafeModelIndex(def->model_path);
        if (!midx) {
            DK_FreeEdict(ent);
            return;
        }
        if (dk_deathmatch && dk_deathmatch->integer && !def->sidekick) {
            DK_FreeEdict(ent);
            return;
        }
        ent->kind = def->sidekick ? DK_ENT_SIDEKICK : DK_ENT_MONSTER;
        ent->ai_is_superfly = !Q_stricmp(classname, "superfly");
        ent->ai_is_mikiko = !Q_stricmp(classname, "mikiko");
        ent->e.s.modelindex = midx;
        ent->e.s.scale = def->scale;
        VectorScale(def->mins, def->scale, ent->e.mins);
        VectorScale(def->maxs, def->scale, ent->e.maxs);
        ent->e.solid = SOLID_BBOX;
        ent->e.svflags = SVF_MONSTER;
        ent->takedamage = true;
        ent->health = ent->max_health = def->health;
        ent->ai_walk_speed = def->walk_speed;
        ent->ai_run_speed = def->run_speed;
        ent->ai_attack_dist = def->attack_dist;
        ent->ai_flying = def->flying;
        ent->snd_sight = DK_SafeSoundIndex(def->sight_sound);
        ent->seqs = DK_GetModelSeqs(def->model_path);
        if (ent->seqs)
            DK_SetAnimSeq(ent, ent->seqs->amba);
        if (!def->flying)
            DK_DropToFloor(ent);
        ent->think = def->sidekick ? DK_SidekickThink : DK_MonsterThink;
        ent->die = DK_MonsterDie;
        ent->nextthink = dk_level.time + 0.2f + (float)(ent->e.s.number & 7) * 0.05f;
        dk_gi.linkentity(&ent->e);
        if (ent->kind == DK_ENT_MONSTER)
            dk_level.monsters_total++;
        return;
    }

    /* Unrecognized entity class — clean up silently */
    DK_FreeEdict(ent);
}

void DK_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    (void)spawnpoint;

    /* Reset level state and non-client edicts */
    memset(&dk_level, 0, sizeof(dk_level));
    Q_strlcpy(dk_level.mapname, mapname ? mapname : "", sizeof(dk_level.mapname));
    dk_level.episode = 1;
    dk_level.time = 0.0f;
    dk_level.framenum = 0;

    for (int i = dk_game.maxclients + 1; i < DK_MAX_EDICTS; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (ent->e.inuse)
            dk_gi.unlinkentity(&ent->e);
        memset(ent, 0, sizeof(*ent));
        ent->e.s.number = i;
    }
    dk_ge.num_edicts = (uint32_t)(dk_game.maxclients + 1);

    /* Ensure tables are loaded */
    if (!dk_game.num_ai_defs && !dk_game.num_deco_defs)
        DK_LoadTables();

    /* Parse BSP entity string */
    const char *p = entstring;
    while (p && *p) {
        char *tok = COM_Parse(&p);
        if (!tok[0])
            break;
        if (strcmp(tok, "{") != 0)
            continue;

        dk_kv_t kvs[DK_MAX_KV_PAIRS];
        int nkv = 0;
        while (p && *p) {
            char *key = COM_Parse(&p);
            if (!key[0] || !strcmp(key, "}"))
                break;
            char key_copy[64];
            Q_strlcpy(key_copy, key, sizeof(key_copy));
            char *val = COM_Parse(&p);
            if (nkv < DK_MAX_KV_PAIRS) {
                Q_strlcpy(kvs[nkv].key, key_copy, sizeof(kvs[nkv].key));
                Q_strlcpy(kvs[nkv].val, val, sizeof(kvs[nkv].val));
                nkv++;
            }
        }

        if (nkv > 0)
            DK_SpawnSingleEntity(kvs, nkv);
    }

    /* Precache episode weapons, the Daikatana, and sidekick models up front */
    for (int i = 1; i < DK_WEAP_COUNT; i++) {
        const dk_weapon_static_t *wi = DK_GetStaticWeaponInfo(i);
        if (wi && (wi->episode == dk_level.episode || wi->episode == 0)) {
            if (wi->view_model && FS_FileExists(wi->view_model))
                DK_SafeModelIndex(wi->view_model);
        }
    }
    if (FS_FileExists("models/global/m_superfly.dkm"))
        DK_SafeModelIndex("models/global/m_superfly.dkm");
    if (FS_FileExists("models/global/m_mikiko.dkm"))
        DK_SafeModelIndex("models/global/m_mikiko.dkm");

    Com_DPrintf("Daikatana SpawnEntities(%s): ep=%d sky=%s edicts=%u monsters=%d secrets=%d\n",
                dk_level.mapname, dk_level.episode, dk_level.sky,
                dk_ge.num_edicts, dk_level.monsters_total, dk_level.secrets_total);
}

void DK_TouchTriggers(dk_edict_t *ent)
{
    if (!ent || !ent->e.inuse)
        return;

    edict_t *list[64];
    size_t count = dk_gi.BoxEdicts(ent->e.absmin, ent->e.absmax, list, q_countof(list),
                                   AREA_TRIGGERS, NULL, NULL);
    for (size_t i = 0; i < count; i++) {
        dk_edict_t *hit = (dk_edict_t *)list[i];
        if (!hit->e.inuse || hit == ent || !hit->touch)
            continue;
        hit->touch(hit, ent);
    }

    /* Also check nearby solid doors/buttons/healthtrees within slight expansion */
    vec3_t emin, emax;
    VectorCopy(ent->e.absmin, emin);
    VectorCopy(ent->e.absmax, emax);
    for (int k = 0; k < 3; k++) {
        emin[k] -= 8.0f;
        emax[k] += 8.0f;
    }
    count = dk_gi.BoxEdicts(emin, emax, list, q_countof(list), AREA_SOLID, NULL, NULL);
    for (size_t i = 0; i < count; i++) {
        dk_edict_t *hit = (dk_edict_t *)list[i];
        if (!hit->e.inuse || hit == ent)
            continue;
        if (hit->touch)
            hit->touch(hit, ent);
    }
}

dk_edict_t *DK_FindSpawnPoint(bool deathmatch, const char *targetname)
{
    dk_edict_t *fallback = NULL;
    dk_edict_t *dm_spots[64];
    int dm_count = 0;

    for (uint32_t i = (uint32_t)(dk_game.maxclients + 1); i < dk_ge.num_edicts; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (!ent->e.inuse || ent->kind != DK_ENT_SPAWN_POINT)
            continue;

        if (deathmatch) {
            if (!Q_stricmp(ent->classname, "info_player_deathmatch")) {
                if (dm_count < (int)q_countof(dm_spots))
                    dm_spots[dm_count++] = ent;
            }
            if (!fallback)
                fallback = ent;
        } else {
            if (!Q_stricmp(ent->classname, "info_player_start")) {
                if (targetname && targetname[0] && ent->targetname[0] &&
                    !Q_stricmp(ent->targetname, targetname))
                    return ent;
                if (ent->targetname[0] && !Q_stricmp(ent->targetname, "primary"))
                    return ent;
                if (!fallback)
                    fallback = ent;
            } else if (!fallback) {
                fallback = ent;
            }
        }
    }

    if (deathmatch && dm_count > 0)
        return dm_spots[Q_rand() % dm_count];

    return fallback;
}

void DK_RunEntities(void)
{
    for (uint32_t i = 1; i < dk_ge.num_edicts; i++) {
        dk_edict_t *ent = &dk_game.edicts[i];
        if (!ent->e.inuse)
            continue;
        if (ent->kind != DK_ENT_PLAYER)
            VectorCopy(ent->e.s.origin, ent->e.s.old_origin);
        if (ent->think && ent->nextthink > 0.0f && dk_level.time >= ent->nextthink) {
            ent->nextthink = 0.0f;
            ent->think(ent);
        }
    }

    if (dk_level.intermission && dk_level.nextmap[0] &&
        dk_level.time >= dk_level.changelevel_time) {
        if (DK_IsSafeMapName(dk_level.nextmap)) {
            char cmd[128];
            Q_snprintf(cmd, sizeof(cmd), "gamemap \"%s\"\n", dk_level.nextmap);
            dk_gi.AddCommandString(cmd);
        }
        dk_level.nextmap[0] = '\0';
    }
}
