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
// cl_ents.c -- entity parsing and management

#include "client.h"
#include "client/comp_mp.h"
#include "client/enhanced_effects.h"
#include "common/comp_policy.h"
#include "client/gamepad.h"
#include "client/liquid_splash.h"
#include "client/pickup_visibility.h"
#include "sound/qal_hotplug.h"
#include "kingpin_client.h"
#include "client/heretic2_client.h"
#include "common/game_profile.h"
#include "q1/q1_client.h"
#include "renderer/player_visibility.h"
#include "shared/kmq2_game.h"

extern qhandle_t cl_mod_powerscreen;
extern qhandle_t cl_mod_laser;
extern qhandle_t cl_mod_dmspot;
extern qhandle_t cl_img_flare;

#define FLASHLIGHT_CLASSIC_DISTANCE         256.0f
#define FLASHLIGHT_SHADOW_DISTANCE          1024.0f
#define FLASHLIGHT_SHADOW_RADIUS            1024.0f
#define FLASHLIGHT_SHADOW_INTENSITY         6.0f
#define FLASHLIGHT_SHADOW_RESOLUTION        512
#define FLASHLIGHT_SHADOW_CONE_ANGLE        24.0f
#define FLASHLIGHT_TORSO_FORWARD_OFFSET     4.0f
#define FLASHLIGHT_TORSO_DOWN_OFFSET        18.0f
#define FLASHLIGHT_TORSO_IDLE_BREATH_SPEED  0.0017f
#define FLASHLIGHT_TORSO_IDLE_RIGHT         0.10f
#define FLASHLIGHT_TORSO_IDLE_UP            0.30f
#define FLASHLIGHT_TORSO_IDLE_FORWARD       0.48f
#define FLASHLIGHT_TORSO_IDLE_AIM_RIGHT     0.0020f
#define FLASHLIGHT_TORSO_IDLE_AIM_UP        0.0060f
#define FLASHLIGHT_TORSO_BOB_RIGHT          1.45f
#define FLASHLIGHT_TORSO_BOB_UP             1.10f
#define FLASHLIGHT_TORSO_BOB_FORWARD        0.65f
#define FLASHLIGHT_TORSO_BOB_SPEED          0.0080f
#define FLASHLIGHT_TORSO_BOB_SPEED_RUN      0.0060f
#define FLASHLIGHT_TORSO_DAMAGE_BOB_SPEED   0.026f
#define FLASHLIGHT_TORSO_DAMAGE_BOB_SCALE   0.45f
#define FLASHLIGHT_TORSO_DAMAGE_SHARPEN_SCALE 0.60f
#define FLASHLIGHT_TORSO_DAMAGE_AIM_RIGHT   0.0060f
#define FLASHLIGHT_TORSO_DAMAGE_AIM_UP      0.0080f
#define FLASHLIGHT_TORSO_AIM_RIGHT          0.0100f
#define FLASHLIGHT_TORSO_AIM_UP             0.0080f

static bool CL_FlashlightTorsoMotionAllowed(void)
{
    if (info_bobskip && info_bobskip->integer)
        return false;

    pmtype_t pm_type = cl.frame.ps.pmove.pm_type;
    if (pm_type == PM_SPECTATOR || pm_type == PM_FREEZE)
        return false;

    return pm_type < PM_DEAD;
}

static float CL_FlashlightTorsoSwayScale(void)
{
    if (!cl_flashlight_torso_sway)
        return 1.0f;

    return Q_clipf(cl_flashlight_torso_sway->value, 0.0f, 2.0f);
}

static float CL_FlashlightMovementScale(void)
{
    vec3_t velocity;

    if (!CL_FlashlightTorsoMotionAllowed())
        return 0.0f;

    if (!cls.demo.playback && cl_predict && cl_predict->integer &&
        !(cl.frame.ps.pmove.pm_flags & PMF_NO_PREDICTION)) {
        VectorCopy(cl.predicted_velocity, velocity);
    } else {
        VectorCopy(cl.frame.ps.pmove.velocity, velocity);
    }

    velocity[2] = 0.0f;
    float scale = Q_clipf(VectorLength(velocity) / 320.0f, 0.0f, 1.0f);
    if (!(cl.frame.ps.pmove.pm_flags & PMF_ON_GROUND))
        scale *= 0.35f;

    return scale;
}

static float CL_FlashlightDamageScale(void)
{
    if (!CL_FlashlightTorsoMotionAllowed())
        return 0.0f;

    float damage = Q_clipf(cl.refdef.damage_blend[3] * 1.75f, 0.0f, 1.0f);
    int health = cl.frame.ps.stats[STAT_HEALTH];

    if (health > 0 && health < 60) {
        float low_health = ((60.0f - (float)health) / 60.0f) * 0.35f;
        if (low_health > damage)
            damage = low_health;
    }

    return damage;
}

static void CL_ApplyFlashlightTorsoMotion(vec3_t origin, vec3_t direction)
{
    float sway_scale = CL_FlashlightTorsoSwayScale();
    float movement = CL_FlashlightMovementScale();
    float damage = CL_FlashlightDamageScale();

    if (sway_scale <= 0.0f || !CL_FlashlightTorsoMotionAllowed())
        return;

    float breath_phase = (float)cl.time * FLASHLIGHT_TORSO_IDLE_BREATH_SPEED;
    float breath = sinf(breath_phase);
    float breath_side = sinf(breath_phase * 0.50f + 0.85f);
    float bob_phase = (float)cl.time *
        (FLASHLIGHT_TORSO_BOB_SPEED + FLASHLIGHT_TORSO_BOB_SPEED_RUN * movement);
    float damage_phase = (float)cl.time * FLASHLIGHT_TORSO_DAMAGE_BOB_SPEED;
    float stride = movement * (1.0f + damage * FLASHLIGHT_TORSO_DAMAGE_BOB_SCALE);
    float sharp = damage * (0.40f + movement * FLASHLIGHT_TORSO_DAMAGE_SHARPEN_SCALE);
    float side_wave = sinf(bob_phase);
    float lift_wave = 0.5f - 0.5f * cosf(bob_phase * 2.0f);

    float right = breath_side * FLASHLIGHT_TORSO_IDLE_RIGHT +
        side_wave * FLASHLIGHT_TORSO_BOB_RIGHT * stride +
        sinf(damage_phase + 0.65f) * FLASHLIGHT_TORSO_BOB_RIGHT * 0.40f * sharp;
    float up = breath * FLASHLIGHT_TORSO_IDLE_UP +
        (lift_wave - 0.45f) * FLASHLIGHT_TORSO_BOB_UP * stride +
        sinf(damage_phase) * FLASHLIGHT_TORSO_BOB_UP * 0.65f * sharp;
    float forward = breath * FLASHLIGHT_TORSO_IDLE_FORWARD +
        cosf(bob_phase) * FLASHLIGHT_TORSO_BOB_FORWARD * stride +
        cosf(damage_phase * 0.70f) * FLASHLIGHT_TORSO_BOB_FORWARD * 0.50f * sharp -
        damage * 0.25f;
    float aim_right = breath_side * FLASHLIGHT_TORSO_IDLE_AIM_RIGHT +
        right * FLASHLIGHT_TORSO_AIM_RIGHT +
        sinf(damage_phase + 1.15f) * sharp * FLASHLIGHT_TORSO_DAMAGE_AIM_RIGHT;
    float aim_up = breath * FLASHLIGHT_TORSO_IDLE_AIM_UP +
        up * FLASHLIGHT_TORSO_AIM_UP +
        sinf(damage_phase) * sharp * FLASHLIGHT_TORSO_DAMAGE_AIM_UP;

    VectorMA(origin, right * sway_scale, cl.v_right, origin);
    VectorMA(origin, up * sway_scale, cl.v_up, origin);
    VectorMA(origin, forward * sway_scale, cl.v_forward, origin);

    VectorMA(direction, aim_right * sway_scale, cl.v_right, direction);
    VectorMA(direction, aim_up * sway_scale, cl.v_up, direction);
    if (VectorNormalize(direction) <= 0.0f)
        VectorCopy(cl.v_forward, direction);
}

/*
=========================================================================

FRAME PARSING

=========================================================================
*/

// returns true if origin/angles update has been optimized out
static inline bool entity_is_optimized(const entity_state_t *state)
{
    return (cls.serverProtocol == PROTOCOL_VERSION_Q2PRO || cls.serverProtocol == PROTOCOL_VERSION_RERELEASE)
        && state->number == cl.frame.clientNum + 1
        && cl.frame.ps.pmove.pm_type < PM_DEAD;
}

static inline void
entity_update_new(centity_t *ent, const entity_state_t *state, const vec_t *origin)
{
    ent->trailcount = 1024;     // for diminishing rocket / grenade trails
    ent->gore_gib_noted = false;
    ent->flashlightfrac = 1.0f;

    // duplicate the current state so lerping doesn't hurt anything
    ent->prev = *state;
#if USE_FPS
    ent->prev_frame = state->frame;
    ent->event_frame = cl.frame.number;
#endif

// KEX
    ent->current_frame = ent->last_frame = state->frame;
    ent->frame_servertime = cl.servertime;
    ent->stair_height = 0;
    ent->stair_time = 0;
// KEX

    if (state->event == EV_PLAYER_TELEPORT ||
        state->event == EV_OTHER_TELEPORT ||
        (state->renderfx & RF_BEAM)) {
        // no lerping if teleported
        VectorCopy(origin, ent->lerp_origin);
        return;
    }

    // old_origin is valid for new entities,
    // so use it as starting point for interpolating between
    VectorCopy(state->old_origin, ent->prev.origin);
    VectorCopy(state->old_origin, ent->lerp_origin);
}

#define	MAX_STEP_CHANGE 32

static inline void
entity_update_old(centity_t *ent, const entity_state_t *state, const vec_t *origin)
{
    int event = state->event;

#if USE_FPS
    // check for new event
    if (state->event != ent->current.event)
        ent->event_frame = cl.frame.number; // new
    else if (cl.frame.number - ent->event_frame >= cl.frametime.div)
        ent->event_frame = cl.frame.number; // refreshed
    else
        event = 0; // duplicated
#endif

// KEX
    if (ent->current_frame != state->frame)
    {
        ent->current_frame = state->frame;
        ent->last_frame = ent->current.frame;
        ent->frame_servertime = cl.servertime;
    }
// KEX

    if (state->modelindex != ent->current.modelindex
        || state->modelindex2 != ent->current.modelindex2
        || state->modelindex3 != ent->current.modelindex3
        || state->modelindex4 != ent->current.modelindex4
        || event == EV_PLAYER_TELEPORT
        || event == EV_OTHER_TELEPORT
        || fabsf(origin[0] - ent->current.origin[0]) > 512
        || fabsf(origin[1] - ent->current.origin[1]) > 512
        || fabsf(origin[2] - ent->current.origin[2]) > 512
        || cl_nolerp->integer == 1) {
        // some data changes will force no lerping
        ent->trailcount = 1024;     // for diminishing rocket / grenade trails
        ent->gore_gib_noted = false;
        ent->flashlightfrac = 1.0f;

        // duplicate the current state so lerping doesn't hurt anything
        ent->prev = *state;
#if USE_FPS
        ent->prev_frame = state->frame;
#endif
        // no lerping if teleported or morphed
        VectorCopy(origin, ent->lerp_origin);
        ent->stair_height = 0;
        ent->stair_time = 0;
        return;
    }

#if USE_FPS
    // start alias model animation
    if (state->frame != ent->current.frame) {
        ent->prev_frame = ent->current.frame;
        ent->anim_start = cl.servertime - cl.frametime.time;
    }
#endif

    // shuffle the last state to previous
    ent->prev = ent->current;

    // stair interpolation support; this is only
    // necessary for > 10 fps
    if (cl.frametime.time != 100 && (state->renderfx & RF_STAIR_STEP)) {
        float step = origin[2] - ent->current.origin[2];
        float abs_step = fabsf(step);
        if (abs_step > 1.0f && abs_step <= MAX_STEP_CHANGE) {
            // Code below adapted from Q3A.
            // check for stepping up before a previous step is completed
            unsigned delta = cls.realtime - ent->stair_time;
            float old_step;
            if (delta < STEP_TIME) {
                old_step = ent->stair_height * (STEP_TIME - delta) * (1.f / STEP_TIME);
            } else {
                old_step = 0;
            }

            // add this amount and pre-advance prev.z so Z interpolation is driven
            // smoothly by stair_height without double-subtracting or freezing later Z motion
            ent->stair_height = Q_clipf(old_step + step, -MAX_STEP_CHANGE, MAX_STEP_CHANGE);
            ent->stair_time = cls.realtime;
            ent->prev.origin[2] = origin[2];
        }
    }
}

static inline bool entity_is_new(const centity_t *ent)
{
    if (!cl.oldframe.valid)
        return true;    // last received frame was invalid

    if (ent->serverframe != cl.oldframe.number)
        return true;    // wasn't in last received frame

    if (cl_nolerp->integer == 2)
        return true;    // developer option, always new

    if (cl_nolerp->integer == 3)
        return false;   // developer option, lerp from last received frame

    if (cl.oldframe.number != cl.frame.number - 1)
        return true;    // previous server frame was dropped

    return false;
}

static void parse_entity_update(const entity_state_t *state)
{
    centity_t *ent = &cl_entities[state->number];
    const vec_t *origin;
    vec3_t origin_v;

    // if entity is solid, decode mins/maxs and add to the list
    if (state->solid && state->number != cl.frame.clientNum + 1
        && cl.numSolidEntities < MAX_PACKET_ENTITIES)
        cl.solidEntities[cl.numSolidEntities++] = ent;

    if (state->solid && state->solid != PACKED_BSP) {
        q2proto_client_unpack_solid(&cls.q2proto_ctx, state->solid, ent->mins, ent->maxs);
        ent->radius = Distance(ent->maxs, ent->mins) * 0.5f;
    } else {
        VectorClear(ent->mins);
        VectorClear(ent->maxs);
        ent->radius = 0;
    }

    // work around Q2PRO server bandwidth optimization
    if (entity_is_optimized(state)) {
        VectorCopy(cl.frame.ps.pmove.origin, origin_v);
        origin = origin_v;
    } else {
        origin = state->origin;
    }

    if (entity_is_new(ent)) {
        // wasn't in last update, so initialize some things
        entity_update_new(ent, state, origin);
    } else {
        entity_update_old(ent, state, origin);
    }

    ent->serverframe = cl.frame.number;
    ent->current = *state;
    if (!(state->effects & (EF_GIB | EF_GREENGIB)))
        ent->gore_gib_noted = false;

    // work around Q2PRO server bandwidth optimization
    if (entity_is_optimized(state)) {
        Com_PlayerToEntityState(&cl.frame.ps, &ent->current);
    }
}

