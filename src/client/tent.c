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
// cl_tent.c -- client side temporary entities

#include "client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/heretic2_client.h"
#include "client/liquid_splash.h"
#include "common/aspect.h"
#include "common/mdfour.h"
#include "common/game_profile.h"
#include "renderer/decals.h"
#include "renderer/liquids.h"
#include "renderer/material.h"
#include "renderer/presentation_fx.h"
#include "shared/kmq2_game.h"
#include "shared/sin_game.h"
#include "shared/m_flash.h"
#include "daikatana/dk_game.h"
#include "sof/sof_game.h"
#include "anachronox/anox_game.h"

static bool   cl_kmq2_rail_rgb_valid;
static float  cl_kmq2_rail_rgb[3];

static void CL_AddCombatDecal(const vec3_t pos, const vec3_t dir, float radius,
                              r_decal_kind_t kind, color_t color)
{
    if (!R_Decals_Enabled())
        return;
    const float angle = frand() * (2.0f * M_PIf);
    R_Decals_Add(pos, dir, radius, angle, kind, color, cl.time * 0.001f);
}

static void CL_AddExplosionDecals(const vec3_t pos, float radius)
{
    if (!R_Decals_Enabled())
        return;
    static const vec3_t dirs[6] = {
        {  0.0f,  0.0f,  1.0f },
        {  0.0f,  0.0f, -1.0f },
        {  1.0f,  0.0f,  0.0f },
        { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f },
        {  0.0f, -1.0f,  0.0f },
    };
    const float now = cl.time * 0.001f;
    for (int i = 0; i < 6; i++) {
        R_Decals_Add(pos, dirs[i], radius, frand() * (2.0f * M_PIf),
                     R_DECAL_SCORCH, COLOR_WHITE, now);
    }
}

static cvar_t *cl_compass_time;

qhandle_t   cl_sfx_ric1;
qhandle_t   cl_sfx_ric2;
qhandle_t   cl_sfx_ric3;
qhandle_t   cl_sfx_lashit;
qhandle_t   cl_sfx_spark5;
qhandle_t   cl_sfx_spark6;
qhandle_t   cl_sfx_spark7;
qhandle_t   cl_sfx_railg;
qhandle_t   cl_sfx_rockexp;
qhandle_t   cl_sfx_grenexp;
qhandle_t   cl_sfx_watrexp;

qhandle_t   cl_sfx_lightning;
qhandle_t   cl_sfx_disrexp;
static qhandle_t cl_sfx_pb2_splat[2];
static qhandle_t cl_sfx_pb2_grensplat[3];
static qhandle_t cl_mod_pb2_splat;

qhandle_t   cl_mod_explode;
qhandle_t   cl_mod_smoke;
qhandle_t   cl_mod_flash;
qhandle_t   cl_mod_parasite_segment;
qhandle_t   cl_mod_grapple_cable;
qhandle_t   cl_mod_explo4;
qhandle_t   cl_mod_bfg_explo;
qhandle_t   cl_mod_powerscreen;
qhandle_t   cl_mod_laser;
qhandle_t   cl_mod_dmspot;

qhandle_t   cl_img_flare;

qhandle_t   cl_mod_lightning;
qhandle_t   cl_mod_heatbeam;

qhandle_t   cl_mod_muzzles[MFLASH_TOTAL];

static qhandle_t   cl_mod_marker;

qhandle_t   cl_img_flare;

cvar_t          *cl_muzzleflashes;

#define MAX_FOOTSTEP_SFX    16

typedef struct {
    int         num_sfx;
    qhandle_t   sfx[MAX_FOOTSTEP_SFX];
} cl_footstep_sfx_t;

static cl_footstep_sfx_t    *cl_footstep_sfx;
static int                  cl_num_footsteps;
static qhandle_t            cl_last_footstep;

extern mtexinfo_t nulltexinfo;

/*
=================
CL_FindFootstepSurface
=================
*/
static int CL_FindFootstepSurface(int entnum)
{
    int footstep_id = FOOTSTEP_ID_DEFAULT;
    centity_t *cent = &cl_entities[entnum];

    // skip if no materials loaded
    if (cl_num_footsteps <= FOOTSTEP_RESERVED_COUNT)
        return footstep_id;

    // not in our frame so don't bother doing calculations
    if (cent->serverframe != cl.frame.number) {
        return footstep_id;
    }

    // allow custom footsteps to be disabled
    if (cl_footsteps->integer >= 2)
        return footstep_id;

    // use an X/Y only mins/maxs copy of the entity,
    // since we don't want it to get caught inside of any geometry above or below
    const vec3_t trace_mins = {cent->mins[0], cent->mins[1], 0};
    const vec3_t trace_maxs = {cent->maxs[0], cent->maxs[1], 0};

    // trace start position is the entity's current origin + { 0 0 1 },
    // so that entities with their mins at 0 won't get caught in the floor
    vec3_t trace_start;
    LerpVector(cent->prev.origin, cent->current.origin, cl.lerpfrac, trace_start);
    trace_start[2] += 1;

    // the end of the trace starts down by half of STEPSIZE
    vec3_t trace_end;
    VectorCopy(trace_start, trace_end);
    trace_end[2] -= STEPSIZE / 2;
    if(cent->current.solid && cent->current.solid != PACKED_BSP) {
        // if the entity is a bbox'd entity, the mins.z is added to the end point as well
        trace_end[2] += cent->mins[2];
    } else {
        // otherwise use a value that should cover every monster in the game
        trace_end[2] -= 66; // should you wonder: monster_guardian is the biggest boi
    }

    // first, a trace done solely against MASK_SOLID
    trace_t tr;
    CL_Trace(&tr, trace_start, trace_end, trace_mins, trace_maxs, NULL, MASK_SOLID);

    if(tr.fraction == 1.0f) {
        // if we didn't hit anything, use default step ID
        return footstep_id;
    }

    if (tr.surface != &(nulltexinfo.c)) {
        // copy over the surfaces' step ID
        footstep_id = cl.bsp->texinfo[tr.surface->id - 1].step_id;

        // do another trace that ends instead at endpos + { 0 0 1 }, and is against MASK_SOLID | MASK_WATER
        vec3_t new_end;
        VectorCopy(tr.endpos, new_end);
        new_end[2] += 1;

        CL_Trace(&tr, trace_start, new_end, trace_mins, trace_maxs, NULL, MASK_SOLID | MASK_WATER);
        // if we hit something else, use that new footstep id instead of the first traces' value
        if (tr.surface != &(nulltexinfo.c))
            footstep_id = cl.bsp->texinfo[tr.surface->id - 1].step_id;
    }

    return footstep_id;
}

/*
=================
CL_PlayFootstepSfx
=================
*/
void CL_PlayFootstepSfx(int step_id, int entnum, float volume, float attenuation)
{
    const cl_footstep_sfx_t *sfx;
    qhandle_t footstep_sfx;
    int sfx_num;

    if (!cl_num_footsteps)
        return; // should not really happen

    if (step_id == -1)
        step_id = CL_FindFootstepSurface(entnum);

    Q_assert((unsigned)step_id < cl_num_footsteps);

    sfx = &cl_footstep_sfx[step_id];
    if (!sfx->num_sfx)
        sfx = &cl_footstep_sfx[0];
    if (!sfx->num_sfx)
        return; // no footsteps, not even fallbacks

    // pick a random footstep sound, but avoid playing the same one twice in a row
    sfx_num = Q_rand_uniform(sfx->num_sfx);
    footstep_sfx = sfx->sfx[sfx_num];
    if (footstep_sfx == cl_last_footstep)
        footstep_sfx = sfx->sfx[(sfx_num + 1) % sfx->num_sfx];

    S_StartSound(NULL, entnum, CHAN_FOOTSTEP, footstep_sfx, volume, attenuation, 0);
    cl_last_footstep = footstep_sfx;
}

/*
=================
CL_RegisterFootstep
=================
*/
static void CL_RegisterFootstep(cl_footstep_sfx_t *sfx, const char *material)
{
    char name[MAX_QPATH];
    size_t len;
    int i;

    Q_assert(!material || *material);

    for (i = 0; i < MAX_FOOTSTEP_SFX; i++) {
        if (material)
            len = Q_snprintf(name, sizeof(name), "#sound/player/steps/%s%i.wav", material, i + 1);
        else
            len = Q_snprintf(name, sizeof(name), "#sound/player/step%i.wav", i + 1);
        Q_assert(len < sizeof(name));
        if (FS_LoadFile(name + 1, NULL) < 0)
            break;
        sfx->sfx[i] = S_RegisterSound(name);
    }

    sfx->num_sfx = i;
}

/*
=================
CL_RegisterFootsteps
=================
*/
static void CL_RegisterFootsteps(void)
{
    mtexinfo_t *tex;
    int i;

    cl_last_footstep = 0;

    Z_Freep(&cl_footstep_sfx);
    if (!cl.bsp) {
        cl_num_footsteps = 0;
        return;
    }

    cl_num_footsteps = BSP_LoadMaterials(cl.bsp);
    Q_assert(cl_num_footsteps >= FOOTSTEP_RESERVED_COUNT);
    cl_footstep_sfx = Z_Malloc(sizeof(cl_footstep_sfx[0]) * cl_num_footsteps);

    for (i = 0; i < cl_num_footsteps; i++)
        cl_footstep_sfx[i].num_sfx = -1;

    // load reserved footsteps
    CL_RegisterFootstep(&cl_footstep_sfx[FOOTSTEP_ID_DEFAULT], NULL);
    CL_RegisterFootstep(&cl_footstep_sfx[FOOTSTEP_ID_LADDER], "ladder");

    // load the rest
    for (i = 0, tex = cl.bsp->texinfo; i < cl.bsp->numtexinfo; i++, tex++) {
        cl_footstep_sfx_t *sfx = &cl_footstep_sfx[tex->step_id];
        if (sfx->num_sfx == -1)
            CL_RegisterFootstep(sfx, tex->c.material);
    }
}

/*
=================
CL_RegisterTEntSounds
=================
*/
void CL_RegisterTEntSounds(void)
{
    if (Com_GameIsHeretic2() || Com_GameIsSoF() || Com_GameIsAnachronox()) {
        CL_RegisterFootsteps();
        return;
    }

    if (Com_GameIsDaikatana()) {
        cl_sfx_ric1 = S_RegisterSound("global/we_swordwclanka.wav");
        cl_sfx_ric2 = S_RegisterSound("global/we_swordwclankb.wav");
        cl_sfx_ric3 = S_RegisterSound("global/we_swordwclankc.wav");
        cl_sfx_lashit = S_RegisterSound("global/we_zapa.wav");
        cl_sfx_spark5 = S_RegisterSound("global/we_zapa.wav");
        cl_sfx_spark6 = S_RegisterSound("global/we_zapb.wav");
        cl_sfx_spark7 = S_RegisterSound("global/we_zapa.wav");
        cl_sfx_rockexp = S_RegisterSound("global/m_gibexpa.wav");
        cl_sfx_grenexp = S_RegisterSound("global/m_gibexpb.wav");
        cl_sfx_watrexp = S_RegisterSound("global/m_gibexpc.wav");
        cl_sfx_lightning = S_RegisterSound("global/we_zapb.wav");
        cl_sfx_disrexp = S_RegisterSound("global/m_gibexpa.wav");

        CL_RegisterFootsteps();
        if (cl_footstep_sfx && cl_num_footsteps > FOOTSTEP_ID_DEFAULT &&
            cl_footstep_sfx[FOOTSTEP_ID_DEFAULT].num_sfx == 0) {
            int count = 0;
            for (int i = 0; i < 4; i++) {
                char fn[MAX_QPATH];
                Q_snprintf(fn, sizeof(fn), "sounds/global/p_stp%d.wav", i + 1);
                if (FS_FileExists(fn)) {
                    cl_footstep_sfx[FOOTSTEP_ID_DEFAULT].sfx[count++] =
                        S_RegisterSound(va("global/p_stp%d.wav", i + 1));
                }
            }
            cl_footstep_sfx[FOOTSTEP_ID_DEFAULT].num_sfx = count;
        }
        return;
    }
    if (Com_GameIsPaintball2()) {
        cl_sfx_pb2_splat[0] = S_RegisterSound("splat/splat1.wav");
        cl_sfx_pb2_splat[1] = S_RegisterSound("splat/splat2.wav");
        cl_sfx_pb2_grensplat[0] = S_RegisterSound("splat/grensplat1.wav");
        cl_sfx_pb2_grensplat[1] = S_RegisterSound("splat/grensplat2.wav");
        cl_sfx_pb2_grensplat[2] = S_RegisterSound("splat/grensplat3.wav");
        S_RegisterSound("player/land1.wav");
        CL_RegisterFootsteps();
        return;
    }

    cl_sfx_ric1 = S_RegisterSound("world/ric1.wav");
    cl_sfx_ric2 = S_RegisterSound("world/ric2.wav");
    cl_sfx_ric3 = S_RegisterSound("world/ric3.wav");
    cl_sfx_lashit = S_RegisterSound("weapons/lashit.wav");
    cl_sfx_spark5 = S_RegisterSound("world/spark5.wav");
    cl_sfx_spark6 = S_RegisterSound("world/spark6.wav");
    cl_sfx_spark7 = S_RegisterSound("world/spark7.wav");
    cl_sfx_railg = S_RegisterSound("weapons/railgf1a.wav");
    cl_sfx_rockexp = S_RegisterSound("weapons/rocklx1a.wav");
    cl_sfx_grenexp = S_RegisterSound("weapons/grenlx1a.wav");
    cl_sfx_watrexp = S_RegisterSound("weapons/xpld_wat.wav");

    S_RegisterSound("player/land1.wav");
    S_RegisterSound("player/fall2.wav");
    S_RegisterSound("player/fall1.wav");

    CL_RegisterFootsteps();

    if (Com_GameIsKMQ2())
        CL_BlendoRegisterSounds();

    cl_sfx_lightning = S_RegisterSound("weapons/tesla.wav");
    cl_sfx_disrexp = S_RegisterSound("weapons/disrupthit.wav");
}

