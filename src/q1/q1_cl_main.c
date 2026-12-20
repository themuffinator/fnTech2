/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/h2_defs.h"
#include "q1/qw_defs.h"
#include "q1/hw_defs.h"
#include "q1/q1_client.h"
#include "q1/q1_csqc.h"
#include "q1/q1_effectinfo.h"
#include "q1/q1_loc.h"
#include "q1/q1_model.h"
#include "q1/q1_muzzle.h"
#include "q1/q1_server.h"
#include "q1/q1_slist.h"
#include "renderer/decals.h"
#include "renderer/fog_params.h"
#include "renderer/material.h"
#include "renderer/player_visibility.h"
#include "renderer/presentation_fx.h"
#include "client/client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/liquid_splash.h"
#include "client/pickup_visibility.h"
#include "client/sound/sound.h"
#include "common/aspect.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/relight.h"
#include "common/zone.h"
#include "system/system.h"

void Con_RegisterMedia(void);
static void Q1_CL_InstallEnhancedFXHooks(void);

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

q1_client_static_t  q1_cls;
q1_client_state_t   q1_cl;
q1_wad_t            q1_gfx_wad;

static bool         q1_cl_initialized;
static cvar_t      *q1_cl_name;
static cvar_t      *q1_cl_color;
static cvar_t      *q1_viewsize;
static cvar_t      *q1_fov;
static cvar_t      *q1_crosshair;
static cvar_t      *q1_v_kickroll;
static cvar_t      *q1_v_kickpitch;
static cvar_t      *q1_v_kicktime;
static cvar_t      *q1_cl_bob;
static cvar_t      *q1_cl_bobcycle;
static cvar_t      *q1_cl_bobup;
static cvar_t      *q1_cl_rollangle;
static cvar_t      *q1_cl_rollspeed;
static cvar_t      *q1_r_drawviewmodel;
static cvar_t      *q1_r_ringalpha;
static cvar_t      *q1_cl_bobmodel;
static cvar_t      *q1_cl_gunx;
static cvar_t      *q1_cl_guny;
static cvar_t      *q1_cl_gunz;
static cvar_t      *q1_r_speeds;
static cvar_t      *q1_crosshair_image;
static cvar_t      *q1_r_lerpmodels;
static cvar_t      *q1_v_contentblend;
static cvar_t      *q1_v_damagecshift;
static cvar_t      *q1_v_bonusflash;
static cvar_t      *q1_chase_active;
static cvar_t      *q1_chase_back;
static cvar_t      *q1_chase_up;
static cvar_t      *q1_chase_right;
static cvar_t      *q1_chase_smooth;
static cvar_t      *q1_gl_overbright;
static cvar_t      *q1_r_wateralpha;
static cvar_t      *q1_r_lavaalpha;
static cvar_t      *q1_r_slimealpha;
static cvar_t      *q1_r_telealpha;
static cvar_t      *q1_r_unvised_water;
static cvar_t      *q1_gl_load24bit;
static cvar_t      *q1_r_skyfog;
static cvar_t      *q1_r_waterwarp;
static cvar_t      *q1_r_pixelart;
static cvar_t      *q1_r_dither;
static cvar_t      *q1_r_scale;
static cvar_t      *q1_r_dlight_shadows;
static cvar_t      *q1_ambient_level;
static cvar_t      *q1_ambient_fade;
static cvar_t      *q1_r_part_rain;
static cvar_t      *q1_r_maxparticles;
static cvar_t      *q1_bgmvolume;
static cvar_t      *q1_scr_sbaralpha;
static cvar_t      *q1_scr_conscale;
static cvar_t      *q1_r_md5;
static bool         q1_cd_enabled = true;
static bool         q1_viewer_underwater = false;

static void Q1_Load24Bit_Changed(cvar_t *self);
static void Q1_MD5_Changed(cvar_t *self);
static void Q1_CL_ClearPlayerSkinCache(int slot);

q1_cl_entity_t *Q1_CL_EnsureEntity(int num)
{
    if (num < 0 || num >= Q1_MAX_EDICTS) {
        return NULL;
    }
    if (num >= q1_cl.entities_cap) {
        int new_cap = q1_cl.entities_cap ? q1_cl.entities_cap : 256;
        while (new_cap <= num) {
            new_cap *= 2;
        }
        if (new_cap > Q1_MAX_EDICTS) {
            new_cap = Q1_MAX_EDICTS;
        }
        q1_cl_entity_t *grown = Z_Realloc(q1_cl.entities, sizeof(*grown) * (size_t)new_cap);
        memset(grown + q1_cl.entities_cap, 0,
               sizeof(*grown) * (size_t)(new_cap - q1_cl.entities_cap));
        q1_cl.entities = grown;
        q1_cl.entities_cap = new_cap;
    }
    if (num >= q1_cl.num_entities) {
        q1_cl.num_entities = num + 1;
    }
    return &q1_cl.entities[num];
}

q1_cl_entity_t *Q1_CL_AllocStaticEntity(void)
{
    if (q1_cl.num_static_entities >= Q1_MAX_STATIC_ENTITIES) {
        return NULL;
    }
    if (q1_cl.num_static_entities >= q1_cl.static_entities_cap) {
        int new_cap = q1_cl.static_entities_cap ? (q1_cl.static_entities_cap * 2) : 128;
        if (new_cap > Q1_MAX_STATIC_ENTITIES) {
            new_cap = Q1_MAX_STATIC_ENTITIES;
        }
        q1_cl_entity_t *grown = Z_Realloc(q1_cl.static_entities, sizeof(*grown) * (size_t)new_cap);
        memset(grown + q1_cl.static_entities_cap, 0,
               sizeof(*grown) * (size_t)(new_cap - q1_cl.static_entities_cap));
        q1_cl.static_entities = grown;
        q1_cl.static_entities_cap = new_cap;
    }
    return &q1_cl.static_entities[q1_cl.num_static_entities++];
}

q1_static_sound_t *Q1_CL_AllocStaticSound(void)
{
    if (q1_cl.num_static_sounds >= Q1_MAX_STATIC_SOUNDS) {
        return NULL;
    }
    if (q1_cl.num_static_sounds >= q1_cl.static_sounds_cap) {
        int new_cap = q1_cl.static_sounds_cap ? (q1_cl.static_sounds_cap * 2) : 64;
        if (new_cap > Q1_MAX_STATIC_SOUNDS) {
            new_cap = Q1_MAX_STATIC_SOUNDS;
        }
        q1_static_sound_t *grown = Z_Realloc(q1_cl.static_sounds, sizeof(*grown) * (size_t)new_cap);
        memset(grown + q1_cl.static_sounds_cap, 0,
               sizeof(*grown) * (size_t)(new_cap - q1_cl.static_sounds_cap));
        q1_cl.static_sounds = grown;
        q1_cl.static_sounds_cap = new_cap;
    }
    return &q1_cl.static_sounds[q1_cl.num_static_sounds++];
}

static void Q1_CL_EvalFogCore(float *out_density, vec3_t out_color)
{
    float d = q1_cl.fog.density;
    VectorCopy(q1_cl.fog.color, out_color);

    if (q1_cl.fog.fade_time > 0.0 && q1_cl.fog.fade_done > q1_cl.time) {
        float frac = (float)((q1_cl.fog.fade_done - q1_cl.time) / q1_cl.fog.fade_time);
        frac = Q_clipf(frac, 0.0f, 1.0f);
        d = q1_cl.fog.density * (1.0f - frac) + q1_cl.fog.old_density * frac;
        for (int i = 0; i < 3; i++) {
            out_color[i] = q1_cl.fog.color[i] * (1.0f - frac) + q1_cl.fog.old_color[i] * frac;
        }
    }

    *out_density = d;
}

void Q1_CL_SetFog(float density, float r, float g, float b, float fade_time)
{
    float cur_density = 0.0f;
    vec3_t cur_color;
    Q1_CL_EvalFogCore(&cur_density, cur_color);
    q1_cl.fog.old_density = cur_density;
    VectorCopy(cur_color, q1_cl.fog.old_color);

    q1_cl.fog.density = isfinite(density) ? max(density, 0.0f) : 0.0f;
    R_Fog_NormalizeRgb(r, g, b, q1_cl.fog.color);
    q1_cl.fog.has_color = true;
    if (isfinite(fade_time) && fade_time > 0.0f) {
        q1_cl.fog.fade_time = (double)fade_time;
        q1_cl.fog.fade_done = q1_cl.time + (double)fade_time;
    } else {
        q1_cl.fog.fade_time = 0.0;
        q1_cl.fog.fade_done = 0.0;
    }
}

static void Q1_CL_EvalHeightFog(player_heightfog_t *out)
{
    if (!out) {
        return;
    }
    *out = q1_cl.heightfog.cur;
    if (q1_cl.heightfog.fade_time > 0.0 && q1_cl.heightfog.fade_done > q1_cl.time) {
        float back = (float)((q1_cl.heightfog.fade_done - q1_cl.time) / q1_cl.heightfog.fade_time);
        back = Q_clipf(back, 0.0f, 1.0f);
        float front = 1.0f - back;
        out->density = q1_cl.heightfog.old.density * back + q1_cl.heightfog.cur.density * front;
        out->falloff = q1_cl.heightfog.old.falloff * back + q1_cl.heightfog.cur.falloff * front;
        out->start.dist = q1_cl.heightfog.old.start.dist * back + q1_cl.heightfog.cur.start.dist * front;
        out->end.dist = q1_cl.heightfog.old.end.dist * back + q1_cl.heightfog.cur.end.dist * front;
        for (int i = 0; i < 3; i++) {
            out->start.color[i] = q1_cl.heightfog.old.start.color[i] * back +
                                  q1_cl.heightfog.cur.start.color[i] * front;
            out->end.color[i] = q1_cl.heightfog.old.end.color[i] * back +
                                q1_cl.heightfog.cur.end.color[i] * front;
        }
    }
}

void Q1_CL_SetHeightFog(const player_heightfog_t *hf, float fade_time)
{
    player_heightfog_t cur;
    Q1_CL_EvalHeightFog(&cur);
    q1_cl.heightfog.old = cur;

    if (hf) {
        q1_cl.heightfog.cur = *hf;
        q1_cl.heightfog.cur.density = isfinite(hf->density) ? max(hf->density, 0.0f) : 0.0f;
        q1_cl.heightfog.cur.falloff = isfinite(hf->falloff) ? max(hf->falloff, 0.0f) : 0.0f;
        R_Fog_NormalizeRgb(hf->start.color[0], hf->start.color[1], hf->start.color[2],
                           q1_cl.heightfog.cur.start.color);
        R_Fog_NormalizeRgb(hf->end.color[0], hf->end.color[1], hf->end.color[2],
                           q1_cl.heightfog.cur.end.color);
        if (!isfinite(q1_cl.heightfog.cur.start.dist))
            q1_cl.heightfog.cur.start.dist = 0.0f;
        if (!isfinite(q1_cl.heightfog.cur.end.dist))
            q1_cl.heightfog.cur.end.dist = 0.0f;
    } else {
        memset(&q1_cl.heightfog.cur, 0, sizeof(q1_cl.heightfog.cur));
    }

    if (isfinite(fade_time) && fade_time > 0.0f) {
        q1_cl.heightfog.fade_time = (double)fade_time;
        q1_cl.heightfog.fade_done = q1_cl.time + (double)fade_time;
    } else {
        q1_cl.heightfog.fade_time = 0.0;
        q1_cl.heightfog.fade_done = 0.0;
    }
}

static void Q1_CL_EvalFog(float *out_density, vec3_t out_color, float *out_skyfog)
{
    float d = 0.0f;
    Q1_CL_EvalFogCore(&d, out_color);

    const q1_worldspawn_meta_t *ws = (q1_cl.worldmodel && q1_cl.worldmodel->q1_data)
        ? &q1_cl.worldmodel->q1_data->worldspawn : NULL;
    float sf = q1_r_skyfog ? Q_clipf(q1_r_skyfog->value, 0.0f, 1.0f) : 0.5f;
    if (ws && ws->has_skyfog && (!q1_r_skyfog || !(q1_r_skyfog->flags & CVAR_MODIFIED))) {
        sf = ws->skyfog;
    }

    const bool sky_only_fog = (d <= 0.0f && ws && ws->has_skyfog && sf > 0.0f &&
                               (q1_cl.fog.has_color || ws->has_fog_color));
    if (sky_only_fog && !q1_cl.fog.has_color) {
        VectorCopy(ws->fog_color, out_color);
    }

    *out_density = d;
    *out_skyfog = (d > 0.0f || sky_only_fog) ? sf : 0.0f;
}

void Q1_CL_SetSkybox(const char *name)
{
    if (!name || !name[0]) {
        q1_cl.skybox_name[0] = '\0';
        q1_cl.skybox_active = false;
        R_SetSky("", 0.0f, false, vec3_origin);
        return;
    }
    Q_strlcpy(q1_cl.skybox_name, name, sizeof(q1_cl.skybox_name));
    q1_cl.skybox_active = true;
    R_SetSky(q1_cl.skybox_name, 0.0f, false, vec3_origin);
}

void Q1_CL_PlayCDTrack(int track, bool looping)
{
    if (!q1_cd_enabled || track <= 0 || (q1_bgmvolume && q1_bgmvolume->value <= 0.0f)) {
        OGG_Stop();
        return;
    }
    if (Com_GameIsHexen2Family()) {
        cvar_t *bt = Cvar_FindVar("bgmtype");
        if (bt && (!Q_stricmp(bt->string, "none") || !Q_stricmp(bt->string, "off") || !strcmp(bt->string, "0"))) {
            OGG_Stop();
            return;
        }
    }
    char name[32];
    Q_snprintf(name, sizeof(name), "%d", track);
    OGG_PlayTrackByName(name, looping);
}

void Q1_CL_PlayCDTrackLoop(int track, int looptrack)
{
    if (!q1_cd_enabled || track <= 0 || (q1_bgmvolume && q1_bgmvolume->value <= 0.0f)) {
        OGG_Stop();
        return;
    }
    if (Com_GameIsHexen2Family()) {
        cvar_t *bt = Cvar_FindVar("bgmtype");
        if (bt && (!Q_stricmp(bt->string, "none") || !Q_stricmp(bt->string, "off") || !strcmp(bt->string, "0"))) {
            OGG_Stop();
            return;
        }
    }
    char first_name[32];
    Q_snprintf(first_name, sizeof(first_name), "%d", track);
    if (looptrack <= 0) {
        OGG_PlayTrackByName(first_name, false);
    } else if (looptrack == track) {
        OGG_PlayTrackByName(first_name, true);
    } else {
        char loop_name[32];
        Q_snprintf(loop_name, sizeof(loop_name), "%d", looptrack);
        OGG_PlayChainedTrack(first_name, loop_name);
    }
}

void Q1_CL_StopCDTrack(void)
{
    OGG_Stop();
}

void H2_CL_PlayMidiTrack(const char *midi_name)
{
    if (!q1_cd_enabled || !midi_name || !midi_name[0] ||
        (q1_bgmvolume && q1_bgmvolume->value <= 0.0f)) {
        return;
    }
    cvar_t *bt = Cvar_FindVar("bgmtype");
    if (bt && (!Q_stricmp(bt->string, "none") || !Q_stricmp(bt->string, "off") || !strcmp(bt->string, "0"))) {
        OGG_Stop();
        return;
    }
    bool prefer_midi = bt && !Q_stricmp(bt->string, "midi");
    /* In default "cd" mode, keep an already-playing CD/OGG soundtrack intact;
     * fall back to MIDI (or named OGG/FLAC/MP3) only when no CD track opened.
     * In "midi" mode, try switching to the MIDI track without killing an active
     * CD track if the MIDI file is missing. */
    if (!prefer_midi && OGG_IsPlaying()) {
        return;
    }
    OGG_TryPlayTrackByName(midi_name, true);
}

void Q1_CL_RefreshLevelMusic(void)
{
    if (!q1_cd_enabled || (q1_bgmvolume && q1_bgmvolume->value <= 0.0f)) {
        OGG_Stop();
        return;
    }
    if (Com_GameIsHexen2Family()) {
        cvar_t *bt = Cvar_FindVar("bgmtype");
        if (bt && (!Q_stricmp(bt->string, "none") || !Q_stricmp(bt->string, "off") || !strcmp(bt->string, "0"))) {
            OGG_Stop();
            return;
        }
        bool prefer_midi = bt && !Q_stricmp(bt->string, "midi");
        OGG_Stop();
        if (prefer_midi) {
            if (q1_cl.h2_midi_name[0] && OGG_TryPlayTrackByName(q1_cl.h2_midi_name, true))
                return;
            if (q1_cl.cdtrack > 0)
                Q1_CL_PlayCDTrack(q1_cl.cdtrack, true);
        } else {
            if (q1_cl.cdtrack > 0)
                Q1_CL_PlayCDTrack(q1_cl.cdtrack, true);
            if (!OGG_IsPlaying() && q1_cl.h2_midi_name[0])
                OGG_TryPlayTrackByName(q1_cl.h2_midi_name, true);
        }
        return;
    }
    bool demo_force = (q1_cls.demoplayback && q1_cls.forcetrack != -1);
    if (!demo_force && q1_cl.worldmodel && q1_cl.worldmodel->q1_data) {
        const char *ws_music = q1_cl.worldmodel->q1_data->worldspawn.music;
        if (ws_music[0] && strcmp(ws_music, "0") != 0) {
            if (OGG_PlayTrackByName(ws_music, true))
                return;
        }
    }
    int track = demo_force ? q1_cls.forcetrack : q1_cl.cdtrack;
    int ltrack = demo_force ? q1_cls.forcetrack
                            : ((q1_cl.looptrack > 0) ? q1_cl.looptrack : track);
    if (track > 0) {
        Q1_CL_PlayCDTrackLoop(track, ltrack);
    } else {
        OGG_Stop();
    }
}

float Q1_CL_LiquidAlpha(q1_liquid_type_t type)
{
    cvar_t *cv = NULL;
    bool has_ws = false;
    float ws_val = 1.0f;
    const q1_worldspawn_meta_t *ws = (q1_cl.worldmodel && q1_cl.worldmodel->q1_data)
                                         ? &q1_cl.worldmodel->q1_data->worldspawn
                                         : NULL;

    switch (type) {
    case Q1_LIQUID_WATER:
        cv = q1_r_wateralpha;
        if (ws && ws->has_wateralpha) { has_ws = true; ws_val = ws->wateralpha; }
        break;
    case Q1_LIQUID_LAVA:
        cv = q1_r_lavaalpha;
        if (ws && ws->has_lavaalpha) { has_ws = true; ws_val = ws->lavaalpha; }
        break;
    case Q1_LIQUID_SLIME:
        cv = q1_r_slimealpha;
        if (ws && ws->has_slimealpha) { has_ws = true; ws_val = ws->slimealpha; }
        break;
    case Q1_LIQUID_TELE:
        cv = q1_r_telealpha;
        if (ws && ws->has_telealpha) { has_ws = true; ws_val = ws->telealpha; }
        break;
    default:
        return 1.0f;
    }

    float alpha = 1.0f;
    if (cv && (cv->flags & CVAR_MODIFIED)) {
        alpha = Q_clipf(cv->value, 0.0f, 1.0f);
    } else if (has_ws) {
        alpha = Q_clipf(ws_val, 0.0f, 1.0f);
    } else if (cv) {
        alpha = Q_clipf(cv->value, 0.0f, 1.0f);
    }

    /* On un-watervised Q1 BSPs, translucent liquids cause PVS void smearing unless
     * kept opaque (default) or explicitly allowed with PVS bypass (r_q1_unvised_water 1, #54). */
    if (alpha < 0.99f &&
        (type == Q1_LIQUID_WATER || type == Q1_LIQUID_SLIME || type == Q1_LIQUID_LAVA) &&
        q1_cl.worldmodel && q1_cl.worldmodel->q1_data &&
        q1_cl.worldmodel->q1_data->has_liquid_leafs &&
        !q1_cl.worldmodel->q1_data->is_watervised &&
        (!q1_r_unvised_water || !q1_r_unvised_water->integer)) {
        static uint32_t last_warned_checksum = 0;
        if (last_warned_checksum != q1_cl.worldmodel->checksum) {
            last_warned_checksum = q1_cl.worldmodel->checksum;
            Com_Printf("Q1: '%s' is not water-vised; keeping liquids opaque to prevent PVS void smearing "
                       "(set r_q1_unvised_water 1 to allow translucent liquids with PVS bypass).\n",
                       q1_cl.worldmodel->name);
        }
        return 1.0f;
    }

    return alpha;
}

bool Q1_CL_OverbrightEnabled(void)
{
    return !q1_gl_overbright || q1_gl_overbright->integer != 0;
}

bool Q1_CL_PixelArtEnabled(void)
{
    return !q1_r_pixelart || q1_r_pixelart->integer != 0;
}

bool Q1_CL_DitherEnabled(void)
{
    return q1_r_dither && q1_r_dither->integer != 0;
}

float Q1_CL_RenderScale(void)
{
    return q1_r_scale ? Q_clipf(q1_r_scale->value, 1.0f, 8.0f) : 1.0f;
}

static cmdbuf_t     q1_stuff_cmdbuf;
static char         q1_stuff_cmdbuf_text[4096];

static bool Q1_StuffCmdAllowed(const char *cmd, bool is_local_server)
{
    if (!cmd || !cmd[0])
        return false;

    /* Never allow remote or stuffed config/filesystem/bind/lifecycle tampering. */
    static const char *const k_denied[] = {
        "exec", "writeconfig", "condump", "quit", "exit",
        "bind", "unbind", "unbindall", "alias", "unalias", "unaliasall",
        "set", "seta", "sets", "setu", "unset", "reset",
        "rcon", "rcon_password", "rcon_address",
        "fs_restart", "vid_restart", "snd_restart",
        "screenshot", "screenshotpng", "screenshotjpg", "screenshottga",
        "logfile", "logfile_name", "record", "download",
    };
    for (size_t i = 0; i < q_countof(k_denied); i++) {
        if (!Q_stricmp(cmd, k_denied[i]))
            return false;
    }
    if (!Q_strncasecmp(cmd, "online_", 7) || !Q_strncasecmp(cmd, "sys_", 4))
        return false;

    if (is_local_server)
        return true;

    /* On remote servers, strictly allowlist benign Quake/QW/Hexen II stufftext commands. */
    static const char *const k_remote_allowed[] = {
        "bf", "wf", "v_cshift", "fog", "sky", "r_skybox",
        "cd", "music", "midi", "play", "play2", "playvol",
        "echo", "cmd", "reconnect", "retry", "disconnect",
        "prespawn", "spawn", "begin", "changing", "skins",
        "fullserverinfo", "setinfo", "packet", "packets",
        "impulse", "wait", "fov", "crosshair",
        "r_wateralpha", "r_lavaalpha", "r_slimealpha", "r_telealpha",
        "v_idlescale", "v_iyaw_cycle", "v_iroll_cycle", "v_ipitch_cycle",
        "v_iyaw_level", "v_iroll_level", "v_ipitch_level",
        "scr_ofsx", "scr_ofsy", "scr_ofsz",
        "+showscores", "-showscores", "color", "topcolor", "bottomcolor",
    };
    for (size_t i = 0; i < q_countof(k_remote_allowed); i++) {
        if (!Q_stricmp(cmd, k_remote_allowed[i]))
            return true;
    }
    return false;
}

static void Q1_StuffExec(cmdbuf_t *buf, const char *text)
{
    Cmd_TokenizeString(text, false);
    if (!Cmd_Argc())
        return;

    const char *cmd = Cmd_Argv(0);
    if (!Q1_StuffCmdAllowed(cmd, q1_sv.active)) {
        Com_DPrintf("Q1_StuffExec: blocked server stufftext command '%s'\n", cmd);
        return;
    }
    Cmd_ExecuteString(buf, text);
}

void Q1_CL_AddStuffText(const char *text)
{
    if (!text || !text[0]) return;
    if (!q1_stuff_cmdbuf.text) {
        q1_stuff_cmdbuf.from = FROM_STUFFTEXT;
        q1_stuff_cmdbuf.text = q1_stuff_cmdbuf_text;
        q1_stuff_cmdbuf.maxsize = sizeof(q1_stuff_cmdbuf_text);
        q1_stuff_cmdbuf.exec = Q1_StuffExec;
    }
    Cbuf_AddText(&q1_stuff_cmdbuf, text);
}

/* =========================================================================
 * WAD2 / LMP media registration helpers
 * ========================================================================= */

qhandle_t Q1_RegisterWadPic(const char *lump_name, bool permanent)
{
    if (!lump_name || !lump_name[0]) return 0;

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool has_alpha = false;
    if (!Q1_Wad_DecodeLumpPic(lump_name, &w, &h, &rgba, &has_alpha)) {
        return 0;
    }

    char regname[MAX_QPATH];
    Q_snprintf(regname, sizeof(regname), "*q1wad/%s", lump_name);
    imageflags_t flags = (has_alpha ? IF_TRANSPARENT : IF_OPAQUE) | IF_NEAREST | IF_NOSCRAP |
                         (permanent ? IF_PERMANENT : IF_NONE);
    qhandle_t handle = R_RegisterRawImage(regname, w, h, rgba, IT_PIC, flags);
    Z_Free(rgba);
    return handle;
}

qhandle_t Q1_RegisterLmpPic(const char *path, bool permanent)
{
    if (!path || !path[0]) return 0;

    byte *raw = NULL;
    int len = FS_LoadFile(path, (void **)&raw);
    if (!raw || len < 8) {
        if (raw) FS_FreeFile(raw);
        return 0;
    }

    int w = 0, h = 0;
    byte *rgba = NULL;
    bool has_alpha = false;
    int err = Q1_DecodeQPic(raw, (size_t)len, &w, &h, &rgba, &has_alpha);
    FS_FreeFile(raw);
    if (err != Q_ERR_SUCCESS || !rgba) return 0;

    char regname[MAX_QPATH];
    Q_snprintf(regname, sizeof(regname), "*q1lmp/%s", path);
    imageflags_t flags = (has_alpha ? IF_TRANSPARENT : IF_OPAQUE) | IF_NEAREST | IF_NOSCRAP |
                         (permanent ? IF_PERMANENT : IF_NONE);
    qhandle_t handle = R_RegisterRawImage(regname, w, h, rgba, IT_PIC, flags);
    Z_Free(rgba);
    return handle;
}

qhandle_t Q1_GetConcharsFont(void)
{
    if (!q1_cl.conchars_pic) {
        const q1_wad_t *wad = Q1_Wad_Default();
        if (!wad) {
            Q1_Wad_InitDefault();
            wad = Q1_Wad_Default();
        }
        const q1_wad_lump_t *lump = wad ? Q1_Wad_FindLump(wad, "CONCHARS") : NULL;
        size_t size = 0;
        const byte *data = lump ? Q1_Wad_LumpData(wad, lump, &size) : NULL;
        if (data && size >= 128 * 128) {
            byte *rgba = NULL;
            if (Q1_DecodeConchars(data, size, &rgba) == Q_ERR_SUCCESS && rgba) {
                q1_cl.conchars_pic = R_RegisterRawImage(
                    "*q1wad/conchars", 128, 128, rgba, IT_FONT,
                    IF_PERMANENT | IF_TRANSPARENT | IF_NEAREST | IF_NOSCRAP);
                Z_Free(rgba);
            }
        }
        /* Hexen II stores its 128x128 console font in gfx/menu/conchars.lmp or gfx/conchars.lmp */
        if (!q1_cl.conchars_pic && Com_GameIsHexen2Family()) {
            static const char *const h2_con_paths[] = {
                "gfx/menu/conchars.lmp",
                "gfx/conchars.lmp",
            };
            for (size_t i = 0; i < q_countof(h2_con_paths) && !q1_cl.conchars_pic; i++) {
                byte *raw = NULL;
                int len = FS_LoadFile(h2_con_paths[i], (void **)&raw);
                if (raw && len >= 128 * 128) {
                    const byte *pixels = raw;
                    size_t plen = (size_t)len;
                    if (len >= 8 + 128 * 128 && RL32(raw) == 128 && RL32(raw + 4) == 128) {
                        pixels = raw + 8;
                        plen = (size_t)(len - 8);
                    }
                    byte *rgba = NULL;
                    if (Q1_DecodeConchars(pixels, plen, &rgba) == Q_ERR_SUCCESS && rgba) {
                        q1_cl.conchars_pic = R_RegisterRawImage(
                            "*h2/conchars", 128, 128, rgba, IT_FONT,
                            IF_PERMANENT | IF_TRANSPARENT | IF_NEAREST | IF_NOSCRAP);
                        Z_Free(rgba);
                    }
                }
                if (raw) FS_FreeFile(raw);
            }
        }
        /* Clean fallback to built-in 8x8 conchars when fixture has neither gfx.wad nor conchars.lmp */
        if (!q1_cl.conchars_pic && Com_GameIsHexen2Family()) {
            q1_cl.conchars_pic = R_RegisterFont("conchars");
        }
    }
    return q1_cl.conchars_pic;
}

