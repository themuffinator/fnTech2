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

#ifndef RENDERER_LIQUIDS_H
#define RENDERER_LIQUIDS_H

#include "shared/shared.h"
#include "common/bsp.h"
#include "refresh/refresh.h"
#include "renderer/presentation_fx.h"

/*
 * Unified Quake Champions-grade liquid rendering frontend shared 1:1 by
 * OpenGL and Vulkan across all 22 id Tech 2 game profiles.
 *
 * Driven by a single tiered preset cvar: `r_liquid_quality` (0..4):
 *   0 = Classic : Vanilla SURF_WARP sinusoidal warp, flat mesh, zero extra passes.
 *   1 = Low     : Safe liquid lightmaps, depth-validated mip-0 refraction,
 *                 2-octave normal-map waves, Beer-Lambert absorption, physical
 *                 Fresnel (F0=0.02) + sky/probe IBL, softZ edge feathering,
 *                 volcanic lava crust/glow.
 *   2 = Medium  : 4-octave rotated wave normals + distance fade, 5-mip blurred
 *                 depth-corrected refraction, GGX direct sun/dlight specular
 *                 glints, cellular shoreline foam, dual-phase Vlachos lava +
 *                 out_bloom MRT + shoreline glow, glowing acid subsurface mud,
 *                 domain-warped world caustics, smooth underwater FX.
 *   3 = High    : Medium + shoreline-pinned 3D vertex waves, 4-cell animated
 *                 foam with foam normals, hybrid planar + SSR + IBL reflections,
 *                 128x128 2D damped wave-equation interactive ripples.
 *   4 = Ultra   : High + 256x256 wave-equation ripples with ambient flowing
 *                 splashes, deferred screen-space underwater caustics (hitting
 *                 world brushes, bmodels, and models before refraction),
 *                 2-layer parallax acid mud caustics, full HDR bloom & reflections.
 *
 * Orthogonal user toggles kept independent:
 *   - `r_liquid_lightmaps` (live toggle for baked lighting on lightmapped BSPs)
 *   - `gl_waterwarp` / `vk_waterwarp` (and Q2REX `r_underwater_*` / `r_skipUnderWaterFX`)
 */

typedef enum {
    R_LIQUID_QUALITY_CLASSIC = 0,
    R_LIQUID_QUALITY_LOW     = 1,
    R_LIQUID_QUALITY_MEDIUM  = 2,
    R_LIQUID_QUALITY_HIGH    = 3,
    R_LIQUID_QUALITY_ULTRA   = 4,
} r_liquid_quality_t;

#define R_LIQUID_QUALITY_MIN             0
#define R_LIQUID_QUALITY_MAX             4
#define R_LIQUID_QUALITY_DEFAULT         R_LIQUID_QUALITY_MEDIUM

#define R_LIQUIDS_BASE_AMPLITUDE_WORLD   3.6f
#define R_LIQUIDS_MAX_SCREEN_OFFSET      0.036f
#define R_LIQUIDS_BASE_WAVE_HEIGHT_WORLD 1.85f
#define R_LIQUIDS_DEFAULT_STRENGTH       1.0f
#define R_LIQUIDS_DEFAULT_SCALE          0.055f
#define R_LIQUIDS_DEFAULT_SPEED          1.0f
#define R_LIQUIDS_DEFAULT_DISPERSION     0.035f
#define R_LIQUIDS_DEFAULT_ABSORPTION     1.0f
#define R_LIQUIDS_DEFAULT_FRESNEL        1.0f
#define R_LIQUIDS_DEFAULT_FOAM           0.85f
#define R_LIQUIDS_DEFAULT_FLOW           1.0f
#define R_LIQUIDS_DEFAULT_WAVES          1.0f

#define R_LIQUIDS_DEFAULT_UW_STRIPS      240
#define R_LIQUIDS_DEFAULT_UW_MAGNITUDE   6.0f
#define R_LIQUIDS_DEFAULT_UW_SPEED       80.0f
#define R_LIQUIDS_DEFAULT_UW_SPREAD      3

/* Renderer-synthesized procedural liquid texture atlas (4 layers, 256x256 RGBA8) */
#define R_LIQUID_ATLAS_DIM               256
#define R_LIQUID_ATLAS_LAYERS            4
#define R_LIQUID_ATLAS_WAVE_NORMAL       0
#define R_LIQUID_ATLAS_FOAM              1
#define R_LIQUID_ATLAS_CAUSTIC           2
#define R_LIQUID_ATLAS_LAVA_CRUST        3

/* 5-mip scene refraction pyramid (mip 0..4) */
#define R_LIQUID_REFRACT_MIP_LEVELS      5

