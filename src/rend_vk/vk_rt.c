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
 * Unified Vulkan Ray Tracing engine (vk_rt.c):
 *   - Hybrid Raytracing mode (r_lighting_mode rt_hybrid):
 *       Raster primary visibility + Raytraced Soft Sun & RIS Local/Dynamic Light
 *       Shadows + 1-Bounce Raytraced Diffuse GI & RTAO + Off-Screen GGX Reflections.
 *   - Full Raytracing / Path Tracing mode (r_lighting_mode rt_full):
 *       Full primary rays + alpha cutouts + raytraced liquids (Fresnel reflection
 *       + Snell/Beer-Lambert refraction) + NEE/RIS direct lighting + Multi-Bounce
 *       (0..4) Unbiased Diffuse & Specular GI + SVGF Denoiser + Still Accumulation.
 *   - Dual Tracing Backends:
 *       1) Hardware VK_KHR_acceleration_structure + VK_KHR_ray_query (inline compute)
 *       2) Compute-Shader Binned-SAH BVH (vk_rt_bvh.c) automatic fallback on
 *          non-HW-RT GPUs (e.g. Intel Iris Xe) and Win32 x86 builds.
 *   - Zero GPU memory and zero per-frame overhead when r_lighting_mode is not raytraced.
 */

#include "vk_rt.h"
#include "vk_rt_bvh.h"
#include "vk_rt_spv.h"
#include "vk_alloc.h"
#include "vk_entity.h"
#include "vk_pbr.h"
#include "vk_ui.h"
#include "vk_world.h"

#include "common/bsp.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/math.h"
#include "q1/q1_bsp.h"
#include "renderer/liquids.h"
#include "renderer/material.h"
#include "renderer/ssr.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define VK_RT_MAX_TEXTURES   2048u
#define VK_RT_MAX_MATERIALS  4096u
#define VK_RT_MAX_LIGHTS     1024u
#define VK_RT_MAX_DYN_VERTS  (192u * 1024u)
#define VK_RT_MAX_DYN_TRIS   (64u * 1024u)

/* Material flags — must match vk_rt_common.glsl */
enum {
    VK_RT_MAT_SKY         = 1u << 0,
    VK_RT_MAT_ALPHATEST   = 1u << 1,
    VK_RT_MAT_LIQUID      = 1u << 2,
    VK_RT_MAT_EMISSIVE    = 1u << 3,
    VK_RT_MAT_GLOWMAP     = 1u << 4,
    VK_RT_MAT_SRGB        = 1u << 5,
    VK_RT_MAT_HAS_NORMAL  = 1u << 6,
    VK_RT_MAT_HAS_ORM     = 1u << 7,
    VK_RT_MAT_WATER       = 1u << 8,
    VK_RT_MAT_SLIME       = 1u << 9,
    VK_RT_MAT_LAVA        = 1u << 10,
    VK_RT_MAT_FULLBRIGHT  = 1u << 11,
    VK_RT_MAT_TRANS       = 1u << 12,
    VK_RT_MAT_TWOSIDED    = 1u << 13,
    VK_RT_MAT_VIEWERBODY  = 1u << 14,
    VK_RT_MAT_NOSHADOW    = 1u << 15,
    VK_RT_MAT_LIGHTMAPPED = 1u << 16,
    VK_RT_MAT_FLOWING     = 1u << 17,
};

#define VK_RT_MAT_SPECIAL_MASK \
    (VK_RT_MAT_SKY | VK_RT_MAT_ALPHATEST | VK_RT_MAT_LIQUID | VK_RT_MAT_EMISSIVE | \
     VK_RT_MAT_WATER | VK_RT_MAT_SLIME | VK_RT_MAT_LAVA | VK_RT_MAT_TRANS | \
     VK_RT_MAT_VIEWERBODY | VK_RT_MAT_NOSHADOW)

/* Frame feature flags — must match vk_rt_ubo.glsl */
enum {
    VK_RT_FLAG_REFLECTIONS  = 1u << 0,
    VK_RT_FLAG_GI           = 1u << 1,
    VK_RT_FLAG_DENOISE      = 1u << 2,
    VK_RT_FLAG_ACCUMULATE   = 1u << 3,
    VK_RT_FLAG_LIQUIDS      = 1u << 4,
    VK_RT_FLAG_PBR          = 1u << 5,
    VK_RT_FLAG_HIST_VALID   = 1u << 6,
    VK_RT_FLAG_HAS_DYN      = 1u << 7,
    VK_RT_FLAG_SUN_ACTIVE   = 1u << 8,
    VK_RT_FLAG_LINEAR_SCENE = 1u << 9,
    VK_RT_FLAG_POST_HDR     = 1u << 10,
    VK_RT_FLAG_FOG_ACTIVE   = 1u << 11,
    VK_RT_FLAG_RASTER_LIQUIDS = 1u << 12,
};

typedef struct {
    float    pos[3];
    float    u;
    float    normal[3];
    float    v;
    float    lm_u;
    float    lm_v;
    uint32_t color;
    uint32_t flags;
} vk_rt_gpu_vertex_t;

typedef struct {
    uint32_t i0;
    uint32_t i1;
    uint32_t i2;
    uint32_t mat_id;
} vk_rt_gpu_tri_t;

typedef struct {
    uint32_t albedo_tex;
    uint32_t normal_tex;
    uint32_t orm_tex;
    uint32_t glow_tex;
    float    emissive[4];
    float    pbr_params[4];
    uint32_t mat_flags;
    uint32_t color_u32;
    uint32_t surf_flags;
    uint32_t pad;
} vk_rt_gpu_material_t;

typedef struct {
    float pos_radius[4];
    float color_intensity[4];
    float dir_cone[4];
    float params[4];
} vk_rt_gpu_light_t;

typedef struct {
    float    view_proj[16];
    float    inv_view_proj[16];
    float    prev_view_proj[16];
    float    camera_origin[4];
    float    camera_forward[4];
    float    camera_right[4];
    float    camera_up[4];
    float    sun_dir_radius[4];
    float    sun_color_int[4];
    float    sky_ambient_scale[4];
    float    rt_params0[4];
    float    rt_params1[4];
    uint32_t resolution[4];
    uint32_t counts[4];
    uint32_t bvh_counts[4];
    uint32_t flags[4];
    float    jitter_prev[4];
    float    fog_color_density[4];
    float    sky_axis0[4];
    float    sky_axis1[4];
    float    sky_axis2[4];
    float    gi_grid_mins[4];
    float    gi_grid_inv_size[4];
} vk_rt_frame_ubo_t;

typedef struct {
    int32_t step_size;
    int32_t iter_index;
    int32_t pad0;
    int32_t pad1;
} vk_rt_atrous_push_t;

_Static_assert(sizeof(vk_rt_gpu_vertex_t)   == 48,  "vk_rt_gpu_vertex_t size");
_Static_assert(sizeof(vk_rt_gpu_tri_t)      == 16,  "vk_rt_gpu_tri_t size");
_Static_assert(sizeof(vk_rt_gpu_material_t) == 64,  "vk_rt_gpu_material_t size");
_Static_assert(sizeof(vk_rt_gpu_light_t)    == 64,  "vk_rt_gpu_light_t size");
_Static_assert(sizeof(vk_rt_frame_ubo_t)    == 512, "vk_rt_frame_ubo_t size");

typedef struct {
    VkBuffer       buffer;
    VkDeviceMemory memory;
    void          *mapped;
    VkDeviceSize   size;
    VkDeviceAddress device_addr;
} vk_rt_buf_t;

typedef struct {
    VkImage        image;
    VkDeviceMemory memory;
    VkImageView    view;
} vk_rt_img_t;

typedef struct {
    VkImageView view;
    VkSampler   sampler;
} vk_rt_tex_entry_t;

typedef struct {
    qhandle_t tex_handle;
    uint32_t  mat_flags;
    uint32_t  surf_flags;
    uint8_t   liquid_kind;
    float     emissive_strength;
} vk_rt_mat_key_t;

typedef struct {
    vk_rt_buf_t ubo;
    vk_rt_buf_t dyn_verts;
    vk_rt_buf_t dyn_tris;
    vk_rt_buf_t dyn_indices;
    vk_rt_buf_t materials;
    vk_rt_buf_t lights;
    vk_rt_buf_t dyn_bvh_nodes;
    vk_rt_buf_t dyn_bvh_tris;
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    VkAccelerationStructureKHR dyn_blas;
    vk_rt_buf_t                dyn_blas_buf;
    VkDeviceAddress            dyn_blas_addr;
    VkAccelerationStructureKHR tlas;
    VkAccelerationStructureKHR c_tlas;
    vk_rt_buf_t                tlas_buf;
    vk_rt_buf_t                tlas_instances;
    vk_rt_buf_t                scratch_buf;
#endif
    VkDescriptorSet set0_scene;
    VkDescriptorSet set1_accel_hw;
    VkDescriptorSet set1_accel_sw;
    VkDescriptorSet set2_trace[2];
    VkDescriptorSet set2_temporal[2];
    VkDescriptorSet set2_atrous_from_hist[2];
    VkDescriptorSet set2_atrous_ping_to_pong[2];
    VkDescriptorSet set2_atrous_pong_to_ping[2];
    VkDescriptorSet set2_comp_from_hist[2];
    VkDescriptorSet set2_comp_from_ping[2];
    VkDescriptorSet set2_comp_from_pong[2];
    VkDescriptorSet set2_refl_trace[2];
    VkDescriptorSet set2_refl_temporal[2];
    VkDescriptorSet set2_refl_atrous_from_hist[2];
    VkDescriptorSet set2_refl_atrous_ping_to_pong[2];
    VkDescriptorSet set2_refl_atrous_pong_to_ping[2];
    VkDescriptorSet set2_refl_comp_from_hist[2];
    VkDescriptorSet set2_refl_comp_from_ping[2];
    VkDescriptorSet set2_refl_comp_from_pong[2];
    VkDescriptorSet set2_liquid_refl;
    bool            set0_initialized;
    /* Cached descriptor handles to avoid redundant vkUpdateDescriptorSets calls */
    VkBuffer        c_bufs[7];
    VkImageView     c_views[5];
    VkSampler       c_ibl_smp;
    VkImageView     c_sky_views[6];
    uint32_t        c_tex_count;
    uint64_t        c_tex_hash;
    VkBuffer        c_sw_bufs[4];
    bool            set1_sw_initialized;
} vk_rt_frame_slot_t;

typedef struct {
    vk_context_t   *ctx;
    bool            initialized;
    bool            resources_allocated;
    bool            pipelines_ready;
    bool            images_ready;
    bool            images_refl_only;
    bool            images_layout_initialized;
    VkImageLayout   img_output_layout;
    bool            world_ready;
    bool            world_blas_ready;
    bool            frame_prepared;
    bool            warned_unavailable;
    bool            logged_activation;

    vk_rt_mode_t    active_mode;
    vk_rt_backend_t active_backend;
    vk_rt_backend_t built_backend;
    vk_rt_backend_t failed_backend;

    const bsp_t    *world_bsp;
    uint32_t        world_vert_count;
    uint32_t        world_tri_count;
    uint32_t        world_opaque_tri_count;
    uint32_t        world_base_mat_count;
    uint32_t        world_base_tex_count;
    uint32_t        world_bvh_node_count;
    uint32_t        world_pbr_gen;
    int             world_pbr_mode;
    float           world_normal_scale;

    vk_rt_buf_t     world_verts;
    vk_rt_buf_t     world_tris;
    vk_rt_buf_t     world_indices;
    vk_rt_buf_t     world_bvh_nodes;
    vk_rt_buf_t     world_bvh_tris;
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    VkAccelerationStructureKHR world_blas;
    vk_rt_buf_t                world_blas_buf;
    VkDeviceAddress            world_blas_addr;
#endif

    /* Host-side world material/texture base tables cloned each frame for dynamic entities */
    vk_rt_gpu_material_t *base_materials;
    vk_rt_mat_key_t      *base_mat_keys;
    uint32_t              base_mat_cap;
    vk_rt_tex_entry_t    *base_textures;
    uint32_t              base_tex_cap;

    /* Per-frame dynamic host scratch */
    vk_rt_gpu_vertex_t   *frame_dyn_verts;
    vk_rt_gpu_tri_t      *frame_dyn_tris;
    uint32_t             *frame_dyn_indices;
    vk_rt_bvh_input_tri_t *frame_dyn_bvh_in;
    vk_rt_gpu_material_t *frame_materials;
    vk_rt_mat_key_t      *frame_mat_keys;
    vk_rt_tex_entry_t    *frame_textures;
    vk_rt_gpu_light_t    *frame_lights;
    uint32_t              frame_dyn_vert_count;
    uint32_t              frame_dyn_tri_count;
    uint32_t              frame_dyn_opaque_tri_count;
    uint32_t              frame_mat_count;
    uint32_t              frame_tex_count;
    uint32_t              frame_light_count;
    uint32_t              frame_live_dlight_count;
    uint32_t              frame_dyn_bvh_nodes;
    vk_rt_bvh_t           dyn_bvh;

    /* Resolution-dependent storage images (allocated lazily when RT active) */
    VkExtent2D      img_extent;
    VkExtent2D      out_extent;
    float           active_scale;
    vk_rt_img_t     img_direct;
    vk_rt_img_t     img_indirect;
    vk_rt_img_t     img_specular;
    vk_rt_img_t     img_gbuf_nrm[2];
    vk_rt_img_t     img_gbuf_albedo;
    vk_rt_img_t     img_emissive;
    vk_rt_img_t     img_hist_direct[2];
    vk_rt_img_t     img_hist_indirect[2];
    vk_rt_img_t     img_hist_specular[2];
    vk_rt_img_t     img_moments[2];
    vk_rt_img_t     img_atrous_direct;
    vk_rt_img_t     img_atrous_indirect;
    vk_rt_img_t     img_atrous_specular;
    vk_rt_img_t     img_output;
    vk_rt_img_t     img_liquid_refl;
    VkImageLayout   img_liquid_refl_layout;
    bool            liquid_refl_valid;
    uint64_t        img_vram_bytes;

    /* Descriptor layouts, pool, pipeline layouts & compute pipelines */
    VkDescriptorPool      desc_pool;
    VkDescriptorSetLayout set0_layout;
    VkDescriptorSetLayout set1_hw_layout;
    VkDescriptorSetLayout set1_sw_layout;
    VkDescriptorSetLayout set2_trace_layout;
    VkDescriptorSetLayout set2_temporal_layout;
    VkDescriptorSetLayout set2_atrous_layout;
    VkDescriptorSetLayout set2_comp_layout;
    VkDescriptorSetLayout set2_refl_trace_layout;
    VkDescriptorSetLayout set2_refl_temporal_layout;
    VkDescriptorSetLayout set2_refl_atrous_layout;
    VkDescriptorSetLayout set2_refl_comp_layout;
    VkDescriptorSetLayout set2_liquid_refl_layout;

    VkPipelineLayout pipe_layout_hw;
    VkPipelineLayout pipe_layout_sw;
    VkPipelineLayout pipe_layout_temporal;
    VkPipelineLayout pipe_layout_atrous;
    VkPipelineLayout pipe_layout_comp;
    VkPipelineLayout pipe_layout_refl_trace;
    VkPipelineLayout pipe_layout_refl_temporal;
    VkPipelineLayout pipe_layout_refl_atrous;
    VkPipelineLayout pipe_layout_refl_comp;
    VkPipelineLayout pipe_layout_liquid_refl;

    VkPipeline pipe_hybrid_hw;
    VkPipeline pipe_hybrid_sw;
    VkPipeline pipe_pathtrace_hw;
    VkPipeline pipe_pathtrace_sw;
    VkPipeline pipe_refl_only_hw;
    VkPipeline pipe_refl_only_sw;
    VkPipeline pipe_refl_temporal;
    VkPipeline pipe_refl_atrous;
    VkPipeline pipe_refl_composite;
    VkPipeline pipe_liquid_refl_hw;
    VkPipeline pipe_liquid_refl_sw;
    VkPipeline pipe_temporal;
    VkPipeline pipe_atrous;
    VkPipeline pipe_composite;

    vk_rt_frame_slot_t slots[VK_MAX_FRAMES_IN_FLIGHT];

    /* Temporal camera & state tracking */
    vk_rt_frame_ubo_t pending_ubo;
    qhandle_t         sky_faces[6];
    float             prev_view_proj[16];
    vec3_t            prev_cam_origin;
    vec3_t            prev_cam_angles;
    bool              prev_valid;
    uint32_t          frame_counter;
    uint32_t          still_frames;
    vk_rt_mode_t      prev_mode;
    int               prev_bounces;
    int               prev_pbr_mode;
    int               prev_quality;
    float             prev_scale;
    uint64_t          geom_vram_bytes;
} vk_rt_state_t;

static vk_rt_state_t vk_rt;

/* Cvars */
static cvar_t *r_rt_backend;
static cvar_t *r_rt_quality;
static cvar_t *r_rt_scale;
static cvar_t *r_rt_bounces;
static cvar_t *r_rt_denoise;
static cvar_t *r_rt_denoise_iterations;
static cvar_t *r_rt_accumulate;
static cvar_t *r_rt_reflections;
static cvar_t *r_rt_gi;
static cvar_t *r_rt_gi_strength;
static cvar_t *r_rt_sun_radius;
static cvar_t *r_rt_emissive_scale;
static cvar_t *r_rt_liquids;
static cvar_t *r_rt_exposure;
static cvar_t *r_rt_hybrid_ambient;
static cvar_t *r_rt_debug;
static cvar_t *r_rt_require;

void VK_RT_RegisterCvars(void)
{
    r_rt_backend            = Cvar_Get("r_rt_backend", "0", CVAR_ARCHIVE);
    r_rt_quality            = Cvar_Get("r_rt_quality", "1", CVAR_ARCHIVE);
    r_rt_scale              = Cvar_Get("r_rt_scale", "0", CVAR_ARCHIVE);
    r_rt_bounces            = Cvar_Get("r_rt_bounces", "2", CVAR_ARCHIVE);
    r_rt_denoise            = Cvar_Get("r_rt_denoise", "1", CVAR_ARCHIVE);
    r_rt_denoise_iterations = Cvar_Get("r_rt_denoise_iterations", "3", CVAR_ARCHIVE);
    r_rt_accumulate         = Cvar_Get("r_rt_accumulate", "1", CVAR_ARCHIVE);
    r_rt_reflections        = Cvar_Get("r_rt_reflections", "1", CVAR_ARCHIVE);
    r_rt_gi                 = Cvar_Get("r_rt_gi", "1", CVAR_ARCHIVE);
    r_rt_gi_strength        = Cvar_Get("r_rt_gi_strength", "1.0", CVAR_ARCHIVE);
    r_rt_sun_radius         = Cvar_Get("r_rt_sun_radius", "1.25", CVAR_ARCHIVE);
    r_rt_emissive_scale     = Cvar_Get("r_rt_emissive_scale", "1.5", CVAR_ARCHIVE);
    r_rt_liquids            = Cvar_Get("r_rt_liquids", "1", CVAR_ARCHIVE);
    r_rt_exposure           = Cvar_Get("r_rt_exposure", "1.0", CVAR_ARCHIVE);
    r_rt_hybrid_ambient     = Cvar_Get("r_rt_hybrid_ambient", "0.30", CVAR_ARCHIVE);
    r_rt_debug              = Cvar_Get("r_rt_debug", "0", 0);
    r_rt_require            = Cvar_Get("r_rt_require", "0", 0);
}

static float vk_rt_resolve_scale(vk_rt_backend_t backend)
{
    if (r_rt_scale && r_rt_scale->value > 0.01f) {
        return Q_clipf(r_rt_scale->value, 0.50f, 1.0f);
    }
    /* Auto scale: native 1.0 on hardware RT cores, 0.67 on compute SAH BVH
     * (integrated / non-HW-RT GPUs) with native-resolution viewmodel & sky
     * plus bilateral depth-aware upsampling. */
    return (backend == VK_RT_BACKEND_HARDWARE) ? 1.0f : 0.67f;
}

static VkExtent2D vk_rt_compute_internal_extent(VkExtent2D target_ext, float scale)
{
    if (scale >= 0.995f || target_ext.width <= 64u || target_ext.height <= 64u) {
        return target_ext;
    }
    uint32_t w = (uint32_t)((float)target_ext.width * scale + 0.5f);
    uint32_t h = (uint32_t)((float)target_ext.height * scale + 0.5f);
    w = max(w, 64u);
    h = max(h, 64u);
    if (w > target_ext.width) w = target_ext.width;
    if (h > target_ext.height) h = target_ext.height;
    return (VkExtent2D){ w, h };
}

static bool vk_rt_tri_is_opaque(const vk_rt_gpu_material_t *mats,
                                uint32_t mat_count,
                                uint32_t mat_id)
{
    if (!mats || mat_id >= mat_count) {
        return false;
    }
    return (mats[mat_id].mat_flags & VK_RT_MAT_SPECIAL_MASK) == 0u;
}

/* Partition triangles in-place into [0..out_opaque) pure opaque and
 * [out_opaque..tri_count) special (alpha-tested, liquid, sky, emissive, etc.)
 * so HW RT BLAS Geometry 0 uses VK_GEOMETRY_OPAQUE_BIT_KHR with zero shader
 * candidate-loop exits on 95%+ of scene geometry. */
static uint32_t vk_rt_partition_tris(vk_rt_gpu_tri_t *tris,
                                     uint32_t tri_count,
                                     const vk_rt_gpu_material_t *mats,
                                     uint32_t mat_count)
{
    uint32_t lo = 0u;
    uint32_t hi = tri_count;
    while (lo < hi) {
        if (vk_rt_tri_is_opaque(mats, mat_count, tris[lo].mat_id)) {
            ++lo;
        } else {
            --hi;
            vk_rt_gpu_tri_t tmp = tris[lo];
            tris[lo] = tris[hi];
            tris[hi] = tmp;
        }
    }
    return lo;
}

const char *VK_RT_BackendName(vk_rt_backend_t backend)
{
    switch (backend) {
    case VK_RT_BACKEND_HARDWARE: return "hardware (VK_KHR_ray_query)";
    case VK_RT_BACKEND_COMPUTE:  return "compute (SAH BVH)";
    default:                     return "none";
    }
}