qhandle_t Q1_GetConbackPic(void)
{
    if (!q1_cl.conback_pic) {
        q1_cl.conback_pic = Q1_RegisterLmpPic("gfx/conback.lmp", true);
    }
    return q1_cl.conback_pic;
}

void Q1_CL_RegisterMedia(void)
{
    Q1_Palette_Load();
    {
        extern uint32_t d_8to24table[256];
        memcpy(d_8to24table, Q1_Palette_RGBA_Opaque(), sizeof(d_8to24table));
    }
    Q1_Wad_InitDefault();

    q1_cl.conchars_pic = 0;
    q1_cl.conback_pic = 0;
    q1_cl.crosshair_custom_pic = 0;
    q1_cl.crosshair_custom_key[0] = '\0';
    (void)Q1_GetConcharsFont();
    (void)Q1_GetConbackPic();
    Con_RegisterMedia();

    Q1_Sbar_RegisterMedia();
    Q1_Menu_RegisterMedia();
    if (Com_GameIsHexen2Family()) {
        H2_Sbar_RegisterMedia();
    }
    Q1_CSQC_InvalidatePics();
    Q1_CL_ClearPlayerSkinCache(-1);
    Q1_CL_ClearSimpleIconCache();
    if (Com_GameIsQW()) {
        QW_CL_RegisterMedia();
    } else if (Com_GameIsHexenWorld()) {
        HW_CL_RegisterMedia();
    }
    if (q1_r_md5) {
        Q1_MD5_Changed(q1_r_md5);
    }

    /* If we are currently in a map (e.g. after OpenGL <-> Vulkan live switch), reload map models */
    if (q1_cls.state == Q1_CA_CONNECTED && q1_cl.model_names[1][0]) {
        Q1_CL_ReloadMapMedia();
    }
}

void Q1_CL_OnGameChanged(void)
{
    if (!q1_cl_initialized || COM_DEDICATED) return;

    Q1_Wad_ShutdownDefault();
    Q1_Palette_Load();
    Q1_Wad_InitDefault();
    Q1_EffectInfo_LoadFromVFS();
    Q1_Loc_LoadFromVFS();
    Q1_CL_RegisterMedia();
    Q1_CL_InstallEnhancedFXHooks();
    if (Com_GameIsQW()) {
        QW_CL_OnGameChanged();
    } else if (Com_GameIsHexenWorld()) {
        HW_CL_OnGameChanged();
    }
    OGG_LoadTrackList();
}

#define Q1_PLAYER_SKIN_CACHE_SIZE 64

typedef struct {
    bool        in_use;
    int         slot;
    int         colors;
    int         skin_index;
    int         submesh_index;  /* -1 = MDL single skin, >= 0 = MD5 submesh */
    bool        is_md5;
    char        model_name[MAX_QPATH];
    qhandle_t   handle;
    uint32_t    last_used;
} q1_player_skin_cache_t;

static q1_player_skin_cache_t q1_player_skin_cache[Q1_PLAYER_SKIN_CACHE_SIZE];
static uint32_t               q1_player_skin_cache_clock;

#define Q1_MD5_SKIN_PROBE_CACHE_SIZE 32

typedef struct {
    bool        in_use;
    uint64_t    fs_gen;
    int         md5_mode;
    int         skin_index;
    bool        has_md5;
    bool        has_lmp[ENTITY_MAX_SUBOBJ_SKINS];
    char        model_name[MAX_QPATH];
    char        lmp_paths[ENTITY_MAX_SUBOBJ_SKINS][MAX_QPATH];
    uint32_t    last_used;
} q1_md5_skin_probe_t;

static q1_md5_skin_probe_t q1_md5_skin_probe_cache[Q1_MD5_SKIN_PROBE_CACHE_SIZE];
static uint32_t            q1_md5_skin_probe_clock;

static const q1_md5_skin_probe_t *Q1_CL_ResolveMD5SkinProbe(const char *model_name,
                                                            int skin_index,
                                                            int md5_mode)
{
    uint64_t fs_gen = FS_GetGeneration();
    uint32_t oldest_tick = UINT32_MAX;
    int oldest_idx = 0;
    int free_idx = -1;

    for (int i = 0; i < Q1_MD5_SKIN_PROBE_CACHE_SIZE; i++) {
        q1_md5_skin_probe_t *e = &q1_md5_skin_probe_cache[i];
        if (!e->in_use) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        if (e->fs_gen == fs_gen && e->md5_mode == md5_mode &&
            e->skin_index == skin_index && !Q_stricmp(e->model_name, model_name)) {
            e->last_used = ++q1_md5_skin_probe_clock;
            return e;
        }
        if (e->last_used < oldest_tick) {
            oldest_tick = e->last_used;
            oldest_idx = i;
        }
    }

    int target = (free_idx >= 0) ? free_idx : oldest_idx;
    q1_md5_skin_probe_t *e = &q1_md5_skin_probe_cache[target];
    memset(e, 0, sizeof(*e));
    e->in_use = true;
    e->fs_gen = fs_gen;
    e->md5_mode = md5_mode;
    e->skin_index = skin_index;
    Q_strlcpy(e->model_name, model_name, sizeof(e->model_name));
    e->last_used = ++q1_md5_skin_probe_clock;

    char base_path[MAX_QPATH], stem[MAX_QPATH], md5_path[MAX_QPATH];
    COM_SplitPath(model_name, stem, sizeof(stem), base_path, sizeof(base_path), true);
    bool mod_mdl = (md5_mode < 2) && FS_FileExistsEx(model_name, FS_PATH_GAME);
    unsigned md5_flags = mod_mdl ? FS_PATH_GAME : FS_PATH_ANY;

    if (Q_snprintf(md5_path, sizeof(md5_path), "%s%s.md5mesh", base_path, stem) < sizeof(md5_path) &&
        FS_FileExistsEx(md5_path, md5_flags)) {
        e->has_md5 = true;
    } else if (Q_snprintf(md5_path, sizeof(md5_path), "%smd5/%s.md5mesh", base_path, stem) < sizeof(md5_path) &&
               FS_FileExistsEx(md5_path, md5_flags)) {
        e->has_md5 = true;
    }

    if (e->has_md5) {
        for (int mesh = 0; mesh < ENTITY_MAX_SUBOBJ_SKINS; mesh++) {
            char lmp_path[MAX_QPATH];
            bool found = false;
            if (skin_index > 0 &&
                Q_snprintf(lmp_path, sizeof(lmp_path), "%s%s_%02d_%02d.lmp",
                           base_path, stem, mesh, skin_index) < sizeof(lmp_path) &&
                FS_FileExistsEx(lmp_path, md5_flags)) {
                found = true;
            } else if (Q_snprintf(lmp_path, sizeof(lmp_path), "%s%s_%02d_00.lmp",
                                  base_path, stem, mesh) < sizeof(lmp_path) &&
                       FS_FileExistsEx(lmp_path, md5_flags)) {
                found = true;
            }
            if (!found) {
                if (mesh > 0) break;
                continue;
            }
            e->has_lmp[mesh] = true;
            Q_strlcpy(e->lmp_paths[mesh], lmp_path, sizeof(e->lmp_paths[mesh]));
        }
    }

    return e;
}

static void Q1_CL_ClearPlayerSkinCache(int slot)
{
    for (int i = 0; i < Q1_PLAYER_SKIN_CACHE_SIZE; i++) {
        if (slot < 0 || q1_player_skin_cache[i].slot == slot) {
            q1_player_skin_cache[i].in_use = false;
            q1_player_skin_cache[i].handle = 0;
        }
    }
    if (slot < 0) {
        memset(q1_md5_skin_probe_cache, 0, sizeof(q1_md5_skin_probe_cache));
    }
}

void Q1_CL_InvalidatePlayerSkin(int slot)
{
    if (slot < 0 || slot >= Q1_MAX_SCOREBOARD) return;
    q1_cl.scores[slot].translated_colors = -1;
    Q1_CL_ClearPlayerSkinCache(slot);
}

static q1_player_skin_cache_t *Q1_CL_FindOrAllocPlayerSkinSlot(int slot, const char *model_name,
                                                               int skin_index, int submesh_index,
                                                               bool is_md5, int colors,
                                                               bool *out_hit)
{
    uint32_t oldest_tick = UINT32_MAX;
    int oldest_idx = 0;
    int free_idx = -1;

    for (int i = 0; i < Q1_PLAYER_SKIN_CACHE_SIZE; i++) {
        q1_player_skin_cache_t *e = &q1_player_skin_cache[i];
        if (!e->in_use) {
            if (free_idx < 0) free_idx = i;
            continue;
        }
        if (e->slot == slot && e->skin_index == skin_index &&
            e->submesh_index == submesh_index && e->is_md5 == is_md5 &&
            !Q_stricmp(e->model_name, model_name)) {
            e->last_used = ++q1_player_skin_cache_clock;
            if (e->colors == colors && e->handle) {
                *out_hit = true;
                return e;
            }
            *out_hit = false;
            return e;
        }
        if (e->last_used < oldest_tick) {
            oldest_tick = e->last_used;
            oldest_idx = i;
        }
    }

    int target = (free_idx >= 0) ? free_idx : oldest_idx;
    q1_player_skin_cache_t *e = &q1_player_skin_cache[target];
    memset(e, 0, sizeof(*e));
    e->in_use = true;
    e->slot = slot;
    e->skin_index = skin_index;
    e->submesh_index = submesh_index;
    e->is_md5 = is_md5;
    Q_strlcpy(e->model_name, model_name, sizeof(e->model_name));
    e->last_used = ++q1_player_skin_cache_clock;
    *out_hit = false;
    return e;
}

static qhandle_t Q1_CL_GetTranslatedMD5LmpSkin(int slot, const char *model_name,
                                               int skin_index, int submesh_index,
                                               const char *lmp_path, int colors)
{
    bool hit = false;
    q1_player_skin_cache_t *entry = Q1_CL_FindOrAllocPlayerSkinSlot(
        slot, model_name, skin_index, submesh_index, true, colors, &hit);
    if (hit) {
        return entry->handle;
    }

    byte *raw = NULL;
    int len = FS_LoadFile(lmp_path, (void **)&raw);
    if (!raw || len < 8) {
        if (raw) FS_FreeFile(raw);
        entry->in_use = false;
        return 0;
    }

    uint32_t lw = RL32(raw);
    uint32_t lh = RL32(raw + 4);
    if (lw < 1 || lw > 4096 || lh < 1 || lh > 4096 ||
        8ULL + (uint64_t)lw * (uint64_t)lh > (uint64_t)len) {
        FS_FreeFile(raw);
        entry->in_use = false;
        return 0;
    }

    int top = (colors >> 4) & 15;
    int bottom = colors & 15;
    byte map[256];
    Q1_BuildPlayerColorMap(map, top, bottom);

    size_t pixels = (size_t)lw * (size_t)lh;
    byte *translated = Z_Malloc(pixels);
    for (size_t p = 0; p < pixels; p++) {
        translated[p] = map[raw[8 + p]];
    }
    FS_FreeFile(raw);

    const bool holey = (Q1_ModelMeta_Flags(model_name) & Q1_MF_HOLEY) != 0;
    byte *rgba = Z_Malloc(pixels * 4);
    Q1_UnpackIndexedRGBA(translated, (int)lw, (int)lh, holey, false, rgba, NULL);
    Z_Free(translated);

    char regname[128];
    Q_snprintf(regname, sizeof(regname), "*q1pl_md5/%d_%d_%d_%s",
               slot, submesh_index, skin_index, COM_SkipPath(model_name));
    imageflags_t rflags = IF_NOSCRAP | (holey ? IF_TRANSPARENT : IF_NONE);
    entry->handle = R_RegisterRawImage(regname, (int)lw, (int)lh, rgba, IT_SKIN, rflags);
    if (entry->handle) {
        R_UpdateImageRGBA(entry->handle, (int)lw, (int)lh, rgba);
    }
    Z_Free(rgba);
    entry->colors = colors;
    return entry->handle;
}

static void Q1_CL_ApplyPlayerSkins(entity_t *re, int slot, const char *model_name, int skin_index)
{
    if (!re || slot < 0 || !model_name || !model_name[0]) {
        return;
    }
    int colors = 0;
    if (Com_GameIsQW()) {
        if (slot >= QW_MAX_CLIENTS) {
            return;
        }
        qhandle_t custom_pcx = QW_CL_GetPlayerSkinHandle(slot, skin_index);
        if (custom_pcx) {
            re->skin = custom_pcx;
            return;
        }
        const qw_player_info_t *pi = QW_CL_GetPlayerInfo(slot);
        colors = pi ? ((pi->topcolor << 4) | (pi->bottomcolor & 15)) : 0;
    } else if (Com_GameIsHexenWorld()) {
        if (slot >= HW_MAX_CLIENTS) {
            return;
        }
        const hw_player_info_t *pi = HW_CL_GetPlayerInfo(slot);
        colors = pi ? ((pi->topcolor << 4) | (pi->bottomcolor & 15)) : 0;
    } else {
        if (slot >= Q1_MAX_SCOREBOARD) {
            return;
        }
        colors = q1_cl.scores[slot].colors;
    }

    /* Check if this model uses Q1RE MD5 replacement with per-submesh .lmp skins (#57) */
    if (q1_r_md5 && q1_r_md5->integer) {
        const q1_md5_skin_probe_t *probe = Q1_CL_ResolveMD5SkinProbe(
            model_name, skin_index, q1_r_md5->integer);
        if (probe && probe->has_md5) {
            int bound_submeshes = 0;
            for (int mesh = 0; mesh < ENTITY_MAX_SUBOBJ_SKINS; mesh++) {
                if (!probe->has_lmp[mesh]) {
                    if (mesh > 0) break;
                    continue;
                }
                qhandle_t h = Q1_CL_GetTranslatedMD5LmpSkin(
                    slot, model_name, skin_index, mesh, probe->lmp_paths[mesh], colors);
                if (h) {
                    re->subobj_skins[mesh] = h;
                    bound_submeshes++;
                }
            }
            if (bound_submeshes > 0) {
                /* Single-skin MD5 (e.g. player_00_00.lmp split into Body/Gun/Axe submeshes):
                 * propagate the translated skin via re->skin so all split submeshes share it.
                 * Multi-skin MD5: subobj_skins[] preserves per-submesh textures without global override. */
                re->skin = (bound_submeshes == 1) ? re->subobj_skins[0] : 0;
                return;
            }
        }
    }

    /* Classic MDL / custom player model / h_player.mdl translation for any skin_index (#57, #71) */
    bool hit = false;
    q1_player_skin_cache_t *entry = Q1_CL_FindOrAllocPlayerSkinSlot(
        slot, model_name, skin_index, -1, false, colors, &hit);
    if (hit) {
        re->skin = entry->handle;
        return;
    }

    int top = (colors >> 4) & 15;
    int bottom = colors & 15;
    int w = 0, h = 0;
    byte *rgba = NULL;
    bool holey = false;
    if (!Q1_BuildTranslatedModelSkin(model_name, skin_index, top, bottom, &w, &h, &rgba, &holey)) {
        entry->in_use = false;
        return;
    }

    char regname[128];
    Q_snprintf(regname, sizeof(regname), "*q1pl_mdl/%d_%d_%s",
               slot, skin_index, COM_SkipPath(model_name));
    imageflags_t rflags = IF_NOSCRAP | (holey ? IF_TRANSPARENT : IF_NONE);
    entry->handle = R_RegisterRawImage(regname, w, h, rgba, IT_SKIN, rflags);
    if (entry->handle) {
        R_UpdateImageRGBA(entry->handle, w, h, rgba);
    }
    Z_Free(rgba);
    entry->colors = colors;
    re->skin = entry->handle;
}

/* =========================================================================
 * Dynamic lights, beams, particles & screen blends
 * ========================================================================= */

q1_dlight_t *Q1_CL_AllocDlight(int key)
{
    if (key) {
        for (int i = 0; i < Q1_MAX_DLIGHTS; i++) {
            if (q1_cl.dlights[i].key == key) {
                memset(&q1_cl.dlights[i], 0, sizeof(q1_cl.dlights[i]));
                q1_cl.dlights[i].key = key;
                VectorSet(q1_cl.dlights[i].color, 1.0f, 0.85f, 0.65f);
                return &q1_cl.dlights[i];
            }
        }
    }
    for (int i = 0; i < Q1_MAX_DLIGHTS; i++) {
        if (q1_cl.dlights[i].die < q1_cl.time) {
            memset(&q1_cl.dlights[i], 0, sizeof(q1_cl.dlights[i]));
            q1_cl.dlights[i].key = key;
            VectorSet(q1_cl.dlights[i].color, 1.0f, 0.85f, 0.65f);
            return &q1_cl.dlights[i];
        }
    }
    memset(&q1_cl.dlights[0], 0, sizeof(q1_cl.dlights[0]));
    q1_cl.dlights[0].key = key;
    VectorSet(q1_cl.dlights[0].color, 1.0f, 0.85f, 0.65f);
    return &q1_cl.dlights[0];
}

void Q1_CL_ParseBeam(int model_slot, sizebuf_t *msg)
{
    int ent = SZ_ReadShort(msg);
    vec3_t start, end;
    for (int i = 0; i < 3; i++) start[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
    for (int i = 0; i < 3; i++) end[i]   = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);

    qhandle_t model = (model_slot >= 0 && model_slot < 4) ? q1_cl.beam_models[model_slot] : 0;
    if (!model && model_slot == 3) {
        model = q1_cl.beam_models[1];
    }

    /* Track Thunderbolt beam owner for remote held-weapon shading in Q1/Q1RE/QW */
    if ((Com_GameIsQ1() || Com_GameIsQ1RE() || Com_GameIsQW()) &&
        model_slot == 1 && ent >= 1 && ent <= Q1_MAX_PLAYER_WEAPON_SLOTS) {
        q1_cl.player_weapon_family[ent - 1] = (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_PLASMA_BEAM;
    }

    for (int i = 0; i < Q1_MAX_BEAMS; i++) {
        if (q1_cl.beams[i].entity == ent) {
            q1_cl.beams[i].model = model;
            q1_cl.beams[i].endtime = q1_cl.time + 0.2;
            VectorCopy(start, q1_cl.beams[i].start);
            VectorCopy(end, q1_cl.beams[i].end);
            return;
        }
    }
    for (int i = 0; i < Q1_MAX_BEAMS; i++) {
        if (!q1_cl.beams[i].model || q1_cl.beams[i].endtime < q1_cl.time) {
            q1_cl.beams[i].entity = ent;
            q1_cl.beams[i].model = model;
            q1_cl.beams[i].endtime = q1_cl.time + 0.2;
            VectorCopy(start, q1_cl.beams[i].start);
            VectorCopy(end, q1_cl.beams[i].end);
            return;
        }
    }
}

static int Q1_GetMaxParticlesLimit(void)
{
    int lim = q1_r_maxparticles ? q1_r_maxparticles->integer : 16384;
    return Q_clip(lim, 1024, Q1_PARTICLES_MAX);
}

static bool Q1_GrowParticlePool(int min_needed)
{
    int limit = Q1_GetMaxParticlesLimit();
    if (q1_cl.particles && q1_cl.particles_cap >= min_needed) {
        return true;
    }
    if (q1_cl.particles_cap >= limit) {
        return false;
    }
    int new_cap = Q1_CL_NextParticlePoolCap(q1_cl.particles_cap, min_needed, limit);
    if (new_cap <= q1_cl.particles_cap) {
        return false;
    }
    q1_particle_t *grown = Z_Realloc(q1_cl.particles, sizeof(*grown) * (size_t)new_cap);
    if (!grown) {
        return false;
    }
    memset(grown + q1_cl.particles_cap, 0,
           sizeof(*grown) * (size_t)(new_cap - q1_cl.particles_cap));
    q1_cl.particles = grown;
    q1_cl.particles_cap = new_cap;
    return true;
}

static q1_particle_t *Q1_AllocParticle(void)
{
    static q1_particle_t oom_fallback;
    if (!q1_cl.particles || q1_cl.particles_cap <= 0) {
        if (!Q1_GrowParticlePool(Q1_PARTICLES_INITIAL)) {
            memset(&oom_fallback, 0, sizeof(oom_fallback));
            oom_fallback.active = true;
            return &oom_fallback;
        }
    }

    int cap = q1_cl.particles_cap;
    if (q1_cl.particle_cursor < 0 || q1_cl.particle_cursor >= cap) {
        q1_cl.particle_cursor = 0;
    }

    for (int i = 0; i < cap; i++) {
        int idx = (q1_cl.particle_cursor + i) % cap;
        if (!q1_cl.particles[idx].active || q1_cl.particles[idx].die < q1_cl.time) {
            q1_cl.particle_cursor = (idx + 1) % cap;
            q1_particle_t *p = &q1_cl.particles[idx];
            memset(p, 0, sizeof(*p));
            p->active = true;
            return p;
        }
    }

    /* Pool is saturated: grow dynamically on demand up to r_maxparticles (#78). */
    int old_cap = cap;
    if (Q1_GrowParticlePool(old_cap + 1) && q1_cl.particles_cap > old_cap) {
        q1_cl.particle_cursor = (old_cap + 1) % q1_cl.particles_cap;
        q1_particle_t *p = &q1_cl.particles[old_cap];
        memset(p, 0, sizeof(*p));
        p->active = true;
        return p;
    }

    q1_cl.particle_cursor = (q1_cl.particle_cursor + 1) % cap;
    q1_particle_t *p = &q1_cl.particles[q1_cl.particle_cursor];
    memset(p, 0, sizeof(*p));
    p->active = true;
    return p;
}

void Q1_CL_RunParticleEffect(const vec3_t org, const vec3_t dir, int color, int count)
{
    for (int i = 0; i < count; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        if (count == 1024) {
            p->die = q1_cl.time + 5.0;
            p->color = (float)((rand() & 7) + (color & ~7));
            p->type = (i & 1) ? Q1_PT_EXPLODE : Q1_PT_EXPLODE2;
            for (int j = 0; j < 3; j++) {
                p->org[j] = org[j] + (float)((rand() % 32) - 16);
                p->vel[j] = (float)((rand() % 512) - 256);
            }
        } else {
            p->die = q1_cl.time + 0.1 * (double)(rand() % 5);
            p->color = (float)((color & ~7) + (rand() & 7));
            p->type = Q1_PT_SLOWGRAV;
            for (int j = 0; j < 3; j++) {
                p->org[j] = org[j] + (float)((rand() & 15) - 8);
                p->vel[j] = dir[j] * 15.0f;
            }
        }
    }
}

void Q1_CL_ParticleExplosion(const vec3_t org)
{
    for (int i = 0; i < 384; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        p->die = q1_cl.time + 5.0;
        p->color = 0x6f;
        p->ramp = (float)(rand() & 3);
        p->type = (i & 1) ? Q1_PT_EXPLODE : Q1_PT_EXPLODE2;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((rand() % 32) - 16);
            p->vel[j] = (float)((rand() % 512) - 256);
        }
    }
}

void Q1_CL_ParticleExplosion2(const vec3_t org, int color_start, int color_len)
{
    int color_mod = 0;
    if (color_len <= 0) color_len = 1;
    for (int i = 0; i < 256; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        p->die = q1_cl.time + 0.3;
        p->color = (float)(color_start + (color_mod % color_len));
        color_mod++;
        p->type = Q1_PT_BLOB;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((rand() % 32) - 16);
            p->vel[j] = (float)((rand() % 512) - 256);
        }
    }
}

void Q1_CL_BlobExplosion(const vec3_t org)
{
    for (int i = 0; i < 384; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        p->die = q1_cl.time + 1.0 + (double)(rand() & 8) * 0.05;
        if (i & 1) {
            p->type = Q1_PT_BLOB;
            p->color = (float)(66 + (rand() % 6));
        } else {
            p->type = Q1_PT_BLOB2;
            p->color = (float)(150 + (rand() % 6));
        }
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((rand() % 32) - 16);
            p->vel[j] = (float)((rand() % 512) - 256);
        }
    }
}

void Q1_CL_LavaSplash(const vec3_t org)
{
    for (int i = -16; i < 16; i += 2) {
        for (int j = -16; j < 16; j += 2) {
            q1_particle_t *p = Q1_AllocParticle();
            p->die = q1_cl.time + 2.0 + (double)(rand() & 31) * 0.02;
            p->color = (float)(224 + (rand() & 7));
            p->type = Q1_PT_SLOWGRAV;
            vec3_t dir;
            dir[0] = (float)j * 8.0f + (float)(rand() & 7);
            dir[1] = (float)i * 8.0f + (float)(rand() & 7);
            dir[2] = 256.0f;
            p->org[0] = org[0] + dir[0];
            p->org[1] = org[1] + dir[1];
            p->org[2] = org[2] + (float)(rand() & 63);
            VectorNormalize(dir);
            float vel = 50.0f + (float)(rand() & 63);
            VectorScale(dir, vel, p->vel);
        }
    }
}

void Q1_CL_TeleportSplash(const vec3_t org)
{
    for (int i = -16; i < 16; i += 4) {
        for (int j = -16; j < 16; j += 4) {
            for (int k = -24; k < 32; k += 4) {
                q1_particle_t *p = Q1_AllocParticle();
                p->die = q1_cl.time + 0.2 + (double)(rand() & 7) * 0.02;
                p->color = (float)(7 + (rand() & 7));
                p->type = Q1_PT_SLOWGRAV;
                vec3_t dir = { (float)(j * 8), (float)(i * 8), (float)(k * 8) };
                p->org[0] = org[0] + (float)i + (float)(rand() & 3);
                p->org[1] = org[1] + (float)j + (float)(rand() & 3);
                p->org[2] = org[2] + (float)k + (float)(rand() & 3);
                VectorNormalize(dir);
                float vel = 50.0f + (float)(rand() & 63);
                VectorScale(dir, vel, p->vel);
            }
        }
    }
}

void Q1_CL_RocketTrail(const vec3_t start, const vec3_t end, int type)
{
    static int tracercount = 0;
    vec3_t vec;
    VectorSubtract(end, start, vec);
    float len = VectorNormalize(vec);
    if (!isfinite(len) || len <= 0.0f)
        return;
    if (len > 4096.0f)
        len = 4096.0f;
    float dec = (type < 128) ? 3.0f : 6.0f;
    if (type >= 128) type -= 128;

    vec3_t pos;
    VectorCopy(start, pos);

    while (len > 0.0f) {
        len -= dec;
        q1_particle_t *p = Q1_AllocParticle();
        VectorClear(p->vel);
        p->die = q1_cl.time + 2.0;

        switch (type) {
        case 0: /* Rocket */
            p->ramp = (float)(rand() & 3);
            p->color = (float)(0x6f + (int)p->ramp);
            p->type = Q1_PT_FIRE;
            for (int j = 0; j < 3; j++) p->org[j] = pos[j] + (float)((rand() % 6) - 3);
            break;
        case 1: /* Grenade smoke */
            p->ramp = (float)((rand() & 3) + 2);
            p->color = (float)(0x6f + (int)p->ramp);
            p->type = Q1_PT_FIRE;
            for (int j = 0; j < 3; j++) p->org[j] = pos[j] + (float)((rand() % 6) - 3);
            break;
        case 2: /* Blood */
            p->type = Q1_PT_GRAV;
            p->color = (float)(67 + (rand() & 3));
            for (int j = 0; j < 3; j++) p->org[j] = pos[j] + (float)((rand() % 6) - 3);
            break;
        case 3: /* Wizard tracer */
        case 5: /* Hell Knight tracer */
            p->die = q1_cl.time + 0.5;
            p->type = Q1_PT_STATIC;
            p->color = (type == 3) ? (float)(52 + ((tracercount & 4) << 1))
                                   : (float)(230 + ((tracercount & 4) << 1));
            tracercount++;
            VectorCopy(pos, p->org);
            if (tracercount & 1) {
                p->vel[0] = 30.0f * vec[1];
                p->vel[1] = 30.0f * -vec[0];
            } else {
                p->vel[0] = -30.0f * vec[1];
                p->vel[1] = 30.0f * vec[0];
            }
            break;
        case 4: /* Slight blood */
            p->type = Q1_PT_GRAV;
            p->color = (float)(67 + (rand() & 3));
            for (int j = 0; j < 3; j++) p->org[j] = pos[j] + (float)((rand() % 6) - 3);
            len -= 3.0f;
            break;
        case 6: /* Vore */
        default:
            p->color = (float)(9 * 16 + 8 + (rand() & 3));
            p->type = Q1_PT_STATIC;
            p->die = q1_cl.time + 0.3;
            for (int j = 0; j < 3; j++) p->org[j] = pos[j] + (float)((rand() & 15) - 8);
            break;
        }
        VectorMA(pos, dec, vec, pos);
    }
}

