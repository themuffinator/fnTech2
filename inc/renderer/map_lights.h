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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

/*
 * REND-11: Zero-tweak automatic map-light extraction, Sun/sky inference,
 * parallel BSP sky-exposure masking, and automatic indirect GI bounce grid.
 */

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"
#include "refresh/refresh.h"
#include "renderer/hw_caps.h"
#include "renderer/presentation_fx.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    R_LIGHTING_CLASSIC   = 0,
    R_LIGHTING_HYBRID    = 1,
    R_LIGHTING_REALTIME  = 2,
    R_LIGHTING_RT_HYBRID = 3,
    R_LIGHTING_RT_FULL   = 4,
} r_lighting_mode_t;

static inline bool R_LightingMode_IsRaytraced(r_lighting_mode_t mode)
{
    return mode == R_LIGHTING_RT_HYBRID || mode == R_LIGHTING_RT_FULL;
}

typedef enum {
    R_SUN_SRC_NONE             = 0,
    R_SUN_SRC_MANUAL           = 1,
    R_SUN_SRC_SIDECAR          = 2,
    R_SUN_SRC_WORLDSPAWN       = 3,
    R_SUN_SRC_SKYBOX           = 4,
    R_SUN_SRC_OUTDOOR_FALLBACK = 5,
    R_SUN_SRC_BAKED_LM         = 6,
    R_SUN_SRC_SKY3D            = 7,
} r_sun_source_t;

typedef enum {
    R_MAPLIGHT_SIDECAR  = 0,
    R_MAPLIGHT_ENTITY   = 1,
    R_MAPLIGHT_EMISSIVE = 2,
} r_map_light_source_t;

#define R_MAP_LIGHTS_MAX_EXTRACTED 1024u

#define R_GI_GRID_X 16u
#define R_GI_GRID_Y 16u
#define R_GI_GRID_Z 8u
#define R_GI_GRID_CELLS (R_GI_GRID_X * R_GI_GRID_Y * R_GI_GRID_Z)

typedef struct {
    vec3_t               origin;
    vec3_t               color;
    float                radius;
    float                intensity;
    bool                 is_spot;
    vec3_t               direction;
    float                cone_cos;
    bool                 is_hemisphere;
    uint8_t              lightstyle;
    bool                 start_off;
    bool                 cast_shadow;
    r_map_light_source_t source;
    uint32_t             stable_id;
    float                area;
    int                  leaf_cluster;
    uint8_t              cookie_index;
    float                cookie_rotation;
} r_map_light_t;

typedef struct {
    bool     valid;
    vec3_t   mins;
    vec3_t   maxs;
    vec3_t   inv_size;
    float    base_cells[R_GI_GRID_CELLS][4];    /* rgb = static bounce, a = sky weight */
    float    dynamic_cells[R_GI_GRID_CELLS][4]; /* rgb = static + 1-bounce dynamic, a = sky weight */
    uint32_t generation;
} r_gi_grid_t;

typedef struct {
    r_lighting_mode_t mode;
    bool              sun_active;
    r_sun_source_t    sun_source;
    vec3_t            sun_dir;       /* unit vector from sun toward ground (z < 0) */
    vec3_t            sun_color;
    float             sun_intensity;
    vec3_t            sky_ambient;
    float             sun_shadow_floor; /* natural baked shadowed/sunlit ratio [0.25..0.75] */
    float             sun_ref_luma;     /* reference sunlit sky-exposed lightmap luma [0.25..1.50] */
    int               gi_mode;       /* 0 = off, 1 = static bounce, 2 = static + dynamic 1-bounce */
    float             gi_strength;
    float             direct_scale;
    int               ssao_mode;     /* 0 = off, 1 = fast SSAO, 2 = GTAO */
    float             ssao_strength;
    float             ssao_radius;
    uint32_t          entity_light_count;
    uint32_t          emissive_light_count;
    uint32_t          sidecar_light_count;
    uint32_t          injected_light_count;
    uint32_t          sky_face_count;
    bool              has_sky;
    float             build_ms;
} r_map_lighting_info_t;

typedef struct {
    bool     has_sun;
    bool     has_sun_dir;
    bool     has_sun_color;
    vec3_t   sun_dir;
    vec3_t   sun_color;
    float    sun_intensity;
    vec3_t   sky_ambient;
    float    minlight;
    char     sky_name[MAX_QPATH];
} r_worldspawn_sun_t;

