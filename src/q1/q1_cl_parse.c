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
#include "q1/q1_loc.h"
#include "q1/q1_online.h"
#include "q1/q1_server.h"
#include "client/client.h"
#include "client/enhanced_effects.h"
#include "client/gamepad.h"
#include "client/liquid_splash.h"
#include "client/pickup_visibility.h"
#include "client/sound/sound.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/relight.h"
#include "renderer/decals.h"

static void Q1_CL_AddWorldDecal(const vec3_t pos, float radius, r_decal_kind_t kind)
{
    if (!R_Decals_Enabled())
        return;
    static const vec3_t dirs[6] = {
        {  0.0f,  0.0f,  1.0f }, {  0.0f,  0.0f, -1.0f },
        {  1.0f,  0.0f,  0.0f }, { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f }, {  0.0f, -1.0f,  0.0f },
    };
    const float now = (float)q1_cl.time;
    for (int i = 0; i < 6; i++) {
        R_Decals_Add(pos, dirs[i], radius, frand() * (2.0f * M_PIf),
                     kind, COLOR_WHITE, now);
    }
}
#include "common/zone.h"
#include "system/system.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool q1_demo_seeking = false;

static void Q1_CL_AssignStaticEntityClusters(q1_cl_entity_t *se);

static void Q1_ExtractBareMapName(const char *model_path, char *out, size_t out_size)
{
    if (!model_path || !out || out_size == 0) return;
    const char *p = model_path;
    if (!Q_strncasecmp(p, "maps/", 5) || !Q_strncasecmp(p, "maps\\", 5)) {
        p += 5;
    }
    Q_strlcpy(out, p, out_size);
    size_t len = strlen(out);
    if (len >= 4 && !Q_stricmp(out + len - 4, ".bsp")) {
        out[len - 4] = '\0';
    }
}

void Q1_CL_ReloadMapMedia(void)
{
    if (!q1_cl.model_names[1][0]) return;

    char bare_map[MAX_QPATH];
    Q1_ExtractBareMapName(q1_cl.model_names[1], bare_map, sizeof(bare_map));

    /* Load worldmodel BEFORE R_BeginRegistration so GL_LoadWorld / VK_World_Load
     * can inspect worldspawn liquid alpha and un-watervised metadata (#54). */
    if (q1_cl.worldmodel) {
        BSP_Free(q1_cl.worldmodel);
        q1_cl.worldmodel = NULL;
    }
    BSP_Load(q1_cl.model_names[1], &q1_cl.worldmodel);

    if (++q1_cls.ref_registration_epoch == 0)
        q1_cls.ref_registration_epoch = 1;
    R_BeginRegistration(bare_map);

    q1_cl.model_precache[1] = 0; /* World is rendered via R_BeginRegistration */
    {
        const char *pf_names[Q1_MAX_MODELS];
        int pf_count = 0;
        for (int i = 2; i < Q1_MAX_MODELS && q1_cl.model_names[i][0]; i++) {
            if (q1_cl.model_names[i][0] != '*')
                pf_names[pf_count++] = q1_cl.model_names[i];
        }
        if (pf_count > 1)
            R_PrefetchModels(pf_names, pf_count);
    }
    for (int i = 2; i < Q1_MAX_MODELS && q1_cl.model_names[i][0]; i++) {
        q1_cl.model_precache[i] = R_RegisterModel(q1_cl.model_names[i]);
    }

    /* Beam models for lightning/temp entities (slot 3 = TE_BEAM progs/beam.mdl with bolt2 fallback) */
    q1_cl.beam_models[0] = R_RegisterModel("progs/bolt.mdl");
    q1_cl.beam_models[1] = R_RegisterModel("progs/bolt2.mdl");
    q1_cl.beam_models[2] = R_RegisterModel("progs/bolt3.mdl");
    q1_cl.beam_models[3] = R_RegisterModel("progs/beam.mdl");
    if (!q1_cl.beam_models[3]) {
        q1_cl.beam_models[3] = q1_cl.beam_models[1];
    }

    R_EndRegistration();

    /* Invalidate cached player translated skins & CSQC pics so they re-upload on the active renderer */
    for (int i = 0; i < Q1_MAX_SCOREBOARD; i++) {
        q1_cl.scores[i].translated_skin = 0;
        q1_cl.scores[i].translated_skin_index = -1;
        Q1_CL_InvalidatePlayerSkin(i);
    }
    Q1_CSQC_InvalidatePics();
    Q1_CL_ClearSimpleIconCache();

    /* Re-register sounds */
    S_BeginRegistration();
    for (int i = 1; i < Q1_MAX_SOUNDS && q1_cl.sound_names[i][0]; i++) {
        q1_cl.sound_precache[i] = S_RegisterSound(q1_cl.sound_names[i]);
    }
    q1_cl.sfx_wizhit    = S_RegisterSound("wizard/hit.wav");
    q1_cl.sfx_knighthit = S_RegisterSound("hknight/hit.wav");
    q1_cl.sfx_tink1     = S_RegisterSound("weapons/tink1.wav");
    q1_cl.sfx_ric1      = S_RegisterSound("weapons/ric1.wav");
    q1_cl.sfx_ric2      = S_RegisterSound("weapons/ric2.wav");
    q1_cl.sfx_ric3      = S_RegisterSound("weapons/ric3.wav");
    q1_cl.sfx_r_exp3    = S_RegisterSound("weapons/r_exp3.wav");
    q1_cl.ambient_sfx[0] = S_RegisterSound("ambience/water1.wav");
    q1_cl.ambient_sfx[1] = S_RegisterSound("ambience/wind2.wav");
    q1_cl.ambient_sfx[2] = S_RegisterSound("ambience/water1.wav");
    q1_cl.ambient_sfx[3] = S_RegisterSound("ambience/hum1.wav");
    S_EndRegistration();

    /* Refresh static entity leaf clusters against the active worldmodel */
    if (q1_cl.worldmodel && q1_cl.worldmodel->nodes && q1_cl.static_entities) {
        for (int i = 0; i < q1_cl.num_static_entities; i++) {
            Q1_CL_AssignStaticEntityClusters(&q1_cl.static_entities[i]);
        }
    }

    /* Apply custom skybox and worldspawn fog/heightfog (and re-apply after live GL <-> VK switch) */
    if (q1_cl.skybox_active && q1_cl.skybox_name[0]) {
        Q1_CL_SetSkybox(q1_cl.skybox_name);
    } else if (q1_cl.worldmodel && q1_cl.worldmodel->q1_data &&
               q1_cl.worldmodel->q1_data->worldspawn.sky[0]) {
        Q1_CL_SetSkybox(q1_cl.worldmodel->q1_data->worldspawn.sky);
    }
    if (q1_cl.worldmodel && q1_cl.worldmodel->q1_data) {
        const q1_worldspawn_meta_t *ws = &q1_cl.worldmodel->q1_data->worldspawn;
        if (ws->has_fog && q1_cl.fog.density <= 0.0f) {
            Q1_CL_SetFog(ws->fog_density, ws->fog_color[0], ws->fog_color[1], ws->fog_color[2], 0.0f);
        } else if (ws->has_fog_color && !q1_cl.fog.has_color) {
            Q1_CL_SetFog(0.0f, ws->fog_color[0], ws->fog_color[1], ws->fog_color[2], 0.0f);
        }
        if (ws->has_heightfog && q1_cl.heightfog.cur.density <= 0.0f) {
            player_heightfog_t hf;
            memset(&hf, 0, sizeof(hf));
            hf.density = ws->heightfog_density;
            hf.falloff = ws->heightfog_falloff;
            VectorCopy(ws->heightfog_start_color, hf.start.color);
            hf.start.dist = ws->heightfog_start_dist;
            VectorCopy(ws->heightfog_end_color, hf.end.color);
            hf.end.dist = ws->heightfog_end_dist;
            Q1_CL_SetHeightFog(&hf, 0.0f);
        }
    }

    /* Apply modern Quake worldspawn "music" key if present (QuakeSpasm/Ironwail convention) */
    if (!Com_GameIsHexen2Family() && q1_cl.worldmodel && q1_cl.worldmodel->q1_data &&
        q1_cl.worldmodel->q1_data->worldspawn.music[0]) {
        Q1_CL_RefreshLevelMusic();
    }

    /* Apply SlopStudio RLIT lightstyle & atmosphere overrides for Quake / Hexen II */
    if (q1_cl.worldmodel && q1_cl.worldmodel->relight) {
        const bsp_relight_t *rl = q1_cl.worldmodel->relight;
        if (rl->has_lightstyles && rl->lightstyles) {
            for (uint32_t li = 0; li < rl->num_lightstyles; li++) {
                const rlit_lightstyle_entry_t *ls = &rl->lightstyles[li];
                if (!ls->has_pattern || ls->style < 0 || ls->style >= Q1_MAX_LIGHTSTYLES) {
                    continue;
                }
                bool is_default = (!q1_cl.lightstyles[ls->style][0] ||
                                   strcmp(q1_cl.lightstyles[ls->style], "m") == 0);
                if (is_default || !rl->preserved_bsp_styles) {
                    Q_strlcpy(q1_cl.lightstyles[ls->style],
                              ls->start_off ? "a" : ls->pattern,
                              sizeof(q1_cl.lightstyles[ls->style]));
                }
            }
        }
        if (RLIT_AtmosphereEnabled() && rl->atmosphere.present) {
            const rlit_atmosphere_t *atm = &rl->atmosphere;
            if (atm->has_sky && atm->skybox[0]) {
                Q1_CL_SetSkybox(atm->skybox);
                if (atm->has_rotation_axis || atm->has_rotation_speed) {
                    vec3_t axis = { 0.0f, 0.0f, 1.0f };
                    if (atm->has_rotation_axis) VectorCopy(atm->rotation_axis, axis);
                    R_SetSky(atm->skybox, atm->has_rotation_speed ? atm->rotation_speed : 0.0f, 1, axis);
                }
            }
            if (atm->has_fog && atm->fog_enabled && atm->fog_density > 0.0f) {
                Q1_CL_SetFog(atm->fog_density, atm->fog_color[0], atm->fog_color[1], atm->fog_color[2], 0.0f);
            }
        }
    }
}

void Q1_CL_ClearState(void)
{
    Q1_CSQC_Shutdown();
    if (q1_cl.worldmodel) {
        BSP_Free(q1_cl.worldmodel);
        q1_cl.worldmodel = NULL;
    }

    Z_Freep(&q1_cl.entities);
    Z_Freep(&q1_cl.static_entities);
    Z_Freep(&q1_cl.static_sounds);
    Z_Freep(&q1_cl.particles);

    qhandle_t saved_conchars = q1_cl.conchars_pic;
    qhandle_t saved_conback  = q1_cl.conback_pic;

    memset(&q1_cl, 0, sizeof(q1_cl));
    q1_cl.conchars_pic = saved_conchars;
    q1_cl.conback_pic  = saved_conback;
    q1_cl.viewheight = Q1_DEFAULT_VIEWHEIGHT;
    q1_cl.viewmodel_alpha = Q1_ENTALPHA_DEFAULT;
    q1_cl.viewmodel_frame_interval = 0.1f;
    q1_cl.protocol = Q1_PROTOCOL_NETQUAKE;

    for (int i = 0; i < Q1_MAX_SCOREBOARD; i++) {
        q1_cl.scores[i].translated_colors = -1;
        q1_cl.scores[i].translated_skin_index = -1;
    }
    for (int i = 0; i < Q1_MAX_LIGHTSTYLES; i++) {
        q1_cl.lightstyles[i][0] = 'm';
        q1_cl.lightstyles[i][1] = '\0';
    }

    SZ_Clear(&q1_cls.message);
    H2_CL_ClearEffects();
    CL_EnhancedFX_Clear();
    CL_LiquidSplash_Reset();
    S_StopAllSounds();
    Q1_CL_StopCDTrack();
    CL_Q1_SetUnderwater(false);
}

void Q1_CL_CenterPrint(const char *str)
{
    if (!str) return;
    Q_strlcpy(q1_cl.centerstring, str, sizeof(q1_cl.centerstring));
    q1_cl.centertime_off = 2.0;
    q1_cl.centertime_start = q1_cl.time;

    int lines = 1;
    for (const char *p = q1_cl.centerstring; *p; p++) {
        if (*p == '\n') lines++;
    }
    q1_cl.center_lines = lines;
}

/* =========================================================================
 * Demo playback & recording (.dem)
 * ========================================================================= */

void Q1_CL_FinishTimeDemo(void)
{
    q1_cls.timedemo = false;
    int frames = (int)com_framenum - q1_cls.td_startframe - 1;
    double elapsed = (Sys_Milliseconds() * 0.001) - q1_cls.td_starttime;
    if (elapsed <= 0.0) elapsed = 1.0;
    Com_Printf("%d frames %.2f seconds %.1f fps\n", frames, elapsed, (double)frames / elapsed);
}

void Q1_CL_StopPlayback(void)
{
    if (Com_GameIsQW()) {
        QW_CL_StopPlayback();
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_StopPlayback();
        return;
    }
    if (!q1_cls.demoplayback) return;

    if (q1_cls.demofile) {
        FS_CloseFile(q1_cls.demofile);
        q1_cls.demofile = 0;
    }
    Z_Freep(&q1_cls.demo_frames);
    q1_cls.demo_frame_count = 0;
    q1_cls.demo_frame_cap = 0;
    q1_cls.demo_speed = 1.0;
    q1_cls.demo_paused = false;
    q1_cls.demoplayback = false;
    q1_cls.state = Q1_CA_DISCONNECTED;
    q1_cls.signon = 0;
    CL_Q1_SyncState(false, false, -1);

    if (q1_cls.timedemo) {
        Q1_CL_FinishTimeDemo();
    }
}

void Q1_CL_NextDemo(void)
{
    if (q1_cls.demonum < 0) return;

    if (q1_cls.demonum >= Q1_MAX_DEMOS || !q1_cls.demos[q1_cls.demonum][0]) {
        q1_cls.demonum = 0;
        if (!q1_cls.demos[0][0]) {
            q1_cls.demonum = -1;
            return;
        }
    }

    char demo_name[64];
    Q_strlcpy(demo_name, q1_cls.demos[q1_cls.demonum], sizeof(demo_name));
    q1_cls.demonum++;

    /* Invoke Q1_CL_PlayDemo directly so Q1_PlayDemo_f does not reset demonum = -1 */
    cvar_t *td = Cvar_FindVar("timedemo");
    Q1_CL_PlayDemo(demo_name, td && td->integer != 0);
}

