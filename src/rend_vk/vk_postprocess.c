/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "vk_postprocess.h"
#include "common/game_profile.h"
#include "common/relight.h"
#include "q1/q1_client.h"
#include "vk_alloc.h"

#include "vk_bloom_spv.h"
#include "vk_crt_spv.h"
#include "vk_dof_spv.h"
#include "vk_menu_blur_spv.h"
#include "vk_debug.h"
#include "vk_entity.h"
#include "vk_postprocess_spv.h"
#include "vk_rt.h"
#include "vk_shadow.h"
#include "vk_ui.h"
#include "vk_volumetrics.h"
#include "vk_world.h"

#include "renderer/bloom_params.h"
#include "renderer/blue_noise.h"
#include "renderer/crt_params.h"
#include "renderer/cvar_sync.h"
#include "renderer/dof_params.h"
#include "renderer/hdr_params.h"
#include "renderer/liquids.h"
#include "renderer/menu_blur.h"
#include "renderer/render_scale.h"
#include "renderer/retro_params.h"
#include "renderer/ssr.h"
#include "renderer/taa.h"
#include "renderer/view_setup.h"

#include <math.h>
#include <string.h>

typedef struct {
    float time;
    float waterwarp;
    float color_enabled;
    float brightness;
    float contrast;
    float saturation;
    float output_size[2];
    float tint[4];
    float split_params[4];
    float split_shadow[4];
    float split_highlight[4];
    float lut_params[4];
    float bloom_final[4];
} vk_postprocess_push_t;

typedef struct {
    // xy = dst_size, zw = src_inv_size.
    float sizes[4];
    // Prefilter: thresh, knee, firefly, sample_step.
    // Upsample:  tent_radius, scatter, 0, 0.
    // Blur:      symmetric tap count, 0, 0, 0.
    float params[4];
    // Prefilter: x > 0.5 when binding 1 carries authored emission.
    float aux[4];
} vk_postprocess_bloom_push_t;

typedef struct {
    float params[4];
    float params2[4];
    float texel[4];
    float precomputed[4];
    float signal_params[4];
    float display_params[4];
} vk_postprocess_crt_push_t;

typedef struct {
    float params[4];    // uBlurRange, uFocusDistance, uFocusRange, uLumaStrength
    float screen[4];    // uScreenWidth, uScreenHeight, zNear, zFar
    float pass_info[4]; // pass_index (0..4), pad, pad, pad
} vk_postprocess_dof_push_t;

_Static_assert(sizeof(vk_postprocess_push_t) == 128,
               "final post-process push constants must match vk_postprocess.frag");
_Static_assert(sizeof(vk_postprocess_bloom_push_t) == 48,
               "bloom push constants must match Vulkan bloom shaders");
_Static_assert(sizeof(vk_postprocess_crt_push_t) == 96,
               "CRT push constants must match vk_crt.frag");
_Static_assert(sizeof(vk_postprocess_dof_push_t) == 48,
               "DOF push constants must match vk_dof.frag");

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    // The sampling view includes the mip chain. The render view is
    // deliberately level zero only, because fullscreen passes target
    // a single mip level.
    VkImageView view;
    VkImageView render_view;
    VkFramebuffer framebuffer;
    uint32_t mip_levels;
    bool initialized;
    bool mip_chain_initialized;
} vk_postprocess_bloom_image_t;

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView level_views[R_BLOOM_MAX_LEVELS];
    VkFramebuffer level_framebuffers[R_BLOOM_MAX_LEVELS];
    bool level_initialized[R_BLOOM_MAX_LEVELS];
    uint32_t mip_levels;
} vk_postprocess_bloom_chain_t;

typedef struct {
    // xy = viewport origin (px), zw = viewport size (px).
    float rect[4];
    // xy = UV tap step, z = alpha, w = reserved.
    float params[4];
} vk_postprocess_menu_blur_push_t;

typedef struct {
    vk_postprocess_bloom_chain_t bloom_chain;
    vk_postprocess_bloom_image_t bloom_scratch;
    vk_postprocess_bloom_image_t dof_coc;
    vk_postprocess_bloom_image_t dof_ping;
    vk_postprocess_bloom_image_t dof_pong;
    vk_postprocess_bloom_image_t dof_scene;
    vk_postprocess_bloom_image_t menu_blur_src;
    vk_postprocess_bloom_image_t menu_blur_half;
    vk_postprocess_bloom_image_t menu_blur_ping;
    vk_postprocess_bloom_image_t menu_blur_pong;
    bool menu_blur_src_initialized;
    VkDescriptorSet final_scene_descriptor_set;
    VkDescriptorSet bloom_scene_descriptor_set;
    VkDescriptorSet bloom_level_descriptor_sets[R_BLOOM_MAX_LEVELS];
    VkDescriptorSet bloom_scratch_descriptor_set;
    VkDescriptorSet dof_coc_descriptor_set;
    VkDescriptorSet dof_down_descriptor_set;
    VkDescriptorSet dof_ping_descriptor_set;
    VkDescriptorSet dof_pong_descriptor_set;
    VkDescriptorSet dof_composite_descriptor_set;
    VkDescriptorSet auto_exposure_scene_descriptor_set;
    VkDescriptorSet auto_exposure_descriptor_sets[2];
    VkDescriptorSet menu_blur_src_descriptor_set;
    VkDescriptorSet menu_blur_half_descriptor_set;
    VkDescriptorSet menu_blur_ping_descriptor_set;
    VkDescriptorSet menu_blur_pong_descriptor_set;
    bool descriptor_lut_active;
    bool descriptor_retro_palette_lut_active;
    bool descriptor_bloom_active;
    bool descriptor_bloom_passes_active;
    bool descriptor_show_bloom_active;
    bool descriptor_bloom_emission_active;
    bool descriptor_dof_active;
    bool descriptor_ssao_active;
    bool descriptor_contact_active;
    bool descriptor_ssr_active;
    bool descriptor_taa_active;
    bool descriptor_motion_blur_active;
    bool descriptor_temporal_hist_valid;
    uint32_t descriptor_temporal_hist_gen;
    bool descriptor_vol_active;
    uint32_t descriptor_vol_gen;
    uint32_t descriptor_r18_lut_gen;
    bool descriptor_hdr_auto_active;
    bool descriptor_nearest_upscale;
    uint32_t descriptor_generation;
    VkBuffer blur_kernel_buffer;
    VkDeviceMemory blur_kernel_memory;
    void *blur_kernel_mapped;
    VkDescriptorSet blur_kernel_descriptor_set;
    // The final shader statically declares the exposure sampler even while
    // automatic exposure is disabled. Keep a separate set for the direct
    // float-scene presentation path so that inactive binding still names the
    // scene image actually transitioned to shader-read layout.
    VkDescriptorSet direct_scene_kernel_descriptor_set;
    VkDescriptorSet auto_exposure_kernel_descriptor_sets[2];
    float blur_kernel_sigma;
    int blur_kernel_tap_count;
    bool blur_kernel_initialized;
} vk_postprocess_frame_resources_t;

typedef struct {
    // std140 vec4 array: symmetric bilinear-paired Gaussian offset/weight in
    // .xy (tap 0 is center; taps 1..count-1 are sampled symmetrically at +/-).
    float offset_weight[R_BLOOM_GAUSS_MAX_TAPS][4];
    // Keep final-pass controls in the existing per-frame UBO rather than
    // expanding the already-full 128-byte push-constant block. The bloom
    // blur stages consume only offset_weight; the final shader consumes hdr too.
    float hdr[4];
    // x = enabled, y/z = clamped scene-luma range, w = adaptation alpha.
    float auto_exposure[4];
    // x = precomputed 1 / hdr_gamma; y = display_gamma; z = tonemap mode;
    // w = hdr_white.
    float hdr_precomputed[4];
    // x = retro mode (0 off, 1 voodoo2, 2 software, 3 psx, 4 n64),
    // y = dither mode, z = filter / palette LUT / VI blur, w = 1 / gamma.
    float voodoo[4];
    // x = virt width, y = virt height, z = inv virt width, w = inv virt height.
    float voodoo2[4];
    // REND-09 / REND-08 trailing controls.
    float hdr_out[4];
    float hdr_out2[4];
    float present_fx[4];
    float present_fx2[4];
    float present_fx3[4];
    // REND-11 SSAO/GTAO controls.
    float ssao[4];
    float ssao_depth[4];
    // REND-12 Volumetrics controls.
    float vol[4];
    float vol2[4];
    // REND-18 / REND-19 / REND-14 post-process controls.
    float r18_grade[4];
    float r14_contact[4];
    float r14_ssr[4];
    float r19_taa[4];
    float r19_reproj[16];
    float uw_warp[4];
    // Depth-reprojected camera motion blur controls.
    float motion_blur[4];
    float uw_inscatter[4];
} vk_postprocess_blur_kernel_t;

_Static_assert(sizeof(vk_postprocess_blur_kernel_t) ==
                   (R_BLOOM_GAUSS_MAX_TAPS + 25) * 4 * sizeof(float),
               "post-process uniform layout must match Vulkan shaders");

typedef struct {
    vk_context_t *ctx;
    bool initialized;
    bool swapchain_ready;
    VkPipelineLayout pipeline_layout;
    VkPipelineLayout crt_pipeline_layout;
    VkPipelineLayout menu_blur_pipeline_layout;
    VkPipeline final_pipeline;
    // Dedicated native pipelines for each progressive dual-filter bloom stage
    // and the optional symmetric separable Gaussian fallback/refinement pass.
    VkPipeline bloom_prefilter_pipeline;
    VkPipeline bloom_downsample_pipeline;
    VkPipeline bloom_upsample_pipeline;
    VkPipeline bloom_blur_x_pipeline;
    VkPipeline bloom_blur_y_pipeline;
    VkPipeline dof_coc_pipeline;
    VkPipeline dof_half_pipeline;
    VkPipeline dof_pipeline;
    VkPipeline crt_pipeline;
    VkPipeline menu_blur_pipeline;
    VkPipeline menu_blur_composite_pipeline;
    VkPipeline auto_exposure_pipeline;
    bool auto_exposure_pipe_attempted;
    bool bloom_pipes_attempted;
    bool dof_pipes_attempted;
    bool crt_pipe_attempted;
    bool menu_blur_pipes_attempted;
    VkRenderPass working_render_pass;
    VkRenderPass bloom_render_pass;
    VkRenderPass bloom_upsample_render_pass;
    VkRenderPass dof_coc_render_pass;
    VkRenderPass dof_half_render_pass;
    VkRenderPass menu_blur_render_pass;
    VkFormat bloom_format;
    VkFormat dof_coc_format;
    VkFormat dof_half_format;
    VkDescriptorSetLayout blur_kernel_descriptor_set_layout;
    VkDescriptorPool blur_kernel_descriptor_pool;
    VkSampler auto_exposure_sampler;
    cvar_t *waterwarp;
    cvar_t *color_correction;
    cvar_t *color_brightness;
    cvar_t *color_contrast;
    cvar_t *color_saturation;
    cvar_t *color_tint;
    cvar_t *color_split_shadows;
    cvar_t *color_split_highlights;
    cvar_t *color_split_strength;
    cvar_t *color_split_balance;
    cvar_t *color_lut;
    cvar_t *color_lut_intensity;
    cvar_t *hdr;
    cvar_t *hdr_tonemap;
    cvar_t *hdr_exposure;
    cvar_t *hdr_white;
    cvar_t *hdr_gamma;
    cvar_t *hdr_auto;
    cvar_t *hdr_auto_min;
    cvar_t *hdr_auto_max;
    cvar_t *hdr_auto_speed;
    cvar_t *bloom;
    cvar_t *bloom_iterations;
    cvar_t *bloom_levels;
    cvar_t *bloom_downscale;
    cvar_t *bloom_firefly;
    cvar_t *bloom_sigma;
    cvar_t *bloom_threshold;
    cvar_t *bloom_knee;
    cvar_t *bloom_intensity;
    cvar_t *bloom_saturation;
    cvar_t *bloom_scene_saturation;
    cvar_t *show_bloom;
    cvar_t *crt;
    cvar_t *crt_legacy;
    cvar_t *crt_amount;
    cvar_t *crt_amount_legacy;
    cvar_t *crt_scanline_strength;
    cvar_t *crt_scanline_strength_legacy;
    cvar_t *crt_mask_strength;
    cvar_t *crt_mask_strength_legacy;
    cvar_t *crt_curvature;
    cvar_t *crt_curvature_legacy;
    cvar_t *crt_chromatic;
    cvar_t *crt_chromatic_legacy;
    cvar_t *signal_ntsc;
    cvar_t *signal_ntsc_strength;
    cvar_t *display_lcd;
    cvar_t *display_lcd_grid;
    cvar_t *display_lcd_ghosting;
    cvar_t *display_mono;
    cvar_t *display_mono_persistence;
    cvar_t *voodoo;
    cvar_t *voodoo_legacy;
    cvar_t *voodoo_dither;
    cvar_t *voodoo_filter;
    cvar_t *voodoo_gamma;
    cvar_t *voodoo_res_height;
    cvar_t *retro_software;
    cvar_t *retro_software_legacy;
    cvar_t *retro_software_palette;
    cvar_t *retro_software_dither;
    cvar_t *retro_software_res_height;
    cvar_t *psx;
    cvar_t *psx_legacy;
    cvar_t *psx_snap;
    cvar_t *psx_affine;
    cvar_t *psx_dither;
    cvar_t *psx_res_height;
    cvar_t *n64;
    cvar_t *n64_3point;
    cvar_t *n64_vi_blur;
    cvar_t *n64_dither;
    cvar_t *n64_res_height;
    cvar_t *dof;
    cvar_t *dof_focus_distance;
    cvar_t *dof_focus_distance_legacy;
    cvar_t *dof_focus_range;
    cvar_t *dof_focus_range_legacy;
    cvar_t *dof_blur_range;
    cvar_t *dof_blur_range_legacy;
    cvar_t *ssao;
    cvar_t *ssao_strength;
    cvar_t *ssao_radius;
    bool waterwarp_active;
    bool color_active;
    bool split_active;
    bool lut_active;
    bool hdr_active;
    bool hdr_auto_active;
    bool display_gamma_active;
    float display_gamma;
    bool bloom_requested;
    bool bloom_active;
    bool bloom_passes_active;
    bool show_bloom_active;
    bool bloom_authored_emission;
    bool dof_requested;
    bool dof_active;
    bool menu_blur_requested;
    bool menu_blur_active;
    float menu_blur_strength;
    uint32_t menu_blur_split;
    r_menu_blur_plan_t menu_blur_plan;
    uint32_t menu_blur_src_w;
    uint32_t menu_blur_src_h;
    uint32_t menu_blur_half_w;
    uint32_t menu_blur_half_h;
    uint32_t menu_blur_level_w;
    uint32_t menu_blur_level_h;
    bool menu_blur_resources_dirty;
    bool menu_blur_alloc_failed;
    uint32_t menu_blur_failed_w;
    uint32_t menu_blur_failed_h;
    const char *menu_blur_last_decline;
    bool ssao_requested;
    bool ssao_active;
    bool contact_requested;
    bool contact_active;
    bool ssr_requested;
    bool ssr_active;
    int ssr_effective_mode;
    bool taa_requested;
    bool taa_active;
    bool motion_blur_requested;
    bool motion_blur_depth_active;
    bool temporal_hist_requested;
    bool temporal_hist_valid;
    uint32_t temporal_hist_width;
    uint32_t temporal_hist_height;
    VkFormat temporal_hist_format;
    uint32_t temporal_hist_gen;
    vk_postprocess_bloom_image_t temporal_hist;
    r_taa_history_state_t taa_state;
    r_taa_frame_params_t taa_params;
    float cur_unjittered_vp[16];
    bool cur_unjittered_vp_valid;
    vec3_t cur_vieworg;
    vec3_t cur_viewangles;
    bool cas_active;
    bool scotopic_active;
    bool r18_lut_active;
    qhandle_t r18_lut_image;
    uint32_t r18_lut_gen;
    bool vol_requested;
    bool vol_active;
    float vol_znear;
    float vol_zfar;
    uint32_t vol_scene_w;
    uint32_t vol_scene_h;
    bool crt_active;
    bool display_history_active;
    uint32_t display_signal_frame;
    bool voodoo_active;
    bool retro_palette_lut_active;
    bool bloom_resources_dirty;
    bool bloom_supported;
    bool bloom_scratch_allocated;
    bool bloom_alloc_failed;
    uint32_t bloom_failed_w;
    uint32_t bloom_failed_h;
    uint32_t bloom_failed_levels;
    bool bloom_scratch_failed;
    bool dof_resources_dirty;
    bool dof_supported;
    bool dof_alloc_failed;
    uint32_t dof_failed_w;
    uint32_t dof_failed_h;
    uint32_t dof_failed_sw;
    uint32_t dof_failed_sh;
    bool temporal_hist_alloc_failed;
    uint32_t temporal_hist_failed_w;
    uint32_t temporal_hist_failed_h;
    VkFormat temporal_hist_failed_fmt;
    cvar_t *cv_retro_software_colormap;
    cvar_t *cv_output_dither;
    cvar_t *cv_hdr_cal;
    cvar_t *cv_hdr_paper_white;
    cvar_t *cv_hdr_max_nits;
    cvar_t *cv_gamma_ui;
    cvar_t *cv_cel_world;
    cvar_t *cv_motion_blur;
    cvar_t *cv_motion_blur_strength;
    cvar_t *cv_underwater;
    cvar_t *cv_rs_filter;
    cvar_t *cv_rs_sharpness;
    bool lut_valid;
    uint32_t descriptor_generation;
    qhandle_t lut_image;
    int lut_width;
    int lut_height;
    float lut_size;
    qhandle_t retro_palette_lut_image;
    uint64_t retro_palette_lut_hash;
    r_bloom_mip_chain_t bloom_chain;
    uint32_t bloom_active_levels;
    r_bloom_pyramid_params_t bloom_pyramid;
    float bloom_prefilter_step;
    uint32_t dof_width;
    uint32_t dof_height;
    uint32_t dof_scene_width;
    uint32_t dof_scene_height;
    vk_postprocess_bloom_image_t auto_exposure_luma;
    vk_postprocess_bloom_image_t auto_exposure[2];
    uint32_t auto_exposure_index;
    bool auto_exposure_valid;
    bool auto_exposure_images_initialized;
    vk_postprocess_frame_resources_t frame_resources[VK_MAX_FRAMES_IN_FLIGHT];
    float tint[4];
    float split_shadow[4];
    float split_highlight[4];
    float hdr_controls[4];
    float auto_exposure_controls[4];
    float hdr_precomputed_controls[4];
    float voodoo_controls[4];
    float voodoo2_controls[4];
    float hdr_out_controls[4];
    float hdr_out2_controls[4];
    float present_fx_controls[4];
    float present_fx2_controls[4];
    float present_fx3_controls[4];
    float ssao_controls[4];
    float ssao_depth_controls[4];
    float vol_controls[4];
    float vol2_controls[4];
    float r18_grade_controls[4];
    float r14_contact_controls[4];
    float r14_ssr_controls[4];
    float r19_taa_controls[4];
    float r19_reproj_controls[16];
    float uw_warp_controls[4];
    float motion_blur_controls[4];
    bool present_fx_active;
    r_exposure_guard_t exposure_guard;
    r_underwater_state_t uw_state;
    r_motion_blur_state_t mb_state;
    uint32_t last_map_checksum;
    vk_postprocess_push_t push;
    vk_postprocess_bloom_push_t bloom_push;
    vk_postprocess_crt_push_t crt_push;
    vk_postprocess_dof_push_t dof_push;
} vk_postprocess_state_t;

static vk_postprocess_state_t vk_postprocess;

static uint32_t VK_PostProcess_ActiveBloomLevels(void);
static void VK_PostProcess_UpdateDirectSceneKernelDescriptors(vk_context_t *ctx);

static vk_postprocess_frame_resources_t *VK_PostProcess_CurrentFrameResources(void)
{
    if (!vk_postprocess.ctx || !vk_postprocess.ctx->frame_count ||
        vk_postprocess.ctx->current_frame >= vk_postprocess.ctx->frame_count) {
        return NULL;
    }
    return &vk_postprocess.frame_resources[vk_postprocess.ctx->current_frame];
}

static VkImageView VK_PostProcess_CurrentSceneView(void)
{
    if (!vk_postprocess.ctx || !vk_postprocess.ctx->frame_count ||
        vk_postprocess.ctx->current_frame >= vk_postprocess.ctx->frame_count) {
        return VK_NULL_HANDLE;
    }
    vk_frame_context_t *frame =
        &vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame];
    if (frame->linear_scene_view &&
        vk_postprocess.ctx->direct_scene_sample_active) {
        return frame->linear_scene_view;
    }
    return frame->linear_scene_copy_view
        ? frame->linear_scene_copy_view : frame->liquid_scene_view;
}

// HDR scene data must not be quantized while bloom or DOF samples it. The
// presentation image remains UNORM; only native post-process working targets
// follow the frame-slot float scene format.
static VkFormat VK_PostProcess_WorkingFormat(void)
{
    if (!vk_postprocess.ctx) {
        return VK_FORMAT_UNDEFINED;
    }
    return vk_postprocess.ctx->frames[0].linear_scene_image
        ? vk_postprocess.ctx->scene_format
        : vk_postprocess.ctx->swapchain.format;
}

static VkImageView VK_PostProcess_CurrentBloomEmissionView(void)
{
    if (!vk_postprocess.ctx || !vk_postprocess.ctx->frame_count ||
        vk_postprocess.ctx->current_frame >= vk_postprocess.ctx->frame_count) {
        return VK_NULL_HANDLE;
    }
    return vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame]
        .bloom_emission_view;
}

static VkImageView VK_PostProcess_CurrentDepthView(void)
{
    if (!vk_postprocess.ctx || !vk_postprocess.ctx->frame_count ||
        vk_postprocess.ctx->current_frame >= vk_postprocess.ctx->frame_count) {
        return VK_NULL_HANDLE;
    }
    return vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame]
        .depth_sample_view;
}

static bool VK_PostProcess_Check(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) {
        return true;
    }
    Com_SetLastError(va("Vulkan post-process %s failed: %d", what, (int)result));
    return false;
}

static void VK_PostProcess_DestroyBlurKernelResources(void)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device) {
        return;
    }

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        frame->blur_kernel_mapped = NULL;
        if (frame->blur_kernel_buffer) {
            VkBuffer buf = frame->blur_kernel_buffer;
            vkDestroyBuffer(ctx->device, buf, NULL);
            VK_Alloc_FreeBuffer(ctx, buf);
            frame->blur_kernel_buffer = VK_NULL_HANDLE;
        }
        frame->blur_kernel_memory = VK_NULL_HANDLE;
        frame->blur_kernel_descriptor_set = VK_NULL_HANDLE;
        frame->direct_scene_kernel_descriptor_set = VK_NULL_HANDLE;
        frame->auto_exposure_kernel_descriptor_sets[0] = VK_NULL_HANDLE;
        frame->auto_exposure_kernel_descriptor_sets[1] = VK_NULL_HANDLE;
        frame->blur_kernel_sigma = 0.0f;
        frame->blur_kernel_tap_count = 0;
        frame->blur_kernel_initialized = false;
    }
    if (vk_postprocess.blur_kernel_descriptor_pool) {
        vkDestroyDescriptorPool(ctx->device,
                                vk_postprocess.blur_kernel_descriptor_pool,
                                NULL);
        vk_postprocess.blur_kernel_descriptor_pool = VK_NULL_HANDLE;
    }
    if (vk_postprocess.blur_kernel_descriptor_set_layout) {
        vkDestroyDescriptorSetLayout(
            ctx->device, vk_postprocess.blur_kernel_descriptor_set_layout,
            NULL);
        vk_postprocess.blur_kernel_descriptor_set_layout = VK_NULL_HANDLE;
    }
    if (vk_postprocess.auto_exposure_sampler) {
        vkDestroySampler(ctx->device, vk_postprocess.auto_exposure_sampler,
                         NULL);
        vk_postprocess.auto_exposure_sampler = VK_NULL_HANDLE;
    }
}

static bool VK_PostProcess_CreateBlurKernelBuffer(
    vk_postprocess_frame_resources_t *frame)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !frame) {
        return false;
    }

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = sizeof(vk_postprocess_blur_kernel_t),
        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (!VK_PostProcess_Check(vkCreateBuffer(ctx->device, &buffer_info, NULL,
                                              &frame->blur_kernel_buffer),
                              "vkCreateBuffer(blur kernel)")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(ctx, frame->blur_kernel_buffer,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &frame->blur_kernel_memory,
                                    &frame->blur_kernel_mapped,
                                    "blur kernel")) {
        vkDestroyBuffer(ctx->device, frame->blur_kernel_buffer, NULL);
        frame->blur_kernel_buffer = VK_NULL_HANDLE;
        return false;
    }
    memset(frame->blur_kernel_mapped, 0, sizeof(vk_postprocess_blur_kernel_t));
    return true;
}

static bool VK_PostProcess_CreateBlurKernelResources(void)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device) {
        return false;
    }

    VkDescriptorSetLayoutBinding bindings[6] = {
        {
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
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
        {
            .binding = 4,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
        {
            .binding = 5,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        },
    };
    VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(bindings),
        .pBindings = bindings,
    };
    if (!VK_PostProcess_Check(vkCreateDescriptorSetLayout(
                                  ctx->device, &layout_info, NULL,
                                  &vk_postprocess.blur_kernel_descriptor_set_layout),
                              "vkCreateDescriptorSetLayout(blur kernel)")) {
        return false;
    }

    VkDescriptorPoolSize pool_sizes[] = {
        {
            .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .descriptorCount = VK_MAX_FRAMES_IN_FLIGHT * 4,
        },
        {
            .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = VK_MAX_FRAMES_IN_FLIGHT * 20,
        },
    };
    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = VK_MAX_FRAMES_IN_FLIGHT * 4,
        .poolSizeCount = q_countof(pool_sizes),
        .pPoolSizes = pool_sizes,
    };
    if (!VK_PostProcess_Check(vkCreateDescriptorPool(
                                  ctx->device, &pool_info, NULL,
                                  &vk_postprocess.blur_kernel_descriptor_pool),
                              "vkCreateDescriptorPool(blur kernel)")) {
        VK_PostProcess_DestroyBlurKernelResources();
        return false;
    }

    VkDescriptorSetLayout layouts[VK_MAX_FRAMES_IN_FLIGHT * 4];
    for (uint32_t i = 0; i < q_countof(layouts); ++i) {
        layouts[i] = vk_postprocess.blur_kernel_descriptor_set_layout;
    }
    VkDescriptorSet descriptor_sets[VK_MAX_FRAMES_IN_FLIGHT * 4];
    VkDescriptorSetAllocateInfo allocation_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_postprocess.blur_kernel_descriptor_pool,
        .descriptorSetCount = q_countof(descriptor_sets),
        .pSetLayouts = layouts,
    };
    if (!VK_PostProcess_Check(vkAllocateDescriptorSets(ctx->device,
                                                        &allocation_info,
                                                        descriptor_sets),
                              "vkAllocateDescriptorSets(blur kernel)")) {
        VK_PostProcess_DestroyBlurKernelResources();
        return false;
    }

    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        frame->blur_kernel_descriptor_set = descriptor_sets[i];
        frame->auto_exposure_kernel_descriptor_sets[0] =
            descriptor_sets[VK_MAX_FRAMES_IN_FLIGHT + i];
        frame->auto_exposure_kernel_descriptor_sets[1] =
            descriptor_sets[VK_MAX_FRAMES_IN_FLIGHT * 2 + i];
        frame->direct_scene_kernel_descriptor_set =
            descriptor_sets[VK_MAX_FRAMES_IN_FLIGHT * 3 + i];
        if (!VK_PostProcess_CreateBlurKernelBuffer(frame)) {
            VK_PostProcess_DestroyBlurKernelResources();
            return false;
        }

        VkDescriptorBufferInfo buffer_info = {
            .buffer = frame->blur_kernel_buffer,
            .range = sizeof(vk_postprocess_blur_kernel_t),
        };
        VkWriteDescriptorSet writes[4] = {
            {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = frame->blur_kernel_descriptor_set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .pBufferInfo = &buffer_info,
            },
        };
        writes[1] = writes[0];
        writes[1].dstSet = frame->auto_exposure_kernel_descriptor_sets[0];
        writes[2] = writes[0];
        writes[2].dstSet = frame->auto_exposure_kernel_descriptor_sets[1];
        writes[3] = writes[0];
        writes[3].dstSet = frame->direct_scene_kernel_descriptor_set;
        vkUpdateDescriptorSets(ctx->device, q_countof(writes), writes, 0, NULL);
    }
    VkSamplerCreateInfo sampler_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = 0.0f,
    };
    if (!VK_PostProcess_Check(vkCreateSampler(ctx->device, &sampler_info, NULL,
                                               &vk_postprocess.auto_exposure_sampler),
                              "vkCreateSampler(auto exposure)")) {
        VK_PostProcess_DestroyBlurKernelResources();
        return false;
    }
    VK_PostProcess_UpdateDirectSceneKernelDescriptors(ctx);
    return true;
}

