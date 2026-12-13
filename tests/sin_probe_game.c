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
 * Clean-room synthetic SiN Game API v14 probe module (exporting GetGameApi).
 *
 * Used strictly by developer/CI tests to exercise the fnTech2 SiN proxy, RBSP
 * world & inline bmodels, .swl textures, .def/.sbm/.sam models & animations,
 * bone queries, fulltrace hit-locations, alias tables, .mus soundtrack, HUD,
 * pmove, demos, and save/load round-trips on real SiN map/model assets.
 */

#include "shared/shared.h"
#include "shared/sin_game.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROBE_MAX_EDICTS    512
#define PROBE_SAVE_MAGIC    0x53494E50u

typedef struct {
    sin_edict_t base;
    char        classname[64];
    int         anim_frames;
    float       yaw_speed;
} probe_edict_t;

typedef struct {
    sin_gclient_t base;
    bool          connected;
    vec3_t        origin;
    vec3_t        angles;
    int           health;
    int           armor_head;
    int           armor_body;
    int           armor_legs;
    int           clip_ammo;
    int           reserve_ammo;
    int           marker_value;
} probe_client_t;

static sin_game_import_t    gi;
static sin_game_export_t    globals;
static probe_edict_t        g_edicts[PROBE_MAX_EDICTS];
static probe_client_t       g_clients[4];

static vec3_t               g_spawn_origin = { 0.0f, 0.0f, 32.0f };
static vec3_t               g_spawn_angles = { 0.0f, 0.0f, 0.0f };
static int                  g_frame_count = 0;
static int                  g_surface_count = 0;
static int                  g_view_weapon_idx = 0;
static int                  g_view_weapon_anim = 0;
static int                  g_selected_icon_idx = 0;
static char                 g_level_name[64];

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (gi.dprintf)
        gi.dprintf("%s", msg);
}

q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (gi.error)
        gi.error("%s", msg);
    abort();
}

static probe_edict_t *probe_alloc_edict(void)
{
    for (int i = 5; i < PROBE_MAX_EDICTS; i++) {
        if (!g_edicts[i].base.inuse) {
            memset(&g_edicts[i], 0, sizeof(g_edicts[i]));
            g_edicts[i].base.inuse = 1;
            g_edicts[i].base.s.number = i;
            g_edicts[i].base.s.scale = 1.0f;
            g_edicts[i].base.s.alpha = 1.0f;
            if (i + 1 > globals.num_edicts)
                globals.num_edicts = i + 1;
            return &g_edicts[i];
        }
    }
    return NULL;
}

static bool probe_parse_token(const char **cursor, char *out, size_t out_size)
{
    const char *s = *cursor;
    while (*s && (unsigned char)*s <= ' ')
        s++;
    if (!*s) {
        *cursor = s;
        out[0] = '\0';
        return false;
    }

    size_t len = 0;
    if (*s == '"') {
        s++;
        while (*s && *s != '"') {
            if (len + 1 < out_size)
                out[len++] = *s;
            s++;
        }
        if (*s == '"')
            s++;
    } else {
        while (*s && (unsigned char)*s > ' ' && *s != '{' && *s != '}') {
            if (len + 1 < out_size)
                out[len++] = *s;
            s++;
        }
        if (len == 0 && (*s == '{' || *s == '}')) {
            if (out_size > 1)
                out[len++] = *s;
            s++;
        }
    }

    out[len] = '\0';
    *cursor = s;
    return true;
}

static void probe_spawn_showcase_prop(const char *classname, const char *model_path,
                                      const vec3_t pos, float yaw, float scale, float yaw_speed)
{
    int midx = gi.modelindex(model_path);
    if (midx <= 0 || !gi.IsModel(midx))
        return;

    probe_edict_t *e = probe_alloc_edict();
    if (!e)
        return;

    Q_strlcpy(e->classname, classname, sizeof(e->classname));
    VectorCopy(pos, e->base.s.origin);
    VectorCopy(pos, e->base.s.old_origin);
    VectorSet(e->base.s.angles, 0.0f, yaw, 0.0f);
    e->base.s.scale = scale;
    e->base.s.alpha = 1.0f;
    e->base.solid = SIN_SOLID_BBOX;
    e->base.svflags = SIN_SVF_SHOOTABLE;
    gi.setmodel(&e->base, model_path);

    vec3_t mins, maxs;
    gi.CalculateBounds(midx, scale, mins, maxs);
    VectorCopy(mins, e->base.mins);
    VectorCopy(maxs, e->base.maxs);

    int anim = gi.Anim_NumForName(midx, "idle1");
    if (anim < 0)
        anim = gi.Anim_NumForName(midx, "stand_idle");
    if (anim < 0)
        anim = 0;
    e->base.s.anim = anim;
    e->base.s.frame = 0;
    e->anim_frames = gi.Anim_NumFrames(midx, anim);
    e->yaw_speed = yaw_speed;
    gi.linkentity(&e->base);
}

