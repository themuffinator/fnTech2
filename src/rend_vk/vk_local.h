/*
Copyright (C) 1997-2001 Id Software, Inc.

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

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/math.h"
#include "client/client.h"
#include "client/video.h"
#include "refresh/refresh.h"
#include "renderer/hw_caps.h"
#include "renderer/hdr_output.h"
#include "renderer/presentation_fx.h"
#include "renderer/render_graph.h"
#include "renderer/renderer_backend.h"

#include <stdint.h>

#include "qvk.h"

#define VK_MAX_FRAMES_IN_FLIGHT 2
#define VK_MAX_RECORD_WORKERS 8
#define VK_WORKER_SECONDARY_CMDS_PER_POOL 16u
#define VK_INVALID_FRAME_SLOT UINT32_MAX

/* Portable 64-bit key extraction for Vulkan non-dispatchable handles
 * (uint64_t on 32-bit platforms, pointer on 64-bit platforms). */
#if defined(_WIN64) || defined(__LP64__) || (defined(__x86_64__) && !defined(__ILP32__)) || \
    defined(_M_X64) || defined(__aarch64__) || defined(__powerpc64__)
#define VK_HandleU64(h) ((uint64_t)(uintptr_t)(h))
#else
#define VK_HandleU64(h) ((uint64_t)(h))
#endif

typedef struct vk_frame_context_s {
    VkCommandBuffer command_buffer;
    VkCommandPool worker_cmd_pools[VK_MAX_RECORD_WORKERS];
    VkCommandBuffer worker_secondary_cmds[VK_MAX_RECORD_WORKERS][VK_WORKER_SECONDARY_CMDS_PER_POOL];
    uint32_t worker_cmd_used[VK_MAX_RECORD_WORKERS];
    uint32_t worker_pool_count;
    VkSemaphore image_available;
    VkFence in_flight_fence;
    VkImage depth_image;
    VkDeviceMemory depth_memory;
    VkImageView depth_view;
    // A depth-only view is kept separate from the framebuffer's combined
    // depth/stencil view so native post-process passes can sample depth
    // without exposing stencil data.
    VkImageView depth_sample_view;
    // The native MSAA scene path keeps its multisampled depth attachment
    // separate from the single-sample depth resolve consumed by DOF, rim
    // bloom, and other post-process passes. The existing depth image remains
    // that resolved scene depth in both single- and multisample modes.
    VkImage msaa_color_image;
    VkDeviceMemory msaa_color_memory;
    VkImageView msaa_color_view;
    VkImage msaa_depth_image;
    VkDeviceMemory msaa_depth_memory;
    VkImageView msaa_depth_view;
    // A scaled scene can be smaller than the swapchain. Presentation passes
    // still need a full-size single-sample depth attachment even though their
    // UI/preview work does not consume scene depth.
    VkImage presentation_depth_image;
    VkDeviceMemory presentation_depth_memory;
    VkImageView presentation_depth_view;
    // The rim-only bloom pass reads this view at the fragment's exact screen
    // coordinate, preserving scene visibility without turning the regular
    // bloom extraction into a permanent MRT path.
    VkDescriptorSet bloom_depth_descriptor_set;
    VkFramebuffer *framebuffers;
    VkFramebuffer *msaa_framebuffers;
    VkImage liquid_scene_image;
    VkDeviceMemory liquid_scene_memory;
    VkImageView liquid_scene_view;
    VkDescriptorSet liquid_scene_descriptor_set;
    bool liquid_scene_initialized;
    bool liquid_scene_mips_initialized;
    VkImage liquid_depth_image;
    VkDeviceMemory liquid_depth_memory;
    VkImageView liquid_depth_view;
    VkImageView bound_lava_haze_view;
    bool liquid_depth_initialized;
    // Reserved for the native linear-scene path. These are frame-slot owned
    // rather than swapchain-image owned so an acquired presentation image
    // never determines where HDR scene values live.
    VkImage linear_scene_image;
    VkDeviceMemory linear_scene_memory;
    VkImageView linear_scene_view;
    VkDescriptorSet linear_scene_descriptor_set;
    VkImage linear_scene_copy_image;
    VkDeviceMemory linear_scene_copy_memory;
    VkImageView linear_scene_copy_view;
    VkDescriptorSet linear_scene_copy_descriptor_set;
    VkImageView linear_scene_copy_base_view;
    VkDescriptorSet linear_scene_copy_base_descriptor_set;
    VkFramebuffer linear_scene_framebuffer;
    // When a depth-aware post process is active on an MSAA renderer, this
    // native one-sample framebuffer reproduces OpenGL's single-sample scene
    // input without disabling MSAA for ordinary frames.
    VkFramebuffer linear_scene_single_sample_framebuffer;
    bool linear_scene_copy_initialized;
    bool linear_scene_copy_mips_initialized;
    bool linear_scene_direct_sampled;
    // Bloom receives OpenGL-equivalent authored emission separately from the
    // scene's thresholded highlights. This attachment is allocated per frame
    // slot and is touched only while vk_bloom is active.
    VkImage bloom_emission_image;
    VkDeviceMemory bloom_emission_memory;
    VkImageView bloom_emission_view;
    VkFramebuffer bloom_emission_framebuffer;
    VkFramebuffer bloom_rim_emission_framebuffer;
    bool bloom_emission_initialized;
    /* REND-06: Lazy single-bounce planar reflection target (zero VRAM when off). */
    VkImage reflect_image;
    VkDeviceMemory reflect_memory;
    VkImageView reflect_view;
    VkImage reflect_depth_image;
    VkDeviceMemory reflect_depth_memory;
    VkImageView reflect_depth_view;
    VkFramebuffer reflect_framebuffer;
    VkDescriptorSet reflect_scene_descriptor_set;
    VkDescriptorSet reflect_opaque_descriptor_set;
    VkImageView reflect_bound_refract_view;
    VkDescriptorSet rt_liquid_scene_descriptor_set;
    VkImageView rt_liquid_bound_refract_view;
    VkImageView rt_liquid_bound_refl_view;
    VkFormat reflect_format;
    VkExtent2D reflect_extent;
    bool submitted;
} vk_frame_context_t;