static void VK_PostProcess_UpdateDirectSceneKernelDescriptors(vk_context_t *ctx)
{
    if (!ctx || !ctx->device || !vk_postprocess.auto_exposure_sampler) {
        return;
    }
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_frame_context_t *scene_frame = &ctx->frames[i];
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        if (!scene_frame->linear_scene_view ||
            !frame->direct_scene_kernel_descriptor_set) {
            continue;
        }
        VkDescriptorImageInfo image_info = {
            .sampler = vk_postprocess.auto_exposure_sampler,
            .imageView = scene_frame->linear_scene_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkImageView vol_3d = VK_Volumetrics_GetFroxelImageView();
        VkImageView vol_2d = VK_Volumetrics_GetRaymarchImageView();
        VkSampler vol_samp = VK_Volumetrics_GetLinearSampler();
        VkDescriptorImageInfo vol_3d_info = {
            .sampler = vol_samp,
            .imageView = vol_3d,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkDescriptorImageInfo vol_2d_info = {
            .sampler = vol_samp,
            .imageView = vol_2d,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet writes[17];
        uint32_t wc = 0;
        writes[wc++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->direct_scene_kernel_descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &image_info,
        };
        VkDescriptorSet ksets[4] = {
            frame->direct_scene_kernel_descriptor_set,
            frame->blur_kernel_descriptor_set,
            frame->auto_exposure_kernel_descriptor_sets[0],
            frame->auto_exposure_kernel_descriptor_sets[1],
        };
        for (int k = 0; k < 4; ++k) {
            if (!ksets[k]) continue;
            writes[wc++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = ksets[k],
                .dstBinding = 2,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &image_info,
            };
            writes[wc++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = ksets[k],
                .dstBinding = 5,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &image_info,
            };
            if (vol_3d && vol_2d && vol_samp) {
                writes[wc++] = (VkWriteDescriptorSet){
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = ksets[k],
                    .dstBinding = 3,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .pImageInfo = &vol_3d_info,
                };
                writes[wc++] = (VkWriteDescriptorSet){
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = ksets[k],
                    .dstBinding = 4,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .pImageInfo = &vol_2d_info,
                };
            }
        }
        vkUpdateDescriptorSets(ctx->device, wc, writes, 0, NULL);
    }
}

static void VK_PostProcess_UpdateBlurKernel(float sigma)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!frame || !frame->blur_kernel_mapped) {
        return;
    }

    // This UBO is host-coherent and per frame-slot. HDR controls therefore
    // update without a descriptor rewrite or any additional allocation even
    // while the blur weights themselves stay cached.
    vk_postprocess_blur_kernel_t *mapped = frame->blur_kernel_mapped;
    memcpy(mapped->hdr, vk_postprocess.hdr_controls, sizeof(mapped->hdr));
    memcpy(mapped->auto_exposure, vk_postprocess.auto_exposure_controls,
           sizeof(mapped->auto_exposure));
    memcpy(mapped->hdr_precomputed, vk_postprocess.hdr_precomputed_controls,
           sizeof(mapped->hdr_precomputed));
    memcpy(mapped->voodoo, vk_postprocess.voodoo_controls,
           sizeof(mapped->voodoo));
    memcpy(mapped->voodoo2, vk_postprocess.voodoo2_controls,
           sizeof(mapped->voodoo2));
    memcpy(mapped->hdr_out, vk_postprocess.hdr_out_controls,
           sizeof(mapped->hdr_out));
    memcpy(mapped->hdr_out2, vk_postprocess.hdr_out2_controls,
           sizeof(mapped->hdr_out2));
    memcpy(mapped->present_fx, vk_postprocess.present_fx_controls,
           sizeof(mapped->present_fx));
    memcpy(mapped->present_fx2, vk_postprocess.present_fx2_controls,
           sizeof(mapped->present_fx2));
    memcpy(mapped->present_fx3, vk_postprocess.present_fx3_controls,
           sizeof(mapped->present_fx3));
    memcpy(mapped->ssao, vk_postprocess.ssao_controls,
           sizeof(mapped->ssao));
    memcpy(mapped->ssao_depth, vk_postprocess.ssao_depth_controls,
           sizeof(mapped->ssao_depth));
    memcpy(mapped->vol, vk_postprocess.vol_controls,
           sizeof(mapped->vol));
    memcpy(mapped->vol2, vk_postprocess.vol2_controls,
           sizeof(mapped->vol2));
    memcpy(mapped->r18_grade, vk_postprocess.r18_grade_controls,
           sizeof(mapped->r18_grade));
    memcpy(mapped->r14_contact, vk_postprocess.r14_contact_controls,
           sizeof(mapped->r14_contact));
    memcpy(mapped->r14_ssr, vk_postprocess.r14_ssr_controls,
           sizeof(mapped->r14_ssr));
    memcpy(mapped->r19_taa, vk_postprocess.r19_taa_controls,
           sizeof(mapped->r19_taa));
    memcpy(mapped->r19_reproj, vk_postprocess.r19_reproj_controls,
           sizeof(mapped->r19_reproj));
    memcpy(mapped->uw_warp, vk_postprocess.uw_warp_controls,
           sizeof(mapped->uw_warp));
    Vector4Copy(vk_postprocess.uw_state.inscatter, mapped->uw_inscatter);
    memcpy(mapped->motion_blur, vk_postprocess.motion_blur_controls,
           sizeof(mapped->motion_blur));

    sigma = Q_clipf(sigma, R_BLOOM_MIN_SIGMA, R_BLOOM_MAX_SIGMA);
    if (frame->blur_kernel_initialized &&
        fabsf(frame->blur_kernel_sigma - sigma) <= 0.00001f) {
        return;
    }

    r_bloom_gaussian_kernel_t kernel;
    R_Bloom_BuildSymmetricGaussian(sigma, R_BLOOM_GAUSS_MAX_RADIUS, &kernel);
    for (int i = 0; i < kernel.tap_count; ++i) {
        mapped->offset_weight[i][0] = kernel.offsets[i];
        mapped->offset_weight[i][1] = kernel.weights[i];
        mapped->offset_weight[i][2] = 0.0f;
        mapped->offset_weight[i][3] = 0.0f;
    }
    for (int i = kernel.tap_count; i < R_BLOOM_GAUSS_MAX_TAPS; ++i) {
        mapped->offset_weight[i][0] = 0.0f;
        mapped->offset_weight[i][1] = 0.0f;
        mapped->offset_weight[i][2] = 0.0f;
        mapped->offset_weight[i][3] = 0.0f;
    }
    frame->blur_kernel_sigma = kernel.sigma;
    frame->blur_kernel_tap_count = kernel.tap_count;
    frame->blur_kernel_initialized = true;
}

static void VK_PostProcess_ParseColor(cvar_t *self, float output[4])
{
    color_t color;

    if (!SCR_ParseColor(self->string, &color)) {
        Com_WPrintf("Invalid value '%s' for '%s'\n", self->string, self->name);
        Cvar_Reset(self);
        color.u32 = COLOR_U32_WHITE;
    }

    output[0] = color.u8[0] / 255.0f;
    output[1] = color.u8[1] / 255.0f;
    output[2] = color.u8[2] / 255.0f;
    output[3] = 1.0f;
}

static void VK_PostProcess_ColorTintChanged(cvar_t *self)
{
    VK_PostProcess_ParseColor(self, vk_postprocess.tint);
}

static void VK_PostProcess_ColorSplitShadowsChanged(cvar_t *self)
{
    VK_PostProcess_ParseColor(self, vk_postprocess.split_shadow);
}

static void VK_PostProcess_ColorSplitHighlightsChanged(cvar_t *self)
{
    VK_PostProcess_ParseColor(self, vk_postprocess.split_highlight);
}

static void VK_PostProcess_DestroyExternalDescriptors(
    vk_postprocess_frame_resources_t *frame)
{
    if (!frame) {
        return;
    }
    VK_UI_DestroyExternalImageDescriptor(&frame->final_scene_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->bloom_scene_descriptor_set);
    for (uint32_t i = 0; i < R_BLOOM_MAX_LEVELS; ++i) {
        VK_UI_DestroyExternalImageDescriptor(
            &frame->bloom_level_descriptor_sets[i]);
    }
    VK_UI_DestroyExternalImageDescriptor(&frame->bloom_scratch_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->dof_coc_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->dof_down_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->dof_ping_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->dof_pong_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->dof_composite_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->auto_exposure_scene_descriptor_set);
    VK_UI_DestroyExternalImageDescriptor(&frame->auto_exposure_descriptor_sets[0]);
    VK_UI_DestroyExternalImageDescriptor(&frame->auto_exposure_descriptor_sets[1]);
    frame->descriptor_lut_active = false;
    frame->descriptor_retro_palette_lut_active = false;
    frame->descriptor_bloom_active = false;
    frame->descriptor_bloom_passes_active = false;
    frame->descriptor_show_bloom_active = false;
    frame->descriptor_ssao_active = false;
    frame->descriptor_contact_active = false;
    frame->descriptor_ssr_active = false;
    frame->descriptor_taa_active = false;
    frame->descriptor_motion_blur_active = false;
    frame->descriptor_temporal_hist_valid = false;
    frame->descriptor_temporal_hist_gen = 0;
    frame->descriptor_vol_active = false;
    frame->descriptor_vol_gen = 0;
    frame->descriptor_r18_lut_gen = 0;
    frame->descriptor_bloom_emission_active = false;
    frame->descriptor_dof_active = false;
    frame->descriptor_hdr_auto_active = false;
    frame->descriptor_generation = 0;
}

static void VK_PostProcess_DestroyAllExternalDescriptors(void)
{
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        VK_PostProcess_DestroyExternalDescriptors(&vk_postprocess.frame_resources[i]);
    }
}

static void VK_PostProcess_ResetColorLut(void)
{
    vk_postprocess.lut_image = 0;
    vk_postprocess.lut_width = 0;
    vk_postprocess.lut_height = 0;
    vk_postprocess.lut_size = 0.0f;
    vk_postprocess.lut_valid = false;
    vk_postprocess.descriptor_generation++;
    if (!vk_postprocess.descriptor_generation) {
        vk_postprocess.descriptor_generation = 1;
    }
}

static void VK_PostProcess_ColorLutChanged(cvar_t *self)
{
    VK_PostProcess_ResetColorLut();
    if (!self || !self->string[0]) {
        return;
    }

    qhandle_t image = VK_UI_RegisterImage(
        self->string, IT_PIC, IF_PERMANENT | IF_EXACT | IF_NO_COLOR_ADJUST);
    if (!image) {
        Com_WPrintf("Vulkan color LUT '%s' could not be loaded\n", self->string);
        return;
    }

    int width = 0;
    int height = 0;
    VK_UI_GetPicSize(&width, &height, image);
    if (width <= 0 || height <= 0) {
        Com_WPrintf("Vulkan color LUT '%s' has invalid dimensions\n", self->string);
        return;
    }

    int size = 0;
    if (width == height * height) {
        size = height;
    } else if (height == width * width) {
        size = width;
    }
    if (size <= 0) {
        Com_WPrintf("Vulkan color LUT '%s' expects NxN strip (got %dx%d)\n",
                    self->string, width, height);
        return;
    }

    vk_postprocess.lut_image = image;
    vk_postprocess.lut_width = width;
    vk_postprocess.lut_height = height;
    vk_postprocess.lut_size = (float)size;
    vk_postprocess.lut_valid = true;
}

static bool VK_PostProcess_EnsureRetroPaletteLut(void)
{
    extern uint32_t d_8to24table[256];
    if (!vk_postprocess.cv_retro_software_colormap) {
        vk_postprocess.cv_retro_software_colormap = Cvar_FindVar("r_retro_software_colormap");
    }
    const cvar_t *use_cm = vk_postprocess.cv_retro_software_colormap;
    const uint8_t *cm = (Com_GameUsesQ1Runtime() && (!use_cm || use_cm->integer) &&
                         Q1_Colormap_IsLoaded())
                            ? Q1_Colormap_Data()
                            : NULL;
    const uint64_t hash = R_Retro_HashPalette(d_8to24table) ^
                          (cm ? (Q1_Colormap_Hash() * UINT64_C(0x9e3779b97f4a7c15)) : 0u);
    if (vk_postprocess.retro_palette_lut_image &&
        vk_postprocess.retro_palette_lut_hash == hash &&
        VK_UI_GetImageView(vk_postprocess.retro_palette_lut_image)) {
        return true;
    }

    byte *rgba = Z_Malloc((size_t)R_RETRO_PALETTE_LUT_WIDTH *
                          (size_t)R_RETRO_PALETTE_LUT_HEIGHT * 4u);
    if (cm) {
        R_Retro_BuildColormapLut32(d_8to24table, cm, rgba);
    } else {
        R_Retro_BuildPaletteLut32(d_8to24table, rgba);
    }
    qhandle_t handle = VK_UI_RegisterRawImage(
        "**retro_palette_lut**", R_RETRO_PALETTE_LUT_WIDTH,
        R_RETRO_PALETTE_LUT_HEIGHT, rgba, IT_PIC,
        IF_PERMANENT | IF_EXACT | IF_NO_COLOR_ADJUST);
    Z_Free(rgba);
    if (!handle || !VK_UI_GetImageView(handle)) {
        return false;
    }

    vk_postprocess.retro_palette_lut_image = handle;
    vk_postprocess.retro_palette_lut_hash = hash;
    vk_postprocess.descriptor_generation++;
    if (!vk_postprocess.descriptor_generation) {
        vk_postprocess.descriptor_generation = 1;
    }
    return true;
}

static void VK_PostProcess_UpdateExternalDescriptors(void)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!frame) {
        return;
    }
    const bool nearest_upscale = VK_UseNearestUpscale();
    if (frame->descriptor_generation == vk_postprocess.descriptor_generation &&
        frame->descriptor_lut_active == vk_postprocess.lut_active &&
        frame->descriptor_retro_palette_lut_active ==
            vk_postprocess.retro_palette_lut_active &&
        frame->descriptor_bloom_active == vk_postprocess.bloom_active &&
        frame->descriptor_bloom_passes_active ==
            vk_postprocess.bloom_passes_active &&
        frame->descriptor_show_bloom_active ==
            vk_postprocess.show_bloom_active &&
        frame->descriptor_bloom_emission_active ==
            vk_postprocess.bloom_authored_emission &&
        frame->descriptor_dof_active == vk_postprocess.dof_active &&
        frame->descriptor_ssao_active == vk_postprocess.ssao_active &&
        frame->descriptor_contact_active == vk_postprocess.contact_active &&
        frame->descriptor_ssr_active == vk_postprocess.ssr_active &&
        frame->descriptor_taa_active == vk_postprocess.taa_active &&
        frame->descriptor_motion_blur_active ==
            vk_postprocess.motion_blur_depth_active &&
        frame->descriptor_temporal_hist_valid == vk_postprocess.temporal_hist_valid &&
        frame->descriptor_temporal_hist_gen == vk_postprocess.temporal_hist_gen &&
        frame->descriptor_vol_active == vk_postprocess.vol_active &&
        frame->descriptor_vol_gen == VK_Volumetrics_GetResourceGeneration() &&
        frame->descriptor_r18_lut_gen ==
            (vk_postprocess.r18_lut_active ? vk_postprocess.r18_lut_gen : 0u) &&
        frame->descriptor_hdr_auto_active == vk_postprocess.hdr_auto_active &&
        frame->descriptor_nearest_upscale == nearest_upscale) {
        return;
    }

    VK_PostProcess_DestroyExternalDescriptors(frame);
    VkImageView scene_view = VK_PostProcess_CurrentSceneView();
    if (!scene_view) {
        return;
    }
    // The final fragment module declares auto-exposure, depth, and volumetric
    // samplers even when disabled, so keep every frame-slot kernel descriptor valid.
    if (frame->blur_kernel_descriptor_set &&
        vk_postprocess.auto_exposure_sampler) {
        VkImageView depth_view = (vk_postprocess.ssao_active ||
                                  vk_postprocess.contact_active ||
                                  vk_postprocess.ssr_active ||
                                  vk_postprocess.taa_active ||
                                  vk_postprocess.vol_active ||
                                  vk_postprocess.motion_blur_depth_active)
            ? VK_PostProcess_CurrentDepthView() : VK_NULL_HANDLE;
        VkImageView direct_scene_view =
            (vk_postprocess.ctx &&
             vk_postprocess.ctx->current_frame < vk_postprocess.ctx->frame_count &&
             vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame].linear_scene_view)
                ? vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame].linear_scene_view
                : scene_view;
        VkImageView hist_view = (vk_postprocess.temporal_hist_valid &&
                                 vk_postprocess.temporal_hist.view)
            ? vk_postprocess.temporal_hist.view : scene_view;
        VkImageView direct_hist_view = (vk_postprocess.temporal_hist_valid &&
                                        vk_postprocess.temporal_hist.view)
            ? vk_postprocess.temporal_hist.view : direct_scene_view;
        VkSampler hist_smp = VK_Volumetrics_GetLinearSampler()
            ? VK_Volumetrics_GetLinearSampler() : vk_postprocess.auto_exposure_sampler;
        VkDescriptorImageInfo hist_info = {
            .sampler = hist_smp,
            .imageView = hist_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkDescriptorImageInfo direct_hist_info = {
            .sampler = hist_smp,
            .imageView = direct_hist_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkDescriptorImageInfo image_info = {
            .sampler = vk_postprocess.auto_exposure_sampler,
            .imageView = scene_view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkDescriptorImageInfo depth_info = {
            .sampler = vk_postprocess.auto_exposure_sampler,
            .imageView = depth_view ? depth_view : scene_view,
            .imageLayout = depth_view
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkDescriptorImageInfo direct_depth_info = {
            .sampler = vk_postprocess.auto_exposure_sampler,
            .imageView = depth_view ? depth_view : direct_scene_view,
            .imageLayout = depth_view
                ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkImageView vol_3d = VK_Volumetrics_GetFroxelImageView();
        VkImageView vol_2d = VK_Volumetrics_GetRaymarchImageView();
        VkSampler vol_samp = VK_Volumetrics_GetLinearSampler();
        VkDescriptorImageInfo vol_3d_info = {
            .sampler = vol_samp,
            .imageView = vol_3d,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkDescriptorImageInfo vol_2d_info = {
            .sampler = vol_samp,
            .imageView = vol_2d,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet writes[17];
        uint32_t write_count = 0;
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = frame->blur_kernel_descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &image_info,
        };
        VkDescriptorSet ksets[4] = {
            frame->blur_kernel_descriptor_set,
            frame->direct_scene_kernel_descriptor_set,
            frame->auto_exposure_kernel_descriptor_sets[0],
            frame->auto_exposure_kernel_descriptor_sets[1],
        };
        for (int k = 0; k < 4; ++k) {
            if (!ksets[k]) continue;
            const bool is_direct = (k == 1);
            writes[write_count++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = ksets[k],
                .dstBinding = 2,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = is_direct ? &direct_depth_info : &depth_info,
            };
            writes[write_count++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = ksets[k],
                .dstBinding = 5,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = is_direct ? &direct_hist_info : &hist_info,
            };
            if (vol_3d && vol_2d && vol_samp) {
                writes[write_count++] = (VkWriteDescriptorSet){
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = ksets[k],
                    .dstBinding = 3,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .pImageInfo = &vol_3d_info,
                };
                writes[write_count++] = (VkWriteDescriptorSet){
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = ksets[k],
                    .dstBinding = 4,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .pImageInfo = &vol_2d_info,
                };
            }
        }
        vkUpdateDescriptorSets(vk_postprocess.ctx->device, write_count, writes,
                               0, NULL);
    }

    if (vk_postprocess.dof_active) {
        VkImageView depth_view = VK_PostProcess_CurrentDepthView();
        if (!depth_view || !frame->dof_coc.view || !frame->dof_ping.view ||
            !frame->dof_pong.view || !frame->dof_scene.view) {
            Com_WPrintf("Vulkan depth-aware DOF resources are unavailable\n");
            vk_postprocess.dof_active = false;
        } else {
            frame->dof_coc_descriptor_set =
                VK_UI_CreateExternalImageDescriptor(
                    depth_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            frame->dof_down_descriptor_set =
                VK_UI_CreateExternalImagePairDescriptor(
                    scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    frame->dof_coc.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            frame->dof_ping_descriptor_set =
                VK_UI_CreateExternalImageDescriptor(
                    frame->dof_ping.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            frame->dof_pong_descriptor_set =
                VK_UI_CreateExternalImageDescriptor(
                    frame->dof_pong.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            frame->dof_composite_descriptor_set =
                VK_UI_CreateExternalImageTripleDescriptor(
                    scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    frame->dof_coc.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    frame->dof_ping.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (!frame->dof_coc_descriptor_set || !frame->dof_down_descriptor_set ||
                !frame->dof_ping_descriptor_set || !frame->dof_pong_descriptor_set ||
                !frame->dof_composite_descriptor_set) {
                Com_WPrintf("Vulkan depth-aware DOF descriptors could not be allocated\n");
                VK_PostProcess_DestroyExternalDescriptors(frame);
                vk_postprocess.dof_active = false;
            }
        }
    }

    // This is the native counterpart to gl_showbloom: sample the completed
    // level-zero bloom pyramid output directly, bypassing display transforms.
    // level_views[0] names only mip zero, matching GL's TEXNUM_PP_BLUR_0.
    VkImageView bloom_level0_view = frame->bloom_chain.level_views[0];
    VkImageView source_scene_view = vk_postprocess.show_bloom_active &&
                                    bloom_level0_view
        ? bloom_level0_view
        : (vk_postprocess.dof_active ? frame->dof_scene.view : scene_view);
    VkImageView lut_view = source_scene_view;
    if (vk_postprocess.retro_palette_lut_active) {
        lut_view = VK_UI_GetImageView(vk_postprocess.retro_palette_lut_image);
        if (!lut_view) {
            Com_WPrintf("Vulkan retro palette LUT image is unavailable\n");
            vk_postprocess.retro_palette_lut_active = false;
            lut_view = source_scene_view;
        }
    } else if (vk_postprocess.lut_active) {
        qhandle_t active_lut_h = vk_postprocess.r18_lut_active
            ? vk_postprocess.r18_lut_image : vk_postprocess.lut_image;
        lut_view = VK_UI_GetImageView(active_lut_h);
        if (!lut_view) {
            Com_WPrintf("Vulkan color LUT image is unavailable\n");
            if (vk_postprocess.r18_lut_active) {
                vk_postprocess.r18_lut_active = false;
            } else {
                vk_postprocess.lut_valid = false;
            }
            vk_postprocess.lut_active = false;
            lut_view = source_scene_view;
        }
    }

    // Bind bloom level zero only when bloom passes will actually populate and
    // transition it to SHADER_READ_ONLY_OPTIMAL this frame. When intensity is
    // zero and show_bloom is off, bind source_scene_view instead so no
    // UNDEFINED image layout is ever statically bound in the final pass.
    VkImageView bloom_view = vk_postprocess.bloom_passes_active &&
                             bloom_level0_view
        ? bloom_level0_view : source_scene_view;
    if (vk_postprocess.lut_active || vk_postprocess.retro_palette_lut_active ||
        vk_postprocess.bloom_active || vk_postprocess.dof_active ||
        nearest_upscale) {
        frame->final_scene_descriptor_set =
            VK_UI_CreateExternalImageTripleDescriptorEx(
                source_scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                lut_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                bloom_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                nearest_upscale && !vk_postprocess.show_bloom_active);
        if (!frame->final_scene_descriptor_set) {
            Com_WPrintf("Vulkan post-process final descriptor could not be allocated\n");
            VK_PostProcess_DestroyExternalDescriptors(frame);
            vk_postprocess.lut_active = false;
            vk_postprocess.retro_palette_lut_active = false;
            vk_postprocess.bloom_active = false;
            vk_postprocess.bloom_passes_active = false;
            vk_postprocess.show_bloom_active = false;
            vk_postprocess.dof_active = false;
            vk_postprocess.push.lut_params[0] = 0.0f;
            vk_postprocess.push.bloom_final[0] = 0.0f;
            vk_postprocess.push.bloom_final[1] = 1.0f;
            vk_postprocess.push.bloom_final[2] = 1.0f;
            vk_postprocess.push.bloom_final[3] = 0.0f;
            return;
        }
    }

    if (vk_postprocess.bloom_passes_active) {
        VkImageView emission_view = vk_postprocess.bloom_authored_emission
            ? VK_PostProcess_CurrentBloomEmissionView() : VK_NULL_HANDLE;
        frame->bloom_scene_descriptor_set = emission_view
            ? VK_UI_CreateExternalImagePairDescriptor(
                  scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  emission_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            : VK_UI_CreateExternalImageDescriptor(
                  scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        bool bloom_descriptors_ok = frame->bloom_scene_descriptor_set != VK_NULL_HANDLE &&
                                    frame->bloom_chain.mip_levels > 0;
        for (uint32_t level = 0;
             bloom_descriptors_ok && level < frame->bloom_chain.mip_levels;
             ++level) {
            frame->bloom_level_descriptor_sets[level] =
                VK_UI_CreateExternalImageDescriptor(
                    frame->bloom_chain.level_views[level],
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (!frame->bloom_level_descriptor_sets[level]) {
                bloom_descriptors_ok = false;
            }
        }
        if (bloom_descriptors_ok && frame->bloom_scratch.view) {
            frame->bloom_scratch_descriptor_set =
                VK_UI_CreateExternalImageDescriptor(
                    frame->bloom_scratch.view,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (!frame->bloom_scratch_descriptor_set) {
                bloom_descriptors_ok = false;
            }
        }
        if (!bloom_descriptors_ok) {
            Com_WPrintf("Vulkan bloom descriptors could not be allocated\n");
            VK_PostProcess_DestroyExternalDescriptors(frame);
            vk_postprocess.bloom_active = false;
            vk_postprocess.bloom_passes_active = false;
            vk_postprocess.show_bloom_active = false;
            vk_postprocess.lut_active = false;
            vk_postprocess.dof_active = false;
            vk_postprocess.push.lut_params[0] = 0.0f;
            vk_postprocess.push.bloom_final[0] = 0.0f;
            vk_postprocess.push.bloom_final[1] = 1.0f;
            vk_postprocess.push.bloom_final[2] = 1.0f;
            vk_postprocess.push.bloom_final[3] = 0.0f;
        }
    }

    if (vk_postprocess.hdr_auto_active) {
        if (!vk_postprocess.auto_exposure_luma.view ||
            !vk_postprocess.auto_exposure[0].view ||
            !vk_postprocess.auto_exposure[1].view) {
            Com_WPrintf("Vulkan HDR auto exposure resources are unavailable\n");
            vk_postprocess.hdr_auto_active = false;
        } else {
            frame->auto_exposure_scene_descriptor_set =
                VK_UI_CreateExternalImageTripleDescriptor(
                    scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    vk_postprocess.auto_exposure[0].view,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    scene_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            for (uint32_t i = 0; i < 2; ++i) {
                frame->auto_exposure_descriptor_sets[i] =
                    VK_UI_CreateExternalImageTripleDescriptor(
                        vk_postprocess.auto_exposure_luma.view,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        vk_postprocess.auto_exposure[i].view,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        vk_postprocess.auto_exposure_luma.view,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            if (frame->auto_exposure_kernel_descriptor_sets[0] &&
                frame->auto_exposure_kernel_descriptor_sets[1] &&
                vk_postprocess.auto_exposure_sampler) {
                VkDescriptorImageInfo ae_infos[2] = {
                    {
                        .sampler = vk_postprocess.auto_exposure_sampler,
                        .imageView = vk_postprocess.auto_exposure[0].view,
                        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    },
                    {
                        .sampler = vk_postprocess.auto_exposure_sampler,
                        .imageView = vk_postprocess.auto_exposure[1].view,
                        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    },
                };
                VkWriteDescriptorSet ae_writes[2] = {
                    {
                        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                        .dstSet = frame->auto_exposure_kernel_descriptor_sets[0],
                        .dstBinding = 1,
                        .descriptorCount = 1,
                        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        .pImageInfo = &ae_infos[0],
                    },
                    {
                        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                        .dstSet = frame->auto_exposure_kernel_descriptor_sets[1],
                        .dstBinding = 1,
                        .descriptorCount = 1,
                        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        .pImageInfo = &ae_infos[1],
                    },
                };
                vkUpdateDescriptorSets(vk_postprocess.ctx->device,
                                       q_countof(ae_writes), ae_writes, 0, NULL);
            }
            if (!frame->auto_exposure_scene_descriptor_set ||
                !frame->auto_exposure_descriptor_sets[0] ||
                !frame->auto_exposure_descriptor_sets[1]) {
                Com_WPrintf("Vulkan HDR auto exposure descriptor could not be allocated\n");
                VK_UI_DestroyExternalImageDescriptor(&frame->auto_exposure_scene_descriptor_set);
                VK_UI_DestroyExternalImageDescriptor(&frame->auto_exposure_descriptor_sets[0]);
                VK_UI_DestroyExternalImageDescriptor(&frame->auto_exposure_descriptor_sets[1]);
                vk_postprocess.hdr_auto_active = false;
            }
        }
    }

    frame->descriptor_lut_active = vk_postprocess.lut_active;
    frame->descriptor_retro_palette_lut_active =
        vk_postprocess.retro_palette_lut_active;
    frame->descriptor_bloom_active = vk_postprocess.bloom_active;
    frame->descriptor_bloom_passes_active = vk_postprocess.bloom_passes_active;
    frame->descriptor_show_bloom_active = vk_postprocess.show_bloom_active;
    frame->descriptor_bloom_emission_active =
        vk_postprocess.bloom_authored_emission;
    frame->descriptor_dof_active = vk_postprocess.dof_active;
    frame->descriptor_ssao_active = vk_postprocess.ssao_active;
    frame->descriptor_contact_active = vk_postprocess.contact_active;
    frame->descriptor_ssr_active = vk_postprocess.ssr_active;
    frame->descriptor_taa_active = vk_postprocess.taa_active;
    frame->descriptor_motion_blur_active =
        vk_postprocess.motion_blur_depth_active;
    frame->descriptor_temporal_hist_valid = vk_postprocess.temporal_hist_valid;
    frame->descriptor_temporal_hist_gen = vk_postprocess.temporal_hist_gen;
    frame->descriptor_vol_active = vk_postprocess.vol_active;
    frame->descriptor_vol_gen = VK_Volumetrics_GetResourceGeneration();
    frame->descriptor_r18_lut_gen =
        vk_postprocess.r18_lut_active ? vk_postprocess.r18_lut_gen : 0u;
    frame->descriptor_hdr_auto_active = vk_postprocess.hdr_auto_active;
    frame->descriptor_nearest_upscale = nearest_upscale;
    frame->descriptor_generation = vk_postprocess.descriptor_generation;
}

static void VK_PostProcess_DestroyBloomImage(vk_postprocess_bloom_image_t *image)
{
    if (!image || !vk_postprocess.ctx || !vk_postprocess.ctx->device) {
        return;
    }

    VkDevice device = vk_postprocess.ctx->device;
    if (image->framebuffer) {
        vkDestroyFramebuffer(device, image->framebuffer, NULL);
        image->framebuffer = VK_NULL_HANDLE;
    }
    if (image->view) {
        vkDestroyImageView(device, image->view, NULL);
        image->view = VK_NULL_HANDLE;
    }
    if (image->render_view) {
        vkDestroyImageView(device, image->render_view, NULL);
        image->render_view = VK_NULL_HANDLE;
    }
    if (image->image) {
        VkImage img = image->image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_postprocess.ctx, img);
        image->image = VK_NULL_HANDLE;
    }
    image->memory = VK_NULL_HANDLE;
    image->mip_levels = 0;
    image->initialized = false;
    image->mip_chain_initialized = false;
}

static void VK_PostProcess_DestroyBloomChain(vk_postprocess_bloom_chain_t *chain)
{
    if (!chain || !vk_postprocess.ctx || !vk_postprocess.ctx->device) {
        return;
    }

    VkDevice device = vk_postprocess.ctx->device;
    for (uint32_t i = 0; i < R_BLOOM_MAX_LEVELS; ++i) {
        if (chain->level_framebuffers[i]) {
            vkDestroyFramebuffer(device, chain->level_framebuffers[i], NULL);
            chain->level_framebuffers[i] = VK_NULL_HANDLE;
        }
        if (chain->level_views[i]) {
            vkDestroyImageView(device, chain->level_views[i], NULL);
            chain->level_views[i] = VK_NULL_HANDLE;
        }
        chain->level_initialized[i] = false;
    }
    if (chain->image) {
        VkImage img = chain->image;
        vkDestroyImage(device, img, NULL);
        VK_Alloc_FreeImage(vk_postprocess.ctx, img);
        chain->image = VK_NULL_HANDLE;
    }
    chain->memory = VK_NULL_HANDLE;
    chain->mip_levels = 0;
}

static void VK_PostProcess_DestroyBloomImages(void)
{
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        VK_PostProcess_DestroyBloomChain(&frame->bloom_chain);
        VK_PostProcess_DestroyBloomImage(&frame->bloom_scratch);
    }
    memset(&vk_postprocess.bloom_chain, 0, sizeof(vk_postprocess.bloom_chain));
    vk_postprocess.bloom_active_levels = 0;
    vk_postprocess.bloom_scratch_allocated = false;
    vk_postprocess.bloom_supported = false;
}

static void VK_PostProcess_DestroyAutoExposureImages(void)
{
    VK_PostProcess_DestroyBloomImage(&vk_postprocess.auto_exposure_luma);
    VK_PostProcess_DestroyBloomImage(&vk_postprocess.auto_exposure[0]);
    VK_PostProcess_DestroyBloomImage(&vk_postprocess.auto_exposure[1]);
    vk_postprocess.auto_exposure_index = 0;
    vk_postprocess.auto_exposure_valid = false;
    vk_postprocess.auto_exposure_images_initialized = false;
}

static void VK_PostProcess_DestroyDofImages(void)
{
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        VK_PostProcess_DestroyBloomImage(&frame->dof_coc);
        VK_PostProcess_DestroyBloomImage(&frame->dof_ping);
        VK_PostProcess_DestroyBloomImage(&frame->dof_pong);
        VK_PostProcess_DestroyBloomImage(&frame->dof_scene);
    }
    vk_postprocess.dof_width = 0;
    vk_postprocess.dof_height = 0;
    vk_postprocess.dof_scene_width = 0;
    vk_postprocess.dof_scene_height = 0;
    vk_postprocess.dof_supported = false;
}

static bool VK_PostProcess_CreateTargetImage(uint32_t width, uint32_t height,
                                             uint32_t mip_levels,
                                             VkFormat format,
                                             VkRenderPass render_pass,
                                             vk_postprocess_bloom_image_t *image)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !image || !render_pass ||
        format == VK_FORMAT_UNDEFINED || !width || !height || !mip_levels) {
        return false;
    }

    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = { width, height, 1 },
        .mipLevels = mip_levels,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_PostProcess_Check(vkCreateImage(ctx->device, &image_info, NULL,
                                            &image->image),
                              "vkCreateImage(postprocess)")) {
        return false;
    }

    if (!VK_Alloc_BindImageTracked(ctx, image->image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &image->memory, "postprocess target")) {
        VK_PostProcess_DestroyBloomImage(image);
        return false;
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .levelCount = mip_levels,
            .layerCount = 1,
        },
    };
    if (!VK_PostProcess_Check(vkCreateImageView(ctx->device, &view_info, NULL,
                                                &image->view),
                              "vkCreateImageView(postprocess)")) {
        VK_PostProcess_DestroyBloomImage(image);
        return false;
    }

    view_info.subresourceRange.levelCount = 1;
    if (!VK_PostProcess_Check(vkCreateImageView(ctx->device, &view_info, NULL,
                                                &image->render_view),
                              "vkCreateImageView(postprocess render)")) {
        VK_PostProcess_DestroyBloomImage(image);
        return false;
    }

    VkFramebufferCreateInfo framebuffer_info = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = render_pass,
        .attachmentCount = 1,
        .pAttachments = &image->render_view,
        .width = width,
        .height = height,
        .layers = 1,
    };
    if (!VK_PostProcess_Check(vkCreateFramebuffer(ctx->device,
                                                   &framebuffer_info, NULL,
                                                   &image->framebuffer),
                              "vkCreateFramebuffer(postprocess)")) {
        VK_PostProcess_DestroyBloomImage(image);
        return false;
    }
    image->mip_levels = mip_levels;
    return true;
}

static bool VK_PostProcess_CreateBloomChain(const r_bloom_mip_chain_t *layout,
                                            vk_postprocess_bloom_chain_t *chain)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !layout || !chain ||
        !vk_postprocess.bloom_render_pass ||
        vk_postprocess.bloom_format == VK_FORMAT_UNDEFINED ||
        !layout->level_count || !layout->width[0] || !layout->height[0]) {
        return false;
    }

    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = vk_postprocess.bloom_format,
        .extent = { layout->width[0], layout->height[0], 1 },
        .mipLevels = layout->level_count,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_PostProcess_Check(vkCreateImage(ctx->device, &image_info, NULL,
                                            &chain->image),
                              "vkCreateImage(bloom chain)")) {
        return false;
    }
    if (!VK_Alloc_BindImageTracked(ctx, chain->image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &chain->memory, "bloom mip chain")) {
        VK_PostProcess_DestroyBloomChain(chain);
        return false;
    }

    for (uint32_t level = 0; level < layout->level_count; ++level) {
        VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = chain->image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = vk_postprocess.bloom_format,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = level,
                .levelCount = 1,
                .layerCount = 1,
            },
        };
        if (!VK_PostProcess_Check(vkCreateImageView(ctx->device, &view_info, NULL,
                                                    &chain->level_views[level]),
                                  "vkCreateImageView(bloom level)")) {
            VK_PostProcess_DestroyBloomChain(chain);
            return false;
        }

        VkFramebufferCreateInfo fb_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = vk_postprocess.bloom_render_pass,
            .attachmentCount = 1,
            .pAttachments = &chain->level_views[level],
            .width = layout->width[level],
            .height = layout->height[level],
            .layers = 1,
        };
        if (!VK_PostProcess_Check(vkCreateFramebuffer(ctx->device, &fb_info, NULL,
                                                      &chain->level_framebuffers[level]),
                                  "vkCreateFramebuffer(bloom level)")) {
            VK_PostProcess_DestroyBloomChain(chain);
            return false;
        }
        chain->level_initialized[level] = false;
    }

    chain->mip_levels = layout->level_count;
    return true;
}

static bool VK_PostProcess_CreateBloomImages(const r_bloom_mip_chain_t *layout,
                                             bool alloc_scratch)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !ctx->frame_count || !layout ||
        !layout->level_count || !layout->width[0] || !layout->height[0] ||
        !vk_postprocess.bloom_render_pass ||
        vk_postprocess.bloom_format == VK_FORMAT_UNDEFINED) {
        return false;
    }

    VK_PostProcess_DestroyBloomImages();
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        if (!VK_PostProcess_CreateBloomChain(layout, &frame->bloom_chain)) {
            VK_PostProcess_DestroyBloomImages();
            return false;
        }
        if (alloc_scratch &&
            !VK_PostProcess_CreateTargetImage(
                layout->width[0], layout->height[0], 1,
                vk_postprocess.bloom_format,
                vk_postprocess.bloom_render_pass,
                &frame->bloom_scratch)) {
            VK_PostProcess_DestroyBloomImages();
            return false;
        }
    }

    vk_postprocess.bloom_chain = *layout;
    vk_postprocess.bloom_scratch_allocated = alloc_scratch;
    vk_postprocess.bloom_supported = true;
    return true;
}

