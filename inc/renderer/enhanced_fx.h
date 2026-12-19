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

#ifndef RENDERER_ENHANCED_FX_H
#define RENDERER_ENHANCED_FX_H

#include "shared/shared.h"
#include "refresh/refresh.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * REND-22: Unified tiered Enhanced Effects frontend shared 1:1 across OpenGL
 * and Vulkan and all 22 registered id Tech 2 game profiles.
 *
 * Mirrors Enhanced Liquids (`r_liquid_quality` in inc/renderer/liquids.h) via
 * one primary tiered quality cvar `r_effects_quality` (0..4):
 *   0 = Classic : Strict bypass (0 B VRAM), byte-exact retail particles,
 *                 explosions, sprites, and beams.
 *   1 = Low     : GPU-instanced premultiplied VFX (8x8 color+normal atlas,
 *                 4x4 gore atlas), soft depth fade, blackbody fire-to-smoke
 *                 flipbooks, BSE surface-flattening explosions, 3D weapon &
 *                 monster muzzle flashes, analytic railgun beam/spiral,
 *                 volumetric BFG/Phalanx orbs, continuous projectile trails,
 *                 liquid penetration splashes, baked-light cache + flat dlight
 *                 tint, basic wet-blood spatters (if r_effects_gore 1).
 *                 Zero distortion snapshot copy; zero physics ray traces.
 *   2 = Medium  : Low + normal-mapped clustered dynamic lights, wall/floor
 *                 physics bounces, hitscan tracers, live PBR wet-blood wall
 *                 drips & oozing floor pools + ceiling drippers, screen-space
 *                 depth-validated refractive distortion (0-cost skip when
 *                 empty), Linear HDR MRT bloom emission, and 2D wave-equation
 *                 liquid ripple coupling.
 *   3 = High    : Medium + full 1.0x density, directional Mie/SSS scatter on
 *                 smoke/fire/blood, chromatic dispersion on distortion crests,
 *                 IBL/probe grazing Fresnel reflections on wet blood, REND-12
 *                 3D volumetric froxel integration, and full BFG/Ion Ripper
 *                 electric corona & twin-filament arcs.
 *   4 = Ultra   : High + REND-11 shadowmap/Sun CSM occlusion on smoke & blood,
 *                 REND-15 dynamic GI injection from major blasts, persistent
 *                 blast heat-haze columns & curl-noise smoke, 2048px PBR blood
 *                 atlases (1024px on Win32) + REND-14 SSR + REND-16 outdoor
 *                 rain dilution, PERF-12 parallel worker sim/cull/sort, and
 *                 REND-19 TAA jitter stability.
 *
 * Orthogonal user toggles kept independent:
 *   - `r_effects_gore` (0/1, default 1)
 *   - `r_effects_gore_lifetime` (5..600 s, default 60)
 *   - `r_decals` / `r_decal_max` / `r_decal_time`
 *   - `r_team_weapon_colors` (0/1, default 0)
 *
 * Non-archived Q2REX compatibility bridges:
 *   - `r_enhanced_effects`, `r_enhanced_effects_gore`,
 *     `r_enhanced_effects_gore_lifetime`, `r_enhanced_effects_softness`,
 *     `r_enhanced_effects_lighting`, `r_enhanced_effects_physics`,
 *     `r_enhanced_effects_density`
 */

typedef enum {
    R_FX_QUALITY_CLASSIC = 0,
    R_FX_QUALITY_LOW     = 1,
    R_FX_QUALITY_MEDIUM  = 2,
    R_FX_QUALITY_HIGH    = 3,
    R_FX_QUALITY_ULTRA   = 4,
} r_effects_quality_t;

#define R_FX_QUALITY_MIN             0
#define R_FX_QUALITY_MAX             4
#define R_FX_QUALITY_DEFAULT         R_FX_QUALITY_MEDIUM