void Q1_CL_PlayDemo(const char *name, bool timedemo)
{
    if (Com_GameIsQW()) {
        QW_CL_PlayDemo(name, timedemo);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_PlayDemo(name, timedemo);
        return;
    }
    if (!name || !name[0]) {
        Com_Printf("Usage: playdemo <demoname>\n");
        return;
    }

    Q1_CL_Disconnect();

    char path[MAX_QPATH];
    Q_strlcpy(path, name, sizeof(path));
    size_t len = strlen(path);
    if (len < 4 || Q_stricmp(path + len - 4, ".dem") != 0) {
        Q_strlcat(path, ".dem", sizeof(path));
    }

    qhandle_t f = 0;
    int64_t fsize = FS_OpenFile(path, &f, FS_MODE_READ);
    if (!f || fsize <= 0) {
        if (f) FS_CloseFile(f);
        Com_Printf("ERROR: couldn't open demo '%s'\n", path);
        q1_cls.demonum = -1;
        return;
    }

    /* Read ASCII CD track line terminated by '\n' */
    int track = 0;
    bool neg = false;
    bool got_nl = false;
    for (int i = 0; i < 32; i++) {
        char c = 0;
        if (FS_Read(&c, 1, f) != 1) break;
        if (c == '\n') {
            got_nl = true;
            break;
        }
        if (c == '-') neg = true;
        else if (c >= '0' && c <= '9') track = track * 10 + (c - '0');
    }
    if (!got_nl) {
        FS_CloseFile(f);
        Com_Printf("ERROR: invalid demo header in '%s'\n", path);
        q1_cls.demonum = -1;
        return;
    }
    if (neg) track = -track;

    Com_Printf("Playing demo from %s (track %d).\n", path, track);
    Q1_CL_ClearState();

    q1_cls.demofile = f;
    q1_cls.demoplayback = true;
    q1_cls.forcetrack = track;
    q1_cls.demo_speed = 1.0;
    q1_cls.demo_paused = false;
    q1_cls.demo_data_offset = FS_Tell(f);
    q1_cls.demo_start_time = 0.0;
    q1_cls.demo_end_time = 0.0;
    Z_Freep(&q1_cls.demo_frames);
    q1_cls.demo_frame_count = 0;
    q1_cls.demo_frame_cap = 0;

    /* Index demo block offsets for instant demo_seek / demo_rewind */
    double last_t = 0.0;
    bool got_start = false;
    for (;;) {
        int64_t ofs = FS_Tell(f);
        byte hdr[16];
        if (FS_Read(hdr, sizeof(hdr), f) != (int)sizeof(hdr)) break;
        uint32_t blen = RL32(hdr);
        if (blen == 0 || blen > Q1_MAX_MSGLEN) break;
        byte peek[8];
        size_t to_read = min((size_t)blen, sizeof(peek));
        if (FS_Read(peek, to_read, f) != (int)to_read) break;
        if (blen > to_read) {
            if (FS_Seek(f, (int64_t)(blen - to_read), SEEK_CUR) < 0) break;
        }
        if (to_read >= 5 && peek[0] == Q1_SVC_TIME) {
            double t = (double)LongToFloat(RL32(peek + 1));
            if (!got_start) {
                q1_cls.demo_start_time = t;
                got_start = true;
            }
            last_t = t;
            q1_cls.demo_end_time = t;
        }
        if (q1_cls.demo_frame_count >= q1_cls.demo_frame_cap) {
            int ncap = q1_cls.demo_frame_cap ? q1_cls.demo_frame_cap * 2 : 256;
            q1_cls.demo_frames = Z_Realloc(q1_cls.demo_frames, (size_t)ncap * sizeof(*q1_cls.demo_frames));
            q1_cls.demo_frame_cap = ncap;
        }
        q1_cls.demo_frames[q1_cls.demo_frame_count].file_offset = ofs;
        q1_cls.demo_frames[q1_cls.demo_frame_count].time = last_t;
        q1_cls.demo_frame_count++;
    }
    FS_Seek(f, q1_cls.demo_data_offset, SEEK_SET);

    q1_cls.state = Q1_CA_CONNECTED;
    q1_cls.signon = 0;
    q1_cls.timedemo = timedemo;
    if (timedemo) {
        q1_cls.td_startframe = (int)com_framenum;
        q1_cls.td_lastframe = -1;
        q1_cls.td_starttime = Sys_Milliseconds() * 0.001;
    }

    CL_Q1_SyncState(false, true, -1);
    Q1_Menu_Close();
    Con_Close(true);
}

void Q1_CL_RecordDemo(const char *name, const char *mapname, int track)
{
    if (Com_GameIsQW()) {
        (void)mapname;
        (void)track;
        QW_CL_RecordDemo(name);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        (void)mapname;
        (void)track;
        HW_CL_RecordDemo(name);
        return;
    }
    if (!name || !name[0]) {
        Com_Printf("Usage: record <demoname> [map [cdtrack]]\n");
        return;
    }

    if (strstr(name, "..") || strchr(name, '/') || strchr(name, '\\')) {
        Com_Printf("record: invalid demo name '%s'\n", name);
        return;
    }

    Q1_CL_StopDemo();

    if (mapname && mapname[0]) {
        Q1_CL_Disconnect();
        if (q1_sv.active) {
            for (int i = 0; i < q1_svs.maxclients; i++) {
                if (q1_svs.clients[i].active) {
                    q1_host_client = &q1_svs.clients[i];
                    Q1_SV_DropClient(false);
                }
            }
        }
        Q1_SV_SpawnServer(mapname);
        if (!q1_sv.active) return;
        Q1_CL_EstablishConnection("local");
    }

    char path[MAX_QPATH];
    Q_snprintf(path, sizeof(path), "%s.dem", name);

    qhandle_t f = 0;
    FS_OpenFile(path, &f, FS_MODE_WRITE);
    if (!f) {
        Com_Printf("ERROR: couldn't open '%s' for demo recording\n", path);
        return;
    }

    char hdr[32];
    int n = Q_snprintf(hdr, sizeof(hdr), "%d\n", track);
    FS_Write(hdr, (size_t)n, f);

    q1_cls.demofile = f;
    q1_cls.demorecording = true;
    q1_cls.forcetrack = track;
    Com_Printf("Recording demo to %s.\n", path);
}

void Q1_CL_WriteDemoMessage(const sizebuf_t *msg)
{
    if (!q1_cls.demorecording || !q1_cls.demofile || !msg) return;

    byte hdr[16];
    uint32_t a0 = 0, a1 = 0, a2 = 0;
    memcpy(&a0, &q1_cl.viewangles[0], 4);
    memcpy(&a1, &q1_cl.viewangles[1], 4);
    memcpy(&a2, &q1_cl.viewangles[2], 4);
    WL32(hdr + 0, (uint32_t)msg->cursize);
    WL32(hdr + 4, a0);
    WL32(hdr + 8, a1);
    WL32(hdr + 12, a2);
    FS_Write(hdr, sizeof(hdr), q1_cls.demofile);
    if (msg->cursize > 0) {
        FS_Write(msg->data, msg->cursize, q1_cls.demofile);
    }
}

void Q1_CL_StopDemo(void)
{
    if (Com_GameIsQW()) {
        QW_CL_StopDemo();
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_StopDemo();
        return;
    }
    if (!q1_cls.demorecording) return;

    byte end_buf[16];
    sizebuf_t end_msg;
    SZ_InitWrite(&end_msg, end_buf, sizeof(end_buf));
    SZ_WriteByte(&end_msg, Q1_SVC_DISCONNECT);
    Q1_CL_WriteDemoMessage(&end_msg);

    if (q1_cls.demofile) {
        FS_CloseFile(q1_cls.demofile);
        q1_cls.demofile = 0;
    }
    q1_cls.demorecording = false;
    Com_Printf("Completed demo.\n");
}

static int Q1_CL_GetDemoMessage(sizebuf_t *out_msg)
{
    if (!q1_cls.demoplayback || !q1_cls.demofile) return 0;

    if (q1_cls.signon == Q1_SIGNONS && !q1_demo_seeking) {
        if (q1_cls.timedemo) {
            if (q1_cls.td_lastframe == (int)com_framenum) return 0;
            q1_cls.td_lastframe = (int)com_framenum;
            if ((int)com_framenum == q1_cls.td_startframe + 1) {
                q1_cls.td_starttime = Sys_Milliseconds() * 0.001;
            }
        } else if (q1_cls.demo_paused || q1_cl.time <= q1_cl.mtime[0]) {
            return 0;
        }
    }

    byte hdr[16];
    if (FS_Read(hdr, sizeof(hdr), q1_cls.demofile) != (int)sizeof(hdr)) {
        Q1_CL_StopPlayback();
        Q1_CL_NextDemo();
        return 0;
    }

    uint32_t msg_len = RL32(hdr + 0);
    if (msg_len == 0 || msg_len > out_msg->maxsize || msg_len > Q1_MAX_MSGLEN) {
        Com_WPrintf("Q1 demo: invalid block size %u, stopping playback\n", msg_len);
        Q1_CL_StopPlayback();
        return 0;
    }

    VectorCopy(q1_cl.mviewangles[0], q1_cl.mviewangles[1]);
    q1_cl.mviewangles[0][0] = LongToFloat(RL32(hdr + 4));
    q1_cl.mviewangles[0][1] = LongToFloat(RL32(hdr + 8));
    q1_cl.mviewangles[0][2] = LongToFloat(RL32(hdr + 12));

    SZ_Clear(out_msg);
    byte *dst = SZ_GetSpace(out_msg, msg_len);
    if (FS_Read(dst, msg_len, q1_cls.demofile) != (int)msg_len) {
        Com_WPrintf("Q1 demo: truncated block (%u bytes), stopping playback\n", msg_len);
        Q1_CL_StopPlayback();
        return 0;
    }

    return 1;
}

bool Q1_CL_DemoSeek(double target_time)
{
    if (Com_GameIsQW()) {
        return QW_CL_DemoSeek(target_time);
    }
    if (Com_GameIsHexenWorld()) {
        return HW_CL_DemoSeek(target_time);
    }
    if (!q1_cls.demoplayback || !q1_cls.demofile) {
        Com_Printf("Not playing a demo.\n");
        return false;
    }
    if (target_time < 0.0) target_time = 0.0;
    if (q1_cls.demo_end_time > 0.0 && target_time > q1_cls.demo_end_time) {
        target_time = q1_cls.demo_end_time;
    }

    if (target_time < q1_cl.mtime[0] || q1_cls.signon < Q1_SIGNONS) {
        if (FS_Seek(q1_cls.demofile, q1_cls.demo_data_offset, SEEK_SET) < 0) {
            return false;
        }
        CL_EnhancedFX_Clear();
        CL_LiquidSplash_Reset();
        q1_cls.signon = 0;
        Q1_CL_ClearState();
    }

    static byte seek_buf[Q1_MAX_MSGLEN];
    sizebuf_t msg;
    SZ_InitWrite(&msg, seek_buf, sizeof(seek_buf));

    q1_demo_seeking = true;
    int safety = 0;
    while (q1_cls.demoplayback && safety++ < 200000) {
        int r = Q1_CL_GetDemoMessage(&msg);
        if (r <= 0) break;
        Q1_CL_ParseServerMessage(&msg);
        if (q1_cls.signon == Q1_SIGNONS && q1_cl.mtime[0] >= target_time) {
            break;
        }
    }
    q1_demo_seeking = false;

    if (q1_cls.demoplayback) {
        q1_cl.time = q1_cl.mtime[0];
        q1_cl.oldtime = q1_cl.time;
        S_StopAllSounds();
        return true;
    }
    return false;
}

bool Q1_CL_DemoRewind(double delta_seconds)
{
    if (Com_GameIsQW()) {
        return QW_CL_DemoRewind(delta_seconds);
    }
    if (Com_GameIsHexenWorld()) {
        return HW_CL_DemoRewind(delta_seconds);
    }
    if (!q1_cls.demoplayback) {
        Com_Printf("Not playing a demo.\n");
        return false;
    }
    if (delta_seconds <= 0.0) delta_seconds = 5.0;
    double target = q1_cl.time - delta_seconds;
    if (target < q1_cls.demo_start_time) target = q1_cls.demo_start_time;
    return Q1_CL_DemoSeek(target);
}

bool Q1_CL_IsDemoPlayback(void)
{
    if (Com_GameIsQW()) {
        return QW_CL_IsDemoPlayback();
    }
    if (Com_GameIsHexenWorld()) {
        return HW_CL_IsDemoPlayback();
    }
    return q1_cls.demoplayback;
}

bool Q1_CL_GetDemoBarInfo(float *out_progress, bool *out_paused, float *out_speed,
                          double *out_cur_time, double *out_total_time)
{
    if (Com_GameIsQW()) {
        return QW_CL_GetDemoBarInfo(out_progress, out_paused, out_speed,
                                    out_cur_time, out_total_time);
    }
    if (Com_GameIsHexenWorld()) {
        return HW_CL_GetDemoBarInfo(out_progress, out_paused, out_speed,
                                    out_cur_time, out_total_time);
    }
    if (!q1_cls.demoplayback || q1_cls.signon != Q1_SIGNONS) {
        return false;
    }
    double dur = q1_cls.demo_end_time - q1_cls.demo_start_time;
    double elapsed = q1_cl.time - q1_cls.demo_start_time;
    if (elapsed < 0.0) elapsed = 0.0;
    float progress = (dur > 0.001) ? Q_clipf((float)(elapsed / dur), 0.0f, 1.0f) : 0.0f;
    if (out_progress)   *out_progress = progress;
    if (out_paused)     *out_paused = q1_cls.demo_paused;
    if (out_speed)      *out_speed = (float)(q1_cls.demo_speed > 0.0 ? q1_cls.demo_speed : 1.0);
    if (out_cur_time)   *out_cur_time = elapsed;
    if (out_total_time) *out_total_time = (dur > 0.0) ? dur : 0.0;
    return true;
}

void Q1_CL_DemoSeekPercent(float percent)
{
    if (Com_GameIsQW()) {
        QW_CL_DemoSeekPercent(percent);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_DemoSeekPercent(percent);
        return;
    }
    if (!q1_cls.demoplayback) return;
    double dur = q1_cls.demo_end_time - q1_cls.demo_start_time;
    if (dur <= 0.001) return;
    float p = Q_clipf(percent, 0.0f, 99.5f) * 0.01f;
    Q1_CL_DemoSeek(q1_cls.demo_start_time + dur * (double)p);
}

void Q1_CL_DemoStep(int delta_frames)
{
    if (Com_GameIsQW()) {
        QW_CL_DemoStep(delta_frames);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_DemoStep(delta_frames);
        return;
    }
    if (!q1_cls.demoplayback || !delta_frames) return;
    if (q1_cls.demo_frame_count > 0 && q1_cls.demo_frames) {
        int cur = 0;
        for (int i = 0; i < q1_cls.demo_frame_count; i++) {
            if (q1_cls.demo_frames[i].time <= q1_cl.time + 0.0005) {
                cur = i;
            } else {
                break;
            }
        }
        int target_idx = Q_clip(cur + delta_frames, 0, q1_cls.demo_frame_count - 1);
        q1_cls.demo_paused = true;
        Q1_CL_DemoSeek(q1_cls.demo_frames[target_idx].time);
    } else {
        q1_cls.demo_paused = true;
        double target = q1_cl.time + (double)delta_frames * (1.0 / 72.0);
        if (target < q1_cls.demo_start_time) target = q1_cls.demo_start_time;
        Q1_CL_DemoSeek(target);
    }
}

