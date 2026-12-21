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

/*
 * Heretic II client subsystem: third-person damped camera, clean-room Client
 * Effects renderer, native CS_STATUSBAR HUD bytecode interpreter, .fnt
 * proportional font rendering, .bk tiled backgrounds, and Heretic II input
 * actions/aliases.
 */

#include "client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/heretic2_client.h"
#include "client/liquid_splash.h"
#include "common/game_profile.h"
#include "format/heretic2.h"
#include "renderer/decals.h"
#include "renderer/liquids.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define H2_MAX_CLIENT_FX        512
#define H2_MAX_BK_CACHE         8

typedef struct {
    bool        active;
    bool        persistent;
    int         ent_num;
    uint8_t     fx_type;
    uint8_t     fx_flags;
    vec3_t      origin;
    vec3_t      aux;
    unsigned    start_time;
    unsigned    end_time;
    unsigned    last_particle_time;
} h2_client_fx_t;

typedef struct {
    char        path[MAX_QPATH];
    bool        loaded;
    h2_bk_t     bk;
    qhandle_t   tile_pics[H2_BK_MAX_TILES];
} h2_bk_cache_entry_t;

static cvar_t   *cl_camera_dampfactor;
static cvar_t   *cl_camera_viewmax;
static cvar_t   *cl_camera_viewheight;
static cvar_t   *cl_camera_fpmode;
static cvar_t   *cl_camera_fpoffset;
static cvar_t   *cl_camera_freeze;
static cvar_t   *cl_playertrans;

static bool     h2_cam_valid;
static vec3_t   h2_cam_pos;
static unsigned h2_cam_last_time;

static h2_client_fx_t h2_fx_pool[H2_MAX_CLIENT_FX];

static qhandle_t h2_mod_fire;
static qhandle_t h2_mod_halo;
static qhandle_t h2_mod_haloblue;
static qhandle_t h2_mod_halogreen;
static qhandle_t h2_mod_halored;
static qhandle_t h2_mod_bubble;
static qhandle_t h2_mod_blood;
static qhandle_t h2_mod_bluestar;

static h2_font_t h2_font1;
static qhandle_t h2_font1_pic;
static qhandle_t h2_hud_font;
static int       h2_font1_w;
static int       h2_font1_h;

static h2_bk_cache_entry_t h2_bk_cache[H2_MAX_BK_CACHE];

static uint16_t h2_held_buttons;
static uint16_t h2_sent_buttons;

/* -------------------------------------------------------------------------
 * Input actions & retail Default.cfg / Menus.cfg compatibility commands
 * ------------------------------------------------------------------------- */

static void h2_send_buttons_if_changed(void)
{
    if (cls.state != ca_active || h2_held_buttons == h2_sent_buttons)
        return;
    h2_sent_buttons = h2_held_buttons;
    CL_ClientCommand(va("_h2btn %u", (unsigned)h2_sent_buttons));
}

static void h2_btn_action_down(void)    { h2_held_buttons |= H2_BUTTON_ACTION;     h2_send_buttons_if_changed(); }
static void h2_btn_action_up(void)      { h2_held_buttons &= (uint16_t)~H2_BUTTON_ACTION;     h2_send_buttons_if_changed(); }
static void h2_btn_defend_down(void)    { h2_held_buttons |= H2_BUTTON_DEFEND;     h2_send_buttons_if_changed(); }
static void h2_btn_defend_up(void)      { h2_held_buttons &= (uint16_t)~H2_BUTTON_DEFEND;     h2_send_buttons_if_changed(); }
static void h2_btn_creep_down(void)     { h2_held_buttons |= H2_BUTTON_CREEP;      h2_send_buttons_if_changed(); }
static void h2_btn_creep_up(void)       { h2_held_buttons &= (uint16_t)~H2_BUTTON_CREEP;      h2_send_buttons_if_changed(); }
static void h2_btn_run_down(void)       { h2_held_buttons |= H2_BUTTON_RUN;        h2_send_buttons_if_changed(); }
static void h2_btn_run_up(void)         { h2_held_buttons &= (uint16_t)~H2_BUTTON_RUN;        h2_send_buttons_if_changed(); }
static void h2_btn_lookaround_down(void){ h2_held_buttons |= H2_BUTTON_LOOKAROUND; h2_send_buttons_if_changed(); }
static void h2_btn_lookaround_up(void)  { h2_held_buttons &= (uint16_t)~H2_BUTTON_LOOKAROUND; h2_send_buttons_if_changed(); }
static void h2_btn_quickturn_down(void) { h2_held_buttons |= H2_BUTTON_QUICKTURN;  h2_send_buttons_if_changed(); }
static void h2_btn_quickturn_up(void)   { h2_held_buttons &= (uint16_t)~H2_BUTTON_QUICKTURN;  h2_send_buttons_if_changed(); }
static void h2_btn_inventory_down(void) { h2_held_buttons |= H2_BUTTON_INVENTORY;  h2_send_buttons_if_changed(); }
static void h2_btn_inventory_up(void)   { h2_held_buttons &= (uint16_t)~H2_BUTTON_INVENTORY;  h2_send_buttons_if_changed(); }

static void h2_cmd_defprev(void)  { if (cls.state == ca_active) CL_ClientCommand("defprev"); }
static void h2_cmd_defnext(void)  { if (cls.state == ca_active) CL_ClientCommand("defnext"); }
static void h2_cmd_weapnext(void) { if (cls.state == ca_active) CL_ClientCommand("weapnext"); }
static void h2_cmd_weapprev(void) { if (cls.state == ca_active) CL_ClientCommand("weapprev"); }