#define R_FX_MAX_GPU_INSTANCES       16384u
#define R_FX_MAX_GPU_DISTORT         2048u
#define R_FX_MAX_BLOOD_VERTICES      32768u
#define R_FX_MAX_BLOOD_INDICES       65536u
#define R_FX_MAX_GPU_DLIGHTS_TIER1   16u
#define R_FX_ATLAS_GRID_DIM          8u
#define R_FX_GORE_GRID_DIM           4u
#define R_FX_BLOOD_GRID_DIM          4u
#define R_FX_DECAL_GRID_DIM          4u

/* Primitive expansion modes encoded in bits 0..3 of packedMeta. */
#define R_FX_MODE_BILLBOARD          0u
#define R_FX_MODE_VELOCITY_STRETCH   1u
#define R_FX_MODE_SURFACE_RING       2u
#define R_FX_MODE_RIBBON_SEGMENT     3u
#define R_FX_MODE_AXIS_CARD          4u

/* Shading flags encoded in bits 20..31 (+ bits 18..19) of packedMeta. */
#define R_FX_FLAG_LIT                (1u << 0u)
#define R_FX_FLAG_FIRE_RAMP          (1u << 1u)
#define R_FX_FLAG_DISSOLVE           (1u << 2u)
#define R_FX_FLAG_SOFT_DEPTH         (1u << 3u)
#define R_FX_FLAG_PROCEDURAL_SPARK   (1u << 4u)
#define R_FX_FLAG_PROCEDURAL_RING    (1u << 5u)
#define R_FX_FLAG_RIBBON_SCROLL      (1u << 6u)
#define R_FX_FLAG_NO_NEAR_FADE       (1u << 7u)
#define R_FX_FLAG_DARK_VOID          (1u << 8u)
#define R_FX_FLAG_FLIPBOOK           (1u << 9u)
#define R_FX_FLAG_PROCEDURAL_BEAM    (1u << 10u)
#define R_FX_FLAG_PLASMA_ORB         (1u << 11u)
#define R_FX_FLAG_VIEW_MODEL         (1u << 12u)
#define R_FX_FLAG_WET_BLOOD          (1u << 13u)

/* Main 8x8 VFX atlas tile indices (0..63) */
#define R_FX_TILE_SMOKE_BASE         0u   /* 0..15: 4x4 volumetric smoke flipbook */
#define R_FX_TILE_FIRE_BASE          16u  /* 16..31: 4x4 channel-packed fireball flipbook */
#define R_FX_TILE_MIST_BASE          32u  /* 32..35: blood/slime/water mist & droplets */
#define R_FX_TILE_GLOW               36u  /* 36: smooth radial glow / halo */
#define R_FX_TILE_SPARK              37u  /* 37: anisotropic spark streak */
#define R_FX_TILE_RING               38u  /* 38: shockwave blast ring */
#define R_FX_TILE_BUBBLE             39u  /* 39: specular underwater bubble */
#define R_FX_TILE_DEBRIS_BASE        40u  /* 40..43: angular rock/metal debris */
#define R_FX_TILE_RIBBON_SMOKE       44u  /* 44: tileable smoke ribbon strip */
#define R_FX_TILE_RIBBON_ENERGY      45u  /* 45: tileable plasma/energy strip */
#define R_FX_TILE_RIBBON_ARC         46u  /* 46: tileable electric arc strip */
#define R_FX_TILE_STEAM              47u  /* 47: directional steam/vapor wisp */
#define R_FX_TILE_FLASH_STAR         48u  /* 48: organic muzzle crown down-the-barrel */
#define R_FX_TILE_FLAME_JET          49u  /* 49: muzzle flame jet, barrel at u=0 */
#define R_FX_TILE_PLASMA_CORE_BASE   50u  /* 50..53: 4-frame spherical plasma orb */
#define R_FX_TILE_ELECTRIC_CORONA_BASE 54u/* 54..57: 4-frame electric arc corona */
#define R_FX_TILE_ENERGY_SHELL       58u  /* 58: spherical Fresnel containment rim */
#define R_FX_TILE_ELECTRIC_NODE      59u  /* 59: jagged electric discharge star */
#define R_FX_TILE_FLASH_STAR_B       60u  /* 60: second organic muzzle crown */
#define R_FX_TILE_FLAME_JET_B        61u  /* 61: wide forked muzzle flame plume */
#define R_FX_TILE_MUZZLE_PLASMA      62u  /* 62: swirling energy muzzle corona */
#define R_FX_TILE_MUZZLE_ARC         63u  /* 63: directional energy muzzle lance */