const char *VK_RT_ModeName(vk_rt_mode_t mode)
{
    switch (mode) {
    case VK_RT_MODE_HYBRID:      return "rt_hybrid";
    case VK_RT_MODE_FULL:        return "rt_full";
    case VK_RT_MODE_REFLECTIONS: return "rt_reflections";
    default:                     return "off";
    }
}

vk_rt_mode_t VK_RT_RequestedMode(void)
{
    const r_lighting_mode_t mode = R_MapLights_GetMode();
    if (mode == R_LIGHTING_RT_HYBRID) {
        return VK_RT_MODE_HYBRID;
    }
    if (mode == R_LIGHTING_RT_FULL) {
        return VK_RT_MODE_FULL;
    }
    const r_render_tier_t tier = vk_rt.ctx ? vk_rt.ctx->hw_caps.effective_tier : R_TIER_MODERN;
    if (R_SSR_ResolveEffectiveMode(R_SSR_GetRequestedMode(), tier) >= R_SSR_MODE_RT &&
        (!r_rt_reflections || r_rt_reflections->integer != 0)) {
        return VK_RT_MODE_REFLECTIONS;
    }
    return VK_RT_MODE_OFF;
}

static vk_rt_backend_t VK_RT_SelectBackend(const vk_context_t *ctx)
{
    if (!ctx) {
        return VK_RT_BACKEND_NONE;
    }
    const bool hw_ok = ctx->rt_acceleration_structure_supported &&
                       ctx->rt_ray_query_supported &&
                       ctx->buffer_device_address_supported &&
                       ctx->rt_compute_supported;
    const bool sw_ok = ctx->rt_compute_supported;
    const int pref = r_rt_backend ? Q_clip(r_rt_backend->integer, 0, 2) : 0;

    if (pref == 1) {
        return hw_ok ? VK_RT_BACKEND_HARDWARE : VK_RT_BACKEND_NONE;
    }
    if (pref == 2) {
        return sw_ok ? VK_RT_BACKEND_COMPUTE : VK_RT_BACKEND_NONE;
    }
    if (hw_ok) {
        return VK_RT_BACKEND_HARDWARE;
    }
    if (sw_ok) {
        return VK_RT_BACKEND_COMPUTE;
    }
    return VK_RT_BACKEND_NONE;
}

bool VK_RT_WillBeActive(void)
{
    return vk_rt.initialized && vk_rt.ctx && vk_rt.ctx->rt_compute_supported &&
           !vk_rt.warned_unavailable &&
           VK_RT_RequestedMode() != VK_RT_MODE_OFF;
}

bool VK_RT_WillReplaceLighting(void)
{
    if (!VK_RT_WillBeActive()) {
        return false;
    }
    const vk_rt_mode_t req = VK_RT_RequestedMode();
    return req == VK_RT_MODE_HYBRID || req == VK_RT_MODE_FULL;
}

bool VK_RT_IsActive(void)
{
    return vk_rt.initialized && vk_rt.active_mode != VK_RT_MODE_OFF &&
           vk_rt.active_backend != VK_RT_BACKEND_NONE &&
           vk_rt.pipelines_ready && vk_rt.world_ready && vk_rt.frame_prepared;
}

bool VK_RT_IsLightingActive(void)
{
    return VK_RT_IsActive() &&
           (vk_rt.active_mode == VK_RT_MODE_HYBRID || vk_rt.active_mode == VK_RT_MODE_FULL);
}

bool VK_RT_IsHybridActive(void)
{
    return VK_RT_IsActive() && vk_rt.active_mode == VK_RT_MODE_HYBRID;
}

bool VK_RT_IsFullActive(void)
{
    return VK_RT_IsActive() && vk_rt.active_mode == VK_RT_MODE_FULL;
}

bool VK_RT_IsReflectionsOnlyActive(void)
{
    return VK_RT_IsActive() && vk_rt.active_mode == VK_RT_MODE_REFLECTIONS;
}

bool VK_RT_TracedLiquidsActive(void)
{
    return VK_RT_IsFullActive() && (!r_rt_liquids || r_rt_liquids->integer != 0);
}

bool VK_RT_WillHaveLiquidReflections(void)
{
    const vk_rt_mode_t req = VK_RT_RequestedMode();
    return VK_RT_WillBeActive() &&
           (req == VK_RT_MODE_HYBRID || req == VK_RT_MODE_REFLECTIONS) &&
           (!r_rt_reflections || r_rt_reflections->integer != 0) &&
           R_Liquids_RefractionActive(0.1f);
}

bool VK_RT_HasLiquidReflections(void)
{
    return (VK_RT_IsHybridActive() || VK_RT_IsReflectionsOnlyActive()) &&
           vk_rt.liquid_refl_valid &&
           vk_rt.img_liquid_refl.view != VK_NULL_HANDLE;
}

VkImageView VK_RT_GetLiquidReflectionView(void)
{
    return VK_RT_HasLiquidReflections() ? vk_rt.img_liquid_refl.view : VK_NULL_HANDLE;
}

/* ============================================================================
 * Low-level Vulkan Buffer, Image, and One-Shot Submit Helpers
 * ============================================================================ */

static uint32_t vk_rt_find_mem_type(const vk_context_t *ctx,
                                    uint32_t type_bits,
                                    VkMemoryPropertyFlags props)
{
    VkPhysicalDeviceMemoryProperties mem_props;
    vkGetPhysicalDeviceMemoryProperties(ctx->physical_device, &mem_props);
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) &&
            (mem_props.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return UINT32_MAX;
}

static void vk_rt_destroy_buf(vk_context_t *ctx, vk_rt_buf_t *b)
{
    if (!ctx || !ctx->device || !b) {
        return;
    }
    if (b->mapped && b->memory) {
        vkUnmapMemory(ctx->device, b->memory);
        b->mapped = NULL;
    }
    if (b->buffer) {
        vkDestroyBuffer(ctx->device, b->buffer, NULL);
        b->buffer = VK_NULL_HANDLE;
    }
    if (b->memory) {
        vkFreeMemory(ctx->device, b->memory, NULL);
        b->memory = VK_NULL_HANDLE;
    }
    b->size = 0;
    b->device_addr = 0;
}

static bool vk_rt_create_buf(vk_context_t *ctx,
                             VkDeviceSize size,
                             VkBufferUsageFlags usage,
                             VkMemoryPropertyFlags mem_props,
                             bool need_device_addr,
                             bool keep_mapped,
                             vk_rt_buf_t *out)
{
    if (!ctx || !ctx->device || !out) {
        return false;
    }
    vk_rt_destroy_buf(ctx, out);
    if (size < 64u) {
        size = 64u;
    }
    if (need_device_addr) {
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
        usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
#endif
    }
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(ctx->device, &bci, NULL, &out->buffer) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, out->buffer, &req);
    uint32_t mem_type = vk_rt_find_mem_type(ctx, req.memoryTypeBits, mem_props);
    if (mem_type == UINT32_MAX) {
        vk_rt_destroy_buf(ctx, out);
        return false;
    }
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    VkMemoryAllocateFlagsInfo flags_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
        .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
    };
#endif
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
        .pNext = need_device_addr ? &flags_info : NULL,
#endif
        .allocationSize = req.size,
        .memoryTypeIndex = mem_type,
    };
    if (vkAllocateMemory(ctx->device, &mai, NULL, &out->memory) != VK_SUCCESS) {
        vk_rt_destroy_buf(ctx, out);
        return false;
    }
    if (vkBindBufferMemory(ctx->device, out->buffer, out->memory, 0) != VK_SUCCESS) {
        vk_rt_destroy_buf(ctx, out);
        return false;
    }
    out->size = size;
    if (keep_mapped) {
        if (vkMapMemory(ctx->device, out->memory, 0, size, 0, &out->mapped) != VK_SUCCESS) {
            vk_rt_destroy_buf(ctx, out);
            return false;
        }
    }
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (need_device_addr && ctx->get_buffer_device_address) {
        VkBufferDeviceAddressInfo addr_info = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = out->buffer,
        };
        out->device_addr = ctx->get_buffer_device_address(ctx->device, &addr_info);
    }
#endif
    return true;
}

static bool vk_rt_ensure_host_buf(vk_context_t *ctx,
                                  vk_rt_buf_t *b,
                                  VkDeviceSize min_size,
                                  VkBufferUsageFlags usage,
                                  bool need_device_addr)
{
    if (b->buffer && b->mapped && b->size >= min_size) {
        return true;
    }
    VkDeviceSize alloc_sz = b->size ? b->size : 4096u;
    while (alloc_sz < min_size) {
        alloc_sz *= 2u;
    }
    return vk_rt_create_buf(ctx, alloc_sz, usage,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            need_device_addr, true, b);
}

static void vk_rt_destroy_img(vk_context_t *ctx, vk_rt_img_t *img)
{
    if (!ctx || !ctx->device || !img) {
        return;
    }
    if (img->view) {
        vkDestroyImageView(ctx->device, img->view, NULL);
        img->view = VK_NULL_HANDLE;
    }
    if (img->image) {
        vkDestroyImage(ctx->device, img->image, NULL);
        img->image = VK_NULL_HANDLE;
    }
    if (img->memory) {
        vkFreeMemory(ctx->device, img->memory, NULL);
        img->memory = VK_NULL_HANDLE;
    }
}

static bool vk_rt_create_img(vk_context_t *ctx,
                             VkExtent2D ext,
                             VkImageUsageFlags usage,
                             vk_rt_img_t *out,
                             uint64_t *out_bytes)
{
    vk_rt_destroy_img(ctx, out);
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .extent = { max(ext.width, 1u), max(ext.height, 1u), 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(ctx->device, &ici, NULL, &out->image) != VK_SUCCESS) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, out->image, &req);
    uint32_t mem_type = vk_rt_find_mem_type(ctx, req.memoryTypeBits,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mem_type == UINT32_MAX) {
        vk_rt_destroy_img(ctx, out);
        return false;
    }
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = mem_type,
    };
    if (vkAllocateMemory(ctx->device, &mai, NULL, &out->memory) != VK_SUCCESS) {
        vk_rt_destroy_img(ctx, out);
        return false;
    }
    if (vkBindImageMemory(ctx->device, out->image, out->memory, 0) != VK_SUCCESS) {
        vk_rt_destroy_img(ctx, out);
        return false;
    }
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = out->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0u,
            .levelCount = 1u,
            .baseArrayLayer = 0u,
            .layerCount = 1u,
        },
    };
    if (vkCreateImageView(ctx->device, &ivci, NULL, &out->view) != VK_SUCCESS) {
        vk_rt_destroy_img(ctx, out);
        return false;
    }
    if (out_bytes) {
        *out_bytes += (uint64_t)req.size;
    }
    return true;
}

static VkCommandBuffer vk_rt_begin_oneshot(vk_context_t *ctx)
{
    VkCommandBufferAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1u,
    };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(ctx->device, &ai, &cmd) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    if (vkBeginCommandBuffer(cmd, &bi) != VK_SUCCESS) {
        vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1u, &cmd);
        return VK_NULL_HANDLE;
    }
    return cmd;
}

static bool vk_rt_end_oneshot(vk_context_t *ctx, VkCommandBuffer cmd)
{
    if (!cmd) {
        return false;
    }
    bool ok = (vkEndCommandBuffer(cmd) == VK_SUCCESS);
    if (ok) {
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1u,
            .pCommandBuffers = &cmd,
        };
        ok = (vkQueueSubmit(ctx->graphics_queue, 1u, &si, VK_NULL_HANDLE) == VK_SUCCESS);
        if (ok) {
            vkQueueWaitIdle(ctx->graphics_queue);
        }
    }
    vkFreeCommandBuffers(ctx->device, ctx->command_pool, 1u, &cmd);
    return ok;
}

static bool vk_rt_upload_device_buf(vk_context_t *ctx,
                                    const void *data,
                                    VkDeviceSize size,
                                    VkBufferUsageFlags usage,
                                    bool need_device_addr,
                                    vk_rt_buf_t *out)
{
    vk_rt_buf_t staging = {0};
    VkDeviceSize actual = max(size, (VkDeviceSize)64u);
    if (!vk_rt_create_buf(ctx, actual, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          false, true, &staging)) {
        return false;
    }
    if (data && size > 0) {
        memcpy(staging.mapped, data, (size_t)size);
    } else {
        memset(staging.mapped, 0, (size_t)actual);
    }
    if (!vk_rt_create_buf(ctx, actual, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                          need_device_addr, false, out)) {
        vk_rt_destroy_buf(ctx, &staging);
        return false;
    }
    VkCommandBuffer cmd = vk_rt_begin_oneshot(ctx);
    if (!cmd) {
        vk_rt_destroy_buf(ctx, &staging);
        vk_rt_destroy_buf(ctx, out);
        return false;
    }
    VkBufferCopy copy = { .srcOffset = 0, .dstOffset = 0, .size = actual };
    vkCmdCopyBuffer(cmd, staging.buffer, out->buffer, 1u, &copy);
    bool ok = vk_rt_end_oneshot(ctx, cmd);
    vk_rt_destroy_buf(ctx, &staging);
    if (!ok) {
        vk_rt_destroy_buf(ctx, out);
    }
    return ok;
}

static void vk_rt_cmd_img_barrier(VkCommandBuffer cmd,
                                  VkImage image,
                                  VkImageLayout old_layout,
                                  VkImageLayout new_layout,
                                  VkAccessFlags src_access,
                                  VkAccessFlags dst_access,
                                  VkPipelineStageFlags src_stage,
                                  VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0u,
            .levelCount = 1u,
            .baseArrayLayer = 0u,
            .layerCount = 1u,
        },
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1u, &b);
}

static void vk_rt_cmd_compute_barrier(VkCommandBuffer cmd)
{
    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1u, &mb, 0, NULL, 0, NULL);
}

/* ============================================================================
 * Texture & Material Classification Helpers
 * ============================================================================ */

static bool vk_rt_format_is_srgb(VkFormat fmt)
{
    switch (fmt) {
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
    case VK_FORMAT_BC2_SRGB_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK:
    case VK_FORMAT_BC7_SRGB_BLOCK:
        return true;
    default:
        return false;
    }
}

static bool vk_rt_str_contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !*needle) {
        return false;
    }
    const size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        if (!Q_strncasecmp(p, needle, nlen)) {
            return true;
        }
    }
    return false;
}

static void vk_rt_infer_material_pbr(const char *name,
                                     uint32_t mat_flags,
                                     float *out_rough,
                                     float *out_metal)
{
    float rough = 0.78f;
    float metal = 0.0f;

    if (mat_flags & VK_RT_MAT_WATER) {
        rough = 0.06f;
        metal = 0.0f;
    } else if (mat_flags & VK_RT_MAT_SLIME) {
        rough = 0.14f;
        metal = 0.0f;
    } else if (mat_flags & VK_RT_MAT_LAVA) {
        rough = 0.35f;
        metal = 0.0f;
    } else if (name && *name) {
        if (vk_rt_str_contains_ci(name, "chrome") ||
            vk_rt_str_contains_ci(name, "mirror") ||
            vk_rt_str_contains_ci(name, "silver") ||
            vk_rt_str_contains_ci(name, "shiny") ||
            vk_rt_str_contains_ci(name, "gold") ||
            vk_rt_str_contains_ci(name, "brass")) {
            rough = 0.18f;
            metal = 0.85f;
        } else if (vk_rt_str_contains_ci(name, "metal") ||
                   vk_rt_str_contains_ci(name, "steel") ||
                   vk_rt_str_contains_ci(name, "iron") ||
                   vk_rt_str_contains_ci(name, "copper") ||
                   vk_rt_str_contains_ci(name, "bronze") ||
                   vk_rt_str_contains_ci(name, "pipe") ||
                   vk_rt_str_contains_ci(name, "grate") ||
                   vk_rt_str_contains_ci(name, "door") ||
                   vk_rt_str_contains_ci(name, "lift") ||
                   vk_rt_str_contains_ci(name, "plat") ||
                   vk_rt_str_contains_ci(name, "trim") ||
                   vk_rt_str_contains_ci(name, "plate") ||
                   vk_rt_str_contains_ci(name, "panel") ||
                   vk_rt_str_contains_ci(name, "console") ||
                   vk_rt_str_contains_ci(name, "strut") ||
                   vk_rt_str_contains_ci(name, "armor")) {
            rough = 0.40f;
            metal = 0.20f;
        } else if (vk_rt_str_contains_ci(name, "floor") ||
                   vk_rt_str_contains_ci(name, "tech")) {
            rough = 0.48f;
            metal = 0.10f;
        } else if (vk_rt_str_contains_ci(name, "glass") ||
                   vk_rt_str_contains_ci(name, "window") ||
                   vk_rt_str_contains_ci(name, "comp") ||
                   vk_rt_str_contains_ci(name, "screen") ||
                   vk_rt_str_contains_ci(name, "monitor") ||
                   vk_rt_str_contains_ci(name, "light") ||
                   vk_rt_str_contains_ci(name, "lamp")) {
            rough = 0.18f;
            metal = 0.10f;
        } else if (vk_rt_str_contains_ci(name, "tile") ||
                   vk_rt_str_contains_ci(name, "marble") ||
                   vk_rt_str_contains_ci(name, "wet") ||
                   vk_rt_str_contains_ci(name, "blood")) {
            rough = 0.28f;
            metal = 0.05f;
        } else if (vk_rt_str_contains_ci(name, "rock") ||
                   vk_rt_str_contains_ci(name, "dirt") ||
                   vk_rt_str_contains_ci(name, "sand") ||
                   vk_rt_str_contains_ci(name, "brick") ||
                   vk_rt_str_contains_ci(name, "stone") ||
                   vk_rt_str_contains_ci(name, "conc")) {
            rough = 0.84f;
            metal = 0.0f;
        }
    }
    *out_rough = rough;
    *out_metal = metal;
}

static uint32_t vk_rt_register_tex_slot(vk_rt_tex_entry_t *table,
                                        uint32_t *count,
                                        uint32_t cap,
                                        VkImageView view,
                                        VkSampler sampler)
{
    static const vk_rt_tex_entry_t *last_table = NULL;
    static uint32_t last_slot = 0u;

    if (!view || !table || !count || cap == 0) {
        return 0u;
    }
    if (!sampler) {
        sampler = VK_UI_GetMaterialRepeatSampler();
    }
    if (last_table == table && last_slot < *count && table[last_slot].view == view) {
        return last_slot;
    }
    for (uint32_t i = 0; i < *count; ++i) {
        if (table[i].view == view) {
            last_table = table;
            last_slot = i;
            return i;
        }
    }
    if (*count >= cap) {
        return 0u;
    }
    const uint32_t slot = (*count)++;
    table[slot].view = view;
    table[slot].sampler = sampler;
    last_table = table;
    last_slot = slot;
    return slot;
}

static uint32_t vk_rt_register_material(vk_rt_gpu_material_t *mats,
                                        vk_rt_mat_key_t *keys,
                                        uint32_t *mat_count,
                                        uint32_t mat_cap,
                                        vk_rt_tex_entry_t *texs,
                                        uint32_t *tex_count,
                                        uint32_t tex_cap,
                                        qhandle_t tex_handle,
                                        uint32_t mat_flags,
                                        uint32_t surf_flags,
                                        uint8_t liquid_kind,
                                        float emissive_strength,
                                        uint32_t color_u32)
{
    static const vk_rt_mat_key_t *last_keys = NULL;
    static uint32_t last_mat_idx = 0u;

    if (last_keys == keys && last_mat_idx < *mat_count &&
        keys[last_mat_idx].tex_handle == tex_handle &&
        keys[last_mat_idx].mat_flags == mat_flags &&
        keys[last_mat_idx].surf_flags == surf_flags &&
        keys[last_mat_idx].liquid_kind == liquid_kind &&
        fabsf(keys[last_mat_idx].emissive_strength - emissive_strength) < 0.05f) {
        return last_mat_idx;
    }
    for (uint32_t i = 0; i < *mat_count; ++i) {
        if (keys[i].tex_handle == tex_handle &&
            keys[i].mat_flags == mat_flags &&
            keys[i].surf_flags == surf_flags &&
            keys[i].liquid_kind == liquid_kind &&
            fabsf(keys[i].emissive_strength - emissive_strength) < 0.05f) {
            last_keys = keys;
            last_mat_idx = i;
            return i;
        }
    }
    if (*mat_count >= mat_cap) {
        return 0u;
    }
    const uint32_t idx = (*mat_count)++;
    last_keys = keys;
    last_mat_idx = idx;
    keys[idx] = (vk_rt_mat_key_t){
        .tex_handle = tex_handle,
        .mat_flags = mat_flags,
        .surf_flags = surf_flags,
        .liquid_kind = liquid_kind,
        .emissive_strength = emissive_strength,
    };

    vk_ui_rt_image_info_t info;
    bool has_info = tex_handle && VK_UI_GetRtImageInfo(tex_handle, &info);
    uint32_t final_flags = mat_flags;
    uint32_t albedo_slot = 0u;
    uint32_t normal_slot = 0u;
    uint32_t orm_slot = 0u;
    uint32_t glow_slot = 0u;

    if (has_info) {
        albedo_slot = vk_rt_register_tex_slot(texs, tex_count, tex_cap,
                                              info.albedo_view, info.albedo_sampler);
        if (vk_rt_format_is_srgb(info.format)) {
            final_flags |= VK_RT_MAT_SRGB;
        }
        if (info.normal_view && (info.pbr_flags & 1u)) {
            normal_slot = vk_rt_register_tex_slot(texs, tex_count, tex_cap,
                                                  info.normal_view, VK_PBR_GetLinearRepeatSampler());
            if (normal_slot > 0u) {
                final_flags |= VK_RT_MAT_HAS_NORMAL;
            }
        }
        if (info.orm_view && (info.pbr_flags & 2u)) {
            orm_slot = vk_rt_register_tex_slot(texs, tex_count, tex_cap,
                                               info.orm_view, VK_PBR_GetLinearRepeatSampler());
            if (orm_slot > 0u) {
                final_flags |= VK_RT_MAT_HAS_ORM;
            }
        }
        if (info.has_glowmap && info.glow_view) {
            glow_slot = vk_rt_register_tex_slot(texs, tex_count, tex_cap,
                                                info.glow_view, info.albedo_sampler);
            if (glow_slot > 0u) {
                final_flags |= VK_RT_MAT_GLOWMAP;
            }
        }
        if (info.name && (vk_rt_str_contains_ci(info.name, "flame") ||
                          vk_rt_str_contains_ci(info.name, "torch"))) {
            final_flags |= VK_RT_MAT_NOSHADOW;
        }
    }

    float base_rough = 0.78f, base_metal = 0.0f;
    vk_rt_infer_material_pbr(has_info ? info.name : NULL, final_flags, &base_rough, &base_metal);
    r_pbr_frame_params_t pbr_fp;
    R_Material_GetFrameParams(&pbr_fp);

    mats[idx] = (vk_rt_gpu_material_t){
        .albedo_tex = albedo_slot,
        .normal_tex = normal_slot,
        .orm_tex = orm_slot,
        .glow_tex = glow_slot,
        .emissive = { 1.0f, 1.0f, 1.0f, emissive_strength },
        .pbr_params = { base_rough, base_metal, (float)liquid_kind, pbr_fp.normal_scale },
        .mat_flags = final_flags,
        .color_u32 = color_u32,
        .surf_flags = surf_flags,
        .pad = 0u,
    };
    return idx;
}

