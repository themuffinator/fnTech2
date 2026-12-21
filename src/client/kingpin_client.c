/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime (1999) client subsystem:
Protocol 31/32 parser, .dm2 demo record/playback, multi-part MDX entities
and viewmodels, cached actor skin resolution, world fog/flares/juniors,
temp entities, muzzle flashes, entity events, prediction, and HUD rendering.

Informed by black-box interoperability with Kingpin 1.21 and public GPL
reference observations from KMKingpin (GPL-2.0-or-later).

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/liquid_splash.h"
#include "kingpin_client.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/utils.h"
#include "renderer/decals.h"
#include "renderer/liquids.h"
#include "renderer/material.h"
#include "../server/kingpin_proxy/kingpin_proxy.h"
#include "shared/m_flash.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool active;
    int style;
    int type;
    vec3_t pos;
    float size;
} kp_cl_flare_t;

typedef struct {
    bool active;
    vec3_t pos;
    vec3_t color;
    float intensity;
    int style;
} kp_cl_junior_t;

typedef struct {
    char name[MAX_QPATH];
    char model_name[MAX_QPATH];
    qhandle_t model[3]; // head, body, legs
    qhandle_t skin[3];
    qhandle_t weaponmodel[MAX_CLIENTWEAPONMODELS];
} kp_cl_clientinfo_t;

typedef struct {
    kp_net_entity_t baselines[KP_MAX_EDICTS];
    kp_net_entity_t parse_entities[MAX_PARSE_ENTITIES];
    uint32_t num_parse_entities;

    kp_net_entity_t current_ent[KP_MAX_EDICTS];
    kp_net_entity_t prev_ent[KP_MAX_EDICTS];
    int ent_serverframe[KP_MAX_EDICTS];
    vec3_t ent_lerp_origin[KP_MAX_EDICTS];

    kp_net_player_state_t frame_ps[UPDATE_BACKUP];
    uint32_t frame_first_entity[UPDATE_BACKUP];
    int frame_num_entities[UPDATE_BACKUP];
    int frame_number[UPDATE_BACKUP];
    bool frame_valid[UPDATE_BACKUP];

    kp_net_player_state_t current_ps;
    kp_net_player_state_t old_ps;
    int demo_last_server_frame;

    float fog_density;
    float fog_density2;
    vec3_t fog_color;
    vec3_t fog_color2;
    bool fog_set;

    kp_cl_flare_t flares[KP_MAX_LIGHTFLARES];
    kp_cl_junior_t juniors[KP_MAX_JUNIOR_STRINGS];

    qhandle_t actor_skin_cache[KP_MAX_MODELS][256];
    uint8_t actor_skin_tried[KP_MAX_MODELS][256];

    kp_cl_clientinfo_t clientinfo[MAX_CLIENTS];
    kp_cl_clientinfo_t baseclientinfo;

    qhandle_t hud_digits[6][11];
    qhandle_t pic_hman[11]; // h_man00 .. h_man100
    qhandle_t pic_hman_at;
    qhandle_t pic_hman_hold;
    qhandle_t pic_money;
    qhandle_t pic_corona[5];
    unsigned hud_trigger_time;

    qhandle_t sfx_ric[3];
    qhandle_t sfx_spark[3];
    qhandle_t sfx_rockexp;
    qhandle_t sfx_grenexp;
    qhandle_t sfx_watrexp;
    qhandle_t sfx_tin[3];
    qhandle_t sfx_steps[9][4];
    qhandle_t sfx_land[9];
} cl_kp_state_t;

static cl_kp_state_t cl_kp;

static const kp_net_entity_t kp_null_entity;
static const kp_net_player_state_t kp_null_playerstate;

static const char *const kp_hud_digit_names[6][11] = {
    { "hud_0",   "hud_1",   "hud_2",   "hud_3",   "hud_4",   "hud_5",   "hud_6",   "hud_7",   "hud_8",   "hud_9",   "hud_-" },
    { "ghud_0",  "ghud_1",  "ghud_2",  "ghud_3",  "ghud_4",  "ghud_5",  "ghud_6",  "ghud_7",  "ghud_8",  "ghud_9",  "ghud_-" },
    { "hud_0",   "ohud_1",  "ohud_2",  "ohud_3",  "ohud_4",  "ohud_5",  "ohud_6",  "ohud_7",  "ohud_8",  "ohud_9",  "ohud_-" },
    { "rhud_0",  "rhud_1",  "rhud_2",  "rhud_3",  "rhud_4",  "rhud_5",  "rhud_6",  "rhud_7",  "rhud_8",  "rhud_9",  "rhud_-" },
    { "rrhud_0", "rrhud_1", "rrhud_2", "rrhud_3", "rrhud_4", "rrhud_5", "rrhud_6", "rrhud_7", "rrhud_8", "rrhud_9", "rrhud_-" },
    { "yhud_0",  "yhud_1",  "yhud_2",  "yhud_3",  "yhud_4",  "yhud_5",  "yhud_6",  "yhud_7",  "yhud_8",  "yhud_9",  "yhud_-" },
};

static const char *const kp_step_dirs[9] = {
    "actors/player/step pavement",
    "actors/player/step rug",
    "actors/player/step gravel",
    "actors/player/step metal heavy",
    "actors/player/step metal light",
    "actors/player/step tin",
    "actors/player/step marble",
    "actors/player/step wood",
    "actors/player/step water",
};

void CL_KP_ClearState(void)
{
    memset(&cl_kp, 0, sizeof(cl_kp));
    cl_kp.demo_last_server_frame = -1;
}

/* =========================================================================
 * Synthetic Vanilla q2proto_clientcontext initialization
 * Keeps q2proto/ 100% upstream-clean while giving outgoing clc_move /
 * clc_userinfo / clc_stringcmd / unpack_solid exact Vanilla Q2 behavior.
 * ========================================================================= */

static void kp_init_vanilla_q2proto_client(void)
{
    byte synth[32];
    sizebuf_t sb;
    SZ_InitWrite(&sb, synth, sizeof(synth));
    SZ_WriteByte(&sb, svc_serverdata);
    SZ_WriteLong(&sb, PROTOCOL_VERSION_DEFAULT);
    SZ_WriteLong(&sb, cl.servercount);
    SZ_WriteByte(&sb, 0);
    SZ_WriteByte(&sb, 0); // empty gamedir
    SZ_WriteShort(&sb, (int16_t)cl.clientNum);
    SZ_WriteByte(&sb, 0); // empty levelname

    sizebuf_t saved_read = msg_read;
    SZ_InitRead(&msg_read, synth, sb.cursize);

    q2proto_init_clientcontext(&cls.q2proto_ctx);
    q2proto_svc_message_t dummy;
    (void)q2proto_client_read(&cls.q2proto_ctx, Q2PROTO_IOARG_CLIENT_READ, &dummy);

    msg_read = saved_read;
}

/* =========================================================================
 * World Fog, Lightflares, Juniors, and Actor Skin Resolution
 * ========================================================================= */

static void kp_apply_world_fog(void)
{
    cl_fog_params_t params;
    memset(&params, 0, sizeof(params));
    if (cl_kp.fog_density > 0.0f) {
        // Kingpin CS_DENSITY is raw OpenGL GL_EXP density (~0.0005..0.005).
        // fnTech2 OpenGL/Vulkan shaders divide fd.fog.density by 64.
        params.linear.density = Q_clipf(cl_kp.fog_density * 64.0f, 0.0f, 4.0f);
        params.linear.sky_factor = 0.75f;
        VectorCopy(cl_kp.fog_color, params.linear.color);
    }
    V_FogParamsChanged(Q2P_FOG_DENSITY_SKYFACTOR, BIT(0) | BIT(1) | BIT(2), 0, 0, &params, 0);
}

static bool kp_parse_skinfolder_txt(const char *dir, char *head_out, size_t head_cap,
                                    char *body_out, size_t body_cap,
                                    char *legs_out, size_t legs_cap)
{
    char path[MAX_QPATH];
    if (Q_snprintf(path, sizeof(path), "%s/skinfolder.txt", dir) >= (int)sizeof(path)) {
        return false;
    }

    char *buf = NULL;
    int len = FS_LoadFile(path, (void **)&buf);
    if (len <= 0 || !buf) {
        return false;
    }

    Q_strlcpy(head_out, dir, head_cap);
    Q_strlcpy(body_out, dir, body_cap);
    Q_strlcpy(legs_out, dir, legs_cap);

    const char *p = buf;
    int line_idx = 0;
    while (*p && line_idx < 3) {
        char line[MAX_QPATH];
        size_t n = 0;
        while (*p && *p != '\r' && *p != '\n') {
            if (n + 1 < sizeof(line)) {
                line[n++] = *p;
            }
            p++;
        }
        line[n] = '\0';
        while (*p == '\r' || *p == '\n') {
            p++;
        }
        // Trim trailing whitespace/slashes
        while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t' || line[n - 1] == '/' || line[n - 1] == '\\')) {
            line[--n] = '\0';
        }
        if (line[0]) {
            if (line_idx == 0) Q_strlcpy(head_out, line, head_cap);
            else if (line_idx == 1) Q_strlcpy(body_out, line, body_cap);
            else if (line_idx == 2) Q_strlcpy(legs_out, line, legs_cap);
            line_idx++;
        }
    }

    FS_FreeFile(buf);
    return line_idx > 0;
}

static void kp_load_clientinfo_into(kp_cl_clientinfo_t *kci, clientinfo_t *ci, const char *s)
{
    memset(kci, 0, sizeof(*kci));
    if (ci) {
        memset(ci, 0, sizeof(*ci));
        ci->skm_skinnum = -1;
    }

    if (!s) {
        s = "";
    }

    char name[MAX_QPATH] = "unnamed";
    char rest[MAX_QPATH * 2] = "";
    const char *bs = strchr(s, '\\');
    if (bs) {
        size_t nlen = (size_t)(bs - s);
        if (nlen >= sizeof(name)) {
            nlen = sizeof(name) - 1;
        }
        memcpy(name, s, nlen);
        name[nlen] = '\0';
        Q_strlcpy(rest, bs + 1, sizeof(rest));
    } else if (s[0]) {
        Q_strlcpy(name, s, sizeof(name));
    }

    Q_strlcpy(kci->name, name, sizeof(kci->name));
    if (ci) {
        Q_strlcpy(ci->name, name, sizeof(ci->name));
    }

    char model_name[MAX_QPATH] = "male_thug";
    char skin_part[MAX_QPATH] = "001 001 001";
    if (rest[0]) {
        const char *slash = strchr(rest, '/');
        if (!slash) {
            slash = strchr(rest, '\\');
        }
        if (slash) {
            size_t mlen = (size_t)(slash - rest);
            if (mlen > 0 && mlen < sizeof(model_name)) {
                memcpy(model_name, rest, mlen);
                model_name[mlen] = '\0';
            }
            if (slash[1]) {
                Q_strlcpy(skin_part, slash + 1, sizeof(skin_part));
            }
        } else {
            Q_strlcpy(model_name, rest, sizeof(model_name));
        }
    }

    char skins[3][16] = { "001", "001", "001" };
    {
        const char *p = skin_part;
        for (int idx = 0; idx < 3; idx++) {
            const char *tok = COM_Parse(&p);
            if (tok && tok[0]) {
                Q_strlcpy(skins[idx], tok, sizeof(skins[idx]));
            }
        }
    }

    char pdir[MAX_QPATH];
    Q_snprintf(pdir, sizeof(pdir), "players/%s", model_name);
    char head_dir[MAX_QPATH], body_dir[MAX_QPATH], legs_dir[MAX_QPATH];
    if (!kp_parse_skinfolder_txt(pdir, head_dir, sizeof(head_dir),
                                 body_dir, sizeof(body_dir),
                                 legs_dir, sizeof(legs_dir))) {
        Q_strlcpy(head_dir, pdir, sizeof(head_dir));
        Q_strlcpy(body_dir, pdir, sizeof(body_dir));
        Q_strlcpy(legs_dir, pdir, sizeof(legs_dir));
    }

    static const char *const part_names[3] = { "head", "body", "legs" };
    const char *skin_dirs[3] = { head_dir, body_dir, legs_dir };
    char path[MAX_QPATH];

    for (int i = 0; i < 3; i++) {
        Q_snprintf(path, sizeof(path), "players/%s/%s.mdx", model_name, part_names[i]);
        kci->model[i] = R_RegisterModel(path);
        if (!kci->model[i]) {
            // Demo and fallback: use models/actors/thug/ parts when players/<model>/ is absent
            Q_snprintf(path, sizeof(path), "models/actors/thug/%s.mdx", part_names[i]);
            kci->model[i] = R_RegisterModel(path);
        }

        Q_snprintf(path, sizeof(path), "%s/%s_%s.tga", skin_dirs[i], part_names[i], skins[i]);
        kci->skin[i] = FS_FileExists(path) ? R_RegisterSkin(path) : 0;
        if (!kci->skin[i]) {
            Q_snprintf(path, sizeof(path), "%s/%s_001.tga", skin_dirs[i], part_names[i]);
            kci->skin[i] = FS_FileExists(path) ? R_RegisterSkin(path) : 0;
        }
        if (!kci->skin[i]) {
            Q_snprintf(path, sizeof(path), "models/actors/thug/%s_%s.tga", part_names[i], skins[i]);
            kci->skin[i] = FS_FileExists(path) ? R_RegisterSkin(path) : 0;
        }
        if (!kci->skin[i]) {
            Q_snprintf(path, sizeof(path), "models/actors/thug/%s_001.tga", part_names[i]);
            kci->skin[i] = FS_FileExists(path) ? R_RegisterSkin(path) : 0;
        }
    }

    for (int i = 0; i < cl.numWeaponModels && i < MAX_CLIENTWEAPONMODELS; i++) {
        const char *wm = cl.weaponModels[i];
        if (!wm[0] || !strcmp(wm, "weapon.md2")) {
            wm = "w_pipe.mdx";
        }
        Q_snprintf(path, sizeof(path), "players/%s/%s", model_name, wm);
        kci->weaponmodel[i] = R_RegisterModel(path);
        if (!kci->weaponmodel[i]) {
            Q_snprintf(path, sizeof(path), "players/male_thug/%s", wm);
            kci->weaponmodel[i] = R_RegisterModel(path);
        }
    }

    Q_strlcpy(kci->model_name, model_name, sizeof(kci->model_name));
    if (ci) {
        Q_strlcpy(ci->model_name, model_name, sizeof(ci->model_name));
        Q_strlcpy(ci->skin_name, skin_part, sizeof(ci->skin_name));
        ci->model = kci->model[1] ? kci->model[1] : kci->model[0];
        ci->skin = kci->skin[1] ? kci->skin[1] : kci->skin[0];
        ci->weaponmodel[0] = kci->weaponmodel[0];
    }
}

void CL_KP_LoadClientinfo(int player, const char *s)
{
    if (player < 0 || player >= MAX_CLIENTS) {
        kp_load_clientinfo_into(&cl_kp.baseclientinfo, &cl.baseclientinfo, s);
        return;
    }
    kp_load_clientinfo_into(&cl_kp.clientinfo[player], &cl.clientinfo[player], s);
}

static qhandle_t kp_try_register_skin(const char *path)
{
    if (!path || !path[0]) {
        return 0;
    }
    if (!FS_FileExists(path)) {
        return 0;
    }
    return R_RegisterSkin(path);
}

static qhandle_t kp_resolve_actor_skin(int modelindex, uint8_t skinnum, int part_idx)
{
    if (modelindex <= 0 || modelindex >= KP_MAX_MODELS) {
        return 0;
    }

    if (cl_kp.actor_skin_tried[modelindex][skinnum]) {
        return cl_kp.actor_skin_cache[modelindex][skinnum];
    }
    cl_kp.actor_skin_tried[modelindex][skinnum] = 1;

    const char *cs_skins = cl.configstrings[KP_CS_MODELSKINS + modelindex];
    const char *mod_name = cl.configstrings[KP_CS_MODELS + modelindex];
    if (!cs_skins || !cs_skins[0] || !mod_name || !mod_name[0]) {
        return 0;
    }

    // If CS_MODELSKINS holds a direct texture path (contains '/' or '.'), load directly
    if (strchr(cs_skins, '/') || strchr(cs_skins, '.')) {
        qhandle_t h = kp_try_register_skin(cs_skins);
        cl_kp.actor_skin_cache[modelindex][skinnum] = h;
        return h;
    }

    int base_ofs = (int)skinnum - ((int)skinnum % 3);
    int pain = (int)skinnum % 3;
    size_t cs_len = strlen(cs_skins);
    if (base_ofs < 0 || (size_t)base_ofs >= cs_len) {
        return 0;
    }

    char code[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < 3 && (size_t)(base_ofs + i) < cs_len; i++) {
        code[i] = cs_skins[base_ofs + i];
    }
    if (!code[0]) {
        return 0;
    }

    char stripped[MAX_QPATH];
    COM_StripExtension(stripped, mod_name, sizeof(stripped));

    const char *pain_sfx = (pain == 1) ? "p1" : (pain == 2 ? "p2" : "");
    char candidate[MAX_QPATH];
    qhandle_t h = 0;

    // 1. Direct <model_noext>_<code>[p1|p2].tga
    if (pain_sfx[0]) {
        Q_snprintf(candidate, sizeof(candidate), "%s_%s%s.tga", stripped, code, pain_sfx);
        h = kp_try_register_skin(candidate);
    }
    if (!h) {
        Q_snprintf(candidate, sizeof(candidate), "%s_%s.tga", stripped, code);
        h = kp_try_register_skin(candidate);
    }

    // 2. Actor-family fallback directories (Kingpin shares skins across actor variants)
    if (!h && !Q_strncasecmp(stripped, "models/actors/", 14)) {
        static const char *const thug_parts[3]  = { "thug/head",  "thug/legs",  "thug/body" };
        static const char *const bitch_parts[3] = { "bitch/head", "bitch/legs", "bitch/body" };
        static const char *const runt_parts[3]  = { "runt/head",  "thug/legs",  "runt/body" };
        const char *fallback_base = NULL;
        int pid = (part_idx >= 0 && part_idx < 3) ? part_idx : 0;
        if (strstr(stripped, "/head")) pid = 0;
        else if (strstr(stripped, "/legs")) pid = 1;
        else if (strstr(stripped, "/body")) pid = 2;

        if (strstr(stripped, "/shorty/") || strstr(stripped, "/runt/")) {
            fallback_base = runt_parts[pid];
        } else if (strstr(stripped, "/thug/") || strstr(stripped, "/punk/") ||
                   strstr(stripped, "/bum_sit/") || strstr(stripped, "/thug_sit/") ||
                   strstr(stripped, "/bartender/") || strstr(stripped, "/pawn_")) {
            fallback_base = thug_parts[pid];
        } else if (strstr(stripped, "/whore/") || strstr(stripped, "/bitch/")) {
            fallback_base = bitch_parts[pid];
        }

        if (fallback_base) {
            if (pain_sfx[0]) {
                Q_snprintf(candidate, sizeof(candidate), "models/actors/%s_%s%s.tga",
                           fallback_base, code, pain_sfx);
                h = kp_try_register_skin(candidate);
            }
            if (!h) {
                Q_snprintf(candidate, sizeof(candidate), "models/actors/%s_%s.tga",
                           fallback_base, code);
                h = kp_try_register_skin(candidate);
            }
        }

        // 3. Final actor-skin fallback to default variant "001" when a trimmed
        // demo archive omits a specific numbered skin code referenced by a map.
        if (!h) {
            Q_snprintf(candidate, sizeof(candidate), "%s_001.tga", stripped);
            h = kp_try_register_skin(candidate);
        }
        if (!h && fallback_base) {
            Q_snprintf(candidate, sizeof(candidate), "models/actors/%s_001.tga", fallback_base);
            h = kp_try_register_skin(candidate);
        }
    }

    cl_kp.actor_skin_cache[modelindex][skinnum] = h;
    return h;
}

