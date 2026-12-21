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
#define Q1_PARTICLES_INITIAL    4096
#define Q1_PARTICLES_MAX        65536
#define Q1_MAX_DEMOS            8
#define Q1_SIGNONS                  4
#define Q1_MAX_PLAYER_WEAPON_SLOTS  32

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
    double              last_muzzle_mtime;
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
    bool                has_color;
} q1_fog_state_t;

typedef struct {
    player_heightfog_t  cur;
    player_heightfog_t  old;
    double              fade_time;
    double              fade_done;
} q1_heightfog_state_t;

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
    uint32_t            ref_registration_epoch;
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
    float               fov_x;
    float               fov_y;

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
    uint8_t             player_weapon_family[Q1_MAX_PLAYER_WEAPON_SLOTS];

    qhandle_t           model_simple_icon[Q1_MAX_MODELS];
    uint8_t             model_simple_icon_state[Q1_MAX_MODELS]; /* 0=unresolved, 1=ready, 2=none */
    float               model_simple_base_size[Q1_MAX_MODELS];
    float               model_simple_offset[Q1_MAX_MODELS][3];
    int                 model_simple_tex_size[Q1_MAX_MODELS][2];
    qhandle_t           armor_simple_icon[3];
    uint8_t             armor_simple_icon_state[3];
    float               armor_simple_base_size[3];
    int                 armor_simple_tex_size[3][2];

    q1_cl_entity_t      *entities;
    int                 entities_cap;
    int                 num_entities;
    q1_cl_entity_t      *static_entities;
    int                 static_entities_cap;
    int                 num_static_entities;

    char                lightstyles[Q1_MAX_LIGHTSTYLES][64];

    q1_dlight_t         dlights[Q1_MAX_DLIGHTS];
    q1_beam_t           beams[Q1_MAX_BEAMS];
    q1_particle_t       *particles;
    int                 particles_cap;
    int                 particle_cursor;
    q1_static_sound_t   *static_sounds;
    int                 static_sounds_cap;
    int                 num_static_sounds;

    /* Global fog, height fog & custom skybox state */
    q1_fog_state_t          fog;
    q1_heightfog_state_t    heightfog;
    char                    skybox_name[64];
    bool                    skybox_active;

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

#define Q1_CENTERSTRING_SIZE 4096

    /* HUD / centerprint / finale / mapper readout state */
    char                centerstring[Q1_CENTERSTRING_SIZE];
    double              centertime_off;
    double              centertime_start;
    int                 center_lines;
    double              mapname_banner_time;
    int                 last_wpoly;
    int                 last_epoly;
    int                 last_dlights;
    float               last_frametime_ms;
    qhandle_t           crosshair_custom_pic;
    char                crosshair_custom_key[64];
    bool                showscores;
    bool                loading;

    /* Computed view state for audio & rendering */
    vec3_t              refdef_vieworg;
    vec3_t              chase_pos;
    bool                chase_pos_valid;
    vec3_t              refdef_viewangles;
    vec4_t              blend;
    float               v_dmg_time;
    float               v_dmg_roll;
    float               v_dmg_pitch;
    double              bob_time;
    float               bob;
    double              oldz;
    bool                oldz_valid;

    /* Cached media handles */
    qhandle_t           conchars_pic;
    qhandle_t           conback_pic;
    qhandle_t           beam_models[4];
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
    double              h2_tome_time;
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
void Q1_CL_Rcon_f(void);
void Q1_CL_RegisterMedia(void);
void Q1_CL_ClearSimpleIconCache(void);
void Q1_CL_OnGameChanged(void);
void Q1_CL_Disconnect(void);
void Q1_CL_EstablishConnection(const char *host);
bool Q1_CL_IsConnected(void);
bool Q1_CL_IsActive(void);
void Q1_Cmd_ForwardToServer(void);

/* Scene & 2D rendering */
void Q1_CL_RenderScene(void);
void Q1_CL_Draw2D(void);
void Q1_CL_DrawCrosshairAndPauseOverlay(void);