void Q1_CL_EntityParticles(const vec3_t org)
{
    for (int i = 0; i < 24; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        float angle = (float)q1_cl.time * 2.0f + (float)i * 0.5f;
        p->die = q1_cl.time + 0.05;
        p->color = 0x6f;
        p->type = Q1_PT_STATIC;
        p->org[0] = org[0] + cosf(angle) * 28.0f + (float)((rand() & 7) - 4);
        p->org[1] = org[1] + sinf(angle) * 28.0f + (float)((rand() & 7) - 4);
        p->org[2] = org[2] + sinf(angle * 1.3f) * 24.0f;
    }
}

void Q1_CL_ParticleRain(const vec3_t mins, const vec3_t maxs, const vec3_t dir,
                        int count, int colorbase, bool snow)
{
    if (q1_r_part_rain && !q1_r_part_rain->integer) {
        return;
    }
    if (count <= 0) return;
    if (!snow) {
        R_Material_NotifyRainActivity(1.0f);
    }
    if (count > 256) count = 256;
    for (int i = 0; i < count; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        for (int j = 0; j < 3; j++) {
            float r = (float)(rand() & 0x7fff) / 32768.0f;
            p->org[j] = mins[j] + r * (maxs[j] - mins[j]);
        }
        VectorCopy(dir, p->vel);
        if (snow) {
            p->vel[0] += (float)((rand() % 32) - 16);
            p->vel[1] += (float)((rand() % 32) - 16);
            p->die = q1_cl.time + 1.8 + ((float)(rand() & 7) * 0.15);
            p->type = Q1_PT_SLOWGRAV;
        } else {
            p->die = q1_cl.time + 0.8 + ((float)(rand() & 7) * 0.08);
            p->type = Q1_PT_STATIC;
        }
        p->color = (float)((colorbase + (rand() & 3)) & 255);
    }
}

void Q1_CL_ParticleCube(const vec3_t mins, const vec3_t maxs, const vec3_t dir,
                        int count, int colorbase, bool gravity, float jitter)
{
    if (count <= 0) return;
    if (count > 256) count = 256;
    for (int i = 0; i < count; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        for (int j = 0; j < 3; j++) {
            float r = (float)(rand() & 0x7fff) / 32768.0f;
            p->org[j] = mins[j] + r * (maxs[j] - mins[j]);
            float jv = ((float)(rand() & 0x7fff) / 16384.0f - 1.0f) * jitter;
            p->vel[j] = dir[j] + jv;
        }
        p->die = q1_cl.time + 0.4 + ((float)(rand() & 7) * 0.1);
        p->type = gravity ? Q1_PT_GRAV : Q1_PT_STATIC;
        p->color = (float)((colorbase + (rand() & 3)) & 255);
    }
}

void Q1_CL_BloodEffect(const vec3_t org, const vec3_t dir, int count)
{
    Q1_CL_RunParticleEffect(org, dir, 67, Q_clip(count, 1, 128));
}

void Q1_CL_SparkEffect(const vec3_t org, const vec3_t dir, int count)
{
    int n = Q_clip(count, 1, 96);
    for (int i = 0; i < n; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        p->die = q1_cl.time + 0.15 + ((float)(rand() & 7) * 0.05);
        p->color = (float)(226 + (rand() & 7));
        p->type = Q1_PT_GRAV;
        for (int j = 0; j < 3; j++) {
            p->org[j] = org[j] + (float)((rand() % 6) - 3);
            p->vel[j] = dir[j] * 2.0f + (float)((rand() % 120) - 60);
        }
    }
}

void Q1_CL_ExplosionRGB(const vec3_t org, const vec3_t color)
{
    Q1_CL_ParticleExplosion(org);
    IN_Gamepad_HapticExplosion(Distance(org, q1_cl.refdef_vieworg), 700.0f, 0.95f);
    q1_dlight_t *dl = Q1_CL_AllocDlight(0);
    if (dl) {
        Q1_CL_NudgeExplosionOrigin(q1_cl.worldmodel, org, dl->origin);
        dl->radius = 350.0f;
        dl->die = q1_cl.time + 0.5;
        dl->decay = 300.0f;
        VectorCopy(color, dl->color);
    }
}

void Q1_CL_CustomFlash(const vec3_t org, float radius, float lifetime, const vec3_t color)
{
    q1_dlight_t *dl = Q1_CL_AllocDlight(0);
    if (dl) {
        VectorCopy(org, dl->origin);
        dl->radius = max(radius, 16.0f);
        dl->die = q1_cl.time + max(lifetime, 0.05f);
        dl->decay = dl->radius / max(lifetime, 0.05f);
        VectorCopy(color, dl->color);
    }
}

static void Q1_CL_SpawnEffectStage(const q1_effect_stage_t *st, const vec3_t org, const vec3_t vel, int mult, bool is_gore_effect)
{
    if (!st) {
        return;
    }
    if (is_gore_effect && R_EnhancedFX_IsEnabled() && !R_EnhancedFX_GoreEnabled()) {
        return;
    }
    if (st->light_radius > 1.0f) {
        q1_dlight_t *dl = Q1_CL_AllocDlight(0);
        if (dl) {
            VectorAdd(org, st->origin_offset, dl->origin);
            dl->radius = st->light_radius;
            dl->decay = (st->light_radius_fade > 0.0f) ? st->light_radius_fade : (st->light_radius * 2.0f);
            dl->die = q1_cl.time + (dl->decay > 1.0f ? (double)(dl->radius / dl->decay) : 0.35);
            VectorCopy(st->light_color, dl->color);
            if (dl->color[0] <= 0.0f && dl->color[1] <= 0.0f && dl->color[2] <= 0.0f) {
                VectorSet(dl->color, 1.0f, 0.85f, 0.65f);
            }
        }
    }

    if (st->type == Q1_EFF_TYPE_DECAL) {
        vec3_t normal;
        VectorCopy(vel, normal);
        if (VectorNormalize(normal) < 0.001f) {
            return;
        }
        float frac = (float)(rand() & 255) / 255.0f;
        byte r = (byte)Q_clip((int)(st->color_min[0] + frac * (float)(st->color_max[0] - st->color_min[0])), 0, 255);
        byte g = (byte)Q_clip((int)(st->color_min[1] + frac * (float)(st->color_max[1] - st->color_min[1])), 0, 255);
        byte b = (byte)Q_clip((int)(st->color_min[2] + frac * (float)(st->color_max[2] - st->color_min[2])), 0, 255);
        float a_val = st->alpha_min + frac * (st->alpha_max - st->alpha_min);
        float life = (st->alpha_fade > 0.5f) ? (a_val / st->alpha_fade) : 10.0f;
        vec3_t dpos;
        VectorAdd(org, st->origin_offset, dpos);
        if (R_EnhancedFX_IsEnabled() && R_Decals_Enabled()) {
            r_decal_kind_t dkind = is_gore_effect ? R_DECAL_BLOOD : R_DECAL_SCORCH;
            float rad = Q_clipf(0.5f * (st->size_min + st->size_max), 3.0f, 48.0f);
            R_Decals_Add(dpos, normal, rad, frand() * (2.0f * M_PIf),
                         dkind, COLOR_RGBA(r, g, b, (byte)Q_clip((int)a_val, 40, 255)), (float)q1_cl.time);
            return;
        }
        q1_particle_t *p = Q1_AllocParticle();
        p->use_rgba = true;
        p->rgba = COLOR_RGBA(r, g, b, 255).u32;
        p->alpha = Q_clipf(a_val / 255.0f, 0.15f, 1.0f);
        p->scale = Q_clipf(0.5f * (st->size_min + st->size_max), 2.0f, 64.0f);
        p->die = q1_cl.time + (double)Q_clipf(life, 1.0f, 30.0f);
        p->type = Q1_PT_STATIC;
        p->part_flags = PART_FLAG_DECAL | (st->blend_add ? PART_FLAG_ADDITIVE : 0);
        VectorCopy(dpos, p->org);
        VectorClear(p->vel);
        VectorCopy(normal, p->dir);
        p->angle = (float)(rand() % 360);
        return;
    }

    float fcount = st->count_abs + st->count * (float)max(mult, 1);
    int n = Q_clip((int)(fcount + 0.5f), 0, 96);
    for (int i = 0; i < n; i++) {
        q1_particle_t *p = Q1_AllocParticle();
        float frac = (float)(rand() & 255) / 255.0f;
        byte r = (byte)Q_clip((int)(st->color_min[0] + frac * (float)(st->color_max[0] - st->color_min[0])), 0, 255);
        byte g = (byte)Q_clip((int)(st->color_min[1] + frac * (float)(st->color_max[1] - st->color_min[1])), 0, 255);
        byte b = (byte)Q_clip((int)(st->color_min[2] + frac * (float)(st->color_max[2] - st->color_min[2])), 0, 255);
        float a_val = st->alpha_min + frac * (st->alpha_max - st->alpha_min);
        float a_norm = Q_clipf(a_val / 255.0f, 0.15f, 1.0f);
        float life = (st->alpha_fade > 1.0f) ? (a_val / st->alpha_fade) : 0.5f;
        life = Q_clipf(life, 0.08f, 3.0f);

        p->use_rgba = true;
        p->rgba = COLOR_RGBA(r, g, b, 255).u32;
        p->alpha = a_norm;
        p->scale = Q_clipf(0.5f * (st->size_min + st->size_max) * 0.35f, 0.4f, 2.5f);
        p->part_flags = st->blend_add ? PART_FLAG_ADDITIVE : 0;
        p->die = q1_cl.time + (double)life;
        if (st->gravity > 0.25f)       p->type = Q1_PT_GRAV;
        else if (st->gravity > 0.01f)  p->type = Q1_PT_SLOWGRAV;
        else                           p->type = Q1_PT_STATIC;

        for (int j = 0; j < 3; j++) {
            float oj = ((float)(rand() & 255) / 127.5f - 1.0f) * st->origin_jitter[j];
            float vj = ((float)(rand() & 255) / 127.5f - 1.0f) * st->velocity_jitter[j];
            p->org[j] = org[j] + st->origin_offset[j] + oj;
            p->vel[j] = vel[j] * st->velocity_multiplier + st->velocity_offset[j] + vj;
        }
    }
}

void Q1_CL_PointParticles(int effectnum, const vec3_t org, const vec3_t vel, int count)
{
    const q1_effect_def_t *def = Q1_EffectInfo_Get(effectnum);
    if (def && def->first_stage >= 0) {
        const bool is_gore = (Q_stristr(def->name, "blood") != NULL ||
                              Q_stristr(def->name, "gib") != NULL ||
                              Q_stristr(def->name, "gore") != NULL);
        for (int si = def->first_stage; si >= 0; ) {
            const q1_effect_stage_t *st = Q1_EffectInfo_GetStage(si);
            if (!st) break;
            Q1_CL_SpawnEffectStage(st, org, vel, count, is_gore);
            si = st->next_stage;
        }
        return;
    }

    /* Fallback deterministic palette mapping when effectinfo.txt has no matching entry */
    static const int eff_colors[16] = {
        73, 232, 208, 67, 192, 226, 107, 145, 111, 240, 210, 52, 88, 176, 12, 244
    };
    int c = eff_colors[effectnum & 15];
    Q1_CL_RunParticleEffect(org, vel, c, Q_clip(count > 0 ? count : 8, 1, 128));
}

void Q1_CL_TrailParticles(int effectnum, const vec3_t start, const vec3_t end)
{
    const q1_effect_def_t *def = Q1_EffectInfo_Get(effectnum);
    if (def && def->first_stage >= 0) {
        vec3_t delta, pos;
        VectorSubtract(end, start, delta);
        float len = VectorNormalize(delta);
        float spacing = 8.0f;
        const q1_effect_stage_t *st0 = Q1_EffectInfo_GetStage(def->first_stage);
        if (st0 && st0->trail_spacing > 1.0f) {
            spacing = st0->trail_spacing;
        }
        int steps = Q_clip((int)(len / spacing), 1, 24);
        for (int s = 0; s < steps; s++) {
            float t = (float)s / (float)steps;
            VectorMA(start, t * len, delta, pos);
            Q1_CL_PointParticles(effectnum, pos, vec3_origin, 1);
        }
        return;
    }
    Q1_CL_RocketTrail(start, end, effectnum % 7);
}

void Q1_CL_AddBonusFlash(void)
{
    if (q1_v_bonusflash && !q1_v_bonusflash->integer) return;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].destcolor[0] = 215;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].destcolor[1] = 186;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].destcolor[2] = 69;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].percent = 50.0f;
}

void Q1_CL_ParseDamage(int armor, int blood, const vec3_t from)
{
    q1_cl.faceanimtime = q1_cl.time + 0.2;

    float count = (float)(blood + armor) * 0.5f;
    if (count < 10.0f) count = 10.0f;

    q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent += 3.0f * count;
    if (q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent < 0.0f) q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent = 0.0f;
    if (q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent > 150.0f) q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent = 150.0f;

    if (armor > blood) {
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[0] = 200;
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[1] = 100;
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[2] = 100;
    } else if (armor) {
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[0] = 220;
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[1] = 50;
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[2] = 50;
    } else {
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[0] = 255;
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[1] = 0;
        q1_cl.cshifts[Q1_CSHIFT_DAMAGE].destcolor[2] = 0;
    }

    vec3_t forward, right, up, delta;
    AngleVectors(q1_cl.viewangles, forward, right, up);
    q1_cl_entity_t *viewer = (q1_cl.viewentity >= 0 && q1_cl.viewentity < q1_cl.entities_cap)
                                 ? &q1_cl.entities[q1_cl.viewentity]
                                 : NULL;
    if (viewer) {
        VectorSubtract(from, viewer->origin, delta);
        VectorNormalize(delta);
        float side = DotProduct(delta, right);
        IN_Gamepad_HapticDamage((float)(blood + armor), side);
        q1_cl.v_dmg_roll = count * side * (q1_v_kickroll ? q1_v_kickroll->value : 0.6f);
        side = DotProduct(delta, forward);
        q1_cl.v_dmg_pitch = count * side * (q1_v_kickpitch ? q1_v_kickpitch->value : 0.6f);
        q1_cl.v_dmg_time = q1_v_kicktime ? q1_v_kicktime->value : 0.5f;
    } else {
        IN_Gamepad_HapticDamage((float)(blood + armor), 0.0f);
    }
}

/* =========================================================================
 * Client simulation: interpolation, particles, view, move sending
 * ========================================================================= */

static float Q1_CL_LerpPoint(void)
{
    double sv_accum = 0.0, sv_step = 0.0;
    const bool use_local_phase =
        !q1_cls.demoplayback &&
        q1_cls.netcon && q1_cls.netcon->is_loopback &&
        Q1_SV_GetInterpolationPhase(&sv_accum, &sv_step);

    return Q1_CL_ComputeLerpFrac(&q1_cl.time,
                                 q1_cl.mtime[0], q1_cl.mtime[1],
                                 q1_cls.timedemo,
                                 use_local_phase, sv_accum, sv_step);
}

static bool Q1_CL_IsTomeActive(void)
{
    if (!Com_GameIsHexen2Family()) {
        return false;
    }
    return ((q1_cl.h2_view_flags & (int)H2_MLS_MASK) == (int)H2_MLS_POWERMODE) ||
           (q1_cl.h2_tome_time > q1_cl.time);
}

static void Q1_CL_CalcViewmodelOrigin(vec3_t out_vm_origin,
                                      vec3_t out_fwd, vec3_t out_right, vec3_t out_up,
                                      bool *out_mirror_x)
{
    vec3_t fwd, right, up, origin;
    AngleVectors(q1_cl.refdef_viewangles, fwd, right, up);
    VectorCopy(q1_cl.refdef_vieworg, origin);
    VectorMA(origin, q1_cl.bob * 0.4f, fwd, origin);

    int vs = q1_viewsize ? q1_viewsize->integer : 100;
    float z_fudge = 0.0f;
    if (vs <= 100)      z_fudge = 3.0f;
    else if (vs == 110) z_fudge = 1.5f;
    VectorMA(origin, z_fudge, up, origin);

    static cvar_t *hand_cv = NULL;
    static cvar_t *gun_cv = NULL;
    if (!hand_cv) hand_cv = Cvar_FindVar("hand");
    if (!gun_cv)  gun_cv = Cvar_FindVar("cl_gun");
    int hand_mode = hand_cv ? hand_cv->integer : 2;
    int gun_mode = gun_cv ? gun_cv->integer : 1;
    vec3_t vm_ofs;
    Q1_CalcViewmodelOffset(hand_mode,
                           q1_cl_gunx ? q1_cl_gunx->value : 0.0f,
                           q1_cl_guny ? q1_cl_guny->value : 0.0f,
                           q1_cl_gunz ? q1_cl_gunz->value : 0.0f,
                           q1_cl_bobmodel && q1_cl_bobmodel->integer != 0,
                           q1_cl.time, q1_cl.velocity, q1_cl.onground,
                           vm_ofs);
    VectorMA(origin, vm_ofs[0], fwd, origin);
    VectorMA(origin, vm_ofs[1], right, origin);
    VectorMA(origin, vm_ofs[2], up, origin);

    if (out_vm_origin) VectorCopy(origin, out_vm_origin);
    if (out_fwd)       VectorCopy(fwd, out_fwd);
    if (out_right)     VectorCopy(right, out_right);
    if (out_up)        VectorCopy(up, out_up);
    if (out_mirror_x) {
        *out_mirror_x = ((hand_mode == 1 && gun_mode == 1) || gun_mode == 3);
    }
}

static bool Q1_CL_ResolveLocalWeaponMuzzle(q1_weapon_muzzle_info_t *out_info)
{
    const char *vname = (q1_cl.viewmodel_index > 1 && q1_cl.viewmodel_index < Q1_MAX_MODELS)
                            ? q1_cl.model_names[q1_cl.viewmodel_index]
                            : "";
    vec3_t mdl_tip;
    const float *tip_ptr = (vname[0] && Q1_ModelMeta_GetMuzzleTip(vname, mdl_tip)) ? mdl_tip : NULL;
    return Q1_ResolveWeaponMuzzle(Com_GameIsHexen2Family(),
                                  vname,
                                  q1_cl.stats[Q1_STAT_ACTIVEWEAPON],
                                  q1_cl.viewmodel_frame,
                                  q1_cl.stats[H2_STAT_PLAYERCLASS],
                                  Q1_CL_IsTomeActive(),
                                  tip_ptr,
                                  out_info);
}

bool Q1_CL_GetViewmodelBarrelTip(vec3_t out_tip, vec3_t out_fwd, vec3_t out_right)
{
    q1_weapon_muzzle_info_t info;
    Q1_CL_ResolveLocalWeaponMuzzle(&info);
    vec3_t vm_org, fwd, right, up;
    bool mirror_x = false;
    Q1_CL_CalcViewmodelOrigin(vm_org, fwd, right, up, &mirror_x);
    vm_org[2] += q1_cl.bob;
    Q1_ComputeViewmodelBarrelTip(q1_cl.refdef_vieworg, vm_org, fwd, right, up,
                                 info.barrel_ofs, mirror_x, out_tip, out_right);
    if (out_fwd) {
        VectorCopy(fwd, out_fwd);
    }
    return true;
}

void Q1_CL_SpawnMuzzleFlash(int ent_num, const vec3_t ent_origin, const vec3_t ent_angles,
                            const char *model_name, q1_dlight_t *dl)
{
    if (!R_EnhancedFX_IsEnabled() || !ent_origin || !ent_angles) {
        return;
    }
    static cvar_t *mz_cv = NULL;
    if (!mz_cv) mz_cv = Cvar_FindVar("cl_muzzleflashes");
    if (mz_cv && !mz_cv->integer) {
        return;
    }

    const bool is_h2 = Com_GameIsHexen2Family();
    const bool is_local_player = (ent_num == q1_cl.viewentity);
    const bool thirdperson = (q1_chase_active && q1_chase_active->integer != 0);

    vec3_t fv, rv, uv, morg;
    AngleVectors(ent_angles, fv, rv, uv);
    VectorMA(ent_origin, 18.0f, fv, morg);
    morg[2] += 16.0f;

    q1_weapon_muzzle_info_t info;
    if (is_local_player) {
        if (!Q1_CL_ResolveLocalWeaponMuzzle(&info)) {
            return;
        }
        if (dl) {
            VectorCopy(info.dlight_tint, dl->color);
        }
        const bool draw_vm = (!thirdperson && (!q1_r_drawviewmodel || q1_r_drawviewmodel->integer != 0));
        if (draw_vm) {
            vec3_t fp_tip, fp_fwd, fp_right;
            Q1_CL_GetViewmodelBarrelTip(fp_tip, fp_fwd, fp_right);
            int mflags = CL_FX_MUZZLE_FIRST_PERSON | CL_FX_MUZZLE_THIRD_PERSON | info.muzzle_flags;
            CL_EnhancedFX_SpawnMuzzleFlash(ent_num, 0, morg, fp_fwd, info.style,
                                           info.tint, info.scale, mflags);
            CL_EnhancedFX_TrackViewMuzzleFlash(ent_num, fp_tip, fp_fwd, fp_right, NULL);
            if (info.bullet_tracers > 0) {
                CL_EnhancedFX_NoteBulletShot(fp_tip, fp_fwd, info.bullet_tracers, 0);
            }
        } else {
            static const float lo[3] = { 18.0f, 0.0f, 16.0f };
            CL_EnhancedFX_SpawnEntityMuzzleFlash(ent_num, morg, fv, lo, info.style,
                                                 info.tint, info.scale);
            if (info.bullet_tracers > 0) {
                CL_EnhancedFX_NoteBulletShot(morg, fv, info.bullet_tracers, 0);
            }
        }
    } else {
        uint8_t wfam = (ent_num >= 1 && ent_num <= Q1_MAX_PLAYER_WEAPON_SLOTS)
                           ? q1_cl.player_weapon_family[ent_num - 1]
                           : 0u;
        if (!Q1_ResolveMonsterMuzzle(is_h2, model_name, wfam, &info)) {
            return;
        }
        if (dl) {
            VectorCopy(info.dlight_tint, dl->color);
        }
        static const float lo[3] = { 18.0f, 0.0f, 16.0f };
        CL_EnhancedFX_SpawnEntityMuzzleFlash(ent_num, morg, fv, lo, info.style,
                                             info.tint, info.scale);
        if (info.bullet_tracers > 0) {
            CL_EnhancedFX_NoteBulletShot(morg, fv, info.bullet_tracers, 0);
        }
    }
}