/* ============================================================================
 * Descriptor Set Layouts, Compute Pipelines & Resolution-Dependent Images
 * ============================================================================ */

static VkShaderModule vk_rt_create_shader(vk_context_t *ctx, const uint32_t *code, size_t bytes)
{
    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = bytes,
        .pCode = code,
    };
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(ctx->device, &ci, NULL, &mod) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return mod;
}

static VkPipeline vk_rt_create_compute_pipeline(vk_context_t *ctx,
                                                VkPipelineLayout layout,
                                                const uint32_t *spv,
                                                size_t spv_bytes)
{
    VkShaderModule mod = vk_rt_create_shader(ctx, spv, spv_bytes);
    if (!mod) {
        return VK_NULL_HANDLE;
    }
    VkComputePipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = mod,
            .pName = "main",
        },
        .layout = layout,
    };
    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult res = vkCreateComputePipelines(ctx->device, ctx->pipeline_cache, 1u, &ci, NULL, &pipe);
    vkDestroyShaderModule(ctx->device, mod, NULL);
    return (res == VK_SUCCESS) ? pipe : VK_NULL_HANDLE;
}

static void vk_rt_destroy_images(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    vk_rt_destroy_img(ctx, &vk_rt.img_direct);
    vk_rt_destroy_img(ctx, &vk_rt.img_indirect);
    vk_rt_destroy_img(ctx, &vk_rt.img_specular);
    vk_rt_destroy_img(ctx, &vk_rt.img_gbuf_nrm[0]);
    vk_rt_destroy_img(ctx, &vk_rt.img_gbuf_nrm[1]);
    vk_rt_destroy_img(ctx, &vk_rt.img_gbuf_albedo);
    vk_rt_destroy_img(ctx, &vk_rt.img_emissive);
    vk_rt_destroy_img(ctx, &vk_rt.img_hist_direct[0]);
    vk_rt_destroy_img(ctx, &vk_rt.img_hist_direct[1]);
    vk_rt_destroy_img(ctx, &vk_rt.img_hist_indirect[0]);
    vk_rt_destroy_img(ctx, &vk_rt.img_hist_indirect[1]);
    vk_rt_destroy_img(ctx, &vk_rt.img_hist_specular[0]);
    vk_rt_destroy_img(ctx, &vk_rt.img_hist_specular[1]);
    vk_rt_destroy_img(ctx, &vk_rt.img_moments[0]);
    vk_rt_destroy_img(ctx, &vk_rt.img_moments[1]);
    vk_rt_destroy_img(ctx, &vk_rt.img_atrous_direct);
    vk_rt_destroy_img(ctx, &vk_rt.img_atrous_indirect);
    vk_rt_destroy_img(ctx, &vk_rt.img_atrous_specular);
    vk_rt_destroy_img(ctx, &vk_rt.img_output);
    vk_rt_destroy_img(ctx, &vk_rt.img_liquid_refl);
    vk_rt.img_extent = (VkExtent2D){ 0, 0 };
    vk_rt.out_extent = (VkExtent2D){ 0, 0 };
    vk_rt.images_ready = false;
    vk_rt.images_refl_only = false;
    vk_rt.images_layout_initialized = false;
    vk_rt.img_output_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_rt.img_liquid_refl_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_rt.liquid_refl_valid = false;
    vk_rt.img_vram_bytes = 0;
    vk_rt.prev_valid = false;
    vk_rt.still_frames = 0;
}

static void vk_rt_write_storage_img_set(vk_context_t *ctx,
                                        VkDescriptorSet dst_set,
                                        const VkImageView *views,
                                        uint32_t count)
{
    VkDescriptorImageInfo infos[16];
    VkWriteDescriptorSet writes[16];
    if (count > 16u) {
        count = 16u;
    }
    for (uint32_t i = 0; i < count; ++i) {
        infos[i] = (VkDescriptorImageInfo){
            .sampler = VK_NULL_HANDLE,
            .imageView = views[i],
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };
        writes[i] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = dst_set,
            .dstBinding = i,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &infos[i],
        };
    }
    vkUpdateDescriptorSets(ctx->device, count, writes, 0, NULL);
}

static void vk_rt_bind_image_descriptors(vk_context_t *ctx)
{
    if (!vk_rt.images_ready || !vk_rt.pipelines_ready) {
        return;
    }
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_rt_frame_slot_t *s = &vk_rt.slots[f];
        for (uint32_t h = 0; h < 2u; ++h) {
            const uint32_t prev = 1u - h;
            if (!vk_rt.images_refl_only) {
                const VkImageView trace_views[6] = {
                    vk_rt.img_direct.view,
                    vk_rt.img_indirect.view,
                    vk_rt.img_specular.view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_gbuf_albedo.view,
                    vk_rt.img_emissive.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_trace[h], trace_views, 6u);

                const VkImageView temp_views[13] = {
                    vk_rt.img_direct.view,
                    vk_rt.img_indirect.view,
                    vk_rt.img_specular.view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_hist_direct[prev].view,
                    vk_rt.img_hist_indirect[prev].view,
                    vk_rt.img_hist_specular[prev].view,
                    vk_rt.img_gbuf_nrm[prev].view,
                    vk_rt.img_moments[prev].view,
                    vk_rt.img_hist_direct[h].view,
                    vk_rt.img_hist_indirect[h].view,
                    vk_rt.img_hist_specular[h].view,
                    vk_rt.img_moments[h].view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_temporal[h], temp_views, 13u);

                const VkImageView at_h_views[8] = {
                    vk_rt.img_hist_direct[h].view,
                    vk_rt.img_hist_indirect[h].view,
                    vk_rt.img_hist_specular[h].view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_moments[h].view,
                    vk_rt.img_direct.view,
                    vk_rt.img_indirect.view,
                    vk_rt.img_specular.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_atrous_from_hist[h], at_h_views, 8u);

                const VkImageView comp_h_views[7] = {
                    vk_rt.img_hist_direct[h].view,
                    vk_rt.img_hist_indirect[h].view,
                    vk_rt.img_hist_specular[h].view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_gbuf_albedo.view,
                    vk_rt.img_emissive.view,
                    vk_rt.img_output.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_comp_from_hist[h], comp_h_views, 7u);

                const VkImageView p2q_views[8] = {
                    vk_rt.img_direct.view,
                    vk_rt.img_indirect.view,
                    vk_rt.img_specular.view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_moments[h].view,
                    vk_rt.img_atrous_direct.view,
                    vk_rt.img_atrous_indirect.view,
                    vk_rt.img_atrous_specular.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_atrous_ping_to_pong[h], p2q_views, 8u);

                const VkImageView q2p_views[8] = {
                    vk_rt.img_atrous_direct.view,
                    vk_rt.img_atrous_indirect.view,
                    vk_rt.img_atrous_specular.view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_moments[h].view,
                    vk_rt.img_direct.view,
                    vk_rt.img_indirect.view,
                    vk_rt.img_specular.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_atrous_pong_to_ping[h], q2p_views, 8u);

                const VkImageView comp_p_views[7] = {
                    vk_rt.img_direct.view,
                    vk_rt.img_indirect.view,
                    vk_rt.img_specular.view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_gbuf_albedo.view,
                    vk_rt.img_emissive.view,
                    vk_rt.img_output.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_comp_from_ping[h], comp_p_views, 7u);

                const VkImageView comp_q_views[7] = {
                    vk_rt.img_atrous_direct.view,
                    vk_rt.img_atrous_indirect.view,
                    vk_rt.img_atrous_specular.view,
                    vk_rt.img_gbuf_nrm[h].view,
                    vk_rt.img_gbuf_albedo.view,
                    vk_rt.img_emissive.view,
                    vk_rt.img_output.view,
                };
                vk_rt_write_storage_img_set(ctx, s->set2_comp_from_pong[h], comp_q_views, 7u);
            }

            /* Reflection-only descriptor sets (valid in both full and reflection-only modes) */
            const VkImageView r_trace_views[3] = {
                vk_rt.img_specular.view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_gbuf_albedo.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_trace[h], r_trace_views, 3u);

            const VkImageView r_temp_views[8] = {
                vk_rt.img_specular.view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_hist_specular[prev].view,
                vk_rt.img_gbuf_nrm[prev].view,
                vk_rt.img_moments[prev].view,
                vk_rt.img_hist_specular[h].view,
                vk_rt.img_moments[h].view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_temporal[h], r_temp_views, 8u);

            const VkImageView r_at_h_views[5] = {
                vk_rt.img_hist_specular[h].view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_moments[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_specular.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_atrous_from_hist[h], r_at_h_views, 5u);

            const VkImageView r_p2q_views[5] = {
                vk_rt.img_specular.view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_moments[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_atrous_specular.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_atrous_ping_to_pong[h], r_p2q_views, 5u);

            const VkImageView r_q2p_views[5] = {
                vk_rt.img_atrous_specular.view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_moments[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_specular.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_atrous_pong_to_ping[h], r_q2p_views, 5u);

            const VkImageView r_comp_h_views[4] = {
                vk_rt.img_hist_specular[h].view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_output.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_comp_from_hist[h], r_comp_h_views, 4u);

            const VkImageView r_comp_p_views[4] = {
                vk_rt.img_specular.view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_output.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_comp_from_ping[h], r_comp_p_views, 4u);

            const VkImageView r_comp_q_views[4] = {
                vk_rt.img_atrous_specular.view,
                vk_rt.img_gbuf_nrm[h].view,
                vk_rt.img_gbuf_albedo.view,
                vk_rt.img_output.view,
            };
            vk_rt_write_storage_img_set(ctx, s->set2_refl_comp_from_pong[h], r_comp_q_views, 4u);
        }
        if (s->set2_liquid_refl && vk_rt.img_liquid_refl.view) {
            const VkImageView liq_view[1] = { vk_rt.img_liquid_refl.view };
            vk_rt_write_storage_img_set(ctx, s->set2_liquid_refl, liq_view, 1u);
        }
    }
}

static bool vk_rt_ensure_images(vk_context_t *ctx, VkExtent2D rt_ext, VkExtent2D out_ext, bool refl_only)
{
    if (rt_ext.width == 0u || rt_ext.height == 0u ||
        out_ext.width == 0u || out_ext.height == 0u) {
        return false;
    }
    if (vk_rt.images_ready &&
        vk_rt.images_refl_only == refl_only &&
        vk_rt.img_extent.width == rt_ext.width &&
        vk_rt.img_extent.height == rt_ext.height &&
        vk_rt.out_extent.width == out_ext.width &&
        vk_rt.out_extent.height == out_ext.height) {
        return true;
    }
    VK_WaitForSubmittedFrames(ctx, "VK_RT_ResizeImages");
    vk_rt_destroy_images(ctx);

    const VkImageUsageFlags storage_u = VK_IMAGE_USAGE_STORAGE_BIT;
    const VkImageUsageFlags out_u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const VkImageUsageFlags liq_refl_u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    uint64_t bytes = 0;
    bool ok = true;
    if (!refl_only) {
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_direct, &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_indirect, &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_emissive, &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_hist_direct[0], &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_hist_direct[1], &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_hist_indirect[0], &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_hist_indirect[1], &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_atrous_direct, &bytes);
        ok = ok && vk_rt_create_img(ctx, rt_ext, storage_u, &vk_rt.img_atrous_indirect, &bytes);
    }
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_specular, &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_gbuf_nrm[0], &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_gbuf_nrm[1], &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_gbuf_albedo, &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_hist_specular[0], &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_hist_specular[1], &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_moments[0], &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_moments[1], &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  storage_u, &vk_rt.img_atrous_specular, &bytes);
    ok = ok && vk_rt_create_img(ctx, out_ext, out_u,     &vk_rt.img_output, &bytes);
    ok = ok && vk_rt_create_img(ctx, rt_ext,  liq_refl_u, &vk_rt.img_liquid_refl, &bytes);

    if (!ok) {
        vk_rt_destroy_images(ctx);
        return false;
    }

    vk_rt.img_extent = rt_ext;
    vk_rt.out_extent = out_ext;
    vk_rt.images_ready = true;
    vk_rt.images_refl_only = refl_only;
    vk_rt.images_layout_initialized = false;
    vk_rt.img_output_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_rt.img_liquid_refl_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_rt.liquid_refl_valid = false;
    vk_rt.img_vram_bytes = bytes;
    vk_rt_bind_image_descriptors(ctx);
    return true;
}

static void vk_rt_destroy_world_gpu(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (vk_rt.world_blas && ctx->destroy_acceleration_structure) {
        ctx->destroy_acceleration_structure(ctx->device, vk_rt.world_blas, NULL);
        vk_rt.world_blas = VK_NULL_HANDLE;
    }
    vk_rt_destroy_buf(ctx, &vk_rt.world_blas_buf);
    vk_rt.world_blas_addr = 0;
#endif
    vk_rt_destroy_buf(ctx, &vk_rt.world_verts);
    vk_rt_destroy_buf(ctx, &vk_rt.world_tris);
    vk_rt_destroy_buf(ctx, &vk_rt.world_indices);
    vk_rt_destroy_buf(ctx, &vk_rt.world_bvh_nodes);
    vk_rt_destroy_buf(ctx, &vk_rt.world_bvh_tris);
    vk_rt.world_ready = false;
    vk_rt.world_blas_ready = false;
    vk_rt.world_vert_count = 0;
    vk_rt.world_tri_count = 0;
    vk_rt.world_opaque_tri_count = 0;
    vk_rt.world_base_mat_count = 0;
    vk_rt.world_base_tex_count = 0;
    vk_rt.world_bvh_node_count = 0;
    vk_rt.geom_vram_bytes = 0;
    vk_rt.prev_valid = false;
    vk_rt.still_frames = 0;
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_rt.slots[f].set0_initialized = false;
        vk_rt.slots[f].set1_sw_initialized = false;
    }
}

static void vk_rt_destroy_all_gpu(vk_context_t *ctx)
{
    if (!ctx || !ctx->device) {
        return;
    }
    if (vk_rt.resources_allocated) {
        VK_WaitForSubmittedFrames(ctx, "VK_RT_DestroyAll");
    }
    vk_rt_destroy_images(ctx);
    vk_rt_destroy_world_gpu(ctx);

    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_rt_frame_slot_t *s = &vk_rt.slots[f];
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
        if (s->dyn_blas && ctx->destroy_acceleration_structure) {
            ctx->destroy_acceleration_structure(ctx->device, s->dyn_blas, NULL);
            s->dyn_blas = VK_NULL_HANDLE;
        }
        if (s->tlas && ctx->destroy_acceleration_structure) {
            ctx->destroy_acceleration_structure(ctx->device, s->tlas, NULL);
            s->tlas = VK_NULL_HANDLE;
        }
        s->c_tlas = VK_NULL_HANDLE;
        vk_rt_destroy_buf(ctx, &s->dyn_blas_buf);
        vk_rt_destroy_buf(ctx, &s->tlas_buf);
        vk_rt_destroy_buf(ctx, &s->tlas_instances);
        vk_rt_destroy_buf(ctx, &s->scratch_buf);
        s->dyn_blas_addr = 0;
#endif
        vk_rt_destroy_buf(ctx, &s->ubo);
        vk_rt_destroy_buf(ctx, &s->dyn_verts);
        vk_rt_destroy_buf(ctx, &s->dyn_tris);
        vk_rt_destroy_buf(ctx, &s->dyn_indices);
        vk_rt_destroy_buf(ctx, &s->materials);
        vk_rt_destroy_buf(ctx, &s->lights);
        vk_rt_destroy_buf(ctx, &s->dyn_bvh_nodes);
        vk_rt_destroy_buf(ctx, &s->dyn_bvh_tris);
        s->set0_initialized = false;
        s->set1_sw_initialized = false;
    }

    if (vk_rt.pipe_hybrid_hw)    { vkDestroyPipeline(ctx->device, vk_rt.pipe_hybrid_hw, NULL);    vk_rt.pipe_hybrid_hw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_hybrid_sw)    { vkDestroyPipeline(ctx->device, vk_rt.pipe_hybrid_sw, NULL);    vk_rt.pipe_hybrid_sw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_pathtrace_hw) { vkDestroyPipeline(ctx->device, vk_rt.pipe_pathtrace_hw, NULL); vk_rt.pipe_pathtrace_hw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_pathtrace_sw) { vkDestroyPipeline(ctx->device, vk_rt.pipe_pathtrace_sw, NULL); vk_rt.pipe_pathtrace_sw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_refl_only_hw) { vkDestroyPipeline(ctx->device, vk_rt.pipe_refl_only_hw, NULL); vk_rt.pipe_refl_only_hw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_refl_only_sw) { vkDestroyPipeline(ctx->device, vk_rt.pipe_refl_only_sw, NULL); vk_rt.pipe_refl_only_sw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_refl_temporal)  { vkDestroyPipeline(ctx->device, vk_rt.pipe_refl_temporal, NULL);  vk_rt.pipe_refl_temporal = VK_NULL_HANDLE; }
    if (vk_rt.pipe_refl_atrous)    { vkDestroyPipeline(ctx->device, vk_rt.pipe_refl_atrous, NULL);    vk_rt.pipe_refl_atrous = VK_NULL_HANDLE; }
    if (vk_rt.pipe_refl_composite) { vkDestroyPipeline(ctx->device, vk_rt.pipe_refl_composite, NULL); vk_rt.pipe_refl_composite = VK_NULL_HANDLE; }
    if (vk_rt.pipe_liquid_refl_hw) { vkDestroyPipeline(ctx->device, vk_rt.pipe_liquid_refl_hw, NULL); vk_rt.pipe_liquid_refl_hw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_liquid_refl_sw) { vkDestroyPipeline(ctx->device, vk_rt.pipe_liquid_refl_sw, NULL); vk_rt.pipe_liquid_refl_sw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_temporal)     { vkDestroyPipeline(ctx->device, vk_rt.pipe_temporal, NULL);     vk_rt.pipe_temporal = VK_NULL_HANDLE; }
    if (vk_rt.pipe_atrous)       { vkDestroyPipeline(ctx->device, vk_rt.pipe_atrous, NULL);       vk_rt.pipe_atrous = VK_NULL_HANDLE; }
    if (vk_rt.pipe_composite)    { vkDestroyPipeline(ctx->device, vk_rt.pipe_composite, NULL);    vk_rt.pipe_composite = VK_NULL_HANDLE; }

    if (vk_rt.pipe_layout_hw)       { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_hw, NULL);       vk_rt.pipe_layout_hw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_sw)       { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_sw, NULL);       vk_rt.pipe_layout_sw = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_temporal) { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_temporal, NULL); vk_rt.pipe_layout_temporal = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_atrous)   { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_atrous, NULL);   vk_rt.pipe_layout_atrous = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_comp)     { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_comp, NULL);     vk_rt.pipe_layout_comp = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_refl_trace)    { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_refl_trace, NULL);    vk_rt.pipe_layout_refl_trace = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_refl_temporal) { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_refl_temporal, NULL); vk_rt.pipe_layout_refl_temporal = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_refl_atrous)   { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_refl_atrous, NULL);   vk_rt.pipe_layout_refl_atrous = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_refl_comp)     { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_refl_comp, NULL);     vk_rt.pipe_layout_refl_comp = VK_NULL_HANDLE; }
    if (vk_rt.pipe_layout_liquid_refl) { vkDestroyPipelineLayout(ctx->device, vk_rt.pipe_layout_liquid_refl, NULL); vk_rt.pipe_layout_liquid_refl = VK_NULL_HANDLE; }

    if (vk_rt.desc_pool)            { vkDestroyDescriptorPool(ctx->device, vk_rt.desc_pool, NULL);            vk_rt.desc_pool = VK_NULL_HANDLE; }
    if (vk_rt.set0_layout)          { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set0_layout, NULL);     vk_rt.set0_layout = VK_NULL_HANDLE; }
    if (vk_rt.set1_hw_layout)       { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set1_hw_layout, NULL);  vk_rt.set1_hw_layout = VK_NULL_HANDLE; }
    if (vk_rt.set1_sw_layout)       { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set1_sw_layout, NULL);  vk_rt.set1_sw_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_trace_layout)    { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_trace_layout, NULL);    vk_rt.set2_trace_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_temporal_layout) { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_temporal_layout, NULL); vk_rt.set2_temporal_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_atrous_layout)   { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_atrous_layout, NULL);   vk_rt.set2_atrous_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_comp_layout)     { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_comp_layout, NULL);     vk_rt.set2_comp_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_refl_trace_layout)    { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_refl_trace_layout, NULL);    vk_rt.set2_refl_trace_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_refl_temporal_layout) { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_refl_temporal_layout, NULL); vk_rt.set2_refl_temporal_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_refl_atrous_layout)   { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_refl_atrous_layout, NULL);   vk_rt.set2_refl_atrous_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_refl_comp_layout)     { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_refl_comp_layout, NULL);     vk_rt.set2_refl_comp_layout = VK_NULL_HANDLE; }
    if (vk_rt.set2_liquid_refl_layout) { vkDestroyDescriptorSetLayout(ctx->device, vk_rt.set2_liquid_refl_layout, NULL); vk_rt.set2_liquid_refl_layout = VK_NULL_HANDLE; }

    free(vk_rt.base_materials);    vk_rt.base_materials = NULL;
    free(vk_rt.base_mat_keys);     vk_rt.base_mat_keys = NULL;
    free(vk_rt.base_textures);     vk_rt.base_textures = NULL;
    free(vk_rt.frame_dyn_verts);   vk_rt.frame_dyn_verts = NULL;
    free(vk_rt.frame_dyn_tris);    vk_rt.frame_dyn_tris = NULL;
    free(vk_rt.frame_dyn_indices); vk_rt.frame_dyn_indices = NULL;
    free(vk_rt.frame_dyn_bvh_in);  vk_rt.frame_dyn_bvh_in = NULL;
    free(vk_rt.frame_materials);   vk_rt.frame_materials = NULL;
    free(vk_rt.frame_mat_keys);    vk_rt.frame_mat_keys = NULL;
    free(vk_rt.frame_textures);    vk_rt.frame_textures = NULL;
    free(vk_rt.frame_lights);      vk_rt.frame_lights = NULL;
    VK_RT_BvhFree(&vk_rt.dyn_bvh);

    vk_rt.resources_allocated = false;
    vk_rt.pipelines_ready = false;
    vk_rt.active_mode = VK_RT_MODE_OFF;
    vk_rt.active_backend = VK_RT_BACKEND_NONE;
    vk_rt.built_backend = VK_RT_BACKEND_NONE;
    vk_rt.frame_dyn_vert_count = 0u;
    vk_rt.frame_dyn_tri_count = 0u;
    vk_rt.frame_dyn_opaque_tri_count = 0u;
    vk_rt.frame_dyn_bvh_nodes = 0u;
    vk_rt.frame_light_count = 0u;
    vk_rt.frame_live_dlight_count = 0u;
    vk_rt.frame_mat_count = 0u;
    vk_rt.frame_tex_count = 0u;
    vk_rt.active_scale = 1.0f;
    vk_rt.frame_prepared = false;
    vk_rt.logged_activation = false;
}

