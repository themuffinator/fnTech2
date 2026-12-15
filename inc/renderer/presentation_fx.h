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

#ifndef RENDERER_PRESENTATION_FX_H
#define RENDERER_PRESENTATION_FX_H

#include "shared/shared.h"
#include "common/bsp.h"
#include "refresh/refresh.h"

/* REND-08 Interactive Liquid Ripples */
#define R_LIQUID_MAX_RIPPLES        16
#define R_LIQUID_SHADER_RIPPLES     4

typedef struct {
    vec3_t  origin;
    float   birth_time;
    float   duration;
    float   radius;
    float   strength;
    bool    active;
} r_liquid_ripple_t;

typedef struct {
    vec4_t  pos_time[R_LIQUID_SHADER_RIPPLES]; /* xyz = world pos, w = age (sec) */
    vec4_t  params[R_LIQUID_SHADER_RIPPLES];   /* x = radius, y = strength, z = inv_dur, w = active */
} r_liquid_ripple_uniforms_t;

/* REND-08 Cinematic Underwater State */
typedef enum {
    R_LIQUID_TYPE_NONE       = 0,
    R_LIQUID_TYPE_WATER      = 1,
    R_LIQUID_TYPE_SLIME      = 2,
    R_LIQUID_TYPE_LAVA       = 3,
    R_LIQUID_TYPE_BLOOD      = 4,
    R_LIQUID_TYPE_TELEPORTER = 5,
} r_liquid_type_t;

typedef struct {
    float           blend;       /* smooth [0..1] over 200ms */
    r_liquid_type_t liquid_type;
    vec3_t          absorption_rgb;
    float           dispersion;  /* subtle chromatic offset */
    float           vignette;
} r_underwater_state_t;

/* REND-08 Camera-Only Motion Blur State */
typedef struct {
    bool     valid;
    uint32_t map_gen;
    vec3_t   prev_origin;
    vec3_t   prev_angles;
    vec2_t   screen_velocity; /* clamped NDC-scaled blur vector */
} r_motion_blur_state_t;

/* REND-08 Classic-Map Static Light Sidecar + SURF_LIGHT Proxies */
#define R_MAP_STATIC_LIGHTS_MAX     64

typedef struct {
    vec3_t  origin;
    vec3_t  color;
    float   radius;
    float   intensity;
    bool    is_spot;
    vec3_t  spot_dir;
    float   spot_cone_cos;
    bool    cast_shadow;
    bool    from_sidecar;
    uint8_t cookie_index;
    float   cookie_rotation;
    char    cookie_path[MAX_QPATH];
    bool    cookie_is_ies;
} r_map_static_light_t;

typedef struct {
    r_map_static_light_t lights[R_MAP_STATIC_LIGHTS_MAX];
    uint32_t             count;
    bool                 has_sun_override;
    vec3_t               sun_dir;
    vec3_t               sun_color;
    float                sun_intensity;
    float                weather_wetness;
} r_map_light_set_t;

void R_PresentationFX_Init(void);
void R_PresentationFX_ResetMap(const bsp_t *bsp, const char *map_name);

/* Interactive liquid ripples */
void R_LiquidRipples_Clear(void);
void R_LiquidRipples_Add(const vec3_t origin, float radius, float strength, float now_time);
void R_LiquidRipples_PackUniforms(const vec3_t vieworg, float now_time,
                                  r_liquid_ripple_uniforms_t *out);

/* Smooth 200ms cinematic underwater transition */
void R_Underwater_Reset(void);
void R_Underwater_Update(bool submerged, r_liquid_type_t type, float dt,
                         r_underwater_state_t *out);

/* Camera-only motion blur velocity (teleport & fast-turn clamped) */
void R_MotionBlur_Reset(r_motion_blur_state_t *state);
void R_MotionBlur_Update(r_motion_blur_state_t *state, uint32_t map_gen,
                         const vec3_t vieworg, const vec3_t viewangles,
                         float dt, float strength, vec2_t out_vel);

/* Classic-map static light sidecars (maps/<map>.lights.json) & SURF_LIGHT proxies */
bool R_MapLights_ParseJson(const char *json_text, r_map_light_set_t *out);
void R_MapLights_ExtractSurfaceProxies(const bsp_t *bsp, r_map_light_set_t *out,
                                       uint32_t max_proxies);
const r_map_light_set_t *R_MapLights_GetCurrent(void);
int R_MapLights_AppendToDlights(const vec3_t vieworg, bool include_sidecar,
                                bool include_surface_proxies,
                                dlight_t *dlights, int num_dlights, int max_dlights);

#endif /* RENDERER_PRESENTATION_FX_H */
