/*
Copyright (C) 1997-2001 Id Software, Inc.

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
// cl_fx.c -- entity effects parsing and management

#include "client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "common/game_profile.h"
#include "shared/kmq2_game.h"
#include "shared/m_flash.h"

static void CL_LogoutEffect(const vec3_t org, int color);

typedef struct {
    qhandle_t   smoke;
    qhandle_t   basic;
    qhandle_t   freonbasic;
    qhandle_t   glass;
    qhandle_t   glass2;
    qhandle_t   r_flash;
    qhandle_t   blaster;
    qhandle_t   blood;
    qhandle_t   blood_drip;
    qhandle_t   blood_red;
    qhandle_t   bubble;
    qhandle_t   r_explod[7];
    qhandle_t   decal_blood[5];
    qhandle_t   decal_bullet;
    qhandle_t   decal_shadow;
    qhandle_t   music[4];
    qhandle_t   heart;
    qhandle_t   shred[4];
} cl_blendo_media_t;

typedef struct {
    qhandle_t   fhit3;
    qhandle_t   land0;
    qhandle_t   step_fallback;
    qhandle_t   slosh[4];
    int         num_slosh;
    qhandle_t   wade[4];
    int         num_wade;
    qhandle_t   mud_wade[2];
    int         num_mud_wade;
    qhandle_t   ladder[4];
    int         num_ladder;
} cl_blendo_sfx_t;

static cl_blendo_media_t cl_blendo_media;
static cl_blendo_sfx_t   cl_blendo_sfx;

static void CL_BlendoSpawnBloodDecal(const vec3_t pos, const vec3_t normal, bool green);

static vec3_t avelocities[NUMVERTEXNORMALS];

static cvar_t *cl_lerp_lightstyles;
static cvar_t *cl_rerelease_effects;
static cvar_t *cl_muzzlelight_time;
cvar_t *cl_shadowlights;
cvar_t *cl_flashlight_torso_sway;

/*
==============================================================

LIGHT STYLE MANAGEMENT

==============================================================
*/

typedef struct {
    int     length;
    float   map[CS_MAX_STRING_LENGTH];

    // Paril: interpolation
    float   from, to;
    int     endtime;
} clightstyle_t;

static clightstyle_t    cl_lightstyles[MAX_LIGHTSTYLES];
// Paril: interpolation
static int              cl_lastlightstyleoffset = -1;

static void CL_ClearLightStyles(void)
{
    memset(cl_lightstyles, 0, sizeof(cl_lightstyles));
    cl_lastlightstyleoffset = -1;
}

/*
================
CL_SetLightStyle
================
*/
void CL_SetLightStyle(int index, const char *s)
{
    int     i;
    clightstyle_t   *ls;

    if (index < 0 || index >= MAX_LIGHTSTYLES || !s)
        return;

    ls = &cl_lightstyles[index];
    ls->length = strlen(s);
    if (ls->length > CS_MAX_STRING_LENGTH)
        ls->length = CS_MAX_STRING_LENGTH;

    for (i = 0; i < ls->length; i++)
        ls->map[i] = (float)(s[i] - 'a') / (float)('m' - 'a');
    ls->from = ls->to = ls->length ? ls->map[0] : 1.0f;
    ls->endtime = 0;
}

/*
================
CL_AddLightStyles
================
*/
void CL_AddLightStyles(void)
{
    int     i;
    unsigned ofs = (cl.time > 0) ? (unsigned)(cl.time / 100) : 0u;
    clightstyle_t   *ls;
    bool update_from = ((int)ofs != cl_lastlightstyleoffset);

    if (cl_lerp_lightstyles->integer) {
        for (i = 0, ls = cl_lightstyles; i < MAX_LIGHTSTYLES; i++, ls++) {
            float value = 1.0f;

            if (ls->length > 1) {
                // Paril: lightstyle lerping - a bit uglier than I'd like
                // but this should allow styles to change at 100 ms intervals
                // like vanilla.
                // TODO: check what happens if styles are changed on non-100ms
                // intervals.. my intuition tells me that that will cause a jump.
                if (update_from)
                {
                    if (cl_lastlightstyleoffset != -1)
                        ls->from = ls->to;

                    ls->to = ls->length ? ls->map[ofs % (unsigned)ls->length] : 1.0f;

                    if (cl_lastlightstyleoffset == -1)
                        ls->from = ls->to;

                    if (ls->from != ls->to)
                        ls->endtime = cl.time + 100;
                }

                if (ls->endtime > cl.time) {
                    float frac = 1.0f - ((float) (ls->endtime - cl.time) / 100.f);
                    value = LERP(ls->from, ls->to, frac);
                } else {
                    value = ls->to;
                }
            } else if (ls->length)
                value = ls->map[0];

            V_AddLightStyle(i, value);
        }
    } else {
        for (i = 0, ls = cl_lightstyles; i < MAX_LIGHTSTYLES; i++, ls++) {
            float value = ls->length ? ls->map[ofs % (unsigned)ls->length] : 1.0f;
            V_AddLightStyle(i, value);
        }
    }

    if (update_from)
        cl_lastlightstyleoffset = (int)ofs;
}

/*
==============================================================

DLIGHT MANAGEMENT

==============================================================
*/

static cdlight_t       cl_dlights[MAX_DLIGHTS];

static void CL_ClearDlights(void)
{
    memset(cl_dlights, 0, sizeof(cl_dlights));
}

/*
===============
CL_AllocDlight
===============
*/
cdlight_t *CL_AllocDlight(int key)
{
    int     i;
    cdlight_t   *dl;

// first look for an exact key match
    if (key) {
        dl = cl_dlights;
        for (i = 0; i < MAX_DLIGHTS; i++, dl++) {
            if (dl->key == key) {
                memset(dl, 0, sizeof(*dl));
                dl->start = cl.time;
                dl->key = key;
                return dl;
            }
        }
    }

// then look for anything else
    dl = cl_dlights;
    for (i = 0; i < MAX_DLIGHTS; i++, dl++) {
        if (dl->die < cl.time) {
            memset(dl, 0, sizeof(*dl));
            dl->start = cl.time;
            dl->key = key;
            return dl;
        }
    }

    dl = &cl_dlights[0];
    memset(dl, 0, sizeof(*dl));
    dl->start = cl.time;
    dl->key = key;
    return dl;
}

/*
===============
CL_AddDLights
===============
*/
void CL_AddDLights(void)
{
    int         i;
    cdlight_t   *dl;

    dl = cl_dlights;
    for (i = 0; i < MAX_DLIGHTS; i++, dl++) {
        if (dl->die < cl.time)
            continue;
        float radius = dl->radius;
        if (dl->die > dl->start) {
            float frac = Q_clipf((float)(cl.time - dl->start) / (float)(dl->die - dl->start), 0.0f, 1.0f);
            radius *= (1.0f - frac);
        }
        if (radius <= 0.0f)
            continue;
        uint32_t key = 0x43444c54u ^ (uint32_t)(dl->key ? dl->key : (i + 1));
        V_AddLightWithKey(dl->origin, radius, dl->color[0], dl->color[1], dl->color[2], key);
    }
}

// ==============================================================