static bool vk_rt_create_storage_layout(vk_context_t *ctx, uint32_t count, VkDescriptorSetLayout *out)
{
    VkDescriptorSetLayoutBinding bindings[16];
    for (uint32_t i = 0; i < count; ++i) {
        bindings[i] = (VkDescriptorSetLayoutBinding){
            .binding = i,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1u,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        };
    }
    VkDescriptorSetLayoutCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = count,
        .pBindings = bindings,
    };
    return vkCreateDescriptorSetLayout(ctx->device, &ci, NULL, out) == VK_SUCCESS;
}

static bool vk_rt_alloc_desc_set(vk_context_t *ctx, VkDescriptorSetLayout layout, VkDescriptorSet *out)
{
    VkDescriptorSetAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_rt.desc_pool,
        .descriptorSetCount = 1u,
        .pSetLayouts = &layout,
    };
    return vkAllocateDescriptorSets(ctx->device, &ai, out) == VK_SUCCESS;
}

static bool vk_rt_ensure_pipelines(vk_context_t *ctx, vk_rt_backend_t backend)
{
    if (vk_rt.pipelines_ready && vk_rt.built_backend == backend) {
        return true;
    }
    if (vk_rt.resources_allocated && vk_rt.built_backend != backend) {
        vk_rt_destroy_all_gpu(ctx);
    }

    const bool use_hw = (backend == VK_RT_BACKEND_HARDWARE);

    /* Allocate host scratch tables once when RT activates */
    vk_rt.base_mat_cap = VK_RT_MAX_MATERIALS;
    vk_rt.base_tex_cap = VK_RT_MAX_TEXTURES;
    vk_rt.base_materials    = (vk_rt_gpu_material_t *)calloc(VK_RT_MAX_MATERIALS, sizeof(vk_rt_gpu_material_t));
    vk_rt.base_mat_keys     = (vk_rt_mat_key_t *)calloc(VK_RT_MAX_MATERIALS, sizeof(vk_rt_mat_key_t));
    vk_rt.base_textures     = (vk_rt_tex_entry_t *)calloc(VK_RT_MAX_TEXTURES, sizeof(vk_rt_tex_entry_t));
    vk_rt.frame_dyn_verts   = (vk_rt_gpu_vertex_t *)malloc(VK_RT_MAX_DYN_VERTS * sizeof(vk_rt_gpu_vertex_t));
    vk_rt.frame_dyn_tris    = (vk_rt_gpu_tri_t *)malloc(VK_RT_MAX_DYN_TRIS * sizeof(vk_rt_gpu_tri_t));
    vk_rt.frame_dyn_indices = (uint32_t *)malloc(VK_RT_MAX_DYN_TRIS * 3u * sizeof(uint32_t));
    vk_rt.frame_dyn_bvh_in  = (vk_rt_bvh_input_tri_t *)malloc(VK_RT_MAX_DYN_TRIS * sizeof(vk_rt_bvh_input_tri_t));
    vk_rt.frame_materials   = (vk_rt_gpu_material_t *)malloc(VK_RT_MAX_MATERIALS * sizeof(vk_rt_gpu_material_t));
    vk_rt.frame_mat_keys    = (vk_rt_mat_key_t *)malloc(VK_RT_MAX_MATERIALS * sizeof(vk_rt_mat_key_t));
    vk_rt.frame_textures    = (vk_rt_tex_entry_t *)malloc(VK_RT_MAX_TEXTURES * sizeof(vk_rt_tex_entry_t));
    vk_rt.frame_lights      = (vk_rt_gpu_light_t *)malloc(VK_RT_MAX_LIGHTS * sizeof(vk_rt_gpu_light_t));
    VK_RT_BvhInit(&vk_rt.dyn_bvh);

    if (!vk_rt.base_materials || !vk_rt.base_mat_keys || !vk_rt.base_textures ||
        !vk_rt.frame_dyn_verts || !vk_rt.frame_dyn_tris || !vk_rt.frame_dyn_indices ||
        !vk_rt.frame_dyn_bvh_in || !vk_rt.frame_materials || !vk_rt.frame_mat_keys ||
        !vk_rt.frame_textures || !vk_rt.frame_lights) {
        vk_rt_destroy_all_gpu(ctx);
        return false;
    }

    /* Set 0: Scene UBO + SSBOs + Samplers + 2048 Bindless Textures.
     * Use UPDATE_AFTER_BIND_POOL when supported (matching vk_world MDI) so GPUs
     * whose non-UAB per-stage sampler limit is 64/200 (e.g. Intel Iris Xe)
     * evaluate against the UpdateAfterBind bindless descriptor limits cleanly. */
    const bool use_uab = ctx->descriptor_indexing_update_after_bind_supported;
    VkDescriptorSetLayoutBinding set0_bindings[14] = {
        { 0,  VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 3,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 4,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 5,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 6,  VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 7,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 8,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 9,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 10, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 12, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6u,                 VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 13, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_RT_MAX_TEXTURES, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorBindingFlagsEXT set0_flags[14] = { 0 };
    set0_flags[13] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT_EXT |
                     (use_uab ? VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT_EXT : 0u);
    VkDescriptorSetLayoutBindingFlagsCreateInfoEXT set0_flags_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO_EXT,
        .bindingCount = 14u,
        .pBindingFlags = set0_flags,
    };
    VkDescriptorSetLayoutCreateInfo set0_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &set0_flags_ci,
        .flags = use_uab ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT_EXT : 0u,
        .bindingCount = 14u,
        .pBindings = set0_bindings,
    };
    if (vkCreateDescriptorSetLayout(ctx->device, &set0_ci, NULL, &vk_rt.set0_layout) != VK_SUCCESS) {
        vk_rt_destroy_all_gpu(ctx);
        return false;
    }

    /* Set 1: Hardware TLAS OR Compute SAH BVH SSBOs */
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (use_hw) {
        VkDescriptorSetLayoutBinding b1 = {
            0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1u, VK_SHADER_STAGE_COMPUTE_BIT, NULL
        };
        VkDescriptorSetLayoutCreateInfo ci1 = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1u,
            .pBindings = &b1,
        };
        if (vkCreateDescriptorSetLayout(ctx->device, &ci1, NULL, &vk_rt.set1_hw_layout) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
#endif
    if (!use_hw) {
        VkDescriptorSetLayoutBinding b1[4] = {
            { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
            { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1u, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        };
        VkDescriptorSetLayoutCreateInfo ci1 = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 4u,
            .pBindings = b1,
        };
        if (vkCreateDescriptorSetLayout(ctx->device, &ci1, NULL, &vk_rt.set1_sw_layout) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }

    /* Set 2 layouts for Trace (6), Temporal (13), A-Trous (8), Composite (7),
     * Reflection-Only Trace (3), Temporal (8), A-Trous (5), Composite (4), and Liquid Refl (1) */
    if (!vk_rt_create_storage_layout(ctx, 6u,  &vk_rt.set2_trace_layout) ||
        !vk_rt_create_storage_layout(ctx, 13u, &vk_rt.set2_temporal_layout) ||
        !vk_rt_create_storage_layout(ctx, 8u,  &vk_rt.set2_atrous_layout) ||
        !vk_rt_create_storage_layout(ctx, 7u,  &vk_rt.set2_comp_layout) ||
        !vk_rt_create_storage_layout(ctx, 3u,  &vk_rt.set2_refl_trace_layout) ||
        !vk_rt_create_storage_layout(ctx, 8u,  &vk_rt.set2_refl_temporal_layout) ||
        !vk_rt_create_storage_layout(ctx, 5u,  &vk_rt.set2_refl_atrous_layout) ||
        !vk_rt_create_storage_layout(ctx, 4u,  &vk_rt.set2_refl_comp_layout) ||
        !vk_rt_create_storage_layout(ctx, 1u,  &vk_rt.set2_liquid_refl_layout)) {
        vk_rt_destroy_all_gpu(ctx);
        return false;
    }

    /* Descriptor Pool */
    VkDescriptorPoolSize pool_sizes[5];
    uint32_t pool_size_count = 0;
    pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_MAX_FRAMES_IN_FLIGHT * 2u
    };
    pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_MAX_FRAMES_IN_FLIGHT * 16u
    };
    pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_MAX_FRAMES_IN_FLIGHT * (VK_RT_MAX_TEXTURES + 16u)
    };
    pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_MAX_FRAMES_IN_FLIGHT * 224u
    };
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (use_hw) {
        pool_sizes[pool_size_count++] = (VkDescriptorPoolSize){
            VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_MAX_FRAMES_IN_FLIGHT * 2u
        };
    }
#endif
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = use_uab ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT_EXT : 0u,
        .maxSets = VK_MAX_FRAMES_IN_FLIGHT * 40u,
        .poolSizeCount = pool_size_count,
        .pPoolSizes = pool_sizes,
    };
    if (vkCreateDescriptorPool(ctx->device, &dpci, NULL, &vk_rt.desc_pool) != VK_SUCCESS) {
        vk_rt_destroy_all_gpu(ctx);
        return false;
    }

    /* Pipeline Layouts */
    if (use_hw) {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, vk_rt.set1_hw_layout, vk_rt.set2_trace_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_hw) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    } else {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, vk_rt.set1_sw_layout, vk_rt.set2_trace_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_sw) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }

    /* Denoise & Composite shaders use set=0 (binding 0 UBO) and set=2 (storage images).
     * Place a dummy/empty-compatible set=1 layout in slot 1 (set1_hw or set1_sw) so
     * descriptor set indices match set=0 and set=2 seamlessly! */
    VkDescriptorSetLayout set1_shared = use_hw ? vk_rt.set1_hw_layout : vk_rt.set1_sw_layout;
    {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_temporal_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_temporal) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkPushConstantRange pcr = {
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .offset = 0u,
            .size = sizeof(vk_rt_atrous_push_t),
        };
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_atrous_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
            .pushConstantRangeCount = 1u,
            .pPushConstantRanges = &pcr,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_atrous) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_comp_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_comp) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_refl_trace_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_refl_trace) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_refl_temporal_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_refl_temporal) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkPushConstantRange pcr = {
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .offset = 0u,
            .size = sizeof(vk_rt_atrous_push_t),
        };
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_refl_atrous_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
            .pushConstantRangeCount = 1u,
            .pPushConstantRanges = &pcr,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_refl_atrous) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_refl_comp_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_refl_comp) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    {
        VkDescriptorSetLayout ls[3] = { vk_rt.set0_layout, set1_shared, vk_rt.set2_liquid_refl_layout };
        VkPipelineLayoutCreateInfo pl = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3u,
            .pSetLayouts = ls,
        };
        if (vkCreatePipelineLayout(ctx->device, &pl, NULL, &vk_rt.pipe_layout_liquid_refl) != VK_SUCCESS) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }

    /* Compute Pipelines */
    if (use_hw) {
        vk_rt.pipe_hybrid_hw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_hw, vk_rt_hybrid_hw_comp_spv, vk_rt_hybrid_hw_comp_spv_size);
        vk_rt.pipe_pathtrace_hw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_hw, vk_rt_pathtrace_hw_comp_spv, vk_rt_pathtrace_hw_comp_spv_size);
        vk_rt.pipe_refl_only_hw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_refl_trace, vk_rt_refl_only_hw_comp_spv, vk_rt_refl_only_hw_comp_spv_size);
        vk_rt.pipe_liquid_refl_hw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_liquid_refl, vk_rt_liquid_refl_hw_comp_spv, vk_rt_liquid_refl_hw_comp_spv_size);
        if (!vk_rt.pipe_hybrid_hw || !vk_rt.pipe_pathtrace_hw ||
            !vk_rt.pipe_refl_only_hw || !vk_rt.pipe_liquid_refl_hw) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    } else {
        vk_rt.pipe_hybrid_sw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_sw, vk_rt_hybrid_sw_comp_spv, vk_rt_hybrid_sw_comp_spv_size);
        vk_rt.pipe_pathtrace_sw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_sw, vk_rt_pathtrace_sw_comp_spv, vk_rt_pathtrace_sw_comp_spv_size);
        vk_rt.pipe_refl_only_sw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_refl_trace, vk_rt_refl_only_sw_comp_spv, vk_rt_refl_only_sw_comp_spv_size);
        vk_rt.pipe_liquid_refl_sw = vk_rt_create_compute_pipeline(
            ctx, vk_rt.pipe_layout_liquid_refl, vk_rt_liquid_refl_sw_comp_spv, vk_rt_liquid_refl_sw_comp_spv_size);
        if (!vk_rt.pipe_hybrid_sw || !vk_rt.pipe_pathtrace_sw ||
            !vk_rt.pipe_refl_only_sw || !vk_rt.pipe_liquid_refl_sw) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }
    vk_rt.pipe_temporal = vk_rt_create_compute_pipeline(
        ctx, vk_rt.pipe_layout_temporal, vk_rt_denoise_temporal_comp_spv, vk_rt_denoise_temporal_comp_spv_size);
    vk_rt.pipe_atrous = vk_rt_create_compute_pipeline(
        ctx, vk_rt.pipe_layout_atrous, vk_rt_denoise_atrous_comp_spv, vk_rt_denoise_atrous_comp_spv_size);
    vk_rt.pipe_composite = vk_rt_create_compute_pipeline(
        ctx, vk_rt.pipe_layout_comp, vk_rt_composite_comp_spv, vk_rt_composite_comp_spv_size);
    vk_rt.pipe_refl_temporal = vk_rt_create_compute_pipeline(
        ctx, vk_rt.pipe_layout_refl_temporal, vk_rt_refl_temporal_comp_spv, vk_rt_refl_temporal_comp_spv_size);
    vk_rt.pipe_refl_atrous = vk_rt_create_compute_pipeline(
        ctx, vk_rt.pipe_layout_refl_atrous, vk_rt_refl_atrous_comp_spv, vk_rt_refl_atrous_comp_spv_size);
    vk_rt.pipe_refl_composite = vk_rt_create_compute_pipeline(
        ctx, vk_rt.pipe_layout_refl_comp, vk_rt_refl_composite_comp_spv, vk_rt_refl_composite_comp_spv_size);
    if (!vk_rt.pipe_temporal || !vk_rt.pipe_atrous || !vk_rt.pipe_composite ||
        !vk_rt.pipe_refl_temporal || !vk_rt.pipe_refl_atrous || !vk_rt.pipe_refl_composite) {
        vk_rt_destroy_all_gpu(ctx);
        return false;
    }

    /* Per-frame-slot descriptor sets and baseline host-coherent buffers */
    const VkBufferUsageFlags dyn_vb_u = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
        (use_hw ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0u)
#else
        0u