static bool VK_PostProcess_EnsureBloomScratch(void)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (vk_postprocess.bloom_scratch_allocated) {
        return true;
    }
    if (!ctx || !ctx->device || !ctx->frame_count ||
        !vk_postprocess.bloom_supported ||
        !vk_postprocess.bloom_chain.width[0] ||
        !vk_postprocess.bloom_chain.height[0] ||
        !vk_postprocess.bloom_render_pass ||
        vk_postprocess.bloom_format == VK_FORMAT_UNDEFINED) {
        return false;
    }

    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        if (!VK_PostProcess_CreateTargetImage(
                vk_postprocess.bloom_chain.width[0],
                vk_postprocess.bloom_chain.height[0], 1,
                vk_postprocess.bloom_format,
                vk_postprocess.bloom_render_pass,
                &frame->bloom_scratch)) {
            for (uint32_t j = 0; j < ctx->frame_count; ++j) {
                VK_PostProcess_DestroyBloomImage(
                    &vk_postprocess.frame_resources[j].bloom_scratch);
            }
            return false;
        }
    }
    vk_postprocess.bloom_scratch_allocated = true;
    return true;
}

static void VK_PostProcess_DestroyTemporalHistImage(void)
{
    VK_PostProcess_DestroyBloomImage(&vk_postprocess.temporal_hist);
    vk_postprocess.temporal_hist_width = 0;
    vk_postprocess.temporal_hist_height = 0;
    vk_postprocess.temporal_hist_format = VK_FORMAT_UNDEFINED;
    vk_postprocess.temporal_hist_valid = false;
    vk_postprocess.temporal_hist_gen++;
    if (!vk_postprocess.temporal_hist_gen) {
        vk_postprocess.temporal_hist_gen = 1;
    }
}

static bool VK_PostProcess_CreateTemporalHistImage(uint32_t width, uint32_t height, VkFormat fmt)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !width || !height || fmt == VK_FORMAT_UNDEFINED) {
        return false;
    }
    VK_PostProcess_DestroyTemporalHistImage();
    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = fmt,
        .extent = { width, height, 1u },
        .mipLevels = 1u,
        .arrayLayers = 1u,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_PostProcess_Check(vkCreateImage(ctx->device, &img_info, NULL,
                                            &vk_postprocess.temporal_hist.image),
                              "vkCreateImage(temporal history)")) {
        return false;
    }
    if (!VK_Alloc_BindImageTracked(ctx, vk_postprocess.temporal_hist.image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &vk_postprocess.temporal_hist.memory,
                                   "temporal_history")) {
        VK_PostProcess_DestroyTemporalHistImage();
        return false;
    }
    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = vk_postprocess.temporal_hist.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = fmt,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (!VK_PostProcess_Check(vkCreateImageView(ctx->device, &view_info, NULL,
                                                &vk_postprocess.temporal_hist.view),
                              "vkCreateImageView(temporal history)")) {
        VK_PostProcess_DestroyTemporalHistImage();
        return false;
    }
    vk_postprocess.temporal_hist.initialized = false;
    vk_postprocess.temporal_hist_width = width;
    vk_postprocess.temporal_hist_height = height;
    vk_postprocess.temporal_hist_format = fmt;
    vk_postprocess.temporal_hist_valid = false;
    vk_postprocess.temporal_hist_gen++;
    if (!vk_postprocess.temporal_hist_gen) {
        vk_postprocess.temporal_hist_gen = 1;
    }
    return true;
}

static bool VK_PostProcess_CreateAutoExposureImages(void)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !ctx->scene_is_float ||
        !vk_postprocess.working_render_pass) {
        return false;
    }
    const VkFormat working_format = VK_PostProcess_WorkingFormat();
    VK_PostProcess_DestroyAutoExposureImages();
    // 16x16 linear log-luminance reduction buffer + shared 1x1 ping-pong
    // exposure history across frames-in-flight so consecutive frames build a
    // single coherent temporal exposure curve without full-res mipmaps.
    if (!VK_PostProcess_CreateTargetImage(
            16, 16, 1, working_format,
            vk_postprocess.working_render_pass,
            &vk_postprocess.auto_exposure_luma) ||
        !VK_PostProcess_CreateTargetImage(
            1, 1, 1, working_format,
            vk_postprocess.working_render_pass,
            &vk_postprocess.auto_exposure[0]) ||
        !VK_PostProcess_CreateTargetImage(
            1, 1, 1, working_format,
            vk_postprocess.working_render_pass,
            &vk_postprocess.auto_exposure[1])) {
        VK_PostProcess_DestroyAutoExposureImages();
        return false;
    }
    return true;
}

static bool VK_PostProcess_FormatSupportsRenderAndSample(
    VkPhysicalDevice physical_device, VkFormat format)
{
    if (format == VK_FORMAT_UNDEFINED) {
        return false;
    }
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(physical_device, format, &props);
    const VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static bool VK_PostProcess_FormatSupportsBloom(
    VkPhysicalDevice physical_device, VkFormat format)
{
    if (format == VK_FORMAT_UNDEFINED) {
        return false;
    }
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(physical_device, format, &props);
    const VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (props.optimalTilingFeatures & required) == required;
}

static VkFormat VK_PostProcess_SelectBloomFormat(vk_context_t *ctx)
{
    if (!ctx || !ctx->physical_device) {
        return VK_FORMAT_UNDEFINED;
    }
    // Prefer 32-bpp packed HDR float (R11G11B10F) to eliminate LDR banding and
    // preserve HDR headroom at half the bandwidth of RGBA16F.
    if (VK_PostProcess_FormatSupportsBloom(
            ctx->physical_device, VK_FORMAT_B10G11R11_UFLOAT_PACK32)) {
        return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    }
    if (VK_PostProcess_FormatSupportsBloom(
            ctx->physical_device, VK_FORMAT_R16G16B16A16_SFLOAT)) {
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    const VkFormat fallback = VK_PostProcess_WorkingFormat();
    if (VK_PostProcess_FormatSupportsBloom(ctx->physical_device, fallback)) {
        return fallback;
    }
    return VK_FORMAT_UNDEFINED;
}

static VkFormat VK_PostProcess_SelectDofCocFormat(vk_context_t *ctx)
{
    if (VK_PostProcess_FormatSupportsRenderAndSample(
            ctx->physical_device, VK_FORMAT_R16_SFLOAT)) {
        return VK_FORMAT_R16_SFLOAT;
    }
    if (VK_PostProcess_FormatSupportsRenderAndSample(
            ctx->physical_device, VK_FORMAT_R16G16B16A16_SFLOAT)) {
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    return VK_PostProcess_WorkingFormat();
}

static VkFormat VK_PostProcess_SelectDofHalfFormat(vk_context_t *ctx)
{
    if (VK_PostProcess_FormatSupportsRenderAndSample(
            ctx->physical_device, VK_FORMAT_R16G16B16A16_SFLOAT)) {
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    return VK_PostProcess_WorkingFormat();
}

static bool VK_PostProcess_CreateDofImages(uint32_t width, uint32_t height)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !width || !height ||
        !ctx->scene_extent.width || !ctx->scene_extent.height ||
        !vk_postprocess.dof_coc_render_pass ||
        !vk_postprocess.dof_half_render_pass ||
        !vk_postprocess.working_render_pass) {
        return false;
    }

    const VkFormat working_format = VK_PostProcess_WorkingFormat();
    if (!VK_PostProcess_FormatSupportsRenderAndSample(ctx->physical_device,
                                                      working_format) ||
        !VK_PostProcess_FormatSupportsRenderAndSample(
            ctx->physical_device, vk_postprocess.dof_coc_format) ||
        !VK_PostProcess_FormatSupportsRenderAndSample(
            ctx->physical_device, vk_postprocess.dof_half_format)) {
        Com_WPrintf("Vulkan depth-aware DOF: required formats lack sampled colour attachment support\n");
        return false;
    }

    VK_PostProcess_DestroyDofImages();
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        if (!VK_PostProcess_CreateTargetImage(
                ctx->scene_extent.width, ctx->scene_extent.height, 1,
                vk_postprocess.dof_coc_format,
                vk_postprocess.dof_coc_render_pass, &frame->dof_coc) ||
            !VK_PostProcess_CreateTargetImage(
                width, height, 1,
                vk_postprocess.dof_half_format,
                vk_postprocess.dof_half_render_pass, &frame->dof_ping) ||
            !VK_PostProcess_CreateTargetImage(
                width, height, 1,
                vk_postprocess.dof_half_format,
                vk_postprocess.dof_half_render_pass, &frame->dof_pong) ||
            !VK_PostProcess_CreateTargetImage(
                ctx->scene_extent.width, ctx->scene_extent.height, 1,
                working_format,
                vk_postprocess.working_render_pass, &frame->dof_scene)) {
            VK_PostProcess_DestroyDofImages();
            return false;
        }
    }

    vk_postprocess.dof_width = width;
    vk_postprocess.dof_height = height;
    vk_postprocess.dof_scene_width = ctx->scene_extent.width;
    vk_postprocess.dof_scene_height = ctx->scene_extent.height;
    vk_postprocess.dof_supported = true;
    return true;
}

static void VK_PostProcess_DestroyMenuBlurDescriptors(void)
{
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        VK_UI_DestroyExternalImageDescriptor(&frame->menu_blur_src_descriptor_set);
        VK_UI_DestroyExternalImageDescriptor(&frame->menu_blur_half_descriptor_set);
        VK_UI_DestroyExternalImageDescriptor(&frame->menu_blur_ping_descriptor_set);
        VK_UI_DestroyExternalImageDescriptor(&frame->menu_blur_pong_descriptor_set);
    }
}

static void VK_PostProcess_DestroyMenuBlurImages(void)
{
    VK_PostProcess_DestroyMenuBlurDescriptors();
    for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        VK_PostProcess_DestroyBloomImage(&frame->menu_blur_src);
        VK_PostProcess_DestroyBloomImage(&frame->menu_blur_half);
        VK_PostProcess_DestroyBloomImage(&frame->menu_blur_ping);
        VK_PostProcess_DestroyBloomImage(&frame->menu_blur_pong);
        frame->menu_blur_src_initialized = false;
    }
    vk_postprocess.menu_blur_src_w = 0;
    vk_postprocess.menu_blur_src_h = 0;
    vk_postprocess.menu_blur_half_w = 0;
    vk_postprocess.menu_blur_half_h = 0;
    vk_postprocess.menu_blur_level_w = 0;
    vk_postprocess.menu_blur_level_h = 0;
}

static bool VK_PostProcess_CreateMenuBlurImages(uint32_t src_w, uint32_t src_h,
                                              uint32_t half_w, uint32_t half_h,
                                              uint32_t level_w, uint32_t level_h)
{
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!ctx || !ctx->device || !ctx->frame_count ||
        !vk_postprocess.menu_blur_render_pass ||
        ctx->swapchain.format == VK_FORMAT_UNDEFINED ||
        !src_w || !src_h || !half_w || !half_h || !level_w || !level_h) {
        return false;
    }

    const VkFormat fmt = ctx->swapchain.format;
    if (!VK_PostProcess_FormatSupportsRenderAndSample(ctx->physical_device, fmt)) {
        return false;
    }

    VK_PostProcess_DestroyMenuBlurImages();
    for (uint32_t i = 0; i < ctx->frame_count; ++i) {
        vk_postprocess_frame_resources_t *frame =
            &vk_postprocess.frame_resources[i];
        if (!VK_PostProcess_CreateTargetImage(
                src_w, src_h, 1, fmt, vk_postprocess.menu_blur_render_pass,
                &frame->menu_blur_src) ||
            !VK_PostProcess_CreateTargetImage(
                half_w, half_h, 1, fmt, vk_postprocess.menu_blur_render_pass,
                &frame->menu_blur_half) ||
            !VK_PostProcess_CreateTargetImage(
                level_w, level_h, 1, fmt, vk_postprocess.menu_blur_render_pass,
                &frame->menu_blur_ping) ||
            !VK_PostProcess_CreateTargetImage(
                level_w, level_h, 1, fmt, vk_postprocess.menu_blur_render_pass,
                &frame->menu_blur_pong)) {
            VK_PostProcess_DestroyMenuBlurImages();
            return false;
        }
        frame->menu_blur_src_initialized = false;
    }

    vk_postprocess.menu_blur_src_w = src_w;
    vk_postprocess.menu_blur_src_h = src_h;
    vk_postprocess.menu_blur_half_w = half_w;
    vk_postprocess.menu_blur_half_h = half_h;
    vk_postprocess.menu_blur_level_w = level_w;
    vk_postprocess.menu_blur_level_h = level_h;
    return true;
}

static bool VK_PostProcess_CreateColorRenderPass(vk_context_t *ctx,
                                                 VkFormat format,
                                                 VkAttachmentLoadOp load_op,
                                                 VkRenderPass *out_render_pass,
                                                 const char *label)
{
    if (!ctx || !out_render_pass || format == VK_FORMAT_UNDEFINED) {
        return false;
    }
    VkAttachmentDescription color_attachment = {
        .format = format,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = load_op,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkAttachmentReference color_reference = {
        .attachment = 0,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_reference,
    };
    VkSubpassDependency dependencies[2] = {
        {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        },
        {
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        },
    };
    VkRenderPassCreateInfo render_pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &color_attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = q_countof(dependencies),
        .pDependencies = dependencies,
    };
    return VK_PostProcess_Check(vkCreateRenderPass(ctx->device,
                                                    &render_pass_info, NULL,
                                                    out_render_pass),
                                label);
}