/*
==============
CL_MuzzleFlash
==============
*/
void CL_MuzzleFlash(void)
{
    vec3_t      fv, rv;
    cdlight_t   *dl;
    centity_t   *pl;
    float       volume;
    char        soundname[MAX_QPATH];

    if (mz.entity < 0 || mz.entity >= MAX_EDICTS) {
        Com_DPrintf("%s: bad entity: %d\n", __func__, mz.entity);
        return;
    }

#if USE_DEBUG
    if (developer->integer)
        CL_CheckEntityPresent(mz.entity, "muzzleflash");
#endif

    pl = &cl_entities[mz.entity];

    dl = CL_AllocDlight(mz.entity);
    VectorCopy(pl->current.origin,  dl->origin);
    AngleVectors(pl->current.angles, fv, rv, NULL);
    VectorMA(dl->origin, 18, fv, dl->origin);
    VectorMA(dl->origin, 16, rv, dl->origin);
    dl->radius = 100 * (2 - mz.silenced) + (Q_rand() & 31);
    dl->die = cl.time + Cvar_ClampInteger(cl_muzzlelight_time, 0, 1000);

    volume = 1.0f - 0.8f * mz.silenced;

    if (mz.entity == cl.frame.clientNum + 1) {
        IN_Gamepad_HapticMuzzleFlash(mz.weapon, mz.silenced != 0);
    }

    switch (mz.weapon) {
    case MZ_BLASTER:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/blastf1a.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BLAST, (const vec3_t) { 27.0f, 7.4f, -6.6f }, 8.0f);
        break;
    case MZ_BLUEHYPERBLASTER:
        VectorSet(dl->color, 0, 0, 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/hyprbf1a.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BLAST, (const vec3_t) { 23.5f, 6.0f, -6.0f }, 9.0f);
        break;
    case MZ_HYPERBLASTER:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/hyprbf1a.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BLAST, (const vec3_t) { 23.5f, 6.0f, -6.0f }, 9.0f);
        break;
    case MZ_MACHINEGUN:
        VectorSet(dl->color, 1, 1, 0);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_MACHN, (const vec3_t) { 29.0f, 9.7f, -8.0f }, 12.0f);
        break;
    case MZ_SHOTGUN:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/shotgf1b.wav"), volume, ATTN_NORM, 0);
        S_StartSound(NULL, mz.entity, CHAN_AUTO,   S_RegisterSound("weapons/shotgr1b.wav"), volume, ATTN_NORM, cl_rerelease_effects->integer ? 0.35f : 0.1f);
        CL_AddWeaponMuzzleFX(MFLASH_SHOTG, (const vec3_t) { 26.5f, 8.6f, -9.5f }, 12.0f);
        break;
    case MZ_SSHOTGUN:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/sshotf1b.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_SHOTG2, (const vec3_t) { 25.0f, 7.0f, -5.5f }, 12.0f);
        break;
    case MZ_CHAINGUN1:
        dl->radius = 200 + (Q_rand() & 31);
        VectorSet(dl->color, 1, 0.25f, 0);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_MACHN, (const vec3_t) { 29.0f, 9.7f, -10.0f }, 12.0f);
        break;
    case MZ_CHAINGUN2:
        dl->radius = 225 + (Q_rand() & 31);
        VectorSet(dl->color, 1, 0.5f, 0);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0.05f);
        CL_AddWeaponMuzzleFX(MFLASH_MACHN, (const vec3_t) { 29.0f, 9.7f, -10.0f }, 16.0f);
        break;
    case MZ_CHAINGUN3:
        dl->radius = 250 + (Q_rand() & 31);
        VectorSet(dl->color, 1, 1, 0);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0.033f);
        Q_snprintf(soundname, sizeof(soundname), "weapons/machgf%ib.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), volume, ATTN_NORM, 0.066f);
        CL_AddWeaponMuzzleFX(MFLASH_MACHN, (const vec3_t) { 29.0f, 9.7f, -10.0f }, 20.0f);
        break;
    case MZ_RAILGUN:
        VectorSet(dl->color, 0.5f, 0.5f, 1.0f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/railgf1a.wav"), volume, ATTN_NORM, 0);
        if (cl_rerelease_effects->integer)
            S_StartSound(NULL, mz.entity, CHAN_AUX3, S_RegisterSound("weapons/railgr1b.wav"), volume, ATTN_NORM, 0.4f);
        CL_AddWeaponMuzzleFX(MFLASH_RAIL, (const vec3_t) { 20.0f, 5.2f, -7.0f }, 12.0f);
        break;
    case MZ_ROCKET:
        VectorSet(dl->color, 1, 0.5f, 0.2f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/rocklf1a.wav"), volume, ATTN_NORM, 0);
        S_StartSound(NULL, mz.entity, CHAN_AUTO,   S_RegisterSound("weapons/rocklr1b.wav"), volume, ATTN_NORM, cl_rerelease_effects->integer ? 0.15f : 0.1f);
        CL_AddWeaponMuzzleFX(MFLASH_ROCKET, (const vec3_t) { 20.8f, 5.0f, -11.0f }, 10.0f);
        break;
    case MZ_GRENADE:
        VectorSet(dl->color, 1, 0.5f, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/grenlf1a.wav"), volume, ATTN_NORM, 0);
        S_StartSound(NULL, mz.entity, CHAN_AUTO,   S_RegisterSound("weapons/grenlr1b.wav"), volume, ATTN_NORM, cl_rerelease_effects->integer ? 0.15f : 0.1f);
        CL_AddWeaponMuzzleFX(MFLASH_LAUNCH, (const vec3_t) { 18.0f, 6.0f, -6.5f }, 9.0f);
        break;
    case MZ_BFG:
        VectorSet(dl->color, 0, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/bfg__f1y.wav"), volume, ATTN_NORM, 0);
        break;
    case MZ_BFG2:
        VectorSet(dl->color, 0, 1, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BFG, (const vec3_t) { 18.0f, 8.0f, -7.5f }, 16.0f);
        break;

    case MZ_LOGIN:
        VectorSet(dl->color, 0, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/grenlf1a.wav"), 1, ATTN_NORM, 0);
        if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo())
            CL_EnhancedFX_SpawnTeleporter(pl->current.origin, CL_FX_TELEPORT_LOGIN);
        else
            CL_LogoutEffect(pl->current.origin, 0xd0);  // green
        break;
    case MZ_LOGOUT:
        VectorSet(dl->color, 1, 0, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/grenlf1a.wav"), 1, ATTN_NORM, 0);
        if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo())
            CL_EnhancedFX_SpawnTeleporter(pl->current.origin, CL_FX_TELEPORT_LOGOUT);
        else
            CL_LogoutEffect(pl->current.origin, 0x40);  // red
        break;
    case MZ_RESPAWN:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/grenlf1a.wav"), 1, ATTN_NORM, 0);
        if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo())
            CL_EnhancedFX_SpawnTeleporter(pl->current.origin, CL_FX_TELEPORT_RESPAWN);
        else
            CL_LogoutEffect(pl->current.origin, 0xe0);  // yellow
        break;
    case MZ_PHALANX:
        VectorSet(dl->color, 1, 0.5f, 0.5f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/plasshot.wav"), volume, ATTN_NORM, 0);
        break;
    case MZ_PHALANX2:
        VectorSet(dl->color, 1, 0.5f, 0.5f);
        CL_AddWeaponMuzzleFX(MFLASH_ROCKET, (const vec3_t) { 18.0f, 10.0f, -6.0f }, 9.0f);
        break;
    case MZ_IONRIPPER:
        VectorSet(dl->color, 1, 0.5f, 0.5f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/rippfire.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BOOMER, (const vec3_t) { 24.0f, 3.8f, -5.5f }, 15.0f);
        break;

    case MZ_PROX:
        VectorSet(dl->color, 1, 0.5f, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/grenlf1a.wav"), volume, ATTN_NORM, 0);
        S_StartSound(NULL, mz.entity, CHAN_AUTO,   S_RegisterSound("weapons/proxlr1a.wav"), volume, ATTN_NORM, cl_rerelease_effects->integer ? 0.15f : 0.1f);
        CL_AddWeaponMuzzleFX(MFLASH_LAUNCH, (const vec3_t) { 18.0f, 6.0f, -6.5f }, 9.0f);
        break;
    case MZ_ETF_RIFLE:
        VectorSet(dl->color, 0.9f, 0.7f, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/nail1.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_ETF_RIFLE, (const vec3_t) { 24.0f, 5.25f, -5.5f }, 4.0f);
        break;
    case MZ_SHOTGUN2:
        // remaster overloads this as MZ_ETF_RIFLE_2
        if (cl.csr.extended) {
            VectorSet(dl->color, 0.9f, 0.7f, 0);
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/nail1.wav"), volume, ATTN_NORM, 0);
            CL_AddWeaponMuzzleFX(MFLASH_ETF_RIFLE, (const vec3_t) { 24.0f, 4.0f, -5.5f }, 4.0f);
        } else {
            VectorSet(dl->color, 1, 1, 0);
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/shotg2.wav"), volume, ATTN_NORM, 0);
        }
        break;
    case MZ_HEATBEAM:
        VectorSet(dl->color, 1, 1, 0);
        dl->die = cl.time + 100;
//      S_StartSound (NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/bfg__l1a.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BEAMER, (const vec3_t) { 18.0f, 6.0f, -8.5f }, 16.0f);
        break;
    case MZ_BLASTER2:
        VectorSet(dl->color, 0, 1, 0);
        // FIXME - different sound for blaster2 ??
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/blastf1a.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_BLAST, (const vec3_t) { 27.0f, 7.4f, -6.6f }, 8.0f);
        break;
    case MZ_TRACKER:
        // negative flashes handled the same in gl/soft until CL_AddDLights
        VectorSet(dl->color, -1, -1, -1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/disint2.wav"), volume, ATTN_NORM, 0);
        CL_AddWeaponMuzzleFX(MFLASH_DIST, (const vec3_t) { 18.0f, 6.0f, -6.5f }, 10.0f);
        break;
    case MZ_NUKE1:
        VectorSet(dl->color, 1, 0, 0);
        dl->die = cl.time + 100;
        break;
    case MZ_NUKE2:
        VectorSet(dl->color, 1, 1, 0);
        dl->die = cl.time + 100;
        break;
    case MZ_NUKE4:
        VectorSet(dl->color, 0, 0, 1);
        dl->die = cl.time + 100;
        break;
    case MZ_NUKE8:
        VectorSet(dl->color, 0, 1, 1);
        dl->die = cl.time + 100;
        break;
    case KMQ2_MZ_BLUEBLASTER:
        if (Com_GameIsKMQ2()) {
            VectorSet(dl->color, 0.15f, 0.15f, 1.0f);
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/blastf1a.wav"), volume, ATTN_NORM, 0);
        }
        break;
    case KMQ2_MZ_GREENHYPERBLASTER:
        if (Com_GameIsKMQ2()) {
            VectorSet(dl->color, 0.15f, 1.0f, 0.15f);
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/hyprbf1a.wav"), volume, ATTN_NORM, 0);
        }
        break;
    case KMQ2_MZ_REDBLASTER:
        if (Com_GameIsKMQ2()) {
            VectorSet(dl->color, 1.0f, 0.15f, 0.15f);
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/blastf1a.wav"), volume, ATTN_NORM, 0);
        }
        break;
    case KMQ2_MZ_REDHYPERBLASTER:
        if (Com_GameIsKMQ2()) {
            VectorSet(dl->color, 1.0f, 0.15f, 0.15f);
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/hyprbf1a.wav"), volume, ATTN_NORM, 0);
        }
        break;
    }

    if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo() &&
        (!cl_muzzleflashes || cl_muzzleflashes->integer)) {
        cl_fx_muzzle_style_t mstyle;
        if (Com_GameIsPaintball2()) {
            /* Paintball 2 markers propel paintballs with compressed CO2, never muzzle fire. */
            mstyle = (mz.weapon == MZ_LOGIN || mz.weapon == MZ_LOGOUT || mz.weapon == MZ_RESPAWN)
                     ? CL_FX_MUZZLE_NONE : CL_FX_MUZZLE_CO2_PUFF;
        } else if (cl.csr.extended && (mz.weapon == MZ_BFG || mz.weapon == MZ_PHALANX)) {
            /* Remaster splits charge (MZ_BFG/MZ_PHALANX) and discharge (MZ_BFG2/MZ_PHALANX2). */
            mstyle = CL_FX_MUZZLE_NONE;
        } else if (cl.csr.extended && mz.weapon == MZ_SHOTGUN2) {
            /* Remaster overloads MZ_SHOTGUN2 as MZ_ETF_RIFLE_2 (flechette). */
            mstyle = mz.silenced ? CL_FX_MUZZLE_SILENCED : CL_FX_MUZZLE_FLECHETTE;
        } else {
            mstyle = CL_EnhancedFX_MuzzleStyleForPlayerFlash(mz.weapon | (mz.silenced ? MZ_SILENCED : 0));
        }
        if (mstyle != CL_FX_MUZZLE_NONE) {
            const bool is_local = (mz.entity == cl.frame.clientNum + 1);
            const bool show_fp = is_local && (!cl_gun || cl_gun->integer != 0);
            vec3_t m_org, m_fwd;
            if (is_local) {
                vec3_t vf, vr, vu;
                AngleVectors(cl.refdef.viewangles, vf, vr, vu);
                float hs = 1.0f;
                if (cl_gun && cl_gun->integer == 3)
                    hs = -1.0f;
                else if (cl_gun && cl_gun->integer == 2)
                    hs = 1.0f;
                else if (info_hand && info_hand->integer == 1)
                    hs = -1.0f;
                else if (info_hand && info_hand->integer == 2)
                    hs = 0.0f;
                const bool has_ofs = (cl.weapon.muzzle.time > 0 && cl.time - cl.weapon.muzzle.time <= 150);
                VectorCopy(cl.refdef.vieworg, m_org);
                VectorMA(m_org, has_ofs ? cl.weapon.muzzle.offset[0] : 22.0f, vf, m_org);
                VectorMA(m_org, (has_ofs ? cl.weapon.muzzle.offset[1] : 6.0f) * hs, vr, m_org);
                VectorMA(m_org, has_ofs ? cl.weapon.muzzle.offset[2] : -6.5f, vu, m_org);
                VectorCopy(vf, m_fwd);
            } else {
                VectorCopy(dl->origin, m_org);
                VectorCopy(fv, m_fwd);
            }
            const float mscale = (mz.weapon == MZ_CHAINGUN3 || mz.weapon == MZ_BFG2) ? 1.25f :
                                 (mz.weapon == MZ_CHAINGUN2 || mz.weapon == MZ_SSHOTGUN) ? 1.12f :
                                 (mz.silenced ? 0.65f : 1.0f);
            /* owner_view == 0 matches main camera view_index == 0; pass BOTH FP+TP for local
             * player so reflections/mirrors still render the world-space flash cleanly. */
            const int mflags = is_local
                ? ((show_fp ? CL_FX_MUZZLE_FIRST_PERSON : 0) | CL_FX_MUZZLE_THIRD_PERSON)
                : CL_FX_MUZZLE_THIRD_PERSON;
            CL_EnhancedFX_SpawnMuzzleFlash(mz.entity, is_local ? 0 : -1,
                                           is_local ? dl->origin : m_org, m_fwd, mstyle, dl->color, mscale, mflags);
            if (show_fp) {
                CL_EnhancedFX_TrackViewMuzzleFlash(mz.entity, m_org, m_fwd, NULL, NULL);
            }
            if (!mz.silenced && !Com_GameIsPaintball2()) {
                int bullets = 0;
                if (mz.weapon == MZ_MACHINEGUN || mz.weapon == MZ_CHAINGUN1) bullets = 1;
                else if (mz.weapon == MZ_CHAINGUN2) bullets = 2;
                else if (mz.weapon == MZ_CHAINGUN3) bullets = 3;
                else if (mz.weapon == MZ_SHOTGUN) bullets = 6;
                else if (mz.weapon == MZ_SSHOTGUN) bullets = 10;
                if (bullets > 0) {
                    CL_EnhancedFX_NoteBulletShot(m_org, m_fwd, bullets, 0);
                }
            }
        }
    }

    if (cl_dlight_hacks->integer & DLHACK_NO_MUZZLEFLASH) {
        switch (mz.weapon) {
        case MZ_MACHINEGUN:
        case MZ_CHAINGUN1:
        case MZ_CHAINGUN2:
        case MZ_CHAINGUN3:
            memset(dl, 0, sizeof(*dl));
            break;
        }
    }
}


/*
==============
CL_MuzzleFlash2
==============
*/
void CL_MuzzleFlash2(void)
{
    centity_t   *ent;
    vec3_t      ofs, origin, flash_origin;
    cdlight_t   *dl;
    vec3_t      forward, right;
    char        soundname[MAX_QPATH];
    float       scale;

    if (mz.entity < 0 || mz.entity >= MAX_EDICTS) {
        Com_DPrintf("%s: bad entity: %d\n", __func__, mz.entity);
        return;
    }
    if ((unsigned)mz.weapon >= MZ2_LAST) {
        Com_DPrintf("%s: bad weapon: %d\n", __func__, mz.weapon);
        return;
    }

    // locate the origin
    ent = &cl_entities[mz.entity];
    AngleVectors(ent->current.angles, forward, right, NULL);

    scale = ent->current.scale;
    if (!scale)
        scale = 1.0f;

    VectorScale(monster_flash_offset[mz.weapon], scale, ofs);
    origin[0] = ent->current.origin[0] + forward[0] * ofs[0] + right[0] * ofs[1];
    origin[1] = ent->current.origin[1] + forward[1] * ofs[0] + right[1] * ofs[1];
    origin[2] = ent->current.origin[2] + forward[2] * ofs[0] + right[2] * ofs[1] + ofs[2];

    VectorMA(origin, 4.0f * scale, forward, flash_origin);

    dl = CL_AllocDlight(mz.entity);
    VectorCopy(origin,  dl->origin);
    dl->radius = 200 + (Q_rand() & 31);
    dl->die = cl.time + Cvar_ClampInteger(cl_muzzlelight_time, 0, 1000);

    const bool efx_on = R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo();

    switch (mz.weapon) {
    case MZ2_INFANTRY_MACHINEGUN_1:
    case MZ2_INFANTRY_MACHINEGUN_2:
    case MZ2_INFANTRY_MACHINEGUN_3:
    case MZ2_INFANTRY_MACHINEGUN_4:
    case MZ2_INFANTRY_MACHINEGUN_5:
    case MZ2_INFANTRY_MACHINEGUN_6:
    case MZ2_INFANTRY_MACHINEGUN_7:
    case MZ2_INFANTRY_MACHINEGUN_8:
    case MZ2_INFANTRY_MACHINEGUN_9:
    case MZ2_INFANTRY_MACHINEGUN_10:
    case MZ2_INFANTRY_MACHINEGUN_11:
    case MZ2_INFANTRY_MACHINEGUN_12:
    case MZ2_INFANTRY_MACHINEGUN_13:
    case MZ2_INFANTRY_MACHINEGUN_14:
    case MZ2_INFANTRY_MACHINEGUN_15:
    case MZ2_INFANTRY_MACHINEGUN_16:
    case MZ2_INFANTRY_MACHINEGUN_17:
    case MZ2_INFANTRY_MACHINEGUN_18:
    case MZ2_INFANTRY_MACHINEGUN_19:
    case MZ2_INFANTRY_MACHINEGUN_20:
    case MZ2_INFANTRY_MACHINEGUN_21:
    case MZ2_INFANTRY_MACHINEGUN_22:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("infantry/infatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 18.0f * scale);
        break;

    case MZ2_SOLDIER_MACHINEGUN_1:
    case MZ2_SOLDIER_MACHINEGUN_2:
    case MZ2_SOLDIER_MACHINEGUN_3:
    case MZ2_SOLDIER_MACHINEGUN_4:
    case MZ2_SOLDIER_MACHINEGUN_5:
    case MZ2_SOLDIER_MACHINEGUN_6:
    case MZ2_SOLDIER_MACHINEGUN_7:
    case MZ2_SOLDIER_MACHINEGUN_8:
    case MZ2_SOLDIER_MACHINEGUN_9:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("soldier/solatck3.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 13.0f * scale);
        break;

    case MZ2_GUNNER_MACHINEGUN_1:
    case MZ2_GUNNER_MACHINEGUN_2:
    case MZ2_GUNNER_MACHINEGUN_3:
    case MZ2_GUNNER_MACHINEGUN_4:
    case MZ2_GUNNER_MACHINEGUN_5:
    case MZ2_GUNNER_MACHINEGUN_6:
    case MZ2_GUNNER_MACHINEGUN_7:
    case MZ2_GUNNER_MACHINEGUN_8:
        VectorSet(dl->color, 1, 1, 0);
        if (Com_GameIsBlendo()) {
            CL_BlendoGunSmokeEffect(origin, vec3_origin);
            break;
        }
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("gunner/gunatck2.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 24.0f * scale);
        break;

    case MZ2_ACTOR_MACHINEGUN_1:
    case MZ2_SUPERTANK_MACHINEGUN_1:
    case MZ2_SUPERTANK_MACHINEGUN_2:
    case MZ2_SUPERTANK_MACHINEGUN_3:
    case MZ2_SUPERTANK_MACHINEGUN_4:
    case MZ2_SUPERTANK_MACHINEGUN_5:
    case MZ2_SUPERTANK_MACHINEGUN_6:
    case MZ2_TURRET_MACHINEGUN:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("infantry/infatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 32.0f * scale);
        break;

    case MZ2_BOSS2_MACHINEGUN_L1:
    case MZ2_BOSS2_MACHINEGUN_L2:
    case MZ2_BOSS2_MACHINEGUN_L3:
    case MZ2_BOSS2_MACHINEGUN_L4:
    case MZ2_BOSS2_MACHINEGUN_L5:
    case MZ2_CARRIER_MACHINEGUN_L1:
    case MZ2_CARRIER_MACHINEGUN_L2:
        VectorSet(dl->color, 1, 1, 0);
        if (cl.csr.extended && mz.weapon == MZ2_BOSS2_MACHINEGUN_L2) {
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("flyer/flyatck3.wav"), 1, ATTN_NONE, 0);
            CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 12.0f * scale);
        } else {
            if (efx_on) {
                CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
            } else {
                CL_ParticleEffect(origin, vec3_origin, 0, 40);
                CL_SmokeAndFlash(origin);
            }
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("infantry/infatck1.wav"), 1, ATTN_NONE, 0);
            CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 32.0f * scale);
        }
        break;

    case MZ2_SOLDIER_BLASTER_1:
    case MZ2_SOLDIER_BLASTER_2:
    case MZ2_SOLDIER_BLASTER_3:
    case MZ2_SOLDIER_BLASTER_4:
    case MZ2_SOLDIER_BLASTER_5:
    case MZ2_SOLDIER_BLASTER_6:
    case MZ2_SOLDIER_BLASTER_7:
    case MZ2_SOLDIER_BLASTER_8:
    case MZ2_SOLDIER_BLASTER_9:
    case MZ2_TURRET_BLASTER:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("soldier/solatck2.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 8.0f * scale);
        break;

    case MZ2_FLYER_BLASTER_1:
    case MZ2_FLYER_BLASTER_2:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("flyer/flyatck3.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 8.0f * scale);
        break;

    case MZ2_MEDIC_BLASTER_1:
    case MZ2_MEDIC_HYPERBLASTER1_1:
    case MZ2_MEDIC_HYPERBLASTER1_2:
    case MZ2_MEDIC_HYPERBLASTER1_3:
    case MZ2_MEDIC_HYPERBLASTER1_4:
    case MZ2_MEDIC_HYPERBLASTER1_5:
    case MZ2_MEDIC_HYPERBLASTER1_6:
    case MZ2_MEDIC_HYPERBLASTER1_7:
    case MZ2_MEDIC_HYPERBLASTER1_8:
    case MZ2_MEDIC_HYPERBLASTER1_9:
    case MZ2_MEDIC_HYPERBLASTER1_10:
    case MZ2_MEDIC_HYPERBLASTER1_11:
    case MZ2_MEDIC_HYPERBLASTER1_12:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("medic/medatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 8.0f * scale);
        break;

    case MZ2_HOVER_BLASTER_1:
    case MZ2_HOVER_BLASTER_2:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("hover/hovatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 8.0f * scale);
        break;

    case MZ2_FLOAT_BLASTER_1:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("floater/fltatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 8.0f * scale);
        break;

    case MZ2_SOLDIER_SHOTGUN_1:
    case MZ2_SOLDIER_SHOTGUN_2:
    case MZ2_SOLDIER_SHOTGUN_3:
    case MZ2_SOLDIER_SHOTGUN_4:
    case MZ2_SOLDIER_SHOTGUN_5:
    case MZ2_SOLDIER_SHOTGUN_6:
    case MZ2_SOLDIER_SHOTGUN_7:
    case MZ2_SOLDIER_SHOTGUN_8:
    case MZ2_SOLDIER_SHOTGUN_9:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on)
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 5, 0);
        else
            CL_SmokeAndFlash(origin);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("soldier/solatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_SHOTG, 0, 17.0f * scale);
        break;

    case MZ2_TANK_BLASTER_1:
    case MZ2_TANK_BLASTER_2:
    case MZ2_TANK_BLASTER_3:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("tank/tnkatck3.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 24.0f * scale);
        break;

    case MZ2_TANK_MACHINEGUN_1:
    case MZ2_TANK_MACHINEGUN_2:
    case MZ2_TANK_MACHINEGUN_3:
    case MZ2_TANK_MACHINEGUN_4:
    case MZ2_TANK_MACHINEGUN_5:
    case MZ2_TANK_MACHINEGUN_6:
    case MZ2_TANK_MACHINEGUN_7:
    case MZ2_TANK_MACHINEGUN_8:
    case MZ2_TANK_MACHINEGUN_9:
    case MZ2_TANK_MACHINEGUN_10:
    case MZ2_TANK_MACHINEGUN_11:
    case MZ2_TANK_MACHINEGUN_12:
    case MZ2_TANK_MACHINEGUN_13:
    case MZ2_TANK_MACHINEGUN_14:
    case MZ2_TANK_MACHINEGUN_15:
    case MZ2_TANK_MACHINEGUN_16:
    case MZ2_TANK_MACHINEGUN_17:
    case MZ2_TANK_MACHINEGUN_18:
    case MZ2_TANK_MACHINEGUN_19:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        Q_snprintf(soundname, sizeof(soundname), "tank/tnkatk2%c.wav", 'a' + Q_rand() % 5);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound(soundname), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 20.0f * scale);
        break;

    case MZ2_CHICK_ROCKET_1:
    case MZ2_TURRET_ROCKET:
        VectorSet(dl->color, 1, 0.5f, 0.2f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("chick/chkatck2.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_ROCKET, 0, 16.0f * scale);
        break;

    case MZ2_TANK_ROCKET_1:
    case MZ2_TANK_ROCKET_2:
    case MZ2_TANK_ROCKET_3:
        VectorSet(dl->color, 1, 0.5f, 0.2f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("tank/tnkatck1.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_ROCKET, 0, 28.0f * scale);
        break;

    case MZ2_SUPERTANK_ROCKET_1:
    case MZ2_SUPERTANK_ROCKET_2:
    case MZ2_SUPERTANK_ROCKET_3:
    case MZ2_BOSS2_ROCKET_1:
    case MZ2_BOSS2_ROCKET_2:
    case MZ2_BOSS2_ROCKET_3:
    case MZ2_BOSS2_ROCKET_4:
    case MZ2_CARRIER_ROCKET_1:
    case MZ2_CARRIER_ROCKET_2:
    case MZ2_CARRIER_ROCKET_3:
    case MZ2_CARRIER_ROCKET_4:
        VectorSet(dl->color, 1, 0.5f, 0.2f);
        if (Com_GameIsBlendo())
            break;
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("tank/rocket.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_ROCKET, 0, 28.0f * scale);
        break;

    case MZ2_GUNNER_GRENADE_1:
    case MZ2_GUNNER_GRENADE_2:
    case MZ2_GUNNER_GRENADE_3:
    case MZ2_GUNNER_GRENADE_4:
    case MZ2_GUNNER_GRENADE2_1:
    case MZ2_GUNNER_GRENADE2_2:
    case MZ2_GUNNER_GRENADE2_3:
    case MZ2_GUNNER_GRENADE2_4:
    case MZ2_SUPERTANK_GRENADE_1:
    case MZ2_SUPERTANK_GRENADE_2:
    case MZ2_CARRIER_GRENADE:
        VectorSet(dl->color, 1, 0.5f, 0);
        if (Com_GameIsBlendo())
            break;
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("gunner/gunatck3.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_LAUNCH, 0, 18.0f * scale);
        break;

    case MZ2_GLADIATOR_RAILGUN_1:
    case MZ2_CARRIER_RAILGUN:
    case MZ2_WIDOW_RAIL:
    case MZ2_WIDOW_RAIL_LEFT:
    case MZ2_WIDOW_RAIL_RIGHT:
    case MZ2_MAKRON_RAILGUN_1:
    case MZ2_ARACHNID_RAIL1:
    case MZ2_ARACHNID_RAIL2:
    case MZ2_ARACHNID_RAIL_UP1:
    case MZ2_ARACHNID_RAIL_UP2:
        VectorSet(dl->color, 0.5f, 0.5f, 1.0f);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_RAIL, 0, 32.0f * scale);
        break;

    case MZ2_MAKRON_BFG:
        VectorSet(dl->color, 0.5f, 1, 0.5f);
        //S_StartSound (NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("makron/bfg_fire.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BFG, 0, 64.0f * scale);
        break;

    case MZ2_MAKRON_BLASTER_1:
    case MZ2_MAKRON_BLASTER_2:
    case MZ2_MAKRON_BLASTER_3:
    case MZ2_MAKRON_BLASTER_4:
    case MZ2_MAKRON_BLASTER_5:
    case MZ2_MAKRON_BLASTER_6:
    case MZ2_MAKRON_BLASTER_7:
    case MZ2_MAKRON_BLASTER_8:
    case MZ2_MAKRON_BLASTER_9:
    case MZ2_MAKRON_BLASTER_10:
    case MZ2_MAKRON_BLASTER_11:
    case MZ2_MAKRON_BLASTER_12:
    case MZ2_MAKRON_BLASTER_13:
    case MZ2_MAKRON_BLASTER_14:
    case MZ2_MAKRON_BLASTER_15:
    case MZ2_MAKRON_BLASTER_16:
    case MZ2_MAKRON_BLASTER_17:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("makron/blaster.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 22.0f * scale);
        break;

    case MZ2_JORG_MACHINEGUN_L1:
    case MZ2_JORG_MACHINEGUN_L2:
    case MZ2_JORG_MACHINEGUN_L3:
    case MZ2_JORG_MACHINEGUN_L4:
    case MZ2_JORG_MACHINEGUN_L5:
    case MZ2_JORG_MACHINEGUN_L6:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("boss3/xfire.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 32.0f * scale);
        break;

    case MZ2_JORG_MACHINEGUN_R1:
    case MZ2_JORG_MACHINEGUN_R2:
    case MZ2_JORG_MACHINEGUN_R3:
    case MZ2_JORG_MACHINEGUN_R4:
    case MZ2_JORG_MACHINEGUN_R5:
    case MZ2_JORG_MACHINEGUN_R6:
        VectorSet(dl->color, 1, 1, 0);
        if (efx_on) {
            CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
        } else {
            CL_ParticleEffect(origin, vec3_origin, 0, 40);
            CL_SmokeAndFlash(origin);
        }
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 32.0f * scale);
        break;

    case MZ2_JORG_BFG_1:
        VectorSet(dl->color, 0.5f, 1, 0.5f);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BFG, 0, 64.0f * scale);
        break;

    case MZ2_BOSS2_MACHINEGUN_R1:
    case MZ2_BOSS2_MACHINEGUN_R2:
    case MZ2_BOSS2_MACHINEGUN_R3:
    case MZ2_BOSS2_MACHINEGUN_R4:
    case MZ2_BOSS2_MACHINEGUN_R5:
    case MZ2_CARRIER_MACHINEGUN_R1:
    case MZ2_CARRIER_MACHINEGUN_R2:
        VectorSet(dl->color, 1, 1, 0);
        if (cl.csr.extended && mz.weapon == MZ2_BOSS2_MACHINEGUN_R2) {
            S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("flyer/flyatck3.wav"), 1, ATTN_NONE, 0);
            CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 12.0f * scale);
        } else {
            if (efx_on) {
                CL_EnhancedFX_NoteBulletShot(flash_origin, forward, 1, 0);
            } else {
                CL_ParticleEffect(origin, vec3_origin, 0, 40);
                CL_SmokeAndFlash(origin);
            }
            CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_MACHN, 0, 32.0f * scale);
        }
        break;

    case MZ2_STALKER_BLASTER:
    case MZ2_DAEDALUS_BLASTER:
    case MZ2_DAEDALUS_BLASTER_2:
    case MZ2_MEDIC_BLASTER_2:
    case MZ2_WIDOW_BLASTER:
    case MZ2_WIDOW_BLASTER_SWEEP1:
    case MZ2_WIDOW_BLASTER_SWEEP2:
    case MZ2_WIDOW_BLASTER_SWEEP3:
    case MZ2_WIDOW_BLASTER_SWEEP4:
    case MZ2_WIDOW_BLASTER_SWEEP5:
    case MZ2_WIDOW_BLASTER_SWEEP6:
    case MZ2_WIDOW_BLASTER_SWEEP7:
    case MZ2_WIDOW_BLASTER_SWEEP8:
    case MZ2_WIDOW_BLASTER_SWEEP9:
    case MZ2_WIDOW_BLASTER_100:
    case MZ2_WIDOW_BLASTER_90:
    case MZ2_WIDOW_BLASTER_80:
    case MZ2_WIDOW_BLASTER_70:
    case MZ2_WIDOW_BLASTER_60:
    case MZ2_WIDOW_BLASTER_50:
    case MZ2_WIDOW_BLASTER_40:
    case MZ2_WIDOW_BLASTER_30:
    case MZ2_WIDOW_BLASTER_20:
    case MZ2_WIDOW_BLASTER_10:
    case MZ2_WIDOW_BLASTER_0:
    case MZ2_WIDOW_BLASTER_10L:
    case MZ2_WIDOW_BLASTER_20L:
    case MZ2_WIDOW_BLASTER_30L:
    case MZ2_WIDOW_BLASTER_40L:
    case MZ2_WIDOW_BLASTER_50L:
    case MZ2_WIDOW_BLASTER_60L:
    case MZ2_WIDOW_BLASTER_70L:
    case MZ2_WIDOW_RUN_1:
    case MZ2_WIDOW_RUN_2:
    case MZ2_WIDOW_RUN_3:
    case MZ2_WIDOW_RUN_4:
    case MZ2_WIDOW_RUN_5:
    case MZ2_WIDOW_RUN_6:
    case MZ2_WIDOW_RUN_7:
    case MZ2_WIDOW_RUN_8:
    case MZ2_MEDIC_HYPERBLASTER2_1:
    case MZ2_MEDIC_HYPERBLASTER2_2:
    case MZ2_MEDIC_HYPERBLASTER2_3:
    case MZ2_MEDIC_HYPERBLASTER2_4:
    case MZ2_MEDIC_HYPERBLASTER2_5:
    case MZ2_MEDIC_HYPERBLASTER2_6:
    case MZ2_MEDIC_HYPERBLASTER2_7:
    case MZ2_MEDIC_HYPERBLASTER2_8:
    case MZ2_MEDIC_HYPERBLASTER2_9:
    case MZ2_MEDIC_HYPERBLASTER2_10:
    case MZ2_MEDIC_HYPERBLASTER2_11:
    case MZ2_MEDIC_HYPERBLASTER2_12:
        VectorSet(dl->color, 0, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("tank/tnkatck3.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 2, 22.0f * scale);
        break;

    case MZ2_WIDOW_DISRUPTOR:
        VectorSet(dl->color, -1, -1, -1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/disint2.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_DIST, 0, 32.0f * scale);
        break;

    case MZ2_WIDOW_PLASMABEAM:
    case MZ2_WIDOW2_BEAMER_1:
    case MZ2_WIDOW2_BEAMER_2:
    case MZ2_WIDOW2_BEAMER_3:
    case MZ2_WIDOW2_BEAMER_4:
    case MZ2_WIDOW2_BEAMER_5:
    case MZ2_WIDOW2_BEAM_SWEEP_1:
    case MZ2_WIDOW2_BEAM_SWEEP_2:
    case MZ2_WIDOW2_BEAM_SWEEP_3:
    case MZ2_WIDOW2_BEAM_SWEEP_4:
    case MZ2_WIDOW2_BEAM_SWEEP_5:
    case MZ2_WIDOW2_BEAM_SWEEP_6:
    case MZ2_WIDOW2_BEAM_SWEEP_7:
    case MZ2_WIDOW2_BEAM_SWEEP_8:
    case MZ2_WIDOW2_BEAM_SWEEP_9:
    case MZ2_WIDOW2_BEAM_SWEEP_10:
    case MZ2_WIDOW2_BEAM_SWEEP_11:
        dl->radius = 300 + (Q_rand() & 100);
        VectorSet(dl->color, 1, 1, 0);
        dl->die = cl.time + 200;
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BEAMER, 0, 32.0f * scale);
        break;

    case MZ2_SOLDIER_RIPPER_1:
    case MZ2_SOLDIER_RIPPER_2:
    case MZ2_SOLDIER_RIPPER_3:
    case MZ2_SOLDIER_RIPPER_4:
    case MZ2_SOLDIER_RIPPER_5:
    case MZ2_SOLDIER_RIPPER_6:
    case MZ2_SOLDIER_RIPPER_7:
    case MZ2_SOLDIER_RIPPER_8:
    case MZ2_SOLDIER_RIPPER_9:
        VectorSet(dl->color, 1, 0.5f, 0.5f);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/rippfire.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BOOMER, 0, 32.0f * scale);
        break;

    case MZ2_SOLDIER_HYPERGUN_1:
    case MZ2_SOLDIER_HYPERGUN_2:
    case MZ2_SOLDIER_HYPERGUN_3:
    case MZ2_SOLDIER_HYPERGUN_4:
    case MZ2_SOLDIER_HYPERGUN_5:
    case MZ2_SOLDIER_HYPERGUN_6:
    case MZ2_SOLDIER_HYPERGUN_7:
    case MZ2_SOLDIER_HYPERGUN_8:
    case MZ2_SOLDIER_HYPERGUN_9:
        VectorSet(dl->color, 0, 0, 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/hyprbf1a.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 1, 8.0f * scale);
        break;

    case MZ2_GUARDIAN_BLASTER:
        VectorSet(dl->color, 1, 1, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("weapons/hyprbf1a.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_BLAST, 0, 16.0f * scale);
        break;

    case MZ2_GUNCMDR_CHAINGUN_1:
    case MZ2_GUNCMDR_CHAINGUN_2:
        VectorSet(dl->color, 0, 0, 1);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("guncmdr/gcdratck2.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_ETF_RIFLE, 0, 16.0f * scale);
        break;

    case MZ2_GUNCMDR_GRENADE_MORTAR_1:
    case MZ2_GUNCMDR_GRENADE_MORTAR_2:
    case MZ2_GUNCMDR_GRENADE_MORTAR_3:
    case MZ2_GUNCMDR_GRENADE_FRONT_1:
    case MZ2_GUNCMDR_GRENADE_FRONT_2:
    case MZ2_GUNCMDR_GRENADE_FRONT_3:
    case MZ2_GUNCMDR_GRENADE_CROUCH_1:
    case MZ2_GUNCMDR_GRENADE_CROUCH_2:
    case MZ2_GUNCMDR_GRENADE_CROUCH_3:
        VectorSet(dl->color, 1, 0.5f, 0);
        S_StartSound(NULL, mz.entity, CHAN_WEAPON, S_RegisterSound("guncmdr/gcdratck3.wav"), 1, ATTN_NORM, 0);
        CL_AddMuzzleFX(flash_origin, ent->current.angles, MFLASH_LAUNCH, 0, 18.0f * scale);
        break;
    }
    }

/*
==============================================================

PARTICLE MANAGEMENT

==============================================================
*/

static cparticle_t  *active_particles, *free_particles;

static cparticle_t  particles[MAX_PARTICLES];

static void CL_ClearParticles(void)
{
    int     i;

    free_particles = &particles[0];
    active_particles = NULL;

    for (i = 0; i < MAX_PARTICLES - 1; i++)
        particles[i].next = &particles[i + 1];
    particles[i].next = NULL;
}

cparticle_t *CL_AllocParticle(void)
{
    cparticle_t *p;

    if (!free_particles)
        return NULL;
    p = free_particles;
    free_particles = p->next;
    p->next = active_particles;
    active_particles = p;

    p->scale = 1.0f;
    p->scalevel = 0.0f;
    p->angle = 0.0f;
    p->anglevel = 0.0f;
    p->image = 0;
    p->anim_count = 0;
    p->flags = 0;
    VectorClear(p->dir);
    VectorClear(p->colorvel);
    return p;
}

/*
===============
CL_ParticleEffect

Wall impact puffs
===============
*/
void CL_ParticleEffect(const vec3_t org, const vec3_t dir, int color, int count)
{
    int         i, j;
    cparticle_t *p;
    float       d;

    for (i = 0; i < count; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        p->color = color + (Q_rand() & 7);

        d = Q_rand() & 31;
        for (j = 0; j < 3; j++) {
            p->org[j] = org[j] + ((int)(Q_rand() & 7) - 4) + d * dir[j];
            p->vel[j] = crand() * 20;
        }

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -1.0f / (0.5f + frand() * 0.3f);
    }
}


/*
===============
CL_ParticleEffect2
===============
*/
void CL_ParticleEffect2(const vec3_t org, const vec3_t dir, int color, int count)
{
    int         i, j;
    cparticle_t *p;
    float       d;

    for (i = 0; i < count; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        p->color = color;

        d = Q_rand() & 7;
        for (j = 0; j < 3; j++) {
            p->org[j] = org[j] + ((int)(Q_rand() & 7) - 4) + d * dir[j];
            p->vel[j] = crand() * 20;
        }

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -1.0f / (0.5f + frand() * 0.3f);
    }
}


/*
===============
CL_TeleporterParticles
===============
*/
void CL_TeleporterParticles(const vec3_t org)
{
    int         i, j;
    cparticle_t *p;

    for (i = 0; i < 8; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        p->color = 0xdb;

        for (j = 0; j < 2; j++) {
            p->org[j] = org[j] - 16 + (Q_rand() & 31);
            p->vel[j] = crand() * 14;
        }

        p->org[2] = org[2] - 8 + (Q_rand() & 7);
        p->vel[2] = 80 + (Q_rand() & 7);

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -0.5f;
    }
}


/*
===============
CL_LogoutEffect

===============
*/
static void CL_LogoutEffect(const vec3_t org, int color)
{
    int         i, j;
    cparticle_t *p;

    for (i = 0; i < 500; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;

        p->color = color + (Q_rand() & 7);

        p->org[0] = org[0] - 16 + frand() * 32;
        p->org[1] = org[1] - 16 + frand() * 32;
        p->org[2] = org[2] - 24 + frand() * 56;

        for (j = 0; j < 3; j++)
            p->vel[j] = crand() * 20;

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -1.0f / (1.0f + frand() * 0.3f);
    }
}


/*
===============
CL_ItemRespawnParticles

===============
*/
void CL_ItemRespawnParticles(const vec3_t org)
{
    int         i, j;
    cparticle_t *p;

    for (i = 0; i < 64; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;

        p->color = 0xd4 + (Q_rand() & 3); // green

        p->org[0] = org[0] + crand() * 8;
        p->org[1] = org[1] + crand() * 8;
        p->org[2] = org[2] + crand() * 8;

        for (j = 0; j < 3; j++)
            p->vel[j] = crand() * 8;

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY * 0.2f;
        p->alpha = 1.0f;

        p->alphavel = -1.0f / (1.0f + frand() * 0.3f);
    }
}


/*
===============
CL_ExplosionParticles
===============
*/
void CL_ExplosionParticles(const vec3_t org)
{
    int         i, j;
    cparticle_t *p;

    for (i = 0; i < 256; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        p->color = 0xe0 + (Q_rand() & 7);

        for (j = 0; j < 3; j++) {
            p->org[j] = org[j] + ((int)(Q_rand() % 32) - 16);
            p->vel[j] = (int)(Q_rand() % 384) - 192;
        }

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -0.8f / (0.5f + frand() * 0.3f);
    }
}

/*
===============
CL_BigTeleportParticles
===============
*/
void CL_BigTeleportParticles(const vec3_t org)
{
    static const byte   colortable[4] = {2 * 8, 13 * 8, 21 * 8, 18 * 8};
    int         i;
    cparticle_t *p;
    float       angle, dist;

    for (i = 0; i < 4096; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;

        p->color = colortable[Q_rand() & 3];

        angle = (Q_rand() & 1023) * (M_PIf * 2 / 1023);
        dist = Q_rand() & 31;
        p->org[0] = org[0] + cosf(angle) * dist;
        p->vel[0] = cosf(angle) * (70 + (Q_rand() & 63));
        p->accel[0] = -cosf(angle) * 100;

        p->org[1] = org[1] + sinf(angle) * dist;
        p->vel[1] = sinf(angle) * (70 + (Q_rand() & 63));
        p->accel[1] = -sinf(angle) * 100;

        p->org[2] = org[2] + 8 + (Q_rand() % 90);
        p->vel[2] = -100 + (int)(Q_rand() & 31);
        p->accel[2] = PARTICLE_GRAVITY * 4;
        p->alpha = 1.0f;

        p->alphavel = -0.3f / (0.5f + frand() * 0.3f);
    }
}


/*
===============
CL_BlasterParticles

Wall impact puffs
===============
*/
void CL_BlasterParticles(const vec3_t org, const vec3_t dir)
{
    int         i, j;
    cparticle_t *p;
    float       d;

    for (i = 0; i < 40; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        p->color = 0xe0 + (Q_rand() & 7);

        d = Q_rand() & 15;
        for (j = 0; j < 3; j++) {
            p->org[j] = org[j] + ((int)(Q_rand() & 7) - 4) + d * dir[j];
            p->vel[j] = dir[j] * 30 + crand() * 40;
        }

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -1.0f / (0.5f + frand() * 0.3f);
    }
}


/*
===============
CL_BlasterTrail

===============
*/
void CL_BlasterTrail(centity_t *ent, const vec3_t end)
{
    vec3_t      move;
    vec3_t      vec;
    int         i, j, count;
    cparticle_t *p;
    const int   dec = 5;

    VectorSubtract(end, ent->lerp_origin, vec);
    count = VectorNormalize(vec) / dec;
    if (!count)
        return;

    VectorCopy(ent->lerp_origin, move);
    VectorScale(vec, dec, vec);

    for (i = 0; i < count; i++) {
        p = CL_AllocParticle();
        if (!p)
            break;
        VectorClear(p->accel);

        p->time = cl.time;

        p->alpha = 1.0f;
        p->alphavel = -1.0f / (0.3f + frand() * 0.2f);
        p->color = 0xe0;
        for (j = 0; j < 3; j++) {
            p->org[j] = move[j] + crand();
            p->vel[j] = crand() * 5;
        }

        VectorAdd(move, vec, move);
    }

    VectorCopy(move, ent->lerp_origin);
}

/*
===============
CL_FlagTrail

===============
*/
void CL_FlagTrail(centity_t *ent, const vec3_t end, int color)
{
    vec3_t      move;
    vec3_t      vec;
    int         i, j, count;
    cparticle_t *p;
    const int   dec = 5;

    VectorSubtract(end, ent->lerp_origin, vec);
    count = VectorNormalize(vec) / dec;
    if (!count)
        return;

    VectorCopy(ent->lerp_origin, move);
    VectorScale(vec, dec, vec);

    for (i = 0; i < count; i++) {
        p = CL_AllocParticle();
        if (!p)
            break;
        VectorClear(p->accel);

        p->time = cl.time;

        p->alpha = 1.0f;
        p->alphavel = -1.0f / (0.8f + frand() * 0.2f);
        p->color = color;
        for (j = 0; j < 3; j++) {
            p->org[j] = move[j] + crand() * 16;
            p->vel[j] = crand() * 5;
        }

        VectorAdd(move, vec, move);
    }

    VectorCopy(move, ent->lerp_origin);
}

/*
===============
CL_DiminishingTrail

Now combined with CL_RocketTrail().
===============
*/
void CL_DiminishingTrail(centity_t *ent, const vec3_t end, diminishing_trail_t type)
{
    static const byte  colors[DT_COUNT] = { 0xe8, 0xdb, 0x04, 0x04, 0xd8 };
    static const float alphas[DT_COUNT] = { 0.4f, 0.4f, 0.2f, 0.2f, 0.4f };
    vec3_t      move;
    vec3_t      vec;
    int         i, j, count;
    cparticle_t *p;
    const bool  blendo = Com_GameIsBlendo();
    const float dec = blendo ? 1.0f : 0.5f;
    float       orgscale;
    float       velscale;

    VectorSubtract(end, ent->lerp_origin, vec);
    count = VectorNormalize(vec) / dec;
    if (!count)
        return;

    VectorCopy(ent->lerp_origin, move);
    VectorScale(vec, dec, vec);

    if (ent->trailcount > 900) {
        orgscale = 4;
        velscale = 15;
    } else if (ent->trailcount > 800) {
        orgscale = 2;
        velscale = 10;
    } else {
        orgscale = 1;
        velscale = 5;
    }

    for (i = 0; i < count; i++) {
        // drop less particles as it flies
        if ((Q_rand() & (blendo ? 511 : 1023)) < ent->trailcount) {
            p = CL_AllocParticle();
            if (!p)
                break;

            VectorClear(p->accel);
            p->time = cl.time;

            if (blendo && (type == DT_GIB || type == DT_GREENGIB)) {
                p->color = -1;
                if (type == DT_GREENGIB) {
                    p->rgba = COLOR_RGBA(255, 180, 50, 255);
                    p->alpha = 1.0f;
                    p->alphavel = -0.5f / (1.0f + frand() * 0.4f);
                    p->scale = 5.0f;
                    p->scalevel = -1.0f;
                    p->image = cl_blendo_media.blood;
                    p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
                } else {
                    p->rgba = COLOR_RGBA(255, 0, 0, 255);
                    p->alpha = 0.85f;
                    p->alphavel = -0.75f / (1.0f + frand() * 0.4f);
                    p->scale = 3.0f + frand() * 2.0f;
                    p->scalevel = 0.0f;
                    p->angle = frand() * 360.0f;
                    p->image = cl_blendo_media.blood_red ? cl_blendo_media.blood_red : cl_blendo_media.blood;
                    p->flags = CPART_WORLD_SCALE;
                }
                for (j = 0; j < 3; j++) {
                    p->org[j] = move[j] + crand() * orgscale;
                    p->vel[j] = crand() * velscale;
                }
                p->accel[2] = -PARTICLE_GRAVITY;
                if ((Q_rand() & 3) == 0) {
                    p->flags |= CPART_BLOOD_SPLAT;
                    VectorCopy(p->org, p->dir);
                }
            } else if (blendo && type == DT_GRENADE) {
                bool in_water = cl.bsp && cl.bsp->nodes &&
                                (CM_PointContents(move, cl.bsp->nodes, cl.csr.extended) & MASK_WATER);
                p->color = -1;
                p->rgba = COLOR_RGBA(255, 255, 255, 255);
                if (in_water) {
                    p->alpha = 0.75f;
                    p->alphavel = -0.2f / (1.0f + frand() * 0.2f);
                    VectorCopy(move, p->org);
                    p->vel[0] = crand() * 9.0f;
                    p->vel[1] = crand() * 9.0f;
                    p->vel[2] = crand() * 9.0f + 5.0f;
                    p->scale = 1.0f + frand() * 3.0f;
                    p->scalevel = 1.0f;
                    p->angle = crand() * 360.0f;
                    p->image = cl_blendo_media.bubble;
                    p->flags = CPART_WORLD_SCALE;
                } else {
                    /* Gravity Bone airplane contrail / grenade smoke (//bcccc) */
                    p->alpha = 0.5f;
                    p->alphavel = -0.35f;
                    for (j = 0; j < 3; j++) {
                        p->org[j] = move[j] + crand() * orgscale;
                        p->vel[j] = crand() * velscale;
                    }
                    p->accel[2] = 20.0f;
                    p->scale = 5.0f;
                    p->scalevel = 5.0f;
                    p->angle = crand() * 180.0f;
                    p->anglevel = crand() * 50.0f;
                    p->image = cl_blendo_media.smoke;
                    p->flags = CPART_WORLD_SCALE;
                }
            } else if (blendo && type == DT_ROCKET) {
                p->color = -1;
                p->rgba = COLOR_RGBA(255, 255, 255, 255);
                p->alpha = 0.5f;
                p->alphavel = -0.5f;
                for (j = 0; j < 3; j++) {
                    p->org[j] = move[j] + crand() * orgscale;
                    p->vel[j] = crand() * velscale;
                }
                p->accel[2] = 20.0f;
                p->scale = 5.0f;
                p->scalevel = 5.0f;
                p->angle = crand() * 180.0f;
                p->anglevel = crand() * 50.0f;
                p->image = cl_blendo_media.smoke;
                p->flags = CPART_WORLD_SCALE;
            } else {
                p->alpha = 1.0f;
                p->alphavel = -1.0f / (1 + frand() * alphas[type]);

                for (j = 0; j < 3; j++) {
                    p->org[j] = move[j] + crand() * orgscale;
                    p->vel[j] = crand() * velscale;
                }

                if (type >= DT_ROCKET)
                    p->accel[2] = 20;
                else
                    p->vel[2] -= PARTICLE_GRAVITY;

                if (type == DT_FIREBALL)
                    p->color = colors[type] + (1024 - ent->trailcount) / 64;
                else
                    p->color = colors[type] + (Q_rand() & 7);
            }
        }

        // rocket fire (non-diminishing)
        if (type == DT_ROCKET && (Q_rand() & (blendo ? 7 : 15)) == 0) {
            p = CL_AllocParticle();
            if (!p)
                break;

            VectorClear(p->accel);
            p->time = cl.time;

            if (blendo) {
                p->color = -1;
                p->rgba = COLOR_RGBA(255, 140, 35, 255);
                p->alpha = 0.9f;
                p->alphavel = -2.2f / (0.5f + frand() * 0.25f);
                for (j = 0; j < 3; j++) {
                    p->org[j] = move[j] + crand() * 4.0f;
                    p->vel[j] = crand() * 16.0f;
                }
                p->scale = 6.0f;
                p->scalevel = -8.0f;
                p->image = cl_blendo_media.blaster ? cl_blendo_media.blaster : cl_blendo_media.basic;
                p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
            } else {
                p->alpha = 1.0f;
                p->alphavel = -1.0f / (1 + frand() * 0.2f);
                p->color = 0xdc + (Q_rand() & 3);
                for (j = 0; j < 3; j++) {
                    p->org[j] = move[j] + crand() * 5;
                    p->vel[j] = crand() * 20;
                }
                p->accel[2] = -PARTICLE_GRAVITY;
            }
        }

        ent->trailcount -= 5;
        if (ent->trailcount < 100)
            ent->trailcount = 100;
        VectorAdd(move, vec, move);
    }

    VectorCopy(move, ent->lerp_origin);
}

/*
===============
CL_RailTrail

===============
*/
void CL_OldRailTrail(void)
{
    vec3_t      move;
    vec3_t      vec;
    float       len;
    int         j;
    cparticle_t *p;
    float       dec;
    vec3_t      right, up;
    int         i;
    float       d, c, s;
    vec3_t      dir;

    VectorCopy(te.pos1, move);
    VectorSubtract(te.pos2, te.pos1, vec);

    // N64 dlight end light
    cdlight_t *dl = CL_AllocDlight(0);
    VectorCopy(te.pos2, dl->origin);
    dl->die = cl.time + 2000;
    dl->radius = 150;
    dl->color[0] = 0.25f;
    dl->color[1] = 0.25f;
    dl->color[2] = 1.0f;
    dl->fade = true;

    len = VectorNormalize(vec);

    MakeNormalVectors(vec, right, up);

    for (i = 0; i < len; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        VectorClear(p->accel);

        d = i * 0.1f;
        c = cosf(d);
        s = sinf(d);

        VectorScale(right, c, dir);
        VectorMA(dir, s, up, dir);

        p->alpha = 1.0f;
        p->alphavel = -1.0f / (1 + frand() * 0.2f);
        p->color = 0x74 + (Q_rand() & 7);
        for (j = 0; j < 3; j++) {
            p->org[j] = move[j] + dir[j] * 3;
            p->vel[j] = dir[j] * 6;
        }

        VectorAdd(move, vec, move);
    }

    dec = 0.75f;
    VectorScale(vec, dec, vec);
    VectorCopy(te.pos1, move);

    while (len > 0) {
        len -= dec;

        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        VectorClear(p->accel);

        p->alpha = 1.0f;
        p->alphavel = -1.0f / (0.6f + frand() * 0.2f);
        p->color = Q_rand() & 15;

        for (j = 0; j < 3; j++) {
            p->org[j] = move[j] + crand() * 3;
            p->vel[j] = crand() * 3;
        }

        VectorAdd(move, vec, move);
    }
}


/*
===============
CL_BubbleTrail

===============
*/
void CL_BubbleTrail(const vec3_t start, const vec3_t end)
{
    vec3_t      move;
    vec3_t      vec;
    float       len;
    int         i, j;
    cparticle_t *p;
    float       dec;

    VectorCopy(start, move);
    VectorSubtract(end, start, vec);
    len = VectorNormalize(vec);

    dec = 32;
    VectorScale(vec, dec, vec);

    for (i = 0; i < len; i += dec) {
        p = CL_AllocParticle();
        if (!p)
            return;

        VectorClear(p->accel);
        p->time = cl.time;

        p->alpha = 1.0f;
        p->alphavel = -1.0f / (1 + frand() * 0.2f);
        p->color = 4 + (Q_rand() & 7);
        for (j = 0; j < 3; j++) {
            p->org[j] = move[j] + crand() * 2;
            p->vel[j] = crand() * 5;
        }
        p->vel[2] += 6;

        VectorAdd(move, vec, move);
    }
}


/*
===============
CL_FlyParticles
===============
*/

#define BEAMLENGTH  16

static void CL_FlyParticles(const vec3_t origin, int count)
{
    int         i;
    cparticle_t *p;
    float       angle;
    float       sp, sy, cp, cy;
    vec3_t      forward;
    float       dist;
    float       ltime;

    if (count > NUMVERTEXNORMALS)
        count = NUMVERTEXNORMALS;

    ltime = cl.time * 0.001f;
    for (i = 0; i < count; i += 2) {
        p = CL_AllocParticle();
        if (!p)
            return;

        angle = ltime * avelocities[i][0];
        sy = sinf(angle);
        cy = cosf(angle);
        angle = ltime * avelocities[i][1];
        sp = sinf(angle);
        cp = cosf(angle);

        forward[0] = cp * cy;
        forward[1] = cp * sy;
        forward[2] = -sp;

        p->time = cl.time;

        dist = sinf(ltime + i) * 64;
        p->org[0] = origin[0] + bytedirs[i][0] * dist + forward[0] * BEAMLENGTH;
        p->org[1] = origin[1] + bytedirs[i][1] * dist + forward[1] * BEAMLENGTH;
        p->org[2] = origin[2] + bytedirs[i][2] * dist + forward[2] * BEAMLENGTH;

        VectorClear(p->vel);
        VectorClear(p->accel);

        p->color = 0;

        p->alpha = 1;
        p->alphavel = INSTANT_PARTICLE;
    }
}

void CL_FlyEffect(centity_t *ent, const vec3_t origin)
{
    int     n;
    int     count;
    int     starttime;

    if (ent->fly_stoptime < cl.time) {
        starttime = cl.time;
        ent->fly_stoptime = cl.time + 60000;
    } else {
        starttime = ent->fly_stoptime - 60000;
    }

    n = cl.time - starttime;
    if (n < 20000)
        count = n * NUMVERTEXNORMALS / 20000;
    else {
        n = ent->fly_stoptime - cl.time;
        if (n < 20000)
            count = n * NUMVERTEXNORMALS / 20000;
        else
            count = NUMVERTEXNORMALS;
    }

    CL_FlyParticles(origin, count);
}


/*
===============
CL_BfgParticles
===============
*/
void CL_BfgParticles(const entity_t *ent)
{
    int         i;
    cparticle_t *p;
    float       angle;
    float       sp, sy, cp, cy;
    vec3_t      forward;
    float       dist;
    float       ltime;

    ltime = cl.time * 0.001f;
    for (i = 0; i < NUMVERTEXNORMALS; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        angle = ltime * avelocities[i][0];
        sy = sinf(angle);
        cy = cosf(angle);
        angle = ltime * avelocities[i][1];
        sp = sinf(angle);
        cp = cosf(angle);

        forward[0] = cp * cy;
        forward[1] = cp * sy;
        forward[2] = -sp;

        p->time = cl.time;

        dist = sinf(ltime + i) * 64;
        p->org[0] = ent->origin[0] + bytedirs[i][0] * dist + forward[0] * BEAMLENGTH;
        p->org[1] = ent->origin[1] + bytedirs[i][1] * dist + forward[1] * BEAMLENGTH;
        p->org[2] = ent->origin[2] + bytedirs[i][2] * dist + forward[2] * BEAMLENGTH;

        VectorClear(p->vel);
        VectorClear(p->accel);

        dist = Distance(p->org, ent->origin) / 90.0f;
        p->color = floorf(0xd0 + dist * 7);

        p->alpha = 1.0f - dist;
        p->alphavel = INSTANT_PARTICLE;
    }
}


/*
===============
CL_BFGExplosionParticles
===============
*/
//FIXME combined with CL_ExplosionParticles
void CL_BFGExplosionParticles(const vec3_t org)
{
    int         i, j;
    cparticle_t *p;

    for (i = 0; i < 256; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;

        p->time = cl.time;
        p->color = 0xd0 + (Q_rand() & 7);

        for (j = 0; j < 3; j++) {
            p->org[j] = org[j] + ((int)(Q_rand() % 32) - 16);
            p->vel[j] = (int)(Q_rand() % 384) - 192;
        }

        p->accel[0] = p->accel[1] = 0;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;

        p->alphavel = -0.8f / (0.5f + frand() * 0.3f);
    }
}


/*
===============
CL_TeleportParticles

===============
*/
void CL_TeleportParticles(const vec3_t org)
{
    int         i, j, k;
    cparticle_t *p;
    float       vel;
    vec3_t      dir;

    for (i = -16; i <= 16; i += 4)
        for (j = -16; j <= 16; j += 4)
            for (k = -16; k <= 32; k += 4) {
                p = CL_AllocParticle();
                if (!p)
                    return;

                p->time = cl.time;
                p->color = 7 + (Q_rand() & 7);

                p->alpha = 1.0f;
                p->alphavel = -1.0f / (0.3f + (Q_rand() & 7) * 0.02f);

                p->org[0] = org[0] + i + (Q_rand() & 3);
                p->org[1] = org[1] + j + (Q_rand() & 3);
                p->org[2] = org[2] + k + (Q_rand() & 3);

                dir[0] = j * 8;
                dir[1] = i * 8;
                dir[2] = k * 8;

                VectorNormalize(dir);
                vel = 50 + (Q_rand() & 63);
                VectorScale(dir, vel, p->vel);

                p->accel[0] = p->accel[1] = 0;
                p->accel[2] = -PARTICLE_GRAVITY;
            }
}

extern int          r_numparticles;
extern particle_t   r_particles[MAX_PARTICLES];

/*
===============
CL_AddParticles
===============
*/
void CL_AddParticles(void)
{
    cparticle_t     *p, *next;
    float           alpha, scale;
    float           time, time2;
    cparticle_t     *active, *tail;
    particle_t      *part;
    struct {
        vec3_t  pos;
        vec3_t  normal;
        bool    green;
    } splats[16];
    int num_splats = 0;

    active = NULL;
    tail = NULL;

    for (p = active_particles; p; p = next) {
        next = p->next;

        if (p->alphavel != INSTANT_PARTICLE) {
            time = (cl.time - p->time) * 0.001f;
            alpha = p->alpha + time * p->alphavel;
            if (alpha <= 0) {
                // faded out
                p->next = free_particles;
                free_particles = p;
                continue;
            }
        } else {
            time = 0.0f;
            alpha = p->alpha;
        }

        scale = p->scale + time * p->scalevel;
        if (p->scalevel != 0.0f && scale <= 0.05f) {
            p->next = free_particles;
            free_particles = p;
            continue;
        }

        time2 = time * time;
        vec3_t cur_org;
        cur_org[0] = p->org[0] + p->vel[0] * time + p->accel[0] * time2;
        cur_org[1] = p->org[1] + p->vel[1] * time + p->accel[1] * time2;
        cur_org[2] = p->org[2] + p->vel[2] * time + p->accel[2] * time2;

        if ((p->flags & CPART_BLOOD_SPLAT) && cl.bsp && cl.bsp->nodes &&
            !VectorCompare(p->dir, cur_org)) {
            trace_t tr;
            CL_Trace(&tr, p->dir, cur_org, vec3_origin, vec3_origin, NULL, CONTENTS_SOLID);
            if (tr.fraction < 1.0f && !VectorEmpty(tr.plane.normal)) {
                if (num_splats < (int)q_countof(splats)) {
                    VectorCopy(tr.endpos, splats[num_splats].pos);
                    VectorCopy(tr.plane.normal, splats[num_splats].normal);
                    splats[num_splats].green = (p->rgba.g > 100);
                    num_splats++;
                }
                p->next = free_particles;
                free_particles = p;
                continue;
            }
            VectorCopy(cur_org, p->dir);
        }

        if (r_numparticles >= MAX_PARTICLES) {
            // Preserve remaining unrendered active particles on the active list (avoid pool leak).
            if (!tail)
                active = p;
            else
                tail->next = p;
            break;
        }
        part = &r_particles[r_numparticles++];

        p->next = NULL;
        if (!tail)
            active = tail = p;
        else {
            tail->next = p;
            tail = p;
        }

        VectorCopy(cur_org, part->origin);

        color_t out_rgba = p->rgba;
        if (p->flags & CPART_COLOR_VEL) {
            out_rgba.r = (byte)Q_clip((int)((float)out_rgba.r + p->colorvel[0] * time), 0, 255);
            out_rgba.g = (byte)Q_clip((int)((float)out_rgba.g + p->colorvel[1] * time), 0, 255);
            out_rgba.b = (byte)Q_clip((int)((float)out_rgba.b + p->colorvel[2] * time), 0, 255);
        }
        part->rgba = out_rgba;
        part->color = p->color;
        if (p->flags & CPART_OVERBRIGHT_ALPHA)
            part->alpha = min(alpha * 3.0f, 1.0f);
        else
            part->alpha = min(alpha, 1.0f);
        part->scale = scale;
        part->brightness = 1.0f;

        qhandle_t img = p->image;
        if (p->anim_count == 7) {
            int frame;
            if (alpha > 0.85f)      frame = 0;
            else if (alpha > 0.70f) frame = 1;
            else if (alpha > 0.50f) frame = 2;
            else if (alpha > 0.40f) frame = 3;
            else if (alpha > 0.25f) frame = 4;
            else if (alpha > 0.10f) frame = 5;
            else                    frame = 6;
            if (p->anim_images[frame])
                img = p->anim_images[frame];
        }
        part->image = img;
        part->flags = p->flags & (PART_FLAG_WORLD_SCALE | PART_FLAG_ADDITIVE | PART_FLAG_DECAL);
        VectorCopy(p->dir, part->dir);
        part->angle = p->angle + time * p->anglevel;

        if (p->alphavel == INSTANT_PARTICLE) {
            p->alphavel = 0.0f;
            p->alpha = 0.0f;
        }
    }

    active_particles = active;

    for (int i = 0; i < num_splats; i++) {
        CL_BlendoSpawnBloodDecal(splats[i].pos, splats[i].normal, splats[i].green);
        if (cl_blendo_sfx.fhit3 && (Q_rand() & 1)) {
            S_StartSound(splats[i].pos, 0, CHAN_BODY, cl_blendo_sfx.fhit3,
                         frand() * 0.6f + 0.4f, ATTN_NORM, 0);
        }
    }
}

/*
==============
CL_AddShadowLights
==============
*/
void CL_AddShadowLights(void)
{
    if (!cl.csr.extended || !cl.csr.max_shadowlights ||
        !cl_shadowlights->integer || !R_SupportsPerPixelLighting())
        return;

    size_t max_lights = min((size_t)cl.csr.max_shadowlights, (size_t)MAX_SHADOW_LIGHTS);
    for (size_t i = 0; i < max_lights; i++) {
        if (!*cl.configstrings[cl.csr.shadowlights + i])
            continue;

        int entnum = cl.shadowdefs[i].number;
        if (entnum <= 0 || entnum >= (int)cl.csr.max_edicts || entnum >= MAX_EDICTS)
            continue;

        centity_t *ent = &cl_entities[entnum];

        // Server removes toggled-off dynamic_light entities via SVF_NOCLIENT
        // and replicates active RF_CASTSHADOW entities over PHS, so presence
        // in the current snapshot is authoritative for enabled state.
        if (ent->serverframe != cl.frame.number)
            continue;

        color_t color;
        if (!ent->current.skinnum)
            color = COLOR_WHITE;
        else
            color.u32 = BigLong(ent->current.skinnum);

        cl_shadow_light_t *light = &cl.shadowdefs[i].light;
        if (ent->current.event == EV_PLAYER_TELEPORT ||
            ent->current.event == EV_OTHER_TELEPORT ||
            VectorCompare(ent->prev.origin, ent->current.origin)) {
            VectorCopy(ent->current.origin, light->origin);
        } else {
            LerpVector(ent->prev.origin, ent->current.origin, cl.lerpfrac, light->origin);
        }
        light->color = color;
        light->owner_entity = entnum;
        light->source_index = (int)i;
        light->strict_pvs = true;
        light->ignore_owner_casters = false;
        light->dynamic_shadow = false;

        if (light->max_fade_dist > 0.0f) {
            float max_dist = light->max_fade_dist;
            if (DistanceSquared(cl.refdef.vieworg, light->origin) > (max_dist * max_dist))
                continue;
        }

        V_AddLightExVis(light, true);
    }
}

/*
 * Blendo Games (Gravity Bone / Thirty Flights of Loving) media, events & custom FX
 */

void CL_RegisterBlendoMedia(void)
{
    memset(&cl_blendo_media, 0, sizeof(cl_blendo_media));

    cl_blendo_media.smoke        = R_RegisterImage("gfx/particles/smoke.tga",        IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.basic        = R_RegisterImage("gfx/particles/basic.tga",        IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.freonbasic   = R_RegisterImage("gfx/particles/freonbasic.tga",   IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.glass        = R_RegisterImage("gfx/particles/glass.tga",        IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.glass2       = R_RegisterImage("gfx/particles/glass2.tga",       IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.r_flash      = R_RegisterImage("gfx/particles/r_flash.tga",      IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.blaster      = R_RegisterImage("gfx/particles/blaster.tga",      IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.blood        = R_RegisterImage("gfx/particles/blood.tga",        IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.blood_drip   = R_RegisterImage("gfx/particles/blood_drip.tga",   IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.blood_red    = R_RegisterImage("gfx/particles/blood_red.tga",    IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.bubble       = R_RegisterImage("gfx/particles/bubble.tga",       IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.decal_bullet = R_RegisterImage("gfx/decals/bulletmark.tga",      IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.decal_shadow = R_RegisterImage("gfx/decals/shadow.tga",          IT_SPRITE, IF_OPTIONAL);
    cl_blendo_media.heart        = R_RegisterImage("gfx/particles/heart.tga",        IT_SPRITE, IF_OPTIONAL);

    for (int i = 0; i < 7; i++) {
        cl_blendo_media.r_explod[i] = R_RegisterImage(va("gfx/particles/r_explod_%d.tga", i + 1),
                                                      IT_SPRITE, IF_OPTIONAL);
    }
    for (int i = 0; i < 5; i++) {
        cl_blendo_media.decal_blood[i] = R_RegisterImage(va("gfx/decals/blood_%d.tga", i + 1),
                                                         IT_SPRITE, IF_OPTIONAL);
    }
    for (int i = 0; i < 4; i++) {
        cl_blendo_media.music[i] = R_RegisterImage(va("gfx/particles/music%d.tga", i + 1),
                                                   IT_SPRITE, IF_OPTIONAL);
        cl_blendo_media.shred[i] = R_RegisterImage(va("gfx/particles/shred%d.tga", i + 1),
                                                   IT_SPRITE, IF_OPTIONAL);
    }
}

static qhandle_t CL_BlendoRegisterOptionalSfx(const char *path)
{
    char full[MAX_QPATH];
    Q_snprintf(full, sizeof(full), "sound/%s", path);
    if (!FS_FileExists(full))
        return 0;
    return S_RegisterSound(path);
}

void CL_BlendoRegisterSounds(void)
{
    memset(&cl_blendo_sfx, 0, sizeof(cl_blendo_sfx));

    cl_blendo_sfx.fhit3         = CL_BlendoRegisterOptionalSfx("misc/fhit3.wav");
    cl_blendo_sfx.land0         = CL_BlendoRegisterOptionalSfx("player/land0.wav");
    cl_blendo_sfx.step_fallback = CL_BlendoRegisterOptionalSfx("player/step1.wav");

    for (int i = 0; i < 4; i++) {
        qhandle_t s = CL_BlendoRegisterOptionalSfx(va("player/pl_slosh%d.wav", i + 1));
        if (s)
            cl_blendo_sfx.slosh[cl_blendo_sfx.num_slosh++] = s;
        s = CL_BlendoRegisterOptionalSfx(va("player/pl_wade%d.wav", i + 1));
        if (s)
            cl_blendo_sfx.wade[cl_blendo_sfx.num_wade++] = s;
        s = CL_BlendoRegisterOptionalSfx(va("player/pl_ladder%d.wav", i + 1));
        if (s)
            cl_blendo_sfx.ladder[cl_blendo_sfx.num_ladder++] = s;
    }
    for (int i = 0; i < 2; i++) {
        qhandle_t s = CL_BlendoRegisterOptionalSfx(va("mud/wade_mud%d.wav", i + 1));
        if (s)
            cl_blendo_sfx.mud_wade[cl_blendo_sfx.num_mud_wade++] = s;
    }
}

void CL_BlendoPlayEventSound(int event, int entnum)
{
    qhandle_t sfx = 0;

    switch (event) {
    case KMQ2_EV_LOUDSTEP:
        sfx = cl_blendo_sfx.land0 ? cl_blendo_sfx.land0 : cl_blendo_sfx.step_fallback;
        break;
    case KMQ2_EV_SLOSH:
        if (cl_blendo_sfx.num_slosh > 0)
            sfx = cl_blendo_sfx.slosh[Q_rand() % cl_blendo_sfx.num_slosh];
        break;
    case KMQ2_EV_WADE:
        if (cl_blendo_sfx.num_wade > 0)
            sfx = cl_blendo_sfx.wade[Q_rand() % cl_blendo_sfx.num_wade];
        else if (cl_blendo_sfx.num_slosh > 0)
            sfx = cl_blendo_sfx.slosh[Q_rand() % cl_blendo_sfx.num_slosh];
        break;
    case KMQ2_EV_WADE_MUD:
        if (cl_blendo_sfx.num_mud_wade > 0)
            sfx = cl_blendo_sfx.mud_wade[Q_rand() % cl_blendo_sfx.num_mud_wade];
        else if (cl_blendo_sfx.num_slosh > 0)
            sfx = cl_blendo_sfx.slosh[Q_rand() % cl_blendo_sfx.num_slosh];
        break;
    case KMQ2_EV_CLIMB_LADDER:
        if (cl_blendo_sfx.num_ladder > 0)
            sfx = cl_blendo_sfx.ladder[Q_rand() % cl_blendo_sfx.num_ladder];
        else
            sfx = cl_blendo_sfx.step_fallback;
        break;
    case KMQ2_EV_PLAYER_TELEPORT2:
    default:
        return;
    }

    if (sfx)
        S_StartSound(NULL, entnum, CHAN_BODY, sfx, 1.0f, ATTN_NORM, 0);
}

static void CL_BlendoSpawnDecal(const vec3_t org, const vec3_t dir, float size,
                                qhandle_t image, color_t rgba, float alpha,
                                float alphavel, bool additive)
{
    if (!image || !cl.bsp || !cl.bsp->nodes)
        return;

    vec3_t n;
    VectorCopy(dir, n);
    if (VectorNormalize(n) < 0.001f)
        return;

    vec3_t start, end;
    VectorMA(org, 2.0f, n, start);
    VectorMA(org, -4.0f, n, end);

    trace_t tr;
    CL_Trace(&tr, start, end, vec3_origin, vec3_origin, NULL, MASK_SOLID);
    if (tr.fraction >= 1.0f || VectorEmpty(tr.plane.normal))
        return;

    cparticle_t *p = CL_AllocParticle();
    if (!p)
        return;
    p->time = cl.time;
    VectorCopy(tr.endpos, p->org);
    VectorClear(p->vel);
    VectorClear(p->accel);
    p->color = -1;
    p->rgba = rgba;
    p->scale = size;
    p->alpha = alpha;
    p->alphavel = alphavel;
    p->angle = (float)(Q_rand() % 360);
    p->image = image;
    p->flags = CPART_DECAL | (additive ? CPART_ADDITIVE : 0);
    VectorCopy(tr.plane.normal, p->dir);
}

static void CL_BlendoSpawnBloodDecal(const vec3_t pos, const vec3_t normal, bool green)
{
    qhandle_t img = cl_blendo_media.decal_blood[Q_rand() % 5];
    if (!img)
        img = cl_blendo_media.blood_red ? cl_blendo_media.blood_red : cl_blendo_media.blood;
    if (!img)
        return;

    cparticle_t *p = CL_AllocParticle();
    if (!p)
        return;
    p->time = cl.time;
    VectorCopy(pos, p->org);
    VectorClear(p->vel);
    VectorClear(p->accel);
    p->color = -1;
    p->rgba = green ? COLOR_RGBA(180, 220, 40, 230) : COLOR_RGBA(220, 20, 20, 235);
    p->scale = 10.0f + frand() * 8.0f;
    p->alpha = 0.95f;
    p->alphavel = -0.05f;
    p->angle = (float)(Q_rand() % 360);
    p->image = img;
    p->flags = CPART_DECAL;
    VectorCopy(normal, p->dir);
}

static void CL_BlendoBlasterDecal(const vec3_t org, const vec3_t dir, float size,
                                  uint8_t r, uint8_t g, uint8_t b)
{
    qhandle_t img = cl_blendo_media.freonbasic ? cl_blendo_media.freonbasic : cl_blendo_media.basic;
    if (!img)
        return;
    CL_BlendoSpawnDecal(org, dir, size * 0.4f, img, COLOR_RGBA(r, g, b, 255), 0.35f, -0.15f, true);
    CL_BlendoSpawnDecal(org, dir, size * 0.3f, img, COLOR_RGBA(r, g, b, 255), 0.25f, -0.45f, true);
}

void CL_BlendoBulletDecal(const vec3_t org, const vec3_t dir, float size)
{
    CL_BlendoSpawnDecal(org, dir, size, cl_blendo_media.decal_bullet,
                        COLOR_RGBA(255, 255, 255, 230), 0.85f, -0.04f, false);
}

void CL_BlendoFreonParticles(const vec3_t org, const vec3_t dir)
{
    /* Gravity Bone TE_FREONHIT: frost decal (size 7) + single quick mist puff */
    CL_BlendoBlasterDecal(org, dir, 7.0f, 100, 230, 250);

    cparticle_t *p = CL_AllocParticle();
    if (!p)
        return;
    p->time = cl.time;
    p->color = -1;
    p->rgba = COLOR_RGBA(100, 230, 250, 255);
    VectorSet(p->colorvel, 0.0f, -90.0f, -30.0f);
    p->scale = 2.5f + frand() * 1.5f;
    p->scalevel = -0.5f;
    for (int j = 0; j < 3; j++) {
        p->org[j] = org[j] + dir[j] * (2.0f + frand() * 3.0f);
        p->vel[j] = (dir[j] * 7.0f + crand() * 4.0f) * 0.75f;
    }
    VectorClear(p->accel);
    p->alpha = 0.85f;
    p->alphavel = -3.0f;
    p->image = cl_blendo_media.smoke;
    p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE | CPART_COLOR_VEL;
}

void CL_BlendoFreonTrail(const vec3_t start, const vec3_t end)
{
    /* Gravity Bone CL_FreonTrail: tight, fast-vanishing cyan frost stream */
    vec3_t move, vec;
    VectorCopy(start, move);
    VectorSubtract(end, start, vec);
    VectorMA(move, 0.5f, vec, move);
    float len = VectorNormalize(vec);
    float dec = 1.5f;
    VectorScale(vec, dec, vec);

    int steps = (len > 0.0f) ? min(14, max(4, (int)(len / dec))) : 6;
    for (int i = 0; i < steps; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(100, 210, 250, 255);
        VectorSet(p->colorvel, 0.0f, -90.0f, -30.0f);
        p->scale = 0.8f + frand() * 0.4f;
        p->scalevel = -4.0f;
        for (int j = 0; j < 3; j++) {
            p->org[j] = move[j] + crand() * 0.5f;
            p->vel[j] = crand() * 3.0f;
        }
        VectorClear(p->accel);
        p->alpha = 0.75f;
        p->alphavel = -12.0f / (0.5f + frand() * 0.3f);
        p->image = cl_blendo_media.smoke;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE | CPART_COLOR_VEL;
        VectorAdd(move, vec, move);
    }
}

void CL_BlendoSmokeParticles(const vec3_t org, const vec3_t dir, bool big, bool green_tint)
{
    if (green_tint) {
        /* Gravity Bone CL_burpgas: 8 expanding green smoke clouds */
        const float speed = 6.0f;
        for (int i = 0; i < 8; i++) {
            cparticle_t *p = CL_AllocParticle();
            if (!p)
                return;
            p->time = cl.time;
            p->color = -1;
            p->rgba = COLOR_RGBA(128, 255, 128, 255);
            VectorCopy(org, p->org);
            p->vel[0] = (dir[0] * 0.2f + crand() * 0.2f) * speed;
            p->vel[1] = (dir[1] * 0.2f + crand() * 0.2f) * speed;
            p->vel[2] = (dir[2] * 2.0f + crand() * 1.0f) * speed;
            VectorClear(p->accel);
            p->alpha = 0.4f;
            p->alphavel = -0.06f;
            p->scale = 0.8f + crand() * 0.2f;
            p->scalevel = 8.0f + crand() * 0.1f;
            p->image = cl_blendo_media.smoke;
            p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
        }
        return;
    }

    /* Gravity Bone CL_cigsmoke / CL_cigbigsmoke */
    const float speed = 0.75f;
    cparticle_t *p = CL_AllocParticle();
    if (!p)
        return;
    p->time = cl.time;
    p->color = -1;
    p->rgba = COLOR_RGBA(190, 190, 190, 255);
    VectorCopy(org, p->org);
    VectorClear(p->accel);
    if (big) {
        p->vel[0] = (dir[0] * 0.2f + crand() * 0.9f) * speed;
        p->vel[1] = (dir[1] * 0.2f + crand() * 0.9f) * speed;
        p->vel[2] = (dir[2] * 6.0f + crand() * 4.0f) * speed;
        p->alpha = 0.7f;
        p->alphavel = -0.3f;
        p->scale = 0.6f + frand() * 0.5f;
        p->scalevel = 2.0f + frand() * 1.5f;
    } else {
        p->vel[0] = (dir[0] * 0.2f + crand() * 0.2f) * speed;
        p->vel[1] = (dir[1] * 0.2f + crand() * 0.2f) * speed;
        p->vel[2] = (dir[2] * 2.0f + crand() * 1.0f) * speed;
        p->alpha = 0.5f;
        p->alphavel = -0.06f;
        p->scale = 0.3f + frand() * 0.2f;
        p->scalevel = 0.35f + frand() * 0.15f;
    }
    p->image = cl_blendo_media.smoke;
    p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
}

void CL_BlendoGlassParticles(const vec3_t org, const vec3_t dir, int count)
{
    /* Gravity Bone CL_wineglassbreak: count pairs of glass.tga + glass2.tga shards */
    const float speed = 7.0f;
    vec3_t d;
    VectorCopy(dir, d);
    d[2] += 5.0f;

    for (int i = 0; i < count; i++) {
        for (int variant = 0; variant < 2; variant++) {
            cparticle_t *p = CL_AllocParticle();
            if (!p)
                return;
            p->time = cl.time;
            p->color = -1;
            p->rgba = COLOR_RGBA(255, 255, 255, 255);
            for (int j = 0; j < 3; j++)
                p->org[j] = org[j] + crand() * 0.3f;
            float spread = variant ? 3.9f : 2.9f;
            p->vel[0] = (d[0] * 0.2f + crand() * spread) * speed;
            p->vel[1] = (d[1] * 0.2f + crand() * spread) * speed;
            p->vel[2] = (d[2] * 2.0f + crand() * (variant ? 2.0f : 1.0f)) * speed;
            p->accel[0] = p->accel[1] = 0.0f;
            p->accel[2] = -PARTICLE_GRAVITY;
            p->alpha = 0.8f;
            p->alphavel = -0.06f;
            p->scale = max(0.3f, 0.9f + crand() * 0.7f);
            p->angle = (float)(Q_rand() % 360);
            p->anglevel = crand() * 180.0f;
            p->image = variant ? cl_blendo_media.glass2 : cl_blendo_media.glass;
            p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
        }
    }
}

void CL_BlendoBloodCough(const vec3_t org, const vec3_t dir)
{
    for (int i = 0; i < 24; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(180 + (Q_rand() & 47), 18, 22, 235);
        p->scale = 2.0f + frand() * 1.6f;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + crand() * 4.0f;
            p->vel[j] = dir[j] * 60.0f + crand() * 45.0f;
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY * 0.9f;
        p->alpha = 1.0f;
        p->alphavel = -0.8f / (0.6f + frand() * 0.4f);
        p->image = cl_blendo_media.blood;
        p->flags = CPART_WORLD_SCALE;
    }
}

void CL_BlendoShredParticles(const vec3_t org, const vec3_t dir)
{
    const color_t palette[4] = {
        COLOR_RGBA(250, 248, 240, 240),
        COLOR_RGBA(240, 225, 195, 240),
        COLOR_RGBA(230, 235, 245, 240),
        COLOR_RGBA(255, 215, 140, 240),
    };
    for (int i = 0; i < 28; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = palette[i & 3];
        qhandle_t img = cl_blendo_media.shred[i & 3];
        p->scale = img ? (2.4f + frand() * 1.8f) : (1.6f + frand() * 1.4f);
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + crand() * 8.0f;
            p->vel[j] = dir[j] * 40.0f + crand() * 55.0f;
        }
        p->vel[2] += 35.0f + frand() * 35.0f;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY * 0.35f;
        p->alpha = 1.0f;
        p->alphavel = -0.4f / (0.8f + frand() * 0.7f);
        if (img) {
            p->image = img;
            p->angle = (float)(Q_rand() % 360);
            p->anglevel = crand() * 140.0f;
            p->flags = CPART_WORLD_SCALE;
        }
    }
}

void CL_BlendoMusicParticles(const vec3_t org)
{
    for (int i = 0; i < 6; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        qhandle_t img = cl_blendo_media.music[i & 3];
        p->rgba = img ? COLOR_RGBA(255, 255, 255, 245) : COLOR_RGBA(255, 230, 120, 245);
        p->scale = img ? (4.0f + frand() * 2.0f) : (2.6f + frand() * 1.2f);
        p->org[0] = org[0] + crand() * 10.0f;
        p->org[1] = org[1] + crand() * 10.0f;
        p->org[2] = org[2] + frand() * 8.0f;
        p->vel[0] = crand() * 16.0f;
        p->vel[1] = crand() * 16.0f;
        p->vel[2] = 28.0f + frand() * 24.0f;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = 6.0f;
        p->alpha = 1.0f;
        p->alphavel = -0.55f / (0.8f + frand() * 0.5f);
        if (img) {
            p->image = img;
            p->flags = CPART_WORLD_SCALE;
        }
    }
}

void CL_BlendoHeartParticles(const vec3_t org, const vec3_t dir)
{
    for (int i = 0; i < 8; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        qhandle_t img = cl_blendo_media.heart;
        p->rgba = img ? COLOR_RGBA(255, 255, 255, 245)
                      : COLOR_RGBA(255, 90 + (Q_rand() & 63), 130 + (Q_rand() & 63), 245);
        p->scale = img ? (4.5f + frand() * 2.0f) : (2.8f + frand() * 1.2f);
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + crand() * 8.0f;
            p->vel[j] = dir[j] * 18.0f + crand() * 14.0f;
        }
        p->vel[2] += 26.0f + frand() * 18.0f;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = 8.0f;
        p->alpha = 1.0f;
        p->alphavel = -0.5f / (0.8f + frand() * 0.6f);
        if (img) {
            p->image = img;
            p->flags = CPART_WORLD_SCALE;
        }
    }
}

void CL_BlendoWaterfallParticles(const vec3_t org)
{
    /* Gravity Bone CL_WaterfallParticles (TE_EXPLOSION1_NP in maps/parlo1.bsp) */
    const float speed = 0.75f;
    const color_t wf_col = COLOR_RGBA(190, 170, 255, 255);

    /* 1. Top wash mist */
    cparticle_t *p = CL_AllocParticle();
    if (p) {
        p->time = cl.time;
        p->color = -1;
        p->rgba = wf_col;
        p->org[0] = org[0] + (-32.0f + frand() * 64.0f);
        p->org[1] = org[1] + (-32.0f + frand() * 64.0f);
        p->org[2] = org[2] + (-8.0f + frand() * 16.0f);
        p->vel[0] = crand() * 64.0f * speed;
        p->vel[1] = crand() * 64.0f * speed;
        p->vel[2] = crand() * 64.0f * speed;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 0.4f;
        p->alphavel = -0.3f / (0.5f + frand() * 0.3f);
        p->scale = 16.0f;
        p->scalevel = 96.0f;
        p->image = cl_blendo_media.smoke;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    /* 2. Main falling torrent */
    for (int i = 0; i < 2; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = wf_col;
        p->org[0] = org[0] + (-6.0f + frand() * 12.0f);
        p->org[1] = org[1] + (-6.0f + frand() * 12.0f);
        p->org[2] = org[2] + (-6.0f + frand() * 12.0f);
        p->vel[0] = crand() * 8.0f * speed;
        p->vel[1] = crand() * 8.0f * speed;
        p->vel[2] = crand() * 128.0f * speed;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 0.3f;
        p->alphavel = -0.1f;
        p->scale = 32.0f;
        p->scalevel = 16.0f;
        p->image = cl_blendo_media.smoke;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    /* 3. Falling spray droplets */
    float drop_speed = speed * (frand() * 2.9f);
    for (int i = 0; i < 2; i++) {
        p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = wf_col;
        p->org[0] = org[0] + (-12.0f + frand() * 24.0f);
        p->org[1] = org[1] + (-12.0f + frand() * 24.0f);
        p->org[2] = org[2] + (-12.0f + frand() * 24.0f);
        p->vel[0] = crand() * 8.0f * drop_speed;
        p->vel[1] = crand() * 8.0f * drop_speed;
        p->vel[2] = crand() * 40.0f * drop_speed;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -0.15f;
        p->scale = 1.8f;
        p->scalevel = 0.1f;
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }
}

void CL_BlendoLavaParticles(const vec3_t org, const vec3_t dir)
{
    /* Gravity Bone CL_LavaParticles (TE_FLECHETTE from func_lavashooter) */
    const float speed = 0.75f;
    const color_t lava_col = COLOR_RGBA(255, 50, 10, 255);

    cparticle_t *p = CL_AllocParticle();
    if (p) {
        p->time = cl.time;
        p->color = -1;
        p->rgba = lava_col;
        p->org[0] = org[0] + dir[0] * (1.0f + frand() * 64.0f);
        p->org[1] = org[1] + dir[1] * (1.0f + frand() * 64.0f);
        p->org[2] = org[2] + dir[2] * (1.0f + frand() * 16.0f);
        for (int j = 0; j < 3; j++)
            p->vel[j] = (dir[j] * 75.0f + crand() * 40.0f) * speed;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -0.5f / (0.5f + frand() * 0.3f);
        p->scale = 96.0f;
        p->scalevel = -0.01f;
        p->image = cl_blendo_media.smoke;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    p = CL_AllocParticle();
    if (p) {
        float ember_speed = speed * 1.7f;
        p->time = cl.time;
        p->color = -1;
        p->rgba = lava_col;
        p->org[0] = org[0] + dir[0] * (1.0f + frand() * 48.0f);
        p->org[1] = org[1] + dir[1] * (1.0f + frand() * 48.0f);
        p->org[2] = org[2] + dir[2] * (1.0f + frand() * 16.0f);
        for (int j = 0; j < 3; j++)
            p->vel[j] = (dir[j] * 75.0f + crand() * 40.0f) * ember_speed;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -0.3f;
        p->scale = 14.0f;
        p->scalevel = -5.0f;
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }
}

void CL_BlendoExplosion(const vec3_t org, float size, bool big, bool rocket, bool decal)
{
    /* Gravity Bone / KMQuake2 particle explosion: 7-frame fireball + flash + sparks + dlight */
    float fire_size = (size > 0.0f) ? size : (rocket ? 150.0f : 75.0f);
    float flash_size = big ? 150.0f : 50.0f;
    int spark_spread = big ? 96 : 32;
    int spark_count = big ? 64 : 32;

    cparticle_t *p = CL_AllocParticle();
    if (p) {
        p->time = cl.time;
        VectorCopy(org, p->org);
        VectorClear(p->vel);
        VectorClear(p->accel);
        p->color = -1;
        p->rgba = COLOR_RGBA(255, 255, 255, 255);
        p->alpha = 1.0f;
        p->alphavel = rocket ? -2.0f : -1.5f;
        p->scale = fire_size;
        p->scalevel = 0.0f;
        p->image = cl_blendo_media.r_explod[0] ? cl_blendo_media.r_explod[0] : cl_blendo_media.smoke;
        if (cl_blendo_media.r_explod[0]) {
            p->anim_count = 7;
            for (int i = 0; i < 7; i++)
                p->anim_images[i] = cl_blendo_media.r_explod[i];
        }
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE | CPART_OVERBRIGHT_ALPHA;
    }

    p = CL_AllocParticle();
    if (p) {
        p->time = cl.time;
        VectorCopy(org, p->org);
        VectorClear(p->vel);
        VectorClear(p->accel);
        p->color = -1;
        p->rgba = COLOR_RGBA(255, 175, 100, 255);
        p->alpha = 1.0f;
        p->alphavel = -1.75f;
        p->scale = flash_size;
        p->scalevel = -10.0f;
        p->image = (big && cl_blendo_media.r_flash) ? cl_blendo_media.r_flash :
                   (cl_blendo_media.blaster ? cl_blendo_media.blaster : cl_blendo_media.basic);
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    for (int i = 0; i < spark_count; i++) {
        p = CL_AllocParticle();
        if (!p)
            break;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(255, 100, 25, 255);
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((int)(Q_rand() % (unsigned)spark_spread) - (spark_spread / 2));
            p->vel[j] = (float)((int)(Q_rand() % 150u) - 75);
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -0.8f / (0.5f + frand() * 0.3f);
        p->scale = 6.0f;
        p->scalevel = -9.0f;
        p->image = cl_blendo_media.blaster ? cl_blendo_media.blaster : cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    cdlight_t *dl = CL_AllocDlight(0);
    VectorCopy(org, dl->origin);
    dl->radius = big ? 400.0f : 300.0f;
    dl->die = cl.time + 450;
    dl->color[0] = 1.0f;
    dl->color[1] = 0.514f;
    dl->color[2] = 0.0f;
    dl->fade = true;

    if (decal && cl_blendo_media.decal_shadow && cl.bsp && cl.bsp->nodes) {
        static const vec3_t dirs[6] = {
            { 0, 0, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }
        };
        for (int d = 0; d < 6; d++) {
            vec3_t end;
            VectorMA(org, 40.0f, dirs[d], end);
            trace_t tr;
            CL_Trace(&tr, org, end, vec3_origin, vec3_origin, NULL, MASK_SOLID);
            if (tr.fraction < 1.0f && !VectorEmpty(tr.plane.normal)) {
                cparticle_t *dp = CL_AllocParticle();
                if (dp) {
                    dp->time = cl.time;
                    VectorCopy(tr.endpos, dp->org);
                    VectorClear(dp->vel);
                    VectorClear(dp->accel);
                    dp->color = -1;
                    dp->rgba = COLOR_RGBA(20, 20, 20, 200);
                    dp->scale = big ? 75.0f : 50.0f;
                    dp->alpha = 0.7f;
                    dp->alphavel = -0.04f;
                    dp->angle = (float)(Q_rand() % 360);
                    dp->image = cl_blendo_media.decal_shadow;
                    dp->flags = CPART_DECAL;
                    VectorCopy(tr.plane.normal, dp->dir);
                }
                break;
            }
        }
    }
}

void CL_BlendoGunSmokeEffect(const vec3_t org, const vec3_t dir)
{
    for (int i = 0; i < 4; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(200, 200, 200, 220);
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + dir[j] * (2.0f + frand() * 4.0f) + crand() * 2.0f;
            p->vel[j] = dir[j] * 14.0f + crand() * 10.0f;
        }
        p->vel[2] += 10.0f;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = 12.0f;
        p->alpha = 0.55f;
        p->alphavel = -0.8f / (0.6f + frand() * 0.3f);
        p->scale = 4.0f + frand() * 2.0f;
        p->scalevel = 12.0f;
        p->angle = crand() * 180.0f;
        p->anglevel = crand() * 60.0f;
        p->image = cl_blendo_media.smoke;
        p->flags = CPART_WORLD_SCALE;
    }
}

void CL_BlendoBlasterImpact(const vec3_t org, const vec3_t dir,
                            uint8_t r, uint8_t g, uint8_t b,
                            int rvel, int gvel, int bvel, bool decal)
{
    const float speed = 0.75f;
    for (int i = 0; i < 24; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            break;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(r, g, b, 255);
        VectorSet(p->colorvel, (float)rvel, (float)gvel, (float)bvel);
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + dir[j] * (2.0f + frand() * 4.0f);
            p->vel[j] = (dir[j] * 75.0f + crand() * 40.0f) * speed;
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -0.5f / (0.5f + frand() * 0.3f);
        p->scale = 4.0f;
        p->scalevel = -0.5f;
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE | CPART_COLOR_VEL;
    }

    if (decal)
        CL_BlendoBlasterDecal(org, dir, 10.0f, r, g, b);

    cdlight_t *dl = CL_AllocDlight(0);
    VectorCopy(org, dl->origin);
    dl->radius = 150.0f;
    dl->die = cl.time + 180;
    dl->color[0] = (float)r * (1.0f / 255.0f);
    dl->color[1] = (float)g * (1.0f / 255.0f);
    dl->color[2] = (float)b * (1.0f / 255.0f);
    dl->fade = true;
}

void CL_BlendoBlasterTrail(centity_t *ent, const vec3_t end,
                           uint8_t r, uint8_t g, uint8_t b,
                           int rvel, int gvel, int bvel)
{
    vec3_t move, vec;
    VectorSubtract(end, ent->lerp_origin, vec);
    int count = (int)(VectorNormalize(vec) / 5.0f);
    if (count <= 0)
        return;

    VectorCopy(ent->lerp_origin, move);
    VectorScale(vec, 5.0f, vec);

    for (int i = 0; i < count; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            break;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(r, g, b, 255);
        VectorSet(p->colorvel, (float)rvel, (float)gvel, (float)bvel);
        VectorClear(p->accel);
        for (int j = 0; j < 3; j++) {
            p->org[j] = move[j] + crand();
            p->vel[j] = crand() * 5.0f;
        }
        p->alpha = 1.0f;
        p->alphavel = -1.0f / (0.3f + frand() * 0.2f);
        p->scale = 3.0f;
        p->scalevel = -4.0f;
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE | CPART_COLOR_VEL;
        VectorAdd(move, vec, move);
    }

    VectorCopy(move, ent->lerp_origin);
}

void CL_BlendoBlasterGlow(const vec3_t org, const vec3_t angles,
                          uint8_t r, uint8_t g, uint8_t b)
{
    vec3_t fwd;
    AngleVectors(angles, fwd, NULL, NULL);
    for (int i = -1; i <= 1; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        VectorMA(org, (float)i * 4.0f, fwd, p->org);
        VectorClear(p->vel);
        VectorClear(p->accel);
        p->color = -1;
        p->rgba = COLOR_RGBA(r, g, b, 255);
        p->alpha = 1.0f;
        p->alphavel = INSTANT_PARTICLE;
        p->scale = 3.5f;
        p->image = cl_blendo_media.blaster ? cl_blendo_media.blaster : cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }
}

void CL_BlendoBloodHit(const vec3_t org, const vec3_t dir, bool green, int count)
{
    for (int i = 0; i < count; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = green ? COLOR_RGBA(255, 180, 50, 255) : COLOR_RGBA(255, 0, 0, 255);
        float d = (float)(Q_rand() & 15);
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((int)(Q_rand() & 7u) - 4) + d * dir[j];
            p->vel[j] = dir[j] * (25.0f + frand() * 35.0f) + crand() * 30.0f;
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 0.9f;
        p->alphavel = -0.8f / (0.6f + frand() * 0.3f);
        p->scale = (i == 0) ? 9.0f : (3.5f + frand() * 2.5f);
        p->angle = crand() * 180.0f;
        p->anglevel = crand() * 100.0f;
        p->image = (i == 0 && cl_blendo_media.blood_red) ? cl_blendo_media.blood_red : cl_blendo_media.blood;
        p->flags = CPART_WORLD_SCALE | (i == 0 ? 0 : CPART_ADDITIVE);
        if ((i & 1) == 0) {
            p->flags |= CPART_BLOOD_SPLAT;
            VectorCopy(p->org, p->dir);
        }
    }
}

void CL_BlendoSteamParticles(const vec3_t org, const vec3_t dir, int count, int magnitude)
{
    /* Gravity Bone CL_ParticleSteamEffect2 (26 target_effect style 40 vents in hof1.bsp) */
    vec3_t r, u;
    MakeNormalVectors(dir, r, u);

    int clamped = min(count, 24);
    for (int i = 0; i < clamped; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(255, 255, 255, 255);
        VectorSet(p->colorvel, -50.0f, -50.0f, -50.0f);
        for (int j = 0; j < 3; j++)
            p->org[j] = org[j] + (float)magnitude * 0.1f * crand();
        VectorScale(dir, (float)magnitude, p->vel);
        float d = crand() * (float)magnitude / 3.0f;
        VectorMA(p->vel, d, r, p->vel);
        d = crand() * (float)magnitude / 3.0f;
        VectorMA(p->vel, d, u, p->vel);
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -1.0f / (0.9f + frand() * 0.3f);
        p->scale = 8.0f;
        p->scalevel = 32.0f;
        p->image = cl_blendo_media.smoke;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE | CPART_COLOR_VEL;
    }
}

void CL_BlendoShockSplash(const vec3_t org, const vec3_t dir)
{
    for (int i = 0; i < 32; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            return;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(140, 220, 255, 235);
        p->scale = 3.0f + frand() * 2.0f;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + dir[j] * (float)(i & 7) * 4.0f + crand() * 8.0f;
            p->vel[j] = dir[j] * 60.0f + crand() * 70.0f;
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY * 0.3f;
        p->alpha = 1.0f;
        p->alphavel = -1.2f / (0.4f + frand() * 0.3f);
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }
}

void CL_BlendoSparkParticles(const vec3_t org, const vec3_t dir, uint8_t r, uint8_t g, uint8_t b, int count)
{
    for (int i = 0; i < count; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            break;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(r, g, b, 235);
        p->scale = 2.8f + frand() * 1.6f;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((int)(Q_rand() & 3u) - 2);
            p->vel[j] = crand() * 26.0f + dir[j] * 40.0f;
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 0.85f;
        p->alphavel = -1.0f / (0.5f + frand() * 0.3f);
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    if (count > 0) {
        cdlight_t *dl = CL_AllocDlight(0);
        VectorCopy(org, dl->origin);
        dl->radius = (count > 8) ? 130.0f : 65.0f;
        dl->die = cl.time + 120;
        dl->color[0] = (float)r * (1.0f / 255.0f);
        dl->color[1] = (float)g * (1.0f / 255.0f);
        dl->color[2] = (float)b * (1.0f / 255.0f);
        dl->fade = true;
    }
}

void CL_BlendoElectricSparks(const vec3_t org, const vec3_t dir)
{
    for (int i = 0; i < 40; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p)
            break;
        p->time = cl.time;
        p->color = -1;
        p->rgba = COLOR_RGBA(60 + (Q_rand() & 31), 150 + (Q_rand() & 63), 255, 240);
        p->scale = 2.5f + frand() * 1.5f;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)(Q_rand() & 2) - 1.0f;
            p->vel[j] = crand() * 24.0f + dir[j] * 12.0f;
        }
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = -PARTICLE_GRAVITY;
        p->alpha = 1.0f;
        p->alphavel = -2.2f / (0.45f + frand() * 0.25f);
        p->image = cl_blendo_media.basic;
        p->flags = CPART_WORLD_SCALE | CPART_ADDITIVE;
    }

    cdlight_t *dl = CL_AllocDlight(0);
    VectorCopy(org, dl->origin);
    dl->radius = 65.0f;
    dl->die = cl.time + 120;
    dl->color[0] = 0.15f;
    dl->color[1] = 0.55f;
    dl->color[2] = 1.0f;
    dl->fade = true;
}

/*
==============
CL_ClearEffects

==============
*/
void CL_ClearEffects(void)
{
    CL_ClearLightStyles();
    CL_ClearParticles();
    CL_ClearDlights();
}

void CL_InitEffects(void)
{
    int i, j;

    for (i = 0; i < NUMVERTEXNORMALS; i++)
        for (j = 0; j < 3; j++)
            avelocities[i][j] = (Q_rand() & 255) * 0.01f;

    cl_lerp_lightstyles = Cvar_Get("cl_lerp_lightstyles", "1", 0);
    cl_rerelease_effects = Cvar_Get("cl_rerelease_effects", "1", 0);
    cl_muzzlelight_time = Cvar_Get("cl_muzzlelight_time", "100", 0);
    cl_shadowlights = Cvar_Get("cl_shadowlights", "1", 0);
    cl_flashlight_torso_sway = Cvar_Get("cl_flashlight_torso_sway", "1", CVAR_ARCHIVE);
}
