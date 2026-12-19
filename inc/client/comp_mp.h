/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#ifndef CLIENT_COMP_MP_H
#define CLIENT_COMP_MP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Q2MP-03: Competitive Visibility (Forced Models/Skins, Brightskins, TDM)
 * ========================================================================= */

typedef struct {
    bool    forced;
    char    model[64];
    char    skin[64];
} comp_forced_skin_t;

/* Classify classic Q2 player team from skin name (ctf_r/ctf_b/red/blue) OR
 * model-based TDM (male vs female vs cyborg in OpenTDM / DF_MODELTEAMS).
 * Returns 1..4 on match, 0 if unknown/FFA. */
uint8_t CompMP_ClassifyClassicTeam(const char *model_name, const char *skin_name,
                                   bool model_based_tdm);

/* Determine whether a classic Q2 player slot is a teammate of ref_model/ref_skin
 * under skin-based CTF/TDM or model-based TDM. */
bool CompMP_IsClassicTeammate(const char *model_name, const char *skin_name,
                              const char *ref_model, const char *ref_skin,
                              bool model_based_tdm);

/* Resolve forced enemy/team model & skin strings (pure, no R_Register calls). */
bool CompMP_ResolveForcedModelSkin(bool is_teammate, bool allowed_by_policy,
                                   const char *enemy_model, const char *enemy_skin,
                                   const char *team_model, const char *team_skin,
                                   comp_forced_skin_t *out);

/* Parse RGB color string ("r g b", "#RRGGBB", or common color name) into 0..1 floats. */
bool CompMP_ParseColorRGB(const char *text, float out_rgb[3]);

/* =========================================================================
 * Q2MP-04: Strafe / CGaz / Q2 Snapzone HUD Math
 * ========================================================================= */

typedef struct {
    float   speed_xy;       /* horizontal speed (ups) */
    float   peak_speed_xy;  /* rolling peak horizontal speed */
    float   pre_speed_xy;   /* last takeoff horizontal speed */
    float   vel_yaw_deg;    /* direction of horizontal velocity (deg) */
    float   wish_yaw_deg;   /* direction of wish movement relative to view (deg) */
    float   opt_angle_deg;  /* optimal strafe angle delta from velocity (deg) */
    float   min_angle_deg;  /* minimum angle to begin accelerating (deg) */
    float   max_angle_deg;  /* maximum angle before losing speed (deg) */
    float   cur_angle_deg;  /* current angle between wishdir and velocity (deg) */
    float   accel_ratio;    /* 0..1 instantaneous strafe efficiency */
    bool    accelerating;
    bool    grounded;
    float   snap_zone_yaw_deg; /* nearest Q2 45/90 quantized acceleration band */
    bool    in_snap_zone;
} comp_strafe_hud_t;

void CompMP_ComputeStrafeHud(const float vel[3], float view_yaw_deg,
                             float forwardmove, float sidemove,
                             bool grounded, float max_speed,
                             float accel, float frametime,
                             comp_strafe_hud_t *state);

/* =========================================================================
 * Q2MP-04: Damage-Scaled Hitsounds & Procedural Tone Synthesis
 * ========================================================================= */

/* Compute Quake Live-style pitch multiplier from hit damage (heavier hit = lower pitch). */
float CompMP_ComputeHitsoundPitch(int damage, float min_pitch, float max_pitch);

/* Generate a clean zero-asset 16-bit mono PCM hitsound or kill chime
 * (kind 0 = hit tick, kind 1 = kill confirmation double chime). */
size_t CompMP_SynthesizeTonePCM(int kind, int sample_rate,
                                int16_t *out_samples, size_t max_samples);

/* =========================================================================
 * Q2MP-04: Per-Weapon Overrides & Native +zoom
 * ========================================================================= */

#define COMP_MAX_WEAPON_CFGS 24