/* Shared Quake-family enhanced muzzle flash helpers (Q1, Q1RE, QW, Hexen II, HW) */
bool Q1_CL_GetViewmodelBarrelTip(vec3_t out_tip, vec3_t out_fwd, vec3_t out_right);
void Q1_CL_SpawnMuzzleFlash(int ent_num, const vec3_t ent_origin, const vec3_t ent_angles,
                            const char *model_name, q1_dlight_t *dl);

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
bool Q1_CL_IsDemoPlayback(void);
bool Q1_CL_GetDemoBarInfo(float *out_progress, bool *out_paused, float *out_speed,
                          double *out_cur_time, double *out_total_time);
void Q1_CL_DemoSeekPercent(float percent);
void Q1_CL_DemoStep(int delta_frames);
void Q1_CL_DemoAdjustSpeed(bool faster);
void Q1_CL_DemoPauseToggle(void);
void Q1_CL_MaybeAutoRecord(const char *mapname);
void Q1_CL_CenterPrint(const char *str);
void Q1_CL_AddStuffText(const char *text);
void Q1_CL_ReloadMapMedia(void);
q1_cl_entity_t *Q1_CL_EnsureEntity(int num);
q1_cl_entity_t *Q1_CL_AllocStaticEntity(void);
q1_static_sound_t *Q1_CL_AllocStaticSound(void);
void Q1_CL_SetFog(float density, float r, float g, float b, float fade_time);
void Q1_CL_SetHeightFog(const player_heightfog_t *hf, float fade_time);
void Q1_CL_SetSkybox(const char *name);
void Q1_CL_PlayCDTrack(int track, bool looping);
void Q1_CL_PlayCDTrackLoop(int track, int looptrack);
void Q1_CL_StopCDTrack(void);
void Q1_CL_RefreshLevelMusic(void);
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
void Q1_Menu_MouseEvent(int x, int y);
void Q1_Menu_MarkMapCompleted(const char *mod_dir, const char *map_name);
bool Q1_Menu_IsMapCompleted(const char *mod_dir, const char *map_name);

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

static inline float Q1_CalcViewBob(double time, const vec3_t velocity,
                                   float bob_cvar, float bobcycle, float bobup,
                                   bool alive, bool bobskip)
{
    if (bobskip || !alive || bob_cvar <= 0.0f) {
        return 0.0f;
    }
    if (bobcycle <= 0.01f) {
        bobcycle = 0.6f;
    }
    if (bobup <= 0.01f || bobup >= 0.99f) {
        bobup = 0.5f;
    }
    double cycle = fmod(time, (double)bobcycle) / (double)bobcycle;
    if (cycle < 0.0) {
        cycle += 1.0;
    }
    if (cycle < (double)bobup) {
        cycle = M_PI * cycle / (double)bobup;
    } else {
        cycle = M_PI + M_PI * (cycle - (double)bobup) / (1.0 - (double)bobup);
    }
    float speed = sqrtf(velocity[0] * velocity[0] + velocity[1] * velocity[1]);
    float bob = speed * bob_cvar;
    bob = bob * 0.3f + bob * 0.7f * sinf((float)cycle);
    if (bob > 4.0f) {
        bob = 4.0f;
    } else if (bob < -7.0f) {
        bob = -7.0f;
    }
    return bob;
}

static inline float Q1_SmoothStairZ(double cur_z, bool onground, double dt,
                                    double *oldz, bool *oldz_valid)
{
    if (!oldz || !oldz_valid) {
        return 0.0f;
    }
    if (!*oldz_valid || fabs(cur_z - *oldz) > 36.0) {
        *oldz = cur_z;
        *oldz_valid = true;
        return 0.0f;
    }
    if (onground && cur_z - *oldz > 0.0) {
        double step_dt = dt;
        if (step_dt < 0.0) step_dt = 0.0;
        if (step_dt > 0.1) step_dt = 0.1;
        *oldz += step_dt * 80.0;
        if (*oldz > cur_z) {
            *oldz = cur_z;
        }
        if (cur_z - *oldz > 12.0) {
            *oldz = cur_z - 12.0;
        }
        return (float)(*oldz - cur_z);
    }
    *oldz = cur_z;
    return 0.0f;
}

/* Compute client entity interpolation fraction in [0, 1] between mtime1 and mtime0.
 * When connected to a local loopback server (use_local_phase), derives the exact
 * sub-tick phase from the server's fixed-step accumulator so moving platforms and
 * entities progress smoothly at arbitrary refresh rates (60/72/120/144/240+ Hz)
 * without frac=1.0 stalls or timer-beat jitter (#107). */