/* 2D damped wave-equation interactive ripple heightfield */
#define R_LIQUID_RIPPLE_DIM_HIGH         128
#define R_LIQUID_RIPPLE_DIM_ULTRA        256
#define R_LIQUID_RIPPLE_MAX_DIM          256
#define R_LIQUID_RIPPLE_WORLD_HIGH       512.0f
#define R_LIQUID_RIPPLE_WORLD_ULTRA      640.0f

/* Visible liquid volume boxes tracked per-frame for deferred caustics & ripples */
#define R_LIQUID_MAX_VOLUMES             8

/* BSP-clipped volumetric lava heat haze column map (64x64 RGBA8) */
#define R_LIQUID_MAX_LAVA_VOLUMES        64
#define R_LIQUID_HAZE_GRID_DIM           64
#define R_LIQUID_HAZE_MAX_HEIGHT         176.0f

typedef struct {
    int   quality;                /* 0..4 (Classic..Ultra) */
    bool  refraction_enabled;
    int   refract_mip_levels;     /* 1 at Low, 5 at Medium+ */
    int   wave_octaves;           /* 0 Classic, 2 Low, 4 Medium+ */
    float refraction_strength;    /* [0..2], default 1.0 */
    float refraction_scale;       /* [0.005..0.5], default 0.055 */
    float refraction_speed;       /* [0..8], default 1.0 */
    float refraction_dispersion;  /* [0..1], restrained physical default 0.035 */
    float legacy_refraction;      /* legacy gl_warp_refraction / vk_warp_refraction */
    bool  liquid_lightmaps;       /* r_liquid_lightmaps (default true) */
    bool  enhanced_liquid;        /* quality >= Low */
    bool  ggx_specular;           /* quality >= Medium */
    bool  foam_enabled;           /* quality >= Medium */
    bool  foam_4cell_normals;     /* quality >= High */
    bool  lava_dual_flow;         /* quality >= Medium */
    bool  lava_bloom;             /* quality >= Medium */
    bool  lava_heat_haze;         /* quality >= Medium: volumetric solid-occluded heat haze */
    bool  slime_mud_enabled;      /* quality >= Medium (2-layer parallax at Ultra) */
    bool  slime_mud_2layer;       /* quality >= Ultra */
    bool  ibl_enabled;            /* quality >= Low */
    bool  ssr_enabled;            /* quality >= High */
    bool  planar_reflect;         /* quality >= High */
    bool  waves_3d_enabled;       /* quality >= High */
    bool  ripples_enabled;        /* quality >= High */
    int   ripple_grid_dim;        /* 0, 128, or 256 */
    bool  ambient_flow_splashes;  /* quality >= Ultra */
    bool  forward_caustics;       /* quality == Medium or High */
    bool  deferred_caustics;      /* quality >= Ultra */
    bool  underwater_fx;          /* quality >= Medium */
    float absorption_strength;    /* [0..2], default 1.0 */
    float fresnel_strength;       /* [0..2], default 1.0 */
    float foam_strength;          /* [0..2], default 0.85 */
    float flow_advection;         /* [0..2], default 1.0 */
    float wave_strength;          /* [0..3], default 1.0 */
} r_liquid_config_t;

typedef struct {
    bool  enabled;
    float amp_x;
    float amp_y;
    float phase_x;
    float phase_y;
    float speed_rad;
} r_liquid_uw_warp_t;

typedef struct {
    vec3_t pos;
    float  wave_weight; /* 0.0 at pinned solid boundaries, 1.0 in open liquid interior */
} r_liquid_subdiv_vert_t;

typedef struct {
    r_liquid_subdiv_vert_t *verts;
    uint32_t                num_verts;
    uint32_t               *indices;
    uint32_t                num_indices;
} r_liquid_subdiv_mesh_t;

typedef struct {
    vec3_t          mins;
    vec3_t          maxs;       /* maxs[2] = water surface Z plane */
    r_liquid_type_t type;
    bool            flowing;
} r_liquid_volume_t;

/*
 * Packed liquid shader uniforms (strictly matching both GLSL UBOs).
 * Note: wave_grid & feature_flags ride cleanly inside the retired 4-ring
 * ripple UBO slots (`ripple_pos[0]` / `ripple_params[0]`) so no existing UBO
 * layout offsets shift.
 */