void CL_KP_UpdateConfigstring(int index)
{
    const char *s = cl.configstrings[index];
    if (!s) {
        return;
    }

    if (index == KP_CS_DENSITY) {
        cl_kp.fog_density = Q_atof(s);
        cl_kp.fog_set = true;
        kp_apply_world_fog();
        return;
    }
    if (index == KP_CS_FOGVAL) {
        vec3_t c = { 0, 0, 0 };
        if (sscanf(s, "%f %f %f", &c[0], &c[1], &c[2]) == 3) {
            VectorCopy(c, cl_kp.fog_color);
            cl_kp.fog_set = true;
            kp_apply_world_fog();
        }
        return;
    }
    if (index == KP_CS_DENSITY2) {
        cl_kp.fog_density2 = Q_atof(s);
        return;
    }
    if (index == KP_CS_FOGVAL2) {
        vec3_t c = { 0, 0, 0 };
        if (sscanf(s, "%f %f %f", &c[0], &c[1], &c[2]) == 3) {
            VectorCopy(c, cl_kp.fog_color2);
        }
        return;
    }
    if (index == KP_CS_SKY) {
        if (cls.state >= ca_precached && s[0]) {
            vec3_t axis = { 0, 0, 0 };
            R_SetSky(s, 0.0f, 1, axis);
        }
        return;
    }
    if (index >= KP_CS_MODELSKINS && index < KP_CS_MODELSKINS + KP_MAX_MODELS) {
        int midx = index - KP_CS_MODELSKINS;
        memset(cl_kp.actor_skin_tried[midx], 0, sizeof(cl_kp.actor_skin_tried[midx]));
        memset(cl_kp.actor_skin_cache[midx], 0, sizeof(cl_kp.actor_skin_cache[midx]));
        return;
    }
    if (index >= KP_CS_LIGHTFLARES && index < KP_CS_LIGHTFLARES + KP_MAX_LIGHTFLARES) {
        int slot = index - KP_CS_LIGHTFLARES;
        kp_cl_flare_t *fl = &cl_kp.flares[slot];
        memset(fl, 0, sizeof(*fl));
        if (s[0]) {
            if (sscanf(s, "%d %d %f %f %f %f",
                       &fl->style, &fl->type,
                       &fl->pos[0], &fl->pos[1], &fl->pos[2],
                       &fl->size) == 6) {
                fl->active = true;
            }
        }
        return;
    }
    if (index >= KP_CS_JUNIORS && index < KP_CS_JUNIORS + KP_MAX_JUNIOR_STRINGS) {
        int slot = index - KP_CS_JUNIORS;
        kp_cl_junior_t *jr = &cl_kp.juniors[slot];
        memset(jr, 0, sizeof(*jr));
        if (s[0]) {
            int ix = 0, iy = 0, iz = 0, inten = 0, style = 0;
            float r = 1.0f, g = 1.0f, b = 1.0f;
            if (sscanf(s, "%d %d %d %f %f %f %d %d",
                       &ix, &iy, &iz, &r, &g, &b, &inten, &style) >= 7) {
                jr->pos[0] = (float)ix;
                jr->pos[1] = (float)iy;
                jr->pos[2] = (float)iz;
                jr->color[0] = r;
                jr->color[1] = g;
                jr->color[2] = b;
                jr->intensity = (float)inten;
                jr->style = style;
                jr->active = true;
            }
        }
        return;
    }
    if (index >= KP_CS_PLAYERSKINS && index < KP_CS_PLAYERSKINS + MAX_CLIENTS) {
        if (cls.state >= ca_precached) {
            CL_KP_LoadClientinfo(index - KP_CS_PLAYERSKINS, s);
        }
        return;
    }
}

void CL_KP_RegisterTEntSounds(void)
{
    cl_kp.sfx_ric[0] = S_RegisterSound("weapons/ric1.wav");
    cl_kp.sfx_ric[1] = S_RegisterSound("weapons/ric2.wav");
    cl_kp.sfx_ric[2] = S_RegisterSound("weapons/ric3.wav");
    cl_kp.sfx_spark[0] = S_RegisterSound("world/spark5.wav");
    cl_kp.sfx_spark[1] = S_RegisterSound("world/spark6.wav");
    cl_kp.sfx_spark[2] = S_RegisterSound("world/spark7.wav");
    cl_kp.sfx_rockexp = S_RegisterSound("world/explosion1.wav");
    cl_kp.sfx_grenexp = S_RegisterSound("world/explosion2.wav");
    cl_kp.sfx_watrexp = S_RegisterSound("weapons/xpld_wat.wav");
    cl_kp.sfx_tin[0] = S_RegisterSound("weapons/bullethit_tin.wav");
    cl_kp.sfx_tin[1] = S_RegisterSound("weapons/bullethit_tin2.wav");
    cl_kp.sfx_tin[2] = S_RegisterSound("weapons/bullethit_tin3.wav");

    for (int mat = 0; mat < 9; mat++) {
        char path[MAX_QPATH];
        for (int i = 0; i < 4; i++) {
            Q_snprintf(path, sizeof(path), "%s/step%d.wav", kp_step_dirs[mat], i + 1);
            cl_kp.sfx_steps[mat][i] = S_RegisterSound(path);
        }
        Q_snprintf(path, sizeof(path), "%s/land1.wav", kp_step_dirs[mat]);
        cl_kp.sfx_land[mat] = S_RegisterSound(path);
    }
}

void CL_KP_TouchPics(void)
{
    for (int c = 0; c < 6; c++) {
        for (int d = 0; d < 11; d++) {
            cl_kp.hud_digits[c][d] = R_RegisterPic(kp_hud_digit_names[c][d]);
        }
    }
    for (int i = 0; i <= 10; i++) {
        char name[32];
        Q_snprintf(name, sizeof(name), "h_man%02d", i * 10);
        cl_kp.pic_hman[i] = R_RegisterPic(name);
    }
    cl_kp.pic_hman_at = R_RegisterPic("h_man_at");
    cl_kp.pic_hman_hold = R_RegisterPic("H_Man_hold");
    cl_kp.pic_money = R_RegisterPic("h_money");

    cl_kp.pic_corona[0] = R_RegisterSprite("sprites/corona.tga");
    cl_kp.pic_corona[1] = R_RegisterSprite("sprites/corona_r.tga");
    cl_kp.pic_corona[2] = R_RegisterSprite("sprites/corona_g.tga");
    cl_kp.pic_corona[3] = R_RegisterSprite("sprites/corona_b.tga");
    cl_kp.pic_corona[4] = R_RegisterSprite("sprites/corona_a.tga");
}

void CL_KP_PrepRefresh(void)
{
    memset(cl_kp.actor_skin_tried, 0, sizeof(cl_kp.actor_skin_tried));
    memset(cl_kp.actor_skin_cache, 0, sizeof(cl_kp.actor_skin_cache));

    CL_KP_TouchPics();

    // Parse initial fog, sky, lightflares, and directional lights from configstrings
    CL_KP_UpdateConfigstring(KP_CS_DENSITY);
    CL_KP_UpdateConfigstring(KP_CS_FOGVAL);
    CL_KP_UpdateConfigstring(KP_CS_DENSITY2);
    CL_KP_UpdateConfigstring(KP_CS_FOGVAL2);

    const char *sky = cl.configstrings[KP_CS_SKY];
    if (sky && sky[0]) {
        vec3_t axis = { 0, 0, 0 };
        R_SetSky(sky, 0.0f, 1, axis);
    }

    for (int i = 0; i < KP_MAX_LIGHTFLARES; i++) {
        CL_KP_UpdateConfigstring(KP_CS_LIGHTFLARES + i);
    }
    for (int i = 0; i < KP_MAX_JUNIOR_STRINGS; i++) {
        CL_KP_UpdateConfigstring(KP_CS_JUNIORS + i);
    }

    for (int i = 0; i < MAX_CLIENTS; i++) {
        const char *pskin = cl.configstrings[KP_CS_PLAYERSKINS + i];
        if (pskin && pskin[0]) {
            CL_KP_LoadClientinfo(i, pskin);
        }
    }
    CL_KP_LoadClientinfo(-1, "unnamed\\male_thug/001 001 001");
}

/* =========================================================================
 * Temporary Entities, Muzzle Flashes, and Entity Events
 * Verified byte-for-byte against Kingpin SDK v1.21 wire writes.
 * ========================================================================= */

static void kp_read_pos(vec3_t out)
{
    out[0] = (float)MSG_ReadShort() * (1.0f / 8.0f);
    out[1] = (float)MSG_ReadShort() * (1.0f / 8.0f);
    out[2] = (float)MSG_ReadShort() * (1.0f / 8.0f);
}

static void kp_read_dir(vec3_t out)
{
    int b = MSG_ReadByte();
    if (b >= 0 && b < NUMVERTEXNORMALS) {
        VectorCopy(bytedirs[b], out);
    } else {
        VectorSet(out, 0.0f, 0.0f, 1.0f);
    }
}

static void kp_spawn_fire_particles(const vec3_t pos, int count, float spread)
{
    for (int i = 0; i < count; i++) {
        cparticle_t *p = CL_AllocParticle();
        if (!p) {
            return;
        }
        p->time = cl.time;
        p->color = 0xe0 + (Q_rand() & 7);
        p->org[0] = pos[0] + crand() * spread;
        p->org[1] = pos[1] + crand() * spread;
        p->org[2] = pos[2] + frand() * spread;
        p->vel[0] = crand() * 18.0f;
        p->vel[1] = crand() * 18.0f;
        p->vel[2] = 24.0f + frand() * 36.0f;
        p->accel[0] = p->accel[1] = 0.0f;
        p->accel[2] = 15.0f;
        p->alpha = 0.85f;
        p->alphavel = -1.2f - frand() * 0.6f;
        p->scale = 2.0f + frand() * 2.0f;
    }
}