static const char *const muzzlenames[MFLASH_TOTAL] = {
    [MFLASH_MACHN]     = "v_machn",
    [MFLASH_SHOTG2]    = "v_shotg2",
    [MFLASH_SHOTG]     = "v_shotg",
    [MFLASH_ROCKET]    = "v_rocket",
    [MFLASH_RAIL]      = "v_rail",
    [MFLASH_LAUNCH]    = "v_launch",
    [MFLASH_ETF_RIFLE] = "v_etf_rifle",
    [MFLASH_DIST]      = "v_dist",
    [MFLASH_BOOMER]    = "v_boomer",
    [MFLASH_BLAST]     = "v_blast",
    [MFLASH_BFG]       = "v_bfg",
    [MFLASH_BEAMER]    = "v_beamer",
};

/*
=================
CL_RegisterTEntModels
=================
*/
void CL_RegisterTEntModels(void)
{
    void *data;
    int len;

    if (Com_GameIsHeretic2()) {
        H2_CL_RegisterMedia();
        cl.need_powerscreen_scale = false;
        return;
    }

    if (Com_GameIsDaikatana()) {
        cl_mod_explode = FS_FileExists("models/global/we_expball.dkm")
            ? R_RegisterModel("models/global/we_expball.dkm") : 0;
        cl_mod_explo4 = cl_mod_explode;
        cl_mod_flash = FS_FileExists("models/global/we_mflash.dkm")
            ? R_RegisterModel("models/global/we_mflash.dkm") : 0;
        cl_mod_smoke = FS_FileExists("models/global/we_ioexp.dkm")
            ? R_RegisterModel("models/global/we_ioexp.dkm") : 0;
        cl_img_flare = 0;
        cl.need_powerscreen_scale = false;
        return;
    }

    if (Com_GameIsSoF() || Com_GameIsAnachronox()) {
        cl.need_powerscreen_scale = false;
        return;
    }

    if (Com_GameIsPaintball2()) {
        cl_mod_smoke = R_RegisterModel("sprites/smoke.sp2");
        cl_mod_pb2_splat = R_RegisterModel("models/paint/splat2.md2");
        R_RegisterModel("models/paint/ball.md2");
        cl_img_flare = R_RegisterImage("misc/flare.tga", IT_SPRITE, IF_DEFAULT_FLARE);
        cl.need_powerscreen_scale = false;
        return;
    }

    {
        char muzzle_paths[MFLASH_TOTAL][MAX_QPATH];
        const char *tent_prefetch[16 + MFLASH_TOTAL];
        int np = 0;
        const bool is_tfol_fan = Com_ActiveGameProfile() &&
            !Q_stricmp(Com_ActiveGameProfile()->key, "tfol") &&
            FS_FileExists("models/objects/fan/tris.md2");
        const bool is_blendo_chain = Com_GameIsBlendo() &&
            FS_FileExists("models/objects/chain/tris.md2");
        tent_prefetch[np++] = is_tfol_fan ? "models/objects/fan/tris.md2" : "models/objects/explode/tris.md2";
        tent_prefetch[np++] = "models/objects/smoke/tris.md2";
        tent_prefetch[np++] = "models/objects/flash/tris.md2";
        tent_prefetch[np++] = is_blendo_chain ? "models/objects/chain/tris.md2" : "models/monsters/parasite/segment/tris.md2";
        tent_prefetch[np++] = "models/ctf/segment/tris.md2";
        tent_prefetch[np++] = "models/objects/r_explode/tris.md2";
        tent_prefetch[np++] = "models/items/armor/effect/tris.md2";
        tent_prefetch[np++] = "models/objects/laser/tris.md2";
        tent_prefetch[np++] = "models/objects/dmspot/tris.md2";
        tent_prefetch[np++] = "models/proj/lightning/tris.md2";
        tent_prefetch[np++] = "models/proj/beam/tris.md2";
        for (int i = 0; i < MFLASH_TOTAL; i++) {
            Q_snprintf(muzzle_paths[i], sizeof(muzzle_paths[i]),
                       "models/weapons/%s/flash/tris.md2", muzzlenames[i]);
            tent_prefetch[np++] = muzzle_paths[i];
        }
        tent_prefetch[np++] = "models/objects/pointer/tris.md2";
        R_PrefetchModels(tent_prefetch, np);
    }

    cl_mod_explode = R_RegisterModel("models/objects/explode/tris.md2");
    if (Com_ActiveGameProfile() && !Q_stricmp(Com_ActiveGameProfile()->key, "tfol") &&
        FS_FileExists("models/objects/fan/tris.md2"))
        cl_mod_explode = R_RegisterModel("models/objects/fan/tris.md2");
    cl_mod_smoke = R_RegisterModel("models/objects/smoke/tris.md2");
    cl_mod_flash = R_RegisterModel("models/objects/flash/tris.md2");
    if (Com_GameIsBlendo() && FS_FileExists("models/objects/chain/tris.md2"))
        cl_mod_parasite_segment = R_RegisterModel("models/objects/chain/tris.md2");
    else
        cl_mod_parasite_segment = R_RegisterModel("models/monsters/parasite/segment/tris.md2");
    cl_mod_grapple_cable = R_RegisterModel("models/ctf/segment/tris.md2");
    cl_mod_explo4 = R_RegisterModel("models/objects/r_explode/tris.md2");
    cl_mod_bfg_explo = R_RegisterModel("sprites/s_bfg2.sp2");
    cl_mod_powerscreen = R_RegisterModel("models/items/armor/effect/tris.md2");
    cl_mod_laser = R_RegisterModel("models/objects/laser/tris.md2");
    cl_mod_dmspot = R_RegisterModel("models/objects/dmspot/tris.md2");

    cl_mod_lightning = R_RegisterModel("models/proj/lightning/tris.md2");
    cl_mod_heatbeam = R_RegisterModel("models/proj/beam/tris.md2");

    for (int i = 0; i < MFLASH_TOTAL; i++)
        cl_mod_muzzles[i] = R_RegisterModel(va("models/weapons/%s/flash/tris.md2", muzzlenames[i]));

    cl_mod_marker = R_RegisterModel("models/objects/pointer/tris.md2");

    cl_img_flare = R_RegisterImage("misc/flare.tga", IT_SPRITE, IF_DEFAULT_FLARE);

    if (Com_GameIsBlendo())
        CL_RegisterBlendoMedia();

    // check for remaster powerscreen model (ugly!)
    len = FS_LoadFile("models/items/armor/effect/tris.md2", &data);
    cl.need_powerscreen_scale = len == 2300 && Com_BlockChecksum(data, len) == 0x19fca65b;
    FS_FreeFile(data);
}

/*
==============================================================

EXPLOSION MANAGEMENT

==============================================================
*/

#define MAX_EXPLOSIONS  256

typedef struct {
    enum {
        ex_free,
        ex_misc,
        ex_flash,
        ex_mflash,
        ex_poly,
        ex_light,
        ex_marker
    } type;

    entity_t    ent;
    int         frames;
    float       light;
    vec3_t      lightcolor;
    uint32_t    light_key;
    float       start;
    int         baseframe;
} explosion_t;

static explosion_t  cl_explosions[MAX_EXPLOSIONS];
static uint32_t     cl_explosion_light_key = 1;

static void CL_ResetExplosion(explosion_t *ex)
{
    memset(ex, 0, sizeof(*ex));
    ex->light_key = cl_explosion_light_key++;
    if (!cl_explosion_light_key)
        cl_explosion_light_key = 1;
}

static void CL_ClearExplosions(void)
{
    memset(cl_explosions, 0, sizeof(cl_explosions));
}

static explosion_t *CL_AllocExplosion(void)
{
    explosion_t *e, *oldest;
    int     i;
    int     time;

    for (i = 0, e = cl_explosions; i < MAX_EXPLOSIONS; i++, e++) {
        if (e->type == ex_free) {
            CL_ResetExplosion(e);
            return e;
        }
    }
// find the oldest explosion
    time = cl.time;
    oldest = cl_explosions;

    for (i = 0, e = cl_explosions; i < MAX_EXPLOSIONS; i++, e++) {
        if (e->start < time) {
            time = e->start;
            oldest = e;
        }
    }
    CL_ResetExplosion(oldest);
    return oldest;
}

static explosion_t *CL_PlainExplosion(void)
{
    explosion_t *ex;

    ex = CL_AllocExplosion();
    VectorCopy(te.pos1, ex->ent.origin);
    ex->type = ex_poly;
    ex->ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
    ex->start = cl.servertime - CL_FRAMETIME;
    ex->light = 350;
    VectorSet(ex->lightcolor, 1.0f, 0.5f, 0.5f);
    ex->ent.angles[1] = Q_rand() % 360;
    ex->ent.model = cl_mod_explo4;
    ex->baseframe = 15 * (Q_rand() & 1);
    ex->frames = 15;

    return ex;
}

static void CL_BFGExplosion(const vec3_t pos)
{
    explosion_t *ex;

    ex = CL_AllocExplosion();
    VectorCopy(pos, ex->ent.origin);
    ex->type = ex_poly;
    ex->ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
    ex->start = cl.servertime - CL_FRAMETIME;
    ex->light = 350;
    VectorSet(ex->lightcolor, 0.0f, 1.0f, 0.0f);
    ex->ent.model = cl_mod_bfg_explo;
    ex->ent.flags |= RF_TRANSLUCENT;
    ex->ent.alpha = 0.30f;
    ex->frames = 4;
}

void CL_AddWeaponMuzzleFX(cl_muzzlefx_t fx, const vec3_t offset, float scale)
{
    if (!cl_muzzleflashes || !cl_muzzleflashes->integer)
        return;
    if (mz.entity != cl.frame.clientNum + 1)
        return;

    Q_assert(fx < q_countof(cl_mod_muzzles));

    /* Always record per-weapon barrel offset & timestamp (even on classic retail Q2 where
     * Q2RE 2D muzzle sprite models are absent) so 3D Enhanced FX track the exact muzzle tip. */
    VectorCopy(offset, cl.weapon.muzzle.offset);
    cl.weapon.muzzle.time = cl.servertime - CL_FRAMETIME;
    cl.weapon.muzzle.scale = scale;

    if (!cl_mod_muzzles[fx])
        return;

    cl.weapon.muzzle.model = cl_mod_muzzles[fx];
    if (fx == MFLASH_MACHN || fx == MFLASH_BEAMER)
        cl.weapon.muzzle.roll = Q_rand() % 360;
    else
        cl.weapon.muzzle.roll = 0;
}

void CL_AddMuzzleFX(const vec3_t origin, const vec3_t angles, cl_muzzlefx_t fx, int skin, float scale)
{
    explosion_t *ex;

    if (!cl_muzzleflashes->integer)
        return;

    if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo()) {
        cl_fx_muzzle_style_t style = CL_FX_MUZZLE_BULLET;
        vec3_t tint = { 1.0f, 0.85f, 0.35f };
        switch (fx) {
        case MFLASH_BLAST:    style = CL_FX_MUZZLE_BLASTER; VectorSet(tint, 1.0f, 0.90f, 0.25f); break;
        case MFLASH_MACHN:    style = CL_FX_MUZZLE_BULLET; break;
        case MFLASH_SHOTG:    style = CL_FX_MUZZLE_SHOTGUN; break;
        case MFLASH_SHOTG2:   style = CL_FX_MUZZLE_SUPER_SHOTGUN; break;
        case MFLASH_RAIL:     style = CL_FX_MUZZLE_RAIL; VectorSet(tint, 0.35f, 0.72f, 1.0f); break;
        case MFLASH_ROCKET:   style = CL_FX_MUZZLE_ROCKET; VectorSet(tint, 1.0f, 0.55f, 0.20f); break;
        case MFLASH_LAUNCH:   style = CL_FX_MUZZLE_GRENADE; VectorSet(tint, 1.0f, 0.62f, 0.22f); break;
        case MFLASH_BFG:      style = CL_FX_MUZZLE_BFG; VectorSet(tint, 0.25f, 1.0f, 0.30f); break;
        case MFLASH_BOOMER:   style = CL_FX_MUZZLE_RIPPER; VectorSet(tint, 1.0f, 0.50f, 0.42f); break;
        case MFLASH_ETF_RIFLE:style = CL_FX_MUZZLE_FLECHETTE; VectorSet(tint, 0.95f, 0.75f, 0.20f); break;
        case MFLASH_BEAMER:   style = CL_FX_MUZZLE_HEATBEAM; VectorSet(tint, 1.0f, 0.92f, 0.40f); break;
        case MFLASH_DIST:     style = CL_FX_MUZZLE_DISRUPTOR; VectorSet(tint, 0.55f, 0.20f, 0.90f); break;
        default: break;
        }
        if (fx == MFLASH_BLAST) {
            /* MFLASH_BLAST skins: 0 = orange/yellow, 1 = blue, 2 = green */
            if (skin == 1) VectorSet(tint, 0.25f, 0.55f, 1.0f);
            else if (skin == 2) VectorSet(tint, 0.20f, 1.0f, 0.25f);
        }
        vec3_t fwd;
        AngleVectors(angles, fwd, NULL, NULL);
        vec3_t local_ofs;
        const float *ofs_ptr = NULL;
        if ((unsigned)mz.weapon < MZ2_LAST) {
            VectorCopy(monster_flash_offset[mz.weapon], local_ofs);
            local_ofs[0] += 4.0f;
            ofs_ptr = local_ofs;
        }
        CL_EnhancedFX_SpawnEntityMuzzleFlash(mz.entity, origin, fwd, ofs_ptr, style, tint,
                                             Q_clipf(scale * 0.085f, 0.65f, 2.5f));
        return;
    }

    Q_assert(fx < q_countof(cl_mod_muzzles));

    if (!cl_mod_muzzles[fx])
        return;

    ex = CL_AllocExplosion();
    VectorCopy(origin, ex->ent.origin);
    VectorCopy(angles, ex->ent.angles);
    ex->type = ex_mflash;
    ex->ent.flags = RF_TRANSLUCENT | RF_NOSHADOW | RF_FULLBRIGHT;
    ex->ent.alpha = 1.0f;
    ex->start = cl.servertime - CL_FRAMETIME;
    ex->ent.model = cl_mod_muzzles[fx];
    ex->ent.skinnum = skin;
    VectorSet(ex->ent.scale, scale, scale, scale);
    if (fx != MFLASH_BOOMER)
        ex->ent.angles[2] = Q_rand() % 360;
}