typedef struct {
    char    weapon[32];     /* normalized weapon token, e.g. "railgun", "rocket", "ssg" */
    bool    has_fov;
    float   fov;
    bool    has_sens;
    float   sens_scale;     /* multiplier on base sensitivity (e.g. 0.75) */
    bool    has_crosshair;
    int     crosshair_style;
    bool    has_gun;
    int     cl_gun;         /* 0=hide, 1=default, 2=right, 3=left */
    bool    has_gunalpha;
    float   gunalpha;
} comp_weapon_cfg_t;

typedef struct {
    comp_weapon_cfg_t entries[COMP_MAX_WEAPON_CFGS];
    int               count;
} comp_weapon_cfg_table_t;

void CompMP_WeaponCfgInit(comp_weapon_cfg_table_t *tbl);
const char *CompMP_NormalizeWeaponName(const char *raw, char *buf, size_t buf_size);
bool CompMP_WeaponCfgSet(comp_weapon_cfg_table_t *tbl, const char *weapon,
                         const char *param, const char *value);
bool CompMP_WeaponCfgClear(comp_weapon_cfg_table_t *tbl, const char *weapon);
const comp_weapon_cfg_t *CompMP_WeaponCfgFind(const comp_weapon_cfg_table_t *tbl,
                                              const char *weapon_or_model);

typedef struct {
    bool    held;
    bool    toggled;
    float   frac;           /* 0..1 smooth transition */
} comp_zoom_state_t;

void CompMP_ZoomUpdate(comp_zoom_state_t *z, float frametime_sec, float zoom_time_sec);
float CompMP_ZoomEffectiveFov(const comp_zoom_state_t *z, float base_fov, float zoom_fov);
float CompMP_ZoomSensScale(const comp_zoom_state_t *z, float base_fov,
                           float zoom_fov, float zoom_sens);

/* =========================================================================
 * Q2MP-04: Killfeed / Obituary Ring
 * ========================================================================= */

#define COMP_KILLFEED_MAX 8

typedef struct {
    char        attacker[48];
    char        victim[48];
    char        weapon[24];
    char        raw[128];
    unsigned    timestamp_ms;
    bool        is_suicide;
    bool        local_involved;
} comp_killfeed_entry_t;

typedef struct {
    comp_killfeed_entry_t items[COMP_KILLFEED_MAX];
    int                   count;
} comp_killfeed_t;

bool CompMP_ParseObituaryLine(const char *line, const char *local_name,
                              comp_killfeed_entry_t *out);
void CompMP_KillfeedPush(comp_killfeed_t *kf, const comp_killfeed_entry_t *entry,
                         unsigned now_ms);

/* =========================================================================
 * Q2MP-06: Templated Auto-Record, Demo Bookmarks & Offline Item Timers
 * ========================================================================= */

size_t CompMP_FormatAutoRecordName(const char *tmpl,
                                   const char *map, const char *server,
                                   const char *pov, const char *mod,
                                   int year, int mon, int day,
                                   int hour, int min, int sec,
                                   char *out, size_t out_size);

#define COMP_MAX_DEMO_BOOKMARKS 64

typedef struct {
    int     frame;
    float   percent;
    char    label[48];
} comp_demo_bookmark_t;

typedef struct {
    comp_demo_bookmark_t items[COMP_MAX_DEMO_BOOKMARKS];
    int                  count;
} comp_demo_bookmarks_t;

bool CompMP_BookmarkAdd(comp_demo_bookmarks_t *bm, int frame, float percent,
                        const char *label);
int CompMP_BookmarkNext(const comp_demo_bookmarks_t *bm, int current_frame);
int CompMP_BookmarkPrev(const comp_demo_bookmarks_t *bm, int current_frame);
void CompMP_BookmarkClear(comp_demo_bookmarks_t *bm);

/* Offline-only Practice Item Respawn Timers (STRICTLY refused on live remote MP). */
#define COMP_MAX_PRACTICE_TIMERS 12

typedef struct {
    char        name[32];
    int         entity_num;
    unsigned    respawn_ms;     /* target cl.time when item returns */
    unsigned    duration_ms;    /* 20000 armor, 30000 mega, 60000 quad, 300000 invuln */
    float       color[3];
    bool        active;
} comp_practice_timer_t;