static void h2_cmd_toggle_fpmode(void)
{
    if (!cl_camera_fpmode)
        return;
    Cvar_SetInteger(cl_camera_fpmode, cl_camera_fpmode->integer ? 0 : 1, FROM_CONSOLE);
}

static void h2_cmd_bind_compat(void)
{
    /* Retail Default.cfg uses bind_double / bind_command; ignore safely without spam. */
}

static const cmdreg_t h2_cl_cmds[] = {
    { "+action",        h2_btn_action_down },
    { "-action",        h2_btn_action_up },
    { "+defend",        h2_btn_defend_down },
    { "-defend",        h2_btn_defend_up },
    { "+creep",         h2_btn_creep_down },
    { "-creep",         h2_btn_creep_up },
    { "+run",           h2_btn_run_down },
    { "-run",           h2_btn_run_up },
    { "+lookaround",    h2_btn_lookaround_down },
    { "-lookaround",    h2_btn_lookaround_up },
    { "+quickturn",     h2_btn_quickturn_down },
    { "-quickturn",     h2_btn_quickturn_up },
    { "+inventory",     h2_btn_inventory_down },
    { "-inventory",     h2_btn_inventory_up },
    { "defprev",        h2_cmd_defprev },
    { "defnext",        h2_cmd_defnext },
    { "weapnext",       h2_cmd_weapnext },
    { "weapprev",       h2_cmd_weapprev },
    { "toggle_fpmode",  h2_cmd_toggle_fpmode },
    { "bind_double",    h2_cmd_bind_compat },
    { "bind_command",   h2_cmd_bind_compat },
    { NULL }
};

void H2_CL_Init(void)
{
    if (!Com_GameIsHeretic2())
        return;

    cl_camera_dampfactor = Cvar_Get("cl_camera_dampfactor", "0.2", CVAR_ARCHIVE);
    cl_camera_viewmax    = Cvar_Get("cl_camera_viewmax", "96", CVAR_ARCHIVE);
    cl_camera_viewheight = Cvar_Get("cl_camera_viewheight", "20", CVAR_ARCHIVE);
    cl_camera_fpmode     = Cvar_Get("cl_camera_fpmode", "0", CVAR_ARCHIVE);
    cl_camera_fpoffset   = Cvar_Get("cl_camera_fpoffset", "-8", CVAR_ARCHIVE);
    cl_camera_freeze     = Cvar_Get("cl_camera_freeze", "0", 0);
    cl_playertrans       = Cvar_Get("cl_playertrans", "1.0", CVAR_ARCHIVE);

    Cmd_Register(h2_cl_cmds);
    H2_CL_ClearState();
}

void H2_CL_Shutdown(void)
{
    if (!Com_GameIsHeretic2())
        return;
    Cmd_Deregister(h2_cl_cmds);
    H2_CL_ClearState();
}

void H2_CL_ClearState(void)
{
    memset(h2_fx_pool, 0, sizeof(h2_fx_pool));
    memset(h2_bk_cache, 0, sizeof(h2_bk_cache));
    h2_cam_valid = false;
    h2_held_buttons = 0;
    h2_sent_buttons = 0;
}

void H2_CL_RegisterMedia(void)
{
    if (!Com_GameIsHeretic2())
        return;

    h2_mod_fire      = R_RegisterModel("sprites/fx/fire.sp2");
    h2_mod_halo      = R_RegisterModel("sprites/fx/halo.sp2");
    h2_mod_haloblue  = R_RegisterModel("sprites/fx/haloblue.sp2");
    h2_mod_halogreen = R_RegisterModel("sprites/fx/halogreen.sp2");
    h2_mod_halored   = R_RegisterModel("sprites/fx/halored.sp2");
    h2_mod_bubble    = R_RegisterModel("sprites/fx/bubble.sp2");
    h2_mod_blood     = R_RegisterModel("sprites/fx/blood_splat.sp2");
    h2_mod_bluestar  = R_RegisterModel("sprites/fx/bluestar.sp2");

    /* Load proportional bitmap font (font1.fnt + font1.m32) */
    memset(&h2_font1, 0, sizeof(h2_font1));
    h2_font1_pic = 0;
    h2_hud_font = R_RegisterFont("misc/conchars");
    h2_font1_w = 0;
    h2_font1_h = 0;

    void *fnt_data = NULL;
    int fnt_len = FS_LoadFile("pics/misc/font1.fnt", &fnt_data);
    if (fnt_len > 0 && fnt_data) {
        if (H2_ParseFNT(fnt_data, (size_t)fnt_len, &h2_font1) == Q_ERR_SUCCESS) {
            h2_font1_pic = R_RegisterImage("misc/font1", IT_FONT, IF_PERMANENT | IF_OPTIONAL);
            if (h2_font1_pic)
                R_GetPicSize(&h2_font1_w, &h2_font1_h, h2_font1_pic);
        }
        FS_FreeFile(fnt_data);
    }

    /* Reset .bk cache handles across renderer/map restarts */
    memset(h2_bk_cache, 0, sizeof(h2_bk_cache));
}

/* -------------------------------------------------------------------------
 * Third-person over-the-shoulder damped camera
 * ------------------------------------------------------------------------- */