// help stuff
void CL_AddHelpPath(const vec3_t origin, const vec3_t dir, bool first)
{
    if (first) {
        int i;
        explosion_t *ex;
        
        for (i = 0, ex = cl_explosions; i < MAX_EXPLOSIONS; i++, ex++) {
            if (ex->type == ex_marker) {
                ex->type = ex_free;
                continue;
            }
        }
    }

    explosion_t *ex = CL_AllocExplosion();
    VectorCopy(origin, ex->ent.origin);
    ex->ent.origin[2] += 16.0f;
    ex->lightcolor[0] = ex->ent.origin[2];
    vectoangles2(dir, ex->ent.angles);
    ex->type = ex_marker;
    ex->ent.flags = RF_NOSHADOW | RF_MINLIGHT | RF_TRANSLUCENT;
    ex->ent.alpha = 1.0f;
    ex->start = cl.servertime - CL_FRAMETIME;
    ex->ent.model = cl_mod_marker;
    VectorSet(ex->ent.scale, 2.5f, 2.5f, 2.5f);
}

/*
=================
CL_SmokeAndFlash
=================
*/
void CL_SmokeAndFlash(const vec3_t origin)
{
    explosion_t *ex;

    ex = CL_AllocExplosion();
    VectorCopy(origin, ex->ent.origin);
    ex->type = ex_misc;
    ex->frames = 4;
    ex->ent.flags = RF_TRANSLUCENT | RF_NOSHADOW;
    ex->start = cl.servertime - CL_FRAMETIME;
    ex->ent.model = cl_mod_smoke;

    ex = CL_AllocExplosion();
    VectorCopy(origin, ex->ent.origin);
    ex->type = ex_flash;
    ex->ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
    ex->frames = 2;
    ex->start = cl.servertime - CL_FRAMETIME;
    ex->ent.model = cl_mod_flash;
}

static void CL_AddExplosions(void)
{
    entity_t    *ent;
    int         i;
    explosion_t *ex;
    float       frac;
    int         f;

    for (i = 0, ex = cl_explosions; i < MAX_EXPLOSIONS; i++, ex++) {
        if (ex->type == ex_free)
            continue;

        if (ex->type == ex_mflash) {
            if (cl.time - ex->start > 50)
                ex->type = ex_free;
            else
                V_AddEntity(&ex->ent);
            continue;
        }

        frac = (cl.time - ex->start) * BASE_1_FRAMETIME;
        f = floorf(frac);

        ent = &ex->ent;

        switch (ex->type) {
        case ex_misc:
        case ex_light:
            if (f >= ex->frames - 1) {
                ex->type = ex_free;
                break;
            }
            ent->alpha = 1.0f - frac / (ex->frames - 1);
            break;
        case ex_flash:
            if (f >= 1) {
                ex->type = ex_free;
                break;
            }
            ent->alpha = 1.0f;
            break;
        case ex_poly:
            if (f >= ex->frames - 1) {
                ex->type = ex_free;
                break;
            }

            if (cl.csr.extended || cl_smooth_explosions->integer) {
                ent->alpha = ((ex->frames - 1) - frac) / (ex->frames - 1);
                ent->alpha = 1.0f - ent->alpha;
                ent->alpha *= ent->alpha * ent->alpha;
                ent->alpha = 1.0f - ent->alpha;
                ent->flags |= RF_TRANSLUCENT;
            } else {
                ent->alpha = (16.0f - (float)f) / 16.0f;
                ent->alpha = max(ent->alpha, 0.0f);
            }

            if (f < 10) {
                ent->skinnum = (f >> 1);
                if (ent->skinnum < 0)
                    ent->skinnum = 0;
            } else {
                if (f < 13)
                    ent->skinnum = 5;
                else
                    ent->skinnum = 6;
            }
            break;
        case ex_marker: {
            frac = (cl.time - ex->start) / (cl_compass_time->value * 1000);

            if (frac > 1.0f) {
                ex->type = ex_free;
                break;
            }

            float z_frac = (cl.time - ex->start) / 1000.f;
            
            if (z_frac < 1) {
                z_frac = 1.0f - z_frac;
                z_frac = z_frac * z_frac * z_frac * z_frac;
                z_frac *= z_frac;
                z_frac = 1.0f - z_frac;
                ex->ent.origin[2] = FASTLERP(ex->lightcolor[0] + 512.f, ex->lightcolor[0], z_frac);
            } else {
                ex->ent.origin[2] = ex->lightcolor[0];
            }

            ent->alpha = (1.0f - frac) * 0.5f;
            f = 0.0f;
            break;
        }
        default:
            Q_assert(!"bad type");
        }

        if (ex->type == ex_free)
            continue;

        if (ex->light)
            V_AddLightWithKey(ent->origin, ex->light * ent->alpha,
                              ex->lightcolor[0], ex->lightcolor[1],
                              ex->lightcolor[2], ex->light_key);

        if (ex->type != ex_light) {
            VectorCopy(ent->origin, ent->oldorigin);

            if (f < 0)
                f = 0;
            ent->frame = ex->baseframe + f + 1;
            ent->oldframe = ex->baseframe + f;
            ent->backlerp = 1.0f - (frac - f);

            V_AddEntity(ent);
        }
    }
}

/*
==============================================================

LASER MANAGEMENT

==============================================================
*/

#define MAX_LASERS  256

typedef struct {
    vec3_t      start;
    vec3_t      end;
    int         color;
    color_t     rgba;
    int         width;
    int         lifetime, starttime;
} laser_t;

static laser_t  cl_lasers[MAX_LASERS];

static void CL_ClearLasers(void)
{
    memset(cl_lasers, 0, sizeof(cl_lasers));
}

static laser_t *CL_AllocLaser(void)
{
    laser_t *l;
    int i;

    for (i = 0, l = cl_lasers; i < MAX_LASERS; i++, l++) {
        if (cl.time - l->starttime >= l->lifetime) {
            memset(l, 0, sizeof(*l));
            l->starttime = cl.time;
            return l;
        }
    }

    return NULL;
}

static void CL_AddLasers(void)
{
    laser_t     *l;
    entity_t    ent;
    int         i;
    int         time;

    memset(&ent, 0, sizeof(ent));

    for (i = 0, l = cl_lasers; i < MAX_LASERS; i++, l++) {
        time = l->lifetime - (cl.time - l->starttime);
        if (time <= 0) {
            continue;
        }

        if (l->color == -1) {
            ent.rgba = l->rgba;
            ent.alpha = (float)time / (float)l->lifetime;
        } else {
            ent.alpha = 0.30f;
        }

        ent.skinnum = l->color;
        ent.flags = RF_TRANSLUCENT | RF_BEAM | RF_NOSHADOW;
        VectorCopy(l->start, ent.origin);
        VectorCopy(l->end, ent.oldorigin);
        ent.frame = l->width;

        V_AddEntity(&ent);
    }
}

static void CL_ParseLaser(unsigned colors)
{
    laser_t *l;

    l = CL_AllocLaser();
    if (!l)
        return;

    VectorCopy(te.pos1, l->start);
    VectorCopy(te.pos2, l->end);
    l->lifetime = 100;
    l->color = (colors >> ((Q_rand() % 4) * 8)) & 0xff;
    l->width = 4;
}

/*
==============================================================

BEAM MANAGEMENT

==============================================================
*/

#define MAX_BEAMS   128

typedef struct {
    int         entity;
    int         dest_entity;
    qhandle_t   model;
    int         endtime;
    vec3_t      offset;
    vec3_t      start, end;
    int         soundtime;
    float       model_len; // for custom beams
} beam_t;

static beam_t   cl_beams[MAX_BEAMS];
static beam_t   cl_playerbeams[MAX_BEAMS];

static void CL_ClearBeams(void)
{
    memset(cl_beams, 0, sizeof(cl_beams));
    memset(cl_playerbeams, 0, sizeof(cl_playerbeams));
}

static void CL_ParseBeam(qhandle_t model)
{
    beam_t  *b;
    int     i;

// override any beam with the same source AND destination entities
    for (i = 0, b = cl_beams; i < MAX_BEAMS; i++, b++)
        if (b->entity == te.entity1 && b->dest_entity == te.entity2)
            goto override;

// find a free beam
    for (i = 0, b = cl_beams; i < MAX_BEAMS; i++, b++) {
        if (!b->model || b->endtime < cl.time) {
override:
            b->entity = te.entity1;
            b->dest_entity = te.entity2;
            b->model = model;
            b->endtime = cl.time + 200;
            VectorCopy(te.pos1, b->start);
            VectorCopy(te.pos2, b->end);
            VectorCopy(te.offset, b->offset);

            if (model == cl_mod_lightning && b->soundtime < cl.time) {
                S_StartSound(NULL, te.entity1, CHAN_WEAPON, cl_sfx_lightning, 1, ATTN_NORM, 0);
                b->soundtime = cl.time + 500;
            }

            b->model_len = 0;

            return;
        }
    }
}

static void CL_ParsePlayerBeam(qhandle_t model)
{
    beam_t  *b;
    int     i;

// override any beam with the same entity
    for (i = 0, b = cl_playerbeams; i < MAX_BEAMS; i++, b++)
        if (b->entity == te.entity1)
            goto override;

// find a free beam
    for (i = 0, b = cl_playerbeams; i < MAX_BEAMS; i++, b++) {
        if (!b->model || b->endtime < cl.time) {
override:
            b->entity = te.entity1;
            b->model = model;
            b->endtime = cl.time + 100;     // PMM - this needs to be 100 to prevent multiple heatbeams
            VectorCopy(te.pos1, b->start);
            VectorCopy(te.pos2, b->end);
            VectorCopy(te.offset, b->offset);
            b->model_len = 0;
            return;
        }
    }
}

void CL_DrawBeam(const vec3_t start, const vec3_t end, float model_length, qhandle_t model)
{
    vec3_t      dist, angles;
    entity_t    ent;
    float       d;

    // calculate pitch and yaw
    VectorSubtract(end, start, dist);
    vectoangles2(dist, angles);

    // add new entities for the beams
    d = VectorNormalize(dist);
    if (!model_length) {
        // old, hardcoded lengths
        if (model == cl_mod_lightning)
            model_length = 35.0;
        else
            model_length = 30.0;
    }

    memset(&ent, 0, sizeof(ent));
    ent.model = model;

    if (model == cl_mod_lightning) {
        ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
        ent.angles[0] = -angles[0];
        ent.angles[1] = angles[1] + 180.0f;
    } else {
        ent.flags = RF_NOSHADOW;
        ent.angles[0] = angles[0];
        ent.angles[1] = angles[1];
    }

    // Advance beam frames smoothly at 10 Hz (renderer wraps by model->numframes);
    // EF_ANIM_ALLFAST is an entity-state flag, not an RF_* renderer flag.
    ent.frame = cl.time / 100;

    VectorCopy(start, ent.origin);
    while (d > 0.0f) {
        if (Com_GameIsBlendo() && model != cl_mod_lightning)
            ent.angles[2] = 24.0f * sinf(anglemod((float)cl.time * 0.0015f));
        else
            ent.angles[2] = Com_SlowRand() % 360;

        VectorSet(ent.scale, 1.f, 1.f, 1.f);

        bool stretch = d < model_length;
        float stretch_len = min(d, model_length);

        if (stretch)
            VectorSet(ent.scale, d / model_length, 1.f, 1.f);

        if (model != cl_mod_lightning)
            VectorMA(ent.origin, 0.5f * stretch_len, dist, ent.origin);

        V_AddEntity(&ent);

        float s = ((model != cl_mod_lightning) ? 0.5f : 1.0f) * model_length;

        VectorMA(ent.origin, s, dist, ent.origin);
        d -= model_length;
    }
}