#endif
        ;
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_rt_frame_slot_t *s = &vk_rt.slots[f];
        bool ok = true;
        ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set0_layout, &s->set0_scene);
        if (use_hw) {
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set1_hw_layout, &s->set1_accel_hw);
        } else {
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set1_sw_layout, &s->set1_accel_sw);
        }
        for (uint32_t h = 0; h < 2u; ++h) {
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_trace_layout, &s->set2_trace[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_temporal_layout, &s->set2_temporal[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_atrous_layout, &s->set2_atrous_from_hist[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_atrous_layout, &s->set2_atrous_ping_to_pong[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_atrous_layout, &s->set2_atrous_pong_to_ping[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_comp_layout, &s->set2_comp_from_hist[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_comp_layout, &s->set2_comp_from_ping[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_comp_layout, &s->set2_comp_from_pong[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_trace_layout, &s->set2_refl_trace[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_temporal_layout, &s->set2_refl_temporal[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_atrous_layout, &s->set2_refl_atrous_from_hist[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_atrous_layout, &s->set2_refl_atrous_ping_to_pong[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_atrous_layout, &s->set2_refl_atrous_pong_to_ping[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_comp_layout, &s->set2_refl_comp_from_hist[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_comp_layout, &s->set2_refl_comp_from_ping[h]);
            ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_refl_comp_layout, &s->set2_refl_comp_from_pong[h]);
        }
        ok = ok && vk_rt_alloc_desc_set(ctx, vk_rt.set2_liquid_refl_layout, &s->set2_liquid_refl);

        ok = ok && vk_rt_ensure_host_buf(ctx, &s->ubo, sizeof(vk_rt_frame_ubo_t),
                                         VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, false);
        ok = ok && vk_rt_ensure_host_buf(ctx, &s->dyn_verts, 16384u * sizeof(vk_rt_gpu_vertex_t),
                                         dyn_vb_u, use_hw);
        ok = ok && vk_rt_ensure_host_buf(ctx, &s->dyn_tris, 16384u * sizeof(vk_rt_gpu_tri_t),
                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        ok = ok && vk_rt_ensure_host_buf(ctx, &s->dyn_indices, 49152u * sizeof(uint32_t),
                                         dyn_vb_u, use_hw);
        ok = ok && vk_rt_ensure_host_buf(ctx, &s->materials, 512u * sizeof(vk_rt_gpu_material_t),
                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        ok = ok && vk_rt_ensure_host_buf(ctx, &s->lights, 256u * sizeof(vk_rt_gpu_light_t),
                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        if (!use_hw) {
            ok = ok && vk_rt_ensure_host_buf(ctx, &s->dyn_bvh_nodes, 8192u * sizeof(vk_rt_bvh_node_t),
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
            ok = ok && vk_rt_ensure_host_buf(ctx, &s->dyn_bvh_tris, 16384u * sizeof(vk_rt_bvh_tri_t),
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        }
        if (!ok) {
            vk_rt_destroy_all_gpu(ctx);
            return false;
        }
    }

    vk_rt.resources_allocated = true;
    vk_rt.pipelines_ready = true;
    vk_rt.built_backend = backend;
    return true;
}

/* ============================================================================
 * Static World BSP Extraction + BLAS / SAH BVH Construction (Once Per Map)
 * ============================================================================ */

static uint32_t vk_rt_bsp_surfedge_vert(const bsp_t *bsp, const msurfedge_t *se)
{
    return bsp->edges[se->edge].v[se->vert];
}

#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
static VkDeviceAddress vk_rt_align_addr(VkDeviceAddress addr, uint32_t align)
{
    if (align <= 1u) {
        return addr;
    }
    const VkDeviceAddress mask = (VkDeviceAddress)(align - 1u);
    return (addr + mask) & ~mask;
}

static bool vk_rt_build_world_blas(vk_context_t *ctx)
{
    if (!ctx->create_acceleration_structure || !ctx->get_as_build_sizes ||
        !ctx->get_as_device_address || !ctx->cmd_build_acceleration_structures ||
        vk_rt.world_tri_count == 0u || vk_rt.world_vert_count == 0u) {
        return false;
    }

    const uint32_t opaque_tris = min(vk_rt.world_opaque_tri_count, vk_rt.world_tri_count);
    const uint32_t special_tris = vk_rt.world_tri_count - opaque_tris;

    VkAccelerationStructureGeometryKHR geoms[2];
    memset(geoms, 0, sizeof(geoms));
    for (int g = 0; g < 2; ++g) {
        geoms[g] = (VkAccelerationStructureGeometryKHR){
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
            .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
            .flags = (g == 0) ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0u,
            .geometry.triangles = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                .vertexData.deviceAddress = vk_rt.world_verts.device_addr,
                .vertexStride = sizeof(vk_rt_gpu_vertex_t),
                .maxVertex = vk_rt.world_vert_count - 1u,
                .indexType = VK_INDEX_TYPE_UINT32,
                .indexData.deviceAddress = vk_rt.world_indices.device_addr,
            },
        };
    }
    VkAccelerationStructureBuildGeometryInfoKHR binfo = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 2u,
        .pGeometries = geoms,
    };
    uint32_t prim_counts[2] = { opaque_tris, special_tris };
    VkAccelerationStructureBuildSizesInfoKHR sizes = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
    };
    ctx->get_as_build_sizes(ctx->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                            &binfo, prim_counts, &sizes);

    if (!vk_rt_create_buf(ctx, sizes.accelerationStructureSize,
                          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false,
                          &vk_rt.world_blas_buf)) {
        return false;
    }
    VkAccelerationStructureCreateInfoKHR asci = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = vk_rt.world_blas_buf.buffer,
        .offset = 0u,
        .size = sizes.accelerationStructureSize,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
    };
    if (ctx->create_acceleration_structure(ctx->device, &asci, NULL, &vk_rt.world_blas) != VK_SUCCESS) {
        return false;
    }

    const uint32_t scratch_align = max(ctx->rt_min_scratch_alignment, 256u);
    vk_rt_buf_t scratch = {0};
    if (!vk_rt_create_buf(ctx, sizes.buildScratchSize + scratch_align,
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false, &scratch)) {
        return false;
    }

    binfo.dstAccelerationStructure = vk_rt.world_blas;
    binfo.scratchData.deviceAddress = vk_rt_align_addr(scratch.device_addr, scratch_align);
    VkAccelerationStructureBuildRangeInfoKHR ranges[2] = {
        {
            .primitiveCount = opaque_tris,
            .primitiveOffset = 0u,
            .firstVertex = 0u,
            .transformOffset = 0u,
        },
        {
            .primitiveCount = special_tris,
            .primitiveOffset = (special_tris > 0u)
                ? (opaque_tris * 3u * (uint32_t)sizeof(uint32_t)) : 0u,
            .firstVertex = 0u,
            .transformOffset = 0u,
        },
    };
    const VkAccelerationStructureBuildRangeInfoKHR *prange = ranges;

    VkCommandBuffer cmd = vk_rt_begin_oneshot(ctx);
    if (!cmd) {
        vk_rt_destroy_buf(ctx, &scratch);
        return false;
    }
    ctx->cmd_build_acceleration_structures(cmd, 1u, &binfo, &prange);
    bool ok = vk_rt_end_oneshot(ctx, cmd);
    vk_rt_destroy_buf(ctx, &scratch);
    if (!ok) {
        return false;
    }

    VkAccelerationStructureDeviceAddressInfoKHR dai = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = vk_rt.world_blas,
    };
    vk_rt.world_blas_addr = ctx->get_as_device_address(ctx->device, &dai);
    vk_rt.geom_vram_bytes += (uint64_t)vk_rt.world_blas_buf.size;
    vk_rt.world_blas_ready = (vk_rt.world_blas_addr != 0);
    return vk_rt.world_blas_ready;
}
#endif

static bool vk_rt_build_world(vk_context_t *ctx, const bsp_t *bsp, vk_rt_backend_t backend)
{
    if (!ctx || !bsp || !bsp->faces || !bsp->vertices || !bsp->edges || !bsp->surfedges ||
        bsp->numfaces <= 0) {
        return false;
    }
    const uint32_t cur_pbr_gen = VK_PBR_GetResourceGeneration();
    const int cur_pbr_mode = R_Material_GetMode();
    r_pbr_frame_params_t cur_pbr_fp;
    R_Material_GetFrameParams(&cur_pbr_fp);
    if (vk_rt.world_ready && vk_rt.world_bsp == bsp &&
        vk_rt.built_backend == backend &&
        vk_rt.world_pbr_gen == cur_pbr_gen &&
        vk_rt.world_pbr_mode == cur_pbr_mode &&
        fabsf(vk_rt.world_normal_scale - cur_pbr_fp.normal_scale) < 0.005f) {
        return true;
    }

    VK_WaitForSubmittedFrames(ctx, "VK_RT_BuildWorld");
    vk_rt_destroy_world_gpu(ctx);

    const bool use_hw = (backend == VK_RT_BACKEND_HARDWARE);

    /* Reset base texture & material tables (slot 0 = white default) */
    vk_rt.world_base_tex_count = 1u;
    vk_rt.base_textures[0] = (vk_rt_tex_entry_t){
        .view = VK_UI_GetWhiteImageView(),
        .sampler = VK_UI_GetMaterialRepeatSampler(),
    };
    vk_rt.world_base_mat_count = 1u;
    memset(&vk_rt.base_materials[0], 0, sizeof(vk_rt.base_materials[0]));
    memset(&vk_rt.base_mat_keys[0], 0, sizeof(vk_rt.base_mat_keys[0]));
    vk_rt.base_materials[0].pbr_params[0] = 0.80f;
    vk_rt.base_materials[0].pbr_params[3] = 1.0f;
    vk_rt.base_materials[0].color_u32 = COLOR_WHITE.u32;

    /* Count world model faces (model 0 only; inline bmodels 1..N are dynamic entities!) */
    int face_start = 0;
    int face_count = bsp->numfaces;
    if (bsp->models && bsp->nummodels > 0 && bsp->models[0].firstface && bsp->models[0].numfaces > 0) {
        face_start = (int)(bsp->models[0].firstface - bsp->faces);
        face_count = bsp->models[0].numfaces;
        if (face_start < 0 || face_start + face_count > bsp->numfaces) {
            face_start = 0;
            face_count = bsp->numfaces;
        }
    }

    uint32_t est_verts = 0, est_tris = 0;
    for (int f = face_start; f < face_start + face_count; ++f) {
        const mface_t *face = &bsp->faces[f];
        if (!face->texinfo || !face->firstsurfedge || face->numsurfedges < 3 || !face->plane) {
            continue;
        }
        const surfflags_t sf = face->drawflags | face->texinfo->draw_flags;
        if (sf & SURF_NODRAW) {
            continue;
        }
        est_verts += (uint32_t)face->numsurfedges;
        est_tris += (uint32_t)(face->numsurfedges - 2);
    }
    if (est_tris == 0u || est_verts == 0u) {
        return false;
    }

    vk_rt_gpu_vertex_t *verts = (vk_rt_gpu_vertex_t *)malloc((size_t)est_verts * sizeof(*verts));
    vk_rt_gpu_tri_t    *tris  = (vk_rt_gpu_tri_t *)malloc((size_t)est_tris * sizeof(*tris));
    uint32_t           *indices = (uint32_t *)malloc((size_t)est_tris * 3u * sizeof(uint32_t));
    vk_rt_bvh_input_tri_t *bvh_in = !use_hw
        ? (vk_rt_bvh_input_tri_t *)malloc((size_t)est_tris * sizeof(*bvh_in))
        : NULL;

    if (!verts || !tris || !indices || (!use_hw && !bvh_in)) {
        free(verts); free(tris); free(indices); free(bvh_in);
        return false;
    }

    uint32_t v_out = 0u;
    uint32_t t_out = 0u;

    for (int f = face_start; f < face_start + face_count; ++f) {
        const mface_t *face = &bsp->faces[f];
        if (!face->texinfo || !face->firstsurfedge || face->numsurfedges < 3 || !face->plane) {
            continue;
        }
        const surfflags_t sf = face->texinfo->draw_flags;
        const surfflags_t df = face->drawflags | sf;
        if (df & SURF_NODRAW) {
            continue;
        }
        /* Non-liquid transparent glass stays in raster overlay so we can see through it cleanly */
        if ((sf & SURF_TRANS_MASK) && !(sf & SURF_WARP) && !(sf & SURF_SKY)) {
            continue;
        }

        qhandle_t tex_handle = 0;
        vec2_t inv_size = { 1.0f / 64.0f, 1.0f / 64.0f };
        uint32_t vflags = 0u;
        uint8_t liquid_kind = 0u;
        const bool have_face = VK_World_GetRtFaceInfo(f, &tex_handle, inv_size, &vflags, &liquid_kind);
        /* Skip non-rendered faces (hint/skip/clip/scripted-alpha/missing material) so
         * invisible BSP helper faces never appear as solid white geometry or block rays. */
        if (!have_face || (!(sf & SURF_SKY) && tex_handle == 0)) {
            continue;
        }

        uint32_t mflags = 0u;
        float emissive_str = 0.0f;
        if (sf & SURF_SKY) {
            mflags |= VK_RT_MAT_SKY | VK_RT_MAT_TWOSIDED;
        } else {
            if ((sf & SURF_ALPHATEST) || VK_World_FaceIsAlphaCutout(face)) {
                mflags |= VK_RT_MAT_ALPHATEST | VK_RT_MAT_TWOSIDED;
            }
            if (sf & SURF_FLOWING) {
                mflags |= VK_RT_MAT_FLOWING;
            }
            if (sf & SURF_WARP) {
                mflags |= VK_RT_MAT_LIQUID | VK_RT_MAT_TWOSIDED;
                if (liquid_kind == 2u) {
                    mflags |= VK_RT_MAT_LAVA | VK_RT_MAT_EMISSIVE;
                    emissive_str = 1.6f;
                } else if (liquid_kind == 1u) {
                    mflags |= VK_RT_MAT_SLIME | VK_RT_MAT_EMISSIVE;
                    emissive_str = 0.45f;
                } else {
                    mflags |= VK_RT_MAT_WATER;
                }
            }
            if ((sf & SURF_LIGHT) && !(sf & SURF_WARP)) {
                mflags |= VK_RT_MAT_EMISSIVE;
                const float val = (float)face->texinfo->c.value;
                emissive_str = Q_clipf(val > 1.0f ? (val / 220.0f) : 1.4f, 0.85f, 5.0f);
            }
            if (face->lightmap != NULL && !(sf & SURF_WARP)) {
                mflags |= VK_RT_MAT_LIGHTMAPPED;
            }
        }

        const uint32_t mat_id = vk_rt_register_material(
            vk_rt.base_materials, vk_rt.base_mat_keys,
            &vk_rt.world_base_mat_count, vk_rt.base_mat_cap,
            vk_rt.base_textures, &vk_rt.world_base_tex_count, vk_rt.base_tex_cap,
            tex_handle, mflags, sf, liquid_kind, emissive_str, COLOR_WHITE.u32);

        vec3_t face_normal;
        VectorCopy(face->plane->normal, face_normal);
        if (face->drawflags & DSURF_PLANEBACK) {
            VectorInverse(face_normal);
        }

        const msurfedge_t *surfedges = face->firstsurfedge;
        const uint32_t first_v = v_out;
        bool face_ok = true;
        for (int e = 0; e < face->numsurfedges; ++e) {
            if (surfedges[e].edge >= (uint32_t)bsp->numedges) {
                face_ok = false;
                break;
            }
            const uint32_t vi = vk_rt_bsp_surfedge_vert(bsp, &surfedges[e]);
            if (vi >= (uint32_t)bsp->numvertices) {
                face_ok = false;
                break;
            }
            const vec3_t *pt = &bsp->vertices[vi].point;
            const double tc_s = (double)(*pt)[0] * face->texinfo->axis[0][0] +
                                (double)(*pt)[1] * face->texinfo->axis[0][1] +
                                (double)(*pt)[2] * face->texinfo->axis[0][2] +
                                face->texinfo->offset[0];
            const double tc_t = (double)(*pt)[0] * face->texinfo->axis[1][0] +
                                (double)(*pt)[1] * face->texinfo->axis[1][1] +
                                (double)(*pt)[2] * face->texinfo->axis[1][2] +
                                face->texinfo->offset[1];
            vec2_t lm_uv = { 0.0f, 0.0f };
            if (mflags & VK_RT_MAT_LIGHTMAPPED) {
                VK_World_GetFaceLightmapUV(face, *pt, lm_uv);
            }
            vec3_t vn;
            VectorCopy(face_normal, vn);
            if (bsp->normals.normals && bsp->normals.normal_indices && bsp->normals.num_normals > 0) {
                const size_t nbase = (size_t)(face->firstsurfedge - bsp->surfedges);
                if (nbase + (size_t)e < (size_t)bsp->numsurfedges) {
                    const uint32_t nidx = bsp->normals.normal_indices[nbase + (size_t)e];
                    if (nidx < bsp->normals.num_normals) {
                        VectorCopy(bsp->normals.normals[nidx], vn);
                    }
                }
            }
            verts[v_out++] = (vk_rt_gpu_vertex_t){
                .pos = { (*pt)[0], (*pt)[1], (*pt)[2] },
                .u = (float)(tc_s * inv_size[0]),
                .normal = { vn[0], vn[1], vn[2] },
                .v = (float)(tc_t * inv_size[1]),
                .lm_u = lm_uv[0],
                .lm_v = lm_uv[1],
                .color = COLOR_WHITE.u32,
                .flags = mflags,
            };
        }
        if (!face_ok) {
            v_out = first_v;
            continue;
        }

        for (int j = 1; j < face->numsurfedges - 1; ++j) {
            const uint32_t i0 = first_v;
            const uint32_t i1 = first_v + (uint32_t)j;
            const uint32_t i2 = first_v + (uint32_t)(j + 1);
            const uint32_t ti = t_out++;
            tris[ti] = (vk_rt_gpu_tri_t){ i0, i1, i2, mat_id };
        }
    }

    if (t_out == 0u || v_out == 0u) {
        free(verts); free(tris); free(indices); free(bvh_in);
        return false;
    }

    /* Partition triangles into opaque [0..world_opaque_tri_count) and special
     * [world_opaque_tri_count..t_out) so HW RT BLAS marks Geometry 0 opaque. */
    vk_rt.world_opaque_tri_count = vk_rt_partition_tris(
        tris, t_out, vk_rt.base_materials, vk_rt.world_base_mat_count);
    for (uint32_t ti = 0u; ti < t_out; ++ti) {
        const vk_rt_gpu_tri_t *tr = &tris[ti];
        indices[ti * 3u + 0u] = tr->i0;
        indices[ti * 3u + 1u] = tr->i1;
        indices[ti * 3u + 2u] = tr->i2;
        if (!use_hw) {
            vk_rt_bvh_input_tri_t *bi = &bvh_in[ti];
            memcpy(bi->p0, verts[tr->i0].pos, sizeof(bi->p0));
            memcpy(bi->p1, verts[tr->i1].pos, sizeof(bi->p1));
            memcpy(bi->p2, verts[tr->i2].pos, sizeof(bi->p2));
            bi->tri_index = ti;
            bi->mat_id = tr->mat_id;
            bi->flags = (tr->mat_id < vk_rt.world_base_mat_count)
                ? vk_rt.base_materials[tr->mat_id].mat_flags : 0u;
        }
    }

    const VkBufferUsageFlags vb_u = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
        (use_hw ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0u)
#else
        0u
#endif
        ;

    bool ok = true;
    ok = ok && vk_rt_upload_device_buf(ctx, verts, (VkDeviceSize)v_out * sizeof(*verts),
                                       vb_u, use_hw, &vk_rt.world_verts);
    ok = ok && vk_rt_upload_device_buf(ctx, tris, (VkDeviceSize)t_out * sizeof(*tris),
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &vk_rt.world_tris);
    if (use_hw) {
        ok = ok && vk_rt_upload_device_buf(ctx, indices, (VkDeviceSize)t_out * 3u * sizeof(uint32_t),
                                           vb_u, true, &vk_rt.world_indices);
    }

    vk_rt.world_vert_count = v_out;
    vk_rt.world_tri_count = t_out;
    vk_rt.geom_vram_bytes = (uint64_t)vk_rt.world_verts.size +
                            (uint64_t)vk_rt.world_tris.size +
                            (uint64_t)vk_rt.world_indices.size;

    if (ok && !use_hw) {
        vk_rt_bvh_t wbvh;
        VK_RT_BvhInit(&wbvh);
        ok = VK_RT_BvhBuild(&wbvh, bvh_in, t_out) && wbvh.num_nodes > 0u;
        if (ok) {
            vk_rt.world_bvh_node_count = wbvh.num_nodes;
            ok = ok && vk_rt_upload_device_buf(
                ctx, wbvh.nodes, (VkDeviceSize)wbvh.num_nodes * sizeof(vk_rt_bvh_node_t),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &vk_rt.world_bvh_nodes);
            ok = ok && vk_rt_upload_device_buf(
                ctx, wbvh.tris, (VkDeviceSize)wbvh.num_tris * sizeof(vk_rt_bvh_tri_t),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, &vk_rt.world_bvh_tris);
            vk_rt.geom_vram_bytes += (uint64_t)vk_rt.world_bvh_nodes.size +
                                     (uint64_t)vk_rt.world_bvh_tris.size;
        }
        VK_RT_BvhFree(&wbvh);
    }

    free(verts);
    free(tris);
    free(indices);
    free(bvh_in);

    if (!ok) {
        vk_rt_destroy_world_gpu(ctx);
        return false;
    }

#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (use_hw && !vk_rt_build_world_blas(ctx)) {
        vk_rt_destroy_world_gpu(ctx);
        return false;
    }
#endif

    vk_rt.world_bsp = bsp;
    vk_rt.world_pbr_gen = cur_pbr_gen;
    vk_rt.world_pbr_mode = cur_pbr_mode;
    vk_rt.world_normal_scale = cur_pbr_fp.normal_scale;
    vk_rt.world_ready = true;
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        vk_rt.slots[f].set0_initialized = false;
    }
    return true;
}

/* ============================================================================
 * Per-Frame Dynamic Entity Collection & Light Table Gathering
 * ============================================================================ */

static bool vk_rt_emit_dyn_tri_cb(const vk_entity_rt_tri_t *tri, void *userdata)
{
    (void)userdata;
    if (!tri || vk_rt.frame_dyn_tri_count >= VK_RT_MAX_DYN_TRIS ||
        vk_rt.frame_dyn_vert_count + 3u > VK_RT_MAX_DYN_VERTS) {
        return false;
    }
    uint32_t mflags = 0u;
    float emissive_str = 0.0f;
    if (tri->is_alphatest)   mflags |= VK_RT_MAT_ALPHATEST | VK_RT_MAT_TWOSIDED;
    if (tri->is_fullbright)  mflags |= VK_RT_MAT_FULLBRIGHT;
    if (tri->is_twosided)    mflags |= VK_RT_MAT_TWOSIDED;
    if (tri->is_viewer_body) mflags |= VK_RT_MAT_VIEWERBODY;
    if (tri->is_no_shadow)   mflags |= VK_RT_MAT_NOSHADOW;
    if (tri->has_lightmap && !(tri->surf_flags & SURF_WARP)) mflags |= VK_RT_MAT_LIGHTMAPPED;
    if (tri->surf_flags & SURF_FLOWING) mflags |= VK_RT_MAT_FLOWING;
    if (tri->surf_flags & SURF_WARP) {
        mflags |= VK_RT_MAT_LIQUID | VK_RT_MAT_TWOSIDED;
        if (tri->liquid_kind == 2u) {
            mflags |= VK_RT_MAT_LAVA | VK_RT_MAT_EMISSIVE;
            emissive_str = 1.6f;
        } else if (tri->liquid_kind == 1u) {
            mflags |= VK_RT_MAT_SLIME | VK_RT_MAT_EMISSIVE;
            emissive_str = 0.45f;
        } else {
            mflags |= VK_RT_MAT_WATER;
        }
    } else if (tri->surf_flags & SURF_LIGHT) {
        mflags |= VK_RT_MAT_EMISSIVE;
        emissive_str = 1.5f;
    }

    const uint32_t mat_id = vk_rt_register_material(
        vk_rt.frame_materials, vk_rt.frame_mat_keys,
        &vk_rt.frame_mat_count, vk_rt.base_mat_cap,
        vk_rt.frame_textures, &vk_rt.frame_tex_count, vk_rt.base_tex_cap,
        tri->skin, mflags, tri->surf_flags, tri->liquid_kind, emissive_str, tri->color_u32);

    const uint32_t base_v = vk_rt.frame_dyn_vert_count;
    for (int k = 0; k < 3; ++k) {
        vk_rt.frame_dyn_verts[base_v + (uint32_t)k] = (vk_rt_gpu_vertex_t){
            .pos = { tri->pos[k][0], tri->pos[k][1], tri->pos[k][2] },
            .u = tri->uv[k][0],
            .normal = { tri->normal[k][0], tri->normal[k][1], tri->normal[k][2] },
            .v = tri->uv[k][1],
            .lm_u = tri->lm_uv[k][0],
            .lm_v = tri->lm_uv[k][1],
            .color = tri->color_u32,
            .flags = mflags,
        };
    }
    vk_rt.frame_dyn_vert_count += 3u;

    const uint32_t ti = vk_rt.frame_dyn_tri_count++;
    vk_rt.frame_dyn_tris[ti] = (vk_rt_gpu_tri_t){ base_v, base_v + 1u, base_v + 2u, mat_id };
    return true;
}

static void vk_rt_gather_lights(const refdef_t *fd, const bsp_t *bsp)
{
    vk_rt.frame_light_count = 0u;
    vk_rt.frame_live_dlight_count = 0u;
    if (!fd || !vk_rt.frame_lights) {
        return;
    }

    /* 1. Live game dlights (muzzle flashes, rockets, explosions, flashlight, q2re shadowlights) */
    if (fd->dlights && fd->num_dlights > 0) {
        for (int i = 0; i < fd->num_dlights && vk_rt.frame_light_count < VK_RT_MAX_LIGHTS; ++i) {
            const dlight_t *dl = &fd->dlights[i];
            if (dl->radius <= 1.0f || dl->intensity <= 0.001f) {
                continue;
            }
            if (!isfinite(dl->origin[0]) || !isfinite(dl->origin[1]) || !isfinite(dl->origin[2])) {
                continue;
            }
            vk_rt_gpu_light_t *dst = &vk_rt.frame_lights[vk_rt.frame_light_count++];
            dst->pos_radius[0] = dl->origin[0];
            dst->pos_radius[1] = dl->origin[1];
            dst->pos_radius[2] = dl->origin[2];
            dst->pos_radius[3] = Q_clipf(dl->radius, 16.0f, 4096.0f);
            dst->color_intensity[0] = max(dl->color[0], 0.0f);
            dst->color_intensity[1] = max(dl->color[1], 0.0f);
            dst->color_intensity[2] = max(dl->color[2], 0.0f);
            dst->color_intensity[3] = Q_clipf(dl->intensity, 0.01f, 32.0f);
            if (dl->light_type == DLIGHT_SPOT && dl->conecos > -1.0f) {
                dst->dir_cone[0] = dl->cone[0];
                dst->dir_cone[1] = dl->cone[1];
                dst->dir_cone[2] = dl->cone[2];
                dst->dir_cone[3] = dl->conecos;
            } else {
                dst->dir_cone[0] = 0.0f;
                dst->dir_cone[1] = 0.0f;
                dst->dir_cone[2] = -1.0f;
                dst->dir_cone[3] = -2.0f;
            }
            dst->params[0] = Q_clipf(dl->radius * 0.03f, 2.5f, 14.0f);
            dst->params[1] = (dl->light_type == DLIGHT_SPOT) ? 1.0f : 3.0f;
            dst->params[2] = dst->color_intensity[3] * dst->pos_radius[3];
            dst->params[3] = 1.0f; /* live dynamic light marker */
        }
    }

    const uint32_t base_n = vk_rt.frame_light_count;
    vk_rt.frame_live_dlight_count = base_n;

    /* 2. Extracted BSP entity, emissive SURF_LIGHT, and sidecar lights (deduplicated) */
    uint32_t ext_count = 0u;
    const r_map_light_t *ext_lights = R_MapLights_GetExtractedLights(&ext_count);
    if (!ext_lights || ext_count == 0u) {
        return;
    }

    visrow_t cam_pvs;
    bool has_pvs = false;
    if (bsp && bsp->vis && bsp->nodes) {
        const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, fd->vieworg);
        if (leaf && leaf->cluster >= 0) {
            BSP_ClusterVis(bsp, &cam_pvs, leaf->cluster, DVIS_PVS);
            has_pvs = true;
        }
    }

    const float max_dist2 = 2200.0f * 2200.0f;

    for (uint32_t i = 0; i < ext_count && vk_rt.frame_light_count < VK_RT_MAX_LIGHTS; ++i) {
        const r_map_light_t *ml = &ext_lights[i];
        float style_w = 1.0f;
        if (fd->lightstyles && (unsigned)ml->lightstyle < MAX_LIGHTSTYLES) {
            style_w = fd->lightstyles[ml->lightstyle].white;
            if (!isfinite(style_w)) {
                style_w = 1.0f;
            }
            if (style_w <= 0.01f) {
                continue;
            }
            style_w = Q_clipf(style_w, 0.0f, 3.0f);
        } else if (ml->start_off) {
            continue;
        }
        const float d2 = DistanceSquared(fd->vieworg, ml->origin);
        const float reach = ml->radius + 1350.0f;
        if (d2 > max_dist2 || d2 > reach * reach) {
            continue;
        }
        if (has_pvs && ml->leaf_cluster >= 0 &&
            (ml->leaf_cluster >> 3) < bsp->visrowsize &&
            !Q_IsBitSet(cam_pvs.b, ml->leaf_cluster)) {
            continue;
        }
        bool dup = false;
        for (uint32_t k = 0; k < base_n; ++k) {
            const float *lo = vk_rt.frame_lights[k].pos_radius;
            const float dx = lo[0] - ml->origin[0];
            const float dy = lo[1] - ml->origin[1];
            const float dz = lo[2] - ml->origin[2];
            if (dx * dx + dy * dy + dz * dz < (40.0f * 40.0f)) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        vk_rt_gpu_light_t *dst = &vk_rt.frame_lights[vk_rt.frame_light_count++];
        dst->pos_radius[0] = ml->origin[0];
        dst->pos_radius[1] = ml->origin[1];
        dst->pos_radius[2] = ml->origin[2];
        dst->pos_radius[3] = Q_clipf(ml->radius, 32.0f, 4096.0f);
        dst->color_intensity[0] = max(ml->color[0], 0.0f);
        dst->color_intensity[1] = max(ml->color[1], 0.0f);
        dst->color_intensity[2] = max(ml->color[2], 0.0f);
        dst->color_intensity[3] = Q_clipf(ml->intensity * style_w, 0.05f, 32.0f);
        if (ml->is_spot) {
            dst->dir_cone[0] = ml->direction[0];
            dst->dir_cone[1] = ml->direction[1];
            dst->dir_cone[2] = ml->direction[2];
            dst->dir_cone[3] = ml->cone_cos;
        } else {
            dst->dir_cone[0] = 0.0f;
            dst->dir_cone[1] = 0.0f;
            dst->dir_cone[2] = -1.0f;
            dst->dir_cone[3] = -2.0f;
        }
        const float src_r = (ml->source == R_MAPLIGHT_EMISSIVE && ml->area > 1.0f)
            ? Q_clipf(sqrtf(ml->area) * 0.35f, 4.0f, 24.0f)
            : Q_clipf(ml->radius * 0.035f, 3.0f, 14.0f);
        dst->params[0] = src_r;
        dst->params[1] = ml->is_spot ? 1.0f : (ml->source == R_MAPLIGHT_EMISSIVE ? 2.0f : 0.0f);
        dst->params[2] = dst->color_intensity[3] * dst->pos_radius[3];
        dst->params[3] = 0.0f;
    }
}

/* ============================================================================
 * Public Lifecycle & Frame Preparation
 * ============================================================================ */

bool VK_RT_Init(vk_context_t *ctx)
{
    memset(&vk_rt, 0, sizeof(vk_rt));
    vk_rt.ctx = ctx;
    vk_rt.initialized = (ctx != NULL);
    return vk_rt.initialized;
}

void VK_RT_Shutdown(vk_context_t *ctx)
{
    if (!vk_rt.initialized) {
        return;
    }
    vk_rt_destroy_all_gpu(ctx ? ctx : vk_rt.ctx);
    memset(&vk_rt, 0, sizeof(vk_rt));
}

void VK_RT_CreateSwapchainResources(vk_context_t *ctx)
{
    (void)ctx;
    vk_rt.prev_valid = false;
    vk_rt.still_frames = 0;
}

void VK_RT_DestroySwapchainResources(vk_context_t *ctx)
{
    if (!vk_rt.initialized) {
        return;
    }
    vk_rt_destroy_images(ctx ? ctx : vk_rt.ctx);
}

void VK_RT_OnMapChanged(const bsp_t *bsp)
{
    if (!vk_rt.initialized) {
        return;
    }
    if (vk_rt.world_ready && vk_rt.world_bsp != bsp) {
        VK_WaitForSubmittedFrames(vk_rt.ctx, "VK_RT_OnMapChanged");
        vk_rt_destroy_world_gpu(vk_rt.ctx);
    }
    vk_rt.world_bsp = bsp;
    vk_rt.prev_valid = false;
    vk_rt.still_frames = 0;
}

void VK_RT_OnSkyChanged(void)
{
    if (!vk_rt.initialized) {
        return;
    }
    vk_rt.prev_valid = false;
    vk_rt.still_frames = 0;
}

void VK_RT_PrepareFrame(const refdef_t *fd,
                        const bsp_t *bsp,
                        const float view_proj[16],
                        float z_near,
                        float z_far,
                        const r_map_lighting_info_t *ml_info,
                        bool linear_scene,
                        bool post_hdr_active,
                        bool fog_active,
                        const float fog_color[3],
                        float fog_density)
{
    vk_rt.frame_prepared = false;
    if (!vk_rt.initialized || !vk_rt.ctx) {
        return;
    }

    const vk_rt_mode_t req_mode = VK_RT_RequestedMode();
    if (req_mode == VK_RT_MODE_OFF) {
        /* Exact zero-VRAM rollback when switching back to classic/hybrid/realtime */
        if (vk_rt.resources_allocated) {
            vk_rt_destroy_all_gpu(vk_rt.ctx);
        }
        vk_rt.active_mode = VK_RT_MODE_OFF;
        vk_rt.active_backend = VK_RT_BACKEND_NONE;
        vk_rt.failed_backend = VK_RT_BACKEND_NONE;
        vk_rt.warned_unavailable = false;
        return;
    }

    if (!fd || !bsp || !view_proj || (fd->rdflags & RDF_NOWORLDMODEL)) {
        vk_rt.active_mode = VK_RT_MODE_OFF;
        return;
    }

    const vk_rt_backend_t backend = VK_RT_SelectBackend(vk_rt.ctx);
    if (backend == VK_RT_BACKEND_NONE || backend == vk_rt.failed_backend) {
        vk_rt.active_mode = VK_RT_MODE_OFF;
        vk_rt.active_backend = VK_RT_BACKEND_NONE;
        if (!vk_rt.warned_unavailable) {
            vk_rt.warned_unavailable = true;
            if (req_mode == VK_RT_MODE_REFLECTIONS) {
                Com_WPrintf("Vulkan RT: raytraced reflections (r_ssr 3) unavailable on %s (requires Vulkan 1.2 + descriptor indexing); falling back to Quality SSR.\n",
                            vk_rt.ctx->device_name);
            } else {
                Com_WPrintf("Vulkan RT: lighting mode '%s' unavailable on %s (requires Vulkan 1.2 + descriptor indexing); falling back to realtime raster lighting.\n",
                            VK_RT_ModeName(req_mode), vk_rt.ctx->device_name);
            }
        }
        if (r_rt_require && r_rt_require->integer > 0) {
            Com_Error(ERR_FATAL, "Vulkan RT: r_rt_require 1 set but no tracing backend is supported on %s",
                      vk_rt.ctx->device_name);
        }
        return;
    }

    if (!vk_rt_ensure_pipelines(vk_rt.ctx, backend) ||
        !vk_rt_build_world(vk_rt.ctx, bsp, backend)) {
        vk_rt.active_mode = VK_RT_MODE_OFF;
        vk_rt.active_backend = VK_RT_BACKEND_NONE;
        vk_rt.failed_backend = backend;
        if (!vk_rt.warned_unavailable) {
            vk_rt.warned_unavailable = true;
            Com_WPrintf("Vulkan RT: initialization failed for '%s'; falling back to realtime raster lighting.\n",
                        VK_RT_ModeName(req_mode));
        }
        if (r_rt_require && r_rt_require->integer > 0) {
            Com_Error(ERR_FATAL, "Vulkan RT: r_rt_require 1 set but RT pipeline/world build failed");
        }
        return;
    }
    vk_rt.failed_backend = VK_RT_BACKEND_NONE;

    if (!vk_rt.logged_activation || vk_rt.active_mode != req_mode || vk_rt.active_backend != backend) {
        vk_rt.logged_activation = true;
        Com_Printf("Vulkan RT: active mode=%s, backend=%s (world: %u tris, %u mats, %u texs)\n",
                   VK_RT_ModeName(req_mode), VK_RT_BackendName(backend),
                   vk_rt.world_tri_count, vk_rt.world_base_mat_count, vk_rt.world_base_tex_count);
    }

    vk_rt.active_mode = req_mode;
    vk_rt.active_backend = backend;

    /* Clone base world materials & textures and append dynamic entity geometry */
    memcpy(vk_rt.frame_materials, vk_rt.base_materials,
           (size_t)vk_rt.world_base_mat_count * sizeof(vk_rt_gpu_material_t));
    memcpy(vk_rt.frame_mat_keys, vk_rt.base_mat_keys,
           (size_t)vk_rt.world_base_mat_count * sizeof(vk_rt_mat_key_t));
    memcpy(vk_rt.frame_textures, vk_rt.base_textures,
           (size_t)vk_rt.world_base_tex_count * sizeof(vk_rt_tex_entry_t));
    vk_rt.frame_mat_count = vk_rt.world_base_mat_count;
    vk_rt.frame_tex_count = vk_rt.world_base_tex_count;
    vk_rt.frame_dyn_vert_count = 0u;
    vk_rt.frame_dyn_tri_count = 0u;
    vk_rt.frame_dyn_opaque_tri_count = 0u;
    vk_rt.frame_dyn_bvh_nodes = 0u;
    vk_rt.frame_live_dlight_count = 0u;

    VK_Entity_EmitRtGeometry(fd, bsp, vk_rt_emit_dyn_tri_cb, NULL);

    if (vk_rt.frame_dyn_tri_count > 0u) {
        vk_rt.frame_dyn_opaque_tri_count = vk_rt_partition_tris(
            vk_rt.frame_dyn_tris, vk_rt.frame_dyn_tri_count,
            vk_rt.frame_materials, vk_rt.frame_mat_count);
        for (uint32_t ti = 0u; ti < vk_rt.frame_dyn_tri_count; ++ti) {
            const vk_rt_gpu_tri_t *tr = &vk_rt.frame_dyn_tris[ti];
            vk_rt.frame_dyn_indices[ti * 3u + 0u] = tr->i0;
            vk_rt.frame_dyn_indices[ti * 3u + 1u] = tr->i1;
            vk_rt.frame_dyn_indices[ti * 3u + 2u] = tr->i2;
            if (backend == VK_RT_BACKEND_COMPUTE) {
                vk_rt_bvh_input_tri_t *bi = &vk_rt.frame_dyn_bvh_in[ti];
                memcpy(bi->p0, vk_rt.frame_dyn_verts[tr->i0].pos, sizeof(bi->p0));
                memcpy(bi->p1, vk_rt.frame_dyn_verts[tr->i1].pos, sizeof(bi->p1));
                memcpy(bi->p2, vk_rt.frame_dyn_verts[tr->i2].pos, sizeof(bi->p2));
                bi->tri_index = ti;
                bi->mat_id = tr->mat_id;
                bi->flags = (tr->mat_id < vk_rt.frame_mat_count)
                    ? vk_rt.frame_materials[tr->mat_id].mat_flags : 0u;
            }
        }
        if (backend == VK_RT_BACKEND_COMPUTE) {
            if (VK_RT_BvhBuildFast(&vk_rt.dyn_bvh, vk_rt.frame_dyn_bvh_in, vk_rt.frame_dyn_tri_count)) {
                vk_rt.frame_dyn_bvh_nodes = vk_rt.dyn_bvh.num_nodes;
            }
        }
    }

    vk_rt_gather_lights(fd, bsp);

    /* Camera basis, inverse VP, temporal stillness detection & UBO fill */
    float inv_vp[16];
    if (!R_Liquids_InvertMat4(view_proj, inv_vp)) {
        return;
    }

    const int bounces = r_rt_bounces ? Q_clip(r_rt_bounces->integer, 0, 4) : 2;
    const int quality = r_rt_quality ? Q_clip(r_rt_quality->integer, 0, 2) : 1;
    const float req_scale = vk_rt_resolve_scale(backend);
    const int pbr_mode = R_Material_GetMode();
    const bool pbr_on = R_Material_IsActive();
    const float cam_move = vk_rt.prev_valid
        ? Distance(fd->vieworg, vk_rt.prev_cam_origin) : 999.0f;
    const float ang_move = vk_rt.prev_valid
        ? (fabsf(fd->viewangles[0] - vk_rt.prev_cam_angles[0]) +
           fabsf(fd->viewangles[1] - vk_rt.prev_cam_angles[1]) +
           fabsf(fd->viewangles[2] - vk_rt.prev_cam_angles[2]))
        : 999.0f;
    const bool state_changed = !vk_rt.prev_valid ||
                               vk_rt.prev_mode != req_mode ||
                               vk_rt.prev_bounces != bounces ||
                               vk_rt.prev_pbr_mode != pbr_mode ||
                               vk_rt.prev_quality != quality ||
                               fabsf(vk_rt.prev_scale - req_scale) > 0.005f;
    if (state_changed || cam_move > 512.0f) {
        vk_rt.prev_valid = false;
        vk_rt.still_frames = 0u;
    } else if (cam_move < 0.005f && ang_move < 0.005f) {
        vk_rt.still_frames = min(vk_rt.still_frames + 1u, 1024u);
    } else {
        vk_rt.still_frames = 0u;
    }

    vec3_t fwd, right, up;
    AngleVectors(fd->viewangles, fwd, right, up);

    vk_rt_frame_ubo_t ubo;
    memset(&ubo, 0, sizeof(ubo));
    memcpy(ubo.view_proj, view_proj, sizeof(ubo.view_proj));
    memcpy(ubo.inv_view_proj, inv_vp, sizeof(ubo.inv_view_proj));
    memcpy(ubo.prev_view_proj, vk_rt.prev_valid ? vk_rt.prev_view_proj : view_proj,
           sizeof(ubo.prev_view_proj));

    ubo.camera_origin[0] = fd->vieworg[0];
    ubo.camera_origin[1] = fd->vieworg[1];
    ubo.camera_origin[2] = fd->vieworg[2];
    ubo.camera_origin[3] = fd->time;

    ubo.camera_forward[0] = fwd[0];
    ubo.camera_forward[1] = fwd[1];
    ubo.camera_forward[2] = fwd[2];
    ubo.camera_forward[3] = max(z_near, 0.5f);

    ubo.camera_right[0] = right[0];
    ubo.camera_right[1] = right[1];
    ubo.camera_right[2] = right[2];
    ubo.camera_right[3] = max(z_far, 2048.0f);

    ubo.camera_up[0] = up[0];
    ubo.camera_up[1] = up[1];
    ubo.camera_up[2] = up[2];
    ubo.camera_up[3] = DEG2RAD(Q_clipf(fd->fov_y > 1.0f ? fd->fov_y : 75.0f, 10.0f, 170.0f));

    uint32_t fbits = 0u;
    if (!r_rt_reflections || r_rt_reflections->integer != 0) fbits |= VK_RT_FLAG_REFLECTIONS;
    if (!r_rt_gi          || r_rt_gi->integer != 0)          fbits |= VK_RT_FLAG_GI;
    if (!r_rt_denoise     || r_rt_denoise->integer != 0)     fbits |= VK_RT_FLAG_DENOISE;
    if (!r_rt_accumulate  || r_rt_accumulate->integer != 0)  fbits |= VK_RT_FLAG_ACCUMULATE;
    if (!r_rt_liquids     || r_rt_liquids->integer != 0)     fbits |= VK_RT_FLAG_LIQUIDS;
    if (pbr_on)                                              fbits |= VK_RT_FLAG_PBR;
    if (vk_rt.prev_valid)                                    fbits |= VK_RT_FLAG_HIST_VALID;
    if (vk_rt.frame_dyn_tri_count > 0u)                      fbits |= VK_RT_FLAG_HAS_DYN;
    if (linear_scene)                                        fbits |= VK_RT_FLAG_LINEAR_SCENE;
    if (post_hdr_active)                                     fbits |= VK_RT_FLAG_POST_HDR;
    if (fog_active && fog_density > 1e-6f)                   fbits |= VK_RT_FLAG_FOG_ACTIVE;
    if ((req_mode == VK_RT_MODE_HYBRID || req_mode == VK_RT_MODE_REFLECTIONS) &&
        R_Liquids_RefractionActive(0.1f)) {
        fbits |= VK_RT_FLAG_RASTER_LIQUIDS;
    }

    if (ml_info && ml_info->sun_active && ml_info->sun_intensity > 0.001f) {
        fbits |= VK_RT_FLAG_SUN_ACTIVE;
        /* sun_dir in map_lights points FROM sun toward ground; shader wants unit vector TOWARD sun */
        ubo.sun_dir_radius[0] = -ml_info->sun_dir[0];
        ubo.sun_dir_radius[1] = -ml_info->sun_dir[1];
        ubo.sun_dir_radius[2] = -ml_info->sun_dir[2];
        const float sun_deg = r_rt_sun_radius ? Q_clipf(r_rt_sun_radius->value, 0.0f, 8.0f) : 1.25f;
        ubo.sun_dir_radius[3] = sinf(DEG2RAD(sun_deg));
        ubo.sun_color_int[0] = ml_info->sun_color[0];
        ubo.sun_color_int[1] = ml_info->sun_color[1];
        ubo.sun_color_int[2] = ml_info->sun_color[2];
        ubo.sun_color_int[3] = ml_info->sun_intensity;
    }
    if (ml_info) {
        ubo.sky_ambient_scale[0] = ml_info->sky_ambient[0];
        ubo.sky_ambient_scale[1] = ml_info->sky_ambient[1];
        ubo.sky_ambient_scale[2] = ml_info->sky_ambient[2];
        ubo.sky_ambient_scale[3] = 1.0f;
        ubo.rt_params1[2] = ml_info->sun_shadow_floor;
        ubo.rt_params0[3] = ml_info->direct_scale;
    } else {
        ubo.sky_ambient_scale[0] = 0.24f;
        ubo.sky_ambient_scale[1] = 0.28f;
        ubo.sky_ambient_scale[2] = 0.36f;
        ubo.sky_ambient_scale[3] = 1.0f;
        ubo.rt_params1[2] = 0.42f;
        ubo.rt_params0[3] = 1.0f;
    }

    float sky_axis[3][4];
    const bool has_sky_cube = VK_World_GetRtSkyInfo(fd, vk_rt.sky_faces, sky_axis);
    memcpy(ubo.sky_axis0, sky_axis[0], sizeof(float) * 3u);
    memcpy(ubo.sky_axis1, sky_axis[1], sizeof(float) * 3u);
    memcpy(ubo.sky_axis2, sky_axis[2], sizeof(float) * 3u);
    const float world_int = max(VK_World_Intensity(), 1.0f);
    ubo.sky_axis0[3] = VK_World_IsLightmapHdr() ? 1.0f : 0.0f;
    ubo.sky_axis1[3] = pbr_on ? 1.0f : 0.0f;
    ubo.sky_axis2[3] = max(VK_World_LightmapModulate() * world_int, 0.5f);

    ubo.rt_params0[0] = (float)bounces;
    ubo.rt_params0[1] = r_rt_gi_strength ? Q_clipf(r_rt_gi_strength->value, 0.0f, 3.0f) : 1.0f;
    ubo.rt_params0[2] = r_rt_emissive_scale ? Q_clipf(r_rt_emissive_scale->value, 0.0f, 6.0f) : 1.5f;
    ubo.rt_params0[3] *= powf(world_int, 0.65f);

    ubo.rt_params1[0] = r_rt_exposure ? Q_clipf(r_rt_exposure->value, 0.1f, 8.0f) : 1.0f;
    if (req_mode == VK_RT_MODE_REFLECTIONS) {
        r_ssr_frame_params_t ssr_fp;
        R_SSR_GetFrameParams(vk_rt.ctx ? vk_rt.ctx->hw_caps.effective_tier : R_TIER_MODERN, &ssr_fp);
        ubo.rt_params1[1] = ssr_fp.ssr_max_roughness;
    } else {
        ubo.rt_params1[1] = r_rt_hybrid_ambient ? Q_clipf(r_rt_hybrid_ambient->value, 0.0f, 0.85f) : 0.30f;
    }
    ubo.rt_params1[3] = has_sky_cube ? 1.0f : 0.0f;

    /* R2 low-discrepancy subpixel jitter in [-0.4, +0.4] px */
    const uint32_t fi = vk_rt.frame_counter;
    const float jx = fmodf(0.5f + 0.7548776662f * (float)(fi & 1023u), 1.0f) - 0.5f;
    const float jy = fmodf(0.5f + 0.5698402909f * (float)(fi & 1023u), 1.0f) - 0.5f;
    ubo.jitter_prev[0] = jx * 0.75f;
    ubo.jitter_prev[1] = jy * 0.75f;
    ubo.jitter_prev[2] = cam_move;
    ubo.jitter_prev[3] = vk_rt.prev_valid ? 1.0f : 0.0f;

    if (fog_active && fog_color) {
        ubo.fog_color_density[0] = max(fog_color[0], 0.0f);
        ubo.fog_color_density[1] = max(fog_color[1], 0.0f);
        ubo.fog_color_density[2] = max(fog_color[2], 0.0f);
        ubo.fog_color_density[3] = max(fog_density, 0.0f);
    }

    ubo.counts[0] = vk_rt.world_tri_count;
    ubo.counts[1] = vk_rt.frame_dyn_tri_count;
    ubo.counts[2] = vk_rt.frame_light_count;
    ubo.counts[3] = vk_rt.frame_mat_count;
    ubo.bvh_counts[0] = vk_rt.world_bvh_node_count;
    ubo.bvh_counts[1] = vk_rt.frame_dyn_bvh_nodes;
    ubo.bvh_counts[2] = vk_rt.frame_tex_count;
    ubo.bvh_counts[3] = vk_rt.world_opaque_tri_count;
    ubo.flags[0] = fbits;
    ubo.flags[1] = (uint32_t)req_mode;
    ubo.flags[2] = r_rt_debug ? (uint32_t)Q_clip(r_rt_debug->integer, 0, 6) : 0u;
    const uint32_t packed_live_dl = min(vk_rt.frame_live_dlight_count, 63u);
    ubo.flags[3] = (vk_rt.frame_dyn_opaque_tri_count & 0x00FFFFFFu) |
                   (((uint32_t)quality & 3u) << 24u) |
                   ((packed_live_dl & 63u) << 26u);

    vk_rt.pending_ubo = ubo;

    memcpy(vk_rt.prev_view_proj, view_proj, sizeof(vk_rt.prev_view_proj));
    VectorCopy(fd->vieworg, vk_rt.prev_cam_origin);
    VectorCopy(fd->viewangles, vk_rt.prev_cam_angles);
    vk_rt.prev_valid = true;
    vk_rt.prev_mode = req_mode;
    vk_rt.prev_bounces = bounces;
    vk_rt.prev_pbr_mode = pbr_mode;
    vk_rt.prev_quality = quality;
    vk_rt.prev_scale = req_scale;
    vk_rt.active_scale = req_scale;
    vk_rt.frame_prepared = true;
}

/* ============================================================================
 * Per-Frame Hardware TLAS / Dynamic BLAS Build & Compute Dispatch Recording
 * ============================================================================ */

#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
static bool vk_rt_record_hw_accel_build(vk_context_t *ctx,
                                        VkCommandBuffer cmd,
                                        vk_rt_frame_slot_t *slot)
{
    if (!vk_rt.world_blas_ready || !ctx->create_acceleration_structure ||
        !ctx->destroy_acceleration_structure || !ctx->get_as_build_sizes ||
        !ctx->get_as_device_address || !ctx->cmd_build_acceleration_structures) {
        return false;
    }

    const uint32_t scratch_align = max(ctx->rt_min_scratch_alignment, 256u);
    VkDeviceSize max_scratch = 0;

    /* 1. Build Dynamic Entity BLAS (split into opaque geom 0 + special geom 1) */
    const bool has_dyn = vk_rt.frame_dyn_tri_count > 0u && vk_rt.frame_dyn_vert_count > 0u;
    const uint32_t dyn_opaque = min(vk_rt.frame_dyn_opaque_tri_count, vk_rt.frame_dyn_tri_count);
    const uint32_t dyn_special = vk_rt.frame_dyn_tri_count - dyn_opaque;
    VkAccelerationStructureGeometryKHR dyn_geoms[2];
    memset(dyn_geoms, 0, sizeof(dyn_geoms));
    for (int g = 0; g < 2; ++g) {
        dyn_geoms[g] = (VkAccelerationStructureGeometryKHR){
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
            .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
            .flags = (g == 0) ? VK_GEOMETRY_OPAQUE_BIT_KHR : 0u,
            .geometry.triangles = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                .vertexData.deviceAddress = slot->dyn_verts.device_addr,
                .vertexStride = sizeof(vk_rt_gpu_vertex_t),
                .maxVertex = has_dyn ? (vk_rt.frame_dyn_vert_count - 1u) : 0u,
                .indexType = VK_INDEX_TYPE_UINT32,
                .indexData.deviceAddress = slot->dyn_indices.device_addr,
            },
        };
    }
    VkAccelerationStructureBuildGeometryInfoKHR dyn_binfo = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 2u,
        .pGeometries = dyn_geoms,
    };
    VkAccelerationStructureBuildSizesInfoKHR dyn_sizes = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
    };
    if (has_dyn) {
        uint32_t dprims[2] = { dyn_opaque, dyn_special };
        ctx->get_as_build_sizes(ctx->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                &dyn_binfo, dprims, &dyn_sizes);
        if (dyn_sizes.buildScratchSize > max_scratch) {
            max_scratch = dyn_sizes.buildScratchSize;
        }
        if (!slot->dyn_blas || slot->dyn_blas_buf.size < dyn_sizes.accelerationStructureSize) {
            if (slot->dyn_blas) {
                ctx->destroy_acceleration_structure(ctx->device, slot->dyn_blas, NULL);
                slot->dyn_blas = VK_NULL_HANDLE;
            }
            VkDeviceSize as_sz = max(dyn_sizes.accelerationStructureSize, (VkDeviceSize)(2u * 1024u * 1024u));
            if (!vk_rt_create_buf(ctx, as_sz,
                                  VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false,
                                  &slot->dyn_blas_buf)) {
                return false;
            }
            VkAccelerationStructureCreateInfoKHR asci = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                .buffer = slot->dyn_blas_buf.buffer,
                .offset = 0u,
                .size = as_sz,
                .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
            };
            if (ctx->create_acceleration_structure(ctx->device, &asci, NULL, &slot->dyn_blas) != VK_SUCCESS) {
                return false;
            }
            VkAccelerationStructureDeviceAddressInfoKHR dai = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
                .accelerationStructure = slot->dyn_blas,
            };
            slot->dyn_blas_addr = ctx->get_as_device_address(ctx->device, &dai);
        }
    }

    /* 2. Prepare TLAS Instance Buffer (World = instance 0, Dynamic Entities = instance 1) */
    const uint32_t inst_count = has_dyn ? 2u : 1u;
    if (!vk_rt_ensure_host_buf(ctx, &slot->tlas_instances,
                               2u * sizeof(VkAccelerationStructureInstanceKHR),
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                               true)) {
        return false;
    }
    VkAccelerationStructureInstanceKHR *insts =
        (VkAccelerationStructureInstanceKHR *)slot->tlas_instances.mapped;
    memset(insts, 0, 2u * sizeof(*insts));
    insts[0].transform.matrix[0][0] = 1.0f;
    insts[0].transform.matrix[1][1] = 1.0f;
    insts[0].transform.matrix[2][2] = 1.0f;
    insts[0].instanceCustomIndex = 0u;
    insts[0].mask = 0xFFu;
    insts[0].instanceShaderBindingTableRecordOffset = 0u;
    insts[0].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    insts[0].accelerationStructureReference = vk_rt.world_blas_addr;

    if (has_dyn) {
        insts[1].transform.matrix[0][0] = 1.0f;
        insts[1].transform.matrix[1][1] = 1.0f;
        insts[1].transform.matrix[2][2] = 1.0f;
        insts[1].instanceCustomIndex = 1u;
        insts[1].mask = 0xFFu;
        insts[1].instanceShaderBindingTableRecordOffset = 0u;
        insts[1].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        insts[1].accelerationStructureReference = slot->dyn_blas_addr;
    }

    VkAccelerationStructureGeometryKHR tlas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
        .flags = 0u,
        .geometry.instances = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .arrayOfPointers = VK_FALSE,
            .data.deviceAddress = slot->tlas_instances.device_addr,
        },
    };
    VkAccelerationStructureBuildGeometryInfoKHR tlas_binfo = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1u,
        .pGeometries = &tlas_geom,
    };
    uint32_t max_insts = 2u;
    VkAccelerationStructureBuildSizesInfoKHR tlas_sizes = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
    };
    ctx->get_as_build_sizes(ctx->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                            &tlas_binfo, &max_insts, &tlas_sizes);
    if (tlas_sizes.buildScratchSize > max_scratch) {
        max_scratch = tlas_sizes.buildScratchSize;
    }
    if (!slot->tlas || slot->tlas_buf.size < tlas_sizes.accelerationStructureSize) {
        if (slot->tlas) {
            ctx->destroy_acceleration_structure(ctx->device, slot->tlas, NULL);
            slot->tlas = VK_NULL_HANDLE;
        }
        VkDeviceSize tlas_sz = max(tlas_sizes.accelerationStructureSize, (VkDeviceSize)16384u);
        if (!vk_rt_create_buf(ctx, tlas_sz,
                              VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false,
                              &slot->tlas_buf)) {
            return false;
        }
        VkAccelerationStructureCreateInfoKHR asci = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
            .buffer = slot->tlas_buf.buffer,
            .offset = 0u,
            .size = tlas_sz,
            .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
        };
        if (ctx->create_acceleration_structure(ctx->device, &asci, NULL, &slot->tlas) != VK_SUCCESS) {
            return false;
        }
    }

    const VkDeviceSize need_scratch = max_scratch + scratch_align;
    if (!slot->scratch_buf.buffer || slot->scratch_buf.size < need_scratch) {
        VkDeviceSize sc_sz = max(need_scratch, (VkDeviceSize)(2u * 1024u * 1024u));
        if (!vk_rt_create_buf(ctx, sc_sz,
                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true, false,
                              &slot->scratch_buf)) {
            return false;
        }
    }
    const VkDeviceAddress scratch_addr = vk_rt_align_addr(slot->scratch_buf.device_addr, scratch_align);

    if (has_dyn) {
        dyn_binfo.dstAccelerationStructure = slot->dyn_blas;
        dyn_binfo.scratchData.deviceAddress = scratch_addr;
        VkAccelerationStructureBuildRangeInfoKHR dranges[2] = {
            {
                .primitiveCount = dyn_opaque,
                .primitiveOffset = 0u,
            },
            {
                .primitiveCount = dyn_special,
                .primitiveOffset = (dyn_special > 0u)
                    ? (dyn_opaque * 3u * (uint32_t)sizeof(uint32_t)) : 0u,
            },
        };
        const VkAccelerationStructureBuildRangeInfoKHR *pdrange = dranges;
        ctx->cmd_build_acceleration_structures(cmd, 1u, &dyn_binfo, &pdrange);

        VkMemoryBarrier mb = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                             VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        };
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             0, 1u, &mb, 0, NULL, 0, NULL);
    }

    tlas_binfo.dstAccelerationStructure = slot->tlas;
    tlas_binfo.scratchData.deviceAddress = scratch_addr;
    VkAccelerationStructureBuildRangeInfoKHR trange = {
        .primitiveCount = inst_count,
    };
    const VkAccelerationStructureBuildRangeInfoKHR *ptrange = &trange;
    ctx->cmd_build_acceleration_structures(cmd, 1u, &tlas_binfo, &ptrange);

    VkMemoryBarrier mb_out = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
    };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1u, &mb_out, 0, NULL, 0, NULL);

    /* Update set1_accel_hw descriptor only when this frame slot's TLAS handle changes */
    if (slot->c_tlas != slot->tlas) {
        VkWriteDescriptorSetAccelerationStructureKHR as_write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .accelerationStructureCount = 1u,
            .pAccelerationStructures = &slot->tlas,
        };
        VkWriteDescriptorSet w = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = &as_write,
            .dstSet = slot->set1_accel_hw,
            .dstBinding = 0u,
            .descriptorCount = 1u,
            .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
        };
        vkUpdateDescriptorSets(ctx->device, 1u, &w, 0, NULL);
        slot->c_tlas = slot->tlas;
    }
    return true;
}
#endif