void Q1_CL_DemoAdjustSpeed(bool faster)
{
    if (Com_GameIsQW()) {
        QW_CL_DemoAdjustSpeed(faster);
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_DemoAdjustSpeed(faster);
        return;
    }
    static const double speeds[] = { 0.125, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0 };
    double cur = (q1_cls.demo_speed > 0.0) ? q1_cls.demo_speed : 1.0;
    int idx = 3;
    for (int i = 0; i < (int)q_countof(speeds); i++) {
        if (fabs(cur - speeds[i]) < 0.05) {
            idx = i;
            break;
        }
        if (speeds[i] < cur) idx = i;
    }
    if (faster) {
        idx = (idx + 1 < (int)q_countof(speeds)) ? (idx + 1) : 0;
    } else {
        idx = (idx > 0) ? (idx - 1) : 0;
    }
    q1_cls.demo_speed = speeds[idx];
}

void Q1_CL_DemoPauseToggle(void)
{
    if (Com_GameIsQW()) {
        QW_CL_DemoPauseToggle();
        return;
    }
    if (Com_GameIsHexenWorld()) {
        HW_CL_DemoPauseToggle();
        return;
    }
    if (!q1_cls.demoplayback) return;
    q1_cls.demo_paused = !q1_cls.demo_paused;
}

static void Q1_CL_PruneAutoDemos(int max_keep)
{
    if (max_keep <= 0) return;
    int count = 0;
    void **list = FS_ListFiles("", ".dem", FS_TYPE_REAL | FS_SEARCH_STRIPEXT, &count);
    if (!list || count <= 0) {
        if (list) FS_FreeList(list);
        return;
    }
    const char *autos[512];
    int n_auto = 0;
    for (int i = 0; i < count && n_auto < (int)q_countof(autos); i++) {
        const char *name = (const char *)list[i];
        if (name && !Q_strncasecmp(name, "auto_", 5)) {
            autos[n_auto++] = name;
        }
    }
    /* Lexicographical sort puts oldest YYYYMMDD_HHMMSS timestamps first */
    for (int i = 0; i < n_auto; i++) {
        for (int j = i + 1; j < n_auto; j++) {
            if (Q_stricmp(autos[j], autos[i]) < 0) {
                const char *tmp = autos[i];
                autos[i] = autos[j];
                autos[j] = tmp;
            }
        }
    }
    int to_delete = n_auto - max_keep;
    for (int i = 0; i < to_delete; i++) {
        FS_RemoveFile(va("%s.dem", autos[i]));
    }
    FS_FreeList(list);
}

void Q1_CL_MaybeAutoRecord(const char *mapname)
{
    if (q1_cls.demoplayback || q1_cls.demorecording) return;
    cvar_t *ar = Cvar_FindVar("cl_autorecord");
    if (!ar || !ar->integer) return;

    time_t now = time(NULL);
    struct tm tmbuf;
    memset(&tmbuf, 0, sizeof(tmbuf));
#ifdef _WIN32
    localtime_s(&tmbuf, &now);
#else
    localtime_r(&now, &tmbuf);
#endif
    char stem[96];
    Q1_CL_FormatAutoDemoName(mapname,
                             tmbuf.tm_year + 1900, tmbuf.tm_mon + 1, tmbuf.tm_mday,
                             tmbuf.tm_hour, tmbuf.tm_min, tmbuf.tm_sec,
                             stem, sizeof(stem));
    cvar_t *ar_max = Cvar_FindVar("cl_autorecord_max");
    if (ar_max && ar_max->integer > 0) {
        Q1_CL_PruneAutoDemos(ar_max->integer > 1 ? ar_max->integer - 1 : 0);
    }
    Q1_CL_RecordDemo(stem, NULL, q1_cl.cdtrack);
}

/* =========================================================================
 * Protocol 15 / 666 / 999 server message parser
 * ========================================================================= */

static bool H2_CL_IsHexen2Protocol(int proto)
{
    return proto == H2_PROTOCOL_RAVEN_111 || proto == H2_PROTOCOL_RAVEN_112;
}

static void Q1_CL_ParseServerInfo(sizebuf_t *msg)
{
    Q1_CL_ClearState();

    int proto = SZ_ReadLong(msg);
    if (proto != Q1_PROTOCOL_NETQUAKE &&
        proto != Q1_PROTOCOL_FITZQUAKE &&
        proto != Q1_PROTOCOL_RMQ &&
        !H2_CL_IsHexen2Protocol(proto)) {
        Com_WPrintf("Q1_CL_ParseServerInfo: unsupported protocol %d\n", proto);
        Q1_CL_Disconnect();
        return;
    }
    q1_cl.protocol = proto;
    if (proto == Q1_PROTOCOL_RMQ) {
        uint32_t pflags = (uint32_t)SZ_ReadLong(msg);
        uint32_t unsupported = 0u;
        if (!Q1_ValidateRMQProtocolFlags(pflags, &unsupported)) {
            Q1_CL_Disconnect();
            Com_Error(ERR_DROP,
                      "Q1_CL_ParseServerInfo: unsupported RMQ protocol 999 flags 0x%08x (full=0x%08x)",
                      unsupported, pflags);
            return;
        }
        q1_cl.protocol_flags = pflags;
    } else {
        q1_cl.protocol_flags = 0u;
    }

    q1_cl.maxclients = SZ_ReadByte(msg);
    if (q1_cl.maxclients < 1 || q1_cl.maxclients > Q1_MAX_SCOREBOARD) {
        Com_WPrintf("Q1_CL_ParseServerInfo: bad maxclients %d\n", q1_cl.maxclients);
        Q1_CL_Disconnect();
        return;
    }
    q1_cl.gametype = SZ_ReadByte(msg);
    char raw_levelname[128];
    Q1_MSG_ReadString(msg, raw_levelname, sizeof(raw_levelname));
    Q1_Loc_Expand(raw_levelname, q1_cl.levelname, sizeof(q1_cl.levelname));
    q1_cl.mapname_banner_time = 4.0;

    Com_Printf("\n%s\n", q1_cl.levelname);

    int num_models = 1;
    for (;;) {
        char str[MAX_QPATH];
        Q1_MSG_ReadString(msg, str, sizeof(str));
        if (!str[0] || Q1_MSG_ReadBad(msg)) break;
        if (num_models < Q1_MAX_MODELS) {
            Q_strlcpy(q1_cl.model_names[num_models], str, sizeof(q1_cl.model_names[num_models]));
            num_models++;
        }
    }

    int num_sounds = 1;
    for (;;) {
        char str[MAX_QPATH];
        Q1_MSG_ReadString(msg, str, sizeof(str));
        if (!str[0] || Q1_MSG_ReadBad(msg)) break;
        if (num_sounds < Q1_MAX_SOUNDS) {
            Q_strlcpy(q1_cl.sound_names[num_sounds], str, sizeof(q1_cl.sound_names[num_sounds]));
            num_sounds++;
        }
    }

    q1_cl.loading = true;
    Q1_CL_ReloadMapMedia();
    q1_cl.loading = false;
    Q1_CSQC_Init();
    {
        char bare_map[64];
        Q1_ExtractBareMapName(q1_cl.model_names[1], bare_map, sizeof(bare_map));
        Q1_Online_UpdatePresence(bare_map, q1_cl.gametype ? "deathmatch" : "coop",
                                 1, q1_cl.maxclients, NULL);
    }
}

static void Q1_CL_ParseBaseline(sizebuf_t *msg, q1_entity_state_t *out, int version)
{
    if (H2_CL_IsHexen2Protocol(q1_cl.protocol)) {
        out->modelindex = SZ_ReadWord(msg);
        out->frame      = SZ_ReadByte(msg);
        out->colormap   = SZ_ReadByte(msg);
        out->skin       = SZ_ReadByte(msg);
        out->scale      = (byte)SZ_ReadByte(msg);
        out->drawflags  = (byte)SZ_ReadByte(msg);
        out->abslight   = (byte)SZ_ReadByte(msg);
        for (int i = 0; i < 3; i++) {
            out->origin[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
            out->angles[i] = Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags);
        }
        out->alpha = Q1_ENTALPHA_DEFAULT;
        return;
    }

    int bits = (version == 2) ? SZ_ReadByte(msg) : 0;
    if (bits < 0) bits = 0;

    out->modelindex = (bits & Q1_B_LARGEMODEL) ? SZ_ReadWord(msg) : SZ_ReadByte(msg);
    out->frame      = (bits & Q1_B_LARGEFRAME) ? SZ_ReadWord(msg) : SZ_ReadByte(msg);
    out->colormap   = SZ_ReadByte(msg);
    out->skin       = SZ_ReadByte(msg);

    for (int i = 0; i < 3; i++) {
        out->origin[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        out->angles[i] = Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags);
    }

    out->alpha = (bits & Q1_B_ALPHA) ? (byte)SZ_ReadByte(msg) : Q1_ENTALPHA_DEFAULT;
    out->scale = (bits & Q1_B_SCALE) ? (byte)SZ_ReadByte(msg) : Q1_ENTSCALE_DEFAULT;
}

static void Q1_CL_ParseClientdata(sizebuf_t *msg)
{
    uint32_t bits = (uint32_t)SZ_ReadWord(msg);

    if (H2_CL_IsHexen2Protocol(q1_cl.protocol)) {
        if (bits & Q1_SU_VIEWHEIGHT) {
            q1_cl.viewheight = (float)Q1_MSG_ReadChar(msg);
        } else {
            q1_cl.viewheight = Q1_DEFAULT_VIEWHEIGHT;
        }
        if (bits & Q1_SU_IDEALPITCH) {
            q1_cl.idealpitch = (float)Q1_MSG_ReadChar(msg);
        } else {
            q1_cl.idealpitch = 0.0f;
        }
        if (bits & H2_SU_IDEALROLL) {
            (void)Q1_MSG_ReadChar(msg);
        }

        VectorCopy(q1_cl.mvelocity[0], q1_cl.mvelocity[1]);
        for (int i = 0; i < 3; i++) {
            if (bits & (Q1_SU_PUNCH1 << i)) {
                q1_cl.punchangle[i] = (float)Q1_MSG_ReadChar(msg);
            } else {
                q1_cl.punchangle[i] = 0.0f;
            }
            if (bits & (Q1_SU_VELOCITY1 << i)) {
                q1_cl.mvelocity[0][i] = (float)Q1_MSG_ReadChar(msg) * 16.0f;
            } else {
                q1_cl.mvelocity[0][i] = 0.0f;
            }
        }

        if (bits & Q1_SU_ITEMS) {
            int items = SZ_ReadLong(msg);
            if (q1_cl.items != items) {
                for (int i = 0; i < 32; i++) {
                    if ((items & (1 << i)) && !(q1_cl.items & (1 << i))) {
                        q1_cl.item_gettime[i] = q1_cl.time;
                    }
                }
                q1_cl.items = items;
            }
        }

        q1_cl.onground = (bits & Q1_SU_ONGROUND) != 0;
        q1_cl.inwater  = (bits & Q1_SU_INWATER) != 0;

        int weaponframe = (bits & Q1_SU_WEAPONFRAME) ? SZ_ReadByte(msg) : q1_cl.stats[Q1_STAT_WEAPONFRAME];
        int armor       = (bits & Q1_SU_ARMOR)       ? SZ_ReadByte(msg) : q1_cl.stats[Q1_STAT_ARMOR];
        int weapon      = (bits & Q1_SU_WEAPON)      ? SZ_ReadWord(msg) : q1_cl.stats[Q1_STAT_WEAPON];

        q1_cl.stats[Q1_STAT_WEAPONFRAME] = weaponframe;
        q1_cl.stats[Q1_STAT_ARMOR]       = armor;
        q1_cl.stats[Q1_STAT_WEAPON]      = weapon;

        if (weapon != q1_cl.viewmodel_index) {
            q1_cl.viewmodel_index = weapon;
            q1_cl.viewmodel_frame = weaponframe;
            q1_cl.viewmodel_oldframe = weaponframe;
            q1_cl.viewmodel_frame_time = q1_cl.time;
        } else if (weaponframe != q1_cl.viewmodel_frame) {
            q1_cl.viewmodel_oldframe = q1_cl.viewmodel_frame;
            q1_cl.viewmodel_frame = weaponframe;
            q1_cl.viewmodel_frame_time = q1_cl.time;
        }
        return;
    }

    if (bits & Q1_SU_EXTEND1) bits |= ((uint32_t)SZ_ReadByte(msg) << 16);
    if (bits & Q1_SU_EXTEND2) bits |= ((uint32_t)SZ_ReadByte(msg) << 24);

    if (bits & Q1_SU_VIEWHEIGHT) {
        q1_cl.viewheight = (float)Q1_MSG_ReadChar(msg);
    } else {
        q1_cl.viewheight = Q1_DEFAULT_VIEWHEIGHT;
    }

    if (bits & Q1_SU_IDEALPITCH) {
        q1_cl.idealpitch = (float)Q1_MSG_ReadChar(msg);
    } else {
        q1_cl.idealpitch = 0.0f;
    }

    VectorCopy(q1_cl.mvelocity[0], q1_cl.mvelocity[1]);
    for (int i = 0; i < 3; i++) {
        if (bits & (Q1_SU_PUNCH1 << i)) {
            q1_cl.punchangle[i] = (float)Q1_MSG_ReadChar(msg);
        } else {
            q1_cl.punchangle[i] = 0.0f;
        }
        if (bits & (Q1_SU_VELOCITY1 << i)) {
            q1_cl.mvelocity[0][i] = (float)Q1_MSG_ReadChar(msg) * 16.0f;
        } else {
            q1_cl.mvelocity[0][i] = 0.0f;
        }
    }

    int items = SZ_ReadLong(msg);
    if (q1_cl.items != items) {
        for (int i = 0; i < 32; i++) {
            if ((items & (1 << i)) && !(q1_cl.items & (1 << i))) {
                q1_cl.item_gettime[i] = q1_cl.time;
            }
        }
        q1_cl.items = items;
    }

    q1_cl.onground = (bits & Q1_SU_ONGROUND) != 0;
    q1_cl.inwater  = (bits & Q1_SU_INWATER) != 0;

    int weaponframe = (bits & Q1_SU_WEAPONFRAME) ? SZ_ReadByte(msg) : 0;
    int armor       = (bits & Q1_SU_ARMOR)       ? SZ_ReadByte(msg) : 0;
    int weapon      = (bits & Q1_SU_WEAPON)      ? SZ_ReadByte(msg) : 0;
    int health      = SZ_ReadShort(msg);
    int ammo        = SZ_ReadByte(msg);
    int shells      = SZ_ReadByte(msg);
    int nails       = SZ_ReadByte(msg);
    int rockets     = SZ_ReadByte(msg);
    int cells       = SZ_ReadByte(msg);
    int activewep   = SZ_ReadByte(msg);

    if (bits & Q1_SU_WEAPON2)      weapon |= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_ARMOR2)       armor  |= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_AMMO2)        ammo   |= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_SHELLS2)      shells |= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_NAILS2)       nails  |= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_ROCKETS2)     rockets|= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_CELLS2)       cells  |= (SZ_ReadByte(msg) << 8);
    if (bits & Q1_SU_WEAPONFRAME2) weaponframe |= (SZ_ReadByte(msg) << 8);
    q1_cl.viewmodel_alpha = (bits & Q1_SU_WEAPONALPHA) ? (byte)SZ_ReadByte(msg) : Q1_ENTALPHA_DEFAULT;

    int prev_health = q1_cl.stats[Q1_STAT_HEALTH];
    q1_cl.stats[Q1_STAT_WEAPONFRAME]  = weaponframe;
    q1_cl.stats[Q1_STAT_ARMOR]        = armor;
    q1_cl.stats[Q1_STAT_WEAPON]       = weapon;
    q1_cl.stats[Q1_STAT_HEALTH]       = health;
    q1_cl.stats[Q1_STAT_AMMO]         = ammo;
    q1_cl.stats[Q1_STAT_SHELLS]       = shells;
    q1_cl.stats[Q1_STAT_NAILS]        = nails;
    q1_cl.stats[Q1_STAT_ROCKETS]      = rockets;
    q1_cl.stats[Q1_STAT_CELLS]        = cells;
    q1_cl.stats[Q1_STAT_ACTIVEWEAPON] = activewep;

    /* Clear any residual death/damage roll tilt when respawning (#127) */
    if (prev_health <= 0 && health > 0) {
        q1_cl.v_dmg_time = 0.0f;
        q1_cl.v_dmg_roll = 0.0f;
        q1_cl.v_dmg_pitch = 0.0f;
        if (q1_cl.viewangles[ROLL] != 0.0f) {
            q1_cl.viewangles[ROLL] = 0.0f;
            CL_Q1_SetViewAngles(q1_cl.viewangles);
        }
    }

    if (weapon != q1_cl.viewmodel_index) {
        q1_cl.viewmodel_index = weapon;
        q1_cl.viewmodel_frame = weaponframe;
        q1_cl.viewmodel_oldframe = weaponframe;
        q1_cl.viewmodel_frame_time = q1_cl.time;
        q1_cl.viewmodel_frame_interval = 0.1f;
    } else if (weaponframe != q1_cl.viewmodel_frame) {
        if (q1_cl.viewmodel_frame == 0 && weaponframe > 0 && !q1_cls.demoplayback) {
            IN_Gamepad_HapticQ1WeaponFire(activewep);
        }
        double elapsed = q1_cl.time - q1_cl.viewmodel_frame_time;
        if (elapsed >= 0.01 && elapsed <= 0.15) {
            q1_cl.viewmodel_frame_interval = (float)elapsed;
        } else {
            q1_cl.viewmodel_frame_interval = 0.1f;
        }
        q1_cl.viewmodel_oldframe = q1_cl.viewmodel_frame;
        q1_cl.viewmodel_frame = weaponframe;
        q1_cl.viewmodel_frame_time = q1_cl.time;
    }
}

