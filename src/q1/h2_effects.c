/*
===========================================================================
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/h2_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_net.h"
#include "client/enhanced_effects.h"
#include "common/common.h"
#include "common/math.h"
#include "common/sizebuf.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define H2_MAX_ACTIVE_EFFECTS 64

typedef struct {
    bool        active;
    uint8_t     handle;
    uint8_t     type;
    vec3_t      mins;
    vec3_t      maxs;
    vec3_t      org;
    vec3_t      dir;
    int         color;
    int         count;
    float       wait;
    double      next_emit;
    double      die;
} h2_client_effect_t;

static h2_client_effect_t h2_effects[H2_MAX_ACTIVE_EFFECTS];

void H2_CL_InitEffects(void)
{
    memset(h2_effects, 0, sizeof(h2_effects));
}

void H2_CL_ClearEffects(void)
{
    memset(h2_effects, 0, sizeof(h2_effects));
}

static h2_client_effect_t *H2_AllocEffect(uint8_t handle, uint8_t type)
{
    for (int i = 0; i < H2_MAX_ACTIVE_EFFECTS; i++) {
        if (h2_effects[i].active && h2_effects[i].handle == handle && handle != 0) {
            memset(&h2_effects[i], 0, sizeof(h2_effects[i]));
            h2_effects[i].active = true;
            h2_effects[i].handle = handle;
            h2_effects[i].type = type;
            return &h2_effects[i];
        }
    }
    for (int i = 0; i < H2_MAX_ACTIVE_EFFECTS; i++) {
        if (!h2_effects[i].active) {
            memset(&h2_effects[i], 0, sizeof(h2_effects[i]));
            h2_effects[i].active = true;
            h2_effects[i].handle = handle;
            h2_effects[i].type = type;
            return &h2_effects[i];
        }
    }
    memset(&h2_effects[0], 0, sizeof(h2_effects[0]));
    h2_effects[0].active = true;
    h2_effects[0].handle = handle;
    h2_effects[0].type = type;
    return &h2_effects[0];
}

void H2_CL_ParseStartEffectMsg(sizebuf_t *msg)
{
    uint8_t handle = (uint8_t)SZ_ReadByte(msg);
    uint8_t type   = (uint8_t)SZ_ReadByte(msg);
    uint32_t fl    = q1_cl.protocol_flags;

    switch (type) {
    case H2_CE_RAIN: {
        vec3_t mins, maxs, size, dir;
        for (int i = 0; i < 3; i++) mins[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) maxs[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) size[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) dir[i]  = Q1_MSG_ReadCoord(msg, fl);
        int color = SZ_ReadShort(msg);
        int count = SZ_ReadShort(msg);
        float wait = SZ_ReadFloat(msg);
        (void)size;

        if (handle != 0) {
            h2_client_effect_t *ef = H2_AllocEffect(handle, type);
            VectorCopy(mins, ef->mins);
            VectorCopy(maxs, ef->maxs);
            VectorCopy(dir, ef->dir);
            ef->color = color & 0xff;
            ef->count = Q_clip(count, 1, 256);
            ef->wait  = (wait > 0.02f) ? wait : 0.1f;
            ef->next_emit = q1_cl.time;
            ef->die = 0.0; /* persistent until level change / endeffect */
        } else {
            Q1_CL_ParticleRain(mins, maxs, dir, Q_clip(count, 1, 128), color & 0xff, false);
        }
        break;
    }
    case H2_CE_SNOW: {
        vec3_t mins, maxs, dir;
        for (int i = 0; i < 3; i++) mins[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) maxs[i] = Q1_MSG_ReadCoord(msg, fl);
        int flags = SZ_ReadByte(msg);
        for (int i = 0; i < 3; i++) dir[i]  = Q1_MSG_ReadCoord(msg, fl);
        int count = SZ_ReadByte(msg);
        (void)flags;

        h2_client_effect_t *ef = H2_AllocEffect(handle, type);
        VectorCopy(mins, ef->mins);
        VectorCopy(maxs, ef->maxs);
        VectorCopy(dir, ef->dir);
        ef->color = 15;
        ef->count = Q_clip(count, 1, 128);
        ef->wait  = 0.1f;
        ef->next_emit = q1_cl.time;
        ef->die = 0.0;
        break;
    }
    case H2_CE_FOUNTAIN: {
        vec3_t org, ang, dir;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) ang[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) dir[i] = Q1_MSG_ReadCoord(msg, fl);
        int color = SZ_ReadShort(msg);
        int count = SZ_ReadByte(msg);
        (void)ang;

        h2_client_effect_t *ef = H2_AllocEffect(handle, type);
        VectorCopy(org, ef->org);
        VectorCopy(dir, ef->dir);
        ef->color = color & 0xff;
        ef->count = Q_clip(count, 1, 64);
        ef->wait  = 0.08f;
        ef->next_emit = q1_cl.time;
        ef->die = 0.0;
        break;
    }
    case H2_CE_QUAKE: {
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        float radius = SZ_ReadFloat(msg);
        (void)radius;
        h2_client_effect_t *ef = H2_AllocEffect(handle, type);
        VectorCopy(org, ef->org);
        ef->die = q1_cl.time + 2.0;
        break;
    }
    case H2_CE_WHITE_SMOKE:
    case H2_CE_GREEN_SMOKE:
    case H2_CE_GREY_SMOKE:
    case H2_CE_RED_SMOKE:
    case H2_CE_SLOW_WHITE_SMOKE:
    case H2_CE_TELESMK1:
    case H2_CE_TELESMK2:
    case H2_CE_GHOST:
    case H2_CE_REDCLOUD:
    case H2_CE_ACID_MUZZFL:
    case H2_CE_FLAMESTREAM:
    case H2_CE_FLAMEWALL:
    case H2_CE_FLAMEWALL2:
    case H2_CE_ONFIRE: {
        vec3_t org, dir;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) dir[i] = SZ_ReadFloat(msg);
        float flen = SZ_ReadFloat(msg);
        (void)flen;
        int col = 12;
        if (type == H2_CE_GREEN_SMOKE || type == H2_CE_ACID_MUZZFL) col = 272 & 0xff;
        else if (type == H2_CE_RED_SMOKE || type == H2_CE_REDCLOUD || type == H2_CE_ONFIRE ||
                 type == H2_CE_FLAMESTREAM || type == H2_CE_FLAMEWALL || type == H2_CE_FLAMEWALL2) col = 250;
        Q1_CL_RunParticleEffect(org, dir, col, 16);
        break;
    }
    case H2_CE_TELEPORTERBODY: {
        vec3_t org, dir;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) dir[i] = SZ_ReadFloat(msg);
        float alt = SZ_ReadFloat(msg);
        (void)alt;
        Q1_CL_TeleportSplash(org);
        Q1_CL_RunParticleEffect(org, dir, 210, 24);
        break;
    }
    case H2_CE_BONESHARD:
    case H2_CE_BONESHRAPNEL: {
        vec3_t org, vel, ang, avl;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        for (int i = 0; i < 3; i++) vel[i] = SZ_ReadFloat(msg);
        for (int i = 0; i < 3; i++) ang[i] = SZ_ReadFloat(msg);
        for (int i = 0; i < 3; i++) avl[i] = SZ_ReadFloat(msg);
        (void)ang; (void)avl;
        Q1_CL_RunParticleEffect(org, vel, 130, 12);
        break;
    }
    case H2_CE_CHUNK: {
        vec3_t org, dir;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        int chunk_type = SZ_ReadByte(msg);
        for (int i = 0; i < 3; i++) dir[i] = Q1_MSG_ReadCoord(msg, fl);
        int count = SZ_ReadByte(msg);
        static const byte kChunkColors[25] = {
            10, 12, 100, 16, 250, 224, 96, 272 & 0xff, 112, 104,
            144, 100, 16, 12, 16, 144, 15, 208, 216, 208,
            250, 272 & 0xff, 224, 272 & 0xff, 15
        };
        int col = (chunk_type >= 0 && chunk_type < 25) ? kChunkColors[chunk_type] : 12;
        Q1_CL_RunParticleEffect(org, dir, col, Q_clip(count * 3, 6, 96));
        break;
    }
    case H2_CE_GRAVITYWELL: {
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        int color = SZ_ReadShort(msg);
        float dur = SZ_ReadFloat(msg);
        (void)color; (void)dur;
        Q1_CL_BlobExplosion(org);
        break;
    }
    default: {
        /* Standard point-origin Hexen II effects (sparks, flashes, explosions) */
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        switch (type) {
        case H2_CE_BLUESPARK:
        case H2_CE_BLUE_FLASH:
        case H2_CE_SM_BLUE_FLASH:
        case H2_CE_ICEHIT:
            Q1_CL_SparkEffect(org, vec3_origin, 16);
            Q1_CL_CustomFlash(org, 160.0f, 0.25f, (vec3_t){ 0.3f, 0.5f, 1.0f });
            break;
        case H2_CE_YELLOWSPARK:
        case H2_CE_YELLOWRED_FLASH:
        case H2_CE_SM_WHITE_FLASH:
        case H2_CE_WHITE_FLASH:
            Q1_CL_SparkEffect(org, vec3_origin, 16);
            Q1_CL_CustomFlash(org, 180.0f, 0.25f, (vec3_t){ 1.0f, 0.9f, 0.5f });
            break;
        case H2_CE_REDSPARK:
        case H2_CE_RED_FLASH:
            if (R_EnhancedFX_IsEnabled()) {
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                CL_EnhancedFX_SpawnImpact(org, up, CL_FX_IMPACT_BLOOD, 0xe8, 24, 0);
            } else {
                Q1_CL_BloodEffect(org, vec3_origin, 16);
            }
            Q1_CL_CustomFlash(org, 160.0f, 0.25f, (vec3_t){ 1.0f, 0.25f, 0.2f });
            break;
        case H2_CE_GREENSPARK:
        case H2_CE_ACID_HIT:
        case H2_CE_ACID_SPLAT:
        case H2_CE_ACID_EXPL:
            if (R_EnhancedFX_IsEnabled()) {
                static const float acid_rgb[3] = { 0.28f, 1.0f, 0.25f };
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_CUSTOM_RGB, 0.85f, acid_rgb);
            } else {
                Q1_CL_RunParticleEffect(org, vec3_origin, 272 & 0xff, 24);
            }
            Q1_CL_CustomFlash(org, 160.0f, 0.3f, (vec3_t){ 0.25f, 1.0f, 0.25f });
            break;
        case H2_CE_TELEPORTERPUFFS:
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnTeleporter(org, CL_FX_TELEPORT_PLAYER);
            else
                Q1_CL_TeleportSplash(org);
            break;
        case H2_CE_BLUE_EXPLOSION:
        case H2_CE_MAGIC_MISSILE_EXPLOSION:
        case H2_CE_LBALL_EXPL:
        case H2_CE_LSHOCK:
            if (R_EnhancedFX_IsEnabled()) {
                static const float magic_rgb[3] = { 0.30f, 0.60f, 1.0f };
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_CUSTOM_RGB, 1.0f, magic_rgb);
            } else {
                Q1_CL_ExplosionRGB(org, (vec3_t){ 0.3f, 0.6f, 1.0f });
            }
            break;
        default:
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_ROCKET, 0.95f, NULL);
            else
                Q1_CL_ParticleExplosion(org);
            break;
        }
        break;
    }
    }
}