/*
=================
CL_AddBeams
=================
*/
static void CL_AddBeams(void)
{
    int         i;
    beam_t      *b;
    vec3_t      org;

    static int  next_beam_spark_time[MAX_BEAMS];
    const bool  efx_on = R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo();

// update beams
    for (i = 0, b = cl_beams; i < MAX_BEAMS; i++, b++) {
        if (!b->model || b->endtime < cl.time)
            continue;

        // if coming from the player, update the start position
        if (b->entity == cl.frame.clientNum + 1)
            VectorAdd(cl.playerEntityOrigin, b->offset, org);
        else
            VectorAdd(b->start, b->offset, org);

        if (efx_on && b->model == cl_mod_lightning) {
            CL_EnhancedFX_UpdateLightningBeam(i + 1, org, b->end);
            if (cl.time >= next_beam_spark_time[i] || cl.time + 500 < next_beam_spark_time[i]) {
                next_beam_spark_time[i] = cl.time + 65;
                vec3_t bdir;
                VectorSubtract(org, b->end, bdir);
                VectorNormalize(bdir);
                CL_EnhancedFX_SpawnImpact(b->end, bdir, CL_FX_IMPACT_SPARKS, 0x74, 4, 2);
            }
            continue;
        }
        CL_DrawBeam(org, b->end, b->model_len, b->model);
    }
}

/*
=================
CL_AddPlayerBeams

Draw player locked beams.
=================
*/
static void CL_AddPlayerBeams(void)
{
    int         i, j, steps;
    beam_t      *b;
    vec3_t      dist, org;
    float       x, y, z, d;
    entity_t    ent;
    vec3_t      angles;
    float       len;
    int         framenum;
    float       model_length;
    float       hand_multiplier;
    player_state_t  *ps, *ops;

    if (cl_gun->integer == 3)
        hand_multiplier = -1;
    else if (cl_gun->integer == 2)
        hand_multiplier = 1;
    else if (info_hand->integer == 2)
        hand_multiplier = 0;
    else if (info_hand->integer == 1)
        hand_multiplier = -1;
    else
        hand_multiplier = 1;

    static int      next_plasma_time[MAX_BEAMS];
    const bool      efx_on = R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo();

// update beams
    for (i = 0, b = cl_playerbeams; i < MAX_BEAMS; i++, b++) {
        if (!b->model || b->endtime < cl.time)
            continue;

        // if coming from the player, update the start position
        if (b->entity == cl.frame.clientNum + 1) {
            // set up gun position
            ps = CL_KEYPS;
            ops = CL_OLDKEYPS;

            if (info_bobskip && info_bobskip->integer) {
                VectorCopy(cl.refdef.vieworg, b->start);
            } else {
                for (j = 0; j < 3; j++)
                    b->start[j] = cl.refdef.vieworg[j] + ops->gunoffset[j] +
                        CL_KEYLERPFRAC * (ps->gunoffset[j] - ops->gunoffset[j]);
            }

            x = b->offset[0];
            y = b->offset[1];
            z = b->offset[2];

            // adjust offset for gun fov
            if (cl_gunfov->value > 0) {
                float gun_base = Cvar_ClampValue(cl_gunfov, 30, 160);
                float world_fov_x, world_fov_y;
                float gun_fov_x, gun_fov_y;
                float vw = scr.vrect.width > 0 ? (float)scr.vrect.width : ASPECT_REF_WIDTH;
                float vh = scr.vrect.height > 0 ? (float)scr.vrect.height : ASPECT_REF_HEIGHT;

                Aspect_CalcViewportFov(cl.fov_x, vw, vh, cl_adjustfov->integer, &world_fov_x, &world_fov_y);
                Aspect_CalcViewportFov(gun_base, vw, vh, cl_adjustfov->integer, &gun_fov_x, &gun_fov_y);

                x *= tanf(world_fov_x * (M_PIf / 360)) / tanf(gun_fov_x * (M_PIf / 360));
                z *= tanf(world_fov_y * (M_PIf / 360)) / tanf(gun_fov_y * (M_PIf / 360));
            }

            VectorMA(b->start, hand_multiplier * x, cl.v_right, org);
            VectorMA(org, y, cl.v_forward, org);
            VectorMA(org, z, cl.v_up, org);
            if (hand_multiplier == 0)
                VectorMA(org, -1, cl.v_up, org);

            // calculate pitch and yaw
            VectorSubtract(b->end, org, dist);

            if (b->model != cl_mod_grapple_cable) {
                d = VectorLength(dist);
                VectorScale(cl.v_forward, d, dist);
            }

            // FIXME: use cl.refdef.viewangles?
            vectoangles2(dist, angles);

            // if it's the heatbeam, draw the particle effect
            if (b->model == cl_mod_heatbeam && !sv_paused->integer) {
                if (efx_on) {
                    static const float heat_rgb[3] = { 1.0f, 0.88f, 0.35f };
                    vec3_t bend;
                    VectorAdd(org, dist, bend);
                    CL_EnhancedFX_UpdateEnergyBeam(b->entity + 1024, org, bend, heat_rgb, 6.0f, true);
                    CL_EnhancedFX_UpdateBeamMuzzle(b->entity + 1024, org, bend, 0xe0, 1.0f, true, CL_FX_MUZZLE_FIRST_PERSON);
                } else {
                    CL_Heatbeam(org, dist);
                }
            } else if (b->model == cl_mod_lightning && efx_on) {
                vec3_t bend;
                VectorAdd(org, dist, bend);
                CL_EnhancedFX_UpdateLightningBeam(b->entity + 2048, org, bend);
                CL_EnhancedFX_UpdateBeamMuzzle(b->entity + 2048, org, bend, 0x74, 0.85f, false, CL_FX_MUZZLE_FIRST_PERSON);
            }

            framenum = 1;
        } else {
            VectorCopy(b->start, org);

            // if it's a non-origin offset, it's a player, so use the hardcoded player offset
            if (!VectorEmpty(b->offset)) {
                vec3_t  tmp, f, r, u;

                // calculate pitch and yaw
                VectorSubtract(b->end, org, dist);
                vectoangles2(dist, angles);

                tmp[0] = -angles[0];
                tmp[1] = angles[1] + 180.0f;
                tmp[2] = 0;
                AngleVectors(tmp, f, r, u);

                VectorMA(org, -b->offset[0] + 1, r, org);
                VectorMA(org, -b->offset[1], f, org);
                VectorMA(org, -b->offset[2] - 10, u, org);
            } else if (b->model == cl_mod_heatbeam) {
                // if it's a monster, do the particle effect (rate-limited for high FPS)
                if (efx_on) {
                    if (cl.time >= next_plasma_time[i] || cl.time + 500 < next_plasma_time[i]) {
                        next_plasma_time[i] = cl.time + 60;
                        CL_EnhancedFX_SpawnSpecial(b->start, vec3_origin, CL_FX_SPECIAL_MONSTER_PLASMA, 0, 20, 1.0f, 0.0f);
                    }
                } else {
                    CL_MonsterPlasma_Shell(b->start);
                }
            }

            // calculate pitch and yaw
            VectorSubtract(b->end, org, dist);
            vectoangles2(dist, angles);

            if (efx_on) {
                if (b->model == cl_mod_heatbeam) {
                    static const float heat_rgb[3] = { 1.0f, 0.85f, 0.30f };
                    CL_EnhancedFX_UpdateEnergyBeam(b->entity + 1024, org, b->end, heat_rgb, 6.5f, true);
                    CL_EnhancedFX_UpdateBeamMuzzle(b->entity + 1024, org, b->end, 0xe0, 1.0f, true, CL_FX_MUZZLE_THIRD_PERSON);
                } else if (b->model == cl_mod_lightning) {
                    CL_EnhancedFX_UpdateLightningBeam(b->entity + 2048, org, b->end);
                    CL_EnhancedFX_UpdateBeamMuzzle(b->entity + 2048, org, b->end, 0x74, 0.85f, false, CL_FX_MUZZLE_THIRD_PERSON);
                }
            }

            framenum = 2;
        }

        if (efx_on && (b->model == cl_mod_heatbeam || b->model == cl_mod_lightning)) {
            continue;
        }

        // add new entities for the beams
        d = VectorNormalize(dist);
        if (b->model == cl_mod_heatbeam) {
            model_length = 32.0f;
        } else if (b->model == cl_mod_lightning) {
            model_length = 35.0f;
            d -= 20.0f; // correction so it doesn't end in middle of tesla
        } else {
            model_length = 30.0f;
        }

        // correction for grapple cable model, which has origin in the middle
        if (b->entity == cl.frame.clientNum + 1 && b->model == cl_mod_grapple_cable && hand_multiplier) {
            VectorMA(org, model_length * 0.5f, dist, org);
            d -= model_length * 0.5f;
        }

        steps = ceilf(d / model_length);

        memset(&ent, 0, sizeof(ent));
        ent.model = b->model;

        // PMM - special case for lightning model .. if the real length is shorter than the model,
        // flip it around & draw it from the end to the start.  This prevents the model from going
        // through the tesla mine (instead it goes through the target)
        if ((b->model == cl_mod_lightning) && (steps <= 1)) {
            VectorCopy(b->end, ent.origin);
            ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
            ent.angles[0] = angles[0];
            ent.angles[1] = angles[1];
            ent.angles[2] = Com_SlowRand() % 360;
            V_AddEntity(&ent);
            continue;
        }

        if (steps > 1) {
            len = (d - model_length) / (steps - 1);
            VectorScale(dist, len, dist);
        }

        if (b->model == cl_mod_heatbeam) {
            ent.frame = framenum;
            ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
            ent.angles[0] = -angles[0];
            ent.angles[1] = angles[1] + 180.0f;
            ent.angles[2] = cl.time % 360;
        } else if (b->model == cl_mod_lightning) {
            ent.flags = RF_FULLBRIGHT | RF_NOSHADOW;
            ent.angles[0] = -angles[0];
            ent.angles[1] = angles[1] + 180.0f;
        } else {
            ent.flags = RF_NOSHADOW;
            ent.angles[0] = angles[0];
            ent.angles[1] = angles[1];
        }

        VectorCopy(org, ent.origin);
        for (j = 0; j < steps; j++) {
            if (b->model != cl_mod_heatbeam)
                ent.angles[2] = Com_SlowRand() % 360;
            V_AddEntity(&ent);
            VectorAdd(ent.origin, dist, ent.origin);
        }
    }
}


/*
==============================================================

SUSTAIN MANAGEMENT

==============================================================
*/

#define MAX_SUSTAINS    32

static cl_sustain_t     cl_sustains[MAX_SUSTAINS];

static void CL_ClearSustains(void)
{
    memset(cl_sustains, 0, sizeof(cl_sustains));
}

static cl_sustain_t *CL_AllocSustain(void)
{
    cl_sustain_t    *s;
    int             i;

    for (i = 0, s = cl_sustains; i < MAX_SUSTAINS; i++, s++) {
        if (s->id == 0)
            return s;
    }

    return NULL;
}

static void CL_ProcessSustain(void)
{
    cl_sustain_t    *s;
    int             i;

    for (i = 0, s = cl_sustains; i < MAX_SUSTAINS; i++, s++) {
        if (s->id) {
            if ((s->endtime >= cl.time) && (cl.time >= s->nextthink))
                s->think(s);
            else if (s->endtime < cl.time)
                s->id = 0;
        }
    }
}

static void CL_EnhancedSteamThink(cl_sustain_t *self)
{
    if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo()) {
        CL_EnhancedFX_SpawnSpecial(self->org, self->dir, CL_FX_SPECIAL_STEAM,
                                   self->color, self->count, (float)self->magnitude, 0.0f);
    } else {
        CL_ParticleSteamEffect(self->org, self->dir, self->color, self->count, self->magnitude);
    }
    self->nextthink += 100;
}

static void CL_ParseSteam(void)
{
    cl_sustain_t    *s;

    if (te.entity1 == -1) {
        if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo())
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_STEAM,
                                       te.color & 0xff, te.count, (float)te.entity2, 0.0f);
        else
            CL_ParticleSteamEffect(te.pos1, te.dir, te.color & 0xff, te.count, te.entity2);
        return;
    }

    s = CL_AllocSustain();
    if (!s)
        return;

    s->id = te.entity1;
    s->count = te.count;
    VectorCopy(te.pos1, s->org);
    VectorCopy(te.dir, s->dir);
    s->color = te.color & 0xff;
    s->magnitude = te.entity2;
    s->endtime = cl.time + te.time;
    s->think = CL_EnhancedSteamThink;
    s->nextthink = cl.time;
}

static void CL_ParseWidow(void)
{
    cl_sustain_t    *s;

    s = CL_AllocSustain();
    if (!s)
        return;

    s->id = te.entity1;
    VectorCopy(te.pos1, s->org);
    s->endtime = cl.time + 2100;
    s->think = CL_Widowbeamout;
    s->nextthink = cl.time;
}

static void CL_ParseNuke(void)
{
    cl_sustain_t    *s;

    s = CL_AllocSustain();
    if (!s)
        return;

    s->id = 21000;
    VectorCopy(te.pos1, s->org);
    s->endtime = cl.time + 1000;
    s->think = CL_Nukeblast;
    s->nextthink = cl.time;
}

//==============================================================

static color_t  railcore_color;
static color_t  railspiral_color;

static cvar_t *cl_railtrail_type;
static cvar_t *cl_railtrail_time;
static cvar_t *cl_railcore_color;
static cvar_t *cl_railcore_width;
static cvar_t *cl_railspiral_color;
static cvar_t *cl_railspiral_radius;

static void cl_railcore_color_changed(cvar_t *self)
{
    if (!SCR_ParseColor(self->string, &railcore_color)) {
        Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
        Cvar_Reset(self);
        railcore_color = COLOR_RED;
    }
}

static void cl_railspiral_color_changed(cvar_t *self)
{
    if (!SCR_ParseColor(self->string, &railspiral_color)) {
        Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
        Cvar_Reset(self);
        railspiral_color = COLOR_BLUE;
    }
}

