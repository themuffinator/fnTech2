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

#ifndef CLIENT_LIQUID_SPLASH_H
#define CLIENT_LIQUID_SPLASH_H

#include "shared/shared.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CL_LIQUID_NONE   0
#define CL_LIQUID_WATER  1
#define CL_LIQUID_SLIME  2
#define CL_LIQUID_LAVA   3

typedef struct {
    bool  active;
    bool  hot_steam;
    bool  heavy_sound;
    bool  is_gib;
    float scale;
    float ripple_strength;
    float min_speed;
} cl_projectile_splash_profile_t;

#define CL_SPLASH_SOUND_GATE_CAP 8u

typedef struct {
    vec3_t pos;
    float  time;
} cl_splash_sound_entry_t;

typedef struct {
    cl_splash_sound_entry_t entries[CL_SPLASH_SOUND_GATE_CAP];
    uint32_t                cursor;
    float                   last_global_time;
} cl_splash_sound_gate_t;

/* Pure unit-testable classification & spatial/temporal audio throttle helpers */
int  CL_LiquidSplash_KindFromContents(uint32_t contents);
bool CL_LiquidSplash_IsBrownWaterSurface(const char *surface_name);
cl_projectile_splash_profile_t CL_LiquidSplash_ClassifyProjectile(uint64_t effects,
                                                                  uint32_t renderfx,
                                                                  const char *model_name);
void CL_SplashSoundGate_Reset(cl_splash_sound_gate_t *gate);
bool CL_SplashSoundGate_TryConsume(cl_splash_sound_gate_t *gate,
                                   const float pos[3], float now,
                                   float min_global_dt, float min_local_dt,
                                   float local_radius);

/* Runtime client liquid penetration tracking (works across Q2, Q2RE, Q1, QW, Hexen II, HW, licensees) */
void CL_LiquidSplash_SetPointContentsHook(uint32_t (*fn)(const float pos[3]));
void CL_LiquidSplash_Reset(void);
void CL_LiquidSplash_InvalidateSounds(void);
void CL_LiquidSplash_TrackEntity(int entnum, uint64_t effects, uint32_t renderfx,
                                 const char *model_name, const vec3_t cur_origin,
                                 int frame_id, float now_sec);
void CL_LiquidSplash_FinishFrame(int frame_id, float now_sec);
void CL_LiquidSplash_RailSegment(const vec3_t start, const vec3_t end, float now_sec);
void CL_LiquidSplash_PlayHitscanSound(const vec3_t pos, int splash_subtype,
                                      int particle_count, float now_sec);

#ifdef __cplusplus
}
#endif

#endif /* CLIENT_LIQUID_SPLASH_H */