// an entity has just been parsed that has an event value
static void parse_entity_event(int number)
{
    const centity_t *cent = &cl_entities[number];
    const bool efx_on = R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo();

    if (CL_FRAMESYNC) {
        // EF_TELEPORTER acts like an event, but is not cleared each frame
        if (cent->current.effects & EF_TELEPORTER) {
            if (efx_on)
                CL_EnhancedFX_SpawnTeleporter(cent->current.origin, CL_FX_TELEPORT_PAD);
            else
                CL_TeleporterParticles(cent->current.origin);
        }

        if (cent->current.effects & EF_TELEPORTER2) {
            if (efx_on)
                CL_EnhancedFX_SpawnTeleporter(cent->current.origin, CL_FX_TELEPORT_PAD2);
            else
                CL_TeleporterParticles2(cent->current.origin);
        }

        if (cent->current.effects & EF_BARREL_EXPLODING) {
            if (efx_on)
                CL_EnhancedFX_SpawnSpecial(cent->current.origin, vec3_origin, CL_FX_SPECIAL_BARREL_VENT, 0, 16, 1.0f, 0.0f);
            else
                CL_BarrelExplodingParticles(cent->current.origin);
        }
    }

#if USE_FPS
    if (cent->event_frame != cl.frame.number)
        return;
#endif

    if (Com_GameIsKingpin()) {
        CL_KP_EntityEvent(number);
        return;
    }

    if (Com_GameIsKMQ2()) {
        switch (cent->current.event) {
        case KMQ2_EV_LOUDSTEP:
        case KMQ2_EV_SLOSH:
        case KMQ2_EV_WADE:
        case KMQ2_EV_WADE_MUD:
        case KMQ2_EV_CLIMB_LADDER:
        case KMQ2_EV_PLAYER_TELEPORT2:
            CL_BlendoPlayEventSound(cent->current.event, number);
            return;
        default:
            break;
        }
    }

    switch (cent->current.event) {
    case EV_ITEM_RESPAWN:
        S_StartSound(NULL, number, CHAN_WEAPON, S_RegisterSound("items/respawn1.wav"), 1, ATTN_IDLE, 0);
        if (efx_on)
            CL_EnhancedFX_SpawnTeleporter(cent->current.origin, CL_FX_TELEPORT_ITEM_RESPAWN);
        else
            CL_ItemRespawnParticles(cent->current.origin);
        break;
    case EV_PLAYER_TELEPORT:
        S_StartSound(NULL, number, CHAN_WEAPON, S_RegisterSound("misc/tele1.wav"), 1, ATTN_IDLE, 0);
        if (efx_on)
            CL_EnhancedFX_SpawnTeleporter(cent->current.origin, CL_FX_TELEPORT_PLAYER);
        else
            CL_TeleportParticles(cent->current.origin);
        break;
    case EV_FOOTSTEP:
        if (cl_footsteps->integer)
            CL_PlayFootstepSfx(-1, number, 1.0f, ATTN_NORM);
        break;
    case EV_OTHER_FOOTSTEP:
        if (Com_ActiveGameProfile() && !Q_stricmp(Com_ActiveGameProfile()->key, "tfol")) {
            S_StartSound(NULL, number, CHAN_BODY, S_RegisterSound("player/land0.wav"), 1.0f, ATTN_NORM, 0);
        } else if (cl.csr.extended && cl_footsteps->integer) {
            CL_PlayFootstepSfx(-1, number, 0.5f, ATTN_IDLE);
        }
        break;
    case EV_LADDER_STEP:
        if (cl.csr.extended && cl_footsteps->integer)
            CL_PlayFootstepSfx(FOOTSTEP_ID_LADDER, number, 0.5f, ATTN_IDLE);
        break;
    case EV_FALLSHORT:
        S_StartSound(NULL, number, CHAN_AUTO, S_RegisterSound("player/land1.wav"), 1, ATTN_NORM, 0);
        if (number == cl.frame.clientNum + 1)
            IN_Gamepad_HapticLanding(0.32f);
        break;
    case EV_FALL:
        S_StartSound(NULL, number, CHAN_AUTO, S_RegisterSound("*fall2.wav"), 1, ATTN_NORM, 0);
        if (number == cl.frame.clientNum + 1)
            IN_Gamepad_HapticLanding(0.65f);
        break;
    case EV_FALLFAR:
        S_StartSound(NULL, number, CHAN_AUTO, S_RegisterSound("*fall1.wav"), 1, ATTN_NORM, 0);
        if (number == cl.frame.clientNum + 1)
            IN_Gamepad_HapticLanding(1.0f);
        break;
    }
}

static void set_active_state(void)
{
    cls.state = ca_active;
    Cbuf_ExecuteDeferred(&cmd_buffer);

    cl.serverdelta = cl.frame.number ? Q_align_down(cl.frame.number, CL_FRAMEDIV) : 0;
    cl.time = cl.servertime = 0; // set time, needed for demos
#if USE_FPS
    cl.keytime = cl.keyservertime = 0;
    cl.keyframe = cl.frame; // initialize keyframe to make sure it's valid
#endif

    // initialize oldframe so lerping doesn't hurt anything
    cl.oldframe.valid = false;
    cl.oldframe.ps = cl.frame.ps;
#if USE_FPS
    cl.oldkeyframe.valid = false;
    cl.oldkeyframe.ps = cl.keyframe.ps;
#endif

    cl.frameflags = 0;
    cl.initialSeq = cls.netchan.outgoing_sequence;

    if (cls.demo.playback) {
        // init some demo things
        CL_FirstDemoFrame();
    } else {
        // set initial cl.predicted_origin and cl.predicted_angles
        VectorCopy(cl.frame.ps.pmove.origin, cl.predicted_origin);
        VectorCopy(cl.frame.ps.pmove.velocity, cl.predicted_velocity);
        if (cl.frame.ps.pmove.pm_type < PM_DEAD &&
            cls.serverProtocol > PROTOCOL_VERSION_DEFAULT) {
            // enhanced servers don't send viewangles
            CL_PredictAngles();
        } else {
            // just use what server provided
            VectorCopy(cl.frame.ps.viewangles, cl.predicted_angles);
        }
        Vector4Copy(cl.frame.ps.screen_blend, cl.predicted_screen_blend);
        cl.predicted_rdflags = cl.frame.ps.rdflags;
        cl.current_viewheight = cl.prev_viewheight = cl.frame.ps.pmove.viewheight;
    }

    cl.viewheight_change_time = 0;

    cl.last_groundentity = NULL;
    memset(&cl.last_groundplane, 0, sizeof(cl.last_groundplane));

    SCR_EndLoadingPlaque();     // get rid of loading plaque
    SCR_LagClear();
    Con_Close(false);           // get rid of connection screen

    CL_CheckForPause();

    CL_UpdateFrameTimes();

    IN_Activate();

    if (!cls.demo.playback) {
        EXEC_TRIGGER(cl_beginmapcmd);
        Cmd_ExecTrigger("#cl_enterlevel");
    }
}

static void
check_player_lerp(server_frame_t *oldframe, server_frame_t *frame, int framediv)
{
    player_state_t *ps, *ops;
    const centity_t *ent;
    int oldnum;

    // find states to interpolate between
    ps = &frame->ps;
    ops = &oldframe->ps;

    // no lerping if previous frame was dropped or invalid
    if (!oldframe->valid)
        goto dup;

    oldnum = frame->number - framediv;
    if (oldframe->number != oldnum)
        goto dup;

    // no lerping if player entity was teleported (origin check)
    if (fabsf(ops->pmove.origin[0] - ps->pmove.origin[0]) > 256 ||
        fabsf(ops->pmove.origin[1] - ps->pmove.origin[1]) > 256 ||
        fabsf(ops->pmove.origin[2] - ps->pmove.origin[2]) > 256) {
        goto dup;
    }

    // no lerping if player entity was teleported (event check)
    if (frame->clientNum >= 0) {
        ent = &cl_entities[frame->clientNum + 1];
        if (ent->serverframe > oldnum &&
            ent->serverframe <= frame->number &&
#if USE_FPS
            ent->event_frame > oldnum &&
            ent->event_frame <= frame->number &&
#endif
            (ent->current.event == EV_PLAYER_TELEPORT
             || ent->current.event == EV_OTHER_TELEPORT)) {
            goto dup;
        }
    }

    // no lerping if teleport bit was flipped
    if (!cl.csr.extended && (ops->pmove.pm_flags ^ ps->pmove.pm_flags) & PMF_TELEPORT_BIT)
        goto dup;

    if (cl.csr.extended && cl.game_api != Q2PROTO_GAME_RERELEASE && !Com_GameIsKMQ2() &&
        (ops->rdflags ^ ps->rdflags) & RDF_TELEPORT_BIT)
        goto dup;

    // no lerping when entering or leaving PM_FREEZE (intermission / level-exit camera jump)
    if ((ops->pmove.pm_type == PM_FREEZE) != (ps->pmove.pm_type == PM_FREEZE))
        goto dup;

    // no lerping if POV number changed
    if (oldframe->clientNum != frame->clientNum)
        goto dup;

    // developer option
    if (cl_nolerp->integer == 1)
        goto dup;

    return;

dup:
    // duplicate the current state so lerping doesn't hurt anything
    *ops = *ps;
}

/*
==================
CL_DeltaFrame

A valid frame has been parsed.
==================
*/
void CL_DeltaFrame(void)
{
    centity_t           *ent;
    int                 i, j;
    int                 framenum;
    int                 prevstate = cls.state;

    // getting a valid frame message ends the connection process
    if (cls.state == ca_precached)
        set_active_state();

    // set server time
    framenum = cl.frame.number - cl.serverdelta;

    if (framenum < 0)
        Com_Error(ERR_DROP, "%s: server time went backwards", __func__);

    if (CL_FRAMETIME && framenum > INT_MAX / CL_FRAMETIME)
        Com_Error(ERR_DROP, "%s: server time overflowed", __func__);

    cl.servertime = framenum * CL_FRAMETIME;
#if USE_FPS
    cl.keyservertime = (framenum / cl.frametime.div) * BASE_FRAMETIME;
#endif

    // rebuild the list of solid entities for this frame
    cl.numSolidEntities = 0;

    // initialize position of the player's own entity from playerstate.
    // this is needed in situations when player entity is invisible, but
    // server sends an effect referencing it's origin (such as MZ_LOGIN, etc)
    if (cl.frame.clientNum >= 0) {
        ent = &cl_entities[cl.frame.clientNum + 1];
        Com_PlayerToEntityState(&cl.frame.ps, &ent->current);
    }

    // set current and prev, unpack solid, etc
    for (i = 0; i < cl.frame.numEntities; i++) {
        j = (cl.frame.firstEntity + i) & PARSE_ENTITIES_MASK;
        parse_entity_update(&cl.entityStates[j]);
    }

    // fire events. due to footstep tracing this must be after updating entities.
    for (i = 0; i < cl.frame.numEntities; i++) {
        j = (cl.frame.firstEntity + i) & PARSE_ENTITIES_MASK;
        parse_entity_event(cl.entityStates[j].number);
    }

    if (cls.demo.recording && !cls.demo.paused && !cls.demo.seeking && CL_FRAMESYNC) {
        CL_EmitDemoFrame();
    }

    if (prevstate == ca_precached)
        CL_GTV_Resume();
    else
        CL_GTV_EmitFrame();

    if (cls.demo.playback) {
        // this delta has nothing to do with local viewangles,
        // clear it to avoid interfering with demo freelook hack
        VectorClear(cl.frame.ps.pmove.delta_angles);
    }

    if (cl.oldframe.ps.pmove.pm_type != cl.frame.ps.pmove.pm_type) {
        IN_Activate();
    }

    check_player_lerp(&cl.oldframe, &cl.frame, 1);

#if USE_FPS
    if (CL_FRAMESYNC)
        check_player_lerp(&cl.oldkeyframe, &cl.keyframe, cl.frametime.div);
#endif

    CL_CheckPredictionError();

    SCR_SetCrosshairColor();
}

#if USE_DEBUG
// for debugging problems when out-of-date entity origin is referenced
void CL_CheckEntityPresent(int entnum, const char *what)
{
    const centity_t *e;

    if (entnum == cl.frame.clientNum + 1) {
        return; // player entity = current
    }

    e = &cl_entities[entnum];
    if (e->serverframe == cl.frame.number) {
        return; // current
    }

    if (e->serverframe) {
        Com_LPrintf(PRINT_DEVELOPER,
                    "SERVER BUG: %s on entity %d last seen %d frames ago\n",
                    what, entnum, cl.frame.number - e->serverframe);
    } else {
        Com_LPrintf(PRINT_DEVELOPER,
                    "SERVER BUG: %s on entity %d never seen before\n",
                    what, entnum);
    }
}
#endif


/*
==========================================================================

INTERPOLATE BETWEEN FRAMES TO GET RENDERING PARAMS

==========================================================================
*/

static float lerp_entity_alpha(const centity_t *ent)
{
    float prev = ent->prev.alpha;
    float curr = ent->current.alpha;

    // no lerping from/to default alpha
    if (prev && curr)
        return prev + cl.lerpfrac * (curr - prev);

    return curr ? curr : 1.0f;
}

static uint32_t CL_EntityLightKey(const entity_state_t *state, effects_t effects,
                                  uint32_t source)
{
    uint32_t hash = 2166136261u;
    hash = (hash ^ 0x45464c54u) * 16777619u;
    hash = (hash ^ (state ? (uint32_t)state->number : 0u)) * 16777619u;
    hash = (hash ^ source) * 16777619u;
    hash = (hash ^ (uint32_t)effects) * 16777619u;
    hash = (hash ^ (uint32_t)(effects >> 32)) * 16777619u;
    return hash ? hash : 1u;
}

static void CL_AddEntityLightWithSource(const entity_state_t *state,
                                        effects_t effects,
                                        uint32_t source,
                                        const vec3_t org,
                                        float intensity,
                                        float r,
                                        float g,
                                        float b)
{
    V_AddLightWithKey(org, intensity, r, g, b,
                      CL_EntityLightKey(state, effects, source));
}

#define CL_AddEntityLight(state, effects, org, intensity, r, g, b) \
    CL_AddEntityLightWithSource(state, effects, __LINE__, org, intensity, r, g, b)

static bool CL_PlayerVis_EntityIsPlayer(const entity_state_t *s, int maxclients)
{
    return s && s->modelindex == MODELINDEX_PLAYER &&
           s->number >= 1 && s->number <= maxclients;
}

static bool CL_PlayerVis_EntityIsLivePlayer(const entity_state_t *s, int maxclients)
{
    if (!CL_PlayerVis_EntityIsPlayer(s, maxclients))
        return false;
    if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
        player_skinnum_t unpacked = { .skinnum = s->skinnum };
        return unpacked.poi_icon != 1;
    }
    if (s->effects & EF_GIB)
        return false;
    /* Classic Q2 player death frames (FRAME_crdeath1..FRAME_death308 = 173..197)
     * drop the world weapon (modelindex2 == 0) while the dying player still occupies
     * client slot 1..maxclients prior to respawning into the body queue. */
    if (s->modelindex2 == 0 && s->frame >= 173 && s->frame <= 197)
        return false;
    return true;
}

static uint8_t CL_PlayerVis_EntityTeam(const entity_state_t *s, bool model_based_tdm)
{
    if (!s)
        return 0u;
    if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
        player_skinnum_t unpacked = { .skinnum = s->skinnum };
        return unpacked.team_index;
    }
    const int slot = s->skinnum & 0xff;
    if (slot >= 0 && slot < MAX_CLIENTS) {
        uint8_t team = 0u;
        if (R_PlayerVis_ClassicTeamFromSkin(cl.clientinfo[slot].skin_name, &team))
            return team;
        team = CompMP_ClassifyClassicTeam(cl.clientinfo[slot].model_name,
                                          cl.clientinfo[slot].skin_name,
                                          model_based_tdm);
        if (team != 0u)
            return team;
    }
    return 0u;
}

static const entity_state_t *CL_PlayerVis_FindFramePlayer(int entnum, int maxclients)
{
    if (entnum < 1 || entnum > maxclients)
        return NULL;
    for (int pnum = 0; pnum < cl.frame.numEntities; pnum++) {
        const entity_state_t *s = &cl.entityStates[(cl.frame.firstEntity + pnum) & PARSE_ENTITIES_MASK];
        if (s->number == entnum && CL_PlayerVis_EntityIsPlayer(s, maxclients))
            return s;
    }
    return NULL;
}

static const entity_state_t *CL_PlayerVis_FindChaseTarget(int maxclients)
{
    if (maxclients <= 0)
        return NULL;
    const int chase_cs = cl.frame.ps.stats[STAT_CHASE];
    const int ps_base = cl.csr.playerskins;
    if (chase_cs < ps_base || chase_cs >= ps_base + maxclients)
        return NULL;
    if (!cl.configstrings[chase_cs][0])
        return NULL;
    const int entnum = chase_cs - ps_base + 1;
    const entity_state_t *s = CL_PlayerVis_FindFramePlayer(entnum, maxclients);
    return CL_PlayerVis_EntityIsLivePlayer(s, maxclients) ? s : NULL;
}

