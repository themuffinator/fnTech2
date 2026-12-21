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

static float DK_PowerDamageMult(const dk_client_t *cl)
{
    return 1.0f + 0.15f * (float)Q_clip(cl->boost_power, 0, 5);
}

static float DK_AttackRateMult(const dk_client_t *cl)
{
    return 1.0f / (1.0f + 0.10f * (float)Q_clip(cl->boost_attack, 0, 5));
}

static const char *DK_ResolveViewModelPath(int weapon_id)
{
    const dk_weapon_static_t *info = DK_GetStaticWeaponInfo(weapon_id);
    if (info->view_model && FS_FileExists(info->view_model))
        return info->view_model;
    if (weapon_id == DK_WEAP_DAIKATANA && FS_FileExists("models/e1/w_daikatana.dkm"))
        return "models/e1/w_daikatana.dkm";
    if (FS_FileExists("models/global/w_daikatana.dkm"))
        return "models/global/w_daikatana.dkm";
    if (FS_FileExists("models/e1/w_ionblaster.dkm"))
        return "models/e1/w_ionblaster.dkm";
    if (FS_FileExists("models/e1/w_tglove.dkm"))
        return "models/e1/w_tglove.dkm";
    return NULL;
}

void DK_SetWeaponViewModel(dk_edict_t *player, int weapon_id)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl)
        return;

    const char *vm = DK_ResolveViewModelPath(weapon_id);
    if (!vm) {
        cl->base.ps.gunindex = 0;
        cl->base.ps.gunframe = 0;
        return;
    }

    cl->base.ps.gunindex = DK_SafeModelIndex(vm);
    const dk_model_seqs_t *seqs = DK_GetModelSeqs(vm);
    if (seqs) {
        cl->weapon_seq_start = seqs->amba.start;
        cl->weapon_seq_end = seqs->amba.end;
        cl->weapon_frame = seqs->amba.start;
    } else {
        cl->weapon_seq_start = 0;
        cl->weapon_seq_end = 0;
        cl->weapon_frame = 0;
    }
    cl->base.ps.gunframe = cl->weapon_frame;
}

void DK_GiveDefaultWeapons(dk_edict_t *player, int episode)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl)
        return;

    int start_weap = DK_WEAP_DISRUPTOR;
    switch (episode) {
    case 2:
        start_weap = DK_WEAP_DISCUS;
        cl->owned_weapons |= BIT(DK_WEAP_DAIKATANA);
        break;
    case 3:
        start_weap = DK_WEAP_SILVERCLAW;
        cl->owned_weapons |= BIT(DK_WEAP_DAIKATANA);
        break;
    case 4:
        start_weap = DK_WEAP_GLOCK;
        cl->owned_weapons |= BIT(DK_WEAP_DAIKATANA);
        cl->ammo[DK_WEAP_GLOCK] = max(cl->ammo[DK_WEAP_GLOCK], 24);
        break;
    default:
        start_weap = DK_WEAP_DISRUPTOR;
        break;
    }

    cl->owned_weapons |= BIT(start_weap);
    if (dk_deathmatch && dk_deathmatch->integer) {
        cl->owned_weapons |= BIT(DK_WEAP_DAIKATANA);
        if (episode == 1) {
            cl->owned_weapons |= BIT(DK_WEAP_IONBLASTER);
            cl->ammo[DK_WEAP_IONBLASTER] = max(cl->ammo[DK_WEAP_IONBLASTER], 40);
            start_weap = DK_WEAP_IONBLASTER;
        }
    }

    cl->weapon = start_weap;
    cl->pending_weapon = DK_WEAP_NONE;
    cl->weapon_state = DK_WEAP_STATE_RAISE;
    cl->weapon_time = dk_level.time + 0.25f;
    DK_SetWeaponViewModel(player, start_weap);
}

void DK_GiveAllWeapons(dk_edict_t *player)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl)
        return;

    int ep = Q_clip(dk_level.episode, 1, 4);
    for (int i = 1; i < DK_WEAP_COUNT; i++) {
        const dk_weapon_runtime_t *w = &dk_game.weapons[i];
        if (w->info.episode == ep || w->info.episode == 0) {
            cl->owned_weapons |= BIT(i);
            if (w->ammo_max > 0)
                cl->ammo[i] = w->ammo_max;
        }
    }
    cl->health = cl->max_health;
    cl->armor = cl->max_armor;
    cl->savegems = max(cl->savegems, 5);
}

