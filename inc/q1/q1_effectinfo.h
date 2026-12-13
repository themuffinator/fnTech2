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

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    Q1_EFF_TYPE_ALPHA = 0,
    Q1_EFF_TYPE_SPARK,
    Q1_EFF_TYPE_SMOKE,
    Q1_EFF_TYPE_BLOOD,
    Q1_EFF_TYPE_BUBBLE,
    Q1_EFF_TYPE_STATIC,
    Q1_EFF_TYPE_DECAL,
} q1_effect_type_t;

typedef struct {
    int                 next_stage;         // -1 = end of stage chain for this effect
    q1_effect_type_t    type;
    float               count;
    float               count_abs;
    float               trail_spacing;
    byte                color_min[3];
    byte                color_max[3];
    float               alpha_min;
    float               alpha_max;
    float               alpha_fade;
    float               size_min;
    float               size_max;
    float               size_increase;
    vec3_t              origin_offset;
    vec3_t              origin_jitter;
    vec3_t              velocity_offset;
    vec3_t              velocity_jitter;
    float               velocity_multiplier;
    float               gravity;
    float               air_friction;
    float               bounce;
    float               light_radius;
    float               light_radius_fade;
    vec3_t              light_color;
    bool                blend_add;
    bool                underwater_only;
    bool                not_underwater;
} q1_effect_stage_t;

typedef struct {
    char    name[64];
    int     first_stage;    // -1 if no stages (fallback/unnamed)
    int     last_stage;
    int     num_stages;
} q1_effect_def_t;

void Q1_EffectInfo_Clear(void);
bool Q1_EffectInfo_ParseMemory(const char *text, size_t len);
bool Q1_EffectInfo_LoadFromVFS(void);

/* Resolve effect name (accepting optional "effectinfo." / "particles." namespace prefix)
 * to a 1-based positive handle, or -1 if name is empty. */
int  Q1_EffectInfo_Find(const char *name);
int  Q1_EffectInfo_FindExact(const char *name);

const q1_effect_def_t   *Q1_EffectInfo_Get(int index);
const q1_effect_stage_t *Q1_EffectInfo_GetStage(int stage_idx);
int                      Q1_EffectInfo_Count(void);

#ifdef __cplusplus
}
#endif