static r_player_vis_game_mode_t CL_PlayerVis_DetermineGameMode(int maxclients, bool *out_model_based_tdm)
{
    if (out_model_based_tdm)
        *out_model_based_tdm = false;

    if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
        int style = cl.game_style;
        if (cl.csr.gamestyle && cl.configstrings[cl.csr.gamestyle][0])
            style = Q_atoi(cl.configstrings[cl.csr.gamestyle]);
        if (style == 0)
            return (maxclients > 1) ? R_PLAYERVIS_MODE_COOP : R_PLAYERVIS_MODE_SP;
        if (style == 2)
            return R_PLAYERVIS_MODE_TDM;
        return R_PLAYERVIS_MODE_FFA;
    }

    bool any_ctf_skins = false;
    const int lim = min(maxclients, MAX_CLIENTS);
    for (int slot = 0; slot < lim; slot++) {
        uint8_t t = 0u;
        if (R_PlayerVis_ClassicTeamFromSkin(cl.clientinfo[slot].skin_name, &t)) {
            any_ctf_skins = true;
            break;
        }
    }

    static cvar_t *cv_sv_running = NULL;
    static cvar_t *cv_coop = NULL;
    static cvar_t *cv_deathmatch = NULL;
    static cvar_t *cv_ctf = NULL;
    static cvar_t *cv_teamplay = NULL;
    static cvar_t *cv_dmflags = NULL;
    if (!cv_sv_running) cv_sv_running = Cvar_FindVar("sv_running");
    const bool local_host = (cv_sv_running && cv_sv_running->integer != 0);
    if (local_host) {
        if (!cv_coop)       cv_coop = Cvar_FindVar("coop");
        if (!cv_deathmatch) cv_deathmatch = Cvar_FindVar("deathmatch");
        if (!cv_ctf)        cv_ctf = Cvar_FindVar("ctf");
        if (!cv_teamplay)   cv_teamplay = Cvar_FindVar("teamplay");
        if (!cv_dmflags)    cv_dmflags = Cvar_FindVar("dmflags");
    }
    const bool local_coop = local_host && (cv_coop && cv_coop->integer > 0);
    const bool local_dm = local_host && (cv_deathmatch && cv_deathmatch->integer > 0);
    const bool model_dmflags = local_host && cv_dmflags && ((cv_dmflags->integer & DF_MODELTEAMS) != 0);
    const bool gamedir_tdm = !Q_stricmp(cl.gamedir, "opentdm") || !Q_stricmp(cl.gamedir, "tdm");
    const bool local_team = (local_host &&
        ((cv_ctf && cv_ctf->integer > 0) || (cv_teamplay && cv_teamplay->integer > 0) || model_dmflags)) ||
        gamedir_tdm;

    r_player_vis_game_mode_t mode = R_PlayerVis_InferClassicQ2Mode(
        maxclients, local_coop, local_dm, local_team,
        cl.configstrings[CS_STATUSBAR], cl.gamedir, any_ctf_skins);

    if (out_model_based_tdm && mode == R_PLAYERVIS_MODE_TDM && !any_ctf_skins) {
        *out_model_based_tdm = model_dmflags || gamedir_tdm || local_team;
    }
    return mode;
}

typedef struct {
    unsigned  reg_epoch;
    char      model_name[64];
    char      skin_name[64];
    qhandle_t model;
    qhandle_t skin;
} comp_forced_skin_cache_t;

static comp_forced_skin_cache_t s_comp_forced_cache[2];

static void CL_CompMP_LookupForcedHandles(bool is_teammate,
                                          const comp_forced_skin_t *spec,
                                          qhandle_t *out_model,
                                          qhandle_t *out_skin)
{
    comp_forced_skin_cache_t *c = &s_comp_forced_cache[is_teammate ? 1 : 0];
    if (c->reg_epoch != cls.ref_registration_epoch ||
        Q_stricmp(c->model_name, spec->model) != 0 ||
        Q_stricmp(c->skin_name, spec->skin) != 0) {
        c->reg_epoch = cls.ref_registration_epoch;
        Q_strlcpy(c->model_name, spec->model, sizeof(c->model_name));
        Q_strlcpy(c->skin_name, spec->skin, sizeof(c->skin_name));
        c->model = 0;
        c->skin = 0;
        if (spec->model[0]) {
            char mpath[MAX_QPATH];
            Q_concat(mpath, sizeof(mpath), "players/", spec->model, "/tris.md2");
            c->model = R_RegisterModel(mpath);
        }
        if (spec->skin[0]) {
            char spath[MAX_QPATH];
            const char *mfolder = spec->model[0] ? spec->model : "male";
            Q_concat(spath, sizeof(spath), "players/", mfolder, "/", spec->skin, ".pcx");
            c->skin = R_RegisterSkin(spath);
        }
    }
    if (out_model) *out_model = c->model;
    if (out_skin)  *out_skin = c->skin;
}

/*
===============
CL_AddPacketEntities

===============
*/
static qhandle_t CL_ResolveLinkedModel2(const entity_state_t *s1, int *out_raw_vwep_i)
{
    int raw_vwep_i = 0;
    qhandle_t model;

    if (s1->modelindex2 == MODELINDEX_PLAYER) {
        const clientinfo_t *ci;
        int i;

        // custom weapon
        if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
            player_skinnum_t unpacked = { .skinnum = s1->skinnum };
            ci = &cl.clientinfo[unpacked.client_num];
            raw_vwep_i = unpacked.vwep_index;
        } else {
            ci = &cl.clientinfo[s1->skinnum & 0xff];
            raw_vwep_i = (s1->skinnum >> 8) & 0xff; // 0 is default weapon model
        }
        i = raw_vwep_i;
        if (i < 0 || i > cl.numWeaponModels - 1)
            i = 0;
        model = ci->weaponmodel[i];
        if (!model) {
            if (i != 0)
                model = ci->weaponmodel[0];
            if (!model)
                model = cl.baseclientinfo.weaponmodel[i];
            if (!model && i != 0)
                model = cl.baseclientinfo.weaponmodel[0];
        }
    } else {
        model = cl.model_draw[s1->modelindex2];
    }

    if (out_raw_vwep_i)
        *out_raw_vwep_i = raw_vwep_i;
    return model;
}