bool VK_PostProcess_Init(vk_context_t *ctx)
{
    memset(&vk_postprocess, 0, sizeof(vk_postprocess));
    if (!ctx) {
        Com_SetLastError("Vulkan post-process: context is missing");
        return false;
    }

    vk_postprocess.ctx = ctx;
    vk_postprocess.waterwarp = Cvar_Get("vk_waterwarp", "1", 0);
    vk_postprocess.color_correction = Cvar_Get("vk_color_correction", "1", CVAR_ARCHIVE);
    vk_postprocess.color_brightness = Cvar_Get("vk_color_brightness", "0.0", CVAR_ARCHIVE);
    vk_postprocess.color_contrast = Cvar_Get("vk_color_contrast", "1.0", CVAR_ARCHIVE);
    vk_postprocess.color_saturation = Cvar_Get("vk_color_saturation", "1.0", CVAR_ARCHIVE);
    vk_postprocess.color_tint = Cvar_Get("vk_color_tint", "white", CVAR_ARCHIVE);
    vk_postprocess.color_tint->changed = VK_PostProcess_ColorTintChanged;
    vk_postprocess.color_tint->generator = Com_Color_g;
    VK_PostProcess_ColorTintChanged(vk_postprocess.color_tint);
    vk_postprocess.color_split_shadows =
        Cvar_Get("vk_color_split_shadows", "white", CVAR_ARCHIVE);
    vk_postprocess.color_split_shadows->changed =
        VK_PostProcess_ColorSplitShadowsChanged;
    vk_postprocess.color_split_shadows->generator = Com_Color_g;
    VK_PostProcess_ColorSplitShadowsChanged(
        vk_postprocess.color_split_shadows);
    vk_postprocess.color_split_highlights =
        Cvar_Get("vk_color_split_highlights", "white", CVAR_ARCHIVE);
    vk_postprocess.color_split_highlights->changed =
        VK_PostProcess_ColorSplitHighlightsChanged;
    vk_postprocess.color_split_highlights->generator = Com_Color_g;
    VK_PostProcess_ColorSplitHighlightsChanged(
        vk_postprocess.color_split_highlights);
    vk_postprocess.color_split_strength =
        Cvar_Get("vk_color_split_strength", "0.0", CVAR_ARCHIVE);
    vk_postprocess.color_split_balance =
        Cvar_Get("vk_color_split_balance", "0.0", CVAR_ARCHIVE);
    vk_postprocess.color_lut = Cvar_Get("vk_color_lut", "", CVAR_ARCHIVE);
    vk_postprocess.color_lut->changed = VK_PostProcess_ColorLutChanged;
    vk_postprocess.color_lut_intensity =
        Cvar_Get("vk_color_lut_intensity", "1.0", CVAR_ARCHIVE);
    VK_PostProcess_ColorLutChanged(vk_postprocess.color_lut);
    // Float scene attachments are swapchain-sized resources. Restart the
    // renderer when this toggle changes so disabled HDR carries no VRAM cost.
    vk_postprocess.hdr = Cvar_Get("vk_hdr", "0",
                                  CVAR_ARCHIVE | CVAR_REFRESH);
    vk_postprocess.hdr_tonemap =
        Cvar_Get("vk_hdr_tonemap", "0", CVAR_ARCHIVE);
    vk_postprocess.hdr_exposure =
        Cvar_Get("vk_hdr_exposure", "1.0", CVAR_ARCHIVE);
    vk_postprocess.hdr_white =
        Cvar_Get("vk_hdr_white", "4.0", CVAR_ARCHIVE);
    vk_postprocess.hdr_gamma =
        Cvar_Get("vk_hdr_gamma", "2.2", CVAR_ARCHIVE);
    // The 16x16 log-luminance reduction and temporal exposure images are
    // allocated only when this is enabled, so changing it deliberately takes
    // the normal renderer restart.
    vk_postprocess.hdr_auto =
        Cvar_Get("vk_hdr_auto_exposure", "0", CVAR_ARCHIVE | CVAR_REFRESH);
    vk_postprocess.hdr_auto_min =
        Cvar_Get("vk_hdr_auto_min_luma", "0.05", CVAR_ARCHIVE);
    vk_postprocess.hdr_auto_max =
        Cvar_Get("vk_hdr_auto_max_luma", "4.0", CVAR_ARCHIVE);
    vk_postprocess.hdr_auto_speed =
        Cvar_Get("vk_hdr_auto_speed", "2.0", CVAR_ARCHIVE);
    vk_postprocess.bloom = Cvar_Get("vk_bloom", "1", CVAR_ARCHIVE);
    vk_postprocess.bloom_iterations =
        Cvar_Get("vk_bloom_iterations", "1", CVAR_ARCHIVE);
    vk_postprocess.bloom_levels =
        Cvar_Get("vk_bloom_levels", "5", CVAR_ARCHIVE);
    vk_postprocess.bloom_downscale =
        Cvar_Get("vk_bloom_downscale", "2", CVAR_ARCHIVE);
    vk_postprocess.bloom_firefly =
        Cvar_Get("vk_bloom_firefly", "10.0", CVAR_ARCHIVE);
    vk_postprocess.bloom_sigma =
        Cvar_Get("vk_bloom_sigma", "8.0", CVAR_ARCHIVE);
    vk_postprocess.bloom_threshold =
        Cvar_Get("vk_bloom_threshold", "1.0", CVAR_ARCHIVE);
    vk_postprocess.bloom_knee =
        Cvar_Get("vk_bloom_knee", "0.5", CVAR_ARCHIVE);
    vk_postprocess.bloom_intensity =
        Cvar_Get("vk_bloom_intensity", "1.0", CVAR_ARCHIVE);
    vk_postprocess.bloom_saturation =
        Cvar_Get("vk_bloom_saturation", "1.0", CVAR_ARCHIVE);
    vk_postprocess.bloom_scene_saturation =
        Cvar_Get("vk_bloom_scene_saturation", "1.0", CVAR_ARCHIVE);
    vk_postprocess.show_bloom =
        Cvar_Get("vk_showbloom", "0", CVAR_CHEAT);
    vk_postprocess.dof = Cvar_Get("r_dof", "1", CVAR_ARCHIVE);
    vk_postprocess.dof_blur_range = Cvar_Get("r_dofBlurRange", "0.0", 0);
    vk_postprocess.dof_blur_range_legacy =
        Cvar_Get("r_dof_blur_range", vk_postprocess.dof_blur_range->string,
                 CVAR_NOARCHIVE);
    vk_postprocess.dof_focus_distance =
        Cvar_Get("r_dofFocusDistance", "0.0", 0);
    vk_postprocess.dof_focus_distance_legacy =
        Cvar_Get("r_dof_focus_distance",
                 vk_postprocess.dof_focus_distance->string, CVAR_NOARCHIVE);
    vk_postprocess.dof_focus_range = Cvar_Get("r_dofFocusRange", "0.0", 0);
    vk_postprocess.dof_focus_range_legacy =
        Cvar_Get("r_dof_focus_range",
                 vk_postprocess.dof_focus_range->string, CVAR_NOARCHIVE);
    R_CvarSync_Register(vk_postprocess.dof_blur_range,
                        vk_postprocess.dof_blur_range_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.dof_focus_distance,
                        vk_postprocess.dof_focus_distance_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.dof_focus_range,
                        vk_postprocess.dof_focus_range_legacy, NULL);
    vk_postprocess.ssao = Cvar_Get("r_ssao", "0", CVAR_ARCHIVE);
    vk_postprocess.ssao_strength = Cvar_Get("r_ssao_strength", "0.75", CVAR_ARCHIVE);
    vk_postprocess.ssao_radius = Cvar_Get("r_ssao_radius", "24.0", CVAR_ARCHIVE);
    vk_postprocess.crt = Cvar_Get("r_crt", "0", CVAR_ARCHIVE);
    vk_postprocess.crt_legacy =
        Cvar_Get("r_crtmode", vk_postprocess.crt->string, CVAR_NOARCHIVE);
    vk_postprocess.crt_amount = Cvar_Get("r_crt_amount", "1.0", CVAR_ARCHIVE);
    vk_postprocess.crt_amount_legacy =
        Cvar_Get("r_crtAmount", vk_postprocess.crt_amount->string,
                 CVAR_NOARCHIVE);
    vk_postprocess.crt_scanline_strength =
        Cvar_Get("r_crt_scanline_strength", "0.55", CVAR_ARCHIVE);
    vk_postprocess.crt_scanline_strength_legacy =
        Cvar_Get("r_crtScanlineStrength",
                 vk_postprocess.crt_scanline_strength->string, CVAR_NOARCHIVE);
    vk_postprocess.crt_mask_strength =
        Cvar_Get("r_crt_mask_strength", "0.35", CVAR_ARCHIVE);
    vk_postprocess.crt_mask_strength_legacy =
        Cvar_Get("r_crtMaskStrength", vk_postprocess.crt_mask_strength->string,
                 CVAR_NOARCHIVE);
    vk_postprocess.crt_curvature =
        Cvar_Get("r_crt_curvature", "0.01", CVAR_ARCHIVE);
    vk_postprocess.crt_curvature_legacy =
        Cvar_Get("r_crtCurvature", vk_postprocess.crt_curvature->string,
                 CVAR_NOARCHIVE);
    vk_postprocess.crt_chromatic =
        Cvar_Get("r_crt_chromatic", "1.35", CVAR_ARCHIVE);
    vk_postprocess.crt_chromatic_legacy =
        Cvar_Get("r_crtChromatic", vk_postprocess.crt_chromatic->string,
                 CVAR_NOARCHIVE);
    R_CvarSync_Register(vk_postprocess.crt, vk_postprocess.crt_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.crt_amount,
                        vk_postprocess.crt_amount_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.crt_scanline_strength,
                        vk_postprocess.crt_scanline_strength_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.crt_mask_strength,
                        vk_postprocess.crt_mask_strength_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.crt_curvature,
                        vk_postprocess.crt_curvature_legacy, NULL);
    R_CvarSync_Register(vk_postprocess.crt_chromatic,
                        vk_postprocess.crt_chromatic_legacy, NULL);
    vk_postprocess.signal_ntsc = Cvar_Get("r_signal_ntsc", "0", CVAR_ARCHIVE);
    vk_postprocess.signal_ntsc_strength =
        Cvar_Get("r_signal_ntsc_strength", "0.75", CVAR_ARCHIVE);
    vk_postprocess.display_lcd = Cvar_Get("r_display_lcd", "0", CVAR_ARCHIVE);
    vk_postprocess.display_lcd_grid =
        Cvar_Get("r_display_lcd_grid", "0.45", CVAR_ARCHIVE);
    vk_postprocess.display_lcd_ghosting =
        Cvar_Get("r_display_lcd_ghosting", "0.35", CVAR_ARCHIVE);
    vk_postprocess.display_mono = Cvar_Get("r_display_mono", "0", CVAR_ARCHIVE);
    vk_postprocess.display_mono_persistence =
        Cvar_Get("r_display_mono_persistence", "0.45", CVAR_ARCHIVE);
    vk_postprocess.voodoo = Cvar_Get("r_voodoo", "0", CVAR_ARCHIVE);
    vk_postprocess.voodoo_legacy =
        Cvar_Get("r_voodoo2", vk_postprocess.voodoo->string, CVAR_NOARCHIVE);
    vk_postprocess.voodoo_dither =
        Cvar_Get("r_voodoo_dither", "1", CVAR_ARCHIVE);
    vk_postprocess.voodoo_filter =
        Cvar_Get("r_voodoo_filter", "1.0", CVAR_ARCHIVE);
    vk_postprocess.voodoo_gamma =
        Cvar_Get("r_voodoo_gamma", "1.3", CVAR_ARCHIVE);
    vk_postprocess.voodoo_res_height =
        Cvar_Get("r_voodoo_res_height", "600", CVAR_ARCHIVE);
    R_CvarSync_Register(vk_postprocess.voodoo, vk_postprocess.voodoo_legacy,
                        NULL);
    vk_postprocess.retro_software =
        Cvar_Get("r_retro_software", "0", CVAR_ARCHIVE);
    vk_postprocess.retro_software_legacy =
        Cvar_Get("r_softmode", vk_postprocess.retro_software->string,
                 CVAR_NOARCHIVE);
    vk_postprocess.retro_software_palette =
        Cvar_Get("r_retro_software_palette", "1", CVAR_ARCHIVE);
    vk_postprocess.retro_software_dither =
        Cvar_Get("r_retro_software_dither", "1", CVAR_ARCHIVE);
    vk_postprocess.retro_software_res_height =
        Cvar_Get("r_retro_software_res_height", "480", CVAR_ARCHIVE);
    Cvar_Get("r_retro_software_colormap", "1", CVAR_ARCHIVE);
    Cvar_Get("r_retro_software_dither_viewmodel", "0", CVAR_ARCHIVE);
    R_CvarSync_Register(vk_postprocess.retro_software,
                        vk_postprocess.retro_software_legacy, NULL);
    vk_postprocess.psx = Cvar_Get("r_psx", "0", CVAR_ARCHIVE);
    vk_postprocess.psx_legacy =
        Cvar_Get("r_ps1", vk_postprocess.psx->string, CVAR_NOARCHIVE);
    vk_postprocess.psx_snap = Cvar_Get("r_psx_snap", "1", CVAR_ARCHIVE);
    vk_postprocess.psx_affine = Cvar_Get("r_psx_affine", "0.75", CVAR_ARCHIVE);
    vk_postprocess.psx_dither = Cvar_Get("r_psx_dither", "1", CVAR_ARCHIVE);
    vk_postprocess.psx_res_height =
        Cvar_Get("r_psx_res_height", "240", CVAR_ARCHIVE);
    R_CvarSync_Register(vk_postprocess.psx, vk_postprocess.psx_legacy, NULL);
    vk_postprocess.n64 = Cvar_Get("r_n64", "0", CVAR_ARCHIVE);
    vk_postprocess.n64_3point = Cvar_Get("r_n64_3point", "1", CVAR_ARCHIVE);
    vk_postprocess.n64_vi_blur = Cvar_Get("r_n64_vi_blur", "0.85", CVAR_ARCHIVE);
    vk_postprocess.n64_dither = Cvar_Get("r_n64_dither", "1", CVAR_ARCHIVE);
    vk_postprocess.n64_res_height =
        Cvar_Get("r_n64_res_height", "240", CVAR_ARCHIVE);
    VkDescriptorSetLayout scene_set_layout = VK_UI_GetDescriptorSetLayout();
    if (!scene_set_layout) {
        Com_SetLastError("Vulkan post-process: UI descriptor layout is unavailable");
        return false;
    }
    if (!VK_PostProcess_CreateBlurKernelResources()) {
        Com_SetLastError("Vulkan post-process: blur-kernel resources are unavailable");
        return false;
    }

    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = sizeof(vk_postprocess_push_t),
    };
    VkDescriptorSetLayout set_layouts[] = {
        scene_set_layout,
        vk_postprocess.blur_kernel_descriptor_set_layout,
    };
    VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = q_countof(set_layouts),
        .pSetLayouts = set_layouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    };
    if (!VK_PostProcess_Check(vkCreatePipelineLayout(ctx->device, &layout_info, NULL,
                                                     &vk_postprocess.pipeline_layout),
                              "vkCreatePipelineLayout")) {
        VK_PostProcess_DestroyBlurKernelResources();
        return false;
    }
    VkDescriptorSetLayout crt_set_layouts[] = {
        scene_set_layout,
        scene_set_layout,
    };
    VkPipelineLayoutCreateInfo crt_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = q_countof(crt_set_layouts),
        .pSetLayouts = crt_set_layouts,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    };
    if (!VK_PostProcess_Check(vkCreatePipelineLayout(ctx->device, &crt_layout_info, NULL,
                                                     &vk_postprocess.crt_pipeline_layout),
                              "vkCreatePipelineLayout(CRT)")) {
        vkDestroyPipelineLayout(ctx->device, vk_postprocess.pipeline_layout, NULL);
        vk_postprocess.pipeline_layout = VK_NULL_HANDLE;
        VK_PostProcess_DestroyBlurKernelResources();
        return false;
    }
    VkPushConstantRange menu_blur_push_range = {
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = sizeof(vk_postprocess_menu_blur_push_t),
    };
    VkPipelineLayoutCreateInfo menu_blur_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &scene_set_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &menu_blur_push_range,
    };
    if (!VK_PostProcess_Check(vkCreatePipelineLayout(ctx->device, &menu_blur_layout_info, NULL,
                                                     &vk_postprocess.menu_blur_pipeline_layout),
                              "vkCreatePipelineLayout(menu blur)")) {
        vkDestroyPipelineLayout(ctx->device, vk_postprocess.crt_pipeline_layout, NULL);
        vk_postprocess.crt_pipeline_layout = VK_NULL_HANDLE;
        vkDestroyPipelineLayout(ctx->device, vk_postprocess.pipeline_layout, NULL);
        vk_postprocess.pipeline_layout = VK_NULL_HANDLE;
        VK_PostProcess_DestroyBlurKernelResources();
        return false;
    }
    vk_postprocess.initialized = true;
    return true;
}

void VK_PostProcess_DestroySwapchainResources(vk_context_t *ctx)
{
    (void)ctx;
    if (!vk_postprocess.initialized || !vk_postprocess.ctx ||
        !vk_postprocess.ctx->device) {
        return;
    }
    if (vk_postprocess.final_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.final_pipeline, NULL);
        vk_postprocess.final_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.bloom_prefilter_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.bloom_prefilter_pipeline, NULL);
        vk_postprocess.bloom_prefilter_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.bloom_downsample_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.bloom_downsample_pipeline, NULL);
        vk_postprocess.bloom_downsample_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.bloom_upsample_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.bloom_upsample_pipeline, NULL);
        vk_postprocess.bloom_upsample_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.bloom_blur_x_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.bloom_blur_x_pipeline, NULL);
        vk_postprocess.bloom_blur_x_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.bloom_blur_y_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.bloom_blur_y_pipeline, NULL);
        vk_postprocess.bloom_blur_y_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.dof_coc_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.dof_coc_pipeline, NULL);
        vk_postprocess.dof_coc_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.dof_half_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.dof_half_pipeline, NULL);
        vk_postprocess.dof_half_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.dof_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.dof_pipeline, NULL);
        vk_postprocess.dof_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.crt_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.crt_pipeline, NULL);
        vk_postprocess.crt_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.menu_blur_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.menu_blur_pipeline, NULL);
        vk_postprocess.menu_blur_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.menu_blur_composite_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.menu_blur_composite_pipeline, NULL);
        vk_postprocess.menu_blur_composite_pipeline = VK_NULL_HANDLE;
    }
    if (vk_postprocess.auto_exposure_pipeline) {
        vkDestroyPipeline(vk_postprocess.ctx->device,
                          vk_postprocess.auto_exposure_pipeline, NULL);
        vk_postprocess.auto_exposure_pipeline = VK_NULL_HANDLE;
    }
    vk_postprocess.auto_exposure_pipe_attempted = false;
    vk_postprocess.bloom_pipes_attempted = false;
    vk_postprocess.dof_pipes_attempted = false;
    vk_postprocess.crt_pipe_attempted = false;
    vk_postprocess.menu_blur_pipes_attempted = false;
    VK_PostProcess_DestroyAllExternalDescriptors();
    VK_PostProcess_DestroyAutoExposureImages();
    VK_PostProcess_DestroyTemporalHistImage();
    VK_PostProcess_DestroyBloomImages();
    VK_PostProcess_DestroyDofImages();
    VK_PostProcess_DestroyMenuBlurImages();
    if (vk_postprocess.menu_blur_render_pass) {
        vkDestroyRenderPass(vk_postprocess.ctx->device,
                            vk_postprocess.menu_blur_render_pass, NULL);
        vk_postprocess.menu_blur_render_pass = VK_NULL_HANDLE;
    }
    if (vk_postprocess.dof_coc_render_pass) {
        vkDestroyRenderPass(vk_postprocess.ctx->device,
                            vk_postprocess.dof_coc_render_pass, NULL);
        vk_postprocess.dof_coc_render_pass = VK_NULL_HANDLE;
    }
    if (vk_postprocess.dof_half_render_pass) {
        vkDestroyRenderPass(vk_postprocess.ctx->device,
                            vk_postprocess.dof_half_render_pass, NULL);
        vk_postprocess.dof_half_render_pass = VK_NULL_HANDLE;
    }
    vk_postprocess.dof_coc_format = VK_FORMAT_UNDEFINED;
    vk_postprocess.dof_half_format = VK_FORMAT_UNDEFINED;
    if (vk_postprocess.bloom_upsample_render_pass) {
        vkDestroyRenderPass(vk_postprocess.ctx->device,
                            vk_postprocess.bloom_upsample_render_pass, NULL);
        vk_postprocess.bloom_upsample_render_pass = VK_NULL_HANDLE;
    }
    if (vk_postprocess.bloom_render_pass) {
        vkDestroyRenderPass(vk_postprocess.ctx->device,
                            vk_postprocess.bloom_render_pass, NULL);
        vk_postprocess.bloom_render_pass = VK_NULL_HANDLE;
    }
    if (vk_postprocess.working_render_pass) {
        vkDestroyRenderPass(vk_postprocess.ctx->device,
                            vk_postprocess.working_render_pass, NULL);
        vk_postprocess.working_render_pass = VK_NULL_HANDLE;
    }
    vk_postprocess.bloom_format = VK_FORMAT_UNDEFINED;
    vk_postprocess.bloom_alloc_failed = false;
    vk_postprocess.bloom_scratch_failed = false;
    vk_postprocess.dof_alloc_failed = false;
    vk_postprocess.temporal_hist_alloc_failed = false;
    vk_postprocess.descriptor_generation++;
    if (!vk_postprocess.descriptor_generation) {
        vk_postprocess.descriptor_generation = 1;
    }
    vk_postprocess.bloom_resources_dirty = true;
    vk_postprocess.bloom_active = false;
    vk_postprocess.bloom_passes_active = false;
    vk_postprocess.show_bloom_active = false;
    vk_postprocess.dof_resources_dirty = true;
    vk_postprocess.dof_active = false;
    vk_postprocess.menu_blur_resources_dirty = true;
    vk_postprocess.menu_blur_alloc_failed = false;
    vk_postprocess.menu_blur_active = false;
    vk_postprocess.swapchain_ready = false;
}

void VK_PostProcess_RefreshSceneResources(vk_context_t *ctx)
{
    if (!vk_postprocess.initialized || !ctx ||
        ctx != vk_postprocess.ctx || !ctx->device) {
        return;
    }

    // Submitted frames were retired by the caller before old scene views are
    // destroyed. The dependent descriptors can therefore be released even
    // though they formerly named those views.
    VK_PostProcess_DestroyAllExternalDescriptors();
    vk_postprocess.bloom_resources_dirty = true;
    vk_postprocess.dof_resources_dirty = true;
    vk_postprocess.bloom_active = false;
    vk_postprocess.bloom_passes_active = false;
    vk_postprocess.show_bloom_active = false;
    vk_postprocess.bloom_active_levels = 0;
    vk_postprocess.dof_active = false;
    vk_postprocess.descriptor_generation++;
    if (!vk_postprocess.descriptor_generation) {
        vk_postprocess.descriptor_generation = 1;
    }

    // This persistent descriptor set backs the direct HDR presentation path;
    // unlike the external descriptor family above it is updated in place.
    VK_PostProcess_UpdateDirectSceneKernelDescriptors(ctx);
}

static bool VK_PostProcess_CreateFullscreenPipeline(
    vk_context_t *ctx, const uint32_t *frag_code, size_t frag_size,
    VkPipelineLayout layout, VkRenderPass render_pass, bool alpha_blend,
    VkPipeline *out_pipeline, const char *label)
{
    if (!ctx || !ctx->device || !render_pass || !layout || !out_pipeline) {
        return false;
    }
    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vert_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_postprocess_vert_spv_size,
        .pCode = vk_postprocess_vert_spv,
    };
    if (!VK_PostProcess_Check(vkCreateShaderModule(ctx->device, &vert_info, NULL,
                                                   &vert_shader),
                              "vkCreateShaderModule(postprocess vert)")) {
        return false;
    }
    VkShaderModuleCreateInfo frag_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = frag_size,
        .pCode = frag_code,
    };
    if (!VK_PostProcess_Check(vkCreateShaderModule(ctx->device, &frag_info, NULL,
                                                   &frag_shader),
                              "vkCreateShaderModule(postprocess frag)")) {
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
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
    };
    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable = alpha_blend ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                          VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &blend_attachment,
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
    VkGraphicsPipelineCreateInfo pipeline_info = {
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
        .layout = layout,
        .renderPass = render_pass,
        .subpass = 0,
    };
    bool ok = VK_PostProcess_Check(
        vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                  &pipeline_info, NULL, out_pipeline),
        label);
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    return ok;
}

static void VK_PostProcess_EnsureAutoExposurePipeline(void)
{
    if (vk_postprocess.auto_exposure_pipeline || vk_postprocess.auto_exposure_pipe_attempted ||
        !vk_postprocess.swapchain_ready || !vk_postprocess.ctx) {
        return;
    }
    vk_postprocess.auto_exposure_pipe_attempted = true;
    (void)VK_PostProcess_CreateFullscreenPipeline(
        vk_postprocess.ctx, vk_postprocess_frag_spv, vk_postprocess_frag_spv_size,
        vk_postprocess.pipeline_layout, vk_postprocess.working_render_pass, false,
        &vk_postprocess.auto_exposure_pipeline,
        "vkCreateGraphicsPipelines(auto exposure)");
}

static void VK_PostProcess_EnsureBloomPipelines(void)
{
    if (vk_postprocess.bloom_pipes_attempted || !vk_postprocess.swapchain_ready ||
        !vk_postprocess.ctx || !vk_postprocess.bloom_render_pass ||
        !vk_postprocess.bloom_upsample_render_pass) {
        return;
    }
    vk_postprocess.bloom_pipes_attempted = true;
    vk_context_t *ctx = vk_postprocess.ctx;
    bool ok =
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_bloom_prefilter_frag_spv, vk_bloom_prefilter_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.bloom_render_pass, false,
            &vk_postprocess.bloom_prefilter_pipeline,
            "vkCreateGraphicsPipelines(bloom prefilter)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_bloom_downsample_frag_spv, vk_bloom_downsample_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.bloom_render_pass, false,
            &vk_postprocess.bloom_downsample_pipeline,
            "vkCreateGraphicsPipelines(bloom downsample)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_bloom_upsample_frag_spv, vk_bloom_upsample_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.bloom_upsample_render_pass, true,
            &vk_postprocess.bloom_upsample_pipeline,
            "vkCreateGraphicsPipelines(bloom upsample)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_bloom_blur_x_frag_spv, vk_bloom_blur_x_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.bloom_render_pass, false,
            &vk_postprocess.bloom_blur_x_pipeline,
            "vkCreateGraphicsPipelines(bloom blur X)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_bloom_blur_y_frag_spv, vk_bloom_blur_y_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.bloom_render_pass, false,
            &vk_postprocess.bloom_blur_y_pipeline,
            "vkCreateGraphicsPipelines(bloom blur Y)");
    if (!ok) {
        VkPipeline *pipes[5] = {
            &vk_postprocess.bloom_prefilter_pipeline,
            &vk_postprocess.bloom_downsample_pipeline,
            &vk_postprocess.bloom_upsample_pipeline,
            &vk_postprocess.bloom_blur_x_pipeline,
            &vk_postprocess.bloom_blur_y_pipeline,
        };
        for (uint32_t i = 0; i < 5u; ++i) {
            if (*pipes[i]) {
                vkDestroyPipeline(ctx->device, *pipes[i], NULL);
                *pipes[i] = VK_NULL_HANDLE;
            }
        }
    }
}

static void VK_PostProcess_EnsureDofPipelines(void)
{
    if (vk_postprocess.dof_pipes_attempted || !vk_postprocess.swapchain_ready ||
        !vk_postprocess.ctx) {
        return;
    }
    vk_postprocess.dof_pipes_attempted = true;
    vk_context_t *ctx = vk_postprocess.ctx;
    bool ok =
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_dof_frag_spv, vk_dof_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.dof_coc_render_pass, false,
            &vk_postprocess.dof_coc_pipeline,
            "vkCreateGraphicsPipelines(DOF CoC)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_dof_frag_spv, vk_dof_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.dof_half_render_pass, false,
            &vk_postprocess.dof_half_pipeline,
            "vkCreateGraphicsPipelines(DOF half)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_dof_frag_spv, vk_dof_frag_spv_size,
            vk_postprocess.pipeline_layout, vk_postprocess.working_render_pass, false,
            &vk_postprocess.dof_pipeline,
            "vkCreateGraphicsPipelines(DOF combine)");
    if (!ok) {
        VkPipeline *pipes[3] = {
            &vk_postprocess.dof_coc_pipeline,
            &vk_postprocess.dof_half_pipeline,
            &vk_postprocess.dof_pipeline,
        };
        for (uint32_t i = 0; i < 3u; ++i) {
            if (*pipes[i]) {
                vkDestroyPipeline(ctx->device, *pipes[i], NULL);
                *pipes[i] = VK_NULL_HANDLE;
            }
        }
    }
}

static void VK_PostProcess_EnsureCrtPipeline(void)
{
    if (vk_postprocess.crt_pipeline || vk_postprocess.crt_pipe_attempted ||
        !vk_postprocess.swapchain_ready || !vk_postprocess.ctx) {
        return;
    }
    vk_postprocess.crt_pipe_attempted = true;
    (void)VK_PostProcess_CreateFullscreenPipeline(
        vk_postprocess.ctx, vk_crt_frag_spv, vk_crt_frag_spv_size,
        vk_postprocess.crt_pipeline_layout,
        vk_postprocess.ctx->presentation_load_render_pass, false,
        &vk_postprocess.crt_pipeline,
        "vkCreateGraphicsPipelines(CRT)");
}

static void VK_PostProcess_EnsureMenuBlurPipelines(void)
{
    if (vk_postprocess.menu_blur_pipes_attempted ||
        !vk_postprocess.swapchain_ready || !vk_postprocess.ctx) {
        return;
    }
    vk_postprocess.menu_blur_pipes_attempted = true;
    vk_context_t *ctx = vk_postprocess.ctx;
    if (!vk_postprocess.menu_blur_render_pass ||
        !ctx->presentation_overlay_render_pass ||
        !vk_postprocess.menu_blur_pipeline_layout) {
        return;
    }
    bool ok =
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_menu_blur_frag_spv, vk_menu_blur_frag_spv_size,
            vk_postprocess.menu_blur_pipeline_layout,
            vk_postprocess.menu_blur_render_pass, false,
            &vk_postprocess.menu_blur_pipeline,
            "vkCreateGraphicsPipelines(menu blur)") &&
        VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_menu_blur_frag_spv, vk_menu_blur_frag_spv_size,
            vk_postprocess.menu_blur_pipeline_layout,
            ctx->presentation_overlay_render_pass, true,
            &vk_postprocess.menu_blur_composite_pipeline,
            "vkCreateGraphicsPipelines(menu blur composite)");
    if (!ok) {
        if (vk_postprocess.menu_blur_pipeline) {
            vkDestroyPipeline(ctx->device, vk_postprocess.menu_blur_pipeline, NULL);
            vk_postprocess.menu_blur_pipeline = VK_NULL_HANDLE;
        }
        if (vk_postprocess.menu_blur_composite_pipeline) {
            vkDestroyPipeline(ctx->device,
                              vk_postprocess.menu_blur_composite_pipeline, NULL);
            vk_postprocess.menu_blur_composite_pipeline = VK_NULL_HANDLE;
        }
    }
}

bool VK_PostProcess_CreateSwapchainResources(vk_context_t *ctx)
{
    if (!vk_postprocess.initialized || !ctx ||
        !ctx->presentation_load_render_pass) {
        return false;
    }
    VK_PostProcess_DestroySwapchainResources(ctx);

    vk_postprocess.bloom_format = VK_PostProcess_SelectBloomFormat(ctx);
    vk_postprocess.dof_coc_format = VK_PostProcess_SelectDofCocFormat(ctx);
    vk_postprocess.dof_half_format = VK_PostProcess_SelectDofHalfFormat(ctx);
    const bool bloom_render_passes_ok =
        vk_postprocess.bloom_format == VK_FORMAT_UNDEFINED ||
        (VK_PostProcess_CreateColorRenderPass(
             ctx, vk_postprocess.bloom_format,
             VK_ATTACHMENT_LOAD_OP_DONT_CARE,
             &vk_postprocess.bloom_render_pass,
             "vkCreateRenderPass(bloom)") &&
         VK_PostProcess_CreateColorRenderPass(
             ctx, vk_postprocess.bloom_format,
             VK_ATTACHMENT_LOAD_OP_LOAD,
             &vk_postprocess.bloom_upsample_render_pass,
             "vkCreateRenderPass(bloom upsample)"));
    if (!VK_PostProcess_CreateColorRenderPass(
            ctx, VK_PostProcess_WorkingFormat(),
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            &vk_postprocess.working_render_pass,
            "vkCreateRenderPass(working)") ||
        !bloom_render_passes_ok ||
        !VK_PostProcess_CreateColorRenderPass(
            ctx, vk_postprocess.dof_coc_format,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            &vk_postprocess.dof_coc_render_pass,
            "vkCreateRenderPass(DOF CoC)") ||
        !VK_PostProcess_CreateColorRenderPass(
            ctx, vk_postprocess.dof_half_format,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            &vk_postprocess.dof_half_render_pass,
            "vkCreateRenderPass(DOF half)")) {
        VK_PostProcess_DestroySwapchainResources(ctx);
        return false;
    }
    if (ctx->swapchain.format != VK_FORMAT_UNDEFINED &&
        VK_PostProcess_FormatSupportsRenderAndSample(ctx->physical_device,
                                                     ctx->swapchain.format)) {
        (void)VK_PostProcess_CreateColorRenderPass(
            ctx, ctx->swapchain.format,
            VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            &vk_postprocess.menu_blur_render_pass,
            "vkCreateRenderPass(menu blur)");
    }

    /* Compile only final_pipeline eagerly at swapchain setup; auto-exposure,
     * bloom (5 stages), DOF (3 stages), and CRT pipelines are built lazily on
     * first active frame to keep Vulkan startup fast. */
    if (!VK_PostProcess_CreateFullscreenPipeline(
            ctx, vk_postprocess_frag_spv, vk_postprocess_frag_spv_size,
            vk_postprocess.pipeline_layout, ctx->presentation_load_render_pass,
            false, &vk_postprocess.final_pipeline,
            "vkCreateGraphicsPipelines(final postprocess)")) {
        VK_PostProcess_DestroySwapchainResources(ctx);
        return false;
    }
    // Linear scene image views are created with the swapchain, after the
    // persistent post-process descriptor sets. Populate the direct path now.
    VK_PostProcess_UpdateDirectSceneKernelDescriptors(ctx);
    vk_postprocess.bloom_resources_dirty = true;
    vk_postprocess.descriptor_generation++;
    if (!vk_postprocess.descriptor_generation) {
        vk_postprocess.descriptor_generation = 1;
    }
    if (ctx->scene_is_float && vk_postprocess.hdr_auto &&
        vk_postprocess.hdr_auto->integer &&
        !VK_PostProcess_CreateAutoExposureImages()) {
        Com_WPrintf("Vulkan HDR auto exposure resources are unavailable; "
                    "using static exposure.\n");
    }
    vk_postprocess.swapchain_ready = true;
    return true;
}

void VK_PostProcess_Shutdown(vk_context_t *ctx)
{
    if (!vk_postprocess.initialized) {
        return;
    }
    if (!ctx) {
        ctx = vk_postprocess.ctx;
    }
    if (vk_postprocess.color_tint) {
        vk_postprocess.color_tint->changed = NULL;
    }
    if (vk_postprocess.color_split_shadows) {
        vk_postprocess.color_split_shadows->changed = NULL;
    }
    if (vk_postprocess.color_split_highlights) {
        vk_postprocess.color_split_highlights->changed = NULL;
    }
    if (vk_postprocess.color_lut) {
        vk_postprocess.color_lut->changed = NULL;
    }
    VK_PostProcess_DestroySwapchainResources(ctx);
    if (vk_postprocess.retro_palette_lut_image) {
        VK_UI_UnregisterImage(vk_postprocess.retro_palette_lut_image);
        vk_postprocess.retro_palette_lut_image = 0;
    }
    if (vk_postprocess.r18_lut_image) {
        VK_UI_UnregisterImage(vk_postprocess.r18_lut_image);
        vk_postprocess.r18_lut_image = 0;
        vk_postprocess.r18_lut_gen = 0;
    }
    if (ctx && ctx->device && vk_postprocess.menu_blur_pipeline_layout) {
        vkDestroyPipelineLayout(ctx->device, vk_postprocess.menu_blur_pipeline_layout, NULL);
    }
    if (ctx && ctx->device && vk_postprocess.crt_pipeline_layout) {
        vkDestroyPipelineLayout(ctx->device, vk_postprocess.crt_pipeline_layout, NULL);
    }
    if (ctx && ctx->device && vk_postprocess.pipeline_layout) {
        vkDestroyPipelineLayout(ctx->device, vk_postprocess.pipeline_layout, NULL);
    }
    VK_PostProcess_DestroyBlurKernelResources();
    memset(&vk_postprocess, 0, sizeof(vk_postprocess));
}