void DK_SelectWeapon(dk_edict_t *player, int weapon_id)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl || cl->dead)
        return;
    if (weapon_id <= DK_WEAP_NONE || weapon_id >= DK_WEAP_COUNT)
        return;
    if (!(cl->owned_weapons & BIT(weapon_id)))
        return;
    if (cl->weapon == weapon_id && cl->pending_weapon == DK_WEAP_NONE)
        return;

    cl->pending_weapon = weapon_id;
    if (cl->weapon_state == DK_WEAP_STATE_READY) {
        cl->weapon_state = DK_WEAP_STATE_LOWER;
        cl->weapon_time = dk_level.time + 0.15f;
    }
}

void DK_SelectSlot(dk_edict_t *player, int slot)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl)
        return;

    int id = DK_FindWeaponForEpisodeSlot(dk_level.episode, slot);
    if (id != DK_WEAP_NONE && (cl->owned_weapons & BIT(id))) {
        DK_SelectWeapon(player, id);
        return;
    }
    if (slot == 6 && (cl->owned_weapons & BIT(DK_WEAP_DAIKATANA))) {
        DK_SelectWeapon(player, DK_WEAP_DAIKATANA);
    }
}

void DK_CycleWeapon(dk_edict_t *player, int dir)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl || !cl->owned_weapons)
        return;

    int cur = cl->pending_weapon ? cl->pending_weapon : cl->weapon;
    if (cur <= DK_WEAP_NONE || cur >= DK_WEAP_COUNT)
        cur = 1;

    int step = dir >= 0 ? 1 : -1;
    for (int n = 1; n < DK_WEAP_COUNT; n++) {
        int cand = cur + step * n;
        while (cand >= DK_WEAP_COUNT) cand -= (DK_WEAP_COUNT - 1);
        while (cand < 1)              cand += (DK_WEAP_COUNT - 1);
        if (cl->owned_weapons & BIT(cand)) {
            DK_SelectWeapon(player, cand);
            return;
        }
    }
}

static void DK_SendTempEntityPos(int te, const vec3_t pos, const vec3_t normal)
{
    dk_gi.WriteByte(svc_temp_entity);
    dk_gi.WriteByte(te);
    dk_gi.WritePosition(pos);
    if (normal)
        dk_gi.WriteDir(normal);
    dk_gi.multicast(pos, MULTICAST_PVS, false);
}

static void DK_SendTempEntityBeam(int te, const vec3_t start, const vec3_t end)
{
    dk_gi.WriteByte(svc_temp_entity);
    dk_gi.WriteByte(te);
    dk_gi.WritePosition(start);
    dk_gi.WritePosition(end);
    dk_gi.multicast(start, MULTICAST_PHS, false);
}

static void DK_SendMuzzleFlash(dk_edict_t *player, int weapon_id)
{
    int mz = -1;
    switch (weapon_id) {
    case DK_WEAP_IONBLASTER:
    case DK_WEAP_TRIDENT:
    case DK_WEAP_VENOMOUS:
        mz = MZ_BLASTER2;
        break;
    case DK_WEAP_C4:
    case DK_WEAP_SUNFLARE:
    case DK_WEAP_STAVROS:
        mz = MZ_GRENADE;
        break;
    case DK_WEAP_SHOTCYCLER:
    case DK_WEAP_SLUGGER:
        mz = MZ_SSHOTGUN;
        break;
    case DK_WEAP_SIDEWINDER:
    case DK_WEAP_BALLISTA:
        mz = MZ_ROCKET;
        break;
    case DK_WEAP_SHOCKWAVE:
    case DK_WEAP_WYNDRAX:
    case DK_WEAP_NIGHTMARE:
        mz = MZ_BFG;
        break;
    case DK_WEAP_ZEUS:
    case DK_WEAP_NOVABEAM:
    case DK_WEAP_METAMASER:
    case DK_WEAP_KINETICORE:
        mz = MZ_RAILGUN;
        break;
    case DK_WEAP_GLOCK:
    case DK_WEAP_BOLTER:
        mz = MZ_MACHINEGUN;
        break;
    case DK_WEAP_RIPGUN:
        mz = MZ_CHAINGUN2;
        break;
    case DK_WEAP_DISCUS:
        mz = MZ_BLASTER;
        break;
    default:
        return; /* Pure melee weapons (Disruptor, Hammer, Silverclaw, Daikatana) skip gun flash */
    }
    dk_gi.WriteByte(svc_muzzleflash);
    dk_gi.WriteShort(player->e.s.number);
    dk_gi.WriteByte(mz);
    dk_gi.multicast(player->e.s.origin, MULTICAST_PVS, false);
}

