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

#ifndef CLIENT_ENHANCED_EFFECTS_H
#define CLIENT_ENHANCED_EFFECTS_H

#include "shared/shared.h"
#include "renderer/enhanced_fx.h"
#include "renderer/decals.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CL_FX_EXPLO_ROCKET = 0,
    CL_FX_EXPLO_GRENADE,
    CL_FX_EXPLO_WATER,
    CL_FX_EXPLO_BIG,
    CL_FX_EXPLO_BFG,
    CL_FX_EXPLO_TRACKER,
    CL_FX_EXPLO_PLAIN,
    CL_FX_EXPLO_CUSTOM_RGB,    /* Q1 TE_EXPLOSIONRGB / Hexen II / Heretic II / licensees */
    CL_FX_EXPLO_PLASMA,        /* Phalanx / sci-fi incandescent plasma detonation */
    CL_FX_EXPLO_NUKE,          /* Rogue TE_NUKEBLAST / SiN nuke thermonuclear plasma dome */
    CL_FX_EXPLO_WIDOW,         /* Rogue TE_WIDOWSPLASH multi-spectral teleport burst */
    CL_FX_EXPLO_ARCANE_ICE,    /* Hexen II / Anachronox Cryo / Daikatana Kineticore frost burst */
    CL_FX_EXPLO_ACID,          /* Hexen II / Heretic II / Daikatana Venomous / SiN mutagen */
    CL_FX_EXPLO_TACTICAL_DUST, /* D-Day artillery/mortar & SoF military dusty shrapnel blast */
    CL_FX_EXPLO_FLASHBANG,     /* SoF Flashpak / UFO:AI blinding magnesium flash */
    CL_FX_EXPLO_PAINT_GRENADE, /* Paintball 2 non-lethal pressurized paint cloud + decals */
} cl_fx_explosion_style_t;

/* Pack an explicit 24-bit RGB color (high byte 0xFF -> negative int32_t) for palette-or-RGB args */
#define CL_FX_PACK_RGB(r, g, b) \
    ((int32_t)(0xFF000000u | (((uint32_t)(b) & 0xFFu) << 16u) | \
               (((uint32_t)(g) & 0xFFu) << 8u) | ((uint32_t)(r) & 0xFFu)))

typedef enum {
    CL_FX_IMPACT_GUNSHOT = 0,
    CL_FX_IMPACT_SHOTGUN,
    CL_FX_IMPACT_SPARKS,
    CL_FX_IMPACT_WELDING,
    CL_FX_IMPACT_BLASTER,
    CL_FX_IMPACT_FLECHETTE,
    CL_FX_IMPACT_BLOOD,
    CL_FX_IMPACT_GREENBLOOD,
    CL_FX_IMPACT_SHIELD,
    CL_FX_IMPACT_SPLASH,
    CL_FX_IMPACT_GENERIC,
    CL_FX_IMPACT_PAINT, /* Paintball 2 paint splatter */
} cl_fx_impact_kind_t;

typedef enum {
    CL_FX_TRAIL_ROCKET = 0,
    CL_FX_TRAIL_GRENADE,
    CL_FX_TRAIL_FIREBALL,
    CL_FX_TRAIL_BLASTER,
    CL_FX_TRAIL_HYPERBLASTER,
    CL_FX_TRAIL_GIB,
    CL_FX_TRAIL_GREENGIB,
    CL_FX_TRAIL_FLAG,
    CL_FX_TRAIL_QUAD,
    CL_FX_TRAIL_TAG,
    CL_FX_TRAIL_IONRIPPER,
    CL_FX_TRAIL_TRACKER,
    CL_FX_TRAIL_BFG,
    CL_FX_TRAIL_PLASMA,
    CL_FX_TRAIL_MAGIC, /* Q1 Wiz/Knight/Vore, Hexen II & Heretic II spells */
} cl_fx_trail_kind_t;