static void probe_run_abi_self_checks(void)
{
    int nsurf = gi.Surf_NumSurfaces();
    sin_csurface_t *surfs = gi.Surf_Surfaces();
    uint16_t crc = gi.CalcCRC((const unsigned char *)"123456789", 9);

    gi.GlobalAlias_Clear();
    gi.GlobalAlias_Add("probe_alias", "models/10mm.def", 1.0f);
    const char *ga = gi.GlobalAlias_FindRandom("probe_alias");

    int gun_idx = gi.modelindex("models/view_asrifle.def");
    int num_anims = gun_idx > 0 ? gi.NumAnims(gun_idx) : 0;
    int num_groups = gun_idx > 0 ? gi.NumGroups(gun_idx) : 0;
    int bgrp = -1, btri = -1;
    vec3_t bori = { 0, 0, 0 };
    sin_qboolean_t has_bone = (gun_idx > 0) ? gi.GetBoneInfo(gun_idx, "barrel", &bgrp, &btri, bori) : 0;
    vec3_t btrans[3], bpos = { 0, 0, 0 };
    sin_qboolean_t bone_ok = has_bone
        ? gi.GetBoneTransform(gun_idx, bgrp, btri, bori, 0, 0, 1.0f, btrans, bpos)
        : 0;

    float wav_len = gi.SoundLength("weapons/srifle/open/flipmix1.wav");

    /* Run fulltrace from unobstructed player eye through close-range showcase props */
    int fulltrace_ok = 0;
    float fulltrace_mult = 0.0f;
    for (int i = 5; i < globals.num_edicts; i++) {
        if (g_edicts[i].base.inuse && !strcmp(g_edicts[i].classname, "sin_showcase_prop")) {
            vec3_t start, target, dir, end, zero = { 0, 0, 0 };
            VectorCopy(g_spawn_origin, start);
            start[2] += 48.0f;
            VectorCopy(g_edicts[i].base.s.origin, target);
            target[2] += 42.0f;
            VectorSubtract(target, start, dir);
            VectorNormalize(dir);
            VectorMA(target, 64.0f, dir, end);
            sin_trace_t tr = gi.fulltrace(start, zero, zero, end, 0.0f, NULL, MASK_SHOT);
            if (tr.intersect.valid) {
                fulltrace_ok = 1;
                fulltrace_mult = tr.intersect.damage_multiplier;
                break;
            }
        }
    }

    gi.dprintf("SIN_PROBE_CHECK: api=%d surfaces=%d create_surfaces=%d surf0=%s crc=0x%04x "
               "gun_anims=%d gun_groups=%d bone=%d/%d galias=%s wav_len=%.3f fulltrace=%d mult=%.2f\n",
               globals.apiversion, nsurf, g_surface_count,
               (surfs && nsurf > 0) ? surfs[0].groupname : "none",
               (unsigned)crc, num_anims, num_groups,
               (int)has_bone, (int)bone_ok,
               ga ? ga : "null", wav_len, fulltrace_ok, fulltrace_mult);
}

static void probe_CreateSurfaces(sin_csurface_t *surfaces, int count)
{
    g_surface_count = count;
    gi.dprintf("SIN_PROBE: CreateSurfaces count=%d first=%s\n",
               count, (surfaces && count > 0) ? surfaces[0].groupname : "none");
}

static void probe_Init(void)
{
    memset(g_edicts, 0, sizeof(g_edicts));
    memset(g_clients, 0, sizeof(g_clients));
    globals.edicts = &g_edicts[0].base;
    globals.edict_size = (int)sizeof(probe_edict_t);
    globals.max_edicts = PROBE_MAX_EDICTS;
    globals.num_edicts = 5;
    gi.dprintf("SIN_PROBE: Init complete (max_edicts=%d)\n", globals.max_edicts);
}