static void kp_parse_temp_entity(bool seeking)
{
    int type = MSG_ReadByte();
    vec3_t pos, pos2, dir;
    int cnt, color, r;

    switch (type) {
    case KP_TE_BLOOD: {
        // Kingpin G_combat.c: WritePosition(origin), WriteByte(damage)
        kp_read_pos(pos);
        int dmg = MSG_ReadByte();
        if (!seeking) {
            VectorSet(dir, 0.0f, 0.0f, 1.0f);
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLOOD, 0xe8, Q_clip(dmg * 3, 6, 40), 0);
            else
                CL_ParticleEffect(pos, dir, 0xe8, Q_clip(dmg * 3, 6, 40));
        }
        break;
    }

    case KP_TE_GUNSHOT:
    case KP_TE_GUNSHOT_VISIBLE:
    case KP_TE_SPARKS:
    case KP_TE_BULLET_SPARKS:
    case KP_TE_METAL_SPARKS:
    case KP_TE_IMPACT:
    case KP_TE_IMPACT_CONCUSSION:
        kp_read_pos(pos);
        kp_read_dir(dir);
        if (!seeking) {
            int pcol = (type == KP_TE_GUNSHOT || type == KP_TE_GUNSHOT_VISIBLE) ? 0x00 : 0xe0;
            int pcnt = (type == KP_TE_GUNSHOT || type == KP_TE_GUNSHOT_VISIBLE) ? 24 : 10;
            if (R_EnhancedFX_IsEnabled()) {
                CL_EnhancedFX_SpawnImpact(pos, dir,
                    (type == KP_TE_GUNSHOT || type == KP_TE_GUNSHOT_VISIBLE)
                        ? CL_FX_IMPACT_GUNSHOT : CL_FX_IMPACT_SPARKS, pcol, pcnt, 0);
                if (type != KP_TE_SPARKS && type != KP_TE_IMPACT_CONCUSSION)
                    CL_EnhancedFX_StampImpactDecal(pos, dir, R_IMPACT_DECAL_BULLET, NULL);
            } else {
                CL_ParticleEffect(pos, dir, pcol, pcnt);
                if (type != KP_TE_SPARKS && type != KP_TE_IMPACT_CONCUSSION)
                    CL_SmokeAndFlash(pos);
            }
            if (type != KP_TE_SPARKS && type != KP_TE_IMPACT_CONCUSSION) {
                int roll = Q_rand() & 15;
                if (roll >= 1 && roll <= 3 && cl_kp.sfx_ric[roll - 1]) {
                    S_StartSound(pos, 0, 0, cl_kp.sfx_ric[roll - 1], 1.0f, ATTN_NORM, 0.0f);
                }
            }
        }
        break;

    case KP_TE_SHOTGUN:
        kp_read_pos(pos);
        kp_read_dir(dir);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_SHOTGUN, 0x00, 18, 0);
                CL_EnhancedFX_StampImpactDecal(pos, dir, R_IMPACT_DECAL_PELLET, NULL);
            } else {
                CL_ParticleEffect(pos, dir, 0x00, 16);
                CL_SmokeAndFlash(pos);
            }
        }
        break;

    case KP_TE_SCREEN_SPARKS:
    case KP_TE_SHIELD_SPARKS:
    case KP_TE_GREENBLOOD:
    case KP_TE_BLOOD_POOL:
        kp_read_pos(pos);
        kp_read_dir(dir);
        if (!seeking) {
            int pcol = (type == KP_TE_BLOOD_POOL) ? 0xe8 :
                       (type == KP_TE_GREENBLOOD ? 0xd0 : (type == KP_TE_SCREEN_SPARKS ? 0xd0 : 0xb0));
            if (R_EnhancedFX_IsEnabled()) {
                if (type == KP_TE_BLOOD_POOL) {
                    CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLOOD, 0xe8, 28, 2);
                } else if (type == KP_TE_GREENBLOOD) {
                    CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_GREENBLOOD, 0xd0, 24, 0);
                } else {
                    CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_SHIELD, pcol, 24,
                                              type == KP_TE_SHIELD_SPARKS ? 1 : 0);
                }
            } else {
                CL_ParticleEffect(pos, dir, pcol, 24);
            }
        }
        break;

    case KP_TE_SPLASH: {
        static const byte splash_col[7] = { 0x00, 0xe0, 0xb0, 0x50, 0xd0, 0xe0, 0xe8 };
        cnt = MSG_ReadByte();
        kp_read_pos(pos);
        kp_read_dir(dir);
        r = MSG_ReadByte();
        if (!seeking) {
            color = (r >= 0 && r < 7) ? splash_col[r] : 0x00;
            if (R_EnhancedFX_IsEnabled()) {
                if (r == SPLASH_BLUE_WATER || r == SPLASH_BROWN_WATER ||
                    r == SPLASH_SLIME || r == SPLASH_LAVA) {
                    int lkind = (r == SPLASH_LAVA) ? CL_LIQUID_LAVA :
                                (r == SPLASH_SLIME) ? CL_LIQUID_SLIME : CL_LIQUID_WATER;
                    bool brown = (r == SPLASH_BROWN_WATER);
                    float sc = Q_clipf((float)cnt / 24.0f, 0.55f, 1.35f);
                    CL_EnhancedFX_SpawnLiquidSplash(pos, dir, vec3_origin, lkind, brown, sc, false, false);
                    R_LiquidRipples_Add(pos, 64.0f * sc, 0.9f, (float)cl.time * 0.001f);
                } else if (r == SPLASH_BLOOD) {
                    CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLOOD, 0xe8, Q_clip(cnt, 6, 40), 0);
                } else {
                    CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_SPARKS, color, Q_clip(cnt, 4, 40), 0);
                }
            } else {
                CL_ParticleEffect(pos, dir, color, Q_clip(cnt, 1, 40));
            }
            if (r == SPLASH_SPARKS) {
                int s = Q_rand() % 3;
                if (cl_kp.sfx_spark[s]) {
                    S_StartSound(pos, 0, 0, cl_kp.sfx_spark[s], 1.0f, ATTN_STATIC, 0.0f);
                }
            }
        }
        break;
    }

    case KP_TE_LASER_SPARKS:
    case KP_TE_WELDING_SPARKS:
    case KP_TE_TUNNEL_SPARKS:
        cnt = MSG_ReadByte();
        kp_read_pos(pos);
        kp_read_dir(dir);
        color = MSG_ReadByte();
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                cl_fx_impact_kind_t ik = (type == KP_TE_WELDING_SPARKS) ? CL_FX_IMPACT_WELDING : CL_FX_IMPACT_SPARKS;
                int sub = (type == KP_TE_TUNNEL_SPARKS) ? 3 : (type == KP_TE_LASER_SPARKS ? 1 : 0);
                CL_EnhancedFX_SpawnImpact(pos, dir, ik, color, Q_clip(cnt, 4, 64), sub);
            } else {
                CL_ParticleEffect2(pos, dir, color, Q_clip(cnt, 1, 64));
            }
        }
        break;

    case KP_TE_BLASTER:
    case KP_TE_BLUEHYPERBLASTER:
        kp_read_pos(pos);
        kp_read_dir(dir);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                int bcol = (type == KP_TE_BLUEHYPERBLASTER) ? 0xb0 : 0xe0;
                CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLASTER, bcol, 32,
                                          type == KP_TE_BLUEHYPERBLASTER ? 2 : 0);
                CL_EnhancedFX_StampImpactDecal(pos, dir, R_IMPACT_DECAL_BLASTER, NULL);
            } else {
                CL_BlasterParticles(pos, dir);
            }
        }
        break;

    case KP_TE_RAILTRAIL:
        // Kingpin G_WEAPON.C:1418 writes start, end, AND plane normal dir!
        kp_read_pos(pos);
        kp_read_pos(pos2);
        kp_read_dir(dir);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                CL_EnhancedFX_SpawnRailTrail(pos, pos2, false, NULL);
                CL_EnhancedFX_StampRailDecal(pos, pos2, NULL);
            } else {
                CL_DebugTrail(pos, pos2);
            }
        }
        break;

    case KP_TE_EXPLOSION1:
    case KP_TE_EXPLOSION1B:
    case KP_TE_EXPLOSION1C: {
        kp_read_pos(pos);
        kp_read_dir(dir);
        int dmg = MSG_ReadByte();
        (void)MSG_ReadByte(); // fxdensity
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                float escale = Q_clipf(0.85f + (float)dmg * 0.004f, 0.85f, 1.50f);
                CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, escale, NULL);
                CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, NULL);
            } else {
                CL_ExplosionParticles(pos);
            }
            IN_Gamepad_HapticExplosion(Distance(pos, cl.refdef.vieworg), 640.0f, 0.90f);
            cdlight_t *dl = CL_AllocDlight(0);
            VectorCopy(pos, dl->origin);
            dl->radius = 220.0f + (float)dmg * 2.0f;
            VectorSet(dl->color, 1.0f, 0.6f, 0.25f);
            dl->die = cl.time + 350;
            if (cl_kp.sfx_rockexp) {
                S_StartSound(pos, 0, 0, cl_kp.sfx_rockexp, 1.0f, ATTN_NORM, 0.0f);
            }
        }
        break;
    }

    case KP_TE_EXPLOSION2:
    case KP_TE_GRENADE_EXPLOSION:
    case KP_TE_GRENADE_EXPLOSION_WATER:
    case KP_TE_ROCKET_EXPLOSION:
    case KP_TE_ROCKET_EXPLOSION_WATER:
    case KP_TE_PLASMA_EXPLOSION:
        kp_read_pos(pos);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                cl_fx_explosion_style_t estyle =
                    (type == KP_TE_GRENADE_EXPLOSION_WATER || type == KP_TE_ROCKET_EXPLOSION_WATER)
                        ? CL_FX_EXPLO_WATER
                        : (type == KP_TE_PLASMA_EXPLOSION ? CL_FX_EXPLO_PLASMA
                           : ((type == KP_TE_GRENADE_EXPLOSION || type == KP_TE_EXPLOSION2)
                                  ? CL_FX_EXPLO_GRENADE : CL_FX_EXPLO_ROCKET));
                CL_EnhancedFX_SpawnExplosion(pos, estyle, 1.0f, NULL);
                CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, NULL);
            } else {
                CL_ExplosionParticles(pos);
            }
            IN_Gamepad_HapticExplosion(Distance(pos, cl.refdef.vieworg), 640.0f, 0.95f);
            cdlight_t *dl = CL_AllocDlight(0);
            VectorCopy(pos, dl->origin);
            dl->radius = 300.0f;
            VectorSet(dl->color, 1.0f, 0.55f, 0.2f);
            dl->die = cl.time + 300;
            qhandle_t sfx = (type == KP_TE_GRENADE_EXPLOSION_WATER || type == KP_TE_ROCKET_EXPLOSION_WATER)
                                ? cl_kp.sfx_watrexp
                                : ((type == KP_TE_GRENADE_EXPLOSION || type == KP_TE_EXPLOSION2)
                                       ? cl_kp.sfx_grenexp
                                       : cl_kp.sfx_rockexp);
            if (sfx) {
                S_StartSound(pos, 0, 0, sfx, 1.0f, ATTN_NORM, 0.0f);
            }
        }
        break;

    case KP_TE_CONCUSSION_EXPLOSION:
    case KP_TE_CONCUSSION_EXPLOSION_WATER:
    case KP_TE_CONCUSSION_EXPLOSION_BIG: {
        kp_read_pos(pos);
        kp_read_dir(dir);
        int dmg = MSG_ReadByte();
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                cl_fx_explosion_style_t estyle =
                    (type == KP_TE_CONCUSSION_EXPLOSION_WATER) ? CL_FX_EXPLO_WATER :
                    (type == KP_TE_CONCUSSION_EXPLOSION_BIG ? CL_FX_EXPLO_BIG : CL_FX_EXPLO_ROCKET);
                float escale = Q_clipf(0.85f + (float)dmg * 0.004f, 0.85f, 1.60f);
                CL_EnhancedFX_SpawnExplosion(pos, estyle, escale, NULL);
                CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, NULL);
            } else {
                CL_ExplosionParticles(pos);
            }
            IN_Gamepad_HapticExplosion(Distance(pos, cl.refdef.vieworg), 700.0f,
                                       type == KP_TE_CONCUSSION_EXPLOSION_BIG ? 1.0f : 0.90f);
            cdlight_t *dl = CL_AllocDlight(0);
            VectorCopy(pos, dl->origin);
            dl->radius = 250.0f + (float)dmg * 1.5f;
            VectorSet(dl->color, 1.0f, 0.6f, 0.25f);
            dl->die = cl.time + 350;
            qhandle_t sfx = (type == KP_TE_CONCUSSION_EXPLOSION_WATER) ? cl_kp.sfx_watrexp
                            : (type == KP_TE_CONCUSSION_EXPLOSION_BIG ? cl_kp.sfx_grenexp : cl_kp.sfx_rockexp);
            if (sfx) {
                S_StartSound(pos, 0, 0, sfx, 1.0f, ATTN_NORM, 0.0f);
            }
        }
        break;
    }

    case KP_TE_BFG_EXPLOSION:
    case KP_TE_BFG_BIGEXPLOSION:
        kp_read_pos(pos);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_BFG,
                                             type == KP_TE_BFG_BIGEXPLOSION ? 1.35f : 0.95f, NULL);
            } else {
                CL_BFGExplosionParticles(pos);
            }
        }
        break;

    case KP_TE_BFG_LASER:
    case KP_TE_BUBBLETRAIL:
        kp_read_pos(pos);
        kp_read_pos(pos2);
        if (!seeking) {
            if (type == KP_TE_BUBBLETRAIL) {
                if (R_EnhancedFX_IsEnabled())
                    CL_EnhancedFX_SpawnBubbleTrail(pos, pos2, false);
                else
                    CL_BubbleTrail(pos, pos2);
            } else {
                if (R_EnhancedFX_IsEnabled())
                    CL_EnhancedFX_SpawnSpecial(pos, pos2, CL_FX_SPECIAL_ENERGY_BEAM, 0xd0, 12, 1.0f, 0.0f);
                else
                    CL_DebugTrail(pos, pos2);
            }
        }
        break;

    case KP_TE_PARASITE_ATTACK:
    case KP_TE_MEDIC_CABLE_ATTACK:
        (void)MSG_ReadShort();
        kp_read_pos(pos);
        kp_read_pos(pos2);
        break;

    case KP_TE_GRAPPLE_CABLE:
        (void)MSG_ReadShort();
        kp_read_pos(pos);
        kp_read_pos(pos2);
        kp_read_pos(dir);
        break;

    case KP_TE_BOSSTPORT:
        kp_read_pos(pos);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnTeleporter(pos, CL_FX_TELEPORT_BOSS);
            else
                CL_BigTeleportParticles(pos);
        }
        break;

    case KP_TE_SFXFIRE:
    case KP_TE_SFXFIRET:
    case KP_TE_SFXSMOKE: {
        kp_read_pos(pos);
        int arg1 = MSG_ReadByte();
        (void)MSG_ReadByte();
        if (!seeking) {
            VectorSet(dir, 0.0f, 0.0f, 1.0f);
            if (type == KP_TE_SFXSMOKE) {
                if (R_EnhancedFX_IsEnabled())
                    CL_EnhancedFX_SpawnSpecial(pos, dir, CL_FX_SPECIAL_STEAM, 0x06, 8, 0.85f, 0.0f);
                else
                    CL_ParticleSmokeEffect(pos, dir, 0x06, 6, 20);
            } else {
                if (R_EnhancedFX_IsEnabled()) {
                    float fmag = 0.75f + (float)(arg1 & 7) * 0.12f;
                    CL_EnhancedFX_SpawnSpecial(pos, dir, CL_FX_SPECIAL_FLAME_STREAM,
                                               CL_FX_PACK_RGB(255, 138, 30), 10, fmag, 0.0f);
                } else {
                    kp_spawn_fire_particles(pos, 6, 6.0f + (float)(arg1 & 7));
                }
                cdlight_t *dl = CL_AllocDlight(0);
                VectorCopy(pos, dl->origin);
                dl->radius = 135.0f;
                VectorSet(dl->color, 1.0f, 0.55f, 0.15f);
                dl->die = cl.time + 150;
            }
        }
        break;
    }

    case KP_TE_SFXFIREGO: {
        kp_read_pos(pos);
        int scale = MSG_ReadByte();
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                float fmag = Q_clipf(0.75f + (float)scale * 0.08f, 0.75f, 2.0f);
                CL_EnhancedFX_SpawnSpecial(pos, up, CL_FX_SPECIAL_FLAME_STREAM,
                                           CL_FX_PACK_RGB(255, 132, 26), 12, fmag, 0.0f);
            } else {
                kp_spawn_fire_particles(pos, 8, (float)scale * 0.6f + 4.0f);
            }
        }
        break;
    }

    case KP_TE_SNOW: {
        kp_read_pos(pos);
        int density = MSG_ReadShort();
        int sx = MSG_ReadShort();
        int sy = MSG_ReadShort();
        int sz = MSG_ReadShort();
        if (!seeking && density > 0) {
            int n = Q_clip(density, 1, 16);
            if (R_EnhancedFX_IsEnabled()) {
                vec3_t box = { (float)sx, (float)sy, (float)sz };
                CL_EnhancedFX_SpawnSpecial(pos, box, CL_FX_SPECIAL_WEATHER_DROP,
                                           CL_FX_PACK_RGB(230, 238, 248), n, 1.0f, 1.0f);
            } else {
                for (int i = 0; i < n; i++) {
                    cparticle_t *p = CL_AllocParticle();
                    if (!p) break;
                    p->time = cl.time;
                    p->color = 0x0f;
                    p->org[0] = pos[0] + crand() * (float)sx * 0.5f;
                    p->org[1] = pos[1] + crand() * (float)sy * 0.5f;
                    p->org[2] = pos[2] + frand() * (float)sz * 0.5f;
                    p->vel[0] = crand() * 12.0f;
                    p->vel[1] = crand() * 12.0f;
                    p->vel[2] = -45.0f - frand() * 20.0f;
                    p->accel[0] = p->accel[1] = p->accel[2] = 0.0f;
                    p->alpha = 0.8f;
                    p->alphavel = -0.25f;
                    p->scale = 1.5f;
                }
            }
        }
        break;
    }

    case KP_TE_RAIN: {
        kp_read_pos(pos);
        int density = MSG_ReadShort();
        int sx = MSG_ReadShort();
        int sy = MSG_ReadShort();
        int sz = MSG_ReadShort();
        (void)MSG_ReadShort(); // firetype
        if (!seeking && density > 0) {
            int n = Q_clip(density, 1, 20);
            R_Material_NotifyRainActivity(1.0f);
            if (R_EnhancedFX_IsEnabled()) {
                vec3_t box = { (float)sx, (float)sy, (float)sz };
                CL_EnhancedFX_SpawnSpecial(pos, box, CL_FX_SPECIAL_WEATHER_DROP,
                                           CL_FX_PACK_RGB(170, 192, 215), n, 1.0f, 0.0f);
            } else {
                for (int i = 0; i < n; i++) {
                    cparticle_t *p = CL_AllocParticle();
                    if (!p) break;
                    p->time = cl.time;
                    p->color = 0x08;
                    p->org[0] = pos[0] + crand() * (float)sx * 0.5f;
                    p->org[1] = pos[1] + crand() * (float)sy * 0.5f;
                    p->org[2] = pos[2] + frand() * (float)sz * 0.5f;
                    p->vel[0] = 0.0f;
                    p->vel[1] = 0.0f;
                    p->vel[2] = -260.0f;
                    p->accel[0] = p->accel[1] = p->accel[2] = 0.0f;
                    p->alpha = 0.5f;
                    p->alphavel = -0.6f;
                    p->scale = 1.0f;
                }
            }
        }
        break;
    }

    case KP_TE_SURFACE_SPRITE_ENTITY: {
        int surf_sfx = MSG_ReadByte();
        (void)MSG_ReadByte(); // width
        (void)MSG_ReadByte(); // height
        kp_read_pos(pos);
        (void)MSG_ReadByte(); // angle 0
        (void)MSG_ReadByte(); // angle 1
        if (!seeking && R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_StampImpactDecal(pos, NULL,
                                           (surf_sfx & 1) ? R_IMPACT_DECAL_BULLET : R_IMPACT_DECAL_EXPLOSION,
                                           NULL);
        }
        break;
    }

    case KP_TE_BURN_TO_A_CRISP:
        kp_read_pos(pos);
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                vec3_t up = { 0.0f, 0.0f, 1.0f };
                CL_EnhancedFX_SpawnSpecial(pos, up, CL_FX_SPECIAL_FLAME_STREAM,
                                           CL_FX_PACK_RGB(255, 118, 22), 20, 1.35f, 0.0f);
                CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, NULL);
            } else {
                kp_spawn_fire_particles(pos, 18, 12.0f);
            }
        }
        break;

    case KP_TE_SFXSTEAM: {
        kp_read_pos(pos);
        kp_read_dir(dir);
        int length = MSG_ReadByte();
        int puffs = MSG_ReadByte();
        (void)MSG_ReadByte(); // start size
        (void)MSG_ReadByte(); // end size
        (void)MSG_ReadByte(); // alpha
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled()) {
                CL_EnhancedFX_SpawnSpecial(pos, dir, CL_FX_SPECIAL_STEAM, 0x07,
                                           Q_clip(puffs, 3, 18), Q_clipf((float)length * 0.025f, 0.5f, 2.0f), 0.0f);
            } else {
                CL_ParticleSteamEffect(pos, dir, 0x07, Q_clip(puffs, 2, 16), Q_clip(length * 2, 20, 120));
            }
        }
        break;
    }

    case KP_TE_SFXSMOKE2: {
        kp_read_pos(pos);
        kp_read_pos(pos2); // rotate
        (void)MSG_ReadByte(); // firetype
        (void)MSG_ReadByte(); // deadticks
        int fxdensity = MSG_ReadByte();
        (void)MSG_ReadByte(); // alphalevel
        if (!seeking) {
            VectorSet(dir, 0.0f, 0.0f, 1.0f);
            if (R_EnhancedFX_IsEnabled()) {
                CL_EnhancedFX_SpawnSpecial(pos, dir, CL_FX_SPECIAL_STEAM, 0x06,
                                           Q_clip(fxdensity, 3, 14), 1.0f, 0.0f);
            } else {
                CL_ParticleSmokeEffect(pos, dir, 0x06, Q_clip(fxdensity, 2, 12), 24);
            }
        }
        break;
    }

    case KP_TE_ART_BURN: {
        // Kingpin P_client.c:3024: pos, short size, byte r, byte g, byte b, byte intensity
        kp_read_pos(pos);
        (void)MSG_ReadShort();
        (void)MSG_ReadByte();
        (void)MSG_ReadByte();
        (void)MSG_ReadByte();
        (void)MSG_ReadByte();
        if (!seeking && R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_EXPLOSION, NULL);
        }
        break;
    }

    case KP_TE_FOG_BRUSH:
        kp_read_pos(pos);
        kp_read_pos(pos2);
        break;

    case KP_TE_GIBS: {
        kp_read_pos(pos);
        kp_read_dir(dir);
        int num = MSG_ReadByte();
        (void)MSG_ReadByte(); // dir scale
        (void)MSG_ReadByte(); // random offset
        (void)MSG_ReadByte(); // velocity scale
        if (!seeking) {
            if (R_EnhancedFX_IsEnabled())
                CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLOOD, 0xe8, Q_clip(num * 3, 8, 48), 0);
            else
                CL_ParticleEffect(pos, dir, 0xe8, Q_clip(num * 3, 6, 48));
        }
        break;
    }

    case KP_TE_SUN_FLARE:
    case KP_TE_GUN_FLARE:
    case KP_TE_LIGHT_FLARE:
    case KP_TE_BLOOD_DRIP:
    case KP_TE_BLOOD_SPLAT:
    case KP_TE_BARMACHINGUN:
        break;

    default:
        Com_Error(ERR_DROP, "CL_KP_ParseTempEntity: unknown temp entity type %d", type);
        break;
    }
}