typedef struct {
    comp_practice_timer_t items[COMP_MAX_PRACTICE_TIMERS];
    int                   count;
} comp_practice_timers_t;

/* Returns false and clears timers whenever is_live_remote_mp is true. */
bool CompMP_PracticeTimersAllowed(bool is_live_remote_mp, bool is_demo_or_spec);
bool CompMP_PracticeTimerTrigger(comp_practice_timers_t *pt,
                                 bool is_live_remote_mp, bool is_demo_or_spec,
                                 int entity_num, const char *model_path,
                                 unsigned now_ms);
void CompMP_PracticeTimersPrune(comp_practice_timers_t *pt, unsigned now_ms);

/* =========================================================================
 * Q2MP-05: Full-Server Connect Queue & quake2:// URI Sanitization
 * ========================================================================= */

typedef struct {
    bool        active;
    char        address[128];
    unsigned    next_retry_ms;
    unsigned    interval_ms;
    int         attempts;
} comp_connect_queue_t;

void CompMP_ConnectQueueStart(comp_connect_queue_t *q, const char *addr,
                              unsigned now_ms, unsigned interval_ms);
void CompMP_ConnectQueueStop(comp_connect_queue_t *q);
bool CompMP_ConnectQueueShouldRetry(comp_connect_queue_t *q, unsigned now_ms);
bool CompMP_ParseQuake2URI(const char *uri, char *out_addr, size_t out_size);

/* =========================================================================
 * Engine-Integrated Client Runtime Lifecycle (compiled into fntech2 client)
 * ========================================================================= */
#ifndef FNTECH2_COMP_MP_PURE_ONLY
void CL_CompMP_Init(void);
void CL_CompMP_Shutdown(void);
void CL_CompMP_OnMapStart(void);
void CL_CompMP_OnDisconnect(void);
void CL_CompMP_OnPrint(int level, const char *text);
void CL_CompMP_OnIntermission(void);
void CL_CompMP_OnServerFull(const char *addr);
void CL_CompMP_CancelConnectQueue(void);
void CL_CompMP_Frame(float frametime_sec);

/* Accessors used by entities.c, input.c, view.c, screen.c, demo.c, rml_runtime.cpp */
bool CL_CompMP_ResolvePlayerForcedSkin(bool is_teammate, bool live_mp_player,
                                       comp_forced_skin_t *out);
bool CL_CompMP_GetBrightskin(bool is_teammate, bool live_mp_player,
                             float out_rgb[3]);
void CL_CompMP_UpdateZoomAndWeaponOverrides(float frametime_sec);
float CL_CompMP_GetEffectiveFov(float base_fov);
float CL_CompMP_GetEffectiveSensScale(float base_fov);
int CL_CompMP_GetEffectiveClGun(int default_cl_gun);
float CL_CompMP_GetEffectiveGunAlpha(float default_alpha);
int CL_CompMP_GetEffectiveCrosshairStyle(int default_style);
void CL_CompMP_TriggerHitsound(int damage);
void CL_CompMP_TriggerKillsound(void);
void CL_CompMP_TrackEntityDisappearance(int entnum, const char *model_path);
void CL_CompMP_DrawOverlays(int hud_x, int hud_y, int hud_w, int hud_h, float alpha);
void CL_CompMP_DrawDemoBookmarks(int bar_x, int bar_y, int bar_w, int bar_h);
bool CL_CompMP_DemoFreecamActive(void);
void CL_CompMP_ApplyDemoFreecam(float vieworg[3], float viewangles[3], float frametime);
const comp_killfeed_t *CL_CompMP_GetKillfeed(void);
const comp_strafe_hud_t *CL_CompMP_GetStrafeHud(void);
const comp_practice_timers_t *CL_CompMP_GetPracticeTimers(void);
size_t CL_CompMP_FormatCurrentAutoRecord(char *out, size_t out_size);
#endif /* !FNTECH2_COMP_MP_PURE_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* CLIENT_COMP_MP_H */