typedef enum {
    CL_FX_EMITTER_BLASTER_GLOW = 0,
    CL_FX_EMITTER_HYPERBLASTER_GLOW,
    CL_FX_EMITTER_ROCKET_GLOW,
    CL_FX_EMITTER_PHALANX_ORB,
    CL_FX_EMITTER_BFG_ORB,
    CL_FX_EMITTER_TRAP_VORTEX,
    CL_FX_EMITTER_IONRIPPER_GLOW,
} cl_fx_emitter_kind_t;

typedef enum {
    CL_FX_TELEPORT_PAD = 0,
    CL_FX_TELEPORT_PAD2,
    CL_FX_TELEPORT_PLAYER,
    CL_FX_TELEPORT_BOSS,
    CL_FX_TELEPORT_ITEM_RESPAWN,
    CL_FX_TELEPORT_LOGIN,
    CL_FX_TELEPORT_LOGOUT,
    CL_FX_TELEPORT_RESPAWN,
} cl_fx_teleport_kind_t;

typedef enum {
    CL_FX_SPECIAL_BFG_BEAM = 0,
    CL_FX_SPECIAL_STEAM,
    CL_FX_SPECIAL_CHAINFIST_SMOKE,
    CL_FX_SPECIAL_FORCEWALL,
    CL_FX_SPECIAL_HEATBEAM,
    CL_FX_SPECIAL_BARREL_VENT,
    CL_FX_SPECIAL_BERSERK_SLAM,
    CL_FX_SPECIAL_POWER_SPLASH_LINKED,
    CL_FX_SPECIAL_POWER_SPLASH_SHELL,
    CL_FX_SPECIAL_TRACKER_SHELL,
    CL_FX_SPECIAL_HOLOGRAM_SHELL,
    CL_FX_SPECIAL_FLIES,
    CL_FX_SPECIAL_WIDOW_BEAMOUT,
    CL_FX_SPECIAL_WIDOW_SPLASH,
    CL_FX_SPECIAL_NUKEBLAST,
    CL_FX_SPECIAL_MONSTER_PLASMA,
    CL_FX_SPECIAL_LAVASPLASH,
    CL_FX_SPECIAL_DEBUG_TRAIL,
    CL_FX_SPECIAL_HEATBEAM_SPARKS,
    CL_FX_SPECIAL_FLAME_STREAM,
    CL_FX_SPECIAL_ARCANE_RING,
    CL_FX_SPECIAL_GRAVITY_WELL,
    CL_FX_SPECIAL_MATERIAL_CHUNKS,
    CL_FX_SPECIAL_WEATHER_DROP,
    CL_FX_SPECIAL_ENERGY_BEAM,
} cl_fx_special_kind_t;

typedef enum {
    CL_FX_MAT_DEFAULT = 0,
    CL_FX_MAT_METAL,
    CL_FX_MAT_STONE,
    CL_FX_MAT_WOOD,
    CL_FX_MAT_DIRT,
    CL_FX_MAT_GLASS,
    CL_FX_MAT_WATER,
} cl_fx_surface_material_t;

typedef enum {
    CL_FX_MUZZLE_NONE = -1,
    CL_FX_MUZZLE_BULLET = 0,
    CL_FX_MUZZLE_SHOTGUN,
    CL_FX_MUZZLE_SUPER_SHOTGUN,
    CL_FX_MUZZLE_ROCKET,
    CL_FX_MUZZLE_GRENADE,
    CL_FX_MUZZLE_BLASTER,
    CL_FX_MUZZLE_RAIL,
    CL_FX_MUZZLE_BFG,
    CL_FX_MUZZLE_HEATBEAM,
    CL_FX_MUZZLE_DISRUPTOR,
    CL_FX_MUZZLE_FLECHETTE,
    CL_FX_MUZZLE_RIPPER,
    CL_FX_MUZZLE_PHALANX,
    CL_FX_MUZZLE_CO2_PUFF,        /* Paintball 2 non-lethal compressed CO2 gas puff */
    CL_FX_MUZZLE_SILENCED,        /* AQtion / Kingpin / SoF / Q2 muffled silenced puff */
    CL_FX_MUZZLE_FLAME,           /* Kingpin / HW Dwarf / SoF / D-Day / SiN / H2 fire jet */
    CL_FX_MUZZLE_MAGIC,           /* Hexen II / Heretic II / Daikatana / Anachronox spell cast */
    CL_FX_MUZZLE_NAILGUN,         /* Quake / QW alternating or rotating nailgun */
    CL_FX_MUZZLE_LAVA_NAIL,       /* Quake Rogue molten lava nailgun / super nailgun */
    CL_FX_MUZZLE_LIGHTNING,       /* Quake Thunderbolt / Mjolnir / Shambler / H2 Tempest arc */
    CL_FX_MUZZLE_PLASMA,          /* Quake Rogue / AD Plasma Gun / H2 Staff of Set plasma */
    CL_FX_MUZZLE_LASER,           /* Quake Hipnotic Laser Cannon / Armagon laser lance */
    CL_FX_MUZZLE_TRIPLE_SHOTGUN,  /* Arcane Dimensions Widowmaker 3-barrel shotgun */
} cl_fx_muzzle_style_t;