static void probe_Shutdown(void)
{
    gi.dprintf("SIN_PROBE: Shutdown\n");
}

static void probe_SpawnEntities(const char *mapname, const char *entstring, const char *spawnpoint)
{
    (void)spawnpoint;
    Q_strlcpy(g_level_name, mapname ? mapname : "", sizeof(g_level_name));

    memset(g_edicts, 0, sizeof(g_edicts));
    g_edicts[0].base.inuse = 1;
    g_edicts[0].base.s.number = 0;
    g_edicts[0].base.solid = SIN_SOLID_BSP;
    g_edicts[0].base.s.modelindex = 1;
    globals.num_edicts = 5;
    g_frame_count = 0;

    VectorSet(g_spawn_origin, 0.0f, 0.0f, 32.0f);
    VectorSet(g_spawn_angles, 0.0f, 0.0f, 0.0f);
    bool have_spawn = false;

    const char *p = entstring ? entstring : "";
    char tok[256];
    int bmodels_spawned = 0;

    while (probe_parse_token(&p, tok, sizeof(tok))) {
        if (strcmp(tok, "{") != 0)
            continue;

        char classname[64] = "";
        char model[128] = "";
        char sky[64] = "";
        char soundtrack[64] = "";
        char message[128] = "";
        vec3_t origin = { 0, 0, 0 };
        vec3_t angles = { 0, 0, 0 };
        float angle = 0.0f;
        bool has_angles = false;

        while (probe_parse_token(&p, tok, sizeof(tok))) {
            if (strcmp(tok, "}") == 0)
                break;
            char val[256];
            if (!probe_parse_token(&p, val, sizeof(val)))
                break;

            if (!Q_stricmp(tok, "classname"))
                Q_strlcpy(classname, val, sizeof(classname));
            else if (!Q_stricmp(tok, "model"))
                Q_strlcpy(model, val, sizeof(model));
            else if (!Q_stricmp(tok, "sky"))
                Q_strlcpy(sky, val, sizeof(sky));
            else if (!Q_stricmp(tok, "soundtrack"))
                Q_strlcpy(soundtrack, val, sizeof(soundtrack));
            else if (!Q_stricmp(tok, "message"))
                Q_strlcpy(message, val, sizeof(message));
            else if (!Q_stricmp(tok, "origin"))
                sscanf(val, "%f %f %f", &origin[0], &origin[1], &origin[2]);
            else if (!Q_stricmp(tok, "angles")) {
                sscanf(val, "%f %f %f", &angles[0], &angles[1], &angles[2]);
                has_angles = true;
            } else if (!Q_stricmp(tok, "angle"))
                angle = (float)atof(val);
        }

        if (!Q_stricmp(classname, "worldspawn")) {
            if (message[0])
                gi.configstring(SIN_CS_NAME, message);
            if (sky[0])
                gi.configstring(SIN_CS_SKY, sky);
            if (soundtrack[0])
                gi.configstring(SIN_CS_SOUNDTRACK, soundtrack);
        } else if (!Q_stricmp(classname, "info_player_start") && !have_spawn) {
            VectorCopy(origin, g_spawn_origin);
            if (has_angles)
                VectorCopy(angles, g_spawn_angles);
            else
                VectorSet(g_spawn_angles, 0.0f, angle, 0.0f);
            have_spawn = true;
        } else if (model[0] == '*') {
            if (!Q_strncasecmp(classname, "func_door", 9) ||
                !Q_strncasecmp(classname, "func_wall", 9) ||
                !Q_strncasecmp(classname, "func_plat", 9) ||
                !Q_strncasecmp(classname, "func_button", 11) ||
                !Q_strncasecmp(classname, "func_rotating", 13) ||
                !Q_strncasecmp(classname, "func_breakable", 14) ||
                !Q_strncasecmp(classname, "func_glass", 10) ||
                !Q_strncasecmp(classname, "func_train", 10)) {
                probe_edict_t *be = probe_alloc_edict();
                if (be) {
                    Q_strlcpy(be->classname, classname, sizeof(be->classname));
                    VectorCopy(origin, be->base.s.origin);
                    VectorCopy(origin, be->base.s.old_origin);
                    if (has_angles)
                        VectorCopy(angles, be->base.s.angles);
                    else
                        VectorSet(be->base.s.angles, 0.0f, angle, 0.0f);
                    be->base.solid = SIN_SOLID_BSP;
                    gi.setmodel(&be->base, model);
                    gi.linkentity(&be->base);
                    bmodels_spawned++;
                }
            }
        } else if (!Q_stricmp(classname, "Monster_Grunt_AssaultRifle")) {
            probe_spawn_showcase_prop("sin_map_actor", "models/grunt_ass.def", origin, angle, 1.0f, 0.0f);
        } else if (!Q_stricmp(classname, "Monster_Grunt_Shotgun")) {
            probe_spawn_showcase_prop("sin_map_actor", "models/grunt_shtg.def", origin, angle, 1.0f, 0.0f);
        } else if (!Q_stricmp(classname, "Monster_GruntCapt_Shotgun")) {
            probe_spawn_showcase_prop("sin_map_actor", "models/gruntcapt_shtg.def", origin, angle, 1.0f, 0.0f);
        } else if (!Q_stricmp(classname, "Monster_Grunt_RocketLauncher")) {
            probe_spawn_showcase_prop("sin_map_actor", "models/grunt_rckt.def", origin, angle, 1.0f, 0.0f);
        } else if (!Q_stricmp(classname, "Monster_Grunt_Magnum")) {
            probe_spawn_showcase_prop("sin_map_actor", "models/grunt_mag.def", origin, angle, 1.0f, 0.0f);
        } else if (!Q_stricmp(classname, "Neutral_Guard_MuseumShotgun")) {
            probe_spawn_showcase_prop("sin_map_actor", "models/tech_guard_museum.def", origin, angle, 1.0f, 0.0f);
        }
    }

    /* Precache first-person view weapon and HUD selected item icon */
    g_view_weapon_idx = gi.modelindex("models/view_asrifle.def");
    if (g_view_weapon_idx <= 0)
        g_view_weapon_idx = gi.modelindex("models/view_srifle.def");
    g_view_weapon_anim = (g_view_weapon_idx > 0) ? gi.Anim_NumForName(g_view_weapon_idx, "idle1") : 0;
    if (g_view_weapon_anim < 0)
        g_view_weapon_anim = 0;
    g_selected_icon_idx = gi.imageindex("i_ammo_asrifle");

    /* Spawn real SiN .def/.sbm/.sam showcase models right in player's forward sightline */
    vec3_t fwd, right, up;
    AngleVectors(g_spawn_angles, fwd, right, up);
    fwd[2] = 0.0f;
    VectorNormalize(fwd);
    right[2] = 0.0f;
    VectorNormalize(right);

    vec3_t eye, zero = { 0, 0, 0 };
    VectorCopy(g_spawn_origin, eye);
    eye[2] += 52.0f;

    static const struct {
        const char *model;
        float dist;
        float lateral;
        float scale;
        float yaw_speed;
        bool  hover;
    } props[] = {
        { "models/grunt_ass.def", 120.0f, -20.0f, 1.0f,  0.0f, false },
        { "models/pl_blade.def",  140.0f,  36.0f, 1.0f,  0.0f, false },
        { "models/10mm.def",       85.0f,   8.0f, 1.3f, 45.0f, true  },
    };

    for (size_t k = 0; k < q_countof(props); k++) {
        vec3_t target, pos;
        VectorMA(eye, props[k].dist, fwd, target);
        VectorMA(target, props[k].lateral, right, target);
        sin_trace_t los = gi.trace(eye, zero, zero, target, NULL, MASK_SOLID);
        if (los.fraction < 1.0f)
            VectorMA(los.endpos, -24.0f, fwd, pos);
        else
            VectorCopy(target, pos);

        if (!props[k].hover) {
            vec3_t down;
            VectorCopy(pos, down);
            down[2] -= 192.0f;
            sin_trace_t flr = gi.trace(pos, zero, zero, down, NULL, MASK_SOLID);
            if (flr.fraction < 1.0f && !flr.allsolid)
                VectorCopy(flr.endpos, pos);
            else
                pos[2] = g_spawn_origin[2];
        } else {
            pos[2] -= 20.0f;
        }
        probe_spawn_showcase_prop("sin_showcase_prop", props[k].model, pos, g_spawn_angles[1] + 180.0f,
                                  props[k].scale, props[k].yaw_speed);
    }

    gi.dprintf("SIN_PROBE: SpawnEntities map=%s spawn=(%.1f %.1f %.1f) yaw=%.1f bmodels=%d edicts=%d\n",
               g_level_name, g_spawn_origin[0], g_spawn_origin[1], g_spawn_origin[2],
               g_spawn_angles[1], bmodels_spawned, globals.num_edicts);

    probe_run_abi_self_checks();
}