/* Dedicated 4x4 gore FX atlas tile indices (0..15, selected by R_FX_FLAG_WET_BLOOD) */
#define R_FX_GORE_TILE_MIST_BASE     0u   /* 0..3: volumetric blood mist & underwater plumes */
#define R_FX_GORE_TILE_SPLASH_BASE   4u   /* 4..7: ragged liquid splash bursts & globules */
#define R_FX_GORE_TILE_RIBBON_BASE   8u   /* 8..9: seamless arterial liquid ribbon strips */
#define R_FX_GORE_TILE_MEAT_BASE     10u  /* 10..12: wet organic torn flesh & muscle chunks */
#define R_FX_GORE_TILE_BONE_BASE     13u  /* 13..14: fractured ivory bone splinters */
#define R_FX_GORE_TILE_JET           15u  /* 15: velocity-stretched teardrop liquid jet */

/* Distortion primitive modes & flags */
#define R_FX_DISTORT_MODE_RIBBON         0u
#define R_FX_DISTORT_MODE_RING_BILLBOARD 1u
#define R_FX_DISTORT_MODE_SURFACE_RING   2u

#define R_FX_DISTORT_FLAG_SOFT_DEPTH     (1u << 0u)
#define R_FX_DISTORT_FLAG_CHROMATIC      (1u << 1u)
#define R_FX_DISTORT_FLAG_NO_NEAR_FADE   (1u << 2u)
#define R_FX_DISTORT_FLAG_DOUBLE_RING    (1u << 3u)

/* PBR wet-blood decal styles & flags */
typedef enum {
    R_BLOOD_DECAL_BURST   = 0, /* arterial impact spatter burst */
    R_BLOOD_DECAL_STREAK  = 1, /* directional velocity-aligned spray streak */
    R_BLOOD_DECAL_DRIP    = 2, /* gravity-aligned creeping wall rivulet */
    R_BLOOD_DECAL_POOL    = 3, /* expanding floor blood puddle */
    R_BLOOD_DECAL_DROPLET = 4, /* crisp droplet cluster */
    R_BLOOD_DECAL_SKID    = 5, /* directional velocity-aligned gib-skid smear */
    R_BLOOD_DECAL_STYLE_COUNT = 6,
} r_blood_decal_style_t;

#define R_BLOOD_FLAG_GREEN           (1u << 4u)
#define R_BLOOD_FLAG_OUTDOOR         (1u << 5u) /* sky-exposed face (rain dilution) */
#define R_BLOOD_FLAG_PAINT           (1u << 6u) /* Paintball 2 paint splatter override */

/* Atlas texture slot identifiers */
typedef enum {
    R_FX_ATLAS_MAIN_COLOR  = 0,
    R_FX_ATLAS_MAIN_NORMAL = 1,
    R_FX_ATLAS_GORE_COLOR  = 2,
    R_FX_ATLAS_GORE_NORMAL = 3,
    R_FX_ATLAS_BLOOD_COLOR = 4,
    R_FX_ATLAS_BLOOD_NORMAL= 5,
    R_FX_ATLAS_DECAL_COLOR = 6,
    R_FX_ATLAS_COUNT       = 7,
} r_fx_atlas_kind_t;

/* Packed GPU instance & vertex records (identical layout across OpenGL & Vulkan) */
typedef struct {
    float p0_s0[4];        /* xyz: pos/start, w: halfSize / length */
    float p1_s1[4];        /* xyz: vel/normal/end/axis, w: stretch/endW/halfW */
    float color0[4];       /* rgb: baked ambient * tint, a: alpha0 */
    float emissive_fade[4];/* rgb: additive radiance, a: flipBlend / alpha1 */
    float meta[4];         /* x: roll/u0, y: invSoftness/u1, z: age[0..1], w: packedMeta bits */
} r_gpu_fx_instance_t;