void H2_CL_ApplyThirdPersonCamera(void)
{
    if (!Com_GameIsHeretic2() || !cl.frame.valid)
        return;

    bool fp_mode = (cl_camera_fpmode && cl_camera_fpmode->integer != 0);
    if (fp_mode) {
        cl.thirdPersonView = false;
        cl.thirdPersonAlpha = 1.0f;
        h2_cam_valid = false;
        return;
    }

    cl.thirdPersonView = true;
    cl.thirdPersonAlpha = (cl_playertrans && cl_playertrans->value > 0.05f)
        ? Q_clipf(cl_playertrans->value, 0.1f, 1.0f) : 1.0f;

    if (cl_camera_freeze && cl_camera_freeze->integer && h2_cam_valid) {
        VectorCopy(h2_cam_pos, cl.refdef.vieworg);
        VectorCopy(cl.refdef.vieworg, listener_origin);
        return;
    }

    float dist = cl_camera_viewmax ? Q_clipf(cl_camera_viewmax->value, 24.0f, 220.0f) : 96.0f;
    float height = cl_camera_viewheight ? Q_clipf(cl_camera_viewheight->value, -16.0f, 64.0f) : 20.0f;
    float damp = cl_camera_dampfactor ? Q_clipf(cl_camera_dampfactor->value, 0.02f, 1.0f) : 0.2f;

    vec3_t pivot;
    VectorCopy(cl.playerEntityOrigin, pivot);
    pivot[2] += height;

    vec3_t desired;
    VectorMA(pivot, -dist, cl.v_forward, desired);
    VectorMA(desired, 4.0f, cl.v_right, desired);
    desired[2] += 8.0f;

    /* Trace against world BSP so camera never clips behind walls or ceilings. */
    trace_t tr;
    vec3_t mins = { -6.0f, -6.0f, -6.0f };
    vec3_t maxs = {  6.0f,  6.0f,  6.0f };
    CL_Trace(&tr, pivot, desired, mins, maxs, NULL, CONTENTS_SOLID);
    if (tr.fraction < 1.0f) {
        VectorCopy(tr.endpos, desired);
        VectorMA(desired, 4.0f, tr.plane.normal, desired);
    }

    float jump_dist = h2_cam_valid ? Distance(h2_cam_pos, desired) : 9999.0f;
    if (!h2_cam_valid || jump_dist > 256.0f) {
        VectorCopy(desired, h2_cam_pos);
        h2_cam_valid = true;
    } else {
        unsigned dt_ms = (cl.time > h2_cam_last_time) ? (cl.time - h2_cam_last_time) : 16u;
        if (dt_ms > 100u)
            dt_ms = 100u;
        float alpha = 1.0f - powf(1.0f - damp, (float)dt_ms * 0.06f);
        alpha = Q_clipf(alpha, 0.05f, 1.0f);
        LerpVector(h2_cam_pos, desired, alpha, h2_cam_pos);

        /* Re-validate damped position against world geometry. */
        CL_Trace(&tr, pivot, h2_cam_pos, mins, maxs, NULL, CONTENTS_SOLID);
        if (tr.fraction < 1.0f)
            VectorCopy(tr.endpos, h2_cam_pos);
    }
    h2_cam_last_time = cl.time;

    VectorCopy(h2_cam_pos, cl.refdef.vieworg);
    VectorCopy(cl.refdef.vieworg, listener_origin);
}

/* -------------------------------------------------------------------------
 * Clean-room Heretic II Client Effects renderer
 * ------------------------------------------------------------------------- */

static h2_client_fx_t *h2_alloc_fx_slot(bool persistent)
{
    for (int i = 0; i < H2_MAX_CLIENT_FX; i++) {
        if (!h2_fx_pool[i].active)
            return &h2_fx_pool[i];
    }
    /* Evict oldest transient effect first */
    int oldest = 0;
    unsigned oldest_time = UINT32_MAX;
    for (int i = 0; i < H2_MAX_CLIENT_FX; i++) {
        if (!persistent && h2_fx_pool[i].persistent)
            continue;
        if (h2_fx_pool[i].start_time < oldest_time) {
            oldest_time = h2_fx_pool[i].start_time;
            oldest = i;
        }
    }
    return &h2_fx_pool[oldest];
}

