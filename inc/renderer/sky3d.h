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
 * REND-23: Versioned 3D Portal Sky Replacements (`fntech2.sky3d` v1.0)
 *
 * Shared OpenGL/Vulkan frontend for replacing stock 6-face env-map cubemaps
 * and 2-layer scrolling cloud skies with parallax 3D glTF 2.0 scenes,
 * analytic Rayleigh/Mie atmospheres, procedural/layered cloud canopies,
 * synchronized HDR IBL cubemap baking, and Sun CSM coupling.
 *
 * Strict semantic format versioning contract:
 *  - schema: "fntech2.sky3d" (or "fntech2.sky3d.v1" shorthand for 1.0)
 *  - format_version: "MAJOR.MINOR" (or version_major / version_minor)
 *  - min_reader_version: "MAJOR.MINOR" (reader refuses if too old)
 *  - required_features: array of feature tokens (reader refuses unknown tokens)
 *  - optional_features: advisory feature tokens (unknown tokens ignored)
 *  - extends: optional single-chain parent inheritance (bounded depth + cycle guard)
 */

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"
#include "renderer/gltf_loader.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_SKY3D_SCHEMA_NAME          "fntech2.sky3d"
#define R_SKY3D_SCHEMA_V1_ALIAS      "fntech2.sky3d.v1"

#define R_SKY3D_READER_MAJOR         1u
#define R_SKY3D_READER_MINOR         0u

#define R_SKY3D_MAX_EXTENDS_DEPTH    4u
#define R_SKY3D_MAX_DRAW_INSTANCES   4096u
#define R_SKY3D_MAX_SKY_LIGHTS       16u
#define R_SKY3D_MAX_JSON_BYTES       (128u * 1024u)

/* Dedicated stencil bit reserved for visible SURF_SKY portal windows.
 * Disjoint from player-outline stencil bits (0x01 / 0x02 / 0x04). */
#define R_SKY3D_STENCIL_BIT          0x80u

/* Known format capability tokens (required_features / optional_features) */
enum {
    R_SKY3D_FEAT_NONE            = 0u,
    R_SKY3D_FEAT_PARALLAX_CAMERA = BIT(0),  /* "parallax_camera" */
    R_SKY3D_FEAT_PBR_MATERIALS   = BIT(1),  /* "pbr_materials" */
    R_SKY3D_FEAT_UNLIT_MATERIALS = BIT(2),  /* "unlit_materials" */
    R_SKY3D_FEAT_HDR_EMISSIVE    = BIT(3),  /* "hdr_emissive" */
    R_SKY3D_FEAT_ANIMATED_NODES  = BIT(4),  /* "animated_nodes" */
    R_SKY3D_FEAT_INSTANCING      = BIT(5),  /* "instancing" */
    R_SKY3D_FEAT_ATMOSPHERE      = BIT(6),  /* "atmosphere" */
    R_SKY3D_FEAT_CLOUD_DOME      = BIT(7),  /* "cloud_dome" */
    R_SKY3D_FEAT_HDR_IBL         = BIT(8),  /* "hdr_ibl" */
    R_SKY3D_FEAT_SUN_SYNC        = BIT(9),  /* "sun_sync" */
    R_SKY3D_FEAT_WORLD_FOG       = BIT(10), /* "world_fog_couple" */
    R_SKY3D_FEAT_KTX2_TEXTURES   = BIT(11), /* "ktx2_textures" */
    R_SKY3D_FEAT_EXTENDS         = BIT(12), /* "extends" */
    R_SKY3D_FEAT_KNOWN_MASK      = (BIT(13) - 1u)
};

