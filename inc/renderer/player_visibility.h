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

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"

#ifdef __cplusplus
extern "C" {
#endif

#define R_PLAYERVIS_OUTLINE_WIDTH_MIN       0.5f
#define R_PLAYERVIS_OUTLINE_WIDTH_MAX       6.0f
#define R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT   2.5f

#define R_PLAYERVIS_RIMLIGHT_POWER_MIN      0.0f
#define R_PLAYERVIS_RIMLIGHT_POWER_MAX      8.0f
#define R_PLAYERVIS_RIMLIGHT_POWER_DEFAULT  3.0f
#define R_PLAYERVIS_RIMLIGHT_FLOOR_DEFAULT  0.0f

#define R_PLAYERVIS_OCCLUDED_ALPHA_DEFAULT  0.55f

/* Dedicated high stencil bits shared by OpenGL and Vulkan outline passes.
 * Low bits (0x01..0x0F) remain untouched for planar shadows. */
#define R_PLAYERVIS_STENCIL_LOS_BIT         0x40u
#define R_PLAYERVIS_STENCIL_XRAY_BIT        0x80u
#define R_PLAYERVIS_STENCIL_BOTH_BITS       (R_PLAYERVIS_STENCIL_LOS_BIT | R_PLAYERVIS_STENCIL_XRAY_BIT)

/* entity_t.outline_flags bits */
#define R_ENTITY_OUTLINE_FLAG_DIST_FADE     BIT(0)

typedef enum {
    R_PLAYERVIS_MODE_SP = 0,
    R_PLAYERVIS_MODE_COOP = 1,
    R_PLAYERVIS_MODE_FFA = 2,
    R_PLAYERVIS_MODE_TDM = 3
} r_player_vis_game_mode_t;

typedef enum {
    R_PLAYERVIS_CLASS_NONE = 0,
    R_PLAYERVIS_CLASS_ENEMY = 1,
    R_PLAYERVIS_CLASS_TEAMMATE = 2,
    R_PLAYERVIS_CLASS_COOP_ALLY = 3,
    R_PLAYERVIS_CLASS_SPECTATOR_ENEMY = 4,
    R_PLAYERVIS_CLASS_SPECTATOR_TEAMMATE = 5,
    R_PLAYERVIS_CLASS_SPECTATOR_COOP = 6
} r_player_vis_class_t;

typedef enum {
    R_PLAYERVIS_XRAY_NEVER = 0,
    R_PLAYERVIS_XRAY_TEAM_AND_SPEC = 1,
    R_PLAYERVIS_XRAY_SPEC_ONLY = 2
} r_player_vis_through_wall_t;

typedef struct {
    float outline_enemy;
    float outline_team;
    float rimlight_enemy; /* < 0 => follow outline_enemy */
    float rimlight_team;  /* < 0 => follow outline_team */
    float outline_width;
    float outline_occluded_alpha;
    bool outline_team_colors;
    bool outline_distance_fade;
    r_player_vis_through_wall_t through_walls;
    float rimlight_power;
    float rimlight_floor;
    float enemy_color[3];
    float team_color[3];
    float team1_color[3];
    float team2_color[3];
    float team3_color[3];
    float team4_color[3];
} r_player_vis_settings_t;

typedef struct {
    bool active;
    bool has_outline;
    bool has_rimlight;
    bool through_walls;
    bool distance_fade;
    color_t color;
    float outline_strength;
    float outline_width;
    float outline_occluded_alpha;
    float rim_strength;
    float rim_power;
    float rim_floor;
} r_player_vis_resolved_t;

void R_PlayerVis_RegisterCvars(void);
void R_PlayerVis_DefaultSettings(r_player_vis_settings_t *out);
void R_PlayerVis_ReadSettings(r_player_vis_settings_t *out);
bool R_PlayerVis_SettingsActive(const r_player_vis_settings_t *settings);

/* Parses float triples ("1 0.12 0.05" or "1,0.12,0.05"), hex ("#ff1f0d" / "#f10"),
 * or common color names ("red", "cyan", "green", "blue", "yellow", etc.). */
bool R_PlayerVis_ParseColor(const char *text, const float fallback[3], float out_rgb[3]);

r_player_vis_class_t R_PlayerVis_ClassifyTarget(r_player_vis_game_mode_t mode,
                                                uint8_t target_team,
                                                uint8_t reference_team,
                                                bool spectating,
                                                bool free_flight);

bool R_PlayerVis_Resolve(const r_player_vis_settings_t *settings,
                         r_player_vis_class_t vis_class,
                         uint8_t target_team,
                         r_player_vis_resolved_t *out);

void R_PlayerVis_ApplyToEntity(entity_t *ent, const r_player_vis_resolved_t *resolved);
void R_PlayerVis_ClearEntity(entity_t *ent);

bool R_PlayerVis_ClassicTeamFromSkin(const char *skin_name, uint8_t *out_team);
r_player_vis_game_mode_t R_PlayerVis_InferClassicQ2Mode(int maxclients,
                                                        bool local_coop,
                                                        bool local_dm,
                                                        bool local_teamplay,
                                                        const char *statusbar,
                                                        const char *gamedir,
                                                        bool any_ctf_skins);

#ifdef __cplusplus
}
#endif