static void CL_AddPacketEntities(void)
{
    if (Com_GameIsKingpin()) {
        CL_KP_AddPacketEntities();
        return;
    }

    entity_t                ent;
    const entity_state_t    *s1;
    float                   autorotate, autobob;
    int                     i;
    int                     pnum;
    centity_t               *cent;
    int                     autoanim;
    clientinfo_t            *ci;
    effects_t               effects;
    renderfx_t              renderfx;
    bool                    has_alpha, has_trail;
    float                   custom_alpha;
    uint64_t                custom_flags;

    r_player_vis_settings_t pv_settings;
    R_PlayerVis_ReadSettings(&pv_settings);
    const int pv_maxclients = Q_clip(cl.maxclients, 0, MAX_CLIENTS);
    const bool pv_spectating_pre = (cl.frame.ps.stats[STAT_SPECTATOR] != 0) ||
                                   (cl.frame.ps.pmove.pm_type == PM_SPECTATOR) ||
                                   (cls.demo.playback && cl.frame.ps.stats[STAT_HEALTH] <= 0);
    const bool comp_live_mp_player = (cls.state == ca_active && !cls.demo.playback &&
                                      pv_maxclients > 1 && !pv_spectating_pre);
    if (!CompPolicy_ClientAllows(COMP_ALLOW_ENEMY_OUTLINE, comp_live_mp_player))
        pv_settings.outline_enemy = 0.0f;
    if (!CompPolicy_ClientAllows(COMP_ALLOW_ENEMY_RIMLIGHT, comp_live_mp_player))
        pv_settings.rimlight_enemy = 0.0f;
    if (!CompPolicy_ClientAllows(COMP_ALLOW_TEAM_XRAY, comp_live_mp_player))
        pv_settings.through_walls = R_PLAYERVIS_XRAY_NEVER;

    const bool pv_active = (pv_maxclients > 1) && R_PlayerVis_SettingsActive(&pv_settings);
    const bool pickup_vis_profile = Com_GameIsQ2() || Com_GameIsQ2RE();
    static cvar_t *cv_ent_sv_running = NULL;
    static cvar_t *cv_ent_dm = NULL;
    static cvar_t *cv_ent_coop = NULL;
    bool pv_is_mp = (pv_maxclients > 1);
    if (!pv_is_mp) {
        if (!cv_ent_sv_running) cv_ent_sv_running = Cvar_FindVar("sv_running");
        if (cv_ent_sv_running && cv_ent_sv_running->integer != 0) {
            if (!cv_ent_dm)   cv_ent_dm = Cvar_FindVar("deathmatch");
            if (!cv_ent_coop) cv_ent_coop = Cvar_FindVar("coop");
            pv_is_mp = (cv_ent_dm && cv_ent_dm->integer > 0) ||
                       (cv_ent_coop && cv_ent_coop->integer > 0);
        }
    }
    const float pickup_shade_strength = r_pickup_shading_strength
        ? Q_clipf(r_pickup_shading_strength->value, 0.0f, 1.0f) : 1.0f;
    const float vwep_shade_strength = r_vwep_shading_strength
        ? Q_clipf(r_vwep_shading_strength->value, 0.0f, 1.0f) : 1.0f;
    const float pickup_icon_scale = r_pickup_icon_scale
        ? Q_clipf(r_pickup_icon_scale->value, 0.5f, 2.0f) : 1.0f;
    const pickup_visibility_effect_t pickup_effect = (pickup_vis_profile && r_pickup_style)
        ? PickupVisibilityResolvePickupEffect(r_pickup_style->integer, pv_is_mp)
        : PICKUP_VISIBILITY_EFFECT_NONE;
    const bool pickup_shading_active =
        (pickup_effect == PICKUP_VISIBILITY_EFFECT_COLORED) &&
        pickup_shade_strength > 0.0f &&
        CompPolicy_ClientAllows(COMP_ALLOW_COLORED_PICKUPS, comp_live_mp_player);
    const bool pickup_simple_active =
        (pickup_effect == PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON) &&
        CompPolicy_ClientAllows(COMP_ALLOW_SIMPLE_PICKUPS, comp_live_mp_player);
    const bool vwep_shading_active = pickup_vis_profile && r_vwep_shading &&
        PickupVisibilityModeActive(r_vwep_shading->integer, pv_is_mp) &&
        vwep_shade_strength > 0.0f &&
        CompPolicy_ClientAllows(COMP_ALLOW_VWEP_SHADING, comp_live_mp_player);
    r_player_vis_game_mode_t pv_mode = R_PLAYERVIS_MODE_FFA;
    bool pv_model_tdm = false;
    bool pv_spectating = pv_spectating_pre;
    bool pv_free_flight = false;
    int pv_ref_entity = 0;
    uint8_t pv_ref_team = 0u;

    if (pv_maxclients > 1) {
        pv_mode = CL_PlayerVis_DetermineGameMode(pv_maxclients, &pv_model_tdm);
        const entity_state_t *pv_ref = pv_spectating
            ? CL_PlayerVis_FindChaseTarget(pv_maxclients)
            : CL_PlayerVis_FindFramePlayer(cl.frame.clientNum + 1, pv_maxclients);
        pv_ref_entity = pv_ref ? pv_ref->number : 0;
        pv_ref_team = CL_PlayerVis_EntityTeam(pv_ref, pv_model_tdm);
        if (!pv_ref && !pv_spectating && cl.game_api != Q2PROTO_GAME_RERELEASE &&
            cl.frame.clientNum >= 0 && cl.frame.clientNum < MAX_CLIENTS) {
            if (!R_PlayerVis_ClassicTeamFromSkin(cl.clientinfo[cl.frame.clientNum].skin_name,
                                                 &pv_ref_team)) {
                pv_ref_team = CompMP_ClassifyClassicTeam(
                    cl.clientinfo[cl.frame.clientNum].model_name,
                    cl.clientinfo[cl.frame.clientNum].skin_name,
                    pv_model_tdm);
            }
        }
        pv_free_flight = pv_spectating && !pv_ref;
    }

    // bonus items rotate at a fixed rate
    autorotate = anglemod(cl.time * 0.1f);

    // brush models can auto animate their frames
    autoanim = cl.time / 500;

    autobob = 5 * sinf(cl.time / 400.0f);

    memset(&ent, 0, sizeof(ent));

    for (pnum = 0; pnum < cl.frame.numEntities; pnum++) {
        i = (cl.frame.firstEntity + pnum) & PARSE_ENTITIES_MASK;
        s1 = &cl.entityStates[i];

        // handled elsewhere
        if (s1->renderfx & RF_CASTSHADOW) {
            continue;
        }

        cent = &cl_entities[s1->number];
        ent.id = s1->number;
        ent.owner_entity = s1->number;
        ent.alpha = 1.0f;
        ent.rgba = COLOR_WHITE;
        ent.hidden_mesh_mask = 0;
        R_PlayerVis_ClearEntity(&ent);

        has_trail = false;

        effects = s1->effects;
        renderfx = s1->renderfx;

        // set frame
        if (effects & EF_ANIM01)
            ent.frame = autoanim & 1;
        else if (effects & EF_ANIM23)
            ent.frame = 2 + (autoanim & 1);
        else if (effects & EF_ANIM_ALL)
            ent.frame = autoanim;
        else if (effects & EF_ANIM_ALLFAST)
            ent.frame = cl.time / 100;
        else
            ent.frame = s1->frame;

        // quad and pent can do different things on client
        if (effects & EF_PENT) {
            effects &= ~EF_PENT;
            effects |= EF_COLOR_SHELL;
            renderfx |= RF_SHELL_RED;
        }

        if (effects & EF_QUAD) {
            effects &= ~EF_QUAD;
            effects |= EF_COLOR_SHELL;
            renderfx |= RF_SHELL_BLUE;
        }

        if (effects & EF_DOUBLE) {
            effects &= ~EF_DOUBLE;
            effects |= EF_COLOR_SHELL;
            renderfx |= RF_SHELL_DOUBLE;
        }

        if (effects & EF_HALF_DAMAGE) {
            effects &= ~EF_HALF_DAMAGE;
            effects |= EF_COLOR_SHELL;
            renderfx |= RF_SHELL_HALF_DAM;
        }

        if (effects & EF_DUALFIRE) {
            effects |= EF_COLOR_SHELL;
            renderfx |= RF_SHELL_LITE_GREEN;
        }

        // optionally remove the glowing effect
        if (cl_noglow->integer && !(renderfx & RF_BEAM))
            renderfx &= ~RF_GLOW;

        ent.oldframe = cent->prev.frame;
        ent.backlerp = 1.0f - cl.lerpfrac;

// KEX
        if (cl.csr.extended &&
            !(renderfx & (RF_BEAM | RF_FLARE | RF_CUSTOM_LIGHT)) &&
            !(cl.model_draw[s1->modelindex] & 0x80000000)) {
            if (cent->last_frame != cent->current_frame) {
                ent.backlerp = Q_clipf(1.0f - ((cl.time - ((float) cent->frame_servertime - cl.frametime.time)) / 100.f), 0.0f, 1.0f);
                ent.frame = cent->current_frame;
                ent.oldframe = cent->last_frame;
            }
        }
// KEX

        if (renderfx & RF_BEAM) {
            // interpolate start and end points for beams
            LerpVector(cent->prev.origin, cent->current.origin,
                        cl.lerpfrac, ent.origin);
            LerpVector(cent->prev.old_origin, cent->current.old_origin,
                        cl.lerpfrac, ent.oldorigin);
        } else {
            if (s1->number == cl.frame.clientNum + 1) {
                // use predicted origin
                VectorCopy(cl.playerEntityOrigin, ent.origin);
                VectorCopy(cl.playerEntityOrigin, ent.oldorigin);
            } else {
                // interpolate origin
                LerpVector(cent->prev.origin, cent->current.origin,
                           cl.lerpfrac, ent.origin);
                VectorCopy(ent.origin, ent.oldorigin);
            }
#if USE_FPS
            // run alias model animation
            if (cent->prev_frame != s1->frame) {
                int delta = cl.time - cent->anim_start;
                float frac;

                if (delta > BASE_FRAMETIME) {
                    cent->prev_frame = s1->frame;
                    frac = 1;
                } else if (delta > 0) {
                    frac = delta * BASE_1_FRAMETIME;
                } else {
                    frac = 0;
                }

                ent.oldframe = cent->prev_frame;
                ent.backlerp = 1.0f - frac;
            }
#endif
        }

        if (effects & EF_BOB && !cl_nobob->integer) {
            ent.origin[2] += autobob;
            ent.oldorigin[2] += autobob;
        }

        // smooth out stair climbing
        unsigned step_delta = cls.realtime - cent->stair_time;
        if (step_delta < STEP_TIME && cent->stair_height) {
            float step_change = cent->stair_height * ((STEP_TIME - step_delta) * (1.f / STEP_TIME));
            ent.origin[2] -= step_change;
            ent.oldorigin[2] = ent.origin[2];
        }

        // bottom Z position, for shadow fading
        ent.bottom_z = ent.origin[2] + cent->mins[2];

        if (!cl_gibs->integer) {
            if (effects & EF_GIB && !(cl.csr.extended && effects & EF_ROCKET))
                goto skip;
            if (effects & EF_GREENGIB)
                goto skip;
        }

        // create a new entity

        if (cl.csr.extended) {
            if (renderfx & RF_FLARE) {
                if (!cl_flares->integer)
                    goto skip;
                float fade_start = s1->modelindex2;
                float fade_end = s1->modelindex3;
                float d = Distance(cl.refdef.vieworg, ent.origin);
                if (d < fade_start)
                    goto skip;
                if (d > fade_end)
                    ent.alpha = 1;
                else
                    ent.alpha = (d - fade_start) / (fade_end - fade_start);
                ent.skin = 0;
                if (renderfx & RF_CUSTOMSKIN && (unsigned)s1->frame < cl.csr.max_images)
                    ent.skin = cl.image_precache[s1->frame];
                if (!ent.skin)
                    ent.skin = cl_img_flare;
                float s = s1->scale ? s1->scale : 1;
                VectorSet(ent.scale, s, s, s);
                ent.flags = renderfx | RF_TRANSLUCENT;
                if (!s1->skinnum)
                    ent.rgba = COLOR_WHITE;
                else
                    ent.rgba.u32 = BigLong(s1->skinnum);
                ent.skinnum = s1->number;
                V_AddEntity(&ent);
                goto skip;
            }

            if (renderfx & RF_CUSTOM_LIGHT) {
                color_t color;
                if (!s1->skinnum)
                    color = COLOR_WHITE;
                else
                    color.u32 = BigLong(s1->skinnum);
                CL_AddEntityLight(s1, effects, ent.origin, DLIGHT_CUTOFF + s1->frame,
                                  color.r / 255.0f,
                                  color.g / 255.0f,
                                  color.b / 255.0f);
                goto skip;
            }

            if ((renderfx & RF_BEAM) && s1->modelindex > 1) {
                CL_DrawBeam(ent.origin, ent.oldorigin, ent.frame, cl.model_draw[s1->modelindex]);
                goto skip;
            }
        }

        // tweak the color of beams
        if (renderfx & RF_BEAM) {
            // the four beam colors are encoded in 32 bits of skinnum (hack)
            ent.alpha = 0.30f;
            ent.skinnum = (s1->skinnum >> ((Com_SlowRand() % 4) * 8)) & 0xff;
            ent.model = 0;
        } else {
            // set skin
            if (s1->modelindex == MODELINDEX_PLAYER) {
                // use custom player skin (or multi-mesh SKM team skin slot)
                ent.skinnum = 0;
                ci = &cl.clientinfo[s1->skinnum & 0xff];
                ent.skin = ci->skin;
                ent.model = ci->model;
                if (ci->skm_skinnum >= 0) {
                    ent.skin = 0;
                    ent.skinnum = ci->skm_skinnum;
                }
                if ((!ent.skin && ci->skm_skinnum < 0) || !ent.model) {
                    ci = &cl.baseclientinfo;
                    ent.skin = ci->skin;
                    ent.model = ci->model;
                    ent.skinnum = ci->skm_skinnum >= 0 ? ci->skm_skinnum : 0;
                }
                if (renderfx & RF_USE_DISGUISE) {
                    if (!ci->disguise_skin_resolved ||
                        ci->disguise_skin_epoch != cls.ref_registration_epoch) {
                        char buffer[MAX_QPATH];

                        Q_concat(buffer, sizeof(buffer), "players/", ci->model_name, "/disguise.pcx");
                        ci->disguise_skin = R_RegisterSkin(buffer);
                        ci->disguise_skin_epoch = cls.ref_registration_epoch;
                        ci->disguise_skin_resolved = true;
                    }
                    ent.skin = ci->disguise_skin;
                }
            } else {
                ent.skinnum = s1->skinnum;
                ent.skin = 0;
                ent.model = cl.model_draw[s1->modelindex];
                if (ent.model == cl_mod_laser || ent.model == cl_mod_dmspot)
                    renderfx |= RF_NOSHADOW;
            }
        }

        // allow skin override for remaster
        if (cl.csr.extended && renderfx & RF_CUSTOMSKIN && (unsigned)s1->skinnum < cl.csr.max_images) {
            ent.skin = cl.image_precache[s1->skinnum];
            ent.skinnum = 0;
        }

        // only used for black hole model right now, FIXME: do better
        if ((renderfx & RF_TRANSLUCENT) && !(renderfx & RF_BEAM))
            ent.alpha = 0.70f;

        // render effects (fullbright, translucent, etc)
        if (effects & EF_COLOR_SHELL)
            ent.flags = 0;  // renderfx go on color shell entity
        else
            ent.flags = renderfx;
        {
            const effects_t shadow_skip_effects =
                EF_ROCKET | EF_BLASTER | EF_HYPERBLASTER | EF_GRENADE |
                EF_BFG | EF_TRAP | EF_TRACKERTRAIL | EF_TRACKER |
                EF_IONRIPPER | EF_PLASMA | EF_BLUEHYPERBLASTER |
                EF_GRENADE_LIGHT;
            if (effects & shadow_skip_effects)
                ent.flags |= RF_NOSHADOW;
        }

        // calculate angles
        if (effects & EF_ROTATE) {  // some bonus items auto-rotate
            ent.angles[0] = 0;
            ent.angles[1] = autorotate;
            ent.angles[2] = 0;
        } else if (effects & EF_SPINNINGLIGHTS) {
            vec3_t forward;
            vec3_t start;

            ent.angles[0] = 0;
            ent.angles[1] = anglemod(cl.time / 2) + s1->angles[1];
            ent.angles[2] = 180;

            AngleVectors(ent.angles, forward, NULL, NULL);
            VectorMA(ent.origin, 64, forward, start);
            CL_AddEntityLight(s1, effects, start, 100, 1, 0, 0);
        } else if (s1->number == cl.frame.clientNum + 1) {
            VectorCopy(cl.playerEntityAngles, ent.angles);      // use predicted angles
        } else { // interpolate angles
            LerpAngles(cent->prev.angles, cent->current.angles,
                       cl.lerpfrac, ent.angles);
            // mimic original ref_gl "leaning" bug (uuugly!)
            if (s1->modelindex == MODELINDEX_PLAYER && cl_rollhack->integer && !cl.csr.extended)
                ent.angles[ROLL] = -ent.angles[ROLL];
        }

        if (effects & EF_FLASHLIGHT) {
            vec3_t forward, start, end;
            trace_t trace;
            contents_t mask = CONTENTS_SOLID;
            bool is_per_pixel =
                cl_shadowlights && cl_shadowlights->integer && R_SupportsPerPixelLighting();

            if (!is_per_pixel)
                mask |= CONTENTS_MONSTER | CONTENTS_PLAYER;

            if (s1->number == cl.frame.clientNum + 1) {
                float dist = is_per_pixel ? FLASHLIGHT_SHADOW_DISTANCE : FLASHLIGHT_CLASSIC_DISTANCE;
                VectorCopy(cl.refdef.vieworg, start);
                VectorCopy(cl.v_forward, forward);
                if (is_per_pixel) {
                    trace_t offset_trace;
                    VectorMA(start, FLASHLIGHT_TORSO_FORWARD_OFFSET, cl.v_forward, start);
                    VectorMA(start, -FLASHLIGHT_TORSO_DOWN_OFFSET, cl.v_up, start);
                    CL_ApplyFlashlightTorsoMotion(start, forward);
                    // Prevent torso mount offset from clipping into floors or walls
                    // when crouched or pressed against geometry.
                    CL_Trace(&offset_trace, cl.refdef.vieworg, start, vec3_origin, vec3_origin, NULL, CONTENTS_SOLID);
                    if (offset_trace.fraction < 1.0f) {
                        VectorMA(offset_trace.endpos, 2.0f, offset_trace.plane.normal, start);
                    }
                }
                VectorMA(start, dist, forward, end);
            } else {
                AngleVectors(ent.angles, forward, NULL, NULL);
                float dist = is_per_pixel ? FLASHLIGHT_SHADOW_DISTANCE : FLASHLIGHT_CLASSIC_DISTANCE;
                VectorMA(ent.origin, dist, forward, end);
                VectorCopy(ent.origin, start);
            }

            if (is_per_pixel) {
                cl_shadow_light_t light;
                memset(&light, 0, sizeof(light));
                light.fade_end = light.fade_start = 0.0f;
                light.lightstyle = -1;
                light.resolution = FLASHLIGHT_SHADOW_RESOLUTION;
                light.intensity = FLASHLIGHT_SHADOW_INTENSITY;
                light.radius = FLASHLIGHT_SHADOW_RADIUS;
                light.coneangle = FLASHLIGHT_SHADOW_CONE_ANGLE;
                VectorCopy(forward, light.conedirection);
                light.color = COLOR_WHITE;
                light.owner_entity = s1->number;
                light.source_index = -1;
                light.strict_pvs = true;
                light.ignore_owner_casters = true;
                light.dynamic_shadow = true;
                VectorCopy(start, light.origin);
                V_AddLightEx(&light);
            } else {
                CL_Trace(&trace, start, end, vec3_origin, vec3_origin, NULL, mask);
                // smooth out distance "jumps"
                LerpVector(start, end, cent->flashlightfrac, end);
                CL_AddEntityLight(s1, effects, end, 256, 1, 1, 1);
                CL_AdvanceValue(&cent->flashlightfrac, trace.fraction, 1);
            }
        }

        if (effects & EF_GRENADE_LIGHT)
            CL_AddEntityLight(s1, effects, ent.origin, 100, 1, 1, 0);

        if (s1->number == cl.frame.clientNum + 1 && !cl.thirdPersonView) {
            if (effects & EF_FLAG1)
                CL_AddEntityLight(s1, effects, ent.origin, 225, 1.0f, 0.1f, 0.1f);
            else if (effects & EF_FLAG2)
                CL_AddEntityLight(s1, effects, ent.origin, 225, 0.1f, 0.1f, 1.0f);
            else if (effects & EF_TAGTRAIL)
                CL_AddEntityLight(s1, effects, ent.origin, 225, 1.0f, 1.0f, 0.0f);
            else if (effects & EF_TRACKERTRAIL)
                CL_AddEntityLight(s1, effects, ent.origin, 225, -1.0f, -1.0f, -1.0f);
            if (s1->modelindex && ent.model) {
                const effects_t shadow_skip_effects =
                    EF_ROCKET | EF_BLASTER | EF_HYPERBLASTER | EF_GRENADE |
                    EF_BFG | EF_TRAP | EF_TRACKERTRAIL | EF_TRACKER |
                    EF_IONRIPPER | EF_PLASMA | EF_BLUEHYPERBLASTER |
                    EF_GRENADE_LIGHT;
                entity_t shadow_ent = ent;
                renderfx_t shadow_flags = renderfx | RF_VIEWERMODEL | RF_CASTSHADOW;
                float shadow_alpha = 1.0f;

                if (effects & shadow_skip_effects)
                    shadow_flags |= RF_NOSHADOW;
                if (shadow_flags & RF_TRANS_ADDITIVE)
                    shadow_flags |= RF_TRANSLUCENT;

                if (s1->alpha) {
                    shadow_alpha = lerp_entity_alpha(cent);
                    if (shadow_alpha == 1.0f)
                        shadow_flags &= ~RF_TRANSLUCENT;
                    else
                        shadow_flags |= RF_TRANSLUCENT;
                } else if ((renderfx & RF_TRANSLUCENT) && !(renderfx & RF_BEAM)) {
                    shadow_alpha = 0.70f;
                }

                VectorSet(shadow_ent.scale, s1->scale, s1->scale, s1->scale);
                shadow_ent.hidden_mesh_mask = Com_GameIsHeretic2()
                    ? (uint16_t)(((unsigned)s1->modelindex3 & 0xFFu) |
                                 (((unsigned)s1->modelindex4 & 0xFFu) << 8))
                    : 0u;
                shadow_ent.rgba = COLOR_WHITE;
                shadow_ent.alpha = shadow_alpha;
                shadow_ent.flags = shadow_flags;
                V_AddEntity(&shadow_ent);

                if (!Com_GameIsHeretic2()) {
                    const renderfx_t linked_base_flags =
                        (shadow_flags & (RF_TRANSLUCENT | RF_NOSHADOW | RF_MIRRORMODEL)) |
                        RF_VIEWERMODEL | RF_CASTSHADOW;

                    shadow_ent.skin = 0;
                    shadow_ent.skinnum = 0;
                    shadow_ent.hidden_mesh_mask = 0u;

                    if (s1->modelindex2) {
                        shadow_ent.model = CL_ResolveLinkedModel2(s1, NULL);
                        shadow_ent.flags = linked_base_flags;
                        shadow_ent.alpha = shadow_alpha;
                        if (!Q_strcasecmp(cl.configstrings[cl.csr.models + s1->modelindex2],
                                          "models/items/shell/tris.md2")) {
                            shadow_ent.alpha = shadow_alpha * 0.32f;
                            shadow_ent.flags |= RF_TRANSLUCENT;
                        }
                        if (shadow_ent.model)
                            V_AddEntity(&shadow_ent);
                    }

                    if (s1->modelindex3 && cl.model_draw[s1->modelindex3]) {
                        shadow_ent.model = cl.model_draw[s1->modelindex3];
                        shadow_ent.flags = linked_base_flags;
                        shadow_ent.alpha = shadow_alpha;
                        V_AddEntity(&shadow_ent);
                    }

                    if (s1->modelindex4 && cl.model_draw[s1->modelindex4]) {
                        shadow_ent.model = cl.model_draw[s1->modelindex4];
                        shadow_ent.flags = linked_base_flags;
                        shadow_ent.alpha = shadow_alpha;
                        V_AddEntity(&shadow_ent);
                    }
                }
            }
            goto skip;
        }

        // if set to invisible, skip
        if (!s1->modelindex)
            goto skip;

        if (Com_GameIsBlendo() && (unsigned)s1->modelindex < cl.csr.max_models) {
            const char *mname = cl.configstrings[cl.csr.models + s1->modelindex];
            if (!Q_strcasecmp(mname, "sprites/freonparticle.sp2")) {
                CL_BlendoFreonTrail(cent->lerp_origin, ent.origin);
                goto skip;
            }
            if (!(effects & EF_BLASTER)) {
                if (!Q_strcasecmp(mname, "models/objects/laser/tris.md2")) {
                    if (Com_GameIsGravityBone())
                        CL_BlendoFreonTrail(cent->lerp_origin, ent.origin);
                    else
                        CL_BlendoBlasterGlow(ent.origin, s1->angles, 255, 150, 50);
                    goto skip;
                }
                if (!Q_strcasecmp(mname, "models/objects/laser2/tris.md2") ||
                    !Q_strcasecmp(mname, "models/proj/laser2/tris.md2") ||
                    !Q_strcasecmp(mname, "models/objects/glaser/tris.md2")) {
                    CL_BlendoBlasterGlow(ent.origin, s1->angles, 50, 235, 50);
                    goto skip;
                }
                if (!Q_strcasecmp(mname, "models/objects/blaser/tris.md2")) {
                    CL_BlendoBlasterGlow(ent.origin, s1->angles, 50, 50, 235);
                    goto skip;
                }
                if (!Q_strcasecmp(mname, "models/objects/rlaser/tris.md2")) {
                    CL_BlendoBlasterGlow(ent.origin, s1->angles, 235, 50, 50);
                    goto skip;
                }
            }
        }

        if (ent.flags & RF_TRANS_ADDITIVE)
            ent.flags |= RF_TRANSLUCENT;

        if (effects & EF_BFG) {
            ent.flags |= RF_TRANSLUCENT;
            ent.alpha = 0.30f;
        }

        if (effects & EF_PLASMA) {
            ent.flags |= RF_TRANSLUCENT;
            ent.alpha = 0.6f;
        }

        if (effects & EF_SPHERETRANS) {
            ent.flags |= RF_TRANSLUCENT;
            if (effects & EF_TRACKERTRAIL)
                ent.alpha = 0.6f;
            else
                ent.alpha = 0.3f;
        }

        // custom alpha overrides any derived value
        custom_alpha = 1.0f;
        custom_flags = 0;
        has_alpha = false;

        if (s1->alpha) {
            custom_alpha = lerp_entity_alpha(cent);
            has_alpha = true;
        }

        if (s1->number == cl.frame.clientNum + 1 && cl.thirdPersonView && cl.thirdPersonAlpha != 1.0f) {
            custom_alpha *= cl.thirdPersonAlpha;
            has_alpha = true;
        }

        if (has_alpha) {
            ent.alpha = custom_alpha;
            if (custom_alpha == 1.0f)
                ent.flags &= ~RF_TRANSLUCENT;
            else
                ent.flags |= RF_TRANSLUCENT;
            custom_flags = ent.flags & RF_TRANSLUCENT;
        }

        // tracker effect is duplicated for linked models
        if (IS_TRACKER(effects)) {
            ent.flags    |= RF_TRACKER;
            custom_flags |= RF_TRACKER;
        }

        VectorSet(ent.scale, s1->scale, s1->scale, s1->scale);

        if (Com_GameIsHeretic2()) {
            ent.hidden_mesh_mask = (uint16_t)(((unsigned)s1->modelindex3 & 0xFFu) |
                                              (((unsigned)s1->modelindex4 & 0xFFu) << 8));
        }

        /* MP/Co-op client-only player visibility (single-pass Fresnel rim +
         * grouped clip-space stencil outline on live players and their opaque
         * linked weapons/attachments) plus Q2MP-03 forced enemy/team models &
         * skins and fullbright brightskins. */
        r_player_vis_resolved_t pv_resolved;
        memset(&pv_resolved, 0, sizeof(pv_resolved));
        bool comp_brightskin_applied = false;
        if (pv_maxclients > 1 &&
            s1->number != cl.frame.clientNum + 1 &&
            s1->number != pv_ref_entity &&
            !(ent.flags & (RF_VIEWERMODEL | RF_WEAPONMODEL | RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) &&
            CL_PlayerVis_EntityIsLivePlayer(s1, pv_maxclients)) {
            const uint8_t target_team = CL_PlayerVis_EntityTeam(s1, pv_model_tdm);
            const r_player_vis_class_t pv_class = R_PlayerVis_ClassifyTarget(
                pv_mode, target_team, pv_ref_team, pv_spectating, pv_free_flight);
            const bool is_teammate = (pv_class == R_PLAYERVIS_CLASS_TEAMMATE ||
                                      pv_class == R_PLAYERVIS_CLASS_COOP_ALLY ||
                                      pv_class == R_PLAYERVIS_CLASS_SPECTATOR_TEAMMATE ||
                                      pv_class == R_PLAYERVIS_CLASS_SPECTATOR_COOP);

            if (pickup_vis_profile && !(renderfx & RF_USE_DISGUISE)) {
                comp_forced_skin_t fskin;
                if (CL_CompMP_ResolvePlayerForcedSkin(is_teammate, comp_live_mp_player, &fskin)) {
                    qhandle_t fmod = 0, fsk = 0;
                    CL_CompMP_LookupForcedHandles(is_teammate, &fskin, &fmod, &fsk);
                    if (fmod)
                        ent.model = fmod;
                    if (fsk) {
                        ent.skin = fsk;
                        ent.skinnum = 0;
                    }
                }
                float bs_rgb[3];
                if (!(ent.flags & RF_SHELL_MASK) &&
                    CL_CompMP_GetBrightskin(is_teammate, comp_live_mp_player, bs_rgb)) {
                    ent.flags |= RF_BRIGHTSKIN;
                    ent.rgba = COLOR_RGBA(
                        (uint8_t)Q_clip((int)(bs_rgb[0] * 255.0f + 0.5f), 0, 255),
                        (uint8_t)Q_clip((int)(bs_rgb[1] * 255.0f + 0.5f), 0, 255),
                        (uint8_t)Q_clip((int)(bs_rgb[2] * 255.0f + 0.5f), 0, 255),
                        255);
                    comp_brightskin_applied = true;
                }
            }

            if (pv_active && R_PlayerVis_Resolve(&pv_settings, pv_class, target_team, &pv_resolved)) {
                R_PlayerVis_ApplyToEntity(&ent, &pv_resolved);
            }
        }

        /* Pickup item visibility (Q2/Q2RE): colored single-pass lit shading OR
         * Q3A-style camera-aligned simple item sprite icons on opaque non-player
         * pickups, respecting EF_ROTATE on dual-use trap/nuke entities. */
        bool pickup_colorized = false;
        bool pickup_replaced_simple = false;
        if ((pickup_shading_active || pickup_simple_active) &&
            s1->number > max(pv_maxclients, 1) &&
            s1->modelindex != MODELINDEX_PLAYER &&
            (unsigned)s1->modelindex < MAX_MODELS &&
            !(ent.flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE | RF_SHELL_MASK |
                           RF_WEAPONMODEL | RF_VIEWERMODEL | RF_BEAM | RF_TRACKER))) {
            pickup_visibility_family_t fam =
                (pickup_visibility_family_t)cl.model_pickup_family[s1->modelindex];
            if (fam != PICKUP_VISIBILITY_FAMILY_NONE &&
                (!cl.model_pickup_requires_rotate[s1->modelindex] || (effects & EF_ROTATE))) {
                if (pickup_simple_active) {
                    const int mi = s1->modelindex;
                    if (cl.model_simple_icon_state[mi] == 0) {
                        pickup_simple_icon_spec_t spec;
                        const char *mname = cl.configstrings[cl.csr.models + mi];
                        if (PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q2,
                                                              mname, 0, true, &spec)) {
                            int tw = 0, th = 0;
                            qhandle_t h = CL_ResolveSimplePickupIcon(&spec, &tw, &th);
                            if (h) {
                                cl.model_simple_icon[mi] = h;
                                cl.model_simple_base_size[mi] = spec.base_size;
                                VectorCopy(spec.offset, cl.model_simple_offset[mi]);
                                cl.model_simple_tex_size[mi][0] = tw;
                                cl.model_simple_tex_size[mi][1] = th;
                                cl.model_simple_icon_state[mi] = 1;
                            } else {
                                cl.model_simple_icon_state[mi] = 2;
                            }
                        } else {
                            cl.model_simple_icon_state[mi] = 2;
                        }
                    }
                    if (cl.model_simple_icon_state[mi] == 1 && cl.model_simple_icon[mi]) {
                        entity_t simple_ent;
                        memset(&simple_ent, 0, sizeof(simple_ent));
                        simple_ent.id = ent.id;
                        simple_ent.owner_entity = ent.owner_entity;
                        simple_ent.skin = cl.model_simple_icon[mi];
                        simple_ent.flags = RF_SPRITE | RF_FULLBRIGHT | RF_NOSHADOW;
                        simple_ent.rgba = COLOR_WHITE;
                        simple_ent.alpha = 1.0f;
                        VectorAdd(ent.origin, cl.model_simple_offset[mi], simple_ent.origin);
                        if (!(effects & EF_BOB)) {
                            const float phase = (ent.origin[0] + ent.origin[1]) * 0.03f;
                            simple_ent.origin[2] += sinf((float)cl.time * 0.0028f + phase) * 2.2f;
                        }
                        VectorCopy(simple_ent.origin, simple_ent.oldorigin);
                        PickupVisibilityComputeSimpleQuadSize(
                            cl.model_simple_base_size[mi],
                            cl.model_simple_tex_size[mi][0],
                            cl.model_simple_tex_size[mi][1],
                            pickup_icon_scale,
                            simple_ent.scale);
                        simple_ent.scale[2] = 1.0f;
                        V_AddEntity(&simple_ent);
                        pickup_replaced_simple = true;
                    }
                } else {
                    uint8_t col[4];
                    if (PickupVisibilityColorRGBA8(fam, pickup_shade_strength, col)) {
                        ent.flags |= RF_ITEM_COLORIZE;
                        ent.rgba = COLOR_RGBA(col[0], col[1], col[2], col[3]);
                        pickup_colorized = true;
                    }
                }
            }
        }

        // add to refresh list
        if (!pickup_replaced_simple) {
            V_AddEntity(&ent);
        }
        R_PlayerVis_ClearEntity(&ent);
        if (pickup_colorized || comp_brightskin_applied) {
            ent.flags &= ~(RF_ITEM_COLORIZE | RF_BRIGHTSKIN);
            ent.rgba = COLOR_WHITE;
        }

        // color shells generate a separate entity for the main model
        if (effects & EF_COLOR_SHELL) {
            // PMM - at this point, all of the shells have been handled
            // if we're in the rogue pack, set up the custom mixing, otherwise just
            // keep going
            if (!strcmp(fs_game->string, "rogue")) {
                // all of the solo colors are fine.  we need to catch any of the combinations that look bad
                // (double & half) and turn them into the appropriate color, and make double/quad something special
                if (renderfx & RF_SHELL_HALF_DAM) {
                    // ditch the half damage shell if any of red, blue, or double are on
                    if (renderfx & (RF_SHELL_RED | RF_SHELL_BLUE | RF_SHELL_DOUBLE))
                        renderfx &= ~RF_SHELL_HALF_DAM;
                }

                if (renderfx & RF_SHELL_DOUBLE) {
                    // lose the yellow shell if we have a red, blue, or green shell
                    if (renderfx & (RF_SHELL_RED | RF_SHELL_BLUE | RF_SHELL_GREEN))
                        renderfx &= ~RF_SHELL_DOUBLE;
                    // if we have a red shell, turn it to purple by adding blue
                    if (renderfx & RF_SHELL_RED)
                        renderfx |= RF_SHELL_BLUE;
                    // if we have a blue shell (and not a red shell), turn it to cyan by adding green
                    else if (renderfx & RF_SHELL_BLUE) {
                        // go to green if it's on already, otherwise do cyan (flash green)
                        if (renderfx & RF_SHELL_GREEN)
                            renderfx &= ~RF_SHELL_BLUE;
                        else
                            renderfx |= RF_SHELL_GREEN;
                    }
                }
            }
            ent.flags = renderfx | RF_TRANSLUCENT;
            ent.alpha = custom_alpha * 0.30f;
            V_AddEntity(&ent);
        }

        ent.skin = 0;       // never use a custom skin on others
        ent.skinnum = 0;
        ent.flags = custom_flags;
        ent.alpha = custom_alpha;

        // duplicate for linked models
        if (!Com_GameIsHeretic2() && s1->modelindex2) {
            int raw_vwep_i = 0;
            bool is_player_vwep = (s1->modelindex2 == MODELINDEX_PLAYER);
            ent.model = CL_ResolveLinkedModel2(s1, &raw_vwep_i);

            // PMM - check for the defender sphere shell .. make it translucent
            if (!Q_strcasecmp(cl.configstrings[cl.csr.models + s1->modelindex2], "models/items/shell/tris.md2")) {
                ent.alpha = custom_alpha * 0.32f;
                ent.flags = RF_TRANSLUCENT;
            }

            if (renderfx & RF_MIRRORMODEL)
                ent.flags |= RF_MIRRORMODEL;

            if (vwep_shading_active && is_player_vwep && ent.model &&
                raw_vwep_i > 0 && raw_vwep_i < cl.numWeaponPickupFamilies &&
                !(ent.flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE | RF_SHELL_MASK |
                               RF_VIEWERMODEL | RF_WEAPONMODEL | RF_TRACKER))) {
                pickup_visibility_family_t wfam =
                    (pickup_visibility_family_t)cl.weapon_pickup_family[raw_vwep_i];
                uint8_t col[4];
                if (wfam != PICKUP_VISIBILITY_FAMILY_NONE &&
                    PickupVisibilityColorRGBA8(wfam, vwep_shade_strength, col)) {
                    ent.flags |= RF_ITEM_COLORIZE;
                    ent.rgba = COLOR_RGBA(col[0], col[1], col[2], col[3]);
                }
            }

            if (pv_resolved.active)
                R_PlayerVis_ApplyToEntity(&ent, &pv_resolved);

            V_AddEntity(&ent);
            R_PlayerVis_ClearEntity(&ent);

            //PGM - make sure these get reset.
            ent.flags = custom_flags;
            ent.alpha = custom_alpha;
            ent.rgba = COLOR_WHITE;
        }

        if (!Com_GameIsHeretic2() && s1->modelindex3) {
            if (renderfx & RF_MIRRORMODEL)
                ent.flags |= RF_MIRRORMODEL;
            ent.model = cl.model_draw[s1->modelindex3];
            if (pv_resolved.active)
                R_PlayerVis_ApplyToEntity(&ent, &pv_resolved);
            V_AddEntity(&ent);
            R_PlayerVis_ClearEntity(&ent);
            ent.flags = custom_flags;
        }

        if (!Com_GameIsHeretic2() && s1->modelindex4) {
            if (renderfx & RF_MIRRORMODEL)
                ent.flags |= RF_MIRRORMODEL;
            ent.model = cl.model_draw[s1->modelindex4];
            if (pv_resolved.active)
                R_PlayerVis_ApplyToEntity(&ent, &pv_resolved);
            V_AddEntity(&ent);
            R_PlayerVis_ClearEntity(&ent);
            ent.flags = custom_flags;
        }

        if (effects & EF_POWERSCREEN) {
            ent.model = cl_mod_powerscreen;
            ent.oldframe = 0;
            ent.frame = 0;
            ent.flags = RF_TRANSLUCENT;
            ent.alpha = custom_alpha * 0.30f;

            // remaster powerscreen is tiny and needs scaling
            if (cl.need_powerscreen_scale) {
                vec3_t forward, mid, tmp;
                VectorCopy(ent.origin, tmp);
                VectorAvg(cent->mins, cent->maxs, mid);
                VectorAdd(ent.origin, mid, ent.origin);
                AngleVectors(ent.angles, forward, NULL, NULL);
                VectorMA(ent.origin, cent->maxs[0], forward, ent.origin);
                float s = cent->radius * 0.8f;
                VectorSet(ent.scale, s, s, s);
                ent.flags |= RF_FULLBRIGHT;
                V_AddEntity(&ent);
                VectorCopy(tmp, ent.origin);
            } else {
                ent.flags |= RF_SHELL_GREEN;
                V_AddEntity(&ent);
            }
        }

        const bool efx_on = R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo();
        if (efx_on && s1->number > 0) {
            float ent_s = ent.scale[0] > 0.01f ? ent.scale[0] : 1.0f;
            CL_EnhancedFX_TrackEntityMuzzleFlashes(s1->number, ent.origin, ent.angles, ent_s, NULL);
            const char *mname = (s1->modelindex > 0 && s1->modelindex < cl.csr.max_models)
                ? cl.configstrings[cl.csr.models + s1->modelindex] : NULL;
            CL_LiquidSplash_TrackEntity(s1->number, effects, renderfx, mname,
                                        ent.origin, cl.frame.number, cl.time * 0.001f);
        }

        if (effects & EF_HOLOGRAM) {
            if (efx_on) {
                if (cl.time >= cent->trailcount || cl.time + 500 < cent->trailcount) {
                    cent->trailcount = cl.time + 50;
                    CL_EnhancedFX_SpawnSpecial(ent.origin, vec3_origin, CL_FX_SPECIAL_HOLOGRAM_SHELL, 0, 1, 1.0f, 0.0f);
                }
            } else {
                CL_HologramParticles(ent.origin);
            }
        }

        // add automatic particle trails
        if (!(effects & EF_TRAIL_MASK))
            goto skip;

        if (effects & EF_ROCKET) {
            if (cl.csr.extended && effects & EF_GIB) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_FIREBALL, 0, 1.0f, NULL);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_ROCKET_GLOW, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_DiminishingTrail(cent, ent.origin, DT_FIREBALL);
                }
                has_trail = true;
            } else if (!(cl_disable_particles->integer & NOPART_ROCKET_TRAIL)) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_ROCKET, 0, 1.0f, NULL);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_ROCKET_GLOW, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_DiminishingTrail(cent, ent.origin, DT_ROCKET);
                }
                has_trail = true;
            }
            if (cl_dlight_hacks->integer & DLHACK_ROCKET_COLOR)
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 0.23f, 0);
            else
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 1, 0);
        } else if (effects & EF_BLASTER) {
            if (effects & EF_TRACKER) {
                if (Com_GameIsBlendo()) {
                    CL_BlendoBlasterTrail(cent, ent.origin, 50, 235, 50, -10, 0, -10);
                } else if (efx_on) {
                    static const float gcol[3] = { 0.18f, 1.0f, 0.20f };
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_BLASTER, 0xd0, 1.0f, gcol);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_BLASTER_GLOW, gcol);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_BlasterTrail2(cent, ent.origin);
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 0.15f, 1, 0.15f);
                has_trail = true;
            } else if (Com_GameIsKMQ2() && (effects & EF_BLUEHYPERBLASTER)) {
                if (Com_GameIsBlendo()) {
                    CL_BlendoBlasterTrail(cent, ent.origin, 50, 50, 235, -10, 0, -10);
                } else if (efx_on) {
                    static const float bcol[3] = { 0.20f, 0.45f, 1.0f };
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_BLASTER, 0xb0, 1.0f, bcol);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_BLASTER_GLOW, bcol);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_BlasterTrail2(cent, ent.origin);
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 0.15f, 0.15f, 1);
                has_trail = true;
            } else if (Com_GameIsKMQ2() && (effects & EF_IONRIPPER)) {
                if (Com_GameIsBlendo()) {
                    CL_BlendoBlasterTrail(cent, ent.origin, 235, 50, 50, 0, -90, -30);
                } else if (efx_on) {
                    static const float rcol[3] = { 1.0f, 0.22f, 0.18f };
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_BLASTER, 0xe8, 1.0f, rcol);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_BLASTER_GLOW, rcol);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_BlasterTrail2(cent, ent.origin);
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 0.15f, 0.15f);
                has_trail = true;
            } else if (Com_GameIsKMQ2() && (effects & EF_GREENGIB)) {
                if (efx_on && R_EnhancedFX_GoreEnabled()) {
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_GREENGIB, 0xdf, 1.0f, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_DiminishingTrail(cent, ent.origin, DT_GREENGIB);
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 1, 0.15f);
                has_trail = true;
            } else {
                if (!(cl_disable_particles->integer & NOPART_BLASTER_TRAIL)) {
                    if (Com_GameIsBlendo()) {
                        CL_BlendoBlasterTrail(cent, ent.origin, 255, 150, 50, 0, -90, -30);
                    } else if (efx_on) {
                        static const float bcol[3] = { 1.0f, 0.85f, 0.18f };
                        CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                        CL_FX_TRAIL_BLASTER, 0xe0, 1.0f, bcol);
                        CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                          CL_FX_EMITTER_BLASTER_GLOW, bcol);
                        VectorCopy(ent.origin, cent->lerp_origin);
                    } else {
                        CL_BlasterTrail(cent, ent.origin);
                    }
                    has_trail = true;
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 1, Com_GameIsBlendo() ? 0.15f : 0);
            }
        } else if (effects & EF_HYPERBLASTER) {
            if (effects & EF_TRACKER) {
                if (efx_on) {
                    static const float gcol[3] = { 0.18f, 1.0f, 0.20f };
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_HYPERBLASTER, 0xd0, 1.0f, gcol);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_HYPERBLASTER_GLOW, gcol);
                    VectorCopy(ent.origin, cent->lerp_origin);
                    has_trail = true;
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 0.15f, 1, 0.15f);
            } else if (Com_GameIsKMQ2() && (effects & EF_IONRIPPER)) {
                if (efx_on) {
                    static const float rcol[3] = { 1.0f, 0.22f, 0.18f };
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_HYPERBLASTER, 0xe8, 1.0f, rcol);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_HYPERBLASTER_GLOW, rcol);
                    VectorCopy(ent.origin, cent->lerp_origin);
                    has_trail = true;
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 0.15f, 0.15f);
            } else {
                if (efx_on) {
                    static const float hcol[3] = { 1.0f, 0.86f, 0.20f };
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_HYPERBLASTER, 0xe0, 1.0f, hcol);
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_HYPERBLASTER_GLOW, hcol);
                    VectorCopy(ent.origin, cent->lerp_origin);
                    has_trail = true;
                }
                CL_AddEntityLight(s1, effects, ent.origin, 200, 1, 1, Com_GameIsBlendo() ? 0.15f : 0);
            }
        } else if (effects & EF_GIB) {
            if (efx_on && R_EnhancedFX_GoreEnabled()) {
                if (!cent->gore_gib_noted) {
                    vec3_t gib_step;
                    VectorSubtract(s1->origin, cent->prev.origin, gib_step);
                    const bool gib_fresh = ((cent->prev.effects & (EF_GIB | EF_GREENGIB)) == 0) ||
                                           (cent->prev.modelindex != s1->modelindex) ||
                                           (DotProduct(gib_step, gib_step) >= 4.0f);
                    if (gib_fresh) {
                        CL_EnhancedFX_NoteGibEvent(s1->number, ent.origin, false);
                        cent->gore_gib_noted = true;
                    }
                }
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_GIB, 0xe8, 1.0f, NULL);
                VectorCopy(ent.origin, cent->lerp_origin);
            } else {
                CL_DiminishingTrail(cent, ent.origin, DT_GIB);
            }
            has_trail = true;
        } else if (effects & EF_GRENADE) {
            if (!(cl_disable_particles->integer & NOPART_GRENADE_TRAIL)) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_GRENADE, 0, 1.0f, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_DiminishingTrail(cent, ent.origin, DT_GRENADE);
                }
                has_trail = true;
            }
        } else if (effects & EF_FLIES) {
            if (efx_on)
                CL_EnhancedFX_SpawnSpecial(ent.origin, vec3_origin, CL_FX_SPECIAL_FLIES, 0, 8, 1.0f, 0.0f);
            else
                CL_FlyEffect(cent, ent.origin);
        } else if (effects & EF_BFG) {
            static const uint16_t bfg_lightramp[6] = {300, 400, 600, 300, 150, 75};
            if (effects & EF_ANIM_ALLFAST) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_BFG_ORB, NULL);
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_BFG, 0xd0, 1.0f, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                    has_trail = true;
                } else {
                    CL_BfgParticles(&ent);
                }
                i = 200;
            } else if (cl.csr.extended || cl_smooth_explosions->integer) {
                i = bfg_lightramp[Q_clip(ent.oldframe, 0, 5)] * ent.backlerp +
                    bfg_lightramp[Q_clip(ent.frame,    0, 5)] * (1.0f - ent.backlerp);
            } else {
                i = bfg_lightramp[Q_clip(s1->frame, 0, 5)];
            }
            CL_AddEntityLight(s1, effects, ent.origin, i, 0, 1, 0);
        } else if (effects & EF_TRAP) {
            ent.origin[2] += 32;
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                  CL_FX_EMITTER_TRAP_VORTEX, NULL);
                if (CL_FRAMESYNC)
                    CL_EnhancedFX_SpawnSpecial(ent.origin, vec3_origin, CL_FX_SPECIAL_GRAVITY_WELL, 0xe0, 6, 1.0f, 0.0f);
            } else {
                CL_TrapParticles(cent, ent.origin);
            }
            i = (Com_SlowRand() % 100) + 100;
            CL_AddEntityLight(s1, effects, ent.origin, i, 1, 0.8f, 0.1f);
        } else if (effects & EF_FLAG1) {
            if (Com_GameIsKMQ2() && (effects & EF_FLAG2)) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_FLAG, 209, 1.0f, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_FlagTrail(cent, ent.origin, 209);
                }
                CL_AddEntityLight(s1, effects, ent.origin, 255, 0.1f, 1.0f, 0.1f);
            } else {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_FLAG, 242, 1.0f, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_FlagTrail(cent, ent.origin, 242);
                }
                CL_AddEntityLight(s1, effects, ent.origin, 225, 1, 0.1f, 0.1f);
            }
            has_trail = true;
        } else if (effects & EF_FLAG2) {
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_FLAG, 115, 1.0f, NULL);
                VectorCopy(ent.origin, cent->lerp_origin);
            } else {
                CL_FlagTrail(cent, ent.origin, 115);
            }
            CL_AddEntityLight(s1, effects, ent.origin, 225, 0.1f, 0.1f, 1);
            has_trail = true;
        } else if (effects & EF_TAGTRAIL) {
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_TAG, 220, 1.0f, NULL);
                VectorCopy(ent.origin, cent->lerp_origin);
            } else {
                CL_TagTrail(cent, ent.origin, 220);
            }
            CL_AddEntityLight(s1, effects, ent.origin, 225, 1.0f, 1.0f, 0.0f);
            has_trail = true;
        } else if (effects & EF_TRACKERTRAIL) {
            if (effects & EF_TRACKER) {
                float intensity = 50 + (500 * (sinf(cl.time / 500.0f) + 1.0f));
                CL_AddEntityLight(s1, effects, ent.origin, intensity, -1.0f, -1.0f, -1.0f);
            } else {
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(ent.origin, vec3_origin, CL_FX_SPECIAL_TRACKER_SHELL, 0, 1, 1.0f, 0.0f);
                else
                    CL_Tracker_Shell(cent, ent.origin);
                CL_AddEntityLight(s1, effects, ent.origin, 155, -1.0f, -1.0f, -1.0f);
            }
        } else if (effects & EF_TRACKER) {
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_TRACKER, 0, 1.0f, NULL);
                VectorCopy(ent.origin, cent->lerp_origin);
            } else {
                CL_TrackerTrail(cent, ent.origin);
            }
            CL_AddEntityLight(s1, effects, ent.origin, 200, -1, -1, -1);
            has_trail = true;
        } else if (effects & EF_GREENGIB) {
            if (efx_on && R_EnhancedFX_GoreEnabled()) {
                if (!cent->gore_gib_noted) {
                    vec3_t gib_step;
                    VectorSubtract(s1->origin, cent->prev.origin, gib_step);
                    const bool gib_fresh = ((cent->prev.effects & (EF_GIB | EF_GREENGIB)) == 0) ||
                                           (cent->prev.modelindex != s1->modelindex) ||
                                           (DotProduct(gib_step, gib_step) >= 4.0f);
                    if (gib_fresh) {
                        CL_EnhancedFX_NoteGibEvent(s1->number, ent.origin, true);
                        cent->gore_gib_noted = true;
                    }
                }
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_GREENGIB, 0xdf, 1.0f, NULL);
                VectorCopy(ent.origin, cent->lerp_origin);
            } else {
                CL_DiminishingTrail(cent, ent.origin, DT_GREENGIB);
            }
            has_trail = true;
        } else if (effects & EF_IONRIPPER) {
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_IONRIPPER, 0xe4, 1.0f, NULL);
                CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                  CL_FX_EMITTER_IONRIPPER_GLOW, NULL);
                VectorCopy(ent.origin, cent->lerp_origin);
            } else {
                CL_IonripperTrail(cent, ent.origin);
            }
            CL_AddEntityLight(s1, effects, ent.origin, 100, 1, 0.5f, 0.5f);
            has_trail = true;
        } else if (effects & EF_BLUEHYPERBLASTER) {
            if (efx_on) {
                static const float bluec[3] = { 0.20f, 0.45f, 1.0f };
                CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                CL_FX_TRAIL_HYPERBLASTER, 0xb0, 1.0f, bluec);
                CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                  CL_FX_EMITTER_HYPERBLASTER_GLOW, bluec);
                VectorCopy(ent.origin, cent->lerp_origin);
                has_trail = true;
            }
            CL_AddEntityLight(s1, effects, ent.origin, 200, 0, 0, 1);
        } else if (effects & EF_PLASMA) {
            if (effects & EF_ANIM_ALLFAST) {
                if (efx_on) {
                    CL_EnhancedFX_UpdateEntityEmitter(s1->number, ent.origin,
                                                      CL_FX_EMITTER_PHALANX_ORB, NULL);
                    CL_EnhancedFX_UpdateEntityTrail(s1->number, cent->lerp_origin, ent.origin,
                                                    CL_FX_TRAIL_PLASMA, 0xe0, 1.0f, NULL);
                    VectorCopy(ent.origin, cent->lerp_origin);
                } else {
                    CL_BlasterTrail(cent, ent.origin);
                }
                has_trail = true;
            }
            CL_AddEntityLight(s1, effects, ent.origin, 130, 1, 0.5f, 0.5f);
        }