static void probe_sync_client_state(sin_edict_t *ent, probe_client_t *cl)
{
    sin_player_state_t *ps = &cl->base.ps;
    ps->pmove.pm_type = SIN_PM_NORMAL;
    ps->pmove.gravity = 800;
    ps->pmove.origin[0] = (int16_t)(cl->origin[0] * 8.0f);
    ps->pmove.origin[1] = (int16_t)(cl->origin[1] * 8.0f);
    ps->pmove.origin[2] = (int16_t)(cl->origin[2] * 8.0f);
    VectorCopy(cl->angles, ps->viewangles);
    VectorSet(ps->viewoffset, 0.0f, 0.0f, (float)SIN_STAND_EYE_HEIGHT);
    ps->fov = 90.0f;

    ps->stats[SIN_STAT_HEALTH]          = (int16_t)cl->health;
    ps->stats[SIN_STAT_ARMOR_HEAD]      = (int16_t)cl->armor_head;
    ps->stats[SIN_STAT_ARMOR_BODY]      = (int16_t)cl->armor_body;
    ps->stats[SIN_STAT_ARMOR_LEGS]      = (int16_t)cl->armor_legs;
    ps->stats[SIN_STAT_ARMOR]           = (int16_t)(cl->armor_head + cl->armor_body + cl->armor_legs);
    ps->stats[SIN_STAT_CLIPAMMO]        = (int16_t)cl->clip_ammo;
    ps->stats[SIN_STAT_AMMO]            = (int16_t)cl->reserve_ammo;
    ps->stats[SIN_STAT_SELECTED_ICON]   = (int16_t)g_selected_icon_idx;
    ps->stats[SIN_STAT_SELECTED_AMOUNT] = 3;
    ps->stats[SIN_STAT_POWERUPTIMER]    = 15;
    ps->stats[SIN_STAT_EXITSIGN]        = 1;

    VectorCopy(cl->origin, ent->s.origin);
    VectorCopy(cl->angles, ent->s.angles);
    ent->s.gunmodelindex = g_view_weapon_idx;
    ent->s.gunanim = g_view_weapon_anim;
    ent->s.gunframe = 0;
}