static void vk_rt_update_frame_descriptors(vk_context_t *ctx,
                                           vk_rt_frame_slot_t *slot,
                                           VkImageView raster_color_view,
                                           VkImageView raster_depth_view)
{
    VkImageView white_view = VK_UI_GetWhiteImageView();
    VkSampler   clamp_smp  = VK_UI_GetLinearClampSampler();
    VkSampler   mat_smp    = VK_UI_GetMaterialRepeatSampler();
    if (!clamp_smp) clamp_smp = mat_smp;

    VkImageView sky_ibl_v = VK_PBR_GetIblEnvView();
    VkSampler   sky_ibl_s = VK_PBR_GetIblSampler();
    if (!sky_ibl_v) sky_ibl_v = white_view;
    if (!sky_ibl_s) sky_ibl_s = clamp_smp;

    VkImageView lm_v = VK_World_GetLightmapImageView();
    if (!lm_v) lm_v = white_view;

    VkImageView bn_v = VK_PBR_GetBrdfLutView();
    if (!bn_v) bn_v = white_view;

    const VkBuffer cur_bufs[7] = {
        slot->ubo.buffer,
        vk_rt.world_verts.buffer,
        vk_rt.world_tris.buffer,
        slot->dyn_verts.buffer,
        slot->dyn_tris.buffer,
        slot->materials.buffer,
        slot->lights.buffer,
    };
    const VkImageView cur_views[5] = {
        sky_ibl_v,
        lm_v,
        bn_v,
        raster_color_view ? raster_color_view : white_view,
        raster_depth_view ? raster_depth_view : white_view,
    };
    VkImageView cur_sky_views[6];
    VkDescriptorImageInfo i_sky[6];
    for (int f = 0; f < 6; ++f) {
        VkImageView sv = vk_rt.sky_faces[f] ? VK_UI_GetImageView(vk_rt.sky_faces[f]) : VK_NULL_HANDLE;
        cur_sky_views[f] = sv ? sv : white_view;
        i_sky[f] = (VkDescriptorImageInfo){
            .sampler = clamp_smp,
            .imageView = cur_sky_views[f],
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
    }

    const uint32_t active_tex_count = min(vk_rt.frame_tex_count, VK_RT_MAX_TEXTURES);
    uint64_t tex_hash = 14695981039346656037ULL;
    for (uint32_t t = 0; t < active_tex_count; ++t) {
        uint64_t vbits = (uint64_t)(uintptr_t)vk_rt.frame_textures[t].view;
        uint64_t sbits = (uint64_t)(uintptr_t)vk_rt.frame_textures[t].sampler;
        tex_hash ^= vbits;
        tex_hash *= 1099511628211ULL;
        tex_hash ^= sbits;
        tex_hash *= 1099511628211ULL;
    }

    VkDescriptorBufferInfo b_infos[7] = {
        { cur_bufs[0], 0, sizeof(vk_rt_frame_ubo_t) },
        { cur_bufs[1], 0, VK_WHOLE_SIZE },
        { cur_bufs[2], 0, VK_WHOLE_SIZE },
        { cur_bufs[3], 0, VK_WHOLE_SIZE },
        { cur_bufs[4], 0, VK_WHOLE_SIZE },
        { cur_bufs[5], 0, VK_WHOLE_SIZE },
        { cur_bufs[6], 0, VK_WHOLE_SIZE },
    };
    VkDescriptorImageInfo i_infos[5] = {
        { sky_ibl_s, cur_views[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { clamp_smp, cur_views[1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { clamp_smp, cur_views[2], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { clamp_smp, cur_views[3], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { clamp_smp, cur_views[4], raster_depth_view ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                     : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };

    VkWriteDescriptorSet writes[14];
    uint32_t wcount = 0u;
    const bool first_init = !slot->set0_initialized;

    for (uint32_t bi = 0u; bi < 7u; ++bi) {
        if (first_init || slot->c_bufs[bi] != cur_bufs[bi]) {
            writes[wcount++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = slot->set0_scene,
                .dstBinding = bi,
                .descriptorCount = 1u,
                .descriptorType = (bi == 0u) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                             : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &b_infos[bi],
            };
            slot->c_bufs[bi] = cur_bufs[bi];
        }
    }
    for (uint32_t vi = 0u; vi < 5u; ++vi) {
        bool changed = first_init || (slot->c_views[vi] != cur_views[vi]) ||
                       (vi == 0u && slot->c_ibl_smp != sky_ibl_s);
        if (changed) {
            writes[wcount++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = slot->set0_scene,
                .dstBinding = 7u + vi,
                .descriptorCount = 1u,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &i_infos[vi],
            };
            slot->c_views[vi] = cur_views[vi];
            if (vi == 0u)
                slot->c_ibl_smp = sky_ibl_s;
        }
    }
    if (first_init || memcmp(slot->c_sky_views, cur_sky_views, sizeof(cur_sky_views)) != 0) {
        writes[wcount++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = slot->set0_scene,
            .dstBinding = 12u,
            .descriptorCount = 6u,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = i_sky,
        };
        memcpy(slot->c_sky_views, cur_sky_views, sizeof(cur_sky_views));
    }

    static VkDescriptorImageInfo i_texs[VK_RT_MAX_TEXTURES];
    if (first_init || slot->c_tex_count != active_tex_count || slot->c_tex_hash != tex_hash) {
        const uint32_t tex_write_count = first_init ? VK_RT_MAX_TEXTURES : active_tex_count;
        if (tex_write_count > 0u) {
            for (uint32_t t = 0; t < tex_write_count; ++t) {
                if (t < active_tex_count && vk_rt.frame_textures[t].view) {
                    i_texs[t] = (VkDescriptorImageInfo){
                        .sampler = vk_rt.frame_textures[t].sampler ? vk_rt.frame_textures[t].sampler : mat_smp,
                        .imageView = vk_rt.frame_textures[t].view,
                        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    };
                } else {
                    i_texs[t] = (VkDescriptorImageInfo){
                        .sampler = mat_smp,
                        .imageView = white_view,
                        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    };
                }
            }
            writes[wcount++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = slot->set0_scene,
                .dstBinding = 13u,
                .descriptorCount = tex_write_count,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = i_texs,
            };
        }
        slot->c_tex_count = active_tex_count;
        slot->c_tex_hash = tex_hash;
    }

    if (wcount > 0u) {
        vkUpdateDescriptorSets(ctx->device, wcount, writes, 0, NULL);
    }
    slot->set0_initialized = true;

    if (vk_rt.built_backend == VK_RT_BACKEND_COMPUTE) {
        const VkBuffer sw_bufs[4] = {
            vk_rt.world_bvh_nodes.buffer,
            vk_rt.world_bvh_tris.buffer,
            slot->dyn_bvh_nodes.buffer,
            slot->dyn_bvh_tris.buffer,
        };
        if (!slot->set1_sw_initialized || memcmp(slot->c_sw_bufs, sw_bufs, sizeof(sw_bufs)) != 0) {
            VkDescriptorBufferInfo b_sw[4] = {
                { sw_bufs[0], 0, VK_WHOLE_SIZE },
                { sw_bufs[1], 0, VK_WHOLE_SIZE },
                { sw_bufs[2], 0, VK_WHOLE_SIZE },
                { sw_bufs[3], 0, VK_WHOLE_SIZE },
            };
            VkWriteDescriptorSet sw[4] = {
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, slot->set1_accel_sw, 0, 0, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &b_sw[0], NULL },
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, slot->set1_accel_sw, 1, 0, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &b_sw[1], NULL },
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, slot->set1_accel_sw, 2, 0, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &b_sw[2], NULL },
                { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, slot->set1_accel_sw, 3, 0, 1u, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &b_sw[3], NULL },
            };
            vkUpdateDescriptorSets(ctx->device, 4u, sw, 0, NULL);
            memcpy(slot->c_sw_bufs, sw_bufs, sizeof(sw_bufs));
            slot->set1_sw_initialized = true;
        }
    }
}

bool VK_RT_RecordFrame(VkCommandBuffer cmd,
                       uint32_t frame_index,
                       VkImage target_image,
                       VkImageView raster_color_view,
                       VkImageView raster_depth_view,
                       VkFormat target_format,
                       VkExtent2D target_extent,
                       bool target_is_swapchain,
                       bool trace_liquid_refl)
{
    vk_rt.liquid_refl_valid = false;
    if (!VK_RT_IsActive() || !cmd || !target_image ||
        frame_index >= VK_MAX_FRAMES_IN_FLIGHT ||
        target_extent.width == 0u || target_extent.height == 0u) {
        return false;
    }

    vk_context_t *ctx = vk_rt.ctx;
    const bool refl_only = (vk_rt.active_mode == VK_RT_MODE_REFLECTIONS);
    const float rt_scale = vk_rt_resolve_scale(vk_rt.built_backend);
    const VkExtent2D rt_extent = vk_rt_compute_internal_extent(target_extent, rt_scale);
    if (!vk_rt_ensure_images(ctx, rt_extent, target_extent, refl_only)) {
        return false;
    }

    vk_rt_frame_slot_t *slot = &vk_rt.slots[frame_index];
    const bool use_hw = (vk_rt.built_backend == VK_RT_BACKEND_HARDWARE);

    /* Upload dynamic vertices, triangles, materials, lights & UBO to this frame slot */
    const VkBufferUsageFlags dyn_vb_u = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
        (use_hw ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : 0u)
#else
        0u
#endif
        ;
    if (vk_rt.frame_dyn_vert_count > 0u) {
        const VkDeviceSize vb_bytes = (VkDeviceSize)vk_rt.frame_dyn_vert_count * sizeof(vk_rt_gpu_vertex_t);
        const VkDeviceSize tb_bytes = (VkDeviceSize)vk_rt.frame_dyn_tri_count * sizeof(vk_rt_gpu_tri_t);
        const VkDeviceSize ib_bytes = (VkDeviceSize)vk_rt.frame_dyn_tri_count * 3u * sizeof(uint32_t);
        if (!vk_rt_ensure_host_buf(ctx, &slot->dyn_verts, vb_bytes, dyn_vb_u, use_hw) ||
            !vk_rt_ensure_host_buf(ctx, &slot->dyn_tris, tb_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false) ||
            !vk_rt_ensure_host_buf(ctx, &slot->dyn_indices, ib_bytes, dyn_vb_u, use_hw)) {
            return false;
        }
        memcpy(slot->dyn_verts.mapped, vk_rt.frame_dyn_verts, (size_t)vb_bytes);
        memcpy(slot->dyn_tris.mapped, vk_rt.frame_dyn_tris, (size_t)tb_bytes);
        memcpy(slot->dyn_indices.mapped, vk_rt.frame_dyn_indices, (size_t)ib_bytes);
    }

    if (!use_hw && vk_rt.frame_dyn_bvh_nodes > 0u && vk_rt.dyn_bvh.nodes && vk_rt.dyn_bvh.tris) {
        const VkDeviceSize nb = (VkDeviceSize)vk_rt.dyn_bvh.num_nodes * sizeof(vk_rt_bvh_node_t);
        const VkDeviceSize tb = (VkDeviceSize)vk_rt.dyn_bvh.num_tris * sizeof(vk_rt_bvh_tri_t);
        if (!vk_rt_ensure_host_buf(ctx, &slot->dyn_bvh_nodes, nb, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false) ||
            !vk_rt_ensure_host_buf(ctx, &slot->dyn_bvh_tris, tb, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false)) {
            return false;
        }
        memcpy(slot->dyn_bvh_nodes.mapped, vk_rt.dyn_bvh.nodes, (size_t)nb);
        memcpy(slot->dyn_bvh_tris.mapped, vk_rt.dyn_bvh.tris, (size_t)tb);
    }

    const VkDeviceSize mat_bytes = max((VkDeviceSize)vk_rt.frame_mat_count, (VkDeviceSize)1u) * sizeof(vk_rt_gpu_material_t);
    const VkDeviceSize lgt_bytes = max((VkDeviceSize)vk_rt.frame_light_count, (VkDeviceSize)1u) * sizeof(vk_rt_gpu_light_t);
    if (!vk_rt_ensure_host_buf(ctx, &slot->materials, mat_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false) ||
        !vk_rt_ensure_host_buf(ctx, &slot->lights, lgt_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false)) {
        return false;
    }
    if (vk_rt.frame_mat_count > 0u) {
        memcpy(slot->materials.mapped, vk_rt.frame_materials,
               (size_t)vk_rt.frame_mat_count * sizeof(vk_rt_gpu_material_t));
    }
    if (vk_rt.frame_light_count > 0u) {
        memcpy(slot->lights.mapped, vk_rt.frame_lights,
               (size_t)vk_rt.frame_light_count * sizeof(vk_rt_gpu_light_t));
    }

    vk_rt.pending_ubo.resolution[0] = rt_extent.width;
    vk_rt.pending_ubo.resolution[1] = rt_extent.height;
    vk_rt.pending_ubo.resolution[2] = vk_rt.frame_counter;
    vk_rt.pending_ubo.resolution[3] = vk_rt.still_frames;
    vk_rt.pending_ubo.gi_grid_mins[0] = (float)target_extent.width;
    vk_rt.pending_ubo.gi_grid_mins[1] = (float)target_extent.height;
    vk_rt.pending_ubo.gi_grid_mins[2] = 1.0f / (float)max(target_extent.width, 1u);
    vk_rt.pending_ubo.gi_grid_mins[3] = 1.0f / (float)max(target_extent.height, 1u);
    vk_rt.pending_ubo.gi_grid_inv_size[0] = rt_scale;
    vk_rt.pending_ubo.gi_grid_inv_size[1] = (float)rt_extent.width / (float)max(target_extent.width, 1u);
    vk_rt.pending_ubo.gi_grid_inv_size[2] = (float)rt_extent.height / (float)max(target_extent.height, 1u);
    vk_rt.pending_ubo.gi_grid_inv_size[3] = 0.0f;
    if (!vk_rt.images_layout_initialized) {
        vk_rt.pending_ubo.flags[0] &= ~VK_RT_FLAG_HIST_VALID;
    }
    memcpy(slot->ubo.mapped, &vk_rt.pending_ubo, sizeof(vk_rt.pending_ubo));

    /* Initialize all RT storage images to VK_IMAGE_LAYOUT_GENERAL once after creation/resize */
    if (!vk_rt.images_layout_initialized) {
        VkImage init_imgs[19];
        uint32_t init_cnt = 0u;
        if (!refl_only) {
            init_imgs[init_cnt++] = vk_rt.img_direct.image;
            init_imgs[init_cnt++] = vk_rt.img_indirect.image;
            init_imgs[init_cnt++] = vk_rt.img_emissive.image;
            init_imgs[init_cnt++] = vk_rt.img_hist_direct[0].image;
            init_imgs[init_cnt++] = vk_rt.img_hist_direct[1].image;
            init_imgs[init_cnt++] = vk_rt.img_hist_indirect[0].image;
            init_imgs[init_cnt++] = vk_rt.img_hist_indirect[1].image;
            init_imgs[init_cnt++] = vk_rt.img_atrous_direct.image;
            init_imgs[init_cnt++] = vk_rt.img_atrous_indirect.image;
        }
        init_imgs[init_cnt++] = vk_rt.img_specular.image;
        init_imgs[init_cnt++] = vk_rt.img_gbuf_nrm[0].image;
        init_imgs[init_cnt++] = vk_rt.img_gbuf_nrm[1].image;
        init_imgs[init_cnt++] = vk_rt.img_gbuf_albedo.image;
        init_imgs[init_cnt++] = vk_rt.img_hist_specular[0].image;
        init_imgs[init_cnt++] = vk_rt.img_hist_specular[1].image;
        init_imgs[init_cnt++] = vk_rt.img_moments[0].image;
        init_imgs[init_cnt++] = vk_rt.img_moments[1].image;
        init_imgs[init_cnt++] = vk_rt.img_atrous_specular.image;
        init_imgs[init_cnt++] = vk_rt.img_output.image;
        VkImageMemoryBarrier barriers[19];
        for (uint32_t i = 0; i < init_cnt; ++i) {
            barriers[i] = (VkImageMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .srcAccessMask = 0u,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = init_imgs[i],
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
            };
        }
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, NULL, 0, NULL, init_cnt, barriers);
        vk_rt.images_layout_initialized = true;
        vk_rt.img_output_layout = VK_IMAGE_LAYOUT_GENERAL;
    } else {
        /* Serialize shared RT intermediate & history images across consecutive
         * in-flight frames submitted to the graphics queue, and return
         * img_output from its tracked layout back to GENERAL if needed. */
        VkMemoryBarrier cross_frame = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        };
        if (vk_rt.img_output_layout != VK_IMAGE_LAYOUT_GENERAL) {
            VkImageMemoryBarrier out_b = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .srcAccessMask = (vk_rt.img_output_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
                    ? VK_ACCESS_TRANSFER_READ_BIT : 0u,
                .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                .oldLayout = vk_rt.img_output_layout,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = vk_rt.img_output.image,
                .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u },
            };
            vkCmdPipelineBarrier(cmd,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1u, &cross_frame, 0, NULL, 1u, &out_b);
            vk_rt.img_output_layout = VK_IMAGE_LAYOUT_GENERAL;
        } else {
            vkCmdPipelineBarrier(cmd,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1u, &cross_frame, 0, NULL, 0u, NULL);
        }
    }

    /* Update scene & BVH descriptors for this frame slot */
    vk_rt_update_frame_descriptors(ctx, slot, raster_color_view, raster_depth_view);

    /* Build per-frame hardware Dynamic BLAS + TLAS when on hardware backend */
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    if (use_hw && !vk_rt_record_hw_accel_build(ctx, cmd, slot)) {
        return false;
    }
#endif

    const uint32_t h = vk_rt.frame_counter & 1u;
    const uint32_t gx = (rt_extent.width + 7u) / 8u;
    const uint32_t gy = (rt_extent.height + 7u) / 8u;
    const uint32_t out_gx = (target_extent.width + 7u) / 8u;
    const uint32_t out_gy = (target_extent.height + 7u) / 8u;

    VkDescriptorSet set1_active = use_hw ? slot->set1_accel_hw : slot->set1_accel_sw;

    const bool denoise_on = (!r_rt_denoise || r_rt_denoise->integer != 0);
    const int rt_quality = r_rt_quality ? Q_clip(r_rt_quality->integer, 0, 2) : 1;
    int atrous_iters = denoise_on
        ? (r_rt_denoise_iterations ? Q_clip(r_rt_denoise_iterations->integer, 0, 6) : 3)
        : 0;
    if (rt_quality == 0 && atrous_iters > 2) {
        atrous_iters = 2;
    }
    int final_buf = 0; /* 0 = hist[h], 1 = ping (cur_*), 2 = pong (atrous_*) */

    if (refl_only) {
        /* Reflection-Only Pipeline (r_ssr 3): Glossy/Metallic/Wet Opaque Reflections
         * -> Specular-Only Temporal -> Specular-Only A-Trous -> Raster Composite */
        VkPipeline refl_pipe = use_hw ? vk_rt.pipe_refl_only_hw : vk_rt.pipe_refl_only_sw;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, refl_pipe);
        {
            VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, slot->set2_refl_trace[h] };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                    vk_rt.pipe_layout_refl_trace, 0u, 3u, sets, 0u, NULL);
        }
        vkCmdDispatch(cmd, gx, gy, 1u);
        vk_rt_cmd_compute_barrier(cmd);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_refl_temporal);
        {
            VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, slot->set2_refl_temporal[h] };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                    vk_rt.pipe_layout_refl_temporal, 0u, 3u, sets, 0u, NULL);
        }
        vkCmdDispatch(cmd, gx, gy, 1u);
        vk_rt_cmd_compute_barrier(cmd);

        const int refl_atrous_iters = min(atrous_iters, 3);
        if (refl_atrous_iters > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_refl_atrous);
            for (int it = 0; it < refl_atrous_iters; ++it) {
                vk_rt_atrous_push_t pc = {
                    .step_size = 1 << it,
                    .iter_index = it,
                    .pad0 = 0,
                    .pad1 = 0,
                };
                vkCmdPushConstants(cmd, vk_rt.pipe_layout_refl_atrous, VK_SHADER_STAGE_COMPUTE_BIT,
                                   0u, sizeof(pc), &pc);
                VkDescriptorSet set2_at;
                if (it == 0) {
                    set2_at = slot->set2_refl_atrous_from_hist[h];
                    final_buf = 1;
                    VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, set2_at };
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                            vk_rt.pipe_layout_refl_atrous, 0u, 3u, sets, 0u, NULL);
                } else {
                    if ((it & 1) == 1) {
                        set2_at = slot->set2_refl_atrous_ping_to_pong[h];
                        final_buf = 2;
                    } else {
                        set2_at = slot->set2_refl_atrous_pong_to_ping[h];
                        final_buf = 1;
                    }
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                            vk_rt.pipe_layout_refl_atrous, 2u, 1u, &set2_at, 0u, NULL);
                }
                vkCmdDispatch(cmd, gx, gy, 1u);
                vk_rt_cmd_compute_barrier(cmd);
            }
        }

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_refl_composite);
        {
            VkDescriptorSet set2_comp = (final_buf == 0) ? slot->set2_refl_comp_from_hist[h]
                                      : (final_buf == 1) ? slot->set2_refl_comp_from_ping[h]
                                                         : slot->set2_refl_comp_from_pong[h];
            VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, set2_comp };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                    vk_rt.pipe_layout_refl_comp, 0u, 3u, sets, 0u, NULL);
        }
        vkCmdDispatch(cmd, out_gx, out_gy, 1u);
    } else {
        VkPipelineLayout trace_layout = use_hw ? vk_rt.pipe_layout_hw : vk_rt.pipe_layout_sw;
        VkPipeline trace_pipe = (vk_rt.active_mode == VK_RT_MODE_FULL)
            ? (use_hw ? vk_rt.pipe_pathtrace_hw : vk_rt.pipe_pathtrace_sw)
            : (use_hw ? vk_rt.pipe_hybrid_hw    : vk_rt.pipe_hybrid_sw);

        /* Pass 1: Hybrid RT OR Full Path Tracing Compute Pass */
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, trace_pipe);
        {
            VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, slot->set2_trace[h] };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, trace_layout,
                                    0u, 3u, sets, 0u, NULL);
        }
        vkCmdDispatch(cmd, gx, gy, 1u);
        vk_rt_cmd_compute_barrier(cmd);

        /* Pass 2: SVGF Spatiotemporal Accumulation & Variance Estimation */
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_temporal);
        {
            VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, slot->set2_temporal[h] };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_layout_temporal,
                                    0u, 3u, sets, 0u, NULL);
        }
        vkCmdDispatch(cmd, gx, gy, 1u);
        vk_rt_cmd_compute_barrier(cmd);

        /* Pass 3: Variance-Guided Edge-Stopping A-Trous Wavelet Denoiser (0..6 iterations) */
        if (atrous_iters > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_atrous);
            for (int it = 0; it < atrous_iters; ++it) {
                vk_rt_atrous_push_t pc = {
                    .step_size = 1 << it,
                    .iter_index = it,
                    .pad0 = 0,
                    .pad1 = 0,
                };
                vkCmdPushConstants(cmd, vk_rt.pipe_layout_atrous, VK_SHADER_STAGE_COMPUTE_BIT,
                                   0u, sizeof(pc), &pc);
                VkDescriptorSet set2_at;
                if (it == 0) {
                    set2_at = slot->set2_atrous_from_hist[h];
                    final_buf = 1;
                    VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, set2_at };
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_layout_atrous,
                                            0u, 3u, sets, 0u, NULL);
                } else {
                    if ((it & 1) == 1) {
                        set2_at = slot->set2_atrous_ping_to_pong[h];
                        final_buf = 2;
                    } else {
                        set2_at = slot->set2_atrous_pong_to_ping[h];
                        final_buf = 1;
                    }
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_layout_atrous,
                                            2u, 1u, &set2_at, 0u, NULL);
                }
                vkCmdDispatch(cmd, gx, gy, 1u);
                vk_rt_cmd_compute_barrier(cmd);
            }
        }

        /* Pass 4: Energy-Conserving Radiance Composite & Bilateral Upscale -> img_output */
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_composite);
        {
            VkDescriptorSet set2_comp = (final_buf == 0) ? slot->set2_comp_from_hist[h]
                                      : (final_buf == 1) ? slot->set2_comp_from_ping[h]
                                                         : slot->set2_comp_from_pong[h];
            VkDescriptorSet sets[3] = { slot->set0_scene, set1_active, set2_comp };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vk_rt.pipe_layout_comp,
                                    0u, 3u, sets, 0u, NULL);
        }
        vkCmdDispatch(cmd, out_gx, out_gy, 1u);
    }

    /* Copy / Blit img_output -> target_image (linear_scene_image or swapchain image) */
    vk_rt_cmd_img_barrier(cmd, vk_rt.img_output.image,
                          VK_IMAGE_LAYOUT_GENERAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_ACCESS_SHADER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT);
    vk_rt.img_output_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

    const VkImageLayout target_old_layout = target_is_swapchain
        ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
        : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkImageLayout target_restore_layout = target_is_swapchain
        ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
        : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkAccessFlags target_src_access = target_is_swapchain
        ? (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)
        : VK_ACCESS_SHADER_READ_BIT;
    const VkPipelineStageFlags target_src_stage = target_is_swapchain
        ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
        : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

    vk_rt_cmd_img_barrier(cmd, target_image,
                          target_old_layout,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          target_src_access,
                          VK_ACCESS_TRANSFER_WRITE_BIT,
                          target_src_stage,
                          VK_PIPELINE_STAGE_TRANSFER_BIT);

    if (target_format == VK_FORMAT_R16G16B16A16_SFLOAT) {
        VkImageCopy copy = {
            .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .extent = { target_extent.width, target_extent.height, 1u },
        };
        vkCmdCopyImage(cmd,
                       vk_rt.img_output.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1u, &copy);
    } else {
        VkImageBlit blit = {
            .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .srcOffsets = { { 0, 0, 0 }, { (int32_t)target_extent.width, (int32_t)target_extent.height, 1 } },
            .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u },
            .dstOffsets = { { 0, 0, 0 }, { (int32_t)target_extent.width, (int32_t)target_extent.height, 1 } },
        };
        vkCmdBlitImage(cmd,
                       vk_rt.img_output.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1u, &blit, VK_FILTER_NEAREST);
    }

    vk_rt_cmd_img_barrier(cmd, target_image,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          target_restore_layout,
                          VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                              VK_ACCESS_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_TRANSFER_BIT);

    /* Pass 5 (Hybrid RT & Reflection-Only RT): Deterministic Off-Screen Raytraced Liquid Reflections */
    if (trace_liquid_refl &&
        (vk_rt.active_mode == VK_RT_MODE_HYBRID || vk_rt.active_mode == VK_RT_MODE_REFLECTIONS) &&
        (vk_rt.pending_ubo.flags[0] & VK_RT_FLAG_REFLECTIONS) != 0u &&
        vk_rt.img_liquid_refl.image && slot->set2_liquid_refl) {
        VkPipeline liq_pipe = use_hw ? vk_rt.pipe_liquid_refl_hw : vk_rt.pipe_liquid_refl_sw;
        if (liq_pipe) {
            if (vk_rt.img_liquid_refl_layout != VK_IMAGE_LAYOUT_GENERAL) {
                const bool from_frag = (vk_rt.img_liquid_refl_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                vk_rt_cmd_img_barrier(cmd, vk_rt.img_liquid_refl.image,
                                      vk_rt.img_liquid_refl_layout,
                                      VK_IMAGE_LAYOUT_GENERAL,
                                      from_frag ? VK_ACCESS_SHADER_READ_BIT : 0u,
                                      VK_ACCESS_SHADER_WRITE_BIT,
                                      from_frag ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                                : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
                vk_rt.img_liquid_refl_layout = VK_IMAGE_LAYOUT_GENERAL;
            }
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, liq_pipe);
            VkDescriptorSet lsets[3] = { slot->set0_scene, set1_active, slot->set2_liquid_refl };
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                    vk_rt.pipe_layout_liquid_refl,
                                    0u, 3u, lsets, 0u, NULL);
            vkCmdDispatch(cmd, gx, gy, 1u);
            vk_rt_cmd_img_barrier(cmd, vk_rt.img_liquid_refl.image,
                                  VK_IMAGE_LAYOUT_GENERAL,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_ACCESS_SHADER_WRITE_BIT,
                                  VK_ACCESS_SHADER_READ_BIT,
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            vk_rt.img_liquid_refl_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vk_rt.liquid_refl_valid = true;
        }
    }

    vk_rt.frame_counter++;
    return true;
}