skip:
        if (!has_trail)
            VectorCopy(ent.origin, cent->lerp_origin);
    }
    if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo()) {
        CL_LiquidSplash_FinishFrame(cl.frame.number, cl.time * 0.001f);
    }
}

static const centity_t *get_player_entity(void)
{
    if (cl.frame.clientNum < 0)
        return NULL;

    const centity_t *ent = &cl_entities[cl.frame.clientNum + 1];

    if (ent->serverframe != cl.frame.number)
        return NULL;
    if (!ent->current.modelindex)
        return NULL;

    return ent;
}

static int shell_effect_hack(const centity_t *ent)
{
    int flags = 0;

    if (ent->current.effects & EF_PENT)
        flags |= RF_SHELL_RED;
    if (ent->current.effects & EF_QUAD)
        flags |= RF_SHELL_BLUE;
    if (ent->current.effects & EF_DOUBLE)
        flags |= RF_SHELL_DOUBLE;
    if (ent->current.effects & EF_HALF_DAMAGE)
        flags |= RF_SHELL_HALF_DAM;

    if (cl.csr.extended) {
        if (ent->current.effects & EF_DUALFIRE)
            flags |= RF_SHELL_LITE_GREEN;
        if (ent->current.effects & EF_COLOR_SHELL)
            flags |= ent->current.renderfx & RF_SHELL_MASK;
    }

    return flags;
}

