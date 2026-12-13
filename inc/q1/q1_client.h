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

#pragma once

#include "q1/q1_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_net.h"
#include "q1/q1_wad.h"
#include "common/bsp.h"
#include "common/cvar.h"
#include "common/files.h"
#include "refresh/refresh.h"

#ifdef __cplusplus
extern "C" {
#endif

#define Q1_MAX_TEMP_ENTITIES    256
#define Q1_MAX_BEAMS            32
#define Q1_MAX_DLIGHTS          64
#define Q1_MAX_PARTICLES        4096
#define Q1_MAX_DEMOS            8
#define Q1_SIGNONS              4

typedef enum {
    Q1_CA_DEDICATED = 0,
    Q1_CA_DISCONNECTED = 1,
    Q1_CA_CONNECTED = 2
} q1_cactive_t;

#define Q1_MAX_STATIC_CLUSTERS  16

typedef struct {
    q1_entity_state_t   baseline;
    double              msgtime;
    vec3_t              msg_origins[2];
    vec3_t              msg_angles[2];
    vec3_t              origin;
    vec3_t              angles;
    int                 modelindex;
    int                 frame;
    int                 oldframe;
    double              frame_start_time;
    float               frame_interval;
    /* Smooth MOVETYPE_STEP (U_STEP) / U_LERPFINISH transform interpolation */
    double              movelerp_start;
    float               movelerp_interval;
    float               lerpfinish;
    vec3_t              step_origin_old;
    vec3_t              step_origin_new;
    vec3_t              step_angles_old;
    vec3_t              step_angles_new;
    int                 colormap;
    int                 skinnum;
    int                 effects;
    byte                alpha;
    byte                scale;
    byte                drawflags;
    byte                abslight;
    byte                colormod[3];
    byte                glow_size;
    byte                glow_color;
    int                 num_clusters; /* -1 = unculled; >0 = static entity box leaf clusters */
    int                 leaf_clusters[Q1_MAX_STATIC_CLUSTERS];
    bool                forcelink;
    bool                is_step;
    vec3_t              trail_origin;
    bool                trail_valid;
} q1_cl_entity_t;

typedef struct {
    char                name[Q1_MAX_SCOREBOARDNAME];
    double              entertime;
    int                 frags;
    int                 colors;
    qhandle_t           translated_skin;
    int                 translated_colors;
    int                 translated_skin_index;
    int                 h2_playerclass;
} q1_scoreboard_t;

typedef struct {
    int                 destcolor[3];
    float               percent;
} q1_cshift_t;

typedef enum {
    Q1_CSHIFT_CONTENTS = 0,
    Q1_CSHIFT_DAMAGE   = 1,
    Q1_CSHIFT_BONUS    = 2,
    Q1_CSHIFT_POWERUP  = 3,
    Q1_CSHIFT_VCSHIFT  = 4,
    Q1_NUM_CSHIFTS     = 5
} q1_cshift_slot_t;

typedef struct {
    vec3_t              origin;
    float               radius;
    double              die;
    float               decay;
    float               minlight;
    int                 key;
    vec3_t              color;
} q1_dlight_t;

typedef struct {
    int                 entity;
    qhandle_t           model;
    double              endtime;
    vec3_t              start;
    vec3_t              end;
} q1_beam_t;

typedef enum {
    Q1_PT_STATIC = 0,
    Q1_PT_GRAV,
    Q1_PT_SLOWGRAV,
    Q1_PT_FIRE,
    Q1_PT_EXPLODE,
    Q1_PT_EXPLODE2,
    Q1_PT_BLOB,
    Q1_PT_BLOB2
} q1_ptype_t;

typedef struct {
    bool                active;
    vec3_t              org;
    vec3_t              vel;
    float               color;
    float               ramp;
    double              die;
    q1_ptype_t          type;
    bool                use_rgba;
    uint32_t            rgba;
    float               alpha;
    float               scale;
    uint8_t             part_flags;
    vec3_t              dir;
    float               angle;
} q1_particle_t;

typedef struct {
    vec3_t              origin;
    qhandle_t           sfx;
    float               vol;
    float               atten;
    double              next_time;
} q1_static_sound_t;

#define Q1_MAX_STATIC_SOUNDS 1024

typedef struct {
    float               density;
    vec3_t              color;
    float               old_density;
    vec3_t              old_color;
    double              fade_time;
    double              fade_done;
} q1_fog_state_t;

typedef struct {
    int64_t             file_offset;
    double              time;
} q1_demo_frame_index_t;

typedef struct {
    q1_cactive_t        state;
    char                spawnparms[Q1_MAX_MSGLEN];

    int                 demonum;
    char                demos[Q1_MAX_DEMOS][64];
    bool                demorecording;
    bool                demoplayback;
    bool                timedemo;
    int                 forcetrack;
    qhandle_t           demofile;
    int                 td_lastframe;
    int                 td_startframe;
    double              td_starttime;

    /* Speedrun demo playback tooling (Q1-07) */
    double              demo_speed;
    bool                demo_paused;
    int64_t             demo_data_offset;
    double              demo_start_time;
    double              demo_end_time;
    q1_demo_frame_index_t *demo_frames;
    int                 demo_frame_count;
    int                 demo_frame_cap;

    int                 signon;
    q1_qsocket_t        *netcon;
    sizebuf_t           message;
    byte                message_buf[Q1_MAX_MSGLEN];
} q1_client_static_t;

typedef struct {
    int                 movemessages;
    int                 protocol;
    uint32_t            protocol_flags;

    int                 stats[Q1_MAX_CL_STATS];
    int                 items;
    double              item_gettime[32];
    double              faceanimtime;

    q1_cshift_t         cshifts[Q1_NUM_CSHIFTS];
    q1_cshift_t         prev_cshifts[Q1_NUM_CSHIFTS];

    vec3_t              mviewangles[2];
    vec3_t              viewangles;
    vec3_t              mvelocity[2];
    vec3_t              velocity;
    vec3_t              punchangle;

    float               idealpitch;
    float               pitchvel;
    bool                nodrift;
    float               driftmove;
    double              laststop;

    float               viewheight;
    float               crouch;

    bool                paused;
    bool                onground;
    bool                inwater;

    int                 intermission;
    double              completed_time;

    double              mtime[2];
    double              time;
    double              oldtime;
    double              last_received_message;

    qhandle_t           model_precache[Q1_MAX_MODELS];
    char                model_names[Q1_MAX_MODELS][MAX_QPATH];
    qhandle_t           sound_precache[Q1_MAX_SOUNDS];
    char                sound_names[Q1_MAX_SOUNDS][MAX_QPATH];
    bsp_t               *worldmodel;

    char                levelname[128];
    int                 viewentity;
    int                 maxclients;
    int                 gametype;

    int                 cdtrack;
    int                 looptrack;

    q1_scoreboard_t     scores[Q1_MAX_SCOREBOARD];

    q1_cl_entity_t      *entities;
    int                 entities_cap;
    int                 num_entities;
    q1_cl_entity_t      *static_entities;
    int                 static_entities_cap;
    int                 num_static_entities;

    char                lightstyles[Q1_MAX_LIGHTSTYLES][64];

    q1_dlight_t         dlights[Q1_MAX_DLIGHTS];
    q1_beam_t           beams[Q1_MAX_BEAMS];
    q1_particle_t       particles[Q1_MAX_PARTICLES];
    q1_static_sound_t   *static_sounds;
    int                 static_sounds_cap;
    int                 num_static_sounds;

    /* Global fog & custom skybox state */
    q1_fog_state_t      fog;
    char                skybox_name[64];
    bool                skybox_active;

    /* Leaf ambient loop channels (water, sky/wind, slime, lava) */
    qhandle_t           ambient_sfx[Q1_NUM_AMBIENTS];
    float               ambient_vol[Q1_NUM_AMBIENTS];
    double              ambient_next_time[Q1_NUM_AMBIENTS];

    /* Viewmodel state */
    int                 viewmodel_index;
    int                 viewmodel_frame;
    int                 viewmodel_oldframe;
    double              viewmodel_frame_time;
    float               viewmodel_frame_interval;
    byte                viewmodel_alpha;

    /* HUD / centerprint / finale state */
    char                centerstring[1024];
    double              centertime_off;
    double              centertime_start;
    int                 center_lines;
    bool                showscores;
    bool                loading;

    /* Computed view state for audio & rendering */
    vec3_t              refdef_vieworg;
    vec3_t              refdef_viewangles;
    vec4_t              blend;
    float               v_dmg_time;
    float               v_dmg_roll;
    float               v_dmg_pitch;
    double              bob_time;
    float               bob;
    double              oldz;

    /* Cached media handles */
    qhandle_t           conchars_pic;
    qhandle_t           conback_pic;
    qhandle_t           beam_models[3];
    qhandle_t           sfx_wizhit;
    qhandle_t           sfx_knighthit;
    qhandle_t           sfx_tink1;
    qhandle_t           sfx_ric1;
    qhandle_t           sfx_ric2;
    qhandle_t           sfx_ric3;
    qhandle_t           sfx_r_exp3;

    /* Hexen II client state (inventory puzzles, plaque, MIDI, view tint/flags) */
    char                h2_puzzles[8][32];
    char                h2_midi_name[64];
    char                h2_plaque_text[1024];
    double              h2_plaque_time;
    int                 h2_view_flags;
    byte                h2_view_tint;
    int                 h2_kingofhill;
    bool                h2_statbar_hidden;
} q1_client_state_t;

extern q1_client_static_t   q1_cls;
extern q1_client_state_t    q1_cl;
extern q1_wad_t             q1_gfx_wad;

/* Q1 client lifecycle */
void Q1_CL_Init(void);
void Q1_CL_Shutdown(void);
void Q1_CL_Frame(double frametime);
void Q1_CL_RegisterMedia(void);
void Q1_CL_OnGameChanged(void);
void Q1_CL_Disconnect(void);
void Q1_CL_EstablishConnection(const char *host);
bool Q1_CL_IsConnected(void);
bool Q1_CL_IsActive(void);
void Q1_Cmd_ForwardToServer(void);

/* Scene & 2D rendering */
void Q1_CL_RenderScene(void);
void Q1_CL_Draw2D(void);

/* Protocol & demo parsing (q1_cl_parse.c) */
void Q1_CL_ClearState(void);
void Q1_CL_ParseServerMessage(sizebuf_t *msg);
int  Q1_CL_ReadFromServer(void);
void Q1_CL_NextDemo(void);
void Q1_CL_StopPlayback(void);
void Q1_CL_PlayDemo(const char *name, bool timedemo);
void Q1_CL_RecordDemo(const char *name, const char *mapname, int track);
void Q1_CL_StopDemo(void);
void Q1_CL_WriteDemoMessage(const sizebuf_t *msg);
void Q1_CL_FinishTimeDemo(void);
bool Q1_CL_DemoSeek(double target_time);
bool Q1_CL_DemoRewind(double delta_seconds);
void Q1_CL_CenterPrint(const char *str);
void Q1_CL_AddStuffText(const char *text);
void Q1_CL_ReloadMapMedia(void);
q1_cl_entity_t *Q1_CL_EnsureEntity(int num);
q1_cl_entity_t *Q1_CL_AllocStaticEntity(void);
q1_static_sound_t *Q1_CL_AllocStaticSound(void);
void Q1_CL_SetFog(float density, float r, float g, float b, float fade_time);
void Q1_CL_SetSkybox(const char *name);
void Q1_CL_PlayCDTrack(int track, bool looping);
void Q1_CL_PlayMidiTrack(const char *name);
void Q1_CL_StopCDTrack(void);
float Q1_CL_LiquidAlpha(q1_liquid_type_t type);
bool Q1_CL_OverbrightEnabled(void);
bool Q1_CL_PixelArtEnabled(void);
bool Q1_CL_DitherEnabled(void);
float Q1_CL_RenderScale(void);

/* Effects (q1_cl_main.c) */
q1_dlight_t *Q1_CL_AllocDlight(int key);
void Q1_CL_RunParticleEffect(const vec3_t org, const vec3_t dir, int color, int count);
void Q1_CL_ParticleExplosion(const vec3_t org);
void Q1_CL_ParticleExplosion2(const vec3_t org, int color_start, int color_len);
void Q1_CL_BlobExplosion(const vec3_t org);
void Q1_CL_LavaSplash(const vec3_t org);
void Q1_CL_TeleportSplash(const vec3_t org);
void Q1_CL_RocketTrail(const vec3_t start, const vec3_t end, int type);
void Q1_CL_EntityParticles(const vec3_t org);
void Q1_CL_ParticleRain(const vec3_t mins, const vec3_t maxs, const vec3_t dir, int count, int colorbase, bool snow);
void Q1_CL_ParticleCube(const vec3_t mins, const vec3_t maxs, const vec3_t dir, int count, int colorbase, bool gravity, float jitter);
void Q1_CL_BloodEffect(const vec3_t org, const vec3_t dir, int count);
void Q1_CL_SparkEffect(const vec3_t org, const vec3_t dir, int count);
void Q1_CL_ExplosionRGB(const vec3_t org, const vec3_t color);
void Q1_CL_CustomFlash(const vec3_t org, float radius, float lifetime, const vec3_t color);
void Q1_CL_PointParticles(int effectnum, const vec3_t org, const vec3_t vel, int count);
void Q1_CL_TrailParticles(int effectnum, const vec3_t start, const vec3_t end);
void Q1_CL_ParseBeam(int model_slot, sizebuf_t *msg);
void Q1_CL_AddBonusFlash(void);
void Q1_CL_ParseDamage(int armor, int blood, const vec3_t from);
void Q1_CL_InvalidatePlayerSkin(int slot);

/* Status bar & HUD (q1_sbar.c) */
void Q1_Sbar_Init(void);
void Q1_Sbar_RegisterMedia(void);
void Q1_Sbar_Draw(void);
void Q1_Sbar_DrawSpeedrunOverlays(void);
void Q1_Sbar_DrawCenterPrint(void);
void Q1_Sbar_DrawIntermission(void);
void Q1_Sbar_DrawFinale(void);
void Q1_Sbar_DrawPause(void);
void Q1_Sbar_DrawLoading(void);

/* Retail Q1 Menu (q1_menu.c) */
void Q1_Menu_Init(void);
void Q1_Menu_RegisterMedia(void);
void Q1_Menu_Open(int menu_id);
void Q1_Menu_Close(void);
bool Q1_Menu_IsOpen(void);
bool Q1_Menu_IsTransparent(void);
void Q1_Menu_Draw(void);
void Q1_Menu_KeyEvent(int key, bool down);
void Q1_Menu_CharEvent(int ch);

/* Shared helper to register a WAD2 QPIC lump as an engine qhandle_t */
qhandle_t Q1_RegisterWadPic(const char *lump_name, bool permanent);
qhandle_t Q1_RegisterLmpPic(const char *path, bool permanent);
qhandle_t Q1_GetConcharsFont(void);
qhandle_t Q1_GetConbackPic(void);

/* Input & state bridge from src/client */
void CL_Q1_SampleInput(vec3_t out_viewangles, float *out_forward, float *out_side,
                       float *out_up, int *out_buttons, int *out_impulse);
void CL_Q1_SetViewAngles(const vec3_t angles);
void CL_Q1_SyncState(bool active, bool demo_playback, int client_num);
void CL_Q1_SetUnderwater(bool underwater);

#ifdef __cplusplus
}
#endif