/* ============================================================================
 * Diagnostics & Telemetry
 * ============================================================================ */

void VK_RT_GetStats(vk_rt_stats_t *out_stats)
{
    if (!out_stats) {
        return;
    }
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->requested_mode = VK_RT_RequestedMode();
    out_stats->active_mode = vk_rt.active_mode;
    out_stats->active_backend = vk_rt.active_backend;
    if (vk_rt.ctx) {
        out_stats->hw_supported = vk_rt.ctx->rt_acceleration_structure_supported &&
                                  vk_rt.ctx->rt_ray_query_supported &&
                                  vk_rt.ctx->buffer_device_address_supported &&
                                  vk_rt.ctx->rt_compute_supported;
        out_stats->compute_supported = vk_rt.ctx->rt_compute_supported;
    }
    out_stats->resources_allocated = vk_rt.resources_allocated;
    out_stats->world_ready = vk_rt.world_ready;
    out_stats->world_tris = vk_rt.world_tri_count;
    out_stats->dyn_tris = vk_rt.frame_dyn_tri_count;
    out_stats->light_count = vk_rt.frame_light_count;
    out_stats->material_count = vk_rt.frame_mat_count;
    out_stats->texture_count = vk_rt.frame_tex_count;
    out_stats->world_bvh_nodes = vk_rt.world_bvh_node_count;
    out_stats->dyn_bvh_nodes = vk_rt.frame_dyn_bvh_nodes;
    out_stats->still_frames = vk_rt.still_frames;
    out_stats->bounces = r_rt_bounces ? Q_clip(r_rt_bounces->integer, 0, 4) : 2;
    out_stats->denoise_iterations = (r_rt_denoise && !r_rt_denoise->integer)
        ? 0
        : (r_rt_denoise_iterations ? Q_clip(r_rt_denoise_iterations->integer, 0, 6) : 3);
    out_stats->vram_bytes = vk_rt.img_vram_bytes + vk_rt.geom_vram_bytes;
}