/*
==============
CL_AddViewWeapon
==============
*/
static void CL_AddViewWeapon(void)
{
    if (Com_GameIsKingpin()) {
        CL_KP_AddViewWeapon();
        return;
    }

    const centity_t *ent;
    const player_state_t *ps, *ops;
    entity_t    gun;        // view model
    int         i, flags;

    // hide first-person weapon during demo free-camera flight
    if (cls.demo.playback && CL_CompMP_DemoFreecamActive()) {
        return;
    }

    // allow the gun to be completely removed (including per-weapon weapcfg override)
    const int eff_cl_gun = CL_CompMP_GetEffectiveClGun(cl_gun->integer);
    if (eff_cl_gun < 1) {
        return;
    }

    if (eff_cl_gun == 1) {
        // don't draw gun if in wide angle view
        if (cls.demo.playback && cls.demo.compat && cl.frame.ps.fov > 90) {
            return;
        }
        // don't draw gun if center handed
        if (info_hand->integer == 2) {
            return;
        }
    }

    // find states to interpolate between
    ps = CL_KEYPS;
    ops = CL_OLDKEYPS;

    memset(&gun, 0, sizeof(gun));

    if (gun_model) {
        gun.model = gun_model;  // development tool
    } else {
        gun.model = cl.model_draw[ps->gunindex];
        gun.skinnum = ps->gunskin;
    }
    if (!gun.model) {
        return;
    }

    bool skip_bob = info_bobskip && info_bobskip->integer != 0;
    bool no_weapon_lerp = cl.game_api == Q2PROTO_GAME_RERELEASE && (ps->rdflags & RDF_NO_WEAPON_LERP);

    // set up gun position
    if (skip_bob) {
        VectorCopy(cl.refdef.vieworg, gun.origin);
        VectorCopy(cl.refdef.viewangles, gun.angles);
    } else if (no_weapon_lerp) {
        for (i = 0; i < 3; i++) {
            gun.origin[i] = cl.refdef.vieworg[i] + ps->gunoffset[i];
            gun.angles[i] = cl.refdef.viewangles[i] + ps->gunangles[i];
        }
    } else {
        for (i = 0; i < 3; i++) {
            gun.origin[i] = cl.refdef.vieworg[i] + ops->gunoffset[i] +
                            CL_KEYLERPFRAC * (ps->gunoffset[i] - ops->gunoffset[i]);
            gun.angles[i] = cl.refdef.viewangles[i] + LerpAngle(ops->gunangles[i],
                            ps->gunangles[i], CL_KEYLERPFRAC);
        }
    }

    VectorMA(gun.origin, cl_gun_y->value, cl.v_forward, gun.origin);
    VectorMA(gun.origin, cl_gun_x->value, cl.v_right, gun.origin);
    VectorMA(gun.origin, cl_gun_z->value, cl.v_up, gun.origin);

    VectorCopy(gun.origin, gun.oldorigin);      // don't lerp at all

    if (gun_frame) {
        gun.frame = gun_frame;  // development tool
        gun.oldframe = gun_frame;   // development tool
    } else {
// KEX
        if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
            if (no_weapon_lerp || ops->gunindex != ps->gunindex) { // don't lerp on weapon swap or RDF_NO_WEAPON_LERP
                cl.weapon.frame = cl.weapon.last_frame = ps->gunframe;
                cl.weapon.server_time = cl.servertime;
            } else if (cl.weapon.frame == -1 || cl.weapon.frame != ps->gunframe) {
                cl.weapon.frame = ps->gunframe;
                cl.weapon.last_frame = ops->gunframe;
                cl.weapon.server_time = cl.servertime;
            }

            if (no_weapon_lerp) {
                gun.backlerp = 0.0f;
            } else {
                const float gun_ms = 1.f / (!ps->gunrate ? 10 : ps->gunrate) * 1000.f;
                gun.backlerp = Q_clipf(1.f - ((cl.time - ((float) cl.weapon.server_time - cl.frametime.time)) / gun_ms), 0.0f, 1.f);
            }
            gun.frame = cl.weapon.frame;
            gun.oldframe = cl.weapon.last_frame;
        } else {
// KEX
            gun.frame = ps->gunframe;
            if (gun.frame == 0 || ops->gunindex != ps->gunindex) {
                gun.oldframe = gun.frame; // just changed weapons, don't lerp from old
                gun.backlerp = 0.0f;
            } else {
                gun.oldframe = ops->gunframe;
                gun.backlerp = 1.0f - CL_KEYLERPFRAC;
            }
        }
    }

    gun.flags = RF_MINLIGHT | RF_DEPTHHACK | RF_WEAPONMODEL;
    gun.owner_entity = cl.frame.clientNum + 1;
    gun.alpha = CL_CompMP_GetEffectiveGunAlpha(Cvar_ClampValue(cl_gunalpha, 0.1f, 1.0f));

    ent = get_player_entity();

    // add alpha from cvar or player entity
    if (ent && gun.alpha == 1.0f)
        gun.alpha = lerp_entity_alpha(ent);

    if (gun.alpha != 1.0f)
        gun.flags |= RF_TRANSLUCENT;

    V_AddEntity(&gun);

    // add shell effect from player entity
    if (ent && (flags = shell_effect_hack(ent))) {
        gun.alpha *= 0.30f;
        gun.flags |= flags | RF_TRANSLUCENT;
        V_AddEntity(&gun);
    }

    // Track first-person weapon barrel tip for 3D viewmodel muzzle flashes
    if (R_EnhancedFX_IsEnabled() && !Com_GameIsBlendo()) {
        vec3_t g_fwd, g_right, g_up, barrel_tip;
        AngleVectors(gun.angles, g_fwd, g_right, g_up);
        float hand_sign = 1.0f;
        if (cl_gun && cl_gun->integer == 3)
            hand_sign = -1.0f;
        else if (cl_gun && cl_gun->integer == 2)
            hand_sign = 1.0f;
        else if (info_hand && info_hand->integer == 1)
            hand_sign = -1.0f;
        else if (info_hand && info_hand->integer == 2)
            hand_sign = 0.0f;
        const bool has_mz_ofs = (cl.weapon.muzzle.time > 0 && cl.time - cl.weapon.muzzle.time <= 150);
        const float ofx = has_mz_ofs ? cl.weapon.muzzle.offset[0] : 22.0f;
        const float ofy = (has_mz_ofs ? cl.weapon.muzzle.offset[1] : 6.0f) * hand_sign;
        const float ofz = has_mz_ofs ? cl.weapon.muzzle.offset[2] : -6.5f;
        VectorCopy(gun.origin, barrel_tip);
        VectorMA(barrel_tip, ofx, g_fwd, barrel_tip);
        VectorMA(barrel_tip, ofy, g_right, barrel_tip);
        VectorMA(barrel_tip, ofz, g_up, barrel_tip);
        /* Keep world_origin NULL so mirrors/third-person keep dl->origin untouched */
        CL_EnhancedFX_TrackViewMuzzleFlash(cl.frame.clientNum + 1,
                                           barrel_tip, g_fwd, g_right, NULL);
        return;
    }

    // add muzzle flash (Classic mode legacy 2D sprite)
    if (!cl.weapon.muzzle.model)
        return;

    if (cl.time - cl.weapon.muzzle.time > 50) {
        cl.weapon.muzzle.model = 0;
        return;
    }

    gun.flags = RF_FULLBRIGHT | RF_DEPTHHACK | RF_WEAPONMODEL | RF_TRANSLUCENT;
    gun.alpha = 1.0f;
    gun.model = cl.weapon.muzzle.model;
    gun.skinnum = 0;
    VectorSet(gun.scale, cl.weapon.muzzle.scale, cl.weapon.muzzle.scale, cl.weapon.muzzle.scale);
    gun.backlerp = 0.0f;
    gun.frame = gun.oldframe = 0;
    gun.backlerp = 0.f;
    gun.frame = gun.oldframe = 0;

    vec3_t forward, right, up;
    AngleVectors(gun.angles, forward, right, up);

    VectorMA(gun.origin, cl.weapon.muzzle.offset[0], forward, gun.origin);
    VectorMA(gun.origin, cl.weapon.muzzle.offset[1], right, gun.origin);
    VectorMA(gun.origin, cl.weapon.muzzle.offset[2], up, gun.origin);

    VectorCopy(cl.refdef.viewangles, gun.angles);
    gun.angles[2] += cl.weapon.muzzle.roll;
            
    V_AddEntity(&gun);
}