static void kp_parse_muzzleflash(bool seeking)
{
    int ent = (uint16_t)MSG_ReadShort();
    int weapon = MSG_ReadByte();
    if (ent < 1 || ent >= KP_MAX_EDICTS) {
        Com_Error(ERR_DROP, "CL_KP_MuzzleFlash: bad entity %d", ent);
    }
    if (seeking) {
        return;
    }

    bool silenced = (weapon & MZ_SILENCED) != 0;
    weapon &= ~MZ_SILENCED;
    float vol = silenced ? 0.2f : 1.0f;

    const kp_net_entity_t *pl = &cl_kp.current_ent[ent];
    cdlight_t *dl = CL_AllocDlight(ent);
    vec3_t fv, rv;
    VectorCopy(pl->origin, dl->origin);
    AngleVectors(pl->angles, fv, rv, NULL);
    VectorMA(dl->origin, 18.0f, fv, dl->origin);
    VectorMA(dl->origin, 16.0f, rv, dl->origin);
    dl->radius = (silenced ? 100.0f : 200.0f) + (float)(Q_rand() & 31);
    dl->die = cl.time + 80;
    VectorSet(dl->color, 1.0f, 0.85f, 0.35f);

    char sname[64];
    switch (weapon) {
    case KP_MZ_PISTOL:
    case KP_MZ_PISTOL_DAMAGE_MOD:
        Q_snprintf(sname, sizeof(sname), "weapons/pistol/pistolf%d.wav", (Q_rand() % 4) + 1);
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound(sname), vol, ATTN_NORM, 0.0f);
        break;
    case KP_MZ_SPISTOL:
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/pistol/silencer.wav"), vol, ATTN_NORM, 0.0f);
        break;
    case MZ_MACHINEGUN:
    case MZ_CHAINGUN1:
    case MZ_CHAINGUN2:
    case MZ_CHAINGUN3:
        Q_snprintf(sname, sizeof(sname), "weapons/machinegun/machgf%db.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound(sname), vol, ATTN_NORM, 0.0f);
        break;
    case MZ_SHOTGUN:
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/shotgun/shotgf1b.wav"), vol, ATTN_NORM, 0.0f);
        S_StartSound(NULL, ent, CHAN_AUTO, S_RegisterSound("weapons/shotgun/shotgr1b.wav"), vol, ATTN_NORM, 0.1f);
        break;
    case MZ_SSHOTGUN:
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/shotgun/shotgf1b.wav"), vol, ATTN_NORM, 0.0f);
        break;
    case KP_MZ_BARMACHINEGUN:
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/hmg/hmg.wav"), vol, ATTN_NORM, 0.0f);
        break;
    case MZ_ROCKET:
        VectorSet(dl->color, 1.0f, 0.5f, 0.2f);
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/rocket_launcher/rl_fire.wav"), vol, ATTN_NORM, 0.0f);
        break;
    case MZ_GRENADE:
        VectorSet(dl->color, 1.0f, 0.55f, 0.15f);
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/grenade_launcher/gl_fire.wav"), vol, ATTN_NORM, 0.0f);
        break;
    case KP_MZ_BLACKJACK_SWING:
    case KP_MZ_CROWBAR_SWING:
        dl->radius = 0.0f;
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/melee/swing.wav"), 1.0f, ATTN_NORM, 0.0f);
        break;
    case KP_MZ_BLACKJACK_HIT:
        dl->radius = 0.0f;
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/melee/pipehitbody.wav"), 1.0f, ATTN_NORM, 0.0f);
        break;
    case MZ_LOGIN:
    case MZ_LOGOUT:
    case MZ_RESPAWN:
        VectorSet(dl->color, 0.2f, 1.0f, 0.2f);
        dl->die = cl.time + 500;
        if (R_EnhancedFX_IsEnabled()) {
            cl_fx_teleport_kind_t tk = (weapon == MZ_LOGIN) ? CL_FX_TELEPORT_LOGIN :
                                       (weapon == MZ_LOGOUT ? CL_FX_TELEPORT_LOGOUT : CL_FX_TELEPORT_RESPAWN);
            CL_EnhancedFX_SpawnTeleporter(pl->origin, tk);
        } else {
            CL_TeleportParticles(pl->origin);
        }
        break;
    default:
        break;
    }

    if (R_EnhancedFX_IsEnabled() && dl->radius > 0.0f &&
        weapon != MZ_LOGIN && weapon != MZ_LOGOUT && weapon != MZ_RESPAWN) {
        cl_fx_muzzle_style_t mstyle = CL_FX_MUZZLE_NONE;
        float mscale = 1.0f;
        int pellets = 0;

        if (silenced || weapon == KP_MZ_SPISTOL) {
            mstyle = CL_FX_MUZZLE_SILENCED;
            mscale = 0.80f;
        } else {
            switch (weapon) {
            case KP_MZ_PISTOL:
            case KP_MZ_PISTOL_DAMAGE_MOD:
                mstyle = CL_FX_MUZZLE_BULLET; mscale = 0.90f; pellets = 1; break;
            case MZ_MACHINEGUN:
            case MZ_CHAINGUN1:
            case MZ_CHAINGUN2:
            case MZ_CHAINGUN3:
                mstyle = CL_FX_MUZZLE_BULLET; mscale = 1.05f; pellets = 1; break;
            case KP_MZ_BARMACHINEGUN:
                mstyle = CL_FX_MUZZLE_BULLET; mscale = 1.35f; pellets = 1; break;
            case MZ_SHOTGUN:
                mstyle = CL_FX_MUZZLE_SHOTGUN; mscale = 1.10f; pellets = 6; break;
            case MZ_SSHOTGUN:
                mstyle = CL_FX_MUZZLE_SUPER_SHOTGUN; mscale = 1.25f; pellets = 10; break;
            case MZ_ROCKET:
                mstyle = CL_FX_MUZZLE_ROCKET; mscale = 1.15f; break;
            case MZ_GRENADE:
                mstyle = CL_FX_MUZZLE_GRENADE; mscale = 1.05f; break;
            default:
                break;
            }
        }

        if (mstyle != CL_FX_MUZZLE_NONE) {
            bool is_local = (ent == cl.frame.clientNum + 1) && !cl.thirdPersonView;
            int mflags = is_local ? CL_FX_MUZZLE_FIRST_PERSON : CL_FX_MUZZLE_THIRD_PERSON;
            vec3_t mpos, mdir;
            if (is_local) {
                vec3_t vf, vr, vu;
                AngleVectors(cl.refdef.viewangles, vf, vr, vu);
                float hsign = (info_hand && info_hand->integer == 1) ? -1.0f :
                              ((info_hand && info_hand->integer == 2) ? 0.0f : 1.0f);
                VectorCopy(cl.refdef.vieworg, mpos);
                VectorMA(mpos, 18.0f, vf, mpos);
                VectorMA(mpos, 6.0f * hsign, vr, mpos);
                VectorMA(mpos, -6.0f, vu, mpos);
                VectorCopy(vf, mdir);
            } else {
                VectorCopy(dl->origin, mpos);
                VectorCopy(fv, mdir);
            }
            CL_EnhancedFX_SpawnMuzzleFlash(ent, is_local ? 0 : -1, mpos, mdir,
                                           mstyle, dl->color, mscale, mflags);
            if (pellets > 0)
                CL_EnhancedFX_NoteBulletShot(mpos, mdir, pellets, 0);
        }
    }
}

static void kp_parse_muzzleflash2(bool seeking)
{
    int ent = (uint16_t)MSG_ReadShort();
    int flash = MSG_ReadByte();
    if (ent < 1 || ent >= KP_MAX_EDICTS) {
        Com_Error(ERR_DROP, "CL_KP_MuzzleFlash2: bad entity %d", ent);
    }
    if (seeking) {
        return;
    }

    const kp_net_entity_t *pl = &cl_kp.current_ent[ent];
    cdlight_t *dl = CL_AllocDlight(ent);
    vec3_t fv, rv;
    VectorCopy(pl->origin, dl->origin);
    AngleVectors(pl->angles, fv, rv, NULL);
    VectorMA(dl->origin, 20.0f, fv, dl->origin);
    dl->origin[2] += 16.0f;
    dl->radius = 200.0f + (float)(Q_rand() & 31);
    VectorSet(dl->color, 1.0f, 0.85f, 0.3f);
    dl->die = cl.time + 80;

    char sname[64];
    cl_fx_muzzle_style_t mstyle = CL_FX_MUZZLE_BULLET;
    int pellets = 1;
    // Kingpin cast weapons reuse MZ2 slots for pistol/shotgun/tommygun/HMG/RL/GL
    if (flash == MZ2_SOLDIER_SHOTGUN_1 || flash == MZ2_SOLDIER_SHOTGUN_2 ||
        flash == MZ2_SOLDIER_SHOTGUN_3 || flash == MZ2_SOLDIER_SHOTGUN_4) {
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/shotgun/shotgf1b.wav"), 1.0f, ATTN_NORM, 0.0f);
        mstyle = CL_FX_MUZZLE_SHOTGUN;
        pellets = 5;
    } else if (flash == MZ2_TANK_ROCKET_1 || flash == MZ2_CHICK_ROCKET_1) {
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/rocket_launcher/rl_fire.wav"), 1.0f, ATTN_NORM, 0.0f);
        mstyle = CL_FX_MUZZLE_ROCKET;
        pellets = 0;
    } else if (flash == MZ2_GUNNER_GRENADE_1) {
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound("weapons/grenade_launcher/gl_fire.wav"), 1.0f, ATTN_NORM, 0.0f);
        mstyle = CL_FX_MUZZLE_GRENADE;
        pellets = 0;
    } else if (flash >= MZ2_SOLDIER_BLASTER_1 && flash <= MZ2_SOLDIER_BLASTER_8) {
        Q_snprintf(sname, sizeof(sname), "weapons/pistol/pistolf%d.wav", (Q_rand() % 4) + 1);
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound(sname), 1.0f, ATTN_NORM, 0.0f);
    } else {
        Q_snprintf(sname, sizeof(sname), "weapons/machinegun/machgf%db.wav", (Q_rand() % 5) + 1);
        S_StartSound(NULL, ent, CHAN_WEAPON, S_RegisterSound(sname), 1.0f, ATTN_NORM, 0.0f);
    }

    if (R_EnhancedFX_IsEnabled()) {
        vec3_t local_ofs = { 20.0f, 0.0f, 16.0f };
        CL_EnhancedFX_SpawnEntityMuzzleFlash(ent, dl->origin, fv, local_ofs,
                                             mstyle, dl->color, 1.0f);
        if (pellets > 0)
            CL_EnhancedFX_NoteBulletShot(dl->origin, fv, pellets, CL_FX_SHOT_YAW_ONLY);
    }
}

static void kp_parse_muzzleflash3(bool seeking)
{
    int ent = (uint16_t)MSG_ReadShort();
    int flash = MSG_ReadByte();
    if (ent < 1 || ent >= KP_MAX_EDICTS) {
        Com_Error(ERR_DROP, "CL_KP_MuzzleFlash3: bad entity %d", ent);
    }
    if (seeking) {
        return;
    }
    if (flash == KP_MZ3_LEADHIT_METAL) {
        qhandle_t s = cl_kp.sfx_tin[Q_rand() % 3];
        if (s) {
            S_StartSound(NULL, ent, CHAN_AUTO, s, 0.8f, ATTN_NORM, 0.0f);
        }
        if (R_EnhancedFX_IsEnabled()) {
            vec3_t up = { 0.0f, 0.0f, 1.0f };
            CL_EnhancedFX_SpawnImpact(cl_kp.current_ent[ent].origin, up,
                                      CL_FX_IMPACT_SPARKS, 0xe0, 14, 1);
        }
    }
}

void CL_KP_EntityEvent(int entnum)
{
    if (entnum <= 0 || entnum >= KP_MAX_EDICTS) {
        return;
    }
    const kp_net_entity_t *ent = &cl_kp.current_ent[entnum];
    switch (ent->event) {
    case KP_EV_ITEM_RESPAWN:
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnTeleporter(ent->origin, CL_FX_TELEPORT_ITEM_RESPAWN);
        else
            CL_ItemRespawnParticles(ent->origin);
        break;
    case KP_EV_PLAYER_TELEPORT:
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnTeleporter(ent->origin, CL_FX_TELEPORT_PLAYER);
        else
            CL_TeleportParticles(ent->origin);
        break;
    case KP_EV_FOOTSTEP0:
    case KP_EV_FOOTSTEP1:
    case KP_EV_FOOTSTEP2:
    case KP_EV_FOOTSTEP3:
    case KP_EV_FOOTSTEP4:
    case KP_EV_FOOTSTEP5:
    case KP_EV_FOOTSTEP6:
    case KP_EV_FOOTSTEP7:
    case KP_EV_FOOTSTEP8:
        if (cl_footsteps->integer) {
            int mat = ent->event - KP_EV_FOOTSTEP0;
            qhandle_t sfx = cl_kp.sfx_steps[mat][Q_rand() & 3];
            if (sfx) {
                S_StartSound(NULL, entnum, CHAN_BODY, sfx, 0.6f, ATTN_NORM, 0.0f);
            }
        }
        break;
    case KP_EV_FALLSHORT0:
    case KP_EV_FALLSHORT1:
    case KP_EV_FALLSHORT2:
    case KP_EV_FALLSHORT3:
    case KP_EV_FALLSHORT4:
    case KP_EV_FALLSHORT5:
    case KP_EV_FALLSHORT6:
    case KP_EV_FALLSHORT7:
    case KP_EV_FALLSHORT8: {
        int mat = ent->event - KP_EV_FALLSHORT0;
        qhandle_t sfx = cl_kp.sfx_land[mat];
        if (sfx) {
            S_StartSound(NULL, entnum, CHAN_BODY, sfx, 1.0f, ATTN_IDLE, 0.0f);
        }
        break;
    }
    case KP_EV_FALL:
        S_StartSound(NULL, entnum, CHAN_AUTO, S_RegisterSound("*fall1.wav"), 1.0f, ATTN_IDLE, 0.0f);
        break;
    case KP_EV_FALLFAR:
        S_StartSound(NULL, entnum, CHAN_AUTO, S_RegisterSound("*fall2.wav"), 1.0f, ATTN_IDLE, 0.0f);
        break;
    default:
        break;
    }
}

/* =========================================================================
 * Protocol 31/32 Server Message Parsing (Live + Demo Playback)
 * ========================================================================= */

static pmtype_t kp_client_pmtype_to_engine(int32_t kp_type)
{
    switch (kp_type) {
    case KP_PM_SPECTATOR: return PM_SPECTATOR;
    case KP_PM_DEAD:      return PM_DEAD;
    case KP_PM_GIB:       return PM_GIB;
    case KP_PM_FREEZE:    return PM_FREEZE;
    default:              return PM_NORMAL;
    }
}

static void kp_mirror_ps_to_cl(const kp_net_player_state_t *kps, player_state_t *ps)
{
    memset(ps, 0, sizeof(*ps));
    ps->pmove.pm_type = kp_client_pmtype_to_engine(kps->pm_type);
    ps->pmove.origin[0] = (float)kps->origin[0] * (1.0f / 8.0f);
    ps->pmove.origin[1] = (float)kps->origin[1] * (1.0f / 8.0f);
    ps->pmove.origin[2] = (float)kps->origin[2] * (1.0f / 8.0f);
    ps->pmove.velocity[0] = (float)kps->velocity[0] * (1.0f / 8.0f);
    ps->pmove.velocity[1] = (float)kps->velocity[1] * (1.0f / 8.0f);
    ps->pmove.velocity[2] = (float)kps->velocity[2] * (1.0f / 8.0f);
    ps->pmove.pm_time = kps->pm_time;
    ps->pmove.pm_flags = kps->pm_flags;
    ps->pmove.gravity = kps->gravity;
    ps->pmove.delta_angles[0] = SHORT2ANGLE(kps->delta_angles[0]);
    ps->pmove.delta_angles[1] = SHORT2ANGLE(kps->delta_angles[1]);
    ps->pmove.delta_angles[2] = SHORT2ANGLE(kps->delta_angles[2]);
    ps->pmove.viewheight = 0; // Kingpin carries full eye Z in viewoffset[2]

    VectorCopy(kps->viewoffset, ps->viewoffset);
    VectorCopy(kps->viewangles, ps->viewangles);
    VectorCopy(kps->kick_angles, ps->kick_angles);
    ps->gunindex = kps->gunindex;
    ps->gunframe = kps->gunframe;
    VectorCopy(kps->gunoffset, ps->gunoffset);
    VectorCopy(kps->gunangles, ps->gunangles);
    Vector4Copy(kps->blend, ps->screen_blend);
    ps->fov = kps->fov > 0.0f ? kps->fov : 90.0f;
    ps->rdflags = kps->rdflags & KP_RDF_ENGINE_MASK;
    for (int i = 0; i < KP_MAX_STATS; i++) {
        ps->stats[i] = kps->stats[i];
    }
}

static void kp_mirror_ent_to_cl(const kp_net_entity_t *ke, entity_state_t *es)
{
    memset(es, 0, sizeof(*es));
    es->number = ke->number;
    VectorCopy(ke->origin, es->origin);
    VectorCopy(ke->angles, es->angles);
    VectorCopy(ke->old_origin, es->old_origin);
    es->modelindex = ke->modelindex;
    if (!es->modelindex && ke->num_parts > 0) {
        for (int p = 0; p < KP_MAX_MODEL_PARTS; p++) {
            if (ke->model_parts[p].modelindex > 0) {
                es->modelindex = ke->model_parts[p].modelindex;
                break;
            }
        }
    }
    es->frame = ke->frame;
    es->skinnum = ke->skinnum;
    es->effects = (effects_t)ke->effects;
    es->renderfx = (renderfx_t)ke->renderfx;
    es->solid = (uint32_t)ke->solid;
    es->sound = ke->sound;
    es->event = ke->event;
    es->scale = 1.0f + ke->scale;
}