/* Explicit-field bitmask for clean child-over-parent "extends" merging */
enum {
    R_SKY3D_FLD_SCENE            = BIT_ULL(0),
    R_SKY3D_FLD_UP_AXIS          = BIT_ULL(1),
    R_SKY3D_FLD_UNIT_SCALE       = BIT_ULL(2),
    R_SKY3D_FLD_ANCHOR_NODE      = BIT_ULL(3),
    R_SKY3D_FLD_ANCHOR_OFFSET    = BIT_ULL(4),
    R_SKY3D_FLD_WORLD_REF        = BIT_ULL(5),
    R_SKY3D_FLD_MAP_CENTER_REF   = BIT_ULL(6),
    R_SKY3D_FLD_PARALLAX         = BIT_ULL(7),
    R_SKY3D_FLD_CLAMP            = BIT_ULL(8),
    R_SKY3D_FLD_YAW_OFFSET       = BIT_ULL(9),
    R_SKY3D_FLD_INHERIT_ROT      = BIT_ULL(10),
    R_SKY3D_FLD_NEAR_FAR         = BIT_ULL(11),
    R_SKY3D_FLD_BACKDROP_TYPE    = BIT_ULL(12),
    R_SKY3D_FLD_BACKDROP_COLORS  = BIT_ULL(13),
    R_SKY3D_FLD_BACKDROP_ATMO    = BIT_ULL(14),
    R_SKY3D_FLD_BACKDROP_STARS   = BIT_ULL(15),
    R_SKY3D_FLD_CLOUDS_MODE      = BIT_ULL(16),
    R_SKY3D_FLD_CLOUDS_PARAMS    = BIT_ULL(17),
    R_SKY3D_FLD_CLOUDS_COLORS    = BIT_ULL(18),
    R_SKY3D_FLD_SUN_SYNC         = BIT_ULL(19),
    R_SKY3D_FLD_SUN_NODE         = BIT_ULL(20),
    R_SKY3D_FLD_SUN_DIR          = BIT_ULL(21),
    R_SKY3D_FLD_SUN_COLOR        = BIT_ULL(22),
    R_SKY3D_FLD_SUN_INTENSITY    = BIT_ULL(23),
    R_SKY3D_FLD_AMBIENT          = BIT_ULL(24),
    R_SKY3D_FLD_SKY_FOG          = BIT_ULL(25),
    R_SKY3D_FLD_WORLD_FOG_INF    = BIT_ULL(26),
    R_SKY3D_FLD_IBL              = BIT_ULL(27),
    R_SKY3D_FLD_FALLBACK_CUBE    = BIT_ULL(28),
    R_SKY3D_FLD_ENV_KTX2         = BIT_ULL(29),
    R_SKY3D_FLD_CLOUD_TEXTURES   = BIT_ULL(30)
};

typedef enum {
    R_SKY3D_MODE_OFF         = 0, /* Purist/retro rollback: 0 passes, 0 VRAM */
    R_SKY3D_MODE_BAKED_CUBE  = 1, /* Low Power: bake 3D sky to HDR cubemap once */
    R_SKY3D_MODE_LIVE        = 2  /* Live 3D portal sky with real-time parallax */
} r_sky3d_mode_t;

typedef enum {
    R_SKY3D_OK                      = 0,
    R_SKY3D_ERR_MALFORMED_JSON      = 1,
    R_SKY3D_ERR_BAD_SCHEMA          = 2,
    R_SKY3D_ERR_UNSUPPORTED_MAJOR   = 3,
    R_SKY3D_ERR_READER_TOO_OLD      = 4,
    R_SKY3D_ERR_UNSUPPORTED_FEATURE = 5,
    R_SKY3D_ERR_INVALID_VALUE       = 6,
    R_SKY3D_ERR_INHERIT_CYCLE       = 7,
    R_SKY3D_ERR_MISSING_PARENT      = 8
} r_sky3d_parse_status_t;

typedef enum {
    R_SKY3D_UP_Y = 0, /* Standard glTF 2.0 / Blender right-handed Y-up */
    R_SKY3D_UP_Z = 1  /* Quake right-handed Z-up */
} r_sky3d_up_axis_t;

typedef enum {
    R_SKY3D_BACKDROP_ATMOSPHERE = 0, /* Analytic Rayleigh + Mie physical sky + sun disk */
    R_SKY3D_BACKDROP_GRADIENT   = 1, /* Zenith/horizon/nadir smooth HDR gradient */
    R_SKY3D_BACKDROP_CUBEMAP    = 2, /* Optional HDR equirect/cubemap or stock sky fallback */
    R_SKY3D_BACKDROP_NONE       = 3  /* Closed 3D dome geometry inside glTF scene */
} r_sky3d_backdrop_type_t;