static int DK_ExplosionTEForWeapon(int weapon_id)
{
    switch (weapon_id) {
    case DK_WEAP_SHOCKWAVE:
    case DK_WEAP_WYNDRAX:
    case DK_WEAP_NIGHTMARE:
        return TE_PLASMA_EXPLOSION;
    case DK_WEAP_C4:
    case DK_WEAP_SUNFLARE:
    case DK_WEAP_STAVROS:
        return TE_GRENADE_EXPLOSION;
    case DK_WEAP_SIDEWINDER:
    case DK_WEAP_BALLISTA:
        return TE_ROCKET_EXPLOSION;
    default:
        return TE_EXPLOSION1;
    }
}

static int DK_ImpactTEForWeapon(int weapon_id)
{
    switch (weapon_id) {
    case DK_WEAP_IONBLASTER:
    case DK_WEAP_TRIDENT:
    case DK_WEAP_KINETICORE:
        return TE_BLUEHYPERBLASTER_2;
    case DK_WEAP_VENOMOUS:
        return TE_BLASTER2;
    default:
        return TE_BLASTER;
    }
}

static void DK_VecToAngles(const vec3_t v, vec3_t angles)
{
    float yaw, pitch;
    if (v[1] == 0.0f && v[0] == 0.0f) {
        yaw = 0.0f;
        pitch = (v[2] > 0.0f) ? 90.0f : 270.0f;
    } else {
        yaw = atan2f(v[1], v[0]) * (180.0f / M_PIf);
        if (yaw < 0.0f)
            yaw += 360.0f;
        float forward = sqrtf(v[0] * v[0] + v[1] * v[1]);
        pitch = atan2f(v[2], forward) * (180.0f / M_PIf);
        if (pitch < 0.0f)
            pitch += 360.0f;
    }
    angles[0] = -pitch;
    angles[1] = yaw;
    angles[2] = 0.0f;
}