typedef struct {
    float p0_s0[4];        /* xyz: start/center, w: start half-width / radius */
    float p1_s1[4];        /* xyz: end/normal, w: end half-width */
    float params[4];       /* x: strength, y: age[0..1], z: u0/roll, w: u1/inv_softness */
    float tint_meta[4];    /* rgb: ionized sheen tint, w: packed meta bits */
} r_gpu_fx_distort_instance_t;

/*
 * Compact 36-byte retained PBR Wet-Blood Decal vertex (55% smaller than 80 B;
 * 5 vertex attributes fitting GL VERT_ATTR_COUNT == 5 and Vulkan 1.0 mandatory
 * vertex formats with zero floatBitsToUint denormal risk).
 *
 * Geometry is written ONCE into a retained FIFO vertex arena on decal spawn or
 * re-wetting; per-frame rendering streams only culled uint16_t triangle indices
 * while the GPU vertex shader evaluates age, lifetime fade, and fluid expansion.
 */
typedef struct {
    float    pos_spawn[4];    /* loc 0: R32G32B32A32_SFLOAT — xyz=world pos, w=spawn_time (sec) */
    uint16_t uv_life_meta[4]; /* loc 1: R16G16B16A16_UNORM  — xy=atlas UV, z=life/600, w=style|flags|(seed<<8) */
    int8_t   normal_sign[4];  /* loc 2: R8G8B8A8_SNORM      — xyz=face normal, w=bitangent sign (+127/-127) */
    int8_t   tangent_wet[4];  /* loc 3: R8G8B8A8_SNORM      — xyz=face +U tangent, w=re-wet boost (0..127) */
    uint8_t  light_alpha[4];  /* loc 4: R8G8B8A8_UNORM      — rgb=baked_light*0.5 (or paint*0.5), a=decal alpha */
} r_blood_decal_vertex_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(r_gpu_fx_instance_t) == 80, "r_gpu_fx_instance_t must be 80 bytes");
_Static_assert(sizeof(r_gpu_fx_distort_instance_t) == 64, "r_gpu_fx_distort_instance_t must be 64 bytes");
_Static_assert(sizeof(r_blood_decal_vertex_t) == 36, "r_blood_decal_vertex_t must be 36 bytes");
#endif

typedef struct {
    int      quality;                  /* 0..4 (Classic..Ultra) */
    bool     enabled;                  /* quality > 0 */
    bool     gore_enabled;             /* enabled && r_effects_gore */
    float    gore_lifetime;            /* [5..600] sec */
    bool     team_weapon_colors;       /* r_team_weapon_colors */
    bool     physics_enabled;          /* quality >= Medium */
    bool     lighting_enabled;         /* quality >= Low */
    int      lighting_tier;            /* 0=flat, 1=wrap, 2=wrap+rim/SSS, 3=shadow+GI */
    bool     distortion_enabled;       /* quality >= Medium */
    bool     distortion_chromatic;     /* quality >= High */
    bool     bloom_mrt_enabled;        /* quality >= Medium */
    bool     volumetric_fog_enabled;   /* quality >= High */
    bool     shadow_occlusion_enabled; /* quality >= Ultra */
    bool     dynamic_gi_enabled;       /* quality >= Ultra */
    bool     ibl_blood_enabled;        /* quality >= High */
    bool     rain_dilution_enabled;    /* quality >= Ultra */
    bool     parallel_sim_enabled;     /* quality >= Ultra */
    float    softness_scale;           /* [0..2], default 1.0 */
    float    density_scale;            /* [0.2..2.0] */
    uint32_t max_particles;
    uint32_t max_ribbons;
    uint32_t max_distort_instances;
    uint32_t max_traces_per_tick;
    uint32_t max_blood_decals;
    uint32_t max_blood_decals_per_tick;
    int      fx_atlas_dim;
    int      gore_atlas_dim;
    int      blood_atlas_dim;
    int      decal_atlas_dim;
} r_effects_config_t;

typedef struct {
    vec3_t origin;
    vec3_t forward;
    vec3_t right;
    vec3_t up;
    float  tan_half_fov_x;
    float  tan_half_fov_y;
    float  near_z;
    float  far_z;
    float  viewport_height;
    float  time_seconds;
    int    view_index;
    bool   is_mirror_subview;
} r_fx_view_frustum_t;