static void CL_RailCore(void)
{
    laser_t *l;

    l = CL_AllocLaser();
    if (!l)
        return;

    VectorCopy(te.pos1, l->start);
    VectorCopy(te.pos2, l->end);
    l->color = -1;
    l->lifetime = cl_railtrail_time->integer;
    l->width = cl_railcore_width->integer;
    l->rgba = railcore_color;
}

static void CL_RailSpiral(void)
{
    vec3_t      move;
    vec3_t      vec;
    float       len;
    int         j;
    cparticle_t *p;
    vec3_t      right, up;
    int         i;
    float       d, c, s;
    vec3_t      dir;

    VectorCopy(te.pos1, move);
    VectorSubtract(te.pos2, te.pos1, vec);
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
        p->alphavel = -1.0f / (cl_railtrail_time->value + frand() * 0.2f);
        p->color = -1;
        p->rgba = railspiral_color;
        for (j = 0; j < 3; j++) {
            p->org[j] = move[j] + dir[j] * cl_railspiral_radius->value;
            p->vel[j] = dir[j] * 6;
        }

        VectorAdd(move, vec, move);
    }
}

static void CL_RailTrail(void)
{
    if (!cl_railtrail_type->integer && te.type != TE_RAILTRAIL2) {
        CL_OldRailTrail();
    } else {
        if (cl_railcore_width->integer > 0) {
            CL_RailCore();
        }
        if (cl_railtrail_type->integer > 1) {
            CL_RailSpiral();
        }
    }
}

static void dirtoangles(vec3_t angles)
{
    angles[0] = RAD2DEG(acosf(te.dir[2]));
    if (te.dir[0])
        angles[1] = RAD2DEG(atan2f(te.dir[1], te.dir[0]));
    else if (te.dir[1] > 0)
        angles[1] = 90;
    else if (te.dir[1] < 0)
        angles[1] = 270;
    else
        angles[1] = 0;
}

/*
=================
CL_ParseTEnt
=================
*/
static const byte splash_color[] = {0x00, 0xe0, 0xb0, 0x50, 0xd0, 0xe0, 0xe8};