static void DK_ProjThink(dk_edict_t *self)
{
    if (dk_level.time >= self->remove_time) {
        if (self->splash_radius > 0.0f) {
            DK_RadiusDamage(self, self->attacker, (float)self->damage, NULL, self->splash_radius);
            DK_SendTempEntityPos(DK_ExplosionTEForWeapon(self->proj_weapon_id), self->e.s.origin, NULL);
        }
        DK_FreeEdict(self);
        return;
    }

    vec3_t next_pos;
    VectorMA(self->e.s.origin, DK_FRAMETIME, self->velocity, next_pos);

    /* Apply light gravity to grenade-like weapons (C4, Sunflare, Stavros) */
    if (self->proj_weapon_id == DK_WEAP_C4 ||
        self->proj_weapon_id == DK_WEAP_SUNFLARE ||
        self->proj_weapon_id == DK_WEAP_STAVROS) {
        self->velocity[2] -= 300.0f * DK_FRAMETIME;
    }

    trace_t tr = dk_gi.trace(self->e.s.origin, self->e.mins, self->e.maxs,
                             next_pos, self->e.owner, MASK_SHOT);
    VectorCopy(tr.endpos, self->e.s.origin);
    dk_gi.linkentity(&self->e);

    if (tr.fraction < 1.0f) {
        dk_edict_t *hit = (dk_edict_t *)tr.ent;
        if (hit && hit->takedamage) {
            vec3_t dir;
            VectorCopy(self->velocity, dir);
            VectorNormalize(dir);
            DK_Damage(hit, self, self->attacker, dir, tr.endpos, self->damage, 60.0f);
            if (self->splash_radius > 0.0f) {
                DK_RadiusDamage(self, self->attacker, (float)self->damage * 0.75f,
                                hit, self->splash_radius);
                DK_SendTempEntityPos(DK_ExplosionTEForWeapon(self->proj_weapon_id), tr.endpos, NULL);
            } else {
                DK_SendTempEntityPos(DK_ImpactTEForWeapon(self->proj_weapon_id), tr.endpos, tr.plane.normal);
            }
            DK_FreeEdict(self);
            return;
        }

        /* Ion Blaster & Discus ricochet off walls */
        if (self->bounces_left > 0 && !(tr.surface && (tr.surface->flags & SURF_SKY))) {
            self->bounces_left--;
            float backoff = DotProduct(self->velocity, tr.plane.normal) * 2.0f;
            for (int k = 0; k < 3; k++)
                self->velocity[k] -= tr.plane.normal[k] * backoff;
            DK_VecToAngles(self->velocity, self->e.s.angles);
            DK_SendTempEntityPos(TE_SPARKS, tr.endpos, tr.plane.normal);
            self->nextthink = dk_level.time + DK_FRAMETIME;
            return;
        }

        if (self->splash_radius > 0.0f && !(tr.surface && (tr.surface->flags & SURF_SKY))) {
            DK_RadiusDamage(self, self->attacker, (float)self->damage, NULL, self->splash_radius);
            DK_SendTempEntityPos(DK_ExplosionTEForWeapon(self->proj_weapon_id), tr.endpos, NULL);
        } else if (!(tr.surface && (tr.surface->flags & SURF_SKY))) {
            DK_SendTempEntityPos(DK_ImpactTEForWeapon(self->proj_weapon_id), tr.endpos, tr.plane.normal);
        }
        DK_FreeEdict(self);
        return;
    }

    self->nextthink = dk_level.time + DK_FRAMETIME;
}

static void DK_FireProjectile(dk_edict_t *player, const dk_weapon_runtime_t *w,
                              const vec3_t start, const vec3_t dir, int damage)
{
    dk_edict_t *proj = DK_SpawnEdict();
    if (!proj)
        return;

    proj->kind = DK_ENT_PROJECTILE;
    Q_strlcpy(proj->classname, "dk_projectile", sizeof(proj->classname));
    proj->e.owner = &player->e;
    proj->attacker = player;
    proj->e.solid = SOLID_NOT;
    proj->e.svflags = SVF_PROJECTILE;
    VectorSet(proj->e.mins, -4.0f, -4.0f, -4.0f);
    VectorSet(proj->e.maxs,  4.0f,  4.0f,  4.0f);
    VectorCopy(start, proj->e.s.origin);
    VectorCopy(start, proj->e.s.old_origin);
    DK_VecToAngles(dir, proj->e.s.angles);

    float spd = w->speed > 100.0f ? w->speed : 900.0f;
    VectorScale(dir, spd, proj->velocity);

    proj->damage = damage;
    proj->splash_radius = w->info.splash_radius;
    proj->proj_weapon_id = w->info.id;
    proj->remove_time = dk_level.time + max(2.0f, min(w->lifetime, 8.0f));
    proj->bounces_left = (w->info.id == DK_WEAP_IONBLASTER || w->info.id == DK_WEAP_DISCUS) ? 3 : 0;

    if (w->info.id == DK_WEAP_IONBLASTER || w->info.id == DK_WEAP_TRIDENT ||
        w->info.id == DK_WEAP_KINETICORE) {
        proj->e.s.effects = EF_BLUEHYPERBLASTER;
    } else if (w->info.id == DK_WEAP_SHOCKWAVE || w->info.id == DK_WEAP_WYNDRAX ||
               w->info.id == DK_WEAP_NIGHTMARE) {
        proj->e.s.effects = EF_BFG | EF_ANIM_ALLFAST;
    } else if (w->info.id == DK_WEAP_VENOMOUS) {
        proj->e.s.effects = EF_PLASMA | EF_ANIM_ALLFAST;
    } else if (w->info.id == DK_WEAP_SIDEWINDER || w->info.id == DK_WEAP_C4 ||
               w->info.id == DK_WEAP_STAVROS || w->info.id == DK_WEAP_SUNFLARE ||
               w->info.id == DK_WEAP_BALLISTA) {
        proj->e.s.effects = EF_ROCKET;
    } else {
        proj->e.s.effects = EF_BLASTER;
    }

    const char *pmodel = "models/global/we_ioexp.dkm";
    if (w->info.id == DK_WEAP_DISCUS && FS_FileExists("models/e2/a_disk.dkm"))
        pmodel = "models/e2/a_disk.dkm";
    else if (FS_FileExists("models/global/we_expball.dkm"))
        pmodel = "models/global/we_expball.dkm";
    proj->e.s.modelindex = DK_SafeModelIndex(pmodel);

    proj->think = DK_ProjThink;
    proj->nextthink = dk_level.time + DK_FRAMETIME;
    dk_gi.linkentity(&proj->e);
}