void H2_CL_ParseEffectBridge(int entity1, int entity2, const vec3_t pos1, const vec3_t pos2)
{
    uint8_t op = (uint8_t)(((unsigned)entity1 >> 12) & 0x0Fu);
    int ent_num = entity1 & 0x0FFF;
    uint8_t fx_type = (uint8_t)(((unsigned)entity2 >> 8) & 0xFFu);
    uint8_t fx_flags = (uint8_t)((unsigned)entity2 & 0xFFu);

    if (op == H2_FX_OP_CLEAR_ALL) {
        memset(h2_fx_pool, 0, sizeof(h2_fx_pool));
        return;
    }

    if (op == H2_FX_OP_REMOVE || op == H2_FX_OP_REMOVE_PERSISTANT) {
        for (int i = 0; i < H2_MAX_CLIENT_FX; i++) {
            h2_client_fx_t *fx = &h2_fx_pool[i];
            if (!fx->active)
                continue;
            if (fx->ent_num == ent_num && (fx_type == 0 || fx->fx_type == fx_type))
                fx->active = false;
        }
        return;
    }

    if (op != H2_FX_OP_CREATE && op != H2_FX_OP_CREATE_PERSISTANT)
        return;

    /* Player shadow is handled directly by fnTech2's dynamic shadowmaps / planar shadows. */
    if (fx_type == H2_FX_PLAYER_SHADOW)
        return;

    bool persistent = (op == H2_FX_OP_CREATE_PERSISTANT);

    /* Deduplicate persistent effect on same entity+type */
    if (persistent && ent_num > 0) {
        for (int i = 0; i < H2_MAX_CLIENT_FX; i++) {
            h2_client_fx_t *fx = &h2_fx_pool[i];
            if (fx->active && fx->persistent && fx->ent_num == ent_num && fx->fx_type == fx_type) {
                VectorCopy(pos1, fx->origin);
                VectorCopy(pos2, fx->aux);
                fx->fx_flags = fx_flags;
                return;
            }
        }
    }

    h2_client_fx_t *fx = h2_alloc_fx_slot(persistent);
    memset(fx, 0, sizeof(*fx));
    fx->active = true;
    fx->persistent = persistent;
    fx->ent_num = ent_num;
    fx->fx_type = fx_type;
    fx->fx_flags = fx_flags;
    VectorCopy(pos1, fx->origin);
    VectorCopy(pos2, fx->aux);
    fx->start_time = cl.time;
    fx->last_particle_time = cl.time;

    if (persistent) {
        fx->end_time = 0;
    } else {
        unsigned duration = 650u;
        if (fx_type == H2_FX_TELEPORT_IN || fx_type == H2_FX_TELEPORT_OUT)
            duration = 900u;
        else if (fx_type == H2_FX_BLOOD_SPLAT || fx_type == H2_FX_CORPSE_GIB)
            duration = 500u;
        fx->end_time = cl.time + duration;

        /* Immediate burst feedback on transient spawn */
        vec3_t fx_dir = { 0.0f, 0.0f, 1.0f };
        if (VectorLength(pos2) > 0.01f && VectorLength(pos2) < 4096.0f) {
            VectorCopy(pos2, fx_dir);
            VectorNormalize(fx_dir);
        }
        vec3_t up_dir = { 0.0f, 0.0f, 1.0f };
        if (R_EnhancedFX_IsEnabled()) {
            if (fx_type == H2_FX_BLOOD_SPLAT || fx_type == H2_FX_CORPSE_GIB) {
                int count = (fx_type == H2_FX_CORPSE_GIB) ? 48 : 28;
                CL_EnhancedFX_SpawnImpact(pos1, fx_dir, CL_FX_IMPACT_BLOOD, 0xE8, count, 0);
            } else if (fx_type == H2_FX_TELEPORT_IN || fx_type == H2_FX_TELEPORT_OUT) {
                CL_EnhancedFX_SpawnTeleporter(pos1, CL_FX_TELEPORT_PLAYER);
                CL_EnhancedFX_SpawnSpecial(pos1, up_dir, CL_FX_SPECIAL_ARCANE_RING,
                                           CL_FX_PACK_RGB(64, 230, 175), 24, 1.15f, 0.0f);
            } else if (fx_type == H2_FX_WATER_RIPPLE || fx_type == H2_FX_WATER_DRIP) {
                R_LiquidRipples_Add(pos1, 72.0f, 0.85f, (float)cl.time * 0.001f);
                CL_EnhancedFX_SpawnLiquidSplash(pos1, up_dir, vec3_origin, CL_LIQUID_WATER,
                                                false, 0.75f, false, false);
            } else if (fx_type == H2_FX_TORCH_FLAME || fx_type == H2_FX_FIRE || fx_type == H2_FX_FLAME_JET) {
                float mag = (fx_type == H2_FX_FLAME_JET) ? 1.35f : 0.95f;
                CL_EnhancedFX_SpawnSpecial(pos1, fx_dir, CL_FX_SPECIAL_FLAME_STREAM,
                                           CL_FX_PACK_RGB(255, 148, 36), 18, mag, 0.0f);
            } else if (fx_type == H2_FX_SMOKE || fx_type == H2_FX_ENV_MIST || fx_type == H2_FX_AMBIENT_PARTICLES) {
                CL_EnhancedFX_SpawnSpecial(pos1, up_dir, CL_FX_SPECIAL_STEAM,
                                           CL_FX_PACK_RGB(175, 185, 195), 14, 0.9f, 0.0f);
            } else {
                /* Spell / weapon / dark-fantasy arcane transient burst */
                static const int32_t h2_arcane_cols[4] = {
                    CL_FX_PACK_RGB(95, 185, 255),   /* Sidhe azure */
                    CL_FX_PACK_RGB(255, 155, 45),   /* Phoenix / Fireball amber */
                    CL_FX_PACK_RGB(120, 240, 160),  /* Storm / Viridian arcane */
                    CL_FX_PACK_RGB(235, 95, 210),   /* Hellstaff magenta-crimson */
                };
                int32_t col = h2_arcane_cols[fx_type & 3u];
                CL_EnhancedFX_SpawnImpact(pos1, fx_dir, CL_FX_IMPACT_BLASTER, col, 22, 0);
                CL_EnhancedFX_SpawnSpecial(pos1, fx_dir, CL_FX_SPECIAL_ARCANE_RING, col, 14, 0.75f, 0.0f);
                CL_EnhancedFX_StampImpactDecal(pos1, NULL, R_IMPACT_DECAL_BLASTER, NULL);
            }
        } else {
            if (fx_type == H2_FX_BLOOD_SPLAT || fx_type == H2_FX_CORPSE_GIB) {
                CL_ParticleEffect(pos1, fx_dir, 0xE8, 28);
            } else if (fx_type == H2_FX_TELEPORT_IN || fx_type == H2_FX_TELEPORT_OUT) {
                CL_ParticleEffect(pos1, up_dir, 0xD0, 36);
            } else if (fx_type == H2_FX_WATER_RIPPLE || fx_type == H2_FX_WATER_DRIP) {
                CL_ParticleEffect(pos1, up_dir, 0xB0, 12);
            } else {
                CL_ParticleEffect(pos1, fx_dir, 0xE0, 10);
            }
        }
    }
}