typedef struct {
    const r_gpu_fx_instance_t         *fx_instances;
    uint32_t                           fx_count;
    const r_gpu_fx_distort_instance_t *distort_instances;
    uint32_t                           distort_count;
    const r_blood_decal_vertex_t      *blood_verts;
    uint32_t                           blood_vert_count;    /* Retained arena vertex count */
    uint32_t                           blood_vert_revision; /* Monotonic revision (0 upload when unchanged) */
    const uint16_t                    *blood_indices;       /* Culled oldest-to-newest triangle fan indices */
    uint32_t                           blood_index_count;
    float                              viewmodel_fov_x;
    float                              viewmodel_fov_y;
    bool                               has_viewmodel_fov;
    bool                               has_lit_fx;
} r_fx_frame_batch_t;

typedef struct {
    int      quality;
    uint32_t active_particles;
    uint32_t active_ribbons;
    uint32_t active_blood_decals;
    uint32_t submitted_fx_instances;
    uint32_t submitted_distort_instances;
    uint32_t submitted_blood_verts;
    uint32_t last_traces_used;
    uint64_t atlas_ram_bytes;
    uint64_t atlas_vram_bytes;
    float    gpu_fx_ms;
    float    gpu_distort_ms;
    float    gpu_blood_ms;
} r_fx_telemetry_t;

/* Callback registered by client sim so both GL and VK pull per-view batches cleanly */
typedef void (*r_fx_build_batch_fn_t)(const r_fx_view_frustum_t *view,
                                      r_fx_frame_batch_t *out_batch);
typedef void (*r_fx_state_changed_fn_t)(int old_val, int new_val);
typedef void (*r_fx_clear_fn_t)(void);