static void Q1_CL_ParseStartSoundPacket(sizebuf_t *msg)
{
    int field_mask = SZ_ReadByte(msg);
    if (field_mask < 0) return;

    float volume = (field_mask & Q1_SND_VOLUME) ? ((float)SZ_ReadByte(msg) / 255.0f) : 1.0f;
    float attenuation = (field_mask & Q1_SND_ATTENUATION) ? ((float)SZ_ReadByte(msg) / 64.0f) : 1.0f;

    int ent, channel;
    if (field_mask & Q1_SND_LARGEENTITY) {
        ent = SZ_ReadWord(msg);
        channel = SZ_ReadByte(msg);
    } else {
        int ch = SZ_ReadWord(msg);
        ent = ch >> 3;
        channel = ch & 7;
    }

    int sound_num = (field_mask & Q1_SND_LARGESOUND) ? SZ_ReadWord(msg) : SZ_ReadByte(msg);

    vec3_t pos;
    for (int i = 0; i < 3; i++) {
        pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
    }

    if (sound_num <= 0 || sound_num >= Q1_MAX_SOUNDS) return;

    /* Track remote player firing sounds for held-weapon shading in Q1/Q1RE/QW */
    if ((Com_GameIsQ1() || Com_GameIsQ1RE() || Com_GameIsQW()) &&
        ent >= 1 && ent <= Q1_MAX_PLAYER_WEAPON_SLOTS &&
        q1_cl.sound_names[sound_num][0]) {
        pickup_visibility_family_t sfx_fam =
            PickupVisibilityClassifyQ1Sound(q1_cl.sound_names[sound_num]);
        if (sfx_fam != PICKUP_VISIBILITY_FAMILY_NONE) {
            q1_cl.player_weapon_family[ent - 1] = (uint8_t)sfx_fam;
        }
    }

    if (q1_demo_seeking) return;
    qhandle_t sfx = q1_cl.sound_precache[sound_num];
    if (!sfx) return;

    S_StartSound(pos, ent, channel, sfx, volume, attenuation, 0.0f);
}

static void Q1_CL_ParseStaticSound(sizebuf_t *msg, int version)
{
    vec3_t org;
    for (int i = 0; i < 3; i++) {
        org[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
    }
    int sound_num = (version == 2) ? SZ_ReadWord(msg) : SZ_ReadByte(msg);
    float vol = (float)SZ_ReadByte(msg) / 255.0f;
    float atten = (float)SZ_ReadByte(msg) / 64.0f;

    if (sound_num <= 0 || sound_num >= Q1_MAX_SOUNDS) return;
    q1_static_sound_t *ss = Q1_CL_AllocStaticSound();
    if (!ss) return;

    VectorCopy(org, ss->origin);
    ss->sfx = q1_cl.sound_precache[sound_num];
    ss->vol = vol;
    ss->atten = atten;
    ss->next_time = 0.0;
}

static void Q1_CL_ParseUpdate(sizebuf_t *msg, uint32_t bits)
{
    if (q1_cls.signon == Q1_SIGNONS - 1) {
        q1_cls.signon = Q1_SIGNONS;
        /* Signon complete: start inside [mtime[1], mtime[0]] when a prior snapshot exists (#107) */
        q1_cl.time = (!q1_cls.demoplayback &&
                      q1_cl.mtime[1] > 0.0 && q1_cl.mtime[0] > q1_cl.mtime[1] &&
                      (q1_cl.mtime[0] - q1_cl.mtime[1]) <= 0.1)
                         ? q1_cl.mtime[1]
                         : q1_cl.mtime[0];
        q1_cl.oldtime = q1_cl.time;
        CL_Q1_SyncState(true, q1_cls.demoplayback, (q1_cl.viewentity > 0) ? (q1_cl.viewentity - 1) : 0);
        if (!q1_cls.demoplayback) {
            Con_Close(true);
            Q1_Menu_Close();
            const char *mname = (q1_cl.model_names[1][0]) ? q1_cl.model_names[1] : q1_cl.levelname;
            Q1_CL_MaybeAutoRecord(mname);
        }
    }

    if (bits & Q1_U_MOREBITS) {
        bits |= ((uint32_t)SZ_ReadByte(msg) << 8);
    }
    if (q1_cl.protocol != Q1_PROTOCOL_NETQUAKE) {
        if (bits & Q1_U_EXTEND1) bits |= ((uint32_t)SZ_ReadByte(msg) << 16);
        if (bits & Q1_U_EXTEND2) bits |= ((uint32_t)SZ_ReadByte(msg) << 24);
    }

    int num = (bits & Q1_U_LONGENTITY) ? SZ_ReadWord(msg) : SZ_ReadByte(msg);
    q1_cl_entity_t *ent = Q1_CL_EnsureEntity(num);
    if (!ent) {
        Com_WPrintf("Q1_CL_ParseUpdate: bad entity number %d\n", num);
        return;
    }
    if (num >= q1_cl.num_entities) {
        q1_cl.num_entities = num + 1;
    }

    bool forcelink = (ent->msgtime != q1_cl.mtime[1]);
    ent->msgtime = q1_cl.mtime[0];

    int modelidx = (bits & Q1_U_MODEL) ? SZ_ReadByte(msg) : ent->baseline.modelindex;
    int frame    = (bits & Q1_U_FRAME) ? SZ_ReadByte(msg) : ent->baseline.frame;
    int colormap = (bits & Q1_U_COLORMAP) ? SZ_ReadByte(msg) : ent->baseline.colormap;
    int skin     = (bits & Q1_U_SKIN) ? SZ_ReadByte(msg) : ent->baseline.skin;
    int effects  = (bits & Q1_U_EFFECTS) ? SZ_ReadByte(msg) : ent->baseline.effects;

    VectorCopy(ent->msg_origins[0], ent->msg_origins[1]);
    VectorCopy(ent->msg_angles[0], ent->msg_angles[1]);

    ent->msg_origins[0][0] = (bits & Q1_U_ORIGIN1) ? Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags) : ent->baseline.origin[0];
    ent->msg_angles[0][0]  = (bits & Q1_U_ANGLE1)  ? Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags) : ent->baseline.angles[0];
    ent->msg_origins[0][1] = (bits & Q1_U_ORIGIN2) ? Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags) : ent->baseline.origin[1];
    ent->msg_angles[0][1]  = (bits & Q1_U_ANGLE2)  ? Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags) : ent->baseline.angles[1];
    ent->msg_origins[0][2] = (bits & Q1_U_ORIGIN3) ? Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags) : ent->baseline.origin[2];
    ent->msg_angles[0][2]  = (bits & Q1_U_ANGLE3)  ? Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags) : ent->baseline.angles[2];

    byte alpha = ent->baseline.alpha;
    byte scale = ent->baseline.scale ? ent->baseline.scale : Q1_ENTSCALE_DEFAULT;
    byte colormod[3] = { 0, 0, 0 };
    byte glow_size = 0, glow_color = 0;
    float lerpfinish = 0.0f;
    if (q1_cl.protocol != Q1_PROTOCOL_NETQUAKE) {
        if (bits & Q1_U_ALPHA)      alpha = (byte)SZ_ReadByte(msg);
        if (bits & Q1_U_SCALE)      scale = (byte)SZ_ReadByte(msg);
        if (bits & Q1_U_FRAME2)     frame |= (SZ_ReadByte(msg) << 8);
        if (bits & Q1_U_MODEL2)     modelidx |= (SZ_ReadByte(msg) << 8);
        if (bits & Q1_U_LERPFINISH) {
            int lf_byte = SZ_ReadByte(msg);
            if (lf_byte > 0) {
                lerpfinish = (float)lf_byte / 255.0f;
            }
        }
        if (q1_cl.protocol == Q1_PROTOCOL_RMQ) {
            if (bits & Q1_U_EFFECTS2) effects |= (SZ_ReadByte(msg) << 8);
            if (bits & Q1_U_COLORMOD) {
                colormod[0] = (byte)SZ_ReadByte(msg);
                colormod[1] = (byte)SZ_ReadByte(msg);
                colormod[2] = (byte)SZ_ReadByte(msg);
            }
            if (bits & Q1_U_GLOW) {
                glow_size  = (byte)SZ_ReadByte(msg);
                glow_color = (byte)SZ_ReadByte(msg);
            }
        }
    }

    float interval = (lerpfinish > 0.001f) ? lerpfinish : 0.1f;

    if (modelidx != ent->modelindex) {
        forcelink = true;
        ent->oldframe = frame;
        ent->frame = frame;
        ent->frame_start_time = q1_cl.time;
        ent->frame_interval = interval;
    } else if (frame != ent->frame) {
        if (lerpfinish > 0.001f) {
            ent->frame_interval = lerpfinish;
        } else {
            double dt_frame = q1_cl.time - ent->frame_start_time;
            ent->frame_interval = (dt_frame >= 0.01 && dt_frame <= 0.15) ? (float)dt_frame : 0.1f;
        }
        ent->oldframe = ent->frame;
        ent->frame = frame;
        ent->frame_start_time = q1_cl.time;
    }

    ent->modelindex  = modelidx;
    ent->colormap    = colormap;
    ent->skinnum     = skin;
    ent->effects     = effects;
    ent->alpha       = alpha;
    ent->scale       = scale;
    ent->colormod[0] = colormod[0];
    ent->colormod[1] = colormod[1];
    ent->colormod[2] = colormod[2];
    ent->glow_size   = glow_size;
    ent->glow_color  = glow_color;
    ent->lerpfinish  = lerpfinish;
    ent->is_step     = (bits & Q1_U_STEP) != 0;

    if (forcelink) {
        VectorCopy(ent->msg_origins[0], ent->msg_origins[1]);
        VectorCopy(ent->msg_origins[0], ent->origin);
        VectorCopy(ent->msg_origins[0], ent->step_origin_old);
        VectorCopy(ent->msg_origins[0], ent->step_origin_new);
        VectorCopy(ent->msg_angles[0], ent->msg_angles[1]);
        VectorCopy(ent->msg_angles[0], ent->angles);
        VectorCopy(ent->msg_angles[0], ent->step_angles_old);
        VectorCopy(ent->msg_angles[0], ent->step_angles_new);
        ent->movelerp_start = q1_cl.time;
        ent->movelerp_interval = interval;
        ent->forcelink = true;
        ent->trail_valid = false;
    } else if (ent->is_step) {
        if (!VectorCompare(ent->msg_origins[0], ent->step_origin_new) ||
            !VectorCompare(ent->msg_angles[0], ent->step_angles_new)) {
            VectorCopy(ent->origin, ent->step_origin_old);
            VectorCopy(ent->msg_origins[0], ent->step_origin_new);
            VectorCopy(ent->angles, ent->step_angles_old);
            VectorCopy(ent->msg_angles[0], ent->step_angles_new);
            ent->movelerp_start = q1_cl.time;
            ent->movelerp_interval = interval;
        }
    }
}