/* Cvar registration & lighting-mode parsing */
void R_MapLights_RegisterCvars(void);
r_lighting_mode_t R_LightingMode_Parse(const char *str);
const char *R_LightingMode_Name(r_lighting_mode_t mode);
const char *R_SunSource_Name(r_sun_source_t src);
r_lighting_mode_t R_MapLights_GetMode(void);
int R_MapLights_GetGiMode(void);
int R_MapLights_GetSsaoMode(void);

/* Pure testable parsing & analysis helpers */
uint32_t R_MapLights_ParseEntityString(const char *entitystring,
                                       bool is_q1_profile,
                                       r_map_light_t *out_lights,
                                       uint32_t max_lights,
                                       r_worldspawn_sun_t *out_sun);

uint32_t R_MapLights_ExtractEmissiveSurfaces(const bsp_t *bsp,
                                             r_map_light_t *out_lights,
                                             uint32_t max_lights);

bool R_MapLights_AnalyzeSkyboxFaces(const uint8_t *const face_rgba[6],
                                    const int face_w[6],
                                    const int face_h[6],
                                    vec3_t out_sun_dir,
                                    vec3_t out_sun_color,
                                    vec3_t out_sky_ambient);

bool R_MapLights_AnalyzeBakedSun(const bsp_t *bsp,
                                 const uint8_t *face_sky_exposure,
                                 int face_sky_count,
                                 vec3_t out_sun_dir,
                                 vec3_t out_sun_color,
                                 vec3_t out_sky_ambient,
                                 float *out_shadow_floor,
                                 float *out_ref_luma);

/* Thread-safe iterative BSP ray-to-sky test (Q1 & Q2 compatible) */
bool R_MapLights_RayHitsSky(const bsp_t *bsp,
                            const vec3_t start,
                            const vec3_t dir,
                            float max_dist);

/* Map registration lifecycle (parallelized via PERF-12 Jobs_ParallelFor) */
void R_MapLights_Init(void);
void R_MapLights_Shutdown(void);
void R_MapLights_BuildForBsp(const bsp_t *bsp, const char *map_name);
void R_MapLights_OnSkyChanged(const char *sky_name);

/* Sky-exposure queries (per-face & adaptive per-point/luxel) */
uint32_t R_MapLights_GetSkyDataGeneration(void);
float R_MapLights_GetFaceSkyExposure(int face_index);
bool  R_MapLights_IsFaceSkyMixed(int face_index);
float R_MapLights_EvalPointSkyExposure(const bsp_t *bsp,
                                       const vec3_t point,
                                       const vec3_t normal);
bool  R_MapLights_BuildFaceLuxelSky(const bsp_t *bsp,
                                    int face_index,
                                    const mface_t *surf,
                                    uint8_t *out_sky,
                                    int width,
                                    int height);

/* Per-frame lighting state, deduplicated dlight gathering, and GI updates */
void R_MapLights_ResolveFrameState(const bsp_t *bsp,
                                   const vec3_t manual_sun_dir,
                                   bool manual_sun_enabled,
                                   r_map_lighting_info_t *out_info);

int R_MapLights_GatherFrameLights(const bsp_t *bsp,
                                  const refdef_t *fd,
                                  bool include_sidecar,
                                  bool include_surface_proxies,
                                  dlight_t *out_dlights,
                                  int max_dlights);

void R_MapLights_UpdateDynamicGi(const dlight_t *dlights, int num_dlights);
void R_MapLights_UpdateDynamicGiEx(const bsp_t *bsp,
                                   const dlight_t *dlights,
                                   int num_dlights,
                                   r_render_tier_t active_tier);

const r_gi_grid_t *R_MapLights_GetGiGrid(void);
const r_map_lighting_info_t *R_MapLights_GetLastInfo(void);
const r_map_light_t *R_MapLights_GetExtractedLights(uint32_t *out_count);

/* Sample the 3D irradiance grid on CPU (used for entities & unit tests) */
void R_MapLights_SampleGiGridCpu(const r_gi_grid_t *grid,
                                 const vec3_t pos,
                                 vec3_t out_rgb,
                                 float *out_sky);

#ifdef __cplusplus
}
#endif