typedef struct vk_swapchain_s {
    VkSwapchainKHR handle;
    VkFormat format;
    VkColorSpaceKHR color_space;
    VkFormat depth_format;
    VkPresentModeKHR present_mode;
    VkPresentModeKHR compatible_present_modes[8];
    uint32_t compatible_present_mode_count;
    VkPresentModeKHR pending_present_mode;
    bool present_mode_change_pending;
    uint64_t next_present_id;
    bool full_screen_exclusive_active;
    VkExtent2D extent;
    VkImage *images;
    VkImageView *views;
    VkSemaphore *render_finished;
    uint32_t *image_frame_slots;
    bool *image_presented;
    uint32_t image_count;
} vk_swapchain_t;

typedef struct vk_scene_pipeline_variant_s {
    VkPipeline multisample_pipeline;
    VkPipeline single_sample_pipeline;
} vk_scene_pipeline_variant_t;

#define VK_MAX_SCENE_PIPELINE_VARIANTS 256
#define VK_SCENE_PIPELINE_HASH_SIZE    512

typedef struct vk_allocator_s vk_allocator_t;

typedef struct vk_allocation_s {
    VkDeviceMemory memory;
    VkDeviceSize offset;
    VkDeviceSize size;
    void *mapped;
    uint32_t block_index;
    bool valid;
} vk_allocation_t;

