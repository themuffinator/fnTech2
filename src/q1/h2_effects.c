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
#include "q1/hw_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_net.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "common/common.h"
#include "common/math.h"
#include "common/sizebuf.h"
#include "renderer/material.h"
#include "renderer/presentation_fx.h"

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
        } else if (R_EnhancedFX_IsEnabled()) {
            R_Material_NotifyRainActivity((float)q1_cl.time);
            vec3_t mid;
            VectorAvg(mins, maxs, mid);
            CL_EnhancedFX_SpawnSpecial(mid, dir, CL_FX_SPECIAL_WEATHER_DROP,
                                       CL_FX_PACK_RGB(175, 200, 225), Q_clip(count, 4, 48), 1.0f, 0.0f);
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
        h2_client_effect_t *ef = H2_AllocEffect(handle, type);
        VectorCopy(org, ef->org);
        ef->wait = Q_clipf(radius > 0.0f ? radius : 400.0f, 64.0f, 2048.0f);
        ef->next_emit = q1_cl.time;
        ef->die = q1_cl.time + 2.0;
        IN_Gamepad_HapticExplosion(Distance(org, q1_cl.refdef_vieworg), ef->wait * 1.5f, 0.70f);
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
        float flen  = SZ_ReadFloat(msg);
        float frame = SZ_ReadFloat(msg);
        (void)flen;
        (void)frame;
        if (R_EnhancedFX_IsEnabled()) {
            if (type == H2_CE_FLAMESTREAM || type == H2_CE_FLAMEWALL ||
                type == H2_CE_FLAMEWALL2 || type == H2_CE_ONFIRE) {
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_FLAME_STREAM, 250, 18, 1.0f, 0.0f);
            } else if (type == H2_CE_ACID_MUZZFL) {
                /* Portal of Praevus Demoness Acid Rune corrosive emerald 3D muzzle flash + vapor */
                static const float acid_rgb[3] = { 0.34f, 1.0f, 0.24f };
                vec3_t mdir;
                VectorCopy(dir, mdir);
                if (VectorNormalize(mdir) < 1e-4f) {
                    AngleVectors(q1_cl.refdef_viewangles, mdir, NULL, NULL);
                }
                static cvar_t *cv_chase_active;
                if (!cv_chase_active)
                    cv_chase_active = Cvar_FindVar("chase_active");
                const bool near_local = (q1_cl.viewentity > 0 &&
                                         Distance(org, q1_cl.refdef_vieworg) < 72.0f &&
                                         !(cv_chase_active && cv_chase_active->integer));
                if (near_local) {
                    vec3_t fp_tip, fp_fwd, fp_right;
                    Q1_CL_GetViewmodelBarrelTip(fp_tip, fp_fwd, fp_right);
                    CL_EnhancedFX_SpawnMuzzleFlash(q1_cl.viewentity, 0, org, fp_fwd,
                                                   CL_FX_MUZZLE_MAGIC, acid_rgb, 1.06f,
                                                   CL_FX_MUZZLE_FIRST_PERSON | CL_FX_MUZZLE_THIRD_PERSON);
                    CL_EnhancedFX_TrackViewMuzzleFlash(q1_cl.viewentity, fp_tip, fp_fwd, fp_right, NULL);
                } else {
                    CL_EnhancedFX_SpawnMuzzleFlash(0, -1, org, mdir,
                                                   CL_FX_MUZZLE_MAGIC, acid_rgb, 1.04f,
                                                   CL_FX_MUZZLE_THIRD_PERSON);
                }
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_STEAM, CL_FX_PACK_RGB(90, 230, 80), 14, 48.0f, 0.0f);
            } else if (type == H2_CE_GREEN_SMOKE) {
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_STEAM, CL_FX_PACK_RGB(90, 230, 80), 16, 48.0f, 0.0f);
            } else if (type == H2_CE_RED_SMOKE || type == H2_CE_REDCLOUD) {
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_STEAM, CL_FX_PACK_RGB(230, 65, 55), 18, 52.0f, 0.0f);
            } else if (type == H2_CE_TELESMK1 || type == H2_CE_TELESMK2 || type == H2_CE_GHOST) {
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_STEAM, CL_FX_PACK_RGB(165, 195, 245), 14, 40.0f, 0.0f);
            } else {
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_STEAM, CL_FX_PACK_RGB(205, 205, 210), 14, 42.0f, 0.0f);
            }
            break;
        }
        int col = 12;
        if (type == H2_CE_GREEN_SMOKE || type == H2_CE_ACID_MUZZFL) col = 192;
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
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnTeleporter(org, CL_FX_TELEPORT_PLAYER);
            CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_ARCANE_RING, CL_FX_PACK_RGB(130, 190, 255), 24, 1.0f, 0.0f);
        } else {
            Q1_CL_TeleportSplash(org);
            Q1_CL_RunParticleEffect(org, dir, 210, 24);
        }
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
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnSpecial(org, vel, CL_FX_SPECIAL_MATERIAL_CHUNKS, CL_FX_PACK_RGB(232, 222, 188), 14, 0.85f, 0.0f);
        else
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
            10, 12, 100, 16, 250, 224, 96, 192, 112, 104,
            144, 100, 16, 12, 16, 144, 15, 208, 216, 208,
            250, 192, 224, 192, 15
        };
        int col = (chunk_type >= 0 && chunk_type < 25) ? kChunkColors[chunk_type] : 12;
        if (R_EnhancedFX_IsEnabled()) {
            /* Hexen II flesh/spider/scorpion organic chunks (4, 20) respect r_effects_gore */
            if ((chunk_type == 4 || chunk_type == 20) && !R_EnhancedFX_GoreEnabled())
                break;
            if (chunk_type == 4 || chunk_type == 20)
                CL_EnhancedFX_SpawnImpact(org, dir, CL_FX_IMPACT_BLOOD, col, Q_clip(count * 3, 10, 64), 0);
            else
                CL_EnhancedFX_SpawnSpecial(org, dir, CL_FX_SPECIAL_MATERIAL_CHUNKS, col, Q_clip(count * 2, 6, 40), 1.0f, 0.0f);
        } else {
            Q1_CL_RunParticleEffect(org, dir, col, Q_clip(count * 3, 6, 96));
        }
        break;
    }
    case H2_CE_GRAVITYWELL: {
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        int color = SZ_ReadShort(msg);
        float dur = SZ_ReadFloat(msg);
        (void)dur;
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnSpecial(org, vec3_origin, CL_FX_SPECIAL_GRAVITY_WELL,
                                       color ? (color & 0xff) : CL_FX_PACK_RGB(165, 95, 255), 32, 1.25f, 0.0f);
        else
            Q1_CL_BlobExplosion(org);
        break;
    }
    default: {
        /* Standard point-origin Hexen II / HexenWorld effects (sparks, flashes, ripples, explosions) */
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, fl);
        const bool efx_on = R_EnhancedFX_IsEnabled();
        switch (type) {
        case H2_CE_BLUESPARK:
        case H2_CE_BLUE_FLASH:
        case H2_CE_SM_BLUE_FLASH:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(95, 160, 255), 18, 2);
            else
                Q1_CL_SparkEffect(org, vec3_origin, 16);
            Q1_CL_CustomFlash(org, 160.0f, 0.25f, (vec3_t){ 0.3f, 0.5f, 1.0f });
            break;
        case H2_CE_ICEHIT:
            if (efx_on) {
                static const float ice_rgb[3] = { 0.48f, 0.88f, 1.0f };
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_ARCANE_ICE, 0.65f, ice_rgb);
            } else {
                Q1_CL_SparkEffect(org, vec3_origin, 16);
            }
            Q1_CL_CustomFlash(org, 160.0f, 0.25f, (vec3_t){ 0.45f, 0.85f, 1.0f });
            break;
        case H2_CE_YELLOWSPARK:
        case H2_CE_YELLOWRED_FLASH:
        case H2_CE_SM_WHITE_FLASH:
        case H2_CE_WHITE_FLASH:
        case H2_CE_BRN_BOUNCE:
        case HW_CE_HWSPLITFLASH:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(255, 225, 115), 20, 0);
            else
                Q1_CL_SparkEffect(org, vec3_origin, 16);
            Q1_CL_CustomFlash(org, 180.0f, 0.25f, (vec3_t){ 1.0f, 0.9f, 0.5f });
            break;
        case H2_CE_REDSPARK:
        case H2_CE_RED_FLASH:
            /* Arcane ruby/fire sparks — NOT arterial blood! */
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(255, 65, 45), 22, 0);
            else
                Q1_CL_RunParticleEffect(org, vec3_origin, 250, 18);
            Q1_CL_CustomFlash(org, 160.0f, 0.25f, (vec3_t){ 1.0f, 0.25f, 0.2f });
            break;
        case H2_CE_GREENSPARK:
        case H2_CE_ACID_HIT:
        case H2_CE_ACID_SPLAT:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPLASH, CL_FX_PACK_RGB(72, 240, 62), 24, 0);
            else
                Q1_CL_RunParticleEffect(org, vec3_origin, 192, 20);
            Q1_CL_CustomFlash(org, 140.0f, 0.25f, (vec3_t){ 0.25f, 1.0f, 0.25f });
            break;
        case H2_CE_ACID_EXPL:
            if (efx_on) {
                static const float acid_rgb[3] = { 0.28f, 1.0f, 0.25f };
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_ACID, 0.95f, acid_rgb);
            } else {
                Q1_CL_RunParticleEffect(org, vec3_origin, 192, 32);
            }
            Q1_CL_CustomFlash(org, 200.0f, 0.35f, (vec3_t){ 0.25f, 1.0f, 0.25f });
            break;
        case H2_CE_TELEPORTERPUFFS:
            if (efx_on)
                CL_EnhancedFX_SpawnTeleporter(org, CL_FX_TELEPORT_PLAYER);
            else
                Q1_CL_TeleportSplash(org);
            break;
        case H2_CE_BLUE_EXPLOSION:
        case H2_CE_MAGIC_MISSILE_EXPLOSION:
        case H2_CE_LBALL_EXPL:
        case H2_CE_LSHOCK:
            if (efx_on) {
                static const float magic_rgb[3] = { 0.30f, 0.60f, 1.0f };
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_CUSTOM_RGB, 1.0f, magic_rgb);
            } else {
                Q1_CL_ExplosionRGB(org, (vec3_t){ 0.3f, 0.6f, 1.0f });
            }
            break;
        case H2_CE_SM_CIRCLE_EXP:
        case H2_CE_BG_CIRCLE_EXP:
            if (efx_on) {
                CL_EnhancedFX_SpawnSpecial(org, vec3_origin, CL_FX_SPECIAL_ARCANE_RING,
                                           CL_FX_PACK_RGB(255, 190, 65), 28,
                                           (type == H2_CE_BG_CIRCLE_EXP) ? 1.35f : 0.80f, 0.0f);
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_PLASMA,
                                             (type == H2_CE_BG_CIRCLE_EXP) ? 1.1f : 0.65f, NULL);
            } else {
                Q1_CL_ParticleExplosion(org);
            }
            break;
        case H2_CE_RIDER_DEATH:
            if (efx_on) {
                CL_EnhancedFX_SpawnTeleporter(org, CL_FX_TELEPORT_BOSS);
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_WIDOW, 1.55f, NULL);
            } else {
                Q1_CL_ParticleExplosion(org);
            }
            Q1_CL_CustomFlash(org, 480.0f, 0.7f, (vec3_t){ 0.95f, 0.65f, 1.0f });
            break;
        case H2_CE_MEDUSA_HIT:
        case H2_CE_MEZZO_REFLECT:
            if (efx_on) {
                CL_EnhancedFX_SpawnSpecial(org, vec3_origin, CL_FX_SPECIAL_ARCANE_RING,
                                           (type == H2_CE_MEDUSA_HIT) ? CL_FX_PACK_RGB(85, 240, 120)
                                                                      : CL_FX_PACK_RGB(190, 110, 255),
                                           26, 0.95f, 0.0f);
            } else {
                Q1_CL_SparkEffect(org, vec3_origin, 24);
            }
            break;
        case H2_CE_BLDRN_EXPL:
        case H2_CE_BONE_EXPLOSION:
            if (efx_on) {
                static const float bldrn_rgb[3] = { 0.95f, 0.20f, 0.25f };
                static const float bone_rgb[3]  = { 0.92f, 0.86f, 0.70f };
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_CUSTOM_RGB, 0.95f,
                                             (type == H2_CE_BLDRN_EXPL) ? bldrn_rgb : bone_rgb);
            } else {
                Q1_CL_ParticleExplosion(org);
            }
            break;
        case H2_CE_FIREWALL_SMALL:
        case H2_CE_FIREWALL_MEDIUM:
        case H2_CE_FIREWALL_LARGE:
            if (efx_on) {
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                float sc = (type == H2_CE_FIREWALL_LARGE) ? 1.5f : (type == H2_CE_FIREWALL_MEDIUM ? 1.1f : 0.75f);
                CL_EnhancedFX_SpawnSpecial(org, up, CL_FX_SPECIAL_FLAME_STREAM, 250, 22, sc, 0.0f);
            } else {
                Q1_CL_RunParticleEffect(org, vec3_origin, 250, 24);
            }
            break;
        case HW_CE_RIPPLE:
            R_LiquidRipples_Add(org, 68.0f, 1.05f, (float)q1_cl.time);
            if (efx_on) {
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                CL_EnhancedFX_SpawnLiquidSplash(org, up, vec3_origin, 0, false, 0.55f, false, false);
            }
            break;
        case H2_CE_SM_EXPLOSION:
        case H2_CE_XBOW_EXPLOSION:
        case HW_CE_SM_EXPLOSION2:
            if (efx_on) {
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_GRENADE, 0.68f, NULL);
                CL_EnhancedFX_StampExplosionDecal(org, R_IMPACT_DECAL_EXPLOSION, NULL);
            } else {
                Q1_CL_ParticleExplosion(org);
            }
            break;
        case H2_CE_LG_EXPLOSION:
        case H2_CE_BOMB:
            if (efx_on) {
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_BIG, 1.35f, NULL);
                CL_EnhancedFX_StampExplosionDecal(org, R_IMPACT_DECAL_BIG_EXPLOSION, NULL);
            } else {
                Q1_CL_ParticleExplosion(org);
            }
            break;
        default:
            if (efx_on) {
                CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_ROCKET, 0.95f, NULL);
                CL_EnhancedFX_StampExplosionDecal(org, R_IMPACT_DECAL_EXPLOSION, NULL);
            } else {
                Q1_CL_ParticleExplosion(org);
            }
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
                if (ef->type == H2_CE_RAIN)
                    R_Material_NotifyRainActivity((float)q1_cl.time);
                if (R_EnhancedFX_IsEnabled()) {
                    vec3_t spawn;
                    for (int k = 0; k < 3; k++) {
                        float t = (float)(rand() & 255) / 255.0f;
                        spawn[k] = ef->mins[k] + t * (ef->maxs[k] - ef->mins[k]);
                    }
                    int col = (ef->type == H2_CE_SNOW) ? CL_FX_PACK_RGB(235, 244, 255)
                                                       : CL_FX_PACK_RGB(175, 200, 225);
                    CL_EnhancedFX_SpawnSpecial(spawn, ef->dir, CL_FX_SPECIAL_WEATHER_DROP,
                                               col, Q_clip(ef->count / 6, 3, 24),
                                               ef->type == H2_CE_SNOW ? 0.65f : 1.0f,
                                               ef->type == H2_CE_SNOW ? 1.0f : 0.0f);
                } else {
                    Q1_CL_ParticleRain(ef->mins, ef->maxs, ef->dir,
                                       Q_clip(ef->count / 4, 4, 64),
                                       ef->color, ef->type == H2_CE_SNOW);
                }
            }
        } else if (ef->type == H2_CE_FOUNTAIN) {
            if (q1_cl.time >= ef->next_emit) {
                ef->next_emit = q1_cl.time + ef->wait;
                if (R_EnhancedFX_IsEnabled())
                    CL_EnhancedFX_SpawnImpact(ef->org, ef->dir, CL_FX_IMPACT_SPLASH, ef->color, ef->count, 0);
                else
                    Q1_CL_RunParticleEffect(ef->org, ef->dir, ef->color, ef->count);
            }
        } else if (ef->type == H2_CE_QUAKE) {
            if (q1_cl.time >= ef->next_emit) {
                ef->next_emit = q1_cl.time + 0.12;
                float dist = Distance(ef->org, q1_cl.refdef_vieworg);
                if (dist < ef->wait) {
                    float f = 1.0f - (dist / ef->wait);
                    q1_cl.punchangle[0] = ((float)(rand() % 100) / 50.0f - 1.0f) * 2.5f * f;
                    q1_cl.punchangle[2] = ((float)(rand() % 100) / 50.0f - 1.0f) * 2.5f * f;
                }
                if (R_EnhancedFX_IsEnabled()) {
                    vec3_t up = { 0.0f, 0.0f, 1.0f };
                    CL_EnhancedFX_SpawnSpecial(ef->org, up, CL_FX_SPECIAL_STEAM,
                                               CL_FX_PACK_RGB(165, 150, 130), 6, 32.0f, 0.0f);
                }
            }
        }
    }
}