void VK_PostProcess_FillRetro3D(const refdef_t *fd, float *out_snap_x,
                                float *out_snap_y, float *out_tex_mode)
{
    if (!out_snap_x || !out_snap_y || !out_tex_mode) {
        return;
    }
    const bool allow_3d = vk_postprocess.initialized && fd &&
                          !(fd->rdflags & RDF_NOWORLDMODEL);
    const int out_w = (R_CropActive() && r_config.width > 0)
        ? r_config.width
        : ((vk_postprocess.ctx && vk_postprocess.ctx->swapchain.extent.width)
               ? (int)vk_postprocess.ctx->swapchain.extent.width
               : (fd && fd->width > 0 ? fd->width : 1));
    const int out_h = (R_CropActive() && r_config.height > 0)
        ? r_config.height
        : ((vk_postprocess.ctx && vk_postprocess.ctx->swapchain.extent.height)
               ? (int)vk_postprocess.ctx->swapchain.extent.height
               : (fd && fd->height > 0 ? fd->height : 1));
    const r_retro_3d_params_t p = R_Retro_Build3DParams(
        allow_3d,
        vk_postprocess.psx && vk_postprocess.psx->integer != 0,
        vk_postprocess.psx_snap ? vk_postprocess.psx_snap->integer != 0 : true,
        vk_postprocess.psx_affine ? vk_postprocess.psx_affine->value
                                  : R_PSX_DEFAULT_AFFINE,
        vk_postprocess.psx_res_height ? vk_postprocess.psx_res_height->integer
                                      : R_PSX_DEFAULT_RES_HEIGHT,
        vk_postprocess.n64 && vk_postprocess.n64->integer != 0,
        vk_postprocess.n64_3point ? vk_postprocess.n64_3point->integer != 0
                                  : true,
        out_w, out_h);
    *out_snap_x = p.snap_x;
    *out_snap_y = p.snap_y;
    *out_tex_mode = p.packed_tex_mode;
}

bool VK_PostProcess_Retro3DActive(void)
{
    if (!vk_postprocess.initialized) {
        return false;
    }
    const bool psx_on = vk_postprocess.psx && vk_postprocess.psx->integer != 0;
    const bool psx_snap = !vk_postprocess.psx_snap || vk_postprocess.psx_snap->integer != 0;
    const float psx_affine = vk_postprocess.psx_affine
        ? vk_postprocess.psx_affine->value : R_PSX_DEFAULT_AFFINE;
    const bool n64_on = vk_postprocess.n64 && vk_postprocess.n64->integer != 0;
    const bool n64_3pt = !vk_postprocess.n64_3point || vk_postprocess.n64_3point->integer != 0;
    return (psx_on && (psx_snap || psx_affine > 0.001f)) || (n64_on && n64_3pt);
}

void VK_PostProcess_RefreshCrtState(void)
{
    if (!vk_postprocess.initialized) {
        return;
    }
    const int crt_out_w = (R_CropActive() && r_config.width > 0)
        ? r_config.width
        : ((vk_postprocess.ctx && vk_postprocess.ctx->swapchain.extent.width)
               ? (int)vk_postprocess.ctx->swapchain.extent.width
               : (int)max(vk_postprocess.push.output_size[0], 1.0f));
    const int crt_out_h = (R_CropActive() && r_config.height > 0)
        ? r_config.height
        : ((vk_postprocess.ctx && vk_postprocess.ctx->swapchain.extent.height)
               ? (int)vk_postprocess.ctx->swapchain.extent.height
               : (int)max(vk_postprocess.push.output_size[1], 1.0f));
    const r_crt_params_t crt = R_Crt_BuildParams(
        vk_postprocess.crt && vk_postprocess.crt->integer != 0,
        vk_postprocess.crt_amount ? vk_postprocess.crt_amount->value
                                  : R_CRT_DEFAULT_AMOUNT,
        vk_postprocess.crt_scanline_strength
            ? vk_postprocess.crt_scanline_strength->value
            : R_CRT_DEFAULT_SCANLINE_STRENGTH,
        vk_postprocess.crt_mask_strength
            ? vk_postprocess.crt_mask_strength->value
            : R_CRT_DEFAULT_MASK_STRENGTH,
        vk_postprocess.crt_curvature ? vk_postprocess.crt_curvature->value
                                     : R_CRT_DEFAULT_CURVATURE,
        vk_postprocess.crt_chromatic ? vk_postprocess.crt_chromatic->value
                                     : R_CRT_DEFAULT_CHROMATIC,
        (float)Sys_Milliseconds() * 0.001f, crt_out_w, crt_out_h);
    const r_display_signal_params_t sig = R_DisplaySignal_BuildParams(
        vk_postprocess.signal_ntsc ? vk_postprocess.signal_ntsc->integer
                                   : R_SIGNAL_NTSC_OFF,
        vk_postprocess.signal_ntsc_strength
            ? vk_postprocess.signal_ntsc_strength->value
            : R_SIGNAL_NTSC_DEFAULT_STRENGTH,
        vk_postprocess.display_lcd && vk_postprocess.display_lcd->integer != 0,
        vk_postprocess.display_lcd_grid
            ? vk_postprocess.display_lcd_grid->value
            : R_DISPLAY_LCD_DEFAULT_GRID,
        vk_postprocess.display_lcd_ghosting
            ? vk_postprocess.display_lcd_ghosting->value
            : R_DISPLAY_LCD_DEFAULT_GHOSTING,
        vk_postprocess.display_mono ? vk_postprocess.display_mono->integer
                                    : R_DISPLAY_MONO_OFF,
        vk_postprocess.display_mono_persistence
            ? vk_postprocess.display_mono_persistence->value
            : R_DISPLAY_MONO_DEFAULT_PERSIST);
    vk_postprocess.crt_active = crt.active || sig.active;
    if (vk_postprocess.crt_active) {
        VK_PostProcess_EnsureCrtPipeline();
    }
    vk_postprocess.display_history_active = sig.needs_history;
    vk_postprocess.crt_push.params[0] = crt.active ? crt.amount : 0.0f;
    vk_postprocess.crt_push.params[1] = crt.scanline_strength;
    vk_postprocess.crt_push.params[2] = crt.mask_strength;
    vk_postprocess.crt_push.params[3] = crt.curvature;
    vk_postprocess.crt_push.params2[0] = crt.chromatic;
    vk_postprocess.crt_push.params2[1] = crt.time_seconds;
    vk_postprocess.crt_push.params2[2] = crt.inv_width;
    vk_postprocess.crt_push.params2[3] = crt.inv_height;
    vk_postprocess.crt_push.texel[0] = crt.inv_width;
    vk_postprocess.crt_push.texel[1] = crt.inv_height;
    vk_postprocess.crt_push.texel[2] = crt.width;
    vk_postprocess.crt_push.texel[3] = crt.height;
    vk_postprocess.crt_push.precomputed[0] = R_CropActive() ? (float)max(0, r_config.crop_x) : 0.0f;
    vk_postprocess.crt_push.precomputed[1] = R_CropActive() ? (float)max(0, r_config.crop_y) : 0.0f;
    vk_postprocess.crt_push.precomputed[2] = 0.0f;
    vk_postprocess.crt_push.precomputed[3] = 0.0f;
    vk_postprocess.crt_push.signal_params[0] = (float)sig.ntsc_mode;
    vk_postprocess.crt_push.signal_params[1] = sig.ntsc_strength;
    vk_postprocess.crt_push.signal_params[2] = sig.lcd_enabled ? 1.0f : 0.0f;
    vk_postprocess.crt_push.signal_params[3] = sig.lcd_grid;
    vk_postprocess.crt_push.display_params[0] = sig.lcd_ghosting;
    vk_postprocess.crt_push.display_params[1] = (float)sig.mono_mode;
    vk_postprocess.crt_push.display_params[2] = sig.mono_persistence;
    vk_postprocess.crt_push.display_params[3] =
        (float)(vk_postprocess.display_signal_frame & 3u);
    vk_postprocess.display_signal_frame++;
}

void VK_PostProcess_ResetAutoExposure(void)
{
    vk_postprocess.auto_exposure_valid = false;
}