static bool H2_CL_ParseTempEntity(sizebuf_t *msg, int type)
{
    if (type >= H2_TE_STREAM_LIGHTNING_SMALL && type <= H2_TE_STREAM_FAMINE) {
        int ent = SZ_ReadShort(msg);
        int tag_flags = SZ_ReadByte(msg);
        int dur = SZ_ReadByte(msg);
        int beam_skin = 0;
        if (type == H2_TE_STREAM_COLORBEAM) {
            beam_skin = SZ_ReadByte(msg);
        }
        vec3_t start, end;
        for (int i = 0; i < 3; i++) start[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) end[i]   = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        (void)tag_flags;
        (void)dur;
        if (R_EnhancedFX_IsEnabled()) {
            static cvar_t *cv_chase = NULL;
            if (!cv_chase) cv_chase = Cvar_FindVar("chase_active");
            const bool local_fp = (ent == q1_cl.viewentity && ent > 0 &&
                                   !(cv_chase && cv_chase->integer));
            vec3_t bstart;
            VectorCopy(start, bstart);
            if (local_fp) {
                Q1_CL_GetViewmodelBarrelTip(bstart, NULL, NULL);
            }
            const int bm_flags = local_fp ? CL_FX_MUZZLE_FIRST_PERSON : CL_FX_MUZZLE_THIRD_PERSON;
            int key = 2000 + ((ent & 0xff) * 8) + (tag_flags & 7);
            if (type == H2_TE_STREAM_LIGHTNING || type == H2_TE_STREAM_LIGHTNING_SMALL) {
                static const float lrgb[3] = { 0.55f, 0.85f, 1.0f };
                CL_EnhancedFX_UpdateColoredLightningBeam(key, bstart, end, lrgb);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, end, CL_FX_PACK_RGB(140, 220, 255),
                                               (type == H2_TE_STREAM_LIGHTNING) ? 1.05f : 0.80f, false, bm_flags);
                CL_EnhancedFX_SpawnImpact(end, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(145, 220, 255), 8, 2);
            } else if (type == H2_TE_STREAM_SUNSTAFF1 || type == H2_TE_STREAM_SUNSTAFF2) {
                static const float sun_rgb[3] = { 1.0f, 0.84f, 0.25f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, end, sun_rgb,
                                               (type == H2_TE_STREAM_SUNSTAFF2) ? 7.5f : 5.0f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, end, CL_FX_PACK_RGB(255, 218, 66),
                                               (type == H2_TE_STREAM_SUNSTAFF2) ? 1.25f : 1.0f, true, bm_flags);
                CL_EnhancedFX_SpawnImpact(end, NULL, CL_FX_IMPACT_BLASTER, CL_FX_PACK_RGB(255, 215, 70), 10, 0);
            } else if (type == H2_TE_STREAM_ICECHUNKS) {
                static const float ice_rgb[3] = { 0.45f, 0.86f, 1.0f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, end, ice_rgb, 5.5f, 0.9f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, end, CL_FX_PACK_RGB(115, 224, 255),
                                               0.95f, true, bm_flags);
                CL_EnhancedFX_SpawnExplosion(end, CL_FX_EXPLO_ARCANE_ICE, 0.45f, ice_rgb);
            } else if (type == H2_TE_STREAM_COLORBEAM) {
                static const float cbeam_pal[5][3] = {
                    { 0.95f, 0.25f, 0.25f }, { 0.25f, 0.55f, 1.0f },
                    { 0.25f, 0.95f, 0.35f }, { 0.95f, 0.85f, 0.20f },
                    { 0.82f, 0.35f, 0.98f }
                };
                const float *rgb = cbeam_pal[(unsigned)beam_skin % 5u];
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, end, rgb, 5.0f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, end,
                                               CL_FX_PACK_RGB((int)(rgb[0] * 255.0f), (int)(rgb[1] * 255.0f), (int)(rgb[2] * 255.0f)),
                                               0.95f, true, bm_flags);
            } else if (type == H2_TE_STREAM_CHAIN) {
                static const float chain_rgb[3] = { 0.96f, 0.84f, 0.24f };
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, end, chain_rgb, 3.8f, 0.85f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, end, CL_FX_PACK_RGB(245, 214, 62),
                                               0.95f, true, bm_flags);
            } else {
                /* H2_TE_STREAM_GAZE / H2_TE_STREAM_FAMINE */
                static const float gaze_rgb[3] = { 0.96f, 0.20f, 0.32f };
                static const float fam_rgb[3]  = { 0.38f, 0.95f, 0.26f };
                const bool is_fam = (type == H2_TE_STREAM_FAMINE);
                CL_EnhancedFX_UpdateEnergyBeam(key, bstart, end,
                                               is_fam ? fam_rgb : gaze_rgb, 6.0f, 1.0f);
                CL_EnhancedFX_UpdateBeamMuzzle(key, bstart, end,
                                               is_fam ? CL_FX_PACK_RGB(96, 242, 66) : CL_FX_PACK_RGB(245, 52, 82),
                                               1.0f, true, bm_flags);
            }
            return true;
        }
        int color = 208;
        if (type == H2_TE_STREAM_SUNSTAFF1 || type == H2_TE_STREAM_SUNSTAFF2) color = 168;
        else if (type == H2_TE_STREAM_ICECHUNKS) color = 144;
        else if (type == H2_TE_STREAM_GAZE || type == H2_TE_STREAM_FAMINE) color = 250;
        vec3_t delta;
        VectorSubtract(end, start, delta);
        float len = VectorNormalize(delta);
        if (!isfinite(len) || len <= 0.0f)
            return true;
        if (len > 4096.0f)
            len = 4096.0f;
        for (float d = 0.0f; d < len; d += 12.0f) {
            vec3_t p;
            VectorMA(start, d, delta, p);
            Q1_CL_RunParticleEffect(p, vec3_origin, color, 2);
        }
        return true;
    }
    if (type == H2_TE_PARTICLEEXPLOSION) {
        vec3_t pos;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int color = SZ_ReadShort(msg);
        int radius = SZ_ReadShort(msg);
        int count = SZ_ReadShort(msg);
        if (R_EnhancedFX_IsEnabled()) {
            const uint32_t rgba = Q1_Palette_RGBA_Opaque()[color & 0xff];
            float rgb[3] = {
                (float)(rgba & 0xffu) / 255.0f,
                (float)((rgba >> 8) & 0xffu) / 255.0f,
                (float)((rgba >> 16) & 0xffu) / 255.0f
            };
            float sc = Q_clipf(radius > 0 ? ((float)radius / 48.0f) : 0.9f, 0.45f, 1.65f);
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, sc, rgb);
        } else {
            Q1_CL_ParticleExplosion2(pos, color & 0xff, max(count, 1));
        }
        return true;
    }
    return false;
}

static void Q1_CL_ParseTempEntity(sizebuf_t *msg)
{
    int type = SZ_ReadByte(msg);
    vec3_t pos;

    if (H2_CL_IsHexen2Protocol(q1_cl.protocol) && H2_CL_ParseTempEntity(msg, type)) {
        return;
    }

    switch (type) {
    case Q1_TE_WIZSPIKE:
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(115, 235, 72), 28, 0);
        else
            Q1_CL_RunParticleEffect(pos, vec3_origin, 20, 30);
        if (q1_cl.sfx_wizhit) S_StartSound(pos, -1, 0, q1_cl.sfx_wizhit, 1.0f, 1.0f, 0.0f);
        break;

    case Q1_TE_KNIGHTSPIKE:
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_BLASTER, CL_FX_PACK_RGB(255, 165, 45), 24, 0);
        else
            Q1_CL_RunParticleEffect(pos, vec3_origin, 226, 20);
        if (q1_cl.sfx_knighthit) S_StartSound(pos, -1, 0, q1_cl.sfx_knighthit, 1.0f, 1.0f, 0.0f);
        break;

    case Q1_TE_SPIKE:
    case Q1_TE_SUPERSPIKE: {
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, 0,
                                      (type == Q1_TE_SUPERSPIKE) ? 20 : 10, 0);
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, NULL);
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, 0, (type == Q1_TE_SUPERSPIKE) ? 20 : 10);
            Q1_CL_AddWorldDecal(pos, 5.0f, R_DECAL_BULLET);
        }
        int r = rand() % 5;
        if (r == 0 && q1_cl.sfx_tink1) {
            S_StartSound(pos, -1, 0, q1_cl.sfx_tink1, 1.0f, 1.0f, 0.0f);
        } else {
            int rr = rand() & 3;
            qhandle_t sfx = (rr == 1) ? q1_cl.sfx_ric1 : ((rr == 2) ? q1_cl.sfx_ric2 : q1_cl.sfx_ric3);
            if (sfx) S_StartSound(pos, -1, 0, sfx, 1.0f, 1.0f, 0.0f);
        }
        break;
    }

    case Q1_TE_GUNSHOT:
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_GUNSHOT, 0, 20, 0);
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, NULL);
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, 0, 20);
            Q1_CL_AddWorldDecal(pos, 5.0f, R_DECAL_BULLET);
        }
        break;

    case Q1_TE_EXPLOSION: {
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled()) {
            static const float eglow[3] = { 1.0f, 0.45f, 0.12f };
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_ROCKET, 1.0f, NULL);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, eglow);
        } else {
            Q1_CL_ParticleExplosion(pos);
            Q1_CL_AddWorldDecal(pos, 30.0f, R_DECAL_SCORCH);
        }
        q1_dlight_t *dl = Q1_CL_AllocDlight(0);
        if (dl) {
            Q1_CL_NudgeExplosionOrigin(q1_cl.worldmodel, pos, dl->origin);
            dl->radius = 350.0f;
            dl->die = q1_cl.time + 0.5;
            dl->decay = 300.0f;
            VectorSet(dl->color, 1.0f, 0.65f, 0.25f);
        }
        if (q1_cl.sfx_r_exp3) S_StartSound(pos, -1, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        break;
    }

    case Q1_TE_TAREXPLOSION:
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled()) {
            static const float tar_rgb[3] = { 0.65f, 0.22f, 0.95f };
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, 1.05f, tar_rgb);
        } else {
            Q1_CL_BlobExplosion(pos);
        }
        if (q1_cl.sfx_r_exp3) S_StartSound(pos, -1, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        break;

    case Q1_TE_LIGHTNING1:
        Q1_CL_ParseBeam(0, msg);
        break;
    case Q1_TE_LIGHTNING2:
        Q1_CL_ParseBeam(1, msg);
        break;
    case Q1_TE_LIGHTNING3:
        Q1_CL_ParseBeam(2, msg);
        break;
    case Q1_TE_BEAM:
        Q1_CL_ParseBeam(3, msg);
        break;

    case Q1_TE_LAVASPLASH:
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnSpecial(pos, vec3_origin, CL_FX_SPECIAL_LAVASPLASH, 0, 64, 1.0f, 0.0f);
        else
            Q1_CL_LavaSplash(pos);
        break;

    case Q1_TE_TELEPORT:
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnTeleporter(pos, CL_FX_TELEPORT_PLAYER);
        else
            Q1_CL_TeleportSplash(pos);
        break;

    case Q1_TE_EXPLOSION2: {
        pos[0] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[1] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        pos[2] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int cstart = SZ_ReadByte(msg);
        int clen   = SZ_ReadByte(msg);
        const uint32_t rgba = Q1_Palette_RGBA_Opaque()[cstart & 255];
        float rgb[3] = {
            (float)(rgba & 0xffu) / 255.0f,
            (float)((rgba >> 8) & 0xffu) / 255.0f,
            (float)((rgba >> 16) & 0xffu) / 255.0f
        };
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, 1.05f, rgb);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, rgb);
        } else {
            Q1_CL_ParticleExplosion2(pos, cstart, clen);
        }
        q1_dlight_t *dl = Q1_CL_AllocDlight(0);
        if (dl) {
            Q1_CL_NudgeExplosionOrigin(q1_cl.worldmodel, pos, dl->origin);
            dl->radius = 350.0f;
            dl->die = q1_cl.time + 0.5;
            dl->decay = 300.0f;
            VectorCopy(rgb, dl->color);
        }
        IN_Gamepad_HapticExplosion(Distance(pos, q1_cl.refdef_vieworg), 700.0f, 0.92f);
        if (q1_cl.sfx_r_exp3) S_StartSound(pos, -1, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        break;
    }

    case Q1_TE_BLOOD: {
        vec3_t dir;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) dir[i] = (float)(signed char)SZ_ReadByte(msg);
        int count = SZ_ReadByte(msg);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_BLOOD, 73, count, 0);
        else
            Q1_CL_BloodEffect(pos, dir, count);
        break;
    }

    case Q1_TE_SPARK: {
        vec3_t dir;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) dir[i] = (float)(signed char)SZ_ReadByte(msg);
        int count = SZ_ReadByte(msg);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnImpact(pos, dir, CL_FX_IMPACT_SPARKS, 232, count, 0);
        else
            Q1_CL_SparkEffect(pos, dir, count);
        break;
    }

    case Q1_TE_BLOODSHOWER: {
        vec3_t bmins, bmaxs;
        for (int i = 0; i < 3; i++) bmins[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) bmaxs[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        float speed = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int count = SZ_ReadWord(msg);
        if (R_EnhancedFX_IsEnabled()) {
            vec3_t mid, up = { 0.0f, 0.0f, 1.0f };
            VectorAvg(bmins, bmaxs, mid);
            CL_EnhancedFX_SpawnImpact(mid, up, CL_FX_IMPACT_BLOOD, 73, Q_clip(count, 24, 160), 1);
        } else {
            vec3_t vel = { 0.0f, 0.0f, speed * 0.25f };
            Q1_CL_ParticleCube(bmins, bmaxs, vel, count, 67, true, speed * 0.5f);
        }
        break;
    }

    case Q1_TE_EXPLOSIONRGB: {
        vec3_t rgb;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        rgb[0] = (float)SZ_ReadByte(msg) / 255.0f;
        rgb[1] = (float)SZ_ReadByte(msg) / 255.0f;
        rgb[2] = (float)SZ_ReadByte(msg) / 255.0f;
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, 1.05f, rgb);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, rgb);
            q1_dlight_t *dl = Q1_CL_AllocDlight(0);
            if (dl) {
                Q1_CL_NudgeExplosionOrigin(q1_cl.worldmodel, pos, dl->origin);
                dl->radius = 350.0f;
                dl->die = q1_cl.time + 0.5;
                dl->decay = 300.0f;
                VectorCopy(rgb, dl->color);
            }
            IN_Gamepad_HapticExplosion(Distance(pos, q1_cl.refdef_vieworg), 700.0f, 0.95f);
        } else {
            Q1_CL_ExplosionRGB(pos, rgb);
        }
        if (q1_cl.sfx_r_exp3) S_StartSound(pos, -1, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        break;
    }

    case Q1_TE_PARTICLECUBE: {
        vec3_t bmins, bmaxs, dir;
        for (int i = 0; i < 3; i++) bmins[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) bmaxs[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) dir[i]   = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int count = SZ_ReadWord(msg);
        int color = SZ_ReadByte(msg);
        bool grav = SZ_ReadByte(msg) != 0;
        float jit = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        Q1_CL_ParticleCube(bmins, bmaxs, dir, count, color, grav, jit);
        break;
    }

    case Q1_TE_PARTICLERAIN:
    case Q1_TE_PARTICLESNOW: {
        vec3_t bmins, bmaxs, dir;
        for (int i = 0; i < 3; i++) bmins[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) bmaxs[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) dir[i]   = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int count = SZ_ReadWord(msg);
        int color = SZ_ReadByte(msg);
        Q1_CL_ParticleRain(bmins, bmaxs, dir, count, color, (type == Q1_TE_PARTICLESNOW));
        break;
    }

    case Q1_TE_GUNSHOTQUAD:
    case Q1_TE_SPIKEQUAD:
    case Q1_TE_SUPERSPIKEQUAD: {
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled()) {
            static const float qrgb[3] = { 0.35f, 0.62f, 1.0f };
            CL_EnhancedFX_SpawnImpact(pos, NULL, CL_FX_IMPACT_SPARKS, CL_FX_PACK_RGB(90, 160, 255),
                                      (type == Q1_TE_SPIKEQUAD) ? 18 : 30, 2);
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BULLET, qrgb);
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, 208, (type == Q1_TE_SPIKEQUAD) ? 14 : 24);
        }
        break;
    }

    case Q1_TE_EXPLOSIONQUAD: {
        vec3_t blue = { 0.35f, 0.55f, 1.0f };
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_CUSTOM_RGB, 1.18f, blue);
            CL_EnhancedFX_StampExplosionDecal(pos, R_IMPACT_DECAL_EXPLOSION, blue);
            q1_dlight_t *dl = Q1_CL_AllocDlight(0);
            if (dl) {
                Q1_CL_NudgeExplosionOrigin(q1_cl.worldmodel, pos, dl->origin);
                dl->radius = 400.0f;
                dl->die = q1_cl.time + 0.5;
                dl->decay = 300.0f;
                VectorCopy(blue, dl->color);
            }
            IN_Gamepad_HapticExplosion(Distance(pos, q1_cl.refdef_vieworg), 780.0f, 1.0f);
        } else {
            Q1_CL_ExplosionRGB(pos, blue);
        }
        if (q1_cl.sfx_r_exp3) S_StartSound(pos, -1, 0, q1_cl.sfx_r_exp3, 1.0f, 1.0f, 0.0f);
        break;
    }

    case Q1_TE_SMALLFLASH: {
        vec3_t white = { 1.0f, 0.95f, 0.85f };
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        Q1_CL_CustomFlash(pos, 200.0f, 0.2f, white);
        break;
    }

    case Q1_TE_CUSTOMFLASH: {
        vec3_t rgb;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        float radius = (float)(SZ_ReadByte(msg) + 1) * 8.0f;
        float life   = (float)(SZ_ReadByte(msg) + 1) / 256.0f;
        rgb[0] = (float)SZ_ReadByte(msg) / 255.0f;
        rgb[1] = (float)SZ_ReadByte(msg) / 255.0f;
        rgb[2] = (float)SZ_ReadByte(msg) / 255.0f;
        Q1_CL_CustomFlash(pos, radius, life, rgb);
        break;
    }

    case Q1_TE_FLAMEJET: {
        vec3_t dir;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) dir[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int count = SZ_ReadByte(msg);
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnSpecial(pos, dir, CL_FX_SPECIAL_FLAME_STREAM, 232, max(count, 10), 1.0f, 0.0f);
        else
            Q1_CL_RunParticleEffect(pos, dir, 232, count);
        break;
    }

    case Q1_TE_PLASMABURN: {
        vec3_t cyan = { 0.4f, 0.7f, 1.0f };
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        Q1_CL_CustomFlash(pos, 180.0f, 0.25f, cyan);
        if (R_EnhancedFX_IsEnabled()) {
            CL_EnhancedFX_SpawnExplosion(pos, CL_FX_EXPLO_PLASMA, 0.70f, cyan);
            CL_EnhancedFX_StampImpactDecal(pos, NULL, R_IMPACT_DECAL_BLASTER, cyan);
        } else {
            Q1_CL_RunParticleEffect(pos, vec3_origin, 208, 24);
        }
        break;
    }

    case Q1_TE_POINTPARTICLES: {
        int eff = SZ_ReadWord(msg);
        vec3_t vel;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) vel[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int count = SZ_ReadWord(msg);
        Q1_CL_PointParticles(eff, pos, vel, count);
        break;
    }

    case Q1_TE_TRAILPARTICLES: {
        int eff = SZ_ReadWord(msg);
        vec3_t end;
        for (int i = 0; i < 3; i++) pos[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) end[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        Q1_CL_TrailParticles(eff, pos, end);
        break;
    }

    default:
        Com_DPrintf("Q1_CL_ParseTempEntity: unknown type %d\n", type);
        break;
    }
}