static void Q1_CL_RelinkEntities(float frac)
{
    for (int i = 0; i < 3; i++) {
        q1_cl.velocity[i] = q1_cl.mvelocity[1][i] +
                            frac * (q1_cl.mvelocity[0][i] - q1_cl.mvelocity[1][i]);
    }

    if (q1_cls.demoplayback) {
        for (int i = 0; i < 3; i++) {
            float d = q1_cl.mviewangles[0][i] - q1_cl.mviewangles[1][i];
            if (d > 180.0f) d -= 360.0f;
            else if (d < -180.0f) d += 360.0f;
            q1_cl.viewangles[i] = q1_cl.mviewangles[1][i] + frac * d;
        }
    }

    for (int i = 1; i < q1_cl.num_entities && i < q1_cl.entities_cap; i++) {
        q1_cl_entity_t *ent = &q1_cl.entities[i];
        if (ent->msgtime != q1_cl.mtime[0]) continue;
        if (!ent->modelindex && i != q1_cl.viewentity) continue;

        if (ent->forcelink) {
            VectorCopy(ent->msg_origins[0], ent->origin);
            VectorCopy(ent->msg_angles[0], ent->angles);
            ent->forcelink = false;
        } else if (ent->is_step && (!q1_r_lerpmodels || q1_r_lerpmodels->integer)) {
            vec3_t delta;
            VectorSubtract(ent->step_origin_new, ent->step_origin_old, delta);
            float f = 1.0f;
            if (fabsf(delta[0]) <= 100.0f && fabsf(delta[1]) <= 100.0f && fabsf(delta[2]) <= 100.0f &&
                ent->movelerp_interval > 0.001f) {
                f = Q_clipf((float)((q1_cl.time - ent->movelerp_start) / ent->movelerp_interval), 0.0f, 1.0f);
            }
            for (int j = 0; j < 3; j++) {
                ent->origin[j] = ent->step_origin_old[j] + f * delta[j];
                float d = ent->step_angles_new[j] - ent->step_angles_old[j];
                if (d > 180.0f) d -= 360.0f;
                else if (d < -180.0f) d += 360.0f;
                ent->angles[j] = ent->step_angles_old[j] + f * d;
            }
        } else {
            float f = frac;
            vec3_t delta;
            VectorSubtract(ent->msg_origins[0], ent->msg_origins[1], delta);
            if (fabsf(delta[0]) > 100.0f || fabsf(delta[1]) > 100.0f || fabsf(delta[2]) > 100.0f) {
                f = 1.0f; /* Teleport: do not interpolate */
            }
            for (int j = 0; j < 3; j++) {
                ent->origin[j] = ent->msg_origins[1][j] + f * delta[j];
                float d = ent->msg_angles[0][j] - ent->msg_angles[1][j];
                if (d > 180.0f) d -= 360.0f;
                else if (d < -180.0f) d += 360.0f;
                ent->angles[j] = ent->msg_angles[1][j] + f * d;
            }
        }

        const bool efx_on = R_EnhancedFX_IsEnabled();
        const bool is_h2 = Com_GameIsHexen2Family();
        const char *mname = (ent->modelindex > 0 && ent->modelindex < Q1_MAX_MODELS)
                                ? q1_cl.model_names[ent->modelindex]
                                : "";

        if (efx_on) {
            float ent_s = (ent->scale && ent->scale != Q1_ENTSCALE_DEFAULT)
                              ? ((float)ent->scale / 16.0f) : 1.0f;
            CL_EnhancedFX_TrackEntityMuzzleFlashes(i, ent->origin, ent->angles, ent_s, NULL);
            CL_LiquidSplash_TrackEntity(i, (uint32_t)ent->effects, 0u, mname,
                                        ent->origin, (int)(q1_cl.mtime[0] * 100.0), (float)q1_cl.time);
        }

        if (ent->effects & Q1_EF_BRIGHTFIELD) {
            if (efx_on)
                CL_EnhancedFX_SpawnTeleporter(ent->origin, CL_FX_TELEPORT_ITEM_RESPAWN);
            else
                Q1_CL_EntityParticles(ent->origin);
        }
        if (ent->effects & Q1_EF_MUZZLEFLASH) {
            const bool new_flash_packet = (ent->last_muzzle_mtime != ent->msgtime);
            q1_dlight_t *dl = Q1_CL_AllocDlight(i);
            vec3_t fv, rv, uv, morg;
            AngleVectors(ent->angles, fv, rv, uv);
            VectorMA(ent->origin, 18.0f, fv, morg);
            morg[2] += 16.0f;
            if (dl) {
                VectorCopy(morg, dl->origin);
                dl->radius = 200.0f + (float)(rand() & 31);
                dl->minlight = 32.0f;
                dl->die = q1_cl.time + 0.1;
                if (new_flash_packet || !efx_on) {
                    VectorSet(dl->color, 1.0f, 0.85f, 0.55f);
                }
            }
            if (efx_on && new_flash_packet) {
                ent->last_muzzle_mtime = ent->msgtime;
                Q1_CL_SpawnMuzzleFlash(i, ent->origin, ent->angles, mname, dl);
            }
        }
        if (ent->effects & Q1_EF_BRIGHTLIGHT) {
            q1_dlight_t *dl = Q1_CL_AllocDlight(i);
            if (dl) {
                VectorCopy(ent->origin, dl->origin);
                dl->origin[2] += 16.0f;
                dl->radius = 400.0f + (float)(rand() & 31);
                dl->die = q1_cl.time + 0.05;
                VectorSet(dl->color, 1.0f, 0.95f, 0.85f);
            }
        }
        if (ent->effects & Q1_EF_DIMLIGHT) {
            q1_dlight_t *dl = Q1_CL_AllocDlight(i);
            if (dl) {
                VectorCopy(ent->origin, dl->origin);
                dl->radius = 200.0f + (float)(rand() & 31);
                dl->die = q1_cl.time + 0.05;
                VectorSet(dl->color, 0.85f, 0.9f, 1.0f);
            }
        }
        if (is_h2) {
            /* Hexen II EF_DARKLIGHT(16) / EF_DARKFIELD(32) / EF_LIGHT(64) collide with Q1_EF_BLUE/RED/ADDITIVE! */
            if (ent->effects & H2_EF_DARKLIGHT) {
                q1_dlight_t *dl = Q1_CL_AllocDlight(i);
                if (dl) {
                    VectorCopy(ent->origin, dl->origin);
                    dl->radius = 200.0f;
                    dl->die = q1_cl.time + 0.05;
                    VectorSet(dl->color, -0.75f, -0.75f, -0.75f);
                }
            }
            if (ent->effects & H2_EF_DARKFIELD) {
                if (efx_on)
                    CL_EnhancedFX_SpawnSpecial(ent->origin, vec3_origin, CL_FX_SPECIAL_TRACKER_SHELL, 0, 2, 0.85f, 0.0f);
                else
                    Q1_CL_RunParticleEffect(ent->origin, vec3_origin, 0, 4);
            }
            if (ent->effects & H2_EF_LIGHT) {
                q1_dlight_t *dl = Q1_CL_AllocDlight(i);
                if (dl) {
                    VectorCopy(ent->origin, dl->origin);
                    dl->radius = 200.0f;
                    dl->die = q1_cl.time + 0.05;
                    VectorSet(dl->color, 1.0f, 0.88f, 0.60f);
                }
            }
        } else if (ent->effects & (Q1_EF_RED | Q1_EF_BLUE)) {
            q1_dlight_t *dl = Q1_CL_AllocDlight(i);
            if (dl) {
                VectorCopy(ent->origin, dl->origin);
                dl->radius = 200.0f;
                dl->die = q1_cl.time + 0.05;
                VectorSet(dl->color,
                          (ent->effects & Q1_EF_RED) ? 1.0f : 0.25f,
                          0.25f,
                          (ent->effects & Q1_EF_BLUE) ? 1.0f : 0.25f);
            }
        }
        if (ent->glow_size > 0) {
            q1_dlight_t *dl = Q1_CL_AllocDlight(i);
            if (dl) {
                const uint32_t *pal = Q1_Palette_RGBA_Opaque();
                color_t gc;
                gc.u32 = pal[ent->glow_color];
                VectorCopy(ent->origin, dl->origin);
                dl->radius = (float)ent->glow_size * 4.0f;
                dl->die = q1_cl.time + 0.05;
                VectorSet(dl->color,
                          (float)gc.u8[0] / 255.0f,
                          (float)gc.u8[1] / 255.0f,
                          (float)gc.u8[2] / 255.0f);
            }
        }

        /* Model-flag particle trails (Q1 rockets, grenades, gibs, wizard/knight/vore tracers,
         * Enforcer lasers, plus all 11 Hexen II / HexenWorld elemental H2_MF_* trails) */
        int mflags = Q1_ModelMeta_Flags(mname);
        const bool is_q1_laser = (!is_h2 && Q_stristr(mname, "laser.mdl") != NULL);
        const uint32_t h2_trail_mask = is_h2 ? (H2_MF_FIREBALL | H2_MF_ICE | H2_MF_SPIT | H2_MF_SPELL |
                                                H2_MF_VORP_MISSILE | H2_MF_SET_STAFF | H2_MF_MAGICMISSILE |
                                                H2_MF_BONESHARD | H2_MF_SCARAB | H2_MF_ACIDBALL | H2_MF_BLOODSHOT) : 0u;
        if ((mflags & (Q1_MF_ROCKET | Q1_MF_GRENADE | Q1_MF_GIB | Q1_MF_TRACER |
                       Q1_MF_ZOMGIB | Q1_MF_TRACER2 | Q1_MF_TRACER3)) ||
            ((uint32_t)mflags & h2_trail_mask) || is_q1_laser) {
            if (ent->trail_valid && VectorDistance(ent->trail_origin, ent->origin) < 256.0f &&
                VectorDistance(ent->trail_origin, ent->origin) > 1.0f) {
                if (is_q1_laser) {
                    if (efx_on) {
                        static const float lcol[3] = { 1.0f, 0.85f, 0.22f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_BLASTER, 232, 1.0f, lcol);
                        CL_EnhancedFX_UpdateEntityEmitter(i, ent->origin, CL_FX_EMITTER_BLASTER_GLOW, lcol);
                    }
                } else if (mflags & Q1_MF_GIB) {
                    if (efx_on) {
                        if (R_EnhancedFX_GoreEnabled()) {
                            CL_EnhancedFX_NoteGibEvent(i, ent->origin, false);
                            CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_GIB, 0, 1.0f, NULL);
                        }
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 2);
                    }
                } else if (mflags & Q1_MF_ZOMGIB) {
                    if (efx_on) {
                        if (R_EnhancedFX_GoreEnabled()) {
                            CL_EnhancedFX_NoteGibEvent(i, ent->origin, false);
                            CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_GIB, 0, 0.7f, NULL);
                        }
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 4);
                    }
                } else if (mflags & Q1_MF_TRACER) {
                    if (efx_on) {
                        static const float wiz_rgb[3] = { 0.45f, 0.95f, 0.28f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, 52, 1.0f, wiz_rgb);
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 3);
                    }
                } else if (mflags & Q1_MF_TRACER2) {
                    if (efx_on) {
                        static const float hk_rgb[3] = { 1.0f, 0.58f, 0.14f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_FIREBALL, 232, 0.85f, hk_rgb);
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 5);
                    }
                } else if (mflags & Q1_MF_ROCKET) {
                    if (efx_on) {
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_ROCKET, 0, 1.0f, NULL);
                        CL_EnhancedFX_UpdateEntityEmitter(i, ent->origin, CL_FX_EMITTER_ROCKET_GLOW, NULL);
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 0);
                    }
                    q1_dlight_t *dl = Q1_CL_AllocDlight(i);
                    if (dl) {
                        VectorCopy(ent->origin, dl->origin);
                        dl->radius = 200.0f;
                        dl->die = q1_cl.time + 0.05;
                        VectorSet(dl->color, 1.0f, 0.65f, 0.25f);
                    }
                } else if (mflags & Q1_MF_GRENADE) {
                    if (efx_on) {
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_GRENADE, 0, 1.0f, NULL);
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 1);
                    }
                } else if (mflags & Q1_MF_TRACER3) {
                    if (efx_on) {
                        static const float vore_rgb[3] = { 0.72f, 0.28f, 1.0f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, 140, 1.0f, vore_rgb);
                    } else {
                        Q1_CL_RocketTrail(ent->trail_origin, ent->origin, 6);
                    }
                } else if (is_h2 && efx_on) {
                    if (mflags & H2_MF_FIREBALL) {
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_FIREBALL, 0, 1.0f, NULL);
                        CL_EnhancedFX_UpdateEntityEmitter(i, ent->origin, CL_FX_EMITTER_ROCKET_GLOW, NULL);
                    } else if (mflags & H2_MF_ICE) {
                        static const float ice_rgb[3] = { 0.45f, 0.85f, 1.0f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, CL_FX_PACK_RGB(115, 220, 255), 1.0f, ice_rgb);
                    } else if (mflags & (H2_MF_ACIDBALL | H2_MF_SPIT)) {
                        static const float acid_rgb[3] = { 0.28f, 0.96f, 0.24f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, CL_FX_PACK_RGB(70, 245, 60), 0.9f, acid_rgb);
                    } else if (mflags & H2_MF_BLOODSHOT) {
                        if (R_EnhancedFX_GoreEnabled())
                            CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_GIB, 0, 0.85f, NULL);
                    } else if (mflags & H2_MF_BONESHARD) {
                        static const float bone_rgb[3] = { 0.92f, 0.88f, 0.74f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, CL_FX_PACK_RGB(235, 225, 190), 0.75f, bone_rgb);
                    } else if (mflags & (H2_MF_VORP_MISSILE | H2_MF_MAGICMISSILE | H2_MF_SPELL)) {
                        static const float arcane_rgb[3] = { 0.42f, 0.65f, 1.0f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, CL_FX_PACK_RGB(110, 165, 255), 1.0f, arcane_rgb);
                    } else if (mflags & (H2_MF_SET_STAFF | H2_MF_SCARAB)) {
                        static const float gold_rgb[3] = { 1.0f, 0.78f, 0.24f };
                        CL_EnhancedFX_UpdateEntityTrail(i, ent->trail_origin, ent->origin, CL_FX_TRAIL_MAGIC, CL_FX_PACK_RGB(255, 200, 60), 0.95f, gold_rgb);
                    }
                }
            }
            VectorCopy(ent->origin, ent->trail_origin);
            ent->trail_valid = true;
        }
    }
    if (R_EnhancedFX_IsEnabled()) {
        CL_LiquidSplash_FinishFrame((int)(q1_cl.mtime[0] * 100.0), (float)q1_cl.time);
    }
}

static void Q1_CL_UpdateParticlesAndEffects(double dt)
{
    static const int ramp1[8] = { 0x6f, 0x6d, 0x6b, 0x69, 0x67, 0x65, 0x63, 0x61 };
    static const int ramp2[8] = { 0x6f, 0x6e, 0x6d, 0x6c, 0x6b, 0x6a, 0x68, 0x66 };
    static const int ramp3[8] = { 0x6d, 0x6b, 6, 5, 4, 3, 2, 1 };

    float fdt = (float)dt;
    float time1 = fdt * 5.0f;
    float time2 = fdt * 10.0f;
    float time3 = fdt * 15.0f;
    float grav = fdt * 800.0f * 0.05f;
    float dvel = 4.0f * fdt;

    if (!q1_cl.particles || q1_cl.particles_cap <= 0) {
        return;
    }
    for (int i = 0; i < q1_cl.particles_cap; i++) {
        q1_particle_t *p = &q1_cl.particles[i];
        if (!p->active) continue;
        if (p->die < q1_cl.time) {
            p->active = false;
            continue;
        }

        VectorMA(p->org, fdt, p->vel, p->org);
        switch (p->type) {
        case Q1_PT_STATIC:
            break;
        case Q1_PT_FIRE:
            p->ramp += time1;
            if (p->ramp >= 6.0f) p->die = -1.0;
            else p->color = (float)ramp3[(int)p->ramp];
            p->vel[2] += grav;
            break;
        case Q1_PT_EXPLODE:
            p->ramp += time2;
            if (p->ramp >= 8.0f) p->die = -1.0;
            else p->color = (float)ramp1[(int)p->ramp];
            for (int j = 0; j < 3; j++) p->vel[j] += p->vel[j] * dvel;
            p->vel[2] -= grav;
            break;
        case Q1_PT_EXPLODE2:
            p->ramp += time3;
            if (p->ramp >= 8.0f) p->die = -1.0;
            else p->color = (float)ramp2[(int)p->ramp];
            for (int j = 0; j < 3; j++) p->vel[j] -= p->vel[j] * fdt;
            p->vel[2] -= grav;
            break;
        case Q1_PT_BLOB:
            for (int j = 0; j < 3; j++) p->vel[j] += p->vel[j] * dvel;
            p->vel[2] -= grav;
            break;
        case Q1_PT_BLOB2:
            for (int j = 0; j < 2; j++) p->vel[j] -= p->vel[j] * dvel;
            p->vel[2] -= grav;
            break;
        case Q1_PT_GRAV:
            p->vel[2] -= grav * 4.0f;
            break;
        case Q1_PT_SLOWGRAV:
            p->vel[2] -= grav;
            break;
        }
    }

    for (int i = 0; i < Q1_MAX_DLIGHTS; i++) {
        q1_dlight_t *dl = &q1_cl.dlights[i];
        if (dl->die < q1_cl.time || dl->radius <= 0.0f) continue;
        dl->radius -= fdt * dl->decay;
        if (dl->radius < 0.0f) dl->radius = 0.0f;
    }

    if (q1_cl.centertime_off > 0.0) {
        q1_cl.centertime_off -= dt;
        if (q1_cl.centertime_off < 0.0) q1_cl.centertime_off = 0.0;
    }

    /* Update cshifts in floating-point so high frame rates (>150 FPS) never truncate decay to zero */
    q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent -= fdt * 150.0f;
    if (q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent < 0.0f) q1_cl.cshifts[Q1_CSHIFT_DAMAGE].percent = 0.0f;
    q1_cl.cshifts[Q1_CSHIFT_BONUS].percent -= fdt * 100.0f;
    if (q1_cl.cshifts[Q1_CSHIFT_BONUS].percent < 0.0f) q1_cl.cshifts[Q1_CSHIFT_BONUS].percent = 0.0f;

    if (q1_cl.v_dmg_time > 0.0f) {
        q1_cl.v_dmg_time -= fdt;
        if (q1_cl.v_dmg_time < 0.0f) q1_cl.v_dmg_time = 0.0f;
    }

    /* Powerup cshifts (Quake 1 IT_* bitmask only — Hexen II uses different item bits) */
    if (!Com_GameIsHexen2Family() && (q1_cl.items & Q1_IT_QUAD)) {
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[0] = 0;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[1] = 0;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[2] = 255;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].percent = 30;
    } else if (!Com_GameIsHexen2Family() && (q1_cl.items & Q1_IT_SUIT)) {
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[0] = 0;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[1] = 255;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[2] = 0;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].percent = 20;
    } else if (!Com_GameIsHexen2Family() && (q1_cl.items & Q1_IT_INVISIBILITY)) {
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[0] = 100;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[1] = 100;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[2] = 100;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].percent = 100;
    } else if (!Com_GameIsHexen2Family() && (q1_cl.items & Q1_IT_INVULNERABILITY)) {
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[0] = 255;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[1] = 255;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].destcolor[2] = 0;
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].percent = 30;
    } else {
        q1_cl.cshifts[Q1_CSHIFT_POWERUP].percent = 0;
    }

    /* Update static ambient sounds periodically when player is within audible range */
    for (int i = 0; i < q1_cl.num_static_sounds && q1_cl.static_sounds; i++) {
        q1_static_sound_t *ss = &q1_cl.static_sounds[i];
        if (!ss->sfx) continue;
        if (q1_cl.time >= ss->next_time) {
            float dist = VectorDistance(ss->origin, q1_cl.refdef_vieworg);
            if (dist < 1024.0f) {
                S_StartSound(ss->origin, -(i + 2), 0, ss->sfx, ss->vol, ss->atten, 0.0f);
            }
            ss->next_time = q1_cl.time + 2.5;
        }
    }

    /* Update BSP leaf ambient sounds (water, wind/sky, slime, lava) */
    if (q1_cl.worldmodel && q1_cl.worldmodel->nodes && q1_cl.worldmodel->q1_data &&
        q1_cl.worldmodel->q1_data->leaf_ambients) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, q1_cl.refdef_vieworg);
        int lidx = leaf ? (int)(leaf - q1_cl.worldmodel->leafs) : -1;
        float amb_level = q1_ambient_level ? Q_clipf(q1_ambient_level->value, 0.0f, 1.0f) : 0.3f;
        float amb_fade  = q1_ambient_fade  ? max(q1_ambient_fade->value, 1.0f) : 100.0f;
        float max_delta = (float)dt * (amb_fade / 255.0f);

        for (int i = 0; i < Q1_NUM_AMBIENTS; i++) {
            float target = 0.0f;
            if (lidx >= 0 && lidx < q1_cl.worldmodel->numleafs) {
                target = ((float)q1_cl.worldmodel->q1_data->leaf_ambients[lidx][i] / 255.0f) * amb_level;
            }
            if (q1_cl.ambient_vol[i] < target) {
                q1_cl.ambient_vol[i] = min(q1_cl.ambient_vol[i] + max_delta, target);
            } else if (q1_cl.ambient_vol[i] > target) {
                q1_cl.ambient_vol[i] = max(q1_cl.ambient_vol[i] - max_delta, target);
            }
            if (q1_cl.ambient_vol[i] > 0.02f && q1_cl.ambient_sfx[i] &&
                q1_cl.time >= q1_cl.ambient_next_time[i]) {
                S_StartSound(q1_cl.refdef_vieworg, -(Q1_MAX_STATIC_SOUNDS + 16 + i),
                             0, q1_cl.ambient_sfx[i], q1_cl.ambient_vol[i], 0.0f, 0.0f);
                q1_cl.ambient_next_time[i] = q1_cl.time + 1.8;
            }
        }
    }
}

static void Q1_CL_CalcViewValues(double dt)
{
    q1_cl_entity_t *ent = (q1_cl.viewentity >= 0 && q1_cl.viewentity < q1_cl.entities_cap)
                              ? &q1_cl.entities[q1_cl.viewentity]
                              : ((q1_cl.entities_cap > 1) ? &q1_cl.entities[1] : NULL);

    if (ent) {
        VectorCopy(ent->origin, q1_cl.refdef_vieworg);
    } else {
        VectorClear(q1_cl.refdef_vieworg);
    }
    VectorCopy(q1_cl.viewangles, q1_cl.refdef_viewangles);

    if (!q1_cl.intermission) {
        static cvar_t *bobskip_cv = NULL;
        if (!bobskip_cv) bobskip_cv = Cvar_FindVar("bobskip");
        const bool skip_bob = (bobskip_cv && bobskip_cv->integer != 0);

        /* Classic NetQuake oldz stair-step vertical camera smoothing */
        float stair_delta = Q1_SmoothStairZ(q1_cl.refdef_vieworg[2], q1_cl.onground, dt,
                                            &q1_cl.oldz, &q1_cl.oldz_valid);
        q1_cl.refdef_vieworg[2] += stair_delta;

        /* Continuous vanilla V_CalcBob() (no onground jump/land snap) with bobskip parity */
        float bob_cvar = q1_cl_bob ? q1_cl_bob->value : 0.02f;
        float bobcycle = q1_cl_bobcycle ? q1_cl_bobcycle->value : 0.6f;
        float bobup = q1_cl_bobup ? q1_cl_bobup->value : 0.5f;
        float bob = Q1_CalcViewBob(q1_cl.time, q1_cl.velocity,
                                   bob_cvar, bobcycle, bobup,
                                   q1_cl.stats[Q1_STAT_HEALTH] > 0, skip_bob);
        q1_cl.bob = bob;

        q1_cl.refdef_vieworg[2] += q1_cl.viewheight + bob;

        /* Strafe roll (suppressed when bobskip is active) */
        vec3_t fwd, right, up;
        AngleVectors(q1_cl.viewangles, fwd, right, up);
        if (!skip_bob) {
            float side = DotProduct(q1_cl.velocity, right);
            float sign = side < 0.0f ? -1.0f : 1.0f;
            side = fabsf(side);
            float rollspeed = q1_cl_rollspeed ? q1_cl_rollspeed->value : 200.0f;
            float rollangle = q1_cl_rollangle ? q1_cl_rollangle->value : 2.0f;
            if (rollspeed > 0.0f) {
                float roll = (side < rollspeed) ? (side * rollangle / rollspeed) : rollangle;
                q1_cl.refdef_viewangles[ROLL] += roll * sign;
            }

            /* Damage kick (scaled by REND-08 cl_viewShake 0..1) */
            float kicktime = (q1_v_kicktime && q1_v_kicktime->value > 0.01f) ? q1_v_kicktime->value : 0.5f;
            if (q1_cl.v_dmg_time > 0.0f) {
                static cvar_t *vs = NULL;
                if (!vs) vs = Cvar_FindVar("cl_viewShake");
                const float shake_scale = vs ? Q_clipf(vs->value, 0.0f, 1.0f) : 1.0f;
                float frac = (q1_cl.v_dmg_time / kicktime) * shake_scale;
                q1_cl.refdef_viewangles[ROLL] += frac * q1_cl.v_dmg_roll;
                q1_cl.refdef_viewangles[PITCH] += frac * q1_cl.v_dmg_pitch;
            }
        }

        /* Punchangle (weapon recoil / death tilt) */
        VectorAdd(q1_cl.refdef_viewangles, q1_cl.punchangle, q1_cl.refdef_viewangles);

        /* Death roll */
        if (q1_cl.stats[Q1_STAT_HEALTH] <= 0) {
            q1_cl.refdef_viewangles[ROLL] = 80.0f;
        }

        /* Optional third-person chasecam with BSP wall tracing and smoothing (#72) */
        if (q1_chase_active && q1_chase_active->integer) {
            vec3_t eye_org;
            VectorCopy(q1_cl.refdef_vieworg, eye_org);
            float back = q1_chase_back ? q1_chase_back->value : 100.0f;
            float cup = q1_chase_up ? q1_chase_up->value : 16.0f;
            float cright = q1_chase_right ? q1_chase_right->value : 0.0f;
            float csmooth = q1_chase_smooth ? q1_chase_smooth->value : 1.0f;
            Q1_CL_UpdateChaseCam(q1_cl.worldmodel, eye_org, q1_cl.refdef_viewangles,
                                 back, cup, cright, csmooth, dt,
                                 q1_cl.chase_pos, &q1_cl.chase_pos_valid,
                                 q1_cl.refdef_vieworg);
        } else {
            q1_cl.chase_pos_valid = false;
        }
    } else {
        /* Intermission camera */
        q1_cl.refdef_viewangles[0] += sinf((float)q1_cl.time * 1.0f) * 0.5f;
        q1_cl.refdef_viewangles[1] += sinf((float)q1_cl.time * 1.5f) * 1.0f;
    }

    /* Set underwater contents cshift & spatial audio EFX underwater flag */
    int contents = Q1_CONTENTS_EMPTY;
    if (q1_cl.worldmodel && q1_cl.worldmodel->q1_data) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, q1_cl.refdef_vieworg);
        if (leaf) {
            int idx = (int)(leaf - q1_cl.worldmodel->leafs);
            if (idx >= 0 && idx < q1_cl.worldmodel->numleafs) {
                contents = q1_cl.worldmodel->q1_data->leaf_contents[idx];
            }
        }
    }

    q1_viewer_underwater = (contents == Q1_CONTENTS_WATER ||
                            contents == Q1_CONTENTS_SLIME ||
                            contents == Q1_CONTENTS_LAVA);
    CL_Q1_SetUnderwater(q1_viewer_underwater);

    if (contents == Q1_CONTENTS_WATER) {
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[0] = 130;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[1] = 80;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[2] = 50;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].percent = 128;
    } else if (contents == Q1_CONTENTS_SLIME) {
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[0] = 0;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[1] = 25;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[2] = 5;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].percent = 150;
    } else if (contents == Q1_CONTENTS_LAVA) {
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[0] = 255;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[1] = 80;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].destcolor[2] = 0;
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].percent = 150;
    } else {
        q1_cl.cshifts[Q1_CSHIFT_CONTENTS].percent = 0;
    }

    /* Composite RGBA blend */
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    for (int i = 0; i < Q1_NUM_CSHIFTS; i++) {
        float pct = (float)q1_cl.cshifts[i].percent;
        if (i == Q1_CSHIFT_CONTENTS && q1_v_contentblend) pct *= q1_v_contentblend->value;
        if (i == Q1_CSHIFT_DAMAGE && q1_v_damagecshift) pct *= q1_v_damagecshift->value;
        float a2 = pct / 255.0f;
        if (a2 <= 0.0f) continue;
        if (a2 > 0.75f) a2 = 0.75f;
        a = a + a2 * (1.0f - a);
        float frac = a2 / a;
        r = r * (1.0f - frac) + ((float)q1_cl.cshifts[i].destcolor[0] / 255.0f) * frac;
        g = g * (1.0f - frac) + ((float)q1_cl.cshifts[i].destcolor[1] / 255.0f) * frac;
        b = b * (1.0f - frac) + ((float)q1_cl.cshifts[i].destcolor[2] / 255.0f) * frac;
    }
    q1_cl.blend[0] = r;
    q1_cl.blend[1] = g;
    q1_cl.blend[2] = b;
    q1_cl.blend[3] = Q_clipf(a, 0.0f, 0.85f);

    /* Update spatial audio listener */
    VectorCopy(q1_cl.refdef_vieworg, listener_origin);
    AngleVectors(q1_cl.refdef_viewangles, listener_forward, listener_right, listener_up);
    CL_Q1_SyncState(Q1_CL_IsActive(), q1_cls.demoplayback,
                    (q1_cl.viewentity > 0) ? (q1_cl.viewentity - 1) : 0);
}

static void Q1_CL_SendMove(void)
{
    if (q1_cls.state != Q1_CA_CONNECTED || q1_cls.demoplayback || !q1_cls.netcon) return;

    if (q1_cls.signon == Q1_SIGNONS) {
        vec3_t angles;
        float fwd = 0.0f, side = 0.0f, up = 0.0f;
        int buttons = 0, impulse = 0;

        CL_Q1_SampleInput(angles, &fwd, &side, &up, &buttons, &impulse);
        VectorCopy(angles, q1_cl.viewangles);

        byte buf[128];
        sizebuf_t msg;
        SZ_InitWrite(&msg, buf, sizeof(buf));
        SZ_WriteByte(&msg, Q1_CLC_MOVE);
        Q1_MSG_WriteFloat(&msg, (float)q1_cl.mtime[0]);

        const bool is_h2_proto = (q1_cl.protocol == H2_PROTOCOL_RAVEN_111 ||
                                  q1_cl.protocol == H2_PROTOCOL_RAVEN_112);
        for (int i = 0; i < 3; i++) {
            if (q1_cl.protocol == Q1_PROTOCOL_NETQUAKE || is_h2_proto) {
                Q1_MSG_WriteAngle(&msg, angles[i], q1_cl.protocol_flags);
            } else {
                Q1_MSG_WriteAngle16(&msg, angles[i], q1_cl.protocol_flags);
            }
        }

        SZ_WriteShort(&msg, (int)Q_clipf(fwd, -32000.0f, 32000.0f));
        SZ_WriteShort(&msg, (int)Q_clipf(side, -32000.0f, 32000.0f));
        SZ_WriteShort(&msg, (int)Q_clipf(up, -32000.0f, 32000.0f));
        SZ_WriteByte(&msg, buttons & 0xff);
        SZ_WriteByte(&msg, impulse & 0xff);
        if (is_h2_proto) {
            SZ_WriteByte(&msg, 128); /* light_level */
        }

        if (Q1_NET_SendUnreliableMessage(q1_cls.netcon, &msg) == -1) {
            Com_Printf("Q1_CL_SendMove: lost server connection\n");
            Q1_CL_Disconnect();
            return;
        }
        q1_cl.movemessages++;
    }

    if (q1_cls.message.cursize > 0 && Q1_NET_CanSendMessage(q1_cls.netcon)) {
        if (Q1_NET_SendMessage(q1_cls.netcon, &q1_cls.message) == -1) {
            Com_Printf("Q1_CL_SendMove: lost server connection\n");
            Q1_CL_Disconnect();
            return;
        }
        SZ_Clear(&q1_cls.message);
    }
}

/* =========================================================================
 * Scene submission (OpenGL + Vulkan parity via R_RenderFrame)
 * ========================================================================= */

/* Dynamically growing client render-entity submission pool so mega-maps
 * (e.g. Arcane Dimensions ad_fbg / ad_sepulcher) never truncate past 2048 (#110). */
#define Q1_MAX_RENDER_ENTITIES 16384

static entity_t   *q1_render_ents;
static int         q1_render_ents_cap;
static particle_t *q1_render_parts;
static int         q1_render_parts_cap;

static particle_t *Q1_AllocRenderParticleSlot(int *out_count, int max_parts)
{
    if (*out_count >= max_parts) {
        return NULL;
    }
    if (*out_count >= q1_render_parts_cap) {
        int new_cap = Q1_CL_NextParticlePoolCap(q1_render_parts_cap, *out_count + 1, max_parts);
        if (new_cap <= *out_count) {
            return NULL;
        }
        particle_t *grown = Z_Realloc(q1_render_parts, (size_t)new_cap * sizeof(particle_t));
        if (!grown) {
            return NULL;
        }
        q1_render_parts = grown;
        q1_render_parts_cap = new_cap;
    }
    return &q1_render_parts[(*out_count)++];
}

static entity_t *Q1_AllocRenderEntitySlot(int *out_count, int max_ents)
{
    if (*out_count >= max_ents) {
        return NULL;
    }
    if (*out_count >= q1_render_ents_cap) {
        int new_cap = (q1_render_ents_cap > 0) ? (q1_render_ents_cap * 2) : MAX_ENTITIES;
        if (new_cap > max_ents) {
            new_cap = max_ents;
        }
        if (new_cap <= *out_count) {
            return NULL;
        }
        entity_t *grown = Z_Realloc(q1_render_ents, (size_t)new_cap * sizeof(entity_t));
        if (!grown) {
            return NULL;
        }
        q1_render_ents = grown;
        q1_render_ents_cap = new_cap;
    }
    return &q1_render_ents[(*out_count)++];
}

typedef struct {
    bool                        active;
    r_player_vis_settings_t     settings;
    r_player_vis_game_mode_t    mode;
    bool                        spectating;
    bool                        free_flight;
    int                         ref_entity;
    uint8_t                     ref_team;
    char                        ref_team_str[16];
} q1_player_vis_frame_t;

static uint8_t Q1_PlayerVis_SlotTeam(int slot, const char *ref_team_str)
{
    if (Com_GameIsQW()) {
        const qw_player_info_t *pi = QW_CL_GetPlayerInfo(slot);
        if (!pi || !pi->team[0])
            return 0u;
        if (!Q_strcasecmp(pi->team, "red"))
            return 1u;
        if (!Q_strcasecmp(pi->team, "blue"))
            return 2u;
        if (!Q_strcasecmp(pi->team, "green"))
            return 3u;
        if (!Q_strcasecmp(pi->team, "yellow"))
            return 4u;
        if (ref_team_str && ref_team_str[0] && !Q_strcasecmp(pi->team, ref_team_str))
            return 1u;
        return 2u;
    }
    if (Com_GameIsHexenWorld()) {
        const hw_player_info_t *pi = HW_CL_GetPlayerInfo(slot);
        if (!pi)
            return 0u;
        if (pi->siege_team == 1 || pi->siege_team == 2)
            return (uint8_t)pi->siege_team;
        if (!pi->team[0])
            return 0u;
        if (!Q_strcasecmp(pi->team, "red"))
            return 1u;
        if (!Q_strcasecmp(pi->team, "blue"))
            return 2u;
        if (ref_team_str && ref_team_str[0] && !Q_strcasecmp(pi->team, ref_team_str))
            return 1u;
        return 2u;
    }
    return 0u;
}