typedef struct {
    /* wave: x = time_sec, y = world displacement units (0 = refraction off),
     *       z = wave frequency (rad / world unit), w = wave speed */
    vec4_t wave;
    /* optics: x = max screen offset (UV), y = chromatic dispersion [0..1],
     *         z = Beer-Lambert absorption [0..2], w = quality tier float (0..4) */
    vec4_t optics;
    /* surface: x = shoreline foam strength [0..2], y = flow advection [0..2],
     *          z = half focal scale X (0.5 / tan(fov_x/2)),
     *          w = half focal scale Y (0.5 / tan(fov_y/2)) */
    vec4_t surface;
    /* bounds: x = min_u, y = min_v, z = max_u, w = max_v */
    vec4_t bounds;
    /* flags: x = depth_valid (0/1), y = liquid_lightmaps (0/1),
     *        z = z_far, w = liquid_kind (0 water, 1 slime, 2 lava, 3 blood, 4 tele) */
    vec4_t flags;
    /* view_right: xyz = world camera right, w = 3D vertex wave height (world units, 0=flat) */
    vec4_t view_right;
    /* view_up: xyz = world camera up, w = refraction max mip LOD (0 at Low, 4 at Medium+) */
    vec4_t view_up;
    /* ripple_grid (stored in ripple_pos[0]): xy = grid_min_xy, z = inv_world_size, w = ripple_strength */
    vec4_t ripple_grid;
    /* aux_params (stored in ripple_params[0]): x = z_near, y = forward_caustics_str, z = ssr_on, w = ibl_on */
    vec4_t aux_params;
    /* texel_info (stored in ripple_params[1]): xy = inv_refract_size, z = planar_reflect_w, w = foam_4cell_on */
    vec4_t texel_info;
} r_liquid_uniforms_t;

/* Pure standalone 2D damped wave-equation heightfield solver (unit-testable) */
typedef struct {
    int       dim;            /* 128 or 256 */
    float     world_size;     /* 512 or 640 */
    float     cell_size;      /* world_size / dim */
    int       origin_ix;      /* snapped world integer grid origin X */
    int       origin_iy;      /* snapped world integer grid origin Y */
    float     water_z;        /* active liquid surface Z for solid probing */
    bool      initialized;
    float     accum_dt;
    float     ambient_timer;
    uint32_t  rng_state;
    uint32_t  generation;
    float    *h_curr;
    float    *h_prev;
    float    *h_next;
    uint8_t  *obstacle;       /* 1 = solid wall (Dirichlet reflection), 0 = open */
    byte     *rgba_out;       /* dim * dim * 4: RG=normal, B=h_curr, A=h_prev */
} r_liquid_ripple_sim_t;

typedef struct {
    int      dim;                 /* R_LIQUID_HAZE_GRID_DIM (64) */
    float    grid_min_x;
    float    grid_min_y;
    float    world_size_x;
    float    world_size_y;
    float    z_min;
    float    z_span;
    float    max_height;
    uint32_t generation;
    uint64_t cache_hash;
    bool     valid;
    byte     rgba[R_LIQUID_HAZE_GRID_DIM * R_LIQUID_HAZE_GRID_DIM * 4];
} r_liquid_haze_map_t;

void R_Liquids_Init(void);
void R_Liquids_Shutdown(void);
void R_Liquids_ResetMap(void);

/* Single-cvar quality & feature queries */
int  R_Liquids_GetQuality(void);
void R_Liquids_BuildQualityConfig(int quality, bool liquid_lightmaps,
                                  r_liquid_config_t *out);
void R_Liquids_GetConfig(float legacy_warp_refraction, r_liquid_config_t *out);
bool R_Liquids_RefractionActive(float legacy_warp_refraction);
bool R_Liquids_LiquidLightmapsEnabled(void);
bool R_Liquids_WantsRefractionMips(void);
bool R_Liquids_Wants3DWaves(void);
bool R_Liquids_WantsInteractiveRipples(void);
bool R_Liquids_WantsIBL(void);
bool R_Liquids_WantsSSR(void);
bool R_Liquids_WantsPlanarReflection(void);
float R_Liquids_GetPlanarReflectionScale(void);
bool R_Liquids_WantsForwardCaustics(void);
bool R_Liquids_WantsDeferredCaustics(void);
bool R_Liquids_WantsLavaHeatHaze(void);
bool R_Liquids_WantsUnderwaterFX(void);
uint32_t R_Liquids_RefractionCvarStamp(void);

/* Pure helpers (backend-shared and unit-testable) */
bool R_Liquids_ConfigRefractionActive(const r_liquid_config_t *cfg);
bool R_Liquids_MapSupportsLightmaps(const bsp_t *bsp, int n64_surf_count);
bool R_Liquids_FaceAllowsLightmap(const bsp_t *bsp, int n64_surf_count, int drawflags);
r_liquid_type_t R_Liquids_ClassifyTextureName(const char *texname);
r_liquid_type_t R_Liquids_ClassifySurface(const bsp_t *bsp, const mface_t *face);
float R_Liquids_KindToShaderFloat(r_liquid_type_t type);

void R_Liquids_ComputeViewBounds(int target_width, int target_height,
                                 int view_x, int view_y,
                                 int view_w, int view_h,
                                 bool flip_y,
                                 vec4_t out_bounds);