void H2_CL_ParseInventoryUpdate(sizebuf_t *msg)
{
    if (!msg) return;
    int test = SZ_ReadByte(msg);
    if (test < 0) return;

    uint32_t sc1 = 0, sc2 = 0;
    if (test & (1u << 0)) sc1 |= ((uint32_t)SZ_ReadByte(msg) << 0);
    if (test & (1u << 1)) sc1 |= ((uint32_t)SZ_ReadByte(msg) << 8);
    if (test & (1u << 2)) sc1 |= ((uint32_t)SZ_ReadByte(msg) << 16);
    if (test & (1u << 3)) sc1 |= ((uint32_t)SZ_ReadByte(msg) << 24);
    if (test & (1u << 4)) sc2 |= ((uint32_t)SZ_ReadByte(msg) << 0);
    if (test & (1u << 5)) sc2 |= ((uint32_t)SZ_ReadByte(msg) << 8);
    if (test & (1u << 6)) sc2 |= ((uint32_t)SZ_ReadByte(msg) << 16);
    if (test & (1u << 7)) sc2 |= ((uint32_t)SZ_ReadByte(msg) << 24);

    if (sc1 & (1u <<  0)) q1_cl.stats[Q1_STAT_HEALTH]         = SZ_ReadShort(msg);
    if (sc1 & (1u <<  1)) q1_cl.stats[H2_STAT_LEVEL]          = SZ_ReadByte(msg);
    if (sc1 & (1u <<  2)) q1_cl.stats[H2_STAT_INTELLIGENCE]   = SZ_ReadByte(msg);
    if (sc1 & (1u <<  3)) q1_cl.stats[H2_STAT_WISDOM]         = SZ_ReadByte(msg);
    if (sc1 & (1u <<  4)) q1_cl.stats[H2_STAT_STRENGTH]       = SZ_ReadByte(msg);
    if (sc1 & (1u <<  5)) q1_cl.stats[H2_STAT_DEXTERITY]      = SZ_ReadByte(msg);
    if (sc1 & (1u <<  6)) q1_cl.stats[Q1_STAT_ACTIVEWEAPON]   = SZ_ReadByte(msg);
    if (sc1 & (1u <<  7)) q1_cl.stats[H2_STAT_BLUEMANA]       = SZ_ReadByte(msg);
    if (sc1 & (1u <<  8)) q1_cl.stats[H2_STAT_GREENMANA]      = SZ_ReadByte(msg);
    if (sc1 & (1u <<  9)) q1_cl.stats[H2_STAT_EXPERIENCE]     = SZ_ReadLong(msg);
    for (int i = 0; i < H2_NUM_ARTIFACTS; i++) {
        if (sc1 & (1u << (10 + i))) {
            q1_cl.stats[H2_STAT_CNT_FIRST + i] = SZ_ReadByte(msg);
        }
    }
    if (sc1 & (1u << 25)) q1_cl.stats[H2_STAT_ARTIFACT_ACTIVE] = (int)Q1_MSG_ReadFloat(msg);
    if (sc1 & (1u << 26)) q1_cl.stats[H2_STAT_ARTIFACT_LOW]    = (int)Q1_MSG_ReadFloat(msg);
    if (sc1 & (1u << 27)) q1_cl.stats[H2_STAT_MOVETYPE]        = SZ_ReadByte(msg);
    if (sc1 & (1u << 28)) q1_cl.stats[H2_STAT_CAMERAMODE]      = SZ_ReadByte(msg);
    if (sc1 & (1u << 29)) q1_cl.stats[H2_STAT_HASTED]          = (int)(Q1_MSG_ReadFloat(msg) * 100.0f);
    if (sc1 & (1u << 30)) q1_cl.stats[H2_STAT_INVENTORY]       = SZ_ReadByte(msg);
    if (sc1 & (1u << 31)) q1_cl.stats[H2_STAT_RINGS_ACTIVE]    = (int)Q1_MSG_ReadFloat(msg);

    if (sc2 & (1u <<  0)) q1_cl.stats[H2_STAT_RINGS_LOW]       = (int)Q1_MSG_ReadFloat(msg);
    if (sc2 & (1u <<  1)) q1_cl.stats[H2_STAT_ARMOUR1]         = SZ_ReadByte(msg);
    if (sc2 & (1u <<  2)) q1_cl.stats[H2_STAT_ARMOUR2]         = SZ_ReadByte(msg);
    if (sc2 & (1u <<  3)) q1_cl.stats[H2_STAT_ARMOUR3]         = SZ_ReadByte(msg);
    if (sc2 & (1u <<  4)) q1_cl.stats[H2_STAT_ARMOUR4]         = SZ_ReadByte(msg);
    if (sc2 & (1u <<  5)) q1_cl.stats[H2_STAT_FLIGHT_T]        = SZ_ReadByte(msg);
    if (sc2 & (1u <<  6)) q1_cl.stats[H2_STAT_WATER_T]         = SZ_ReadByte(msg);
    if (sc2 & (1u <<  7)) q1_cl.stats[H2_STAT_TURNING_T]       = SZ_ReadByte(msg);
    if (sc2 & (1u <<  8)) q1_cl.stats[H2_STAT_REGEN_T]         = SZ_ReadByte(msg);
    if (sc2 & (1u <<  9)) (void)Q1_MSG_ReadFloat(msg); /* haste_t */
    if (sc2 & (1u << 10)) q1_cl.h2_tome_time = (double)Q1_MSG_ReadFloat(msg); /* tome_t */
    for (int i = 0; i < 8; i++) {
        if (sc2 & (1u << (11 + i))) {
            Q1_MSG_ReadString(msg, q1_cl.h2_puzzles[i], sizeof(q1_cl.h2_puzzles[i]));
        }
    }
    if (sc2 & (1u << 19)) q1_cl.stats[H2_STAT_MAXHEALTH]       = SZ_ReadShort(msg);
    if (sc2 & (1u << 20)) q1_cl.stats[H2_STAT_MAXMANA]         = SZ_ReadByte(msg);
    if (sc2 & (1u << 21)) q1_cl.stats[H2_STAT_FLAGS]           = (int)Q1_MSG_ReadFloat(msg);
    if (sc2 & (1u << 22)) q1_cl.stats[H2_STAT_OBJECTIVE1]      = SZ_ReadLong(msg);
    if (sc2 & (1u << 23)) q1_cl.stats[H2_STAT_OBJECTIVE2]      = SZ_ReadLong(msg);
}

static void H2_CL_ParseReferenceEntities(sizebuf_t *msg)
{
    if (q1_cls.signon == Q1_SIGNONS - 1) {
        q1_cls.signon = Q1_SIGNONS;
        q1_cl.time = (!q1_cls.demoplayback &&
                      q1_cl.mtime[1] > 0.0 && q1_cl.mtime[0] > q1_cl.mtime[1] &&
                      (q1_cl.mtime[0] - q1_cl.mtime[1]) <= 0.1)
                         ? q1_cl.mtime[1]
                         : q1_cl.mtime[0];
        q1_cl.oldtime = q1_cl.time;
        CL_Q1_SyncState(true, q1_cls.demoplayback, (q1_cl.viewentity > 0) ? (q1_cl.viewentity - 1) : 0);
        if (!q1_cls.demoplayback) {
            Con_Close(true);
            Q1_Menu_Close();
            const char *mname = (q1_cl.model_names[1][0]) ? q1_cl.model_names[1] : q1_cl.levelname;
            Q1_CL_MaybeAutoRecord(mname);
        }
    }

    (void)SZ_ReadByte(msg); /* ref frame */
    (void)SZ_ReadByte(msg); /* seq */

    for (;;) {
        if (Q1_MSG_ReadBad(msg) || msg->readcount >= msg->cursize) break;
        int first = SZ_ReadByte(msg);
        if (first < 0) break;

        if (!(first & H2_U_SIGNAL)) {
            if (first == H2_SVC_CLEAR_EDICTS) {
                int remove_count = SZ_ReadByte(msg);
                for (int r = 0; r < remove_count; r++) {
                    int rem_num = SZ_ReadWord(msg);
                    if (rem_num > 0 && rem_num < q1_cl.entities_cap) {
                        q1_cl.entities[rem_num].msgtime = -1.0;
                    }
                }
            } else if (msg->readcount > 0) {
                msg->readcount--;
            }
            break;
        }

        uint32_t bits = (uint32_t)(first & 0x7f);
        if (bits & H2_U_MOREBITS) bits |= ((uint32_t)SZ_ReadByte(msg) << 8);
        if (bits & H2_U_EVENMORE) bits |= ((uint32_t)SZ_ReadByte(msg) << 16);

        int num = (bits & H2_U_LONGENTITY) ? SZ_ReadWord(msg) : SZ_ReadByte(msg);
        if (num <= 0 || num >= Q1_MAX_EDICTS) break;

        q1_cl_entity_t *ent = Q1_CL_EnsureEntity(num);
        if (!ent) break;
        if (num >= q1_cl.num_entities) q1_cl.num_entities = num + 1;

        bool forcelink = (ent->msgtime != q1_cl.mtime[1]);
        ent->msgtime = q1_cl.mtime[0];

        int modelidx   = (bits & H2_U_MODEL)    ? SZ_ReadWord(msg) : ent->baseline.modelindex;
        int frame      = (bits & H2_U_FRAME)    ? SZ_ReadByte(msg) : ent->baseline.frame;
        int colormap   = (bits & H2_U_COLORMAP) ? SZ_ReadByte(msg) : ent->baseline.colormap;
        int skin       = ent->baseline.skin;
        byte drawflags = ent->baseline.drawflags;
        if (bits & H2_U_SKIN) {
            skin      = SZ_ReadByte(msg);
            drawflags = (byte)SZ_ReadByte(msg);
        }
        int effects = (bits & H2_U_EFFECTS) ? SZ_ReadByte(msg) : ent->baseline.effects;

        VectorCopy(ent->msg_origins[0], ent->msg_origins[1]);
        VectorCopy(ent->msg_angles[0], ent->msg_angles[1]);
        ent->msg_origins[0][0] = (bits & H2_U_ORIGIN1) ? Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags) : ent->baseline.origin[0];
        ent->msg_angles[0][0]  = (bits & H2_U_ANGLE1)  ? Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags) : ent->baseline.angles[0];
        ent->msg_origins[0][1] = (bits & H2_U_ORIGIN2) ? Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags) : ent->baseline.origin[1];
        ent->msg_angles[0][1]  = (bits & H2_U_ANGLE2)  ? Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags) : ent->baseline.angles[1];
        ent->msg_origins[0][2] = (bits & H2_U_ORIGIN3) ? Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags) : ent->baseline.origin[2];
        ent->msg_angles[0][2]  = (bits & H2_U_ANGLE3)  ? Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags) : ent->baseline.angles[2];

        byte h2_scale = ent->baseline.scale;
        byte abslight = ent->baseline.abslight;
        if (bits & H2_U_SCALE) {
            h2_scale = (byte)SZ_ReadByte(msg);
            abslight = (byte)SZ_ReadByte(msg);
        }

        if (modelidx != ent->modelindex) {
            forcelink = true;
            ent->oldframe = frame;
            ent->frame = frame;
            ent->frame_start_time = q1_cl.time;
            ent->frame_interval = 0.05f;
        } else if (frame != ent->frame) {
            ent->oldframe = ent->frame;
            ent->frame = frame;
            ent->frame_start_time = q1_cl.time;
            ent->frame_interval = 0.05f;
        }

        ent->modelindex = modelidx;
        ent->colormap   = colormap;
        ent->skinnum    = skin;
        ent->effects    = effects;
        ent->drawflags  = drawflags;
        ent->abslight   = abslight;
        ent->scale      = h2_scale ? (byte)Q_clip((int)roundf(((float)h2_scale / 100.0f) * 16.0f), 1, 255)
                                   : Q1_ENTSCALE_DEFAULT;
        ent->alpha      = (drawflags & H2_DRF_TRANSLUCENT) ? 160 : Q1_ENTALPHA_DEFAULT;
        ent->is_step    = (bits & H2_U_NOLERP) != 0;

        if (forcelink) {
            VectorCopy(ent->msg_origins[0], ent->msg_origins[1]);
            VectorCopy(ent->msg_origins[0], ent->origin);
            VectorCopy(ent->msg_origins[0], ent->step_origin_old);
            VectorCopy(ent->msg_origins[0], ent->step_origin_new);
            VectorCopy(ent->msg_angles[0], ent->msg_angles[1]);
            VectorCopy(ent->msg_angles[0], ent->angles);
            VectorCopy(ent->msg_angles[0], ent->step_angles_old);
            VectorCopy(ent->msg_angles[0], ent->step_angles_new);
            ent->movelerp_start = q1_cl.time;
            ent->movelerp_interval = 0.05f;
            ent->forcelink = true;
            ent->trail_valid = false;
        } else if (ent->is_step) {
            if (!VectorCompare(ent->msg_origins[0], ent->step_origin_new) ||
                !VectorCompare(ent->msg_angles[0], ent->step_angles_new)) {
                VectorCopy(ent->origin, ent->step_origin_old);
                VectorCopy(ent->msg_origins[0], ent->step_origin_new);
                VectorCopy(ent->angles, ent->step_angles_old);
                VectorCopy(ent->msg_angles[0], ent->step_angles_new);
                ent->movelerp_start = q1_cl.time;
                ent->movelerp_interval = 0.05f;
            }
        }
    }
}