void VK_RT_Report_f(void)
{
    vk_rt_stats_t st;
    VK_RT_GetStats(&st);
    Com_Printf("Vulkan Ray Tracing Report:\n");
    Com_Printf("  Lighting mode: %s (requested: %s)\n",
               VK_RT_ModeName(st.active_mode), VK_RT_ModeName(st.requested_mode));
    Com_Printf("  Active backend: %s (HW supported: %s, Compute BVH supported: %s)\n",
               VK_RT_BackendName(st.active_backend),
               st.hw_supported ? "yes" : "no",
               st.compute_supported ? "yes" : "no");
    Com_Printf("  Scene: %u world tris (%u opaque, %u special), %u dynamic tris (%u opaque), %u lights (%u live), %u materials, %u textures\n",
               st.world_tris, vk_rt.world_opaque_tri_count,
               st.world_tris - min(vk_rt.world_opaque_tri_count, st.world_tris),
               st.dyn_tris, vk_rt.frame_dyn_opaque_tri_count,
               st.light_count, vk_rt.frame_live_dlight_count,
               st.material_count, st.texture_count);
    if (st.active_backend == VK_RT_BACKEND_COMPUTE) {
        Com_Printf("  Compute BVH: %u world nodes, %u dynamic nodes\n",
                   st.world_bvh_nodes, st.dyn_bvh_nodes);
    }
    const int qual = r_rt_quality ? Q_clip(r_rt_quality->integer, 0, 2) : 1;
    Com_Printf("  Settings: quality=%d, scale=%.2f (%ux%u -> %ux%u), bounces=%d, denoise_iters=%d, still_frames=%u, VRAM=%.2f MiB\n",
               qual, vk_rt.active_scale,
               vk_rt.img_extent.width, vk_rt.img_extent.height,
               vk_rt.out_extent.width, vk_rt.out_extent.height,
               st.bounces, st.denoise_iterations, st.still_frames,
               (double)st.vram_bytes / (1024.0 * 1024.0));
}
