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
 * Shared enhanced liquid & warp refraction contract for both OpenGL and Vulkan.
 *
 * Unifies:
 *  - Q2REX's liquid lightmapping control (`r_liquid_lightmaps`) with live toggle
 *    and graceful optional-surface atlas degradation on BSPX / decoupled / N64 /
 *    relit maps (while shielding classic Q2 maps with bogus warp lightofs).
 *  - Q2REX's perspective-correct, world-locked 3D wave-field refraction and
 *    chromatic dispersion (`r_warp_refraction`, `r_warp_refraction_strength`,
 *    `r_warp_refraction_scale`, `r_warp_refraction_speed`,
 *    `r_warp_refraction_dispersion`), bridged cleanly with legacy
 *    `gl_warp_refraction` / `vk_warp_refraction`.
 *  - Optical improvements beyond Q2REX:
 *      * Depth-validated foreground rejection & shoreline displacement fade
 *      * Beer-Lambert depth absorption & shallow-water clarity (`r_liquid_absorption`)
 *      * Analytical 3D wave normals, Schlick Fresnel, wave glints, & underwater
 *        Snell's window (`r_liquid_fresnel`)
 *      * Animated shoreline meniscus/foam (`r_liquid_foam`)
 *      * Downstream flowing liquid advection (`r_liquid_flow`)
 *      * Z-bounded interactive splash, explosion, and wading ripples (`r_liquidRipples`)
 */

#define R_LIQUIDS_BASE_AMPLITUDE_WORLD   4.0f
#define R_LIQUIDS_MAX_SCREEN_OFFSET      0.045f
#define R_LIQUIDS_BASE_WAVE_HEIGHT_WORLD 2.6f
#define R_LIQUIDS_DEFAULT_STRENGTH       1.0f
#define R_LIQUIDS_DEFAULT_SCALE          0.06f
#define R_LIQUIDS_DEFAULT_SPEED          1.0f
#define R_LIQUIDS_DEFAULT_DISPERSION     0.15f
#define R_LIQUIDS_DEFAULT_ABSORPTION     1.0f
#define R_LIQUIDS_DEFAULT_FRESNEL        1.0f
#define R_LIQUIDS_DEFAULT_FOAM           0.80f
#define R_LIQUIDS_DEFAULT_FLOW           1.0f
#define R_LIQUIDS_DEFAULT_WAVES          1.0f

#define R_LIQUIDS_DEFAULT_UW_STRIPS      240
#define R_LIQUIDS_DEFAULT_UW_MAGNITUDE   6.0f
#define R_LIQUIDS_DEFAULT_UW_SPEED       80.0f
#define R_LIQUIDS_DEFAULT_UW_SPREAD      3

typedef struct {
    bool  refraction_enabled;
    float refraction_strength;    /* [0..2], default 1.0 */
    float refraction_scale;       /* [0.005..0.5], default 0.06 */
    float refraction_speed;       /* [0..8], default 1.0 */
    float refraction_dispersion;  /* [0..1], default 0.15 */
    float legacy_refraction;      /* legacy gl_warp_refraction / vk_warp_refraction (0 disables) */
    bool  liquid_lightmaps;       /* r_liquid_lightmaps (default true) */
    bool  enhanced_liquid;        /* r_liquid optical model (waves/absorption/Fresnel/foam/ripples) */
    bool  ripples_enabled;        /* r_liquidRipples */
    float absorption_strength;    /* [0..2], default 1.0 */
    float fresnel_strength;       /* [0..2], default 1.0 */
    float foam_strength;          /* [0..2], default 0.80 */
    float flow_advection;         /* [0..2], default 1.0 */
    float wave_strength;          /* r_liquid_waves [0..3], default 1.0 (3D vertex waves) */
} r_liquid_config_t;

typedef struct {
    bool  enabled;
    float amp_x;      /* UV horizontal amplitude */
    float amp_y;      /* UV vertical amplitude */
    float phase_x;    /* radians per UV along V */
    float phase_y;    /* radians per UV along U */
    float speed_rad;  /* radians per second */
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
    /* wave: x = time_sec, y = world displacement units (0 = refraction off),
     *       z = wave frequency (rad / world unit), w = wave speed */
    vec4_t wave;
    /* optics: x = max screen offset (UV), y = chromatic dispersion [0..1],
     *         z = Beer-Lambert absorption [0..2], w = Fresnel/glint strength [0..2] */
    vec4_t optics;
    /* surface: x = shoreline foam/meniscus [0..2], y = flow advection [0..2],
     *          z = half focal scale X (0.5 / tan(fov_x/2)),
     *          w = half focal scale Y (0.5 / tan(fov_y/2)) */
    vec4_t surface;
    /* bounds: x = min_u, y = min_v, z = max_u, w = max_v
     *         (clamped viewport UV rect inset by 0.5 texel) */
    vec4_t bounds;
    /* flags: x = depth_valid (1.0 when scene depth texture is bound & valid),
     *        y = liquid_lightmaps (1.0 = lit liquids enabled, 0.0 = classic unlit),
     *        z = z_far (for depth linearization),
     *        w = liquid_kind (0 = water, 1 = slime, 2 = lava; GL per-batch) */
    vec4_t flags;
    /* view_right: xyz = world camera right, w = 3D vertex wave height in world units (0 = flat) */
    vec4_t view_right;
    /* view_up: xyz = world camera up, w = enhanced liquid wave shading active (0 or 1) */
    vec4_t view_up;
} r_liquid_uniforms_t;

void R_Liquids_Init(void);
void R_Liquids_ResetMap(void);

/* Query live cvar-backed state */
void R_Liquids_GetConfig(float legacy_warp_refraction, r_liquid_config_t *out);
bool R_Liquids_RefractionActive(float legacy_warp_refraction);
bool R_Liquids_LiquidLightmapsEnabled(void);
uint32_t R_Liquids_RefractionCvarStamp(void);

/* Pure helpers (backend-shared and directly unit-testable) */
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
                            float z_far,
                            r_liquid_uniforms_t *out);

/* Emits rate-limited water-entry/exit and wading wake ripples across all game profiles */
void R_Liquids_UpdateCameraRipplesState(const vec3_t vieworg, bool submerged,
                                        bool feet_in_liquid, float time_sec);
void R_Liquids_UpdateCameraRipples(const bsp_t *bsp, const vec3_t vieworg,
                                   bool submerged, float time_sec);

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