static void kp_parse_serverdata(void)
{
    Cbuf_Execute(&cl_cmdbuf);
    CL_ClearState();
    CL_KP_ClearState();

    int protocol = MSG_ReadLong();
    int servercount = MSG_ReadLong();
    int attractloop = MSG_ReadByte();
    char gamedir[MAX_QPATH];
    MSG_ReadString(gamedir, sizeof(gamedir));
    int clientnum = MSG_ReadShort();
    char levelname[MAX_QPATH];
    MSG_ReadString(levelname, sizeof(levelname));

    if (protocol != PROTOCOL_VERSION_KINGPIN && protocol != PROTOCOL_VERSION_KINGPIN_EXT) {
        Com_Error(ERR_DROP, "Server returned unsupported Kingpin protocol %d (expected %d or %d)",
                  protocol, PROTOCOL_VERSION_KINGPIN, PROTOCOL_VERSION_KINGPIN_EXT);
    }

    cls.serverProtocol = protocol;
    cl.servercount = servercount;
    cl.attractloop = (attractloop != 0);
    cl.clientNum = clientnum;
    cl.csr = cs_remap_kingpin;
    cl.max_stats = KP_MAX_STATS;
    cl.game_api = Q2PROTO_GAME_VANILLA;
    cl.serverstate = ss_game;
    cl.frametime = Com_ComputeFrametime(BASE_FRAMERATE);
    cl.frametime_inv = cl.frametime.div * BASE_1_FRAMETIME;
    PmoveInit(&cl.pmp);

    // Initialize configstring pointers into cl.configstring_mem using Kingpin stride (64)
    for (size_t i = 0; i < MAX_MAX_CONFIGSTRINGS; i++) {
        cl.configstrings[i] = cl.configstring_mem + i * cl.csr.configstring_size;
    }

    if (gamedir[0]) {
        Q_strlcpy(cl.gamedir, gamedir, sizeof(cl.gamedir));
    } else {
        Q_strlcpy(cl.gamedir, FS_BaseGame(), sizeof(cl.gamedir));
    }

    // Initialize cls.q2proto_ctx as Vanilla Q2 so clc_move / clc_userinfo / clc_stringcmd work
    kp_init_vanilla_q2proto_client();

    CG_Load(cl.gamedir, false);
    CG_InitSession();

    if (clientnum == -1) {
        SCR_PlayCinematic(levelname);
    } else {
        Con_Printf("\n\n"
                   "\35\36\36\36\36\36\36\36\36\36\36\36"
                   "\36\36\36\36\36\36\36\36\36\36\36\36"
                   "\36\36\36\36\36\36\36\36\36\36\36\37"
                   "\n\n");
        Com_SetColor(COLOR_INDEX_ALT);
        Com_Printf("%s\n", levelname);
        Com_SetColor(COLOR_INDEX_NONE);
    }
}

static void kp_parse_configstring(bool seeking)
{
    int index = MSG_ReadShort();
    if (index < 0 || index >= KP_MAX_CONFIGSTRINGS) {
        Com_Error(ERR_DROP, "CL_KP_ParseConfigstring: bad index %d", index);
    }

    char buf[MAX_NET_STRING];
    size_t len = MSG_ReadString(buf, sizeof(buf));

    // Retail Kingpin appends a trailing skin-token-length byte on dynamic
    // post-load CS_MODELSKINS updates.
    if (index >= KP_CS_MODELSKINS && index < KP_CS_MODELSKINS + KP_MAX_MODELS &&
        cls.state >= ca_precached && msg_read.readcount < msg_read.cursize) {
        (void)MSG_ReadByte();
    }

    size_t maxlen = Com_ConfigstringSize(&cl.csr, index);
    if (len >= maxlen) {
        len = maxlen > 0 ? maxlen - 1 : 0;
    }
    memcpy(cl.configstrings[index], buf, len);
    cl.configstrings[index][len] = '\0';

    if (seeking) {
        Q_SetBit(cl.dcs, index);
        return;
    }
    if (cls.demo.recording && cls.demo.paused) {
        Q_SetBit(cl.dcs, index);
    }

    CL_UpdateConfigstring(index);
}

static void kp_parse_spawnbaseline(void)
{
    uint32_t bits = 0;
    int entnum = KP_ReadEntityBits(&msg_read, &bits);
    if (entnum < 1 || entnum >= KP_MAX_EDICTS) {
        Com_Error(ERR_DROP, "CL_KP_ParseBaseline: bad entity %d", entnum);
    }
    KP_ReadDeltaEntity(&msg_read, &kp_null_entity, &cl_kp.baselines[entnum], entnum, bits);
    kp_mirror_ent_to_cl(&cl_kp.baselines[entnum], &cl.baselines[entnum]);
}

static void kp_delta_entity(int frame_slot, server_frame_t *cl_frame, int newnum,
                            const kp_net_entity_t *old, uint32_t bits)
{
    if (cl_kp.frame_num_entities[frame_slot] >= KP_MAX_EDICTS) {
        Com_Error(ERR_DROP, "CL_KP_DeltaEntity: too many entities");
    }

    kp_net_entity_t *state = &cl_kp.parse_entities[cl_kp.num_parse_entities & PARSE_ENTITIES_MASK];
    cl_kp.num_parse_entities++;
    cl_kp.frame_num_entities[frame_slot]++;

    KP_ReadDeltaEntity(&msg_read, old, state, newnum, bits);

    // Mirror into cl.entityStates so shared engine systems stay in sync
    entity_state_t *cl_es = &cl.entityStates[cl.numEntityStates & PARSE_ENTITIES_MASK];
    cl.numEntityStates++;
    cl_frame->numEntities++;
    kp_mirror_ent_to_cl(state, cl_es);
}

static void kp_parse_packet_entities(int old_slot, int new_slot, server_frame_t *cl_frame)
{
    cl_kp.frame_first_entity[new_slot] = cl_kp.num_parse_entities;
    cl_kp.frame_num_entities[new_slot] = 0;
    cl_frame->firstEntity = cl.numEntityStates;
    cl_frame->numEntities = 0;

    int oldindex = 0;
    int old_count = (old_slot >= 0) ? cl_kp.frame_num_entities[old_slot] : 0;
    uint32_t old_first = (old_slot >= 0) ? cl_kp.frame_first_entity[old_slot] : 0;
    const kp_net_entity_t *oldstate = NULL;
    int oldnum = 99999;

    if (old_count > 0) {
        oldstate = &cl_kp.parse_entities[(old_first + (uint32_t)oldindex) & PARSE_ENTITIES_MASK];
        oldnum = oldstate->number;
    }

    while (1) {
        uint32_t bits = 0;
        int newnum = KP_ReadEntityBits(&msg_read, &bits);
        if (newnum < 0 || newnum >= KP_MAX_EDICTS) {
            Com_Error(ERR_DROP, "CL_KP_ParsePacketEntities: bad number %d", newnum);
        }
        if (msg_read.readcount > msg_read.cursize) {
            Com_Error(ERR_DROP, "CL_KP_ParsePacketEntities: end of message");
        }
        if (!newnum) {
            break;
        }

        while (oldnum < newnum) {
            kp_delta_entity(new_slot, cl_frame, oldnum, oldstate, 0);
            oldindex++;
            if (oldindex >= old_count) {
                oldnum = 99999;
            } else {
                oldstate = &cl_kp.parse_entities[(old_first + (uint32_t)oldindex) & PARSE_ENTITIES_MASK];
                oldnum = oldstate->number;
            }
        }

        if (bits & KP_U_REMOVE) {
            if (oldnum == newnum) {
                oldindex++;
                if (oldindex >= old_count) {
                    oldnum = 99999;
                } else {
                    oldstate = &cl_kp.parse_entities[(old_first + (uint32_t)oldindex) & PARSE_ENTITIES_MASK];
                    oldnum = oldstate->number;
                }
            }
            continue;
        }

        if (oldnum == newnum) {
            kp_delta_entity(new_slot, cl_frame, newnum, oldstate, bits);
            oldindex++;
            if (oldindex >= old_count) {
                oldnum = 99999;
            } else {
                oldstate = &cl_kp.parse_entities[(old_first + (uint32_t)oldindex) & PARSE_ENTITIES_MASK];
                oldnum = oldstate->number;
            }
            continue;
        }

        // Delta from baseline
        kp_delta_entity(new_slot, cl_frame, newnum, &cl_kp.baselines[newnum], bits);
    }

    while (oldnum != 99999) {
        kp_delta_entity(new_slot, cl_frame, oldnum, oldstate, 0);
        oldindex++;
        if (oldindex >= old_count) {
            oldnum = 99999;
        } else {
            oldstate = &cl_kp.parse_entities[(old_first + (uint32_t)oldindex) & PARSE_ENTITIES_MASK];
            oldnum = oldstate->number;
        }
    }
}

static void kp_parse_frame(bool seeking)
{
    int currentframe = MSG_ReadLong();
    int deltaframe = MSG_ReadLong();
    int suppress_count = MSG_ReadByte();
    int areabytes = MSG_ReadByte();

    if (currentframe < 0) {
        Com_Error(ERR_DROP, "CL_KP_ParseFrame: negative frame %d", currentframe);
    }
    if (areabytes < 0 || areabytes > MAX_MAP_AREA_BYTES) {
        Com_Error(ERR_DROP, "CL_KP_ParseFrame: bad areabytes %d", areabytes);
    }

    server_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.number = currentframe;
    frame.delta = deltaframe;
    frame.areabytes = areabytes;
    if (areabytes > 0) {
        const byte *ab = MSG_ReadData((size_t)areabytes);
        if (!ab) {
            Com_Error(ERR_DROP, "CL_KP_ParseFrame: truncated areabits");
        }
        memcpy(frame.areabits, ab, (size_t)areabytes);
    }

    cl.frameflags = 0;
    if (suppress_count) {
        cl.frameflags |= FF_SUPPRESSED;
    }
    if (cls.netchan.dropped) {
        cl.frameflags |= FF_SERVERDROP;
    }

    int slot = currentframe & UPDATE_MASK;
    int old_slot = -1;
    const kp_net_player_state_t *from_ps = &kp_null_playerstate;

    if (deltaframe > 0) {
        int cand = deltaframe & UPDATE_MASK;
        if (deltaframe != currentframe &&
            cl_kp.frame_valid[cand] &&
            cl_kp.frame_number[cand] == deltaframe &&
            cl_kp.num_parse_entities - cl_kp.frame_first_entity[cand] <= MAX_PARSE_ENTITIES - KP_MAX_EDICTS) {
            old_slot = cand;
            from_ps = &cl_kp.frame_ps[cand];
            frame.valid = true;
        } else if (cls.demo.playback && cl.frame.valid) {
            old_slot = cl.frame.number & UPDATE_MASK;
            from_ps = &cl_kp.frame_ps[old_slot];
            frame.valid = true;
        } else {
            cl.frameflags |= FF_OLDFRAME;
        }
    } else {
        frame.valid = true;
        cl.frameflags |= FF_NODELTA;
    }

    // Parse svc_playerinfo
    int cmd = MSG_ReadByte();
    if (cmd != KP_SVC_PLAYERINFO) {
        Com_Error(ERR_DROP, "CL_KP_ParseFrame: expected KP_SVC_PLAYERINFO (%d), got %d",
                  KP_SVC_PLAYERINFO, cmd);
    }
    kp_net_player_state_t *new_ps = &cl_kp.frame_ps[slot];
    KP_ReadDeltaPlayerstate(&msg_read, from_ps, new_ps);
    if (cl.attractloop) {
        new_ps->pm_type = KP_PM_FREEZE;
    }

    // Parse svc_packetentities
    cmd = MSG_ReadByte();
    if (cmd != KP_SVC_PACKETENTITIES) {
        Com_Error(ERR_DROP, "CL_KP_ParseFrame: expected KP_SVC_PACKETENTITIES (%d), got %d",
                  KP_SVC_PACKETENTITIES, cmd);
    }
    kp_parse_packet_entities(old_slot, slot, &frame);

    cl_kp.frame_number[slot] = currentframe;
    cl_kp.frame_valid[slot] = frame.valid;

    kp_mirror_ps_to_cl(new_ps, &frame.ps);
    frame.clientNum = cl.clientNum;
    cl.frames[slot] = frame;

    if (!frame.valid) {
        cl.frame.valid = false;
#if USE_FPS
        cl.keyframe.valid = false;
#endif
        return;
    }

    if (cls.state < ca_precached) {
        return;
    }

    // Update current/prev Kingpin entity tracking for smooth lerping
    cl_kp.old_ps = cl_kp.current_ps;
    cl_kp.current_ps = *new_ps;
    if (!cl.frame.valid) {
        cl_kp.old_ps = *new_ps;
    }

    for (int i = 0; i < cl_kp.frame_num_entities[slot]; i++) {
        const kp_net_entity_t *s1 =
            &cl_kp.parse_entities[(cl_kp.frame_first_entity[slot] + (uint32_t)i) & PARSE_ENTITIES_MASK];
        int num = s1->number;
        bool reset_lerp = (cl_kp.ent_serverframe[num] != currentframe - 1) ||
                          (s1->modelindex != cl_kp.current_ent[num].modelindex) ||
                          (fabsf(s1->origin[0] - cl_kp.current_ent[num].origin[0]) > 512.0f) ||
                          (fabsf(s1->origin[1] - cl_kp.current_ent[num].origin[1]) > 512.0f) ||
                          (fabsf(s1->origin[2] - cl_kp.current_ent[num].origin[2]) > 512.0f) ||
                          (s1->event == KP_EV_PLAYER_TELEPORT) ||
                          (s1->event == KP_EV_OTHER_TELEPORT);
        if (reset_lerp) {
            cl_kp.prev_ent[num] = *s1;
            if (s1->event == KP_EV_OTHER_TELEPORT) {
                VectorCopy(s1->origin, cl_kp.prev_ent[num].origin);
                VectorCopy(s1->origin, cl_kp.ent_lerp_origin[num]);
            } else {
                VectorCopy(s1->old_origin, cl_kp.prev_ent[num].origin);
                VectorCopy(s1->old_origin, cl_kp.ent_lerp_origin[num]);
            }
        } else {
            cl_kp.prev_ent[num] = cl_kp.current_ent[num];
        }
        cl_kp.current_ent[num] = *s1;
        cl_kp.ent_serverframe[num] = currentframe;
    }

    cl.oldframe = cl.frame;
    cl.frame = frame;
#if USE_FPS
    if (CL_FRAMESYNC) {
        cl.oldkeyframe = cl.keyframe;
        cl.keyframe = cl.frame;
    }
#endif

    cls.demo.frames_read++;

    if (!seeking) {
        CL_DeltaFrame();
    }
}

