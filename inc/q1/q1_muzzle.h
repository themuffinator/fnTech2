/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-1998 Raven Software Corp.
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
#include "client/enhanced_effects.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolved Quake / Q1RE / QW / Hexen II / HexenWorld weapon muzzle descriptor */
typedef struct {
    cl_fx_muzzle_style_t style;
    vec3_t               tint;           /* 3D muzzle flash linear/sRGB tint */
    vec3_t               dlight_tint;    /* Enhanced-mode dynamic light tint */
    float                scale;          /* Muzzle flash scale */
    int                  muzzle_flags;   /* Extra CL_FX_MUZZLE_* flags (e.g. CL_FX_MUZZLE_TWIN) */
    int                  bullet_tracers; /* Hitscan tracer count (0 for non-hitscan) */
    vec3_t               barrel_ofs;     /* Viewmodel-local (forward, right, up) barrel tip */
    bool                 is_melee;       /* Pure melee / non-flash weapon */
} q1_weapon_muzzle_info_t;

/* Resolve first-person / player weapon muzzle style, color, scale, and exact
 * viewmodel-local barrel tip across Quake (id1/hipnotic/rogue/dopa/mg1/mg3/ctf/AD),
 * QuakeWorld, Hexen II (data1/portals), and HexenWorld (including Siege Dwarf).
 * fallback_mdl_tip is an optional MDL-space (x_fwd, y_left, z_up) tip from
 * Q1_ModelMeta_GetMuzzleTip() for unknown custom mod viewmodels. */
bool Q1_ResolveWeaponMuzzle(bool is_hexen2_family,
                            const char *viewmodel_name,
                            int active_weapon,
                            int viewmodel_frame,
                            int h2_playerclass,
                            bool h2_tome_active,
                            const float *fallback_mdl_tip,
                            q1_weapon_muzzle_info_t *out_info);

/* Resolve third-person monster / remote-player muzzle style, color, scale, and tracers.
 * player_weapon_family optionally supplies q1_cl.player_weapon_family[ent-1] for remote players. */
bool Q1_ResolveMonsterMuzzle(bool is_hexen2_family,
                             const char *model_name,
                             uint8_t player_weapon_family,
                             q1_weapon_muzzle_info_t *out_info);

/* Compute world-space barrel tip and right axis from viewmodel origin and camera basis,
 * honoring left-handed viewmodel horizontal reflection (reflect_x < 0). */
void Q1_ComputeViewmodelBarrelTip(const vec3_t vieworg,
                                  const vec3_t vm_origin,
                                  const vec3_t fwd,
                                  const vec3_t right,
                                  const vec3_t up,
                                  const vec3_t barrel_ofs,
                                  bool mirror_x,
                                  vec3_t out_tip,
                                  vec3_t out_right);

#ifdef __cplusplus
}
#endif