void H2_CL_AddEffects(void)
{
    if (!Com_GameIsHeretic2())
        return;

    const float t_sec = (float)cl.time * 0.001f;

    for (int i = 0; i < H2_MAX_CLIENT_FX; i++) {
        h2_client_fx_t *fx = &h2_fx_pool[i];
        if (!fx->active)
            continue;

        if (!fx->persistent && fx->end_time && cl.time >= fx->end_time) {
            fx->active = false;
            continue;
        }

        /* Follow attached entity if currently present in snapshot */
        vec3_t pos;
        VectorCopy(fx->origin, pos);
        if (fx->ent_num > 0 && fx->ent_num < MAX_EDICTS) {
            const centity_t *cent = &cl_entities[fx->ent_num];
            if (cent->serverframe == cl.frame.number)
                VectorCopy(cent->lerp_origin, pos);
        }

        /* Skip very distant ambient effects to keep frame budget lean */
        if (Distance(pos, cl.refdef.vieworg) > 2200.0f)
            continue;

        entity_t ent;
        memset(&ent, 0, sizeof(ent));
        VectorCopy(pos, ent.origin);
        VectorCopy(pos, ent.oldorigin);
        ent.flags = RF_TRANSLUCENT | RF_TRANS_ADDITIVE | RF_FULLBRIGHT;

        float phase = t_sec * 12.0f + (float)i * 1.37f;
        float flicker = 0.85f + 0.15f * sinf(phase * 1.9f);
        const bool efx_on = R_EnhancedFX_IsEnabled();

        switch (fx->fx_type) {
        case H2_FX_TORCH_FLAME:
        case H2_FX_FIRE:
        case H2_FX_FLAME_JET:
            if (efx_on) {
                if (cl.time >= fx->last_particle_time + 95u) {
                    fx->last_particle_time = cl.time;
                    vec3_t fdir = { 0.0f, 0.0f, 1.0f };
                    if (fx->fx_type == H2_FX_FLAME_JET && VectorLength(fx->aux) > 0.01f) {
                        VectorCopy(fx->aux, fdir);
                        VectorNormalize(fdir);
                    }
                    float fmag = (fx->fx_type == H2_FX_FLAME_JET) ? 1.15f : 0.72f;
                    CL_EnhancedFX_SpawnSpecial(pos, fdir, CL_FX_SPECIAL_FLAME_STREAM,
                                               CL_FX_PACK_RGB(255, 142, 32), 6, fmag, 0.0f);
                }
                if (h2_mod_fire) {
                    ent.model = h2_mod_fire;
                    ent.frame = (int)(cl.time / 75u + (unsigned)i) & 7;
                    ent.alpha = 0.42f * flicker;
                    float sc = (fx->fx_type == H2_FX_FLAME_JET) ? 0.90f : 0.56f;
                    VectorSet(ent.scale, sc, sc, sc);
                    V_AddEntity(&ent);
                }
            } else if (h2_mod_fire) {
                ent.model = h2_mod_fire;
                ent.frame = (int)(cl.time / 75u + (unsigned)i) & 7;
                ent.alpha = 0.90f * flicker;
                float sc = (fx->fx_type == H2_FX_FLAME_JET) ? 1.15f : 0.72f;
                VectorSet(ent.scale, sc, sc, sc);
                V_AddEntity(&ent);
            }
            V_AddLight(pos, (efx_on ? 175.0f : 150.0f) * flicker, 1.0f, 0.62f, 0.22f);
            break;

        case H2_FX_SHRINE_AURA:
            if (efx_on && cl.time >= fx->last_particle_time + 260u) {
                fx->last_particle_time = cl.time;
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                CL_EnhancedFX_SpawnSpecial(pos, up, CL_FX_SPECIAL_ARCANE_RING,
                                           CL_FX_PACK_RGB(88, 215, 255), 10, 0.95f, 0.0f);
            }
            if (h2_mod_haloblue) {
                ent.model = h2_mod_haloblue;
                ent.alpha = (efx_on ? 0.52f : 0.75f) * flicker;
                VectorSet(ent.scale, 1.1f, 1.1f, 1.1f);
                V_AddEntity(&ent);
            }
            V_AddLight(pos, 145.0f * flicker, 0.35f, 0.85f, 1.0f);
            break;

        case H2_FX_TELEPORT_IN:
        case H2_FX_TELEPORT_OUT: {
            float frac = fx->end_time > fx->start_time
                ? 1.0f - (float)(cl.time - fx->start_time) / (float)(fx->end_time - fx->start_time)
                : 0.5f;
            frac = Q_clipf(frac, 0.0f, 1.0f);
            if (!efx_on && h2_mod_halogreen) {
                ent.model = h2_mod_halogreen;
                ent.alpha = 0.9f * frac;
                float sc = 1.6f * (1.2f - 0.4f * frac);
                VectorSet(ent.scale, sc, sc, sc);
                V_AddEntity(&ent);
            }
            V_AddLight(pos, 220.0f * frac, 0.25f, 1.0f, 0.70f);
            break;
        }

        case H2_FX_SMOKE:
        case H2_FX_ENV_MIST:
        case H2_FX_AMBIENT_PARTICLES:
            if (cl.time >= fx->last_particle_time + 220u) {
                fx->last_particle_time = cl.time;
                vec3_t drift = { 0.0f, 0.0f, 0.8f };
                if (efx_on) {
                    int32_t col = (fx->fx_type == H2_FX_ENV_MIST)
                        ? CL_FX_PACK_RGB(165, 190, 205) : CL_FX_PACK_RGB(145, 140, 135);
                    CL_EnhancedFX_SpawnSpecial(pos, drift, CL_FX_SPECIAL_STEAM, col, 4, 0.75f, 0.0f);
                } else {
                    CL_ParticleEffect(pos, drift, 0x06, 2);
                }
            }
            break;

        case H2_FX_WATER_RIPPLE:
        case H2_FX_WATER_DRIP:
            if (cl.time >= fx->last_particle_time + 250u) {
                fx->last_particle_time = cl.time;
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                if (efx_on) {
                    R_LiquidRipples_Add(pos, 60.0f, 0.65f, t_sec);
                    CL_EnhancedFX_SpawnLiquidSplash(pos, up, vec3_origin, CL_LIQUID_WATER,
                                                    false, 0.55f, false, false);
                } else if (h2_mod_bubble) {
                    CL_ParticleEffect(pos, up, 0xB0, 3);
                }
            }
            break;

        case H2_FX_BLOOD_SPLAT:
        case H2_FX_CORPSE_GIB:
            if (!efx_on && h2_mod_blood) {
                float frac = fx->end_time > fx->start_time
                    ? 1.0f - (float)(cl.time - fx->start_time) / (float)(fx->end_time - fx->start_time)
                    : 0.5f;
                ent.model = h2_mod_blood;
                ent.flags = RF_TRANSLUCENT;
                ent.alpha = Q_clipf(frac, 0.0f, 1.0f);
                VectorSet(ent.scale, 0.8f, 0.8f, 0.8f);
                V_AddEntity(&ent);
            }
            break;

        case H2_FX_LIGHT_BEAM:
            if (h2_mod_halo) {
                ent.model = h2_mod_halo;
                ent.alpha = efx_on ? 0.35f : 0.45f;
                VectorSet(ent.scale, 1.4f, 1.4f, 1.4f);
                V_AddEntity(&ent);
            }
            V_AddLight(pos, 180.0f, 0.95f, 0.90f, 0.72f);
            break;

        default:
            if (!fx->persistent) {
                float frac = fx->end_time > fx->start_time
                    ? 1.0f - (float)(cl.time - fx->start_time) / (float)(fx->end_time - fx->start_time)
                    : 0.6f;
                frac = Q_clipf(frac, 0.0f, 1.0f);
                if (!efx_on && h2_mod_halo) {
                    ent.model = h2_mod_bluestar ? h2_mod_bluestar : h2_mod_halo;
                    ent.alpha = frac;
                    VectorSet(ent.scale, 0.9f, 0.9f, 0.9f);
                    V_AddEntity(&ent);
                }
                V_AddLight(pos, 120.0f * frac, 0.65f, 0.82f, 1.0f);
            }
            break;
        }
    }
}