typedef enum {
    R_SKY3D_CLOUDS_NONE       = 0,
    R_SKY3D_CLOUDS_DUAL_DOME  = 1, /* Multi-layer scrolling lit cloud dome (Q1/H2/Q2 upgrade) */
    R_SKY3D_CLOUDS_VOLUMETRIC = 2  /* Enhanced raymarched/layered cloud canopy (Tier 2/3) */
} r_sky3d_cloud_mode_t;

typedef enum {
    R_SKY3D_SUN_SYNC_AUTO         = 0, /* Feed R_MapLights when map lacks explicit sidecar/relight sun */
    R_SKY3D_SUN_SYNC_SKY_OVERRIDE = 1, /* 3D sky sun overrides map skybox/baked sun */
    R_SKY3D_SUN_SYNC_MAP_OVERRIDE = 2, /* 3D sky inherits map sun direction/color */
    R_SKY3D_SUN_SYNC_INDEPENDENT  = 3  /* Sky lighting decoupled from world CSM sun */
} r_sky3d_sun_sync_t;

typedef enum {
    R_SKY3D_MATCH_NONE        = 0,
    R_SKY3D_MATCH_OVERRIDE    = 1,
    R_SKY3D_MATCH_MAP_CRC     = 2,
    R_SKY3D_MATCH_MAP_NAME    = 3,
    R_SKY3D_MATCH_PROFILE_ENV = 4,
    R_SKY3D_MATCH_ENV         = 5,
    R_SKY3D_MATCH_PROFILE_CLD = 6,
    R_SKY3D_MATCH_CLOUD       = 7
} r_sky3d_match_kind_t;

typedef struct {
    uint16_t format_major;
    uint16_t format_minor;
    uint16_t min_reader_major;
    uint16_t min_reader_minor;
    uint32_t required_features;
    uint32_t optional_features;
    uint32_t unknown_optional_count;
} r_sky3d_version_t;

typedef struct {
    char   anchor_node[64];
    vec3_t anchor_offset;
    vec3_t world_reference;
    bool   use_map_center_ref;
    vec3_t parallax_scale;
    vec3_t clamp_mins;
    vec3_t clamp_maxs;
    float  yaw_offset_deg;
    bool   inherit_skyrotate;
    float  near_clip;
    float  far_clip;
} r_sky3d_camera_cfg_t;

typedef struct {
    r_sky3d_cloud_mode_t mode;
    vec3_t               color_lit;
    vec3_t               color_shadow;
    float                coverage;
    float                density;
    float                altitude;
    float                thickness;
    float                scale;
    float                wind[2];
    float                silver_lining_g;
    char                 layer0_path[MAX_QPATH];
    char                 layer1_path[MAX_QPATH];
} r_sky3d_clouds_cfg_t;

typedef struct {
    r_sky3d_backdrop_type_t type;
    vec3_t                  zenith_color;
    vec3_t                  horizon_color;
    vec3_t                  nadir_color;
    float                   turbidity;
    float                   mie_strength;
    float                   mie_g;
    float                   exposure;
    float                   sun_disk_size;
    float                   sun_disk_intensity;
    float                   stars_intensity;
    char                    env_ktx2_path[MAX_QPATH];
    r_sky3d_clouds_cfg_t    clouds;
} r_sky3d_backdrop_cfg_t;

typedef struct {
    r_sky3d_sun_sync_t sun_sync;
    char               sun_node[64];
    bool               has_sun_dir;
    vec3_t             sun_dir;         /* unit vector TOWARD sun in Quake Z-up coords */
    vec3_t             sun_color;       /* linear RGB */
    float              sun_intensity;
    vec3_t             ambient_sky;     /* linear hemisphere zenith fill */
    vec3_t             ambient_ground;  /* linear hemisphere nadir fill */
    bool               sky_fog_enabled;
    vec3_t             sky_fog_color;
    float              sky_fog_start;
    float              sky_fog_density;
    float              world_fog_influence;
    uint32_t           ibl_resolution;
    float              ibl_exposure;
} r_sky3d_lighting_cfg_t;

typedef struct {
    r_sky3d_version_t      version;
    uint64_t               explicit_fields;
    char                   source_path[MAX_QPATH];
    char                   extends_ref[MAX_QPATH];
    char                   scene_path[MAX_QPATH];
    char                   fallback_cubemap[MAX_QPATH];
    r_sky3d_up_axis_t      up_axis;
    float                  unit_scale;
    r_sky3d_camera_cfg_t   camera;
    r_sky3d_backdrop_cfg_t backdrop;
    r_sky3d_lighting_cfg_t lighting;
} r_sky3d_desc_t;