void CL_ParseTEnt(void)
{
    explosion_t *ex;
    int r;

    const bool efx_on = R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo();

    switch (te.type) {
    case TE_BLOOD:          // bullet hitting flesh
        if (!(cl_disable_particles->integer & NOPART_BLOOD)) {
            if (Com_GameIsBlendo())
                CL_BlendoBloodHit(te.pos1, te.dir, false, 6);
            else if (efx_on)
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLOOD, 0xe8, 60, 0);
            else
                CL_ParticleEffect(te.pos1, te.dir, 0xe8, 60);
        }
        if (!Com_GameIsBlendo() && !efx_on) {
            vec3_t back_pos;
            VectorMA(te.pos1, -24.0f, te.dir, back_pos);
            CL_AddCombatDecal(back_pos, te.dir, 14.0f + frand() * 6.0f,
                              R_DECAL_BLOOD, COLOR_WHITE);
        }
        break;

    case TE_GUNSHOT:            // bullet hitting wall
    case TE_SPARKS:
    case TE_BULLET_SPARKS:
        if (Com_GameIsBlendo()) {
            vec3_t spark_dir;
            VectorCopy(te.dir, spark_dir);
            if (te.type == TE_BULLET_SPARKS)
                VectorScale(spark_dir, 2.0f, spark_dir);
            CL_BlendoSparkParticles(te.pos1, spark_dir, 255, 125, 10, (te.type == TE_GUNSHOT) ? 5 : 10);
            if (te.type != TE_SPARKS) {
                CL_BlendoGunSmokeEffect(te.pos1, te.dir);
                CL_BlendoBulletDecal(te.pos1, te.dir, 2.5f);
                r = Q_rand() & 15;
                if (r == 1 && cl_sfx_ric1)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_ric1, 1, ATTN_NORM, 0);
                else if (r == 2 && cl_sfx_ric2)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_ric2, 1, ATTN_NORM, 0);
                else if (r == 3 && cl_sfx_ric3)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_ric3, 1, ATTN_NORM, 0);
            }
            break;
        }
        if (efx_on) {
            if (te.type == TE_GUNSHOT)
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_GUNSHOT, 0, 40, 0);
            else
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, 0xe0, 12,
                                          te.type == TE_BULLET_SPARKS ? 1 : 0);
        } else {
            if (te.type == TE_GUNSHOT)
                CL_ParticleEffect(te.pos1, te.dir, 0, 40);
            else
                CL_ParticleEffect(te.pos1, te.dir, 0xe0, 6);
        }

        if (te.type != TE_SPARKS) {
            if (efx_on) {
                CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, R_IMPACT_DECAL_BULLET, NULL);
            } else {
                CL_SmokeAndFlash(te.pos1);
                CL_AddCombatDecal(te.pos1, te.dir, 4.5f + frand() * 1.5f,
                                  R_DECAL_BULLET, COLOR_WHITE);
            }

            // impact sound
            r = Q_rand() & 15;
            if (r == 1)
                S_StartSound(te.pos1, 0, 0, cl_sfx_ric1, 1, ATTN_NORM, 0);
            else if (r == 2)
                S_StartSound(te.pos1, 0, 0, cl_sfx_ric2, 1, ATTN_NORM, 0);
            else if (r == 3)
                S_StartSound(te.pos1, 0, 0, cl_sfx_ric3, 1, ATTN_NORM, 0);
        }
        break;

    case TE_SCREEN_SPARKS:
    case TE_SHIELD_SPARKS:
        if (efx_on) {
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SHIELD,
                                      te.type == TE_SCREEN_SPARKS ? 0xd0 : 0xb0, 40,
                                      te.type == TE_SCREEN_SPARKS ? 0 : 1);
        } else {
            if (te.type == TE_SCREEN_SPARKS)
                CL_ParticleEffect(te.pos1, te.dir, 0xd0, 40);
            else
                CL_ParticleEffect(te.pos1, te.dir, 0xb0, 40);
        }
        //FIXME : replace or remove this sound
        S_StartSound(te.pos1, 0, 257, cl_sfx_lashit, 1, ATTN_NORM, 0);
        break;

    case TE_SHOTGUN:            // bullet hitting wall
        if (Com_GameIsBlendo()) {
            CL_BlendoGunSmokeEffect(te.pos1, te.dir);
            CL_BlendoBulletDecal(te.pos1, te.dir, 2.8f);
            CL_BlendoSparkParticles(te.pos1, te.dir, 200, 100, 10, 8);
            break;
        }
        if (efx_on) {
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SHOTGUN, 0, 20, 0);
            CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, R_IMPACT_DECAL_PELLET, NULL);
        } else {
            CL_ParticleEffect(te.pos1, te.dir, 0, 20);
            CL_SmokeAndFlash(te.pos1);
            CL_AddCombatDecal(te.pos1, te.dir, 4.0f + frand() * 1.5f,
                              R_DECAL_BULLET, COLOR_WHITE);
        }
        break;

    case TE_SPLASH:         // bullet hitting water
        if (Com_GameIsSiN() && te.color == SIN_TE_SPLASH_MAGIC) {
            switch (te.count) {
            case SIN_TE_SPLASH_FLAME:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_FLAME_STREAM,
                                               CL_FX_PACK_RGB(255, 138, 28), 18, 1.15f, 0.0f);
                else
                    CL_ParticleSteamEffect(te.pos1, te.dir, 0xe0, 20, 72);
                CL_ColorFlash(te.pos1, 0, 160, 1.0f, 0.50f, 0.14f);
                break;
            case SIN_TE_SPLASH_HOVER:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_FLAME_STREAM,
                                               CL_FX_PACK_RGB(90, 210, 255), 14, 0.95f, 0.0f);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0xb0, 18);
                CL_ColorFlash(te.pos1, 0, 140, 0.35f, 0.80f, 1.0f);
                break;
            case SIN_TE_SPLASH_BURNWALL:
                if (efx_on) {
                    CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, 0xe0, 14, 1);
                    CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, R_IMPACT_DECAL_EXPLOSION, NULL);
                } else {
                    CL_ParticleEffect(te.pos1, te.dir, 0xe0, 14);
                    CL_AddCombatDecal(te.pos1, te.dir, 10.0f, R_DECAL_SCORCH, COLOR_WHITE);
                }
                break;
            case SIN_TE_SPLASH_DAMAGEWALL:
                if (efx_on) {
                    CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_GUNSHOT, 0x00, 18, 0);
                    CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, R_IMPACT_DECAL_BULLET, NULL);
                } else {
                    CL_ParticleEffect(te.pos1, te.dir, 0x00, 18);
                    CL_AddCombatDecal(te.pos1, te.dir, 6.0f, R_DECAL_BULLET, COLOR_WHITE);
                }
                break;
            case SIN_TE_SPLASH_DLIGHT:
                CL_ColorFlash(te.pos1, 0, 200, 1.0f, 0.80f, 0.55f);
                break;
            default:
                if (efx_on)
                    CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, 0xe0, 18, 0);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0xe0, 18);
                break;
            }
            break;
        }
        if (Com_GameIsDaikatana() && te.color == DK_TE_SPLASH_MAGIC) {
            if (te.count == DK_TE_SPLASH_RAIN) {
                R_Material_NotifyRainActivity(1.0f);
                if (efx_on) {
                    vec3_t box = { 480.0f, 480.0f, 160.0f };
                    CL_EnhancedFX_SpawnSpecial(te.pos1, box, CL_FX_SPECIAL_WEATHER_DROP,
                                               CL_FX_PACK_RGB(175, 200, 225), 14, 1.0f, 0.0f);
                } else {
                    CL_ParticleEffect(te.pos1, te.dir, 0x08, 12);
                }
            } else if (te.count == DK_TE_SPLASH_SNOW) {
                if (efx_on) {
                    vec3_t box = { 480.0f, 480.0f, 160.0f };
                    CL_EnhancedFX_SpawnSpecial(te.pos1, box, CL_FX_SPECIAL_WEATHER_DROP,
                                               CL_FX_PACK_RGB(235, 242, 250), 12, 1.0f, 1.0f);
                } else {
                    CL_ParticleEffect(te.pos1, te.dir, 0x0f, 10);
                }
            } else {
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_STEAM,
                                               CL_FX_PACK_RGB(180, 195, 205), 8, 0.85f, 0.0f);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0x06, 8);
            }
            break;
        }
        if (Com_GameIsSoF() && te.color == SOF_TE_SPLASH_MAGIC) {
            switch (te.count) {
            case SOF_TE_SPLASH_FLASHPAK:
                CL_ColorFlash(te.pos1, 0, 520, 1.0f, 1.0f, 0.96f);
                if (efx_on)
                    CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_FLASHBANG, 1.25f, NULL);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0x0f, 48);
                IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.75f);
                break;
            case SOF_TE_SPLASH_FLAME:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_FLAME_STREAM,
                                               CL_FX_PACK_RGB(255, 125, 24), 16, 1.15f, 0.0f);
                else
                    CL_ParticleSteamEffect(te.pos1, te.dir, 0xe0, 18, 72);
                CL_ColorFlash(te.pos1, 0, 165, 1.0f, 0.48f, 0.12f);
                break;
            case SOF_TE_SPLASH_GLASS:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_MATERIAL_CHUNKS,
                                               CL_FX_PACK_RGB(205, 232, 245), 24, 1.0f, 0.0f);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0x0f, 24);
                break;
            case SOF_TE_SPLASH_RAIN:
                R_Material_NotifyRainActivity(1.0f);
                if (efx_on) {
                    vec3_t box = { 480.0f, 480.0f, 160.0f };
                    CL_EnhancedFX_SpawnSpecial(te.pos1, box, CL_FX_SPECIAL_WEATHER_DROP,
                                               CL_FX_PACK_RGB(170, 192, 215), 14, 1.0f, 0.0f);
                } else {
                    CL_ParticleEffect(te.pos1, te.dir, 0x08, 12);
                }
                break;
            case SOF_TE_SPLASH_SNOW:
                if (efx_on) {
                    vec3_t box = { 480.0f, 480.0f, 160.0f };
                    CL_EnhancedFX_SpawnSpecial(te.pos1, box, CL_FX_SPECIAL_WEATHER_DROP,
                                               CL_FX_PACK_RGB(235, 242, 250), 12, 1.0f, 1.0f);
                } else {
                    CL_ParticleEffect(te.pos1, te.dir, 0x0f, 10);
                }
                break;
            default:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_STEAM, 0x07, 10, 0.90f, 0.0f);
                else
                    CL_ParticleSteamEffect(te.pos1, te.dir, 0x07, 12, 50);
                break;
            }
            break;
        }
        if (Com_GameIsAnachronox() && te.color == ANOX_TE_SPLASH_MAGIC) {
            switch (te.count) {
            case ANOX_TE_SPLASH_HEAL:
                CL_ColorFlash(te.pos1, 0, 220, 0.25f, 1.0f, 0.65f);
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_ARCANE_RING,
                                               CL_FX_PACK_RGB(70, 245, 165), 26, 1.10f, 0.0f);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0xd0, 28);
                break;
            case ANOX_TE_SPLASH_FIREBOLT:
                CL_ColorFlash(te.pos1, 0, 280, 1.0f, 0.52f, 0.16f);
                if (efx_on)
                    CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_ROCKET, 0.85f, NULL);
                else
                    CL_ExplosionParticles(te.pos1);
                break;
            case ANOX_TE_SPLASH_CRYO:
                CL_ColorFlash(te.pos1, 0, 260, 0.45f, 0.88f, 1.0f);
                if (efx_on)
                    CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_ARCANE_ICE, 0.95f, NULL);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0xb0, 36);
                break;
            case ANOX_TE_SPLASH_ION:
                CL_ColorFlash(te.pos1, 0, 300, 0.30f, 0.82f, 1.0f);
                if (efx_on)
                    CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_PLASMA, 0.90f, NULL);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0x75, 40);
                break;
            default:
                CL_ColorFlash(te.pos1, 0, 180, 1.0f, 0.85f, 0.35f);
                if (efx_on)
                    CL_EnhancedFX_SpawnTeleporter(te.pos1, CL_FX_TELEPORT_ITEM_RESPAWN);
                else
                    CL_ItemRespawnParticles(te.pos1);
                break;
            }
            break;
        }
        if (Com_GameIsKMQ2() && te.color == KMQ2_TE_SPLASH_MAGIC) {
            switch (te.count) {
            case TE_FLAME:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_FLAME_STREAM, 0xe0, 20, 1.0f, 0.0f);
                else
                    CL_ParticleSteamEffect(te.pos1, te.dir, 0xe0, 28, 80);
                CL_ColorFlash(te.pos1, 0, 140, 1.0f, 0.45f, 0.10f);
                break;
            case KMQ2_TE_TUNNEL_STAIN:
                CL_AddCombatDecal(te.pos1, te.dir, 14.0f, R_DECAL_SCORCH, COLOR_WHITE);
                break;
            case KMQ2_TE_SHOCKSPLASH:
                if (Com_GameIsBlendo())
                    CL_BlendoShockSplash(te.pos1, te.dir);
                else if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_ARCANE_RING, 0x74, 28, 1.0f, 0.0f);
                else
                    CL_ParticleEffect(te.pos1, te.dir, 0x74, 32);
                break;
            case KMQ2_TE_REDBLASTER:
                if (Com_GameIsBlendo()) {
                    CL_BlendoBlasterImpact(te.pos1, te.dir, 235, 50, 50, 0, -90, -30, true);
                } else if (efx_on) {
                    static const float rbc[3] = { 0.95f, 0.22f, 0.20f };
                    CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLASTER, CL_FX_PACK_RGB(235, 50, 50), 40, 0);
                    CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, R_IMPACT_DECAL_BLASTER, rbc);
                } else {
                    CL_BlasterParticles2(te.pos1, te.dir, 0xe8);
                }
                if (cl_sfx_lashit)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
                break;
            case KMQ2_TE_POWER_SPLASH:
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(te.pos1, vec3_origin, CL_FX_SPECIAL_POWER_SPLASH_SHELL, 0xd0, 48, 1.0f, 0.0f);
                else
                    CL_ParticleEffect(te.pos1, vec3_origin, 0xd0, 64);
                break;
            case TE_HEATBEAM:
                if (Com_GameIsBlendo())
                    CL_BlendoMusicParticles(te.pos1);
                break;
            case KMQ2_TE_FREONHIT:
                if (Com_GameIsBlendo())
                    CL_BlendoFreonParticles(te.pos1, te.dir);
                break;
            case KMQ2_TE_CIGSMOKE:
                if (Com_GameIsBlendo())
                    CL_BlendoSmokeParticles(te.pos1, te.dir, false, false);
                break;
            case KMQ2_TE_CIGBIGSMOKE:
                if (Com_GameIsBlendo())
                    CL_BlendoSmokeParticles(te.pos1, te.dir, true, false);
                break;
            case KMQ2_TE_BURPGAS:
                if (Com_GameIsBlendo())
                    CL_BlendoSmokeParticles(te.pos1, te.dir, false, true);
                break;
            case KMQ2_TE_WINEGLASSBREAK:
                if (Com_GameIsBlendo())
                    CL_BlendoGlassParticles(te.pos1, te.dir, 32);
                break;
            case KMQ2_TE_BLOODCOUGH:
                if (Com_GameIsBlendo())
                    CL_BlendoBloodCough(te.pos1, te.dir);
                break;
            case KMQ2_TE_LOBBYGLASS:
                if (Com_GameIsBlendo())
                    CL_BlendoGlassParticles(te.pos1, te.dir, 48);
                break;
            case KMQ2_TE_SHRED:
                if (Com_GameIsBlendo())
                    CL_BlendoShredParticles(te.pos1, te.dir);
                break;
            default:
                break;
            }
            break;
        }
        if (Com_GameIsKMQ2() && te.color == KMQ2_TE_SPLASH_MAGIC_RGB) {
            int cr = ((te.count >> 5) & 7) * 36;
            int cg = ((te.count >> 2) & 7) * 36;
            int cb = (te.count & 3) * 85;
            if (Com_GameIsBlendo()) {
                CL_BlendoBlasterImpact(te.pos1, te.dir, cr, cg, cb, -10, -10, -10, true);
            } else if (efx_on) {
                float rgb[3] = { cr / 255.0f, cg / 255.0f, cb / 255.0f };
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLASTER, CL_FX_PACK_RGB(cr, cg, cb), 40, 0);
                CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, R_IMPACT_DECAL_BLASTER, rgb);
            } else {
                CL_BlasterParticles2(te.pos1, te.dir, 0xd0);
            }
            if (cl_sfx_lashit)
                S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
            break;
        }
        if (Com_GameIsKMQ2() && te.color == KMQ2_TE_SPLASH_MAGIC_RAIL_RGB) {
            int cr = ((te.count >> 5) & 7) * 36;
            int cg = ((te.count >> 2) & 7) * 36;
            int cb = (te.count & 3) * 85;
            VectorSet(cl_kmq2_rail_rgb, cr / 255.0f, cg / 255.0f, cb / 255.0f);
            cl_kmq2_rail_rgb_valid = true;
            break;
        }
        if (cl.csr.extended && te.color == SPLASH_ELECTRIC_N64) {
            if (efx_on) {
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, 0x6c, te.count, 2);
            } else {
                CL_ParticleEffect(te.pos1, te.dir, 0x6c, te.count / 2);
                CL_ParticleEffect(te.pos1, te.dir, 0xb0, (te.count + 1) / 2);
            }
            te.color = SPLASH_SPARKS;
        } else if (efx_on) {
            if (te.color == SPLASH_BLUE_WATER || te.color == SPLASH_BROWN_WATER ||
                te.color == SPLASH_SLIME || te.color == SPLASH_LAVA) {
                int lkind = (te.color == SPLASH_SLIME) ? CL_LIQUID_SLIME :
                            (te.color == SPLASH_LAVA) ? CL_LIQUID_LAVA : CL_LIQUID_WATER;
                CL_EnhancedFX_SpawnLiquidSplash(te.pos1, te.dir, vec3_origin, lkind,
                                                te.color == SPLASH_BROWN_WATER,
                                                Q_clipf((float)te.count / 24.0f, 0.45f, 1.4f),
                                                te.color == SPLASH_LAVA, false);
                CL_LiquidSplash_PlayHitscanSound(te.pos1, te.color, te.count, cl.time * 0.001f);
            } else if (te.color == SPLASH_BLOOD) {
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLOOD, 0xe8, te.count, 0);
            } else if (te.color == SPLASH_SPARKS) {
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, 0xe0, te.count, 0);
            } else {
                r = (te.color >= q_countof(splash_color)) ? 0x00 : splash_color[te.color];
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPLASH, r, te.count, te.color);
            }
        } else {
            if (te.color >= q_countof(splash_color))
                r = 0x00;
            else
                r = splash_color[te.color];
            CL_ParticleEffect(te.pos1, te.dir, r, te.count);
        }

        if (!efx_on && (te.color == SPLASH_BLUE_WATER || te.color == SPLASH_BROWN_WATER ||
            te.color == SPLASH_SLIME || te.color == SPLASH_LAVA)) {
            R_LiquidRipples_Add(te.pos1, 56.0f, 0.9f, (float)cl.time * 0.001f);
        }
        if (te.color == SPLASH_SPARKS) {
            r = Q_rand() & 3;
            if (r == 0)
                S_StartSound(te.pos1, 0, 0, cl_sfx_spark5, 1, ATTN_STATIC, 0);
            else if (r == 1)
                S_StartSound(te.pos1, 0, 0, cl_sfx_spark6, 1, ATTN_STATIC, 0);
            else
                S_StartSound(te.pos1, 0, 0, cl_sfx_spark7, 1, ATTN_STATIC, 0);
        }
        break;

    case TE_LASER_SPARKS:
        if (Com_GameIsPaintball2()) {
            const bool is_paint_grenade = (te.count >= 40);
            if (efx_on) {
                if (is_paint_grenade) {
                    float pcol[3] = { 0.12f, 0.45f, 1.0f };
                    if (te.color > 63 && te.color < 80)        VectorSet(pcol, 0.96f, 0.14f, 0.12f);
                    else if (te.color > 143 && te.color < 160) VectorSet(pcol, 0.72f, 0.16f, 0.94f);
                    else if (te.color > 191 && te.color < 208) VectorSet(pcol, 0.98f, 0.88f, 0.10f);
                    CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_PAINT_GRENADE, 1.0f, pcol);
                } else {
                    CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_PAINT, te.color, te.count, 1);
                }
            } else {
                CL_ParticleEffect2(te.pos1, te.dir, te.color, te.count);
            }
            if (te.count == 16 || te.count == 15) {
                int texnum = 1; // blue default
                if (te.color > 63 && te.color < 80)
                    texnum = 0; // red
                else if (te.color > 143 && te.color < 160)
                    texnum = 2; // purple
                else if (te.color > 191 && te.color < 208)
                    texnum = 3; // yellow

                if (!efx_on && te.count == 16 && cl_mod_pb2_splat) {
                    ex = CL_AllocExplosion();
                    VectorCopy(te.pos1, ex->ent.origin);
                    dirtoangles(ex->ent.angles);
                    ex->type = ex_misc;
                    ex->ent.model = cl_mod_pb2_splat;
                    ex->ent.skinnum = texnum;
                    ex->ent.flags = RF_TRANSLUCENT | RF_NOSHADOW;
                    ex->start = cl.servertime - CL_FRAMETIME;
                    ex->frames = 18;
                }
                qhandle_t sfx = cl_sfx_pb2_splat[Q_rand() & 1];
                if (sfx)
                    S_StartSound(te.pos1, 0, 0, sfx, 1, ATTN_NORM, 0);
            } else {
                int r2 = is_paint_grenade ? (Q_rand() % 3) : (Q_rand() & 7);
                if (r2 < 3 && cl_sfx_pb2_grensplat[r2])
                    S_StartSound(te.pos1, 0, 0, cl_sfx_pb2_grensplat[r2], 1, ATTN_IDLE, 0);
            }
            break;
        }
        if (efx_on) {
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, te.color, te.count, 1);
        } else {
            CL_ParticleEffect2(te.pos1, te.dir, te.color, te.count);
        }
        break;

    case TE_BLUEHYPERBLASTER:   // broken version
        if (Com_GameIsBlendo()) {
            CL_BlendoBlasterImpact(te.pos1, te.pos2, 50, 50, 235, -10, 0, -10, true);
            if (cl_sfx_lashit)
                S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
            break;
        }
        if (efx_on) {
            CL_EnhancedFX_SpawnImpact(te.pos1, te.pos2, CL_FX_IMPACT_BLASTER, 0xb0, 32, 2);
        } else {
            CL_BlasterParticles(te.pos1, te.pos2);
        }
        break;

    case TE_BLUEHYPERBLASTER_2: // fixed version
    case TE_BLASTER:            // blaster hitting wall
    case TE_BLASTER2:           // green blaster hitting wall
    case TE_FLECHETTE:          // flechette
        if (Com_GameIsBlendo()) {
            if (te.type == TE_BLASTER2) {
                /* Blendo Games overrides TE_BLASTER2 for hammer impacts on unfrozen
                 * padlocks: subtle grey metallic sparks with no blaster flash or sound. */
                CL_BlendoSparkParticles(te.pos1, te.dir, 64, 64, 64, 4);
                break;
            }
            if (te.type == TE_FLECHETTE && Com_GameIsGravityBone()) {
                /* Gravity Bone overrides TE_FLECHETTE for func_lavashooter lava plumes. */
                CL_BlendoLavaParticles(te.pos1, te.dir);
                if (cl_sfx_lashit)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
                break;
            }
            if (te.type == TE_BLASTER) {
                CL_BlendoBlasterImpact(te.pos1, te.dir, 255, 150, 50, 0, -90, -30, true);
                if (cl_sfx_lashit)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
                break;
            }
            if (te.type == TE_BLUEHYPERBLASTER_2) {
                CL_BlendoBlasterImpact(te.pos1, te.dir, 50, 50, 235, -10, 0, -10, true);
                if (cl_sfx_lashit)
                    S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
                break;
            }
        }
        ex = CL_AllocExplosion();
        VectorCopy(te.pos1, ex->ent.origin);
        dirtoangles(ex->ent.angles);
        ex->type = efx_on ? ex_light : ex_misc;
        ex->ent.flags = RF_FULLBRIGHT | RF_TRANSLUCENT | RF_NOSHADOW;
        ex->light = 150;
        switch (te.type) {
        case TE_BLASTER:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLASTER, 0xe0, 40, 0);
            else
                CL_BlasterParticles(te.pos1, te.dir);
            ex->lightcolor[0] = 1;
            ex->lightcolor[1] = 1;
            ex->light = 200;
            break;
        case TE_BLASTER2:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLASTER, 0xd0, 40, 1);
            else
                CL_BlasterParticles2(te.pos1, te.dir, 0xd0);
            ex->ent.skinnum = 1;
            ex->lightcolor[1] = 1;
            break;
        case TE_FLECHETTE:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_FLECHETTE, 0x6f, 32, 0);
            else
                CL_BlasterParticles2(te.pos1, te.dir, 0x6f);  // 75
            ex->ent.skinnum = 2;
            VectorSet(ex->lightcolor, 0.19f, 0.41f, 0.75f);
            break;
        case TE_BLUEHYPERBLASTER_2:
            if (efx_on)
                CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLASTER, 0xb0, 40, 2);
            else
                CL_BlasterParticles2(te.pos1, te.dir, 0xb0);
            ex->ent.skinnum = 2;
            VectorSet(ex->lightcolor, 0.0f, 0.0f, 1.0f);
            break;
        }
        ex->start = cl.servertime - CL_FRAMETIME;
        ex->ent.model = cl_mod_explode;
        ex->frames = 4;
        if (efx_on) {
            r_impact_decal_kind_t dkind = (te.type == TE_FLECHETTE)
                ? R_IMPACT_DECAL_FLECHETTE : R_IMPACT_DECAL_BLASTER;
            CL_EnhancedFX_StampImpactDecal(te.pos1, te.dir, dkind, ex->lightcolor);
        } else {
            CL_AddCombatDecal(te.pos1, te.dir, 8.5f + frand() * 2.5f,
                              R_DECAL_BLASTER, COLOR_WHITE);
        }
        S_StartSound(te.pos1,  0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
        break;

    case TE_RAILTRAIL:          // railgun effect
    case TE_RAILTRAIL2:
        if (efx_on) {
            float custom_rgb[3];
            const float *rgb_ptr = NULL;
            if (cl_kmq2_rail_rgb_valid) {
                VectorCopy(cl_kmq2_rail_rgb, custom_rgb);
                cl_kmq2_rail_rgb_valid = false;
                rgb_ptr = custom_rgb;
            } else if (R_EnhancedFX_TeamWeaponColors()) {
                VectorSet(custom_rgb, railcore_color.r / 255.0f, railcore_color.g / 255.0f, railcore_color.b / 255.0f);
                rgb_ptr = custom_rgb;
            }
            CL_EnhancedFX_SpawnRailTrail(te.pos1, te.pos2, te.type == TE_RAILTRAIL2, rgb_ptr);
            CL_EnhancedFX_StampRailDecal(te.pos1, te.pos2, rgb_ptr);
        } else {
            cl_kmq2_rail_rgb_valid = false;
            CL_RailTrail();
            vec3_t rail_dir;
            VectorSubtract(te.pos1, te.pos2, rail_dir);
            if (VectorNormalize(rail_dir) > 0.01f) {
                CL_AddCombatDecal(te.pos2, rail_dir, 10.0f,
                                  R_DECAL_RAIL, COLOR_WHITE);
            }
        }
        if (efx_on || R_Liquids_WantsInteractiveRipples()) {
            CL_LiquidSplash_RailSegment(te.pos1, te.pos2, cl.time * 0.001f);
        }
        S_StartSound(te.pos2, 0, 0, cl_sfx_railg, 1, ATTN_NORM, 0);
        break;

    case TE_GRENADE_EXPLOSION:
    case TE_GRENADE_EXPLOSION_WATER:
        if (!efx_on && te.type == TE_GRENADE_EXPLOSION_WATER) {
            R_LiquidRipples_Add(te.pos1, 160.0f, 1.55f, (float)cl.time * 0.001f);
        }
        if (Com_GameIsBlendo()) {
            CL_BlendoExplosion(te.pos1, 0.0f, false, false, true);
            if (te.type == TE_GRENADE_EXPLOSION_WATER && cl_sfx_watrexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_watrexp, 1, ATTN_NORM, 0);
            else if (te.type != TE_GRENADE_EXPLOSION_WATER && cl_sfx_grenexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_grenexp, 1, ATTN_NORM, 0);
            IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.90f);
            break;
        }
        ex = CL_PlainExplosion();
        ex->frames = 19;
        ex->baseframe = 30;
        if (efx_on || (cl_disable_explosions->integer & NOEXP_GRENADE))
            ex->type = ex_light;

        if (efx_on) {
            static const float eglow[3] = { 1.0f, 0.45f, 0.10f };
            cl_fx_explosion_style_t estyle = (te.type == TE_GRENADE_EXPLOSION_WATER) ? CL_FX_EXPLO_WATER :
                                             ((Com_GameIsDDay() || Com_GameIsSoF()) ? CL_FX_EXPLO_TACTICAL_DUST : CL_FX_EXPLO_GRENADE);
            CL_EnhancedFX_SpawnExplosion(te.pos1, estyle, 1.0f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_EXPLOSION, eglow);
        } else if (!(cl_disable_particles->integer & NOPART_GRENADE_EXPLOSION)) {
            CL_ExplosionParticles(te.pos1);
        }

        if (cl_dlight_hacks->integer & DLHACK_SMALLER_EXPLOSION)
            ex->light = 200;

        if (te.type == TE_GRENADE_EXPLOSION_WATER)
            S_StartSound(te.pos1, 0, 0, cl_sfx_watrexp, 1, ATTN_NORM, 0);
        else
            S_StartSound(te.pos1, 0, 0, cl_sfx_grenexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.90f);
        break;

    case TE_EXPLOSION2:
    case TE_EXPLOSION2_NL:
        if (Com_GameIsBlendo()) {
            CL_BlendoExplosion(te.pos1, 0.0f, false, false, false);
            if (cl_sfx_grenexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_grenexp, 1, ATTN_NORM, 0);
            IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.85f);
            break;
        }
        ex = CL_PlainExplosion();
        ex->frames = 19;
        ex->baseframe = 30;
        if (te.type == TE_EXPLOSION2_NL)
            ex->light = 0;
        if (efx_on) {
            ex->type = ex_light;
            CL_EnhancedFX_SpawnExplosion(te.pos1,
                                         (Com_GameIsDDay() || Com_GameIsSoF()) ? CL_FX_EXPLO_TACTICAL_DUST : CL_FX_EXPLO_GRENADE,
                                         1.0f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_EXPLOSION, NULL);
        } else {
            CL_ExplosionParticles(te.pos1);
        }
        S_StartSound(te.pos1, 0, 0, cl_sfx_grenexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.85f);
        break;

    case TE_ROCKET_EXPLOSION:
    case TE_ROCKET_EXPLOSION_WATER:
        if (!efx_on && te.type == TE_ROCKET_EXPLOSION_WATER) {
            R_LiquidRipples_Add(te.pos1, 180.0f, 1.75f, (float)cl.time * 0.001f);
        }
        if (Com_GameIsBlendo()) {
            CL_BlendoExplosion(te.pos1, 0.0f, false, true, true);
            if (te.type == TE_ROCKET_EXPLOSION_WATER && cl_sfx_watrexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_watrexp, 1, ATTN_NORM, 0);
            else if (te.type != TE_ROCKET_EXPLOSION_WATER && cl_sfx_rockexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
            IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 720.0f, 1.0f);
            break;
        }
        ex = CL_PlainExplosion();
        if (efx_on || (cl_disable_explosions->integer & NOEXP_ROCKET))
            ex->type = ex_light;

        if (efx_on) {
            static const float rglow[3] = { 1.0f, 0.42f, 0.08f };
            cl_fx_explosion_style_t estyle = (te.type == TE_ROCKET_EXPLOSION_WATER) ? CL_FX_EXPLO_WATER :
                                             ((Com_GameIsDDay() || Com_GameIsSoF()) ? CL_FX_EXPLO_TACTICAL_DUST : CL_FX_EXPLO_ROCKET);
            CL_EnhancedFX_SpawnExplosion(te.pos1, estyle, 1.05f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_EXPLOSION, rglow);
        } else {
            if (!(cl_disable_particles->integer & NOPART_ROCKET_EXPLOSION))
                CL_ExplosionParticles(te.pos1);
            CL_AddExplosionDecals(te.pos1, 32.0f);
        }

        if (cl_dlight_hacks->integer & DLHACK_SMALLER_EXPLOSION)
            ex->light = 200;

        if (te.type == TE_ROCKET_EXPLOSION_WATER)
            S_StartSound(te.pos1, 0, 0, cl_sfx_watrexp, 1, ATTN_NORM, 0);
        else
            S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 720.0f, 1.0f);
        break;

    case TE_EXPLOSION1:
    case TE_EXPLOSION1_NL:
    case TE_PLASMA_EXPLOSION:
        if (Com_GameIsBlendo()) {
            CL_BlendoExplosion(te.pos1, 0.0f, false, true, te.type == TE_PLASMA_EXPLOSION);
            if (cl_sfx_rockexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
            IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 680.0f, 0.92f);
            break;
        }
        ex = CL_PlainExplosion();
        if (te.type == TE_EXPLOSION1_NL)
            ex->light = 0;
        if (efx_on) {
            static const float eglow[3] = { 1.0f, 0.45f, 0.12f };
            static const float pglow[3] = { 1.0f, 0.62f, 0.28f };
            ex->type = ex_light;
            cl_fx_explosion_style_t estyle = (te.type == TE_PLASMA_EXPLOSION) ? CL_FX_EXPLO_PLASMA :
                                             ((Com_GameIsDDay() || Com_GameIsSoF()) ? CL_FX_EXPLO_TACTICAL_DUST : CL_FX_EXPLO_ROCKET);
            CL_EnhancedFX_SpawnExplosion(te.pos1, estyle, 1.0f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_EXPLOSION,
                                              te.type == TE_PLASMA_EXPLOSION ? pglow : eglow);
        } else {
            CL_ExplosionParticles(te.pos1);
            CL_AddExplosionDecals(te.pos1, 30.0f);
        }
        S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 680.0f, 0.92f);
        break;

    case TE_EXPLOSION1_NP:
        if (Com_GameIsBlendo()) {
            CL_BlendoWaterfallParticles(te.pos1);
            break;
        }
        ex = CL_PlainExplosion();
        if (efx_on) {
            ex->type = ex_light;
            CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_PLAIN, 0.95f, NULL);
        }
        S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.85f);
        break;

    case TE_EXPLOSION1_BIG:
        if (Com_GameIsBlendo()) {
            CL_BlendoExplosion(te.pos1, 150.0f, true, true, false);
            if (cl_sfx_rockexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
            IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 900.0f, 1.0f);
            break;
        }
        ex = CL_PlainExplosion();
        if (efx_on) {
            static const float bglow[3] = { 1.0f, 0.48f, 0.10f };
            ex->type = ex_light;
            ex->light = 520;
            CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_BIG, 1.65f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_BIG_EXPLOSION, bglow);
        } else {
            ex->ent.model = cl_mod_explo4;
            VectorSet(ex->ent.scale, 2.0f, 2.0f, 2.0f);
        }
        S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 900.0f, 1.0f);
        break;

    case TE_BFG_EXPLOSION:
        if (efx_on) {
            static const float bfgglow[3] = { 0.25f, 1.0f, 0.25f };
            CL_ColorFlash(te.pos1, 0, 420, 0.15f, 1.0f, 0.20f);
            CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_BFG, 1.15f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_BFG, bfgglow);
        } else {
            CL_BFGExplosion(te.pos1);
        }
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 760.0f, 0.95f);
        break;

    case TE_BFG_BIGEXPLOSION:
        if (efx_on) {
            static const float bfgglow[3] = { 0.25f, 1.0f, 0.25f };
            CL_ColorFlash(te.pos1, 0, 560, 0.15f, 1.0f, 0.20f);
            CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_BFG, 1.60f, NULL);
            CL_EnhancedFX_StampExplosionDecal(te.pos1, R_IMPACT_DECAL_BFG, bfgglow);
        } else {
            CL_BFGExplosionParticles(te.pos1);
        }
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 960.0f, 1.0f);
        break;

    case TE_BFG_LASER:
        if (efx_on) {
            static const float bfg_rgb[3] = { 0.28f, 1.0f, 0.35f };
            static uint32_t bfg_laser_seq;
            CL_EnhancedFX_UpdateColoredLightningBeam(0x4000 + (int)(bfg_laser_seq++ & 63u), te.pos1, te.pos2, bfg_rgb);
        } else {
            CL_ParseLaser(0xd0d1d2d3);
        }
        break;

    case TE_BFG_ZAP:
        if (efx_on) {
            static const float bfg_rgb[3] = { 0.28f, 1.0f, 0.35f };
            static uint32_t bfg_zap_seq;
            CL_EnhancedFX_UpdateColoredLightningBeam(0x4100 + (int)(bfg_zap_seq++ & 63u), te.pos1, te.pos2, bfg_rgb);
            CL_EnhancedFX_SpawnExplosion(te.pos2, CL_FX_EXPLO_BFG, 0.85f, NULL);
        } else {
            CL_ParseLaser(0xd0d1d2d3);
            CL_BFGExplosion(te.pos2);
        }
        break;

    case TE_BUBBLETRAIL:
        if (efx_on)
            CL_EnhancedFX_SpawnBubbleTrail(te.pos1, te.pos2, false);
        else
            CL_BubbleTrail(te.pos1, te.pos2);
        break;

    case TE_PARASITE_ATTACK:
    case TE_MEDIC_CABLE_ATTACK:
        VectorClear(te.offset);
        te.entity2 = 0;
        CL_ParseBeam(cl_mod_parasite_segment);
        break;

    case TE_BOSSTPORT:          // boss teleporting to station
        if (efx_on)
            CL_EnhancedFX_SpawnTeleporter(te.pos1, CL_FX_TELEPORT_BOSS);
        else
            CL_BigTeleportParticles(te.pos1);
        S_StartSound(te.pos1, 0, 0, S_RegisterSound("misc/bigtele.wav"), 1, ATTN_NONE, 0);
        break;

    case TE_GRAPPLE_CABLE:
        te.entity2 = 0;
        CL_ParseBeam(cl_mod_grapple_cable);
        break;

    case TE_WELDING_SPARKS:
        if (efx_on)
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_WELDING, te.color, te.count, 0);
        else
            CL_ParticleEffect2(te.pos1, te.dir, te.color, te.count);

        ex = CL_AllocExplosion();
        VectorCopy(te.pos1, ex->ent.origin);
        ex->type = efx_on ? ex_light : ex_flash;
        // note to self
        // we need a better no draw flag
        ex->ent.flags = RF_BEAM | RF_NOSHADOW;
        ex->start = cl.servertime - CL_FRAMETIME;
        ex->light = 100 + (Q_rand() % 75);
        VectorSet(ex->lightcolor, 1.0f, 1.0f, 0.3f);
        ex->ent.model = cl_mod_flash;
        ex->frames = 2;
        break;

    case TE_GREENBLOOD:
        if (Com_GameIsBlendo())
            CL_BlendoBloodHit(te.pos1, te.dir, true, 5);
        else if (efx_on)
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_GREENBLOOD, 0xdf, 30, 0);
        else
            CL_ParticleEffect2(te.pos1, te.dir, 0xdf, 30);
        break;

    case TE_TUNNEL_SPARKS:
        if (efx_on)
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, te.color, te.count, 3);
        else
            CL_ParticleEffect3(te.pos1, te.dir, te.color, te.count);
        break;

    case TE_FLAME:
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_FLAME_STREAM, 0xe0, 20, 1.0f, 0.0f);
        else
            CL_ParticleSteamEffect(te.pos1, te.dir, 0xe0, 28, 80);
        CL_ColorFlash(te.pos1, 0, 140, 1.0f, 0.45f, 0.10f);
        break;

    case TE_LIGHTNING:
        if (Com_GameIsHeretic2()) {
            H2_CL_ParseEffectBridge(te.entity1, te.entity2, te.pos1, te.pos2);
            break;
        }
        VectorClear(te.offset);
        CL_ParseBeam(cl_mod_lightning);
        break;

    case TE_DEBUGTRAIL:
        if (efx_on && Com_GameIsSiN()) {
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.pos2, CL_FX_SPECIAL_ENERGY_BEAM,
                                       CL_FX_PACK_RGB(255, 72, 48), 16, 1.0f, 0.0f);
        } else if (efx_on && Com_GameIsSoF()) {
            /* R-22 Microwave Pulse Gun thermal/distortion beam */
            static const float mpg_rgb[3] = { 0.82f, 0.65f, 1.0f };
            static uint32_t mpg_seq;
            CL_EnhancedFX_UpdateEnergyBeam(0x5200 + (int)(mpg_seq++ & 15u), te.pos1, te.pos2, mpg_rgb, 3.2f, true);
        } else if (efx_on && Com_GameIsAnachronox()) {
            /* PAL-18 Arc Zap / MysTech Ion Surge electric arc */
            static const float ion_rgb[3] = { 0.32f, 0.86f, 1.0f };
            static uint32_t ion_seq;
            CL_EnhancedFX_UpdateColoredLightningBeam(0x5300 + (int)(ion_seq++ & 15u), te.pos1, te.pos2, ion_rgb);
        } else {
            CL_DebugTrail(te.pos1, te.pos2);
        }
        break;

    case TE_PLAIN_EXPLOSION:
        if (Com_GameIsBlendo()) {
            CL_BlendoExplosion(te.pos1, 0.0f, false, true, false);
            if (cl_sfx_rockexp)
                S_StartSound(te.pos1, 0, 0, cl_sfx_rockexp, 1, ATTN_NORM, 0);
            break;
        }
        ex = CL_PlainExplosion();
        if (efx_on) {
            ex->type = ex_light;
            CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_PLAIN, 0.95f, NULL);
        }
        break;

    case TE_FLASHLIGHT:
        CL_Flashlight(te.entity1, te.pos1);
        break;

    case TE_FORCEWALL:
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.pos2, CL_FX_SPECIAL_FORCEWALL, te.color, 16, 1.0f, 0.0f);
        else
            CL_ForceWall(te.pos1, te.pos2, te.color);
        break;

    case TE_HEATBEAM:
        VectorSet(te.offset, 2, 7, -3);
        CL_ParsePlayerBeam(cl_mod_heatbeam);
        break;

    case TE_MONSTER_HEATBEAM:
        VectorClear(te.offset);
        CL_ParsePlayerBeam(cl_mod_heatbeam);
        break;

    case TE_HEATBEAM_SPARKS:
        if (Com_GameIsBlendo() && Com_ActiveGameProfile() && !Q_stricmp(Com_ActiveGameProfile()->key, "tfol")) {
            CL_BlendoHeartParticles(te.pos1, te.dir);
            break;
        }
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_HEATBEAM_SPARKS, 0x8, 50, 60.0f, 0.0f);
        else
            CL_ParticleSteamEffect(te.pos1, te.dir, 0x8, 50, 60);
        S_StartSound(te.pos1,  0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
        break;

    case TE_HEATBEAM_STEAM:
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_STEAM, 0xE0, 20, 60.0f, 0.0f);
        else
            CL_ParticleSteamEffect(te.pos1, te.dir, 0xE0, 20, 60);
        S_StartSound(te.pos1,  0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
        break;

    case TE_STEAM:
        CL_ParseSteam();
        break;

    case TE_BUBBLETRAIL2:
        if (efx_on)
            CL_EnhancedFX_SpawnBubbleTrail(te.pos1, te.pos2, true);
        else
            CL_BubbleTrail2(te.pos1, te.pos2, 8);
        S_StartSound(te.pos1,  0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
        break;

    case TE_MOREBLOOD:
        if (Com_GameIsBlendo())
            CL_BlendoBloodHit(te.pos1, te.dir, false, 16);
        else if (efx_on)
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_BLOOD, 0xe8, 200, 1);
        else
            CL_ParticleEffect(te.pos1, te.dir, 0xe8, 250);
        break;

    case TE_CHAINFIST_SMOKE:
        VectorSet(te.dir, 0, 0, 1);
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_CHAINFIST_SMOKE, 0, 20, 20.0f, 0.0f);
        else
            CL_ParticleSmokeEffect(te.pos1, te.dir, 0, 20, 20);
        break;

    case TE_ELECTRIC_SPARKS:
        if (Com_GameIsBlendo()) {
            CL_BlendoElectricSparks(te.pos1, te.dir);
            break;
        }
        if (efx_on)
            CL_EnhancedFX_SpawnImpact(te.pos1, te.dir, CL_FX_IMPACT_SPARKS, 0x75, 40, 2);
        else
            CL_ParticleEffect(te.pos1, te.dir, 0x75, 40);
        //FIXME : replace or remove this sound
        S_StartSound(te.pos1, 0, 0, cl_sfx_lashit, 1, ATTN_NORM, 0);
        break;

    case TE_TRACKER_EXPLOSION:
        CL_ColorFlash(te.pos1, 0, 150, -1, -1, -1);
        if (efx_on)
            CL_EnhancedFX_SpawnExplosion(te.pos1, CL_FX_EXPLO_TRACKER, 1.0f, NULL);
        else
            CL_ColorExplosionParticles(te.pos1, 0, 1);
        S_StartSound(te.pos1, 0, 0, cl_sfx_disrexp, 1, ATTN_NORM, 0);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 640.0f, 0.80f);
        break;

    case TE_TELEPORT_EFFECT:
    case TE_DBALL_GOAL:
        if (efx_on)
            CL_EnhancedFX_SpawnTeleporter(te.pos1, CL_FX_TELEPORT_PLAYER);
        else
            CL_TeleportParticles(te.pos1);
        break;

    case TE_WIDOWBEAMOUT:
        if (efx_on) {
            CL_ColorFlash(te.pos1, 0, 320, 0.95f, 0.72f, 0.25f);
            CL_EnhancedFX_SpawnSpecial(te.pos1, vec3_origin, CL_FX_SPECIAL_WIDOW_BEAMOUT, 0, 32, 1.0f, 0.0f);
        } else {
            CL_ParseWidow();
        }
        break;

    case TE_NUKEBLAST:
        if (efx_on) {
            CL_ColorFlash(te.pos1, 0, 720, 1.0f, 0.65f, 0.22f);
            CL_EnhancedFX_SpawnSpecial(te.pos1, vec3_origin, CL_FX_SPECIAL_NUKEBLAST, 0, 64, 2.0f, 0.0f);
        } else {
            CL_ParseNuke();
        }
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 1400.0f, 1.0f);
        break;

    case TE_WIDOWSPLASH:
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, vec3_origin, CL_FX_SPECIAL_WIDOW_SPLASH, 0, 48, 1.4f, 0.0f);
        else
            CL_WidowSplash();
        break;

    case TE_BERSERK_SLAM:
        if (efx_on)
            CL_EnhancedFX_SpawnSpecial(te.pos1, te.dir, CL_FX_SPECIAL_BERSERK_SLAM, 0, 48, 1.2f, 0.0f);
        else
            CL_BerserkSlamParticles(te.pos1, te.dir);
        IN_Gamepad_HapticExplosion(Distance(te.pos1, cl.refdef.vieworg), 520.0f, 0.85f);

        ex = CL_AllocExplosion();
        VectorCopy(te.pos1, ex->ent.origin);
        dirtoangles(ex->ent.angles);
        ex->type = efx_on ? ex_light : ex_misc;
        ex->ent.model = cl_mod_explode;
        ex->ent.flags = RF_FULLBRIGHT | RF_TRANSLUCENT | RF_NOSHADOW;
        VectorSet(ex->ent.scale, 3.0f, 3.0f, 3.0f);
        ex->ent.skinnum = 2;
        ex->start = cl.servertime - CL_FRAMETIME;
        ex->light = 550;
        VectorSet(ex->lightcolor, 0.19f, 0.41f, 0.75f);
        ex->frames = 4;
        break;

    case TE_GRAPPLE_CABLE_2:
        VectorSet(te.offset, 9, 12, -3);
        CL_ParsePlayerBeam(cl_mod_grapple_cable);
        break;

    case TE_LIGHTNING_BEAM:
        VectorSet(te.offset, 0, 12, -12);
        CL_ParsePlayerBeam(cl_mod_lightning);
        break;

    case TE_POWER_SPLASH:
        if (efx_on) {
            if ((unsigned)te.entity1 < cl.csr.max_edicts) {
                centity_t *pent = &cl_entities[te.entity1];
                if (pent->serverframe == cl.frame.number) {
                    vec3_t mid, porg;
                    VectorAvg(pent->mins, pent->maxs, mid);
                    VectorAdd(pent->current.origin, mid, porg);
                    float rscale = pent->radius > 8.0f ? (pent->radius / 32.0f) : 1.0f;
                    CL_EnhancedFX_SpawnSpecial(porg, vec3_origin, CL_FX_SPECIAL_POWER_SPLASH_SHELL,
                                               0xd0, 48, rscale, 0.0f);
                }
            }
        } else {
            CL_PowerSplash();
        }
        break;

    case TE_DAMAGE_DEALT:
        if (te.count > 0) {
            CL_AddHitMarkerEx(te.count);
            IN_Gamepad_RumbleFull(0.08f, 0.24f, 0.0f, 0.14f, 45);
        }
        break;

    default:
        Com_Error(ERR_DROP, "%s: bad type", __func__);
    }
}