static inline float Q1_CL_ComputeLerpFrac(double *cl_time,
                                          double mtime0, double mtime1,
                                          bool timedemo,
                                          bool use_local_phase,
                                          double local_accum, double local_step)
{
    double span = mtime0 - mtime1;
    if (span <= 0.0 || span > 0.1 || timedemo) {
        if (cl_time) {
            *cl_time = mtime0;
        }
        return 1.0f;
    }

    if (use_local_phase && local_step > 0.0) {
        double phase = local_accum / local_step;
        if (phase < 0.0) phase = 0.0;
        if (phase > 1.0) phase = 1.0;
        if (cl_time) {
            *cl_time = mtime1 + phase * span;
        }
        return (float)phase;
    }

    if (!cl_time) {
        return 1.0f;
    }
    if (*cl_time > mtime0) {
        *cl_time = mtime0;
        return 1.0f;
    }
    if (*cl_time < mtime1) {
        *cl_time = mtime1;
        return 0.0f;
    }
    return (float)((*cl_time - mtime1) / span);
}

typedef struct {
    const char *start;
    int         len;
} q1_wrapped_line_t;

static inline int Q1_CountDecimalChars(int num)
{
    char buf[16];
    Q_snprintf(buf, sizeof(buf), "%d", num);
    return (int)strlen(buf);
}

static inline void Q1_FormatScoreboardMapName(const char *levelname, int max_chars,
                                              char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!levelname || !levelname[0] || max_chars <= 0) return;

    int limit = max_chars;
    if ((size_t)limit >= out_size) {
        limit = (int)out_size - 1;
    }
    int len = (int)strlen(levelname);
    if (len <= limit) {
        memcpy(out, levelname, (size_t)len);
        out[len] = '\0';
        return;
    }
    if (limit >= 4) {
        memcpy(out, levelname, (size_t)(limit - 3));
        out[limit - 3] = '.';
        out[limit - 2] = '.';
        out[limit - 1] = '.';
        out[limit] = '\0';
    } else {
        memcpy(out, levelname, (size_t)limit);
        out[limit] = '\0';
    }
}

static inline int Q1_WrapTextLines(const char *text, int max_cols,
                                   q1_wrapped_line_t *lines, int max_lines)
{
    if (!text || !text[0] || !lines || max_lines <= 0) return 0;
    if (max_cols < 8) max_cols = 8;

    int count = 0;
    const char *p = text;
    while (*p && count < max_lines) {
        /* Preserve empty explicit newlines */
        if (*p == '\n') {
            lines[count].start = p;
            lines[count].len = 0;
            count++;
            p++;
            continue;
        }

        const char *line_start = p;
        int len = 0;
        int last_space = -1;
        while (p[len] && p[len] != '\n' && len < max_cols) {
            if (p[len] == ' ' || p[len] == '\t') {
                last_space = len;
            }
            len++;
        }

        if (p[len] == '\0' || p[len] == '\n') {
            lines[count].start = line_start;
            lines[count].len = len;
            count++;
            p += len;
            if (*p == '\n') p++;
        } else if (last_space > 0) {
            /* Wrap cleanly at word boundary and consume separating space */
            lines[count].start = line_start;
            lines[count].len = last_space;
            count++;
            p += last_space + 1;
            while (*p == ' ' || *p == '\t') p++;
        } else {
            /* Single token longer than max_cols: hard-break */
            lines[count].start = line_start;
            lines[count].len = len;
            count++;
            p += len;
        }
    }
    return count;
}

static inline void Q1_CalcFinaleVerticalLayout(int screen_h, int base_y, float scale,
                                               int line_count, int header_bottom_y,
                                               int *out_start_y, float *out_text_scale)
{
    float tscale = scale;
    int row_h = (int)floorf(8.0f * tscale + 0.5f);
    if (row_h < 1) row_h = 1;
    int classic_y = base_y + (int)floorf(56.0f * scale + 0.5f);
    int margin = (int)floorf(8.0f * scale + 0.5f);
    if (margin < 4) margin = 4;
    int total_h = line_count * row_h;

    if (classic_y + total_h <= screen_h - margin) {
        *out_start_y = classic_y;
        *out_text_scale = tscale;
        return;
    }

    int min_top = header_bottom_y + margin;
    if (min_top < margin) min_top = margin;
    int avail_h = screen_h - margin - min_top;
    if (avail_h < 16) avail_h = 16;

    if (total_h <= avail_h) {
        *out_start_y = min_top + (avail_h - total_h) / 2;
        *out_text_scale = tscale;
        return;
    }

    /* Tall finale exceeds viewport even after shifting up: scale smoothly to fit */
    if (line_count > 0) {
        float fit_scale = (float)avail_h / (float)(line_count * 8);
        if (fit_scale < 0.5f) fit_scale = 0.5f;
        if (fit_scale < tscale) tscale = fit_scale;
    }
    *out_start_y = min_top;
    *out_text_scale = tscale;
}