/* -------------------------------------------------------------------------
 * Proportional .fnt bitmap font renderer
 * ------------------------------------------------------------------------- */

void H2_CL_DrawFNTString(int x, int y, const char *text, color_t color, float scale)
{
    if (!text || !text[0])
        return;

    if (!h2_font1.valid || !h2_font1_pic || h2_font1_w <= 0 || h2_font1_h <= 0) {
        SCR_DrawString(x, y, UI_LEFT, color, text);
        return;
    }

    if (scale <= 0.0f)
        scale = 1.0f;

    float cur_x = (float)x;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        int ch = (int)(*p);
        if (ch < H2_FNT_FIRST_CHAR || ch >= H2_FNT_FIRST_CHAR + H2_FNT_NUM_CHARS) {
            cur_x += 6.0f * scale;
            continue;
        }
        const h2_fnt_glyph_t *g = &h2_font1.glyphs[ch - H2_FNT_FIRST_CHAR];
        if (g->width > 0 && g->height > 0) {
            int gw = max(1, (int)lroundf((float)g->width * scale));
            int gh = max(1, (int)lroundf((float)g->height * scale));
            int gy = y + (int)lroundf((float)g->y_offset * scale);
            R_DrawStretchSubPic((int)lroundf(cur_x), gy, gw, gh,
                                g->u1, g->v1, g->u2, g->v2,
                                color, h2_font1_pic);
            cur_x += (float)(g->width + 1) * scale;
        } else {
            cur_x += 6.0f * scale;
        }
    }
}

/* -------------------------------------------------------------------------
 * Tiled .bk fullscreen background renderer
 * ------------------------------------------------------------------------- */