static void DK_FireCurrentWeapon(dk_edict_t *player)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl || cl->weapon <= DK_WEAP_NONE || cl->weapon >= DK_WEAP_COUNT)
        return;

    const dk_weapon_runtime_t *w = &dk_game.weapons[cl->weapon];
    if (w->ammo_per_use > 0 && w->info.ammo_classname) {
        if (cl->ammo[cl->weapon] < w->ammo_per_use) {
            int snd = DK_SafeSoundIndex("global/we_noammo.wav");
            if (snd)
                dk_gi.sound(&player->e, CHAN_WEAPON, snd, 1.0f, ATTN_NORM, 0.0f);
            DK_CycleWeapon(player, 1);
            return;
        }
        cl->ammo[cl->weapon] -= w->ammo_per_use;
    }

    int fire_snd = DK_SafeSoundIndex(w->info.fire_sound);
    if (!fire_snd)
        fire_snd = DK_SafeSoundIndex("global/we_zapa.wav");
    if (fire_snd)
        dk_gi.sound(&player->e, CHAN_WEAPON, fire_snd, 1.0f, ATTN_NORM, 0.0f);
    DK_SendMuzzleFlash(player, cl->weapon);

    vec3_t forward, right, up, start;
    AngleVectors(cl->v_angle, forward, right, up);
    VectorCopy(player->e.s.origin, start);
    start[2] += cl->base.ps.viewoffset[2];
    VectorMA(start, 14.0f, forward, start);

    int damage = (int)((float)w->damage * DK_PowerDamageMult(cl));
    if (damage < 1)
        damage = 1;

    if (w->info.fire_mode == DK_FIRE_MELEE) {
        vec3_t end;
        VectorMA(start, max(w->range, 88.0f), forward, end);
        trace_t tr = dk_gi.trace(start, NULL, NULL, end, &player->e, MASK_SHOT);
        if (tr.fraction < 1.0f) {
            dk_edict_t *hit = (dk_edict_t *)tr.ent;
            if (hit && hit->takedamage) {
                DK_Damage(hit, player, player, forward, tr.endpos, damage, 80.0f);
                int hit_snd = DK_SafeSoundIndex("global/m_swordhita.wav");
                if (hit_snd)
                    dk_gi.sound(&player->e, CHAN_AUTO, hit_snd, 1.0f, ATTN_NORM, 0.0f);
            } else {
                DK_SendTempEntityPos(TE_SPARKS, tr.endpos, tr.plane.normal);
            }
            if (w->info.splash_radius > 0.0f)
                DK_RadiusDamageAt(tr.endpos, player, player, (float)damage * 0.6f, player, w->info.splash_radius);
        }
    } else if (w->info.fire_mode == DK_FIRE_HITSCAN || w->info.fire_mode == DK_FIRE_BEAM) {
        int pellets = max(1, w->info.pellets);
        int per_pellet = max(1, damage / pellets);
        float spread = pellets > 1 ? 0.065f : 0.01f;
        for (int p = 0; p < pellets; p++) {
            vec3_t dir, end;
            float rx = ((float)(Q_rand() & 1023) / 511.5f - 1.0f) * spread;
            float ry = ((float)(Q_rand() & 1023) / 511.5f - 1.0f) * spread;
            VectorCopy(forward, dir);
            VectorMA(dir, rx, right, dir);
            VectorMA(dir, ry, up, dir);
            VectorNormalize(dir);
            VectorMA(start, max(w->range, 1024.0f), dir, end);

            trace_t tr = dk_gi.trace(start, NULL, NULL, end, &player->e, MASK_SHOT);
            if (w->info.fire_mode == DK_FIRE_BEAM) {
                int beam_te = (w->info.id == DK_WEAP_ZEUS || w->info.id == DK_WEAP_NOVABEAM)
                    ? TE_RAILTRAIL2 : TE_RAILTRAIL;
                DK_SendTempEntityBeam(beam_te, start, tr.endpos);
            }
            if (tr.fraction < 1.0f) {
                dk_edict_t *hit = (dk_edict_t *)tr.ent;
                if (hit && hit->takedamage) {
                    DK_Damage(hit, player, player, dir, tr.endpos, per_pellet, 25.0f);
                } else if (!(tr.surface && (tr.surface->flags & SURF_SKY))) {
                    int impact_te = (w->info.fire_mode == DK_FIRE_BEAM) ? TE_ELECTRIC_SPARKS
                                    : (pellets > 1 ? TE_SHOTGUN : TE_GUNSHOT);
                    DK_SendTempEntityPos(impact_te, tr.endpos, tr.plane.normal);
                }
                if (w->info.splash_radius > 0.0f) {
                    DK_RadiusDamageAt(tr.endpos, player, player, (float)damage * 0.6f, hit, w->info.splash_radius);
                    DK_SendTempEntityPos(DK_ExplosionTEForWeapon(w->info.id), tr.endpos, NULL);
                }
            }
        }
    } else {
        DK_FireProjectile(player, w, start, forward, damage);
    }

    /* Switch viewmodel into shoot sequence */
    const char *vm = DK_ResolveViewModelPath(cl->weapon);
    const dk_model_seqs_t *seqs = vm ? DK_GetModelSeqs(vm) : NULL;
    if (seqs) {
        cl->weapon_seq_start = seqs->shoota.start;
        cl->weapon_seq_end = seqs->shoota.end;
        cl->weapon_frame = seqs->shoota.start;
    }
    cl->weapon_state = DK_WEAP_STATE_FIRE;
    cl->weapon_time = dk_level.time + max(0.10f, w->info.fire_interval * DK_AttackRateMult(cl));
    cl->base.ps.kick_angles[0] = -1.5f;
}

