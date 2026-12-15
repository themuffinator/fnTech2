/*
Copyright (C) 2026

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
#include "common/bsp.h"
#include "common/cvar.h"
#include "refresh/refresh.h"
#include "renderer/asset_residency.h"
#include "renderer/light_cluster.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHADOW_FRONTEND_MAX_LIGHTS      (R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO + 1)
#define SHADOW_FRONTEND_MAX_CASTERS     MAX_ENTITIES
#define SHADOW_FRONTEND_POINT_FACES     6
#define SHADOW_FRONTEND_MAX_SUN_CASCADES 4
#define SHADOW_FRONTEND_MAX_VIEWS       260
#define SHADOW_FRONTEND_MAX_RESIDENT_PAGES SHADOW_FRONTEND_MAX_VIEWS
#define SHADOW_FRONTEND_MAX_VIEW_CASTERS \
    (SHADOW_FRONTEND_MAX_VIEWS * 256)
#define SHADOW_FRONTEND_MODEL_CACHE_MAX 4096

#define SHADOW_CASTER_LIVE_WINDOW_SEC   0.25
#define SHADOW_RESIDENCY_DEFAULT_SEC    2.0
#define SHADOW_IDLE_RELEASE_DEFAULT_SEC 30.0
#define SHADOW_CSM_FAR_HOLD_MARGIN      0.05f

typedef struct {
    uint8_t flags; // BIT(0)=known, BIT(1)=excluded, BIT(2)=transient_noshadow
} shadow_model_cache_entry_t;

typedef struct {
    uint32_t entity_id;
    uint32_t last_seen_frame;
    double   last_seen_time;
    double   dynamic_until_time;
    qhandle_t model;
    int frame;
    int oldframe;
    float backlerp;
    vec3_t origin;
    vec3_t angles;
    vec3_t scale;
} shadow_caster_motion_entry_t;

typedef struct {
    uint32_t owner_id;
    double   starved_seconds;
    uint32_t last_seen_frame;
} shadow_fairness_entry_t;

typedef enum {
    SHADOW_LIGHT_CLASS_POINT,
    SHADOW_LIGHT_CLASS_CONE,
    SHADOW_LIGHT_CLASS_SUN,
    SHADOW_LIGHT_CLASS_TRACKED_ENTITY
} shadow_light_class_t;

typedef enum {
    SHADOW_VIEW_POINT_FACE,
    SHADOW_VIEW_CONE,
    SHADOW_VIEW_SUN_CASCADE
} shadow_view_type_t;

typedef enum {
    SHADOW_STORAGE_DEPTH_COMPARE,
    SHADOW_STORAGE_MOMENT
} shadow_storage_family_t;

typedef enum {
    SHADOW_FILTER_HARD,
    SHADOW_FILTER_PCF,
    SHADOW_FILTER_VSM,
    SHADOW_FILTER_EVSM,
    SHADOW_FILTER_PCSS
} shadow_filter_family_t;

typedef enum {
    SHADOW_CACHE_NONE = 0,
    SHADOW_CACHE_STATIC_REUSE = 1,
    SHADOW_CACHE_WORLD_ONLY = 2
} shadow_cache_mode_t;

typedef enum {
    SHADOW_DIRTY_NONE = 0,
    SHADOW_DIRTY_MOVED_CASTER = BIT(0),
    SHADOW_DIRTY_ANIMATED_CASTER = BIT(1),
    SHADOW_DIRTY_LIGHT_PARAMS = BIT(2),
    SHADOW_DIRTY_FILTER_FAMILY = BIT(3),
    SHADOW_DIRTY_WORLD_BSP = BIT(4),
    SHADOW_DIRTY_EVICTION = BIT(5),
    SHADOW_DIRTY_NEW_PAGE = BIT(6)
} shadow_dirty_reason_t;

typedef enum {
    SHADOWDBG_DRAW_ALL_LIGHTS = BIT(0),
    SHADOWDBG_DRAW_SELECTED = BIT(1),
    SHADOWDBG_DRAW_CONES = BIT(2),
    SHADOWDBG_DRAW_CASTERS = BIT(3),
    SHADOWDBG_DRAW_CSM = BIT(4),
    SHADOWDBG_DRAW_TEXT = BIT(5),
    SHADOWDBG_DRAW_XRAY = BIT(6),
    SHADOWDBG_DRAW_WIREFRAMES = BIT(7)
} shadow_debug_draw_t;

typedef struct {
    uint32_t index;
    uint32_t generation;
} shadow_page_id_t;

typedef struct {
    uint32_t owner_id;
    uint32_t world_revision;
    uint32_t projection_hash;
    int32_t origin_q[3];
    int32_t direction_q[3];
    uint16_t resolution;
    uint8_t view_type;
    int8_t face;
    int8_t cascade;
    uint8_t filter_family;
    uint8_t storage_family;
} shadow_cache_key_t;

typedef struct {
    shadow_light_class_t light_class;
    uint32_t source_index;
    uint32_t owner_id;
    vec3_t origin;
    vec3_t color;
    vec3_t direction;
    vec4_t influence_sphere;
    float radius;
    float intensity;
    float fade_start;
    float fade_end;
    float cone_angle;
    int resolution;
    uint32_t lod_frames_held;
    int lightstyle;
    int owner_entity;
    int source_configstring;
    dlight_shadow_t source_shadow;
    bool strict_pvs2;
    bool ignore_owner_casters;
    bool tracked_entity;
    bool influence_clusters_valid;
    bool selected;
    float score;
    int world_pvs_cluster;
    bool world_pvs_valid;
} shadow_light_desc_t;

typedef struct {
    uint32_t source_index;
    uint32_t entity_id;
    qhandle_t model;
    uint64_t flags;
    entity_t entity;
    vec3_t origin;
    vec3_t oldorigin;
    vec3_t center;
    vec3_t bounds[2];
    float radius;
    bool dynamic;
    bool animated;
    bool shadow_only;
    int owner_entity;
    bool touched_clusters_valid;
    uint64_t hash64;
} shadow_caster_t;

typedef struct {
    shadow_view_type_t view_type;
    uint32_t light_index;
    int face;
    int cascade;
    int resolution;
    shadow_filter_family_t filter_family;
    shadow_storage_family_t storage_family;
    shadow_cache_key_t cache_key;
    shadow_page_id_t page;
    vec3_t origin;
    vec3_t axis[3];
    float fov_x;
    float fov_y;
    float ortho_size;
    float near_z;
    float far_z;
    uint32_t dirty_reasons;
    int caster_first;
    int caster_count;
    int static_caster_count;
    int dynamic_caster_count;
    uint32_t caster_hash;
    uint64_t static_caster_hash;
    uint64_t dynamic_caster_hash;
    uint32_t content_hash;
    bool static_dirty;
    bool dynamic_only;
    bool dual_cube_split;
    bool skip_static_save;
    bool is_far_cascade;
    float far_hold_margin;
    const uint8_t *light_pvs;
    int light_pvs_bytes;
} shadow_view_desc_t;

typedef struct {
    bool enabled;
    bool dynamic_lights;
    bool classic_dlights;
    bool freeze_selection;
    bool freeze_dirtying;
    bool sun_enabled;
    bool cull_cube_faces;
    bool distance_lod;
    bool csm_far_map;
    bool fairness_aging;
    bool offscreen_cull;
    bool adaptive_res;
    bool auto_budget;
    bool perface_cache;
    bool dual_cube;
    int max_lights;
    int default_resolution;
    int min_resolution;
    int max_resolution;
    int pcss_max_lights;
    int sun_cascades;
    int sun_resolution;
    int csm_stable_cascades;
    int update_budget;
    int debug_light;
    int debug_draw;
    int alpha_mode;
    int cull_mode;
    float slope_bias;
    float normal_offset;
    float bias_scale;
    float softness;
    float sun_distance;
    float sun_size;
    float sun_angle_deg;
    float residency_sec;
    float idle_release_sec;
    uint64_t atlas_budget_texels;
    vec3_t sun_direction;
    shadow_filter_family_t filter_family;
    shadow_cache_mode_t cache_mode;
    uint32_t exclusion_generation;
    char model_exclusion_list[MAX_STRING_CHARS];
} shadow_frontend_policy_t;

typedef struct {
    cvar_t *enabled;
    cvar_t *size;
    cvar_t *lights;
    cvar_t *dynamic;
    cvar_t *classic_dlights;
    cvar_t *cache_mode;
    cvar_t *filter;
    cvar_t *pcss_max_lights;
    cvar_t *bias_slope;
    cvar_t *normal_offset;
    cvar_t *bias_scale;
    cvar_t *softness;
    cvar_t *debug_light;
    cvar_t *debug_draw;
    cvar_t *freeze_selection;
    cvar_t *freeze_dirtying;
    cvar_t *alpha_mode;
    cvar_t *model_exclusion_list;
    cvar_t *sun_enabled;
    cvar_t *sun_cascades;
    cvar_t *sun_resolution;
    cvar_t *sun_direction;
    cvar_t *sun_distance;
    cvar_t *sun_size;
    cvar_t *sun_angle;
    cvar_t *csm_stable_cascades;
    cvar_t *csm_far_map;
    cvar_t *residency_sec;
    cvar_t *idle_release_sec;
    cvar_t *fairness_aging;
    cvar_t *offscreen_cull;
    cvar_t *atlas_budget_mpix;
    cvar_t *cull_faces;
    cvar_t *lod;
    cvar_t *update_budget;
    cvar_t *cull;
    cvar_t *adaptive_res;
    cvar_t *auto_budget;
    cvar_t *perface_cache;
    cvar_t *dual_cube;

    cvar_t *alias_enabled;
    cvar_t *alias_size;
    cvar_t *alias_lights;
    cvar_t *alias_dynamic;
    cvar_t *alias_cache_mode;
    cvar_t *alias_filter;
    cvar_t *alias_pcss_max_lights;
    cvar_t *alias_bias_slope;
    cvar_t *alias_normal_offset;
    cvar_t *alias_bias_scale;
    cvar_t *alias_softness;
    cvar_t *alias_debug_light;
    cvar_t *alias_debug_draw;
    cvar_t *alias_freeze_selection;
    cvar_t *alias_freeze_dirtying;
    cvar_t *alias_alpha_mode;
    cvar_t *alias_model_exclusion_list;
    cvar_t *alias_sun_enabled;
    cvar_t *alias_sun_cascades;
    cvar_t *alias_sun_resolution;
    cvar_t *alias_sun_direction;
    cvar_t *alias_sun_distance;
    cvar_t *alias_sun_size;

    // Cached parsed cvar state to avoid per-frame sscanf & 1 KiB string copies.
    int cached_sun_dir_modified;
    vec3_t cached_sun_direction;
    int cached_exclusion_modified;
    uint32_t cached_exclusion_generation;
    char cached_exclusion_list[MAX_STRING_CHARS];
} shadow_frontend_cvars_t;

typedef struct {
    int candidate_lights;
    int selected_lights;
    int views;
    int casters;
    int dynamic_casters;
    int pvs2_rejects;
    int area_rejects;
    int overlap_checks;
    int dirtied_views;
    int reused_views;
    int evictions;
    int backend_allocations;
    int backend_rendered_views;
    int unsupported_views;
    int depth_compare_views;
    int moment_views;
    int pcss_views;
    int pcss_fallback_views;
    int tracked_entity_lights;
    int configstring_lights;
    int model_excluded_casters;
    int owner_excluded_casters;
    int culled_cube_faces;
    int deferred_budget_views;
    int dynamic_only_views;
    int offscreen_shadow_vol_culled;
    int atlas_tile_halves;
    int atlas_tile_handbacks;
    int fairness_promotions;
    int far_cascade_cached;
    int idle_vram_releases;
    int vram_pressure_step;
    int vram_budget_transitions;
    int perface_reused_faces;
    int perface_dirty_faces;
    int dual_cube_copyfree_views;
    uint64_t atlas_used_texels;
    uint64_t atlas_budget_texels;
} shadow_frontend_stats_t;

typedef struct {
    const char *backend_name;
    bool supports_depth_compare_pages;
    bool supports_moment_pages;
    bool supports_cube_array_pages;
    bool supports_array_2d_pages;
    int max_pages;
    int max_resolution;
    void *userdata;

    // required_page_count is one plus the largest page index in this completed
    // frontend view set (or one when no view is active). Backends can reserve
    // resources before individual ensure_page calls without a mid-frame grow.
    void (*begin_frame)(void *userdata, const shadow_frontend_policy_t *policy,
                        uint32_t required_page_count);
    // Optional: pre-size per-resolution backend pools in one shot before Pass 1
    // ensure_page calls, avoiding stepped 1->2->4->8->16 pool reallocations.
    void (*prepare_pools)(void *userdata, const shadow_view_desc_t *views,
                          int view_count);
    bool (*resolve_caster_bounds)(void *userdata, const entity_t *ent,
                                  const bsp_t *world_bsp,
                                  vec3_t local_mins, vec3_t local_maxs);
    const char *(*model_name)(void *userdata, qhandle_t model,
                              const bsp_t *world_bsp);
    bool (*ensure_page)(void *userdata, const shadow_view_desc_t *view);
    bool (*render_view)(void *userdata, const shadow_view_desc_t *view,
                        const shadow_caster_t *casters,
                        const int *caster_indices, int caster_count);
    void (*end_frame)(void *userdata, const shadow_frontend_stats_t *stats);
    const char *(*describe_materialization)(void *userdata);
} shadow_backend_ops_t;

typedef struct {
    bool valid;
    shadow_cache_key_t key;
    shadow_page_id_t page;
    uint32_t last_used_frame;
    double last_used_time;
    uint32_t dirty_reasons;
    uint32_t caster_hash;
    uint64_t static_caster_hash;
    uint64_t dynamic_caster_hash;
    uint32_t content_hash;
    bool has_static_layer;
    uint8_t consecutive_light_moves;
} shadow_resident_view_t;

typedef struct {
    uint32_t frame_number;
    double current_time_sec;
    double last_wall_time_sec;
    double last_active_time_sec;
    double dt_sec;
    uint32_t idle_vram_release_count;
    bool idle_vram_released;
    const bsp_t *world_bsp;
    uint32_t world_revision;
    uint32_t budget_cursor;

    shadow_light_desc_t lights[SHADOW_FRONTEND_MAX_LIGHTS];
    int light_count;
    int selected_light_indices[SHADOW_FRONTEND_MAX_LIGHTS];
    int selected_light_count;

    // Dynamically allocated caster, index, and visrow slabs sized to actual
    // map visrowsize rather than embedding ~21 MiB of static BSS per backend.
    shadow_caster_t *casters;
    int caster_count;
    int caster_capacity;

    shadow_view_desc_t views[SHADOW_FRONTEND_MAX_VIEWS];
    int view_light_slots[SHADOW_FRONTEND_MAX_VIEWS];
    int view_count;
    int *view_caster_indices;
    int view_caster_index_count;
    int view_caster_index_capacity;

    // Persistent scratch buffers for parallel view culling (eliminates per-frame calloc/free).
    void *mt_work;
    int mt_work_capacity;
    int *mt_light_casters;
    int mt_light_casters_capacity;
    int *mt_view_caster_buf;
    int mt_view_caster_buf_capacity;

    size_t visrow_bytes;
    uint8_t *light_vis_slab;         // SHADOW_FRONTEND_MAX_LIGHTS * visrow_bytes
    uint8_t *light_world_pvs_slab;   // SHADOW_FRONTEND_MAX_LIGHTS * visrow_bytes
    uint8_t *caster_vis_slab;        // caster_vis_capacity * visrow_bytes
    int caster_vis_capacity;
    uint8_t *cached_pvs2_mask;       // visrow_bytes

    // Per-handle model exclusion / transient-noshadow cache.
    shadow_model_cache_entry_t *model_cache;
    uint32_t model_cache_capacity;
    const bsp_t *model_cache_bsp;
    uint32_t model_cache_world_rev;
    uint32_t model_cache_exclusion_gen;

    // Frame-to-frame caster motion tracker (open-addressed hash table keyed by
    // ent->id) so moving/rotating/stepping entities with origin == oldorigin
    // are classified as dynamic without invalidating the cached static layer.
    shadow_caster_motion_entry_t *caster_motion;
    uint32_t caster_motion_capacity;
    uint32_t caster_motion_count;

    uint32_t frozen_owner_ids[SHADOW_FRONTEND_MAX_LIGHTS];
    int frozen_selected_light_count;
    bool frozen_selection_valid;

    // Stable identities of last frame's selected lights, used to apply a
    // selection hysteresis boost so shadows do not pop in and out as the
    // camera moves across the score boundary.
    uint32_t prev_selected_ids[SHADOW_FRONTEND_MAX_LIGHTS];
    int prev_selected_lod_res[SHADOW_FRONTEND_MAX_LIGHTS];
    uint32_t prev_selected_lod_frames[SHADOW_FRONTEND_MAX_LIGHTS];
    int prev_selected_id_count;
    r_shadow_vram_budget_state_t vram_budget_state;

    shadow_resident_view_t resident[SHADOW_FRONTEND_MAX_RESIDENT_PAGES];
    uint32_t next_page_generation;

    shadow_fairness_entry_t fairness[SHADOW_FRONTEND_MAX_LIGHTS];
    int fairness_count;

    const bsp_t *cached_pvs2_bsp;
    int cached_pvs2_cluster1;
    int cached_pvs2_cluster2;
    bool cached_pvs2_valid;

    unsigned guard_visframe;
    int guard_viewcluster1;
    int guard_viewcluster2;
    bool guard_active;

    shadow_frontend_stats_t stats;
} shadow_frontend_state_t;

typedef struct {
    bool is_sun;
    vec3_t origin;
    vec3_t axis[3];
    float near_z;
    float far_z;
    float half_ortho;
    vec3_t frustum_normals[4];
} shadow_view_cull_t;

void ShadowFrontend_Init(shadow_frontend_state_t *state);
void ShadowFrontend_Reset(shadow_frontend_state_t *state);
void ShadowFrontend_Shutdown(shadow_frontend_state_t *state);

typedef enum {
    SHADOW_CULL_OUTSIDE = 0,
    SHADOW_CULL_INTERSECT = 1,
    SHADOW_CULL_INSIDE = 2
} shadow_cull_result_t;

void ShadowFrontend_InitViewCull(const shadow_view_desc_t *view,
                                 shadow_view_cull_t *out);
shadow_cull_result_t ShadowFrontend_ViewCullClassifyBounds(
    const shadow_view_cull_t *cull, const vec3_t mins, const vec3_t maxs);
bool ShadowFrontend_ViewCullTouchesBounds(const shadow_view_cull_t *cull,
                                          const vec3_t mins,
                                          const vec3_t maxs);

void ShadowFrontend_RegisterCvars(shadow_frontend_cvars_t *vars,
                                  const char *backend_prefix);
void ShadowFrontend_PolicyFromCvars(shadow_frontend_cvars_t *vars,
                                    shadow_frontend_policy_t *policy);
void ShadowFrontend_DefaultPolicy(shadow_frontend_policy_t *policy);

void ShadowFrontend_BeginMainVisibilityGuard(shadow_frontend_state_t *state,
                                             unsigned visframe,
                                             int viewcluster1,
                                             int viewcluster2);
void ShadowFrontend_EndMainVisibilityGuard(shadow_frontend_state_t *state,
                                           unsigned visframe,
                                           int viewcluster1,
                                           int viewcluster2,
                                           const char *backend_name);

void ShadowFrontend_BuildFrame(shadow_frontend_state_t *state,
                               const refdef_t *fd,
                               const bsp_t *world_bsp,
                               const shadow_frontend_policy_t *policy,
                               const shadow_backend_ops_t *backend);

const shadow_frontend_stats_t *ShadowFrontend_GetStats(const shadow_frontend_state_t *state);

const char *ShadowFrontend_FilterName(shadow_filter_family_t filter);
const char *ShadowFrontend_StorageName(shadow_storage_family_t storage);
const char *ShadowFrontend_DirtyReasonString(uint32_t reasons,
                                             char *buffer,
                                             size_t size);
void ShadowFrontend_Dump(const shadow_frontend_state_t *state,
                         const shadow_frontend_policy_t *policy,
                         const shadow_backend_ops_t *backend,
                         int focus_light);

/* REND-11 diagnostics & pure testable geometry/atlas helpers */
void ShadowFrontend_Report(const shadow_frontend_state_t *state,
                           const shadow_frontend_policy_t *policy,
                           const shadow_backend_ops_t *backend);

float ShadowFrontend_SnapLogLadder8(float radius);

int ShadowFrontend_ClipFrustumToSourcePlane(const vec3_t corners[8],
                                            const vec3_t source_origin,
                                            const vec3_t light_dir,
                                            float light_near_w,
                                            vec3_t out_pts[32]);

void ShadowFrontend_PlanTileAtlasBudget(int *resolutions,
                                        const bool *is_sun,
                                        int view_count,
                                        int min_resolution,
                                        uint64_t budget_texels,
                                        int *out_halves,
                                        int *out_handbacks,
                                        uint64_t *out_used_texels);

bool ShadowFrontend_IsIdleForRelease(const shadow_frontend_state_t *state,
                                     const shadow_frontend_policy_t *policy);

#ifdef __cplusplus
}
#endif