#define CL_FX_MUZZLE_THIRD_PERSON 0x1
#define CL_FX_MUZZLE_FIRST_PERSON 0x2
#define CL_FX_MUZZLE_TWIN         0x4
#define CL_FX_SHOT_YAW_ONLY       0x1

typedef struct {
    bool  hit;
    float fraction;
    float endpos[3];
    float normal[3];
    int   surface_material;
} cl_fx_trace_hit_t;

typedef struct {
    bool (*trace_ray)(const float start[3], const float end[3], cl_fx_trace_hit_t *out_hit);
    bool (*sample_baked_light)(const float origin[3], float out_rgb[3]);
    uint32_t (*resolve_palette_rgba)(int32_t color_index_or_direct);
    bool (*is_submerged)(const float origin[3]);
    void (*spawn_blood_decal)(const float origin[3], const float normal[3],
                              const float vel[3], r_blood_decal_style_t style,
                              uint32_t flags, float scale, const float baked_light[3]);
    void (*add_liquid_ripple)(const float origin[3], float radius, float strength);
} cl_fx_runtime_hooks_t;

/* Lifecycle & runtime hooks */
void CL_EnhancedFX_Init(void);
void CL_EnhancedFX_Shutdown(void);
void CL_EnhancedFX_Clear(void);
void CL_EnhancedFX_SetRuntimeHooks(const cl_fx_runtime_hooks_t *hooks);
void CL_EnhancedFX_Tick(int64_t client_time_msec, bool paused);

/* Per-view batch builder (also wired automatically to R_EnhancedFX_SetBatchBuilder) */
void CL_EnhancedFX_BuildViewBatch(const r_fx_view_frustum_t *view,
                                  r_fx_frame_batch_t *out_batch);

/* High-level effect emitters */
void CL_EnhancedFX_SpawnExplosion(const float origin[3],
                                  cl_fx_explosion_style_t style,
                                  float scale,
                                  const float custom_rgb[3]);

void CL_EnhancedFX_SpawnImpact(const float origin[3], const float dir[3],
                               cl_fx_impact_kind_t kind, int32_t color,
                               int count, int subtype);

void CL_EnhancedFX_SpawnLiquidSplash(const float origin[3],
                                     const float normal[3],
                                     const float incoming_dir[3],
                                     int liquid_kind, bool brown_water,
                                     float scale, bool hot_steam, bool exiting);

void CL_EnhancedFX_SpawnGlassImpact(const float origin[3], const float normal[3],
                                    float scale, bool energy_scorch,
                                    const float tint_rgb[3]);
void CL_EnhancedFX_SpawnGlassShatter(const float mins[3], const float maxs[3],
                                     const float blast_origin[3],
                                     const float tint_rgb[3]);
void CL_EnhancedFX_SpawnForcefieldImpact(const float origin[3], const float normal[3],
                                         int field_kind, float scale,
                                         bool energy_weapon);