/* Bit packing helpers matching GLSL floatBitsToUint */
static inline float R_EnhancedFX_PackMeta(uint32_t mode, uint32_t tile0,
                                          uint32_t tile1, uint32_t flags)
{
    uint32_t bits = (mode & 0xFu) |
                    ((tile0 & 0xFFu) << 4u) |
                    ((tile1 & 0x3Fu) << 12u) |
                    (((flags >> 12u) & 0x3u) << 18u) |
                    ((flags & 0xFFFu) << 20u);
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

static inline float R_FxDistortion_PackMeta(uint32_t mode, float a0,
                                            float a1, uint32_t flags)
{
    uint32_t b0 = (uint32_t)Q_clip((int)(a0 * 255.0f + 0.5f), 0, 255);
    uint32_t b1 = (uint32_t)Q_clip((int)(a1 * 255.0f + 0.5f), 0, 255);
    uint32_t bits = (mode & 0xFu) |
                    (b0 << 4u) |
                    (b1 << 12u) |
                    ((flags & 0xFFFu) << 20u);
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

static inline uint16_t R_BloodDecals_PackMeta16(uint32_t style, uint32_t flags,
                                                uint32_t seed_byte)
{
    return (uint16_t)((style & 0xFu) |
                      (flags & 0xF0u) |
                      ((seed_byte & 0xFFu) << 8u));
}

static inline float R_BloodDecals_PackMeta(uint32_t style, uint32_t flags,
                                           uint32_t seed_byte, uint32_t alpha_byte)
{
    /* Set bits 24..31 to 0x3F so IEEE-754 exponent is 0x7E or 0x7F (always a normal
     * finite float in [0.5, 2.0)), preventing vertex-fetch FTZ/denormal corruption. */
    uint32_t bits = 0x3F000000u |
                    (style & 0xFu) |
                    (flags & 0xF0u) |
                    ((seed_byte & 0xFFu) << 8u) |
                    ((alpha_byte & 0xFFu) << 16u);
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

/* Lifecycle & cvar contract */
void R_EnhancedFX_Init(void);
void R_EnhancedFX_Shutdown(void);
void R_EnhancedFX_ResetMap(void);

/* Single-cvar quality & feature queries */
int  R_EnhancedFX_GetQuality(void);
bool R_EnhancedFX_IsEnabled(void);
bool R_EnhancedFX_GoreEnabled(void);
float R_EnhancedFX_GoreLifetime(void);
bool R_EnhancedFX_TeamWeaponColors(void);
void R_EnhancedFX_BuildQualityConfig(int quality,
                                     bool gore_enabled,
                                     float gore_lifetime,
                                     bool team_weapon_colors,
                                     bool is_32bit,
                                     r_effects_config_t *out);
void R_EnhancedFX_GetConfig(r_effects_config_t *out);
uint32_t R_EnhancedFX_ConfigStamp(void);

/* Client simulation <-> Renderer bridge */
void R_EnhancedFX_SetBatchBuilder(r_fx_build_batch_fn_t fn);
void R_EnhancedFX_SetQualityChangedCallback(r_fx_state_changed_fn_t fn);
void R_EnhancedFX_SetGoreChangedCallback(r_fx_state_changed_fn_t fn);
void R_EnhancedFX_SetClearCallback(r_fx_clear_fn_t fn);
void R_EnhancedFX_BuildViewBatch(const refdef_t *fd,
                                 float z_near, float z_far,
                                 int view_index, bool is_mirror_subview,
                                 r_fx_frame_batch_t *out_batch);

/* Viewmodel live projection hook (honoring r_gunfov / cl_gun_* / hand) */
void R_EnhancedFX_SetViewModelFov(float fov_x, float fov_y);
bool R_EnhancedFX_GetViewModelFov(float *out_fov_x, float *out_fov_y);

/* Telemetry & asset residency reporting */
void R_EnhancedFX_UpdateSimStats(uint32_t active_particles,
                                 uint32_t active_ribbons,
                                 uint32_t active_blood_decals,
                                 uint32_t last_traces_used);
void R_EnhancedFX_UpdateRenderStats(uint32_t fx_instances,
                                    uint32_t distort_instances,
                                    uint32_t blood_verts,
                                    float gpu_fx_ms,
                                    float gpu_distort_ms,
                                    float gpu_blood_ms);
void R_EnhancedFX_UpdatePassStat(int pass_kind, uint32_t count, float ms);
void R_EnhancedFX_ReportAtlasVram(uint64_t vram_bytes);
void R_EnhancedFX_GetTelemetry(r_fx_telemetry_t *out);
size_t R_EnhancedFX_FormatTelemetryJson(char *buf, size_t buf_size);

/*
 * Engine-only procedural atlas synthesis + fs_cachepath caching + mod overrides
 * (src/renderer/enhanced_fx_atlas.c).
 *
 * Returns a cached RGBA8 buffer owned by the atlas module; caller must NOT free.
 * Returns NULL when quality == 0 (or allocation failure) so 0 B are allocated
 * in Classic mode. Call R_EnhancedFX_Atlas_Invalidate() on gamedir/mod change.
 */
const byte *R_EnhancedFX_Atlas_Acquire(r_fx_atlas_kind_t kind,
                                       int requested_dim,
                                       int *out_width,
                                       int *out_height,
                                       uint32_t *out_generation);
uint32_t R_EnhancedFX_Atlas_PeekGeneration(r_fx_atlas_kind_t kind, int requested_dim);
void R_EnhancedFX_Atlas_ReleaseCpuPixels(void);
void R_EnhancedFX_Atlas_Invalidate(void);
void R_EnhancedFX_Atlas_Shutdown(void);
uint64_t R_EnhancedFX_Atlas_GetRamBytes(void);

/* Pure deterministic tile/atlas generators (unit-testable directly) */
void R_EnhancedFX_GenerateMainAtlasRGBA(int dim, byte *color_out, byte *normal_out);
void R_EnhancedFX_GenerateGoreAtlasRGBA(int dim, byte *color_out, byte *normal_out);
void R_EnhancedFX_GenerateBloodAtlasRGBA(int dim, byte *color_out, byte *normal_out);
void R_EnhancedFX_GenerateImpactDecalAtlasRGBA(int dim, byte *color_out);

#ifdef __cplusplus
}
#endif

#endif /* RENDERER_ENHANCED_FX_H */