/*
=================
CL_AddTEnts
=================
*/
void CL_AddTEnts(void)
{
    CL_AddBeams();
    CL_AddPlayerBeams();
    CL_AddExplosions();
    CL_ProcessSustain();
    CL_AddLasers();
}

/*
=================
CL_ClearTEnts
=================
*/
void CL_ClearTEnts(void)
{
    cl_kmq2_rail_rgb_valid = false;
    CL_ClearBeams();
    CL_ClearExplosions();
    CL_ClearLasers();
    CL_ClearSustains();
    if (Com_GameIsHeretic2())
        H2_CL_ClearState();
}

void CL_InitTEnts(void)
{
    cl_muzzleflashes = Cvar_Get("cl_muzzleflashes", "1", 0);
    cl_railtrail_type = Cvar_Get("cl_railtrail_type", "0", 0);
    cl_railtrail_time = Cvar_Get("cl_railtrail_time", "1.0", 0);
    cl_railtrail_time->changed = cl_timeout_changed;
    cl_railtrail_time->changed(cl_railtrail_time);
    cl_railcore_color = Cvar_Get("cl_railcore_color", "red", 0);
    cl_railcore_color->changed = cl_railcore_color_changed;
    cl_railcore_color->generator = Com_Color_g;
    cl_railcore_color_changed(cl_railcore_color);
    cl_railcore_width = Cvar_Get("cl_railcore_width", "2", 0);
    cl_railspiral_color = Cvar_Get("cl_railspiral_color", "blue", 0);
    cl_railspiral_color->changed = cl_railspiral_color_changed;
    cl_railspiral_color->generator = Com_Color_g;
    cl_railspiral_color_changed(cl_railspiral_color);
    cl_railspiral_radius = Cvar_Get("cl_railspiral_radius", "3", 0);
    cl_compass_time = Cvar_Get("cl_compass_time", "10", 0);
}