static void Q1_PlayerVis_BeginFrame(q1_player_vis_frame_t *pv)
{
    memset(pv, 0, sizeof(*pv));
    R_PlayerVis_ReadSettings(&pv->settings);
    if (q1_cl.maxclients <= 1 || !R_PlayerVis_SettingsActive(&pv->settings))
        return;

    pv->active = true;
    pv->mode = (q1_cl.gametype == Q1_GAME_COOP) ? R_PLAYERVIS_MODE_COOP : R_PLAYERVIS_MODE_FFA;

    if (Com_GameIsQW()) {
        const char *coop_s = QW_CL_GetServerInfoValue("coop");
        const char *tp_s = QW_CL_GetServerInfoValue("teamplay");
        if (coop_s && atoi(coop_s) > 0)
            pv->mode = R_PLAYERVIS_MODE_COOP;
        else if (tp_s && atoi(tp_s) > 0)
            pv->mode = R_PLAYERVIS_MODE_TDM;
        pv->spectating = QW_CL_IsSpectator();
        const int track = pv->spectating ? QW_CL_GetSpectatorTrack() : 0;
        pv->ref_entity = pv->spectating ? (track > 0 ? track : 0) : q1_cl.viewentity;
        pv->free_flight = pv->spectating && pv->ref_entity <= 0;
        if (pv->ref_entity >= 1 && pv->ref_entity <= q1_cl.maxclients) {
            const qw_player_info_t *ref_pi = QW_CL_GetPlayerInfo(pv->ref_entity - 1);
            if (ref_pi && ref_pi->team[0]) {
                Q_strlcpy(pv->ref_team_str, ref_pi->team, sizeof(pv->ref_team_str));
                pv->ref_team = Q1_PlayerVis_SlotTeam(pv->ref_entity - 1, pv->ref_team_str);
            }
        }
    } else if (Com_GameIsHexenWorld()) {
        const char *coop_s = HW_CL_GetServerInfoValue("coop");
        const char *tp_s = HW_CL_GetServerInfoValue("teamplay");
        const hw_siege_state_t *siege = HW_CL_GetSiegeState();
        if (coop_s && atoi(coop_s) > 0)
            pv->mode = R_PLAYERVIS_MODE_COOP;
        else if ((tp_s && atoi(tp_s) > 0) || (siege && siege->active))
            pv->mode = R_PLAYERVIS_MODE_TDM;
        pv->spectating = HW_CL_IsSpectator();
        const int track = pv->spectating ? HW_CL_GetSpectatorTrack() : 0;
        pv->ref_entity = pv->spectating ? (track > 0 ? track : 0) : q1_cl.viewentity;
        pv->free_flight = pv->spectating && pv->ref_entity <= 0;
        if (pv->ref_entity >= 1 && pv->ref_entity <= q1_cl.maxclients) {
            const hw_player_info_t *ref_pi = HW_CL_GetPlayerInfo(pv->ref_entity - 1);
            if (ref_pi) {
                if (ref_pi->team[0])
                    Q_strlcpy(pv->ref_team_str, ref_pi->team, sizeof(pv->ref_team_str));
                pv->ref_team = Q1_PlayerVis_SlotTeam(pv->ref_entity - 1, pv->ref_team_str);
            }
        }
    } else {
        pv->ref_entity = q1_cl.viewentity;
    }
}

void Q1_CL_ClearSimpleIconCache(void)
{
    memset(q1_cl.model_simple_icon, 0, sizeof(q1_cl.model_simple_icon));
    memset(q1_cl.model_simple_icon_state, 0, sizeof(q1_cl.model_simple_icon_state));
    memset(q1_cl.model_simple_base_size, 0, sizeof(q1_cl.model_simple_base_size));
    memset(q1_cl.model_simple_offset, 0, sizeof(q1_cl.model_simple_offset));
    memset(q1_cl.model_simple_tex_size, 0, sizeof(q1_cl.model_simple_tex_size));
    memset(q1_cl.armor_simple_icon, 0, sizeof(q1_cl.armor_simple_icon));
    memset(q1_cl.armor_simple_icon_state, 0, sizeof(q1_cl.armor_simple_icon_state));
    memset(q1_cl.armor_simple_base_size, 0, sizeof(q1_cl.armor_simple_base_size));
    memset(q1_cl.armor_simple_tex_size, 0, sizeof(q1_cl.armor_simple_tex_size));
}

static bool Q1_CL_IsArmorModelPath(const char *mname)
{
    if (!mname || Q_strncasecmp(mname, "progs/", 6) != 0)
        return false;
    const char *base = mname + 6;
    return Q_strncasecmp(base, "armor.", 6) == 0 || Q_strcasecmp(base, "armor") == 0;
}

static void Q1_AddRenderEntity(int *out_count, int max_ents,
                               const q1_cl_entity_t *src, int ent_id, bool is_static,
                               const q1_player_vis_frame_t *pv)
{
    if (*out_count >= max_ents) return;
    if (src->modelindex <= 1 || src->modelindex >= Q1_MAX_MODELS) return;

    qhandle_t model = q1_cl.model_precache[src->modelindex];
    if (!model) return;

    const char *mname = q1_cl.model_names[src->modelindex];
    bool is_bmodel = (mname[0] == '*');

    entity_t *re = Q1_AllocRenderEntitySlot(out_count, max_ents);
    if (!re) return;
    memset(re, 0, sizeof(*re));
    re->model = model;
    re->id = ent_id;
    VectorCopy(src->origin, re->origin);
    VectorCopy(src->origin, re->oldorigin);
    VectorCopy(src->angles, re->angles);
    /* Entity scale (RMQ U_SCALE / B_SCALE: 16 == 1.0f) */
    float ent_scale = (src->scale && src->scale != Q1_ENTSCALE_DEFAULT)
                          ? ((float)src->scale / 16.0f)
                          : 1.0f;
    VectorSet(re->scale, ent_scale, ent_scale, ent_scale);
    re->rgba = COLOR_WHITE;
    re->alpha = 1.0f;

    /* Q1 MDL alias models negate pitch vs Q2 AnglesToAxis */
    if (!is_bmodel) {
        re->angles[PITCH] = -re->angles[PITCH];
    }

    /* Rotating pickup items (Q1_MF_ROTATE) and Hexen II face-view billboarding */
    int mflags = Q1_ModelMeta_Flags(mname);
    if (mflags & Q1_MF_ROTATE) {
        re->angles[YAW] = fmodf((float)(q1_cl.time * 100.0), 360.0f);
    }
    if (Com_GameIsHexen2Family() && (mflags & H2_MF_FACE_VIEW)) {
        re->angles[PITCH] = -q1_cl.refdef_viewangles[PITCH];
        re->angles[YAW]   = q1_cl.refdef_viewangles[YAW] + 180.0f;
        re->angles[ROLL]  = 0.0f;
    }

    /* Resolve MDL/SPR frame & skin groups */
    int resolved_frame = Q1_ModelMeta_ResolveFrame(mname, src->frame, (float)q1_cl.time);
    int resolved_old   = Q1_ModelMeta_ResolveFrame(mname, src->oldframe, (float)q1_cl.time);
    re->frame = (unsigned)max(resolved_frame, 0);
    re->oldframe = (unsigned)max(resolved_old, 0);
    re->skinnum = Q1_ModelMeta_ResolveSkin(mname, src->skinnum, (float)q1_cl.time);

    if (!is_static && !is_bmodel &&
        (!q1_r_lerpmodels || q1_r_lerpmodels->integer) &&
        re->frame != re->oldframe && src->frame_interval > 0.0f) {
        float t = (float)((q1_cl.time - src->frame_start_time) / src->frame_interval);
        re->backlerp = Q_clipf(1.0f - t, 0.0f, 1.0f);
    } else {
        re->oldframe = re->frame;
        re->backlerp = 0.0f;
    }

    /* Player shirt/pants color translation for player.mdl, h_player.mdl, custom models,
     * non-zero skins, and multi-mesh MD5 models (#57, #71) */
    if (!is_bmodel && src->colormap >= 1 && src->colormap <= q1_cl.maxclients) {
        Q1_CL_ApplyPlayerSkins(re, src->colormap - 1, mname, re->skinnum);
    }

    /* Alpha translucency (FitzQuake/RMQ U_ALPHA or Hexen II DRF_TRANSLUCENT / MLS_*) */
    if (Com_GameIsHexen2Family()) {
        if (src->effects & H2_EF_NODRAW) {
            (*out_count)--;
            return;
        }
        if (src->drawflags & H2_DRF_TRANSLUCENT) {
            re->flags |= RF_TRANSLUCENT;
            re->alpha = 0.6f;
        }
        int mls = src->drawflags & H2_MLS_MASK;
        if (mls == H2_MLS_FULLBRIGHT || mls == H2_MLS_TORCH || mls == H2_MLS_FIREFLICKER) {
            re->flags |= RF_FULLBRIGHT;
            if ((mls == H2_MLS_TORCH || mls == H2_MLS_FIREFLICKER) && R_EnhancedFX_IsEnabled() &&
                ((int)(q1_cl.time * 16.0) + ent_id) % 5 == 0) {
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                CL_EnhancedFX_SpawnSpecial(src->origin, up, CL_FX_SPECIAL_FLAME_STREAM, 232, 2, 0.42f, 0.0f);
            }
        } else if (mls == H2_MLS_ABSLIGHT && src->abslight > 0) {
            re->flags |= RF_FULLBRIGHT;
            byte l = src->abslight;
            re->rgba = COLOR_RGBA(l, l, l, 255);
        }
        if (src->effects & (H2_EF_BRIGHTLIGHT | H2_EF_DIMLIGHT | H2_EF_LIGHT)) {
            q1_dlight_t *dl = Q1_CL_AllocDlight(ent_id);
            if (dl) {
                VectorCopy(src->origin, dl->origin);
                dl->radius = (src->effects & H2_EF_BRIGHTLIGHT) ? 400.0f : 200.0f;
                dl->die = q1_cl.time + 0.05;
                VectorSet(dl->color, 1.0f, 0.85f, 0.55f);
            }
        }
    } else if (src->alpha != Q1_ENTALPHA_DEFAULT && src->alpha != Q1_ENTALPHA_OPAQUE) {
        re->flags |= RF_TRANSLUCENT;
        re->alpha = (src->alpha == Q1_ENTALPHA_ZERO)
                        ? 0.0f
                        : ((float)(src->alpha - 1) / 254.0f);
    }

    /* DP_EF_* render flags & DP_ENT_COLORMOD tinting (guard against Hexen II EF_LIGHT/EF_NODRAW collision!) */
    if (!Com_GameIsHexen2Family()) {
        if (src->effects & Q1_EF_FULLBRIGHT) {
            re->flags |= RF_FULLBRIGHT;
        }
        if (src->effects & Q1_EF_ADDITIVE) {
            re->flags |= RF_TRANSLUCENT | RF_TRANS_ADDITIVE;
        }
    }
    if (src->effects & Q1_EF_NOSHADOW) {
        re->flags |= RF_NOSHADOW;
    }
    if (src->effects & Q1_EF_NODEPTHTEST) {
        re->flags |= RF_DEPTHHACK;
    }
    if (src->colormod[0] || src->colormod[1] || src->colormod[2]) {
        re->rgba.u8[0] = (byte)Q_clip((int)src->colormod[0] * 2, 0, 255);
        re->rgba.u8[1] = (byte)Q_clip((int)src->colormod[1] * 2, 0, 255);
        re->rgba.u8[2] = (byte)Q_clip((int)src->colormod[2] * 2, 0, 255);
        re->rgba.u8[3] = 255;
    }

    if (pv && pv->active && !is_static && !is_bmodel &&
        ent_id >= 1 && ent_id <= q1_cl.maxclients &&
        ent_id != q1_cl.viewentity && ent_id != pv->ref_entity &&
        !(re->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL | RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) &&
        !strstr(mname, "h_player") && !strstr(mname, "eyes.mdl") && !strstr(mname, "gib")) {
        const uint8_t target_team = Q1_PlayerVis_SlotTeam(ent_id - 1, pv->ref_team_str);
        const r_player_vis_class_t pv_class = R_PlayerVis_ClassifyTarget(
            pv->mode, target_team, pv->ref_team, pv->spectating, pv->free_flight);
        r_player_vis_resolved_t resolved;
        if (R_PlayerVis_Resolve(&pv->settings, pv_class, target_team, &resolved)) {
            R_PlayerVis_ApplyToEntity(re, &resolved);
        }
    }

    /* Colored pickups, simple item icons & third-person held weapons (Q1 / Q1RE / QW) */
    if ((Com_GameIsQ1() || Com_GameIsQ1RE() || Com_GameIsQW()) && !is_static && !is_bmodel &&
        !(re->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE | RF_SHELL_MASK |
                       RF_WEAPONMODEL | RF_VIEWERMODEL))) {
        static cvar_t *cv_pickup_style;
        static cvar_t *cv_vwep_shading;
        static cvar_t *cv_pickup_strength;
        static cvar_t *cv_vwep_strength;
        static cvar_t *cv_pickup_icon_scale;
        if (!cv_pickup_style)      cv_pickup_style      = Cvar_FindVar("r_pickup_style");
        if (!cv_vwep_shading)      cv_vwep_shading      = Cvar_FindVar("r_vwep_shading");
        if (!cv_pickup_strength)   cv_pickup_strength   = Cvar_FindVar("r_pickup_shading_strength");
        if (!cv_vwep_strength)     cv_vwep_strength     = Cvar_FindVar("r_vwep_shading_strength");
        if (!cv_pickup_icon_scale) cv_pickup_icon_scale = Cvar_FindVar("r_pickup_icon_scale");

        const bool q1_is_mp = Com_GameIsQW() || (q1_cl.maxclients > 1) ||
                              (q1_cl.gametype == Q1_GAME_DEATHMATCH);
        const float pickup_strength = cv_pickup_strength
            ? Q_clipf(cv_pickup_strength->value, 0.0f, 1.0f) : 1.0f;
        const float vwep_strength = cv_vwep_strength
            ? Q_clipf(cv_vwep_strength->value, 0.0f, 1.0f) : 1.0f;
        const float icon_scale = cv_pickup_icon_scale
            ? Q_clipf(cv_pickup_icon_scale->value, 0.5f, 2.0f) : 1.0f;
        const pickup_visibility_effect_t pickup_effect = cv_pickup_style
            ? PickupVisibilityResolvePickupEffect(cv_pickup_style->integer, q1_is_mp)
            : PICKUP_VISIBILITY_EFFECT_NONE;
        const bool pickup_colored_on =
            (pickup_effect == PICKUP_VISIBILITY_EFFECT_COLORED) &&
            pickup_strength > 0.0f;
        const bool pickup_simple_on =
            (pickup_effect == PICKUP_VISIBILITY_EFFECT_SIMPLE_ICON);
        const bool vwep_on = cv_vwep_shading &&
            PickupVisibilityModeActive(cv_vwep_shading->integer, q1_is_mp) &&
            vwep_strength > 0.0f;

        const bool is_live_player_slot = (ent_id >= 1 && ent_id <= q1_cl.maxclients);

        if (pickup_simple_on && !is_live_player_slot) {
            qhandle_t icon_h = 0;
            float base_sz = 28.0f;
            int tw = 0, th = 0;
            vec3_t loc_ofs = { 0.0f, 0.0f, 18.0f };

            if (Q1_CL_IsArmorModelPath(mname)) {
                int aslot = (re->skinnum >= 2) ? 2 : (re->skinnum == 1 ? 1 : 0);
                if (q1_cl.armor_simple_icon_state[aslot] == 0) {
                    pickup_simple_icon_spec_t spec;
                    if (PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                          mname, aslot, true, &spec)) {
                        int rw = 0, rh = 0;
                        qhandle_t h = CL_ResolveSimplePickupIcon(&spec, &rw, &rh);
                        if (h) {
                            q1_cl.armor_simple_icon[aslot] = h;
                            q1_cl.armor_simple_base_size[aslot] = spec.base_size;
                            q1_cl.armor_simple_tex_size[aslot][0] = rw;
                            q1_cl.armor_simple_tex_size[aslot][1] = rh;
                            q1_cl.armor_simple_icon_state[aslot] = 1;
                        } else {
                            q1_cl.armor_simple_icon_state[aslot] = 2;
                        }
                    } else {
                        q1_cl.armor_simple_icon_state[aslot] = 2;
                    }
                }
                if (q1_cl.armor_simple_icon_state[aslot] == 1) {
                    icon_h = q1_cl.armor_simple_icon[aslot];
                    base_sz = q1_cl.armor_simple_base_size[aslot];
                    tw = q1_cl.armor_simple_tex_size[aslot][0];
                    th = q1_cl.armor_simple_tex_size[aslot][1];
                    VectorSet(loc_ofs, 0.0f, 0.0f, 19.0f);
                }
            } else {
                const int mi = src->modelindex;
                if (q1_cl.model_simple_icon_state[mi] == 0) {
                    pickup_simple_icon_spec_t spec;
                    if (PickupVisibilityGetSimpleIconSpec(PICKUP_VISIBILITY_GAME_Q1,
                                                          mname, (int)re->skinnum, true, &spec)) {
                        int rw = 0, rh = 0;
                        qhandle_t h = CL_ResolveSimplePickupIcon(&spec, &rw, &rh);
                        if (h) {
                            q1_cl.model_simple_icon[mi] = h;
                            q1_cl.model_simple_base_size[mi] = spec.base_size;
                            VectorCopy(spec.offset, q1_cl.model_simple_offset[mi]);
                            q1_cl.model_simple_tex_size[mi][0] = rw;
                            q1_cl.model_simple_tex_size[mi][1] = rh;
                            q1_cl.model_simple_icon_state[mi] = 1;
                        } else {
                            q1_cl.model_simple_icon_state[mi] = 2;
                        }
                    } else {
                        q1_cl.model_simple_icon_state[mi] = 2;
                    }
                }
                if (q1_cl.model_simple_icon_state[mi] == 1) {
                    icon_h = q1_cl.model_simple_icon[mi];
                    base_sz = q1_cl.model_simple_base_size[mi];
                    tw = q1_cl.model_simple_tex_size[mi][0];
                    th = q1_cl.model_simple_tex_size[mi][1];
                    VectorCopy(q1_cl.model_simple_offset[mi], loc_ofs);
                }
            }

            if (icon_h) {
                vec3_t world_ofs;
                if ((loc_ofs[0] != 0.0f || loc_ofs[1] != 0.0f) &&
                    (src->angles[0] != 0.0f || src->angles[1] != 0.0f || src->angles[2] != 0.0f)) {
                    vec3_t fwd, right, up;
                    AngleVectors(src->angles, fwd, right, up);
                    world_ofs[0] = fwd[0] * loc_ofs[0] - right[0] * loc_ofs[1] + up[0] * loc_ofs[2];
                    world_ofs[1] = fwd[1] * loc_ofs[0] - right[1] * loc_ofs[1] + up[1] * loc_ofs[2];
                    world_ofs[2] = fwd[2] * loc_ofs[0] - right[2] * loc_ofs[1] + up[2] * loc_ofs[2];
                } else {
                    VectorCopy(loc_ofs, world_ofs);
                }
                re->model = 0;
                re->skin = icon_h;
                re->flags = RF_SPRITE | RF_FULLBRIGHT | RF_NOSHADOW;
                re->rgba = COLOR_WHITE;
                re->alpha = 1.0f;
                VectorAdd(src->origin, world_ofs, re->origin);
                const float phase = (re->origin[0] + re->origin[1]) * 0.03f;
                re->origin[2] += sinf((float)q1_cl.time * 2.8f + phase) * 2.2f;
                VectorCopy(re->origin, re->oldorigin);
                PickupVisibilityComputeSimpleQuadSize(base_sz, tw, th, icon_scale, re->scale);
                re->scale[2] = 1.0f;
                return;
            }
        } else if (pickup_colored_on && !is_live_player_slot) {
            pickup_visibility_family_t fam = PickupVisibilityClassifyModelForGame(
                PICKUP_VISIBILITY_GAME_Q1, mname, (int)re->skinnum, true);
            uint8_t col[4];
            if (fam != PICKUP_VISIBILITY_FAMILY_NONE &&
                PickupVisibilityColorRGBA8(fam, pickup_strength, col)) {
                re->flags |= RF_ITEM_COLORIZE;
                re->rgba = COLOR_RGBA(col[0], col[1], col[2], col[3]);
            }
        }

        if (vwep_on) {
            int gun_mesh = -1, axe_mesh = -1;
            if (is_live_player_slot &&
                Q1_ModelMeta_HasWeaponSubmeshes(mname, &gun_mesh, &axe_mesh)) {
                if (Q1_ModelMeta_IsDeathFrame(mname, (int)re->frame)) {
                    if (ent_id - 1 < Q1_MAX_PLAYER_WEAPON_SLOTS) {
                        q1_cl.player_weapon_family[ent_id - 1] =
                            (uint8_t)PICKUP_VISIBILITY_FAMILY_WEAPON_SHOTGUN;
                    }
                } else {
                    const bool is_axe = (axe_mesh >= 0) &&
                        Q1_ModelMeta_IsAxeFrame(mname, (int)re->frame);
                    const bool is_playham = (axe_mesh < 0 && strstr(mname, "playham") != NULL);
                    pickup_visibility_family_t wfam = PICKUP_VISIBILITY_FAMILY_NONE;

                    if (is_axe) {
                        wfam = PICKUP_VISIBILITY_FAMILY_WEAPON_BLASTER;
                    } else if (is_playham) {
                        wfam = PICKUP_VISIBILITY_FAMILY_WEAPON_CHAINFIST;
                    } else if (ent_id == q1_cl.viewentity) {
                        if (q1_cl.viewmodel_index > 0 && q1_cl.viewmodel_index < Q1_MAX_MODELS) {
                            wfam = PickupVisibilityClassifyVwepForGame(
                                PICKUP_VISIBILITY_GAME_Q1,
                                q1_cl.model_names[q1_cl.viewmodel_index]);
                        }
                        if (wfam == PICKUP_VISIBILITY_FAMILY_NONE) {
                            wfam = PickupVisibilityClassifyQ1WeaponBits(
                                (uint32_t)q1_cl.stats[Q1_STAT_ACTIVEWEAPON]);
                        }
                    } else {
                        const char *sv_wmodel = NULL;
                        uint32_t sv_wbits = 0;
                        if (Q1_SV_GetPlayerWeaponInfo(ent_id, &sv_wmodel, &sv_wbits)) {
                            wfam = PickupVisibilityClassifyVwepForGame(
                                PICKUP_VISIBILITY_GAME_Q1, sv_wmodel);
                            if (wfam == PICKUP_VISIBILITY_FAMILY_NONE) {
                                wfam = PickupVisibilityClassifyQ1WeaponBits(sv_wbits);
                            }
                        } else if (ent_id - 1 < Q1_MAX_PLAYER_WEAPON_SLOTS) {
                            wfam = (pickup_visibility_family_t)q1_cl.player_weapon_family[ent_id - 1];
                        }
                    }

                    const int weapon_mesh = is_axe ? axe_mesh : gun_mesh;
                    uint8_t col[4];
                    if (wfam != PICKUP_VISIBILITY_FAMILY_NONE &&
                        weapon_mesh >= 0 && weapon_mesh < 16 &&
                        PickupVisibilityColorRGBA8(wfam, vwep_strength, col)) {
                        const int body_idx = (int)(re - q1_render_ents);
                        entity_t *we = Q1_AllocRenderEntitySlot(out_count, max_ents);
                        if (we) {
                            re = &q1_render_ents[body_idx];
                            *we = *re;
                            re->hidden_mesh_mask |= (uint16_t)(1u << weapon_mesh);
                            we->hidden_mesh_mask = (uint16_t)((~((uint32_t)1u << weapon_mesh)) & 0xFFFFu);
                            we->flags |= RF_ITEM_COLORIZE;
                            we->rgba = COLOR_RGBA(col[0], col[1], col[2], col[3]);
                        }
                    }
                }
            } else if (!(re->flags & RF_ITEM_COLORIZE)) {
                /* External Q1 mod VWep attachment entities (progs/w_*.mdl, progs/vw_*.mdl) */
                const char *base = COM_SkipPath(mname);
                if (Q_strncasecmp(base, "v_", 2) != 0 && Q_strcasecmp(base, "playham.mdl") != 0) {
                    pickup_visibility_family_t wfam =
                        PickupVisibilityClassifyVwepForGame(PICKUP_VISIBILITY_GAME_Q1, mname);
                    uint8_t col[4];
                    if (wfam != PICKUP_VISIBILITY_FAMILY_NONE &&
                        PickupVisibilityColorRGBA8(wfam, vwep_strength, col)) {
                        re->flags |= RF_ITEM_COLORIZE;
                        re->rgba = COLOR_RGBA(col[0], col[1], col[2], col[3]);
                    }
                }
            }
        }
    }
}