void VK_PostProcess_RenderFrame(const refdef_t *fd)
{
    memset(&vk_postprocess.push, 0, sizeof(vk_postprocess.push));
    vk_postprocess.push.time = fd ? fd->time : 0.0f;
    vk_postprocess.push.output_size[0] = (R_CropActive() && r_config.width > 0)
        ? (float)r_config.width
        : (vk_postprocess.ctx && vk_postprocess.ctx->swapchain.extent.width
               ? (float)vk_postprocess.ctx->swapchain.extent.width
               : (fd && fd->width ? (float)fd->width : 1.0f));
    vk_postprocess.push.output_size[1] = (R_CropActive() && r_config.height > 0)
        ? (float)r_config.height
        : (vk_postprocess.ctx && vk_postprocess.ctx->swapchain.extent.height
               ? (float)vk_postprocess.ctx->swapchain.extent.height
               : (fd && fd->height ? (float)fd->height : 1.0f));

    r_liquid_uw_warp_t uw_warp;
    R_Liquids_GetUnderwaterWarp(
        !vk_postprocess.waterwarp || vk_postprocess.waterwarp->integer != 0,
        (int)vk_postprocess.push.output_size[0],
        (int)vk_postprocess.push.output_size[1],
        &uw_warp);
    vk_postprocess.waterwarp_active = fd &&
        (fd->rdflags & RDF_UNDERWATER) &&
        uw_warp.enabled;
    vk_postprocess.push.waterwarp = vk_postprocess.waterwarp_active ? 1.0f : 0.0f;
    vk_postprocess.uw_warp_controls[0] = uw_warp.amp_x;
    vk_postprocess.uw_warp_controls[1] = uw_warp.amp_y;
    vk_postprocess.uw_warp_controls[2] = uw_warp.phase_x;
    vk_postprocess.uw_warp_controls[3] = uw_warp.phase_y;

    memset(&vk_postprocess.dof_push, 0, sizeof(vk_postprocess.dof_push));
    {
        const uint32_t scene_w =
            (vk_postprocess.ctx && vk_postprocess.ctx->scene_extent.width)
                ? vk_postprocess.ctx->scene_extent.width
                : (uint32_t)max(fd ? fd->width : 1, 1);
        const uint32_t scene_h =
            (vk_postprocess.ctx && vk_postprocess.ctx->scene_extent.height)
                ? vk_postprocess.ctx->scene_extent.height
                : (uint32_t)max(fd ? fd->height : 1, 1);
        const r_dof_dispatch_t dof = R_BuildDofDispatchParams(
            fd && vk_postprocess.dof && vk_postprocess.dof->integer != 0,
            fd ? fd->view_count : 1,
            fd ? fd->dof_strength : 0.0f,
            vk_postprocess.dof_blur_range
                ? vk_postprocess.dof_blur_range->value : 0.0f,
            vk_postprocess.dof_focus_distance
                ? vk_postprocess.dof_focus_distance->value : 0.0f,
            vk_postprocess.dof_focus_range
                ? vk_postprocess.dof_focus_range->value : 0.0f,
            scene_w,
            scene_h);
        vk_postprocess.dof_requested =
            fd && dof.active && !(fd->rdflags & RDF_NOWORLDMODEL);
        if (vk_postprocess.dof_requested) {
            float znear = max(VK_GetZNear(), 0.01f);
            float zfar = 8192.0f;
            const bsp_t *bsp = VK_World_GetBsp();
            if (bsp && bsp->numnodes > 0) {
                vec3_t extents;
                VectorSubtract(bsp->nodes[0].maxs, bsp->nodes[0].mins, extents);
                zfar = max(2048.0f, VectorLength(extents) * 4.0f);
            }
            zfar = max(zfar, znear + 1.0f);
            vk_postprocess.dof_push.params[0] = dof.blur_range;
            vk_postprocess.dof_push.params[1] = dof.focus_distance;
            vk_postprocess.dof_push.params[2] = dof.focus_range;
            vk_postprocess.dof_push.params[3] = dof.luma_strength;
            vk_postprocess.dof_push.screen[0] = (float)dof.downsample_width;
            vk_postprocess.dof_push.screen[1] = (float)dof.downsample_height;
            vk_postprocess.dof_push.screen[2] = znear;
            vk_postprocess.dof_push.screen[3] = zfar;
            vk_postprocess.dof_push.pass_info[0] = 0.0f;
        }
    }

    const bool correction_enabled = vk_postprocess.color_correction &&
        vk_postprocess.color_correction->integer != 0;
    vk_postprocess.push.brightness = correction_enabled
        ? Cvar_ClampValue(vk_postprocess.color_brightness, -1.0f, 1.0f) : 0.0f;
    vk_postprocess.push.contrast = correction_enabled
        ? Cvar_ClampValue(vk_postprocess.color_contrast, 0.0f, 4.0f) : 1.0f;
    vk_postprocess.push.saturation = correction_enabled
        ? Cvar_ClampValue(vk_postprocess.color_saturation, 0.0f, 4.0f) : 1.0f;
    memcpy(vk_postprocess.push.tint, vk_postprocess.tint,
           sizeof(vk_postprocess.push.tint));

    vk_postprocess.color_active = correction_enabled &&
        (fabsf(vk_postprocess.push.brightness) > 0.0001f ||
         fabsf(vk_postprocess.push.contrast - 1.0f) > 0.0001f ||
         fabsf(vk_postprocess.push.saturation - 1.0f) > 0.0001f ||
         fabsf(vk_postprocess.push.tint[0] - 1.0f) > 0.0001f ||
         fabsf(vk_postprocess.push.tint[1] - 1.0f) > 0.0001f ||
         fabsf(vk_postprocess.push.tint[2] - 1.0f) > 0.0001f);
    vk_postprocess.push.color_enabled = vk_postprocess.color_active ? 1.0f : 0.0f;

    vk_postprocess.push.split_params[0] = Cvar_ClampValue(
        vk_postprocess.color_split_strength, 0.0f, 1.0f);
    vk_postprocess.push.split_params[1] = Cvar_ClampValue(
        vk_postprocess.color_split_balance, -1.0f, 1.0f);
    const bool q1_dither = Com_GameUsesQ1Runtime() && Q1_CL_DitherEnabled();
    vk_postprocess.push.split_params[2] = q1_dither ? 1.0f : 0.0f;
    vk_postprocess.push.split_params[3] = 0.0f;
    memcpy(vk_postprocess.push.split_shadow, vk_postprocess.split_shadow,
           sizeof(vk_postprocess.push.split_shadow));
    memcpy(vk_postprocess.push.split_highlight, vk_postprocess.split_highlight,
           sizeof(vk_postprocess.push.split_highlight));

    vk_postprocess.split_active = q1_dither ||
        (vk_postprocess.push.split_params[0] > 0.0001f &&
         (fabsf(vk_postprocess.push.split_shadow[0] - 1.0f) > 0.0001f ||
          fabsf(vk_postprocess.push.split_shadow[1] - 1.0f) > 0.0001f ||
          fabsf(vk_postprocess.push.split_shadow[2] - 1.0f) > 0.0001f ||
          fabsf(vk_postprocess.push.split_highlight[0] - 1.0f) > 0.0001f ||
          fabsf(vk_postprocess.push.split_highlight[1] - 1.0f) > 0.0001f ||
          fabsf(vk_postprocess.push.split_highlight[2] - 1.0f) > 0.0001f));

    /* REND-18 r_colorLut takes precedence over legacy r_color_lut (matching OpenGL) */
    vk_postprocess.r18_lut_active = false;
    vk_postprocess.lut_active = false;
    {
        r_rend18_params_t r18_lut_p;
        R_BlueNoise_GetParams(&r18_lut_p);
        const r_color_lut_t *r18_lut = R_ColorLut_GetActive();
        if (r18_lut_p.color_lut_active && r18_lut && r18_lut->rgba && r18_lut->dim >= 2) {
            if (vk_postprocess.r18_lut_gen != r18_lut->generation ||
                !vk_postprocess.r18_lut_image ||
                !VK_UI_GetImageView(vk_postprocess.r18_lut_image)) {
                qhandle_t h = VK_UI_RegisterRawImage(
                    "**r18_color_lut**", r18_lut->width, r18_lut->height,
                    r18_lut->rgba, IT_PIC,
                    IF_PERMANENT | IF_EXACT | IF_NO_COLOR_ADJUST);
                if (h && VK_UI_GetImageView(h)) {
                    vk_postprocess.r18_lut_image = h;
                    vk_postprocess.r18_lut_gen = r18_lut->generation;
                    vk_postprocess.descriptor_generation++;
                    if (!vk_postprocess.descriptor_generation) {
                        vk_postprocess.descriptor_generation = 1;
                    }
                }
            }
            if (vk_postprocess.r18_lut_image &&
                VK_UI_GetImageView(vk_postprocess.r18_lut_image)) {
                vk_postprocess.push.lut_params[0] = r18_lut_p.color_lut_strength;
                vk_postprocess.push.lut_params[1] = (float)r18_lut->dim;
                vk_postprocess.push.lut_params[2] = 1.0f / (float)r18_lut->width;
                vk_postprocess.push.lut_params[3] = 1.0f / (float)r18_lut->height;
                vk_postprocess.lut_active = true;
                vk_postprocess.r18_lut_active = true;
            }
        }
    }
    if (!vk_postprocess.lut_active) {
        vk_postprocess.push.lut_params[0] = vk_postprocess.lut_valid
            ? Cvar_ClampValue(vk_postprocess.color_lut_intensity, 0.0f, 1.0f)
            : 0.0f;
        vk_postprocess.push.lut_params[1] = vk_postprocess.lut_size;
        vk_postprocess.push.lut_params[2] = vk_postprocess.lut_width > 0
            ? 1.0f / (float)vk_postprocess.lut_width : 0.0f;
        vk_postprocess.push.lut_params[3] = vk_postprocess.lut_height > 0
            ? 1.0f / (float)vk_postprocess.lut_height : 0.0f;
        vk_postprocess.lut_active = vk_postprocess.push.lut_params[0] > 0.0001f;
    }

    // Match OpenGL's static controls and let native float-scene mip reduction
    // replace exposure only when the explicitly requested temporal path is
    // fully available.
    const bool allow_world_postfx = fd && !(fd->rdflags & RDF_NOWORLDMODEL);
    const float display_gamma = allow_world_postfx
        ? VK_UI_GetDisplayGamma() : 1.0f;
    vk_postprocess.display_gamma = display_gamma;
    vk_postprocess.display_gamma_active = !R_Gamma_IsIdentity(display_gamma);

    const bsp_t *rl_bsp = allow_world_postfx ? VK_World_GetBsp() : NULL;
    const bsp_relight_t *rl = rl_bsp ? rl_bsp->relight : NULL;

    vk_postprocess.hdr_active = allow_world_postfx && vk_postprocess.hdr &&
        vk_postprocess.hdr->integer != 0;
    int hdr_tonemap = vk_postprocess.hdr_active && vk_postprocess.hdr_tonemap
        ? R_Hdr_ClampTonemap(vk_postprocess.hdr_tonemap->integer)
        : R_HDR_TONEMAP_ACES;
    float hdr_exposure = vk_postprocess.hdr_active && vk_postprocess.hdr_exposure
        ? R_Hdr_ClampExposure(vk_postprocess.hdr_exposure->value) : 1.0f;
    float hdr_white = vk_postprocess.hdr_active && vk_postprocess.hdr_white
        ? R_Hdr_ClampWhite(vk_postprocess.hdr_white->value)
        : R_HDR_DEFAULT_WHITE;
    const float hdr_gamma = vk_postprocess.hdr_active && vk_postprocess.hdr_gamma
        ? R_Hdr_ClampGamma(vk_postprocess.hdr_gamma->value) : 1.0f;
    if (rl && RLIT_ColorPipelineEnabled() && rl->color_pipeline.present && vk_postprocess.hdr_active) {
        const rlit_color_pipeline_t *cp = &rl->color_pipeline;
        if (fabsf(cp->exposure) > 0.0001f) {
            hdr_exposure = R_Hdr_ClampExposure(hdr_exposure * powf(2.0f, Q_clipf(cp->exposure, -8.0f, 8.0f)));
        }
        if (cp->whitepoint > 1.01f &&
            (!vk_postprocess.hdr_white || !(vk_postprocess.hdr_white->flags & CVAR_MODIFIED))) {
            hdr_white = R_Hdr_ClampWhite(cp->whitepoint);
        }
        if (cp->sdr_tonemap[0] &&
            (!vk_postprocess.hdr_tonemap || !(vk_postprocess.hdr_tonemap->flags & CVAR_MODIFIED))) {
            if (!Q_stricmp(cp->sdr_tonemap, "aces"))             hdr_tonemap = R_HDR_TONEMAP_ACES;
            else if (!Q_stricmp(cp->sdr_tonemap, "agx"))         hdr_tonemap = R_HDR_TONEMAP_AGX;
            else if (!Q_stricmp(cp->sdr_tonemap, "pbr_neutral")) hdr_tonemap = R_HDR_TONEMAP_PBR_NEUTRAL;
            else if (!Q_stricmp(cp->sdr_tonemap, "reinhard"))    hdr_tonemap = R_HDR_TONEMAP_REINHARD;
        }
    }
    const float hdr_inv_white = vk_postprocess.hdr_active
        ? R_Hdr_CalcAcesInvWhite(hdr_white) : 1.0f;
    vk_postprocess.hdr_controls[0] = hdr_exposure;
    vk_postprocess.hdr_controls[1] = hdr_inv_white;
    vk_postprocess.hdr_controls[2] = hdr_gamma;
    vk_postprocess.hdr_controls[3] = vk_postprocess.hdr_active ? 1.0f : 0.0f;
    vk_postprocess.hdr_precomputed_controls[0] = 1.0f / max(hdr_gamma, 1.0f);
    vk_postprocess.hdr_precomputed_controls[1] = display_gamma;
    vk_postprocess.hdr_precomputed_controls[2] = (float)hdr_tonemap;
    vk_postprocess.hdr_precomputed_controls[3] = hdr_white;
    if (vk_postprocess.hdr_active &&
        vk_postprocess.hdr_auto && vk_postprocess.hdr_auto->integer != 0 &&
        vk_postprocess.ctx && vk_postprocess.ctx->scene_is_float) {
        VK_PostProcess_EnsureAutoExposurePipeline();
    }
    vk_postprocess.hdr_auto_active = vk_postprocess.hdr_active &&
        vk_postprocess.hdr_auto && vk_postprocess.hdr_auto->integer != 0 &&
        vk_postprocess.ctx && vk_postprocess.ctx->scene_is_float &&
        vk_postprocess.auto_exposure_pipeline &&
        vk_postprocess.auto_exposure_luma.image &&
        vk_postprocess.auto_exposure[0].image &&
        vk_postprocess.auto_exposure[1].image;
    const float hdr_auto_min = Cvar_ClampValue(vk_postprocess.hdr_auto_min,
                                                0.0001f, 10000.0f);
    const float hdr_auto_max = Cvar_ClampValue(vk_postprocess.hdr_auto_max,
                                                hdr_auto_min, 10000.0f);
    const float hdr_auto_speed = Cvar_ClampValue(vk_postprocess.hdr_auto_speed,
                                                  0.0f, 60.0f);
    const float hdr_auto_alpha = vk_postprocess.hdr_auto_active
        ? R_Hdr_CalcAutoExposureAlpha(hdr_auto_speed, fd ? fd->frametime : 0.0f)
        : 0.0f;
    vk_postprocess.auto_exposure_controls[0] =
        vk_postprocess.hdr_auto_active ? 1.0f : 0.0f;
    vk_postprocess.auto_exposure_controls[1] = hdr_auto_min;
    vk_postprocess.auto_exposure_controls[2] = hdr_auto_max;
    vk_postprocess.auto_exposure_controls[3] = hdr_auto_alpha;

    const bool linear_pipe = VK_IsLinearPipeline();
    const r_hdr_output_mode_t hdr_out_mode = VK_GetHdrOutputMode();
    const uint32_t map_gen = rl_bsp ? (uint32_t)rl_bsp->checksum : 0u;
    const uint32_t exp_domain = (linear_pipe ? 1u : 0u) |
                                ((uint32_t)hdr_tonemap << 2) |
                                ((uint32_t)hdr_out_mode << 5) |
                                (vk_postprocess.hdr_active ? 128u : 0u);
    if (fd && R_ExposureGuard_ShouldSnap(&vk_postprocess.exposure_guard,
                                         map_gen, exp_domain, fd->vieworg)) {
        vk_postprocess.auto_exposure_valid = false;
    }

    if (!vk_postprocess.cv_output_dither) {
        vk_postprocess.cv_output_dither = Cvar_FindVar("r_outputDither");
    }
    if (!vk_postprocess.cv_hdr_cal) {
        vk_postprocess.cv_hdr_cal = Cvar_FindVar("r_hdrOutputCalibration");
    }
    if (!vk_postprocess.cv_hdr_paper_white) {
        vk_postprocess.cv_hdr_paper_white = Cvar_FindVar("r_hdrOutputPaperWhite");
    }
    if (!vk_postprocess.cv_hdr_max_nits) {
        vk_postprocess.cv_hdr_max_nits = Cvar_FindVar("r_hdrOutputMaxNits");
    }
    if (!vk_postprocess.cv_gamma_ui) {
        vk_postprocess.cv_gamma_ui = Cvar_FindVar("r_gamma_ui");
    }
    if (!vk_postprocess.cv_cel_world) {
        vk_postprocess.cv_cel_world = Cvar_FindVar("r_celShadingWorld");
    }
    const cvar_t *cv_dither = vk_postprocess.cv_output_dither;
    const cvar_t *cv_cal = vk_postprocess.cv_hdr_cal;
    const cvar_t *cv_pw = vk_postprocess.cv_hdr_paper_white;
    const cvar_t *cv_nits = vk_postprocess.cv_hdr_max_nits;
    const cvar_t *cv_gui = vk_postprocess.cv_gamma_ui;
    const cvar_t *cv_celw = vk_postprocess.cv_cel_world;

    r_motion_blur_config_t mb_cfg;
    R_MotionBlur_GetConfig(&mb_cfg);
    const bool mb_want = allow_world_postfx && mb_cfg.enabled;

    const int cal_mode = (allow_world_postfx && cv_cal)
        ? R_HdrOutput_ClampCalibration(cv_cal->integer) : 0;
    const float cel_world = (allow_world_postfx && cv_celw && cv_celw->value > 0.0f)
        ? Q_clipf(cv_celw->value, 0.0f, 1.0f) : 0.0f;

    if (!mb_cfg.enabled) {
        R_MotionBlur_Reset(&vk_postprocess.mb_state);
    }

    const r_liquid_type_t uw_type = allow_world_postfx
        ? R_Liquids_CameraMedium(rl_bsp, fd) : R_LIQUID_TYPE_NONE;
    const bool submerged = uw_type != R_LIQUID_TYPE_NONE;
    if (allow_world_postfx && R_Liquids_WantsUnderwaterFX()) {
        R_Underwater_Update(submerged, uw_type, fd ? fd->frametime : 0.0f,
                            &vk_postprocess.uw_state);
    } else {
        R_Underwater_Reset();
        memset(&vk_postprocess.uw_state, 0, sizeof(vk_postprocess.uw_state));
        VectorSet(vk_postprocess.uw_state.absorption_rgb, 1.0f, 1.0f, 1.0f);
    }

    vk_postprocess.hdr_out_controls[0] = linear_pipe ? 1.0f : 0.0f;
    vk_postprocess.hdr_out_controls[1] = (!cv_dither || cv_dither->integer) ? 1.0f : 0.0f;
    vk_postprocess.hdr_out_controls[2] = (float)cal_mode;
    vk_postprocess.hdr_out_controls[3] = (float)hdr_out_mode;

    vk_postprocess.hdr_out2_controls[0] = VID_GetEffectivePaperWhiteNits(
        cv_pw ? cv_pw->value : R_HDR_PAPER_WHITE_DEFAULT);
    vk_postprocess.hdr_out2_controls[1] = cv_nits
        ? R_HdrOutput_ClampMaxNits(cv_nits->value) : R_HDR_MAX_NITS_DEFAULT;
    vk_postprocess.hdr_out2_controls[2] = (cv_gui && cv_gui->integer) ? 1.0f : 0.0f;
    vk_postprocess.hdr_out2_controls[3] = 0.0f;

    vk_postprocess.present_fx_controls[0] = 0.0f;
    vk_postprocess.present_fx_controls[1] = 0.0f;
    vk_postprocess.present_fx_controls[2] = cel_world;
    vk_postprocess.present_fx_controls[3] = vk_postprocess.uw_state.blend;
    memset(vk_postprocess.motion_blur_controls, 0,
           sizeof(vk_postprocess.motion_blur_controls));

    vk_postprocess.present_fx2_controls[0] = vk_postprocess.uw_state.absorption_rgb[0];
    vk_postprocess.present_fx2_controls[1] = vk_postprocess.uw_state.absorption_rgb[1];
    vk_postprocess.present_fx2_controls[2] = vk_postprocess.uw_state.absorption_rgb[2];
    vk_postprocess.present_fx2_controls[3] = vk_postprocess.uw_state.dispersion;

    vk_postprocess.present_fx3_controls[0] = vk_postprocess.uw_state.vignette;
    vk_postprocess.present_fx3_controls[1] = R_CropActive() ? (float)max(0, r_config.crop_x) : 0.0f;
    vk_postprocess.present_fx3_controls[2] = R_CropActive() ? (float)max(0, r_config.crop_y) : 0.0f;
    vk_postprocess.present_fx3_controls[3] = uw_warp.speed_rad;

    /* REND-11: Opt-in screen-space AO/GTAO controls. */
    const uint32_t ssao_scene_w = vk_postprocess.ctx &&
        vk_postprocess.ctx->scene_extent.width
        ? vk_postprocess.ctx->scene_extent.width
        : (uint32_t)max(fd ? fd->width : 1, 1);
    const uint32_t ssao_scene_h = vk_postprocess.ctx &&
        vk_postprocess.ctx->scene_extent.height
        ? vk_postprocess.ctx->scene_extent.height
        : (uint32_t)max(fd ? fd->height : 1, 1);
    const int ssao_mode = (allow_world_postfx && vk_postprocess.ssao)
        ? Q_clip(vk_postprocess.ssao->integer, 0, 2) : 0;
    const float ssao_strength = vk_postprocess.ssao_strength
        ? Cvar_ClampValue(vk_postprocess.ssao_strength, 0.0f, 2.0f) : 1.0f;
    const float ssao_radius = vk_postprocess.ssao_radius
        ? Cvar_ClampValue(vk_postprocess.ssao_radius, 4.0f, 64.0f) : 18.0f;
    const bool ssao_want = (ssao_mode > 0 && ssao_strength > 0.001f);
    const bool vol_want = allow_world_postfx && R_Volumetrics_IsEnabled();

    /* REND-14 SSR & Contact Shadows, REND-18 Scotopic, REND-19 CAS & Opt-In TAA */
    r_ssr_frame_params_t ssr_p;
    r_rend18_params_t r18_p;
    const r_render_tier_t active_tier = vk_postprocess.ctx
        ? vk_postprocess.ctx->hw_caps.effective_tier : R_TIER_MODERN;
    R_SSR_GetFrameParams(active_tier, &ssr_p);
    R_BlueNoise_GetParams(&r18_p);
    const bool contact_want = allow_world_postfx && ssr_p.contact_shadows &&
                              ssr_p.contact_shadows_strength > 0.001f;
    const bool rt_handles_ssr = VK_RT_WillBeActive() || VK_RT_IsActive();
    int pp_ssr_mode = ssr_p.ssr_effective;
    if (pp_ssr_mode >= R_SSR_MODE_RT) {
        pp_ssr_mode = rt_handles_ssr ? 0 : 2;
    }
    const bool ssr_want = allow_world_postfx && (pp_ssr_mode > 0);
    const float scotopic_amt = allow_world_postfx ? r18_p.scotopic_strength : 0.0f;
    if (!vk_postprocess.cv_rs_filter) {
        vk_postprocess.cv_rs_filter = Cvar_FindVar("r_resolutionscale_filter");
    }
    if (!vk_postprocess.cv_rs_sharpness) {
        vk_postprocess.cv_rs_sharpness = Cvar_FindVar("r_resolutionscale_sharpness");
    }
    const cvar_t *cv_rs_filt = vk_postprocess.cv_rs_filter;
    const cvar_t *cv_rs_sharp = vk_postprocess.cv_rs_sharpness;
    const int rs_filt = cv_rs_filt ? cv_rs_filt->integer : 0;
    const uint32_t out_w = (uint32_t)max(vk_postprocess.push.output_size[0], 1.0f);
    const uint32_t out_h = (uint32_t)max(vk_postprocess.push.output_size[1], 1.0f);
    const bool cas_want = allow_world_postfx &&
        R_ResolutionScale_UseCasUpscale(rs_filt, ssao_scene_w, ssao_scene_h, out_w, out_h);
    const float cas_sharp = cas_want
        ? Q_clipf(cv_rs_sharp ? cv_rs_sharp->value : 0.5f, 0.0f, 1.0f) : 0.0f;

    if (allow_world_postfx && fd) {
        R_TAA_BeginFrameEx(&vk_postprocess.taa_state, active_tier,
                           fd->vieworg, fd->viewangles,
                           ssao_scene_w, ssao_scene_h, rs_filt,
                           ssr_want && pp_ssr_mode >= 2,
                           &vk_postprocess.taa_params);
        VectorCopy(fd->vieworg, vk_postprocess.cur_vieworg);
        VectorCopy(fd->viewangles, vk_postprocess.cur_viewangles);
    } else {
        memset(&vk_postprocess.taa_params, 0, sizeof(vk_postprocess.taa_params));
    }
    const bool taa_want = allow_world_postfx && vk_postprocess.taa_params.taa_effective;
    const bool hist_want = taa_want || (ssr_want && pp_ssr_mode >= 2);

    vk_postprocess.ssao_requested = ssao_want;
    vk_postprocess.contact_requested = contact_want;
    vk_postprocess.ssr_requested = ssr_want;
    vk_postprocess.ssr_effective_mode = ssr_want ? pp_ssr_mode : 0;
    vk_postprocess.taa_requested = taa_want;
    vk_postprocess.motion_blur_requested = mb_want;
    vk_postprocess.temporal_hist_requested = hist_want;
    vk_postprocess.cas_active = cas_want && (cas_sharp > 0.001f);
    vk_postprocess.scotopic_active = (scotopic_amt > 0.001f);
    vk_postprocess.vol_requested = vol_want;

    float depth_znear = max(VK_GetZNear(), 0.5f);
    float depth_zfar = 8192.0f;
    if (ssao_want || contact_want || ssr_want || taa_want || vol_want ||
        mb_want || vk_postprocess.cas_active) {
        const bsp_t *bsp = VK_World_GetBsp();
        if (bsp && bsp->numnodes > 0) {
            vec3_t extents;
            VectorSubtract(bsp->nodes[0].maxs, bsp->nodes[0].mins, extents);
            depth_zfar = max(2048.0f, VectorLength(extents) * 4.0f);
        }
        depth_zfar = max(depth_zfar, depth_znear + 16.0f);
        vk_postprocess.ssao_depth_controls[0] = depth_znear;
        vk_postprocess.ssao_depth_controls[1] = depth_zfar;
        vk_postprocess.ssao_depth_controls[2] = (float)ssao_scene_w;
        vk_postprocess.ssao_depth_controls[3] = (float)ssao_scene_h;
    } else {
        memset(vk_postprocess.ssao_depth_controls, 0, sizeof(vk_postprocess.ssao_depth_controls));
    }
    const float fov_y = (fd && fd->fov_y > 1.0f) ? Q_clipf(fd->fov_y, 20.0f, 150.0f) : 75.0f;
    if (ssao_want) {
        vk_postprocess.ssao_controls[0] = (float)ssao_mode;
        vk_postprocess.ssao_controls[1] = ssao_strength;
        vk_postprocess.ssao_controls[2] = ssao_radius;
        vk_postprocess.ssao_controls[3] = tanf(DEG2RAD(fov_y * 0.5f));
    } else {
        memset(vk_postprocess.ssao_controls, 0, sizeof(vk_postprocess.ssao_controls));
        if (contact_want || ssr_want) {
            vk_postprocess.ssao_controls[3] = tanf(DEG2RAD(fov_y * 0.5f));
        }
    }
    vk_postprocess.cur_unjittered_vp_valid = false;
    if ((hist_want || mb_want) && fd) {
        float saved_jx = 0.0f, saved_jy = 0.0f;
        R_TAA_GetActiveJitter(&saved_jx, &saved_jy);
        R_TAA_SetActiveJitter(0.0f, 0.0f);
        renderer_view_push_t vp_unjit;
        renderer_view_proj_push_t vpp_unjit;
        R_BuildViewPush(fd, depth_znear, depth_zfar, &vp_unjit);
        R_BuildViewProjPush(&vp_unjit, &vpp_unjit);
        memcpy(vk_postprocess.cur_unjittered_vp, vpp_unjit.view_proj,
               sizeof(vk_postprocess.cur_unjittered_vp));
        vk_postprocess.cur_unjittered_vp_valid = true;
        R_TAA_SetActiveJitter(saved_jx, saved_jy);
    }
    vk_postprocess.r14_ssr_controls[0] = ssr_want ? (float)pp_ssr_mode : 0.0f;
    vk_postprocess.r14_ssr_controls[1] = ssr_p.ssr_max_roughness;
    vk_postprocess.r14_ssr_controls[2] = ssr_p.ssr_thickness;
    vk_postprocess.r14_ssr_controls[3] = 0.0f;
    vk_postprocess.r19_taa_controls[0] = taa_want ? 1.0f : 0.0f;
    vk_postprocess.r19_taa_controls[1] = 0.0f;
    vk_postprocess.r19_taa_controls[2] = taa_want ? vk_postprocess.taa_params.taa_sharpness : 0.0f;
    vk_postprocess.r19_taa_controls[3] = 0.0f;
    bool reproj_populated = false;
    if (hist_want && vk_postprocess.cur_unjittered_vp_valid &&
        vk_postprocess.taa_state.valid && !vk_postprocess.taa_params.reset_history) {
        reproj_populated = R_TAA_ComputeReprojMatrix(vk_postprocess.cur_unjittered_vp,
                                                     vk_postprocess.taa_state.prev_view_proj,
                                                     vk_postprocess.r19_reproj_controls);
    } else {
        memset(vk_postprocess.r19_reproj_controls, 0, sizeof(vk_postprocess.r19_reproj_controls));
        vk_postprocess.r19_reproj_controls[0] = vk_postprocess.r19_reproj_controls[5] =
            vk_postprocess.r19_reproj_controls[10] = vk_postprocess.r19_reproj_controls[15] = 1.0f;
    }
    if (mb_want && fd) {
        r_motion_blur_frame_input_t mb_in;
        memset(&mb_in, 0, sizeof(mb_in));
        mb_in.map_gen = map_gen;
        mb_in.width = ssao_scene_w;
        mb_in.height = ssao_scene_h;
        VectorCopy(fd->vieworg, mb_in.vieworg);
        VectorCopy(fd->viewangles, mb_in.viewangles);
        mb_in.fov_x = fd->fov_x > 1.0f ? fd->fov_x : 90.0f;
        mb_in.fov_y = fov_y;
        mb_in.dt = fd->frametime;
        mb_in.cur_view_proj = vk_postprocess.cur_unjittered_vp_valid
            ? vk_postprocess.cur_unjittered_vp : NULL;
        mb_in.depth_available = true;

        r_motion_blur_frame_output_t mb_out;
        R_MotionBlur_EvaluateFrame(&vk_postprocess.mb_state, &mb_cfg, &mb_in, &mb_out);
        if (mb_out.active) {
            vk_postprocess.present_fx_controls[0] = mb_out.fallback_vel[0];
            /* Vulkan post-process UVs are top-down (+Y down), opposite OpenGL. */
            vk_postprocess.present_fx_controls[1] = -mb_out.fallback_vel[1];
            vk_postprocess.motion_blur_controls[0] = mb_out.shutter_scale;
            vk_postprocess.motion_blur_controls[1] = mb_out.max_radius;
            vk_postprocess.motion_blur_controls[2] = (float)mb_out.sample_count;
            vk_postprocess.motion_blur_controls[3] = mb_out.depth_reproj ? 1.0f : 0.0f;
            if (mb_out.depth_reproj && !reproj_populated) {
                memcpy(vk_postprocess.r19_reproj_controls, mb_out.reproj_matrix,
                       sizeof(vk_postprocess.r19_reproj_controls));
            }
        }
    }
    vk_postprocess.r18_grade_controls[0] = scotopic_amt;
    vk_postprocess.r18_grade_controls[1] = cas_sharp;
    vk_postprocess.r18_grade_controls[2] = contact_want ? ssr_p.contact_shadows_strength : 0.0f;
    vk_postprocess.r18_grade_controls[3] = contact_want ? ssr_p.contact_shadows_distance : 0.0f;
    if (contact_want && fd) {
        vec3_t vf, vr, vu, wdir = { 0.35f, 0.25f, 0.90f };
        const r_map_lighting_info_t *mli = R_MapLights_GetLastInfo();
        if (mli && mli->sun_active) {
            VectorNegate(mli->sun_dir, wdir);
        } else if (fd->num_dlights > 0 && fd->dlights) {
            float best_score = 0.0f;
            for (int di = 0; di < fd->num_dlights; ++di) {
                vec3_t dv;
                VectorSubtract(fd->dlights[di].origin, fd->vieworg, dv);
                float d2 = DotProduct(dv, dv) + 1.0f;
                float score = (fd->dlights[di].radius * fd->dlights[di].intensity) / d2;
                if (score > best_score) {
                    best_score = score;
                    VectorCopy(dv, wdir);
                }
            }
        }
        VectorNormalize(wdir);
        AngleVectors(fd->viewangles, vf, vr, vu);
        vk_postprocess.r14_contact_controls[0] = DotProduct(wdir, vr);
        vk_postprocess.r14_contact_controls[1] = DotProduct(wdir, vu);
        vk_postprocess.r14_contact_controls[2] = DotProduct(wdir, vf);
        vk_postprocess.r14_contact_controls[3] = 1.0f;
    } else {
        memset(vk_postprocess.r14_contact_controls, 0,
               sizeof(vk_postprocess.r14_contact_controls));
    }
    vk_postprocess.vol_znear = depth_znear;
    vk_postprocess.vol_zfar = depth_zfar;
    vk_postprocess.vol_scene_w = ssao_scene_w;
    vk_postprocess.vol_scene_h = ssao_scene_h;
    R_Volumetrics_SetFrameContext(linear_pipe, VK_Shadow_FogEnabled());
    VK_Volumetrics_PrepareFrame(fd, R_MapLights_GetLastInfo(),
                                &vk_postprocess.uw_state,
                                ssao_scene_w, ssao_scene_h,
                                depth_znear, depth_zfar);
    VK_Volumetrics_FillUniforms(vk_postprocess.vol_controls,
                                vk_postprocess.vol2_controls);
    VK_Shadow_SetVolumetrics(vk_postprocess.vol_controls,
                             vk_postprocess.vol2_controls,
                             depth_znear, depth_zfar,
                             ssao_scene_w, ssao_scene_h);

    vk_postprocess.present_fx_active = allow_world_postfx && (
        linear_pipe ||
        hdr_out_mode != R_HDR_OUT_SDR ||
        cal_mode > 0 ||
        cel_world > 0.001f ||
        mb_want ||
        vk_postprocess.uw_state.blend > 0.001f);

    const int retro_out_w = (int)max(vk_postprocess.push.output_size[0], 1.0f);
    const int retro_out_h = (int)max(vk_postprocess.push.output_size[1], 1.0f);
    const r_retro_post_params_t retro_post = R_Retro_BuildPostParams(
        allow_world_postfx,
        vk_postprocess.retro_software &&
            vk_postprocess.retro_software->integer != 0,
        vk_postprocess.retro_software_palette
            ? vk_postprocess.retro_software_palette->integer != 0
            : true,
        vk_postprocess.retro_software_dither
            ? vk_postprocess.retro_software_dither->integer
            : R_RETRO_SOFT_DEFAULT_DITHER,
        vk_postprocess.retro_software_res_height
            ? vk_postprocess.retro_software_res_height->integer
            : R_RETRO_SOFT_DEFAULT_RES_HEIGHT,
        vk_postprocess.psx && vk_postprocess.psx->integer != 0,
        vk_postprocess.psx_dither ? vk_postprocess.psx_dither->integer
                                  : R_PSX_DEFAULT_DITHER,
        vk_postprocess.psx_res_height ? vk_postprocess.psx_res_height->integer
                                      : R_PSX_DEFAULT_RES_HEIGHT,
        vk_postprocess.n64 && vk_postprocess.n64->integer != 0,
        vk_postprocess.n64_vi_blur ? vk_postprocess.n64_vi_blur->value
                                   : R_N64_DEFAULT_VI_BLUR,
        vk_postprocess.n64_dither ? vk_postprocess.n64_dither->integer
                                  : R_N64_DEFAULT_DITHER,
        vk_postprocess.n64_res_height ? vk_postprocess.n64_res_height->integer
                                      : R_N64_DEFAULT_RES_HEIGHT,
        vk_postprocess.voodoo && vk_postprocess.voodoo->integer != 0,
        vk_postprocess.voodoo_dither ? vk_postprocess.voodoo_dither->integer
                                     : R_VOODOO_DEFAULT_DITHER,
        vk_postprocess.voodoo_filter ? vk_postprocess.voodoo_filter->value
                                     : R_VOODOO_DEFAULT_FILTER,
        vk_postprocess.voodoo_gamma ? vk_postprocess.voodoo_gamma->value
                                    : R_VOODOO_DEFAULT_GAMMA,
        vk_postprocess.voodoo_res_height
            ? vk_postprocess.voodoo_res_height->integer
            : R_VOODOO_DEFAULT_RES_HEIGHT,
        retro_out_w, retro_out_h);
    vk_postprocess.voodoo_active = retro_post.active;
    memcpy(vk_postprocess.voodoo_controls, retro_post.controls,
           sizeof(vk_postprocess.voodoo_controls));
    memcpy(vk_postprocess.voodoo2_controls, retro_post.grid,
           sizeof(vk_postprocess.voodoo2_controls));
    vk_postprocess.retro_palette_lut_active = false;
    if (retro_post.uses_palette_lut) {
        if (VK_PostProcess_EnsureRetroPaletteLut()) {
            vk_postprocess.retro_palette_lut_active = true;
            /* Palette LUT borrows binding 1 (lut_sampler) from user grading LUT. */
            vk_postprocess.push.lut_params[0] = 0.0f;
            vk_postprocess.lut_active = false;
        } else {
            /* Graceful fallback to RGB565 when palette LUT upload fails. */
            vk_postprocess.voodoo_controls[2] = 0.0f;
        }
    }

    const uint32_t scene_w = vk_postprocess.ctx &&
        vk_postprocess.ctx->scene_extent.width
        ? vk_postprocess.ctx->scene_extent.width
        : (uint32_t)max(fd ? fd->width : 1, 1);
    const uint32_t scene_h = vk_postprocess.ctx &&
        vk_postprocess.ctx->scene_extent.height
        ? vk_postprocess.ctx->scene_extent.height
        : (uint32_t)max(fd ? fd->height : 1, 1);
    const int bloom_downscale = R_Bloom_ClampDownscale(
        vk_postprocess.bloom_downscale ? vk_postprocess.bloom_downscale->integer
                                       : R_BLOOM_DEFAULT_DOWNSCALE);
    const int bloom_levels = R_Bloom_ClampLevels(
        vk_postprocess.bloom_levels ? vk_postprocess.bloom_levels->integer
                                    : R_BLOOM_DEFAULT_LEVELS);
    const float cvar_sigma = vk_postprocess.bloom_sigma
        ? Cvar_ClampValue(vk_postprocess.bloom_sigma,
                          R_BLOOM_MIN_SIGMA, R_BLOOM_MAX_SIGMA)
        : 8.0f;
    r_bloom_mip_chain_t bloom_probe;
    R_Bloom_CalcMipChain(scene_w, scene_h, bloom_downscale, bloom_levels,
                         &bloom_probe);
    vk_postprocess.bloom_pyramid =
        R_Bloom_CalcPyramidParams(cvar_sigma, bloom_probe.level_count);
    vk_postprocess.bloom_prefilter_step =
        R_Bloom_CalcPrefilterSampleStep(bloom_downscale);
    vk_postprocess.bloom_push.sizes[0] = (float)bloom_probe.width[0];
    vk_postprocess.bloom_push.sizes[1] = (float)bloom_probe.height[0];
    vk_postprocess.bloom_push.sizes[2] = 1.0f / (float)scene_w;
    vk_postprocess.bloom_push.sizes[3] = 1.0f / (float)scene_h;
    float bloom_threshold = Cvar_ClampValue(vk_postprocess.bloom_threshold, 0.0f, 10.0f);
    if (rl && RLIT_AtmosphereEnabled() && rl->atmosphere.present &&
        rl->atmosphere.has_post_process && rl->atmosphere.has_bloom_threshold &&
        (!vk_postprocess.bloom_threshold || !(vk_postprocess.bloom_threshold->flags & CVAR_MODIFIED))) {
        bloom_threshold = Q_clipf(rl->atmosphere.bloom_threshold, 0.0f, 10.0f);
    }
    vk_postprocess.bloom_push.params[0] = bloom_threshold;
    vk_postprocess.bloom_push.params[1] = Cvar_ClampValue(
        vk_postprocess.bloom_knee, 0.0f, 1.0f);
    vk_postprocess.bloom_push.params[2] = Cvar_ClampValue(
        vk_postprocess.bloom_firefly, 0.0f, 1000.0f);
    vk_postprocess.bloom_push.params[3] = vk_postprocess.bloom_prefilter_step;
    vk_postprocess.bloom_push.aux[0] = 0.0f;
    vk_postprocess.bloom_push.aux[1] = linear_pipe
        ? 1.0f
        : ((vk_postprocess.hdr_active && hdr_gamma > 1.0f) ? hdr_gamma : 1.0f);
    vk_postprocess.bloom_push.aux[2] = 0.0f;
    if (fd && fd->blendo_bloom[2] > 0.0f && !linear_pipe && !vk_postprocess.hdr_active) {
        Vector4Copy(fd->blendo_bloom, vk_postprocess.bloom_push.params);
        vk_postprocess.bloom_push.aux[2] = 1.0f;
    }
    vk_postprocess.bloom_push.aux[3] = 0.0f;
    /* In single-level mode (active levels == 1), sigma drives the full
     * separable Gaussian width normalized to scene_h; in multi-level pyramid
     * mode, extra iterations (> 1) run a compact 5-tap (sigma = 1.0) blur. */
    const float blur_sigma = (bloom_probe.level_count > 1u)
        ? 1.0f
        : R_Bloom_CalcEffectiveSigma(cvar_sigma, scene_h, bloom_downscale);
    VK_PostProcess_UpdateBlurKernel(blur_sigma);
    vk_postprocess.bloom_requested = fd &&
        !(fd->rdflags & RDF_NOWORLDMODEL) && vk_postprocess.bloom &&
        vk_postprocess.bloom->integer != 0;
    vk_postprocess.bloom_authored_emission = false;

    VK_PostProcess_RefreshCrtState();
}

void VK_PostProcess_SetBloomAuthoredEmission(bool active)
{
    vk_postprocess.bloom_authored_emission =
        vk_postprocess.bloom_requested && active;
}

static bool VK_PostProcess_BloomNeedsScratch(const r_bloom_mip_chain_t *alloc_chain)
{
    const int req_levels = R_Bloom_ClampLevels(
        vk_postprocess.bloom_levels ? vk_postprocess.bloom_levels->integer
                                    : R_BLOOM_DEFAULT_LEVELS);
    const int iterations = R_Bloom_ClampIterations(
        vk_postprocess.bloom_iterations
            ? vk_postprocess.bloom_iterations->integer : 1);
    const uint32_t active_levels = alloc_chain && alloc_chain->level_count
        ? min((uint32_t)req_levels, alloc_chain->level_count) : 1u;
    return active_levels <= 1u || iterations > 1;
}

static void VK_PostProcess_CalcTemporalHistSpec(uint32_t *out_w,
                                                uint32_t *out_h,
                                                VkFormat *out_fmt)
{
    const vk_context_t *ctx = vk_postprocess.ctx;
    const bool has_linear = (ctx && ctx->frame_count > 0 &&
                             ctx->frames[0].linear_scene_image != VK_NULL_HANDLE);
    if (has_linear) {
        *out_w = max(ctx->scene_extent.width, 1u);
        *out_h = max(ctx->scene_extent.height, 1u);
        *out_fmt = ctx->scene_format;
    } else if (ctx) {
        uint32_t w = max(ctx->swapchain.extent.width, 1u);
        uint32_t h = max(ctx->swapchain.extent.height, 1u);
        if (R_CropActive() && r_config.width > 0 && r_config.height > 0) {
            w = max(min((uint32_t)r_config.width, w), 1u);
            h = max(min((uint32_t)r_config.height, h), 1u);
        }
        *out_w = w;
        *out_h = h;
        *out_fmt = ctx->swapchain.format;
    } else {
        *out_w = 1u;
        *out_h = 1u;
        *out_fmt = VK_FORMAT_B8G8R8A8_UNORM;
    }
}

static void VK_PostProcess_GetActiveCropRect(const VkExtent2D *extent,
                                             uint32_t *out_x, uint32_t *out_y,
                                             uint32_t *out_w, uint32_t *out_h)
{
    const uint32_t cx = R_CropActive()
        ? (uint32_t)max(0, min(r_config.crop_x, (int)extent->width)) : 0u;
    const uint32_t cy = R_CropActive()
        ? (uint32_t)max(0, min(r_config.crop_y, (int)extent->height)) : 0u;
    const uint32_t cw = (R_CropActive() && r_config.width > 0)
        ? min((uint32_t)r_config.width, extent->width - cx) : extent->width;
    const uint32_t ch = (R_CropActive() && r_config.height > 0)
        ? min((uint32_t)r_config.height, extent->height - cy) : extent->height;
    if (out_x) *out_x = cx;
    if (out_y) *out_y = cy;
    if (out_w) *out_w = cw;
    if (out_h) *out_h = ch;
}

static void VK_PostProcess_MenuBlurDeclineOnce(const char *reason)
{
    if (reason && vk_postprocess.menu_blur_last_decline != reason) {
        Com_DPrintf("Vulkan menu soft focus declined: %s\n", reason);
        vk_postprocess.menu_blur_last_decline = reason;
    }
}

static bool VK_PostProcess_MenuBlurResourcesNeedUpdate(void)
{
    if (!vk_postprocess.menu_blur_requested || !vk_postprocess.ctx ||
        !vk_postprocess.ctx->presentation_scene_copy_supported ||
        !vk_postprocess.menu_blur_render_pass) {
        return false;
    }
    uint32_t cw = 0, ch = 0;
    VK_PostProcess_GetActiveCropRect(&vk_postprocess.ctx->swapchain.extent,
                                     NULL, NULL, &cw, &ch);
    r_menu_blur_plan_t plan;
    if (!R_MenuBlur_Plan(vk_postprocess.menu_blur_strength, cw, ch, &plan)) {
        return false;
    }
    const bool latched = vk_postprocess.menu_blur_alloc_failed &&
        !vk_postprocess.menu_blur_resources_dirty &&
        vk_postprocess.menu_blur_failed_w == cw &&
        vk_postprocess.menu_blur_failed_h == ch;
    if (latched) {
        return false;
    }
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    return !frame || vk_postprocess.menu_blur_resources_dirty ||
        !frame->menu_blur_src.image || !frame->menu_blur_half.image ||
        !frame->menu_blur_ping.image || !frame->menu_blur_pong.image ||
        vk_postprocess.menu_blur_src_w != cw ||
        vk_postprocess.menu_blur_src_h != ch ||
        vk_postprocess.menu_blur_half_w != plan.half_width ||
        vk_postprocess.menu_blur_half_h != plan.half_height ||
        vk_postprocess.menu_blur_level_w != plan.level_width ||
        vk_postprocess.menu_blur_level_h != plan.level_height;
}