void H2_CL_ParseEndEffectMsg(sizebuf_t *msg)
{
    uint8_t handle = (uint8_t)SZ_ReadByte(msg);
    for (int i = 0; i < H2_MAX_ACTIVE_EFFECTS; i++) {
        if (h2_effects[i].active && h2_effects[i].handle == handle) {
            h2_effects[i].active = false;
        }
    }
}

void H2_CL_RunEffects(void)
{
    for (int i = 0; i < H2_MAX_ACTIVE_EFFECTS; i++) {
        h2_client_effect_t *ef = &h2_effects[i];
        if (!ef->active) continue;
        if (ef->die > 0.0 && q1_cl.time >= ef->die) {
            ef->active = false;
            continue;
        }
        if (ef->type == H2_CE_RAIN || ef->type == H2_CE_SNOW) {
            if (q1_cl.time >= ef->next_emit) {
                ef->next_emit = q1_cl.time + ef->wait;
                Q1_CL_ParticleRain(ef->mins, ef->maxs, ef->dir,
                                   Q_clip(ef->count / 4, 4, 64),
                                   ef->color, ef->type == H2_CE_SNOW);
            }
        } else if (ef->type == H2_CE_FOUNTAIN) {
            if (q1_cl.time >= ef->next_emit) {
                ef->next_emit = q1_cl.time + ef->wait;
                Q1_CL_RunParticleEffect(ef->org, ef->dir, ef->color, ef->count);
            }
        }
    }
}