/* Evaluated per-frame sky camera in Quake Z-up sky coordinates */
typedef struct {
    vec3_t origin;
    vec3_t viewangles;
    vec3_t forward;
    vec3_t right;
    vec3_t up;
    float  fov_x;
    float  fov_y;
    float  near_clip;
    float  far_clip;
    float  view_mat[16];      /* column-major world->eye */
    float  proj_mat[16];      /* column-major eye->clip (GL [-1,1] or VK [0,1] Y-down) */
    float  view_proj[16];     /* column-major proj * view */
    float  inv_view_proj[16]; /* column-major inverse(view_proj) for backdrop ray gen */
    float  sky_rot[3][3];     /* optional world skyrotate matrix */
} r_sky3d_camera_t;

/* Evaluated per-frame sky draw call (flattened scene node + instancing + basis transform) */
typedef struct {
    uint32_t primitive_index;
    int      material_index;
    float    model_mat[16];    /* column-major Quake Z-up model matrix */
    float    normal_mat[9];    /* column-major 3x3 inverse-transpose upper-left */
    bool     alpha_blend;
    bool     alpha_mask;
    bool     double_sided;
    bool     unlit;
    float    sort_dist_sq;
} r_sky3d_draw_item_t;

/* Evaluated directional/point/spot sky-local light in Quake Z-up sky coordinates */
typedef struct {
    r_gltf_light_kind_t kind;
    vec3_t              position;
    vec3_t              direction; /* unit vector from light toward scene (or sun-to-ground) */
    vec3_t              color;
    float               intensity;
    float               range;
    float               inner_cone_cos;
    float               outer_cone_cos;
} r_sky3d_light_t;

/* Active loaded 3D portal sky scene owned by the shared frontend */
typedef struct {
    bool                 active;
    bool                 has_gltf_scene;
    uint32_t             generation;
    r_sky3d_match_kind_t match_kind;
    r_sky3d_desc_t       desc;
    r_gltf_model_t       model;
    float               *initial_node_mats; /* Optional world transforms at t=0, owned by the scene */
    vec3_t               resolved_anchor;
    vec3_t               effective_sun_dir;   /* unit vector TOWARD sun (Quake Z-up) */
    vec3_t               effective_sun_color;
    float                effective_sun_intensity;
    bool                 has_effective_sun;
    r_sky3d_light_t      lights[R_SKY3D_MAX_SKY_LIGHTS];
    uint32_t             num_lights;
    bool                 has_animations;
} r_sky3d_scene_t;

typedef struct {
    bool     active;
    int      effective_mode;     /* r_sky3d_mode_t */
    uint32_t draws_this_frame;
    uint32_t triangles_this_frame;
    bool     skipped_indoors;
    bool     used_stencil_path;
    bool     ibl_baked;
    uint64_t vram_bytes;
} r_sky3d_stats_t;

/* =========================================================================
 * Pure testable format versioning, parsing & math helpers
 * ========================================================================= */

void                   R_Sky3D_InitDefaultDesc(r_sky3d_desc_t *desc);
bool                   R_Sky3D_ParseVersionString(const char *str,
                                                  uint16_t *out_major,
                                                  uint16_t *out_minor);
uint32_t               R_Sky3D_FeatureBitFromName(const char *name);
const char            *R_Sky3D_ParseStatusName(r_sky3d_parse_status_t st);
const char            *R_Sky3D_MatchKindName(r_sky3d_match_kind_t mk);

/* Strictly validate and parse a single fntech2.sky3d JSON object (sidecar or embedded). */
r_sky3d_parse_status_t R_Sky3D_ParseDescriptorJson(const char *json,
                                                   size_t len,
                                                   r_sky3d_desc_t *out_desc,
                                                   char *err_buf,
                                                   size_t err_size);

/* Merge explicit fields from child onto parent (producing a resolved descriptor). */
void                   R_Sky3D_MergeDescriptor(const r_sky3d_desc_t *parent,
                                               const r_sky3d_desc_t *child,
                                               r_sky3d_desc_t *out_merged);