void CL_EnhancedFX_SpawnForcefieldSurge(const float mins[3], const float maxs[3],
                                        int field_kind, bool activating);

void CL_EnhancedFX_SpawnRailTrail(const float start[3], const float end[3],
                                  bool rail2, const float team_color[3]);

void CL_EnhancedFX_UpdateEntityTrail(int entity_num,
                                     const float start[3], const float end[3],
                                     cl_fx_trail_kind_t kind, int32_t color,
                                     float trailcount_ratio,
                                     const float team_color[3]);

void CL_EnhancedFX_NoteGibEvent(int entity_num, const float origin[3], bool green);
void CL_EnhancedFX_SpawnBubbleTrail(const float start[3], const float end[3],
                                    bool fast_bubble2);
void CL_EnhancedFX_SpawnTeleporter(const float origin[3], cl_fx_teleport_kind_t kind);

cl_fx_muzzle_style_t CL_EnhancedFX_MuzzleStyleForPlayerFlash(int weapon_mz);
void CL_EnhancedFX_SpawnMuzzleFlash(int entity_num, int owner_view,
                                    const float origin[3], const float forward[3],
                                    cl_fx_muzzle_style_t style,
                                    const float tint[3], float scale, int flags);
void CL_EnhancedFX_SpawnEntityMuzzleFlash(int entity_num,
                                          const float origin[3], const float forward[3],
                                          const float local_offset[3],
                                          cl_fx_muzzle_style_t style,
                                          const float tint[3], float scale);
bool CL_EnhancedFX_TrackEntityMuzzleFlashes(int entity_num,
                                            const float entity_origin[3],
                                            const float entity_angles[3],
                                            float entity_scale,
                                            float out_last_muzzle[3]);
void CL_EnhancedFX_TrackViewMuzzleFlash(int entity_num,
                                        const float view_origin[3],
                                        const float forward[3],
                                        const float right[3],
                                        const float world_origin[3]);
void CL_EnhancedFX_UpdateBeamMuzzle(int key, const float start[3],
                                    const float end[3], int32_t palette_color,
                                    float scale, bool heatbeam, int flags);
void CL_EnhancedFX_NoteBulletShot(const float origin[3], const float forward[3],
                                  int bullets, int flags);

void CL_EnhancedFX_SpawnSpecial(const float origin[3], const float aux_vec[3],
                                cl_fx_special_kind_t kind, int32_t color,
                                int count, float magnitude, float param_f);
void CL_EnhancedFX_UpdateEntityEmitter(int entity_num, const float origin[3],
                                       cl_fx_emitter_kind_t kind,
                                       const float color[3]);
void CL_EnhancedFX_UpdateLightningBeam(int key, const float start[3],
                                       const float end[3]);
void CL_EnhancedFX_UpdateColoredLightningBeam(int key, const float start[3],
                                              const float end[3],
                                              const float rgb[3]);
void CL_EnhancedFX_UpdateEnergyBeam(int key, const float start[3],
                                    const float end[3],
                                    const float rgb[3],
                                    float half_width, bool distortion);
void CL_EnhancedFX_SpawnBoxShell(const float origin[3], const float mins[3],
                                 const float maxs[3], const float angles[3],
                                 cl_fx_special_kind_t kind);

/* Static-world re-traced combat impact decals (skipping monsters/doors/sky) */
void CL_EnhancedFX_StampImpactDecal(const float pos[3], const float dir[3],
                                    r_impact_decal_kind_t kind,
                                    const float *glow_rgb);
void CL_EnhancedFX_StampExplosionDecal(const float pos[3],
                                       r_impact_decal_kind_t kind,
                                       const float *glow_rgb);
void CL_EnhancedFX_StampRailDecal(const float start[3], const float end[3],
                                  const float *glow_rgb);

/* Pure unit-test helpers */
void CL_EnhancedFX_RadixSortTest(uint32_t *keys, uint32_t *vals, uint32_t count);

#ifdef __cplusplus
}
#endif

#endif /* CLIENT_ENHANCED_EFFECTS_H */