void DK_ThinkWeapon(dk_edict_t *player, bool attack_held)
{
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (!cl || cl->dead)
        return;

    /* Advance current viewmodel frame */
    if (cl->weapon_seq_end > cl->weapon_seq_start) {
        cl->weapon_frame++;
        if (cl->weapon_frame > cl->weapon_seq_end) {
            if (cl->weapon_state == DK_WEAP_STATE_READY)
                cl->weapon_frame = cl->weapon_seq_start;
            else
                cl->weapon_frame = cl->weapon_seq_end;
        }
    }

    switch (cl->weapon_state) {
    case DK_WEAP_STATE_RAISE:
        if (dk_level.time >= cl->weapon_time) {
            cl->weapon_state = DK_WEAP_STATE_READY;
            const char *vm = DK_ResolveViewModelPath(cl->weapon);
            const dk_model_seqs_t *seqs = vm ? DK_GetModelSeqs(vm) : NULL;
            if (seqs) {
                cl->weapon_seq_start = seqs->amba.start;
                cl->weapon_seq_end = seqs->amba.end;
                cl->weapon_frame = seqs->amba.start;
            }
        }
        break;

    case DK_WEAP_STATE_LOWER:
        if (dk_level.time >= cl->weapon_time) {
            if (cl->pending_weapon != DK_WEAP_NONE) {
                cl->weapon = cl->pending_weapon;
                cl->pending_weapon = DK_WEAP_NONE;
                DK_SetWeaponViewModel(player, cl->weapon);
            }
            cl->weapon_state = DK_WEAP_STATE_RAISE;
            cl->weapon_time = dk_level.time + 0.18f;
        }
        break;

    case DK_WEAP_STATE_FIRE:
        if (dk_level.time >= cl->weapon_time) {
            if (cl->pending_weapon != DK_WEAP_NONE) {
                cl->weapon_state = DK_WEAP_STATE_LOWER;
                cl->weapon_time = dk_level.time + 0.15f;
            } else if (attack_held) {
                DK_FireCurrentWeapon(player);
            } else {
                cl->weapon_state = DK_WEAP_STATE_READY;
                const char *vm = DK_ResolveViewModelPath(cl->weapon);
                const dk_model_seqs_t *seqs = vm ? DK_GetModelSeqs(vm) : NULL;
                if (seqs) {
                    cl->weapon_seq_start = seqs->amba.start;
                    cl->weapon_seq_end = seqs->amba.end;
                    cl->weapon_frame = seqs->amba.start;
                }
            }
        }
        break;

    case DK_WEAP_STATE_READY:
    default:
        if (cl->pending_weapon != DK_WEAP_NONE) {
            cl->weapon_state = DK_WEAP_STATE_LOWER;
            cl->weapon_time = dk_level.time + 0.15f;
        } else if (attack_held) {
            DK_FireCurrentWeapon(player);
        }
        break;
    }

    cl->base.ps.gunframe = cl->weapon_frame;
}