/* Probe whether a point falls inside a solid BSP leaf using tree walk (header-only, #68). */
static inline bool Q1_CL_PointInSolidBSP(const bsp_t *bsp, const vec3_t p)
{
    if (!bsp || !bsp->nodes) {
        return false;
    }
    const mnode_t *node = bsp->nodes;
    while (node && node->plane) {
        const cplane_t *pl = node->plane;
        vec_t d = (pl->type < 3) ? (p[pl->type] - pl->dist) : (DotProduct(p, pl->normal) - pl->dist);
        node = node->children[d < 0];
    }
    if (!node) {
        return false;
    }
    const mleaf_t *leaf = (const mleaf_t *)node;
    return (leaf->contents[0] & CONTENTS_SOLID) != 0;
}

/* Nudge quantized Q1 explosion dlight origin out of solid/coplanar BSP surfaces (#68)
 * so point-light shadow cubemaps are not occluded by the impacted wall. */
static inline void Q1_CL_NudgeExplosionOrigin(const bsp_t *bsp, const vec3_t pos, vec3_t out)
{
    VectorCopy(pos, out);
    if (!bsp || !bsp->nodes) {
        return;
    }

    static const float dirs[6][3] = {
        {  1.0f,  0.0f,  0.0f }, { -1.0f,  0.0f,  0.0f },
        {  0.0f,  1.0f,  0.0f }, {  0.0f, -1.0f,  0.0f },
        {  0.0f,  0.0f,  1.0f }, {  0.0f,  0.0f, -1.0f },
    };

    const bool origin_solid = Q1_CL_PointInSolidBSP(bsp, pos);
    vec3_t nudge = { 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < 6; i++) {
        vec3_t near_pt, opp_pt;
        VectorMA(pos, 2.0f, dirs[i], near_pt);
        VectorMA(pos, -4.0f, dirs[i], opp_pt);
        if (Q1_CL_PointInSolidBSP(bsp, near_pt) && !Q1_CL_PointInSolidBSP(bsp, opp_pt)) {
            VectorSubtract(nudge, dirs[i], nudge);
        }
    }

    float nlen = VectorLength(nudge);
    if (nlen > 0.01f) {
        VectorScale(nudge, 1.0f / nlen, nudge);
        vec3_t cand;
        VectorMA(pos, 4.0f, nudge, cand);
        if (!Q1_CL_PointInSolidBSP(bsp, cand)) {
            VectorCopy(cand, out);
            return;
        }
        VectorMA(pos, 2.0f, nudge, cand);
        if (!Q1_CL_PointInSolidBSP(bsp, cand)) {
            VectorCopy(cand, out);
            return;
        }
    }

    if (!origin_solid) {
        return;
    }

    /* Fallback for deeply embedded origins (corners/wedges): radial shell probe */
    static const float radii[3] = { 2.0f, 4.0f, 8.0f };
    for (int r = 0; r < 3; r++) {
        float dist = radii[r];
        for (int dx = -1; dx <= 1; dx++) {
            for (int dy = -1; dy <= 1; dy++) {
                for (int dz = -1; dz <= 1; dz++) {
                    if (dx == 0 && dy == 0 && dz == 0) continue;
                    vec3_t d = { (float)dx, (float)dy, (float)dz };
                    VectorNormalize(d);
                    vec3_t cand;
                    VectorMA(pos, dist, d, cand);
                    if (!Q1_CL_PointInSolidBSP(bsp, cand)) {
                        VectorCopy(cand, out);
                        return;
                    }
                }
            }
        }
    }
}