static h2_bk_cache_entry_t *h2_load_bk_cached(const char *bk_path)
{
    if (!bk_path || !bk_path[0])
        return NULL;

    for (int i = 0; i < H2_MAX_BK_CACHE; i++) {
        if (h2_bk_cache[i].path[0] && !Q_stricmp(h2_bk_cache[i].path, bk_path))
            return h2_bk_cache[i].loaded ? &h2_bk_cache[i] : NULL;
    }

    int slot = 0;
    for (int i = 0; i < H2_MAX_BK_CACHE; i++) {
        if (!h2_bk_cache[i].path[0]) {
            slot = i;
            break;
        }
    }

    h2_bk_cache_entry_t *entry = &h2_bk_cache[slot];
    memset(entry, 0, sizeof(*entry));
    Q_strlcpy(entry->path, bk_path, sizeof(entry->path));

    void *raw = NULL;
    int len = FS_LoadFile(bk_path, &raw);
    if (len <= 0 || !raw) {
        if (raw)
            FS_FreeFile(raw);
        return NULL;
    }

    int ret = H2_ParseBK(raw, (size_t)len, &entry->bk);
    FS_FreeFile(raw);
    if (ret != Q_ERR_SUCCESS || entry->bk.width <= 0 || entry->bk.height <= 0)
        return NULL;

    char dir[MAX_QPATH];
    Q_strlcpy(dir, bk_path, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash)
        slash[1] = '\0';
    else
        dir[0] = '\0';

    for (uint32_t i = 0; i < entry->bk.num_tiles; i++) {
        char tile_path[MAX_QPATH];
        const char *tname = entry->bk.tiles[i].name;
        if (tname[0] == '/' || tname[0] == '\\')
            Q_strlcpy(tile_path, tname, sizeof(tile_path));
        else if (!Q_strncasecmp(tname, "book/", 5) || !Q_strncasecmp(tname, "pics/", 5))
            Q_snprintf(tile_path, sizeof(tile_path), "/%s", tname);
        else if (strchr(tname, '/'))
            Q_snprintf(tile_path, sizeof(tile_path), "/book/%s", tname);
        else
            Q_snprintf(tile_path, sizeof(tile_path), "/%s%s", dir, tname);
        entry->tile_pics[i] = R_RegisterImage(tile_path, IT_PIC, IF_PERMANENT | IF_OPTIONAL);
    }

    entry->loaded = true;
    return entry;
}

bool H2_CL_DrawBK(const char *bk_path, int x, int y, int w, int h)
{
    if (!Com_GameIsHeretic2() || w <= 0 || h <= 0)
        return false;

    h2_bk_cache_entry_t *entry = h2_load_bk_cached(bk_path);
    if (!entry || !entry->loaded)
        return false;

    float sx = (float)w / (float)entry->bk.width;
    float sy = (float)h / (float)entry->bk.height;

    for (uint32_t i = 0; i < entry->bk.num_tiles; i++) {
        qhandle_t pic = entry->tile_pics[i];
        if (!pic)
            continue;
        const h2_bk_tile_t *t = &entry->bk.tiles[i];
        int tx = x + (int)lroundf((float)t->x * sx);
        int ty = y + (int)lroundf((float)t->y * sy);
        int tw = max(1, (int)lroundf((float)(t->x + t->w) * sx) - (tx - x));
        int th = max(1, (int)lroundf((float)(t->y + t->h) * sy) - (ty - y));
        R_DrawStretchPic(tx, ty, tw, th, COLOR_WHITE, pic);
    }
    return true;
}

/* -------------------------------------------------------------------------
 * Native Heretic II HUD bytecode interpreter (CS_STATUSBAR)
 * ------------------------------------------------------------------------- */

static qhandle_t h2_hud_image_for_stat(const player_state_t *ps, int stat_idx)
{
    if (!ps || stat_idx < 0 || stat_idx >= H2_MAX_STATS)
        return 0;
    int img_idx = ps->stats[stat_idx];
    if (img_idx <= 0 || img_idx >= cl.csr.max_images)
        return 0;
    return cl.image_precache[img_idx];
}

static void h2_hud_draw_text(int x, int y, const char *text, color_t color)
{
    if (!text || !text[0])
        return;
    qhandle_t font = h2_hud_font ? h2_hud_font : scr.font_pic;
    if (!font)
        return;
    color_t shadow = COLOR_RGBA(0, 0, 0, color.a);
    R_DrawString(x + 1, y + 1, 0, 64, text, shadow, font);
    R_DrawString(x, y, 0, 64, text, color, font);
}

static void h2_hud_draw_bar(int x, int y, int w, int h,
                            const player_state_t *ps, int stat_base)
{
    if (!ps || stat_base < 0 || stat_base + 2 >= H2_MAX_STATS || w <= 0 || h <= 0)
        return;

    qhandle_t fill_pic = h2_hud_image_for_stat(ps, stat_base + 0);
    qhandle_t bg_pic   = h2_hud_image_for_stat(ps, stat_base + 1);
    int raw_val        = ps->stats[stat_base + 2];

    if (!fill_pic && !bg_pic)
        return;

    float frac = (raw_val > 100) ? ((float)raw_val / 1000.0f) : ((float)raw_val / 100.0f);
    frac = Q_clipf(frac, 0.0f, 1.0f);

    if (bg_pic)
        R_DrawStretchPic(x, y, w, h, COLOR_WHITE, bg_pic);

    if (fill_pic && frac > 0.001f) {
        if (h > w) {
            /* Vertical bar (green/blue mana): fills bottom-to-top */
            int fh = max(1, (int)lroundf((float)h * frac));
            float v0 = 1.0f - frac;
            R_DrawStretchSubPic(x, y + (h - fh), w, fh,
                                0.0f, v0, 1.0f, 1.0f, COLOR_WHITE, fill_pic);
        } else {
            /* Horizontal bar (breath / powerup / boss gauge): fills left-to-right */
            int fw = max(1, (int)lroundf((float)w * frac));
            R_DrawStretchSubPic(x, y, fw, h,
                                0.0f, 0.0f, frac, 1.0f, COLOR_WHITE, fill_pic);
        }
    }
}

