/*
Copyright (C) 2026
*/

#include "vk_entity.h"
#include "vk_alloc.h"
#include "vk_debug.h"

#include "vk_entity_spv.h"
#include "vk_shadow.h"
#include "vk_ui.h"
#include "vk_world.h"
#include "common/aspect.h"
#include "common/game_profile.h"
#include "common/hash_map.h"
#include "common/jobs.h"
#include "common/kmq2_script.h"
#include "common/relight.h"
#define JSMN_HEADER
#include "common/jsmn.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/fx_atlas.h"
#include "renderer/gltf_loader.h"
#include "renderer/image_codec.h"
#include "renderer/light_cookies.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"
#include "renderer/model_subdiv.h"
#include "renderer/gpu_driven.h"
#include "renderer/load_profiler.h"
#include "renderer/player_visibility.h"
#include "renderer/view_setup.h"
#include "format/heretic2.h"
#include "format/dkm.h"
#include "format/md2.h"
#include "format/mdx.h"
#if USE_MD3
#include "format/md3.h"
#endif
#include "format/sin.h"
#include "format/skm.h"
#include "format/sof.h"
#include "format/sp2.h"
#include "format/anox_model.h"
#include "q1/q1_bsp.h"
#include "q1/q1_client.h"
#include "q1/q1_model.h"
#include "q1/h2_defs.h"
#include "q1/q1_wad.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if USE_MD5
#include <setjmp.h>
#endif

typedef enum {
    VK_MODEL_FREE = 0,
    VK_MODEL_SPRITE,
    VK_MODEL_MD2,
    VK_MODEL_MD3,
} vk_model_type_t;

typedef struct {
    int width;
    int height;
    int origin_x;
    int origin_y;
    qhandle_t image;
} vk_sprite_frame_t;

typedef struct {
    float pos[3];
    float normal[3];
} vk_md2_gpu_frame_vertex_t;

typedef struct {
    float origin_frontlerp[4];
    float scaled_axis[3][4];
    float normal_axis[3][4];
    float shell[4];
    uint32_t color;
    uint32_t flags;
    uint32_t padding[2];
} vk_md2_gpu_instance_t;

_Static_assert(sizeof(vk_md2_gpu_instance_t) == 144,
               "GPU MD2 instance layout must match vk_entity_gpu_md2.vert");

typedef struct {
    vec3_t mins;
    vec3_t maxs;
} vk_md2_frame_bounds_t;

typedef struct {
    kmq2_model_script_t script;
    qhandle_t glow_skins[KMQ2_MAX_SCRIPT_SKINS];
    qhandle_t detail_skins[KMQ2_MAX_SCRIPT_SKINS];
    qhandle_t anim_skins[KMQ2_MAX_SCRIPT_SKINS][KMQ2_SCRIPT_MAX_ANIM_FRAMES];
    int anim_counts[KMQ2_MAX_SCRIPT_SKINS];
} vk_md2_script_assets_t;

typedef struct {
    uint32_t num_frames;
    uint32_t num_vertices;
    uint32_t num_indices;
    float *positions;      // [num_frames][num_vertices][3]
    float *normals;        // [num_frames][num_vertices][3]
    float *frame_radii;    // [num_frames], matches GL outline sizing
    vk_md2_frame_bounds_t *frame_bounds; // [num_frames], source MD2 bounds
    float *uv;             // [num_vertices][2]
    uint16_t *indices;     // [num_indices]
    qhandle_t *skins;
    char (*skin_names)[MAX_QPATH]; // kept for MD5 replacement skin lookup
    uint32_t num_skins;

    // Immutable, device-local source mesh data used by the native GPU
    // interpolation path. CPU copies remain available for shadows, outlines,
    // and the guaranteed compatibility fallback.
    VkBuffer gpu_frame_buffer;
    VkDeviceMemory gpu_frame_memory;
    VkBuffer gpu_uv_buffer;
    VkDeviceMemory gpu_uv_memory;
    VkBuffer gpu_index_buffer;
    VkDeviceMemory gpu_index_memory;
    bool gpu_ready;
    bool gpu_deferred;

    /* Lazy heap-allocated .script data (NULL when model has no .script). */
    vk_md2_script_assets_t *script_assets;
} vk_md2_t;

#if USE_MD5
enum {
    VK_MD5_MAX_JOINTS = 256,
    VK_MD5_MAX_MESHES = 32,
    VK_MD5_MAX_WEIGHTS = 8192,
    VK_MD5_MAX_FRAMES = 1024,
    VK_MD5_MAX_JOINTNAME = 48,
    VK_MD5_MAX_VERTICES = 65535,
    VK_MD5_MAX_INDICES = VK_MD5_MAX_VERTICES * 3,
};

typedef struct {
    vec3_t normal;
    uint16_t start;
    uint16_t count;
} vk_md5_vertex_t;

typedef struct {
    float st[2];
} vk_md5_tc_t;

typedef struct {
    vec3_t pos;
    float bias;
} vk_md5_weight_t;

typedef struct {
    float pos_bias[4];
    uint32_t joint_index;
    uint32_t padding[3];
} vk_md5_gpu_weight_t;

typedef struct {
    float normal[3];
    float uv[2];
    uint32_t weight_offset;
    uint32_t weight_count;
} vk_md5_gpu_vertex_t;

typedef struct {
    float pos_scale[4];
    float axis[3][4];
} vk_md5_gpu_joint_t;

typedef struct {
    float origin[3];
    uint32_t joint_palette_offset;
    float scaled_axis[3][4];
    float normal_axis[3][4];
    float shell[4];
    uint32_t color;
    uint32_t flags;
    uint32_t padding[2];
} vk_md5_gpu_instance_t;

_Static_assert(sizeof(vk_md5_gpu_weight_t) == 32,
               "GPU MD5 weight layout must match vk_entity_gpu_md5.vert");
_Static_assert(sizeof(vk_md5_gpu_joint_t) == 64,
               "GPU MD5 joint layout must match vk_entity_gpu_md5.vert");
_Static_assert(sizeof(vk_md5_gpu_instance_t) == 144,
               "GPU MD5 instance layout must match vk_entity_gpu_md5.vert");

typedef struct {
    uint32_t num_verts;
    uint32_t num_indices;
    uint32_t num_weights;
    vk_md5_vertex_t *vertices;
    vk_md5_tc_t *tcoords;
    uint16_t *indices;
    vk_md5_weight_t *weights;
    uint8_t *jointnums;
    qhandle_t shader_image;
    uint32_t gpu_weight_offset;
    VkBuffer gpu_vertex_buffer;
    VkDeviceMemory gpu_vertex_memory;
    VkBuffer gpu_index_buffer;
    VkDeviceMemory gpu_index_memory;
    bool gpu_ready;
    bool gpu_deferred;
} vk_md5_mesh_t;

typedef struct {
    vec3_t pos;
    float scale;
    quat_t orient;
    vec3_t axis[3];
} vk_md5_joint_t;

typedef struct {
    bool loaded;
    uint32_t num_meshes;
    uint32_t num_joints;
    uint32_t num_frames;
    uint32_t num_skins;
    vk_md5_mesh_t *meshes;
    vk_md5_joint_t *skeleton_frames; // [num_frames][num_joints]
    qhandle_t *skins; // derived from the MD2 skin names, "md5/" subdirectory
} vk_md5_t;
#endif

typedef struct {
    vk_model_type_t type;
    char name[MAX_QPATH];
    int registration_sequence;
    uint64_t fs_generation;
    union {
        struct {
            vk_sprite_frame_t *frames;
            uint32_t num_frames;
        } sprite;
        vk_md2_t md2;
        struct {
            vk_md2_t *meshes;
            uint32_t num_meshes;
            uint32_t num_frames;
            vk_md2_frame_bounds_t *frame_bounds;
        } md3;
    };
#if USE_MD5
    vk_md5_t md5;
#endif
} vk_model_t;

typedef struct {
    float pos[3];
    float uv[2];
    float lm_uv[2];
    uint32_t color;
    uint32_t flags;
    float normal[3];
} vk_vertex_t;

// Particles use a compact instanced record instead of expanding the same
// camera-facing triangle on the CPU for every particle every frame. The
// vertex shader reconstructs the three legacy billboard vertices from
// gl_VertexIndex and the current view matrix.
typedef struct {
    float origin_scale[4];
    uint32_t color;
} vk_particle_gpu_instance_t;

_Static_assert(sizeof(vk_particle_gpu_instance_t) == 20,
               "GPU particle instance layout must match vk_entity_gpu_particle.vert");

typedef struct {
    float start[3];
    float end[3];
    float right[3];
    uint32_t color;
} vk_beam_gpu_instance_t;

_Static_assert(sizeof(vk_beam_gpu_instance_t) == 40,
               "GPU beam instance layout must match vk_entity_gpu_beam.vert");

// Immutable inline-BSP source data. Unlike the legacy transient entity
// stream, positions and normals remain in model space and are transformed by
// one compact current-frame instance record in the vertex stage.
typedef struct {
    float pos[3];
    float uv[2];
    float lm_uv[2];
    float normal[3];
    float alpha;
    uint32_t flags;
} vk_bmodel_gpu_vertex_t;

typedef struct {
    float origin[3];
    float padding0;
    float scaled_axis[3][4];
    float normal_axis[3][4];
    uint32_t color;
    uint32_t flags;
    uint32_t padding[2];
} vk_bmodel_gpu_instance_t;

_Static_assert(sizeof(vk_bmodel_gpu_vertex_t) == 48,
               "GPU BSP vertex layout must match vk_entity_gpu_bmodel.vert");
_Static_assert(sizeof(vk_bmodel_gpu_instance_t) == 128,
               "GPU BSP instance layout must match vk_entity_gpu_bmodel.vert");

typedef struct {
    uint32_t first_vertex;
    uint32_t vertex_count;
    uint32_t flags;
} vk_bmodel_gpu_face_t;

typedef struct {
    uint32_t first_vertex;
    uint32_t vertex_count;
    uint32_t flags;
    VkDescriptorSet set;
} vk_bmodel_gpu_submesh_t;

typedef struct {
    uint32_t first_submesh;
    uint32_t submesh_count;
    bool has_non_opaque_faces;
} vk_bmodel_gpu_model_t;

typedef enum {
    VK_ENTITY_OUTLINE_NONE = 0,
    VK_ENTITY_OUTLINE_LOS_MASK,
    VK_ENTITY_OUTLINE_LOS_SHELL,
    VK_ENTITY_OUTLINE_XRAY_MASK,
    VK_ENTITY_OUTLINE_XRAY_SHELL_VIS,
    VK_ENTITY_OUTLINE_XRAY_SHELL_OCC,
} vk_entity_outline_stage_t;

typedef enum {
    // OpenGL draws inline BSP models and opaque entities before alpha faces.
    VK_ENTITY_SUBMIT_OPAQUE,
    // General translucent entities above the draw-order threshold are part of
    // the refraction snapshot immediately before transparent world faces.
    VK_ENTITY_SUBMIT_ALPHA_BACK,
    // Beams, particles, flare work, and front translucent/weapon entities
    // draw after transparent world surfaces.
    VK_ENTITY_SUBMIT_POST_LIQUID,
    VK_ENTITY_SUBMIT_ALPHA_FRONT,
    // Opaque world entities culled from the main frustum but visible inside an
    // active planar mirror / linked portal / security camera pass.
    VK_ENTITY_SUBMIT_REFLECT_ONLY,
    VK_ENTITY_SUBMIT_COUNT,
} vk_entity_submit_phase_t;

typedef enum {
    VK_ENTITY_RECORD_ALL,
    VK_ENTITY_RECORD_OPAQUE_ONLY,
    VK_ENTITY_RECORD_ALPHA_BACK,
    VK_ENTITY_RECORD_BEFORE_LIQUID,
    VK_ENTITY_RECORD_POST_LIQUID,
    VK_ENTITY_RECORD_ALPHA_FRONT,
} vk_entity_record_phase_t;

typedef struct {
    uint32_t first_vertex;
    uint32_t vertex_count;
    uint32_t first_index;
    uint32_t index_count;
    VkDescriptorSet set;
    uint32_t query_index;
    bool alpha;
    bool additive;
    bool depth_hack;
    bool weapon_model;
    bool flare;
    bool occlusion;
    // Alpha-tested sprites use no blending and no depth writes, matching
    // GL_DrawSpriteModel's GLS_ALPHATEST_ENABLE | GLS_DEPTHMASK_FALSE state.
    bool cutout;
    // Fully opaque sprites also disable depth writes. This is a distinct
    // native pipeline state: unlike cutouts it keeps blending disabled.
    bool no_depth_write;
    // Scripted 'blendfunc blend' on opaque entities (e.g. Gravity Bone waiters
    // and glassware) keeps depth writes enabled while alpha-blending, matching
    // OpenGL and retail KMQuake2/Gravity Bone.
    bool alpha_depth_write;
    bool mod2x;
    bool planar_shadow;
    bool indexed;
    bool gpu_md2;
    bool gpu_bmodel;
    bool gpu_particle;
    bool gpu_beam;
#if USE_MD5
    bool gpu_md5;
#endif
    vk_entity_submit_phase_t submit_phase;
    vk_entity_outline_stage_t outline_stage;
    bool outline_no_depth;
    uint32_t vertex_flags;
    // Dynamic line width is draw state, rather than a vertex attribute. Keep
    // the OpenGL-equivalent per-entity value with the batch so compatible
    // cel instances can still coalesce without inheriting another model's
    // camera-distance fade.
    float cel_line_width;
    const vk_md2_t *gpu_md2_model;
    uint32_t gpu_md2_frame;
    uint32_t gpu_md2_oldframe;
    uint32_t first_instance;
    uint32_t instance_count;
#if USE_MD5
    const vk_md5_mesh_t *gpu_md5_mesh;
#endif
} vk_batch_t;

typedef struct {
    float fraction;
    uint32_t timestamp;
    uint32_t query_frame_slot;
    bool pending;
    bool visible;
} vk_flare_state_t;

typedef struct {
    vec3_t origin;
    vec3_t axis[3];
    vec3_t scaled_axis[3];
    vec3_t inv_scale;
} vk_entity_transform_t;

typedef struct {
    cplane_t planes[4];
} vk_entity_cull_frustum_t;

typedef struct {
    // CPU-expanded entity vertices and 16-bit indices share one native
    // per-frame geometry arena. The independently grown regions preserve the
    // existing live-byte upload accounting while reducing buffer/copy/barrier
    // churn on the transient path.
    VkBuffer geometry_buffer;
    VkDeviceMemory geometry_memory;
    size_t geometry_buffer_bytes;
    size_t geometry_vertex_capacity;
    size_t geometry_index_offset;
    size_t geometry_index_capacity;
    VkBuffer geometry_staging_buffer;
    VkDeviceMemory geometry_staging_memory;
    void *geometry_mapped;
    size_t vertex_upload_bytes;
    size_t index_upload_bytes;
    // GPU-resident model instance records share one frame-local arena. Their
    // independently grown regions retain native vertex/storage alignment,
    // while one transfer and barrier make all live ranges visible together.
    VkBuffer instance_buffer;
    VkDeviceMemory instance_memory;
    size_t instance_buffer_bytes;
    VkBuffer instance_staging_buffer;
    VkDeviceMemory instance_staging_memory;
    void *instance_mapped;
    size_t md2_instance_offset;
    size_t md2_instance_capacity;
    size_t md2_instance_upload_bytes;
    size_t bmodel_instance_offset;
    size_t bmodel_instance_capacity;
    size_t bmodel_instance_upload_bytes;
    size_t particle_instance_offset;
    size_t particle_instance_capacity;
    size_t particle_instance_upload_bytes;
    size_t beam_instance_offset;
    size_t beam_instance_capacity;
    size_t beam_instance_upload_bytes;
#if USE_MD5
    size_t md5_instance_offset;
    size_t md5_instance_capacity;
    size_t md5_instance_upload_bytes;
    size_t md5_palette_offset;
    size_t md5_palette_capacity;
    size_t md5_palette_upload_bytes;
    VkBuffer md5_bound_weight_buffer;
    size_t md5_bound_weight_bytes;
    VkBuffer md5_bound_palette_buffer;
    size_t md5_bound_palette_offset;
    size_t md5_bound_palette_capacity;
#endif
} vk_entity_frame_buffer_t;

typedef struct {
    VkBuffer destination;
    VkBuffer staging;
    VkDeviceMemory staging_memory;
    void *staging_mapped;
    size_t bytes;
    VkAccessFlags destination_access;
    VkPipelineStageFlags destination_stage;
} vk_entity_static_upload_t;

typedef struct {
    vk_context_t *ctx;
    bool initialized;
    bool swapchain_ready;

    VkPipelineLayout pipeline_layout;
    VkPipeline pipeline_opaque;
    VkPipeline pipeline_reflect_opaque;
    VkPipeline pipeline_reflect_opaque_flip;
    VkPipeline pipeline_reflect_gpu_md2;
    VkPipeline pipeline_reflect_gpu_md2_flip;
    VkPipeline pipeline_reflect_gpu_bmodel;
    VkPipeline pipeline_reflect_gpu_bmodel_flip;
#if USE_MD5
    VkPipeline pipeline_reflect_gpu_md5;
    VkPipeline pipeline_reflect_gpu_md5_flip;
#endif
    VkPipeline pipeline_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_gpu_bmodel_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_gpu_md2_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_gpu_md2_depthhack_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
#if USE_MD5
    VkPipeline pipeline_gpu_md5_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
    VkPipeline pipeline_gpu_md5_depthhack_opaque_spec[VK_SHADOW_FILTER_SPEC_COUNT];
#endif
    bool shadow_spec_attempted[VK_SHADOW_FILTER_SPEC_COUNT];
    int base_shadow_filter_spec;
    VkPipeline pipeline_opaque_alphatest;
    VkPipeline pipeline_opaque_no_depth_write;
    VkPipeline pipeline_bloom_extract;
    VkPipeline pipeline_bloom_extract_alpha;
    VkPipeline pipeline_bloom_extract_additive;
    VkPipeline pipeline_bloom_extract_additive_depth_sample;
    VkPipeline pipeline_cutout;
    VkPipeline pipeline_alpha;
    VkPipeline pipeline_alpha_depth_write;
    VkPipeline pipeline_additive;
    VkPipeline pipeline_mod2x;
    VkPipeline pipeline_celshading;
    VkPipeline pipeline_depthhack_opaque;
    VkPipeline pipeline_depthhack_opaque_alphatest;
    VkPipeline pipeline_depthhack_opaque_no_depth_write;
    VkPipeline pipeline_depthhack_cutout;
    VkPipeline pipeline_depthhack_alpha;
    VkPipeline pipeline_depthhack_alpha_depth_write;
    VkPipeline pipeline_depthhack_additive;
    VkPipeline pipeline_depthhack_mod2x;
    VkPipeline pipeline_gpu_md2_opaque;
    VkPipeline pipeline_gpu_md2_bloom_extract;
    VkPipeline pipeline_gpu_md2_bloom_extract_alpha;
    VkPipeline pipeline_gpu_md2_bloom_extract_additive;
    VkPipeline pipeline_gpu_md2_bloom_extract_additive_depth_sample;
    VkPipeline pipeline_gpu_md2_alpha;
    VkPipeline pipeline_gpu_md2_additive;
    VkPipeline pipeline_gpu_md2_celshading;
    VkPipeline pipeline_gpu_md2_depthhack_opaque;
    VkPipeline pipeline_gpu_md2_depthhack_alpha;
    VkPipeline pipeline_gpu_md2_depthhack_additive;
    VkPipeline pipeline_gpu_md2_planar_shadow;
    VkPipeline pipeline_gpu_bmodel_opaque;
    VkPipeline pipeline_gpu_bmodel_alphatest;
    VkPipeline pipeline_gpu_bmodel_fast_lit_opaque;
    VkPipeline pipeline_gpu_bmodel_fast_lit_no_fog_opaque;
    VkPipeline pipeline_gpu_bmodel_texture_replace_opaque;
    VkPipeline pipeline_gpu_bmodel_texture_replace_no_fog_opaque;
    VkPipeline pipeline_gpu_bmodel_bloom_extract;
    VkPipeline pipeline_gpu_bmodel_alpha;
    VkPipeline pipeline_gpu_bmodel_additive;
    VkPipeline pipeline_gpu_particle_alpha;
    VkPipeline pipeline_gpu_particle_additive;
    VkPipeline pipeline_gpu_beam_alpha;
    VkPipeline pipeline_gpu_beam_depthhack_alpha;
    VkPipeline pipeline_gpu_beam_bloom_extract_alpha;
#if USE_MD5
    VkPipeline pipeline_gpu_md5_opaque;
    VkPipeline pipeline_gpu_md5_bloom_extract;
    VkPipeline pipeline_gpu_md5_bloom_extract_alpha;
    VkPipeline pipeline_gpu_md5_bloom_extract_additive;
    VkPipeline pipeline_gpu_md5_bloom_extract_additive_depth_sample;
    VkPipeline pipeline_gpu_md5_alpha;
    VkPipeline pipeline_gpu_md5_additive;
    VkPipeline pipeline_gpu_md5_celshading;
    VkPipeline pipeline_gpu_md5_depthhack_opaque;
    VkPipeline pipeline_gpu_md5_depthhack_alpha;
    VkPipeline pipeline_gpu_md5_depthhack_additive;
    VkPipeline pipeline_gpu_md5_planar_shadow;
    VkDescriptorSetLayout gpu_md5_set_layout;
    VkDescriptorPool gpu_md5_descriptor_pool;
    VkDescriptorSet gpu_md5_descriptor_sets[VK_MAX_FRAMES_IN_FLIGHT];
    VkBuffer gpu_md5_weight_buffer;
    VkDeviceMemory gpu_md5_weight_memory;
    size_t gpu_md5_weight_buffer_bytes;
#endif
    VkPipeline pipeline_flare;
    VkPipeline pipeline_occlusion;
    VkPipeline pipeline_outline_los_mask;
    VkPipeline pipeline_outline_los_shell;
    VkPipeline pipeline_outline_xray_mask;
    VkPipeline pipeline_outline_xray_shell_vis;
    VkPipeline pipeline_outline_xray_shell_occ;
    VkPipeline pipeline_planar_shadow;
    float player_rim_color[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4];
    float player_rim_params[VK_SHADOW_MAX_PLAYER_VIS_SLOTS][4];
    uint32_t player_rim_count;
    bool player_rim_uploaded_nonzero;
    VkQueryPool flare_query_pools[VK_MAX_FRAMES_IN_FLIGHT];
    bool stencil_available;
    bool gpu_md2_available;
    bool gpu_bmodel_available;
    bool gpu_particle_available;
    bool gpu_beam_available;
#if USE_MD5
    bool gpu_md5_available;
    bool md5_pipelines_attempted;
#endif

    /* Batched static GPU buffer staging ring for map registration */
    VkBuffer upload_batch_staging;
    VkDeviceMemory upload_batch_memory;
    void *upload_batch_mapped;
    VkDeviceSize upload_batch_size;
    VkDeviceSize upload_batch_used;
    VkCommandBuffer upload_batch_cmd;
    VkFence upload_batch_fence;
    uint32_t upload_batch_count;

    vk_entity_frame_buffer_t frame_buffers[VK_MAX_FRAMES_IN_FLIGHT];

    vk_vertex_t *vertices;
    uint32_t vertex_count;
    uint32_t vertex_capacity;
    // Alias source meshes already use 16-bit indices. Keep the transient
    // index stream in that native format and apply each batch's vertex base
    // through vkCmdDrawIndexed rather than widening every index every frame.
    uint16_t *indices;
    uint32_t index_count;
    uint32_t index_capacity;

    vk_md2_gpu_instance_t *md2_instances;
    uint32_t md2_instance_count;
    uint32_t md2_instance_capacity;
    vk_md2_gpu_instance_t *md2_instances_scratch;
    uint32_t md2_instances_scratch_capacity;

    vk_bmodel_gpu_instance_t *bmodel_instances;
    uint32_t bmodel_instance_count;
    uint32_t bmodel_instance_capacity;

    vk_particle_gpu_instance_t *particle_instances;
    uint32_t particle_instance_count;
    uint32_t particle_instance_capacity;

    vk_beam_gpu_instance_t *beam_instances;
    uint32_t beam_instance_count;
    uint32_t beam_instance_capacity;

#if USE_MD5
    vk_md5_gpu_instance_t *md5_instances;
    uint32_t md5_instance_count;
    uint32_t md5_instance_capacity;
    vk_md5_gpu_instance_t *md5_instances_scratch;
    uint32_t md5_instances_scratch_capacity;
    vk_md5_gpu_joint_t *md5_joints;
    uint32_t md5_joint_count;
    uint32_t md5_joint_capacity;
    vk_md5_gpu_weight_t *md5_weights;
    uint32_t md5_weight_count;
    uint32_t md5_weight_capacity;
    bool md5_weights_dirty;
#endif
    bool registering;

    vk_batch_t *batches;
    uint32_t batch_count;
    uint32_t batch_capacity;

    vk_flare_state_t flare_states[MAX_EDICTS];
    bool flare_queries_scheduled[MAX_EDICTS];

    renderer_particle_push_t frame_push;
    renderer_particle_push_t frame_push_weapon;
    VkRect2D frame_view_rect;
    bool frame_uses_view_rect;
    bool frame_active;
    bool frame_weapon_active;
    bool frame_has_depth_hack_batches;
    bool frame_has_outline_batches;
    bool frame_has_flare_queries;
    bool frame_has_flares;
    float current_cel_line_width;
    // Entity recording is split around refractive world surfaces. Track the
    // submit phases that actually emitted native batches so empty phases do
    // not repeatedly traverse the complete frame batch list.
    uint32_t frame_submit_phase_mask;
    // Each live phase also records its normal entity order pass. This avoids
    // three otherwise empty scans in the common opaque-only and
    // view-weapon-only cases without changing the established pass order.
    uint8_t frame_submit_pass_masks[VK_ENTITY_SUBMIT_COUNT];
    vk_entity_submit_phase_t current_submit_phase;
    uint32_t showtris_category;

    vk_model_t models[MAX_MODELS];
    int num_models;
    int registration_sequence;

    qhandle_t white_image;
    VkDescriptorSet white_set;
    qhandle_t particle_image;
    VkDescriptorSet particle_set;
    qhandle_t particle_atlas_image;
    VkDescriptorSet particle_atlas_set;
    qhandle_t beam_image;
    VkDescriptorSet beam_set;
    qhandle_t envmap_image;
    int envmap_registration_sequence;
    bool a2c_enabled;
    bool reflect_pipelines_attempted;
    const bsp_t *bmodel_texture_bsp;
    qhandle_t *bmodel_texture_handles;
    VkDescriptorSet *bmodel_texture_sets;
    vec2_t *bmodel_texture_inv_sizes;
    bool *bmodel_texture_transparent;
    int bmodel_texture_count;
    const bsp_t *bmodel_gpu_bsp;
    vk_bmodel_gpu_face_t *bmodel_gpu_faces;
    int bmodel_gpu_face_count;
    vk_bmodel_gpu_submesh_t *bmodel_gpu_submeshes;
    uint32_t bmodel_gpu_submesh_count;
    vk_bmodel_gpu_model_t *bmodel_gpu_models;
    int bmodel_gpu_model_count;
    VkBuffer bmodel_gpu_vertex_buffer;
    VkDeviceMemory bmodel_gpu_vertex_memory;
    uint32_t bmodel_gpu_vertex_count;
    bool bmodel_gpu_ready;
    bool bmodel_gpu_failed;

#if USE_MD5
    vk_md5_joint_t *temp_skeleton;
    uint32_t temp_skeleton_capacity;
    vk_vertex_t *temp_md5_vertices;
    uint32_t temp_md5_vertex_capacity;
#endif
    vec3_t *temp_shadow_vertices;
    uint32_t temp_shadow_vertex_capacity;
    size_t min_storage_buf_offset_align;
    cvar_t *cv_cel_weapon_scale;
    cvar_t *cv_gunfov;
    cvar_t *cv_adjustfov;
    cvar_t *cv_gun;
    cvar_t *cv_hand;
} vk_entity_state_t;

static vk_entity_state_t vk_entity;
static cvar_t *vk_drawentities;
static cvar_t *vk_lerpmodels;
static cvar_t *vk_draworder;
static cvar_t *vk_partscale;
static cvar_t *vk_particle_style;
static cvar_t *vk_r_particles_style;
static cvar_t *vk_r_caustics;
static cvar_t *vk_particle_shape;
static cvar_t *vk_particle_gpu_instancing;
static cvar_t *vk_beam_style;
static cvar_t *vk_beam_gpu_instancing;
static cvar_t *vk_flare_fade_speed;
static cvar_t *vk_player_outline_width;
static cvar_t *vk_md2_gpu_lerp;
static cvar_t *vk_bmodel_fast_lit;
static cvar_t *vk_bmodel_fast_lit_no_fog;
static cvar_t *vk_bmodel_texture_replace;
static cvar_t *vk_bmodel_texture_replace_specialization;
static cvar_t *vk_bmodel_binding_cache;
static cvar_t *vk_cull_models;
static cvar_t *vk_celshading;
static cvar_t *vk_zfix;
static cvar_t *vk_showorigins;
static cvar_t *vk_shadows;
static cvar_t *vk_dotshading;
static cvar_t *vk_r_parallel_pipelines;
static cvar_t *vk_r_entity_sort;
static cvar_t *vk_r_model_lru_mb;
#if USE_MD5
static cvar_t *vk_md5_load;
static cvar_t *vk_md5_use;
static cvar_t *vk_md5_distance;
static cvar_t *vk_md5_gpu_skinning;
static jmp_buf vk_md5_jmpbuf;
#endif

static void VK_Entity_MarkCurrentSubmitPhase(void)
{
    vk_entity.frame_submit_phase_mask |= BIT(vk_entity.current_submit_phase);
}

static bool VK_Entity_HasRecordPhase(vk_entity_record_phase_t phase)
{
    const uint32_t phases = vk_entity.frame_submit_phase_mask;
    switch (phase) {
    case VK_ENTITY_RECORD_ALL:
        return (phases & ~BIT(VK_ENTITY_SUBMIT_REFLECT_ONLY)) != 0;
    case VK_ENTITY_RECORD_OPAQUE_ONLY:
        return (phases & BIT(VK_ENTITY_SUBMIT_OPAQUE)) != 0;
    case VK_ENTITY_RECORD_ALPHA_BACK:
        return (phases & BIT(VK_ENTITY_SUBMIT_ALPHA_BACK)) != 0;
    case VK_ENTITY_RECORD_BEFORE_LIQUID:
        return (phases & (BIT(VK_ENTITY_SUBMIT_OPAQUE) |
                          BIT(VK_ENTITY_SUBMIT_ALPHA_BACK))) != 0;
    case VK_ENTITY_RECORD_POST_LIQUID:
        return (phases & BIT(VK_ENTITY_SUBMIT_POST_LIQUID)) != 0;
    case VK_ENTITY_RECORD_ALPHA_FRONT:
        return (phases & BIT(VK_ENTITY_SUBMIT_ALPHA_FRONT)) != 0;
    }
    return false;
}

static uint8_t VK_Entity_RecordPassMask(vk_entity_record_phase_t phase)
{
    const uint8_t *masks = vk_entity.frame_submit_pass_masks;
    switch (phase) {
    case VK_ENTITY_RECORD_ALL:
        return masks[VK_ENTITY_SUBMIT_OPAQUE] |
               masks[VK_ENTITY_SUBMIT_ALPHA_BACK] |
               masks[VK_ENTITY_SUBMIT_POST_LIQUID] |
               masks[VK_ENTITY_SUBMIT_ALPHA_FRONT];
    case VK_ENTITY_RECORD_OPAQUE_ONLY:
        return masks[VK_ENTITY_SUBMIT_OPAQUE];
    case VK_ENTITY_RECORD_ALPHA_BACK:
        return masks[VK_ENTITY_SUBMIT_ALPHA_BACK];
    case VK_ENTITY_RECORD_BEFORE_LIQUID:
        return masks[VK_ENTITY_SUBMIT_OPAQUE] |
               masks[VK_ENTITY_SUBMIT_ALPHA_BACK];
    case VK_ENTITY_RECORD_POST_LIQUID:
        return masks[VK_ENTITY_SUBMIT_POST_LIQUID];
    case VK_ENTITY_RECORD_ALPHA_FRONT:
        return masks[VK_ENTITY_SUBMIT_ALPHA_FRONT];
    }
    return 0;
}

static VkDescriptorSet VK_Entity_SetForImage(qhandle_t handle);
static bool VK_Entity_EmitTriBlend(const vk_vertex_t *a, const vk_vertex_t *b,
                                   const vk_vertex_t *c, VkDescriptorSet set,
                                   bool alpha, bool additive, bool depth_hack,
                                   bool weapon_model);
static bool VK_Entity_EmitTriCutout(const vk_vertex_t *a, const vk_vertex_t *b,
                                    const vk_vertex_t *c, VkDescriptorSet set,
                                    bool depth_hack, bool weapon_model);
static bool VK_Entity_EmitTriOpaqueNoDepth(const vk_vertex_t *a,
                                           const vk_vertex_t *b,
                                           const vk_vertex_t *c,
                                           VkDescriptorSet set,
                                           bool depth_hack,
                                           bool weapon_model);
static bool VK_Entity_EmitTriSpecial(const vk_vertex_t *a, const vk_vertex_t *b,
                                     const vk_vertex_t *c, VkDescriptorSet set,
                                     uint32_t query_index, bool flare,
                                     bool occlusion);
static bool VK_Entity_EmitTri(const vk_vertex_t *a, const vk_vertex_t *b, const vk_vertex_t *c,
                              VkDescriptorSet set, bool alpha, bool depth_hack, bool weapon_model);
static bool VK_Entity_EnsureVertexCapacity(uint32_t needed);
static bool VK_Entity_EnsureIndexCapacity(uint32_t needed);
static bool VK_Entity_AppendIndexedBatch(uint32_t first_vertex,
                                         uint32_t vertex_count,
                                         uint32_t first_index,
                                         uint32_t index_count,
                                         VkDescriptorSet set,
                                         bool alpha, bool additive,
                                         bool alpha_depth_write,
                                         bool depth_hack, bool weapon_model);
static void VK_Entity_QueueIndexedShowTris(uint32_t first_vertex,
                                           uint32_t first_index,
                                           uint32_t index_count);
static bool VK_Entity_AppendGpuMd2Batch(const vk_md2_t *md2,
                                        uint32_t frame, uint32_t oldframe,
                                        uint32_t instance_index,
                                        VkDescriptorSet set,
                                        bool alpha, bool additive,
                                        bool depth_hack, bool weapon_model,
                                        bool planar_shadow,
                                        uint32_t vertex_flags);
static bool VK_Entity_EnsureMd2InstanceCapacity(uint32_t needed);
static bool VK_Entity_EnsureBmodelInstanceCapacity(uint32_t needed);
static bool VK_Entity_EnsureParticleInstanceCapacity(uint32_t needed);
static bool VK_Entity_AppendGpuParticleBatch(uint32_t instance_index,
                                             VkDescriptorSet set,
                                             bool additive);
static bool VK_Entity_EnsureBeamInstanceCapacity(uint32_t needed);
static bool VK_Entity_AppendGpuBeamBatch(uint32_t instance_index,
                                         VkDescriptorSet set,
                                         bool depth_hack);
static bool VK_Entity_EnsureInstanceBuffer(vk_entity_frame_buffer_t *frame,
                                           size_t md2_bytes,
                                           size_t bmodel_bytes,
                                           size_t particle_bytes,
                                           size_t beam_bytes
#if USE_MD5
                                           , size_t md5_instance_bytes,
                                           size_t md5_palette_bytes
#endif
);
static void VK_Entity_SubdivideMd2Mesh(vk_md2_t *md2);
static bool VK_Entity_CreateMd2GpuResources(vk_md2_t *md2);
static void VK_Entity_DestroyMd2GpuResources(vk_md2_t *md2);
#if USE_MD5
static bool VK_Entity_AppendGpuMd5Batch(const vk_md5_mesh_t *mesh,
                                        uint32_t instance_index,
                                        VkDescriptorSet set,
                                        bool alpha, bool additive,
                                        bool depth_hack, bool weapon_model,
                                        bool planar_shadow,
                                        uint32_t vertex_flags);
static bool VK_Entity_EnsureMd5InstanceCapacity(uint32_t needed);
static bool VK_Entity_EnsureMd5JointCapacity(uint32_t needed);
static bool VK_Entity_EnsureMd5WeightCapacity(uint32_t needed);
static bool VK_Entity_CreateMd5GpuResources(vk_md5_t *md5);
static void VK_Entity_DestroyMd5GpuResources(vk_md5_t *md5);
static void VK_Entity_UpdateMd5DescriptorSets(void);
#endif
static bool VK_Entity_EmitItemColorizeOverlay(uint32_t first_vertex,
                                              uint32_t vertex_count,
                                              VkDescriptorSet set,
                                              const entity_t *ent,
                                              bool depth_hack,
                                              bool weapon_model);
static bool VK_Entity_EmitOutline(uint32_t first_vertex,
                                  uint32_t vertex_count,
                                  const entity_t *ent,
                                  const refdef_t *fd,
                                  bool depth_hack,
                                  bool weapon_model);
static inline float VK_Entity_Alpha(const entity_t *ent);
static color_t VK_Entity_LitColor(const entity_t *ent, bool fullbright,
                                  bool include_dynamic_lights,
                                  float frame_time, int rdflags,
                                  bool *out_no_static_lighting);
static uint32_t VK_Entity_LightingFlags(const entity_t *ent, bool fullbright);
static float VK_Entity_CelShadingLineWidth(const entity_t *ent,
                                           const refdef_t *fd);
static color_t VK_Entity_ShellColor(const entity_t *ent);
static inline float VK_Entity_ShellScale(const entity_t *ent);
static void VK_Entity_BuildTransform(const entity_t *ent, vk_entity_transform_t *out_transform);
static void VK_Entity_TransformPointWithTransform(const vk_entity_transform_t *transform,
                                                  const vec3_t local, vec3_t out);
static void VK_Entity_TransformPointInverseWithTransform(const vk_entity_transform_t *transform,
                                                         const vec3_t world, vec3_t out);
static void VK_Entity_TransformNormalWithTransform(const vk_entity_transform_t *transform,
                                                   const vec3_t local, vec3_t out);
static qhandle_t VK_Entity_SelectMD2Skin(const entity_t *ent, const vk_md2_t *md2,
                                         int subobj_index);
static qhandle_t VK_Entity_SelectMD5Skin(const entity_t *ent, const vk_md5_t *md5);
static bool VK_Entity_AddBspModel(const entity_t *ent, const refdef_t *fd, const bsp_t *bsp,
                                  bool depth_hack, bool weapon_model);
static bool VK_Entity_AddCoronas(const refdef_t *fd, const vec3_t view_axis[3]);
static bool VK_Entity_AddParticles(const refdef_t *fd, const vec3_t view_axis[3]);
static void VK_Entity_DestroyParticleTexture(void);
static void VK_Entity_InitParticleTexture(void);
static void VK_Entity_ParticleShapeChanged(cvar_t *self);
static void VK_Entity_ClearBspTextureCache(void);
static bool VK_Entity_EnsureBspTextureCache(const bsp_t *bsp);
static void VK_Entity_DestroyBspGpuGeometry(void);
static bool VK_Entity_EnsureBspGpuGeometry(const bsp_t *bsp);
static void VK_Entity_BuildFramePush(const refdef_t *fd, const bsp_t *world_bsp,
                                     renderer_particle_push_t *out_push);
static void VK_Entity_BuildWeaponFramePush(const refdef_t *fd, const bsp_t *world_bsp,
                                           renderer_particle_push_t *out_push);
static bool VK_Entity_ResolveAnimationFrames(const refdef_t *fd, uint32_t num_frames,
                                             unsigned frame_in, unsigned oldframe_in,
                                             float backlerp_in,
                                             uint32_t *out_frame, uint32_t *out_oldframe,
                                             float *out_backlerp, float *out_frontlerp);

// Keep in sync with legacy GL particle primitive shape.
#define VK_ENTITY_PARTICLE_SIZE 1.70710678f
#define VK_ENTITY_PARTICLE_SCALE (1.0f / (2.0f * VK_ENTITY_PARTICLE_SIZE))
#define VK_ENTITY_PARTICLE_TEX_SIZE 16
#define VK_ENTITY_BEAM_TEX_SIZE 16
#define VK_ENTITY_BEAM_POINTS 12
#define VK_ENTITY_MIN_LIGHTNING_SEGMENTS 3
#define VK_ENTITY_MAX_LIGHTNING_SEGMENTS 7
#define VK_ENTITY_MIN_LIGHTNING_SEGMENT_LENGTH 16.0f
#define VK_ENTITY_PLANAR_SHADOW_STENCIL_BIT 2u

enum {
    VK_ENTITY_VERTEX_FULLBRIGHT = BIT(0),
    VK_ENTITY_VERTEX_ALPHATEST = BIT(1),
    VK_ENTITY_VERTEX_LIGHTMAP = BIT(2),
    VK_ENTITY_VERTEX_NO_SHADOW = BIT(3),
    VK_ENTITY_VERTEX_NO_DLIGHT = BIT(4),
    VK_ENTITY_VERTEX_INTENSITY = BIT(5),
    VK_ENTITY_VERTEX_DEFAULT_FLARE = BIT(6),
    VK_ENTITY_VERTEX_RIMLIGHT = BIT(7),
    VK_ENTITY_VERTEX_ITEM_COLORIZE = BIT(8),
    VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE = BIT(9),
    VK_ENTITY_VERTEX_GLOWMAP = BIT(10),
    // OpenGL flares use their additive state without glr.fog_bits. Keep this
    // explicit so ordinary entity, beam, particle, and sprite fog receivers
    // continue through the shared fragment path unchanged.
    VK_ENTITY_VERTEX_NO_FOG = BIT(11),
    // The OpenGL bloom MRT writes the fully shaded shell and rim-light
    // receiver, rather than a skin glowmap. Keep their blend contracts
    // explicit for the native extraction pass.
    VK_ENTITY_VERTEX_BLOOM_SHELL = BIT(12),
    VK_ENTITY_VERTEX_BLOOM_RIM = BIT(13),
    // The OpenGL view-weapon pass contributes a substantially dimmer
    // alpha-blended shell signal to its bloom MRT than a world alias shell.
    // Keep that receiver-specific normalization in the native extract shader
    // instead of changing the public bloom controls or normal scene material.
    VK_ENTITY_VERTEX_BLOOM_DEPTHHACK = BIT(14),
    // Per-batch marker only: the GPU inline-BSP fast-light pipeline ignores
    // it in the vertex shader and is selected solely by native C submission.
    VK_ENTITY_VERTEX_GPU_BMODEL_FAST_LIT = BIT(15),
    // Matches GLS_TEXTURE_REPLACE for opaque inline-BSP faces without an
    // authored lightmap: OpenGL draws their base material at identity rather
    // than applying the entity-light fallback or per-pixel receivers.
    VK_ENTITY_VERTEX_TEXTURE_REPLACE = BIT(16),
    // Per-batch marker only: native C submission selects the specialized
    // opaque inline-BSP texture-replace pipeline.
    VK_ENTITY_VERTEX_GPU_BMODEL_TEXTURE_REPLACE = BIT(17),
    // Per-batch marker only: a native black silhouette wireframe replay
    // reproduces OpenGL's alias-model cel pass after the opaque mesh draw.
    VK_ENTITY_VERTEX_CELSHADING = BIT(18),
    // GL_LightPoint's white no-receiver fallback bypasses GL_AdjustColor(),
    // including gl_modulate_entities. Keep that exceptional source contract
    // explicit for CPU-lit model vertices without weakening normal samples.
    VK_ENTITY_VERTEX_NO_ENTITY_MODULATE = BIT(19),
    // Marks first-person view-weapon receivers so the owner's torso-mounted
    // flashlight bypasses spotlight cone clipping on the held weapon, matching
    // OpenGL's owner_weapon_spot handling.
    VK_ENTITY_VERTEX_WEAPON = BIT(20),
    // PERF-09: GPU vertex-shader dotshading using shadedir packed in shell.yzw.
    VK_ENTITY_VERTEX_DOTSHADING = BIT(21),
    // Clip-space normal-extruded player outline shell vertex.
    VK_ENTITY_VERTEX_OUTLINE_SHELL = BIT(22),
    // Single-pass Fresnel player rimlight shaded directly in the opaque model pass.
    VK_ENTITY_VERTEX_PLAYER_RIM = BIT(23),
    VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_SHIFT = 24u,
    VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_MASK = 7u,
    // Analytical underwater caustics for submerged world/alias entities (distinct from BIT(21) dotshading).
    VK_ENTITY_VERTEX_UNDERWATER = BIT(27),
};

static inline bool VK_Entity_IsIntegratedRimlight(const entity_t *ent)
{
    return ent && (ent->flags & RF_RIMLIGHT) && !(ent->flags & RF_TRANSLUCENT) &&
           ent->rim_strength > 0 && ent->highlight_rgba.u32 != 0;
}

static uint32_t VK_Entity_AllocPlayerRimSlot(const entity_t *ent)
{
    const float r = ent->highlight_rgba.r * (1.0f / 255.0f);
    const float g = ent->highlight_rgba.g * (1.0f / 255.0f);
    const float b = ent->highlight_rgba.b * (1.0f / 255.0f);
    const float a = ent->rim_strength * (1.0f / 255.0f);
    const float power = (ent->rim_power > 0.0f) ? ent->rim_power
                                                : R_PLAYERVIS_RIMLIGHT_POWER_DEFAULT;
    const float floor_v = ent->rim_floor * (1.0f / 255.0f);

    for (uint32_t i = 0; i < vk_entity.player_rim_count; i++) {
        if (fabsf(vk_entity.player_rim_color[i][0] - r) < 1e-4f &&
            fabsf(vk_entity.player_rim_color[i][1] - g) < 1e-4f &&
            fabsf(vk_entity.player_rim_color[i][2] - b) < 1e-4f &&
            fabsf(vk_entity.player_rim_color[i][3] - a) < 1e-4f &&
            fabsf(vk_entity.player_rim_params[i][0] - power) < 1e-4f &&
            fabsf(vk_entity.player_rim_params[i][1] - floor_v) < 1e-4f) {
            return i;
        }
    }

    uint32_t slot = vk_entity.player_rim_count;
    if (slot >= VK_SHADOW_MAX_PLAYER_VIS_SLOTS) {
        slot = VK_SHADOW_MAX_PLAYER_VIS_SLOTS - 1u;
    } else {
        vk_entity.player_rim_count++;
    }
    vk_entity.player_rim_color[slot][0] = r;
    vk_entity.player_rim_color[slot][1] = g;
    vk_entity.player_rim_color[slot][2] = b;
    vk_entity.player_rim_color[slot][3] = a;
    vk_entity.player_rim_params[slot][0] = power;
    vk_entity.player_rim_params[slot][1] = floor_v;
    vk_entity.player_rim_params[slot][2] = 0.0f;
    vk_entity.player_rim_params[slot][3] = 0.0f;
    return slot;
}

static void VK_Entity_MarkCurrentSubmitPass(bool alpha, uint32_t vertex_flags)
{
    uint32_t pass = 0;
    if (alpha) {
        pass = (vertex_flags & VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE) ? 1
             : (vertex_flags & VK_ENTITY_VERTEX_ITEM_COLORIZE) ? 2 : 3;
    }

    VK_Entity_MarkCurrentSubmitPhase();
    vk_entity.frame_submit_pass_masks[vk_entity.current_submit_phase] |=
        (uint8_t)BIT(pass);
}

static bool VK_Entity_Check(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) {
        return true;
    }
    Com_SetLastError(va("Vulkan entity %s failed: %d", what, (int)result));
    return false;
}

static bool VK_Entity_ArrayBytes(size_t count, size_t item_size, size_t *out_bytes,
                                 const char *what)
{
    if (!out_bytes) {
        Com_SetLastError("Vulkan entity: invalid allocation size output");
        return false;
    }

    if (item_size && count > SIZE_MAX / item_size) {
        Com_SetLastError(va("Vulkan entity: %s allocation size overflow", what));
        return false;
    }

    *out_bytes = count * item_size;
    return true;
}

static void *VK_Entity_CallocArray(size_t count, size_t item_size, const char *what)
{
    size_t bytes = 0;
    if (!count || !item_size ||
        !VK_Entity_ArrayBytes(count, item_size, &bytes, what)) {
        return NULL;
    }

    void *memory = calloc(1, bytes);
    if (!memory) {
        Com_SetLastError(va("Vulkan entity: out of memory for %s", what));
        return NULL;
    }

    return memory;
}

static void *VK_Entity_ReallocArray(void *ptr, size_t count, size_t item_size,
                                    const char *what)
{
    size_t bytes = 0;
    if (!count || !item_size ||
        !VK_Entity_ArrayBytes(count, item_size, &bytes, what)) {
        return NULL;
    }

    void *memory = realloc(ptr, bytes);
    if (!memory) {
        Com_SetLastError(va("Vulkan entity: out of memory for %s", what));
        return NULL;
    }

    return memory;
}

static bool VK_Entity_BufferRangeAvailable(size_t len, int offset, int count,
                                           size_t item_size, const char *what)
{
    if (offset < 0 || count < 0) {
        Com_SetLastError(va("Vulkan entity: %s has negative range", what));
        return false;
    }

    size_t bytes = 0;
    if (!VK_Entity_ArrayBytes((size_t)count, item_size, &bytes, what)) {
        return false;
    }

    size_t start = (size_t)offset;
    if (start > len || bytes > len - start) {
        Com_SetLastError(va("Vulkan entity: %s range exceeds file length", what));
        return false;
    }

    return true;
}

static bool VK_Entity_MD2VectorOffset(const vk_md2_t *md2, uint32_t frame,
                                      uint32_t vertex, size_t *out_offset)
{
    if (!md2 || !out_offset || frame >= md2->num_frames ||
        vertex >= md2->num_vertices) {
        Com_SetLastError("Vulkan entity: invalid MD2 vector offset");
        return false;
    }

    size_t frame_base = 0;
    if (!VK_Entity_ArrayBytes((size_t)frame, (size_t)md2->num_vertices,
                              &frame_base, "MD2 frame vector offset")) {
        return false;
    }
    if (frame_base > SIZE_MAX - (size_t)vertex) {
        Com_SetLastError("Vulkan entity: MD2 vertex offset overflow");
        return false;
    }

    return VK_Entity_ArrayBytes(frame_base + (size_t)vertex, 3, out_offset,
                                "MD2 vector offset");
}

static bool VK_Entity_GrowCapacity(uint32_t current, uint32_t needed,
                                   uint32_t initial, uint32_t *out_capacity,
                                   const char *what)
{
    (void)what;

    if (!out_capacity) {
        Com_SetLastError("Vulkan entity: invalid capacity output");
        return false;
    }

    uint32_t cap = current ? current : initial;
    if (!cap) {
        cap = needed;
    }
    while (cap < needed) {
        if (cap > UINT32_MAX / 2) {
            cap = needed;
            break;
        }
        cap *= 2;
    }

    *out_capacity = cap;
    return true;
}

static void VK_Entity_SetupDotShading(const entity_t *ent, bool shell,
                                      bool *out_enabled, vec3_t out_shadedir)
{
    *out_enabled = false;
    if (!ent || shell || !vk_dotshading || !vk_dotshading->integer) {
        return;
    }
    if ((ent->flags & (RF_SHELL_MASK | RF_TRACKER | RF_BRIGHTSKIN)) ||
        ((ent->flags & RF_RIMLIGHT) && !VK_Entity_IsIntegratedRimlight(ent))) {
        return;
    }

    const bsp_t *rl_bsp = VK_World_GetBsp();
    if (rl_bsp && rl_bsp->relight && rl_bsp->relight->lightgrid.is_directional) {
        vec3_t amb, world_dir;
        if (RLIT_SampleLightgrid(rl_bsp->relight, ent->origin, NULL, 0, amb, world_dir, NULL)) {
            vec3_t axis[3];
            AnglesToAxis(ent->angles, axis);
            RotatePoint(world_dir, axis);
            VectorCopy(world_dir, out_shadedir);
            *out_enabled = true;
            return;
        }
    }

    float yaw = -DEG2RAD(ent->angles[YAW]);
    float cy = cosf(yaw);
    float sy = sinf(yaw);
    float cp = cosf(-M_PIf / 4.0f);
    float sp = sinf(-M_PIf / 4.0f);
    out_shadedir[0] = cp * cy;
    out_shadedir[1] = cp * sy;
    out_shadedir[2] = -sp;
    *out_enabled = true;
}

static inline color_t VK_Entity_ApplyDotShading(color_t base,
                                                const vec3_t local_normal,
                                                const vec3_t shadedir)
{
    float d = DotProduct(local_normal, shadedir);
    if (d < 0.0f) {
        d *= 0.3f;
    }
    float scale = d + 1.0f;
    color_t out;
    out.r = (uint8_t)Q_clipf((float)base.r * scale, 0.0f, 255.0f);
    out.g = (uint8_t)Q_clipf((float)base.g * scale, 0.0f, 255.0f);
    out.b = (uint8_t)Q_clipf((float)base.b * scale, 0.0f, 255.0f);
    out.a = base.a;
    return out;
}

#if USE_MD5
typedef struct {
    int parent;
    uint32_t flags;
    uint32_t start_index;
    char name[VK_MD5_MAX_JOINTNAME];
    bool scale_pos;
} vk_md5_joint_info_t;

typedef struct {
    vec3_t pos;
    quat_t orient;
} vk_md5_base_joint_t;

static bool VK_MD5_ComputeNormals(vk_md5_mesh_t *mesh,
                                  const vk_md5_base_joint_t *base_skeleton)
{
    if (!mesh || !base_skeleton || !mesh->num_verts || !mesh->vertices ||
        !mesh->weights || !mesh->jointnums) {
        return true;
    }

    vec3_t *final_vertices = VK_Entity_CallocArray(mesh->num_verts,
                                                    sizeof(*final_vertices),
                                                    "MD5 bind-pose vertices");
    if (!final_vertices) {
        return false;
    }

    hash_map_t *position_normals = HashMap_Create(vec3_t, vec3_t, &HashVec3, NULL);
    HashMap_Reserve(position_normals, mesh->num_verts);

    for (uint32_t i = 0; i < mesh->num_verts; i++) {
        const vk_md5_vertex_t *vert = &mesh->vertices[i];
        for (uint32_t j = 0; j < vert->count; j++) {
            uint32_t weight_index = (uint32_t)vert->start + j;
            const vk_md5_weight_t *weight = &mesh->weights[weight_index];
            const vk_md5_base_joint_t *joint =
                &base_skeleton[mesh->jointnums[weight_index]];

            vec3_t weighted_position;
            Quat_RotatePoint(joint->orient, weight->pos, weighted_position);
            VectorAdd(joint->pos, weighted_position, weighted_position);
            VectorMA(final_vertices[i], weight->bias, weighted_position,
                     final_vertices[i]);
        }
    }

    for (uint32_t i = 0; i + 2 < mesh->num_indices; i += 3) {
        vec3_t d1, d2, normal;
        const vec3_t *p0 = &final_vertices[mesh->indices[i + 0]];
        const vec3_t *p1 = &final_vertices[mesh->indices[i + 1]];
        const vec3_t *p2 = &final_vertices[mesh->indices[i + 2]];

        VectorSubtract(*p2, *p0, d1);
        VectorSubtract(*p1, *p0, d2);
        VectorNormalize(d1);
        VectorNormalize(d2);
        CrossProduct(d1, d2, normal);
        VectorNormalize(normal);
        VectorScale(normal, acosf(Q_clipf(DotProduct(d1, d2), -1.0f, 1.0f)), normal);

        for (uint32_t j = 0; j < 3; j++) {
            vec3_t *position = &final_vertices[mesh->indices[i + j]];
            vec3_t *accumulated = HashMap_Lookup(vec3_t, position_normals,
                                                  position);
            if (accumulated) {
                VectorAdd(*accumulated, normal, *accumulated);
            } else {
                HashMap_Insert(position_normals, position, &normal);
            }
        }
    }

    uint32_t normal_count = HashMap_Size(position_normals);
    for (uint32_t i = 0; i < normal_count; i++) {
        vec3_t *normal = HashMap_GetValue(vec3_t, position_normals, i);
        VectorNormalize(*normal);
    }

    for (uint32_t i = 0; i < mesh->num_verts; i++) {
        vk_md5_vertex_t *vert = &mesh->vertices[i];
        VectorClear(vert->normal);
        vec3_t *normal = HashMap_Lookup(vec3_t, position_normals,
                                        &final_vertices[i]);
        if (!normal) {
            continue;
        }

        for (uint32_t j = 0; j < vert->count; j++) {
            uint32_t weight_index = (uint32_t)vert->start + j;
            const vk_md5_weight_t *weight = &mesh->weights[weight_index];
            const vk_md5_base_joint_t *joint =
                &base_skeleton[mesh->jointnums[weight_index]];
            quat_t inverse;
            vec3_t joint_normal;
            Quat_Conjugate(joint->orient, inverse);
            Quat_RotatePoint(inverse, *normal, joint_normal);
            VectorMA(vert->normal, weight->bias, joint_normal, vert->normal);
        }
    }

    HashMap_Destroy(position_normals);
    free(final_vertices);
    return true;
}

q_noreturn static void VK_MD5_ParseError(const char *text)
{
    Com_SetLastError(va("MD5 parse line %u: %s", com_linenum, text));
    longjmp(vk_md5_jmpbuf, -1);
}

q_noreturn static void VK_MD5_AllocationError(const char *what, bool overflow)
{
    char message[128];
    Q_snprintf(message, sizeof(message), overflow ?
               "%s allocation size overflow" :
               "out of memory allocating %s", what);
    VK_MD5_ParseError(message);
}

static void *VK_MD5_CallocArray(size_t count, size_t item_size, const char *what)
{
    size_t bytes = 0;
    if (!count || !item_size ||
        !VK_Entity_ArrayBytes(count, item_size, &bytes, what)) {
        VK_MD5_AllocationError(what, true);
    }

    void *memory = calloc(1, bytes);
    if (!memory) {
        VK_MD5_AllocationError(what, false);
    }

    return memory;
}

static void VK_MD5_ParseExpect(const char **buffer, const char *expect)
{
    char *token = COM_Parse(buffer);
    if (strcmp(token, expect)) {
        VK_MD5_ParseError(va("expected \"%s\", got \"%s\"", expect, Com_MakePrintable(token)));
    }
}

static float VK_MD5_ParseFloat(const char **buffer)
{
    char *token = COM_Parse(buffer);
    char *endptr = NULL;

    float v = strtof(token, &endptr);
    if (!endptr || endptr == token || *endptr) {
        VK_MD5_ParseError(va("expected float, got \"%s\"", Com_MakePrintable(token)));
    }
    return v;
}

static uint32_t VK_MD5_ParseUint(const char **buffer, uint32_t min_v, uint32_t max_v)
{
    char *token = COM_Parse(buffer);
    char *endptr = NULL;

    unsigned long v = strtoul(token, &endptr, 10);
    if (!endptr || endptr == token || *endptr) {
        VK_MD5_ParseError(va("expected uint, got \"%s\"", Com_MakePrintable(token)));
    }
    if (v < min_v || v > max_v) {
        VK_MD5_ParseError(va("value out of range: %lu", v));
    }
    return (uint32_t)v;
}

static int32_t VK_MD5_ParseInt(const char **buffer, int32_t min_v, int32_t max_v)
{
    char *token = COM_Parse(buffer);
    char *endptr = NULL;

    long v = strtol(token, &endptr, 10);
    if (!endptr || endptr == token || *endptr) {
        VK_MD5_ParseError(va("expected int, got \"%s\"", Com_MakePrintable(token)));
    }
    if (v < min_v || v > max_v) {
        VK_MD5_ParseError(va("value out of range: %ld", v));
    }
    return (int32_t)v;
}

static void VK_MD5_ParseVector(const char **buffer, vec3_t out_vec)
{
    VK_MD5_ParseExpect(buffer, "(");
    out_vec[0] = VK_MD5_ParseFloat(buffer);
    out_vec[1] = VK_MD5_ParseFloat(buffer);
    out_vec[2] = VK_MD5_ParseFloat(buffer);
    VK_MD5_ParseExpect(buffer, ")");
}

static void VK_MD5_Free(vk_md5_t *md5)
{
    if (!md5) {
        return;
    }

    VK_Entity_DestroyMd5GpuResources(md5);

    if (md5->meshes) {
        for (uint32_t i = 0; i < md5->num_meshes; i++) {
            vk_md5_mesh_t *mesh = &md5->meshes[i];
            free(mesh->vertices);
            free(mesh->tcoords);
            free(mesh->indices);
            free(mesh->weights);
            free(mesh->jointnums);
        }
    }

    free(md5->meshes);
    free(md5->skeleton_frames);
    free(md5->skins);
    memset(md5, 0, sizeof(*md5));
}

static bool VK_MD5_ParseMesh(vk_md5_t *out_md5, const char *source)
{
    if (!out_md5 || !source) {
        return false;
    }

    vk_md5_base_joint_t base_joints[VK_MD5_MAX_JOINTS];
    memset(base_joints, 0, sizeof(base_joints));

    vk_md5_t parsed = { 0 };
    const char *s = source;
    com_linenum = 1;

    if (setjmp(vk_md5_jmpbuf)) {
        VK_MD5_Free(&parsed);
        return false;
    }

    VK_MD5_ParseExpect(&s, "MD5Version");
    VK_MD5_ParseExpect(&s, "10");

    VK_MD5_ParseExpect(&s, "commandline");
    COM_SkipToken(&s);

    VK_MD5_ParseExpect(&s, "numJoints");
    parsed.num_joints = VK_MD5_ParseUint(&s, 1, VK_MD5_MAX_JOINTS);

    VK_MD5_ParseExpect(&s, "numMeshes");
    parsed.num_meshes = VK_MD5_ParseUint(&s, 1, VK_MD5_MAX_MESHES);

    VK_MD5_ParseExpect(&s, "joints");
    VK_MD5_ParseExpect(&s, "{");
    int q1_gun_joint = -1;
    int q1_axe_joint = -1;
    for (uint32_t i = 0; i < parsed.num_joints; i++) {
        const char *joint_name = COM_Parse(&s); // name
        if (joint_name) {
            if (!Q_stricmp(joint_name, "Gun")) {
                q1_gun_joint = (int)i;
            } else if (!Q_stricmp(joint_name, "Axe")) {
                q1_axe_joint = (int)i;
            }
        }
        COM_SkipToken(&s); // parent
        VK_MD5_ParseVector(&s, base_joints[i].pos);
        VK_MD5_ParseVector(&s, base_joints[i].orient);
        Quat_ComputeW(base_joints[i].orient);
    }
    VK_MD5_ParseExpect(&s, "}");

    parsed.meshes = VK_MD5_CallocArray(parsed.num_meshes, sizeof(*parsed.meshes),
                                       "MD5 meshes");

    for (uint32_t i = 0; i < parsed.num_meshes; i++) {
        vk_md5_mesh_t *mesh = &parsed.meshes[i];

        VK_MD5_ParseExpect(&s, "mesh");
        VK_MD5_ParseExpect(&s, "{");

        VK_MD5_ParseExpect(&s, "shader");
        const char *shader_token = COM_Parse(&s);
        if (shader_token && *shader_token) {
            char shader_name[MAX_QPATH];
            Q_strlcpy(shader_name, shader_token, sizeof(shader_name));
            FS_NormalizePath(shader_name);
            mesh->shader_image = VK_UI_RegisterImage(shader_name, IT_SKIN, IF_NONE);
        }

        VK_MD5_ParseExpect(&s, "numverts");
        mesh->num_verts = VK_MD5_ParseUint(&s, 0, VK_MD5_MAX_VERTICES);
        if (mesh->num_verts) {
            mesh->vertices = VK_MD5_CallocArray(mesh->num_verts,
                                                sizeof(*mesh->vertices),
                                                "MD5 vertices");
            mesh->tcoords = VK_MD5_CallocArray(mesh->num_verts,
                                               sizeof(*mesh->tcoords),
                                               "MD5 texture coordinates");
        }

        for (uint32_t v = 0; v < mesh->num_verts; v++) {
            VK_MD5_ParseExpect(&s, "vert");
            uint32_t vert_index = VK_MD5_ParseUint(&s, 0, mesh->num_verts - 1);

            VK_MD5_ParseExpect(&s, "(");
            mesh->tcoords[vert_index].st[0] = VK_MD5_ParseFloat(&s);
            mesh->tcoords[vert_index].st[1] = VK_MD5_ParseFloat(&s);
            VK_MD5_ParseExpect(&s, ")");

            mesh->vertices[vert_index].start = (uint16_t)VK_MD5_ParseUint(&s, 0, UINT16_MAX);
            mesh->vertices[vert_index].count = (uint16_t)VK_MD5_ParseUint(&s, 0, UINT16_MAX);
        }

        VK_MD5_ParseExpect(&s, "numtris");
        uint32_t num_tris = VK_MD5_ParseUint(&s, 0, VK_MD5_MAX_INDICES / 3);
        if (num_tris && !mesh->num_verts) {
            VK_MD5_ParseError("mesh has triangles but no vertices");
        }
        mesh->num_indices = num_tris * 3;
        if (mesh->num_indices) {
            mesh->indices = VK_MD5_CallocArray(mesh->num_indices,
                                               sizeof(*mesh->indices),
                                               "MD5 indices");
        }
        for (uint32_t t = 0; t < num_tris; t++) {
            VK_MD5_ParseExpect(&s, "tri");
            uint32_t tri_index = VK_MD5_ParseUint(&s, 0, num_tris - 1);
            for (int k = 0; k < 3; k++) {
                mesh->indices[tri_index * 3 + k] = (uint16_t)VK_MD5_ParseUint(&s, 0, mesh->num_verts ? mesh->num_verts - 1 : 0);
            }
        }

        VK_MD5_ParseExpect(&s, "numweights");
        mesh->num_weights = VK_MD5_ParseUint(&s, 0, VK_MD5_MAX_WEIGHTS);
        if (mesh->num_weights) {
            mesh->weights = VK_MD5_CallocArray(mesh->num_weights,
                                               sizeof(*mesh->weights),
                                               "MD5 weights");
            mesh->jointnums = VK_MD5_CallocArray(mesh->num_weights,
                                                 sizeof(*mesh->jointnums),
                                                 "MD5 weight joints");
        }
        for (uint32_t w = 0; w < mesh->num_weights; w++) {
            VK_MD5_ParseExpect(&s, "weight");
            uint32_t weight_index = VK_MD5_ParseUint(&s, 0, mesh->num_weights - 1);
            mesh->jointnums[weight_index] = (uint8_t)VK_MD5_ParseUint(&s, 0, parsed.num_joints - 1);
            mesh->weights[weight_index].bias = VK_MD5_ParseFloat(&s);
            VK_MD5_ParseVector(&s, mesh->weights[weight_index].pos);
        }

        VK_MD5_ParseExpect(&s, "}");

        for (uint32_t v = 0; v < mesh->num_verts; v++) {
            const vk_md5_vertex_t *vert = &mesh->vertices[v];
            if ((uint32_t)vert->start + (uint32_t)vert->count > mesh->num_weights) {
                VK_MD5_ParseError("invalid MD5 vertex weight span");
            }
        }
        if (!VK_MD5_ComputeNormals(mesh, base_joints)) {
            VK_MD5_ParseError("could not compute MD5 vertex normals");
        }

        /* REND-20: Shape-preserving load-time Phong subdivision for MD5 skeletal meshes */
        {
            int req_level = R_ModelSubdiv_GetLevel();
            if (req_level > 0 && mesh->num_verts >= 3u && mesh->num_indices >= 3u &&
                (mesh->num_indices % 3u) == 0u &&
                parsed.num_joints > 0u && parsed.num_joints <= 256u) {
                int level = req_level;
                while (level > 0) {
                    uint64_t est_tris = (uint64_t)(mesh->num_indices / 3u) << (2 * level);
                    uint64_t est_verts = (uint64_t)mesh->num_verts + est_tris * 3ULL;
                    uint64_t est_weights = (uint64_t)mesh->num_weights +
                                           (est_verts - (uint64_t)mesh->num_verts) * 4ULL;
                    if (est_verts <= UINT16_MAX &&
                        est_tris * 3ULL <= VK_MD5_MAX_INDICES &&
                        est_weights <= VK_MD5_MAX_WEIGHTS && est_weights <= UINT16_MAX) {
                        break;
                    }
                    level--;
                }
                if (level > 0) {
                    r_subdiv_vertex_t *in_v = calloc((size_t)mesh->num_verts, sizeof(*in_v));
                    uint32_t *in_i = malloc((size_t)mesh->num_indices * sizeof(*in_i));
                    if (in_v && in_i) {
                        for (uint32_t ii = 0; ii < mesh->num_indices; ii++)
                            in_i[ii] = (uint32_t)mesh->indices[ii];
                        for (uint32_t vi = 0; vi < mesh->num_verts; vi++) {
                            const vk_md5_vertex_t *mv = &mesh->vertices[vi];
                            vec3_t bp = { 0, 0, 0 };
                            uint16_t top_j[4] = { 0, 0, 0, 0 };
                            float top_w[4] = { 0, 0, 0, 0 };
                            for (uint32_t wi = 0; wi < mv->count; wi++) {
                                uint32_t widx = (uint32_t)mv->start + wi;
                                const vk_md5_weight_t *wt = &mesh->weights[widx];
                                uint8_t jn = mesh->jointnums[widx];
                                const vk_md5_base_joint_t *jt = &base_joints[jn];
                                vec3_t wv;
                                Quat_RotatePoint(jt->orient, wt->pos, wv);
                                VectorAdd(jt->pos, wv, wv);
                                VectorMA(bp, wt->bias, wv, bp);
                                int min_k = 0;
                                for (int k = 1; k < 4; k++)
                                    if (top_w[k] < top_w[min_k]) min_k = k;
                                if (wt->bias > top_w[min_k]) {
                                    top_w[min_k] = wt->bias;
                                    top_j[min_k] = (uint16_t)jn;
                                }
                            }
                            float wsum = top_w[0] + top_w[1] + top_w[2] + top_w[3];
                            if (wsum > 1e-6f) {
                                for (int k = 0; k < 4; k++) top_w[k] /= wsum;
                            } else {
                                top_w[0] = 1.0f;
                            }
                            VectorCopy(bp, in_v[vi].pos);
                            in_v[vi].uv[0] = mesh->tcoords[vi].st[0];
                            in_v[vi].uv[1] = mesh->tcoords[vi].st[1];
                            for (int k = 0; k < 4; k++) {
                                in_v[vi].joints[k] = top_j[k];
                                in_v[vi].weights[k] = top_w[k];
                            }
                        }
                        r_subdiv_mesh_t sm;
                        if (R_ModelSubdiv_Apply(in_v, mesh->num_verts, in_i,
                                                mesh->num_indices, level,
                                                R_ModelSubdiv_GetCreaseDegrees(), true, &sm) &&
                            sm.num_vertices <= UINT16_MAX && sm.num_indices <= VK_MD5_MAX_INDICES) {
                            uint32_t extra_weights = 0;
                            for (uint32_t vi = mesh->num_verts; vi < sm.num_vertices; vi++) {
                                uint32_t vw = 0;
                                for (int k = 0; k < 4; k++)
                                    if (sm.vertices[vi].weights[k] > 1e-5f) vw++;
                                extra_weights += (vw > 0u) ? vw : 1u;
                            }
                            uint32_t total_weights = mesh->num_weights + extra_weights;
                            if (total_weights <= VK_MD5_MAX_WEIGHTS && total_weights <= UINT16_MAX) {
                                vk_md5_vertex_t *nv = calloc(sm.num_vertices, sizeof(*nv));
                                vk_md5_tc_t     *nt = calloc(sm.num_vertices, sizeof(*nt));
                                uint16_t        *ni = calloc(sm.num_indices, sizeof(*ni));
                                vk_md5_weight_t *nw = calloc(total_weights, sizeof(*nw));
                                uint8_t         *nj = calloc(total_weights, sizeof(*nj));
                                if (nv && nt && ni && nw && nj) {
                                    memcpy(nv, mesh->vertices, (size_t)mesh->num_verts * sizeof(*nv));
                                    memcpy(nw, mesh->weights, (size_t)mesh->num_weights * sizeof(*nw));
                                    memcpy(nj, mesh->jointnums, (size_t)mesh->num_weights * sizeof(*nj));
                                    for (uint32_t vi = 0; vi < sm.num_vertices; vi++) {
                                        nt[vi].st[0] = sm.vertices[vi].uv[0];
                                        nt[vi].st[1] = sm.vertices[vi].uv[1];
                                    }
                                    for (uint32_t ii = 0; ii < sm.num_indices; ii++)
                                        ni[ii] = (uint16_t)sm.indices[ii];
                                    uint32_t wcur = mesh->num_weights;
                                    for (uint32_t vi = mesh->num_verts; vi < sm.num_vertices; vi++) {
                                        const r_subdiv_vertex_t *sv = &sm.vertices[vi];
                                        nv[vi].start = (uint16_t)wcur;
                                        uint16_t wcnt = 0;
                                        for (int k = 0; k < 4; k++) {
                                            if (sv->weights[k] <= 1e-5f)
                                                continue;
                                            uint16_t jn = (sv->joints[k] < (uint16_t)parsed.num_joints)
                                                ? sv->joints[k] : 0;
                                            const vk_md5_base_joint_t *jt = &base_joints[jn];
                                            vec3_t rel, jpos;
                                            quat_t invq;
                                            VectorSubtract(sv->pos, jt->pos, rel);
                                            Quat_Conjugate(jt->orient, invq);
                                            Quat_RotatePoint(invq, rel, jpos);
                                            nw[wcur].bias = sv->weights[k];
                                            VectorCopy(jpos, nw[wcur].pos);
                                            nj[wcur] = (uint8_t)jn;
                                            wcur++;
                                            wcnt++;
                                        }
                                        if (wcnt == 0u) {
                                            uint16_t jn = (sv->joints[0] < (uint16_t)parsed.num_joints)
                                                ? sv->joints[0] : 0;
                                            const vk_md5_base_joint_t *jt = &base_joints[jn];
                                            vec3_t rel, jpos;
                                            quat_t invq;
                                            VectorSubtract(sv->pos, jt->pos, rel);
                                            Quat_Conjugate(jt->orient, invq);
                                            Quat_RotatePoint(invq, rel, jpos);
                                            nw[wcur].bias = 1.0f;
                                            VectorCopy(jpos, nw[wcur].pos);
                                            nj[wcur] = (uint8_t)jn;
                                            wcur++;
                                            wcnt = 1u;
                                        }
                                        nv[vi].count = wcnt;
                                    }
                                    free(mesh->vertices);
                                    free(mesh->tcoords);
                                    free(mesh->indices);
                                    free(mesh->weights);
                                    free(mesh->jointnums);
                                    mesh->vertices = nv;
                                    mesh->tcoords = nt;
                                    mesh->indices = ni;
                                    mesh->weights = nw;
                                    mesh->jointnums = nj;
                                    mesh->num_verts = sm.num_vertices;
                                    mesh->num_indices = sm.num_indices;
                                    mesh->num_weights = wcur;
                                    VK_MD5_ComputeNormals(mesh, base_joints);
                                } else {
                                    free(nv); free(nt); free(ni); free(nw); free(nj);
                                }
                            }
                        }
                        R_ModelSubdiv_Free(&sm);
                    }
                    free(in_v);
                    free(in_i);
                }
            }
        }
    }

    /* Split Q1RE progs/player.md5mesh into Body (0), Gun (1), and Axe (2) submeshes
     * by dominant joint weight (>0.5 on "Gun"/"Axe") to match classic player.mdl submeshes. */
    if (Com_GameUsesQ1Runtime() && parsed.num_meshes == 1u &&
        (q1_gun_joint >= 0 || q1_axe_joint >= 0) && 3u <= VK_MD5_MAX_MESHES) {
        vk_md5_mesh_t *src = &parsed.meshes[0];
        if (src->num_verts > 0u && src->num_indices >= 3u && (src->num_indices % 3u) == 0u) {
            uint8_t *vcat = calloc((size_t)src->num_verts, 1);
            if (vcat) {
                for (uint32_t vi = 0; vi < src->num_verts; vi++) {
                    const vk_md5_vertex_t *mv = &src->vertices[vi];
                    float w_gun = 0.0f;
                    float w_axe = 0.0f;
                    for (uint32_t wi = 0; wi < mv->count; wi++) {
                        uint32_t idx = (uint32_t)mv->start + wi;
                        if (idx >= src->num_weights) {
                            break;
                        }
                        int jn = (int)src->jointnums[idx];
                        if (jn == q1_gun_joint) {
                            w_gun += src->weights[idx].bias;
                        } else if (jn == q1_axe_joint) {
                            w_axe += src->weights[idx].bias;
                        }
                    }
                    if (w_gun > 0.5f) {
                        vcat[vi] = 1;
                    } else if (w_axe > 0.5f) {
                        vcat[vi] = 2;
                    }
                }

                uint32_t tri_counts[3] = { 0, 0, 0 };
                uint32_t num_tris = src->num_indices / 3u;
                for (uint32_t ti = 0; ti < num_tris; ti++) {
                    uint8_t c0 = vcat[src->indices[ti * 3u + 0u]];
                    uint8_t c1 = vcat[src->indices[ti * 3u + 1u]];
                    uint8_t c2 = vcat[src->indices[ti * 3u + 2u]];
                    uint8_t b = (c0 == 1 && c1 == 1 && c2 == 1) ? 1 :
                                (c0 == 2 && c1 == 2 && c2 == 2) ? 2 : 0;
                    tri_counts[b]++;
                }

                if (tri_counts[0] > 0u && tri_counts[1] > 0u) {
                    uint32_t num_out = (tri_counts[2] > 0u) ? 3u : 2u;
                    vk_md5_mesh_t *split = VK_MD5_CallocArray(num_out, sizeof(*split),
                                                              "MD5 split weapon meshes");
                    uint32_t cur[3] = { 0, 0, 0 };

                    for (uint32_t m = 0; m < num_out; m++) {
                        vk_md5_mesh_t *dm = &split[m];
                        dm->shader_image = src->shader_image;
                        dm->num_verts = src->num_verts;
                        dm->num_weights = src->num_weights;
                        dm->num_indices = tri_counts[m] * 3u;

                        dm->vertices = VK_MD5_CallocArray(dm->num_verts, sizeof(*dm->vertices),
                                                          "MD5 split vertices");
                        memcpy(dm->vertices, src->vertices, (size_t)dm->num_verts * sizeof(*dm->vertices));
                        dm->tcoords = VK_MD5_CallocArray(dm->num_verts, sizeof(*dm->tcoords),
                                                         "MD5 split tcoords");
                        memcpy(dm->tcoords, src->tcoords, (size_t)dm->num_verts * sizeof(*dm->tcoords));
                        dm->weights = VK_MD5_CallocArray(dm->num_weights, sizeof(*dm->weights),
                                                         "MD5 split weights");
                        memcpy(dm->weights, src->weights, (size_t)dm->num_weights * sizeof(*dm->weights));
                        dm->jointnums = VK_MD5_CallocArray(dm->num_weights, sizeof(*dm->jointnums),
                                                           "MD5 split jointnums");
                        memcpy(dm->jointnums, src->jointnums, (size_t)dm->num_weights * sizeof(*dm->jointnums));
                        dm->indices = VK_MD5_CallocArray(dm->num_indices, sizeof(*dm->indices),
                                                         "MD5 split indices");
                    }

                    for (uint32_t ti = 0; ti < num_tris; ti++) {
                        uint16_t i0 = src->indices[ti * 3u + 0u];
                        uint16_t i1 = src->indices[ti * 3u + 1u];
                        uint16_t i2 = src->indices[ti * 3u + 2u];
                        uint8_t c0 = vcat[i0], c1 = vcat[i1], c2 = vcat[i2];
                        uint8_t b = (c0 == 1 && c1 == 1 && c2 == 1) ? 1 :
                                    (num_out > 2u && c0 == 2 && c1 == 2 && c2 == 2) ? 2 : 0;
                        split[b].indices[cur[b]++] = i0;
                        split[b].indices[cur[b]++] = i1;
                        split[b].indices[cur[b]++] = i2;
                    }

                    free(src->vertices);
                    free(src->tcoords);
                    free(src->indices);
                    free(src->weights);
                    free(src->jointnums);
                    free(parsed.meshes);
                    parsed.meshes = split;
                    parsed.num_meshes = num_out;
                }
                free(vcat);
            }
        }
    }

    parsed.loaded = true;
    *out_md5 = parsed;
    return true;
}

static void VK_MD5_BuildFrameSkeleton(const vk_md5_joint_info_t *joint_infos,
                                      const vk_md5_base_joint_t *base_frame,
                                      const float *frame_data,
                                      vk_md5_joint_t *out_skeleton,
                                      uint32_t num_joints)
{
    for (uint32_t i = 0; i < num_joints; i++) {
        vec3_t animated_pos;
        quat_t animated_orient;
        VectorCopy(base_frame[i].pos, animated_pos);
        Vector4Copy(base_frame[i].orient, animated_orient);

        int component_index = 0;
        uint32_t flags = joint_infos[i].flags;
        uint32_t start = joint_infos[i].start_index;

        if (flags & BIT(0))
            animated_pos[0] = frame_data[start + component_index++];
        if (flags & BIT(1))
            animated_pos[1] = frame_data[start + component_index++];
        if (flags & BIT(2))
            animated_pos[2] = frame_data[start + component_index++];
        if (flags & BIT(3))
            animated_orient[0] = frame_data[start + component_index++];
        if (flags & BIT(4))
            animated_orient[1] = frame_data[start + component_index++];
        if (flags & BIT(5))
            animated_orient[2] = frame_data[start + component_index++];

        Quat_ComputeW(animated_orient);

        vk_md5_joint_t *joint = &out_skeleton[i];
        if (joint_infos[i].scale_pos) {
            VectorScale(animated_pos, joint->scale, animated_pos);
        }

        if (joint_infos[i].parent < 0) {
            VectorCopy(animated_pos, joint->pos);
            Vector4Copy(animated_orient, joint->orient);
            Quat_ToAxis(joint->orient, joint->axis);
            continue;
        }

        const vk_md5_joint_t *parent = &out_skeleton[joint_infos[i].parent];
        vec3_t rotated_pos;
        Quat_RotatePoint(parent->orient, animated_pos, rotated_pos);
        VectorAdd(parent->pos, rotated_pos, joint->pos);

        Quat_MultiplyQuat(parent->orient, animated_orient, joint->orient);
        Quat_Normalize(joint->orient);
        Quat_ToAxis(joint->orient, joint->axis);
    }
}

static void VK_MD5_LoadScales(vk_md5_t *md5, const char *path, vk_md5_joint_info_t *joint_infos)
{
    if (!md5 || !path || !joint_infos) {
        return;
    }

    jsmn_parser parser;
    jsmntok_t tokens[4096];
    char *data = NULL;
    int len = FS_LoadFile(path, (void **)&data);
    if (!data) {
        if (len != Q_ERR(ENOENT)) {
            Com_EPrintf("Couldn't load %s: %s\n", path, Q_ErrorString(len));
        }
        return;
    }

    jsmn_init(&parser);
    int ret = jsmn_parse(&parser, data, (size_t)len, tokens, q_countof(tokens));
    if (ret < 0) {
        goto fail;
    }
    if (ret == 0) {
        goto skip;
    }

    const jsmntok_t *tok = &tokens[0];
    if (tok->type != JSMN_OBJECT) {
        goto fail;
    }

    const jsmntok_t *end = tokens + ret;
    tok++;

    while (tok < end) {
        if (tok->type != JSMN_STRING) {
            goto fail;
        }

        int joint_id = -1;
        const char *joint_name = data + tok->start;
        data[tok->end] = 0;
        for (uint32_t i = 0; i < md5->num_joints; i++) {
            if (!strcmp(joint_name, joint_infos[i].name)) {
                joint_id = (int)i;
                break;
            }
        }

        if (joint_id == -1) {
            Com_WPrintf("No such joint \"%s\" in %s\n", Com_MakePrintable(joint_name), path);
        }

        if (++tok == end || tok->type != JSMN_OBJECT) {
            goto fail;
        }

        int num_keys = tok->size;
        if (end - ++tok < num_keys * 2) {
            goto fail;
        }

        for (int i = 0; i < num_keys; i++) {
            const jsmntok_t *key = tok++;
            const jsmntok_t *val = tok++;
            if (key->type != JSMN_STRING || val->type != JSMN_PRIMITIVE) {
                goto fail;
            }

            if (joint_id == -1) {
                continue;
            }

            data[key->end] = 0;
            const char *key_text = data + key->start;
            if (!strcmp(key_text, "scale_positions")) {
                joint_infos[joint_id].scale_pos = data[val->start] == 't';
            } else {
                unsigned frame_id = Q_atoi(key_text);
                if (frame_id < md5->num_frames) {
                    md5->skeleton_frames[(size_t)frame_id * md5->num_joints + (uint32_t)joint_id].scale =
                        Q_atof(data + val->start);
                } else {
                    Com_WPrintf("No such frame %u in %s\n", frame_id, path);
                }
            }
        }
    }

skip:
    FS_FreeFile(data);
    return;

fail:
    Com_EPrintf("Couldn't load %s: Invalid JSON data\n", path);
    FS_FreeFile(data);
}

static bool VK_MD5_ParseAnim(vk_md5_t *md5, const char *source, const char *path)
{
    if (!md5 || !source) {
        return false;
    }

    vk_md5_joint_info_t joint_infos[VK_MD5_MAX_JOINTS];
    vk_md5_base_joint_t base_frame[VK_MD5_MAX_JOINTS];
    float anim_frame_data[VK_MD5_MAX_JOINTS * 6];
    memset(joint_infos, 0, sizeof(joint_infos));
    memset(base_frame, 0, sizeof(base_frame));
    memset(anim_frame_data, 0, sizeof(anim_frame_data));

    const char *s = source;
    com_linenum = 1;

    if (setjmp(vk_md5_jmpbuf)) {
        return false;
    }

    VK_MD5_ParseExpect(&s, "MD5Version");
    VK_MD5_ParseExpect(&s, "10");

    VK_MD5_ParseExpect(&s, "commandline");
    COM_SkipToken(&s);

    VK_MD5_ParseExpect(&s, "numFrames");
    md5->num_frames = VK_MD5_ParseUint(&s, 1, VK_MD5_MAX_FRAMES);

    VK_MD5_ParseExpect(&s, "numJoints");
    uint32_t num_joints = VK_MD5_ParseUint(&s, 1, VK_MD5_MAX_JOINTS);
    if (num_joints != md5->num_joints) {
        VK_MD5_ParseError("numJoints mismatch between mesh and animation");
    }

    VK_MD5_ParseExpect(&s, "frameRate");
    COM_SkipToken(&s);

    VK_MD5_ParseExpect(&s, "numAnimatedComponents");
    uint32_t num_animated_components = VK_MD5_ParseUint(&s, 0, md5->num_joints * 6);

    VK_MD5_ParseExpect(&s, "hierarchy");
    VK_MD5_ParseExpect(&s, "{");
    for (uint32_t i = 0; i < md5->num_joints; i++) {
        COM_ParseToken(&s, joint_infos[i].name, sizeof(joint_infos[i].name), PARSE_FLAG_NONE);
        joint_infos[i].parent = VK_MD5_ParseInt(&s, -1, (int32_t)md5->num_joints - 1);
        joint_infos[i].flags = VK_MD5_ParseUint(&s, 0, UINT32_MAX);
        joint_infos[i].start_index = VK_MD5_ParseUint(&s, 0, num_animated_components);
        joint_infos[i].scale_pos = false;

        int num_components = 0;
        for (int c = 0; c < 6; c++) {
            if (joint_infos[i].flags & BIT(c)) {
                num_components++;
            }
        }

        if (joint_infos[i].start_index + (uint32_t)num_components > num_animated_components) {
            VK_MD5_ParseError("invalid hierarchy animated component span");
        }
        if (joint_infos[i].parent >= (int)i) {
            VK_MD5_ParseError("invalid hierarchy parent ordering");
        }
    }
    VK_MD5_ParseExpect(&s, "}");

    VK_MD5_ParseExpect(&s, "bounds");
    VK_MD5_ParseExpect(&s, "{");
    for (uint32_t i = 0; i < md5->num_frames; i++) {
        vec3_t ignore_min;
        vec3_t ignore_max;
        VK_MD5_ParseVector(&s, ignore_min);
        VK_MD5_ParseVector(&s, ignore_max);
    }
    VK_MD5_ParseExpect(&s, "}");

    VK_MD5_ParseExpect(&s, "baseframe");
    VK_MD5_ParseExpect(&s, "{");
    for (uint32_t i = 0; i < md5->num_joints; i++) {
        VK_MD5_ParseVector(&s, base_frame[i].pos);
        VK_MD5_ParseVector(&s, base_frame[i].orient);
        Quat_ComputeW(base_frame[i].orient);
    }
    VK_MD5_ParseExpect(&s, "}");

    size_t skeleton_count = 0;
    if (!VK_Entity_ArrayBytes((size_t)md5->num_frames, (size_t)md5->num_joints,
                              &skeleton_count, "MD5 skeleton frames")) {
        VK_MD5_AllocationError("MD5 skeleton frames", true);
    }

    md5->skeleton_frames = VK_MD5_CallocArray(skeleton_count,
                                              sizeof(*md5->skeleton_frames),
                                              "MD5 skeleton frames");

    for (size_t i = 0; i < skeleton_count; i++) {
        md5->skeleton_frames[i].scale = 1.0f;
    }

    if (path && *path) {
        char scale_path[MAX_QPATH];
        if (COM_StripExtension(scale_path, path, sizeof(scale_path)) < sizeof(scale_path) &&
            Q_strlcat(scale_path, ".md5scale", sizeof(scale_path)) < sizeof(scale_path)) {
            VK_MD5_LoadScales(md5, scale_path, joint_infos);
        } else {
            Com_WPrintf("MD5 scale path too long: %s\n", scale_path);
        }
    }

    for (uint32_t frame = 0; frame < md5->num_frames; frame++) {
        VK_MD5_ParseExpect(&s, "frame");
        uint32_t frame_index = VK_MD5_ParseUint(&s, 0, md5->num_frames - 1);
        VK_MD5_ParseExpect(&s, "{");
        for (uint32_t i = 0; i < num_animated_components; i++) {
            anim_frame_data[i] = VK_MD5_ParseFloat(&s);
        }
        VK_MD5_ParseExpect(&s, "}");

        VK_MD5_BuildFrameSkeleton(joint_infos, base_frame, anim_frame_data,
                                  &md5->skeleton_frames[(size_t)frame_index * md5->num_joints],
                                  md5->num_joints);
    }
    return true;
}

static const vk_md2_t *VK_Entity_PrimaryAliasMesh(const vk_model_t *model)
{
    if (!model) {
        return NULL;
    }
    if (model->type == VK_MODEL_MD2) {
        return &model->md2;
    }
    if (model->type == VK_MODEL_MD3 && model->md3.num_meshes > 0 && model->md3.meshes) {
        return &model->md3.meshes[0];
    }
    return NULL;
}

static bool VK_Entity_VfsHasMd5Meshes(void)
{
    static uint64_t cached_gen = UINT64_MAX;
    static bool cached_has_md5 = false;
    const uint64_t gen = FS_GetGeneration();
    if (cached_gen != gen) {
        int count = 0;
        void **list = FS_ListFiles("models", ".md5mesh", FS_SEARCH_RECURSIVE, &count);
        bool has_any = (list != NULL && count > 0);
        if (list) {
            FS_FreeList(list);
        }
        if (!has_any) {
            count = 0;
            list = FS_ListFiles("progs", ".md5mesh", FS_SEARCH_RECURSIVE, &count);
            has_any = (list != NULL && count > 0);
            if (list) {
                FS_FreeList(list);
            }
        }
        cached_has_md5 = has_any;
        cached_gen = gen;
    }
    return cached_has_md5;
}

static bool VK_Entity_LoadMD5Replacement(vk_model_t *model)
{
    const vk_md2_t *base_mesh = VK_Entity_PrimaryAliasMesh(model);
    if (!base_mesh || !vk_md5_load || !vk_md5_load->integer) {
        return false;
    }
    if (!VK_Entity_VfsHasMd5Meshes()) {
        return false;
    }

    char model_name[MAX_QPATH];
    char base_path[MAX_QPATH];
    char mesh_path[MAX_QPATH];
    char anim_path[MAX_QPATH];
    bool q1_adjacent = false;

    /* Respect mod-vs-base searchpath precedence (#58): when the active mod ships
     * its own .mdl (e.g. Copper 1.17+), only allow MD5 replacement from FS_PATH_GAME
     * unless r_q1_md5 >= 2 explicitly forces base MD5s (with frame-count fallback). */
    unsigned md5_fs_flags = FS_PATH_ANY;
    if (Com_GameUsesQ1Runtime()) {
        cvar_t *q1_md5 = Cvar_FindVar("r_q1_md5");
        bool force_md5 = (q1_md5 && q1_md5->integer >= 2);
        if (!force_md5 && FS_FileExistsEx(model->name, FS_PATH_GAME)) {
            md5_fs_flags = FS_PATH_GAME;
        }
    }

    COM_SplitPath(model->name, model_name, sizeof(model_name), base_path, sizeof(base_path), true);
    if (Q_concat(mesh_path, sizeof(mesh_path), base_path, "md5/", model_name, ".md5mesh") >= sizeof(mesh_path) ||
        Q_concat(anim_path, sizeof(anim_path), base_path, "md5/", model_name, ".md5anim") >= sizeof(anim_path)) {
        return false;
    }

    if (!FS_FileExistsEx(mesh_path, md5_fs_flags) || !FS_FileExistsEx(anim_path, md5_fs_flags)) {
        if (!Com_GameUsesQ1Runtime()) {
            return false;
        }
        if (Q_concat(mesh_path, sizeof(mesh_path), base_path, model_name, ".md5mesh") >= sizeof(mesh_path) ||
            Q_concat(anim_path, sizeof(anim_path), base_path, model_name, ".md5anim") >= sizeof(anim_path)) {
            return false;
        }
        if (!FS_FileExistsEx(mesh_path, md5_fs_flags) || !FS_FileExistsEx(anim_path, md5_fs_flags)) {
            return false;
        }
        q1_adjacent = true;
    }

    char *mesh_data = NULL;
    char *anim_data = NULL;
    int mesh_len = FS_LoadFileEx(mesh_path, (void **)&mesh_data, md5_fs_flags, TAG_FILESYSTEM);
    if (!mesh_data || mesh_len < 0) {
        if (mesh_data) {
            FS_FreeFile(mesh_data);
        }
        return false;
    }

    int anim_len = FS_LoadFileEx(anim_path, (void **)&anim_data, md5_fs_flags, TAG_FILESYSTEM);
    if (!anim_data || anim_len < 0) {
        FS_FreeFile(mesh_data);
        if (anim_data) {
            FS_FreeFile(anim_data);
        }
        return false;
    }

    vk_md5_t parsed = { 0 };
    bool ok = VK_MD5_ParseMesh(&parsed, mesh_data) && VK_MD5_ParseAnim(&parsed, anim_data, anim_path);
    FS_FreeFile(mesh_data);
    FS_FreeFile(anim_data);

    if (!ok) {
        VK_MD5_Free(&parsed);
        return false;
    }

    if (base_mesh->num_frames && parsed.num_frames < base_mesh->num_frames) {
        Com_WPrintf("%s has fewer frames than %s (%u < %u); keeping original model\n",
                    anim_path, model->name, parsed.num_frames, base_mesh->num_frames);
        VK_MD5_Free(&parsed);
        return false;
    }

    qhandle_t *replacement_skins = NULL;
    uint32_t replacement_skin_count = 0;

    // Mirrors the GL renderer's MD5_LoadSkins: replacement skins live in an
    // "md5/" subdirectory next to the MD2 skin files they replace, or as
    // adjacent "<model>_<skin:02d>_00.lmp" files for Quake 1 Remaster MD5s.
    if (q1_adjacent && base_mesh->num_skins) {
        replacement_skins = VK_Entity_CallocArray(base_mesh->num_skins,
                                                  sizeof(*replacement_skins),
                                                  "Q1 MD5 replacement skins");
        if (!replacement_skins) {
            VK_MD5_Free(&parsed);
            return false;
        }

        replacement_skin_count = base_mesh->num_skins;
        for (uint32_t i = 0; i < replacement_skin_count; i++) {
            char lmp_path[MAX_QPATH];
            Q_snprintf(lmp_path, sizeof(lmp_path), "%s%s_%02u_00.lmp", base_path, model_name, i);
            byte *raw_lmp = NULL;
            int raw_len = FS_LoadFile(lmp_path, (void **)&raw_lmp);
            qhandle_t hnd = 0;
            if (raw_lmp && raw_len >= 8) {
                int w = 0, h = 0;
                byte *rgba = NULL;
                byte *glow_rgba = NULL;
                if (Q1_DecodeLmpSkin(raw_lmp, (size_t)raw_len, &w, &h, &rgba, &glow_rgba) == Q_ERR_SUCCESS && rgba) {
                    char regname[MAX_QPATH];
                    Q_snprintf(regname, sizeof(regname), "*q1md5_%s_s%u", model->name, i);
                    hnd = VK_UI_RegisterRawImage(regname, w, h, rgba, IT_SKIN, IF_REPEAT);
                    if (hnd && glow_rgba) {
                        VK_UI_AttachRawGlowmap(hnd, w, h, glow_rgba);
                    }
                    Z_Free(rgba);
                    if (glow_rgba) {
                        Z_Free(glow_rgba);
                    }
                }
            }
            if (raw_lmp) {
                FS_FreeFile(raw_lmp);
            }
            replacement_skins[i] = hnd ? hnd : (base_mesh->skins ? base_mesh->skins[i] : 0);
        }
    } else if (base_mesh->num_skins && base_mesh->skin_names) {
        replacement_skins = VK_Entity_CallocArray(base_mesh->num_skins,
                                                  sizeof(*replacement_skins),
                                                  "MD5 replacement skins");
        if (!replacement_skins) {
            VK_MD5_Free(&parsed);
            return false;
        }

        replacement_skin_count = base_mesh->num_skins;
        for (uint32_t i = 0; i < replacement_skin_count; i++) {
            char skin_name[MAX_QPATH];
            char skin_path[MAX_QPATH];

            COM_SplitPath(base_mesh->skin_names[i], skin_name, sizeof(skin_name),
                          skin_path, sizeof(skin_path), false);
            if (Q_strlcat(skin_path, "md5/", sizeof(skin_path)) < sizeof(skin_path) &&
                Q_strlcat(skin_path, skin_name, sizeof(skin_path)) < sizeof(skin_path)) {
                replacement_skins[i] = VK_UI_RegisterImage(skin_path, IT_SKIN, IF_NONE);
            }
        }
    }

    VK_MD5_Free(&model->md5);
    model->md5 = parsed;
    model->md5.loaded = true;
    model->md5.skins = replacement_skins;
    model->md5.num_skins = replacement_skin_count;

    Com_DPrintf("Vulkan MD5 replacement loaded for %s (%u meshes, %u joints, %u frames)\n",
                model->name, model->md5.num_meshes, model->md5.num_joints, model->md5.num_frames);
    return true;
}

static bool VK_Entity_EnsureTempSkeleton(uint32_t num_joints)
{
    if (num_joints <= vk_entity.temp_skeleton_capacity) {
        return true;
    }

    vk_md5_joint_t *new_skeleton = VK_Entity_ReallocArray(vk_entity.temp_skeleton,
                                                          num_joints,
                                                          sizeof(*new_skeleton),
                                                          "temporary MD5 skeleton");
    if (!new_skeleton) {
        return false;
    }

    vk_entity.temp_skeleton = new_skeleton;
    vk_entity.temp_skeleton_capacity = num_joints;
    return true;
}

static bool VK_Entity_EnsureTempMD5Vertices(uint32_t num_vertices)
{
    if (num_vertices <= vk_entity.temp_md5_vertex_capacity) {
        return true;
    }

    vk_vertex_t *new_vertices = VK_Entity_ReallocArray(
        vk_entity.temp_md5_vertices, num_vertices, sizeof(*new_vertices),
        "temporary MD5 vertices");
    if (!new_vertices) {
        return false;
    }

    vk_entity.temp_md5_vertices = new_vertices;
    vk_entity.temp_md5_vertex_capacity = num_vertices;
    return true;
}

static const vk_md5_joint_t *VK_Entity_LerpMD5Skeleton(const vk_md5_t *md5,
                                                        uint32_t oldframe, uint32_t frame,
                                                        float backlerp, float frontlerp)
{
    if (!md5 || !md5->skeleton_frames || !md5->num_joints || !md5->num_frames) {
        return NULL;
    }

    oldframe %= md5->num_frames;
    frame %= md5->num_frames;
    if (oldframe == frame) {
        return &md5->skeleton_frames[(size_t)frame * md5->num_joints];
    }

    if (!VK_Entity_EnsureTempSkeleton(md5->num_joints)) {
        return NULL;
    }

    const vk_md5_joint_t *skel_a = &md5->skeleton_frames[(size_t)oldframe * md5->num_joints];
    const vk_md5_joint_t *skel_b = &md5->skeleton_frames[(size_t)frame * md5->num_joints];
    vk_md5_joint_t *out = vk_entity.temp_skeleton;

    for (uint32_t i = 0; i < md5->num_joints; i++) {
        out[i].scale = skel_b[i].scale;
        LerpVector2(skel_a[i].pos, skel_b[i].pos, backlerp, frontlerp, out[i].pos);
        Quat_SLerp(skel_a[i].orient, skel_b[i].orient, backlerp, frontlerp, out[i].orient);
        Quat_ToAxis(out[i].orient, out[i].axis);
    }

    return out;
}

static bool VK_Entity_ShouldUseMD5(const entity_t *ent, const refdef_t *fd, const vk_model_t *model)
{
    if (!ent || !model || !model->md5.loaded || !vk_md5_use || !vk_md5_use->integer) {
        return false;
    }
    if (ent->flags & RF_NO_LOD) {
        return true;
    }
    if (!fd || !vk_md5_distance || vk_md5_distance->value <= 0.0f) {
        return true;
    }
    return Distance(ent->origin, fd->vieworg) <= vk_md5_distance->value;
}

static void VK_Entity_MD5Vertex(const vk_md5_mesh_t *mesh,
                                const vk_md5_joint_t *skeleton,
                                uint32_t num_joints,
                                uint32_t vertex_index,
                                vec3_t out_pos,
                                vec3_t out_normal)
{
    VectorClear(out_pos);
    if (out_normal) {
        VectorClear(out_normal);
    }
    if (!mesh || !skeleton || vertex_index >= mesh->num_verts) {
        return;
    }

    const vk_md5_vertex_t *vert = &mesh->vertices[vertex_index];
    for (uint32_t i = 0; i < vert->count; i++) {
        uint32_t weight_index = (uint32_t)vert->start + i;
        if (weight_index >= mesh->num_weights) {
            break;
        }

        uint32_t joint_index = mesh->jointnums[weight_index];
        if (joint_index >= num_joints) {
            continue;
        }

        const vk_md5_weight_t *weight = &mesh->weights[weight_index];
        const vk_md5_joint_t *joint = &skeleton[joint_index];

        vec3_t rotated;
        vec3_t weighted;
        VectorRotate(weight->pos, joint->axis, rotated);
        VectorMA(joint->pos, joint->scale, rotated, weighted);
        VectorMA(out_pos, weight->bias, weighted, out_pos);

        if (out_normal) {
            VectorRotate(vert->normal, joint->axis, rotated);
            VectorMA(out_normal, weight->bias, rotated, out_normal);
        }
    }
}

static bool VK_Entity_AddMD5(const entity_t *ent, const refdef_t *fd, const vk_model_t *model,
                             bool depth_hack, bool weapon_model)
{
    if (!ent || !model || !model->md5.loaded) {
        return true;
    }

    const vk_md5_t *md5 = &model->md5;
    if (!md5->num_meshes || !md5->num_joints || !md5->num_frames || !md5->meshes || !md5->skeleton_frames) {
        return true;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    const vk_md2_t *base_mesh = VK_Entity_PrimaryAliasMesh(model);
    uint32_t frame_count = (base_mesh && base_mesh->num_frames) ? base_mesh->num_frames : md5->num_frames;
    if (!VK_Entity_ResolveAnimationFrames(fd, frame_count, ent->frame, ent->oldframe,
                                          ent->backlerp,
                                          &frame, &oldframe, &backlerp, &frontlerp)) {
        return true;
    }

    const vk_md5_joint_t *skeleton = VK_Entity_LerpMD5Skeleton(md5, oldframe, frame, backlerp, frontlerp);
    if (!skeleton) {
        return false;
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    bool shell = (ent->flags & RF_SHELL_MASK) != 0;
    float shell_scale = shell ? VK_Entity_ShellScale(ent) : 0.0f;
    bool no_static_lighting = false;
    color_t color = shell ? VK_Entity_ShellColor(ent)
                          : VK_Entity_LitColor(ent, false, false,
                                               fd ? fd->time : 0.0f,
                                               fd ? fd->rdflags : 0,
                                               &no_static_lighting);
    uint32_t flags = (shell
        ? (VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW |
           VK_ENTITY_VERTEX_NO_DLIGHT | VK_ENTITY_VERTEX_BLOOM_SHELL)
         : VK_Entity_LightingFlags(ent, false)) | VK_ENTITY_VERTEX_INTENSITY;
    if (no_static_lighting) {
        flags |= VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
    }
    if (shell && depth_hack) {
        flags |= VK_ENTITY_VERTEX_BLOOM_DEPTHHACK;
    }
    const bool integrated_rim = !shell && VK_Entity_IsIntegratedRimlight(ent);
    const bool standalone_rim = !shell && (ent->flags & RF_RIMLIGHT) && !integrated_rim;
    if (standalone_rim) {
        flags |= VK_ENTITY_VERTEX_RIMLIGHT | VK_ENTITY_VERTEX_BLOOM_RIM;
    } else if (integrated_rim) {
        const uint32_t rim_slot = VK_Entity_AllocPlayerRimSlot(ent);
        flags |= VK_ENTITY_VERTEX_PLAYER_RIM |
                 ((rim_slot & VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_MASK) <<
                  VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_SHIFT);
    }
    const bool cpu_item_colorize = !shell && (ent->flags & RF_ITEM_COLORIZE) != 0;
    const float cpu_overlay_alpha = cpu_item_colorize
        ? (ent->rgba.a * (1.0f / 255.0f)) * VK_Entity_Alpha(ent) : 0.0f;
    const bool cpu_single_pass_colorize =
        cpu_item_colorize && !(ent->flags & RF_TRANSLUCENT) &&
        VK_Entity_Alpha(ent) >= 1.0f && cpu_overlay_alpha > 0.0f;
    if (cpu_single_pass_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE | VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    } else if (cpu_item_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    }
    const float cpu_col_p0 = cpu_single_pass_colorize
        ? (float)((uint32_t)ent->rgba.r | ((uint32_t)ent->rgba.g << 8)) : 0.0f;
    const float cpu_col_p1 = cpu_single_pass_colorize
        ? (float)((uint32_t)ent->rgba.b |
                  ((uint32_t)(uint8_t)Q_clipf(cpu_overlay_alpha * 255.0f + 0.5f, 0.0f, 255.0f) << 8))
        : 0.0f;
    vk_entity.current_cel_line_width =
        VK_Entity_CelShadingLineWidth(ent, fd);
    if (vk_entity.current_cel_line_width > 0.0f) {
        flags |= VK_ENTITY_VERTEX_CELSHADING;
    }
    qhandle_t preferred_skin = VK_Entity_SelectMD5Skin(ent, md5);

    for (uint32_t i = 0; i < md5->num_meshes; i++) {
        if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
            (i < 16u && (ent->hidden_mesh_mask & (1u << i)))) {
            continue;
        }
        const vk_md5_mesh_t *mesh = &md5->meshes[i];
        if (!mesh->num_indices || !mesh->vertices || !mesh->indices || !mesh->tcoords ||
            !mesh->weights || !mesh->jointnums) {
            continue;
        }
        if (!VK_Entity_EnsureTempMD5Vertices(mesh->num_verts)) {
            return false;
        }

        qhandle_t sub_skin = (i < ENTITY_MAX_SUBOBJ_SKINS) ? ent->subobj_skins[i] : 0;
        qhandle_t skin = sub_skin ? sub_skin : (preferred_skin ? preferred_skin : mesh->shader_image);
        VkDescriptorSet set = shell ? vk_entity.white_set : VK_Entity_SetForImage(skin);
        if (!set) {
            continue;
        }
        const bool has_glowmap = !shell && VK_UI_HasGlowmap(skin);
        // RF_TRANSLUCENT selects the GL blend path even at alpha 1.0 (rim and
        // brightskin copies commonly use that exact value).
        bool alpha = shell || (ent->flags & RF_TRANSLUCENT) ||
                     VK_Entity_Alpha(ent) < 1.0f;
        bool additive = alpha && (standalone_rim || (ent->flags & (RF_BRIGHTSKIN | RF_TRANS_ADDITIVE)));
        const uint32_t mesh_flags = flags |
            (has_glowmap ? VK_ENTITY_VERTEX_GLOWMAP : 0);
        uint32_t mesh_first_vertex = vk_entity.vertex_count;

        bool dotshade = false;
        vec3_t shadedir = { 0.0f, 0.0f, 1.0f };
        VK_Entity_SetupDotShading(ent, shell, &dotshade, shadedir);

        // Skin each unique mesh vertex once, then expand only the indexed
        // triangles into the transient draw stream. This keeps CPU skinning
        // proportional to vertex count instead of index count.
        for (uint32_t idx = 0; idx < mesh->num_verts; idx++) {
            vk_vertex_t *vertex = &vk_entity.temp_md5_vertices[idx];
            vec3_t local_pos, local_normal;
            VK_Entity_MD5Vertex(mesh, skeleton, md5->num_joints, idx,
                                local_pos, local_normal);
            if (shell) {
                VectorMA(local_pos, shell_scale, local_normal, local_pos);
            }
            VK_Entity_TransformPointWithTransform(&transform, local_pos,
                                                  vertex->pos);
            VK_Entity_TransformNormalWithTransform(&transform, local_normal,
                                                   vertex->normal);
            vertex->uv[0] = mesh->tcoords[idx].st[0];
            vertex->uv[1] = mesh->tcoords[idx].st[1];
            vertex->lm_uv[0] = cpu_col_p0;
            vertex->lm_uv[1] = cpu_col_p1;
            vertex->color = (dotshade && !cpu_single_pass_colorize)
                ? VK_Entity_ApplyDotShading(color, local_normal, shadedir).u32
                : color.u32;
            vertex->flags = mesh_flags;
        }

        // MD5 skinning above already produces one transformed vertex per
        // unique mesh vertex. Submit that result directly for ordinary meshes
        // instead of expanding each index back into a triangle-list vertex.
        // Colorize and outline stages intentionally retain their established
        // expanded ranges for exact reuse in follow-up passes.
        if (!(ent->flags & (RF_ITEM_COLORIZE | RF_OUTLINE)) && mesh->num_verts) {
            if (mesh->num_verts > UINT32_MAX - vk_entity.vertex_count ||
                mesh->num_indices > UINT32_MAX - vk_entity.index_count) {
                Com_SetLastError("Vulkan entity: indexed MD5 stream count overflow");
                return false;
            }
            if (!VK_Entity_EnsureVertexCapacity(vk_entity.vertex_count + mesh->num_verts) ||
                !VK_Entity_EnsureIndexCapacity(vk_entity.index_count + mesh->num_indices)) {
                return false;
            }

            const uint32_t first_vertex = vk_entity.vertex_count;
            const uint32_t first_index = vk_entity.index_count;
            size_t vertex_bytes = 0;
            if (!VK_Entity_ArrayBytes(mesh->num_verts,
                                      sizeof(*vk_entity.temp_md5_vertices),
                                      &vertex_bytes, "indexed MD5 vertices")) {
                return false;
            }
            memcpy(&vk_entity.vertices[first_vertex], vk_entity.temp_md5_vertices,
                   vertex_bytes);
            vk_entity.vertex_count += mesh->num_verts;

            const bool mirrored = (ent->flags & RF_MIRRORMODEL) != 0;
            for (uint32_t tri_idx = 0; tri_idx + 2 < mesh->num_indices; tri_idx += 3) {
                const uint32_t i0 = mesh->indices[tri_idx + 0];
                const uint32_t i1 = mesh->indices[tri_idx + 1];
                const uint32_t i2 = mesh->indices[tri_idx + 2];
                if (i0 >= mesh->num_verts || i1 >= mesh->num_verts ||
                    i2 >= mesh->num_verts) {
                    continue;
                }
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i0;
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)(mirrored ? i2 : i1);
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)(mirrored ? i1 : i2);
            }

            const uint32_t index_count = vk_entity.index_count - first_index;
            if (!index_count) {
                vk_entity.vertex_count = first_vertex;
                continue;
            }
            if (!VK_Entity_AppendIndexedBatch(first_vertex, mesh->num_verts,
                                              first_index, index_count, set,
                                              alpha, additive, false,
                                              depth_hack, weapon_model)) {
                return false;
            }
            continue;
        }

        for (uint32_t tri_idx = 0; tri_idx + 2 < mesh->num_indices; tri_idx += 3) {
            vk_vertex_t tri[3];
            bool valid_tri = true;

            for (uint32_t j = 0; j < 3; j++) {
                uint32_t idx = mesh->indices[tri_idx + j];
                if (idx >= mesh->num_verts) {
                    valid_tri = false;
                    break;
                }

                tri[j] = vk_entity.temp_md5_vertices[idx];
            }

            if (!valid_tri) {
                continue;
            }

            const int i1 = (ent->flags & RF_MIRRORMODEL) ? 2 : 1;
            const int i2 = (ent->flags & RF_MIRRORMODEL) ? 1 : 2;
            if (!VK_Entity_EmitTriBlend(&tri[0], &tri[i1], &tri[i2], set,
                                        alpha, additive, depth_hack,
                                        weapon_model)) {
                return false;
            }
        }

        uint32_t mesh_vertex_count = vk_entity.vertex_count - mesh_first_vertex;

        if (!cpu_single_pass_colorize && !shell && (ent->flags & RF_ITEM_COLORIZE) &&
            !VK_Entity_EmitItemColorizeOverlay(
                mesh_first_vertex, mesh_vertex_count,
                set, ent, depth_hack, weapon_model)) {
            return false;
        }
        if ((ent->flags & RF_OUTLINE) &&
            !VK_Entity_EmitOutline(
                mesh_first_vertex, mesh_vertex_count, ent, fd,
                depth_hack, weapon_model)) {
            return false;
        }
    }

    return true;
}

static bool VK_Entity_ShouldUseGpuMD5(const entity_t *ent,
                                      const vk_model_t *model)
{
    if (!ent || !model || !model->md5.loaded ||
        !vk_md5_gpu_skinning || !vk_md5_gpu_skinning->integer ||
        !vk_entity.gpu_md5_available ||
        !vk_entity.gpu_md5_weight_buffer ||
        VK_Debug_ShowTris(VK_DEBUG_SHOWTRIS_MESH) ||
        (ent->flags & (RF_OUTLINE | RF_MIRRORMODEL | RF_TRANS_ADDITIVE))) {
        return false;
    }
    const vk_md5_t *md5 = &model->md5;
    for (uint32_t i = 0; i < md5->num_meshes; i++) {
        if (!md5->meshes[i].gpu_ready) {
            return false;
        }
    }
    return md5->num_meshes > 0 && md5->num_joints > 0;
}

static bool VK_Entity_AddGpuMD5(const entity_t *ent, const refdef_t *fd,
                                const vk_model_t *model, bool depth_hack,
                                bool weapon_model,
                                uint32_t *out_palette_offset)
{
    if (out_palette_offset) {
        *out_palette_offset = UINT32_MAX;
    }
    const vk_md5_t *md5 = &model->md5;
    if (!md5->loaded || !md5->num_meshes || !md5->num_joints ||
        !md5->num_frames || !md5->meshes || !md5->skeleton_frames) {
        return false;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    const vk_md2_t *base_mesh = VK_Entity_PrimaryAliasMesh(model);
    const uint32_t frame_count = (base_mesh && base_mesh->num_frames)
        ? base_mesh->num_frames : md5->num_frames;
    if (!VK_Entity_ResolveAnimationFrames(fd, frame_count, ent->frame,
                                          ent->oldframe, ent->backlerp,
                                          &frame, &oldframe, &backlerp,
                                          &frontlerp)) {
        return true;
    }

    const vk_md5_joint_t *skeleton = VK_Entity_LerpMD5Skeleton(
        md5, oldframe, frame, backlerp, frontlerp);
    if (!skeleton || md5->num_joints > UINT32_MAX - vk_entity.md5_joint_count ||
        !VK_Entity_EnsureMd5JointCapacity(vk_entity.md5_joint_count +
                                           md5->num_joints)) {
        return false;
    }
    const uint32_t palette_offset = vk_entity.md5_joint_count;
    for (uint32_t i = 0; i < md5->num_joints; i++) {
        const vk_md5_joint_t *source = &skeleton[i];
        vk_md5_gpu_joint_t *joint = &vk_entity.md5_joints[palette_offset + i];
        memset(joint, 0, sizeof(*joint));
        VectorCopy(source->pos, joint->pos_scale);
        joint->pos_scale[3] = source->scale;
        for (uint32_t axis = 0; axis < 3; axis++) {
            VectorCopy(source->axis[axis], joint->axis[axis]);
        }
    }
    vk_entity.md5_joint_count += md5->num_joints;
    if (out_palette_offset) {
        *out_palette_offset = palette_offset;
    }

    const bool shell = (ent->flags & RF_SHELL_MASK) != 0;
    const float shell_scale = shell ? VK_Entity_ShellScale(ent) : 0.0f;
    const bool integrated_rim = !shell && VK_Entity_IsIntegratedRimlight(ent);
    const bool standalone_rim = !shell && (ent->flags & RF_RIMLIGHT) && !integrated_rim;
    const bool alpha = shell || (ent->flags & RF_TRANSLUCENT) ||
                       VK_Entity_Alpha(ent) < 1.0f;
    const bool additive = alpha &&
        (standalone_rim || (ent->flags & (RF_BRIGHTSKIN | RF_TRANS_ADDITIVE)));
    bool no_static_lighting = false;
    const color_t color = shell ? VK_Entity_ShellColor(ent)
                                : VK_Entity_LitColor(ent, false, false,
                                                     fd ? fd->time : 0.0f,
                                                     fd ? fd->rdflags : 0,
                                                     &no_static_lighting);
    uint32_t flags = (shell
        ? (VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW |
           VK_ENTITY_VERTEX_NO_DLIGHT | VK_ENTITY_VERTEX_BLOOM_SHELL)
         : VK_Entity_LightingFlags(ent, false)) | VK_ENTITY_VERTEX_INTENSITY;
    if (no_static_lighting) {
        flags |= VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
    }
    if (shell && depth_hack) {
        flags |= VK_ENTITY_VERTEX_BLOOM_DEPTHHACK;
    }
    if (standalone_rim) {
        flags |= VK_ENTITY_VERTEX_RIMLIGHT | VK_ENTITY_VERTEX_BLOOM_RIM;
    } else if (integrated_rim) {
        const uint32_t rim_slot = VK_Entity_AllocPlayerRimSlot(ent);
        flags |= VK_ENTITY_VERTEX_PLAYER_RIM |
                 ((rim_slot & VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_MASK) <<
                  VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_SHIFT);
    }
    const bool item_colorize = !shell && (ent->flags & RF_ITEM_COLORIZE) != 0;
    const float overlay_alpha = item_colorize
        ? (ent->rgba.a * (1.0f / 255.0f)) * VK_Entity_Alpha(ent) : 0.0f;
    const color_t overlay_color = COLOR_RGBA(
        ent->rgba.r, ent->rgba.g, ent->rgba.b,
        (uint8_t)Q_clipf(overlay_alpha * 255.0f + 0.5f, 0.0f, 255.0f));
    const bool single_pass_colorize = item_colorize && !alpha && overlay_alpha > 0.0f;
    if (single_pass_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE | VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    } else if (item_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    }
    bool dotshading = false;
    vec3_t shadedir = { 0.0f, 0.0f, 1.0f };
    if (!single_pass_colorize) {
        VK_Entity_SetupDotShading(ent, shell, &dotshading, shadedir);
    }
    if (dotshading) {
        flags |= VK_ENTITY_VERTEX_DOTSHADING;
    }
    vk_entity.current_cel_line_width =
        VK_Entity_CelShadingLineWidth(ent, fd);
    if (vk_entity.current_cel_line_width > 0.0f) {
        flags |= VK_ENTITY_VERTEX_CELSHADING;
    }
    qhandle_t preferred_skin = VK_Entity_SelectMD5Skin(ent, md5);
    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    for (uint32_t i = 0; i < md5->num_meshes; i++) {
        if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
            (i < 16u && (ent->hidden_mesh_mask & (1u << i)))) {
            continue;
        }
        const vk_md5_mesh_t *mesh = &md5->meshes[i];
        if (!mesh->gpu_ready || !mesh->num_verts || !mesh->num_indices) {
            return false;
        }
        qhandle_t sub_skin = (i < ENTITY_MAX_SUBOBJ_SKINS) ? ent->subobj_skins[i] : 0;
        qhandle_t skin = sub_skin ? sub_skin : (preferred_skin ? preferred_skin : mesh->shader_image);
        VkDescriptorSet set = shell ? vk_entity.white_set : VK_Entity_SetForImage(skin);
        if (!set) {
            continue;
        }
        uint32_t mesh_flags = flags;
        if (!shell && VK_UI_HasGlowmap(skin)) {
            mesh_flags |= VK_ENTITY_VERTEX_GLOWMAP;
        }

        const bool emit_second_pass = !single_pass_colorize && overlay_alpha > 0.0f;
        if (!VK_Entity_EnsureMd5InstanceCapacity(
                vk_entity.md5_instance_count + (emit_second_pass ? 2u : 1u))) {
            return false;
        }
        const uint32_t instance_index = vk_entity.md5_instance_count;
        vk_md5_gpu_instance_t *instance =
            &vk_entity.md5_instances[instance_index];
        memset(instance, 0, sizeof(*instance));
        VectorCopy(transform.origin, instance->origin);
        instance->joint_palette_offset = palette_offset;
        for (uint32_t axis = 0; axis < 3; axis++) {
            VectorCopy(transform.scaled_axis[axis], instance->scaled_axis[axis]);
            VectorScale(transform.axis[axis], transform.inv_scale[axis],
                        instance->normal_axis[axis]);
        }
        if (single_pass_colorize) {
            instance->shell[0] = ent->rgba.r * (1.0f / 255.0f);
            instance->shell[1] = ent->rgba.g * (1.0f / 255.0f);
            instance->shell[2] = ent->rgba.b * (1.0f / 255.0f);
            instance->shell[3] = overlay_alpha;
        } else {
            instance->shell[0] = shell_scale;
            if (dotshading) {
                instance->shell[1] = shadedir[0];
                instance->shell[2] = shadedir[1];
                instance->shell[3] = shadedir[2];
            }
        }
        instance->color = color.u32;
        instance->flags = mesh_flags;
        vk_entity.md5_instance_count++;

        if (!VK_Entity_AppendGpuMd5Batch(mesh, instance_index, set, alpha,
                                         additive, depth_hack, weapon_model,
                                         false, mesh_flags)) {
            return false;
        }

        if (emit_second_pass) {
            const uint32_t ov_index = vk_entity.md5_instance_count;
            vk_md5_gpu_instance_t *ov = &vk_entity.md5_instances[ov_index];
            *ov = vk_entity.md5_instances[instance_index];
            ov->color = overlay_color.u32;
            uint32_t ov_flags = (mesh_flags & ~(VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE |
                                                VK_ENTITY_VERTEX_LIGHTMAP |
                                                VK_ENTITY_VERTEX_GLOWMAP |
                                                VK_ENTITY_VERTEX_DOTSHADING |
                                                VK_ENTITY_VERTEX_CELSHADING)) |
                                VK_ENTITY_VERTEX_ITEM_COLORIZE |
                                VK_ENTITY_VERTEX_FULLBRIGHT |
                                VK_ENTITY_VERTEX_NO_SHADOW |
                                VK_ENTITY_VERTEX_NO_DLIGHT;
            ov->flags = ov_flags;
            vk_entity.md5_instance_count++;
            if (!VK_Entity_AppendGpuMd5Batch(mesh, ov_index, set, true, false,
                                             depth_hack, weapon_model, false,
                                             ov_flags)) {
                return false;
            }
        }
    }
    return true;
}
#endif

static void VK_Entity_FreeMd2Mesh(vk_md2_t *md2)
{
    if (!md2) {
        return;
    }
    VK_Entity_DestroyMd2GpuResources(md2);
    free(md2->positions);
    free(md2->normals);
    free(md2->frame_radii);
    free(md2->frame_bounds);
    free(md2->uv);
    free(md2->indices);
    free(md2->skins);
    free(md2->skin_names);
    free(md2->script_assets);
    md2->script_assets = NULL;
}

static void VK_Entity_FreeModel(vk_model_t *model)
{
    if (!model) {
        return;
    }
    if (model->type == VK_MODEL_SPRITE) {
        free(model->sprite.frames);
    } else if (model->type == VK_MODEL_MD2) {
        VK_Entity_FreeMd2Mesh(&model->md2);
    } else if (model->type == VK_MODEL_MD3) {
        if (model->md3.meshes) {
            for (uint32_t i = 0; i < model->md3.num_meshes; i++) {
                VK_Entity_FreeMd2Mesh(&model->md3.meshes[i]);
            }
            free(model->md3.meshes);
        }
        free(model->md3.frame_bounds);
    }
#if USE_MD5
    VK_Entity_DestroyMd5GpuResources(&model->md5);
    VK_MD5_Free(&model->md5);
#endif
    memset(model, 0, sizeof(*model));
}

static void VK_Entity_FreeAllModels(void)
{
    for (int i = 0; i < vk_entity.num_models; i++) {
        VK_Entity_FreeModel(&vk_entity.models[i]);
    }
    vk_entity.num_models = 0;
}

#define VK_ENTITY_STREAM_BUFFER_MIN_BYTES (64u * 1024u)

static bool VK_Entity_GrowStreamBuffer(size_t current, size_t needed,
                                       size_t *out_capacity)
{
    if (!out_capacity || !needed) {
        Com_SetLastError("Vulkan entity: invalid stream buffer capacity request");
        return false;
    }

    size_t capacity = current ? current : VK_ENTITY_STREAM_BUFFER_MIN_BYTES;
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

static vk_entity_frame_buffer_t *VK_Entity_CurrentFrameBuffer(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->frame_count ||
        vk_entity.ctx->current_frame >= vk_entity.ctx->frame_count) {
        return NULL;
    }
    return &vk_entity.frame_buffers[vk_entity.ctx->current_frame];
}

static void VK_Entity_DestroyBuffer(VkBuffer *buffer, VkDeviceMemory *memory,
                                    void **mapped)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VkDevice device = vk_entity.ctx->device;
    if (mapped) {
        *mapped = NULL;
    }
    if (buffer && *buffer) {
        VkBuffer handle = *buffer;
        vkDestroyBuffer(device, handle, NULL);
        VK_Alloc_FreeBuffer(vk_entity.ctx, handle);
        *buffer = VK_NULL_HANDLE;
    }
    if (memory) {
        *memory = VK_NULL_HANDLE;
    }
}

static void VK_Entity_DestroyBspGpuGeometry(void)
{
    VK_Entity_DestroyBuffer(&vk_entity.bmodel_gpu_vertex_buffer,
                            &vk_entity.bmodel_gpu_vertex_memory, NULL);
    free(vk_entity.bmodel_gpu_faces);
    free(vk_entity.bmodel_gpu_submeshes);
    free(vk_entity.bmodel_gpu_models);
    vk_entity.bmodel_gpu_bsp = NULL;
    vk_entity.bmodel_gpu_faces = NULL;
    vk_entity.bmodel_gpu_face_count = 0;
    vk_entity.bmodel_gpu_submeshes = NULL;
    vk_entity.bmodel_gpu_submesh_count = 0;
    vk_entity.bmodel_gpu_models = NULL;
    vk_entity.bmodel_gpu_model_count = 0;
    vk_entity.bmodel_gpu_vertex_count = 0;
    vk_entity.bmodel_gpu_ready = false;
    vk_entity.bmodel_gpu_failed = false;
}

static bool VK_Entity_CreateBuffer(size_t size, VkBufferUsageFlags usage,
                                   VkMemoryPropertyFlags properties,
                                   VkBuffer *out_buffer,
                                   VkDeviceMemory *out_memory,
                                   void **out_mapped,
                                   const char *what)
{
    if (!out_buffer || !out_memory || !size) {
        Com_SetLastError("Vulkan entity: invalid buffer request");
        return false;
    }
    *out_buffer = VK_NULL_HANDLE;
    *out_memory = VK_NULL_HANDLE;
    if (out_mapped) {
        *out_mapped = NULL;
    }

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_Entity_Check(vkCreateBuffer(vk_entity.ctx->device, &buffer_info, NULL,
                                        out_buffer), what)) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_entity.ctx, *out_buffer, properties,
                                    out_memory, out_mapped, what)) {
        VK_Entity_DestroyBuffer(out_buffer, out_memory, out_mapped);
        return false;
    }
    return true;
}

#define VK_ENTITY_UPLOAD_BATCH_STAGING_BYTES (16u * 1024u * 1024u)

typedef struct {
    const void *src;
    VkBuffer destination;
    size_t bytes;
    VkAccessFlags destination_access;
    VkPipelineStageFlags destination_stage;
} vk_entity_static_data_t;

static bool VK_Entity_FlushUploadBatch(void)
{
    if (!vk_entity.upload_batch_cmd || !vk_entity.upload_batch_count ||
        !vk_entity.ctx || !vk_entity.ctx->device) {
        vk_entity.upload_batch_used = 0;
        vk_entity.upload_batch_count = 0;
        return true;
    }
    vk_context_t *ctx = vk_entity.ctx;
    VkCommandBuffer cmd = vk_entity.upload_batch_cmd;
    vk_entity.upload_batch_cmd = VK_NULL_HANDLE;
    vk_entity.upload_batch_count = 0;
    vk_entity.upload_batch_used = 0;

    if (!VK_Entity_Check(vkEndCommandBuffer(cmd),
                         "vkEndCommandBuffer(entity batch upload)")) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
        return false;
    }
    if (!vk_entity.upload_batch_fence) {
        VkFenceCreateInfo fence_ci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        if (!VK_Entity_Check(vkCreateFence(ctx->device, &fence_ci, NULL,
                                           &vk_entity.upload_batch_fence),
                             "vkCreateFence(entity batch upload)")) {
            vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
            return false;
        }
    } else {
        (void)vkResetFences(ctx->device, 1, &vk_entity.upload_batch_fence);
    }

    const VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    bool ok = VK_Entity_Check(
        vkQueueSubmit(ctx->graphics_queue, 1, &submit_info, vk_entity.upload_batch_fence),
        "vkQueueSubmit(entity batch upload)");
    if (ok) {
        ok = VK_Entity_Check(
            vkWaitForFences(ctx->device, 1, &vk_entity.upload_batch_fence, VK_TRUE, UINT64_MAX),
            "vkWaitForFences(entity batch upload)");
    }
    vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
    return ok;
}

static bool VK_Entity_EnsureUploadBatchStaging(void)
{
    if (vk_entity.upload_batch_staging && vk_entity.upload_batch_mapped) {
        return true;
    }
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return false;
    }
    if (!VK_Entity_CreateBuffer(VK_ENTITY_UPLOAD_BATCH_STAGING_BYTES,
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                &vk_entity.upload_batch_staging,
                                &vk_entity.upload_batch_memory,
                                &vk_entity.upload_batch_mapped,
                                "vkCreateBuffer(entity batch staging)")) {
        return false;
    }
    vk_entity.upload_batch_size = VK_ENTITY_UPLOAD_BATCH_STAGING_BYTES;
    vk_entity.upload_batch_used = 0;
    return true;
}

static bool VK_Entity_CopyStaticBuffers(vk_entity_static_upload_t *uploads,
                                        uint32_t count)
{
    if (!uploads || !count || !vk_entity.ctx || !vk_entity.ctx->device) {
        return false;
    }

    vk_context_t *ctx = vk_entity.ctx;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    if (!VK_Entity_Check(vkAllocateCommandBuffers(ctx->device, &alloc_info, &cmd),
                         "vkAllocateCommandBuffers(entity static upload)")) {
        return false;
    }

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (!VK_Entity_Check(vkBeginCommandBuffer(cmd, &begin_info),
                         "vkBeginCommandBuffer(entity static upload)")) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
        return false;
    }

    VkBufferMemoryBarrier barriers[3] = { 0 };
    VkPipelineStageFlags destination_stages = 0;
    if (count > q_countof(barriers)) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
        Com_SetLastError("Vulkan entity: static upload barrier overflow");
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!uploads[i].destination || !uploads[i].staging || !uploads[i].bytes) {
            vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
            Com_SetLastError("Vulkan entity: invalid static upload range");
            return false;
        }
        const VkBufferCopy copy = { .size = uploads[i].bytes };
        vkCmdCopyBuffer(cmd, uploads[i].staging, uploads[i].destination, 1,
                        &copy);
        barriers[i] = (VkBufferMemoryBarrier) {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = uploads[i].destination_access,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = uploads[i].destination,
            .size = uploads[i].bytes,
        };
        destination_stages |= uploads[i].destination_stage;
    }
    if (!destination_stages) {
        destination_stages = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         destination_stages, 0, 0, NULL,
                         count, barriers, 0, NULL);

    if (!VK_Entity_Check(vkEndCommandBuffer(cmd),
                         "vkEndCommandBuffer(entity static upload)")) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
        return false;
    }

    if (!vk_entity.upload_batch_fence) {
        VkFenceCreateInfo fence_ci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        (void)vkCreateFence(ctx->device, &fence_ci, NULL, &vk_entity.upload_batch_fence);
    }
    const VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    bool completed = false;
    if (vk_entity.upload_batch_fence) {
        (void)vkResetFences(ctx->device, 1, &vk_entity.upload_batch_fence);
        const bool submitted = VK_Entity_Check(
            vkQueueSubmit(ctx->graphics_queue, 1, &submit_info, vk_entity.upload_batch_fence),
            "vkQueueSubmit(entity static upload)");
        completed = submitted && VK_Entity_Check(
            vkWaitForFences(ctx->device, 1, &vk_entity.upload_batch_fence, VK_TRUE, UINT64_MAX),
            "vkWaitForFences(entity static upload)");
    } else {
        const bool submitted = VK_Entity_Check(
            vkQueueSubmit(ctx->graphics_queue, 1, &submit_info, VK_NULL_HANDLE),
            "vkQueueSubmit(entity static upload)");
        completed = submitted && VK_Entity_Check(
            vkQueueWaitIdle(ctx->graphics_queue),
            "vkQueueWaitIdle(entity static upload)");
    }
    vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1, &cmd);
    return completed;
}

static bool VK_Entity_UploadStaticData(const vk_entity_static_data_t *items,
                                       uint32_t count)
{
    if (!items || !count || count > 3u || !vk_entity.ctx || !vk_entity.ctx->device) {
        return false;
    }

    VkDeviceSize total_aligned = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!items[i].src || !items[i].destination || !items[i].bytes) {
            return false;
        }
        VkDeviceSize aligned = ((VkDeviceSize)items[i].bytes + 15u) & ~(VkDeviceSize)15u;
        if (aligned > VK_ENTITY_UPLOAD_BATCH_STAGING_BYTES - total_aligned) {
            total_aligned = VK_ENTITY_UPLOAD_BATCH_STAGING_BYTES + 1u;
            break;
        }
        total_aligned += aligned;
    }

    if (vk_entity.registering &&
        total_aligned <= VK_ENTITY_UPLOAD_BATCH_STAGING_BYTES &&
        VK_Entity_EnsureUploadBatchStaging()) {
        if (vk_entity.upload_batch_used + total_aligned > vk_entity.upload_batch_size) {
            if (!VK_Entity_FlushUploadBatch()) {
                return false;
            }
        }
        if (!vk_entity.upload_batch_cmd) {
            VkCommandBufferAllocateInfo alloc_info = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                .commandPool = vk_entity.ctx->command_pool,
                .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                .commandBufferCount = 1,
            };
            if (!VK_Entity_Check(vkAllocateCommandBuffers(vk_entity.ctx->device, &alloc_info,
                                                          &vk_entity.upload_batch_cmd),
                                 "vkAllocateCommandBuffers(entity batch upload)")) {
                return false;
            }
            VkCommandBufferBeginInfo begin_info = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            };
            if (!VK_Entity_Check(vkBeginCommandBuffer(vk_entity.upload_batch_cmd, &begin_info),
                                 "vkBeginCommandBuffer(entity batch upload)")) {
                vkFreeCommandBuffers(vk_entity.ctx->device, vk_entity.ctx->command_pool,
                                     1, &vk_entity.upload_batch_cmd);
                vk_entity.upload_batch_cmd = VK_NULL_HANDLE;
                return false;
            }
        }

        VkBufferMemoryBarrier barriers[3] = { 0 };
        VkPipelineStageFlags dst_stages = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const VkDeviceSize offset = vk_entity.upload_batch_used;
            const VkDeviceSize aligned = ((VkDeviceSize)items[i].bytes + 15u) & ~(VkDeviceSize)15u;
            memcpy((byte *)vk_entity.upload_batch_mapped + offset, items[i].src, items[i].bytes);
            const VkBufferCopy copy = {
                .srcOffset = offset,
                .dstOffset = 0,
                .size = items[i].bytes,
            };
            vkCmdCopyBuffer(vk_entity.upload_batch_cmd, vk_entity.upload_batch_staging,
                            items[i].destination, 1, &copy);
            barriers[i] = (VkBufferMemoryBarrier) {
                .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = items[i].destination_access,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer = items[i].destination,
                .size = items[i].bytes,
            };
            dst_stages |= items[i].destination_stage;
            vk_entity.upload_batch_used += aligned;
        }
        if (!dst_stages) {
            dst_stages = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
        vkCmdPipelineBarrier(vk_entity.upload_batch_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             dst_stages, 0, 0, NULL, count, barriers, 0, NULL);
        vk_entity.upload_batch_count++;
        return true;
    }

    vk_entity_static_upload_t uploads[3] = { 0 };
    bool ok = true;
    for (uint32_t i = 0; i < count; ++i) {
        uploads[i].destination = items[i].destination;
        uploads[i].bytes = items[i].bytes;
        uploads[i].destination_access = items[i].destination_access;
        uploads[i].destination_stage = items[i].destination_stage;
        ok = VK_Entity_CreateBuffer(items[i].bytes,
                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &uploads[i].staging,
                                    &uploads[i].staging_memory,
                                    &uploads[i].staging_mapped,
                                    "vkCreateBuffer(entity static staging)");
        if (!ok) {
            break;
        }
        memcpy(uploads[i].staging_mapped, items[i].src, items[i].bytes);
    }
    if (ok) {
        ok = VK_Entity_CopyStaticBuffers(uploads, count);
    }
    for (uint32_t i = 0; i < count; ++i) {
        VK_Entity_DestroyBuffer(&uploads[i].staging, &uploads[i].staging_memory,
                                &uploads[i].staging_mapped);
    }
    return ok;
}

static void VK_Entity_DestroyMd2GpuResources(vk_md2_t *md2)
{
    if (!md2) {
        return;
    }
    VK_Entity_DestroyBuffer(&md2->gpu_frame_buffer, &md2->gpu_frame_memory,
                            NULL);
    VK_Entity_DestroyBuffer(&md2->gpu_uv_buffer, &md2->gpu_uv_memory, NULL);
    VK_Entity_DestroyBuffer(&md2->gpu_index_buffer, &md2->gpu_index_memory,
                            NULL);
    md2->gpu_ready = false;
}

static bool VK_Entity_CreateMd2GpuResources(vk_md2_t *md2)
{
    if (!md2 || !vk_md2_gpu_lerp || !vk_md2_gpu_lerp->integer ||
        !vk_entity.ctx || !vk_entity.ctx->device || !md2->positions ||
        !md2->normals || !md2->uv || !md2->indices || !md2->num_frames ||
        !md2->num_vertices || !md2->num_indices) {
        return true;
    }

    VK_Entity_DestroyMd2GpuResources(md2);
    if (md2->num_frames > SIZE_MAX / md2->num_vertices) {
        Com_SetLastError("Vulkan entity: GPU MD2 frame vertex count overflow");
        return false;
    }
    const size_t frame_vertex_count =
        (size_t)md2->num_frames * md2->num_vertices;
    size_t frame_bytes = 0;
    size_t uv_bytes = 0;
    size_t index_bytes = 0;
    if (!VK_Entity_ArrayBytes(frame_vertex_count,
                              sizeof(vk_md2_gpu_frame_vertex_t),
                              &frame_bytes, "GPU MD2 frame vertices") ||
        !VK_Entity_ArrayBytes(md2->num_vertices, sizeof(float) * 2,
                              &uv_bytes, "GPU MD2 UVs") ||
        !VK_Entity_ArrayBytes(md2->num_indices, sizeof(*md2->indices),
                              &index_bytes, "GPU MD2 indices")) {
        return false;
    }

    vk_md2_gpu_frame_vertex_t *frame_vertices = VK_Entity_CallocArray(
        frame_vertex_count, sizeof(*frame_vertices), "GPU MD2 frame vertices");
    if (!frame_vertices) {
        return false;
    }
    for (size_t i = 0; i < frame_vertex_count; i++) {
        size_t vector_offset = i * 3;
        memcpy(frame_vertices[i].pos, &md2->positions[vector_offset],
               sizeof(frame_vertices[i].pos));
        memcpy(frame_vertices[i].normal, &md2->normals[vector_offset],
               sizeof(frame_vertices[i].normal));
    }

    vk_entity_static_data_t items[3] = {
        {
            .src = frame_vertices,
            .bytes = frame_bytes,
            .destination_access = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
            .destination_stage = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        },
        {
            .src = md2->uv,
            .bytes = uv_bytes,
            .destination_access = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
            .destination_stage = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        },
        {
            .src = md2->indices,
            .bytes = index_bytes,
            .destination_access = VK_ACCESS_INDEX_READ_BIT,
            .destination_stage = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        },
    };
    VkBuffer *destination_buffers[3] = {
        &md2->gpu_frame_buffer,
        &md2->gpu_uv_buffer,
        &md2->gpu_index_buffer,
    };
    VkDeviceMemory *destination_memories[3] = {
        &md2->gpu_frame_memory,
        &md2->gpu_uv_memory,
        &md2->gpu_index_memory,
    };
    const VkBufferUsageFlags destination_usage[3] = {
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    };

    bool ok = true;
    for (uint32_t i = 0; i < q_countof(items); i++) {
        ok = VK_Entity_CreateBuffer(items[i].bytes, destination_usage[i],
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    destination_buffers[i],
                                    destination_memories[i], NULL,
                                    "vkCreateBuffer(static MD2)");
        if (!ok) {
            break;
        }
        items[i].destination = *destination_buffers[i];
    }
    if (ok) {
        ok = VK_Entity_UploadStaticData(items, q_countof(items));
    }
    free(frame_vertices);

    if (!ok) {
        (void)VK_Entity_FlushUploadBatch();
        VK_Entity_DestroyMd2GpuResources(md2);
        return false;
    }
    md2->gpu_ready = true;
    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY,
                          frame_bytes + uv_bytes + index_bytes);
    return true;
}

#if USE_MD5
static void VK_Entity_DestroyMd5GpuResources(vk_md5_t *md5)
{
    if (!md5 || !md5->meshes) {
        return;
    }
    for (uint32_t i = 0; i < md5->num_meshes; i++) {
        vk_md5_mesh_t *mesh = &md5->meshes[i];
        VK_Entity_DestroyBuffer(&mesh->gpu_vertex_buffer,
                                &mesh->gpu_vertex_memory, NULL);
        VK_Entity_DestroyBuffer(&mesh->gpu_index_buffer,
                                &mesh->gpu_index_memory, NULL);
        mesh->gpu_weight_offset = 0;
        mesh->gpu_ready = false;
    }
}

static bool VK_Entity_UploadMd5WeightBuffer(void)
{
    if (!vk_entity.md5_weight_count) {
        return true;
    }
    size_t bytes = 0;
    if (!VK_Entity_ArrayBytes(vk_entity.md5_weight_count,
                              sizeof(*vk_entity.md5_weights), &bytes,
                              "GPU MD5 weight buffer")) {
        return false;
    }

    VkBuffer new_buffer = VK_NULL_HANDLE;
    VkDeviceMemory new_memory = VK_NULL_HANDLE;
    bool ok = VK_Entity_CreateBuffer(
                  bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                      VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &new_buffer,
                  &new_memory, NULL, "vkCreateBuffer(static MD5 weights)");
    if (ok) {
        const vk_entity_static_data_t item = {
            .src = vk_entity.md5_weights,
            .destination = new_buffer,
            .bytes = bytes,
            .destination_access = VK_ACCESS_SHADER_READ_BIT,
            .destination_stage = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
        };
        ok = VK_Entity_UploadStaticData(&item, 1u);
    }
    if (!ok) {
        VK_Entity_DestroyBuffer(&new_buffer, &new_memory, NULL);
        return false;
    }

    if (vk_entity.gpu_md5_weight_buffer && vk_entity.ctx && vk_entity.ctx->device) {
        (void)VK_WaitForSubmittedFrames(vk_entity.ctx,
                                        "vkWaitForFences(md5 weight rebuild)");
    }
    VK_Entity_DestroyBuffer(&vk_entity.gpu_md5_weight_buffer,
                            &vk_entity.gpu_md5_weight_memory, NULL);
    vk_entity.gpu_md5_weight_buffer = new_buffer;
    vk_entity.gpu_md5_weight_memory = new_memory;
    vk_entity.gpu_md5_weight_buffer_bytes = bytes;
    vk_entity.md5_weights_dirty = false;
    for (uint32_t fi = 0; fi < VK_MAX_FRAMES_IN_FLIGHT; fi++) {
        vk_entity.frame_buffers[fi].md5_bound_weight_buffer = VK_NULL_HANDLE;
        vk_entity.frame_buffers[fi].md5_bound_weight_bytes = 0;
    }
    VK_Shadow_InvalidateMd5Descriptors();
    for (uint32_t fi = 0; fi < vk_entity.ctx->frame_count && fi < VK_MAX_FRAMES_IN_FLIGHT; fi++) {
        vk_entity_frame_buffer_t *f = &vk_entity.frame_buffers[fi];
        VkDescriptorSet set = vk_entity.gpu_md5_descriptor_sets[fi];
        if (!set || !f->instance_buffer || !f->md5_palette_capacity) {
            continue;
        }
        VkDescriptorBufferInfo weight_info = {
            .buffer = vk_entity.gpu_md5_weight_buffer,
            .range = vk_entity.gpu_md5_weight_buffer_bytes,
        };
        VkDescriptorBufferInfo palette_info = {
            .buffer = f->instance_buffer,
            .offset = f->md5_palette_offset,
            .range = f->md5_palette_capacity,
        };
        VkWriteDescriptorSet writes[2] = {
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &weight_info,
            },
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = set,
                .dstBinding = 1,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &palette_info,
            },
        };
        vkUpdateDescriptorSets(vk_entity.ctx->device, q_countof(writes), writes, 0, NULL);
        f->md5_bound_weight_buffer = vk_entity.gpu_md5_weight_buffer;
        f->md5_bound_weight_bytes = vk_entity.gpu_md5_weight_buffer_bytes;
        f->md5_bound_palette_buffer = f->instance_buffer;
        f->md5_bound_palette_offset = f->md5_palette_offset;
        f->md5_bound_palette_capacity = f->md5_palette_capacity;
    }
    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, bytes);
    return true;
}

static bool VK_Entity_CreateMd5GpuResources(vk_md5_t *md5)
{
    if (!md5 || !md5->loaded || !vk_md5_gpu_skinning ||
        !vk_md5_gpu_skinning->integer || !md5->meshes ||
        !md5->num_meshes || !vk_entity.ctx || !vk_entity.ctx->device) {
        return true;
    }

    VK_Entity_DestroyMd5GpuResources(md5);
    const uint32_t initial_weight_count = vk_entity.md5_weight_count;
    bool ok = true;
    for (uint32_t mesh_index = 0; mesh_index < md5->num_meshes && ok;
         mesh_index++) {
        vk_md5_mesh_t *mesh = &md5->meshes[mesh_index];
        if (!mesh->num_verts || !mesh->num_indices || !mesh->num_weights ||
            !mesh->vertices || !mesh->tcoords || !mesh->indices ||
            !mesh->weights || !mesh->jointnums ||
            mesh->num_weights > UINT32_MAX - vk_entity.md5_weight_count) {
            ok = false;
            break;
        }

        const uint32_t weight_offset = vk_entity.md5_weight_count;
        if (!VK_Entity_EnsureMd5WeightCapacity(weight_offset +
                                                mesh->num_weights)) {
            ok = false;
            break;
        }
        for (uint32_t i = 0; i < mesh->num_weights; i++) {
            vk_md5_gpu_weight_t *out = &vk_entity.md5_weights[weight_offset + i];
            const vk_md5_weight_t *in = &mesh->weights[i];
            out->pos_bias[0] = in->pos[0];
            out->pos_bias[1] = in->pos[1];
            out->pos_bias[2] = in->pos[2];
            out->pos_bias[3] = in->bias;
            out->joint_index = mesh->jointnums[i];
        }
        vk_entity.md5_weight_count += mesh->num_weights;
        mesh->gpu_weight_offset = weight_offset;

        size_t vertex_bytes = 0;
        size_t index_bytes = 0;
        vk_md5_gpu_vertex_t *vertices = NULL;
        if (!VK_Entity_ArrayBytes(mesh->num_verts, sizeof(*vertices),
                                  &vertex_bytes, "GPU MD5 vertices") ||
            !VK_Entity_ArrayBytes(mesh->num_indices, sizeof(*mesh->indices),
                                  &index_bytes, "GPU MD5 indices")) {
            ok = false;
            break;
        }
        vertices = VK_Entity_CallocArray(mesh->num_verts, sizeof(*vertices),
                                         "GPU MD5 vertices");
        if (!vertices) {
            ok = false;
            break;
        }
        for (uint32_t i = 0; i < mesh->num_verts; i++) {
            const vk_md5_vertex_t *source = &mesh->vertices[i];
            if (source->start > mesh->num_weights ||
                source->count > mesh->num_weights - source->start) {
                ok = false;
                break;
            }
            memcpy(vertices[i].normal, source->normal,
                   sizeof(vertices[i].normal));
            vertices[i].uv[0] = mesh->tcoords[i].st[0];
            vertices[i].uv[1] = mesh->tcoords[i].st[1];
            vertices[i].weight_offset = weight_offset + source->start;
            vertices[i].weight_count = source->count;
        }

        if (ok) {
            ok = VK_Entity_CreateBuffer(
                     vertex_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                     &mesh->gpu_vertex_buffer, &mesh->gpu_vertex_memory, NULL,
                     "vkCreateBuffer(static MD5 vertex)") &&
                 VK_Entity_CreateBuffer(
                     index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                     &mesh->gpu_index_buffer, &mesh->gpu_index_memory, NULL,
                     "vkCreateBuffer(static MD5 index)");
        }
        if (ok) {
            const vk_entity_static_data_t items[2] = {
                {
                    .src = vertices,
                    .destination = mesh->gpu_vertex_buffer,
                    .bytes = vertex_bytes,
                    .destination_access = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
                    .destination_stage = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                },
                {
                    .src = mesh->indices,
                    .destination = mesh->gpu_index_buffer,
                    .bytes = index_bytes,
                    .destination_access = VK_ACCESS_INDEX_READ_BIT,
                    .destination_stage = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                },
            };
            ok = VK_Entity_UploadStaticData(items, 2u);
        }
        free(vertices);
        if (ok) {
            mesh->gpu_ready = true;
            VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY,
                                  vertex_bytes + index_bytes);
        }
    }

    if (ok) {
        if (vk_entity.registering) {
            vk_entity.md5_weights_dirty = true;
        } else {
            ok = VK_Entity_UploadMd5WeightBuffer();
        }
    }
    if (!ok) {
        (void)VK_Entity_FlushUploadBatch();
        vk_entity.md5_weight_count = initial_weight_count;
        VK_Entity_DestroyMd5GpuResources(md5);
    }
    return ok;
}
#endif

static void VK_Entity_DestroyGeometryBuffer(vk_entity_frame_buffer_t *frame)
{
    if (!frame) {
        return;
    }
    VK_Entity_DestroyBuffer(&frame->geometry_staging_buffer,
                            &frame->geometry_staging_memory,
                            &frame->geometry_mapped);
    VK_Entity_DestroyBuffer(&frame->geometry_buffer,
                            &frame->geometry_memory, NULL);
    frame->geometry_buffer_bytes = 0;
    frame->geometry_vertex_capacity = 0;
    frame->geometry_index_offset = 0;
    frame->geometry_index_capacity = 0;
    frame->vertex_upload_bytes = 0;
    frame->index_upload_bytes = 0;
}

static bool VK_Entity_EnsureGeometryBuffer(vk_entity_frame_buffer_t *frame,
                                           size_t vertex_bytes,
                                           size_t index_bytes)
{
    if (!frame) {
        Com_SetLastError("Vulkan entity: active frame geometry buffer is unavailable");
        return false;
    }
    if (!vertex_bytes && !index_bytes) {
        return true;
    }

    size_t vertex_capacity = frame->geometry_vertex_capacity;
    size_t index_capacity = frame->geometry_index_capacity;
    if (vertex_bytes > vertex_capacity &&
        !VK_Entity_GrowStreamBuffer(vertex_capacity, vertex_bytes,
                                    &vertex_capacity)) {
        return false;
    }
    if (index_bytes > index_capacity &&
        !VK_Entity_GrowStreamBuffer(index_capacity, index_bytes,
                                    &index_capacity)) {
        return false;
    }

    // vkCmdBindIndexBuffer requires an index-aligned offset. The normal
    // geometric capacities are powers of two, but preserve correctness in the
    // overflow-path case where growth may select the exact requested byte size.
    size_t index_offset = vertex_capacity;
    if (index_offset & (sizeof(uint16_t) - 1)) {
        if (index_offset == SIZE_MAX) {
            Com_SetLastError("Vulkan entity: geometry index offset overflow");
            return false;
        }
        index_offset++;
    }
    if (index_capacity > SIZE_MAX - index_offset) {
        Com_SetLastError("Vulkan entity: geometry arena size overflow");
        return false;
    }
    const size_t capacity = index_offset + index_capacity;
    if (!capacity) {
        return true;
    }
    if (frame->geometry_buffer && frame->geometry_memory &&
        frame->geometry_staging_buffer && frame->geometry_staging_memory &&
        frame->geometry_mapped &&
        vertex_capacity == frame->geometry_vertex_capacity &&
        index_capacity == frame->geometry_index_capacity &&
        index_offset == frame->geometry_index_offset) {
        return true;
    }

    VK_Entity_DestroyGeometryBuffer(frame);

    if (!VK_Entity_CreateBuffer(capacity,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                &frame->geometry_buffer,
                                &frame->geometry_memory, NULL,
                                "vkCreateBuffer(entity geometry)")) {
        return false;
    }
    if (!VK_Entity_CreateBuffer(capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                &frame->geometry_staging_buffer,
                                &frame->geometry_staging_memory,
                                &frame->geometry_mapped,
                                "vkCreateBuffer(entity geometry staging)")) {
        VK_Entity_DestroyGeometryBuffer(frame);
        return false;
    }
    frame->geometry_buffer_bytes = capacity;
    frame->geometry_vertex_capacity = vertex_capacity;
    frame->geometry_index_offset = index_offset;
    frame->geometry_index_capacity = index_capacity;
    return true;
}

static void VK_Entity_DestroyInstanceBuffer(vk_entity_frame_buffer_t *frame)
{
    if (!frame) {
        return;
    }
    VK_Entity_DestroyBuffer(&frame->instance_staging_buffer,
                            &frame->instance_staging_memory,
                            &frame->instance_mapped);
    VK_Entity_DestroyBuffer(&frame->instance_buffer,
                            &frame->instance_memory, NULL);
    frame->instance_buffer_bytes = 0;
    frame->md2_instance_offset = 0;
    frame->md2_instance_capacity = 0;
    frame->md2_instance_upload_bytes = 0;
    frame->bmodel_instance_offset = 0;
    frame->bmodel_instance_capacity = 0;
    frame->bmodel_instance_upload_bytes = 0;
    frame->particle_instance_offset = 0;
    frame->particle_instance_capacity = 0;
    frame->particle_instance_upload_bytes = 0;
    frame->beam_instance_offset = 0;
    frame->beam_instance_capacity = 0;
    frame->beam_instance_upload_bytes = 0;
#if USE_MD5
    frame->md5_instance_offset = 0;
    frame->md5_instance_capacity = 0;
    frame->md5_instance_upload_bytes = 0;
    frame->md5_palette_offset = 0;
    frame->md5_palette_capacity = 0;
    frame->md5_palette_upload_bytes = 0;
#endif
}

static bool VK_Entity_AlignInstanceOffset(size_t offset, size_t alignment,
                                          size_t *aligned_offset)
{
    if (!alignment || !aligned_offset ||
        offset > SIZE_MAX - (alignment - 1)) {
        Com_SetLastError("Vulkan entity: instance arena alignment overflow");
        return false;
    }
    const size_t rounded = offset + alignment - 1;
    *aligned_offset = rounded - rounded % alignment;
    return true;
}

static bool VK_Entity_InstanceArenaAlignment(size_t *alignment)
{
    if (!alignment || !vk_entity.ctx || !vk_entity.ctx->physical_device) {
        Com_SetLastError("Vulkan entity: instance arena device is unavailable");
        return false;
    }

    if (!vk_entity.min_storage_buf_offset_align) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(vk_entity.ctx->physical_device, &properties);
        if (properties.limits.minStorageBufferOffsetAlignment > SIZE_MAX) {
            Com_SetLastError("Vulkan entity: storage-buffer alignment is unsupported");
            return false;
        }
        vk_entity.min_storage_buf_offset_align = max((size_t)16,
            (size_t)properties.limits.minStorageBufferOffsetAlignment);
    }
    *alignment = vk_entity.min_storage_buf_offset_align;
    return true;
}

static bool VK_Entity_InstanceArenaAppendRegion(size_t *cursor,
                                                size_t region_capacity,
                                                size_t alignment,
                                                size_t *region_offset)
{
    if (!cursor || !region_offset ||
        !VK_Entity_AlignInstanceOffset(*cursor, alignment, region_offset)) {
        return false;
    }
    if (region_capacity > SIZE_MAX - *region_offset) {
        Com_SetLastError("Vulkan entity: instance arena size overflow");
        return false;
    }
    *cursor = *region_offset + region_capacity;
    return true;
}

static bool VK_Entity_EnsureInstanceBuffer(vk_entity_frame_buffer_t *frame,
                                           size_t md2_bytes,
                                           size_t bmodel_bytes,
                                           size_t particle_bytes,
                                           size_t beam_bytes
#if USE_MD5
                                           , size_t md5_instance_bytes,
                                           size_t md5_palette_bytes
#endif
)
{
    if (!frame) {
        Com_SetLastError("Vulkan entity: active frame instance arena is unavailable");
        return false;
    }
    if (!md2_bytes && !bmodel_bytes && !particle_bytes && !beam_bytes
#if USE_MD5
        && !md5_instance_bytes && !md5_palette_bytes
#endif
    ) {
        return true;
    }

    size_t md2_capacity = frame->md2_instance_capacity;
    size_t bmodel_capacity = frame->bmodel_instance_capacity;
    size_t particle_capacity = frame->particle_instance_capacity;
    size_t beam_capacity = frame->beam_instance_capacity;
#if USE_MD5
    size_t md5_instance_capacity = frame->md5_instance_capacity;
    size_t md5_palette_capacity = frame->md5_palette_capacity;
#endif
    if ((md2_bytes > md2_capacity &&
         !VK_Entity_GrowStreamBuffer(md2_capacity, md2_bytes, &md2_capacity)) ||
        (bmodel_bytes > bmodel_capacity &&
         !VK_Entity_GrowStreamBuffer(bmodel_capacity, bmodel_bytes,
                                     &bmodel_capacity))
        || (particle_bytes > particle_capacity &&
            !VK_Entity_GrowStreamBuffer(particle_capacity, particle_bytes,
                                        &particle_capacity))
        || (beam_bytes > beam_capacity &&
            !VK_Entity_GrowStreamBuffer(beam_capacity, beam_bytes,
                                        &beam_capacity))
#if USE_MD5
        || (md5_instance_bytes > md5_instance_capacity &&
            !VK_Entity_GrowStreamBuffer(md5_instance_capacity,
                                        md5_instance_bytes,
                                        &md5_instance_capacity))
        || (md5_palette_bytes > md5_palette_capacity &&
            !VK_Entity_GrowStreamBuffer(md5_palette_capacity, md5_palette_bytes,
                                        &md5_palette_capacity))
#endif
    ) {
        return false;
    }

    size_t alignment = 0;
    size_t cursor = 0;
    size_t md2_offset = 0;
    size_t bmodel_offset = 0;
    size_t particle_offset = 0;
    size_t beam_offset = 0;
#if USE_MD5
    size_t md5_instance_offset = 0;
    size_t md5_palette_offset = 0;
#endif
    if (!VK_Entity_InstanceArenaAlignment(&alignment) ||
        !VK_Entity_InstanceArenaAppendRegion(&cursor, md2_capacity, alignment,
                                             &md2_offset) ||
        !VK_Entity_InstanceArenaAppendRegion(&cursor, bmodel_capacity, alignment,
                                             &bmodel_offset)
        || !VK_Entity_InstanceArenaAppendRegion(&cursor, particle_capacity,
                                                alignment, &particle_offset)
        || !VK_Entity_InstanceArenaAppendRegion(&cursor, beam_capacity,
                                                alignment, &beam_offset)
#if USE_MD5
        || !VK_Entity_InstanceArenaAppendRegion(&cursor, md5_instance_capacity,
                                                 alignment, &md5_instance_offset)
        || !VK_Entity_InstanceArenaAppendRegion(&cursor, md5_palette_capacity,
                                                 alignment, &md5_palette_offset)
#endif
    ) {
        return false;
    }

    if (frame->instance_buffer && frame->instance_memory &&
        frame->instance_staging_buffer && frame->instance_staging_memory &&
        frame->instance_mapped && cursor == frame->instance_buffer_bytes &&
        md2_capacity == frame->md2_instance_capacity &&
        bmodel_capacity == frame->bmodel_instance_capacity &&
        md2_offset == frame->md2_instance_offset &&
        bmodel_offset == frame->bmodel_instance_offset
        && particle_capacity == frame->particle_instance_capacity &&
        particle_offset == frame->particle_instance_offset
        && beam_capacity == frame->beam_instance_capacity &&
        beam_offset == frame->beam_instance_offset
#if USE_MD5
        && md5_instance_capacity == frame->md5_instance_capacity &&
        md5_palette_capacity == frame->md5_palette_capacity &&
        md5_instance_offset == frame->md5_instance_offset &&
        md5_palette_offset == frame->md5_palette_offset
#endif
    ) {
        return true;
    }

    VK_Entity_DestroyInstanceBuffer(frame);
    if (!VK_Entity_CreateBuffer(cursor,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                &frame->instance_buffer,
                                &frame->instance_memory, NULL,
                                "vkCreateBuffer(entity instance arena)")) {
        return false;
    }
    if (!VK_Entity_CreateBuffer(cursor, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                &frame->instance_staging_buffer,
                                &frame->instance_staging_memory,
                                &frame->instance_mapped,
                                "vkCreateBuffer(entity instance arena staging)")) {
        VK_Entity_DestroyInstanceBuffer(frame);
        return false;
    }
    frame->instance_buffer_bytes = cursor;
    frame->md2_instance_offset = md2_offset;
    frame->md2_instance_capacity = md2_capacity;
    frame->bmodel_instance_offset = bmodel_offset;
    frame->bmodel_instance_capacity = bmodel_capacity;
    frame->particle_instance_offset = particle_offset;
    frame->particle_instance_capacity = particle_capacity;
    frame->beam_instance_offset = beam_offset;
    frame->beam_instance_capacity = beam_capacity;
#if USE_MD5
    frame->md5_instance_offset = md5_instance_offset;
    frame->md5_instance_capacity = md5_instance_capacity;
    frame->md5_palette_offset = md5_palette_offset;
    frame->md5_palette_capacity = md5_palette_capacity;
#endif
    return true;
}

static bool VK_Entity_EnsureVertexCapacity(uint32_t needed)
{
    if (needed <= vk_entity.vertex_capacity) {
        return true;
    }

    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.vertex_capacity, needed, 4096, &cap,
                                "vertices")) {
        return false;
    }

    vk_vertex_t *new_buf = VK_Entity_ReallocArray(vk_entity.vertices, cap,
                                                  sizeof(*new_buf), "vertices");
    if (!new_buf) {
        return false;
    }
    vk_entity.vertices = new_buf;
    vk_entity.vertex_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureIndexCapacity(uint32_t needed)
{
    if (needed <= vk_entity.index_capacity) {
        return true;
    }

    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.index_capacity, needed, 12288, &cap,
                                "indices")) {
        return false;
    }

    uint16_t *new_buf = VK_Entity_ReallocArray(vk_entity.indices, cap,
                                               sizeof(*new_buf), "indices");
    if (!new_buf) {
        return false;
    }
    vk_entity.indices = new_buf;
    vk_entity.index_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureMd2InstanceCapacity(uint32_t needed)
{
    if (needed <= vk_entity.md2_instance_capacity) {
        return true;
    }

    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.md2_instance_capacity, needed, 256,
                                &cap, "GPU MD2 instances")) {
        return false;
    }

    vk_md2_gpu_instance_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.md2_instances, cap, sizeof(*new_buf), "GPU MD2 instances");
    if (!new_buf) {
        return false;
    }
    vk_entity.md2_instances = new_buf;
    vk_entity.md2_instance_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureBmodelInstanceCapacity(uint32_t needed)
{
    if (needed <= vk_entity.bmodel_instance_capacity) {
        return true;
    }

    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.bmodel_instance_capacity, needed,
                                256, &cap, "GPU BSP instances")) {
        return false;
    }

    vk_bmodel_gpu_instance_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.bmodel_instances, cap, sizeof(*new_buf), "GPU BSP instances");
    if (!new_buf) {
        return false;
    }
    vk_entity.bmodel_instances = new_buf;
    vk_entity.bmodel_instance_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureParticleInstanceCapacity(uint32_t needed)
{
    if (needed <= vk_entity.particle_instance_capacity) {
        return true;
    }

    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.particle_instance_capacity, needed,
                                1024, &cap, "GPU particle instances")) {
        return false;
    }

    vk_particle_gpu_instance_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.particle_instances, cap, sizeof(*new_buf),
        "GPU particle instances");
    if (!new_buf) {
        return false;
    }
    vk_entity.particle_instances = new_buf;
    vk_entity.particle_instance_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureBeamInstanceCapacity(uint32_t needed)
{
    if (needed <= vk_entity.beam_instance_capacity) {
        return true;
    }
    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.beam_instance_capacity, needed, 256,
                                &cap, "GPU beam instances")) {
        return false;
    }
    vk_beam_gpu_instance_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.beam_instances, cap, sizeof(*new_buf), "GPU beam instances");
    if (!new_buf) {
        return false;
    }
    vk_entity.beam_instances = new_buf;
    vk_entity.beam_instance_capacity = cap;
    return true;
}

#if USE_MD5
static bool VK_Entity_EnsureMd5InstanceCapacity(uint32_t needed)
{
    if (needed <= vk_entity.md5_instance_capacity) {
        return true;
    }
    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.md5_instance_capacity, needed, 128,
                                &cap, "GPU MD5 instances")) {
        return false;
    }
    vk_md5_gpu_instance_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.md5_instances, cap, sizeof(*new_buf), "GPU MD5 instances");
    if (!new_buf) {
        return false;
    }
    vk_entity.md5_instances = new_buf;
    vk_entity.md5_instance_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureMd5JointCapacity(uint32_t needed)
{
    if (needed <= vk_entity.md5_joint_capacity) {
        return true;
    }
    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.md5_joint_capacity, needed, 1024,
                                &cap, "GPU MD5 joints")) {
        return false;
    }
    vk_md5_gpu_joint_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.md5_joints, cap, sizeof(*new_buf), "GPU MD5 joints");
    if (!new_buf) {
        return false;
    }
    vk_entity.md5_joints = new_buf;
    vk_entity.md5_joint_capacity = cap;
    return true;
}

static bool VK_Entity_EnsureMd5WeightCapacity(uint32_t needed)
{
    if (needed <= vk_entity.md5_weight_capacity) {
        return true;
    }
    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.md5_weight_capacity, needed, 4096,
                                &cap, "GPU MD5 weights")) {
        return false;
    }
    vk_md5_gpu_weight_t *new_buf = VK_Entity_ReallocArray(
        vk_entity.md5_weights, cap, sizeof(*new_buf), "GPU MD5 weights");
    if (!new_buf) {
        return false;
    }
    vk_entity.md5_weights = new_buf;
    vk_entity.md5_weight_capacity = cap;
    return true;
}
#endif

static bool VK_Entity_EnsureBatchCapacity(uint32_t needed)
{
    if (needed <= vk_entity.batch_capacity) {
        return true;
    }

    uint32_t cap = 0;
    if (!VK_Entity_GrowCapacity(vk_entity.batch_capacity, needed, 512, &cap,
                                "batches")) {
        return false;
    }

    vk_batch_t *new_buf = VK_Entity_ReallocArray(vk_entity.batches, cap,
                                                 sizeof(*new_buf), "batches");
    if (!new_buf) {
        return false;
    }
    vk_entity.batches = new_buf;
    vk_entity.batch_capacity = cap;
    return true;
}

static VkDescriptorSet VK_Entity_SetForImage(qhandle_t handle)
{
    if (handle > 0) {
        VK_UI_TouchImageForStreaming(handle, 128.0f);
    }
    VkDescriptorSet set = VK_UI_GetDescriptorSetForImage(handle);
    return set ? set : vk_entity.white_set;
}

static bool VK_Entity_AppendIndexedBatch(uint32_t first_vertex,
                                         uint32_t vertex_count,
                                         uint32_t first_index,
                                         uint32_t index_count,
                                         VkDescriptorSet set,
                                         bool alpha, bool additive,
                                         bool alpha_depth_write,
                                         bool depth_hack, bool weapon_model)
{
    if (!set || !vertex_count || !index_count) {
        return true;
    }

    if (first_vertex > INT32_MAX) {
        Com_SetLastError("Vulkan entity: indexed batch vertex offset overflow");
        return false;
    }

    const uint32_t vertex_flags = first_vertex < vk_entity.vertex_count
        ? vk_entity.vertices[first_vertex].flags : 0;
    const bool celshading =
        (vertex_flags & VK_ENTITY_VERTEX_CELSHADING) != 0;
    const float cel_line_width = celshading
        ? vk_entity.current_cel_line_width : 0.0f;

    vk_batch_t *batch = (vk_entity.batch_count > 0)
        ? &vk_entity.batches[vk_entity.batch_count - 1]
        : NULL;
    uint32_t index_vertex_offset = 0;
    if (!batch || !batch->indexed || batch->set != set ||
        batch->alpha != alpha || batch->additive != additive ||
        batch->alpha_depth_write != alpha_depth_write || batch->mod2x ||
        batch->depth_hack != depth_hack || batch->weapon_model != weapon_model ||
        batch->flare || batch->occlusion ||
        batch->submit_phase != vk_entity.current_submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        batch->first_index > UINT32_MAX - batch->index_count ||
        batch->first_index + batch->index_count != first_index ||
        batch->first_vertex > UINT32_MAX - batch->vertex_count ||
        batch->first_vertex + batch->vertex_count != first_vertex ||
        first_vertex - batch->first_vertex > UINT16_MAX ||
        vertex_count > UINT16_MAX -
            (first_vertex - batch->first_vertex) + 1u ||
        ((batch->vertex_flags & VK_ENTITY_VERTEX_CELSHADING) !=
             (vertex_flags & VK_ENTITY_VERTEX_CELSHADING)) ||
        (celshading && batch->cel_line_width != cel_line_width)) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t){
            .first_vertex = first_vertex,
            .vertex_count = 0,
            .first_index = first_index,
            .index_count = 0,
            .set = set,
            .query_index = UINT32_MAX,
            .alpha = alpha,
            .additive = additive,
            .alpha_depth_write = alpha_depth_write,
            .depth_hack = depth_hack,
            .weapon_model = weapon_model,
            .indexed = true,
            .submit_phase = vk_entity.current_submit_phase,
            .vertex_flags = vertex_flags & VK_ENTITY_VERTEX_CELSHADING,
            .cel_line_width = cel_line_width,
        };
    }
    else {
        index_vertex_offset = first_vertex - batch->first_vertex;
    }

    // Each new indexed model writes local source indices. When compatible
    // adjacent models share a batch, rebase only the newly appended range so
    // it remains 16-bit relative to the batch's first vertex.
    if (index_vertex_offset) {
        if (first_index > vk_entity.index_count ||
            index_count > vk_entity.index_count - first_index) {
            Com_SetLastError("Vulkan entity: indexed batch range overflow");
            return false;
        }
        for (uint32_t i = 0; i < index_count; i++) {
            uint16_t *index = &vk_entity.indices[first_index + i];
            if (*index > UINT16_MAX - index_vertex_offset) {
                Com_SetLastError("Vulkan entity: 16-bit indexed batch overflow");
                return false;
            }
            *index = (uint16_t)(*index + index_vertex_offset);
        }
    }
    if (vertex_count > UINT32_MAX - batch->vertex_count ||
        index_count > UINT32_MAX - batch->index_count) {
        Com_SetLastError("Vulkan entity: indexed batch count overflow");
        return false;
    }
    batch->vertex_count += vertex_count;
    batch->index_count += index_count;
    VK_Entity_MarkCurrentSubmitPass(alpha, vertex_flags);
    VK_Entity_QueueIndexedShowTris(batch->first_vertex, first_index,
                                   index_count);
    return true;
}

static bool VK_Entity_AppendGpuMd2Batch(const vk_md2_t *md2,
                                        uint32_t frame, uint32_t oldframe,
                                        uint32_t instance_index,
                                        VkDescriptorSet set,
                                        bool alpha, bool additive,
                                        bool depth_hack, bool weapon_model,
                                        bool planar_shadow,
                                        uint32_t vertex_flags)
{
    if (!md2 || !md2->gpu_ready || !md2->num_vertices || !md2->num_indices ||
        !set) {
        return false;
    }

    const vk_entity_submit_phase_t submit_phase = planar_shadow
        ? VK_ENTITY_SUBMIT_OPAQUE : vk_entity.current_submit_phase;
    const float cel_line_width =
        (!planar_shadow && (vertex_flags & VK_ENTITY_VERTEX_CELSHADING) != 0)
            ? vk_entity.current_cel_line_width : 0.0f;

    vk_batch_t *batch = (vk_entity.batch_count > 0)
        ? &vk_entity.batches[vk_entity.batch_count - 1]
        : NULL;
    if (!batch || !batch->gpu_md2 || batch->gpu_md2_model != md2 ||
        batch->gpu_md2_frame != frame || batch->gpu_md2_oldframe != oldframe ||
        batch->set != set || batch->alpha != alpha ||
        batch->additive != additive || batch->depth_hack != depth_hack ||
        batch->weapon_model != weapon_model ||
        batch->planar_shadow != planar_shadow ||
        batch->flare || batch->occlusion ||
        batch->submit_phase != submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        batch->vertex_flags != vertex_flags ||
        batch->cel_line_width != cel_line_width ||
        batch->first_instance > UINT32_MAX - batch->instance_count ||
        batch->first_instance + batch->instance_count != instance_index) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t) {
            .vertex_count = md2->num_vertices,
            .index_count = md2->num_indices,
            .set = set,
            .query_index = UINT32_MAX,
            .alpha = alpha,
            .additive = additive,
            .depth_hack = depth_hack,
            .weapon_model = weapon_model,
            .planar_shadow = planar_shadow,
            .indexed = true,
            .gpu_md2 = true,
            .submit_phase = submit_phase,
            .vertex_flags = vertex_flags,
            .cel_line_width = cel_line_width,
            .gpu_md2_model = md2,
            .gpu_md2_frame = frame,
            .gpu_md2_oldframe = oldframe,
            .first_instance = instance_index,
        };
    }

    if (batch->instance_count == UINT32_MAX) {
        Com_SetLastError("Vulkan entity: GPU MD2 instance count overflow");
        return false;
    }
    batch->instance_count++;
    if (planar_shadow) {
        vk_entity.frame_submit_phase_mask |= BIT(VK_ENTITY_SUBMIT_OPAQUE);
        vk_entity.frame_submit_pass_masks[VK_ENTITY_SUBMIT_OPAQUE] |= (uint8_t)BIT(3);
    } else {
        VK_Entity_MarkCurrentSubmitPass(alpha, vertex_flags);
    }
    return true;
}

static bool VK_Entity_AppendGpuBmodelBatch(uint32_t first_vertex,
                                           uint32_t vertex_count,
                                           uint32_t instance_index,
                                           VkDescriptorSet set, bool alpha,
                                           bool additive, uint32_t vertex_flags)
{
    if (!vertex_count || !set) {
        return true;
    }

    vk_batch_t *batch = (vk_entity.batch_count > 0)
        ? &vk_entity.batches[vk_entity.batch_count - 1]
        : NULL;
    if (!batch || !batch->gpu_bmodel || batch->set != set ||
        batch->alpha != alpha || batch->additive != additive ||
        batch->depth_hack || batch->weapon_model || batch->flare ||
        batch->occlusion ||
        batch->submit_phase != vk_entity.current_submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        batch->vertex_flags != vertex_flags ||
        batch->first_instance != instance_index || batch->instance_count != 1 ||
        batch->first_vertex > UINT32_MAX - batch->vertex_count ||
        batch->first_vertex + batch->vertex_count != first_vertex) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t) {
            .first_vertex = first_vertex,
            .vertex_count = 0,
            .set = set,
            .query_index = UINT32_MAX,
            .alpha = alpha,
            .additive = additive,
            .gpu_bmodel = true,
            .submit_phase = vk_entity.current_submit_phase,
            .vertex_flags = vertex_flags,
            .first_instance = instance_index,
            .instance_count = 1,
        };
    }
    if (vertex_count > UINT32_MAX - batch->vertex_count) {
        Com_SetLastError("Vulkan entity: GPU BSP batch vertex count overflow");
        return false;
    }
    batch->vertex_count += vertex_count;
    VK_Entity_MarkCurrentSubmitPass(alpha, vertex_flags);
    return true;
}

static bool VK_Entity_AppendGpuParticleBatch(uint32_t instance_index,
                                             VkDescriptorSet set,
                                             bool additive)
{
    const uint32_t flags = VK_ENTITY_VERTEX_FULLBRIGHT |
        VK_ENTITY_VERTEX_NO_SHADOW | VK_ENTITY_VERTEX_NO_DLIGHT;
    if (!set) {
        return false;
    }

    vk_batch_t *batch = vk_entity.batch_count > 0
        ? &vk_entity.batches[vk_entity.batch_count - 1] : NULL;
    if (!batch || !batch->gpu_particle || batch->set != set ||
        !batch->alpha || batch->additive != additive || batch->depth_hack ||
        batch->weapon_model || batch->flare || batch->occlusion ||
        batch->submit_phase != vk_entity.current_submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        batch->vertex_flags != flags ||
        batch->first_instance > UINT32_MAX - batch->instance_count ||
        batch->first_instance + batch->instance_count != instance_index) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t) {
            .vertex_count = 3,
            .set = set,
            .query_index = UINT32_MAX,
            .alpha = true,
            .additive = additive,
            .gpu_particle = true,
            .submit_phase = vk_entity.current_submit_phase,
            .vertex_flags = flags,
            .first_instance = instance_index,
        };
    }
    if (batch->instance_count == UINT32_MAX) {
        Com_SetLastError("Vulkan entity: GPU particle instance count overflow");
        return false;
    }
    batch->instance_count++;
    VK_Entity_MarkCurrentSubmitPass(true, flags);
    return true;
}

static bool VK_Entity_AppendGpuBeamBatch(uint32_t instance_index,
                                         VkDescriptorSet set,
                                         bool depth_hack)
{
    const uint32_t flags = VK_ENTITY_VERTEX_FULLBRIGHT |
        VK_ENTITY_VERTEX_NO_SHADOW | VK_ENTITY_VERTEX_NO_DLIGHT |
        VK_ENTITY_VERTEX_BLOOM_SHELL;
    if (!set) {
        return false;
    }
    vk_batch_t *batch = vk_entity.batch_count > 0
        ? &vk_entity.batches[vk_entity.batch_count - 1] : NULL;
    if (!batch || !batch->gpu_beam || batch->set != set || !batch->alpha ||
        batch->additive || batch->depth_hack != depth_hack ||
        batch->weapon_model || batch->flare || batch->occlusion ||
        batch->submit_phase != vk_entity.current_submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        batch->vertex_flags != flags ||
        batch->first_instance > UINT32_MAX - batch->instance_count ||
        batch->first_instance + batch->instance_count != instance_index) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t) {
            .vertex_count = 6,
            .set = set,
            .query_index = UINT32_MAX,
            .alpha = true,
            .gpu_beam = true,
            .depth_hack = depth_hack,
            .submit_phase = vk_entity.current_submit_phase,
            .vertex_flags = flags,
            .first_instance = instance_index,
        };
    }
    if (batch->instance_count == UINT32_MAX) {
        Com_SetLastError("Vulkan entity: GPU beam instance count overflow");
        return false;
    }
    batch->instance_count++;
    VK_Entity_MarkCurrentSubmitPass(true, flags);
    return true;
}

static bool VK_Entity_CanCoalesceGpuBmodelBatches(const vk_batch_t *first,
                                                   const vk_batch_t *next)
{
    // Opaque, non-alpha-tested geometry is order-independent after depth
    // testing. Keep all blended and alpha-tested material paths in their
    // original per-entity order.
    return first && next && first->gpu_bmodel && next->gpu_bmodel &&
        !first->alpha && !next->alpha && !first->additive && !next->additive &&
        !(first->vertex_flags & VK_ENTITY_VERTEX_ALPHATEST) &&
        !(next->vertex_flags & VK_ENTITY_VERTEX_ALPHATEST) &&
        first->set == next->set &&
        first->submit_phase == next->submit_phase &&
        first->outline_stage == next->outline_stage &&
        first->vertex_flags == next->vertex_flags &&
        first->first_vertex == next->first_vertex &&
        first->vertex_count == next->vertex_count &&
        first->instance_count != UINT32_MAX &&
        first->first_instance <= UINT32_MAX - first->instance_count &&
        first->first_instance + first->instance_count == next->first_instance;
}

static uint32_t VK_Entity_BmodelBatchHash(const vk_batch_t *b)
{
    uint64_t h = VK_HandleU64(b->set);
    h ^= ((uint64_t)b->first_vertex << 32) | (uint64_t)b->vertex_count;
    h ^= ((uint64_t)b->vertex_flags << 16) ^ ((uint64_t)b->submit_phase << 8) ^ (uint64_t)b->outline_stage;
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return (uint32_t)h;
}

static void VK_Entity_CoalesceGpuBmodelBatches(void)
{
    // PERF-09: O(B) open-addressed hash table replacing the legacy O(B^2) scan,
    // retaining exact order-independent opaque GPU BSP coalescing semantics
    // with zero per-frame heap allocations.
    enum { BMODEL_HASH_SIZE = 2048u, BMODEL_HASH_MASK = BMODEL_HASH_SIZE - 1u };
    uint32_t hash_slots[BMODEL_HASH_SIZE];
    memset(hash_slots, 0, sizeof(hash_slots));

    uint32_t compact_count = 0;
    for (uint32_t source = 0; source < vk_entity.batch_count; source++) {
        const vk_batch_t *candidate = &vk_entity.batches[source];
        const bool eligible = candidate->gpu_bmodel && !candidate->alpha &&
            !candidate->additive && !(candidate->vertex_flags & VK_ENTITY_VERTEX_ALPHATEST);
        bool merged = false;

        if (eligible) {
            uint32_t slot = VK_Entity_BmodelBatchHash(candidate) & BMODEL_HASH_MASK;
            for (uint32_t probe = 0; probe < BMODEL_HASH_SIZE; ++probe) {
                uint32_t entry = hash_slots[slot];
                if (!entry) {
                    break;
                }
                vk_batch_t *existing = &vk_entity.batches[entry - 1u];
                if (VK_Entity_CanCoalesceGpuBmodelBatches(existing, candidate)) {
                    existing->instance_count++;
                    merged = true;
                    break;
                }
                slot = (slot + 1u) & BMODEL_HASH_MASK;
            }
        }

        if (!merged) {
            if (compact_count != source) {
                vk_entity.batches[compact_count] = *candidate;
            }
            if (eligible && compact_count < BMODEL_HASH_SIZE / 2u) {
                uint32_t slot = VK_Entity_BmodelBatchHash(candidate) & BMODEL_HASH_MASK;
                for (uint32_t probe = 0; probe < BMODEL_HASH_SIZE; ++probe) {
                    if (!hash_slots[slot]) {
                        hash_slots[slot] = compact_count + 1u;
                        break;
                    }
                    slot = (slot + 1u) & BMODEL_HASH_MASK;
                }
            }
            compact_count++;
        }
    }
    vk_entity.batch_count = compact_count;
}

static uint32_t VK_Entity_Md2BatchHash(const vk_batch_t *b)
{
    uint64_t h = (uint64_t)(uintptr_t)b->gpu_md2_model ^
                 (VK_HandleU64(b->set) * UINT64_C(0x9e3779b97f4a7c15));
    h ^= ((uint64_t)b->gpu_md2_frame << 40) ^ ((uint64_t)b->gpu_md2_oldframe << 20);
    h ^= ((uint64_t)b->vertex_flags << 8) ^ ((uint64_t)b->submit_phase << 2) ^
         (uint64_t)b->planar_shadow;
    uint32_t clw = 0;
    memcpy(&clw, &b->cel_line_width, sizeof(clw));
    h ^= ((uint64_t)clw << 32);
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return (uint32_t)h;
}

static bool VK_Entity_Md2BatchesCoalesceKeyEqual(const vk_batch_t *a,
                                                 const vk_batch_t *b)
{
    return a->gpu_md2_model == b->gpu_md2_model &&
           a->gpu_md2_frame == b->gpu_md2_frame &&
           a->gpu_md2_oldframe == b->gpu_md2_oldframe &&
           a->set == b->set &&
           a->submit_phase == b->submit_phase &&
           a->vertex_flags == b->vertex_flags &&
           a->planar_shadow == b->planar_shadow &&
           a->cel_line_width == b->cel_line_width;
}

static void VK_Entity_CoalesceGpuMd2Batches(void)
{
    const uint32_t batch_count = vk_entity.batch_count;
    if (vk_entity.md2_instance_count <= 1u || batch_count <= 1u) {
        return;
    }

    enum { INST_HASH_SIZE = 1024u, INST_HASH_MASK = INST_HASH_SIZE - 1u };
    uint32_t hash_slots[INST_HASH_SIZE];
    memset(hash_slots, 0, sizeof(hash_slots));

    int32_t stack_next[1024];
    int32_t stack_tail[1024];
    uint8_t stack_merged[1024];
    int32_t *group_next = stack_next;
    int32_t *group_tail = stack_tail;
    uint8_t *merged_into = stack_merged;
    int32_t *heap_next = NULL;
    int32_t *heap_tail = NULL;
    uint8_t *heap_merged = NULL;
    if (batch_count > q_countof(stack_next)) {
        heap_next = malloc((size_t)batch_count * sizeof(*heap_next));
        heap_tail = malloc((size_t)batch_count * sizeof(*heap_tail));
        heap_merged = calloc((size_t)batch_count, sizeof(*heap_merged));
        if (!heap_next || !heap_tail || !heap_merged) {
            free(heap_next);
            free(heap_tail);
            free(heap_merged);
            return;
        }
        group_next = heap_next;
        group_tail = heap_tail;
        merged_into = heap_merged;
    } else {
        memset(merged_into, 0, (size_t)batch_count * sizeof(*merged_into));
    }

    uint32_t distinct_groups = 0;
    uint32_t merge_count = 0;
    for (uint32_t i = 0; i < batch_count; ++i) {
        group_next[i] = -1;
        group_tail[i] = (int32_t)i;
        const vk_batch_t *b = &vk_entity.batches[i];
        const bool eligible = b->gpu_md2 && !b->depth_hack && !b->weapon_model &&
            !b->flare && !b->occlusion && b->outline_stage == VK_ENTITY_OUTLINE_NONE &&
            ((!b->alpha && !b->additive) || b->planar_shadow);
        if (!eligible) {
            continue;
        }
        uint32_t slot = VK_Entity_Md2BatchHash(b) & INST_HASH_MASK;
        bool found = false;
        for (uint32_t probe = 0; probe < INST_HASH_SIZE; ++probe) {
            uint32_t entry = hash_slots[slot];
            if (!entry) {
                break;
            }
            uint32_t head = entry - 1u;
            if (VK_Entity_Md2BatchesCoalesceKeyEqual(&vk_entity.batches[head], b)) {
                group_next[group_tail[head]] = (int32_t)i;
                group_tail[head] = (int32_t)i;
                merged_into[i] = 1u;
                merge_count++;
                found = true;
                break;
            }
            slot = (slot + 1u) & INST_HASH_MASK;
        }
        if (!found && distinct_groups < INST_HASH_SIZE / 2u) {
            hash_slots[slot] = i + 1u;
            distinct_groups++;
        }
    }

    if (merge_count > 0u) {
        if (vk_entity.md2_instances_scratch_capacity < vk_entity.md2_instance_count) {
            uint32_t cap = 0;
            if (VK_Entity_GrowCapacity(vk_entity.md2_instances_scratch_capacity,
                                       vk_entity.md2_instance_count, 256, &cap,
                                       "GPU MD2 instance scratch")) {
                vk_md2_gpu_instance_t *buf = VK_Entity_ReallocArray(
                    vk_entity.md2_instances_scratch, cap, sizeof(*buf),
                    "GPU MD2 instance scratch");
                if (buf) {
                    vk_entity.md2_instances_scratch = buf;
                    vk_entity.md2_instances_scratch_capacity = cap;
                }
            }
        }
        if (vk_entity.md2_instances_scratch_capacity >= vk_entity.md2_instance_count &&
            vk_entity.md2_instances_scratch) {
            vk_md2_gpu_instance_t *dst = vk_entity.md2_instances_scratch;
            const uint32_t src_count = vk_entity.md2_instance_count;
            uint32_t out_inst = 0;
            uint32_t out_batch = 0;
            for (uint32_t i = 0; i < batch_count; ++i) {
                if (merged_into[i]) {
                    continue;
                }
                vk_batch_t b = vk_entity.batches[i];
                if (b.gpu_md2) {
                    const uint32_t new_first = out_inst;
                    for (int32_t m = (int32_t)i; m >= 0; m = group_next[m]) {
                        const vk_batch_t *mb = &vk_entity.batches[(uint32_t)m];
                        if (mb->first_instance <= src_count &&
                            mb->instance_count <= src_count - mb->first_instance &&
                            mb->instance_count <= vk_entity.md2_instances_scratch_capacity - out_inst) {
                            memcpy(&dst[out_inst],
                                   &vk_entity.md2_instances[mb->first_instance],
                                   (size_t)mb->instance_count * sizeof(*dst));
                            out_inst += mb->instance_count;
                        }
                    }
                    b.first_instance = new_first;
                    b.instance_count = out_inst - new_first;
                }
                vk_entity.batches[out_batch++] = b;
            }
            vk_md2_gpu_instance_t *tmp_ptr = vk_entity.md2_instances;
            uint32_t tmp_cap = vk_entity.md2_instance_capacity;
            vk_entity.md2_instances = vk_entity.md2_instances_scratch;
            vk_entity.md2_instance_capacity = vk_entity.md2_instances_scratch_capacity;
            vk_entity.md2_instances_scratch = tmp_ptr;
            vk_entity.md2_instances_scratch_capacity = tmp_cap;
            vk_entity.md2_instance_count = out_inst;
            vk_entity.batch_count = out_batch;
        }
    }

    free(heap_next);
    free(heap_tail);
    free(heap_merged);
}

#if USE_MD5
static uint32_t VK_Entity_Md5BatchHash(const vk_batch_t *b)
{
    uint64_t h = (uint64_t)(uintptr_t)b->gpu_md5_mesh ^
                 (VK_HandleU64(b->set) * UINT64_C(0x9e3779b97f4a7c15));
    h ^= ((uint64_t)b->vertex_flags << 8) ^ ((uint64_t)b->submit_phase << 2) ^
         (uint64_t)b->planar_shadow;
    uint32_t clw = 0;
    memcpy(&clw, &b->cel_line_width, sizeof(clw));
    h ^= ((uint64_t)clw << 32);
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return (uint32_t)h;
}

static bool VK_Entity_Md5BatchesCoalesceKeyEqual(const vk_batch_t *a,
                                                 const vk_batch_t *b)
{
    return a->gpu_md5_mesh == b->gpu_md5_mesh &&
           a->set == b->set &&
           a->submit_phase == b->submit_phase &&
           a->vertex_flags == b->vertex_flags &&
           a->planar_shadow == b->planar_shadow &&
           a->cel_line_width == b->cel_line_width;
}

static void VK_Entity_CoalesceGpuMd5Batches(void)
{
    const uint32_t batch_count = vk_entity.batch_count;
    if (vk_entity.md5_instance_count <= 1u || batch_count <= 1u) {
        return;
    }

    enum { INST_HASH_SIZE = 1024u, INST_HASH_MASK = INST_HASH_SIZE - 1u };
    uint32_t hash_slots[INST_HASH_SIZE];
    memset(hash_slots, 0, sizeof(hash_slots));

    int32_t stack_next[1024];
    int32_t stack_tail[1024];
    uint8_t stack_merged[1024];
    int32_t *group_next = stack_next;
    int32_t *group_tail = stack_tail;
    uint8_t *merged_into = stack_merged;
    int32_t *heap_next = NULL;
    int32_t *heap_tail = NULL;
    uint8_t *heap_merged = NULL;
    if (batch_count > q_countof(stack_next)) {
        heap_next = malloc((size_t)batch_count * sizeof(*heap_next));
        heap_tail = malloc((size_t)batch_count * sizeof(*heap_tail));
        heap_merged = calloc((size_t)batch_count, sizeof(*heap_merged));
        if (!heap_next || !heap_tail || !heap_merged) {
            free(heap_next);
            free(heap_tail);
            free(heap_merged);
            return;
        }
        group_next = heap_next;
        group_tail = heap_tail;
        merged_into = heap_merged;
    } else {
        memset(merged_into, 0, (size_t)batch_count * sizeof(*merged_into));
    }

    uint32_t distinct_groups = 0;
    uint32_t merge_count = 0;
    for (uint32_t i = 0; i < batch_count; ++i) {
        group_next[i] = -1;
        group_tail[i] = (int32_t)i;
        const vk_batch_t *b = &vk_entity.batches[i];
        const bool eligible = b->gpu_md5 && !b->depth_hack && !b->weapon_model &&
            !b->flare && !b->occlusion && b->outline_stage == VK_ENTITY_OUTLINE_NONE &&
            ((!b->alpha && !b->additive) || b->planar_shadow);
        if (!eligible) {
            continue;
        }
        uint32_t slot = VK_Entity_Md5BatchHash(b) & INST_HASH_MASK;
        bool found = false;
        for (uint32_t probe = 0; probe < INST_HASH_SIZE; ++probe) {
            uint32_t entry = hash_slots[slot];
            if (!entry) {
                break;
            }
            uint32_t head = entry - 1u;
            if (VK_Entity_Md5BatchesCoalesceKeyEqual(&vk_entity.batches[head], b)) {
                group_next[group_tail[head]] = (int32_t)i;
                group_tail[head] = (int32_t)i;
                merged_into[i] = 1u;
                merge_count++;
                found = true;
                break;
            }
            slot = (slot + 1u) & INST_HASH_MASK;
        }
        if (!found && distinct_groups < INST_HASH_SIZE / 2u) {
            hash_slots[slot] = i + 1u;
            distinct_groups++;
        }
    }

    if (merge_count > 0u) {
        if (vk_entity.md5_instances_scratch_capacity < vk_entity.md5_instance_count) {
            uint32_t cap = 0;
            if (VK_Entity_GrowCapacity(vk_entity.md5_instances_scratch_capacity,
                                       vk_entity.md5_instance_count, 128, &cap,
                                       "GPU MD5 instance scratch")) {
                vk_md5_gpu_instance_t *buf = VK_Entity_ReallocArray(
                    vk_entity.md5_instances_scratch, cap, sizeof(*buf),
                    "GPU MD5 instance scratch");
                if (buf) {
                    vk_entity.md5_instances_scratch = buf;
                    vk_entity.md5_instances_scratch_capacity = cap;
                }
            }
        }
        if (vk_entity.md5_instances_scratch_capacity >= vk_entity.md5_instance_count &&
            vk_entity.md5_instances_scratch) {
            vk_md5_gpu_instance_t *dst = vk_entity.md5_instances_scratch;
            const uint32_t src_count = vk_entity.md5_instance_count;
            uint32_t out_inst = 0;
            uint32_t out_batch = 0;
            for (uint32_t i = 0; i < batch_count; ++i) {
                if (merged_into[i]) {
                    continue;
                }
                vk_batch_t b = vk_entity.batches[i];
                if (b.gpu_md5) {
                    const uint32_t new_first = out_inst;
                    for (int32_t m = (int32_t)i; m >= 0; m = group_next[m]) {
                        const vk_batch_t *mb = &vk_entity.batches[(uint32_t)m];
                        if (mb->first_instance <= src_count &&
                            mb->instance_count <= src_count - mb->first_instance &&
                            mb->instance_count <= vk_entity.md5_instances_scratch_capacity - out_inst) {
                            memcpy(&dst[out_inst],
                                   &vk_entity.md5_instances[mb->first_instance],
                                   (size_t)mb->instance_count * sizeof(*dst));
                            out_inst += mb->instance_count;
                        }
                    }
                    b.first_instance = new_first;
                    b.instance_count = out_inst - new_first;
                }
                vk_entity.batches[out_batch++] = b;
            }
            vk_md5_gpu_instance_t *tmp_ptr = vk_entity.md5_instances;
            uint32_t tmp_cap = vk_entity.md5_instance_capacity;
            vk_entity.md5_instances = vk_entity.md5_instances_scratch;
            vk_entity.md5_instance_capacity = vk_entity.md5_instances_scratch_capacity;
            vk_entity.md5_instances_scratch = tmp_ptr;
            vk_entity.md5_instances_scratch_capacity = tmp_cap;
            vk_entity.md5_instance_count = out_inst;
            vk_entity.batch_count = out_batch;
        }
    }

    free(heap_next);
    free(heap_tail);
    free(heap_merged);
}
#endif

static void VK_Entity_CoalesceGpuInstancedBatches(void)
{
    VK_Entity_CoalesceGpuMd2Batches();
#if USE_MD5
    VK_Entity_CoalesceGpuMd5Batches();
#endif
}

#if USE_MD5
static bool VK_Entity_AppendGpuMd5Batch(const vk_md5_mesh_t *mesh,
                                        uint32_t instance_index,
                                        VkDescriptorSet set,
                                        bool alpha, bool additive,
                                        bool depth_hack, bool weapon_model,
                                        bool planar_shadow,
                                        uint32_t vertex_flags)
{
    if (!mesh || !mesh->gpu_ready || !mesh->num_verts || !mesh->num_indices ||
        !set) {
        return false;
    }
    const vk_entity_submit_phase_t submit_phase = planar_shadow
        ? VK_ENTITY_SUBMIT_OPAQUE : vk_entity.current_submit_phase;
    const float cel_line_width =
        (!planar_shadow && (vertex_flags & VK_ENTITY_VERTEX_CELSHADING) != 0)
            ? vk_entity.current_cel_line_width : 0.0f;
    vk_batch_t *batch = (vk_entity.batch_count > 0)
        ? &vk_entity.batches[vk_entity.batch_count - 1]
        : NULL;
    if (!batch || !batch->gpu_md5 || batch->gpu_md5_mesh != mesh ||
        batch->set != set || batch->alpha != alpha ||
        batch->additive != additive || batch->depth_hack != depth_hack ||
        batch->weapon_model != weapon_model ||
        batch->planar_shadow != planar_shadow ||
        batch->flare || batch->occlusion ||
        batch->submit_phase != submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        batch->vertex_flags != vertex_flags ||
        batch->cel_line_width != cel_line_width ||
        batch->first_instance > UINT32_MAX - batch->instance_count ||
        batch->first_instance + batch->instance_count != instance_index) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t) {
            .vertex_count = mesh->num_verts,
            .index_count = mesh->num_indices,
            .set = set,
            .query_index = UINT32_MAX,
            .alpha = alpha,
            .additive = additive,
            .depth_hack = depth_hack,
            .weapon_model = weapon_model,
            .planar_shadow = planar_shadow,
            .indexed = true,
            .gpu_md5 = true,
            .submit_phase = submit_phase,
            .vertex_flags = vertex_flags,
            .cel_line_width = cel_line_width,
            .gpu_md5_mesh = mesh,
            .first_instance = instance_index,
        };
    }
    if (batch->instance_count == UINT32_MAX) {
        Com_SetLastError("Vulkan entity: GPU MD5 instance count overflow");
        return false;
    }
    batch->instance_count++;
    if (planar_shadow) {
        vk_entity.frame_submit_phase_mask |= BIT(VK_ENTITY_SUBMIT_OPAQUE);
        vk_entity.frame_submit_pass_masks[VK_ENTITY_SUBMIT_OPAQUE] |= (uint8_t)BIT(3);
    } else {
        VK_Entity_MarkCurrentSubmitPass(alpha, vertex_flags);
    }
    return true;
}
#endif

static bool VK_Entity_EmitTriMode(const vk_vertex_t *a, const vk_vertex_t *b,
                                  const vk_vertex_t *c, VkDescriptorSet set,
                                  bool alpha, bool additive, bool depth_hack,
                                  bool weapon_model, uint32_t query_index,
                                  bool flare, bool occlusion, bool cutout,
                                  bool no_depth_write, bool alpha_depth_write,
                                  bool mod2x)
{
    if (!set) {
        return true;
    }

    if (!VK_Entity_EnsureVertexCapacity(vk_entity.vertex_count + 3)) {
        return false;
    }

    uint32_t first = vk_entity.vertex_count;
    vk_entity.vertices[vk_entity.vertex_count++] = *a;
    vk_entity.vertices[vk_entity.vertex_count++] = *b;
    vk_entity.vertices[vk_entity.vertex_count++] = *c;
    vk_entity.frame_has_flare_queries |= occlusion;
    vk_entity.frame_has_flares |= flare;

    const bool celshading =
        (a->flags & VK_ENTITY_VERTEX_CELSHADING) != 0;
    const float cel_line_width = celshading
        ? vk_entity.current_cel_line_width : 0.0f;
    vk_batch_t *batch = (vk_entity.batch_count > 0)
        ? &vk_entity.batches[vk_entity.batch_count - 1]
        : NULL;
    if (!batch || batch->set != set || batch->query_index != query_index ||
        batch->alpha != alpha || batch->additive != additive ||
        batch->depth_hack != depth_hack ||
        batch->weapon_model != weapon_model || batch->flare != flare ||
        batch->occlusion != occlusion || batch->cutout != cutout ||
        batch->no_depth_write != no_depth_write ||
        batch->alpha_depth_write != alpha_depth_write ||
        batch->mod2x != mod2x || batch->planar_shadow ||
        batch->submit_phase != vk_entity.current_submit_phase ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
        ((batch->vertex_flags &
          (VK_ENTITY_VERTEX_CELSHADING | VK_ENTITY_VERTEX_ALPHATEST)) !=
             (a->flags &
              (VK_ENTITY_VERTEX_CELSHADING | VK_ENTITY_VERTEX_ALPHATEST))) ||
        (celshading && batch->cel_line_width != cel_line_width)) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t){
            .first_vertex = first,
            .vertex_count = 0,
            .set = set,
            .query_index = query_index,
            .alpha = alpha,
            .additive = additive,
            .depth_hack = depth_hack,
            .weapon_model = weapon_model,
            .flare = flare,
            .occlusion = occlusion,
            .cutout = cutout,
            .no_depth_write = no_depth_write,
            .alpha_depth_write = alpha_depth_write,
            .mod2x = mod2x,
            .submit_phase = vk_entity.current_submit_phase,
            .vertex_flags = a->flags &
                (VK_ENTITY_VERTEX_CELSHADING | VK_ENTITY_VERTEX_ALPHATEST),
            .cel_line_width = cel_line_width,
        };
    }
    batch->vertex_count += 3;
    VK_Entity_MarkCurrentSubmitPass(alpha, a->flags);
    if ((a->flags & VK_ENTITY_VERTEX_ITEM_COLORIZE) == 0) {
        if (flare) {
            VK_Debug_QueueShowTrisTriangleNoDepth(
                vk_entity.showtris_category, a->pos, b->pos, c->pos);
        } else {
            VK_Debug_QueueShowTrisTriangle(vk_entity.showtris_category,
                                           a->pos, b->pos, c->pos);
        }
    }
    return true;
}

static void VK_Entity_QueueIndexedShowTris(uint32_t first_vertex,
                                           uint32_t first_index,
                                           uint32_t index_count)
{
    if (!VK_Debug_ShowTris(vk_entity.showtris_category) ||
        !index_count || index_count % 3 ||
        first_index > vk_entity.index_count ||
        index_count > vk_entity.index_count - first_index) {
        return;
    }

    for (uint32_t i = 0; i < index_count; i += 3) {
        const uint32_t ia = first_vertex +
            vk_entity.indices[first_index + i + 0];
        const uint32_t ib = first_vertex +
            vk_entity.indices[first_index + i + 1];
        const uint32_t ic = first_vertex +
            vk_entity.indices[first_index + i + 2];
        if (ia >= vk_entity.vertex_count || ib >= vk_entity.vertex_count ||
            ic >= vk_entity.vertex_count) {
            continue;
        }
        const vk_vertex_t *a = &vk_entity.vertices[ia];
        const vk_vertex_t *b = &vk_entity.vertices[ib];
        const vk_vertex_t *c = &vk_entity.vertices[ic];
        if ((a->flags & VK_ENTITY_VERTEX_ITEM_COLORIZE) == 0) {
            VK_Debug_QueueShowTrisTriangle(vk_entity.showtris_category,
                                           a->pos, b->pos, c->pos);
        }
    }
}

static bool VK_Entity_EmitTri(const vk_vertex_t *a, const vk_vertex_t *b, const vk_vertex_t *c,
                              VkDescriptorSet set, bool alpha, bool depth_hack, bool weapon_model)
{
    return VK_Entity_EmitTriBlend(a, b, c, set, alpha, false, depth_hack, weapon_model);
}

static bool VK_Entity_EmitTriBlend(const vk_vertex_t *a, const vk_vertex_t *b,
                                   const vk_vertex_t *c, VkDescriptorSet set,
                                   bool alpha, bool additive, bool depth_hack,
                                   bool weapon_model)
{
    return VK_Entity_EmitTriMode(a, b, c, set, alpha, additive, depth_hack,
                                 weapon_model, UINT32_MAX, false, false, false,
                                 false, false, false);
}

static bool VK_Entity_EmitTriAlphaDepthWrite(const vk_vertex_t *a,
                                             const vk_vertex_t *b,
                                             const vk_vertex_t *c,
                                             VkDescriptorSet set,
                                             bool depth_hack,
                                             bool weapon_model)
{
    return VK_Entity_EmitTriMode(a, b, c, set, true, false, depth_hack,
                                 weapon_model, UINT32_MAX, false, false, false,
                                 false, true, false);
}

static bool VK_Entity_EmitTriMod2x(const vk_vertex_t *a,
                                   const vk_vertex_t *b,
                                   const vk_vertex_t *c,
                                   VkDescriptorSet set,
                                   bool depth_hack,
                                   bool weapon_model)
{
    return VK_Entity_EmitTriMode(a, b, c, set, true, false, depth_hack,
                                 weapon_model, UINT32_MAX, false, false, false,
                                 false, false, true);
}

static bool VK_Entity_EmitTriCutout(const vk_vertex_t *a, const vk_vertex_t *b,
                                    const vk_vertex_t *c, VkDescriptorSet set,
                                    bool depth_hack, bool weapon_model)
{
    return VK_Entity_EmitTriMode(a, b, c, set, true, false, depth_hack,
                                 weapon_model, UINT32_MAX, false, false, true,
                                 true, false, false);
}

static bool VK_Entity_EmitTriOpaqueNoDepth(const vk_vertex_t *a,
                                           const vk_vertex_t *b,
                                           const vk_vertex_t *c,
                                           VkDescriptorSet set,
                                           bool depth_hack,
                                           bool weapon_model)
{
    return VK_Entity_EmitTriMode(a, b, c, set, false, false, depth_hack,
                                 weapon_model, UINT32_MAX, false, false,
                                 false, true, false, false);
}

// OpenGL renders item colorization as an untinted base followed by a
// luminance-tinted alpha overlay. Reuse the already transformed/skinned
// triangle stream so the parity pass adds no model animation work.
static bool VK_Entity_EmitItemColorizeOverlay(uint32_t first_vertex,
                                              uint32_t vertex_count,
                                              VkDescriptorSet set,
                                              const entity_t *ent,
                                              bool depth_hack,
                                              bool weapon_model)
{
    if (!ent || !vertex_count || vertex_count % 3) {
        return true;
    }

    float overlay_alpha = (ent->rgba.a * (1.0f / 255.0f)) *
                          VK_Entity_Alpha(ent);
    if (overlay_alpha <= 0.0f) {
        return true;
    }

    color_t overlay_color = COLOR_RGBA(
        ent->rgba.r, ent->rgba.g, ent->rgba.b,
        (uint8_t)Q_clipf(overlay_alpha * 255.0f + 0.5f, 0.0f, 255.0f));
    for (uint32_t i = 0; i < vertex_count; i += 3) {
        vk_vertex_t tri[3];
        for (uint32_t j = 0; j < 3; j++) {
            // Reload by index each iteration because EmitTriBlend may grow
            // and relocate the CPU staging allocation.
            tri[j] = vk_entity.vertices[first_vertex + i + j];
            tri[j].color = overlay_color.u32;
            tri[j].flags &= ~(VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE |
                              VK_ENTITY_VERTEX_LIGHTMAP);
            tri[j].flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE |
                            VK_ENTITY_VERTEX_FULLBRIGHT |
                            VK_ENTITY_VERTEX_NO_SHADOW |
                            VK_ENTITY_VERTEX_NO_DLIGHT;
        }
        if (!VK_Entity_EmitTriBlend(&tri[0], &tri[1], &tri[2], set,
                                    true, false, depth_hack, weapon_model)) {
            return false;
        }
    }
    return true;
}

static bool VK_Entity_AppendOutlineBatch(uint32_t first_vertex,
                                         uint32_t vertex_count,
                                         vk_entity_outline_stage_t stage,
                                         bool depth_hack,
                                         bool weapon_model)
{
    if (!vertex_count || !vk_entity.white_set) {
        return true;
    }
    if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
        return false;
    }

    vk_batch_t *batch = &vk_entity.batches[vk_entity.batch_count++];
    *batch = (vk_batch_t){
        .first_vertex = first_vertex,
        .vertex_count = vertex_count,
        .set = vk_entity.white_set,
        .query_index = UINT32_MAX,
        .alpha = (stage == VK_ENTITY_OUTLINE_LOS_SHELL ||
                  stage == VK_ENTITY_OUTLINE_XRAY_SHELL_VIS ||
                  stage == VK_ENTITY_OUTLINE_XRAY_SHELL_OCC),
        .depth_hack = depth_hack,
        .weapon_model = weapon_model,
        .submit_phase = vk_entity.current_submit_phase,
        .outline_stage = stage,
        .outline_no_depth = (stage == VK_ENTITY_OUTLINE_XRAY_MASK ||
                             stage == VK_ENTITY_OUTLINE_XRAY_SHELL_VIS ||
                             stage == VK_ENTITY_OUTLINE_XRAY_SHELL_OCC),
    };
    vk_entity.frame_has_outline_batches = true;
    vk_entity.frame_has_depth_hack_batches |= depth_hack;
    VK_Entity_MarkCurrentSubmitPhase();
    return true;
}

// Reuse the original transformed world-space triangle range for grouped
// stencil masking and copy vertices with clip-space normal extrusion metadata
// (uv = width/dist_fade, lm_uv = 2/viewport) for the shell passes.
static bool VK_Entity_EmitOutline(uint32_t first_vertex,
                                  uint32_t vertex_count,
                                  const entity_t *ent,
                                  const refdef_t *fd,
                                  bool depth_hack,
                                  bool weapon_model)
{
    if (!vk_entity.stencil_available || !ent ||
        !(ent->flags & RF_OUTLINE) || !vertex_count || vertex_count % 3 ||
        first_vertex > vk_entity.vertex_count ||
        vertex_count > vk_entity.vertex_count - first_vertex) {
        return true;
    }

    color_t outline_color = ent->highlight_rgba.u32 ? ent->highlight_rgba
                          : (ent->rgba.u32 ? ent->rgba : COLOR_RED);
    const bool no_depth = (ent->flags & RF_OUTLINE_NODEPTH) != 0;
    const uint8_t occ_scale = no_depth ? ent->outline_occluded_alpha : 0;
    const uint8_t occ_alpha = (uint8_t)Q_clip(
        (int)(((uint32_t)outline_color.a * (uint32_t)occ_scale + 127u) / 255u),
        0, 255);
    const bool need_occ_copy = no_depth && occ_alpha > 0 && occ_scale < 255;
    const uint32_t extra_verts = need_occ_copy ? (vertex_count * 2u) : vertex_count;
    if (extra_verts > UINT32_MAX - vk_entity.vertex_count ||
        !VK_Entity_EnsureVertexCapacity(vk_entity.vertex_count + extra_verts)) {
        return false;
    }

    float width_px = (ent->outline_width > 0.0f)
        ? ent->outline_width
        : (vk_player_outline_width ? vk_player_outline_width->value
                                   : R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT);
    width_px = Q_clipf(width_px, R_PLAYERVIS_OUTLINE_WIDTH_MIN,
                       R_PLAYERVIS_OUTLINE_WIDTH_MAX);
    const float dist_fade =
        (ent->outline_flags & R_ENTITY_OUTLINE_FLAG_DIST_FADE) ? 1.0f : 0.0f;
    const float vp_w = (float)max(fd ? fd->width : 1, 1);
    const float vp_h = (float)max(fd ? fd->height : 1, 1);
    const float inv_vp2_x = 2.0f / vp_w;
    const float inv_vp2_y = 2.0f / vp_h;

    const uint32_t shell_first_vertex = vk_entity.vertex_count;
    for (uint32_t i = 0; i < vertex_count; i++) {
        vk_vertex_t vertex = vk_entity.vertices[first_vertex + i];
        vertex.uv[0] = width_px;
        vertex.uv[1] = dist_fade;
        vertex.lm_uv[0] = inv_vp2_x;
        vertex.lm_uv[1] = inv_vp2_y;
        vertex.color = outline_color.u32;
        vertex.flags = VK_ENTITY_VERTEX_OUTLINE_SHELL |
                       (no_depth ? VK_ENTITY_VERTEX_NO_FOG : 0u);
        vk_entity.vertices[vk_entity.vertex_count++] = vertex;
    }

    uint32_t occ_first_vertex = shell_first_vertex;
    if (need_occ_copy) {
        color_t occ_color = outline_color;
        occ_color.a = occ_alpha;
        occ_first_vertex = vk_entity.vertex_count;
        for (uint32_t i = 0; i < vertex_count; i++) {
            vk_vertex_t vertex = vk_entity.vertices[shell_first_vertex + i];
            vertex.color = occ_color.u32;
            vk_entity.vertices[vk_entity.vertex_count++] = vertex;
        }
    }

    if (!VK_Entity_AppendOutlineBatch(first_vertex, vertex_count,
                                      VK_ENTITY_OUTLINE_LOS_MASK,
                                      depth_hack, weapon_model)) {
        return false;
    }
    if (!no_depth) {
        return VK_Entity_AppendOutlineBatch(shell_first_vertex, vertex_count,
                                            VK_ENTITY_OUTLINE_LOS_SHELL,
                                            depth_hack, weapon_model);
    }

    if (!VK_Entity_AppendOutlineBatch(first_vertex, vertex_count,
                                      VK_ENTITY_OUTLINE_XRAY_MASK,
                                      depth_hack, weapon_model) ||
        !VK_Entity_AppendOutlineBatch(shell_first_vertex, vertex_count,
                                      VK_ENTITY_OUTLINE_XRAY_SHELL_VIS,
                                      depth_hack, weapon_model)) {
        return false;
    }
    if (occ_alpha > 0) {
        return VK_Entity_AppendOutlineBatch(occ_first_vertex, vertex_count,
                                            VK_ENTITY_OUTLINE_XRAY_SHELL_OCC,
                                            depth_hack, weapon_model);
    }
    return true;
}

static bool VK_Entity_EmitTriSpecial(const vk_vertex_t *a, const vk_vertex_t *b,
                                     const vk_vertex_t *c, VkDescriptorSet set,
                                     uint32_t query_index, bool flare,
                                     bool occlusion)
{
    return VK_Entity_EmitTriMode(a, b, c, set, flare, flare, false, false, query_index,
                                 flare, occlusion, false, false, false, false);
}

static inline float VK_Entity_Alpha(const entity_t *ent)
{
    if (!(ent->flags & RF_TRANSLUCENT)) {
        return 1.0f;
    }
    return Q_clipf(ent->alpha, 0.0f, 1.0f);
}

static float VK_Entity_CelShadingLineWidth(const entity_t *ent,
                                           const refdef_t *fd)
{
    if (!ent || !fd || !vk_celshading || !vk_entity.ctx ||
        !vk_entity.ctx->celshading_supported ||
        (ent->flags & (RF_TRANSLUCENT | RF_SHELL_MASK | RF_TRACKER))) {
        return 0.0f;
    }

    const float requested_width = Q_clipf(vk_celshading->value, 0.0f, 10.0f);
    if (requested_width <= 0.0f) {
        return 0.0f;
    }

    // setup_celshading() fades both OpenGL's black alpha and line width over
    // 700 world units, then skips visually negligible replays.
    float scale = 1.0f - Distance(ent->origin, fd->vieworg) / 700.0f;
    if (ent->flags & RF_WEAPONMODEL) {
        if (!vk_entity.cv_cel_weapon_scale) {
            vk_entity.cv_cel_weapon_scale = Cvar_FindVar("r_celShadingWeaponScale");
        }
        const cvar_t *wscale = vk_entity.cv_cel_weapon_scale;
        if (wscale) {
            scale *= Q_clipf(wscale->value, 0.0f, 4.0f);
        }
    }
    if (scale < 0.01f) {
        return 0.0f;
    }

    const float minimum = max(vk_entity.ctx->min_line_width, 1.0f);
    const float maximum = max(vk_entity.ctx->max_line_width, minimum);
    return Q_clipf(requested_width * scale, minimum, maximum);
}

static color_t VK_Entity_LitColor(const entity_t *ent, bool fullbright,
                                  bool include_dynamic_lights,
                                  float frame_time, int rdflags,
                                  bool *out_no_static_lighting)
{
    if (out_no_static_lighting) {
        *out_no_static_lighting = false;
    }
    float alpha = VK_Entity_Alpha(ent);
    if ((ent->flags & RF_RIMLIGHT) && !VK_Entity_IsIntegratedRimlight(ent)) {
        // The GL path uses a red fallback only when the packed color is zero;
        // entity alpha, not rgba.a, controls the translucent rim strength.
        color_t rim = ent->rgba.u32 ? ent->rgba : COLOR_RED;
        return COLOR_RGBA(rim.r, rim.g, rim.b,
                          (uint8_t)(alpha * 255.0f + 0.5f));
    }
    if (ent->flags & RF_BRIGHTSKIN) {
        // Mirrors the GL setup_color() RF_BRIGHTSKIN branch: a fullbright
        // entity copy tinted by ent->rgba (team/enemy force colors).
        return COLOR_RGBA(ent->rgba.r, ent->rgba.g, ent->rgba.b,
                          (uint8_t)(alpha * 255.0f + 0.5f));
    }
    if (fullbright || (ent->flags & RF_FULLBRIGHT)) {
        return COLOR_RGBA(255, 255, 255, (uint8_t)(alpha * 255.0f + 0.5f));
    }
    if ((ent->flags & RF_IR_VISIBLE) && (rdflags & RDF_IRGOGGLES)) {
        return COLOR_RGBA(255, 0, 0, (uint8_t)(alpha * 255.0f + 0.5f));
    }
    if (ent->flags & RF_TRACKER) {
        return COLOR_RGBA(0, 0, 0, (uint8_t)(alpha * 255.0f + 0.5f));
    }
    if (VK_World_Fullbright()) {
        return COLOR_RGBA(255, 255, 255, (uint8_t)(alpha * 255.0f + 0.5f));
    }

    vec3_t light;
    bool has_static_light = false;
    VK_World_LightPointEx(ent->origin, light, include_dynamic_lights,
                          &has_static_light);
    if (out_no_static_lighting && !include_dynamic_lights &&
        !has_static_light) {
        *out_no_static_lighting = true;
    }
    if (ent->flags & RF_MINLIGHT) {
        light[0] = max(light[0], 0.1f);
        light[1] = max(light[1], 0.1f);
        light[2] = max(light[2], 0.1f);
    }
    if (ent->flags & RF_GLOW) {
        float pulse = 0.1f * sinf(frame_time * 7.0f);
        for (int i = 0; i < 3; i++) {
            float floor = light[i] * 0.8f;
            light[i] += pulse;
            if (light[i] < floor) {
                light[i] = floor;
            }
        }
    }

    return COLOR_RGBA((uint8_t)min(255, (int)(light[0] * 255.0f + 0.5f)),
                      (uint8_t)min(255, (int)(light[1] * 255.0f + 0.5f)),
                      (uint8_t)min(255, (int)(light[2] * 255.0f + 0.5f)),
                      (uint8_t)(alpha * 255.0f + 0.5f));
}

static uint32_t VK_Entity_LightingFlags(const entity_t *ent, bool fullbright)
{
    uint32_t flags = 0;
    const bool standalone_rim = ent && (ent->flags & RF_RIMLIGHT) &&
                                !VK_Entity_IsIntegratedRimlight(ent);
    if (fullbright ||
        VK_World_Fullbright() ||
        (ent && (ent->flags & (RF_FULLBRIGHT | RF_BRIGHTSKIN))) ||
        standalone_rim) {
        flags |= VK_ENTITY_VERTEX_FULLBRIGHT |
                 VK_ENTITY_VERTEX_NO_SHADOW |
                 VK_ENTITY_VERTEX_NO_DLIGHT;
    }
    if (ent && (ent->flags & RF_WEAPONMODEL) && ent->owner_entity > 0) {
        flags |= VK_ENTITY_VERTEX_WEAPON;
    }
    if (vk_r_caustics && vk_r_caustics->value > 0.0f && ent &&
        !(ent->flags & (RF_WEAPONMODEL | RF_DEPTHHACK | RF_FULLBRIGHT | RF_BRIGHTSKIN)) &&
        !standalone_rim) {
        const bsp_t *bsp = VK_World_GetBsp();
        if (bsp && bsp->nodes) {
            const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, ent->origin);
            if (leaf && (leaf->contents[0] & CONTENTS_WATER)) {
                flags |= VK_ENTITY_VERTEX_UNDERWATER;
            }
        }
    }
    return flags;
}

// Mirrors the GL mesh setup_color() shell branch: shell entities replace the
// skin with a solid translucent color expanded along vertex normals. The
// client adds the base model as a separate entity, so the shell pass draws
// instead of, not on top of, the textured mesh.
static color_t VK_Entity_ShellColor(const entity_t *ent)
{
    vec3_t shell = { 0.0f, 0.0f, 0.0f };
    uint64_t flags = ent->flags;

    if (flags & RF_SHELL_LITE_GREEN) {
        VectorSet(shell, 0.56f, 0.93f, 0.56f);
    }
    if (flags & RF_SHELL_HALF_DAM) {
        VectorSet(shell, 0.56f, 0.59f, 0.45f);
    }
    if (flags & RF_SHELL_DOUBLE) {
        shell[0] = 0.25f;
        shell[1] = 0.88f;
        shell[2] = 0.82f;
    }
    if (flags & RF_SHELL_RED) {
        shell[0] = 1.0f;
    }
    if (flags & RF_SHELL_GREEN) {
        shell[1] = 1.0f;
    }
    if (flags & RF_SHELL_BLUE) {
        shell[2] = 1.0f;
    }

    float alpha = VK_Entity_Alpha(ent);
    return COLOR_RGBA((uint8_t)(shell[0] * 255.0f + 0.5f),
                      (uint8_t)(shell[1] * 255.0f + 0.5f),
                      (uint8_t)(shell[2] * 255.0f + 0.5f),
                      (uint8_t)(alpha * 255.0f + 0.5f));
}

static inline float VK_Entity_ShellScale(const entity_t *ent)
{
    return (ent->flags & RF_WEAPONMODEL) ? WEAPONSHELL_SCALE : POWERSUIT_SCALE;
}

static void VK_Entity_BuildTransform(const entity_t *ent, vk_entity_transform_t *out_transform)
{
    if (!out_transform) {
        return;
    }

    memset(out_transform, 0, sizeof(*out_transform));
    VectorSet(out_transform->axis[0], 1.0f, 0.0f, 0.0f);
    VectorSet(out_transform->axis[1], 0.0f, 1.0f, 0.0f);
    VectorSet(out_transform->axis[2], 0.0f, 0.0f, 1.0f);
    VectorSet(out_transform->scaled_axis[0], 1.0f, 0.0f, 0.0f);
    VectorSet(out_transform->scaled_axis[1], 0.0f, 1.0f, 0.0f);
    VectorSet(out_transform->scaled_axis[2], 0.0f, 0.0f, 1.0f);
    VectorSet(out_transform->inv_scale, 1.0f, 1.0f, 1.0f);

    if (!ent) {
        return;
    }

    float backlerp = Q_clipf(ent->backlerp, 0.0f, 1.0f);
    float frontlerp = 1.0f - backlerp;
    if (backlerp > 0.0f && !VectorCompare(ent->origin, ent->oldorigin)) {
        LerpVector2(ent->oldorigin, ent->origin, backlerp, frontlerp, out_transform->origin);
    } else {
        VectorCopy(ent->origin, out_transform->origin);
    }

    if (!VectorEmpty(ent->angles)) {
        AnglesToAxis(ent->angles, out_transform->axis);
    }

    for (int i = 0; i < 3; i++) {
        float scale = (isfinite(ent->scale[i]) && ent->scale[i] != 0.0f)
            ? ent->scale[i]
            : 1.0f;
        if (i == 1 && (ent->flags & RF_MIRRORMODEL))
            scale = -scale;
        out_transform->inv_scale[i] = fabsf(scale) > 0.0001f ? (1.0f / scale) : 1.0f;
        VectorScale(out_transform->axis[i], scale, out_transform->scaled_axis[i]);
    }
}

static void VK_Entity_TransformPointWithTransform(const vk_entity_transform_t *transform,
                                                  const vec3_t local, vec3_t out)
{
    if (!transform || !local || !out) {
        return;
    }

    VectorCopy(transform->origin, out);
    VectorMA(out, local[0], transform->scaled_axis[0], out);
    VectorMA(out, local[1], transform->scaled_axis[1], out);
    VectorMA(out, local[2], transform->scaled_axis[2], out);
}

static void VK_Entity_TransformPointInverseWithTransform(const vk_entity_transform_t *transform,
                                                         const vec3_t world, vec3_t out)
{
    if (!transform || !world || !out) {
        return;
    }

    vec3_t rel;
    VectorSubtract(world, transform->origin, rel);
    out[0] = DotProduct(rel, transform->axis[0]) * transform->inv_scale[0];
    out[1] = DotProduct(rel, transform->axis[1]) * transform->inv_scale[1];
    out[2] = DotProduct(rel, transform->axis[2]) * transform->inv_scale[2];
}

static void VK_Entity_TransformNormalWithTransform(const vk_entity_transform_t *transform,
                                                   const vec3_t local, vec3_t out)
{
    if (!transform || !local || !out) {
        return;
    }

    VectorClear(out);
    VectorMA(out, local[0] * transform->inv_scale[0], transform->axis[0], out);
    VectorMA(out, local[1] * transform->inv_scale[1], transform->axis[1], out);
    VectorMA(out, local[2] * transform->inv_scale[2], transform->axis[2], out);
    if (VectorNormalize(out) <= 0.0001f) {
        VectorSet(out, 0.0f, 0.0f, 1.0f);
    }
}

static void VK_Entity_ClearBspTextureCache(void)
{
    // A map change may replace the BSP while older frames still reference its
    // immutable geometry. This is an infrequent lifecycle transition, so
    // retire it only after the queue is idle rather than risking a live-buffer
    // destroy.
    if (vk_entity.bmodel_gpu_vertex_buffer && vk_entity.ctx &&
        vk_entity.ctx->device) {
        vkDeviceWaitIdle(vk_entity.ctx->device);
    }
    VK_Entity_DestroyBspGpuGeometry();
    free(vk_entity.bmodel_texture_handles);
    free(vk_entity.bmodel_texture_sets);
    free(vk_entity.bmodel_texture_inv_sizes);
    free(vk_entity.bmodel_texture_transparent);
    vk_entity.bmodel_texture_handles = NULL;
    vk_entity.bmodel_texture_sets = NULL;
    vk_entity.bmodel_texture_inv_sizes = NULL;
    vk_entity.bmodel_texture_transparent = NULL;
    vk_entity.bmodel_texture_count = 0;
    vk_entity.bmodel_texture_bsp = NULL;
}

static bool VK_Entity_EnsureBspTextureCache(const bsp_t *bsp)
{
    if (!bsp || bsp->numtexinfo <= 0 || !bsp->texinfo) {
        VK_Entity_ClearBspTextureCache();
        return false;
    }

    if (vk_entity.bmodel_texture_bsp == bsp &&
        vk_entity.bmodel_texture_handles &&
        vk_entity.bmodel_texture_sets &&
        vk_entity.bmodel_texture_inv_sizes &&
        vk_entity.bmodel_texture_transparent &&
        vk_entity.bmodel_texture_count == bsp->numtexinfo) {
        return true;
    }

    VK_Entity_ClearBspTextureCache();

    size_t texture_count = (size_t)bsp->numtexinfo;
    vk_entity.bmodel_texture_handles =
        VK_Entity_CallocArray(texture_count, sizeof(*vk_entity.bmodel_texture_handles),
                              "BSP texture handles");
    vk_entity.bmodel_texture_sets =
        VK_Entity_CallocArray(texture_count, sizeof(*vk_entity.bmodel_texture_sets),
                              "BSP texture descriptor sets");
    vk_entity.bmodel_texture_inv_sizes =
        VK_Entity_CallocArray(texture_count, sizeof(*vk_entity.bmodel_texture_inv_sizes),
                              "BSP texture inverse sizes");
    vk_entity.bmodel_texture_transparent =
        VK_Entity_CallocArray(texture_count,
                              sizeof(*vk_entity.bmodel_texture_transparent),
                              "BSP texture transparency flags");
    if (!vk_entity.bmodel_texture_handles || !vk_entity.bmodel_texture_sets ||
        !vk_entity.bmodel_texture_inv_sizes || !vk_entity.bmodel_texture_transparent) {
        VK_Entity_ClearBspTextureCache();
        return false;
    }

    vk_entity.bmodel_texture_bsp = bsp;
    vk_entity.bmodel_texture_count = bsp->numtexinfo;
    return true;
}

static void VK_Entity_BuildFramePush(const refdef_t *fd, const bsp_t *world_bsp,
                                     renderer_particle_push_t *out_push)
{
    if (!fd || !out_push) {
        return;
    }

    float znear = VK_GetZNear();
    float zfar = 8192.0f;

    // Keep entity depth projection in sync with VK world pass.
    if (world_bsp && world_bsp->numnodes > 0) {
        vec3_t extents;
        VectorSubtract(world_bsp->nodes[0].maxs, world_bsp->nodes[0].mins, extents);
        float radius = VectorLength(extents) * 0.5f;
        zfar = max(2048.0f, radius * 8.0f);
    }

    renderer_view_push_t view_push;
    R_BuildViewPush(fd, znear, zfar, &view_push);
    R_BuildParticlePush(&view_push, out_push);
}

static void VK_Entity_BuildWeaponFramePush(const refdef_t *fd, const bsp_t *world_bsp,
                                           renderer_particle_push_t *out_push)
{
    if (!fd || !out_push) {
        return;
    }

    float znear = VK_GetZNear();
    float zfar = 8192.0f;

    if (world_bsp && world_bsp->numnodes > 0) {
        vec3_t extents;
        VectorSubtract(world_bsp->nodes[0].maxs, world_bsp->nodes[0].mins, extents);
        float radius = VectorLength(extents) * 0.5f;
        zfar = max(2048.0f, radius * 8.0f);
    }

    float fov_x = fd->fov_x;
    float fov_y = fd->fov_y;
    float reflect_x = 1.0f;
    if (!vk_entity.cv_gunfov) {
        vk_entity.cv_gunfov = Cvar_FindVar("cl_gunfov");
    }
    if (!vk_entity.cv_adjustfov) {
        vk_entity.cv_adjustfov = Cvar_FindVar("cl_adjustfov");
    }
    if (!vk_entity.cv_gun) {
        vk_entity.cv_gun = Cvar_FindVar("cl_gun");
    }
    if (!vk_entity.cv_hand) {
        vk_entity.cv_hand = Cvar_FindVar("hand");
    }
    float gunfov = vk_entity.cv_gunfov ? vk_entity.cv_gunfov->value : 0.0f;
    int adjustfov = vk_entity.cv_adjustfov ? vk_entity.cv_adjustfov->integer : 0;
    int gun = vk_entity.cv_gun ? vk_entity.cv_gun->integer : 0;
    int hand = vk_entity.cv_hand ? vk_entity.cv_hand->integer : 0;

    if (gunfov > 0.0f) {
        float clamped_gunfov = Q_clipf(gunfov, 30.0f, 160.0f);
        Aspect_CalcViewportFov(clamped_gunfov,
                               (float)fd->width,
                               (float)fd->height,
                               adjustfov,
                               &fov_x, &fov_y);
    }

    if ((hand == 1 && gun == 1) || gun == 3) {
        reflect_x = -1.0f;
    }

    renderer_view_push_t view_push;
    R_BuildViewPushEx(fd, fov_x, fov_y, reflect_x, znear, zfar, &view_push);
    R_BuildParticlePush(&view_push, out_push);
}

static bool VK_Entity_ResolveAnimationFrames(const refdef_t *fd, uint32_t num_frames,
                                             unsigned frame_in, unsigned oldframe_in,
                                             float backlerp_in,
                                             uint32_t *out_frame, uint32_t *out_oldframe,
                                             float *out_backlerp, float *out_frontlerp)
{
    if (!out_frame || !out_oldframe || !out_backlerp || !out_frontlerp || !num_frames) {
        return false;
    }

    uint32_t frame = frame_in;
    uint32_t oldframe = oldframe_in;
    if (fd && fd->extended) {
        frame %= num_frames;
        oldframe %= num_frames;
    } else {
        if (frame >= num_frames) {
            frame = 0;
        }
        if (oldframe >= num_frames) {
            oldframe = 0;
        }
    }

    float backlerp = Q_clipf(backlerp_in, 0.0f, 1.0f);
    if (vk_lerpmodels && vk_lerpmodels->integer == 0) {
        backlerp = 0.0f;
    }
    if (backlerp == 0.0f) {
        oldframe = frame;
    }

    *out_frame = frame;
    *out_oldframe = oldframe;
    *out_backlerp = backlerp;
    *out_frontlerp = 1.0f - backlerp;
    return true;
}

static void VK_Entity_AddPointToBounds(const vec3_t point,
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

static bool VK_Entity_ModelBoundsForRefdef(const vk_model_t *model,
                                           const entity_t *ent,
                                           const refdef_t *fd,
                                           vec3_t local_mins,
                                           vec3_t local_maxs)
{
    if (!model || !ent) {
        return false;
    }

    const vk_md2_frame_bounds_t *bounds = NULL;
    uint32_t num_frames = 0;
    if (model->type == VK_MODEL_MD2) {
        bounds = model->md2.frame_bounds;
        num_frames = model->md2.num_frames;
    } else if (model->type == VK_MODEL_MD3) {
        bounds = model->md3.frame_bounds;
        num_frames = model->md3.num_frames;
    } else {
        return false;
    }

    if (!bounds || !num_frames) {
        return false;
    }

    uint32_t frame, oldframe;
    float backlerp, frontlerp;
    if (!VK_Entity_ResolveAnimationFrames(fd, num_frames,
                                          ent->frame, ent->oldframe,
                                          ent->backlerp, &frame, &oldframe,
                                          &backlerp, &frontlerp)) {
        return false;
    }

    const vk_md2_frame_bounds_t *new_bounds = &bounds[frame];
    const vk_md2_frame_bounds_t *old_bounds = &bounds[oldframe];
    for (int axis = 0; axis < 3; axis++) {
        local_mins[axis] = min(new_bounds->mins[axis], old_bounds->mins[axis]);
        local_maxs[axis] = max(new_bounds->maxs[axis], old_bounds->maxs[axis]);
    }
    return true;
}

bool VK_Entity_ModelBounds(qhandle_t handle, const entity_t *ent,
                           vec3_t local_mins, vec3_t local_maxs)
{
    if (!vk_entity.initialized || !ent || handle <= 0 ||
        handle > vk_entity.num_models) {
        return false;
    }

    return VK_Entity_ModelBoundsForRefdef(&vk_entity.models[handle - 1], ent,
                                          NULL, local_mins, local_maxs);
}

// The side planes match GL_SetupFrustum.  Build them once per entity frame;
// model culling can otherwise repeat trig and plane setup for every entity.
static bool VK_Entity_BuildCullFrustumEx(const vec3_t vieworg,
                                         const vec3_t viewangles,
                                         float fov_x, float fov_y,
                                         vk_entity_cull_frustum_t *out_frustum)
{
    if (!out_frustum || fov_x <= 0.0f || fov_y <= 0.0f) {
        return false;
    }

    vec3_t view_axis[3];
    AnglesToAxis(viewangles, view_axis);
    const float horizontal = DEG2RAD(fov_x * 0.5f);
    const float vertical = DEG2RAD(fov_y * 0.5f);
    const float horizontal_sin = sinf(horizontal);
    const float horizontal_cos = cosf(horizontal);
    const float vertical_sin = sinf(vertical);
    const float vertical_cos = cosf(vertical);

    cplane_t *planes = out_frustum->planes;
    VectorScale(view_axis[0], horizontal_sin, planes[0].normal);
    VectorMA(planes[0].normal, horizontal_cos, view_axis[1], planes[0].normal);
    VectorScale(view_axis[0], horizontal_sin, planes[1].normal);
    VectorMA(planes[1].normal, -horizontal_cos, view_axis[1], planes[1].normal);
    VectorScale(view_axis[0], vertical_sin, planes[2].normal);
    VectorMA(planes[2].normal, vertical_cos, view_axis[2], planes[2].normal);
    VectorScale(view_axis[0], vertical_sin, planes[3].normal);
    VectorMA(planes[3].normal, -vertical_cos, view_axis[2], planes[3].normal);

    for (uint32_t i = 0; i < q_countof(out_frustum->planes); i++) {
        planes[i].dist = DotProduct(vieworg, planes[i].normal);
        planes[i].type = PLANE_NON_AXIAL;
        SetPlaneSignbits(&planes[i]);
    }
    return true;
}

static bool VK_Entity_BuildCullFrustum(const refdef_t *fd,
                                       vk_entity_cull_frustum_t *out_frustum)
{
    if (!fd || !out_frustum) {
        return false;
    }
    return VK_Entity_BuildCullFrustumEx(fd->vieworg, fd->viewangles,
                                        fd->fov_x, fd->fov_y, out_frustum);
}

// OpenGL culls ordinary alias and inline-BSP models against the four view
// side planes before it expands or submits their geometry. Use a transformed
// world AABB here instead of an exact OBB: it is deliberately conservative
// for rotated/non-uniformly scaled entities, so it can only leave additional
// off-screen work in place and can never reject a potentially visible model.
static bool VK_Entity_CullModelBounds(const vk_entity_cull_frustum_t *frustum,
                                      const entity_t *ent,
                                      const vec3_t local_mins,
                                      const vec3_t local_maxs)
{
    if (!frustum || !ent || !vk_cull_models || !vk_cull_models->integer ||
        (ent->flags & RF_WEAPONMODEL)) {
        return false;
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    vec3_t world_mins;
    vec3_t world_maxs;
    if (VectorEmpty(ent->angles) &&
        (!ent->scale[0] || ent->scale[0] == 1.0f) &&
        (!ent->scale[1] || ent->scale[1] == 1.0f) &&
        (!ent->scale[2] || ent->scale[2] == 1.0f)) {
        VectorAdd(local_mins, transform.origin, world_mins);
        VectorAdd(local_maxs, transform.origin, world_maxs);
    } else {
        ClearBounds(world_mins, world_maxs);
        for (uint32_t corner = 0; corner < 8; corner++) {
            vec3_t local = {
                (corner & BIT(0)) ? local_maxs[0] : local_mins[0],
                (corner & BIT(1)) ? local_maxs[1] : local_mins[1],
                (corner & BIT(2)) ? local_maxs[2] : local_mins[2],
            };
            vec3_t world;
            VK_Entity_TransformPointWithTransform(&transform, local, world);
            VK_Entity_AddPointToBounds(world, world_mins, world_maxs);
        }
    }

    for (uint32_t i = 0; i < q_countof(frustum->planes); i++) {
        if (BoxOnPlaneSide(world_mins, world_maxs, &frustum->planes[i]) == BOX_BEHIND) {
            return true;
        }
    }

    return false;
}

const char *VK_Entity_ModelName(qhandle_t handle)
{
    if (!vk_entity.initialized || handle <= 0 ||
        handle > vk_entity.num_models) {
        return "";
    }
    const vk_model_t *model = &vk_entity.models[handle - 1];
    return model->type ? model->name : "";
}

static bool VK_Entity_AddSprite(const entity_t *ent, const vec3_t view_axis[3], const vk_model_t *model,
                                bool depth_hack, bool weapon_model)
{
    if (!model->sprite.num_frames || !model->sprite.frames) {
        return true;
    }

    uint32_t frame = ent->frame % model->sprite.num_frames;
    const vk_sprite_frame_t *sf = &model->sprite.frames[frame];
    if (!sf->image || sf->width <= 0 || sf->height <= 0) {
        return true;
    }

    float scale = ent->scale[0] ? ent->scale[0] : 1.0f;
    vec3_t left, right, down, up;
    VectorScale(view_axis[1], sf->origin_x * scale, left);
    VectorScale(view_axis[1], (sf->origin_x - sf->width) * scale, right);
    VectorScale(view_axis[2], -sf->origin_y * scale, down);
    VectorScale(view_axis[2], (sf->height - sf->origin_y) * scale, up);

    color_t color = VK_Entity_LitColor(ent, true, false, 0.0f, 0, NULL);
    VkDescriptorSet set = VK_Entity_SetForImage(sf->image);
    imageflags_t image_flags = VK_UI_GetImageFlags(sf->image);
    bool additive = (ent->flags & RF_TRANS_ADDITIVE) != 0;
    bool cutout = !additive && !(ent->flags & RF_TRANSLUCENT) && color.a == 255 &&
                  (image_flags & (IF_PALETTED | IF_TRANSPARENT)) ==
                      (IF_PALETTED | IF_TRANSPARENT);
    bool alpha = additive || (!cutout && ((ent->flags & RF_TRANSLUCENT) || color.a < 255 ||
                             (image_flags & IF_TRANSPARENT)));
    uint32_t flags = VK_Entity_LightingFlags(ent, true);
    if (cutout) {
        flags |= VK_ENTITY_VERTEX_ALPHATEST;
    }

    vk_vertex_t v0 = { .uv = { 0, 1 }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };
    vk_vertex_t v1 = { .uv = { 0, 0 }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };
    vk_vertex_t v2 = { .uv = { 1, 1 }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };
    vk_vertex_t v3 = { .uv = { 1, 0 }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };
    VectorAdd3(ent->origin, down, left, v0.pos);
    VectorAdd3(ent->origin, up, left, v1.pos);
    VectorAdd3(ent->origin, down, right, v2.pos);
    VectorAdd3(ent->origin, up, right, v3.pos);

    if (cutout) {
        return VK_Entity_EmitTriCutout(&v0, &v1, &v2, set, depth_hack,
                                       weapon_model) &&
               VK_Entity_EmitTriCutout(&v2, &v1, &v3, set, depth_hack,
                                       weapon_model);
    }
    if (additive) {
        return VK_Entity_EmitTriBlend(&v0, &v1, &v2, set, true, true, depth_hack,
                                      weapon_model) &&
               VK_Entity_EmitTriBlend(&v2, &v1, &v3, set, true, true, depth_hack,
                                      weapon_model);
    }
    // GL keeps depth testing but disables depth writes for every sprite,
    // including completely opaque truecolour sources. Preserve that state
    // without paying for alpha blending by selecting the pre-created native
    // opaque/no-depth-write pipeline below.
    if (!alpha) {
        return VK_Entity_EmitTriOpaqueNoDepth(&v0, &v1, &v2, set, depth_hack,
                                              weapon_model) &&
               VK_Entity_EmitTriOpaqueNoDepth(&v2, &v1, &v3, set, depth_hack,
                                              weapon_model);
    }
    return VK_Entity_EmitTri(&v0, &v1, &v2, set, alpha, depth_hack,
                             weapon_model) &&
           VK_Entity_EmitTri(&v2, &v1, &v3, set, alpha, depth_hack,
                             weapon_model);
}

typedef struct {
    const entity_t *ent;
    float           z_view;
    float           eff_z;
    float           x_view;
    float           y_view;
    float           half_w;
    float           half_h;
    float           dist2;
    uint32_t        order;
} vk_simple_sprite_sort_t;

static int VK_Entity_CompareSimpleSpritesBackToFront(const void *a, const void *b)
{
    const vk_simple_sprite_sort_t *sa = (const vk_simple_sprite_sort_t *)a;
    const vk_simple_sprite_sort_t *sb = (const vk_simple_sprite_sort_t *)b;
    if (sa->z_view > sb->z_view)
        return -1;
    if (sa->z_view < sb->z_view)
        return 1;
    if (sa->dist2 > sb->dist2)
        return -1;
    if (sa->dist2 < sb->dist2)
        return 1;
    if (sa->order < sb->order)
        return -1;
    if (sa->order > sb->order)
        return 1;
    return 0;
}

static bool VK_Entity_AddSimpleSprite(const entity_t *ent, const vec3_t view_axis[3],
                                      const vk_entity_cull_frustum_t *cull_frustum,
                                      bool depth_hack, bool weapon_model,
                                      float depth_bias)
{
    if (!ent || ent->skin <= 0) {
        return true;
    }

    VkDescriptorSet set = VK_Entity_SetForImage(ent->skin);
    if (!set) {
        return true;
    }

    const float half_w = (ent->scale[0] > 0.0f ? ent->scale[0] : 28.0f) * 0.5f;
    const float half_h = (ent->scale[1] > 0.0f ? ent->scale[1] : (half_w * 2.0f)) * 0.5f;
    vec3_t origin;
    VectorMA(ent->origin, -depth_bias, view_axis[0], origin);
    if (cull_frustum) {
        const float radius = sqrtf(half_w * half_w + half_h * half_h);
        for (int p = 0; p < 4; p++) {
            if (PlaneDiff(origin, &cull_frustum->planes[p]) < -radius) {
                VK_Debug_RecordEntityModelCull();
                return true;
            }
        }
    }

    const bool additive = (ent->flags & RF_TRANS_ADDITIVE) != 0;
    const float ent_alpha = (ent->flags & RF_TRANSLUCENT)
        ? Q_clipf(ent->alpha, 0.0f, 1.0f)
        : ((additive && ent->alpha > 0.0f) ? Q_clipf(ent->alpha, 0.0f, 1.0f) : 1.0f);
    const color_t base_col = ent->rgba.u32 ? ent->rgba : COLOR_WHITE;
    const float final_alpha = ent_alpha * ((float)base_col.a * (1.0f / 255.0f));
    if (final_alpha <= 0.0f) {
        return true;
    }
    const color_t color = COLOR_RGBA(
        base_col.r, base_col.g, base_col.b,
        (uint8_t)Q_clipf(final_alpha * 255.0f + 0.5f, 0.0f, 255.0f));

    const imageflags_t image_flags = VK_UI_GetImageFlags(ent->skin);
    const bool has_tex_alpha = (image_flags & IF_TRANSPARENT) != 0;
    uint32_t flags = VK_Entity_LightingFlags(ent, true);

    vec3_t left, right, down, up;
    VectorScale(view_axis[1], half_w, left);
    VectorScale(view_axis[1], -half_w, right);
    VectorScale(view_axis[2], -half_h, down);
    VectorScale(view_axis[2], half_h, up);

    const float nx = -view_axis[0][0];
    const float ny = -view_axis[0][1];
    const float nz = -view_axis[0][2];

    if (!additive && final_alpha >= 1.0f && has_tex_alpha) {
        flags |= VK_ENTITY_VERTEX_ALPHATEST;
    }

    vk_vertex_t v0 = { .uv = { 0.0f, 1.0f }, .color = color.u32, .flags = flags, .normal = { nx, ny, nz } };
    vk_vertex_t v1 = { .uv = { 0.0f, 0.0f }, .color = color.u32, .flags = flags, .normal = { nx, ny, nz } };
    vk_vertex_t v2 = { .uv = { 1.0f, 1.0f }, .color = color.u32, .flags = flags, .normal = { nx, ny, nz } };
    vk_vertex_t v3 = { .uv = { 1.0f, 0.0f }, .color = color.u32, .flags = flags, .normal = { nx, ny, nz } };
    VectorAdd3(origin, down, left, v0.pos);
    VectorAdd3(origin, up, left, v1.pos);
    VectorAdd3(origin, down, right, v2.pos);
    VectorAdd3(origin, up, right, v3.pos);

    if (additive) {
        return VK_Entity_EmitTriBlend(&v0, &v1, &v2, set, true, true, depth_hack,
                                      weapon_model) &&
               VK_Entity_EmitTriBlend(&v2, &v1, &v3, set, true, true, depth_hack,
                                      weapon_model);
    }
    if (final_alpha < 1.0f) {
        return VK_Entity_EmitTri(&v0, &v1, &v2, set, true, depth_hack,
                                 weapon_model) &&
               VK_Entity_EmitTri(&v2, &v1, &v3, set, true, depth_hack,
                                 weapon_model);
    }
    if (has_tex_alpha) {
        /* Alpha-tested cutout + alpha blend + depth write (already sorted back-to-front) */
        return VK_Entity_EmitTriAlphaDepthWrite(&v0, &v1, &v2, set, depth_hack,
                                                weapon_model) &&
               VK_Entity_EmitTriAlphaDepthWrite(&v2, &v1, &v3, set, depth_hack,
                                                weapon_model);
    }
    /* Opaque simple icon: depth test + depth write */
    return VK_Entity_EmitTri(&v0, &v1, &v2, set, false, depth_hack,
                             weapon_model) &&
           VK_Entity_EmitTri(&v2, &v1, &v3, set, false, depth_hack,
                             weapon_model);
}

static vk_vertex_t VK_Entity_BeamVertex(const vec3_t position, float u, float v,
                                        color_t color)
{
    vk_vertex_t vertex = {
        .uv = { u, v },
        .color = color.u32,
        .flags = VK_ENTITY_VERTEX_FULLBRIGHT |
                 VK_ENTITY_VERTEX_NO_SHADOW |
                 VK_ENTITY_VERTEX_NO_DLIGHT |
                 VK_ENTITY_VERTEX_BLOOM_SHELL,
        .normal = { 0, 0, 1 },
    };
    VectorCopy(position, vertex.pos);
    return vertex;
}

static void VK_Entity_AddOriginAxes(const entity_t *ent)
{
    // GL's gl_showorigins draws three sixteen-unit, depth-tested axes after
    // each non-weapon model. Use the same un-interpolated entity origin and
    // scaled axes while leaving inline BSP, beam, and flare classification on
    // their existing paths.
    if (!ent || (ent->flags & RF_WEAPONMODEL)) {
        return;
    }
    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);
    vec3_t end;
    VectorMA(ent->origin, 16.0f, transform.scaled_axis[0], end);
    R_AddDebugLine(ent->origin, end, COLOR_RED, 0, true);
    VectorMA(ent->origin, 16.0f, transform.scaled_axis[1], end);
    R_AddDebugLine(ent->origin, end, COLOR_GREEN, 0, true);
    VectorMA(ent->origin, 16.0f, transform.scaled_axis[2], end);
    R_AddDebugLine(ent->origin, end, COLOR_BLUE, 0, true);
}

static bool VK_Entity_AddSimpleBeam(const vec3_t start, const vec3_t end,
                                    const vec3_t vieworg, color_t color,
                                    float width, bool depth_hack)
{
    vec3_t direction, to_view, right;
    VectorSubtract(end, start, direction);
    VectorSubtract(vieworg, start, to_view);
    CrossProduct(direction, to_view, right);
    if (VectorNormalize(right) < 0.1f) {
        return true;
    }
    VectorScale(right, width, right);

    const VkDescriptorSet set = vk_entity.beam_set ? vk_entity.beam_set
                                                    : vk_entity.white_set;
    if (vk_beam_gpu_instancing && vk_beam_gpu_instancing->integer &&
        vk_entity.gpu_beam_available) {
        if (!VK_Entity_EnsureBeamInstanceCapacity(
                vk_entity.beam_instance_count + 1)) {
            return false;
        }
        const uint32_t instance_index = vk_entity.beam_instance_count++;
        vk_beam_gpu_instance_t *instance =
            &vk_entity.beam_instances[instance_index];
        VectorCopy(start, instance->start);
        VectorCopy(end, instance->end);
        VectorCopy(right, instance->right);
        instance->color = color.u32;
        return VK_Entity_AppendGpuBeamBatch(instance_index, set, depth_hack);
    }

    vec3_t positions[4];
    VectorAdd(start, right, positions[0]);
    VectorSubtract(start, right, positions[1]);
    VectorSubtract(end, right, positions[2]);
    VectorAdd(end, right, positions[3]);

    vk_vertex_t vertices[4] = {
        VK_Entity_BeamVertex(positions[0], 0.0f, 0.0f, color),
        VK_Entity_BeamVertex(positions[1], 1.0f, 0.0f, color),
        VK_Entity_BeamVertex(positions[2], 1.0f, 1.0f, color),
        VK_Entity_BeamVertex(positions[3], 0.0f, 1.0f, color),
    };

    return VK_Entity_EmitTri(&vertices[0], &vertices[2], &vertices[3],
                             set, true, depth_hack, false) &&
           VK_Entity_EmitTri(&vertices[0], &vertices[1], &vertices[2],
                             set, true, depth_hack, false);
}

static bool VK_Entity_AddPolyBeam(const vec3_t *segments, int num_segments,
                                  color_t color, float width, bool depth_hack)
{
    vec3_t direction, right, up;
    VectorSubtract(segments[num_segments], segments[0], direction);
    if (VectorNormalize(direction) < 0.1f) {
        return true;
    }

    MakeNormalVectors(direction, right, up);
    VectorScale(right, width, right);

    vec3_t offsets[VK_ENTITY_BEAM_POINTS];
    for (int i = 0; i < VK_ENTITY_BEAM_POINTS; i++) {
        RotatePointAroundVector(offsets[i], direction, right,
                                (360.0f / VK_ENTITY_BEAM_POINTS) * i);
    }

    for (int segment = 0; segment < num_segments; segment++) {
        for (int point = 0; point < VK_ENTITY_BEAM_POINTS; point++) {
            int next = (point + 1) % VK_ENTITY_BEAM_POINTS;
            vec3_t positions[4];
            VectorAdd(offsets[point], segments[segment], positions[0]);
            VectorAdd(offsets[point], segments[segment + 1], positions[1]);
            VectorAdd(offsets[next], segments[segment + 1], positions[2]);
            VectorAdd(offsets[next], segments[segment], positions[3]);

            vk_vertex_t vertices[4] = {
                VK_Entity_BeamVertex(positions[0], 0.0f, 0.0f, color),
                VK_Entity_BeamVertex(positions[1], 0.0f, 0.0f, color),
                VK_Entity_BeamVertex(positions[2], 0.0f, 0.0f, color),
                VK_Entity_BeamVertex(positions[3], 0.0f, 0.0f, color),
            };

            if (!VK_Entity_EmitTri(&vertices[0], &vertices[1], &vertices[2],
                                   vk_entity.white_set, true, depth_hack, false) ||
                !VK_Entity_EmitTri(&vertices[0], &vertices[2], &vertices[3],
                                   vk_entity.white_set, true, depth_hack, false)) {
                return false;
            }
        }
    }

    return true;
}

static bool VK_Entity_AddLightningBeam(const vec3_t start, const vec3_t end,
                                       const vec3_t vieworg, color_t color,
                                       float width, bool polygonal,
                                       bool depth_hack)
{
    vec3_t direction;
    vec3_t segments[VK_ENTITY_MAX_LIGHTNING_SEGMENTS + 1];
    vec3_t right, up;
    VectorSubtract(end, start, direction);
    float length = VectorNormalize(direction);

    int max_segments = Q_clip(length / VK_ENTITY_MIN_LIGHTNING_SEGMENT_LENGTH,
                              1, VK_ENTITY_MAX_LIGHTNING_SEGMENTS);
    int num_segments;
    if (max_segments <= VK_ENTITY_MIN_LIGHTNING_SEGMENTS) {
        num_segments = max_segments;
    } else {
        num_segments = VK_ENTITY_MIN_LIGHTNING_SEGMENTS +
                       Com_SlowRand() % (max_segments - VK_ENTITY_MIN_LIGHTNING_SEGMENTS + 1);
    }

    if (num_segments > 1) {
        MakeNormalVectors(direction, right, up);
    }

    float segment_length = length / num_segments;
    for (int i = 1; i < num_segments; i++) {
        vec3_t point;
        VectorMA(start, i * segment_length, direction, point);

        float offset = Com_SlowCrand() * (segment_length * 0.35f);
        VectorMA(point, offset, right, point);

        offset = Com_SlowCrand() * (segment_length * 0.35f);
        VectorMA(point, offset, up, segments[i]);
    }

    VectorCopy(start, segments[0]);
    VectorCopy(end, segments[num_segments]);

    if (polygonal) {
        return VK_Entity_AddPolyBeam(segments, num_segments, color, width,
                                     depth_hack);
    }
    for (int i = 0; i < num_segments; i++) {
        if (!VK_Entity_AddSimpleBeam(segments[i], segments[i + 1], vieworg,
                                     color, width, depth_hack)) {
            return false;
        }
    }
    return true;
}

static bool VK_Entity_AddBeam(const entity_t *ent, const refdef_t *fd)
{
    vec3_t segments[2];
    VectorCopy(ent->origin, segments[0]);
    VectorCopy(ent->oldorigin, segments[1]);

    color_t color;
    if (ent->skinnum == -1) {
        color = ent->rgba;
    } else {
        extern uint32_t d_8to24table[256];
        color = COLOR_U32(d_8to24table[ent->skinnum & 255]);
    }
    color.a = (uint8_t)((float)color.a * Q_clipf(ent->alpha, 0.0f, 1.0f) + 0.5f);

    bool polygonal = vk_beam_style && vk_beam_style->integer;
    float width_scale = polygonal ? 0.5f : 1.2f;
    float width = (float)abs((int16_t)ent->frame) * width_scale;
    if (width <= 0.0f) {
        return true;
    }

    bool depth_hack = (ent->flags & (RF_DEPTHHACK | RF_WEAPONMODEL)) != 0;
    if (ent->flags & RF_GLOW) {
        return VK_Entity_AddLightningBeam(segments[0], segments[1], fd->vieworg,
                                          color, width, polygonal, depth_hack);
    }
    if (polygonal) {
        return VK_Entity_AddPolyBeam(segments, 1, color, width, depth_hack);
    }
    return VK_Entity_AddSimpleBeam(segments[0], segments[1], fd->vieworg,
                                   color, width, depth_hack);
}

static VkQueryPool VK_Entity_CurrentFlareQueryPool(uint32_t *out_slot)
{
    uint32_t slot = (vk_entity.ctx && vk_entity.ctx->frame_count)
        ? (vk_entity.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT)
        : 0u;
    if (out_slot) {
        *out_slot = slot;
    }
    return vk_entity.flare_query_pools[slot];
}

static void VK_Entity_PollFlareQuery(uint32_t query_index,
                                     vk_flare_state_t *state)
{
    if (!state || !state->pending || !vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    const uint32_t slot = state->query_frame_slot % VK_MAX_FRAMES_IN_FLIGHT;
    VkQueryPool pool = vk_entity.flare_query_pools[slot];
    if (!pool) {
        return;
    }

    uint64_t result[2] = { 0, 0 };
    VkResult status = vkGetQueryPoolResults(
        vk_entity.ctx->device, pool, query_index, 1,
        sizeof(result), result, sizeof(result),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (status == VK_SUCCESS && result[1]) {
        state->visible = result[0] != 0;
        state->pending = false;
    } else if (status != VK_SUCCESS && status != VK_NOT_READY) {
        Com_DPrintf("Vulkan flare query %u read failed: %d\n",
                    query_index, (int)status);
        state->visible = false;
        state->pending = false;
    }
}

static bool VK_Entity_FlareInFrustum(const refdef_t *fd,
                                     const vec3_t view_axis[3],
                                     const vec3_t origin)
{
    vec3_t relative, forward, side, normal;
    VectorSubtract(origin, fd->vieworg, relative);

    float angle = DEG2RAD(fd->fov_x * 0.5f);
    VectorScale(view_axis[0], sinf(angle), forward);
    VectorScale(view_axis[1], cosf(angle), side);
    VectorAdd(forward, side, normal);
    if (DotProduct(relative, normal) < -2.5f) {
        return false;
    }
    VectorSubtract(forward, side, normal);
    if (DotProduct(relative, normal) < -2.5f) {
        return false;
    }

    angle = DEG2RAD(fd->fov_y * 0.5f);
    VectorScale(view_axis[0], sinf(angle), forward);
    VectorScale(view_axis[2], cosf(angle), side);
    VectorAdd(forward, side, normal);
    if (DotProduct(relative, normal) < -2.5f) {
        return false;
    }
    VectorSubtract(forward, side, normal);
    return DotProduct(relative, normal) >= -2.5f;
}

static void VK_Entity_AdvanceFlare(vk_flare_state_t *state, float frametime)
{
    float target = state->visible ? 1.0f : 0.0f;
    float speed = vk_flare_fade_speed ? vk_flare_fade_speed->value : 8.0f;
    if (speed <= 0.0f) {
        state->fraction = target;
    } else if (state->fraction < target) {
        state->fraction = min(target, state->fraction + speed * frametime);
    } else if (state->fraction > target) {
        state->fraction = max(target, state->fraction - speed * frametime);
    }
}

static vk_vertex_t VK_Entity_FlareVertex(const vec3_t position, float u, float v,
                                         color_t color, uint32_t flags)
{
    vk_vertex_t vertex = {
        .uv = { u, v },
        .color = color.u32,
        .flags = flags,
        .normal = { 0, 0, 1 },
    };
    VectorCopy(position, vertex.pos);
    return vertex;
}

static bool VK_Entity_AddFlareQuery(const entity_t *ent, const refdef_t *fd,
                                    const vec3_t view_axis[3], const bsp_t *bsp,
                                    uint32_t query_index)
{
    vec3_t direction, origin;
    VectorSubtract(ent->origin, fd->vieworg, direction);
    float distance = DotProduct(direction, view_axis[0]);
    float scale = 2.5f;
    if (distance > 20.0f) {
        scale += distance * 0.004f;
    }

    VectorCopy(ent->origin, origin);
    if (bsp && bsp->nodes) {
        const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, ent->origin);
        if (leaf && (leaf->contents[0] & CONTENTS_SOLID) &&
            VectorNormalize(direction) > 0.0f) {
            VectorMA(ent->origin, -5.0f, direction, origin);
        }
    }

    vec3_t left, right, down, up, positions[4];
    VectorScale(view_axis[1], scale, left);
    VectorScale(view_axis[1], -scale, right);
    VectorScale(view_axis[2], -scale, down);
    VectorScale(view_axis[2], scale, up);
    VectorAdd3(origin, down, left, positions[0]);
    VectorAdd3(origin, up, left, positions[1]);
    VectorAdd3(origin, down, right, positions[2]);
    VectorAdd3(origin, up, right, positions[3]);

    uint32_t flags = VK_ENTITY_VERTEX_FULLBRIGHT |
                     VK_ENTITY_VERTEX_NO_SHADOW |
                     VK_ENTITY_VERTEX_NO_DLIGHT |
                     VK_ENTITY_VERTEX_NO_FOG;
    vk_vertex_t vertices[4] = {
        VK_Entity_FlareVertex(positions[0], 0.0f, 0.0f, COLOR_WHITE, flags),
        VK_Entity_FlareVertex(positions[1], 0.0f, 0.0f, COLOR_WHITE, flags),
        VK_Entity_FlareVertex(positions[2], 0.0f, 0.0f, COLOR_WHITE, flags),
        VK_Entity_FlareVertex(positions[3], 0.0f, 0.0f, COLOR_WHITE, flags),
    };

    return VK_Entity_EmitTriSpecial(&vertices[0], &vertices[1], &vertices[2],
                                    vk_entity.white_set, query_index, false, true) &&
           VK_Entity_EmitTriSpecial(&vertices[2], &vertices[1], &vertices[3],
                                    vk_entity.white_set, query_index, false, true);
}

static bool VK_Entity_AddFlareVisual(const entity_t *ent, const refdef_t *fd,
                                     const vec3_t view_axis[3], float fraction)
{
    if (fraction <= 0.0f) {
        return true;
    }

    imageflags_t image_flags = VK_UI_GetImageFlags(ent->skin);
    bool default_flare = (image_flags & IF_DEFAULT_FLARE) != 0;
    float scale = (float)(25 << (default_flare ? 1 : 0)) *
                  ent->scale[0] * fraction;

    vec3_t left, right, down, up;
    if (ent->flags & RF_FLARE_LOCK_ANGLE) {
        VectorScale(view_axis[1], scale, left);
        VectorScale(view_axis[1], -scale, right);
        VectorScale(view_axis[2], -scale, down);
        VectorScale(view_axis[2], scale, up);
    } else {
        vec3_t direction, flare_right, flare_up;
        VectorSubtract(ent->origin, fd->vieworg, direction);
        if (VectorNormalize(direction) <= 0.0f) {
            return true;
        }
        MakeNormalVectors(direction, flare_right, flare_up);
        VectorScale(flare_right, -scale, left);
        VectorScale(flare_right, scale, right);
        VectorScale(flare_up, -scale, down);
        VectorScale(flare_up, scale, up);
    }

    vec3_t positions[5];
    VectorCopy(ent->origin, positions[0]);
    VectorAdd3(ent->origin, down, left, positions[1]);
    VectorAdd3(ent->origin, up, left, positions[2]);
    VectorAdd3(ent->origin, up, right, positions[3]);
    VectorAdd3(ent->origin, down, right, positions[4]);

    color_t inner = ent->rgba;
    inner.a = (uint8_t)((128 + (default_flare ? 32 : 0)) *
                        Q_clipf(ent->alpha * fraction, 0.0f, 1.0f));
    color_t outer = inner;
    if (ent->flags & (RF_SHELL_RED | RF_SHELL_GREEN | RF_SHELL_BLUE)) {
        outer.r = outer.g = outer.b = 0;
        if (ent->flags & RF_SHELL_RED) {
            outer.r = 255;
        }
        if (ent->flags & RF_SHELL_GREEN) {
            outer.g = 255;
        }
        if (ent->flags & RF_SHELL_BLUE) {
            outer.b = 255;
        }
    }

    uint32_t flags = VK_ENTITY_VERTEX_FULLBRIGHT |
                     VK_ENTITY_VERTEX_NO_SHADOW |
                     VK_ENTITY_VERTEX_NO_DLIGHT;
    if (default_flare) {
        flags |= VK_ENTITY_VERTEX_DEFAULT_FLARE;
    }
    vk_vertex_t vertices[5] = {
        VK_Entity_FlareVertex(positions[0], 0.5f, 0.5f, inner, flags),
        VK_Entity_FlareVertex(positions[1], 0.0f, 1.0f, outer, flags),
        VK_Entity_FlareVertex(positions[2], 0.0f, 0.0f, outer, flags),
        VK_Entity_FlareVertex(positions[3], 1.0f, 0.0f, outer, flags),
        VK_Entity_FlareVertex(positions[4], 1.0f, 1.0f, outer, flags),
    };

    VkDescriptorSet set = VK_Entity_SetForImage(ent->skin);
    return VK_Entity_EmitTriSpecial(&vertices[0], &vertices[2], &vertices[3],
                                    set, UINT32_MAX, true, false) &&
           VK_Entity_EmitTriSpecial(&vertices[0], &vertices[3], &vertices[4],
                                    set, UINT32_MAX, true, false) &&
           VK_Entity_EmitTriSpecial(&vertices[0], &vertices[4], &vertices[1],
                                    set, UINT32_MAX, true, false) &&
           VK_Entity_EmitTriSpecial(&vertices[0], &vertices[1], &vertices[2],
                                    set, UINT32_MAX, true, false);
}

static bool VK_Entity_AddFlares(const refdef_t *fd, const vec3_t view_axis[3],
                                const bsp_t *bsp)
{
    uint32_t current_slot = 0;
    if (!VK_Entity_CurrentFlareQueryPool(&current_slot)) {
        return true;
    }

    uint32_t now = com_eventTime;
    for (int ei = 0; ei < fd->num_entities; ei++) {
        const entity_t *ent = &fd->entities[ei];
        if (!(ent->flags & RF_FLARE) || ent->skinnum < 0 ||
            ent->skinnum >= MAX_EDICTS) {
            continue;
        }

        uint32_t query_index = (uint32_t)ent->skinnum;
        vk_flare_state_t *state = &vk_entity.flare_states[query_index];
        VK_Entity_PollFlareQuery(query_index, state);

        if (now - state->timestamp >= 2500u) {
            state->pending = false;
            state->visible = false;
            state->fraction = 0.0f;
        }

        bool in_frustum = VK_Entity_FlareInFrustum(fd, view_axis, ent->origin);
        if (!in_frustum) {
            state->pending = false;
            state->visible = false;
        } else if (!state->pending && now - state->timestamp > 33u) {
            if (!VK_Entity_AddFlareQuery(ent, fd, view_axis, bsp, query_index)) {
                return false;
            }
            state->timestamp = now;
            state->query_frame_slot = current_slot;
            state->pending = true;
            vk_entity.flare_queries_scheduled[query_index] = true;
        }

        VK_Entity_AdvanceFlare(state, fd->frametime);
    }

    for (int ei = 0; ei < fd->num_entities; ei++) {
        const entity_t *ent = &fd->entities[ei];
        if (!(ent->flags & RF_FLARE) || ent->skinnum < 0 ||
            ent->skinnum >= MAX_EDICTS) {
            continue;
        }
        float fraction = vk_entity.flare_states[ent->skinnum].fraction;
        if (!VK_Entity_AddFlareVisual(ent, fd, view_axis, fraction)) {
            return false;
        }
    }

    return true;
}

static inline uint32_t VK_Entity_SurfEdgeVertexIndex(const bsp_t *bsp, const msurfedge_t *surfedge)
{
    const medge_t *edge = &bsp->edges[surfedge->edge];
    return surfedge->vert ? edge->v[1] : edge->v[0];
}

static const mtexinfo_t *VK_Entity_ResolveBspFaceTexinfo(const bsp_t *bsp,
                                                         const mface_t *face,
                                                         const entity_t *ent,
                                                         const refdef_t *fd)
{
    if (!bsp || !face || !face->texinfo) {
        return NULL;
    }

    const mtexinfo_t *tex = face->texinfo;
    if (bsp->q1_data) {
        if (ent && ent->frame != 0 && bsp->q1_data->texinfo_alt) {
            int ti = (int)(tex - bsp->texinfo);
            if (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_alt[ti]) {
                tex = bsp->q1_data->texinfo_alt[ti];
            }
        }
        if (tex->next && tex->numframes > 1) {
            int step = fd ? ((int)(fd->time * 5.0f) % tex->numframes) : 0;
            if (step < 0) {
                step = 0;
            }
            while (step-- > 0 && tex->next) {
                tex = tex->next;
            }
        }
        return tex;
    }

    if (tex->next && tex->numframes > 0) {
        unsigned step = (ent ? ent->frame : 0u) % (unsigned)tex->numframes;
        while (step-- > 0 && tex->next) {
            tex = tex->next;
        }
    }

    return tex;
}

static bool VK_Entity_GetBspTexinfoTexture(const bsp_t *bsp,
                                           const mtexinfo_t *texinfo,
                                           VkDescriptorSet *out_set,
                                           float *out_inv_w, float *out_inv_h,
                                           bool *out_is_transparent,
                                           bool *out_has_glowmap)
{
    if (out_set) {
        *out_set = VK_NULL_HANDLE;
    }
    if (out_inv_w) {
        *out_inv_w = 1.0f;
    }
    if (out_inv_h) {
        *out_inv_h = 1.0f;
    }
    if (out_is_transparent) {
        *out_is_transparent = false;
    }
    if (out_has_glowmap) {
        *out_has_glowmap = false;
    }

    if (!bsp || !texinfo || !texinfo->name[0] || !out_set) {
        return false;
    }

    if (!VK_Entity_EnsureBspTextureCache(bsp)) {
        return false;
    }

    int tex_index = (int)(texinfo - bsp->texinfo);
    if (tex_index < 0 || tex_index >= vk_entity.bmodel_texture_count) {
        return false;
    }

    if (vk_entity.bmodel_texture_handles[tex_index] &&
        vk_entity.bmodel_texture_sets[tex_index]) {
        *out_set = vk_entity.bmodel_texture_sets[tex_index];
        if (out_inv_w) {
            *out_inv_w = vk_entity.bmodel_texture_inv_sizes[tex_index][0];
        }
        if (out_inv_h) {
            *out_inv_h = vk_entity.bmodel_texture_inv_sizes[tex_index][1];
        }
        if (out_is_transparent) {
            *out_is_transparent = vk_entity.bmodel_texture_transparent[tex_index];
        }
        if (out_has_glowmap) {
            *out_has_glowmap =
                VK_UI_HasGlowmap(vk_entity.bmodel_texture_handles[tex_index]);
        }
        return true;
    }

    imageflags_t flags = IF_REPEAT;
    if (texinfo->draw_flags & SURF_TRANS_MASK) {
        flags |= IF_TRANSPARENT;
    } else if (Com_GameIsHeretic2() && (texinfo->c.flags & H2_SURF_ALPHA_TEXTURE)) {
        flags |= IF_TRANSPARENT;
    } else if (!(texinfo->draw_flags & SURF_WARP) && !bsp->is_sin_rbsp) {
        flags |= IF_OPAQUE;
    }
    if (texinfo->draw_flags & SURF_WARP) {
        flags |= IF_TURBULENT;
    }

    qhandle_t handle = 0;
    int tex_w = 0;
    int tex_h = 0;
    bool q1_is_fence = false;

    if (bsp->q1_data) {
        const q1_bsp_data_t *q1 = bsp->q1_data;
        int mt_idx = q1->texinfo_miptex ? q1->texinfo_miptex[tex_index] : -1;
        const q1_miptex_t *mt = (mt_idx >= 0 && mt_idx < q1->num_miptex)
                                    ? &q1->miptex[mt_idx] : NULL;
        if (!mt || !mt->rgba) {
            return false;
        }
        q1_is_fence = mt->is_fence;
        if (mt->is_fence) {
            flags &= ~IF_OPAQUE;
            flags |= IF_TRANSPARENT;
        }
        if (mt->is_warp) {
            flags |= IF_TURBULENT;
        }
        char path[MAX_QPATH];
        Q_snprintf(path, sizeof(path), "*q1tex_%08x_%d_%s",
                   bsp->checksum, mt_idx, mt->name);
        int lw = (mt->sky_layer_w > 0) ? mt->sky_layer_w : 128;
        int lh = (mt->sky_layer_h > 0) ? mt->sky_layer_h : 128;
        int reg_w = mt->is_sky ? lw : mt->width;
        int reg_h = mt->is_sky ? lh : mt->height;
        byte *reg_px = mt->is_sky ? (mt->rgba + (size_t)lw * (size_t)lh * 4u) : mt->rgba;
        const bool allow_ext = Q1_BSP_AllowExternalTextures();
        if (!mt->is_sky && allow_ext && mt->ext_path[0]) {
            handle = VK_UI_RegisterImage(mt->ext_path, IT_WALL,
                                         flags | IF_KEEP_EXTENSION | IF_OPTIONAL);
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
    } else {
        char path[MAX_QPATH];
        const char *wal_ext = bsp->is_sin_rbsp ? ".swl"
                              : bsp->is_sof_bsp ? ".m32"
                              : Com_GameIsHeretic2() ? ".m8"
                              : Com_GameIsKingpin() ? ".tga" : ".wal";
        if (Q_concat(path, sizeof(path), "textures/", texinfo->name, wal_ext) >= sizeof(path)) {
            return false;
        }

        handle = VK_UI_RegisterImage(path, IT_WALL, flags);
    }
    if (!handle) {
        return false;
    }

    VkDescriptorSet set = VK_UI_GetDescriptorSetForImage(handle);
    if (!set) {
        return false;
    }

    if (tex_w <= 0 || tex_h <= 0) {
        VK_UI_GetPicSize(&tex_w, &tex_h, handle);
        if (tex_w <= 0 || tex_h <= 0) {
            tex_w = 64;
            tex_h = 64;
        }
    }

    if (out_inv_w) {
        *out_inv_w = 1.0f / (float)tex_w;
    }
    if (out_inv_h) {
        *out_inv_h = 1.0f / (float)tex_h;
    }

    vk_entity.bmodel_texture_handles[tex_index] = handle;
    vk_entity.bmodel_texture_sets[tex_index] = set;
    vk_entity.bmodel_texture_inv_sizes[tex_index][0] = 1.0f / (float)tex_w;
    vk_entity.bmodel_texture_inv_sizes[tex_index][1] = 1.0f / (float)tex_h;
    vk_entity.bmodel_texture_transparent[tex_index] =
        q1_is_fence || VK_UI_IsImageTransparent(handle);
    if (out_is_transparent) {
        *out_is_transparent = vk_entity.bmodel_texture_transparent[tex_index];
    }
    if (out_has_glowmap) {
        *out_has_glowmap = VK_UI_HasGlowmap(handle);
    }
    *out_set = set;
    return true;
}

static bool VK_Entity_GetBspFaceTexture(const bsp_t *bsp, const mface_t *face,
                                        VkDescriptorSet *out_set,
                                        float *out_inv_w, float *out_inv_h,
                                        bool *out_is_transparent,
                                        bool *out_has_glowmap)
{
    return VK_Entity_GetBspTexinfoTexture(
        bsp, face ? face->texinfo : NULL, out_set, out_inv_w, out_inv_h,
        out_is_transparent, out_has_glowmap);
}

typedef struct {
    int face_index;
    VkDescriptorSet set;
    uint32_t flags;
    float inv_tex_w;
    float inv_tex_h;
    float face_alpha;
    bool alpha;
    bool lightmapped;
} vk_bmodel_sort_face_t;

static int VK_Entity_CompareBmodelSortFaces(const void *lhs, const void *rhs)
{
    const vk_bmodel_sort_face_t *a = (const vk_bmodel_sort_face_t *)lhs;
    const vk_bmodel_sort_face_t *b = (const vk_bmodel_sort_face_t *)rhs;
    if (a->alpha != b->alpha) {
        return a->alpha ? 1 : -1;
    }
    const uint64_t sa = VK_HandleU64(a->set);
    const uint64_t sb = VK_HandleU64(b->set);
    if (sa != sb) {
        return sa < sb ? -1 : 1;
    }
    if (a->flags != b->flags) {
        return a->flags < b->flags ? -1 : 1;
    }
    return a->face_index < b->face_index ? -1 : (a->face_index > b->face_index ? 1 : 0);
}

static bool VK_Entity_EnsureBspGpuGeometry(const bsp_t *bsp)
{
    if (!bsp || !bsp->models || !bsp->faces || !bsp->vertices ||
        !bsp->edges || !bsp->surfedges || bsp->numfaces <= 0 ||
        bsp->nummodels <= 1) {
        return false;
    }
    if (vk_entity.bmodel_gpu_bsp == bsp) {
        return vk_entity.bmodel_gpu_ready;
    }

    // This normally follows VK_Entity_ClearBspTextureCache at map change.
    // Keep the standalone guard so a caller can never destroy geometry used
    // by an already submitted frame.
    if (vk_entity.bmodel_gpu_vertex_buffer && vk_entity.ctx &&
        vk_entity.ctx->device) {
        vkDeviceWaitIdle(vk_entity.ctx->device);
    }
    VK_Entity_DestroyBspGpuGeometry();

    const size_t face_count = (size_t)bsp->numfaces;
    vk_bmodel_gpu_face_t *faces = VK_Entity_CallocArray(
        face_count, sizeof(*faces), "GPU BSP face metadata");
    byte *selected = VK_Entity_CallocArray(face_count, sizeof(*selected),
                                            "GPU BSP face selection");
    vk_bmodel_gpu_model_t *gpu_models = VK_Entity_CallocArray(
        (size_t)bsp->nummodels, sizeof(*gpu_models), "GPU BSP model metadata");
    if (!faces || !selected || !gpu_models) {
        free(faces);
        free(selected);
        free(gpu_models);
        goto fail;
    }

    bool has_inline_faces = false;
    uint32_t max_submeshes = 0;
    int max_model_faces = 0;
    for (int model_index = 1; model_index < bsp->nummodels; model_index++) {
        const mmodel_t *model = &bsp->models[model_index];
        if (!model->firstface || model->numfaces <= 0) {
            continue;
        }
        const ptrdiff_t first_face = model->firstface - bsp->faces;
        if (first_face < 0 || first_face >= bsp->numfaces ||
            model->numfaces > bsp->numfaces - first_face) {
            continue;
        }
        memset(selected + first_face, 1, (size_t)model->numfaces);
        has_inline_faces = true;
        if (model->numfaces > max_model_faces) {
            max_model_faces = model->numfaces;
        }
        max_submeshes += (uint32_t)model->numfaces;
    }
    if (!has_inline_faces) {
        free(selected);
        free(gpu_models);
        vk_entity.bmodel_gpu_bsp = bsp;
        vk_entity.bmodel_gpu_faces = faces;
        vk_entity.bmodel_gpu_face_count = bsp->numfaces;
        vk_entity.bmodel_gpu_ready = true;
        return true;
    }

    uint64_t max_vertex_count = 0;
    for (int face_index = 0; face_index < bsp->numfaces; face_index++) {
        if (!selected[face_index]) {
            continue;
        }
        const mface_t *face = &bsp->faces[face_index];
        if (!face->texinfo || !face->firstsurfedge || face->numsurfedges < 3 ||
            !face->plane || (face->texinfo->draw_flags &
                             (SURF_NODRAW | SURF_SKY))) {
            continue;
        }
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (!VK_Entity_GetBspFaceTexture(bsp, face, &set, NULL, NULL, NULL,
                                         NULL) || !set) {
            continue;
        }
        const uint64_t vertices = (uint64_t)(face->numsurfedges - 2) * 3u;
        if (vertices > UINT32_MAX - max_vertex_count) {
            Com_SetLastError("Vulkan entity: GPU BSP vertex count overflow");
            free(faces);
            free(selected);
            free(gpu_models);
            goto fail;
        }
        max_vertex_count += vertices;
    }

    vk_bmodel_gpu_vertex_t *vertices = NULL;
    if (max_vertex_count) {
        vertices = VK_Entity_CallocArray((size_t)max_vertex_count,
                                         sizeof(*vertices),
                                         "GPU BSP vertices");
        if (!vertices) {
            free(faces);
            free(selected);
            free(gpu_models);
            goto fail;
        }
    }

    vk_bmodel_gpu_submesh_t *submeshes = max_submeshes
        ? VK_Entity_CallocArray(max_submeshes, sizeof(*submeshes),
                                "GPU BSP submeshes")
        : NULL;
    vk_bmodel_sort_face_t *sort_scratch = max_model_faces > 0
        ? VK_Entity_CallocArray((size_t)max_model_faces, sizeof(*sort_scratch),
                                "GPU BSP face sort scratch")
        : NULL;
    if ((max_submeshes && !submeshes) || (max_model_faces > 0 && !sort_scratch)) {
        free(vertices);
        free(faces);
        free(selected);
        free(gpu_models);
        free(submeshes);
        free(sort_scratch);
        goto fail;
    }

    uint32_t vertex_count = 0;
    uint32_t submesh_count = 0;
    for (int model_index = 1; model_index < bsp->nummodels; model_index++) {
        const mmodel_t *model = &bsp->models[model_index];
        vk_bmodel_gpu_model_t *gpu_model = &gpu_models[model_index];
        gpu_model->first_submesh = submesh_count;
        if (!model->firstface || model->numfaces <= 0) {
            continue;
        }
        const ptrdiff_t first_face = model->firstface - bsp->faces;
        if (first_face < 0 || first_face >= bsp->numfaces ||
            model->numfaces > bsp->numfaces - first_face) {
            continue;
        }

        int sort_count = 0;
        for (int i = 0; i < model->numfaces; i++) {
            const int face_index = (int)(first_face + i);
            if (selected[face_index] != 1) {
                if (selected[face_index] == 2) {
                    gpu_model->has_non_opaque_faces = true;
                }
                continue;
            }
            selected[face_index] = 2;

            const mface_t *face = &bsp->faces[face_index];
            if (!face->texinfo || !face->firstsurfedge || face->numsurfedges < 3 ||
                !face->plane) {
                continue;
            }
            const surfflags_t surf_flags = face->texinfo->draw_flags;
            if (surf_flags & (SURF_NODRAW | SURF_SKY)) {
                continue;
            }

            float inv_tex_w = 1.0f;
            float inv_tex_h = 1.0f;
            VkDescriptorSet set = VK_NULL_HANDLE;
            bool texture_transparent = false;
            bool has_glowmap = false;
            if (!VK_Entity_GetBspFaceTexture(bsp, face, &set, &inv_tex_w,
                                             &inv_tex_h, &texture_transparent,
                                             &has_glowmap) ||
                !set) {
                continue;
            }
            if (surf_flags & SURF_N64_UV) {
                inv_tex_w *= 0.5f;
                inv_tex_h *= 0.5f;
            }

            const msurfedge_t *surfedges = face->firstsurfedge;
            if (surfedges[0].edge >= (uint32_t)bsp->numedges) {
                continue;
            }
            const uint32_t i0 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[0]);
            if (i0 >= (uint32_t)bsp->numvertices) {
                continue;
            }
            const mvertex_t *v0 = &bsp->vertices[i0];
            vec2_t first_lm_uv = { 0.0f, 0.0f };
            const bool face_lightmapped =
                face->lightmap != NULL &&
                VK_World_GetFaceLightmapUV(face, v0->point, first_lm_uv);
            uint32_t flags = 0;
            if (face_lightmapped) {
                flags |= VK_ENTITY_VERTEX_LIGHTMAP;
                if (has_glowmap) {
                    flags |= VK_ENTITY_VERTEX_GLOWMAP;
                }
            }
            const bool cutout_alphatest =
                (bsp->is_sin_rbsp || bsp->is_dk_bsp || bsp->is_anox_bsp) &&
                texture_transparent && !(surf_flags & SURF_TRANS_MASK);
            if ((surf_flags & SURF_ALPHATEST) || cutout_alphatest) {
                flags |= VK_ENTITY_VERTEX_ALPHATEST;
            }
            if (VK_World_SurfaceUsesIntensity(bsp, face)) {
                flags |= VK_ENTITY_VERTEX_INTENSITY;
            }
            if (!face_lightmapped && !(surf_flags & SURF_TRANS_MASK)) {
                flags |= VK_ENTITY_VERTEX_TEXTURE_REPLACE;
            }

            float face_alpha = (surf_flags & SURF_TRANS33)
                ? (84.0f / 255.0f)
                : (surf_flags & SURF_TRANS66) ? (168.0f / 255.0f) : 1.0f;
            if (bsp->q1_data && (surf_flags & SURF_WARP) && !(surf_flags & SURF_TRANS_MASK)) {
                int ti = (int)(face->texinfo - bsp->texinfo);
                int mt_idx = (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_miptex)
                                 ? bsp->q1_data->texinfo_miptex[ti] : -1;
                q1_liquid_type_t lt = (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex)
                                          ? bsp->q1_data->miptex[mt_idx].liquid_type
                                          : Q1_LIQUID_WATER;
                float la = Q1_CL_LiquidAlpha(lt);
                if (la < 0.99f) {
                    face_alpha = min(face_alpha, la);
                }
            }
            const bool face_is_alpha = (surf_flags & SURF_TRANS_MASK) != 0 ||
                face_alpha < 0.999f ||
                ((surf_flags & SURF_ALPHATEST) == 0 && !cutout_alphatest &&
                 texture_transparent);
            if (face_is_alpha || (flags & VK_ENTITY_VERTEX_ALPHATEST) != 0) {
                gpu_model->has_non_opaque_faces = true;
            }

            sort_scratch[sort_count++] = (vk_bmodel_sort_face_t){
                .face_index = face_index,
                .set = set,
                .flags = flags,
                .inv_tex_w = inv_tex_w,
                .inv_tex_h = inv_tex_h,
                .face_alpha = face_alpha,
                .alpha = face_is_alpha,
                .lightmapped = face_lightmapped,
            };
        }

        if (sort_count > 1) {
            qsort(sort_scratch, (size_t)sort_count, sizeof(*sort_scratch),
                  VK_Entity_CompareBmodelSortFaces);
        }

        for (int si = 0; si < sort_count; si++) {
            const vk_bmodel_sort_face_t *sf = &sort_scratch[si];
            const mface_t *face = &bsp->faces[sf->face_index];
            vk_bmodel_gpu_face_t *out_face = &faces[sf->face_index];
            out_face->first_vertex = vertex_count;

            const msurfedge_t *surfedges = face->firstsurfedge;
            const uint32_t i0 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[0]);
            const mvertex_t *v0 = &bsp->vertices[i0];
            vec3_t face_normal;
            VectorCopy(face->plane->normal, face_normal);
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorInverse(face_normal);
            }

            for (int j = 1; j < face->numsurfedges - 1; j++) {
                if (surfedges[j].edge >= (uint32_t)bsp->numedges ||
                    surfedges[j + 1].edge >= (uint32_t)bsp->numedges) {
                    continue;
                }
                const uint32_t i1 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[j]);
                const uint32_t i2 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[j + 1]);
                if (i1 >= (uint32_t)bsp->numvertices ||
                    i2 >= (uint32_t)bsp->numvertices) {
                    continue;
                }
                const mvertex_t *source_vertices[3] = {
                    v0,
                    &bsp->vertices[i1],
                    &bsp->vertices[i2],
                };
                for (int k = 0; k < 3; k++) {
                    vk_bmodel_gpu_vertex_t *out = &vertices[vertex_count++];
                    const vec3_t local = {
                        source_vertices[k]->point[0],
                        source_vertices[k]->point[1],
                        source_vertices[k]->point[2],
                    };
                    VectorCopy(local, out->pos);
                    const double tc_s = (double)local[0] * face->texinfo->axis[0][0] +
                                        (double)local[1] * face->texinfo->axis[0][1] +
                                        (double)local[2] * face->texinfo->axis[0][2] +
                                        face->texinfo->offset[0];
                    const double tc_t = (double)local[0] * face->texinfo->axis[1][0] +
                                        (double)local[1] * face->texinfo->axis[1][1] +
                                        (double)local[2] * face->texinfo->axis[1][2] +
                                        face->texinfo->offset[1];
                    out->uv[0] = (float)(tc_s * sf->inv_tex_w);
                    out->uv[1] = (float)(tc_t * sf->inv_tex_h);
                    if (sf->lightmapped) {
                        vec2_t lm_uv;
                        VK_World_GetFaceLightmapUV(face, local, lm_uv);
                        out->lm_uv[0] = lm_uv[0];
                        out->lm_uv[1] = lm_uv[1];
                    }
                    VectorCopy(face_normal, out->normal);
                    out->alpha = sf->face_alpha;
                    out->flags = sf->flags;
                }
            }
            out_face->vertex_count = vertex_count - out_face->first_vertex;
            out_face->flags = sf->flags;

            if (!gpu_model->has_non_opaque_faces && out_face->vertex_count > 0 && submeshes) {
                vk_bmodel_gpu_submesh_t *prev = (gpu_model->submesh_count > 0)
                    ? &submeshes[submesh_count - 1u] : NULL;
                if (prev && prev->set == sf->set && prev->flags == sf->flags &&
                    prev->first_vertex + prev->vertex_count == out_face->first_vertex) {
                    prev->vertex_count += out_face->vertex_count;
                } else if (submesh_count < max_submeshes) {
                    submeshes[submesh_count++] = (vk_bmodel_gpu_submesh_t){
                        .first_vertex = out_face->first_vertex,
                        .vertex_count = out_face->vertex_count,
                        .flags = sf->flags,
                        .set = sf->set,
                    };
                    gpu_model->submesh_count++;
                }
            }
        }
    }
    free(selected);
    free(sort_scratch);

    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    vk_entity_static_upload_t upload = { 0 };
    bool ok = true;
    size_t bytes = 0;
    if (vertex_count) {
        ok = VK_Entity_ArrayBytes(vertex_count, sizeof(*vertices), &bytes,
                                  "GPU BSP vertices") &&
             VK_Entity_CreateBuffer(
                 bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &buffer, &memory, NULL,
                 "vkCreateBuffer(static BSP vertex)") &&
             VK_Entity_CreateBuffer(
                 bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 &upload.staging, &upload.staging_memory, &upload.staging_mapped,
                 "vkCreateBuffer(static BSP vertex staging)");
        if (ok) {
            upload.destination = buffer;
            upload.bytes = bytes;
            upload.destination_access = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            upload.destination_stage = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
            memcpy(upload.staging_mapped, vertices, bytes);
            ok = VK_Entity_CopyStaticBuffers(&upload, 1);
        }
    }
    VK_Entity_DestroyBuffer(&upload.staging, &upload.staging_memory,
                            &upload.staging_mapped);
    free(vertices);
    if (!ok) {
        VK_Entity_DestroyBuffer(&buffer, &memory, NULL);
        free(faces);
        free(submeshes);
        free(gpu_models);
        goto fail;
    }

    vk_entity.bmodel_gpu_bsp = bsp;
    vk_entity.bmodel_gpu_faces = faces;
    vk_entity.bmodel_gpu_face_count = bsp->numfaces;
    vk_entity.bmodel_gpu_submeshes = submeshes;
    vk_entity.bmodel_gpu_submesh_count = submesh_count;
    vk_entity.bmodel_gpu_models = gpu_models;
    vk_entity.bmodel_gpu_model_count = bsp->nummodels;
    vk_entity.bmodel_gpu_vertex_buffer = buffer;
    vk_entity.bmodel_gpu_vertex_memory = memory;
    vk_entity.bmodel_gpu_vertex_count = vertex_count;
    vk_entity.bmodel_gpu_ready = true;
    if (bytes) {
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, bytes);
    }
    return true;

fail:
    vk_entity.bmodel_gpu_bsp = bsp;
    vk_entity.bmodel_gpu_failed = true;
    Com_WPrintf("Vulkan entity: static inline-BSP residency unavailable; "
                "using CPU expansion\n");
    return false;
}

static bool VK_Entity_CanUseGpuBspModel(const entity_t *ent, const refdef_t *fd,
                                        const bsp_t *bsp, const mmodel_t *model)
{
    if (!ent || !bsp || !model || !vk_entity.bmodel_gpu_ready ||
        vk_entity.bmodel_gpu_bsp != bsp || !vk_entity.bmodel_gpu_faces ||
        vk_entity.bmodel_gpu_face_count != bsp->numfaces) {
        return false;
    }

    // In Quake II, frame 0 always selects face->texinfo directly; only active
    // animation frames (or Q1 time-animated/alt textures) can differ from the
    // baked GPU face flags or inverse texture dimensions.
    if (ent->frame == 0 && !bsp->q1_data) {
        return true;
    }

    for (int i = 0; i < model->numfaces; i++) {
        const mface_t *face = &model->firstface[i];
        const ptrdiff_t face_index = face - bsp->faces;
        if (face_index < 0 || face_index >= vk_entity.bmodel_gpu_face_count ||
            !face->texinfo) {
            continue;
        }
        const vk_bmodel_gpu_face_t *gpu_face =
            &vk_entity.bmodel_gpu_faces[face_index];
        if (!gpu_face->vertex_count) {
            continue;
        }
        const mtexinfo_t *anim_tex =
            VK_Entity_ResolveBspFaceTexinfo(bsp, face, ent, fd);
        if (!anim_tex || anim_tex == face->texinfo) {
            continue;
        }

        VkDescriptorSet base_set = VK_NULL_HANDLE;
        VkDescriptorSet anim_set = VK_NULL_HANDLE;
        float base_inv_w = 1.0f, base_inv_h = 1.0f;
        float anim_inv_w = 1.0f, anim_inv_h = 1.0f;
        bool anim_has_glowmap = false;
        if (!VK_Entity_GetBspTexinfoTexture(bsp, face->texinfo, &base_set,
                                            &base_inv_w, &base_inv_h, NULL,
                                            NULL) ||
            !VK_Entity_GetBspTexinfoTexture(bsp, anim_tex, &anim_set,
                                            &anim_inv_w, &anim_inv_h, NULL,
                                            &anim_has_glowmap) ||
            !anim_set) {
            return false;
        }
        if (anim_inv_w != base_inv_w || anim_inv_h != base_inv_h) {
            return false;
        }
        if (gpu_face->flags & VK_ENTITY_VERTEX_LIGHTMAP) {
            const bool baked_glowmap =
                (gpu_face->flags & VK_ENTITY_VERTEX_GLOWMAP) != 0;
            if (anim_has_glowmap != baked_glowmap) {
                return false;
            }
        }
    }

    return true;
}

static bool VK_Entity_AddGpuBspModel(const entity_t *ent, const refdef_t *fd,
                                     const bsp_t *bsp, const mmodel_t *model,
                                     int model_index)
{
    if (!ent || !bsp || !model || !vk_entity.bmodel_gpu_ready ||
        vk_entity.bmodel_gpu_bsp != bsp || !vk_entity.bmodel_gpu_faces ||
        vk_entity.bmodel_gpu_face_count != bsp->numfaces) {
        return false;
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);
    bool no_static_lighting = false;
    const color_t entity_color = VK_Entity_LitColor(
        ent, false, false, fd ? fd->time : 0.0f, fd ? fd->rdflags : 0,
        &no_static_lighting);
    uint32_t entity_flags = VK_Entity_LightingFlags(ent, false);
    if (no_static_lighting) {
        entity_flags |= VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
    }
    // This is intentionally frame-local rather than a material property:
    // enabling a sun receiver or dynamic light on the next frame must return
    // the same static geometry to the complete lighting pipeline.
    const bool fast_lit_receivers_inactive =
        (!vk_bmodel_fast_lit || vk_bmodel_fast_lit->integer) &&
        (entity_flags & ~VK_ENTITY_VERTEX_NO_ENTITY_MODULATE) == 0 &&
        !VK_Shadow_HasActiveReceiverLighting();
    const float entity_alpha = VK_Entity_Alpha(ent);

    // Fast path for ordinary opaque inline brush models (frame 0, non-Q1,
    // positive-determinant transform, HW backface culling active): submit
    // material-grouped contiguous submeshes instead of per-face batches,
    // relying on hardware VK_CULL_MODE_FRONT_BIT and enabling cross-entity
    // GPU instancing even at different viewing angles.
    if (ent->frame == 0 && !bsp->q1_data && !(ent->flags & RF_TRANSLUCENT) &&
        entity_alpha >= 1.0f && vk_entity.ctx && vk_entity.ctx->opaque_cull_enabled &&
        vk_entity.bmodel_gpu_models && vk_entity.bmodel_gpu_submeshes &&
        model_index >= 1 && model_index < vk_entity.bmodel_gpu_model_count &&
        !vk_entity.bmodel_gpu_models[model_index].has_non_opaque_faces) {
        vec3_t cross01;
        CrossProduct(transform.scaled_axis[0], transform.scaled_axis[1], cross01);
        if (DotProduct(cross01, transform.scaled_axis[2]) > 0.0f) {
            const vk_bmodel_gpu_model_t *gpu_model =
                &vk_entity.bmodel_gpu_models[model_index];
            if (gpu_model->submesh_count == 0) {
                return true;
            }
            if (vk_entity.bmodel_instance_count == UINT32_MAX ||
                !VK_Entity_EnsureBmodelInstanceCapacity(
                    vk_entity.bmodel_instance_count + 1)) {
                return false;
            }
            const uint32_t instance_index = vk_entity.bmodel_instance_count++;
            vk_bmodel_gpu_instance_t *instance =
                &vk_entity.bmodel_instances[instance_index];
            memset(instance, 0, sizeof(*instance));
            VectorCopy(transform.origin, instance->origin);
            for (uint32_t axis = 0; axis < 3; axis++) {
                VectorCopy(transform.scaled_axis[axis],
                           instance->scaled_axis[axis]);
                VectorCopy(transform.axis[axis], instance->normal_axis[axis]);
                for (uint32_t component = 0; component < 3; component++) {
                    instance->normal_axis[axis][component] *=
                        transform.inv_scale[axis];
                }
            }
            instance->color = entity_color.u32;
            instance->flags = entity_flags;

            const uint32_t fast_lit_face_flags =
                VK_ENTITY_VERTEX_LIGHTMAP | VK_ENTITY_VERTEX_INTENSITY;
            const uint32_t texture_replace_face_flags =
                VK_ENTITY_VERTEX_TEXTURE_REPLACE | VK_ENTITY_VERTEX_INTENSITY;
            const uint32_t texture_replace_ignored_entity_flags =
                VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW |
                VK_ENTITY_VERTEX_NO_DLIGHT |
                VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
            const bool allow_texture_replace =
                (entity_flags & ~texture_replace_ignored_entity_flags) == 0;

            for (uint32_t s = 0; s < gpu_model->submesh_count; s++) {
                const vk_bmodel_gpu_submesh_t *sub =
                    &vk_entity.bmodel_gpu_submeshes[gpu_model->first_submesh + s];
                uint32_t vertex_flags = sub->flags | entity_flags;
                if (fast_lit_receivers_inactive &&
                    (sub->flags & VK_ENTITY_VERTEX_LIGHTMAP) != 0 &&
                    (sub->flags & ~fast_lit_face_flags) == 0) {
                    vertex_flags |= VK_ENTITY_VERTEX_GPU_BMODEL_FAST_LIT;
                }
                if (allow_texture_replace &&
                    (sub->flags & VK_ENTITY_VERTEX_TEXTURE_REPLACE) != 0 &&
                    (sub->flags & ~texture_replace_face_flags) == 0) {
                    vertex_flags |= VK_ENTITY_VERTEX_GPU_BMODEL_TEXTURE_REPLACE;
                }
                if (!VK_Entity_AppendGpuBmodelBatch(sub->first_vertex,
                                                     sub->vertex_count,
                                                     instance_index, sub->set,
                                                     false, false, vertex_flags)) {
                    return false;
                }
            }
            return true;
        }
    }

    vec3_t view_local = { 0.0f, 0.0f, 0.0f };
    if (fd) {
        VK_Entity_TransformPointInverseWithTransform(&transform, fd->vieworg,
                                                      view_local);
    }
    uint32_t instance_index = UINT32_MAX;

    for (int i = 0; i < model->numfaces; i++) {
        const mface_t *face = &model->firstface[i];
        const ptrdiff_t face_index = face - bsp->faces;
        if (face_index < 0 || face_index >= vk_entity.bmodel_gpu_face_count ||
            !face->texinfo || !face->plane) {
            continue;
        }
        const vk_bmodel_gpu_face_t *gpu_face =
            &vk_entity.bmodel_gpu_faces[face_index];
        if (!gpu_face->vertex_count) {
            continue;
        }

        const surfflags_t surf_flags = face->texinfo->draw_flags;
        if (surf_flags & (SURF_NODRAW | SURF_SKY)) {
            continue;
        }
        if (fd) {
            const float dot = PlaneDiffFast(view_local, face->plane);
            if ((face->drawflags & DSURF_PLANEBACK) ? (dot > 0.01f)
                                                    : (dot < -0.01f)) {
                continue;
            }
        }

        const mtexinfo_t *anim_tex =
            VK_Entity_ResolveBspFaceTexinfo(bsp, face, ent, fd);
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool texture_transparent = false;
        if (!VK_Entity_GetBspTexinfoTexture(bsp, anim_tex, &set, NULL, NULL,
                                            &texture_transparent, NULL) || !set) {
            continue;
        }
        float face_alpha = entity_alpha;
        if (bsp->q1_data && (surf_flags & SURF_WARP) && !(surf_flags & SURF_TRANS_MASK)) {
            int ti = (int)(face->texinfo - bsp->texinfo);
            int mt_idx = (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_miptex)
                             ? bsp->q1_data->texinfo_miptex[ti] : -1;
            q1_liquid_type_t lt = (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex)
                                      ? bsp->q1_data->miptex[mt_idx].liquid_type
                                      : Q1_LIQUID_WATER;
            float la = Q1_CL_LiquidAlpha(lt);
            if (la < 0.99f) {
                face_alpha = min(face_alpha, la);
            }
        } else if (surf_flags & SURF_TRANS33) {
            face_alpha = min(face_alpha, 0.33f);
        } else if (surf_flags & SURF_TRANS66) {
            face_alpha = min(face_alpha, 0.66f);
        }
        const uint8_t alpha_u8 = (uint8_t)Q_clipf(
            face_alpha * 255.0f + 0.5f, 0.0f, 255.0f);
        const bool cutout_alphatest = (bsp->is_dk_bsp || bsp->is_sin_rbsp || bsp->is_anox_bsp) &&
                                      texture_transparent &&
                                      !(surf_flags & SURF_TRANS_MASK);
        const bool alpha = (ent->flags & RF_TRANSLUCENT) || alpha_u8 < 255 ||
                           (surf_flags & SURF_TRANS_MASK) ||
                           ((surf_flags & SURF_ALPHATEST) == 0 && !cutout_alphatest &&
                            texture_transparent);

        if (instance_index == UINT32_MAX) {
            if (vk_entity.bmodel_instance_count == UINT32_MAX ||
                !VK_Entity_EnsureBmodelInstanceCapacity(
                    vk_entity.bmodel_instance_count + 1)) {
                return false;
            }
            instance_index = vk_entity.bmodel_instance_count++;
            vk_bmodel_gpu_instance_t *instance =
                &vk_entity.bmodel_instances[instance_index];
            memset(instance, 0, sizeof(*instance));
            VectorCopy(transform.origin, instance->origin);
            for (uint32_t axis = 0; axis < 3; axis++) {
                VectorCopy(transform.scaled_axis[axis],
                           instance->scaled_axis[axis]);
                VectorCopy(transform.axis[axis], instance->normal_axis[axis]);
                for (uint32_t component = 0; component < 3; component++) {
                    instance->normal_axis[axis][component] *=
                        transform.inv_scale[axis];
                }
            }
            instance->color = entity_color.u32;
            instance->flags = entity_flags;
        }

        uint32_t vertex_flags = gpu_face->flags | entity_flags;
        const uint32_t fast_lit_face_flags = VK_ENTITY_VERTEX_LIGHTMAP |
                                             VK_ENTITY_VERTEX_INTENSITY;
        if (fast_lit_receivers_inactive && !alpha &&
            (gpu_face->flags & VK_ENTITY_VERTEX_LIGHTMAP) != 0 &&
            (gpu_face->flags & ~fast_lit_face_flags) == 0) {
            vertex_flags |= VK_ENTITY_VERTEX_GPU_BMODEL_FAST_LIT;
        }
        const uint32_t texture_replace_face_flags =
            VK_ENTITY_VERTEX_TEXTURE_REPLACE | VK_ENTITY_VERTEX_INTENSITY;
        // GLS_TEXTURE_REPLACE returns before inspecting the fullbright,
        // shadow, or dynamic-light flags. Permit precisely that inert
        // lighting subset so the native path remains reachable when a
        // parity fixture (or user) enables r_fullbright; all effect-bearing
        // entity flags still select the shared fragment program.
        const uint32_t texture_replace_ignored_entity_flags =
            VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW |
            VK_ENTITY_VERTEX_NO_DLIGHT |
            VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
        if ((entity_flags & ~texture_replace_ignored_entity_flags) == 0 &&
            !alpha &&
            (gpu_face->flags & VK_ENTITY_VERTEX_TEXTURE_REPLACE) != 0 &&
            (gpu_face->flags & ~texture_replace_face_flags) == 0) {
            vertex_flags |= VK_ENTITY_VERTEX_GPU_BMODEL_TEXTURE_REPLACE;
        }
        if (!VK_Entity_AppendGpuBmodelBatch(gpu_face->first_vertex,
                                             gpu_face->vertex_count,
                                             instance_index, set, alpha, false,
                                             vertex_flags)) {
            return false;
        }
    }

    return true;
}

static bool VK_Entity_AddBspModel(const entity_t *ent, const refdef_t *fd, const bsp_t *bsp,
                                  bool depth_hack, bool weapon_model)
{
    if (!ent || !bsp || !bsp->models || !bsp->faces ||
        !bsp->vertices || !bsp->edges || !bsp->surfedges) {
        return true;
    }

    int model_index = ~ent->model;
    if (model_index < 1 || model_index >= bsp->nummodels) {
        return true;
    }

    const mmodel_t *model = &bsp->models[model_index];
    if (!model->firstface || model->numfaces <= 0) {
        return true;
    }
    if (!VK_Entity_EnsureBspTextureCache(bsp)) {
        return false;
    }

    // The static path is deliberately conservative: complex bmodel-only
    // effects retain the proven CPU-expanded path below. Ordinary doors,
    // platforms, and translucent inline models now share immutable local
    // geometry and submit one transform/light instance per entity.
    const uint64_t unsupported_gpu_flags =
        RF_SHELL_MASK | RF_OUTLINE | RF_RIMLIGHT | RF_ITEM_COLORIZE;
    if (vk_entity.gpu_bmodel_available &&
        !VK_Debug_ShowTris(VK_DEBUG_SHOWTRIS_WORLD) &&
        !(ent->flags & unsupported_gpu_flags) &&
        VK_Entity_EnsureBspGpuGeometry(bsp) &&
        VK_Entity_CanUseGpuBspModel(ent, fd, bsp, model)) {
        return VK_Entity_AddGpuBspModel(ent, fd, bsp, model, model_index);
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    vec3_t view_local = { 0.0f, 0.0f, 0.0f };
    if (fd) {
        VK_Entity_TransformPointInverseWithTransform(&transform, fd->vieworg, view_local);
    }
    bool no_static_lighting = false;
    color_t entity_color = VK_Entity_LitColor(ent, false, false,
                                              fd ? fd->time : 0.0f,
                                              fd ? fd->rdflags : 0,
                                              &no_static_lighting);

    for (int i = 0; i < model->numfaces; i++) {
        const mface_t *face = &model->firstface[i];
        if (!face || !face->texinfo || !face->firstsurfedge || face->numsurfedges < 3 || !face->plane) {
            continue;
        }

        surfflags_t surf_flags = face->texinfo->draw_flags;
        if (surf_flags & (SURF_NODRAW | SURF_SKY)) {
            continue;
        }

        if (fd) {
            const float dot = PlaneDiffFast(view_local, face->plane);
            if ((face->drawflags & DSURF_PLANEBACK) ? (dot > 0.01f) : (dot < -0.01f)) {
                continue;
            }
        }

        const mtexinfo_t *anim_tex =
            VK_Entity_ResolveBspFaceTexinfo(bsp, face, ent, fd);
        float inv_tex_w = 1.0f;
        float inv_tex_h = 1.0f;
        VkDescriptorSet set = VK_NULL_HANDLE;
        bool texture_transparent = false;
        bool has_glowmap = false;
        if (!VK_Entity_GetBspTexinfoTexture(bsp, anim_tex, &set,
                                            &inv_tex_w, &inv_tex_h,
                                            &texture_transparent,
                                            &has_glowmap)) {
            continue;
        }
        if (!set) {
            continue;
        }
        if (surf_flags & SURF_N64_UV) {
            inv_tex_w *= 0.5f;
            inv_tex_h *= 0.5f;
        }

        float alpha_f = VK_Entity_Alpha(ent);
        if (bsp->q1_data && (surf_flags & SURF_WARP) && !(surf_flags & SURF_TRANS_MASK)) {
            int ti = (int)(face->texinfo - bsp->texinfo);
            int mt_idx = (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_miptex)
                             ? bsp->q1_data->texinfo_miptex[ti] : -1;
            q1_liquid_type_t lt = (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex)
                                      ? bsp->q1_data->miptex[mt_idx].liquid_type
                                      : Q1_LIQUID_WATER;
            float la = Q1_CL_LiquidAlpha(lt);
            if (la < 0.99f) {
                alpha_f = min(alpha_f, la);
            }
        } else if (surf_flags & SURF_TRANS33) {
            alpha_f = min(alpha_f, 0.33f);
        } else if (surf_flags & SURF_TRANS66) {
            alpha_f = min(alpha_f, 0.66f);
        }
        uint8_t alpha_u8 = (uint8_t)Q_clipf(alpha_f * 255.0f + 0.5f, 0.0f, 255.0f);

        const bool cutout_alphatest = (bsp->is_dk_bsp || bsp->is_sin_rbsp || bsp->is_anox_bsp) &&
                                      texture_transparent &&
                                      !(surf_flags & SURF_TRANS_MASK);
        bool alpha = (ent->flags & RF_TRANSLUCENT) || (alpha_u8 < 255) ||
                     (surf_flags & SURF_TRANS_MASK) ||
                     ((surf_flags & SURF_ALPHATEST) == 0 && !cutout_alphatest &&
                      texture_transparent);

        vec3_t face_normal = { 0.0f, 0.0f, 1.0f };
        VectorCopy(face->plane->normal, face_normal);
        if (face->drawflags & DSURF_PLANEBACK) {
            VectorInverse(face_normal);
        }
        vec3_t world_normal;
        VK_Entity_TransformNormalWithTransform(&transform, face_normal, world_normal);

        const msurfedge_t *surfedges = face->firstsurfedge;
        if (surfedges[0].edge >= (uint32_t)bsp->numedges) {
            continue;
        }
        uint32_t i0 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[0]);
        if (i0 >= (uint32_t)bsp->numvertices) {
            continue;
        }
        const mvertex_t *v0 = &bsp->vertices[i0];
        vec2_t first_lm_uv = { 0.0f, 0.0f };
        bool face_lightmapped =
            face->lightmap != NULL &&
            VK_World_GetFaceLightmapUV(face, v0->point, first_lm_uv);
        uint32_t flags = VK_Entity_LightingFlags(ent, false);
        if (no_static_lighting && !face_lightmapped) {
            flags |= VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
        }
        if (face_lightmapped) {
            flags |= VK_ENTITY_VERTEX_LIGHTMAP;
            if (has_glowmap) {
                flags |= VK_ENTITY_VERTEX_GLOWMAP;
            }
        }
        if ((surf_flags & SURF_ALPHATEST) || cutout_alphatest) {
            flags |= VK_ENTITY_VERTEX_ALPHATEST;
        }
        if (VK_World_SurfaceUsesIntensity(bsp, face)) {
            flags |= VK_ENTITY_VERTEX_INTENSITY;
        }
        if (!face_lightmapped && !(surf_flags & SURF_TRANS_MASK)) {
            flags |= VK_ENTITY_VERTEX_TEXTURE_REPLACE;
        }

        for (int j = 1; j < face->numsurfedges - 1; j++) {
            if (surfedges[j].edge >= (uint32_t)bsp->numedges ||
                surfedges[j + 1].edge >= (uint32_t)bsp->numedges) {
                continue;
            }

            uint32_t i1 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[j]);
            uint32_t i2 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[j + 1]);
            if (i1 >= (uint32_t)bsp->numvertices || i2 >= (uint32_t)bsp->numvertices) {
                continue;
            }

            const mvertex_t *verts[3] = {
                v0,
                &bsp->vertices[i1],
                &bsp->vertices[i2],
            };

            vk_vertex_t tri[3] = { 0 };
            for (int k = 0; k < 3; k++) {
                const vec3_t local = {
                    verts[k]->point[0],
                    verts[k]->point[1],
                    verts[k]->point[2],
                };
                VK_Entity_TransformPointWithTransform(&transform, local, tri[k].pos);

                const double tc_s = (double)local[0] * face->texinfo->axis[0][0] +
                                    (double)local[1] * face->texinfo->axis[0][1] +
                                    (double)local[2] * face->texinfo->axis[0][2] +
                                    face->texinfo->offset[0];
                const double tc_t = (double)local[0] * face->texinfo->axis[1][0] +
                                    (double)local[1] * face->texinfo->axis[1][1] +
                                    (double)local[2] * face->texinfo->axis[1][2] +
                                    face->texinfo->offset[1];
                tri[k].uv[0] = (float)(tc_s * inv_tex_w);
                tri[k].uv[1] = (float)(tc_t * inv_tex_h);
                if (face_lightmapped) {
                    vec2_t lm_uv;
                    VK_World_GetFaceLightmapUV(face, local, lm_uv);
                    tri[k].lm_uv[0] = lm_uv[0];
                    tri[k].lm_uv[1] = lm_uv[1];
                }

                color_t color = face_lightmapped ? COLOR_RGBA(255, 255, 255, alpha_u8) : entity_color;
                color.a = alpha_u8;
                tri[k].color = color.u32;
                tri[k].flags = flags;
                VectorCopy(world_normal, tri[k].normal);
            }

            if (!VK_Entity_EmitTriBlend(&tri[0], &tri[1], &tri[2], set,
                                        alpha, false, depth_hack,
                                        weapon_model)) {
                return false;
            }
        }
    }

    return true;
}

static void VK_Entity_DestroyParticleTexture(void)
{
    if (vk_entity.particle_image) {
        VK_UI_UnregisterImage(vk_entity.particle_image);
        vk_entity.particle_image = 0;
    }
    vk_entity.particle_set = vk_entity.white_set;
    if (vk_entity.particle_atlas_image) {
        VK_UI_UnregisterImage(vk_entity.particle_atlas_image);
        vk_entity.particle_atlas_image = 0;
    }
    vk_entity.particle_atlas_set = VK_NULL_HANDLE;
}

static void VK_Entity_EnsureParticleAtlas(void)
{
    if (vk_entity.particle_atlas_set) {
        return;
    }
    byte *rgba = malloc(R_PARTICLE_ATLAS_WIDTH * R_PARTICLE_ATLAS_HEIGHT * 4);
    if (!rgba) {
        return;
    }
    R_Particle_GenerateEnhancedAtlasRGBA(rgba);
    vk_entity.particle_atlas_image = VK_UI_RegisterRawImage(
        "**vk_entity_particle_atlas**",
        R_PARTICLE_ATLAS_WIDTH, R_PARTICLE_ATLAS_HEIGHT,
        rgba, IT_SPRITE, IF_PERMANENT | IF_TRANSPARENT | IF_LINEAR);
    free(rgba);
    if (vk_entity.particle_atlas_image) {
        vk_entity.particle_atlas_set =
            VK_UI_GetDescriptorSetForImage(vk_entity.particle_atlas_image);
    }
}

static void VK_Entity_InitParticleTexture(void)
{
    byte pixels[VK_ENTITY_PARTICLE_TEX_SIZE * VK_ENTITY_PARTICLE_TEX_SIZE * 4];
    const int pstyle = vk_r_particles_style
        ? R_Particles_ClampStyle(vk_r_particles_style->integer)
        : R_PARTICLES_CLASSIC;
    const int shape = vk_particle_shape
        ? Cvar_ClampInteger(vk_particle_shape, 0, 2) : 0;
    int flags = IF_PERMANENT | IF_TRANSPARENT;

    if (pstyle == R_PARTICLES_SOFT || pstyle == R_PARTICLES_ENHANCED) {
        R_Particle_GenerateBasicRGBA(R_PARTICLES_SOFT, pixels);
    } else if (shape == 0 || shape == 2) {
        byte *dst = pixels;
        for (int y = 0; y < VK_ENTITY_PARTICLE_TEX_SIZE; y++) {
            for (int x = 0; x < VK_ENTITY_PARTICLE_TEX_SIZE; x++) {
                float fx = (float)x - (float)VK_ENTITY_PARTICLE_TEX_SIZE * 0.5f + 0.5f;
                float fy = (float)y - (float)VK_ENTITY_PARTICLE_TEX_SIZE * 0.5f + 0.5f;
                float alpha = 1.0f - sqrtf(fx * fx + fy * fy) /
                    (((float)(VK_ENTITY_PARTICLE_TEX_SIZE - shape) * 0.5f) - 0.5f);
                alpha *= 1 << shape;

                dst[0] = 255;
                dst[1] = 255;
                dst[2] = 255;
                // Match GL_InitParticleTexture's legacy byte truncation. The
                // additive mode compounds even one alpha level across its
                // deterministic particle field.
                dst[3] = (byte)(255.0f * Q_clipf(alpha, 0.0f,
                                                   1.0f - shape * 0.2f));
                dst += 4;
            }
        }
    } else {
        flags |= IF_NEAREST;
        R_Particle_GenerateBasicRGBA(R_PARTICLES_CLASSIC, pixels);
    }

    vk_entity.particle_image = VK_UI_RegisterRawImage("**vk_entity_particle**",
                                                       VK_ENTITY_PARTICLE_TEX_SIZE,
                                                       VK_ENTITY_PARTICLE_TEX_SIZE,
                                                       pixels, IT_SPRITE, flags | IF_PERMANENT);
    if (!vk_entity.particle_image) {
        vk_entity.particle_set = vk_entity.white_set;
        return;
    }

    vk_entity.particle_set = VK_UI_GetDescriptorSetForImage(vk_entity.particle_image);
    if (!vk_entity.particle_set) {
        VK_UI_UnregisterImage(vk_entity.particle_image);
        vk_entity.particle_image = 0;
        vk_entity.particle_set = vk_entity.white_set;
    }
}

static void VK_Entity_ParticleShapeChanged(cvar_t *self)
{
    if (!self || !vk_entity.initialized || !vk_entity.ctx ||
        !vk_entity.ctx->device) {
        return;
    }

    // Image descriptors can be referenced by either in-flight frame slot.
    // Shape changes are infrequent user configuration changes, so retire that
    // work before replacing the native particle texture.
    vkDeviceWaitIdle(vk_entity.ctx->device);
    VK_Entity_DestroyParticleTexture();
    VK_Entity_InitParticleTexture();
}

static void VK_Entity_InitBeamTexture(void)
{
    byte pixels[VK_ENTITY_BEAM_TEX_SIZE * VK_ENTITY_BEAM_TEX_SIZE * 4];
    byte *dst = pixels;

    for (int y = 0; y < VK_ENTITY_BEAM_TEX_SIZE; y++) {
        for (int x = 0; x < VK_ENTITY_BEAM_TEX_SIZE; x++) {
            float alpha = (float)abs(x - VK_ENTITY_BEAM_TEX_SIZE / 2) - 0.5f;
            alpha = 1.0f - alpha / (VK_ENTITY_BEAM_TEX_SIZE / 2.0f - 2.5f);

            dst[0] = 255;
            dst[1] = 255;
            dst[2] = 255;
            dst[3] = (byte)(255.0f * Q_clipf(alpha, 0.0f, 1.0f));
            dst += 4;
        }
    }

    vk_entity.beam_image = VK_UI_RegisterRawImage("**vk_entity_beam**",
                                                   VK_ENTITY_BEAM_TEX_SIZE,
                                                   VK_ENTITY_BEAM_TEX_SIZE,
                                                   pixels,
                                                   IT_SPRITE,
                                                   IF_PERMANENT | IF_TRANSPARENT);
    if (!vk_entity.beam_image) {
        vk_entity.beam_set = vk_entity.white_set;
        return;
    }

    vk_entity.beam_set = VK_UI_GetDescriptorSetForImage(vk_entity.beam_image);
    if (!vk_entity.beam_set) {
        VK_UI_UnregisterImage(vk_entity.beam_image);
        vk_entity.beam_image = 0;
        vk_entity.beam_set = vk_entity.white_set;
    }
}

static bool VK_Entity_AddCoronas(const refdef_t *fd, const vec3_t view_axis[3])
{
    if (!fd || (fd->rdflags & RDF_NOWORLDMODEL)) {
        return true;
    }
    VkDescriptorSet set = vk_entity.particle_set ? vk_entity.particle_set : vk_entity.white_set;
    if (!set) {
        return true;
    }
    uint32_t ml_count = 0;
    const r_map_light_t *mls = R_MapLights_GetExtractedLights(&ml_count);
    r_corona_draw_t coronas[R_CORONA_MAX_DRAW];
    uint32_t count = R_Coronas_Collect(fd, mls, ml_count, coronas, R_CORONA_MAX_DRAW);
    if (count == 0) {
        return true;
    }

    uint32_t qflags = VK_ENTITY_VERTEX_FULLBRIGHT |
                      VK_ENTITY_VERTEX_NO_SHADOW |
                      VK_ENTITY_VERTEX_NO_DLIGHT |
                      VK_ENTITY_VERTEX_BLOOM_SHELL;
    vec3_t screen_right;
    VectorNegate(view_axis[1], screen_right);
    for (uint32_t i = 0; i < count; ++i) {
        const r_corona_draw_t *co = &coronas[i];
        color_t col;
        col.r = (uint8_t)Q_clip((int)lroundf(co->color[0] * 255.0f), 0, 255);
        col.g = (uint8_t)Q_clip((int)lroundf(co->color[1] * 255.0f), 0, 255);
        col.b = (uint8_t)Q_clip((int)lroundf(co->color[2] * 255.0f), 0, 255);
        col.a = (uint8_t)Q_clip((int)lroundf(Q_clipf(co->intensity * 0.42f, 0.0f, 1.0f) * 255.0f), 0, 255);
        if (!col.a) {
            continue;
        }
        vec3_t right, up;
        VectorScale(screen_right, co->radius, right);
        VectorScale(view_axis[2], co->radius, up);
        vk_vertex_t q0 = { .uv = { 0.0f, 1.0f }, .color = col.u32, .flags = qflags, .normal = { 0, 0, 1 } };
        vk_vertex_t q1 = { .uv = { 1.0f, 1.0f }, .color = col.u32, .flags = qflags, .normal = { 0, 0, 1 } };
        vk_vertex_t q2 = { .uv = { 1.0f, 0.0f }, .color = col.u32, .flags = qflags, .normal = { 0, 0, 1 } };
        vk_vertex_t q3 = { .uv = { 0.0f, 0.0f }, .color = col.u32, .flags = qflags, .normal = { 0, 0, 1 } };
        for (int k = 0; k < 3; ++k) {
            q0.pos[k] = co->origin[k] - right[k] - up[k];
            q1.pos[k] = co->origin[k] + right[k] - up[k];
            q2.pos[k] = co->origin[k] + right[k] + up[k];
            q3.pos[k] = co->origin[k] - right[k] + up[k];
        }
        if (!VK_Entity_EmitTriBlend(&q0, &q1, &q2, set, true, true, false, false) ||
            !VK_Entity_EmitTriBlend(&q0, &q2, &q3, set, true, true, false, false)) {
            return false;
        }
    }
    return true;
}

static bool VK_Entity_AddParticles(const refdef_t *fd, const vec3_t view_axis[3])
{
    if (!fd || !fd->particles || fd->num_particles <= 0) {
        return true;
    }

    VkDescriptorSet set = vk_entity.particle_set ? vk_entity.particle_set : vk_entity.white_set;
    if (!set) {
        return true;
    }

    extern uint32_t d_8to24table[256];
    float partscale = (vk_partscale ? max(vk_partscale->value, 0.0f) : 2.0f);
    bool additive = vk_particle_style && vk_particle_style->integer;
    const int pstyle = vk_r_particles_style
        ? R_Particles_ClampStyle(vk_r_particles_style->integer)
        : R_PARTICLES_CLASSIC;
    const bool enhanced_particles = (pstyle >= R_PARTICLES_ENHANCED);
    if (enhanced_particles) {
        VK_Entity_EnsureParticleAtlas();
    }
    const bool cam_underwater = (fd->rdflags & RDF_UNDERWATER) != 0;
    const bool gpu_particles = !enhanced_particles && vk_particle_gpu_instancing &&
        vk_particle_gpu_instancing->integer && vk_entity.gpu_particle_available;
    r_rend18_params_t r18_part_p;
    R_BlueNoise_GetParams(&r18_part_p);
    const r_gi_grid_t *smoke_gi = r18_part_p.smoke_lighting ? R_MapLights_GetGiGrid() : NULL;

    for (int i = 0; i < fd->num_particles; i++) {
        const particle_t *p = &fd->particles[i];
        if (!p || p->alpha <= 0.0f || p->scale <= 0.0f) {
            continue;
        }

        vec3_t transformed;
        VectorSubtract(p->origin, fd->vieworg, transformed);
        float dist = DotProduct(transformed, view_axis[0]);

        float scale = 1.0f;
        if (dist > 20.0f) {
            scale += dist * 0.004f;
        }
        scale *= partscale * p->scale;
        color_t color;
        if (p->color == -1) {
            color = p->rgba;
        } else {
            color.u32 = d_8to24table[p->color & 0xff];
        }
        if (p->brightness > 0.0f && p->brightness != 1.0f) {
            color.r = (uint8_t)min(255, (int)(color.r * p->brightness + 0.5f));
            color.g = (uint8_t)min(255, (int)(color.g * p->brightness + 0.5f));
            color.b = (uint8_t)min(255, (int)(color.b * p->brightness + 0.5f));
        }
        color.a = (uint8_t)Q_clipf((float)color.a * Q_clipf(p->alpha, 0.0f, 1.0f),
                                   0.0f, 255.0f);
        if (!color.a) {
            continue;
        }
        /* REND-18: Environment-aware lit/absorbing smoke (fire/sparks stay emissive). */
        if (r18_part_p.smoke_lighting &&
            !(p->flags & (PART_FLAG_DECAL | PART_FLAG_ADDITIVE)) &&
            R_Rend18_IsSmokeParticle(p->color, pstyle)) {
            vec3_t env_light;
            if (smoke_gi && smoke_gi->valid) {
                float sky_w = 0.0f;
                R_MapLights_SampleGiGridCpu(smoke_gi, p->origin, env_light, &sky_w);
            } else {
                VK_World_LightPoint(p->origin, env_light);
            }
            for (int c = 0; c < 3; ++c) {
                float lum = Q_clipf(0.22f + env_light[c] * 0.95f, 0.15f, 1.15f);
                color.u8[c] = (uint8_t)Q_clip((int)((float)color.u8[c] * lum + 0.5f), 0, 255);
            }
            float env_lum = 0.299f * env_light[0] + 0.587f * env_light[1] + 0.114f * env_light[2];
            float absorb = Q_clipf(0.35f + env_lum * 0.75f, 0.20f, 1.0f);
            color.a = (uint8_t)Q_clip((int)((float)color.a * absorb + 0.5f), 0, 255);
            if (!color.a) {
                continue;
            }
        }

        if (p->image || p->flags) {
            VkDescriptorSet custom_set = p->image ? VK_Entity_SetForImage(p->image) : set;
            if (!custom_set)
                custom_set = set;
            const bool decal = (p->flags & PART_FLAG_DECAL) != 0;
            const bool custom_add = (p->flags & PART_FLAG_ADDITIVE) != 0;
            const float half = (p->flags & (PART_FLAG_WORLD_SCALE | PART_FLAG_DECAL))
                ? (max(p->scale, 0.1f) * 0.75f)
                : (scale * 0.5f);

            vec3_t origin, right, up;
            VectorCopy(p->origin, origin);
            if (decal) {
                vec3_t n, ref, t1, t2;
                VectorCopy(p->dir, n);
                if (VectorNormalize(n) < 0.001f)
                    VectorSet(n, 0.0f, 0.0f, 1.0f);
                VectorMA(origin, 0.5f, n, origin);
                if (fabsf(n[2]) > 0.9f)
                    VectorSet(ref, 1.0f, 0.0f, 0.0f);
                else
                    VectorSet(ref, 0.0f, 0.0f, 1.0f);
                CrossProduct(n, ref, t1);
                VectorNormalize(t1);
                CrossProduct(n, t1, t2);
                if (p->angle != 0.0f) {
                    float rad = DEG2RAD(p->angle);
                    float cs = cosf(rad), sn = sinf(rad);
                    for (int j = 0; j < 3; j++) {
                        right[j] = (t1[j] * cs + t2[j] * sn) * half;
                        up[j]    = (-t1[j] * sn + t2[j] * cs) * half;
                    }
                } else {
                    VectorScale(t1, half, right);
                    VectorScale(t2, half, up);
                }
            } else {
                vec3_t base_r, base_u;
                VectorNegate(view_axis[1], base_r);
                VectorCopy(view_axis[2], base_u);
                if (p->angle != 0.0f) {
                    float rad = DEG2RAD(p->angle);
                    float cs = cosf(rad), sn = sinf(rad);
                    for (int j = 0; j < 3; j++) {
                        right[j] = (base_r[j] * cs + base_u[j] * sn) * half;
                        up[j]    = (-base_r[j] * sn + base_u[j] * cs) * half;
                    }
                } else {
                    VectorScale(base_r, half, right);
                    VectorScale(base_u, half, up);
                }
            }

            uint32_t qflags = VK_ENTITY_VERTEX_FULLBRIGHT |
                              VK_ENTITY_VERTEX_NO_SHADOW |
                              VK_ENTITY_VERTEX_NO_DLIGHT;
            vk_vertex_t q0 = { .uv = { 0.0f, 1.0f }, .color = color.u32, .flags = qflags, .normal = { 0, 0, 1 } };
            vk_vertex_t q1 = { .uv = { 0.0f, 0.0f }, .color = color.u32, .flags = qflags, .normal = { 0, 0, 1 } };
            vk_vertex_t q2 = { .uv = { 1.0f, 0.0f }, .color = color.u32, .flags = qflags, .normal = { 0, 0, 1 } };
            vk_vertex_t q3 = { .uv = { 1.0f, 1.0f }, .color = color.u32, .flags = qflags, .normal = { 0, 0, 1 } };
            for (int j = 0; j < 3; j++) {
                q0.pos[j] = origin[j] - right[j] - up[j];
                q1.pos[j] = origin[j] - right[j] + up[j];
                q2.pos[j] = origin[j] + right[j] + up[j];
                q3.pos[j] = origin[j] + right[j] - up[j];
            }
            if (!VK_Entity_EmitTriBlend(&q0, &q1, &q2, custom_set, true, custom_add, false, false) ||
                !VK_Entity_EmitTriBlend(&q0, &q2, &q3, custom_set, true, custom_add, false, false)) {
                return false;
            }
            continue;
        }

        if (enhanced_particles && vk_entity.particle_atlas_set) {
            r_particle_tile_t tile;
            bool enh_add = false;
            float smult = 1.0f;
            R_Particle_ClassifyEnhanced(color, p->alpha, cam_underwater,
                                        &tile, &enh_add, &smult);
            const float half = scale * smult * 0.65f;
            vec3_t ax_r, ax_u;
            if (tile == R_PART_TILE_SPARK) {
                float ang = (float)((i * 73) & 255) * (2.0f * M_PIf / 256.0f);
                float ca = cosf(ang), sa = sinf(ang);
                for (int j = 0; j < 3; j++) {
                    ax_r[j] = (view_axis[1][j] * ca + view_axis[2][j] * sa) * (half * 1.45f);
                    ax_u[j] = (-view_axis[1][j] * sa + view_axis[2][j] * ca) * (half * 0.72f);
                }
            } else {
                VectorScale(view_axis[1], half, ax_r);
                VectorScale(view_axis[2], half, ax_u);
            }
            const float u0 = (float)tile * 0.25f + (1.0f / (float)R_PARTICLE_ATLAS_WIDTH);
            const float u1 = (float)(tile + 1) * 0.25f - (1.0f / (float)R_PARTICLE_ATLAS_WIDTH);
            uint32_t eflags = VK_ENTITY_VERTEX_FULLBRIGHT |
                              VK_ENTITY_VERTEX_NO_SHADOW |
                              VK_ENTITY_VERTEX_NO_DLIGHT;
            vk_vertex_t q0 = { .uv = { u0, 1.0f }, .color = color.u32, .flags = eflags, .normal = { 0, 0, 1 } };
            vk_vertex_t q1 = { .uv = { u1, 1.0f }, .color = color.u32, .flags = eflags, .normal = { 0, 0, 1 } };
            vk_vertex_t q2 = { .uv = { u1, 0.0f }, .color = color.u32, .flags = eflags, .normal = { 0, 0, 1 } };
            vk_vertex_t q3 = { .uv = { u0, 0.0f }, .color = color.u32, .flags = eflags, .normal = { 0, 0, 1 } };
            for (int j = 0; j < 3; j++) {
                q0.pos[j] = p->origin[j] - ax_r[j] - ax_u[j];
                q1.pos[j] = p->origin[j] + ax_r[j] - ax_u[j];
                q2.pos[j] = p->origin[j] + ax_r[j] + ax_u[j];
                q3.pos[j] = p->origin[j] - ax_r[j] + ax_u[j];
            }
            if (!VK_Entity_EmitTriBlend(&q0, &q1, &q2, vk_entity.particle_atlas_set, true, enh_add, false, false) ||
                !VK_Entity_EmitTriBlend(&q0, &q2, &q3, vk_entity.particle_atlas_set, true, enh_add, false, false)) {
                return false;
            }
            continue;
        }

        if (gpu_particles) {
            if (!VK_Entity_EnsureParticleInstanceCapacity(
                    vk_entity.particle_instance_count + 1)) {
                return false;
            }
            const uint32_t instance_index = vk_entity.particle_instance_count++;
            vk_entity.particle_instances[instance_index] =
                (vk_particle_gpu_instance_t) {
                    .origin_scale = {
                        p->origin[0], p->origin[1], p->origin[2], scale,
                    },
                    .color = color.u32,
                };
            if (!VK_Entity_AppendGpuParticleBatch(instance_index, set,
                                                  additive)) {
                return false;
            }
            continue;
        }

        const float scale2 = scale * VK_ENTITY_PARTICLE_SCALE;
        uint32_t flags = VK_ENTITY_VERTEX_FULLBRIGHT |
                         VK_ENTITY_VERTEX_NO_SHADOW |
                         VK_ENTITY_VERTEX_NO_DLIGHT;
        vk_vertex_t v0 = { .uv = { 0.0f, 0.0f }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };
        vk_vertex_t v1 = { .uv = { 0.0f, VK_ENTITY_PARTICLE_SIZE }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };
        vk_vertex_t v2 = { .uv = { VK_ENTITY_PARTICLE_SIZE, 0.0f }, .color = color.u32, .flags = flags, .normal = { 0, 0, 1 } };

        VectorMA(p->origin, scale2, view_axis[1], v0.pos);
        VectorMA(v0.pos, -scale2, view_axis[2], v0.pos);
        VectorMA(v0.pos, scale, view_axis[2], v1.pos);
        VectorMA(v0.pos, -scale, view_axis[1], v2.pos);

        if (!VK_Entity_EmitTriBlend(&v0, &v1, &v2, set, true, additive,
                                    false, false)) {
            return false;
        }
    }

    return true;
}

static qhandle_t VK_Entity_SelectMD2Skin(const entity_t *ent, const vk_md2_t *md2,
                                         int subobj_index)
{
    if (subobj_index >= 0 && subobj_index < ENTITY_MAX_SUBOBJ_SKINS &&
        ent->subobj_skins[subobj_index]) {
        return ent->subobj_skins[subobj_index];
    }
    if (ent->flags & RF_CUSTOMSKIN) {
        return ent->skin;
    }
    if (ent->skin) {
        return ent->skin;
    }
    if (!md2->skins || md2->num_skins == 0) {
        return 0;
    }
    int skinnum = ent->skinnum;
    if (skinnum < 0 || skinnum >= (int)md2->num_skins || !md2->skins[skinnum]) {
        skinnum = 0;
    }
    return md2->skins[skinnum];
}

static qhandle_t VK_Entity_SelectMD5Skin(const entity_t *ent, const vk_md5_t *md5)
{
    if (ent->flags & RF_CUSTOMSKIN) {
        return ent->skin;
    }
    if (ent->skin) {
        return ent->skin;
    }
    if (md5 && md5->skins && md5->num_skins) {
        int skinnum = ent->skinnum;
        if (skinnum < 0 || skinnum >= (int)md5->num_skins || !md5->skins[skinnum]) {
            skinnum = 0;
        }
        return md5->skins[skinnum];
    }
    return 0;
}

static bool VK_Entity_ShouldUseGpuAliasMesh(const entity_t *ent,
                                            const vk_md2_t *md2,
                                            int subobj_index)
{
    if (md2 && !md2->gpu_ready && md2->gpu_deferred &&
        vk_md2_gpu_lerp && vk_md2_gpu_lerp->integer &&
        vk_entity.gpu_md2_available) {
        vk_md2_t *mut = (vk_md2_t *)md2;
        mut->gpu_deferred = false;
        VK_Entity_SubdivideMd2Mesh(mut);
        (void)VK_Entity_CreateMd2GpuResources(mut);
    }
    if ((Com_GameIsAnachronox() || Com_GameUsesQ1Runtime()) && ent && md2 && !(ent->flags & RF_SHELL_MASK) &&
        VK_UI_IsImageTransparent(VK_Entity_SelectMD2Skin(ent, md2, subobj_index))) {
        return false;
    }
    return ent && md2 && vk_md2_gpu_lerp && vk_md2_gpu_lerp->integer &&
           vk_entity.gpu_md2_available && md2->gpu_ready &&
           !VK_Debug_ShowTris(VK_DEBUG_SHOWTRIS_MESH) &&
           !(ent->flags & (RF_OUTLINE | RF_TRANS_ADDITIVE | RF_ENVMAP | RF_MIRRORMODEL)) &&
           (!md2->script_assets || Kmq2Script_ForSkin(&md2->script_assets->script, ent->skinnum) == NULL);
}

static bool VK_Entity_AddGpuAliasMesh(const entity_t *ent, const refdef_t *fd,
                                      const vk_md2_t *md2, bool depth_hack,
                                      bool weapon_model, int subobj_index)
{
    if (!md2 || !md2->gpu_ready || !md2->num_frames || !md2->num_vertices ||
        !md2->num_indices) {
        return false;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    if (!VK_Entity_ResolveAnimationFrames(fd, md2->num_frames, ent->frame,
                                          ent->oldframe, ent->backlerp,
                                          &frame, &oldframe, &backlerp,
                                          &frontlerp)) {
        return true;
    }

    const bool shell = (ent->flags & RF_SHELL_MASK) != 0;
    const float shell_scale = shell ? VK_Entity_ShellScale(ent) : 0.0f;
    const qhandle_t skin = VK_Entity_SelectMD2Skin(ent, md2, subobj_index);
    VkDescriptorSet set = shell ? vk_entity.white_set : VK_Entity_SetForImage(skin);
    if (!set) {
        return true;
    }
    const bool integrated_rim = !shell && VK_Entity_IsIntegratedRimlight(ent);
    const bool standalone_rim = !shell && (ent->flags & RF_RIMLIGHT) && !integrated_rim;
    const bool has_glowmap = !shell && VK_UI_HasGlowmap(skin);
    const bool alpha = shell || (ent->flags & RF_TRANSLUCENT) ||
                       VK_Entity_Alpha(ent) < 1.0f;
    const bool additive = alpha && (standalone_rim || (ent->flags & (RF_BRIGHTSKIN | RF_TRANS_ADDITIVE)));
    bool no_static_lighting = false;
    const color_t color = shell ? VK_Entity_ShellColor(ent)
                                : VK_Entity_LitColor(ent, false, false,
                                                     fd ? fd->time : 0.0f,
                                                     fd ? fd->rdflags : 0,
                                                     &no_static_lighting);
    uint32_t flags = (shell
        ? (VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW |
           VK_ENTITY_VERTEX_NO_DLIGHT | VK_ENTITY_VERTEX_BLOOM_SHELL)
         : VK_Entity_LightingFlags(ent, false)) | VK_ENTITY_VERTEX_INTENSITY;
    if (no_static_lighting) {
        flags |= VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
    }
    if (shell && depth_hack) {
        flags |= VK_ENTITY_VERTEX_BLOOM_DEPTHHACK;
    }
    if (standalone_rim) {
        flags |= VK_ENTITY_VERTEX_RIMLIGHT | VK_ENTITY_VERTEX_BLOOM_RIM;
    } else if (integrated_rim) {
        const uint32_t rim_slot = VK_Entity_AllocPlayerRimSlot(ent);
        flags |= VK_ENTITY_VERTEX_PLAYER_RIM |
                 ((rim_slot & VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_MASK) <<
                  VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_SHIFT);
    }
    const bool item_colorize = !shell && (ent->flags & RF_ITEM_COLORIZE) != 0;
    const float overlay_alpha = item_colorize
        ? (ent->rgba.a * (1.0f / 255.0f)) * VK_Entity_Alpha(ent) : 0.0f;
    const bool single_pass_colorize = item_colorize && !alpha && overlay_alpha > 0.0f;
    if (single_pass_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE | VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    } else if (item_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    }
    bool dotshading = false;
    vec3_t shadedir = { 0.0f, 0.0f, 1.0f };
    if (!single_pass_colorize) {
        VK_Entity_SetupDotShading(ent, shell, &dotshading, shadedir);
    }
    if (dotshading) {
        flags |= VK_ENTITY_VERTEX_DOTSHADING;
    }
    if (has_glowmap) {
        flags |= VK_ENTITY_VERTEX_GLOWMAP;
    }
    vk_entity.current_cel_line_width =
        VK_Entity_CelShadingLineWidth(ent, fd);
    if (vk_entity.current_cel_line_width > 0.0f) {
        flags |= VK_ENTITY_VERTEX_CELSHADING;
    }

    const bool emit_second_pass = !single_pass_colorize && overlay_alpha > 0.0f;
    if (!VK_Entity_EnsureMd2InstanceCapacity(
            vk_entity.md2_instance_count + (emit_second_pass ? 2u : 1u))) {
        return false;
    }
    const uint32_t instance_index = vk_entity.md2_instance_count;
    vk_md2_gpu_instance_t *instance = &vk_entity.md2_instances[instance_index];
    memset(instance, 0, sizeof(*instance));

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);
    VectorCopy(transform.origin, instance->origin_frontlerp);
    instance->origin_frontlerp[3] = frontlerp;
    for (int axis = 0; axis < 3; axis++) {
        VectorCopy(transform.scaled_axis[axis], instance->scaled_axis[axis]);
        VectorScale(transform.axis[axis], transform.inv_scale[axis],
                    instance->normal_axis[axis]);
    }
    if (single_pass_colorize) {
        instance->shell[0] = ent->rgba.r * (1.0f / 255.0f);
        instance->shell[1] = ent->rgba.g * (1.0f / 255.0f);
        instance->shell[2] = ent->rgba.b * (1.0f / 255.0f);
        instance->shell[3] = overlay_alpha;
    } else {
        instance->shell[0] = shell_scale;
        if (dotshading) {
            instance->shell[1] = shadedir[0];
            instance->shell[2] = shadedir[1];
            instance->shell[3] = shadedir[2];
        }
    }
    color_t overlay_color = COLOR_RGBA(
        ent->rgba.r, ent->rgba.g, ent->rgba.b,
        (uint8_t)Q_clipf(overlay_alpha * 255.0f + 0.5f, 0.0f, 255.0f));
    instance->color = color.u32;
    instance->flags = flags;

    vk_entity.md2_instance_count++;
    if (!VK_Entity_AppendGpuMd2Batch(md2, frame, oldframe, instance_index,
                                     set, alpha, additive, depth_hack,
                                     weapon_model, false, flags)) {
        return false;
    }

    if (emit_second_pass) {
        const uint32_t ov_index = vk_entity.md2_instance_count;
        vk_md2_gpu_instance_t *ov = &vk_entity.md2_instances[ov_index];
        *ov = vk_entity.md2_instances[instance_index];
        ov->color = overlay_color.u32;
        uint32_t ov_flags = (flags & ~(VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE |
                                       VK_ENTITY_VERTEX_LIGHTMAP |
                                       VK_ENTITY_VERTEX_GLOWMAP |
                                       VK_ENTITY_VERTEX_DOTSHADING |
                                       VK_ENTITY_VERTEX_CELSHADING)) |
                            VK_ENTITY_VERTEX_ITEM_COLORIZE |
                            VK_ENTITY_VERTEX_FULLBRIGHT |
                            VK_ENTITY_VERTEX_NO_SHADOW |
                            VK_ENTITY_VERTEX_NO_DLIGHT;
        ov->flags = ov_flags;
        vk_entity.md2_instance_count++;
        if (!VK_Entity_AppendGpuMd2Batch(md2, frame, oldframe, ov_index,
                                         set, true, false, depth_hack,
                                         weapon_model, false, ov_flags)) {
            return false;
        }
    }
    return true;
}

static bool VK_Entity_AddAliasMesh(const entity_t *ent, const refdef_t *fd,
                                   const vk_md2_t *md2, bool depth_hack,
                                   bool weapon_model, int subobj_index)
{
    if (!md2 || !md2->positions || !md2->normals || !md2->uv || !md2->indices || !md2->num_frames) {
        return true;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    if (!VK_Entity_ResolveAnimationFrames(fd, md2->num_frames, ent->frame, ent->oldframe,
                                          ent->backlerp,
                                          &frame, &oldframe, &backlerp, &frontlerp)) {
        return true;
    }

    bool shell = (ent->flags & RF_SHELL_MASK) != 0;
    const vk_md2_script_assets_t *sa = md2->script_assets;
    const kmq2_skin_script_t *sc = (!shell && sa) ? Kmq2Script_ForSkin(&sa->script, ent->skinnum) : NULL;
    if (sc && sc->nodraw) {
        return true;
    }

    const float time_sec = fd ? fd->time : 0.0f;
    float shell_scale = shell ? VK_Entity_ShellScale(ent) : 0.0f;
    qhandle_t skin = VK_Entity_SelectMD2Skin(ent, md2, subobj_index);
    const int sc_skin_idx = (sc && ent->skinnum >= 0 && ent->skinnum < KMQ2_MAX_SCRIPT_SKINS)
        ? ent->skinnum : -1;
    if (!shell && sa && sc_skin_idx >= 0 && sa->anim_counts[sc_skin_idx] > 0) {
        float fps = sc->anim_freq > 0.0f ? sc->anim_freq : 1.0f;
        int aframe = ((int)floorf(time_sec * fps)) % sa->anim_counts[sc_skin_idx];
        if (aframe < 0) aframe += sa->anim_counts[sc_skin_idx];
        if (sa->anim_skins[sc_skin_idx][aframe]) {
            skin = sa->anim_skins[sc_skin_idx][aframe];
        }
    }
    VkDescriptorSet set = shell ? vk_entity.white_set : VK_Entity_SetForImage(skin);
    if (!set) {
        return true;
    }
    const qhandle_t script_glow_handle =
        (sa && sc_skin_idx >= 0) ? sa->glow_skins[sc_skin_idx] : 0;
    const qhandle_t script_detail_handle =
        (sa && sc_skin_idx >= 0) ? sa->detail_skins[sc_skin_idx] : 0;
    /* Suppress the auto-loaded static glowmap when a scripted glow pass is
     * active (e.g. Gravity Bone's suitcase VU meter) so the glow texture is
     * not added twice. */
    const bool has_glowmap = !shell && !script_glow_handle && VK_UI_HasGlowmap(skin);
    bool alpha = shell || (ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) ||
                 VK_Entity_Alpha(ent) < 1.0f ||
                 (sc && (sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f));
    bool no_static_lighting = false;
    color_t color = shell ? VK_Entity_ShellColor(ent)
                          : VK_Entity_LitColor(ent, false, false,
                                               time_sec,
                                               fd ? fd->rdflags : 0,
                                               &no_static_lighting);
    uint32_t flags = (shell
        ? (VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW |
           VK_ENTITY_VERTEX_NO_DLIGHT | VK_ENTITY_VERTEX_BLOOM_SHELL)
         : VK_Entity_LightingFlags(ent, false)) | VK_ENTITY_VERTEX_INTENSITY;
    if (sc) {
        if (sc->fullbright) {
            color.r = 255;
            color.g = 255;
            color.b = 255;
            flags |= VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW | VK_ENTITY_VERTEX_NO_DLIGHT;
        }
        if (sc->alpha < 1.0f) {
            color.a = (byte)Q_clip((int)(color.a * sc->alpha + 0.5f), 0, 255);
        }
        if (sc->alphatest) {
            flags |= VK_ENTITY_VERTEX_ALPHATEST;
        }
    }
    const bool skin_alphatest = (Com_GameIsAnachronox() || Com_GameUsesQ1Runtime()) && !shell && !alpha &&
                                VK_UI_IsImageTransparent(skin);
    if (skin_alphatest) {
        flags |= VK_ENTITY_VERTEX_ALPHATEST;
    }
    if (no_static_lighting) {
        flags |= VK_ENTITY_VERTEX_NO_ENTITY_MODULATE;
    }
    if (shell && depth_hack) {
        flags |= VK_ENTITY_VERTEX_BLOOM_DEPTHHACK;
    }
    const bool integrated_rim = !shell && VK_Entity_IsIntegratedRimlight(ent);
    const bool standalone_rim = !shell && (ent->flags & RF_RIMLIGHT) && !integrated_rim;
    if (standalone_rim) {
        flags |= VK_ENTITY_VERTEX_RIMLIGHT | VK_ENTITY_VERTEX_BLOOM_RIM;
    } else if (integrated_rim) {
        const uint32_t rim_slot = VK_Entity_AllocPlayerRimSlot(ent);
        flags |= VK_ENTITY_VERTEX_PLAYER_RIM |
                 ((rim_slot & VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_MASK) <<
                  VK_ENTITY_VERTEX_PLAYER_RIM_SLOT_SHIFT);
    }
    const bool cpu_item_colorize = !shell && (ent->flags & RF_ITEM_COLORIZE) != 0;
    const float cpu_overlay_alpha = cpu_item_colorize
        ? (ent->rgba.a * (1.0f / 255.0f)) * VK_Entity_Alpha(ent) : 0.0f;
    const bool cpu_single_pass_colorize =
        cpu_item_colorize && !alpha && cpu_overlay_alpha > 0.0f;
    if (cpu_single_pass_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE | VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    } else if (cpu_item_colorize) {
        flags |= VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE;
    }
    const float cpu_col_p0 = cpu_single_pass_colorize
        ? (float)((uint32_t)ent->rgba.r | ((uint32_t)ent->rgba.g << 8)) : 0.0f;
    const float cpu_col_p1 = cpu_single_pass_colorize
        ? (float)((uint32_t)ent->rgba.b |
                  ((uint32_t)(uint8_t)Q_clipf(cpu_overlay_alpha * 255.0f + 0.5f, 0.0f, 255.0f) << 8))
        : 0.0f;
    if (has_glowmap) {
        flags |= VK_ENTITY_VERTEX_GLOWMAP;
    }
    vk_entity.current_cel_line_width =
        VK_Entity_CelShadingLineWidth(ent, fd);
    if (vk_entity.current_cel_line_width > 0.0f) {
        flags |= VK_ENTITY_VERTEX_CELSHADING;
    }
    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);
    bool additive = alpha && (standalone_rim ||
                              (ent->flags & (RF_BRIGHTSKIN | RF_TRANS_ADDITIVE)) ||
                              (sc && sc->blend_add));
    const bool alpha_depth_write =
        alpha && !additive && !shell &&
        !(ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) &&
        VK_Entity_Alpha(ent) >= 1.0f &&
        (sc && sc->blend_alpha && sc->alpha >= 1.0f);
    bool dotshade = false;
    vec3_t shadedir = { 0.0f, 0.0f, 1.0f };
    VK_Entity_SetupDotShading(ent, shell, &dotshade, shadedir);

    const bool twosided = (sc && sc->twosided) || (Com_GameIsAnachronox() && skin_alphatest);
    /* Vulkan alpha pipelines already use VK_CULL_MODE_NONE; duplicating
     * reversed triangles on alpha passes would double-blend translucent
     * surfaces (such as Gravity Bone's waiter glassware). */
    const bool emit_backfaces = twosided && !alpha;
    const bool mirrored = (ent->flags & RF_MIRRORMODEL) != 0;
    const bool has_tcmod = sc && (sc->has_tcmod_scroll || sc->has_tcmod_turb ||
                                  sc->has_tcmod_rotate || sc->has_tcmod_scale ||
                                  sc->has_tcmod_stretch);
    const bool has_envmap = !shell && ((sc && sc->envmap > 0.0f) || (ent->flags & RF_ENVMAP));
    const bool has_extra_pass = (script_glow_handle != 0) || (script_detail_handle != 0) ||
                                has_envmap || (sc && sc->nodiffuse);

    // Most MD2 instances have one material pass. Preserve the expanded path
    // for colorize/outline layering, but otherwise upload one transformed
    // vertex per source vertex and submit the native index list directly.
    if (!(ent->flags & (RF_ITEM_COLORIZE | RF_OUTLINE)) &&
        !has_extra_pass && md2->num_vertices && md2->num_indices) {
        const uint32_t needed_indices = emit_backfaces ? (md2->num_indices * 2u) : md2->num_indices;
        if (md2->num_vertices > UINT32_MAX - vk_entity.vertex_count ||
            needed_indices > UINT32_MAX - vk_entity.index_count) {
            Com_SetLastError("Vulkan entity: indexed MD2 stream count overflow");
            return false;
        }
        if (!VK_Entity_EnsureVertexCapacity(vk_entity.vertex_count + md2->num_vertices) ||
            !VK_Entity_EnsureIndexCapacity(vk_entity.index_count + needed_indices)) {
            return false;
        }

        const uint32_t first_vertex = vk_entity.vertex_count;
        const uint32_t first_index = vk_entity.index_count;
        for (uint32_t idx = 0; idx < md2->num_vertices; idx++) {
            size_t frame_offset = 0;
            size_t oldframe_offset = 0;
            size_t uv_offset = 0;
            if (!VK_Entity_MD2VectorOffset(md2, frame, idx, &frame_offset) ||
                !VK_Entity_MD2VectorOffset(md2, oldframe, idx, &oldframe_offset) ||
                !VK_Entity_ArrayBytes((size_t)idx, 2, &uv_offset, "MD2 UV offset")) {
                return false;
            }

            const float *p0 = &md2->positions[frame_offset];
            const float *p1 = &md2->positions[oldframe_offset];
            const float *n0 = &md2->normals[frame_offset];
            const float *n1 = &md2->normals[oldframe_offset];
            vec3_t local = {
                p0[0] * frontlerp + p1[0] * backlerp,
                p0[1] * frontlerp + p1[1] * backlerp,
                p0[2] * frontlerp + p1[2] * backlerp,
            };
            vec3_t local_normal = {
                n0[0] * frontlerp + n1[0] * backlerp,
                n0[1] * frontlerp + n1[1] * backlerp,
                n0[2] * frontlerp + n1[2] * backlerp,
            };
            if (shell) {
                VectorMA(local, shell_scale, local_normal, local);
            }

            vk_vertex_t *vertex = &vk_entity.vertices[vk_entity.vertex_count++];
            memset(vertex, 0, sizeof(*vertex));
            VK_Entity_TransformPointWithTransform(&transform, local, vertex->pos);
            VK_Entity_TransformNormalWithTransform(&transform, local_normal, vertex->normal);
            float u = md2->uv[uv_offset + 0];
            float v = md2->uv[uv_offset + 1];
            if (has_tcmod) {
                Kmq2Script_EvalUV(sc, time_sec, u, v, &u, &v);
            }
            vertex->uv[0] = u;
            vertex->uv[1] = v;
            vertex->color = dotshade
                ? VK_Entity_ApplyDotShading(color, local_normal, shadedir).u32
                : color.u32;
            vertex->flags = flags;
        }

        for (uint32_t i = 0; i + 2 < md2->num_indices; i += 3) {
            const uint32_t i0 = md2->indices[i + 0];
            const uint32_t i1 = md2->indices[i + 1];
            const uint32_t i2 = md2->indices[i + 2];
            if (i0 >= md2->num_vertices || i1 >= md2->num_vertices ||
                i2 >= md2->num_vertices) {
                continue;
            }
            if (mirrored) {
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i0;
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i2;
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i1;
                if (emit_backfaces) {
                    vk_entity.indices[vk_entity.index_count++] = (uint16_t)i0;
                    vk_entity.indices[vk_entity.index_count++] = (uint16_t)i1;
                    vk_entity.indices[vk_entity.index_count++] = (uint16_t)i2;
                }
            } else {
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i0;
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i1;
                vk_entity.indices[vk_entity.index_count++] = (uint16_t)i2;
                if (emit_backfaces) {
                    vk_entity.indices[vk_entity.index_count++] = (uint16_t)i0;
                    vk_entity.indices[vk_entity.index_count++] = (uint16_t)i2;
                    vk_entity.indices[vk_entity.index_count++] = (uint16_t)i1;
                }
            }
        }

        const uint32_t index_count = vk_entity.index_count - first_index;
        if (!index_count) {
            vk_entity.vertex_count = first_vertex;
            return true;
        }
        return VK_Entity_AppendIndexedBatch(first_vertex, md2->num_vertices,
                                            first_index, index_count, set,
                                            alpha, additive, alpha_depth_write,
                                            depth_hack, weapon_model);
    }

    uint32_t model_first_vertex = vk_entity.vertex_count;

    VkDescriptorSet script_glow_set = script_glow_handle ? VK_Entity_SetForImage(script_glow_handle) : VK_NULL_HANDLE;
    VkDescriptorSet script_detail_set = script_detail_handle ? VK_Entity_SetForImage(script_detail_handle) : VK_NULL_HANDLE;
    const float glow_wave = (sc && script_glow_set) ? Kmq2Script_EvalWave(&sc->glow_wave, time_sec) : 0.0f;
    const byte glow_c = (byte)Q_clip((int)(glow_wave * 255.0f + 0.5f), 0, 255);
    const color_t glow_color = COLOR_RGBA(glow_c, glow_c, glow_c, color.a);

    VkDescriptorSet env_set = VK_NULL_HANDLE;
    color_t env_color = COLOR_RGBA(0, 0, 0, 0);
    vec3_t env_cam_fwd = { 1.0f, 0.0f, 0.0f };
    vec3_t env_cam_right = { 0.0f, -1.0f, 0.0f };
    vec3_t env_cam_up = { 0.0f, 0.0f, 1.0f };
    vec3_t env_vieworg = { 0.0f, 0.0f, 0.0f };
    if (has_envmap) {
        if (vk_entity.envmap_registration_sequence != vk_entity.registration_sequence) {
            vk_entity.envmap_image = VK_UI_RegisterImage("gfx/envmap.tga", IT_SKIN,
                                                         IF_OPTIONAL | IF_TURBULENT);
            vk_entity.envmap_registration_sequence = vk_entity.registration_sequence;
        }
        qhandle_t env_handle = vk_entity.envmap_image;
        if (env_handle) {
            env_set = VK_Entity_SetForImage(env_handle);
            float env_a = (sc && sc->envmap > 0.0f) ? sc->envmap : 0.35f;
            byte ec = (byte)Q_clip((int)(env_a * (float)color.a + 0.5f), 0, 255);
            env_color = COLOR_RGBA(255, 255, 255, ec);
            if (fd) {
                VectorCopy(fd->vieworg, env_vieworg);
                AngleVectors(fd->viewangles, env_cam_fwd, env_cam_right, env_cam_up);
            }
        }
    }

    for (uint32_t i = 0; i + 2 < md2->num_indices; i += 3) {
        vk_vertex_t tri[3] = { 0 };
        bool valid_tri = true;
        for (uint32_t j = 0; j < 3; j++) {
            uint32_t idx = md2->indices[i + j];
            if (idx >= md2->num_vertices) {
                valid_tri = false;
                break;
            }
            size_t frame_offset = 0;
            size_t oldframe_offset = 0;
            size_t uv_offset = 0;
            if (!VK_Entity_MD2VectorOffset(md2, frame, idx, &frame_offset) ||
                !VK_Entity_MD2VectorOffset(md2, oldframe, idx, &oldframe_offset) ||
                !VK_Entity_ArrayBytes((size_t)idx, 2, &uv_offset, "MD2 UV offset")) {
                valid_tri = false;
                break;
            }

            const float *p0 = &md2->positions[frame_offset];
            const float *p1 = &md2->positions[oldframe_offset];
            const float *n0 = &md2->normals[frame_offset];
            const float *n1 = &md2->normals[oldframe_offset];
            vec3_t local = {
                p0[0] * frontlerp + p1[0] * backlerp,
                p0[1] * frontlerp + p1[1] * backlerp,
                p0[2] * frontlerp + p1[2] * backlerp,
            };
            vec3_t local_normal = {
                n0[0] * frontlerp + n1[0] * backlerp,
                n0[1] * frontlerp + n1[1] * backlerp,
                n0[2] * frontlerp + n1[2] * backlerp,
            };
            if (shell) {
                VectorMA(local, shell_scale, local_normal, local);
            }
            VK_Entity_TransformPointWithTransform(&transform, local, tri[j].pos);
            VK_Entity_TransformNormalWithTransform(&transform, local_normal, tri[j].normal);
            float u = md2->uv[uv_offset + 0];
            float v = md2->uv[uv_offset + 1];
            if (has_tcmod) {
                Kmq2Script_EvalUV(sc, time_sec, u, v, &u, &v);
            }
            tri[j].uv[0] = u;
            tri[j].uv[1] = v;
            tri[j].lm_uv[0] = cpu_col_p0;
            tri[j].lm_uv[1] = cpu_col_p1;
            tri[j].color = (dotshade && !cpu_single_pass_colorize)
                ? VK_Entity_ApplyDotShading(color, local_normal, shadedir).u32
                : color.u32;
            tri[j].flags = flags;
        }

        if (!valid_tri) {
            continue;
        }

        const int i1 = mirrored ? 2 : 1;
        const int i2 = mirrored ? 1 : 2;

        /* Match OpenGL's default backface culling for scripted translucent meshes
         * (e.g., Gravity Bone's win_32x64 rain windows) that do not declare
         * 'twosided', since Vulkan's alpha pipeline uses VK_CULL_MODE_NONE. */
        if (sc && alpha && !twosided && !weapon_model && fd) {
            vec3_t e1, e2, fn, view_to_tri;
            VectorSubtract(tri[i1].pos, tri[0].pos, e1);
            VectorSubtract(tri[i2].pos, tri[0].pos, e2);
            CrossProduct(e1, e2, fn);
            VectorSubtract(tri[0].pos, fd->vieworg, view_to_tri);
            if (DotProduct(fn, view_to_tri) <= 0.0f) {
                continue;
            }
        }

        if (!(sc && sc->nodiffuse)) {
            if (alpha_depth_write) {
                if (!VK_Entity_EmitTriAlphaDepthWrite(&tri[0], &tri[i1], &tri[i2],
                                                      set, depth_hack,
                                                      weapon_model)) {
                    return false;
                }
            } else {
                if (!VK_Entity_EmitTriBlend(&tri[0], &tri[i1], &tri[i2], set,
                                            alpha, additive, depth_hack,
                                            weapon_model)) {
                    return false;
                }
                if (emit_backfaces) {
                    if (!VK_Entity_EmitTriBlend(&tri[0], &tri[i2], &tri[i1], set,
                                                alpha, additive, depth_hack,
                                                weapon_model)) {
                        return false;
                    }
                }
            }
        }

        if (script_detail_set && sc) {
            vk_vertex_t dtri[3] = { tri[0], tri[1], tri[2] };
            for (int k = 0; k < 3; k++) {
                dtri[k].uv[0] *= sc->detail_scale[0];
                dtri[k].uv[1] *= sc->detail_scale[1];
                dtri[k].color = COLOR_WHITE.u32;
                dtri[k].flags = (flags & ~VK_ENTITY_VERTEX_GLOWMAP) |
                                VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW | VK_ENTITY_VERTEX_NO_DLIGHT;
            }
            if (!VK_Entity_EmitTriMod2x(&dtri[0], &dtri[i1], &dtri[i2], script_detail_set,
                                        depth_hack, weapon_model)) {
                return false;
            }
        }

        if (script_glow_set && glow_c > 0) {
            vk_vertex_t gtri[3] = { tri[0], tri[1], tri[2] };
            for (int k = 0; k < 3; k++) {
                gtri[k].color = glow_color.u32;
                gtri[k].flags = (flags & ~VK_ENTITY_VERTEX_GLOWMAP) |
                                VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW | VK_ENTITY_VERTEX_NO_DLIGHT;
            }
            if (!VK_Entity_EmitTriBlend(&gtri[0], &gtri[i1], &gtri[i2], script_glow_set,
                                        true, true, depth_hack, weapon_model)) {
                return false;
            }
        }

        if (env_set && env_color.a > 0) {
            vk_vertex_t etri[3] = { tri[0], tri[1], tri[2] };
            for (int k = 0; k < 3; k++) {
                vec3_t u, n, refl;
                VectorSubtract(etri[k].pos, env_vieworg, u);
                if (VectorNormalize(u) < 1e-4f)
                    VectorCopy(env_cam_fwd, u);
                VectorCopy(etri[k].normal, n);
                if (VectorNormalize(n) < 1e-4f)
                    VectorSet(n, 0.0f, 0.0f, 1.0f);
                float ndotu = DotProduct(n, u);
                VectorMA(u, -2.0f * ndotu, n, refl);
                float rx = DotProduct(refl, env_cam_right);
                float ry = DotProduct(refl, env_cam_up);
                float rz = -DotProduct(refl, env_cam_fwd);
                float m = 2.0f * sqrtf(rx * rx + ry * ry + (rz + 1.0f) * (rz + 1.0f));
                if (m < 1e-4f)
                    m = 1e-4f;
                etri[k].uv[0] = rx / m + 0.5f;
                etri[k].uv[1] = 0.5f - ry / m;
                etri[k].color = env_color.u32;
                etri[k].flags = (flags & ~VK_ENTITY_VERTEX_GLOWMAP) |
                                VK_ENTITY_VERTEX_FULLBRIGHT | VK_ENTITY_VERTEX_NO_SHADOW | VK_ENTITY_VERTEX_NO_DLIGHT;
            }
            if (!VK_Entity_EmitTriBlend(&etri[0], &etri[i1], &etri[i2], env_set,
                                        true, false, depth_hack, weapon_model)) {
                return false;
            }
        }
    }

    uint32_t model_vertex_count = vk_entity.vertex_count - model_first_vertex;

    if (!cpu_single_pass_colorize && !shell && (ent->flags & RF_ITEM_COLORIZE) &&
        !VK_Entity_EmitItemColorizeOverlay(
            model_first_vertex, model_vertex_count,
            set, ent, depth_hack, weapon_model)) {
        return false;
    }
    if ((ent->flags & RF_OUTLINE) &&
        !VK_Entity_EmitOutline(
            model_first_vertex, model_vertex_count, ent, fd,
            depth_hack, weapon_model)) {
        return false;
    }

    return true;
}

static bool VK_Entity_EnsureTempShadowVertices(uint32_t num_vertices)
{
    if (num_vertices <= vk_entity.temp_shadow_vertex_capacity &&
        vk_entity.temp_shadow_vertices) {
        return true;
    }

    vec3_t *new_vertices = VK_Entity_ReallocArray(
        vk_entity.temp_shadow_vertices, num_vertices, sizeof(*new_vertices),
        "temporary shadow vertices");
    if (!new_vertices) {
        return false;
    }
    vk_entity.temp_shadow_vertices = new_vertices;
    vk_entity.temp_shadow_vertex_capacity = num_vertices;
    return true;
}

static bool VK_Entity_EmitShadowAliasMesh(const entity_t *ent, const refdef_t *fd,
                                          const vk_md2_t *md2,
                                          vk_entity_shadow_emit_triangle_fn emit,
                                          void *userdata)
{
    if (!md2 || !md2->positions || !md2->indices || !md2->num_frames ||
        !md2->num_vertices) {
        return true;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    if (!VK_Entity_ResolveAnimationFrames(fd, md2->num_frames, ent->frame, ent->oldframe,
                                          ent->backlerp,
                                          &frame, &oldframe, &backlerp, &frontlerp)) {
        return true;
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    if (VK_Entity_EnsureTempShadowVertices(md2->num_vertices)) {
        size_t frame_base = 0;
        size_t oldframe_base = 0;
        if (VK_Entity_MD2VectorOffset(md2, frame, 0, &frame_base) &&
            VK_Entity_MD2VectorOffset(md2, oldframe, 0, &oldframe_base)) {
            const float *frame_pos = &md2->positions[frame_base];
            const float *oldframe_pos = &md2->positions[oldframe_base];
            if (frame == oldframe) {
                for (uint32_t v = 0; v < md2->num_vertices; v++) {
                    const float *p = &frame_pos[(size_t)v * 3u];
                    VK_Entity_TransformPointWithTransform(
                        &transform, p, vk_entity.temp_shadow_vertices[v]);
                }
            } else {
                for (uint32_t v = 0; v < md2->num_vertices; v++) {
                    const float *p0 = &frame_pos[(size_t)v * 3u];
                    const float *p1 = &oldframe_pos[(size_t)v * 3u];
                    vec3_t local = {
                        p0[0] * frontlerp + p1[0] * backlerp,
                        p0[1] * frontlerp + p1[1] * backlerp,
                        p0[2] * frontlerp + p1[2] * backlerp,
                    };
                    VK_Entity_TransformPointWithTransform(
                        &transform, local, vk_entity.temp_shadow_vertices[v]);
                }
            }

            for (uint32_t i = 0; i + 2 < md2->num_indices; i += 3) {
                uint32_t i0 = md2->indices[i + 0];
                uint32_t i1 = md2->indices[i + 1];
                uint32_t i2 = md2->indices[i + 2];
                if (i0 >= md2->num_vertices || i1 >= md2->num_vertices ||
                    i2 >= md2->num_vertices) {
                    continue;
                }
                if (!emit(vk_entity.temp_shadow_vertices[i0],
                          vk_entity.temp_shadow_vertices[i1],
                          vk_entity.temp_shadow_vertices[i2],
                          NULL, NULL, userdata)) {
                    return false;
                }
            }
            return true;
        }
    }

    for (uint32_t i = 0; i + 2 < md2->num_indices; i += 3) {
        vec3_t tri[3];
        bool valid_tri = true;
        for (uint32_t j = 0; j < 3; j++) {
            uint32_t idx = md2->indices[i + j];
            if (idx >= md2->num_vertices) {
                valid_tri = false;
                break;
            }
            size_t frame_offset = 0;
            size_t oldframe_offset = 0;
            if (!VK_Entity_MD2VectorOffset(md2, frame, idx, &frame_offset) ||
                !VK_Entity_MD2VectorOffset(md2, oldframe, idx, &oldframe_offset)) {
                valid_tri = false;
                break;
            }

            const float *p0 = &md2->positions[frame_offset];
            const float *p1 = &md2->positions[oldframe_offset];
            vec3_t local = {
                p0[0] * frontlerp + p1[0] * backlerp,
                p0[1] * frontlerp + p1[1] * backlerp,
                p0[2] * frontlerp + p1[2] * backlerp,
            };
            VK_Entity_TransformPointWithTransform(&transform, local, tri[j]);
        }

        if (valid_tri && !emit(tri[0], tri[1], tri[2], NULL, NULL,
                               userdata)) {
            return false;
        }
    }

    return true;
}

#if USE_MD5
static bool VK_Entity_EmitShadowMD5(const entity_t *ent, const refdef_t *fd,
                                    const vk_model_t *model,
                                    vk_entity_shadow_emit_triangle_fn emit,
                                    void *userdata)
{
    if (!ent || !model || !model->md5.loaded) {
        return true;
    }

    const vk_md5_t *md5 = &model->md5;
    if (!md5->num_meshes || !md5->num_joints || !md5->num_frames ||
        !md5->meshes || !md5->skeleton_frames) {
        return true;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    const vk_md2_t *base_mesh = VK_Entity_PrimaryAliasMesh(model);
    uint32_t frame_count = (base_mesh && base_mesh->num_frames) ? base_mesh->num_frames : md5->num_frames;
    if (!VK_Entity_ResolveAnimationFrames(fd, frame_count, ent->frame, ent->oldframe,
                                          ent->backlerp,
                                          &frame, &oldframe, &backlerp, &frontlerp)) {
        return true;
    }

    const vk_md5_joint_t *skeleton = VK_Entity_LerpMD5Skeleton(md5, oldframe, frame, backlerp, frontlerp);
    if (!skeleton) {
        return false;
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    for (uint32_t i = 0; i < md5->num_meshes; i++) {
        if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
            (i < 16u && (ent->hidden_mesh_mask & (1u << i)))) {
            continue;
        }
        const vk_md5_mesh_t *mesh = &md5->meshes[i];
        if (!mesh->num_indices || !mesh->vertices || !mesh->indices ||
            !mesh->weights || !mesh->jointnums) {
            continue;
        }
        if (!VK_Entity_EnsureTempMD5Vertices(mesh->num_verts)) {
            return false;
        }

        for (uint32_t idx = 0; idx < mesh->num_verts; idx++) {
            vec3_t local_pos;
            VK_Entity_MD5Vertex(mesh, skeleton, md5->num_joints, idx,
                                local_pos, NULL);
            VK_Entity_TransformPointWithTransform(
                &transform, local_pos, vk_entity.temp_md5_vertices[idx].pos);
        }

        for (uint32_t tri_idx = 0; tri_idx + 2 < mesh->num_indices; tri_idx += 3) {
            vec3_t tri[3];
            bool valid_tri = true;
            for (uint32_t j = 0; j < 3; j++) {
                uint32_t idx = mesh->indices[tri_idx + j];
                if (idx >= mesh->num_verts) {
                    valid_tri = false;
                    break;
                }

                VectorCopy(vk_entity.temp_md5_vertices[idx].pos, tri[j]);
            }

            if (valid_tri && !emit(tri[0], tri[1], tri[2], NULL, NULL,
                                   userdata)) {
                return false;
            }
        }
    }

    return true;
}
#endif

static bool VK_Entity_EmitShadowBspModel(const entity_t *ent, const bsp_t *bsp,
                                         vk_entity_shadow_emit_triangle_fn emit,
                                         void *userdata)
{
    if (!ent || !bsp || !bsp->models || !bsp->faces ||
        !bsp->vertices || !bsp->edges || !bsp->surfedges) {
        return true;
    }

    int model_index = ~ent->model;
    if (model_index < 1 || model_index >= bsp->nummodels) {
        return true;
    }

    const mmodel_t *model = &bsp->models[model_index];
    if (!model->firstface || model->numfaces <= 0) {
        return true;
    }

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);

    for (int i = 0; i < model->numfaces; i++) {
        const mface_t *face = &model->firstface[i];
        if (!face || !face->firstsurfedge || face->numsurfedges < 3) {
            continue;
        }

        surfflags_t surf_flags = face->texinfo ? face->texinfo->draw_flags : 0;
        if ((face->drawflags | surf_flags) & (SURF_NODRAW | SURF_SKY | SURF_TRANS_MASK)) {
            continue;
        }

        const msurfedge_t *surfedges = face->firstsurfedge;
        if (surfedges[0].edge >= (uint32_t)bsp->numedges) {
            continue;
        }
        uint32_t i0 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[0]);
        if (i0 >= (uint32_t)bsp->numvertices) {
            continue;
        }
        const mvertex_t *v0 = &bsp->vertices[i0];

        for (int j = 1; j < face->numsurfedges - 1; j++) {
            if (surfedges[j].edge >= (uint32_t)bsp->numedges ||
                surfedges[j + 1].edge >= (uint32_t)bsp->numedges) {
                continue;
            }

            uint32_t i1 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[j]);
            uint32_t i2 = VK_Entity_SurfEdgeVertexIndex(bsp, &surfedges[j + 1]);
            if (i1 >= (uint32_t)bsp->numvertices || i2 >= (uint32_t)bsp->numvertices) {
                continue;
            }

            const mvertex_t *verts[3] = {
                v0,
                &bsp->vertices[i1],
                &bsp->vertices[i2],
            };

            vec3_t tri[3];
            vec3_t texture_points[3];
            for (int k = 0; k < 3; k++) {
                VectorSet(texture_points[k],
                    verts[k]->point[0],
                    verts[k]->point[1],
                    verts[k]->point[2]);
                VK_Entity_TransformPointWithTransform(&transform,
                                                       texture_points[k], tri[k]);
            }

            if (!emit(tri[0], tri[1], tri[2], face, texture_points,
                      userdata)) {
                return false;
            }
        }
    }

    return true;
}

bool VK_Entity_EmitShadowCaster(const entity_t *ent, const refdef_t *fd,
                                const bsp_t *world_bsp,
                                vk_entity_shadow_emit_triangle_fn emit,
                                void *userdata)
{
    if (!vk_entity.initialized || !ent || !emit) {
        return true;
    }

    if (ent->model & BIT(31)) {
        return VK_Entity_EmitShadowBspModel(ent, world_bsp, emit, userdata);
    }

    if (ent->model <= 0 || ent->model > vk_entity.num_models) {
        return true;
    }

    const vk_model_t *model = &vk_entity.models[ent->model - 1];
    if (!model->type) {
        return true;
    }

    if (model->type == VK_MODEL_MD2 || model->type == VK_MODEL_MD3) {
#if USE_MD5
        if (VK_Entity_ShouldUseMD5(ent, fd, model)) {
            return VK_Entity_EmitShadowMD5(ent, fd, model, emit, userdata);
        }
#endif
        if (model->type == VK_MODEL_MD2) {
            return VK_Entity_EmitShadowAliasMesh(ent, fd, &model->md2, emit, userdata);
        }
    }
    if (model->type == VK_MODEL_MD3) {
        for (uint32_t m = 0; m < model->md3.num_meshes; m++) {
            if ((m < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(m))) ||
                (m < 16u && (ent->hidden_mesh_mask & (1u << m)))) {
                continue;
            }
            if (model->md3.meshes[m].num_indices < 3 || !model->md3.meshes[m].num_vertices) {
                continue;
            }
            if (!VK_Entity_EmitShadowAliasMesh(ent, fd, &model->md3.meshes[m],
                                               emit, userdata)) {
                return false;
            }
        }
        return true;
    }

    return true;
}

bool VK_Entity_GetGpuBmodelShadowBuffer(const bsp_t *bsp,
                                        VkBuffer *out_buffer,
                                        uint32_t *out_stride)
{
    if (out_buffer) {
        *out_buffer = VK_NULL_HANDLE;
    }
    if (out_stride) {
        *out_stride = (uint32_t)sizeof(vk_bmodel_gpu_vertex_t);
    }
    if (!vk_entity.initialized || !bsp || !VK_Entity_EnsureBspGpuGeometry(bsp) ||
        !vk_entity.bmodel_gpu_ready || vk_entity.bmodel_gpu_bsp != bsp ||
        !vk_entity.bmodel_gpu_vertex_buffer) {
        return false;
    }
    if (out_buffer) {
        *out_buffer = vk_entity.bmodel_gpu_vertex_buffer;
    }
    return true;
}

bool VK_Entity_GetGpuBmodelShadowFace(const bsp_t *bsp, int face_index,
                                      uint32_t *out_first_vertex,
                                      uint32_t *out_vertex_count)
{
    if (!vk_entity.initialized || !bsp || !vk_entity.bmodel_gpu_ready ||
        vk_entity.bmodel_gpu_bsp != bsp || !vk_entity.bmodel_gpu_faces ||
        face_index < 0 || face_index >= vk_entity.bmodel_gpu_face_count) {
        return false;
    }
    const vk_bmodel_gpu_face_t *face = &vk_entity.bmodel_gpu_faces[face_index];
    if (!face->vertex_count) {
        return false;
    }
    if (out_first_vertex) {
        *out_first_vertex = face->first_vertex;
    }
    if (out_vertex_count) {
        *out_vertex_count = face->vertex_count;
    }
    return true;
}

bool VK_Entity_GetGpuMd5WeightBuffer(VkBuffer *out_buffer, size_t *out_bytes)
{
    if (out_buffer) {
        *out_buffer = VK_NULL_HANDLE;
    }
    if (out_bytes) {
        *out_bytes = 0;
    }
#if USE_MD5
    if (!vk_entity.initialized || !vk_entity.gpu_md5_available ||
        !vk_entity.gpu_md5_weight_buffer ||
        !vk_entity.gpu_md5_weight_buffer_bytes) {
        return false;
    }
    if (out_buffer) {
        *out_buffer = vk_entity.gpu_md5_weight_buffer;
    }
    if (out_bytes) {
        *out_bytes = vk_entity.gpu_md5_weight_buffer_bytes;
    }
    return true;
#else
    return false;
#endif
}

static bool VK_Entity_ResolveGpuMd2Mesh(const entity_t *ent, const refdef_t *fd,
                                        const vk_md2_t *md2,
                                        vk_shadow_gpu_mesh_t *out_mesh,
                                        float *out_frontlerp)
{
    if (!ent || !md2 || !out_mesh || !md2->gpu_ready || !md2->gpu_frame_buffer ||
        !md2->gpu_index_buffer || !md2->num_frames || !md2->num_vertices ||
        md2->num_indices < 3) {
        return false;
    }

    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    if (!VK_Entity_ResolveAnimationFrames(fd, md2->num_frames, ent->frame,
                                          ent->oldframe, ent->backlerp,
                                          &frame, &oldframe,
                                          &backlerp, &frontlerp)) {
        return false;
    }

    size_t frame_bytes = 0;
    size_t new_ofs = 0;
    size_t old_ofs = 0;
    if (!VK_Entity_ArrayBytes(md2->num_vertices,
                              sizeof(vk_md2_gpu_frame_vertex_t),
                              &frame_bytes, "GPU MD2 shadow frame stride") ||
        !VK_Entity_ArrayBytes(frame, frame_bytes, &new_ofs,
                              "GPU MD2 shadow frame offset") ||
        !VK_Entity_ArrayBytes(oldframe, frame_bytes, &old_ofs,
                              "GPU MD2 shadow old-frame offset")) {
        return false;
    }

    out_mesh->vertex_buffer = md2->gpu_frame_buffer;
    out_mesh->index_buffer = md2->gpu_index_buffer;
    out_mesh->new_frame_offset = (VkDeviceSize)new_ofs;
    out_mesh->old_frame_offset = (VkDeviceSize)old_ofs;
    out_mesh->index_count = md2->num_indices;
    if (out_frontlerp) {
        *out_frontlerp = frontlerp;
    }
    return true;
}

bool VK_Entity_ResolveGpuShadowCaster(const entity_t *ent, const refdef_t *fd,
                                      const bsp_t *world_bsp,
                                      vk_shadow_gpu_caster_desc_t *out_desc,
                                      vk_shadow_gpu_joint_t *out_joints,
                                      uint32_t max_joints,
                                      uint32_t *out_joint_count)
{
    if (out_joint_count) {
        *out_joint_count = 0;
    }
    if (!vk_entity.initialized || !ent || !out_desc) {
        return false;
    }
    memset(out_desc, 0, sizeof(*out_desc));

    vk_entity_transform_t transform;
    VK_Entity_BuildTransform(ent, &transform);
    VectorCopy(transform.origin, out_desc->origin);
    VectorCopy(transform.scaled_axis[0], out_desc->scaled_axis[0]);
    VectorCopy(transform.scaled_axis[1], out_desc->scaled_axis[1]);
    VectorCopy(transform.scaled_axis[2], out_desc->scaled_axis[2]);
    float sx = ent->scale[0] ? ent->scale[0] : 1.0f;
    float sy = ent->scale[1] ? ent->scale[1] : 1.0f;
    float sz = ent->scale[2] ? ent->scale[2] : 1.0f;
    if (ent->flags & RF_MIRRORMODEL) {
        sy = -sy;
    }
    out_desc->reflected = (sx * sy * sz) < 0.0f;

    if (ent->model & BIT(31)) {
        int model_index = ~ent->model;
        if (!world_bsp || !world_bsp->models || model_index < 1 ||
            model_index >= world_bsp->nummodels) {
            return false;
        }
        if (!VK_Entity_EnsureBspGpuGeometry(world_bsp) ||
            !vk_entity.bmodel_gpu_ready ||
            vk_entity.bmodel_gpu_bsp != world_bsp ||
            !vk_entity.bmodel_gpu_vertex_buffer) {
            return false;
        }
        out_desc->kind = VK_SHADOW_GPU_CASTER_BMODEL;
        out_desc->bmodel_index = model_index;
        return true;
    }

    if (ent->model <= 0 || ent->model > vk_entity.num_models) {
        return false;
    }
    const vk_model_t *model = &vk_entity.models[ent->model - 1];
    if (!model->type) {
        return false;
    }

    if (model->type == VK_MODEL_MD2 || model->type == VK_MODEL_MD3) {
#if USE_MD5
        if (VK_Entity_ShouldUseMD5(ent, fd, model)) {
            const vk_md5_t *md5 = &model->md5;
            if (!vk_entity.gpu_md5_available || !vk_entity.gpu_md5_weight_buffer ||
                !md5->loaded || !md5->num_meshes ||
                md5->num_meshes > VK_SHADOW_MAX_ENTITY_MESHES ||
                !md5->num_joints || md5->num_joints > max_joints ||
                !md5->num_frames || !md5->meshes || !md5->skeleton_frames ||
                !out_joints || !out_joint_count) {
                return false;
            }
            for (uint32_t m = 0; m < md5->num_meshes; m++) {
                if (!md5->meshes[m].gpu_ready ||
                    !md5->meshes[m].gpu_vertex_buffer ||
                    !md5->meshes[m].gpu_index_buffer) {
                    return false;
                }
            }
            uint32_t frame = 0;
            uint32_t oldframe = 0;
            float backlerp = 0.0f;
            float frontlerp = 1.0f;
            const vk_md2_t *base_mesh = VK_Entity_PrimaryAliasMesh(model);
            uint32_t frame_count = (base_mesh && base_mesh->num_frames)
                ? base_mesh->num_frames : md5->num_frames;
            if (!VK_Entity_ResolveAnimationFrames(fd, frame_count, ent->frame,
                                                  ent->oldframe, ent->backlerp,
                                                  &frame, &oldframe,
                                                  &backlerp, &frontlerp)) {
                return false;
            }
            const vk_md5_joint_t *skeleton = VK_Entity_LerpMD5Skeleton(
                md5, oldframe, frame, backlerp, frontlerp);
            if (!skeleton) {
                return false;
            }
            for (uint32_t j = 0; j < md5->num_joints; j++) {
                vk_shadow_gpu_joint_t *dst = &out_joints[j];
                dst->pos_scale[0] = skeleton[j].pos[0];
                dst->pos_scale[1] = skeleton[j].pos[1];
                dst->pos_scale[2] = skeleton[j].pos[2];
                dst->pos_scale[3] = skeleton[j].scale;
                for (int r = 0; r < 3; r++) {
                    dst->axis[r][0] = skeleton[j].axis[r][0];
                    dst->axis[r][1] = skeleton[j].axis[r][1];
                    dst->axis[r][2] = skeleton[j].axis[r][2];
                    dst->axis[r][3] = 0.0f;
                }
            }
            *out_joint_count = md5->num_joints;
            uint32_t count = 0;
            for (uint32_t m = 0; m < md5->num_meshes; m++) {
                if ((m < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(m))) ||
                    (m < 16u && (ent->hidden_mesh_mask & (1u << m)))) {
                    continue;
                }
                const vk_md5_mesh_t *mesh = &md5->meshes[m];
                if (mesh->num_indices < 3) {
                    continue;
                }
                vk_shadow_gpu_mesh_t *gm = &out_desc->meshes[count++];
                gm->vertex_buffer = mesh->gpu_vertex_buffer;
                gm->index_buffer = mesh->gpu_index_buffer;
                gm->index_count = mesh->num_indices;
            }
            out_desc->kind = VK_SHADOW_GPU_CASTER_MD5;
            out_desc->mesh_count = count;
            return true;
        }
#endif
        if (model->type == VK_MODEL_MD2) {
            vk_shadow_gpu_mesh_t gm = {0};
            if (!VK_Entity_ResolveGpuMd2Mesh(ent, fd, &model->md2, &gm,
                                             &out_desc->frontlerp)) {
                return false;
            }
            out_desc->kind = VK_SHADOW_GPU_CASTER_MD2;
            out_desc->mesh_count = 1;
            out_desc->meshes[0] = gm;
            return true;
        }
    }

    if (model->type == VK_MODEL_MD3) {
        if (!model->md3.num_meshes ||
            model->md3.num_meshes > VK_SHADOW_MAX_ENTITY_MESHES) {
            return false;
        }
        uint32_t count = 0;
        for (uint32_t m = 0; m < model->md3.num_meshes; m++) {
            if ((m < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(m))) ||
                (m < 16u && (ent->hidden_mesh_mask & (1u << m)))) {
                continue;
            }
            const vk_md2_t *sub = &model->md3.meshes[m];
            if (sub->num_indices < 3 || !sub->num_vertices) {
                continue;
            }
            vk_shadow_gpu_mesh_t gm = {0};
            if (!VK_Entity_ResolveGpuMd2Mesh(ent, fd, sub, &gm,
                                             &out_desc->frontlerp)) {
                return false;
            }
            out_desc->meshes[count++] = gm;
        }
        out_desc->kind = VK_SHADOW_GPU_CASTER_MD2;
        out_desc->mesh_count = count;
        return true;
    }

    return false;
}

typedef struct {
    cplane_t plane;
    uint32_t color;
    float z_bias;
} vk_planar_shadow_ctx_t;

static bool VK_Entity_EmitPlanarShadowTri(const vec3_t a, const vec3_t b,
                                          const vec3_t c,
                                          const mface_t *face,
                                          const vec3_t texture_points[3],
                                          void *userdata)
{
    (void)face;
    (void)texture_points;
    const vk_planar_shadow_ctx_t *shadow = userdata;
    if (!shadow || fabsf(shadow->plane.normal[2]) < 0.001f) {
        return true;
    }

    if (!VK_Entity_EnsureVertexCapacity(vk_entity.vertex_count + 3)) {
        return false;
    }

    const vec_t *pts[3] = { a, b, c };
    const float inv_nz = 1.0f / shadow->plane.normal[2];
    const uint32_t first = vk_entity.vertex_count;
    const uint32_t flags = VK_ENTITY_VERTEX_FULLBRIGHT |
                           VK_ENTITY_VERTEX_NO_SHADOW |
                           VK_ENTITY_VERTEX_NO_DLIGHT;

    for (int j = 0; j < 3; j++) {
        const float *p = pts[j];
        vk_vertex_t *v = &vk_entity.vertices[vk_entity.vertex_count++];
        memset(v, 0, sizeof(*v));
        v->pos[0] = p[0];
        v->pos[1] = p[1];
        v->pos[2] = (shadow->plane.dist -
                     shadow->plane.normal[0] * p[0] -
                     shadow->plane.normal[1] * p[1]) * inv_nz + shadow->z_bias;
        v->color = shadow->color;
        v->flags = flags;
        VectorCopy(shadow->plane.normal, v->normal);
    }

    vk_batch_t *batch = (vk_entity.batch_count > 0)
        ? &vk_entity.batches[vk_entity.batch_count - 1]
        : NULL;
    if (!batch || !batch->planar_shadow || batch->set != vk_entity.white_set ||
        batch->submit_phase != VK_ENTITY_SUBMIT_OPAQUE) {
        if (!VK_Entity_EnsureBatchCapacity(vk_entity.batch_count + 1)) {
            return false;
        }
        batch = &vk_entity.batches[vk_entity.batch_count++];
        *batch = (vk_batch_t){
            .first_vertex = first,
            .vertex_count = 0,
            .set = vk_entity.white_set,
            .query_index = UINT32_MAX,
            .alpha = true,
            .planar_shadow = true,
            .submit_phase = VK_ENTITY_SUBMIT_OPAQUE,
        };
    }
    batch->vertex_count += 3;
    vk_entity.frame_submit_phase_mask |= BIT(VK_ENTITY_SUBMIT_OPAQUE);
    vk_entity.frame_submit_pass_masks[VK_ENTITY_SUBMIT_OPAQUE] |= (uint8_t)BIT(3);
    return true;
}

static bool VK_Entity_AddGpuPlanarShadowMd2Mesh(
    const entity_t *ent, const refdef_t *fd, const vk_md2_t *md2,
    const vec3_t proj_origin, const vec3_t proj_axis[3],
    const vec3_t normal_axis[3], uint32_t shadow_color, uint32_t shadow_flags)
{
    if (!md2 || !md2->gpu_ready || !md2->num_frames || !md2->num_vertices ||
        !md2->num_indices) {
        return false;
    }
    uint32_t frame = 0;
    uint32_t oldframe = 0;
    float backlerp = 0.0f;
    float frontlerp = 1.0f;
    if (!VK_Entity_ResolveAnimationFrames(fd, md2->num_frames, ent->frame,
                                          ent->oldframe, ent->backlerp,
                                          &frame, &oldframe, &backlerp,
                                          &frontlerp)) {
        return true;
    }
    if (!VK_Entity_EnsureMd2InstanceCapacity(vk_entity.md2_instance_count + 1u)) {
        return false;
    }
    const uint32_t instance_index = vk_entity.md2_instance_count++;
    vk_md2_gpu_instance_t *inst = &vk_entity.md2_instances[instance_index];
    memset(inst, 0, sizeof(*inst));
    VectorCopy(proj_origin, inst->origin_frontlerp);
    inst->origin_frontlerp[3] = frontlerp;
    for (int axis = 0; axis < 3; axis++) {
        VectorCopy(proj_axis[axis], inst->scaled_axis[axis]);
        VectorCopy(normal_axis[axis], inst->normal_axis[axis]);
    }
    inst->color = shadow_color;
    inst->flags = shadow_flags;
    return VK_Entity_AppendGpuMd2Batch(md2, frame, oldframe, instance_index,
                                       vk_entity.white_set, true, false,
                                       false, false, true, shadow_flags);
}

static bool VK_Entity_AddPlanarShadow(const entity_t *ent, const refdef_t *fd,
                                      const vk_model_t *model,
                                      const vk_entity_cull_frustum_t *cull_frustum,
                                      uint32_t cached_md5_palette_offset)
{
    (void)cached_md5_palette_offset;
    if (!vk_shadows || !vk_shadows->integer || !ent || !model ||
        !vk_entity.white_set) {
        return true;
    }
    if (ent->flags & (RF_WEAPONMODEL | RF_DEPTHHACK | RF_NOSHADOW)) {
        return true;
    }
    if (model->type == VK_MODEL_MD2 && model->md2.script_assets) {
        const kmq2_skin_script_t *sc = Kmq2Script_ForSkin(&model->md2.script_assets->script, ent->skinnum);
        if (sc && (sc->noshadow || sc->nodraw)) {
            return true;
        }
    }

    vec3_t mins, maxs;
    float radius = 32.0f;
    if (VK_Entity_ModelBoundsForRefdef(model, ent, fd, mins, maxs)) {
        radius = RadiusFromBounds(mins, maxs);
    }
    float max_scale = 0.0f;
    for (int axis = 0; axis < 3; axis++) {
        float value = fabsf(ent->scale[axis]);
        if (value > max_scale) {
            max_scale = value;
        }
    }
    if (max_scale <= 0.0f) {
        max_scale = 1.0f;
    }
    radius *= max_scale;

    if (VK_Shadow_SuppressPlanar(ent->origin, radius)) {
        return true;
    }

    // Frustum-cull the entity's shadow column BEFORE paying a full BSP+bmodel
    // downward VK_World_GroundPoint raytrace.
    if (cull_frustum) {
        float col_margin = max(radius * 4.0f, 128.0f);
        for (int p = 0; p < 4; p++) {
            if (PlaneDiff(ent->origin, &cull_frustum->planes[p]) < -col_margin) {
                return true;
            }
        }
    }

    lightpoint_t ground;
    if (!VK_World_GroundPoint(ent->origin, &ground) || !ground.surf) {
        return true;
    }

    float w = ground.plane.normal[2];
    if (ground.surf->drawflags & DSURF_PLANEBACK) {
        w = -w;
    }
    if (w < 0.5f) {
        return true;
    }

    float shadowalpha = 0.5f;
    if (vk_shadows->integer >= 2 && ent->bottom_z) {
        float dist = ent->bottom_z - ground.pos[2];
        if (radius > 0.001f) {
            dist /= radius * 4.0f;
            if (dist > 1.0f) {
                return true;
            }
            if (dist > 0.0f) {
                shadowalpha *= 1.0f - dist;
            }
        }
    }

    if (cull_frustum) {
        float min_d = -radius / w;
        for (int p = 0; p < 4; p++) {
            if (PlaneDiff(ground.pos, &cull_frustum->planes[p]) < min_d) {
                return true;
            }
        }
    }

    float alpha = VK_Entity_Alpha(ent) * shadowalpha;
    uint8_t alpha_u8 = (uint8_t)Q_clipf(alpha * 255.0f + 0.5f, 0.0f, 255.0f);
    if (!alpha_u8) {
        return true;
    }

    const float z_bias = vk_entity.stencil_available ? 0.05f : 0.25f;
    const uint32_t shadow_color = COLOR_U32_RGBA(0, 0, 0, alpha_u8);
    const uint32_t shadow_flags = VK_ENTITY_VERTEX_FULLBRIGHT |
                                  VK_ENTITY_VERTEX_NO_SHADOW |
                                  VK_ENTITY_VERTEX_NO_DLIGHT;

    // Affine planar projection onto the ground plane:
    //   P(x, y, z) = (x, y, a*x + b*y + c)
    // distributes cleanly across the existing GPU MD2/MD5 instance transform,
    // eliminating CPU vertex skinning and per-frame dynamic VB uploads.
    if (vk_entity.stencil_available && fabsf(ground.plane.normal[2]) >= 0.001f) {
        vk_entity_transform_t transform;
        VK_Entity_BuildTransform(ent, &transform);
        const float inv_nz = 1.0f / ground.plane.normal[2];
        const float pa = -ground.plane.normal[0] * inv_nz;
        const float pb = -ground.plane.normal[1] * inv_nz;
        const float pc = ground.plane.dist * inv_nz + z_bias;
        vec3_t proj_origin = {
            transform.origin[0],
            transform.origin[1],
            pa * transform.origin[0] + pb * transform.origin[1] + pc,
        };
        vec3_t proj_axis[3];
        for (int axis = 0; axis < 3; axis++) {
            proj_axis[axis][0] = transform.scaled_axis[axis][0];
            proj_axis[axis][1] = transform.scaled_axis[axis][1];
            proj_axis[axis][2] = pa * transform.scaled_axis[axis][0] +
                                 pb * transform.scaled_axis[axis][1];
        }

        if (model->type == VK_MODEL_MD2 || model->type == VK_MODEL_MD3) {
#if USE_MD5
            if (VK_Entity_ShouldUseMD5(ent, fd, model)) {
                const vk_md5_t *md5 = &model->md5;
                bool can_gpu_md5 = vk_entity.gpu_md5_available &&
                    vk_entity.pipeline_gpu_md5_planar_shadow &&
                    vk_entity.gpu_md5_weight_buffer &&
                    md5->loaded && md5->num_meshes && md5->num_joints &&
                    md5->num_frames && md5->meshes && md5->skeleton_frames;
                if (can_gpu_md5) {
                    for (uint32_t i = 0; i < md5->num_meshes; i++) {
                        if (!md5->meshes[i].gpu_ready || !md5->meshes[i].num_verts ||
                            !md5->meshes[i].num_indices) {
                            can_gpu_md5 = false;
                            break;
                        }
                    }
                }
                if (can_gpu_md5) {
                    uint32_t palette_offset = cached_md5_palette_offset;
                    if (palette_offset == UINT32_MAX) {
                        uint32_t frame = 0;
                        uint32_t oldframe = 0;
                        float backlerp = 0.0f;
                        float frontlerp = 1.0f;
                        const vk_md2_t *base_mesh = VK_Entity_PrimaryAliasMesh(model);
                        const uint32_t frame_count = (base_mesh && base_mesh->num_frames)
                            ? base_mesh->num_frames : md5->num_frames;
                        if (!VK_Entity_ResolveAnimationFrames(
                                fd, frame_count, ent->frame, ent->oldframe,
                                ent->backlerp, &frame, &oldframe, &backlerp,
                                &frontlerp)) {
                            return true;
                        }
                        const vk_md5_joint_t *skeleton = VK_Entity_LerpMD5Skeleton(
                            md5, oldframe, frame, backlerp, frontlerp);
                        if (!skeleton ||
                            md5->num_joints > UINT32_MAX - vk_entity.md5_joint_count ||
                            !VK_Entity_EnsureMd5JointCapacity(
                                vk_entity.md5_joint_count + md5->num_joints)) {
                            return false;
                        }
                        palette_offset = vk_entity.md5_joint_count;
                        for (uint32_t j = 0; j < md5->num_joints; j++) {
                            const vk_md5_joint_t *source = &skeleton[j];
                            vk_md5_gpu_joint_t *joint =
                                &vk_entity.md5_joints[palette_offset + j];
                            memset(joint, 0, sizeof(*joint));
                            VectorCopy(source->pos, joint->pos_scale);
                            joint->pos_scale[3] = source->scale;
                            for (uint32_t axis = 0; axis < 3; axis++) {
                                VectorCopy(source->axis[axis], joint->axis[axis]);
                            }
                        }
                        vk_entity.md5_joint_count += md5->num_joints;
                    }

                    if (!VK_Entity_EnsureMd5InstanceCapacity(
                            vk_entity.md5_instance_count + md5->num_meshes)) {
                        return false;
                    }
                    for (uint32_t i = 0; i < md5->num_meshes; i++) {
                        if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
                            (i < 16u && (ent->hidden_mesh_mask & (1u << i)))) {
                            continue;
                        }
                        const vk_md5_mesh_t *mesh = &md5->meshes[i];
                        const uint32_t inst_idx = vk_entity.md5_instance_count++;
                        vk_md5_gpu_instance_t *inst =
                            &vk_entity.md5_instances[inst_idx];
                        memset(inst, 0, sizeof(*inst));
                        VectorCopy(proj_origin, inst->origin);
                        inst->joint_palette_offset = palette_offset;
                        for (uint32_t axis = 0; axis < 3; axis++) {
                            VectorCopy(proj_axis[axis], inst->scaled_axis[axis]);
                            VectorCopy(transform.axis[axis], inst->normal_axis[axis]);
                        }
                        inst->color = shadow_color;
                        inst->flags = shadow_flags;
                        if (!VK_Entity_AppendGpuMd5Batch(
                                mesh, inst_idx, vk_entity.white_set, true,
                                false, false, false, true, shadow_flags)) {
                            return false;
                        }
                    }
                    return true;
                }
            } else
#endif
            if (model->type == VK_MODEL_MD2 &&
                vk_entity.gpu_md2_available &&
                vk_entity.pipeline_gpu_md2_planar_shadow &&
                model->md2.gpu_ready) {
                return VK_Entity_AddGpuPlanarShadowMd2Mesh(
                    ent, fd, &model->md2, proj_origin, proj_axis,
                    transform.axis, shadow_color, shadow_flags);
            } else if (model->type == VK_MODEL_MD3 &&
                       vk_entity.gpu_md2_available &&
                       vk_entity.pipeline_gpu_md2_planar_shadow) {
                vk_planar_shadow_ctx_t ctx = {
                    .plane = ground.plane,
                    .color = shadow_color,
                    .z_bias = z_bias,
                };
                for (uint32_t m = 0; m < model->md3.num_meshes; m++) {
                    if ((m < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(m))) ||
                        (m < 16u && (ent->hidden_mesh_mask & (1u << m)))) {
                        continue;
                    }
                    const vk_md2_t *mesh = &model->md3.meshes[m];
                    if (mesh->num_indices < 3 || !mesh->num_vertices) {
                        continue;
                    }
                    if (mesh->gpu_ready) {
                        if (!VK_Entity_AddGpuPlanarShadowMd2Mesh(
                                ent, fd, mesh, proj_origin, proj_axis,
                                transform.axis, shadow_color, shadow_flags)) {
                            return false;
                        }
                    } else if (!VK_Entity_EmitShadowAliasMesh(
                                   ent, fd, mesh, VK_Entity_EmitPlanarShadowTri,
                                   &ctx)) {
                        return false;
                    }
                }
                return true;
            }
        }
    }

    vk_planar_shadow_ctx_t ctx = {
        .plane = ground.plane,
        .color = shadow_color,
        .z_bias = z_bias,
    };

    if (model->type == VK_MODEL_MD2 || model->type == VK_MODEL_MD3) {
#if USE_MD5
        if (VK_Entity_ShouldUseMD5(ent, fd, model)) {
            return VK_Entity_EmitShadowMD5(ent, fd, model,
                                           VK_Entity_EmitPlanarShadowTri, &ctx);
        }
#endif
        if (model->type == VK_MODEL_MD2) {
            return VK_Entity_EmitShadowAliasMesh(ent, fd, &model->md2,
                                                 VK_Entity_EmitPlanarShadowTri, &ctx);
        }
    }
    if (model->type == VK_MODEL_MD3) {
        for (uint32_t m = 0; m < model->md3.num_meshes; m++) {
            if ((m < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(m))) ||
                (m < 16u && (ent->hidden_mesh_mask & (1u << m)))) {
                continue;
            }
            if (model->md3.meshes[m].num_indices < 3 || !model->md3.meshes[m].num_vertices) {
                continue;
            }
            if (!VK_Entity_EmitShadowAliasMesh(ent, fd, &model->md3.meshes[m],
                                               VK_Entity_EmitPlanarShadowTri,
                                               &ctx)) {
                return false;
            }
        }
    }
    return true;
}

static bool VK_Entity_LoadSP2(vk_model_t *model, const byte *raw, size_t len)
{
    if (len < sizeof(dsp2header_t)) {
        return false;
    }

    dsp2header_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));
    hdr.ident = LittleLong(hdr.ident);
    hdr.version = LittleLong(hdr.version);
    hdr.numframes = LittleLong(hdr.numframes);
    if (hdr.ident != SP2_IDENT || hdr.version != SP2_VERSION || hdr.numframes <= 0 || hdr.numframes > SP2_MAX_FRAMES) {
        return false;
    }

    size_t frame_bytes = 0;
    if (!VK_Entity_ArrayBytes((size_t)hdr.numframes, sizeof(dsp2frame_t),
                              &frame_bytes, "SP2 frames") ||
        sizeof(dsp2header_t) > len ||
        frame_bytes > len - sizeof(dsp2header_t)) {
        return false;
    }

    vk_sprite_frame_t *frames = VK_Entity_CallocArray((size_t)hdr.numframes,
                                                      sizeof(*frames),
                                                      "SP2 frames");
    if (!frames) {
        return false;
    }

    const dsp2frame_t *src = (const dsp2frame_t *)(raw + sizeof(dsp2header_t));
    for (int i = 0; i < hdr.numframes; i++) {
        char name[SP2_MAX_FRAMENAME];
        if (Q_memccpy(name, src[i].name, 0, sizeof(name))) {
            FS_NormalizePath(name);
            if (Com_GameIsHeretic2() && Q_stricmpn(name, "sprites/", 8) != 0) {
                char prefixed[MAX_QPATH];
                if (Q_concat(prefixed, sizeof(prefixed), "sprites/", name) < sizeof(prefixed))
                    frames[i].image = VK_UI_RegisterImage(prefixed, IT_SPRITE, IF_NONE);
                else
                    frames[i].image = VK_UI_RegisterImage(name, IT_SPRITE, IF_NONE);
            } else {
                frames[i].image = VK_UI_RegisterImage(name, IT_SPRITE, IF_NONE);
            }
        }
        frames[i].width = (int)LittleLong(src[i].width);
        frames[i].height = (int)LittleLong(src[i].height);
        frames[i].origin_x = (int)LittleLong(src[i].origin_x);
        frames[i].origin_y = (int)LittleLong(src[i].origin_y);
    }

    model->type = VK_MODEL_SPRITE;
    model->sprite.frames = frames;
    model->sprite.num_frames = (uint32_t)hdr.numframes;
    return true;
}

static void VK_Entity_LoadKmq2ScriptAssets(const char *model_name,
                                           const char *mesh_name,
                                           vk_md2_t *mesh)
{
    if (!model_name || !mesh) {
        return;
    }
    vk_md2_script_assets_t *sa = calloc(1, sizeof(*sa));
    if (!sa) {
        return;
    }
    if (!Kmq2Script_LoadForModel(model_name, mesh_name, &sa->script)) {
        free(sa);
        return;
    }
    for (int s = 0; s < KMQ2_MAX_SCRIPT_SKINS; s++) {
        const kmq2_skin_script_t *sc = &sa->script.skins[s];
        if (!sc->has_script) {
            continue;
        }
        if (sc->glow_image[0]) {
            sa->glow_skins[s] = VK_UI_RegisterImage(sc->glow_image, IT_SKIN,
                                                    IF_OPTIONAL | IF_TURBULENT);
        }
        if (sc->detail_image[0]) {
            sa->detail_skins[s] = VK_UI_RegisterImage(sc->detail_image, IT_SKIN,
                                                      IF_OPTIONAL | IF_REPEAT);
        }
        for (int a = 0; a < sc->anim_count && a < KMQ2_SCRIPT_MAX_ANIM_FRAMES; a++) {
            qhandle_t h = VK_UI_RegisterImage(sc->anim_images[a], IT_SKIN,
                                              IF_OPTIONAL | IF_REPEAT);
            if (h) {
                sa->anim_skins[s][sa->anim_counts[s]++] = h;
            }
        }
    }
    free(mesh->script_assets);
    mesh->script_assets = sa;
}

static bool VK_Entity_LoadMD2(vk_model_t *model, const byte *raw, size_t len)
{
    if (len < sizeof(dmd2header_t)) {
        return false;
    }

    dmd2header_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));
    hdr.ident = LittleLong(hdr.ident);
    hdr.version = LittleLong(hdr.version);
    hdr.skinwidth = LittleLong(hdr.skinwidth);
    hdr.skinheight = LittleLong(hdr.skinheight);
    hdr.framesize = LittleLong(hdr.framesize);
    hdr.num_skins = LittleLong(hdr.num_skins);
    hdr.num_xyz = LittleLong(hdr.num_xyz);
    hdr.num_st = LittleLong(hdr.num_st);
    hdr.num_tris = LittleLong(hdr.num_tris);
    hdr.num_frames = LittleLong(hdr.num_frames);
    hdr.ofs_skins = LittleLong(hdr.ofs_skins);
    hdr.ofs_st = LittleLong(hdr.ofs_st);
    hdr.ofs_tris = LittleLong(hdr.ofs_tris);
    hdr.ofs_frames = LittleLong(hdr.ofs_frames);

    if (hdr.ident != MD2_IDENT || hdr.version != MD2_VERSION || hdr.num_tris <= 0 || hdr.num_frames <= 0 ||
        hdr.num_xyz <= 0 || hdr.num_st <= 0) {
        return false;
    }

    /* Match OpenGL's MOD_ValidateMD2 (MAX_TEXTURE_SIZE = 8192) rather than
     * 1997's 640x480 MD2_MAX_SKIN* constants; KMQuake2/Blendo MD2 assets such
     * as Gravity Bone's suitcase (512x1024), wineglass (512x512), and drink
     * platters (512x512) use high-resolution skins. */
    if (hdr.num_tris > MD2_MAX_TRIANGLES || hdr.num_xyz > MD2_MAX_VERTS || hdr.num_frames > MD2_MAX_FRAMES ||
        hdr.num_skins > MD2_MAX_SKINS || hdr.skinwidth < 1 || hdr.skinwidth > 8192 ||
        hdr.skinheight < 1 || hdr.skinheight > 8192) {
        return false;
    }

    uint64_t min_frame_size = sizeof(dmd2frame_t) + (uint64_t)(hdr.num_xyz - 1) * sizeof(dmd2trivertx_t);
    if (hdr.framesize < min_frame_size || hdr.framesize > MD2_MAX_FRAMESIZE) {
        return false;
    }

    if (!VK_Entity_BufferRangeAvailable(len, hdr.ofs_tris, hdr.num_tris,
                                        sizeof(dmd2triangle_t), "MD2 triangles") ||
        !VK_Entity_BufferRangeAvailable(len, hdr.ofs_st, hdr.num_st,
                                        sizeof(dmd2stvert_t), "MD2 texture coordinates") ||
        !VK_Entity_BufferRangeAvailable(len, hdr.ofs_frames, hdr.num_frames,
                                        (size_t)hdr.framesize, "MD2 frames") ||
        !VK_Entity_BufferRangeAvailable(len, hdr.ofs_skins, hdr.num_skins,
                                        MD2_MAX_SKINNAME, "MD2 skins")) {
        return false;
    }

    size_t max_index_count = 0;
    if (!VK_Entity_ArrayBytes((size_t)hdr.num_tris, 3, &max_index_count,
                              "MD2 triangle indices") ||
        max_index_count > UINT32_MAX) {
        return false;
    }

    uint32_t max_indices = (uint32_t)max_index_count;
    uint32_t num_indices = 0;
    uint32_t num_vertices = 0;
    uint32_t num_frames = (uint32_t)hdr.num_frames;
    float *positions = NULL;
    float *normals = NULL;
    float *frame_radii = NULL;
    vk_md2_frame_bounds_t *frame_bounds = NULL;
    float *uv = NULL;
    uint16_t *indices = NULL;
    uint16_t *vert_indices = NULL;
    uint16_t *tc_indices = NULL;
    uint16_t *remap = NULL;
    uint16_t *final_indices = NULL;
    qhandle_t *skins = NULL;
    char (*skin_names)[MAX_QPATH] = NULL;

    vert_indices = VK_Entity_CallocArray(max_indices, sizeof(*vert_indices),
                                         "MD2 vertex index scratch");
    tc_indices = VK_Entity_CallocArray(max_indices, sizeof(*tc_indices),
                                       "MD2 texture coordinate scratch");
    remap = VK_Entity_CallocArray(max_indices, sizeof(*remap),
                                  "MD2 remap scratch");
    final_indices = VK_Entity_CallocArray(max_indices, sizeof(*final_indices),
                                          "MD2 final index scratch");
    if (!vert_indices || !tc_indices || !remap || !final_indices) {
        goto fail;
    }

    const dmd2triangle_t *tris = (const dmd2triangle_t *)(raw + hdr.ofs_tris);
    const dmd2stvert_t *st = (const dmd2stvert_t *)(raw + hdr.ofs_st);
    for (uint32_t t = 0; t < (uint32_t)hdr.num_tris; t++) {
        bool good_tri = true;
        for (uint32_t j = 0; j < 3; j++) {
            uint16_t xyz = LittleShort(tris[t].index_xyz[j]);
            uint16_t tc = LittleShort(tris[t].index_st[j]);
            if (xyz >= hdr.num_xyz || tc >= hdr.num_st) {
                good_tri = false;
                break;
            }
            vert_indices[num_indices + j] = xyz;
            tc_indices[num_indices + j] = tc;
        }
        if (good_tri) {
            num_indices += 3;
        }
    }

    if (num_indices < 3) {
        goto fail;
    }
    if (num_indices != max_indices) {
        Com_DPrintf("%s has %u bad triangles\n", model->name, (max_indices - num_indices) / 3);
    }

    uint32_t hash_cap = 16u;
    while (hash_cap < num_indices * 2u) {
        hash_cap <<= 1;
    }
    uint32_t *hash_slots = malloc((size_t)hash_cap * sizeof(*hash_slots));
    if (!hash_slots) {
        goto fail;
    }
    memset(hash_slots, 0xff, (size_t)hash_cap * sizeof(*hash_slots));
    const uint32_t hash_mask = hash_cap - 1u;

    for (uint32_t i = 0; i < num_indices; i++) {
        const uint16_t v = vert_indices[i];
        const int16_t s = st[tc_indices[i]].s;
        const int16_t t = st[tc_indices[i]].t;
        uint32_t h = ((uint32_t)v * 2654435761u) ^
                     ((uint32_t)(uint16_t)s * 2246822519u) ^
                     ((uint32_t)(uint16_t)t * 3266489917u);
        uint32_t slot = h & hash_mask;
        bool found = false;
        while (hash_slots[slot] != UINT32_MAX) {
            const uint32_t existing = hash_slots[slot];
            if (vert_indices[existing] == v &&
                st[tc_indices[existing]].s == s &&
                st[tc_indices[existing]].t == t) {
                remap[i] = (uint16_t)existing;
                final_indices[i] = final_indices[existing];
                found = true;
                break;
            }
            slot = (slot + 1u) & hash_mask;
        }
        if (!found) {
            if (num_vertices == UINT16_MAX) {
                free(hash_slots);
                goto fail;
            }
            hash_slots[slot] = i;
            remap[i] = (uint16_t)i;
            final_indices[i] = (uint16_t)num_vertices++;
        }
    }
    free(hash_slots);

    size_t frame_vertices = 0;
    size_t vector_components = 0;
    size_t uv_components = 0;
    if (!VK_Entity_ArrayBytes((size_t)num_frames, (size_t)num_vertices,
                              &frame_vertices, "MD2 frame vertices") ||
        !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components,
                              "MD2 vector components") ||
        !VK_Entity_ArrayBytes((size_t)num_vertices, 2, &uv_components,
                              "MD2 texture coordinates")) {
        goto fail;
    }

    positions = VK_Entity_CallocArray(vector_components, sizeof(*positions),
                                      "MD2 positions");
    normals = VK_Entity_CallocArray(vector_components, sizeof(*normals),
                                    "MD2 normals");
    frame_radii = VK_Entity_CallocArray((size_t)num_frames,
                                        sizeof(*frame_radii),
                                        "MD2 frame radii");
    frame_bounds = VK_Entity_CallocArray((size_t)num_frames,
                                         sizeof(*frame_bounds),
                                         "MD2 frame bounds");
    uv = VK_Entity_CallocArray(uv_components, sizeof(*uv), "MD2 UVs");
    indices = VK_Entity_CallocArray((size_t)num_indices, sizeof(*indices),
                                    "MD2 indices");
    skins = hdr.num_skins ?
        VK_Entity_CallocArray((size_t)hdr.num_skins, sizeof(*skins), "MD2 skins") :
        NULL;
    if (!positions || !normals || !frame_radii || !frame_bounds || !uv || !indices ||
        (hdr.num_skins && !skins)) {
        goto fail;
    }

    for (uint32_t i = 0; i < num_indices; i++) {
        indices[i] = final_indices[i];
    }
    for (uint32_t i = 0; i < num_indices; i++) {
        if (remap[i] != i) {
            continue;
        }
        uint32_t out = final_indices[i];
        uv[out * 2 + 0] = (float)((int16_t)LittleShort(st[tc_indices[i]].s)) / (float)hdr.skinwidth;
        uv[out * 2 + 1] = (float)((int16_t)LittleShort(st[tc_indices[i]].t)) / (float)hdr.skinheight;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        const dmd2frame_t *frame = (const dmd2frame_t *)(raw + hdr.ofs_frames + (size_t)f * (size_t)hdr.framesize);
        float scale[3] = {
            LittleFloat(frame->scale[0]),
            LittleFloat(frame->scale[1]),
            LittleFloat(frame->scale[2]),
        };
        float translate[3] = {
            LittleFloat(frame->translate[0]),
            LittleFloat(frame->translate[1]),
            LittleFloat(frame->translate[2]),
        };
        vec3_t frame_mins;
        vec3_t frame_maxs;
        ClearBounds(frame_mins, frame_maxs);
        for (uint32_t i = 0; i < num_indices; i++) {
            if (remap[i] != i) {
                continue;
            }
            uint32_t out = final_indices[i];
            const dmd2trivertx_t *src = &frame->verts[vert_indices[i]];
            float *dst = &positions[((size_t)f * num_vertices + out) * 3];
            for (int axis = 0; axis < 3; axis++) {
                float untransformed = src->v[axis] * scale[axis];
                frame_mins[axis] = min(frame_mins[axis], untransformed);
                frame_maxs[axis] = max(frame_maxs[axis], untransformed);
                dst[axis] = untransformed + translate[axis];
            }

            float *dst_normal = &normals[((size_t)f * num_vertices + out) * 3];
            if (src->lightnormalindex < NUMVERTEXNORMALS) {
                VectorCopy(bytedirs[src->lightnormalindex], dst_normal);
            } else {
                VectorSet(dst_normal, 0.0f, 0.0f, 1.0f);
            }
        }
        frame_radii[f] = RadiusFromBounds(frame_mins, frame_maxs);
        for (int axis = 0; axis < 3; axis++) {
            frame_bounds[f].mins[axis] = frame_mins[axis] + translate[axis];
            frame_bounds[f].maxs[axis] = frame_maxs[axis] + translate[axis];
        }
    }

    if (skins) {
        skin_names = VK_Entity_CallocArray((size_t)hdr.num_skins,
                                           sizeof(*skin_names),
                                           "MD2 skin names");
        if (!skin_names) {
            goto fail;
        }

        const char *skin_data = (const char *)(raw + hdr.ofs_skins);
        for (int i = 0; i < hdr.num_skins; i++) {
            char name[MD2_MAX_SKINNAME];
            memcpy(name, skin_data + i * MD2_MAX_SKINNAME, MD2_MAX_SKINNAME);
            name[MD2_MAX_SKINNAME - 1] = '\0';
            FS_NormalizePath(name);
            skins[i] = VK_UI_RegisterImage(name, IT_SKIN, IF_NONE);
            if (skin_names) {
                Q_strlcpy(skin_names[i], name, sizeof(skin_names[i]));
            }
        }
    }

    free(vert_indices);
    free(tc_indices);
    free(remap);
    free(final_indices);

    model->type = VK_MODEL_MD2;
    model->md2.num_frames = num_frames;
    model->md2.num_vertices = num_vertices;
    model->md2.num_indices = num_indices;
    model->md2.positions = positions;
    model->md2.normals = normals;
    model->md2.frame_radii = frame_radii;
    model->md2.frame_bounds = frame_bounds;
    model->md2.uv = uv;
    model->md2.indices = indices;
    model->md2.skins = skins;
    model->md2.skin_names = skin_names;
    model->md2.num_skins = (uint32_t)hdr.num_skins;
    VK_Entity_LoadKmq2ScriptAssets(model->name, "md2mesh", &model->md2);
    return true;

fail:
    free(positions);
    free(normals);
    free(frame_radii);
    free(frame_bounds);
    free(uv);
    free(indices);
    free(vert_indices);
    free(tc_indices);
    free(remap);
    free(final_indices);
    free(skins);
    free(skin_names);
    return false;
}

#if USE_MD3
static bool VK_Entity_LoadMD3(vk_model_t *model, const byte *raw, size_t len)
{
    if (len < sizeof(dmd3header_t)) {
        return false;
    }

    dmd3header_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));
    hdr.ident = LittleLong(hdr.ident);
    hdr.version = LittleLong(hdr.version);
    hdr.flags = LittleLong(hdr.flags);
    hdr.num_frames = LittleLong(hdr.num_frames);
    hdr.num_tags = LittleLong(hdr.num_tags);
    hdr.num_meshes = LittleLong(hdr.num_meshes);
    hdr.num_skins = LittleLong(hdr.num_skins);
    hdr.ofs_frames = LittleLong(hdr.ofs_frames);
    hdr.ofs_tags = LittleLong(hdr.ofs_tags);
    hdr.ofs_meshes = LittleLong(hdr.ofs_meshes);
    hdr.ofs_end = LittleLong(hdr.ofs_end);
    if (hdr.ident != MD3_IDENT || hdr.version != MD3_VERSION ||
        hdr.num_frames < 1 || hdr.num_frames > MD3_MAX_FRAMES ||
        hdr.num_meshes < 1 || hdr.num_meshes > MD3_MAX_MESHES) {
        return false;
    }
    if (hdr.ofs_frames > len ||
        (uint64_t)hdr.ofs_frames + (uint64_t)hdr.num_frames * sizeof(dmd3frame_t) > len ||
        hdr.ofs_meshes > len) {
        return false;
    }

    const uint32_t num_frames = hdr.num_frames;
    const uint32_t num_meshes = hdr.num_meshes;
    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "MD3 meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "MD3 frame bounds");
    vec3_t *frame_translates = VK_Entity_CallocArray(
        num_frames, sizeof(*frame_translates), "MD3 frame translates");
    if (!meshes || !model_bounds || !frame_translates) {
        free(meshes);
        free(model_bounds);
        free(frame_translates);
        return false;
    }

    const dmd3frame_t *src_frames = (const dmd3frame_t *)(raw + hdr.ofs_frames);
    for (uint32_t f = 0; f < num_frames; f++) {
        LittleVector(src_frames[f].translate, frame_translates[f]);
        ClearBounds(model_bounds[f].mins, model_bounds[f].maxs);
    }

    const byte *mesh_ptr = raw + hdr.ofs_meshes;
    size_t remaining = len - hdr.ofs_meshes;

    for (uint32_t m = 0; m < num_meshes; m++) {
        if (remaining < sizeof(dmd3mesh_t)) {
            goto fail;
        }
        dmd3mesh_t mhdr;
        memcpy(&mhdr, mesh_ptr, sizeof(mhdr));
        mhdr.ident = LittleLong(mhdr.ident);
        mhdr.flags = LittleLong(mhdr.flags);
        mhdr.num_frames = LittleLong(mhdr.num_frames);
        mhdr.num_skins = LittleLong(mhdr.num_skins);
        mhdr.num_verts = LittleLong(mhdr.num_verts);
        mhdr.num_tris = LittleLong(mhdr.num_tris);
        mhdr.ofs_indexes = LittleLong(mhdr.ofs_indexes);
        mhdr.ofs_skins = LittleLong(mhdr.ofs_skins);
        mhdr.ofs_tcs = LittleLong(mhdr.ofs_tcs);
        mhdr.ofs_verts = LittleLong(mhdr.ofs_verts);
        mhdr.meshsize = LittleLong(mhdr.meshsize);
        if (mhdr.meshsize < sizeof(dmd3mesh_t) || mhdr.meshsize > remaining ||
            mhdr.num_verts < 3 || mhdr.num_verts > MD3_MAX_VERTS ||
            mhdr.num_verts > UINT16_MAX ||
            mhdr.num_tris < 1 || mhdr.num_tris > MD3_MAX_TRIANGLES ||
            mhdr.num_skins > MD3_MAX_SKINS) {
            goto fail;
        }
        if ((uint64_t)mhdr.ofs_skins + (uint64_t)mhdr.num_skins * sizeof(dmd3skin_t) > mhdr.meshsize ||
            (uint64_t)mhdr.ofs_verts + (uint64_t)mhdr.num_verts * num_frames * sizeof(dmd3vertex_t) > mhdr.meshsize ||
            (uint64_t)mhdr.ofs_tcs + (uint64_t)mhdr.num_verts * sizeof(dmd3coord_t) > mhdr.meshsize ||
            (uint64_t)mhdr.ofs_indexes + (uint64_t)mhdr.num_tris * 3u * sizeof(uint32_t) > mhdr.meshsize) {
            goto fail;
        }

        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = mhdr.num_verts;
        const uint32_t num_indices = mhdr.num_tris * 3u;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;
        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "MD3 frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "MD3 vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "MD3 UVs")) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "MD3 positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "MD3 normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "MD3 frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "MD3 mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "MD3 UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "MD3 indices");
        mesh->skins = mhdr.num_skins
            ? VK_Entity_CallocArray(mhdr.num_skins, sizeof(qhandle_t), "MD3 skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (mhdr.num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = mhdr.num_skins;

        const dmd3skin_t *src_skins = (const dmd3skin_t *)(mesh_ptr + mhdr.ofs_skins);
        for (uint32_t s = 0; s < mhdr.num_skins; s++) {
            char skin_name[MD3_MAX_PATH];
            memcpy(skin_name, src_skins[s].name, sizeof(skin_name));
            skin_name[sizeof(skin_name) - 1] = '\0';
            FS_NormalizePath(skin_name);
            mesh->skins[s] = VK_UI_RegisterImage(skin_name, IT_SKIN, IF_NONE);
        }

        const dmd3coord_t *src_tc = (const dmd3coord_t *)(mesh_ptr + mhdr.ofs_tcs);
        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = LittleFloat(src_tc[v].st[0]);
            mesh->uv[v * 2 + 1] = LittleFloat(src_tc[v].st[1]);
        }

        const uint32_t *src_idx = (const uint32_t *)(mesh_ptr + mhdr.ofs_indexes);
        for (uint32_t idx = 0; idx < num_indices; idx++) {
            uint32_t index = LittleLong(src_idx[idx]);
            if (index >= num_verts) {
                goto fail;
            }
            mesh->indices[idx] = (uint16_t)index;
        }

        const dmd3vertex_t *src_vert = (const dmd3vertex_t *)(mesh_ptr + mhdr.ofs_verts);
        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[((size_t)f * num_verts + v) * 3];
                float *dst_nrm = &mesh->normals[((size_t)f * num_verts + v) * 3];
                for (int axis = 0; axis < 3; axis++) {
                    float unshifted = (float)(int16_t)LittleShort(src_vert->point[axis]) * MD3_XYZ_SCALE;
                    mins[axis] = min(mins[axis], unshifted);
                    maxs[axis] = max(maxs[axis], unshifted);
                    dst_pos[axis] = unshifted + frame_translates[f][axis];
                }
                float lat = (float)src_vert->norm[0] * (2.0f * M_PIf / 256.0f);
                float lng = (float)src_vert->norm[1] * (2.0f * M_PIf / 256.0f);
                dst_nrm[0] = sinf(lat) * cosf(lng);
                dst_nrm[1] = sinf(lat) * sinf(lng);
                dst_nrm[2] = cosf(lat);
                src_vert++;
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            for (int axis = 0; axis < 3; axis++) {
                float bmin = mins[axis] + frame_translates[f][axis];
                float bmax = maxs[axis] + frame_translates[f][axis];
                mesh->frame_bounds[f].mins[axis] = bmin;
                mesh->frame_bounds[f].maxs[axis] = bmax;
                model_bounds[f].mins[axis] = min(model_bounds[f].mins[axis], bmin);
                model_bounds[f].maxs[axis] = max(model_bounds[f].maxs[axis], bmax);
            }
        }

        char mname[MD3_MAX_PATH + 1];
        memcpy(mname, mhdr.name, MD3_MAX_PATH);
        mname[MD3_MAX_PATH] = '\0';
        VK_Entity_LoadKmq2ScriptAssets(model->name, mname, mesh);

        mesh_ptr += mhdr.meshsize;
        remaining -= mhdr.meshsize;
    }

    free(frame_translates);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    free(frame_translates);
    return false;
}
#endif

static bool VK_Entity_LoadSKM(vk_model_t *model, const char *skm_path,
                              const byte *raw, size_t len)
{
    skm_baked_t baked;
    if (SKM_LoadBaked(skm_path, raw, len, &baked) < 0) {
        return false;
    }

    const uint32_t num_frames = baked.num_frames;
    const uint32_t num_meshes = baked.num_meshes;
    if (!num_frames || !num_meshes) {
        SKM_FreeBaked(&baked);
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "SKM meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "SKM model bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        SKM_FreeBaked(&baked);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked.frame_mins[f], model_bounds[f].mins);
        VectorCopy(baked.frame_maxs[f], model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const skm_baked_mesh_t *sm = &baked.meshes[m];
        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_tris * 3u;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "SKM frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "SKM vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "SKM UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "SKM positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "SKM normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "SKM frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "SKM mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "SKM UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "SKM indices");
        mesh->skins = sm->num_skins
            ? VK_Entity_CallocArray(sm->num_skins, sizeof(qhandle_t), "SKM skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (sm->num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = sm->num_skins;

        for (uint32_t s = 0; s < sm->num_skins; s++) {
            mesh->skins[s] = VK_UI_RegisterImage(sm->skin_names[s], IT_SKIN, IF_NONE);
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2 + 1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < num_indices; i++) {
            mesh->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                VectorCopy(sm->positions[base + v], dst_pos);
                VectorCopy(sm->normals[base + v], dst_nrm);
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    SKM_FreeBaked(&baked);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    SKM_FreeBaked(&baked);
    return false;
}

static void VK_Entity_ResolveGltfUriPath(const char *gltf_path, const char *uri,
                                         char *out_path, size_t out_size)
{
    if (!out_path || !out_size) {
        return;
    }
    out_path[0] = '\0';
    if (!uri || !uri[0]) {
        return;
    }
    char rel_path[MAX_QPATH] = { 0 };
    if (R_Gltf_ResolveUriPath(gltf_path, uri, rel_path, sizeof(rel_path))) {
        if (FS_FileExists(rel_path)) {
            Q_strlcpy(out_path, rel_path, out_size);
            return;
        }
    }
    if ((strchr(uri, '/') || strchr(uri, '\\')) && strncmp(uri, "data:", 5) != 0 &&
        strchr(uri, ':') == NULL) {
        char vfs_path[MAX_QPATH] = { 0 };
        FS_NormalizePathBuffer(vfs_path, uri, sizeof(vfs_path));
        if (vfs_path[0] && FS_FileExists(vfs_path)) {
            Q_strlcpy(out_path, vfs_path, out_size);
            return;
        }
    }
    if (rel_path[0]) {
        Q_strlcpy(out_path, rel_path, out_size);
    }
}

static uint32_t VK_Entity_GltfSourceHash(const char *s)
{
    uint32_t h = 2166136261u;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
            h ^= (uint32_t)*p;
            h *= 16777619u;
        }
    }
    return h;
}

static const char *VK_Entity_GltfMimeToExt(const char *mime)
{
    if (!mime || !*mime) {
        return ".png";
    }
    if (strstr(mime, "jpeg") || strstr(mime, "jpg")) {
        return ".jpg";
    }
    if (strstr(mime, "tga")) {
        return ".tga";
    }
    if (strstr(mime, "webp")) {
        return ".webp";
    }
    if (strstr(mime, "ktx")) {
        return ".ktx2";
    }
    if (strstr(mime, "dds")) {
        return ".dds";
    }
    return ".png";
}

static bool VK_Entity_LoadGLTF(vk_model_t *model, const r_gltf_model_t *gm)
{
    if (!model || !gm || !gm->num_primitives || !gm->primitives) {
        return false;
    }
    uint32_t num_frames = 1u;
    float anim_duration = 0.0f;
    if (gm->num_joints > 0 && gm->num_animations > 0 && gm->animations[0].duration > 0.01f) {
        anim_duration = gm->animations[0].duration;
        num_frames = (uint32_t)Q_clip((int)ceilf(anim_duration * 20.0f) + 1, 2, 64);
    }

    const uint32_t num_meshes = gm->num_primitives;
    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "glTF meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "glTF model bounds");
    float *all_joint_mats = NULL;
    size_t jstride = 0;
    if (gm->num_joints > 0) {
        size_t jfloats = 0;
        if (!VK_Entity_ArrayBytes(gm->num_joints, 16u, &jstride, "glTF joint stride") ||
            !VK_Entity_ArrayBytes(num_frames, jstride, &jfloats, "glTF all joint mats")) {
            free(meshes);
            free(model_bounds);
            return false;
        }
        all_joint_mats = VK_Entity_CallocArray(jfloats, sizeof(float), "glTF all joint mats");
        if (!all_joint_mats) {
            free(meshes);
            free(model_bounds);
            return false;
        }
        for (uint32_t f = 0; f < num_frames; f++) {
            float t = (num_frames > 1) ? ((float)f / (float)(num_frames - 1)) * anim_duration : 0.0f;
            R_Gltf_EvaluatePose(gm, 0u, t, &all_joint_mats[(size_t)f * jstride]);
        }
    }
    if (!meshes || !model_bounds) {
        free(all_joint_mats);
        free(meshes);
        free(model_bounds);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        ClearBounds(model_bounds[f].mins, model_bounds[f].maxs);
    }

    for (uint32_t p = 0; p < num_meshes; p++) {
        const r_gltf_primitive_t *gp = &gm->primitives[p];
        vk_md2_t *mesh = &meshes[p];
        const uint32_t num_verts = gp->num_vertices;
        const uint32_t num_indices = gp->num_indices;
        size_t frame_vertices = 0, vec_comps = 0, uv_comps = 0;
        if (!num_verts || num_indices < 3u || (num_indices % 3u) != 0u || num_verts > UINT16_MAX ||
            !VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "glTF frame verts") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vec_comps, "glTF vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_comps, "glTF UVs")) {
            goto fail;
        }
        mesh->positions = VK_Entity_CallocArray(vec_comps, sizeof(float), "glTF pos");
        mesh->normals = VK_Entity_CallocArray(vec_comps, sizeof(float), "glTF nrm");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "glTF radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "glTF bounds");
        mesh->uv = VK_Entity_CallocArray(uv_comps, sizeof(float), "glTF uv");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "glTF idx");
        mesh->skins = VK_Entity_CallocArray(1u, sizeof(qhandle_t), "glTF skin");
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices || !mesh->skins) {
            goto fail;
        }
        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = 1u;

        const r_gltf_material_t *gmat = (gp->material_index >= 0 &&
            (uint32_t)gp->material_index < gm->num_materials)
            ? &gm->materials[gp->material_index] : NULL;
        const uint32_t shash = VK_Entity_GltfSourceHash(gm->source_path);
        qhandle_t skin_h = 0;
        char skin_path[MAX_QPATH] = { 0 };
        if (gmat && gmat->base_color_img_idx >= 0 &&
            (uint32_t)gmat->base_color_img_idx < gm->num_embedded_images) {
            const r_gltf_embedded_image_t *ei = &gm->embedded_images[gmat->base_color_img_idx];
            if (ei->data && ei->size > 0) {
                byte *dec = NULL;
                int dw = 0, dh = 0;
                if (R_ImageCodec_DecodeMemoryMalloc(ei->data, ei->size,
                                                    VK_Entity_GltfMimeToExt(ei->mime_type),
                                                    &dw, &dh, &dec, NULL) &&
                    dec && dw > 0 && dh > 0) {
                    const float tr = Q_clipf(gmat->base_color_factor[0], 0.0f, 1.0f);
                    const float tg = Q_clipf(gmat->base_color_factor[1], 0.0f, 1.0f);
                    const float tb = Q_clipf(gmat->base_color_factor[2], 0.0f, 1.0f);
                    const float ta = Q_clipf(gmat->base_color_factor[3], 0.0f, 1.0f);
                    if (tr < 0.999f || tg < 0.999f || tb < 0.999f || ta < 0.999f) {
                        const float sr = powf(tr, 1.0f / 2.2f);
                        const float sg = powf(tg, 1.0f / 2.2f);
                        const float sb = powf(tb, 1.0f / 2.2f);
                        const size_t cnt = (size_t)dw * (size_t)dh;
                        for (size_t px = 0; px < cnt; ++px) {
                            dec[px * 4u + 0u] = (byte)Q_clip((int)((float)dec[px * 4u + 0u] * sr + 0.5f), 0, 255);
                            dec[px * 4u + 1u] = (byte)Q_clip((int)((float)dec[px * 4u + 1u] * sg + 0.5f), 0, 255);
                            dec[px * 4u + 2u] = (byte)Q_clip((int)((float)dec[px * 4u + 2u] * sb + 0.5f), 0, 255);
                            dec[px * 4u + 3u] = (byte)Q_clip((int)((float)dec[px * 4u + 3u] * ta + 0.5f), 0, 255);
                        }
                    }
                    Q_snprintf(skin_path, sizeof(skin_path), "**gltf_emb_%08x_%d_%u**",
                               shash, gmat->base_color_img_idx, p);
                    skin_h = VK_UI_RegisterRawImage(skin_path, dw, dh, dec, IT_SKIN, IF_REPEAT);
                    free(dec);
                }
            }
        }
        if (skin_h <= 0 && gmat && gmat->base_color_uri[0]) {
            VK_Entity_ResolveGltfUriPath(gm->source_path, gmat->base_color_uri, skin_path, sizeof(skin_path));
            skin_h = VK_UI_RegisterImage(skin_path, IT_SKIN, IF_NONE);
        }
        if (skin_h <= 0) {
            byte solid[4 * 4 * 4];
            const float r_lin = gmat ? Q_clipf(gmat->base_color_factor[0], 0.0f, 1.0f) : 1.0f;
            const float g_lin = gmat ? Q_clipf(gmat->base_color_factor[1], 0.0f, 1.0f) : 1.0f;
            const float b_lin = gmat ? Q_clipf(gmat->base_color_factor[2], 0.0f, 1.0f) : 1.0f;
            const float a_lin = gmat ? Q_clipf(gmat->base_color_factor[3], 0.0f, 1.0f) : 1.0f;
            const byte cr = (byte)Q_clip((int)(powf(r_lin, 1.0f / 2.2f) * 255.0f + 0.5f), 0, 255);
            const byte cg = (byte)Q_clip((int)(powf(g_lin, 1.0f / 2.2f) * 255.0f + 0.5f), 0, 255);
            const byte cb = (byte)Q_clip((int)(powf(b_lin, 1.0f / 2.2f) * 255.0f + 0.5f), 0, 255);
            const byte ca = (byte)Q_clip((int)(a_lin * 255.0f + 0.5f), 0, 255);
            for (int px = 0; px < 16; px++) {
                solid[px * 4 + 0] = cr;
                solid[px * 4 + 1] = cg;
                solid[px * 4 + 2] = cb;
                solid[px * 4 + 3] = ca;
            }
            Q_snprintf(skin_path, sizeof(skin_path), "**gltf_%08x_%02x%02x%02x%02x_%u**",
                       shash, cr, cg, cb, ca, p);
            skin_h = VK_UI_RegisterRawImage(skin_path, 4, 4, solid, IT_SKIN, IF_REPEAT);
            if (skin_h <= 0) {
                skin_h = vk_entity.white_image;
            }
        }
        mesh->skins[0] = skin_h;
        if (gmat && skin_h > 0) {
            char norm_path[MAX_QPATH] = { 0 };
            char orm_path[MAX_QPATH] = { 0 };
            if (gmat->normal_uri[0]) {
                VK_Entity_ResolveGltfUriPath(gm->source_path, gmat->normal_uri, norm_path, sizeof(norm_path));
            }
            if (gmat->mr_uri[0]) {
                VK_Entity_ResolveGltfUriPath(gm->source_path, gmat->mr_uri, orm_path, sizeof(orm_path));
            }
            const r_gltf_embedded_image_t *nei = (gmat->normal_img_idx >= 0 &&
                (uint32_t)gmat->normal_img_idx < gm->num_embedded_images)
                ? &gm->embedded_images[gmat->normal_img_idx] : NULL;
            const r_gltf_embedded_image_t *mei = (gmat->mr_img_idx >= 0 &&
                (uint32_t)gmat->mr_img_idx < gm->num_embedded_images)
                ? &gm->embedded_images[gmat->mr_img_idx] : NULL;
            VK_UI_ApplyAuthoredPbrEx(skin_h, gmat->roughness_factor,
                                     gmat->metallic_factor,
                                     gmat->normal_scale,
                                     norm_path[0] ? norm_path : NULL,
                                     nei ? nei->data : NULL, nei ? nei->size : 0,
                                     nei ? VK_Entity_GltfMimeToExt(nei->mime_type) : NULL,
                                     orm_path[0] ? orm_path : NULL,
                                     mei ? mei->data : NULL, mei ? mei->size : 0,
                                     mei ? VK_Entity_GltfMimeToExt(mei->mime_type) : NULL);
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2u + 0u] = gp->vertices[v].uv[0];
            mesh->uv[v * 2u + 1u] = gp->vertices[v].uv[1];
        }
        /* glTF 2.0 specifies CCW front-facing triangles; Quake II alias models use CW */
        for (uint32_t i = 0; i + 2u < num_indices; i += 3u) {
            mesh->indices[i + 0u] = (uint16_t)gp->indices[i + 0u];
            mesh->indices[i + 1u] = (uint16_t)gp->indices[i + 2u];
            mesh->indices[i + 2u] = (uint16_t)gp->indices[i + 1u];
        }
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        const float *joint_mats = all_joint_mats ? &all_joint_mats[(size_t)f * jstride] : NULL;
        for (uint32_t p = 0; p < num_meshes; p++) {
            const r_gltf_primitive_t *gp = &gm->primitives[p];
            vk_md2_t *mesh = &meshes[p];
            const uint32_t num_verts = gp->num_vertices;
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                const r_gltf_vertex_t *gv = &gp->vertices[v];
                float *dp = &mesh->positions[(base + v) * 3u];
                float *dn = &mesh->normals[(base + v) * 3u];
                if (gp->has_skinning && joint_mats && gm->num_joints > 0) {
                    VectorClear(dp);
                    float bm[9] = { 0 };
                    for (int k = 0; k < 4; k++) {
                        float w = gv->weights[k];
                        if (w <= 0.0f || gv->joints[k] >= gm->num_joints)
                            continue;
                        const float *m = &joint_mats[(size_t)gv->joints[k] * 16u];
                        dp[0] += w * (m[0] * gv->pos[0] + m[4] * gv->pos[1] + m[8]  * gv->pos[2] + m[12]);
                        dp[1] += w * (m[1] * gv->pos[0] + m[5] * gv->pos[1] + m[9]  * gv->pos[2] + m[13]);
                        dp[2] += w * (m[2] * gv->pos[0] + m[6] * gv->pos[1] + m[10] * gv->pos[2] + m[14]);
                        bm[0] += w * m[0]; bm[1] += w * m[4]; bm[2] += w * m[8];
                        bm[3] += w * m[1]; bm[4] += w * m[5]; bm[5] += w * m[9];
                        bm[6] += w * m[2]; bm[7] += w * m[6]; bm[8] += w * m[10];
                    }
                    /* 3x3 cofactor/adjugate for inverse-transpose normal transform */
                    float c00 = bm[4] * bm[8] - bm[5] * bm[7];
                    float c01 = bm[5] * bm[6] - bm[3] * bm[8];
                    float c02 = bm[3] * bm[7] - bm[4] * bm[6];
                    float c10 = bm[2] * bm[7] - bm[1] * bm[8];
                    float c11 = bm[0] * bm[8] - bm[2] * bm[6];
                    float c12 = bm[1] * bm[6] - bm[0] * bm[7];
                    float c20 = bm[1] * bm[5] - bm[2] * bm[4];
                    float c21 = bm[2] * bm[3] - bm[0] * bm[5];
                    float c22 = bm[0] * bm[4] - bm[1] * bm[3];
                    float det = bm[0] * c00 + bm[1] * c01 + bm[2] * c02;
                    float sgn = (det < 0.0f) ? -1.0f : 1.0f;
                    dn[0] = sgn * (c00 * gv->normal[0] + c01 * gv->normal[1] + c02 * gv->normal[2]);
                    dn[1] = sgn * (c10 * gv->normal[0] + c11 * gv->normal[1] + c12 * gv->normal[2]);
                    dn[2] = sgn * (c20 * gv->normal[0] + c21 * gv->normal[1] + c22 * gv->normal[2]);
                    if (VectorNormalize(dn) < 1e-5f)
                        VectorSet(dn, 0.0f, 0.0f, 1.0f);
                } else {
                    VectorCopy(gv->pos, dp);
                    VectorCopy(gv->normal, dn);
                }
                AddPointToBounds(dp, mins, maxs);
                AddPointToBounds(dp, model_bounds[f].mins, model_bounds[f].maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    free(all_joint_mats);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    free(all_joint_mats);
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    return false;
}

static void VK_Entity_SubdivideMd2Mesh(vk_md2_t *mesh)
{
    int req_level = R_ModelSubdiv_GetLevel();
    if (!mesh || req_level <= 0 || !mesh->positions || !mesh->normals ||
        !mesh->uv || !mesh->indices || mesh->num_frames == 0 ||
        mesh->num_vertices < 3 || mesh->num_indices < 3 || (mesh->num_indices % 3u) != 0u) {
        return;
    }

    int level = req_level;
    while (level > 0) {
        uint64_t est_tris = (uint64_t)(mesh->num_indices / 3u) << (2 * level);
        uint64_t est_verts = (uint64_t)mesh->num_vertices + est_tris * 3ULL;
        if (est_verts <= UINT16_MAX && est_tris * 3ULL <= (1ULL << 20)) {
            break;
        }
        level--;
    }
    if (level <= 0) {
        return;
    }

    const float crease_deg = R_ModelSubdiv_GetCreaseDegrees();
    size_t total_in_verts = 0;
    size_t in_frames_bytes = 0;
    size_t in_idx_bytes = 0;
    if (!VK_Entity_ArrayBytes(mesh->num_frames, mesh->num_vertices, &total_in_verts, "subdiv frame verts") ||
        !VK_Entity_ArrayBytes(total_in_verts, sizeof(r_subdiv_vertex_t), &in_frames_bytes, "subdiv vertex buf") ||
        !VK_Entity_ArrayBytes(mesh->num_indices, sizeof(uint32_t), &in_idx_bytes, "subdiv index buf")) {
        return;
    }
    r_subdiv_vertex_t *in_frames = malloc(in_frames_bytes);
    uint32_t *in_i = malloc(in_idx_bytes);
    if (!in_frames || !in_i) {
        free(in_frames);
        free(in_i);
        return;
    }
    for (uint32_t i = 0; i < mesh->num_indices; i++) {
        in_i[i] = (uint32_t)mesh->indices[i];
    }
    for (uint32_t f = 0; f < mesh->num_frames; f++) {
        size_t base = (size_t)f * (size_t)mesh->num_vertices;
        for (uint32_t v = 0; v < mesh->num_vertices; v++) {
            r_subdiv_vertex_t *dv = &in_frames[base + v];
            memset(dv, 0, sizeof(*dv));
            VectorCopy(&mesh->positions[(base + v) * 3u], dv->pos);
            VectorCopy(&mesh->normals[(base + v) * 3u], dv->normal);
            dv->uv[0] = mesh->uv[v * 2u + 0u];
            dv->uv[1] = mesh->uv[v * 2u + 1u];
        }
    }

    r_subdiv_vertex_t *out_frames = NULL;
    uint32_t *out_idx = NULL;
    uint32_t out_nv = 0, out_ni = 0;
    if (!R_ModelSubdiv_ApplyMultiFrame(in_frames, mesh->num_frames, mesh->num_vertices,
                                       in_i, mesh->num_indices, level, crease_deg, false,
                                       &out_frames, &out_nv, &out_idx, &out_ni) ||
        out_nv > UINT16_MAX) {
        free(out_frames);
        free(out_idx);
        free(in_frames);
        free(in_i);
        return;
    }

    size_t frame_verts = 0, vec_comps = 0, uv_comps = 0;
    if (!VK_Entity_ArrayBytes(mesh->num_frames, out_nv, &frame_verts, "subdiv frame verts") ||
        !VK_Entity_ArrayBytes(frame_verts, 3, &vec_comps, "subdiv vectors") ||
        !VK_Entity_ArrayBytes(out_nv, 2, &uv_comps, "subdiv UVs")) {
        free(out_frames);
        free(out_idx);
        free(in_frames);
        free(in_i);
        return;
    }

    float *new_pos = VK_Entity_CallocArray(vec_comps, sizeof(float), "subdiv pos");
    float *new_nrm = VK_Entity_CallocArray(vec_comps, sizeof(float), "subdiv nrm");
    float *new_uv  = VK_Entity_CallocArray(uv_comps, sizeof(float), "subdiv uv");
    uint16_t *new_idx = VK_Entity_CallocArray(out_ni, sizeof(uint16_t), "subdiv idx");
    if (!new_pos || !new_nrm || !new_uv || !new_idx) {
        free(new_pos); free(new_nrm); free(new_uv); free(new_idx);
        free(out_frames); free(out_idx);
        free(in_frames); free(in_i);
        return;
    }

    for (uint32_t v = 0; v < out_nv; v++) {
        new_uv[v * 2u + 0u] = out_frames[v].uv[0];
        new_uv[v * 2u + 1u] = out_frames[v].uv[1];
    }
    for (uint32_t i = 0; i < out_ni; i++) {
        new_idx[i] = (uint16_t)out_idx[i];
    }

    /* Note: mesh->frame_bounds and frame_radii remain UNTOUCHED (base-vertex bounds isolation) */
    for (uint32_t f = 0; f < mesh->num_frames; f++) {
        size_t dst_base = (size_t)f * (size_t)out_nv;
        for (uint32_t v = 0; v < out_nv; v++) {
            VectorCopy(out_frames[dst_base + v].pos, &new_pos[(dst_base + v) * 3u]);
            VectorCopy(out_frames[dst_base + v].normal, &new_nrm[(dst_base + v) * 3u]);
        }
    }

    free(mesh->positions);
    free(mesh->normals);
    free(mesh->uv);
    free(mesh->indices);
    mesh->positions = new_pos;
    mesh->normals = new_nrm;
    mesh->uv = new_uv;
    mesh->indices = new_idx;
    mesh->num_vertices = out_nv;
    mesh->num_indices = out_ni;

    free(out_frames);
    free(out_idx);
    free(in_frames);
    free(in_i);
}

static bool VK_Entity_LoadMDX(vk_model_t *model, const byte *raw, size_t len)
{
    mdx_baked_t baked;
    if (MDX_BakeFromBuffer(model->name, raw, len, &baked) < 0) {
        return false;
    }

    const uint32_t num_frames = baked.num_frames;
    const uint32_t num_meshes = baked.num_subobjects;
    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "MDX meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "MDX bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        MDX_FreeBaked(&baked);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked.frames[f].mins, model_bounds[f].mins);
        VectorCopy(baked.frames[f].maxs, model_bounds[f].maxs);
    }

    qhandle_t loaded_skins[MDX_MAX_SKINS] = { 0 };
    for (uint32_t s = 0; s < baked.num_skins; s++) {
        loaded_skins[s] = VK_UI_RegisterImage(baked.skin_names[s], IT_SKIN, IF_REPEAT);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const mdx_baked_mesh_t *sm = &baked.meshes[m];
        vk_md2_t *mesh = &meshes[m];
        if (sm->num_tris == 0u || sm->num_verts == 0u) {
            continue;
        }

        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_tris * 3u;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "MDX frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "MDX vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "MDX UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "MDX positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "MDX normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "MDX frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "MDX mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "MDX UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "MDX indices");
        mesh->skins = baked.num_skins
            ? VK_Entity_CallocArray(baked.num_skins, sizeof(qhandle_t), "MDX skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (baked.num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = baked.num_skins;

        for (uint32_t s = 0; s < baked.num_skins; s++) {
            mesh->skins[s] = loaded_skins[s];
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2 + 1] = sm->tcoords[v][1];
        }

        memcpy(mesh->indices, sm->indices, (size_t)num_indices * sizeof(uint16_t));

        for (uint32_t f = 0; f < num_frames; f++) {
            const mdx_baked_frame_t *sf = &baked.frames[f];
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                const dmdxtrivertx_t *sv = &sm->frame_verts[base + v];
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                dst_pos[0] = (float)sv->v[0] * sf->scale[0] + sf->translate[0];
                dst_pos[1] = (float)sv->v[1] * sf->scale[1] + sf->translate[1];
                dst_pos[2] = (float)sv->v[2] * sf->scale[2] + sf->translate[2];
                if (sv->lightnormalindex < NUMVERTEXNORMALS) {
                    VectorCopy(bytedirs[sv->lightnormalindex], dst_nrm);
                } else {
                    dst_nrm[0] = 0.0f;
                    dst_nrm[1] = 0.0f;
                    dst_nrm[2] = 1.0f;
                }
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    MDX_FreeBaked(&baked);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    MDX_FreeBaked(&baked);
    return false;
}

static bool VK_Entity_LoadSiNModel(vk_model_t *model, const char *sin_path,
                                   const byte *raw, size_t len)
{
    sin_baked_model_t *baked = NULL;
    if (!Sin_LoadBakedModelFromMemory(sin_path, raw, len, &baked) || !baked) {
        return false;
    }

    const uint32_t num_frames = (uint32_t)baked->num_frames;
    const uint32_t num_meshes = (uint32_t)baked->num_groups;
    if (!num_frames || !num_meshes) {
        Sin_FreeBakedModel(baked);
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "SiN meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "SiN model bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        Sin_FreeBakedModel(baked);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked->frames[f].mins, model_bounds[f].mins);
        VectorCopy(baked->frames[f].maxs, model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const sin_baked_mesh_t *sm = &baked->groups[m];
        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = (uint32_t)sm->num_verts;
        const uint32_t num_indices = (uint32_t)sm->num_indices;
        const uint32_t num_skins = (uint32_t)baked->num_skins;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "SiN frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "SiN vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "SiN UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "SiN positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "SiN normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "SiN frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "SiN mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "SiN UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "SiN indices");
        mesh->skins = num_skins
            ? VK_Entity_CallocArray(num_skins, sizeof(qhandle_t), "SiN skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = num_skins;

        for (uint32_t s = 0; s < num_skins; s++) {
            mesh->skins[s] = VK_UI_RegisterImage(baked->skins[s].path, IT_SKIN, IF_NONE);
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->texcoords[v * 2 + 0];
            mesh->uv[v * 2 + 1] = sm->texcoords[v * 2 + 1];
        }

        for (uint32_t i = 0; i < num_indices; i++) {
            mesh->indices[i] = sm->indices[i];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                Sin_EvaluateVertex(baked, (int)f, sm->vert_map[v], dst_pos, dst_nrm);
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    Sin_FreeBakedModel(baked);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    Sin_FreeBakedModel(baked);
    return false;
}

static bool VK_Entity_LoadSiNSprite(vk_model_t *model, const byte *raw, size_t len)
{
    sin_sprite_data_t spr;
    if (!Sin_ParseSpriteText(raw, len, &spr) || spr.num_frames < 1) {
        return false;
    }

    vk_sprite_frame_t *frames = VK_Entity_CallocArray((size_t)spr.num_frames,
                                                      sizeof(*frames),
                                                      "SiN SPRT frames");
    if (!frames) {
        return false;
    }

    for (int i = 0; i < spr.num_frames; i++) {
        frames[i].image = VK_UI_RegisterImage(spr.frames[i], IT_SPRITE, IF_NONE);
        int iw = 32, ih = 32;
        if (frames[i].image) {
            VK_UI_GetPicSize(&iw, &ih, frames[i].image);
        }
        int w = (int)lroundf((float)iw * spr.scale);
        int h = (int)lroundf((float)ih * spr.scale);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        frames[i].width = w;
        frames[i].height = h;
        frames[i].origin_x = w / 2;
        frames[i].origin_y = h / 2;
    }

    model->type = VK_MODEL_SPRITE;
    model->sprite.frames = frames;
    model->sprite.num_frames = (uint32_t)spr.num_frames;
    return true;
}

static bool VK_Entity_LoadFM(vk_model_t *model, const byte *raw, size_t len)
{
    h2_baked_fm_t baked;
    if (H2_BakeFM(raw, len, &baked) < 0) {
        return false;
    }

    const uint32_t num_frames = baked.num_frames;
    const uint32_t num_meshes = baked.num_meshes;
    if (!num_frames || !num_meshes) {
        H2_FreeBakedFM(&baked);
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "FM meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "FM model bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        H2_FreeBakedFM(&baked);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked.frames[f].bounds[0], model_bounds[f].mins);
        VectorCopy(baked.frames[f].bounds[1], model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const h2_fm_baked_mesh_t *sm = &baked.meshes[m];
        vk_md2_t *mesh = &meshes[m];
        if (!sm->num_verts || sm->num_indices < 3) {
            mesh->num_frames = num_frames;
            continue;
        }
        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_indices;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "FM frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "FM vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "FM UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "FM positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "FM normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "FM frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "FM mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "FM UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "FM indices");
        mesh->skins = baked.num_skins
            ? VK_Entity_CallocArray(baked.num_skins, sizeof(qhandle_t), "FM skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (baked.num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = baked.num_skins;

        for (uint32_t s = 0; s < baked.num_skins; s++) {
            const char *sname = baked.skins[s];
            while (*sname == '/' || *sname == '\\')
                sname++;
            mesh->skins[s] = sname[0] ? VK_UI_RegisterImage(sname, IT_SKIN, IF_NONE) : 0;
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2 + 1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < num_indices; i++) {
            mesh->indices[i] = sm->indices[i];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                VectorCopy(sm->positions[base + v], dst_pos);
                VectorCopy(sm->normals[base + v], dst_nrm);
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    H2_FreeBakedFM(&baked);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    H2_FreeBakedFM(&baked);
    return false;
}

static bool VK_Entity_LoadDKM(vk_model_t *model, const char *dkm_path,
                              const byte *raw, size_t len)
{
    dkm_baked_t baked;
    if (DKM_LoadBaked(dkm_path, raw, len, &baked) < 0) {
        return false;
    }

    const uint32_t num_frames = baked.num_frames;
    const uint32_t num_meshes = baked.num_meshes;
    if (!num_frames || !num_meshes) {
        DKM_FreeBaked(&baked);
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "DKM meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "DKM model bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        DKM_FreeBaked(&baked);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked.frame_mins[f], model_bounds[f].mins);
        VectorCopy(baked.frame_maxs[f], model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const dkm_baked_mesh_t *sm = &baked.meshes[m];
        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_tris * 3u;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "DKM frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "DKM vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "DKM UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "DKM positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "DKM normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "DKM frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "DKM mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "DKM UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "DKM indices");
        mesh->skins = sm->num_skins
            ? VK_Entity_CallocArray(sm->num_skins, sizeof(qhandle_t), "DKM skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (sm->num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = sm->num_skins;

        for (uint32_t s = 0; s < sm->num_skins; s++) {
            mesh->skins[s] = sm->skin_names[s][0]
                ? VK_UI_RegisterImage(sm->skin_names[s], IT_SKIN, IF_NONE)
                : 0;
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2 + 1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < num_indices; i++) {
            mesh->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                VectorCopy(sm->positions[base + v], dst_pos);
                VectorCopy(sm->normals[base + v], dst_nrm);
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    DKM_FreeBaked(&baked);
    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    DKM_FreeBaked(&baked);
    return false;
}

static bool VK_Entity_BuildAnoxAlias(vk_model_t *model, anox_baked_model_t *baked)
{
    const uint32_t num_frames = baked->num_frames;
    const uint32_t num_meshes = baked->num_meshes;
    if (!num_frames || !num_meshes) {
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "Anox meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "Anox model bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked->frame_mins[f], model_bounds[f].mins);
        VectorCopy(baked->frame_maxs[f], model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const anox_baked_mesh_t *sm = &baked->meshes[m];
        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_tris * 3u;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "Anox frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "Anox vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "Anox UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "Anox positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "Anox normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "Anox frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "Anox mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "Anox UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "Anox indices");
        mesh->skins = sm->num_skins
            ? VK_Entity_CallocArray(sm->num_skins, sizeof(qhandle_t), "Anox skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (sm->num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = sm->num_skins;

        for (uint32_t s = 0; s < sm->num_skins; s++) {
            mesh->skins[s] = sm->skin_names[s][0]
                ? VK_UI_RegisterImage(sm->skin_names[s], IT_SKIN, IF_NONE)
                : 0;
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2 + 1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < num_indices; i++) {
            mesh->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                VectorCopy(sm->positions[base + v], dst_pos);
                VectorCopy(sm->normals[base + v], dst_nrm);
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    return false;
}

static bool VK_Entity_LoadAnoxMD2(vk_model_t *model, const char *path,
                                  const byte *raw, size_t len)
{
    anox_baked_model_t baked;
    if (Anox_LoadMD2Baked(path, raw, len, &baked) < 0) {
        return false;
    }
    bool ok = VK_Entity_BuildAnoxAlias(model, &baked);
    Anox_FreeBakedModel(&baked);
    return ok;
}

static bool VK_Entity_LoadAnoxMDA(vk_model_t *model, const char *path,
                                  const byte *raw, size_t len)
{
    anox_baked_model_t baked;
    if (Anox_LoadMDABaked(path, raw, len, &baked) < 0) {
        return false;
    }
    bool ok = VK_Entity_BuildAnoxAlias(model, &baked);
    Anox_FreeBakedModel(&baked);
    return ok;
}

static bool VK_Entity_LoadGHB(vk_model_t *model, const char *ghb_path,
                              const byte *raw, size_t len)
{
    sof_baked_ghb_t baked;
    if (SoF_BakeGHB(raw, len, ghb_path, &baked) < 0)
        return false;

    const uint32_t num_meshes = baked.num_meshes;
    const uint32_t num_frames = baked.num_frames;
    if (!num_meshes || !num_frames) {
        SoF_FreeBakedGHB(&baked);
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "GHB meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "GHB model bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        SoF_FreeBakedGHB(&baked);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        const float *fmin = baked.frame_mins ? baked.frame_mins[f] : baked.mins;
        const float *fmax = baked.frame_maxs ? baked.frame_maxs[f] : baked.maxs;
        VectorCopy(fmin, model_bounds[f].mins);
        VectorCopy(fmax, model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const sof_ghb_mesh_t *sm = &baked.meshes[m];
        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_indices;
        size_t frame_verts = 0;
        size_t vec_comp = 0;
        size_t uv_comp = 0;

        if (!num_verts || num_indices < 3 || num_verts > UINT16_MAX ||
            !VK_Entity_ArrayBytes(num_frames, num_verts, &frame_verts, "GHB frame vertices") ||
            !VK_Entity_ArrayBytes(frame_verts, 3, &vec_comp, "GHB vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_comp, "GHB UVs")) {
            goto fail_ghb;
        }

        mesh->positions = VK_Entity_CallocArray(vec_comp, sizeof(float), "GHB positions");
        mesh->normals = VK_Entity_CallocArray(vec_comp, sizeof(float), "GHB normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "GHB frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "GHB bounds");
        mesh->uv = VK_Entity_CallocArray(uv_comp, sizeof(float), "GHB UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "GHB indices");
        mesh->skins = VK_Entity_CallocArray(1, sizeof(qhandle_t), "GHB skins");
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices || !mesh->skins) {
            goto fail_ghb;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = 1;

        const char *skin_path = sm->skin[0] ? sm->skin : "ghoul/comskin/default.tga";
        mesh->skins[0] = VK_UI_RegisterImage(skin_path, IT_SKIN, IF_NONE);

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2u + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2u + 1] = sm->tcoords[v][1];
        }
        for (uint32_t i = 0; i < num_indices; i++)
            mesh->indices[i] = sm->indices[i];

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_p = &mesh->positions[(base + v) * 3u];
                float *dst_n = &mesh->normals[(base + v) * 3u];
                VectorCopy(sm->positions[base + v], dst_p);
                VectorCopy(sm->normals[base + v], dst_n);
                AddPointToBounds(dst_p, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    SoF_FreeBakedGHB(&baked);
    if (num_meshes == 1) {
        model->type = VK_MODEL_MD2;
        model->md2 = meshes[0];
        free(meshes);
        free(model_bounds);
        return true;
    }

    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail_ghb:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    SoF_FreeBakedGHB(&baked);
    return false;
}
static bool VK_Entity_BuildQ1Alias(vk_model_t *model, q1_baked_alias_t *baked)
{
    const uint32_t num_frames = baked->num_frames;
    const uint32_t num_meshes = baked->num_meshes;
    if (!num_frames || !num_meshes) {
        return false;
    }

    vk_md2_t *meshes = VK_Entity_CallocArray(num_meshes, sizeof(*meshes), "Q1 alias meshes");
    vk_md2_frame_bounds_t *model_bounds = VK_Entity_CallocArray(
        num_frames, sizeof(*model_bounds), "Q1 alias bounds");
    if (!meshes || !model_bounds) {
        free(meshes);
        free(model_bounds);
        return false;
    }

    for (uint32_t f = 0; f < num_frames; f++) {
        VectorCopy(baked->frame_mins[f], model_bounds[f].mins);
        VectorCopy(baked->frame_maxs[f], model_bounds[f].maxs);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        const q1_baked_mesh_t *sm = &baked->meshes[m];
        vk_md2_t *mesh = &meshes[m];
        const uint32_t num_verts = sm->num_verts;
        const uint32_t num_indices = sm->num_tris * 3u;
        size_t frame_vertices = 0;
        size_t vector_components = 0;
        size_t uv_components = 0;

        if (!VK_Entity_ArrayBytes(num_frames, num_verts, &frame_vertices, "Q1 frame vertices") ||
            !VK_Entity_ArrayBytes(frame_vertices, 3, &vector_components, "Q1 vectors") ||
            !VK_Entity_ArrayBytes(num_verts, 2, &uv_components, "Q1 UVs") ||
            num_verts > UINT16_MAX) {
            goto fail;
        }

        mesh->positions = VK_Entity_CallocArray(vector_components, sizeof(float), "Q1 positions");
        mesh->normals = VK_Entity_CallocArray(vector_components, sizeof(float), "Q1 normals");
        mesh->frame_radii = VK_Entity_CallocArray(num_frames, sizeof(float), "Q1 frame radii");
        mesh->frame_bounds = VK_Entity_CallocArray(num_frames, sizeof(*mesh->frame_bounds), "Q1 mesh bounds");
        mesh->uv = VK_Entity_CallocArray(uv_components, sizeof(float), "Q1 UVs");
        mesh->indices = VK_Entity_CallocArray(num_indices, sizeof(uint16_t), "Q1 indices");
        mesh->skins = sm->num_skins
            ? VK_Entity_CallocArray(sm->num_skins, sizeof(qhandle_t), "Q1 skins")
            : NULL;
        if (!mesh->positions || !mesh->normals || !mesh->frame_radii ||
            !mesh->frame_bounds || !mesh->uv || !mesh->indices ||
            (sm->num_skins && !mesh->skins)) {
            goto fail;
        }

        mesh->num_frames = num_frames;
        mesh->num_vertices = num_verts;
        mesh->num_indices = num_indices;
        mesh->num_skins = sm->num_skins;

        for (uint32_t s = 0; s < sm->num_skins; s++) {
            char skname[MAX_QPATH];
            Q_snprintf(skname, sizeof(skname), "*q1mdl_%s_m%u_s%u", model->name, m, s);
            imageflags_t sk_flags = IF_REPEAT | (sm->skins[s].transparent ? IF_TRANSPARENT : IF_NONE);
            mesh->skins[s] = VK_UI_RegisterRawImage(skname, sm->skins[s].width, sm->skins[s].height,
                                                    sm->skins[s].rgba, IT_SKIN, sk_flags);
            if (mesh->skins[s] && sm->skins[s].glow_rgba) {
                VK_UI_AttachRawGlowmap(mesh->skins[s], sm->skins[s].width, sm->skins[s].height,
                                       sm->skins[s].glow_rgba);
            }
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            mesh->uv[v * 2 + 0] = sm->tcoords[v][0];
            mesh->uv[v * 2 + 1] = sm->tcoords[v][1];
        }

        for (uint32_t i = 0; i < num_indices; i++) {
            mesh->indices[i] = (uint16_t)sm->indices[i];
        }

        for (uint32_t f = 0; f < num_frames; f++) {
            vec3_t mins, maxs;
            ClearBounds(mins, maxs);
            size_t base = (size_t)f * (size_t)num_verts;
            for (uint32_t v = 0; v < num_verts; v++) {
                float *dst_pos = &mesh->positions[(base + v) * 3u];
                float *dst_nrm = &mesh->normals[(base + v) * 3u];
                VectorCopy(sm->positions[base + v], dst_pos);
                VectorCopy(sm->normals[base + v], dst_nrm);
                AddPointToBounds(dst_pos, mins, maxs);
            }
            mesh->frame_radii[f] = RadiusFromBounds(mins, maxs);
            VectorCopy(mins, mesh->frame_bounds[f].mins);
            VectorCopy(maxs, mesh->frame_bounds[f].maxs);
        }
    }

    if (num_meshes == 1) {
        model->type = VK_MODEL_MD2;
        model->md2 = meshes[0];
        free(meshes);
        free(model_bounds);
        return true;
    }

    model->type = VK_MODEL_MD3;
    model->md3.meshes = meshes;
    model->md3.num_meshes = num_meshes;
    model->md3.num_frames = num_frames;
    model->md3.frame_bounds = model_bounds;
    return true;

fail:
    for (uint32_t m = 0; m < num_meshes; m++) {
        VK_Entity_FreeMd2Mesh(&meshes[m]);
    }
    free(meshes);
    free(model_bounds);
    return false;
}

static bool VK_Entity_LoadQ1MDL(vk_model_t *model, const byte *raw, size_t len)
{
    q1_baked_alias_t baked;
    if (Q1_LoadBakedMDL(model->name, raw, len, &baked) < 0) {
        return false;
    }
    bool ok = VK_Entity_BuildQ1Alias(model, &baked);
    Q1_FreeBakedAlias(&baked);
    return ok;
}

static bool VK_Entity_LoadQ1BSPItem(vk_model_t *model, const byte *raw, size_t len)
{
    q1_baked_alias_t baked;
    if (Q1_LoadBakedBSPItem(model->name, raw, len, &baked) < 0) {
        return false;
    }
    bool ok = VK_Entity_BuildQ1Alias(model, &baked);
    Q1_FreeBakedAlias(&baked);
    return ok;
}

static bool VK_Entity_LoadQ1SPR(vk_model_t *model, const byte *raw, size_t len)
{
    q1_baked_spr_t spr;
    if (Q1_LoadBakedSPR(model->name, raw, len, &spr) < 0) {
        return false;
    }
    if (spr.num_frames == 0) {
        Q1_FreeBakedSPR(&spr);
        return false;
    }

    vk_sprite_frame_t *frames = VK_Entity_CallocArray(spr.num_frames, sizeof(*frames), "Q1 sprite frames");
    if (!frames) {
        Q1_FreeBakedSPR(&spr);
        return false;
    }

    for (uint32_t i = 0; i < spr.num_frames; i++) {
        const q1_baked_spr_frame_t *sf = &spr.frames[i];
        char sname[MAX_QPATH];
        Q_snprintf(sname, sizeof(sname), "*q1spr_%s_%u", model->name, i);
        frames[i].width = sf->width;
        frames[i].height = sf->height;
        frames[i].origin_x = sf->origin_x;
        frames[i].origin_y = sf->origin_y;
        frames[i].image = VK_UI_RegisterRawImage(sname, sf->width, sf->height, sf->rgba,
                                                 IT_SPRITE, IF_TRANSPARENT);
    }

    Q1_FreeBakedSPR(&spr);
    model->type = VK_MODEL_SPRITE;
    model->sprite.frames = frames;
    model->sprite.num_frames = spr.num_frames;
    return true;
}

typedef enum {
    VK_ENTITY_BLEND_OPAQUE,
    VK_ENTITY_BLEND_REFLECT_OPAQUE,
    VK_ENTITY_BLEND_REFLECT_OPAQUE_FLIP,
    VK_ENTITY_BLEND_OPAQUE_ALPHATEST,
    VK_ENTITY_BLEND_OPAQUE_NO_DEPTH_WRITE,
    VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT,
    VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT_NO_FOG,
    VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE,
    VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG,
    VK_ENTITY_BLEND_CUTOUT,
    VK_ENTITY_BLEND_ALPHA,
    VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE,
    VK_ENTITY_BLEND_ADDITIVE,
    VK_ENTITY_BLEND_MOD2X,
    VK_ENTITY_BLEND_CELSHADING,
    VK_ENTITY_BLEND_FLARE,
    VK_ENTITY_BLEND_OCCLUSION,
} vk_entity_blend_t;

typedef enum {
    VK_ENTITY_STENCIL_NONE = 0,
    // The dedicated bloom attachment cannot replay equal alias depth values
    // reliably on every Vulkan depth format, so additive rim emission is
    // extracted in its own depth-disabled pipeline.
    VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
    VK_ENTITY_STENCIL_OUTLINE_LOS_MASK,
    VK_ENTITY_STENCIL_OUTLINE_LOS_SHELL,
    VK_ENTITY_STENCIL_OUTLINE_XRAY_MASK,
    VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_VIS,
    VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_OCC,
    VK_ENTITY_STENCIL_PLANAR_SHADOW,
} vk_entity_stencil_t;

typedef enum {
    VK_ENTITY_VERTEX_LAYOUT_DYNAMIC = 0,
    VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
    VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
    VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE,
    VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM,
#if USE_MD5
    VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
#endif
} vk_entity_vertex_layout_t;

static bool VK_Entity_CreatePipelineSpecCached(vk_context_t *ctx,
                                               VkPipelineCache pipeline_cache,
                                               vk_entity_blend_t blend_mode,
                                               bool depth_hack,
                                               vk_entity_stencil_t stencil_mode,
                                               vk_entity_vertex_layout_t vertex_layout,
                                               bool bloom_extract,
                                               bool bloom_depth_sample,
                                               int shadow_filter_spec,
                                               VkPipeline *out_pipeline,
                                               VkPipeline *out_single_sample,
                                               bool deferred_register)
{
    if (out_pipeline) *out_pipeline = VK_NULL_HANDLE;
    if (out_single_sample) *out_single_sample = VK_NULL_HANDLE;
    bool gpu_bmodel_fast_lit_no_fog =
        blend_mode == VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT_NO_FOG;
    bool gpu_bmodel_fast_lit =
        blend_mode == VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT ||
        gpu_bmodel_fast_lit_no_fog;
    bool gpu_bmodel_texture_replace_no_fog =
        blend_mode == VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG;
    bool gpu_bmodel_texture_replace =
        blend_mode == VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE ||
        gpu_bmodel_texture_replace_no_fog;
    const bool gpu_bmodel_texture_replace_specialized =
        gpu_bmodel_texture_replace &&
        (!vk_bmodel_texture_replace_specialization ||
         vk_bmodel_texture_replace_specialization->integer);
    bool gpu_bmodel_opaque_special =
        gpu_bmodel_fast_lit || gpu_bmodel_texture_replace;
    bool reflect_opaque_flip = blend_mode == VK_ENTITY_BLEND_REFLECT_OPAQUE_FLIP;
    bool reflect_opaque = blend_mode == VK_ENTITY_BLEND_REFLECT_OPAQUE ||
                          reflect_opaque_flip;
    bool opaque_alphatest = blend_mode == VK_ENTITY_BLEND_OPAQUE_ALPHATEST;
    bool opaque_no_depth_write =
        blend_mode == VK_ENTITY_BLEND_OPAQUE_NO_DEPTH_WRITE;
    bool alpha_depth_write =
        blend_mode == VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE;
    bool celshading = blend_mode == VK_ENTITY_BLEND_CELSHADING;
    bool flare = blend_mode == VK_ENTITY_BLEND_FLARE;
    bool occlusion = blend_mode == VK_ENTITY_BLEND_OCCLUSION;
    bool cutout = blend_mode == VK_ENTITY_BLEND_CUTOUT;
    bool alpha = blend_mode != VK_ENTITY_BLEND_OPAQUE &&
                 !reflect_opaque &&
                 !opaque_alphatest && !opaque_no_depth_write &&
                 !gpu_bmodel_opaque_special && !occlusion && !cutout;
    bool additive = blend_mode == VK_ENTITY_BLEND_ADDITIVE || flare;
    bool mod2x = blend_mode == VK_ENTITY_BLEND_MOD2X;
    bool outline_mask = stencil_mode == VK_ENTITY_STENCIL_OUTLINE_LOS_MASK ||
                        stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_MASK;
    bool outline_shell = stencil_mode == VK_ENTITY_STENCIL_OUTLINE_LOS_SHELL ||
                         stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_VIS ||
                         stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_OCC;
    bool outline = outline_mask || outline_shell;
    bool planar_shadow = stencil_mode == VK_ENTITY_STENCIL_PLANAR_SHADOW;
    bool no_depth = stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_MASK ||
                    stencil_mode == VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH;
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;

    const uint32_t *vert_code = vk_entity_vert_spv;
    size_t vert_code_size = vk_entity_vert_spv_size;
    if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_MD2) {
        vert_code = vk_entity_gpu_md2_vert_spv;
        vert_code_size = vk_entity_gpu_md2_vert_spv_size;
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL) {
        vert_code = gpu_bmodel_texture_replace_no_fog &&
            gpu_bmodel_texture_replace_specialized
            ? vk_entity_gpu_bmodel_texture_replace_no_fog_vert_spv
            : gpu_bmodel_texture_replace_specialized
            ? vk_entity_gpu_bmodel_texture_replace_vert_spv
            : vk_entity_gpu_bmodel_vert_spv;
        vert_code_size = gpu_bmodel_texture_replace_no_fog &&
            gpu_bmodel_texture_replace_specialized
            ? vk_entity_gpu_bmodel_texture_replace_no_fog_vert_spv_size
            : gpu_bmodel_texture_replace_specialized
            ? vk_entity_gpu_bmodel_texture_replace_vert_spv_size
            : vk_entity_gpu_bmodel_vert_spv_size;
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE) {
        vert_code = vk_entity_gpu_particle_vert_spv;
        vert_code_size = vk_entity_gpu_particle_vert_spv_size;
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM) {
        vert_code = vk_entity_gpu_beam_vert_spv;
        vert_code_size = vk_entity_gpu_beam_vert_spv_size;
    }
#if USE_MD5
    if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_MD5) {
        vert_code = vk_entity_gpu_md5_vert_spv;
        vert_code_size = vk_entity_gpu_md5_vert_spv_size;
    }
#endif
    VkShaderModuleCreateInfo vert_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vert_code_size,
        .pCode = vert_code,
    };
    VkResult vres = vkCreateShaderModule(ctx->device, &vert_info, NULL, &vert);
    if (deferred_register ? (vres != VK_SUCCESS)
                          : !VK_Entity_Check(vres, "vkCreateShaderModule(entity vert)")) {
        return false;
    }

    const bool mrt = !bloom_extract && !bloom_depth_sample && !reflect_opaque &&
        ctx->scene_bloom_mrt_active;
    const bool use_unlit_fx_no_discard =
        (planar_shadow || occlusion) && !bloom_extract && !bloom_depth_sample;
    const bool use_unlit_fx =
        !use_unlit_fx_no_discard && !ctx->retro_3d_pipelines_active &&
        (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE ||
         vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM ||
         flare) &&
        !bloom_extract && !bloom_depth_sample && !celshading && !outline;
    const bool pure_opaque_shader =
        (blend_mode == VK_ENTITY_BLEND_OPAQUE || reflect_opaque || opaque_no_depth_write) &&
        !bloom_extract && !bloom_depth_sample && !outline && !planar_shadow;
    const uint32_t *frag_code = celshading
        ? (mrt ? vk_entity_celshading_mrt_frag_spv
               : vk_entity_celshading_frag_spv)
        : use_unlit_fx_no_discard
        ? (mrt ? vk_entity_unlit_fx_no_discard_mrt_frag_spv
               : vk_entity_unlit_fx_no_discard_frag_spv)
        : use_unlit_fx
        ? (mrt ? vk_entity_unlit_fx_mrt_frag_spv
               : vk_entity_unlit_fx_frag_spv)
        : gpu_bmodel_fast_lit_no_fog
        ? (mrt ? vk_entity_gpu_bmodel_fast_lit_no_fog_mrt_frag_spv
               : vk_entity_gpu_bmodel_fast_lit_no_fog_frag_spv)
        : gpu_bmodel_fast_lit
        ? (mrt ? vk_entity_gpu_bmodel_fast_lit_mrt_frag_spv
               : vk_entity_gpu_bmodel_fast_lit_frag_spv)
        : gpu_bmodel_texture_replace_no_fog && gpu_bmodel_texture_replace_specialized
        ? (mrt ? vk_entity_gpu_bmodel_texture_replace_no_fog_mrt_frag_spv
               : vk_entity_gpu_bmodel_texture_replace_no_fog_frag_spv)
        : gpu_bmodel_texture_replace_specialized
        ? (mrt ? vk_entity_gpu_bmodel_texture_replace_mrt_frag_spv
               : vk_entity_gpu_bmodel_texture_replace_frag_spv)
        : bloom_depth_sample ? vk_entity_bloom_extract_depth_frag_spv
        : bloom_extract ? vk_entity_bloom_extract_frag_spv
        : pure_opaque_shader
        ? (mrt ? vk_entity_opaque_mrt_frag_spv : vk_entity_opaque_frag_spv)
        : (mrt ? vk_entity_mrt_frag_spv : vk_entity_frag_spv);
    const size_t frag_code_size = celshading
        ? (mrt ? vk_entity_celshading_mrt_frag_spv_size
               : vk_entity_celshading_frag_spv_size)
        : use_unlit_fx_no_discard
        ? (mrt ? vk_entity_unlit_fx_no_discard_mrt_frag_spv_size
               : vk_entity_unlit_fx_no_discard_frag_spv_size)
        : use_unlit_fx
        ? (mrt ? vk_entity_unlit_fx_mrt_frag_spv_size
               : vk_entity_unlit_fx_frag_spv_size)
        : gpu_bmodel_fast_lit_no_fog
        ? (mrt ? vk_entity_gpu_bmodel_fast_lit_no_fog_mrt_frag_spv_size
               : vk_entity_gpu_bmodel_fast_lit_no_fog_frag_spv_size)
        : gpu_bmodel_fast_lit
        ? (mrt ? vk_entity_gpu_bmodel_fast_lit_mrt_frag_spv_size
               : vk_entity_gpu_bmodel_fast_lit_frag_spv_size)
        : gpu_bmodel_texture_replace_no_fog && gpu_bmodel_texture_replace_specialized
        ? (mrt ? vk_entity_gpu_bmodel_texture_replace_no_fog_mrt_frag_spv_size
               : vk_entity_gpu_bmodel_texture_replace_no_fog_frag_spv_size)
        : gpu_bmodel_texture_replace_specialized
        ? (mrt ? vk_entity_gpu_bmodel_texture_replace_mrt_frag_spv_size
               : vk_entity_gpu_bmodel_texture_replace_frag_spv_size)
        : bloom_depth_sample ? vk_entity_bloom_extract_depth_frag_spv_size
        : bloom_extract ? vk_entity_bloom_extract_frag_spv_size
        : pure_opaque_shader
        ? (mrt ? vk_entity_opaque_mrt_frag_spv_size
               : vk_entity_opaque_frag_spv_size)
        : (mrt ? vk_entity_mrt_frag_spv_size : vk_entity_frag_spv_size);
    VkShaderModuleCreateInfo frag_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = frag_code_size,
        .pCode = frag_code,
    };
    VkResult fres = vkCreateShaderModule(ctx->device, &frag_info, NULL, &frag);
    if (deferred_register ? (fres != VK_SUCCESS)
                          : !VK_Entity_Check(fres, "vkCreateShaderModule(entity frag)")) {
        vkDestroyShaderModule(ctx->device, vert, NULL);
        return false;
    }

    const int32_t vol_blend_spec =
        (!bloom_extract && !bloom_depth_sample && !outline && !planar_shadow && alpha)
            ? (additive ? 2 : 1)
            : 0;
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
    const VkSpecializationInfo vert_spec_info = {
        .mapEntryCount = 1,
        .pMapEntries = &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };
    const VkSpecializationInfo frag_spec_info = {
        .mapEntryCount = shadow_filter_spec >= 0 ? 3u : 2u,
        .pMapEntries = shadow_filter_spec >= 0 ? spec_entries : &spec_entries[1],
        .dataSize = sizeof(spec_vals),
        .pData = spec_vals,
    };

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main", .pSpecializationInfo = &vert_spec_info },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main", .pSpecializationInfo = &frag_spec_info },
    };

    VkVertexInputBindingDescription bindings[4] = { 0 };
    VkVertexInputAttributeDescription attrs[15] = { 0 };
    uint32_t binding_count = 0;
    uint32_t attr_count = 0;
    if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_MD2) {
        bindings[0] = (VkVertexInputBindingDescription) {
            .binding = 0,
            .stride = sizeof(vk_md2_gpu_frame_vertex_t),
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        };
        bindings[1] = bindings[0];
        bindings[1].binding = 1;
        bindings[2] = (VkVertexInputBindingDescription) {
            .binding = 2,
            .stride = sizeof(float) * 2,
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        };
        bindings[3] = (VkVertexInputBindingDescription) {
            .binding = 3,
            .stride = sizeof(vk_md2_gpu_instance_t),
            .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
        };
        binding_count = 4;
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_md2_gpu_frame_vertex_t, pos),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_md2_gpu_frame_vertex_t, normal),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 2, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_md2_gpu_frame_vertex_t, pos),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 3, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_md2_gpu_frame_vertex_t, normal),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 4, .binding = 2, .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = 0,
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 5, .binding = 3, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_md2_gpu_instance_t, origin_frontlerp),
        };
        for (uint32_t axis = 0; axis < 3; axis++) {
            attrs[attr_count++] = (VkVertexInputAttributeDescription) {
                .location = 6 + axis, .binding = 3,
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .offset = offsetof(vk_md2_gpu_instance_t, scaled_axis) +
                    axis * sizeof(float) * 4,
            };
        }
        for (uint32_t axis = 0; axis < 3; axis++) {
            attrs[attr_count++] = (VkVertexInputAttributeDescription) {
                .location = 9 + axis, .binding = 3,
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .offset = offsetof(vk_md2_gpu_instance_t, normal_axis) +
                    axis * sizeof(float) * 4,
            };
        }
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 12, .binding = 3, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_md2_gpu_instance_t, shell),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 13, .binding = 3, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_md2_gpu_instance_t, color),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 14, .binding = 3, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_md2_gpu_instance_t, flags),
        };
#if USE_MD5
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_MD5) {
        bindings[0] = (VkVertexInputBindingDescription) {
            .binding = 0,
            .stride = sizeof(vk_md5_gpu_vertex_t),
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        };
        bindings[1] = (VkVertexInputBindingDescription) {
            .binding = 1,
            .stride = sizeof(vk_md5_gpu_instance_t),
            .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
        };
        binding_count = 2;
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_md5_gpu_vertex_t, normal),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_md5_gpu_vertex_t, uv),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 2, .binding = 0, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_md5_gpu_vertex_t, weight_offset),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 3, .binding = 0, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_md5_gpu_vertex_t, weight_count),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 4, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_md5_gpu_instance_t, origin),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 5, .binding = 1, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_md5_gpu_instance_t, joint_palette_offset),
        };
        for (uint32_t axis = 0; axis < 3; axis++) {
            attrs[attr_count++] = (VkVertexInputAttributeDescription) {
                .location = 6 + axis, .binding = 1,
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .offset = offsetof(vk_md5_gpu_instance_t, scaled_axis) +
                    axis * sizeof(float) * 4,
            };
        }
        for (uint32_t axis = 0; axis < 3; axis++) {
            attrs[attr_count++] = (VkVertexInputAttributeDescription) {
                .location = 9 + axis, .binding = 1,
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .offset = offsetof(vk_md5_gpu_instance_t, normal_axis) +
                    axis * sizeof(float) * 4,
            };
        }
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 12, .binding = 1, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_md5_gpu_instance_t, shell),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 13, .binding = 1, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_md5_gpu_instance_t, color),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 14, .binding = 1, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_md5_gpu_instance_t, flags),
        };
#endif
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL) {
        bindings[0] = (VkVertexInputBindingDescription) {
            .binding = 0,
            .stride = sizeof(vk_bmodel_gpu_vertex_t),
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        };
        bindings[1] = (VkVertexInputBindingDescription) {
            .binding = 1,
            .stride = sizeof(vk_bmodel_gpu_instance_t),
            .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
        };
        binding_count = 2;
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_bmodel_gpu_vertex_t, pos),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_bmodel_gpu_vertex_t, uv),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_bmodel_gpu_vertex_t, lm_uv),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 3, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_bmodel_gpu_vertex_t, normal),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 4, .binding = 0, .format = VK_FORMAT_R32_SFLOAT,
            .offset = offsetof(vk_bmodel_gpu_vertex_t, alpha),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 5, .binding = 0, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_bmodel_gpu_vertex_t, flags),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 6, .binding = 1, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_bmodel_gpu_instance_t, origin),
        };
        for (uint32_t axis = 0; axis < 3; axis++) {
            attrs[attr_count++] = (VkVertexInputAttributeDescription) {
                .location = 7 + axis, .binding = 1,
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .offset = offsetof(vk_bmodel_gpu_instance_t, scaled_axis) +
                    axis * sizeof(float) * 4,
            };
        }
        for (uint32_t axis = 0; axis < 3; axis++) {
            attrs[attr_count++] = (VkVertexInputAttributeDescription) {
                .location = 10 + axis, .binding = 1,
                .format = VK_FORMAT_R32G32B32A32_SFLOAT,
                .offset = offsetof(vk_bmodel_gpu_instance_t, normal_axis) +
                    axis * sizeof(float) * 4,
            };
        }
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 13, .binding = 1, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_bmodel_gpu_instance_t, color),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 14, .binding = 1, .format = VK_FORMAT_R32_UINT,
            .offset = offsetof(vk_bmodel_gpu_instance_t, flags),
        };
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE) {
        bindings[0] = (VkVertexInputBindingDescription) {
            .binding = 0,
            .stride = sizeof(vk_particle_gpu_instance_t),
            .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
        };
        binding_count = 1;
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
            .offset = offsetof(vk_particle_gpu_instance_t, origin_scale),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 1, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_particle_gpu_instance_t, color),
        };
    } else if (vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM) {
        bindings[0] = (VkVertexInputBindingDescription) {
            .binding = 0,
            .stride = sizeof(vk_beam_gpu_instance_t),
            .inputRate = VK_VERTEX_INPUT_RATE_INSTANCE,
        };
        binding_count = 1;
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_beam_gpu_instance_t, start),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_beam_gpu_instance_t, end),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 2, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
            .offset = offsetof(vk_beam_gpu_instance_t, right),
        };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) {
            .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_beam_gpu_instance_t, color),
        };
    } else {
        bindings[0] = (VkVertexInputBindingDescription) {
            .binding = 0,
            .stride = sizeof(vk_vertex_t),
            .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        };
        binding_count = 1;
        attrs[attr_count++] = (VkVertexInputAttributeDescription) { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_vertex_t, pos) };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(vk_vertex_t, uv) };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) { .location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(vk_vertex_t, lm_uv) };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) { .location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = offsetof(vk_vertex_t, color) };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) { .location = 4, .binding = 0, .format = VK_FORMAT_R32_UINT, .offset = offsetof(vk_vertex_t, flags) };
        attrs[attr_count++] = (VkVertexInputAttributeDescription) { .location = 5, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(vk_vertex_t, normal) };
    }
    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = binding_count,
        .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = attr_count,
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
    const bool opaque_cullable =
        ctx->opaque_cull_enabled && !depth_hack && !bloom_extract &&
        !bloom_depth_sample && !reflect_opaque && !celshading && !outline && !planar_shadow &&
        !alpha && !cutout && !opaque_alphatest && !opaque_no_depth_write &&
        !flare && !occlusion &&
        vertex_layout != VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE &&
        vertex_layout != VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM;
    const bool dynamic_depth_bias =
        !celshading && !planar_shadow && !bloom_extract &&
        !bloom_depth_sample && !occlusion && !flare && !outline &&
        vertex_layout == VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL;
    VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = celshading ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL,
        // The scene viewport has negative height, which reverses the winding
        // relative to OpenGL. Cull Vulkan back faces for cel silhouettes
        // (matching GL_FRONT) and mirrored planar reflections (det < 0),
        // and Vulkan front faces for opaque alias/bmodel meshes and unflipped
        // portal/camera subviews (matching GL_BACK), keeping depth_hack weapons
        // (left-hand reflect_x) and transparent/cutout/sprite primitives two-sided.
        .cullMode = celshading ? VK_CULL_MODE_BACK_BIT
                  : reflect_opaque
                      ? (ctx->opaque_cull_enabled
                            ? (reflect_opaque_flip ? VK_CULL_MODE_BACK_BIT
                                                   : VK_CULL_MODE_FRONT_BIT)
                            : VK_CULL_MODE_NONE)
                  : opaque_cullable ? VK_CULL_MODE_FRONT_BIT
                                    : VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = (planar_shadow || dynamic_depth_bias) ? VK_TRUE : VK_FALSE,
        .depthBiasConstantFactor = planar_shadow ? -2.0f : 0.0f,
        .depthBiasSlopeFactor = planar_shadow ? -1.0f : 0.0f,
        .lineWidth = 1.0f,
    };
    const bool enable_a2c = (!bloom_extract && !bloom_depth_sample && !reflect_opaque &&
                             ctx->scene_samples > VK_SAMPLE_COUNT_1_BIT &&
                             (cutout || opaque_alphatest) && !alpha && !celshading &&
                             vk_entity.a2c_enabled);
    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = (bloom_extract || bloom_depth_sample || reflect_opaque)
            ? VK_SAMPLE_COUNT_1_BIT : ctx->scene_samples,
        .alphaToCoverageEnable = enable_a2c ? VK_TRUE : VK_FALSE,
    };
    const uint32_t los_bit = R_PLAYERVIS_STENCIL_LOS_BIT;
    const uint32_t xray_bit = R_PLAYERVIS_STENCIL_XRAY_BIT;
    const uint32_t both_bits = los_bit | xray_bit;
    VkStencilOpState stencil = {
        .failOp = VK_STENCIL_OP_KEEP,
        .passOp = VK_STENCIL_OP_KEEP,
        .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .compareMask = 0xFFu,
        .writeMask = 0u,
        .reference = 0u,
    };
    if (stencil_mode == VK_ENTITY_STENCIL_OUTLINE_LOS_MASK) {
        stencil.passOp = VK_STENCIL_OP_REPLACE;
        stencil.compareOp = VK_COMPARE_OP_ALWAYS;
        stencil.compareMask = 0xFFu;
        stencil.writeMask = both_bits;
        stencil.reference = both_bits;
    } else if (stencil_mode == VK_ENTITY_STENCIL_OUTLINE_LOS_SHELL) {
        stencil.passOp = VK_STENCIL_OP_REPLACE;
        stencil.compareOp = VK_COMPARE_OP_NOT_EQUAL;
        stencil.compareMask = los_bit;
        stencil.writeMask = both_bits;
        stencil.reference = both_bits;
    } else if (stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_MASK) {
        stencil.passOp = VK_STENCIL_OP_REPLACE;
        stencil.compareOp = VK_COMPARE_OP_ALWAYS;
        stencil.compareMask = 0xFFu;
        stencil.writeMask = xray_bit;
        stencil.reference = xray_bit;
    } else if (stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_VIS ||
               stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_OCC) {
        stencil.passOp = VK_STENCIL_OP_REPLACE;
        stencil.compareOp = VK_COMPARE_OP_NOT_EQUAL;
        stencil.compareMask = xray_bit;
        stencil.writeMask = xray_bit;
        stencil.reference = xray_bit;
    } else if (planar_shadow) {
        stencil.compareOp = VK_COMPARE_OP_NOT_EQUAL;
        stencil.compareMask = VK_ENTITY_PLANAR_SHADOW_STENCIL_BIT;
        stencil.writeMask = VK_ENTITY_PLANAR_SHADOW_STENCIL_BIT;
        stencil.reference = VK_ENTITY_PLANAR_SHADOW_STENCIL_BIT;
        stencil.passOp = VK_STENCIL_OP_REPLACE;
    }

    VkPipelineDepthStencilStateCreateInfo depth = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = (flare || no_depth) ? VK_FALSE : VK_TRUE,
        .depthWriteEnable = (!outline && !planar_shadow && (!alpha || alpha_depth_write) && !cutout &&
                             !opaque_no_depth_write && !occlusion && !bloom_extract)
            ? VK_TRUE : VK_FALSE,
        .depthCompareOp = (stencil_mode == VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_OCC)
            ? VK_COMPARE_OP_GREATER
            : VK_COMPARE_OP_LESS_OR_EQUAL,
        .stencilTestEnable = (outline || planar_shadow) ? VK_TRUE : VK_FALSE,
        .front = stencil,
        .back = stencil,
    };
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable = alpha ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = mod2x ? VK_BLEND_FACTOR_DST_COLOR
                                     : VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = mod2x ? VK_BLEND_FACTOR_SRC_COLOR
                                     : additive ? VK_BLEND_FACTOR_ONE
                                                : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        // Preserve scene_color.a (which stores ssr_mat_weight for opaque world
        // and entity surfaces under REND-14 SSR) across translucent/particle/
        // decal/smoke draws in the main scene pass; bloom-extract passes keep
        // their native alpha blend.
        .srcAlphaBlendFactor = (alpha && !bloom_extract) ? VK_BLEND_FACTOR_ZERO
                             : mod2x ? VK_BLEND_FACTOR_ZERO
                             : additive ? VK_BLEND_FACTOR_SRC_ALPHA
                                        : VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = (alpha && !bloom_extract) ? VK_BLEND_FACTOR_ONE
                             : mod2x ? VK_BLEND_FACTOR_ONE
                             : additive ? VK_BLEND_FACTOR_ONE
                                        : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = (occlusion || outline_mask)
            ? 0
            : VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState blend_attachments[2] = {
        blend_attachment,
        blend_attachment,
    };
    if (ctx->independent_blend_supported &&
        (outline || planar_shadow || occlusion)) {
        blend_attachments[1].colorWriteMask = 0;
    }
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = mrt ? 2u : 1u,
        .pAttachments = blend_attachments,
    };
    VkDynamicState states[4];
    uint32_t state_count = 0;
    states[state_count++] = VK_DYNAMIC_STATE_VIEWPORT;
    states[state_count++] = VK_DYNAMIC_STATE_SCISSOR;
    if (celshading) {
        states[state_count++] = VK_DYNAMIC_STATE_LINE_WIDTH;
    }
    if (dynamic_depth_bias) {
        states[state_count++] = VK_DYNAMIC_STATE_DEPTH_BIAS;
    }
    VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = state_count,
        .pDynamicStates = states,
    };

    VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = q_countof(stages),
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = vk_entity.pipeline_layout,
        .renderPass = reflect_opaque ? ctx->reflect_render_pass
                    : bloom_depth_sample ? ctx->bloom_rim_extract_render_pass
                    : bloom_extract ? ctx->bloom_extract_render_pass
                                    : ctx->scene_render_pass,
        .subpass = 0,
    };

    const char *pipe_name =
        reflect_opaque ? "vkCreateGraphicsPipelines(entity reflect opaque)" :
        bloom_depth_sample ? "vkCreateGraphicsPipelines(entity rim bloom depth sample)" :
        bloom_extract ? "vkCreateGraphicsPipelines(entity bloom extract)" :
        outline_mask ? "vkCreateGraphicsPipelines(entity outline mask)" :
        outline_shell ? "vkCreateGraphicsPipelines(entity outline shell)" :
        celshading ? "vkCreateGraphicsPipelines(entity cel shading)" :
        depth_hack ? "vkCreateGraphicsPipelines(entity depthhack)" :
        (occlusion ? "vkCreateGraphicsPipelines(entity flare occlusion)" :
         flare ? "vkCreateGraphicsPipelines(entity flare)" :
         gpu_bmodel_fast_lit_no_fog ? "vkCreateGraphicsPipelines(entity inline-BSP fast lit no fog)" :
         gpu_bmodel_texture_replace_no_fog ? "vkCreateGraphicsPipelines(entity inline-BSP texture replace no fog)" :
         gpu_bmodel_texture_replace ? "vkCreateGraphicsPipelines(entity inline-BSP texture replace)" :
         additive ? "vkCreateGraphicsPipelines(entity additive)" :
         mod2x ? "vkCreateGraphicsPipelines(entity mod2x)" :
         alpha_depth_write ? "vkCreateGraphicsPipelines(entity alpha depth write)" :
         alpha ? "vkCreateGraphicsPipelines(entity alpha)" :
         opaque_no_depth_write ? "vkCreateGraphicsPipelines(entity opaque no depth write)" :
         "vkCreateGraphicsPipelines(entity opaque)");
    VkResult pres = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1, &info, NULL, out_pipeline);
    bool ok = deferred_register ? (pres == VK_SUCCESS) : VK_Entity_Check(pres, pipe_name);

    // Build a compatible one-sample version for the native DOF scene pass.
    // Bloom extraction already has its own single-sample render pass and is
    // deliberately excluded from this mapping.
    if (ok && !bloom_extract && !bloom_depth_sample && !reflect_opaque &&
        ctx->scene_single_sample_render_pass) {
        VkPipeline single_sample_pipeline = VK_NULL_HANDLE;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        multisample.alphaToCoverageEnable = VK_FALSE;
        info.renderPass = ctx->scene_single_sample_render_pass;
        VkResult sres = vkCreateGraphicsPipelines(ctx->device, pipeline_cache, 1, &info, NULL,
                                                  &single_sample_pipeline);
        ok = deferred_register
            ? (sres == VK_SUCCESS)
            : VK_Entity_Check(sres, "vkCreateGraphicsPipelines(entity single sample)");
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

    vkDestroyShaderModule(ctx->device, vert, NULL);
    vkDestroyShaderModule(ctx->device, frag, NULL);
    return ok;
}

static void VK_Entity_RefreshA2cSetting(void)
{
    const cvar_t *cv_a2c = Cvar_FindVar("r_ext_alpha_to_coverage");
    vk_entity.a2c_enabled = cv_a2c && cv_a2c->integer > 0;
}

static bool VK_Entity_CreatePipelineSpec(vk_context_t *ctx, vk_entity_blend_t blend_mode,
                                         bool depth_hack,
                                         vk_entity_stencil_t stencil_mode,
                                         vk_entity_vertex_layout_t vertex_layout,
                                         bool bloom_extract,
                                         bool bloom_depth_sample,
                                         int shadow_filter_spec,
                                         VkPipeline *out_pipeline)
{
    VK_Entity_RefreshA2cSetting();
    return VK_Entity_CreatePipelineSpecCached(
        ctx, ctx->pipeline_cache, blend_mode, depth_hack, stencil_mode,
        vertex_layout, bloom_extract, bloom_depth_sample, shadow_filter_spec,
        out_pipeline, NULL, false);
}

static bool VK_Entity_CreatePipelineEx(vk_context_t *ctx, vk_entity_blend_t blend_mode,
                                       bool depth_hack,
                                       vk_entity_stencil_t stencil_mode,
                                       vk_entity_vertex_layout_t vertex_layout,
                                       bool bloom_extract,
                                       bool bloom_depth_sample,
                                       VkPipeline *out_pipeline)
{
    const int filter_spec = (stencil_mode != VK_ENTITY_STENCIL_NONE &&
                             stencil_mode != VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH)
        ? 0
        : VK_Shadow_ConfiguredFilterSpec();
    return VK_Entity_CreatePipelineSpec(ctx, blend_mode, depth_hack, stencil_mode,
                                        vertex_layout, bloom_extract,
                                        bloom_depth_sample, filter_spec, out_pipeline);
}

static bool VK_Entity_CreatePipeline(vk_context_t *ctx, vk_entity_blend_t blend_mode,
                                     bool depth_hack,
                                     vk_entity_stencil_t stencil_mode,
                                     vk_entity_vertex_layout_t vertex_layout,
                                     VkPipeline *out_pipeline)
{
    return VK_Entity_CreatePipelineEx(ctx, blend_mode, depth_hack, stencil_mode,
                                      vertex_layout, false, false, out_pipeline);
}

static void VK_Entity_ShutdownInternal(vk_context_t *ctx);

bool VK_Entity_Init(vk_context_t *ctx)
{
    memset(&vk_entity, 0, sizeof(vk_entity));
    if (!ctx) {
        return false;
    }
    vk_entity.ctx = ctx;
    vk_entity.registration_sequence = 1;

    if (!vk_drawentities) {
        vk_drawentities = Cvar_Get("vk_drawentities", "1", 0);
    }
    if (!vk_lerpmodels) {
        vk_lerpmodels = Cvar_Get("r_lerpmodels", "1", CVAR_ARCHIVE);
    }
    if (!vk_draworder) {
        vk_draworder = Cvar_Get("vk_draworder", "1", 0);
    }
    if (!vk_partscale) {
        vk_partscale = Cvar_Get("vk_partscale", "2", 0);
    }
    if (!vk_particle_style) {
        vk_particle_style = Cvar_Get("vk_particle_style", "0", 0);
    }
    if (!vk_r_particles_style) {
        vk_r_particles_style = Cvar_Get("r_particles_style", "0", CVAR_ARCHIVE);
    }
    if (vk_r_particles_style) {
        vk_r_particles_style->changed = VK_Entity_ParticleShapeChanged;
    }
    if (!vk_r_caustics) {
        vk_r_caustics = Cvar_Get("r_caustics", "0", CVAR_NOARCHIVE);
    }
    if (!vk_particle_shape) {
        vk_particle_shape = Cvar_Get("vk_particle_shape", "0", CVAR_ARCHIVE);
    }
    if (vk_particle_shape) {
        vk_particle_shape->changed = VK_Entity_ParticleShapeChanged;
    }
    if (!vk_particle_gpu_instancing) {
        // Keeps a native CPU-expanded Vulkan fallback available for driver
        // investigations while defaulting to the compact instanced path.
        vk_particle_gpu_instancing = Cvar_Get("vk_particle_gpu_instancing",
                                              "1", CVAR_ARCHIVE);
    }
    if (!vk_beam_style) {
        vk_beam_style = Cvar_Get("vk_beam_style", "0", 0);
    }
    if (!vk_beam_gpu_instancing) {
        vk_beam_gpu_instancing = Cvar_Get("vk_beam_gpu_instancing", "1",
                                          CVAR_ARCHIVE);
    }
    if (!vk_flare_fade_speed) {
        vk_flare_fade_speed = Cvar_Get("vk_flare_fade_speed", "8", 0);
    }
    if (!vk_player_outline_width) {
        // Shared client presentation control; use the same archived value as
        // OpenGL rather than introducing a renderer-specific visual setting.
        vk_player_outline_width = Cvar_Get("cl_player_outline_width", "2.5",
                                           CVAR_ARCHIVE);
    }
    if (!vk_md2_gpu_lerp) {
        vk_md2_gpu_lerp = Cvar_Get("vk_md2_gpu_lerp", "1",
                                   CVAR_ARCHIVE | CVAR_REFRESH);
    }
    if (!vk_bmodel_fast_lit) {
        // Keep the fully general native Vulkan route available for focused
        // regression/performance comparisons and driver workarounds. This
        // switch is immediate because batch classification is frame-local.
        vk_bmodel_fast_lit = Cvar_Get("vk_bmodel_fast_lit", "1",
                                      CVAR_ARCHIVE);
    }
    if (!vk_bmodel_fast_lit_no_fog) {
        vk_bmodel_fast_lit_no_fog = Cvar_Get("vk_bmodel_fast_lit_no_fog", "1",
                                             CVAR_ARCHIVE);
    }
    if (!vk_bmodel_texture_replace) {
        vk_bmodel_texture_replace = Cvar_Get("vk_bmodel_texture_replace", "1",
                                             CVAR_ARCHIVE);
    }
    if (!vk_bmodel_texture_replace_specialization) {
        vk_bmodel_texture_replace_specialization = Cvar_Get(
            "vk_bmodel_texture_replace_specialization", "1",
            CVAR_ARCHIVE);
    }
    if (!vk_bmodel_binding_cache) {
        // All ordinary inline BSP batches reference the same immutable vertex
        // buffer and the current frame's instance stream.  Avoid redundantly
        // rebinding that pair between adjacent compatible batches, while
        // retaining an immediate switch for driver triage and A/B telemetry.
        vk_bmodel_binding_cache = Cvar_Get("vk_bmodel_binding_cache", "1",
                                           CVAR_ARCHIVE);
    }
    if (!vk_r_parallel_pipelines) {
        vk_r_parallel_pipelines = Cvar_Get("r_vk_parallel_pipelines", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_entity_sort) {
        vk_r_entity_sort = Cvar_Get("r_entity_sort", "1", CVAR_ARCHIVE);
    }
    if (!vk_r_model_lru_mb) {
        vk_r_model_lru_mb = Cvar_Get("r_model_lru_mb", "-1", CVAR_ARCHIVE);
    }
    if (!vk_cull_models) {
        // Match OpenGL's default-on frustum cull before allocating transient
        // entity data. Keep the immediate native switch for A/B captures and
        // for diagnosing unusual model bounds in replacement packs.
        vk_cull_models = Cvar_Get("vk_cull_models", "1", 0);
    }
    if (!vk_celshading) {
        // Mirror the OpenGL cel-pass default. This is renderer-exclusive
        // because the Vulkan replay has independent device requirements.
        vk_celshading = Cvar_Get("vk_celshading", "0", 0);
    }
    if (!vk_zfix) {
        vk_zfix = Cvar_Get("gl_zfix", "0", CVAR_ARCHIVE);
    }
    if (!vk_showorigins) {
        vk_showorigins = Cvar_Get("vk_showorigins", "0", CVAR_CHEAT);
    }
    if (!vk_shadows) {
        vk_shadows = Cvar_Get("gl_shadows", "2", CVAR_ARCHIVE);
    }
    if (!vk_dotshading) {
        vk_dotshading = Cvar_Get("gl_dotshading", "0", 0);
    }
#if USE_MD5
    if (!vk_md5_load) {
        vk_md5_load = Cvar_Get("vk_md5_load", "1", CVAR_FILES);
    }
    if (!vk_md5_use) {
        // Match gl_md5_use's default so both renderers prefer MD5
        // replacement models when the assets are present.
        vk_md5_use = Cvar_Get("vk_md5_use", "1", 0);
    }
    if (!vk_md5_distance) {
        vk_md5_distance = Cvar_Get("vk_md5_distance", "2048", 0);
    }
    if (!vk_md5_gpu_skinning) {
        vk_md5_gpu_skinning = Cvar_Get("vk_md5_gpu_skinning", "1",
                                       CVAR_ARCHIVE | CVAR_REFRESH);
    }
#endif

    VkDescriptorSetLayout ui_set_layout = VK_UI_GetDescriptorSetLayout();
    if (!ui_set_layout) {
        Com_SetLastError("Vulkan entity: descriptor set layout unavailable");
        return false;
    }
    VkDescriptorSetLayout shadow_set_layout = VK_Shadow_GetDescriptorSetLayout();
    if (!shadow_set_layout) {
        Com_SetLastError("Vulkan entity: shadow descriptor set layout unavailable");
        return false;
    }

#if USE_MD5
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
    if (!VK_Entity_Check(vkCreateDescriptorSetLayout(
                             ctx->device, &md5_layout_info, NULL,
                             &vk_entity.gpu_md5_set_layout),
                         "vkCreateDescriptorSetLayout(entity MD5)")) {
        return false;
    }

    VkDescriptorPoolSize md5_pool_size = {
        .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .descriptorCount = VK_MAX_FRAMES_IN_FLIGHT * q_countof(md5_bindings),
    };
    VkDescriptorPoolCreateInfo md5_pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = VK_MAX_FRAMES_IN_FLIGHT,
        .poolSizeCount = 1,
        .pPoolSizes = &md5_pool_size,
    };
    if (!VK_Entity_Check(vkCreateDescriptorPool(ctx->device, &md5_pool_info,
                                                NULL,
                                                &vk_entity.gpu_md5_descriptor_pool),
                         "vkCreateDescriptorPool(entity MD5)")) {
        vkDestroyDescriptorSetLayout(ctx->device,
                                     vk_entity.gpu_md5_set_layout, NULL);
        vk_entity.gpu_md5_set_layout = VK_NULL_HANDLE;
        return false;
    }
    VkDescriptorSetLayout md5_set_layouts[VK_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; i++) {
        md5_set_layouts[i] = vk_entity.gpu_md5_set_layout;
    }
    VkDescriptorSetAllocateInfo md5_alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_entity.gpu_md5_descriptor_pool,
        .descriptorSetCount = VK_MAX_FRAMES_IN_FLIGHT,
        .pSetLayouts = md5_set_layouts,
    };
    if (!VK_Entity_Check(vkAllocateDescriptorSets(
                             ctx->device, &md5_alloc_info,
                             vk_entity.gpu_md5_descriptor_sets),
                         "vkAllocateDescriptorSets(entity MD5)")) {
        vkDestroyDescriptorPool(ctx->device,
                                vk_entity.gpu_md5_descriptor_pool, NULL);
        vkDestroyDescriptorSetLayout(ctx->device,
                                     vk_entity.gpu_md5_set_layout, NULL);
        vk_entity.gpu_md5_descriptor_pool = VK_NULL_HANDLE;
        vk_entity.gpu_md5_set_layout = VK_NULL_HANDLE;
        return false;
    }
#endif

    VkPushConstantRange push = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(renderer_particle_push_t),
    };
    VkDescriptorSetLayout set_layouts[] = {
        ui_set_layout,
        ui_set_layout,
        shadow_set_layout,
#if USE_MD5
        vk_entity.gpu_md5_set_layout,
#endif
    };
    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = q_countof(set_layouts),
        .pSetLayouts = set_layouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    };
    if (!VK_Entity_Check(vkCreatePipelineLayout(ctx->device, &layout_info, NULL, &vk_entity.pipeline_layout),
                         "vkCreatePipelineLayout(entity)")) {
#if USE_MD5
        vkDestroyDescriptorPool(ctx->device, vk_entity.gpu_md5_descriptor_pool,
                                NULL);
        vkDestroyDescriptorSetLayout(ctx->device, vk_entity.gpu_md5_set_layout,
                                     NULL);
        vk_entity.gpu_md5_descriptor_pool = VK_NULL_HANDLE;
        vk_entity.gpu_md5_set_layout = VK_NULL_HANDLE;
#endif
        return false;
    }

    static byte white_rgba[4] = { 255, 255, 255, 255 };
    vk_entity.white_image = VK_UI_RegisterRawImage("**vk_entity_white**", 1, 1, white_rgba,
                                                    IT_PIC, IF_PERMANENT | IF_OPAQUE);
    vk_entity.white_set = VK_UI_GetDescriptorSetForImage(vk_entity.white_image);
    if (!vk_entity.white_set) {
        Com_SetLastError("Vulkan entity: white descriptor unavailable");
        VK_Entity_ShutdownInternal(ctx);
        return false;
    }
    VK_Entity_InitParticleTexture();
    VK_Entity_InitBeamTexture();

    VkQueryPoolCreateInfo query_info = {
        .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = VK_QUERY_TYPE_OCCLUSION,
        .queryCount = MAX_EDICTS,
    };
    for (uint32_t slot = 0; slot < VK_MAX_FRAMES_IN_FLIGHT; ++slot) {
        if (!VK_Entity_Check(vkCreateQueryPool(ctx->device, &query_info, NULL,
                                               &vk_entity.flare_query_pools[slot]),
                             "vkCreateQueryPool(flares)")) {
            VK_Entity_ShutdownInternal(ctx);
            return false;
        }
    }

    vk_entity.initialized = true;
    return true;
}

#if USE_MD5
static void VK_Entity_UpdateMd5DescriptorSets(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device ||
        !vk_entity.gpu_md5_weight_buffer || !vk_entity.gpu_md5_weight_buffer_bytes ||
        !vk_entity.gpu_md5_descriptor_pool || !vk_entity.ctx->frame_count ||
        vk_entity.ctx->current_frame >= vk_entity.ctx->frame_count ||
        vk_entity.ctx->current_frame >= VK_MAX_FRAMES_IN_FLIGHT) {
        return;
    }
    const uint32_t frame_index = vk_entity.ctx->current_frame;
    vk_entity_frame_buffer_t *frame = &vk_entity.frame_buffers[frame_index];
    VkDescriptorSet set = vk_entity.gpu_md5_descriptor_sets[frame_index];
    if (!set || !frame->instance_buffer || !frame->md5_palette_capacity) {
        return;
    }
    if (frame->md5_bound_weight_buffer == vk_entity.gpu_md5_weight_buffer &&
        frame->md5_bound_weight_bytes == vk_entity.gpu_md5_weight_buffer_bytes &&
        frame->md5_bound_palette_buffer == frame->instance_buffer &&
        frame->md5_bound_palette_offset == frame->md5_palette_offset &&
        frame->md5_bound_palette_capacity == frame->md5_palette_capacity) {
        return;
    }
    /* The current frame fence is waited before this stream is prepared.
     * Other frame-indexed descriptor sets can still be pending on the GPU. */
    VkDescriptorBufferInfo weight_info = {
        .buffer = vk_entity.gpu_md5_weight_buffer,
        .range = vk_entity.gpu_md5_weight_buffer_bytes,
    };
    VkDescriptorBufferInfo palette_info = {
        .buffer = frame->instance_buffer,
        .offset = frame->md5_palette_offset,
        .range = frame->md5_palette_capacity,
    };
    VkWriteDescriptorSet writes[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &weight_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pBufferInfo = &palette_info,
        },
    };
    vkUpdateDescriptorSets(vk_entity.ctx->device, q_countof(writes), writes,
                           0, NULL);
    frame->md5_bound_weight_buffer = vk_entity.gpu_md5_weight_buffer;
    frame->md5_bound_weight_bytes = vk_entity.gpu_md5_weight_buffer_bytes;
    frame->md5_bound_palette_buffer = frame->instance_buffer;
    frame->md5_bound_palette_offset = frame->md5_palette_offset;
    frame->md5_bound_palette_capacity = frame->md5_palette_capacity;
}
#endif

static void VK_Entity_DestroyGpuMd2Pipelines(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VkDevice device = vk_entity.ctx->device;
    VkPipeline *pipelines[] = {
        &vk_entity.pipeline_gpu_md2_planar_shadow,
        &vk_entity.pipeline_gpu_md2_bloom_extract_additive_depth_sample,
        &vk_entity.pipeline_gpu_md2_bloom_extract_additive,
        &vk_entity.pipeline_gpu_md2_bloom_extract_alpha,
        &vk_entity.pipeline_gpu_md2_bloom_extract,
        &vk_entity.pipeline_gpu_md2_celshading,
        &vk_entity.pipeline_gpu_md2_depthhack_additive,
        &vk_entity.pipeline_gpu_md2_depthhack_alpha,
        &vk_entity.pipeline_gpu_md2_depthhack_opaque,
        &vk_entity.pipeline_gpu_md2_additive,
        &vk_entity.pipeline_gpu_md2_alpha,
        &vk_entity.pipeline_gpu_md2_opaque,
    };
    for (uint32_t i = 0; i < q_countof(pipelines); i++) {
        if (*pipelines[i]) {
            vkDestroyPipeline(device, *pipelines[i], NULL);
            *pipelines[i] = VK_NULL_HANDLE;
        }
    }
    vk_entity.gpu_md2_available = false;
}

static void VK_Entity_DestroyGpuBmodelPipelines(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VkDevice device = vk_entity.ctx->device;
    VkPipeline *pipelines[] = {
        &vk_entity.pipeline_gpu_bmodel_bloom_extract,
        &vk_entity.pipeline_gpu_bmodel_additive,
        &vk_entity.pipeline_gpu_bmodel_alpha,
        &vk_entity.pipeline_gpu_bmodel_fast_lit_opaque,
        &vk_entity.pipeline_gpu_bmodel_fast_lit_no_fog_opaque,
        &vk_entity.pipeline_gpu_bmodel_texture_replace_opaque,
        &vk_entity.pipeline_gpu_bmodel_texture_replace_no_fog_opaque,
        &vk_entity.pipeline_gpu_bmodel_alphatest,
        &vk_entity.pipeline_gpu_bmodel_opaque,
    };
    for (uint32_t i = 0; i < q_countof(pipelines); i++) {
        if (*pipelines[i]) {
            vkDestroyPipeline(device, *pipelines[i], NULL);
            *pipelines[i] = VK_NULL_HANDLE;
        }
    }
    vk_entity.gpu_bmodel_available = false;
}

static void VK_Entity_DestroyGpuParticlePipelines(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VkDevice device = vk_entity.ctx->device;
    VkPipeline *pipelines[] = {
        &vk_entity.pipeline_gpu_particle_additive,
        &vk_entity.pipeline_gpu_particle_alpha,
    };
    for (uint32_t i = 0; i < q_countof(pipelines); i++) {
        if (*pipelines[i]) {
            vkDestroyPipeline(device, *pipelines[i], NULL);
            *pipelines[i] = VK_NULL_HANDLE;
        }
    }
    vk_entity.gpu_particle_available = false;
}

static void VK_Entity_DestroyGpuBeamPipelines(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VkDevice device = vk_entity.ctx->device;
    VkPipeline *pipelines[] = {
        &vk_entity.pipeline_gpu_beam_bloom_extract_alpha,
        &vk_entity.pipeline_gpu_beam_depthhack_alpha,
        &vk_entity.pipeline_gpu_beam_alpha,
    };
    for (uint32_t i = 0; i < q_countof(pipelines); i++) {
        if (*pipelines[i]) {
            vkDestroyPipeline(device, *pipelines[i], NULL);
            *pipelines[i] = VK_NULL_HANDLE;
        }
    }
    vk_entity.gpu_beam_available = false;
}

#if USE_MD5
static void VK_Entity_DestroyGpuMd5Pipelines(void)
{
    if (!vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VkDevice device = vk_entity.ctx->device;
    VkPipeline *pipelines[] = {
        &vk_entity.pipeline_gpu_md5_planar_shadow,
        &vk_entity.pipeline_gpu_md5_bloom_extract_additive_depth_sample,
        &vk_entity.pipeline_gpu_md5_bloom_extract_additive,
        &vk_entity.pipeline_gpu_md5_bloom_extract_alpha,
        &vk_entity.pipeline_gpu_md5_bloom_extract,
        &vk_entity.pipeline_gpu_md5_celshading,
        &vk_entity.pipeline_gpu_md5_depthhack_additive,
        &vk_entity.pipeline_gpu_md5_depthhack_alpha,
        &vk_entity.pipeline_gpu_md5_depthhack_opaque,
        &vk_entity.pipeline_gpu_md5_additive,
        &vk_entity.pipeline_gpu_md5_alpha,
        &vk_entity.pipeline_gpu_md5_opaque,
    };
    for (uint32_t i = 0; i < q_countof(pipelines); i++) {
        if (*pipelines[i]) {
            vkDestroyPipeline(device, *pipelines[i], NULL);
            *pipelines[i] = VK_NULL_HANDLE;
        }
    }
    vk_entity.gpu_md5_available = false;
}
#endif

void VK_Entity_DestroySwapchainResources(vk_context_t *ctx)
{
    (void)ctx;
    if (!vk_entity.initialized || !vk_entity.ctx || !vk_entity.ctx->device) {
        return;
    }
    VK_Entity_DestroyGpuMd2Pipelines();
    VK_Entity_DestroyGpuBmodelPipelines();
    VK_Entity_DestroyGpuParticlePipelines();
    VK_Entity_DestroyGpuBeamPipelines();
#if USE_MD5
    VK_Entity_DestroyGpuMd5Pipelines();
    vk_entity.md5_pipelines_attempted = false;
    if (vk_entity.pipeline_reflect_gpu_md5) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_gpu_md5, NULL);
        vk_entity.pipeline_reflect_gpu_md5 = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_reflect_gpu_md5_flip) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_gpu_md5_flip, NULL);
        vk_entity.pipeline_reflect_gpu_md5_flip = VK_NULL_HANDLE;
    }
#endif
    if (vk_entity.pipeline_reflect_opaque) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_opaque, NULL);
        vk_entity.pipeline_reflect_opaque = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_reflect_opaque_flip) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_opaque_flip, NULL);
        vk_entity.pipeline_reflect_opaque_flip = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_reflect_gpu_md2) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_gpu_md2, NULL);
        vk_entity.pipeline_reflect_gpu_md2 = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_reflect_gpu_md2_flip) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_gpu_md2_flip, NULL);
        vk_entity.pipeline_reflect_gpu_md2_flip = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_reflect_gpu_bmodel) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_gpu_bmodel, NULL);
        vk_entity.pipeline_reflect_gpu_bmodel = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_reflect_gpu_bmodel_flip) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_reflect_gpu_bmodel_flip, NULL);
        vk_entity.pipeline_reflect_gpu_bmodel_flip = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_planar_shadow) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_planar_shadow, NULL);
        vk_entity.pipeline_planar_shadow = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_outline_xray_shell_occ) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_outline_xray_shell_occ, NULL);
        vk_entity.pipeline_outline_xray_shell_occ = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_outline_xray_shell_vis) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_outline_xray_shell_vis, NULL);
        vk_entity.pipeline_outline_xray_shell_vis = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_outline_xray_mask) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_outline_xray_mask, NULL);
        vk_entity.pipeline_outline_xray_mask = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_outline_los_shell) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_outline_los_shell, NULL);
        vk_entity.pipeline_outline_los_shell = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_outline_los_mask) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_outline_los_mask, NULL);
        vk_entity.pipeline_outline_los_mask = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_alpha) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_alpha, NULL);
        vk_entity.pipeline_alpha = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_alpha_depth_write) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_alpha_depth_write, NULL);
        vk_entity.pipeline_alpha_depth_write = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_cutout) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_cutout, NULL);
        vk_entity.pipeline_cutout = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_additive) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_additive, NULL);
        vk_entity.pipeline_additive = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_mod2x) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_mod2x, NULL);
        vk_entity.pipeline_mod2x = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_celshading) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_celshading,
                          NULL);
        vk_entity.pipeline_celshading = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_flare) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_flare, NULL);
        vk_entity.pipeline_flare = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_occlusion) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_occlusion, NULL);
        vk_entity.pipeline_occlusion = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_alpha) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_depthhack_alpha, NULL);
        vk_entity.pipeline_depthhack_alpha = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_alpha_depth_write) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_depthhack_alpha_depth_write, NULL);
        vk_entity.pipeline_depthhack_alpha_depth_write = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_cutout) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_depthhack_cutout, NULL);
        vk_entity.pipeline_depthhack_cutout = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_additive) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_depthhack_additive, NULL);
        vk_entity.pipeline_depthhack_additive = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_mod2x) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_depthhack_mod2x, NULL);
        vk_entity.pipeline_depthhack_mod2x = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_opaque) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_depthhack_opaque, NULL);
        vk_entity.pipeline_depthhack_opaque = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_opaque_alphatest) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_depthhack_opaque_alphatest, NULL);
        vk_entity.pipeline_depthhack_opaque_alphatest = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_depthhack_opaque_no_depth_write) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_depthhack_opaque_no_depth_write,
                          NULL);
        vk_entity.pipeline_depthhack_opaque_no_depth_write = VK_NULL_HANDLE;
    }
    for (int s = 0; s < VK_SHADOW_FILTER_SPEC_COUNT; ++s) {
        if (vk_entity.pipeline_opaque_spec[s]) {
            vkDestroyPipeline(vk_entity.ctx->device,
                              vk_entity.pipeline_opaque_spec[s], NULL);
            vk_entity.pipeline_opaque_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_entity.pipeline_gpu_bmodel_opaque_spec[s]) {
            vkDestroyPipeline(vk_entity.ctx->device,
                              vk_entity.pipeline_gpu_bmodel_opaque_spec[s],
                              NULL);
            vk_entity.pipeline_gpu_bmodel_opaque_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_entity.pipeline_gpu_md2_opaque_spec[s]) {
            vkDestroyPipeline(vk_entity.ctx->device,
                              vk_entity.pipeline_gpu_md2_opaque_spec[s], NULL);
            vk_entity.pipeline_gpu_md2_opaque_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[s]) {
            vkDestroyPipeline(vk_entity.ctx->device,
                              vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[s],
                              NULL);
            vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[s] = VK_NULL_HANDLE;
        }
#if USE_MD5
        if (vk_entity.pipeline_gpu_md5_opaque_spec[s]) {
            vkDestroyPipeline(vk_entity.ctx->device,
                              vk_entity.pipeline_gpu_md5_opaque_spec[s], NULL);
            vk_entity.pipeline_gpu_md5_opaque_spec[s] = VK_NULL_HANDLE;
        }
        if (vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[s]) {
            vkDestroyPipeline(vk_entity.ctx->device,
                              vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[s],
                              NULL);
            vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[s] = VK_NULL_HANDLE;
        }
#endif
        vk_entity.shadow_spec_attempted[s] = false;
    }
    vk_entity.base_shadow_filter_spec = -1;

    if (vk_entity.pipeline_opaque) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_opaque, NULL);
        vk_entity.pipeline_opaque = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_opaque_alphatest) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_opaque_alphatest, NULL);
        vk_entity.pipeline_opaque_alphatest = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_opaque_no_depth_write) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_opaque_no_depth_write, NULL);
        vk_entity.pipeline_opaque_no_depth_write = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_bloom_extract) {
        vkDestroyPipeline(vk_entity.ctx->device, vk_entity.pipeline_bloom_extract, NULL);
        vk_entity.pipeline_bloom_extract = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_bloom_extract_alpha) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_bloom_extract_alpha, NULL);
        vk_entity.pipeline_bloom_extract_alpha = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_bloom_extract_additive) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_bloom_extract_additive, NULL);
        vk_entity.pipeline_bloom_extract_additive = VK_NULL_HANDLE;
    }
    if (vk_entity.pipeline_bloom_extract_additive_depth_sample) {
        vkDestroyPipeline(vk_entity.ctx->device,
                          vk_entity.pipeline_bloom_extract_additive_depth_sample,
                          NULL);
        vk_entity.pipeline_bloom_extract_additive_depth_sample = VK_NULL_HANDLE;
    }
    vk_entity.stencil_available = false;
    vk_entity.reflect_pipelines_attempted = false;
    vk_entity.swapchain_ready = false;
}

typedef enum {
    VK_ENT_GRP_REQUIRED = 0,
    VK_ENT_GRP_OPTIONAL = 1,
    VK_ENT_GRP_PARTICLE = 2,
    VK_ENT_GRP_BEAM_CORE = 3,
    VK_ENT_GRP_BEAM_BLOOM = 4,
    VK_ENT_GRP_MD2_CORE = 5,
    VK_ENT_GRP_MD2_BLOOM = 6,
    VK_ENT_GRP_BMODEL_CORE = 7,
    VK_ENT_GRP_BMODEL_FAST = 8,
    VK_ENT_GRP_BMODEL_FAST_NOFOG = 9,
    VK_ENT_GRP_BMODEL_TREP = 10,
    VK_ENT_GRP_BMODEL_TREP_NOFOG = 11,
    VK_ENT_GRP_BMODEL_BLOOM = 12,
    VK_ENT_GRP_MD5_CORE = 13,
    VK_ENT_GRP_MD5_BLOOM = 14,
} vk_entity_pipe_group_t;

typedef struct {
    vk_entity_blend_t         blend_mode;
    bool                      depth_hack;
    vk_entity_stencil_t       stencil_mode;
    vk_entity_vertex_layout_t vertex_layout;
    bool                      bloom_extract;
    bool                      bloom_depth_sample;
    int                       shadow_filter_spec;
    vk_entity_pipe_group_t    group;
    const char               *warn_msg;
    VkPipeline               *target;
    VkPipeline                out_main;
    VkPipeline                out_single;
    bool                      ok;
} vk_entity_pipe_job_t;

typedef struct {
    vk_context_t         *ctx;
    vk_entity_pipe_job_t *jobs;
    VkPipelineCache      *worker_caches;
    uint32_t              num_workers;
} vk_entity_pipe_batch_t;

static void VK_Entity_PipelineWorkerFn(void *user, uint32_t begin, uint32_t end,
                                       job_exec_ctx_t *jctx)
{
    vk_entity_pipe_batch_t *b = (vk_entity_pipe_batch_t *)user;
    uint32_t cslot = (jctx && !jctx->is_inline && jctx->worker_index < b->num_workers)
        ? jctx->worker_index : b->num_workers;
    VkPipelineCache cache = b->worker_caches ? b->worker_caches[cslot] : VK_NULL_HANDLE;

    for (uint32_t i = begin; i < end; ++i) {
        vk_entity_pipe_job_t *j = &b->jobs[i];
        if (j->ok && j->out_main) {
            continue;
        }
        j->ok = VK_Entity_CreatePipelineSpecCached(
            b->ctx, cache, j->blend_mode, j->depth_hack, j->stencil_mode,
            j->vertex_layout, j->bloom_extract, j->bloom_depth_sample,
            j->shadow_filter_spec, &j->out_main, &j->out_single, true);
    }
}

static bool VK_Entity_CommitJob(vk_context_t *ctx, vk_entity_pipe_job_t *j)
{
    if (j->ok && j->out_main) {
        if (j->out_single) {
            if (!VK_RegisterScenePipelineVariant(ctx, j->out_main, j->out_single)) {
                vkDestroyPipeline(ctx->device, j->out_single, NULL);
                vkDestroyPipeline(ctx->device, j->out_main, NULL);
                j->out_main = VK_NULL_HANDLE;
                j->out_single = VK_NULL_HANDLE;
                j->ok = false;
                return false;
            }
            j->out_single = VK_NULL_HANDLE;
        }
        *j->target = j->out_main;
        j->out_main = VK_NULL_HANDLE;
        return true;
    }
    if (j->out_single) {
        vkDestroyPipeline(ctx->device, j->out_single, NULL);
        j->out_single = VK_NULL_HANDLE;
    }
    if (j->out_main) {
        vkDestroyPipeline(ctx->device, j->out_main, NULL);
        j->out_main = VK_NULL_HANDLE;
    }
    return false;
}

static void VK_Entity_DiscardJob(vk_context_t *ctx, vk_entity_pipe_job_t *j)
{
    if (j->out_single) {
        vkDestroyPipeline(ctx->device, j->out_single, NULL);
        j->out_single = VK_NULL_HANDLE;
    }
    if (j->out_main) {
        vkDestroyPipeline(ctx->device, j->out_main, NULL);
        j->out_main = VK_NULL_HANDLE;
    }
}

bool VK_Entity_CreateSwapchainResources(vk_context_t *ctx)
{
    if (!vk_entity.initialized || !ctx || !ctx->scene_render_pass) {
        return false;
    }
    VK_Entity_DestroySwapchainResources(ctx);

    const uint64_t t_pipe = R_LoadPerf_BeginStage();
    VK_Entity_RefreshA2cSetting();
    const bool use_parallel = VK_ParallelPipelinesAllowed(ctx, vk_r_parallel_pipelines);
    const int init_spec = VK_Shadow_ConfiguredFilterSpec();
    vk_entity.base_shadow_filter_spec = init_spec;

    if (use_parallel) {
        vk_entity_pipe_job_t jobs[104];
        memset(jobs, 0, sizeof(jobs));
        uint32_t n = 0;

#define ADD_JOB(bm, dh, sm, vl, be, bds, grp, msg, tgt) \
        jobs[n++] = (vk_entity_pipe_job_t){ \
            .blend_mode = (bm), .depth_hack = (dh), .stencil_mode = (sm), \
            .vertex_layout = (vl), .bloom_extract = (be), .bloom_depth_sample = (bds), \
            .shadow_filter_spec = ((sm) != VK_ENTITY_STENCIL_NONE && \
                                   (sm) != VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH) \
                                  ? 0 : init_spec, \
            .group = (grp), .warn_msg = (msg), .target = (tgt) \
        }

        const bool has_bloom = ctx->bloom_extract_render_pass != VK_NULL_HANDLE;
        const bool has_rim_bloom = ctx->bloom_rim_extract_render_pass != VK_NULL_HANDLE &&
                                   ctx->frames[0].bloom_depth_descriptor_set != VK_NULL_HANDLE;
        const bool want_md2 = vk_md2_gpu_lerp && vk_md2_gpu_lerp->integer;
#if USE_MD5
        const bool want_md5 = vk_md5_gpu_skinning && vk_md5_gpu_skinning->integer &&
                              VK_Entity_VfsHasMd5Meshes();
        if (want_md5) {
            vk_entity.md5_pipelines_attempted = true;
        }
#endif
        vk_entity.stencil_available =
            ctx->swapchain.depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
            ctx->swapchain.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT;

        /* Required dynamic entity pipelines */
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_opaque);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_ALPHATEST, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_opaque_alphatest);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_NO_DEPTH_WRITE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_opaque_no_depth_write);
        ADD_JOB(VK_ENTITY_BLEND_CUTOUT, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_cutout);
        ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_alpha);
        ADD_JOB(VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_alpha_depth_write);
        ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_additive);
        ADD_JOB(VK_ENTITY_BLEND_MOD2X, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_mod2x);
        ADD_JOB(VK_ENTITY_BLEND_FLARE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_flare);
        ADD_JOB(VK_ENTITY_BLEND_OCCLUSION, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_occlusion);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_opaque);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_ALPHATEST, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_opaque_alphatest);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_NO_DEPTH_WRITE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_opaque_no_depth_write);
        ADD_JOB(VK_ENTITY_BLEND_CUTOUT, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_cutout);
        ADD_JOB(VK_ENTITY_BLEND_ALPHA, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_alpha);
        ADD_JOB(VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_alpha_depth_write);
        ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_additive);
        ADD_JOB(VK_ENTITY_BLEND_MOD2X, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_depthhack_mod2x);

        /* Optional dynamic pipelines */
        if (has_bloom) {
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, false, VK_ENT_GRP_OPTIONAL, "Vulkan entity: dynamic bloom extraction unavailable.\n", &vk_entity.pipeline_bloom_extract);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, false, VK_ENT_GRP_OPTIONAL, "Vulkan entity: dynamic shell bloom extraction unavailable.\n", &vk_entity.pipeline_bloom_extract_alpha);
            ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, false, VK_ENT_GRP_OPTIONAL, "Vulkan entity: dynamic rim bloom extraction unavailable.\n", &vk_entity.pipeline_bloom_extract_additive);
        }
        if (has_rim_bloom) {
            ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, true, VK_ENT_GRP_OPTIONAL, "Vulkan entity: sampled-depth rim bloom extraction unavailable.\n", &vk_entity.pipeline_bloom_extract_additive_depth_sample);
        }
        if (ctx->celshading_supported) {
            ADD_JOB(VK_ENTITY_BLEND_CELSHADING, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_OPTIONAL, "Vulkan entity: cel-shading pipeline unavailable.\n", &vk_entity.pipeline_celshading);
        }

        /* GPU particle */
        ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE, false, false, VK_ENT_GRP_PARTICLE, NULL, &vk_entity.pipeline_gpu_particle_alpha);
        ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE, false, false, VK_ENT_GRP_PARTICLE, NULL, &vk_entity.pipeline_gpu_particle_additive);

        /* GPU beam */
        ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM, false, false, VK_ENT_GRP_BEAM_CORE, NULL, &vk_entity.pipeline_gpu_beam_alpha);
        ADD_JOB(VK_ENTITY_BLEND_ALPHA, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM, false, false, VK_ENT_GRP_BEAM_CORE, NULL, &vk_entity.pipeline_gpu_beam_depthhack_alpha);
        if (has_bloom) {
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM, true, false, VK_ENT_GRP_BEAM_BLOOM, "Vulkan entity: GPU beam bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_beam_bloom_extract_alpha);
        }

        /* GPU MD2 */
        if (want_md2) {
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_opaque);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_alpha);
            ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_additive);
            if (ctx->celshading_supported) {
                ADD_JOB(VK_ENTITY_BLEND_CELSHADING, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_celshading);
            }
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_depthhack_opaque);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_depthhack_alpha);
            ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_CORE, NULL, &vk_entity.pipeline_gpu_md2_depthhack_additive);
            if (has_bloom) {
                ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, false, VK_ENT_GRP_MD2_BLOOM, "Vulkan entity: GPU MD2 bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md2_bloom_extract);
                ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, false, VK_ENT_GRP_MD2_BLOOM, "Vulkan entity: GPU MD2 shell bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md2_bloom_extract_alpha);
                ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, false, VK_ENT_GRP_MD2_BLOOM, "Vulkan entity: GPU MD2 rim bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md2_bloom_extract_additive);
            }
            if (has_rim_bloom) {
                ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, true, VK_ENT_GRP_MD2_BLOOM, "Vulkan entity: GPU MD2 sampled-depth rim bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md2_bloom_extract_additive_depth_sample);
            }
            if (vk_entity.stencil_available) {
                ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_PLANAR_SHADOW, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, VK_ENT_GRP_MD2_BLOOM, NULL, &vk_entity.pipeline_gpu_md2_planar_shadow);
            }
        }

        /* GPU bmodel */
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_CORE, NULL, &vk_entity.pipeline_gpu_bmodel_opaque);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_ALPHATEST, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_CORE, NULL, &vk_entity.pipeline_gpu_bmodel_alphatest);
        ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_CORE, NULL, &vk_entity.pipeline_gpu_bmodel_alpha);
        ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_CORE, NULL, &vk_entity.pipeline_gpu_bmodel_additive);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_FAST, "Vulkan entity: GPU inline-BSP fast-light pipeline unavailable; using the general opaque pipeline\n", &vk_entity.pipeline_gpu_bmodel_fast_lit_opaque);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT_NO_FOG, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_FAST_NOFOG, "Vulkan entity: GPU inline-BSP no-fog fast-light pipeline unavailable; using the fog-aware static pipeline\n", &vk_entity.pipeline_gpu_bmodel_fast_lit_no_fog_opaque);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_TREP, "Vulkan entity: GPU inline-BSP texture-replace pipeline unavailable; using the general opaque pipeline\n", &vk_entity.pipeline_gpu_bmodel_texture_replace_opaque);
        ADD_JOB(VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, VK_ENT_GRP_BMODEL_TREP_NOFOG, "Vulkan entity: GPU inline-BSP no-fog texture-replace pipeline unavailable; using the fog-aware static pipeline\n", &vk_entity.pipeline_gpu_bmodel_texture_replace_no_fog_opaque);
        if (has_bloom) {
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, true, false, VK_ENT_GRP_BMODEL_BLOOM, "Vulkan entity: GPU inline-BSP bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_bmodel_bloom_extract);
        }

#if USE_MD5
        if (want_md5) {
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_opaque);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_alpha);
            ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_additive);
            if (ctx->celshading_supported) {
                ADD_JOB(VK_ENTITY_BLEND_CELSHADING, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_celshading);
            }
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_depthhack_opaque);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_depthhack_alpha);
            ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, true, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_CORE, NULL, &vk_entity.pipeline_gpu_md5_depthhack_additive);
            if (has_bloom) {
                ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false, VK_ENT_GRP_MD5_BLOOM, "Vulkan entity: GPU MD5 bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md5_bloom_extract);
                ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false, VK_ENT_GRP_MD5_BLOOM, "Vulkan entity: GPU MD5 shell bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md5_bloom_extract_alpha);
                ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false, VK_ENT_GRP_MD5_BLOOM, "Vulkan entity: GPU MD5 rim bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md5_bloom_extract_additive);
            }
            if (has_rim_bloom) {
                ADD_JOB(VK_ENTITY_BLEND_ADDITIVE, false, VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, true, VK_ENT_GRP_MD5_BLOOM, "Vulkan entity: GPU MD5 sampled-depth rim bloom extraction unavailable.\n", &vk_entity.pipeline_gpu_md5_bloom_extract_additive_depth_sample);
            }
            if (vk_entity.stencil_available) {
                ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_PLANAR_SHADOW, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, VK_ENT_GRP_MD5_BLOOM, NULL, &vk_entity.pipeline_gpu_md5_planar_shadow);
            }
        }
#endif

        if (vk_entity.stencil_available) {
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_OUTLINE_LOS_MASK, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_outline_los_mask);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_OUTLINE_LOS_SHELL, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_outline_los_shell);
            ADD_JOB(VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_OUTLINE_XRAY_MASK, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_outline_xray_mask);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_VIS, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_outline_xray_shell_vis);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_OCC, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_outline_xray_shell_occ);
            ADD_JOB(VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_PLANAR_SHADOW, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, VK_ENT_GRP_REQUIRED, NULL, &vk_entity.pipeline_planar_shadow);
        } else {
            Com_WPrintf("Vulkan: stencil-capable depth format unavailable; alias-model outlines disabled\n");
        }
#undef ADD_JOB

        /* On a cold cache, pre-compile one opaque and one discard-enabled entity
         * pipeline into ctx->pipeline_cache before cloning per-worker caches so
         * worker threads inherit the compiled fragment shader binaries instead of
         * compiling vk_entity.frag redundantly across every thread. */
        if (!ctx->pipeline_cache_seed && ctx->pipeline_cache && n >= 2u) {
            for (uint32_t si = 0u; si < 2u; ++si) {
                vk_entity_pipe_job_t *sj = &jobs[si];
                sj->ok = VK_Entity_CreatePipelineSpecCached(
                    ctx, ctx->pipeline_cache, sj->blend_mode, sj->depth_hack,
                    sj->stencil_mode, sj->vertex_layout, sj->bloom_extract,
                    sj->bloom_depth_sample, sj->shadow_filter_spec,
                    &sj->out_main, &sj->out_single, true);
            }
        }

        const uint32_t num_workers = min(Jobs_GetWorkerCount(), (uint32_t)JOBS_MAX_WORKERS);
        const uint32_t cache_count = num_workers + 1u;
        VkPipelineCache caches[JOBS_MAX_WORKERS + 1u];
        (void)VK_CreateWorkerPipelineCaches(ctx, caches, cache_count);

        vk_entity_pipe_batch_t batch = {
            .ctx = ctx,
            .jobs = jobs,
            .worker_caches = caches,
            .num_workers = num_workers,
        };
        Jobs_ParallelFor("vk_entity_pipelines", n, 2u, JOB_PRIORITY_HIGH,
                         VK_Entity_PipelineWorkerFn, &batch, NULL);
        R_LoadPerf_RecordParallelJob();

        VK_MergeAndDestroyWorkerPipelineCaches(ctx, caches, cache_count);

        bool required_ok = true;
        bool particle_ok = true, beam_ok = true, md2_ok = want_md2, bmodel_ok = true;
#if USE_MD5
        bool md5_ok = want_md5;
#endif
        for (uint32_t i = 0; i < n; ++i) {
            vk_entity_pipe_job_t *j = &jobs[i];
            if (j->group == VK_ENT_GRP_REQUIRED && (!j->ok || !j->out_main)) required_ok = false;
            else if (j->group == VK_ENT_GRP_PARTICLE && (!j->ok || !j->out_main)) particle_ok = false;
            else if (j->group == VK_ENT_GRP_BEAM_CORE && (!j->ok || !j->out_main)) beam_ok = false;
            else if (j->group == VK_ENT_GRP_MD2_CORE && (!j->ok || !j->out_main)) md2_ok = false;
            else if (j->group == VK_ENT_GRP_BMODEL_CORE && (!j->ok || !j->out_main)) bmodel_ok = false;
#if USE_MD5
            else if (j->group == VK_ENT_GRP_MD5_CORE && (!j->ok || !j->out_main)) md5_ok = false;
#endif
        }

        if (!required_ok) {
            for (uint32_t i = 0; i < n; ++i) VK_Entity_DiscardJob(ctx, &jobs[i]);
            VK_Entity_DestroySwapchainResources(ctx);
            R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
            return false;
        }

        bool bmodel_fast_ok = false;
        bool bmodel_trep_ok = false;
        for (uint32_t i = 0; i < n; ++i) {
            vk_entity_pipe_job_t *j = &jobs[i];
            switch (j->group) {
            case VK_ENT_GRP_REQUIRED:
                if (!VK_Entity_CommitJob(ctx, j)) {
                    for (uint32_t k = i + 1u; k < n; ++k) VK_Entity_DiscardJob(ctx, &jobs[k]);
                    VK_Entity_DestroySwapchainResources(ctx);
                    R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
                    return false;
                }
                break;
            case VK_ENT_GRP_OPTIONAL:
                if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                break;
            case VK_ENT_GRP_PARTICLE:
                if (particle_ok) {
                    if (!VK_Entity_CommitJob(ctx, j)) particle_ok = false;
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BEAM_CORE:
                if (beam_ok) {
                    if (!VK_Entity_CommitJob(ctx, j)) beam_ok = false;
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BEAM_BLOOM:
                if (beam_ok) {
                    if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_MD2_CORE:
                if (md2_ok) {
                    if (!VK_Entity_CommitJob(ctx, j)) md2_ok = false;
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_MD2_BLOOM:
                if (md2_ok) {
                    if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BMODEL_CORE:
                if (bmodel_ok) {
                    if (!VK_Entity_CommitJob(ctx, j)) bmodel_ok = false;
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BMODEL_FAST:
                if (bmodel_ok) {
                    bmodel_fast_ok = VK_Entity_CommitJob(ctx, j);
                    if (!bmodel_fast_ok && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BMODEL_FAST_NOFOG:
                if (bmodel_ok && bmodel_fast_ok) {
                    if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BMODEL_TREP:
                if (bmodel_ok) {
                    bmodel_trep_ok = VK_Entity_CommitJob(ctx, j);
                    if (!bmodel_trep_ok && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BMODEL_TREP_NOFOG:
                if (bmodel_ok && bmodel_trep_ok) {
                    if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_BMODEL_BLOOM:
                if (bmodel_ok) {
                    if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
#if USE_MD5
            case VK_ENT_GRP_MD5_CORE:
                if (md5_ok) {
                    if (!VK_Entity_CommitJob(ctx, j)) md5_ok = false;
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
            case VK_ENT_GRP_MD5_BLOOM:
                if (md5_ok) {
                    if (!VK_Entity_CommitJob(ctx, j) && j->warn_msg) Com_WPrintf("%s", j->warn_msg);
                } else {
                    VK_Entity_DiscardJob(ctx, j);
                }
                break;
#else
            default:
                VK_Entity_DiscardJob(ctx, j);
                break;
#endif
            }
        }

        if (particle_ok) {
            vk_entity.gpu_particle_available = true;
        } else {
            Com_WPrintf("Vulkan entity: GPU particle pipelines unavailable; using CPU expansion\n");
            VK_Entity_DestroyGpuParticlePipelines();
        }
        if (beam_ok) {
            vk_entity.gpu_beam_available = true;
        } else {
            Com_WPrintf("Vulkan entity: GPU beam pipelines unavailable; using CPU expansion\n");
            VK_Entity_DestroyGpuBeamPipelines();
        }
        if (want_md2) {
            if (md2_ok) {
                vk_entity.gpu_md2_available = true;
            } else {
                Com_WPrintf("Vulkan entity: GPU MD2 pipelines unavailable; using CPU interpolation\n");
                VK_Entity_DestroyGpuMd2Pipelines();
            }
        }
        if (bmodel_ok) {
            vk_entity.gpu_bmodel_available = true;
        } else {
            Com_WPrintf("Vulkan entity: GPU inline-BSP pipelines unavailable; using CPU expansion\n");
            VK_Entity_DestroyGpuBmodelPipelines();
        }
#if USE_MD5
        if (want_md5) {
            if (md5_ok) {
                vk_entity.gpu_md5_available = true;
            } else {
                Com_WPrintf("Vulkan entity: GPU MD5 pipelines unavailable; using CPU skinning\n");
                VK_Entity_DestroyGpuMd5Pipelines();
            }
        }
#endif
        R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
        vk_entity.swapchain_ready = true;
        return true;
    }

    const bool cpu_driver = (ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU);

    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_opaque) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE_ALPHATEST, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_opaque_alphatest) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE_NO_DEPTH_WRITE,
                                  false, VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_opaque_no_depth_write)) {
        return false;
    }
    if (!cpu_driver && ctx->bloom_extract_render_pass &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, false,
                                    &vk_entity.pipeline_bloom_extract)) {
        Com_WPrintf("Vulkan entity: dynamic bloom extraction unavailable.\n");
    }
    if (!cpu_driver && ctx->bloom_extract_render_pass &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, false,
                                    &vk_entity.pipeline_bloom_extract_alpha)) {
        Com_WPrintf("Vulkan entity: dynamic shell bloom extraction unavailable.\n");
    }
    if (!cpu_driver && ctx->bloom_extract_render_pass &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                    VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
                                    VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, false,
                                    &vk_entity.pipeline_bloom_extract_additive)) {
        Com_WPrintf("Vulkan entity: dynamic rim bloom extraction unavailable.\n");
    }
    if (!cpu_driver && ctx->bloom_rim_extract_render_pass &&
        ctx->frames[0].bloom_depth_descriptor_set &&
        !VK_Entity_CreatePipelineEx(
            ctx, VK_ENTITY_BLEND_ADDITIVE, false,
            VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
            VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, true, true,
            &vk_entity.pipeline_bloom_extract_additive_depth_sample)) {
        Com_WPrintf("Vulkan entity: sampled-depth rim bloom extraction unavailable.\n");
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_CUTOUT, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_cutout) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_alpha) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_alpha_depth_write)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_additive) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_MOD2X, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_mod2x)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }
    if (!cpu_driver && ctx->celshading_supported &&
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_CELSHADING, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_celshading)) {
        // Normal model rendering stays usable when an optional line-mode
        // pipeline is rejected. The cvar then remains a harmless no-op.
        Com_WPrintf("Vulkan entity: cel-shading pipeline unavailable.\n");
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_FLARE, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_flare)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OCCLUSION, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_occlusion)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_opaque) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE_ALPHATEST, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_opaque_alphatest) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE_NO_DEPTH_WRITE,
                                  true, VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_opaque_no_depth_write)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_CUTOUT, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_cutout) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_alpha) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA_DEPTH_WRITE, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_alpha_depth_write)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }
    if (!VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_additive) ||
        !VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_MOD2X, true,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                  &vk_entity.pipeline_depthhack_mod2x)) {
        VK_Entity_DestroySwapchainResources(ctx);
        return false;
    }

    // On CPU software Vulkan drivers (e.g. Mesa lavapipe), skip compiling
    // dozens of optional GPU-accelerated specialization, bloom-extract, and
    // stencil-outline pipelines during swapchain init; CPU expansion and
    // skinning paths handle particles, beams, MD2, inline BSP, and MD5 cleanly.
    if (cpu_driver) {
        vk_entity.stencil_available = false;
        R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
        vk_entity.swapchain_ready = true;
        return true;
    }

    {
        const bool gpu_pipelines_ok =
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE,
                                     &vk_entity.pipeline_gpu_particle_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_PARTICLE,
                                     &vk_entity.pipeline_gpu_particle_additive);
        if (gpu_pipelines_ok) {
            vk_entity.gpu_particle_available = true;
        } else {
            Com_WPrintf("Vulkan entity: GPU particle pipelines unavailable; "
                        "using CPU expansion\n");
            VK_Entity_DestroyGpuParticlePipelines();
        }
    }

    {
        const bool gpu_pipelines_ok =
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM,
                                     &vk_entity.pipeline_gpu_beam_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM,
                                     &vk_entity.pipeline_gpu_beam_depthhack_alpha);
        if (gpu_pipelines_ok) {
            vk_entity.gpu_beam_available = true;
            if (ctx->bloom_extract_render_pass &&
                !VK_Entity_CreatePipelineEx(
                    ctx, VK_ENTITY_BLEND_ALPHA, false, VK_ENTITY_STENCIL_NONE,
                    VK_ENTITY_VERTEX_LAYOUT_GPU_BEAM, true, false,
                    &vk_entity.pipeline_gpu_beam_bloom_extract_alpha)) {
                Com_WPrintf("Vulkan entity: GPU beam bloom extraction unavailable.\n");
            }
        } else {
            Com_WPrintf("Vulkan entity: GPU beam pipelines unavailable; "
                        "using CPU expansion\n");
            VK_Entity_DestroyGpuBeamPipelines();
        }
    }

    if (vk_md2_gpu_lerp && vk_md2_gpu_lerp->integer) {
        const bool gpu_pipelines_ok =
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                     &vk_entity.pipeline_gpu_md2_opaque) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                     &vk_entity.pipeline_gpu_md2_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                     &vk_entity.pipeline_gpu_md2_additive) &&
            (!ctx->celshading_supported ||
             VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_CELSHADING, false,
                                      VK_ENTITY_STENCIL_NONE,
                                      VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                      &vk_entity.pipeline_gpu_md2_celshading)) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                     &vk_entity.pipeline_gpu_md2_depthhack_opaque) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                     &vk_entity.pipeline_gpu_md2_depthhack_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                     &vk_entity.pipeline_gpu_md2_depthhack_additive);
        if (gpu_pipelines_ok) {
            vk_entity.gpu_md2_available = true;
        } else {
            Com_WPrintf("Vulkan entity: GPU MD2 pipelines unavailable; "
                        "using CPU interpolation\n");
            VK_Entity_DestroyGpuMd2Pipelines();
        }
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_md2_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, false,
                                    &vk_entity.pipeline_gpu_md2_bloom_extract)) {
        Com_WPrintf("Vulkan entity: GPU MD2 bloom extraction unavailable.\n");
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_md2_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, false,
                                    &vk_entity.pipeline_gpu_md2_bloom_extract_alpha)) {
        Com_WPrintf("Vulkan entity: GPU MD2 shell bloom extraction unavailable.\n");
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_md2_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                    VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, false,
                                    &vk_entity.pipeline_gpu_md2_bloom_extract_additive)) {
        Com_WPrintf("Vulkan entity: GPU MD2 rim bloom extraction unavailable.\n");
    }
    if (ctx->bloom_rim_extract_render_pass && vk_entity.gpu_md2_available &&
        ctx->frames[0].bloom_depth_descriptor_set &&
        !VK_Entity_CreatePipelineEx(
            ctx, VK_ENTITY_BLEND_ADDITIVE, false,
            VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, true, true,
            &vk_entity.pipeline_gpu_md2_bloom_extract_additive_depth_sample)) {
        Com_WPrintf("Vulkan entity: GPU MD2 sampled-depth rim bloom extraction unavailable.\n");
    }

    {
        const bool gpu_pipelines_ok =
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                                     &vk_entity.pipeline_gpu_bmodel_opaque) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE_ALPHATEST, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                                     &vk_entity.pipeline_gpu_bmodel_alphatest) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                                     &vk_entity.pipeline_gpu_bmodel_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                                     &vk_entity.pipeline_gpu_bmodel_additive);
        if (gpu_pipelines_ok) {
            vk_entity.gpu_bmodel_available = true;
            if (!VK_Entity_CreatePipeline(
                    ctx, VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT, false,
                    VK_ENTITY_STENCIL_NONE, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                    &vk_entity.pipeline_gpu_bmodel_fast_lit_opaque)) {
                // The general opaque pipeline remains a complete native
                // fallback when this optional specialization cannot compile.
                Com_WPrintf("Vulkan entity: GPU inline-BSP fast-light pipeline "
                            "unavailable; using the general opaque pipeline\n");
            } else if (!VK_Entity_CreatePipeline(
                           ctx, VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_FAST_LIT_NO_FOG,
                           false, VK_ENTITY_STENCIL_NONE,
                           VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                           &vk_entity.pipeline_gpu_bmodel_fast_lit_no_fog_opaque)) {
                // Retain the fog-aware native fast pipeline if an optional
                // no-fog fragment module is rejected by the driver.
                Com_WPrintf("Vulkan entity: GPU inline-BSP no-fog fast-light pipeline "
                            "unavailable; using the fog-aware static pipeline\n");
            }
            if (!VK_Entity_CreatePipeline(
                    ctx, VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE,
                    false, VK_ENTITY_STENCIL_NONE,
                    VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                    &vk_entity.pipeline_gpu_bmodel_texture_replace_opaque)) {
                Com_WPrintf("Vulkan entity: GPU inline-BSP texture-replace pipeline "
                            "unavailable; using the general opaque pipeline\n");
            } else if (!VK_Entity_CreatePipeline(
                           ctx,
                           VK_ENTITY_BLEND_OPAQUE_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG,
                           false, VK_ENTITY_STENCIL_NONE,
                           VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                           &vk_entity.pipeline_gpu_bmodel_texture_replace_no_fog_opaque)) {
                Com_WPrintf("Vulkan entity: GPU inline-BSP no-fog texture-replace "
                            "pipeline unavailable; using the fog-aware static pipeline\n");
            }
        } else {
            Com_WPrintf("Vulkan entity: GPU inline-BSP pipelines unavailable; "
                        "using CPU expansion\n");
            VK_Entity_DestroyGpuBmodelPipelines();
        }
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_bmodel_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, true, false,
                                    &vk_entity.pipeline_gpu_bmodel_bloom_extract)) {
        Com_WPrintf("Vulkan entity: GPU inline-BSP bloom extraction unavailable.\n");
    }

#if USE_MD5
    if (vk_md5_gpu_skinning && vk_md5_gpu_skinning->integer &&
        VK_Entity_VfsHasMd5Meshes()) {
        vk_entity.md5_pipelines_attempted = true;
        const bool gpu_pipelines_ok =
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                     &vk_entity.pipeline_gpu_md5_opaque) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                     &vk_entity.pipeline_gpu_md5_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                     &vk_entity.pipeline_gpu_md5_additive) &&
            (!ctx->celshading_supported ||
             VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_CELSHADING, false,
                                      VK_ENTITY_STENCIL_NONE,
                                      VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                      &vk_entity.pipeline_gpu_md5_celshading)) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                     &vk_entity.pipeline_gpu_md5_depthhack_opaque) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                     &vk_entity.pipeline_gpu_md5_depthhack_alpha) &&
            VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, true,
                                     VK_ENTITY_STENCIL_NONE,
                                     VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                     &vk_entity.pipeline_gpu_md5_depthhack_additive);
        if (gpu_pipelines_ok) {
            vk_entity.gpu_md5_available = true;
        } else {
            Com_WPrintf("Vulkan entity: GPU MD5 pipelines unavailable; "
                        "using CPU skinning\n");
            VK_Entity_DestroyGpuMd5Pipelines();
        }
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_md5_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false,
                                    &vk_entity.pipeline_gpu_md5_bloom_extract)) {
        Com_WPrintf("Vulkan entity: GPU MD5 bloom extraction unavailable.\n");
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_md5_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                    VK_ENTITY_STENCIL_NONE,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false,
                                    &vk_entity.pipeline_gpu_md5_bloom_extract_alpha)) {
        Com_WPrintf("Vulkan entity: GPU MD5 shell bloom extraction unavailable.\n");
    }
    if (ctx->bloom_extract_render_pass && vk_entity.gpu_md5_available &&
        !VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                    VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
                                    VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false,
                                    &vk_entity.pipeline_gpu_md5_bloom_extract_additive)) {
        Com_WPrintf("Vulkan entity: GPU MD5 rim bloom extraction unavailable.\n");
    }
    if (ctx->bloom_rim_extract_render_pass && vk_entity.gpu_md5_available &&
        ctx->frames[0].bloom_depth_descriptor_set &&
        !VK_Entity_CreatePipelineEx(
            ctx, VK_ENTITY_BLEND_ADDITIVE, false,
            VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, true,
            &vk_entity.pipeline_gpu_md5_bloom_extract_additive_depth_sample)) {
        Com_WPrintf("Vulkan entity: GPU MD5 sampled-depth rim bloom extraction unavailable.\n");
    }
#endif

    vk_entity.stencil_available =
        ctx->swapchain.depth_format == VK_FORMAT_D24_UNORM_S8_UINT ||
        ctx->swapchain.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (vk_entity.stencil_available) {
        if (!VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_OPAQUE, false,
                VK_ENTITY_STENCIL_OUTLINE_LOS_MASK,
                VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                &vk_entity.pipeline_outline_los_mask) ||
            !VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_ALPHA, false,
                VK_ENTITY_STENCIL_OUTLINE_LOS_SHELL,
                VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                &vk_entity.pipeline_outline_los_shell) ||
            !VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_OPAQUE, false,
                VK_ENTITY_STENCIL_OUTLINE_XRAY_MASK,
                VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                &vk_entity.pipeline_outline_xray_mask) ||
            !VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_ALPHA, false,
                VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_VIS,
                VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                &vk_entity.pipeline_outline_xray_shell_vis) ||
            !VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_ALPHA, false,
                VK_ENTITY_STENCIL_OUTLINE_XRAY_SHELL_OCC,
                VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                &vk_entity.pipeline_outline_xray_shell_occ) ||
            !VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_ALPHA, false,
                VK_ENTITY_STENCIL_PLANAR_SHADOW,
                VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                &vk_entity.pipeline_planar_shadow)) {
            VK_Entity_DestroySwapchainResources(ctx);
            return false;
        }
        if (vk_entity.gpu_md2_available) {
            (void)VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_ALPHA, false,
                VK_ENTITY_STENCIL_PLANAR_SHADOW,
                VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                &vk_entity.pipeline_gpu_md2_planar_shadow);
        }
#if USE_MD5
        if (vk_entity.gpu_md5_available) {
            (void)VK_Entity_CreatePipeline(
                ctx, VK_ENTITY_BLEND_ALPHA, false,
                VK_ENTITY_STENCIL_PLANAR_SHADOW,
                VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                &vk_entity.pipeline_gpu_md5_planar_shadow);
        }
#endif
    } else {
        Com_WPrintf("Vulkan: stencil-capable depth format unavailable; "
                    "alias-model outlines disabled\n");
    }
    R_LoadPerf_EndStage(LOAD_STAGE_PIPELINE_WARM, t_pipe);
    vk_entity.swapchain_ready = true;
    return true;
}

void VK_Entity_EnsureShadowSpecPipelines(int filter_spec)
{
    if (!vk_entity.initialized || !vk_entity.swapchain_ready || !vk_entity.ctx ||
        vk_entity.ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        filter_spec < 0 || filter_spec >= VK_SHADOW_FILTER_SPEC_COUNT ||
        vk_entity.shadow_spec_attempted[filter_spec]) {
        return;
    }

    vk_entity.shadow_spec_attempted[filter_spec] = true;
    /* Base opaque entity pipelines already compiled for this filter_spec at swapchain setup. */
    if (filter_spec == vk_entity.base_shadow_filter_spec) {
        return;
    }
    vk_context_t *ctx = vk_entity.ctx;
    VK_Entity_RefreshA2cSetting();

    const bool use_parallel = VK_ParallelPipelinesAllowed(ctx, vk_r_parallel_pipelines);
    if (use_parallel) {
        vk_entity_pipe_job_t jobs[8];
        memset(jobs, 0, sizeof(jobs));
        uint32_t n = 0;

#define ADD_SPEC_JOB(dh, vl, tgt) \
        jobs[n++] = (vk_entity_pipe_job_t){ \
            .blend_mode = VK_ENTITY_BLEND_OPAQUE, .depth_hack = (dh), \
            .stencil_mode = VK_ENTITY_STENCIL_NONE, .vertex_layout = (vl), \
            .bloom_extract = false, .bloom_depth_sample = false, \
            .shadow_filter_spec = filter_spec, \
            .group = VK_ENT_GRP_OPTIONAL, .target = (tgt) \
        }

        ADD_SPEC_JOB(false, VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, &vk_entity.pipeline_opaque_spec[filter_spec]);
        if (vk_entity.gpu_bmodel_available) {
            ADD_SPEC_JOB(false, VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, &vk_entity.pipeline_gpu_bmodel_opaque_spec[filter_spec]);
        }
        if (vk_entity.gpu_md2_available) {
            ADD_SPEC_JOB(false, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, &vk_entity.pipeline_gpu_md2_opaque_spec[filter_spec]);
            ADD_SPEC_JOB(true, VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, &vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[filter_spec]);
        }
#if USE_MD5
        if (vk_entity.gpu_md5_available) {
            ADD_SPEC_JOB(false, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, &vk_entity.pipeline_gpu_md5_opaque_spec[filter_spec]);
            ADD_SPEC_JOB(true, VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, &vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[filter_spec]);
        }
#endif
#undef ADD_SPEC_JOB

        /* Pre-warm one opaque specialized pipeline into ctx->pipeline_cache so
         * worker caches inherit the compiled fragment binary for the new filter. */
        if (ctx->pipeline_cache && n >= 1u) {
            vk_entity_pipe_job_t *sj = &jobs[0];
            sj->ok = VK_Entity_CreatePipelineSpecCached(
                ctx, ctx->pipeline_cache, sj->blend_mode, sj->depth_hack,
                sj->stencil_mode, sj->vertex_layout, sj->bloom_extract,
                sj->bloom_depth_sample, sj->shadow_filter_spec,
                &sj->out_main, &sj->out_single, true);
        }

        const uint32_t num_workers = min(Jobs_GetWorkerCount(), (uint32_t)JOBS_MAX_WORKERS);
        const uint32_t cache_count = num_workers + 1u;
        VkPipelineCache caches[JOBS_MAX_WORKERS + 1u];
        (void)VK_CreateWorkerPipelineCaches(ctx, caches, cache_count);
        vk_entity_pipe_batch_t batch = {
            .ctx = ctx,
            .jobs = jobs,
            .worker_caches = caches,
            .num_workers = num_workers,
        };
        Jobs_ParallelFor("vk_entity_shadow_spec_pipelines", n, 1u, JOB_PRIORITY_HIGH,
                         VK_Entity_PipelineWorkerFn, &batch, NULL);
        VK_MergeAndDestroyWorkerPipelineCaches(ctx, caches, cache_count);
        for (uint32_t i = 0; i < n; ++i) {
            (void)VK_Entity_CommitJob(ctx, &jobs[i]);
        }
        return;
    }

    VK_Entity_CreatePipelineSpec(
        ctx, VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE,
        VK_ENTITY_VERTEX_LAYOUT_DYNAMIC, false, false, filter_spec,
        &vk_entity.pipeline_opaque_spec[filter_spec]);
    if (vk_entity.gpu_bmodel_available) {
        VK_Entity_CreatePipelineSpec(
            ctx, VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE,
            VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL, false, false, filter_spec,
            &vk_entity.pipeline_gpu_bmodel_opaque_spec[filter_spec]);
    }
    if (vk_entity.gpu_md2_available) {
        VK_Entity_CreatePipelineSpec(
            ctx, VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, filter_spec,
            &vk_entity.pipeline_gpu_md2_opaque_spec[filter_spec]);
        VK_Entity_CreatePipelineSpec(
            ctx, VK_ENTITY_BLEND_OPAQUE, true, VK_ENTITY_STENCIL_NONE,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD2, false, false, filter_spec,
            &vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[filter_spec]);
    }
#if USE_MD5
    if (vk_entity.gpu_md5_available) {
        VK_Entity_CreatePipelineSpec(
            ctx, VK_ENTITY_BLEND_OPAQUE, false, VK_ENTITY_STENCIL_NONE,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, filter_spec,
            &vk_entity.pipeline_gpu_md5_opaque_spec[filter_spec]);
        VK_Entity_CreatePipelineSpec(
            ctx, VK_ENTITY_BLEND_OPAQUE, true, VK_ENTITY_STENCIL_NONE,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, false, false, filter_spec,
            &vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[filter_spec]);
    }
#endif
}

static void VK_Entity_ShutdownInternal(vk_context_t *ctx)
{
    if (vk_r_particles_style &&
        vk_r_particles_style->changed == VK_Entity_ParticleShapeChanged) {
        vk_r_particles_style->changed = NULL;
    }
    if (vk_particle_shape &&
        vk_particle_shape->changed == VK_Entity_ParticleShapeChanged) {
        vk_particle_shape->changed = NULL;
    }
    if (!ctx) {
        ctx = vk_entity.ctx;
    }
    if (ctx && ctx->device) {
        vkDeviceWaitIdle(ctx->device);
    }

    (void)VK_Entity_FlushUploadBatch();
    VK_Entity_DestroyBuffer(&vk_entity.upload_batch_staging,
                            &vk_entity.upload_batch_memory,
                            &vk_entity.upload_batch_mapped);
    vk_entity.upload_batch_size = 0;
    vk_entity.upload_batch_used = 0;
    if (ctx && ctx->device && vk_entity.upload_batch_fence) {
        vkDestroyFence(ctx->device, vk_entity.upload_batch_fence, NULL);
        vk_entity.upload_batch_fence = VK_NULL_HANDLE;
    }

    VK_Entity_DestroySwapchainResources(ctx);
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_Entity_DestroyGeometryBuffer(&vk_entity.frame_buffers[i]);
        VK_Entity_DestroyInstanceBuffer(&vk_entity.frame_buffers[i]);
    }
    VK_Entity_FreeAllModels();
    VK_Entity_ClearBspTextureCache();

    if (vk_entity.white_image) {
        VK_UI_UnregisterImage(vk_entity.white_image);
    }
    VK_Entity_DestroyParticleTexture();
    if (vk_entity.beam_image) {
        VK_UI_UnregisterImage(vk_entity.beam_image);
    }

    if (ctx && ctx->device && vk_entity.pipeline_layout) {
        vkDestroyPipelineLayout(ctx->device, vk_entity.pipeline_layout, NULL);
    }
#if USE_MD5
    VK_Entity_DestroyBuffer(&vk_entity.gpu_md5_weight_buffer,
                            &vk_entity.gpu_md5_weight_memory, NULL);
    if (ctx && ctx->device && vk_entity.gpu_md5_descriptor_pool) {
        vkDestroyDescriptorPool(ctx->device, vk_entity.gpu_md5_descriptor_pool,
                                NULL);
    }
    if (ctx && ctx->device && vk_entity.gpu_md5_set_layout) {
        vkDestroyDescriptorSetLayout(ctx->device, vk_entity.gpu_md5_set_layout,
                                     NULL);
    }
#endif
    if (ctx && ctx->device) {
        for (uint32_t slot = 0; slot < VK_MAX_FRAMES_IN_FLIGHT; ++slot) {
            if (vk_entity.flare_query_pools[slot]) {
                vkDestroyQueryPool(ctx->device, vk_entity.flare_query_pools[slot], NULL);
            }
        }
    }

    free(vk_entity.vertices);
    free(vk_entity.indices);
    free(vk_entity.md2_instances);
    free(vk_entity.md2_instances_scratch);
    free(vk_entity.bmodel_instances);
    free(vk_entity.particle_instances);
    free(vk_entity.beam_instances);
#if USE_MD5
    free(vk_entity.md5_instances);
    free(vk_entity.md5_instances_scratch);
    free(vk_entity.md5_joints);
    free(vk_entity.md5_weights);
#endif
    free(vk_entity.batches);
#if USE_MD5
    free(vk_entity.temp_skeleton);
    free(vk_entity.temp_md5_vertices);
#endif
    free(vk_entity.temp_shadow_vertices);
    memset(&vk_entity, 0, sizeof(vk_entity));
}

void VK_Entity_Shutdown(vk_context_t *ctx)
{
    if (!vk_entity.initialized) {
        return;
    }
    VK_Entity_ShutdownInternal(ctx);
}

static void VK_Entity_TouchMd2MeshImages(const vk_md2_t *md2)
{
    if (!md2) {
        return;
    }
    if (md2->skins) {
        for (uint32_t i = 0; i < md2->num_skins; i++) {
            if (md2->skins[i]) {
                VK_UI_TouchImage(md2->skins[i]);
            }
        }
    }
    if (md2->script_assets) {
        const vk_md2_script_assets_t *sa = md2->script_assets;
        for (int i = 0; i < KMQ2_MAX_SCRIPT_SKINS; i++) {
            if (sa->glow_skins[i]) {
                VK_UI_TouchImage(sa->glow_skins[i]);
            }
            if (sa->detail_skins[i]) {
                VK_UI_TouchImage(sa->detail_skins[i]);
            }
            for (int a = 0; a < sa->anim_counts[i] && a < KMQ2_SCRIPT_MAX_ANIM_FRAMES; a++) {
                if (sa->anim_skins[i][a]) {
                    VK_UI_TouchImage(sa->anim_skins[i][a]);
                }
            }
        }
    }
}

static void VK_Entity_TouchModelImages(const vk_model_t *model)
{
    if (!model || !model->type) {
        return;
    }
    if (model->type == VK_MODEL_SPRITE) {
        if (model->sprite.frames) {
            for (uint32_t i = 0; i < model->sprite.num_frames; i++) {
                if (model->sprite.frames[i].image) {
                    VK_UI_TouchImage(model->sprite.frames[i].image);
                }
            }
        }
    } else if (model->type == VK_MODEL_MD2) {
        VK_Entity_TouchMd2MeshImages(&model->md2);
#if USE_MD3
    } else if (model->type == VK_MODEL_MD3) {
        if (model->md3.meshes) {
            for (uint32_t i = 0; i < model->md3.num_meshes; i++) {
                VK_Entity_TouchMd2MeshImages(&model->md3.meshes[i]);
            }
        }
#endif
    }
#if USE_MD5
    if (model->md5.loaded) {
        if (model->md5.meshes) {
            for (uint32_t i = 0; i < model->md5.num_meshes; i++) {
                if (model->md5.meshes[i].shader_image) {
                    VK_UI_TouchImage(model->md5.meshes[i].shader_image);
                }
            }
        }
        if (model->md5.skins) {
            for (uint32_t i = 0; i < model->md5.num_skins; i++) {
                if (model->md5.skins[i]) {
                    VK_UI_TouchImage(model->md5.skins[i]);
                }
            }
        }
    }
#endif
}

void VK_Entity_BeginRegistration(void)
{
    if (!vk_entity.initialized) {
        return;
    }
    vk_entity.registering = true;
    vk_entity.frame_active = false;
    vk_entity.frame_weapon_active = false;
    vk_entity.batch_count = 0;
    vk_entity.player_rim_count = 0;
    memset(vk_entity.player_rim_color, 0, sizeof(vk_entity.player_rim_color));
    memset(vk_entity.player_rim_params, 0, sizeof(vk_entity.player_rim_params));
    vk_entity.frame_submit_phase_mask = 0;
    vk_entity.registration_sequence++;
    if (vk_entity.registration_sequence <= 0) {
        vk_entity.registration_sequence = 1;
    }
    VK_Entity_ClearBspTextureCache();
}

#if USE_MD5
static void VK_Entity_EnsureMd5Pipelines(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !vk_entity.initialized || !vk_entity.swapchain_ready ||
        vk_entity.gpu_md5_available || vk_entity.md5_pipelines_attempted ||
        ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU ||
        !vk_md5_gpu_skinning || !vk_md5_gpu_skinning->integer) {
        return;
    }
    vk_entity.md5_pipelines_attempted = true;
    const bool gpu_pipelines_ok =
        VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                 VK_ENTITY_STENCIL_NONE,
                                 VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                 &vk_entity.pipeline_gpu_md5_opaque) &&
        VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                 VK_ENTITY_STENCIL_NONE,
                                 VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                 &vk_entity.pipeline_gpu_md5_alpha) &&
        VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                 VK_ENTITY_STENCIL_NONE,
                                 VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                 &vk_entity.pipeline_gpu_md5_additive) &&
        (!ctx->celshading_supported ||
         VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_CELSHADING, false,
                                  VK_ENTITY_STENCIL_NONE,
                                  VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                  &vk_entity.pipeline_gpu_md5_celshading)) &&
        VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_OPAQUE, true,
                                 VK_ENTITY_STENCIL_NONE,
                                 VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                 &vk_entity.pipeline_gpu_md5_depthhack_opaque) &&
        VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, true,
                                 VK_ENTITY_STENCIL_NONE,
                                 VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                 &vk_entity.pipeline_gpu_md5_depthhack_alpha) &&
        VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ADDITIVE, true,
                                 VK_ENTITY_STENCIL_NONE,
                                 VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                 &vk_entity.pipeline_gpu_md5_depthhack_additive);
    if (!gpu_pipelines_ok) {
        VK_Entity_DestroyGpuMd5Pipelines();
        return;
    }
    vk_entity.gpu_md5_available = true;
    if (ctx->bloom_extract_render_pass) {
        (void)VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_OPAQUE, false,
                                         VK_ENTITY_STENCIL_NONE,
                                         VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false,
                                         &vk_entity.pipeline_gpu_md5_bloom_extract);
        (void)VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                         VK_ENTITY_STENCIL_NONE,
                                         VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false,
                                         &vk_entity.pipeline_gpu_md5_bloom_extract_alpha);
        (void)VK_Entity_CreatePipelineEx(ctx, VK_ENTITY_BLEND_ADDITIVE, false,
                                         VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
                                         VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, false,
                                         &vk_entity.pipeline_gpu_md5_bloom_extract_additive);
    }
    if (ctx->bloom_rim_extract_render_pass && ctx->frames[0].bloom_depth_descriptor_set) {
        (void)VK_Entity_CreatePipelineEx(
            ctx, VK_ENTITY_BLEND_ADDITIVE, false,
            VK_ENTITY_STENCIL_RIM_BLOOM_NO_DEPTH,
            VK_ENTITY_VERTEX_LAYOUT_GPU_MD5, true, true,
            &vk_entity.pipeline_gpu_md5_bloom_extract_additive_depth_sample);
    }
    if (vk_entity.stencil_available) {
        (void)VK_Entity_CreatePipeline(ctx, VK_ENTITY_BLEND_ALPHA, false,
                                       VK_ENTITY_STENCIL_PLANAR_SHADOW,
                                       VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                       &vk_entity.pipeline_gpu_md5_planar_shadow);
    }
}
#endif

static uint64_t VK_Entity_EstimateModelBytes(const vk_model_t *m)
{
    uint64_t bytes = sizeof(*m);
    if (m->type == VK_MODEL_MD2) {
        bytes += (uint64_t)m->md2.num_frames * (uint64_t)m->md2.num_vertices * 24ULL;
        bytes += (uint64_t)m->md2.num_vertices * 8ULL + (uint64_t)m->md2.num_indices * 2ULL;
    } else if (m->type == VK_MODEL_MD3 && m->md3.meshes) {
        for (uint32_t mi = 0; mi < m->md3.num_meshes; ++mi) {
            const vk_md2_t *sub = &m->md3.meshes[mi];
            bytes += (uint64_t)sub->num_frames * (uint64_t)sub->num_vertices * 24ULL;
            bytes += (uint64_t)sub->num_vertices * 8ULL + (uint64_t)sub->num_indices * 2ULL;
        }
    }
#if USE_MD5
    if (m->md5.loaded && m->md5.meshes) {
        for (uint32_t mi = 0; mi < m->md5.num_meshes; ++mi) {
            bytes += (uint64_t)m->md5.meshes[mi].num_verts * 32ULL +
                     (uint64_t)m->md5.meshes[mi].num_indices * 2ULL +
                     (uint64_t)m->md5.meshes[mi].num_weights * 32ULL;
        }
        bytes += (uint64_t)m->md5.num_frames * (uint64_t)m->md5.num_joints * sizeof(vk_md5_joint_t);
    }
#endif
    return bytes;
}

static bool VK_Entity_Md2MeshUsesImage(const vk_md2_t *md2, qhandle_t handle)
{
    if (!md2 || !handle) {
        return false;
    }
    if (md2->skins) {
        for (uint32_t i = 0; i < md2->num_skins; ++i) {
            if (md2->skins[i] == handle) {
                return true;
            }
        }
    }
    if (md2->script_assets) {
        const vk_md2_script_assets_t *sa = md2->script_assets;
        for (int i = 0; i < KMQ2_MAX_SCRIPT_SKINS; ++i) {
            if (sa->glow_skins[i] == handle || sa->detail_skins[i] == handle) {
                return true;
            }
            for (int a = 0; a < sa->anim_counts[i] && a < KMQ2_SCRIPT_MAX_ANIM_FRAMES; ++a) {
                if (sa->anim_skins[i][a] == handle) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool VK_Entity_ModelUsesImage(const vk_model_t *m, qhandle_t handle)
{
    if (!m || !m->type || !handle) {
        return false;
    }
    if (m->type == VK_MODEL_SPRITE && m->sprite.frames) {
        for (uint32_t i = 0; i < m->sprite.num_frames; ++i) {
            if (m->sprite.frames[i].image == handle) {
                return true;
            }
        }
    } else if (m->type == VK_MODEL_MD2) {
        if (VK_Entity_Md2MeshUsesImage(&m->md2, handle)) {
            return true;
        }
#if USE_MD3
    } else if (m->type == VK_MODEL_MD3 && m->md3.meshes) {
        for (uint32_t i = 0; i < m->md3.num_meshes; ++i) {
            if (VK_Entity_Md2MeshUsesImage(&m->md3.meshes[i], handle)) {
                return true;
            }
        }
#endif
    }
#if USE_MD5
    if (m->md5.loaded) {
        if (m->md5.meshes) {
            for (uint32_t i = 0; i < m->md5.num_meshes; ++i) {
                if (m->md5.meshes[i].shader_image == handle) {
                    return true;
                }
            }
        }
        if (m->md5.skins) {
            for (uint32_t i = 0; i < m->md5.num_skins; ++i) {
                if (m->md5.skins[i] == handle) {
                    return true;
                }
            }
        }
    }
#endif
    return false;
}

void VK_Entity_OnImageEvicted(qhandle_t handle)
{
    if (!vk_entity.initialized || !handle) {
        return;
    }
    for (int i = 0; i < vk_entity.num_models; ++i) {
        vk_model_t *m = &vk_entity.models[i];
        if (!m->type || m->registration_sequence == vk_entity.registration_sequence) {
            continue;
        }
        if (VK_Entity_ModelUsesImage(m, handle)) {
            VK_Entity_FreeModel(m);
        }
    }
}

void VK_Entity_EndRegistration(void)
{
    if (!vk_entity.initialized) {
        return;
    }
#if USE_MD5
    if (vk_entity.md5_weights_dirty) {
        (void)VK_Entity_UploadMd5WeightBuffer();
    }
#endif
    (void)VK_Entity_FlushUploadBatch();
    vk_entity.registering = false;

    const bsp_t *active_bsp = VK_World_GetBsp();
    if (vk_entity.bmodel_texture_bsp && vk_entity.bmodel_texture_bsp != active_bsp) {
        VK_Entity_ClearBspTextureCache();
    } else if (vk_entity.bmodel_texture_handles) {
        for (int t = 0; t < vk_entity.bmodel_texture_count; ++t) {
            VK_UI_TouchImage(vk_entity.bmodel_texture_handles[t]);
        }
    }

    const uint64_t cur_fs_gen = FS_GetGeneration();
    uint64_t lru_budget = 0;
    if (vk_r_model_lru_mb) {
        if (vk_r_model_lru_mb->integer < 0) {
            lru_budget = (sizeof(void *) >= 8) ? (64ULL * 1024ULL * 1024ULL) : 0ULL;
        } else if (vk_r_model_lru_mb->integer > 0) {
            lru_budget = (uint64_t)vk_r_model_lru_mb->integer * 1024ULL * 1024ULL;
        }
    }

    int cand_indices[MAX_MODELS];
    int cand_count = 0;
    for (int i = 0; i < vk_entity.num_models; i++) {
        vk_model_t *model = &vk_entity.models[i];
        if (!model->type) {
            continue;
        }
        if (model->registration_sequence == vk_entity.registration_sequence) {
            VK_Entity_TouchModelImages(model);
            continue;
        }
        if (lru_budget > 0 && model->fs_generation == cur_fs_gen) {
            cand_indices[cand_count++] = i;
        } else {
            VK_Entity_FreeModel(model);
        }
    }

    if (cand_count > 0) {
        /* Insertion-sort candidates newest registration_sequence first. */
        for (int a = 1; a < cand_count; ++a) {
            int key = cand_indices[a];
            int key_seq = vk_entity.models[key].registration_sequence;
            int b = a - 1;
            while (b >= 0 && vk_entity.models[cand_indices[b]].registration_sequence < key_seq) {
                cand_indices[b + 1] = cand_indices[b];
                --b;
            }
            cand_indices[b + 1] = key;
        }
        uint64_t retained_bytes = 0;
        for (int a = 0; a < cand_count; ++a) {
            vk_model_t *m = &vk_entity.models[cand_indices[a]];
            uint64_t mbytes = VK_Entity_EstimateModelBytes(m);
            if (retained_bytes + mbytes <= lru_budget) {
                retained_bytes += mbytes;
            } else {
                VK_Entity_FreeModel(m);
            }
        }
    }

#if USE_MD5
    bool any_live_md5 = false;
    for (int i = 0; i < vk_entity.num_models; ++i) {
        if (vk_entity.models[i].type && vk_entity.models[i].md5.loaded) {
            any_live_md5 = true;
            break;
        }
    }
    if (!any_live_md5) {
        vk_entity.md5_weight_count = 0;
        vk_entity.md5_weights_dirty = false;
    }
#endif

    {
        uint64_t ram_b = 0, vram_b = 0;
        uint32_t mcnt = 0;
        for (int i = 0; i < vk_entity.num_models; i++) {
            const vk_model_t *m = &vk_entity.models[i];
            if (!m->type) {
                continue;
            }
            mcnt++;
            if (m->type == VK_MODEL_MD2) {
                uint64_t fbytes = (uint64_t)m->md2.num_frames * (uint64_t)m->md2.num_vertices * 24ULL;
                uint64_t ubytes = (uint64_t)m->md2.num_vertices * 8ULL + (uint64_t)m->md2.num_indices * 2ULL;
                ram_b += fbytes + ubytes;
                if (m->md2.gpu_ready) {
                    vram_b += fbytes + ubytes;
                }
            } else if (m->type == VK_MODEL_MD3 && m->md3.meshes) {
                for (uint32_t mi = 0; mi < m->md3.num_meshes; ++mi) {
                    const vk_md2_t *sub = &m->md3.meshes[mi];
                    uint64_t fbytes = (uint64_t)sub->num_frames * (uint64_t)sub->num_vertices * 24ULL;
                    uint64_t ubytes = (uint64_t)sub->num_vertices * 8ULL + (uint64_t)sub->num_indices * 2ULL;
                    ram_b += fbytes + ubytes;
                    if (sub->gpu_ready) {
                        vram_b += fbytes + ubytes;
                    }
                }
            }
        }
        R_AssetResidency_SetCategory(R_ASSET_CAT_MODELS, ram_b, vram_b, mcnt, 0, 0);
    }
}

qhandle_t VK_Entity_RegisterModel(const char *name)
{
    if (!vk_entity.initialized || !name || !*name) {
        return 0;
    }

    if (*name == '*') {
        return ~Q_atoi(name + 1);
    }

    const uint64_t t_mod_load = R_LoadPerf_BeginStage();
    char normalized[MAX_QPATH];
    size_t namelen = FS_NormalizePathBuffer(normalized, name, sizeof(normalized));
    if (namelen == 0 || namelen >= sizeof(normalized)) {
        R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
        return 0;
    }

    const uint64_t cur_fs_gen = FS_GetGeneration();
    for (int i = 0; i < vk_entity.num_models; i++) {
        vk_model_t *model = &vk_entity.models[i];
        if (!model->type) {
            continue;
        }
        if (!FS_pathcmp(model->name, normalized)) {
            if (model->fs_generation == cur_fs_gen) {
                model->registration_sequence = vk_entity.registration_sequence;
                VK_Entity_TouchModelImages(model);
                R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
                return (qhandle_t)(i + 1);
            }
            VK_Entity_FreeModel(model);
            break;
        }
    }

    char load_path[MAX_QPATH];
    Q_strlcpy(load_path, normalized, sizeof(load_path));

    /* REND-20: direct .glb/.gltf load or drop-in replacement probe */
    {
        char gltf_path[MAX_QPATH] = { 0 };
        const char *gext = COM_FileExtension(normalized);
        bool try_gltf = (gext && (!Q_stricmp(gext, ".glb") || !Q_stricmp(gext, ".gltf")));
        if (try_gltf) {
            Q_strlcpy(gltf_path, normalized, sizeof(gltf_path));
        } else if (R_Gltf_FindReplacementPath(normalized, gltf_path, sizeof(gltf_path))) {
            try_gltf = true;
        }
        if (try_gltf) {
            r_gltf_model_t gm;
            if (R_Gltf_LoadFromVfs(gltf_path, &gm)) {
                vk_model_t *gslot = NULL;
                for (int i = 0; i < vk_entity.num_models; i++) {
                    if (!vk_entity.models[i].type) {
                        gslot = &vk_entity.models[i];
                        break;
                    }
                }
                if (!gslot && vk_entity.num_models < MAX_MODELS) {
                    gslot = &vk_entity.models[vk_entity.num_models++];
                }
                if (gslot) {
                    memset(gslot, 0, sizeof(*gslot));
                    Q_strlcpy(gslot->name, normalized, sizeof(gslot->name));
                    gslot->registration_sequence = vk_entity.registration_sequence;
                    gslot->fs_generation = cur_fs_gen;
                    bool gok = VK_Entity_LoadGLTF(gslot, &gm);
                    R_Gltf_Free(&gm);
                    if (gok) {
                        for (uint32_t m = 0; m < gslot->md3.num_meshes; m++) {
                            VK_Entity_SubdivideMd2Mesh(&gslot->md3.meshes[m]);
                            if (gslot->md3.meshes[m].num_indices >= 3) {
                                VK_Entity_CreateMd2GpuResources(&gslot->md3.meshes[m]);
                            }
                        }
                        R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
                        return (qhandle_t)((gslot - vk_entity.models) + 1);
                    }
                    VK_Entity_FreeModel(gslot);
                } else {
                    R_Gltf_Free(&gm);
                }
            } else if (gext && (!Q_stricmp(gext, ".glb") || !Q_stricmp(gext, ".gltf"))) {
                R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
                return 0;
            }
        }
    }

    byte *raw = NULL;
    int filelen = Q_ERR(ENOENT);
    if (Com_GameIsPaintball2()) {
        const char *ext = COM_FileExtension(normalized);
        if (ext && !Q_stricmp(ext, ".md2")) {
            char skm_candidate[MAX_QPATH];
            COM_StripExtension(skm_candidate, normalized, sizeof(skm_candidate));
            if (Q_strlcat(skm_candidate, ".skm", sizeof(skm_candidate)) < sizeof(skm_candidate)) {
                filelen = FS_LoadFile(skm_candidate, (void **)&raw);
                if (raw) {
                    Q_strlcpy(load_path, skm_candidate, sizeof(load_path));
                }
            }
        }
    }
    if (!raw) {
        filelen = FS_LoadFile(normalized, (void **)&raw);
    }
    if (!raw && Com_GameIsSiN()) {
        char sin_resolved[MAX_QPATH];
        Sin_ResolveModelPath(normalized, sin_resolved, sizeof(sin_resolved));
        if (sin_resolved[0] && FS_pathcmp(sin_resolved, normalized)) {
            filelen = FS_LoadFile(sin_resolved, (void **)&raw);
            if (raw) {
                Q_strlcpy(load_path, sin_resolved, sizeof(load_path));
            }
        }
    }
    if (!raw) {
        if (filelen != Q_ERR(ENOENT)) {
            Com_EPrintf("Couldn't load %s: %s\n", normalized, Q_ErrorString(filelen));
        }
        R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
        return 0;
    }

    vk_model_t *slot = NULL;
    for (int i = 0; i < vk_entity.num_models; i++) {
        if (!vk_entity.models[i].type) {
            slot = &vk_entity.models[i];
            break;
        }
    }
    if (!slot) {
        if (vk_entity.num_models >= MAX_MODELS) {
            FS_FreeFile(raw);
            R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
            return 0;
        }
        slot = &vk_entity.models[vk_entity.num_models++];
    }

    memset(slot, 0, sizeof(*slot));
    Q_strlcpy(slot->name, normalized, sizeof(slot->name));
    slot->registration_sequence = vk_entity.registration_sequence;
    slot->fs_generation = cur_fs_gen;

    bool loaded = false;
    if (filelen >= 4) {
        uint32_t ident = LittleLong(*(uint32_t *)raw);
        if (ident == SP2_IDENT) {
            loaded = VK_Entity_LoadSP2(slot, raw, (size_t)filelen);
        } else if (ident == MD2_IDENT) {
            if (filelen >= 8 && (LittleLong(((const uint32_t *)raw)[1]) & 0xFFFFu) == ANOX_MD2_VERSION) {
                loaded = VK_Entity_LoadAnoxMD2(slot, load_path, raw, (size_t)filelen);
            } else {
                loaded = VK_Entity_LoadMD2(slot, raw, (size_t)filelen);
            }
        } else if (ident == ANOX_MDA_IDENT) {
            loaded = VK_Entity_LoadAnoxMDA(slot, load_path, raw, (size_t)filelen);
        } else if (ident == MDX_IDENT) {
            loaded = VK_Entity_LoadMDX(slot, raw, (size_t)filelen);
#if USE_MD3
        } else if (ident == MD3_IDENT) {
            loaded = VK_Entity_LoadMD3(slot, raw, (size_t)filelen);
#endif
        } else if (ident == SKM_IDENT) {
            loaded = VK_Entity_LoadSKM(slot, load_path, raw, (size_t)filelen);
        } else if (ident == SIN_SDEF_IDENT || ident == SIN_SBM_IDENT) {
            loaded = VK_Entity_LoadSiNModel(slot, load_path, raw, (size_t)filelen);
        } else if (ident == SIN_SPRT_IDENT) {
            loaded = VK_Entity_LoadSiNSprite(slot, raw, (size_t)filelen);
        } else if (ident == DKM_IDENT) {
            loaded = VK_Entity_LoadDKM(slot, load_path, raw, (size_t)filelen);
        } else if (ident == SOF_GHB_MAGIC) {
            loaded = VK_Entity_LoadGHB(slot, load_path, raw, (size_t)filelen);
        } else if (ident == Q1_MDL_IDENT || ident == H2_MDL_IDENT) {
            loaded = VK_Entity_LoadQ1MDL(slot, raw, (size_t)filelen);
        } else if (ident == Q1_SPR_IDENT) {
            loaded = VK_Entity_LoadQ1SPR(slot, raw, (size_t)filelen);
        } else if (ident == Q1_BSPVERSION || ident == Q1_BSP2VERSION_2PSB || ident == Q1_BSP2VERSION_BSP2) {
            loaded = VK_Entity_LoadQ1BSPItem(slot, raw, (size_t)filelen);
        } else if (H2_IsFlexModelBuffer(raw, (size_t)filelen)) {
            loaded = VK_Entity_LoadFM(slot, raw, (size_t)filelen);
        }
    }

    FS_FreeFile(raw);
    if (!loaded) {
        VK_Entity_FreeModel(slot);
        R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
        return 0;
    }

    bool defer_md2_gpu = false;
#if USE_MD5
    if (slot->type == VK_MODEL_MD2 ||
        (slot->type == VK_MODEL_MD3 && slot->md3.num_meshes > 0)) {
        VK_Entity_LoadMD5Replacement(slot);
        if (slot->md5.loaded) {
            VK_Entity_EnsureMd5Pipelines(vk_entity.ctx);
            if (!VK_Entity_CreateMd5GpuResources(&slot->md5)) {
                const char *error = Com_GetLastError();
                Com_WPrintf("Vulkan entity: GPU MD5 residency unavailable for %s "
                            "(%s); using CPU skinning\n", slot->name,
                            error && *error ? error : "unknown failure");
            }
            if (vk_md5_use && vk_md5_use->integer) {
                defer_md2_gpu = true;
            }
        }
    }
#endif

    if (defer_md2_gpu) {
        if (slot->type == VK_MODEL_MD2) {
            slot->md2.gpu_deferred = true;
        } else if (slot->type == VK_MODEL_MD3) {
            for (uint32_t m = 0; m < slot->md3.num_meshes; m++) {
                slot->md3.meshes[m].gpu_deferred = true;
            }
        }
    } else {
        if (slot->type == VK_MODEL_MD2) {
            VK_Entity_SubdivideMd2Mesh(&slot->md2);
        } else if (slot->type == VK_MODEL_MD3) {
            for (uint32_t m = 0; m < slot->md3.num_meshes; m++) {
                VK_Entity_SubdivideMd2Mesh(&slot->md3.meshes[m]);
            }
        }

        if (slot->type == VK_MODEL_MD2 &&
            !VK_Entity_CreateMd2GpuResources(&slot->md2)) {
            // Static GPU residency is an optimization. Keep the established CPU
            // stream as a functional fallback if a driver cannot allocate it. The
            // exact Vulkan result matters here: otherwise a startup-wide residency
            // failure silently turns the intended GPU path into its CPU fallback.
            const char *error = Com_GetLastError();
            Com_WPrintf("Vulkan entity: GPU MD2 residency unavailable for %s "
                        "(%s); using CPU interpolation\n", slot->name,
                        error && *error ? error : "unknown failure");
        }
        if (slot->type == VK_MODEL_MD3) {
            for (uint32_t m = 0; m < slot->md3.num_meshes; m++) {
                if (slot->md3.meshes[m].num_indices < 3) {
                    continue;
                }
                if (!VK_Entity_CreateMd2GpuResources(&slot->md3.meshes[m])) {
                    const char *error = Com_GetLastError();
                    Com_WPrintf("Vulkan entity: GPU MD3 residency unavailable for %s mesh %u "
                                "(%s); using CPU interpolation\n", slot->name, m,
                                error && *error ? error : "unknown failure");
                }
            }
        }
    }

    R_LoadPerf_EndStage(LOAD_STAGE_MODEL_LOAD, t_mod_load);
    return (qhandle_t)((slot - vk_entity.models) + 1);
}

void VK_Entity_RenderFrame(const refdef_t *fd)
{
    if (vk_entity.upload_batch_count > 0) {
        (void)VK_Entity_FlushUploadBatch();
    }
#if USE_MD5
    if (vk_entity.md5_weights_dirty) {
        (void)VK_Entity_UploadMd5WeightBuffer();
    }
#endif
    vk_entity_frame_buffer_t *frame = VK_Entity_CurrentFrameBuffer();
    if (frame) {
        frame->vertex_upload_bytes = 0;
        frame->index_upload_bytes = 0;
        frame->md2_instance_upload_bytes = 0;
        frame->bmodel_instance_upload_bytes = 0;
        frame->particle_instance_upload_bytes = 0;
        frame->beam_instance_upload_bytes = 0;
#if USE_MD5
        frame->md5_instance_upload_bytes = 0;
        frame->md5_palette_upload_bytes = 0;
#endif
    }
    vk_entity.frame_active = false;
    vk_entity.frame_weapon_active = false;
    vk_entity.frame_has_depth_hack_batches = false;
    vk_entity.frame_has_outline_batches = false;
    vk_entity.frame_has_flare_queries = false;
    vk_entity.frame_has_flares = false;
    vk_entity.frame_submit_phase_mask = 0;
    memset(vk_entity.frame_submit_pass_masks, 0,
           sizeof(vk_entity.frame_submit_pass_masks));
    vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_OPAQUE;
    vk_entity.showtris_category = 0;
    vk_entity.vertex_count = 0;
    vk_entity.index_count = 0;
    vk_entity.md2_instance_count = 0;
    vk_entity.bmodel_instance_count = 0;
    vk_entity.particle_instance_count = 0;
    vk_entity.beam_instance_count = 0;
#if USE_MD5
    vk_entity.md5_instance_count = 0;
    vk_entity.md5_joint_count = 0;
#endif
    vk_entity.batch_count = 0;
    vk_entity.player_rim_count = 0;
    memset(vk_entity.player_rim_color, 0, sizeof(vk_entity.player_rim_color));
    memset(vk_entity.player_rim_params, 0, sizeof(vk_entity.player_rim_params));
    memset(vk_entity.flare_queries_scheduled, 0,
           sizeof(vk_entity.flare_queries_scheduled));
    memset(&vk_entity.frame_push, 0, sizeof(vk_entity.frame_push));
    memset(&vk_entity.frame_push_weapon, 0, sizeof(vk_entity.frame_push_weapon));
    memset(&vk_entity.frame_view_rect, 0, sizeof(vk_entity.frame_view_rect));
    vk_entity.frame_uses_view_rect = false;

    if (!vk_entity.initialized || !fd || !vk_drawentities || !vk_drawentities->integer) {
        return;
    }

    vec3_t view_axis[3];
    AnglesToAxis(fd->viewangles, view_axis);
    vk_entity_cull_frustum_t cull_frustum;
    const vk_entity_cull_frustum_t *active_cull_frustum =
        vk_cull_models && vk_cull_models->integer &&
        VK_Entity_BuildCullFrustum(fd, &cull_frustum) ? &cull_frustum : NULL;
    vk_entity_cull_frustum_t reflect_cull_frustum;
    const vk_entity_cull_frustum_t *active_reflect_frustum = NULL;
    if (active_cull_frustum) {
        vec3_t rc_org, rc_ang;
        float rc_fx = 0.0f, rc_fy = 0.0f;
        if (VK_World_GetReflectCamera(rc_org, rc_ang, &rc_fx, &rc_fy) &&
            VK_Entity_BuildCullFrustumEx(rc_org, rc_ang, rc_fx, rc_fy, &reflect_cull_frustum)) {
            active_reflect_frustum = &reflect_cull_frustum;
        }
    }
    const bsp_t *world_bsp = VK_World_GetBsp();
    if (world_bsp != vk_entity.bmodel_texture_bsp) {
        VK_Entity_ClearBspTextureCache();
    }

    /* PERF-09: Sort opaque entities by (is_bmodel, model, skin, frame) to maximize
       instancing & descriptor/pipeline coherence while keeping translucent, beam,
       flare, weapon, and scripted-alpha entities in their exact original order. */
    r_entity_sort_entry_t stack_order[1024];
    r_entity_sort_entry_t *order = NULL;
    r_entity_sort_entry_t *heap_order = NULL;
    const bool sort_entities = (!vk_r_entity_sort || vk_r_entity_sort->integer) &&
                               fd->num_entities > 1;
    if (sort_entities) {
        if (fd->num_entities <= (int)q_countof(stack_order)) {
            order = stack_order;
        } else {
            heap_order = malloc((size_t)fd->num_entities * sizeof(*heap_order));
            order = heap_order;
        }
        if (order) {
            for (int i = 0; i < fd->num_entities; i++) {
                const entity_t *e = &fd->entities[i];
                uint64_t key;
                bool is_ordered_special =
                    (e->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE | RF_BEAM | RF_FLARE |
                                 RF_WEAPONMODEL | RF_DEPTHHACK | RF_SHELL_MASK |
                                 RF_RIMLIGHT | RF_OUTLINE)) != 0;
                if (!is_ordered_special && !(e->model & BIT(31)) &&
                    e->model > 0 && e->model <= vk_entity.num_models) {
                    const vk_model_t *em = &vk_entity.models[e->model - 1];
                    if (em->type == VK_MODEL_SPRITE ||
                        (em->type == VK_MODEL_MD2 && em->md2.script_assets != NULL)) {
                        is_ordered_special = true;
                    }
                }
                if (is_ordered_special) {
                    key = (1ULL << 62) | (uint64_t)(uint32_t)i;
                } else if (e->model & BIT(31)) {
                    uint32_t bmod = (uint32_t)(~e->model) & 0xFFFFu;
                    key = (1ULL << 56) | ((uint64_t)bmod << 20) | (uint64_t)(uint32_t)i;
                } else {
                    uint32_t mdl = (uint32_t)e->model & 0xFFFFu;
                    uint32_t skn = (uint32_t)(e->skin ? e->skin : (e->skinnum & 0xFF)) & 0xFFFFu;
#if USE_MD5
                    const bool is_md5 = e->model > 0 && e->model <= vk_entity.num_models &&
                                        vk_entity.models[e->model - 1].md5.loaded;
#else
                    const bool is_md5 = false;
#endif
                    if (is_md5) {
                        key = ((uint64_t)mdl << 40) | ((uint64_t)skn << 24);
                    } else {
                        uint32_t frm = (uint32_t)(e->frame & 0xFF);
                        key = ((uint64_t)mdl << 40) | ((uint64_t)skn << 24) |
                              ((uint64_t)frm << 16) | ((uint64_t)(e->oldframe & 0xFF) << 8);
                    }
                }
                order[i].sort_key = key;
                order[i].original_index = (uint32_t)i;
            }
            R_SortEntityKeys(order, (uint32_t)fd->num_entities);
        }
    }

    for (int ei = 0; ei < fd->num_entities; ei++) {
        const entity_t *ent = &fd->entities[order ? (int)order[ei].original_index : ei];
        if (ent->flags & RF_VIEWERMODEL) {
            continue;
        }
        if (ent->flags & RF_FLARE) {
            continue;
        }
        if (ent->flags & RF_SPRITE) {
            continue;
        }
        bool depth_hack = (ent->flags & (RF_DEPTHHACK | RF_WEAPONMODEL)) != 0;
        bool weapon_model = (ent->flags & RF_WEAPONMODEL) != 0;
        vk_entity.frame_weapon_active |= weapon_model;
        vk_entity.frame_has_depth_hack_batches |= depth_hack;

        if (ent->flags & RF_BEAM) {
            vk_entity.showtris_category = VK_DEBUG_SHOWTRIS_FX;
            vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_POST_LIQUID;
            if (!VK_Entity_AddBeam(ent, fd)) {
                free(heap_order);
                return;
            }
            continue;
        }

        if (ent->model & BIT(31)) {
            bool reflect_only = false;
            const int model_index = ~ent->model;
            if (world_bsp && world_bsp->models && model_index >= 1 &&
                model_index < world_bsp->nummodels) {
                const mmodel_t *model = &world_bsp->models[model_index];
                if (VK_Entity_CullModelBounds(active_cull_frustum, ent, model->mins,
                                              model->maxs)) {
                    if (active_reflect_frustum && !depth_hack && !weapon_model &&
                        !(ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) &&
                        !VK_Entity_CullModelBounds(active_reflect_frustum, ent,
                                                   model->mins, model->maxs)) {
                        reflect_only = true;
                    } else {
                        VK_Debug_RecordEntityModelCull();
                        continue;
                    }
                }
            }
            vk_entity.showtris_category = reflect_only ? 0u : VK_DEBUG_SHOWTRIS_WORLD;
            vk_entity.current_submit_phase = reflect_only
                ? VK_ENTITY_SUBMIT_REFLECT_ONLY : VK_ENTITY_SUBMIT_OPAQUE;
            if (!VK_Entity_AddBspModel(ent, fd, world_bsp, depth_hack, weapon_model)) {
                free(heap_order);
                return;
            }
            continue;
        }

        if (ent->model <= 0 || ent->model > vk_entity.num_models) {
            continue;
        }

        const vk_model_t *model = &vk_entity.models[ent->model - 1];
        if (!model->type) {
            continue;
        }

        bool reflect_only = false;
        // GL retains show-origin axes even when the matching model is
        // culled, so perform this after the diagnostic above. Sprites keep
        // their billboard-specific path; only MD2/MD5 source bounds are
        // cached by VK_Entity_ModelBounds.
        if (model->type == VK_MODEL_MD2 || model->type == VK_MODEL_MD3) {
            vec3_t local_mins;
            vec3_t local_maxs;
            if (VK_Entity_ModelBoundsForRefdef(model, ent, fd, local_mins,
                                               local_maxs) &&
                VK_Entity_CullModelBounds(active_cull_frustum, ent, local_mins,
                                          local_maxs)) {
                if (vk_showorigins && vk_showorigins->integer) {
                    VK_Entity_AddOriginAxes(ent);
                }
                if (vk_shadows && vk_shadows->integer &&
                    !(ent->flags & (RF_WEAPONMODEL | RF_DEPTHHACK | RF_NOSHADOW)) &&
                    !VK_Entity_AddPlanarShadow(ent, fd, model, active_cull_frustum,
                                               UINT32_MAX)) {
                    free(heap_order);
                    return;
                }
                if (active_reflect_frustum && !depth_hack && !weapon_model &&
                    !(ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) &&
                    !VK_Entity_CullModelBounds(active_reflect_frustum, ent,
                                               local_mins, local_maxs)) {
                    reflect_only = true;
                } else {
                    VK_Debug_RecordEntityModelCull();
                    continue;
                }
            }
        }
        if (!reflect_only && vk_showorigins && vk_showorigins->integer) {
            VK_Entity_AddOriginAxes(ent);
        }

        bool scripted_trans = false;
        if (model->type == VK_MODEL_MD2 && model->md2.script_assets) {
            const kmq2_skin_script_t *sc = Kmq2Script_ForSkin(&model->md2.script_assets->script, ent->skinnum);
            if (sc && (sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f)) {
                scripted_trans = true;
            }
        }
        if (reflect_only && scripted_trans) {
            continue;
        }

        if (reflect_only) {
            vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_REFLECT_ONLY;
        } else if (!(ent->flags & (RF_TRANSLUCENT | RF_TRANS_ADDITIVE)) && !scripted_trans) {
            vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_OPAQUE;
        } else if (weapon_model ||
                   ent->alpha <= (vk_draworder ? vk_draworder->value : 1.0f)) {
            vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_ALPHA_FRONT;
        } else {
            vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_ALPHA_BACK;
        }

        if (model->type == VK_MODEL_SPRITE) {
            // GL renders sprites as a separate triangle-strip path and does
            // not include them in gl_showtris mesh output.
            vk_entity.showtris_category = 0;
            if (!VK_Entity_AddSprite(ent, view_axis, model, depth_hack, weapon_model)) {
                free(heap_order);
                return;
            }
        } else if (model->type == VK_MODEL_MD2 || model->type == VK_MODEL_MD3) {
            vk_entity.showtris_category = reflect_only ? 0u : VK_DEBUG_SHOWTRIS_MESH;
#if USE_MD5
            if (VK_Entity_ShouldUseMD5(ent, fd, model)) {
                uint32_t md5_palette_offset = UINT32_MAX;
                const bool rendered = VK_Entity_ShouldUseGpuMD5(ent, model)
                    ? VK_Entity_AddGpuMD5(ent, fd, model, depth_hack,
                                           weapon_model, &md5_palette_offset)
                    : VK_Entity_AddMD5(ent, fd, model, depth_hack,
                                       weapon_model);
                if (!rendered ||
                    (!reflect_only &&
                     !VK_Entity_AddPlanarShadow(ent, fd, model, active_cull_frustum,
                                                md5_palette_offset))) {
                    free(heap_order);
                    return;
                }
                continue;
            }
#endif
            if (model->type == VK_MODEL_MD2) {
                if (VK_Entity_ShouldUseGpuAliasMesh(ent, &model->md2, 0)) {
                    if (!VK_Entity_AddGpuAliasMesh(ent, fd, &model->md2, depth_hack,
                                                   weapon_model, 0)) {
                        free(heap_order);
                        return;
                    }
                } else if (!VK_Entity_AddAliasMesh(ent, fd, &model->md2, depth_hack,
                                                   weapon_model, 0)) {
                    free(heap_order);
                    return;
                }
                if (!reflect_only &&
                    !VK_Entity_AddPlanarShadow(ent, fd, model, active_cull_frustum,
                                               UINT32_MAX)) {
                    free(heap_order);
                    return;
                }
            } else {
                for (uint32_t m = 0; m < model->md3.num_meshes; m++) {
                    if ((m < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(m))) ||
                        (m < 16u && (ent->hidden_mesh_mask & (1u << m)))) {
                        continue;
                    }
                    const vk_md2_t *mesh = &model->md3.meshes[m];
                    if (mesh->num_indices < 3 || !mesh->num_vertices) {
                        continue;
                    }
                    if (VK_Entity_ShouldUseGpuAliasMesh(ent, mesh, (int)m)) {
                        if (!VK_Entity_AddGpuAliasMesh(ent, fd, mesh, depth_hack,
                                                       weapon_model, (int)m)) {
                            free(heap_order);
                            return;
                        }
                    } else if (!VK_Entity_AddAliasMesh(ent, fd, mesh, depth_hack,
                                                       weapon_model, (int)m)) {
                        free(heap_order);
                        return;
                    }
                }
                if (!reflect_only &&
                    !VK_Entity_AddPlanarShadow(ent, fd, model, active_cull_frustum,
                                               UINT32_MAX)) {
                    free(heap_order);
                    return;
                }
            }
        }
    }
    free(heap_order);

    /* Submit camera-aligned RF_SPRITE billboards strictly sorted back-to-front
     * by view-forward depth (always active, independent of r_entity_sort). */
    {
        vk_simple_sprite_sort_t stack_sprites[256];
        vk_simple_sprite_sort_t *simple_sprites = stack_sprites;
        uint32_t simple_sprite_count = 0;
        uint32_t simple_sprite_cap = (uint32_t)q_countof(stack_sprites);

        for (int ei = 0; ei < fd->num_entities; ei++) {
            const entity_t *ent = &fd->entities[ei];
            if (!(ent->flags & RF_SPRITE) || (ent->flags & RF_VIEWERMODEL) ||
                ent->skin <= 0) {
                continue;
            }
            if (simple_sprite_count >= simple_sprite_cap) {
                uint32_t new_cap = simple_sprite_cap * 2u;
                vk_simple_sprite_sort_t *grown = malloc(
                    (size_t)new_cap * sizeof(*grown));
                if (!grown) {
                    break;
                }
                memcpy(grown, simple_sprites,
                       (size_t)simple_sprite_count * sizeof(*grown));
                if (simple_sprites != stack_sprites) {
                    free(simple_sprites);
                }
                simple_sprites = grown;
                simple_sprite_cap = new_cap;
            }
            vec3_t delta;
            VectorSubtract(ent->origin, fd->vieworg, delta);
            const float hw = (ent->scale[0] > 0.0f ? ent->scale[0] : 28.0f) * 0.5f;
            const float hh = (ent->scale[1] > 0.0f ? ent->scale[1] : (hw * 2.0f)) * 0.5f;
            const float zv = DotProduct(delta, view_axis[0]);
            const uint32_t sidx = simple_sprite_count++;
            simple_sprites[sidx] = (vk_simple_sprite_sort_t){
                .ent = ent,
                .z_view = zv,
                .eff_z = zv,
                .x_view = DotProduct(delta, view_axis[1]),
                .y_view = DotProduct(delta, view_axis[2]),
                .half_w = hw,
                .half_h = hh,
                .dist2 = DotProduct(delta, delta),
                .order = sidx,
            };
        }

        if (simple_sprite_count > 1u) {
            qsort(simple_sprites, simple_sprite_count, sizeof(*simple_sprites),
                  VK_Entity_CompareSimpleSpritesBackToFront);
        }
        if (simple_sprite_count > 0) {
            vk_entity.showtris_category = 0;
            vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_ALPHA_BACK;
            for (uint32_t si = 0; si < simple_sprite_count; si++) {
                const float cur_z = simple_sprites[si].z_view;
                float eff_z = cur_z;
                const float min_sep = max(0.0625f, fabsf(cur_z) * 0.00075f);
                for (uint32_t sj = si; sj > 0u; sj--) {
                    const uint32_t prev = sj - 1u;
                    if (simple_sprites[prev].z_view - cur_z > min_sep + 2.0f) {
                        break;
                    }
                    if (eff_z > simple_sprites[prev].eff_z - min_sep) {
                        const float dx = fabsf(simple_sprites[si].x_view -
                                               simple_sprites[prev].x_view);
                        const float dy = fabsf(simple_sprites[si].y_view -
                                               simple_sprites[prev].y_view);
                        if (dx < (simple_sprites[si].half_w +
                                  simple_sprites[prev].half_w) &&
                            dy < (simple_sprites[si].half_h +
                                  simple_sprites[prev].half_h)) {
                            eff_z = simple_sprites[prev].eff_z - min_sep;
                        }
                    }
                }
                float bias = cur_z - eff_z;
                const float max_bias = min(max(cur_z * 0.05f, 0.25f), 2.0f);
                if (bias > max_bias) {
                    bias = max_bias;
                    eff_z = cur_z - bias;
                }
                simple_sprites[si].eff_z = eff_z;

                const entity_t *sent = simple_sprites[si].ent;
                const bool depth_hack =
                    (sent->flags & (RF_DEPTHHACK | RF_WEAPONMODEL)) != 0;
                const bool weapon_model = (sent->flags & RF_WEAPONMODEL) != 0;
                vk_entity.frame_weapon_active |= weapon_model;
                vk_entity.frame_has_depth_hack_batches |= depth_hack;
                if (!VK_Entity_AddSimpleSprite(sent, view_axis,
                                               active_cull_frustum,
                                               depth_hack, weapon_model,
                                               bias)) {
                    if (simple_sprites != stack_sprites) {
                        free(simple_sprites);
                    }
                    return;
                }
            }
        }
        if (simple_sprites != stack_sprites) {
            free(simple_sprites);
        }
    }

    if (vk_entity.player_rim_count > 0 || vk_entity.player_rim_uploaded_nonzero) {
        VK_Shadow_SetPlayerVisParams(vk_entity.player_rim_color,
                                     vk_entity.player_rim_params);
        vk_entity.player_rim_uploaded_nonzero = (vk_entity.player_rim_count > 0);
    }

    vk_entity.current_submit_phase = VK_ENTITY_SUBMIT_POST_LIQUID;
    vk_entity.showtris_category = VK_DEBUG_SHOWTRIS_FX;
    if (!VK_Entity_AddParticles(fd, view_axis)) {
        return;
    }
    if (!VK_Entity_AddCoronas(fd, view_axis)) {
        return;
    }
    if (!VK_Entity_AddFlares(fd, view_axis, world_bsp)) {
        return;
    }

    VK_Entity_CoalesceGpuBmodelBatches();
    VK_Entity_CoalesceGpuInstancedBatches();

    if (!vk_entity.vertex_count && !vk_entity.md2_instance_count &&
        !vk_entity.bmodel_instance_count && !vk_entity.particle_instance_count &&
        !vk_entity.beam_instance_count
#if USE_MD5
        && !vk_entity.md5_instance_count
#endif
        ) {
        return;
    }

    size_t vertex_bytes = 0;
    size_t index_bytes = 0;
    if ((vk_entity.vertex_count &&
         !VK_Entity_ArrayBytes((size_t)vk_entity.vertex_count,
                               sizeof(*vk_entity.vertices), &vertex_bytes,
                               "frame entity vertices")) ||
        (vk_entity.index_count &&
         !VK_Entity_ArrayBytes((size_t)vk_entity.index_count,
                               sizeof(*vk_entity.indices), &index_bytes,
                               "frame entity indices")) ||
        !VK_Entity_EnsureGeometryBuffer(frame, vertex_bytes, index_bytes)) {
        return;
    }
    if ((vertex_bytes || index_bytes) && !frame->geometry_mapped) {
        Com_SetLastError("Vulkan entity: geometry arena is not mapped");
        return;
    }
    if (vertex_bytes) {
        memcpy(frame->geometry_mapped, vk_entity.vertices, vertex_bytes);
        frame->vertex_upload_bytes = vertex_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, vertex_bytes);
    }
    if (index_bytes) {
        memcpy((byte *)frame->geometry_mapped + frame->geometry_index_offset,
               vk_entity.indices, index_bytes);
        frame->index_upload_bytes = index_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, index_bytes);
    }

    size_t md2_instance_bytes = 0;
    size_t bmodel_instance_bytes = 0;
    size_t particle_instance_bytes = 0;
    size_t beam_instance_bytes = 0;
#if USE_MD5
    size_t md5_instance_bytes = 0;
    size_t md5_palette_bytes = 0;
#endif
    if ((vk_entity.md2_instance_count &&
         !VK_Entity_ArrayBytes(vk_entity.md2_instance_count,
                               sizeof(*vk_entity.md2_instances),
                               &md2_instance_bytes, "GPU MD2 instances")) ||
        (vk_entity.bmodel_instance_count &&
         !VK_Entity_ArrayBytes(vk_entity.bmodel_instance_count,
                               sizeof(*vk_entity.bmodel_instances),
                               &bmodel_instance_bytes, "GPU BSP instances"))
        || (vk_entity.particle_instance_count &&
            !VK_Entity_ArrayBytes(vk_entity.particle_instance_count,
                                  sizeof(*vk_entity.particle_instances),
                                  &particle_instance_bytes,
                                  "GPU particle instances"))
        || (vk_entity.beam_instance_count &&
            !VK_Entity_ArrayBytes(vk_entity.beam_instance_count,
                                  sizeof(*vk_entity.beam_instances),
                                  &beam_instance_bytes,
                                  "GPU beam instances"))
#if USE_MD5
        || (vk_entity.md5_instance_count &&
            (!vk_entity.md5_joint_count ||
             !VK_Entity_ArrayBytes(vk_entity.md5_instance_count,
                                   sizeof(*vk_entity.md5_instances),
                                   &md5_instance_bytes, "GPU MD5 instances") ||
             !VK_Entity_ArrayBytes(vk_entity.md5_joint_count,
                                   sizeof(*vk_entity.md5_joints),
                                   &md5_palette_bytes,
                                   "GPU MD5 joint palette")))
#endif
    ) {
        return;
    }
    if ((md2_instance_bytes || bmodel_instance_bytes || particle_instance_bytes ||
         beam_instance_bytes
#if USE_MD5
         || md5_instance_bytes || md5_palette_bytes
#endif
        ) &&
        !VK_Entity_EnsureInstanceBuffer(frame, md2_instance_bytes,
                                        bmodel_instance_bytes,
                                        particle_instance_bytes,
                                        beam_instance_bytes
#if USE_MD5
                                        , md5_instance_bytes, md5_palette_bytes
#endif
        )) {
        return;
    }
    if ((md2_instance_bytes || bmodel_instance_bytes || particle_instance_bytes ||
         beam_instance_bytes
#if USE_MD5
         || md5_instance_bytes || md5_palette_bytes
#endif
        ) && !frame->instance_mapped) {
        Com_SetLastError("Vulkan entity: instance arena is not mapped");
        return;
    }
    if (md2_instance_bytes) {
        memcpy((byte *)frame->instance_mapped + frame->md2_instance_offset,
               vk_entity.md2_instances, md2_instance_bytes);
        frame->md2_instance_upload_bytes = md2_instance_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, md2_instance_bytes);
    }
    if (bmodel_instance_bytes) {
        memcpy((byte *)frame->instance_mapped + frame->bmodel_instance_offset,
               vk_entity.bmodel_instances, bmodel_instance_bytes);
        frame->bmodel_instance_upload_bytes = bmodel_instance_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, bmodel_instance_bytes);
    }
    if (particle_instance_bytes) {
        memcpy((byte *)frame->instance_mapped + frame->particle_instance_offset,
               vk_entity.particle_instances, particle_instance_bytes);
        frame->particle_instance_upload_bytes = particle_instance_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, particle_instance_bytes);
    }
    if (beam_instance_bytes) {
        memcpy((byte *)frame->instance_mapped + frame->beam_instance_offset,
               vk_entity.beam_instances, beam_instance_bytes);
        frame->beam_instance_upload_bytes = beam_instance_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY, beam_instance_bytes);
    }
#if USE_MD5
    if (md5_instance_bytes) {
        memcpy((byte *)frame->instance_mapped + frame->md5_instance_offset,
               vk_entity.md5_instances, md5_instance_bytes);
        memcpy((byte *)frame->instance_mapped + frame->md5_palette_offset,
               vk_entity.md5_joints, md5_palette_bytes);
        frame->md5_instance_upload_bytes = md5_instance_bytes;
        frame->md5_palette_upload_bytes = md5_palette_bytes;
        VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_ENTITY,
                              md5_instance_bytes + md5_palette_bytes);
        VK_Entity_UpdateMd5DescriptorSets();
    }
#endif

    VK_Entity_BuildFramePush(fd, world_bsp, &vk_entity.frame_push);
    if (vk_entity.frame_weapon_active) {
        VK_Entity_BuildWeaponFramePush(fd, world_bsp, &vk_entity.frame_push_weapon);
    }

    // Deferred Vulkan command recording happens after R_RenderFrame returns.
    // Preserve the no-world refdef rectangle used by player-configuration
    // previews so their entity pass is rasterized into the authored menu
    // surface rather than centred across the whole swapchain behind the UI.
    if ((fd->rdflags & RDF_NOWORLDMODEL) && fd->width > 0 && fd->height > 0) {
        vk_entity.frame_view_rect.offset.x = fd->x;
        vk_entity.frame_view_rect.offset.y = fd->y;
        vk_entity.frame_view_rect.extent.width = (uint32_t)fd->width;
        vk_entity.frame_view_rect.extent.height = (uint32_t)fd->height;
        vk_entity.frame_uses_view_rect = true;
    }
    vk_entity.frame_active = true;
}

bool VK_Entity_IsNoWorldSubview(void)
{
    return vk_entity.frame_active && vk_entity.frame_uses_view_rect;
}

void VK_Entity_RecordUploads(VkCommandBuffer cmd)
{
    vk_entity_frame_buffer_t *frame = VK_Entity_CurrentFrameBuffer();
    if (!cmd || !vk_entity.initialized || !vk_entity.frame_active || !frame) {
        return;
    }

    VkBufferMemoryBarrier barriers[2] = { 0 };
    uint32_t barrier_count = 0;
    VkPipelineStageFlags destination_stages = 0;
    if ((frame->vertex_upload_bytes || frame->index_upload_bytes) &&
        frame->geometry_staging_buffer && frame->geometry_buffer) {
        VkBufferCopy copies[2] = { 0 };
        uint32_t copy_count = 0;
        size_t geometry_bytes = 0;
        if (frame->vertex_upload_bytes) {
            copies[copy_count++].size = frame->vertex_upload_bytes;
            geometry_bytes = frame->vertex_upload_bytes;
        }
        if (frame->index_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->geometry_index_offset,
                .dstOffset = frame->geometry_index_offset,
                .size = frame->index_upload_bytes,
            };
            geometry_bytes = frame->geometry_index_offset +
                             frame->index_upload_bytes;
        }
        vkCmdCopyBuffer(cmd, frame->geometry_staging_buffer,
                        frame->geometry_buffer, copy_count, copies);
        barriers[barrier_count++] = (VkBufferMemoryBarrier) {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                             VK_ACCESS_INDEX_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = frame->geometry_buffer,
            .size = geometry_bytes,
        };
        destination_stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    }
    if (frame->instance_buffer && frame->instance_staging_buffer) {
        VkBufferCopy copies[6] = { 0 };
        uint32_t copy_count = 0;
        size_t instance_bytes = 0;
        VkAccessFlags instance_access = 0;
        VkPipelineStageFlags instance_stages = 0;
        if (frame->md2_instance_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->md2_instance_offset,
                .dstOffset = frame->md2_instance_offset,
                .size = frame->md2_instance_upload_bytes,
            };
            instance_bytes = frame->md2_instance_offset +
                             frame->md2_instance_upload_bytes;
            instance_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            instance_stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
        if (frame->bmodel_instance_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->bmodel_instance_offset,
                .dstOffset = frame->bmodel_instance_offset,
                .size = frame->bmodel_instance_upload_bytes,
            };
            instance_bytes = frame->bmodel_instance_offset +
                             frame->bmodel_instance_upload_bytes;
            instance_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            instance_stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
        if (frame->particle_instance_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->particle_instance_offset,
                .dstOffset = frame->particle_instance_offset,
                .size = frame->particle_instance_upload_bytes,
            };
            instance_bytes = frame->particle_instance_offset +
                             frame->particle_instance_upload_bytes;
            instance_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            instance_stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
        if (frame->beam_instance_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->beam_instance_offset,
                .dstOffset = frame->beam_instance_offset,
                .size = frame->beam_instance_upload_bytes,
            };
            instance_bytes = frame->beam_instance_offset +
                             frame->beam_instance_upload_bytes;
            instance_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            instance_stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
#if USE_MD5
        if (frame->md5_instance_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->md5_instance_offset,
                .dstOffset = frame->md5_instance_offset,
                .size = frame->md5_instance_upload_bytes,
            };
            instance_bytes = frame->md5_instance_offset +
                             frame->md5_instance_upload_bytes;
            instance_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            instance_stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
        if (frame->md5_palette_upload_bytes) {
            copies[copy_count++] = (VkBufferCopy) {
                .srcOffset = frame->md5_palette_offset,
                .dstOffset = frame->md5_palette_offset,
                .size = frame->md5_palette_upload_bytes,
            };
            instance_bytes = frame->md5_palette_offset +
                             frame->md5_palette_upload_bytes;
            instance_access |= VK_ACCESS_SHADER_READ_BIT;
            instance_stages |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
        }
#endif
        if (copy_count) {
            vkCmdCopyBuffer(cmd, frame->instance_staging_buffer,
                            frame->instance_buffer, copy_count, copies);
            barriers[barrier_count++] = (VkBufferMemoryBarrier) {
                .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = instance_access,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer = frame->instance_buffer,
                .size = instance_bytes,
            };
            destination_stages |= instance_stages;
        }
    }
    if (barrier_count) {
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             destination_stages, 0,
                             0, NULL, barrier_count, barriers, 0, NULL);
    }
}

void VK_Entity_ResetFlareQueries(VkCommandBuffer cmd)
{
    VkQueryPool pool = VK_Entity_CurrentFlareQueryPool(NULL);
    if (!cmd || !vk_entity.initialized || !vk_entity.frame_active ||
        !vk_entity.frame_has_flare_queries || !pool) {
        return;
    }

    uint32_t first = 0;
    while (first < MAX_EDICTS) {
        while (first < MAX_EDICTS &&
               !vk_entity.flare_queries_scheduled[first]) {
            first++;
        }
        if (first >= MAX_EDICTS) {
            break;
        }

        uint32_t end = first + 1;
        while (end < MAX_EDICTS &&
               vk_entity.flare_queries_scheduled[end]) {
            end++;
        }
        vkCmdResetQueryPool(cmd, pool, first, end - first);
        first = end;
    }
}

static bool VK_Entity_BatchMatchesRecordPhase(const vk_batch_t *batch,
                                              vk_entity_record_phase_t phase)
{
    if (!batch || batch->submit_phase == VK_ENTITY_SUBMIT_REFLECT_ONLY) {
        return false;
    }
    if (phase == VK_ENTITY_RECORD_ALL) {
        return true;
    }
    if (phase == VK_ENTITY_RECORD_OPAQUE_ONLY) {
        return batch->submit_phase == VK_ENTITY_SUBMIT_OPAQUE;
    }
    if (phase == VK_ENTITY_RECORD_ALPHA_BACK) {
        return batch->submit_phase == VK_ENTITY_SUBMIT_ALPHA_BACK;
    }
    if (phase == VK_ENTITY_RECORD_BEFORE_LIQUID) {
        return batch->submit_phase == VK_ENTITY_SUBMIT_OPAQUE ||
               batch->submit_phase == VK_ENTITY_SUBMIT_ALPHA_BACK;
    }
    if (phase == VK_ENTITY_RECORD_POST_LIQUID) {
        return batch->submit_phase == VK_ENTITY_SUBMIT_POST_LIQUID;
    }
    return batch->submit_phase == VK_ENTITY_SUBMIT_ALPHA_FRONT;
}

static uint32_t VK_Entity_BatchVertexFlags(const vk_batch_t *batch)
{
    if (!batch) {
        return 0;
    }
    if (batch->gpu_md2 || batch->gpu_bmodel || batch->gpu_particle ||
        batch->gpu_beam) {
        return batch->vertex_flags;
    }
#if USE_MD5
    if (batch->gpu_md5) {
        return batch->vertex_flags;
    }
#endif
    return batch->first_vertex < vk_entity.vertex_count
        ? vk_entity.vertices[batch->first_vertex].flags : 0;
}

static void VK_Entity_BindDynamicBuffers(VkCommandBuffer cmd,
                                         const vk_entity_frame_buffer_t *frame)
{
    if (!cmd || !frame || !frame->geometry_buffer) {
        return;
    }
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &frame->geometry_buffer, &offset);
    if (frame->geometry_index_capacity) {
        vkCmdBindIndexBuffer(cmd, frame->geometry_buffer,
                             frame->geometry_index_offset,
                             VK_INDEX_TYPE_UINT16);
    }
}

static bool VK_Entity_BindGpuMd2Batch(VkCommandBuffer cmd,
                                      const vk_entity_frame_buffer_t *frame,
                                      const vk_batch_t *batch)
{
    if (!cmd || !frame || !frame->instance_buffer || !batch ||
        !batch->gpu_md2 || !batch->gpu_md2_model) {
        return false;
    }
    const vk_md2_t *md2 = batch->gpu_md2_model;
    if (!md2->gpu_ready || !md2->gpu_frame_buffer || !md2->gpu_uv_buffer ||
        !md2->gpu_index_buffer || batch->gpu_md2_frame >= md2->num_frames ||
        batch->gpu_md2_oldframe >= md2->num_frames ||
        batch->first_instance > vk_entity.md2_instance_count ||
        batch->instance_count >
            vk_entity.md2_instance_count - batch->first_instance) {
        return false;
    }

    size_t frame_bytes = 0;
    size_t frame_offset = 0;
    size_t oldframe_offset = 0;
    if (!VK_Entity_ArrayBytes(md2->num_vertices,
                              sizeof(vk_md2_gpu_frame_vertex_t),
                              &frame_bytes, "GPU MD2 frame stride") ||
        !VK_Entity_ArrayBytes(batch->gpu_md2_frame, frame_bytes,
                              &frame_offset, "GPU MD2 frame offset") ||
        !VK_Entity_ArrayBytes(batch->gpu_md2_oldframe, frame_bytes,
                              &oldframe_offset, "GPU MD2 old-frame offset")) {
        return false;
    }

    const VkBuffer buffers[4] = {
        md2->gpu_frame_buffer,
        md2->gpu_frame_buffer,
        md2->gpu_uv_buffer,
        frame->instance_buffer,
    };
    const VkDeviceSize offsets[4] = {
        frame_offset,
        oldframe_offset,
        0,
        frame->md2_instance_offset,
    };
    vkCmdBindVertexBuffers(cmd, 0, q_countof(buffers), buffers, offsets);
    vkCmdBindIndexBuffer(cmd, md2->gpu_index_buffer, 0, VK_INDEX_TYPE_UINT16);
    return true;
}

static bool VK_Entity_BindGpuBmodelBatch(
    VkCommandBuffer cmd, const vk_entity_frame_buffer_t *frame,
    const vk_batch_t *batch)
{
    if (!cmd || !frame || !batch || !batch->gpu_bmodel ||
        !vk_entity.bmodel_gpu_ready || !vk_entity.bmodel_gpu_vertex_buffer ||
        !frame->instance_buffer ||
        batch->first_vertex > vk_entity.bmodel_gpu_vertex_count ||
        batch->vertex_count >
            vk_entity.bmodel_gpu_vertex_count - batch->first_vertex ||
        batch->first_instance >= vk_entity.bmodel_instance_count ||
        batch->instance_count >
            vk_entity.bmodel_instance_count - batch->first_instance) {
        return false;
    }
    const VkBuffer buffers[2] = {
        vk_entity.bmodel_gpu_vertex_buffer,
        frame->instance_buffer,
    };
    const VkDeviceSize offsets[2] = { 0, frame->bmodel_instance_offset };
    vkCmdBindVertexBuffers(cmd, 0, q_countof(buffers), buffers, offsets);
    return true;
}

static bool VK_Entity_BindGpuParticleBatch(
    VkCommandBuffer cmd, const vk_entity_frame_buffer_t *frame,
    const vk_batch_t *batch)
{
    if (!cmd || !frame || !batch || !batch->gpu_particle ||
        !frame->instance_buffer || !frame->particle_instance_capacity ||
        batch->first_instance >= vk_entity.particle_instance_count ||
        batch->instance_count >
            vk_entity.particle_instance_count - batch->first_instance) {
        return false;
    }
    const VkDeviceSize offset = frame->particle_instance_offset;
    vkCmdBindVertexBuffers(cmd, 0, 1, &frame->instance_buffer, &offset);
    return true;
}

static bool VK_Entity_BindGpuBeamBatch(
    VkCommandBuffer cmd, const vk_entity_frame_buffer_t *frame,
    const vk_batch_t *batch)
{
    if (!cmd || !frame || !batch || !batch->gpu_beam ||
        !frame->instance_buffer || !frame->beam_instance_capacity ||
        batch->first_instance >= vk_entity.beam_instance_count ||
        batch->instance_count >
            vk_entity.beam_instance_count - batch->first_instance) {
        return false;
    }
    const VkDeviceSize offset = frame->beam_instance_offset;
    vkCmdBindVertexBuffers(cmd, 0, 1, &frame->instance_buffer, &offset);
    return true;
}

static inline bool VK_Entity_BmodelBindingCacheEnabled(void)
{
    return !vk_bmodel_binding_cache || vk_bmodel_binding_cache->integer;
}

#if USE_MD5
static bool VK_Entity_BindGpuMd5Batch(VkCommandBuffer cmd,
                                      const vk_entity_frame_buffer_t *frame,
                                      const vk_batch_t *batch,
                                      bool *md5_set_bound)
{
    if (!cmd || !frame || !batch || !batch->gpu_md5 ||
        !batch->gpu_md5_mesh || !frame->instance_buffer ||
        !frame->md5_palette_capacity || !vk_entity.gpu_md5_weight_buffer ||
        !vk_entity.ctx ||
        vk_entity.ctx->current_frame >= VK_MAX_FRAMES_IN_FLIGHT) {
        return false;
    }
    const vk_md5_mesh_t *mesh = batch->gpu_md5_mesh;
    const VkDescriptorSet md5_set =
        vk_entity.gpu_md5_descriptor_sets[vk_entity.ctx->current_frame];
    if (!mesh->gpu_ready || !mesh->gpu_vertex_buffer ||
        !mesh->gpu_index_buffer || !md5_set ||
        frame->md5_bound_weight_buffer != vk_entity.gpu_md5_weight_buffer ||
        batch->first_instance > vk_entity.md5_instance_count ||
        batch->instance_count >
            vk_entity.md5_instance_count - batch->first_instance) {
        return false;
    }
    const VkBuffer buffers[2] = {
        mesh->gpu_vertex_buffer,
        frame->instance_buffer,
    };
    const VkDeviceSize offsets[2] = { 0, frame->md5_instance_offset };
    vkCmdBindVertexBuffers(cmd, 0, q_countof(buffers), buffers, offsets);
    vkCmdBindIndexBuffer(cmd, mesh->gpu_index_buffer, 0, VK_INDEX_TYPE_UINT16);
    if (!md5_set_bound || !*md5_set_bound) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_entity.pipeline_layout, 3, 1, &md5_set, 0,
                                NULL);
        if (md5_set_bound) {
            *md5_set_bound = true;
        }
    }
    return true;
}
#endif

static void VK_Entity_DrawBatch(VkCommandBuffer cmd, const vk_batch_t *batch)
{
    if (!cmd || !batch) {
        return;
    }
    if (batch->indexed) {
        if (batch->gpu_md2
#if USE_MD5
            || batch->gpu_md5
#endif
            ) {
            vkCmdDrawIndexed(cmd, batch->index_count, batch->instance_count,
                             0, 0, batch->first_instance);
        } else {
            vkCmdDrawIndexed(cmd, batch->index_count, 1, batch->first_index,
                             (int32_t)batch->first_vertex, 0);
        }
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_ENTITY,
                            (batch->gpu_md2
#if USE_MD5
                             || batch->gpu_md5
#endif
                             )
                                ? (uint32_t)min((uint64_t)UINT32_MAX,
                                                (uint64_t)batch->vertex_count *
                                                    batch->instance_count)
                                : batch->vertex_count,
                            (batch->gpu_md2
#if USE_MD5
                             || batch->gpu_md5
#endif
                             )
                                ? (uint32_t)min((uint64_t)UINT32_MAX,
                                                (uint64_t)batch->index_count *
                                                    batch->instance_count)
                                : batch->index_count);
#if USE_MD5
        if (batch->gpu_md5) {
            VK_Debug_RecordEntityGpuMd5Draw(batch->instance_count);
        }
#endif
    } else {
        const bool instanced = batch->gpu_bmodel || batch->gpu_particle ||
            batch->gpu_beam;
        vkCmdDraw(cmd, batch->vertex_count,
                  instanced ? batch->instance_count : 1,
                  batch->first_vertex,
                  instanced ? batch->first_instance : 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_ENTITY,
                            instanced
                                ? (uint32_t)min((uint64_t)UINT32_MAX,
                                                (uint64_t)batch->vertex_count *
                                                    batch->instance_count)
                                : batch->vertex_count,
                            0);
    }
}

// Replay only the ordinary alias silhouette after opaque model work, matching
// OpenGL's draw_celshading() ordering. The black fragment module ignores the
// skin, lightmap, and shadow receivers; descriptors and GPU-resident model
// buffers are still reused directly from the normal submission path.
static void VK_Entity_RecordCelShadingPass(
    VkCommandBuffer cmd, const vk_entity_frame_buffer_t *frame,
    vk_entity_record_phase_t phase, bool depth_hack,
    bool *dynamic_buffers_bound)
{
    if (!cmd || !frame || !vk_celshading || vk_celshading->value <= 0.0f) {
        return;
    }

    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    float last_line_width = -1.0f;
    bool using_weapon_push = false;
#if USE_MD5
    bool md5_set_bound = false;
#endif

    for (uint32_t i = 0; i < vk_entity.batch_count; i++) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        const uint32_t vertex_flags = VK_Entity_BatchVertexFlags(batch);
        if (!VK_Entity_BatchMatchesRecordPhase(batch, phase) ||
            !batch->vertex_count || !batch->set ||
            batch->depth_hack != depth_hack || batch->alpha ||
            batch->additive || batch->flare || batch->occlusion ||
            batch->gpu_bmodel ||
            batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
            (vertex_flags & VK_ENTITY_VERTEX_CELSHADING) == 0 ||
            // The OpenGL cel replay follows the base item-colorize mesh, not
            // the separate luminance tint overlay.
            ((vertex_flags & (VK_ENTITY_VERTEX_ITEM_COLORIZE |
                              VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE)) ==
             VK_ENTITY_VERTEX_ITEM_COLORIZE) ||
            batch->cel_line_width <= 0.0f) {
            continue;
        }

        if (batch->gpu_md2) {
            if (!VK_Entity_BindGpuMd2Batch(cmd, frame, batch)) {
                continue;
            }
            if (dynamic_buffers_bound) {
                *dynamic_buffers_bound = false;
            }
#if USE_MD5
        } else if (batch->gpu_md5) {
            if (!VK_Entity_BindGpuMd5Batch(cmd, frame, batch, &md5_set_bound)) {
                continue;
            }
            if (dynamic_buffers_bound) {
                *dynamic_buffers_bound = false;
            }
#endif
        } else if (!dynamic_buffers_bound || !*dynamic_buffers_bound) {
            VK_Entity_BindDynamicBuffers(cmd, frame);
            if (dynamic_buffers_bound) {
                *dynamic_buffers_bound = true;
            }
        }

        const bool use_weapon_push =
            batch->weapon_model && vk_entity.frame_weapon_active;
        if (use_weapon_push != using_weapon_push) {
            const renderer_particle_push_t *push = use_weapon_push
                ? &vk_entity.frame_push_weapon : &vk_entity.frame_push;
            vkCmdPushConstants(cmd, vk_entity.pipeline_layout,
                               VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(*push),
                               push);
            using_weapon_push = use_weapon_push;
        }

        VkPipeline target_pipeline = batch->gpu_md2
            ? vk_entity.pipeline_gpu_md2_celshading
#if USE_MD5
            : batch->gpu_md5 ? vk_entity.pipeline_gpu_md5_celshading
#endif
            : vk_entity.pipeline_celshading;
        target_pipeline = VK_SelectScenePipeline(vk_entity.ctx,
                                                 target_pipeline);
        if (!target_pipeline) {
            continue;
        }
        if (target_pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              target_pipeline);
            bound_pipeline = target_pipeline;
            last_set = VK_NULL_HANDLE;
        }
        if (batch->cel_line_width != last_line_width) {
            vkCmdSetLineWidth(cmd, batch->cel_line_width);
            last_line_width = batch->cel_line_width;
        }
        if (batch->set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_entity.pipeline_layout,
                                    0, 1, &batch->set, 0, NULL);
            last_set = batch->set;
        }
        VK_Entity_DrawBatch(cmd, batch);
    }

    if (using_weapon_push) {
        vkCmdPushConstants(cmd, vk_entity.pipeline_layout,
                           VK_SHADER_STAGE_VERTEX_BIT, 0,
                           sizeof(vk_entity.frame_push),
                           &vk_entity.frame_push);
    }
}

static void VK_Entity_RecordPhase(VkCommandBuffer cmd, const VkExtent2D *extent,
                                  vk_entity_record_phase_t phase)
{
    if (!VK_Entity_HasRecordPhase(phase)) {
        return;
    }

    vk_entity_frame_buffer_t *frame = VK_Entity_CurrentFrameBuffer();
    if (!vk_entity.initialized || !vk_entity.swapchain_ready ||
        !vk_entity.pipeline_opaque || !vk_entity.pipeline_opaque_no_depth_write ||
        !vk_entity.pipeline_alpha || !vk_entity.pipeline_alpha_depth_write ||
        !vk_entity.pipeline_additive || !vk_entity.pipeline_flare ||
        !vk_entity.pipeline_occlusion || !VK_Entity_CurrentFlareQueryPool(NULL) ||
        !vk_entity.pipeline_depthhack_opaque ||
        !vk_entity.pipeline_depthhack_opaque_no_depth_write ||
        !vk_entity.pipeline_depthhack_alpha ||
        !vk_entity.pipeline_depthhack_alpha_depth_write ||
        !vk_entity.pipeline_depthhack_additive ||
        (vk_entity.stencil_available &&
         (!vk_entity.pipeline_outline_los_mask ||
          !vk_entity.pipeline_outline_los_shell ||
          !vk_entity.pipeline_outline_xray_mask ||
          !vk_entity.pipeline_outline_xray_shell_vis ||
          !vk_entity.pipeline_outline_xray_shell_occ)) ||
        !vk_entity.frame_active || !vk_entity.batch_count ||
        (!vk_entity.vertex_count && !vk_entity.md2_instance_count &&
         !vk_entity.bmodel_instance_count && !vk_entity.particle_instance_count &&
         !vk_entity.beam_instance_count
#if USE_MD5
         && !vk_entity.md5_instance_count
#endif
         ) || !frame ||
        ((vk_entity.vertex_count || vk_entity.index_count) &&
         !frame->geometry_buffer) ||
        ((vk_entity.md2_instance_count || vk_entity.bmodel_instance_count ||
          vk_entity.particle_instance_count || vk_entity.beam_instance_count) &&
         !frame->instance_buffer) ||
#if USE_MD5
        (vk_entity.md5_instance_count &&
         (!frame->instance_buffer || !frame->md5_palette_capacity)) ||
#endif
        !extent) {
        return;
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

    if (vk_entity.frame_uses_view_rect) {
        int64_t left = vk_entity.frame_view_rect.offset.x;
        int64_t top = vk_entity.frame_view_rect.offset.y;
        int64_t right = left + (int64_t)vk_entity.frame_view_rect.extent.width;
        int64_t bottom = top + (int64_t)vk_entity.frame_view_rect.extent.height;

        if (vk_entity.ctx &&
            vk_entity.ctx->swapchain.extent.width > 0 &&
            vk_entity.ctx->swapchain.extent.height > 0 &&
            (extent->width != vk_entity.ctx->swapchain.extent.width ||
             extent->height != vk_entity.ctx->swapchain.extent.height)) {
            const double sx = (double)extent->width /
                              (double)vk_entity.ctx->swapchain.extent.width;
            const double sy = (double)extent->height /
                              (double)vk_entity.ctx->swapchain.extent.height;
            left = (int64_t)llround((double)left * sx);
            right = (int64_t)llround((double)right * sx);
            top = (int64_t)llround((double)top * sy);
            bottom = (int64_t)llround((double)bottom * sy);
        }

        left = Q_clip(left, 0, (int64_t)extent->width);
        top = Q_clip(top, 0, (int64_t)extent->height);
        right = Q_clip(right, left, (int64_t)extent->width);
        bottom = Q_clip(bottom, top, (int64_t)extent->height);

        if (right <= left || bottom <= top) {
            return;
        }

        scissor.offset.x = (int32_t)left;
        scissor.offset.y = (int32_t)top;
        scissor.extent.width = (uint32_t)(right - left);
        scissor.extent.height = (uint32_t)(bottom - top);
        viewport.x = (float)left;
        viewport.y = (float)bottom;
        viewport.width = (float)(right - left);
        viewport.height = -(float)(bottom - top);
    }

    VkDescriptorSet lightmap_set = VK_World_GetLightmapDescriptorSet();
    if (!lightmap_set) {
        lightmap_set = vk_entity.white_set;
    }
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!lightmap_set || !shadow_set) {
        return;
    }

    bool dynamic_buffers_bound = false;
    bool bmodel_buffers_bound = false;
    bool particle_buffers_bound = false;
    bool beam_buffers_bound = false;
    const vk_md2_t *bound_md2_model = NULL;
    uint32_t bound_md2_frame = UINT32_MAX;
    uint32_t bound_md2_oldframe = UINT32_MAX;
#if USE_MD5
    bool md5_set_bound = false;
    const vk_md5_mesh_t *bound_md5_mesh = NULL;
#endif
    if (vk_entity.vertex_count) {
        VK_Entity_BindDynamicBuffers(cmd, frame);
        dynamic_buffers_bound = true;
    }
    vkCmdPushConstants(cmd, vk_entity.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(vk_entity.frame_push), &vk_entity.frame_push);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout,
                            1, 1, &lightmap_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout,
                            2, 1, &shadow_set, 0, NULL);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    // This UBO-derived state is current for the refdef being recorded.  The
    // no-fog inline-BSP fragment module is valid only when global and height
    // fog are both inactive; a runtime fog transition simply binds the
    // existing fog-aware fast pipeline on the next frame.
    const int shadow_spec = VK_Shadow_ActiveFilterSpec();
    const bool surface_fog_active = VK_Shadow_HasActiveSurfaceFog();
    const bool bmodel_fast_lit_no_fog_enabled =
        (!vk_bmodel_fast_lit_no_fog || vk_bmodel_fast_lit_no_fog->integer) &&
        !surface_fog_active;
    const bool bmodel_texture_replace_enabled =
        !vk_bmodel_texture_replace || vk_bmodel_texture_replace->integer;
    const bool bmodel_texture_replace_no_fog_enabled =
        bmodel_texture_replace_enabled && !surface_fog_active;
    const uint8_t record_pass_mask = VK_Entity_RecordPassMask(phase);

    /* PERF-09: Single-pass O(B) bucket classification replacing 12+ linear
       rescans over vk_entity.batches[]. Each bucket preserves exact FIFO batch
       order using an intrusive next-index array (stack fast path <= 1024). */
    enum {
        VK_ENT_BKT_NORM_0 = 0,
        VK_ENT_BKT_NORM_1 = 1,
        VK_ENT_BKT_NORM_2 = 2,
        VK_ENT_BKT_NORM_3 = 3,
        VK_ENT_BKT_DH_0   = 4,
        VK_ENT_BKT_DH_1   = 5,
        VK_ENT_BKT_DH_2   = 6,
        VK_ENT_BKT_DH_3   = 7,
        VK_ENT_BKT_OUTLINE = 8,
        VK_ENT_BKT_OCC     = 9,
        VK_ENT_BKT_FLARE   = 10,
        VK_ENT_BKT_COUNT   = 11
    };
    int32_t bkt_head[VK_ENT_BKT_COUNT];
    int32_t bkt_tail[VK_ENT_BKT_COUNT];
    for (int b = 0; b < VK_ENT_BKT_COUNT; ++b) {
        bkt_head[b] = -1;
        bkt_tail[b] = -1;
    }
    int32_t stack_next[1024];
    int32_t *heap_next = NULL;
    int32_t *next_idx = stack_next;
    if (vk_entity.batch_count > q_countof(stack_next)) {
        heap_next = malloc((size_t)vk_entity.batch_count * sizeof(*heap_next));
        if (!heap_next) {
            return;
        }
        next_idx = heap_next;
    }

    for (uint32_t i = 0; i < vk_entity.batch_count; ++i) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        next_idx[i] = -1;
        if (!VK_Entity_BatchMatchesRecordPhase(batch, phase) ||
            !batch->vertex_count || !batch->set) {
            continue;
        }
        int bkt = -1;
        if (batch->outline_stage != VK_ENTITY_OUTLINE_NONE) {
            bkt = VK_ENT_BKT_OUTLINE;
        } else if (batch->occlusion) {
            if (batch->query_index < MAX_EDICTS) {
                bkt = VK_ENT_BKT_OCC;
            }
        } else if (batch->flare) {
            bkt = VK_ENT_BKT_FLARE;
        } else {
            int subpass = 0;
            if (batch->alpha) {
                uint32_t vf = VK_Entity_BatchVertexFlags(batch);
                subpass = (vf & VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE) ? 1 :
                          (vf & VK_ENTITY_VERTEX_ITEM_COLORIZE) ? 2 : 3;
            }
            bkt = (batch->depth_hack ? VK_ENT_BKT_DH_0 : VK_ENT_BKT_NORM_0) + subpass;
        }
        if (bkt >= 0) {
            if (bkt_tail[bkt] >= 0) {
                next_idx[bkt_tail[bkt]] = (int32_t)i;
            } else {
                bkt_head[bkt] = (int32_t)i;
            }
            bkt_tail[bkt] = (int32_t)i;
        }
    }

    // Match GL's effective entity ordering: opaque model work, any translucent
    // item base, the item's colorize overlay, then general translucent/additive
    // entities such as the separately submitted rim.
    for (int pass = 0; pass < 4; pass++) {
        if ((record_pass_mask & BIT(pass)) == 0) {
            continue;
        }
        const int32_t head = bkt_head[VK_ENT_BKT_NORM_0 + pass];
        if (head < 0) {
            continue;
        }
        bool alpha = pass != 0;
        VkPipeline bound_pipeline = VK_NULL_HANDLE;
        VkDescriptorSet last_set = VK_NULL_HANDLE;
        bool depth_bias_set = false;
        float last_bias_const = 0.0f;
        float last_bias_slope = 0.0f;

        for (int32_t bi = head; bi >= 0; bi = next_idx[bi]) {
            const vk_batch_t *batch = &vk_entity.batches[(uint32_t)bi];
            uint32_t vertex_flags = VK_Entity_BatchVertexFlags(batch);

            if (batch->gpu_md2) {
                if (bound_md2_model != batch->gpu_md2_model ||
                    bound_md2_frame != batch->gpu_md2_frame ||
                    bound_md2_oldframe != batch->gpu_md2_oldframe) {
                    if (!VK_Entity_BindGpuMd2Batch(cmd, frame, batch)) {
                        continue;
                    }
                    bound_md2_model = batch->gpu_md2_model;
                    bound_md2_frame = batch->gpu_md2_frame;
                    bound_md2_oldframe = batch->gpu_md2_oldframe;
                } else if (batch->first_instance > vk_entity.md2_instance_count ||
                           batch->instance_count >
                               vk_entity.md2_instance_count - batch->first_instance) {
                    continue;
                }
                dynamic_buffers_bound = false;
                bmodel_buffers_bound = false;
                particle_buffers_bound = false;
                beam_buffers_bound = false;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
            } else if (batch->gpu_bmodel) {
                if (!bmodel_buffers_bound ||
                    !VK_Entity_BmodelBindingCacheEnabled()) {
                    if (!VK_Entity_BindGpuBmodelBatch(cmd, frame, batch)) {
                        continue;
                    }
                    VK_Debug_RecordEntityBmodelBinding();
                } else if (batch->first_vertex > vk_entity.bmodel_gpu_vertex_count ||
                           batch->vertex_count >
                               vk_entity.bmodel_gpu_vertex_count - batch->first_vertex ||
                           batch->first_instance >= vk_entity.bmodel_instance_count ||
                           batch->instance_count >
                               vk_entity.bmodel_instance_count - batch->first_instance) {
                    continue;
                }
                dynamic_buffers_bound = false;
                bmodel_buffers_bound = true;
                particle_buffers_bound = false;
                beam_buffers_bound = false;
                bound_md2_model = NULL;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
            } else if (batch->gpu_particle) {
                if (!particle_buffers_bound) {
                    if (!VK_Entity_BindGpuParticleBatch(cmd, frame, batch)) {
                        continue;
                    }
                    particle_buffers_bound = true;
                } else if (batch->first_instance >= vk_entity.particle_instance_count ||
                           batch->instance_count >
                               vk_entity.particle_instance_count - batch->first_instance) {
                    continue;
                }
                dynamic_buffers_bound = false;
                bmodel_buffers_bound = false;
                beam_buffers_bound = false;
                bound_md2_model = NULL;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
            } else if (batch->gpu_beam) {
                if (!beam_buffers_bound) {
                    if (!VK_Entity_BindGpuBeamBatch(cmd, frame, batch)) {
                        continue;
                    }
                    beam_buffers_bound = true;
                } else if (batch->first_instance >= vk_entity.beam_instance_count ||
                           batch->instance_count >
                               vk_entity.beam_instance_count - batch->first_instance) {
                    continue;
                }
                dynamic_buffers_bound = false;
                bmodel_buffers_bound = false;
                particle_buffers_bound = false;
                bound_md2_model = NULL;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
#if USE_MD5
            } else if (batch->gpu_md5) {
                if (bound_md5_mesh != batch->gpu_md5_mesh || !md5_set_bound) {
                    if (!VK_Entity_BindGpuMd5Batch(cmd, frame, batch,
                                                   &md5_set_bound)) {
                        continue;
                    }
                    bound_md5_mesh = batch->gpu_md5_mesh;
                } else if (batch->first_instance > vk_entity.md5_instance_count ||
                           batch->instance_count >
                               vk_entity.md5_instance_count - batch->first_instance) {
                    continue;
                }
                dynamic_buffers_bound = false;
                bmodel_buffers_bound = false;
                particle_buffers_bound = false;
                beam_buffers_bound = false;
                bound_md2_model = NULL;
#endif
            } else if (!dynamic_buffers_bound) {
                VK_Entity_BindDynamicBuffers(cmd, frame);
                dynamic_buffers_bound = true;
                bmodel_buffers_bound = false;
                particle_buffers_bound = false;
                beam_buffers_bound = false;
                bound_md2_model = NULL;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
            }

            VkPipeline target_pipeline;
            if (batch->gpu_md2) {
                const VkPipeline md2_opaque =
                    (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
                     vk_entity.pipeline_gpu_md2_opaque_spec[shadow_spec])
                    ? vk_entity.pipeline_gpu_md2_opaque_spec[shadow_spec]
                    : vk_entity.pipeline_gpu_md2_opaque;
                target_pipeline = (batch->planar_shadow &&
                                   vk_entity.stencil_available &&
                                   vk_entity.pipeline_gpu_md2_planar_shadow)
                    ? vk_entity.pipeline_gpu_md2_planar_shadow
                    : batch->additive
                    ? vk_entity.pipeline_gpu_md2_additive
                    : alpha ? vk_entity.pipeline_gpu_md2_alpha
                            : md2_opaque;
            } else if (batch->gpu_bmodel) {
                const VkPipeline bmodel_opaque =
                    (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
                     vk_entity.pipeline_gpu_bmodel_opaque_spec[shadow_spec])
                    ? vk_entity.pipeline_gpu_bmodel_opaque_spec[shadow_spec]
                    : vk_entity.pipeline_gpu_bmodel_opaque;
                const bool fast_lit =
                    (vertex_flags & VK_ENTITY_VERTEX_GPU_BMODEL_FAST_LIT) != 0 &&
                    vk_entity.pipeline_gpu_bmodel_fast_lit_opaque;
                const bool fast_lit_no_fog = fast_lit &&
                    bmodel_fast_lit_no_fog_enabled &&
                    vk_entity.pipeline_gpu_bmodel_fast_lit_no_fog_opaque;
                const bool texture_replace =
                    (vertex_flags & VK_ENTITY_VERTEX_GPU_BMODEL_TEXTURE_REPLACE) != 0 &&
                    bmodel_texture_replace_enabled &&
                    vk_entity.pipeline_gpu_bmodel_texture_replace_opaque;
                const bool texture_replace_no_fog = texture_replace &&
                    bmodel_texture_replace_no_fog_enabled &&
                    vk_entity.pipeline_gpu_bmodel_texture_replace_no_fog_opaque;
                const bool bmodel_alphatest =
                    !alpha && (vertex_flags & VK_ENTITY_VERTEX_ALPHATEST) != 0 &&
                    vk_entity.pipeline_gpu_bmodel_alphatest != VK_NULL_HANDLE;
                target_pipeline = bmodel_alphatest
                    ? vk_entity.pipeline_gpu_bmodel_alphatest
                    : fast_lit_no_fog
                    ? vk_entity.pipeline_gpu_bmodel_fast_lit_no_fog_opaque
                    : fast_lit
                    ? vk_entity.pipeline_gpu_bmodel_fast_lit_opaque
                    : texture_replace_no_fog
                    ? vk_entity.pipeline_gpu_bmodel_texture_replace_no_fog_opaque
                    : texture_replace
                    ? vk_entity.pipeline_gpu_bmodel_texture_replace_opaque
                    : batch->additive ? vk_entity.pipeline_gpu_bmodel_additive
                    : alpha ? vk_entity.pipeline_gpu_bmodel_alpha
                            : bmodel_opaque;
                if (fast_lit) {
                    VK_Debug_RecordFastLitDraw(VK_DEBUG_DOMAIN_ENTITY);
                }
                if (fast_lit_no_fog) {
                    VK_Debug_RecordEntityFastLitNoFogDraw();
                }
                if (texture_replace) {
                    VK_Debug_RecordEntityTextureReplaceDraw(
                        texture_replace_no_fog);
                }
            } else if (batch->gpu_particle) {
                target_pipeline = batch->additive
                    ? vk_entity.pipeline_gpu_particle_additive
                    : vk_entity.pipeline_gpu_particle_alpha;
            } else if (batch->gpu_beam) {
                target_pipeline = vk_entity.pipeline_gpu_beam_alpha;
#if USE_MD5
            } else if (batch->gpu_md5) {
                const VkPipeline md5_opaque =
                    (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
                     vk_entity.pipeline_gpu_md5_opaque_spec[shadow_spec])
                    ? vk_entity.pipeline_gpu_md5_opaque_spec[shadow_spec]
                    : vk_entity.pipeline_gpu_md5_opaque;
                target_pipeline = (batch->planar_shadow &&
                                   vk_entity.stencil_available &&
                                   vk_entity.pipeline_gpu_md5_planar_shadow)
                    ? vk_entity.pipeline_gpu_md5_planar_shadow
                    : batch->additive
                    ? vk_entity.pipeline_gpu_md5_additive
                    : alpha ? vk_entity.pipeline_gpu_md5_alpha
                            : md5_opaque;
#endif
            } else {
                const VkPipeline dyn_opaque =
                    (shadow_spec >= 0 && shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
                     vk_entity.pipeline_opaque_spec[shadow_spec])
                    ? vk_entity.pipeline_opaque_spec[shadow_spec]
                    : vk_entity.pipeline_opaque;
                target_pipeline = (batch->planar_shadow &&
                                   vk_entity.stencil_available &&
                                   vk_entity.pipeline_planar_shadow)
                    ? vk_entity.pipeline_planar_shadow
                    : batch->additive ? vk_entity.pipeline_additive
                    : batch->mod2x ? vk_entity.pipeline_mod2x
                    : batch->cutout ? vk_entity.pipeline_cutout
                    : batch->no_depth_write
                        ? vk_entity.pipeline_opaque_no_depth_write
                    : batch->alpha_depth_write
                        ? vk_entity.pipeline_alpha_depth_write
                    : alpha ? vk_entity.pipeline_alpha
                    : ((vertex_flags & VK_ENTITY_VERTEX_ALPHATEST) != 0 &&
                       vk_entity.pipeline_opaque_alphatest)
                        ? vk_entity.pipeline_opaque_alphatest
                            : dyn_opaque;
            }
            target_pipeline = VK_SelectScenePipeline(vk_entity.ctx,
                                                     target_pipeline);
            if (!target_pipeline) {
                continue;
            }
            if (bound_pipeline != target_pipeline) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipeline);
                bound_pipeline = target_pipeline;
                last_set = VK_NULL_HANDLE;
            }
            if (batch->gpu_bmodel) {
                const bool zfix_on = vk_zfix && vk_zfix->integer;
                const float bias_const = zfix_on
                    ? (-1.0f - (float)(batch->first_instance & 3u) * 0.5f) : 0.0f;
                const float bias_slope = zfix_on ? -1.0f : 0.0f;
                if (!depth_bias_set || bias_const != last_bias_const ||
                    bias_slope != last_bias_slope) {
                    vkCmdSetDepthBias(cmd, bias_const, 0.0f, bias_slope);
                    depth_bias_set = true;
                    last_bias_const = bias_const;
                    last_bias_slope = bias_slope;
                }
            }

            if (batch->set != last_set) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_entity.pipeline_layout,
                                        0, 1, &batch->set, 0, NULL);
                last_set = batch->set;
            }

            VK_Entity_DrawBatch(cmd, batch);
        }

        if (pass == 0) {
            VK_Entity_RecordCelShadingPass(cmd, frame, phase, false,
                                           &dynamic_buffers_bound);
            // The replay may leave an alias GPU buffer bound; later alpha
            // batches must restore the transient stream before drawing.
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
            particle_buffers_bound = false;
            beam_buffers_bound = false;
            bound_md2_model = NULL;
#if USE_MD5
            bound_md5_mesh = NULL;
#endif
        }
    }

    if (vk_entity.frame_has_depth_hack_batches &&
        (bkt_head[VK_ENT_BKT_DH_0] >= 0 || bkt_head[VK_ENT_BKT_DH_1] >= 0 ||
         bkt_head[VK_ENT_BKT_DH_2] >= 0 || bkt_head[VK_ENT_BKT_DH_3] >= 0)) {
        VkPipeline bound_pipeline = VK_NULL_HANDLE;
        VkDescriptorSet last_set = VK_NULL_HANDLE;
        bool using_weapon_push = false;
        VkViewport depthhack_viewport = viewport;

        depthhack_viewport.maxDepth = 0.25f;
        vkCmdSetViewport(cmd, 0, 1, &depthhack_viewport);

        for (int pass = 0; pass < 4; pass++) {
            const int32_t head = bkt_head[VK_ENT_BKT_DH_0 + pass];
            if (head < 0) {
                continue;
            }
            for (int32_t bi = head; bi >= 0; bi = next_idx[bi]) {
                const vk_batch_t *batch = &vk_entity.batches[(uint32_t)bi];
                uint32_t vertex_flags = VK_Entity_BatchVertexFlags(batch);

                if (batch->gpu_md2) {
                    if (bound_md2_model != batch->gpu_md2_model ||
                        bound_md2_frame != batch->gpu_md2_frame ||
                        bound_md2_oldframe != batch->gpu_md2_oldframe) {
                        if (!VK_Entity_BindGpuMd2Batch(cmd, frame, batch)) {
                            continue;
                        }
                        bound_md2_model = batch->gpu_md2_model;
                        bound_md2_frame = batch->gpu_md2_frame;
                        bound_md2_oldframe = batch->gpu_md2_oldframe;
                    } else if (batch->first_instance > vk_entity.md2_instance_count ||
                               batch->instance_count >
                                   vk_entity.md2_instance_count - batch->first_instance) {
                        continue;
                    }
                    dynamic_buffers_bound = false;
                    bmodel_buffers_bound = false;
                    particle_buffers_bound = false;
                    beam_buffers_bound = false;
#if USE_MD5
                    bound_md5_mesh = NULL;
#endif
                } else if (batch->gpu_beam) {
                    if (!beam_buffers_bound) {
                        if (!VK_Entity_BindGpuBeamBatch(cmd, frame, batch)) {
                            continue;
                        }
                        beam_buffers_bound = true;
                    } else if (batch->first_instance >= vk_entity.beam_instance_count ||
                               batch->instance_count >
                                   vk_entity.beam_instance_count - batch->first_instance) {
                        continue;
                    }
                    dynamic_buffers_bound = false;
                    bmodel_buffers_bound = false;
                    particle_buffers_bound = false;
                    bound_md2_model = NULL;
#if USE_MD5
                    bound_md5_mesh = NULL;
#endif
#if USE_MD5
                } else if (batch->gpu_md5) {
                    if (bound_md5_mesh != batch->gpu_md5_mesh || !md5_set_bound) {
                        if (!VK_Entity_BindGpuMd5Batch(cmd, frame, batch,
                                                       &md5_set_bound)) {
                            continue;
                        }
                        bound_md5_mesh = batch->gpu_md5_mesh;
                    } else if (batch->first_instance > vk_entity.md5_instance_count ||
                               batch->instance_count >
                                   vk_entity.md5_instance_count - batch->first_instance) {
                        continue;
                    }
                    dynamic_buffers_bound = false;
                    bmodel_buffers_bound = false;
                    particle_buffers_bound = false;
                    beam_buffers_bound = false;
                    bound_md2_model = NULL;
#endif
                } else if (!dynamic_buffers_bound) {
                    VK_Entity_BindDynamicBuffers(cmd, frame);
                    dynamic_buffers_bound = true;
                    bmodel_buffers_bound = false;
                    particle_buffers_bound = false;
                    beam_buffers_bound = false;
                    bound_md2_model = NULL;
#if USE_MD5
                    bound_md5_mesh = NULL;
#endif
                }

                bool use_weapon_push = batch->weapon_model && vk_entity.frame_weapon_active;
                if (use_weapon_push != using_weapon_push) {
                    const renderer_particle_push_t *push = use_weapon_push
                        ? &vk_entity.frame_push_weapon
                        : &vk_entity.frame_push;
                    vkCmdPushConstants(cmd, vk_entity.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                                       0, sizeof(*push), push);
                    using_weapon_push = use_weapon_push;
                }

                VkPipeline target_pipeline;
                if (batch->gpu_md2) {
                    const VkPipeline md2_dh_opaque =
                        (shadow_spec >= 0 &&
                         shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
                         vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[shadow_spec])
                        ? vk_entity.pipeline_gpu_md2_depthhack_opaque_spec[shadow_spec]
                        : vk_entity.pipeline_gpu_md2_depthhack_opaque;
                    target_pipeline = batch->additive
                        ? vk_entity.pipeline_gpu_md2_depthhack_additive
                        : batch->alpha
                            ? vk_entity.pipeline_gpu_md2_depthhack_alpha
                            : md2_dh_opaque;
                } else if (batch->gpu_beam) {
                    target_pipeline = vk_entity.pipeline_gpu_beam_depthhack_alpha;
#if USE_MD5
                } else if (batch->gpu_md5) {
                    const VkPipeline md5_dh_opaque =
                        (shadow_spec >= 0 &&
                         shadow_spec < VK_SHADOW_FILTER_SPEC_COUNT &&
                         vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[shadow_spec])
                        ? vk_entity.pipeline_gpu_md5_depthhack_opaque_spec[shadow_spec]
                        : vk_entity.pipeline_gpu_md5_depthhack_opaque;
                    target_pipeline = batch->additive
                        ? vk_entity.pipeline_gpu_md5_depthhack_additive
                        : batch->alpha
                            ? vk_entity.pipeline_gpu_md5_depthhack_alpha
                            : md5_dh_opaque;
#endif
                } else {
                    target_pipeline = batch->additive
                        ? vk_entity.pipeline_depthhack_additive
                        : batch->mod2x
                            ? vk_entity.pipeline_depthhack_mod2x
                        : batch->cutout
                            ? vk_entity.pipeline_depthhack_cutout
                        : batch->no_depth_write
                            ? vk_entity.pipeline_depthhack_opaque_no_depth_write
                        : batch->alpha_depth_write
                            ? vk_entity.pipeline_depthhack_alpha_depth_write
                        : batch->alpha
                            ? vk_entity.pipeline_depthhack_alpha
                        : ((vertex_flags & VK_ENTITY_VERTEX_ALPHATEST) != 0 &&
                           vk_entity.pipeline_depthhack_opaque_alphatest)
                            ? vk_entity.pipeline_depthhack_opaque_alphatest
                            : vk_entity.pipeline_depthhack_opaque;
                }
                target_pipeline = VK_SelectScenePipeline(vk_entity.ctx,
                                                         target_pipeline);
                if (!target_pipeline) {
                    continue;
                }
                if (bound_pipeline != target_pipeline) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipeline);
                    bound_pipeline = target_pipeline;
                    last_set = VK_NULL_HANDLE;
                }

                if (batch->set != last_set) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                            vk_entity.pipeline_layout,
                                            0, 1, &batch->set, 0, NULL);
                    last_set = batch->set;
                }

                VK_Entity_DrawBatch(cmd, batch);
            }

            if (pass == 0) {
                if (using_weapon_push) {
                    vkCmdPushConstants(cmd, vk_entity.pipeline_layout,
                                       VK_SHADER_STAGE_VERTEX_BIT,
                                       0, sizeof(vk_entity.frame_push),
                                       &vk_entity.frame_push);
                    using_weapon_push = false;
                }
                VK_Entity_RecordCelShadingPass(cmd, frame, phase, true,
                                               &dynamic_buffers_bound);
                // Reset tracked state before the later depth-hack alpha passes
                // choose their own buffers/push.
                dynamic_buffers_bound = false;
                bmodel_buffers_bound = false;
                particle_buffers_bound = false;
                beam_buffers_bound = false;
                bound_md2_model = NULL;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
                bound_pipeline = VK_NULL_HANDLE;
                last_set = VK_NULL_HANDLE;
                using_weapon_push = false;
            }
        }
    }

    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdPushConstants(cmd, vk_entity.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(vk_entity.frame_push), &vk_entity.frame_push);
    if (vk_entity.vertex_count && !dynamic_buffers_bound) {
        VK_Entity_BindDynamicBuffers(cmd, frame);
        dynamic_buffers_bound = true;
    }

    if (vk_entity.stencil_available && bkt_head[VK_ENT_BKT_OUTLINE] >= 0) {
        /* Execute outline stages in strict grouped order across all outlined
         * players and linked attachments so overlapping silhouettes merge
         * cleanly and visible enemies always win over behind-wall x-ray. */
        static const vk_entity_outline_stage_t stage_order[5] = {
            VK_ENTITY_OUTLINE_LOS_MASK,
            VK_ENTITY_OUTLINE_LOS_SHELL,
            VK_ENTITY_OUTLINE_XRAY_MASK,
            VK_ENTITY_OUTLINE_XRAY_SHELL_VIS,
            VK_ENTITY_OUTLINE_XRAY_SHELL_OCC,
        };
        VkPipeline bound_pipeline = VK_NULL_HANDLE;
        VkDescriptorSet last_set = VK_NULL_HANDLE;
        bool using_depthhack_viewport = false;
        bool using_weapon_push = false;

        for (int si = 0; si < 5; ++si) {
            const vk_entity_outline_stage_t wanted_stage = stage_order[si];
            VkPipeline stage_pipeline = VK_NULL_HANDLE;
            switch (wanted_stage) {
            case VK_ENTITY_OUTLINE_LOS_MASK:
                stage_pipeline = vk_entity.pipeline_outline_los_mask;
                break;
            case VK_ENTITY_OUTLINE_LOS_SHELL:
                stage_pipeline = vk_entity.pipeline_outline_los_shell;
                break;
            case VK_ENTITY_OUTLINE_XRAY_MASK:
                stage_pipeline = vk_entity.pipeline_outline_xray_mask;
                break;
            case VK_ENTITY_OUTLINE_XRAY_SHELL_VIS:
                stage_pipeline = vk_entity.pipeline_outline_xray_shell_vis;
                break;
            case VK_ENTITY_OUTLINE_XRAY_SHELL_OCC:
                stage_pipeline = vk_entity.pipeline_outline_xray_shell_occ;
                break;
            default:
                break;
            }
            VkPipeline target_pipeline = VK_SelectScenePipeline(vk_entity.ctx,
                                                                stage_pipeline);
            if (!target_pipeline) {
                continue;
            }

            for (int32_t bi = bkt_head[VK_ENT_BKT_OUTLINE]; bi >= 0; bi = next_idx[bi]) {
                const vk_batch_t *batch = &vk_entity.batches[(uint32_t)bi];
                if (batch->outline_stage != wanted_stage) {
                    continue;
                }

                if (batch->depth_hack != using_depthhack_viewport) {
                    VkViewport outline_viewport = viewport;
                    if (batch->depth_hack) {
                        outline_viewport.maxDepth = 0.25f;
                    }
                    vkCmdSetViewport(cmd, 0, 1, &outline_viewport);
                    using_depthhack_viewport = batch->depth_hack;
                }

                bool use_weapon_push =
                    batch->weapon_model && vk_entity.frame_weapon_active;
                if (use_weapon_push != using_weapon_push) {
                    const renderer_particle_push_t *push = use_weapon_push
                        ? &vk_entity.frame_push_weapon
                        : &vk_entity.frame_push;
                    vkCmdPushConstants(cmd, vk_entity.pipeline_layout,
                                       VK_SHADER_STAGE_VERTEX_BIT,
                                       0, sizeof(*push), push);
                    using_weapon_push = use_weapon_push;
                }

                if (target_pipeline != bound_pipeline) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      target_pipeline);
                    bound_pipeline = target_pipeline;
                    last_set = VK_NULL_HANDLE;
                }
                if (batch->set != last_set) {
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                            vk_entity.pipeline_layout,
                                            0, 1, &batch->set, 0, NULL);
                    last_set = batch->set;
                }
                VK_Entity_DrawBatch(cmd, batch);
            }
        }

        if (using_depthhack_viewport) {
            vkCmdSetViewport(cmd, 0, 1, &viewport);
        }
        if (using_weapon_push) {
            vkCmdPushConstants(cmd, vk_entity.pipeline_layout,
                               VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(vk_entity.frame_push),
                               &vk_entity.frame_push);
        }
    }

    VkQueryPool flare_pool = VK_Entity_CurrentFlareQueryPool(NULL);
    if (bkt_head[VK_ENT_BKT_OCC] >= 0 && flare_pool) {
        VkDescriptorSet last_set = VK_NULL_HANDLE;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          VK_SelectScenePipeline(vk_entity.ctx,
                                                 vk_entity.pipeline_occlusion));
        for (int32_t bi = bkt_head[VK_ENT_BKT_OCC]; bi >= 0; bi = next_idx[bi]) {
            const vk_batch_t *batch = &vk_entity.batches[(uint32_t)bi];
            if (batch->set != last_set) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_entity.pipeline_layout,
                                        0, 1, &batch->set, 0, NULL);
                last_set = batch->set;
            }
            vkCmdBeginQuery(cmd, flare_pool, batch->query_index, 0);
            VK_Entity_DrawBatch(cmd, batch);
            VK_Debug_RecordQuery(1);
            vkCmdEndQuery(cmd, flare_pool, batch->query_index);
        }
    }

    if (bkt_head[VK_ENT_BKT_FLARE] >= 0) {
        VkDescriptorSet last_set = VK_NULL_HANDLE;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          VK_SelectScenePipeline(vk_entity.ctx,
                                                 vk_entity.pipeline_flare));
        for (int32_t bi = bkt_head[VK_ENT_BKT_FLARE]; bi >= 0; bi = next_idx[bi]) {
            const vk_batch_t *batch = &vk_entity.batches[(uint32_t)bi];
            if (batch->set != last_set) {
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        vk_entity.pipeline_layout,
                                        0, 1, &batch->set, 0, NULL);
                last_set = batch->set;
            }
            VK_Entity_DrawBatch(cmd, batch);
        }
    }

    free(heap_next);
}

void VK_Entity_Record(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_Entity_RecordPhase(cmd, extent, VK_ENTITY_RECORD_ALL);
}

static bool VK_Entity_EnsureReflectPipelines(vk_context_t *ctx, bool flip_cull)
{
    if (!ctx || !ctx->device || !ctx->reflect_render_pass || !vk_entity.pipeline_layout) {
        return false;
    }
    const vk_entity_blend_t blend_mode = flip_cull
        ? VK_ENTITY_BLEND_REFLECT_OPAQUE_FLIP : VK_ENTITY_BLEND_REFLECT_OPAQUE;
    VkPipeline *p_opaque = flip_cull ? &vk_entity.pipeline_reflect_opaque_flip
                                     : &vk_entity.pipeline_reflect_opaque;
    VkPipeline *p_md2    = flip_cull ? &vk_entity.pipeline_reflect_gpu_md2_flip
                                     : &vk_entity.pipeline_reflect_gpu_md2;
    VkPipeline *p_bmodel = flip_cull ? &vk_entity.pipeline_reflect_gpu_bmodel_flip
                                     : &vk_entity.pipeline_reflect_gpu_bmodel;
    if (!*p_opaque) {
        if (!VK_Entity_CreatePipeline(ctx, blend_mode, false,
                                      VK_ENTITY_STENCIL_NONE,
                                      VK_ENTITY_VERTEX_LAYOUT_DYNAMIC,
                                      p_opaque)) {
            return false;
        }
    }
    if (!*p_md2) {
        (void)VK_Entity_CreatePipeline(ctx, blend_mode, false,
                                       VK_ENTITY_STENCIL_NONE,
                                       VK_ENTITY_VERTEX_LAYOUT_GPU_MD2,
                                       p_md2);
    }
    if (!*p_bmodel) {
        (void)VK_Entity_CreatePipeline(ctx, blend_mode, false,
                                       VK_ENTITY_STENCIL_NONE,
                                       VK_ENTITY_VERTEX_LAYOUT_GPU_BMODEL,
                                       p_bmodel);
    }
#if USE_MD5
    VkPipeline *p_md5 = flip_cull ? &vk_entity.pipeline_reflect_gpu_md5_flip
                                  : &vk_entity.pipeline_reflect_gpu_md5;
    if (!*p_md5 && vk_entity.pipeline_gpu_md5_opaque) {
        (void)VK_Entity_CreatePipeline(ctx, blend_mode, false,
                                       VK_ENTITY_STENCIL_NONE,
                                       VK_ENTITY_VERTEX_LAYOUT_GPU_MD5,
                                       p_md5);
    }
#endif
    return *p_opaque != VK_NULL_HANDLE;
}

void VK_Entity_RecordReflection(VkCommandBuffer cmd, const VkExtent2D *extent,
                                const float reflect_vp[16])
{
    vk_entity_frame_buffer_t *frame = VK_Entity_CurrentFrameBuffer();
    const bool flip_cull = VK_World_GetReflectFlipCull();
    if (!vk_entity.initialized || !vk_entity.swapchain_ready || !vk_entity.frame_active ||
        !vk_entity.batch_count || !frame || !extent || !reflect_vp ||
        !VK_Entity_EnsureReflectPipelines(vk_entity.ctx, flip_cull)) {
        return;
    }

    const VkPipeline pipe_opaque = flip_cull ? vk_entity.pipeline_reflect_opaque_flip
                                             : vk_entity.pipeline_reflect_opaque;
    const VkPipeline pipe_md2    = flip_cull ? vk_entity.pipeline_reflect_gpu_md2_flip
                                             : vk_entity.pipeline_reflect_gpu_md2;
    const VkPipeline pipe_bmodel = flip_cull ? vk_entity.pipeline_reflect_gpu_bmodel_flip
                                             : vk_entity.pipeline_reflect_gpu_bmodel;
#if USE_MD5
    const VkPipeline pipe_md5    = flip_cull ? vk_entity.pipeline_reflect_gpu_md5_flip
                                             : vk_entity.pipeline_reflect_gpu_md5;
#endif

    VkDescriptorSet lightmap_set = VK_World_GetLightmapDescriptorSet();
    if (!lightmap_set) {
        lightmap_set = vk_entity.white_set;
    }
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!lightmap_set || !shadow_set) {
        return;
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

    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    renderer_particle_push_t refl_push = vk_entity.frame_push;
    memcpy(refl_push.view_proj, reflect_vp, sizeof(refl_push.view_proj));
    vkCmdPushConstants(cmd, vk_entity.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(refl_push), &refl_push);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout, 1, 1, &lightmap_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout, 2, 1, &shadow_set, 0, NULL);

    bool dynamic_buffers_bound = false;
    bool bmodel_buffers_bound = false;
    const vk_md2_t *bound_md2_model = NULL;
    uint32_t bound_md2_frame = UINT32_MAX;
    uint32_t bound_md2_oldframe = UINT32_MAX;
#if USE_MD5
    bool md5_set_bound = false;
    const vk_md5_mesh_t *bound_md5_mesh = NULL;
#endif
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet last_set = VK_NULL_HANDLE;

    for (uint32_t i = 0; i < vk_entity.batch_count; ++i) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        if (!batch->vertex_count || !batch->set || batch->alpha || batch->depth_hack ||
            batch->weapon_model ||
            batch->flare || batch->occlusion || batch->planar_shadow ||
            batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
            batch->gpu_particle || batch->gpu_beam ||
            (batch->submit_phase != VK_ENTITY_SUBMIT_OPAQUE &&
             batch->submit_phase != VK_ENTITY_SUBMIT_REFLECT_ONLY)) {
            continue;
        }

        VkPipeline target_pipeline = VK_NULL_HANDLE;
        if (batch->gpu_md2) {
            if (!pipe_md2) {
                continue;
            }
            if (bound_md2_model != batch->gpu_md2_model ||
                bound_md2_frame != batch->gpu_md2_frame ||
                bound_md2_oldframe != batch->gpu_md2_oldframe) {
                if (!VK_Entity_BindGpuMd2Batch(cmd, frame, batch)) {
                    continue;
                }
                bound_md2_model = batch->gpu_md2_model;
                bound_md2_frame = batch->gpu_md2_frame;
                bound_md2_oldframe = batch->gpu_md2_oldframe;
            } else if (batch->first_instance > vk_entity.md2_instance_count ||
                       batch->instance_count >
                           vk_entity.md2_instance_count - batch->first_instance) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
#if USE_MD5
            bound_md5_mesh = NULL;
#endif
            target_pipeline = pipe_md2;
        } else if (batch->gpu_bmodel) {
            if (!pipe_bmodel) {
                continue;
            }
            if (!bmodel_buffers_bound) {
                if (!VK_Entity_BindGpuBmodelBatch(cmd, frame, batch)) {
                    continue;
                }
                bmodel_buffers_bound = true;
            } else if (batch->first_vertex > vk_entity.bmodel_gpu_vertex_count ||
                       batch->vertex_count >
                           vk_entity.bmodel_gpu_vertex_count - batch->first_vertex ||
                       batch->first_instance >= vk_entity.bmodel_instance_count ||
                       batch->instance_count >
                           vk_entity.bmodel_instance_count - batch->first_instance) {
                continue;
            }
            dynamic_buffers_bound = false;
            bound_md2_model = NULL;
#if USE_MD5
            bound_md5_mesh = NULL;
#endif
            target_pipeline = pipe_bmodel;
#if USE_MD5
        } else if (batch->gpu_md5) {
            if (!pipe_md5) {
                continue;
            }
            if (bound_md5_mesh != batch->gpu_md5_mesh || !md5_set_bound) {
                if (!VK_Entity_BindGpuMd5Batch(cmd, frame, batch, &md5_set_bound)) {
                    continue;
                }
                bound_md5_mesh = batch->gpu_md5_mesh;
            } else if (batch->first_instance > vk_entity.md5_instance_count ||
                       batch->instance_count >
                           vk_entity.md5_instance_count - batch->first_instance) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
            bound_md2_model = NULL;
            target_pipeline = pipe_md5;
#endif
        } else {
            if (!frame->geometry_buffer) {
                continue;
            }
            if (!dynamic_buffers_bound) {
                VK_Entity_BindDynamicBuffers(cmd, frame);
                dynamic_buffers_bound = true;
                bmodel_buffers_bound = false;
                bound_md2_model = NULL;
#if USE_MD5
                bound_md5_mesh = NULL;
#endif
            }
            target_pipeline = pipe_opaque;
        }

        if (bound_pipeline != target_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, target_pipeline);
            bound_pipeline = target_pipeline;
            last_set = VK_NULL_HANDLE;
        }
        if (batch->gpu_bmodel) {
            vkCmdSetDepthBias(cmd, 0.0f, 0.0f, 0.0f);
        }
        if (batch->set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_entity.pipeline_layout, 0, 1, &batch->set, 0, NULL);
            last_set = batch->set;
        }
        VK_Entity_DrawBatch(cmd, batch);
    }
}

static bool VK_Entity_BatchHasDirectBloomEmission(
    const vk_batch_t *batch, vk_entity_record_phase_t phase, bool depth_hack,
    bool *out_bloom_shell, bool *out_bloom_rim)
{
    if (!batch || !VK_Entity_BatchMatchesRecordPhase(batch, phase) ||
        !batch->vertex_count || !batch->set ||
        batch->depth_hack != depth_hack || batch->flare || batch->occlusion ||
        batch->outline_stage != VK_ENTITY_OUTLINE_NONE) {
        return false;
    }

    const uint32_t vertex_flags = VK_Entity_BatchVertexFlags(batch);
    if ((vertex_flags & (VK_ENTITY_VERTEX_ITEM_COLORIZE |
                         VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE)) != 0) {
        return false;
    }
    const bool bloom_shell =
        (vertex_flags & VK_ENTITY_VERTEX_BLOOM_SHELL) != 0;
    const bool bloom_rim =
        (vertex_flags & VK_ENTITY_VERTEX_BLOOM_RIM) != 0;
    if ((batch->alpha && !bloom_shell && !bloom_rim) ||
        (batch->additive && !bloom_rim) ||
        (bloom_rim && !batch->additive) ||
        (!bloom_shell && !bloom_rim &&
         (vertex_flags & (VK_ENTITY_VERTEX_GLOWMAP |
                          VK_ENTITY_VERTEX_PLAYER_RIM)) == 0)) {
        return false;
    }

    if (out_bloom_shell) {
        *out_bloom_shell = bloom_shell;
    }
    if (out_bloom_rim) {
        *out_bloom_rim = bloom_rim;
    }
    return true;
}

static VkPipeline VK_Entity_GetBloomPipeline(const vk_batch_t *batch,
                                              bool bloom_shell,
                                              bool bloom_rim)
{
    if (batch->gpu_md2) {
        return bloom_rim ? vk_entity.pipeline_gpu_md2_bloom_extract_additive
            : bloom_shell ? vk_entity.pipeline_gpu_md2_bloom_extract_alpha
                          : vk_entity.pipeline_gpu_md2_bloom_extract;
    }
    if (batch->gpu_bmodel) {
        return vk_entity.pipeline_gpu_bmodel_bloom_extract;
    }
    if (batch->gpu_beam) {
        return vk_entity.pipeline_gpu_beam_bloom_extract_alpha;
    }
#if USE_MD5
    if (batch->gpu_md5) {
        return bloom_rim ? vk_entity.pipeline_gpu_md5_bloom_extract_additive
            : bloom_shell ? vk_entity.pipeline_gpu_md5_bloom_extract_alpha
                          : vk_entity.pipeline_gpu_md5_bloom_extract;
    }
#endif
    return bloom_rim ? vk_entity.pipeline_bloom_extract_additive
        : bloom_shell ? vk_entity.pipeline_bloom_extract_alpha
                      : vk_entity.pipeline_bloom_extract;
}

static void VK_Entity_RecordDepthHackBloomEmissionPhase(
    VkCommandBuffer cmd, const VkExtent2D *extent, vk_entity_record_phase_t phase)
{
    if (!VK_Entity_HasRecordPhase(phase)) {
        return;
    }

    vk_entity_frame_buffer_t *frame = VK_Entity_CurrentFrameBuffer();
    if (!cmd || !extent || !vk_entity.initialized || !vk_entity.swapchain_ready ||
        !vk_entity.frame_active || !vk_entity.batch_count || !frame) {
        return;
    }

    VkDescriptorSet lightmap_set = VK_World_GetLightmapDescriptorSet();
    if (!lightmap_set) {
        lightmap_set = vk_entity.white_set;
    }
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!lightmap_set || !shadow_set) {
        return;
    }

    VkViewport viewport = {
        .x = 0.0f,
        .y = (float)extent->height,
        .width = (float)extent->width,
        .height = -(float)extent->height,
        .minDepth = 0.0f,
        // Match the depth-hack viewport used by the normal entity pass so a
        // view weapon's direct bloom source remains in front of world depth.
        .maxDepth = 0.25f,
    };
    VkRect2D scissor = {
        .offset = { 0, 0 },
        .extent = *extent,
    };
    vkCmdPushConstants(cmd, vk_entity.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(vk_entity.frame_push), &vk_entity.frame_push);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout, 1, 1,
                            &lightmap_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout, 2, 1,
                            &shadow_set, 0, NULL);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    bool dynamic_buffers_bound = false;
    bool bmodel_buffers_bound = false;
    bool using_weapon_push = false;
#if USE_MD5
    bool md5_set_bound = false;
#endif
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < vk_entity.batch_count; ++i) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        bool bloom_shell;
        bool bloom_rim;
        if (!VK_Entity_BatchHasDirectBloomEmission(
                batch, phase, true, &bloom_shell, &bloom_rim)) {
            continue;
        }

        VkPipeline target_pipeline =
            VK_Entity_GetBloomPipeline(batch, bloom_shell, bloom_rim);
        if (!target_pipeline) {
            continue;
        }

        if (batch->gpu_md2) {
            if (!VK_Entity_BindGpuMd2Batch(cmd, frame, batch)) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
        } else if (batch->gpu_bmodel) {
            if (!bmodel_buffers_bound ||
                !VK_Entity_BmodelBindingCacheEnabled()) {
                if (!VK_Entity_BindGpuBmodelBatch(cmd, frame, batch)) {
                    continue;
                }
                VK_Debug_RecordEntityBmodelBinding();
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = true;
        } else if (batch->gpu_beam) {
            if (!VK_Entity_BindGpuBeamBatch(cmd, frame, batch)) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
#if USE_MD5
        } else if (batch->gpu_md5) {
            if (!VK_Entity_BindGpuMd5Batch(cmd, frame, batch, &md5_set_bound)) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
#endif
        } else if (!dynamic_buffers_bound) {
            if (!frame->geometry_buffer) {
                continue;
            }
            VK_Entity_BindDynamicBuffers(cmd, frame);
            dynamic_buffers_bound = true;
            bmodel_buffers_bound = false;
        }

        const bool use_weapon_push =
            batch->weapon_model && vk_entity.frame_weapon_active;
        if (use_weapon_push != using_weapon_push) {
            const renderer_particle_push_t *push = use_weapon_push
                ? &vk_entity.frame_push_weapon : &vk_entity.frame_push;
            vkCmdPushConstants(cmd, vk_entity.pipeline_layout,
                               VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(*push),
                               push);
            using_weapon_push = use_weapon_push;
        }

        if (target_pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              target_pipeline);
            bound_pipeline = target_pipeline;
            last_set = VK_NULL_HANDLE;
        }
        if (batch->set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_entity.pipeline_layout, 0, 1,
                                    &batch->set, 0, NULL);
            last_set = batch->set;
        }
        VK_Entity_DrawBatch(cmd, batch);
    }

}

static bool VK_Entity_HasDepthHackBloomEmissionPhase(vk_entity_record_phase_t phase)
{
    if (!vk_entity.initialized || !vk_entity.swapchain_ready ||
        !vk_entity.frame_active || !vk_entity.batch_count ||
        !VK_Entity_HasRecordPhase(phase)) {
        return false;
    }

    for (uint32_t i = 0; i < vk_entity.batch_count; ++i) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        bool bloom_shell;
        bool bloom_rim;
        if (VK_Entity_BatchHasDirectBloomEmission(
                batch, phase, true, &bloom_shell, &bloom_rim) &&
            VK_Entity_GetBloomPipeline(batch, bloom_shell, bloom_rim)) {
            return true;
        }
    }
    return false;
}

bool VK_Entity_HasDepthHackBloomEmission(void)
{
    return VK_Entity_HasDepthHackBloomEmissionPhase(VK_ENTITY_RECORD_ALPHA_FRONT);
}

bool VK_Entity_HasBloomEmission(void)
{
    if (!vk_entity.initialized || !vk_entity.swapchain_ready ||
        !vk_entity.frame_active || !vk_entity.batch_count) {
        return false;
    }

    for (uint32_t i = 0; i < vk_entity.batch_count; ++i) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        bool bloom_shell;
        bool bloom_rim;
        if (VK_Entity_BatchHasDirectBloomEmission(
                batch, VK_ENTITY_RECORD_ALL, false, &bloom_shell,
                &bloom_rim) &&
            VK_Entity_GetBloomPipeline(batch, bloom_shell, bloom_rim)) {
            return true;
        }
    }
    return VK_Entity_HasDepthHackBloomEmissionPhase(VK_ENTITY_RECORD_ALL);
}

void VK_Entity_RecordDepthHackBloomEmission(VkCommandBuffer cmd,
                                            const VkExtent2D *extent)
{
    VK_Entity_RecordDepthHackBloomEmissionPhase(
        cmd, extent, VK_ENTITY_RECORD_ALPHA_FRONT);
}

bool VK_Entity_HasBloomRimDepthSampling(bool before_liquid)
{
    if (!vk_entity.initialized || !vk_entity.swapchain_ready ||
        !vk_entity.frame_active || !vk_entity.ctx ||
        vk_entity.ctx->current_frame >= vk_entity.ctx->frame_count ||
        !vk_entity.ctx->frames[vk_entity.ctx->current_frame]
             .bloom_depth_descriptor_set) {
        return false;
    }

    const vk_entity_record_phase_t phase = before_liquid
        ? VK_ENTITY_RECORD_BEFORE_LIQUID : VK_ENTITY_RECORD_ALL;
    if (!VK_Entity_HasRecordPhase(phase)) {
        return false;
    }
    for (uint32_t i = 0; i < vk_entity.batch_count; ++i) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        if (!VK_Entity_BatchMatchesRecordPhase(batch, phase) ||
            !batch->vertex_count || !batch->set || !batch->additive ||
            batch->depth_hack || batch->weapon_model || batch->flare ||
            batch->occlusion ||
            (VK_Entity_BatchVertexFlags(batch) &
             VK_ENTITY_VERTEX_BLOOM_RIM) == 0) {
            continue;
        }
        if (batch->gpu_md2) {
            return vk_entity.pipeline_gpu_md2_bloom_extract_additive_depth_sample !=
                VK_NULL_HANDLE;
        }
#if USE_MD5
        if (batch->gpu_md5) {
            return vk_entity.pipeline_gpu_md5_bloom_extract_additive_depth_sample !=
                VK_NULL_HANDLE;
        }
#endif
        if (!batch->gpu_bmodel) {
            return vk_entity.pipeline_bloom_extract_additive_depth_sample !=
                VK_NULL_HANDLE;
        }
    }
    return false;
}

void VK_Entity_RecordBloomEmission(VkCommandBuffer cmd, const VkExtent2D *extent,
                                   bool before_liquid, bool sampled_depth_rim)
{
    vk_entity_frame_buffer_t *frame = VK_Entity_CurrentFrameBuffer();
    if (!cmd || !extent || !vk_entity.initialized || !vk_entity.swapchain_ready ||
        (!vk_entity.pipeline_bloom_extract &&
         !vk_entity.pipeline_bloom_extract_alpha &&
         !vk_entity.pipeline_bloom_extract_additive &&
         !vk_entity.pipeline_bloom_extract_additive_depth_sample) ||
        !vk_entity.frame_active ||
        !vk_entity.batch_count || !frame) {
        return;
    }

    VkDescriptorSet lightmap_set = VK_World_GetLightmapDescriptorSet();
    if (!lightmap_set) {
        lightmap_set = vk_entity.white_set;
    }
    VkDescriptorSet shadow_set = VK_Shadow_GetDescriptorSet();
    if (!vk_entity.ctx || vk_entity.ctx->current_frame >= vk_entity.ctx->frame_count) {
        return;
    }
    VkDescriptorSet depth_set = vk_entity.ctx->frames[
        vk_entity.ctx->current_frame].bloom_depth_descriptor_set;
    if (!lightmap_set || !shadow_set || (sampled_depth_rim && !depth_set)) {
        return;
    }
    VkDescriptorSet auxiliary_set = sampled_depth_rim ? depth_set : lightmap_set;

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
    vkCmdPushConstants(cmd, vk_entity.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(vk_entity.frame_push), &vk_entity.frame_push);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout, 1, 1,
                            &auxiliary_set, 0, NULL);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_entity.pipeline_layout, 2, 1,
                            &shadow_set, 0, NULL);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    const vk_entity_record_phase_t phase = before_liquid
        ? VK_ENTITY_RECORD_BEFORE_LIQUID : VK_ENTITY_RECORD_ALL;
    if (!VK_Entity_HasRecordPhase(phase)) {
        return;
    }
    bool dynamic_buffers_bound = false;
    bool bmodel_buffers_bound = false;
#if USE_MD5
    bool md5_set_bound = false;
#endif
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < vk_entity.batch_count; i++) {
        const vk_batch_t *batch = &vk_entity.batches[i];
        const uint32_t vertex_flags = VK_Entity_BatchVertexFlags(batch);
        const bool bloom_shell =
            (vertex_flags & VK_ENTITY_VERTEX_BLOOM_SHELL) != 0;
        const bool bloom_rim =
            (vertex_flags & VK_ENTITY_VERTEX_BLOOM_RIM) != 0;
        if (!VK_Entity_BatchMatchesRecordPhase(batch, phase) ||
            !batch->vertex_count || !batch->set ||
            (batch->alpha && !bloom_shell && !bloom_rim) ||
            (batch->additive && !bloom_rim) ||
            (bloom_rim && !batch->additive) ||
            batch->depth_hack || batch->weapon_model ||
            batch->flare || batch->occlusion ||
            batch->outline_stage != VK_ENTITY_OUTLINE_NONE ||
            (!bloom_shell && !bloom_rim &&
             (vertex_flags & (VK_ENTITY_VERTEX_GLOWMAP |
                              VK_ENTITY_VERTEX_PLAYER_RIM)) == 0) ||
            (vertex_flags & (VK_ENTITY_VERTEX_ITEM_COLORIZE |
                              VK_ENTITY_VERTEX_ITEM_COLORIZE_BASE)) != 0) {
            continue;
        }

        VkPipeline target_pipeline = bloom_rim
            ? vk_entity.pipeline_bloom_extract_additive
            : bloom_shell ? vk_entity.pipeline_bloom_extract_alpha
                          : vk_entity.pipeline_bloom_extract;
        VkPipeline sampled_rim_pipeline = VK_NULL_HANDLE;
        if (batch->gpu_md2) {
            target_pipeline = bloom_rim
                ? vk_entity.pipeline_gpu_md2_bloom_extract_additive
                : bloom_shell ? vk_entity.pipeline_gpu_md2_bloom_extract_alpha
                              : vk_entity.pipeline_gpu_md2_bloom_extract;
            sampled_rim_pipeline =
                vk_entity.pipeline_gpu_md2_bloom_extract_additive_depth_sample;
        } else if (batch->gpu_bmodel) {
            target_pipeline = vk_entity.pipeline_gpu_bmodel_bloom_extract;
        } else if (batch->gpu_beam) {
            target_pipeline = vk_entity.pipeline_gpu_beam_bloom_extract_alpha;
#if USE_MD5
        } else if (batch->gpu_md5) {
            target_pipeline = bloom_rim
                ? vk_entity.pipeline_gpu_md5_bloom_extract_additive
                : bloom_shell ? vk_entity.pipeline_gpu_md5_bloom_extract_alpha
                              : vk_entity.pipeline_gpu_md5_bloom_extract;
            sampled_rim_pipeline =
                vk_entity.pipeline_gpu_md5_bloom_extract_additive_depth_sample;
#endif
        } else {
            sampled_rim_pipeline =
                vk_entity.pipeline_bloom_extract_additive_depth_sample;
        }
        const bool use_sampled_rim = bloom_rim && depth_set &&
            sampled_rim_pipeline != VK_NULL_HANDLE;
        if (sampled_depth_rim != use_sampled_rim) {
            continue;
        }
        if (use_sampled_rim) {
            target_pipeline = sampled_rim_pipeline;
        }
        if (!target_pipeline) {
            continue;
        }

        if (batch->gpu_md2) {
            if (!VK_Entity_BindGpuMd2Batch(cmd, frame, batch)) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
        } else if (batch->gpu_bmodel) {
            if (!bmodel_buffers_bound ||
                !VK_Entity_BmodelBindingCacheEnabled()) {
                if (!VK_Entity_BindGpuBmodelBatch(cmd, frame, batch)) {
                    continue;
                }
                VK_Debug_RecordEntityBmodelBinding();
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = true;
        } else if (batch->gpu_beam) {
            if (!VK_Entity_BindGpuBeamBatch(cmd, frame, batch)) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
#if USE_MD5
        } else if (batch->gpu_md5) {
            if (!VK_Entity_BindGpuMd5Batch(cmd, frame, batch, &md5_set_bound)) {
                continue;
            }
            dynamic_buffers_bound = false;
            bmodel_buffers_bound = false;
#endif
        } else if (!dynamic_buffers_bound) {
            if (!frame->geometry_buffer) {
                continue;
            }
            VK_Entity_BindDynamicBuffers(cmd, frame);
            dynamic_buffers_bound = true;
            bmodel_buffers_bound = false;
        }

        if (target_pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              target_pipeline);
            bound_pipeline = target_pipeline;
            last_set = VK_NULL_HANDLE;
        }
        if (batch->set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_entity.pipeline_layout, 0, 1,
                                    &batch->set, 0, NULL);
            last_set = batch->set;
        }
        VK_Entity_DrawBatch(cmd, batch);
    }

    // In a no-refraction frame the complete entity list shares this extract
    // pass. Replay depth-hack sources with the weapon projection and depth
    // range instead of dropping their shell/glowmap emission.
    if (!sampled_depth_rim) {
        VK_Entity_RecordDepthHackBloomEmissionPhase(cmd, extent, phase);
    }
}

void VK_Entity_RecordOpaqueOnly(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_Entity_RecordPhase(cmd, extent, VK_ENTITY_RECORD_OPAQUE_ONLY);
}

void VK_Entity_RecordAlphaBack(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_Entity_RecordPhase(cmd, extent, VK_ENTITY_RECORD_ALPHA_BACK);
}

void VK_Entity_RecordBeforeLiquid(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_Entity_RecordPhase(cmd, extent, VK_ENTITY_RECORD_BEFORE_LIQUID);
}

void VK_Entity_RecordPostLiquid(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_Entity_RecordPhase(cmd, extent, VK_ENTITY_RECORD_POST_LIQUID);
}

void VK_Entity_RecordAlphaFront(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_Entity_RecordPhase(cmd, extent, VK_ENTITY_RECORD_ALPHA_FRONT);
}

void VK_Entity_RecordAfterLiquid(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    // GL submits beams, particles, and flare work after alpha faces, then
    // emits weapon/front-alpha entities. Preserve that phase boundary even
    // though both groups use the same Vulkan alpha pipelines.
    VK_Entity_RecordPostLiquid(cmd, extent);
    VK_Entity_RecordAlphaFront(cmd, extent);
}