static void VK_PostProcess_PrepareMenuBlur(void)
{
    vk_postprocess.menu_blur_active = false;
    memset(&vk_postprocess.menu_blur_plan, 0, sizeof(vk_postprocess.menu_blur_plan));
    if (!vk_postprocess.menu_blur_requested || !vk_postprocess.ctx) {
        return;
    }
    if (!vk_postprocess.ctx->presentation_scene_copy_supported) {
        VK_PostProcess_MenuBlurDeclineOnce("swapchain transfer/linear-sample unsupported");
        return;
    }
    if (!vk_postprocess.menu_blur_render_pass) {
        VK_PostProcess_MenuBlurDeclineOnce("pyramid render pass unavailable");
        return;
    }
    uint32_t cw = 0, ch = 0;
    VK_PostProcess_GetActiveCropRect(&vk_postprocess.ctx->swapchain.extent,
                                     NULL, NULL, &cw, &ch);
    r_menu_blur_plan_t plan;
    if (!R_MenuBlur_Plan(vk_postprocess.menu_blur_strength, cw, ch, &plan)) {
        return;
    }

    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!frame) {
        return;
    }

    if (VK_PostProcess_MenuBlurResourcesNeedUpdate()) {
        if (VK_PostProcess_CreateMenuBlurImages(cw, ch,
                                                plan.half_width, plan.half_height,
                                                plan.level_width, plan.level_height)) {
            vk_postprocess.menu_blur_alloc_failed = false;
        } else {
            vk_postprocess.menu_blur_alloc_failed = true;
            vk_postprocess.menu_blur_failed_w = cw;
            vk_postprocess.menu_blur_failed_h = ch;
        }
        vk_postprocess.menu_blur_resources_dirty = false;
    }

    if (!frame->menu_blur_src.view || !frame->menu_blur_half.view ||
        !frame->menu_blur_ping.view || !frame->menu_blur_pong.view ||
        vk_postprocess.menu_blur_src_w != cw ||
        vk_postprocess.menu_blur_src_h != ch) {
        VK_PostProcess_MenuBlurDeclineOnce("pyramid targets unavailable");
        return;
    }

    VK_PostProcess_EnsureMenuBlurPipelines();
    if (!vk_postprocess.menu_blur_pipeline ||
        !vk_postprocess.menu_blur_composite_pipeline) {
        VK_PostProcess_MenuBlurDeclineOnce("pipelines unavailable");
        return;
    }

    if (!frame->menu_blur_src_descriptor_set) {
        frame->menu_blur_src_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->menu_blur_src.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (!frame->menu_blur_half_descriptor_set) {
        frame->menu_blur_half_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->menu_blur_half.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (!frame->menu_blur_ping_descriptor_set) {
        frame->menu_blur_ping_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->menu_blur_ping.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (!frame->menu_blur_pong_descriptor_set) {
        frame->menu_blur_pong_descriptor_set =
            VK_UI_CreateExternalImageDescriptor(
                frame->menu_blur_pong.view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (!frame->menu_blur_src_descriptor_set ||
        !frame->menu_blur_half_descriptor_set ||
        !frame->menu_blur_ping_descriptor_set ||
        !frame->menu_blur_pong_descriptor_set) {
        VK_PostProcess_MenuBlurDeclineOnce("descriptors unavailable");
        return;
    }

    vk_postprocess.menu_blur_last_decline = NULL;
    vk_postprocess.menu_blur_plan = plan;
    vk_postprocess.menu_blur_active = true;
}

bool VK_PostProcess_NeedsSafeResourceUpdate(void)
{
    if (!vk_postprocess.initialized || !vk_postprocess.swapchain_ready) {
        return false;
    }
    const bool menu_blur_needs_update = VK_PostProcess_MenuBlurResourcesNeedUpdate();
    if (!VK_PostProcess_CurrentSceneView()) {
        return menu_blur_needs_update;
    }

    bool bloom_resources_need_rebuild = false;
    bool dof_resources_need_rebuild = false;
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (vk_postprocess.bloom_requested) {
        const int downscale = R_Bloom_ClampDownscale(
            vk_postprocess.bloom_downscale
                ? vk_postprocess.bloom_downscale->integer
                : R_BLOOM_DEFAULT_DOWNSCALE);
        r_bloom_mip_chain_t alloc_chain;
        R_Bloom_CalcMipChain(vk_postprocess.ctx->scene_extent.width,
                             vk_postprocess.ctx->scene_extent.height,
                             downscale, R_BLOOM_MAX_LEVELS, &alloc_chain);
        const bool needs_scratch = VK_PostProcess_BloomNeedsScratch(&alloc_chain);
        const bool bloom_latched = vk_postprocess.bloom_alloc_failed &&
            !vk_postprocess.bloom_resources_dirty &&
            vk_postprocess.bloom_failed_w == alloc_chain.width[0] &&
            vk_postprocess.bloom_failed_h == alloc_chain.height[0] &&
            vk_postprocess.bloom_failed_levels == alloc_chain.level_count;
        const bool need_chain = !bloom_latched &&
            (!frame || vk_postprocess.bloom_resources_dirty ||
             !frame->bloom_chain.image ||
             vk_postprocess.bloom_chain.width[0] != alloc_chain.width[0] ||
             vk_postprocess.bloom_chain.height[0] != alloc_chain.height[0] ||
             vk_postprocess.bloom_chain.level_count != alloc_chain.level_count);
        const bool need_scratch_only = !need_chain && !bloom_latched &&
            needs_scratch && !vk_postprocess.bloom_scratch_allocated &&
            !vk_postprocess.bloom_scratch_failed;
        bloom_resources_need_rebuild = need_chain || need_scratch_only;
    }
    if (vk_postprocess.dof_requested) {
        uint32_t width = 1u, height = 1u;
        R_CalcDofDownsampleExtent(vk_postprocess.ctx->scene_extent.width,
                                  vk_postprocess.ctx->scene_extent.height,
                                  NULL, &width, &height);
        const bool dof_latched = vk_postprocess.dof_alloc_failed &&
            !vk_postprocess.dof_resources_dirty &&
            vk_postprocess.dof_failed_w == width &&
            vk_postprocess.dof_failed_h == height &&
            vk_postprocess.dof_failed_sw == vk_postprocess.ctx->scene_extent.width &&
            vk_postprocess.dof_failed_sh == vk_postprocess.ctx->scene_extent.height;
        dof_resources_need_rebuild = !dof_latched &&
            (!frame || vk_postprocess.dof_resources_dirty ||
             !frame->dof_coc.image || !frame->dof_ping.image ||
             !frame->dof_pong.image || !frame->dof_scene.image ||
             vk_postprocess.dof_width != width ||
             vk_postprocess.dof_height != height ||
             vk_postprocess.dof_scene_width != vk_postprocess.ctx->scene_extent.width ||
             vk_postprocess.dof_scene_height != vk_postprocess.ctx->scene_extent.height);
    }
    uint32_t th_w = 0, th_h = 0;
    VkFormat th_fmt = VK_FORMAT_UNDEFINED;
    VK_PostProcess_CalcTemporalHistSpec(&th_w, &th_h, &th_fmt);
    const bool th_latched = vk_postprocess.temporal_hist_alloc_failed &&
        vk_postprocess.temporal_hist_failed_w == th_w &&
        vk_postprocess.temporal_hist_failed_h == th_h &&
        vk_postprocess.temporal_hist_failed_fmt == th_fmt;
    const bool temporal_hist_needs_update = vk_postprocess.temporal_hist_requested
        ? (!th_latched &&
           (!vk_postprocess.temporal_hist.image ||
            vk_postprocess.temporal_hist_width != th_w ||
            vk_postprocess.temporal_hist_height != th_h ||
            vk_postprocess.temporal_hist_format != th_fmt))
        : (vk_postprocess.temporal_hist.image != VK_NULL_HANDLE);
    return bloom_resources_need_rebuild || dof_resources_need_rebuild ||
           temporal_hist_needs_update || menu_blur_needs_update;
}

void VK_PostProcess_PrepareFrame(void)
{
    if (!vk_postprocess.initialized || !vk_postprocess.swapchain_ready) {
        return;
    }
    VK_PostProcess_PrepareMenuBlur();
    if (!VK_PostProcess_CurrentSceneView()) {
        return;
    }

    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!frame) {
        return;
    }
    if (vk_postprocess.bloom_requested) {
        const int downscale = R_Bloom_ClampDownscale(
            vk_postprocess.bloom_downscale
                ? vk_postprocess.bloom_downscale->integer
                : R_BLOOM_DEFAULT_DOWNSCALE);
        r_bloom_mip_chain_t alloc_chain;
        R_Bloom_CalcMipChain(vk_postprocess.ctx->scene_extent.width,
                             vk_postprocess.ctx->scene_extent.height,
                             downscale, R_BLOOM_MAX_LEVELS, &alloc_chain);
        const bool needs_scratch = VK_PostProcess_BloomNeedsScratch(&alloc_chain);
        const bool bloom_latched = vk_postprocess.bloom_alloc_failed &&
            !vk_postprocess.bloom_resources_dirty &&
            vk_postprocess.bloom_failed_w == alloc_chain.width[0] &&
            vk_postprocess.bloom_failed_h == alloc_chain.height[0] &&
            vk_postprocess.bloom_failed_levels == alloc_chain.level_count;
        if (!bloom_latched &&
            (vk_postprocess.bloom_resources_dirty || !frame->bloom_chain.image ||
             vk_postprocess.bloom_chain.width[0] != alloc_chain.width[0] ||
             vk_postprocess.bloom_chain.height[0] != alloc_chain.height[0] ||
             vk_postprocess.bloom_chain.level_count != alloc_chain.level_count)) {
            VK_PostProcess_DestroyAllExternalDescriptors();
            vk_postprocess.bloom_scratch_failed = false;
            if (VK_PostProcess_CreateBloomImages(&alloc_chain, needs_scratch)) {
                vk_postprocess.bloom_alloc_failed = false;
            } else {
                vk_postprocess.bloom_alloc_failed = true;
                vk_postprocess.bloom_failed_w = alloc_chain.width[0];
                vk_postprocess.bloom_failed_h = alloc_chain.height[0];
                vk_postprocess.bloom_failed_levels = alloc_chain.level_count;
            }
            vk_postprocess.descriptor_generation++;
            if (!vk_postprocess.descriptor_generation) {
                vk_postprocess.descriptor_generation = 1;
            }
            vk_postprocess.bloom_resources_dirty = false;
        } else if (!bloom_latched && needs_scratch &&
                   !vk_postprocess.bloom_scratch_allocated &&
                   !vk_postprocess.bloom_scratch_failed) {
            VK_PostProcess_DestroyAllExternalDescriptors();
            if (!VK_PostProcess_EnsureBloomScratch()) {
                vk_postprocess.bloom_scratch_failed = true;
            }
            vk_postprocess.descriptor_generation++;
            if (!vk_postprocess.descriptor_generation) {
                vk_postprocess.descriptor_generation = 1;
            }
        }
    }

    if (vk_postprocess.dof_requested) {
        uint32_t width = 1u, height = 1u;
        R_CalcDofDownsampleExtent(vk_postprocess.ctx->scene_extent.width,
                                  vk_postprocess.ctx->scene_extent.height,
                                  NULL, &width, &height);
        const bool dof_latched = vk_postprocess.dof_alloc_failed &&
            !vk_postprocess.dof_resources_dirty &&
            vk_postprocess.dof_failed_w == width &&
            vk_postprocess.dof_failed_h == height &&
            vk_postprocess.dof_failed_sw == vk_postprocess.ctx->scene_extent.width &&
            vk_postprocess.dof_failed_sh == vk_postprocess.ctx->scene_extent.height;
        if (!dof_latched &&
            (vk_postprocess.dof_resources_dirty || !frame->dof_coc.image ||
             !frame->dof_ping.image || !frame->dof_pong.image ||
             !frame->dof_scene.image ||
             vk_postprocess.dof_width != width ||
             vk_postprocess.dof_height != height ||
             vk_postprocess.dof_scene_width != vk_postprocess.ctx->scene_extent.width ||
             vk_postprocess.dof_scene_height != vk_postprocess.ctx->scene_extent.height)) {
            VK_PostProcess_DestroyAllExternalDescriptors();
            vk_postprocess.dof_supported =
                VK_PostProcess_CreateDofImages(width, height);
            if (vk_postprocess.dof_supported) {
                vk_postprocess.dof_alloc_failed = false;
            } else {
                vk_postprocess.dof_alloc_failed = true;
                vk_postprocess.dof_failed_w = width;
                vk_postprocess.dof_failed_h = height;
                vk_postprocess.dof_failed_sw = vk_postprocess.ctx->scene_extent.width;
                vk_postprocess.dof_failed_sh = vk_postprocess.ctx->scene_extent.height;
            }
            vk_postprocess.descriptor_generation++;
            if (!vk_postprocess.descriptor_generation) {
                vk_postprocess.descriptor_generation = 1;
            }
            vk_postprocess.dof_resources_dirty = false;
        }
    }

    float bloom_intensity = Cvar_ClampValue(
        vk_postprocess.bloom_intensity, 0.0f, 10.0f);
    const bsp_t *rl_bsp_bi = VK_World_GetBsp();
    const bsp_relight_t *rl_bi = rl_bsp_bi ? rl_bsp_bi->relight : NULL;
    if (rl_bi && RLIT_AtmosphereEnabled() && rl_bi->atmosphere.present &&
        rl_bi->atmosphere.has_post_process && rl_bi->atmosphere.has_bloom_intensity &&
        (!vk_postprocess.bloom_intensity || !(vk_postprocess.bloom_intensity->flags & CVAR_MODIFIED))) {
        bloom_intensity = Q_clipf(rl_bi->atmosphere.bloom_intensity, 0.0f, 10.0f);
    }
    vk_postprocess.bloom_active = vk_postprocess.bloom_requested &&
        vk_postprocess.bloom_supported && frame->bloom_chain.image != VK_NULL_HANDLE;
    vk_postprocess.show_bloom_active = vk_postprocess.bloom_active &&
        vk_postprocess.show_bloom && vk_postprocess.show_bloom->integer != 0 &&
        frame->bloom_chain.level_views[0] != VK_NULL_HANDLE;
    vk_postprocess.bloom_passes_active = vk_postprocess.bloom_active &&
        (bloom_intensity > 0.0f || vk_postprocess.show_bloom_active);
    if (vk_postprocess.bloom_passes_active) {
        VK_PostProcess_EnsureBloomPipelines();
    }
    vk_postprocess.bloom_active_levels = vk_postprocess.bloom_active
        ? VK_PostProcess_ActiveBloomLevels() : 0u;
    vk_postprocess.bloom_push.aux[0] = vk_postprocess.bloom_passes_active &&
        vk_postprocess.bloom_authored_emission &&
        VK_PostProcess_CurrentBloomEmissionView() != VK_NULL_HANDLE ? 1.0f : 0.0f;
    vk_postprocess.push.bloom_final[0] = vk_postprocess.bloom_active
        ? bloom_intensity : 0.0f;
    vk_postprocess.push.bloom_final[1] = vk_postprocess.bloom_active
        ? Cvar_ClampValue(vk_postprocess.bloom_scene_saturation, 0.0f, 4.0f)
        : 1.0f;
    vk_postprocess.push.bloom_final[2] = vk_postprocess.bloom_active
        ? Cvar_ClampValue(vk_postprocess.bloom_saturation, 0.0f, 4.0f)
        : 1.0f;
    vk_postprocess.push.bloom_final[3] = vk_postprocess.show_bloom_active
        ? -2.0f : (float)vk_postprocess.bloom_active_levels;
    vk_postprocess.dof_active = vk_postprocess.dof_requested &&
        vk_postprocess.dof_supported && frame->dof_coc.image &&
        frame->dof_ping.image && frame->dof_pong.image &&
        frame->dof_scene.image &&
        VK_PostProcess_CurrentDepthView() != VK_NULL_HANDLE;
    if (vk_postprocess.dof_active) {
        VK_PostProcess_EnsureDofPipelines();
    }
    if (vk_postprocess.temporal_hist_requested) {
        uint32_t th_w = 0, th_h = 0;
        VkFormat th_fmt = VK_FORMAT_UNDEFINED;
        VK_PostProcess_CalcTemporalHistSpec(&th_w, &th_h, &th_fmt);
        const bool th_latched = vk_postprocess.temporal_hist_alloc_failed &&
            vk_postprocess.temporal_hist_failed_w == th_w &&
            vk_postprocess.temporal_hist_failed_h == th_h &&
            vk_postprocess.temporal_hist_failed_fmt == th_fmt;
        if (!th_latched &&
            (!vk_postprocess.temporal_hist.image ||
             vk_postprocess.temporal_hist_width != th_w ||
             vk_postprocess.temporal_hist_height != th_h ||
             vk_postprocess.temporal_hist_format != th_fmt)) {
            VK_PostProcess_DestroyAllExternalDescriptors();
            if (VK_PostProcess_CreateTemporalHistImage(th_w, th_h, th_fmt)) {
                vk_postprocess.temporal_hist_alloc_failed = false;
            } else {
                vk_postprocess.temporal_hist_alloc_failed = true;
                vk_postprocess.temporal_hist_failed_w = th_w;
                vk_postprocess.temporal_hist_failed_h = th_h;
                vk_postprocess.temporal_hist_failed_fmt = th_fmt;
            }
            vk_postprocess.descriptor_generation++;
            if (!vk_postprocess.descriptor_generation) {
                vk_postprocess.descriptor_generation = 1;
            }
        }
    } else {
        vk_postprocess.temporal_hist_alloc_failed = false;
        if (vk_postprocess.temporal_hist.image) {
            VK_PostProcess_DestroyAllExternalDescriptors();
            VK_PostProcess_DestroyTemporalHistImage();
            R_TAA_ResetHistory(&vk_postprocess.taa_state);
            vk_postprocess.descriptor_generation++;
            if (!vk_postprocess.descriptor_generation) {
                vk_postprocess.descriptor_generation = 1;
            }
        }
    }

    const bool has_depth_view =
        VK_PostProcess_CurrentDepthView() != VK_NULL_HANDLE;
    const bool rt_replaces_lighting = VK_RT_IsLightingActive() || VK_RT_WillReplaceLighting();
    const bool rt_replaces_ssr = VK_RT_IsActive() || VK_RT_WillBeActive();
    vk_postprocess.ssao_active = vk_postprocess.ssao_requested && has_depth_view && !rt_replaces_lighting;
    vk_postprocess.contact_active = vk_postprocess.contact_requested && has_depth_view && !rt_replaces_lighting;
    vk_postprocess.ssr_active = vk_postprocess.ssr_requested && has_depth_view && !rt_replaces_ssr;
    vk_postprocess.taa_active = vk_postprocess.taa_requested && has_depth_view;
    vk_postprocess.motion_blur_depth_active =
        vk_postprocess.motion_blur_requested && has_depth_view;
    if (!has_depth_view) {
        vk_postprocess.motion_blur_controls[3] = 0.0f;
    }
    const bool hist_usable = vk_postprocess.temporal_hist_valid &&
                             vk_postprocess.temporal_hist.view != VK_NULL_HANDLE &&
                             !vk_postprocess.taa_params.reset_history;
    vk_postprocess.r14_ssr_controls[0] = vk_postprocess.ssr_active
        ? (float)vk_postprocess.ssr_effective_mode : 0.0f;
    vk_postprocess.r14_ssr_controls[3] =
        (vk_postprocess.ssr_active && vk_postprocess.ssr_effective_mode >= 2 && hist_usable)
            ? 1.0f : 0.0f;
    vk_postprocess.r19_taa_controls[0] = vk_postprocess.taa_active ? 1.0f : 0.0f;
    vk_postprocess.r19_taa_controls[1] = (vk_postprocess.taa_active && hist_usable) ? 1.0f : 0.0f;
    const uint64_t hist_bpp =
        (vk_postprocess.temporal_hist_format == VK_FORMAT_R16G16B16A16_SFLOAT) ? 8ULL : 4ULL;
    const uint64_t hist_vram = vk_postprocess.temporal_hist.image
        ? (uint64_t)vk_postprocess.temporal_hist_width *
          (uint64_t)vk_postprocess.temporal_hist_height * hist_bpp : 0ULL;
    r_ssr_stats_t ssr_st = {
        .ssr_mode = VK_RT_IsReflectionsOnlyActive()
            ? R_SSR_MODE_RT
            : (vk_postprocess.ssr_active ? vk_postprocess.ssr_effective_mode : 0),
        .contact_shadows = vk_postprocess.contact_active,
        .target_width = vk_postprocess.ssr_active ? vk_postprocess.ctx->scene_extent.width : 0u,
        .target_height = vk_postprocess.ssr_active ? vk_postprocess.ctx->scene_extent.height : 0u,
        .vram_bytes = (vk_postprocess.ssr_active && vk_postprocess.ssr_effective_mode >= 2 &&
                       !vk_postprocess.taa_active) ? hist_vram : 0ULL,
        .gpu_ms = 0.0f,
    };
    R_SSR_SetRuntimeStats(&ssr_st);
    r_taa_stats_t taa_st = {
        .active = vk_postprocess.taa_active,
        .cas_active = vk_postprocess.cas_active,
        .scene_w = vk_postprocess.taa_active ? vk_postprocess.ctx->scene_extent.width : 0u,
        .scene_h = vk_postprocess.taa_active ? vk_postprocess.ctx->scene_extent.height : 0u,
        .vram_bytes = vk_postprocess.taa_active ? hist_vram : 0ULL,
        .resets = vk_postprocess.taa_state.reset_count,
        .gpu_ms = 0.0f,
    };
    R_TAA_SetRuntimeStats(&taa_st);
    vk_postprocess.vol_active = vk_postprocess.vol_requested &&
        VK_Volumetrics_IsActive() &&
        VK_PostProcess_CurrentDepthView() != VK_NULL_HANDLE;
    VK_Volumetrics_FillUniforms(vk_postprocess.vol_controls,
                                vk_postprocess.vol2_controls);
    if (!vk_postprocess.vol_active) {
        memset(vk_postprocess.vol_controls, 0, sizeof(vk_postprocess.vol_controls));
        memset(vk_postprocess.vol2_controls, 0, sizeof(vk_postprocess.vol2_controls));
    }
    VK_Shadow_SetVolumetrics(vk_postprocess.vol_controls,
                             vk_postprocess.vol2_controls,
                             vk_postprocess.vol_znear, vk_postprocess.vol_zfar,
                             vk_postprocess.vol_scene_w, vk_postprocess.vol_scene_h);
    if (frame->blur_kernel_mapped) {
        vk_postprocess_blur_kernel_t *km = frame->blur_kernel_mapped;
        if (!vk_postprocess.ssao_active) {
            km->ssao[0] = 0.0f;
        }
        if (!vk_postprocess.contact_active) {
            km->r14_contact[3] = 0.0f;
        }
        memcpy(km->r14_ssr, vk_postprocess.r14_ssr_controls, sizeof(km->r14_ssr));
        memcpy(km->r19_taa, vk_postprocess.r19_taa_controls, sizeof(km->r19_taa));
        memcpy(km->r19_reproj, vk_postprocess.r19_reproj_controls, sizeof(km->r19_reproj));
        Vector4Copy(vk_postprocess.uw_state.inscatter, km->uw_inscatter);
        memcpy(km->motion_blur, vk_postprocess.motion_blur_controls, sizeof(km->motion_blur));
        memcpy(km->vol, vk_postprocess.vol_controls, sizeof(km->vol));
        memcpy(km->vol2, vk_postprocess.vol2_controls, sizeof(km->vol2));
    }
    VK_PostProcess_UpdateExternalDescriptors();
}

static void VK_PostProcess_ImageBarrier(VkCommandBuffer cmd, VkImage image,
                                        VkImageLayout old_layout,
                                        VkImageLayout new_layout,
                                        VkAccessFlags src_access,
                                        VkAccessFlags dst_access,
                                        VkPipelineStageFlags src_stage,
                                        VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier = {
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
            .levelCount = 1,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL,
                         1, &barrier);
}

static void VK_PostProcess_ImageBarrierRange(
    VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
    VkImageLayout new_layout, VkAccessFlags src_access,
    VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
    VkPipelineStageFlags dst_stage, uint32_t base_mip_level,
    uint32_t level_count)
{
    if (!level_count) {
        return;
    }
    VkImageMemoryBarrier barrier = {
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
            .baseMipLevel = base_mip_level,
            .levelCount = level_count,
            .layerCount = 1,
        },
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL,
                         1, &barrier);
}

static uint32_t VK_PostProcess_ActiveBloomLevels(void)
{
    if (vk_postprocess.bloom_chain.level_count <= 1u) {
        return 1u;
    }
    return min((uint32_t)R_Bloom_ClampLevels(
                   vk_postprocess.bloom_levels
                       ? vk_postprocess.bloom_levels->integer
                       : R_BLOOM_DEFAULT_LEVELS),
               vk_postprocess.bloom_chain.level_count);
}

static void VK_PostProcess_RecordBloomChainLevelPass(
    VkCommandBuffer cmd, vk_postprocess_frame_resources_t *frame,
    uint32_t dst_level, VkRenderPass render_pass, VkPipeline pipeline,
    VkDescriptorSet descriptor_set, bool load_existing,
    const vk_postprocess_bloom_push_t *push)
{
    if (!cmd || !frame || !frame->bloom_chain.image ||
        dst_level >= frame->bloom_chain.mip_levels ||
        !frame->bloom_chain.level_framebuffers[dst_level] ||
        !render_pass || !pipeline || !descriptor_set || !push ||
        !frame->blur_kernel_descriptor_set) {
        return;
    }

    const uint32_t width = vk_postprocess.bloom_chain.width[dst_level];
    const uint32_t height = vk_postprocess.bloom_chain.height[dst_level];
    if (!width || !height) {
        return;
    }

    const bool initialized = frame->bloom_chain.level_initialized[dst_level];
    if (load_existing && initialized) {
        VK_PostProcess_ImageBarrierRange(
            cmd, frame->bloom_chain.image,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            dst_level, 1);
    } else {
        VK_PostProcess_ImageBarrierRange(
            cmd, frame->bloom_chain.image,
            initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                        : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                        : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            dst_level, 1);
    }

    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = render_pass,
        .framebuffer = frame->bloom_chain.level_framebuffers[dst_level],
        .renderArea = {
            .extent = { width, height },
        },
    };
    VkViewport viewport = {
        .x = 0.0f,
        .y = (float)height,
        .width = (float)width,
        .height = -(float)height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .extent = { width, height },
    };
    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    VkDescriptorSet descriptor_sets[] = {
        descriptor_set,
        frame->blur_kernel_descriptor_set,
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.pipeline_layout, 0,
                            q_countof(descriptor_sets), descriptor_sets,
                            0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(*push), push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
    vkCmdEndRenderPass(cmd);
    frame->bloom_chain.level_initialized[dst_level] = true;
}

static void VK_PostProcess_RecordBloomScratchPass(
    VkCommandBuffer cmd, vk_postprocess_frame_resources_t *frame,
    VkPipeline pipeline, VkDescriptorSet descriptor_set,
    const vk_postprocess_bloom_push_t *push)
{
    vk_postprocess_bloom_image_t *target = frame ? &frame->bloom_scratch : NULL;
    const uint32_t width = vk_postprocess.bloom_chain.width[0];
    const uint32_t height = vk_postprocess.bloom_chain.height[0];
    if (!cmd || !target || !target->image || !target->framebuffer ||
        !vk_postprocess.bloom_render_pass || !pipeline || !descriptor_set ||
        !push || !frame->blur_kernel_descriptor_set || !width || !height) {
        return;
    }

    VK_PostProcess_ImageBarrier(
        cmd, target->image,
        target->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                            : VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        target->initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        target->initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = vk_postprocess.bloom_render_pass,
        .framebuffer = target->framebuffer,
        .renderArea = {
            .extent = { width, height },
        },
    };
    VkViewport viewport = {
        .x = 0.0f,
        .y = (float)height,
        .width = (float)width,
        .height = -(float)height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .extent = { width, height },
    };
    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    VkDescriptorSet descriptor_sets[] = {
        descriptor_set,
        frame->blur_kernel_descriptor_set,
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.pipeline_layout, 0,
                            q_countof(descriptor_sets), descriptor_sets,
                            0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(*push), push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
    vkCmdEndRenderPass(cmd);
    target->initialized = true;
}

void VK_PostProcess_RecordBloom(VkCommandBuffer cmd)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!VK_PostProcess_UsesBloom() || !cmd || !frame ||
        !frame->bloom_scene_descriptor_set ||
        !frame->bloom_level_descriptor_sets[0]) {
        return;
    }

    const r_bloom_mip_chain_t *chain = &vk_postprocess.bloom_chain;
    const uint32_t active_levels = min(max(vk_postprocess.bloom_active_levels, 1u),
                                       frame->bloom_chain.mip_levels);
    const int iterations = R_Bloom_ClampIterations(
        vk_postprocess.bloom_iterations
            ? vk_postprocess.bloom_iterations->integer : 1);
    const uint32_t scene_w = vk_postprocess.ctx &&
        vk_postprocess.ctx->scene_extent.width
        ? vk_postprocess.ctx->scene_extent.width : 1u;
    const uint32_t scene_h = vk_postprocess.ctx &&
        vk_postprocess.ctx->scene_extent.height
        ? vk_postprocess.ctx->scene_extent.height : 1u;

    // Pass 1: 13-tap Karis-weighted soft-knee prefilter (+ optional authored
    // emission downsample) into bloom mip 0.
    vk_postprocess_bloom_push_t prefilter_push = vk_postprocess.bloom_push;
    prefilter_push.sizes[0] = (float)chain->width[0];
    prefilter_push.sizes[1] = (float)chain->height[0];
    prefilter_push.sizes[2] = 1.0f / (float)scene_w;
    prefilter_push.sizes[3] = 1.0f / (float)scene_h;
    VK_PostProcess_RecordBloomChainLevelPass(
        cmd, frame, 0, vk_postprocess.bloom_render_pass,
        vk_postprocess.bloom_prefilter_pipeline,
        frame->bloom_scene_descriptor_set, false, &prefilter_push);
    if (prefilter_push.aux[2] > 0.5f)
        return;

    if (active_levels > 1u) {
        // Pass 2: Progressive 13-tap Jimenez downsample (mip 0 -> N-1).
        for (uint32_t level = 1; level < active_levels; ++level) {
            vk_postprocess_bloom_push_t down_push = {
                .sizes = {
                    (float)chain->width[level],
                    (float)chain->height[level],
                    1.0f / (float)chain->width[level - 1u],
                    1.0f / (float)chain->height[level - 1u],
                },
            };
            VK_PostProcess_RecordBloomChainLevelPass(
                cmd, frame, level, vk_postprocess.bloom_render_pass,
                vk_postprocess.bloom_downsample_pipeline,
                frame->bloom_level_descriptor_sets[level - 1u], false,
                &down_push);
        }

        // Pass 3: Progressive 9-tap isotropic tent upsample with hardware
        // convex blend (mip N-1 -> 0).
        for (int level = (int)active_levels - 2; level >= 0; --level) {
            vk_postprocess_bloom_push_t up_push = {
                .sizes = {
                    (float)chain->width[level],
                    (float)chain->height[level],
                    1.0f / (float)chain->width[level + 1],
                    1.0f / (float)chain->height[level + 1],
                },
                .params = {
                    vk_postprocess.bloom_pyramid.tent_radius,
                    vk_postprocess.bloom_pyramid.upsample_alpha[level],
                    0.0f,
                    0.0f,
                },
            };
            VK_PostProcess_RecordBloomChainLevelPass(
                cmd, frame, (uint32_t)level,
                vk_postprocess.bloom_upsample_render_pass,
                vk_postprocess.bloom_upsample_pipeline,
                frame->bloom_level_descriptor_sets[level + 1], true, &up_push);
        }

        // Optional extra refinement blur iterations on mip 0 when
        // vk_bloom_iterations > 1.
        if (iterations > 1 && frame->bloom_scratch.image &&
            frame->bloom_scratch_descriptor_set) {
            vk_postprocess_bloom_push_t blur_push = {
                .sizes = {
                    (float)chain->width[0],
                    (float)chain->height[0],
                    1.0f / (float)chain->width[0],
                    1.0f / (float)chain->height[0],
                },
                .params = {
                    (float)max(frame->blur_kernel_tap_count, 1),
                    0.0f, 0.0f, 0.0f,
                },
            };
            for (int iter = 1; iter < iterations; ++iter) {
                VK_PostProcess_RecordBloomScratchPass(
                    cmd, frame, vk_postprocess.bloom_blur_x_pipeline,
                    frame->bloom_level_descriptor_sets[0], &blur_push);
                VK_PostProcess_RecordBloomChainLevelPass(
                    cmd, frame, 0, vk_postprocess.bloom_render_pass,
                    vk_postprocess.bloom_blur_y_pipeline,
                    frame->bloom_scratch_descriptor_set, false, &blur_push);
            }
        }
    } else if (frame->bloom_scratch.image &&
               frame->bloom_scratch_descriptor_set) {
        // Single-level mode (vk_bloom_levels 1): symmetric separable Gaussian.
        vk_postprocess_bloom_push_t blur_push = {
            .sizes = {
                (float)chain->width[0],
                (float)chain->height[0],
                1.0f / (float)chain->width[0],
                1.0f / (float)chain->height[0],
            },
            .params = {
                (float)max(frame->blur_kernel_tap_count, 1),
                0.0f, 0.0f, 0.0f,
            },
        };
        for (int iter = 0; iter < iterations; ++iter) {
            VK_PostProcess_RecordBloomScratchPass(
                cmd, frame, vk_postprocess.bloom_blur_x_pipeline,
                frame->bloom_level_descriptor_sets[0], &blur_push);
            VK_PostProcess_RecordBloomChainLevelPass(
                cmd, frame, 0, vk_postprocess.bloom_render_pass,
                vk_postprocess.bloom_blur_y_pipeline,
                frame->bloom_scratch_descriptor_set, false, &blur_push);
        }
    }
}

void VK_PostProcess_RecordAutoExposure(VkCommandBuffer cmd)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!vk_postprocess.hdr_auto_active || !cmd || !frame ||
        !frame->auto_exposure_scene_descriptor_set ||
        !frame->auto_exposure_descriptor_sets[0] ||
        !frame->auto_exposure_descriptor_sets[1] ||
        !frame->blur_kernel_descriptor_set ||
        !frame->auto_exposure_kernel_descriptor_sets[0] ||
        !frame->auto_exposure_kernel_descriptor_sets[1] ||
        !vk_postprocess.auto_exposure_luma.framebuffer ||
        !vk_postprocess.auto_exposure_pipeline ||
        !vk_postprocess.auto_exposure_sampler) {
        return;
    }

    if (!vk_postprocess.auto_exposure_images_initialized) {
        const VkClearColorValue identity = { .float32 = { 1.0f, 1.0f, 1.0f, 1.0f } };
        for (uint32_t i = 0; i < q_countof(vk_postprocess.auto_exposure); ++i) {
            vk_postprocess_bloom_image_t *image = &vk_postprocess.auto_exposure[i];
            VK_PostProcess_ImageBarrier(
                cmd, image->image, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkImageSubresourceRange range = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            };
            vkCmdClearColorImage(cmd, image->image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &identity, 1, &range);
            VK_PostProcess_ImageBarrier(
                cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }
        vk_postprocess.auto_exposure_images_initialized = true;
    }

    const uint32_t prev_index = vk_postprocess.auto_exposure_index;
    const uint32_t target_index = 1 - prev_index;
    vk_postprocess_bloom_image_t *luma = &vk_postprocess.auto_exposure_luma;
    vk_postprocess_bloom_image_t *target =
        &vk_postprocess.auto_exposure[target_index];
    VkDescriptorSet prev_kernel_set =
        frame->auto_exposure_kernel_descriptor_sets[prev_index];

    // Pass 1: 16x16 linear-light log-luminance reduction directly from mip 0.
    VK_PostProcess_ImageBarrier(
        cmd, luma->image,
        luma->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                          : VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        luma->initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        luma->initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                          : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkViewport luma_viewport = { .width = 16.0f, .height = 16.0f,
                                 .minDepth = 0.0f, .maxDepth = 1.0f };
    VkRect2D luma_scissor = { .extent = { 16, 16 } };
    VkRenderPassBeginInfo luma_render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = vk_postprocess.working_render_pass,
        .framebuffer = luma->framebuffer,
        .renderArea = { .extent = { 16, 16 } },
    };
    vkCmdBeginRenderPass(cmd, &luma_render_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_postprocess.auto_exposure_pipeline);
    vkCmdSetViewport(cmd, 0, 1, &luma_viewport);
    vkCmdSetScissor(cmd, 0, 1, &luma_scissor);
    VkDescriptorSet luma_descriptor_sets[] = {
        frame->auto_exposure_scene_descriptor_set,
        prev_kernel_set,
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.pipeline_layout, 0,
                            q_countof(luma_descriptor_sets),
                            luma_descriptor_sets, 0, NULL);
    vk_postprocess_push_t push = vk_postprocess.push;
    push.bloom_final[3] = -3.0f;
    vkCmdPushConstants(cmd, vk_postprocess.pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    luma->initialized = true;

    // Pass 2: 1x1 temporal adaptation averaging the 16x16 linear log-luma map.
    VK_PostProcess_ImageBarrier(
        cmd, target->image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkViewport viewport = { .width = 1.0f, .height = 1.0f,
                            .minDepth = 0.0f, .maxDepth = 1.0f };
    VkRect2D scissor = { .extent = { 1, 1 } };
    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = vk_postprocess.working_render_pass,
        .framebuffer = target->framebuffer,
        .renderArea = { .extent = { 1, 1 } },
    };
    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_postprocess.auto_exposure_pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    VkDescriptorSet descriptor_sets[] = {
        frame->auto_exposure_descriptor_sets[prev_index],
        prev_kernel_set,
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.pipeline_layout, 0,
                            q_countof(descriptor_sets), descriptor_sets,
                            0, NULL);
    push.bloom_final[3] = -1.0f;
    vkCmdPushConstants(cmd, vk_postprocess.pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
    if (!vk_postprocess.auto_exposure_valid && frame->blur_kernel_mapped) {
        ((vk_postprocess_blur_kernel_t *)frame->blur_kernel_mapped)
            ->auto_exposure[3] = 1.0f;
    }
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    vk_postprocess.auto_exposure_index = target_index;
    vk_postprocess.auto_exposure_valid = true;
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 6, 0);
}

static void VK_PostProcess_RecordDofPass(
    VkCommandBuffer cmd, vk_postprocess_bloom_image_t *target,
    VkRenderPass render_pass, VkPipeline pipeline,
    VkDescriptorSet descriptor_set, uint32_t width, uint32_t height,
    int pass_index)
{
    if (!cmd || !target || !target->image || !target->framebuffer ||
        !render_pass || !pipeline || !descriptor_set || !width || !height) {
        return;
    }

    VK_PostProcess_ImageBarrier(
        cmd, target->image,
        target->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                            : VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        target->initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        target->initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = render_pass,
        .framebuffer = target->framebuffer,
        .renderArea = {
            .extent = { width, height },
        },
    };
    VkViewport viewport = {
        .x = 0.0f,
        .y = (float)height,
        .width = (float)width,
        .height = -(float)height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .extent = { width, height },
    };
    vk_postprocess_dof_push_t push = vk_postprocess.dof_push;
    push.pass_info[0] = (float)pass_index;

    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.pipeline_layout, 0, 1,
                            &descriptor_set, 0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
    vkCmdEndRenderPass(cmd);
    target->initialized = true;
}

void VK_PostProcess_RecordDof(VkCommandBuffer cmd)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!vk_postprocess.dof_active || !cmd || !frame || !vk_postprocess.ctx ||
        !frame->dof_coc_descriptor_set || !frame->dof_down_descriptor_set ||
        !frame->dof_ping_descriptor_set || !frame->dof_pong_descriptor_set ||
        !frame->dof_composite_descriptor_set) {
        return;
    }

    const uint32_t scene_w = vk_postprocess.ctx->scene_extent.width;
    const uint32_t scene_h = vk_postprocess.ctx->scene_extent.height;
    const uint32_t down_w = vk_postprocess.dof_width;
    const uint32_t down_h = vk_postprocess.dof_height;

    // Pass 1: Full-res Circle of Confusion (R16F) from scene depth.
    VK_PostProcess_RecordDofPass(
        cmd, &frame->dof_coc, vk_postprocess.dof_coc_render_pass,
        vk_postprocess.dof_coc_pipeline, frame->dof_coc_descriptor_set,
        scene_w, scene_h, 0);

    // Pass 2: Downsample scene color + dominant signed CoC (RGBA16F).
    VK_PostProcess_RecordDofPass(
        cmd, &frame->dof_ping, vk_postprocess.dof_half_render_pass,
        vk_postprocess.dof_half_pipeline, frame->dof_down_descriptor_set,
        down_w, down_h, 1);

    // Pass 3: 22-tap bokeh disc gather (RGBA16F).
    VK_PostProcess_RecordDofPass(
        cmd, &frame->dof_pong, vk_postprocess.dof_half_render_pass,
        vk_postprocess.dof_half_pipeline, frame->dof_ping_descriptor_set,
        down_w, down_h, 2);

    // Pass 4: 4-tap tent filter (RGBA16F).
    VK_PostProcess_RecordDofPass(
        cmd, &frame->dof_ping, vk_postprocess.dof_half_render_pass,
        vk_postprocess.dof_half_pipeline, frame->dof_pong_descriptor_set,
        down_w, down_h, 3);

    // Pass 5: Full-res combine with scene color and CoC before UI compositing.
    VK_PostProcess_RecordDofPass(
        cmd, &frame->dof_scene, vk_postprocess.working_render_pass,
        vk_postprocess.dof_pipeline, frame->dof_composite_descriptor_set,
        scene_w, scene_h, 4);
}

