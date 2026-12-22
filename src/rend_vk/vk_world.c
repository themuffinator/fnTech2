/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "vk_world.h"
#include "vk_alloc.h"
#include "vk_debug.h"
#include "vk_enhanced_fx.h"

#include "vk_pbr.h"
#include "vk_rt.h"
#include "vk_shadow.h"
#include "vk_ui.h"
#include "vk_world_spv.h"
#include "vk_sky3d.h"
#include "q1/q1_bsp.h"
#include "q1/q1_client.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/jobs.h"
#include "common/kmq2_script.h"
#include "common/relight.h"
#include "format/sof.h"
#include "renderer/blue_noise.h"
#include "renderer/cvar_sync.h"
#include "renderer/decals.h"
#include "renderer/gpu_driven.h"
#include "renderer/hdr_params.h"
#include "renderer/image_codec.h"
#include "format/heretic2.h"
#include "renderer/liquids.h"
#include "renderer/load_profiler.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/planar_reflect.h"
#include "renderer/portals.h"
#include "renderer/taa.h"
#include "renderer/view_setup.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    VkBuffer vertex_buffer;
    VkDeviceMemory vertex_memory;
    void *vertex_mapped;
    VkBuffer index_buffer;
    VkDeviceMemory index_memory;
    uint32_t *index_mapped;
    uint32_t index_capacity;
    VkBuffer reflect_index_buffer;
    VkDeviceMemory reflect_index_memory;
    uint32_t *reflect_index_mapped;
    uint32_t reflect_index_capacity;
} vk_world_frame_buffer_t;

typedef struct {
    float pos[3];
    float uv[2];
    float lm_uv[2];
    uint32_t color;
    float normal[3];
    uint32_t flags;
} vk_world_vertex_t;

typedef struct {
    float time;
    float refraction_scale;
    uint32_t effects_enabled;
    uint32_t refraction_enabled;
    float sky_axis[3][4];
} vk_world_frame_vertex_t;

_Static_assert(sizeof(vk_world_frame_vertex_t) == 64,
               "world animation frame layout must match the Vulkan vertex bindings");

typedef struct {
    VkDescriptorSet descriptor_set;
    qhandle_t texture_handle;
    uint32_t flags;
    uint32_t vertex_flags;
    int32_t unlit_head;
    int32_t unlit_tail;
    int32_t lit_head;
    int32_t lit_tail;
} vk_world_material_t;

typedef struct {
    uint32_t first_vertex;
    uint32_t num_verts;
    uint32_t num_indices;
    uint32_t first_subdiv_index;
    uint32_t subdiv_index_count;
    uint32_t material_id;
    uint32_t flags;
    uint32_t vertex_flags;
    vec3_t center;
    vec3_t mins;
    vec3_t maxs;
    float normal_z;
    uint8_t liquid_kind;
    int32_t next_visible;
    uint32_t reflect_drawframe;
} vk_world_face_info_t;

enum {
    VK_REFLECT_CAND_MIRROR = 1u << 0,
    VK_REFLECT_CAND_PORTAL = 1u << 1,
    VK_REFLECT_CAND_CAMERA = 1u << 2,
    VK_REFLECT_CAND_WATER  = 1u << 3,
};

typedef struct {
    int32_t face_index;
    uint8_t kind_mask;
} vk_world_reflect_cand_t;

typedef struct {
    uint32_t first_index;
    uint32_t index_count;
    VkDescriptorSet descriptor_set;
    uint32_t flags;
    uint32_t vertex_flags;
    bool has_dlights;
} vk_world_draw_run_t;

typedef struct {
    const kmq2_skin_script_t *sc;
    qhandle_t anim_handles[KMQ2_SCRIPT_MAX_ANIM_FRAMES];
    VkDescriptorSet anim_sets[KMQ2_SCRIPT_MAX_ANIM_FRAMES];
    int anim_count;
    qhandle_t glow_handle;
    VkDescriptorSet glow_set;
    qhandle_t detail_handle;
    VkDescriptorSet detail_set;
    qhandle_t env_handle;
    VkDescriptorSet env_set;
} vk_world_mat_script_t;

typedef enum {
    VK_WORLD_SCRIPT_PIPE_OPAQUE = 0,
    VK_WORLD_SCRIPT_PIPE_CUTOUT,
    VK_WORLD_SCRIPT_PIPE_ALPHA,
    VK_WORLD_SCRIPT_PIPE_ADD,
    VK_WORLD_SCRIPT_PIPE_MOD2X,
} vk_world_script_pipe_t;

typedef struct {
    uint32_t first_vertex;
    uint32_t vertex_count;
    VkDescriptorSet descriptor_set;
    vk_world_script_pipe_t pipe_kind;
    bool depth_bias;
    bool reflect_opaque;
} vk_world_script_draw_t;

typedef struct vk_world_face_lightmap_s vk_world_face_lightmap_t;

enum {
    VK_WORLD_VERTEX_WARP = BIT(0),
    VK_WORLD_VERTEX_FULLBRIGHT = BIT(1),
    VK_WORLD_VERTEX_ALPHATEST = BIT(2),
    VK_WORLD_VERTEX_FLOWING = BIT(3),
    VK_WORLD_VERTEX_LIGHTMAPPED = BIT(4),
    VK_WORLD_VERTEX_INTENSITY = BIT(5),
    VK_WORLD_VERTEX_GLOWMAP = BIT(6),
    VK_WORLD_VERTEX_SKY = BIT(7),
    VK_WORLD_VERTEX_UNDERWATER = BIT(8),
    VK_WORLD_VERTEX_REFLECT = BIT(9),
    VK_WORLD_VERTEX_LIQUID_SLIME = BIT(10),
    VK_WORLD_VERTEX_LIQUID_LAVA = BIT(11),
    VK_WORLD_VERTEX_SCROLL_Y = BIT(12),
    VK_WORLD_VERTEX_SCROLL_FLIP = BIT(13),
    VK_WORLD_VERTEX_LIQUID_BLOOD = BIT(14),
    VK_WORLD_VERTEX_LIQUID_TELE = BIT(15),
    VK_WORLD_VERTEX_WATERFALL = BIT(16),
};

enum {
    VK_WORLD_BATCH_ALPHA = BIT(0),
    VK_WORLD_BATCH_SKY = BIT(1),
    // A bloom extract replay needs only batches whose material has a
    // lightmapped glow companion; all other material emissions are zero.
    VK_WORLD_BATCH_BLOOM_EMISSION = BIT(2),
};

enum {
    VK_WORLD_SKY_FACE_COUNT = 6,
    VK_WORLD_SKY_VERTS_PER_FACE = 6,
    VK_WORLD_SKY_TOTAL_VERTS = VK_WORLD_SKY_FACE_COUNT * VK_WORLD_SKY_VERTS_PER_FACE,
    VK_WORLD_MAX_LIGHTMAP_EXTENT = 513,
};

// 1 = s, 2 = t, 3 = size
static const int8_t vk_world_sky_st_to_vec[VK_WORLD_SKY_FACE_COUNT][3] = {
    { 3, -1, 2 },
    { -3, 1, 2 },
    { 1, 3, 2 },
    { -1, -3, 2 },
    { -2, -1, 3 },
    { 2, -1, -3 },
};

typedef struct {
    vk_context_t *ctx;
    bool initialized;
    bool swapchain_ready;

    bsp_t *bsp;
    char map_name[MAX_QPATH];

    VkPipelineLayout pipeline_layout;
    VkPipeline pipeline_opaque;
    VkPipeline pipeline_cutout;
    VkPipeline pipeline_liquid_opaque;
    VkPipeline pipeline_liquid_alpha;
    VkPipeline pipeline_deferred_caustics;
    VkPipeline pipeline_lava_haze;
    VkPipeline pipeline_vol_composite;
    VkPipeline pipeline_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_cutout_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_alpha_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_liquid_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_liquid_alpha_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    bool shadow_spec_attempted[VK_SHADOW_FILTER_SPEC_COUNT];
    int base_shadow_filter_spec;
    bool lightmap_debug_attempted;
    bool deferred_caustics_attempted;
    bool lava_haze_attempted;
    bool vol_composite_attempted;
    bool liquid_pipes_attempted;
    bool depth_prepass_attempted;
    bool fast_lit_glowmap_attempted;
    bool texture_replace_attempted;
    bool sky_fallback_attempted;
    bool bloom_extract_attempted;
    bool mdi_pipes_attempted;
    bool mdi_cull_pipe_attempted;
    bool upload_batch_active;
    VkCommandBuffer upload_batch_cmd;
    VkBuffer upload_batch_stagings[16];
    VkDeviceMemory upload_batch_mems[16];
    void *upload_batch_maps[16];
    uint32_t upload_batch_count;
    VkPipeline pipeline_depth_prepass;
    VkPipeline pipeline_lightmap_debug_opaque;
    VkPipeline pipeline_fast_lit_opaque;
    VkPipeline pipeline_fast_lit_no_fog_opaque;
    VkPipeline pipeline_fast_lit_glowmap_opaque;
    VkPipeline pipeline_fast_lit_glowmap_no_fog_opaque;
    VkPipeline pipeline_texture_replace_opaque;
    VkPipeline pipeline_texture_replace_no_fog_opaque;
    VkPipeline pipeline_bloom_extract;
    VkPipeline pipeline_alpha;
    VkPipeline pipeline_lightmap_debug_alpha;
    VkPipeline pipeline_sky;
    VkPipeline pipeline_sky_array;
    VkPipeline pipeline_sky_portal;

    VkBuffer vertex_buffer;
    VkDeviceMemory vertex_memory;
    size_t vertex_buffer_bytes;
    uint32_t vertex_count;
    vec3_t *showtris_positions;
    uint32_t showtris_position_count;
    vk_world_frame_buffer_t frame_buffers[VK_MAX_FRAMES_IN_FLIGHT];
    vk_world_material_t *materials;
    uint32_t material_count;
    vk_world_face_info_t *face_infos;
    uint32_t face_info_count;
    uint32_t *subdiv_indices;
    uint32_t subdiv_index_count;
    uint32_t total_world_indices;
    vk_world_draw_run_t *opaque_runs;
    uint32_t opaque_run_count;
    uint32_t opaque_run_capacity;
    vk_world_draw_run_t *reflect_runs;
    uint32_t reflect_run_count;
    uint32_t reflect_run_capacity;
    vk_world_draw_run_t *alpha_runs;
    uint32_t alpha_run_count;
    uint32_t alpha_run_capacity;
    uint32_t *visible_alpha_faces;
    uint32_t visible_alpha_count;
    uint32_t sky_first_index;
    uint32_t sky_index_count;
    int32_t visible_sky_head;
    int32_t visible_sky_tail;
    bool has_trans_warp;
    bool frame_has_trans_warp;
    bool frame_defer_opaque_warp;
    int frame_caustic_volume_count;
    bool frame_has_lava_haze;
    bool has_bloom_emission_map;
    bool visible_bloom_emission;
    unsigned visframe;
    unsigned drawframe;
    unsigned dlightframe;
    unsigned last_ground_drawframe;
    vec3_t last_ground_origin;
    lightpoint_t last_ground_point;
    bool last_ground_valid;
    unsigned bmodel_ent_drawframe;
    const refdef_t *bmodel_ent_fd;
    const entity_t *bmodel_ent_ptr;
    int bmodel_ent_num_entities;
    int bmodel_ent_count;
    bool bmodel_ent_overflow;
    uint16_t bmodel_ent_indices[MAX_ENTITIES];
    bool relight_weights_valid;
    unsigned relight_weights_drawframe;
    const refdef_t *relight_weights_fd;
    float relight_weights[MAX_LIGHTSTYLES];
    int viewcluster1;
    int viewcluster2;
    bool last_novis;
    bool dlights_marked;
    cplane_t frustum_planes[4];
    qhandle_t *texinfo_handles;
    VkDescriptorSet *texinfo_descriptor_sets;
    vec2_t *texinfo_inv_sizes;
    int texinfo_cache_count;
    qhandle_t lightmap_handle;
    VkDescriptorSet lightmap_descriptor_set;
    qhandle_t sky_lightmap_white_image;
    VkDescriptorSet sky_lightmap_white_set;
    /* REND-06: Lazy lit BSP-clipped decal atlas + transient per-frame VBOs. */
    qhandle_t decal_atlas_image;
    VkDescriptorSet decal_atlas_set;
    struct {
        VkBuffer vertex_buffer;
        VkDeviceMemory vertex_memory;
        void *vertex_mapped;
        uint32_t vertex_capacity;
    } decal_buffers[VK_MAX_FRAMES_IN_FLIGHT];
    /* REND-06: Single-bounce planar reflection state (zero cost when inactive). */
    bool has_reflect_faces;
    bool has_portal_faces;
    int *reflect_faces;
    int num_reflect_faces;
    bool reflect_active;
    bool reflect_is_mirror;
    uint32_t reflect_drawframe;
    vk_world_reflect_cand_t *reflect_candidates;
    uint32_t reflect_candidate_count;
    bool reflect_flip_cull;
    bool reflect_camera_valid;
    vec3_t reflect_cam_org;
    vec3_t reflect_cam_angles;
    float reflect_cam_fov_x;
    float reflect_cam_fov_y;
    r_portal_lru_pool_t portal_lru;
    bool portal_lru_init;
    uint64_t portal_lru_frame;
    bool monitor_proj_valid;
    const bsp_t *monitor_proj_bsp;
    int monitor_proj_face;
    vec3_t monitor_proj_src_origin;
    vec3_t monitor_proj_normal;
    float monitor_proj_dist;
    float monitor_proj_mat[16];
    VkExtent2D reflect_extent;
    cvar_t *cv_cel_steps;
    cvar_t *cv_liquid;
    cvar_t *cv_liquid_ripples;
    cvar_t *cv_depth_fade;
    cvar_t *cv_depth_fade_scale;
    renderer_world_push_t reflect_push;
    vec3_t reflect_vieworg;
    uint32_t reflect_sky_first_index;
    uint32_t reflect_sky_index_count;
    VkPipeline pipeline_reflect_opaque;
    VkPipeline pipeline_reflect_opaque_flip;
    VkPipeline pipeline_reflect_sky;
    VkPipeline pipeline_script_add;
    VkPipeline pipeline_script_mod2x;
    /* Q2CL-03: Generalized KMQuake2 world .script material state (lazy, zero-cost when unused). */
    vk_world_mat_script_t *mat_scripts;
    int num_mat_scripts;
    uint32_t *script_face_indices;
    uint32_t script_face_count;
    uint32_t script_face_capacity;
    bool script_has_alpha_faces;
    struct {
        VkBuffer vertex_buffer;
        VkDeviceMemory vertex_memory;
        void *vertex_mapped;
        uint32_t vertex_capacity;
    } script_buffers[2][VK_MAX_FRAMES_IN_FLIGHT];
    vk_world_script_draw_t *script_draws[2];
    uint32_t script_draw_capacity[2];
    uint32_t script_draw_count[2];
    uint32_t script_built_frame[2];
    vk_world_face_lightmap_t *face_lms;
    uint32_t *animated_lm_faces;
    uint32_t animated_lm_face_count;
    uint32_t *dirty_lm_faces;
    byte *lightmap_rgba;
    bool lightmap_is_hdr;
    int lightmap_atlas_size;
    int lightmap_built_shift;
    int lightmap_built_cap;
    float lightmap_built_sat;
    float style_cache[MAX_LIGHTSTYLES];
    bool style_cache_valid;

    /* PERF-08: GPU compute lightmap style compositor */
    struct {
        VkDescriptorSetLayout desc_layout;
        VkDescriptorPool desc_pool;
        VkPipelineLayout pipe_layout;
        VkPipeline pipe_ldr;
        VkPipeline pipe_hdr;

        VkBuffer face_ssbo;
        VkDeviceMemory face_memory;
        size_t face_bytes;
        VkBuffer luxel_ssbo;
        VkDeviceMemory luxel_memory;
        size_t luxel_bytes;

        struct {
            VkBuffer tile_buffer;
            VkDeviceMemory tile_memory;
            void *tile_mapped;
            size_t tile_bytes;
            VkBuffer params_buffer;
            VkDeviceMemory params_memory;
            void *params_mapped;
            VkDescriptorSet desc_set;
            uint32_t pending_tiles;
        } frames[VK_MAX_FRAMES_IN_FLIGHT];

        struct vk_gpu_lm_face_s {
            uint32_t atlas_x;
            uint32_t atlas_y;
            uint32_t width;
            uint32_t height;
            uint32_t luxel_offset;
            uint32_t num_styles_flags;
            uint32_t packed_styles;
            uint32_t pad;
        } *faces;
        uint32_t num_faces;
        uint32_t *animated_indices;
        uint32_t num_animated;
        bool pipelines_ready;
        bool map_ready;
    } gpu_lm;

    /* PERF-09: Descriptor-indexed bindless world MDI + GPU compute culling */
    struct {
        VkDescriptorSetLayout bindless_desc_layout;
        VkDescriptorSetLayout cull_desc_layout;
        VkDescriptorPool desc_pool;
        VkDescriptorSet bindless_desc_set;
        VkPipelineLayout graphics_pipe_layout;
        VkPipelineLayout cull_pipe_layout;
        VkPipeline cull_pipeline;
        VkPipeline pipeline;
        VkPipeline pipeline_fast_lit;
        VkPipeline pipeline_fast_lit_no_fog;
        VkPipeline pipeline_spec[VK_SHADOW_FILTER_SPEC_COUNT];

        VkBuffer static_index_buffer;
        VkDeviceMemory static_index_memory;
        VkBuffer surf_buffer;
        VkDeviceMemory surf_memory;
        size_t surf_bytes;

        struct {
            VkBuffer uniform_buffer;
            VkDeviceMemory uniform_memory;
            void *uniform_mapped;
            VkBuffer pvs_buffer;
            VkDeviceMemory pvs_memory;
            void *pvs_mapped;
            size_t pvs_bytes;
            VkBuffer cmd_buffer;
            VkDeviceMemory cmd_memory;
            void *cmd_mapped;
            size_t cmd_bytes;
            VkBuffer gpu_cmd_buffer;
            VkDeviceMemory gpu_cmd_memory;
            VkBuffer count_buffer;
            VkDeviceMemory count_memory;
            void *count_mapped;
            VkDescriptorSet cull_desc_set;
        } frames[VK_MAX_FRAMES_IN_FLIGHT];

        uint32_t *pvs_cpu;
        int32_t *face_to_surf;
        uint32_t *surf_mat_indices;
        uint32_t *surf_first_indices;
        uint32_t *surf_index_counts;
        uint32_t num_surfs;
        uint32_t pvs_words;
        uint32_t sampler_gen;

        bool infra_ready;
        bool map_ready;
        bool use_this_frame;
        bool frame_use_gpu_cull;
        bool frame_use_indirect_count;
        uint32_t frame_face_count;
        uint32_t frame_index_count;
        uint32_t frame_cpu_cmd_count;
    } mdi;

    qhandle_t sky_images[VK_WORLD_SKY_FACE_COUNT];
    VkDescriptorSet sky_descriptor_sets[VK_WORLD_SKY_FACE_COUNT];
    char sky_name[MAX_QPATH];
    uint64_t sky_fs_gen;
    bool sky_is_procedural;
    VkImage sky_array_image;
    VkDeviceMemory sky_array_memory;
    VkImageView sky_array_view;
    VkDescriptorSet sky_array_descriptor_set;
    vec3_t sky_axis;
    float sky_rotate;
    bool sky_autorotate;
    bool sky_enabled;
    char saved_stock_sky_name[MAX_QPATH];
    vec3_t saved_stock_sky_axis;
    float saved_stock_sky_rotate;
    bool saved_stock_sky_autorotate;
    bool saved_stock_sky_valid;

    VkBuffer sky_vertex_buffer;
    VkDeviceMemory sky_vertex_memory;
    size_t sky_vertex_buffer_bytes;
    uint32_t sky_vertex_count;
    bool sky_geometry_dirty;
    uint32_t sky_face_first_vertex[VK_WORLD_SKY_FACE_COUNT];
    uint32_t sky_face_vertex_count[VK_WORLD_SKY_FACE_COUNT];
    vec2_t sky_uv_inset[VK_WORLD_SKY_FACE_COUNT];
    float sky_world_size;

    const refdef_t *current_fd;
    renderer_world_push_t frame_push;
    bool frame_active;
    bool first_draw_logged;
    byte *world_face_mask;
} vk_world_state_t;

static vk_world_state_t vk_world;
static cvar_t *vk_lightmap_debug;
static cvar_t *vk_drawsky;
static cvar_t *vk_fastsky;
static cvar_t *vk_gl_dynamic;
static cvar_t *vk_gl_dlight_falloff;
static cvar_t *vk_gl_novis;
static cvar_t *vk_gl_lockpvs;
static cvar_t *vk_gl_cull_nodes;
static cvar_t *vk_r_overbright_bits;
static cvar_t *vk_r_overbright_bits_legacy;
static cvar_t *vk_shaders;
static cvar_t *vk_warp_refraction;
static cvar_t *vk_world_fast_lit;
static cvar_t *vk_world_fast_lit_no_fog;
static cvar_t *vk_world_texture_replace_specialization;
static cvar_t *vk_r_depth_prepass;
static cvar_t *vk_r_gpu_lightstyles;
static cvar_t *vk_r_parallel_pipelines;
static cvar_t *vk_r_mdi;
static cvar_t *vk_r_gpu_cull;

// Lighting gain cvars shared with the OpenGL renderer so both backends read
// the same archived configuration. The native Vulkan swapchain has no
// hardware gamma ramp, so identity_light is always 1.0 here and the full
// modulate value applies in the shaders/CPU paths.
static cvar_t *vk_gl_modulate;
static cvar_t *vk_gl_modulate_world;
static cvar_t *vk_gl_modulate_entities;
static cvar_t *vk_doublelight_entities;
static cvar_t *vk_gl_brightness;
static cvar_t *vk_r_lightmap_brightness;
static cvar_t *vk_gl_coloredlightmaps;
static cvar_t *vk_r_lightmap_saturation;
static cvar_t *vk_map_overbright_bits;
static cvar_t *vk_map_overbright_cap;
static cvar_t *vk_r_intensity;
static cvar_t *vk_intensity_legacy;
static cvar_t *vk_r_fullbright;
static cvar_t *vk_r_lightmap;
static cvar_t *vk_r_lightmap_nearest;
static cvar_t *vk_zfix;
static cvar_t *vk_r_caustics;
static cvar_t *vk_r_reflectivewater;
static cvar_t *vk_r_reflectivewater_scale;
static cvar_t *vk_r_lightgrid;
static cvar_t *vk_r_glowmap_intensity;

static void VK_World_RegisterIntensityCvars(void)
{
    vk_intensity_legacy = Cvar_Get("intensity", "1", 0);
    vk_r_intensity = Cvar_Get("r_intensity", vk_intensity_legacy->string,
                              CVAR_ARCHIVE);

    // Native Vulkan applies intensity in the receiver shaders, so neither
    // spelling requires a texture reload.
    vk_intensity_legacy->flags &= ~CVAR_FILES;
    vk_r_intensity->flags &= ~CVAR_FILES;

    R_CvarSync_Register(vk_r_intensity, vk_intensity_legacy, NULL);
}

static void VK_World_UnregisterIntensityCvars(void)
{
    R_CvarSync_Unregister(vk_r_intensity, vk_intensity_legacy);
}

static void VK_World_RegisterLightmapBrightnessCvars(void)
{
    vk_gl_brightness = Cvar_Get("gl_brightness", "0", 0);
    vk_r_lightmap_brightness =
        Cvar_Get("r_lightmap_brightness", vk_gl_brightness->string,
                 CVAR_ARCHIVE);

    R_CvarSync_Register(vk_r_lightmap_brightness, vk_gl_brightness, NULL);
}

static void VK_World_UnregisterLightmapBrightnessCvars(void)
{
    R_CvarSync_Unregister(vk_r_lightmap_brightness, vk_gl_brightness);
    vk_gl_brightness = NULL;
    vk_r_lightmap_brightness = NULL;
}

static void VK_World_LightmapSaturationChanged(cvar_t *self)
{
    (void)self;
    // Lightmap styles are rebuilt in the normal native update path. Marking
    // the cache invalid refreshes every resident atlas face next frame.
    vk_world.style_cache_valid = false;
}

static void VK_World_RegisterLightmapSaturationCvars(void)
{
    vk_gl_coloredlightmaps = Cvar_Get("gl_coloredlightmaps", "1", 0);
    vk_r_lightmap_saturation =
        Cvar_Get("r_lightmap_saturation", vk_gl_coloredlightmaps->string,
                 CVAR_ARCHIVE);

    R_CvarSync_Register(vk_r_lightmap_saturation, vk_gl_coloredlightmaps,
                        VK_World_LightmapSaturationChanged);
}

static void VK_World_UnregisterLightmapSaturationCvars(void)
{
    R_CvarSync_Unregister(vk_r_lightmap_saturation, vk_gl_coloredlightmaps);
    vk_gl_coloredlightmaps = NULL;
    vk_r_lightmap_saturation = NULL;
}

static inline bool VK_World_Check(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) {
        return true;
    }

    Com_SetLastError(va("Vulkan world %s failed: %d", what, (int)result));
    return false;
}

static bool VK_World_ArrayBytes(size_t count, size_t item_size, size_t *out_size,
                                const char *what)
{
    if (!out_size || (item_size && count > SIZE_MAX / item_size)) {
        Com_SetLastError(va("Vulkan world: %s allocation size overflow", what));
        return false;
    }

    *out_size = count * item_size;
    return true;
}

static bool VK_World_ImageBytes(int width, int height, size_t bytes_per_pixel,
                                size_t *out_size, const char *what)
{
    if (!out_size || width <= 0 || height <= 0 || !bytes_per_pixel) {
        Com_SetLastError(va("Vulkan world: %s invalid image dimensions", what));
        return false;
    }

    size_t pixels;
    if (!VK_World_ArrayBytes((size_t)width, (size_t)height, &pixels, what)) {
        return false;
    }

    return VK_World_ArrayBytes(pixels, bytes_per_pixel, out_size, what);
}

static void VK_World_ClearWorldFaceMask(void)
{
    free(vk_world.world_face_mask);
    vk_world.world_face_mask = NULL;
}

static bool VK_World_BuildWorldFaceMask(const bsp_t *bsp)
{
    VK_World_ClearWorldFaceMask();

    if (!bsp || bsp->numfaces <= 0 || bsp->nummodels < 1 || !bsp->models || !bsp->faces) {
        return false;
    }

    size_t mask_bytes;
    if (!VK_World_ArrayBytes((size_t)bsp->numfaces, sizeof(byte),
                             &mask_bytes, "world-face mask")) {
        return false;
    }

    byte *mask = calloc(1, mask_bytes);
    if (!mask) {
        Com_SetLastError("Vulkan world: out of memory for world-face mask");
        return false;
    }

    const mmodel_t *world_model = &bsp->models[0];
    bool world_range_valid = false;
    if (world_model->firstface && world_model->numfaces > 0) {
        ptrdiff_t first = world_model->firstface - bsp->faces;
        if (first >= 0 && first < bsp->numfaces) {
            int count = min(world_model->numfaces, bsp->numfaces - (int)first);
            if (count > 0) {
                memset(mask + first, 1, (size_t)count);
                world_range_valid = true;
            }
        }
    }

    if (!world_range_valid) {
        memset(mask, 1, mask_bytes);
    }

#if USE_DEBUG
    int inline_faces_cleared = 0;
#endif
    for (int i = 1; i < bsp->nummodels; i++) {
        const mmodel_t *inline_model = &bsp->models[i];
        if (!inline_model->firstface || inline_model->numfaces <= 0) {
            continue;
        }

        ptrdiff_t first = inline_model->firstface - bsp->faces;
        if (first < 0 || first >= bsp->numfaces) {
            continue;
        }

        int count = min(inline_model->numfaces, bsp->numfaces - (int)first);
        if (count <= 0) {
            continue;
        }
#if USE_DEBUG
        for (int j = 0; j < count; j++) {
            if (mask[first + j]) {
                inline_faces_cleared++;
            }
        }
#endif
        memset(mask + first, 0, (size_t)count);
    }

#if USE_DEBUG
    int world_faces = 0;
    for (int i = 0; i < bsp->numfaces; i++) {
        if (mask[i]) {
            world_faces++;
        }
    }

    Com_DPrintf("VK_World_BuildWorldFaceMask: total=%d world=%d inline_cleared=%d world_range_valid=%d\n",
                bsp->numfaces, world_faces, inline_faces_cleared, world_range_valid ? 1 : 0);
#endif

    vk_world.world_face_mask = mask;
    return true;
}

static inline bool VK_World_IsWorldFaceIndex(const bsp_t *bsp, int face_index)
{
    if (!bsp || face_index < 0 || face_index >= bsp->numfaces) {
        return false;
    }
    if (!vk_world.world_face_mask) {
        return true;
    }
    return vk_world.world_face_mask[face_index] != 0;
}

static void VK_World_DestroyVertexBuffer(void)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    VkDevice device = vk_world.ctx->device;

    if (vk_world.vertex_buffer) {
        VkBuffer buf = vk_world.vertex_buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, buf);
        vk_world.vertex_buffer = VK_NULL_HANDLE;
    }

    vk_world.vertex_memory = VK_NULL_HANDLE;

    vk_world.vertex_buffer_bytes = 0;
    vk_world.vertex_count = 0;
}

static void VK_World_ClearShowTrisPositions(void)
{
    free(vk_world.showtris_positions);
    vk_world.showtris_positions = NULL;
    vk_world.showtris_position_count = 0;
}

static bool VK_World_SetShowTrisPositions(const vk_world_vertex_t *vertices,
                                          uint32_t vertex_count,
                                          const vk_world_face_info_t *face_infos,
                                          uint32_t face_info_count,
                                          const uint32_t *subdiv_indices,
                                          uint32_t total_indices)
{
    VK_World_ClearShowTrisPositions();
    if (!vertices || !vertex_count || !face_infos || !face_info_count ||
        !total_indices) {
        return true;
    }

    size_t bytes;
    if (!VK_World_ArrayBytes((size_t)total_indices,
                             sizeof(*vk_world.showtris_positions), &bytes,
                             "show-tris positions")) {
        return false;
    }
    vec3_t *positions = malloc(bytes);
    if (!positions) {
        Com_SetLastError("Vulkan world: out of memory retaining show-tris positions");
        return false;
    }
    uint32_t out = 0;
    for (uint32_t f = 0; f < face_info_count; ++f) {
        const vk_world_face_info_t *info = &face_infos[f];
        if (info->material_id == UINT32_MAX || info->num_verts < 3) {
            continue;
        }
        if (info->subdiv_index_count >= 3 && subdiv_indices) {
            for (uint32_t k = 0; k < info->subdiv_index_count; ++k) {
                uint32_t vidx = subdiv_indices[info->first_subdiv_index + k];
                if (vidx < vertex_count && out < total_indices) {
                    VectorCopy(vertices[vidx].pos, positions[out]);
                    out++;
                }
            }
        } else {
            const uint32_t fv = info->first_vertex;
            for (uint32_t j = 1; j + 1 < info->num_verts; ++j) {
                VectorCopy(vertices[fv].pos, positions[out]);
                out++;
                VectorCopy(vertices[fv + j].pos, positions[out]);
                out++;
                VectorCopy(vertices[fv + j + 1].pos, positions[out]);
                out++;
            }
        }
    }
    vk_world.showtris_positions = positions;
    vk_world.showtris_position_count = out;
    return true;
}

static vk_world_frame_buffer_t *VK_World_CurrentFrameBuffer(void)
{
    if (!vk_world.ctx || !vk_world.ctx->frame_count ||
        vk_world.ctx->current_frame >= vk_world.ctx->frame_count) {
        return NULL;
    }
    return &vk_world.frame_buffers[vk_world.ctx->current_frame];
}

static void VK_World_DestroyFrameIndexBuffer(vk_world_frame_buffer_t *frame)
{
    if (!frame || !vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    VkDevice device = vk_world.ctx->device;
    frame->index_mapped = NULL;
    if (frame->index_buffer) {
        VkBuffer buf = frame->index_buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, buf);
        frame->index_buffer = VK_NULL_HANDLE;
    }
    frame->index_memory = VK_NULL_HANDLE;
    frame->index_capacity = 0;

    frame->reflect_index_mapped = NULL;
    if (frame->reflect_index_buffer) {
        VkBuffer rbuf = frame->reflect_index_buffer;
        vkDestroyBuffer(device, rbuf, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, rbuf);
        frame->reflect_index_buffer = VK_NULL_HANDLE;
    }
    frame->reflect_index_memory = VK_NULL_HANDLE;
    frame->reflect_index_capacity = 0;
}

static bool VK_World_EnsureReflectIndexBuffers(uint32_t needed_indices)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return false;
    }
    uint32_t cap = max(needed_indices, 1024u);
    VkDevice device = vk_world.ctx->device;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_world_frame_buffer_t *frame = &vk_world.frame_buffers[i];
        if (frame->reflect_index_buffer && frame->reflect_index_mapped &&
            frame->reflect_index_capacity >= cap) {
            continue;
        }
        frame->reflect_index_mapped = NULL;
        if (frame->reflect_index_buffer) {
            VkBuffer rbuf = frame->reflect_index_buffer;
            vkDestroyBuffer(device, rbuf, NULL);
            VK_Alloc_FreeBuffer(vk_world.ctx, rbuf);
            frame->reflect_index_buffer = VK_NULL_HANDLE;
        }
        frame->reflect_index_memory = VK_NULL_HANDLE;
        frame->reflect_index_capacity = 0;

        size_t bytes = 0;
        if (!VK_World_ArrayBytes((size_t)cap, sizeof(uint32_t), &bytes,
                                 "world reflection indices")) {
            return false;
        }
        VkBufferCreateInfo buffer_info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = bytes,
            .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (!VK_World_Check(vkCreateBuffer(device, &buffer_info, NULL,
                                            &frame->reflect_index_buffer),
                            "vkCreateBuffer(world reflection indices)")) {
            return false;
        }
        void *mapped = NULL;
        if (!VK_Alloc_BindBufferTracked(
                vk_world.ctx, frame->reflect_index_buffer,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &frame->reflect_index_memory, &mapped, "world reflection indices")) {
            VkBuffer rbuf = frame->reflect_index_buffer;
            vkDestroyBuffer(device, rbuf, NULL);
            VK_Alloc_FreeBuffer(vk_world.ctx, rbuf);
            frame->reflect_index_buffer = VK_NULL_HANDLE;
            frame->reflect_index_memory = VK_NULL_HANDLE;
            return false;
        }
        frame->reflect_index_mapped = (uint32_t *)mapped;
        frame->reflect_index_capacity = cap;
    }
    return true;
}

static bool VK_World_EnsureFrameIndexBuffers(uint32_t needed_indices)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return false;
    }
    uint32_t cap = max(needed_indices, 1024u);
    VkDevice device = vk_world.ctx->device;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_world_frame_buffer_t *frame = &vk_world.frame_buffers[i];
        if (frame->index_buffer && frame->index_mapped &&
            frame->index_capacity >= cap) {
            continue;
        }
        VK_World_DestroyFrameIndexBuffer(frame);

        size_t bytes = 0;
        if (!VK_World_ArrayBytes((size_t)cap, sizeof(uint32_t), &bytes,
                                 "world visible indices")) {
            return false;
        }
        VkBufferCreateInfo buffer_info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = bytes,
            .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (!VK_World_Check(vkCreateBuffer(device, &buffer_info, NULL,
                                            &frame->index_buffer),
                            "vkCreateBuffer(world visible indices)")) {
            return false;
        }
        void *mapped = NULL;
        if (!VK_Alloc_BindBufferTracked(
                vk_world.ctx, frame->index_buffer,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &frame->index_memory, &mapped, "world visible indices")) {
            VK_World_DestroyFrameIndexBuffer(frame);
            return false;
        }
        frame->index_mapped = (uint32_t *)mapped;
        frame->index_capacity = cap;
    }
    return true;
}

static void VK_World_DestroyFrameVertexBuffer(vk_world_frame_buffer_t *frame)
{
    if (!frame || !vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    VK_World_DestroyFrameIndexBuffer(frame);

    VkDevice device = vk_world.ctx->device;

    frame->vertex_mapped = NULL;

    if (frame->vertex_buffer) {
        VkBuffer buf = frame->vertex_buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, buf);
        frame->vertex_buffer = VK_NULL_HANDLE;
    }

    frame->vertex_memory = VK_NULL_HANDLE;
}

static void VK_World_DestroySkyVertexBuffer(void)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    VkDevice device = vk_world.ctx->device;

    if (vk_world.sky_vertex_buffer) {
        VkBuffer buf = vk_world.sky_vertex_buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, buf);
        vk_world.sky_vertex_buffer = VK_NULL_HANDLE;
    }

    vk_world.sky_vertex_memory = VK_NULL_HANDLE;

    vk_world.sky_vertex_buffer_bytes = 0;
    vk_world.sky_vertex_count = 0;
}

static void VK_World_DestroySkyTextureArray(void)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    VkDevice device = vk_world.ctx->device;
    VK_UI_DestroyExternalImageDescriptor(&vk_world.sky_array_descriptor_set);
    if (vk_world.sky_array_view) {
        vkDestroyImageView(device, vk_world.sky_array_view, NULL);
        vk_world.sky_array_view = VK_NULL_HANDLE;
    }
    if (vk_world.sky_array_image) {
        VkImage img = vk_world.sky_array_image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_world.ctx, img);
        vk_world.sky_array_image = VK_NULL_HANDLE;
    }
    vk_world.sky_array_memory = VK_NULL_HANDLE;
}

static bool VK_World_CreateVertexBuffer(size_t size)
{
    VkDevice device = vk_world.ctx->device;

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    if (!VK_World_Check(vkCreateBuffer(device, &buffer_info, NULL, &vk_world.vertex_buffer),
                        "vkCreateBuffer")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_world.ctx, vk_world.vertex_buffer,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    &vk_world.vertex_memory, NULL,
                                    "world vertices")) {
        vkDestroyBuffer(device, vk_world.vertex_buffer, NULL);
        vk_world.vertex_buffer = VK_NULL_HANDLE;
        vk_world.vertex_memory = VK_NULL_HANDLE;
        return false;
    }

    vk_world.vertex_buffer_bytes = size;
    return true;
}

static void VK_World_DestroyStagingBuffer(VkBuffer *buffer,
                                          VkDeviceMemory *memory,
                                          void **mapped)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    VkDevice device = vk_world.ctx->device;
    if (mapped) {
        *mapped = NULL;
    }
    if (*buffer) {
        VkBuffer buf = *buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, buf);
        *buffer = VK_NULL_HANDLE;
    }
    if (memory) {
        *memory = VK_NULL_HANDLE;
    }
}

static bool VK_World_CreateStagingBuffer(size_t size, VkBuffer *out_buffer,
                                         VkDeviceMemory *out_memory,
                                         void **out_mapped)
{
    *out_buffer = VK_NULL_HANDLE;
    *out_memory = VK_NULL_HANDLE;
    *out_mapped = NULL;

    VkDevice device = vk_world.ctx->device;
    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_World_Check(vkCreateBuffer(device, &buffer_info, NULL, out_buffer),
                        "vkCreateBuffer(world staging)")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_world.ctx, *out_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    out_memory, out_mapped,
                                    "world staging")) {
        VK_World_DestroyStagingBuffer(out_buffer, out_memory, out_mapped);
        return false;
    }
    return true;
}

static bool VK_World_CopyBufferRegionsEx(VkBuffer source, VkBuffer destination,
                                         const VkBufferCopy *copies,
                                         uint32_t copy_count, VkDeviceSize size,
                                         VkAccessFlags dst_access,
                                         VkPipelineStageFlags dst_stage,
                                         const char *label)
{
    vk_context_t *ctx = vk_world.ctx;
    if (!ctx || !source || !destination || !copies || !copy_count || !size) {
        Com_SetLastError("Vulkan world: invalid static vertex copy request");
        return false;
    }
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (!VK_World_Check(vkAllocateCommandBuffers(ctx->device, &alloc_info,
                                                  &command_buffer), label)) {
        return false;
    }

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (!VK_World_Check(vkBeginCommandBuffer(command_buffer, &begin_info),
                        label)) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &command_buffer);
        return false;
    }

    vkCmdCopyBuffer(command_buffer, source, destination, copy_count, copies);
    const VkBufferMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = dst_access,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = destination,
        .size = size,
    };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         dst_stage, 0, 0, NULL, 1,
                         &barrier, 0, NULL);

    if (!VK_World_Check(vkEndCommandBuffer(command_buffer),
                        label)) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &command_buffer);
        return false;
    }

    const VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,
    };
    const bool submitted = VK_World_Check(
        vkQueueSubmit(ctx->graphics_queue, 1, &submit_info, VK_NULL_HANDLE),
        label);
    const bool completed = submitted && VK_World_Check(
        vkQueueWaitIdle(ctx->graphics_queue), label);
    vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &command_buffer);
    return completed;
}

static bool VK_World_CopyBufferRegions(VkBuffer source, VkBuffer destination,
                                       const VkBufferCopy *copies,
                                       uint32_t copy_count, VkDeviceSize size,
                                       const char *label)
{
    return VK_World_CopyBufferRegionsEx(source, destination, copies, copy_count, size,
                                        VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
                                        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, label);
}

static bool VK_World_CopyStagingToVertexBuffer(VkBuffer staging, VkBuffer destination,
                                               size_t size, const char *label)
{
    const VkBufferCopy copy = { .size = size };
    return VK_World_CopyBufferRegions(staging, destination, &copy, 1, size,
                                      label);
}

static bool VK_World_CopyStagingToBuffer(VkBuffer staging, VkBuffer destination,
                                         size_t size, VkAccessFlags dst_access,
                                         VkPipelineStageFlags dst_stage,
                                         const char *label)
{
    const VkBufferCopy copy = { .size = size };
    return VK_World_CopyBufferRegionsEx(staging, destination, &copy, 1, size,
                                        dst_access, dst_stage, label);
}

static bool VK_World_CreateFrameVertexBuffer(vk_world_frame_buffer_t *frame)
{
    if (!frame) {
        return false;
    }
    VkDevice device = vk_world.ctx->device;
    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = sizeof(vk_world_frame_vertex_t),
        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    if (!VK_World_Check(vkCreateBuffer(device, &buffer_info, NULL,
                                        &frame->vertex_buffer),
                        "vkCreateBuffer(world animation frame)")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_world.ctx, frame->vertex_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->vertex_memory, &frame->vertex_mapped,
                                    "world animation frame")) {
        VK_World_DestroyFrameVertexBuffer(frame);
        return false;
    }

    return true;
}

static void VK_World_DestroyStagingBuffer(VkBuffer *buffer,
                                          VkDeviceMemory *memory,
                                          void **mapped);

static void VK_World_BeginUploadBatch(void)
{
    vk_context_t *ctx = vk_world.ctx;
    if (!ctx || !ctx->device || !ctx->command_pool || vk_world.upload_batch_active) {
        return;
    }
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (vkAllocateCommandBuffers(ctx->device, &ai, &cmd) != VK_SUCCESS) {
        return;
    }
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
        return;
    }
    vk_world.upload_batch_cmd = cmd;
    vk_world.upload_batch_count = 0;
    vk_world.upload_batch_active = true;
}

static bool VK_World_EndUploadBatch(bool submit)
{
    if (!vk_world.upload_batch_active) {
        return true;
    }
    vk_context_t *ctx = vk_world.ctx;
    VkCommandBuffer cmd = vk_world.upload_batch_cmd;
    vk_world.upload_batch_cmd = VK_NULL_HANDLE;
    vk_world.upload_batch_active = false;

    bool ok = true;
    if (cmd && ctx && ctx->device) {
        if (vkEndCommandBuffer(cmd) == VK_SUCCESS && submit && vk_world.upload_batch_count > 0) {
            const VkSubmitInfo si = {
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .commandBufferCount = 1,
                .pCommandBuffers = &cmd,
            };
            ok = VK_World_Check(vkQueueSubmit(ctx->graphics_queue, 1, &si, VK_NULL_HANDLE),
                                "world batched static upload") &&
                 VK_World_Check(vkQueueWaitIdle(ctx->graphics_queue),
                                "world batched static upload wait");
        }
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
    }
    for (uint32_t i = 0; i < vk_world.upload_batch_count; ++i) {
        VK_World_DestroyStagingBuffer(&vk_world.upload_batch_stagings[i],
                                      &vk_world.upload_batch_mems[i],
                                      &vk_world.upload_batch_maps[i]);
    }
    vk_world.upload_batch_count = 0;
    return ok;
}

static bool VK_World_CopyStagingToBufferOwned(VkBuffer *staging,
                                              VkDeviceMemory *staging_mem,
                                              void **staging_mapped,
                                              VkBuffer destination, size_t size,
                                              VkAccessFlags dst_access,
                                              VkPipelineStageFlags dst_stage,
                                              const char *label)
{
    if (vk_world.upload_batch_active && vk_world.upload_batch_cmd &&
        vk_world.upload_batch_count < q_countof(vk_world.upload_batch_stagings)) {
        const VkBufferCopy copy = { .size = size };
        vkCmdCopyBuffer(vk_world.upload_batch_cmd, *staging, destination, 1, &copy);
        const VkBufferMemoryBarrier barrier = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = dst_access,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = destination,
            .size = size,
        };
        vkCmdPipelineBarrier(vk_world.upload_batch_cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             dst_stage, 0, 0, NULL, 1, &barrier, 0, NULL);
        const uint32_t idx = vk_world.upload_batch_count++;
        vk_world.upload_batch_stagings[idx] = *staging;
        vk_world.upload_batch_mems[idx] = *staging_mem;
        vk_world.upload_batch_maps[idx] = *staging_mapped;
        *staging = VK_NULL_HANDLE;
        *staging_mem = VK_NULL_HANDLE;
        *staging_mapped = NULL;
        return true;
    }
    bool ok = VK_World_CopyStagingToBuffer(*staging, destination, size,
                                           dst_access, dst_stage, label);
    VK_World_DestroyStagingBuffer(staging, staging_mem, staging_mapped);
    return ok;
}

static bool VK_World_UploadVertices(const vk_world_vertex_t *vertices, uint32_t vertex_count)
{
    VK_World_DestroyVertexBuffer();

    if (!vertices || !vertex_count) {
        return true;
    }

    size_t bytes;
    if (!VK_World_ArrayBytes((size_t)vertex_count, sizeof(*vertices),
                             &bytes, "vertex upload")) {
        return false;
    }

    if (!VK_World_CreateVertexBuffer(bytes)) {
        return false;
    }

    VkBuffer staging_buffer = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *staging_mapped = NULL;
    if (!VK_World_CreateStagingBuffer(bytes, &staging_buffer, &staging_memory,
                                      &staging_mapped)) {
        VK_World_DestroyVertexBuffer();
        return false;
    }

    memcpy(staging_mapped, vertices, bytes);
    if (!VK_World_CopyStagingToBufferOwned(&staging_buffer, &staging_memory,
                                           &staging_mapped, vk_world.vertex_buffer,
                                           bytes, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
                                           VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                                           "world vertex upload")) {
        VK_World_DestroyStagingBuffer(&staging_buffer, &staging_memory,
                                      &staging_mapped);
        VK_World_DestroyVertexBuffer();
        return false;
    }
    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_WORLD, bytes);

    vk_world.vertex_count = vertex_count;
    return true;
}

static bool VK_World_UploadSkyVertices(const vk_world_vertex_t *vertices, uint32_t vertex_count)
{
    if (!vertices || !vertex_count) {
        VK_World_DestroySkyVertexBuffer();
        return true;
    }

    size_t bytes;
    if (!VK_World_ArrayBytes((size_t)vertex_count, sizeof(*vertices),
                             &bytes, "sky vertex upload")) {
        return false;
    }

    VK_World_DestroySkyVertexBuffer();

    VkDevice device = vk_world.ctx->device;

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = bytes,
        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    if (!VK_World_Check(vkCreateBuffer(device, &buffer_info, NULL, &vk_world.sky_vertex_buffer),
                        "vkCreateBuffer(sky)")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_world.ctx, vk_world.sky_vertex_buffer,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    &vk_world.sky_vertex_memory, NULL,
                                    "sky vertices")) {
        VK_World_DestroySkyVertexBuffer();
        return false;
    }

    VkBuffer staging_buffer = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *staging_mapped = NULL;
    if (!VK_World_CreateStagingBuffer(bytes, &staging_buffer, &staging_memory,
                                      &staging_mapped)) {
        VK_World_DestroySkyVertexBuffer();
        return false;
    }

    memcpy(staging_mapped, vertices, bytes);
    if (!VK_World_CopyStagingToVertexBuffer(staging_buffer, vk_world.sky_vertex_buffer,
                                            bytes, "world static sky upload")) {
        VK_World_DestroyStagingBuffer(&staging_buffer, &staging_memory, &staging_mapped);
        VK_World_DestroySkyVertexBuffer();
        return false;
    }
    VK_World_DestroyStagingBuffer(&staging_buffer, &staging_memory, &staging_mapped);
    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_WORLD, bytes);

    vk_world.sky_vertex_buffer_bytes = bytes;
    vk_world.sky_vertex_count = vertex_count;
    return true;
}

static bool VK_World_CreateSkyTextureArray(void)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        return false;
    }
    (void)VK_UI_DrainUploadBatch();

    VkImage source_images[VK_WORLD_SKY_FACE_COUNT] = { VK_NULL_HANDLE };
    // A transfer copies the encoded texels. Preserve the source format so
    // sampling the array performs the same sRGB decode as the six faces.
    VkFormat format = VK_FORMAT_UNDEFINED;
    int width = 0;
    int height = 0;
    for (int face = 0; face < VK_WORLD_SKY_FACE_COUNT; face++) {
        qhandle_t image = vk_world.sky_images[face];
        int face_width = 0;
        int face_height = 0;
        const VkFormat face_format = VK_UI_GetImageFormat(image);
        source_images[face] = VK_UI_GetImage(image);
        VK_UI_GetUploadSize(&face_width, &face_height, image);
        if (!source_images[face] || face_width <= 0 || face_height <= 0 ||
            face_format == VK_FORMAT_UNDEFINED ||
            (face && (face_width != width || face_height != height || face_format != format))) {
            return false;
        }
        for (int previous = 0; previous < face; previous++) {
            if (source_images[previous] == source_images[face]) {
                return false;
            }
        }
        format = face_format;
        width = face_width;
        height = face_height;
    }

    VK_World_DestroySkyTextureArray();
    VkDevice device = vk_world.ctx->device;
    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = { .width = (uint32_t)width, .height = (uint32_t)height, .depth = 1 },
        .mipLevels = 1,
        .arrayLayers = VK_WORLD_SKY_FACE_COUNT,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_World_Check(vkCreateImage(device, &image_info, NULL, &vk_world.sky_array_image),
                        "vkCreateImage(sky array)")) {
        return false;
    }

    if (!VK_Alloc_BindImageTracked(vk_world.ctx, vk_world.sky_array_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &vk_world.sky_array_memory,
                                   "sky array")) {
        VK_World_DestroySkyTextureArray();
        return false;
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = vk_world.sky_array_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        .format = image_info.format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = VK_WORLD_SKY_FACE_COUNT,
        },
    };
    if (!VK_World_Check(vkCreateImageView(device, &view_info, NULL, &vk_world.sky_array_view),
                        "vkCreateImageView(sky array)")) {
        VK_World_DestroySkyTextureArray();
        return false;
    }

    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo command_alloc = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk_world.ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (!VK_World_Check(vkAllocateCommandBuffers(device, &command_alloc, &command_buffer),
                        "vkAllocateCommandBuffers(sky array)")) {
        VK_World_DestroySkyTextureArray();
        return false;
    }

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (!VK_World_Check(vkBeginCommandBuffer(command_buffer, &begin_info),
                        "vkBeginCommandBuffer(sky array)")) {
        vkFreeCommandBuffers(device, vk_world.ctx->command_pool, 1, &command_buffer);
        VK_World_DestroySkyTextureArray();
        return false;
    }

    VkImageMemoryBarrier barriers[VK_WORLD_SKY_FACE_COUNT + 1] = { 0 };
    for (int face = 0; face < VK_WORLD_SKY_FACE_COUNT; face++) {
        barriers[face] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = source_images[face],
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
        };
    }
    barriers[VK_WORLD_SKY_FACE_COUNT] = (VkImageMemoryBarrier){
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk_world.sky_array_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = 1,
            .layerCount = VK_WORLD_SKY_FACE_COUNT,
        },
    };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                         q_countof(barriers), barriers);

    for (int face = 0; face < VK_WORLD_SKY_FACE_COUNT; face++) {
        VkImageCopy copy = {
            .srcSubresource = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1 },
            .dstSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseArrayLayer = (uint32_t)face,
                .layerCount = 1,
            },
            .extent = { .width = (uint32_t)width, .height = (uint32_t)height, .depth = 1 },
        };
        vkCmdCopyImage(command_buffer, source_images[face], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       vk_world.sky_array_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }

    for (int face = 0; face < VK_WORLD_SKY_FACE_COUNT; face++) {
        barriers[face].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barriers[face].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barriers[face].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barriers[face].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    barriers[VK_WORLD_SKY_FACE_COUNT].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[VK_WORLD_SKY_FACE_COUNT].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barriers[VK_WORLD_SKY_FACE_COUNT].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[VK_WORLD_SKY_FACE_COUNT].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL,
                         q_countof(barriers), barriers);

    if (!VK_World_Check(vkEndCommandBuffer(command_buffer), "vkEndCommandBuffer(sky array)")) {
        vkFreeCommandBuffers(device, vk_world.ctx->command_pool, 1, &command_buffer);
        VK_World_DestroySkyTextureArray();
        return false;
    }
    const VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &command_buffer,
    };
    const bool copied = VK_World_Check(vkQueueSubmit(vk_world.ctx->graphics_queue, 1,
                                                     &submit_info, VK_NULL_HANDLE),
                                       "vkQueueSubmit(sky array)") &&
                        VK_World_Check(vkQueueWaitIdle(vk_world.ctx->graphics_queue),
                                       "vkQueueWaitIdle(sky array)");
    vkFreeCommandBuffers(device, vk_world.ctx->command_pool, 1, &command_buffer);
    if (!copied) {
        VK_World_DestroySkyTextureArray();
        return false;
    }

    vk_world.sky_array_descriptor_set = VK_UI_CreateExternalImageDescriptor(
        vk_world.sky_array_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!vk_world.sky_array_descriptor_set) {
        VK_World_DestroySkyTextureArray();
        return false;
    }
    return true;
}

static void VK_World_ClearBatches(void)
{
    free(vk_world.materials);
    vk_world.materials = NULL;
    vk_world.material_count = 0;
    free(vk_world.face_infos);
    vk_world.face_infos = NULL;
    vk_world.face_info_count = 0;
    free(vk_world.subdiv_indices);
    vk_world.subdiv_indices = NULL;
    vk_world.subdiv_index_count = 0;
    vk_world.total_world_indices = 0;
    free(vk_world.opaque_runs);
    vk_world.opaque_runs = NULL;
    vk_world.opaque_run_count = 0;
    vk_world.opaque_run_capacity = 0;
    free(vk_world.reflect_candidates);
    vk_world.reflect_candidates = NULL;
    vk_world.reflect_candidate_count = 0;
    free(vk_world.reflect_runs);
    vk_world.reflect_runs = NULL;
    vk_world.reflect_run_count = 0;
    vk_world.reflect_sky_first_index = 0;
    vk_world.reflect_sky_index_count = 0;
    vk_world.reflect_run_capacity = 0;
    if (vk_world.portal_lru_init) {
        R_Portals_LruReset(&vk_world.portal_lru);
    }
    free(vk_world.alpha_runs);
    vk_world.alpha_runs = NULL;
    vk_world.alpha_run_count = 0;
    vk_world.alpha_run_capacity = 0;
    free(vk_world.visible_alpha_faces);
    vk_world.visible_alpha_faces = NULL;
    vk_world.visible_alpha_count = 0;
    vk_world.sky_first_index = 0;
    vk_world.sky_index_count = 0;
    vk_world.visible_sky_head = -1;
    vk_world.visible_sky_tail = -1;
    vk_world.has_trans_warp = false;
    vk_world.has_bloom_emission_map = false;
    vk_world.visible_bloom_emission = false;
    vk_world.viewcluster1 = -2;
    vk_world.viewcluster2 = -2;
    free(vk_world.texinfo_handles);
    vk_world.texinfo_handles = NULL;
    free(vk_world.texinfo_descriptor_sets);
    vk_world.texinfo_descriptor_sets = NULL;
    free(vk_world.texinfo_inv_sizes);
    vk_world.texinfo_inv_sizes = NULL;
    vk_world.texinfo_cache_count = 0;
}

static void VK_World_ClearScripted(void)
{
    free(vk_world.mat_scripts);
    vk_world.mat_scripts = NULL;
    vk_world.num_mat_scripts = 0;
    free(vk_world.script_face_indices);
    vk_world.script_face_indices = NULL;
    vk_world.script_face_count = 0;
    vk_world.script_face_capacity = 0;
    vk_world.script_has_alpha_faces = false;
}

static bool VK_World_TexNeedsDynamicScript(int tex_index)
{
    if (!vk_world.mat_scripts || tex_index < 0 || tex_index >= vk_world.num_mat_scripts) {
        return false;
    }
    const vk_world_mat_script_t *ms = &vk_world.mat_scripts[tex_index];
    const kmq2_skin_script_t *sc = ms->sc;
    if (!sc) {
        return false;
    }
    return ms->anim_count > 0 ||
           sc->has_tcmod_scroll || sc->has_tcmod_rotate ||
           sc->has_tcmod_scale || sc->has_tcmod_stretch ||
           sc->blend_add || sc->nodiffuse || sc->twosided ||
           ms->detail_set != VK_NULL_HANDLE ||
           ms->glow_set != VK_NULL_HANDLE ||
           (sc->envmap > 0.0f && ms->env_set != VK_NULL_HANDLE);
}

static void VK_World_InitScriptedMaterials(bsp_t *bsp)
{
    VK_World_ClearScripted();
    if (!bsp || bsp->numtexinfo <= 0) {
        return;
    }
    for (int ti = 0; ti < bsp->numtexinfo; ++ti) {
        bsp->texinfo[ti].kmq2_script = NULL;
    }
    Kmq2Script_LoadWorldScripts();
    for (int ti = 0; ti < bsp->numtexinfo; ++ti) {
        mtexinfo_t *tinfo = &bsp->texinfo[ti];
        const kmq2_skin_script_t *sc = Kmq2Script_FindWorldMaterial(tinfo->name);
        if (!sc) {
            continue;
        }
        tinfo->kmq2_script = sc;
        if (sc->nodraw) {
            tinfo->draw_flags |= SURF_NODRAW;
        }
        if (sc->alphatest) {
            tinfo->draw_flags |= SURF_ALPHATEST;
        }
        if (sc->has_tcmod_turb) {
            tinfo->draw_flags |= SURF_WARP;
        }
        if ((sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f) &&
            !(tinfo->draw_flags & SURF_TRANS_MASK)) {
            tinfo->draw_flags |= (sc->alpha <= 0.5f) ? SURF_TRANS33 : SURF_TRANS66;
        }
        if (!vk_world.mat_scripts) {
            vk_world.mat_scripts = calloc((size_t)bsp->numtexinfo,
                                          sizeof(*vk_world.mat_scripts));
            if (!vk_world.mat_scripts) {
                continue;
            }
            vk_world.num_mat_scripts = bsp->numtexinfo;
        }
        vk_world_mat_script_t *ms = &vk_world.mat_scripts[ti];
        ms->sc = sc;
        for (int a = 0; a < sc->anim_count && a < KMQ2_SCRIPT_MAX_ANIM_FRAMES; ++a) {
            qhandle_t h = VK_UI_RegisterImage(sc->anim_images[a], IT_WALL,
                                              IF_REPEAT | IF_OPTIONAL);
            VkDescriptorSet ds = h ? VK_UI_GetDescriptorSetForImage(h) : VK_NULL_HANDLE;
            if (h && ds) {
                ms->anim_handles[ms->anim_count] = h;
                ms->anim_sets[ms->anim_count] = ds;
                ms->anim_count++;
            }
        }
        if (sc->glow_image[0]) {
            ms->glow_handle = VK_UI_RegisterImage(sc->glow_image, IT_WALL,
                                                  IF_REPEAT | IF_OPTIONAL);
            ms->glow_set = ms->glow_handle
                ? VK_UI_GetDescriptorSetForImage(ms->glow_handle) : VK_NULL_HANDLE;
        }
        if (sc->detail_image[0]) {
            ms->detail_handle = VK_UI_RegisterImage(sc->detail_image, IT_WALL,
                                                    IF_REPEAT | IF_OPTIONAL);
            ms->detail_set = ms->detail_handle
                ? VK_UI_GetDescriptorSetForImage(ms->detail_handle) : VK_NULL_HANDLE;
        }
        if (sc->envmap > 0.0f) {
            ms->env_handle = VK_UI_RegisterImage("gfx/envmap.tga", IT_WALL,
                                                 IF_REPEAT | IF_OPTIONAL);
            ms->env_set = ms->env_handle
                ? VK_UI_GetDescriptorSetForImage(ms->env_handle) : VK_NULL_HANDLE;
        }
    }
}

static void VK_World_DestroyGpuLmBuffer(VkBuffer *buf, VkDeviceMemory *mem, void **mapped)
{
    if (!vk_world.ctx || !vk_world.ctx->device) {
        if (buf) *buf = VK_NULL_HANDLE;
        if (mem) *mem = VK_NULL_HANDLE;
        if (mapped) *mapped = NULL;
        return;
    }
    if (buf && *buf) {
        VkBuffer handle = *buf;
        vkDestroyBuffer(vk_world.ctx->device, handle, NULL);
        VK_Alloc_FreeBuffer(vk_world.ctx, handle);
        *buf = VK_NULL_HANDLE;
    }
    if (mem) *mem = VK_NULL_HANDLE;
    if (mapped) *mapped = NULL;
}

static void VK_World_ClearGpuLightmapMapData(void)
{
    VK_World_DestroyGpuLmBuffer(&vk_world.gpu_lm.face_ssbo, &vk_world.gpu_lm.face_memory, NULL);
    VK_World_DestroyGpuLmBuffer(&vk_world.gpu_lm.luxel_ssbo, &vk_world.gpu_lm.luxel_memory, NULL);
    vk_world.gpu_lm.face_bytes = 0;
    vk_world.gpu_lm.luxel_bytes = 0;
    free(vk_world.gpu_lm.faces);
    free(vk_world.gpu_lm.animated_indices);
    vk_world.gpu_lm.faces = NULL;
    vk_world.gpu_lm.animated_indices = NULL;
    vk_world.gpu_lm.num_faces = 0;
    vk_world.gpu_lm.num_animated = 0;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_world.gpu_lm.frames[i].pending_tiles = 0;
    }
    vk_world.gpu_lm.map_ready = false;
}

static void VK_World_ShutdownGpuLightmap(vk_context_t *ctx)
{
    VK_World_ClearGpuLightmapMapData();
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_World_DestroyGpuLmBuffer(&vk_world.gpu_lm.frames[i].tile_buffer,
                                    &vk_world.gpu_lm.frames[i].tile_memory,
                                    &vk_world.gpu_lm.frames[i].tile_mapped);
        vk_world.gpu_lm.frames[i].tile_bytes = 0;
        VK_World_DestroyGpuLmBuffer(&vk_world.gpu_lm.frames[i].params_buffer,
                                    &vk_world.gpu_lm.frames[i].params_memory,
                                    &vk_world.gpu_lm.frames[i].params_mapped);
        vk_world.gpu_lm.frames[i].desc_set = VK_NULL_HANDLE;
    }
    if (ctx && ctx->device) {
        if (vk_world.gpu_lm.pipe_ldr) {
            vkDestroyPipeline(ctx->device, vk_world.gpu_lm.pipe_ldr, NULL);
            vk_world.gpu_lm.pipe_ldr = VK_NULL_HANDLE;
        }
        if (vk_world.gpu_lm.pipe_hdr) {
            vkDestroyPipeline(ctx->device, vk_world.gpu_lm.pipe_hdr, NULL);
            vk_world.gpu_lm.pipe_hdr = VK_NULL_HANDLE;
        }
        if (vk_world.gpu_lm.pipe_layout) {
            vkDestroyPipelineLayout(ctx->device, vk_world.gpu_lm.pipe_layout, NULL);
            vk_world.gpu_lm.pipe_layout = VK_NULL_HANDLE;
        }
        if (vk_world.gpu_lm.desc_pool) {
            vkDestroyDescriptorPool(ctx->device, vk_world.gpu_lm.desc_pool, NULL);
            vk_world.gpu_lm.desc_pool = VK_NULL_HANDLE;
        }
        if (vk_world.gpu_lm.desc_layout) {
            vkDestroyDescriptorSetLayout(ctx->device, vk_world.gpu_lm.desc_layout, NULL);
            vk_world.gpu_lm.desc_layout = VK_NULL_HANDLE;
        }
    }
    vk_world.gpu_lm.pipelines_ready = false;
}

typedef struct {
    float    weights[MAX_LIGHTSTYLES];
    int32_t  shift_val;
    int32_t  cap_val;
    float    sat_scale;
    uint32_t num_tiles;
} vk_gpu_lm_params_t;

static bool VK_World_InitGpuLightmap(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->compute_supported) {
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[5] = {
        { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
    };
    VkDescriptorSetLayoutCreateInfo dsl_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(bindings),
        .pBindings = bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx->device, &dsl_info, NULL, &vk_world.gpu_lm.desc_layout) != VK_SUCCESS) {
        goto fail;
    }

    VkDescriptorPoolSize pool_sizes[2] = {
        { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 4u * VK_MAX_FRAMES_IN_FLIGHT },
        { .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  .descriptorCount = 1u * VK_MAX_FRAMES_IN_FLIGHT },
    };
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = VK_MAX_FRAMES_IN_FLIGHT,
        .poolSizeCount = q_countof(pool_sizes),
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(ctx->device, &pool_info, NULL, &vk_world.gpu_lm.desc_pool) != VK_SUCCESS) {
        goto fail;
    }

    VkPipelineLayoutCreateInfo pl_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &vk_world.gpu_lm.desc_layout,
    };
    if (vkCreatePipelineLayout(ctx->device, &pl_info, NULL, &vk_world.gpu_lm.pipe_layout) != VK_SUCCESS) {
        goto fail;
    }

    VkShaderModule ldr_mod = VK_NULL_HANDLE;
    VkShaderModule hdr_mod = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ldr_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_lightmap_compose_ldr_comp_spv_size,
        .pCode = vk_lightmap_compose_ldr_comp_spv,
    };
    VkShaderModuleCreateInfo hdr_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_lightmap_compose_hdr_comp_spv_size,
        .pCode = vk_lightmap_compose_hdr_comp_spv,
    };
    if (vkCreateShaderModule(ctx->device, &ldr_ci, NULL, &ldr_mod) != VK_SUCCESS ||
        vkCreateShaderModule(ctx->device, &hdr_ci, NULL, &hdr_mod) != VK_SUCCESS) {
        if (ldr_mod) vkDestroyShaderModule(ctx->device, ldr_mod, NULL);
        if (hdr_mod) vkDestroyShaderModule(ctx->device, hdr_mod, NULL);
        goto fail;
    }

    VkComputePipelineCreateInfo pipe_cis[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = ldr_mod,
                .pName = "main",
            },
            .layout = vk_world.gpu_lm.pipe_layout,
        },
        {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = hdr_mod,
                .pName = "main",
            },
            .layout = vk_world.gpu_lm.pipe_layout,
        },
    };
    VkPipeline pipes[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
    VkResult pres = vkCreateComputePipelines(ctx->device, ctx->pipeline_cache, 2, pipe_cis, NULL, pipes);
    vkDestroyShaderModule(ctx->device, ldr_mod, NULL);
    vkDestroyShaderModule(ctx->device, hdr_mod, NULL);
    if (pres != VK_SUCCESS) {
        goto fail;
    }
    vk_world.gpu_lm.pipe_ldr = pipes[0];
    vk_world.gpu_lm.pipe_hdr = pipes[1];

    VkDescriptorSetLayout layouts[VK_MAX_FRAMES_IN_FLIGHT];
    VkDescriptorSet sets[VK_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        layouts[i] = vk_world.gpu_lm.desc_layout;
    }
    VkDescriptorSetAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_world.gpu_lm.desc_pool,
        .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT,
        .pSetLayouts = layouts,
    };
    if (vkAllocateDescriptorSets(ctx->device, &alloc_info, sets) != VK_SUCCESS) {
        goto fail;
    }

    const size_t init_tile_bytes = 65536u;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_world.gpu_lm.frames[i].desc_set = sets[i];

        VkBufferCreateInfo tbi = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = init_tile_bytes,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(ctx->device, &tbi, NULL, &vk_world.gpu_lm.frames[i].tile_buffer) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(ctx, vk_world.gpu_lm.frames[i].tile_buffer,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &vk_world.gpu_lm.frames[i].tile_memory,
                                        &vk_world.gpu_lm.frames[i].tile_mapped,
                                        "gpu lm tiles")) {
            goto fail;
        }
        vk_world.gpu_lm.frames[i].tile_bytes = init_tile_bytes;

        VkBufferCreateInfo pbi = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = sizeof(vk_gpu_lm_params_t),
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(ctx->device, &pbi, NULL, &vk_world.gpu_lm.frames[i].params_buffer) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(ctx, vk_world.gpu_lm.frames[i].params_buffer,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &vk_world.gpu_lm.frames[i].params_memory,
                                        &vk_world.gpu_lm.frames[i].params_mapped,
                                        "gpu lm params")) {
            goto fail;
        }
    }

    vk_world.gpu_lm.pipelines_ready = true;
    return true;

fail:
    VK_World_ShutdownGpuLightmap(ctx);
    return false;
}

static bool VK_World_UploadStorageBuffer(const void *data, size_t bytes,
                                         VkBuffer *out_buf, VkDeviceMemory *out_mem,
                                         const char *label)
{
    VkDevice device = vk_world.ctx->device;
    VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = bytes,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_World_Check(vkCreateBuffer(device, &bi, NULL, out_buf), label)) {
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(vk_world.ctx, *out_buf,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    out_mem, NULL, label)) {
        VK_World_DestroyGpuLmBuffer(out_buf, out_mem, NULL);
        return false;
    }
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *staging_mapped = NULL;
    if (!VK_World_CreateStagingBuffer(bytes, &staging, &staging_mem, &staging_mapped)) {
        VK_World_DestroyGpuLmBuffer(out_buf, out_mem, NULL);
        return false;
    }
    memcpy(staging_mapped, data, bytes);
    bool ok = VK_World_CopyStagingToBufferOwned(
        &staging, &staging_mem, &staging_mapped, *out_buf, bytes,
        VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        label);
    if (!ok) {
        VK_World_DestroyGpuLmBuffer(out_buf, out_mem, NULL);
        return false;
    }
    return true;
}

static void VK_World_UpdateGpuLmDescriptorSet(uint32_t slot)
{
    if (!vk_world.gpu_lm.pipelines_ready || !vk_world.gpu_lm.face_ssbo ||
        !vk_world.gpu_lm.luxel_ssbo || !vk_world.lightmap_handle) {
        return;
    }
    VkImageView lm_view = VK_UI_GetImageView(vk_world.lightmap_handle);
    if (!lm_view) {
        return;
    }
    VkDescriptorBufferInfo b0 = { vk_world.gpu_lm.face_ssbo, 0, vk_world.gpu_lm.face_bytes };
    VkDescriptorBufferInfo b1 = { vk_world.gpu_lm.luxel_ssbo, 0, vk_world.gpu_lm.luxel_bytes };
    VkDescriptorBufferInfo b2 = { vk_world.gpu_lm.frames[slot].tile_buffer, 0, vk_world.gpu_lm.frames[slot].tile_bytes };
    VkDescriptorBufferInfo b3 = { vk_world.gpu_lm.frames[slot].params_buffer, 0, sizeof(vk_gpu_lm_params_t) };
    VkDescriptorImageInfo img4 = { VK_NULL_HANDLE, lm_view, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet writes[5] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.gpu_lm.frames[slot].desc_set, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b0 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.gpu_lm.frames[slot].desc_set, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b1 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.gpu_lm.frames[slot].desc_set, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b2 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.gpu_lm.frames[slot].desc_set, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b3 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.gpu_lm.frames[slot].desc_set, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  .pImageInfo  = &img4 },
    };
    vkUpdateDescriptorSets(vk_world.ctx->device, q_countof(writes), writes, 0, NULL);
}

struct vk_world_face_lightmap_s {
    bool has_lightmap;
    uint16_t x;
    uint16_t y;
    uint16_t width;
    uint16_t height;
};

static bool VK_World_DrawableFace(const mface_t *face);
static bool vk_world_relight_indirect_cached;
static uint32_t vk_world_sky_data_gen_cached;

static bool VK_World_BuildGpuLightmapMapData(void)
{
    VK_World_ClearGpuLightmapMapData();

    if (!vk_world.gpu_lm.pipelines_ready || !vk_world.bsp || !vk_world.face_lms ||
        !vk_world.lightmap_handle || !VK_UI_ImageHasStorageUsage(vk_world.lightmap_handle)) {
        return false;
    }

    const bsp_t *bsp = vk_world.bsp;
    // Faces with >4 styles/face (RLIT LMSTYLE/LMSTYLE16) compose on CPU so all styles apply.
    if (bsp->relight && bsp->relight->any_face_exceeds_4_styles) {
        return false;
    }
    uint32_t face_count = 0;
    uint32_t anim_count = 0;
    size_t total_luxels = 0;

    for (int i = 0; i < bsp->numfaces; i++) {
        const mface_t *face = &bsp->faces[i];
        const vk_world_face_lightmap_t *flm = &vk_world.face_lms[i];
        if (!VK_World_DrawableFace(face) || !flm->has_lightmap || !face->lightmap || !face->numstyles) {
            continue;
        }
        const uint32_t ns = (uint32_t)min(face->numstyles, MAX_LIGHTMAPS);
        size_t fl = (size_t)flm->width * (size_t)flm->height * (size_t)ns;
        if (total_luxels + fl > (64u * 1024u * 1024u) / sizeof(uint32_t)) {
            return false;
        }
        total_luxels += fl;
        face_count++;
        for (uint32_t s = 0; s < ns; s++) {
            if (face->styles[s] == 255) break;
            if (face->styles[s] != 0) { anim_count++; break; }
        }
    }

    if (face_count == 0 || total_luxels == 0) {
        return false;
    }

    struct vk_gpu_lm_face_s *faces = calloc(face_count, sizeof(*faces));
    uint32_t *anim = anim_count ? malloc(anim_count * sizeof(uint32_t)) : NULL;
    uint32_t *luxels = malloc(total_luxels * sizeof(uint32_t));
    if (!faces || (anim_count && !anim) || !luxels) {
        free(faces); free(anim); free(luxels);
        return false;
    }

    uint32_t fi = 0;
    uint32_t ai = 0;
    size_t loff = 0;
    for (int i = 0; i < bsp->numfaces; i++) {
        const mface_t *face = &bsp->faces[i];
        const vk_world_face_lightmap_t *flm = &vk_world.face_lms[i];
        if (!VK_World_DrawableFace(face) || !flm->has_lightmap || !face->lightmap || !face->numstyles) {
            continue;
        }
        const uint32_t w = flm->width;
        const uint32_t h = flm->height;
        const uint32_t ns = (uint32_t)min(face->numstyles, MAX_LIGHTMAPS);
        const uint32_t *hdr_ptr = RLIT_FaceLightmapHDR(bsp, i);
        const byte *rgb_ptr = RLIT_FaceLightmapRGB(bsp, i);
        const bool hdr_src = vk_world.lightmap_is_hdr && hdr_ptr != NULL;
        const size_t nlux = (size_t)w * (size_t)h * (size_t)ns;

        uint32_t packed = 0xFFFFFFFFu;
        bool is_anim = false;
        for (uint32_t s = 0; s < ns; s++) {
            byte st = face->styles[s];
            packed = (packed & ~(0xFFu << (s * 8u))) | ((uint32_t)st << (s * 8u));
            if (st != 255 && st != 0) is_anim = true;
        }

        const float face_sky = R_MapLights_GetFaceSkyExposure(i);
        const uint32_t face_sky_u8 =
            (uint32_t)Q_clip((int)(face_sky * 255.0f + 0.5f), 0, 255);
        uint32_t per_luxel_flag = 0u;
        const size_t style0_count = (size_t)w * (size_t)h;

        if (hdr_src) {
            memcpy(luxels + loff, hdr_ptr, nlux * sizeof(uint32_t));
        } else {
            const byte *src = rgb_ptr ? rgb_ptr : face->lightmap;
            uint32_t *dst = luxels + loff;
            for (size_t k = 0; k < nlux; k++, src += 3) {
                dst[k] = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16);
            }
            if (R_MapLights_IsFaceSkyMixed(i) && style0_count > 0 && ns > 0) {
                uint8_t sky_stack[256];
                uint8_t *sky_buf = (style0_count <= sizeof(sky_stack))
                    ? sky_stack : malloc(style0_count);
                if (sky_buf) {
                    if (R_MapLights_BuildFaceLuxelSky(bsp, i, face, sky_buf,
                                                      (int)w, (int)h)) {
                        for (size_t k = 0; k < style0_count; k++) {
                            dst[k] |= ((uint32_t)sky_buf[k] << 24);
                        }
                        per_luxel_flag = 0x40000000u;
                    }
                    if (sky_buf != sky_stack) {
                        free(sky_buf);
                    }
                }
            }
        }

        faces[fi] = (struct vk_gpu_lm_face_s) {
            .atlas_x = flm->x,
            .atlas_y = flm->y,
            .width = w,
            .height = h,
            .luxel_offset = (uint32_t)loff,
            .num_styles_flags = ns | (face_sky_u8 << 16u) | per_luxel_flag |
                                (hdr_src ? 0x80000000u : 0u),
            .packed_styles = packed,
            .pad = 0,
        };
        if (is_anim && anim && ai < anim_count) {
            anim[ai++] = fi;
        }
        loff += nlux;
        fi++;
    }

    size_t face_bytes = (size_t)face_count * sizeof(*faces);
    size_t luxel_bytes = total_luxels * sizeof(uint32_t);
    bool ok = VK_World_UploadStorageBuffer(faces, face_bytes,
                                           &vk_world.gpu_lm.face_ssbo,
                                           &vk_world.gpu_lm.face_memory,
                                           "gpu lm faces") &&
              VK_World_UploadStorageBuffer(luxels, luxel_bytes,
                                           &vk_world.gpu_lm.luxel_ssbo,
                                           &vk_world.gpu_lm.luxel_memory,
                                           "gpu lm luxels");
    free(luxels);
    if (!ok) {
        free(faces);
        free(anim);
        VK_World_ClearGpuLightmapMapData();
        return false;
    }

    vk_world.gpu_lm.face_bytes = face_bytes;
    vk_world.gpu_lm.luxel_bytes = luxel_bytes;
    vk_world.gpu_lm.faces = faces;
    vk_world.gpu_lm.num_faces = face_count;
    vk_world.gpu_lm.animated_indices = anim;
    vk_world.gpu_lm.num_animated = ai;
    for (uint32_t slot = 0; slot < VK_MAX_FRAMES_IN_FLIGHT; ++slot) {
        VK_World_UpdateGpuLmDescriptorSet(slot);
    }
    vk_world.gpu_lm.map_ready = true;
    Com_DPrintf("VK_World GPU lightstyles: ready faces=%u animated=%u luxels=%zu (%s)\n",
                face_count, ai, total_luxels, vk_world.lightmap_is_hdr ? "RGBA16F" : "RGBA8");
    return true;
}

/*
=============================================================================

PERF-09: VULKAN BINDLESS WORLD MDI + COMPUTE CULLING (r_vk_mdi, r_gpu_cull)

=============================================================================
*/

#define VK_WORLD_MDI_MAX_MATERIALS 2048u

static bool VK_World_MdiHardwareSupported(const vk_context_t *ctx)
{
    return ctx && ctx->device &&
           ctx->descriptor_indexing_supported &&
           ctx->max_bindless_sampled_images >= (VK_WORLD_MDI_MAX_MATERIALS * 2u + 32u) &&
           ctx->multi_draw_indirect_supported &&
           ctx->draw_indirect_first_instance_supported &&
           ctx->compute_supported;
}

static bool VK_World_UploadIndexBuffer(const uint32_t *indices, size_t bytes,
                                       VkBuffer *out_buf, VkDeviceMemory *out_mem,
                                       const char *label)
{
    VkDevice device = vk_world.ctx->device;
    VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = bytes,
        .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_World_Check(vkCreateBuffer(device, &bi, NULL, out_buf), label)) {
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(vk_world.ctx, *out_buf,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    out_mem, NULL, label)) {
        VK_World_DestroyGpuLmBuffer(out_buf, out_mem, NULL);
        return false;
    }
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void *staging_mapped = NULL;
    if (!VK_World_CreateStagingBuffer(bytes, &staging, &staging_mem, &staging_mapped)) {
        VK_World_DestroyGpuLmBuffer(out_buf, out_mem, NULL);
        return false;
    }
    memcpy(staging_mapped, indices, bytes);
    bool ok = VK_World_CopyStagingToBufferOwned(
        &staging, &staging_mem, &staging_mapped, *out_buf, bytes,
        VK_ACCESS_INDEX_READ_BIT,
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, label);
    if (!ok) {
        VK_World_DestroyGpuLmBuffer(out_buf, out_mem, NULL);
        return false;
    }
    return true;
}

static void VK_World_ClearMdiMapData(void)
{
    VK_World_DestroyGpuLmBuffer(&vk_world.mdi.static_index_buffer,
                                &vk_world.mdi.static_index_memory, NULL);
    VK_World_DestroyGpuLmBuffer(&vk_world.mdi.surf_buffer,
                                &vk_world.mdi.surf_memory, NULL);
    vk_world.mdi.surf_bytes = 0;

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_World_DestroyGpuLmBuffer(&vk_world.mdi.frames[i].pvs_buffer,
                                    &vk_world.mdi.frames[i].pvs_memory,
                                    &vk_world.mdi.frames[i].pvs_mapped);
        vk_world.mdi.frames[i].pvs_bytes = 0;
        VK_World_DestroyGpuLmBuffer(&vk_world.mdi.frames[i].cmd_buffer,
                                    &vk_world.mdi.frames[i].cmd_memory,
                                    &vk_world.mdi.frames[i].cmd_mapped);
        VK_World_DestroyGpuLmBuffer(&vk_world.mdi.frames[i].gpu_cmd_buffer,
                                    &vk_world.mdi.frames[i].gpu_cmd_memory,
                                    NULL);
        vk_world.mdi.frames[i].cmd_bytes = 0;
    }

    free(vk_world.mdi.pvs_cpu);
    free(vk_world.mdi.face_to_surf);
    free(vk_world.mdi.surf_mat_indices);
    free(vk_world.mdi.surf_first_indices);
    free(vk_world.mdi.surf_index_counts);
    vk_world.mdi.pvs_cpu = NULL;
    vk_world.mdi.face_to_surf = NULL;
    vk_world.mdi.surf_mat_indices = NULL;
    vk_world.mdi.surf_first_indices = NULL;
    vk_world.mdi.surf_index_counts = NULL;
    vk_world.mdi.num_surfs = 0;
    vk_world.mdi.pvs_words = 0;
    vk_world.mdi.map_ready = false;
    vk_world.mdi.use_this_frame = false;
}

static void VK_World_DestroyMdiSwapchainPipelines(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    if (vk_world.mdi.pipeline) {
        vkDestroyPipeline(ctx->device, vk_world.mdi.pipeline, NULL);
        vk_world.mdi.pipeline = VK_NULL_HANDLE;
    }
    if (vk_world.mdi.pipeline_fast_lit) {
        vkDestroyPipeline(ctx->device, vk_world.mdi.pipeline_fast_lit, NULL);
        vk_world.mdi.pipeline_fast_lit = VK_NULL_HANDLE;
    }
    if (vk_world.mdi.pipeline_fast_lit_no_fog) {
        vkDestroyPipeline(ctx->device, vk_world.mdi.pipeline_fast_lit_no_fog, NULL);
        vk_world.mdi.pipeline_fast_lit_no_fog = VK_NULL_HANDLE;
    }
    for (int s = 0; s < VK_SHADOW_FILTER_SPEC_COUNT; ++s) {
        if (vk_world.mdi.pipeline_spec[s]) {
            vkDestroyPipeline(ctx->device, vk_world.mdi.pipeline_spec[s], NULL);
            vk_world.mdi.pipeline_spec[s] = VK_NULL_HANDLE;
        }
    }
}

static void VK_World_ShutdownMdi(vk_context_t *ctx)
{
    VK_World_ClearMdiMapData();
    VK_World_DestroyMdiSwapchainPipelines(ctx);
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_World_DestroyGpuLmBuffer(&vk_world.mdi.frames[i].uniform_buffer,
                                    &vk_world.mdi.frames[i].uniform_memory,
                                    &vk_world.mdi.frames[i].uniform_mapped);
        VK_World_DestroyGpuLmBuffer(&vk_world.mdi.frames[i].count_buffer,
                                    &vk_world.mdi.frames[i].count_memory,
                                    &vk_world.mdi.frames[i].count_mapped);
        vk_world.mdi.frames[i].cull_desc_set = VK_NULL_HANDLE;
    }
    if (ctx && ctx->device) {
        if (vk_world.mdi.cull_pipeline) {
            vkDestroyPipeline(ctx->device, vk_world.mdi.cull_pipeline, NULL);
            vk_world.mdi.cull_pipeline = VK_NULL_HANDLE;
        }
        if (vk_world.mdi.cull_pipe_layout) {
            vkDestroyPipelineLayout(ctx->device, vk_world.mdi.cull_pipe_layout, NULL);
            vk_world.mdi.cull_pipe_layout = VK_NULL_HANDLE;
        }
        if (vk_world.mdi.graphics_pipe_layout) {
            vkDestroyPipelineLayout(ctx->device, vk_world.mdi.graphics_pipe_layout, NULL);
            vk_world.mdi.graphics_pipe_layout = VK_NULL_HANDLE;
        }
        if (vk_world.mdi.desc_pool) {
            vkDestroyDescriptorPool(ctx->device, vk_world.mdi.desc_pool, NULL);
            vk_world.mdi.desc_pool = VK_NULL_HANDLE;
        }
        if (vk_world.mdi.cull_desc_layout) {
            vkDestroyDescriptorSetLayout(ctx->device, vk_world.mdi.cull_desc_layout, NULL);
            vk_world.mdi.cull_desc_layout = VK_NULL_HANDLE;
        }
        if (vk_world.mdi.bindless_desc_layout) {
            vkDestroyDescriptorSetLayout(ctx->device, vk_world.mdi.bindless_desc_layout, NULL);
            vk_world.mdi.bindless_desc_layout = VK_NULL_HANDLE;
        }
    }
    vk_world.mdi.bindless_desc_set = VK_NULL_HANDLE;
    vk_world.mdi.infra_ready = false;
}

static bool VK_World_InitMdi(vk_context_t *ctx)
{
    if (!VK_World_MdiHardwareSupported(ctx)) {
        return false;
    }

    VkDescriptorSetLayout ui_set_layout = VK_UI_GetDescriptorSetLayout();
    VkDescriptorSetLayout shadow_set_layout = VK_Shadow_GetDescriptorSetLayout();
    if (!ui_set_layout || !shadow_set_layout) {
        return false;
    }

    const bool use_uab = ctx->descriptor_indexing_update_after_bind_supported;
    const VkDescriptorBindingFlagsEXT bflag =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT_EXT |
        (use_uab ? VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT_EXT : 0u);
    VkDescriptorBindingFlagsEXT bind_flags[2] = { bflag, bflag };
    VkDescriptorSetLayoutBindingFlagsCreateInfoEXT flags_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO_EXT,
        .bindingCount = 2,
        .pBindingFlags = bind_flags,
    };
    VkDescriptorSetLayoutBinding bindless_bindings[2] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = VK_WORLD_MDI_MAX_MATERIALS,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = VK_WORLD_MDI_MAX_MATERIALS,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo bindless_dsl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &flags_ci,
        .flags = use_uab ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT_EXT : 0u,
        .bindingCount = 2,
        .pBindings = bindless_bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx->device, &bindless_dsl, NULL,
                                    &vk_world.mdi.bindless_desc_layout) != VK_SUCCESS) {
        goto fail;
    }

    VkDescriptorSetLayoutBinding cull_bindings[5] = {
        { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 3, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 4, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
    };
    VkDescriptorSetLayoutCreateInfo cull_dsl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(cull_bindings),
        .pBindings = cull_bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx->device, &cull_dsl, NULL,
                                    &vk_world.mdi.cull_desc_layout) != VK_SUCCESS) {
        goto fail;
    }

    VkDescriptorPoolSize pool_sizes[2] = {
        { .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = VK_WORLD_MDI_MAX_MATERIALS * 2u },
        { .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         .descriptorCount = 5u * VK_MAX_FRAMES_IN_FLIGHT },
    };
    VkDescriptorPoolCreateInfo pool_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = use_uab ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT_EXT : 0u,
        .maxSets = 1u + VK_MAX_FRAMES_IN_FLIGHT,
        .poolSizeCount = q_countof(pool_sizes),
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(ctx->device, &pool_ci, NULL,
                               &vk_world.mdi.desc_pool) != VK_SUCCESS) {
        goto fail;
    }

    VkDescriptorSetAllocateInfo b_alloc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_world.mdi.desc_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &vk_world.mdi.bindless_desc_layout,
    };
    if (vkAllocateDescriptorSets(ctx->device, &b_alloc,
                                 &vk_world.mdi.bindless_desc_set) != VK_SUCCESS) {
        goto fail;
    }

    VkDescriptorSetLayout cull_layouts[VK_MAX_FRAMES_IN_FLIGHT];
    VkDescriptorSet cull_sets[VK_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        cull_layouts[i] = vk_world.mdi.cull_desc_layout;
    }
    VkDescriptorSetAllocateInfo c_alloc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_world.mdi.desc_pool,
        .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT,
        .pSetLayouts = cull_layouts,
    };
    if (vkAllocateDescriptorSets(ctx->device, &c_alloc, cull_sets) != VK_SUCCESS) {
        goto fail;
    }

    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(renderer_world_push_t),
    };
    VkDescriptorSetLayout gfx_sets[3] = {
        vk_world.mdi.bindless_desc_layout,
        ui_set_layout,
        shadow_set_layout,
    };
    VkPipelineLayoutCreateInfo gfx_pl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = q_countof(gfx_sets),
        .pSetLayouts = gfx_sets,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    };
    if (vkCreatePipelineLayout(ctx->device, &gfx_pl, NULL,
                               &vk_world.mdi.graphics_pipe_layout) != VK_SUCCESS) {
        goto fail;
    }

    VkPipelineLayoutCreateInfo cull_pl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &vk_world.mdi.cull_desc_layout,
    };
    if (vkCreatePipelineLayout(ctx->device, &cull_pl, NULL,
                               &vk_world.mdi.cull_pipe_layout) != VK_SUCCESS) {
        goto fail;
    }

    /* Defer MDI compute cull pipeline compilation until GPU culling is actually used. */
    vk_world.mdi_cull_pipe_attempted = false;

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_world.mdi.frames[i].cull_desc_set = cull_sets[i];

        VkBufferCreateInfo ubi = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = sizeof(r_gpu_cull_uniform_t),
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(ctx->device, &ubi, NULL, &vk_world.mdi.frames[i].uniform_buffer) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(ctx, vk_world.mdi.frames[i].uniform_buffer,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                        &vk_world.mdi.frames[i].uniform_memory,
                                        &vk_world.mdi.frames[i].uniform_mapped,
                                        "mdi cull uniform")) {
            goto fail;
        }

        VkBufferCreateInfo cbi = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = 16u,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                     VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(ctx->device, &cbi, NULL, &vk_world.mdi.frames[i].count_buffer) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(ctx, vk_world.mdi.frames[i].count_buffer,
                                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                        &vk_world.mdi.frames[i].count_memory,
                                        NULL,
                                        "mdi draw count")) {
            goto fail;
        }
    }

    vk_world.mdi.infra_ready = true;
    return true;

fail:
    VK_World_ShutdownMdi(ctx);
    return false;
}

static bool VK_World_CreateMdiPipelineCached(vk_context_t *ctx,
                                             VkPipelineCache pipeline_cache,
                                             int shadow_filter_spec,
                                             bool fast_lit,
                                             bool fast_lit_no_fog,
                                             VkPipeline *out_pipeline,
                                             VkPipeline *out_single_sample,
                                             bool deferred_register)
{
    if (out_pipeline) *out_pipeline = VK_NULL_HANDLE;
    if (out_single_sample) *out_single_sample = VK_NULL_HANDLE;
    if (!ctx || !ctx->device || !vk_world.mdi.infra_ready || !ctx->scene_render_pass) {
        return false;
    }

    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vert_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_world_mdi_vert_spv_size,
        .pCode = vk_world_mdi_vert_spv,
    };
    const uint32_t *frag_code;
    size_t frag_size;
    if (fast_lit_no_fog) {
        frag_code = ctx->scene_bloom_mrt_active
            ? vk_world_mdi_fast_lit_no_fog_mrt_frag_spv
            : vk_world_mdi_fast_lit_no_fog_frag_spv;
        frag_size = ctx->scene_bloom_mrt_active
            ? vk_world_mdi_fast_lit_no_fog_mrt_frag_spv_size
            : vk_world_mdi_fast_lit_no_fog_frag_spv_size;
    } else if (fast_lit) {
        frag_code = ctx->scene_bloom_mrt_active
            ? vk_world_mdi_fast_lit_mrt_frag_spv
            : vk_world_mdi_fast_lit_frag_spv;
        frag_size = ctx->scene_bloom_mrt_active
            ? vk_world_mdi_fast_lit_mrt_frag_spv_size
            : vk_world_mdi_fast_lit_frag_spv_size;
    } else {
        frag_code = ctx->scene_bloom_mrt_active
            ? vk_world_mdi_mrt_frag_spv : vk_world_mdi_frag_spv;
        frag_size = ctx->scene_bloom_mrt_active
            ? vk_world_mdi_mrt_frag_spv_size : vk_world_mdi_frag_spv_size;
    }
    VkShaderModuleCreateInfo frag_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = frag_size,
        .pCode = frag_code,
    };
    if (vkCreateShaderModule(ctx->device, &vert_ci, NULL, &vert_shader) != VK_SUCCESS ||
        vkCreateShaderModule(ctx->device, &frag_ci, NULL, &frag_shader) != VK_SUCCESS) {
        if (vert_shader) vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        if (frag_shader) vkDestroyShaderModule(ctx->device, frag_shader, NULL);
        return false;
    }

    const int32_t spec_vals[2] = {
        shadow_filter_spec,
        ctx->retro_3d_pipelines_active ? 1 : 0,
    };
    const VkSpecializationMapEntry spec_entries[2] = {
        { .constantID = 0, .offset = 0, .size = sizeof(int32_t) },
        { .constantID = 1, .offset = sizeof(int32_t), .size = sizeof(int32_t) },
    };
    const VkSpecializationInfo frag_spec_both = {
        .mapEntryCount = 2,
        .pMapEntries = spec_entries,
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };
    const VkSpecializationInfo retro_spec_only = {
        .mapEntryCount = 1,
        .pMapEntries = &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert_shader,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag_shader,
            .pName = "main",
            .pSpecializationInfo = (shadow_filter_spec >= 0) ? &frag_spec_both : &retro_spec_only,
        },
    };

    VkVertexInputBindingDescription binding = {
        .binding = 0,
        .stride = sizeof(vk_world_vertex_t),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription attrs[6] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, pos) },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(vk_world_vertex_t, uv) },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(vk_world_vertex_t, lm_uv) },
        { .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,   .offset = offsetof(vk_world_vertex_t, color) },
        { .location = 4, .binding = 0, .format = VK_FORMAT_R32_UINT,          .offset = offsetof(vk_world_vertex_t, flags) },
        { .location = 5, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, normal) },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = q_countof(attrs),
        .pVertexAttributeDescriptions = attrs,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = ctx->opaque_cull_enabled ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    VkPipelineColorBlendAttachmentState blend_atts[2] = {
        { .blendEnable = VK_FALSE, .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT },
        { .blendEnable = VK_FALSE, .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT },
    };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = ctx->scene_bloom_mrt_active ? 2u : 1u,
        .pAttachments = blend_atts,
    };
    VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2,
        .pDynamicStates = dyn_states,
    };
    VkGraphicsPipelineCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = vk_world.mdi.graphics_pipe_layout,
        .renderPass = ctx->scene_render_pass,
        .subpass = 0,
    };

    bool ok = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1,
                                        &pci, NULL, out_pipeline) == VK_SUCCESS;
    if (ok && ctx->scene_single_sample_render_pass) {
        VkPipeline single = VK_NULL_HANDLE;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        pci.renderPass = ctx->scene_single_sample_render_pass;
        if (vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1,
                                      &pci, NULL, &single) == VK_SUCCESS) {
            if (deferred_register) {
                if (out_single_sample) {
                    *out_single_sample = single;
                } else {
                    vkDestroyPipeline(ctx->device, single, NULL);
                }
            } else if (!VK_RegisterScenePipelineVariant(ctx, *out_pipeline, single)) {
                vkDestroyPipeline(ctx->device, single, NULL);
                vkDestroyPipeline(ctx->device, *out_pipeline, NULL);
                *out_pipeline = VK_NULL_HANDLE;
                ok = false;
            }
        } else {
            vkDestroyPipeline(ctx->device, *out_pipeline, NULL);
            *out_pipeline = VK_NULL_HANDLE;
            ok = false;
        }
    }

    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    return ok;
}

static bool VK_World_CreateMdiPipeline(vk_context_t *ctx, int shadow_filter_spec,
                                       bool fast_lit, bool fast_lit_no_fog,
                                       VkPipeline *out_pipeline)
{
    return VK_World_CreateMdiPipelineCached(ctx, ctx ? ctx->pipeline_cache : VK_NULL_HANDLE,
                                            shadow_filter_spec, fast_lit, fast_lit_no_fog,
                                            out_pipeline, NULL, false);
}

static bool VK_World_RefreshMdiBindlessSet(void)
{
    if (!vk_world.mdi.infra_ready || !vk_world.materials || !vk_world.material_count) {
        return false;
    }
    const uint32_t count = min(vk_world.material_count, VK_WORLD_MDI_MAX_MATERIALS);
    VkDescriptorImageInfo *diff_infos = malloc((size_t)count * sizeof(*diff_infos));
    VkDescriptorImageInfo *glow_infos = malloc((size_t)count * sizeof(*glow_infos));
    if (!diff_infos || !glow_infos) {
        free(diff_infos);
        free(glow_infos);
        return false;
    }

    VkDescriptorImageInfo fallback_diff = { 0 };
    VkDescriptorImageInfo fallback_glow = { 0 };
    if (!VK_UI_GetMaterialImageInfos(vk_world.sky_lightmap_white_image,
                                     &fallback_diff, &fallback_glow)) {
        free(diff_infos);
        free(glow_infos);
        return false;
    }

    for (uint32_t m = 0; m < count; ++m) {
        qhandle_t h = vk_world.materials[m].texture_handle;
        if (!h || !VK_UI_GetMaterialImageInfos(h, &diff_infos[m], &glow_infos[m])) {
            diff_infos[m] = fallback_diff;
            glow_infos[m] = fallback_glow;
        }
    }

    VkWriteDescriptorSet writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk_world.mdi.bindless_desc_set,
            .dstBinding = 0,
            .dstArrayElement = 0,
            .descriptorCount = count,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = diff_infos,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = vk_world.mdi.bindless_desc_set,
            .dstBinding = 1,
            .dstArrayElement = 0,
            .descriptorCount = count,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = glow_infos,
        },
    };
    vkUpdateDescriptorSets(vk_world.ctx->device, 2, writes, 0, NULL);
    vk_world.mdi.sampler_gen = VK_UI_GetSamplerGeneration();

    free(diff_infos);
    free(glow_infos);
    return true;
}

static void VK_World_UpdateMdiCullDescriptorSet(uint32_t slot)
{
    VkDescriptorBufferInfo b0 = { vk_world.mdi.frames[slot].uniform_buffer, 0, sizeof(r_gpu_cull_uniform_t) };
    VkDescriptorBufferInfo b1 = { vk_world.mdi.surf_buffer, 0, vk_world.mdi.surf_bytes };
    VkDescriptorBufferInfo b2 = { vk_world.mdi.frames[slot].pvs_buffer, 0, vk_world.mdi.frames[slot].pvs_bytes };
    VkDescriptorBufferInfo b3 = {
        vk_world.mdi.frames[slot].gpu_cmd_buffer
            ? vk_world.mdi.frames[slot].gpu_cmd_buffer
            : vk_world.mdi.frames[slot].cmd_buffer,
        0, vk_world.mdi.frames[slot].cmd_bytes
    };
    VkDescriptorBufferInfo b4 = { vk_world.mdi.frames[slot].count_buffer, 0, 16u };
    VkWriteDescriptorSet writes[5] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.mdi.frames[slot].cull_desc_set, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b0 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.mdi.frames[slot].cull_desc_set, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b1 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.mdi.frames[slot].cull_desc_set, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b2 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.mdi.frames[slot].cull_desc_set, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b3 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = vk_world.mdi.frames[slot].cull_desc_set, .dstBinding = 4, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b4 },
    };
    vkUpdateDescriptorSets(vk_world.ctx->device, q_countof(writes), writes, 0, NULL);
}

static bool VK_World_BuildMdiMapData(void)
{
    VK_World_ClearMdiMapData();

    if (!vk_world.mdi.infra_ready || !vk_world.bsp || !vk_world.face_infos ||
        !vk_world.materials || !vk_world.material_count ||
        vk_world.material_count > VK_WORLD_MDI_MAX_MATERIALS) {
        return false;
    }

    const bsp_t *bsp = vk_world.bsp;
    uint32_t eligible = 0;
    size_t total_indices = 0;

    for (uint32_t fi = 0; fi < vk_world.face_info_count; ++fi) {
        const vk_world_face_info_t *info = &vk_world.face_infos[fi];
        if (info->material_id == UINT32_MAX || info->num_indices == 0 || info->num_verts < 3) {
            continue;
        }
        if (info->flags & (VK_WORLD_BATCH_ALPHA | VK_WORLD_BATCH_SKY)) {
            continue;
        }
        if (info->vertex_flags & (VK_WORLD_VERTEX_ALPHATEST | VK_WORLD_VERTEX_WARP |
                                  VK_WORLD_VERTEX_FLOWING | VK_WORLD_VERTEX_SKY |
                                  VK_WORLD_VERTEX_REFLECT)) {
            continue;
        }
        eligible++;
        total_indices += info->num_indices;
    }

    if (eligible == 0 || total_indices == 0) {
        return false;
    }

    int32_t *face_to_surf = malloc((size_t)vk_world.face_info_count * sizeof(int32_t));
    uint32_t *surf_mats = malloc((size_t)eligible * sizeof(uint32_t));
    uint32_t *surf_first = malloc((size_t)eligible * sizeof(uint32_t));
    uint32_t *surf_counts = malloc((size_t)eligible * sizeof(uint32_t));
    r_gpu_cull_surface_t *surfs = calloc(eligible, sizeof(*surfs));
    uint32_t *indices = malloc(total_indices * sizeof(uint32_t));
    if (!face_to_surf || !surf_mats || !surf_first || !surf_counts || !surfs || !indices) {
        free(face_to_surf); free(surf_mats); free(surf_first);
        free(surf_counts); free(surfs); free(indices);
        return false;
    }

    for (uint32_t fi = 0; fi < vk_world.face_info_count; ++fi) {
        face_to_surf[fi] = -1;
    }

    uint32_t sidx = 0;
    uint32_t idx_out = 0;
    for (uint32_t fi = 0; fi < vk_world.face_info_count; ++fi) {
        const vk_world_face_info_t *info = &vk_world.face_infos[fi];
        if (info->material_id == UINT32_MAX || info->num_indices == 0 || info->num_verts < 3) {
            continue;
        }
        if (info->flags & (VK_WORLD_BATCH_ALPHA | VK_WORLD_BATCH_SKY)) {
            continue;
        }
        if (info->vertex_flags & (VK_WORLD_VERTEX_ALPHATEST | VK_WORLD_VERTEX_WARP |
                                  VK_WORLD_VERTEX_FLOWING | VK_WORLD_VERTEX_SKY |
                                  VK_WORLD_VERTEX_REFLECT)) {
            continue;
        }

        const uint32_t first_idx = idx_out;
        const uint32_t fv = info->first_vertex;
        for (uint32_t j = 1; j + 1 < info->num_verts; ++j) {
            indices[idx_out++] = fv;
            indices[idx_out++] = fv + j;
            indices[idx_out++] = fv + j + 1u;
        }
        const uint32_t idx_cnt = idx_out - first_idx;

        const mface_t *face = &bsp->faces[fi];
        vec3_t bmin, bmax;
        ClearBounds(bmin, bmax);
        const msurfedge_t *se = face->firstsurfedge;
        for (int e = 0; e < face->numsurfedges; ++e, ++se) {
            const medge_t *edge = &bsp->edges[se->edge];
            const mvertex_t *vert = &bsp->vertices[edge->v[se->vert]];
            AddPointToBounds(vert->point, bmin, bmax);
        }

        r_gpu_cull_surface_t *cs = &surfs[sidx];
        cs->bounds_min[0] = bmin[0];
        cs->bounds_min[1] = bmin[1];
        cs->bounds_min[2] = bmin[2];
        memcpy(&cs->bounds_min[3], &first_idx, sizeof(uint32_t));
        cs->bounds_max[0] = bmax[0];
        cs->bounds_max[1] = bmax[1];
        cs->bounds_max[2] = bmax[2];
        memcpy(&cs->bounds_max[3], &idx_cnt, sizeof(uint32_t));
        if (face->plane) {
            if (face->drawflags & DSURF_PLANEBACK) {
                cs->plane[0] = -face->plane->normal[0];
                cs->plane[1] = -face->plane->normal[1];
                cs->plane[2] = -face->plane->normal[2];
                cs->plane[3] = -face->plane->dist;
            } else {
                cs->plane[0] = face->plane->normal[0];
                cs->plane[1] = face->plane->normal[1];
                cs->plane[2] = face->plane->normal[2];
                cs->plane[3] = face->plane->dist;
            }
            cs->draw_flags = R_GPU_CULL_FLAG_BACKFACE;
        }
        cs->material_index = info->material_id;
        cs->vertex_offset = 0;
        cs->batch_id = fi;

        surf_mats[sidx] = info->material_id;
        surf_first[sidx] = first_idx;
        surf_counts[sidx] = idx_cnt;
        face_to_surf[fi] = (int32_t)sidx;
        sidx++;
    }

    const size_t idx_bytes = (size_t)idx_out * sizeof(uint32_t);
    const size_t surf_bytes = (size_t)sidx * sizeof(r_gpu_cull_surface_t);
    const uint32_t pvs_words = (sidx + 31u) >> 5u;
    const size_t pvs_bytes = (size_t)pvs_words * sizeof(uint32_t);
    const size_t cmd_bytes = (size_t)sidx * sizeof(VkDrawIndexedIndirectCommand);

    bool ok = VK_World_UploadIndexBuffer(indices, idx_bytes,
                                         &vk_world.mdi.static_index_buffer,
                                         &vk_world.mdi.static_index_memory,
                                         "mdi static index buffer") &&
              VK_World_UploadStorageBuffer(surfs, surf_bytes,
                                           &vk_world.mdi.surf_buffer,
                                           &vk_world.mdi.surf_memory,
                                           "mdi cull surfaces") &&
              VK_World_RefreshMdiBindlessSet();
    free(indices);
    free(surfs);

    if (ok) {
        vk_world.mdi.pvs_cpu = calloc(pvs_words, sizeof(uint32_t));
        if (!vk_world.mdi.pvs_cpu) {
            ok = false;
        }
    }
    if (ok) {
        vk_world.mdi.surf_bytes = surf_bytes;
        for (uint32_t slot = 0; slot < VK_MAX_FRAMES_IN_FLIGHT; ++slot) {
            VkBufferCreateInfo pbi = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = pvs_bytes,
                .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            VkBufferCreateInfo cbi = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size = cmd_bytes,
                .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };
            if (vkCreateBuffer(vk_world.ctx->device, &pbi, NULL, &vk_world.mdi.frames[slot].pvs_buffer) != VK_SUCCESS ||
                !VK_Alloc_BindBufferTracked(vk_world.ctx, vk_world.mdi.frames[slot].pvs_buffer,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                            &vk_world.mdi.frames[slot].pvs_memory,
                                            &vk_world.mdi.frames[slot].pvs_mapped,
                                            "mdi pvs mask") ||
                vkCreateBuffer(vk_world.ctx->device, &cbi, NULL, &vk_world.mdi.frames[slot].cmd_buffer) != VK_SUCCESS ||
                !VK_Alloc_BindBufferTracked(vk_world.ctx, vk_world.mdi.frames[slot].cmd_buffer,
                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                            &vk_world.mdi.frames[slot].cmd_memory,
                                            &vk_world.mdi.frames[slot].cmd_mapped,
                                            "mdi indirect cmds") ||
                vkCreateBuffer(vk_world.ctx->device, &cbi, NULL, &vk_world.mdi.frames[slot].gpu_cmd_buffer) != VK_SUCCESS ||
                !VK_Alloc_BindBufferTracked(vk_world.ctx, vk_world.mdi.frames[slot].gpu_cmd_buffer,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                            &vk_world.mdi.frames[slot].gpu_cmd_memory,
                                            NULL,
                                            "mdi gpu indirect cmds")) {
                ok = false;
                break;
            }
            vk_world.mdi.frames[slot].pvs_bytes = pvs_bytes;
            vk_world.mdi.frames[slot].cmd_bytes = cmd_bytes;
            VK_World_UpdateMdiCullDescriptorSet(slot);
        }
    }

    if (!ok) {
        free(face_to_surf);
        free(surf_mats);
        free(surf_first);
        free(surf_counts);
        VK_World_ClearMdiMapData();
        return false;
    }

    vk_world.mdi.face_to_surf = face_to_surf;
    vk_world.mdi.surf_mat_indices = surf_mats;
    vk_world.mdi.surf_first_indices = surf_first;
    vk_world.mdi.surf_index_counts = surf_counts;
    vk_world.mdi.num_surfs = sidx;
    vk_world.mdi.pvs_words = pvs_words;
    vk_world.mdi.map_ready = true;
    Com_DPrintf("VK_World bindless MDI: ready surfs=%u indices=%u materials=%u indirect_count=%d\n",
                sidx, idx_out, vk_world.material_count,
                vk_world.ctx->draw_indirect_count_supported ? 1 : 0);
    return true;
}

static void VK_World_EnsureMdiPipelines(void);

static bool VK_World_EnsureMdiCullPipeline(void)
{
    if (vk_world.mdi.cull_pipeline != VK_NULL_HANDLE) {
        return true;
    }
    if (vk_world.mdi_cull_pipe_attempted || !vk_world.mdi.infra_ready ||
        !vk_world.ctx || !vk_world.ctx->device || !vk_world.mdi.cull_pipe_layout) {
        return false;
    }
    vk_world.mdi_cull_pipe_attempted = true;
    vk_context_t *ctx = vk_world.ctx;
    VkShaderModule cull_mod = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo mod_ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_world_cull_comp_spv_size,
        .pCode = vk_world_cull_comp_spv,
    };
    if (vkCreateShaderModule(ctx->device, &mod_ci, NULL, &cull_mod) != VK_SUCCESS) {
        return false;
    }
    VkComputePipelineCreateInfo comp_ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = cull_mod,
            .pName = "main",
        },
        .layout = vk_world.mdi.cull_pipe_layout,
    };
    VkResult pres = vkCreateComputePipelines(ctx->device, ctx->pipeline_cache, 1,
                                             &comp_ci, NULL,
                                             &vk_world.mdi.cull_pipeline);
    vkDestroyShaderModule(ctx->device, cull_mod, NULL);
    return pres == VK_SUCCESS;
}

static bool VK_World_ShouldUseMdi(void)
{
    if (!vk_r_mdi || !vk_r_mdi->integer) {
        return false;
    }
    if (!vk_world.mdi.infra_ready) {
        return false;
    }
    if (!vk_world.mdi.pipeline && !vk_world.mdi_pipes_attempted) {
        VK_World_EnsureMdiPipelines();
    }
    if (!vk_world.mdi.pipeline) {
        return false;
    }
    if (!vk_world.mdi.map_ready && vk_world.bsp && vk_world.face_infos) {
        (void)VK_World_BuildMdiMapData();
    }
    if (!vk_world.mdi.map_ready) {
        return false;
    }
    if (R_Material_IsActive() && !VK_RT_WillReplaceLighting()) {
        return false;
    }
    if (vk_r_depth_prepass && vk_r_depth_prepass->integer) {
        return false;
    }
    if (vk_r_lightmap && vk_r_lightmap->integer && !VK_World_Fullbright()) {
        return false;
    }
    if (vk_world.ctx && !vk_world.ctx->scene_bloom_mrt_active &&
        vk_world.has_bloom_emission_map) {
        return false;
    }
    if (vk_world.has_reflect_faces ||
        (vk_world.has_portal_faces && R_Portals_IsEnabled()) ||
        R_Liquids_WantsPlanarReflection()) {
        return false;
    }
    return true;
}

static bool VK_World_EnsureGpuLmTileBuffer(uint32_t slot, size_t need_bytes)
{
    if (need_bytes <= vk_world.gpu_lm.frames[slot].tile_bytes) {
        return true;
    }
    size_t new_bytes = max(need_bytes, vk_world.gpu_lm.frames[slot].tile_bytes * 2u);
    if (new_bytes < 65536u) new_bytes = 65536u;

    VK_World_DestroyGpuLmBuffer(&vk_world.gpu_lm.frames[slot].tile_buffer,
                                &vk_world.gpu_lm.frames[slot].tile_memory,
                                &vk_world.gpu_lm.frames[slot].tile_mapped);
    vk_world.gpu_lm.frames[slot].tile_bytes = 0;

    VkBufferCreateInfo tbi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = new_bytes,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(vk_world.ctx->device, &tbi, NULL,
                       &vk_world.gpu_lm.frames[slot].tile_buffer) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(vk_world.ctx,
                                    vk_world.gpu_lm.frames[slot].tile_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &vk_world.gpu_lm.frames[slot].tile_memory,
                                    &vk_world.gpu_lm.frames[slot].tile_mapped,
                                    "gpu lm tiles")) {
        return false;
    }
    vk_world.gpu_lm.frames[slot].tile_bytes = new_bytes;
    VK_World_UpdateGpuLmDescriptorSet(slot);
    return true;
}

static void VK_World_ClearLightmap(void)
{
    VK_World_ClearGpuLightmapMapData();
    if (vk_world.lightmap_handle) {
        VK_UI_UnregisterImage(vk_world.lightmap_handle);
        vk_world.lightmap_handle = 0;
    }

    free(vk_world.face_lms);
    vk_world.face_lms = NULL;
    free(vk_world.animated_lm_faces);
    vk_world.animated_lm_faces = NULL;
    vk_world.animated_lm_face_count = 0;
    free(vk_world.dirty_lm_faces);
    vk_world.dirty_lm_faces = NULL;
    free(vk_world.lightmap_rgba);
    vk_world.lightmap_rgba = NULL;
    vk_world.lightmap_is_hdr = false;
    vk_world.lightmap_atlas_size = 0;
    vk_world.lightmap_descriptor_set = VK_NULL_HANDLE;
    vk_world.style_cache_valid = false;
}

static void VK_World_UnsetSky(void)
{
    VK_World_DestroySkyTextureArray();
    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
        if (vk_world.sky_images[i]) {
            if (vk_world.sky_is_procedural) {
                VK_UI_UnregisterImage(vk_world.sky_images[i]);
            }
            vk_world.sky_images[i] = 0;
        }
        vk_world.sky_descriptor_sets[i] = VK_NULL_HANDLE;
    }

    vk_world.sky_name[0] = '\0';
    vk_world.sky_fs_gen = 0;
    vk_world.sky_is_procedural = false;
    vk_world.sky_enabled = false;
    vk_world.sky_rotate = 0.0f;
    vk_world.sky_autorotate = false;
    memset(vk_world.sky_uv_inset, 0, sizeof(vk_world.sky_uv_inset));
    memset(vk_world.sky_face_first_vertex, 0, sizeof(vk_world.sky_face_first_vertex));
    memset(vk_world.sky_face_vertex_count, 0, sizeof(vk_world.sky_face_vertex_count));
    VectorSet(vk_world.sky_axis, 0.0f, 0.0f, 1.0f);
    VK_World_DestroySkyVertexBuffer();
    vk_world.sky_geometry_dirty = false;
}

static inline float VK_World_SkyU(float s, int axis)
{
    float inset = vk_world.sky_uv_inset[axis][0];
    if (inset <= 0.0f || inset >= 0.5f) {
        inset = 1.0f / 512.0f;
    }
    return Q_clipf((s + 1.0f) * 0.5f, inset, 1.0f - inset);
}

static inline float VK_World_SkyV(float t, int axis)
{
    float inset = vk_world.sky_uv_inset[axis][1];
    if (inset <= 0.0f || inset >= 0.5f) {
        inset = 1.0f / 512.0f;
    }
    return 1.0f - Q_clipf((t + 1.0f) * 0.5f, inset, 1.0f - inset);
}

static void VK_World_BuildSkyFaceVertex(float s, float t, int axis, float size,
                                        float lm_u, float lm_v, vk_world_vertex_t *out)
{
    vec3_t b = { s * size, t * size, size };
    vec3_t v;

    for (int j = 0; j < 3; j++) {
        int k = vk_world_sky_st_to_vec[axis][j];
        v[j] = (k < 0) ? -b[-k - 1] : b[k - 1];
    }

    *out = (vk_world_vertex_t){
        .pos = { v[0], v[1], v[2] },
        .uv = { VK_World_SkyU(s, axis), VK_World_SkyV(t, axis) },
        .lm_uv = { lm_u, lm_v },
        .color = COLOR_RGBA(255, 255, 255, 255).u32,
        .flags = VK_WORLD_VERTEX_FULLBRIGHT | VK_WORLD_VERTEX_SKY,
    };
}

static bool VK_World_UpdateSkyGeometry(void)
{
    if (!vk_world.sky_enabled || vk_world.lightmap_atlas_size <= 0) {
        vk_world.sky_vertex_count = 0;
        return true;
    }

    if (!vk_world.sky_geometry_dirty && vk_world.sky_vertex_buffer &&
        vk_world.sky_vertex_count == VK_WORLD_SKY_TOTAL_VERTS) {
        return true;
    }

    vk_world.sky_vertex_count = 0;

    memset(vk_world.sky_face_first_vertex, 0, sizeof(vk_world.sky_face_first_vertex));
    memset(vk_world.sky_face_vertex_count, 0, sizeof(vk_world.sky_face_vertex_count));

    vk_world_vertex_t verts[VK_WORLD_SKY_TOTAL_VERTS];
    const float lm_u = 0.5f / (float)vk_world.lightmap_atlas_size;
    const float lm_v = 0.5f / (float)vk_world.lightmap_atlas_size;
    const bool use_texture_array = vk_world.sky_array_descriptor_set != VK_NULL_HANDLE;

    const float size = max(512.0f, vk_world.sky_world_size);
    uint32_t out = 0;
    for (int face = 0; face < VK_WORLD_SKY_FACE_COUNT; face++) {
        const float min_s = -1.0f;
        const float max_s = 1.0f;
        const float min_t = -1.0f;
        const float max_t = 1.0f;
        // The dedicated sky-array pipeline reads the face layer from lm_uv.x.
        // Keep the white-lightmap coordinates for the validated six-texture
        // fallback, which continues to use the regular world fragment shader.
        const float face_lm_u = use_texture_array ? (float)face : lm_u;
        const float face_lm_v = use_texture_array ? 0.0f : lm_v;
        vk_world.sky_face_first_vertex[face] = out;
        vk_world.sky_face_vertex_count[face] = VK_WORLD_SKY_VERTS_PER_FACE;
        VK_World_BuildSkyFaceVertex(max_s, min_t, face, size, face_lm_u, face_lm_v,
                                    &verts[out + 0]);
        VK_World_BuildSkyFaceVertex(min_s, min_t, face, size, face_lm_u, face_lm_v,
                                    &verts[out + 1]);
        VK_World_BuildSkyFaceVertex(max_s, max_t, face, size, face_lm_u, face_lm_v,
                                    &verts[out + 2]);
        VK_World_BuildSkyFaceVertex(max_s, max_t, face, size, face_lm_u, face_lm_v,
                                    &verts[out + 3]);
        VK_World_BuildSkyFaceVertex(min_s, min_t, face, size, face_lm_u, face_lm_v,
                                    &verts[out + 4]);
        VK_World_BuildSkyFaceVertex(min_s, max_t, face, size, face_lm_u, face_lm_v,
                                    &verts[out + 5]);
        out += VK_WORLD_SKY_VERTS_PER_FACE;
    }

    if (!VK_World_UploadSkyVertices(verts, out)) {
        return false;
    }

    vk_world.sky_geometry_dirty = false;
    return true;
}

static inline uint32_t VK_World_SurfEdgeVertexIndex(const bsp_t *bsp, const msurfedge_t *surfedge)
{
    const medge_t *edge = &bsp->edges[surfedge->edge];
    return surfedge->vert ? edge->v[1] : edge->v[0];
}

static inline float VK_World_LightStyleWhiteForRefdef(const refdef_t *fd, byte style)
{
    if (style == 255)
        return 0.0f;

    if (!fd || !fd->lightstyles)
        return 1.0f;

    return fd->lightstyles[style].white;
}

static inline float VK_World_LightStyleWhite(byte style)
{
    return VK_World_LightStyleWhiteForRefdef(vk_world.current_fd, style);
}

static inline int VK_World_LightmapShift(void)
{
    if (!vk_map_overbright_bits) {
        return 0;
    }
    return Cvar_ClampInteger(vk_map_overbright_bits, 0, 4);
}

static inline int VK_World_LightmapCap(void)
{
    if (!vk_map_overbright_cap) {
        return 255;
    }
    return Cvar_ClampInteger(vk_map_overbright_cap, 0, 255);
}

float VK_World_LightmapModulate(void)
{
    if (!vk_gl_modulate || !vk_gl_modulate_world) {
        return 1.0f;
    }
    float mod = Cvar_ClampValue(vk_gl_modulate, 0, 1e6f) *
                Cvar_ClampValue(vk_gl_modulate_world, 0, 1e6f);
    if (Com_GameUsesQ1Runtime() && !Q1_CL_OverbrightEnabled()) {
        mod *= 0.5f;
    }
    return mod;
}

float VK_World_LightmapAdd(void)
{
    if (!vk_r_lightmap_brightness) {
        return 0.0f;
    }
    return Cvar_ClampValue(vk_r_lightmap_brightness, -1, 1);
}

float VK_World_EntityModulate(void)
{
    if (!vk_gl_modulate || !vk_gl_modulate_entities) {
        return 1.0f;
    }
    float mod = Cvar_ClampValue(vk_gl_modulate, 0, 1e6f) *
                Cvar_ClampValue(vk_gl_modulate_entities, 0, 1e6f);
    if (vk_doublelight_entities && vk_doublelight_entities->integer) {
        mod *= 2.0f;
    }
    if (Com_GameUsesQ1Runtime() && !Q1_CL_OverbrightEnabled()) {
        mod *= 0.5f;
    }
    return mod;
}

static float VK_World_LightmapSaturation(void)
{
    return vk_r_lightmap_saturation
        ? Cvar_ClampValue(vk_r_lightmap_saturation, 0, 1) : 1.0f;
}

float VK_World_Intensity(void)
{
    if (!vk_r_intensity) {
        return 1.0f;
    }
    float value = Cvar_ClampValue(vk_r_intensity, 1.0f, 5.0f);
    if (vk_intensity_legacy && vk_intensity_legacy->value != value) {
        Cvar_SetValue(vk_intensity_legacy, value, FROM_CODE);
    }
    return value;
}

float VK_World_GlowmapIntensity(void)
{
    if (!vk_r_glowmap_intensity) {
        return 1.0f;
    }
    return Cvar_ClampValue(vk_r_glowmap_intensity, 0.0f, 10.0f);
}

bool VK_World_Fullbright(void)
{
    return vk_r_fullbright && vk_r_fullbright->integer;
}

bool VK_World_SurfaceUsesIntensity(const bsp_t *bsp, const mface_t *face)
{
    if (!face || !face->texinfo) {
        return false;
    }

    const surfflags_t flags = face->texinfo->draw_flags;
    if (face->lightmap && bsp && bsp->has_bspx) {
        return true;
    }
    if (!(flags & SURF_COLOR_MASK)) {
        return true;
    }
    return !(flags & SURF_TRANS_MASK) &&
           strstr(face->texinfo->name, "lava") != NULL;
}

// Mirrors GL_ShiftLightmapBytes: applies the map overbright shift with a
// hue-preserving clamp, plus the optional hard cap.
static inline void VK_World_ShiftLightmapBytes(const byte in[3], vec3_t out)
{
    int shift = VK_World_LightmapShift();
    int cap = VK_World_LightmapCap();
    int r, g, b;

    if (shift > 0) {
        r = in[0] << shift;
        g = in[1] << shift;
        b = in[2] << shift;

        if ((r | g | b) > 255) {
            int max_c = r > g ? r : g;
            if (b > max_c)
                max_c = b;
            r = r * 255 / max_c;
            g = g * 255 / max_c;
            b = b * 255 / max_c;
        }
    } else {
        r = in[0];
        g = in[1];
        b = in[2];
    }

    if (cap < 255) {
        r = min(r, cap);
        g = min(g, cap);
        b = min(b, cap);
    }

    out[0] = r;
    out[1] = g;
    out[2] = b;
}

static inline void VK_World_AdjustLightColor(vec3_t color)
{
    VectorScale(color, 1.0f / 255.0f, color);
}

// Mirrors GL_AdjustColor for CPU-sampled entity light: brightness add,
// entity modulate, then lightmap saturation on top of the normalized
// style-accumulated sample.
static inline void VK_World_AdjustEntityLightColor(vec3_t color)
{
    float add = VK_World_LightmapAdd();
    float modulate = VK_World_EntityModulate();

    for (int i = 0; i < 3; i++) {
        color[i] = max((color[i] + add) * modulate, 0.0f);
    }

    const float saturation = VK_World_LightmapSaturation();
    if (saturation != 1.0f) {
        const float luminance = LUMINANCE(color[0], color[1], color[2]);
        color[0] = luminance + (color[0] - luminance) * saturation;
        color[1] = luminance + (color[1] - luminance) * saturation;
        color[2] = luminance + (color[2] - luminance) * saturation;
    }
}

static bool VK_World_SampleFaceLightmap(const mface_t *face, float s, float t, vec3_t out_color)
{
    if (!face || !face->lightmap || !out_color || face->lm_width < 1 || face->lm_height < 1) {
        return false;
    }

    int smax = face->lm_width;
    int tmax = face->lm_height;

    if (s < 0.0f || t < 0.0f || s > (float)(smax - 1) || t > (float)(tmax - 1)) {
        return false;
    }

    if (smax < 2 || tmax < 2) {
        const byte *lightmap = face->lightmap;
        VectorClear(out_color);
        for (int i = 0; i < face->numstyles; i++) {
            if (face->styles[i] == 255)
                break;

            vec3_t sample;
            VK_World_ShiftLightmapBytes(lightmap, sample);
            VectorMA(out_color, VK_World_LightStyleWhite(face->styles[i]), sample, out_color);
            lightmap += smax * tmax * 3;
        }
        VK_World_AdjustLightColor(out_color);
        return true;
    }

    int si = (int)s;
    int ti = (int)t;
    float fracu = s - si;
    float fracv = t - ti;

    si = max(0, min(smax - 2, si));
    ti = max(0, min(tmax - 2, ti));

    float w1 = (1.0f - fracu) * (1.0f - fracv);
    float w2 = fracu * (1.0f - fracv);
    float w3 = fracu * fracv;
    float w4 = (1.0f - fracu) * fracv;

    int style_bytes = smax * tmax * 3;
    const byte *lightmap = face->lightmap;

    VectorClear(out_color);

    for (int i = 0; i < face->numstyles; i++) {
        if (face->styles[i] == 255)
            break;

        const byte *b1 = &lightmap[3 * ((ti + 0) * smax + (si + 0))];
        const byte *b2 = &lightmap[3 * ((ti + 0) * smax + (si + 1))];
        const byte *b3 = &lightmap[3 * ((ti + 1) * smax + (si + 1))];
        const byte *b4 = &lightmap[3 * ((ti + 1) * smax + (si + 0))];

        vec3_t c1, c2, c3, c4, blended;
        VK_World_ShiftLightmapBytes(b1, c1);
        VK_World_ShiftLightmapBytes(b2, c2);
        VK_World_ShiftLightmapBytes(b3, c3);
        VK_World_ShiftLightmapBytes(b4, c4);

        blended[0] = w1 * c1[0] + w2 * c2[0] + w3 * c3[0] + w4 * c4[0];
        blended[1] = w1 * c1[1] + w2 * c2[1] + w3 * c3[1] + w4 * c4[1];
        blended[2] = w1 * c1[2] + w2 * c2[2] + w3 * c3[2] + w4 * c4[2];

        VectorMA(out_color, VK_World_LightStyleWhite(face->styles[i]), blended, out_color);
        lightmap += style_bytes;
    }

    VK_World_AdjustLightColor(out_color);
    return true;
}

static bool VK_World_DrawableFace(const mface_t *face)
{
    if (!face || !face->plane || !face->firstsurfedge)
        return false;

    if (face->numsurfedges < 3)
        return false;

    if (!face->texinfo)
        return false;

    surfflags_t flags = face->texinfo->draw_flags;
    if ((flags & SURF_NODRAW) && !(flags & SURF_SKY))
        return false;

    return true;
}

static bool VK_World_AllocAtlasBlock(int atlas_size, int *inuse, int width, int height, int *out_x, int *out_y)
{
    int best = atlas_size;
    int best_x = -1;

    for (int i = 0; i <= atlas_size - width; i++) {
        int best2 = 0;
        int j;
        for (j = 0; j < width; j++) {
            if (inuse[i + j] >= best) {
                i += j;
                break;
            }
            if (inuse[i + j] > best2) {
                best2 = inuse[i + j];
            }
        }

        if (j == width) {
            best = best2;
            best_x = i;
        }
    }

    if (best_x < 0 || best + height > atlas_size) {
        return false;
    }

    for (int i = 0; i < width; i++) {
        inuse[best_x + i] = best + height;
    }

    *out_x = best_x;
    *out_y = best;
    return true;
}

static bool VK_World_InitLightmapAtlasPixels(byte *pixels, int atlas_size,
                                             bool is_hdr)
{
    if (!pixels) {
        Com_SetLastError("Vulkan world: missing lightmap atlas pixels");
        return false;
    }

    const size_t bpp = is_hdr ? 8u : 4u;
    size_t atlas_bytes;
    if (!VK_World_ImageBytes(atlas_size, atlas_size, bpp,
                             &atlas_bytes, "lightmap atlas pixels")) {
        return false;
    }

    memset(pixels, 0, atlas_bytes);
    if (is_hdr) {
        uint16_t *dst = (uint16_t *)pixels;
        const uint16_t half_one = R_FloatToHalf(1.0f);
        dst[0] = half_one;
        dst[1] = half_one;
        dst[2] = half_one;
        dst[3] = half_one;
    } else {
        pixels[0] = 255;
        pixels[1] = 255;
        pixels[2] = 255;
        pixels[3] = 255;
    }
    return true;
}

static void VK_World_BuildFaceLightmapPixels(const mface_t *face,
                                             const vk_world_face_lightmap_t *face_lm,
                                             int atlas_size, const refdef_t *fd,
                                             byte *pixels, bool is_hdr)
{
    if (!face || !face_lm || !face_lm->has_lightmap || !face->lightmap || !pixels ||
        atlas_size < 1 || face_lm->width < 1 || face_lm->height < 1) {
        return;
    }

    int w = face_lm->width;
    int h = face_lm->height;
    int x = (int)face_lm->x - 1;
    int y = (int)face_lm->y - 1;
    const size_t bpp = is_hdr ? 8u : 4u;
    const bsp_t *bsp = vk_world.bsp;
    const int face_idx = (bsp && bsp->faces && face >= bsp->faces && face < bsp->faces + bsp->numfaces)
                       ? (int)(face - bsp->faces) : -1;
    const int nstyles = (face_idx >= 0) ? RLIT_FaceStyleCount(bsp, face_idx) : (int)face->numstyles;
    const uint32_t *hdr_base = (face_idx >= 0) ? RLIT_FaceLightmapHDR(bsp, face_idx) : face->lightmap_hdr;
    const byte *rgb_base = (face_idx >= 0) ? RLIT_FaceLightmapRGB(bsp, face_idx) : face->lightmap;
    const bool use_hdr_src = is_hdr && hdr_base != NULL;
    const size_t style_luxels = (size_t)w * (size_t)h;

    size_t style_bytes;
    if (!VK_World_ImageBytes(w, h, 3, &style_bytes, "face lightmap style")) {
        return;
    }

    const int lm_shift = VK_World_LightmapShift();
    const float hdr_shift_scale = (lm_shift > 0) ? (float)(1 << lm_shift)
                                : (lm_shift < 0) ? (1.0f / (float)(1 << -lm_shift))
                                : 1.0f;
    const float face_sky = (face_idx >= 0) ? R_MapLights_GetFaceSkyExposure(face_idx) : 1.0f;
    const bool face_sky_mixed = (face_idx >= 0) && R_MapLights_IsFaceSkyMixed(face_idx);
    uint8_t luxel_sky_stack[256];
    uint8_t *luxel_sky = NULL;
    if (face_sky_mixed && style_luxels > 0) {
        luxel_sky = (style_luxels <= sizeof(luxel_sky_stack))
            ? luxel_sky_stack : malloc(style_luxels);
        if (luxel_sky &&
            !R_MapLights_BuildFaceLuxelSky(bsp, face_idx, face, luxel_sky, w, h)) {
            if (luxel_sky != luxel_sky_stack) {
                free(luxel_sky);
            }
            luxel_sky = NULL;
        }
    }
    const uint16_t half_face_sky = is_hdr ? R_FloatToHalf(face_sky) : 0u;
    const byte byte_face_sky = (byte)Q_clip((int)(face_sky * 255.0f + 0.5f), 0, 255);

    for (int ty = 0; ty < h; ty++) {
        for (int tx = 0; tx < w; tx++) {
            vec3_t light;
            VectorClear(light);

            if (use_hdr_src) {
                const uint32_t *hstyle = hdr_base;
                const size_t luxel_index = (size_t)ty * (size_t)w + (size_t)tx;
                for (int s = 0; s < nstyles; s++) {
                    int st = (face_idx >= 0) ? RLIT_FaceStyleAt(bsp, face_idx, s) : (int)face->styles[s];
                    if (st == 255) {
                        break;
                    }
                    float sample[3];
                    Q1_BSP_DecodeRGB9E5Float(hstyle[luxel_index], sample);
                    const float weight =
                        VK_World_LightStyleWhiteForRefdef(fd, (byte)(st < MAX_LIGHTSTYLES ? st : 0)) *
                        hdr_shift_scale;
                    VectorMA(light, weight, sample, light);
                    hstyle += style_luxels;
                }
            } else {
                const byte *style_map = rgb_base ? rgb_base : face->lightmap;
                size_t pixel_index = ((size_t)ty * (size_t)w + (size_t)tx) * 3;
                for (int s = 0; s < nstyles; s++) {
                    int st = (face_idx >= 0) ? RLIT_FaceStyleAt(bsp, face_idx, s) : (int)face->styles[s];
                    if (st == 255) {
                        break;
                    }

                    vec3_t sample;
                    VK_World_ShiftLightmapBytes(style_map + pixel_index, sample);
                    VectorMA(light, VK_World_LightStyleWhiteForRefdef(fd, (byte)(st < MAX_LIGHTSTYLES ? st : 0)), sample, light);
                    style_map += style_bytes;
                }
            }

            if (!is_hdr) {
                VK_World_AdjustLightColor(light);
            } else {
                light[0] = max(0.0f, light[0]);
                light[1] = max(0.0f, light[1]);
                light[2] = max(0.0f, light[2]);
            }
            const float saturation = VK_World_LightmapSaturation();
            if (saturation != 1.0f) {
                const float luminance = LUMINANCE(light[0], light[1], light[2]);
                light[0] = luminance + (light[0] - luminance) * saturation;
                light[1] = luminance + (light[1] - luminance) * saturation;
                light[2] = luminance + (light[2] - luminance) * saturation;
            }

            byte *dst_bytes = pixels + (((size_t)(y + 1 + ty) * (size_t)atlas_size + (size_t)(x + 1 + tx)) * bpp);
            const size_t sky_idx = (size_t)ty * (size_t)w + (size_t)tx;
            if (is_hdr) {
                uint16_t *dst = (uint16_t *)dst_bytes;
                dst[0] = R_FloatToHalf(max(0.0f, min(65000.0f, light[0])));
                dst[1] = R_FloatToHalf(max(0.0f, min(65000.0f, light[1])));
                dst[2] = R_FloatToHalf(max(0.0f, min(65000.0f, light[2])));
                dst[3] = luxel_sky
                    ? R_FloatToHalf((float)luxel_sky[sky_idx] * (1.0f / 255.0f))
                    : half_face_sky;
            } else {
                light[0] = max(0.0f, min(8.0f, light[0]));
                light[1] = max(0.0f, min(8.0f, light[1]));
                light[2] = max(0.0f, min(8.0f, light[2]));
                dst_bytes[0] = (byte)min(255, (int)(light[0] * 255.0f + 0.5f));
                dst_bytes[1] = (byte)min(255, (int)(light[1] * 255.0f + 0.5f));
                dst_bytes[2] = (byte)min(255, (int)(light[2] * 255.0f + 0.5f));
                dst_bytes[3] = luxel_sky ? luxel_sky[sky_idx] : byte_face_sky;
            }
        }
    }
    if (luxel_sky && luxel_sky != luxel_sky_stack) {
        free(luxel_sky);
    }

    for (int tx = 0; tx < w; tx++) {
        byte *dst_top = pixels + (((size_t)y * (size_t)atlas_size + (size_t)(x + 1 + tx)) * bpp);
        byte *src_top = pixels + (((size_t)(y + 1) * (size_t)atlas_size + (size_t)(x + 1 + tx)) * bpp);
        byte *dst_bottom = pixels + (((size_t)(y + h + 1) * (size_t)atlas_size + (size_t)(x + 1 + tx)) * bpp);
        byte *src_bottom = pixels + (((size_t)(y + h) * (size_t)atlas_size + (size_t)(x + 1 + tx)) * bpp);
        memcpy(dst_top, src_top, bpp);
        memcpy(dst_bottom, src_bottom, bpp);
    }

    for (int ty = 0; ty < h; ty++) {
        byte *dst_left = pixels + (((size_t)(y + 1 + ty) * (size_t)atlas_size + (size_t)x) * bpp);
        byte *src_left = pixels + (((size_t)(y + 1 + ty) * (size_t)atlas_size + (size_t)(x + 1)) * bpp);
        byte *dst_right = pixels + (((size_t)(y + 1 + ty) * (size_t)atlas_size + (size_t)(x + w + 1)) * bpp);
        byte *src_right = pixels + (((size_t)(y + 1 + ty) * (size_t)atlas_size + (size_t)(x + w)) * bpp);
        memcpy(dst_left, src_left, bpp);
        memcpy(dst_right, src_right, bpp);
    }

    byte *dst_tl = pixels + (((size_t)y * (size_t)atlas_size + (size_t)x) * bpp);
    byte *src_tl = pixels + (((size_t)(y + 1) * (size_t)atlas_size + (size_t)(x + 1)) * bpp);
    byte *dst_tr = pixels + (((size_t)y * (size_t)atlas_size + (size_t)(x + w + 1)) * bpp);
    byte *src_tr = pixels + (((size_t)(y + 1) * (size_t)atlas_size + (size_t)(x + w)) * bpp);
    byte *dst_bl = pixels + (((size_t)(y + h + 1) * (size_t)atlas_size + (size_t)x) * bpp);
    byte *src_bl = pixels + (((size_t)(y + h) * (size_t)atlas_size + (size_t)(x + 1)) * bpp);
    byte *dst_br = pixels + (((size_t)(y + h + 1) * (size_t)atlas_size + (size_t)(x + w + 1)) * bpp);
    byte *src_br = pixels + (((size_t)(y + h) * (size_t)atlas_size + (size_t)(x + w)) * bpp);
    memcpy(dst_tl, src_tl, bpp);
    memcpy(dst_tr, src_tr, bpp);
    memcpy(dst_bl, src_bl, bpp);
    memcpy(dst_br, src_br, bpp);
}

static bool VK_World_RebuildLightmapAtlasPixels(const bsp_t *bsp,
                                                const vk_world_face_lightmap_t *face_lms,
                                                int atlas_size, const refdef_t *fd,
                                                byte *pixels, bool is_hdr)
{
    if (!bsp || !face_lms || atlas_size < 1 || !pixels) {
        return false;
    }

    if (!VK_World_InitLightmapAtlasPixels(pixels, atlas_size, is_hdr)) {
        return false;
    }

    for (int i = 0; i < bsp->numfaces; i++) {
        mface_t *face = &bsp->faces[i];

        if (!VK_World_DrawableFace(face)) {
            continue;
        }

        const vk_world_face_lightmap_t *face_lm = &face_lms[i];
        if (!face_lm->has_lightmap) {
            continue;
        }

        VK_World_BuildFaceLightmapPixels(face, face_lm, atlas_size, fd, pixels, is_hdr);
        for (int s = 0; s < face->numstyles && s < MAX_LIGHTMAPS; s++) {
            byte style = face->styles[s];
            if (style == 255) {
                break;
            }
            face->stylecache[s] = VK_World_LightStyleWhiteForRefdef(fd, style);
        }
    }

    return true;
}

static void VK_World_CacheLightStyles(const refdef_t *fd)
{
    for (int i = 0; i < MAX_LIGHTSTYLES; i++) {
        vk_world.style_cache[i] = VK_World_LightStyleWhiteForRefdef(fd, (byte)i);
    }

    vk_world.style_cache_valid = true;
}

static bool VK_World_FaceStyleDirty(const mface_t *face, const refdef_t *fd)
{
    for (int s = 0; s < face->numstyles && s < MAX_LIGHTMAPS; s++) {
        byte style = face->styles[s];
        if (style == 255) {
            break;
        }
        float white = VK_World_LightStyleWhiteForRefdef(fd, style);
        if (fabsf(white - face->stylecache[s]) > 0.0001f) {
            return true;
        }
    }
    if (vk_world.bsp && vk_world.bsp->relight &&
        vk_world.bsp->relight->any_face_exceeds_4_styles) {
        int fi = (int)(face - vk_world.bsp->faces);
        if (RLIT_FaceStyleCount(vk_world.bsp, fi) > MAX_LIGHTMAPS) {
            return true;
        }
    }
    return false;
}

static void VK_World_StampFaceStyleCache(mface_t *face, const refdef_t *fd)
{
    for (int s = 0; s < face->numstyles && s < MAX_LIGHTMAPS; s++) {
        byte style = face->styles[s];
        if (style == 255) {
            break;
        }
        face->stylecache[s] = VK_World_LightStyleWhiteForRefdef(fd, style);
    }
}

static bool VK_World_UploadLightmapDirtyRect(int x, int y, int w, int h)
{
    int atlas_size = vk_world.lightmap_atlas_size;
    if (!vk_world.lightmap_rgba || atlas_size <= 0 || w <= 0 || h <= 0 ||
        x < 0 || y < 0 || w > atlas_size || h > atlas_size ||
        x > atlas_size - w || y > atlas_size - h) {
        return false;
    }

    size_t bytes;
    if (!VK_World_ImageBytes(w, h, vk_world.lightmap_is_hdr ? 8u : 4u,
                             &bytes, "lightmap dirty rect")) {
        return false;
    }

    if (!VK_UI_UpdateImageRGBASubRectRows(vk_world.lightmap_handle, x, y, w, h,
                                          vk_world.lightmap_rgba, atlas_size)) {
        Com_SetLastError("Vulkan world: failed to upload lightmap dirty rect");
        return false;
    }

    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_WORLD, bytes);
    return true;
}

static bool VK_World_UpdateLightmapStyles(const refdef_t *fd)
{
    if (!vk_world.bsp || !vk_world.lightmap_handle || !vk_world.face_lms ||
        vk_world.lightmap_atlas_size < 1) {
        return true;
    }

    const bool cur_relight_indirect = RLIT_UseIndirectLightmaps();
    bool relight_indirect_changed = false;
    if (cur_relight_indirect != vk_world_relight_indirect_cached) {
        vk_world_relight_indirect_cached = cur_relight_indirect;
        if (vk_world.bsp->relight && vk_world.bsp->relight->has_indirect_lightmaps) {
            relight_indirect_changed = true;
            vk_world.style_cache_valid = false;
            if (vk_world.gpu_lm.map_ready) {
                if (vk_world.ctx && vk_world.ctx->device) {
                    vkDeviceWaitIdle(vk_world.ctx->device);
                }
                VK_World_BuildGpuLightmapMapData();
            }
        }
    }

    const uint32_t cur_sky_gen = R_MapLights_GetSkyDataGeneration();
    if (cur_sky_gen != vk_world_sky_data_gen_cached) {
        vk_world_sky_data_gen_cached = cur_sky_gen;
        relight_indirect_changed = true;
        vk_world.style_cache_valid = false;
        if (vk_world.gpu_lm.map_ready) {
            if (vk_world.ctx && vk_world.ctx->device) {
                vkDeviceWaitIdle(vk_world.ctx->device);
            }
            VK_World_BuildGpuLightmapMapData();
        }
    }

    const bool use_gpu_lm = vk_r_gpu_lightstyles && vk_r_gpu_lightstyles->integer &&
                            vk_world.gpu_lm.map_ready && vk_world.gpu_lm.pipelines_ready;
    if (use_gpu_lm) {
        const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
        vk_world.gpu_lm.frames[slot].pending_tiles = 0;

        vk_gpu_lm_params_t params;
        bool style_changed[MAX_LIGHTSTYLES];
        bool any_changed = false;
        for (int i = 0; i < MAX_LIGHTSTYLES; i++) {
            float w = VK_World_LightStyleWhiteForRefdef(fd, (byte)i);
            params.weights[i] = w;
            bool diff = !vk_world.style_cache_valid ||
                        fabsf(w - vk_world.style_cache[i]) > 0.0001f;
            style_changed[i] = diff;
            if (diff) any_changed = true;
        }

        const int cur_shift = VK_World_LightmapShift();
        const int cur_cap = VK_World_LightmapCap();
        const float cur_sat = VK_World_LightmapSaturation();
        const bool gains_changed = !vk_world.style_cache_valid ||
                                   vk_world.lightmap_built_shift != cur_shift ||
                                   vk_world.lightmap_built_cap != cur_cap ||
                                   fabsf(vk_world.lightmap_built_sat - cur_sat) > 0.0001f;

        if (!any_changed && !gains_changed) {
            return true;
        }

        const bool rebuild_all = gains_changed || style_changed[0];
        const uint32_t scan_count = rebuild_all
            ? vk_world.gpu_lm.num_faces : vk_world.gpu_lm.num_animated;

        uint32_t total_tiles = 0;
        for (uint32_t idx = 0; idx < scan_count; idx++) {
            uint32_t fi = rebuild_all ? idx : vk_world.gpu_lm.animated_indices[idx];
            const struct vk_gpu_lm_face_s *f = &vk_world.gpu_lm.faces[fi];
            if (!rebuild_all) {
                uint32_t ns = f->num_styles_flags & 0xFFu;
                bool dirty = false;
                for (uint32_t s = 0; s < ns; s++) {
                    uint32_t st = (f->packed_styles >> (s * 8u)) & 0xFFu;
                    if (st == 255u) break;
                    if (style_changed[st]) { dirty = true; break; }
                }
                if (!dirty) continue;
            }
            uint32_t tw = (f->width + 2u + 7u) >> 3;
            uint32_t th = (f->height + 2u + 7u) >> 3;
            total_tiles += tw * th;
        }

        VK_World_CacheLightStyles(fd);
        vk_world.lightmap_built_shift = cur_shift;
        vk_world.lightmap_built_cap = cur_cap;
        vk_world.lightmap_built_sat = cur_sat;

        if (total_tiles == 0) {
            return true;
        }

        size_t tile_bytes = (size_t)total_tiles * 2u * sizeof(uint32_t);
        if (!VK_World_EnsureGpuLmTileBuffer(slot, tile_bytes) ||
            !vk_world.gpu_lm.frames[slot].tile_mapped ||
            !vk_world.gpu_lm.frames[slot].params_mapped) {
            return false;
        }

        uint32_t *dst_tiles = (uint32_t *)vk_world.gpu_lm.frames[slot].tile_mapped;
        uint32_t out_t = 0;
        for (uint32_t idx = 0; idx < scan_count; idx++) {
            uint32_t fi = rebuild_all ? idx : vk_world.gpu_lm.animated_indices[idx];
            const struct vk_gpu_lm_face_s *f = &vk_world.gpu_lm.faces[fi];
            if (!rebuild_all) {
                uint32_t ns = f->num_styles_flags & 0xFFu;
                bool dirty = false;
                for (uint32_t s = 0; s < ns; s++) {
                    uint32_t st = (f->packed_styles >> (s * 8u)) & 0xFFu;
                    if (st == 255u) break;
                    if (style_changed[st]) { dirty = true; break; }
                }
                if (!dirty) continue;
            }
            uint32_t tw = (f->width + 2u + 7u) >> 3;
            uint32_t th = (f->height + 2u + 7u) >> 3;
            for (uint32_t ty = 0; ty < th; ty++) {
                for (uint32_t tx = 0; tx < tw; tx++) {
                    dst_tiles[out_t * 2u + 0u] = fi;
                    dst_tiles[out_t * 2u + 1u] = (tx << 16) | ty;
                    out_t++;
                }
            }
        }

        params.shift_val = cur_shift;
        params.cap_val = cur_cap;
        params.sat_scale = cur_sat;
        params.num_tiles = out_t;
        memcpy(vk_world.gpu_lm.frames[slot].params_mapped, &params, sizeof(params));
        vk_world.gpu_lm.frames[slot].pending_tiles = out_t;
        return true;
    }

    // Live rollback to CPU path if lightmap_rgba was freed while GPU path was active.
    if (!vk_world.lightmap_rgba) {
        const size_t bpp = vk_world.lightmap_is_hdr ? 8u : 4u;
        size_t atlas_bytes = 0;
        if (!VK_World_ImageBytes(vk_world.lightmap_atlas_size, vk_world.lightmap_atlas_size,
                                 bpp, &atlas_bytes, "lightmap rollback buffer")) {
            return true;
        }
        vk_world.lightmap_rgba = calloc(1, atlas_bytes);
        if (!vk_world.lightmap_rgba) {
            return true;
        }
        VK_World_RebuildLightmapAtlasPixels(vk_world.bsp, vk_world.face_lms,
                                            vk_world.lightmap_atlas_size, fd,
                                            vk_world.lightmap_rgba,
                                            vk_world.lightmap_is_hdr);
        vk_world.style_cache_valid = false;
    }

    const int cur_shift = VK_World_LightmapShift();
    const int cur_cap = VK_World_LightmapCap();
    const float cur_sat = VK_World_LightmapSaturation();
    const bool gains_changed =
        relight_indirect_changed ||
        vk_world.lightmap_built_shift != cur_shift ||
        vk_world.lightmap_built_cap != cur_cap ||
        fabsf(vk_world.lightmap_built_sat - cur_sat) > 0.0001f;
    const float style0_white = VK_World_LightStyleWhiteForRefdef(fd, 0);
    const bool style0_changed = !vk_world.style_cache_valid ||
        fabsf(style0_white - vk_world.style_cache[0]) > 0.0001f;

    int dirty_min_x = vk_world.lightmap_atlas_size;
    int dirty_min_y = vk_world.lightmap_atlas_size;
    int dirty_max_x = 0;
    int dirty_max_y = 0;
    int updated_faces = 0;
    uint64_t updated_face_texels = 0;
    const int atlas_size = vk_world.lightmap_atlas_size;
    const bool scan_animated_only = !gains_changed && !style0_changed &&
                                    vk_world.animated_lm_faces != NULL;
    const uint32_t scan_count = scan_animated_only
        ? vk_world.animated_lm_face_count : (uint32_t)vk_world.bsp->numfaces;

    for (uint32_t idx = 0; idx < scan_count; idx++) {
        const int i = scan_animated_only ? (int)vk_world.animated_lm_faces[idx] : (int)idx;
        mface_t *face = &vk_world.bsp->faces[i];

        // Cull off-screen world faces on animated style ticks; per-face
        // stylecache ensures any face entering PVS/frustum later catches up.
        if (!gains_changed &&
            VK_World_IsWorldFaceIndex(vk_world.bsp, i) &&
            face->drawframe != vk_world.drawframe) {
            continue;
        }

        if (!scan_animated_only && !VK_World_DrawableFace(face)) {
            continue;
        }

        const vk_world_face_lightmap_t *face_lm = &vk_world.face_lms[i];
        if (!face_lm->has_lightmap ||
            (!gains_changed && !VK_World_FaceStyleDirty(face, fd))) {
            continue;
        }

        VK_World_BuildFaceLightmapPixels(face, face_lm, atlas_size, fd,
                                         vk_world.lightmap_rgba,
                                         vk_world.lightmap_is_hdr);
        VK_World_StampFaceStyleCache(face, fd);

        int face_x = max(0, (int)face_lm->x - 1);
        int face_y = max(0, (int)face_lm->y - 1);
        int face_x2 = min(atlas_size, (int)face_lm->x + (int)face_lm->width + 1);
        int face_y2 = min(atlas_size, (int)face_lm->y + (int)face_lm->height + 1);
        int face_w = max(0, face_x2 - face_x);
        int face_h = max(0, face_y2 - face_y);

        dirty_min_x = min(dirty_min_x, face_x);
        dirty_min_y = min(dirty_min_y, face_y);
        dirty_max_x = max(dirty_max_x, face_x2);
        dirty_max_y = max(dirty_max_y, face_y2);
        updated_face_texels += (uint64_t)face_w * (uint64_t)face_h;
        if (vk_world.dirty_lm_faces && updated_faces < vk_world.bsp->numfaces) {
            vk_world.dirty_lm_faces[updated_faces] = (uint32_t)i;
        }
        updated_faces++;
    }

    if (updated_faces > 0) {
        dirty_min_x = max(0, min(atlas_size, dirty_min_x));
        dirty_min_y = max(0, min(atlas_size, dirty_min_y));
        dirty_max_x = max(0, min(atlas_size, dirty_max_x));
        dirty_max_y = max(0, min(atlas_size, dirty_max_y));

        int dirty_w = dirty_max_x - dirty_min_x;
        int dirty_h = dirty_max_y - dirty_min_y;
        uint64_t bbox_texels = (uint64_t)max(dirty_w, 0) * (uint64_t)max(dirty_h, 0);
        if (!gains_changed && vk_world.dirty_lm_faces &&
            updated_faces <= 4096 &&
            updated_face_texels * 2ULL < bbox_texels) {
            for (int k = 0; k < updated_faces; k++) {
                const vk_world_face_lightmap_t *face_lm =
                    &vk_world.face_lms[vk_world.dirty_lm_faces[k]];
                int fx = max(0, (int)face_lm->x - 1);
                int fy = max(0, (int)face_lm->y - 1);
                int fx2 = min(atlas_size, (int)face_lm->x + (int)face_lm->width + 1);
                int fy2 = min(atlas_size, (int)face_lm->y + (int)face_lm->height + 1);
                int fw = fx2 - fx;
                int fh = fy2 - fy;
                if (fw > 0 && fh > 0 &&
                    !VK_World_UploadLightmapDirtyRect(fx, fy, fw, fh)) {
                    return false;
                }
            }
        } else if (dirty_w > 0 && dirty_h > 0) {
            if (!VK_World_UploadLightmapDirtyRect(dirty_min_x, dirty_min_y, dirty_w, dirty_h)) {
                return false;
            }
        }

        if (vk_lightmap_debug && vk_lightmap_debug->integer > 0) {
            size_t atlas_area;
            size_t rect_area;
            if (!VK_World_ImageBytes(vk_world.lightmap_atlas_size, vk_world.lightmap_atlas_size, 1,
                                     &atlas_area, "lightmap debug atlas area") ||
                !VK_World_ImageBytes(dirty_w, dirty_h, 1,
                                     &rect_area, "lightmap debug dirty rect")) {
                return false;
            }

            float coverage = (100.0f * (float)rect_area) / (float)atlas_area;
            Com_Printf("vk_lightmap_debug: faces=%d rect=%dx%d@%d,%d (%.2f%% atlas)\n",
                       updated_faces, dirty_w, dirty_h,
                       dirty_min_x, dirty_min_y, coverage);
        }
    } else if (vk_lightmap_debug && vk_lightmap_debug->integer > 1) {
        Com_Printf("vk_lightmap_debug: no visible lightmapped faces updated\n");
    }

    VK_World_CacheLightStyles(fd);
    vk_world.lightmap_built_shift = cur_shift;
    vk_world.lightmap_built_cap = cur_cap;
    vk_world.lightmap_built_sat = cur_sat;
    return true;
}

// The shared BSP loader supplies DECOUPLED_LM coordinates directly, but
// legacy Quake II faces only contain texture axes and a light-data offset.
// OpenGL derives their 16-unit lightmap grid while building surface vertices;
// Vulkan must do the same before atlas allocation and CPU light queries.
static void VK_World_PrepareLightmapGeometry(bsp_t *bsp)
{
    if (!bsp || !bsp->faces || bsp->numfaces <= 0) {
        return;
    }

    int prepared = 0;
    int rejected = 0;
    int n64surfs = 0;

    for (int face_index = 0; face_index < bsp->numfaces; face_index++) {
        const mface_t *face = &bsp->faces[face_index];
        if (face->texinfo &&
            (face->texinfo->draw_flags &
             (SURF_N64_UV | SURF_N64_SCROLL_X | SURF_N64_SCROLL_Y))) {
            n64surfs++;
        }
    }

    for (int face_index = 0; face_index < bsp->numfaces; face_index++) {
        mface_t *face = &bsp->faces[face_index];
        if (!face->lightmap) {
            continue;
        }

        if (!face->texinfo || !face->firstsurfedge || face->numsurfedges < 3) {
            face->lightmap = NULL;
            rejected++;
            continue;
        }

        if (!R_Liquids_FaceAllowsLightmap(bsp, n64surfs, face->texinfo->draw_flags)) {
            face->lightmap = NULL;
            face->lightmap_hdr = NULL;
            continue;
        }

        const bool optional_liquid = (face->texinfo->draw_flags & SURF_WARP) != 0;

        if (!bsp->lm_decoupled) {
            double mins[2] = { 99999.0, 99999.0 };
            double maxs[2] = { -99999.0, -99999.0 };

            for (int edge_index = 0; edge_index < face->numsurfedges; edge_index++) {
                const msurfedge_t *surfedge = &face->firstsurfedge[edge_index];
                const medge_t *edge = &bsp->edges[surfedge->edge];
                const vec3_t point = {
                    bsp->vertices[edge->v[surfedge->vert]].point[0],
                    bsp->vertices[edge->v[surfedge->vert]].point[1],
                    bsp->vertices[edge->v[surfedge->vert]].point[2],
                };

                for (int axis = 0; axis < 2; axis++) {
                    double tc = (double)point[0] * face->texinfo->axis[axis][0] +
                                (double)point[1] * face->texinfo->axis[axis][1] +
                                (double)point[2] * face->texinfo->axis[axis][2] +
                                face->texinfo->offset[axis];
                    mins[axis] = min(mins[axis], tc);
                    maxs[axis] = max(maxs[axis], tc);
                }
            }

            double block_mins[2] = {
                floor(mins[0] / 16.0), floor(mins[1] / 16.0)
            };
            double block_maxs[2] = {
                ceil(maxs[0] / 16.0), ceil(maxs[1] / 16.0)
            };
            double width = block_maxs[0] - block_mins[0] + 1.0;
            double height = block_maxs[1] - block_mins[1] + 1.0;

            if (!isfinite(width) || !isfinite(height) ||
                width < 1.0 || height < 1.0 ||
                width > VK_WORLD_MAX_LIGHTMAP_EXTENT ||
                height > VK_WORLD_MAX_LIGHTMAP_EXTENT) {
                if (!optional_liquid) {
                    Com_WPrintf("Vulkan world: bad legacy lightmap extents on face %d: %.0f x %.0f\n",
                                face_index, width, height);
                }
                face->lightmap = NULL;
                rejected++;
                continue;
            }

            VectorScale(face->texinfo->axis[0], 1.0f / 16.0f,
                        face->lm_axis[0]);
            VectorScale(face->texinfo->axis[1], 1.0f / 16.0f,
                        face->lm_axis[1]);
            face->lm_offset[0] = face->texinfo->offset[0] / 16.0f -
                                 (float)block_mins[0];
            face->lm_offset[1] = face->texinfo->offset[1] / 16.0f -
                                 (float)block_mins[1];
            face->lm_scale[0] = 16.0f;
            face->lm_scale[1] = 16.0f;
            face->lm_width = (uint16_t)width;
            face->lm_height = (uint16_t)height;
        } else {
            float s_length = VectorLength(face->lm_axis[0]);
            float t_length = VectorLength(face->lm_axis[1]);
            face->lm_scale[0] = s_length > 0.0f ? 1.0f / s_length : 0.0f;
            face->lm_scale[1] = t_length > 0.0f ? 1.0f / t_length : 0.0f;
        }

        int width = face->lm_width;
        int height = face->lm_height;
        if (width < 1 || height < 1 ||
            width > VK_WORLD_MAX_LIGHTMAP_EXTENT ||
            height > VK_WORLD_MAX_LIGHTMAP_EXTENT) {
            if (!optional_liquid) {
                Com_WPrintf("Vulkan world: bad lightmap extents on face %d: %d x %d\n",
                            face_index, width, height);
            }
            face->lightmap = NULL;
            rejected++;
            continue;
        }

        const int face_nstyles = RLIT_FaceStyleCount(bsp, face_index);
        size_t style_bytes = (size_t)width * (size_t)height * 3u;
        size_t required_bytes = style_bytes * (size_t)face_nstyles;
        if (!bsp->lightmap) {
            face->lightmap = NULL;
            rejected++;
            continue;
        }
        ptrdiff_t light_offset = face->lightmap - bsp->lightmap;
        if (light_offset < 0 ||
            (size_t)light_offset > (size_t)bsp->numlightmapbytes ||
            required_bytes > (size_t)bsp->numlightmapbytes - (size_t)light_offset) {
            if (!optional_liquid) {
                Com_WPrintf("Vulkan world: bad lightmap bounds on face %d\n", face_index);
            }
            face->lightmap = NULL;
            face->lightmap_hdr = NULL;
            rejected++;
            continue;
        }

        if (face->lightmap_hdr) {
            const size_t required_luxels =
                (size_t)width * (size_t)height * (size_t)face_nstyles;
            const ptrdiff_t hdr_offset = bsp->lightmap_hdr
                ? (face->lightmap_hdr - bsp->lightmap_hdr) : -1;
            if (!bsp->lightmap_hdr || hdr_offset < 0 ||
                (size_t)hdr_offset > (size_t)bsp->numlightmap_hdr_luxels ||
                required_luxels >
                    (size_t)bsp->numlightmap_hdr_luxels - (size_t)hdr_offset) {
                face->lightmap_hdr = NULL;
            }
        }

        prepared++;
    }

    Com_DPrintf("VK_World_PrepareLightmapGeometry: mode=%s prepared=%d rejected=%d\n",
                bsp->lm_decoupled ? "decoupled" : "legacy", prepared, rejected);
}

static bool VK_World_BuildLightmapAtlas(const bsp_t *bsp,
                                        const refdef_t *fd,
                                        vk_world_face_lightmap_t **out_faces,
                                        int *out_atlas_size,
                                        byte **out_rgba,
                                        bool *out_is_hdr)
{
    if (!bsp || !out_faces || !out_atlas_size || !out_rgba || !out_is_hdr) {
        return false;
    }

    if (bsp->numfaces <= 0) {
        return false;
    }

    const bool is_hdr = bsp->lightmap_hdr != NULL;
    const size_t bpp = is_hdr ? 8u : 4u;

    size_t face_lm_bytes;
    if (!VK_World_ArrayBytes((size_t)bsp->numfaces, sizeof(vk_world_face_lightmap_t),
                             &face_lm_bytes, "face lightmap table")) {
        return false;
    }

    vk_world_face_lightmap_t *face_lms = calloc(1, face_lm_bytes);
    if (!face_lms) {
        Com_SetLastError("Vulkan world: out of memory for face lightmap table");
        return false;
    }

    static const int atlas_candidates[] = { 1024, 2048, 4096 };

    /* Pre-sum required solid face lightmap area and max single-block dimension
     * so large maps skip doomed smaller atlas sizes on the first try. */
    uint64_t required_area = 1u; /* reserved (0,0) fullbright texel */
    int max_required_dim = 1;
    for (int i = 0; i < bsp->numfaces; i++) {
        const mface_t *face = &bsp->faces[i];
        if (!VK_World_DrawableFace(face) || !face->lightmap ||
            face->lm_width < 1 || face->lm_height < 1 ||
            (face->texinfo->draw_flags & SURF_WARP)) {
            continue;
        }
        int bw = face->lm_width + 2;
        int bh = face->lm_height + 2;
        required_area += (uint64_t)bw * (uint64_t)bh;
        if (bw > max_required_dim) {
            max_required_dim = bw;
        }
        if (bh > max_required_dim) {
            max_required_dim = bh;
        }
    }

    for (size_t cand = 0; cand < q_countof(atlas_candidates); cand++) {
        const int atlas_size = atlas_candidates[cand];
        if (atlas_size < max_required_dim ||
            (uint64_t)atlas_size * (uint64_t)atlas_size < required_area) {
            continue;
        }
        size_t atlas_bytes;
        if (!VK_World_ImageBytes(atlas_size, atlas_size, bpp,
                                 &atlas_bytes, "lightmap atlas")) {
            free(face_lms);
            return false;
        }

        size_t inuse_bytes;
        if (!VK_World_ArrayBytes((size_t)atlas_size, sizeof(int),
                                 &inuse_bytes, "lightmap atlas columns")) {
            free(face_lms);
            return false;
        }

        int *inuse = calloc(1, inuse_bytes);
        if (!inuse) {
            free(face_lms);
            Com_SetLastError("Vulkan world: out of memory building lightmap atlas");
            return false;
        }

        memset(face_lms, 0, face_lm_bytes);

        // Reserve (0,0) as fullbright texel for surfaces without lightmaps.
        inuse[0] = 1;

        bool failed = false;

        /* Pack solid/required faces first (pass 0), then optional SURF_WARP
         * liquid faces (pass 1) so liquids can never cause atlas exhaustion. */
        for (int pass = 0; pass < 2 && !failed; pass++) {
            for (int i = 0; i < bsp->numfaces; i++) {
                const mface_t *face = &bsp->faces[i];

                if (!VK_World_DrawableFace(face) || !face->lightmap || face->lm_width < 1 || face->lm_height < 1) {
                    continue;
                }

                const bool is_liquid = (face->texinfo->draw_flags & SURF_WARP) != 0;
                if ((pass == 0 && is_liquid) || (pass == 1 && !is_liquid)) {
                    continue;
                }

                int w = face->lm_width;
                int h = face->lm_height;
                int block_w = w + 2;
                int block_h = h + 2;

                if (block_w > atlas_size || block_h > atlas_size) {
                    if (is_liquid) {
                        continue;
                    }
                    failed = true;
                    break;
                }

                int x = 0;
                int y = 0;
                if (!VK_World_AllocAtlasBlock(atlas_size, inuse, block_w, block_h, &x, &y)) {
                    if (is_liquid) {
                        continue;
                    }
                    failed = true;
                    break;
                }

                face_lms[i].has_lightmap = true;
                face_lms[i].x = (uint16_t)(x + 1);
                face_lms[i].y = (uint16_t)(y + 1);
                face_lms[i].width = (uint16_t)w;
                face_lms[i].height = (uint16_t)h;
            }
        }

        free(inuse);

        if (!failed) {
            byte *rgba = calloc(1, atlas_bytes);
            if (!rgba) {
                free(face_lms);
                Com_SetLastError("Vulkan world: out of memory building lightmap atlas");
                return false;
            }
            if (VK_World_RebuildLightmapAtlasPixels(bsp, face_lms, atlas_size, fd, rgba, is_hdr)) {
                *out_faces = face_lms;
                *out_atlas_size = atlas_size;
                *out_rgba = rgba;
                *out_is_hdr = is_hdr;
                return true;
            }
            free(rgba);
        }
    }

    free(face_lms);
    Com_SetLastError("Vulkan world: failed to pack lightmap atlas");
    return false;
}

static qhandle_t VK_World_GetFaceTexture(const bsp_t *bsp, const mface_t *face,
                                         qhandle_t *texture_handles, vec2_t *texture_inv_sizes)
{
    if (!bsp || !face || !face->texinfo || !texture_handles || !texture_inv_sizes) {
        return 0;
    }

    int tex_index = (int)(face->texinfo - bsp->texinfo);
    if (tex_index < 0 || tex_index >= bsp->numtexinfo) {
        return 0;
    }

    if (texture_handles[tex_index]) {
        return texture_handles[tex_index];
    }

    char path[MAX_QPATH];
    imageflags_t flags = IF_REPEAT;
    if (face->texinfo->draw_flags & SURF_WARP) {
        flags |= IF_TURBULENT;
    }

    qhandle_t handle = 0;
    int tex_w = 0;
    int tex_h = 0;

    if (bsp->q1_data) {
        const q1_bsp_data_t *q1 = bsp->q1_data;
        int mt_idx = q1->texinfo_miptex ? q1->texinfo_miptex[tex_index] : -1;
        const q1_miptex_t *mt = (mt_idx >= 0 && mt_idx < q1->num_miptex)
                                    ? &q1->miptex[mt_idx] : NULL;
        if (mt && mt->rgba) {
            Q_snprintf(path, sizeof(path), "*q1tex_%08x_%d_%s",
                       bsp->checksum, mt_idx, mt->name);
            int lw = (mt->sky_layer_w > 0) ? mt->sky_layer_w : 128;
            int lh = (mt->sky_layer_h > 0) ? mt->sky_layer_h : 128;
            int reg_w = mt->is_sky ? lw : mt->width;
            int reg_h = mt->is_sky ? lh : mt->height;
            byte *reg_px = mt->is_sky ? (mt->rgba + (size_t)lw * (size_t)lh * 4u) : mt->rgba;
            if (mt->is_fence) {
                flags |= IF_TRANSPARENT;
            }
            const bool allow_ext = Q1_BSP_AllowExternalTextures();
            if (!mt->is_sky && allow_ext && mt->ext_path[0]) {
                handle = VK_UI_RegisterImage(mt->ext_path, IT_WALL, flags | IF_KEEP_EXTENSION | IF_OPTIONAL);
            }
            if (!handle) {
                handle = VK_UI_RegisterRawImage(path, reg_w, reg_h, reg_px, IT_WALL, flags);
            }
            if (handle) {
                if (allow_ext && mt->ext_glow_path[0]) {
                    VK_UI_AttachGlowmapPath(handle, mt->ext_glow_path);
                } else if (mt->glow_rgba) {
                    VK_UI_AttachRawGlowmap(handle, mt->width, mt->height, mt->glow_rgba);
                }
            }
            tex_w = mt->width;
            tex_h = mt->height;
        }
    } else {
        if (Com_GameIsHeretic2() && (face->texinfo->c.flags & H2_SURF_ALPHA_TEXTURE)) {
            flags |= IF_TRANSPARENT;
        }
        const char *wal_ext = bsp->is_sin_rbsp ? ".swl"
                              : bsp->is_sof_bsp ? ".m32"
                              : Com_GameIsHeretic2() ? ".m8"
                              : Com_GameIsKingpin() ? ".tga" : ".wal";
        Q_concat(path, sizeof(path), "textures/", face->texinfo->name, wal_ext);
        handle = VK_UI_RegisterImage(path, IT_WALL, flags);
        if (handle) {
            VK_UI_GetPicSize(&tex_w, &tex_h, handle);
        }
    }
    if (!handle) {
        return 0;
    }

    if (tex_w <= 0 || tex_h <= 0) {
        tex_w = 64;
        tex_h = 64;
    }

    texture_handles[tex_index] = handle;
    texture_inv_sizes[tex_index][0] = 1.0f / (float)tex_w;
    texture_inv_sizes[tex_index][1] = 1.0f / (float)tex_h;
    return handle;
}

#define VK_WORLD_DS_KEY(h) VK_HandleU64(h)

typedef struct {
    vk_world_material_t mat;
    uint32_t old_index;
} vk_world_material_sort_t;

static uint32_t VK_World_MaterialSortClass(uint32_t flags, uint8_t vertex_flags)
{
    if (flags & VK_WORLD_BATCH_SKY) {
        return 4u;
    }
    if (flags & VK_WORLD_BATCH_ALPHA) {
        return 3u;
    }
    if ((vertex_flags & (VK_WORLD_VERTEX_LIGHTMAPPED | VK_WORLD_VERTEX_GLOWMAP)) ==
        (VK_WORLD_VERTEX_LIGHTMAPPED | VK_WORLD_VERTEX_GLOWMAP)) {
        return 1u;
    }
    if (vertex_flags & VK_WORLD_VERTEX_LIGHTMAPPED) {
        return 0u;
    }
    return 2u;
}

static int VK_World_CompareMaterialSort(const void *a, const void *b)
{
    const vk_world_material_sort_t *la = (const vk_world_material_sort_t *)a;
    const vk_world_material_sort_t *lb = (const vk_world_material_sort_t *)b;
    uint32_t ca = VK_World_MaterialSortClass(la->mat.flags, la->mat.vertex_flags);
    uint32_t cb = VK_World_MaterialSortClass(lb->mat.flags, lb->mat.vertex_flags);
    if (ca != cb) {
        return ca < cb ? -1 : 1;
    }
    if (la->mat.vertex_flags != lb->mat.vertex_flags) {
        return la->mat.vertex_flags < lb->mat.vertex_flags ? -1 : 1;
    }
    if (la->mat.flags != lb->mat.flags) {
        return la->mat.flags < lb->mat.flags ? -1 : 1;
    }
    uint64_t da = VK_WORLD_DS_KEY(la->mat.descriptor_set);
    uint64_t db = VK_WORLD_DS_KEY(lb->mat.descriptor_set);
    if (da != db) {
        return da < db ? -1 : 1;
    }
    return la->old_index < lb->old_index ? -1 : (la->old_index > lb->old_index ? 1 : 0);
}

static void VK_World_FreeSubdivMeshes(r_liquid_subdiv_mesh_t *meshes, int count)
{
    if (!meshes) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        R_Liquids_FreeSubdivMesh(&meshes[i]);
    }
    free(meshes);
}

typedef struct {
    const bsp_t             *bsp;
    const int               *face_indices;
    r_liquid_subdiv_mesh_t  *subdiv_meshes;
} vk_liquid_subdiv_ctx_t;

static void vk_liquid_subdiv_worker(void *ctx_ptr, uint32_t begin, uint32_t end,
                                    job_exec_ctx_t *jctx)
{
    (void)jctx;
    vk_liquid_subdiv_ctx_t *c = (vk_liquid_subdiv_ctx_t *)ctx_ptr;
    const bsp_t *bsp = c->bsp;
    vec3_t stack_pts[64];

    for (uint32_t k = begin; k < end; ++k) {
        const int i = c->face_indices[k];
        const mface_t *face = &bsp->faces[i];
        vec3_t fn;
        VectorCopy(face->plane->normal, fn);
        if (face->drawflags & DSURF_PLANEBACK) {
            VectorInverse(fn);
        }
        vec3_t *pts = stack_pts;
        if (face->numsurfedges > (int)q_countof(stack_pts)) {
            pts = malloc((size_t)face->numsurfedges * sizeof(*pts));
        }
        if (!pts) {
            continue;
        }
        for (int e = 0; e < face->numsurfedges; ++e) {
            uint32_t vi = VK_World_SurfEdgeVertexIndex(bsp, &face->firstsurfedge[e]);
            VectorCopy(bsp->vertices[vi].point, pts[e]);
        }
        if (fabsf(fn[2]) <= .70f && R_Liquids_IsWaterfall(face))
            (void)R_Liquids_SubdivideFall(pts, face->numsurfedges, fn, &c->subdiv_meshes[i]);
        else
            (void)R_Liquids_SubdividePoly(pts, face->numsurfedges, fn,
                                          bsp, true, &c->subdiv_meshes[i]);
        if (pts != stack_pts) {
            free(pts);
        }
    }
}

static bool VK_World_BuildMesh(vk_world_vertex_t **out_vertices,
                               uint32_t *out_vertex_count,
                               uint32_t *out_total_indices,
                               vk_world_material_t **out_materials,
                               uint32_t *out_material_count,
                               vk_world_face_info_t **out_face_infos,
                               uint32_t *out_face_info_count,
                               uint32_t **out_subdiv_indices,
                               uint32_t *out_subdiv_index_count,
                               uint32_t *out_alpha_face_total,
                               bool *out_has_trans_warp,
                               bool *out_has_bloom_emission,
                               const vk_world_face_lightmap_t *face_lms,
                               int atlas_size)
{
    if (!out_vertices || !out_vertex_count || !out_total_indices ||
        !out_materials || !out_material_count || !out_face_infos ||
        !out_face_info_count || !out_subdiv_indices ||
        !out_subdiv_index_count || !out_alpha_face_total ||
        !out_has_trans_warp || !out_has_bloom_emission ||
        !face_lms || atlas_size < 1 || !vk_world.bsp) {
        return false;
    }

    const bsp_t *bsp = vk_world.bsp;
    if (bsp->q1_data) {
        Q1_BSP_RefreshExternalTextures(bsp);
    }
    if (bsp->numtexinfo <= 0) {
        Com_SetLastError("Vulkan world: map has no texinfo");
        return false;
    }

    r_liquid_subdiv_mesh_t *subdiv_meshes = NULL;
    int *liquid_faces = NULL;
    uint32_t liquid_face_count = 0;
    uint32_t liquid_face_cap = 0;
    for (int i = 0; i < bsp->numfaces; ++i) {
        if (!VK_World_IsWorldFaceIndex(bsp, i)) {
            continue;
        }
        const mface_t *face = &bsp->faces[i];
        if (!VK_World_DrawableFace(face)) {
            continue;
        }
        if (face->texinfo && (face->texinfo->draw_flags & SURF_WARP) &&
            face->plane && face->numsurfedges >= 3 &&
            (fabsf(face->plane->normal[2]) > 0.70f || R_Liquids_IsWaterfall(face))) {
            if (liquid_face_count >= liquid_face_cap) {
                uint32_t next_cap = liquid_face_cap ? liquid_face_cap * 2u : 64u;
                int *grown = realloc(liquid_faces, (size_t)next_cap * sizeof(*grown));
                if (grown) {
                    liquid_faces = grown;
                    liquid_face_cap = next_cap;
                }
            }
            if (liquid_face_count < liquid_face_cap) {
                liquid_faces[liquid_face_count++] = i;
            }
        }
    }

    if (liquid_face_count > 0) {
        subdiv_meshes = calloc((size_t)bsp->numfaces, sizeof(*subdiv_meshes));
        if (subdiv_meshes) {
            vk_liquid_subdiv_ctx_t sctx = {
                .bsp = bsp,
                .face_indices = liquid_faces,
                .subdiv_meshes = subdiv_meshes,
            };
            if (liquid_face_count >= 2u && Jobs_IsThreaded()) {
                Jobs_ParallelFor("vk_liquid_subdiv", liquid_face_count, 1u,
                                 JOB_PRIORITY_HIGH, vk_liquid_subdiv_worker,
                                 &sctx, NULL);
            } else {
                vk_liquid_subdiv_worker(&sctx, 0u, liquid_face_count, NULL);
            }
        }
    }
    free(liquid_faces);

    uint64_t unique_vert_count = 0;
    uint64_t triangle_count = 0;
    uint64_t subdiv_index_total = 0;
    for (int i = 0; i < bsp->numfaces; ++i) {
        if (!VK_World_IsWorldFaceIndex(bsp, i)) {
            continue;
        }
        const mface_t *face = &bsp->faces[i];
        if (!VK_World_DrawableFace(face)) {
            continue;
        }
        if (subdiv_meshes && subdiv_meshes[i].num_indices >= 3u) {
            unique_vert_count += subdiv_meshes[i].num_verts;
            triangle_count += subdiv_meshes[i].num_indices / 3u;
            subdiv_index_total += subdiv_meshes[i].num_indices;
            continue;
        }
        unique_vert_count += (uint64_t)face->numsurfedges;
        triangle_count += (uint64_t)(face->numsurfedges - 2);
    }

    if (!triangle_count || !unique_vert_count) {
        VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
        *out_vertices = NULL;
        *out_vertex_count = 0;
        *out_total_indices = 0;
        *out_materials = NULL;
        *out_material_count = 0;
        *out_face_infos = NULL;
        *out_face_info_count = 0;
        *out_subdiv_indices = NULL;
        *out_subdiv_index_count = 0;
        *out_alpha_face_total = 0;
        *out_has_trans_warp = false;
        *out_has_bloom_emission = false;
        return true;
    }

    if (triangle_count > UINT32_MAX / 3 || unique_vert_count > UINT32_MAX ||
        subdiv_index_total > UINT32_MAX) {
        VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
        Com_SetLastError("Vulkan world: mesh vertex/index count overflow");
        return false;
    }

    size_t vertex_bytes = 0;
    size_t face_info_bytes = 0;
    size_t texture_handle_bytes = 0;
    size_t texture_ds_bytes = 0;
    size_t texture_inv_size_bytes = 0;
    if (!VK_World_ArrayBytes((size_t)unique_vert_count, sizeof(vk_world_vertex_t),
                             &vertex_bytes, "mesh vertex") ||
        !VK_World_ArrayBytes((size_t)bsp->numfaces, sizeof(vk_world_face_info_t),
                             &face_info_bytes, "mesh face info") ||
        !VK_World_ArrayBytes((size_t)bsp->numtexinfo, sizeof(qhandle_t),
                             &texture_handle_bytes, "texture handle map") ||
        !VK_World_ArrayBytes((size_t)bsp->numtexinfo, sizeof(VkDescriptorSet),
                             &texture_ds_bytes, "texture descriptor map") ||
        !VK_World_ArrayBytes((size_t)bsp->numtexinfo, sizeof(vec2_t),
                             &texture_inv_size_bytes, "texture size map")) {
        VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
        return false;
    }

    vk_world_vertex_t *vertices = malloc(vertex_bytes);
    vk_world_face_info_t *face_infos = calloc(1, face_info_bytes);
    qhandle_t *texture_handles = calloc(1, texture_handle_bytes);
    VkDescriptorSet *texture_ds = calloc(1, texture_ds_bytes);
    vec2_t *texture_inv_sizes = calloc(1, texture_inv_size_bytes);
    uint32_t *subdiv_indices = subdiv_index_total
        ? malloc((size_t)subdiv_index_total * sizeof(uint32_t))
        : NULL;
    if (!vertices || !face_infos || !texture_handles || !texture_ds ||
        !texture_inv_sizes || (subdiv_index_total && !subdiv_indices)) {
        VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
        free(subdiv_indices);
        free(vertices);
        free(face_infos);
        free(texture_handles);
        free(texture_ds);
        free(texture_inv_sizes);
        Com_SetLastError("Vulkan world: out of memory building indexed mesh");
        return false;
    }

    for (int i = 0; i < bsp->numfaces; ++i) {
        face_infos[i].material_id = UINT32_MAX;
        face_infos[i].next_visible = -1;
    }

    uint32_t material_cap = 128;
    vk_world_material_t *materials = malloc((size_t)material_cap * sizeof(*materials));
    uint32_t mat_hash_cap = 256;
    uint32_t *mat_hash = malloc((size_t)mat_hash_cap * sizeof(*mat_hash));
    if (!materials || !mat_hash) {
        VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
        free(subdiv_indices);
        free(materials);
        free(mat_hash);
        free(vertices);
        free(face_infos);
        free(texture_handles);
        free(texture_ds);
        free(texture_inv_sizes);
        Com_SetLastError("Vulkan world: out of memory building material table");
        return false;
    }
    memset(mat_hash, 0xFF, (size_t)mat_hash_cap * sizeof(*mat_hash));

    uint32_t material_count = 0;
    uint32_t vert_out = 0;
    uint32_t index_total = 0;
    uint32_t subdiv_idx_out = 0;
    uint32_t alpha_face_total = 0;
    bool has_trans_warp = false;
    bool has_bloom_emission = false;

    if (!bsp->q1_data && !bsp->is_sin_rbsp && !bsp->is_sof_bsp &&
        !bsp->is_anox_bsp && !Com_GameIsHeretic2() &&
        FS_ParallelIoEnabled() && Jobs_IsThreaded() && bsp->numtexinfo > 1) {
        const char *pf_ext = Com_GameIsKingpin() ? ".tga" : ".wal";
        char (*pf_paths)[MAX_QPATH] = malloc((size_t)bsp->numtexinfo * sizeof(*pf_paths));
        const char **pf_ptrs = malloc((size_t)bsp->numtexinfo * sizeof(*pf_ptrs));
        imageflags_t *pf_flags = malloc((size_t)bsp->numtexinfo * sizeof(*pf_flags));
        if (pf_paths && pf_ptrs && pf_flags) {
            uint32_t pf_count = 0;
            for (int ti = 0; ti < bsp->numtexinfo; ++ti) {
                const mtexinfo_t *tinfo = &bsp->texinfo[ti];
                if (tinfo->draw_flags & (SURF_SKY | SURF_NODRAW)) {
                    continue;
                }
                if (Q_concat(pf_paths[pf_count], sizeof(pf_paths[pf_count]),
                             "textures/", tinfo->name, pf_ext) < sizeof(pf_paths[pf_count])) {
                    pf_ptrs[pf_count] = pf_paths[pf_count];
                    pf_flags[pf_count] = IF_REPEAT |
                        ((tinfo->draw_flags & SURF_WARP) ? IF_TURBULENT : IF_NONE);
                    pf_count++;
                }
            }
            if (pf_count > 1u) {
                VK_UI_PrefetchMapImages(pf_ptrs, pf_flags, pf_count, IT_WALL);
            }
        }
        free(pf_flags);
        free(pf_ptrs);
        free(pf_paths);
    }

    size_t face_normal_cursor = 0;
    for (int i = 0; i < bsp->numfaces; ++i) {
        const size_t face_normal_base = face_normal_cursor;
        face_normal_cursor += bsp->faces[i].numsurfedges;
        if (!VK_World_IsWorldFaceIndex(bsp, i)) {
            continue;
        }
        const mface_t *face = &bsp->faces[i];
        if (!VK_World_DrawableFace(face)) {
            continue;
        }

        const surfflags_t surf_flags = face->texinfo->draw_flags;
        qhandle_t texture_handle =
            VK_World_GetFaceTexture(bsp, face, texture_handles, texture_inv_sizes);
        VkDescriptorSet descriptor_set = VK_UI_GetDescriptorSetForImage(texture_handle);
        const bool has_glowmap = VK_UI_HasGlowmap(texture_handle);
        if (!descriptor_set && !(surf_flags & SURF_SKY)) {
            continue;
        }
        if (!descriptor_set) {
            descriptor_set = vk_world.sky_lightmap_white_set;
        }

        int tex_index = (int)(face->texinfo - bsp->texinfo);
        float inv_tex_w = 1.0f;
        float inv_tex_h = 1.0f;
        if (tex_index >= 0 && tex_index < bsp->numtexinfo) {
            inv_tex_w = texture_inv_sizes[tex_index][0];
            inv_tex_h = texture_inv_sizes[tex_index][1];
            if (!texture_ds[tex_index] && texture_handle) {
                texture_ds[tex_index] = VK_UI_GetDescriptorSetForImage(texture_handle);
            }
        }
        if (VK_World_TexNeedsDynamicScript(tex_index)) {
            const kmq2_skin_script_t *sc = vk_world.mat_scripts[tex_index].sc;
            if (vk_world.script_face_count >= vk_world.script_face_capacity) {
                uint32_t new_cap = vk_world.script_face_capacity
                    ? vk_world.script_face_capacity * 2u : 64u;
                uint32_t *grown = realloc(vk_world.script_face_indices,
                                          (size_t)new_cap * sizeof(*grown));
                if (grown) {
                    vk_world.script_face_indices = grown;
                    vk_world.script_face_capacity = new_cap;
                }
            }
            if (vk_world.script_face_count < vk_world.script_face_capacity) {
                vk_world.script_face_indices[vk_world.script_face_count++] = (uint32_t)i;
                if (sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f ||
                    sc->mirror || (surf_flags & SURF_TRANS_MASK)) {
                    vk_world.script_has_alpha_faces = true;
                }
            }
            continue;
        }
        if (surf_flags & SURF_N64_UV) {
            inv_tex_w *= 0.5f;
            inv_tex_h *= 0.5f;
        }

        uint32_t batch_flags = 0;
        uint32_t vertex_flags = 0;

        if (surf_flags & SURF_SKY) {
            batch_flags |= VK_WORLD_BATCH_SKY;
            vertex_flags |= VK_WORLD_VERTEX_FULLBRIGHT;
        }
        r_liquid_type_t lkind = R_LIQUID_TYPE_NONE;
        if (surf_flags & SURF_WARP) {
            vertex_flags |= VK_WORLD_VERTEX_WARP;
            lkind = R_Liquids_ClassifySurface(bsp, face);
            if (R_Liquids_IsWaterfall(face))
                vertex_flags |= VK_WORLD_VERTEX_WATERFALL;
            if (lkind == R_LIQUID_TYPE_SLIME) {
                vertex_flags |= VK_WORLD_VERTEX_LIQUID_SLIME;
            } else if (lkind == R_LIQUID_TYPE_LAVA) {
                vertex_flags |= VK_WORLD_VERTEX_LIQUID_LAVA;
            } else if (lkind == R_LIQUID_TYPE_BLOOD) {
                vertex_flags |= VK_WORLD_VERTEX_LIQUID_BLOOD;
            } else if (lkind == R_LIQUID_TYPE_TELEPORTER) {
                vertex_flags |= VK_WORLD_VERTEX_LIQUID_TELE;
            }
        }
        if ((surf_flags & SURF_ALPHATEST) ||
            ((bsp->is_sin_rbsp || bsp->is_dk_bsp || bsp->is_anox_bsp) && texture_handle &&
             VK_UI_IsImageTransparent(texture_handle) &&
             !(surf_flags & (SURF_TRANS_MASK | SURF_SKY)))) {
            vertex_flags |= VK_WORLD_VERTEX_ALPHATEST;
        }
        if (surf_flags & (SURF_FLOWING | SURF_N64_SCROLL_X)) {
            vertex_flags |= VK_WORLD_VERTEX_FLOWING;
        }
        if (surf_flags & SURF_N64_SCROLL_Y) {
            vertex_flags |= VK_WORLD_VERTEX_SCROLL_Y;
        }
        if (surf_flags & SURF_N64_SCROLL_FLIP) {
            vertex_flags |= VK_WORLD_VERTEX_SCROLL_FLIP;
        }

        float alpha = 1.0f;
        if (bsp->q1_data && (surf_flags & SURF_WARP)) {
            int mt_idx = (tex_index >= 0 && tex_index < bsp->numtexinfo && bsp->q1_data->texinfo_miptex)
                             ? bsp->q1_data->texinfo_miptex[tex_index] : -1;
            q1_liquid_type_t lt = (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex)
                                      ? bsp->q1_data->miptex[mt_idx].liquid_type
                                      : Q1_LIQUID_WATER;
            float la = Q1_CL_LiquidAlpha(lt);
            if (la < 0.99f) {
                alpha = la;
                batch_flags |= VK_WORLD_BATCH_ALPHA;
                has_trans_warp = true;
            }
        } else if (surf_flags & SURF_TRANS33) {
            alpha = 0.33f;
            batch_flags |= VK_WORLD_BATCH_ALPHA;
        } else if (surf_flags & SURF_TRANS66) {
            alpha = 0.66f;
            batch_flags |= VK_WORLD_BATCH_ALPHA;
        }
        if (surf_flags & SURF_WARP) {
            has_trans_warp = true;
        }

        const kmq2_skin_script_t *face_sc = face->texinfo
            ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
        if (face_sc && face_sc->alpha < 1.0f) {
            alpha = face_sc->alpha;
            batch_flags |= VK_WORLD_BATCH_ALPHA;
        }
        uint8_t base_alpha = (uint8_t)Q_clipf(alpha * 255.0f + 0.5f, 0.0f, 255.0f);
        color_t modulate_color = COLOR_RGBA(255, 255, 255, base_alpha);
        vec3_t face_normal = { 0.0f, 0.0f, 1.0f };
        if (face->plane) {
            VectorCopy(face->plane->normal, face_normal);
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorInverse(face_normal);
            }
        }

        const vk_world_face_lightmap_t *face_lm = &face_lms[i];
        if (face_sc && face_sc->fullbright) {
            vertex_flags |= VK_WORLD_VERTEX_FULLBRIGHT;
        } else if (face_lm->has_lightmap) {
            vertex_flags |= VK_WORLD_VERTEX_LIGHTMAPPED;
            if (has_glowmap) {
                vertex_flags |= VK_WORLD_VERTEX_GLOWMAP;
                batch_flags |= VK_WORLD_BATCH_BLOOM_EMISSION;
                if (!(batch_flags & (VK_WORLD_BATCH_ALPHA | VK_WORLD_BATCH_SKY))) {
                    has_bloom_emission = true;
                }
            }
        }
        if (VK_World_SurfaceUsesIntensity(bsp, face)) {
            vertex_flags |= VK_WORLD_VERTEX_INTENSITY;
        }
        const r_material_t *face_mat = texture_handle > 0
            ? R_Material_FindByHandle(texture_handle)
            : ((face->texinfo && face->texinfo->name[0])
                   ? R_Material_FindByName(face->texinfo->name, IT_WALL)
                   : NULL);
        if (!face_mat && face->texinfo && face->texinfo->name[0]) {
            r_mat_override_t mat_ovr;
            char mat_probe[MAX_QPATH];
            Q_snprintf(mat_probe, sizeof(mat_probe), "textures/%s.wal", face->texinfo->name);
            if (R_Material_LoadMatFile(mat_probe, &mat_ovr) &&
                (mat_ovr.portal || mat_ovr.camera_target[0])) {
                r_material_t *reg = R_Material_Register(mat_probe, IT_WALL, 0, -1, texture_handle);
                if (reg) {
                    R_Material_ApplyOverride(reg, &mat_ovr, R_MAT_SRC_MAT_FILE);
                    face_mat = reg;
                }
            }
        }
        if (face->texinfo && (Q_stristr(face->texinfo->name, "mirror") ||
                              Q_stristr(face->texinfo->name, "reflect") ||
                              Q_stristr(face->texinfo->name, "portal") ||
                              Q_stristr(face->texinfo->name, "camera") ||
                              Q_stristr(face->texinfo->name, "monitor") ||
                              (face_sc && (face_sc->mirror || face_sc->portal || face_sc->camera_target[0])) ||
                              (face_mat && (face_mat->portal || face_mat->camera_target[0])))) {
            vertex_flags |= VK_WORLD_VERTEX_REFLECT;
            vk_world.has_portal_faces = true;
        }
        /* Tag submerged solid world faces for single-pass analytical caustics (REND-06). */
        if (bsp->nodes && !(surf_flags & (SURF_SKY | SURF_NODRAW | SURF_WARP))) {
            vec3_t center = { 0.0f, 0.0f, 0.0f };
            int vcnt = 0;
            for (int k = 0; k < face->numsurfedges; k++) {
                const msurfedge_t *se = &face->firstsurfedge[k];
                if ((int)se->edge < bsp->numedges) {
                    uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                    if ((int)vidx < bsp->numvertices) {
                        VectorAdd(center, bsp->vertices[vidx].point, center);
                        vcnt++;
                    }
                }
            }
            if (vcnt > 0) {
                VectorScale(center, 1.0f / (float)vcnt, center);
                vec3_t probe;
                VectorMA(center, 2.0f, face_normal, probe);
                const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, probe);
                if (leaf && (leaf->contents[0] & CONTENTS_WATER)) {
                    vertex_flags |= VK_WORLD_VERTEX_UNDERWATER;
                }
            }
        }

        // Lookup or insert material group (descriptor_set, batch_flags, vertex_flags)
        if ((material_count + 1u) * 2u >= mat_hash_cap) {
            uint32_t new_hcap = mat_hash_cap << 1;
            uint32_t *new_hash = malloc((size_t)new_hcap * sizeof(*new_hash));
            if (!new_hash) {
                VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
                free(subdiv_indices);
                free(materials);
                free(mat_hash);
                free(vertices);
                free(face_infos);
                free(texture_handles);
                free(texture_ds);
                free(texture_inv_sizes);
                Com_SetLastError("Vulkan world: out of memory growing material hash");
                return false;
            }
            memset(new_hash, 0xFF, (size_t)new_hcap * sizeof(*new_hash));
            uint32_t new_mask = new_hcap - 1u;
            for (uint32_t m = 0; m < material_count; ++m) {
                uint64_t kh = VK_WORLD_DS_KEY(materials[m].descriptor_set) ^
                    ((uint64_t)materials[m].flags << 17) ^
                    ((uint64_t)materials[m].vertex_flags << 49);
                kh ^= kh >> 33;
                kh *= UINT64_C(0xff51afd7ed558ccd);
                kh ^= kh >> 33;
                uint32_t sl = (uint32_t)kh & new_mask;
                while (new_hash[sl] != UINT32_MAX) {
                    sl = (sl + 1u) & new_mask;
                }
                new_hash[sl] = m;
            }
            free(mat_hash);
            mat_hash = new_hash;
            mat_hash_cap = new_hcap;
        }

        uint64_t mh = VK_WORLD_DS_KEY(descriptor_set) ^
            ((uint64_t)batch_flags << 17) ^
            ((uint64_t)vertex_flags << 49);
        mh ^= mh >> 33;
        mh *= UINT64_C(0xff51afd7ed558ccd);
        mh ^= mh >> 33;
        uint32_t mask = mat_hash_cap - 1u;
        uint32_t slot = (uint32_t)mh & mask;
        uint32_t mat_id = UINT32_MAX;
        for (;;) {
            uint32_t idx = mat_hash[slot];
            if (idx == UINT32_MAX) {
                if (material_count >= material_cap) {
                    uint32_t new_cap = material_cap << 1;
                    vk_world_material_t *grown = realloc(
                        materials, (size_t)new_cap * sizeof(*materials));
                    if (!grown) {
                        VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
                        free(subdiv_indices);
                        free(materials);
                        free(mat_hash);
                        free(vertices);
                        free(face_infos);
                        free(texture_handles);
                        free(texture_ds);
                        free(texture_inv_sizes);
                        Com_SetLastError("Vulkan world: out of memory growing materials");
                        return false;
                    }
                    materials = grown;
                    material_cap = new_cap;
                }
                mat_id = material_count++;
                materials[mat_id] = (vk_world_material_t){
                    .descriptor_set = descriptor_set,
                    .texture_handle = texture_handle,
                    .flags = batch_flags,
                    .vertex_flags = vertex_flags,
                    .unlit_head = -1,
                    .unlit_tail = -1,
                    .lit_head = -1,
                    .lit_tail = -1,
                };
                mat_hash[slot] = mat_id;
                break;
            }
            if (materials[idx].descriptor_set == descriptor_set &&
                materials[idx].flags == batch_flags &&
                materials[idx].vertex_flags == vertex_flags) {
                mat_id = idx;
                break;
            }
            slot = (slot + 1u) & mask;
        }

        float fallback_lm_u = 0.5f / (float)atlas_size;
        float fallback_lm_v = 0.5f / (float)atlas_size;
        const msurfedge_t *surfedges = face->firstsurfedge;
        const uint32_t first_vertex = vert_out;
        vec3_t face_center;
        vec3_t face_mins = { 1e9f, 1e9f, 1e9f };
        vec3_t face_maxs = { -1e9f, -1e9f, -1e9f };
        VectorClear(face_center);

        const r_liquid_subdiv_mesh_t *sm =
            (subdiv_meshes && subdiv_meshes[i].num_indices >= 3 && subdiv_indices)
                ? &subdiv_meshes[i]
                : NULL;
        uint32_t face_num_verts = (uint32_t)face->numsurfedges;
        uint32_t face_indices = (uint32_t)(face->numsurfedges - 2) * 3u;
        uint32_t first_subdiv_idx = 0;
        uint32_t subdiv_idx_cnt = 0;

        if (sm) {
            for (uint32_t sv = 0; sv < sm->num_verts; ++sv) {
                const vec3_t *pt = &sm->verts[sv].pos;
                VectorAdd(face_center, *pt, face_center);
                AddPointToBounds(*pt, face_mins, face_maxs);

                const double tc_s = (double)(*pt)[0] * face->texinfo->axis[0][0] +
                                    (double)(*pt)[1] * face->texinfo->axis[0][1] +
                                    (double)(*pt)[2] * face->texinfo->axis[0][2] +
                                    face->texinfo->offset[0];
                const double tc_t = (double)(*pt)[0] * face->texinfo->axis[1][0] +
                                    (double)(*pt)[1] * face->texinfo->axis[1][1] +
                                    (double)(*pt)[2] * face->texinfo->axis[1][2] +
                                    face->texinfo->offset[1];
                float lm_u = fallback_lm_u;
                float lm_v = fallback_lm_v;
                if (!(batch_flags & VK_WORLD_BATCH_SKY) && face_lm->has_lightmap) {
                    float s = DotProduct(face->lm_axis[0], *pt) + face->lm_offset[0];
                    float lt = DotProduct(face->lm_axis[1], *pt) + face->lm_offset[1];
                    s = max(0.0f, min((float)(face_lm->width - 1), s));
                    lt = max(0.0f, min((float)(face_lm->height - 1), lt));
                    lm_u = ((float)face_lm->x + s + 0.5f) / (float)atlas_size;
                    lm_v = ((float)face_lm->y + lt + 0.5f) / (float)atlas_size;
                }

                // Encode shoreline wave weight in normal length (1 + w) so the
                // vertex shader can animate 3D wave height without changing
                // the vertex stride or T-junction topology.
                const float w_scale = 1.0f + Q_clipf(sm->verts[sv].wave_weight, 0.0f, 1.0f);
                vertices[vert_out++] = (vk_world_vertex_t){
                    .pos = { (*pt)[0], (*pt)[1], (*pt)[2] },
                    .uv = { (float)(tc_s * inv_tex_w), (float)(tc_t * inv_tex_h) },
                    .lm_uv = { lm_u, lm_v },
                    .color = modulate_color.u32,
                    .normal = { face_normal[0] * w_scale,
                                face_normal[1] * w_scale,
                                face_normal[2] * w_scale },
                    .flags = vertex_flags,
                };
            }
            VectorScale(face_center, 1.0f / (float)sm->num_verts, face_center);
            first_subdiv_idx = subdiv_idx_out;
            subdiv_idx_cnt = sm->num_indices;
            for (uint32_t k = 0; k < sm->num_indices; ++k) {
                subdiv_indices[subdiv_idx_out++] = first_vertex + sm->indices[k];
            }
            face_num_verts = sm->num_verts;
            face_indices = sm->num_indices;
        } else {
            for (int edge = 0; edge < face->numsurfedges; ++edge) {
                uint32_t vi = VK_World_SurfEdgeVertexIndex(bsp, &surfedges[edge]);
                const mvertex_t *v = &bsp->vertices[vi];
                VectorAdd(face_center, v->point, face_center);
                AddPointToBounds(v->point, face_mins, face_maxs);

                const double tc_s = (double)v->point[0] * face->texinfo->axis[0][0] +
                                    (double)v->point[1] * face->texinfo->axis[0][1] +
                                    (double)v->point[2] * face->texinfo->axis[0][2] +
                                    face->texinfo->offset[0];
                const double tc_t = (double)v->point[0] * face->texinfo->axis[1][0] +
                                    (double)v->point[1] * face->texinfo->axis[1][1] +
                                    (double)v->point[2] * face->texinfo->axis[1][2] +
                                    face->texinfo->offset[1];
                float lm_u = fallback_lm_u;
                float lm_v = fallback_lm_v;
                if (!(batch_flags & VK_WORLD_BATCH_SKY) && face_lm->has_lightmap) {
                    float s = DotProduct(face->lm_axis[0], v->point) + face->lm_offset[0];
                    float lt = DotProduct(face->lm_axis[1], v->point) + face->lm_offset[1];
                    s = max(0.0f, min((float)(face_lm->width - 1), s));
                    lt = max(0.0f, min((float)(face_lm->height - 1), lt));
                    lm_u = ((float)face_lm->x + s + 0.5f) / (float)atlas_size;
                    lm_v = ((float)face_lm->y + lt + 0.5f) / (float)atlas_size;
                }

                vec3_t vert_normal;
                VectorCopy(face_normal, vert_normal);
                if (bsp->normals.normals && bsp->normals.normal_indices && bsp->normals.num_normals > 0) {
                    uint32_t nidx = bsp->normals.normal_indices[face_normal_base + (size_t)edge];
                    if (nidx < bsp->normals.num_normals) {
                        VectorCopy(bsp->normals.normals[nidx], vert_normal);
                    }
                }

                vertices[vert_out++] = (vk_world_vertex_t){
                    .pos = { v->point[0], v->point[1], v->point[2] },
                    .uv = { (float)(tc_s * inv_tex_w), (float)(tc_t * inv_tex_h) },
                    .lm_uv = { lm_u, lm_v },
                    .color = modulate_color.u32,
                    .normal = { vert_normal[0], vert_normal[1], vert_normal[2] },
                    .flags = vertex_flags,
                };
            }
            VectorScale(face_center, 1.0f / (float)face->numsurfedges, face_center);
        }

        face_infos[i] = (vk_world_face_info_t){
            .first_vertex = first_vertex,
            .num_verts = face_num_verts,
            .num_indices = face_indices,
            .first_subdiv_index = first_subdiv_idx,
            .subdiv_index_count = subdiv_idx_cnt,
            .material_id = mat_id,
            .flags = batch_flags,
            .vertex_flags = vertex_flags,
            .center = { face_center[0], face_center[1], face_center[2] },
            .mins = { face_mins[0], face_mins[1], face_mins[2] },
            .maxs = { face_maxs[0], face_maxs[1], face_maxs[2] },
            .normal_z = face_normal[2],
            .liquid_kind = (uint8_t)lkind,
            .next_visible = -1,
        };
        index_total += face_indices;
        if ((batch_flags & VK_WORLD_BATCH_ALPHA) || (vertex_flags & VK_WORLD_VERTEX_WARP)) {
            alpha_face_total++;
        }
    }

    VK_World_FreeSubdivMeshes(subdiv_meshes, bsp->numfaces);
    free(mat_hash);

    // Sort materials once at map load by (pipeline class, vertex_flags, descriptor_set)
    if (material_count > 1) {
        vk_world_material_sort_t *sort_arr =
            malloc((size_t)material_count * sizeof(*sort_arr));
        uint32_t *remap = malloc((size_t)material_count * sizeof(*remap));
        if (sort_arr && remap) {
            for (uint32_t m = 0; m < material_count; ++m) {
                sort_arr[m].mat = materials[m];
                sort_arr[m].old_index = m;
            }
            qsort(sort_arr, material_count, sizeof(*sort_arr),
                  VK_World_CompareMaterialSort);
            for (uint32_t m = 0; m < material_count; ++m) {
                materials[m] = sort_arr[m].mat;
                remap[sort_arr[m].old_index] = m;
            }
            for (int i = 0; i < bsp->numfaces; ++i) {
                if (face_infos[i].material_id != UINT32_MAX) {
                    face_infos[i].material_id = remap[face_infos[i].material_id];
                }
            }
        }
        free(sort_arr);
        free(remap);
    }

    // Retain cached texinfo tables for O(1) VK_World_GetFaceShadowMaterial lookups
    free(vk_world.texinfo_handles);
    free(vk_world.texinfo_descriptor_sets);
    free(vk_world.texinfo_inv_sizes);
    vk_world.texinfo_handles = texture_handles;
    vk_world.texinfo_descriptor_sets = texture_ds;
    vk_world.texinfo_inv_sizes = texture_inv_sizes;
    vk_world.texinfo_cache_count = bsp->numtexinfo;

    if (vert_out == 0) {
        free(vertices);
        vertices = NULL;
    } else if (vert_out < unique_vert_count) {
        vk_world_vertex_t *shrunk = realloc(vertices, (size_t)vert_out * sizeof(*vertices));
        if (shrunk) {
            vertices = shrunk;
        }
    }

    if (subdiv_idx_out == 0) {
        free(subdiv_indices);
        subdiv_indices = NULL;
    } else if (subdiv_idx_out < subdiv_index_total) {
        uint32_t *shrunk_idx = realloc(subdiv_indices, (size_t)subdiv_idx_out * sizeof(*subdiv_indices));
        if (shrunk_idx) {
            subdiv_indices = shrunk_idx;
        }
    }

    *out_vertices = vertices;
    *out_vertex_count = vert_out;
    *out_total_indices = index_total;
    *out_materials = materials;
    *out_material_count = material_count;
    *out_face_infos = face_infos;
    *out_face_info_count = (uint32_t)bsp->numfaces;
    *out_subdiv_indices = subdiv_indices;
    *out_subdiv_index_count = subdiv_idx_out;
    *out_alpha_face_total = alpha_face_total;
    *out_has_trans_warp = has_trans_warp;
    *out_has_bloom_emission = has_bloom_emission;
    Com_DPrintf("VK_World_BuildMesh: indexed vertices=%u indices=%u materials=%u alpha_faces=%u\n",
                vert_out, index_total, material_count, alpha_face_total);
    return true;
}

static void VK_World_FreeBSP(void)
{
    VK_World_ClearWorldFaceMask();
    R_Liquids_ResetMap();

    free(vk_world.reflect_faces);
    vk_world.reflect_faces = NULL;
    vk_world.num_reflect_faces = 0;
    vk_world.has_reflect_faces = false;
    vk_world.has_portal_faces = false;
    vk_world.monitor_proj_valid = false;
    vk_world.monitor_proj_bsp = NULL;

    if (vk_world.bsp) {
        BSP_Free(vk_world.bsp);
        vk_world.bsp = NULL;
    }

    vk_world.map_name[0] = '\0';
}

static inline void VK_World_AddDynamicLightsAtPoint(const vec3_t origin, vec3_t light)
{
    if (!vk_world.current_fd || !vk_world.current_fd->dlights) {
        return;
    }

    for (int i = 0; i < vk_world.current_fd->num_dlights; i++) {
        const dlight_t *dl = vk_world.current_fd->dlights + i;
        float f = dl->radius - DLIGHT_CUTOFF - Distance(dl->origin, origin);
        if (f > 0.0f) {
            f *= (1.0f / 255.0f);
            VectorMA(light, f * dl->intensity, dl->color, light);
        }
    }
}

static inline void VK_World_ClampLight(vec3_t light)
{
    light[0] = max(0.0f, min(8.0f, light[0]));
    light[1] = max(0.0f, min(8.0f, light[1]));
    light[2] = max(0.0f, min(8.0f, light[2]));
}

static bool VK_World_UpdateAnimationFrame(const refdef_t *fd)
{
    vk_world_frame_buffer_t *frame_buffer = VK_World_CurrentFrameBuffer();
    if (!fd || !frame_buffer || !frame_buffer->vertex_mapped) {
        Com_SetLastError("Vulkan world: animation frame buffer is unavailable");
        return false;
    }

    const bool effects_enabled = !vk_shaders || vk_shaders->integer != 0;
    const float legacy_refract = vk_warp_refraction
        ? Q_clipf(vk_warp_refraction->value, 0.0f, 2.0f) : 0.1f;
    const bool refract_wanted = R_Liquids_RefractionActive(legacy_refract);
    const vk_frame_context_t *vk_frame =
        (vk_world.ctx && vk_world.ctx->frame_count)
            ? &vk_world.ctx->frames[vk_world.ctx->current_frame]
            : NULL;
    const bool has_refract_source = vk_frame && (
        (vk_frame->liquid_scene_image && vk_frame->liquid_scene_descriptor_set) ||
        (vk_frame->linear_scene_copy_image && vk_frame->linear_scene_copy_descriptor_set));
    const bool refraction_enabled = effects_enabled && refract_wanted &&
        vk_world.has_trans_warp && has_refract_source;
    vk_world_frame_vertex_t frame = {
        .time = effects_enabled ? fd->time : 0.0f,
        .refraction_scale = refraction_enabled ? legacy_refract : 0.0f,
        .effects_enabled = effects_enabled ? 1u : 0u,
        .refraction_enabled = refraction_enabled ? 1u : 0u,
        .sky_axis = {
            { 1.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f, 0.0f },
        },
    };
    if (vk_world.sky_enabled && vk_world.sky_rotate != 0.0f) {
        vec3_t sky_matrix[3];
        const float degrees = vk_world.sky_autorotate
            ? fd->time * vk_world.sky_rotate
            : vk_world.sky_rotate;
        SetupRotationMatrix(sky_matrix, vk_world.sky_axis, degrees);
        for (int row = 0; row < 3; row++) {
            frame.sky_axis[row][0] = sky_matrix[row][0];
            frame.sky_axis[row][1] = sky_matrix[row][1];
            frame.sky_axis[row][2] = sky_matrix[row][2];
        }
    }
    memcpy(frame_buffer->vertex_mapped, &frame, sizeof(frame));
    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_WORLD, sizeof(frame));
    return true;
}

static void VK_World_ClearFrame(void)
{
    vk_world.current_fd = NULL;
    memset(&vk_world.frame_push, 0, sizeof(vk_world.frame_push));
    vk_world.frame_active = false;
    vk_world.reflect_run_count = 0;
    vk_world.reflect_sky_first_index = 0;
    vk_world.reflect_sky_index_count = 0;
}

static bool VK_World_CreatePipelineVariantCached(vk_context_t *ctx,
                                                 VkPipelineCache pipeline_cache,
                                                 bool alpha_blend,
                                                 bool cutout, bool depth_test,
                                                 VkCullModeFlags cull_mode,
                                                 bool sky_array, bool bloom_extract,
                                                 bool fast_lit, bool fast_lit_glowmap,
                                                 bool fast_lit_no_fog,
                                                 bool fast_lit_glowmap_no_fog,
                                                 bool texture_replace,
                                                 bool texture_replace_no_fog,
                                                 bool lightmap_debug,
                                                 bool is_liquid,
                                                 int shadow_filter_spec,
                                                 VkPipeline *out_pipeline,
                                                 VkPipeline *out_single_sample,
                                                 bool deferred_register)
{
    if (out_pipeline) *out_pipeline = VK_NULL_HANDLE;
    if (out_single_sample) *out_single_sample = VK_NULL_HANDLE;

    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    const bool mrt = !bloom_extract && ctx->scene_bloom_mrt_active;
    const bool texture_replace_specialized =
        (texture_replace || texture_replace_no_fog) &&
        (!vk_world_texture_replace_specialization ||
         vk_world_texture_replace_specialization->integer);
    const bool texture_replace_no_fog_specialized =
        texture_replace_no_fog && texture_replace_specialized;

    VkShaderModuleCreateInfo vert_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = texture_replace_no_fog_specialized
            ? vk_world_texture_replace_no_fog_vert_spv_size
            : texture_replace_specialized ? vk_world_texture_replace_vert_spv_size
            : vk_world_animated_vert_spv_size,
        .pCode = texture_replace_no_fog_specialized
            ? vk_world_texture_replace_no_fog_vert_spv
            : texture_replace_specialized ? vk_world_texture_replace_vert_spv
            : vk_world_animated_vert_spv,
    };

    VkResult vres = vkCreateShaderModule(ctx->device, &vert_info, NULL, &vert_shader);
    if (deferred_register ? (vres != VK_SUCCESS)
                          : !VK_World_Check(vres, "vkCreateShaderModule(world vert)")) {
        return false;
    }

    const bool pure_opaque = !alpha_blend && !cutout;
    const uint32_t *fragment_spv = lightmap_debug
        ? (mrt ? vk_world_lightmap_debug_mrt_frag_spv
               : vk_world_lightmap_debug_frag_spv)
        : fast_lit_no_fog
        ? (mrt ? vk_world_fast_lit_no_fog_mrt_frag_spv
               : vk_world_fast_lit_no_fog_frag_spv)
        : fast_lit_glowmap_no_fog
        ? (mrt ? vk_world_fast_lit_glowmap_no_fog_mrt_frag_spv
               : vk_world_fast_lit_glowmap_no_fog_frag_spv)
        : fast_lit
        ? (mrt ? vk_world_fast_lit_mrt_frag_spv : vk_world_fast_lit_frag_spv)
        : fast_lit_glowmap
        ? (mrt ? vk_world_fast_lit_glowmap_mrt_frag_spv
               : vk_world_fast_lit_glowmap_frag_spv)
        : texture_replace_no_fog
        ? (mrt ? vk_world_texture_replace_specialized_no_fog_mrt_frag_spv
               : vk_world_texture_replace_specialized_no_fog_frag_spv)
        : texture_replace
        ? (mrt ? vk_world_texture_replace_specialized_mrt_frag_spv
               : vk_world_texture_replace_specialized_frag_spv)
        : bloom_extract ? vk_world_bloom_extract_frag_spv
        : sky_array
        ? (mrt ? vk_world_sky_mrt_frag_spv : vk_world_sky_frag_spv)
        : is_liquid
        ? (pure_opaque
            ? (mrt ? vk_world_liquid_opaque_mrt_frag_spv : vk_world_liquid_opaque_frag_spv)
            : (mrt ? vk_world_liquid_mrt_frag_spv : vk_world_liquid_frag_spv))
        : pure_opaque
        ? (mrt ? vk_world_opaque_mrt_frag_spv : vk_world_opaque_frag_spv)
        : (mrt ? vk_world_animated_mrt_frag_spv : vk_world_animated_frag_spv);
    const size_t fragment_spv_size = lightmap_debug
        ? (mrt ? vk_world_lightmap_debug_mrt_frag_spv_size
               : vk_world_lightmap_debug_frag_spv_size)
        : fast_lit_no_fog
        ? (mrt ? vk_world_fast_lit_no_fog_mrt_frag_spv_size
               : vk_world_fast_lit_no_fog_frag_spv_size)
        : fast_lit_glowmap_no_fog
        ? (mrt ? vk_world_fast_lit_glowmap_no_fog_mrt_frag_spv_size
               : vk_world_fast_lit_glowmap_no_fog_frag_spv_size)
        : fast_lit
        ? (mrt ? vk_world_fast_lit_mrt_frag_spv_size
               : vk_world_fast_lit_frag_spv_size)
        : fast_lit_glowmap
        ? (mrt ? vk_world_fast_lit_glowmap_mrt_frag_spv_size
               : vk_world_fast_lit_glowmap_frag_spv_size)
        : texture_replace_no_fog
        ? (mrt ? vk_world_texture_replace_specialized_no_fog_mrt_frag_spv_size
               : vk_world_texture_replace_specialized_no_fog_frag_spv_size)
        : texture_replace
        ? (mrt ? vk_world_texture_replace_specialized_mrt_frag_spv_size
               : vk_world_texture_replace_specialized_frag_spv_size)
        : bloom_extract ? vk_world_bloom_extract_frag_spv_size
        : sky_array
        ? (mrt ? vk_world_sky_mrt_frag_spv_size : vk_world_sky_frag_spv_size)
        : is_liquid
        ? (pure_opaque
            ? (mrt ? vk_world_liquid_opaque_mrt_frag_spv_size : vk_world_liquid_opaque_frag_spv_size)
            : (mrt ? vk_world_liquid_mrt_frag_spv_size : vk_world_liquid_frag_spv_size))
        : pure_opaque
        ? (mrt ? vk_world_opaque_mrt_frag_spv_size
               : vk_world_opaque_frag_spv_size)
        : (mrt ? vk_world_animated_mrt_frag_spv_size
               : vk_world_animated_frag_spv_size);
    VkShaderModuleCreateInfo frag_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = fragment_spv_size,
        .pCode = fragment_spv,
    };

    VkResult fres = vkCreateShaderModule(ctx->device, &frag_info, NULL, &frag_shader);
    if (deferred_register ? (fres != VK_SUCCESS)
                          : !VK_World_Check(fres, "vkCreateShaderModule(world frag)")) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    const int32_t vol_blend_spec =
        (alpha_blend && !bloom_extract && !lightmap_debug && !sky_array) ? 1 : 0;
    // On CPU software Vulkan drivers (e.g. Mesa lavapipe), specialize base
    // pipelines to 1-tap hard shadows (SHADOW_FILTER_SPEC=0) so NIR/LLVM
    // dead-code-eliminates the large multi-pool 12/16-tap PCF/PCSS/EVSM switch
    // blocks that otherwise take tens of seconds and hundreds of MB per variant.
    if (shadow_filter_spec < 0 && ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU) {
        shadow_filter_spec = 0;
    }

    const int32_t spec_vals[3] = {
        shadow_filter_spec,
        ctx->retro_3d_pipelines_active ? 1 : 0,
        vol_blend_spec,
    };
    const VkSpecializationMapEntry spec_entries[3] = {
        { .constantID = 0, .offset = 0, .size = sizeof(int32_t) },
        { .constantID = 1, .offset = sizeof(int32_t), .size = sizeof(int32_t) },
        { .constantID = 2, .offset = 2u * sizeof(int32_t), .size = sizeof(int32_t) },
    };
    const VkSpecializationInfo frag_spec_both = {
        .mapEntryCount = 3,
        .pMapEntries = spec_entries,
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };
    const VkSpecializationInfo retro_spec_only = {
        .mapEntryCount = 1,
        .pMapEntries = &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };
    const VkSpecializationInfo frag_spec_no_shadow = {
        .mapEntryCount = 2,
        .pMapEntries = &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };

    VkPipelineShaderStageCreateInfo shader_stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert_shader,
            .pName = "main",
            .pSpecializationInfo = &retro_spec_only,
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag_shader,
            .pName = "main",
            .pSpecializationInfo = shadow_filter_spec >= 0 ? &frag_spec_both : &frag_spec_no_shadow,
        },
    };

    VkVertexInputBindingDescription bindings[2] = {
        {
            .binding = 0,
            .stride = sizeof(vk_world_vertex_t),
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        },
        {
            .binding = 1,
            .stride = sizeof(vk_world_frame_vertex_t),
            .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
        },
    };

    VkVertexInputAttributeDescription attrs[13] = {
        {
            .location = 0,
            .binding = 0,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_world_vertex_t, pos),
        },
        {
            .location = 1,
            .binding = 0,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_world_vertex_t, uv),
        },
        {
            .location = 2,
            .binding = 0,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_world_vertex_t, lm_uv),
        },
        {
            .location = 3,
            .binding = 0,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_world_vertex_t, color),
        },
        {
            .location = 4,
            .binding = 0,
            .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_world_vertex_t, flags),
        },
        {
            .location = 5,
            .binding = 0,
            .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_world_vertex_t, normal),
        },
        {
            .location = 6,
            .binding = 1,
            .format = VK_FORMAT_R32_SFLOAT,
            .offset = offsetof(vk_world_frame_vertex_t, time),
        },
        {
            .location = 7,
            .binding = 1,
            .format = VK_FORMAT_R32_SFLOAT,
            .offset = offsetof(vk_world_frame_vertex_t, refraction_scale),
        },
        {
            .location = 8,
            .binding = 1,
            .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_world_frame_vertex_t, effects_enabled),
        },
        {
            .location = 9,
            .binding = 1,
            .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_world_frame_vertex_t, refraction_enabled),
        },
        {
            .location = 10,
            .binding = 1,
            .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_world_frame_vertex_t, sky_axis[0]),
        },
        {
            .location = 11,
            .binding = 1,
            .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_world_frame_vertex_t, sky_axis[1]),
        },
        {
            .location = 12,
            .binding = 1,
            .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_world_frame_vertex_t, sky_axis[2]),
        },
    };

    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = q_countof(bindings),
        .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = q_countof(attrs),
        .pVertexAttributeDescriptions = attrs,
    };

    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        .primitiveRestartEnable = VK_FALSE,
    };

    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };

    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .depthClampEnable = VK_FALSE,
        .rasterizerDiscardEnable = VK_FALSE,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = cull_mode,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = (!bloom_extract && alpha_blend) ? VK_TRUE : VK_FALSE,
        .lineWidth = 1.0f,
    };

    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = bloom_extract ? VK_SAMPLE_COUNT_1_BIT
                                              : ctx->scene_samples,
        .sampleShadingEnable = VK_FALSE,
    };

    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = depth_test ? VK_TRUE : VK_FALSE,
        .depthWriteEnable = depth_test && !alpha_blend && !bloom_extract
            ? VK_TRUE : VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
        .depthBoundsTestEnable = VK_FALSE,
        .stencilTestEnable = VK_FALSE,
    };

    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable = alpha_blend ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = (alpha_blend && !bloom_extract)
            ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = (alpha_blend && !bloom_extract)
            ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                          VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT,
    };

    VkPipelineColorBlendAttachmentState blend_attachments[2] = {
        blend_attachment,
        blend_attachment,
    };

    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .logicOpEnable = VK_FALSE,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = blend_attachments,
    };

    VkDynamicState dynamic_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS,
    };

    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = (!bloom_extract && alpha_blend)
            ? q_countof(dynamic_states) : q_countof(dynamic_states) - 1,
        .pDynamicStates = dynamic_states,
    };

    VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = q_countof(shader_stages),
        .pStages = shader_stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_world.pipeline_layout,
        .renderPass = bloom_extract ? ctx->bloom_extract_render_pass : ctx->scene_render_pass,
        .subpass = 0,
    };

    const char *pipeline_name = lightmap_debug
        ? "vkCreateGraphicsPipelines(world lightmap debug)"
        : fast_lit_no_fog
        ? "vkCreateGraphicsPipelines(world fast lit no fog)"
        : fast_lit_glowmap_no_fog
        ? "vkCreateGraphicsPipelines(world fast lit glowmap no fog)"
        : fast_lit ? "vkCreateGraphicsPipelines(world fast lit)" :
        fast_lit_glowmap ? "vkCreateGraphicsPipelines(world fast lit glowmap)" :
        texture_replace_no_fog
        ? "vkCreateGraphicsPipelines(world texture replace no fog)" :
        texture_replace ? "vkCreateGraphicsPipelines(world texture replace)" :
        bloom_extract ? "vkCreateGraphicsPipelines(world bloom extract)" :
        sky_array ? "vkCreateGraphicsPipelines(world sky array)" :
        alpha_blend ? "vkCreateGraphicsPipelines(world alpha)" :
        cutout ? "vkCreateGraphicsPipelines(world cutout)" :
        "vkCreateGraphicsPipelines(world opaque)";
    VkResult pres = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1, &info, NULL, out_pipeline);
    bool ok = deferred_register ? (pres == VK_SUCCESS) : VK_World_Check(pres, pipeline_name);

    // Every scene pipeline gets a native one-sample companion while the
    // renderer has MSAA enabled. It is selected only for frames that need the
    // OpenGL-compatible depth-aware post-process input; bloom extraction is
    // already single-sample and therefore has no companion.
    if (ok && !bloom_extract && ctx->scene_single_sample_render_pass) {
        VkPipeline single_sample_pipeline = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        info.renderPass = ctx->scene_single_sample_render_pass;
        VkResult sres = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1, &info, NULL,
                                                  &single_sample_pipeline);
        ok = deferred_register
            ? (sres == VK_SUCCESS)
            : VK_World_Check(sres, "vkCreateGraphicsPipelines(world single sample)");
        if (ok) {
            if (deferred_register) {
                if (out_single_sample) {
                    *out_single_sample = single_sample_pipeline;
                } else {
                    vkDestroyPipeline(ctx->device, single_sample_pipeline, NULL);
                }
            } else {
                ok = VK_RegisterScenePipelineVariant(
                    ctx, *out_pipeline, single_sample_pipeline);
            }
        }
        if (!ok) {
            if (single_sample_pipeline) {
                vkDestroyPipeline(ctx->device, single_sample_pipeline, NULL);
            }
            vkDestroyPipeline(ctx->device, *out_pipeline, NULL);
            *out_pipeline = VK_NULL_HANDLE;
        }
    }

    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);

    return ok;
}

static bool VK_World_CreatePipelineVariantEx(vk_context_t *ctx, bool alpha_blend,
                                             bool cutout, bool depth_test,
                                             VkCullModeFlags cull_mode,
                                             bool sky_array, bool bloom_extract,
                                             bool fast_lit, bool fast_lit_glowmap,
                                             bool fast_lit_no_fog,
                                             bool fast_lit_glowmap_no_fog,
                                             bool texture_replace,
                                             bool texture_replace_no_fog,
                                             bool lightmap_debug,
                                             bool is_liquid,
                                             int shadow_filter_spec,
                                             VkPipeline *out_pipeline)
{
    return VK_World_CreatePipelineVariantCached(
        ctx, ctx->pipeline_cache, alpha_blend, cutout, depth_test, cull_mode,
        sky_array, bloom_extract, fast_lit, fast_lit_glowmap, fast_lit_no_fog,
        fast_lit_glowmap_no_fog, texture_replace, texture_replace_no_fog,
        lightmap_debug, is_liquid, shadow_filter_spec, out_pipeline, NULL, false);
}

static bool VK_World_CreateDepthPrepassPipelineCached(vk_context_t *ctx,
                                                      VkPipelineCache pipeline_cache,
                                                      VkCullModeFlags cull_mode,
                                                      VkPipeline *out_pipeline,
                                                      VkPipeline *out_single_sample,
                                                      bool deferred_register)
{
    if (out_pipeline) *out_pipeline = VK_NULL_HANDLE;
    if (out_single_sample) *out_single_sample = VK_NULL_HANDLE;

    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vert_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_world_animated_vert_spv_size,
        .pCode = vk_world_animated_vert_spv,
    };
    VkResult vres = vkCreateShaderModule(ctx->device, &vert_info, NULL, &vert_shader);
    if (deferred_register ? (vres != VK_SUCCESS)
                          : !VK_World_Check(vres, "vkCreateShaderModule(world depth prepass vert)")) {
        return false;
    }

    VkPipelineShaderStageCreateInfo shader_stage = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_VERTEX_BIT,
        .module = vert_shader,
        .pName = "main",
    };
    VkVertexInputBindingDescription bindings[2] = {
        { .binding = 0, .stride = sizeof(vk_world_vertex_t), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = sizeof(vk_world_frame_vertex_t), .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription attrs[13] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, pos) },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(vk_world_vertex_t, uv) },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(vk_world_vertex_t, lm_uv) },
        { .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = offsetof(vk_world_vertex_t, color) },
        { .location = 4, .binding = 0, .format = VK_FORMAT_R32_UINT, .offset = offsetof(vk_world_vertex_t, flags) },
        { .location = 5, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, normal) },
        { .location = 6, .binding = 1, .format = VK_FORMAT_R32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, time) },
        { .location = 7, .binding = 1, .format = VK_FORMAT_R32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, refraction_scale) },
        { .location = 8, .binding = 1, .format = VK_FORMAT_R32_UINT, .offset = offsetof(vk_world_frame_vertex_t, effects_enabled) },
        { .location = 9, .binding = 1, .format = VK_FORMAT_R32_UINT, .offset = offsetof(vk_world_frame_vertex_t, refraction_enabled) },
        { .location = 10, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis[0]) },
        { .location = 11, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis[1]) },
        { .location = 12, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis[2]) },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = q_countof(bindings),
        .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = q_countof(attrs),
        .pVertexAttributeDescriptions = attrs,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = cull_mode,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    VkPipelineColorBlendAttachmentState blend_attachments[2] = {
        { .blendEnable = VK_FALSE, .colorWriteMask = 0 },
        { .blendEnable = VK_FALSE, .colorWriteMask = 0 },
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = ctx->scene_bloom_mrt_active ? 2u : 1u,
        .pAttachments = blend_attachments,
    };
    VkDynamicState dynamic_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = q_countof(dynamic_states),
        .pDynamicStates = dynamic_states,
    };
    VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 1,
        .pStages = &shader_stage,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_world.pipeline_layout,
        .renderPass = ctx->scene_render_pass,
        .subpass = 0,
    };

    VkResult pres = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1, &info,
                                              NULL, out_pipeline);
    bool ok = deferred_register
        ? (pres == VK_SUCCESS)
        : VK_World_Check(pres, "vkCreateGraphicsPipelines(world depth prepass)");
    if (ok && ctx->scene_single_sample_render_pass) {
        VkPipeline single_sample_pipeline = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        info.renderPass = ctx->scene_single_sample_render_pass;
        VkResult sres = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1, &info,
                                                  NULL, &single_sample_pipeline);
        ok = deferred_register
            ? (sres == VK_SUCCESS)
            : VK_World_Check(sres, "vkCreateGraphicsPipelines(world depth prepass single sample)");
        if (ok) {
            if (deferred_register) {
                if (out_single_sample) {
                    *out_single_sample = single_sample_pipeline;
                } else {
                    vkDestroyPipeline(ctx->device, single_sample_pipeline, NULL);
                }
            } else {
                ok = VK_RegisterScenePipelineVariant(ctx, *out_pipeline,
                                                     single_sample_pipeline);
            }
        }
        if (!ok) {
            if (single_sample_pipeline) {
                vkDestroyPipeline(ctx->device, single_sample_pipeline, NULL);
            }
            vkDestroyPipeline(ctx->device, *out_pipeline, NULL);
            *out_pipeline = VK_NULL_HANDLE;
        }
    }
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    return ok;
}

static bool VK_World_CreateDepthPrepassPipeline(vk_context_t *ctx,
                                                VkCullModeFlags cull_mode,
                                                VkPipeline *out_pipeline)
{
    return VK_World_CreateDepthPrepassPipelineCached(
        ctx, ctx->pipeline_cache, cull_mode, out_pipeline, NULL, false);
}

static void VK_World_LightmapNearestChanged(cvar_t *self)
{
    if (!vk_world.initialized || !vk_world.lightmap_handle) {
        return;
    }
    const bool nearest = self && self->integer != 0;
    VK_UI_SetImageFilterOverride(vk_world.lightmap_handle, nearest);
}

bool VK_World_Init(vk_context_t *ctx)
{
    memset(&vk_world, 0, sizeof(vk_world));

    if (!vk_lightmap_debug) {
        vk_lightmap_debug = Cvar_Get("vk_lightmap_debug", "0", 0);
    }
    if (!vk_drawsky) {
        vk_drawsky = Cvar_Get("vk_drawsky", "1", 0);
    }
    if (!vk_fastsky) {
        vk_fastsky = Cvar_Get("r_fastsky", "0", 0);
    }
    if (!vk_gl_dynamic) {
        vk_gl_dynamic = Cvar_Get("gl_dynamic", "1", 0);
    }
    if (!vk_gl_dlight_falloff) {
        vk_gl_dlight_falloff = Cvar_Get("gl_dlight_falloff", "1", 0);
    }
    if (!vk_gl_novis) {
        vk_gl_novis = Cvar_Get("gl_novis", "0", 0);
    }
    if (!vk_gl_lockpvs) {
        vk_gl_lockpvs = Cvar_Get("gl_lockpvs", "0", CVAR_CHEAT);
    }
    if (!vk_gl_cull_nodes) {
        vk_gl_cull_nodes = Cvar_Get("gl_cull_nodes", "1", 0);
    }
    if (!vk_r_overbright_bits) {
        vk_r_overbright_bits = Cvar_Get("r_overbright_bits", "1",
                                        CVAR_ARCHIVE | CVAR_FILES);
    }
    if (!vk_r_overbright_bits_legacy) {
        vk_r_overbright_bits_legacy = Cvar_Get("r_overBrightBits",
                                               vk_r_overbright_bits->string,
                                               CVAR_NOARCHIVE | CVAR_FILES);
    }
    if (!vk_shaders) {
        vk_shaders = Cvar_Get("vk_shaders", "1", 0);
    }
    if (!vk_warp_refraction) {
        vk_warp_refraction = Cvar_Get("vk_warp_refraction", "0.1", 0);
    }
    if (!vk_world_fast_lit) {
        vk_world_fast_lit = Cvar_Get("vk_world_fast_lit", "1", CVAR_ARCHIVE);
    }
    if (!vk_world_fast_lit_no_fog) {
        vk_world_fast_lit_no_fog = Cvar_Get("vk_world_fast_lit_no_fog", "1",
                                            CVAR_ARCHIVE);
    }
    if (!vk_world_texture_replace_specialization) {
        vk_world_texture_replace_specialization = Cvar_Get(
            "vk_world_texture_replace_specialization", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_depth_prepass) {
        vk_r_depth_prepass = Cvar_Get("r_depth_prepass", "0", CVAR_ARCHIVE);
    }
    if (!vk_r_gpu_lightstyles) {
        vk_r_gpu_lightstyles = Cvar_Get("r_gpu_lightstyles", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_parallel_pipelines) {
        vk_r_parallel_pipelines = Cvar_Get("r_vk_parallel_pipelines", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_mdi) {
        vk_r_mdi = Cvar_Get("r_vk_mdi", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_gpu_cull) {
        vk_r_gpu_cull = Cvar_Get("r_gpu_cull", "1", CVAR_ARCHIVE);
    }
    if (!vk_gl_modulate) {
        vk_gl_modulate = Cvar_Get("gl_modulate", "2", CVAR_ARCHIVE);
    }
    if (!vk_gl_modulate_world) {
        vk_gl_modulate_world = Cvar_Get("gl_modulate_world", "1", 0);
    }
    if (!vk_gl_modulate_entities) {
        vk_gl_modulate_entities = Cvar_Get("gl_modulate_entities", "1", CVAR_ARCHIVE);
    }
    if (!vk_doublelight_entities) {
        vk_doublelight_entities = Cvar_Get("vk_doublelight_entities", "0", CVAR_ARCHIVE);
    }
    if (!vk_map_overbright_bits) {
        vk_map_overbright_bits = Cvar_Get("r_map_overbright_bits", "0",
                                          CVAR_ARCHIVE | CVAR_FILES);
    }
    if (!vk_map_overbright_cap) {
        vk_map_overbright_cap = Cvar_Get("r_map_overbright_cap", "255",
                                         CVAR_ARCHIVE | CVAR_FILES);
    }
    if (!vk_r_fullbright) {
        vk_r_fullbright = Cvar_Get("r_fullbright", "0", CVAR_CHEAT);
    }
    if (!vk_r_lightmap) {
        vk_r_lightmap = Cvar_Get("r_lightmap", "0", CVAR_CHEAT);
    }
    if (!vk_r_lightmap_nearest) {
        vk_r_lightmap_nearest = Cvar_Get("r_lightmap_nearest", "0", CVAR_ARCHIVE);
    }
    vk_r_lightmap_nearest->changed = VK_World_LightmapNearestChanged;
    if (!vk_zfix) {
        vk_zfix = Cvar_Get("gl_zfix", "0", CVAR_ARCHIVE);
    }
    if (!vk_r_caustics) {
        vk_r_caustics = Cvar_Get("r_caustics", "0", CVAR_NOARCHIVE);
    }
    if (!vk_r_reflectivewater) {
        vk_r_reflectivewater = Cvar_Get("r_reflectivewater", "0", CVAR_NOARCHIVE);
    }
    if (!vk_r_reflectivewater_scale) {
        vk_r_reflectivewater_scale = Cvar_Get("r_reflectivewater_scale", "0.5", CVAR_NOARCHIVE);
    }
    R_Decals_Init();
    if (!vk_r_lightgrid) {
        vk_r_lightgrid = Cvar_Get("r_lightgrid", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_glowmap_intensity) {
        vk_r_glowmap_intensity = Cvar_Get("r_glowmap_intensity", "1", 0);
    }
    VK_World_RegisterIntensityCvars();
    VK_World_RegisterLightmapBrightnessCvars();
    VK_World_RegisterLightmapSaturationCvars();

    if (!ctx) {
        Com_SetLastError("Vulkan world: context is missing");
        return false;
    }

    vk_world.ctx = ctx;

    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(renderer_world_push_t),
    };

    VkDescriptorSetLayout ui_set_layout = VK_UI_GetDescriptorSetLayout();
    if (!ui_set_layout) {
        Com_SetLastError("Vulkan world: UI descriptor set layout is unavailable");
        return false;
    }
    VkDescriptorSetLayout shadow_set_layout = VK_Shadow_GetDescriptorSetLayout();
    if (!shadow_set_layout) {
        Com_SetLastError("Vulkan world: shadow descriptor set layout is unavailable");
        return false;
    }

    VkDescriptorSetLayout set_layouts[4] = {
        ui_set_layout,
        ui_set_layout,
        shadow_set_layout,
        ui_set_layout,
    };

    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = q_countof(set_layouts),
        .pSetLayouts = set_layouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    };

    if (!VK_World_Check(vkCreatePipelineLayout(ctx->device, &layout_info, NULL,
                                               &vk_world.pipeline_layout),
                        "vkCreatePipelineLayout(world)")) {
        return false;
    }

    static byte white_rgba[4] = { 255, 255, 255, 255 };
    vk_world.sky_lightmap_white_image = VK_UI_RegisterRawImage("**vk_world_sky_lm_white**",
                                                                1, 1, white_rgba,
                                                                IT_PIC, IF_PERMANENT | IF_OPAQUE);
    vk_world.sky_lightmap_white_set = VK_UI_GetDescriptorSetForImage(vk_world.sky_lightmap_white_image);
    if (!vk_world.sky_lightmap_white_set) {
        Com_SetLastError("Vulkan world: sky white lightmap descriptor unavailable");
        VK_World_Shutdown(ctx);
        return false;
    }

    VectorSet(vk_world.sky_axis, 0.0f, 0.0f, 1.0f);
    vk_world.sky_world_size = 4096.0f;
    vk_world.initialized = true;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (!VK_World_CreateFrameVertexBuffer(&vk_world.frame_buffers[i])) {
            VK_World_Shutdown(ctx);
            return false;
        }
    }
    (void)VK_World_InitGpuLightmap(ctx);
    (void)VK_World_InitMdi(ctx);
    VK_World_ClearFrame();
    return true;
}

void VK_World_DestroySwapchainResources(vk_context_t *ctx)
{
    (void)ctx;

    if (!vk_world.initialized || !vk_world.ctx || !vk_world.ctx->device) {
        return;
    }

    for (int s = 0; s < VK_SHADOW_FILTER_SPEC_COUNT; ++s) {
        if (vk_world.pipeline_opaque_spec[s]) {
            vkDestroyPipeline(vk_world.ctx->device,
                              vk_world.pipeline_opaque_spec[s], NULL);
            vk_world.pipeline_opaque_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_world.pipeline_cutout_spec[s]) {
            vkDestroyPipeline(vk_world.ctx->device,
                              vk_world.pipeline_cutout_spec[s], NULL);
            vk_world.pipeline_cutout_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_world.pipeline_alpha_spec[s]) {
            vkDestroyPipeline(vk_world.ctx->device,
                              vk_world.pipeline_alpha_spec[s], NULL);
            vk_world.pipeline_alpha_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_world.pipeline_liquid_opaque_spec[s]) {
            vkDestroyPipeline(vk_world.ctx->device,
                              vk_world.pipeline_liquid_opaque_spec[s], NULL);
            vk_world.pipeline_liquid_opaque_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_world.pipeline_liquid_alpha_spec[s]) {
            vkDestroyPipeline(vk_world.ctx->device,
                              vk_world.pipeline_liquid_alpha_spec[s], NULL);
            vk_world.pipeline_liquid_alpha_spec[s] = VK_NULL_HANDLE;
        }
        vk_world.shadow_spec_attempted[s] = false;
    }
    vk_world.base_shadow_filter_spec = -1;
    vk_world.lightmap_debug_attempted = false;
    vk_world.deferred_caustics_attempted = false;
    vk_world.lava_haze_attempted = false;
    vk_world.vol_composite_attempted = false;

    if (vk_world.pipeline_alpha) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_alpha, NULL);
        vk_world.pipeline_alpha = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_liquid_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_liquid_opaque, NULL);
        vk_world.pipeline_liquid_opaque = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_liquid_alpha) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_liquid_alpha, NULL);
        vk_world.pipeline_liquid_alpha = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_deferred_caustics) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_deferred_caustics, NULL);
        vk_world.pipeline_deferred_caustics = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_lava_haze) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_lava_haze, NULL);
        vk_world.pipeline_lava_haze = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_vol_composite) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_vol_composite, NULL);
        vk_world.pipeline_vol_composite = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_reflect_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_reflect_opaque, NULL);
        vk_world.pipeline_reflect_opaque = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_reflect_opaque_flip) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_reflect_opaque_flip, NULL);
        vk_world.pipeline_reflect_opaque_flip = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_reflect_sky) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_reflect_sky, NULL);
        vk_world.pipeline_reflect_sky = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_script_add) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_script_add, NULL);
        vk_world.pipeline_script_add = VK_NULL_HANDLE;
    }
    if (vk_world.pipeline_script_mod2x) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_script_mod2x, NULL);
        vk_world.pipeline_script_mod2x = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_sky) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_sky, NULL);
        vk_world.pipeline_sky = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_sky_array) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_sky_array, NULL);
        vk_world.pipeline_sky_array = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_sky_portal) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_sky_portal, NULL);
        vk_world.pipeline_sky_portal = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_opaque, NULL);
        vk_world.pipeline_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_cutout) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_cutout, NULL);
        vk_world.pipeline_cutout = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_depth_prepass) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_depth_prepass, NULL);
        vk_world.pipeline_depth_prepass = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_lightmap_debug_opaque) {
        vkDestroyPipeline(vk_world.ctx->device,
                          vk_world.pipeline_lightmap_debug_opaque, NULL);
        vk_world.pipeline_lightmap_debug_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_fast_lit_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_fast_lit_opaque,
                          NULL);
        vk_world.pipeline_fast_lit_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_fast_lit_no_fog_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_fast_lit_no_fog_opaque,
                          NULL);
        vk_world.pipeline_fast_lit_no_fog_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_fast_lit_glowmap_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_fast_lit_glowmap_opaque,
                          NULL);
        vk_world.pipeline_fast_lit_glowmap_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_fast_lit_glowmap_no_fog_opaque) {
        vkDestroyPipeline(vk_world.ctx->device,
                          vk_world.pipeline_fast_lit_glowmap_no_fog_opaque, NULL);
        vk_world.pipeline_fast_lit_glowmap_no_fog_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_texture_replace_opaque) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_texture_replace_opaque,
                          NULL);
        vk_world.pipeline_texture_replace_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_texture_replace_no_fog_opaque) {
        vkDestroyPipeline(vk_world.ctx->device,
                          vk_world.pipeline_texture_replace_no_fog_opaque, NULL);
        vk_world.pipeline_texture_replace_no_fog_opaque = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_bloom_extract) {
        vkDestroyPipeline(vk_world.ctx->device, vk_world.pipeline_bloom_extract, NULL);
        vk_world.pipeline_bloom_extract = VK_NULL_HANDLE;
    }

    if (vk_world.pipeline_lightmap_debug_alpha) {
        vkDestroyPipeline(vk_world.ctx->device,
                          vk_world.pipeline_lightmap_debug_alpha, NULL);
        vk_world.pipeline_lightmap_debug_alpha = VK_NULL_HANDLE;
    }

    VK_World_DestroyMdiSwapchainPipelines(vk_world.ctx);

    vk_world.liquid_pipes_attempted = false;
    vk_world.depth_prepass_attempted = false;
    vk_world.fast_lit_glowmap_attempted = false;
    vk_world.texture_replace_attempted = false;
    vk_world.sky_fallback_attempted = false;
    vk_world.bloom_extract_attempted = false;
    vk_world.mdi_pipes_attempted = false;
    vk_world.swapchain_ready = false;
}

typedef struct {
    bool            depth_prepass;
    bool            is_mdi;
    bool            alpha_blend;
    bool            cutout;
    bool            depth_test;
    VkCullModeFlags cull_mode;
    bool            sky_array;
    bool            bloom_extract;
    bool            fast_lit;
    bool            fast_lit_glowmap;
    bool            fast_lit_no_fog;
    bool            fast_lit_glowmap_no_fog;
    bool            texture_replace;
    bool            texture_replace_no_fog;
    bool            lightmap_debug;
    bool            is_liquid;
    int             shadow_filter_spec;
    bool            required;
    const char     *warn_msg;
    VkPipeline     *target;
    VkPipeline      out_main;
    VkPipeline      out_single;
    bool            ok;
} vk_world_pipe_job_t;

typedef struct {
    vk_context_t        *ctx;
    vk_world_pipe_job_t *jobs;
    VkPipelineCache     *worker_caches;
    uint32_t             num_workers;
} vk_world_pipe_batch_t;

static void VK_World_PipelineWorkerFn(void *user, uint32_t begin, uint32_t end,
                                      job_exec_ctx_t *jctx)
{
    vk_world_pipe_batch_t *b = (vk_world_pipe_batch_t *)user;
    uint32_t cslot = (jctx && !jctx->is_inline && jctx->worker_index < b->num_workers)
        ? jctx->worker_index : b->num_workers;
    VkPipelineCache cache = b->worker_caches ? b->worker_caches[cslot] : VK_NULL_HANDLE;

    for (uint32_t i = begin; i < end; ++i) {
        vk_world_pipe_job_t *j = &b->jobs[i];
        if (j->ok && j->out_main) {
            continue;
        }
        if (j->depth_prepass) {
            j->ok = VK_World_CreateDepthPrepassPipelineCached(
                b->ctx, cache, j->cull_mode, &j->out_main, &j->out_single, true);
        } else if (j->is_mdi) {
            j->ok = VK_World_CreateMdiPipelineCached(
                b->ctx, cache, j->shadow_filter_spec,
                j->fast_lit, j->fast_lit_no_fog,
                &j->out_main, &j->out_single, true);
        } else {
            j->ok = VK_World_CreatePipelineVariantCached(
                b->ctx, cache, j->alpha_blend, j->cutout, j->depth_test,
                j->cull_mode, j->sky_array, j->bloom_extract,
                j->fast_lit, j->fast_lit_glowmap, j->fast_lit_no_fog,
                j->fast_lit_glowmap_no_fog, j->texture_replace,
                j->texture_replace_no_fog, j->lightmap_debug, j->is_liquid,
                j->shadow_filter_spec, &j->out_main, &j->out_single, true);
        }
    }
}

static bool VK_World_RunPipelineBatch(vk_context_t *ctx, vk_world_pipe_job_t *jobs,
                                      uint32_t n, const char *job_name)
{
    const bool use_parallel =
        VK_ParallelPipelinesAllowed(ctx, vk_r_parallel_pipelines) && n > 1u;
    if (use_parallel) {
        /* On a cold cache, pre-compile jobs[0] into ctx->pipeline_cache before
         * cloning per-worker caches so workers inherit the compiled base world
         * shader binary instead of compiling it redundantly across threads. */
        if (!ctx->pipeline_cache_seed && ctx->pipeline_cache && n > 1u) {
            vk_world_pipe_job_t *sj = &jobs[0];
            if (sj->depth_prepass) {
                sj->ok = VK_World_CreateDepthPrepassPipelineCached(
                    ctx, ctx->pipeline_cache, sj->cull_mode,
                    &sj->out_main, &sj->out_single, true);
            } else if (sj->is_mdi) {
                sj->ok = VK_World_CreateMdiPipelineCached(
                    ctx, ctx->pipeline_cache, sj->shadow_filter_spec,
                    sj->fast_lit, sj->fast_lit_no_fog,
                    &sj->out_main, &sj->out_single, true);
            } else {
                sj->ok = VK_World_CreatePipelineVariantCached(
                    ctx, ctx->pipeline_cache, sj->alpha_blend, sj->cutout, sj->depth_test,
                    sj->cull_mode, sj->sky_array, sj->bloom_extract,
                    sj->fast_lit, sj->fast_lit_glowmap, sj->fast_lit_no_fog,
                    sj->fast_lit_glowmap_no_fog, sj->texture_replace,
                    sj->texture_replace_no_fog, sj->lightmap_debug, sj->is_liquid,
                    sj->shadow_filter_spec, &sj->out_main, &sj->out_single, true);
            }
        }

        uint32_t num_workers = min(Jobs_GetWorkerCount(), (uint32_t)JOBS_MAX_WORKERS);
        uint32_t cache_count = num_workers + 1u;
        VkPipelineCache caches[JOBS_MAX_WORKERS + 1u];
        VK_CreateWorkerPipelineCaches(ctx, caches, cache_count);

        vk_world_pipe_batch_t batch = {
            .ctx = ctx,
            .jobs = jobs,
            .worker_caches = caches,
            .num_workers = num_workers,
        };
        Jobs_ParallelFor(job_name, n, 1u, JOB_PRIORITY_HIGH,
                         VK_World_PipelineWorkerFn, &batch, NULL);
        R_LoadPerf_RecordParallelJob();

        VK_MergeAndDestroyWorkerPipelineCaches(ctx, caches, cache_count);

        bool failed_required = false;
        for (uint32_t i = 0; i < n; ++i) {
            vk_world_pipe_job_t *j = &jobs[i];
            if (j->ok && j->out_main) {
                if (j->out_single) {
                    if (!VK_RegisterScenePipelineVariant(ctx, j->out_main, j->out_single)) {
                        vkDestroyPipeline(ctx->device, j->out_single, NULL);
                        vkDestroyPipeline(ctx->device, j->out_main, NULL);
                        j->out_main = VK_NULL_HANDLE;
                        j->out_single = VK_NULL_HANDLE;
                        j->ok = false;
                    }
                }
            } else if (j->out_single) {
                vkDestroyPipeline(ctx->device, j->out_single, NULL);
                j->out_single = VK_NULL_HANDLE;
            }
            if (j->ok && j->out_main) {
                *j->target = j->out_main;
            } else if (j->required) {
                failed_required = true;
            } else if (j->warn_msg) {
                Com_WPrintf("%s", j->warn_msg);
            }
        }
        return !failed_required;
    }

    for (uint32_t i = 0; i < n; ++i) {
        vk_world_pipe_job_t *j = &jobs[i];
        bool ok = j->depth_prepass
            ? VK_World_CreateDepthPrepassPipeline(ctx, j->cull_mode, j->target)
            : j->is_mdi
            ? VK_World_CreateMdiPipeline(ctx, j->shadow_filter_spec,
                                         j->fast_lit, j->fast_lit_no_fog,
                                         j->target)
            : VK_World_CreatePipelineVariantEx(
                  ctx, j->alpha_blend, j->cutout, j->depth_test, j->cull_mode,
                  j->sky_array, j->bloom_extract, j->fast_lit, j->fast_lit_glowmap,
                  j->fast_lit_no_fog, j->fast_lit_glowmap_no_fog,
                  j->texture_replace, j->texture_replace_no_fog,
                  j->lightmap_debug, j->is_liquid, j->shadow_filter_spec, j->target);
        if (!ok) {
            if (j->required) {
                return false;
            }
            if (j->warn_msg) {
                Com_WPrintf("%s", j->warn_msg);
            }
        }
    }
    return true;
}

void VK_World_EnsureShadowSpecPipelines(int filter_spec)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        filter_spec < 0 || filter_spec >= VK_SHADOW_FILTER_SPEC_COUNT ||
        vk_world.shadow_spec_attempted[filter_spec]) {
        return;
    }

    vk_world.shadow_spec_attempted[filter_spec] = true;
    /* Base world pipelines already compiled for this filter_spec at swapchain setup. */
    if (filter_spec == vk_world.base_shadow_filter_spec) {
        return;
    }
    vk_context_t *ctx = vk_world.ctx;
    const VkCullModeFlags opaque_cull = ctx->opaque_cull_enabled
        ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;

    vk_world_pipe_job_t jobs[6];
    memset(jobs, 0, sizeof(jobs));
    uint32_t n = 0;
    jobs[n++] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull,
        .shadow_filter_spec = filter_spec,
        .target = &vk_world.pipeline_opaque_spec[filter_spec],
    };
    jobs[n++] = (vk_world_pipe_job_t){
        .cutout = true, .depth_test = true, .cull_mode = VK_CULL_MODE_NONE,
        .shadow_filter_spec = filter_spec,
        .target = &vk_world.pipeline_cutout_spec[filter_spec],
    };
    jobs[n++] = (vk_world_pipe_job_t){
        .alpha_blend = true, .cutout = true, .depth_test = true,
        .cull_mode = VK_CULL_MODE_NONE,
        .shadow_filter_spec = filter_spec,
        .target = &vk_world.pipeline_alpha_spec[filter_spec],
    };
    if (vk_world.mdi.infra_ready && vk_world.mdi.pipeline) {
        jobs[n++] = (vk_world_pipe_job_t){
            .is_mdi = true,
            .shadow_filter_spec = filter_spec,
            .target = &vk_world.mdi.pipeline_spec[filter_spec],
        };
    }
    if (vk_world.pipeline_liquid_opaque) {
        jobs[n++] = (vk_world_pipe_job_t){
            .depth_test = true, .cull_mode = VK_CULL_MODE_NONE, .is_liquid = true,
            .shadow_filter_spec = filter_spec,
            .target = &vk_world.pipeline_liquid_opaque_spec[filter_spec],
        };
    }
    if (vk_world.pipeline_liquid_alpha) {
        jobs[n++] = (vk_world_pipe_job_t){
            .alpha_blend = true, .cutout = true, .depth_test = true,
            .cull_mode = VK_CULL_MODE_NONE, .is_liquid = true,
            .shadow_filter_spec = filter_spec,
            .target = &vk_world.pipeline_liquid_alpha_spec[filter_spec],
        };
    }
    (void)VK_World_RunPipelineBatch(ctx, jobs, n, "vk_world_shadow_spec_pipes");
}

static bool VK_World_CreateDeferredCausticsPipeline(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->scene_render_pass || !vk_world.pipeline_layout) {
        return false;
    }
    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_liquid_caustics_vert_spv_size,
        .pCode = vk_liquid_caustics_vert_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vinfo, NULL, &vert_shader) != VK_SUCCESS) {
        return false;
    }
    const bool mrt = ctx->scene_bloom_mrt_active;
    VkShaderModuleCreateInfo finfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = mrt ? vk_liquid_caustics_mrt_frag_spv_size
                        : vk_liquid_caustics_frag_spv_size,
        .pCode = mrt ? vk_liquid_caustics_mrt_frag_spv
                     : vk_liquid_caustics_frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &finfo, NULL, &frag_shader) != VK_SUCCESS) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert_shader,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag_shader,
            .pName = "main",
        },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
    };
    // Multiplicative additive modulation: dst * (1 + caustic_rgb).
    // Attachment 1 outputs vec4(0.0) so identical blend state leaves bloom MRT untouched.
    VkPipelineColorBlendAttachmentState att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR,
        .dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState atts[2] = { att, att };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = atts,
    };
    VkDynamicState dyn_states[2] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = q_countof(dyn_states),
        .pDynamicStates = dyn_states,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = q_countof(stages),
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_world.pipeline_layout,
        .renderPass = ctx->scene_render_pass,
        .subpass = 0,
    };
    VkPipeline main_pipe = VK_NULL_HANDLE;
    bool ok = vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                        &pinfo, NULL, &main_pipe) == VK_SUCCESS;
    if (ok && ctx->scene_single_sample_render_pass) {
        VkPipeline single_pipe = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        pinfo.renderPass = ctx->scene_single_sample_render_pass;
        if (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                      &pinfo, NULL, &single_pipe) == VK_SUCCESS) {
            if (!VK_RegisterScenePipelineVariant(ctx, main_pipe, single_pipe)) {
                vkDestroyPipeline(ctx->device, single_pipe, NULL);
            }
        }
    }
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    if (ok) {
        vk_world.pipeline_deferred_caustics = main_pipe;
    }
    return ok;
}

static bool VK_World_CreateLavaHeatHazePipeline(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->scene_render_pass || !vk_world.pipeline_layout) {
        return false;
    }
    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_liquid_caustics_vert_spv_size,
        .pCode = vk_liquid_caustics_vert_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vinfo, NULL, &vert_shader) != VK_SUCCESS) {
        return false;
    }
    const bool mrt = ctx->scene_bloom_mrt_active;
    VkShaderModuleCreateInfo finfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = mrt ? vk_lava_haze_mrt_frag_spv_size
                        : vk_lava_haze_frag_spv_size,
        .pCode = mrt ? vk_lava_haze_mrt_frag_spv
                     : vk_lava_haze_frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &finfo, NULL, &frag_shader) != VK_SUCCESS) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert_shader,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag_shader,
            .pName = "main",
        },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
    };
    // Standard alpha blend identical on both attachments: attachment 1 outputs
    // vec4(0.0) so bloom MRT stays completely untouched without independentBlend.
    VkPipelineColorBlendAttachmentState att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState atts[2] = { att, att };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = atts,
    };
    VkDynamicState dyn_states[2] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = q_countof(dyn_states),
        .pDynamicStates = dyn_states,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = q_countof(stages),
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_world.pipeline_layout,
        .renderPass = ctx->scene_render_pass,
        .subpass = 0,
    };
    VkPipeline main_pipe = VK_NULL_HANDLE;
    bool ok = vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                        &pinfo, NULL, &main_pipe) == VK_SUCCESS;
    if (ok && ctx->scene_single_sample_render_pass) {
        VkPipeline single_pipe = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        pinfo.renderPass = ctx->scene_single_sample_render_pass;
        if (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                      &pinfo, NULL, &single_pipe) == VK_SUCCESS) {
            if (!VK_RegisterScenePipelineVariant(ctx, main_pipe, single_pipe)) {
                vkDestroyPipeline(ctx->device, single_pipe, NULL);
            }
        }
    }
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    if (ok) {
        vk_world.pipeline_lava_haze = main_pipe;
    }
    return ok;
}

static bool VK_World_CreateVolCompositePipeline(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !ctx->scene_render_pass || !vk_world.pipeline_layout) {
        return false;
    }
    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_liquid_caustics_vert_spv_size,
        .pCode = vk_liquid_caustics_vert_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vinfo, NULL, &vert_shader) != VK_SUCCESS) {
        return false;
    }
    const bool mrt = ctx->scene_bloom_mrt_active;
    VkShaderModuleCreateInfo finfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = mrt ? vk_vol_composite_mrt_frag_spv_size
                        : vk_vol_composite_frag_spv_size,
        .pCode = mrt ? vk_vol_composite_mrt_frag_spv
                     : vk_vol_composite_frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &finfo, NULL, &frag_shader) != VK_SUCCESS) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vert_shader,
            .pName = "main",
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = frag_shader,
            .pName = "main",
        },
    };
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
    };
    // Premultiplied blend identical on both attachments:
    // out_color = (inscatter, 1 - T) -> dst = inscatter + T * dst
    // out_bloom = (0, 0, 0, 1 - T)   -> dst_bloom = T * dst_bloom
    VkPipelineColorBlendAttachmentState att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState atts[2] = { att, att };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = atts,
    };
    VkDynamicState dyn_states[2] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = q_countof(dyn_states),
        .pDynamicStates = dyn_states,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = q_countof(stages),
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_world.pipeline_layout,
        .renderPass = ctx->scene_render_pass,
        .subpass = 0,
    };
    VkPipeline main_pipe = VK_NULL_HANDLE;
    bool ok = vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                        &pinfo, NULL, &main_pipe) == VK_SUCCESS;
    if (ok && ctx->scene_single_sample_render_pass) {
        VkPipeline single_pipe = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        pinfo.renderPass = ctx->scene_single_sample_render_pass;
        if (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                      &pinfo, NULL, &single_pipe) == VK_SUCCESS) {
            if (!VK_RegisterScenePipelineVariant(ctx, main_pipe, single_pipe)) {
                vkDestroyPipeline(ctx->device, single_pipe, NULL);
            }
        }
    }
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    if (ok) {
        vk_world.pipeline_vol_composite = main_pipe;
    }
    return ok;
}

static void VK_World_EnsureLightmapDebugPipelines(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.lightmap_debug_attempted) {
        return;
    }
    vk_world.lightmap_debug_attempted = true;
    vk_world_pipe_job_t jobs[2];
    memset(jobs, 0, sizeof(jobs));
    const int spec = VK_Shadow_ConfiguredFilterSpec();
    jobs[0] = (vk_world_pipe_job_t){
        .cutout = true, .depth_test = true, .cull_mode = VK_CULL_MODE_NONE,
        .lightmap_debug = true,
        .shadow_filter_spec = (spec >= 0) ? 0 : -1,
        .warn_msg = "Vulkan: native r_lightmap opaque pipeline unavailable; using the regular world pipeline\n",
        .target = &vk_world.pipeline_lightmap_debug_opaque,
    };
    jobs[1] = (vk_world_pipe_job_t){
        .alpha_blend = true, .cutout = true, .depth_test = true,
        .cull_mode = VK_CULL_MODE_NONE, .lightmap_debug = true,
        .shadow_filter_spec = (spec >= 0) ? 0 : -1,
        .warn_msg = "Vulkan: native r_lightmap alpha pipeline unavailable; using the regular alpha pipeline\n",
        .target = &vk_world.pipeline_lightmap_debug_alpha,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, jobs, 2u, "vk_world_lightmap_debug_pipes");
}

static void VK_World_EnsureLiquidPipelines(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        vk_world.liquid_pipes_attempted) {
        return;
    }
    vk_world.liquid_pipes_attempted = true;
    const int spec = (vk_world.base_shadow_filter_spec >= 0)
        ? vk_world.base_shadow_filter_spec
        : VK_Shadow_ConfiguredFilterSpec();
    vk_world_pipe_job_t jobs[2];
    memset(jobs, 0, sizeof(jobs));
    jobs[0] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = VK_CULL_MODE_NONE, .is_liquid = true,
        .shadow_filter_spec = spec,
        .warn_msg = "Vulkan: dedicated opaque liquid pipeline unavailable; using regular opaque pipeline\n",
        .target = &vk_world.pipeline_liquid_opaque,
    };
    jobs[1] = (vk_world_pipe_job_t){
        .alpha_blend = true, .cutout = true, .depth_test = true,
        .cull_mode = VK_CULL_MODE_NONE, .is_liquid = true,
        .shadow_filter_spec = spec,
        .warn_msg = "Vulkan: dedicated translucent liquid pipeline unavailable; using regular alpha pipeline\n",
        .target = &vk_world.pipeline_liquid_alpha,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, jobs, 2u, "vk_world_liquid_pipes");
}

static void VK_World_EnsureDepthPrepassPipeline(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        vk_world.depth_prepass_attempted) {
        return;
    }
    vk_world.depth_prepass_attempted = true;
    const VkCullModeFlags opaque_cull = vk_world.ctx->opaque_cull_enabled
        ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    (void)VK_World_CreateDepthPrepassPipeline(vk_world.ctx, opaque_cull,
                                              &vk_world.pipeline_depth_prepass);
}

static void VK_World_EnsureFastLitGlowmapPipelines(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        vk_world.fast_lit_glowmap_attempted) {
        return;
    }
    vk_world.fast_lit_glowmap_attempted = true;
    const VkCullModeFlags opaque_cull = vk_world.ctx->opaque_cull_enabled
        ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    const int spec = (vk_world.base_shadow_filter_spec >= 0)
        ? vk_world.base_shadow_filter_spec
        : VK_Shadow_ConfiguredFilterSpec();
    vk_world_pipe_job_t jobs[2];
    memset(jobs, 0, sizeof(jobs));
    jobs[0] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull, .fast_lit_glowmap = true,
        .shadow_filter_spec = spec,
        .target = &vk_world.pipeline_fast_lit_glowmap_opaque,
    };
    jobs[1] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull, .fast_lit_glowmap_no_fog = true,
        .shadow_filter_spec = spec,
        .target = &vk_world.pipeline_fast_lit_glowmap_no_fog_opaque,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, jobs, 2u, "vk_world_glowmap_pipes");
}

static void VK_World_EnsureTextureReplacePipelines(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        vk_world.texture_replace_attempted) {
        return;
    }
    vk_world.texture_replace_attempted = true;
    const VkCullModeFlags opaque_cull = vk_world.ctx->opaque_cull_enabled
        ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    const int spec = (vk_world.base_shadow_filter_spec >= 0)
        ? vk_world.base_shadow_filter_spec
        : VK_Shadow_ConfiguredFilterSpec();
    vk_world_pipe_job_t jobs[2];
    memset(jobs, 0, sizeof(jobs));
    jobs[0] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull, .texture_replace = true,
        .shadow_filter_spec = spec,
        .target = &vk_world.pipeline_texture_replace_opaque,
    };
    jobs[1] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull, .texture_replace_no_fog = true,
        .shadow_filter_spec = spec,
        .target = &vk_world.pipeline_texture_replace_no_fog_opaque,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, jobs, 2u, "vk_world_trep_pipes");
}

static void VK_World_EnsureSkyFallbackPipeline(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.sky_fallback_attempted) {
        return;
    }
    vk_world.sky_fallback_attempted = true;
    const int spec = (vk_world.base_shadow_filter_spec >= 0)
        ? vk_world.base_shadow_filter_spec
        : VK_Shadow_ConfiguredFilterSpec();
    vk_world_pipe_job_t job = {
        .cull_mode = VK_CULL_MODE_FRONT_BIT,
        .shadow_filter_spec = spec,
        .target = &vk_world.pipeline_sky,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, &job, 1u, "vk_world_sky_pipe");
}

static void VK_World_EnsureBloomExtractPipeline(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        !vk_world.ctx->bloom_extract_render_pass ||
        vk_world.bloom_extract_attempted) {
        return;
    }
    vk_world.bloom_extract_attempted = true;
    const int spec = (vk_world.base_shadow_filter_spec >= 0)
        ? vk_world.base_shadow_filter_spec
        : VK_Shadow_ConfiguredFilterSpec();
    vk_world_pipe_job_t job = {
        .cutout = true, .depth_test = true, .cull_mode = VK_CULL_MODE_NONE,
        .bloom_extract = true,
        .shadow_filter_spec = spec,
        .warn_msg = "Vulkan: authored bloom emission extraction unavailable; using scene fallback.\n",
        .target = &vk_world.pipeline_bloom_extract,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, &job, 1u, "vk_world_bloom_pipe");
}

static void VK_World_EnsureMdiPipelines(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.ctx ||
        vk_world.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        !vk_world.mdi.infra_ready || vk_world.mdi_pipes_attempted) {
        return;
    }
    vk_world.mdi_pipes_attempted = true;
    const int spec = (vk_world.base_shadow_filter_spec >= 0)
        ? vk_world.base_shadow_filter_spec
        : VK_Shadow_ConfiguredFilterSpec();
    vk_world_pipe_job_t jobs[3];
    memset(jobs, 0, sizeof(jobs));
    jobs[0] = (vk_world_pipe_job_t){
        .is_mdi = true, .shadow_filter_spec = spec,
        .target = &vk_world.mdi.pipeline,
    };
    jobs[1] = (vk_world_pipe_job_t){
        .is_mdi = true, .fast_lit = true, .shadow_filter_spec = spec,
        .target = &vk_world.mdi.pipeline_fast_lit,
    };
    jobs[2] = (vk_world_pipe_job_t){
        .is_mdi = true, .fast_lit = true, .fast_lit_no_fog = true,
        .shadow_filter_spec = spec,
        .target = &vk_world.mdi.pipeline_fast_lit_no_fog,
    };
    (void)VK_World_RunPipelineBatch(vk_world.ctx, jobs, 3u, "vk_world_mdi_pipes");
}

bool VK_World_CreateSwapchainResources(vk_context_t *ctx)
{
    if (!vk_world.initialized || !ctx || !ctx->scene_render_pass) {
        return false;
    }

    VK_World_DestroySwapchainResources(ctx);

    const uint64_t t_pipe = R_LoadPerf_BeginStage();
    const bool cpu_driver = (ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU);
    const VkCullModeFlags opaque_cull = ctx->opaque_cull_enabled
        ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;

    /* Only compile core Frame-1 world pipelines eagerly. Liquids, depth
     * pre-pass, fast-lit glowmap, texture-replace, fallback non-array sky,
     * non-MRT bloom extraction, and disabled MDI compile lazily on first use. */
    vk_world_pipe_job_t jobs[12];
    memset(jobs, 0, sizeof(jobs));
    uint32_t n = 0;

    jobs[n++] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull, .required = true,
        .target = &vk_world.pipeline_opaque
    };
    jobs[n++] = (vk_world_pipe_job_t){
        .cutout = true, .depth_test = true, .cull_mode = VK_CULL_MODE_NONE, .required = true,
        .target = &vk_world.pipeline_cutout
    };
    if (!cpu_driver) {
        jobs[n++] = (vk_world_pipe_job_t){
            .depth_test = true, .cull_mode = opaque_cull, .fast_lit = true,
            .warn_msg = "Vulkan: static world fast-light pipeline unavailable; using the general opaque pipeline\n",
            .target = &vk_world.pipeline_fast_lit_opaque
        };
        jobs[n++] = (vk_world_pipe_job_t){
            .depth_test = true, .cull_mode = opaque_cull, .fast_lit_no_fog = true,
            .warn_msg = "Vulkan: static world no-fog fast-light pipeline unavailable; using the fog-aware static pipeline\n",
            .target = &vk_world.pipeline_fast_lit_no_fog_opaque
        };
    }
    jobs[n++] = (vk_world_pipe_job_t){
        .alpha_blend = true, .cutout = true, .depth_test = true,
        .cull_mode = VK_CULL_MODE_NONE, .required = true,
        .target = &vk_world.pipeline_alpha
    };
    jobs[n++] = (vk_world_pipe_job_t){
        .cull_mode = VK_CULL_MODE_FRONT_BIT, .sky_array = true, .required = true,
        .target = &vk_world.pipeline_sky_array
    };
    jobs[n++] = (vk_world_pipe_job_t){
        .depth_test = true, .cull_mode = opaque_cull, .sky_array = true, .required = true,
        .target = &vk_world.pipeline_sky_portal
    };
    if (!cpu_driver && vk_world.mdi.infra_ready && vk_r_mdi && vk_r_mdi->integer) {
        vk_world.mdi_pipes_attempted = true;
        jobs[n++] = (vk_world_pipe_job_t){
            .is_mdi = true,
            .target = &vk_world.mdi.pipeline
        };
        jobs[n++] = (vk_world_pipe_job_t){
            .is_mdi = true,
            .fast_lit = true,
            .target = &vk_world.mdi.pipeline_fast_lit
        };
        jobs[n++] = (vk_world_pipe_job_t){
            .is_mdi = true,
            .fast_lit = true,
            .fast_lit_no_fog = true,
            .target = &vk_world.mdi.pipeline_fast_lit_no_fog
        };
    }
    const int init_spec = VK_Shadow_ConfiguredFilterSpec();
    vk_world.base_shadow_filter_spec = init_spec;
    for (uint32_t i = 0; i < n; ++i) {
        jobs[i].shadow_filter_spec = init_spec;
    }

    if (!VK_World_RunPipelineBatch(ctx, jobs, n, "vk_world_pipelines")) {
        VK_World_DestroySwapchainResources(ctx);
        R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
        return false;
    }

    R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
    vk_world.swapchain_ready = true;
    return true;
}

void VK_World_Shutdown(vk_context_t *ctx)
{
    VK_World_UnregisterIntensityCvars();
    VK_World_UnregisterLightmapBrightnessCvars();
    VK_World_UnregisterLightmapSaturationCvars();
    if (vk_r_lightmap_nearest) {
        vk_r_lightmap_nearest->changed = NULL;
    }

    if (!ctx)
        ctx = vk_world.ctx;

    if (!vk_world.initialized && !ctx && !vk_world.pipeline_layout &&
        !vk_world.sky_lightmap_white_image && !vk_world.bsp) {
        return;
    }

    if (ctx && ctx->device)
        vkDeviceWaitIdle(ctx->device);

    VK_World_DestroySwapchainResources(ctx);
    VK_World_DestroyVertexBuffer();
    VK_World_ClearMdiMapData();
    VK_World_ClearShowTrisPositions();
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_World_DestroyFrameVertexBuffer(&vk_world.frame_buffers[i]);
    }
    VK_World_DestroySkyVertexBuffer();
    VK_World_ClearBatches();
    VK_World_ClearScripted();
    VK_World_ClearLightmap();
    VK_World_ShutdownMdi(ctx);
    VK_World_ShutdownGpuLightmap(ctx);
    VK_World_UnsetSky();
    VK_World_FreeBSP();

    if (vk_world.sky_lightmap_white_image) {
        VK_UI_UnregisterImage(vk_world.sky_lightmap_white_image);
        vk_world.sky_lightmap_white_image = 0;
        vk_world.sky_lightmap_white_set = VK_NULL_HANDLE;
    }
    if (vk_world.decal_atlas_image) {
        VK_UI_UnregisterImage(vk_world.decal_atlas_image);
        vk_world.decal_atlas_image = 0;
        vk_world.decal_atlas_set = VK_NULL_HANDLE;
    }
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (vk_world.decal_buffers[i].vertex_buffer && ctx && ctx->device) {
            VkBuffer buf = vk_world.decal_buffers[i].vertex_buffer;
            vkDestroyBuffer(ctx->device, buf, NULL);
            VK_Alloc_FreeBuffer(ctx, buf);
            vk_world.decal_buffers[i].vertex_buffer = VK_NULL_HANDLE;
            vk_world.decal_buffers[i].vertex_memory = VK_NULL_HANDLE;
            vk_world.decal_buffers[i].vertex_mapped = NULL;
            vk_world.decal_buffers[i].vertex_capacity = 0;
        }
        for (int p = 0; p < 2; ++p) {
            if (vk_world.script_buffers[p][i].vertex_buffer && ctx && ctx->device) {
                VkBuffer sbuf = vk_world.script_buffers[p][i].vertex_buffer;
                vkDestroyBuffer(ctx->device, sbuf, NULL);
                VK_Alloc_FreeBuffer(ctx, sbuf);
                vk_world.script_buffers[p][i].vertex_buffer = VK_NULL_HANDLE;
                vk_world.script_buffers[p][i].vertex_memory = VK_NULL_HANDLE;
                vk_world.script_buffers[p][i].vertex_mapped = NULL;
                vk_world.script_buffers[p][i].vertex_capacity = 0;
            }
        }
    }
    for (int p = 0; p < 2; ++p) {
        free(vk_world.script_draws[p]);
        vk_world.script_draws[p] = NULL;
        vk_world.script_draw_capacity[p] = 0;
        vk_world.script_draw_count[p] = 0;
        vk_world.script_built_frame[p] = 0;
    }

    if (ctx && ctx->device && vk_world.pipeline_layout) {
        vkDestroyPipelineLayout(ctx->device, vk_world.pipeline_layout, NULL);
        vk_world.pipeline_layout = VK_NULL_HANDLE;
    }

    memset(&vk_world, 0, sizeof(vk_world));
}

static void VK_World_SetupQ1ClassicSky(void);

void VK_World_BeginRegistration(const char *map)
{
    if (!vk_world.initialized || !map || !*map) {
        return;
    }

    char bsp_path[MAX_QPATH];
    Q_concat(bsp_path, sizeof(bsp_path), "maps/", map, ".bsp");

    bsp_t *loaded = NULL;
    int ret = BSP_Load(bsp_path, &loaded);
    if (!loaded) {
        Com_Error(ERR_DROP, "VK_World_BeginRegistration: couldn't load %s: %s",
                  bsp_path, BSP_ErrorString(ret));
        return;
    }

    // Pre-frame effect queries must not see the previous scene's entities,
    // light styles or ground surface, even when restarting the same map.
    VK_World_ClearFrame();
    vk_world.last_ground_valid = false;
    vk_world.bmodel_ent_fd = NULL;
    vk_world.bmodel_ent_ptr = NULL;
    vk_world.relight_weights_fd = NULL;
    vk_world.relight_weights_valid = false;

    if (vk_world.bsp == loaded) {
        loaded->refcount--;
        VK_UI_TouchImage(vk_world.lightmap_handle);
        for (int s = 0; s < VK_WORLD_SKY_FACE_COUNT; ++s) {
            VK_UI_TouchImage(vk_world.sky_images[s]);
        }
        for (int t = 0; t < vk_world.texinfo_cache_count; ++t) {
            VK_UI_TouchImage(vk_world.texinfo_handles[t]);
        }
        for (int m = 0; m < vk_world.num_mat_scripts; ++m) {
            const vk_world_mat_script_t *ms = &vk_world.mat_scripts[m];
            for (int a = 0; a < ms->anim_count; ++a) {
                VK_UI_TouchImage(ms->anim_handles[a]);
            }
            if (ms->glow_handle) VK_UI_TouchImage(ms->glow_handle);
            if (ms->detail_handle) VK_UI_TouchImage(ms->detail_handle);
            if (ms->env_handle) VK_UI_TouchImage(ms->env_handle);
        }
        return;
    }

    vkDeviceWaitIdle(vk_world.ctx->device);

    VK_World_DestroyVertexBuffer();
    VK_World_ClearMdiMapData();
    VK_World_ClearShowTrisPositions();
    VK_World_ClearBatches();
    VK_World_ClearLightmap();
    VK_World_FreeBSP();
    vk_world.bsp = loaded;
    VK_World_PrepareLightmapGeometry(vk_world.bsp);
    VK_World_InitScriptedMaterials(loaded);
    R_Decals_SetWorld(loaded);
    R_PresentationFX_ResetMap(loaded, map);
    vk_world.has_reflect_faces = false;
    vk_world.has_portal_faces = false;
    vk_world.monitor_proj_valid = false;
    vk_world.monitor_proj_bsp = NULL;
    uint8_t *texinfo_reflect_masks = NULL;
    if (loaded->numtexinfo > 0) {
        texinfo_reflect_masks = calloc((size_t)loaded->numtexinfo, sizeof(*texinfo_reflect_masks));
        if (texinfo_reflect_masks) {
            for (int t = 0; t < loaded->numtexinfo; ++t) {
                const mtexinfo_t *ti = &loaded->texinfo[t];
                const kmq2_skin_script_t *fsc = ti->kmq2_script
                    ? (const kmq2_skin_script_t *)ti->kmq2_script : NULL;
                const char *tname = ti->name;
                const r_material_t *fmat = tname[0] ? R_Material_FindByName(tname, IT_WALL) : NULL;
                uint8_t mask = 0;
                if (Q_stristr(tname, "mirror") || Q_stristr(tname, "reflect") || (fsc && fsc->mirror)) {
                    mask |= VK_REFLECT_CAND_MIRROR;
                }
                if ((fsc && fsc->portal) || (fmat && fmat->portal) || Q_stristr(tname, "portal")) {
                    mask |= VK_REFLECT_CAND_PORTAL;
                }
                if ((fsc && fsc->camera_target[0]) || (fmat && fmat->camera_target[0]) ||
                    Q_stristr(tname, "camera") || Q_stristr(tname, "monitor")) {
                    mask |= VK_REFLECT_CAND_CAMERA;
                }
                if ((ti->draw_flags & SURF_WARP) != 0) {
                    mask |= VK_REFLECT_CAND_WATER;
                }
                texinfo_reflect_masks[t] = mask;
                if (mask & VK_REFLECT_CAND_MIRROR) {
                    vk_world.has_reflect_faces = true;
                }
                if (mask & (VK_REFLECT_CAND_PORTAL | VK_REFLECT_CAND_CAMERA)) {
                    vk_world.has_portal_faces = true;
                }
            }
        }
    }
    if (!VK_World_BuildWorldFaceMask(vk_world.bsp)) {
        free(texinfo_reflect_masks);
        VK_World_FreeBSP();
        Com_Error(ERR_DROP, "VK_World_BeginRegistration: failed to build world face mask for %s", map);
        return;
    }

    Q_strlcpy(vk_world.map_name, map, sizeof(vk_world.map_name));
    vk_world.sky_world_size = 4096.0f;
    if (vk_world.bsp->numnodes > 0) {
        vec3_t extents;
        VectorSubtract(vk_world.bsp->nodes[0].maxs, vk_world.bsp->nodes[0].mins, extents);
        float radius = VectorLength(extents) * 0.5f;
        vk_world.sky_world_size = max(1024.0f, radius * 2.0f);
    }
    vk_world.sky_geometry_dirty = true;

    vk_world_face_lightmap_t *face_lms = NULL;
    byte *atlas_rgba = NULL;
    int atlas_size = 0;
    bool atlas_is_hdr = false;
    if (!VK_World_BuildLightmapAtlas(vk_world.bsp, NULL, &face_lms, &atlas_size,
                                     &atlas_rgba, &atlas_is_hdr)) {
        free(texinfo_reflect_masks);
        free(face_lms);
        free(atlas_rgba);
        Com_Error(ERR_DROP,
                  "VK_World_BeginRegistration: failed to build world lightmaps "
                  "for %s",
                  map);
        return;
    }
    vk_world_sky_data_gen_cached = R_MapLights_GetSkyDataGeneration();

    const bool lm_nearest = vk_r_lightmap_nearest && vk_r_lightmap_nearest->integer != 0;
    const imageflags_t lm_filter_flag = lm_nearest ? IF_NEAREST : IF_LINEAR;
    qhandle_t lightmap_handle = vk_world.gpu_lm.pipelines_ready
        ? VK_UI_RegisterLightmapAtlas("**world_lightmap**", atlas_size, atlas_size,
                                      atlas_rgba, atlas_is_hdr, true, lm_nearest)
        : (atlas_is_hdr
           ? VK_UI_RegisterRawImageRGBA16F("**world_lightmap**", atlas_size, atlas_size,
                                           (const uint16_t *)atlas_rgba, IT_PIC, lm_filter_flag)
           : VK_UI_RegisterRawImage("**world_lightmap**", atlas_size, atlas_size,
                                    atlas_rgba, IT_PIC, lm_filter_flag));
    if (lightmap_handle) {
        if (vk_world.bsp && vk_world.bsp->deluxemap && face_lms && atlas_size > 0) {
            size_t dbytes = (size_t)atlas_size * (size_t)atlas_size * 4u;
            byte *deluxe_rgba = (byte *)malloc(dbytes);
            if (deluxe_rgba) {
                for (size_t p = 0; p < dbytes; p += 4u) {
                    deluxe_rgba[p + 0] = 128;
                    deluxe_rgba[p + 1] = 128;
                    deluxe_rgba[p + 2] = 255;
                    deluxe_rgba[p + 3] = 0;
                }
                for (int fi = 0; fi < vk_world.bsp->numfaces; ++fi) {
                    const mface_t *face = &vk_world.bsp->faces[fi];
                    const vk_world_face_lightmap_t *flm = &face_lms[fi];
                    if (!flm->has_lightmap || !face->deluxemap ||
                        flm->width <= 0 || flm->height <= 0) {
                        continue;
                    }
                    const byte *src = face->deluxemap;
                    for (int ty = 0; ty < flm->height; ++ty) {
                        int ay = (int)flm->y + ty;
                        if (ay < 0 || ay >= atlas_size) continue;
                        for (int tx = 0; tx < flm->width; ++tx) {
                            int ax = (int)flm->x + tx;
                            if (ax < 0 || ax >= atlas_size) continue;
                            byte *dst = deluxe_rgba + ((size_t)ay * (size_t)atlas_size + (size_t)ax) * 4u;
                            dst[0] = src[0];
                            dst[1] = src[1];
                            dst[2] = src[2];
                            dst[3] = 255;
                            src += 3;
                        }
                    }
                }
                VK_UI_AttachLightmapCompanion(lightmap_handle, atlas_size, atlas_size, deluxe_rgba);
                free(deluxe_rgba);
            }
        }
    }
    if (!lightmap_handle) {
      free(texinfo_reflect_masks);
      free(face_lms);
      free(atlas_rgba);
      Com_Error(ERR_DROP,
                "VK_World_BeginRegistration: failed to register world "
                "lightmaps for %s",
                map);
      return;
    }

    VkDescriptorSet lightmap_set = VK_UI_GetDescriptorSetForImage(lightmap_handle);
    if (!lightmap_set) {
        VK_UI_UnregisterImage(lightmap_handle);
        free(texinfo_reflect_masks);
        free(face_lms);
        free(atlas_rgba);
        Com_Error(ERR_DROP, "VK_World_BeginRegistration: failed to bind world lightmaps for %s", map);
        return;
    }

    vk_world_vertex_t *vertices = NULL;
    vk_world_material_t *materials = NULL;
    vk_world_face_info_t *face_infos = NULL;
    uint32_t *subdiv_indices = NULL;
    uint32_t vertex_count = 0;
    uint32_t total_indices = 0;
    uint32_t material_count = 0;
    uint32_t face_info_count = 0;
    uint32_t subdiv_index_count = 0;
    uint32_t alpha_face_total = 0;
    bool has_trans_warp = false;
    bool has_bloom_emission = false;
    if (!VK_World_BuildMesh(&vertices, &vertex_count, &total_indices,
                            &materials, &material_count,
                            &face_infos, &face_info_count,
                            &subdiv_indices, &subdiv_index_count,
                            &alpha_face_total, &has_trans_warp,
                            &has_bloom_emission, face_lms, atlas_size)) {
        VK_UI_UnregisterImage(lightmap_handle);
        free(texinfo_reflect_masks);
        free(face_lms);
        free(atlas_rgba);
        free(vertices);
        free(materials);
        free(face_infos);
        free(subdiv_indices);
        Com_Error(ERR_DROP, "VK_World_BeginRegistration: failed to build world mesh for %s", map);
        return;
    }

    if (!VK_World_SetShowTrisPositions(vertices, vertex_count, face_infos,
                                       face_info_count, subdiv_indices,
                                       total_indices)) {
        VK_UI_UnregisterImage(lightmap_handle);
        free(texinfo_reflect_masks);
        free(face_lms);
        free(atlas_rgba);
        free(vertices);
        free(materials);
        free(face_infos);
        free(subdiv_indices);
        Com_Error(ERR_DROP,
                  "VK_World_BeginRegistration: failed to retain show-tris geometry for %s",
                  map);
        return;
    }

    VK_World_BeginUploadBatch();
    if (!VK_World_UploadVertices(vertices, vertex_count) ||
        !VK_World_EnsureFrameIndexBuffers(total_indices)) {
        (void)VK_World_EndUploadBatch(false);
        VK_UI_UnregisterImage(lightmap_handle);
        VK_World_ClearShowTrisPositions();
        free(texinfo_reflect_masks);
        free(face_lms);
        free(atlas_rgba);
        free(vertices);
        free(materials);
        free(face_infos);
        free(subdiv_indices);
        Com_Error(ERR_DROP, "VK_World_BeginRegistration: failed to upload world mesh for %s", map);
        return;
    }

    free(vertices);

    // Keep cached texinfo tables populated by VK_World_BuildMesh
    qhandle_t *saved_tex_handles = vk_world.texinfo_handles;
    VkDescriptorSet *saved_tex_ds = vk_world.texinfo_descriptor_sets;
    vec2_t *saved_tex_inv = vk_world.texinfo_inv_sizes;
    int saved_tex_count = vk_world.texinfo_cache_count;
    vk_world.texinfo_handles = NULL;
    vk_world.texinfo_descriptor_sets = NULL;
    vk_world.texinfo_inv_sizes = NULL;
    vk_world.texinfo_cache_count = 0;

    VK_World_ClearBatches();
    vk_world.texinfo_handles = saved_tex_handles;
    vk_world.texinfo_descriptor_sets = saved_tex_ds;
    vk_world.texinfo_inv_sizes = saved_tex_inv;
    vk_world.texinfo_cache_count = saved_tex_count;

    vk_world.materials = materials;
    vk_world.material_count = material_count;
    vk_world.face_infos = face_infos;
    vk_world.face_info_count = face_info_count;
    vk_world.subdiv_indices = subdiv_indices;
    vk_world.subdiv_index_count = subdiv_index_count;
    vk_world.total_world_indices = total_indices;
    vk_world.has_trans_warp = has_trans_warp;
    vk_world.has_bloom_emission_map = has_bloom_emission;
    vk_world.visible_bloom_emission = false;

    vk_world.viewcluster1 = -2;
    vk_world.viewcluster2 = -2;

    // Pre-index mirror/portal/camera/water faces once at map registration so
    // per-frame planar reflection/portal selection skips non-candidate faces.
    if (vk_world.bsp && vk_world.bsp->faces && vk_world.bsp->numfaces > 0) {
        uint32_t cand_cap = 0;
        uint32_t cand_count = 0;
        vk_world_reflect_cand_t *cands = NULL;
        for (int i = 0; i < vk_world.bsp->numfaces; ++i) {
            const mface_t *face = &vk_world.bsp->faces[i];
            if (!face->plane || !face->texinfo || face->numsurfedges < 3) {
                continue;
            }
            uint8_t mask = 0;
            const ptrdiff_t tidx = face->texinfo - vk_world.bsp->texinfo;
            if (texinfo_reflect_masks && tidx >= 0 && tidx < vk_world.bsp->numtexinfo) {
                mask = texinfo_reflect_masks[tidx];
                if ((mask & VK_REFLECT_CAND_WATER) &&
                    R_Liquids_ClassifySurface(vk_world.bsp, face) == R_LIQUID_TYPE_LAVA) {
                    mask &= (uint8_t)~VK_REFLECT_CAND_WATER;
                }
            } else {
                const kmq2_skin_script_t *fsc = face->texinfo->kmq2_script
                    ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
                const char *tname = face->texinfo->name;
                const r_material_t *fmat = tname[0] ? R_Material_FindByName(tname, IT_WALL) : NULL;
                if (Q_stristr(tname, "mirror") || Q_stristr(tname, "reflect") || (fsc && fsc->mirror)) {
                    mask |= VK_REFLECT_CAND_MIRROR;
                }
                if ((fsc && fsc->portal) || (fmat && fmat->portal) || Q_stristr(tname, "portal")) {
                    mask |= VK_REFLECT_CAND_PORTAL;
                }
                if ((fsc && fsc->camera_target[0]) || (fmat && fmat->camera_target[0]) ||
                    Q_stristr(tname, "camera") || Q_stristr(tname, "monitor")) {
                    mask |= VK_REFLECT_CAND_CAMERA;
                }
                if ((face->texinfo->draw_flags & SURF_WARP) != 0 &&
                    R_Liquids_ClassifySurface(vk_world.bsp, face) != R_LIQUID_TYPE_LAVA) {
                    mask |= VK_REFLECT_CAND_WATER;
                }
            }
            if (!mask) {
                continue;
            }
            if (cand_count >= cand_cap) {
                uint32_t next_cap = cand_cap ? cand_cap * 2u : 32u;
                vk_world_reflect_cand_t *next = realloc(cands, (size_t)next_cap * sizeof(*next));
                if (!next) {
                    break;
                }
                cands = next;
                cand_cap = next_cap;
            }
            cands[cand_count++] = (vk_world_reflect_cand_t){
                .face_index = i,
                .kind_mask = mask,
            };
        }
        vk_world.reflect_candidates = cands;
        vk_world.reflect_candidate_count = cand_count;
    }
    free(texinfo_reflect_masks);
    vk_world.visframe = 0;
    vk_world.drawframe = 0;
    vk_world.dlightframe = 0;

    uint32_t opaque_cap = max(material_count * 2u, 1u);
    vk_world.opaque_runs = malloc((size_t)opaque_cap * sizeof(*vk_world.opaque_runs));
    vk_world.opaque_run_capacity = vk_world.opaque_runs ? opaque_cap : 0u;
    if (alpha_face_total > 0) {
        vk_world.visible_alpha_faces =
            malloc((size_t)alpha_face_total * sizeof(*vk_world.visible_alpha_faces));
        vk_world.alpha_runs =
            malloc((size_t)alpha_face_total * sizeof(*vk_world.alpha_runs));
        vk_world.alpha_run_capacity = vk_world.alpha_runs ? alpha_face_total : 0u;
    }
    vk_world.lightmap_handle = lightmap_handle;
    vk_world.lightmap_descriptor_set = lightmap_set;
    vk_world.face_lms = face_lms;
    vk_world.lightmap_rgba = atlas_rgba;
    vk_world.lightmap_is_hdr = atlas_is_hdr;
    vk_world.lightmap_atlas_size = atlas_size;
    if (vk_world.bsp && vk_world.bsp->numfaces > 0 && face_lms) {
        uint32_t anim_count = 0;
        for (int i = 0; i < vk_world.bsp->numfaces; i++) {
            const mface_t *face = &vk_world.bsp->faces[i];
            if (!VK_World_DrawableFace(face) || !face_lms[i].has_lightmap) {
                continue;
            }
            for (int s = 0; s < face->numstyles; s++) {
                byte style = face->styles[s];
                if (style == 255) {
                    break;
                }
                if (style != 0) {
                    anim_count++;
                    break;
                }
            }
        }
        if (anim_count > 0) {
            vk_world.animated_lm_faces = malloc((size_t)anim_count *
                                                sizeof(*vk_world.animated_lm_faces));
            if (vk_world.animated_lm_faces) {
                uint32_t write_idx = 0;
                for (int i = 0; i < vk_world.bsp->numfaces && write_idx < anim_count; i++) {
                    const mface_t *face = &vk_world.bsp->faces[i];
                    if (!VK_World_DrawableFace(face) || !face_lms[i].has_lightmap) {
                        continue;
                    }
                    for (int s = 0; s < face->numstyles; s++) {
                        byte style = face->styles[s];
                        if (style == 255) {
                            break;
                        }
                        if (style != 0) {
                            vk_world.animated_lm_faces[write_idx++] = (uint32_t)i;
                            break;
                        }
                    }
                }
                vk_world.animated_lm_face_count = write_idx;
            }
        }
        vk_world.dirty_lm_faces = malloc((size_t)vk_world.bsp->numfaces *
                                         sizeof(*vk_world.dirty_lm_faces));
    }
    vk_world.lightmap_built_shift = VK_World_LightmapShift();
    vk_world.lightmap_built_cap = VK_World_LightmapCap();
    vk_world.lightmap_built_sat = VK_World_LightmapSaturation();
    vk_world.style_cache_valid = false;
    vk_world.first_draw_logged = false;

    if (VK_World_BuildGpuLightmapMapData() &&
        vk_r_gpu_lightstyles && vk_r_gpu_lightstyles->integer) {
        free(vk_world.lightmap_rgba);
        vk_world.lightmap_rgba = NULL;
    }
    if (vk_r_mdi && vk_r_mdi->integer) {
        (void)VK_World_BuildMdiMapData();
    }
    (void)VK_World_EndUploadBatch(true);

    // Synthesize 6-face Vulkan sky cubemap from embedded or external 24-bit Q1 classic sky (#55)
    VK_World_SetupQ1ClassicSky();

    Com_DPrintf("VK_World_BeginRegistration: map=%s vertices=%u indices=%u materials=%u\n",
                map, vertex_count, total_indices, material_count);
}

static void VK_World_SetupQ1ClassicSky(void)
{
    if (!vk_world.bsp || !vk_world.bsp->q1_data ||
        vk_world.bsp->q1_data->sky_miptex_index < 0 ||
        vk_world.bsp->q1_data->sky_miptex_index >= vk_world.bsp->q1_data->num_miptex) {
        return;
    }

    const q1_miptex_t *sky_mt = &vk_world.bsp->q1_data->miptex[vk_world.bsp->q1_data->sky_miptex_index];
    q1_miptex_t ext_mt = *sky_mt;
    byte *ext_packed = NULL;

    /* Probe external 24-bit classic sky (_solid/_alpha or combined sheet, honoring #69) */
    if (Q1_BSP_AllowExternalTextures()) {
        int lw = 0, lh = 0;
        if (sky_mt->ext_sky_solid_path[0]) {
            void *sraw = NULL;
            int slen = FS_LoadFile(sky_mt->ext_sky_solid_path, &sraw);
            if (sraw && slen > 0) {
                byte *srgba = NULL;
                int sw = 0, sh = 0;
                const char *sext = COM_FileExtension(sky_mt->ext_sky_solid_path);
                if (R_ImageCodec_DecodeMemoryMalloc(sraw, (size_t)slen, sext, &sw, &sh, &srgba, NULL)) {
                    byte *argba = NULL;
                    int aw = 0, ah = 0;
                    if (sky_mt->ext_sky_alpha_path[0]) {
                        void *araw = NULL;
                        int alen = FS_LoadFile(sky_mt->ext_sky_alpha_path, &araw);
                        if (araw && alen > 0) {
                            const char *aext = COM_FileExtension(sky_mt->ext_sky_alpha_path);
                            (void)R_ImageCodec_DecodeMemoryMalloc(araw, (size_t)alen, aext, &aw, &ah, &argba, NULL);
                            FS_FreeFile(araw);
                        }
                    }
                    Q1_BSP_PackSkyLayersRGBA(srgba, sw, sh, argba, aw, ah, &lw, &lh, &ext_packed);
                    free(argba);
                    free(srgba);
                }
                FS_FreeFile(sraw);
            }
        }
        if (!ext_packed && sky_mt->ext_path[0]) {
            void *raw = NULL;
            int len = FS_LoadFile(sky_mt->ext_path, &raw);
            if (raw && len > 0) {
                byte *rgba = NULL;
                int w = 0, h = 0;
                const char *ext = COM_FileExtension(sky_mt->ext_path);
                if (R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, ext, &w, &h, &rgba, NULL)) {
                    Q1_BSP_PackSkySheetRGBA(rgba, w, h, &lw, &lh, &ext_packed);
                    free(rgba);
                }
                FS_FreeFile(raw);
            }
        }
        if (ext_packed && lw > 0 && lh > 0) {
            ext_mt.rgba = ext_packed;
            ext_mt.sky_layer_w = lw;
            ext_mt.sky_layer_h = lh;
            sky_mt = &ext_mt;
        }
    }

    int base_dim = (sky_mt->sky_layer_w > sky_mt->sky_layer_h) ? sky_mt->sky_layer_w : sky_mt->sky_layer_h;
    const int face_sz = Q_clip(base_dim > 0 ? base_dim : 128, 128, 256);
    byte *faces[VK_WORLD_SKY_FACE_COUNT] = { 0 };
    bool alloc_ok = true;
    for (int s = 0; s < VK_WORLD_SKY_FACE_COUNT; s++) {
        faces[s] = malloc((size_t)face_sz * (size_t)face_sz * 4);
        if (!faces[s]) alloc_ok = false;
    }
    if (alloc_ok && Q1_BSP_SynthesizeSkyCubemap(sky_mt, face_sz, faces)) {
        VK_World_UnsetSky();
        VectorSet(vk_world.sky_axis, 0.0f, 0.0f, 1.0f);
        bool all_ok = true;
        for (int s = 0; s < VK_WORLD_SKY_FACE_COUNT; s++) {
            char sky_key[MAX_QPATH];
            Q_snprintf(sky_key, sizeof(sky_key), "*q1sky_%08x_%d",
                       vk_world.bsp->checksum, s);
            vk_world.sky_images[s] = VK_UI_RegisterRawImage(sky_key, face_sz, face_sz,
                                                            faces[s], IT_SKY, IF_NONE);
            vk_world.sky_descriptor_sets[s] = VK_UI_GetDescriptorSetForImage(vk_world.sky_images[s]);
            vk_world.sky_uv_inset[s][0] = 0.5f / (float)face_sz;
            vk_world.sky_uv_inset[s][1] = 0.5f / (float)face_sz;
            if (!vk_world.sky_images[s] || !vk_world.sky_descriptor_sets[s]) {
                all_ok = false;
            }
        }
        if (all_ok) {
            VK_World_CreateSkyTextureArray();
            vk_world.sky_rotate = 3.0f;
            vk_world.sky_autorotate = true;
            vk_world.sky_is_procedural = true;
            vk_world.sky_name[0] = '\0';
            vk_world.sky_fs_gen = 0;
            vk_world.sky_enabled = true;
            vk_world.sky_geometry_dirty = true;
        } else {
            VK_World_UnsetSky();
        }
    }
    for (int s = 0; s < VK_WORLD_SKY_FACE_COUNT; s++) {
        free(faces[s]);
    }
    Z_Free(ext_packed);
}

static bool VK_World_ResolveQ1SkyFace(const char *name, const char *suf, char *out, size_t out_sz)
{
    static const char *const prefixes[] = { "gfx/env/", "env/" };
    static const char *const exts[] = { ".tga", ".png", ".jpg", ".dds", ".pcx" };
    const size_t nlen = strlen(name);
    const bool has_us = (nlen > 0 && name[nlen - 1] == '_');

    for (size_t p = 0; p < q_countof(prefixes); p++) {
        for (int sep = 0; sep < (has_us ? 1 : 2); sep++) {
            const char *mid = sep ? "_" : "";
            for (size_t e = 0; e < q_countof(exts); e++) {
                char cand[MAX_QPATH];
                if (Q_snprintf(cand, sizeof(cand), "%s%s%s%s%s",
                               prefixes[p], name, mid, suf, exts[e]) < sizeof(cand) &&
                    FS_FileExists(cand)) {
                    Q_strlcpy(out, cand, out_sz);
                    return true;
                }
            }
        }
    }
    return false;
}

static bool VK_World_ResolveDaikatanaSkyFace(const char *name, const char *suf, char *out, size_t out_sz)
{
    static const char *const prefixes[] = { "env/32bit/", "env/" };
    static const char *const exts[] = { ".tga", ".bmp", ".png", ".pcx" };

    while (*name == '/' || *name == '\\')
        name++;
    if (!Q_stricmpn(name, "env/32bit/", 10))
        name += 10;
    else if (!Q_stricmpn(name, "env/", 4))
        name += 4;

    for (size_t p = 0; p < q_countof(prefixes); p++) {
        for (size_t e = 0; e < q_countof(exts); e++) {
            char cand[MAX_QPATH];
            if (Q_snprintf(cand, sizeof(cand), "%s%s%s%s",
                           prefixes[p], name, suf, exts[e]) < sizeof(cand) &&
                FS_FileExists(cand)) {
                Q_strlcpy(out, cand, out_sz);
                return true;
            }
        }
    }
    return false;
}

static bool VK_World_ResolveAnachronoxSkyFace(const char *name, const char *suf, char *out, size_t out_sz)
{
    static const char *const prefixes[] = { "graphics/sky/", "env/" };
    static const char *const exts[] = { ".tga", ".png", ".pcx", ".bmp" };

    for (size_t p = 0; p < q_countof(prefixes); p++) {
        for (size_t e = 0; e < q_countof(exts); e++) {
            char cand[MAX_QPATH];
            if (Q_snprintf(cand, sizeof(cand), "%s%s%s%s",
                           prefixes[p], name, suf, exts[e]) < sizeof(cand) &&
                FS_FileExists(cand)) {
                Q_strlcpy(out, cand, out_sz);
                return true;
            }
        }
    }
    return false;
}

void VK_World_EndRegistration(void)
{
    if (!vk_world.initialized) {
        return;
    }
    if (vk_world.lightmap_handle) {
        VK_UI_TouchImage(vk_world.lightmap_handle);
    }
    if (vk_world.sky_lightmap_white_image) {
        VK_UI_TouchImage(vk_world.sky_lightmap_white_image);
    }
    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
        if (vk_world.sky_images[i]) {
            VK_UI_TouchImage(vk_world.sky_images[i]);
        }
    }
    if (vk_world.texinfo_handles) {
        for (int i = 0; i < vk_world.texinfo_cache_count; i++) {
            if (vk_world.texinfo_handles[i]) {
                VK_UI_TouchImage(vk_world.texinfo_handles[i]);
            }
        }
    }
    if (vk_world.mat_scripts) {
        for (int m = 0; m < vk_world.num_mat_scripts; m++) {
            const vk_world_mat_script_t *ms = &vk_world.mat_scripts[m];
            for (int a = 0; a < ms->anim_count; a++) {
                if (ms->anim_handles[a]) {
                    VK_UI_TouchImage(ms->anim_handles[a]);
                }
            }
            if (ms->glow_handle) VK_UI_TouchImage(ms->glow_handle);
            if (ms->detail_handle) VK_UI_TouchImage(ms->detail_handle);
            if (ms->env_handle) VK_UI_TouchImage(ms->env_handle);
        }
    }
}

void VK_World_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis)
{
    if (!vk_world.initialized) {
        return;
    }

    VK_PBR_OnSkyChanged(name);

    bool had_sky_images = false;
    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
        if (vk_world.sky_images[i]) {
            had_sky_images = true;
            break;
        }
    }

    if (!name || !*name || (vk_drawsky && !vk_drawsky->integer)) {
        if (had_sky_images && vk_world.ctx && vk_world.ctx->device) {
            vkDeviceWaitIdle(vk_world.ctx->device);
        }
        VK_World_UnsetSky();
        if (Com_GameUsesQ1Runtime() && (!vk_drawsky || vk_drawsky->integer)) {
            VK_World_SetupQ1ClassicSky();
        }
        return;
    }

    vec3_t normalized_axis = { 0.0f, 0.0f, 1.0f };
    if (!axis || VectorNormalize2(axis, normalized_axis) < 0.001f) {
        rotate = 0.0f;
    }

    if (!rotate) {
        autorotate = false;
    }

    const uint64_t cur_fs_gen = FS_GetGeneration();
    if (had_sky_images && vk_world.sky_enabled && !vk_world.sky_is_procedural &&
        vk_world.sky_fs_gen == cur_fs_gen && !FS_pathcmp(vk_world.sky_name, name)) {
        for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
            if (vk_world.sky_images[i]) {
                VK_UI_TouchImage(vk_world.sky_images[i]);
            }
        }
        VectorCopy(normalized_axis, vk_world.sky_axis);
        vk_world.sky_rotate = rotate;
        vk_world.sky_autorotate = autorotate;
        vk_world.sky_geometry_dirty = true;
        return;
    }

    char resolved_face_paths[VK_WORLD_SKY_FACE_COUNT][MAX_QPATH];
    const bool is_q1 = Com_GameUsesQ1Runtime();
    const bool is_dk = Com_GameIsDaikatana();
    const bool is_anox = Com_GameIsAnachronox();
    bool is_sof_sky = false;
    if (is_q1) {
        for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
            if (!VK_World_ResolveQ1SkyFace(name, com_env_suf[i], resolved_face_paths[i], sizeof(resolved_face_paths[i]))) {
                Com_DPrintf("Vulkan Q1 sky '%s' missing face '%s'; keeping classic sky\n", name, com_env_suf[i]);
                return;
            }
        }
    } else if (is_dk) {
        for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
            if (!VK_World_ResolveDaikatanaSkyFace(name, com_env_suf[i], resolved_face_paths[i], sizeof(resolved_face_paths[i]))) {
                Com_DPrintf("Vulkan Daikatana sky '%s' missing face '%s'\n", name, com_env_suf[i]);
                if (had_sky_images && vk_world.ctx && vk_world.ctx->device) {
                    vkDeviceWaitIdle(vk_world.ctx->device);
                }
                VK_World_UnsetSky();
                return;
            }
        }
    } else if (is_anox) {
        for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
            if (!VK_World_ResolveAnachronoxSkyFace(name, com_env_suf[i], resolved_face_paths[i], sizeof(resolved_face_paths[i]))) {
                Com_DPrintf("Vulkan Anachronox sky '%s' missing face '%s'\n", name, com_env_suf[i]);
                if (had_sky_images && vk_world.ctx && vk_world.ctx->device) {
                    vkDeviceWaitIdle(vk_world.ctx->device);
                }
                VK_World_UnsetSky();
                return;
            }
        }
    } else if (Com_GameIsSoF()) {
        char script_path[MAX_QPATH];
        char *script_buf = NULL;
        if (Q_snprintf(script_path, sizeof(script_path), "pics/sky/%s.txt", name) < sizeof(script_path)) {
            int slen = FS_LoadFile(script_path, (void **)&script_buf);
            if (script_buf && slen > 0) {
                sof_sky_script_t sky;
                if (SoF_ParseSkyScript(script_buf, (size_t)slen, &sky)) {
                    const char *fallback = sky.faces[4][0] ? sky.faces[4] : sky.faces[0];
                    is_sof_sky = true;
                    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
                        const char *face = sky.faces[i][0] ? sky.faces[i] : fallback;
                        if (!face || !face[0] ||
                            Q_snprintf(resolved_face_paths[i], sizeof(resolved_face_paths[i]),
                                       "%s.m32", face) >= sizeof(resolved_face_paths[i])) {
                            is_sof_sky = false;
                            break;
                        }
                    }
                }
            }
            if (script_buf)
                FS_FreeFile(script_buf);
        }
    }

    if (had_sky_images && vk_world.ctx && vk_world.ctx->device) {
        vkDeviceWaitIdle(vk_world.ctx->device);
    }
    VK_World_UnsetSky();
    VectorCopy(normalized_axis, vk_world.sky_axis);

    qhandle_t new_images[VK_WORLD_SKY_FACE_COUNT] = { 0 };
    VkDescriptorSet new_sets[VK_WORLD_SKY_FACE_COUNT] = { VK_NULL_HANDLE };
    vec2_t new_uv_insets[VK_WORLD_SKY_FACE_COUNT] = { 0 };

    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
        char pathname[MAX_QPATH];
        imageflags_t sky_flags = IF_NONE;
        if (is_q1 || is_dk || is_anox || is_sof_sky) {
            Q_strlcpy(pathname, resolved_face_paths[i], sizeof(pathname));
            sky_flags = IF_KEEP_EXTENSION;
        } else if (Com_GameIsHeretic2()) {
            if (Q_concat(pathname, sizeof(pathname), "pics/Skies/", name, com_env_suf[i], ".m8") >= sizeof(pathname)) {
                for (int k = 0; k < i; k++) {
                    if (new_images[k]) {
                        VK_UI_UnregisterImage(new_images[k]);
                    }
                }
                Com_WPrintf("Vulkan sky path too long for %s\n", name);
                return;
            }
        } else if (Q_concat(pathname, sizeof(pathname), "env/", name, com_env_suf[i], ".tga") >= sizeof(pathname)) {
            for (int k = 0; k < i; k++) {
                if (new_images[k]) {
                    VK_UI_UnregisterImage(new_images[k]);
                }
            }
            Com_WPrintf("Vulkan sky path too long for %s\n", name);
            return;
        }

        new_images[i] = VK_UI_RegisterImage(pathname, IT_SKY, sky_flags);
        if (!new_images[i]) {
            for (int k = 0; k <= i; k++) {
                if (new_images[k]) {
                    VK_UI_UnregisterImage(new_images[k]);
                }
            }
            Com_WPrintf("Vulkan failed to load sky face %s\n", pathname);
            return;
        }

        new_sets[i] = VK_UI_GetDescriptorSetForImage(new_images[i]);
        if (!new_sets[i]) {
            for (int k = 0; k <= i; k++) {
                if (new_images[k]) {
                    VK_UI_UnregisterImage(new_images[k]);
                }
            }
            Com_WPrintf("Vulkan failed to bind sky face %s\n", pathname);
            return;
        }

        int width = 0;
        int height = 0;
        VK_UI_GetUploadSize(&width, &height, new_images[i]);
        if (width > 0 && height > 0) {
            new_uv_insets[i][0] = 0.5f / (float)width;
            new_uv_insets[i][1] = 0.5f / (float)height;
        } else {
            new_uv_insets[i][0] = 1.0f / 512.0f;
            new_uv_insets[i][1] = 1.0f / 512.0f;
        }
    }

    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; i++) {
        vk_world.sky_images[i] = new_images[i];
        vk_world.sky_descriptor_sets[i] = new_sets[i];
        Vector2Copy(new_uv_insets[i], vk_world.sky_uv_inset[i]);
    }

    if (!VK_World_CreateSkyTextureArray()) {
        // Some legacy sky sets use incompatible source images. Preserve the
        // six-face path in that case rather than degrading or rerouting the
        // native Vulkan renderer.
        Com_DPrintf("VK_World_SetSky: sky texture array unavailable; using six-face draws\n");
    }

    vk_world.sky_rotate = rotate;
    vk_world.sky_autorotate = autorotate;
    Q_strlcpy(vk_world.sky_name, name, sizeof(vk_world.sky_name));
    vk_world.sky_fs_gen = cur_fs_gen;
    vk_world.sky_is_procedural = false;
    vk_world.sky_enabled = true;
    vk_world.sky_geometry_dirty = true;
    Q_strlcpy(vk_world.saved_stock_sky_name, name, sizeof(vk_world.saved_stock_sky_name));
    VectorCopy(vk_world.sky_axis, vk_world.saved_stock_sky_axis);
    vk_world.saved_stock_sky_rotate = rotate;
    vk_world.saved_stock_sky_autorotate = autorotate;
    vk_world.saved_stock_sky_valid = true;

    Com_DPrintf("VK_World_SetSky: %s rotate=%.2f autorotate=%d axis=(%.2f %.2f %.2f)\n",
                name, rotate, autorotate ? 1 : 0,
                vk_world.sky_axis[0], vk_world.sky_axis[1], vk_world.sky_axis[2]);
}

static void VK_World_ComputeFramePush(const refdef_t *fd, renderer_world_push_t *out_push)
{
    float znear = VK_GetZNear();
    float zfar = 8192.0f;

    if (vk_world.bsp && vk_world.bsp->numnodes > 0) {
        vec3_t extents;
        VectorSubtract(vk_world.bsp->nodes[0].maxs, vk_world.bsp->nodes[0].mins, extents);
        float radius = VectorLength(extents) * 0.5f;
        zfar = max(2048.0f, radius * 8.0f);
    }

    renderer_view_push_t view_push;
    R_BuildViewPush(fd, znear, zfar, &view_push);
    R_BuildWorldPush(&view_push, out_push);
}

static void VK_World_SetupFrustum(const refdef_t *fd)
{
    vec3_t viewaxis[3];
    AnglesToAxis(fd->viewangles, viewaxis);

    vec_t angle = DEG2RAD(fd->fov_x * 0.5f);
    vec_t sf = sinf(angle);
    vec_t cf = cosf(angle);
    vec3_t forward, left, up;

    VectorScale(viewaxis[0], sf, forward);
    VectorScale(viewaxis[1], cf, left);
    VectorAdd(forward, left, vk_world.frustum_planes[0].normal);
    VectorSubtract(forward, left, vk_world.frustum_planes[1].normal);

    angle = DEG2RAD(fd->fov_y * 0.5f);
    sf = sinf(angle);
    cf = cosf(angle);
    VectorScale(viewaxis[0], sf, forward);
    VectorScale(viewaxis[2], cf, up);
    VectorAdd(forward, up, vk_world.frustum_planes[2].normal);
    VectorSubtract(forward, up, vk_world.frustum_planes[3].normal);

    for (int i = 0; i < 4; ++i) {
        cplane_t *p = &vk_world.frustum_planes[i];
        p->dist = DotProduct(fd->vieworg, p->normal);
        p->type = PLANE_NON_AXIAL;
        SetPlaneSignbits(p);
    }
}

static void VK_World_MarkLeaves(const refdef_t *fd)
{
    bsp_t *bsp = vk_world.bsp;
    if (!bsp || !bsp->nodes) {
        return;
    }

    const bool novis = (vk_gl_novis && vk_gl_novis->integer != 0) ||
                       Q1_BSP_ShouldBypassPVSForUnvisedWater(bsp);
    if (novis != vk_world.last_novis) {
        vk_world.last_novis = novis;
        vk_world.viewcluster1 = -2;
        vk_world.viewcluster2 = -2;
    }

    if (vk_gl_lockpvs && vk_gl_lockpvs->integer && vk_world.visframe != 0) {
        return;
    }

    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, fd->vieworg);
    int cluster1 = leaf->cluster;
    int cluster2 = cluster1;
    vec3_t tmp;
    VectorCopy(fd->vieworg, tmp);
    if (!leaf->contents[0]) {
        tmp[2] -= 16.0f;
    } else {
        tmp[2] += 16.0f;
    }
    leaf = BSP_PointLeaf(bsp->nodes, tmp);
    if (!(leaf->contents[0] & CONTENTS_SOLID)) {
        cluster2 = leaf->cluster;
    }

    if (cluster1 == vk_world.viewcluster1 && cluster2 == vk_world.viewcluster2 &&
        vk_world.visframe != 0) {
        return;
    }

    if (!++vk_world.visframe) {
        vk_world.visframe = 1;
    }
    vk_world.viewcluster1 = cluster1;
    vk_world.viewcluster2 = cluster2;

    if (!bsp->vis || novis || cluster1 == -1) {
        for (int i = 0; i < bsp->numnodes; ++i) {
            bsp->nodes[i].visframe = vk_world.visframe;
        }
        for (int i = 0; i < bsp->numleafs; ++i) {
            bsp->leafs[i].visframe = vk_world.visframe;
        }
        return;
    }

    visrow_t vis1, vis2;
    BSP_ClusterVis(bsp, &vis1, cluster1, DVIS_PVS);
    if (cluster1 != cluster2) {
        BSP_ClusterVis(bsp, &vis2, cluster2, DVIS_PVS);
        int longs = VIS_FAST_LONGS(bsp->visrowsize);
        for (int i = 0; i < longs; ++i) {
            vis1.l[i] |= vis2.l[i];
        }
    }

    for (int i = 0; i < bsp->numleafs; ++i) {
        mleaf_t *l = &bsp->leafs[i];
        int c = l->cluster;
        if (c == -1 || !Q_IsBitSet(vis1.b, c)) {
            continue;
        }
        for (mnode_t *node = (mnode_t *)l;
             node && node->visframe != vk_world.visframe;
             node = node->parent) {
            node->visframe = vk_world.visframe;
        }
    }
}

static void VK_World_MarkLights_r(const mnode_t *node, const vec3_t center, float radius)
{
    while (node && node->plane) {
        if (node->visframe != vk_world.visframe) {
            return;
        }
        vec_t dot = PlaneDiffFast(center, node->plane);
        if (dot > radius) {
            node = node->children[0];
            continue;
        }
        if (dot < -radius) {
            node = node->children[1];
            continue;
        }
        mface_t *face = node->firstface;
        for (int i = 0; i < node->numfaces; ++i, ++face) {
            face->dlightframe = vk_world.dlightframe;
        }
        VK_World_MarkLights_r(node->children[0], center, radius);
        node = node->children[1];
    }
}

static void VK_World_MarkLights(const refdef_t *fd)
{
    vk_world.dlights_marked = false;
    if (!vk_world.bsp || !vk_world.bsp->nodes || !fd || !fd->dlights ||
        fd->num_dlights <= 0 ||
        (vk_gl_dynamic && !vk_gl_dynamic->integer) ||
        !VK_Shadow_HasActiveReceiverLighting() ||
        VK_Shadow_HasActiveSunLighting() ||
        VK_Shadow_HasActiveR11Lighting()) {
        return;
    }

    if (!++vk_world.dlightframe) {
        vk_world.dlightframe = 1;
    }
    vk_world.dlights_marked = true;

    const int nl = min(fd->num_dlights, (int)MAX_DLIGHTS);
    for (int i = 0; i < nl; ++i) {
        const dlight_t *dl = &fd->dlights[i];
        float radius = dl->radius;
        vec3_t center;
        VectorCopy(dl->origin, center);
        if (dl->light_type == DLIGHT_SPOT && dl->sphere[3] > 0.0f) {
            VectorCopy(dl->sphere, center);
            radius = min(radius, dl->sphere[3] + 64.0f);
        }
        if (radius <= 0.0f) {
            continue;
        }
        bool culled = false;
        for (int p = 0; p < 4; ++p) {
            if (PlaneDiffFast(center, &vk_world.frustum_planes[p]) < -radius) {
                culled = true;
                break;
            }
        }
        if (culled) {
            continue;
        }
        VK_World_MarkLights_r(vk_world.bsp->nodes, center, radius);
    }
}

#define VK_WORLD_NODE_CLIPPED   0
#define VK_WORLD_NODE_UNCLIPPED MASK(4)

static inline bool VK_World_ClipNode(const mnode_t *node, int *clipflags)
{
    int flags = *clipflags;
    if (flags == VK_WORLD_NODE_UNCLIPPED) {
        return true;
    }
    for (int i = 0, mask = 1; i < 4; ++i, mask <<= 1) {
        if (flags & mask) {
            continue;
        }
        box_plane_t bits = BoxOnPlaneSide(node->mins, node->maxs,
                                          &vk_world.frustum_planes[i]);
        if (bits == BOX_BEHIND) {
            return false;
        }
        if (bits == BOX_INFRONT) {
            flags |= mask;
        }
    }
    *clipflags = flags;
    return true;
}

static inline void VK_World_VisitLeaf(const mleaf_t *leaf, const refdef_t *fd)
{
    if (leaf->contents[0] == CONTENTS_SOLID) {
        return;
    }
    if (fd->areabits && !Q_IsBitSet(fd->areabits, leaf->area)) {
        return;
    }
    for (int i = 0; i < leaf->numleaffaces; ++i) {
        leaf->firstleafface[i]->drawframe = vk_world.drawframe;
    }
}

static inline void VK_World_VisitNode(const mnode_t *node)
{
    const mface_t *base = vk_world.bsp->faces;
    mface_t *face = node->firstface;
    for (int i = 0; i < node->numfaces; ++i, ++face) {
        if (face->drawframe != vk_world.drawframe) {
            continue;
        }
        int32_t face_index = (int32_t)(face - base);
        if (face_index < 0 || (uint32_t)face_index >= vk_world.face_info_count) {
            continue;
        }
        vk_world_face_info_t *info = &vk_world.face_infos[face_index];
        if (info->material_id == UINT32_MAX || info->num_indices == 0) {
            continue;
        }
        info->next_visible = -1;
        if ((info->vertex_flags & VK_WORLD_VERTEX_WARP) != 0 &&
            (info->liquid_kind != R_LIQUID_TYPE_LAVA
                ? fabsf(info->normal_z) > 0.7f
                : info->normal_z > 0.7f)) {
            R_Liquids_AddVisibleVolume(
                info->mins, info->maxs, (r_liquid_type_t)info->liquid_kind,
                (info->vertex_flags & VK_WORLD_VERTEX_FLOWING) != 0);
        }
        const bool defer_opaque_warp =
            (info->vertex_flags & VK_WORLD_VERTEX_WARP) != 0 &&
            vk_world.frame_defer_opaque_warp;
        if (info->flags & VK_WORLD_BATCH_SKY) {
            if (vk_world.visible_sky_head == -1) {
                vk_world.visible_sky_head = face_index;
            } else {
                vk_world.face_infos[vk_world.visible_sky_tail].next_visible = face_index;
            }
            vk_world.visible_sky_tail = face_index;
        } else if ((info->flags & VK_WORLD_BATCH_ALPHA) || defer_opaque_warp) {
            if (vk_world.visible_alpha_faces &&
                vk_world.visible_alpha_count < vk_world.alpha_run_capacity) {
                vk_world.visible_alpha_faces[vk_world.visible_alpha_count++] =
                    (uint32_t)face_index;
            }
        } else {
            if (vk_world.mdi.use_this_frame && vk_world.mdi.face_to_surf) {
                int32_t sidx = vk_world.mdi.face_to_surf[face_index];
                if (sidx >= 0) {
                    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
                    vk_world.mdi.frame_face_count++;
                    vk_world.mdi.frame_index_count += info->num_indices;
                    if (vk_world.mdi.frame_use_gpu_cull) {
                        if (vk_world.mdi.pvs_cpu) {
                            vk_world.mdi.pvs_cpu[(uint32_t)sidx >> 5u] |= (1u << ((uint32_t)sidx & 31u));
                        }
                    } else if (vk_world.mdi.frame_cpu_cmd_count < vk_world.mdi.num_surfs) {
                        VkDrawIndexedIndirectCommand *cmds =
                            (VkDrawIndexedIndirectCommand *)vk_world.mdi.frames[slot].cmd_mapped;
                        uint32_t uidx = (uint32_t)sidx;
                        cmds[vk_world.mdi.frame_cpu_cmd_count++] = (VkDrawIndexedIndirectCommand){
                            .indexCount = vk_world.mdi.surf_index_counts[uidx],
                            .instanceCount = 1u,
                            .firstIndex = vk_world.mdi.surf_first_indices[uidx],
                            .vertexOffset = 0,
                            .firstInstance = vk_world.mdi.surf_mat_indices[uidx],
                        };
                    }
                    if (info->flags & VK_WORLD_BATCH_BLOOM_EMISSION) {
                        vk_world.visible_bloom_emission = true;
                    }
                    continue;
                }
            }
            vk_world_material_t *mat = &vk_world.materials[info->material_id];
            const bool face_dlit = vk_world.dlights_marked &&
                (face->dlightframe == vk_world.dlightframe);
            if (face_dlit) {
                if (mat->lit_head == -1) {
                    mat->lit_head = face_index;
                } else {
                    vk_world.face_infos[mat->lit_tail].next_visible = face_index;
                }
                mat->lit_tail = face_index;
            } else {
                if (mat->unlit_head == -1) {
                    mat->unlit_head = face_index;
                } else {
                    vk_world.face_infos[mat->unlit_tail].next_visible = face_index;
                }
                mat->unlit_tail = face_index;
            }
            if (info->flags & VK_WORLD_BATCH_BLOOM_EMISSION) {
                vk_world.visible_bloom_emission = true;
            }
        }
    }
}

static void VK_World_WalkNode_r(const mnode_t *node, int clipflags,
                                const refdef_t *fd)
{
    while (node && node->visframe == vk_world.visframe) {
        if (!VK_World_ClipNode(node, &clipflags)) {
            break;
        }
        if (!node->plane) {
            VK_World_VisitLeaf((const mleaf_t *)node, fd);
            break;
        }
        vec_t dot = PlaneDiffFast(fd->vieworg, node->plane);
        int side = dot < 0.0f;
        VK_World_WalkNode_r(node->children[side], clipflags, fd);
        VK_World_VisitNode(node);
        node = node->children[side ^ 1];
    }
}

static int VK_World_CompareAlphaFaces(const void *left, const void *right)
{
    const uint32_t left_index = *(const uint32_t *)left;
    const uint32_t right_index = *(const uint32_t *)right;
    const vk_world_face_info_t *left_face = &vk_world.face_infos[left_index];
    const vk_world_face_info_t *right_face = &vk_world.face_infos[right_index];
    const vec3_t vieworg = {
        vk_world.current_fd->vieworg[0], vk_world.current_fd->vieworg[1],
        vk_world.current_fd->vieworg[2],
    };
    const float left_distance = DistanceSquared(left_face->center, vieworg);
    const float right_distance = DistanceSquared(right_face->center, vieworg);

    if (left_distance > right_distance) {
        return -1;
    }
    if (left_distance < right_distance) {
        return 1;
    }
    return left_index < right_index ? -1 : left_index > right_index;
}

static inline uint32_t VK_World_EmitFaceIndices(uint32_t fi, uint32_t *dst, uint32_t idx_out)
{
    const vk_world_face_info_t *info = &vk_world.face_infos[fi];
    const mface_t *face = &vk_world.bsp->faces[fi];
    if (info->subdiv_index_count >= 3 && vk_world.subdiv_indices && !R_Liquids_UseFlatFall(face)) {
        memcpy(dst + idx_out, vk_world.subdiv_indices + info->first_subdiv_index,
               (size_t)info->subdiv_index_count * sizeof(uint32_t));
        return idx_out + info->subdiv_index_count;
    }
    const uint32_t fv = info->first_vertex;
    for (uint32_t j = 1; j + 1 < face->numsurfedges; ++j) {
        dst[idx_out++] = fv;
        dst[idx_out++] = fv + j;
        dst[idx_out++] = fv + j + 1u;
    }
    return idx_out;
}

static inline uint32_t VK_World_EmitFaceListIndices(int32_t head,
                                                    uint32_t *dst,
                                                    uint32_t idx_out,
                                                    uint32_t cap)
{
    for (int32_t fi = head; fi != -1; fi = vk_world.face_infos[fi].next_visible) {
        const vk_world_face_info_t *info = &vk_world.face_infos[fi];
        if (idx_out + info->num_indices > cap) {
            break;
        }
        idx_out = VK_World_EmitFaceIndices(fi, dst, idx_out);
    }
    return idx_out;
}

static bool VK_World_BuildVisibleLists(const refdef_t *fd)
{
    vk_world_frame_buffer_t *frame = VK_World_CurrentFrameBuffer();
    if (!frame || !frame->index_mapped || !vk_world.bsp || !vk_world.bsp->nodes ||
        !vk_world.face_infos || !vk_world.materials) {
        return false;
    }

    vk_world.opaque_run_count = 0;
    vk_world.alpha_run_count = 0;
    vk_world.script_built_frame[0] = 0;
    vk_world.script_built_frame[1] = 0;
    vk_world.script_draw_count[0] = 0;
    vk_world.script_draw_count[1] = 0;
    vk_world.visible_alpha_count = 0;
    vk_world.sky_first_index = 0;
    vk_world.sky_index_count = 0;
    vk_world.visible_sky_head = -1;
    vk_world.visible_sky_tail = -1;
    vk_world.visible_bloom_emission = false;
    vk_world.frame_has_trans_warp = false;
    vk_world.frame_caustic_volume_count = 0;
    vk_world.frame_has_lava_haze = false;
    R_Liquids_BeginFrameVolumes();
    {
        const float legacy_refract = vk_warp_refraction ? vk_warp_refraction->value : 0.1f;
        vk_world.frame_defer_opaque_warp =
            !(vk_shaders && vk_shaders->integer == 0) &&
            R_Liquids_RefractionActive(legacy_refract);
    }

    vk_world.mdi.use_this_frame = VK_World_ShouldUseMdi();
    vk_world.mdi.frame_use_gpu_cull = false;
    vk_world.mdi.frame_use_indirect_count = false;
    vk_world.mdi.frame_face_count = 0;
    vk_world.mdi.frame_index_count = 0;
    vk_world.mdi.frame_cpu_cmd_count = 0;
    if (vk_world.mdi.use_this_frame) {
        const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
        vk_world.mdi.frame_use_gpu_cull =
            vk_r_gpu_cull && vk_r_gpu_cull->integer >= 1 && VK_World_EnsureMdiCullPipeline();
        vk_world.mdi.frame_use_indirect_count =
            vk_world.mdi.frame_use_gpu_cull &&
            vk_world.ctx->draw_indirect_count_supported &&
            vk_world.ctx->cmd_draw_indexed_indirect_count != NULL;
        if (vk_world.mdi.frame_use_gpu_cull && vk_world.mdi.pvs_cpu) {
            memset(vk_world.mdi.pvs_cpu, 0, vk_world.mdi.frames[slot].pvs_bytes);
        }
    }

    if (!++vk_world.drawframe) {
        vk_world.drawframe = 1;
    }

    VK_World_SetupFrustum(fd);
    VK_World_MarkLeaves(fd);
    VK_World_MarkLights(fd);

    const int clip_mode = (!vk_gl_cull_nodes || vk_gl_cull_nodes->integer)
        ? VK_WORLD_NODE_CLIPPED : VK_WORLD_NODE_UNCLIPPED;
    VK_World_WalkNode_r(vk_world.bsp->nodes, clip_mode, fd);

    if (vk_world.mdi.use_this_frame && vk_world.mdi.frame_use_gpu_cull &&
        vk_world.mdi.frame_face_count > 0 && vk_world.mdi.pvs_cpu) {
        const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
        if (vk_world.mdi.frames[slot].pvs_mapped) {
            memcpy(vk_world.mdi.frames[slot].pvs_mapped, vk_world.mdi.pvs_cpu,
                   vk_world.mdi.frames[slot].pvs_bytes);
        }
    }

    uint32_t *dst = frame->index_mapped;
    const uint32_t cap = frame->index_capacity;
    uint32_t idx_out = 0;

    // 1. Visible sky portals -> single indexed draw run
    if (vk_world.visible_sky_head != -1) {
        vk_world.sky_first_index = idx_out;
        idx_out = VK_World_EmitFaceListIndices(vk_world.visible_sky_head, dst,
                                               idx_out, cap);
        vk_world.sky_index_count = idx_out - vk_world.sky_first_index;
    }

    // 2. Opaque unlit runs (grouped by pre-sorted material/pipeline class)
    for (uint32_t m = 0; m < vk_world.material_count; ++m) {
        vk_world_material_t *mat = &vk_world.materials[m];
        if (mat->unlit_head == -1) {
            continue;
        }
        const int32_t first_face = mat->unlit_head;
        uint32_t start = idx_out;
        idx_out = VK_World_EmitFaceListIndices(mat->unlit_head, dst, idx_out, cap);
        uint32_t count = idx_out - start;
        mat->unlit_head = -1;
        mat->unlit_tail = -1;
        if (count > 0 && mat->texture_handle > 0 && first_face >= 0) {
            float dist = Distance(fd->vieworg, vk_world.face_infos[first_face].center);
            VK_UI_TouchImageForStreaming(mat->texture_handle, dist);
        }
        if (count > 0 && vk_world.opaque_runs &&
            vk_world.opaque_run_count < vk_world.opaque_run_capacity) {
            vk_world.opaque_runs[vk_world.opaque_run_count++] = (vk_world_draw_run_t){
                .first_index = start,
                .index_count = count,
                .descriptor_set = mat->descriptor_set,
                .flags = mat->flags,
                .vertex_flags = mat->vertex_flags,
                .has_dlights = false,
            };
        }
    }

    // 3. Opaque dlight-touched runs (grouped together on pipeline_opaque)
    for (uint32_t m = 0; m < vk_world.material_count; ++m) {
        vk_world_material_t *mat = &vk_world.materials[m];
        if (mat->lit_head == -1) {
            continue;
        }
        const int32_t first_face = mat->lit_head;
        uint32_t start = idx_out;
        idx_out = VK_World_EmitFaceListIndices(mat->lit_head, dst, idx_out, cap);
        uint32_t count = idx_out - start;
        mat->lit_head = -1;
        mat->lit_tail = -1;
        if (count > 0 && mat->texture_handle > 0 && first_face >= 0) {
            float dist = Distance(fd->vieworg, vk_world.face_infos[first_face].center);
            VK_UI_TouchImageForStreaming(mat->texture_handle, dist);
        }
        if (count > 0 && vk_world.opaque_runs &&
            vk_world.opaque_run_count < vk_world.opaque_run_capacity) {
            vk_world.opaque_runs[vk_world.opaque_run_count++] = (vk_world_draw_run_t){
                .first_index = start,
                .index_count = count,
                .descriptor_set = mat->descriptor_set,
                .flags = mat->flags,
                .vertex_flags = mat->vertex_flags,
                .has_dlights = true,
            };
        }
    }

    // 4. Visible transparent faces: qsort ONLY visible faces, then coalesce adjacent same-material runs
    if (vk_world.visible_alpha_count > 1) {
        qsort(vk_world.visible_alpha_faces, vk_world.visible_alpha_count,
              sizeof(*vk_world.visible_alpha_faces), VK_World_CompareAlphaFaces);
    }
    for (uint32_t i = 0; i < vk_world.visible_alpha_count; ++i) {
        const vk_world_face_info_t *info =
            &vk_world.face_infos[vk_world.visible_alpha_faces[i]];
        if (idx_out + info->num_indices > cap) {
            break;
        }
        const vk_world_material_t *mat = &vk_world.materials[info->material_id];
        if (mat->vertex_flags & VK_WORLD_VERTEX_WARP) {
            vk_world.frame_has_trans_warp = true;
        }
        const uint32_t start = idx_out;
        idx_out = VK_World_EmitFaceIndices(vk_world.visible_alpha_faces[i], dst, idx_out);
        const uint32_t count = idx_out - start;
        if (count == 0 || !vk_world.alpha_runs) {
            continue;
        }
        if (vk_world.alpha_run_count > 0) {
            vk_world_draw_run_t *prev =
                &vk_world.alpha_runs[vk_world.alpha_run_count - 1];
            if (prev->descriptor_set == mat->descriptor_set &&
                prev->flags == mat->flags &&
                prev->vertex_flags == mat->vertex_flags &&
                prev->first_index + prev->index_count == start) {
                prev->index_count += count;
                continue;
            }
        }
        if (vk_world.alpha_run_count < vk_world.alpha_run_capacity) {
            vk_world.alpha_runs[vk_world.alpha_run_count++] = (vk_world_draw_run_t){
                .first_index = start,
                .index_count = count,
                .descriptor_set = mat->descriptor_set,
                .flags = mat->flags,
                .vertex_flags = mat->vertex_flags,
                .has_dlights = true,
            };
        }
    }

    return true;
}

static bool VK_World_BuildReflectionLists(const vec3_t pvs_org)
{
    vk_world.reflect_run_count = 0;
    vk_world.reflect_sky_first_index = 0;
    vk_world.reflect_sky_index_count = 0;
    if (!vk_world.bsp || !vk_world.bsp->nodes || !vk_world.face_infos ||
        !vk_world.materials || !vk_world.total_world_indices) {
        return false;
    }
    if (!VK_World_EnsureReflectIndexBuffers(vk_world.total_world_indices)) {
        return false;
    }
    const uint32_t need_cap = max(vk_world.opaque_run_capacity, vk_world.material_count);
    if (vk_world.reflect_run_capacity < need_cap) {
        vk_world_draw_run_t *runs = malloc((size_t)need_cap * sizeof(*runs));
        if (!runs) {
            return false;
        }
        free(vk_world.reflect_runs);
        vk_world.reflect_runs = runs;
        vk_world.reflect_run_capacity = need_cap;
    }

    vk_world_frame_buffer_t *frame = VK_World_CurrentFrameBuffer();
    if (!frame || !frame->reflect_index_mapped || !frame->reflect_index_capacity) {
        return false;
    }

    const bsp_t *bsp = vk_world.bsp;
    if (!++vk_world.reflect_drawframe) {
        vk_world.reflect_drawframe = 1;
    }
    const uint32_t mark = vk_world.reflect_drawframe;

    const bool novis = (vk_gl_novis && vk_gl_novis->integer) ||
                       Q1_BSP_ShouldBypassPVSForUnvisedWater(bsp);
    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, pvs_org);
    int cluster1 = leaf ? leaf->cluster : -1;
    int cluster2 = cluster1;
    if (leaf) {
        vec3_t tmp;
        VectorCopy(pvs_org, tmp);
        tmp[2] += leaf->contents[0] ? 16.0f : -16.0f;
        const mleaf_t *leaf2 = BSP_PointLeaf(bsp->nodes, tmp);
        if (leaf2 && !(leaf2->contents[0] & CONTENTS_SOLID)) {
            cluster2 = leaf2->cluster;
        }
    }

    if (!bsp->vis || novis || cluster1 == -1) {
        for (int i = 0; i < bsp->numleafs; ++i) {
            const mleaf_t *l = &bsp->leafs[i];
            if (l->contents[0] == CONTENTS_SOLID) {
                continue;
            }
            for (int k = 0; k < l->numleaffaces; ++k) {
                ptrdiff_t fi = l->firstleafface[k] - bsp->faces;
                if (fi >= 0 && (uint32_t)fi < vk_world.face_info_count) {
                    vk_world.face_infos[fi].reflect_drawframe = mark;
                }
            }
        }
    } else {
        visrow_t vis1, vis2;
        BSP_ClusterVis(bsp, &vis1, cluster1, DVIS_PVS);
        if (cluster1 != cluster2 && cluster2 >= 0) {
            BSP_ClusterVis(bsp, &vis2, cluster2, DVIS_PVS);
            int longs = VIS_FAST_LONGS(bsp->visrowsize);
            for (int i = 0; i < longs; ++i) {
                vis1.l[i] |= vis2.l[i];
            }
        }
        for (int i = 0; i < bsp->numleafs; ++i) {
            const mleaf_t *l = &bsp->leafs[i];
            if (l->contents[0] == CONTENTS_SOLID) {
                continue;
            }
            int c = l->cluster;
            if (c < 0 || !Q_IsBitSet(vis1.b, c)) {
                continue;
            }
            for (int k = 0; k < l->numleaffaces; ++k) {
                ptrdiff_t fi = l->firstleafface[k] - bsp->faces;
                if (fi >= 0 && (uint32_t)fi < vk_world.face_info_count) {
                    vk_world.face_infos[fi].reflect_drawframe = mark;
                }
            }
        }
    }

    int32_t sky_head = -1;
    int32_t sky_tail = -1;
    for (uint32_t fi = 0; fi < vk_world.face_info_count; ++fi) {
        if (vk_world.face_infos[fi].reflect_drawframe != mark) {
            continue;
        }
        vk_world_face_info_t *info = &vk_world.face_infos[fi];
        if (info->num_indices == 0) {
            continue;
        }
        if (info->flags & VK_WORLD_BATCH_SKY) {
            info->next_visible = -1;
            if (sky_head == -1) {
                sky_head = (int32_t)fi;
            } else {
                vk_world.face_infos[sky_tail].next_visible = (int32_t)fi;
            }
            sky_tail = (int32_t)fi;
            continue;
        }
        if (info->material_id == UINT32_MAX || (info->flags & VK_WORLD_BATCH_ALPHA)) {
            continue;
        }
        if (info->vertex_flags & VK_WORLD_VERTEX_REFLECT) {
            continue;
        }
        vk_world_material_t *mat = &vk_world.materials[info->material_id];
        info->next_visible = -1;
        if (mat->unlit_head == -1) {
            mat->unlit_head = (int32_t)fi;
        } else {
            vk_world.face_infos[mat->unlit_tail].next_visible = (int32_t)fi;
        }
        mat->unlit_tail = (int32_t)fi;
    }

    uint32_t *dst = frame->reflect_index_mapped;
    const uint32_t cap = frame->reflect_index_capacity;
    uint32_t idx_out = 0;
    for (uint32_t m = 0; m < vk_world.material_count; ++m) {
        vk_world_material_t *mat = &vk_world.materials[m];
        if (mat->unlit_head == -1) {
            continue;
        }
        uint32_t start = idx_out;
        idx_out = VK_World_EmitFaceListIndices(mat->unlit_head, dst, idx_out, cap);
        uint32_t count = idx_out - start;
        mat->unlit_head = -1;
        mat->unlit_tail = -1;
        if (count > 0 && vk_world.reflect_runs &&
            vk_world.reflect_run_count < vk_world.reflect_run_capacity) {
            vk_world.reflect_runs[vk_world.reflect_run_count++] = (vk_world_draw_run_t){
                .first_index = start,
                .index_count = count,
                .descriptor_set = mat->descriptor_set,
                .flags = mat->flags,
                .vertex_flags = mat->vertex_flags,
                .has_dlights = true,
            };
        }
    }
    if (sky_head != -1) {
        uint32_t sky_start = idx_out;
        idx_out = VK_World_EmitFaceListIndices(sky_head, dst, idx_out, cap);
        vk_world.reflect_sky_first_index = sky_start;
        vk_world.reflect_sky_index_count = idx_out - sky_start;
    }
    return vk_world.reflect_run_count > 0 || vk_world.reflect_sky_index_count > 0;
}

void VK_World_RenderFrame(const refdef_t *fd) {
  VK_World_ClearFrame();

  if (!vk_world.initialized || !fd) {
    return;
  }

  vk_world.current_fd = fd;

  if (!vk_world.bsp || !vk_world.vertex_count) {
    return;
  }

  if (fd->rdflags & RDF_NOWORLDMODEL) {
    return;
  }

  if (!VK_World_UpdateAnimationFrame(fd)) {
    return;
  }

  if (!VK_World_UpdateSkyGeometry()) {
    return;
  }

  if (!VK_World_BuildVisibleLists(fd)) {
    return;
  }

  if (!VK_World_UpdateLightmapStyles(fd)) {
    return;
  }

  if (vk_r_lightmap && vk_r_lightmap->integer && !VK_World_Fullbright()) {
    VK_World_EnsureLightmapDebugPipelines();
  }

  VK_World_ComputeFramePush(fd, &vk_world.frame_push);
  /* REND-06: Prepare single-bounce planar reflection & push caustics/reflect FX params. */
  vk_world.reflect_active = false;
  float reflect_strength = 0.0f;
  float reflect_plane_z = 0.0f;
  float reflect_vp_mat[16];
  memset(reflect_vp_mat, 0, sizeof(reflect_vp_mat));
  const bool rt_active_plan = VK_RT_WillBeActive();
  const bool want_water_reflect = !rt_active_plan && R_Liquids_WantsPlanarReflection();
  const bool want_portals_global = !rt_active_plan && R_Portals_IsEnabled() && vk_world.has_portal_faces;
  vk_world.reflect_camera_valid = false;
  vk_world.reflect_flip_cull = true;
  if (!rt_active_plan &&
      (want_water_reflect || vk_world.has_reflect_faces || want_portals_global) &&
      vk_world.reflect_candidate_count > 0 && vk_world.reflect_candidates &&
      vk_world.bsp && vk_world.bsp->faces && vk_world.bsp->edges && vk_world.bsp->vertices &&
      vk_world.ctx && vk_world.ctx->scene_extent.width > 0 && vk_world.ctx->scene_extent.height > 0) {
    vec3_t best_n = { 0.0f, 0.0f, 1.0f };
    float best_d = 0.0f;
    bool best_mirror = false;
    bool found = false;
    float best_dist2 = 2048.0f * 2048.0f;
    int best_face_idx = -1;
    const bsp_t *bsp = vk_world.bsp;
    const bool want_portals = want_portals_global;
    const bool has_map_cams = R_Portals_GetMapCameraCount() > 0u;
    vec3_t view_fwd;
    AngleVectors(fd->viewangles, view_fwd, NULL, NULL);
    visrow_t pvs_buf;
    const byte *pvs = NULL;
    if (bsp->nodes && bsp->vis) {
      const mleaf_t *cam_leaf = BSP_PointLeaf(bsp->nodes, fd->vieworg);
      if (cam_leaf && cam_leaf->cluster >= 0) {
        BSP_ClusterVis(bsp, &pvs_buf, cam_leaf->cluster, DVIS_PVS);
        pvs = pvs_buf.b;
      }
    }
    r_portal_desc_t pdesc = { 0 };
    for (uint32_t ci = 0; ci < vk_world.reflect_candidate_count; ++ci) {
      const vk_world_reflect_cand_t cand = vk_world.reflect_candidates[ci];
      const bool is_mirror = (cand.kind_mask & VK_REFLECT_CAND_MIRROR) != 0;
      const bool is_portal = want_portals && (cand.kind_mask & VK_REFLECT_CAND_PORTAL) != 0;
      const bool is_camera = want_portals && has_map_cams &&
          (cand.kind_mask & VK_REFLECT_CAND_CAMERA) != 0;
      const bool is_water = want_water_reflect && (cand.kind_mask & VK_REFLECT_CAND_WATER) != 0;
      if (!is_mirror && !is_portal && !is_camera && !is_water)
        continue;
      const int i = cand.face_index;
      if (i < 0 || i >= bsp->numfaces)
        continue;
      const mface_t *face = &bsp->faces[i];
      if (!face->plane || !face->texinfo || face->numsurfedges < 3)
        continue;
      const char *cam_tgt = NULL;
      if (is_portal || is_camera) {
        const kmq2_skin_script_t *fsc = face->texinfo->kmq2_script
            ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
        const char *tname = face->texinfo->name;
        const r_material_t *fmat = tname[0] ? R_Material_FindByName(tname, IT_WALL) : NULL;
        cam_tgt = (fsc && fsc->camera_target[0]) ? fsc->camera_target
            : ((fmat && fmat->camera_target[0]) ? fmat->camera_target : NULL);
      }
      vec3_t fn;
      float fd_dist;
      if (face->drawflags & DSURF_PLANEBACK) {
        VectorNegate(face->plane->normal, fn);
        fd_dist = -face->plane->dist;
      } else {
        VectorCopy(face->plane->normal, fn);
        fd_dist = face->plane->dist;
      }
      if (is_water && !is_mirror && !is_portal && !is_camera && fn[2] < 0.85f)
        continue;
      if (DotProduct(fd->vieworg, fn) - fd_dist <= 1.0f)
        continue;
      vec3_t center = { 0.0f, 0.0f, 0.0f };
      int vcnt = 0;
      bool any_in_front = false;
      for (int k = 0; k < face->numsurfedges; ++k) {
        const msurfedge_t *se = &face->firstsurfedge[k];
        if ((int)se->edge < bsp->numedges) {
          uint32_t vidx = bsp->edges[se->edge].v[se->vert];
          if ((int)vidx < bsp->numvertices) {
            const float *vp = bsp->vertices[vidx].point;
            VectorAdd(center, vp, center);
            vcnt++;
            vec3_t to_v;
            VectorSubtract(vp, fd->vieworg, to_v);
            if (DotProduct(to_v, view_fwd) > 0.0f)
              any_in_front = true;
          }
        }
      }
      if (vcnt == 0 || !any_in_front)
        continue;
      VectorScale(center, 1.0f / (float)vcnt, center);
      if (pvs && bsp->nodes) {
        vec3_t probe;
        VectorMA(center, 2.0f, fn, probe);
        const mleaf_t *fleaf = BSP_PointLeaf(bsp->nodes, probe);
        if (fleaf && fleaf->cluster >= 0 && !Q_IsBitSet(pvs, fleaf->cluster))
          continue;
      }
      const bool is_special = is_mirror || is_portal || is_camera;
      const float d2 = DistanceSquared(center, fd->vieworg);
      if (d2 > 2048.0f * 2048.0f)
        continue;
      if (!found || (is_special && !best_mirror) ||
          (is_special == best_mirror && d2 < best_dist2)) {
        VectorCopy(fn, best_n);
        best_d = fd_dist;
        best_mirror = is_special;
        best_dist2 = d2;
        best_face_idx = i;
        found = true;
        memset(&pdesc, 0, sizeof(pdesc));
        pdesc.active = true;
        pdesc.surface_key = (uint32_t)(i + 1);
        VectorCopy(center, pdesc.src_origin);
        VectorCopy(fn, pdesc.src_normal);
        pdesc.src_dist = fd_dist;
        if (is_camera || is_portal) {
          vec3_t dst_o, dst_a;
          float dst_fov = 75.0f;
          bool dst_is_portal = false;
          bool found_cam = cam_tgt
              ? R_Portals_FindCameraTargetEx(cam_tgt, dst_o, dst_a, &dst_fov, &dst_is_portal)
              : R_Portals_FindDefaultCameraTarget(dst_o, dst_a, &dst_fov, &dst_is_portal);
          if (found_cam) {
            if (is_portal && dst_is_portal) {
              pdesc.kind = R_PORTAL_KIND_PORTAL;
              VectorCopy(dst_o, pdesc.dst_origin);
              VectorCopy(dst_a, pdesc.dst_angles);
              vec3_t fwd;
              AngleVectors(dst_a, fwd, NULL, NULL);
              VectorCopy(fwd, pdesc.dst_normal);
              pdesc.dst_dist = DotProduct(fwd, dst_o);
            } else {
              pdesc.kind = R_PORTAL_KIND_CAMERA;
              VectorCopy(dst_o, pdesc.dst_origin);
              VectorCopy(dst_a, pdesc.dst_angles);
              pdesc.fov_x = dst_fov;
              pdesc.fov_y = dst_fov * 0.75f;
            }
          } else {
            pdesc.kind = R_PORTAL_KIND_MIRROR;
          }
        } else {
          pdesc.kind = R_PORTAL_KIND_MIRROR;
        }
      }
    }
    r_portal_stats_t vk_pstats = { 0 };
    if (found) {
      r_portal_params_t pparams;
      R_Portals_GetParams(&pparams);
      const float rscale = (pdesc.kind == R_PORTAL_KIND_PORTAL || pdesc.kind == R_PORTAL_KIND_CAMERA)
          ? pparams.res_scale
          : R_PlanarReflect_ClampScale(R_Liquids_GetPlanarReflectionScale());
      vk_world.reflect_extent.width = max(16u, (uint32_t)((float)vk_world.ctx->scene_extent.width * rscale + 0.5f));
      vk_world.reflect_extent.height = max(16u, (uint32_t)((float)vk_world.ctx->scene_extent.height * rscale + 0.5f));

      float znear = VK_GetZNear();
      float zfar = 8192.0f;
      if (bsp->numnodes > 0) {
        vec3_t extents;
        VectorSubtract(bsp->nodes[0].maxs, bsp->nodes[0].mins, extents);
        zfar = max(2048.0f, VectorLength(extents) * 4.0f);
      }

      r_portal_subview_t subview;
      const bool use_portal_subview =
          pparams.enabled &&
          (pdesc.kind == R_PORTAL_KIND_PORTAL || pdesc.kind == R_PORTAL_KIND_CAMERA) &&
          R_Portals_BuildSubview(&pdesc, fd->vieworg, fd->viewangles,
                                 fd->fov_x, fd->fov_y,
                                 vk_world.ctx->scene_extent.width,
                                 vk_world.ctx->scene_extent.height,
                                 rscale, 0u, &subview);
      float saved_jx = 0.0f, saved_jy = 0.0f;
      R_TAA_GetActiveJitter(&saved_jx, &saved_jy);
      R_TAA_SetActiveJitter(0.0f, 0.0f);
      if (use_portal_subview) {
        vk_world.reflect_flip_cull = subview.flip_cull;
        refdef_t sub_fd = *fd;
        VectorCopy(subview.vieworg, sub_fd.vieworg);
        VectorCopy(subview.viewangles, sub_fd.viewangles);
        sub_fd.fov_x = subview.fov_x;
        sub_fd.fov_y = subview.fov_y;
        VectorCopy(subview.vieworg, vk_world.reflect_cam_org);
        VectorCopy(subview.viewangles, vk_world.reflect_cam_angles);
        vk_world.reflect_cam_fov_x = subview.fov_x;
        vk_world.reflect_cam_fov_y = subview.fov_y;
        vk_world.reflect_camera_valid = true;
        renderer_view_push_t sub_vp;
        R_BuildViewPush(&sub_fd, znear, zfar, &sub_vp);
        float proj_oblique[16];
        memcpy(proj_oblique, sub_vp.proj, sizeof(proj_oblique));
        if (subview.use_oblique_clip) {
          vec3_t sub_axis[3], cam_right;
          AnglesToAxis(subview.viewangles, sub_axis);
          VectorNegate(sub_axis[1], cam_right);
          vec4_t clip_plane_cam;
          R_Portals_WorldPlaneToCameraSpace(subview.clip_plane_normal, subview.clip_plane_dist,
                                            subview.vieworg, cam_right, sub_axis[2], sub_axis[0],
                                            clip_plane_cam);
          /* vk_world.vert maps GL [-1, 1] clip.z to Vulkan [0, 1] via (z + w) * 0.5 */
          R_PlanarReflect_ObliqueProjectionGL(proj_oblique, clip_plane_cam);
        }
        for (int col = 0; col < 4; ++col) {
          for (int row = 0; row < 4; ++row) {
            reflect_vp_mat[col * 4 + row] =
                proj_oblique[0 * 4 + row] * sub_vp.view[col * 4 + 0] +
                proj_oblique[1 * 4 + row] * sub_vp.view[col * 4 + 1] +
                proj_oblique[2 * 4 + row] * sub_vp.view[col * 4 + 2] +
                proj_oblique[3 * 4 + row] * sub_vp.view[col * 4 + 3];
          }
        }
      } else {
        vk_world.reflect_flip_cull = true;
        renderer_view_push_t orig_vp;
        R_BuildViewPush(fd, znear, zfar, &orig_vp);
        vec3_t orig_axis[3], m_org, m_fwd;
        AnglesToAxis(fd->viewangles, orig_axis);
        R_PlanarReflect_MirrorPoint(fd->vieworg, best_n, best_d, m_org);
        R_PlanarReflect_MirrorDirection(orig_axis[0], best_n, m_fwd);
        VectorCopy(m_org, vk_world.reflect_cam_org);
        vectoangles2(m_fwd, vk_world.reflect_cam_angles);
        vk_world.reflect_cam_fov_x = fd->fov_x;
        vk_world.reflect_cam_fov_y = fd->fov_y;
        vk_world.reflect_camera_valid = true;

        float refl_mat[16], view_reflected[16], proj_oblique[16];
        R_PlanarReflect_BuildMatrix(best_n, best_d, refl_mat);
        for (int col = 0; col < 4; ++col) {
          for (int row = 0; row < 4; ++row) {
            view_reflected[col * 4 + row] =
                orig_vp.view[0 * 4 + row] * refl_mat[col * 4 + 0] +
                orig_vp.view[1 * 4 + row] * refl_mat[col * 4 + 1] +
                orig_vp.view[2 * 4 + row] * refl_mat[col * 4 + 2] +
                orig_vp.view[3 * 4 + row] * refl_mat[col * 4 + 3];
          }
        }
        memcpy(proj_oblique, orig_vp.proj, sizeof(proj_oblique));
        vec3_t p_on_plane;
        VectorScale(best_n, best_d, p_on_plane);
        vec3_t cam_n, cam_p;
        cam_n[0] = view_reflected[0] * best_n[0] + view_reflected[4] * best_n[1] + view_reflected[8] * best_n[2];
        cam_n[1] = view_reflected[1] * best_n[0] + view_reflected[5] * best_n[1] + view_reflected[9] * best_n[2];
        cam_n[2] = view_reflected[2] * best_n[0] + view_reflected[6] * best_n[1] + view_reflected[10] * best_n[2];
        cam_p[0] = view_reflected[0] * p_on_plane[0] + view_reflected[4] * p_on_plane[1] + view_reflected[8] * p_on_plane[2] + view_reflected[12];
        cam_p[1] = view_reflected[1] * p_on_plane[0] + view_reflected[5] * p_on_plane[1] + view_reflected[9] * p_on_plane[2] + view_reflected[13];
        cam_p[2] = view_reflected[2] * p_on_plane[0] + view_reflected[6] * p_on_plane[1] + view_reflected[10] * p_on_plane[2] + view_reflected[14];
        vec4_t clip_plane_cam = { cam_n[0], cam_n[1], cam_n[2], -DotProduct(cam_n, cam_p) };
        if (clip_plane_cam[3] > 0.0f) {
          clip_plane_cam[0] = -clip_plane_cam[0];
          clip_plane_cam[1] = -clip_plane_cam[1];
          clip_plane_cam[2] = -clip_plane_cam[2];
          clip_plane_cam[3] = -clip_plane_cam[3];
        }
        /* vk_world.vert maps GL [-1, 1] clip.z to Vulkan [0, 1] via (z + w) * 0.5 */
        R_PlanarReflect_ObliqueProjectionGL(proj_oblique, clip_plane_cam);

        for (int col = 0; col < 4; ++col) {
          for (int row = 0; row < 4; ++row) {
            reflect_vp_mat[col * 4 + row] =
                proj_oblique[0 * 4 + row] * view_reflected[col * 4 + 0] +
                proj_oblique[1 * 4 + row] * view_reflected[col * 4 + 1] +
                proj_oblique[2 * 4 + row] * view_reflected[col * 4 + 2] +
                proj_oblique[3 * 4 + row] * view_reflected[col * 4 + 3];
          }
        }
      }
      R_TAA_SetActiveJitter(saved_jx, saved_jy);
      memcpy(vk_world.reflect_push.view_proj, reflect_vp_mat, sizeof(vk_world.reflect_push.view_proj));
      if (use_portal_subview && pdesc.kind == R_PORTAL_KIND_PORTAL) {
        /* Linked walk-through portal: source face projects with main camera VP
         * because subview_vp * T_src_to_dst * p_src == main_vp * p_src. */
        memcpy(reflect_vp_mat, vk_world.frame_push.view_proj, sizeof(reflect_vp_mat));
      } else if (use_portal_subview && pdesc.kind == R_PORTAL_KIND_CAMERA &&
          best_face_idx >= 0 && best_face_idx < bsp->numfaces) {
        if (vk_world.monitor_proj_valid &&
            vk_world.monitor_proj_bsp == bsp &&
            vk_world.monitor_proj_face == best_face_idx &&
            VectorCompare(vk_world.monitor_proj_src_origin, pdesc.src_origin) &&
            VectorCompare(vk_world.monitor_proj_normal, best_n) &&
            vk_world.monitor_proj_dist == best_d) {
          memcpy(reflect_vp_mat, vk_world.monitor_proj_mat, sizeof(reflect_vp_mat));
        } else {
          const mface_t *mface = &bsp->faces[best_face_idx];
          const char *mtex = (mface->texinfo && mface->texinfo->name[0]) ? mface->texinfo->name : NULL;
          vec3_t pts[256];
          int npts = 0;
          for (int k = 0; k < mface->numsurfedges && npts < 256; ++k) {
            const msurfedge_t *se = &mface->firstsurfedge[k];
            if ((int)se->edge < bsp->numedges) {
              uint32_t vidx = bsp->edges[se->edge].v[se->vert];
              if ((int)vidx < bsp->numvertices) {
                VectorCopy(bsp->vertices[vidx].point, pts[npts]);
                npts++;
              }
            }
          }
          /* Merge coplanar BSP-split sibling faces of the same monitor panel */
          if (mtex && npts > 0) {
            for (int fi = 0; fi < bsp->numfaces && npts < 256; ++fi) {
              if (fi == best_face_idx)
                continue;
              const mface_t *sf = &bsp->faces[fi];
              if (!sf->plane || !sf->texinfo || sf->numsurfedges < 3 ||
                  Q_stricmp(sf->texinfo->name, mtex) != 0)
                continue;
              vec3_t sfn;
              float sfd;
              if (sf->drawflags & DSURF_PLANEBACK) {
                VectorNegate(sf->plane->normal, sfn);
                sfd = -sf->plane->dist;
              } else {
                VectorCopy(sf->plane->normal, sfn);
                sfd = sf->plane->dist;
              }
              if (DotProduct(sfn, best_n) < 0.99f || fabsf(sfd - best_d) > 1.0f)
                continue;
              vec3_t sc = { 0.0f, 0.0f, 0.0f };
              int sv = 0;
              for (int k = 0; k < sf->numsurfedges; ++k) {
                const msurfedge_t *se = &sf->firstsurfedge[k];
                if ((int)se->edge < bsp->numedges) {
                  uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                  if ((int)vidx < bsp->numvertices) {
                    VectorAdd(sc, bsp->vertices[vidx].point, sc);
                    sv++;
                  }
                }
              }
              if (sv == 0)
                continue;
              VectorScale(sc, 1.0f / (float)sv, sc);
              if (DistanceSquared(sc, pdesc.src_origin) > 192.0f * 192.0f)
                continue;
              for (int k = 0; k < sf->numsurfedges && npts < 256; ++k) {
                const msurfedge_t *se = &sf->firstsurfedge[k];
                if ((int)se->edge < bsp->numedges) {
                  uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                  if ((int)vidx < bsp->numvertices) {
                    VectorCopy(bsp->vertices[vidx].point, pts[npts]);
                    npts++;
                  }
                }
              }
            }
          }
          R_Portals_BuildMonitorProjection(pts, npts, best_n, reflect_vp_mat);
          vk_world.monitor_proj_valid = true;
          vk_world.monitor_proj_bsp = bsp;
          vk_world.monitor_proj_face = best_face_idx;
          VectorCopy(pdesc.src_origin, vk_world.monitor_proj_src_origin);
          VectorCopy(best_n, vk_world.monitor_proj_normal);
          vk_world.monitor_proj_dist = best_d;
          memcpy(vk_world.monitor_proj_mat, reflect_vp_mat, sizeof(vk_world.monitor_proj_mat));
        }
      }
      vk_world.reflect_is_mirror = best_mirror;
      vk_world.reflect_active = true;
      if (use_portal_subview) {
        VectorCopy(subview.vieworg, vk_world.reflect_vieworg);
      } else {
        R_PlanarReflect_MirrorPoint(fd->vieworg, best_n, best_d, vk_world.reflect_vieworg);
      }
      vec3_t pvs_root;
      if (use_portal_subview && pdesc.kind == R_PORTAL_KIND_PORTAL) {
        VectorMA(pdesc.dst_origin, 2.0f, pdesc.dst_normal, pvs_root);
      } else if (use_portal_subview) {
        VectorCopy(subview.vieworg, pvs_root);
      } else {
        VectorCopy(fd->vieworg, pvs_root);
      }
      VK_World_BuildReflectionLists(pvs_root);
      const bool is_portal_or_cam = use_portal_subview &&
          (pdesc.kind == R_PORTAL_KIND_PORTAL || pdesc.kind == R_PORTAL_KIND_CAMERA);
      reflect_strength = is_portal_or_cam ? -1.0f : (best_mirror ? -0.88f : 1.0f);
      if (!best_mirror && !is_portal_or_cam) {
        reflect_plane_z = best_d;
      }
      if (pparams.enabled) {
        if (!vk_world.portal_lru_init) {
          R_Portals_LruInit(&vk_world.portal_lru, pparams.max_subviews);
          vk_world.portal_lru_init = true;
        } else {
          R_Portals_LruSetCapacity(&vk_world.portal_lru, pparams.max_subviews);
        }
        bool lru_reused = false;
        R_Portals_LruAcquire(&vk_world.portal_lru, pdesc.surface_key,
                             vk_world.reflect_extent.width,
                             vk_world.reflect_extent.height,
                             ++vk_world.portal_lru_frame, &lru_reused);
        vk_pstats.active = true;
        vk_pstats.subviews_rendered = 1u;
        vk_pstats.lru_slots_allocated = 1u;
        vk_pstats.vram_bytes = (uint64_t)vk_world.reflect_extent.width *
                               (uint64_t)vk_world.reflect_extent.height * 8ULL;
      }
    }
    R_Portals_SetRuntimeStats(&vk_pstats);
  }
  const float caustics_str = R_Liquids_WantsForwardCaustics() ? 1.0f : 0.0f;
  bool cam_in_liquid = (fd->rdflags & RDF_UNDERWATER) != 0;
  if (!cam_in_liquid && vk_world.bsp && vk_world.bsp->nodes) {
    const mleaf_t *leaf = BSP_PointLeaf(vk_world.bsp->nodes, fd->vieworg);
    if (leaf && (leaf->contents[0] & MASK_WATER))
      cam_in_liquid = true;
  }
  VK_Shadow_SetFxParams(caustics_str, fd->time,
                        cam_in_liquid ? 1.0f : 0.0f,
                        reflect_strength, reflect_vp_mat);
  {
    if (!vk_world.cv_cel_steps) {
      vk_world.cv_cel_steps = Cvar_FindVar("r_celShadingSteps");
    }
    if (!vk_world.cv_depth_fade) {
      vk_world.cv_depth_fade = Cvar_FindVar("r_depthFade");
    }
    if (!vk_world.cv_depth_fade_scale) {
      vk_world.cv_depth_fade_scale = Cvar_FindVar("r_depthFadeScale");
    }
    const cvar_t *cv_cel = vk_world.cv_cel_steps;
    const cvar_t *cv_df  = vk_world.cv_depth_fade;
    const cvar_t *cv_dfs = vk_world.cv_depth_fade_scale;
    const bool liq_on = R_Liquids_GetQuality() > 0;
    const float cel_steps = (cv_cel && cv_cel->integer >= 2)
        ? (float)Q_clip(cv_cel->integer, 2, 8) : 0.0f;
    const float df_inv = (cv_df && cv_df->integer > 0)
        ? (1.0f / max(cv_dfs ? cv_dfs->value : 18.0f, 1.0f)) : 0.0f;
    VK_Shadow_SetPresentationParams(VK_IsLinearPipeline(),
                                    vk_world.lightmap_is_hdr,
                                    cel_steps, liq_on, df_inv,
                                    VK_GetZNear(), NULL);
    {
      const vk_frame_context_t *vk_frame =
          (vk_world.ctx && vk_world.ctx->frame_count)
              ? &vk_world.ctx->frames[vk_world.ctx->current_frame]
              : NULL;
      const int target_w = vk_world.ctx ? (int)vk_world.ctx->scene_extent.width : 0;
      const int target_h = vk_world.ctx ? (int)vk_world.ctx->scene_extent.height : 0;
      const float legacy_refract = vk_warp_refraction ? vk_warp_refraction->value : 0.1f;
      const bool refract_ready = vk_world.frame_has_trans_warp &&
          !(vk_shaders && vk_shaders->integer == 0) &&
          R_Liquids_RefractionActive(legacy_refract) &&
          vk_frame &&
          ((vk_frame->liquid_scene_image && vk_frame->liquid_scene_descriptor_set) ||
           (vk_frame->linear_scene_copy_image && vk_frame->linear_scene_copy_descriptor_set));
      const bool depth_ok = refract_ready && vk_frame->liquid_depth_view &&
          vk_world.ctx && vk_world.ctx->depth_transfer_src_supported;
      float zfar_liq = 8192.0f;
      if (vk_world.bsp && vk_world.bsp->numnodes > 0) {
        vec3_t zext;
        VectorSubtract(vk_world.bsp->nodes[0].maxs, vk_world.bsp->nodes[0].mins, zext);
        zfar_liq = max(2048.0f, VectorLength(zext) * 4.0f);
      }
      const float znear_liq = VK_GetZNear();
      r_liquid_uniforms_t liq_u;
      R_Liquids_PackUniforms(legacy_refract,
                             fd, 1.0f, target_w, target_h,
                             0, 0, target_w, target_h, false,
                             depth_ok, znear_liq, zfar_liq, &liq_u);
      /* Non-linear swapchain scene copy extracts only the active 4:3 crop rect
       * into liquid_scene_image; pass crop origin so gl_FragCoord.xy aligns. */
      float liq_crop_x = 0.0f;
      float liq_crop_y = 0.0f;
      if (!VK_IsLinearPipeline() && R_CropActive() && vk_world.ctx) {
        const int32_t max_cx = max(0, (int32_t)vk_world.ctx->swapchain.extent.width - target_w);
        const int32_t max_cy = max(0, (int32_t)vk_world.ctx->swapchain.extent.height - target_h);
        liq_crop_x = (float)max(0, min(r_config.crop_x, max_cx));
        liq_crop_y = (float)max(0, min(r_config.crop_y, max_cy));
      }
      VK_Shadow_SetLiquidParams(&liq_u, vk_world.frame_push.view_proj,
                                reflect_plane_z, liq_crop_x, liq_crop_y);

      R_Liquids_EnsureCameraUnderwaterVolume(vk_world.bsp, fd->vieworg, cam_in_liquid);
      int vol_count = 0;
      const r_liquid_volume_t *vols = R_Liquids_GetVisibleVolumes(&vol_count);
      vk_world.frame_caustic_volume_count = vol_count;
      float inv_vp[16];
      if (!R_Liquids_InvertMat4(vk_world.frame_push.view_proj, inv_vp)) {
        memset(inv_vp, 0, sizeof(inv_vp));
      }
      VK_Shadow_SetDeferredCausticVolumes(
          vols, vol_count, inv_vp, znear_liq, zfar_liq,
          R_Liquids_WantsDeferredCaustics() ? 1.0f : 0.0f);
      if (R_Liquids_WantsLavaHeatHaze() && R_Liquids_HasVisibleLava() &&
          R_Liquids_UpdateLavaHeatHaze(vk_world.bsp, fd->vieworg)) {
        vec4_t haze_grid, haze_params;
        int haze_dim = 0;
        const byte *haze_rgba = R_Liquids_GetLavaHeatHazeData(
            &haze_dim, NULL, haze_grid, haze_params);
        if (haze_rgba && haze_dim > 0 && haze_params[3] > 0.001f) {
          VK_Shadow_SetLavaHeatHazeParams(haze_grid, haze_params, inv_vp);
          vk_world.frame_has_lava_haze = true;
        } else {
          VK_Shadow_SetLavaHeatHazeParams(NULL, NULL, NULL);
        }
      } else {
        VK_Shadow_SetLavaHeatHazeParams(NULL, NULL, NULL);
      }
    }
  }
  if (vk_world.mdi.use_this_frame && vk_world.mdi.frame_use_gpu_cull &&
      vk_world.mdi.frame_face_count > 0 && vk_world.ctx) {
    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    r_gpu_cull_uniform_t *u = (r_gpu_cull_uniform_t *)vk_world.mdi.frames[slot].uniform_mapped;
    if (u) {
      r_gpu_cull_uniform_t local_u;
      memset(&local_u, 0, sizeof(local_u));
      R_GpuCull_ExtractFrustumPlanes(vk_world.frame_push.view_proj, local_u.frustum_planes);
      memcpy(local_u.view_proj, vk_world.frame_push.view_proj, sizeof(local_u.view_proj));
      VectorCopy(fd->vieworg, local_u.view_origin);
      local_u.view_origin[3] = (float)(vk_r_gpu_cull ? Q_clip(vk_r_gpu_cull->integer, 0, 2) : 1);
      local_u.surface_count = vk_world.mdi.num_surfs;
      local_u.hiz_width = vk_world.ctx->scene_extent.width;
      local_u.hiz_height = vk_world.ctx->scene_extent.height;
      local_u.hiz_mip_count = vk_world.mdi.frame_use_indirect_count ? 0x80000000u : 0u;
      memcpy(u, &local_u, sizeof(local_u));
    }
  }
  vk_world.frame_active = true;
}

bool VK_World_CanPrepAsync(void)
{
    if (!vk_world.initialized || !vk_world.bsp || !vk_world.vertex_count) {
        return false;
    }
    if (R_TAA_IsEnabled()) {
        return false;
    }
    if (vk_world.sky_enabled &&
        (vk_world.sky_geometry_dirty || !vk_world.sky_vertex_buffer ||
         vk_world.sky_vertex_count != VK_WORLD_SKY_TOTAL_VERTS)) {
        return false;
    }
    /* When CPU lightmap fallback (r_gpu_lightstyles 0) is active, lightmap
     * updates submit through VK_UI staging; keep those frames on main thread. */
    if (vk_world.lightmap_handle && vk_world.face_lms) {
        if (!vk_r_gpu_lightstyles || !vk_r_gpu_lightstyles->integer ||
            !vk_world.gpu_lm.map_ready || !vk_world.gpu_lm.pipelines_ready) {
            return false;
        }
    }
    return true;
}

void VK_World_EnsureMdiDescriptors(void)
{
    if (!vk_world.initialized || !vk_world.mdi.map_ready) {
        return;
    }
    if (vk_world.mdi.sampler_gen != VK_UI_GetSamplerGeneration()) {
        (void)VK_World_RefreshMdiBindlessSet();
    }
}

void VK_World_RecordCullCompute(VkCommandBuffer cmd)
{
    if (!cmd || !vk_world.initialized || !vk_world.ctx || !vk_world.frame_active ||
        !vk_world.mdi.use_this_frame || !vk_world.mdi.frame_use_gpu_cull ||
        !vk_world.mdi.frame_face_count || !vk_world.mdi.cull_pipeline) {
        return;
    }
    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    vkCmdFillBuffer(cmd, vk_world.mdi.frames[slot].count_buffer, 0, 16u, 0u);
    VkBufferMemoryBarrier fill_barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = vk_world.mdi.frames[slot].count_buffer,
        .offset = 0,
        .size = 16u,
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, NULL, 1, &fill_barrier, 0, NULL);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_world.mdi.cull_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk_world.mdi.cull_pipe_layout, 0, 1,
                            &vk_world.mdi.frames[slot].cull_desc_set, 0, NULL);
    vkCmdDispatch(cmd, (vk_world.mdi.num_surfs + 63u) / 64u, 1u, 1u);

    VkBuffer active_cmd_buf = vk_world.mdi.frames[slot].gpu_cmd_buffer
        ? vk_world.mdi.frames[slot].gpu_cmd_buffer
        : vk_world.mdi.frames[slot].cmd_buffer;
    VkBufferMemoryBarrier barriers[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = active_cmd_buf,
            .offset = 0,
            .size = vk_world.mdi.frames[slot].cmd_bytes,
        },
        {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = vk_world.mdi.frames[slot].count_buffer,
            .offset = 0,
            .size = 16u,
        },
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                         0, 0, NULL, q_countof(barriers), barriers, 0, NULL);
}

void VK_World_RecordLightmapCompute(VkCommandBuffer cmd)
{
    if (!cmd || !vk_world.initialized || !vk_world.ctx ||
        !vk_world.gpu_lm.map_ready || !vk_world.gpu_lm.pipelines_ready ||
        !vk_world.lightmap_handle) {
        return;
    }
    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    const uint32_t num_tiles = vk_world.gpu_lm.frames[slot].pending_tiles;
    if (!num_tiles) {
        return;
    }
    vk_world.gpu_lm.frames[slot].pending_tiles = 0;

    VkImage lm_image = VK_UI_GetImage(vk_world.lightmap_handle);
    if (!lm_image) {
        return;
    }

    VkPipeline pipe = vk_world.lightmap_is_hdr ? vk_world.gpu_lm.pipe_hdr
                                               : vk_world.gpu_lm.pipe_ldr;
    if (!pipe) {
        return;
    }

    VkImageMemoryBarrier to_general = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = lm_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_general);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk_world.gpu_lm.pipe_layout, 0, 1,
                            &vk_world.gpu_lm.frames[slot].desc_set, 0, NULL);
    vkCmdDispatch(cmd, num_tiles, 1, 1);

    VkImageMemoryBarrier to_shader = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = lm_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_shader);
}

static bool VK_World_CanRecord(const VkExtent2D *extent)
{
    vk_world_frame_buffer_t *frame_buffer = VK_World_CurrentFrameBuffer();
    return vk_world.initialized && vk_world.swapchain_ready &&
        vk_world.pipeline_opaque && vk_world.pipeline_alpha &&
        vk_world.pipeline_sky_array && vk_world.pipeline_sky_portal &&
        vk_world.frame_active && vk_world.vertex_count && vk_world.material_count &&
        vk_world.vertex_buffer && frame_buffer && frame_buffer->vertex_buffer &&
        frame_buffer->index_buffer &&
        vk_world.lightmap_descriptor_set && extent;
}

static bool VK_World_BindFrame(VkCommandBuffer cmd, const VkExtent2D *extent,
                               VkDescriptorSet scene_descriptor_set,
                               VkBuffer world_buffers[2])
{
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    VkDescriptorSet fallback_scene_set = vk_world.sky_lightmap_white_set
        ? vk_world.sky_lightmap_white_set : vk_world.lightmap_descriptor_set;
    if (!shadow_set || !fallback_scene_set) {
        return false;
    }
    if (!scene_descriptor_set) {
        scene_descriptor_set = fallback_scene_set;
    }

    VkViewport viewport = {
        .x = 0.0f,
        .y = (float)extent->height,
        .width = (float)extent->width,
        .height = -(float)extent->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = *extent,
    };
    vk_world_frame_buffer_t *frame_buffer = VK_World_CurrentFrameBuffer();
    VkDeviceSize world_offsets[2] = { 0, 0 };
    world_buffers[0] = vk_world.vertex_buffer;
    world_buffers[1] = frame_buffer->vertex_buffer;
    vkCmdBindVertexBuffers(cmd, 0, 2, world_buffers, world_offsets);
    vkCmdBindIndexBuffer(cmd, frame_buffer->index_buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdPushConstants(cmd, vk_world.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(vk_world.frame_push), &vk_world.frame_push);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 1, 1,
                            &vk_world.lightmap_descriptor_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 2, 1, &shadow_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 3, 1,
                            &scene_descriptor_set, 0, NULL);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    return true;
}

static void VK_World_RecordScripted(VkCommandBuffer cmd, const VkExtent2D *extent,
                                    VkDescriptorSet scene_descriptor_set, bool alpha_pass);

void VK_World_RecordOpaque(VkCommandBuffer cmd, const VkExtent2D *extent,
                           VkDescriptorSet scene_descriptor_set)
{
    if (!VK_World_CanRecord(extent)) {
        return;
    }

    VK_Debug_QueueShowTrisTriangles(VK_DEBUG_SHOWTRIS_WORLD,
                                    vk_world.showtris_positions,
                                    vk_world.showtris_position_count);

    VkBuffer world_buffers[2];
    if (!VK_World_BindFrame(cmd, extent, scene_descriptor_set, world_buffers)) {
        return;
    }

    const bool sky3d_live = VK_Sky3D_UsesLiveStencilPass();
    const bool draw_sky = !sky3d_live &&
                          (!vk_drawsky || (vk_drawsky->integer != 0)) &&
                          (!vk_fastsky || (vk_fastsky->integer == 0)) &&
                          vk_world.sky_index_count > 0;
    const bool use_sky_array = vk_world.sky_array_descriptor_set != VK_NULL_HANDLE;
    const bool render_skybox_fallback = draw_sky && vk_world.sky_enabled &&
                               !use_sky_array &&
                               vk_world.sky_vertex_count > 0 &&
                               vk_world.sky_vertex_buffer;
    if (render_skybox_fallback) {
        if (!vk_world.pipeline_sky) {
            VK_World_EnsureSkyFallbackPipeline();
        }
        VkPipeline sky_pipe = VK_SelectScenePipeline(vk_world.ctx, vk_world.pipeline_sky);
        if (!sky_pipe) {
            goto skip_skybox_fallback;
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_pipe);
        VkDescriptorSet sky_lightmap_set = vk_world.sky_lightmap_white_set
            ? vk_world.sky_lightmap_white_set : vk_world.lightmap_descriptor_set;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 1, 1,
                                &sky_lightmap_set, 0, NULL);

        VkBuffer sky_buffers[2] = {
            vk_world.sky_vertex_buffer,
            VK_World_CurrentFrameBuffer()->vertex_buffer,
        };
        VkDeviceSize sky_offsets[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, sky_buffers, sky_offsets);
        for (int face = 0; face < VK_WORLD_SKY_FACE_COUNT; face++) {
            VkDescriptorSet sky_set = vk_world.sky_descriptor_sets[face];
            uint32_t face_vertex_count = vk_world.sky_face_vertex_count[face];
            if (!sky_set || !face_vertex_count) {
                continue;
            }
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.pipeline_layout, 0, 1,
                                    &sky_set, 0, NULL);
            vkCmdDraw(cmd, face_vertex_count, 1,
                      vk_world.sky_face_first_vertex[face], 0);
            VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, face_vertex_count, 0);
        }

        VkDeviceSize world_offsets[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, world_buffers, world_offsets);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 1, 1,
                                &vk_world.lightmap_descriptor_set, 0, NULL);
    }
skip_skybox_fallback:

    const bool render_sky_portals = draw_sky && vk_world.sky_enabled &&
        use_sky_array && vk_world.pipeline_sky_portal;

    const bool rt_prepass = VK_RT_IsLightingActive();

    /* PERF-09: Descriptor-indexed Bindless Multi-Draw Indirect opaque world pass */
    if (vk_world.mdi.use_this_frame && vk_world.mdi.frame_face_count > 0 &&
        vk_world.mdi.pipeline && vk_world.mdi.static_index_buffer) {
        const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
        VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
        const int shadow_spec = VK_Shadow_ActiveFilterSpec();
        const bool mdi_fast_lit_enabled =
            rt_prepass ||
            ((!vk_world_fast_lit || vk_world_fast_lit->integer) &&
             !VK_Shadow_HasActiveReceiverLighting() &&
             !VK_Shadow_HasActiveSunLighting() &&
             !R_Liquids_WantsForwardCaustics());
        const bool mdi_fast_lit_no_fog = mdi_fast_lit_enabled &&
            (!vk_world_fast_lit_no_fog || vk_world_fast_lit_no_fog->integer) &&
            !VK_Shadow_HasActiveSurfaceFog() &&
            vk_world.mdi.pipeline_fast_lit_no_fog != VK_NULL_HANDLE;
        VkPipeline mdi_pipe =
            mdi_fast_lit_no_fog
            ? vk_world.mdi.pipeline_fast_lit_no_fog
            : (mdi_fast_lit_enabled && vk_world.mdi.pipeline_fast_lit)
            ? vk_world.mdi.pipeline_fast_lit
            : (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
               vk_world.mdi.pipeline_spec[shadow_spec])
            ? vk_world.mdi.pipeline_spec[shadow_spec]
            : vk_world.mdi.pipeline;
        VkPipeline target_mdi = VK_SelectScenePipeline(vk_world.ctx, mdi_pipe);
        if (target_mdi && shadow_set) {
            VkDeviceSize voff = 0;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_mdi);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vk_world.vertex_buffer, &voff);
            vkCmdBindIndexBuffer(cmd, vk_world.mdi.static_index_buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdPushConstants(cmd, vk_world.mdi.graphics_pipe_layout,
                               VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(vk_world.frame_push), &vk_world.frame_push);
            VkDescriptorSet mdi_sets[3] = {
                vk_world.mdi.bindless_desc_set,
                vk_world.lightmap_descriptor_set,
                shadow_set,
            };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.mdi.graphics_pipe_layout,
                                    0, 3, mdi_sets, 0, NULL);
            VkBuffer indirect_buf = (vk_world.mdi.frame_use_gpu_cull &&
                                     vk_world.mdi.frames[slot].gpu_cmd_buffer)
                ? vk_world.mdi.frames[slot].gpu_cmd_buffer
                : vk_world.mdi.frames[slot].cmd_buffer;
            if (vk_world.mdi.frame_use_indirect_count) {
                vk_world.ctx->cmd_draw_indexed_indirect_count(
                    cmd, indirect_buf, 0,
                    vk_world.mdi.frames[slot].count_buffer, 0,
                    vk_world.mdi.num_surfs,
                    sizeof(VkDrawIndexedIndirectCommand));
            } else {
                const uint32_t draw_cnt = vk_world.mdi.frame_use_gpu_cull
                    ? vk_world.mdi.num_surfs : vk_world.mdi.frame_cpu_cmd_count;
                if (draw_cnt > 0) {
                    vkCmdDrawIndexedIndirect(cmd, indirect_buf,
                                             0, draw_cnt,
                                             sizeof(VkDrawIndexedIndirectCommand));
                }
            }
            VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, vk_world.mdi.frame_index_count);

            /* Rebind standard pipeline layout state for remaining runs/sky portals */
            if (vk_world.opaque_run_count > 0 || render_sky_portals) {
                VK_World_BindFrame(cmd, extent, scene_descriptor_set, world_buffers);
            }
        }
    }

    // Optional opaque depth pre-pass (r_depth_prepass 1): populate Z-buffer
    // with a vertex-only pass before lighting/shadow fragment shading.
    if (vk_r_depth_prepass && vk_r_depth_prepass->integer &&
        vk_world.opaque_run_count > 0) {
        if (!vk_world.pipeline_depth_prepass) {
            VK_World_EnsureDepthPrepassPipeline();
        }
        VkPipeline prepass_pipeline = VK_SelectScenePipeline(
            vk_world.ctx, vk_world.pipeline_depth_prepass);
        if (prepass_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              prepass_pipeline);
            for (uint32_t i = 0; i < vk_world.opaque_run_count; ++i) {
                const vk_world_draw_run_t *run = &vk_world.opaque_runs[i];
                if (!run->index_count ||
                    (run->vertex_flags & VK_WORLD_VERTEX_ALPHATEST) != 0) {
                    continue;
                }
                vkCmdDrawIndexed(cmd, run->index_count, 1, run->first_index,
                                 0, 0);
                VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, run->index_count);
            }
        }
    }

    const bool fast_lit_enabled = !vk_world_fast_lit || vk_world_fast_lit->integer;
    const bool fast_lit_no_fog_enabled = !vk_world_fast_lit_no_fog ||
        vk_world_fast_lit_no_fog->integer;
    const bool world_fullbright = VK_World_Fullbright();
    const bool caustics_active = R_Liquids_WantsForwardCaustics();

    const bool lightmap_debug = vk_r_lightmap && vk_r_lightmap->integer &&
        !world_fullbright && vk_world.pipeline_lightmap_debug_opaque;
    const bool receiver_lighting_active = VK_Shadow_HasActiveReceiverLighting();
    const bool sun_lighting_active = VK_Shadow_HasActiveSunLighting();
    const bool surface_fog_active = VK_Shadow_HasActiveSurfaceFog();
    const uint32_t fast_lit_vertex_flags = VK_WORLD_VERTEX_LIGHTMAPPED |
                                           VK_WORLD_VERTEX_INTENSITY |
                                           (caustics_active ? 0u : VK_WORLD_VERTEX_UNDERWATER);
    const uint32_t fast_lit_glowmap_vertex_flags =
        VK_WORLD_VERTEX_LIGHTMAPPED | VK_WORLD_VERTEX_INTENSITY |
        VK_WORLD_VERTEX_GLOWMAP |
        (caustics_active ? 0u : VK_WORLD_VERTEX_UNDERWATER);
    const uint32_t texture_replace_vertex_flags = (world_fullbright
        ? VK_WORLD_VERTEX_LIGHTMAPPED | VK_WORLD_VERTEX_INTENSITY |
              VK_WORLD_VERTEX_GLOWMAP
        : VK_WORLD_VERTEX_INTENSITY) |
        (caustics_active ? 0u : VK_WORLD_VERTEX_UNDERWATER);
    uint32_t fast_lit_candidates = 0;
    uint32_t fast_lit_disabled = 0;
    uint32_t fast_lit_fullbright = 0;
    uint32_t fast_lit_receiver_lighting = 0;
    uint32_t fast_lit_pipeline_unavailable = 0;
    uint32_t fast_lit_material_ineligible = 0;
    const bool r11_lighting_active = VK_Shadow_HasActiveR11Lighting();
    const bool pbr_material_active = R_Material_IsActive();
    const bool global_receiver_lighting = !rt_prepass && (sun_lighting_active ||
        r11_lighting_active || pbr_material_active);
    const int shadow_spec = VK_Shadow_ActiveFilterSpec();
    const VkPipeline opaque_general_pipeline =
        (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
         vk_world.pipeline_opaque_spec[shadow_spec])
        ? vk_world.pipeline_opaque_spec[shadow_spec]
        : vk_world.pipeline_opaque;
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    VkPipeline bound_pipeline = VK_NULL_HANDLE;

    for (uint32_t i = 0; i < vk_world.opaque_run_count; ++i) {
        const vk_world_draw_run_t *run = &vk_world.opaque_runs[i];
        if (!run->index_count || !run->descriptor_set) {
            continue;
        }
        const bool lightmapped =
            (run->vertex_flags & VK_WORLD_VERTEX_LIGHTMAPPED) != 0;
        const bool glowmapped =
            (run->vertex_flags & VK_WORLD_VERTEX_GLOWMAP) != 0;
        if (glowmapped && lightmapped && !vk_world.fast_lit_glowmap_attempted) {
            VK_World_EnsureFastLitGlowmapPipelines();
        }
        const uint32_t compatible_flags = glowmapped
            ? fast_lit_glowmap_vertex_flags : fast_lit_vertex_flags;
        const bool material_eligible = lightmapped &&
            (run->vertex_flags & ~compatible_flags) == 0;
        const bool pipeline_available = glowmapped
            ? vk_world.pipeline_fast_lit_glowmap_opaque != VK_NULL_HANDLE
            : vk_world.pipeline_fast_lit_opaque != VK_NULL_HANDLE;
        const bool run_receiver_lighting = !rt_prepass && (global_receiver_lighting ||
            (receiver_lighting_active && run->has_dlights));
        const bool fast_lit_receivers_inactive =
            !world_fullbright && !lightmap_debug && !run_receiver_lighting;

        if (lightmapped) {
            fast_lit_candidates++;
            if (!fast_lit_enabled) {
                fast_lit_disabled++;
            } else if (world_fullbright) {
                fast_lit_fullbright++;
            } else if (run_receiver_lighting) {
                fast_lit_receiver_lighting++;
            } else if (!pipeline_available) {
                fast_lit_pipeline_unavailable++;
            } else if (!material_eligible) {
                fast_lit_material_ineligible++;
            }
        }
        const bool fast_lit = fast_lit_enabled && fast_lit_receivers_inactive &&
            vk_world.pipeline_fast_lit_opaque &&
            lightmapped &&
            (run->vertex_flags & ~fast_lit_vertex_flags) == 0;
        const bool fast_lit_glowmap = fast_lit_enabled && fast_lit_receivers_inactive &&
            vk_world.pipeline_fast_lit_glowmap_opaque &&
            (run->vertex_flags & (VK_WORLD_VERTEX_LIGHTMAPPED |
                                  VK_WORLD_VERTEX_GLOWMAP)) ==
                (VK_WORLD_VERTEX_LIGHTMAPPED | VK_WORLD_VERTEX_GLOWMAP) &&
            (run->vertex_flags & ~fast_lit_glowmap_vertex_flags) == 0;
        const bool fast_lit_no_fog = fast_lit && fast_lit_no_fog_enabled &&
            !surface_fog_active &&
            vk_world.pipeline_fast_lit_no_fog_opaque;
        const bool fast_lit_glowmap_no_fog = fast_lit_glowmap &&
            fast_lit_no_fog_enabled && !surface_fog_active &&
            vk_world.pipeline_fast_lit_glowmap_no_fog_opaque;
        if (!lightmap_debug && fast_lit_enabled &&
            (run->vertex_flags & ~texture_replace_vertex_flags) == 0 &&
            !vk_world.texture_replace_attempted) {
            VK_World_EnsureTextureReplacePipelines();
        }
        const bool texture_replace = !lightmap_debug && fast_lit_enabled &&
            vk_world.pipeline_texture_replace_opaque &&
            (run->vertex_flags & ~texture_replace_vertex_flags) == 0;
        const bool texture_replace_no_fog = texture_replace &&
            fast_lit_no_fog_enabled && !surface_fog_active &&
            vk_world.pipeline_texture_replace_no_fog_opaque;
        const bool is_cutout =
            (run->vertex_flags & VK_WORLD_VERTEX_ALPHATEST) != 0;
        const bool is_liquid =
            (run->vertex_flags & VK_WORLD_VERTEX_WARP) != 0;
        if (is_liquid && !vk_world.liquid_pipes_attempted) {
            VK_World_EnsureLiquidPipelines();
        }
        const VkPipeline liquid_opaque_pipeline =
            (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
             vk_world.pipeline_liquid_opaque_spec[shadow_spec])
            ? vk_world.pipeline_liquid_opaque_spec[shadow_spec]
            : vk_world.pipeline_liquid_opaque;
        const VkPipeline cutout_general_pipeline =
            (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
             vk_world.pipeline_cutout_spec[shadow_spec])
            ? vk_world.pipeline_cutout_spec[shadow_spec]
            : vk_world.pipeline_cutout;
        const VkPipeline selected_pipeline = lightmap_debug && lightmapped
            ? vk_world.pipeline_lightmap_debug_opaque
            : is_liquid && liquid_opaque_pipeline
            ? liquid_opaque_pipeline
            : is_cutout && cutout_general_pipeline
            ? cutout_general_pipeline
            : fast_lit_glowmap_no_fog
            ? vk_world.pipeline_fast_lit_glowmap_no_fog_opaque
            : fast_lit_glowmap
            ? vk_world.pipeline_fast_lit_glowmap_opaque
            : texture_replace_no_fog
            ? vk_world.pipeline_texture_replace_no_fog_opaque
            : texture_replace
            ? vk_world.pipeline_texture_replace_opaque
            : fast_lit_no_fog
            ? vk_world.pipeline_fast_lit_no_fog_opaque
            : fast_lit ? vk_world.pipeline_fast_lit_opaque
                       : opaque_general_pipeline;
        const VkPipeline target_pipeline = VK_SelectScenePipeline(
            vk_world.ctx, selected_pipeline);
        if (target_pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              target_pipeline);
            bound_pipeline = target_pipeline;
        }
        if (run->descriptor_set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.pipeline_layout, 0, 1,
                                    &run->descriptor_set, 0, NULL);
            last_set = run->descriptor_set;
        }
        vkCmdDrawIndexed(cmd, run->index_count, 1, run->first_index, 0, 0);
        if (fast_lit || fast_lit_glowmap) {
            VK_Debug_RecordFastLitDraw(VK_DEBUG_DOMAIN_WORLD);
        }
        if (fast_lit_no_fog || fast_lit_glowmap_no_fog) {
            VK_Debug_RecordWorldFastLitNoFogDraw();
        }
        if (texture_replace) {
            VK_Debug_RecordWorldTextureReplaceDraw(texture_replace_no_fog);
        }
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, run->index_count);
    }
    VK_Debug_SetWorldFastLitCoverage(fast_lit_candidates, fast_lit_disabled,
                                     fast_lit_fullbright,
                                     fast_lit_receiver_lighting,
                                     fast_lit_pipeline_unavailable,
                                     fast_lit_material_ineligible);

    // Draw depth-tested sky portals AFTER opaque world geometry so occluded sky
    // fragments fail hardware Early-Z instead of sampling the sky cubemap array.
    if (render_sky_portals) {
        VkDescriptorSet sky_lightmap_set = vk_world.sky_lightmap_white_set
            ? vk_world.sky_lightmap_white_set : vk_world.lightmap_descriptor_set;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          VK_SelectScenePipeline(vk_world.ctx,
                                                 vk_world.pipeline_sky_portal));
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 0, 1,
                                &vk_world.sky_array_descriptor_set, 0, NULL);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 1, 1,
                                &sky_lightmap_set, 0, NULL);
        vkCmdDrawIndexed(cmd, vk_world.sky_index_count, 1,
                         vk_world.sky_first_index, 0, 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, vk_world.sky_index_count);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 1, 1,
                                &vk_world.lightmap_descriptor_set, 0, NULL);
    }

    if (vk_world.script_face_count > 0) {
        VK_World_RecordScripted(cmd, extent, scene_descriptor_set, false);
    }

    if (!vk_world.first_draw_logged) {
        vk_world.first_draw_logged = true;
        Com_DPrintf("VK_World_RecordOpaque: rendered map=%s vertices=%u materials=%u opaque_runs=%u\n",
                    vk_world.map_name[0] ? vk_world.map_name : "<unknown>",
                    vk_world.vertex_count, vk_world.material_count,
                    vk_world.opaque_run_count);
    }
}

static bool VK_World_EnsureDecalAtlas(void)
{
    if (vk_world.decal_atlas_set) {
        return true;
    }
    byte *rgba = malloc(R_DECAL_ATLAS_WIDTH * R_DECAL_ATLAS_HEIGHT * 4);
    if (!rgba) {
        return false;
    }
    R_Decal_GenerateAtlasRGBA(rgba);
    vk_world.decal_atlas_image = VK_UI_RegisterRawImage(
        "**vk_world_decal_atlas**",
        R_DECAL_ATLAS_WIDTH, R_DECAL_ATLAS_HEIGHT,
        rgba, IT_SPRITE, IF_PERMANENT | IF_TRANSPARENT | IF_LINEAR);
    free(rgba);
    if (!vk_world.decal_atlas_image) {
        return false;
    }
    vk_world.decal_atlas_set = VK_UI_GetDescriptorSetForImage(vk_world.decal_atlas_image);
    return vk_world.decal_atlas_set != VK_NULL_HANDLE;
}

static bool VK_World_EnsureScriptBlendPipelines(vk_context_t *ctx);

void VK_World_RecordDecals(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    if (!R_Decals_Enabled() || !VK_World_CanRecord(extent) || !vk_world.bsp ||
        !vk_world.current_fd || !vk_world.pipeline_alpha) {
        return;
    }

    const r_decal_poly_t *polys[512];
    float alphas[512];
    const uint32_t count = R_Decals_CollectActive(
        vk_world.bsp, vk_world.current_fd->time, polys, alphas, q_countof(polys));
    if (count == 0) {
        return;
    }

    uint16_t vis_indices[512];
    uint32_t vis_count = 0;
    uint32_t total_verts = 0;
    bool any_enhanced = false;
    for (uint32_t i = 0; i < count; ++i) {
        const r_decal_poly_t *dp = polys[i];
        if (!dp || dp->num_verts < 3u || dp->face_index >= (uint32_t)vk_world.bsp->numfaces) {
            continue;
        }
        if (vk_world.drawframe && vk_world.bsp->faces[dp->face_index].drawframe != vk_world.drawframe) {
            continue;
        }
        vis_indices[vis_count++] = (uint16_t)i;
        uint32_t pv = (dp->num_verts - 2u) * 3u;
        total_verts += pv;
        if (dp->use_enhanced_atlas)
            any_enhanced = true;
        if (dp->glow_seconds > 0.0f &&
            (vk_world.current_fd->time - dp->spawn_time) < dp->glow_seconds) {
            total_verts += pv;
        }
    }
    if (total_verts == 0 || !VK_World_EnsureDecalAtlas()) {
        return;
    }
    VkDescriptorSet enh_decal_set = any_enhanced
        ? VK_EnhancedFX_GetImpactDecalAtlasSet()
        : VK_NULL_HANDLE;

    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    if (total_verts > vk_world.decal_buffers[slot].vertex_capacity) {
        uint32_t new_cap = max(total_verts,
            vk_world.decal_buffers[slot].vertex_capacity
                ? vk_world.decal_buffers[slot].vertex_capacity * 2u : 1024u);
        if (vk_world.decal_buffers[slot].vertex_buffer) {
            VkBuffer old_buf = vk_world.decal_buffers[slot].vertex_buffer;
            vkDestroyBuffer(vk_world.ctx->device, old_buf, NULL);
            VK_Alloc_FreeBuffer(vk_world.ctx, old_buf);
            vk_world.decal_buffers[slot].vertex_buffer = VK_NULL_HANDLE;
            vk_world.decal_buffers[slot].vertex_memory = VK_NULL_HANDLE;
            vk_world.decal_buffers[slot].vertex_mapped = NULL;
            vk_world.decal_buffers[slot].vertex_capacity = 0;
        }
        VkBufferCreateInfo binfo = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = (VkDeviceSize)new_cap * sizeof(vk_world_vertex_t),
            .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(vk_world.ctx->device, &binfo, NULL,
                           &vk_world.decal_buffers[slot].vertex_buffer) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(
                vk_world.ctx, vk_world.decal_buffers[slot].vertex_buffer,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &vk_world.decal_buffers[slot].vertex_memory,
                &vk_world.decal_buffers[slot].vertex_mapped,
                "world decals")) {
            if (vk_world.decal_buffers[slot].vertex_buffer) {
                vkDestroyBuffer(vk_world.ctx->device,
                                vk_world.decal_buffers[slot].vertex_buffer, NULL);
                vk_world.decal_buffers[slot].vertex_buffer = VK_NULL_HANDLE;
            }
            return;
        }
        vk_world.decal_buffers[slot].vertex_capacity = new_cap;
    }

    vk_world_vertex_t *dst = (vk_world_vertex_t *)vk_world.decal_buffers[slot].vertex_mapped;
    if (!dst) {
        return;
    }
    const bool world_fullbright = VK_World_Fullbright();
    const float inv_atlas = (vk_world.lightmap_atlas_size > 0)
        ? (1.0f / (float)vk_world.lightmap_atlas_size) : 0.0f;
    r_rend18_params_t r18_dec_p;
    R_BlueNoise_GetParams(&r18_dec_p);

    /* Partition visible decals into (legacy, enhanced, glow) buckets in a single pass. */
    uint16_t buckets[3][512];
    uint32_t bucket_counts[3] = { 0, 0, 0 };
    for (uint32_t vi = 0; vi < vis_count; ++vi) {
        const uint16_t idx = vis_indices[vi];
        const r_decal_poly_t *dp = polys[idx];
        const bool is_enh = dp->use_enhanced_atlas && enh_decal_set != VK_NULL_HANDLE;
        buckets[is_enh ? 1 : 0][bucket_counts[is_enh ? 1 : 0]++] = idx;
        if (dp->glow_seconds > 0.0f) {
            float age = vk_world.current_fd->time - dp->spawn_time;
            if (age >= 0.0f && age < dp->glow_seconds) {
                float heat = 1.0f - age / dp->glow_seconds;
                if (heat * heat > 0.01f) {
                    buckets[2][bucket_counts[2]++] = idx;
                }
            }
        }
    }

    uint32_t out_v = 0;
    uint32_t legacy_count = 0;
    uint32_t enhanced_start = 0;
    uint32_t enhanced_count = 0;
    uint32_t glow_start = 0;
    uint32_t glow_count = 0;

    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 1) {
            legacy_count = out_v;
            enhanced_start = out_v;
        } else if (pass == 2) {
            enhanced_count = out_v - enhanced_start;
            glow_start = out_v;
        }
        const uint32_t bcount = bucket_counts[pass];
        for (uint32_t bi = 0; bi < bcount; ++bi) {
            const uint32_t i = buckets[pass][bi];
            const r_decal_poly_t *dp = polys[i];
            const vk_world_face_lightmap_t *face_lm = NULL;
            uint32_t vflags = VK_WORLD_VERTEX_FULLBRIGHT;
            color_t col;
            if (pass == 2) {
                float age = vk_world.current_fd->time - dp->spawn_time;
                float heat = 1.0f - age / dp->glow_seconds;
                heat *= heat;
                col.r = (byte)Q_clip((int)(dp->glow_rgb[0] * heat * 255.0f), 0, 255);
                col.g = (byte)Q_clip((int)(dp->glow_rgb[1] * heat * 255.0f), 0, 255);
                col.b = (byte)Q_clip((int)(dp->glow_rgb[2] * heat * 255.0f), 0, 255);
                col.a = (byte)Q_clip((int)(heat * alphas[i] * 220.0f), 0, 255);
                vflags = VK_WORLD_VERTEX_FULLBRIGHT;
            } else {
                const bool has_lm = !world_fullbright && vk_world.face_lms &&
                                    vk_world.face_lms[dp->face_index].has_lightmap &&
                                    vk_world.face_lms[dp->face_index].width >= 1 &&
                                    vk_world.face_lms[dp->face_index].height >= 1 &&
                                    inv_atlas > 0.0f;
                if (has_lm) {
                    face_lm = &vk_world.face_lms[dp->face_index];
                }
                vflags = has_lm ? VK_WORLD_VERTEX_LIGHTMAPPED : VK_WORLD_VERTEX_FULLBRIGHT;
                col = dp->color;
                col.a = (byte)Q_clip((int)(col.a * alphas[i]), 0, 255);
                /* REND-18: Physically reactive decals (wet Fresnel blood / matte scorch grime). */
                if (r18_dec_p.reactive_decals) {
                    float rough_m = 0.7f, metal_m = 0.0f, cc_m = 0.0f;
                    R_Rend18_ReactiveDecalMaterial((int)dp->kind, alphas[i],
                                                   &rough_m, &metal_m, &cc_m);
                    if (cc_m > 0.10f) {
                        vec3_t vdir;
                        VectorSubtract(vk_world.current_fd->vieworg, dp->verts[0].pos, vdir);
                        if (VectorNormalize(vdir) < 1e-5f) {
                            VectorCopy(dp->normal, vdir);
                        }
                        float ndv = Q_clipf(DotProduct(dp->normal, vdir), 0.0f, 1.0f);
                        float fres = powf(1.0f - ndv, 4.0f) * cc_m * (1.0f - rough_m);
                        float wet_boost = 1.0f + fres * 0.55f;
                        col.r = (byte)Q_clip((int)(col.r * wet_boost + fres * 28.0f), 0, 255);
                        col.g = (byte)Q_clip((int)(col.g * (0.90f + fres * 0.35f) + fres * 18.0f), 0, 255);
                        col.b = (byte)Q_clip((int)(col.b * (0.90f + fres * 0.35f) + fres * 18.0f), 0, 255);
                        col.a = (byte)Q_clip((int)(col.a * (1.0f + fres * 0.25f)), 0, 255);
                    } else if (rough_m > 0.85f) {
                        col.r = (byte)Q_clip((int)(col.r * 0.85f), 0, 255);
                        col.g = (byte)Q_clip((int)(col.g * 0.85f), 0, 255);
                        col.b = (byte)Q_clip((int)(col.b * 0.85f), 0, 255);
                    }
                }
            }

            /* Map precomputed lm_local directly into the Vulkan lightmap atlas */
            const float lm_max_s = face_lm ? (float)(face_lm->width - 1) : 0.0f;
            const float lm_max_t = face_lm ? (float)(face_lm->height - 1) : 0.0f;
            const float lm_ox = face_lm ? ((float)face_lm->x + 0.5f) : 0.0f;
            const float lm_oy = face_lm ? ((float)face_lm->y + 0.5f) : 0.0f;
            const float lm0_u = face_lm
                ? (lm_ox + Q_clipf(dp->verts[0].lm_local[0] - 0.5f, 0.0f, lm_max_s)) * inv_atlas
                : 0.0f;
            const float lm0_v = face_lm
                ? (lm_oy + Q_clipf(dp->verts[0].lm_local[1] - 0.5f, 0.0f, lm_max_t)) * inv_atlas
                : 0.0f;

            /* Shift enhanced 4x4 impact decal UVs onto tile 12 (col=0, row=3 radial hot ember glow) */
            const bool use_enh_glow = (pass == 2) && dp->use_enhanced_atlas &&
                                      enh_decal_set != VK_NULL_HANDLE;
            const float uv_du = use_enh_glow ? ((0.0f - (float)(dp->atlas_tile & 3u)) * 0.25f) : 0.0f;
            const float uv_dv = use_enh_glow ? ((3.0f - (float)(dp->atlas_tile >> 2u)) * 0.25f) : 0.0f;

            for (uint32_t t = 1; t + 1 < dp->num_verts; ++t) {
                const r_decal_vert_t *tri[3] = { &dp->verts[0], &dp->verts[t], &dp->verts[t + 1] };
                const float lms_u[3] = {
                    lm0_u,
                    face_lm ? (lm_ox + Q_clipf(tri[1]->lm_local[0] - 0.5f, 0.0f, lm_max_s)) * inv_atlas : 0.0f,
                    face_lm ? (lm_ox + Q_clipf(tri[2]->lm_local[0] - 0.5f, 0.0f, lm_max_s)) * inv_atlas : 0.0f,
                };
                const float lms_v[3] = {
                    lm0_v,
                    face_lm ? (lm_oy + Q_clipf(tri[1]->lm_local[1] - 0.5f, 0.0f, lm_max_t)) * inv_atlas : 0.0f,
                    face_lm ? (lm_oy + Q_clipf(tri[2]->lm_local[1] - 0.5f, 0.0f, lm_max_t)) * inv_atlas : 0.0f,
                };
                for (int k = 0; k < 3; ++k) {
                    vk_world_vertex_t *v = &dst[out_v++];
                    VectorCopy(tri[k]->pos, v->pos);
                    v->uv[0] = tri[k]->tc[0] + uv_du;
                    v->uv[1] = tri[k]->tc[1] + uv_dv;
                    v->lm_uv[0] = lms_u[k];
                    v->lm_uv[1] = lms_v[k];
                    v->color = col.u32;
                    VectorCopy(dp->normal, v->normal);
                    v->flags = vflags;
                }
            }
        }
    }
    glow_count = out_v - glow_start;
    if (out_v == 0) {
        return;
    }

    VkBuffer world_buffers[2];
    if (!VK_World_BindFrame(cmd, extent, VK_NULL_HANDLE, world_buffers)) {
        return;
    }
    const vk_world_frame_buffer_t *fb = VK_World_CurrentFrameBuffer();
    VkBuffer decal_vbs[2] = { vk_world.decal_buffers[slot].vertex_buffer, fb->vertex_buffer };
    VkDeviceSize decal_ofs[2] = { 0, 0 };
    vkCmdBindVertexBuffers(cmd, 0, 2, decal_vbs, decal_ofs);

    const int shadow_spec = VK_Shadow_ActiveFilterSpec();
    const VkPipeline alpha_pipe =
        (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
         vk_world.pipeline_alpha_spec[shadow_spec])
        ? vk_world.pipeline_alpha_spec[shadow_spec]
        : vk_world.pipeline_alpha;
    const VkPipeline target_pipe = VK_SelectScenePipeline(vk_world.ctx, alpha_pipe);
    if (!target_pipe) {
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
    vkCmdSetDepthBias(cmd, -2.0f, 0.0f, -1.0f);
    if (legacy_count > 0) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 0, 1,
                                &vk_world.decal_atlas_set, 0, NULL);
        vkCmdDraw(cmd, legacy_count, 1, 0, 0);
    }
    if (enhanced_count > 0 && enh_decal_set) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 0, 1,
                                &enh_decal_set, 0, NULL);
        vkCmdDraw(cmd, enhanced_count, 1, enhanced_start, 0);
    }
    if (glow_count > 0) {
        /* Use additive + bloom MRT pipeline matching OpenGL GLS_BLEND_ADD | GLS_BLOOM_SHELL */
        VkPipeline glow_pipe = target_pipe;
        if (VK_World_EnsureScriptBlendPipelines(vk_world.ctx) && vk_world.pipeline_script_add) {
            VkPipeline add_p = VK_SelectScenePipeline(vk_world.ctx, vk_world.pipeline_script_add);
            if (add_p)
                glow_pipe = add_p;
        }
        if (glow_pipe != target_pipe) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, glow_pipe);
            vkCmdSetDepthBias(cmd, -2.0f, 0.0f, -1.0f);
        }
        VkDescriptorSet gset = enh_decal_set ? enh_decal_set : vk_world.decal_atlas_set;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 0, 1,
                                &gset, 0, NULL);
        vkCmdDraw(cmd, glow_count, 1, glow_start, 0);
    }
}

bool VK_World_GetCurrentView(const refdef_t **out_fd,
                             float out_vp[16],
                             float *out_zfar)
{
    if (!vk_world.initialized || !vk_world.frame_active || !vk_world.current_fd)
        return false;
    if (out_fd)
        *out_fd = vk_world.current_fd;
    if (out_vp)
        memcpy(out_vp, vk_world.frame_push.view_proj, sizeof(vk_world.frame_push.view_proj));
    if (out_zfar)
        *out_zfar = max(vk_world.sky_world_size * 2.0f, 4096.0f);
    return true;
}

bool VK_World_HasPlanarReflection(VkExtent2D *out_extent)
{
    if (!vk_world.initialized || !vk_world.frame_active || !vk_world.reflect_active ||
        vk_world.reflect_extent.width == 0 || vk_world.reflect_extent.height == 0) {
        return false;
    }
    if (out_extent) {
        *out_extent = vk_world.reflect_extent;
    }
    return true;
}

bool VK_World_GetReflectViewProj(float out_vp[16])
{
    if (!vk_world.initialized || !vk_world.frame_active || !vk_world.reflect_active || !out_vp) {
        return false;
    }
    memcpy(out_vp, vk_world.reflect_push.view_proj, sizeof(vk_world.reflect_push.view_proj));
    return true;
}

bool VK_World_GetReflectViewOrigin(vec3_t out_org)
{
    if (!vk_world.initialized || !vk_world.frame_active || !vk_world.reflect_active || !out_org) {
        return false;
    }
    VectorCopy(vk_world.reflect_vieworg, out_org);
    return true;
}

bool VK_World_GetReflectFlipCull(void)
{
    return vk_world.initialized && vk_world.frame_active &&
           vk_world.reflect_active && vk_world.reflect_flip_cull;
}

bool VK_World_GetReflectCamera(vec3_t out_org, vec3_t out_angles,
                               float *out_fov_x, float *out_fov_y)
{
    if (!vk_world.initialized || !vk_world.frame_active || !vk_world.reflect_active ||
        !vk_world.reflect_camera_valid) {
        return false;
    }
    if (out_org) VectorCopy(vk_world.reflect_cam_org, out_org);
    if (out_angles) VectorCopy(vk_world.reflect_cam_angles, out_angles);
    if (out_fov_x) *out_fov_x = vk_world.reflect_cam_fov_x;
    if (out_fov_y) *out_fov_y = vk_world.reflect_cam_fov_y;
    return true;
}

static bool VK_World_EnsureReflectPipeline(vk_context_t *ctx)
{
    if (vk_world.pipeline_reflect_opaque && vk_world.pipeline_reflect_opaque_flip) {
        return true;
    }
    if (!ctx || !ctx->device || !ctx->reflect_render_pass || !vk_world.pipeline_layout) {
        return false;
    }
    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_world_animated_vert_spv_size,
        .pCode = vk_world_animated_vert_spv,
    };
    VkShaderModuleCreateInfo finfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_world_opaque_frag_spv_size,
        .pCode = vk_world_opaque_frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vinfo, NULL, &vert_shader) != VK_SUCCESS) {
        return false;
    }
    if (vkCreateShaderModule(ctx->device, &finfo, NULL, &frag_shader) != VK_SUCCESS) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    const int refl_spec_val = VK_Shadow_ConfiguredFilterSpec();
    const VkSpecializationMapEntry refl_spec_entry = {
        .constantID = 0,
        .offset = 0,
        .size = sizeof(int),
    };
    const VkSpecializationInfo refl_spec_info = {
        .mapEntryCount = 1,
        .pMapEntries = &refl_spec_entry,
        .dataSize = sizeof(int),
        .pData = &refl_spec_val,
    };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert_shader, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag_shader, .pName = "main",
          .pSpecializationInfo = (refl_spec_val >= 0) ? &refl_spec_info : NULL },
    };
    VkVertexInputBindingDescription bindings[2] = {
        { .binding = 0, .stride = sizeof(vk_world_vertex_t), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = sizeof(vk_world_frame_vertex_t), .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription attrs[] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, pos) },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(vk_world_vertex_t, uv) },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(vk_world_vertex_t, lm_uv) },
        { .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,   .offset = offsetof(vk_world_vertex_t, color) },
        { .location = 4, .binding = 0, .format = VK_FORMAT_R32_UINT,         .offset = offsetof(vk_world_vertex_t, flags) },
        { .location = 5, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, normal) },
        { .location = 6, .binding = 1, .format = VK_FORMAT_R32_SFLOAT,       .offset = offsetof(vk_world_frame_vertex_t, time) },
        { .location = 7, .binding = 1, .format = VK_FORMAT_R32_SFLOAT,       .offset = offsetof(vk_world_frame_vertex_t, refraction_scale) },
        { .location = 8, .binding = 1, .format = VK_FORMAT_R32_UINT,         .offset = offsetof(vk_world_frame_vertex_t, effects_enabled) },
        { .location = 9, .binding = 1, .format = VK_FORMAT_R32_UINT,         .offset = offsetof(vk_world_frame_vertex_t, refraction_enabled) },
        { .location = 10, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis) + 0 },
        { .location = 11, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis) + 16 },
        { .location = 12, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis) + 32 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = q_countof(attrs), .pVertexAttributeDescriptions = attrs,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        /* Negative-Y viewport + CW Quake winding: unflipped portals/cameras cull FRONT_BIT,
         * mirrored reflections flip winding and cull BACK_BIT (matches OpenGL GL_CW/GL_CCW). */
        .cullMode = ctx->opaque_cull_enabled ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    VkPipelineColorBlendAttachmentState ba = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &ba,
    };
    VkDynamicState dstates[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = dstates,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pDepthStencilState = &ds,
        .pColorBlendState = &cb, .pDynamicState = &dy,
        .layout = vk_world.pipeline_layout,
        .renderPass = ctx->reflect_render_pass,
        .subpass = 0,
    };
    VkResult res = VK_SUCCESS;
    if (!vk_world.pipeline_reflect_opaque) {
        res = vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                        &pinfo, NULL, &vk_world.pipeline_reflect_opaque);
    }
    if (res == VK_SUCCESS && !vk_world.pipeline_reflect_opaque_flip) {
        rs.cullMode = ctx->opaque_cull_enabled ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
        res = vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                        &pinfo, NULL, &vk_world.pipeline_reflect_opaque_flip);
    }
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    if (res == VK_SUCCESS && !vk_world.pipeline_reflect_sky) {
        VkShaderModule sky_frag = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo sfinfo = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vk_world_sky_frag_spv_size,
            .pCode = vk_world_sky_frag_spv,
        };
        if (vkCreateShaderModule(ctx->device, &sfinfo, NULL, &sky_frag) == VK_SUCCESS) {
            stages[1].module = sky_frag;
            stages[1].pSpecializationInfo = NULL;
            rs.cullMode = VK_CULL_MODE_NONE;
            ds.depthWriteEnable = VK_FALSE;
            vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                      &pinfo, NULL, &vk_world.pipeline_reflect_sky);
            vkDestroyShaderModule(ctx->device, sky_frag, NULL);
        }
    }
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    return res == VK_SUCCESS && vk_world.pipeline_reflect_opaque != VK_NULL_HANDLE &&
           vk_world.pipeline_reflect_opaque_flip != VK_NULL_HANDLE;
}

static uint32_t VK_World_PrepareScripted(bool alpha_pass);

void VK_World_RecordReflectionOpaque(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    if (!VK_World_CanRecord(extent) || !vk_world.reflect_active ||
        (!vk_world.reflect_run_count && !vk_world.reflect_sky_index_count &&
         !vk_world.opaque_run_count && !vk_world.script_face_count)) {
        return;
    }
    if (!VK_World_EnsureReflectPipeline(vk_world.ctx)) {
        return;
    }
    VkBuffer world_buffers[2];
    if (!VK_World_BindFrame(cmd, extent, VK_NULL_HANDLE, world_buffers)) {
        return;
    }
    vk_world_frame_buffer_t *fb_refl = VK_World_CurrentFrameBuffer();
    const bool use_refl_runs =
        ((vk_world.reflect_run_count > 0 || vk_world.reflect_sky_index_count > 0) &&
         fb_refl && fb_refl->reflect_index_buffer);
    if (use_refl_runs) {
        vkCmdBindIndexBuffer(cmd, fb_refl->reflect_index_buffer, 0, VK_INDEX_TYPE_UINT32);
    }
    const VkPipeline refl_pipe = vk_world.reflect_flip_cull
        ? vk_world.pipeline_reflect_opaque_flip
        : vk_world.pipeline_reflect_opaque;
    vkCmdPushConstants(cmd, vk_world.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(vk_world.reflect_push), &vk_world.reflect_push);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, refl_pipe);
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    const vk_world_draw_run_t *runs = use_refl_runs ? vk_world.reflect_runs : vk_world.opaque_runs;
    const uint32_t run_count = use_refl_runs ? vk_world.reflect_run_count : vk_world.opaque_run_count;
    for (uint32_t i = 0; i < run_count; ++i) {
        const vk_world_draw_run_t *run = &runs[i];
        if (!run->index_count || !run->descriptor_set ||
            (run->vertex_flags & VK_WORLD_VERTEX_REFLECT) != 0u) {
            continue;
        }
        if (run->descriptor_set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.pipeline_layout, 0, 1,
                                    &run->descriptor_set, 0, NULL);
            last_set = run->descriptor_set;
        }
        vkCmdDrawIndexed(cmd, run->index_count, 1, run->first_index, 0, 0);
    }

    if (use_refl_runs && vk_world.reflect_sky_index_count > 0 &&
        vk_world.sky_enabled && vk_world.sky_array_descriptor_set &&
        vk_world.pipeline_reflect_sky &&
        (!vk_drawsky || vk_drawsky->integer != 0) &&
        (!vk_fastsky || vk_fastsky->integer == 0)) {
        VkDescriptorSet sky_lm_set = vk_world.sky_lightmap_white_set
            ? vk_world.sky_lightmap_white_set : vk_world.lightmap_descriptor_set;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk_world.pipeline_reflect_sky);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 0, 1,
                                &vk_world.sky_array_descriptor_set, 0, NULL);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 1, 1,
                                &sky_lm_set, 0, NULL);
        vkCmdDrawIndexed(cmd, vk_world.reflect_sky_index_count, 1,
                         vk_world.reflect_sky_first_index, 0, 0);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_world.pipeline_layout, 1, 1,
                                &vk_world.lightmap_descriptor_set, 0, NULL);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, refl_pipe);
        last_set = VK_NULL_HANDLE;
    }

    const uint32_t script_draws = VK_World_PrepareScripted(false);
    if (script_draws > 0) {
        const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
        const vk_world_frame_buffer_t *fb = VK_World_CurrentFrameBuffer();
        if (fb && vk_world.script_buffers[0][slot].vertex_buffer) {
            VkBuffer script_vbs[2] = { vk_world.script_buffers[0][slot].vertex_buffer, fb->vertex_buffer };
            VkDeviceSize script_ofs[2] = { 0, 0 };
            vkCmdBindVertexBuffers(cmd, 0, 2, script_vbs, script_ofs);
            for (uint32_t d = 0; d < script_draws; ++d) {
                const vk_world_script_draw_t *dr = &vk_world.script_draws[0][d];
                if (!dr->reflect_opaque || !dr->vertex_count || !dr->descriptor_set) {
                    continue;
                }
                if (dr->descriptor_set != last_set) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                            vk_world.pipeline_layout, 0, 1,
                                            &dr->descriptor_set, 0, NULL);
                    last_set = dr->descriptor_set;
                }
                vkCmdDraw(cmd, dr->vertex_count, 1, dr->first_vertex, 0);
            }
        }
    }
}

void VK_World_RecordBloomEmission(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    if (!VK_World_CanRecord(extent) || !vk_world.visible_bloom_emission) {
        return;
    }
    if (!vk_world.pipeline_bloom_extract) {
        VK_World_EnsureBloomExtractPipeline();
    }
    if (!vk_world.pipeline_bloom_extract) {
        return;
    }

    VkBuffer world_buffers[2];
    if (!VK_World_BindFrame(cmd, extent, VK_NULL_HANDLE, world_buffers)) {
        return;
    }

    VkDescriptorSet last_set = VK_NULL_HANDLE;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_world.pipeline_bloom_extract);
    for (uint32_t i = 0; i < vk_world.opaque_run_count; ++i) {
        const vk_world_draw_run_t *run = &vk_world.opaque_runs[i];
        if (!run->index_count || !run->descriptor_set ||
            !(run->flags & VK_WORLD_BATCH_BLOOM_EMISSION)) {
            continue;
        }
        if (run->descriptor_set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.pipeline_layout, 0, 1,
                                    &run->descriptor_set, 0, NULL);
            last_set = run->descriptor_set;
        }
        vkCmdDrawIndexed(cmd, run->index_count, 1, run->first_index, 0, 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, run->index_count);
    }
}

bool VK_World_HasBloomEmission(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready ||
        !vk_world.frame_active || !vk_world.has_bloom_emission_map ||
        !vk_world.visible_bloom_emission) {
        return false;
    }

    // OpenGL's r_lightmap path replaces the base texture and suppresses wall
    // glow companions. Do not replay authored emission in the diagnostic view.
    if (vk_r_lightmap && vk_r_lightmap->integer && !VK_World_Fullbright()) {
        return false;
    }

    if (!vk_world.pipeline_bloom_extract) {
        VK_World_EnsureBloomExtractPipeline();
    }
    return vk_world.pipeline_bloom_extract != VK_NULL_HANDLE;
}

bool VK_World_HasTransparentBatches(void)
{
    return vk_world.initialized && vk_world.swapchain_ready &&
        vk_world.frame_active &&
        (vk_world.alpha_run_count != 0 || vk_world.script_has_alpha_faces);
}

static bool VK_World_CreateScriptBlendPipeline(vk_context_t *ctx, bool mod2x,
                                               VkPipeline *out_pipeline)
{
    if (!ctx || !ctx->device || !ctx->scene_render_pass || !vk_world.pipeline_layout ||
        !out_pipeline) {
        return false;
    }
    const bool mrt = ctx->scene_bloom_mrt_active;
    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vinfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_world_animated_vert_spv_size,
        .pCode = vk_world_animated_vert_spv,
    };
    VkShaderModuleCreateInfo finfo = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = mrt ? vk_world_animated_mrt_frag_spv_size
                        : vk_world_animated_frag_spv_size,
        .pCode = mrt ? vk_world_animated_mrt_frag_spv
                     : vk_world_animated_frag_spv,
    };
    if (vkCreateShaderModule(ctx->device, &vinfo, NULL, &vert_shader) != VK_SUCCESS) {
        return false;
    }
    if (vkCreateShaderModule(ctx->device, &finfo, NULL, &frag_shader) != VK_SUCCESS) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    const int32_t spec_vals[3] = {
        -1,
        ctx->retro_3d_pipelines_active ? 1 : 0,
        mod2x ? 0 : 2,
    };
    const VkSpecializationMapEntry spec_entries[3] = {
        { .constantID = 0, .offset = 0, .size = sizeof(int32_t) },
        { .constantID = 1, .offset = sizeof(int32_t), .size = sizeof(int32_t) },
        { .constantID = 2, .offset = 2u * sizeof(int32_t), .size = sizeof(int32_t) },
    };
    const VkSpecializationInfo vert_spec = {
        .mapEntryCount = 1,
        .pMapEntries = &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };
    const VkSpecializationInfo frag_spec = {
        .mapEntryCount = 2,
        .pMapEntries = &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert_shader,
          .pName = "main", .pSpecializationInfo = &vert_spec },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag_shader,
          .pName = "main", .pSpecializationInfo = &frag_spec },
    };
    VkVertexInputBindingDescription bindings[2] = {
        { .binding = 0, .stride = sizeof(vk_world_vertex_t),
          .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = sizeof(vk_world_frame_vertex_t),
          .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription attrs[] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, pos) },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(vk_world_vertex_t, uv) },
        { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,    .offset = offsetof(vk_world_vertex_t, lm_uv) },
        { .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,   .offset = offsetof(vk_world_vertex_t, color) },
        { .location = 4, .binding = 0, .format = VK_FORMAT_R32_UINT,         .offset = offsetof(vk_world_vertex_t, flags) },
        { .location = 5, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_world_vertex_t, normal) },
        { .location = 6, .binding = 1, .format = VK_FORMAT_R32_SFLOAT,       .offset = offsetof(vk_world_frame_vertex_t, time) },
        { .location = 7, .binding = 1, .format = VK_FORMAT_R32_SFLOAT,       .offset = offsetof(vk_world_frame_vertex_t, refraction_scale) },
        { .location = 8, .binding = 1, .format = VK_FORMAT_R32_UINT,         .offset = offsetof(vk_world_frame_vertex_t, effects_enabled) },
        { .location = 9, .binding = 1, .format = VK_FORMAT_R32_UINT,         .offset = offsetof(vk_world_frame_vertex_t, refraction_enabled) },
        { .location = 10, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis) + 0 },
        { .location = 11, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis) + 16 },
        { .location = 12, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = offsetof(vk_world_frame_vertex_t, sky_axis) + 32 },
    };
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = q_countof(attrs), .pVertexAttributeDescriptions = attrs,
    };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = VK_TRUE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = ctx->scene_samples,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    VkPipelineColorBlendAttachmentState ba = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = mod2x ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = mod2x ? VK_BLEND_FACTOR_SRC_COLOR : VK_BLEND_FACTOR_ONE,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState bas[2] = { ba, ba };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = bas,
    };
    VkDynamicState dstates[3] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS,
    };
    VkPipelineDynamicStateCreateInfo dy = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = q_countof(dstates),
        .pDynamicStates = dstates,
    };
    VkGraphicsPipelineCreateInfo pinfo = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pDepthStencilState = &ds,
        .pColorBlendState = &cb, .pDynamicState = &dy,
        .layout = vk_world.pipeline_layout,
        .renderPass = ctx->scene_render_pass,
        .subpass = 0,
    };

    bool ok = vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                        &pinfo, NULL, out_pipeline) == VK_SUCCESS;
    if (ok && ctx->scene_single_sample_render_pass) {
        VkPipeline single = VK_NULL_HANDLE;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        pinfo.renderPass = ctx->scene_single_sample_render_pass;
        if (vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                      &pinfo, NULL, &single) == VK_SUCCESS) {
            if (!VK_RegisterScenePipelineVariant(ctx, *out_pipeline, single)) {
                vkDestroyPipeline(ctx->device, single, NULL);
                vkDestroyPipeline(ctx->device, *out_pipeline, NULL);
                *out_pipeline = VK_NULL_HANDLE;
                ok = false;
            }
        } else {
            vkDestroyPipeline(ctx->device, *out_pipeline, NULL);
            *out_pipeline = VK_NULL_HANDLE;
            ok = false;
        }
    }
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    return ok && *out_pipeline != VK_NULL_HANDLE;
}

static bool VK_World_EnsureScriptBlendPipelines(vk_context_t *ctx)
{
    if (!vk_world.pipeline_script_add) {
        if (!VK_World_CreateScriptBlendPipeline(ctx, false, &vk_world.pipeline_script_add)) {
            return false;
        }
    }
    if (!vk_world.pipeline_script_mod2x) {
        if (!VK_World_CreateScriptBlendPipeline(ctx, true, &vk_world.pipeline_script_mod2x)) {
            return false;
        }
    }
    return true;
}

static uint32_t VK_World_PrepareScripted(bool alpha_pass)
{
    if (!vk_world.script_face_count || !vk_world.mat_scripts || !vk_world.bsp ||
        !vk_world.current_fd || !vk_world.ctx) {
        return 0;
    }

    const int pass_idx = alpha_pass ? 1 : 0;
    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    if (vk_world.script_built_frame[pass_idx] == vk_world.drawframe &&
        vk_world.drawframe != 0) {
        return vk_world.script_draw_count[pass_idx];
    }
    vk_world.script_draw_count[pass_idx] = 0;

    const bsp_t *bsp = vk_world.bsp;
    const refdef_t *fd = vk_world.current_fd;
    const float time_sec = fd->time;
    const bool world_fullbright = VK_World_Fullbright();

    uint32_t total_verts = 0;
    uint32_t total_draws = 0;
    bool need_script_pipes = false;

    for (uint32_t k = 0; k < vk_world.script_face_count; ++k) {
        const uint32_t fi = vk_world.script_face_indices[k];
        if (fi >= (uint32_t)bsp->numfaces) {
            continue;
        }
        const mface_t *face = &bsp->faces[fi];
        if (face->drawframe != vk_world.drawframe || !face->texinfo || face->numsurfedges < 3) {
            continue;
        }
        const int ti = (int)(face->texinfo - bsp->texinfo);
        if (ti < 0 || ti >= vk_world.num_mat_scripts) {
            continue;
        }
        const vk_world_mat_script_t *ms = &vk_world.mat_scripts[ti];
        const kmq2_skin_script_t *sc = ms->sc;
        if (!sc || sc->nodraw) {
            continue;
        }
        const surfflags_t sf = face->texinfo->draw_flags;
        const bool is_alpha = sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f ||
                              sc->mirror || (sf & SURF_TRANS_MASK) != 0;
        if (is_alpha != alpha_pass) {
            continue;
        }
        const uint32_t fverts = (uint32_t)(face->numsurfedges - 2) * 3u;
        if (!sc->nodiffuse) {
            total_verts += fverts;
            total_draws++;
            if (sc->blend_add) {
                need_script_pipes = true;
            }
        }
        if (ms->detail_set) {
            total_verts += fverts;
            total_draws++;
            need_script_pipes = true;
        }
        if (ms->glow_set) {
            float gw = Kmq2Script_EvalWave(&sc->glow_wave, time_sec);
            if ((int)(gw * 255.0f + 0.5f) > 0) {
                total_verts += fverts;
                total_draws++;
                need_script_pipes = true;
            }
        }
        if (sc->envmap > 0.0f && ms->env_set) {
            total_verts += fverts;
            total_draws++;
        }
    }

    if (total_verts == 0 || total_draws == 0) {
        vk_world.script_built_frame[pass_idx] = vk_world.drawframe;
        return 0;
    }
    if (need_script_pipes && !VK_World_EnsureScriptBlendPipelines(vk_world.ctx)) {
        return 0;
    }

    if (total_verts > vk_world.script_buffers[pass_idx][slot].vertex_capacity) {
        uint32_t new_cap = max(total_verts,
            vk_world.script_buffers[pass_idx][slot].vertex_capacity
                ? vk_world.script_buffers[pass_idx][slot].vertex_capacity * 2u : 1024u);
        if (vk_world.script_buffers[pass_idx][slot].vertex_buffer) {
            VkBuffer old_buf = vk_world.script_buffers[pass_idx][slot].vertex_buffer;
            vkDestroyBuffer(vk_world.ctx->device, old_buf, NULL);
            VK_Alloc_FreeBuffer(vk_world.ctx, old_buf);
            vk_world.script_buffers[pass_idx][slot].vertex_buffer = VK_NULL_HANDLE;
            vk_world.script_buffers[pass_idx][slot].vertex_memory = VK_NULL_HANDLE;
            vk_world.script_buffers[pass_idx][slot].vertex_mapped = NULL;
            vk_world.script_buffers[pass_idx][slot].vertex_capacity = 0;
        }
        VkBufferCreateInfo binfo = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = (VkDeviceSize)new_cap * sizeof(vk_world_vertex_t),
            .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        if (vkCreateBuffer(vk_world.ctx->device, &binfo, NULL,
                           &vk_world.script_buffers[pass_idx][slot].vertex_buffer) != VK_SUCCESS ||
            !VK_Alloc_BindBufferTracked(
                vk_world.ctx, vk_world.script_buffers[pass_idx][slot].vertex_buffer,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &vk_world.script_buffers[pass_idx][slot].vertex_memory,
                &vk_world.script_buffers[pass_idx][slot].vertex_mapped,
                "world scripts")) {
            if (vk_world.script_buffers[pass_idx][slot].vertex_buffer) {
                vkDestroyBuffer(vk_world.ctx->device,
                                vk_world.script_buffers[pass_idx][slot].vertex_buffer, NULL);
                vk_world.script_buffers[pass_idx][slot].vertex_buffer = VK_NULL_HANDLE;
            }
            return 0;
        }
        vk_world.script_buffers[pass_idx][slot].vertex_capacity = new_cap;
    }

    if (total_draws > vk_world.script_draw_capacity[pass_idx]) {
        uint32_t new_cap = max(total_draws,
            vk_world.script_draw_capacity[pass_idx] ? vk_world.script_draw_capacity[pass_idx] * 2u : 64u);
        vk_world_script_draw_t *grown = realloc(vk_world.script_draws[pass_idx],
                                                (size_t)new_cap * sizeof(*grown));
        if (!grown) {
            return 0;
        }
        vk_world.script_draws[pass_idx] = grown;
        vk_world.script_draw_capacity[pass_idx] = new_cap;
    }

    vk_world_vertex_t *dst = (vk_world_vertex_t *)vk_world.script_buffers[pass_idx][slot].vertex_mapped;
    if (!dst) {
        return 0;
    }

    vec3_t cam_fwd = { 1.0f, 0.0f, 0.0f };
    vec3_t cam_right = { 0.0f, -1.0f, 0.0f };
    vec3_t cam_up = { 0.0f, 0.0f, 1.0f };
    AngleVectors(fd->viewangles, cam_fwd, cam_right, cam_up);

    const float fallback_lm = vk_world.lightmap_atlas_size > 0
        ? (0.5f / (float)vk_world.lightmap_atlas_size) : 0.0f;
    uint32_t out_v = 0;
    uint32_t draw_count = 0;

    for (uint32_t k = 0; k < vk_world.script_face_count; ++k) {
        const uint32_t fi = vk_world.script_face_indices[k];
        if (fi >= (uint32_t)bsp->numfaces) {
            continue;
        }
        const mface_t *face = &bsp->faces[fi];
        if (face->drawframe != vk_world.drawframe || !face->texinfo || face->numsurfedges < 3) {
            continue;
        }
        const int ti = (int)(face->texinfo - bsp->texinfo);
        if (ti < 0 || ti >= vk_world.num_mat_scripts) {
            continue;
        }
        const vk_world_mat_script_t *ms = &vk_world.mat_scripts[ti];
        const kmq2_skin_script_t *sc = ms->sc;
        if (!sc || sc->nodraw) {
            continue;
        }
        const surfflags_t sf = face->texinfo->draw_flags;
        const bool is_alpha = sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f ||
                              sc->mirror || (sf & SURF_TRANS_MASK) != 0;
        if (is_alpha != alpha_pass) {
            continue;
        }

        float inv_tex_w = (ti < vk_world.texinfo_cache_count && vk_world.texinfo_inv_sizes)
            ? vk_world.texinfo_inv_sizes[ti][0] : (1.0f / 64.0f);
        float inv_tex_h = (ti < vk_world.texinfo_cache_count && vk_world.texinfo_inv_sizes)
            ? vk_world.texinfo_inv_sizes[ti][1] : (1.0f / 64.0f);
        if (inv_tex_w <= 0.0f) inv_tex_w = 1.0f / 64.0f;
        if (inv_tex_h <= 0.0f) inv_tex_h = 1.0f / 64.0f;
        if (sf & SURF_N64_UV) {
            inv_tex_w *= 0.5f;
            inv_tex_h *= 0.5f;
        }

        VkDescriptorSet base_set = (ti < vk_world.texinfo_cache_count && vk_world.texinfo_descriptor_sets)
            ? vk_world.texinfo_descriptor_sets[ti] : VK_NULL_HANDLE;
        if (ms->anim_count > 0) {
            float fps = sc->anim_freq > 0.0f ? sc->anim_freq : 1.0f;
            int aframe = ((int)floorf(time_sec * fps)) % ms->anim_count;
            if (aframe < 0) aframe += ms->anim_count;
            if (ms->anim_sets[aframe]) {
                base_set = ms->anim_sets[aframe];
            }
        }

        float falpha = 1.0f;
        if (sf & SURF_TRANS33) falpha = 0.33f;
        else if (sf & SURF_TRANS66) falpha = 0.66f;
        if (sc->alpha < 1.0f) falpha = sc->alpha;
        const uint8_t base_alpha = (uint8_t)Q_clipf(falpha * 255.0f + 0.5f, 0.0f, 255.0f);
        const color_t base_col = COLOR_RGBA(255, 255, 255, base_alpha);

        vec3_t face_normal = { 0.0f, 0.0f, 1.0f };
        if (face->plane) {
            VectorCopy(face->plane->normal, face_normal);
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorInverse(face_normal);
            }
        }

        const bool has_lm = !world_fullbright && !sc->fullbright &&
                            vk_world.face_lms && vk_world.face_lms[fi].has_lightmap;
        uint32_t base_vflags = has_lm ? VK_WORLD_VERTEX_LIGHTMAPPED : VK_WORLD_VERTEX_FULLBRIGHT;
        if (sc->alphatest || (sf & SURF_ALPHATEST)) {
            base_vflags |= VK_WORLD_VERTEX_ALPHATEST;
        }
        if ((sf & SURF_WARP) && !sc->has_tcmod_turb) {
            base_vflags |= VK_WORLD_VERTEX_WARP;
        }
        if (sf & SURF_FLOWING) {
            base_vflags |= VK_WORLD_VERTEX_FLOWING;
        }
        if (vk_world.reflect_active &&
            (sc->mirror || Q_stristr(face->texinfo->name, "mirror") ||
             Q_stristr(face->texinfo->name, "reflect"))) {
            base_vflags |= VK_WORLD_VERTEX_REFLECT;
        }
        if (VK_World_SurfaceUsesIntensity(bsp, face)) {
            base_vflags |= VK_WORLD_VERTEX_INTENSITY;
        }

        const msurfedge_t *se = face->firstsurfedge;
        const int nv = face->numsurfedges;
        const uint32_t fverts = (uint32_t)(nv - 2) * 3u;

        // Build base fan into dst[base_first..base_first+fverts)
        const uint32_t base_first = out_v;
        if (!sc->nodiffuse && base_set) {
            uint32_t vi0 = VK_World_SurfEdgeVertexIndex(bsp, &se[0]);
            const mvertex_t *mv0 = &bsp->vertices[vi0];
            float bu0 = (float)(((double)mv0->point[0] * face->texinfo->axis[0][0] +
                                 (double)mv0->point[1] * face->texinfo->axis[0][1] +
                                 (double)mv0->point[2] * face->texinfo->axis[0][2] +
                                 face->texinfo->offset[0]) * inv_tex_w);
            float bv0 = (float)(((double)mv0->point[0] * face->texinfo->axis[1][0] +
                                 (double)mv0->point[1] * face->texinfo->axis[1][1] +
                                 (double)mv0->point[2] * face->texinfo->axis[1][2] +
                                 face->texinfo->offset[1]) * inv_tex_h);
            float u0, v0;
            Kmq2Script_EvalUV(sc, time_sec, bu0, bv0, &u0, &v0);
            vec2_t lm0 = { fallback_lm, fallback_lm };
            if (has_lm) VK_World_GetFaceLightmapUV(face, mv0->point, lm0);

            for (int t = 1; t + 1 < nv; ++t) {
                uint32_t vi1 = VK_World_SurfEdgeVertexIndex(bsp, &se[t]);
                uint32_t vi2 = VK_World_SurfEdgeVertexIndex(bsp, &se[t + 1]);
                const mvertex_t *tri_mv[3] = { mv0, &bsp->vertices[vi1], &bsp->vertices[vi2] };
                for (int c = 0; c < 3; ++c) {
                    vk_world_vertex_t *wv = &dst[out_v++];
                    VectorCopy(tri_mv[c]->point, wv->pos);
                    if (c == 0) {
                        wv->uv[0] = u0;
                        wv->uv[1] = v0;
                        wv->lm_uv[0] = lm0[0];
                        wv->lm_uv[1] = lm0[1];
                    } else {
                        float bu = (float)(((double)tri_mv[c]->point[0] * face->texinfo->axis[0][0] +
                                            (double)tri_mv[c]->point[1] * face->texinfo->axis[0][1] +
                                            (double)tri_mv[c]->point[2] * face->texinfo->axis[0][2] +
                                            face->texinfo->offset[0]) * inv_tex_w);
                        float bv = (float)(((double)tri_mv[c]->point[0] * face->texinfo->axis[1][0] +
                                            (double)tri_mv[c]->point[1] * face->texinfo->axis[1][1] +
                                            (double)tri_mv[c]->point[2] * face->texinfo->axis[1][2] +
                                            face->texinfo->offset[1]) * inv_tex_h);
                        Kmq2Script_EvalUV(sc, time_sec, bu, bv, &wv->uv[0], &wv->uv[1]);
                        vec2_t lm = { fallback_lm, fallback_lm };
                        if (has_lm) VK_World_GetFaceLightmapUV(face, tri_mv[c]->point, lm);
                        wv->lm_uv[0] = lm[0];
                        wv->lm_uv[1] = lm[1];
                    }
                    wv->color = base_col.u32;
                    VectorCopy(face_normal, wv->normal);
                    wv->flags = base_vflags;
                }
            }
            const bool use_alpha_blend = sc->blend_alpha || sc->alpha < 1.0f ||
                                         (sc->mirror && vk_world.reflect_active) ||
                                         (sf & SURF_TRANS_MASK) != 0;
            vk_world_script_pipe_t pkind = sc->blend_add
                ? VK_WORLD_SCRIPT_PIPE_ADD
                : use_alpha_blend
                ? VK_WORLD_SCRIPT_PIPE_ALPHA
                : (sc->twosided || (base_vflags & VK_WORLD_VERTEX_ALPHATEST))
                ? VK_WORLD_SCRIPT_PIPE_CUTOUT
                : VK_WORLD_SCRIPT_PIPE_OPAQUE;
            vk_world.script_draws[pass_idx][draw_count++] = (vk_world_script_draw_t){
                .first_vertex = base_first,
                .vertex_count = fverts,
                .descriptor_set = base_set,
                .pipe_kind = pkind,
                .depth_bias = (pkind == VK_WORLD_SCRIPT_PIPE_ALPHA ||
                               pkind == VK_WORLD_SCRIPT_PIPE_ADD),
                .reflect_opaque = !alpha_pass,
            };
        }

        // Helper to source transformed vertices for overlay passes
        const bool have_base_copy = (!sc->nodiffuse && base_set != VK_NULL_HANDLE);

        // Detail texture mod2x overlay
        if (ms->detail_set) {
            const uint32_t d_first = out_v;
            if (have_base_copy) {
                for (uint32_t j = 0; j < fverts; ++j) {
                    vk_world_vertex_t v = dst[base_first + j];
                    v.uv[0] *= sc->detail_scale[0];
                    v.uv[1] *= sc->detail_scale[1];
                    v.color = COLOR_WHITE.u32;
                    v.flags = VK_WORLD_VERTEX_FULLBRIGHT;
                    dst[out_v++] = v;
                }
            } else {
                uint32_t vi0 = VK_World_SurfEdgeVertexIndex(bsp, &se[0]);
                const mvertex_t *mv0 = &bsp->vertices[vi0];
                for (int t = 1; t + 1 < nv; ++t) {
                    const mvertex_t *tri_mv[3] = {
                        mv0,
                        &bsp->vertices[VK_World_SurfEdgeVertexIndex(bsp, &se[t])],
                        &bsp->vertices[VK_World_SurfEdgeVertexIndex(bsp, &se[t + 1])]
                    };
                    for (int c = 0; c < 3; ++c) {
                        vk_world_vertex_t *wv = &dst[out_v++];
                        VectorCopy(tri_mv[c]->point, wv->pos);
                        float bu = (float)(((double)tri_mv[c]->point[0] * face->texinfo->axis[0][0] +
                                            (double)tri_mv[c]->point[1] * face->texinfo->axis[0][1] +
                                            (double)tri_mv[c]->point[2] * face->texinfo->axis[0][2] +
                                            face->texinfo->offset[0]) * inv_tex_w);
                        float bv = (float)(((double)tri_mv[c]->point[0] * face->texinfo->axis[1][0] +
                                            (double)tri_mv[c]->point[1] * face->texinfo->axis[1][1] +
                                            (double)tri_mv[c]->point[2] * face->texinfo->axis[1][2] +
                                            face->texinfo->offset[1]) * inv_tex_h);
                        float u, v;
                        Kmq2Script_EvalUV(sc, time_sec, bu, bv, &u, &v);
                        wv->uv[0] = u * sc->detail_scale[0];
                        wv->uv[1] = v * sc->detail_scale[1];
                        wv->lm_uv[0] = fallback_lm;
                        wv->lm_uv[1] = fallback_lm;
                        wv->color = COLOR_WHITE.u32;
                        VectorCopy(face_normal, wv->normal);
                        wv->flags = VK_WORLD_VERTEX_FULLBRIGHT;
                    }
                }
            }
            vk_world.script_draws[pass_idx][draw_count++] = (vk_world_script_draw_t){
                .first_vertex = d_first,
                .vertex_count = fverts,
                .descriptor_set = ms->detail_set,
                .pipe_kind = VK_WORLD_SCRIPT_PIPE_MOD2X,
                .depth_bias = true,
                .reflect_opaque = false,
            };
        }

        // Glow additive overlay
        if (ms->glow_set) {
            float gw = Kmq2Script_EvalWave(&sc->glow_wave, time_sec);
            byte gc = (byte)Q_clip((int)(gw * 255.0f + 0.5f), 0, 255);
            if (gc > 0) {
                const color_t gcol = COLOR_RGBA(gc, gc, gc, 255);
                const uint32_t g_first = out_v;
                if (have_base_copy) {
                    for (uint32_t j = 0; j < fverts; ++j) {
                        vk_world_vertex_t v = dst[base_first + j];
                        v.color = gcol.u32;
                        v.flags = VK_WORLD_VERTEX_FULLBRIGHT;
                        dst[out_v++] = v;
                    }
                } else {
                    uint32_t vi0 = VK_World_SurfEdgeVertexIndex(bsp, &se[0]);
                    const mvertex_t *mv0 = &bsp->vertices[vi0];
                    for (int t = 1; t + 1 < nv; ++t) {
                        const mvertex_t *tri_mv[3] = {
                            mv0,
                            &bsp->vertices[VK_World_SurfEdgeVertexIndex(bsp, &se[t])],
                            &bsp->vertices[VK_World_SurfEdgeVertexIndex(bsp, &se[t + 1])]
                        };
                        for (int c = 0; c < 3; ++c) {
                            vk_world_vertex_t *wv = &dst[out_v++];
                            VectorCopy(tri_mv[c]->point, wv->pos);
                            float bu = (float)(((double)tri_mv[c]->point[0] * face->texinfo->axis[0][0] +
                                                (double)tri_mv[c]->point[1] * face->texinfo->axis[0][1] +
                                                (double)tri_mv[c]->point[2] * face->texinfo->axis[0][2] +
                                                face->texinfo->offset[0]) * inv_tex_w);
                            float bv = (float)(((double)tri_mv[c]->point[0] * face->texinfo->axis[1][0] +
                                                (double)tri_mv[c]->point[1] * face->texinfo->axis[1][1] +
                                                (double)tri_mv[c]->point[2] * face->texinfo->axis[1][2] +
                                                face->texinfo->offset[1]) * inv_tex_h);
                            Kmq2Script_EvalUV(sc, time_sec, bu, bv, &wv->uv[0], &wv->uv[1]);
                            wv->lm_uv[0] = fallback_lm;
                            wv->lm_uv[1] = fallback_lm;
                            wv->color = gcol.u32;
                            VectorCopy(face_normal, wv->normal);
                            wv->flags = VK_WORLD_VERTEX_FULLBRIGHT;
                        }
                    }
                }
                vk_world.script_draws[pass_idx][draw_count++] = (vk_world_script_draw_t){
                    .first_vertex = g_first,
                    .vertex_count = fverts,
                    .descriptor_set = ms->glow_set,
                    .pipe_kind = VK_WORLD_SCRIPT_PIPE_ADD,
                    .depth_bias = true,
                    .reflect_opaque = false,
                };
            }
        }

        // Spherical envmap overlay
        if (sc->envmap > 0.0f && ms->env_set) {
            byte ea = (byte)Q_clip((int)(sc->envmap * (float)base_alpha + 0.5f), 0, 255);
            if (ea > 0) {
                const color_t ecol = COLOR_RGBA(255, 255, 255, ea);
                const uint32_t e_first = out_v;
                uint32_t vi0 = VK_World_SurfEdgeVertexIndex(bsp, &se[0]);
                const mvertex_t *mv0 = &bsp->vertices[vi0];
                for (int t = 1; t + 1 < nv; ++t) {
                    const mvertex_t *tri_mv[3] = {
                        mv0,
                        &bsp->vertices[VK_World_SurfEdgeVertexIndex(bsp, &se[t])],
                        &bsp->vertices[VK_World_SurfEdgeVertexIndex(bsp, &se[t + 1])]
                    };
                    for (int c = 0; c < 3; ++c) {
                        vk_world_vertex_t *wv = &dst[out_v++];
                        VectorCopy(tri_mv[c]->point, wv->pos);
                        vec3_t u, refl;
                        VectorSubtract(wv->pos, fd->vieworg, u);
                        if (VectorNormalize(u) < 1e-4f) {
                            VectorCopy(cam_fwd, u);
                        }
                        float ndotu = DotProduct(face_normal, u);
                        VectorMA(u, -2.0f * ndotu, face_normal, refl);
                        float rx = DotProduct(refl, cam_right);
                        float ry = DotProduct(refl, cam_up);
                        float rz = -DotProduct(refl, cam_fwd);
                        float m = 2.0f * sqrtf(rx * rx + ry * ry + (rz + 1.0f) * (rz + 1.0f));
                        if (m < 1e-4f) m = 1e-4f;
                        wv->uv[0] = rx / m + 0.5f;
                        wv->uv[1] = 0.5f - ry / m;
                        wv->lm_uv[0] = fallback_lm;
                        wv->lm_uv[1] = fallback_lm;
                        wv->color = ecol.u32;
                        VectorCopy(face_normal, wv->normal);
                        wv->flags = VK_WORLD_VERTEX_FULLBRIGHT;
                    }
                }
                vk_world.script_draws[pass_idx][draw_count++] = (vk_world_script_draw_t){
                    .first_vertex = e_first,
                    .vertex_count = fverts,
                    .descriptor_set = ms->env_set,
                    .pipe_kind = VK_WORLD_SCRIPT_PIPE_ALPHA,
                    .depth_bias = true,
                    .reflect_opaque = !alpha_pass && (sc->nodiffuse || sc->envmap >= 0.5f),
                };
            }
        }
    }

    vk_world.script_draw_count[pass_idx] = draw_count;
    vk_world.script_built_frame[pass_idx] = vk_world.drawframe;
    return (out_v > 0) ? draw_count : 0;
}

static void VK_World_RecordScripted(VkCommandBuffer cmd, const VkExtent2D *extent,
                                    VkDescriptorSet scene_descriptor_set, bool alpha_pass)
{
    if (!VK_World_CanRecord(extent)) {
        return;
    }
    const uint32_t draw_count = VK_World_PrepareScripted(alpha_pass);
    if (draw_count == 0) {
        return;
    }

    const int pass_idx = alpha_pass ? 1 : 0;
    const uint32_t slot = vk_world.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT;
    VkBuffer world_buffers[2];
    if (!VK_World_BindFrame(cmd, extent, scene_descriptor_set, world_buffers)) {
        return;
    }
    const vk_world_frame_buffer_t *fb = VK_World_CurrentFrameBuffer();
    VkBuffer script_vbs[2] = { vk_world.script_buffers[pass_idx][slot].vertex_buffer, fb->vertex_buffer };
    VkDeviceSize script_ofs[2] = { 0, 0 };
    vkCmdBindVertexBuffers(cmd, 0, 2, script_vbs, script_ofs);

    const int shadow_spec = VK_Shadow_ActiveFilterSpec();
    const VkPipeline opaque_pipe =
        (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
         vk_world.pipeline_opaque_spec[shadow_spec])
        ? vk_world.pipeline_opaque_spec[shadow_spec] : vk_world.pipeline_opaque;
    const VkPipeline cutout_pipe =
        (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
         vk_world.pipeline_cutout_spec[shadow_spec])
        ? vk_world.pipeline_cutout_spec[shadow_spec] : vk_world.pipeline_cutout;
    const VkPipeline alpha_pipe =
        (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
         vk_world.pipeline_alpha_spec[shadow_spec])
        ? vk_world.pipeline_alpha_spec[shadow_spec] : vk_world.pipeline_alpha;

    VkPipeline bound_pipe = VK_NULL_HANDLE;
    VkDescriptorSet bound_set = VK_NULL_HANDLE;
    for (uint32_t d = 0; d < draw_count; ++d) {
        const vk_world_script_draw_t *dr = &vk_world.script_draws[pass_idx][d];
        VkPipeline raw_pipe = VK_NULL_HANDLE;
        switch (dr->pipe_kind) {
        case VK_WORLD_SCRIPT_PIPE_OPAQUE: raw_pipe = opaque_pipe; break;
        case VK_WORLD_SCRIPT_PIPE_CUTOUT: raw_pipe = cutout_pipe; break;
        case VK_WORLD_SCRIPT_PIPE_ALPHA:  raw_pipe = alpha_pipe; break;
        case VK_WORLD_SCRIPT_PIPE_ADD:    raw_pipe = vk_world.pipeline_script_add; break;
        case VK_WORLD_SCRIPT_PIPE_MOD2X:  raw_pipe = vk_world.pipeline_script_mod2x; break;
        }
        VkPipeline target_pipe = VK_SelectScenePipeline(vk_world.ctx, raw_pipe);
        if (!target_pipe || !dr->descriptor_set) {
            continue;
        }
        if (target_pipe != bound_pipe) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
            bound_pipe = target_pipe;
            if (dr->depth_bias) {
                vkCmdSetDepthBias(cmd, -1.0f, 0.0f, -0.5f);
            }
        }
        if (dr->descriptor_set != bound_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.pipeline_layout, 0, 1,
                                    &dr->descriptor_set, 0, NULL);
            bound_set = dr->descriptor_set;
        }
        vkCmdDraw(cmd, dr->vertex_count, 1, dr->first_vertex, 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, dr->vertex_count, 0);
    }
}

void VK_World_RecordAlpha(VkCommandBuffer cmd, const VkExtent2D *extent,
                          VkDescriptorSet scene_descriptor_set)
{
    VK_World_RecordAlphaEx(cmd, extent, scene_descriptor_set, false);
}

void VK_World_RecordAlphaEx(VkCommandBuffer cmd, const VkExtent2D *extent,
                            VkDescriptorSet scene_descriptor_set,
                            bool skip_liquids)
{
    if (!VK_World_CanRecord(extent) ||
        (!vk_world.alpha_run_count && !vk_world.script_has_alpha_faces)) {
        return;
    }

    if (vk_world.alpha_run_count) {
    VkBuffer world_buffers[2];
    if (!VK_World_BindFrame(cmd, extent, scene_descriptor_set, world_buffers)) {
        return;
    }

    const bool use_zfix = vk_zfix && vk_zfix->integer != 0;
    vkCmdSetDepthBias(cmd, use_zfix ? -1.0f : 0.0f, 0.0f, use_zfix ? -0.5f : 0.0f);

    const bool lightmap_debug = vk_r_lightmap && vk_r_lightmap->integer &&
        !VK_World_Fullbright() && vk_world.pipeline_lightmap_debug_alpha;
    const int shadow_spec = VK_Shadow_ActiveFilterSpec();
    const VkPipeline alpha_general_pipeline =
        (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
         vk_world.pipeline_alpha_spec[shadow_spec])
        ? vk_world.pipeline_alpha_spec[shadow_spec]
        : vk_world.pipeline_alpha;
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    /* Draw refractive/warping liquids first so transparent glass/grates/force
     * fields drawn in pass 1 composite cleanly over the refracted water. */
    for (int alpha_stage = skip_liquids ? 1 : 0; alpha_stage < 2; ++alpha_stage) {
      for (uint32_t i = 0; i < vk_world.alpha_run_count; ++i) {
        const vk_world_draw_run_t *run = &vk_world.alpha_runs[i];
        if (!run->index_count || !run->descriptor_set) {
            continue;
        }
        const bool is_warp_run = (run->vertex_flags & VK_WORLD_VERTEX_WARP) != 0;
        const bool is_opaque_warp = is_warp_run && !(run->flags & VK_WORLD_BATCH_ALPHA);
        if ((alpha_stage == 0 && !is_warp_run) ||
            (alpha_stage == 1 && is_warp_run)) {
            continue;
        }
        if (is_warp_run && !vk_world.liquid_pipes_attempted) {
            VK_World_EnsureLiquidPipelines();
        }
        const bool batch_lightmap_debug = lightmap_debug &&
            (run->vertex_flags & VK_WORLD_VERTEX_LIGHTMAPPED) != 0;
        const VkPipeline liquid_opaque_pipeline =
            (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
             vk_world.pipeline_liquid_opaque_spec[shadow_spec])
            ? vk_world.pipeline_liquid_opaque_spec[shadow_spec]
            : vk_world.pipeline_liquid_opaque;
        const VkPipeline liquid_alpha_pipeline =
            (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
             vk_world.pipeline_liquid_alpha_spec[shadow_spec])
            ? vk_world.pipeline_liquid_alpha_spec[shadow_spec]
            : vk_world.pipeline_liquid_alpha;
        const VkPipeline target_pipeline = VK_SelectScenePipeline(
            vk_world.ctx, batch_lightmap_debug
                ? vk_world.pipeline_lightmap_debug_alpha
                : (is_opaque_warp && liquid_opaque_pipeline)
                ? liquid_opaque_pipeline
                : (is_warp_run && liquid_alpha_pipeline)
                ? liquid_alpha_pipeline
                : alpha_general_pipeline);
        if (target_pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              target_pipeline);
            bound_pipeline = target_pipeline;
        }
        if (run->descriptor_set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_world.pipeline_layout, 0, 1,
                                    &run->descriptor_set, 0, NULL);
            last_set = run->descriptor_set;
        }
        vkCmdDrawIndexed(cmd, run->index_count, 1, run->first_index, 0, 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_WORLD, 0, run->index_count);
      }
    }
    }

    if (vk_world.script_has_alpha_faces) {
        VK_World_RecordScripted(cmd, extent, scene_descriptor_set, true);
    }
}

bool VK_World_UsesRefraction(void)
{
    const float legacy_refract = vk_warp_refraction ? vk_warp_refraction->value : 0.1f;
    if (!vk_world.frame_active || !vk_world.frame_has_trans_warp ||
        (vk_shaders && vk_shaders->integer == 0) ||
        !R_Liquids_RefractionActive(legacy_refract) || !vk_world.ctx ||
        !vk_world.ctx->frame_count) {
        return false;
    }
    const vk_frame_context_t *frame =
        &vk_world.ctx->frames[vk_world.ctx->current_frame];
    return (frame->liquid_scene_image && frame->liquid_scene_descriptor_set) ||
           (frame->linear_scene_copy_image && frame->linear_scene_copy_descriptor_set);
}

bool VK_World_HasDeferredCausticVolumes(void)
{
    if (!vk_world.frame_active ||
        (vk_world.frame_caustic_volume_count <= 0 && R_Liquids_Banks()->info[0] <= 0.0f &&
         R_Liquids_Banks()->info[3] <= 0.0f) ||
        !R_Liquids_WantsMediumPass()) {
        return false;
    }
    if (!vk_world.pipeline_deferred_caustics && !vk_world.deferred_caustics_attempted &&
        vk_world.swapchain_ready && vk_world.ctx) {
        vk_world.deferred_caustics_attempted = true;
        (void)VK_World_CreateDeferredCausticsPipeline(vk_world.ctx);
    }
    return vk_world.pipeline_deferred_caustics != VK_NULL_HANDLE;
}

void VK_World_RecordDeferredCaustics(VkCommandBuffer cmd, const VkExtent2D *extent,
                                     VkDescriptorSet scene_descriptor_set)
{
    if (!cmd || !extent || !extent->width || !extent->height ||
        !vk_world.initialized || !vk_world.swapchain_ready ||
        !vk_world.pipeline_deferred_caustics || !scene_descriptor_set ||
        (vk_world.frame_caustic_volume_count <= 0 && R_Liquids_Banks()->info[0] <= 0.0f &&
         R_Liquids_Banks()->info[3] <= 0.0f)) {
        return;
    }
    VkPipeline target_pipe = VK_SelectScenePipeline(
        vk_world.ctx, vk_world.pipeline_deferred_caustics);
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!target_pipe || !shadow_set) {
        return;
    }
    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)extent->width,
        .height = (float)extent->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = *extent,
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 2, 1, &shadow_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 3, 1, &scene_descriptor_set, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

bool VK_World_HasLavaHeatHaze(void)
{
    if (!vk_world.frame_active ||
        !vk_world.frame_has_lava_haze ||
        !R_Liquids_WantsLavaHeatHaze()) {
        return false;
    }
    if (!vk_world.pipeline_lava_haze && !vk_world.lava_haze_attempted &&
        vk_world.swapchain_ready && vk_world.ctx) {
        vk_world.lava_haze_attempted = true;
        (void)VK_World_CreateLavaHeatHazePipeline(vk_world.ctx);
    }
    return vk_world.pipeline_lava_haze != VK_NULL_HANDLE;
}

void VK_World_RecordLavaHeatHaze(VkCommandBuffer cmd, const VkExtent2D *extent,
                                 VkDescriptorSet scene_descriptor_set)
{
    if (!cmd || !extent || !extent->width || !extent->height ||
        !vk_world.initialized || !vk_world.swapchain_ready ||
        !vk_world.pipeline_lava_haze || !scene_descriptor_set ||
        !vk_world.frame_has_lava_haze) {
        return;
    }
    VkPipeline target_pipe = VK_SelectScenePipeline(
        vk_world.ctx, vk_world.pipeline_lava_haze);
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!target_pipe || !shadow_set) {
        return;
    }
    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)extent->width,
        .height = (float)extent->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = *extent,
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 2, 1, &shadow_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 3, 1, &scene_descriptor_set, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

bool VK_World_HasVolComposite(void)
{
    if (!vk_world.initialized || !vk_world.swapchain_ready || !vk_world.frame_active) {
        return false;
    }
    if (!vk_world.pipeline_vol_composite && !vk_world.vol_composite_attempted && vk_world.ctx) {
        vk_world.vol_composite_attempted = true;
        (void)VK_World_CreateVolCompositePipeline(vk_world.ctx);
    }
    return vk_world.pipeline_vol_composite != VK_NULL_HANDLE;
}

void VK_World_RecordVolComposite(VkCommandBuffer cmd, const VkExtent2D *extent,
                                 VkDescriptorSet scene_descriptor_set)
{
    if (!cmd || !extent || !extent->width || !extent->height ||
        !vk_world.initialized || !vk_world.swapchain_ready ||
        !vk_world.pipeline_vol_composite || !scene_descriptor_set) {
        return;
    }
    VkPipeline target_pipe = VK_SelectScenePipeline(
        vk_world.ctx, vk_world.pipeline_vol_composite);
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!target_pipe || !shadow_set) {
        return;
    }
    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)extent->width,
        .height = (float)extent->height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = *extent,
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipe);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 2, 1, &shadow_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_world.pipeline_layout, 3, 1, &scene_descriptor_set, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void VK_World_Record(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_World_RecordOpaque(cmd, extent, VK_NULL_HANDLE);
    VK_World_RecordAlpha(cmd, extent, VK_NULL_HANDLE);
}

static void VK_World_LightPointInternal(const vec3_t origin, vec3_t light,
                                        bool apply_entity_adjust,
                                        bool include_dynamic_lights,
                                        bool *out_has_static_light);

void VK_World_LightPoint(const vec3_t origin, vec3_t light)
{
    VK_World_LightPointInternal(origin, light, true, true, NULL);
}

// Mirrors GL_R_LightPoint when per-pixel dynamic lighting is active: applies
// static lightgrid/lightmap + entity modulate/brightness/saturation without
// baking dynamic lights on the CPU (preventing double-counted dlights on GPU-lit
// Enhanced FX & decals).
void VK_World_LightPointStatic(const vec3_t origin, vec3_t light)
{
    VK_World_LightPointInternal(origin, light, true, false, NULL);
}

// include_dynamic_lights=true produces a complete CPU result with dynamic
// lights and the entity modulate applied.
// include_dynamic_lights=false produces unmodulated static light for entity
// vertex colors; the entity shader applies dynamic lights and the entity
// modulate so values above 1.0 survive the UNORM vertex encoding.
void VK_World_LightPointEx(const vec3_t origin, vec3_t light,
                           bool include_dynamic_lights,
                           bool *out_has_static_light)
{
    VK_World_LightPointInternal(origin, light, include_dynamic_lights,
                                include_dynamic_lights, out_has_static_light);
}

static void VK_World_EnsureBmodelEntCache(const bsp_t *bsp)
{
    const refdef_t *fd = vk_world.current_fd;
    if (!fd || !fd->entities || fd->num_entities <= 0) {
        vk_world.bmodel_ent_count = 0;
        vk_world.bmodel_ent_overflow = false;
        vk_world.bmodel_ent_drawframe = vk_world.drawframe;
        vk_world.bmodel_ent_fd = fd;
        vk_world.bmodel_ent_ptr = fd ? fd->entities : NULL;
        vk_world.bmodel_ent_num_entities = fd ? fd->num_entities : 0;
        return;
    }

    if (vk_world.bmodel_ent_drawframe == vk_world.drawframe &&
        vk_world.bmodel_ent_fd == fd &&
        vk_world.bmodel_ent_ptr == fd->entities &&
        vk_world.bmodel_ent_num_entities == fd->num_entities) {
        return;
    }

    vk_world.bmodel_ent_drawframe = vk_world.drawframe;
    vk_world.bmodel_ent_fd = fd;
    vk_world.bmodel_ent_ptr = fd->entities;
    vk_world.bmodel_ent_num_entities = fd->num_entities;
    vk_world.bmodel_ent_count = 0;
    vk_world.bmodel_ent_overflow = false;

    for (int i = 0; i < fd->num_entities; i++) {
        const entity_t *ent = &fd->entities[i];
        const int model_index = ~ent->model;
        if (model_index < 1 || model_index >= bsp->nummodels)
            continue;
        if (!bsp->models[model_index].numfaces)
            continue;
        if (vk_world.bmodel_ent_count < MAX_ENTITIES && i <= UINT16_MAX) {
            vk_world.bmodel_ent_indices[vk_world.bmodel_ent_count++] = (uint16_t)i;
        } else {
            vk_world.bmodel_ent_overflow = true;
            break;
        }
    }
}

static void VK_World_TraceBmodelsLightPoint(const bsp_t *bsp, const vec3_t origin,
                                            const vec3_t end, int nolm_mask,
                                            lightpoint_t *point)
{
    if (!vk_world.current_fd || !vk_world.current_fd->entities) {
        return;
    }

    VK_World_EnsureBmodelEntCache(bsp);
    const entity_t *entities = vk_world.current_fd->entities;
    const int count = vk_world.bmodel_ent_overflow
        ? vk_world.current_fd->num_entities
        : vk_world.bmodel_ent_count;

    for (int idx = 0; idx < count; idx++) {
        const int i = vk_world.bmodel_ent_overflow ? idx : (int)vk_world.bmodel_ent_indices[idx];
        const entity_t *ent = &entities[i];
        const int model_index = ~ent->model;
        if (model_index < 1 || model_index >= bsp->nummodels) {
            continue;
        }

        const mmodel_t *model = &bsp->models[model_index];
        if (!model->numfaces) {
            continue;
        }

        const vec_t *angles = NULL;
        if (!VectorEmpty(ent->angles)) {
            if (fabsf(origin[0] - ent->origin[0]) > model->radius ||
                fabsf(origin[1] - ent->origin[1]) > model->radius) {
                continue;
            }
            angles = ent->angles;
        } else {
            vec3_t mins;
            vec3_t maxs;
            VectorAdd(model->mins, ent->origin, mins);
            VectorAdd(model->maxs, ent->origin, maxs);
            if (origin[0] < mins[0] || origin[0] > maxs[0] ||
                origin[1] < mins[1] || origin[1] > maxs[1]) {
                continue;
            }
        }

        lightpoint_t transformed;
        if (bsp->q1_data) {
            Q1_BSP_TransformedLightPoint(&transformed, origin, end,
                                         model->headnode, nolm_mask,
                                         ent->origin, angles);
        } else {
            BSP_TransformedLightPoint(&transformed, origin, end,
                                      model->headnode, nolm_mask,
                                      ent->origin, angles);
        }
        if (transformed.fraction < point->fraction) {
            *point = transformed;
        }
    }
}

static void VK_World_LightPointInternal(const vec3_t origin, vec3_t light,
                                        bool apply_entity_adjust,
                                        bool include_dynamic_lights,
                                        bool *out_has_static_light)
{
    if (out_has_static_light) {
        *out_has_static_light = false;
    }
    if (!light)
        return;

    VectorSet(light, 1.0f, 1.0f, 1.0f);

    if (VK_World_Fullbright()) {
        return;
    }

    if (!origin || !vk_world.bsp) {
        return;
    }

    const bsp_t *bsp = vk_world.bsp;
    bool has_light = false;

    if (bsp->relight && bsp->relight->lightgrid.type != RLIT_LG_NONE &&
        (!vk_r_lightgrid || vk_r_lightgrid->integer)) {
        // Frame zero with no refdef is a real query during effects setup.
        if (!vk_world.relight_weights_valid ||
            vk_world.relight_weights_drawframe != vk_world.drawframe ||
            vk_world.relight_weights_fd != vk_world.current_fd) {
            for (int s = 0; s < MAX_LIGHTSTYLES; s++) {
                vk_world.relight_weights[s] = VK_World_LightStyleWhite((byte)s);
            }
            vk_world.relight_weights_valid = true;
            vk_world.relight_weights_drawframe = vk_world.drawframe;
            vk_world.relight_weights_fd = vk_world.current_fd;
        }
        vec3_t raw_amb;
        if (RLIT_SampleLightgrid(bsp->relight, origin, vk_world.relight_weights,
                                 MAX_LIGHTSTYLES, raw_amb, NULL, NULL)) {
            int shift = VK_World_LightmapShift();
            float shift_scale = (shift > 0) ? (float)(1 << shift)
                              : (shift < 0) ? (1.0f / (float)(1 << -shift))
                              : 1.0f;
            VectorScale(raw_amb, shift_scale, light);
            if (!bsp->relight->lightgrid.is_hdr) {
                int cap = VK_World_LightmapCap();
                if (cap < 255) {
                    float fcap = (float)cap;
                    light[0] = min(light[0], fcap);
                    light[1] = min(light[1], fcap);
                    light[2] = min(light[2], fcap);
                }
            }
            VK_World_AdjustLightColor(light);
            if (apply_entity_adjust) {
                VK_World_AdjustEntityLightColor(light);
            }
            has_light = true;
        }
    }

    if (!has_light && bsp->lightgrid.numleafs &&
        (!vk_r_lightgrid || vk_r_lightgrid->integer)) {
        vec3_t point = {
            (origin[0] - bsp->lightgrid.mins[0]) * bsp->lightgrid.scale[0],
            (origin[1] - bsp->lightgrid.mins[1]) * bsp->lightgrid.scale[1],
            (origin[2] - bsp->lightgrid.mins[2]) * bsp->lightgrid.scale[2],
        };

        uint32_t point_i[3];
        uint32_t point_next[3];
        bool valid_grid_point = true;
        for (int axis = 0; axis < 3; axis++) {
            if (!isfinite(point[axis]) || !bsp->lightgrid.size[axis] ||
                point[axis] < 0.0f ||
                point[axis] > (float)(bsp->lightgrid.size[axis] - 1)) {
                valid_grid_point = false;
                break;
            }
            point_i[axis] = (uint32_t)floorf(point[axis]);
            point_next[axis] =
                min(point_i[axis] + 1, bsp->lightgrid.size[axis] - 1);
        }

        if (valid_grid_point) {
            vec3_t samples[8];
            vec3_t avg;
            int mask = 0;
            int numsamples = 0;
            VectorClear(avg);

            for (int i = 0; i < 8; i++) {
                uint32_t p[3] = {
                    (i & BIT(0)) ? point_next[0] : point_i[0],
                    (i & BIT(1)) ? point_next[1] : point_i[1],
                    (i & BIT(2)) ? point_next[2] : point_i[2],
                };

                const lightgrid_sample_t *s =
                    BSP_LookupLightgrid(&bsp->lightgrid, p);
                if (!s || s->style == LIGHTGRID_STYLE_OCCLUDED)
                    continue;

                VectorClear(samples[i]);
                if (s->style != LIGHTGRID_STYLE_UNLIT) {
                    for (int style_count = 0;
                         style_count < (int)bsp->lightgrid.numstyles &&
                         s->style < LIGHTGRID_STYLE_UNLIT;
                         style_count++, s++) {
                        vec3_t shifted;
                        VK_World_ShiftLightmapBytes(s->rgb, shifted);
                        VectorMA(samples[i], VK_World_LightStyleWhite(s->style),
                                 shifted, samples[i]);
                    }
                }

                mask |= BIT(i);
                VectorAdd(avg, samples[i], avg);
                numsamples++;
            }

            if (mask) {
                has_light = true;
                if (mask != 255) {
                    VectorScale(avg, 1.0f / max(numsamples, 1), avg);
                    for (int i = 0; i < 8; i++) {
                        if (!(mask & BIT(i))) {
                            VectorCopy(avg, samples[i]);
                        }
                    }
                }

                float fx = point[0] - point_i[0];
                float fy = point[1] - point_i[1];
                float fz = point[2] - point_i[2];
                float bx = 1.0f - fx;
                float by = 1.0f - fy;
                float bz = 1.0f - fz;
                vec3_t lerp_x[4];
                vec3_t lerp_y[2];

                LerpVector2(samples[0], samples[1], bx, fx, lerp_x[0]);
                LerpVector2(samples[2], samples[3], bx, fx, lerp_x[1]);
                LerpVector2(samples[4], samples[5], bx, fx, lerp_x[2]);
                LerpVector2(samples[6], samples[7], bx, fx, lerp_x[3]);

                LerpVector2(lerp_x[0], lerp_x[1], by, fy, lerp_y[0]);
                LerpVector2(lerp_x[2], lerp_x[3], by, fy, lerp_y[1]);

                LerpVector2(lerp_y[0], lerp_y[1], bz, fz, light);
                VK_World_AdjustLightColor(light);
                if (apply_entity_adjust) {
                    VK_World_AdjustEntityLightColor(light);
                }
            }
        }
    }

    if (!has_light && bsp->lightmap) {
        vec3_t end = { origin[0], origin[1], origin[2] - 8192.0f };
        int nolm_mask = (bsp->has_bspx ? SURF_NOLM_MASK_REMASTER : SURF_NOLM_MASK_DEFAULT) |
                        SURF_TRANS_MASK;
        lightpoint_t point = { 0 };
        if (bsp->q1_data) {
            Q1_BSP_LightPoint(&point, origin, end, bsp->nodes, nolm_mask);
        } else {
            BSP_LightPoint(&point, origin, end, bsp->nodes, nolm_mask);
        }
        // The moving brush below a Blendo actor receives its shadow, but
        // the static world below it supplies the actual model light.
        const bool blendo = Com_GameIsBlendo() && !bsp->relight;
        const lightpoint_t world_point = point;
        VK_World_TraceBmodelsLightPoint(bsp, origin, end, nolm_mask, &point);
        vk_world.last_ground_drawframe = vk_world.drawframe;
        VectorCopy(origin, vk_world.last_ground_origin);
        vk_world.last_ground_point = point;
        vk_world.last_ground_valid = true;
        if (blendo) {
            point = world_point;
            point.s = floorf(point.s);
            point.t = floorf(point.t);
            VectorClear(light);
            has_light = true;
        }
        if (point.surf && VK_World_SampleFaceLightmap(point.surf, point.s, point.t, light)) {
            if (apply_entity_adjust) {
                VK_World_AdjustEntityLightColor(light);
            }
            has_light = true;
        }
    }

    if (!has_light && bsp->relight &&
        RLIT_SampleReflectionProbes(bsp->relight, origin, light, NULL)) {
        has_light = true;
    }

    if (!has_light) {
        // GL_LightPoint uses white whenever no static receiver is found.
        // Its fallback bypasses GL_AdjustColor(), including the entity
        // modulation. The entity submission marks that exceptional source
        // value so the native fragment path preserves the same contract.
        VectorSet(light, 1.0f, 1.0f, 1.0f);
    }

    if (out_has_static_light) {
        *out_has_static_light = has_light;
    }

    if (include_dynamic_lights && (!vk_gl_dynamic || vk_gl_dynamic->integer)) {
        VK_World_AddDynamicLightsAtPoint(origin, light);
    }
    VK_World_ClampLight(light);
}

bool VK_World_GroundPoint(const vec3_t origin, lightpoint_t *out_point)
{
    if (!out_point) {
        return false;
    }

    memset(out_point, 0, sizeof(*out_point));
    const bsp_t *bsp = vk_world.bsp;
    if (!origin || !bsp || !bsp->nodes) {
        return false;
    }

    // Reuse the identical downward trace computed moments earlier by
    // VK_World_LightPointEx for the same entity in the current frame.
    if (vk_world.last_ground_valid &&
        vk_world.last_ground_drawframe == vk_world.drawframe &&
        VectorCompare(origin, vk_world.last_ground_origin)) {
        *out_point = vk_world.last_ground_point;
        return out_point->surf != NULL;
    }

    vec3_t end = { origin[0], origin[1], origin[2] - 8192.0f };
    int nolm_mask = (bsp->has_bspx ? SURF_NOLM_MASK_REMASTER : SURF_NOLM_MASK_DEFAULT) |
                    SURF_TRANS_MASK;
    lightpoint_t point;
    if (bsp->q1_data) {
        Q1_BSP_LightPoint(&point, origin, end, bsp->nodes, nolm_mask);
    } else {
        BSP_LightPoint(&point, origin, end, bsp->nodes, nolm_mask);
    }

    VK_World_TraceBmodelsLightPoint(bsp, origin, end, nolm_mask, &point);

    if (!point.surf) {
        return false;
    }

    *out_point = point;
    return true;
}

VkDescriptorSet VK_World_GetLightmapDescriptorSet(void)
{
    return vk_world.lightmap_descriptor_set;
}

bool VK_World_GetFaceLightmapUV(const mface_t *face, const vec3_t point,
                                vec2_t out_uv)
{
    if (!out_uv) {
        return false;
    }

    if (!vk_world.bsp || !vk_world.face_lms ||
        vk_world.lightmap_atlas_size < 1) {
        out_uv[0] = 0.0f;
        out_uv[1] = 0.0f;
        return false;
    }

    out_uv[0] = 0.5f / (float)vk_world.lightmap_atlas_size;
    out_uv[1] = 0.5f / (float)vk_world.lightmap_atlas_size;

    if (!face || !point ||
        face < vk_world.bsp->faces ||
        face >= vk_world.bsp->faces + vk_world.bsp->numfaces) {
        return false;
    }

    int face_index = (int)(face - vk_world.bsp->faces);
    const vk_world_face_lightmap_t *face_lm = &vk_world.face_lms[face_index];
    if (!face_lm->has_lightmap || face_lm->width < 1 ||
        face_lm->height < 1) {
        return false;
    }

    float s = DotProduct(face->lm_axis[0], point) + face->lm_offset[0];
    float t = DotProduct(face->lm_axis[1], point) + face->lm_offset[1];

    s = max(0.0f, min((float)(face_lm->width - 1), s));
    t = max(0.0f, min((float)(face_lm->height - 1), t));

    out_uv[0] = ((float)face_lm->x + s + 0.5f) /
        (float)vk_world.lightmap_atlas_size;
    out_uv[1] = ((float)face_lm->y + t + 0.5f) /
        (float)vk_world.lightmap_atlas_size;
    return true;
}

bool VK_World_FaceIsAlphaCutout(const mface_t *face)
{
    if (!vk_world.bsp || !face || !face->texinfo ||
        (!vk_world.bsp->is_sin_rbsp && !vk_world.bsp->is_dk_bsp && !vk_world.bsp->is_anox_bsp)) {
        return false;
    }
    const surfflags_t sf = face->drawflags | face->texinfo->draw_flags;
    if (sf & (SURF_TRANS_MASK | SURF_SKY | SURF_NODRAW)) {
        return false;
    }
    int tex_index = (int)(face->texinfo - vk_world.bsp->texinfo);
    if (tex_index < 0 || tex_index >= vk_world.texinfo_cache_count || !vk_world.texinfo_handles) {
        return false;
    }
    qhandle_t handle = vk_world.texinfo_handles[tex_index];
    if (!handle && vk_world.texinfo_inv_sizes) {
        handle = VK_World_GetFaceTexture(vk_world.bsp, face, vk_world.texinfo_handles,
                                         vk_world.texinfo_inv_sizes);
    }
    return handle != 0 && VK_UI_IsImageTransparent(handle);
}

bool VK_World_GetFaceShadowMaterial(const mface_t *face,
                                    VkDescriptorSet *out_descriptor_set,
                                    vec2_t out_inv_size)
{
    if (out_descriptor_set) {
        *out_descriptor_set = VK_NULL_HANDLE;
    }
    if (out_inv_size) {
        out_inv_size[0] = 0.0f;
        out_inv_size[1] = 0.0f;
    }
    if (!vk_world.bsp || !face || !face->texinfo ||
        face < vk_world.bsp->faces ||
        face >= vk_world.bsp->faces + vk_world.bsp->numfaces) {
        return false;
    }

    int tex_index = (int)(face->texinfo - vk_world.bsp->texinfo);
    if (tex_index >= 0 && tex_index < vk_world.texinfo_cache_count &&
        vk_world.texinfo_handles && vk_world.texinfo_descriptor_sets &&
        vk_world.texinfo_inv_sizes) {
        VkDescriptorSet cached_set = vk_world.texinfo_descriptor_sets[tex_index];
        if (!cached_set) {
            qhandle_t handle = VK_World_GetFaceTexture(
                vk_world.bsp, face, vk_world.texinfo_handles,
                vk_world.texinfo_inv_sizes);
            if (handle) {
                cached_set = VK_UI_GetDescriptorSetForImage(handle);
                vk_world.texinfo_descriptor_sets[tex_index] = cached_set;
            }
        }
        if (!cached_set || vk_world.texinfo_inv_sizes[tex_index][0] <= 0.0f ||
            vk_world.texinfo_inv_sizes[tex_index][1] <= 0.0f) {
            return false;
        }
        if (out_descriptor_set) {
            *out_descriptor_set = cached_set;
        }
        if (out_inv_size) {
            const float n64_scale = (face->texinfo->draw_flags & SURF_N64_UV) ? 0.5f : 1.0f;
            out_inv_size[0] = vk_world.texinfo_inv_sizes[tex_index][0] * n64_scale;
            out_inv_size[1] = vk_world.texinfo_inv_sizes[tex_index][1] * n64_scale;
        }
        return true;
    }

    char path[MAX_QPATH];
    imageflags_t flags = IF_REPEAT;
    if (face->texinfo->draw_flags & SURF_WARP) {
        flags |= IF_TURBULENT;
    }
    if (Com_GameIsHeretic2() && (face->texinfo->c.flags & H2_SURF_ALPHA_TEXTURE)) {
        flags |= IF_TRANSPARENT;
    }
    const char *wal_ext = (vk_world.bsp && vk_world.bsp->is_sin_rbsp) ? ".swl"
                          : (vk_world.bsp && vk_world.bsp->is_sof_bsp) ? ".m32"
                          : Com_GameIsHeretic2() ? ".m8"
                          : Com_GameIsKingpin() ? ".tga" : ".wal";
    Q_concat(path, sizeof(path), "textures/", face->texinfo->name, wal_ext);
    qhandle_t handle = VK_UI_RegisterImage(path, IT_WALL, flags);
    VkDescriptorSet descriptor_set = VK_UI_GetDescriptorSetForImage(handle);
    if (!handle || !descriptor_set) {
        return false;
    }

    int width = 0;
    int height = 0;
    VK_UI_GetPicSize(&width, &height, handle);
    if (width < 1 || height < 1) {
        return false;
    }

    if (out_descriptor_set) {
        *out_descriptor_set = descriptor_set;
    }
    if (out_inv_size) {
        const float n64_scale = (face->texinfo->draw_flags & SURF_N64_UV) ? 0.5f : 1.0f;
        out_inv_size[0] = (1.0f / (float)width) * n64_scale;
        out_inv_size[1] = (1.0f / (float)height) * n64_scale;
    }
    return true;
}

const bsp_t *VK_World_GetBsp(void)
{
    return vk_world.bsp;
}

VkImageView VK_World_GetLightmapImageView(void)
{
    if (!vk_world.lightmap_handle) {
        return VK_NULL_HANDLE;
    }
    return VK_UI_GetImageView(vk_world.lightmap_handle);
}

bool VK_World_IsLightmapHdr(void)
{
    return vk_world.lightmap_is_hdr;
}

bool VK_World_GetRtSkyInfo(const refdef_t *fd, qhandle_t out_faces[6], float out_axis[3][4])
{
    if (out_axis) {
        memset(out_axis, 0, sizeof(float) * 12u);
        out_axis[0][0] = 1.0f;
        out_axis[1][1] = 1.0f;
        out_axis[2][2] = 1.0f;
        if (vk_world.sky_enabled && vk_world.sky_rotate != 0.0f) {
            vec3_t sky_matrix[3];
            const float degrees = (vk_world.sky_autorotate && fd)
                ? (fd->time * vk_world.sky_rotate)
                : vk_world.sky_rotate;
            SetupRotationMatrix(sky_matrix, vk_world.sky_axis, degrees);
            for (int row = 0; row < 3; ++row) {
                out_axis[row][0] = sky_matrix[row][0];
                out_axis[row][1] = sky_matrix[row][1];
                out_axis[row][2] = sky_matrix[row][2];
            }
        }
    }
    bool any = false;
    if (out_faces) {
        for (int i = 0; i < 6; ++i) {
            out_faces[i] = vk_world.sky_enabled ? vk_world.sky_images[i] : 0;
            if (out_faces[i] != 0) {
                any = true;
            }
        }
    }
    return vk_world.sky_enabled && any;
}

bool VK_World_GetRtFaceInfo(int face_index,
                            qhandle_t *out_tex_handle,
                            vec2_t out_inv_size,
                            uint32_t *out_vertex_flags,
                            uint8_t *out_liquid_kind)
{
    if (out_tex_handle) {
        *out_tex_handle = 0;
    }
    if (out_inv_size) {
        out_inv_size[0] = 1.0f / 64.0f;
        out_inv_size[1] = 1.0f / 64.0f;
    }
    if (out_vertex_flags) {
        *out_vertex_flags = 0;
    }
    if (out_liquid_kind) {
        *out_liquid_kind = 0;
    }
    if (!vk_world.bsp || !vk_world.face_infos ||
        face_index < 0 || (uint32_t)face_index >= vk_world.face_info_count) {
        return false;
    }
    const vk_world_face_info_t *fi = &vk_world.face_infos[face_index];
    if (fi->material_id == UINT32_MAX || fi->material_id >= vk_world.material_count) {
        return false;
    }
    const mface_t *face = &vk_world.bsp->faces[face_index];
    if (!face->texinfo) {
        return false;
    }
    qhandle_t h = vk_world.materials[fi->material_id].texture_handle;
    int tex_index = (int)(face->texinfo - vk_world.bsp->texinfo);
    if (tex_index >= 0 && tex_index < vk_world.texinfo_cache_count &&
        vk_world.texinfo_inv_sizes) {
        if (!h && vk_world.texinfo_handles) {
            h = vk_world.texinfo_handles[tex_index];
        }
        if (out_inv_size && vk_world.texinfo_inv_sizes[tex_index][0] > 0.0f &&
            vk_world.texinfo_inv_sizes[tex_index][1] > 0.0f) {
            const float n64_scale = (face->texinfo->draw_flags & SURF_N64_UV) ? 0.5f : 1.0f;
            out_inv_size[0] = vk_world.texinfo_inv_sizes[tex_index][0] * n64_scale;
            out_inv_size[1] = vk_world.texinfo_inv_sizes[tex_index][1] * n64_scale;
        }
    }
    if (out_tex_handle) {
        *out_tex_handle = h;
    }
    if (out_vertex_flags) {
        *out_vertex_flags = fi->vertex_flags;
    }
    if (out_liquid_kind) {
        *out_liquid_kind = fi->liquid_kind;
    }
    return true;
}

VkBuffer VK_World_GetStaticVertexBuffer(uint32_t *out_stride)
{
    if (out_stride) {
        *out_stride = (uint32_t)sizeof(vk_world_vertex_t);
    }
    return vk_world.vertex_buffer;
}

bool VK_World_GetFaceShadowGeometry(int face_index,
                                    uint32_t *out_first_vertex,
                                    uint32_t *out_num_verts)
{
    if (!vk_world.vertex_buffer || !vk_world.face_infos ||
        face_index < 0 || (uint32_t)face_index >= vk_world.face_info_count) {
        return false;
    }
    const vk_world_face_info_t *info = &vk_world.face_infos[face_index];
    if (info->material_id == UINT32_MAX || info->num_verts < 3 ||
        info->subdiv_index_count > 0) {
        return false;
    }
    if (out_first_vertex) {
        *out_first_vertex = info->first_vertex;
    }
    if (out_num_verts) {
        *out_num_verts = info->num_verts;
    }
    return true;
}

bool VK_World_GetSkyPortalBuffers(VkBuffer *out_vb,
                                  uint32_t *out_vb_stride,
                                  VkBuffer *out_ib,
                                  uint32_t *out_first_index,
                                  uint32_t *out_index_count,
                                  float out_view_proj[16])
{
    vk_world_frame_buffer_t *fb = VK_World_CurrentFrameBuffer();
    if (!vk_world.initialized || !vk_world.frame_active ||
        !vk_world.vertex_buffer || !fb || !fb->index_buffer) {
        if (out_index_count) *out_index_count = 0;
        return false;
    }
    if (out_vb)          *out_vb = vk_world.vertex_buffer;
    if (out_vb_stride)   *out_vb_stride = (uint32_t)sizeof(vk_world_vertex_t);
    if (out_ib)          *out_ib = fb->index_buffer;
    if (out_first_index) *out_first_index = vk_world.sky_first_index;
    if (out_index_count) *out_index_count = vk_world.sky_index_count;
    if (out_view_proj)   memcpy(out_view_proj, vk_world.frame_push.view_proj, sizeof(float) * 16u);
    return true;
}

bool VK_World_ApplyBakedSky3DFaces(const byte *const q2_faces[6], int side)
{
    if (!vk_world.initialized || !vk_world.ctx || !vk_world.ctx->device ||
        !q2_faces || side <= 0) {
        return false;
    }

    size_t face_bytes = (size_t)side * (size_t)side * 4u;
    byte *tmp = (byte *)malloc(face_bytes);
    if (!tmp) return false;

    static uint32_t bake_serial = 0;
    bake_serial++;

    qhandle_t new_images[VK_WORLD_SKY_FACE_COUNT] = { 0 };
    VkDescriptorSet new_sets[VK_WORLD_SKY_FACE_COUNT] = { VK_NULL_HANDLE };
    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; ++i) {
        if (!q2_faces[i]) {
            for (int k = 0; k < i; ++k) {
                if (new_images[k]) VK_UI_UnregisterImage(new_images[k]);
            }
            free(tmp);
            return false;
        }
        memcpy(tmp, q2_faces[i], face_bytes);
        char img_name[64];
        Q_snprintf(img_name, sizeof(img_name), "**vk_sky3d_baked_%u_%d**", bake_serial, i);
        new_images[i] = VK_UI_RegisterRawImage(img_name, side, side, tmp,
                                               IT_SKY, IF_PERMANENT | IF_LINEAR);
        new_sets[i] = new_images[i] ? VK_UI_GetDescriptorSetForImage(new_images[i]) : VK_NULL_HANDLE;
        if (!new_images[i] || !new_sets[i]) {
            for (int k = 0; k <= i; ++k) {
                if (new_images[k]) VK_UI_UnregisterImage(new_images[k]);
            }
            free(tmp);
            return false;
        }
    }
    free(tmp);

    vkDeviceWaitIdle(vk_world.ctx->device);
    VK_World_UnsetSky();

    for (int i = 0; i < VK_WORLD_SKY_FACE_COUNT; ++i) {
        vk_world.sky_images[i] = new_images[i];
        vk_world.sky_descriptor_sets[i] = new_sets[i];
        vk_world.sky_uv_inset[i][0] = 0.5f / (float)side;
        vk_world.sky_uv_inset[i][1] = 0.5f / (float)side;
    }

    (void)VK_World_CreateSkyTextureArray();
    if (vk_world.saved_stock_sky_valid) {
        VectorCopy(vk_world.saved_stock_sky_axis, vk_world.sky_axis);
        vk_world.sky_rotate = vk_world.saved_stock_sky_rotate;
        vk_world.sky_autorotate = vk_world.saved_stock_sky_autorotate;
    } else {
        VectorSet(vk_world.sky_axis, 0.0f, 0.0f, 1.0f);
        vk_world.sky_rotate = 0.0f;
        vk_world.sky_autorotate = false;
    }
    Q_strlcpy(vk_world.sky_name, "**sky3d_baked**", sizeof(vk_world.sky_name));
    vk_world.sky_is_procedural = true;
    vk_world.sky_enabled = true;
    vk_world.sky_geometry_dirty = true;
    return true;
}

void VK_World_RestoreStockSky(void)
{
    if (!vk_world.initialized) return;
    if (vk_world.saved_stock_sky_valid && vk_world.saved_stock_sky_name[0]) {
        VK_World_SetSky(vk_world.saved_stock_sky_name,
                        vk_world.saved_stock_sky_rotate,
                        vk_world.saved_stock_sky_autorotate,
                        vk_world.saved_stock_sky_axis);
    } else {
        VK_World_SetSky("", 0.0f, false, NULL);
    }
}