static sin_qboolean_t probe_ClientConnect(sin_edict_t *ent, const char *userinfo)
{
    (void)userinfo;
    int idx = (int)(((byte *)ent - (byte *)globals.edicts) / globals.edict_size) - 1;
    if (idx < 0 || idx >= 4)
        return 0;

    probe_client_t *cl = &g_clients[idx];
    memset(cl, 0, sizeof(*cl));
    cl->connected = true;
    cl->health = 100;
    cl->armor_head = 25;
    cl->armor_body = 35;
    cl->armor_legs = 15;
    cl->clip_ammo = 30;
    cl->reserve_ammo = 120;
    cl->marker_value = 4242;
    ent->client = &cl->base;
    return 1;
}

static void probe_ClientBegin(sin_edict_t *ent, sin_qboolean_t loadgame)
{
    int idx = (int)(((byte *)ent - (byte *)globals.edicts) / globals.edict_size) - 1;
    if (idx < 0 || idx >= 4)
        return;

    probe_client_t *cl = &g_clients[idx];
    ent->inuse = 1;
    ent->s.number = idx + 1;
    ent->solid = SIN_SOLID_BBOX;
    VectorSet(ent->mins, -16.0f, -16.0f, 0.0f);
    VectorSet(ent->maxs,  16.0f,  16.0f, (float)SIN_STAND_HEIGHT);

    if (!loadgame) {
        VectorCopy(g_spawn_origin, cl->origin);
        VectorCopy(g_spawn_angles, cl->angles);
    }

    probe_sync_client_state(ent, cl);
    gi.linkentity(ent);
    gi.dprintf("SIN_PROBE: ClientBegin idx=%d loadgame=%d marker=%d origin=(%.1f %.1f %.1f)\n",
               idx, (int)loadgame, cl->marker_value, cl->origin[0], cl->origin[1], cl->origin[2]);
}