bool CL_KP_ParseServerMessage(bool seeking)
{
    bool got_serverdata = false;

#if USE_DEBUG
    if (cl_shownet->integer == 1) {
        Com_LPrintf(PRINT_DEVELOPER, "%u ", msg_read.cursize);
    } else if (cl_shownet->integer >= 2) {
        Com_LPrintf(PRINT_DEVELOPER, "------------------\n");
    }
#endif

    msg_read.allowunderflow = false;

    while (msg_read.readcount < msg_read.cursize) {
        uint32_t readcount = msg_read.readcount;
        int cmd = MSG_ReadByte();
        if (cmd < 0) {
            break;
        }
#if USE_DEBUG
        if (cl_shownet->integer >= 2) {
            Com_LPrintf(PRINT_DEVELOPER, "%3u:kp_svc_%d\n", readcount, cmd);
        }
#endif

        bool record_raw = true;

        switch (cmd) {
        case KP_SVC_NOP:
            record_raw = false;
            break;

        case KP_SVC_DISCONNECT:
            Com_Error(ERR_DISCONNECT, "Server disconnected");
            return got_serverdata;

        case KP_SVC_RECONNECT:
            if (seeking || cls.demo.playback) {
                Com_Error(ERR_DISCONNECT, "Server disconnected");
            } else {
                Com_Printf("Server disconnected, reconnecting\n");
                Netchan_Close(&cls.netchan);
                CL_Disconnect(ERR_RECONNECT);
                cls.state = ca_challenging;
                cls.connect_time -= CONNECT_FAST;
                cls.connect_count = 0;
                CL_CheckForResend();
            }
            return got_serverdata;

        case KP_SVC_PRINT: {
            int level = MSG_ReadByte();
            char str[MAX_STRING_CHARS];
            MSG_ReadString(str, sizeof(str));
            if (!seeking) {
                if (level == PRINT_CHAT) {
                    SCR_AddToChatHUD(str);
                    if (cgame && cgame->NotifyMessage) {
                        cgame->NotifyMessage(0, str, true);
                    } else {
                        Com_Printf("%s", str);
                    }
                } else {
                    if (cgame && cgame->NotifyMessage && level >= PRINT_MEDIUM) {
                        cgame->NotifyMessage(0, str, false);
                    } else {
                        Com_Printf("%s", str);
                    }
                }
            }
            break;
        }

        case KP_SVC_CENTERPRINT: {
            char str[MAX_STRING_CHARS];
            MSG_ReadString(str, sizeof(str));
            if (!seeking && cgame && cgame->ParseCenterPrint) {
                cgame->ParseCenterPrint(str, 0, false);
            }
            break;
        }

        case KP_SVC_STUFFTEXT: {
            char str[MAX_STRING_CHARS];
            MSG_ReadString(str, sizeof(str));
            if (!seeking) {
                Cbuf_AddText(&cl_cmdbuf, str);
            }
            break;
        }

        case KP_SVC_SERVERDATA:
            record_raw = false;
            kp_parse_serverdata();
            got_serverdata = true;
            break;

        case KP_SVC_CONFIGSTRING:
            kp_parse_configstring(seeking);
            break;

        case KP_SVC_SPAWNBASELINE:
            kp_parse_spawnbaseline();
            break;

        case KP_SVC_SOUND: {
            kp_net_sound_t snd;
            if (KP_ReadSound(&msg_read, &snd) && !seeking) {
                if (snd.soundindex < KP_MAX_SOUNDS && cl.sound_precache[snd.soundindex]) {
                    S_StartSoundPitch(snd.has_pos ? snd.pos : NULL,
                                      snd.has_ent ? snd.entity : 0,
                                      snd.channel,
                                      cl.sound_precache[snd.soundindex],
                                      snd.volume, snd.attenuation, snd.timeofs,
                                      snd.voice_pitch);
                }
            }
            break;
        }

        case KP_SVC_TEMP_ENTITY:
            kp_parse_temp_entity(seeking);
            break;

        case KP_SVC_MUZZLEFLASH:
            kp_parse_muzzleflash(seeking);
            break;

        case KP_SVC_MUZZLEFLASH2:
            kp_parse_muzzleflash2(seeking);
            break;

        case KP_SVC_MUZZLEFLASH3:
            kp_parse_muzzleflash3(seeking);
            break;

        case KP_SVC_LAYOUT:
            MSG_ReadString(cl.cgame_data.layout, sizeof(cl.cgame_data.layout));
            break;

        case KP_SVC_INVENTORY:
            for (int i = 0; i < KP_MAX_ITEMS; i++) {
                cl.cgame_data.inventory[i] = MSG_ReadShort();
            }
            break;

        case KP_SVC_HUD:
            cl_kp.hud_trigger_time = cls.realtime;
            break;

        case KP_SVC_DOWNLOAD: {
            record_raw = false;
            int size = MSG_ReadShort();
            int percent = MSG_ReadByte();
            if (size == -1) {
                CL_HandleDownload(NULL, size, percent);
            } else if (size >= 0 && msg_read.readcount + (uint32_t)size <= msg_read.cursize) {
                const byte *ptr = msg_read.data + msg_read.readcount;
                msg_read.readcount += (uint32_t)size;
                CL_HandleDownload(ptr, size, percent);
            } else {
                Com_Error(ERR_DROP, "CL_KP_ParseDownload: bad size %d", size);
            }
            break;
        }

        case KP_SVC_FRAME:
            record_raw = false;
            kp_parse_frame(seeking);
            break;

        case KP_SVC_CONFIGSTRING_POINTER: {
            (void)MSG_ReadShort();
            char skip[MAX_STRING_CHARS];
            MSG_ReadString(skip, sizeof(skip));
            break;
        }

        case KP_SVC_PUSHDOWNLOAD: {
            char skip[MAX_STRING_CHARS];
            MSG_ReadString(skip, sizeof(skip));
            break;
        }

        default: {
            char hex[128] = "";
            uint32_t start = readcount > 16u ? readcount - 16u : 0u;
            uint32_t end = min(msg_read.cursize, readcount + 16u);
            size_t pos = 0;
            for (uint32_t bi = start; bi < end && pos + 4 < sizeof(hex); bi++) {
                pos += Q_snprintf(hex + pos, sizeof(hex) - pos,
                                  bi == readcount ? "[%02X]" : "%02X ", msg_read.data[bi]);
            }
            Com_Error(ERR_DROP, "CL_KP_ParseServerMessage: unknown opcode %d at offset %u (cursize=%u bytes=%s)",
                      cmd, readcount, msg_read.cursize, hex);
            return got_serverdata;
        }
        }

        if (record_raw && cls.demo.recording && !cls.demo.paused && !seeking) {
            uint32_t len = msg_read.readcount - readcount;
            if (cls.demo.buffer.cursize + len < cls.demo.buffer.maxsize) {
                SZ_Write(&cls.demo.buffer, msg_read.data + readcount, len);
            } else {
                cls.demo.others_dropped++;
            }
        }
    }

    return got_serverdata;
}

/* =========================================================================
 * Native Kingpin Protocol 31/32 .dm2 Demo Recording
 * ========================================================================= */

void CL_KP_EmitDemoHeader(void)
{
    cl_kp.demo_last_server_frame = -1;
    SZ_Clear(&cls.demo.buffer);

    int proto = (cls.serverProtocol == PROTOCOL_VERSION_KINGPIN_EXT)
                    ? PROTOCOL_VERSION_KINGPIN_EXT
                    : PROTOCOL_VERSION_KINGPIN;
    KP_WriteServerData(&cls.demo.buffer, proto, cl.servercount, true,
                       cl.gamedir, cl.clientNum, cl.configstrings[KP_CS_NAME]);

    for (int i = 0; i < KP_MAX_CONFIGSTRINGS; i++) {
        const char *str = cl.configstrings[i];
        if (!str || !str[0]) {
            continue;
        }
        size_t len;
        if (i == KP_CS_STATUSBAR) {
            size_t cap = Com_ConfigstringSize(&cl.csr, KP_CS_STATUSBAR);
            if (cap > 1) cap--;
            if (cap > cls.demo.buffer.maxsize - 32) {
                cap = cls.demo.buffer.maxsize - 32;
            }
            len = strnlen(str, cap);
        } else {
            len = Q_strnlen(str, CS_MAX_STRING_LENGTH_OLD - 1);
        }

        if (cls.demo.buffer.cursize + len + 16 > cls.demo.buffer.maxsize) {
            if (!CL_WriteDemoMessage(&cls.demo.buffer)) {
                return;
            }
        }
        KP_WriteConfigstring(&cls.demo.buffer, i, str, len);
        if (i == KP_CS_STATUSBAR) {
            i = KP_CS_SERVER_VERSION - 1;
        }
    }

    for (int e = 1; e < KP_MAX_EDICTS; e++) {
        if (!cl_kp.baselines[e].number) {
            continue;
        }
        if (cls.demo.buffer.cursize + 256 > cls.demo.buffer.maxsize) {
            if (!CL_WriteDemoMessage(&cls.demo.buffer)) {
                return;
            }
        }
        KP_WriteSpawnBaseline(&cls.demo.buffer, &cl_kp.baselines[e]);
    }

    KP_WriteStufftext(&cls.demo.buffer, "precache\n", 9);
    CL_WriteDemoMessage(&cls.demo.buffer);
}

void CL_KP_EmitDemoFrame(void)
{
    if (!cl.frame.valid) {
        return;
    }

    int cur_slot = cl.frame.number & UPDATE_MASK;
    if (!cl_kp.frame_valid[cur_slot] || cl_kp.frame_number[cur_slot] != cl.frame.number) {
        return;
    }

    int old_slot = -1;
    int from_num = -1;
    const kp_net_player_state_t *old_ps = &kp_null_playerstate;

    if (cl_kp.demo_last_server_frame != -1) {
        int cand = cl_kp.demo_last_server_frame & UPDATE_MASK;
        if (cl_kp.frame_valid[cand] &&
            cl_kp.frame_number[cand] == cl_kp.demo_last_server_frame &&
            cl_kp.num_parse_entities - cl_kp.frame_first_entity[cand] <= MAX_PARSE_ENTITIES - KP_MAX_EDICTS) {
            old_slot = cand;
            from_num = cls.demo.frames_written;
            old_ps = &cl_kp.frame_ps[cand];
        }
    }

    int to_num = cls.demo.frames_written + 1;
    SZ_Clear(&msg_write);
    KP_WriteFrameHeader(&msg_write, to_num, from_num, (uint8_t)cl.suppress_count,
                        cl.frame.areabits, cl.frame.areabytes);
    KP_WriteDeltaPlayerstate(&msg_write, old_ps, &cl_kp.frame_ps[cur_slot]);

    SZ_WriteByte(&msg_write, KP_SVC_PACKETENTITIES);

    int new_count = cl_kp.frame_num_entities[cur_slot];
    uint32_t new_first = cl_kp.frame_first_entity[cur_slot];
    int old_count = (old_slot >= 0) ? cl_kp.frame_num_entities[old_slot] : 0;
    uint32_t old_first = (old_slot >= 0) ? cl_kp.frame_first_entity[old_slot] : 0;

    int newindex = 0, oldindex = 0;
    while (newindex < new_count || oldindex < old_count) {
        const kp_net_entity_t *newent = NULL;
        const kp_net_entity_t *oldent = NULL;
        int newnum = (newindex < new_count)
                         ? (newent = &cl_kp.parse_entities[(new_first + (uint32_t)newindex) & PARSE_ENTITIES_MASK], newent->number)
                         : 99999;
        int oldnum = (oldindex < old_count)
                         ? (oldent = &cl_kp.parse_entities[(old_first + (uint32_t)oldindex) & PARSE_ENTITIES_MASK], oldent->number)
                         : 99999;

        if (newnum == oldnum) {
            bool is_player = (newent->number <= cl.maxclients);
            KP_WriteDeltaEntity(&msg_write, oldent, newent, false, is_player);
            oldindex++;
            newindex++;
        } else if (newnum < oldnum) {
            KP_WriteDeltaEntity(&msg_write, &cl_kp.baselines[newnum], newent, true, true);
            newindex++;
        } else {
            KP_WriteRemoveEntity(&msg_write, oldnum);
            oldindex++;
        }
    }
    SZ_WriteShort(&msg_write, 0);

    if (!msg_write.overflowed && cls.demo.buffer.cursize + msg_write.cursize <= cls.demo.buffer.maxsize) {
        SZ_Write(&cls.demo.buffer, msg_write.data, msg_write.cursize);
        cl_kp.demo_last_server_frame = cl.frame.number;
        cls.demo.frames_written++;
    } else {
        cls.demo.frames_dropped++;
    }
    SZ_Clear(&msg_write);
}

/* =========================================================================
 * Client-side Kingpin Movement Prediction (uses shared Kingpin_Pmove)
 * ========================================================================= */

static kp_trace_t kp_cl_pm_trace(vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
    trace_t tr;
    CL_Trace(&tr, start, end, mins, maxs, NULL, MASK_PLAYERSOLID);

    kp_trace_t ktr;
    memset(&ktr, 0, sizeof(ktr));
    ktr.allsolid = tr.allsolid ? 1 : 0;
    ktr.startsolid = tr.startsolid ? 1 : 0;
    ktr.fraction = tr.fraction;
    VectorCopy(tr.endpos, ktr.endpos);
    VectorCopy(tr.plane.normal, ktr.plane.normal);
    ktr.plane.dist = tr.plane.dist;
    ktr.plane.type = tr.plane.type;
    ktr.plane.signbits = tr.plane.signbits;
    static kp_csurface_t s_kp_pm_surf;
    if (tr.surface) {
        memset(&s_kp_pm_surf, 0, sizeof(s_kp_pm_surf));
        Q_strlcpy(s_kp_pm_surf.name, tr.surface->name, sizeof(s_kp_pm_surf.name));
        s_kp_pm_surf.flags = tr.surface->flags;
        s_kp_pm_surf.value = tr.surface->value;
        ktr.surface = &s_kp_pm_surf;
    }
    ktr.contents = (int32_t)tr.contents;
    ktr.ent = (kp_edict_t *)tr.ent;
    return ktr;
}

static int32_t kp_cl_pm_pointcontents(vec3_t point)
{
    return (int32_t)CM_PointContents(point, cl.bsp ? cl.bsp->nodes : NULL, false);
}

static void kp_fill_usercmd(kp_usercmd_t *dst, const usercmd_t *src)
{
    memset(dst, 0, sizeof(*dst));
    dst->msec = src->msec;
    dst->buttons = src->buttons & ~(BUTTON_JUMP | BUTTON_CROUCH);
    dst->angles[0] = (int16_t)ANGLE2SHORT(src->angles[0]);
    dst->angles[1] = (int16_t)ANGLE2SHORT(src->angles[1]);
    dst->angles[2] = (int16_t)ANGLE2SHORT(src->angles[2]);
    dst->forwardmove = (int16_t)Q_clipf(src->forwardmove, -32768.0f, 32767.0f);
    dst->sidemove = (int16_t)Q_clipf(src->sidemove, -32768.0f, 32767.0f);
    dst->upmove = 0;
    if (src->buttons & BUTTON_JUMP) {
        dst->upmove += 200;
    }
    if (src->buttons & BUTTON_CROUCH) {
        dst->upmove -= 200;
    }
    dst->impulse = 0;
    dst->lightlevel = 0;
}

void CL_KP_PredictMovement(void)
{
    if (cls.state != ca_active || !cl.frame.valid || !cl.bsp) {
        return;
    }

    if (cls.demo.playback || sv_paused->integer) {
        Vector4Clear(cl.predicted_screen_blend);
        cl.predicted_rdflags = cl.frame.ps.rdflags;
        return;
    }

    if (!cl_predict->integer || (cl.frame.ps.pmove.pm_flags & PMF_NO_PREDICTION)) {
        CL_PredictAngles();
        return;
    }

    unsigned ack = cl.history[cls.netchan.incoming_acknowledged & CMD_MASK].cmdNumber;
    unsigned current = cl.cmdNumber;
    if (current - ack > CMD_BACKUP - 1) {
        return;
    }

    kp_pmove_t pm;
    memset(&pm, 0, sizeof(pm));
    pm.trace = kp_cl_pm_trace;
    pm.pointcontents = kp_cl_pm_pointcontents;

    const kp_net_player_state_t *kps = &cl_kp.current_ps;
    pm.s.pm_type = (kp_pmtype_t)kps->pm_type;
    pm.s.origin[0] = kps->origin[0];
    pm.s.origin[1] = kps->origin[1];
    pm.s.origin[2] = kps->origin[2];
    pm.s.velocity[0] = kps->velocity[0];
    pm.s.velocity[1] = kps->velocity[1];
    pm.s.velocity[2] = kps->velocity[2];
    pm.s.pm_time = kps->pm_time;
    pm.s.pm_flags = kps->pm_flags;
    pm.s.gravity = kps->gravity;
    pm.s.delta_angles[0] = kps->delta_angles[0];
    pm.s.delta_angles[1] = kps->delta_angles[1];
    pm.s.delta_angles[2] = kps->delta_angles[2];
    pm.s.runscale = kps->runscale ? kps->runscale : 128;
    pm.snapinitial = 1;

    float airaccel = cl.pmp.airaccelerate;
    bool ran_pmove = false;

    while (++ack <= current) {
        kp_fill_usercmd(&pm.cmd, &cl.cmds[ack & CMD_MASK]);
        Kingpin_Pmove(&pm, airaccel);
        pm.snapinitial = 0;
        ran_pmove = true;
        cl.predicted_origins[ack & CMD_MASK][0] = (float)pm.s.origin[0] * (1.0f / 8.0f);
        cl.predicted_origins[ack & CMD_MASK][1] = (float)pm.s.origin[1] * (1.0f / 8.0f);
        cl.predicted_origins[ack & CMD_MASK][2] = (float)pm.s.origin[2] * (1.0f / 8.0f);
    }

    unsigned frame;
    if (cl.cmd.msec) {
        usercmd_t pending = cl.cmd;
        pending.forwardmove = (int16_t)Q_clipf(cl.localmove[0], -32768.0f, 32767.0f);
        pending.sidemove = (int16_t)Q_clipf(cl.localmove[1], -32768.0f, 32767.0f);
        kp_fill_usercmd(&pm.cmd, &pending);
        Kingpin_Pmove(&pm, airaccel);
        ran_pmove = true;
        frame = current;
        cl.predicted_origins[(current + 1) & CMD_MASK][0] = (float)pm.s.origin[0] * (1.0f / 8.0f);
        cl.predicted_origins[(current + 1) & CMD_MASK][1] = (float)pm.s.origin[1] * (1.0f / 8.0f);
        cl.predicted_origins[(current + 1) & CMD_MASK][2] = (float)pm.s.origin[2] * (1.0f / 8.0f);
    } else {
        frame = current - 1;
    }

    vec3_t new_origin = {
        (float)pm.s.origin[0] * (1.0f / 8.0f),
        (float)pm.s.origin[1] * (1.0f / 8.0f),
        (float)pm.s.origin[2] * (1.0f / 8.0f),
    };
    vec3_t new_vel = {
        (float)pm.s.velocity[0] * (1.0f / 8.0f),
        (float)pm.s.velocity[1] * (1.0f / 8.0f),
        (float)pm.s.velocity[2] * (1.0f / 8.0f),
    };

    if (pm.s.pm_type != KP_PM_SPECTATOR) {
        float oldz = cl.predicted_origins[frame & CMD_MASK][2];
        float step = new_origin[2] - oldz;
        if (fabsf(step) > 1.0f && fabsf(step) < 20.0f && (pm.s.pm_flags & PMF_ON_GROUND)) {
            float delta = (float)(cls.realtime - cl.predicted_step_time);
            float old_step = (delta < STEP_TIME) ? cl.predicted_step * (STEP_TIME - delta) / STEP_TIME : 0.0f;
            cl.predicted_step = Q_clipf(old_step + step, -32.0f, 32.0f);
            cl.predicted_step_time = cls.realtime;
        }
    }

    VectorCopy(new_origin, cl.predicted_origin);
    VectorCopy(new_vel, cl.predicted_velocity);
    if (ran_pmove) {
        VectorCopy(pm.viewangles, cl.predicted_angles);
    } else {
        CL_PredictAngles();
    }
    Vector4Clear(cl.predicted_screen_blend);
    cl.predicted_rdflags = (pm.waterlevel >= 3) ? RDF_UNDERWATER : 0;
}

/* =========================================================================
 * Multi-Part MDX Entity, PPM, Lightflare, Junior Light & Viewmodel Rendering
 * ========================================================================= */