void R_Liquids_PackUniformsFromConfig(const r_liquid_config_t *cfg,
                                      const refdef_t *fd,
                                      float reflect_x,
                                      int target_width, int target_height,
                                      int view_x, int view_y,
                                      int view_w, int view_h,
                                      bool flip_y,
                                      bool depth_valid,
                                      float z_near,
                                      float z_far,
                                      r_liquid_uniforms_t *out);

void R_Liquids_PackUniforms(float legacy_warp_refraction,
                            const refdef_t *fd,
                            float reflect_x,
                            int target_width, int target_height,
                            int view_x, int view_y,
                            int view_w, int view_h,
                            bool flip_y,
                            bool depth_valid,
                            float z_near,
                            float z_far,
                            r_liquid_uniforms_t *out);

/* Renderer-synthesized 4-layer 256x256 RGBA8 procedural liquid atlas (cached) */
const byte *R_Liquids_GetProceduralAtlasRgba(int *out_dim, int *out_layers);
bool R_Liquids_BuildProceduralAtlas(byte *out_rgba, int dim, int layers);

/* 2D damped wave-equation interactive ripple solver */
bool R_Liquids_RippleSim_Init(r_liquid_ripple_sim_t *sim, int dim, float world_size);
void R_Liquids_RippleSim_Shutdown(r_liquid_ripple_sim_t *sim);
void R_Liquids_RippleSim_Reset(r_liquid_ripple_sim_t *sim);
void R_Liquids_RippleSim_SetObstacle(r_liquid_ripple_sim_t *sim, int x, int y, bool solid);
void R_Liquids_RippleSim_Inject(r_liquid_ripple_sim_t *sim, const vec3_t world_pos,
                                float radius, float strength);
void R_Liquids_RippleSim_Step(r_liquid_ripple_sim_t *sim, const bsp_t *bsp,
                              const vec3_t center_xy, float water_z,
                              float dt, bool ambient_splashes);
void R_Liquids_RippleSim_GetUniform(const r_liquid_ripple_sim_t *sim, vec4_t out_grid);

/* Global active ripple simulator & camera wake integration */
void R_Liquids_ResetRippleSim(void);
void R_Liquids_InjectRippleImpulse(const vec3_t world_pos, float radius, float strength);
void R_Liquids_UpdateCameraRipplesState(const vec3_t vieworg, bool submerged,
                                        bool feet_in_liquid, float time_sec);
void R_Liquids_UpdateCameraRipples(const bsp_t *bsp, const vec3_t vieworg,
                                   bool submerged, float time_sec);
void R_Liquids_UpdateRippleSim(const bsp_t *bsp, const vec3_t vieworg,
                               float dt, float time_sec);
const byte *R_Liquids_GetRippleTextureData(int *out_dim, uint32_t *out_gen,
                                           vec4_t out_grid);

/* Per-frame visible liquid volume boxes (deferred caustics, ripples & lava heat haze) */
void R_Liquids_BeginFrameVolumes(void);
void R_Liquids_AddVisibleVolume(const vec3_t mins, const vec3_t maxs,
                                r_liquid_type_t type, bool flowing);
void R_Liquids_EnsureCameraUnderwaterVolume(const bsp_t *bsp, const vec3_t vieworg,
                                            bool submerged);
const r_liquid_volume_t *R_Liquids_GetVisibleVolumes(int *out_count);
bool R_Liquids_HasVisibleLava(void);
bool R_Liquids_BuildLavaHazeMap(const bsp_t *bsp,
                                const r_liquid_volume_t *lava_vols,
                                int lava_count,
                                const vec3_t vieworg,
                                r_liquid_haze_map_t *out);
bool R_Liquids_UpdateLavaHeatHaze(const bsp_t *bsp, const vec3_t vieworg);
const byte *R_Liquids_GetLavaHeatHazeData(int *out_dim, uint32_t *out_gen,
                                          vec4_t out_grid, vec4_t out_params);
bool R_Liquids_InvertMat4(const float m[16], float out_inv[16]);

/* Q2REX-compatible underwater strip-wave warp parameters */
void R_Liquids_ComputeUnderwaterWarp(bool waterwarp_enabled, bool skip_uw_fx,
                                     int strips, float magnitude, float speed_deg,
                                     int spread, int view_w, int view_h,
                                     r_liquid_uw_warp_t *out);
void R_Liquids_GetUnderwaterWarp(bool waterwarp_enabled, int view_w, int view_h,
                                 r_liquid_uw_warp_t *out);

/* World-grid horizontal liquid face subdivision with solid-shoreline pinning */
bool R_Liquids_SubdividePoly(const vec3_t *poly_pts, int num_pts,
                             const vec3_t face_normal,
                             const bsp_t *bsp, bool is_worldspawn,
                             r_liquid_subdiv_mesh_t *out);
void R_Liquids_FreeSubdivMesh(r_liquid_subdiv_mesh_t *mesh);

#endif /* RENDERER_LIQUIDS_H */