void Q1_CL_RenderScene(void)
{
    if (q1_cls.state != Q1_CA_CONNECTED || q1_cls.signon != Q1_SIGNONS || !q1_cl.worldmodel) {
        R_DrawFill32(0, 0, r_config.width, r_config.height, COLOR_BLACK);
        return;
    }

    static dlight_t     r_dlights[MAX_DLIGHTS];
    static lightstyle_t r_styles[MAX_LIGHTSTYLES];

    int num_ents = 0;
    int num_dlights = 0;
    int num_parts = 0;

    /* Evaluate Q1 lightstyles (plus extended RLIT lightstyles 64..255) */
    int style_tick = (int)(q1_cl.time * 10.0);
    for (int i = 0; i < MAX_LIGHTSTYLES; i++) {
        float val = 1.0f;
        if (i < Q1_MAX_LIGHTSTYLES && q1_cl.lightstyles[i][0]) {
            size_t len = strlen(q1_cl.lightstyles[i]);
            char ch = q1_cl.lightstyles[i][style_tick % (int)len];
            val = (float)(ch - 'a') / (float)('m' - 'a');
        }
        r_styles[i].white = val;
    }
    if (q1_cl.worldmodel && q1_cl.worldmodel->relight &&
        q1_cl.worldmodel->relight->has_lightstyles &&
        q1_cl.worldmodel->relight->lightstyles) {
        const bsp_relight_t *rl = q1_cl.worldmodel->relight;
        for (uint32_t li = 0; li < rl->num_lightstyles; li++) {
            const rlit_lightstyle_entry_t *ls = &rl->lightstyles[li];
            if (ls->style >= Q1_MAX_LIGHTSTYLES && ls->style < MAX_LIGHTSTYLES && ls->has_pattern) {
                const char *pat = ls->start_off ? "a" : ls->pattern;
                size_t len = strlen(pat);
                if (len > 0) {
                    char ch = pat[style_tick % (int)len];
                    r_styles[ls->style].white = (float)(ch - 'a') / (float)('m' - 'a');
                }
            }
        }
    }

    /* Dynamic packet entities (submitted before static props so monsters/items are never starved) */
    q1_player_vis_frame_t pv_frame;
    Q1_PlayerVis_BeginFrame(&pv_frame);
    bool thirdperson = (q1_chase_active && q1_chase_active->integer != 0);
    for (int i = 1; i < q1_cl.num_entities && i < q1_cl.entities_cap; i++) {
        q1_cl_entity_t *ent = &q1_cl.entities[i];
        if (ent->msgtime != q1_cl.mtime[0]) continue;
        if (i == q1_cl.viewentity && !thirdperson) continue;
        Q1_AddRenderEntity(&num_ents, Q1_MAX_RENDER_ENTITIES - 1, ent, i, false, &pv_frame);
    }

    /* Lightning beams (Thunderbolt, Hipnotic/MG3 Mjolnir, Shambler, Rogue Grapple) */
    for (int i = 0; i < Q1_MAX_BEAMS; i++) {
        q1_beam_t *b = &q1_cl.beams[i];
        if (!b->model || b->endtime < q1_cl.time) continue;

        vec3_t start;
        const bool is_local_beam = (b->entity == q1_cl.viewentity);
        const bool local_fp_beam = (is_local_beam && !thirdperson &&
                                    (!q1_r_drawviewmodel || q1_r_drawviewmodel->integer != 0));
        if (is_local_beam && q1_cl.viewentity > 0 && q1_cl.viewentity < q1_cl.entities_cap) {
            VectorCopy(q1_cl.entities[q1_cl.viewentity].origin, start);
            if (R_EnhancedFX_IsEnabled() && local_fp_beam) {
                Q1_CL_GetViewmodelBarrelTip(start, NULL, NULL);
            }
        } else {
            VectorCopy(b->start, start);
        }

        if (R_EnhancedFX_IsEnabled()) {
            if (b->model == q1_cl.beam_models[3] && q1_cl.beam_models[3] != q1_cl.beam_models[1]) {
                static const float grapple_rgb[3] = { 0.88f, 0.72f, 0.35f };
                CL_EnhancedFX_UpdateEnergyBeam(1000 + i, start, b->end, grapple_rgb, 4.0f, 0.9f);
            } else {
                const bool is_shambler = (b->model == q1_cl.beam_models[0]);
                static const float bolt_shambler[3] = { 0.82f, 0.65f, 1.0f };
                static const float bolt_shaft[3]    = { 0.55f, 0.86f, 1.0f };
                const float *bcol = is_shambler ? bolt_shambler : bolt_shaft;
                const int32_t mcol = is_shambler
                    ? CL_FX_PACK_RGB(208, 168, 255)
                    : CL_FX_PACK_RGB(132, 224, 255);
                const int bm_flags = local_fp_beam ? CL_FX_MUZZLE_FIRST_PERSON : CL_FX_MUZZLE_THIRD_PERSON;
                const char *vname = (is_local_beam && q1_cl.viewmodel_index > 1 && q1_cl.viewmodel_index < Q1_MAX_MODELS)
                                        ? q1_cl.model_names[q1_cl.viewmodel_index] : "";
                const bool is_mjolnir = (is_local_beam && vname[0] && Q_stristr(vname, "v_hammer") != NULL);
                const bool is_local_tbolt = (local_fp_beam && !is_mjolnir);
                CL_EnhancedFX_UpdateColoredLightningBeam(1000 + i, start, b->end, bcol);
                /* Local Thunderbolt already drives a full 3D CL_FX_MUZZLE_LIGHTNING flash via
                 * Q1_EF_MUZZLEFLASH; keep UpdateBeamMuzzle active for Mjolnir (which never sets
                 * EF_MUZZLEFLASH), Shambler, and third-person beams without double-stacking HDR. */
                if (!is_local_tbolt) {
                    const float bm_scale = is_mjolnir ? 1.05f : 0.88f;
                    CL_EnhancedFX_UpdateBeamMuzzle(1000 + i, start, b->end, mcol, bm_scale, false, bm_flags);
                }
                if ((int)(q1_cl.time * 30.0) != (int)(q1_cl.oldtime * 30.0)) {
                    vec3_t bdir;
                    VectorSubtract(start, b->end, bdir);
                    VectorNormalize(bdir);
                    CL_EnhancedFX_SpawnImpact(b->end, bdir, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(150, 225, 255), 5, 2);
                }
            }
            continue;
        }

        vec3_t dist;
        VectorSubtract(b->end, start, dist);
        float len = VectorNormalize(dist);
        float yaw = 0.0f, pitch = 0.0f;
        if (dist[1] == 0.0f && dist[0] == 0.0f) {
            pitch = (dist[2] > 0.0f) ? 90.0f : 270.0f;
        } else {
            yaw = atan2f(dist[1], dist[0]) * (180.0f / (float)M_PI);
            if (yaw < 0.0f) yaw += 360.0f;
            float fwd = sqrtf(dist[0] * dist[0] + dist[1] * dist[1]);
            pitch = atan2f(dist[2], fwd) * (180.0f / (float)M_PI);
            if (pitch < 0.0f) pitch += 360.0f;
        }

        vec3_t org;
        VectorCopy(start, org);
        while (len > 0.0f && num_ents < Q1_MAX_RENDER_ENTITIES - 1) {
            entity_t *re = Q1_AllocRenderEntitySlot(&num_ents, Q1_MAX_RENDER_ENTITIES - 1);
            if (!re) break;
            memset(re, 0, sizeof(*re));
            re->model = b->model;
            VectorCopy(org, re->origin);
            VectorCopy(org, re->oldorigin);
            re->angles[PITCH] = -pitch;
            re->angles[YAW] = yaw;
            re->angles[ROLL] = (float)(rand() % 360);
            VectorSet(re->scale, 1.0f, 1.0f, 1.0f);
            re->rgba = COLOR_WHITE;
            re->alpha = 1.0f;
            VectorMA(org, 30.0f, dist, org);
            len -= 30.0f;
        }
    }

    /* Static world entities (PVS-culled so mega-maps like ad_sepulcher stay fast on all GPUs) */
    const byte *view_pvs = NULL;
    if (q1_cl.worldmodel && q1_cl.worldmodel->nodes) {
        const mleaf_t *vleaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, q1_cl.refdef_vieworg);
        if (vleaf && vleaf->cluster >= 0) {
            view_pvs = BSP_GetPvs(q1_cl.worldmodel, vleaf->cluster);
        }
    }
    for (int i = 0; i < q1_cl.num_static_entities && q1_cl.static_entities; i++) {
        const q1_cl_entity_t *se = &q1_cl.static_entities[i];
        if (view_pvs && se->num_clusters > 0) {
            bool visible = false;
            for (int c = 0; c < se->num_clusters; c++) {
                if (Q_IsBitSet(view_pvs, se->leaf_clusters[c])) {
                    visible = true;
                    break;
                }
            }
            if (!visible) continue;
        }
        Q1_AddRenderEntity(&num_ents, Q1_MAX_RENDER_ENTITIES - 1, se, 10000 + i, true, NULL);
    }

    /* First-person viewmodel (always reserved a slot; supports hand/offsets,
     * cl_bobmodel, r_ringalpha, Q1_SU_WEAPONALPHA, and weaponskin QC field; #99) */
    {
        bool vm_ring_draw = true;
        float ring_alpha = Q1_CalcRingAlpha(!Com_GameIsHexen2Family() && (q1_cl.items & Q1_IT_INVISIBILITY) != 0,
                                            q1_r_ringalpha ? q1_r_ringalpha->value : 0.0f,
                                            &vm_ring_draw);
        if (!q1_cl.intermission && !thirdperson && vm_ring_draw &&
            (!q1_r_drawviewmodel || q1_r_drawviewmodel->integer) &&
            q1_cl.stats[Q1_STAT_HEALTH] > 0 &&
            q1_cl.viewmodel_index > 1 && q1_cl.viewmodel_index < Q1_MAX_MODELS &&
            q1_cl.model_precache[q1_cl.viewmodel_index] &&
            num_ents < Q1_MAX_RENDER_ENTITIES) {
            entity_t *vm = Q1_AllocRenderEntitySlot(&num_ents, Q1_MAX_RENDER_ENTITIES);
            if (vm) {
                memset(vm, 0, sizeof(*vm));
                vm->model = q1_cl.model_precache[q1_cl.viewmodel_index];
                vec3_t fwd, right, up;
                bool mirror_x = false;
                Q1_CL_CalcViewmodelOrigin(vm->origin, fwd, right, up, &mirror_x);
                vm->origin[2] += q1_cl.bob;
                VectorCopy(vm->origin, vm->oldorigin);
                VectorCopy(q1_cl.refdef_viewangles, vm->angles);
                VectorSet(vm->scale, 1.0f, 1.0f, 1.0f);
                vm->frame = (unsigned)max(q1_cl.viewmodel_frame, 0);
                vm->oldframe = (unsigned)max(q1_cl.viewmodel_oldframe, 0);
                vm->skinnum = max(0, q1_cl.stats[Q1_STAT_WEAPONSKIN]);
                if ((!q1_r_lerpmodels || q1_r_lerpmodels->integer) && vm->frame != vm->oldframe) {
                    double vm_interval = (q1_cl.viewmodel_frame_interval > 0.001f)
                                             ? (double)q1_cl.viewmodel_frame_interval
                                             : 0.1;
                    float t = (float)((q1_cl.time - q1_cl.viewmodel_frame_time) / vm_interval);
                    vm->backlerp = Q_clipf(1.0f - t, 0.0f, 1.0f);
                }
                vm->flags = RF_WEAPONMODEL | RF_DEPTHHACK | RF_MINLIGHT;
                vm->rgba = COLOR_WHITE;
                vm->alpha = 1.0f;
                if (q1_cl.viewmodel_alpha != Q1_ENTALPHA_DEFAULT &&
                    q1_cl.viewmodel_alpha != Q1_ENTALPHA_OPAQUE) {
                    vm->flags |= RF_TRANSLUCENT;
                    vm->alpha = (q1_cl.viewmodel_alpha == Q1_ENTALPHA_ZERO)
                                    ? 0.0f
                                    : ((float)(q1_cl.viewmodel_alpha - 1) / 254.0f);
                }
                if (ring_alpha < 1.0f) {
                    vm->flags |= RF_TRANSLUCENT;
                    vm->alpha *= ring_alpha;
                }
                if (Com_GameIsHexen2Family()) {
                    if (q1_cl.h2_view_flags & (int)H2_DRF_TRANSLUCENT) {
                        vm->flags |= RF_TRANSLUCENT;
                        vm->alpha *= 0.6f;
                    }
                    int vm_mls = q1_cl.h2_view_flags & (int)H2_MLS_MASK;
                    if (vm_mls == (int)H2_MLS_FULLBRIGHT ||
                        vm_mls == (int)H2_MLS_TORCH ||
                        vm_mls == (int)H2_MLS_FIREFLICKER ||
                        vm_mls == (int)H2_MLS_POWERMODE) {
                        vm->flags |= RF_FULLBRIGHT;
                    }
                    if (q1_cl.h2_view_tint != 0) {
                        const uint32_t *pal = Q1_Palette_RGBA_Opaque();
                        if (pal) {
                            uint32_t c = pal[q1_cl.h2_view_tint];
                            vm->rgba = COLOR_RGBA((byte)(c & 0xffu),
                                                  (byte)((c >> 8) & 0xffu),
                                                  (byte)((c >> 16) & 0xffu), 255);
                        }
                    }
                }
                if (R_EnhancedFX_IsEnabled() && q1_cl.viewentity > 0) {
                    q1_weapon_muzzle_info_t minfo;
                    if (Q1_CL_ResolveLocalWeaponMuzzle(&minfo)) {
                        vec3_t barrel_tip, tip_right;
                        Q1_ComputeViewmodelBarrelTip(q1_cl.refdef_vieworg, vm->origin,
                                                     fwd, right, up, minfo.barrel_ofs,
                                                     mirror_x, barrel_tip, tip_right);
                        CL_EnhancedFX_TrackViewMuzzleFlash(q1_cl.viewentity, barrel_tip, fwd, tip_right, NULL);
                    }
                }
            }
        }
    }

    /* Dynamic lights (with opt-in dynamic shadowmaps on OpenGL and Vulkan) */
    const bool use_dlight_shadows = (q1_r_dlight_shadows && q1_r_dlight_shadows->integer != 0);
    for (int i = 0; i < Q1_MAX_DLIGHTS && num_dlights < MAX_DLIGHTS; i++) {
        const q1_dlight_t *dl = &q1_cl.dlights[i];
        if (dl->die < q1_cl.time || dl->radius <= 1.0f) continue;
        dlight_t *rdl = &r_dlights[num_dlights++];
        memset(rdl, 0, sizeof(*rdl));
        VectorCopy(dl->origin, rdl->origin);
        VectorCopy(dl->color, rdl->color);
        rdl->radius = dl->radius;
        rdl->intensity = 1.0f;
        if (use_dlight_shadows) {
            rdl->shadow = DL_SHADOW_DYNAMIC;
            rdl->shadow_resolution = 512;
            rdl->shadow_stable_id = (uint32_t)(dl->key ? dl->key : (i + 1));
        }
    }

    /* SlopStudio RLIT realtime & hybrid stationary entity lights */
    if (q1_cl.worldmodel && q1_cl.worldmodel->relight &&
        q1_cl.worldmodel->relight->has_entity_lights &&
        q1_cl.worldmodel->relight->lights) {
        const bsp_relight_t *rl = q1_cl.worldmodel->relight;
        const bool emit_stationary = RLIT_UseIndirectLightmaps();
        for (uint32_t li = 0; li < rl->num_lights && num_dlights < MAX_DLIGHTS; li++) {
            const rlit_light_def_t *ld = &rl->lights[li];
            if (ld->bake_mode != RLIT_BAKE_REALTIME &&
                !(emit_stationary && ld->bake_mode == RLIT_BAKE_STATIONARY)) {
                continue;
            }
            if (ld->kind == RLIT_LIGHT_SUN || ld->kind == RLIT_LIGHT_SURFACE) {
                continue;
            }
            float rad = (ld->radius > 1.0f) ? ld->radius : fabsf(ld->intensity);
            if (rad <= 1.0f) continue;
            float style_w = (ld->style >= 0 && ld->style < MAX_LIGHTSTYLES)
                          ? r_styles[ld->style].white : 1.0f;
            if (style_w <= 0.001f) continue;
            dlight_t *rdl = &r_dlights[num_dlights++];
            memset(rdl, 0, sizeof(*rdl));
            VectorCopy(ld->origin, rdl->origin);
            VectorCopy(ld->color, rdl->color);
            rdl->radius = rad;
            rdl->intensity = style_w * (ld->negative ? -1.0f : 1.0f);
            if (ld->kind == RLIT_LIGHT_SPOT && ld->has_direction && ld->cone_outer_deg > 0.5f) {
                float outer_deg = Q_clipf(ld->cone_outer_deg, 1.0f, 179.0f);
                float inner_deg = (ld->cone_inner_deg > 0.0f && ld->cone_inner_deg < outer_deg)
                                ? ld->cone_inner_deg : (outer_deg * 0.8f);
                float outer_rad = DEG2RAD(outer_deg * 0.5f);
                float inner_rad = DEG2RAD(inner_deg * 0.5f);
                rdl->light_type = DLIGHT_SPOT;
                VectorCopy(ld->direction, rdl->cone);
                rdl->cone[3] = outer_rad;
                rdl->conecos = cosf(outer_rad);
                VectorCopy(ld->origin, rdl->sphere);
                rdl->sphere[3] = rad;
                VectorCopy(ld->direction, rdl->spot.direction);
                qhandle_t cookie_tex = 0;
                if (ld->cookie[0]) {
                    uint32_t epoch = q1_cls.ref_registration_epoch ? q1_cls.ref_registration_epoch : 1u;
                    if (ld->cookie_reg_epoch != epoch) {
                        ((rlit_light_def_t *)ld)->cookie_handle =
                            R_RegisterImage(ld->cookie, IT_PIC, IF_OPTIONAL);
                        ((rlit_light_def_t *)ld)->cookie_reg_epoch = epoch;
                    }
                    cookie_tex = ld->cookie_handle;
                }
                if (cookie_tex) {
                    rdl->spot.emission_profile = DLIGHT_SPOT_EMISSION_PROFILE_AXIS_ANGLE_TEXTURE;
                    rdl->spot.total_width = outer_rad;
                    rdl->spot.texture = cookie_tex;
                } else {
                    rdl->spot.emission_profile = DLIGHT_SPOT_EMISSION_PROFILE_FALLOFF;
                    rdl->spot.cos_total_width = rdl->conecos;
                    rdl->spot.cos_falloff_start = cosf(inner_rad);
                }
            } else {
                rdl->light_type = DLIGHT_SPHERE;
                VectorCopy(ld->origin, rdl->sphere);
                rdl->sphere[3] = rad;
            }
            if (use_dlight_shadows && !ld->negative) {
                rdl->shadow = DL_SHADOW_LIGHT;
                rdl->shadow_resolution = 512;
                rdl->shadow_lightstyle = ld->style;
                rdl->shadow_stable_id = 0x524C0000u + li;
            }
        }
    }

    /* Particles (dynamically grown beyond 4096/8192 up to r_maxparticles; #78) */
    const uint32_t *pal = Q1_Palette_RGBA_Opaque();
    const int max_render_parts = Q1_GetMaxParticlesLimit();
    for (int i = 0; q1_cl.particles && i < q1_cl.particles_cap && num_parts < max_render_parts; i++) {
        const q1_particle_t *p = &q1_cl.particles[i];
        if (!p->active || p->die < q1_cl.time) continue;
        particle_t *rp = Q1_AllocRenderParticleSlot(&num_parts, max_render_parts);
        if (!rp) break;
        memset(rp, 0, sizeof(*rp));
        VectorCopy(p->org, rp->origin);
        rp->color = -1; /* Use RGBA directly */
        if (p->use_rgba) {
            rp->rgba.u32 = p->rgba;
            rp->alpha = (p->alpha > 0.0f) ? p->alpha : 1.0f;
            rp->scale = (p->scale > 0.0f) ? p->scale : 1.0f;
            rp->brightness = 1.25f;
        } else {
            int ci = Q_clip((int)p->color, 0, 255);
            rp->rgba.u32 = pal[ci];
            rp->alpha = 1.0f;
            rp->scale = 1.25f;
            rp->brightness = (ci >= 224) ? 1.5f : 1.0f;
        }
        rp->flags = p->part_flags;
        VectorCopy(p->dir, rp->dir);
        rp->angle = p->angle;
    }

    /* Compute viewport height respecting Q1 viewsize & Status Bar */
    int viewsize = q1_viewsize ? Q_clip(q1_viewsize->integer, 30, 120) : 100;
    int width = r_config.width;
    int height = r_config.height;

    float fov_x = q1_fov ? Q_clipf(q1_fov->value, 60.0f, 130.0f) : 90.0f;
    /* Adjust FOV for widescreen & optional non-square CRT r_pixel_aspect (#94) */
    float adj_fov_x = fov_x, fov_y = fov_x;
    Aspect_CalcFovPair(fov_x, 4.0f, 3.0f, (float)max(width, 1), (float)max(height, 1),
                       FOV_SCALE_AUTO, &adj_fov_x, &fov_y);
    adj_fov_x = Q_clipf(adj_fov_x, 60.0f, 150.0f);

    refdef_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.x = 0;
    fd.y = 0;
    fd.width = width;
    fd.height = height;
    if (viewsize < 100) {
        int vw = (width * viewsize) / 100;
        int vh = (height * viewsize) / 100;
        fd.x = (width - vw) / 2;
        fd.y = (height - vh) / 2;
        fd.width = vw;
        fd.height = vh;
    }
    fd.fov_x = adj_fov_x;
    fd.fov_y = fov_y;
    q1_cl.fov_x = adj_fov_x;
    q1_cl.fov_y = fov_y;
    VectorCopy(q1_cl.refdef_vieworg, fd.vieworg);
    VectorCopy(q1_cl.refdef_viewangles, fd.viewangles);
    Vector4Copy(q1_cl.blend, fd.screen_blend);
    fd.frametime = (float)(q1_cl.time - q1_cl.oldtime);
    fd.time = (float)q1_cl.time;
    fd.lightstyles = r_styles;
    fd.num_entities = num_ents;
    fd.entities = q1_render_ents;
    fd.num_dlights = num_dlights;
    fd.dlights = r_dlights;
    fd.num_particles = num_parts;
    fd.particles = q1_render_parts;
    fd.extended = true;

    /* Global exponential fog + height fog (FitzQuake/QuakeSpasm/Ironwail/Q1RE) */
    Q1_CL_EvalFog(&fd.fog.density, fd.fog.color, &fd.fog.sky_factor);
    Q1_CL_EvalHeightFog(&fd.heightfog);
    fd.fog_radial = Com_GameIsQ1RE();
    fd.fog_sky_brush = false;

    /* SlopStudio RLIT atmosphere: height fog, sky fog factor, and submerged liquid fog */
    if (RLIT_AtmosphereEnabled() && q1_cl.worldmodel && q1_cl.worldmodel->relight &&
        q1_cl.worldmodel->relight->atmosphere.present) {
        const rlit_atmosphere_t *atm = &q1_cl.worldmodel->relight->atmosphere;
        if (atm->has_fog && atm->fog_enabled && atm->has_fog_sky_factor) {
            fd.fog.sky_factor = atm->fog_sky_factor;
        }
        if (atm->has_height_fog && atm->height_fog_enabled && atm->hf_density > 0.0f) {
            VectorCopy(atm->hf_start_color, fd.heightfog.start.color);
            fd.heightfog.start.dist = atm->hf_start_dist;
            VectorCopy(atm->hf_end_color, fd.heightfog.end.color);
            fd.heightfog.end.dist = atm->hf_end_dist;
            fd.heightfog.density = atm->hf_density;
            fd.heightfog.falloff = atm->hf_falloff;
        }
        if (q1_viewer_underwater && q1_cl.worldmodel->nodes &&
            (atm->water_fog.present || atm->slime_fog.present || atm->lava_fog.present)) {
            const mleaf_t *leaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, q1_cl.refdef_vieworg);
            int c = leaf ? leaf->contents[0] : 0;
            const rlit_liquid_fog_t *lf = NULL;
            if ((c & CONTENTS_LAVA) && atm->lava_fog.present)        lf = &atm->lava_fog;
            else if ((c & CONTENTS_SLIME) && atm->slime_fog.present) lf = &atm->slime_fog;
            else if ((c & CONTENTS_WATER) && atm->water_fog.present) lf = &atm->water_fog;
            if (lf && lf->density > 0.0f) {
                VectorCopy(lf->color, fd.fog.color);
                fd.fog.density = lf->density;
                fd.fog.sky_factor = 1.0f;
            }
        }
    }

    if (q1_viewer_underwater && (!q1_r_waterwarp || q1_r_waterwarp->integer)) {
        fd.rdflags |= RDF_UNDERWATER;
    }

    /* Update r_speeds mapper telemetry (OpenGL + Vulkan parity; #98) */
    q1_cl.last_epoly = num_ents;
    q1_cl.last_dlights = num_dlights;
    if (q1_r_speeds && q1_r_speeds->integer && q1_cl.worldmodel) {
        int wpoly = 0;
        if (view_pvs && q1_cl.worldmodel->leafs) {
            for (int li = 0; li < q1_cl.worldmodel->numleafs; li++) {
                const mleaf_t *leaf = &q1_cl.worldmodel->leafs[li];
                if (leaf->cluster >= 0 && Q_IsBitSet(view_pvs, leaf->cluster)) {
                    wpoly += (int)leaf->numleaffaces;
                }
            }
        } else {
            wpoly = q1_cl.worldmodel->numfaces;
        }
        q1_cl.last_wpoly = wpoly;
    }

    /* Keep viewmodel-projected enhanced FX (3D muzzle flashes & beam muzzles)
     * locked 1:1 to cl_gunfov / cl_adjustfov across OpenGL and Vulkan. */
    {
        static cvar_t *cv_gunfov = NULL;
        static cvar_t *cv_adjustfov = NULL;
        if (!cv_gunfov)    cv_gunfov = Cvar_FindVar("cl_gunfov");
        if (!cv_adjustfov) cv_adjustfov = Cvar_FindVar("cl_adjustfov");
        if (cv_gunfov && cv_gunfov->value > 0.0f) {
            float gun_base = Cvar_ClampValue(cv_gunfov, 30.0f, 160.0f);
            float gun_fov_x = fd.fov_x, gun_fov_y = fd.fov_y;
            float vw = fd.width > 0 ? (float)fd.width : ASPECT_REF_WIDTH;
            float vh = fd.height > 0 ? (float)fd.height : ASPECT_REF_HEIGHT;
            Aspect_CalcViewportFov(gun_base, vw, vh,
                                   cv_adjustfov ? cv_adjustfov->integer : 1,
                                   &gun_fov_x, &gun_fov_y);
            R_EnhancedFX_SetViewModelFov(gun_fov_x, gun_fov_y);
        } else {
            R_EnhancedFX_SetViewModelFov(fd.fov_x, fd.fov_y);
        }
    }

    CL_EnhancedFX_Tick((int64_t)(q1_cl.time * 1000.0), q1_cl.paused);
    R_RenderFrame(&fd);
}

void Q1_CL_Draw2D(void)
{
    if (q1_cl.loading) {
        Q1_Sbar_DrawLoading();
        return;
    }
    if (q1_cls.state != Q1_CA_CONNECTED || q1_cls.signon != Q1_SIGNONS) {
        return;
    }

    if (q1_cl.intermission == 1) {
        Q1_Sbar_DrawIntermission();
    } else if (q1_cl.intermission >= 2) {
        Q1_Sbar_DrawFinale();
    } else {
        bool draw_engine_sbar = true;
        bool draw_crosshair = true;
        if (Q1_CSQC_IsActive()) {
            Q1_CSQC_UpdateView(r_config.width, r_config.height, !Q1_Menu_IsOpen(),
                               &draw_engine_sbar, &draw_crosshair);
        }

        /* Draw optional crosshair */
        if (draw_crosshair && q1_crosshair && q1_crosshair->integer && !Q1_Menu_IsOpen()) {
            if (SCR_DrawVectorCrosshair(COLOR_WHITE)) {
                R_SetScale(1.0f);
            } else {
            qhandle_t font = Q1_GetConcharsFont();
            if (font) {
                int base_scale = max(1, r_config.height / 360);
                static cvar_t *cv_scale  = NULL;
                static cvar_t *cv_x      = NULL;
                static cvar_t *cv_y      = NULL;
                static cvar_t *cv_health = NULL;
                static cvar_t *cv_red    = NULL;
                static cvar_t *cv_green  = NULL;
                static cvar_t *cv_blue   = NULL;
                static cvar_t *cv_alpha  = NULL;
                if (!cv_scale)  cv_scale  = Cvar_FindVar("ch_scale");
                if (!cv_x)      cv_x      = Cvar_FindVar("ch_x");
                if (!cv_y)      cv_y      = Cvar_FindVar("ch_y");
                if (!cv_health) cv_health = Cvar_FindVar("ch_health");
                if (!cv_red)    cv_red    = Cvar_FindVar("ch_red");
                if (!cv_green)  cv_green  = Cvar_FindVar("ch_green");
                if (!cv_blue)   cv_blue   = Cvar_FindVar("ch_blue");
                if (!cv_alpha)  cv_alpha  = Cvar_FindVar("ch_alpha");

                float scale_mult = cv_scale ? Q_clipf(cv_scale->value, 0.1f, 9.0f) : 1.0f;
                int size = max(4, Q_rint(8.0f * (float)base_scale * scale_mult));
                int ox = cv_x ? Q_rint((float)cv_x->integer * (float)base_scale) : 0;
                int oy = cv_y ? Q_rint((float)cv_y->integer * (float)base_scale) : 0;
                int cx = (r_config.width - size) / 2 + ox;
                int cy = (r_config.height - size) / 2 + oy;

                color_t col = COLOR_WHITE;
                if (cv_health && cv_health->integer) {
                    int hp = q1_cl.stats[Q1_STAT_HEALTH];
                    if (hp <= 0) {
                        col.r = col.g = col.b = 0;
                    } else {
                        col.r = 255;
                        col.g = (hp >= 66) ? 255 : (hp < 33 ? 0 : (byte)((255 * (hp - 33)) / 33));
                        col.b = (hp >= 99) ? 255 : (hp < 66 ? 0 : (byte)((255 * (hp - 66)) / 33));
                    }
                } else {
                    col.r = cv_red   ? (byte)Q_rint(Q_clipf(cv_red->value,   0.0f, 1.0f) * 255.0f) : 255;
                    col.g = cv_green ? (byte)Q_rint(Q_clipf(cv_green->value, 0.0f, 1.0f) * 255.0f) : 255;
                    col.b = cv_blue  ? (byte)Q_rint(Q_clipf(cv_blue->value,  0.0f, 1.0f) * 255.0f) : 255;
                }
                col.a = cv_alpha ? (byte)Q_rint(Q_clipf(cv_alpha->value, 0.0f, 1.0f) * 255.0f) : 255;

                /* Optional custom PNG/TGA crosshair image (crosshair >= 2 or crosshair_image; #98) */
                qhandle_t custom_pic = 0;
                char want_key[64];
                want_key[0] = '\0';
                if (q1_crosshair_image && q1_crosshair_image->string[0]) {
                    Q_strlcpy(want_key, q1_crosshair_image->string, sizeof(want_key));
                } else if (q1_crosshair->integer >= 2) {
                    Q_snprintf(want_key, sizeof(want_key), "ch%d", q1_crosshair->integer);
                }
                if (want_key[0]) {
                    if (strcmp(q1_cl.crosshair_custom_key, want_key) != 0) {
                        Q_strlcpy(q1_cl.crosshair_custom_key, want_key, sizeof(q1_cl.crosshair_custom_key));
                        q1_cl.crosshair_custom_pic = R_RegisterImage(want_key, IT_PIC, IF_PERMANENT | IF_OPTIONAL);
                        if (!q1_cl.crosshair_custom_pic && !strchr(want_key, '/')) {
                            q1_cl.crosshair_custom_pic = R_RegisterImage(va("gfx/%s", want_key), IT_PIC, IF_PERMANENT | IF_OPTIONAL);
                        }
                    }
                    custom_pic = q1_cl.crosshair_custom_pic;
                }
                if (custom_pic) {
                    R_DrawStretchPic(cx, cy, size, size, col, custom_pic);
                } else {
                    R_DrawStretchChar(cx, cy, size, size, 0, '+', col, font);
                }
            }
            }
        }
        if (draw_engine_sbar) {
            Q1_Sbar_Draw();
        }
        Q1_Sbar_DrawSpeedrunOverlays();
        Q1_Sbar_DrawCenterPrint();
    }

    if ((q1_cl.paused || CL_IsLoadPausedWaiting()) && !Q1_Menu_IsOpen()) {
        Q1_Sbar_DrawPause();
        if (CL_IsLoadPausedWaiting()) {
            qhandle_t font = Q1_GetConcharsFont();
            if (font) {
                const char *prompt = "LOAD PAUSED - PRESS ANY KEY TO CONTINUE";
                int scale = max(1, r_config.height / 360);
                int plen = (int)strlen(prompt);
                int cw = 8 * scale;
                int px = (r_config.width - plen * cw) / 2;
                int py = (r_config.height / 2) + 32 * scale;
                for (int i = 0; i < plen; i++) {
                    R_DrawStretchChar(px + i * cw, py, cw, cw, 0,
                                      (unsigned char)prompt[i], COLOR_WHITE, font);
                }
            }
        }
    }
}