/* Header-only client point trace against Q1 world BSP hull 0 for chase_active (#72). */
static inline int Q1_CL_HullPointContents(const q1_hull_t *hull, int num, const vec3_t p)
{
    while (num >= 0) {
        if (num < hull->firstclipnode || num > hull->lastclipnode) {
            return Q1_CONTENTS_SOLID;
        }
        const q1_clipnode_t *node = &hull->clipnodes[num];
        const cplane_t *plane = &hull->planes[node->planenum];
        float d = (plane->type < 3) ? (p[plane->type] - plane->dist)
                                    : (DotProduct(plane->normal, p) - plane->dist);
        num = (d < 0.0f) ? node->children[1] : node->children[0];
    }
    return num;
}

typedef struct {
    bool        allsolid;
    bool        startsolid;
    float       fraction;
    vec3_t      endpos;
    vec3_t      normal;
} q1_cl_trace_t;

static inline bool Q1_CL_RecursiveHullTrace(const q1_hull_t *hull, int num,
                                            float p1f, float p2f,
                                            const vec3_t p1, const vec3_t p2,
                                            q1_cl_trace_t *trace)
{
    if (num < 0) {
        if (num != Q1_CONTENTS_SOLID) {
            trace->allsolid = false;
        } else {
            trace->startsolid = true;
        }
        return true;
    }

    if (num < hull->firstclipnode || num > hull->lastclipnode) {
        return true;
    }

    const q1_clipnode_t *node = &hull->clipnodes[num];
    const cplane_t *plane = &hull->planes[node->planenum];
    float t1, t2;
    if (plane->type < 3) {
        t1 = p1[plane->type] - plane->dist;
        t2 = p2[plane->type] - plane->dist;
    } else {
        t1 = DotProduct(plane->normal, p1) - plane->dist;
        t2 = DotProduct(plane->normal, p2) - plane->dist;
    }

    if (t1 >= 0.0f && t2 >= 0.0f) {
        return Q1_CL_RecursiveHullTrace(hull, node->children[0], p1f, p2f, p1, p2, trace);
    }
    if (t1 < 0.0f && t2 < 0.0f) {
        return Q1_CL_RecursiveHullTrace(hull, node->children[1], p1f, p2f, p1, p2, trace);
    }

    const float eps = 0.03125f;
    float frac = (t1 < 0.0f) ? ((t1 + eps) / (t1 - t2)) : ((t1 - eps) / (t1 - t2));
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;

    float midf = p1f + (p2f - p1f) * frac;
    vec3_t mid;
    for (int i = 0; i < 3; i++) {
        mid[i] = p1[i] + frac * (p2[i] - p1[i]);
    }

    int side = (t1 < 0.0f) ? 1 : 0;
    if (!Q1_CL_RecursiveHullTrace(hull, node->children[side], p1f, midf, p1, mid, trace)) {
        return false;
    }
    if (Q1_CL_HullPointContents(hull, node->children[side ^ 1], mid) != Q1_CONTENTS_SOLID) {
        return Q1_CL_RecursiveHullTrace(hull, node->children[side ^ 1], midf, p2f, mid, p2, trace);
    }
    if (trace->allsolid) {
        return false;
    }

    if (!side) {
        VectorCopy(plane->normal, trace->normal);
    } else {
        VectorNegate(plane->normal, trace->normal);
    }

    while (Q1_CL_HullPointContents(hull, hull->firstclipnode, mid) == Q1_CONTENTS_SOLID) {
        frac -= 0.1f;
        if (frac < 0.0f) {
            trace->fraction = midf;
            VectorCopy(mid, trace->endpos);
            return false;
        }
        midf = p1f + (p2f - p1f) * frac;
        for (int i = 0; i < 3; i++) {
            mid[i] = p1[i] + frac * (p2[i] - p1[i]);
        }
    }

    trace->fraction = midf;
    VectorCopy(mid, trace->endpos);
    return false;
}