typedef struct vk_context_s {
    VkInstance instance;
    VkPhysicalDevice physical_device;
    VkDevice device;
    vk_allocator_t *allocator;
    VkPipelineCache pipeline_cache;
    void *pipeline_cache_seed;
    size_t pipeline_cache_seed_size;
    size_t pipeline_cache_saved_size;
    bool retro_3d_pipelines_active;
    char device_name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    uint32_t vendor_id;
    VkPhysicalDeviceType device_type;
    uint32_t instance_api_version;
    uint32_t api_version;
    uint32_t local_vram_mib;
    uint32_t vram_budget_mib;
    uint32_t max_texture_size;
    uint32_t max_framebuffer_width;
    uint32_t max_framebuffer_height;
    uint32_t max_ubo_bytes;
    uint32_t max_ssbo_bytes;
    bool bc_compression_supported;
    bool multi_draw_indirect_supported;
    bool draw_indirect_first_instance_supported;
    bool sampled_image_dynamic_indexing_supported;
    bool descriptor_indexing_supported;
    bool descriptor_indexing_update_after_bind_supported;
    uint32_t max_bindless_sampled_images;
    bool buffer_device_address_supported;
    bool rt_acceleration_structure_supported;
    bool rt_ray_query_supported;
    bool rt_compute_supported;
    uint32_t rt_min_scratch_alignment;
    uint64_t rt_max_primitive_count;
    uint64_t rt_max_instance_count;
    bool draw_indirect_count_supported;
    bool dynamic_rendering_supported;
    bool memory_budget_supported;
    bool swapchain_colorspace_supported;
    bool hdr_metadata_supported;
    bool surface_capabilities2_supported;
    bool surface_maintenance1_supported;
    bool swapchain_maintenance1_supported;
    bool present_id_supported;
    bool present_wait_supported;
    bool full_screen_exclusive_supported;
    r_hdr_output_mode_t hdr_output_mode;
    PFN_vkSetHdrMetadataEXT set_hdr_metadata;
#ifdef VK_KHR_PRESENT_WAIT_EXTENSION_NAME
    PFN_vkWaitForPresentKHR wait_for_present;
#endif
#if defined(_WIN32) && defined(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME)
    PFN_vkAcquireFullScreenExclusiveModeEXT acquire_full_screen_exclusive;
    PFN_vkReleaseFullScreenExclusiveModeEXT release_full_screen_exclusive;
#endif
#if defined(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && defined(VK_KHR_RAY_QUERY_EXTENSION_NAME)
    PFN_vkGetBufferDeviceAddressKHR get_buffer_device_address;
    PFN_vkCreateAccelerationStructureKHR create_acceleration_structure;
    PFN_vkDestroyAccelerationStructureKHR destroy_acceleration_structure;
    PFN_vkGetAccelerationStructureBuildSizesKHR get_as_build_sizes;
    PFN_vkGetAccelerationStructureDeviceAddressKHR get_as_device_address;
    PFN_vkCmdBuildAccelerationStructuresKHR cmd_build_acceleration_structures;
#endif
    PFN_vkCmdDrawIndexedIndirectCountKHR cmd_draw_indexed_indirect_count;
    PFN_vkCmdBeginRenderingKHR cmd_begin_rendering;
    PFN_vkCmdEndRenderingKHR cmd_end_rendering;
    PFN_vkGetPhysicalDeviceMemoryProperties2KHR get_phys_mem_props2;
    r_hw_caps_t hw_caps;
    r_rg_t frame_rg;
    r_rg_pool_t rg_pool;
    uint64_t rg_frame_counter;
    uint64_t last_idle_check_ms;
    // Device-level sampler capability is selected once with the logical
    // device and then consumed by native material sampler creation.
    bool sampler_anisotropy_supported;
    float max_sampler_anisotropy;
    // The alias-model cel pass is a native silhouette wireframe replay. Keep
    // its optional raster requirements explicit: Vulkan does not enable
    // non-solid fill or wide lines unless they were requested at device
    // creation time.
    bool celshading_supported;
    bool independent_blend_supported;
    float min_line_width;
    float max_line_width;
    // Scene MSAA is enabled only when the device can natively resolve both
    // color and depth/stencil through render-pass2. The final presentation,
    // post-process, and sampled scene images remain single-sample targets.
    VkSampleCountFlags scene_sample_counts;
    VkSampleCountFlagBits scene_samples;
    bool depth_stencil_resolve_supported;
    PFN_vkCreateRenderPass2KHR create_render_pass2;
    VkQueue graphics_queue;
    uint32_t graphics_queue_family;
    bool compute_supported;
    VkSurfaceKHR surface;
    // Keep 3D scene and swapchain presentation compatibility explicit. They
    // currently share LDR attachments, but must diverge when the frame-slot
    // floating scene target is enabled.
    VkRenderPass scene_render_pass;
    VkRenderPass reflect_render_pass;
    VkFormat reflect_render_pass_format;
    // A compatible MSAA scene pass that resolves colour but leaves the
    // single-sample depth attachment untouched. It is selected only when no
    // later native pass consumes resolved scene depth.
    VkRenderPass scene_no_depth_resolve_render_pass;
    // Native single-sample scene companions are selected only for a frame
    // whose depth-aware post process requires OpenGL-equivalent scene input.
    // They coexist with the normal MSAA path rather than redirecting to GL or
    // globally downgrading the requested sample count.
    VkRenderPass scene_single_sample_render_pass;
    VkRenderPass scene_load_render_pass;
    VkRenderPass scene_single_sample_load_render_pass;
    VkRenderPass presentation_render_pass;
    VkRenderPass presentation_overlay_render_pass;
    VkRenderPass presentation_load_render_pass;
    VkRenderPass bloom_extract_render_pass;
    VkRenderPass bloom_overlay_extract_render_pass;
    VkRenderPass bloom_rim_extract_render_pass;
    VkCommandPool command_pool;
    vk_frame_context_t frames[VK_MAX_FRAMES_IN_FLIGHT];
    uint32_t frame_count;
    uint32_t current_frame;
    bool scene_single_sample_active;
    vk_scene_pipeline_variant_t
        scene_pipeline_variants[VK_MAX_SCENE_PIPELINE_VARIANTS];
    uint16_t scene_pipeline_hash[VK_SCENE_PIPELINE_HASH_SIZE];
    uint32_t scene_pipeline_variant_count;
    // The 3D scene may render below native presentation resolution. Its
    // frame-slot images stay independent of the swapchain, while UI and the
    // final presentation pass always retain swapchain extent.
    VkFormat scene_format;
    VkExtent2D scene_extent;
    bool scene_is_float;
    bool scene_offscreen_supported;
    // PERF-05: Direct sampling of offscreen linear_scene_image avoids the
    // full-resolution VK_SceneCopy_Record / VK_LinearSceneCopy_Record copy
    // whenever auto-exposure mip reduction is inactive.
    bool direct_scene_sample_active;
    // PERF-05: Optional MRT bloom emission attachment on the single-sample
    // scene pass eliminates the 2nd full-res bloom_extract geometry pass.
    bool scene_bloom_mrt_active;
    // PERF-05: Backface culling (VK_CULL_MODE_FRONT_BIT under negative-Y
    // viewport) for opaque world and non-depthhack opaque entity pipelines.
    bool opaque_cull_enabled;
    // LDR resolution scaling can bypass the sampled fullscreen compositor
    // only when the presentation surface supports a filtered native blit.
    bool scaled_scene_blit_supported;
    bool swapchain_transfer_dst_supported;
    // A full-resolution sampled copy of the presentation image is needed by
    // native refraction and by the final CRT pass. Keep this capability
    // separate from the fast scaled-scene blit so CRT can allocate its
    // intermediate lazily instead of carrying it on every scaled frame.
    bool presentation_scene_copy_supported;
    bool depth_transfer_src_supported;
    VkFormat linear_scene_format;
    bool linear_scene_supported;
    bool linear_scene_mips_supported;
    uint32_t linear_scene_mip_levels;
    uint32_t liquid_scene_mip_levels;
    // REND-13: lazily-allocated single swapchain-extent previous-frame history
    // image for temporal 1998 TFT/LCD ghosting and Monochrome phosphor trails.
    VkImage display_history_image;
    VkDeviceMemory display_history_memory;
    VkImageView display_history_view;
    VkDescriptorSet display_history_descriptor_set;
    bool display_history_initialized;
    vk_swapchain_t swapchain;
} vk_context_t;