static bool H2_CL_ParseServerSubMessage(sizebuf_t *msg, int cmd)
{
    switch (cmd) {
    case H2_SVC_PARTICLE2: {
        vec3_t org, dmin, dmax;
        for (int i = 0; i < 3; i++) org[i]  = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) dmin[i] = Q1_MSG_ReadFloat(msg);
        for (int i = 0; i < 3; i++) dmax[i] = Q1_MSG_ReadFloat(msg);
        int color = SZ_ReadShort(msg);
        int count = SZ_ReadByte(msg);
        int effect = SZ_ReadByte(msg);
        (void)effect;
        vec3_t avg_dir;
        for (int i = 0; i < 3; i++) avg_dir[i] = 0.5f * (dmin[i] + dmax[i]);
        if (R_EnhancedFX_IsEnabled()) {
            int ci = color & 0xff;
            if (ci >= 256 - 24 || (ci >= 136 && ci <= 151))
                CL_EnhancedFX_SpawnImpact(org, avg_dir, CL_FX_IMPACT_BLOOD, ci, max(count, 6), 0);
            else
                CL_EnhancedFX_SpawnImpact(org, avg_dir, CL_FX_IMPACT_SPARKS, ci, max(count, 6), 0);
        } else {
            Q1_CL_RunParticleEffect(org, avg_dir, color & 0xff, max(count, 1));
        }
        return true;
    }

    case H2_SVC_CUTSCENE: {
        q1_cl.intermission = 3;
        q1_cl.completed_time = q1_cl.time;
        char text[1024];
        Q1_MSG_ReadString(msg, text, sizeof(text));
        Q1_CL_CenterPrint(text);
        return true;
    }

    case H2_SVC_MIDI_NAME: {
        char midi[64];
        Q1_MSG_ReadString(msg, midi, sizeof(midi));
        Q_strlcpy(q1_cl.h2_midi_name, midi, sizeof(q1_cl.h2_midi_name));
        H2_CL_PlayMidiTrack(q1_cl.h2_midi_name);
        return true;
    }

    case H2_SVC_UPDATECLASS: {
        int slot = SZ_ReadByte(msg);
        int pcls = SZ_ReadByte(msg);
        if (slot >= 0 && slot < Q1_MAX_SCOREBOARD) {
            q1_cl.scores[slot].h2_playerclass = pcls;
            if (slot + 1 == q1_cl.viewentity || (q1_cl.viewentity <= 0 && slot == 0)) {
                q1_cl.stats[H2_STAT_PLAYERCLASS] = pcls;
            }
        }
        return true;
    }

    case H2_SVC_PARTICLE3: {
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        for (int i = 0; i < 3; i++) (void)SZ_ReadByte(msg); /* box */
        int color  = SZ_ReadShort(msg);
        int count  = SZ_ReadByte(msg);
        int effect = SZ_ReadByte(msg);
        (void)effect;
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, color & 0xff, max(count, 6), 0);
        else
            Q1_CL_RunParticleEffect(org, vec3_origin, color & 0xff, max(count, 1));
        return true;
    }

    case H2_SVC_PARTICLE4: {
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        (void)SZ_ReadByte(msg); /* radius */
        int color  = SZ_ReadShort(msg);
        int count  = SZ_ReadByte(msg);
        int effect = SZ_ReadByte(msg);
        (void)effect;
        if (R_EnhancedFX_IsEnabled())
            CL_EnhancedFX_SpawnImpact(org, NULL, CL_FX_IMPACT_SPARKS, color & 0xff, max(count, 6), 0);
        else
            Q1_CL_RunParticleEffect(org, vec3_origin, color & 0xff, max(count, 1));
        return true;
    }

    case H2_SVC_SET_VIEW_FLAGS:
        q1_cl.h2_view_flags |= SZ_ReadByte(msg);
        return true;

    case H2_SVC_CLEAR_VIEW_FLAGS:
        q1_cl.h2_view_flags &= ~SZ_ReadByte(msg);
        return true;

    case H2_SVC_START_EFFECT:
        H2_CL_ParseStartEffectMsg(msg);
        return true;

    case H2_SVC_END_EFFECT:
        H2_CL_ParseEndEffectMsg(msg);
        return true;

    case H2_SVC_PLAQUE: {
        int idx = SZ_ReadWord(msg);
        if (idx <= 0) {
            H2_Sbar_SetPlaque("");
        } else {
            const char *s = H2_Strings_Get(idx - 1);
            H2_Sbar_SetPlaque((s && s[0]) ? s : "");
        }
        return true;
    }

    case H2_SVC_PARTICLE_EXPLOSION: {
        vec3_t org;
        for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        int color  = SZ_ReadShort(msg);
        int radius = SZ_ReadShort(msg);
        int count  = SZ_ReadShort(msg);
        if (R_EnhancedFX_IsEnabled()) {
            const uint32_t rgba = Q1_Palette_RGBA_Opaque()[color & 0xff];
            float rgb[3] = {
                (float)(rgba & 0xffu) / 255.0f,
                (float)((rgba >> 8) & 0xffu) / 255.0f,
                (float)((rgba >> 16) & 0xffu) / 255.0f
            };
            float sc = Q_clipf(radius > 0 ? ((float)radius / 48.0f) : 0.9f, 0.45f, 1.65f);
            CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_CUSTOM_RGB, sc, rgb);
        } else {
            Q1_CL_ParticleExplosion2(org, color & 0xff, max(count, 1));
        }
        return true;
    }

    case H2_SVC_SET_VIEW_TINT:
        q1_cl.h2_view_tint = (byte)SZ_ReadByte(msg);
        return true;

    case H2_SVC_REFERENCE:
        H2_CL_ParseReferenceEntities(msg);
        return true;

    case H2_SVC_CLEAR_EDICTS: {
        int remove_count = SZ_ReadByte(msg);
        for (int r = 0; r < remove_count; r++) {
            int rem_num = SZ_ReadWord(msg);
            if (rem_num > 0 && rem_num < q1_cl.entities_cap) {
                q1_cl.entities[rem_num].msgtime = -1.0;
            }
        }
        return true;
    }

    case H2_SVC_UPDATE_INV:
        H2_CL_ParseInventoryUpdate(msg);
        return true;

    case H2_SVC_SETANGLE_INTERPOLATE:
        for (int i = 0; i < 3; i++) {
            q1_cl.viewangles[i] = Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags);
        }
        CL_Q1_SetViewAngles(q1_cl.viewangles);
        return true;

    case H2_SVC_UPDATE_KINGOFHILL:
        q1_cl.h2_kingofhill = SZ_ReadShort(msg);
        q1_cl.stats[H2_STAT_KINGOFHILL] = q1_cl.h2_kingofhill;
        return true;

    case H2_SVC_TOGGLE_STATBAR:
        H2_Sbar_ToggleBar();
        return true;

    case H2_SVC_SOUND_UPDATE_POS: {
        (void)SZ_ReadShort(msg);
        for (int i = 0; i < 3; i++) (void)Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
        return true;
    }

    default:
        return false;
    }
}

static void Q1_CollectBoxClusters_r(const mnode_t *node, const vec3_t absmin, const vec3_t absmax,
                                    q1_cl_entity_t *se)
{
    if (!node || se->num_clusters < 0) {
        return;
    }

    while (node->plane) {
        int sides = BoxOnPlaneSide(absmin, absmax, node->plane);
        if (sides == BOX_INFRONT) {
            node = node->children[0];
        } else if (sides == BOX_BEHIND) {
            node = node->children[1];
        } else {
            Q1_CollectBoxClusters_r(node->children[0], absmin, absmax, se);
            if (se->num_clusters < 0) return;
            node = node->children[1];
        }
    }

    const mleaf_t *leaf = (const mleaf_t *)node;
    int clu = leaf->cluster;
    if (clu < 0) {
        return;
    }
    for (int i = 0; i < se->num_clusters; i++) {
        if (se->leaf_clusters[i] == clu) {
            return;
        }
    }
    if (se->num_clusters >= Q1_MAX_STATIC_CLUSTERS) {
        se->num_clusters = -1; /* Spans many leaves: keep unculled */
        return;
    }
    se->leaf_clusters[se->num_clusters++] = clu;
}

static void Q1_CL_AssignStaticEntityClusters(q1_cl_entity_t *se)
{
    if (!se) {
        return;
    }
    se->num_clusters = -1;
    if (!q1_cl.worldmodel || !q1_cl.worldmodel->nodes) {
        return;
    }

    vec3_t absmin, absmax;
    const char *mname = (se->modelindex > 0 && se->modelindex < Q1_MAX_MODELS)
                            ? q1_cl.model_names[se->modelindex]
                            : "";
    if (mname[0] == '*') {
        /* Inline brush submodel (e.g. func_illusionary): use submodel bounds + origin,
         * never point-lookup at (0,0,0)! */
        int subidx = Q_atoi(mname + 1);
        if (subidx <= 0 || subidx >= q1_cl.worldmodel->nummodels || !q1_cl.worldmodel->models) {
            return; /* Keep unculled */
        }
        const mmodel_t *sm = &q1_cl.worldmodel->models[subidx];
        if (!VectorEmpty(se->angles)) {
            float rad = RadiusFromBounds(sm->mins, sm->maxs) + 1.0f;
            for (int i = 0; i < 3; i++) {
                absmin[i] = se->origin[i] - rad;
                absmax[i] = se->origin[i] + rad;
            }
        } else {
            VectorAdd(se->origin, sm->mins, absmin);
            VectorAdd(se->origin, sm->maxs, absmax);
            for (int i = 0; i < 3; i++) {
                absmin[i] -= 1.0f;
                absmax[i] += 1.0f;
            }
        }
    } else {
        float pad = 32.0f;
        if (se->scale && se->scale != Q1_ENTSCALE_DEFAULT) {
            pad *= max((float)se->scale / (float)Q1_ENTSCALE_DEFAULT, 1.0f);
        }
        for (int i = 0; i < 3; i++) {
            absmin[i] = se->origin[i] - pad;
            absmax[i] = se->origin[i] + pad;
        }
    }

    se->num_clusters = 0;
    Q1_CollectBoxClusters_r(q1_cl.worldmodel->nodes, absmin, absmax, se);
    if (se->num_clusters == 0) {
        se->num_clusters = -1; /* Outside world / solid leaf: don't silently hide */
    }
}

