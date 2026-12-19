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

#ifndef CLIENT_GORE_H
#define CLIENT_GORE_H

#include "client/enhanced_effects.h"
#include "renderer/enhanced_fx.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Dedicated Client Gore Simulation Sub-Engine (src/client/gore.c).
 *
 * Owns pressurized arterial streams, spatially-deduplicated soaked ceiling
 * drippers (that feed/grow floor puddles underneath), per-entity gib event
 * deduplication, severity-scaled impact gore (light hit vs TE_MOREBLOOD /
 * BLOODSHOWER vs explicit floor pool), gib detonations with budgeted 360-deg
 * wall/floor spatter coating, and physical flesh-chunk bounce/smear callbacks.
 *
 * Interfaces cleanly with src/client/enhanced_effects.c through a lightweight
 * runtime bridge table so gore particles/ribbons share the unified GPU batch
 * with zero redundant allocations or draw calls.
 */

typedef struct {
    vec3_t   pos;
    vec3_t   vel;
    vec3_t   accel;
    vec3_t   color;
    vec3_t   emissive;
    float    life;
    float    drag;
    float    size_start;
    float    size_end;
    float    roll;
    float    roll_vel;
    float    alpha_start;
    float    alpha_end;
    float    fade_in_frac;
    float    inv_softness;
    float    stretch_scale;
    float    curl_amp;
    float    restitution;
    uint16_t flags;
    uint8_t  mode;
    uint8_t  tile_base;
    uint8_t  priority;
    uint8_t  phys_mode;
    uint8_t  bounces;
    uint8_t  blood_flags;
} cl_gore_particle_t;

typedef struct {
    bool (*spawn_particle)(const cl_gore_particle_t *desc,
                           const r_effects_config_t *cfg,
                           const float baked_light[3]);
    int  (*alloc_ribbon)(bool green, float width, const float origin[3],
                         const float vel[3], const float baked_light[3],
                         const r_effects_config_t *cfg, uint32_t *out_gen);
    void (*update_ribbon_tip)(int ribbon_idx, uint32_t ribbon_gen,
                              const float pos[3], float width_scale);
    bool (*trace_ray)(const float start[3], const float end[3],
                      cl_fx_trace_hit_t *out_hit);
    bool (*is_submerged)(const float pos[3]);
    void (*sample_light)(const float pos[3], const r_effects_config_t *cfg,
                         float out_rgb[3]);
    void (*emit_decal)(const float pos[3], const float normal[3],
                       const float vel[3], r_blood_decal_style_t style,
                       uint32_t flags, float scale,
                       const float baked_light[3],
                       const r_effects_config_t *cfg);
    uint32_t (*rng_u32)(void);
    float    (*get_sim_time)(void);
} cl_gore_bridge_t;

void CL_Gore_Init(const cl_gore_bridge_t *bridge);
void CL_Gore_Clear(void);
void CL_Gore_OnGoreDisabled(void);

void CL_Gore_RegisterCeilingDripper(const float pos[3], uint32_t blood_flags);

void CL_Gore_SpawnImpact(const float origin[3], const float normal[3],
                         bool green, int count, int subtype,
                         const r_effects_config_t *cfg);

void CL_Gore_NoteGibEvent(int entity_num, const float origin[3], bool green,
                          const r_effects_config_t *cfg);

void CL_Gore_OnBloodParticleHit(const float pos[3], const float normal[3],
                                const float vel[3], uint32_t blood_flags,
                                bool is_flesh_chunk,
                                const r_effects_config_t *cfg);

void CL_Gore_Tick(float dt, const r_effects_config_t *cfg, uint32_t *io_traces_used);

uint32_t CL_Gore_GetActiveStreamCount(void);
uint32_t CL_Gore_GetActiveDripperCount(void);

#ifdef __cplusplus
}
#endif

#endif /* CLIENT_GORE_H */