static void probe_ClientUserinfoChanged(sin_edict_t *ent, const char *userinfo)
{
    (void)ent;
    (void)userinfo;
}

static void probe_ClientDisconnect(sin_edict_t *ent)
{
    ent->inuse = 0;
    ent->client = NULL;
}

static void probe_ClientCommand(sin_edict_t *ent)
{
    (void)ent;
}

static sin_trace_t probe_pm_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
    return gi.trace(start, mins, maxs, end, &g_edicts[1].base, MASK_PLAYERSOLID);
}

static int probe_pm_pointcontents(vec3_t point)
{
    return gi.pointcontents(point);
}

static void probe_ClientThink(sin_edict_t *ent, sin_usercmd_t *cmd)
{
    int idx = (int)(((byte *)ent - (byte *)globals.edicts) / globals.edict_size) - 1;
    if (idx < 0 || idx >= 4)
        return;

    probe_client_t *cl = &g_clients[idx];
    sin_pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.s = cl->base.ps.pmove;
    pm.cmd = *cmd;
    pm.trace = probe_pm_trace;
    pm.pointcontents = probe_pm_pointcontents;
    gi.Pmove(&pm);

    cl->base.ps.pmove = pm.s;
    for (int i = 0; i < 3; i++)
        cl->origin[i] = pm.s.origin[i] * 0.125f;
    VectorCopy(pm.viewangles, cl->angles);
    VectorCopy(pm.viewangles, cl->base.ps.viewangles);
    VectorSet(cl->base.ps.viewoffset, 0.0f, 0.0f, pm.viewheight);
    VectorCopy(cl->origin, ent->s.origin);
    VectorCopy(pm.mins, ent->mins);
    VectorCopy(pm.maxs, ent->maxs);
    gi.linkentity(ent);
}

static void probe_RunFrame(void)
{
    g_frame_count++;
    for (int i = 5; i < globals.num_edicts; i++) {
        probe_edict_t *e = &g_edicts[i];
        if (!e->base.inuse)
            continue;
        if (e->anim_frames > 1)
            e->base.s.frame = (e->base.s.frame + 1) % e->anim_frames;
        if (e->yaw_speed != 0.0f)
            e->base.s.angles[1] = fmodf(e->base.s.angles[1] + e->yaw_speed * SIN_FRAMETIME, 360.0f);
    }
}

static void probe_ServerCommand(void)
{
    const char *cmd = gi.argv(1);
    if (cmd && !Q_stricmp(cmd, "probe_status")) {
        gi.dprintf("SIN_PROBE_STATUS: map=%s frames=%d surfaces=%d health=%d marker=%d\n",
                   g_level_name, g_frame_count, g_surface_count,
                   g_clients[0].health, g_clients[0].marker_value);
    } else if (cmd && !Q_stricmp(cmd, "setview") && gi.argc() >= 6) {
        g_clients[0].origin[0] = (float)atof(gi.argv(2));
        g_clients[0].origin[1] = (float)atof(gi.argv(3));
        g_clients[0].origin[2] = (float)atof(gi.argv(4));
        g_clients[0].angles[0] = (gi.argc() >= 7) ? (float)atof(gi.argv(6)) : 0.0f;
        g_clients[0].angles[1] = (float)atof(gi.argv(5));
        g_clients[0].angles[2] = 0.0f;
        probe_sync_client_state(&g_edicts[1].base, &g_clients[0]);
        gi.linkentity(&g_edicts[1].base);
    }
}

typedef struct {
    uint32_t    magic;
    int32_t     health;
    int32_t     armor_head;
    int32_t     armor_body;
    int32_t     armor_legs;
    int32_t     clip_ammo;
    int32_t     reserve_ammo;
    int32_t     marker_value;
} probe_game_save_t;