void DK_AwardXP(dk_edict_t *player, int amount)
{
    if (!player || !player->e.client || amount <= 0)
        return;
    dk_client_t *cl = (dk_client_t *)player->e.client;
    cl->xp += amount;
    if (cl->xp > 32767)
        cl->xp = 32767;

    int new_level = min(25, cl->xp / 100);
    if (new_level > cl->xp_level) {
        int gained = new_level - cl->xp_level;
        cl->xp_level = new_level;
        cl->boost_points += gained;
        int snd = DK_SafeSoundIndex("global/skill_start.wav");
        if (snd)
            dk_gi.sound(&player->e, CHAN_AUTO, snd, 1.0f, ATTN_NONE, 0.0f);
        dk_gi.Client_Print(&player->e, PRINT_HIGH,
                           va("Level Up! Level %d (%d boost point%s available — use 'boost <power|attack|speed|acro|vitality>')\n",
                              cl->xp_level, cl->boost_points, cl->boost_points == 1 ? "" : "s"));
    }
}

void DK_ApplyBoost(dk_edict_t *player, const char *stat_name)
{
    if (!player || !player->e.client || !stat_name || !*stat_name)
        return;
    dk_client_t *cl = (dk_client_t *)player->e.client;
    if (cl->boost_points <= 0) {
        dk_gi.Client_Print(&player->e, PRINT_HIGH, "No boost points available.\n");
        return;
    }

    int *target = NULL;
    const char *label = NULL;
    if (!Q_stricmp(stat_name, "power") || !Q_stricmp(stat_name, "0")) {
        target = &cl->boost_power; label = "Power";
    } else if (!Q_stricmp(stat_name, "attack") || !Q_stricmp(stat_name, "1")) {
        target = &cl->boost_attack; label = "Attack";
    } else if (!Q_stricmp(stat_name, "speed") || !Q_stricmp(stat_name, "2")) {
        target = &cl->boost_speed; label = "Speed";
    } else if (!Q_stricmp(stat_name, "acro") || !Q_stricmp(stat_name, "3")) {
        target = &cl->boost_acro; label = "Acro";
    } else if (!Q_stricmp(stat_name, "vitality") || !Q_stricmp(stat_name, "vita") || !Q_stricmp(stat_name, "4")) {
        target = &cl->boost_vitality; label = "Vitality";
    } else {
        dk_gi.Client_Print(&player->e, PRINT_HIGH, "Usage: boost <power|attack|speed|acro|vitality>\n");
        return;
    }

    if (*target >= 5) {
        dk_gi.Client_Print(&player->e, PRINT_HIGH, va("%s is already maxed (5/5).\n", label));
        return;
    }

    (*target)++;
    cl->boost_points--;
    if (target == &cl->boost_vitality) {
        cl->max_health = 100 + cl->boost_vitality * 20;
        cl->health = min(cl->max_health, cl->health + 20);
        player->health = cl->health;
    }
    int snd = DK_SafeSoundIndex("global/skill_increase.wav");
    if (snd)
        dk_gi.sound(&player->e, CHAN_AUTO, snd, 1.0f, ATTN_NONE, 0.0f);
    dk_gi.Client_Print(&player->e, PRINT_HIGH, va("%s increased to %d/5.\n", label, *target));
}