static void CL_AddBlendoPlayerAttachment(const player_state_t *ps, const player_state_t *ops,
                                         int modelIndex, int skin, int frame, int offset_z)
{
    if (cl_gun->integer < 1 || ps->fov > 180.0f)
        return;
    if (modelIndex <= 0 || (unsigned)modelIndex >= cl.csr.max_models)
        return;

    qhandle_t model = cl.model_draw[modelIndex];
    if (!model)
        return;

    entity_t gun;
    memset(&gun, 0, sizeof(gun));
    gun.model = model;
    for (int i = 0; i < 3; i++) {
        gun.origin[i] = cl.refdef.vieworg[i] + ops->gunoffset[i] +
                        CL_KEYLERPFRAC * (ps->gunoffset[i] - ops->gunoffset[i]);
        if (i != 0)
            gun.angles[i] = cl.refdef.viewangles[i] +
                            LerpAngle(ops->gunangles[i], ps->gunangles[i], CL_KEYLERPFRAC);
    }
    gun.origin[2] += (float)offset_z;
    gun.frame = frame;
    gun.oldframe = frame;
    gun.skinnum = skin;
    gun.flags = RF_MINLIGHT | RF_DEPTHHACK;
    gun.alpha = 1.0f;
    gun.backlerp = 1.0f - CL_KEYLERPFRAC;
    VectorCopy(gun.origin, gun.oldorigin);
    V_AddEntity(&gun);
}

static void CL_AddBlendoGunArms(const player_state_t *ps, const player_state_t *ops,
                                int modelIndex, float yaw, float pitch)
{
    if (cl_gun->integer < 1 || ps->fov > 180.0f)
        return;
    if (modelIndex <= 0 || (unsigned)modelIndex >= cl.csr.max_models)
        return;

    qhandle_t model = cl.model_draw[modelIndex];
    if (!model)
        return;

    vec3_t viewang, forward, right;
    VectorCopy(cl.refdef.viewangles, viewang);
    viewang[PITCH] = 0.0f;
    AngleVectors(viewang, forward, right, NULL);

    for (int k = 0; k < 2; k++) {
        entity_t gun;
        memset(&gun, 0, sizeof(gun));
        gun.model = model;
        for (int i = 0; i < 3; i++) {
            gun.origin[i] = cl.refdef.vieworg[i] + ops->gunoffset[i] +
                            CL_KEYLERPFRAC * (ps->gunoffset[i] - ops->gunoffset[i]);
            if (i != 0)
                gun.angles[i] = cl.refdef.viewangles[i] +
                                LerpAngle(ops->gunangles[i], ps->gunangles[i], CL_KEYLERPFRAC);
        }
        gun.angles[YAW] += yaw;
        gun.angles[PITCH] += pitch;
        VectorMA(gun.origin, (k == 0) ? 4.6f : -4.6f, right, gun.origin);
        VectorMA(gun.origin, 23.0f, forward, gun.origin);
        gun.origin[2] -= 20.0f;
        gun.alpha = 1.0f;
        gun.backlerp = 1.0f - CL_KEYLERPFRAC;
        VectorCopy(gun.origin, gun.oldorigin);
        V_AddEntity(&gun);
    }
}

static void CL_SetupFirstPersonView(void)
{
    // add kick angles (scaled by REND-08 cl_viewShake 0..1)
    if (cl_kickangles->integer && !(info_bobskip && info_bobskip->integer)) {
        static cvar_t *vs = NULL;
        if (!vs) vs = Cvar_FindVar("cl_viewShake");
        const float shake_scale = vs ? Q_clipf(vs->value, 0.0f, 1.0f) : 1.0f;
        if (shake_scale > 0.0f) {
            vec3_t kickangles;
            LerpAngles(CL_OLDKEYPS->kick_angles, CL_KEYPS->kick_angles, CL_KEYLERPFRAC, kickangles);
            VectorMA(cl.refdef.viewangles, shake_scale, kickangles, cl.refdef.viewangles);
        }
    }

    // add the weapon
    CL_AddViewWeapon();

    // Thirty Flights of Loving first-person attachments and dual gun arms
    if (Com_GameIsBlendo()) {
        const player_state_t *ps = CL_KEYPS;
        const player_state_t *ops = CL_OLDKEYPS;

        if (ps->stats[KMQ2_STAT_ATTACHMENT1] > 0) {
            CL_AddBlendoPlayerAttachment(ps, ops,
                ps->stats[KMQ2_STAT_ATTACHMENT1],
                ps->stats[KMQ2_STAT_ATTACHMENT1SKIN],
                ps->stats[KMQ2_STAT_ATTACHMENT1FRAME],
                ps->stats[KMQ2_STAT_ATTACHMENT1HEIGHT]);
        }
        if (ps->stats[KMQ2_STAT_ATTACHMENT2] > 0) {
            CL_AddBlendoPlayerAttachment(ps, ops,
                ps->stats[KMQ2_STAT_ATTACHMENT2],
                ps->stats[KMQ2_STAT_ATTACHMENT2SKIN],
                ps->stats[KMQ2_STAT_ATTACHMENT2FRAME],
                ps->stats[KMQ2_STAT_ATTACHMENT2HEIGHT]);
        }
        if (ps->stats[KMQ2_STAT_GUNARMS] > 0) {
            CL_AddBlendoGunArms(ps, ops,
                ps->stats[KMQ2_STAT_GUNARMS],
                (float)ps->stats[KMQ2_STAT_GUNARM_YAW],
                (float)ps->stats[KMQ2_STAT_GUNARM_PITCH]);
        }
    }

    cl.thirdPersonView = false;
}

// need to interpolate bmodel positions, or third person view would be very jerky
static void CL_LerpedTrace(trace_t *tr, const vec3_t start, const vec3_t end,
                           const vec3_t mins, const vec3_t maxs, int contentmask)
{
    trace_t trace;
    const centity_t *ent;
    const mmodel_t *cmodel;
    vec3_t org, ang;

    // check against world
    CM_BoxTrace(tr, start, end, mins, maxs, cl.bsp->nodes, contentmask, cl.csr.extended);
    tr->ent = (struct edict_s *)cl_entities;
    if (tr->fraction == 0)
        return;     // blocked by the world

    // check all other solid models
    for (int i = 0; i < cl.numSolidEntities; i++) {
        ent = cl.solidEntities[i];

        // special value for bmodel
        if (ent->current.solid != PACKED_BSP)
            continue;

        cmodel = cl.model_clip[ent->current.modelindex];
        if (!cmodel)
            continue;

        LerpVector(ent->prev.origin, ent->current.origin, cl.lerpfrac, org);
        LerpAngles(ent->prev.angles, ent->current.angles, cl.lerpfrac, ang);

        CM_TransformedBoxTrace(&trace, start, end, mins, maxs, cmodel->headnode,
                               contentmask, org, ang, cl.csr.extended);

        CM_ClipEntity(tr, &trace, (struct edict_s *)ent);
    }
}