static void kp_add_lightflares_and_juniors(void)
{
    if (!cl_flares || !cl_flares->integer) {
        return;
    }
    for (int i = 0; i < KP_MAX_LIGHTFLARES; i++) {
        const kp_cl_flare_t *fl = &cl_kp.flares[i];
        if (!fl->active || fl->size <= 0.0f) {
            continue;
        }
        // Only emit world light flares (skip sun flare type 4 for now unless distant)
        if (fl->type == 4) {
            continue;
        }
        float d = Distance(cl.refdef.vieworg, fl->pos);
        if (d < 24.0f || d > 2048.0f) {
            continue;
        }

        // Visibility trace so flares never bleed through walls
        trace_t tr;
        CL_Trace(&tr, cl.refdef.vieworg, fl->pos, vec3_origin, vec3_origin, NULL, CONTENTS_SOLID);
        if (tr.fraction < 0.98f) {
            continue;
        }

        int tex_idx = (fl->type >= 0 && fl->type < 5) ? fl->type : 0;
        qhandle_t spr = cl_kp.pic_corona[tex_idx] ? cl_kp.pic_corona[tex_idx] : cl_kp.pic_corona[0];
        if (!spr) {
            continue;
        }

        entity_t ent;
        memset(&ent, 0, sizeof(ent));
        VectorCopy(fl->pos, ent.origin);
        VectorCopy(fl->pos, ent.oldorigin);
        ent.skin = spr;
        ent.flags = RF_FLARE | RF_TRANSLUCENT | RF_TRANS_ADDITIVE | RF_NOSHADOW;
        ent.alpha = Q_clipf(1.0f - d / 2048.0f, 0.15f, 0.75f);
        float s = Q_clipf(fl->size * 0.08f, 0.4f, 4.0f);
        VectorSet(ent.scale, s, s, s);
        ent.rgba = COLOR_WHITE;
        ent.skinnum = 2048 + i;
        V_AddEntity(&ent);
    }
}

void CL_KP_AddPacketEntities(void)
{
    int slot = cl.frame.number & UPDATE_MASK;
    if (!cl_kp.frame_valid[slot] || cl_kp.frame_number[slot] != cl.frame.number) {
        return;
    }

    float autorotate = anglemod((float)cl.time * 0.1f);
    int autoanim = 2 * cl.time / 1000;
    int num_ents = cl_kp.frame_num_entities[slot];
    uint32_t first_ent = cl_kp.frame_first_entity[slot];

    for (int pnum = 0; pnum < num_ents; pnum++) {
        const kp_net_entity_t *s1 =
            &cl_kp.parse_entities[(first_ent + (uint32_t)pnum) & PARSE_ENTITIES_MASK];
        int entnum = s1->number;
        const kp_net_entity_t *prev = &cl_kp.prev_ent[entnum];
        const uint32_t effects = s1->effects;
        const int32_t renderfx = s1->renderfx;
        const int32_t renderfx2 = s1->renderfx2;

        entity_t ent;
        memset(&ent, 0, sizeof(ent));
        ent.id = (unsigned)entnum;
        ent.owner_entity = entnum;
        ent.alpha = 1.0f;

        // Frame selection
        if (effects & EF_ANIM01) {
            ent.frame = autoanim & 1;
        } else if (effects & EF_ANIM23) {
            ent.frame = 2 + (autoanim & 1);
        } else if (effects & EF_ANIM_ALL) {
            ent.frame = autoanim;
        } else if (effects & EF_ANIM_ALLFAST) {
            ent.frame = cl.time / 100;
        } else {
            ent.frame = s1->frame;
        }
        ent.oldframe = prev->frame;
        ent.backlerp = 1.0f - cl.lerpfrac;

        // Origin interpolation
        if (renderfx & (RF_FRAMELERP | RF_BEAM)) {
            VectorCopy(s1->origin, ent.origin);
            VectorCopy(s1->old_origin, ent.oldorigin);
        } else if (entnum == cl.frame.clientNum + 1) {
            VectorCopy(cl.playerEntityOrigin, ent.origin);
            VectorCopy(cl.playerEntityOrigin, ent.oldorigin);
        } else {
            LerpVector(prev->origin, s1->origin, cl.lerpfrac, ent.origin);
            VectorCopy(ent.origin, ent.oldorigin);
        }

        // Angles interpolation
        if (effects & EF_ROTATE) {
            ent.angles[0] = 0.0f;
            ent.angles[1] = autorotate;
            ent.angles[2] = 0.0f;
        } else if (entnum == cl.frame.clientNum + 1) {
            VectorCopy(cl.playerEntityAngles, ent.angles);
        } else {
            LerpAngles(prev->angles, s1->angles, cl.lerpfrac, ent.angles);
        }

        // Uniform scale (Kingpin encodes scale = actual_scale - 1.0f, plus RF2_SCALE50/25)
        float scale = 1.0f + s1->scale;
        if (renderfx2 & KP_RF2_SCALE50) {
            scale *= 0.5f;
        }
        if (renderfx2 & KP_RF2_SCALE25) {
            scale *= 0.25f;
        }
        if (scale <= 0.01f) {
            scale = 1.0f;
        }
        VectorSet(ent.scale, scale, scale, scale);

        // Render flags mapping (exclude Kingpin bits 13..16: REFL_MAP/FACING/FACINGUP/DIMLIGHT,
        // which collide with Q2 RF_NOSHADOW/CASTSHADOW/IR_VISIBLE/SHELL_DOUBLE)
        ent.flags = (renderfx_t)(renderfx & (RF_MINLIGHT | RF_VIEWERMODEL | RF_WEAPONMODEL |
                                             RF_FULLBRIGHT | RF_DEPTHHACK | RF_TRANSLUCENT |
                                             RF_FRAMELERP | RF_BEAM | RF_GLOW |
                                             RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE));
        if (renderfx2 & KP_RF2_NOSHADOW) {
            ent.flags |= RF_NOSHADOW;
        }
        if ((renderfx & RF_TRANSLUCENT) && !(renderfx & RF_BEAM)) {
            ent.alpha = 0.70f;
        }
        if (renderfx2 & KP_RF2_DIR_LIGHTS) {
            // Subtle directional light contribution from Kingpin's CS_JUNIORS
            for (int li = 0; li < s1->model_lighting.num_dir_lights && li < KP_MAX_MODEL_DIR_LIGHTS; li++) {
                int jidx = s1->model_lighting.light_indexes[li];
                if (jidx >= 0 && jidx < KP_MAX_JUNIOR_STRINGS && cl_kp.juniors[jidx].active) {
                    const kp_cl_junior_t *jr = &cl_kp.juniors[jidx];
                    V_AddLightWithKey(jr->pos, jr->intensity * 0.5f,
                                      jr->color[0], jr->color[1], jr->color[2],
                                      0x4B500000u + (uint32_t)jidx);
                }
            }
        }

        // Dynamic lights, flame effects, projectile trails, liquid crossings & NPC muzzle tracking
        const bool efx_on = R_EnhancedFX_IsEnabled();
        if ((effects & KP_EF_FLAMETHROWER) || (renderfx2 & KP_RF2_FLAMETHROWER)) {
            if (efx_on) {
                vec3_t fdir;
                AngleVectors(ent.angles, fdir, NULL, NULL);
                CL_EnhancedFX_SpawnSpecial(ent.origin, fdir, CL_FX_SPECIAL_FLAME_STREAM,
                                           CL_FX_PACK_RGB(255, 130, 24), 5, 1.05f, 0.0f);
            } else {
                kp_spawn_fire_particles(ent.origin, 3, 6.0f);
            }
            V_AddLight(ent.origin, 180.0f, 1.0f, 0.55f, 0.15f);
        }
        if (effects & EF_ROCKET) {
            V_AddLight(ent.origin, 200.0f, 1.0f, 0.7f, 0.2f);
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(entnum, cl_kp.ent_lerp_origin[entnum], ent.origin,
                                                CL_FX_TRAIL_ROCKET, 0x00, 1.0f, NULL);
                CL_EnhancedFX_UpdateEntityEmitter(entnum, ent.origin, CL_FX_EMITTER_ROCKET_GLOW, NULL);
            }
        } else if (effects & EF_GRENADE) {
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(entnum, cl_kp.ent_lerp_origin[entnum], ent.origin,
                                                CL_FX_TRAIL_GRENADE, 0x00, 1.0f, NULL);
            }
        } else if (effects & EF_GIB) {
            if (efx_on && R_EnhancedFX_GoreEnabled()) {
                vec3_t gib_step;
                VectorSubtract(ent.origin, cl_kp.ent_lerp_origin[entnum], gib_step);
                CL_EnhancedFX_UpdateEntityTrail(entnum, cl_kp.ent_lerp_origin[entnum], ent.origin,
                                                CL_FX_TRAIL_GIB, 0xe8, 1.0f, NULL);
                if (DotProduct(gib_step, gib_step) >= 4.0f)
                    CL_EnhancedFX_NoteGibEvent(entnum, ent.origin, false);
            }
        } else if (effects & EF_BLASTER) {
            V_AddLight(ent.origin, 180.0f, 1.0f, 0.85f, 0.2f);
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(entnum, cl_kp.ent_lerp_origin[entnum], ent.origin,
                                                CL_FX_TRAIL_BLASTER, 0xe0, 1.0f, NULL);
            }
        } else if (effects & EF_HYPERBLASTER) {
            V_AddLight(ent.origin, 180.0f, 1.0f, 0.85f, 0.2f);
            if (efx_on) {
                CL_EnhancedFX_UpdateEntityTrail(entnum, cl_kp.ent_lerp_origin[entnum], ent.origin,
                                                CL_FX_TRAIL_HYPERBLASTER, 0xe0, 1.0f, NULL);
            }
        }
        if (efx_on) {
            CL_EnhancedFX_TrackEntityMuzzleFlashes(entnum, ent.origin, ent.angles, scale, NULL);
            if (effects & (EF_ROCKET | EF_GRENADE | EF_GIB)) {
                const char *mname = (s1->modelindex > 0 && s1->modelindex < KP_MAX_MODELS)
                    ? cl.configstrings[KP_CS_MODELS + s1->modelindex] : NULL;
                CL_LiquidSplash_TrackEntity(entnum, (uint64_t)effects, (uint32_t)renderfx,
                                            mname, ent.origin, cl.frame.number,
                                            (float)cl.time * 0.001f);
            }
        }

        // Keep local player body & carried weapon out of the main first-person
        // view while still submitting them as shadowmap casters.
        if (entnum == cl.frame.clientNum + 1 && !cl.thirdPersonView) {
            if (renderfx & RF_BEAM) {
                VectorCopy(ent.origin, cl_kp.ent_lerp_origin[entnum]);
                continue;
            }
            ent.flags |= RF_VIEWERMODEL | RF_CASTSHADOW;
        }

        // Case 1: Beam entity
        if (renderfx & RF_BEAM) {
            ent.alpha = 0.35f;
            ent.skinnum = (s1->skinnum >> ((Com_SlowRand() % 4) * 8)) & 0xff;
            ent.model = 0;
            V_AddEntity(&ent);
            VectorCopy(ent.origin, cl_kp.ent_lerp_origin[entnum]);
            continue;
        }

        // Case 2: Kingpin 3-part Player Model (modelindex == 255)
        if (s1->modelindex == MODELINDEX_PLAYER) {
            int ci_idx = s1->skinnum & 0xff;
            const kp_cl_clientinfo_t *kci = (ci_idx >= 0 && ci_idx < MAX_CLIENTS && cl_kp.clientinfo[ci_idx].model[0])
                                                ? &cl_kp.clientinfo[ci_idx]
                                                : &cl_kp.baseclientinfo;
            for (int p = 0; p < 3; p++) {
                if (!kci->model[p]) {
                    continue;
                }
                entity_t part_ent = ent;
                part_ent.model = kci->model[p];
                part_ent.skin = kci->skin[p];
                part_ent.skinnum = 0;
                V_AddEntity(&part_ent);
            }
            if (s1->model_parts[3].modelindex == MODELINDEX_PLAYER) {
                int widx = ((s1->skinnum >> 8) & 0xff) - 1;
                if (widx < 0 || widx >= cl.numWeaponModels) {
                    widx = 0;
                }
                qhandle_t wmod = kci->weaponmodel[widx] ? kci->weaponmodel[widx] : kci->weaponmodel[0];
                if (wmod) {
                    entity_t went = ent;
                    went.model = wmod;
                    went.skin = 0;
                    went.skinnum = 0;
                    V_AddEntity(&went);
                }
            }
            VectorCopy(ent.origin, cl_kp.ent_lerp_origin[entnum]);
            continue;
        }

        // Case 3: Standard single-model entity (props, BSP brush models, pickups, projectiles)
        if (s1->modelindex > 0 && s1->modelindex < KP_MAX_MODELS && cl.model_draw[s1->modelindex]) {
            entity_t main_ent = ent;
            main_ent.model = cl.model_draw[s1->modelindex];
            main_ent.skinnum = s1->skinnum;
            main_ent.skin = 0;
            V_AddEntity(&main_ent);
        }

        // Case 4: Multi-part MDX actor/prop (model_parts[0..7])
        if (s1->num_parts > 0) {
            for (int p = 0; p < KP_MAX_MODEL_PARTS; p++) {
                const kp_net_model_part_t *mp = &s1->model_parts[p];
                if (mp->modelindex == 0 || mp->modelindex == MODELINDEX_PLAYER) {
                    continue;
                }
                qhandle_t mod = cl.model_draw[mp->modelindex];
                if (!mod) {
                    continue;
                }

                entity_t part_ent = ent;
                part_ent.model = mod;
                part_ent.skin = 0;
                part_ent.skinnum = 0;
                part_ent.subobj_hide_mask = mp->invisible_objects;

                for (int s = 0; s < ENTITY_MAX_SUBOBJ_SKINS; s++) {
                    part_ent.subobj_skins[s] = kp_resolve_actor_skin(mp->modelindex, mp->skinnum[s], p);
                }
                // If subobj 0 has a resolved skin and other subobjects share it (common on single-skin MDX),
                // keep each subobj's own resolved handle so per-subobject skins and default embedded skins work.
                if (part_ent.subobj_skins[0]) {
                    part_ent.skin = part_ent.subobj_skins[0];
                }

                V_AddEntity(&part_ent);
            }
        }

        VectorCopy(ent.origin, cl_kp.ent_lerp_origin[entnum]);
    }

    if (R_EnhancedFX_IsEnabled()) {
        CL_LiquidSplash_FinishFrame(cl.frame.number, (float)cl.time * 0.001f);
    }

    kp_add_lightflares_and_juniors();
}

void CL_KP_AddViewWeapon(void)
{
    if (cl_gun->integer < 1) {
        return;
    }
    if (cl_gun->integer == 1 && info_hand->integer == 2) {
        return;
    }

    const kp_net_player_state_t *ps = &cl_kp.current_ps;
    const kp_net_player_state_t *ops = &cl_kp.old_ps;

    entity_t base;
    memset(&base, 0, sizeof(base));
    base.flags = RF_MINLIGHT | RF_DEPTHHACK | RF_WEAPONMODEL;
    base.owner_entity = cl.frame.clientNum + 1;
    base.alpha = Cvar_ClampValue(cl_gunalpha, 0.1f, 1.0f);
    if (base.alpha != 1.0f) {
        base.flags |= RF_TRANSLUCENT;
    }

    bool skip_bob = info_bobskip && info_bobskip->integer != 0;
    if (skip_bob) {
        VectorCopy(cl.refdef.vieworg, base.origin);
        VectorCopy(cl.refdef.viewangles, base.angles);
    } else {
        for (int i = 0; i < 3; i++) {
            base.origin[i] = cl.refdef.vieworg[i] + ops->gunoffset[i] +
                             cl.lerpfrac * (ps->gunoffset[i] - ops->gunoffset[i]);
            base.angles[i] = cl.refdef.viewangles[i] +
                             LerpAngle(ops->gunangles[i], ps->gunangles[i], cl.lerpfrac);
        }
    }
    VectorCopy(base.origin, base.oldorigin);

    if (gun_frame) {
        base.frame = gun_frame;
        base.oldframe = gun_frame;
    } else {
        base.frame = ps->gunframe;
        if (base.frame == 0) {
            base.oldframe = 0;
            base.backlerp = 0.0f;
        } else {
            base.oldframe = ops->gunframe;
            base.backlerp = 1.0f - cl.lerpfrac;
        }
    }

    // Draw primary gunindex (hands/weapon root)
    if (gun_model) {
        entity_t g = base;
        g.model = gun_model;
        V_AddEntity(&g);
        return;
    }

    bool drew_any = false;
    if (ps->gunindex > 0 && (unsigned)ps->gunindex < KP_MAX_MODELS && cl.model_draw[ps->gunindex]) {
        entity_t g = base;
        g.model = cl.model_draw[ps->gunindex];
        V_AddEntity(&g);
        drew_any = true;
    }

    // Draw all active first-person viewmodel parts (hands, gun, attachments, cigar, etc.)
    // Kingpin places viewmodel parts at non-contiguous indices in ps.model_parts[0..7]!
    for (int p = 0; p < KP_MAX_MODEL_PARTS; p++) {
        const kp_net_model_part_t *mp = &ps->model_parts[p];
        if (!mp->modelindex || mp->modelindex == ps->gunindex) {
            continue;
        }
        qhandle_t mod = cl.model_draw[mp->modelindex];
        if (!mod) {
            continue;
        }
        entity_t g = base;
        g.model = mod;
        g.subobj_hide_mask = mp->invisible_objects;
        for (int s = 0; s < ENTITY_MAX_SUBOBJ_SKINS; s++) {
            g.subobj_skins[s] = kp_resolve_actor_skin(mp->modelindex, mp->skinnum[s], p);
        }
        if (g.subobj_skins[0]) {
            g.skin = g.subobj_skins[0];
        }
        V_AddEntity(&g);
        drew_any = true;
    }

    if (drew_any && R_EnhancedFX_IsEnabled()) {
        vec3_t vf, vr, vu, barrel_tip;
        AngleVectors(base.angles, vf, vr, vu);
        float hsign = (info_hand && info_hand->integer == 1) ? -1.0f :
                      ((info_hand && info_hand->integer == 2) ? 0.0f : 1.0f);
        VectorCopy(base.origin, barrel_tip);
        VectorMA(barrel_tip, 18.0f, vf, barrel_tip);
        VectorMA(barrel_tip, 6.0f * hsign, vr, barrel_tip);
        VectorMA(barrel_tip, -6.0f, vu, barrel_tip);
        CL_EnhancedFX_TrackViewMuzzleFlash(cl.frame.clientNum + 1, barrel_tip, vf, vr, cl.playerEntityOrigin);
    }
}