/* Build column-major 4x4 basis matrix transforming glTF space to Quake Z-up sky space. */
void                   R_Sky3D_BuildBasisMatrix(r_sky3d_up_axis_t up_axis,
                                                float unit_scale,
                                                float out_mat[16]);

/* Compute the synchronized sky camera & matrices (GL [-1,1] or VK [0,1] Y-down NDC). */
void                   R_Sky3D_ComputeCamera(const r_sky3d_scene_t *scene,
                                             const vec3_t world_vieworg,
                                             const vec3_t world_viewangles,
                                             float fov_x,
                                             float fov_y,
                                             float jitter_ndc_x,
                                             float jitter_ndc_y,
                                             float parallax_mult,
                                             float sky_rotate,
                                             bool sky_autorotate,
                                             const vec3_t sky_axis,
                                             float time_sec,
                                             bool vulkan_clip,
                                             r_sky3d_camera_t *out_cam);

/* Build a 90-degree face camera at the sky anchor for 6-face HDR cubemap baking.
 * face follows Quake II ordering: 0=+X(rt), 1=-X(lf), 2=+Y(bk), 3=-Y(ft), 4=+Z(up), 5=-Z(dn). */
void                   R_Sky3D_ComputeCubemapFaceCamera(const r_sky3d_scene_t *scene,
                                                        int face,
                                                        bool vulkan_clip,
                                                        r_sky3d_camera_t *out_cam);

/* Number of mesh draws required by both backends, capped at R_SKY3D_MAX_DRAW_INSTANCES. */
uint32_t               R_Sky3D_CountDraws(const r_sky3d_scene_t *scene);

/* Evaluate hierarchical glTF nodes (static or animated at time_sec) + GPU instancing
 * into flat Quake Z-up draw items, sorted back-to-front for alpha_blend items. */
uint32_t               R_Sky3D_BuildDrawList(const r_sky3d_scene_t *scene,
                                             const vec3_t cam_org,
                                             float time_sec,
                                             bool allow_anim,
                                             r_sky3d_draw_item_t *out_items,
                                             uint32_t max_items);

/* =========================================================================
 * Runtime lifecycle, VFS resolution & backend hooks
 * ========================================================================= */

void                   R_Sky3D_RegisterCvars(void);
void                   R_Sky3D_Init(void);
void                   R_Sky3D_Shutdown(void);

r_sky3d_mode_t         R_Sky3D_GetEffectiveMode(void);
bool                   R_Sky3D_IsActive(void);
bool                   R_Sky3D_IsLivePortalActive(void);
bool                   R_Sky3D_IsBakedCubeActive(void);
float                  R_Sky3D_GetParallaxMultiplier(void);
bool                   R_Sky3D_IsAnimEnabled(void);
int                    R_Sky3D_GetCloudQuality(void);
int                    R_Sky3D_GetDebugMode(void);
bool                   R_Sky3D_WantsLiveReflections(void);

/* Map & sky change notifications (called from shared frontend + GL/VK R_SetSky) */
void                   R_Sky3D_OnMapLoaded(const char *map_name,
                                           uint32_t bsp_checksum,
                                           const vec3_t world_center,
                                           const char *classic_sky_tex);
void                   R_Sky3D_OnSkyChanged(const char *sky_name,
                                            float rotate,
                                            bool autorotate,
                                            const vec3_t axis);
void                   R_Sky3D_Reload(void);

const r_sky3d_scene_t *R_Sky3D_GetScene(void);
uint32_t               R_Sky3D_GetGeneration(void);

/* Query active sky rotation state (inherited from R_SetSky) */
void                   R_Sky3D_GetWorldSkyRotation(float *out_rotate,
                                                   bool *out_autorotate,
                                                   vec3_t out_axis);

/* Sun query for R_MapLights (R_SUN_SRC_SKY3D): outputs sun-to-ground direction (z < 0). */
bool                   R_Sky3D_GetWorldSun(vec3_t out_sun_dir_to_ground,
                                           vec3_t out_sun_color,
                                           float *out_sun_intensity,
                                           vec3_t out_sky_ambient,
                                           bool *out_override_map);

/* Telemetry */
void                   R_Sky3D_SetRuntimeStats(const r_sky3d_stats_t *stats);
void                   R_Sky3D_GetRuntimeStats(r_sky3d_stats_t *out);

#ifdef __cplusplus
}
#endif