/*
===============
CL_SetupThirdPersionView
===============
*/
static void CL_SetupThirdPersionView(void)
{
    static const vec3_t mins = { -4, -4, -4 };
    static const vec3_t maxs = {  4,  4,  4 };
    vec3_t focus;
    float fscale, rscale;
    float dist, angle, range;
    trace_t trace;

    // if dead, set a nice view angle
    if (cl.frame.ps.stats[STAT_HEALTH] <= 0) {
        cl.refdef.viewangles[ROLL] = 0;
        cl.refdef.viewangles[PITCH] = 10;
    }

    VectorMA(cl.refdef.vieworg, 512, cl.v_forward, focus);
    cl.refdef.vieworg[2] += 8;

    cl.refdef.viewangles[PITCH] *= 0.5f;
    AngleVectors(cl.refdef.viewangles, cl.v_forward, cl.v_right, cl.v_up);

    angle = DEG2RAD(cl_thirdperson_angle->value);
    range = cl_thirdperson_range->value;
    fscale = cosf(angle);
    rscale = sinf(angle);
    VectorMA(cl.refdef.vieworg, -range * fscale, cl.v_forward, cl.refdef.vieworg);
    VectorMA(cl.refdef.vieworg, -range * rscale, cl.v_right, cl.refdef.vieworg);

    CL_LerpedTrace(&trace, cl.playerEntityOrigin, cl.refdef.vieworg, mins, maxs, CONTENTS_SOLID);
    VectorCopy(trace.endpos, cl.refdef.vieworg);
    cl.thirdPersonAlpha = trace.fraction;

    VectorSubtract(focus, cl.refdef.vieworg, focus);
    dist = sqrtf(focus[0] * focus[0] + focus[1] * focus[1]);

    cl.refdef.viewangles[PITCH] = -RAD2DEG(atan2f(focus[2], dist));
    cl.refdef.viewangles[YAW] -= cl_thirdperson_angle->value;

    cl.thirdPersonView = true;
}

static void CL_FinishViewValues(void)
{
    if (Com_GameIsHeretic2()) {
        H2_CL_ApplyThirdPersonCamera();
        return;
    }
    if (cl_thirdperson->integer && get_player_entity())
        CL_SetupThirdPersionView();
    else
        CL_SetupFirstPersonView();
}

static inline float lerp_client_fov(float ofov, float nfov, float lerp)
{
    if (cls.demo.playback && !cls.demo.compat) {
        int fov = info_fov->integer;

        if (fov < 1)
            fov = 90;
        else if (fov > 160)
            fov = 160;

        if (info_uf->integer & UF_LOCALFOV)
            return fov;

        if (!(info_uf->integer & UF_PLAYERFOV)) {
            if (ofov >= 90)
                ofov = fov;
            if (nfov >= 90)
                nfov = fov;
        }
    }

    return ofov + lerp * (nfov - ofov);
}

static void lerp_screen_blend(const vec4_t from, const vec4_t to, float lerp, vec4_t out)
{
    if (from[3] <= 0.0f && to[3] <= 0.0f) {
        Vector4Clear(out);
    } else if (from[3] <= 0.0f) {
        // fade-in from clear: hold target RGB and interpolate alpha from 0
        VectorCopy(to, out);
        out[3] = lerp * to[3];
    } else if (to[3] <= 0.0f) {
        // fade-out to clear: hold source RGB and interpolate alpha toward 0
        VectorCopy(from, out);
        out[3] = (1.0f - lerp) * from[3];
    } else {
        Vector4Lerp(from, to, lerp, out);
    }
}

/*
===============
CL_CalcViewValues

Sets cl.refdef view values and sound spatialization params.
Usually called from CL_AddEntities, but may be directly called from the main
loop if rendering is disabled but sound is running.
===============
*/
void CL_CalcViewValues(void)
{
    const player_state_t *ps, *ops;
    vec3_t viewoffset;
    float lerp;

    if (!cl.frame.valid) {
        return;
    }

    // find states to interpolate between
    ps = &cl.frame.ps;
    ops = &cl.oldframe.ps;

    lerp = cl.lerpfrac;

    float viewheight;

    // calculate the origin
    if (!cls.demo.playback && cl_predict->integer &&
        ps->pmove.pm_type < PM_DEAD &&
        !(ps->pmove.pm_flags & PMF_NO_PREDICTION)) {
        // use predicted values
        unsigned delta = cls.realtime - cl.predicted_step_time;
        float backlerp = lerp - 1.0f;

        VectorMA(cl.predicted_origin, backlerp, cl.prediction_error, cl.refdef.vieworg);

        // smooth out stair climbing
        if (delta < STEP_TIME) {
            cl.refdef.vieworg[2] -= cl.predicted_step * (STEP_TIME - delta) * (1.f / STEP_TIME);
        }
    } else {
        // just use interpolated values
        for (int i = 0; i < 3; i++) {
            cl.refdef.vieworg[i] = ops->pmove.origin[i] +
                lerp * (ps->pmove.origin[i] - ops->pmove.origin[i]);
        }
    }

    /* Guard against retail SP level-exit out-of-world flash (#120): maps without
     * info_player_intermission (e.g. fact1) place PM_FREEZE at (0,0,0) in solid
     * void for one server tick before gamemap triggers. Hold the last valid
     * non-solid view origin instead of jumping into solid void. */
    {
        static vec3_t s_last_valid_vieworg;
        static int    s_last_valid_servercount = -1;

        if (s_last_valid_servercount != cl.servercount) {
            VectorCopy(cl.refdef.vieworg, s_last_valid_vieworg);
            s_last_valid_servercount = cl.servercount;
        }

        if (ps->pmove.pm_type == PM_FREEZE &&
            ps->pmove.origin[0] == 0.0f &&
            ps->pmove.origin[1] == 0.0f &&
            ps->pmove.origin[2] == 0.0f &&
            cl.bsp && cl.bsp->nodes &&
            (CM_PointContents(ps->pmove.origin, cl.bsp->nodes, cl.csr.extended) & CONTENTS_SOLID)) {
            VectorCopy(s_last_valid_vieworg, cl.refdef.vieworg);
        } else if (ps->pmove.pm_type < PM_DEAD &&
                   cl.bsp && cl.bsp->nodes &&
                   !(CM_PointContents(cl.refdef.vieworg, cl.bsp->nodes, cl.csr.extended) & CONTENTS_SOLID)) {
            VectorCopy(cl.refdef.vieworg, s_last_valid_vieworg);
        }
    }
    
    // Record viewheight changes
    if (cl.current_viewheight != ps->pmove.viewheight) {
        cl.prev_viewheight = cl.current_viewheight;
        cl.current_viewheight = ps->pmove.viewheight;
        cl.viewheight_change_time = cl.time;
    }

    // if not running a demo or on a locked frame, add the local angle movement
    if (cls.demo.playback) {
        if (cls.key_dest == KEY_GAME && Key_IsDown(K_SHIFT)) {
            VectorCopy(cl.viewangles, cl.refdef.viewangles);
        } else {
            LerpAngles(ops->viewangles, ps->viewangles, lerp,
                       cl.refdef.viewangles);
        }
    } else if (ps->pmove.pm_type < PM_DEAD) {
        // use predicted values
        VectorCopy(cl.predicted_angles, cl.refdef.viewangles);
    } else if (ops->pmove.pm_type < PM_DEAD && cls.serverProtocol > PROTOCOL_VERSION_DEFAULT) {
        // lerp from predicted angles, since enhanced servers
        // do not send viewangles each frame
        LerpAngles(cl.predicted_angles, ps->viewangles, lerp, cl.refdef.viewangles);
    } else {
        // just use interpolated values
        LerpAngles(ops->viewangles, ps->viewangles, lerp, cl.refdef.viewangles);
    }

    // Opt-in presentation-only late look (in_lateLook 1, default 0): updates drawn
    // camera and viewmodel without modifying authoritative cl.viewangles or usercmd_t.
    // cl.refdef.viewangles is already in world space (delta_angles included), so pass 0.0f.
    IN_LateLook_ApplyToView(cl.refdef.viewangles,
                            0.0f,
                            !cls.demo.playback && !sv_paused->integer && ps->pmove.pm_type < PM_DEAD);

    if (cl.csr.extended) {
        lerp_screen_blend(ops->screen_blend, ps->screen_blend, cl.lerpfrac, cl.refdef.screen_blend);
        lerp_screen_blend(ops->damage_blend, ps->damage_blend, cl.lerpfrac, cl.refdef.damage_blend);
    } else {
        Vector4Copy(ps->screen_blend, cl.refdef.screen_blend);
        Vector4Copy(ps->damage_blend, cl.refdef.damage_blend);
    }
    // Mix in screen_blend from cgame pmove
    // FIXME: Should also be interpolated?...
    if(cl.predicted_screen_blend[3] > 0) {
        float a2 = cl.refdef.screen_blend[3] + (1 - cl.refdef.screen_blend[3]) * cl.predicted_screen_blend[3]; // new total alpha
        float a3 = cl.refdef.screen_blend[3] / a2;					// fraction of color from old

        LerpVector(cl.predicted_screen_blend, cl.refdef.screen_blend, a3, cl.refdef.screen_blend);
        cl.refdef.screen_blend[3] = a2;
    }


    bool skip_bob = info_bobskip && info_bobskip->integer != 0;
    if (skip_bob) {
        Vector4Clear(cl.refdef.damage_blend);
    }

#if USE_FPS
    ps = &cl.keyframe.ps;
    ops = &cl.oldkeyframe.ps;

    lerp = cl.keylerpfrac;
#endif

    // interpolate field of view (with per-weapon override and smooth +zoom)
    cl.base_fov_x = lerp_client_fov(ops->fov, ps->fov, lerp);
    cl.fov_x = cl.base_fov_x;
    if (!cls.demo.playback) {
        cl.fov_x = CL_CompMP_GetEffectiveFov(cl.base_fov_x);
    }
    cl.fov_y = V_CalcFov(cl.fov_x, 4, 3);

    if (skip_bob && cl.frame.ps.pmove.pm_type == PM_NORMAL) {
        if (cl.game_api == Q2PROTO_GAME_RERELEASE) {
            // Rerelease separates crouch/stand viewheight into pmove.viewheight
            VectorClear(viewoffset);
        } else if (Com_GameIsKingpin()) {
            VectorClear(viewoffset);
            viewoffset[2] = (cl.frame.ps.pmove.pm_flags & PMF_DUCKED) ? 18.0f : 36.0f;
        } else {
            // Classic Q2 folds standing/crouching eye height into viewoffset[2];
            // keep clean eye height without walking bob or fall dip
            VectorClear(viewoffset);
            viewoffset[2] = (cl.frame.ps.pmove.pm_flags & PMF_DUCKED) ? -2.0f : 22.0f;
        }
    } else {
        LerpVector(ops->viewoffset, ps->viewoffset, lerp, viewoffset);
    }

    AngleVectors(cl.refdef.viewangles, cl.v_forward, cl.v_right, cl.v_up);

    VectorCopy(cl.refdef.vieworg, cl.playerEntityOrigin);
    VectorCopy(cl.refdef.viewangles, cl.playerEntityAngles);

    if (cl.playerEntityAngles[PITCH] > 180) {
        cl.playerEntityAngles[PITCH] -= 360;
    }

    cl.playerEntityAngles[PITCH] = cl.playerEntityAngles[PITCH] / 3;

    VectorAdd(cl.refdef.vieworg, viewoffset, cl.refdef.vieworg);

    // Smooth out view height over 100ms
    float viewheight_lerp = 100.0f - Q_clipf((float)(cl.time - cl.viewheight_change_time), 0.0f, 100.0f);
    viewheight = cl.current_viewheight + (float)(cl.prev_viewheight - cl.current_viewheight) * viewheight_lerp * 0.01f;

    cl.refdef.vieworg[2] += viewheight;

    if (cls.demo.playback && CL_CompMP_DemoFreecamActive()) {
        CL_CompMP_ApplyDemoFreecam(cl.refdef.vieworg, cl.refdef.viewangles, cls.frametime);
        AngleVectors(cl.refdef.viewangles, cl.v_forward, cl.v_right, cl.v_up);
    }

    VectorCopy(cl.refdef.vieworg, listener_origin);
    VectorCopy(cl.v_forward, listener_forward);
    VectorCopy(cl.v_right, listener_right);
    VectorCopy(cl.v_up, listener_up);
}

/*
===============
CL_AddEntities

Emits all entities, particles, and lights to the refresh
===============
*/
void CL_AddEntities(void)
{
    CL_CalcViewValues();
    CL_FinishViewValues();
    CL_AddPacketEntities();
    CL_AddTEnts();
    H2_CL_AddEffects();
    CL_AddParticles();
    CL_AddDLights();
    CL_AddLightStyles();
    CL_AddShadowLights();
    LOC_AddLocationsToScene();
}

/*
===============
CL_GetEntitySoundOrigin

Called to get the sound spatialization origin
===============
*/
void CL_GetEntitySoundOrigin(unsigned entnum, vec3_t org)
{
    const centity_t *ent;
    const mmodel_t  *mod;

    if (entnum >= cl.csr.max_edicts)
        Com_Error(ERR_DROP, "%s: bad entity", __func__);

    if (!entnum || entnum == listener_entnum) {
        // should this ever happen?
        VectorCopy(listener_origin, org);
        return;
    }

    // interpolate origin
    ent = &cl_entities[entnum];
    if (ent->serverframe != cl.frame.number &&
        entnum <= (unsigned)cl.maxclients &&
        (cl.frame.ps.pmove.pm_type == PM_SPECTATOR ||
         cl.frame.ps.pmove.pm_type == PM_FREEZE)) {
        /* Classic Protocol 34 first-person chasecam (e.g. OpenTDM/OpenFFA) omits
         * the spectated player's entity from the spectator's frame without
         * updating ps.clientnum; attach entity-sourced sounds to the listener
         * instead of reading a stale pre-spectate origin (#119). */
        VectorCopy(listener_origin, org);
        return;
    }
    LerpVector(ent->prev.origin, ent->current.origin, cl.lerpfrac, org);

    // For BSP brush models: q2re (cl.csr.extended) always uses nearest-point AABB
    // distance per retail contract; classic q2 uses s_bsp_soundpos (default 1 =
    // nearest point, 0 = original 1997 bounding-box center).
    if (ent->current.solid == PACKED_BSP) {
        mod = cl.model_clip[ent->current.modelindex];
        if (mod) {
            bool nearest = cl.csr.extended || S_UseNearestBspSoundOrigin();
            S_ComputeBModelSoundOrigin(org, mod->mins, mod->maxs, listener_origin, nearest, org);
        }
    } else if (cl.csr.extended && (ent->current.renderfx & RF_BEAM)) {
        // for beams, we use the nearest point on the line
        // between the two origins
        vec3_t old_origin;
        LerpVector(ent->prev.old_origin, ent->current.old_origin, cl.lerpfrac, old_origin);

        vec3_t vec, p;
        VectorSubtract(old_origin, org, vec);
        VectorSubtract(listener_origin, org, p);

        float len_sq = DotProduct(vec, vec);
        if (len_sq > 0.0f) {
            float frac = Q_clipf(DotProduct(p, vec) / len_sq, 0.0f, 1.0f);
            VectorMA(org, frac, vec, org);
        }
    }
}

/*
===============
CL_GetEntitySoundRadius

AUD-05: Compute a gentle non-zero physical emitter radius (Quake units) for
large BSP brush-model sound emitters (waterfalls, turbines, lava, doors) so
AL_EXT_SOURCE_RADIUS prevents harsh left/right HRTF ear snaps up close.
===============
*/
float CL_GetEntitySoundRadius(unsigned entnum)
{
    if (Com_GameUsesQ1Runtime())
        return Q1_CL_GetEntitySoundRadius((int)entnum);

    if (!entnum || entnum == (unsigned)listener_entnum || entnum >= cl.csr.max_edicts)
        return 0.0f;

    const centity_t *ent = &cl_entities[entnum];
    if (ent->current.solid != PACKED_BSP)
        return 0.0f;

    const mmodel_t *mod = cl.model_clip[ent->current.modelindex];
    if (!mod)
        return 0.0f;

    float dx = mod->maxs[0] - mod->mins[0];
    float dy = mod->maxs[1] - mod->mins[1];
    float dz = mod->maxs[2] - mod->mins[2];
    float avg = (dx + dy + dz) / 3.0f;
    if (avg < 32.0f)
        return 0.0f;
    return Q_clipf(avg * 0.25f, 8.0f, 64.0f);
}
