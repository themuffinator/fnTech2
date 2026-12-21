/*
Copyright (C) 2026
*/

#include "vk_shadow.h"
#include "vk_alloc.h"
#include "vk_debug.h"

#include "vk_entity.h"
#include "vk_pbr.h"
#include "vk_postprocess.h"
#include "vk_volumetrics.h"
#include "vk_world.h"
#include "vk_world_spv.h"
#include "common/kmq2_script.h"
#include "common/game_profile.h"
#include "common/jobs.h"
#include "format/heretic2.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/fog_params.h"
#include "renderer/light_cookies.h"
#include "renderer/light_cluster.h"
#include "renderer/load_profiler.h"
#include "renderer/view_setup.h"

#include <stdlib.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

#define VK_SHADOW_DEFAULT_STRENGTH 1.0f
#define VK_SHADOW_DEFAULT_RECEIVER_BIAS 0.0008f
#define VK_SHADOW_DEFAULT_MIN_BIAS 0.00005f
#define VK_SHADOW_POINT_WORLD_BIAS 0.45f
#define VK_SHADOW_CONE_WORLD_BIAS 0.30f
#define VK_SHADOW_CONE_NORMAL_OFFSET 0.05f
#define VK_SHADOW_CONE_DEPTH_BIAS 0.25f
#define VK_SHADOW_FACE_SKIP BIT(0)
#define VK_SHADOW_FACE_ALPHA_SURF BIT(1)
#define VK_SHADOW_FACE_PLANEBACK BIT(2)
#define VK_SHADOW_FACE_SKY BIT(3)
#define VK_SHADOW_INITIAL_VERTEX_CAPACITY 4096u
#define VK_SHADOW_INITIAL_DRAW_CAPACITY 64u
#define VK_SHADOW_INITIAL_INDEX_CAPACITY 16384u
#define VK_SHADOW_INITIAL_INSTANCE_CAPACITY 256u
#define VK_SHADOW_INITIAL_JOINT_CAPACITY 512u
#define VK_SHADOW_STREAM_BUFFER_MIN_BYTES (64u * 1024u)
#define VK_SHADOW_DEFAULT_SHRINK_FRAMES 180u
#define VK_SHADOW_RESOLUTION_POOL_COUNT 7u
#define VK_SHADOW_MAX_MOMENT_MIPS 3

// EVSM4 warp exponents shared by the moment pass (push constant) and the world/
// entity receivers (shadow_moment_tuning UBO member). Linear depth d in [0, 1]
// is remapped to x = 2*d - 1 in [-1, 1] and encoded into
// (exp(+c*x), exp(+2*c*x), -exp(-c*x), exp(-2*c*x)).
// FP32 R32G32B32A32_SFLOAT uses c = 15.0 (max exp(30) ~ 1.07e13 << 3.4e38);
// FP16 R16G16B16A16_SFLOAT caps c = 5.0 (max exp(10) ~ 22026 < 65504).
#define VK_SHADOW_EVSM_EXPONENT_FP32 15.0f
#define VK_SHADOW_EVSM_EXPONENT_FP16 5.0f
#define VK_SHADOW_MOMENT_MIN_VARIANCE_FP32 0.000004f
#define VK_SHADOW_MOMENT_MIN_VARIANCE_FP16 0.00004f

enum {
    VK_FOG_GLOBAL = BIT(0),
    VK_FOG_HEIGHT = BIT(1),
    VK_FOG_SKY = BIT(2),
    VK_FOG_RADIAL = BIT(3),     // Q2RE/Q1RE: Euclidean eye distance
    VK_FOG_SKY_BRUSH = BIT(4),  // Q2RE: apply global fog to sky brushes
    VK_FOG_LINEAR = BIT(5),     // Linear HDR pipeline active: linearize mixed heightfog color
};

typedef struct {
    float pos[3];
    float uv[2];
} vk_shadow_vertex_t;

typedef struct {
    float origin[3];
    union {
        float frontlerp;
        uint32_t joint_palette_offset;
    } param;
    float axis0[4];
    float axis1[4];
    float axis2[4];
} vk_shadow_gpu_instance_t;

_Static_assert(sizeof(vk_shadow_gpu_instance_t) == 64,
               "GPU shadow instance layout must match vk_shadow_gpu_*.vert");
_Static_assert(sizeof(vk_shadow_gpu_joint_t) == 64,
               "GPU shadow joint layout must match vk_shadow_gpu_md5.vert");

typedef struct {
    float view_proj[16];
    float filter;
    float evsm_exponent;
    float depth_near;
    float depth_inv_range;
    float cutout_density;
    float pad[3];
} vk_shadow_push_t;

_Static_assert(sizeof(vk_shadow_push_t) <= 128,
               "Vulkan 1.0 guarantees a 128-byte minimum push constant budget");

typedef enum {
    VK_SHADOW_DRAW_CPU_OPAQUE = 0,
    VK_SHADOW_DRAW_CPU_ALPHA,
    VK_SHADOW_DRAW_WORLD_OPAQUE,
    VK_SHADOW_DRAW_WORLD_ALPHA,
    VK_SHADOW_DRAW_BMODEL_OPAQUE,
    VK_SHADOW_DRAW_BMODEL_ALPHA,
    VK_SHADOW_DRAW_MD2,
    VK_SHADOW_DRAW_MD5,
} vk_shadow_draw_kind_t;

typedef struct {
    vk_shadow_draw_kind_t kind;
    uint32_t first;
    uint32_t count;
    uint32_t instance_index;
    VkBuffer vertex_buffer;
    VkBuffer index_buffer;
    VkDeviceSize new_frame_offset;
    VkDeviceSize old_frame_offset;
    VkDescriptorSet descriptor_set;
    bool two_sided;
} vk_shadow_draw_t;

typedef struct {
    uint32_t page;
    uint32_t pool_index;
    uint32_t pool_layer;
    uint32_t first_vertex;
    uint32_t static_first_draw;
    uint32_t static_draw_count;
    uint32_t dynamic_first_draw;
    uint32_t dynamic_draw_count;
    vk_shadow_push_t push;
    float slope_bias;
    float bias_scale;
    shadow_storage_family_t storage_family;
    bool save_static;
    bool load_static;
    bool dual_cube_split;
    uint32_t dyn_layer_plus1;
} vk_shadow_job_t;

typedef struct {
    float matrix[16];
    float params[4];
    // x = layer within the resolution-specific image array, y = descriptor
    // pool index. z/w are retained for 16-byte std140 alignment and future
    // per-page atlas metadata.
    float location[4];
} vk_shadow_uniform_page_t;

typedef struct {
    float position_radius[4];
    float color_intensity[4];
    float cone[4];
    float shadow_pages0[4];
    float shadow_pages1[4];
} vk_shadow_uniform_dlight_t;

typedef struct {
    float global[4];
    float sun[4];
    // x = VSM/EVSM minimum variance, y = EVSM warp exponent, z = legacy
    // texture intensity, w = global r_fullbright state. Must match the
    // ShadowPages block in src/rend_vk/shaders/vk_world_shadow.frag.
    float moment_tuning[4];
    // x = r_glowmap_intensity; reserved components deliberately keep the
    // receiver UBO 16-byte aligned for both world and entity shaders.
    float glowmap_tuning[4];
    float dlight_count[4];
    float view_origin[4];
    // rgb + global density / 64, height fog start/end colours + distances,
    // then height density/falloff, sky factor and native fog feature bits.
    float fog_color_density[4];
    float heightfog_start[4];
    float heightfog_end[4];
    float fog_params[4];
    renderer_light_cluster_uniform_t cluster;
    vk_shadow_uniform_page_t pages[VK_SHADOW_MAX_PAGES_UBO];
    vk_shadow_uniform_dlight_t dlights[MAX_DLIGHTS];
    float fx_params[4];
    float reflect_vp[16];
    float present_world[4];
    float depth_fade_params[4];
    float ripple_pos[R_LIQUID_SHADER_RIPPLES][4];
    float ripple_params[R_LIQUID_SHADER_RIPPLES][4];
    float r11_lighting[4];
    float r11_sun_dir[4];
    float r11_sun_color[4];
    float r11_sky_ambient[4];
    float r11_gi_mins[4];
    float r11_gi_inv_size[4];
    float r11_view_dir[4];
    float r12_vol[4];
    float r12_vol2[4];
    float r12_vol_depth[4];
    float r10_pbr[4];
    float r10_pbr2[4];
    float r16_pbr_ext[4];
    float r18_shadow_fx[4];
    float r15_cookies[4];
    float r14_ssr[4];
    float player_vis_rim_color[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4];
    float player_vis_rim_params[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4];
    float liquid_wave[4];
    float liquid_optics[4];
    float liquid_surface[4];
    float liquid_bounds[4];
    float liquid_flags[4];
    float liquid_view_right[4];
    float liquid_view_up[4];
    float liquid_view_proj[16];
    float liquid_inv_view_proj[16];
    float liquid_vol_min[R_LIQUID_MAX_VOLUMES][4];
    float liquid_vol_max[R_LIQUID_MAX_VOLUMES][4];
    float liquid_vol_info[4];
    float liquid_haze_grid[4];
    float liquid_haze_params[4];
    r_liquid_banks_t banks;
    float comp_drawflat_wall[4];
    float comp_drawflat_floor[4];
} vk_shadow_uniform_t;

_Static_assert(offsetof(vk_shadow_uniform_t, comp_drawflat_wall) == 14560,
               "vk_world_shadow.frag comp_drawflat_wall offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, comp_drawflat_floor) == 14576,
               "vk_world_shadow.frag comp_drawflat_floor offset mismatch");

_Static_assert(offsetof(vk_shadow_uniform_t, banks) + offsetof(r_liquid_banks_t, sheets) == 13408,
               "vk_world.vert falling film offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, banks) + offsetof(r_liquid_banks_t, grids) == 13344,
               "vk_world.vert ripple tile offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, banks) == 12816,
               "liquid shoreline shader offset mismatch");

_Static_assert(sizeof(vk_shadow_uniform_t) <= 16384,
               "ShadowPages UBO must fit within Vulkan 1.0 16 KiB minimum");
_Static_assert(offsetof(vk_shadow_uniform_t, glowmap_tuning) == 48,
               "vk_world.vert ShadowPages glowmap_tuning offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, view_origin) == 80,
               "vk_liquid_caustics.frag ShadowPages view_origin offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, fog_color_density) == 96,
               "vk_lava_haze.frag/vk_vol_composite.frag fog_color_density offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, heightfog_start) == 112,
               "vk_lava_haze.frag ShadowPages heightfog_start offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, heightfog_end) == 128,
               "vk_lava_haze.frag ShadowPages heightfog_end offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, fog_params) == 144,
               "vk_lava_haze.frag ShadowPages fog_params offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, fx_params) == 11520,
               "vk_liquid_caustics.frag ShadowPages fx_params offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, present_world) == 11600,
               "vk_lava_haze.frag ShadowPages present_world offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, ripple_pos) == 11632,
               "vk_world.vert ShadowPages ripple_pos offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, r11_sun_dir) == 11776,
               "vk_liquid_caustics.frag ShadowPages r11_sun_dir offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, r11_sun_color) == 11792,
               "vk_liquid_caustics.frag ShadowPages r11_sun_color offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, r12_vol) == 11872,
               "vk_vol_composite.frag ShadowPages r12_vol offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, r12_vol2) == 11888,
               "vk_vol_composite.frag ShadowPages r12_vol2 offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, r12_vol_depth) == 11904,
               "vk_vol_composite.frag ShadowPages r12_vol_depth offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_wave) == 12272,
               "vk_world.vert ShadowPages liquid_wave offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_optics) == 12288,
               "vk_lava_haze.frag ShadowPages liquid_optics offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_bounds) == 12320,
               "vk_liquid_caustics.frag ShadowPages liquid_bounds offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_view_right) == 12352,
               "vk_world.vert ShadowPages liquid_view_right offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_view_proj) == 12384,
               "ShadowPages liquid_view_proj offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_inv_view_proj) == 12448,
               "vk_liquid_caustics.frag ShadowPages liquid_inv_view_proj offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_vol_min) == 12512,
               "vk_liquid_caustics.frag ShadowPages liquid_vol_min offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_vol_max) == 12640,
               "vk_liquid_caustics.frag ShadowPages liquid_vol_max offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_vol_info) == 12768,
               "vk_liquid_caustics.frag ShadowPages liquid_vol_info offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_haze_grid) == 12784,
               "vk_lava_haze.frag ShadowPages liquid_haze_grid offset mismatch");
_Static_assert(offsetof(vk_shadow_uniform_t, liquid_haze_params) == 12800,
               "vk_lava_haze.frag ShadowPages liquid_haze_params offset mismatch");

typedef struct {
    int pages[SHADOW_FRONTEND_POINT_FACES];
    int page_count;
    shadow_view_type_t view_type;
} vk_shadow_light_pages_t;

typedef struct {
    VkDescriptorSet descriptor_set;
    VkDescriptorSet md5_descriptor_set;
    VkBuffer uniform_buffer;
    VkDeviceMemory uniform_memory;
    void *uniform_mapped;
    VkBuffer cluster_buffer;
    VkDeviceMemory cluster_memory;
    VkBuffer dlight_ssbo_buffer;
    VkDeviceMemory dlight_ssbo_memory;
    vk_shadow_uniform_dlight_t *dlight_ssbo_mapped;
    VkBuffer page_ssbo_buffer;
    VkDeviceMemory page_ssbo_memory;
    vk_shadow_uniform_page_t *page_ssbo_mapped;
    VkBuffer gi_ssbo_buffer;
    VkDeviceMemory gi_ssbo_memory;
    float *gi_ssbo_mapped;
    VkBuffer vertex_buffer;
    VkDeviceMemory vertex_memory;
    VkBuffer vertex_staging_buffer;
    VkDeviceMemory vertex_staging_memory;
    void *vertex_staging_mapped;
    size_t vertex_buffer_bytes;
    size_t vertex_upload_bytes;
    bool vertex_upload_recorded;
    VkBuffer world_index_buffer;
    VkDeviceMemory world_index_memory;
    uint32_t *world_index_mapped;
    size_t world_index_buffer_bytes;
    VkBuffer instance_buffer;
    VkDeviceMemory instance_memory;
    vk_shadow_gpu_instance_t *instance_mapped;
    size_t instance_buffer_bytes;
    VkBuffer md5_joint_buffer;
    VkDeviceMemory md5_joint_memory;
    vk_shadow_gpu_joint_t *md5_joint_mapped;
    size_t md5_joint_buffer_bytes;
    VkBuffer md5_bound_weight_buffer;
    size_t md5_bound_weight_bytes;
    VkBuffer md5_bound_joint_buffer;
    size_t md5_bound_joint_bytes;
    uint64_t descriptor_generation;
    uint32_t vol_descriptor_generation;
    uint32_t pbr_descriptor_generation;
    VkImage ripple_image;
    VkDeviceMemory ripple_memory;
    VkImageView ripple_view;
    VkBuffer ripple_staging_buffer;
    VkDeviceMemory ripple_staging_memory;
    void *ripple_staging_mapped;
    int ripple_size;
    bool ripple_initialized;
    uint32_t ripple_uploaded_gen;
    VkImage haze_image;
    VkDeviceMemory haze_memory;
    VkImageView haze_view;
    VkBuffer haze_staging_buffer;
    VkDeviceMemory haze_staging_memory;
    void *haze_staging_mapped;
    int haze_size;
    bool haze_initialized;
    uint32_t haze_uploaded_gen;
} vk_shadow_frame_resources_t;

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView array_view;
    VkImage moment_image;
    VkDeviceMemory moment_memory;
    VkImageView moment_array_view;
    VkImage static_image;
    VkDeviceMemory static_memory;
    VkImage static_moment_image;
    VkDeviceMemory static_moment_memory;
    VkImageView layer_views[VK_SHADOW_MAX_PAGES];
    VkImageView moment_layer_views[VK_SHADOW_MAX_PAGES];
    VkFramebuffer framebuffers[VK_SHADOW_MAX_PAGES];
    VkImageLayout layout;
    bool layout_initialized;
    bool moment_layout_initialized;
    bool static_layout_initialized;
    bool static_moment_layout_initialized;
    bool static_layer_valid[VK_SHADOW_MAX_PAGES];
    bool dual_static_valid[VK_SHADOW_MAX_PAGES];
} vk_shadow_pool_slot_t;

// Resource ownership is separated from per-frame/frontend state so resize and
// storage transitions can build a replacement without discarding the last
// valid shadow array if any Vulkan allocation step fails.
typedef struct {
    bool resources_ok;
    bool has_static_cache;
    bool moment_is_evsm;
    uint32_t slot_count;
    VkFormat depth_format;
    VkFormat moment_format;
    vk_shadow_pool_slot_t slots[VK_MAX_FRAMES_IN_FLIGHT];
    VkSampler sampler;
    VkSampler compare_sampler;
    VkSampler moment_sampler;
    VkRenderPass render_pass;
    VkRenderPass render_pass_load;
    VkPipelineLayout pipeline_layout;
    VkPipelineLayout md5_pipeline_layout;
    VkPipeline pipeline;
    VkPipeline pipeline_cull;
    VkPipeline alpha_pipeline;
    VkPipeline world_pipeline;
    VkPipeline world_pipeline_cull;
    VkPipeline world_alpha_pipeline;
    VkPipeline bmodel_pipeline;
    VkPipeline bmodel_pipeline_cull;
    VkPipeline bmodel_alpha_pipeline;
    VkPipeline md2_pipeline;
    VkPipeline md2_pipeline_cull;
    VkPipeline md5_pipeline;
    VkPipeline md5_pipeline_cull;
    int resolution;
    int mip_levels;
    uint32_t page_capacity;
    shadow_storage_family_t storage_family;
} vk_shadow_resources_t;

typedef struct {
    uint32_t stamp;
    bool valid;
    uint32_t instance_index;
    vk_shadow_gpu_caster_desc_t desc;
} vk_shadow_caster_gpu_cache_t;

typedef struct {
    bool                    in_use;
    shadow_storage_family_t storage_family;
    VkFormat                depth_format;
    VkFormat                moment_format;
    VkRenderPass            render_pass;
    VkRenderPass            render_pass_load;
    bool                    pipelines_built;
    VkPipeline              pipeline;
    VkPipeline              pipeline_cull;
    VkPipeline              alpha_pipeline;
    VkPipeline              world_pipeline;
    VkPipeline              world_pipeline_cull;
    VkPipeline              world_alpha_pipeline;
    VkPipeline              bmodel_pipeline;
    VkPipeline              bmodel_pipeline_cull;
    VkPipeline              bmodel_alpha_pipeline;
    VkPipeline              md2_pipeline;
    VkPipeline              md2_pipeline_cull;
    VkPipeline              md5_pipeline;
    VkPipeline              md5_pipeline_cull;
} vk_shadow_pipe_cache_entry_t;

#define VK_SHADOW_PIPE_CACHE_SLOTS 4

typedef struct {
    vk_context_t *ctx;
    const refdef_t *current_fd;
    shadow_frontend_policy_t policy;
    bool initialized;
    bool frame_active;
    bool resources_ok;
    bool has_static_cache;
    bool moment_is_evsm;
    uint32_t slot_count;
    bool pool_reallocated_this_frame[VK_SHADOW_RESOLUTION_POOL_COUNT];
    uint64_t swapchain_frame_id;
    bool world_rendered_this_frame;
    bool uniform_dirty;
    uint32_t sun_cascade_mask;

    /* Device-lifetime shared samplers, layouts, render passes, and pipelines.
     * Resolution pools borrow handles from this cache so pool grow/shrink never
     * recompiles shadow pipelines or destroys active layouts/render passes. */
    VkSampler shared_sampler;
    VkSampler shared_compare_sampler;
    VkPipelineLayout shared_pipeline_layout;
    VkPipelineLayout shared_md5_pipeline_layout;
    vk_shadow_pipe_cache_entry_t pipe_cache[VK_SHADOW_PIPE_CACHE_SLOTS];
    bool cluster_pipeline_attempted;

    VkFormat depth_format;
    VkFormat moment_format;
    bool depth_linear_filtering;
    bool moment_linear_filtering;
    vk_shadow_pool_slot_t slots[VK_MAX_FRAMES_IN_FLIGHT];
    VkSampler sampler;
    VkSampler compare_sampler;
    VkSampler moment_sampler;
    VkRenderPass render_pass;
    VkRenderPass render_pass_load;
    VkPipelineLayout pipeline_layout;
    VkPipelineLayout md5_pipeline_layout;
    VkPipeline pipeline;
    VkPipeline pipeline_cull;
    VkPipeline alpha_pipeline;
    VkPipeline world_pipeline;
    VkPipeline world_pipeline_cull;
    VkPipeline world_alpha_pipeline;
    VkPipeline bmodel_pipeline;
    VkPipeline bmodel_pipeline_cull;
    VkPipeline bmodel_alpha_pipeline;
    VkPipeline md2_pipeline;
    VkPipeline md2_pipeline_cull;
    VkPipeline md5_pipeline;
    VkPipeline md5_pipeline_cull;
    VkDescriptorSetLayout material_descriptor_set_layout;
    VkDescriptorSetLayout md5_descriptor_set_layout;
    VkDescriptorSetLayout descriptor_set_layout;
    VkDescriptorPool descriptor_pool;
    VkPipelineLayout cluster_pipeline_layout;
    VkPipeline cluster_pipeline;
    bool cluster_active;
    vk_shadow_frame_resources_t frame_resources[VK_MAX_FRAMES_IN_FLIGHT];
    int resolution;
    int mip_levels;
    uint32_t page_capacity;
    uint32_t shrink_count;
    uint32_t last_shrink_from_capacity;
    uint32_t last_shrink_to_capacity;
    uint32_t test_sun_resolution_drop_frames;
    uint64_t frame_counter;
    uint64_t descriptor_generation;
    bool moment_mips_supported;
    int max_active_page;
    bool sun_active;
    shadow_storage_family_t storage_family;
    int world_faces_considered;
    int world_faces_submitted;

    vk_shadow_vertex_t *vertices;
    uint32_t vertex_count;
    uint32_t vertex_capacity;
    uint32_t *world_indices;
    uint32_t world_index_count;
    uint32_t world_index_capacity;
    vk_shadow_gpu_instance_t *gpu_instances;
    uint32_t gpu_instance_count;
    uint32_t gpu_instance_capacity;
    vk_shadow_gpu_joint_t *md5_joints;
    uint32_t md5_joint_count;
    uint32_t md5_joint_capacity;
    vk_shadow_caster_gpu_cache_t *caster_gpu_cache;
    uint32_t caster_gpu_cache_capacity;
    uint32_t caster_gpu_cache_stamp;
    vk_shadow_draw_t *draws;
    uint32_t draw_count;
    uint32_t draw_capacity;
    vk_shadow_job_t jobs[VK_SHADOW_MAX_PAGES];
    uint32_t job_count;
    vk_shadow_uniform_t uniform;
    float saved_r10_pbr[4];
    float saved_r10_pbr2[4];
    float saved_r16_pbr_ext[4];
    float saved_r18_shadow_fx[4];
    float saved_r15_cookies[4];
    float saved_r14_ssr[4];
    float saved_player_vis_rim_color[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4];
    float saved_player_vis_rim_params[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4];
    r_liquid_uniforms_t saved_liquid;
    bool has_saved_liquid;
    vk_shadow_uniform_page_t pages_all[VK_SHADOW_MAX_PAGES];
    bool far_cascade_active;
    vk_shadow_uniform_dlight_t dlights_ssbo_cpu[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
    int dlights_ssbo_count;
    vk_shadow_light_pages_t lights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
    vec4_t active_light_spheres[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
    int active_light_sphere_count;
} vk_shadow_state_t;

typedef struct {
    uint32_t generation;
    uint32_t pool_index;
    uint32_t pool_layer;
    uint32_t dyn_layer_plus1;
    bool valid;
    uint64_t latest_version;
    uint64_t slot_version[VK_MAX_FRAMES_IN_FLIGHT];
    uint64_t latest_static_version;
    uint64_t slot_static_version[VK_MAX_FRAMES_IN_FLIGHT];
} vk_shadow_page_mapping_t;

typedef struct {
    vk_shadow_resources_t resources;
    uint64_t retire_frame;
} vk_shadow_retired_pool_t;

static vk_shadow_state_t vk_shadow;
static vk_shadow_resources_t *vk_shadow_rollback_resources;
static vk_shadow_retired_pool_t *vk_shadow_retired_pools;
static uint32_t vk_shadow_retired_pool_count;
static uint32_t vk_shadow_retired_pool_capacity;
// The currently selected pool lives in vk_shadow's resource fields so the
// established allocator and render helpers stay transactional. Inactive pools
// are parked here and swapped in only while their pages are prepared/recorded.
static vk_shadow_resources_t
    vk_shadow_resolution_pools[VK_SHADOW_RESOLUTION_POOL_COUNT];
static uint32_t vk_shadow_active_resolution_pool;
static uint32_t vk_shadow_pool_frame_required_pages[
    VK_SHADOW_RESOLUTION_POOL_COUNT];
static uint32_t vk_shadow_pool_completed_required_pages[
    VK_SHADOW_RESOLUTION_POOL_COUNT];
static uint32_t vk_shadow_pool_shrink_target_capacity[
    VK_SHADOW_RESOLUTION_POOL_COUNT];
static uint32_t vk_shadow_pool_shrink_stable_frames[
    VK_SHADOW_RESOLUTION_POOL_COUNT];
static vk_shadow_page_mapping_t vk_shadow_page_mappings[VK_SHADOW_MAX_PAGES];
// Format selection is a device capability decision, not ownership of one
// particular image family. Keep it outside the swappable pool resources so an
// empty pool can be materialized after another pool has been parked.
static VkFormat vk_shadow_preferred_depth_format;
static VkFormat vk_shadow_preferred_vsm_format;
static VkFormat vk_shadow_preferred_evsm_format;
static bool vk_shadow_vsm_linear_filtering;
static bool vk_shadow_evsm_linear_filtering;
static bool vk_shadow_vsm_mips_supported;
static bool vk_shadow_evsm_mips_supported;
static void VK_Shadow_SwapResources(vk_shadow_resources_t *other);
static cvar_t *vk_fog;
static cvar_t *vk_shadow_shrink_frames;
static cvar_t *vk_shadowmaps_skip_planar;
static cvar_t *vk_shadow_cull;
static cvar_t *vk_shadow_gpu_casters;
static cvar_t *vk_shadow_double_buffer;
static cvar_t *vk_shadow_filter_spec;
static cvar_t *vk_clustered_lights;
static cvar_t *vk_dlight_stress;
static cvar_t *vk_shadow_test_fail_recreate;
static cvar_t *vk_shadow_test_sun_resolution_drop_after_frames;

typedef struct {
    vec3_t mins;
    vec3_t maxs;
    VkDescriptorSet alpha_descriptor_set;
    vec2_t alpha_inv_size;
    uint8_t flags;
    bool alpha_test;
} vk_shadow_face_bounds_t;

// World face bounds are immutable per map; caching them avoids walking every
// face's surfedges again for every shadow view every frame.
typedef struct {
    const bsp_t *bsp;
    uint32_t checksum;
    int numfaces;
    vk_shadow_face_bounds_t *bounds;
    uint32_t *face_marks;
    uint32_t face_mark_stamp;
    int *alpha_faces;
    int alpha_face_count;
    int alpha_face_capacity;
    bool has_alpha_faces;
} vk_shadow_world_cache_t;

static vk_shadow_world_cache_t vk_shadow_world_cache;

static vk_shadow_frame_resources_t *VK_Shadow_CurrentFrameResources(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->frame_count ||
        vk_shadow.ctx->current_frame >= vk_shadow.ctx->frame_count) {
        return NULL;
    }
    return &vk_shadow.frame_resources[vk_shadow.ctx->current_frame];
}

static uint32_t VK_Shadow_DesiredSlotCount(void)
{
    if (vk_shadow_double_buffer && vk_shadow_double_buffer->integer == 0) {
        return 1u;
    }
    return VK_MAX_FRAMES_IN_FLIGHT;
}

static uint32_t VK_Shadow_SlotForFrame(uint32_t frame_index,
                                       uint32_t slot_count)
{
    if (slot_count > 1u && frame_index < slot_count) {
        return frame_index;
    }
    return 0u;
}

static uint32_t VK_Shadow_CurrentSlot(void)
{
    uint32_t frame_index = vk_shadow.ctx ? vk_shadow.ctx->current_frame : 0u;
    return VK_Shadow_SlotForFrame(frame_index, vk_shadow.slot_count);
}

static VkImageAspectFlags VK_Shadow_DepthAspectMask(VkFormat format)
{
    if (format == VK_FORMAT_D24_UNORM_S8_UINT ||
        format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    return VK_IMAGE_ASPECT_DEPTH_BIT;
}

static bool VK_Shadow_ViewAllowBackfaceCull(const shadow_view_desc_t *view)
{
    const int cull_mode = vk_shadow_cull ? vk_shadow_cull->integer : 1;
    if (cull_mode == 0) {
        return false;
    }
    // Quake II BSP maps strip void-facing exterior brush faces, so indoor
    // ceilings under the sky only have inward-facing polygons. Keep sun
    // cascades two-sided by default (r_shadow_cull 1) while culling point and
    // spot lights; r_shadow_cull 2 opts into sun culling as well.
    if (view && view->view_type == SHADOW_VIEW_SUN_CASCADE && cull_mode < 2) {
        return false;
    }
    return true;
}

static bool VK_Shadow_UseGpuCasters(void)
{
    return !vk_shadow_gpu_casters || vk_shadow_gpu_casters->integer != 0;
}

static void VK_Shadow_FreeWorldCache(void)
{
    free(vk_shadow_world_cache.bounds);
    free(vk_shadow_world_cache.face_marks);
    free(vk_shadow_world_cache.alpha_faces);
    memset(&vk_shadow_world_cache, 0, sizeof(vk_shadow_world_cache));
}

static float VK_Shadow_ViewReceiverBias(const shadow_view_desc_t *view)
{
    float bias_scale = max(vk_shadow.policy.bias_scale, 0.0f);
    if (bias_scale <= 0.0f) {
        return 0.0f;
    }

    if (view && view->view_type != SHADOW_VIEW_SUN_CASCADE) {
        // Perspective shadow maps (point faces and spotlights) convert this
        // world-space depth bias into non-linear depth via dz/dd ~= near_z / w^2
        // inside the receiver shader, eliminating both close-range acne and
        // far-range Peter Panning.
        float world_base = (view->view_type == SHADOW_VIEW_CONE)
            ? VK_SHADOW_CONE_WORLD_BIAS
            : VK_SHADOW_POINT_WORLD_BIAS;
        return bias_scale * world_base;
    }

    if (view && view->view_type == SHADOW_VIEW_SUN_CASCADE) {
        // Convert world-space sun receiver bias (~0.55 texel, capped tightly)
        // into orthographic [0, 1] depth so thin walls & ledges never bleed sun.
        int view_res = (view->resolution > 0) ? view->resolution : vk_shadow.resolution;
        float texel_world = (view->ortho_size > 0.0f && view_res > 0)
            ? (view->ortho_size / (float)view_res) : 1.5f;
        float depth_range = max(view->far_z - view->near_z, 256.0f);
        float world_bias = Q_clipf(texel_world * 0.55f, 0.35f, 2.0f) * bias_scale;
        return Q_clipf(world_bias / depth_range, 0.00008f, 0.0012f);
    }

    return max(VK_SHADOW_DEFAULT_MIN_BIAS,
               bias_scale * VK_SHADOW_DEFAULT_RECEIVER_BIAS);
}

static float VK_Shadow_ViewNormalOffset(const shadow_view_desc_t *view)
{
    float normal_offset = max(vk_shadow.policy.normal_offset, 0.0f);
    if (!view) {
        return normal_offset;
    }
    if (view->view_type == SHADOW_VIEW_CONE) {
        normal_offset = min(normal_offset, VK_SHADOW_CONE_NORMAL_OFFSET);
    } else if (view->view_type == SHADOW_VIEW_SUN_CASCADE &&
               view->ortho_size > 0.0f && vk_shadow.resolution > 0) {
        int view_res = (view->resolution > 0) ? view->resolution : vk_shadow.resolution;
        float texel_world = view->ortho_size / (float)max(view_res, 1);
        normal_offset = Q_clipf(
            normal_offset * Q_clipf(texel_world * 0.70f, 0.65f, 2.0f),
            0.25f, 2.2f);
    }
    return normal_offset;
}

static float VK_Shadow_ViewSlopeBias(const shadow_view_desc_t *view)
{
    float slope_bias = max(vk_shadow.policy.slope_bias, 0.0f);
    if (view && view->view_type == SHADOW_VIEW_CONE) {
        slope_bias = min(slope_bias, VK_SHADOW_CONE_DEPTH_BIAS);
    }
    return slope_bias;
}

static float VK_Shadow_ViewConstantBias(const shadow_view_desc_t *view)
{
    float constant_bias = max(vk_shadow.policy.bias_scale, 0.0f);
    if (view && view->view_type == SHADOW_VIEW_CONE) {
        constant_bias = min(constant_bias, VK_SHADOW_CONE_DEPTH_BIAS);
    }
    return constant_bias;
}

static void VK_Shadow_UploadUniform(void)
{
    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    if (frame && frame->uniform_mapped) {
        // Skip copying the 5 KiB legacy UBO dlight array when clustered SSBO
        // lights are active or there are zero dynamic lights.
        const size_t copy_bytes =
            (vk_shadow.cluster_active || vk_shadow.dlights_ssbo_count == 0)
                ? offsetof(vk_shadow_uniform_t, dlights)
                : sizeof(vk_shadow.uniform);
        memcpy(frame->uniform_mapped, &vk_shadow.uniform, copy_bytes);
        if (copy_bytes < sizeof(vk_shadow.uniform)) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, fx_params);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
    if (frame && frame->dlight_ssbo_mapped && vk_shadow.dlights_ssbo_count > 0) {
        int n = min(vk_shadow.dlights_ssbo_count,
                    (int)R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO);
        memcpy(frame->dlight_ssbo_mapped, vk_shadow.dlights_ssbo_cpu,
               (size_t)n * sizeof(*vk_shadow.dlights_ssbo_cpu));
    }
    if (frame && frame->page_ssbo_mapped && vk_shadow.max_active_page >= 0) {
        int n = min(vk_shadow.max_active_page + 1, (int)VK_SHADOW_MAX_PAGES);
        memcpy(frame->page_ssbo_mapped, vk_shadow.pages_all,
               (size_t)n * sizeof(*vk_shadow.pages_all));
    }
    if (frame && frame->gi_ssbo_mapped && vk_shadow.uniform.r11_gi_mins[3] > 0.0f) {
        const r_gi_grid_t *gi = R_MapLights_GetGiGrid();
        if (gi && gi->valid) {
            memcpy(frame->gi_ssbo_mapped, gi->dynamic_cells,
                   sizeof(gi->dynamic_cells));
        }
    }
    vk_shadow.uniform_dirty = false;
}

static bool VK_Shadow_Check(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) {
        return true;
    }
    Com_EPrintf("%s failed: %d\n", what ? what : "Vulkan shadow operation",
                result);
    return false;
}

static bool VK_Shadow_ArrayBytes(size_t count, size_t item_size, size_t *out_size,
                                 const char *what)
{
    if (!out_size || (item_size && count > SIZE_MAX / item_size)) {
        Com_EPrintf("Vulkan shadow: %s allocation size overflow\n",
                    what ? what : "buffer");
        return false;
    }

    *out_size = count * item_size;
    return true;
}

static bool VK_Shadow_AddCount(uint32_t value, uint32_t delta, uint32_t *out_value,
                               const char *what)
{
    if (!out_value || value > UINT32_MAX - delta) {
        Com_EPrintf("Vulkan shadow: %s count overflow\n",
                    what ? what : "vertex");
        return false;
    }

    *out_value = value + delta;
    return true;
}

static bool VK_Shadow_GrowCapacity(uint32_t current, uint32_t needed,
                                   uint32_t initial,
                                   uint32_t *out_capacity, const char *what)
{
    if (!out_capacity) {
        return false;
    }

    uint32_t new_capacity = current ? current : initial;
    while (new_capacity < needed) {
        if (new_capacity > UINT32_MAX / 2u) {
            Com_EPrintf("Vulkan shadow: %s capacity overflow\n",
                        what ? what : "vertex");
            return false;
        }
        new_capacity *= 2u;
    }

    *out_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_ValidStorageFamily(shadow_storage_family_t storage)
{
    return storage == SHADOW_STORAGE_DEPTH_COMPARE ||
           storage == SHADOW_STORAGE_MOMENT;
}

static bool VK_Shadow_ValidView(const shadow_view_desc_t *view)
{
    return view &&
           view->page.index < VK_SHADOW_MAX_PAGES &&
           view->resolution > 0 &&
           VK_Shadow_ValidStorageFamily(view->storage_family);
}

static int VK_Shadow_ClampResolution(int requested)
{
    requested = Q_clip(requested, 64, VK_SHADOW_MAX_RESOLUTION);
    int resolution = 64;
    while (resolution < requested) {
        resolution <<= 1;
    }
    return min(resolution, VK_SHADOW_MAX_RESOLUTION);
}

static uint32_t VK_Shadow_ResolutionPoolIndex(int requested_resolution)
{
    int resolution = VK_Shadow_ClampResolution(requested_resolution);
    uint32_t index = 0;
    while (resolution > 64 && index + 1 < VK_SHADOW_RESOLUTION_POOL_COUNT) {
        resolution >>= 1;
        index++;
    }
    return index;
}

static int VK_Shadow_ResolutionForPool(uint32_t pool_index)
{
    pool_index = min(pool_index, VK_SHADOW_RESOLUTION_POOL_COUNT - 1u);
    return 64 << pool_index;
}

static bool VK_Shadow_EnsurePageMapping(const shadow_view_desc_t *view,
                                        uint32_t pool_index,
                                        uint32_t *out_layer,
                                        bool *allocated)
{
    if (allocated) {
        *allocated = false;
    }
    if (!view || !out_layer || view->page.index >= VK_SHADOW_MAX_PAGES ||
        pool_index >= VK_SHADOW_RESOLUTION_POOL_COUNT) {
        return false;
    }

    vk_shadow_page_mapping_t *mapping =
        &vk_shadow_page_mappings[view->page.index];
    if (mapping->valid && mapping->generation == view->page.generation &&
        mapping->pool_index == pool_index) {
        *out_layer = mapping->pool_layer;
        return true;
    }

    // A resident slot can be recycled by the frontend with a new generation
    // or transferred to another resolution family. Its old local layer can be
    // reused; the new mapping reports allocation so the frontend redraws it.
    mapping->valid = false;
    mapping->dyn_layer_plus1 = 0;
    bool used[VK_SHADOW_MAX_PAGES] = { false };
    for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; i++) {
        const vk_shadow_page_mapping_t *candidate =
            &vk_shadow_page_mappings[i];
        if (candidate->valid && candidate->pool_index == pool_index &&
            candidate->pool_layer < VK_SHADOW_MAX_PAGES) {
            used[candidate->pool_layer] = true;
            if (candidate->dyn_layer_plus1 > 0 &&
                candidate->dyn_layer_plus1 - 1u < VK_SHADOW_MAX_PAGES) {
                used[candidate->dyn_layer_plus1 - 1u] = true;
            }
        }
    }
    for (uint32_t layer = 0; layer < VK_SHADOW_MAX_PAGES; layer++) {
        if (used[layer]) {
            continue;
        }
        memset(mapping, 0, sizeof(*mapping));
        mapping->generation = view->page.generation;
        mapping->pool_index = pool_index;
        mapping->pool_layer = layer;
        mapping->valid = true;
        *out_layer = layer;
        if (allocated) {
            *allocated = true;
        }
        return true;
    }

    /* If all pool layers are occupied only by dual-cube dynamic split layers, reclaim one */
    for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; i++) {
        vk_shadow_page_mapping_t *candidate = &vk_shadow_page_mappings[i];
        if (candidate->valid && candidate->pool_index == pool_index &&
            candidate->dyn_layer_plus1 > 0 &&
            candidate->dyn_layer_plus1 - 1u < VK_SHADOW_MAX_PAGES) {
            uint32_t layer = candidate->dyn_layer_plus1 - 1u;
            candidate->dyn_layer_plus1 = 0;
            memset(mapping, 0, sizeof(*mapping));
            mapping->generation = view->page.generation;
            mapping->pool_index = pool_index;
            mapping->pool_layer = layer;
            mapping->valid = true;
            *out_layer = layer;
            if (allocated) {
                *allocated = true;
            }
            return true;
        }
    }

    Com_EPrintf("Vulkan shadow: no free layer in resolution pool %u\n",
                pool_index);
    return false;
}

static uint32_t VK_Shadow_AcquireDualDynLayerPlus1(uint32_t pool_index,
                                                   vk_shadow_page_mapping_t *mapping)
{
    if (!mapping || vk_shadow.page_capacity <= 1u) {
        return 0;
    }
    const uint32_t cap = min(vk_shadow.page_capacity, (uint32_t)VK_SHADOW_MAX_PAGES);
    if (mapping->dyn_layer_plus1 > 0 && mapping->dyn_layer_plus1 - 1u < cap) {
        uint32_t cur = mapping->dyn_layer_plus1 - 1u;
        bool clash = false;
        for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; i++) {
            const vk_shadow_page_mapping_t *c = &vk_shadow_page_mappings[i];
            if (!c->valid || c->pool_index != pool_index) {
                continue;
            }
            if (c->pool_layer == cur ||
                (c != mapping && c->dyn_layer_plus1 == mapping->dyn_layer_plus1)) {
                clash = true;
                break;
            }
        }
        if (!clash) {
            return mapping->dyn_layer_plus1;
        }
    }
    mapping->dyn_layer_plus1 = 0;
    bool used[VK_SHADOW_MAX_PAGES] = { false };
    for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; i++) {
        const vk_shadow_page_mapping_t *c = &vk_shadow_page_mappings[i];
        if (!c->valid || c->pool_index != pool_index) {
            continue;
        }
        if (c->pool_layer < cap) {
            used[c->pool_layer] = true;
        }
        if (c->dyn_layer_plus1 > 0 && c->dyn_layer_plus1 - 1u < cap) {
            used[c->dyn_layer_plus1 - 1u] = true;
        }
    }
    for (int l = (int)cap - 1; l >= 0; --l) {
        if (!used[l]) {
            mapping->dyn_layer_plus1 = (uint32_t)l + 1u;
            return mapping->dyn_layer_plus1;
        }
    }
    return 0;
}

static void VK_Shadow_InvalidatePoolMappings(uint32_t pool_index,
                                             uint32_t max_valid_layers)
{
    for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; i++) {
        vk_shadow_page_mapping_t *mapping = &vk_shadow_page_mappings[i];
        if (mapping->valid && mapping->pool_index == pool_index) {
            if (mapping->pool_layer >= max_valid_layers) {
                memset(mapping, 0, sizeof(*mapping));
            } else {
                mapping->dyn_layer_plus1 = 0;
                mapping->latest_version = 0;
                mapping->latest_static_version = 0;
                memset(mapping->slot_version, 0, sizeof(mapping->slot_version));
                memset(mapping->slot_static_version, 0,
                       sizeof(mapping->slot_static_version));
            }
        }
    }
}

static void VK_Shadow_ResetPoolMappingVersions(uint32_t pool_index)
{
    for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; i++) {
        vk_shadow_page_mapping_t *mapping = &vk_shadow_page_mappings[i];
        if (mapping->valid && mapping->pool_index == pool_index) {
            mapping->dyn_layer_plus1 = 0;
            mapping->latest_version = 0;
            mapping->latest_static_version = 0;
            memset(mapping->slot_version, 0, sizeof(mapping->slot_version));
            memset(mapping->slot_static_version, 0,
                   sizeof(mapping->slot_static_version));
        }
    }
}

static bool VK_Shadow_SelectResolutionPool(uint32_t pool_index)
{
    if (pool_index >= VK_SHADOW_RESOLUTION_POOL_COUNT) {
        return false;
    }
    if (pool_index == vk_shadow_active_resolution_pool) {
        return true;
    }

    VK_Shadow_SwapResources(
        &vk_shadow_resolution_pools[vk_shadow_active_resolution_pool]);
    VK_Shadow_SwapResources(&vk_shadow_resolution_pools[pool_index]);
    vk_shadow_active_resolution_pool = pool_index;
    return true;
}

static bool VK_Shadow_AnyResolutionPoolResources(void)
{
    if (vk_shadow.resources_ok) {
        return true;
    }
    for (uint32_t i = 0; i < VK_SHADOW_RESOLUTION_POOL_COUNT; i++) {
        if (i != vk_shadow_active_resolution_pool &&
            vk_shadow_resolution_pools[i].resources_ok) {
            return true;
        }
    }
    return false;
}

static const vk_shadow_resources_t *VK_Shadow_ParkedResolutionPool(
    uint32_t pool_index)
{
    if (pool_index >= VK_SHADOW_RESOLUTION_POOL_COUNT ||
        pool_index == vk_shadow_active_resolution_pool) {
        return NULL;
    }
    return &vk_shadow_resolution_pools[pool_index];
}

static bool VK_Shadow_GrowPageCapacity(uint32_t current, uint32_t needed,
                                       uint32_t *out_capacity)
{
    if (!out_capacity || !needed || needed > VK_SHADOW_MAX_PAGES) {
        return false;
    }

    uint32_t capacity = current ? current : 1;
    while (capacity < needed) {
        if (capacity >= VK_SHADOW_MAX_PAGES / 2u) {
            capacity = VK_SHADOW_MAX_PAGES;
            break;
        }
        capacity *= 2u;
    }
    *out_capacity = capacity;
    return true;
}

static uint32_t VK_Shadow_ShrinkDelay(void)
{
    const int configured = vk_shadow_shrink_frames
        ? vk_shadow_shrink_frames->integer
        : (int)VK_SHADOW_DEFAULT_SHRINK_FRAMES;
    return (uint32_t)Q_clip(configured, 1, 3600);
}

static bool VK_Shadow_RequestCapacityShrink(uint32_t pool_index,
                                            uint32_t required_pages)
{
    if (pool_index >= VK_SHADOW_RESOLUTION_POOL_COUNT ||
        !vk_shadow.resources_ok) {
        vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
        vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
        return false;
    }

    if (required_pages == 0) {
        if (pool_index == 0 && vk_shadow.page_capacity <= 1) {
            vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
            vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
            return false;
        }
        vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
        if (vk_shadow_pool_shrink_stable_frames[pool_index] < UINT32_MAX) {
            vk_shadow_pool_shrink_stable_frames[pool_index]++;
        }
        return vk_shadow_pool_shrink_stable_frames[pool_index] >=
            VK_Shadow_ShrinkDelay();
    }

    if (required_pages >= vk_shadow.page_capacity) {
        vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
        vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
        return false;
    }

    uint32_t target_capacity;
    if (!VK_Shadow_GrowPageCapacity(0, required_pages, &target_capacity) ||
        target_capacity >= vk_shadow.page_capacity) {
        vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
        vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
        return false;
    }

    if (vk_shadow_pool_shrink_target_capacity[pool_index] !=
        target_capacity) {
        vk_shadow_pool_shrink_target_capacity[pool_index] = target_capacity;
        vk_shadow_pool_shrink_stable_frames[pool_index] = 1;
    } else if (vk_shadow_pool_shrink_stable_frames[pool_index] <
               UINT32_MAX) {
        vk_shadow_pool_shrink_stable_frames[pool_index]++;
    }
    return vk_shadow_pool_shrink_stable_frames[pool_index] >=
        VK_Shadow_ShrinkDelay();
}

static bool VK_Shadow_DepthFormatUsable(VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_shadow.ctx->physical_device,
                                        format, &props);
    VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static bool VK_Shadow_FormatSupportsLinearFiltering(VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_shadow.ctx->physical_device,
                                        format, &props);
    return (props.optimalTilingFeatures &
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
}

static VkFormat VK_Shadow_ChooseDepthFormat(bool *linear_filtering)
{
    static const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
    };

    if (linear_filtering) {
        *linear_filtering = false;
    }
    for (size_t i = 0; i < q_countof(candidates); i++) {
        if (VK_Shadow_DepthFormatUsable(candidates[i]) &&
            VK_Shadow_FormatSupportsLinearFiltering(candidates[i])) {
            if (linear_filtering) {
                *linear_filtering = true;
            }
            return candidates[i];
        }
    }
    for (size_t i = 0; i < q_countof(candidates); i++) {
        if (VK_Shadow_DepthFormatUsable(candidates[i])) {
            return candidates[i];
        }
    }
    return VK_FORMAT_UNDEFINED;
}

static bool VK_Shadow_ColorFormatUsable(VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_shadow.ctx->physical_device,
                                        format, &props);
    VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static bool VK_Shadow_ColorFormatMipBlitUsable(VkFormat format)
{
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_shadow.ctx->physical_device,
                                        format, &props);
    VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static bool VK_Shadow_FormatIsFp32(VkFormat format)
{
    return format == VK_FORMAT_R32G32_SFLOAT ||
           format == VK_FORMAT_R32G32B32A32_SFLOAT;
}

static float VK_Shadow_EvsmExponent(void)
{
    return VK_Shadow_FormatIsFp32(vk_shadow_preferred_evsm_format)
        ? VK_SHADOW_EVSM_EXPONENT_FP32
        : VK_SHADOW_EVSM_EXPONENT_FP16;
}

static void VK_Shadow_ViewLinearDepthParams(const shadow_view_desc_t *view,
                                            float *out_near,
                                            float *out_inv_range)
{
    if (!view || view->view_type == SHADOW_VIEW_SUN_CASCADE) {
        if (out_near) {
            *out_near = 0.0f;
        }
        if (out_inv_range) {
            *out_inv_range = 0.0f;
        }
        return;
    }
    float near_z = max(view->near_z, 1.0f);
    float far_z = max(view->far_z, near_z + 1.0f);
    if (out_near) {
        *out_near = near_z;
    }
    if (out_inv_range) {
        *out_inv_range = 1.0f / (far_z - near_z);
    }
}

static VkFormat VK_Shadow_ChooseMomentFormat(bool evsm4, bool *linear_filtering)
{
    // EVSM4 stores 4 channels (pos, pos^2, neg, neg^2); prefer 32-bit float
    // when linear filtering and mipmap blits are supported so high warp
    // exponents avoid FP16 quantization, falling back to RGBA16F.
    // VSM stores 2 channels (d, d^2); prefer R32G32F when linear+blit is
    // supported, falling back to R16G16F (50% VRAM vs RGBA16F) and RGBA16F.
    static const VkFormat evsm_candidates[] = {
        VK_FORMAT_R32G32B32A32_SFLOAT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
    };
    static const VkFormat vsm_candidates[] = {
        VK_FORMAT_R32G32_SFLOAT,
        VK_FORMAT_R16G16_SFLOAT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_R32G32B32A32_SFLOAT,
    };
    const VkFormat *candidates = evsm4 ? evsm_candidates : vsm_candidates;
    const size_t count = evsm4 ? q_countof(evsm_candidates)
                               : q_countof(vsm_candidates);

    if (linear_filtering) {
        *linear_filtering = false;
    }
    for (size_t i = 0; i < count; i++) {
        if (VK_Shadow_ColorFormatUsable(candidates[i]) &&
            VK_Shadow_FormatSupportsLinearFiltering(candidates[i]) &&
            VK_Shadow_ColorFormatMipBlitUsable(candidates[i])) {
            if (linear_filtering) {
                *linear_filtering = true;
            }
            return candidates[i];
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (VK_Shadow_ColorFormatUsable(candidates[i]) &&
            VK_Shadow_FormatSupportsLinearFiltering(candidates[i])) {
            if (linear_filtering) {
                *linear_filtering = true;
            }
            return candidates[i];
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (VK_Shadow_ColorFormatUsable(candidates[i])) {
            return candidates[i];
        }
    }
    return VK_FORMAT_UNDEFINED;
}

static const char *VK_Shadow_MomentFormatName(VkFormat format)
{
    switch (format) {
    case VK_FORMAT_R16G16_SFLOAT:
        return "R16G16F";
    case VK_FORMAT_R32G32_SFLOAT:
        return "R32G32F";
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return "R16G16B16A16F";
    case VK_FORMAT_R32G32B32A32_SFLOAT:
        return "R32G32B32A32F";
    default:
        return "unknown";
    }
}

static int VK_Shadow_MipLevels(int resolution, bool mips_supported)
{
    if (!mips_supported) {
        return 1;
    }

    // Receiver shaders clamp moment LOD to [0, 1.5]; capping at 3 mip levels
    // reduces per-frame moment blits/barriers from 10/31 down to 2/7.
    int levels = 1;
    while (resolution > 1 && levels < VK_SHADOW_MAX_MOMENT_MIPS) {
        resolution >>= 1;
        levels++;
    }
    return levels;
}

static void VK_Shadow_Ortho(float xmin, float xmax, float ymin, float ymax,
                            float znear, float zfar, mat4_t matrix)
{
    float width = xmax - xmin;
    float height = ymax - ymin;
    float depth = zfar - znear;

    matrix[0] = 2.0f / width;
    matrix[4] = 0.0f;
    matrix[8] = 0.0f;
    matrix[12] = -(xmax + xmin) / width;

    matrix[1] = 0.0f;
    matrix[5] = 2.0f / height;
    matrix[9] = 0.0f;
    matrix[13] = -(ymax + ymin) / height;

    matrix[2] = 0.0f;
    matrix[6] = 0.0f;
    matrix[10] = -2.0f / depth;
    matrix[14] = -(zfar + znear) / depth;

    matrix[3] = 0.0f;
    matrix[7] = 0.0f;
    matrix[11] = 0.0f;
    matrix[15] = 1.0f;
}

static void VK_Shadow_BuildPush(const shadow_view_desc_t *view,
                                float out_view_proj[16])
{
    mat4_t view_mat, proj_mat;
    Matrix_FromOriginAxis(view->origin, view->axis, view_mat);

    if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
        float half = max(view->ortho_size * 0.5f, 64.0f);
        float near_z = max(view->near_z, 0.0f);
        float far_z = max(view->far_z, near_z + 1.0f);
        VK_Shadow_Ortho(-half, half, -half, half, -far_z, -near_z, proj_mat);
    } else {
        float near_z = max(view->near_z, 1.0f);
        float far_z = max(view->far_z, near_z + 1.0f);
        Matrix_Frustum(view->fov_x, view->fov_y, 1.0f, near_z, far_z, proj_mat);
    }
    Matrix_Multiply(proj_mat, view_mat, out_view_proj);
}

static void VK_Shadow_DestroyBufferPair(VkBuffer *buffer, VkDeviceMemory *memory,
                                        void **mapped, size_t *bytes)
{
    if (mapped) {
        *mapped = NULL;
    }
    if (buffer && *buffer && vk_shadow.ctx && vk_shadow.ctx->device) {
        VkBuffer buf = *buffer;
        vkDestroyBuffer(vk_shadow.ctx->device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_shadow.ctx, buf);
        *buffer = VK_NULL_HANDLE;
    }
    if (memory) {
        *memory = VK_NULL_HANDLE;
    }
    if (bytes) {
        *bytes = 0;
    }
}

static void VK_Shadow_DestroyVertexBuffer(vk_shadow_frame_resources_t *frame)
{
    if (!frame || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    VK_Shadow_DestroyBufferPair(&frame->vertex_staging_buffer,
                                &frame->vertex_staging_memory,
                                &frame->vertex_staging_mapped, NULL);
    VK_Shadow_DestroyBufferPair(&frame->vertex_buffer, &frame->vertex_memory,
                                NULL, &frame->vertex_buffer_bytes);
    frame->vertex_upload_bytes = 0;
    frame->vertex_upload_recorded = false;
}

static void VK_Shadow_DestroyFrameRippleResources(vk_shadow_frame_resources_t *frame)
{
    if (!frame || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    VkDevice device = vk_shadow.ctx->device;
    if (frame->ripple_view) {
        vkDestroyImageView(device, frame->ripple_view, NULL);
        frame->ripple_view = VK_NULL_HANDLE;
    }
    if (frame->ripple_image) {
        VkImage img = frame->ripple_image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_shadow.ctx, img);
        frame->ripple_image = VK_NULL_HANDLE;
    }
    frame->ripple_memory = VK_NULL_HANDLE;
    if (frame->ripple_staging_buffer) {
        VkBuffer buf = frame->ripple_staging_buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_shadow.ctx, buf);
        frame->ripple_staging_buffer = VK_NULL_HANDLE;
    }
    frame->ripple_staging_memory = VK_NULL_HANDLE;
    frame->ripple_staging_mapped = NULL;
    frame->ripple_size = 0;
    frame->ripple_initialized = false;
    frame->ripple_uploaded_gen = 0;
}

static void VK_Shadow_DestroyFrameHazeResources(vk_shadow_frame_resources_t *frame)
{
    if (!frame || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    VkDevice device = vk_shadow.ctx->device;
    if (frame->haze_view) {
        vkDestroyImageView(device, frame->haze_view, NULL);
        frame->haze_view = VK_NULL_HANDLE;
    }
    if (frame->haze_image) {
        VkImage img = frame->haze_image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_shadow.ctx, img);
        frame->haze_image = VK_NULL_HANDLE;
    }
    frame->haze_memory = VK_NULL_HANDLE;
    if (frame->haze_staging_buffer) {
        VkBuffer buf = frame->haze_staging_buffer;
        vkDestroyBuffer(device, buf, NULL);
        VK_Alloc_FreeBuffer(vk_shadow.ctx, buf);
        frame->haze_staging_buffer = VK_NULL_HANDLE;
    }
    frame->haze_staging_memory = VK_NULL_HANDLE;
    frame->haze_staging_mapped = NULL;
    frame->haze_size = 0;
    frame->haze_initialized = false;
    frame->haze_uploaded_gen = 0;
}

static void VK_Shadow_DestroyFrameGpuBuffers(vk_shadow_frame_resources_t *frame)
{
    if (!frame) {
        return;
    }
    VK_Shadow_DestroyFrameHazeResources(frame);
    VK_Shadow_DestroyFrameRippleResources(frame);
    VK_Shadow_DestroyVertexBuffer(frame);
    VK_Shadow_DestroyBufferPair(&frame->world_index_buffer,
                                &frame->world_index_memory,
                                (void **)&frame->world_index_mapped,
                                &frame->world_index_buffer_bytes);
    VK_Shadow_DestroyBufferPair(&frame->instance_buffer,
                                &frame->instance_memory,
                                (void **)&frame->instance_mapped,
                                &frame->instance_buffer_bytes);
    VK_Shadow_DestroyBufferPair(&frame->md5_joint_buffer,
                                &frame->md5_joint_memory,
                                (void **)&frame->md5_joint_mapped,
                                &frame->md5_joint_buffer_bytes);
    frame->md5_bound_weight_buffer = VK_NULL_HANDLE;
    frame->md5_bound_weight_bytes = 0;
    frame->md5_bound_joint_buffer = VK_NULL_HANDLE;
    frame->md5_bound_joint_bytes = 0;
}

static bool VK_Shadow_GrowStreamBuffer(size_t current, size_t needed,
                                       size_t *out_capacity)
{
    if (!out_capacity || !needed) {
        Com_SetLastError("Vulkan shadow: invalid stream buffer capacity request");
        return false;
    }

    size_t capacity = current ? current : VK_SHADOW_STREAM_BUFFER_MIN_BYTES;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }

    *out_capacity = capacity;
    return true;
}

static bool VK_Shadow_EnsureHostBuffer(VkBuffer *buffer, VkDeviceMemory *memory,
                                       void **mapped, size_t *buffer_bytes,
                                       size_t needed_bytes,
                                       VkBufferUsageFlags usage,
                                       const char *label)
{
    if (needed_bytes == 0) {
        return true;
    }
    if (!vk_shadow.ctx || !vk_shadow.ctx->device) {
        return false;
    }
    if (*buffer && *memory && *mapped && *buffer_bytes >= needed_bytes) {
        return true;
    }

    size_t capacity = 0;
    if (!VK_Shadow_GrowStreamBuffer(*buffer_bytes, needed_bytes, &capacity)) {
        return false;
    }

    VK_Shadow_DestroyBufferPair(buffer, memory, mapped, buffer_bytes);

    VkBufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = capacity,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(vk_shadow.ctx->device, &info, NULL,
                                        buffer), label)) {
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, *buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    memory, mapped, label)) {
        VK_Shadow_DestroyBufferPair(buffer, memory, mapped, buffer_bytes);
        return false;
    }
    *buffer_bytes = capacity;
    return true;
}

static void VK_Shadow_DestroyUniformBuffer(vk_shadow_frame_resources_t *frame)
{
    if (!frame || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    VK_Shadow_DestroyBufferPair(&frame->gi_ssbo_buffer,
                                &frame->gi_ssbo_memory,
                                (void **)&frame->gi_ssbo_mapped, NULL);
    VK_Shadow_DestroyBufferPair(&frame->page_ssbo_buffer,
                                &frame->page_ssbo_memory,
                                (void **)&frame->page_ssbo_mapped, NULL);
    VK_Shadow_DestroyBufferPair(&frame->dlight_ssbo_buffer,
                                &frame->dlight_ssbo_memory,
                                (void **)&frame->dlight_ssbo_mapped, NULL);
    VK_Shadow_DestroyBufferPair(&frame->cluster_buffer, &frame->cluster_memory,
                                NULL, NULL);
    VK_Shadow_DestroyBufferPair(&frame->uniform_buffer, &frame->uniform_memory,
                                &frame->uniform_mapped, NULL);
}

static bool VK_Shadow_CreateUniformBuffer(vk_shadow_frame_resources_t *frame)
{
    if (!frame) {
        return false;
    }
    VkDevice device = vk_shadow.ctx->device;
    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = sizeof(vk_shadow.uniform),
        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &buffer_info, NULL,
                                        &frame->uniform_buffer),
                         "vkCreateBuffer(shadow uniforms)")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->uniform_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->uniform_memory,
                                    &frame->uniform_mapped,
                                    "shadow uniforms")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }

    VkBufferCreateInfo cluster_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = R_LIGHT_CLUSTER_BUFFER_BYTES_SSBO,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &cluster_info, NULL,
                                        &frame->cluster_buffer),
                         "vkCreateBuffer(light clusters)")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->cluster_buffer,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    &frame->cluster_memory, NULL,
                                    "light clusters")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }

    VkBufferCreateInfo dlight_ssbo_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = (VkDeviceSize)(sizeof(vk_shadow_uniform_dlight_t) *
                               R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO),
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &dlight_ssbo_info, NULL,
                                        &frame->dlight_ssbo_buffer),
                         "vkCreateBuffer(light table ssbo)")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->dlight_ssbo_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->dlight_ssbo_memory,
                                    (void **)&frame->dlight_ssbo_mapped,
                                    "light table ssbo")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }
    memset(frame->dlight_ssbo_mapped, 0,
           sizeof(vk_shadow_uniform_dlight_t) * R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO);

    VkBufferCreateInfo page_ssbo_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = (VkDeviceSize)(sizeof(vk_shadow_uniform_page_t) *
                               VK_SHADOW_MAX_PAGES),
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &page_ssbo_info, NULL,
                                        &frame->page_ssbo_buffer),
                         "vkCreateBuffer(shadow page table ssbo)")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->page_ssbo_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->page_ssbo_memory,
                                    (void **)&frame->page_ssbo_mapped,
                                    "shadow page table ssbo")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }
    memset(frame->page_ssbo_mapped, 0,
           sizeof(vk_shadow_uniform_page_t) * VK_SHADOW_MAX_PAGES);

    VkBufferCreateInfo gi_ssbo_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = (VkDeviceSize)(sizeof(float) * 4u * R_GI_GRID_CELLS),
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &gi_ssbo_info, NULL,
                                        &frame->gi_ssbo_buffer),
                         "vkCreateBuffer(gi grid ssbo)")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }
    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->gi_ssbo_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->gi_ssbo_memory,
                                    (void **)&frame->gi_ssbo_mapped,
                                    "gi grid ssbo")) {
        VK_Shadow_DestroyUniformBuffer(frame);
        return false;
    }
    memset(frame->gi_ssbo_mapped, 0, sizeof(float) * 4u * R_GI_GRID_CELLS);

    memset(&vk_shadow.uniform, 0, sizeof(vk_shadow.uniform));
    memcpy(vk_shadow.uniform.r10_pbr, vk_shadow.saved_r10_pbr, sizeof(vk_shadow.uniform.r10_pbr));
    memcpy(vk_shadow.uniform.r10_pbr2, vk_shadow.saved_r10_pbr2, sizeof(vk_shadow.uniform.r10_pbr2));
    memcpy(vk_shadow.uniform.r16_pbr_ext, vk_shadow.saved_r16_pbr_ext, sizeof(vk_shadow.uniform.r16_pbr_ext));
    memcpy(vk_shadow.uniform.r18_shadow_fx, vk_shadow.saved_r18_shadow_fx, sizeof(vk_shadow.uniform.r18_shadow_fx));
    memcpy(vk_shadow.uniform.r15_cookies, vk_shadow.saved_r15_cookies, sizeof(vk_shadow.uniform.r15_cookies));
    memcpy(vk_shadow.uniform.r14_ssr, vk_shadow.saved_r14_ssr, sizeof(vk_shadow.uniform.r14_ssr));
    memcpy(vk_shadow.uniform.player_vis_rim_color, vk_shadow.saved_player_vis_rim_color, sizeof(vk_shadow.uniform.player_vis_rim_color));
    memcpy(vk_shadow.uniform.player_vis_rim_params, vk_shadow.saved_player_vis_rim_params, sizeof(vk_shadow.uniform.player_vis_rim_params));
    if (vk_shadow.has_saved_liquid) {
        memcpy(vk_shadow.uniform.liquid_wave, vk_shadow.saved_liquid.wave, sizeof(vk_shadow.uniform.liquid_wave));
        memcpy(vk_shadow.uniform.liquid_optics, vk_shadow.saved_liquid.optics, sizeof(vk_shadow.uniform.liquid_optics));
        memcpy(vk_shadow.uniform.liquid_surface, vk_shadow.saved_liquid.surface, sizeof(vk_shadow.uniform.liquid_surface));
        memcpy(vk_shadow.uniform.liquid_bounds, vk_shadow.saved_liquid.bounds, sizeof(vk_shadow.uniform.liquid_bounds));
        memcpy(vk_shadow.uniform.liquid_flags, vk_shadow.saved_liquid.flags, sizeof(vk_shadow.uniform.liquid_flags));
        memcpy(vk_shadow.uniform.liquid_view_right, vk_shadow.saved_liquid.view_right, sizeof(vk_shadow.uniform.liquid_view_right));
        memcpy(vk_shadow.uniform.liquid_view_up, vk_shadow.saved_liquid.view_up, sizeof(vk_shadow.uniform.liquid_view_up));
    }
    vk_shadow.uniform.sun[0] = -1.0f;
    return true;
}

static void VK_Shadow_DestroyClusterPipeline(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    VkDevice device = vk_shadow.ctx->device;
    if (vk_shadow.cluster_pipeline) {
        vkDestroyPipeline(device, vk_shadow.cluster_pipeline, NULL);
        vk_shadow.cluster_pipeline = VK_NULL_HANDLE;
    }
    if (vk_shadow.cluster_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_shadow.cluster_pipeline_layout, NULL);
        vk_shadow.cluster_pipeline_layout = VK_NULL_HANDLE;
    }
    vk_shadow.cluster_active = false;
}

static void VK_Shadow_CreateClusterPipeline(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device ||
        !vk_shadow.ctx->compute_supported || !vk_shadow.descriptor_set_layout) {
        return;
    }

    VkDevice device = vk_shadow.ctx->device;
    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &vk_shadow.descriptor_set_layout,
    };
    if (!VK_Shadow_Check(vkCreatePipelineLayout(device, &layout_info, NULL,
                                                &vk_shadow.cluster_pipeline_layout),
                         "vkCreatePipelineLayout(light cluster compute)")) {
        return;
    }

    VkShaderModule comp_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo shader_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_light_cluster_comp_spv_size,
        .pCode = vk_light_cluster_comp_spv,
    };
    if (!VK_Shadow_Check(vkCreateShaderModule(device, &shader_info, NULL,
                                              &comp_shader),
                         "vkCreateShaderModule(light cluster compute)")) {
        VK_Shadow_DestroyClusterPipeline();
        return;
    }

    VkComputePipelineCreateInfo pipe_info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = comp_shader,
            .pName = "main",
        },
        .layout = vk_shadow.cluster_pipeline_layout,
    };
    bool ok = VK_Shadow_Check(
        vkCreateComputePipelines(device, vk_shadow.ctx->pipeline_cache, 1,
                                 &pipe_info, NULL, &vk_shadow.cluster_pipeline),
        "vkCreateComputePipelines(light cluster)");
    vkDestroyShaderModule(device, comp_shader, NULL);
    if (!ok) {
        VK_Shadow_DestroyClusterPipeline();
    }
}

static void VK_Shadow_DestroyDescriptors(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    VkDevice device = vk_shadow.ctx->device;
    if (vk_shadow.descriptor_pool) {
        vkDestroyDescriptorPool(device, vk_shadow.descriptor_pool, NULL);
        vk_shadow.descriptor_pool = VK_NULL_HANDLE;
        for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
            vk_shadow.frame_resources[i].descriptor_set = VK_NULL_HANDLE;
            vk_shadow.frame_resources[i].md5_descriptor_set = VK_NULL_HANDLE;
        }
    }
    if (vk_shadow.descriptor_set_layout) {
        vkDestroyDescriptorSetLayout(device, vk_shadow.descriptor_set_layout,
                                     NULL);
        vk_shadow.descriptor_set_layout = VK_NULL_HANDLE;
    }
    if (vk_shadow.md5_descriptor_set_layout) {
        vkDestroyDescriptorSetLayout(device, vk_shadow.md5_descriptor_set_layout,
                                     NULL);
        vk_shadow.md5_descriptor_set_layout = VK_NULL_HANDLE;
    }
    if (vk_shadow.material_descriptor_set_layout) {
        vkDestroyDescriptorSetLayout(device,
                                     vk_shadow.material_descriptor_set_layout,
                                     NULL);
        vk_shadow.material_descriptor_set_layout = VK_NULL_HANDLE;
    }
}

static bool VK_Shadow_CreateDescriptors(void)
{
    VkDevice device = vk_shadow.ctx->device;
    VkDescriptorSetLayoutBinding bindings[15] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = VK_SHADOW_RESOLUTION_POOL_COUNT,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT |
                          VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT |
                          VK_SHADER_STAGE_FRAGMENT_BIT |
                          VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = VK_SHADOW_RESOLUTION_POOL_COUNT,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 3,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = VK_SHADOW_RESOLUTION_POOL_COUNT,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 4,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT |
                          VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 5,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT |
                          VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 6,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT |
                          VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 7,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 8,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 9,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 10,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 11,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 12,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT |
                          VK_SHADER_STAGE_COMPUTE_BIT,
        },
        {
            .binding = 13,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 14,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT |
                          VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(bindings),
        .pBindings = bindings,
    };
    if (!VK_Shadow_Check(vkCreateDescriptorSetLayout(device, &layout_info,
                                                     NULL,
                                                     &vk_shadow.descriptor_set_layout),
                         "vkCreateDescriptorSetLayout(shadow)")) {
        return false;
    }

    // Shadow initialization precedes VK_UI_Init. Keep an explicitly equivalent
    // four-sampler layout here so later VK_UI image descriptor sets remain
    // pipeline-compatible without introducing an init-order dependency.
    VkDescriptorSetLayoutBinding material_bindings[4] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 3,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo material_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(material_bindings),
        .pBindings = material_bindings,
    };
    if (!VK_Shadow_Check(vkCreateDescriptorSetLayout(
                              device, &material_layout_info, NULL,
                              &vk_shadow.material_descriptor_set_layout),
                         "vkCreateDescriptorSetLayout(shadow material)")) {
        VK_Shadow_DestroyDescriptors();
        return false;
    }

    VkDescriptorSetLayoutBinding md5_bindings[2] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        },
        {
            .binding = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo md5_layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(md5_bindings),
        .pBindings = md5_bindings,
    };
    if (!VK_Shadow_Check(vkCreateDescriptorSetLayout(
                              device, &md5_layout_info, NULL,
                              &vk_shadow.md5_descriptor_set_layout),
                         "vkCreateDescriptorSetLayout(shadow md5)")) {
        VK_Shadow_DestroyDescriptors();
        return false;
    }

    VkDescriptorPoolSize pool_sizes[3] = {
        {
            .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = (3 * VK_SHADOW_RESOLUTION_POOL_COUNT + 6) *
                               VK_MAX_FRAMES_IN_FLIGHT,
        },
        {
            .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = VK_MAX_FRAMES_IN_FLIGHT,
        },
        {
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 7 * VK_MAX_FRAMES_IN_FLIGHT,
        },
    };
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 2 * VK_MAX_FRAMES_IN_FLIGHT,
        .poolSizeCount = q_countof(pool_sizes),
        .pPoolSizes = pool_sizes,
    };
    if (!VK_Shadow_Check(vkCreateDescriptorPool(device, &pool_info, NULL,
                                                &vk_shadow.descriptor_pool),
                         "vkCreateDescriptorPool(shadow)")) {
        VK_Shadow_DestroyDescriptors();
        return false;
    }

    VkDescriptorSetLayout set_layouts[VK_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        set_layouts[i] = vk_shadow.descriptor_set_layout;
    }
    VkDescriptorSetAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_shadow.descriptor_pool,
        .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT,
        .pSetLayouts = set_layouts,
    };
    VkDescriptorSet descriptor_sets[VK_MAX_FRAMES_IN_FLIGHT];
    if (!VK_Shadow_Check(vkAllocateDescriptorSets(device, &alloc_info,
                                                  descriptor_sets),
                         "vkAllocateDescriptorSets(shadow)")) {
        VK_Shadow_DestroyDescriptors();
        return false;
    }
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_shadow.frame_resources[i].descriptor_set = descriptor_sets[i];
    }

    VkDescriptorSetLayout md5_set_layouts[VK_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        md5_set_layouts[i] = vk_shadow.md5_descriptor_set_layout;
    }
    alloc_info.pSetLayouts = md5_set_layouts;
    VkDescriptorSet md5_sets[VK_MAX_FRAMES_IN_FLIGHT];
    if (!VK_Shadow_Check(vkAllocateDescriptorSets(device, &alloc_info,
                                                  md5_sets),
                         "vkAllocateDescriptorSets(shadow md5)")) {
        VK_Shadow_DestroyDescriptors();
        return false;
    }
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_shadow.frame_resources[i].md5_descriptor_set = md5_sets[i];
    }
    return true;
}

static void VK_Shadow_UpdateFrameDescriptorSet(uint32_t frame_index)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device ||
        frame_index >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }

    const uint32_t active_slot =
        VK_Shadow_SlotForFrame(frame_index, vk_shadow.slot_count);
    VkImageView fallback_depth_view = vk_shadow.slots[active_slot].array_view;
    VkSampler fallback_depth_sampler = vk_shadow.sampler;
    VkSampler fallback_compare_sampler = vk_shadow.compare_sampler;
    VkImageView fallback_moment_view =
        vk_shadow.slots[active_slot].moment_array_view;
    VkSampler fallback_moment_sampler = vk_shadow.moment_sampler;
    if (!fallback_depth_view || !fallback_depth_sampler ||
        !fallback_compare_sampler) {
        for (uint32_t pool_index = 0;
             pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
            const vk_shadow_resources_t *candidate =
                VK_Shadow_ParkedResolutionPool(pool_index);
            if (!candidate || !candidate->resources_ok ||
                !candidate->sampler || !candidate->compare_sampler) {
                continue;
            }
            uint32_t slot =
                VK_Shadow_SlotForFrame(frame_index, candidate->slot_count);
            if (!candidate->slots[slot].array_view) {
                continue;
            }
            fallback_depth_view = candidate->slots[slot].array_view;
            fallback_depth_sampler = candidate->sampler;
            fallback_compare_sampler = candidate->compare_sampler;
            fallback_moment_view = candidate->slots[slot].moment_array_view;
            fallback_moment_sampler = candidate->moment_sampler;
            break;
        }
    }
    if (!fallback_depth_view || !fallback_depth_sampler ||
        !fallback_compare_sampler) {
        return;
    }

    VkDescriptorImageInfo image_infos[VK_SHADOW_RESOLUTION_POOL_COUNT];
    VkDescriptorImageInfo compare_infos[VK_SHADOW_RESOLUTION_POOL_COUNT];
    VkDescriptorImageInfo moment_infos[VK_SHADOW_RESOLUTION_POOL_COUNT];
    for (uint32_t pool_index = 0;
         pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
        const vk_shadow_resources_t *parked =
            VK_Shadow_ParkedResolutionPool(pool_index);
        const bool is_active = (pool_index == vk_shadow_active_resolution_pool);
        const bool pool_valid = is_active
            ? vk_shadow.resources_ok
            : (parked && parked->resources_ok);
        const uint32_t slot = is_active
            ? active_slot
            : (parked ? VK_Shadow_SlotForFrame(frame_index, parked->slot_count) : 0u);
        const VkImageView cand_depth = is_active
            ? vk_shadow.slots[slot].array_view
            : (parked ? parked->slots[slot].array_view : VK_NULL_HANDLE);
        const VkSampler cand_sampler = is_active
            ? vk_shadow.sampler
            : (parked ? parked->sampler : VK_NULL_HANDLE);
        const VkSampler cand_compare = is_active
            ? vk_shadow.compare_sampler
            : (parked ? parked->compare_sampler : VK_NULL_HANDLE);
        const VkImageView cand_moment = is_active
            ? vk_shadow.slots[slot].moment_array_view
            : (parked ? parked->slots[slot].moment_array_view : VK_NULL_HANDLE);
        const VkSampler cand_moment_sampler = is_active
            ? vk_shadow.moment_sampler
            : (parked ? parked->moment_sampler : VK_NULL_HANDLE);

        const VkImageView depth_view = (pool_valid && cand_depth)
            ? cand_depth : fallback_depth_view;
        const VkSampler depth_sampler = (pool_valid && cand_sampler)
            ? cand_sampler : fallback_depth_sampler;
        const VkSampler compare_sampler = (pool_valid && cand_compare)
            ? cand_compare : fallback_compare_sampler;
        const bool has_moments = (pool_valid && cand_moment != VK_NULL_HANDLE)
            ? true
            : (!pool_valid && fallback_moment_view != VK_NULL_HANDLE);
        const VkImageView moment_view = has_moments
            ? ((pool_valid && cand_moment) ? cand_moment : fallback_moment_view)
            : depth_view;
        const VkSampler moment_sampler = (has_moments && cand_moment_sampler)
            ? cand_moment_sampler
            : (has_moments && fallback_moment_sampler
                   ? fallback_moment_sampler
                   : depth_sampler);
        image_infos[pool_index] = (VkDescriptorImageInfo) {
            .sampler = depth_sampler,
            .imageView = depth_view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
        compare_infos[pool_index] = (VkDescriptorImageInfo) {
            .sampler = compare_sampler,
            .imageView = depth_view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
        moment_infos[pool_index] = (VkDescriptorImageInfo) {
            .sampler = moment_sampler,
            .imageView = moment_view,
            .imageLayout = has_moments
                ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
    }

    vk_shadow_frame_resources_t *frame = &vk_shadow.frame_resources[frame_index];
    if (!frame->descriptor_set || !frame->uniform_buffer ||
        !frame->cluster_buffer || !frame->dlight_ssbo_buffer ||
        !frame->page_ssbo_buffer || !frame->gi_ssbo_buffer) {
        return;
    }
    VkDescriptorBufferInfo buffer_info = {
        .buffer = frame->uniform_buffer,
        .offset = 0,
        .range = sizeof(vk_shadow.uniform),
    };
    VkDescriptorBufferInfo cluster_info = {
        .buffer = frame->cluster_buffer,
        .offset = 0,
        .range = R_LIGHT_CLUSTER_BUFFER_BYTES_SSBO,
    };
    VkDescriptorBufferInfo light_table_info = {
        .buffer = frame->dlight_ssbo_buffer,
        .offset = 0,
        .range = sizeof(vk_shadow_uniform_dlight_t) *
                 R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO,
    };
    VkDescriptorBufferInfo page_table_info = {
        .buffer = frame->page_ssbo_buffer,
        .offset = 0,
        .range = sizeof(vk_shadow_uniform_page_t) * VK_SHADOW_MAX_PAGES,
    };
    VkDescriptorBufferInfo gi_grid_info = {
        .buffer = frame->gi_ssbo_buffer,
        .offset = 0,
        .range = sizeof(float) * 4u * R_GI_GRID_CELLS,
    };
    VkImageView vol_froxel_view = VK_Volumetrics_GetFroxelImageView();
    VkSampler vol_linear_sampler = VK_Volumetrics_GetLinearSampler();
    VkDescriptorImageInfo vol_froxel_info = {
        .sampler = vol_linear_sampler,
        .imageView = vol_froxel_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkImageView pbr_brdf_view = VK_PBR_GetBrdfLutView();
    VkImageView pbr_ibl_view  = VK_PBR_GetIblEnvView();
    VkImageView cookie_view   = VK_PBR_GetCookieAtlasView();
    VkImageView liq_atlas_view = VK_PBR_GetLiquidAtlasView();
    VkImageView liq_ripple_view = frame->ripple_view
        ? frame->ripple_view : VK_PBR_GetDummyRippleView();
    VkSampler pbr_clamp_smp   = VK_PBR_GetLinearClampSampler();
    VkSampler pbr_repeat_smp  = VK_PBR_GetLinearRepeatSampler();
    VkSampler pbr_ibl_smp     = VK_PBR_GetIblSampler();
    VkDeviceSize pbr_probes_sz = 0;
    VkBuffer pbr_probes_buf   = VK_PBR_GetProbesBuffer(frame_index, &pbr_probes_sz);
    VkDescriptorImageInfo pbr_brdf_info = {
        .sampler = pbr_clamp_smp,
        .imageView = pbr_brdf_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo pbr_ibl_info = {
        .sampler = pbr_ibl_smp,
        .imageView = pbr_ibl_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo cookie_info = {
        .sampler = pbr_clamp_smp,
        .imageView = cookie_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo liq_atlas_info = {
        .sampler = pbr_repeat_smp,
        .imageView = liq_atlas_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo liq_ripple_info = {
        .sampler = pbr_clamp_smp,
        .imageView = liq_ripple_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorBufferInfo pbr_probes_info = {
        .buffer = pbr_probes_buf,
        .offset = 0,
        .range = pbr_probes_sz,
    };
    VkWriteDescriptorSet writes[15];
    uint32_t write_count = 0;
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 0,
        .descriptorCount = VK_SHADOW_RESOLUTION_POOL_COUNT,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = image_infos,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 1,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .pBufferInfo = &buffer_info,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 2,
        .descriptorCount = VK_SHADOW_RESOLUTION_POOL_COUNT,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = moment_infos,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 3,
        .descriptorCount = VK_SHADOW_RESOLUTION_POOL_COUNT,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = compare_infos,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 4,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &cluster_info,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 5,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &light_table_info,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 6,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &page_table_info,
    };
    writes[write_count++] = (VkWriteDescriptorSet){
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = frame->descriptor_set,
        .dstBinding = 7,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .pBufferInfo = &gi_grid_info,
    };
    const bool has_vol = (vol_froxel_view && vol_linear_sampler);
    if (has_vol) {
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 8,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &vol_froxel_info,
        };
    }
    const bool has_pbr = (pbr_brdf_view && pbr_ibl_view && pbr_clamp_smp && pbr_ibl_smp && pbr_probes_buf);
    if (has_pbr) {
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 9,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &pbr_brdf_info,
        };
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 10,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &pbr_ibl_info,
        };
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 11,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &pbr_probes_info,
        };
    }
    if (cookie_view && pbr_clamp_smp) {
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 12,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &cookie_info,
        };
    }
    if (liq_atlas_view && pbr_repeat_smp) {
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 13,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &liq_atlas_info,
        };
    }
    if (liq_ripple_view && pbr_clamp_smp) {
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->descriptor_set,
            .dstBinding = 14,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &liq_ripple_info,
        };
    }
    vkUpdateDescriptorSets(vk_shadow.ctx->device, write_count, writes,
                           0, NULL);
    frame->descriptor_generation = vk_shadow.descriptor_generation;
    frame->vol_descriptor_generation = has_vol
        ? VK_Volumetrics_GetResourceGeneration() : 0u;
    frame->pbr_descriptor_generation = has_pbr
        ? VK_PBR_GetResourceGeneration() : 0u;
}

static void VK_Shadow_UpdateDescriptorSet(void)
{
    vk_shadow.descriptor_generation++;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_Shadow_UpdateFrameDescriptorSet(i);
    }
}

static void VK_Shadow_MarkDescriptorsDirty(void)
{
    vk_shadow.descriptor_generation++;
    if (vk_shadow.frame_counter == 0) {
        for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
            VK_Shadow_UpdateFrameDescriptorSet(i);
        }
        return;
    }
    if (vk_shadow.ctx && vk_shadow.ctx->current_frame < VK_MAX_FRAMES_IN_FLIGHT) {
        VK_Shadow_UpdateFrameDescriptorSet(vk_shadow.ctx->current_frame);
    }
}

static void VK_Shadow_SyncCurrentFrameDescriptorSet(void)
{
    if (!vk_shadow.ctx || vk_shadow.ctx->current_frame >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }
    vk_shadow_frame_resources_t *frame =
        &vk_shadow.frame_resources[vk_shadow.ctx->current_frame];
    const uint32_t vol_gen = VK_Volumetrics_GetResourceGeneration();
    const uint32_t pbr_gen = VK_PBR_GetResourceGeneration();
    if (frame->descriptor_generation != vk_shadow.descriptor_generation ||
        (vol_gen && frame->vol_descriptor_generation != vol_gen) ||
        (pbr_gen && frame->pbr_descriptor_generation != pbr_gen)) {
        VK_Shadow_UpdateFrameDescriptorSet(vk_shadow.ctx->current_frame);
    }
}

static bool VK_Shadow_EnsureVertexBuffer(size_t bytes)
{
    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    if (bytes == 0) {
        return true;
    }
    if (!frame || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return false;
    }
    if (frame->vertex_buffer && frame->vertex_memory &&
        frame->vertex_staging_buffer && frame->vertex_staging_memory &&
        frame->vertex_staging_mapped && frame->vertex_buffer_bytes >= bytes) {
        return true;
    }

    size_t capacity;
    if (!VK_Shadow_GrowStreamBuffer(frame->vertex_buffer_bytes, bytes,
                                    &capacity)) {
        return false;
    }

    VK_Shadow_DestroyVertexBuffer(frame);

    VkDevice device = vk_shadow.ctx->device;
    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = capacity,
        .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &buffer_info, NULL,
                                        &frame->vertex_buffer),
                         "vkCreateBuffer(shadow vertices)")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->vertex_buffer,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    &frame->vertex_memory, NULL,
                                    "shadow vertices")) {
        VK_Shadow_DestroyVertexBuffer(frame);
        return false;
    }
    VkBufferCreateInfo staging_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = capacity,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Shadow_Check(vkCreateBuffer(device, &staging_info, NULL,
                                        &frame->vertex_staging_buffer),
                         "vkCreateBuffer(shadow vertex staging)")) {
        VK_Shadow_DestroyVertexBuffer(frame);
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->vertex_staging_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->vertex_staging_memory,
                                    &frame->vertex_staging_mapped,
                                    "shadow vertex staging")) {
        VK_Shadow_DestroyVertexBuffer(frame);
        return false;
    }

    frame->vertex_buffer_bytes = capacity;
    return true;
}

static void VK_Shadow_SwapResources(vk_shadow_resources_t *other)
{
    if (!other) {
        return;
    }

#define VK_SHADOW_SWAP_RESOURCE(type, field) \
    do { \
        type temporary = vk_shadow.field; \
        vk_shadow.field = other->field; \
        other->field = temporary; \
    } while (0)

    VK_SHADOW_SWAP_RESOURCE(bool, resources_ok);
    VK_SHADOW_SWAP_RESOURCE(bool, has_static_cache);
    VK_SHADOW_SWAP_RESOURCE(bool, moment_is_evsm);
    VK_SHADOW_SWAP_RESOURCE(uint32_t, slot_count);
    VK_SHADOW_SWAP_RESOURCE(VkFormat, depth_format);
    VK_SHADOW_SWAP_RESOURCE(VkFormat, moment_format);
    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        VK_SHADOW_SWAP_RESOURCE(vk_shadow_pool_slot_t, slots[s]);
    }
    VK_SHADOW_SWAP_RESOURCE(VkSampler, sampler);
    VK_SHADOW_SWAP_RESOURCE(VkSampler, compare_sampler);
    VK_SHADOW_SWAP_RESOURCE(VkSampler, moment_sampler);
    VK_SHADOW_SWAP_RESOURCE(VkRenderPass, render_pass);
    VK_SHADOW_SWAP_RESOURCE(VkRenderPass, render_pass_load);
    VK_SHADOW_SWAP_RESOURCE(VkPipelineLayout, pipeline_layout);
    VK_SHADOW_SWAP_RESOURCE(VkPipelineLayout, md5_pipeline_layout);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, pipeline_cull);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, alpha_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, world_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, world_pipeline_cull);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, world_alpha_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, bmodel_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, bmodel_pipeline_cull);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, bmodel_alpha_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, md2_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, md2_pipeline_cull);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, md5_pipeline);
    VK_SHADOW_SWAP_RESOURCE(VkPipeline, md5_pipeline_cull);
    VK_SHADOW_SWAP_RESOURCE(int, resolution);
    VK_SHADOW_SWAP_RESOURCE(int, mip_levels);
    VK_SHADOW_SWAP_RESOURCE(uint32_t, page_capacity);
    VK_SHADOW_SWAP_RESOURCE(shadow_storage_family_t, storage_family);

#undef VK_SHADOW_SWAP_RESOURCE
}

static void VK_Shadow_DestroySlot(VkDevice device, vk_shadow_pool_slot_t *slot,
                                  uint32_t page_capacity)
{
    if (!slot || !device) {
        return;
    }
    for (uint32_t i = 0; i < page_capacity && i < VK_SHADOW_MAX_PAGES; i++) {
        if (slot->framebuffers[i]) {
            vkDestroyFramebuffer(device, slot->framebuffers[i], NULL);
            slot->framebuffers[i] = VK_NULL_HANDLE;
        }
        if (slot->moment_layer_views[i]) {
            vkDestroyImageView(device, slot->moment_layer_views[i], NULL);
            slot->moment_layer_views[i] = VK_NULL_HANDLE;
        }
        if (slot->layer_views[i]) {
            vkDestroyImageView(device, slot->layer_views[i], NULL);
            slot->layer_views[i] = VK_NULL_HANDLE;
        }
    }
    if (slot->moment_array_view) {
        vkDestroyImageView(device, slot->moment_array_view, NULL);
        slot->moment_array_view = VK_NULL_HANDLE;
    }
    if (slot->array_view) {
        vkDestroyImageView(device, slot->array_view, NULL);
        slot->array_view = VK_NULL_HANDLE;
    }
    if (slot->static_moment_image) {
        VkImage img = slot->static_moment_image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_shadow.ctx, img);
        slot->static_moment_image = VK_NULL_HANDLE;
    }
    if (slot->static_image) {
        VkImage img = slot->static_image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_shadow.ctx, img);
        slot->static_image = VK_NULL_HANDLE;
    }
    if (slot->moment_image) {
        VkImage img = slot->moment_image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_shadow.ctx, img);
        slot->moment_image = VK_NULL_HANDLE;
    }
    if (slot->image) {
        VkImage img = slot->image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_shadow.ctx, img);
        slot->image = VK_NULL_HANDLE;
    }
    memset(slot, 0, sizeof(*slot));
    slot->layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

static void VK_Shadow_DestroySharedPipeCache(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device) {
        memset(vk_shadow.pipe_cache, 0, sizeof(vk_shadow.pipe_cache));
        vk_shadow.shared_sampler = VK_NULL_HANDLE;
        vk_shadow.shared_compare_sampler = VK_NULL_HANDLE;
        vk_shadow.shared_pipeline_layout = VK_NULL_HANDLE;
        vk_shadow.shared_md5_pipeline_layout = VK_NULL_HANDLE;
        return;
    }
    VkDevice device = vk_shadow.ctx->device;
    for (uint32_t i = 0; i < VK_SHADOW_PIPE_CACHE_SLOTS; ++i) {
        vk_shadow_pipe_cache_entry_t *e = &vk_shadow.pipe_cache[i];
        if (!e->in_use) {
            continue;
        }
        VkPipeline *pipes[] = {
            &e->pipeline, &e->pipeline_cull, &e->alpha_pipeline,
            &e->world_pipeline, &e->world_pipeline_cull, &e->world_alpha_pipeline,
            &e->bmodel_pipeline, &e->bmodel_pipeline_cull, &e->bmodel_alpha_pipeline,
            &e->md2_pipeline, &e->md2_pipeline_cull,
            &e->md5_pipeline, &e->md5_pipeline_cull,
        };
        for (size_t k = 0; k < q_countof(pipes); ++k) {
            if (*pipes[k]) {
                vkDestroyPipeline(device, *pipes[k], NULL);
                *pipes[k] = VK_NULL_HANDLE;
            }
        }
        if (e->render_pass_load) {
            vkDestroyRenderPass(device, e->render_pass_load, NULL);
        }
        if (e->render_pass) {
            vkDestroyRenderPass(device, e->render_pass, NULL);
        }
        memset(e, 0, sizeof(*e));
    }
    if (vk_shadow.shared_md5_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_shadow.shared_md5_pipeline_layout, NULL);
        vk_shadow.shared_md5_pipeline_layout = VK_NULL_HANDLE;
    }
    if (vk_shadow.shared_pipeline_layout) {
        vkDestroyPipelineLayout(device, vk_shadow.shared_pipeline_layout, NULL);
        vk_shadow.shared_pipeline_layout = VK_NULL_HANDLE;
    }
    if (vk_shadow.shared_compare_sampler) {
        vkDestroySampler(device, vk_shadow.shared_compare_sampler, NULL);
        vk_shadow.shared_compare_sampler = VK_NULL_HANDLE;
    }
    if (vk_shadow.shared_sampler) {
        vkDestroySampler(device, vk_shadow.shared_sampler, NULL);
        vk_shadow.shared_sampler = VK_NULL_HANDLE;
    }
}

static void VK_Shadow_DestroyResourceBundle(vk_shadow_resources_t *res)
{
    if (!res || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        if (res) {
            memset(res, 0, sizeof(*res));
        }
        return;
    }
    VkDevice device = vk_shadow.ctx->device;

    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        VK_Shadow_DestroySlot(device, &res->slots[s], res->page_capacity);
    }
    /* Pipelines, layouts, render passes, and depth/compare samplers are owned
     * by vk_shadow's device-lifetime shared cache; only per-pool moment_sampler
     * (whose maxLod depends on resolution mip_levels) is owned by the bundle. */
    if (res->moment_sampler) {
        vkDestroySampler(device, res->moment_sampler, NULL);
    }
    memset(res, 0, sizeof(*res));
    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT; s++) {
        res->slots[s].layout = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    res->mip_levels = 1;
}

static void VK_Shadow_DestroyResources(void)
{
    vk_shadow_resources_t active = {0};
    VK_Shadow_SwapResources(&active);
    VK_Shadow_DestroyResourceBundle(&active);
    vk_shadow.resources_ok = false;
    vk_shadow.has_static_cache = false;
    vk_shadow.slot_count = 0;
    vk_shadow.page_capacity = 0;
    vk_shadow.resolution = 0;
    vk_shadow.mip_levels = 1;

    // A replacement is constructed with the old handles parked in a local
    // resource bundle. Any allocation failure reaches this cleanup path, so
    // restore that bundle before returning control to the frontend.
    if (vk_shadow_rollback_resources) {
        VK_Shadow_SwapResources(vk_shadow_rollback_resources);
        VK_Shadow_MarkDescriptorsDirty();
        vk_shadow_rollback_resources = NULL;
    }
}

static bool VK_Shadow_RetireResourceBundle(vk_shadow_resources_t *retired)
{
    if (!retired) {
        return true;
    }
    bool has_any = retired->moment_sampler != VK_NULL_HANDLE;
    for (uint32_t s = 0; s < VK_MAX_FRAMES_IN_FLIGHT && !has_any; s++) {
        if (retired->slots[s].image || retired->slots[s].moment_image ||
            retired->slots[s].static_image || retired->slots[s].static_moment_image) {
            has_any = true;
        }
    }
    if (!has_any) {
        memset(retired, 0, sizeof(*retired));
        return true;
    }

    if (vk_shadow_retired_pool_count >= vk_shadow_retired_pool_capacity) {
        uint32_t new_cap = vk_shadow_retired_pool_capacity
            ? vk_shadow_retired_pool_capacity * 2u : 4u;
        vk_shadow_retired_pool_t *resized = realloc(
            vk_shadow_retired_pools, (size_t)new_cap * sizeof(*resized));
        if (!resized) {
            if (vk_shadow.ctx && vk_shadow.ctx->device) {
                VK_Debug_RecordWaitIdle(true);
                vkDeviceWaitIdle(vk_shadow.ctx->device);
            }
            VK_Shadow_DestroyResourceBundle(retired);
            return false;
        }
        vk_shadow_retired_pools = resized;
        vk_shadow_retired_pool_capacity = new_cap;
    }

    vk_shadow_retired_pools[vk_shadow_retired_pool_count++] =
        (vk_shadow_retired_pool_t) {
            .resources = *retired,
            .retire_frame = vk_shadow.frame_counter + VK_MAX_FRAMES_IN_FLIGHT,
        };
    memset(retired, 0, sizeof(*retired));
    return true;
}

static bool VK_Shadow_RetireActiveResources(void)
{
    vk_shadow_resources_t retired = {0};
    retired.mip_levels = 1;
    VK_Shadow_SwapResources(&retired);
    vk_shadow.resources_ok = false;
    vk_shadow.has_static_cache = false;
    vk_shadow.slot_count = 0;
    vk_shadow.page_capacity = 0;
    vk_shadow.resolution = 0;
    vk_shadow.mip_levels = 1;
    return VK_Shadow_RetireResourceBundle(&retired);
}

static void VK_Shadow_ReapRetiredResources(bool force_all)
{
    uint32_t write_index = 0;
    for (uint32_t i = 0; i < vk_shadow_retired_pool_count; ++i) {
        if (force_all ||
            vk_shadow.frame_counter >= vk_shadow_retired_pools[i].retire_frame) {
            VK_Shadow_DestroyResourceBundle(&vk_shadow_retired_pools[i].resources);
        } else {
            if (write_index != i) {
                vk_shadow_retired_pools[write_index] = vk_shadow_retired_pools[i];
            }
            write_index++;
        }
    }
    vk_shadow_retired_pool_count = write_index;
    if (force_all) {
        free(vk_shadow_retired_pools);
        vk_shadow_retired_pools = NULL;
        vk_shadow_retired_pool_capacity = 0;
    }
}

static void VK_Shadow_DestroyResolutionPools(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device) {
        memset(vk_shadow_resolution_pools, 0,
               sizeof(vk_shadow_resolution_pools));
        vk_shadow_active_resolution_pool = 0;
        return;
    }

    for (uint32_t pool_index = 0;
         pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
        if (!VK_Shadow_SelectResolutionPool(pool_index)) {
            continue;
        }
        VK_Shadow_DestroyResources();
    }
    memset(vk_shadow_resolution_pools, 0,
           sizeof(vk_shadow_resolution_pools));
    memset(vk_shadow_pool_frame_required_pages, 0,
           sizeof(vk_shadow_pool_frame_required_pages));
    memset(vk_shadow_pool_completed_required_pages, 0,
           sizeof(vk_shadow_pool_completed_required_pages));
    memset(vk_shadow_pool_shrink_target_capacity, 0,
           sizeof(vk_shadow_pool_shrink_target_capacity));
    memset(vk_shadow_pool_shrink_stable_frames, 0,
           sizeof(vk_shadow_pool_shrink_stable_frames));
    memset(vk_shadow_page_mappings, 0, sizeof(vk_shadow_page_mappings));
    vk_shadow_active_resolution_pool = 0;
    vk_shadow_preferred_depth_format = VK_FORMAT_UNDEFINED;
    vk_shadow_preferred_vsm_format = VK_FORMAT_UNDEFINED;
    vk_shadow_preferred_evsm_format = VK_FORMAT_UNDEFINED;
    vk_shadow_vsm_linear_filtering = false;
    vk_shadow_evsm_linear_filtering = false;
    vk_shadow_vsm_mips_supported = false;
    vk_shadow_evsm_mips_supported = false;
}

static bool VK_Shadow_CreateRenderPassOne(VkDevice device,
                                          VkAttachmentLoadOp load_op,
                                          VkRenderPass *out_pass)
{
    const bool moment = vk_shadow.storage_family == SHADOW_STORAGE_MOMENT;
    VkAttachmentDescription attachments[2] = {
        {
            .format = vk_shadow.moment_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = load_op,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        },
        {
            .format = vk_shadow.depth_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = load_op,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };
    VkAttachmentDescription depth = attachments[1];
    VkAttachmentReference depth_ref = {
        .attachment = moment ? 1 : 0,
        .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };
    VkAttachmentReference color_ref = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = moment ? 1u : 0u,
        .pColorAttachments = moment ? &color_ref : NULL,
        .pDepthStencilAttachment = &depth_ref,
    };
    VkRenderPassCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = moment ? 2u : 1u,
        .pAttachments = moment ? attachments : &depth,
        .subpassCount = 1,
        .pSubpasses = &subpass,
    };
    return VK_Shadow_Check(vkCreateRenderPass(device, &info, NULL, out_pass),
                           "vkCreateRenderPass(shadow)");
}

static bool VK_Shadow_EnsureSharedSamplersAndLayouts(VkDevice device)
{
    if (!vk_shadow.shared_sampler) {
        VkSamplerCreateInfo sampler_info = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_NEAREST,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .compareEnable = VK_FALSE,
            .minLod = 0.0f,
            .maxLod = 0.0f,
            .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        };
        if (!VK_Shadow_Check(vkCreateSampler(device, &sampler_info, NULL,
                                             &vk_shadow.shared_sampler),
                             "vkCreateSampler(shadow depth sampler)")) {
            return false;
        }
    }
    if (!vk_shadow.shared_compare_sampler) {
        const VkFilter depth_filter = vk_shadow.depth_linear_filtering
            ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        VkSamplerCreateInfo compare_sampler_info = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = depth_filter,
            .minFilter = depth_filter,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .compareEnable = VK_TRUE,
            .compareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
            .minLod = 0.0f,
            .maxLod = 0.0f,
            .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        };
        if (!VK_Shadow_Check(vkCreateSampler(device, &compare_sampler_info, NULL,
                                             &vk_shadow.shared_compare_sampler),
                             "vkCreateSampler(shadow compare sampler)")) {
            return false;
        }
    }
    if (!vk_shadow.shared_pipeline_layout) {
        VkPushConstantRange push = {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset = 0,
            .size = sizeof(vk_shadow_push_t),
        };
        VkPipelineLayoutCreateInfo layout_info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1,
            .pSetLayouts = &vk_shadow.material_descriptor_set_layout,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &push,
        };
        if (!VK_Shadow_Check(vkCreatePipelineLayout(device, &layout_info, NULL,
                                                    &vk_shadow.shared_pipeline_layout),
                             "vkCreatePipelineLayout(shadow)")) {
            return false;
        }
    }
    if (!vk_shadow.shared_md5_pipeline_layout) {
        VkPushConstantRange push = {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset = 0,
            .size = sizeof(vk_shadow_push_t),
        };
        VkDescriptorSetLayout md5_set_layouts[2] = {
            vk_shadow.material_descriptor_set_layout,
            vk_shadow.md5_descriptor_set_layout,
        };
        VkPipelineLayoutCreateInfo md5_layout_info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = q_countof(md5_set_layouts),
            .pSetLayouts = md5_set_layouts,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &push,
        };
        if (!VK_Shadow_Check(vkCreatePipelineLayout(device, &md5_layout_info, NULL,
                                                    &vk_shadow.shared_md5_pipeline_layout),
                             "vkCreatePipelineLayout(shadow md5)")) {
            return false;
        }
    }
    return true;
}

static vk_shadow_pipe_cache_entry_t *VK_Shadow_GetOrCreatePipeCacheEntry(
    VkDevice device, shadow_storage_family_t storage,
    VkFormat depth_format, VkFormat moment_format)
{
    const VkFormat key_moment = (storage == SHADOW_STORAGE_MOMENT)
        ? moment_format : VK_FORMAT_UNDEFINED;
    for (uint32_t i = 0; i < VK_SHADOW_PIPE_CACHE_SLOTS; ++i) {
        vk_shadow_pipe_cache_entry_t *e = &vk_shadow.pipe_cache[i];
        if (e->in_use && e->storage_family == storage &&
            e->depth_format == depth_format && e->moment_format == key_moment) {
            return e;
        }
    }
    vk_shadow_pipe_cache_entry_t *slot = NULL;
    for (uint32_t i = 0; i < VK_SHADOW_PIPE_CACHE_SLOTS; ++i) {
        if (!vk_shadow.pipe_cache[i].in_use) {
            slot = &vk_shadow.pipe_cache[i];
            break;
        }
    }
    if (!slot) {
        return NULL;
    }

    const shadow_storage_family_t saved_storage = vk_shadow.storage_family;
    const VkFormat saved_depth = vk_shadow.depth_format;
    const VkFormat saved_moment = vk_shadow.moment_format;
    vk_shadow.storage_family = storage;
    vk_shadow.depth_format = depth_format;
    vk_shadow.moment_format = moment_format;

    VkRenderPass rp_clear = VK_NULL_HANDLE;
    VkRenderPass rp_load = VK_NULL_HANDLE;
    bool ok = VK_Shadow_CreateRenderPassOne(device, VK_ATTACHMENT_LOAD_OP_CLEAR, &rp_clear) &&
              VK_Shadow_CreateRenderPassOne(device, VK_ATTACHMENT_LOAD_OP_LOAD, &rp_load);

    vk_shadow.storage_family = saved_storage;
    vk_shadow.depth_format = saved_depth;
    vk_shadow.moment_format = saved_moment;

    if (!ok) {
        if (rp_load) vkDestroyRenderPass(device, rp_load, NULL);
        if (rp_clear) vkDestroyRenderPass(device, rp_clear, NULL);
        return NULL;
    }

    memset(slot, 0, sizeof(*slot));
    slot->in_use = true;
    slot->storage_family = storage;
    slot->depth_format = depth_format;
    slot->moment_format = key_moment;
    slot->render_pass = rp_clear;
    slot->render_pass_load = rp_load;
    return slot;
}

static bool VK_Shadow_CreateShaderModule(VkDevice device,
                                         const uint32_t *code,
                                         size_t code_size,
                                         VkShaderModule *out_module,
                                         const char *label)
{
    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = code_size,
        .pCode = code,
    };
    return VK_Shadow_Check(vkCreateShaderModule(device, &ci, NULL, out_module), label);
}

static bool VK_Shadow_BuildPipeCacheEntryPipelines(VkDevice device,
                                                  vk_shadow_pipe_cache_entry_t *entry)
{
    if (!entry || !entry->in_use) {
        return false;
    }
    if (entry->pipelines_built) {
        return true;
    }
    if (!VK_Shadow_EnsureSharedSamplersAndLayouts(device)) {
        return false;
    }

    const uint64_t t_pipe = R_LoadPerf_BeginStage();
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule bmodel_vert = VK_NULL_HANDLE;
    VkShaderModule md2_vert = VK_NULL_HANDLE;
    VkShaderModule md5_vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkShaderModule alpha_frag = VK_NULL_HANDLE;
    bool ok = false;

    if (!VK_Shadow_CreateShaderModule(device, vk_shadow_vert_spv,
                                      vk_shadow_vert_spv_size, &vert,
                                      "vkCreateShaderModule(shadow vert)") ||
        !VK_Shadow_CreateShaderModule(device, vk_shadow_gpu_bmodel_vert_spv,
                                      vk_shadow_gpu_bmodel_vert_spv_size,
                                      &bmodel_vert,
                                      "vkCreateShaderModule(shadow bmodel vert)") ||
        !VK_Shadow_CreateShaderModule(device, vk_shadow_gpu_md2_vert_spv,
                                      vk_shadow_gpu_md2_vert_spv_size,
                                      &md2_vert,
                                      "vkCreateShaderModule(shadow md2 vert)") ||
        !VK_Shadow_CreateShaderModule(device, vk_shadow_gpu_md5_vert_spv,
                                      vk_shadow_gpu_md5_vert_spv_size,
                                      &md5_vert,
                                      "vkCreateShaderModule(shadow md5 vert)")) {
        goto done;
    }

    const bool moment = (entry->storage_family == SHADOW_STORAGE_MOMENT);
    if (moment && !VK_Shadow_CreateShaderModule(
                      device, vk_shadow_moment_frag_spv,
                      vk_shadow_moment_frag_spv_size, &frag,
                      "vkCreateShaderModule(shadow moment frag)")) {
        goto done;
    }
    if (!VK_Shadow_CreateShaderModule(
            device,
            moment ? vk_shadow_alpha_moment_frag_spv : vk_shadow_alpha_frag_spv,
            moment ? vk_shadow_alpha_moment_frag_spv_size
                   : vk_shadow_alpha_frag_spv_size,
            &alpha_frag, "vkCreateShaderModule(shadow alpha frag)")) {
        goto done;
    }

    /* Vertex input templates for all 5 shadow draw layouts */
    VkVertexInputBindingDescription cpu_binding = {
        .binding = 0, .stride = sizeof(vk_shadow_vertex_t),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputAttributeDescription pos_uv_attrs[2] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 12 },
    };
    uint32_t world_stride = 52;
    VK_World_GetStaticVertexBuffer(&world_stride);
    VkVertexInputBindingDescription world_binding = {
        .binding = 0, .stride = world_stride,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    VkVertexInputBindingDescription bmodel_bindings[2] = {
        { .binding = 0, .stride = 48, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = sizeof(vk_shadow_gpu_instance_t), .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription bmodel_attrs[6] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 12 },
        { .location = 2, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 0 },
        { .location = 3, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 16 },
        { .location = 4, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 32 },
        { .location = 5, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 48 },
    };
    VkVertexInputBindingDescription md2_bindings[3] = {
        { .binding = 0, .stride = 24, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = 24, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 2, .stride = sizeof(vk_shadow_gpu_instance_t), .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription md2_attrs[6] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 1, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 2, .binding = 2, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 0 },
        { .location = 3, .binding = 2, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 16 },
        { .location = 4, .binding = 2, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 32 },
        { .location = 5, .binding = 2, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 48 },
    };
    VkVertexInputBindingDescription md5_bindings[2] = {
        { .binding = 0, .stride = 28, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX },
        { .binding = 1, .stride = sizeof(vk_shadow_gpu_instance_t), .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE },
    };
    VkVertexInputAttributeDescription md5_attrs[7] = {
        { .location = 0, .binding = 0, .format = VK_FORMAT_R32_UINT, .offset = 20 },
        { .location = 1, .binding = 0, .format = VK_FORMAT_R32_UINT, .offset = 24 },
        { .location = 2, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0 },
        { .location = 3, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 16 },
        { .location = 4, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 32 },
        { .location = 5, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 48 },
        { .location = 6, .binding = 1, .format = VK_FORMAT_R32_UINT, .offset = 12 },
    };

    VkPipelineVertexInputStateCreateInfo vi_cpu = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &cpu_binding,
        .vertexAttributeDescriptionCount = q_countof(pos_uv_attrs), .pVertexAttributeDescriptions = pos_uv_attrs,
    };
    VkPipelineVertexInputStateCreateInfo vi_world = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &world_binding,
        .vertexAttributeDescriptionCount = q_countof(pos_uv_attrs), .pVertexAttributeDescriptions = pos_uv_attrs,
    };
    VkPipelineVertexInputStateCreateInfo vi_bmodel = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = q_countof(bmodel_bindings), .pVertexBindingDescriptions = bmodel_bindings,
        .vertexAttributeDescriptionCount = q_countof(bmodel_attrs), .pVertexAttributeDescriptions = bmodel_attrs,
    };
    VkPipelineVertexInputStateCreateInfo vi_md2 = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = q_countof(md2_bindings), .pVertexBindingDescriptions = md2_bindings,
        .vertexAttributeDescriptionCount = q_countof(md2_attrs), .pVertexAttributeDescriptions = md2_attrs,
    };
    VkPipelineVertexInputStateCreateInfo vi_md5 = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = q_countof(md5_bindings), .pVertexBindingDescriptions = md5_bindings,
        .vertexAttributeDescriptionCount = q_countof(md5_attrs), .pVertexAttributeDescriptions = md5_attrs,
    };

    VkPipelineInputAssemblyStateCreateInfo input_assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineViewportStateCreateInfo viewport_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo raster_none = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .depthBiasEnable = VK_TRUE,
        .lineWidth = 1.0f,
    };
    VkPipelineRasterizationStateCreateInfo raster_back = raster_none;
    raster_back.cullMode = VK_CULL_MODE_BACK_BIT;
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo depth = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = moment ? 1u : 0u,
        .pAttachments = moment ? &blend_attachment : NULL,
    };
    VkDynamicState dyn_states[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS,
    };
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = q_countof(dyn_states), .pDynamicStates = dyn_states,
    };

    VkPipelineShaderStageCreateInfo stages[13][2];
    VkGraphicsPipelineCreateInfo infos[13];
    VkPipeline out_pipes[13];
    memset(stages, 0, sizeof(stages));
    memset(infos, 0, sizeof(infos));
    memset(out_pipes, 0, sizeof(out_pipes));

    struct {
        VkPipelineLayout layout;
        VkShaderModule   vs;
        VkShaderModule   fs;
        const VkPipelineVertexInputStateCreateInfo *vi;
        const VkPipelineRasterizationStateCreateInfo *rs;
        VkPipeline      *dst;
    } specs[13] = {
        { vk_shadow.shared_pipeline_layout,     vert,        frag,       &vi_cpu,    &raster_none, &entry->pipeline },
        { vk_shadow.shared_pipeline_layout,     vert,        frag,       &vi_cpu,    &raster_back, &entry->pipeline_cull },
        { vk_shadow.shared_pipeline_layout,     vert,        alpha_frag, &vi_cpu,    &raster_none, &entry->alpha_pipeline },
        { vk_shadow.shared_pipeline_layout,     vert,        frag,       &vi_world,  &raster_none, &entry->world_pipeline },
        { vk_shadow.shared_pipeline_layout,     vert,        frag,       &vi_world,  &raster_back, &entry->world_pipeline_cull },
        { vk_shadow.shared_pipeline_layout,     vert,        alpha_frag, &vi_world,  &raster_none, &entry->world_alpha_pipeline },
        { vk_shadow.shared_pipeline_layout,     bmodel_vert, frag,       &vi_bmodel, &raster_none, &entry->bmodel_pipeline },
        { vk_shadow.shared_pipeline_layout,     bmodel_vert, frag,       &vi_bmodel, &raster_back, &entry->bmodel_pipeline_cull },
        { vk_shadow.shared_pipeline_layout,     bmodel_vert, alpha_frag, &vi_bmodel, &raster_none, &entry->bmodel_alpha_pipeline },
        { vk_shadow.shared_pipeline_layout,     md2_vert,    frag,       &vi_md2,    &raster_none, &entry->md2_pipeline },
        { vk_shadow.shared_pipeline_layout,     md2_vert,    frag,       &vi_md2,    &raster_back, &entry->md2_pipeline_cull },
        { vk_shadow.shared_md5_pipeline_layout, md5_vert,    frag,       &vi_md5,    &raster_none, &entry->md5_pipeline },
        { vk_shadow.shared_md5_pipeline_layout, md5_vert,    frag,       &vi_md5,    &raster_back, &entry->md5_pipeline_cull },
    };

    /* Single batched vkCreateGraphicsPipelines call compiles all 13 shadow
     * pipelines once per device/storage-family, eliminating Frame-1 storms. */
    for (uint32_t i = 0; i < 13u; ++i) {
        stages[i][0] = (VkPipelineShaderStageCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = specs[i].vs,
            .pName = "main",
        };
        stages[i][1] = (VkPipelineShaderStageCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = specs[i].fs,
            .pName = "main",
        };
        infos[i] = (VkGraphicsPipelineCreateInfo){
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = specs[i].fs ? 2u : 1u,
            .pStages = stages[i],
            .pVertexInputState = specs[i].vi,
            .pInputAssemblyState = &input_assembly,
            .pViewportState = &viewport_state,
            .pRasterizationState = specs[i].rs,
            .pMultisampleState = &multisample,
            .pDepthStencilState = &depth,
            .pColorBlendState = &blend,
            .pDynamicState = &dynamic,
            .layout = specs[i].layout,
            .renderPass = entry->render_pass,
            .subpass = 0,
        };
    }

    if (!VK_Shadow_Check(vkCreateGraphicsPipelines(device, vk_shadow.ctx->pipeline_cache,
                                                   13u, infos, NULL, out_pipes),
                         "vkCreateGraphicsPipelines(shadow batch)")) {
        for (uint32_t i = 0; i < 13u; ++i) {
            if (out_pipes[i]) {
                vkDestroyPipeline(device, out_pipes[i], NULL);
            }
        }
        goto done;
    }

    for (uint32_t i = 0; i < 13u; ++i) {
        *specs[i].dst = out_pipes[i];
    }
    entry->pipelines_built = true;
    ok = true;

done:
    if (alpha_frag) vkDestroyShaderModule(device, alpha_frag, NULL);
    if (frag) vkDestroyShaderModule(device, frag, NULL);
    if (md5_vert) vkDestroyShaderModule(device, md5_vert, NULL);
    if (md2_vert) vkDestroyShaderModule(device, md2_vert, NULL);
    if (bmodel_vert) vkDestroyShaderModule(device, bmodel_vert, NULL);
    if (vert) vkDestroyShaderModule(device, vert, NULL);
    R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
    return ok;
}

static void VK_Shadow_BindSharedHandlesFromEntry(const vk_shadow_pipe_cache_entry_t *entry)
{
    vk_shadow.sampler = vk_shadow.shared_sampler;
    vk_shadow.compare_sampler = vk_shadow.shared_compare_sampler;
    vk_shadow.pipeline_layout = vk_shadow.shared_pipeline_layout;
    vk_shadow.md5_pipeline_layout = vk_shadow.shared_md5_pipeline_layout;
    if (!entry) {
        return;
    }
    vk_shadow.render_pass = entry->render_pass;
    vk_shadow.render_pass_load = entry->render_pass_load;
    vk_shadow.pipeline = entry->pipeline;
    vk_shadow.pipeline_cull = entry->pipeline_cull;
    vk_shadow.alpha_pipeline = entry->alpha_pipeline;
    vk_shadow.world_pipeline = entry->world_pipeline;
    vk_shadow.world_pipeline_cull = entry->world_pipeline_cull;
    vk_shadow.world_alpha_pipeline = entry->world_alpha_pipeline;
    vk_shadow.bmodel_pipeline = entry->bmodel_pipeline;
    vk_shadow.bmodel_pipeline_cull = entry->bmodel_pipeline_cull;
    vk_shadow.bmodel_alpha_pipeline = entry->bmodel_alpha_pipeline;
    vk_shadow.md2_pipeline = entry->md2_pipeline;
    vk_shadow.md2_pipeline_cull = entry->md2_pipeline_cull;
    vk_shadow.md5_pipeline = entry->md5_pipeline;
    vk_shadow.md5_pipeline_cull = entry->md5_pipeline_cull;
}

static bool VK_Shadow_EnsureActivePoolPipelines(void)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device) {
        return false;
    }
    if (vk_shadow.pipeline && vk_shadow.world_pipeline) {
        return true;
    }
    vk_shadow_pipe_cache_entry_t *entry = VK_Shadow_GetOrCreatePipeCacheEntry(
        vk_shadow.ctx->device, vk_shadow.storage_family,
        vk_shadow.depth_format, vk_shadow.moment_format);
    if (!entry || !VK_Shadow_BuildPipeCacheEntryPipelines(vk_shadow.ctx->device, entry)) {
        return false;
    }
    VK_Shadow_BindSharedHandlesFromEntry(entry);
    return true;
}

static bool VK_Shadow_CreateSlotResources(VkDevice device,
                                          vk_shadow_pool_slot_t *slot,
                                          int resolution,
                                          uint32_t page_capacity,
                                          VkFormat depth_format,
                                          VkFormat moment_format,
                                          shadow_storage_family_t storage,
                                          int mip_levels,
                                          bool want_static_cache)
{
    memset(slot, 0, sizeof(*slot));
    slot->layout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = depth_format,
        .extent = { (uint32_t)resolution, (uint32_t)resolution, 1 },
        .mipLevels = 1,
        .arrayLayers = page_capacity,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT |
                 (want_static_cache
                      ? (VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                         VK_IMAGE_USAGE_TRANSFER_DST_BIT)
                      : 0u),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_Shadow_Check(vkCreateImage(device, &image_info, NULL, &slot->image),
                         "vkCreateImage(shadow depth array)") ||
        !VK_Alloc_BindImageTracked(vk_shadow.ctx, slot->image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &slot->memory, "shadow depth array")) {
        return false;
    }

    VkImageViewCreateInfo array_view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = slot->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
        .format = depth_format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = page_capacity,
        },
    };
    if (!VK_Shadow_Check(vkCreateImageView(device, &array_view_info, NULL,
                                           &slot->array_view),
                         "vkCreateImageView(shadow array)")) {
        return false;
    }

    if (want_static_cache) {
        VkImageCreateInfo static_info = image_info;
        static_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!VK_Shadow_Check(vkCreateImage(device, &static_info, NULL,
                                           &slot->static_image),
                             "vkCreateImage(shadow static depth array)") ||
            !VK_Alloc_BindImageTracked(vk_shadow.ctx, slot->static_image,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       &slot->static_memory,
                                       "shadow static depth array")) {
            return false;
        }
    }

    if (storage == SHADOW_STORAGE_MOMENT) {
        VkImageCreateInfo moment_image_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = moment_format,
            .extent = { (uint32_t)resolution, (uint32_t)resolution, 1 },
            .mipLevels = (uint32_t)mip_levels,
            .arrayLayers = page_capacity,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        if (!VK_Shadow_Check(vkCreateImage(device, &moment_image_info, NULL,
                                           &slot->moment_image),
                             "vkCreateImage(shadow moment array)") ||
            !VK_Alloc_BindImageTracked(vk_shadow.ctx, slot->moment_image,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                       &slot->moment_memory,
                                       "shadow moment array")) {
            return false;
        }

        VkImageViewCreateInfo moment_array_view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = slot->moment_image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
            .format = moment_format,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = (uint32_t)mip_levels,
                .baseArrayLayer = 0,
                .layerCount = page_capacity,
            },
        };
        if (!VK_Shadow_Check(vkCreateImageView(device,
                                               &moment_array_view_info, NULL,
                                               &slot->moment_array_view),
                             "vkCreateImageView(shadow moment array)")) {
            return false;
        }

        if (want_static_cache) {
            VkImageCreateInfo static_moment_info = moment_image_info;
            static_moment_info.mipLevels = 1;
            static_moment_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (!VK_Shadow_Check(vkCreateImage(device, &static_moment_info,
                                               NULL, &slot->static_moment_image),
                                 "vkCreateImage(shadow static moment array)") ||
                !VK_Alloc_BindImageTracked(vk_shadow.ctx,
                                           slot->static_moment_image,
                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                           &slot->static_moment_memory,
                                           "shadow static moment array")) {
                return false;
            }
        }
    }

    for (uint32_t i = 0; i < page_capacity; i++) {
        VkImageViewCreateInfo layer_info = array_view_info;
        layer_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        layer_info.subresourceRange.baseArrayLayer = i;
        layer_info.subresourceRange.layerCount = 1;
        if (!VK_Shadow_Check(vkCreateImageView(device, &layer_info, NULL,
                                               &slot->layer_views[i]),
                             "vkCreateImageView(shadow layer)")) {
            return false;
        }
        VkImageView attachments[2] = { slot->layer_views[i], VK_NULL_HANDLE };
        uint32_t attachment_count = 1;
        if (storage == SHADOW_STORAGE_MOMENT) {
            VkImageViewCreateInfo moment_layer_info = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = slot->moment_image,
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = moment_format,
                .subresourceRange = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = i,
                    .layerCount = 1,
                },
            };
            if (!VK_Shadow_Check(vkCreateImageView(device, &moment_layer_info,
                                                   NULL,
                                                   &slot->moment_layer_views[i]),
                                 "vkCreateImageView(shadow moment layer)")) {
                return false;
            }
            attachments[0] = slot->moment_layer_views[i];
            attachments[1] = slot->layer_views[i];
            attachment_count = 2;
        }
        VkFramebufferCreateInfo fb = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = vk_shadow.render_pass,
            .attachmentCount = attachment_count,
            .pAttachments = attachments,
            .width = (uint32_t)resolution,
            .height = (uint32_t)resolution,
            .layers = 1,
        };
        if (!VK_Shadow_Check(vkCreateFramebuffer(device, &fb, NULL,
                                                 &slot->framebuffers[i]),
                             "vkCreateFramebuffer(shadow layer)")) {
            return false;
        }
    }
    return true;
}

static bool VK_Shadow_EnsureResources(int requested_resolution,
                                      shadow_storage_family_t storage,
                                      uint32_t requested_pages,
                                      bool permit_capacity_shrink,
                                      bool *allocated)
{
    if (allocated) {
        *allocated = false;
    }
    if (!vk_shadow.initialized || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return false;
    }
    if (!VK_Shadow_ValidStorageFamily(storage)) {
        return false;
    }
    uint32_t page_capacity;
    const uint32_t current_capacity = permit_capacity_shrink
        ? 0 : vk_shadow.page_capacity;
    if (!VK_Shadow_GrowPageCapacity(current_capacity, requested_pages,
                                    &page_capacity)) {
        return false;
    }

    int resolution = VK_Shadow_ClampResolution(requested_resolution);
    VkFormat depth_format = vk_shadow_preferred_depth_format;
    if (depth_format == VK_FORMAT_UNDEFINED) {
        return false;
    }
    const bool want_evsm = (storage == SHADOW_STORAGE_MOMENT) &&
        (vk_shadow.policy.filter_family == SHADOW_FILTER_EVSM);
    VkFormat moment_format = want_evsm ? vk_shadow_preferred_evsm_format
                                       : vk_shadow_preferred_vsm_format;
    const bool moment_linear = want_evsm ? vk_shadow_evsm_linear_filtering
                                         : vk_shadow_vsm_linear_filtering;
    const bool moment_mips = want_evsm ? vk_shadow_evsm_mips_supported
                                       : vk_shadow_vsm_mips_supported;
    if (storage == SHADOW_STORAGE_MOMENT &&
        moment_format == VK_FORMAT_UNDEFINED) {
        return false;
    }
    const uint32_t desired_slots = VK_Shadow_DesiredSlotCount();
    const bool want_static_cache =
        vk_shadow.policy.cache_mode == SHADOW_CACHE_STATIC_REUSE;
    if (vk_shadow.resources_ok && vk_shadow.resolution == resolution &&
        vk_shadow.depth_format == depth_format &&
        vk_shadow.storage_family == storage &&
        (storage != SHADOW_STORAGE_MOMENT ||
         (vk_shadow.moment_format == moment_format &&
          vk_shadow.moment_is_evsm == want_evsm)) &&
        vk_shadow.page_capacity == page_capacity &&
        vk_shadow.slot_count == desired_slots &&
        vk_shadow.has_static_cache == want_static_cache) {
        return true;
    }

    VkDevice device = vk_shadow.ctx->device;
    vk_shadow_resources_t previous = {0};
    const bool had_previous_resources = vk_shadow.resources_ok;
    if (had_previous_resources) {
        VK_Shadow_SwapResources(&previous);
        vk_shadow_rollback_resources = &previous;
        if (vk_shadow_test_fail_recreate &&
            vk_shadow_test_fail_recreate->integer) {
            Com_Printf("Vulkan shadow: test-injected replacement failure; restoring prior resources\n");
            Cvar_SetByVar(vk_shadow_test_fail_recreate, "0", FROM_CODE);
            VK_Shadow_DestroyResources();
            return false;
        }
    }
    vk_shadow.depth_format = depth_format;
    vk_shadow.moment_format = moment_format;
    vk_shadow.moment_is_evsm = want_evsm;
    vk_shadow.moment_linear_filtering = moment_linear;
    vk_shadow.moment_mips_supported = moment_mips;
    vk_shadow.storage_family = storage;
    vk_shadow.mip_levels = storage == SHADOW_STORAGE_MOMENT
        ? VK_Shadow_MipLevels(resolution, moment_mips)
        : 1;
    vk_shadow.page_capacity = page_capacity;
    vk_shadow.slot_count = desired_slots;
    vk_shadow.has_static_cache = want_static_cache;

    if (!VK_Shadow_EnsureSharedSamplersAndLayouts(device)) {
        VK_Shadow_DestroyResources();
        return false;
    }
    vk_shadow_pipe_cache_entry_t *cache_entry = VK_Shadow_GetOrCreatePipeCacheEntry(
        device, storage, depth_format, moment_format);
    if (!cache_entry) {
        VK_Shadow_DestroyResources();
        return false;
    }
    VK_Shadow_BindSharedHandlesFromEntry(cache_entry);

    if (storage == SHADOW_STORAGE_MOMENT) {
        const VkFilter moment_filter = vk_shadow.moment_linear_filtering
            ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        VkSamplerCreateInfo moment_sampler_info = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = moment_filter,
            .minFilter = moment_filter,
            .mipmapMode = vk_shadow.moment_mips_supported
                ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                : VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .compareEnable = VK_FALSE,
            .minLod = 0.0f,
            .maxLod = (float)(vk_shadow.mip_levels - 1),
            .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        };
        if (!VK_Shadow_Check(vkCreateSampler(device, &moment_sampler_info,
                                             NULL, &vk_shadow.moment_sampler),
                             "vkCreateSampler(shadow moment sampler)")) {
            VK_Shadow_DestroyResources();
            return false;
        }
    }

    for (uint32_t s = 0; s < desired_slots; s++) {
        if (!VK_Shadow_CreateSlotResources(device, &vk_shadow.slots[s],
                                           resolution, page_capacity,
                                           depth_format, moment_format,
                                           storage, vk_shadow.mip_levels,
                                           want_static_cache)) {
            VK_Shadow_DestroyResources();
            return false;
        }
    }

    vk_shadow.resolution = resolution;
    vk_shadow.resources_ok = true;
    vk_shadow.pool_reallocated_this_frame[vk_shadow_active_resolution_pool] = true;
    vk_shadow_rollback_resources = NULL;
    if (had_previous_resources) {
        // Retire the previous pool asynchronously after in-flight frames
        // finish so pool growth, shrink, and format transitions never stall
        // the GPU with vkDeviceWaitIdle.
        VK_Shadow_RetireResourceBundle(&previous);
    }
    VK_Shadow_MarkDescriptorsDirty();
    if (allocated) {
        *allocated = true;
    }
    return true;
}

static bool VK_Shadow_EnsureCpuCapacity(uint32_t needed)
{
    if (needed <= vk_shadow.vertex_capacity) {
        return true;
    }
    uint32_t new_capacity;
    if (!VK_Shadow_GrowCapacity(vk_shadow.vertex_capacity, needed,
                                VK_SHADOW_INITIAL_VERTEX_CAPACITY,
                                &new_capacity, "vertex")) {
        return false;
    }
    size_t vertex_bytes;
    if (!VK_Shadow_ArrayBytes((size_t)new_capacity, sizeof(*vk_shadow.vertices),
                              &vertex_bytes, "vertex")) {
        return false;
    }
    vk_shadow_vertex_t *new_vertices = realloc(vk_shadow.vertices, vertex_bytes);
    if (!new_vertices) {
        Com_EPrintf("Vulkan shadow: out of memory for shadow vertices\n");
        return false;
    }
    vk_shadow.vertices = new_vertices;
    vk_shadow.vertex_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_EnsureWorldIndexCapacity(uint32_t needed)
{
    if (needed <= vk_shadow.world_index_capacity) {
        return true;
    }
    uint32_t new_capacity;
    if (!VK_Shadow_GrowCapacity(vk_shadow.world_index_capacity, needed,
                                VK_SHADOW_INITIAL_INDEX_CAPACITY,
                                &new_capacity, "world index")) {
        return false;
    }
    size_t bytes;
    if (!VK_Shadow_ArrayBytes((size_t)new_capacity, sizeof(*vk_shadow.world_indices),
                              &bytes, "world index")) {
        return false;
    }
    uint32_t *grown = realloc(vk_shadow.world_indices, bytes);
    if (!grown) {
        Com_EPrintf("Vulkan shadow: out of memory for world shadow indices\n");
        return false;
    }
    vk_shadow.world_indices = grown;
    vk_shadow.world_index_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_EnsureInstanceCapacity(uint32_t needed)
{
    if (needed <= vk_shadow.gpu_instance_capacity) {
        return true;
    }
    uint32_t new_capacity;
    if (!VK_Shadow_GrowCapacity(vk_shadow.gpu_instance_capacity, needed,
                                VK_SHADOW_INITIAL_INSTANCE_CAPACITY,
                                &new_capacity, "gpu instance")) {
        return false;
    }
    size_t bytes;
    if (!VK_Shadow_ArrayBytes((size_t)new_capacity, sizeof(*vk_shadow.gpu_instances),
                              &bytes, "gpu instance")) {
        return false;
    }
    vk_shadow_gpu_instance_t *grown = realloc(vk_shadow.gpu_instances, bytes);
    if (!grown) {
        Com_EPrintf("Vulkan shadow: out of memory for GPU shadow instances\n");
        return false;
    }
    vk_shadow.gpu_instances = grown;
    vk_shadow.gpu_instance_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_EnsureJointCapacity(uint32_t needed)
{
    if (needed <= vk_shadow.md5_joint_capacity) {
        return true;
    }
    uint32_t new_capacity;
    if (!VK_Shadow_GrowCapacity(vk_shadow.md5_joint_capacity, needed,
                                VK_SHADOW_INITIAL_JOINT_CAPACITY,
                                &new_capacity, "md5 joint")) {
        return false;
    }
    size_t bytes;
    if (!VK_Shadow_ArrayBytes((size_t)new_capacity, sizeof(*vk_shadow.md5_joints),
                              &bytes, "md5 joint")) {
        return false;
    }
    vk_shadow_gpu_joint_t *grown = realloc(vk_shadow.md5_joints, bytes);
    if (!grown) {
        Com_EPrintf("Vulkan shadow: out of memory for MD5 shadow joints\n");
        return false;
    }
    vk_shadow.md5_joints = grown;
    vk_shadow.md5_joint_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_EnsureCasterGpuCache(uint32_t needed)
{
    if (needed <= vk_shadow.caster_gpu_cache_capacity) {
        return true;
    }
    uint32_t new_capacity;
    if (!VK_Shadow_GrowCapacity(vk_shadow.caster_gpu_cache_capacity, needed,
                                256u, &new_capacity, "caster gpu cache")) {
        return false;
    }
    size_t bytes;
    if (!VK_Shadow_ArrayBytes((size_t)new_capacity,
                              sizeof(*vk_shadow.caster_gpu_cache),
                              &bytes, "caster gpu cache")) {
        return false;
    }
    vk_shadow_caster_gpu_cache_t *grown =
        realloc(vk_shadow.caster_gpu_cache, bytes);
    if (!grown) {
        return false;
    }
    memset(grown + vk_shadow.caster_gpu_cache_capacity, 0,
           (size_t)(new_capacity - vk_shadow.caster_gpu_cache_capacity) *
               sizeof(*grown));
    vk_shadow.caster_gpu_cache = grown;
    vk_shadow.caster_gpu_cache_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_EnsureDrawCapacity(uint32_t needed)
{
    if (needed <= vk_shadow.draw_capacity) {
        return true;
    }
    uint32_t new_capacity;
    if (!VK_Shadow_GrowCapacity(vk_shadow.draw_capacity, needed,
                                VK_SHADOW_INITIAL_DRAW_CAPACITY,
                                &new_capacity, "draw")) {
        return false;
    }
    size_t draw_bytes;
    if (!VK_Shadow_ArrayBytes((size_t)new_capacity, sizeof(*vk_shadow.draws),
                              &draw_bytes, "draw")) {
        return false;
    }
    vk_shadow_draw_t *new_draws = realloc(vk_shadow.draws, draw_bytes);
    if (!new_draws) {
        Com_EPrintf("Vulkan shadow: out of memory for shadow draws\n");
        return false;
    }
    vk_shadow.draws = new_draws;
    vk_shadow.draw_capacity = new_capacity;
    return true;
}

static bool VK_Shadow_AppendDraw(uint32_t *range_count,
                                 const vk_shadow_draw_t *draw)
{
    if (!range_count || !draw || !draw->count) {
        return true;
    }
    if (*range_count && vk_shadow.draw_count) {
        vk_shadow_draw_t *prev = &vk_shadow.draws[vk_shadow.draw_count - 1];
        if (prev->kind == draw->kind &&
            prev->descriptor_set == draw->descriptor_set &&
            prev->two_sided == draw->two_sided &&
            prev->instance_index == draw->instance_index &&
            prev->vertex_buffer == draw->vertex_buffer &&
            prev->index_buffer == draw->index_buffer &&
            (draw->kind == VK_SHADOW_DRAW_CPU_OPAQUE ||
             draw->kind == VK_SHADOW_DRAW_CPU_ALPHA ||
             draw->kind == VK_SHADOW_DRAW_WORLD_OPAQUE ||
             draw->kind == VK_SHADOW_DRAW_WORLD_ALPHA ||
             draw->kind == VK_SHADOW_DRAW_BMODEL_OPAQUE ||
             draw->kind == VK_SHADOW_DRAW_BMODEL_ALPHA) &&
            prev->first + prev->count == draw->first) {
            prev->count += draw->count;
            return true;
        }
    }

    uint32_t needed;
    if (!VK_Shadow_AddCount(vk_shadow.draw_count, 1, &needed, "draw count") ||
        !VK_Shadow_EnsureDrawCapacity(needed)) {
        return false;
    }
    vk_shadow.draws[vk_shadow.draw_count++] = *draw;
    (*range_count)++;
    return true;
}

static bool VK_Shadow_AddTriangle(const vec3_t a, const vec3_t b,
                                  const vec3_t c)
{
    uint32_t needed_vertices;
    if (!VK_Shadow_AddCount(vk_shadow.vertex_count, 3, &needed_vertices,
                            "triangle vertex") ||
        !VK_Shadow_EnsureCpuCapacity(needed_vertices)) {
        return false;
    }
    vk_shadow_vertex_t *v = &vk_shadow.vertices[vk_shadow.vertex_count];
    memset(v, 0, 3u * sizeof(*v));
    VectorCopy(a, v[0].pos);
    VectorCopy(b, v[1].pos);
    VectorCopy(c, v[2].pos);
    vk_shadow.vertex_count = needed_vertices;
    return true;
}

static bool VK_Shadow_AddAlphaTriangle(const vec3_t a, const vec3_t b,
                                       const vec3_t c, const mface_t *face,
                                       const vec3_t texture_points[3],
                                       const vk_shadow_face_bounds_t *info)
{
    if (!face || !face->texinfo || !texture_points || !info ||
        !info->alpha_test || !info->alpha_descriptor_set) {
        return false;
    }
    uint32_t first_vertex = vk_shadow.vertex_count;
    if (!VK_Shadow_AddTriangle(a, b, c)) {
        return false;
    }
    vk_shadow_vertex_t *v = &vk_shadow.vertices[first_vertex];
    for (int i = 0; i < 3; i++) {
        float u = DotProduct(texture_points[i], face->texinfo->axis[0]) +
                  face->texinfo->offset[0];
        float t = DotProduct(texture_points[i], face->texinfo->axis[1]) +
                  face->texinfo->offset[1];
        v[i].uv[0] = u * info->alpha_inv_size[0];
        v[i].uv[1] = t * info->alpha_inv_size[1];
    }
    return true;
}

static inline const mvertex_t *VK_Shadow_SurfEdgeVertex(const bsp_t *bsp,
                                                        const msurfedge_t *edge)
{
    if (!bsp || !edge || edge->edge >= (uint32_t)bsp->numedges) {
        return NULL;
    }
    const medge_t *src_edge = &bsp->edges[edge->edge];
    uint32_t vertex = src_edge->v[edge->vert ? 1 : 0];
    if (vertex >= (uint32_t)bsp->numvertices) {
        return NULL;
    }
    return &bsp->vertices[vertex];
}

static void VK_Shadow_AddPointToBounds(const vec3_t point,
                                       vec3_t mins,
                                       vec3_t maxs)
{
    for (int i = 0; i < 3; i++) {
        if (point[i] < mins[i]) {
            mins[i] = point[i];
        }
        if (point[i] > maxs[i]) {
            maxs[i] = point[i];
        }
    }
}

static bool VK_Shadow_AppendAlphaFace(int face_index)
{
    if (vk_shadow_world_cache.alpha_face_count >=
        vk_shadow_world_cache.alpha_face_capacity) {
        int new_cap = max(vk_shadow_world_cache.alpha_face_capacity, 64);
        while (new_cap <= vk_shadow_world_cache.alpha_face_count) {
            if (new_cap > INT_MAX / 2) {
                new_cap = vk_shadow_world_cache.alpha_face_count + 1;
                break;
            }
            new_cap <<= 1;
        }
        size_t bytes = 0;
        if (!VK_Shadow_ArrayBytes((size_t)new_cap,
                                  sizeof(*vk_shadow_world_cache.alpha_faces),
                                  &bytes, "alpha face list")) {
            return false;
        }
        int *grown = realloc(vk_shadow_world_cache.alpha_faces, bytes);
        if (!grown) {
            Com_EPrintf("Vulkan shadow: out of memory for alpha face list\n");
            return false;
        }
        vk_shadow_world_cache.alpha_faces = grown;
        vk_shadow_world_cache.alpha_face_capacity = new_cap;
    }
    vk_shadow_world_cache.alpha_faces[vk_shadow_world_cache.alpha_face_count++] =
        face_index;
    return true;
}

static const vk_shadow_face_bounds_t *VK_Shadow_WorldFaceBounds(const bsp_t *bsp)
{
    if (vk_shadow_world_cache.bounds && vk_shadow_world_cache.face_marks &&
        vk_shadow_world_cache.bsp == bsp &&
        vk_shadow_world_cache.checksum == bsp->checksum &&
        vk_shadow_world_cache.numfaces == bsp->numfaces) {
        return vk_shadow_world_cache.bounds;
    }

    VK_Shadow_FreeWorldCache();
    if (!bsp || !bsp->faces || bsp->numfaces <= 0) {
        return NULL;
    }

    size_t bounds_bytes;
    size_t marks_bytes;
    if (!VK_Shadow_ArrayBytes((size_t)bsp->numfaces, sizeof(vk_shadow_face_bounds_t),
                              &bounds_bytes, "world face bounds") ||
        !VK_Shadow_ArrayBytes((size_t)bsp->numfaces, sizeof(uint32_t),
                              &marks_bytes, "world face marks")) {
        return NULL;
    }

    vk_shadow_face_bounds_t *bounds = calloc(1, bounds_bytes);
    uint32_t *face_marks = calloc(1, marks_bytes);
    if (!bounds || !face_marks) {
        free(bounds);
        free(face_marks);
        Com_EPrintf("Vulkan shadow: out of memory for world face bounds\n");
        return NULL;
    }
    bool has_alpha_faces = false;
    for (int i = 0; i < bsp->numfaces; i++) {
        const mface_t *face = &bsp->faces[i];
        ClearBounds(bounds[i].mins, bounds[i].maxs);
        int surf_flags =
            face->drawflags | (face->texinfo ? face->texinfo->draw_flags : 0);
        const kmq2_skin_script_t *sc = (face->texinfo && face->texinfo->kmq2_script)
            ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
        if (!face->firstsurfedge || face->numsurfedges < 3 ||
            (surf_flags & (SURF_NODRAW | SURF_TRANS_MASK)) ||
            (sc && (sc->noshadow || sc->nodraw))) {
            bounds[i].flags = VK_SHADOW_FACE_SKIP;
            continue;
        }
        uint8_t face_flags = 0;
        if (surf_flags & SURF_SKY) {
            face_flags |= VK_SHADOW_FACE_SKY;
        }
        if ((surf_flags & SURF_ALPHATEST) || VK_World_FaceIsAlphaCutout(face)) {
            face_flags |= VK_SHADOW_FACE_ALPHA_SURF;
            bounds[i].alpha_test = VK_World_GetFaceShadowMaterial(
                face, &bounds[i].alpha_descriptor_set,
                bounds[i].alpha_inv_size);
            if (bounds[i].alpha_test) {
                has_alpha_faces = true;
            }
        }
        if (face->drawflags & DSURF_PLANEBACK) {
            face_flags |= VK_SHADOW_FACE_PLANEBACK;
        }
        bounds[i].flags = face_flags;
        for (int j = 0; j < face->numsurfedges; j++) {
            const mvertex_t *v = VK_Shadow_SurfEdgeVertex(bsp,
                                                          &face->firstsurfedge[j]);
            if (v) {
                VK_Shadow_AddPointToBounds(v->point, bounds[i].mins,
                                           bounds[i].maxs);
            }
        }
    }

    vk_shadow_world_cache.bsp = bsp;
    vk_shadow_world_cache.checksum = bsp->checksum;
    vk_shadow_world_cache.numfaces = bsp->numfaces;
    vk_shadow_world_cache.bounds = bounds;
    vk_shadow_world_cache.face_marks = face_marks;
    vk_shadow_world_cache.face_mark_stamp = 0;
    vk_shadow_world_cache.has_alpha_faces = has_alpha_faces;
    return bounds;
}

static bool VK_Shadow_AppendWorldFaceIndices(uint32_t first_vertex,
                                             uint32_t num_verts)
{
    if (num_verts < 3) {
        return true;
    }
    const uint32_t add = (num_verts - 2u) * 3u;
    uint32_t needed = 0;
    if (!VK_Shadow_AddCount(vk_shadow.world_index_count, add, &needed,
                            "world shadow index") ||
        !VK_Shadow_EnsureWorldIndexCapacity(needed)) {
        return false;
    }
    uint32_t *dst = vk_shadow.world_indices + vk_shadow.world_index_count;
    for (uint32_t j = 1; j + 1 < num_verts; j++) {
        *dst++ = first_vertex;
        *dst++ = first_vertex + j;
        *dst++ = first_vertex + j + 1u;
    }
    vk_shadow.world_index_count = needed;
    return true;
}

static bool VK_Shadow_ConsiderWorldFace(const bsp_t *bsp,
                                        const mface_t *face,
                                        int face_index,
                                        const vk_shadow_face_bounds_t *bounds,
                                        const shadow_view_desc_t *view,
                                        const shadow_view_cull_t *cull,
                                        bool use_gpu_world,
                                        bool allow_cull)
{
    const vk_shadow_face_bounds_t *fb = &bounds[face_index];
    if (!face || (fb->flags & VK_SHADOW_FACE_SKIP)) {
        return true;
    }
    if ((fb->flags & VK_SHADOW_FACE_SKY) && view &&
        view->view_type == SHADOW_VIEW_SUN_CASCADE) {
        return true;
    }
    vk_shadow.world_faces_considered++;
    if (allow_cull && view && !(fb->flags & VK_SHADOW_FACE_ALPHA_SURF) &&
        !fb->alpha_test && face->plane) {
        const bool planeback = (fb->flags & VK_SHADOW_FACE_PLANEBACK) != 0;
        if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
            float dot = DotProduct(view->axis[0], face->plane->normal);
            if (planeback ? (dot < -0.01f) : (dot > 0.01f)) {
                return true;
            }
        } else {
            float dot = PlaneDiffFast(view->origin, face->plane);
            if (planeback ? (dot > 0.1f) : (dot < -0.1f)) {
                return true;
            }
        }
    }
    if (cull && !ShadowFrontend_ViewCullTouchesBounds(cull, fb->mins,
                                                      fb->maxs)) {
        return true;
    }
    if (fb->alpha_test) {
        return VK_Shadow_AppendAlphaFace(face_index);
    }

    if (use_gpu_world) {
        uint32_t first_vert = 0;
        uint32_t num_verts = 0;
        if (VK_World_GetFaceShadowGeometry(face_index, &first_vert, &num_verts)) {
            vk_shadow.world_faces_submitted++;
            return VK_Shadow_AppendWorldFaceIndices(first_vert, num_verts);
        }
    }

    const mvertex_t *v0 = VK_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[0]);
    if (!v0) {
        return true;
    }
    vk_shadow.world_faces_submitted++;
    for (int j = 1; j < face->numsurfedges - 1; j++) {
        const mvertex_t *v1 = VK_Shadow_SurfEdgeVertex(bsp,
                                                       &face->firstsurfedge[j]);
        const mvertex_t *v2 = VK_Shadow_SurfEdgeVertex(bsp,
                                                       &face->firstsurfedge[j + 1]);
        if (!v1 || !v2) {
            continue;
        }
        if (!VK_Shadow_AddTriangle(v0->point, v1->point, v2->point)) {
            return false;
        }
    }
    return true;
}

static bool VK_Shadow_AddWorldOpaqueDepth(const shadow_view_desc_t *view,
                                          const shadow_view_cull_t *cull,
                                          bool use_gpu_world,
                                          bool allow_cull)
{
    vk_shadow_world_cache.alpha_face_count = 0;

    const bsp_t *bsp = VK_World_GetBsp();
    if (!bsp || !bsp->faces || !bsp->edges || !bsp->vertices) {
        return true;
    }

    const vk_shadow_face_bounds_t *bounds = VK_Shadow_WorldFaceBounds(bsp);
    if (!bounds) {
        return true;
    }

    const mnode_t *headnode = NULL;
    if (bsp->models && bsp->nummodels > 0 && bsp->models[0].headnode) {
        headnode = bsp->models[0].headnode;
    } else if (bsp->nodes && bsp->numnodes > 0) {
        headnode = bsp->nodes;
    }

    if (headnode && vk_shadow_world_cache.face_marks) {
        const byte *light_pvs_bits = NULL;
        int light_pvs_bytes = 0;
        visrow_t light_pvs_fallback;
        if (view && view->view_type != SHADOW_VIEW_SUN_CASCADE) {
            if (view->light_pvs && view->light_pvs_bytes > 0) {
                light_pvs_bits = view->light_pvs;
                light_pvs_bytes = view->light_pvs_bytes;
            } else if (bsp->vis) {
                const mleaf_t *light_leaf = BSP_PointLeaf(headnode, view->origin);
                if (light_leaf && light_leaf->cluster >= 0) {
                    BSP_ClusterVis(bsp, &light_pvs_fallback, light_leaf->cluster,
                                   DVIS_PVS);
                    light_pvs_bits = light_pvs_fallback.b;
                    light_pvs_bytes = (int)sizeof(light_pvs_fallback.b);
                }
            }
        }

        uint32_t stamp = ++vk_shadow_world_cache.face_mark_stamp;
        if (stamp == 0) {
            memset(vk_shadow_world_cache.face_marks, 0,
                   sizeof(*vk_shadow_world_cache.face_marks) *
                       (size_t)bsp->numfaces);
            stamp = ++vk_shadow_world_cache.face_mark_stamp;
        }

        typedef struct {
            const mnode_t *node;
            bool inside;
        } vk_shadow_bsp_stack_entry_t;
        vk_shadow_bsp_stack_entry_t stack[512];
        int sp = 0;
        bool stack_overflow = false;
        stack[sp++] = (vk_shadow_bsp_stack_entry_t){ headnode, cull == NULL };
        while (sp > 0) {
            const vk_shadow_bsp_stack_entry_t entry = stack[--sp];
            const mnode_t *node = entry.node;
            bool inside = entry.inside;
            if (!node) {
                continue;
            }
            if (!inside && cull) {
                shadow_cull_result_t res =
                    ShadowFrontend_ViewCullClassifyBounds(cull, node->mins,
                                                          node->maxs);
                if (res == SHADOW_CULL_OUTSIDE) {
                    continue;
                }
                if (res == SHADOW_CULL_INSIDE) {
                    inside = true;
                }
            }
            if (!node->plane) {
                const mleaf_t *leaf = (const mleaf_t *)node;
                if (leaf->contents[0] == CONTENTS_SOLID) {
                    continue;
                }
                if (light_pvs_bits && leaf->cluster >= 0 &&
                    (leaf->cluster >> 3) < light_pvs_bytes &&
                    !Q_IsBitSet(light_pvs_bits, leaf->cluster)) {
                    continue;
                }
                const shadow_view_cull_t *face_cull = inside ? NULL : cull;
                for (int k = 0; k < leaf->numleaffaces; k++) {
                    const mface_t *face = leaf->firstleafface[k];
                    if (!face) {
                        continue;
                    }
                    ptrdiff_t face_idx = face - bsp->faces;
                    if (face_idx < 0 || face_idx >= bsp->numfaces) {
                        continue;
                    }
                    if (vk_shadow_world_cache.face_marks[face_idx] == stamp) {
                        continue;
                    }
                    vk_shadow_world_cache.face_marks[face_idx] = stamp;
                    if (!VK_Shadow_ConsiderWorldFace(bsp, face, (int)face_idx,
                                                     bounds, view, face_cull,
                                                     use_gpu_world,
                                                     allow_cull)) {
                        return false;
                    }
                }
                continue;
            }
            if (sp + 2 > (int)q_countof(stack)) {
                stack_overflow = true;
                break;
            }
            stack[sp++] = (vk_shadow_bsp_stack_entry_t){ node->children[0], inside };
            stack[sp++] = (vk_shadow_bsp_stack_entry_t){ node->children[1], inside };
        }

        if (!stack_overflow) {
            return true;
        }
        vk_shadow_world_cache.alpha_face_count = 0;
    }

    int face_count = (bsp->models && bsp->nummodels > 0 &&
                      bsp->models[0].firstface == bsp->faces &&
                      bsp->models[0].numfaces > 0 &&
                      bsp->models[0].numfaces <= bsp->numfaces)
        ? bsp->models[0].numfaces
        : bsp->numfaces;
    for (int i = 0; i < face_count; i++) {
        if (!VK_Shadow_ConsiderWorldFace(bsp, &bsp->faces[i], i, bounds, view,
                                         cull, use_gpu_world, allow_cull)) {
            return false;
        }
    }
    return true;
}

static bool VK_Shadow_AddWorldAlphaDepth(uint32_t *range_count,
                                         bool use_gpu_world)
{
    if (!vk_shadow_world_cache.has_alpha_faces ||
        vk_shadow_world_cache.alpha_face_count <= 0 || !range_count) {
        return true;
    }

    const bsp_t *bsp = VK_World_GetBsp();
    if (!bsp || !bsp->faces || !bsp->edges || !bsp->vertices) {
        return true;
    }

    const vk_shadow_face_bounds_t *bounds = VK_Shadow_WorldFaceBounds(bsp);
    if (!bounds) {
        return true;
    }

    // Insertion-sort cutout faces by descriptor set so identical textures batch
    // into a single draw call.
    int *alpha_faces = vk_shadow_world_cache.alpha_faces;
    for (int i = 1; i < vk_shadow_world_cache.alpha_face_count; i++) {
        int key = alpha_faces[i];
        uint64_t key_ds = (key >= 0 && key < bsp->numfaces)
            ? VK_HandleU64(bounds[key].alpha_descriptor_set) : 0;
        int j = i;
        while (j > 0) {
            int prev = alpha_faces[j - 1];
            uint64_t prev_ds = (prev >= 0 && prev < bsp->numfaces)
                ? VK_HandleU64(bounds[prev].alpha_descriptor_set) : 0;
            if (prev_ds <= key_ds) {
                break;
            }
            alpha_faces[j] = prev;
            j--;
        }
        alpha_faces[j] = key;
    }

    VkBuffer world_vbuf = use_gpu_world
        ? VK_World_GetStaticVertexBuffer(NULL) : VK_NULL_HANDLE;

    for (int idx = 0; idx < vk_shadow_world_cache.alpha_face_count; idx++) {
        int i = alpha_faces[idx];
        if (i < 0 || i >= bsp->numfaces) {
            continue;
        }
        const mface_t *face = &bsp->faces[i];
        const vk_shadow_face_bounds_t *info = &bounds[i];
        if (!info->alpha_test || !info->alpha_descriptor_set ||
            !face->firstsurfedge || face->numsurfedges < 3) {
            continue;
        }

        if (world_vbuf) {
            uint32_t first_vert = 0;
            uint32_t num_verts = 0;
            if (VK_World_GetFaceShadowGeometry(i, &first_vert, &num_verts)) {
                uint32_t first_idx = vk_shadow.world_index_count;
                if (!VK_Shadow_AppendWorldFaceIndices(first_vert, num_verts)) {
                    return false;
                }
                uint32_t idx_count = vk_shadow.world_index_count - first_idx;
                if (idx_count) {
                    vk_shadow_draw_t draw = {
                        .kind = VK_SHADOW_DRAW_WORLD_ALPHA,
                        .first = first_idx,
                        .count = idx_count,
                        .vertex_buffer = world_vbuf,
                        .descriptor_set = info->alpha_descriptor_set,
                        .two_sided = true,
                    };
                    if (!VK_Shadow_AppendDraw(range_count, &draw)) {
                        return false;
                    }
                    vk_shadow.world_faces_submitted++;
                }
                continue;
            }
        }

        const mvertex_t *v0 = VK_Shadow_SurfEdgeVertex(
            bsp, &face->firstsurfedge[0]);
        if (!v0) {
            continue;
        }
        uint32_t first_vertex = vk_shadow.vertex_count;
        for (int j = 1; j < face->numsurfedges - 1; j++) {
            const mvertex_t *v1 = VK_Shadow_SurfEdgeVertex(
                bsp, &face->firstsurfedge[j]);
            const mvertex_t *v2 = VK_Shadow_SurfEdgeVertex(
                bsp, &face->firstsurfedge[j + 1]);
            if (!v1 || !v2) {
                continue;
            }
            vec3_t texture_points[3];
            VectorCopy(v0->point, texture_points[0]);
            VectorCopy(v1->point, texture_points[1]);
            VectorCopy(v2->point, texture_points[2]);
            if (!VK_Shadow_AddAlphaTriangle(v0->point, v1->point, v2->point,
                                            face, texture_points, info)) {
                return false;
            }
        }
        uint32_t vertex_count = vk_shadow.vertex_count - first_vertex;
        if (vertex_count) {
            vk_shadow_draw_t draw = {
                .kind = VK_SHADOW_DRAW_CPU_ALPHA,
                .first = first_vertex,
                .count = vertex_count,
                .descriptor_set = info->alpha_descriptor_set,
                .two_sided = true,
            };
            if (!VK_Shadow_AppendDraw(range_count, &draw)) {
                return false;
            }
            vk_shadow.world_faces_submitted++;
        }
    }
    return true;
}

typedef enum {
    VK_SHADOW_CASTER_OPAQUE,
    VK_SHADOW_CASTER_ALPHA,
} vk_shadow_caster_pass_t;

typedef struct {
    uint32_t *range_count;
    vk_shadow_caster_pass_t pass;
    bool two_sided;
} vk_shadow_caster_emit_t;

static bool VK_Shadow_EmitCasterTriangle(const vec3_t a,
                                         const vec3_t b,
                                         const vec3_t c,
                                         const mface_t *face,
                                         const vec3_t texture_points[3],
                                         void *userdata)
{
    vk_shadow_caster_emit_t *emit = userdata;
    if (!emit || !emit->range_count) {
        return false;
    }

    const vk_shadow_face_bounds_t *info = NULL;
    bool alpha_test = false;
    const bsp_t *bsp = VK_World_GetBsp();
    if (face && bsp && face >= bsp->faces && face < bsp->faces + bsp->numfaces) {
        const vk_shadow_face_bounds_t *bounds = VK_Shadow_WorldFaceBounds(bsp);
        if (bounds) {
            info = &bounds[face - bsp->faces];
            alpha_test = info->alpha_test;
        }
    }

    if ((emit->pass == VK_SHADOW_CASTER_ALPHA) != alpha_test) {
        return true;
    }
    if (!alpha_test) {
        return VK_Shadow_AddTriangle(a, b, c);
    }

    uint32_t first_vertex = vk_shadow.vertex_count;
    if (!VK_Shadow_AddAlphaTriangle(a, b, c, face, texture_points, info)) {
        return false;
    }
    vk_shadow_draw_t draw = {
        .kind = VK_SHADOW_DRAW_CPU_ALPHA,
        .first = first_vertex,
        .count = 3,
        .descriptor_set = info->alpha_descriptor_set,
        .two_sided = true,
    };
    return VK_Shadow_AppendDraw(emit->range_count, &draw);
}

static bool VK_Shadow_EmitBoundsCaster(const shadow_caster_t *caster,
                                       uint32_t *range_count)
{
    if (!caster || !(caster->flags & RF_CASTSHADOW)) {
        return false;
    }

    const vec_t *mins = caster->bounds[0];
    const vec_t *maxs = caster->bounds[1];
    if (maxs[0] <= mins[0] || maxs[1] <= mins[1] || maxs[2] <= mins[2]) {
        return false;
    }

    vec3_t corners[8];
    for (int i = 0; i < 8; i++) {
        VectorSet(corners[i],
                  (i & 1) ? maxs[0] : mins[0],
                  (i & 2) ? maxs[1] : mins[1],
                  (i & 4) ? maxs[2] : mins[2]);
    }

    static const int tris[12][3] = {
        {0, 2, 3}, {0, 3, 1},
        {4, 5, 7}, {4, 7, 6},
        {0, 1, 5}, {0, 5, 4},
        {2, 6, 7}, {2, 7, 3},
        {0, 4, 6}, {0, 6, 2},
        {1, 3, 7}, {1, 7, 5},
    };

    uint32_t first_vertex = vk_shadow.vertex_count;
    for (int i = 0; i < 12; i++) {
        if (!VK_Shadow_AddTriangle(corners[tris[i][0]],
                                   corners[tris[i][1]],
                                   corners[tris[i][2]])) {
            return false;
        }
    }
    vk_shadow_draw_t draw = {
        .kind = VK_SHADOW_DRAW_CPU_OPAQUE,
        .first = first_vertex,
        .count = vk_shadow.vertex_count - first_vertex,
        .two_sided = true,
    };
    return VK_Shadow_AppendDraw(range_count, &draw);
}

static bool VK_Shadow_ResolveCachedGpuCaster(int caster_index,
                                             const shadow_caster_t *caster,
                                             const bsp_t *world_bsp,
                                             vk_shadow_caster_gpu_cache_t **out_entry)
{
    if (out_entry) {
        *out_entry = NULL;
    }
    if (caster_index < 0 || !caster) {
        return false;
    }
    if (!VK_Shadow_EnsureCasterGpuCache((uint32_t)caster_index + 1u)) {
        return false;
    }
    vk_shadow_caster_gpu_cache_t *entry =
        &vk_shadow.caster_gpu_cache[caster_index];
    if (entry->stamp == vk_shadow.caster_gpu_cache_stamp) {
        if (out_entry) {
            *out_entry = entry;
        }
        return entry->valid;
    }

    entry->stamp = vk_shadow.caster_gpu_cache_stamp;
    entry->valid = false;
    entry->instance_index = 0;
    memset(&entry->desc, 0, sizeof(entry->desc));

    vk_shadow_gpu_joint_t temp_joints[256];
    uint32_t joint_count = 0;
    if (!VK_Entity_ResolveGpuShadowCaster(&caster->entity, vk_shadow.current_fd,
                                          world_bsp, &entry->desc, temp_joints,
                                          q_countof(temp_joints), &joint_count)) {
        return false;
    }

    uint32_t joint_offset = 0;
    if (entry->desc.kind == VK_SHADOW_GPU_CASTER_MD5) {
        if (!joint_count) {
            return false;
        }
        uint32_t needed_joints = 0;
        if (!VK_Shadow_AddCount(vk_shadow.md5_joint_count, joint_count,
                                &needed_joints, "md5 joint") ||
            !VK_Shadow_EnsureJointCapacity(needed_joints)) {
            return false;
        }
        joint_offset = vk_shadow.md5_joint_count;
        memcpy(vk_shadow.md5_joints + joint_offset, temp_joints,
               (size_t)joint_count * sizeof(*temp_joints));
        vk_shadow.md5_joint_count = needed_joints;
    }

    uint32_t needed_instances = 0;
    if (!VK_Shadow_AddCount(vk_shadow.gpu_instance_count, 1u,
                            &needed_instances, "gpu instance") ||
        !VK_Shadow_EnsureInstanceCapacity(needed_instances)) {
        return false;
    }
    uint32_t inst_idx = vk_shadow.gpu_instance_count++;
    vk_shadow_gpu_instance_t *inst = &vk_shadow.gpu_instances[inst_idx];
    memset(inst, 0, sizeof(*inst));
    VectorCopy(entry->desc.origin, inst->origin);
    if (entry->desc.kind == VK_SHADOW_GPU_CASTER_MD5) {
        inst->param.joint_palette_offset = joint_offset;
    } else {
        inst->param.frontlerp = entry->desc.frontlerp;
    }
    VectorCopy(entry->desc.scaled_axis[0], inst->axis0);
    VectorCopy(entry->desc.scaled_axis[1], inst->axis1);
    VectorCopy(entry->desc.scaled_axis[2], inst->axis2);

    entry->instance_index = inst_idx;
    entry->valid = true;
    if (out_entry) {
        *out_entry = entry;
    }
    return true;
}

static bool VK_Shadow_EmitCasterRange(const shadow_view_desc_t *view,
                                      const shadow_caster_t *casters,
                                      const int *caster_indices,
                                      int start_idx, int end_idx,
                                      const bsp_t *world_bsp,
                                      bool use_gpu_casters,
                                      bool allow_cull,
                                      uint32_t *range_count)
{
    if (!casters || !caster_indices || start_idx >= end_idx) {
        return true;
    }
    const bool skip_sky = (view && view->view_type == SHADOW_VIEW_SUN_CASCADE);

    const vk_shadow_face_bounds_t *world_bounds =
        world_bsp ? VK_Shadow_WorldFaceBounds(world_bsp) : NULL;
    VkBuffer bmodel_vbuf = VK_NULL_HANDLE;
    bool bmodel_vbuf_checked = false;

    for (int i = start_idx; i < end_idx; i++) {
        int caster_index = caster_indices[i];
        if (caster_index < 0) {
            continue;
        }
        const shadow_caster_t *caster = &casters[caster_index];

        if (use_gpu_casters) {
            vk_shadow_caster_gpu_cache_t *cached = NULL;
            if (VK_Shadow_ResolveCachedGpuCaster(caster_index, caster,
                                                 world_bsp, &cached) &&
                cached) {
                const bool two_sided = !allow_cull || cached->desc.reflected;
                if (cached->desc.kind == VK_SHADOW_GPU_CASTER_MD2) {
                    for (uint32_t m = 0; m < cached->desc.mesh_count; m++) {
                        const vk_shadow_gpu_mesh_t *gm = &cached->desc.meshes[m];
                        vk_shadow_draw_t draw = {
                            .kind = VK_SHADOW_DRAW_MD2,
                            .first = 0,
                            .count = gm->index_count,
                            .instance_index = cached->instance_index,
                            .vertex_buffer = gm->vertex_buffer,
                            .index_buffer = gm->index_buffer,
                            .new_frame_offset = gm->new_frame_offset,
                            .old_frame_offset = gm->old_frame_offset,
                            .two_sided = two_sided,
                        };
                        if (!VK_Shadow_AppendDraw(range_count, &draw)) {
                            return false;
                        }
                    }
                    continue;
                }
                if (cached->desc.kind == VK_SHADOW_GPU_CASTER_MD5) {
                    for (uint32_t m = 0; m < cached->desc.mesh_count; m++) {
                        const vk_shadow_gpu_mesh_t *gm = &cached->desc.meshes[m];
                        vk_shadow_draw_t draw = {
                            .kind = VK_SHADOW_DRAW_MD5,
                            .first = 0,
                            .count = gm->index_count,
                            .instance_index = cached->instance_index,
                            .vertex_buffer = gm->vertex_buffer,
                            .index_buffer = gm->index_buffer,
                            .two_sided = two_sided,
                        };
                        if (!VK_Shadow_AppendDraw(range_count, &draw)) {
                            return false;
                        }
                    }
                    continue;
                }
                if (cached->desc.kind == VK_SHADOW_GPU_CASTER_BMODEL &&
                    world_bsp && world_bsp->models &&
                    cached->desc.bmodel_index >= 1 &&
                    cached->desc.bmodel_index < world_bsp->nummodels) {
                    if (!bmodel_vbuf_checked) {
                        VK_Entity_GetGpuBmodelShadowBuffer(world_bsp,
                                                           &bmodel_vbuf, NULL);
                        bmodel_vbuf_checked = true;
                    }
                    if (bmodel_vbuf) {
                        const mmodel_t *bm =
                            &world_bsp->models[cached->desc.bmodel_index];
                        for (int f = 0; f < bm->numfaces; f++) {
                            const mface_t *face = &bm->firstface[f];
                            if (!face || !face->firstsurfedge ||
                                face->numsurfedges < 3) {
                                continue;
                            }
                            surfflags_t sf =
                                face->texinfo ? face->texinfo->draw_flags : 0;
                            const kmq2_skin_script_t *sc =
                                (face->texinfo && face->texinfo->kmq2_script)
                                    ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
                            if (((face->drawflags | sf) &
                                 (SURF_NODRAW | SURF_TRANS_MASK)) ||
                                (sc && (sc->noshadow || sc->nodraw)) ||
                                (skip_sky && ((face->drawflags | sf) & SURF_SKY))) {
                                continue;
                            }
                            int face_idx = (int)(face - world_bsp->faces);
                            uint32_t fv = 0, vc = 0;
                            if (!VK_Entity_GetGpuBmodelShadowFace(
                                    world_bsp, face_idx, &fv, &vc)) {
                                continue;
                            }
                            const vk_shadow_face_bounds_t *fb =
                                (world_bounds && face_idx >= 0 &&
                                 face_idx < world_bsp->numfaces)
                                    ? &world_bounds[face_idx] : NULL;
                            const bool alpha = fb && fb->alpha_test &&
                                               fb->alpha_descriptor_set;
                            vk_shadow_draw_t draw = {
                                .kind = alpha ? VK_SHADOW_DRAW_BMODEL_ALPHA
                                              : VK_SHADOW_DRAW_BMODEL_OPAQUE,
                                .first = fv,
                                .count = vc,
                                .instance_index = cached->instance_index,
                                .vertex_buffer = bmodel_vbuf,
                                .descriptor_set = alpha
                                    ? fb->alpha_descriptor_set : VK_NULL_HANDLE,
                                .two_sided = alpha ? true : two_sided,
                            };
                            if (!VK_Shadow_AppendDraw(range_count, &draw)) {
                                return false;
                            }
                        }
                        continue;
                    }
                }
            }
        }

        // CPU fallback (rollback r_shadow_gpu_casters 0, non-GPU models, or
        // bounds-only RF_CASTSHADOW entities).
        float scale_prod = 1.0f;
        for (int axis = 0; axis < 3; axis++) {
            float sc = (isfinite(caster->entity.scale[axis]) &&
                        caster->entity.scale[axis] != 0.0f)
                ? caster->entity.scale[axis]
                : 1.0f;
            if (axis == 1 && (caster->entity.flags & RF_MIRRORMODEL)) {
                sc = -sc;
            }
            scale_prod *= sc;
        }
        const bool cpu_two_sided = !allow_cull || (scale_prod < 0.0f);
        uint32_t caster_first_vertex = vk_shadow.vertex_count;
        vk_shadow_caster_emit_t opaque_emit = {
            .range_count = range_count,
            .pass = VK_SHADOW_CASTER_OPAQUE,
            .two_sided = cpu_two_sided,
        };
        if (!VK_Entity_EmitShadowCaster(&caster->entity, vk_shadow.current_fd,
                                        world_bsp, VK_Shadow_EmitCasterTriangle,
                                        &opaque_emit)) {
            return false;
        }
        uint32_t added = vk_shadow.vertex_count - caster_first_vertex;
        if (added) {
            vk_shadow_draw_t draw = {
                .kind = VK_SHADOW_DRAW_CPU_OPAQUE,
                .first = caster_first_vertex,
                .count = added,
                .two_sided = cpu_two_sided,
            };
            if (!VK_Shadow_AppendDraw(range_count, &draw)) {
                return false;
            }
        } else if (!(caster->entity.model & BIT(31)) &&
                   (caster->flags & RF_CASTSHADOW)) {
            if (!VK_Shadow_EmitBoundsCaster(caster, range_count)) {
                return false;
            }
        }

        if (caster->entity.model & BIT(31)) {
            vk_shadow_caster_emit_t alpha_emit = {
                .range_count = range_count,
                .pass = VK_SHADOW_CASTER_ALPHA,
                .two_sided = true,
            };
            if (!VK_Entity_EmitShadowCaster(&caster->entity,
                                            vk_shadow.current_fd, world_bsp,
                                            VK_Shadow_EmitCasterTriangle,
                                            &alpha_emit)) {
                return false;
            }
        }
    }
    return true;
}

static void VK_Shadow_RecordLightPage(const shadow_view_desc_t *view)
{
    if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
        if (view->cascade >= 0 &&
            view->cascade < SHADOW_FRONTEND_MAX_SUN_CASCADES) {
            vk_shadow.sun_cascade_mask |= BIT(view->cascade);
        }
        if (view->is_far_cascade) {
            vk_shadow.far_cascade_active = true;
        }
        if (vk_shadow.uniform.sun[0] < 0.0f ||
            (float)view->page.index < vk_shadow.uniform.sun[0]) {
            vk_shadow.uniform.sun[0] = (float)view->page.index;
        }
        int cascade_count = 0;
        for (int i = 0; i < SHADOW_FRONTEND_MAX_SUN_CASCADES; i++) {
            if (vk_shadow.sun_cascade_mask & BIT(i)) {
                cascade_count++;
            }
        }
        vk_shadow.uniform.sun[1] = (float)cascade_count;
        const r_map_lighting_info_t *ml = R_MapLights_GetLastInfo();
        vk_shadow.uniform.sun[2] = (ml && ml->sun_shadow_floor > 0.05f)
            ? Q_clipf(ml->sun_shadow_floor, 0.24f, 0.75f) : 0.42f;
        vk_shadow.uniform.sun[3] = (ml && ml->sun_ref_luma > 0.05f)
            ? Q_clipf(ml->sun_ref_luma, 0.25f, 1.50f) : 0.72f;
        return;
    }

    if (view->light_index >= R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO) {
        return;
    }

    vk_shadow_light_pages_t *light = &vk_shadow.lights[view->light_index];
    const bool first_page = (light->page_count == 0);
    light->view_type = view->view_type;
    if (view->view_type == SHADOW_VIEW_POINT_FACE &&
        view->face >= 0 && view->face < SHADOW_FRONTEND_POINT_FACES) {
        light->pages[view->face] = (int)view->page.index;
    } else {
        light->pages[0] = (int)view->page.index;
    }

    int count = 0;
    for (int i = 0; i < SHADOW_FRONTEND_POINT_FACES; i++) {
        if (light->pages[i] >= 0) {
            count++;
        }
    }
    light->page_count = count;
    if (first_page && count > 0 &&
        vk_shadow.active_light_sphere_count < R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO) {
        vec4_t *sphere =
            &vk_shadow.active_light_spheres[vk_shadow.active_light_sphere_count++];
        VectorCopy(view->origin, *sphere);
        (*sphere)[3] = max(view->far_z, 0.0f);
    }
}

static void VK_Shadow_RegisterView(const shadow_view_desc_t *view)
{
    if (!VK_Shadow_ValidView(view) || !vk_shadow.resources_ok) {
        return;
    }

    vk_shadow_uniform_page_t *page =
        &vk_shadow.pages_all[view->page.index];
    const vk_shadow_page_mapping_t *mapping =
        &vk_shadow_page_mappings[view->page.index];
    if (!mapping->valid || mapping->generation != view->page.generation ||
        mapping->pool_index != vk_shadow_active_resolution_pool) {
        return;
    }
    float linear_near = 0.0f;
    float linear_inv_range = 0.0f;
    VK_Shadow_ViewLinearDepthParams(view, &linear_near, &linear_inv_range);

    VK_Shadow_BuildPush(view, page->matrix);
    page->params[0] = (float)view->filter_family;
    page->params[1] = 1.0f / (float)max(vk_shadow.resolution, 1);
    page->params[2] = VK_Shadow_ViewReceiverBias(view);
    page->params[3] = VK_Shadow_ViewNormalOffset(view);
    page->location[0] = (float)mapping->pool_layer;
    page->location[1] = (float)mapping->pool_index;
    page->location[2] = linear_near;
    page->location[3] = linear_inv_range;
    if (view->page.index < VK_SHADOW_MAX_PAGES_UBO) {
        vk_shadow.uniform.pages[view->page.index] = *page;
    }

    vk_shadow.max_active_page = max(vk_shadow.max_active_page,
                                    (int)view->page.index);
    VK_Shadow_RecordLightPage(view);
}

bool VK_Shadow_Init(vk_context_t *ctx)
{
    memset(&vk_shadow, 0, sizeof(vk_shadow));
    memset(vk_shadow_resolution_pools, 0,
           sizeof(vk_shadow_resolution_pools));
    memset(vk_shadow_pool_frame_required_pages, 0,
           sizeof(vk_shadow_pool_frame_required_pages));
    memset(vk_shadow_pool_completed_required_pages, 0,
           sizeof(vk_shadow_pool_completed_required_pages));
    memset(vk_shadow_pool_shrink_target_capacity, 0,
           sizeof(vk_shadow_pool_shrink_target_capacity));
    memset(vk_shadow_pool_shrink_stable_frames, 0,
           sizeof(vk_shadow_pool_shrink_stable_frames));
    memset(vk_shadow_page_mappings, 0, sizeof(vk_shadow_page_mappings));
    vk_shadow_active_resolution_pool = 0;
    if (!ctx) {
        return false;
    }
    vk_shadow.ctx = ctx;
    vk_shadow.initialized = true;
    vk_shadow_shrink_frames = Cvar_Get("vk_shadow_shrink_frames", "180",
                                       CVAR_ARCHIVE);
    vk_shadowmaps_skip_planar = Cvar_Get("r_shadowmaps_skip_planar", "1",
                                         CVAR_ARCHIVE);
    vk_shadow_cull = Cvar_Get("r_shadow_cull", "1", CVAR_ARCHIVE);
    vk_shadow_gpu_casters = Cvar_Get("r_shadow_gpu_casters", "1", CVAR_ARCHIVE);
    vk_shadow_double_buffer = Cvar_Get("r_vk_shadow_double_buffer", "1",
                                       CVAR_ARCHIVE);
    vk_shadow_filter_spec = Cvar_Get("r_vk_shadow_filter_spec", "1",
                                     CVAR_ARCHIVE);
    vk_clustered_lights = Cvar_Get("r_clustered_lights", "1", CVAR_ARCHIVE);
    vk_dlight_stress = Cvar_Get("r_dlight_stress", "0", CVAR_NOARCHIVE);
    vk_shadow_test_fail_recreate = Cvar_Get("vk_shadow_test_fail_recreate",
                                            "0", CVAR_NOARCHIVE);
    vk_shadow_test_sun_resolution_drop_after_frames = Cvar_Get(
        "vk_shadow_test_sun_resolution_drop_after_frames", "0",
        CVAR_NOARCHIVE);
    vk_shadow.depth_format =
        VK_Shadow_ChooseDepthFormat(&vk_shadow.depth_linear_filtering);
    if (vk_shadow.depth_format == VK_FORMAT_UNDEFINED) {
        Com_EPrintf("Vulkan shadow: no depth format supports attachment sampling\n");
        memset(&vk_shadow, 0, sizeof(vk_shadow));
        return false;
    }
    vk_shadow_preferred_vsm_format =
        VK_Shadow_ChooseMomentFormat(false, &vk_shadow_vsm_linear_filtering);
    vk_shadow_preferred_evsm_format =
        VK_Shadow_ChooseMomentFormat(true, &vk_shadow_evsm_linear_filtering);
    if (vk_shadow_preferred_vsm_format == VK_FORMAT_UNDEFINED ||
        vk_shadow_preferred_evsm_format == VK_FORMAT_UNDEFINED) {
        Com_EPrintf("Vulkan shadow: no color format supports moment pages\n");
        memset(&vk_shadow, 0, sizeof(vk_shadow));
        return false;
    }
    vk_shadow_vsm_mips_supported =
        VK_Shadow_ColorFormatMipBlitUsable(vk_shadow_preferred_vsm_format);
    vk_shadow_evsm_mips_supported =
        VK_Shadow_ColorFormatMipBlitUsable(vk_shadow_preferred_evsm_format);
    vk_shadow.moment_format = vk_shadow_preferred_vsm_format;
    vk_shadow.moment_linear_filtering = vk_shadow_vsm_linear_filtering;
    vk_shadow.moment_mips_supported = vk_shadow_vsm_mips_supported;
    if (!VK_Shadow_CreateDescriptors()) {
        VK_Shadow_DestroyResources();
        VK_Shadow_DestroyDescriptors();
        memset(&vk_shadow, 0, sizeof(vk_shadow));
        return false;
    }
    vk_shadow_preferred_depth_format = vk_shadow.depth_format;
    memset(&vk_shadow.uniform, 0, sizeof(vk_shadow.uniform));
    memcpy(vk_shadow.uniform.r10_pbr, vk_shadow.saved_r10_pbr, sizeof(vk_shadow.uniform.r10_pbr));
    memcpy(vk_shadow.uniform.r10_pbr2, vk_shadow.saved_r10_pbr2, sizeof(vk_shadow.uniform.r10_pbr2));
    memcpy(vk_shadow.uniform.r16_pbr_ext, vk_shadow.saved_r16_pbr_ext, sizeof(vk_shadow.uniform.r16_pbr_ext));
    memcpy(vk_shadow.uniform.r18_shadow_fx, vk_shadow.saved_r18_shadow_fx, sizeof(vk_shadow.uniform.r18_shadow_fx));
    memcpy(vk_shadow.uniform.r15_cookies, vk_shadow.saved_r15_cookies, sizeof(vk_shadow.uniform.r15_cookies));
    memcpy(vk_shadow.uniform.r14_ssr, vk_shadow.saved_r14_ssr, sizeof(vk_shadow.uniform.r14_ssr));
    memcpy(vk_shadow.uniform.player_vis_rim_color, vk_shadow.saved_player_vis_rim_color, sizeof(vk_shadow.uniform.player_vis_rim_color));
    memcpy(vk_shadow.uniform.player_vis_rim_params, vk_shadow.saved_player_vis_rim_params, sizeof(vk_shadow.uniform.player_vis_rim_params));
    if (vk_shadow.has_saved_liquid) {
        memcpy(vk_shadow.uniform.liquid_wave, vk_shadow.saved_liquid.wave, sizeof(vk_shadow.uniform.liquid_wave));
        memcpy(vk_shadow.uniform.liquid_optics, vk_shadow.saved_liquid.optics, sizeof(vk_shadow.uniform.liquid_optics));
        memcpy(vk_shadow.uniform.liquid_surface, vk_shadow.saved_liquid.surface, sizeof(vk_shadow.uniform.liquid_surface));
        memcpy(vk_shadow.uniform.liquid_bounds, vk_shadow.saved_liquid.bounds, sizeof(vk_shadow.uniform.liquid_bounds));
        memcpy(vk_shadow.uniform.liquid_flags, vk_shadow.saved_liquid.flags, sizeof(vk_shadow.uniform.liquid_flags));
        memcpy(vk_shadow.uniform.liquid_view_right, vk_shadow.saved_liquid.view_right, sizeof(vk_shadow.uniform.liquid_view_right));
        memcpy(vk_shadow.uniform.liquid_view_up, vk_shadow.saved_liquid.view_up, sizeof(vk_shadow.uniform.liquid_view_up));
    }
    vk_shadow.uniform.sun[0] = -1.0f;
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (!VK_Shadow_CreateUniformBuffer(&vk_shadow.frame_resources[i])) {
            VK_Shadow_DestroyResources();
            for (uint32_t j = 0; j < VK_MAX_FRAMES_IN_FLIGHT; ++j) {
                VK_Shadow_DestroyUniformBuffer(&vk_shadow.frame_resources[j]);
            }
            VK_Shadow_DestroyDescriptors();
            memset(&vk_shadow, 0, sizeof(vk_shadow));
            return false;
        }
        memcpy(vk_shadow.frame_resources[i].uniform_mapped,
               &vk_shadow.uniform, sizeof(vk_shadow.uniform));
    }
    if (!VK_Shadow_EnsureResources(64, SHADOW_STORAGE_DEPTH_COMPARE, 1,
                                   false, NULL)) {
        VK_Shadow_DestroyResources();
        for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
            VK_Shadow_DestroyUniformBuffer(&vk_shadow.frame_resources[i]);
        }
        VK_Shadow_DestroyDescriptors();
        memset(&vk_shadow, 0, sizeof(vk_shadow));
        return false;
    }
    /* Shadow graphics pipelines & light-cluster compute pipeline are compiled
     * lazily on first shadowed view / first clustered dlight frame. */
    VK_Shadow_UpdateDescriptorSet();
    return true;
}

void VK_Shadow_Shutdown(vk_context_t *ctx)
{
    (void)ctx;
    if (!vk_shadow.initialized) {
        return;
    }
    if (vk_shadow.ctx && vk_shadow.ctx->device) {
        vkDeviceWaitIdle(vk_shadow.ctx->device);
    }
    VK_Shadow_FreeWorldCache();
    VK_Shadow_ReapRetiredResources(true);
    VK_Shadow_DestroyResolutionPools();
    VK_Shadow_DestroySharedPipeCache();
    VK_Shadow_DestroyClusterPipeline();
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_Shadow_DestroyFrameGpuBuffers(&vk_shadow.frame_resources[i]);
        VK_Shadow_DestroyUniformBuffer(&vk_shadow.frame_resources[i]);
    }
    VK_Shadow_DestroyDescriptors();
    free(vk_shadow.vertices);
    free(vk_shadow.world_indices);
    free(vk_shadow.gpu_instances);
    free(vk_shadow.md5_joints);
    free(vk_shadow.caster_gpu_cache);
    free(vk_shadow.draws);
    memset(&vk_shadow, 0, sizeof(vk_shadow));
}

VkDescriptorSetLayout VK_Shadow_GetDescriptorSetLayout(void)
{
    return vk_shadow.descriptor_set_layout;
}

VkDescriptorSet VK_Shadow_GetDescriptorSet(void)
{
    VK_Shadow_SyncCurrentFrameDescriptorSet();
    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    return frame ? frame->descriptor_set : VK_NULL_HANDLE;
}

void VK_Shadow_CmdOverrideViewOrigin(VkCommandBuffer cmd, const vec3_t vieworg,
                                     bool restore_main)
{
    if (!cmd || !vk_shadow.initialized) {
        return;
    }
    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    if (!frame || !frame->uniform_buffer) {
        return;
    }
    float v_org[4];
    float v_cluster_org[4];
    float v_fx[4];
    float v_vol[4];
    float v_ssr[4];
    memcpy(v_org, vk_shadow.uniform.view_origin, sizeof(v_org));
    memcpy(v_cluster_org, vk_shadow.uniform.cluster.view_origin, sizeof(v_cluster_org));
    memcpy(v_fx, vk_shadow.uniform.fx_params, sizeof(v_fx));
    memcpy(v_vol, vk_shadow.uniform.r12_vol, sizeof(v_vol));
    memcpy(v_ssr, vk_shadow.uniform.r14_ssr, sizeof(v_ssr));
    if (!restore_main) {
        if (vieworg) {
            v_org[0] = vieworg[0];
            v_org[1] = vieworg[1];
            v_org[2] = vieworg[2];
        }
        /* Subview renders at different resolution/camera than main frustum:
         * bypass main-camera froxel cluster grid, volumetric froxels, SSR IBL
         * suppression, and recursive reflect sampling during subview pass. */
        v_cluster_org[3] = 0.0f;
        v_fx[3] = 0.0f;
        v_vol[0] = 0.0f;
        v_ssr[0] = 0.0f;
    }

    const VkPipelineStageFlags compute_stage =
        (vk_shadow.ctx && vk_shadow.ctx->compute_supported)
            ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0;
    const VkPipelineStageFlags shader_stages =
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
        compute_stage;
    VkBufferMemoryBarrier pre_barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = frame->uniform_buffer,
        .offset = 0,
        .size = VK_WHOLE_SIZE,
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_HOST_BIT | shader_stages,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 1, &pre_barrier, 0, NULL);
    vkCmdUpdateBuffer(cmd, frame->uniform_buffer,
                      (VkDeviceSize)offsetof(vk_shadow_uniform_t, view_origin),
                      sizeof(v_org), v_org);
    vkCmdUpdateBuffer(cmd, frame->uniform_buffer,
                      (VkDeviceSize)(offsetof(vk_shadow_uniform_t, cluster) +
                                     offsetof(renderer_light_cluster_uniform_t, view_origin)),
                      sizeof(v_cluster_org), v_cluster_org);
    vkCmdUpdateBuffer(cmd, frame->uniform_buffer,
                      (VkDeviceSize)offsetof(vk_shadow_uniform_t, fx_params),
                      sizeof(v_fx), v_fx);
    vkCmdUpdateBuffer(cmd, frame->uniform_buffer,
                      (VkDeviceSize)offsetof(vk_shadow_uniform_t, r12_vol),
                      sizeof(v_vol), v_vol);
    vkCmdUpdateBuffer(cmd, frame->uniform_buffer,
                      (VkDeviceSize)offsetof(vk_shadow_uniform_t, r14_ssr),
                      sizeof(v_ssr), v_ssr);
    VkBufferMemoryBarrier post_barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = frame->uniform_buffer,
        .offset = 0,
        .size = VK_WHOLE_SIZE,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         shader_stages, 0,
                         0, NULL, 1, &post_barrier, 0, NULL);
}

bool VK_Shadow_HasActiveReceiverLighting(void)
{
    return vk_shadow.sun_active ||
           vk_shadow.uniform.dlight_count[0] > 0.0f ||
           vk_shadow.uniform.r11_lighting[0] > 0.5f ||
           vk_shadow.uniform.r10_pbr[0] > 0.5f;
}

bool VK_Shadow_HasActiveSunLighting(void)
{
    return vk_shadow.sun_active;
}

bool VK_Shadow_HasActiveR11Lighting(void)
{
    return vk_shadow.uniform.r11_lighting[0] > 0.5f;
}

int VK_Shadow_ActiveFilterSpec(void)
{
    if (!vk_shadow.initialized || !vk_shadow.frame_active ||
        !vk_shadow.policy.enabled ||
        (vk_shadow_filter_spec && !vk_shadow_filter_spec->integer)) {
        return -1;
    }
    switch (vk_shadow.policy.filter_family) {
    case SHADOW_FILTER_HARD:
        return 0;
    case SHADOW_FILTER_PCF:
        return 1;
    case SHADOW_FILTER_VSM:
    case SHADOW_FILTER_EVSM:
        return 2;
    case SHADOW_FILTER_PCSS:
        return 3;
    default:
        return -1;
    }
}

int VK_Shadow_ConfiguredFilterSpec(void)
{
    if (!vk_shadow.initialized ||
        (vk_shadow_filter_spec && !vk_shadow_filter_spec->integer)) {
        return -1;
    }
    static cvar_t *cv = NULL;
    if (!cv) cv = Cvar_FindVar("r_shadow_filter");
    const int f = cv ? cv->integer : (int)SHADOW_FILTER_PCF;
    switch (f) {
    case SHADOW_FILTER_HARD:
        return 0;
    case SHADOW_FILTER_PCF:
        return 1;
    case SHADOW_FILTER_VSM:
    case SHADOW_FILTER_EVSM:
        return 2;
    case SHADOW_FILTER_PCSS:
        return 3;
    default:
        return 1;
    }
}

bool VK_Shadow_ClusteredLightsActive(void)
{
    return vk_shadow.initialized && vk_shadow.cluster_active;
}

bool VK_Shadow_SuppressPlanar(const vec3_t origin, float radius)
{
    if (!vk_shadowmaps_skip_planar || vk_shadowmaps_skip_planar->integer == 0) {
        return false;
    }
    if (!vk_shadow.frame_active || !vk_shadow.policy.enabled) {
        return false;
    }
    if (vk_shadowmaps_skip_planar->integer >= 2) {
        return true;
    }
    if (vk_shadow.sun_active) {
        return true;
    }
    if (!origin) {
        return false;
    }
    float ent_r = max(radius, 0.0f);
    for (int i = 0; i < vk_shadow.active_light_sphere_count; i++) {
        const float *s = vk_shadow.active_light_spheres[i];
        float reach = s[3] + ent_r;
        if (DistanceSquared(origin, s) <= reach * reach) {
            return true;
        }
    }
    return false;
}

bool VK_Shadow_HasActiveSurfaceFog(void)
{
    const uint32_t flags = (uint32_t)(vk_shadow.uniform.fog_params[3] + 0.5f);
    return (flags & (VK_FOG_GLOBAL | VK_FOG_HEIGHT)) != 0;
}

bool VK_Shadow_FogEnabled(void)
{
    if (!vk_fog) {
        vk_fog = Cvar_Get("vk_fog", "1", 0);
    }
    return vk_fog && vk_fog->integer > 0;
}

bool VK_Shadow_GetSkyFogClearColor(vec3_t out_color)
{
    if (!out_color) {
        return false;
    }
    const uint32_t flags = (uint32_t)(vk_shadow.uniform.fog_params[3] + 0.5f);
    if ((flags & VK_FOG_SKY) == 0) {
        return false;
    }
    const float clear_scale = 250.0f / 255.0f;
    VectorScale(vk_shadow.uniform.fog_color_density, clear_scale, out_color);
    return true;
}

static void VK_Shadow_FillDlightPages(int source_index,
                                      vk_shadow_uniform_dlight_t *out)
{
    Vector4Set(out->shadow_pages0, -1.0f, -1.0f, -1.0f, -1.0f);
    Vector4Set(out->shadow_pages1, -1.0f, -1.0f, 0.0f, 0.0f);

    if (source_index < 0 || source_index >= R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO) {
        return;
    }

    const vk_shadow_light_pages_t *light = &vk_shadow.lights[source_index];
    if (light->page_count <= 0) {
        return;
    }

    for (int i = 0; i < 4; i++) {
        out->shadow_pages0[i] = (float)light->pages[i];
    }
    out->shadow_pages1[0] = (float)light->pages[4];
    out->shadow_pages1[1] = (float)light->pages[5];
    out->shadow_pages1[2] =
        light->view_type == SHADOW_VIEW_POINT_FACE ? 1.0f : 2.0f;
    out->shadow_pages1[3] = (float)light->page_count;
}

static void VK_Shadow_UpdateFog(const refdef_t *fd)
{
    if (!vk_fog) {
        vk_fog = Cvar_Get("vk_fog", "1", 0);
    }

    memset(vk_shadow.uniform.fog_color_density, 0,
           sizeof(vk_shadow.uniform.fog_color_density));
    memset(vk_shadow.uniform.heightfog_start, 0,
           sizeof(vk_shadow.uniform.heightfog_start));
    memset(vk_shadow.uniform.heightfog_end, 0,
           sizeof(vk_shadow.uniform.heightfog_end));
    memset(vk_shadow.uniform.fog_params, 0,
           sizeof(vk_shadow.uniform.fog_params));

    if (!fd || !vk_fog || vk_fog->integer <= 0) {
        return;
    }

    const bool linear_pipe = VK_IsLinearPipeline();
    const bool has_map_surface_fog = (fd->fog.density > 0.0f) ||
        (fd->heightfog.density > 0.0f && fd->heightfog.falloff > 0.0f);
    const bool vol_replaces_fog = !(fd->rdflags & RDF_NOWORLDMODEL) &&
        R_Volumetrics_IsEnabled() && R_Volumetrics_ReplacesMapFog() &&
        has_map_surface_fog;

    // Always upload global fog color (converted to pipeline space) whenever
    // global fog, sky fog, or volumetric fog replacement far-tail needs it.
    if (fd->fog.density > 0.0f || fd->fog.sky_factor > 0.0f || vol_replaces_fog) {
        R_Fog_ColorToPipeline(fd->fog.color, linear_pipe,
                              vk_shadow.uniform.fog_color_density);
    }

    uint32_t flags = 0;
    if (fd->fog.sky_factor > 0.0f) {
        vk_shadow.uniform.fog_params[2] = fd->fog.sky_factor;
        flags |= VK_FOG_SKY;
    }
    if (!vol_replaces_fog) {
        if (fd->fog.density > 0.0f) {
            vk_shadow.uniform.fog_color_density[3] = fd->fog.density * (1.0f / 64.0f);
            flags |= VK_FOG_GLOBAL;
        }
        if (fd->heightfog.density > 0.0f && fd->heightfog.falloff > 0.0f) {
            /* Keep heightfog gradient endpoints in authored sRGB so the shader
             * mixes in sRGB space and linearizes afterward when VK_FOG_LINEAR is set. */
            R_Fog_ColorToPipeline(fd->heightfog.start.color, false,
                                  vk_shadow.uniform.heightfog_start);
            vk_shadow.uniform.heightfog_start[3] = fd->heightfog.start.dist;
            R_Fog_ColorToPipeline(fd->heightfog.end.color, false,
                                  vk_shadow.uniform.heightfog_end);
            vk_shadow.uniform.heightfog_end[3] = fd->heightfog.end.dist;
            vk_shadow.uniform.fog_params[0] = fd->heightfog.density;
            vk_shadow.uniform.fog_params[1] = fd->heightfog.falloff;
            flags |= VK_FOG_HEIGHT;
            if (linear_pipe) {
                flags |= VK_FOG_LINEAR;
            }
        }
        if (fd->fog_radial && (flags & (VK_FOG_GLOBAL | VK_FOG_HEIGHT))) {
            flags |= VK_FOG_RADIAL;
        }
        if (fd->fog_radial && fd->fog_sky_brush && (flags & VK_FOG_GLOBAL)) {
            flags |= VK_FOG_SKY_BRUSH;
        }
    }
    vk_shadow.uniform.fog_params[3] = (float)flags;
}

void VK_Shadow_SetFxParams(float caustics_strength, float time_sec,
                           float cam_underwater, float reflect_strength,
                           const float reflect_vp[16])
{
    vk_shadow.uniform.fx_params[0] = caustics_strength;
    vk_shadow.uniform.fx_params[1] = time_sec;
    vk_shadow.uniform.fx_params[2] = cam_underwater;
    vk_shadow.uniform.fx_params[3] = reflect_strength;
    if (reflect_vp) {
        memcpy(vk_shadow.uniform.reflect_vp, reflect_vp,
               sizeof(vk_shadow.uniform.reflect_vp));
    } else {
        memset(vk_shadow.uniform.reflect_vp, 0,
               sizeof(vk_shadow.uniform.reflect_vp));
    }
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, fx_params);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
}

void VK_Shadow_SetReflectStrength(float reflect_strength)
{
    vk_shadow.uniform.fx_params[3] = reflect_strength;
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t ofs = offsetof(vk_shadow_uniform_t, fx_params) +
                               3u * sizeof(float);
            memcpy((byte *)frame->uniform_mapped + ofs,
                   &vk_shadow.uniform.fx_params[3], sizeof(float));
        }
    }
}

void VK_Shadow_SetPresentationParams(bool linear_pipeline, bool lm_is_hdr,
                                     float cel_steps, bool liquid_enable,
                                     float depth_fade_inv_dist, float znear,
                                     const r_liquid_ripple_uniforms_t *ripples)
{
    vk_shadow.uniform.present_world[0] = linear_pipeline ? 1.0f : 0.0f;
    vk_shadow.uniform.present_world[1] = lm_is_hdr ? 1.0f : 0.0f;
    vk_shadow.uniform.present_world[2] = cel_steps;
    vk_shadow.uniform.present_world[3] = liquid_enable ? 1.0f : 0.0f;
    vk_shadow.uniform.depth_fade_params[0] = depth_fade_inv_dist;
    vk_shadow.uniform.depth_fade_params[1] = znear;
    vk_shadow.uniform.depth_fade_params[2] = 0.0f;
    vk_shadow.uniform.depth_fade_params[3] = 0.0f;
    if (ripples) {
        memcpy(vk_shadow.uniform.ripple_pos, ripples->pos_time,
               sizeof(vk_shadow.uniform.ripple_pos));
        memcpy(vk_shadow.uniform.ripple_params, ripples->params,
               sizeof(vk_shadow.uniform.ripple_params));
    } else {
        memset(vk_shadow.uniform.ripple_pos, 0,
               sizeof(vk_shadow.uniform.ripple_pos));
        memset(vk_shadow.uniform.ripple_params, 0,
               sizeof(vk_shadow.uniform.ripple_params));
    }
    vk_shadow.uniform_dirty = true;
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, present_world);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
}

void VK_Shadow_SetLiquidParams(const r_liquid_uniforms_t *liquids,
                               const float view_proj[16],
                               float reflect_plane_z,
                               float crop_x,
                               float crop_y)
{
    if (liquids) {
        vk_shadow.saved_liquid = *liquids;
        vk_shadow.has_saved_liquid = true;
        memcpy(vk_shadow.uniform.liquid_wave, liquids->wave,
               sizeof(vk_shadow.uniform.liquid_wave));
        memcpy(vk_shadow.uniform.liquid_optics, liquids->optics,
               sizeof(vk_shadow.uniform.liquid_optics));
        memcpy(vk_shadow.uniform.liquid_surface, liquids->surface,
               sizeof(vk_shadow.uniform.liquid_surface));
        memcpy(vk_shadow.uniform.liquid_bounds, liquids->bounds,
               sizeof(vk_shadow.uniform.liquid_bounds));
        memcpy(vk_shadow.uniform.liquid_flags, liquids->flags,
               sizeof(vk_shadow.uniform.liquid_flags));
        memcpy(vk_shadow.uniform.liquid_view_right, liquids->view_right,
               sizeof(vk_shadow.uniform.liquid_view_right));
        memcpy(vk_shadow.uniform.liquid_view_up, liquids->view_up,
               sizeof(vk_shadow.uniform.liquid_view_up));
        vk_shadow.uniform.banks = *R_Liquids_Banks();
        vk_shadow.uniform.ripple_pos[1][0] = reflect_plane_z;
        vk_shadow.uniform.ripple_pos[1][1] = crop_x;
        vk_shadow.uniform.ripple_pos[1][2] = crop_y;
        memcpy(vk_shadow.uniform.ripple_params[0], liquids->aux_params,
               sizeof(vk_shadow.uniform.ripple_params[0]));
        memcpy(vk_shadow.uniform.ripple_params[1], liquids->texel_info,
               sizeof(vk_shadow.uniform.ripple_params[1]));
    } else {
        memset(&vk_shadow.saved_liquid, 0, sizeof(vk_shadow.saved_liquid));
        vk_shadow.has_saved_liquid = false;
        memset(vk_shadow.uniform.liquid_wave, 0,
               sizeof(vk_shadow.uniform.liquid_wave) * 7u);
        memset(vk_shadow.uniform.ripple_pos, 0,
               sizeof(vk_shadow.uniform.ripple_pos));
        memset(vk_shadow.uniform.ripple_params, 0,
               sizeof(vk_shadow.uniform.ripple_params));
    }
    if (view_proj) {
        memcpy(vk_shadow.uniform.liquid_view_proj, view_proj,
               sizeof(vk_shadow.uniform.liquid_view_proj));
    } else {
        memset(vk_shadow.uniform.liquid_view_proj, 0,
               sizeof(vk_shadow.uniform.liquid_view_proj));
    }
    vk_shadow.uniform_dirty = true;
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t rip_ofs = offsetof(vk_shadow_uniform_t, ripple_pos);
            const size_t rip_sz = sizeof(vk_shadow.uniform.ripple_pos) +
                                  sizeof(vk_shadow.uniform.ripple_params);
            memcpy((byte *)frame->uniform_mapped + rip_ofs,
                   (const byte *)&vk_shadow.uniform + rip_ofs, rip_sz);
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, liquid_wave);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
}

void VK_Shadow_SetDeferredCausticVolumes(const r_liquid_volume_t *vols,
                                         int count,
                                         const float inv_vp[16],
                                         float z_near, float z_far,
                                         float strength)
{
    if (inv_vp) {
        memcpy(vk_shadow.uniform.liquid_inv_view_proj, inv_vp,
               sizeof(vk_shadow.uniform.liquid_inv_view_proj));
    } else {
        memset(vk_shadow.uniform.liquid_inv_view_proj, 0,
               sizeof(vk_shadow.uniform.liquid_inv_view_proj));
    }
    memset(vk_shadow.uniform.liquid_vol_min, 0, sizeof(vk_shadow.uniform.liquid_vol_min));
    memset(vk_shadow.uniform.liquid_vol_max, 0, sizeof(vk_shadow.uniform.liquid_vol_max));
    int n = 0;
    if (vols && count > 0) {
        n = min(count, R_LIQUID_MAX_VOLUMES);
        for (int i = 0; i < n; ++i) {
            vk_shadow.uniform.liquid_vol_min[i][0] = vols[i].mins[0];
            vk_shadow.uniform.liquid_vol_min[i][1] = vols[i].mins[1];
            vk_shadow.uniform.liquid_vol_min[i][2] = vols[i].mins[2];
            vk_shadow.uniform.liquid_vol_min[i][3] = R_Liquids_KindToShaderFloat(vols[i].type);
            vk_shadow.uniform.liquid_vol_max[i][0] = vols[i].maxs[0];
            vk_shadow.uniform.liquid_vol_max[i][1] = vols[i].maxs[1];
            vk_shadow.uniform.liquid_vol_max[i][2] = vols[i].maxs[2];
            vk_shadow.uniform.liquid_vol_max[i][3] = vols[i].maxs[2];
        }
    }
    vk_shadow.uniform.liquid_vol_info[0] = (float)n;
    vk_shadow.uniform.liquid_vol_info[1] = max(z_near, 0.25f);
    vk_shadow.uniform.liquid_vol_info[2] = max(z_far, 256.0f);
    vk_shadow.uniform.liquid_vol_info[3] = strength;

    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t ofs = offsetof(vk_shadow_uniform_t, liquid_inv_view_proj);
            memcpy((byte *)frame->uniform_mapped + ofs,
                   (const byte *)&vk_shadow.uniform + ofs,
                   sizeof(vk_shadow.uniform) - ofs);
        }
    }
}

void VK_Shadow_SetLavaHeatHazeParams(const float grid[4],
                                     const float params[4],
                                     const float inv_vp[16])
{
    if (inv_vp) {
        memcpy(vk_shadow.uniform.liquid_inv_view_proj, inv_vp,
               sizeof(vk_shadow.uniform.liquid_inv_view_proj));
    }
    if (grid) {
        memcpy(vk_shadow.uniform.liquid_haze_grid, grid,
               sizeof(vk_shadow.uniform.liquid_haze_grid));
    } else {
        memset(vk_shadow.uniform.liquid_haze_grid, 0,
               sizeof(vk_shadow.uniform.liquid_haze_grid));
    }
    if (params) {
        memcpy(vk_shadow.uniform.liquid_haze_params, params,
               sizeof(vk_shadow.uniform.liquid_haze_params));
    } else {
        memset(vk_shadow.uniform.liquid_haze_params, 0,
               sizeof(vk_shadow.uniform.liquid_haze_params));
    }
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t ofs = offsetof(vk_shadow_uniform_t, liquid_inv_view_proj);
            memcpy((byte *)frame->uniform_mapped + ofs,
                   (const byte *)&vk_shadow.uniform + ofs,
                   sizeof(vk_shadow.uniform) - ofs);
        }
    }
    vk_shadow.uniform_dirty = true;
}

void VK_Shadow_SetR11Lighting(const r_map_lighting_info_t *info,
                              float sun_angle_deg, const vec3_t view_dir)
{
    memset(vk_shadow.uniform.r11_lighting, 0,
           sizeof(vk_shadow.uniform.r11_lighting));
    memset(vk_shadow.uniform.r11_sun_dir, 0,
           sizeof(vk_shadow.uniform.r11_sun_dir));
    memset(vk_shadow.uniform.r11_sun_color, 0,
           sizeof(vk_shadow.uniform.r11_sun_color));
    memset(vk_shadow.uniform.r11_sky_ambient, 0,
           sizeof(vk_shadow.uniform.r11_sky_ambient));
    memset(vk_shadow.uniform.r11_gi_mins, 0,
           sizeof(vk_shadow.uniform.r11_gi_mins));
    Vector4Set(vk_shadow.uniform.r11_gi_inv_size, 1.0f, 1.0f, 1.0f, 0.0f);
    memset(vk_shadow.uniform.r11_view_dir, 0,
           sizeof(vk_shadow.uniform.r11_view_dir));

    const float sun_tan = tanf(DEG2RAD(Q_clipf(sun_angle_deg, 0.05f, 10.0f) * 0.5f));
    vk_shadow.uniform.r11_sun_dir[3] = sun_tan;
    vk_shadow.uniform.r11_sky_ambient[3] = vk_shadow.far_cascade_active ? 1.0f : 0.0f;
    if (view_dir) {
        VectorCopy(view_dir, vk_shadow.uniform.r11_view_dir);
    }

    if (info) {
        vk_shadow.uniform.r11_lighting[0] = (float)info->mode;
        vk_shadow.uniform.r11_lighting[1] = (float)info->gi_mode;
        vk_shadow.uniform.r11_lighting[2] = info->gi_strength;
        vk_shadow.uniform.r11_lighting[3] = info->direct_scale;
        VectorCopy(info->sun_dir, vk_shadow.uniform.r11_sun_dir);
        VectorCopy(info->sun_color, vk_shadow.uniform.r11_sun_color);
        vk_shadow.uniform.r11_sun_color[3] =
            info->sun_active ? info->sun_intensity : 0.0f;
        VectorCopy(info->sky_ambient, vk_shadow.uniform.r11_sky_ambient);
        vk_shadow.uniform.r11_gi_inv_size[3] = info->has_sky ? 1.0f : 0.0f;
        if (vk_shadow.uniform.sun[1] > 0.5f) {
            vk_shadow.uniform.sun[2] = (info->sun_shadow_floor > 0.05f)
                ? Q_clipf(info->sun_shadow_floor, 0.24f, 0.75f) : 0.42f;
            vk_shadow.uniform.sun[3] = (info->sun_ref_luma > 0.05f)
                ? Q_clipf(info->sun_ref_luma, 0.25f, 1.50f) : 0.72f;
        }

        const r_gi_grid_t *gi = R_MapLights_GetGiGrid();
        if (gi && gi->valid) {
            VectorCopy(gi->mins, vk_shadow.uniform.r11_gi_mins);
            vk_shadow.uniform.r11_gi_mins[3] = 1.0f;
            VectorCopy(gi->inv_size, vk_shadow.uniform.r11_gi_inv_size);
            vk_shadow.uniform.r11_gi_inv_size[3] = info->has_sky ? 1.0f : 0.0f;
        }
    }
    vk_shadow.uniform_dirty = true;
}

void VK_Shadow_SetVolumetrics(const float vol[4], const float vol2[4],
                              float znear, float zfar,
                              uint32_t scene_w, uint32_t scene_h)
{
    if (vol) {
        memcpy(vk_shadow.uniform.r12_vol, vol, sizeof(vk_shadow.uniform.r12_vol));
    } else {
        memset(vk_shadow.uniform.r12_vol, 0, sizeof(vk_shadow.uniform.r12_vol));
    }
    if (vol2) {
        memcpy(vk_shadow.uniform.r12_vol2, vol2, sizeof(vk_shadow.uniform.r12_vol2));
    } else {
        memset(vk_shadow.uniform.r12_vol2, 0, sizeof(vk_shadow.uniform.r12_vol2));
    }
    vk_shadow.uniform.r12_vol_depth[0] = max(znear, 0.5f);
    vk_shadow.uniform.r12_vol_depth[1] = max(zfar, znear + 16.0f);
    vk_shadow.uniform.r12_vol_depth[2] = 1.0f / (float)max(scene_w, 1u);
    vk_shadow.uniform.r12_vol_depth[3] = 1.0f / (float)max(scene_h, 1u);
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, r12_vol);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
    vk_shadow.uniform_dirty = true;
}

void VK_Shadow_SetPbrParams(const float r10_pbr[4], const float r10_pbr2[4])
{
    if (r10_pbr) {
        memcpy(vk_shadow.saved_r10_pbr, r10_pbr, sizeof(vk_shadow.saved_r10_pbr));
        memcpy(vk_shadow.uniform.r10_pbr, r10_pbr, sizeof(vk_shadow.uniform.r10_pbr));
    } else {
        memset(vk_shadow.saved_r10_pbr, 0, sizeof(vk_shadow.saved_r10_pbr));
        memset(vk_shadow.uniform.r10_pbr, 0, sizeof(vk_shadow.uniform.r10_pbr));
    }
    if (r10_pbr2) {
        memcpy(vk_shadow.saved_r10_pbr2, r10_pbr2, sizeof(vk_shadow.saved_r10_pbr2));
        memcpy(vk_shadow.uniform.r10_pbr2, r10_pbr2, sizeof(vk_shadow.uniform.r10_pbr2));
    } else {
        memset(vk_shadow.saved_r10_pbr2, 0, sizeof(vk_shadow.saved_r10_pbr2));
        memset(vk_shadow.uniform.r10_pbr2, 0, sizeof(vk_shadow.uniform.r10_pbr2));
    }
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, r10_pbr);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
    vk_shadow.uniform_dirty = true;
}

void VK_Shadow_SetPbrExtParams(const float r16_pbr_ext[4],
                               const float r18_shadow_fx[4],
                               const float r15_cookies[4],
                               const float r14_ssr[4])
{
    if (r16_pbr_ext) {
        memcpy(vk_shadow.saved_r16_pbr_ext, r16_pbr_ext, sizeof(vk_shadow.saved_r16_pbr_ext));
        memcpy(vk_shadow.uniform.r16_pbr_ext, r16_pbr_ext, sizeof(vk_shadow.uniform.r16_pbr_ext));
    }
    if (r18_shadow_fx) {
        memcpy(vk_shadow.saved_r18_shadow_fx, r18_shadow_fx, sizeof(vk_shadow.saved_r18_shadow_fx));
        memcpy(vk_shadow.uniform.r18_shadow_fx, r18_shadow_fx, sizeof(vk_shadow.uniform.r18_shadow_fx));
    }
    if (r15_cookies) {
        memcpy(vk_shadow.saved_r15_cookies, r15_cookies, sizeof(vk_shadow.saved_r15_cookies));
        memcpy(vk_shadow.uniform.r15_cookies, r15_cookies, sizeof(vk_shadow.uniform.r15_cookies));
    }
    if (r14_ssr) {
        memcpy(vk_shadow.saved_r14_ssr, r14_ssr, sizeof(vk_shadow.saved_r14_ssr));
        memcpy(vk_shadow.uniform.r14_ssr, r14_ssr, sizeof(vk_shadow.uniform.r14_ssr));
    }
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, r16_pbr_ext);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
    vk_shadow.uniform_dirty = true;
}

void VK_Shadow_SetPlayerVisParams(
    const float rim_color[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4],
    const float rim_params[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4])
{
    if (rim_color) {
        memcpy(vk_shadow.saved_player_vis_rim_color, rim_color,
               sizeof(vk_shadow.saved_player_vis_rim_color));
        memcpy(vk_shadow.uniform.player_vis_rim_color, rim_color,
               sizeof(vk_shadow.uniform.player_vis_rim_color));
    } else {
        memset(vk_shadow.saved_player_vis_rim_color, 0,
               sizeof(vk_shadow.saved_player_vis_rim_color));
        memset(vk_shadow.uniform.player_vis_rim_color, 0,
               sizeof(vk_shadow.uniform.player_vis_rim_color));
    }
    if (rim_params) {
        memcpy(vk_shadow.saved_player_vis_rim_params, rim_params,
               sizeof(vk_shadow.saved_player_vis_rim_params));
        memcpy(vk_shadow.uniform.player_vis_rim_params, rim_params,
               sizeof(vk_shadow.uniform.player_vis_rim_params));
    } else {
        memset(vk_shadow.saved_player_vis_rim_params, 0,
               sizeof(vk_shadow.saved_player_vis_rim_params));
        memset(vk_shadow.uniform.player_vis_rim_params, 0,
               sizeof(vk_shadow.uniform.player_vis_rim_params));
    }
    if (vk_shadow.initialized) {
        vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
        if (frame && frame->uniform_mapped) {
            const size_t tail_ofs = offsetof(vk_shadow_uniform_t, player_vis_rim_color);
            memcpy((byte *)frame->uniform_mapped + tail_ofs,
                   (const byte *)&vk_shadow.uniform + tail_ofs,
                   sizeof(vk_shadow.uniform) - tail_ofs);
        }
    }
    vk_shadow.uniform_dirty = true;
}

void VK_Shadow_ReleaseIdleResources(void)
{
    if (!vk_shadow.initialized || !vk_shadow.ctx || !vk_shadow.ctx->device) {
        return;
    }
    bool released_any = false;
    for (uint32_t pool_index = 0;
         pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
        if (!VK_Shadow_SelectResolutionPool(pool_index) ||
            !vk_shadow.resources_ok) {
            continue;
        }
        if (pool_index == 0) {
            if (vk_shadow.page_capacity > 1) {
                bool reallocated = false;
                if (VK_Shadow_EnsureResources(
                        VK_Shadow_ResolutionForPool(pool_index),
                        SHADOW_STORAGE_DEPTH_COMPARE, 1, true, &reallocated) &&
                    reallocated) {
                    VK_Shadow_InvalidatePoolMappings(pool_index, 1);
                    released_any = true;
                }
            }
            continue;
        }
        VK_Shadow_RetireActiveResources();
        VK_Shadow_InvalidatePoolMappings(pool_index, 0);
        released_any = true;
    }
    if (released_any) {
        VK_Shadow_MarkDescriptorsDirty();
        memset(vk_shadow_pool_frame_required_pages, 0,
               sizeof(vk_shadow_pool_frame_required_pages));
        memset(vk_shadow_pool_completed_required_pages, 0,
               sizeof(vk_shadow_pool_completed_required_pages));
        memset(vk_shadow_pool_shrink_target_capacity, 0,
               sizeof(vk_shadow_pool_shrink_target_capacity));
        memset(vk_shadow_pool_shrink_stable_frames, 0,
               sizeof(vk_shadow_pool_shrink_stable_frames));
    }
}

void VK_Shadow_SetRefdef(const refdef_t *fd)
{
    vk_shadow.current_fd = fd;
    if (fd && !(fd->rdflags & RDF_NOWORLDMODEL)) {
        vk_shadow.world_rendered_this_frame = true;
    }
}

void VK_Shadow_BeginSwapchainFrame(void)
{
    if (!vk_shadow.initialized) {
        return;
    }
    vk_shadow.swapchain_frame_id++;
    vk_shadow.frame_counter++;
    VK_Shadow_ReapRetiredResources(false);
    vk_shadow.world_rendered_this_frame = false;
}

bool VK_Shadow_WorldRenderedThisFrame(void)
{
    return vk_shadow.initialized && vk_shadow.world_rendered_this_frame;
}

void VK_Shadow_UpdateDlights(const refdef_t *fd)
{
    vk_shadow.uniform.dlight_count[0] = 0.0f;
    vk_shadow.dlights_ssbo_count = 0;
    vk_shadow.cluster_active = false;
    memset(&vk_shadow.uniform.cluster, 0, sizeof(vk_shadow.uniform.cluster));
    if (fd) {
        VectorCopy(fd->vieworg, vk_shadow.uniform.view_origin);
        vk_shadow.uniform.view_origin[3] = 1.0f;
    }
    VK_Shadow_UpdateFog(fd);
    VK_PostProcess_FillRetro3D(fd,
                               &vk_shadow.uniform.glowmap_tuning[1],
                               &vk_shadow.uniform.glowmap_tuning[2],
                               &vk_shadow.uniform.glowmap_tuning[3]);

    if (!fd) {
        vk_shadow.uniform_dirty = true;
        return;
    }

    static cvar_t *s_gl_dynamic_var = NULL;
    if (!s_gl_dynamic_var) {
        s_gl_dynamic_var = Cvar_FindVar("gl_dynamic");
    }
    if (s_gl_dynamic_var && !s_gl_dynamic_var->integer) {
        vk_shadow.uniform_dirty = true;
        return;
    }

    const bool want_cluster_ssbo = vk_shadow.ctx &&
        vk_shadow.ctx->hw_caps.effective_tier >= R_TIER_MODERN &&
        vk_shadow.ctx->compute_supported &&
        vk_clustered_lights && vk_clustered_lights->integer != 0;
    const bool has_any_dlights =
        (fd->dlights && fd->num_dlights > 0) ||
        (vk_dlight_stress && !(fd->rdflags & RDF_NOWORLDMODEL) &&
         vk_dlight_stress->integer > 0);
    if (want_cluster_ssbo && has_any_dlights &&
        !vk_shadow.cluster_pipeline && !vk_shadow.cluster_pipeline_attempted) {
        vk_shadow.cluster_pipeline_attempted = true;
        VK_Shadow_CreateClusterPipeline();
    }
    const bool tier_ssbo_lights = want_cluster_ssbo && vk_shadow.cluster_pipeline;
    const int max_lights = tier_ssbo_lights
        ? (int)min(vk_shadow.ctx->hw_caps.max_lights
                       ? vk_shadow.ctx->hw_caps.max_lights
                       : R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO,
                   R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO)
        : MAX_DLIGHTS;

    const int orig_count = (fd->dlights && fd->num_dlights > 0)
        ? min(fd->num_dlights, max_lights) : 0;
    const int stress_target = (vk_dlight_stress &&
                               !(fd->rdflags & RDF_NOWORLDMODEL))
        ? Q_clip(vk_dlight_stress->integer, 0, max_lights) : 0;
    if (orig_count <= 0 && stress_target <= 0) {
        vk_shadow.uniform_dirty = true;
        return;
    }

    int local_weapon_owner = 0;
    if (fd->entities && fd->num_entities > 0) {
        for (int e = 0; e < fd->num_entities; e++) {
            const entity_t *ent = &fd->entities[e];
            if ((ent->flags & RF_WEAPONMODEL) && ent->owner_entity > 0) {
                local_weapon_owner = ent->owner_entity;
                break;
            }
        }
    }

    static dlight_t dlight_buf[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
    const dlight_t *dlights_src = fd->dlights;
    int count = orig_count;
    if (stress_target > orig_count) {
        count = R_BuildStressDlights(fd, stress_target, dlight_buf, max_lights);
        dlights_src = dlight_buf;
    }
    if (!dlights_src || count <= 0) {
        vk_shadow.uniform_dirty = true;
        return;
    }

    r_light_cookies_params_t rcp;
    R_LightCookies_GetParams(&rcp);

    for (int i = 0; i < count; i++) {
        const dlight_t *dl = &dlights_src[i];
        vk_shadow_uniform_dlight_t *out = &vk_shadow.dlights_ssbo_cpu[i];
        memset(out, 0, sizeof(*out));

        Vector4Set(out->position_radius,
                   dl->origin[0], dl->origin[1], dl->origin[2], dl->radius);
        Vector4Set(out->color_intensity,
                   dl->color[0], dl->color[1], dl->color[2], dl->intensity);
        float cone_cos = dl->conecos;
        if (dl->light_type == DLIGHT_SPOT && fabsf(cone_cos) < 1e-4f) {
            cone_cos = 1e-4f;
        }
        Vector4Set(out->cone,
                   dl->cone[0], dl->cone[1], dl->cone[2],
                   dl->light_type == DLIGHT_SPOT ? cone_cos : 0.0f);
        VK_Shadow_FillDlightPages(i < orig_count ? i : -1, out);
        bool owner_weapon_spot =
            local_weapon_owner > 0 && dl->light_type == DLIGHT_SPOT &&
            dl->shadow_owner_entity == local_weapon_owner;
        {
            int cidx = R_LightCookies_AssignDefaultCookie(dl, rcp.cookies_enabled, rcp.ies_enabled);
            out->shadow_pages1[3] =
                R_LightCookies_PackPages1W(owner_weapon_spot, cidx, dl->cookie_rotation);
        }
        if (i < MAX_DLIGHTS) {
            vk_shadow.uniform.dlights[i] = *out;
        }
    }
    vk_shadow.dlights_ssbo_count = count;
    vk_shadow.uniform.dlight_count[0] = (float)count;

    const bool can_cluster = tier_ssbo_lights &&
        !(fd->rdflags & RDF_NOWORLDMODEL) &&
        vk_shadow.ctx->scene_extent.width > 0 &&
        vk_shadow.ctx->scene_extent.height > 0;
    if (can_cluster) {
        float znear = VK_GetZNear();
        float zfar = 8192.0f;
        const bsp_t *bsp = VK_World_GetBsp();
        if (bsp && bsp->numnodes > 0) {
            vec3_t extents;
            VectorSubtract(bsp->nodes[0].maxs, bsp->nodes[0].mins, extents);
            zfar = max(VectorLength(extents) * 2.0f, 4096.0f);
        }
        R_BuildLightClusterUniform(
            fd, znear, zfar, 0.0f, 0.0f,
            (float)vk_shadow.ctx->scene_extent.width,
            (float)vk_shadow.ctx->scene_extent.height,
            1.0f, true, true, &vk_shadow.uniform.cluster);
        vk_shadow.cluster_active = true;
    }

    vk_shadow.uniform_dirty = true;
}

static void VK_Shadow_RunTestHooks(void)
{
    if (!vk_shadow_test_sun_resolution_drop_after_frames ||
        vk_shadow_test_sun_resolution_drop_after_frames->integer <= 0 ||
        !vk_shadow.policy.sun_enabled) {
        return;
    }

    const uint32_t after_frames = (uint32_t)max(
        vk_shadow_test_sun_resolution_drop_after_frames->integer, 1);
    if (vk_shadow.test_sun_resolution_drop_frames < UINT32_MAX) {
        vk_shadow.test_sun_resolution_drop_frames++;
    }
    if (vk_shadow.test_sun_resolution_drop_frames < after_frames) {
        return;
    }

    Com_Printf("Vulkan shadow: test-injected sun resolution drop to 64 after %u frames\n",
               after_frames);
    Cvar_Set("r_shadow_sun_resolution", "64");
    Cvar_SetByVar(vk_shadow_test_sun_resolution_drop_after_frames, "0",
                  FROM_CODE);
}

void VK_Shadow_BeginFrame(void *userdata,
                          const shadow_frontend_policy_t *policy,
                          uint32_t required_page_count)
{
    (void)userdata;
    if (vk_shadow.swapchain_frame_id == 0) {
        vk_shadow.frame_counter++;
        VK_Shadow_ReapRetiredResources(false);
    }
    VK_Shadow_SyncCurrentFrameDescriptorSet();
    vk_shadow.frame_active = policy && policy->enabled;
    memset(vk_shadow.pool_reallocated_this_frame, 0,
           sizeof(vk_shadow.pool_reallocated_this_frame));
    vk_shadow.sun_cascade_mask = 0;
    vk_shadow.policy = policy ? *policy : (shadow_frontend_policy_t){0};
    VK_Shadow_RunTestHooks();
    (void)required_page_count;

    for (uint32_t pool_index = 0;
         pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
        if (!VK_Shadow_SelectResolutionPool(pool_index) ||
            !VK_Shadow_RequestCapacityShrink(
                pool_index,
                vk_shadow_pool_completed_required_pages[pool_index])) {
            continue;
        }
        const uint32_t previous_capacity = vk_shadow.page_capacity;
        const uint32_t target_capacity =
            vk_shadow_pool_shrink_target_capacity[pool_index];
        if (vk_shadow_pool_completed_required_pages[pool_index] == 0) {
            if (pool_index == 0 && vk_shadow.resources_ok) {
                bool reallocated = false;
                if (VK_Shadow_EnsureResources(
                        VK_Shadow_ResolutionForPool(pool_index),
                        vk_shadow.storage_family, 1, true,
                        &reallocated)) {
                    if (reallocated) {
                        VK_Shadow_InvalidatePoolMappings(pool_index, 1);
                        vk_shadow.last_shrink_from_capacity = previous_capacity;
                        vk_shadow.last_shrink_to_capacity = 1;
                        if (vk_shadow.shrink_count < UINT32_MAX) {
                            vk_shadow.shrink_count++;
                        }
                    }
                    vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
                    vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
                }
                continue;
            }
            VK_Shadow_RetireActiveResources();
            VK_Shadow_InvalidatePoolMappings(pool_index, 0);
            VK_Shadow_MarkDescriptorsDirty();
            vk_shadow.last_shrink_from_capacity = previous_capacity;
            vk_shadow.last_shrink_to_capacity = 0;
            if (vk_shadow.shrink_count < UINT32_MAX) {
                vk_shadow.shrink_count++;
            }
            vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
            continue;
        }
        bool reallocated = false;
        if (VK_Shadow_EnsureResources(VK_Shadow_ResolutionForPool(pool_index),
                                      vk_shadow.storage_family,
                                      target_capacity, true,
                                      &reallocated) && reallocated) {
            VK_Shadow_InvalidatePoolMappings(pool_index, target_capacity);
            vk_shadow.last_shrink_from_capacity = previous_capacity;
            vk_shadow.last_shrink_to_capacity = target_capacity;
            if (vk_shadow.shrink_count < UINT32_MAX) {
                vk_shadow.shrink_count++;
            }
            vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
            vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
        }
    }
    memset(vk_shadow_pool_frame_required_pages, 0,
           sizeof(vk_shadow_pool_frame_required_pages));
    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    if (frame) {
        frame->vertex_upload_bytes = 0;
        frame->vertex_upload_recorded = false;
    }
    vk_shadow.vertex_count = 0;
    vk_shadow.world_index_count = 0;
    vk_shadow.gpu_instance_count = 0;
    vk_shadow.md5_joint_count = 0;
    vk_shadow.caster_gpu_cache_stamp++;
    if (vk_shadow.caster_gpu_cache_stamp == 0 && vk_shadow.caster_gpu_cache) {
        memset(vk_shadow.caster_gpu_cache, 0,
               (size_t)vk_shadow.caster_gpu_cache_capacity *
                   sizeof(*vk_shadow.caster_gpu_cache));
        vk_shadow.caster_gpu_cache_stamp = 1;
    }
    vk_shadow.draw_count = 0;
    vk_shadow.job_count = 0;
    vk_shadow.max_active_page = -1;
    vk_shadow.sun_active = false;
    vk_shadow.far_cascade_active = false;
    vk_shadow.active_light_sphere_count = 0;
    vk_shadow.world_faces_considered = 0;
    vk_shadow.world_faces_submitted = 0;
    memset(&vk_shadow.uniform, 0, sizeof(vk_shadow.uniform));
    memcpy(vk_shadow.uniform.r10_pbr, vk_shadow.saved_r10_pbr, sizeof(vk_shadow.uniform.r10_pbr));
    memcpy(vk_shadow.uniform.r10_pbr2, vk_shadow.saved_r10_pbr2, sizeof(vk_shadow.uniform.r10_pbr2));
    memcpy(vk_shadow.uniform.r16_pbr_ext, vk_shadow.saved_r16_pbr_ext, sizeof(vk_shadow.uniform.r16_pbr_ext));
    memcpy(vk_shadow.uniform.r18_shadow_fx, vk_shadow.saved_r18_shadow_fx, sizeof(vk_shadow.uniform.r18_shadow_fx));
    memcpy(vk_shadow.uniform.r15_cookies, vk_shadow.saved_r15_cookies, sizeof(vk_shadow.uniform.r15_cookies));
    memcpy(vk_shadow.uniform.r14_ssr, vk_shadow.saved_r14_ssr, sizeof(vk_shadow.uniform.r14_ssr));
    memcpy(vk_shadow.uniform.player_vis_rim_color, vk_shadow.saved_player_vis_rim_color, sizeof(vk_shadow.uniform.player_vis_rim_color));
    memcpy(vk_shadow.uniform.player_vis_rim_params, vk_shadow.saved_player_vis_rim_params, sizeof(vk_shadow.uniform.player_vis_rim_params));
    if (vk_shadow.has_saved_liquid) {
        memcpy(vk_shadow.uniform.liquid_wave, vk_shadow.saved_liquid.wave, sizeof(vk_shadow.uniform.liquid_wave));
        memcpy(vk_shadow.uniform.liquid_optics, vk_shadow.saved_liquid.optics, sizeof(vk_shadow.uniform.liquid_optics));
        memcpy(vk_shadow.uniform.liquid_surface, vk_shadow.saved_liquid.surface, sizeof(vk_shadow.uniform.liquid_surface));
        memcpy(vk_shadow.uniform.liquid_bounds, vk_shadow.saved_liquid.bounds, sizeof(vk_shadow.uniform.liquid_bounds));
        memcpy(vk_shadow.uniform.liquid_flags, vk_shadow.saved_liquid.flags, sizeof(vk_shadow.uniform.liquid_flags));
        memcpy(vk_shadow.uniform.liquid_view_right, vk_shadow.saved_liquid.view_right, sizeof(vk_shadow.uniform.liquid_view_right));
        memcpy(vk_shadow.uniform.liquid_view_up, vk_shadow.saved_liquid.view_up, sizeof(vk_shadow.uniform.liquid_view_up));
    }
    memset(vk_shadow.pages_all, 0, sizeof(vk_shadow.pages_all));
    vk_shadow.uniform.global[1] = VK_SHADOW_DEFAULT_STRENGTH;
    vk_shadow.uniform.sun[0] = -1.0f;
    vk_shadow.uniform.dlight_count[1] = 1.0f;
    vk_shadow.uniform.dlight_count[3] = 1.0f;
    const bool init_evsm = vk_shadow.policy.filter_family == SHADOW_FILTER_EVSM;
    const bool init_fp32 = VK_Shadow_FormatIsFp32(
        init_evsm ? vk_shadow_preferred_evsm_format
                  : vk_shadow_preferred_vsm_format);
    vk_shadow.uniform.moment_tuning[0] = init_fp32
        ? VK_SHADOW_MOMENT_MIN_VARIANCE_FP32
        : VK_SHADOW_MOMENT_MIN_VARIANCE_FP16;
    vk_shadow.uniform.moment_tuning[1] = VK_Shadow_EvsmExponent();
    vk_shadow.uniform.moment_tuning[2] = 1.0f;
    vk_shadow.uniform.moment_tuning[3] = VK_World_Fullbright() ? 1.0f : 0.0f;
    vk_shadow.uniform.glowmap_tuning[0] = 1.0f;
    for (int i = 0; i < R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO; i++) {
        for (int j = 0; j < SHADOW_FRONTEND_POINT_FACES; j++) {
            vk_shadow.lights[i].pages[j] = -1;
        }
        vk_shadow.lights[i].page_count = 0;
        vk_shadow.lights[i].view_type = SHADOW_VIEW_POINT_FACE;
    }
}

void VK_Shadow_PreparePools(void *userdata, const shadow_view_desc_t *views,
                            int view_count)
{
    (void)userdata;
    if (!vk_shadow.frame_active || !views || view_count <= 0) {
        return;
    }

    uint32_t needed_pages[VK_SHADOW_RESOLUTION_POOL_COUNT] = { 0 };
    uint32_t existing_used[VK_SHADOW_RESOLUTION_POOL_COUNT] = { 0 };
    uint32_t new_views[VK_SHADOW_RESOLUTION_POOL_COUNT] = { 0 };
    int pool_res[VK_SHADOW_RESOLUTION_POOL_COUNT] = { 0 };
    shadow_storage_family_t pool_storage[VK_SHADOW_RESOLUTION_POOL_COUNT];
    for (uint32_t p = 0; p < VK_SHADOW_RESOLUTION_POOL_COUNT; ++p) {
        pool_storage[p] = SHADOW_STORAGE_DEPTH_COMPARE;
    }

    bool replaced_slot[VK_SHADOW_MAX_PAGES] = { false };
    for (int i = 0; i < view_count; ++i) {
        const shadow_view_desc_t *v = &views[i];
        if (!VK_Shadow_ValidView(v)) {
            continue;
        }
        const uint32_t pidx = VK_Shadow_ResolutionPoolIndex(v->resolution);
        const vk_shadow_page_mapping_t *m = &vk_shadow_page_mappings[v->page.index];
        if (!m->valid || m->generation != v->page.generation || m->pool_index != pidx) {
            replaced_slot[v->page.index] = true;
            new_views[pidx]++;
        } else if (m->pool_layer + 1u > needed_pages[pidx]) {
            needed_pages[pidx] = m->pool_layer + 1u;
        }
        pool_res[pidx] = v->resolution;
        pool_storage[pidx] = v->storage_family;
    }

    for (uint32_t i = 0; i < VK_SHADOW_MAX_PAGES; ++i) {
        if (replaced_slot[i]) {
            continue;
        }
        const vk_shadow_page_mapping_t *m = &vk_shadow_page_mappings[i];
        if (m->valid && m->pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT) {
            existing_used[m->pool_index]++;
            if (m->pool_layer + 1u > needed_pages[m->pool_index]) {
                needed_pages[m->pool_index] = m->pool_layer + 1u;
            }
            if (m->dyn_layer_plus1 > 0 && m->dyn_layer_plus1 > needed_pages[m->pool_index]) {
                needed_pages[m->pool_index] = m->dyn_layer_plus1;
            }
        }
    }

    for (uint32_t p = 0; p < VK_SHADOW_RESOLUTION_POOL_COUNT; ++p) {
        if (pool_res[p] <= 0) {
            continue;
        }
        uint32_t est = existing_used[p] + new_views[p];
        if (est > needed_pages[p]) {
            needed_pages[p] = est;
        }
        if (needed_pages[p] > VK_SHADOW_MAX_PAGES) {
            needed_pages[p] = VK_SHADOW_MAX_PAGES;
        }
        if (needed_pages[p] == 0) {
            continue;
        }
        if (!VK_Shadow_SelectResolutionPool(p)) {
            continue;
        }
        bool allocated = false;
        if (VK_Shadow_EnsureResources(pool_res[p], pool_storage[p],
                                      needed_pages[p], false, &allocated) &&
            allocated) {
            VK_Shadow_ResetPoolMappingVersions(p);
            vk_shadow_pool_shrink_target_capacity[p] = 0;
            vk_shadow_pool_shrink_stable_frames[p] = 0;
        }
    }
}

bool VK_Shadow_EnsurePage(void *userdata, const shadow_view_desc_t *view)
{
    (void)userdata;
    if (!vk_shadow.frame_active || !VK_Shadow_ValidView(view)) {
        return false;
    }
    bool allocated = false;
    const uint32_t pool_index =
        VK_Shadow_ResolutionPoolIndex(view->resolution);
    uint32_t pool_layer;
    bool mapping_allocated = false;
    if (!VK_Shadow_EnsurePageMapping(view, pool_index, &pool_layer,
                                     &mapping_allocated)) {
        return false;
    }
    if (!VK_Shadow_SelectResolutionPool(pool_index)) {
        return false;
    }
    uint32_t requested_pages = pool_layer + 1;
    if (!VK_Shadow_EnsureResources(view->resolution, view->storage_family,
                                   requested_pages, false, &allocated)) {
        return false;
    }
    if (allocated) {
        VK_Shadow_ResetPoolMappingVersions(pool_index);
        vk_shadow_pool_shrink_target_capacity[pool_index] = 0;
        vk_shadow_pool_shrink_stable_frames[pool_index] = 0;
    }
    vk_shadow_pool_frame_required_pages[pool_index] = max(
        vk_shadow_pool_frame_required_pages[pool_index], requested_pages);
    VK_Shadow_RegisterView(view);

    const vk_shadow_page_mapping_t *mapping =
        &vk_shadow_page_mappings[view->page.index];
    const uint32_t slot = VK_Shadow_CurrentSlot();
    const bool slot_uninitialized = mapping->valid &&
        mapping->slot_version[slot] == 0;
    const bool slot_behind = mapping->valid &&
        (mapping->latest_version == 0 ||
         mapping->slot_version[slot] != mapping->latest_version);
    const bool need_sync = slot_uninitialized ||
        ((view->dirty_reasons == SHADOW_DIRTY_NONE) && slot_behind);
    return mapping_allocated || allocated || need_sync ||
           vk_shadow.pool_reallocated_this_frame[pool_index];
}

static uint32_t VK_Shadow_DrawKindSortKey(vk_shadow_draw_kind_t kind)
{
    switch (kind) {
    case VK_SHADOW_DRAW_WORLD_OPAQUE:  return 0u;
    case VK_SHADOW_DRAW_BMODEL_OPAQUE: return 1u;
    case VK_SHADOW_DRAW_MD2:           return 2u;
    case VK_SHADOW_DRAW_MD5:           return 3u;
    case VK_SHADOW_DRAW_CPU_OPAQUE:    return 4u;
    case VK_SHADOW_DRAW_WORLD_ALPHA:   return 5u;
    case VK_SHADOW_DRAW_BMODEL_ALPHA:  return 6u;
    case VK_SHADOW_DRAW_CPU_ALPHA:     return 7u;
    default:                           return 8u;
    }
}

static int VK_Shadow_CompareDraws(const void *lhs, const void *rhs)
{
    const vk_shadow_draw_t *a = lhs;
    const vk_shadow_draw_t *b = rhs;
    uint32_t ka = VK_Shadow_DrawKindSortKey(a->kind);
    uint32_t kb = VK_Shadow_DrawKindSortKey(b->kind);
    if (ka != kb) {
        return ka < kb ? -1 : 1;
    }
    if (a->two_sided != b->two_sided) {
        return a->two_sided ? 1 : -1;
    }
    uint64_t da = VK_HandleU64(a->descriptor_set);
    uint64_t db = VK_HandleU64(b->descriptor_set);
    if (da != db) {
        return da < db ? -1 : 1;
    }
    uint64_t va = VK_HandleU64(a->vertex_buffer);
    uint64_t vb = VK_HandleU64(b->vertex_buffer);
    if (va != vb) {
        return va < vb ? -1 : 1;
    }
    uint64_t ia = VK_HandleU64(a->index_buffer);
    uint64_t ib = VK_HandleU64(b->index_buffer);
    if (ia != ib) {
        return ia < ib ? -1 : 1;
    }
    if (a->new_frame_offset != b->new_frame_offset) {
        return a->new_frame_offset < b->new_frame_offset ? -1 : 1;
    }
    if (a->old_frame_offset != b->old_frame_offset) {
        return a->old_frame_offset < b->old_frame_offset ? -1 : 1;
    }
    if (a->instance_index != b->instance_index) {
        return a->instance_index < b->instance_index ? -1 : 1;
    }
    if (a->first != b->first) {
        return a->first < b->first ? -1 : 1;
    }
    return 0;
}

static bool VK_Shadow_DrawKindCanCoalesce(vk_shadow_draw_kind_t kind)
{
    switch (kind) {
    case VK_SHADOW_DRAW_CPU_OPAQUE:
    case VK_SHADOW_DRAW_CPU_ALPHA:
    case VK_SHADOW_DRAW_WORLD_OPAQUE:
    case VK_SHADOW_DRAW_WORLD_ALPHA:
    case VK_SHADOW_DRAW_BMODEL_OPAQUE:
    case VK_SHADOW_DRAW_BMODEL_ALPHA:
        return true;
    default:
        return false;
    }
}

static void VK_Shadow_CoalesceDrawRange(uint32_t first_draw,
                                        uint32_t *draw_count)
{
    if (!draw_count || *draw_count <= 1u ||
        first_draw >= vk_shadow.draw_count ||
        *draw_count > vk_shadow.draw_count - first_draw) {
        return;
    }

    const uint32_t old_count = *draw_count;
    const bool at_tail = (first_draw + old_count == vk_shadow.draw_count);
    vk_shadow_draw_t *base = vk_shadow.draws + first_draw;
    uint32_t write = 0u;
    for (uint32_t i = 1u; i < old_count; i++) {
        vk_shadow_draw_t *prev = &base[write];
        const vk_shadow_draw_t *cur = &base[i];
        if (VK_Shadow_DrawKindCanCoalesce(prev->kind) &&
            prev->kind == cur->kind &&
            prev->two_sided == cur->two_sided &&
            prev->descriptor_set == cur->descriptor_set &&
            prev->vertex_buffer == cur->vertex_buffer &&
            prev->index_buffer == cur->index_buffer &&
            prev->instance_index == cur->instance_index &&
            prev->count <= UINT32_MAX - prev->first &&
            prev->first + prev->count == cur->first &&
            prev->count <= UINT32_MAX - cur->count) {
            prev->count += cur->count;
            continue;
        }
        write++;
        if (write != i) {
            base[write] = *cur;
        }
    }

    const uint32_t new_count = write + 1u;
    *draw_count = new_count;
    if (at_tail) {
        vk_shadow.draw_count = first_draw + new_count;
    }
}

static void VK_Shadow_SortDrawRange(uint32_t first_draw, uint32_t draw_count)
{
    if (draw_count <= 1u || first_draw >= vk_shadow.draw_count ||
        draw_count > vk_shadow.draw_count - first_draw) {
        return;
    }
    vk_shadow_draw_t *base = vk_shadow.draws + first_draw;
    if (draw_count <= 32u) {
        for (uint32_t i = 1u; i < draw_count; i++) {
            vk_shadow_draw_t key = base[i];
            uint32_t j = i;
            while (j > 0u && VK_Shadow_CompareDraws(&key, &base[j - 1u]) < 0) {
                base[j] = base[j - 1u];
                j--;
            }
            base[j] = key;
        }
        return;
    }
    qsort(base, draw_count, sizeof(*base), VK_Shadow_CompareDraws);
}

bool VK_Shadow_RenderView(void *userdata, const shadow_view_desc_t *view,
                          const shadow_caster_t *casters,
                          const int *caster_indices, int caster_count)
{
    (void)userdata;
    if (!vk_shadow.frame_active || !VK_Shadow_ValidView(view) ||
        caster_count < 0 ||
        vk_shadow.job_count >= VK_SHADOW_MAX_PAGES) {
        return false;
    }

    const uint32_t pool_index =
        VK_Shadow_ResolutionPoolIndex(view->resolution);
    uint32_t pool_layer;
    if (!VK_Shadow_EnsurePageMapping(view, pool_index, &pool_layer, NULL)) {
        return false;
    }
    if (!VK_Shadow_SelectResolutionPool(pool_index) ||
        !vk_shadow.resources_ok || pool_layer >= vk_shadow.page_capacity) {
        return false;
    }

    const uint32_t slot = VK_Shadow_CurrentSlot();
    vk_shadow_pool_slot_t *s = &vk_shadow.slots[slot];
    vk_shadow_page_mapping_t *mapping =
        &vk_shadow_page_mappings[view->page.index];

    const bool sync_only = (view->dirty_reasons == SHADOW_DIRTY_NONE) &&
        mapping->latest_version > 0;
    const bool slot_first_init = (mapping->slot_version[slot] == 0) &&
        (mapping->latest_static_version > 0);
    const bool static_slot_current =
        mapping->latest_static_version > 0 &&
        mapping->slot_static_version[slot] == mapping->latest_static_version;
    const bool has_static_cache = vk_shadow.has_static_cache &&
        s->static_image != VK_NULL_HANDLE &&
        (view->storage_family != SHADOW_STORAGE_MOMENT ||
         s->static_moment_image != VK_NULL_HANDLE);
    const int split = Q_clip(view->static_caster_count, 0, caster_count);
    const bool has_dyn_casters = (split < caster_count);
    const bool want_dual_cube = view->dual_cube_split &&
        view->storage_family == SHADOW_STORAGE_DEPTH_COMPARE;
    uint32_t dual_dyn_p1 = 0;
    bool use_dual_cube = false;
    if (want_dual_cube) {
        if (!has_dyn_casters) {
            use_dual_cube = true;
            mapping->dyn_layer_plus1 = 0;
        } else {
            dual_dyn_p1 = VK_Shadow_AcquireDualDynLayerPlus1(pool_index, mapping);
            if (dual_dyn_p1 > 0) {
                use_dual_cube = true;
            }
        }
    } else {
        mapping->dyn_layer_plus1 = 0;
    }

    bool can_reuse_static = false;
    if (use_dual_cube && s->dual_static_valid[pool_layer] &&
        !vk_shadow.pool_reallocated_this_frame[pool_index]) {
        if (sync_only) {
            can_reuse_static = static_slot_current;
        } else {
            can_reuse_static = view->dynamic_only && static_slot_current;
        }
    } else if (!use_dual_cube && has_static_cache && s->static_layer_valid[pool_layer] &&
        !vk_shadow.pool_reallocated_this_frame[pool_index]) {
        if (sync_only) {
            can_reuse_static = static_slot_current;
        } else {
            can_reuse_static = view->dynamic_only && static_slot_current;
        }
    }

    const uint32_t saved_vertex_count = vk_shadow.vertex_count;
    const uint32_t saved_world_index_count = vk_shadow.world_index_count;
    const uint32_t saved_draw_count = vk_shadow.draw_count;

    vk_shadow_job_t *job = &vk_shadow.jobs[vk_shadow.job_count];
    memset(job, 0, sizeof(*job));
    job->page = view->page.index;
    job->pool_index = pool_index;
    job->pool_layer = pool_layer;
    job->first_vertex = saved_vertex_count;
    job->static_first_draw = saved_draw_count;
    job->slope_bias = VK_Shadow_ViewSlopeBias(view);
    job->bias_scale = VK_Shadow_ViewConstantBias(view);
    job->storage_family = view->storage_family;
    job->dual_cube_split = use_dual_cube;
    job->dyn_layer_plus1 = use_dual_cube ? dual_dyn_p1 : 0u;
    job->load_static = can_reuse_static;
    job->save_static = !use_dual_cube && !can_reuse_static && has_static_cache &&
                       !view->skip_static_save;
    VK_Shadow_BuildPush(view, job->push.view_proj);
    job->push.filter = (float)view->filter_family;
    job->push.evsm_exponent = VK_Shadow_EvsmExponent();
    VK_Shadow_ViewLinearDepthParams(view, &job->push.depth_near,
                                    &job->push.depth_inv_range);
    {
        r_rend18_params_t r18p;
        R_BlueNoise_GetParams(&r18p);
        job->push.cutout_density = r18p.cutout_density;
    }

    const bool use_gpu_casters = VK_Shadow_UseGpuCasters();
    const VkBuffer world_vbuf = use_gpu_casters
        ? VK_World_GetStaticVertexBuffer(NULL) : VK_NULL_HANDLE;
    const bool use_gpu_world = world_vbuf != VK_NULL_HANDLE;
    const bool allow_cull = VK_Shadow_ViewAllowBackfaceCull(view);
    const bsp_t *world_bsp = VK_World_GetBsp();

    if (!can_reuse_static) {
        shadow_view_cull_t view_cull;
        ShadowFrontend_InitViewCull(view, &view_cull);

        const uint32_t world_first_idx = vk_shadow.world_index_count;
        const uint32_t world_first_vtx = vk_shadow.vertex_count;
        if (!VK_Shadow_AddWorldOpaqueDepth(view, &view_cull, use_gpu_world,
                                           allow_cull)) {
            goto fail;
        }
        if (vk_shadow.world_index_count > world_first_idx) {
            vk_shadow_draw_t draw = {
                .kind = VK_SHADOW_DRAW_WORLD_OPAQUE,
                .first = world_first_idx,
                .count = vk_shadow.world_index_count - world_first_idx,
                .vertex_buffer = world_vbuf,
                .two_sided = !allow_cull,
            };
            if (!VK_Shadow_AppendDraw(&job->static_draw_count, &draw)) {
                goto fail;
            }
        }
        if (vk_shadow.vertex_count > world_first_vtx) {
            vk_shadow_draw_t draw = {
                .kind = VK_SHADOW_DRAW_CPU_OPAQUE,
                .first = world_first_vtx,
                .count = vk_shadow.vertex_count - world_first_vtx,
                .two_sided = !allow_cull,
            };
            if (!VK_Shadow_AppendDraw(&job->static_draw_count, &draw)) {
                goto fail;
            }
        }
        if (!VK_Shadow_AddWorldAlphaDepth(&job->static_draw_count,
                                          use_gpu_world)) {
            goto fail;
        }
        if (!VK_Shadow_EmitCasterRange(view, casters, caster_indices, 0, split,
                                       world_bsp, use_gpu_casters, allow_cull,
                                       &job->static_draw_count)) {
            goto fail;
        }
        VK_Shadow_SortDrawRange(job->static_first_draw, job->static_draw_count);
        VK_Shadow_CoalesceDrawRange(job->static_first_draw,
                                    &job->static_draw_count);
    }

    job->dynamic_first_draw = vk_shadow.draw_count;
    if (!VK_Shadow_EmitCasterRange(view, casters, caster_indices, split,
                                   caster_count, world_bsp, use_gpu_casters,
                                   allow_cull, &job->dynamic_draw_count)) {
        goto fail;
    }
    VK_Shadow_SortDrawRange(job->dynamic_first_draw, job->dynamic_draw_count);
    VK_Shadow_CoalesceDrawRange(job->dynamic_first_draw,
                                &job->dynamic_draw_count);

    if (job->dual_cube_split && job->dynamic_draw_count == 0) {
        job->dyn_layer_plus1 = 0;
        mapping->dyn_layer_plus1 = 0;
    }

    const bool preserves_static = job->save_static || job->dual_cube_split;
    if (sync_only) {
        mapping->slot_version[slot] = mapping->latest_version;
        if (!can_reuse_static && !preserves_static) {
            s->static_layer_valid[pool_layer] = false;
            s->dual_static_valid[pool_layer] = false;
            mapping->slot_static_version[slot] = 0;
        } else {
            mapping->slot_static_version[slot] = mapping->latest_static_version;
        }
    } else {
        const bool static_truly_dirty = !view->dynamic_only &&
            (!slot_first_init ||
             (view->dirty_reasons & (SHADOW_DIRTY_LIGHT_PARAMS |
                                     SHADOW_DIRTY_WORLD_BSP |
                                     SHADOW_DIRTY_FILTER_FAMILY |
                                     SHADOW_DIRTY_NEW_PAGE |
                                     SHADOW_DIRTY_EVICTION)) != 0);
        mapping->latest_version++;
        mapping->slot_version[slot] = mapping->latest_version;
        if (!can_reuse_static) {
            if (preserves_static) {
                if (static_truly_dirty || mapping->latest_static_version == 0) {
                    mapping->latest_static_version++;
                }
                mapping->slot_static_version[slot] =
                    mapping->latest_static_version;
            } else {
                s->static_layer_valid[pool_layer] = false;
                s->dual_static_valid[pool_layer] = false;
                mapping->slot_static_version[slot] = 0;
            }
        }
    }

    // Even an empty shadow view (zero geometry in frustum) must execute its
    // render-pass clear so stale depth/moments from an evicted light are wiped
    // and the frontend caches the clean page instead of thrashing every frame.
    vk_shadow.job_count++;
    return true;

fail:
    vk_shadow.vertex_count = saved_vertex_count;
    vk_shadow.world_index_count = saved_world_index_count;
    vk_shadow.draw_count = saved_draw_count;
    memset(job, 0, sizeof(*job));
    return false;
}

void VK_Shadow_InvalidateMd5Descriptors(void)
{
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++) {
        vk_shadow.frame_resources[i].md5_bound_weight_buffer = VK_NULL_HANDLE;
        vk_shadow.frame_resources[i].md5_bound_weight_bytes = 0;
    }
}

static void VK_Shadow_SyncFrameMd5Descriptor(vk_shadow_frame_resources_t *frame)
{
    if (!frame || !frame->md5_descriptor_set || !frame->md5_joint_buffer ||
        !frame->md5_joint_buffer_bytes || !vk_shadow.ctx ||
        !vk_shadow.ctx->device) {
        return;
    }
    VkBuffer weight_buf = VK_NULL_HANDLE;
    size_t weight_bytes = 0;
    if (!VK_Entity_GetGpuMd5WeightBuffer(&weight_buf, &weight_bytes) ||
        !weight_buf || !weight_bytes) {
        return;
    }
    if (frame->md5_bound_weight_buffer == weight_buf &&
        frame->md5_bound_weight_bytes == weight_bytes &&
        frame->md5_bound_joint_buffer == frame->md5_joint_buffer &&
        frame->md5_bound_joint_bytes == frame->md5_joint_buffer_bytes) {
        return;
    }
    VkDescriptorBufferInfo weight_info = {
        .buffer = weight_buf,
        .offset = 0,
        .range = weight_bytes,
    };
    VkDescriptorBufferInfo joint_info = {
        .buffer = frame->md5_joint_buffer,
        .offset = 0,
        .range = frame->md5_joint_buffer_bytes,
    };
    VkWriteDescriptorSet writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->md5_descriptor_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &weight_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->md5_descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &joint_info,
        },
    };
    vkUpdateDescriptorSets(vk_shadow.ctx->device, q_countof(writes), writes,
                           0, NULL);
    frame->md5_bound_weight_buffer = weight_buf;
    frame->md5_bound_weight_bytes = weight_bytes;
    frame->md5_bound_joint_buffer = frame->md5_joint_buffer;
    frame->md5_bound_joint_bytes = frame->md5_joint_buffer_bytes;
}

static void VK_Shadow_AbortQueuedJobs(void)
{
    const uint32_t slot = VK_Shadow_CurrentSlot();
    for (uint32_t i = 0; i < vk_shadow.job_count; i++) {
        uint32_t page = vk_shadow.jobs[i].page;
        if (page < VK_SHADOW_MAX_PAGES && vk_shadow_page_mappings[page].valid) {
            vk_shadow_page_mappings[page].slot_version[slot] = 0;
            vk_shadow_page_mappings[page].slot_static_version[slot] = 0;
        }
    }
    vk_shadow.vertex_count = 0;
    vk_shadow.draw_count = 0;
    vk_shadow.job_count = 0;
}

void VK_Shadow_EndFrame(void *userdata,
                        const shadow_frontend_stats_t *stats)
{
    (void)userdata;
    (void)stats;

    memcpy(vk_shadow_pool_completed_required_pages,
           vk_shadow_pool_frame_required_pages,
           sizeof(vk_shadow_pool_completed_required_pages));
    vk_shadow.current_fd = NULL;

    if (vk_shadow.max_active_page >= 0 &&
        VK_Shadow_AnyResolutionPoolResources()) {
        const int page_lim = min(vk_shadow.max_active_page + 1, VK_SHADOW_MAX_PAGES);
        for (int p = 0; p < page_lim; ++p) {
            const vk_shadow_page_mapping_t *m = &vk_shadow_page_mappings[p];
            if (!m->valid) {
                continue;
            }
            const uint32_t packed = (m->dyn_layer_plus1 > 0 && vk_shadow.policy.dual_cube)
                ? (m->pool_layer + (m->dyn_layer_plus1 << 9))
                : m->pool_layer;
            vk_shadow.pages_all[p].location[0] = (float)packed;
            if (p < VK_SHADOW_MAX_PAGES_UBO) {
                vk_shadow.uniform.pages[p].location[0] = (float)packed;
            }
        }
        vk_shadow.uniform.global[0] = (float)(vk_shadow.max_active_page + 1);
        vk_shadow.uniform.global[1] = VK_SHADOW_DEFAULT_STRENGTH;
        vk_shadow.uniform.global[2] =
            Q_clipf(vk_shadow.policy.softness, 0.25f, 4.0f);
        vk_shadow.uniform.global[3] = (float)vk_shadow.policy.filter_family;
    } else {
        vk_shadow.uniform.global[0] = 0.0f;
        vk_shadow.uniform.global[2] = 0.0f;
        vk_shadow.uniform.global[3] = 0.0f;
        vk_shadow.uniform.sun[0] = -1.0f;
    }
    vk_shadow.sun_active =
        vk_shadow.uniform.global[0] > 0.0f &&
        vk_shadow.uniform.sun[0] >= 0.0f &&
        vk_shadow.uniform.sun[1] > 0.0f;
    vk_shadow.uniform.dlight_count[1] = VK_World_LightmapModulate();
    vk_shadow.uniform.dlight_count[2] = VK_World_LightmapAdd();
    vk_shadow.uniform.dlight_count[3] = VK_World_EntityModulate();
    const bool evsm_active = vk_shadow.policy.filter_family == SHADOW_FILTER_EVSM;
    const VkFormat active_moment_fmt = evsm_active
        ? vk_shadow_preferred_evsm_format
        : vk_shadow_preferred_vsm_format;
    const bool moment_fp32 = VK_Shadow_FormatIsFp32(active_moment_fmt);
    vk_shadow.uniform.moment_tuning[0] = moment_fp32
        ? VK_SHADOW_MOMENT_MIN_VARIANCE_FP32
        : VK_SHADOW_MOMENT_MIN_VARIANCE_FP16;
    vk_shadow.uniform.moment_tuning[1] = VK_Shadow_EvsmExponent();
    vk_shadow.uniform.moment_tuning[2] = VK_World_Intensity();
    vk_shadow.uniform.moment_tuning[3] = VK_World_Fullbright() ? 1.0f : 0.0f;
    vk_shadow.uniform.glowmap_tuning[0] = VK_World_GlowmapIntensity();
    vk_shadow.uniform_dirty = true;

    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    if (!frame) {
        VK_Shadow_AbortQueuedJobs();
        return;
    }

    if (vk_shadow.world_index_count > 0 && vk_shadow.world_indices) {
        size_t bytes = 0;
        if (!VK_Shadow_ArrayBytes(vk_shadow.world_index_count,
                                  sizeof(*vk_shadow.world_indices), &bytes,
                                  "world index upload") ||
            !VK_Shadow_EnsureHostBuffer(&frame->world_index_buffer,
                                        &frame->world_index_memory,
                                        (void **)&frame->world_index_mapped,
                                        &frame->world_index_buffer_bytes, bytes,
                                        VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                        "shadow world indices")) {
            VK_Shadow_AbortQueuedJobs();
            return;
        }
        memcpy(frame->world_index_mapped, vk_shadow.world_indices, bytes);
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_SHADOW, bytes);
    }

    if (vk_shadow.gpu_instance_count > 0 && vk_shadow.gpu_instances) {
        size_t bytes = 0;
        if (!VK_Shadow_ArrayBytes(vk_shadow.gpu_instance_count,
                                  sizeof(*vk_shadow.gpu_instances), &bytes,
                                  "gpu instance upload") ||
            !VK_Shadow_EnsureHostBuffer(&frame->instance_buffer,
                                        &frame->instance_memory,
                                        (void **)&frame->instance_mapped,
                                        &frame->instance_buffer_bytes, bytes,
                                        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                        "shadow gpu instances")) {
            VK_Shadow_AbortQueuedJobs();
            return;
        }
        memcpy(frame->instance_mapped, vk_shadow.gpu_instances, bytes);
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_SHADOW, bytes);
    }

    if (vk_shadow.md5_joint_count > 0 && vk_shadow.md5_joints) {
        size_t bytes = 0;
        if (!VK_Shadow_ArrayBytes(vk_shadow.md5_joint_count,
                                  sizeof(*vk_shadow.md5_joints), &bytes,
                                  "md5 joint upload") ||
            !VK_Shadow_EnsureHostBuffer(&frame->md5_joint_buffer,
                                        &frame->md5_joint_memory,
                                        (void **)&frame->md5_joint_mapped,
                                        &frame->md5_joint_buffer_bytes, bytes,
                                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        "shadow md5 joints")) {
            VK_Shadow_AbortQueuedJobs();
            return;
        }
        memcpy(frame->md5_joint_mapped, vk_shadow.md5_joints, bytes);
        VK_Shadow_SyncFrameMd5Descriptor(frame);
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_SHADOW, bytes);
    } else if (frame->md5_joint_buffer) {
        VK_Shadow_SyncFrameMd5Descriptor(frame);
    }

    if (vk_shadow.vertex_count > 0 && vk_shadow.vertices) {
        size_t bytes = 0;
        if (!VK_Shadow_ArrayBytes((size_t)vk_shadow.vertex_count,
                                  sizeof(*vk_shadow.vertices), &bytes,
                                  "vertex upload") ||
            !VK_Shadow_EnsureVertexBuffer(bytes) ||
            !frame->vertex_staging_mapped) {
            VK_Shadow_AbortQueuedJobs();
            return;
        }
        memcpy(frame->vertex_staging_mapped, vk_shadow.vertices, bytes);
        frame->vertex_upload_bytes = bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_SHADOW, bytes);
    }

    /* PERF-13: report live Vulkan shadow pool VRAM to unified AssetResidency */
    {
        uint64_t sh_vram = 0;
        uint32_t sh_pages = 0;
        for (uint32_t pi = 0; pi < VK_SHADOW_RESOLUTION_POOL_COUNT; ++pi) {
            const bool active = (pi == vk_shadow_active_resolution_pool);
            const bool ok = active ? vk_shadow.resources_ok
                : vk_shadow_resolution_pools[pi].resources_ok;
            const uint32_t cap = active ? vk_shadow.page_capacity
                : vk_shadow_resolution_pools[pi].page_capacity;
            const uint32_t sc = active ? vk_shadow.slot_count
                : vk_shadow_resolution_pools[pi].slot_count;
            if (!ok || cap == 0 || sc == 0) {
                continue;
            }
            const uint64_t res = (uint64_t)VK_Shadow_ResolutionForPool(pi);
            const uint64_t layer_px = res * res;
            const bool has_sc = active ? vk_shadow.has_static_cache
                : vk_shadow_resolution_pools[pi].has_static_cache;
            const shadow_storage_family_t sf = active ? vk_shadow.storage_family
                : vk_shadow_resolution_pools[pi].storage_family;
            uint64_t per_slot = layer_px * 4ULL * (uint64_t)cap * (has_sc ? 2ULL : 1ULL);
            if (sf == SHADOW_STORAGE_MOMENT) {
                per_slot += (layer_px * 8ULL * 4ULL / 3ULL) * (uint64_t)cap *
                    (has_sc ? 2ULL : 1ULL);
            }
            sh_vram += per_slot * (uint64_t)sc;
            sh_pages += cap;
        }
        R_AssetResidency_SetCategory(
            R_ASSET_CAT_SHADOWS, 0, sh_vram, sh_pages,
            stats ? (uint32_t)stats->evictions : 0u,
            (uint64_t)vk_shadow.policy.atlas_budget_texels * 4ULL);
    }
}

static bool VK_Shadow_EnsureFrameRippleResources(uint32_t frame_index, int dim)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device ||
        frame_index >= VK_MAX_FRAMES_IN_FLIGHT || dim <= 0) {
        return false;
    }
    vk_shadow_frame_resources_t *frame = &vk_shadow.frame_resources[frame_index];
    if (frame->ripple_size == dim && frame->ripple_image &&
        frame->ripple_view && frame->ripple_staging_mapped) {
        return true;
    }
    VkDevice device = vk_shadow.ctx->device;
    const bool had_ripple = (frame->ripple_image != VK_NULL_HANDLE ||
                             frame->ripple_view != VK_NULL_HANDLE);
    if (had_ripple) {
        vkDeviceWaitIdle(device);
        VK_Shadow_DestroyFrameRippleResources(frame);
    }

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { (uint32_t)dim, (uint32_t)dim, 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(device, &img_info, NULL, &frame->ripple_image) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(vk_shadow.ctx, frame->ripple_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &frame->ripple_memory, "liquid_ripple_sim")) {
        VK_Shadow_DestroyFrameRippleResources(frame);
        if (had_ripple)
            VK_Shadow_UpdateFrameDescriptorSet(frame_index);
        return false;
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = frame->ripple_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(device, &view_info, NULL, &frame->ripple_view) != VK_SUCCESS) {
        VK_Shadow_DestroyFrameRippleResources(frame);
        if (had_ripple)
            VK_Shadow_UpdateFrameDescriptorSet(frame_index);
        return false;
    }

    const VkDeviceSize byte_size = (VkDeviceSize)dim * (VkDeviceSize)dim * 4u;
    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = byte_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(device, &buf_info, NULL, &frame->ripple_staging_buffer) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->ripple_staging_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->ripple_staging_memory,
                                    &frame->ripple_staging_mapped,
                                    "liquid_ripple_staging") ||
        !frame->ripple_staging_mapped) {
        VK_Shadow_DestroyFrameRippleResources(frame);
        if (had_ripple)
            VK_Shadow_UpdateFrameDescriptorSet(frame_index);
        return false;
    }

    frame->ripple_size = dim;
    frame->ripple_initialized = false;
    frame->ripple_uploaded_gen = 0;
    VK_Shadow_UpdateFrameDescriptorSet(frame_index);
    return true;
}

static void VK_Shadow_RecordRippleUpload(VkCommandBuffer cmd)
{
    if (!cmd || !vk_shadow.initialized || !vk_shadow.ctx ||
        vk_shadow.ctx->current_frame >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }
    if (R_Liquids_Banks()->info[1] < 0.5f)
        return;
    int rip_dim = 0;
    uint32_t rip_gen = 0;
    const byte *rip_rgba = R_Liquids_GetRippleTextureData(&rip_dim, &rip_gen);
    if (!rip_rgba || rip_dim <= 0) {
        return;
    }
    const uint32_t fi = vk_shadow.ctx->current_frame;
    if (!VK_Shadow_EnsureFrameRippleResources(fi, rip_dim)) {
        return;
    }
    vk_shadow_frame_resources_t *frame = &vk_shadow.frame_resources[fi];
    if (frame->ripple_initialized && frame->ripple_uploaded_gen == rip_gen) {
        return;
    }
    const size_t byte_size = (size_t)rip_dim * (size_t)rip_dim * 4u;
    memcpy(frame->ripple_staging_mapped, rip_rgba, byte_size);

    VkImageMemoryBarrier pre = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = frame->ripple_initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = frame->ripple_initialized
            ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->ripple_image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd,
                         frame->ripple_initialized
                             ? (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)
                             : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &pre);

    VkBufferImageCopy region = {
        .bufferOffset = 0,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { (uint32_t)rip_dim, (uint32_t)rip_dim, 1u },
    };
    vkCmdCopyBufferToImage(cmd, frame->ripple_staging_buffer, frame->ripple_image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier post = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->ripple_image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &post);

    frame->ripple_initialized = true;
    frame->ripple_uploaded_gen = rip_gen;
}

static bool VK_Shadow_EnsureFrameHazeResources(uint32_t frame_index, int dim)
{
    if (!vk_shadow.ctx || !vk_shadow.ctx->device ||
        frame_index >= VK_MAX_FRAMES_IN_FLIGHT || dim <= 0) {
        return false;
    }
    vk_shadow_frame_resources_t *frame = &vk_shadow.frame_resources[frame_index];
    if (frame->haze_size == dim && frame->haze_image &&
        frame->haze_view && frame->haze_staging_mapped) {
        return true;
    }
    VkDevice device = vk_shadow.ctx->device;
    if (frame->haze_image) {
        vkDeviceWaitIdle(device);
        VK_Shadow_DestroyFrameHazeResources(frame);
    }

    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { (uint32_t)dim, (uint32_t)dim, 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(device, &img_info, NULL, &frame->haze_image) != VK_SUCCESS ||
        !VK_Alloc_BindImageTracked(vk_shadow.ctx, frame->haze_image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &frame->haze_memory, "liquid_lava_haze")) {
        VK_Shadow_DestroyFrameHazeResources(frame);
        return false;
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = frame->haze_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (vkCreateImageView(device, &view_info, NULL, &frame->haze_view) != VK_SUCCESS) {
        VK_Shadow_DestroyFrameHazeResources(frame);
        return false;
    }

    const VkDeviceSize byte_size = (VkDeviceSize)dim * (VkDeviceSize)dim * 4u;
    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = byte_size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(device, &buf_info, NULL, &frame->haze_staging_buffer) != VK_SUCCESS ||
        !VK_Alloc_BindBufferTracked(vk_shadow.ctx, frame->haze_staging_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->haze_staging_memory,
                                    &frame->haze_staging_mapped,
                                    "liquid_lava_haze_staging") ||
        !frame->haze_staging_mapped) {
        VK_Shadow_DestroyFrameHazeResources(frame);
        return false;
    }

    frame->haze_size = dim;
    frame->haze_initialized = false;
    frame->haze_uploaded_gen = 0;
    return true;
}

VkImageView VK_Shadow_GetLavaHazeView(uint32_t frame_index)
{
    if (vk_shadow.initialized && frame_index < VK_MAX_FRAMES_IN_FLIGHT &&
        vk_shadow.frame_resources[frame_index].haze_view) {
        return vk_shadow.frame_resources[frame_index].haze_view;
    }
    return VK_PBR_GetDummyRippleView();
}

static void VK_Shadow_RecordHazeUpload(VkCommandBuffer cmd)
{
    if (!cmd || !vk_shadow.initialized || !vk_shadow.ctx ||
        vk_shadow.ctx->current_frame >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }
    int haze_dim = 0;
    uint32_t haze_gen = 0;
    const byte *haze_rgba = R_Liquids_GetLavaHeatHazeData(&haze_dim, &haze_gen, NULL, NULL);
    if (!haze_rgba || haze_dim <= 0) {
        return;
    }
    const uint32_t fi = vk_shadow.ctx->current_frame;
    if (!VK_Shadow_EnsureFrameHazeResources(fi, haze_dim)) {
        return;
    }
    vk_shadow_frame_resources_t *frame = &vk_shadow.frame_resources[fi];
    if (frame->haze_initialized && frame->haze_uploaded_gen == haze_gen) {
        return;
    }
    const size_t byte_size = (size_t)haze_dim * (size_t)haze_dim * 4u;
    memcpy(frame->haze_staging_mapped, haze_rgba, byte_size);

    VkImageMemoryBarrier pre = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = frame->haze_initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = frame->haze_initialized
            ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->haze_image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd,
                         frame->haze_initialized
                             ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                             : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &pre);

    VkBufferImageCopy region = {
        .bufferOffset = 0,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { (uint32_t)haze_dim, (uint32_t)haze_dim, 1u },
    };
    vkCmdCopyBufferToImage(cmd, frame->haze_staging_buffer, frame->haze_image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier post = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = frame->haze_image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &post);

    frame->haze_initialized = true;
    frame->haze_uploaded_gen = haze_gen;
}

void VK_Shadow_RecordUploads(VkCommandBuffer cmd)
{
    if (vk_shadow.initialized) {
        int df_mode = 0;
        float df_wall[3] = { 0.55f, 0.58f, 0.62f };
        float df_floor[3] = { 0.35f, 0.37f, 0.40f };
        R_DrawFlat_GetParams(&df_mode, df_wall, df_floor);
        static cvar_t *vk_vl = NULL;
        if (!vk_vl)
            vk_vl = Cvar_FindVar("vk_vertexlight");
        float new_wall[4] = {
            df_wall[0], df_wall[1], df_wall[2],
            (df_mode == 1 || df_mode == 2) ? 1.0f : 0.0f
        };
        float new_floor[4] = {
            df_floor[0], df_floor[1], df_floor[2],
            ((df_mode == 1 || df_mode == 3) ? 1.0f : 0.0f) +
            ((vk_vl && vk_vl->integer) ? 2.0f : 0.0f)
        };
        if (memcmp(vk_shadow.uniform.comp_drawflat_wall, new_wall, sizeof(new_wall)) != 0 ||
            memcmp(vk_shadow.uniform.comp_drawflat_floor, new_floor, sizeof(new_floor)) != 0) {
            memcpy(vk_shadow.uniform.comp_drawflat_wall, new_wall, sizeof(new_wall));
            memcpy(vk_shadow.uniform.comp_drawflat_floor, new_floor, sizeof(new_floor));
            vk_shadow.uniform_dirty = true;
        }
    }
    if (vk_shadow.initialized && vk_shadow.uniform_dirty) {
        VK_Shadow_UploadUniform();
    }
    VK_Shadow_RecordRippleUpload(cmd);
    VK_Shadow_RecordHazeUpload(cmd);
    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    if (!cmd || !vk_shadow.initialized || !frame ||
        !frame->vertex_upload_bytes || !frame->vertex_staging_buffer ||
        !frame->vertex_buffer || frame->vertex_upload_recorded) {
        return;
    }

    const VkBufferCopy copy = { .size = frame->vertex_upload_bytes };
    vkCmdCopyBuffer(cmd, frame->vertex_staging_buffer, frame->vertex_buffer,
                    1, &copy);
    VkBufferMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = frame->vertex_buffer,
        .size = frame->vertex_upload_bytes,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0,
                         0, NULL, 1, &barrier, 0, NULL);
    frame->vertex_upload_recorded = true;
}

const char *VK_Shadow_DescribeMaterialization(void *userdata)
{
    (void)userdata;
    if (!VK_Shadow_AnyResolutionPoolResources()) {
        return "unallocated";
    }

    char pools[160] = { 0 };
    size_t used = 0;
    int max_mips = 0;
    uint32_t max_slots = 0;
    for (uint32_t pool_index = 0;
         pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
        const bool active = pool_index == vk_shadow_active_resolution_pool;
        const bool allocated = active ? vk_shadow.resources_ok
            : vk_shadow_resolution_pools[pool_index].resources_ok;
        const uint32_t capacity = active ? vk_shadow.page_capacity
            : vk_shadow_resolution_pools[pool_index].page_capacity;
        if (allocated && capacity > 0) {
            const int pool_mips = active ? vk_shadow.mip_levels
                : vk_shadow_resolution_pools[pool_index].mip_levels;
            const uint32_t pool_slots = active ? vk_shadow.slot_count
                : vk_shadow_resolution_pools[pool_index].slot_count;
            max_mips = max(max_mips, pool_mips);
            max_slots = max(max_slots, pool_slots);
        }
        int wrote = Q_snprintf(pools + used, sizeof(pools) - used,
                               "%s%d:%u%s", used ? "," : "",
                               VK_Shadow_ResolutionForPool(pool_index),
                               allocated ? capacity : 0,
                               active ? "*" : "");
        if (wrote < 0 || (size_t)wrote >= sizeof(pools) - used) {
            break;
        }
        used += (size_t)wrote;
    }
    return va("resolution-pools=[%s] active=%u pages=%d depth-filter=%s moment-filter=%s moment-fmt=%s mips=%d slots=%u pool-shrinks=%u last-pool-shrink=%u>%u world=%d/%d filter-spec=%d clustered=%d",
              pools, vk_shadow_active_resolution_pool,
              vk_shadow.max_active_page + 1,
              vk_shadow.depth_linear_filtering ? "linear" : "nearest",
              vk_shadow.moment_linear_filtering ? "linear" : "nearest",
              VK_Shadow_MomentFormatName(
                  vk_shadow.policy.filter_family == SHADOW_FILTER_EVSM
                      ? vk_shadow_preferred_evsm_format
                      : vk_shadow_preferred_vsm_format),
              max_mips,
              max_slots,
              vk_shadow.shrink_count,
              vk_shadow.last_shrink_from_capacity,
              vk_shadow.last_shrink_to_capacity,
              vk_shadow.world_faces_submitted,
              vk_shadow.world_faces_considered,
              VK_Shadow_ActiveFilterSpec(),
              vk_shadow.cluster_active ? 1 : 0);
}

static void VK_Shadow_Barrier(VkCommandBuffer cmd, VkImage image,
                              VkImageAspectFlags aspect,
                              uint32_t base_layer, uint32_t layer_count,
                              VkImageLayout old_layout,
                              VkImageLayout new_layout,
                              VkAccessFlags src_access,
                              VkAccessFlags dst_access,
                              VkPipelineStageFlags src_stage,
                              VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = aspect,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = base_layer,
            .layerCount = layer_count,
        },
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static uint32_t VK_Shadow_CollectMomentPages(
    uint32_t pool_index, const vk_shadow_pool_slot_t *slot,
    uint32_t pages[VK_SHADOW_MAX_PAGES])
{
    bool seen[VK_SHADOW_MAX_PAGES] = { false };
    uint32_t page_count = 0;

    for (uint32_t i = 0; i < vk_shadow.job_count; i++) {
        const vk_shadow_job_t *job = &vk_shadow.jobs[i];
        if (job->pool_index != pool_index ||
            job->pool_layer >= vk_shadow.page_capacity ||
            !slot->framebuffers[job->pool_layer]) {
            continue;
        }
        if (job->dual_cube_split) {
            if ((!job->load_static || !slot->dual_static_valid[job->pool_layer]) &&
                !seen[job->pool_layer]) {
                seen[job->pool_layer] = true;
                pages[page_count++] = job->pool_layer;
            }
            if (job->dyn_layer_plus1 > 0 && job->dynamic_draw_count > 0) {
                uint32_t dl = job->dyn_layer_plus1 - 1u;
                if (dl < vk_shadow.page_capacity && slot->framebuffers[dl] && !seen[dl]) {
                    seen[dl] = true;
                    pages[page_count++] = dl;
                }
            }
            continue;
        }
        if (seen[job->pool_layer]) {
            continue;
        }
        seen[job->pool_layer] = true;
        pages[page_count++] = job->pool_layer;
    }
    return page_count;
}

static void VK_Shadow_DepthBarrierPages(
    VkCommandBuffer cmd, VkImage depth_image, VkImageAspectFlags depth_aspect,
    const uint32_t *pages, uint32_t page_count,
    VkImageLayout old_layout, VkImageLayout new_layout,
    VkAccessFlags src_access, VkAccessFlags dst_access,
    VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
{
    if (!depth_image || !pages || !page_count) {
        return;
    }

    static VkImageMemoryBarrier barriers[VK_SHADOW_MAX_PAGES];
    for (uint32_t i = 0; i < page_count; i++) {
        barriers[i] = (VkImageMemoryBarrier) {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = old_layout,
            .newLayout = new_layout,
            .srcAccessMask = src_access,
            .dstAccessMask = dst_access,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = depth_image,
            .subresourceRange = {
                .aspectMask = depth_aspect,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = pages[i],
                .layerCount = 1,
            },
        };
    }
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, page_count, barriers);
}

static void VK_Shadow_MomentBarrierPages(
    VkCommandBuffer cmd, VkImage moment_image,
    const uint32_t *pages, uint32_t page_count,
    uint32_t base_mip, uint32_t level_count,
    VkImageLayout old_layout, VkImageLayout new_layout,
    VkAccessFlags src_access, VkAccessFlags dst_access,
    VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
{
    if (!moment_image || !pages || !page_count) {
        return;
    }

    static VkImageMemoryBarrier barriers[VK_SHADOW_MAX_PAGES];
    for (uint32_t i = 0; i < page_count; i++) {
        barriers[i] = (VkImageMemoryBarrier) {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = old_layout,
            .newLayout = new_layout,
            .srcAccessMask = src_access,
            .dstAccessMask = dst_access,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = moment_image,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = base_mip,
                .levelCount = level_count,
                .baseArrayLayer = pages[i],
                .layerCount = 1,
            },
        };
    }
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0,
                         0, NULL, 0, NULL, page_count, barriers);
}

static void VK_Shadow_InitializeMomentLayouts(VkCommandBuffer cmd,
                                              vk_shadow_pool_slot_t *slot)
{
    if (!slot->moment_image || slot->moment_layout_initialized) {
        return;
    }

    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = slot->moment_image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = (uint32_t)vk_shadow.mip_levels,
            .baseArrayLayer = 0,
            .layerCount = vk_shadow.page_capacity,
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
    slot->moment_layout_initialized = true;
}

static void VK_Shadow_InitializeStaticLayouts(VkCommandBuffer cmd,
                                              vk_shadow_pool_slot_t *slot)
{
    if (slot->static_image && !slot->static_layout_initialized) {
        VK_Shadow_Barrier(cmd, slot->static_image,
                          VK_Shadow_DepthAspectMask(vk_shadow.depth_format),
                          0, vk_shadow.page_capacity,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          0, VK_ACCESS_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT);
        slot->static_layout_initialized = true;
    }
    if (slot->static_moment_image && !slot->static_moment_layout_initialized) {
        VK_Shadow_Barrier(cmd, slot->static_moment_image,
                          VK_IMAGE_ASPECT_COLOR_BIT,
                          0, vk_shadow.page_capacity,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          0, VK_ACCESS_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT);
        slot->static_moment_layout_initialized = true;
    }
}

static void VK_Shadow_CopyStaticLayer(VkCommandBuffer cmd,
                                      vk_shadow_pool_slot_t *slot,
                                      uint32_t layer,
                                      bool save_to_static,
                                      bool moment)
{
    const VkImageAspectFlags depth_aspect =
        VK_Shadow_DepthAspectMask(vk_shadow.depth_format);
    const VkExtent3D extent = {
        (uint32_t)vk_shadow.resolution,
        (uint32_t)vk_shadow.resolution,
        1u,
    };

    VkImageMemoryBarrier pre[4];
    uint32_t pre_count = 0;
    if (save_to_static) {
        pre[pre_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slot->image,
            .subresourceRange = { depth_aspect, 0, 1, layer, 1 },
        };
        pre[pre_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slot->static_image,
            .subresourceRange = { depth_aspect, 0, 1, layer, 1 },
        };
        if (moment && slot->moment_image && slot->static_moment_image) {
            pre[pre_count++] = (VkImageMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = slot->moment_image,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 },
            };
            pre[pre_count++] = (VkImageMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = slot->static_moment_image,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 },
            };
        }
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, pre_count, pre);
    } else {
        pre[pre_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slot->image,
            .subresourceRange = { depth_aspect, 0, 1, layer, 1 },
        };
        if (moment && slot->moment_image && slot->static_moment_image) {
            pre[pre_count++] = (VkImageMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = slot->moment_image,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 },
            };
        }
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, pre_count, pre);
    }

    VkImageCopy depth_copy = {
        .srcSubresource = { depth_aspect, 0, layer, 1 },
        .dstSubresource = { depth_aspect, 0, layer, 1 },
        .extent = extent,
    };
    vkCmdCopyImage(cmd,
                   save_to_static ? slot->image : slot->static_image,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   save_to_static ? slot->static_image : slot->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &depth_copy);
    if (moment && slot->moment_image && slot->static_moment_image) {
        VkImageCopy moment_copy = {
            .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1 },
            .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1 },
            .extent = extent,
        };
        vkCmdCopyImage(
            cmd,
            save_to_static ? slot->moment_image : slot->static_moment_image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            save_to_static ? slot->static_moment_image : slot->moment_image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &moment_copy);
    }

    VkImageMemoryBarrier post[4];
    uint32_t post_count = 0;
    post[post_count++] = (VkImageMemoryBarrier){
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = save_to_static
            ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
            : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .srcAccessMask = save_to_static
            ? VK_ACCESS_TRANSFER_READ_BIT
            : VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = slot->image,
        .subresourceRange = { depth_aspect, 0, 1, layer, 1 },
    };
    if (save_to_static) {
        post[post_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slot->static_image,
            .subresourceRange = { depth_aspect, 0, 1, layer, 1 },
        };
    }
    if (moment && slot->moment_image && slot->static_moment_image) {
        post[post_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = save_to_static
                ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .srcAccessMask = save_to_static
                ? VK_ACCESS_TRANSFER_READ_BIT
                : VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = slot->moment_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 },
        };
        if (save_to_static) {
            post[post_count++] = (VkImageMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = slot->static_moment_image,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1 },
            };
        }
    }
    vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, NULL, 0, NULL, post_count, post);
}

static void VK_Shadow_GenerateMomentMips(VkCommandBuffer cmd,
                                         VkImage moment_image,
                                         const uint32_t *pages,
                                         uint32_t page_count)
{
    if (!moment_image || !page_count || page_count > VK_SHADOW_MAX_PAGES) {
        return;
    }
    const uint32_t mip_levels = (uint32_t)vk_shadow.mip_levels;
    if (mip_levels <= 1u) {
        VK_Shadow_MomentBarrierPages(
            cmd, moment_image, pages, page_count, 0, 1,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        return;
    }

    // Batch mip 0 (COLOR_ATTACHMENT -> TRANSFER_SRC) and mips 1..M-1
    // (SHADER_READ_ONLY -> TRANSFER_DST) into a single pre-blit barrier.
    static VkImageMemoryBarrier barriers[VK_SHADOW_MAX_PAGES * 2];
    uint32_t barrier_count = 0;
    for (uint32_t i = 0; i < page_count; i++) {
        barriers[barrier_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = moment_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, pages[i], 1 },
        };
        barriers[barrier_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = moment_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 1, mip_levels - 1u,
                                  pages[i], 1 },
        };
    }
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
        barrier_count, barriers);

    int src_size = vk_shadow.resolution;
    for (uint32_t level = 1; level < mip_levels; level++) {
        int dst_size = max(src_size >> 1, 1);
        static VkImageBlit blits[VK_SHADOW_MAX_PAGES];
        for (uint32_t i = 0; i < page_count; i++) {
            blits[i] = (VkImageBlit){
                .srcSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = level - 1u,
                    .baseArrayLayer = pages[i],
                    .layerCount = 1,
                },
                .srcOffsets = {
                    { 0, 0, 0 },
                    { src_size, src_size, 1 },
                },
                .dstSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = level,
                    .baseArrayLayer = pages[i],
                    .layerCount = 1,
                },
                .dstOffsets = {
                    { 0, 0, 0 },
                    { dst_size, dst_size, 1 },
                },
            };
        }
        vkCmdBlitImage(cmd,
                       moment_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       moment_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       page_count, blits, VK_FILTER_LINEAR);

        if (level + 1u < mip_levels) {
            VK_Shadow_MomentBarrierPages(
                cmd, moment_image, pages, page_count, level, 1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        }
        src_size = dst_size;
    }

    // Batch mips 0..M-2 (TRANSFER_SRC) and mip M-1 (TRANSFER_DST) back to
    // SHADER_READ_ONLY_OPTIMAL in a single post-blit barrier.
    barrier_count = 0;
    for (uint32_t i = 0; i < page_count; i++) {
        barriers[barrier_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = moment_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels - 1u,
                                  pages[i], 1 },
        };
        barriers[barrier_count++] = (VkImageMemoryBarrier){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = moment_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, mip_levels - 1u, 1,
                                  pages[i], 1 },
        };
    }
    vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL,
        barrier_count, barriers);
}

typedef struct {
    uint32_t draws;
    uint32_t verts;
    uint32_t indices;
} vk_shadow_mt_draw_stats_t;

static void VK_Shadow_RecordDrawRange(VkCommandBuffer cmd,
                                      const vk_shadow_frame_resources_t *frame,
                                      const vk_shadow_job_t *job,
                                      uint32_t first_draw, uint32_t draw_count,
                                      vk_shadow_mt_draw_stats_t *mt_stats)
{
    if (!frame || !job || !draw_count || first_draw >= vk_shadow.draw_count ||
        draw_count > vk_shadow.draw_count - first_draw) {
        return;
    }

    vkCmdSetDepthBias(cmd, job->bias_scale, 0.0f, job->slope_bias);
    vkCmdPushConstants(cmd, vk_shadow.pipeline_layout,
                       VK_SHADER_STAGE_VERTEX_BIT |
                           VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(job->push), &job->push);

    const bool can_draw_cpu =
        frame->vertex_buffer && frame->vertex_upload_recorded;
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet bound_mat_ds = VK_NULL_HANDLE;
    bool md5_ds_bound = false;
    VkBuffer bound_ibuf = VK_NULL_HANDLE;
    VkIndexType bound_itype = VK_INDEX_TYPE_UINT32;
    VkBuffer bound_vbuf[3] = { VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE };
    VkDeviceSize bound_vofs[3] = { 0, 0, 0 };

    for (uint32_t i = first_draw; i < first_draw + draw_count; i++) {
        const vk_shadow_draw_t *draw = &vk_shadow.draws[i];
        if (!draw->count) {
            continue;
        }
        VkPipeline pipeline = VK_NULL_HANDLE;
        switch (draw->kind) {
        case VK_SHADOW_DRAW_CPU_OPAQUE:
            if (!can_draw_cpu) {
                continue;
            }
            pipeline = draw->two_sided ? vk_shadow.pipeline
                                       : vk_shadow.pipeline_cull;
            break;
        case VK_SHADOW_DRAW_CPU_ALPHA:
            if (!can_draw_cpu || !draw->descriptor_set) {
                continue;
            }
            pipeline = vk_shadow.alpha_pipeline;
            break;
        case VK_SHADOW_DRAW_WORLD_OPAQUE:
            if (!draw->vertex_buffer || !frame->world_index_buffer) {
                continue;
            }
            pipeline = draw->two_sided ? vk_shadow.world_pipeline
                                       : vk_shadow.world_pipeline_cull;
            break;
        case VK_SHADOW_DRAW_WORLD_ALPHA:
            if (!draw->vertex_buffer || !frame->world_index_buffer ||
                !draw->descriptor_set) {
                continue;
            }
            pipeline = vk_shadow.world_alpha_pipeline;
            break;
        case VK_SHADOW_DRAW_BMODEL_OPAQUE:
            if (!draw->vertex_buffer || !frame->instance_buffer) {
                continue;
            }
            pipeline = draw->two_sided ? vk_shadow.bmodel_pipeline
                                       : vk_shadow.bmodel_pipeline_cull;
            break;
        case VK_SHADOW_DRAW_BMODEL_ALPHA:
            if (!draw->vertex_buffer || !frame->instance_buffer ||
                !draw->descriptor_set) {
                continue;
            }
            pipeline = vk_shadow.bmodel_alpha_pipeline;
            break;
        case VK_SHADOW_DRAW_MD2:
            if (!draw->vertex_buffer || !draw->index_buffer ||
                !frame->instance_buffer) {
                continue;
            }
            pipeline = draw->two_sided ? vk_shadow.md2_pipeline
                                       : vk_shadow.md2_pipeline_cull;
            break;
        case VK_SHADOW_DRAW_MD5:
            if (!draw->vertex_buffer || !draw->index_buffer ||
                !frame->instance_buffer || !frame->md5_descriptor_set ||
                !frame->md5_bound_weight_buffer ||
                !frame->md5_bound_joint_buffer) {
                continue;
            }
            pipeline = draw->two_sided ? vk_shadow.md5_pipeline
                                       : vk_shadow.md5_pipeline_cull;
            break;
        }
        if (!pipeline) {
            continue;
        }
        if (pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound_pipeline = pipeline;
        }

        switch (draw->kind) {
        case VK_SHADOW_DRAW_CPU_OPAQUE:
        case VK_SHADOW_DRAW_CPU_ALPHA: {
            VkDeviceSize ofs = 0;
            if (bound_vbuf[0] != frame->vertex_buffer || bound_vofs[0] != ofs) {
                vkCmdBindVertexBuffers(cmd, 0, 1, &frame->vertex_buffer, &ofs);
                bound_vbuf[0] = frame->vertex_buffer;
                bound_vofs[0] = ofs;
            }
            if (draw->kind == VK_SHADOW_DRAW_CPU_ALPHA &&
                draw->descriptor_set != bound_mat_ds) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_shadow.pipeline_layout, 0, 1,
                                        &draw->descriptor_set, 0, NULL);
                bound_mat_ds = draw->descriptor_set;
                md5_ds_bound = false;
            }
            vkCmdDraw(cmd, draw->count, 1, draw->first, 0);
            if (mt_stats) {
                mt_stats->draws++;
                mt_stats->verts += draw->count;
            } else {
                VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_SHADOW, draw->count, 0);
            }
            break;
        }
        case VK_SHADOW_DRAW_WORLD_OPAQUE:
        case VK_SHADOW_DRAW_WORLD_ALPHA: {
            VkDeviceSize ofs = 0;
            if (bound_vbuf[0] != draw->vertex_buffer || bound_vofs[0] != ofs) {
                vkCmdBindVertexBuffers(cmd, 0, 1, &draw->vertex_buffer, &ofs);
                bound_vbuf[0] = draw->vertex_buffer;
                bound_vofs[0] = ofs;
            }
            if (bound_ibuf != frame->world_index_buffer ||
                bound_itype != VK_INDEX_TYPE_UINT32) {
                vkCmdBindIndexBuffer(cmd, frame->world_index_buffer, 0,
                                     VK_INDEX_TYPE_UINT32);
                bound_ibuf = frame->world_index_buffer;
                bound_itype = VK_INDEX_TYPE_UINT32;
            }
            if (draw->kind == VK_SHADOW_DRAW_WORLD_ALPHA &&
                draw->descriptor_set != bound_mat_ds) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_shadow.pipeline_layout, 0, 1,
                                        &draw->descriptor_set, 0, NULL);
                bound_mat_ds = draw->descriptor_set;
                md5_ds_bound = false;
            }
            vkCmdDrawIndexed(cmd, draw->count, 1, draw->first, 0, 0);
            if (mt_stats) {
                mt_stats->draws++;
                mt_stats->indices += draw->count;
            } else {
                VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_SHADOW, 0, draw->count);
            }
            break;
        }
        case VK_SHADOW_DRAW_BMODEL_OPAQUE:
        case VK_SHADOW_DRAW_BMODEL_ALPHA: {
            VkBuffer vbufs[2] = { draw->vertex_buffer, frame->instance_buffer };
            VkDeviceSize ofss[2] = { 0, 0 };
            if (bound_vbuf[0] != vbufs[0] || bound_vofs[0] != ofss[0] ||
                bound_vbuf[1] != vbufs[1] || bound_vofs[1] != ofss[1]) {
                vkCmdBindVertexBuffers(cmd, 0, 2, vbufs, ofss);
                bound_vbuf[0] = vbufs[0];
                bound_vofs[0] = ofss[0];
                bound_vbuf[1] = vbufs[1];
                bound_vofs[1] = ofss[1];
            }
            if (draw->kind == VK_SHADOW_DRAW_BMODEL_ALPHA &&
                draw->descriptor_set != bound_mat_ds) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_shadow.pipeline_layout, 0, 1,
                                        &draw->descriptor_set, 0, NULL);
                bound_mat_ds = draw->descriptor_set;
                md5_ds_bound = false;
            }
            vkCmdDraw(cmd, draw->count, 1, draw->first, draw->instance_index);
            if (mt_stats) {
                mt_stats->draws++;
                mt_stats->verts += draw->count;
            } else {
                VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_SHADOW, draw->count, 0);
            }
            break;
        }
        case VK_SHADOW_DRAW_MD2: {
            VkBuffer vbufs[3] = {
                draw->vertex_buffer,
                draw->vertex_buffer,
                frame->instance_buffer,
            };
            VkDeviceSize ofss[3] = {
                draw->new_frame_offset,
                draw->old_frame_offset,
                0,
            };
            if (bound_vbuf[0] != vbufs[0] || bound_vofs[0] != ofss[0] ||
                bound_vbuf[1] != vbufs[1] || bound_vofs[1] != ofss[1] ||
                bound_vbuf[2] != vbufs[2] || bound_vofs[2] != ofss[2]) {
                vkCmdBindVertexBuffers(cmd, 0, 3, vbufs, ofss);
                for (int b = 0; b < 3; b++) {
                    bound_vbuf[b] = vbufs[b];
                    bound_vofs[b] = ofss[b];
                }
            }
            if (bound_ibuf != draw->index_buffer ||
                bound_itype != VK_INDEX_TYPE_UINT16) {
                vkCmdBindIndexBuffer(cmd, draw->index_buffer, 0,
                                     VK_INDEX_TYPE_UINT16);
                bound_ibuf = draw->index_buffer;
                bound_itype = VK_INDEX_TYPE_UINT16;
            }
            vkCmdDrawIndexed(cmd, draw->count, 1, 0, 0, draw->instance_index);
            if (mt_stats) {
                mt_stats->draws++;
                mt_stats->indices += draw->count;
            } else {
                VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_SHADOW, 0, draw->count);
            }
            break;
        }
        case VK_SHADOW_DRAW_MD5: {
            VkBuffer vbufs[2] = { draw->vertex_buffer, frame->instance_buffer };
            VkDeviceSize ofss[2] = { 0, 0 };
            if (bound_vbuf[0] != vbufs[0] || bound_vofs[0] != ofss[0] ||
                bound_vbuf[1] != vbufs[1] || bound_vofs[1] != ofss[1]) {
                vkCmdBindVertexBuffers(cmd, 0, 2, vbufs, ofss);
                bound_vbuf[0] = vbufs[0];
                bound_vofs[0] = ofss[0];
                bound_vbuf[1] = vbufs[1];
                bound_vofs[1] = ofss[1];
            }
            if (bound_ibuf != draw->index_buffer ||
                bound_itype != VK_INDEX_TYPE_UINT16) {
                vkCmdBindIndexBuffer(cmd, draw->index_buffer, 0,
                                     VK_INDEX_TYPE_UINT16);
                bound_ibuf = draw->index_buffer;
                bound_itype = VK_INDEX_TYPE_UINT16;
            }
            if (!md5_ds_bound) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_shadow.md5_pipeline_layout, 1, 1,
                                        &frame->md5_descriptor_set, 0, NULL);
                md5_ds_bound = true;
            }
            vkCmdDrawIndexed(cmd, draw->count, 1, 0, 0, draw->instance_index);
            if (mt_stats) {
                mt_stats->draws++;
                mt_stats->indices += draw->count;
            } else {
                VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_SHADOW, 0, draw->count);
            }
            break;
        }
        }
    }
}

typedef struct {
    uint32_t        job_index;
    uint32_t        worker_slot;
    VkCommandBuffer sec_cmd;
    VkRenderPass    render_pass;
    VkFramebuffer   framebuffer;
    uint32_t        first_draw_a;
    uint32_t        count_a;
    uint32_t        first_draw_b;
    uint32_t        count_b;
    bool            ok;
    vk_shadow_mt_draw_stats_t stats;
} vk_shadow_mt_task_t;

typedef struct {
    const vk_shadow_frame_resources_t *frame;
    VkViewport viewport;
    VkRect2D   scissor;
    vk_shadow_mt_task_t *tasks;
    uint32_t   task_count;
} vk_shadow_mt_record_ctx_t;

static void VK_Shadow_MtRecordWorkerFn(void *user, uint32_t start_idx,
                                       uint32_t end_idx,
                                       job_exec_ctx_t *exec_ctx)
{
    (void)exec_ctx;
    vk_shadow_mt_record_ctx_t *ctx = (vk_shadow_mt_record_ctx_t *)user;
    for (uint32_t worker_idx = start_idx; worker_idx < end_idx; worker_idx++) {
        for (uint32_t t = 0; t < ctx->task_count; t++) {
            vk_shadow_mt_task_t *task = &ctx->tasks[t];
            if (task->worker_slot != worker_idx || !task->sec_cmd) {
                continue;
            }
            VkCommandBufferInheritanceInfo inherit = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
                .renderPass = task->render_pass,
                .subpass = 0,
                .framebuffer = task->framebuffer,
            };
            VkCommandBufferBeginInfo begin = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT |
                         VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
                .pInheritanceInfo = &inherit,
            };
            if (vkBeginCommandBuffer(task->sec_cmd, &begin) != VK_SUCCESS) {
                task->ok = false;
                continue;
            }
            vkCmdSetViewport(task->sec_cmd, 0, 1, &ctx->viewport);
            vkCmdSetScissor(task->sec_cmd, 0, 1, &ctx->scissor);
            const vk_shadow_job_t *job = &vk_shadow.jobs[task->job_index];
            if (task->count_a > 0) {
                VK_Shadow_RecordDrawRange(task->sec_cmd, ctx->frame, job,
                                          task->first_draw_a, task->count_a,
                                          &task->stats);
            }
            if (task->count_b > 0) {
                VK_Shadow_RecordDrawRange(task->sec_cmd, ctx->frame, job,
                                          task->first_draw_b, task->count_b,
                                          &task->stats);
            }
            task->ok = (vkEndCommandBuffer(task->sec_cmd) == VK_SUCCESS);
        }
    }
}

static void VK_Shadow_RecordResolutionPool(
    VkCommandBuffer cmd, const vk_shadow_frame_resources_t *frame,
    uint32_t pool_index)
{
    const uint32_t slot_index = VK_Shadow_CurrentSlot();
    vk_shadow_pool_slot_t *slot = &vk_shadow.slots[slot_index];
    if (!slot->image) {
        return;
    }

    const VkImageAspectFlags depth_aspect =
        VK_Shadow_DepthAspectMask(vk_shadow.depth_format);
    const bool moment = vk_shadow.storage_family == SHADOW_STORAGE_MOMENT;
    if (!slot->layout_initialized) {
        VK_Shadow_Barrier(cmd, slot->image, depth_aspect,
                          0, vk_shadow.page_capacity,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                          0, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        slot->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        slot->layout_initialized = true;
    }
    if (moment) {
        VK_Shadow_InitializeMomentLayouts(cmd, slot);
    }

    uint32_t dirty_pages[VK_SHADOW_MAX_PAGES];
    uint32_t dirty_page_count =
        VK_Shadow_CollectMomentPages(pool_index, slot, dirty_pages);
    if (!dirty_page_count) {
        return;
    }
    if (!VK_Shadow_EnsureActivePoolPipelines()) {
        return;
    }

    // Transition only the layers being rendered this frame instead of the
    // entire texture array, batching depth and moment attachment barriers into
    // a single command when moment shadows are active.
    {
        static VkImageMemoryBarrier pre_barriers[VK_SHADOW_MAX_PAGES * 2];
        uint32_t pre_count = 0;
        for (uint32_t i = 0; i < dirty_page_count; i++) {
            pre_barriers[pre_count++] = (VkImageMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = slot->image,
                .subresourceRange = { depth_aspect, 0, 1, dirty_pages[i], 1 },
            };
            if (moment && slot->moment_image) {
                pre_barriers[pre_count++] = (VkImageMemoryBarrier){
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                    .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
                    .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = slot->moment_image,
                    .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1,
                                          dirty_pages[i], 1 },
                };
            }
        }
        vkCmdPipelineBarrier(
            cmd,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                (moment ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : 0),
            0, 0, NULL, 0, NULL, pre_count, pre_barriers);
    }
    if (vk_shadow.has_static_cache) {
        VK_Shadow_InitializeStaticLayouts(cmd, slot);
    }

    VkViewport viewport = {
        .x = 0.0f, .y = 0.0f,
        .width = (float)vk_shadow.resolution,
        .height = (float)vk_shadow.resolution,
        .minDepth = 0.0f, .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = { (uint32_t)vk_shadow.resolution,
                    (uint32_t)vk_shadow.resolution },
    };
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    bool primary_dyn_dirty = false;

    VkClearValue clear_values[2] = {
        { .color = { .float32 = { 1.0f, 1.0f, 0.0f, 1.0f } } },
        { .depthStencil = { 1.0f, 0 } },
    };
    const float evsm_exp = VK_Shadow_EvsmExponent();
    const float evsm_pos_far = expf(evsm_exp);
    const float evsm_neg_far = -expf(-evsm_exp);
    VkClearValue clear = { .depthStencil = { 1.0f, 0 } };

    /* Parallel Vulkan secondary command recording across per-worker pools (PERF-12) */
    static VkCommandBuffer job_sec_cmds[VK_SHADOW_MAX_PAGES];
    memset(job_sec_cmds, 0, sizeof(job_sec_cmds));
    {
        vk_frame_context_t *fctx = (vk_shadow.ctx && vk_shadow.ctx->current_frame < vk_shadow.ctx->frame_count)
            ? &vk_shadow.ctx->frames[vk_shadow.ctx->current_frame] : NULL;
        if (VK_IsMtRecordEnabled() && fctx && fctx->worker_pool_count >= 2u &&
            vk_shadow.job_count >= 2u) {
            static vk_shadow_mt_task_t tasks[VK_SHADOW_MAX_PAGES];
            uint32_t task_count = 0;
            const bool can_use_static_global = vk_shadow.has_static_cache &&
                slot->static_image != VK_NULL_HANDLE &&
                (!moment || slot->static_moment_image != VK_NULL_HANDLE) &&
                vk_shadow.render_pass_load != VK_NULL_HANDLE;

            for (uint32_t i = 0; i < vk_shadow.job_count; i++) {
                const vk_shadow_job_t *job = &vk_shadow.jobs[i];
                if (job->dual_cube_split ||
                    job->pool_index != pool_index ||
                    job->pool_layer >= vk_shadow.page_capacity ||
                    !slot->framebuffers[job->pool_layer]) {
                    continue;
                }
                vk_shadow_mt_task_t task;
                memset(&task, 0, sizeof(task));
                task.job_index = i;
                task.framebuffer = slot->framebuffers[job->pool_layer];

                if (job->load_static && can_use_static_global &&
                    slot->static_layer_valid[job->pool_layer]) {
                    if (job->dynamic_draw_count == 0) {
                        continue;
                    }
                    task.render_pass = vk_shadow.render_pass_load;
                    task.first_draw_a = job->dynamic_first_draw;
                    task.count_a = job->dynamic_draw_count;
                } else if (!job->save_static || !can_use_static_global) {
                    task.render_pass = vk_shadow.render_pass;
                    task.first_draw_a = job->static_first_draw;
                    task.count_a = job->static_draw_count;
                    task.first_draw_b = job->dynamic_first_draw;
                    task.count_b = job->dynamic_draw_count;
                } else {
                    continue;
                }

                uint32_t w = task_count % fctx->worker_pool_count;
                if (fctx->worker_cmd_used[w] < VK_WORKER_SECONDARY_CMDS_PER_POOL) {
                    task.worker_slot = w;
                    task.sec_cmd = fctx->worker_secondary_cmds[w][fctx->worker_cmd_used[w]++];
                    tasks[task_count++] = task;
                }
            }

            if (task_count >= 2u) {
                uint32_t num_workers = min(fctx->worker_pool_count, task_count);
                vk_shadow_mt_record_ctx_t mt_ctx = {
                    .frame = frame,
                    .viewport = viewport,
                    .scissor = scissor,
                    .tasks = tasks,
                    .task_count = task_count,
                };
                Jobs_ParallelFor("vk_shadow_mt_rec", num_workers, 1u,
                                 JOB_PRIORITY_HIGH, VK_Shadow_MtRecordWorkerFn,
                                 &mt_ctx, NULL);
                for (uint32_t t = 0; t < task_count; t++) {
                    if (tasks[t].ok && tasks[t].sec_cmd) {
                        job_sec_cmds[tasks[t].job_index] = tasks[t].sec_cmd;
                        for (uint32_t d = 0; d < tasks[t].stats.draws; d++) {
                            VK_Debug_RecordDraw(
                                VK_DEBUG_DOMAIN_SHADOW,
                                d == 0 ? tasks[t].stats.verts : 0u,
                                d == 0 ? tasks[t].stats.indices : 0u);
                        }
                    }
                }
            }
        }
    }

    for (uint32_t i = 0; i < vk_shadow.job_count; i++) {
        const vk_shadow_job_t *job = &vk_shadow.jobs[i];
        if (job->pool_index != pool_index ||
            job->pool_layer >= vk_shadow.page_capacity ||
            !slot->framebuffers[job->pool_layer]) {
            continue;
        }
        if ((int)(job->push.filter + 0.5f) == SHADOW_FILTER_EVSM) {
            clear_values[0].color.float32[0] = evsm_pos_far;
            clear_values[0].color.float32[1] = evsm_pos_far * evsm_pos_far;
            clear_values[0].color.float32[2] = evsm_neg_far;
            clear_values[0].color.float32[3] = evsm_neg_far * evsm_neg_far;
        } else {
            clear_values[0].color.float32[0] = 1.0f;
            clear_values[0].color.float32[1] = 1.0f;
            clear_values[0].color.float32[2] = 0.0f;
            clear_values[0].color.float32[3] = 1.0f;
        }

        if (job->dual_cube_split) {
            /* PERF-13: copy-free dual-cube static/dynamic split (0 vkCmdCopyImage) */
            if (primary_dyn_dirty) {
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                vkCmdSetScissor(cmd, 0, 1, &scissor);
                primary_dyn_dirty = false;
            }
            if (!job->load_static || !slot->dual_static_valid[job->pool_layer]) {
                VkRenderPassBeginInfo st_begin = {
                    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                    .renderPass = vk_shadow.render_pass,
                    .framebuffer = slot->framebuffers[job->pool_layer],
                    .renderArea = {
                        .offset = { 0, 0 },
                        .extent = { (uint32_t)vk_shadow.resolution,
                                    (uint32_t)vk_shadow.resolution },
                    },
                    .clearValueCount = 1u,
                    .pClearValues = &clear,
                };
                vkCmdBeginRenderPass(cmd, &st_begin, VK_SUBPASS_CONTENTS_INLINE);
                VK_Shadow_RecordDrawRange(cmd, frame, job, job->static_first_draw,
                                          job->static_draw_count, NULL);
                vkCmdEndRenderPass(cmd);
                slot->dual_static_valid[job->pool_layer] = true;
            }
            if (job->dyn_layer_plus1 > 0 && job->dynamic_draw_count > 0) {
                uint32_t dl = job->dyn_layer_plus1 - 1u;
                if (dl < vk_shadow.page_capacity && slot->framebuffers[dl]) {
                    VkRenderPassBeginInfo dyn_begin = {
                        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                        .renderPass = vk_shadow.render_pass,
                        .framebuffer = slot->framebuffers[dl],
                        .renderArea = {
                            .offset = { 0, 0 },
                            .extent = { (uint32_t)vk_shadow.resolution,
                                        (uint32_t)vk_shadow.resolution },
                        },
                        .clearValueCount = 1u,
                        .pClearValues = &clear,
                    };
                    vkCmdBeginRenderPass(cmd, &dyn_begin, VK_SUBPASS_CONTENTS_INLINE);
                    VK_Shadow_RecordDrawRange(cmd, frame, job, job->dynamic_first_draw,
                                              job->dynamic_draw_count, NULL);
                    vkCmdEndRenderPass(cmd);
                }
            }
            continue;
        }

        const bool can_use_static = vk_shadow.has_static_cache &&
            slot->static_image != VK_NULL_HANDLE &&
            (!moment || slot->static_moment_image != VK_NULL_HANDLE) &&
            vk_shadow.render_pass_load != VK_NULL_HANDLE;

        if (job->load_static && can_use_static &&
            slot->static_layer_valid[job->pool_layer]) {
            VK_Shadow_CopyStaticLayer(cmd, slot, job->pool_layer, false, moment);
            if (job->dynamic_draw_count > 0) {
                VkRenderPassBeginInfo load_begin = {
                    .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                    .renderPass = vk_shadow.render_pass_load,
                    .framebuffer = slot->framebuffers[job->pool_layer],
                    .renderArea = {
                        .offset = { 0, 0 },
                        .extent = { (uint32_t)vk_shadow.resolution,
                                    (uint32_t)vk_shadow.resolution },
                    },
                };
                if (job_sec_cmds[i]) {
                    vkCmdBeginRenderPass(cmd, &load_begin,
                                         VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
                    vkCmdExecuteCommands(cmd, 1, &job_sec_cmds[i]);
                    vkCmdEndRenderPass(cmd);
                    primary_dyn_dirty = true;
                } else {
                    if (primary_dyn_dirty) {
                        vkCmdSetViewport(cmd, 0, 1, &viewport);
                        vkCmdSetScissor(cmd, 0, 1, &scissor);
                        primary_dyn_dirty = false;
                    }
                    vkCmdBeginRenderPass(cmd, &load_begin,
                                         VK_SUBPASS_CONTENTS_INLINE);
                    VK_Shadow_RecordDrawRange(cmd, frame, job,
                                              job->dynamic_first_draw,
                                              job->dynamic_draw_count, NULL);
                    vkCmdEndRenderPass(cmd);
                }
                slot->dual_static_valid[job->pool_layer] = false;
            }
            continue;
        }

        VkRenderPassBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = vk_shadow.render_pass,
            .framebuffer = slot->framebuffers[job->pool_layer],
            .renderArea = {
                .offset = { 0, 0 },
                .extent = { (uint32_t)vk_shadow.resolution,
                            (uint32_t)vk_shadow.resolution },
            },
            .clearValueCount = moment ? 2u : 1u,
            .pClearValues = moment ? clear_values : &clear,
        };
        if (job_sec_cmds[i] && (!job->save_static || !can_use_static)) {
            vkCmdBeginRenderPass(cmd, &begin,
                                 VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
            vkCmdExecuteCommands(cmd, 1, &job_sec_cmds[i]);
            vkCmdEndRenderPass(cmd);
            primary_dyn_dirty = true;
            slot->static_layer_valid[job->pool_layer] = false;
            slot->dual_static_valid[job->pool_layer] = false;
            continue;
        }
        if (primary_dyn_dirty) {
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            primary_dyn_dirty = false;
        }
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        VK_Shadow_RecordDrawRange(cmd, frame, job, job->static_first_draw,
                                  job->static_draw_count, NULL);
        if (!job->save_static || !can_use_static) {
            VK_Shadow_RecordDrawRange(cmd, frame, job, job->dynamic_first_draw,
                                      job->dynamic_draw_count, NULL);
            vkCmdEndRenderPass(cmd);
            slot->static_layer_valid[job->pool_layer] = false;
            slot->dual_static_valid[job->pool_layer] = false;
            continue;
        }
        vkCmdEndRenderPass(cmd);

        VK_Shadow_CopyStaticLayer(cmd, slot, job->pool_layer, true, moment);
        slot->static_layer_valid[job->pool_layer] = true;

        if (job->dynamic_draw_count > 0) {
            VkRenderPassBeginInfo load_begin = {
                .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                .renderPass = vk_shadow.render_pass_load,
                .framebuffer = slot->framebuffers[job->pool_layer],
                .renderArea = {
                    .offset = { 0, 0 },
                    .extent = { (uint32_t)vk_shadow.resolution,
                                (uint32_t)vk_shadow.resolution },
                },
            };
            vkCmdBeginRenderPass(cmd, &load_begin, VK_SUBPASS_CONTENTS_INLINE);
            VK_Shadow_RecordDrawRange(cmd, frame, job, job->dynamic_first_draw,
                                      job->dynamic_draw_count, NULL);
            vkCmdEndRenderPass(cmd);
            slot->dual_static_valid[job->pool_layer] = false;
        }
    }

    VK_Shadow_DepthBarrierPages(
        cmd, slot->image, depth_aspect, dirty_pages, dirty_page_count,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    if (moment) {
        VK_Shadow_GenerateMomentMips(cmd, slot->moment_image,
                                     dirty_pages, dirty_page_count);
    }
    slot->layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    slot->layout_initialized = true;
}

void VK_Shadow_Record(VkCommandBuffer cmd)
{
    if (!vk_shadow.initialized || !cmd ||
        !VK_Shadow_AnyResolutionPoolResources()) {
        return;
    }

    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    for (uint32_t pool_index = 0;
         pool_index < VK_SHADOW_RESOLUTION_POOL_COUNT; pool_index++) {
        if (!VK_Shadow_SelectResolutionPool(pool_index) ||
            !vk_shadow.resources_ok || vk_shadow.resolution <= 0 ||
            !VK_Shadow_ValidStorageFamily(vk_shadow.storage_family)) {
            continue;
        }
        VK_Shadow_RecordResolutionPool(cmd, frame, pool_index);
    }
}

void VK_Shadow_RecordClusterCompute(VkCommandBuffer cmd)
{
    if (!vk_shadow.initialized || !cmd || !vk_shadow.cluster_active ||
        !vk_shadow.cluster_pipeline || !vk_shadow.cluster_pipeline_layout) {
        return;
    }

    vk_shadow_frame_resources_t *frame = VK_Shadow_CurrentFrameResources();
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!frame || !frame->cluster_buffer || !shadow_set) {
        return;
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                      vk_shadow.cluster_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                            vk_shadow.cluster_pipeline_layout,
                            0, 1, &shadow_set, 0, NULL);
    vkCmdDispatch(cmd, R_LIGHT_CLUSTER_DISPATCH_X,
                  R_LIGHT_CLUSTER_DISPATCH_Y,
                  R_LIGHT_CLUSTER_DISPATCH_Z);

    VkBufferMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = frame->cluster_buffer,
        .offset = 0,
        .size = R_LIGHT_CLUSTER_BUFFER_BYTES_SSBO,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                         0, NULL, 1, &barrier, 0, NULL);
}