void Q1_CL_ParseServerMessage(sizebuf_t *msg)
{
    if (!msg) return;
    msg->readcount = 0;
    msg->allowunderflow = true;

    for (;;) {
        if (Q1_MSG_ReadBad(msg) || msg->readcount >= msg->cursize) {
            break;
        }

        int cmd = SZ_ReadByte(msg);
        if (cmd < 0) break;

        if (cmd & Q1_U_SIGNAL) {
            Q1_CL_ParseUpdate(msg, (uint32_t)(cmd & 0x7f));
            continue;
        }

        if (H2_CL_IsHexen2Protocol(q1_cl.protocol) &&
            cmd >= H2_SVC_PARTICLE2 && cmd <= H2_SVC_SOUND_UPDATE_POS) {
            if (H2_CL_ParseServerSubMessage(msg, cmd)) {
                continue;
            }
        }

        switch (cmd) {
        case Q1_SVC_NOP:
            break;

        case Q1_SVC_TIME:
            q1_cl.mtime[1] = q1_cl.mtime[0];
            q1_cl.mtime[0] = Q1_MSG_ReadFloat(msg);
            break;

        case Q1_SVC_CLIENTDATA:
            Q1_CL_ParseClientdata(msg);
            break;

        case Q1_SVC_VERSION: {
            int ver = SZ_ReadLong(msg);
            if (ver == Q1_PROTOCOL_NETQUAKE ||
                ver == Q1_PROTOCOL_FITZQUAKE ||
                ver == Q1_PROTOCOL_RMQ ||
                H2_CL_IsHexen2Protocol(ver)) {
                q1_cl.protocol = ver;
            }
            break;
        }

        case Q1_SVC_DISCONNECT:
            if (q1_cls.demoplayback) {
                Q1_CL_StopPlayback();
                Q1_CL_NextDemo();
            } else {
                Com_Printf("Server disconnected.\n");
                Q1_CL_Disconnect();
            }
            return;

        case Q1_SVC_PRINT: {
            char text[Q1_CENTERSTRING_SIZE];
            char expanded[Q1_CENTERSTRING_SIZE];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            if (text[0] == 1) {
                /* Talk message prefix */
                S_StartLocalSound("misc/talk.wav");
                Q1_Loc_Expand(text + 1, expanded, sizeof(expanded));
                Com_Printf("%s", expanded);
            } else if (text[0] == 2) {
                Q1_Loc_Expand(text + 1, expanded, sizeof(expanded));
                Com_Printf("%s", expanded);
            } else {
                Q1_Loc_Expand(text, expanded, sizeof(expanded));
                Com_Printf("%s", expanded);
            }
            break;
        }

        case Q1_SVC_CENTERPRINT: {
            char text[Q1_CENTERSTRING_SIZE];
            char expanded[Q1_CENTERSTRING_SIZE];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_Loc_Expand(text, expanded, sizeof(expanded));
            Q1_CL_CenterPrint(expanded);
            break;
        }

        case Q1_SVC_STUFFTEXT: {
            char text[1024];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_CL_AddStuffText(text);
            break;
        }

        case Q1_SVC_DAMAGE: {
            int armor = SZ_ReadByte(msg);
            int blood = SZ_ReadByte(msg);
            vec3_t from;
            for (int i = 0; i < 3; i++) {
                from[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
            }
            Q1_CL_ParseDamage(armor, blood, from);
            Q1_CSQC_ParseDamage(armor, blood, from);
            break;
        }

        case Q1_SVC_SERVERINFO:
            Q1_CL_ParseServerInfo(msg);
            break;

        case Q1_SVC_SETANGLE:
            for (int i = 0; i < 3; i++) {
                q1_cl.viewangles[i] = Q1_MSG_ReadAngle(msg, q1_cl.protocol_flags);
            }
            CL_Q1_SetViewAngles(q1_cl.viewangles);
            break;

        case Q1_SVC_SETVIEW:
            q1_cl.viewentity = SZ_ReadShort(msg);
            break;

        case Q1_SVC_LIGHTSTYLE: {
            int style = SZ_ReadByte(msg);
            char str[64];
            Q1_MSG_ReadString(msg, str, sizeof(str));
            if (style >= 0 && style < Q1_MAX_LIGHTSTYLES) {
                Q_strlcpy(q1_cl.lightstyles[style], str, sizeof(q1_cl.lightstyles[style]));
            }
            break;
        }

        case Q1_SVC_SOUND:
            Q1_CL_ParseStartSoundPacket(msg);
            break;

        case Q1_SVC_STOPSOUND:
            (void)SZ_ReadShort(msg);
            break;

        case Q1_SVC_UPDATENAME: {
            int slot = SZ_ReadByte(msg);
            char name[Q1_MAX_SCOREBOARDNAME];
            Q1_MSG_ReadString(msg, name, sizeof(name));
            if (slot >= 0 && slot < Q1_MAX_SCOREBOARD) {
                Q_strlcpy(q1_cl.scores[slot].name, name, sizeof(q1_cl.scores[slot].name));
            }
            break;
        }

        case Q1_SVC_UPDATEFRAGS: {
            int slot = SZ_ReadByte(msg);
            int frags = SZ_ReadShort(msg);
            if (slot >= 0 && slot < Q1_MAX_SCOREBOARD) {
                q1_cl.scores[slot].frags = frags;
            }
            break;
        }

        case Q1_SVC_UPDATECOLORS: {
            int slot = SZ_ReadByte(msg);
            int colors = SZ_ReadByte(msg);
            if (slot >= 0 && slot < Q1_MAX_SCOREBOARD) {
                if (q1_cl.scores[slot].colors != colors) {
                    q1_cl.scores[slot].colors = colors;
                    Q1_CL_InvalidatePlayerSkin(slot);
                }
            }
            break;
        }

        case Q1_SVC_PARTICLE: {
            vec3_t org, dir;
            for (int i = 0; i < 3; i++) org[i] = Q1_MSG_ReadCoord(msg, q1_cl.protocol_flags);
            for (int i = 0; i < 3; i++) dir[i] = (float)Q1_MSG_ReadChar(msg) * (1.0f / 16.0f);
            int count = SZ_ReadByte(msg);
            int color = SZ_ReadByte(msg);
            if (R_EnhancedFX_IsEnabled()) {
                if (count == 255) {
                    static const float eglow[3] = { 1.0f, 0.45f, 0.12f };
                    CL_EnhancedFX_SpawnExplosion(org, CL_FX_EXPLO_ROCKET, 1.0f, NULL);
                    CL_EnhancedFX_StampExplosionDecal(org, R_IMPACT_DECAL_EXPLOSION, eglow);
                } else if ((color >= 64 && color <= 79) || (color >= 224 && color <= 231)) {
                    /* Vanilla Quake 1 sends ALL hit blood via SVC_PARTICLE (color 73 / 64..79)! */
                    CL_EnhancedFX_SpawnImpact(org, dir, CL_FX_IMPACT_BLOOD, color, max(count, 8), 0);
                } else if (color >= 232 && color <= 239) {
                    /* Enforcer laser / fire hits */
                    CL_EnhancedFX_SpawnImpact(org, dir, CL_FX_IMPACT_BLASTER, color, max(count, 10), 0);
                } else {
                    CL_EnhancedFX_SpawnImpact(org, dir, CL_FX_IMPACT_SPARKS, color, max(count, 6), 0);
                }
            } else if (count == 255) {
                Q1_CL_ParticleExplosion(org);
            } else {
                Q1_CL_RunParticleEffect(org, dir, color, count);
            }
            break;
        }

        case Q1_SVC_SPAWNBASELINE:
        case Q1_SVC_SPAWNBASELINE2: {
            int idx = SZ_ReadWord(msg);
            q1_entity_state_t tmp;
            memset(&tmp, 0, sizeof(tmp));
            Q1_CL_ParseBaseline(msg, &tmp, (cmd == Q1_SVC_SPAWNBASELINE2) ? 2 : 1);
            q1_cl_entity_t *ent = Q1_CL_EnsureEntity(idx);
            if (ent) {
                ent->baseline = tmp;
            }
            break;
        }

        case Q1_SVC_SPAWNSTATIC:
        case Q1_SVC_SPAWNSTATIC2: {
            q1_entity_state_t st;
            memset(&st, 0, sizeof(st));
            Q1_CL_ParseBaseline(msg, &st, (cmd == Q1_SVC_SPAWNSTATIC2) ? 2 : 1);
            q1_cl_entity_t *se = Q1_CL_AllocStaticEntity();
            if (se) {
                memset(se, 0, sizeof(*se));
                se->baseline = st;
                VectorCopy(st.origin, se->origin);
                VectorCopy(st.angles, se->angles);
                se->modelindex = st.modelindex;
                se->frame = st.frame;
                se->oldframe = st.frame;
                se->colormap = st.colormap;
                se->skinnum = st.skin;
                se->drawflags = st.drawflags;
                se->abslight = st.abslight;
                if (H2_CL_IsHexen2Protocol(q1_cl.protocol)) {
                    se->scale = st.scale ? (byte)Q_clip((int)roundf(((float)st.scale / 100.0f) * 16.0f), 1, 255)
                                         : Q1_ENTSCALE_DEFAULT;
                    se->alpha = (st.drawflags & H2_DRF_TRANSLUCENT) ? 160 : Q1_ENTALPHA_DEFAULT;
                } else {
                    se->alpha = st.alpha;
                    se->scale = st.scale ? st.scale : Q1_ENTSCALE_DEFAULT;
                }
                Q1_CL_AssignStaticEntityClusters(se);
            }
            break;
        }

        case Q1_SVC_TEMP_ENTITY:
            Q1_CL_ParseTempEntity(msg);
            break;

        case Q1_SVC_SETPAUSE:
            q1_cl.paused = (SZ_ReadByte(msg) != 0);
            break;

        case Q1_SVC_SIGNONNUM: {
            int num = SZ_ReadByte(msg);
            if (num <= q1_cls.signon) {
                Com_WPrintf("Q1_CL_ParseServerMessage: received signon %d when at %d\n", num, q1_cls.signon);
                return;
            }
            q1_cls.signon = num;
            if (!q1_cls.demoplayback) {
                if (num == 1) {
                    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
                    SZ_WriteString(&q1_cls.message, "prespawn");
                } else if (num == 2) {
                    cvar_t *name_cvar = Cvar_FindVar("_cl_name");
                    cvar_t *color_cvar = Cvar_FindVar("_cl_color");
                    char cmdbuf[128];
                    Q_snprintf(cmdbuf, sizeof(cmdbuf), "name \"%s\"\n",
                               (name_cvar && name_cvar->string[0]) ? name_cvar->string : "player");
                    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
                    SZ_WriteString(&q1_cls.message, cmdbuf);

                    int col = color_cvar ? color_cvar->integer : 0;
                    Q_snprintf(cmdbuf, sizeof(cmdbuf), "color %d %d\n", (col >> 4) & 15, col & 15);
                    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
                    SZ_WriteString(&q1_cls.message, cmdbuf);

                    if (H2_CL_IsHexen2Protocol(q1_cl.protocol) || Com_GameIsHexen2Family()) {
                        cvar_t *pc = Cvar_FindVar("cl_playerclass");
                        int pcls = (pc && pc->integer >= H2_CLASS_PALADIN && pc->integer <= H2_CLASS_DEMONESS)
                                       ? pc->integer : H2_CLASS_PALADIN;
                        Q_snprintf(cmdbuf, sizeof(cmdbuf), "playerclass %d\n", pcls);
                        SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
                        SZ_WriteString(&q1_cls.message, cmdbuf);
                    }

                    Q_snprintf(cmdbuf, sizeof(cmdbuf), "spawn %s", q1_cls.spawnparms);
                    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
                    SZ_WriteString(&q1_cls.message, cmdbuf);
                } else if (num == 3) {
                    SZ_WriteByte(&q1_cls.message, Q1_CLC_STRINGCMD);
                    SZ_WriteString(&q1_cls.message, "begin");
                }
            }
            break;
        }

        case Q1_SVC_KILLEDMONSTER:
            q1_cl.stats[Q1_STAT_MONSTERS]++;
            break;

        case Q1_SVC_FOUNDSECRET:
            q1_cl.stats[Q1_STAT_SECRETS]++;
            break;

        case Q1_SVC_UPDATESTAT: {
            int stat = SZ_ReadByte(msg);
            int val = SZ_ReadLong(msg);
            if (stat >= 0 && stat < Q1_MAX_CL_STATS) {
                q1_cl.stats[stat] = val;
            }
            break;
        }

        case Q1_SVC_SPAWNSTATICSOUND:
            Q1_CL_ParseStaticSound(msg, 1);
            break;

        case Q1_SVC_SPAWNSTATICSOUND2:
            Q1_CL_ParseStaticSound(msg, 2);
            break;

        case Q1_SVC_CDTRACK: {
            q1_cl.cdtrack = SZ_ReadByte(msg);
            q1_cl.looptrack = SZ_ReadByte(msg);
            if (!Com_GameIsHexen2Family() && q1_cls.signon < Q1_SIGNONS &&
                q1_cl.worldmodel && q1_cl.worldmodel->q1_data &&
                q1_cl.worldmodel->q1_data->worldspawn.music[0]) {
                Q1_CL_RefreshLevelMusic();
                break;
            }
            int track = (q1_cls.demoplayback && q1_cls.forcetrack != -1)
                            ? q1_cls.forcetrack
                            : q1_cl.cdtrack;
            int looptrack = (q1_cls.demoplayback && q1_cls.forcetrack != -1)
                            ? q1_cls.forcetrack
                            : q1_cl.looptrack;
            if (track > 0) {
                Q1_CL_PlayCDTrackLoop(track, looptrack);
            } else {
                Q1_CL_StopCDTrack();
            }
            break;
        }

        case Q1_SVC_INTERMISSION:
            q1_cl.intermission = 1;
            q1_cl.completed_time = q1_cl.time;
            if (!q1_cls.demoplayback && q1_cl.model_names[1][0]) {
                char map_bare[64];
                COM_StripExtension(map_bare, COM_SkipPath(q1_cl.model_names[1]), sizeof(map_bare));
                const char *mod = (fs_game && fs_game->string[0]) ? fs_game->string : "id1";
                Q1_Menu_MarkMapCompleted(mod, map_bare);
            }
            break;

        case Q1_SVC_FINALE: {
            q1_cl.intermission = 2;
            q1_cl.completed_time = q1_cl.time;
            char text[Q1_CENTERSTRING_SIZE];
            char expanded[Q1_CENTERSTRING_SIZE];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_Loc_Expand(text, expanded, sizeof(expanded));
            Q1_CL_CenterPrint(expanded);
            break;
        }

        case Q1_SVC_CUTSCENE: {
            q1_cl.intermission = 3;
            q1_cl.completed_time = q1_cl.time;
            char text[Q1_CENTERSTRING_SIZE];
            char expanded[Q1_CENTERSTRING_SIZE];
            Q1_MSG_ReadString(msg, text, sizeof(text));
            Q1_Loc_Expand(text, expanded, sizeof(expanded));
            Q1_CL_CenterPrint(expanded);
            break;
        }

        case Q1_SVC_SELLSCREEN:
            Cbuf_AddText(&cmd_buffer, "help\n");
            break;

        case Q1_SVC_BF:
            Q1_CL_AddBonusFlash();
            break;

        case Q1_SVC_SKYBOX: {
            char skyname[64];
            Q1_MSG_ReadString(msg, skyname, sizeof(skyname));
            Q1_CL_SetSkybox(skyname);
            break;
        }

        case Q1_SVC_FOG: {
            float density = (float)SZ_ReadByte(msg) / 255.0f;
            float r       = (float)SZ_ReadByte(msg) / 255.0f;
            float g       = (float)SZ_ReadByte(msg) / 255.0f;
            float b       = (float)SZ_ReadByte(msg) / 255.0f;
            float time    = (float)SZ_ReadShort(msg) / 100.0f;
            Q1_CL_SetFog(density, r, g, b, time);
            break;
        }

        case Q1_SVC_ACHIEVEMENT: {
            char ach_id[128];
            Q1_MSG_ReadString(msg, ach_id, sizeof(ach_id));
            if (ach_id[0]) {
                Q1_Online_NotifyAchievement(ach_id);
            }
            break;
        }

        default:
            Com_WPrintf("Q1_CL_ParseServerMessage: illegible server message %d at %u/%u\n",
                        cmd, msg->readcount, msg->cursize);
            return;
        }
    }
}

int Q1_CL_ReadFromServer(void)
{
    static byte msg_buf[Q1_MAX_MSGLEN];
    sizebuf_t msg;
    SZ_InitWrite(&msg, msg_buf, sizeof(msg_buf));

    int ret;
    do {
        if (q1_cls.demoplayback) {
            ret = Q1_CL_GetDemoMessage(&msg);
        } else if (q1_cls.netcon) {
            ret = Q1_NET_GetMessage(q1_cls.netcon, &msg);
            if (ret > 0 && q1_cls.demorecording) {
                Q1_CL_WriteDemoMessage(&msg);
            }
        } else {
            ret = 0;
        }

        if (ret == -1) {
            Com_Printf("Q1_CL_ReadFromServer: lost connection to server\n");
            Q1_CL_Disconnect();
            return -1;
        }
        if (ret == 0) break;

        q1_cl.last_received_message = Sys_Milliseconds() * 0.001;
        Q1_CL_ParseServerMessage(&msg);
    } while (ret && q1_cls.state == Q1_CA_CONNECTED);

    return 0;
}