typedef struct {
    uint32_t    magic;
    int32_t     frame_count;
    vec3_t      origin;
    vec3_t      angles;
} probe_level_save_t;

static void probe_WriteGame(const char *filename, sin_qboolean_t autosave)
{
    (void)autosave;
    FILE *f = fopen(filename, "wb");
    if (!f)
        return;
    probe_game_save_t s;
    s.magic        = PROBE_SAVE_MAGIC;
    s.health       = g_clients[0].health;
    s.armor_head   = g_clients[0].armor_head;
    s.armor_body   = g_clients[0].armor_body;
    s.armor_legs   = g_clients[0].armor_legs;
    s.clip_ammo    = g_clients[0].clip_ammo;
    s.reserve_ammo = g_clients[0].reserve_ammo;
    s.marker_value = 7777;
    fwrite(&s, sizeof(s), 1, f);
    fclose(f);
    gi.dprintf("SIN_PROBE: WriteGame ok marker=%d\n", s.marker_value);
}

static void probe_ReadGame(const char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (!f)
        return;
    probe_game_save_t s;
    if (fread(&s, sizeof(s), 1, f) == 1 && s.magic == PROBE_SAVE_MAGIC) {
        g_clients[0].health       = s.health;
        g_clients[0].armor_head   = s.armor_head;
        g_clients[0].armor_body   = s.armor_body;
        g_clients[0].armor_legs   = s.armor_legs;
        g_clients[0].clip_ammo    = s.clip_ammo;
        g_clients[0].reserve_ammo = s.reserve_ammo;
        g_clients[0].marker_value = s.marker_value;
        gi.dprintf("SIN_PROBE: ReadGame ok marker=%d health=%d\n", s.marker_value, s.health);
    }
    fclose(f);
}

static void probe_WriteLevel(const char *filename, sin_qboolean_t autosave)
{
    (void)autosave;
    FILE *f = fopen(filename, "wb");
    if (!f)
        return;
    probe_level_save_t s;
    s.magic       = PROBE_SAVE_MAGIC;
    s.frame_count = g_frame_count;
    VectorCopy(g_clients[0].origin, s.origin);
    VectorCopy(g_clients[0].angles, s.angles);
    fwrite(&s, sizeof(s), 1, f);
    fclose(f);
    gi.dprintf("SIN_PROBE: WriteLevel ok frames=%d\n", s.frame_count);
}

static void probe_ReadLevel(const char *filename)
{
    FILE *f = fopen(filename, "rb");
    if (!f)
        return;
    probe_level_save_t s;
    if (fread(&s, sizeof(s), 1, f) == 1 && s.magic == PROBE_SAVE_MAGIC) {
        g_frame_count = s.frame_count;
        VectorCopy(s.origin, g_clients[0].origin);
        VectorCopy(s.angles, g_clients[0].angles);
        probe_sync_client_state(&g_edicts[1].base, &g_clients[0]);
        gi.dprintf("SIN_PROBE: ReadLevel ok frames=%d origin=(%.1f %.1f %.1f)\n",
                   s.frame_count, s.origin[0], s.origin[1], s.origin[2]);
    }
    fclose(f);
}

q_exported sin_game_export_t *GetGameApi(sin_game_import_t *import)
{
    gi = *import;

    memset(&globals, 0, sizeof(globals));
    globals.apiversion            = SIN_GAME_API_VERSION_GOLD;
    globals.Init                  = probe_Init;
    globals.Shutdown              = probe_Shutdown;
    globals.SpawnEntities         = probe_SpawnEntities;
    globals.WriteGame             = probe_WriteGame;
    globals.ReadGame              = probe_ReadGame;
    globals.WriteLevel            = probe_WriteLevel;
    globals.ReadLevel             = probe_ReadLevel;
    globals.ClientConnect         = probe_ClientConnect;
    globals.ClientBegin           = probe_ClientBegin;
    globals.ClientUserinfoChanged = probe_ClientUserinfoChanged;
    globals.ClientDisconnect      = probe_ClientDisconnect;
    globals.ClientCommand         = probe_ClientCommand;
    globals.ClientThink           = probe_ClientThink;
    globals.RunFrame              = probe_RunFrame;
    globals.ServerCommand         = probe_ServerCommand;
    globals.CreateSurfaces        = probe_CreateSurfaces;

    return &globals;
}