static inline void Q1_CL_ClipChaseTarget(const bsp_t *world, const vec3_t eye_org,
                                         const vec3_t desired, vec3_t out_clipped)
{
    VectorCopy(desired, out_clipped);
    if (!world || !world->q1_data || world->q1_data->num_submodels <= 0) {
        return;
    }
    const q1_hull_t *hull = &world->q1_data->submodels[0].hulls[0];
    if (!hull->clipnodes || !hull->planes) {
        return;
    }

    vec3_t delta;
    VectorSubtract(desired, eye_org, delta);
    float dist = VectorLength(delta);
    if (dist < 0.01f) {
        return;
    }

    const float margin = 4.0f;
    vec3_t dir;
    VectorScale(delta, 1.0f / dist, dir);

    /* Extend trace slightly past desired target so the near clip plane stays clear of walls. */
    vec3_t probe_end;
    VectorMA(eye_org, dist + margin, dir, probe_end);

    q1_cl_trace_t tr;
    memset(&tr, 0, sizeof(tr));
    tr.fraction = 1.0f;
    tr.allsolid = true;
    VectorCopy(probe_end, tr.endpos);

    Q1_CL_RecursiveHullTrace(hull, hull->firstclipnode, 0.0f, 1.0f, eye_org, probe_end, &tr);
    if (tr.fraction < 1.0f) {
        float hit_dist = tr.fraction * (dist + margin);
        float safe_dist = hit_dist - margin;
        if (safe_dist < 0.0f) {
            safe_dist = 0.0f;
        }
        if (safe_dist < dist) {
            VectorMA(eye_org, safe_dist, dir, out_clipped);
        }
        if (Q1_CL_HullPointContents(hull, hull->firstclipnode, out_clipped) == Q1_CONTENTS_SOLID) {
            vec3_t pushed;
            VectorMA(tr.endpos, margin, tr.normal, pushed);
            if (Q1_CL_HullPointContents(hull, hull->firstclipnode, pushed) != Q1_CONTENTS_SOLID) {
                VectorCopy(pushed, out_clipped);
            } else {
                VectorCopy(eye_org, out_clipped);
            }
        }
    }
}

/* Compute wall-clipped, optionally smoothed third-person chasecam position (#72). */
static inline void Q1_CL_UpdateChaseCam(const bsp_t *world, const vec3_t eye_org,
                                        const vec3_t viewangles,
                                        float chase_back, float chase_up, float chase_right,
                                        float chase_smooth, double dt,
                                        vec3_t chase_pos, bool *chase_pos_valid,
                                        vec3_t out_vieworg)
{
    vec3_t fwd, right, up;
    AngleVectors(viewangles, fwd, right, up);

    vec3_t desired;
    VectorMA(eye_org, -chase_back, fwd, desired);
    VectorMA(desired, chase_right, right, desired);
    desired[2] += chase_up;

    vec3_t target;
    Q1_CL_ClipChaseTarget(world, eye_org, desired, target);

    bool snap = !chase_pos_valid || !*chase_pos_valid || chase_smooth <= 0.0f || dt <= 0.0;
    if (!snap) {
        float jump_dist = VectorDistance(chase_pos, target);
        if (jump_dist > 256.0f) {
            snap = true;
        }
    }

    if (snap) {
        VectorCopy(target, chase_pos);
        if (chase_pos_valid) {
            *chase_pos_valid = true;
        }
    } else {
        float clamped_smooth = Q_clipf(chase_smooth, 0.1f, 4.0f);
        float rate = 16.0f / clamped_smooth;
        float alpha = 1.0f - expf(-rate * Q_clipf((float)dt, 0.0f, 0.25f));
        vec3_t blended;
        for (int i = 0; i < 3; i++) {
            blended[i] = chase_pos[i] + alpha * (target[i] - chase_pos[i]);
        }
        /* Re-clip the smoothed position against BSP geometry so rapid turns never
         * sweep the camera through walls or ceilings. */
        Q1_CL_ClipChaseTarget(world, eye_org, blended, chase_pos);
    }

    VectorCopy(chase_pos, out_vieworg);
}

static inline const char *Q1_SkillName(int skill)
{
    if (skill <= 0) return "Easy";
    if (skill == 1) return "Normal";
    if (skill == 2) return "Hard";
    return "Nightmare";
}

/* Evaluate first-person viewmodel Ring of Shadows visibility and alpha (#99). */
static inline float Q1_CalcRingAlpha(bool invisible, float r_ringalpha, bool *out_draw)
{
    if (!invisible) {
        if (out_draw) *out_draw = true;
        return 1.0f;
    }
    if (r_ringalpha <= 0.0f) {
        if (out_draw) *out_draw = false;
        return 0.0f;
    }
    if (out_draw) *out_draw = true;
    return Q_clipf(r_ringalpha, 0.0f, 1.0f);
}