/* =========================================================================
 * Connection management & Frame tick
 * ========================================================================= */

void Q1_CL_Disconnect(void)
{
    if (Com_GameIsQW()) {
        QW_CL_Disconnect();
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_Disconnect();
        return;
    }
    S_StopAllSounds();
    Q1_CL_StopCDTrack();

    if (q1_cls.demorecording) {
        Q1_CL_StopDemo();
    }

    if (q1_cls.demoplayback) {
        Q1_CL_StopPlayback();
    } else if (q1_cls.state == Q1_CA_CONNECTED) {
        if (q1_cls.netcon) {
            byte disc[4] = { Q1_CLC_DISCONNECT };
            sizebuf_t msg;
            SZ_InitRead(&msg, disc, 1);
            Q1_NET_SendUnreliableMessage(q1_cls.netcon, &msg);
            Q1_NET_Close(q1_cls.netcon);
            q1_cls.netcon = NULL;
        }
    }

    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.signon = 0;
    CL_Q1_SyncState(false, false, -1);
    Q1_CL_ClearState();
}

void Q1_CL_EstablishConnection(const char *host)
{
    if (COM_DEDICATED) return;
    if (Com_GameIsQW()) {
        QW_CL_Connect(host);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_Connect(host);
        return;
    }
    if (q1_cls.demoplayback) return;

    Q1_CL_Disconnect();

    q1_cls.netcon = Q1_NET_Connect(host);
    if (!q1_cls.netcon) {
        Com_Printf("Q1_CL_EstablishConnection: failed to connect to '%s'\n", host ? host : "");
        return;
    }

    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = 0;
    q1_cls.demonum = -1;
    SZ_Clear(&q1_cls.message);
}

bool Q1_CL_IsConnected(void)
{
    if (Com_GameIsQW()) {
        return QW_CL_IsConnected();
    }
    if (Com_GameIsHexenWorld()) {
        return HW_CL_IsConnected();
    }
    return q1_cls.state == Q1_CA_CONNECTED;
}

bool Q1_CL_IsActive(void)
{
    if (Com_GameIsQW()) {
        return QW_CL_IsActive();
    }
    if (Com_GameIsHexenWorld()) {
        return HW_CL_IsActive();
    }
    return q1_cls.state == Q1_CA_CONNECTED && q1_cls.signon == Q1_SIGNONS;
}

void Q1_Cmd_ForwardToServer(void)
{
    if (Com_GameIsQW()) {
        QW_CL_ForwardToServer();
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_ForwardToServer();
        return;
    }
    if (q1_cls.state != Q1_CA_CONNECTED || q1_cls.demoplayback) {
        Com_Printf("Can't \"%s\", not connected\n", Cmd_Argv(0));
        return;
    }

    char cmd[256];
    if (Cmd_Argc() > 1) {
        Q_snprintf(cmd, sizeof(cmd), "%s %s", Cmd_Argv(0), Cmd_Args());
    } else {
        Q_strlcpy(cmd, Cmd_Argv(0), sizeof(cmd));
    }
    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
    SZ_WriteString(&q1_cls.message, cmd);
}

void Q1_CL_Frame(double frametime)
{
    if (!q1_cl_initialized || COM_DEDICATED) return;

    if (frametime > 0.1) frametime = 0.1;
    if (frametime < 0.0) frametime = 0.0;

    Q1_SList_Poll();

    if (Com_GameIsHexenWorld()) {
        HW_CL_Frame(frametime);
        if (q1_stuff_cmdbuf.cursize > 0) {
            Cbuf_Execute(&q1_stuff_cmdbuf);
        }
        if (HW_CL_IsActive()) {
            q1_cl.last_frametime_ms = (float)(frametime * 1000.0);
            if (q1_cl.mapname_banner_time > 0.0) {
                q1_cl.mapname_banner_time -= frametime;
                if (q1_cl.mapname_banner_time < 0.0) {
                    q1_cl.mapname_banner_time = 0.0;
                }
            }
            Q1_CL_UpdateParticlesAndEffects(frametime);
            Q1_CL_CalcViewValues(frametime);
        }
        CL_Q1_SyncState(HW_CL_IsActive(), HW_CL_IsDemoPlayback(),
                        (q1_cl.viewentity > 0) ? (q1_cl.viewentity - 1) : 0);
        return;
    }

    if (Com_GameIsQW()) {
        QW_CL_Frame(frametime);
        if (q1_stuff_cmdbuf.cursize > 0) {
            Cbuf_Execute(&q1_stuff_cmdbuf);
        }
        if (QW_CL_IsActive()) {
            q1_cl.last_frametime_ms = (float)(frametime * 1000.0);
            if (q1_cl.mapname_banner_time > 0.0) {
                q1_cl.mapname_banner_time -= frametime;
                if (q1_cl.mapname_banner_time < 0.0) {
                    q1_cl.mapname_banner_time = 0.0;
                }
            }
            Q1_CL_UpdateParticlesAndEffects(frametime);
            Q1_CL_CalcViewValues(frametime);
        }
        CL_Q1_SyncState(QW_CL_IsActive(), QW_CL_IsDemoPlayback(),
                        (q1_cl.viewentity > 0) ? (q1_cl.viewentity - 1) : 0);
        return;
    }

    double dt = frametime;
    if (q1_cls.state == Q1_CA_CONNECTED && q1_cls.signon == Q1_SIGNONS) {
        if (q1_cls.demoplayback) {
            if (q1_cls.demo_paused) {
                dt = 0.0;
            } else {
                double spd = (q1_cls.demo_speed > 0.0) ? q1_cls.demo_speed : 1.0;
                dt = frametime * Q_clipf((float)spd, 0.05f, 16.0f);
            }
        }
        q1_cl.oldtime = q1_cl.time;
        if (!q1_cl.paused) {
            q1_cl.time += dt;
        }
    }

    if (q1_cls.state == Q1_CA_CONNECTED) {
        Q1_CL_ReadFromServer();
    }
    if (q1_stuff_cmdbuf.cursize > 0) {
        Cbuf_Execute(&q1_stuff_cmdbuf);
    }

    if (q1_cls.state == Q1_CA_CONNECTED && q1_cls.signon == Q1_SIGNONS) {
        q1_cl.last_frametime_ms = (float)(frametime * 1000.0);
        if (q1_cl.mapname_banner_time > 0.0) {
            q1_cl.mapname_banner_time -= frametime;
            if (q1_cl.mapname_banner_time < 0.0) {
                q1_cl.mapname_banner_time = 0.0;
            }
        }
        float frac = Q1_CL_LerpPoint();
        Q1_CL_RelinkEntities(frac);
        Q1_CL_UpdateParticlesAndEffects(dt);
        if (Com_GameIsHexen2()) {
            H2_CL_RunEffects();
        }
        Q1_CL_CalcViewValues(dt);
        Q1_CL_SendMove();
    } else if (q1_cls.state == Q1_CA_CONNECTED) {
        /* Flush signon reliable messages during handshake */
        Q1_CL_SendMove();
    }

    CL_Q1_SyncState(Q1_CL_IsActive(), q1_cls.demoplayback,
                    (q1_cl.viewentity > 0) ? (q1_cl.viewentity - 1) : 0);
}

/* =========================================================================
 * Console commands
 * ========================================================================= */

static void Q1_Connect_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: connect <host[:port]>\n");
        return;
    }
    q1_cls.demonum = -1;
    Q1_CL_EstablishConnection(Cmd_Argv(1));
}

void Q1_CL_Rcon_f(void)
{
    if (Com_GameIsQW()) {
        QW_CL_Rcon_f();
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_Rcon_f();
        return;
    }
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: rcon <command>\n");
        return;
    }

    cvar_t *pw_cv = Cvar_FindVar("rcon_password");
    if (!pw_cv || !pw_cv->string[0]) {
        Com_Printf("You must set 'rcon_password' before issuing an rcon command.\n");
        return;
    }

    const char *target = NULL;
    if (q1_cls.state == Q1_CA_CONNECTED && !q1_cls.demoplayback &&
        q1_cls.netcon && !q1_cls.netcon->is_loopback && !q1_cls.netcon->is_relay &&
        q1_cls.netcon->address[0]) {
        target = q1_cls.netcon->address;
    } else {
        cvar_t *addr_cv = Cvar_FindVar("rcon_address");
        if (addr_cv && addr_cv->string[0]) {
            target = addr_cv->string;
        }
    }

    if (!target || !target[0]) {
        Com_Printf("You must either be connected to a UDP Q1 server or set 'rcon_address'.\n");
        return;
    }

    const char *raw_cmd = COM_StripQuotes(Cmd_RawArgs());
    char reply[4096];
    if (Q1_NET_SendRcon(target, pw_cv->string, raw_cmd, reply, sizeof(reply))) {
        if (reply[0]) {
            Com_Printf("%s", reply);
        }
    } else {
        Com_Printf("Q1 rcon: no response from server.\n");
    }
}

static void Q1_Disconnect_f(void)
{
    q1_cls.demonum = -1;
    Q1_CL_Disconnect();
    if (q1_sv.active) {
        Q1_SV_Shutdown(false);
    }
}

static void Q1_Reconnect_f(void)
{
    if (q1_cls.state == Q1_CA_CONNECTED && !q1_cls.demoplayback) {
        q1_cls.signon = 0;
        SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
        SZ_WriteString(&q1_cls.message, "new");
    }
}

static void Q1_PlayDemo_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: playdemo <demoname>\n");
        return;
    }
    q1_cls.demonum = -1;
    cvar_t *td = Cvar_FindVar("timedemo");
    Q1_CL_PlayDemo(Cmd_Argv(1), td && td->integer != 0);
}

static void Q1_TimeDemo_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: timedemo <demoname>\n");
        return;
    }
    q1_cls.demonum = -1;
    Q1_CL_PlayDemo(Cmd_Argv(1), true);
}

static void Q1_Record_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: record <demoname> [map [cdtrack]]\n");
        return;
    }
    const char *map = (Cmd_Argc() >= 3) ? Cmd_Argv(2) : NULL;
    int track = (Cmd_Argc() >= 4) ? atoi(Cmd_Argv(3)) : -1;
    Q1_CL_RecordDemo(Cmd_Argv(1), map, track);
}

static void Q1_Stop_f(void)
{
    Q1_CL_StopDemo();
}

static void Q1_StartDemos_f(void)
{
    int c = Cmd_Argc() - 1;
    if (c > Q1_MAX_DEMOS) c = Q1_MAX_DEMOS;
    memset(q1_cls.demos, 0, sizeof(q1_cls.demos));
    for (int i = 0; i < c; i++) {
        Q_strlcpy(q1_cls.demos[i], Cmd_Argv(i + 1), sizeof(q1_cls.demos[i]));
    }
    if (!q1_sv.active && q1_cls.state == Q1_CA_DISCONNECTED && c > 0) {
        q1_cls.demonum = 0;
        Q1_CL_NextDemo();
    } else {
        q1_cls.demonum = -1;
    }
}

static void Q1_Demos_f(void)
{
    if (q1_cls.demonum < 0) q1_cls.demonum = 0;
    Q1_CL_Disconnect();
    Q1_CL_NextDemo();
}

static void Q1_Bf_f(void)
{
    Q1_CL_AddBonusFlash();
}

static void Q1_VCshift_f(void)
{
    if (Cmd_Argc() <= 1) {
        q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].destcolor[0] = 0;
        q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].destcolor[1] = 0;
        q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].destcolor[2] = 0;
        q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].percent      = 0.0f;
        return;
    }
    if (Cmd_Argc() < 5) return;
    q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].destcolor[0] = Q_clip(atoi(Cmd_Argv(1)), 0, 255);
    q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].destcolor[1] = Q_clip(atoi(Cmd_Argv(2)), 0, 255);
    q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].destcolor[2] = Q_clip(atoi(Cmd_Argv(3)), 0, 255);
    q1_cl.cshifts[Q1_CSHIFT_VCSHIFT].percent      = Q_clipf((float)atof(Cmd_Argv(4)), 0.0f, 255.0f);
}

static void Q1_ShowScoresDown_f(void) { q1_cl.showscores = true; }
static void Q1_ShowScoresUp_f(void)   { q1_cl.showscores = false; }

static void Q1_NameCvar_Changed(cvar_t *self)
{
    if (!self) return;
    if (q1_cl_name && strcmp(q1_cl_name->string, self->string) != 0) {
        Cvar_SetByVar(q1_cl_name, self->string, FROM_CODE);
    }
    if (q1_cls.state == Q1_CA_CONNECTED && !q1_cls.demoplayback) {
        char cmdbuf[128];
        Q_snprintf(cmdbuf, sizeof(cmdbuf), "name \"%s\"", self->string);
        SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
        SZ_WriteString(&q1_cls.message, cmdbuf);
    }
}

static void Q1_Cmd_f(void)
{
    if (q1_cls.state != Q1_CA_CONNECTED || q1_cls.demoplayback) {
        Com_Printf("Can't \"%s\", not connected\n", Cmd_Argv(0));
        return;
    }
    if (Cmd_Argc() < 2) {
        return;
    }
    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
    SZ_WriteString(&q1_cls.message, Cmd_Args());
}

static void Q1_Entities_f(void)
{
    Com_Printf("Q1 client: state=%d signon=%d world=%s ent=%d static=%d view=(%.1f %.1f %.1f) hp=%d\n",
               (int)q1_cls.state, q1_cls.signon,
               q1_cl.worldmodel ? q1_cl.model_names[1] : "<none>",
               q1_cl.num_entities, q1_cl.num_static_entities,
               q1_cl.refdef_vieworg[0], q1_cl.refdef_vieworg[1], q1_cl.refdef_vieworg[2],
               q1_cl.stats[Q1_STAT_HEALTH]);
}

static void Q1_StuffCmds_f(void)
{
    /* Command-line commands are already handled by Com_AddEarlyCommands / Com_AddLateCommands. */
}

static void Q1_Fog_f(void)
{
    int argc = Cmd_Argc();
    if (argc == 1) {
        float d = 0.0f, sf = 0.0f;
        vec3_t col;
        player_heightfog_t hf;
        Q1_CL_EvalFog(&d, col, &sf);
        Q1_CL_EvalHeightFog(&hf);
        Com_Printf("fog: density=%.4f rgb=(%.3f %.3f %.3f) sky_factor=%.3f\n",
                   d, col[0], col[1], col[2], sf);
        if (hf.density > 0.0f && hf.falloff > 0.0f) {
            Com_Printf("heightfog: density=%.4f falloff=%.4f start=(%.3f %.3f %.3f @ %.1f) end=(%.3f %.3f %.3f @ %.1f)\n",
                       hf.density, hf.falloff,
                       hf.start.color[0], hf.start.color[1], hf.start.color[2], hf.start.dist,
                       hf.end.color[0], hf.end.color[1], hf.end.color[2], hf.end.dist);
        }
        return;
    }
    float d = q1_cl.fog.density;
    float r = q1_cl.fog.color[0];
    float g = q1_cl.fog.color[1];
    float b = q1_cl.fog.color[2];
    float fade = 0.0f;
    if (argc == 4) {
        /* Standard FitzQuake/QuakeSpasm syntax: fog <r> <g> <b> */
        r = (float)atof(Cmd_Argv(1));
        g = (float)atof(Cmd_Argv(2));
        b = (float)atof(Cmd_Argv(3));
    } else {
        d = (float)atof(Cmd_Argv(1));
        if (argc >= 5) {
            r = (float)atof(Cmd_Argv(2));
            g = (float)atof(Cmd_Argv(3));
            b = (float)atof(Cmd_Argv(4));
            if (argc >= 6) fade = (float)atof(Cmd_Argv(5));
        } else if (argc == 3) {
            fade = (float)atof(Cmd_Argv(2));
        }
    }
    Q1_CL_SetFog(d, r, g, b, fade);
}

static void Q1_HeightFog_f(void)
{
    int argc = Cmd_Argc();
    if (argc == 1) {
        player_heightfog_t hf;
        Q1_CL_EvalHeightFog(&hf);
        Com_Printf("heightfog: density=%.4f falloff=%.4f start=(%.3f %.3f %.3f @ %.1f) end=(%.3f %.3f %.3f @ %.1f)\n",
                   hf.density, hf.falloff,
                   hf.start.color[0], hf.start.color[1], hf.start.color[2], hf.start.dist,
                   hf.end.color[0], hf.end.color[1], hf.end.color[2], hf.end.dist);
        Com_Printf("Usage: heightfog <density> <falloff> <sr> <sg> <sb> <sdist> <er> <eg> <eb> <edist> [fade]\n");
        return;
    }
    float d = (float)atof(Cmd_Argv(1));
    if (argc == 2 && d <= 0.0f) {
        Q1_CL_SetHeightFog(NULL, 0.0f);
        return;
    }
    if (argc < 11) {
        Com_Printf("Usage: heightfog <density> <falloff> <sr> <sg> <sb> <sdist> <er> <eg> <eb> <edist> [fade]\n");
        return;
    }
    player_heightfog_t hf;
    memset(&hf, 0, sizeof(hf));
    hf.density = d;
    hf.falloff = (float)atof(Cmd_Argv(2));
    hf.start.color[0] = (float)atof(Cmd_Argv(3));
    hf.start.color[1] = (float)atof(Cmd_Argv(4));
    hf.start.color[2] = (float)atof(Cmd_Argv(5));
    hf.start.dist = (float)atof(Cmd_Argv(6));
    hf.end.color[0] = (float)atof(Cmd_Argv(7));
    hf.end.color[1] = (float)atof(Cmd_Argv(8));
    hf.end.color[2] = (float)atof(Cmd_Argv(9));
    hf.end.dist = (float)atof(Cmd_Argv(10));
    float fade = (argc >= 12) ? (float)atof(Cmd_Argv(11)) : 0.0f;
    Q1_CL_SetHeightFog(&hf, fade);
}

static void Q1_Sky_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("sky: %s\n", q1_cl.skybox_active ? q1_cl.skybox_name : "<classic>");
        return;
    }
    Q1_CL_SetSkybox(Cmd_Argv(1));
}

static void Q1_CD_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: cd <play|loop|stop|pause|resume|on|off|reset> [track]\n");
        return;
    }
    const char *sub = Cmd_Argv(1);
    if (!Q_stricmp(sub, "on")) {
        q1_cd_enabled = true;
        if (q1_cls.state == Q1_CA_CONNECTED)
            Q1_CL_RefreshLevelMusic();
    } else if (!Q_stricmp(sub, "off")) {
        q1_cd_enabled = false;
        Q1_CL_StopCDTrack();
    } else if (!Q_stricmp(sub, "stop")) {
        Q1_CL_StopCDTrack();
    } else if (!Q_stricmp(sub, "pause")) {
        OGG_SetPaused(true);
    } else if (!Q_stricmp(sub, "resume")) {
        OGG_SetPaused(false);
    } else if (!Q_stricmp(sub, "reset")) {
        OGG_LoadTrackList();
        if (q1_cls.state == Q1_CA_CONNECTED)
            Q1_CL_RefreshLevelMusic();
    } else if (!Q_stricmp(sub, "loop") && Cmd_Argc() >= 3) {
        Q1_CL_PlayCDTrack(atoi(Cmd_Argv(2)), true);
    } else if (!Q_stricmp(sub, "play") && Cmd_Argc() >= 3) {
        Q1_CL_PlayCDTrack(atoi(Cmd_Argv(2)), false);
    }
}

static void Q1_Music_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: music <trackname|number|stop|pause|resume>\n");
        return;
    }
    const char *arg = Cmd_Argv(1);
    if (!Q_stricmp(arg, "stop") || !Q_stricmp(arg, "off") || !strcmp(arg, "0")) {
        Q1_CL_StopCDTrack();
        return;
    }
    if (!Q_stricmp(arg, "pause")) {
        OGG_SetPaused(true);
        return;
    }
    if (!Q_stricmp(arg, "resume")) {
        OGG_SetPaused(false);
        return;
    }
    OGG_PlayTrackByName(arg, true);
}

static void Q1_BgmVolume_Changed(cvar_t *self)
{
    if (!self) return;
    float v = Q_clipf(self->value, 0.0f, 1.0f);
    OGG_SyncVolumeFromLegacy(v);
    if (v <= 0.0f) {
        Q1_CL_StopCDTrack();
    } else if (!OGG_IsPlaying() && q1_cls.state == Q1_CA_CONNECTED) {
        Q1_CL_RefreshLevelMusic();
    }
}

static void H2_BgmType_Changed(cvar_t *self)
{
    (void)self;
    if (q1_cls.state == Q1_CA_CONNECTED) {
        Q1_CL_RefreshLevelMusic();
    }
}