bool H2_CL_DrawHUD(vrect_t hud_vrect, const player_state_t *ps)
{
    if (!Com_GameIsHeretic2() || !ps)
        return false;

    const char *s = cl.configstrings[CS_STATUSBAR];
    if (!s || !s[0])
        return true;

    int x = hud_vrect.x;
    int y = hud_vrect.y;
    char *tok;

    while (s) {
        tok = COM_Parse(&s);
        if (!tok[0])
            break;

        if (!strcmp(tok, "xl")) {
            x = hud_vrect.x + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "xr")) {
            x = hud_vrect.x + hud_vrect.width + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "xc")) {
            x = hud_vrect.x + hud_vrect.width / 2 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "xv")) {
            x = hud_vrect.x + (hud_vrect.width - 320) / 2 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "yt")) {
            y = hud_vrect.y + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "yb")) {
            y = hud_vrect.y + hud_vrect.height + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "yv")) {
            y = hud_vrect.y + (hud_vrect.height - 240) / 2 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "if")) {
            int stat_idx = Q_atoi(COM_Parse(&s));
            int val = (stat_idx >= 0 && stat_idx < H2_MAX_STATS) ? ps->stats[stat_idx] : 0;
            if (!val) {
                int depth = 1;
                while (s && depth > 0) {
                    tok = COM_Parse(&s);
                    if (!tok[0])
                        break;
                    if (!strcmp(tok, "if")) {
                        (void)COM_Parse(&s);
                        depth++;
                    } else if (!strcmp(tok, "endif")) {
                        depth--;
                    }
                }
            }
        } else if (!strcmp(tok, "endif")) {
            continue;
        } else if (!strcmp(tok, "pic") || !strcmp(tok, "pici")) {
            int stat_idx = Q_atoi(COM_Parse(&s));
            qhandle_t pic = h2_hud_image_for_stat(ps, stat_idx);
            if (pic)
                R_DrawPic(x, y, COLOR_WHITE, pic);
        } else if (!strcmp(tok, "picn")) {
            char *pname = COM_Parse(&s);
            if (pname[0]) {
                static uint32_t h2_picn_epoch;
                static struct {
                    char name[MAX_QPATH];
                    qhandle_t handle;
                } h2_picn_cache[64];
                static int h2_picn_count;
                if (h2_picn_epoch != cls.ref_registration_epoch) {
                    h2_picn_count = 0;
                    h2_picn_epoch = cls.ref_registration_epoch;
                }
                qhandle_t pic = 0;
                bool found = false;
                for (int ci = 0; ci < h2_picn_count; ci++) {
                    if (!Q_stricmp(h2_picn_cache[ci].name, pname)) {
                        pic = h2_picn_cache[ci].handle;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    pic = R_RegisterImage(pname, IT_PIC, IF_OPTIONAL);
                    if (h2_picn_count < (int)q_countof(h2_picn_cache)) {
                        Q_strlcpy(h2_picn_cache[h2_picn_count].name, pname, sizeof(h2_picn_cache[0].name));
                        h2_picn_cache[h2_picn_count].handle = pic;
                        h2_picn_count++;
                    }
                }
                if (pic)
                    R_DrawPic(x, y, COLOR_WHITE, pic);
            }
        } else if (!strcmp(tok, "bar")) {
            int stat_base = Q_atoi(COM_Parse(&s));
            int bw = Q_atoi(COM_Parse(&s));
            int bh = Q_atoi(COM_Parse(&s));
            h2_hud_draw_bar(x, y, bw, bh, ps, stat_base);
        } else if (!strcmp(tok, "gbar")) {
            int stat_base = Q_atoi(COM_Parse(&s));
            h2_hud_draw_bar(x, y, 160, 14, ps, stat_base);
        } else if (!strcmp(tok, "hnum")) {
            int val = ps->stats[1];
            color_t col = (val <= 25) ? COLOR_RGBA(255, 64, 48, 255) : COLOR_RGBA(255, 232, 168, 255);
            char numbuf[16];
            Q_snprintf(numbuf, sizeof(numbuf), "%d", val);
            h2_hud_draw_text(x + 6, y + 26, numbuf, col);
        } else if (!strcmp(tok, "am")) {
            if (ps->stats[2] > 0) {
                char numbuf[16];
                Q_snprintf(numbuf, sizeof(numbuf), "%d", (int)ps->stats[3]);
                h2_hud_draw_text(x + 6, y + 26, numbuf, COLOR_RGBA(185, 235, 255, 255));
            }
        } else if (!strcmp(tok, "arm")) {
            if (ps->stats[34] > 0) {
                char numbuf[16];
                Q_snprintf(numbuf, sizeof(numbuf), "%d", (int)ps->stats[35]);
                h2_hud_draw_text(x + 6, y + 26, numbuf, COLOR_RGBA(235, 215, 145, 255));
            }
        } else if (!strcmp(tok, "num")) {
            (void)COM_Parse(&s);
            int stat_idx = Q_atoi(COM_Parse(&s));
            int val = (stat_idx >= 0 && stat_idx < H2_MAX_STATS) ? ps->stats[stat_idx] : 0;
            char numbuf[16];
            Q_snprintf(numbuf, sizeof(numbuf), "%d", val);
            h2_hud_draw_text(x, y, numbuf, COLOR_WHITE);
        } else if (!strcmp(tok, "string") || !strcmp(tok, "cstring")) {
            char *str = COM_Parse(&s);
            h2_hud_draw_text(x, y, str, COLOR_WHITE);
        }
    }

    return true;
}