bool VK_PostProcess_UsesCompositePass(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        ((VK_PostProcess_CurrentFrameResources() &&
          vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame]
              .linear_scene_copy_view) ||
         vk_postprocess.waterwarp_active || vk_postprocess.color_active ||
         vk_postprocess.split_active || vk_postprocess.lut_active ||
         vk_postprocess.hdr_active || vk_postprocess.display_gamma_active ||
         vk_postprocess.bloom_active || vk_postprocess.dof_active ||
         vk_postprocess.ssao_active || vk_postprocess.contact_active ||
         vk_postprocess.ssr_active || vk_postprocess.taa_active ||
         vk_postprocess.cas_active || vk_postprocess.scotopic_active ||
         vk_postprocess.vol_active ||
         vk_postprocess.voodoo_active || vk_postprocess.present_fx_active) &&
        vk_postprocess.final_pipeline;
}

bool VK_PostProcess_AllowsScaledSceneBlit(void)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        frame && vk_postprocess.ctx &&
        VK_PostProcess_UsesCompositePass() &&
        vk_postprocess.ctx->frames[vk_postprocess.ctx->current_frame]
            .linear_scene_copy_view &&
        !vk_postprocess.waterwarp_active && !vk_postprocess.color_active &&
        !vk_postprocess.split_active && !vk_postprocess.lut_active &&
        !vk_postprocess.hdr_active && !vk_postprocess.display_gamma_active &&
        !vk_postprocess.bloom_active && !vk_postprocess.dof_active &&
        !vk_postprocess.ssao_active && !vk_postprocess.contact_active &&
        !vk_postprocess.ssr_active && !vk_postprocess.taa_active &&
        !vk_postprocess.cas_active && !vk_postprocess.scotopic_active &&
        !vk_postprocess.vol_active &&
        !vk_postprocess.voodoo_active && !vk_postprocess.present_fx_active;
}

bool VK_PostProcess_UsesBloom(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.bloom_passes_active &&
        vk_postprocess.bloom_prefilter_pipeline &&
        vk_postprocess.bloom_downsample_pipeline &&
        vk_postprocess.bloom_upsample_pipeline &&
        vk_postprocess.bloom_blur_x_pipeline &&
        vk_postprocess.bloom_blur_y_pipeline;
}

bool VK_PostProcess_UsesBloomEmission(void)
{
    return VK_PostProcess_UsesBloom() && vk_postprocess.bloom_authored_emission;
}

bool VK_PostProcess_UsesAutoExposure(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.hdr_auto_active &&
        vk_postprocess.auto_exposure_pipeline;
}

bool VK_PostProcess_UsesHdr(void)
{
    return vk_postprocess.initialized && vk_postprocess.hdr_active;
}

bool VK_PostProcess_RequiresSceneCopy(void)
{
    if (!vk_postprocess.initialized || !vk_postprocess.swapchain_ready) {
        return false;
    }
    if (vk_postprocess.ctx && vk_postprocess.ctx->direct_scene_sample_active) {
        return false;
    }
    return VK_PostProcess_UsesAutoExposure() || vk_postprocess.bloom_active ||
        vk_postprocess.dof_active || vk_postprocess.lut_active ||
        vk_postprocess.retro_palette_lut_active;
}

bool VK_PostProcess_UsesCrtPass(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.crt_active && vk_postprocess.crt_pipeline &&
        vk_postprocess.crt_pipeline_layout;
}

bool VK_PostProcess_UsesDisplayHistory(void)
{
    return VK_PostProcess_UsesCrtPass() && vk_postprocess.display_history_active;
}

bool VK_PostProcess_UsesFinalPass(void)
{
    return VK_PostProcess_UsesCompositePass() || VK_PostProcess_UsesCrtPass();
}

bool VK_PostProcess_UsesDof(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.dof_active && vk_postprocess.dof_coc_pipeline &&
        vk_postprocess.dof_half_pipeline && vk_postprocess.dof_pipeline;
}

bool VK_PostProcess_UsesSsao(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.ssao_active && vk_postprocess.final_pipeline;
}

bool VK_PostProcess_UsesContactShadows(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.contact_active && vk_postprocess.final_pipeline;
}

bool VK_PostProcess_UsesSsr(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.ssr_active && vk_postprocess.final_pipeline;
}

bool VK_PostProcess_UsesTaa(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.taa_active && vk_postprocess.final_pipeline;
}

void VK_PostProcess_GetActiveTaaJitter(float *out_x, float *out_y)
{
    if (out_x) *out_x = 0.0f;
    if (out_y) *out_y = 0.0f;
    if (!vk_postprocess.initialized || !vk_postprocess.swapchain_ready ||
        !vk_postprocess.taa_requested || !vk_postprocess.final_pipeline ||
        VK_PostProcess_CurrentDepthView() == VK_NULL_HANDLE) {
        return;
    }
    if (out_x) *out_x = vk_postprocess.taa_params.jitter_ndc_x;
    if (out_y) *out_y = vk_postprocess.taa_params.jitter_ndc_y;
}

bool VK_PostProcess_UsesMotionBlur(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.motion_blur_depth_active && vk_postprocess.final_pipeline;
}

bool VK_PostProcess_UsesTemporalHistory(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.temporal_hist_requested &&
        vk_postprocess.temporal_hist.image != VK_NULL_HANDLE;
}

void VK_PostProcess_RecordTemporalHistoryCopy(VkCommandBuffer cmd,
                                              VkImage src_image,
                                              VkExtent2D src_extent)
{
    if (!cmd || !src_image || !VK_PostProcess_UsesTemporalHistory() ||
        !src_extent.width || !src_extent.height ||
        !vk_postprocess.temporal_hist_width || !vk_postprocess.temporal_hist_height) {
        return;
    }

    if (src_extent.width != vk_postprocess.temporal_hist_width ||
        src_extent.height != vk_postprocess.temporal_hist_height) {
        return;
    }
    VkImage dst_image = vk_postprocess.temporal_hist.image;
    const VkImageLayout dst_old = vk_postprocess.temporal_hist.initialized
        ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageMemoryBarrier pre[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = src_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = vk_postprocess.temporal_hist.initialized
                ? VK_ACCESS_SHADER_READ_BIT : 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = dst_old,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = dst_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 2, pre);

    VkImageCopy region = {
        .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .srcOffset = { 0, 0, 0 },
        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .dstOffset = { 0, 0, 0 },
        .extent = {
            vk_postprocess.temporal_hist_width,
            vk_postprocess.temporal_hist_height,
            1u,
        },
    };
    vkCmdCopyImage(cmd, src_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   dst_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &region);

    VkImageMemoryBarrier post[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = src_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = dst_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 2, post);

    vk_postprocess.temporal_hist.initialized = true;
    vk_postprocess.temporal_hist_valid = true;
    if (vk_postprocess.cur_unjittered_vp_valid) {
        R_TAA_CommitFrame(&vk_postprocess.taa_state,
                          vk_postprocess.cur_vieworg,
                          vk_postprocess.cur_viewangles,
                          vk_postprocess.temporal_hist_width,
                          vk_postprocess.temporal_hist_height,
                          vk_postprocess.cur_unjittered_vp);
    }
}

bool VK_PostProcess_UsesVolumetrics(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.vol_active && vk_postprocess.final_pipeline;
}

bool VK_PostProcess_CanCompositeVolOpaque(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
           vk_postprocess.vol_active &&
           VK_Volumetrics_EffectiveMode() == R_VOL_MODE_FROXELS &&
           vk_postprocess.vol_controls[1] < 0.5f;
}

void VK_PostProcess_SetVolOpaqueComposited(bool composited)
{
    if (!vk_postprocess.initialized || !vk_postprocess.swapchain_ready ||
        !vk_postprocess.vol_active) {
        return;
    }
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (composited) {
        VK_Shadow_SetVolumetrics(vk_postprocess.vol_controls,
                                 vk_postprocess.vol2_controls,
                                 vk_postprocess.vol_znear, vk_postprocess.vol_zfar,
                                 vk_postprocess.vol_scene_w, vk_postprocess.vol_scene_h);
        if (frame && frame->blur_kernel_mapped) {
            vk_postprocess_blur_kernel_t *km = frame->blur_kernel_mapped;
            km->vol[0] = 0.0f;
        }
    } else {
        float disabled_vol[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        VK_Shadow_SetVolumetrics(disabled_vol,
                                 vk_postprocess.vol2_controls,
                                 vk_postprocess.vol_znear, vk_postprocess.vol_zfar,
                                 vk_postprocess.vol_scene_w, vk_postprocess.vol_scene_h);
        if (frame && frame->blur_kernel_mapped) {
            vk_postprocess_blur_kernel_t *km = frame->blur_kernel_mapped;
            memcpy(km->vol, vk_postprocess.vol_controls, sizeof(km->vol));
            memcpy(km->vol2, vk_postprocess.vol2_controls, sizeof(km->vol2));
        }
    }
}

void VK_PostProcess_RecordFinal(VkCommandBuffer cmd, const VkExtent2D *extent,
                                VkDescriptorSet scene_descriptor_set,
                                bool direct_linear_scene)
{
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    VkDescriptorSet descriptor_set = frame && frame->final_scene_descriptor_set
        ? frame->final_scene_descriptor_set : scene_descriptor_set;
    VkDescriptorSet kernel_descriptor_set =
        frame && vk_postprocess.hdr_auto_active &&
        frame->auto_exposure_kernel_descriptor_sets[vk_postprocess.auto_exposure_index]
            ? frame->auto_exposure_kernel_descriptor_sets[vk_postprocess.auto_exposure_index]
            : (frame && direct_linear_scene && !vk_postprocess.hdr_auto_active
                   ? frame->direct_scene_kernel_descriptor_set
                   : (frame ? frame->blur_kernel_descriptor_set : VK_NULL_HANDLE));
    if (!VK_PostProcess_UsesCompositePass() || !cmd || !extent ||
        !descriptor_set || !frame || !kernel_descriptor_set) {
        return;
    }
    const uint32_t cx = R_CropActive()
        ? (uint32_t)max(0, min(r_config.crop_x, (int)extent->width)) : 0u;
    const uint32_t cy = R_CropActive()
        ? (uint32_t)max(0, min(r_config.crop_y, (int)extent->height)) : 0u;
    const uint32_t cw = (R_CropActive() && r_config.width > 0)
        ? min((uint32_t)r_config.width, extent->width - cx) : extent->width;
    const uint32_t ch = (R_CropActive() && r_config.height > 0)
        ? min((uint32_t)r_config.height, extent->height - cy) : extent->height;
    if (!cw || !ch) {
        return;
    }
    VkViewport viewport = {
        .x = (float)cx,
        .y = (float)(cy + ch),
        .width = (float)cw,
        .height = -(float)ch,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { (int32_t)cx, (int32_t)cy },
        .extent = { cw, ch },
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_postprocess.final_pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    VkDescriptorSet descriptor_sets[] = {
        descriptor_set,
        kernel_descriptor_set,
    };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.pipeline_layout, 0,
                            q_countof(descriptor_sets), descriptor_sets,
                            0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(vk_postprocess.push),
                       &vk_postprocess.push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
}

void VK_PostProcess_RecordCrt(VkCommandBuffer cmd, const VkExtent2D *extent,
                              VkDescriptorSet scene_descriptor_set,
                              VkDescriptorSet history_descriptor_set,
                              bool history_valid)
{
    if (!VK_PostProcess_UsesCrtPass() || !cmd || !extent ||
        !scene_descriptor_set) {
        return;
    }
    const uint32_t cx = R_CropActive()
        ? (uint32_t)max(0, min(r_config.crop_x, (int)extent->width)) : 0u;
    const uint32_t cy = R_CropActive()
        ? (uint32_t)max(0, min(r_config.crop_y, (int)extent->height)) : 0u;
    const uint32_t cw = (R_CropActive() && r_config.width > 0)
        ? min((uint32_t)r_config.width, extent->width - cx) : extent->width;
    const uint32_t ch = (R_CropActive() && r_config.height > 0)
        ? min((uint32_t)r_config.height, extent->height - cy) : extent->height;
    if (!cw || !ch) {
        return;
    }
    VkViewport viewport = {
        .x = (float)cx,
        .y = (float)(cy + ch),
        .width = (float)cw,
        .height = -(float)ch,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { (int32_t)cx, (int32_t)cy },
        .extent = { cw, ch },
    };
    vk_postprocess_crt_push_t push = vk_postprocess.crt_push;
    const bool use_hist = history_valid && history_descriptor_set != VK_NULL_HANDLE;
    if (!use_hist) {
        push.display_params[0] = 0.0f;
        push.display_params[2] = 0.0f;
    }
    VkDescriptorSet sets[2] = {
        scene_descriptor_set,
        use_hist ? history_descriptor_set : scene_descriptor_set,
    };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_postprocess.crt_pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.crt_pipeline_layout, 0,
                            q_countof(sets), sets, 0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.crt_pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
}

void VK_PostProcess_ResetMenuBlur(void)
{
    vk_postprocess.menu_blur_requested = false;
    vk_postprocess.menu_blur_active = false;
    vk_postprocess.menu_blur_strength = 0.0f;
    vk_postprocess.menu_blur_split = 0u;
    memset(&vk_postprocess.menu_blur_plan, 0, sizeof(vk_postprocess.menu_blur_plan));
}

void VK_PostProcess_SetMenuBlur(float strength, uint32_t ui_split_index)
{
    if (!vk_postprocess.initialized || !(strength > R_MENU_BLUR_MIN_ALPHA)) {
        return;
    }
    vk_postprocess.menu_blur_requested = true;
    vk_postprocess.menu_blur_strength = strength > 1.0f ? 1.0f : strength;
    vk_postprocess.menu_blur_split = ui_split_index;
}

bool VK_PostProcess_UsesMenuBlur(void)
{
    return vk_postprocess.initialized && vk_postprocess.swapchain_ready &&
        vk_postprocess.menu_blur_active && vk_postprocess.menu_blur_plan.enabled &&
        vk_postprocess.menu_blur_pipeline &&
        vk_postprocess.menu_blur_composite_pipeline;
}

uint32_t VK_PostProcess_GetMenuBlurSplit(void)
{
    return vk_postprocess.menu_blur_split;
}

static void VK_PostProcess_RecordMenuBlurPass(
    VkCommandBuffer cmd, vk_postprocess_bloom_image_t *target,
    VkDescriptorSet src_descriptor_set, uint32_t width, uint32_t height,
    float step_x, float step_y)
{
    if (!cmd || !target || !target->image || !target->framebuffer ||
        !src_descriptor_set || !width || !height) {
        return;
    }

    VK_PostProcess_ImageBarrier(
        cmd, target->image,
        target->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                            : VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        target->initialized ? VK_ACCESS_SHADER_READ_BIT : 0,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        target->initialized ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                            : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo render_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = vk_postprocess.menu_blur_render_pass,
        .framebuffer = target->framebuffer,
        .renderArea = {
            .extent = { width, height },
        },
    };
    VkViewport viewport = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)width,
        .height = (float)height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .extent = { width, height },
    };
    vk_postprocess_menu_blur_push_t push = {
        .rect = { 0.0f, 0.0f, (float)width, (float)height },
        .params = { step_x, step_y, 1.0f, 0.0f },
    };

    vkCmdBeginRenderPass(cmd, &render_info, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_postprocess.menu_blur_pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.menu_blur_pipeline_layout, 0, 1,
                            &src_descriptor_set, 0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.menu_blur_pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
    vkCmdEndRenderPass(cmd);
    target->initialized = true;
}

void VK_PostProcess_RecordMenuBlur(VkCommandBuffer cmd, uint32_t image_index)
{
    if (!VK_PostProcess_UsesMenuBlur() || !cmd || !vk_postprocess.ctx ||
        image_index >= vk_postprocess.ctx->swapchain.image_count) {
        return;
    }
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!frame || !frame->menu_blur_src.image || !frame->menu_blur_half.image ||
        !frame->menu_blur_ping.image || !frame->menu_blur_pong.image ||
        !frame->menu_blur_src_descriptor_set ||
        !frame->menu_blur_half_descriptor_set ||
        !frame->menu_blur_ping_descriptor_set ||
        !frame->menu_blur_pong_descriptor_set) {
        return;
    }

    uint32_t cx = 0, cy = 0, cw = 0, ch = 0;
    VK_PostProcess_GetActiveCropRect(&vk_postprocess.ctx->swapchain.extent,
                                     &cx, &cy, &cw, &ch);
    if (!cw || !ch || cw != vk_postprocess.menu_blur_src_w ||
        ch != vk_postprocess.menu_blur_src_h) {
        return;
    }

    VkImage swap_image = vk_postprocess.ctx->swapchain.images[image_index];
    VkImageMemoryBarrier pre_barriers[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = swap_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = frame->menu_blur_src_initialized
                ? VK_ACCESS_SHADER_READ_BIT : 0,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = frame->menu_blur_src_initialized
                ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                : VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = frame->menu_blur_src.image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
    };
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            (frame->menu_blur_src_initialized
                 ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                 : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
        0, NULL, 0, NULL, q_countof(pre_barriers), pre_barriers);

    VkImageCopy copy = {
        .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .srcOffset = { (int32_t)cx, (int32_t)cy, 0 },
        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .dstOffset = { 0, 0, 0 },
        .extent = { cw, ch, 1 },
    };
    vkCmdCopyImage(cmd, swap_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   frame->menu_blur_src.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    VkImageMemoryBarrier post_barriers[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = swap_image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = frame->menu_blur_src.image,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        },
    };
    vkCmdPipelineBarrier(
        cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, NULL, 0, NULL, q_countof(post_barriers), post_barriers);
    frame->menu_blur_src_initialized = true;

    const r_menu_blur_plan_t *plan = &vk_postprocess.menu_blur_plan;

    // Two exact 2:1 box halvings (full -> 1/2 -> 1/4) via bilinear center taps.
    VK_PostProcess_RecordMenuBlurPass(
        cmd, &frame->menu_blur_half, frame->menu_blur_src_descriptor_set,
        plan->half_width, plan->half_height, 0.0f, 0.0f);
    VK_PostProcess_RecordMenuBlurPass(
        cmd, &frame->menu_blur_ping, frame->menu_blur_half_descriptor_set,
        plan->level_width, plan->level_height, 0.0f, 0.0f);

    // Four separable H+V passes at 1/4 resolution with 1:2:3:4 growing sigmas.
    for (uint32_t i = 0; i < plan->pass_count; ++i) {
        const float spacing = R_MenuBlur_TapSpacing(
            plan->pass_sigma[i], R_MENU_BLUR_KERNEL_VARIANCE_LINEAR3);
        const float tap = spacing * R_MENU_BLUR_LINEAR3_TAP;
        VK_PostProcess_RecordMenuBlurPass(
            cmd, &frame->menu_blur_pong, frame->menu_blur_ping_descriptor_set,
            plan->level_width, plan->level_height,
            tap / (float)plan->level_width, 0.0f);
        VK_PostProcess_RecordMenuBlurPass(
            cmd, &frame->menu_blur_ping, frame->menu_blur_pong_descriptor_set,
            plan->level_width, plan->level_height,
            0.0f, tap / (float)plan->level_height);
    }
}

void VK_PostProcess_RecordMenuBlurComposite(VkCommandBuffer cmd,
                                            const VkExtent2D *extent)
{
    if (!VK_PostProcess_UsesMenuBlur() || !cmd || !extent) {
        return;
    }
    vk_postprocess_frame_resources_t *frame =
        VK_PostProcess_CurrentFrameResources();
    if (!frame || !frame->menu_blur_ping_descriptor_set) {
        return;
    }

    uint32_t cx = 0, cy = 0, cw = 0, ch = 0;
    VK_PostProcess_GetActiveCropRect(extent, &cx, &cy, &cw, &ch);
    if (!cw || !ch) {
        return;
    }

    VkViewport viewport = {
        .x = (float)cx,
        .y = (float)cy,
        .width = (float)cw,
        .height = (float)ch,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D scissor = {
        .offset = { (int32_t)cx, (int32_t)cy },
        .extent = { cw, ch },
    };
    vk_postprocess_menu_blur_push_t push = {
        .rect = { (float)cx, (float)cy, (float)cw, (float)ch },
        .params = { 0.0f, 0.0f, vk_postprocess.menu_blur_plan.alpha, 0.0f },
    };

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      vk_postprocess.menu_blur_composite_pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            vk_postprocess.menu_blur_pipeline_layout, 0, 1,
                            &frame->menu_blur_ping_descriptor_set, 0, NULL);
    vkCmdPushConstants(cmd, vk_postprocess.menu_blur_pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_POSTPROCESS, 3, 0);
}