static void Q1_LiquidAlpha_Changed(cvar_t *self)
{
    static float prev_vals[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    int idx = -1;
    if (self == q1_r_wateralpha)      idx = 0;
    else if (self == q1_r_lavaalpha)  idx = 1;
    else if (self == q1_r_slimealpha) idx = 2;
    else if (self == q1_r_telealpha)  idx = 3;
    if (idx >= 0) {
        if (fabsf(self->value - prev_vals[idx]) < 1e-4f) {
            return;
        }
        prev_vals[idx] = self->value;
    }
    if (q1_cls.state == Q1_CA_CONNECTED && q1_cl.model_names[1][0]) {
        Q1_CL_ReloadMapMedia();
    }
}

static void Q1_Overbright_Changed(cvar_t *self)
{
    (void)self;
    cvar_t *mw = Cvar_FindVar("gl_modulate_world");
    if (mw && mw->changed) mw->changed(mw);
    cvar_t *me = Cvar_FindVar("gl_modulate_entities");
    if (me && me->changed) me->changed(me);
}

static void Q1_PixelArt_Changed(cvar_t *self)
{
    if (!self) return;
    Cvar_Set("r_texture_filter",
             self->integer ? "GL_NEAREST_MIPMAP_LINEAR" : "GL_LINEAR_MIPMAP_LINEAR");
}

static void Q1_RenderScale_Changed(cvar_t *self)
{
    if (!self) return;
    float sc = Q_clipf(self->value, 1.0f, 8.0f);
    if (sc <= 1.01f) {
        Cvar_Set("r_resolutionscale", "0");
        Cvar_Set("r_resolutionscale_fixedscale_w", "1.0");
        Cvar_Set("r_resolutionscale_fixedscale_h", "1.0");
    } else {
        float inv = Q_clipf(1.0f / sc, 0.125f, 1.0f);
        Cvar_Set("r_resolutionscale_fixedscale_w", va("%.4f", inv));
        Cvar_Set("r_resolutionscale_fixedscale_h", va("%.4f", inv));
        Cvar_Set("r_resolutionscale", "1");
    }
}

static void Q1_ConScale_Changed(cvar_t *self)
{
    if (!self) return;
    float sc = self->value;
    if (sc <= 0.0f) {
        Cvar_Set("con_scale", "0");
    } else {
        Cvar_Set("con_scale", va("%.3f", Q_clipf(sc, 0.5f, 8.0f)));
    }
}

static void Q1_Load24Bit_Changed(cvar_t *self)
{
    if (!self) return;
    cvar_t *ov = Cvar_FindVar("r_override_textures");
    if (ov && (ov->integer != 0) != (self->integer != 0)) {
        Cvar_SetByVar(ov, self->integer ? "1" : "0", FROM_CODE);
    }
}

static void Q1_MD5_Changed(cvar_t *self)
{
    if (!self) return;
    const char *v = self->integer ? "1" : "0";
    if (Cvar_FindVar("gl_md5_use")) {
        Cvar_Set("gl_md5_use", v);
    }
    if (Cvar_FindVar("vk_md5_use")) {
        Cvar_Set("vk_md5_use", v);
    }
    for (int i = 0; i < Q1_MAX_SCOREBOARD; i++) {
        Q1_CL_InvalidatePlayerSkin(i);
    }
}

static void Q1_DemoSetSpeed_f(void)
{
    double cur_spd = Com_GameIsQW() ? QW_CL_DemoGetSpeed()
                   : (Com_GameIsHexenWorld() ? HW_CL_DemoGetSpeed()
                   : (q1_cls.demo_speed > 0.0 ? q1_cls.demo_speed : 1.0));
    if (Cmd_Argc() < 2) {
        Com_Printf("demo_setspeed: current speed is %.2fx (usage: demo_setspeed <0.05..16.0>)\n", cur_spd);
        return;
    }
    double spd = atof(Cmd_Argv(1));
    if (spd < 0.05) spd = 0.05;
    if (spd > 16.0) spd = 16.0;
    if (Com_GameIsQW()) {
        QW_CL_DemoSetSpeed(spd);
    } else if (Com_GameIsHexenWorld()) {
        HW_CL_DemoSetSpeed(spd);
    } else {
        q1_cls.demo_speed = spd;
    }
    Com_Printf("Demo playback speed set to %.2fx\n", spd);
}

static void Q1_DemoPause_f(void)
{
    if (!Q1_CL_IsDemoPlayback()) {
        Com_Printf("Not playing a demo.\n");
        return;
    }
    if (Com_GameIsQW()) {
        QW_CL_DemoPauseToggle();
        Com_Printf("Demo playback %s.\n", QW_CL_DemoIsPaused() ? "paused" : "resumed");
    } else if (Com_GameIsHexenWorld()) {
        HW_CL_DemoPauseToggle();
        Com_Printf("Demo playback %s.\n", HW_CL_DemoIsPaused() ? "paused" : "resumed");
    } else {
        q1_cls.demo_paused = !q1_cls.demo_paused;
        Com_Printf("Demo playback %s.\n", q1_cls.demo_paused ? "paused" : "resumed");
    }
}

static void Q1_DemoSeek_f(void)
{
    if (Cmd_Argc() < 2) {
        double cur_t = q1_cl.time, total_t = q1_cls.demo_end_time;
        Q1_CL_GetDemoBarInfo(NULL, NULL, NULL, &cur_t, &total_t);
        Com_Printf("Usage: demo_seek <seconds> (current %.2fs / end %.2fs)\n", cur_t, total_t);
        return;
    }
    double target = atof(Cmd_Argv(1));
    if (Q1_CL_DemoSeek(target)) {
        double cur_t = q1_cl.time;
        Q1_CL_GetDemoBarInfo(NULL, NULL, NULL, &cur_t, NULL);
        Com_Printf("Demo seeked to %.2fs.\n", cur_t);
    }
}

static void Q1_DemoRewind_f(void)
{
    double delta = (Cmd_Argc() >= 2) ? atof(Cmd_Argv(1)) : 5.0;
    if (Q1_CL_DemoRewind(delta)) {
        double cur_t = q1_cl.time;
        Q1_CL_GetDemoBarInfo(NULL, NULL, NULL, &cur_t, NULL);
        Com_Printf("Demo rewound to %.2fs.\n", cur_t);
    }
}

static void Q1_DemoFF_f(void)
{
    double delta = (Cmd_Argc() >= 2) ? atof(Cmd_Argv(1)) : 5.0;
    if (delta <= 0.0) delta = 5.0;
    double cur_t = q1_cl.time;
    Q1_CL_GetDemoBarInfo(NULL, NULL, NULL, &cur_t, NULL);
    if (Q1_CL_DemoSeek(cur_t + delta)) {
        Q1_CL_GetDemoBarInfo(NULL, NULL, NULL, &cur_t, NULL);
        Com_Printf("Demo fast-forwarded to %.2fs.\n", cur_t);
    }
}

static void Q1_DemoStep_f(void)
{
    int delta = (Cmd_Argc() >= 2) ? atoi(Cmd_Argv(1)) : 1;
    if (delta == 0) delta = 1;
    Q1_CL_DemoStep(delta);
}

static void Q1_DemoSpeed_f(void)
{
    if (Cmd_Argc() < 2) {
        Q1_DemoSetSpeed_f();
        return;
    }
    const char *arg = Cmd_Argv(1);
    if (!Q_stricmp(arg, "faster") || !Q_stricmp(arg, "+")) {
        Q1_CL_DemoAdjustSpeed(true);
    } else if (!Q_stricmp(arg, "slower") || !Q_stricmp(arg, "-")) {
        Q1_CL_DemoAdjustSpeed(false);
    } else if (!Q_stricmp(arg, "reset")) {
        if (Com_GameIsQW()) {
            QW_CL_DemoSetSpeed(1.0);
        } else if (Com_GameIsHexenWorld()) {
            HW_CL_DemoSetSpeed(1.0);
        } else {
            q1_cls.demo_speed = 1.0;
        }
        Com_Printf("Demo playback speed reset to 1.00x\n");
    } else {
        Q1_DemoSetSpeed_f();
    }
}

static void Q1_SList_f(void)
{
    bool query_lan = true;
    bool query_master = false;
    if (Cmd_Argc() >= 2) {
        const char *mode = Cmd_Argv(1);
        if (!Q_stricmp(mode, "internet") || !Q_stricmp(mode, "master")) {
            query_lan = false;
            query_master = true;
        } else if (!Q_stricmp(mode, "all")) {
            query_lan = true;
            query_master = true;
        }
    }
    Com_Printf("Searching for Quake servers (%s)...\n",
               (query_lan && query_master) ? "LAN + master" : (query_master ? "master" : "LAN"));
    Q1_SList_SetConsolePrint(true);
    Q1_SList_Refresh(query_lan, query_master);
}

static void Q1_MenuMain_f(void)         { Q1_Menu_Open(0); }
static void Q1_MenuSinglePlayer_f(void) { Q1_Menu_Open(1); }
static void Q1_MenuLoad_f(void)         { Q1_Menu_Open(2); }
static void Q1_MenuSave_f(void)         { Q1_Menu_Open(3); }
static void Q1_MenuMultiplayer_f(void)  { Q1_Menu_Open(4); }
static void Q1_MenuSetup_f(void)        { Q1_Menu_Open(5); }
static void Q1_MenuOptions_f(void)      { Q1_Menu_Open(6); }
static void Q1_MenuKeys_f(void)         { Q1_Menu_Open(7); }
static void Q1_MenuVideo_f(void)        { Q1_Menu_Open(8); }
static void Q1_MenuHelp_f(void)         { Q1_Menu_Open(9); }
static void Q1_MenuQuit_f(void)         { Q1_Menu_Open(10); }
static void Q1_MenuJoin_f(void)         { Q1_Menu_Open(11); }
static void Q1_MenuMods_f(void)         { Q1_Menu_Open(13); }
static void Q1_MenuMaps_f(void)         { Q1_Menu_Open(14); }
static void Q1_ReloadPalette_f(void)
{
    bool ok = Q1_Palette_Reload();
    {
        extern uint32_t d_8to24table[256];
        memcpy(d_8to24table, Q1_Palette_RGBA_Opaque(), sizeof(d_8to24table));
    }
    Q1_Wad_ShutdownDefault();
    Q1_CL_RegisterMedia();
    Com_Printf("Reloaded Quake 1 palette.lmp (%s) and colormap.lmp (%s).\n",
               ok ? "loaded" : "fallback",
               Q1_Colormap_IsLoaded() ? "loaded" : "default 224-254");
}

static void Q1_RemasteredAudio_Changed(cvar_t *self)
{
    (void)self;
    if (q1_cl_initialized && Com_GameIsQ1RE()) {
        Cbuf_AddText(&cmd_buffer, "snd_restart\n");
    }
}

static void Q1_ToggleMenu_f(void)
{
    if (Q1_Menu_IsOpen()) Q1_Menu_Close();
    else Q1_Menu_Open(0);
}

void Q1_CL_Init(void)
{
    if (q1_cl_initialized) return;

    memset(&q1_cls, 0, sizeof(q1_cls));
    memset(&q1_cl, 0, sizeof(q1_cl));
    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.demonum = -1;
    SZ_InitWrite(&q1_cls.message, q1_cls.message_buf, sizeof(q1_cls.message_buf));

    q1_cl_name        = Cvar_Get("_cl_name", "player", CVAR_ARCHIVE);
    q1_cl_color       = Cvar_Get("_cl_color", "0", CVAR_ARCHIVE);
    q1_viewsize       = Cvar_Get("viewsize", "100", CVAR_ARCHIVE);
    q1_fov            = Cvar_Get("fov", "90", CVAR_ARCHIVE);
    q1_crosshair      = Cvar_Get("crosshair", "1", CVAR_ARCHIVE);
    q1_v_kickroll     = Cvar_Get("v_kickroll", "0.6", 0);
    q1_v_kickpitch    = Cvar_Get("v_kickpitch", "0.6", 0);
    q1_v_kicktime     = Cvar_Get("v_kicktime", "0.5", 0);
    q1_cl_bob         = Cvar_Get("cl_bob", "0.02", CVAR_ARCHIVE);
    q1_cl_bobcycle    = Cvar_Get("cl_bobcycle", "0.6", CVAR_ARCHIVE);
    q1_cl_bobup       = Cvar_Get("cl_bobup", "0.5", CVAR_ARCHIVE);
    q1_cl_rollangle   = Cvar_Get("cl_rollangle", "2.0", 0);
    q1_cl_rollspeed   = Cvar_Get("cl_rollspeed", "200", 0);
    q1_r_drawviewmodel= Cvar_Get("r_drawviewmodel", "1", CVAR_ARCHIVE);
    q1_r_lerpmodels   = Cvar_Get("r_lerpmodels", "1", CVAR_ARCHIVE);
    q1_v_contentblend = Cvar_Get("v_contentblend", "1", CVAR_ARCHIVE);
    q1_v_damagecshift = Cvar_Get("v_damagecshift", "1", CVAR_ARCHIVE);
    q1_v_bonusflash   = Cvar_Get("v_bonusflash", "1", CVAR_ARCHIVE);
    q1_chase_active   = Cvar_Get("chase_active", "0", 0);
    q1_chase_back     = Cvar_Get("chase_back", "100", 0);
    q1_chase_up       = Cvar_Get("chase_up", "16", 0);
    q1_chase_right    = Cvar_Get("chase_right", "0", 0);
    q1_chase_smooth   = Cvar_Get("chase_smooth", "1", CVAR_ARCHIVE);

    /* Ensure standard Q1 & community mod cvars exist so retail/AD configs run cleanly */
    Cvar_Get("gamma", "1", CVAR_ARCHIVE);
    Cvar_Get("volume", "0.7", CVAR_ARCHIVE);
    cvar_t *ov = Cvar_FindVar("ogg_volume");
    q1_bgmvolume       = Cvar_Get("bgmvolume", ov ? va("%.3f", ov->value) : "1", CVAR_ARCHIVE);
    q1_bgmvolume->changed = Q1_BgmVolume_Changed;
    if ((q1_bgmvolume->flags & CVAR_MODIFIED) && (!ov || !(ov->flags & CVAR_MODIFIED))) {
        OGG_SyncVolumeFromLegacy(q1_bgmvolume->value);
    } else if (ov) {
        Cvar_SetValue(q1_bgmvolume, ov->value, FROM_CODE);
    }
    if (Com_GameIsHexen2Family()) {
        cvar_t *bgmtype = Cvar_Get("bgmtype", "cd", CVAR_ARCHIVE);
        bgmtype->changed = H2_BgmType_Changed;
    }
    Cvar_Get("cl_backspeed", "200", CVAR_ARCHIVE);
    Cvar_Get("showram", "1", 0);
    Cvar_Get("showturtle", "0", 0);
    Cvar_Get("showpause", "1", 0);
    Cvar_Get("scr_conspeed", "300", 0);
    Cvar_Get("scr_centertime", "2", 0);
    q1_scr_conscale    = Cvar_Get("scr_conscale", "0", CVAR_ARCHIVE);
    q1_scr_conscale->changed = Q1_ConScale_Changed;
    Cvar_Get("scr_menuscale", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_sbarscale", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_usekfont", Com_GameIsQ1RE() ? "1" : "0", CVAR_ARCHIVE);
    Cvar_Get("scr_sbarstyle", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_showspeed", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_showtimer", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_showstats", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_showmapname", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_intermission_mapname", "0", CVAR_ARCHIVE);
    Cvar_Get("scr_showloading", "1", CVAR_ARCHIVE);
    q1_r_speeds        = Cvar_Get("r_speeds", "0", 0);
    q1_r_ringalpha     = Cvar_Get("r_ringalpha", "0", CVAR_ARCHIVE);
    q1_cl_bobmodel     = Cvar_Get("cl_bobmodel", "0", CVAR_ARCHIVE);
    q1_cl_gunx         = Cvar_Get("cl_gunx", "0", CVAR_ARCHIVE);
    q1_cl_guny         = Cvar_Get("cl_guny", "0", CVAR_ARCHIVE);
    q1_cl_gunz         = Cvar_Get("cl_gunz", "0", CVAR_ARCHIVE);
    q1_crosshair_image = Cvar_Get("crosshair_image", "", CVAR_ARCHIVE);
    q1_r_md5           = Cvar_Get("r_q1_md5", "1", CVAR_ARCHIVE);
    q1_r_md5->changed  = Q1_MD5_Changed;
    Q1_MD5_Changed(q1_r_md5);
    Cvar_Get("cl_q1_master", "dpmaster.deathmask.net", CVAR_ARCHIVE);
    Cvar_Get("cl_nocsqc", "0", CVAR_ARCHIVE);
    q1_scr_sbaralpha   = Cvar_Get("scr_sbaralpha", "1", CVAR_ARCHIVE);
    q1_gl_overbright   = Cvar_Get("gl_overbright", "1", CVAR_ARCHIVE);
    q1_gl_overbright->changed = Q1_Overbright_Changed;
    q1_r_wateralpha    = Cvar_Get("r_wateralpha", "1", CVAR_ARCHIVE);
    q1_r_lavaalpha     = Cvar_Get("r_lavaalpha", "1", CVAR_ARCHIVE);
    q1_r_slimealpha    = Cvar_Get("r_slimealpha", "1", CVAR_ARCHIVE);
    q1_r_telealpha     = Cvar_Get("r_telealpha", "1", CVAR_ARCHIVE);
    q1_r_unvised_water = Cvar_Get("r_q1_unvised_water", "0", CVAR_ARCHIVE);
    q1_r_wateralpha->changed    = Q1_LiquidAlpha_Changed;
    q1_r_lavaalpha->changed     = Q1_LiquidAlpha_Changed;
    q1_r_slimealpha->changed    = Q1_LiquidAlpha_Changed;
    q1_r_telealpha->changed     = Q1_LiquidAlpha_Changed;
    q1_r_unvised_water->changed = Q1_LiquidAlpha_Changed;
    {
        cvar_t *ov = Cvar_FindVar("r_override_textures");
        const char *def24 = (ov && !ov->integer) ? "0" : "1";
        q1_gl_load24bit = Cvar_Get("gl_load24bit", def24, CVAR_ARCHIVE);
        q1_gl_load24bit->changed = Q1_Load24Bit_Changed;
        if (!q1_gl_load24bit->integer && ov && ov->integer) {
            Cvar_SetByVar(ov, "0", FROM_CODE);
        }
    }
    q1_r_skyfog        = Cvar_Get("r_skyfog", "0.5", CVAR_ARCHIVE);
    q1_r_waterwarp     = Cvar_Get("r_waterwarp", "1", CVAR_ARCHIVE);
    q1_r_pixelart      = Cvar_Get("r_q1_pixelart", "1", CVAR_ARCHIVE);
    q1_r_pixelart->changed = Q1_PixelArt_Changed;
    q1_r_dither        = Cvar_Get("r_dither", "0", CVAR_ARCHIVE);
    q1_r_scale         = Cvar_Get("r_scale", "1", CVAR_ARCHIVE);
    q1_r_scale->changed = Q1_RenderScale_Changed;
    q1_r_dlight_shadows = Cvar_Get("q1_r_dlight_shadows", "0", CVAR_ARCHIVE);
    q1_r_part_rain     = Cvar_Get("r_part_rain", "1", CVAR_ARCHIVE);
    q1_r_maxparticles  = Cvar_Get("r_maxparticles", "16384", CVAR_ARCHIVE);
    Cvar_Get("r_wadtextures", "1", CVAR_ARCHIVE);
    {
        cvar_t *rem_audio = Cvar_Get("s_q1_remastered_audio", "1", CVAR_ARCHIVE);
        rem_audio->changed = Q1_RemasteredAudio_Changed;
    }
    q1_ambient_level   = Cvar_Get("ambient_level", "0.3", CVAR_ARCHIVE);
    q1_ambient_fade    = Cvar_Get("ambient_fade", "100", CVAR_ARCHIVE);
    Cvar_Get("gl_flashblend", "0", CVAR_ARCHIVE);
    Cvar_Get("r_useportalculling", "0", 0);
    Cvar_Get("cl_beams_polygons", "0", 0);
    Cvar_Get("r_noshadow_list", "", 0);

    cvar_t *name_cvar = Cvar_FindVar("name");
    if (name_cvar) {
        name_cvar->changed = Q1_NameCvar_Changed;
        if (name_cvar->string[0] && strcmp(name_cvar->string, "unnamed") != 0) {
            Cvar_SetByVar(q1_cl_name, name_cvar->string, FROM_CODE);
        }
    }

    /* Override Q2 commands with Q1 equivalents when Q1 profile is active */
    Cmd_RemoveCommand("cmd");
    Cmd_RemoveCommand("connect");
    Cmd_RemoveCommand("disconnect");
    Cmd_RemoveCommand("reconnect");
    Cmd_RemoveCommand("record");
    Cmd_RemoveCommand("stop");
    Cmd_RemoveCommand("demo");
    Cmd_RemoveCommand("menu_main");
    Cmd_RemoveCommand("togglemenu");

    Cmd_AddCommand("cmd", Q1_Cmd_f);
    Cmd_AddCommand("connect", Q1_Connect_f);
    Cmd_AddCommand("disconnect", Q1_Disconnect_f);
    Cmd_AddCommand("reconnect", Q1_Reconnect_f);
    Cmd_AddCommand("playdemo", Q1_PlayDemo_f);
    Cmd_AddCommand("demo", Q1_PlayDemo_f);
    Cmd_AddCommand("q1_timedemo", Q1_TimeDemo_f);
    Cmd_AddCommand("record", Q1_Record_f);
    Cmd_AddCommand("stop", Q1_Stop_f);
    Cmd_AddCommand("startdemos", Q1_StartDemos_f);
    Cmd_AddCommand("demos", Q1_Demos_f);
    Cmd_RemoveCommand("demo_pause");
    Cmd_RemoveCommand("demo_step");
    Cmd_RemoveCommand("demo_speed");
    Cmd_RemoveCommand("demo_rewind");
    Cmd_RemoveCommand("demo_ff");
    Cmd_AddCommand("demo_setspeed", Q1_DemoSetSpeed_f);
    Cmd_AddCommand("demo_pause", Q1_DemoPause_f);
    Cmd_AddCommand("demo_togglepause", Q1_DemoPause_f);
    Cmd_AddCommand("demo_seek", Q1_DemoSeek_f);
    Cmd_AddCommand("demo_rewind", Q1_DemoRewind_f);
    Cmd_AddCommand("demo_ff", Q1_DemoFF_f);
    Cmd_AddCommand("demo_step", Q1_DemoStep_f);
    Cmd_AddCommand("demo_speed", Q1_DemoSpeed_f);
    Cmd_AddCommand("slist", Q1_SList_f);
    Cmd_AddCommand("bf", Q1_Bf_f);
    Cmd_AddCommand("v_cshift", Q1_VCshift_f);
    Cmd_AddCommand("+showscores", Q1_ShowScoresDown_f);
    Cmd_AddCommand("-showscores", Q1_ShowScoresUp_f);
    Cmd_RemoveCommand("fog");
    Cmd_RemoveCommand("heightfog");
    Cmd_RemoveCommand("sky");
    Cmd_RemoveCommand("cd");
    Cmd_RemoveCommand("music");
    Cmd_AddCommand("entities", Q1_Entities_f);
    Cmd_AddCommand("stuffcmds", Q1_StuffCmds_f);
    Cmd_AddCommand("fog", Q1_Fog_f);
    Cmd_AddCommand("heightfog", Q1_HeightFog_f);
    Cmd_AddCommand("sky", Q1_Sky_f);
    Cmd_AddCommand("cd", Q1_CD_f);
    Cmd_AddCommand("music", Q1_Music_f);
    Cmd_AddCommand("help", Q1_MenuHelp_f);
    Cmd_AddCommand("menu_main", Q1_MenuMain_f);
    Cmd_AddCommand("menu_singleplayer", Q1_MenuSinglePlayer_f);
    Cmd_AddCommand("menu_load", Q1_MenuLoad_f);
    Cmd_AddCommand("menu_save", Q1_MenuSave_f);
    Cmd_AddCommand("menu_multiplayer", Q1_MenuMultiplayer_f);
    Cmd_AddCommand("menu_setup", Q1_MenuSetup_f);
    Cmd_AddCommand("menu_options", Q1_MenuOptions_f);
    Cmd_AddCommand("menu_keys", Q1_MenuKeys_f);
    Cmd_AddCommand("menu_video", Q1_MenuVideo_f);
    Cmd_AddCommand("menu_quit", Q1_MenuQuit_f);
    Cmd_AddCommand("menu_join", Q1_MenuJoin_f);
    Cmd_AddCommand("menu_mods", Q1_MenuMods_f);
    Cmd_AddCommand("menu_maps", Q1_MenuMaps_f);
    Cmd_AddCommand("togglemenu", Q1_ToggleMenu_f);
    Cmd_AddCommand("q1_reloadpalette", Q1_ReloadPalette_f);
    Cmd_AddCommand("reloadpalette", Q1_ReloadPalette_f);

    Q1_Sbar_Init();
    Q1_Menu_Init();
    if (Com_GameIsHexen2Family()) {
        H2_CL_InitEffects();
        H2_Sbar_Init();
    }
    Q1_SList_Init();
    Q1_EffectInfo_LoadFromVFS();
    Q1_Loc_LoadFromVFS();
    Q1_CL_RegisterMedia();
    Q1_CL_InstallEnhancedFXHooks();

    if (Com_GameIsQW() || Com_GameIsHexenWorld()) {
        Cmd_RemoveCommand("cmd");
        Cmd_RemoveCommand("reconnect");
        Cmd_RemoveCommand("color");
        Cmd_RemoveCommand("say");
        Cmd_RemoveCommand("say_team");
        Cmd_RemoveCommand("kill");
        Cmd_RemoveCommand("pause");
        Cmd_AddCommand("say", Q1_Cmd_ForwardToServer);
        Cmd_AddCommand("say_team", Q1_Cmd_ForwardToServer);
        Cmd_AddCommand("kill", Q1_Cmd_ForwardToServer);
        Cmd_AddCommand("pause", Q1_Cmd_ForwardToServer);
        if (Com_GameIsHexenWorld()) {
            HW_CL_Init();
        } else {
            QW_CL_Init();
        }
    }

    q1_cl_initialized = true;
}

bool Q1_CL_GetAudioMapName(char *out, size_t out_sz)
{
    if (!out || !out_sz)
        return false;
    out[0] = '\0';
    if (!q1_cl.worldmodel || !q1_cl.model_names[1][0])
        return false;
    const char *base = COM_SkipPath(q1_cl.model_names[1]);
    COM_StripExtension(out, base, out_sz);
    return out[0] != '\0';
}

bool Q1_CL_AudioLineTrace(const vec3_t start, const vec3_t end,
                          float *out_fraction, vec3_t out_endpos,
                          bool *out_startsolid, bool *out_sky)
{
    if (out_fraction) *out_fraction = 1.0f;
    if (out_endpos && end) VectorCopy(end, out_endpos);
    if (out_startsolid) *out_startsolid = false;
    if (out_sky) *out_sky = false;

    if (!q1_cl.worldmodel || !q1_cl.worldmodel->q1_data ||
        q1_cl.worldmodel->q1_data->num_submodels <= 0 ||
        !q1_cl.worldmodel->q1_data->submodels)
        return false;

    const q1_hull_t *hull = &q1_cl.worldmodel->q1_data->submodels[0].hulls[0];
    if (!hull->clipnodes || !hull->planes)
        return false;

    q1_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    tr.allsolid = true;
    VectorCopy(end, tr.endpos);

    Q1_SV_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start, end, &tr);
    if (out_fraction) *out_fraction = tr.fraction;
    if (out_endpos) VectorCopy(tr.endpos, out_endpos);
    if (out_startsolid) *out_startsolid = tr.startsolid || tr.allsolid;

    if (out_sky && tr.fraction < 1.0f && q1_cl.worldmodel->nodes) {
        const mleaf_t *leaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, tr.endpos);
        if (leaf) {
            int idx = (int)(leaf - q1_cl.worldmodel->leafs);
            if (idx >= 0 && idx < q1_cl.worldmodel->numleafs &&
                q1_cl.worldmodel->q1_data->leaf_contents &&
                q1_cl.worldmodel->q1_data->leaf_contents[idx] == Q1_CONTENTS_SKY) {
                *out_sky = true;
            }
        }
    }
    return true;
}

int Q1_CL_AudioPointContents(const vec3_t point)
{
    if (!q1_cl.worldmodel || !q1_cl.worldmodel->nodes || !q1_cl.worldmodel->q1_data ||
        !q1_cl.worldmodel->q1_data->leaf_contents)
        return 0;

    const mleaf_t *leaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, point);
    if (!leaf)
        return 0;
    int idx = (int)(leaf - q1_cl.worldmodel->leafs);
    if (idx < 0 || idx >= q1_cl.worldmodel->numleafs)
        return 0;
    int c = q1_cl.worldmodel->q1_data->leaf_contents[idx];
    if (c == Q1_CONTENTS_SLIME || c == Q1_CONTENTS_LAVA)
        return 2;
    if (c == Q1_CONTENTS_WATER)
        return 1;
    return 0;
}

bool Q1_CL_IsListenerUnderwater(void)
{
    if (!Q1_CL_IsActive())
        return false;
    return Q1_CL_AudioPointContents(q1_cl.refdef_vieworg) != 0;
}

static bool q1_fx_trace_ray(const float start[3], const float end[3], cl_fx_trace_hit_t *out_hit)
{
    if (!out_hit)
        return false;
    memset(out_hit, 0, sizeof(*out_hit));
    out_hit->fraction = 1.0f;
    VectorCopy(end, out_hit->endpos);

    if (!q1_cl.worldmodel || !q1_cl.worldmodel->q1_data ||
        q1_cl.worldmodel->q1_data->num_submodels <= 0 ||
        !q1_cl.worldmodel->q1_data->submodels)
        return false;

    const q1_hull_t *hull = &q1_cl.worldmodel->q1_data->submodels[0].hulls[0];
    if (!hull->clipnodes || !hull->planes)
        return false;

    q1_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    tr.allsolid = true;
    VectorCopy(end, tr.endpos);

    Q1_SV_RecursiveHullCheck(hull, hull->firstclipnode, 0.0f, 1.0f, start, end, &tr);
    if (tr.fraction < 1.0f && !tr.startsolid) {
        out_hit->hit = true;
        out_hit->fraction = tr.fraction;
        VectorCopy(tr.endpos, out_hit->endpos);
        VectorCopy(tr.plane.normal, out_hit->normal);
        if (VectorLength(out_hit->normal) < 0.01f) {
            VectorSubtract(start, end, out_hit->normal);
            if (VectorNormalize(out_hit->normal) < 0.01f)
                VectorSet(out_hit->normal, 0.0f, 0.0f, 1.0f);
        }
        return true;
    }
    return false;
}

static bool q1_fx_sample_baked_light(const float origin[3], float out_rgb[3])
{
    if (!q1_cl.worldmodel || !out_rgb)
        return false;
    R_LightPoint(origin, out_rgb);
    return true;
}

static uint32_t q1_fx_resolve_palette_rgba(int32_t color_index_or_direct)
{
    if (color_index_or_direct < 0)
        return ((uint32_t)(color_index_or_direct & 0x00FFFFFF) | 0xFF000000u);
    const uint32_t *pal = Q1_Palette_RGBA_Opaque();
    return pal[color_index_or_direct & 255];
}

static bool q1_fx_is_submerged(const float origin[3])
{
    return Q1_CL_AudioPointContents(origin) != 0;
}

static uint32_t q1_fx_liquid_contents(const float origin[3])
{
    if (!q1_cl.worldmodel || !q1_cl.worldmodel->nodes || !q1_cl.worldmodel->q1_data ||
        !q1_cl.worldmodel->q1_data->leaf_contents)
        return 0u;
    const mleaf_t *leaf = BSP_PointLeaf(q1_cl.worldmodel->nodes, origin);
    if (!leaf)
        return 0u;
    int idx = (int)(leaf - q1_cl.worldmodel->leafs);
    if (idx < 0 || idx >= q1_cl.worldmodel->numleafs)
        return 0u;
    int c = q1_cl.worldmodel->q1_data->leaf_contents[idx];
    if (c == Q1_CONTENTS_LAVA)  return CONTENTS_LAVA;
    if (c == Q1_CONTENTS_SLIME) return CONTENTS_SLIME;
    if (c == Q1_CONTENTS_WATER) return CONTENTS_WATER;
    return 0u;
}

static void q1_fx_spawn_blood_decal(const float origin[3], const float normal[3],
                                    const float vel[3], r_blood_decal_style_t style,
                                    uint32_t flags, float scale, const float baked_light[3])
{
    R_BloodDecals_Add(origin, normal, vel, style, flags, scale, (float)q1_cl.time, baked_light);
}

static void q1_fx_add_liquid_ripple(const float origin[3], float radius, float strength)
{
    R_LiquidRipples_Add(origin, radius, strength, (float)q1_cl.time);
}

static void Q1_CL_InstallEnhancedFXHooks(void)
{
    cl_fx_runtime_hooks_t hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.trace_ray = q1_fx_trace_ray;
    hooks.sample_baked_light = q1_fx_sample_baked_light;
    hooks.resolve_palette_rgba = q1_fx_resolve_palette_rgba;
    hooks.is_submerged = q1_fx_is_submerged;
    hooks.spawn_blood_decal = q1_fx_spawn_blood_decal;
    hooks.add_liquid_ripple = q1_fx_add_liquid_ripple;
    CL_EnhancedFX_SetRuntimeHooks(&hooks);
    CL_LiquidSplash_SetPointContentsHook(q1_fx_liquid_contents);
}

bool Q1_CL_GetEntitySnapshotVelocity(int entnum, vec3_t out_vel)
{
    VectorClear(out_vel);
    if (!Q1_CL_IsActive() || !q1_cl.entities || entnum <= 0 || entnum >= q1_cl.num_entities)
        return false;

    const q1_cl_entity_t *ent = &q1_cl.entities[entnum];
    if (ent->forcelink)
        return false;

    double dt = q1_cl.mtime[0] - q1_cl.mtime[1];
    if (dt < 0.005 || dt > 0.25)
        dt = 0.05;

    vec3_t delta;
    VectorSubtract(ent->msg_origins[0], ent->msg_origins[1], delta);
    float dist = VectorLength(delta);
    if (dist > 256.0f || dist < 1e-4f)
        return false;

    float inv_dt = (float)(1.0 / dt);
    VectorScale(delta, inv_dt, out_vel);
    float speed = VectorLength(out_vel);
    if (speed > 4000.0f)
        VectorScale(out_vel, 4000.0f / speed, out_vel);
    return true;
}

float Q1_CL_GetEntitySoundRadius(int entnum)
{
    if (!Q1_CL_IsActive() || !q1_cl.entities || entnum <= 0 || entnum >= q1_cl.num_entities)
        return 0.0f;

    const q1_cl_entity_t *ent = &q1_cl.entities[entnum];
    int mi = ent->modelindex;
    if (mi <= 0 || mi >= Q1_MAX_MODELS || q1_cl.model_names[mi][0] != '*')
        return 0.0f;
    if (!q1_cl.worldmodel || !q1_cl.worldmodel->q1_data || !q1_cl.worldmodel->q1_data->submodels)
        return 0.0f;

    int sub = atoi(q1_cl.model_names[mi] + 1);
    if (sub <= 0 || sub >= q1_cl.worldmodel->q1_data->num_submodels)
        return 0.0f;

    const q1_submodel_t *sm = &q1_cl.worldmodel->q1_data->submodels[sub];
    float dx = sm->maxs[0] - sm->mins[0];
    float dy = sm->maxs[1] - sm->mins[1];
    float dz = sm->maxs[2] - sm->mins[2];
    float avg = (dx + dy + dz) / 3.0f;
    if (avg < 32.0f)
        return 0.0f;
    return Q_clipf(avg * 0.25f, 8.0f, 64.0f);
}

void Q1_CL_Shutdown(void)
{
    if (!q1_cl_initialized) return;

    if (Com_GameIsQW()) {
        QW_CL_Shutdown();
    } else if (Com_GameIsHexenWorld()) {
        HW_CL_Shutdown();
    }
    Q1_CL_Disconnect();
    Q1_CSQC_Shutdown();
    Q1_SList_Shutdown();
    Q1_Wad_ShutdownDefault();
    Z_Freep(&q1_render_ents);
    q1_render_ents_cap = 0;
    Z_Freep(&q1_render_parts);
    q1_render_parts_cap = 0;
    Z_Freep(&q1_cl.particles);
    q1_cl.particles_cap = 0;
    q1_cl_initialized = false;
}