typedef struct vk_state_s {
    bool initialized;
    bool media_shutdown;
    bool swapchain_dirty;
    bool surface_lost;
    bool device_lost;
    bool device_lost_recovery_queued;
    vid_native_window_t native_window;
    vk_context_t ctx;
} vk_state_t;

extern vk_state_t vk_state;

bool VK_RegisterScenePipelineVariant(vk_context_t *ctx,
                                     VkPipeline multisample_pipeline,
                                     VkPipeline single_sample_pipeline);
VkPipeline VK_SelectScenePipeline(const vk_context_t *ctx,
                                  VkPipeline multisample_pipeline);
float VK_GetZNear(void);
bool VK_IsLinearPipeline(void);
r_hdr_output_mode_t VK_GetHdrOutputMode(void);
bool VK_IsMtRecordEnabled(void);
bool VK_WaitForSubmittedFrames(vk_context_t *ctx, const char *what);
bool VK_UseNearestUpscale(void);
bool VK_ParallelPipelinesAllowed(const vk_context_t *ctx,
                                 const cvar_t *cvar);
bool VK_CreateWorkerPipelineCaches(vk_context_t *ctx,
                                   VkPipelineCache *out_caches,
                                   uint32_t count);
void VK_MergeAndDestroyWorkerPipelineCaches(vk_context_t *ctx,
                                            VkPipelineCache *caches,
                                            uint32_t count);
void VK_FlushPipelineCacheIfGrown(vk_context_t *ctx);