/* =========================================================================
 * Kingpin HUD and Layout Engine
 * ========================================================================= */

static void kp_hud_draw_pic_scaled(int x, int y, int w, int h, qhandle_t pic)
{
    if (!pic || w <= 0 || h <= 0) {
        return;
    }
    R_DrawStretchPic(x, y, w, h, COLOR_WHITE, pic);
}

static void kp_hud_draw_number(int x, int y, int color_idx, int width, int value, float scale)
{
    if (width < 1) {
        return;
    }
    if (width > 5) {
        width = 5;
    }
    if (color_idx < 0 || color_idx >= 6) {
        color_idx = 0;
    }

    char num[16];
    int len = Q_scnprintf(num, sizeof(num), "%d", value);
    if (len > width) {
        len = width;
    }

    int dw = max(1, (int)(16.0f * scale));
    int dh = max(1, (int)(24.0f * scale));
    x += dw * (width - len);

    for (int i = 0; i < len; i++) {
        int frame = (num[i] == '-') ? 10 : (num[i] - '0');
        if (frame < 0 || frame > 10) {
            continue;
        }
        qhandle_t pic = cl_kp.hud_digits[color_idx][frame];
        if (!pic) {
            pic = cl_kp.hud_digits[0][frame];
        }
        kp_hud_draw_pic_scaled(x, y, dw, dh, pic);
        x += dw;
    }
}

static void kp_hud_draw_armor_zones(vrect_t vr, const player_state_t *ps)
{
    // Draw Kingpin's iconic body silhouette + 3-zone armor (head, body, legs)
    int health = Q_clip(ps->stats[KP_STAT_HEALTH], 0, 100);
    int hidx = Q_clip((health + 5) / 10, 0, 10);
    qhandle_t man = cl_kp.pic_hman[hidx];

    int base_x = vr.x + 8;
    int base_y = vr.y + vr.height - 70;
    if (man) {
        kp_hud_draw_pic_scaled(base_x, base_y, 48, 64, man);
    }

    // 3 armor zones (Retail: ARMOR1/2/3 with +1024 heavy flag; 1999 Demo uses
    // legacy Q2 STAT_ARMOR_ICON=4, STAT_ARMOR=5, STAT_SELECTED_ICON=6 when
    // CS_STATUSBAR contains "pic 6").
    bool demo_legacy_armor = (strstr(cl.configstrings[KP_CS_STATUSBAR], "pic 6") != NULL);
    if (demo_legacy_armor) {
        int pts = ps->stats[KP_STAT_ARMOR2] & 1023;
        if (pts > 0) {
            int col = (pts >= 50) ? 1 : 5;
            kp_hud_draw_number(base_x + 48, base_y + 22, col, 3, pts, 0.55f);
        }
    } else {
        const int armor_vals[3] = {
            ps->stats[KP_STAT_ARMOR1],
            ps->stats[KP_STAT_ARMOR2],
            ps->stats[KP_STAT_ARMOR3],
        };
        const int armor_y[3] = { base_y + 2, base_y + 22, base_y + 44 };
        for (int z = 0; z < 3; z++) {
            int raw = armor_vals[z];
            if (raw > 0) {
                bool heavy = (raw >= 1024);
                int pts = raw & 1023;
                if (pts > 0) {
                    int col = heavy ? 1 : ((pts >= 50) ? 2 : 5);
                    kp_hud_draw_number(base_x + 48, armor_y[z], col, 3, pts, 0.55f);
                }
            }
        }
    }
}

static void kp_hud_draw_talk_and_hire(vrect_t vr, const player_state_t *ps)
{
    int enemy_talk = ps->stats[KP_STAT_HUD_ENEMY_TALK];
    int self_talk = ps->stats[KP_STAT_HUD_SELF_TALK];
    if (enemy_talk > 0 && enemy_talk < KP_MAX_IMAGES && cl.image_precache[enemy_talk]) {
        kp_hud_draw_pic_scaled(vr.x + vr.width / 2 - 16, vr.y + 8, 32, 32, cl.image_precache[enemy_talk]);
    } else if (self_talk > 0 && self_talk < KP_MAX_IMAGES && cl.image_precache[self_talk]) {
        kp_hud_draw_pic_scaled(vr.x + vr.width / 2 - 16, vr.y + 8, 32, 32, cl.image_precache[self_talk]);
    }

    int hire1 = ps->stats[KP_STAT_HUD_HIRE1];
    int hire2 = ps->stats[KP_STAT_HUD_HIRE2];
    int hx = vr.x + 8;
    int hy = vr.y + 8;
    if (hire1 > 0 && cl_kp.pic_hman_at) {
        qhandle_t hpic = (ps->stats[KP_STAT_HUD_HIRE1_CMD] == 1 && cl_kp.pic_hman_hold)
                             ? cl_kp.pic_hman_hold : cl_kp.pic_hman_at;
        kp_hud_draw_pic_scaled(hx, hy, 24, 32, hpic);
        kp_hud_draw_number(hx + 26, hy + 10, 1, 3, hire1, 0.5f);
        hy += 36;
    }
    if (hire2 > 0 && cl_kp.pic_hman_at) {
        qhandle_t hpic = (ps->stats[KP_STAT_HUD_HIRE2_CMD] == 1 && cl_kp.pic_hman_hold)
                             ? cl_kp.pic_hman_hold : cl_kp.pic_hman_at;
        kp_hud_draw_pic_scaled(hx, hy, 24, 32, hpic);
        kp_hud_draw_number(hx + 26, hy + 10, 1, 3, hire2, 0.5f);
    }
}

static void kp_skip_to_endif(const char **s)
{
    int depth = 1;
    while (*s && **s) {
        const char *tok = COM_Parse(s);
        if (!tok[0]) break;
        if (!strcmp(tok, "if")) {
            COM_SkipToken(s);
            depth++;
        } else if (!strcmp(tok, "endif")) {
            if (--depth <= 0) break;
        }
    }
}

static color_t kp_parse_rgb3(const char *col)
{
    color_t c = COLOR_WHITE;
    if (col && strlen(col) >= 3) {
        int r = Q_clip(col[0] - '0', 0, 9);
        int g = Q_clip(col[1] - '0', 0, 9);
        int b = Q_clip(col[2] - '0', 0, 9);
        c.r = (uint8_t)(r * 255 / 9);
        c.g = (uint8_t)(g * 255 / 9);
        c.b = (uint8_t)(b * 255 / 9);
        c.a = 255;
    }
    return c;
}

static void kp_execute_layout(vrect_t vr, const char *s, bool is_statusbar, const player_state_t *ps)
{
    if (!s || !s[0]) {
        return;
    }

    int x = vr.x;
    int y = vr.y;

    while (s && *s) {
        const char *tok = COM_Parse(&s);
        if (!tok[0]) {
            break;
        }

        if (!strcmp(tok, "xl")) {
            x = vr.x + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "xr")) {
            x = vr.x + vr.width + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "xv")) {
            x = vr.x + vr.width / 2 - 160 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "xm")) {
            x = vr.x + vr.width / 2 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "yt")) {
            y = vr.y + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "yb")) {
            y = vr.y + vr.height + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "yv")) {
            y = vr.y + vr.height / 2 - 120 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "ym")) {
            y = vr.y + vr.height / 2 + Q_atoi(COM_Parse(&s));
        } else if (!strcmp(tok, "if")) {
            int idx = Q_atoi(COM_Parse(&s));
            if (idx < 0 || idx >= KP_MAX_STATS || !ps->stats[idx]) {
                kp_skip_to_endif(&s);
            }
        } else if (!strcmp(tok, "endif")) {
            continue;
        } else if (!strcmp(tok, "hnum")) {
            int val = ps->stats[KP_STAT_HEALTH];
            int col = (val > 25) ? 0 : (((cl.frame.number >> 2) & 1) ? 3 : 4);
            kp_hud_draw_armor_zones(vr, ps);
            kp_hud_draw_number(vr.x + 84, vr.y + vr.height - 32, col, 3, val, 1.0f);
        } else if (!strcmp(tok, "anum")) {
            int icon_stat = Q_atoi(COM_Parse(&s));
            if (icon_stat >= 0 && icon_stat < KP_MAX_STATS) {
                int img = ps->stats[icon_stat];
                if (img > 0 && img < KP_MAX_IMAGES && cl.image_precache[img]) {
                    kp_hud_draw_pic_scaled(vr.x + vr.width - 40, vr.y + vr.height - 40, 32, 32,
                                           cl.image_precache[img]);
                }
            }
            int ammo = ps->stats[KP_STAT_AMMO];
            if (ammo >= 0) {
                kp_hud_draw_number(vr.x + vr.width - 96, vr.y + vr.height - 32, 0, 3, ammo, 1.0f);
            }
        } else if (!strcmp(tok, "wanum")) {
            int clip = ps->stats[KP_STAT_CLIP];
            if (clip >= 0) {
                kp_hud_draw_number(vr.x + vr.width - 96, vr.y + vr.height - 60, 5, 3, clip, 0.9f);
            }
        } else if (!strcmp(tok, "cnum")) {
            int cash = ps->stats[KP_STAT_CASH];
            if (cash >= 0) {
                if (cl_kp.pic_money) {
                    kp_hud_draw_pic_scaled(vr.x + vr.width - 36, vr.y + 8, 28, 28, cl_kp.pic_money);
                }
                kp_hud_draw_number(vr.x + vr.width - 108, vr.y + 10, 1, 4, cash, 0.9f);
            }
        } else if (!strcmp(tok, "bagcash")) {
            int bag = ps->stats[KP_STAT_BAGCASH];
            if (bag > 0) {
                kp_hud_draw_number(vr.x + vr.width - 108, vr.y + 38, 2, 4, bag, 0.8f);
            }
        } else if (!strcmp(tok, "frags")) {
            int frags = ps->stats[KP_STAT_FRAGS];
            kp_hud_draw_number(vr.x + vr.width - 64, vr.y + 8, 0, 3, frags, 0.9f);
        } else if (!strcmp(tok, "teams")) {
            int t1 = ps->stats[KP_STAT_TEAM1_SCORE];
            int t2 = ps->stats[KP_STAT_TEAM2_SCORE];
            kp_hud_draw_number(vr.x + vr.width - 108, vr.y + 66, 3, 4, t1, 0.75f);
            kp_hud_draw_number(vr.x + vr.width - 108, vr.y + 90, 1, 4, t2, 0.75f);
        } else if (!strcmp(tok, "rnum")) {
            // Armor zones are already displayed alongside the silhouette in hnum
            continue;
        } else if (!strcmp(tok, "talk") || !strcmp(tok, "hire")) {
            // Handled cleanly once below
            continue;
        } else if (!strcmp(tok, "time")) {
            continue;
        } else if (!strcmp(tok, "pic")) {
            int stat_idx = Q_atoi(COM_Parse(&s));
            if (is_statusbar && (stat_idx == KP_STAT_CASH_PICKUP ||
                                 stat_idx == KP_STAT_AMMO_ICON ||
                                 stat_idx == KP_STAT_CLIP_ICON ||
                                 stat_idx == KP_STAT_PICKUP_ICON ||
                                 stat_idx == KP_STAT_ARMOR1 ||
                                 stat_idx == KP_STAT_ARMOR3)) {
                // Statusbar pic slots are rendered cleanly by hnum/anum/cnum/stat_string
                continue;
            }
            if (stat_idx >= 0 && stat_idx < KP_MAX_STATS) {
                int img = ps->stats[stat_idx];
                if (img > 0 && img < KP_MAX_IMAGES && cl.image_precache[img]) {
                    int w = 0, h = 0;
                    R_GetPicSize(&w, &h, cl.image_precache[img]);
                    if (w > 0 && h > 0) {
                        kp_hud_draw_pic_scaled(x, y, w, h, cl.image_precache[img]);
                    }
                }
            }
        } else if (!strcmp(tok, "picn")) {
            const char *pname = COM_Parse(&s);
            qhandle_t p = R_RegisterTempPic(pname);
            if (p) {
                int w = 0, h = 0;
                R_GetPicSize(&w, &h, p);
                if (w > 0 && h > 0) {
                    kp_hud_draw_pic_scaled(x, y, w, h, p);
                }
            }
        } else if (!strcmp(tok, "num")) {
            int w = Q_atoi(COM_Parse(&s));
            int stat_idx = Q_atoi(COM_Parse(&s));
            if (stat_idx >= 0 && stat_idx < KP_MAX_STATS) {
                kp_hud_draw_number(x, y, 0, w, ps->stats[stat_idx], 0.9f);
            }
        } else if (!strcmp(tok, "stat_string")) {
            int str_stat = Q_atoi(COM_Parse(&s));
            int icon_stat = is_statusbar ? Q_atoi(COM_Parse(&s)) : -1;
            int px = vr.x + vr.width / 2 - 80;
            int py = vr.y + vr.height - 46;
            if (icon_stat >= 0 && icon_stat < KP_MAX_STATS) {
                int img = ps->stats[icon_stat];
                if (img > 0 && img < KP_MAX_IMAGES && cl.image_precache[img]) {
                    int w = 0, h = 0;
                    R_GetPicSize(&w, &h, cl.image_precache[img]);
                    if (w > 0 && h > 0) {
                        int dh = 28;
                        int dw = max(16, (w * dh) / h);
                        kp_hud_draw_pic_scaled(px, py - 4, dw, dh, cl.image_precache[img]);
                        px += dw + 6;
                    }
                }
            }
            if (str_stat >= 0 && str_stat < KP_MAX_STATS) {
                int cs_idx = ps->stats[str_stat];
                if (cs_idx > 0 && cs_idx < KP_MAX_CONFIGSTRINGS && cl.configstrings[cs_idx][0]) {
                    SCR_DrawString(px, py + 6, UI_DROPSHADOW, COLOR_WHITE, cl.configstrings[cs_idx]);
                }
            }
        } else if (!strcmp(tok, "dmstr")) {
            color_t col = kp_parse_rgb3(COM_Parse(&s));
            const char *txt = COM_Parse(&s);
            SCR_DrawString(x, y, UI_DROPSHADOW, col, txt);
        } else if (!strcmp(tok, "ds")) {
            color_t col = kp_parse_rgb3(COM_Parse(&s));
            int cnum = Q_atoi(COM_Parse(&s));
            int ping = Q_atoi(COM_Parse(&s));
            int time_m = Q_atoi(COM_Parse(&s));
            int score = Q_atoi(COM_Parse(&s));
            const char *cname = (cnum >= 0 && cnum < MAX_CLIENTS && cl_kp.clientinfo[cnum].name[0])
                                    ? cl_kp.clientinfo[cnum].name : "(unknown)";
            char line[128];
            Q_snprintf(line, sizeof(line), "%-14.14s %3d %4d %5d", cname, ping, time_m, score);
            SCR_DrawString(x, y, UI_DROPSHADOW, col, line);
        } else if (!strcmp(tok, "leader")) {
            int cnum = Q_atoi(COM_Parse(&s));
            const char *cname = (cnum >= 0 && cnum < MAX_CLIENTS && cl_kp.clientinfo[cnum].name[0])
                                    ? cl_kp.clientinfo[cnum].name : "";
            if (cname[0]) {
                SCR_DrawString(vr.x + vr.width / 2, vr.y + 24, UI_CENTER | UI_DROPSHADOW,
                               COLOR_WHITE, va("CURRENT KINGPIN: %s", cname));
            }
        } else if (!strcmp(tok, "string")) {
            SCR_DrawString(x, y, UI_DROPSHADOW, COLOR_WHITE, COM_Parse(&s));
        } else if (!strcmp(tok, "string2")) {
            SCR_DrawString(x, y, UI_XORCOLOR | UI_DROPSHADOW, COLOR_WHITE, COM_Parse(&s));
        } else if (!strcmp(tok, "cstring")) {
            SCR_DrawString(x + 160, y, UI_CENTER | UI_DROPSHADOW, COLOR_WHITE, COM_Parse(&s));
        } else if (!strcmp(tok, "cstring2")) {
            SCR_DrawString(x + 160, y, UI_CENTER | UI_XORCOLOR | UI_DROPSHADOW, COLOR_WHITE, COM_Parse(&s));
        } else if (!strcmp(tok, "client")) {
            int cx = vr.x + vr.width / 2 - 160 + Q_atoi(COM_Parse(&s));
            int cy = vr.y + vr.height / 2 - 120 + Q_atoi(COM_Parse(&s));
            int cnum = Q_atoi(COM_Parse(&s));
            int score = Q_atoi(COM_Parse(&s));
            int ping = Q_atoi(COM_Parse(&s));
            int time_m = Q_atoi(COM_Parse(&s));
            const char *cname = (cnum >= 0 && cnum < MAX_CLIENTS && cl_kp.clientinfo[cnum].name[0])
                                    ? cl_kp.clientinfo[cnum].name : "(unknown)";
            SCR_DrawString(cx, cy, UI_DROPSHADOW, COLOR_WHITE,
                           va("%-14.14s %4d %3dms %3dm", cname, score, ping, time_m));
        }
    }

    if (is_statusbar) {
        kp_hud_draw_talk_and_hire(vr, ps);
    }
}

void CL_KP_DrawHUD(vrect_t hud_vrect, int32_t playernum, const player_state_t *ps)
{
    (void)playernum;
    if (!ps) {
        return;
    }
    if (ps->stats[KP_STAT_HIDE_HUD] && !ps->stats[KP_STAT_FORCE_HUD]) {
        return;
    }
    kp_execute_layout(hud_vrect, cl.configstrings[KP_CS_STATUSBAR], true, ps);
}

void CL_KP_DrawLayout(vrect_t hud_vrect, const cg_server_data_t *data, int32_t playernum, const player_state_t *ps)
{
    (void)playernum;
    if (!data || !ps || !data->layout[0]) {
        return;
    }
    kp_execute_layout(hud_vrect, data->layout, false, ps);
}