/* Compute viewmodel local-space (forward, right, up) offset from hand alignment,
 * explicit gun offsets, and optional figure-8 lateral cl_bobmodel sway (#99).
 * hand_mode matches Q2/fnTech2 convention: 0 = right, 1 = left, 2 = center (Q1 default). */
static inline void Q1_CalcViewmodelOffset(int hand_mode,
                                          float gunx, float guny, float gunz,
                                          bool bobmodel, double cl_time,
                                          const vec3_t velocity, bool onground,
                                          vec3_t out_local_ofs)
{
    float fwd_ofs = Q_clipf(gunx, -16.0f, 16.0f);
    float right_ofs = Q_clipf(guny, -16.0f, 16.0f);
    float up_ofs = Q_clipf(gunz, -16.0f, 16.0f);

    if (hand_mode == 0) {
        right_ofs += 3.5f;
    } else if (hand_mode == 1) {
        right_ofs -= 3.5f;
    }

    if (bobmodel && onground && velocity) {
        float hspeed = sqrtf(velocity[0] * velocity[0] + velocity[1] * velocity[1]);
        float scale = Q_clipf(hspeed / 320.0f, 0.0f, 1.0f);
        if (scale > 0.01f) {
            double phase = cl_time * 7.0;
            right_ofs += sinf((float)phase) * 1.15f * scale;
            up_ofs    += -fabsf(cosf((float)phase)) * 0.65f * scale;
        }
    }

    out_local_ofs[0] = fwd_ofs;
    out_local_ofs[1] = right_ofs;
    out_local_ofs[2] = up_ofs;
}

/* Format timestamped cl_autorecord demo stem: auto_<sanitized_map>_YYYYMMDD_HHMMSS (#95). */
static inline size_t Q1_CL_FormatAutoDemoName(const char *mapname,
                                              int year, int mon, int day,
                                              int hour, int min, int sec,
                                              char *out, size_t out_sz)
{
    if (!out || !out_sz) {
        return 0;
    }
    const char *base = (mapname && mapname[0]) ? COM_SkipPath(mapname) : "map";
    char clean[48];
    size_t cl = 0;
    for (const char *p = base; *p && cl + 1 < sizeof(clean); p++) {
        if (*p == '.' && (!Q_stricmp(p, ".bsp") || !Q_stricmp(p, ".dem"))) {
            break;
        }
        unsigned char c = (unsigned char)*p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            clean[cl++] = (char)c;
        } else {
            clean[cl++] = '_';
        }
    }
    if (cl == 0) {
        Q_strlcpy(clean, "map", sizeof(clean));
    } else {
        clean[cl] = '\0';
    }
    return (size_t)Q_snprintf(out, out_sz, "auto_%s_%04d%02d%02d_%02d%02d%02d",
                              clean, year, mon, day, hour, min, sec);
}

/* Compute next grown particle capacity without exceeding max_cap (#78). */
static inline int Q1_CL_NextParticlePoolCap(int cur_cap, int min_needed, int max_cap)
{
    if (max_cap < Q1_PARTICLES_INITIAL) {
        max_cap = Q1_PARTICLES_INITIAL;
    }
    if (max_cap > Q1_PARTICLES_MAX) {
        max_cap = Q1_PARTICLES_MAX;
    }
    int next = (cur_cap > 0) ? cur_cap : Q1_PARTICLES_INITIAL;
    while (next < min_needed && next < max_cap) {
        if (next > max_cap / 2) {
            next = max_cap;
        } else {
            next *= 2;
        }
    }
    if (next > max_cap) {
        next = max_cap;
    }
    return next;
}

bool Q1_CL_GetAudioMapName(char *out, size_t out_sz);
bool Q1_CL_AudioLineTrace(const vec3_t start, const vec3_t end,
                          float *out_fraction, vec3_t out_endpos,
                          bool *out_startsolid, bool *out_sky);
int Q1_CL_AudioPointContents(const vec3_t point);
bool Q1_CL_IsListenerUnderwater(void);
bool Q1_CL_GetEntitySnapshotVelocity(int entnum, vec3_t out_vel);
float Q1_CL_GetEntitySoundRadius(int entnum);

#ifdef __cplusplus
}
#endif
