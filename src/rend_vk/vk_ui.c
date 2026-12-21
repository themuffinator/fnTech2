/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "vk_ui.h"
#include "common/mem_budget.h"
#include "vk_alloc.h"
#include "vk_debug.h"
#include "vk_entity.h"
#include "vk_mesh3d.h"
#include "vk_pbr.h"
#include "vk_world.h"

#include "common/aspect.h"
#include "common/files.h"
#include "common/fs_index.h"
#include "common/game_profile.h"
#include "common/jobs.h"
#include "renderer/cvar_sync.h"
#include "renderer/dds.h"
#include "renderer/hdr_params.h"
#include "renderer/image_codec.h"
#include "renderer/ktx2.h"
#include "renderer/load_profiler.h"
#include "renderer/material.h"
#include "renderer/asset_residency.h"
#include "renderer/tex_lru.h"
#include "q1/q1_bsp.h"
#include "format/heretic2.h"
#include "format/daikatana.h"
#include "format/pcx.h"
#include "common/intreadwrite.h"
#include "format/sin.h"
#include "format/skm.h"
#include "format/sof.h"
#include "format/wal.h"
#include "format/anachronox.h"
#include "q1/q1_wad.h"
#include "vk_ui2d_spv.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define VK_UI_INITIAL_IMAGE_CAPACITY 128
#define VK_UI_INITIAL_DRAW_CAPACITY 2048
#define VK_UI_INITIAL_VERTEX_CAPACITY (VK_UI_INITIAL_DRAW_CAPACITY * 4)
#define VK_UI_INITIAL_INDEX_CAPACITY (VK_UI_INITIAL_DRAW_CAPACITY * 6)
#define VK_UI_INITIAL_SHOWTRIS_VERTEX_CAPACITY (VK_UI_INITIAL_INDEX_CAPACITY * 2)
#define VK_UI_BUFFER_GROWTH_FACTOR 2
#define VK_UI_MAX_TEXTURE_SIZE 4096

typedef struct {
    float pos[2];
    float uv[2];
    uint32_t color;
} vk_ui_vertex_t;

typedef struct {
    bool in_use;
    bool transparent;
    // Internal glow images share the normal image registry so descriptor
    // lifetime stays with Vulkan UI. They are owned by their base image and
    // are never selected for ordinary UI drawing.
    bool internal_glowmap;
    bool freshly_created;
    bool storage_image;
    imagetype_t type;
    imageflags_t flags;
    int width;
    int height;
    int logical_width;
    int logical_height;
    uint32_t mip_levels;
    VkFormat format;
    uint32_t bytes_per_pixel;
    uint32_t gpu_bytes;
    int last_reg_seq;
    uint64_t fs_generation;
    char name[MAX_QPATH];

    VkImage image;
    VkDeviceMemory image_memory;
    VkImageView view;
    VkDescriptorSet descriptor_set;
    qhandle_t glow_image;

    /* REND-10: Optional per-material PBR companion GPU textures */
    VkImage pbr_normal_image;
    VkDeviceMemory pbr_normal_memory;
    VkImageView pbr_normal_view;
    VkImage pbr_orm_image;
    VkDeviceMemory pbr_orm_memory;
    VkImageView pbr_orm_view;
    uint32_t pbr_flags;
    int pbr_built_mode;
    uint32_t pbr_vram_bytes;
} vk_ui_image_t;

typedef struct {
    float rect[4];
    float params[4];
    uint32_t colors[4];
} vk_ui_sdf_pc_t;

typedef struct {
    vk_ui_sdf_pc_t pc;
} vk_ui_sdf_cmd_t;

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkFramebuffer fb;
    VkDescriptorSet descriptor_set;
    uint32_t width;
    uint32_t height;
    bool active;
} vk_ui_layer_target_t;

typedef struct {
    uint32_t first_index;
    uint32_t index_count;
    VkDescriptorSet descriptor_set;
    VkRect2D scissor;
    uint32_t showtris_first_vertex;
    uint32_t showtris_vertex_count;
    uint32_t mesh3d_cmd_plus1;
    uint32_t sdf_cmd_plus1;
    uint8_t blend_mode;
    uint8_t layer_id;
} vk_ui_draw_t;

typedef struct {
    bool in_use;
    uint32_t next_free;
    r_ui_vertex_t *verts;
    uint32_t num_verts;
    uint32_t *indices;
    uint32_t num_indices;
} vk_ui_geom_slot_t;

typedef struct {
    VkImage image;
    VkDeviceSize buffer_offset;
    int x;
    int y;
    int width;
    int height;
} vk_ui_pending_image_upload_t;

typedef struct {
    VkBuffer vertex_buffer;
    VkDeviceMemory vertex_memory;
    size_t vertex_buffer_bytes;
    VkBuffer vertex_staging_buffer;
    VkDeviceMemory vertex_staging_memory;
    void *vertex_staging_mapped;
    size_t vertex_upload_bytes;
    VkBuffer index_buffer;
    VkDeviceMemory index_memory;
    size_t index_buffer_bytes;
    VkBuffer index_staging_buffer;
    VkDeviceMemory index_staging_memory;
    void *index_staging_mapped;
    size_t index_upload_bytes;
    VkBuffer showtris_vertex_buffer;
    VkDeviceMemory showtris_vertex_memory;
    size_t showtris_vertex_buffer_bytes;
    VkBuffer showtris_vertex_staging_buffer;
    VkDeviceMemory showtris_vertex_staging_memory;
    void *showtris_vertex_staging_mapped;
    size_t showtris_vertex_upload_bytes;
    VkBuffer image_staging_buffer;
    VkDeviceMemory image_staging_memory;
    void *image_staging_mapped;
    size_t image_staging_capacity;
    size_t image_staging_used;
    vk_ui_pending_image_upload_t *pending_image_uploads;
    uint32_t pending_image_upload_count;
    uint32_t pending_image_upload_capacity;
} vk_ui_frame_buffers_t;

typedef struct {
    qhandle_t handle;
    uint64_t hash;
    uint8_t state; /* 0 = empty, 1 = occupied, 2 = tombstone */
} vk_ui_name_entry_t;

typedef struct {
    vk_context_t *ctx;

    bool initialized;
    bool swapchain_ready;
    bool frame_upload_open;
    bool upload_batch_active;
    VkCommandBuffer upload_batch_cmd;
    VkBuffer upload_batch_staging_buffer;
    VkDeviceMemory upload_batch_staging_memory;
    void *upload_batch_staging_mapped;
    size_t upload_batch_staging_capacity;
    size_t upload_batch_staging_used;
    uint32_t upload_batch_count;

    vk_ui_name_entry_t *name_table;
    uint32_t name_table_capacity;
    uint32_t name_table_count;
    uint32_t name_table_used;

    float base_scale;
    float virtual_width;
    float virtual_height;
    float scale;

    bool clip_enabled;
    clipRect_t clip_pixels;

    int registration_sequence;

    vk_ui_image_t *images;
    uint32_t image_capacity;

    qhandle_t white_image;
    qhandle_t missing_image;
    qhandle_t raw_image;

    VkSampler sampler_repeat;
    VkSampler sampler_clamp;
    VkSampler sampler_nearest_repeat;
    VkSampler sampler_nearest_clamp;
    VkSampler sampler_material_repeat;
    uint32_t sampler_generation;
    VkDescriptorSetLayout descriptor_set_layout;
    VkDescriptorPool descriptor_pool;
    VkPipelineLayout pipeline_layout;
    VkPipelineLayout sdf_pipeline_layout;
    VkPipeline pipeline;
    VkPipeline premul_pipeline;
    VkPipeline add_pipeline;
    VkPipeline replace_pipeline;
    VkPipeline showtris_pipeline;
    VkPipeline sdf_pipeline;
    VkPipeline scene_pipeline;
    VkPipeline scene_premul_pipeline;
    VkPipeline scene_add_pipeline;
    VkPipeline scene_replace_pipeline;
    VkPipeline scene_showtris_pipeline;
    VkPipeline scene_sdf_pipeline;

    /* Lazy bounded <= 4 offscreen RGBA8 layer targets per frame in flight (UXLN-06) */
    VkRenderPass layer_render_pass;
    VkPipeline layer_pipeline;
    VkPipeline layer_premul_pipeline;
    VkPipeline layer_add_pipeline;
    VkPipeline layer_replace_pipeline;
    VkPipeline layer_sdf_pipeline;
    vk_ui_layer_target_t layers[VK_MAX_FRAMES_IN_FLIGHT][R_UI_MAX_OFFSCREEN_LAYERS];
    uint8_t layer_stack[R_UI_MAX_OFFSCREEN_LAYERS];
    uint8_t layer_record_order[R_UI_MAX_OFFSCREEN_LAYERS];
    int layer_sp;
    uint8_t layer_alloc_count;
    uint8_t layer_record_count;
    uint8_t current_layer_id;
    uint8_t layer_used_mask;

    vk_ui_sdf_cmd_t *sdf_cmds;
    uint32_t sdf_cmd_count;
    uint32_t sdf_cmd_capacity;

    vk_ui_geom_slot_t *geoms;
    uint32_t geom_capacity;
    uint32_t geom_free_head;

    bool linear_mipmap_blit_queried;
    bool linear_mipmap_blit_supported;
    uint32_t compressed_fmt_queried_mask;
    VkFormat compressed_fmt_cache[16];

    vk_ui_frame_buffers_t frame_buffers[VK_MAX_FRAMES_IN_FLIGHT];

    vk_ui_vertex_t *vertices;
    uint32_t vertex_count;
    uint32_t vertex_capacity;

    vk_ui_vertex_t *showtris_vertices;
    uint32_t showtris_vertex_count;
    uint32_t showtris_vertex_capacity;

    uint32_t *indices;
    uint32_t index_count;
    uint32_t index_capacity;

    vk_ui_draw_t *draws;
    uint32_t draw_count;
    uint32_t draw_capacity;
} vk_ui_state_t;

static vk_ui_state_t vk_ui;
static cvar_t *vk_r_glowmaps;
static cvar_t *vk_anisotropy;
static cvar_t *r_anisotropy;
static cvar_t *vk_gl_texturemode_legacy;
static cvar_t *r_texture_filter;
static cvar_t *r_picmip;
static cvar_t *r_nomip;
static cvar_t *r_picmip_filter;
static cvar_t *r_picmip_filter_legacy;
static cvar_t *vk_gl_downsample_skins;
static cvar_t *vk_gl_saturation_legacy;
static cvar_t *r_texture_saturation;
static cvar_t *vk_invert;
static cvar_t *vk_r_gamma;
static cvar_t *vk_vid_gamma_legacy;
static cvar_t *vk_bilerp_chars;
static cvar_t *vk_bilerp_pics;
static cvar_t *vk_bilerp_skies;
static cvar_t *r_gpu_compressed_textures;
static cvar_t *r_gpu_mipmaps;
static cvar_t *vk_r_texture_lru_mb;
static cvar_t *vk_r_override_textures;
static cvar_t *vk_r_texture_overrides;

/* PERF-08: Negative glowmap and missing-image lookup caches (cleared on FS_Restart / VK_UI_Shutdown) */
#define VK_GLOW_MISS_SLOTS 2048u
#define VK_IMG_MISS_SLOTS  2048u
typedef struct {
    uint64_t hash;
    uint8_t  type;
    bool     occupied;
} vk_glow_miss_entry_t;

static vk_glow_miss_entry_t vk_glow_miss_cache[VK_GLOW_MISS_SLOTS];
static uint64_t             vk_glow_miss_fs_gen;
static vk_glow_miss_entry_t vk_img_miss_cache[VK_IMG_MISS_SLOTS];
static uint64_t             vk_img_miss_fs_gen;
static uint32_t             vk_tex_evictions_total;

static uint64_t VK_UI_GlowMissHash(const char *path, imagetype_t type)
{
    uint64_t h = UINT64_C(14695981039346656037) ^ (uint64_t)type;
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if (c == '\\') c = '/';
        h ^= (uint64_t)c;
        h *= UINT64_C(1099511628211);
    }
    return h ? h : 1u;
}

static bool VK_UI_GlowMissCheck(const char *path, imagetype_t type)
{
    uint64_t gen = R_TexLru_GetFsGeneration();
    if (gen != vk_glow_miss_fs_gen) {
        memset(vk_glow_miss_cache, 0, sizeof(vk_glow_miss_cache));
        vk_glow_miss_fs_gen = gen;
        return false;
    }
    uint64_t h = VK_UI_GlowMissHash(path, type);
    uint32_t mask = VK_GLOW_MISS_SLOTS - 1u;
    for (uint32_t probe = 0; probe < 16u; ++probe) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!vk_glow_miss_cache[idx].occupied)
            return false;
        if (vk_glow_miss_cache[idx].hash == h &&
            vk_glow_miss_cache[idx].type == (uint8_t)type)
            return true;
    }
    return false;
}

static void VK_UI_GlowMissRecord(const char *path, imagetype_t type)
{
    uint64_t gen = R_TexLru_GetFsGeneration();
    if (gen != vk_glow_miss_fs_gen) {
        memset(vk_glow_miss_cache, 0, sizeof(vk_glow_miss_cache));
        vk_glow_miss_fs_gen = gen;
    }
    uint64_t h = VK_UI_GlowMissHash(path, type);
    uint32_t mask = VK_GLOW_MISS_SLOTS - 1u;
    uint32_t slot = (uint32_t)h & mask;
    for (uint32_t probe = 0; probe < 16u; ++probe) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!vk_glow_miss_cache[idx].occupied ||
            (vk_glow_miss_cache[idx].hash == h &&
             vk_glow_miss_cache[idx].type == (uint8_t)type)) {
            slot = idx;
            break;
        }
    }
    vk_glow_miss_cache[slot].hash = h;
    vk_glow_miss_cache[slot].type = (uint8_t)type;
    vk_glow_miss_cache[slot].occupied = true;
}

static bool VK_UI_ImgMissCheck(const char *path, imagetype_t type)
{
    uint64_t gen = R_TexLru_GetFsGeneration();
    if (gen != vk_img_miss_fs_gen) {
        memset(vk_img_miss_cache, 0, sizeof(vk_img_miss_cache));
        vk_img_miss_fs_gen = gen;
        return false;
    }
    uint64_t h = VK_UI_GlowMissHash(path, type);
    uint32_t mask = VK_IMG_MISS_SLOTS - 1u;
    for (uint32_t probe = 0; probe < 16u; ++probe) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!vk_img_miss_cache[idx].occupied)
            return false;
        if (vk_img_miss_cache[idx].hash == h &&
            vk_img_miss_cache[idx].type == (uint8_t)type)
            return true;
    }
    return false;
}

static void VK_UI_ImgMissRecord(const char *path, imagetype_t type)
{
    uint64_t gen = R_TexLru_GetFsGeneration();
    if (gen != vk_img_miss_fs_gen) {
        memset(vk_img_miss_cache, 0, sizeof(vk_img_miss_cache));
        vk_img_miss_fs_gen = gen;
    }
    uint64_t h = VK_UI_GlowMissHash(path, type);
    uint32_t mask = VK_IMG_MISS_SLOTS - 1u;
    uint32_t slot = (uint32_t)h & mask;
    for (uint32_t probe = 0; probe < 16u; ++probe) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!vk_img_miss_cache[idx].occupied ||
            (vk_img_miss_cache[idx].hash == h &&
             vk_img_miss_cache[idx].type == (uint8_t)type)) {
            slot = idx;
            break;
        }
    }
    vk_img_miss_cache[slot].hash = h;
    vk_img_miss_cache[slot].type = (uint8_t)type;
    vk_img_miss_cache[slot].occupied = true;
}
extern uint32_t d_8to24table[256];

static inline bool VK_UI_Check(VkResult result, const char *what)
{
    if (result == VK_SUCCESS) {
        return true;
    }

    Com_SetLastError(va("Vulkan UI %s failed: %d", what, (int)result));
    return false;
}

static bool VK_UI_ArrayBytes(size_t item_size, uint32_t count, size_t *out_size,
                             const char *what)
{
    if (!out_size || (item_size && (size_t)count > SIZE_MAX / item_size)) {
        Com_SetLastError(va("Vulkan UI: %s allocation size overflow", what));
        return false;
    }

    *out_size = item_size * (size_t)count;
    return true;
}

static bool VK_UI_TextureByteSize(int width, int height, size_t bytes_per_pixel,
                                  size_t *out_size);

static bool VK_UI_IsPlayerSkin(const vk_ui_image_t *image)
{
    return image && !Q_stricmpn(image->name, "players/",
                                 sizeof("players/") - 1);
}

static bool VK_UI_ShouldPicmip(const vk_ui_image_t *image)
{
    if (!image || (r_nomip && r_nomip->integer && image->type != IT_WALL)) {
        return false;
    }

    const int filter = r_picmip_filter ? r_picmip_filter->integer : 0;
    if (image->type == IT_WALL) {
        return (filter & 4) == 0;
    }
    if (image->type != IT_SKIN ||
        (vk_gl_downsample_skins && !vk_gl_downsample_skins->integer)) {
        return false;
    }

    const bool player_skin = VK_UI_IsPlayerSkin(image);
    return !((filter & 1) && !player_skin) &&
           !((filter & 2) && player_skin);
}

static bool VK_UI_ShouldApplyTextureSaturation(const vk_ui_image_t *image)
{
    if (!image || image->type != IT_WALL ||
        (image->flags & (IF_TURBULENT | IF_NO_COLOR_ADJUST))) {
        return false;
    }

    if (vk_invert && vk_invert->integer) {
        return true;
    }
    if (!r_texture_saturation) {
        return false;
    }

    return Cvar_ClampValue(r_texture_saturation, 0, 1) != 1.0f;
}

static bool VK_UI_ApplyTextureSaturation(const vk_ui_image_t *image,
                                         int width, int height,
                                         const byte *rgba, byte **out_rgba)
{
    *out_rgba = NULL;
    if (!VK_UI_ShouldApplyTextureSaturation(image)) {
        return true;
    }

    size_t bytes;
    if (!VK_UI_TextureByteSize(width, height, 4, &bytes)) {
        Com_SetLastError("Vulkan UI: texture saturation size overflow");
        return false;
    }

    byte *adjusted = malloc(bytes);
    if (!adjusted) {
        Com_SetLastError("Vulkan UI: texture saturation allocation failed");
        return false;
    }
    memcpy(adjusted, rgba, bytes);

    const float colorscale = r_texture_saturation
        ? Cvar_ClampValue(r_texture_saturation, 0, 1) : 1.0f;
    const bool do_sat = (colorscale != 1.0f);
    const bool do_inv = (vk_invert && vk_invert->integer != 0);
    for (size_t offset = 0; offset < bytes; offset += 4) {
        byte *pixel = adjusted + offset;
        if (do_sat) {
            const float r = pixel[0];
            const float g = pixel[1];
            const float b = pixel[2];
            const float y = LUMINANCE(r, g, b);
            pixel[0] = (byte)(y + (r - y) * colorscale);
            pixel[1] = (byte)(y + (g - y) * colorscale);
            pixel[2] = (byte)(y + (b - y) * colorscale);
        }
        if (do_inv) {
            pixel[0] = (byte)(255 - pixel[0]);
            pixel[1] = (byte)(255 - pixel[1]);
            pixel[2] = (byte)(255 - pixel[2]);
        }
    }

    *out_rgba = adjusted;
    return true;
}

static bool VK_UI_ShouldApplyTextureGamma(const vk_ui_image_t *image)
{
    // Vulkan applies full-scene display gamma in the post-process shader (or
    // hardware gamma ramp when vid_hwgamma 1) instead of quantizing 8-bit
    // wall/skin textures on upload.
    (void)image;
    return false;
}

float VK_UI_GetDisplayGamma(void)
{
    if ((r_config.flags & QVF_GAMMARAMP) || !vk_r_gamma) {
        return 1.0f;
    }
    return R_Gamma_Clamp(vk_r_gamma->value);
}

static byte VK_UI_GammaByte(byte value, float gamma)
{
    return R_Gamma_EvalByte(value, gamma, 0);
}

static bool VK_UI_ApplyTextureGamma(const vk_ui_image_t *image,
                                    int width, int height,
                                    const byte *rgba, byte **out_rgba)
{
    *out_rgba = NULL;
    if (!VK_UI_ShouldApplyTextureGamma(image)) {
        return true;
    }

    size_t bytes;
    if (!VK_UI_TextureByteSize(width, height, 4, &bytes)) {
        Com_SetLastError("Vulkan UI: texture gamma size overflow");
        return false;
    }

    byte *adjusted = malloc(bytes);
    if (!adjusted) {
        Com_SetLastError("Vulkan UI: texture gamma allocation failed");
        return false;
    }

    const float gamma = Cvar_ClampValue(vk_r_gamma, 0.3f, 3.0f);
    byte lut[256];
    for (int i = 0; i < 256; ++i) {
        lut[i] = VK_UI_GammaByte((byte)i, gamma);
    }

    for (size_t offset = 0; offset < bytes; offset += 4) {
        adjusted[offset + 0] = lut[rgba[offset + 0]];
        adjusted[offset + 1] = lut[rgba[offset + 1]];
        adjusted[offset + 2] = lut[rgba[offset + 2]];
        adjusted[offset + 3] = rgba[offset + 3];
    }

    *out_rgba = adjusted;
    return true;
}

static void VK_UI_MipMapRgba(const byte *in, int width, int height, byte *out)
{
    const int out_width = max(width >> 1, 1);
    const int out_height = max(height >> 1, 1);

    for (int y = 0; y < out_height; ++y) {
        const int y0 = min(y << 1, height - 1);
        const int y1 = min(y0 + 1, height - 1);
        for (int x = 0; x < out_width; ++x) {
            const int x0 = min(x << 1, width - 1);
            const int x1 = min(x0 + 1, width - 1);
            const byte *p0 = in + ((y0 * width + x0) * 4);
            const byte *p1 = in + ((y0 * width + x1) * 4);
            const byte *p2 = in + ((y1 * width + x0) * 4);
            const byte *p3 = in + ((y1 * width + x1) * 4);
            byte *dst = out + ((y * out_width + x) * 4);
            for (int c = 0; c < 4; ++c) {
                dst[c] = (byte)((p0[c] + p1[c] + p2[c] + p3[c]) >> 2);
            }
        }
    }
}

static bool VK_UI_ApplyPicmip(const vk_ui_image_t *image, int *width,
                              int *height, const byte *rgba, byte **out_rgba)
{
    *out_rgba = NULL;
    if (!VK_UI_ShouldPicmip(image) || !r_picmip) {
        return true;
    }

    int auto_bias = 0;
    int max_dim = VK_UI_MAX_TEXTURE_SIZE;
    Com_MemBudget_GetLiveState(&auto_bias, &max_dim);
    if (max_dim <= 0 || max_dim > VK_UI_MAX_TEXTURE_SIZE) {
        max_dim = VK_UI_MAX_TEXTURE_SIZE;
    }

    const int shift = min(Cvar_ClampInteger(r_picmip, 0, 31) + max(auto_bias, 0), 31);
    int target_width = max(*width >> shift, 1);
    int target_height = max(*height >> shift, 1);
    while (target_width > max_dim || target_height > max_dim) {
        target_width = max(target_width >> 1, 1);
        target_height = max(target_height >> 1, 1);
    }
    if (target_width == *width && target_height == *height) {
        return true;
    }

    size_t bytes;
    if (!VK_UI_TextureByteSize(*width, *height, 4, &bytes)) {
        Com_SetLastError("Vulkan UI: picmip source size overflow");
        return false;
    }
    byte *current = malloc(bytes);
    if (!current) {
        Com_SetLastError("Vulkan UI: picmip source allocation failed");
        return false;
    }
    memcpy(current, rgba, bytes);

    int current_width = *width;
    int current_height = *height;
    while (current_width > target_width || current_height > target_height) {
        const int next_width = max(current_width >> 1, 1);
        const int next_height = max(current_height >> 1, 1);
        if (!VK_UI_TextureByteSize(next_width, next_height, 4, &bytes)) {
            free(current);
            Com_SetLastError("Vulkan UI: picmip target size overflow");
            return false;
        }
        byte *next = malloc(bytes);
        if (!next) {
            free(current);
            Com_SetLastError("Vulkan UI: picmip target allocation failed");
            return false;
        }
        VK_UI_MipMapRgba(current, current_width, current_height, next);
        free(current);
        current = next;
        current_width = next_width;
        current_height = next_height;
    }

    *width = current_width;
    *height = current_height;
    *out_rgba = current;
    return true;
}

static bool VK_UI_GrowCapacityTo(uint32_t current, uint32_t needed,
                                 uint32_t initial, uint32_t *out_capacity,
                                 const char *what)
{
    uint32_t new_capacity = current ? current : initial;
    while (new_capacity < needed) {
        if (new_capacity > UINT32_MAX / VK_UI_BUFFER_GROWTH_FACTOR) {
            Com_SetLastError(va("Vulkan UI: %s capacity overflow", what));
            return false;
        }
        new_capacity *= VK_UI_BUFFER_GROWTH_FACTOR;
    }

    *out_capacity = new_capacity;
    return true;
}

static bool VK_UI_GrowCapacityPast(uint32_t current, uint32_t needed_index,
                                   uint32_t initial, uint32_t *out_capacity,
                                   const char *what)
{
    if (needed_index == UINT32_MAX) {
        Com_SetLastError(va("Vulkan UI: %s capacity overflow", what));
        return false;
    }

    return VK_UI_GrowCapacityTo(current, needed_index + 1, initial, out_capacity, what);
}

static bool VK_UI_AddCount(uint32_t value, uint32_t delta, uint32_t *out_value,
                           const char *what)
{
    if (value > UINT32_MAX - delta) {
        Com_SetLastError(va("Vulkan UI: %s count overflow", what));
        return false;
    }

    *out_value = value + delta;
    return true;
}

static bool VK_UI_TexturePixelCount(int width, int height, size_t *out_pixels)
{
    if (!out_pixels || width <= 0 || height <= 0) {
        return false;
    }

    size_t pixels_w = (size_t)width;
    size_t pixels_h = (size_t)height;
    if (pixels_w > SIZE_MAX / pixels_h) {
        return false;
    }

    *out_pixels = pixels_w * pixels_h;
    return true;
}

static bool VK_UI_TextureByteSize(int width, int height, size_t bytes_per_pixel,
                                  size_t *out_bytes)
{
    if (!out_bytes || !bytes_per_pixel) {
        return false;
    }

    size_t pixels;
    if (!VK_UI_TexturePixelCount(width, height, &pixels)) {
        return false;
    }

    if (pixels > SIZE_MAX / bytes_per_pixel) {
        return false;
    }

    *out_bytes = pixels * bytes_per_pixel;
    return true;
}

static inline VkDevice VK_UI_Device(void)
{
    return vk_ui.ctx ? vk_ui.ctx->device : VK_NULL_HANDLE;
}

static vk_ui_frame_buffers_t *VK_UI_CurrentFrameBuffers(void)
{
    if (!vk_ui.ctx || !vk_ui.ctx->frame_count ||
        vk_ui.ctx->current_frame >= vk_ui.ctx->frame_count) {
        return NULL;
    }
    return &vk_ui.frame_buffers[vk_ui.ctx->current_frame];
}

static void VK_UI_RefreshVirtualMetrics(void)
{
    vk_ui.base_scale = 1.0f;
    vk_ui.virtual_width = max(r_config.width, 1);
    vk_ui.virtual_height = max(r_config.height, 1);

    if (vk_ui.scale <= 0.0f) {
        vk_ui.scale = 1.0f;
    }
}

static void VK_UI_DestroyBuffer(VkBuffer *buffer, VkDeviceMemory *memory, void **mapped)
{
    VkDevice device = VK_UI_Device();

    if (mapped) {
        *mapped = NULL;
    }

    if (buffer && *buffer) {
        VkBuffer handle = *buffer;
        vkDestroyBuffer(device, handle, NULL);
        VK_Alloc_FreeBuffer(vk_ui.ctx, handle);
        *buffer = VK_NULL_HANDLE;
    }

    if (memory) {
        *memory = VK_NULL_HANDLE;
    }
}

static bool VK_UI_CreateBuffer(size_t size, VkBufferUsageFlags usage,
                               VkMemoryPropertyFlags properties,
                               VkBuffer *out_buffer, VkDeviceMemory *out_memory,
                               void **out_mapped)
{
    VkDevice device = VK_UI_Device();

    VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };

    if (!VK_UI_Check(vkCreateBuffer(device, &buffer_info, NULL, out_buffer),
                     "vkCreateBuffer")) {
        return false;
    }

    if (!VK_Alloc_BindBufferTracked(vk_ui.ctx, *out_buffer, properties,
                                    out_memory, out_mapped, "UI buffer")) {
        vkDestroyBuffer(device, *out_buffer, NULL);
        *out_buffer = VK_NULL_HANDLE;
        if (out_memory) {
            *out_memory = VK_NULL_HANDLE;
        }
        if (out_mapped) {
            *out_mapped = NULL;
        }
        return false;
    }

    return true;
}

static bool VK_UI_EnsureDrawCapacity(uint32_t needed_vertices,
                                     uint32_t needed_indices,
                                     uint32_t needed_draws)
{
    if (needed_vertices > vk_ui.vertex_capacity) {
        uint32_t new_capacity;
        if (!VK_UI_GrowCapacityTo(vk_ui.vertex_capacity, needed_vertices,
                                  VK_UI_INITIAL_VERTEX_CAPACITY, &new_capacity,
                                  "vertex")) {
            return false;
        }

        size_t new_size;
        if (!VK_UI_ArrayBytes(sizeof(*vk_ui.vertices), new_capacity, &new_size,
                              "vertex")) {
            return false;
        }

        void *new_vertices = realloc(vk_ui.vertices, new_size);
        if (!new_vertices) {
            Com_SetLastError("Vulkan UI: out of memory for vertices");
            return false;
        }

        vk_ui.vertices = new_vertices;
        vk_ui.vertex_capacity = new_capacity;
    }

    if (needed_indices > vk_ui.index_capacity) {
        uint32_t new_capacity;
        if (!VK_UI_GrowCapacityTo(vk_ui.index_capacity, needed_indices,
                                  VK_UI_INITIAL_INDEX_CAPACITY, &new_capacity,
                                  "index")) {
            return false;
        }

        size_t new_size;
        if (!VK_UI_ArrayBytes(sizeof(*vk_ui.indices), new_capacity, &new_size,
                              "index")) {
            return false;
        }

        void *new_indices = realloc(vk_ui.indices, new_size);
        if (!new_indices) {
            Com_SetLastError("Vulkan UI: out of memory for indices");
            return false;
        }

        vk_ui.indices = new_indices;
        vk_ui.index_capacity = new_capacity;
    }

    if (needed_draws > vk_ui.draw_capacity) {
        uint32_t new_capacity;
        if (!VK_UI_GrowCapacityTo(vk_ui.draw_capacity, needed_draws,
                                  VK_UI_INITIAL_DRAW_CAPACITY, &new_capacity,
                                  "draw")) {
            return false;
        }

        size_t new_size;
        if (!VK_UI_ArrayBytes(sizeof(*vk_ui.draws), new_capacity, &new_size,
                              "draw")) {
            return false;
        }

        void *new_draws = realloc(vk_ui.draws, new_size);
        if (!new_draws) {
            Com_SetLastError("Vulkan UI: out of memory for draw commands");
            return false;
        }

        vk_ui.draws = new_draws;
        vk_ui.draw_capacity = new_capacity;
    }

    return true;
}

static bool VK_UI_EnsureHostBuffers(void)
{
    if (!VK_UI_EnsureDrawCapacity(VK_UI_INITIAL_VERTEX_CAPACITY,
                                  VK_UI_INITIAL_INDEX_CAPACITY,
                                  VK_UI_INITIAL_DRAW_CAPACITY)) {
        return false;
    }

    return true;
}

static bool VK_UI_EnsureGpuBuffers(vk_ui_frame_buffers_t *frame)
{
    if (!frame) {
        Com_SetLastError("Vulkan UI: active frame buffers are unavailable");
        return false;
    }
    size_t needed_vertex_bytes;
    size_t needed_index_bytes;
    if (!VK_UI_ArrayBytes(sizeof(*vk_ui.vertices), vk_ui.vertex_capacity,
                          &needed_vertex_bytes, "vertex gpu buffer") ||
        !VK_UI_ArrayBytes(sizeof(*vk_ui.indices), vk_ui.index_capacity,
                          &needed_index_bytes, "index gpu buffer")) {
        return false;
    }

    if (!frame->vertex_buffer || !frame->vertex_memory ||
        !frame->vertex_staging_buffer || !frame->vertex_staging_memory ||
        !frame->vertex_staging_mapped ||
        needed_vertex_bytes > frame->vertex_buffer_bytes) {
        VK_UI_DestroyBuffer(&frame->vertex_staging_buffer,
                            &frame->vertex_staging_memory,
                            &frame->vertex_staging_mapped);
        VK_UI_DestroyBuffer(&frame->vertex_buffer, &frame->vertex_memory,
                            NULL);

        if (!VK_UI_CreateBuffer(needed_vertex_bytes,
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                &frame->vertex_buffer,
                                &frame->vertex_memory,
                                NULL) ||
            !VK_UI_CreateBuffer(needed_vertex_bytes,
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                &frame->vertex_staging_buffer,
                                &frame->vertex_staging_memory,
                                &frame->vertex_staging_mapped)) {
            VK_UI_DestroyBuffer(&frame->vertex_staging_buffer,
                                &frame->vertex_staging_memory,
                                &frame->vertex_staging_mapped);
            VK_UI_DestroyBuffer(&frame->vertex_buffer, &frame->vertex_memory,
                                NULL);
            return false;
        }

        frame->vertex_buffer_bytes = needed_vertex_bytes;
    }

    if (!frame->index_buffer || !frame->index_memory ||
        !frame->index_staging_buffer || !frame->index_staging_memory ||
        !frame->index_staging_mapped ||
        needed_index_bytes > frame->index_buffer_bytes) {
        VK_UI_DestroyBuffer(&frame->index_staging_buffer,
                            &frame->index_staging_memory,
                            &frame->index_staging_mapped);
        VK_UI_DestroyBuffer(&frame->index_buffer, &frame->index_memory,
                            NULL);

        if (!VK_UI_CreateBuffer(needed_index_bytes,
                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                &frame->index_buffer,
                                &frame->index_memory,
                                NULL) ||
            !VK_UI_CreateBuffer(needed_index_bytes,
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                &frame->index_staging_buffer,
                                &frame->index_staging_memory,
                                &frame->index_staging_mapped)) {
            VK_UI_DestroyBuffer(&frame->index_staging_buffer,
                                &frame->index_staging_memory,
                                &frame->index_staging_mapped);
            VK_UI_DestroyBuffer(&frame->index_buffer, &frame->index_memory,
                                NULL);
            return false;
        }

        frame->index_buffer_bytes = needed_index_bytes;
    }

    return true;
}

static bool VK_UI_EnsureShowTrisCapacity(uint32_t needed)
{
    if (needed <= vk_ui.showtris_vertex_capacity) {
        return true;
    }

    uint32_t capacity;
    if (!VK_UI_GrowCapacityTo(vk_ui.showtris_vertex_capacity, needed,
                              VK_UI_INITIAL_SHOWTRIS_VERTEX_CAPACITY,
                              &capacity, "show-tris vertex")) {
        return false;
    }
    size_t bytes;
    if (!VK_UI_ArrayBytes(sizeof(*vk_ui.showtris_vertices), capacity,
                          &bytes, "show-tris vertex")) {
        return false;
    }
    void *vertices = realloc(vk_ui.showtris_vertices, bytes);
    if (!vertices) {
        Com_WPrintf("Vulkan UI: unable to grow show-tris vertex queue\n");
        return false;
    }
    vk_ui.showtris_vertices = vertices;
    vk_ui.showtris_vertex_capacity = capacity;
    return true;
}

static bool VK_UI_EnsureShowTrisGpuBuffer(vk_ui_frame_buffers_t *frame)
{
    if (!frame || !vk_ui.showtris_vertex_capacity) {
        return false;
    }

    size_t needed_bytes;
    if (!VK_UI_ArrayBytes(sizeof(*vk_ui.showtris_vertices),
                          vk_ui.showtris_vertex_capacity, &needed_bytes,
                          "show-tris vertex gpu buffer")) {
        return false;
    }
    if (frame->showtris_vertex_buffer && frame->showtris_vertex_memory &&
        frame->showtris_vertex_staging_buffer &&
        frame->showtris_vertex_staging_memory &&
        frame->showtris_vertex_staging_mapped &&
        frame->showtris_vertex_buffer_bytes >= needed_bytes) {
        return true;
    }

    VK_UI_DestroyBuffer(&frame->showtris_vertex_staging_buffer,
                        &frame->showtris_vertex_staging_memory,
                        &frame->showtris_vertex_staging_mapped);
    VK_UI_DestroyBuffer(&frame->showtris_vertex_buffer,
                        &frame->showtris_vertex_memory, NULL);
    frame->showtris_vertex_buffer_bytes = 0;

    if (!VK_UI_CreateBuffer(needed_bytes,
                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                            &frame->showtris_vertex_buffer,
                            &frame->showtris_vertex_memory, NULL) ||
        !VK_UI_CreateBuffer(needed_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            &frame->showtris_vertex_staging_buffer,
                            &frame->showtris_vertex_staging_memory,
                            &frame->showtris_vertex_staging_mapped)) {
        VK_UI_DestroyBuffer(&frame->showtris_vertex_staging_buffer,
                            &frame->showtris_vertex_staging_memory,
                            &frame->showtris_vertex_staging_mapped);
        VK_UI_DestroyBuffer(&frame->showtris_vertex_buffer,
                            &frame->showtris_vertex_memory, NULL);
        return false;
    }
    frame->showtris_vertex_buffer_bytes = needed_bytes;
    return true;
}

static bool VK_UI_BuildShowTris(void)
{
    vk_ui.showtris_vertex_count = 0;
    for (uint32_t i = 0; i < vk_ui.draw_count; ++i) {
        vk_ui.draws[i].showtris_first_vertex = 0;
        vk_ui.draws[i].showtris_vertex_count = 0;
    }

    if (!VK_Debug_ShowTris(VK_DEBUG_SHOWTRIS_PIC) || !vk_ui.draw_count ||
        !vk_ui.vertex_count || !vk_ui.index_count) {
        return true;
    }
    if (vk_ui.index_count > UINT32_MAX / 2 ||
        !VK_UI_EnsureShowTrisCapacity(vk_ui.index_count * 2)) {
        return false;
    }

    for (uint32_t draw_index = 0; draw_index < vk_ui.draw_count; ++draw_index) {
        vk_ui_draw_t *draw = &vk_ui.draws[draw_index];
        if (!draw->index_count || draw->first_index >= vk_ui.index_count ||
            draw->index_count > vk_ui.index_count - draw->first_index) {
            continue;
        }

        const uint32_t triangle_index_count = draw->index_count -
            draw->index_count % 3;
        draw->showtris_first_vertex = vk_ui.showtris_vertex_count;
        for (uint32_t index = 0; index < triangle_index_count; index += 3) {
            const uint32_t ia = vk_ui.indices[draw->first_index + index + 0];
            const uint32_t ib = vk_ui.indices[draw->first_index + index + 1];
            const uint32_t ic = vk_ui.indices[draw->first_index + index + 2];
            if (ia >= vk_ui.vertex_count || ib >= vk_ui.vertex_count ||
                ic >= vk_ui.vertex_count) {
                continue;
            }
            if (vk_ui.showtris_vertex_count > UINT32_MAX - 6) {
                Com_WPrintf("Vulkan UI: show-tris vertex stream is too large\n");
                return false;
            }

            const vk_ui_vertex_t *a = &vk_ui.vertices[ia];
            const vk_ui_vertex_t *b = &vk_ui.vertices[ib];
            const vk_ui_vertex_t *c = &vk_ui.vertices[ic];
            vk_ui_vertex_t *out = vk_ui.showtris_vertices +
                vk_ui.showtris_vertex_count;
            out[0] = (vk_ui_vertex_t){ .pos = { a->pos[0], a->pos[1] },
                                        .color = COLOR_WHITE.u32 };
            out[1] = (vk_ui_vertex_t){ .pos = { b->pos[0], b->pos[1] },
                                        .color = COLOR_WHITE.u32 };
            out[2] = (vk_ui_vertex_t){ .pos = { b->pos[0], b->pos[1] },
                                        .color = COLOR_WHITE.u32 };
            out[3] = (vk_ui_vertex_t){ .pos = { c->pos[0], c->pos[1] },
                                        .color = COLOR_WHITE.u32 };
            out[4] = (vk_ui_vertex_t){ .pos = { c->pos[0], c->pos[1] },
                                        .color = COLOR_WHITE.u32 };
            out[5] = (vk_ui_vertex_t){ .pos = { a->pos[0], a->pos[1] },
                                        .color = COLOR_WHITE.u32 };
            vk_ui.showtris_vertex_count += 6;
            draw->showtris_vertex_count += 6;
        }
    }

    return true;
}

static bool VK_UI_FlushUploadBatchKeepActive(void);

static void VK_UI_DestroyImageStorageOnly(vk_ui_image_t *image)
{
    if (!image || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }

    VkDevice device = vk_ui.ctx->device;

    if (image->view) {
        vkDestroyImageView(device, image->view, NULL);
        image->view = VK_NULL_HANDLE;
    }

    if (image->image) {
        if (vk_ui.upload_batch_count) {
            VK_UI_FlushUploadBatchKeepActive();
        }
        for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
            vk_ui_frame_buffers_t *frame = &vk_ui.frame_buffers[i];
            for (uint32_t j = 0; j < frame->pending_image_upload_count; ++j) {
                if (frame->pending_image_uploads[j].image == image->image) {
                    frame->pending_image_uploads[j].image = VK_NULL_HANDLE;
                }
            }
        }
        VkImage handle = image->image;
        vkDestroyImage(device, handle, NULL);
        VK_Alloc_FreeImage(vk_ui.ctx, handle);
        image->image = VK_NULL_HANDLE;
    }

    image->image_memory = VK_NULL_HANDLE;
    image->mip_levels = 0;
}

static void VK_UI_DestroyImageResources(vk_ui_image_t *image)
{
    if (!image || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }

    VkDevice device = vk_ui.ctx->device;

    if (vk_ui.descriptor_pool && vk_ui.descriptor_set_layout && image->descriptor_set) {
        vkFreeDescriptorSets(device, vk_ui.descriptor_pool, 1, &image->descriptor_set);
        image->descriptor_set = VK_NULL_HANDLE;
    }

    VK_UI_DestroyImageStorageOnly(image);

    if (image->pbr_normal_image || image->pbr_normal_view) {
        VK_PBR_DestroyImage(&image->pbr_normal_image, &image->pbr_normal_memory, &image->pbr_normal_view);
    }
    if (image->pbr_orm_image || image->pbr_orm_view) {
        VK_PBR_DestroyImage(&image->pbr_orm_image, &image->pbr_orm_memory, &image->pbr_orm_view);
    }
    image->pbr_flags = 0;
    image->pbr_built_mode = 0;
    image->pbr_vram_bytes = 0;
    if (vk_ui.images && image >= vk_ui.images &&
        (uint32_t)(image - vk_ui.images) < vk_ui.image_capacity) {
        R_Material_UnregisterHandle((qhandle_t)(image - vk_ui.images));
    }
}

static vk_ui_image_t *VK_UI_ImageForHandle(qhandle_t handle)
{
    if (handle <= 0 || (uint32_t)handle >= vk_ui.image_capacity) {
        return NULL;
    }

    vk_ui_image_t *image = &vk_ui.images[handle];
    if (!image->in_use) {
        return NULL;
    }

    return image;
}

static bool VK_UI_EnsureImageCapacity(uint32_t needed)
{
    if (needed < vk_ui.image_capacity) {
        return true;
    }

    uint32_t new_capacity;
    if (!VK_UI_GrowCapacityPast(vk_ui.image_capacity, needed,
                                VK_UI_INITIAL_IMAGE_CAPACITY, &new_capacity,
                                "image")) {
        return false;
    }

    size_t new_size;
    if (!VK_UI_ArrayBytes(sizeof(*vk_ui.images), new_capacity, &new_size,
                          "image")) {
        return false;
    }

    size_t old_size;
    if (!VK_UI_ArrayBytes(sizeof(*vk_ui.images), vk_ui.image_capacity, &old_size,
                          "image")) {
        return false;
    }

    void *new_images = realloc(vk_ui.images, new_size);
    if (!new_images) {
        Com_SetLastError("Vulkan UI: out of memory for image handles");
        return false;
    }

    memset((byte *)new_images + old_size, 0, new_size - old_size);

    vk_ui.images = new_images;
    vk_ui.image_capacity = new_capacity;

    return true;
}

static vk_ui_image_t *VK_UI_AllocImageSlot(qhandle_t *out_handle)
{
    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        if (!vk_ui.images[i].in_use) {
            vk_ui.images[i].in_use = true;
            if (out_handle) {
                *out_handle = (qhandle_t)i;
            }
            return &vk_ui.images[i];
        }
    }

    uint32_t handle = vk_ui.image_capacity;
    if (!VK_UI_EnsureImageCapacity(handle)) {
        return NULL;
    }

    vk_ui.images[handle].in_use = true;

    if (out_handle) {
        *out_handle = (qhandle_t)handle;
    }

    return &vk_ui.images[handle];
}

static uint64_t VK_UI_HashImageKey(const char *name, imagetype_t type)
{
    uint64_t h = 14695981039346656037ULL ^ ((uint64_t)(uint32_t)type * 1099511628211ULL);
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        h ^= (uint64_t)*p;
        h *= 1099511628211ULL;
    }
    return h ? h : 1ULL;
}

static bool VK_UI_NameTableRehash(uint32_t new_cap)
{
    vk_ui_name_entry_t *entries = calloc(new_cap, sizeof(*entries));
    if (!entries) {
        return false;
    }
    const uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < vk_ui.name_table_capacity; ++i) {
        const vk_ui_name_entry_t *src = &vk_ui.name_table[i];
        if (src->state != 1u) {
            continue;
        }
        uint32_t idx = (uint32_t)src->hash & mask;
        while (entries[idx].state == 1u) {
            idx = (idx + 1u) & mask;
        }
        entries[idx] = *src;
    }
    free(vk_ui.name_table);
    vk_ui.name_table = entries;
    vk_ui.name_table_capacity = new_cap;
    vk_ui.name_table_used = vk_ui.name_table_count;
    return true;
}

static void VK_UI_NameTableInsert(qhandle_t handle)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
    if (!image || !image->name[0]) {
        return;
    }
    if (!vk_ui.name_table_capacity ||
        (vk_ui.name_table_used + 1u) * 10u >= vk_ui.name_table_capacity * 7u) {
        uint32_t new_cap = vk_ui.name_table_capacity
            ? vk_ui.name_table_capacity * 2u : 256u;
        if (vk_ui.name_table_capacity &&
            vk_ui.name_table_count * 4u < vk_ui.name_table_capacity) {
            new_cap = vk_ui.name_table_capacity;
        }
        if (!VK_UI_NameTableRehash(new_cap)) {
            return;
        }
    }
    const uint64_t hash = VK_UI_HashImageKey(image->name, image->type);
    const uint32_t mask = vk_ui.name_table_capacity - 1u;
    uint32_t idx = (uint32_t)hash & mask;
    uint32_t first_tomb = UINT32_MAX;
    for (;;) {
        vk_ui_name_entry_t *e = &vk_ui.name_table[idx];
        if (e->state == 0u) {
            vk_ui_name_entry_t *dst = (first_tomb != UINT32_MAX)
                ? &vk_ui.name_table[first_tomb] : e;
            if (dst->state == 0u) {
                vk_ui.name_table_used++;
            }
            dst->handle = handle;
            dst->hash = hash;
            dst->state = 1u;
            vk_ui.name_table_count++;
            return;
        }
        if (e->state == 1u && e->handle == handle) {
            e->hash = hash;
            return;
        }
        if (e->state == 2u && first_tomb == UINT32_MAX) {
            first_tomb = idx;
        }
        idx = (idx + 1u) & mask;
    }
}

static void VK_UI_NameTableRemove(qhandle_t handle, const char *name, imagetype_t type)
{
    if (!vk_ui.name_table_capacity || !vk_ui.name_table_count || !name || !*name) {
        return;
    }
    const uint64_t hash = VK_UI_HashImageKey(name, type);
    const uint32_t mask = vk_ui.name_table_capacity - 1u;
    uint32_t idx = (uint32_t)hash & mask;
    for (uint32_t probe = 0; probe < vk_ui.name_table_capacity; ++probe) {
        vk_ui_name_entry_t *e = &vk_ui.name_table[idx];
        if (e->state == 0u) {
            return;
        }
        if (e->state == 1u && e->handle == handle) {
            e->state = 2u;
            e->handle = 0;
            e->hash = 0;
            vk_ui.name_table_count--;
            return;
        }
        idx = (idx + 1u) & mask;
    }
}

static vk_ui_image_t *VK_UI_FindImageByName(const char *name, imagetype_t type)
{
    if (!name || !*name) {
        return NULL;
    }

    if (vk_ui.name_table_capacity && vk_ui.name_table_count) {
        const uint64_t hash = VK_UI_HashImageKey(name, type);
        const uint32_t mask = vk_ui.name_table_capacity - 1u;
        uint32_t idx = (uint32_t)hash & mask;
        for (uint32_t probe = 0; probe < vk_ui.name_table_capacity; ++probe) {
            const vk_ui_name_entry_t *e = &vk_ui.name_table[idx];
            if (e->state == 0u) {
                return NULL;
            }
            if (e->state == 1u && e->hash == hash) {
                vk_ui_image_t *img = VK_UI_ImageForHandle(e->handle);
                if (img && img->type == type && !strcmp(img->name, name)) {
                    return img;
                }
            }
            idx = (idx + 1u) & mask;
        }
        return NULL;
    }

    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        vk_ui_image_t *image = &vk_ui.images[i];
        if (!image->in_use) {
            continue;
        }

        if (image->type != type) {
            continue;
        }

        if (!strcmp(image->name, name)) {
            return image;
        }
    }

    return NULL;
}

static bool VK_UI_BeginImmediate(VkCommandBuffer *out_cmd)
{
    if (!vk_ui.ctx || !vk_ui.ctx->command_pool) {
        Com_SetLastError("Vulkan UI: command pool is not available");
        return false;
    }

    VkCommandBufferAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk_ui.ctx->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };

    if (!VK_UI_Check(vkAllocateCommandBuffers(vk_ui.ctx->device, &alloc_info, out_cmd),
                     "vkAllocateCommandBuffers")) {
        return false;
    }

    VkCommandBufferBeginInfo begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };

    if (!VK_UI_Check(vkBeginCommandBuffer(*out_cmd, &begin_info), "vkBeginCommandBuffer")) {
        vkFreeCommandBuffers(vk_ui.ctx->device, vk_ui.ctx->command_pool, 1, out_cmd);
        *out_cmd = VK_NULL_HANDLE;
        return false;
    }

    return true;
}

static bool VK_UI_EndImmediate(VkCommandBuffer cmd)
{
    if (!VK_UI_Check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer")) {
        vkFreeCommandBuffers(vk_ui.ctx->device, vk_ui.ctx->command_pool, 1, &cmd);
        return false;
    }

    VkSubmitInfo submit_info = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };

    if (!VK_UI_Check(vkQueueSubmit(vk_ui.ctx->graphics_queue, 1, &submit_info, VK_NULL_HANDLE),
                     "vkQueueSubmit")) {
        vkFreeCommandBuffers(vk_ui.ctx->device, vk_ui.ctx->command_pool, 1, &cmd);
        return false;
    }

    VK_Debug_RecordWaitIdle(false);
    if (!VK_UI_Check(vkQueueWaitIdle(vk_ui.ctx->graphics_queue), "vkQueueWaitIdle")) {
        vkFreeCommandBuffers(vk_ui.ctx->device, vk_ui.ctx->command_pool, 1, &cmd);
        return false;
    }

    vkFreeCommandBuffers(vk_ui.ctx->device, vk_ui.ctx->command_pool, 1, &cmd);
    return true;
}

static bool VK_UI_SupportsLinearMipmapBlit(void) {
  if (!vk_ui.ctx || !vk_ui.ctx->physical_device) {
    return false;
  }
  if (!vk_ui.linear_mipmap_blit_queried) {
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(vk_ui.ctx->physical_device,
                                        VK_FORMAT_R8G8B8A8_UNORM, &properties);
    const VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    vk_ui.linear_mipmap_blit_supported =
        (properties.optimalTilingFeatures & required) == required;
    vk_ui.linear_mipmap_blit_queried = true;
  }
  return vk_ui.linear_mipmap_blit_supported;
}

static uint32_t VK_UI_ImageMipLevelCount(const vk_ui_image_t *image, int width,
                                         int height) {
  // GL_Upload32 generates a full mip chain only for material textures.
  // Preserve that contract: fonts, pictures, and raw updates retain their
  // single level, while walls/skins avoid aliasing during scaled rendering.
  if (!image || (image->type != IT_WALL && image->type != IT_SKIN &&
                 !(image->flags & IF_MIPMAP)) ||
      !VK_UI_SupportsLinearMipmapBlit()) {
    return 1;
  }

  uint32_t levels = 1;
  while (width > 1 || height > 1) {
    width = max(width >> 1, 1);
    height = max(height >> 1, 1);
    ++levels;
  }
  return levels;
}

static inline VkFormat VK_UI_ImageFormat(const vk_ui_image_t *image)
{
    return (image && image->format != VK_FORMAT_UNDEFINED)
        ? image->format : VK_FORMAT_R8G8B8A8_UNORM;
}

static inline size_t VK_UI_ImageBytesPerPixel(const vk_ui_image_t *image)
{
    return (image && image->bytes_per_pixel) ? (size_t)image->bytes_per_pixel : 4u;
}

static bool VK_UI_SupportsStorageFormat(VkFormat format)
{
    if (!vk_ui.ctx || !vk_ui.ctx->physical_device) {
        return false;
    }
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_ui.ctx->physical_device, format, &props);
    return (props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
}

static bool vk_ui_srgb_lut_ready = false;
static float vk_ui_srgb_to_lin_lut[256];
static byte  vk_ui_lin_to_srgb_lut[4097];

static void VK_UI_EnsureSrgbLut(void)
{
    if (vk_ui_srgb_lut_ready)
        return;
    for (int i = 0; i < 256; ++i)
        vk_ui_srgb_to_lin_lut[i] = R_Hdr_SrgbToLinear((float)i * (1.0f / 255.0f));
    for (int i = 0; i <= 4096; ++i) {
        float lin = (float)i * (1.0f / 4096.0f);
        int enc = (int)(R_Hdr_LinearToSrgb(lin) * 255.0f + 0.5f);
        vk_ui_lin_to_srgb_lut[i] = (byte)Q_clip(enc, 0, 255);
    }
    vk_ui_srgb_lut_ready = true;
}

static bool VK_UI_UseSrgbFormat(imagetype_t type, imageflags_t flags)
{
    if (!VK_IsLinearPipeline())
        return false;
    if (flags & (IF_NO_COLOR_ADJUST | IF_LINEAR | IF_SCRAP))
        return false;
    if (flags & IF_SRGB)
        return true;
    return (type == IT_WALL || type == IT_SKIN || type == IT_SPRITE || type == IT_SKY);
}

static void VK_UI_BoxDownsampleSrgbRGBA(const byte *src, int src_w, int src_h,
                                        byte *dst, int dst_w, int dst_h)
{
    VK_UI_EnsureSrgbLut();
    for (int y = 0; y < dst_h; ++y) {
        const int y0 = min(y * 2, src_h - 1);
        const int y1 = min(y0 + 1, src_h - 1);
        for (int x = 0; x < dst_w; ++x) {
            const int x0 = min(x * 2, src_w - 1);
            const int x1 = min(x0 + 1, src_w - 1);
            const byte *p00 = src + ((size_t)y0 * (size_t)src_w + (size_t)x0) * 4u;
            const byte *p10 = src + ((size_t)y0 * (size_t)src_w + (size_t)x1) * 4u;
            const byte *p01 = src + ((size_t)y1 * (size_t)src_w + (size_t)x0) * 4u;
            const byte *p11 = src + ((size_t)y1 * (size_t)src_w + (size_t)x1) * 4u;
            byte *out = dst + ((size_t)y * (size_t)dst_w + (size_t)x) * 4u;
            for (int c = 0; c < 3; ++c) {
                float avg = 0.25f * (vk_ui_srgb_to_lin_lut[p00[c]] +
                                     vk_ui_srgb_to_lin_lut[p10[c]] +
                                     vk_ui_srgb_to_lin_lut[p01[c]] +
                                     vk_ui_srgb_to_lin_lut[p11[c]]);
                int idx = (int)(avg * 4096.0f + 0.5f);
                out[c] = vk_ui_lin_to_srgb_lut[Q_clip(idx, 0, 4096)];
            }
            out[3] = (byte)((p00[3] + p10[3] + p01[3] + p11[3] + 2) >> 2);
        }
    }
}

static VkFormat VK_UI_CompressedVkFormatForColorSpace(r_tex_compressed_fmt_t fmt, bool use_srgb)
{
    if (!vk_ui.ctx || !vk_ui.ctx->physical_device || !vk_ui.ctx->bc_compression_supported) {
        return VK_FORMAT_UNDEFINED;
    }
    VkFormat vk_fmt = VK_FORMAT_UNDEFINED;
    switch (fmt) {
    case R_TEX_FMT_BC1_RGB:   vk_fmt = use_srgb ? VK_FORMAT_BC1_RGB_SRGB_BLOCK  : VK_FORMAT_BC1_RGB_UNORM_BLOCK;  break;
    case R_TEX_FMT_BC1_RGBA:  vk_fmt = use_srgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK; break;
    case R_TEX_FMT_BC2:       vk_fmt = use_srgb ? VK_FORMAT_BC2_SRGB_BLOCK      : VK_FORMAT_BC2_UNORM_BLOCK;      break;
    case R_TEX_FMT_BC3:       vk_fmt = use_srgb ? VK_FORMAT_BC3_SRGB_BLOCK      : VK_FORMAT_BC3_UNORM_BLOCK;      break;
    case R_TEX_FMT_BC4_UNORM: vk_fmt = VK_FORMAT_BC4_UNORM_BLOCK; break;
    case R_TEX_FMT_BC5_UNORM: vk_fmt = VK_FORMAT_BC5_UNORM_BLOCK; break;
    case R_TEX_FMT_BC6H_UF16: vk_fmt = VK_FORMAT_BC6H_UFLOAT_BLOCK; break;
    case R_TEX_FMT_BC6H_SF16: vk_fmt = VK_FORMAT_BC6H_SFLOAT_BLOCK; break;
    case R_TEX_FMT_BC7:       vk_fmt = use_srgb ? VK_FORMAT_BC7_SRGB_BLOCK      : VK_FORMAT_BC7_UNORM_BLOCK;      break;
    default:                  return VK_FORMAT_UNDEFINED;
    }
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_ui.ctx->physical_device, vk_fmt, &props);
    if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        return VK_FORMAT_UNDEFINED;
    }
    return vk_fmt;
}

static VkFormat VK_UI_CompressedVkFormat(r_tex_compressed_fmt_t fmt)
{
    if (!vk_ui.ctx || !vk_ui.ctx->physical_device || !vk_ui.ctx->bc_compression_supported) {
        return VK_FORMAT_UNDEFINED;
    }
    const unsigned idx = (unsigned)fmt;
    if (idx < q_countof(vk_ui.compressed_fmt_cache) &&
        (vk_ui.compressed_fmt_queried_mask & (1u << idx))) {
        return vk_ui.compressed_fmt_cache[idx];
    }
    VkFormat vk_fmt = VK_FORMAT_UNDEFINED;
    switch (fmt) {
    case R_TEX_FMT_BC1_RGB:   vk_fmt = VK_FORMAT_BC1_RGB_UNORM_BLOCK; break;
    case R_TEX_FMT_BC1_RGBA:  vk_fmt = VK_FORMAT_BC1_RGBA_UNORM_BLOCK; break;
    case R_TEX_FMT_BC2:       vk_fmt = VK_FORMAT_BC2_UNORM_BLOCK; break;
    case R_TEX_FMT_BC3:       vk_fmt = VK_FORMAT_BC3_UNORM_BLOCK; break;
    case R_TEX_FMT_BC4_UNORM: vk_fmt = VK_FORMAT_BC4_UNORM_BLOCK; break;
    case R_TEX_FMT_BC5_UNORM: vk_fmt = VK_FORMAT_BC5_UNORM_BLOCK; break;
    case R_TEX_FMT_BC6H_UF16: vk_fmt = VK_FORMAT_BC6H_UFLOAT_BLOCK; break;
    case R_TEX_FMT_BC6H_SF16: vk_fmt = VK_FORMAT_BC6H_SFLOAT_BLOCK; break;
    case R_TEX_FMT_BC7:       vk_fmt = VK_FORMAT_BC7_UNORM_BLOCK; break;
    default:                  return VK_FORMAT_UNDEFINED;
    }
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(vk_ui.ctx->physical_device, vk_fmt, &props);
    if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        vk_fmt = VK_FORMAT_UNDEFINED;
    }
    if (idx < q_countof(vk_ui.compressed_fmt_cache)) {
        vk_ui.compressed_fmt_cache[idx] = vk_fmt;
        vk_ui.compressed_fmt_queried_mask |= (1u << idx);
    }
    return vk_fmt;
}

static bool VK_UI_CreateImageStorage(vk_ui_image_t *image, int width, int height)
{
    VkDevice device = VK_UI_Device();
    const VkFormat format = VK_UI_ImageFormat(image);
    const bool is_compressed = (format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK &&
                                format <= VK_FORMAT_BC7_SRGB_BLOCK);
    if (!is_compressed) {
        image->mip_levels = (format == VK_FORMAT_R8G8B8A8_UNORM ||
                             format == VK_FORMAT_R8G8B8A8_SRGB)
            ? VK_UI_ImageMipLevelCount(image, width, height) : 1u;
    } else if (image->mip_levels == 0) {
        image->mip_levels = 1u;
    }

    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!is_compressed) {
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (image->storage_image) {
        if (VK_UI_SupportsStorageFormat(format)) {
            usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        } else {
            image->storage_image = false;
        }
    }

    VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {
            .width = (uint32_t)width,
            .height = (uint32_t)height,
            .depth = 1,
        },
        .mipLevels = image->mip_levels,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    if (!VK_UI_Check(vkCreateImage(device, &image_info, NULL, &image->image),
                     "vkCreateImage")) {
        return false;
    }

    if (!VK_Alloc_BindImageTracked(vk_ui.ctx, image->image,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &image->image_memory, "UI image")) {
        vkDestroyImage(device, image->image, NULL);
        image->image = VK_NULL_HANDLE;
        image->image_memory = VK_NULL_HANDLE;
        return false;
    }

    VkImageViewCreateInfo view_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = image->mip_levels,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    if (!VK_UI_Check(vkCreateImageView(device, &view_info, NULL, &image->view),
                     "vkCreateImageView")) {
        VkImage handle = image->image;
        vkDestroyImage(device, handle, NULL);
        VK_Alloc_FreeImage(vk_ui.ctx, handle);
        image->image = VK_NULL_HANDLE;
        image->image_memory = VK_NULL_HANDLE;
        return false;
    }

    return true;
}

static bool VK_UI_AllocDescriptorSet(vk_ui_image_t *image)
{
    if (image->descriptor_set) {
        return true;
    }

    VkDescriptorSetAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_ui.descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &vk_ui.descriptor_set_layout,
    };

    if (!VK_UI_Check(vkAllocateDescriptorSets(vk_ui.ctx->device, &alloc_info, &image->descriptor_set),
                     "vkAllocateDescriptorSets")) {
        image->descriptor_set = VK_NULL_HANDLE;
        return false;
    }

    return true;
}

VkDescriptorSet VK_UI_CreateExternalImageDescriptor(VkImageView view,
                                                     VkImageLayout layout)
{
    return VK_UI_CreateExternalImageTripleDescriptor(
        view, layout, view, layout, view, layout);
}

VkDescriptorSet VK_UI_CreateExternalImagePairDescriptor(
    VkImageView first_view, VkImageLayout first_layout,
    VkImageView second_view, VkImageLayout second_layout)
{
    return VK_UI_CreateExternalImageTripleDescriptor(
        first_view, first_layout, second_view, second_layout,
        second_view, second_layout);
}

VkDescriptorSet VK_UI_CreateExternalImageTripleDescriptor(
    VkImageView first_view, VkImageLayout first_layout,
    VkImageView second_view, VkImageLayout second_layout,
    VkImageView third_view, VkImageLayout third_layout)
{
    return VK_UI_CreateExternalImageTripleDescriptorEx(
        first_view, first_layout, second_view, second_layout,
        third_view, third_layout, false);
}

VkDescriptorSet VK_UI_CreateExternalImageTripleDescriptorEx(
    VkImageView first_view, VkImageLayout first_layout,
    VkImageView second_view, VkImageLayout second_layout,
    VkImageView third_view, VkImageLayout third_layout,
    bool first_nearest)
{
    if (!vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device || !first_view ||
        !second_view || !third_view ||
        !vk_ui.descriptor_pool || !vk_ui.descriptor_set_layout ||
        !vk_ui.sampler_clamp || !vk_ui.sampler_nearest_clamp) {
        return VK_NULL_HANDLE;
    }

    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk_ui.descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &vk_ui.descriptor_set_layout,
    };
    if (!VK_UI_Check(vkAllocateDescriptorSets(vk_ui.ctx->device, &alloc_info,
                                              &set),
                     "vkAllocateDescriptorSets(external image)")) {
        return VK_NULL_HANDLE;
    }

    VkDescriptorImageInfo first_info = {
        .sampler = first_nearest ? vk_ui.sampler_nearest_clamp : vk_ui.sampler_clamp,
        .imageView = first_view,
        .imageLayout = first_layout,
    };
    VkDescriptorImageInfo second_info = {
        .sampler = vk_ui.sampler_clamp,
        .imageView = second_view,
        .imageLayout = second_layout,
    };
    VkDescriptorImageInfo third_info = {
        .sampler = vk_ui.sampler_clamp,
        .imageView = third_view,
        .imageLayout = third_layout,
    };
    VkWriteDescriptorSet writes[4] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &first_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &second_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &third_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = set,
            .dstBinding = 3,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &third_info,
        },
    };
    vkUpdateDescriptorSets(vk_ui.ctx->device, q_countof(writes), writes, 0, NULL);
    return set;
}

void VK_UI_UpdateExternalImageBinding(VkDescriptorSet set, uint32_t binding,
                                      VkImageView view, VkImageLayout layout,
                                      bool nearest)
{
    if (!vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device ||
        !set || !view || !vk_ui.sampler_clamp || !vk_ui.sampler_nearest_clamp) {
        return;
    }

    VkDescriptorImageInfo info = {
        .sampler = nearest ? vk_ui.sampler_nearest_clamp : vk_ui.sampler_clamp,
        .imageView = view,
        .imageLayout = layout,
    };
    VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = set,
        .dstBinding = binding,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &info,
    };
    vkUpdateDescriptorSets(vk_ui.ctx->device, 1, &write, 0, NULL);
}

void VK_UI_DestroyExternalImageDescriptor(VkDescriptorSet *set)
{
    if (!set || !*set || !vk_ui.initialized || !vk_ui.ctx ||
        !vk_ui.ctx->device || !vk_ui.descriptor_pool) {
        return;
    }
    vkFreeDescriptorSets(vk_ui.ctx->device, vk_ui.descriptor_pool, 1, set);
    *set = VK_NULL_HANDLE;
}

static void VK_UI_UpdateDescriptorSet(vk_ui_image_t *image)
{
    // Match GL_SetFilterAndRepeat: walls and skins always wrap (rerelease MD5
    // viewmodels rely on UVs outside 0..1), everything else clamps unless
    // IF_REPEAT is set.
    bool repeat = image->type == IT_WALL || image->type == IT_SKIN ||
                  (image->flags & IF_REPEAT);
    bool nearest = (image->flags & IF_NEAREST) != 0;
    if (image->flags & IF_LINEAR) {
        nearest = false;
    } else if (!nearest && image->type == IT_FONT) {
        nearest = !vk_bilerp_chars || vk_bilerp_chars->integer == 0;
    } else if (!nearest && image->type == IT_PIC) {
        int bilerp_pics = vk_bilerp_pics ? vk_bilerp_pics->integer : 0;
        nearest = (image->flags & IF_SCRAP) ? bilerp_pics <= 1 : bilerp_pics == 0;
    } else if (!nearest && image->type == IT_SKY) {
        nearest = !vk_bilerp_skies || vk_bilerp_skies->integer == 0;
    }
    VkSampler sampler;
    if (image->type == IT_WALL || image->type == IT_SKIN) {
        sampler = vk_ui.sampler_material_repeat;
    } else {
        sampler = nearest
            ? (repeat ? vk_ui.sampler_nearest_repeat : vk_ui.sampler_nearest_clamp)
            : (repeat ? vk_ui.sampler_repeat : vk_ui.sampler_clamp);
    }
    VkDescriptorImageInfo image_info = {
        .sampler = sampler,
        .imageView = image->view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo glow_info = image_info;
    vk_ui_image_t *glow = VK_UI_ImageForHandle(image->glow_image);
    if (glow && glow->view) {
        glow_info.imageView = glow->view;
    } else {
        vk_ui_image_t *fallback = VK_UI_ImageForHandle(vk_ui.white_image);
        // During creation of the white fallback itself, it is the only valid
        // image to use for both material bindings.
        glow_info.imageView = fallback && fallback->view
            ? fallback->view : image->view;
    }

    VkSampler pbr_smp = VK_PBR_GetLinearRepeatSampler();
    if (!pbr_smp) {
        pbr_smp = sampler;
    }
    VkImageView norm_view = image->pbr_normal_view
        ? image->pbr_normal_view : VK_PBR_GetFlatNormalView();
    if (!norm_view) {
        norm_view = glow_info.imageView;
    }
    VkImageView orm_view = image->pbr_orm_view
        ? image->pbr_orm_view : VK_PBR_GetDefaultOrmView();
    if (!orm_view) {
        orm_view = glow_info.imageView;
    }
    VkDescriptorImageInfo normal_info = {
        .sampler = pbr_smp,
        .imageView = norm_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkDescriptorImageInfo orm_info = {
        .sampler = pbr_smp,
        .imageView = orm_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };

    VkWriteDescriptorSet writes[4] = {
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = image->descriptor_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &image_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = image->descriptor_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &glow_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = image->descriptor_set,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &normal_info,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = image->descriptor_set,
            .dstBinding = 3,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &orm_info,
        },
    };

    vkUpdateDescriptorSets(vk_ui.ctx->device, q_countof(writes), writes, 0, NULL);
}

static void VK_UI_DestroySamplers(VkDevice device, VkSampler *repeat,
                                  VkSampler *clamp, VkSampler *nearest_repeat,
                                  VkSampler *nearest_clamp,
                                  VkSampler *material_repeat)
{
    if (!device) {
        return;
    }
    if (clamp && *clamp) {
        vkDestroySampler(device, *clamp, NULL);
        *clamp = VK_NULL_HANDLE;
    }
    if (nearest_clamp && *nearest_clamp) {
        vkDestroySampler(device, *nearest_clamp, NULL);
        *nearest_clamp = VK_NULL_HANDLE;
    }
    if (nearest_repeat && *nearest_repeat) {
        vkDestroySampler(device, *nearest_repeat, NULL);
        *nearest_repeat = VK_NULL_HANDLE;
    }
    if (repeat && *repeat) {
        vkDestroySampler(device, *repeat, NULL);
        *repeat = VK_NULL_HANDLE;
    }
    if (material_repeat && *material_repeat) {
        vkDestroySampler(device, *material_repeat, NULL);
        *material_repeat = VK_NULL_HANDLE;
    }
}

static float VK_UI_Anisotropy(void)
{
    if (!vk_ui.ctx || !vk_ui.ctx->sampler_anisotropy_supported ||
        !r_anisotropy) {
        return 1.0f;
    }
    return Cvar_ClampValue(r_anisotropy, 1.0f,
                           max(vk_ui.ctx->max_sampler_anisotropy, 1.0f));
}

static bool VK_UI_IsMaterialFilter(const char *filter)
{
    return filter && (!Q_stricmp(filter, "GL_NEAREST") ||
        !Q_stricmp(filter, "GL_LINEAR") ||
        !Q_stricmp(filter, "GL_NEAREST_MIPMAP_NEAREST") ||
        !Q_stricmp(filter, "GL_LINEAR_MIPMAP_NEAREST") ||
        !Q_stricmp(filter, "GL_NEAREST_MIPMAP_LINEAR") ||
        !Q_stricmp(filter, "GL_LINEAR_MIPMAP_LINEAR") ||
        !Q_stricmp(filter, "MAG_NEAREST"));
}

static void VK_UI_ConfigureMaterialSampler(VkSamplerCreateInfo *sampler_info)
{
    const char *filter = r_texture_filter ? r_texture_filter->string
                                          : "GL_LINEAR_MIPMAP_LINEAR";

    sampler_info->magFilter = VK_FILTER_LINEAR;
    sampler_info->minFilter = VK_FILTER_LINEAR;
    sampler_info->mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info->maxLod = VK_LOD_CLAMP_NONE;

    if (!Q_stricmp(filter, "GL_NEAREST")) {
        sampler_info->magFilter = VK_FILTER_NEAREST;
        sampler_info->minFilter = VK_FILTER_NEAREST;
        sampler_info->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler_info->maxLod = 0.0f;
    } else if (!Q_stricmp(filter, "GL_LINEAR")) {
        sampler_info->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler_info->maxLod = 0.0f;
    } else if (!Q_stricmp(filter, "GL_NEAREST_MIPMAP_NEAREST")) {
        sampler_info->magFilter = VK_FILTER_NEAREST;
        sampler_info->minFilter = VK_FILTER_NEAREST;
        sampler_info->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    } else if (!Q_stricmp(filter, "GL_LINEAR_MIPMAP_NEAREST")) {
        sampler_info->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    } else if (!Q_stricmp(filter, "GL_NEAREST_MIPMAP_LINEAR")) {
        sampler_info->magFilter = VK_FILTER_NEAREST;
        sampler_info->minFilter = VK_FILTER_NEAREST;
    } else if (!Q_stricmp(filter, "MAG_NEAREST")) {
        sampler_info->magFilter = VK_FILTER_NEAREST;
    }
}

static bool VK_UI_CreateSamplers(vk_context_t *ctx, VkSampler *out_repeat,
                                 VkSampler *out_clamp,
                                 VkSampler *out_nearest_repeat,
                                 VkSampler *out_nearest_clamp,
                                 VkSampler *out_material_repeat)
{
    if (!ctx || !ctx->device || !out_repeat || !out_clamp ||
        !out_nearest_repeat || !out_nearest_clamp || !out_material_repeat) {
        Com_SetLastError("Vulkan UI: sampler creation context is missing");
        return false;
    }

    *out_repeat = VK_NULL_HANDLE;
    *out_clamp = VK_NULL_HANDLE;
    *out_nearest_repeat = VK_NULL_HANDLE;
    *out_nearest_clamp = VK_NULL_HANDLE;
    *out_material_repeat = VK_NULL_HANDLE;

    const float anisotropy = VK_UI_Anisotropy();
    VkSamplerCreateInfo sampler_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .mipLodBias = 0.0f,
        .anisotropyEnable = VK_FALSE,
        .maxAnisotropy = 1.0f,
        .compareEnable = VK_FALSE,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .minLod = 0.0f,
        // Most UI views expose one mip, so their view bounds still clamp
        // sampling to level zero. The post-process bloom view deliberately
        // exposes its generated mip chain for textureLod in the final pass.
        .maxLod = VK_LOD_CLAMP_NONE,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        .unnormalizedCoordinates = VK_FALSE,
    };
    VkSamplerCreateInfo material_info = sampler_info;
    material_info.anisotropyEnable = anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    material_info.maxAnisotropy = anisotropy;

    if (!VK_UI_Check(vkCreateSampler(ctx->device, &sampler_info, NULL,
                                     out_repeat),
                     "vkCreateSampler(repeat)")) {
        goto fail;
    }

    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!VK_UI_Check(vkCreateSampler(ctx->device, &sampler_info, NULL,
                                     out_clamp),
                     "vkCreateSampler(clamp)")) {
        goto fail;
    }

    sampler_info.magFilter = VK_FILTER_NEAREST;
    sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if (!VK_UI_Check(vkCreateSampler(ctx->device, &sampler_info, NULL,
                                     out_nearest_repeat),
                     "vkCreateSampler(nearest repeat)")) {
        goto fail;
    }

    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (!VK_UI_Check(vkCreateSampler(ctx->device, &sampler_info, NULL,
                                     out_nearest_clamp),
                     "vkCreateSampler(nearest clamp)")) {
        goto fail;
    }

    VK_UI_ConfigureMaterialSampler(&material_info);
    if (!VK_UI_Check(vkCreateSampler(ctx->device, &material_info, NULL,
                                     out_material_repeat),
                     "vkCreateSampler(material repeat)")) {
        goto fail;
    }

    return true;

fail:
    VK_UI_DestroySamplers(ctx->device, out_repeat, out_clamp,
                          out_nearest_repeat, out_nearest_clamp,
                          out_material_repeat);
    return false;
}

static void VK_UI_RebindImageDescriptors(void)
{
    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        vk_ui_image_t *image = &vk_ui.images[i];
        if (image->in_use && image->view && image->descriptor_set) {
            VK_UI_UpdateDescriptorSet(image);
        }
    }
}

static void VK_UI_BilerpChanged(cvar_t *self)
{
    (void)self;
    if (!vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }

    // Descriptor-bound samplers may be referenced by an in-flight frame. This
    // is a rare user preference change, so drain safely before rebinding every
    // resident native UI image to its newly selected sampler.
    if (!VK_UI_Check(vkDeviceWaitIdle(vk_ui.ctx->device),
                     "vkDeviceWaitIdle(filter update)")) {
        return;
    }

    VK_UI_RebindImageDescriptors();
}

void VK_UI_SetImageFilterOverride(qhandle_t pic, bool nearest)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || !vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }

    const imageflags_t want_flag = nearest ? IF_NEAREST : IF_LINEAR;
    const imageflags_t clear_flag = nearest ? IF_LINEAR : IF_NEAREST;
    if ((image->flags & want_flag) && !(image->flags & clear_flag)) {
        return;
    }

    if (!VK_UI_Check(vkDeviceWaitIdle(vk_ui.ctx->device),
                     "vkDeviceWaitIdle(image filter override)")) {
        return;
    }

    image->flags = (image->flags & ~clear_flag) | want_flag;
    if (image->descriptor_set) {
        VK_UI_UpdateDescriptorSet(image);
    }
}

static void VK_UI_RecreateSamplers(const char *wait_label)
{
    if (!vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }

    if (!VK_UI_Check(vkDeviceWaitIdle(vk_ui.ctx->device), wait_label)) {
        return;
    }

    /* Keep sampler_repeat / sampler_clamp / sampler_nearest_* immutable for the
     * device lifetime because external post-process, refraction, history, and
     * 2D descriptors reference them directly. Only sampler_material_repeat
     * depends on r_texture_filter and r_anisotropy. */
    const float anisotropy = VK_UI_Anisotropy();
    VkSamplerCreateInfo material_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .mipLodBias = 0.0f,
        .anisotropyEnable = anisotropy > 1.0f ? VK_TRUE : VK_FALSE,
        .maxAnisotropy = anisotropy,
        .compareEnable = VK_FALSE,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        .minLod = 0.0f,
        .maxLod = VK_LOD_CLAMP_NONE,
        .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        .unnormalizedCoordinates = VK_FALSE,
    };
    VK_UI_ConfigureMaterialSampler(&material_info);

    VkSampler material_repeat = VK_NULL_HANDLE;
    if (!VK_UI_Check(vkCreateSampler(vk_ui.ctx->device, &material_info, NULL,
                                     &material_repeat),
                     "vkCreateSampler(material repeat)")) {
        return;
    }

    if (vk_ui.sampler_material_repeat) {
        vkDestroySampler(vk_ui.ctx->device, vk_ui.sampler_material_repeat, NULL);
    }
    vk_ui.sampler_material_repeat = material_repeat;
    vk_ui.sampler_generation++;
    VK_UI_RebindImageDescriptors();
}

static void VK_UI_AnisotropyChanged(cvar_t *self)
{
    (void)self;
    VK_UI_RecreateSamplers("vkDeviceWaitIdle(anisotropy update)");
}

static void VK_UI_TextureFilterChanged(cvar_t *self)
{
    (void)self;
    if (r_texture_filter &&
        !VK_UI_IsMaterialFilter(r_texture_filter->string)) {
        Com_WPrintf("Bad texture mode: %s\n", r_texture_filter->string);
        Cvar_Reset(r_texture_filter);
    }

    VK_UI_RecreateSamplers("vkDeviceWaitIdle(texture filter update)");
}

static void VK_UI_RegisterAnisotropyCvars(vk_context_t *ctx)
{
    const float default_anisotropy =
        ctx->sampler_anisotropy_supported
            ? max(ctx->max_sampler_anisotropy, 1.0f) : 1.0f;

    vk_anisotropy = Cvar_Get("vk_anisotropy", va("%g", default_anisotropy),
                             CVAR_ARCHIVE);
    r_anisotropy = Cvar_Get("r_anisotropy", vk_anisotropy->string,
                            CVAR_ARCHIVE);

    R_CvarSync_Register(r_anisotropy, vk_anisotropy, VK_UI_AnisotropyChanged);
}

static void VK_UI_UnregisterAnisotropyCvars(void)
{
    R_CvarSync_Unregister(r_anisotropy, vk_anisotropy);
    vk_anisotropy = NULL;
    r_anisotropy = NULL;
}

static void VK_UI_RegisterTextureFilterCvars(void)
{
    vk_gl_texturemode_legacy = Cvar_Get("gl_texturemode",
                                        "GL_LINEAR_MIPMAP_LINEAR",
                                        CVAR_ARCHIVE);
    r_texture_filter = Cvar_Get("r_texture_filter",
                                vk_gl_texturemode_legacy->default_string,
                                CVAR_ARCHIVE);

    R_CvarSync_Register(r_texture_filter, vk_gl_texturemode_legacy,
                        VK_UI_TextureFilterChanged);
}

static void VK_UI_UnregisterTextureFilterCvars(void)
{
    R_CvarSync_Unregister(r_texture_filter, vk_gl_texturemode_legacy);
    vk_gl_texturemode_legacy = NULL;
    r_texture_filter = NULL;
}

static void VK_UI_RegisterTextureSaturationCvars(void)
{
    vk_gl_saturation_legacy = Cvar_Get("gl_saturation", "1", CVAR_FILES);
    r_texture_saturation = Cvar_Get("r_texture_saturation",
                                    vk_gl_saturation_legacy->string,
                                    CVAR_ARCHIVE | CVAR_FILES);

    R_CvarSync_Register(r_texture_saturation, vk_gl_saturation_legacy, NULL);
    vk_invert = Cvar_Get("vk_invert", "0", CVAR_FILES | CVAR_ARCHIVE);
}

static void VK_UI_UnregisterTextureSaturationCvars(void)
{
    R_CvarSync_Unregister(r_texture_saturation, vk_gl_saturation_legacy);
    vk_gl_saturation_legacy = NULL;
    r_texture_saturation = NULL;
    vk_invert = NULL;
}

static void VK_UI_UpdateHardwareGamma(void)
{
    if (!(r_config.flags & QVF_GAMMARAMP) || !vk_r_gamma || !vid ||
        !vid->update_gamma) {
        return;
    }

    byte lut[256];
    R_Gamma_BuildTable8(R_Gamma_Clamp(vk_r_gamma->value), 0, lut);
    vid->update_gamma(lut);
}

static void VK_UI_GammaChanged(cvar_t *self)
{
    (void)self;
    VK_UI_UpdateHardwareGamma();
}

static void VK_UI_RegisterGammaCvars(void)
{
    vk_r_gamma = Cvar_Get("r_gamma", "1", CVAR_ARCHIVE);
    vk_vid_gamma_legacy = Cvar_Get("vid_gamma", vk_r_gamma->string,
                                   CVAR_NOARCHIVE);

    // Vulkan always applies display gamma via hardware ramp or real-time
    // post-process shader, so changing r_gamma / vid_gamma never reloads images.
    vk_r_gamma->flags &= ~CVAR_FILES;
    vk_vid_gamma_legacy->flags &= ~CVAR_FILES;

    R_CvarSync_Register(vk_r_gamma, vk_vid_gamma_legacy, VK_UI_GammaChanged);
    VK_UI_UpdateHardwareGamma();
}

static void VK_UI_UnregisterGammaCvars(void)
{
    R_CvarSync_Unregister(vk_r_gamma, vk_vid_gamma_legacy);
    R_CvarSync_Unregister(r_picmip_filter, r_picmip_filter_legacy);
    r_picmip_filter_legacy = NULL;
    vk_r_gamma = NULL;
    vk_vid_gamma_legacy = NULL;
}

static void VK_UI_TransitionImageMipRange(
    VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
    VkImageLayout new_layout, uint32_t base_mip_level, uint32_t level_count,
    VkAccessFlags src_access, VkAccessFlags dst_access,
    VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = base_mip_level,
            .levelCount = level_count,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcAccessMask = src_access,
        .dstAccessMask = dst_access,
    };
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL,
                         1, &barrier);
}

#if UINTPTR_MAX > 0xffffffffu
#define VK_UI_UPLOAD_BATCH_CAPACITY (48u * 1024u * 1024u)
#else
#define VK_UI_UPLOAD_BATCH_CAPACITY (16u * 1024u * 1024u)
#endif

void VK_UI_BeginUploadBatch(void)
{
    if (!vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }
    vk_ui.upload_batch_active = true;
}

void VK_UI_FlushUploadBatch(void)
{
    if (vk_ui.upload_batch_cmd && vk_ui.upload_batch_count) {
        (void)VK_UI_EndImmediate(vk_ui.upload_batch_cmd);
        vk_ui.upload_batch_cmd = VK_NULL_HANDLE;
        vk_ui.upload_batch_count = 0;
        vk_ui.upload_batch_staging_used = 0;
    } else if (vk_ui.upload_batch_cmd) {
        vkEndCommandBuffer(vk_ui.upload_batch_cmd);
        vkFreeCommandBuffers(vk_ui.ctx->device, vk_ui.ctx->command_pool, 1,
                             &vk_ui.upload_batch_cmd);
        vk_ui.upload_batch_cmd = VK_NULL_HANDLE;
        vk_ui.upload_batch_staging_used = 0;
    }
    vk_ui.upload_batch_active = false;
}

void VK_UI_TouchImage(qhandle_t handle)
{
    vk_ui_image_t *img = VK_UI_ImageForHandle(handle);
    if (!img) {
        return;
    }
    img->last_reg_seq = vk_ui.registration_sequence;
    if (img->glow_image) {
        vk_ui_image_t *glow = VK_UI_ImageForHandle(img->glow_image);
        if (glow) {
            glow->last_reg_seq = vk_ui.registration_sequence;
        }
    }
}

static void VK_UI_DrainMipStreaming(void);

void VK_UI_BeginRegistration(void)
{
    if (!vk_ui.initialized) {
        return;
    }
    VK_UI_DrainMipStreaming();
    vk_ui.registration_sequence++;
    if (vk_ui.registration_sequence <= 0) {
        vk_ui.registration_sequence = 1;
    }
}

void VK_UI_EndRegistration(void)
{
    if (!vk_ui.initialized || !vk_ui.images || vk_ui.image_capacity <= 1u) {
        return;
    }

    VK_UI_DrainMipStreaming();

    const uint64_t cur_fs_gen = R_TexLru_GetFsGeneration();
    uint64_t budget_bytes = 0;
    if (vk_r_texture_lru_mb) {
        if (vk_r_texture_lru_mb->integer < 0) {
            uint32_t vram_mib = vk_ui.ctx ? vk_ui.ctx->local_vram_mib : 0u;
            budget_bytes = R_TexLru_DefaultBudgetBytes(sizeof(void *) == 8, vram_mib);
        } else if (vk_r_texture_lru_mb->integer > 0) {
            budget_bytes = (uint64_t)vk_r_texture_lru_mb->integer * 1024ULL * 1024ULL;
        }
    }

    r_lru_candidate_t *cands = NULL;
    uint32_t cand_count = 0;
    if (budget_bytes > 0) {
        cands = malloc((size_t)vk_ui.image_capacity * sizeof(*cands));
    }

    qhandle_t *to_evict = malloc((size_t)vk_ui.image_capacity * sizeof(*to_evict));
    uint32_t evict_count = 0;

    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        vk_ui_image_t *img = &vk_ui.images[i];
        if (!img->in_use || img->internal_glowmap)
            continue;
        if ((qhandle_t)i == vk_ui.white_image ||
            (qhandle_t)i == vk_ui.missing_image ||
            (qhandle_t)i == vk_ui.raw_image)
            continue;
        if (img->flags & (IF_PERMANENT | IF_SCRAP))
            continue;
        if (img->last_reg_seq == vk_ui.registration_sequence)
            continue;

        bool force_evict = (img->fs_generation != cur_fs_gen) || !cands;
        if (force_evict) {
            if (to_evict) to_evict[evict_count++] = (qhandle_t)i;
        } else {
            uint64_t est = img->gpu_bytes
                ? (uint64_t)img->gpu_bytes
                : (uint64_t)max(img->width, 1) * (uint64_t)max(img->height, 1) * 4ULL;
            cands[cand_count++] = (r_lru_candidate_t) {
                .item_index = i,
                .last_registration_seq = (uint32_t)max(img->last_reg_seq, 0),
                .estimated_bytes = est,
                .keep = false,
            };
        }
    }

    uint32_t retained = 0, evicted_lru = 0;
    if (cands && cand_count > 0) {
        R_TexLru_SelectRetained(cands, cand_count, budget_bytes, &retained, &evicted_lru);
        for (uint32_t k = 0; k < cand_count; ++k) {
            if (!cands[k].keep && to_evict) {
                to_evict[evict_count++] = (qhandle_t)cands[k].item_index;
            }
        }
    }
    free(cands);

    if (evict_count > 0) {
        if (vk_ui.ctx && vk_ui.ctx->device) {
            vkDeviceWaitIdle(vk_ui.ctx->device);
        }
        for (uint32_t k = 0; k < evict_count; ++k) {
            VK_Entity_OnImageEvicted(to_evict[k]);
            VK_UI_UnregisterImage(to_evict[k]);
        }
    }
    free(to_evict);

    if (evict_count || retained) {
        Com_DPrintf("VK_UI_EndRegistration: evicted=%u retained=%u (budget=%.1f MiB)\n",
                    evict_count, retained, (double)budget_bytes / (1024.0 * 1024.0));
    }
    VK_UI_UpdateAssetResidency(evict_count);
}

static bool VK_UI_FlushUploadBatchKeepActive(void)
{
    if (!vk_ui.upload_batch_cmd || !vk_ui.upload_batch_count) {
        return true;
    }
    bool ok = VK_UI_EndImmediate(vk_ui.upload_batch_cmd);
    vk_ui.upload_batch_cmd = VK_NULL_HANDLE;
    vk_ui.upload_batch_count = 0;
    vk_ui.upload_batch_staging_used = 0;
    return ok;
}

bool VK_UI_DrainUploadBatch(void)
{
    return VK_UI_FlushUploadBatchKeepActive();
}

static bool VK_UI_RecordUploadImageCommands(VkCommandBuffer cmd,
                                            VkBuffer staging_buffer,
                                            VkDeviceSize staging_offset,
                                            vk_ui_image_t *image,
                                            int width, int height,
                                            VkImageLayout old_layout)
{
  const uint32_t mip_levels = max(image->mip_levels, 1u);
  const VkPipelineStageFlags old_stage =
      old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
          ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
          : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  const VkAccessFlags old_access =
      old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
          ? VK_ACCESS_SHADER_READ_BIT
          : 0;
  VK_UI_TransitionImageMipRange(
      cmd, image->image, old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
      mip_levels, old_access, VK_ACCESS_TRANSFER_WRITE_BIT, old_stage,
      VK_PIPELINE_STAGE_TRANSFER_BIT);

  VkBufferImageCopy copy_region = {
      .bufferOffset = staging_offset,
      .bufferRowLength = 0,
      .bufferImageHeight = 0,
      .imageSubresource =
          {
              .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
              .mipLevel = 0,
              .baseArrayLayer = 0,
              .layerCount = 1,
          },
      .imageOffset = {0, 0, 0},
      .imageExtent =
          {
              .width = (uint32_t)width,
              .height = (uint32_t)height,
              .depth = 1,
          },
  };

  vkCmdCopyBufferToImage(cmd, staging_buffer, image->image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy_region);

  for (uint32_t level = 1; level < mip_levels; ++level) {
    VK_UI_TransitionImageMipRange(
        cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, level - 1, 1,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    const int src_width = max(width >> (level - 1), 1);
    const int src_height = max(height >> (level - 1), 1);
    const int dst_width = max(width >> level, 1);
    const int dst_height = max(height >> level, 1);
    VkImageBlit blit = {
        .srcSubresource =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel = level - 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .srcOffsets =
            {
                {0, 0, 0},
                {src_width, src_height, 1},
            },
        .dstSubresource =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel = level,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .dstOffsets =
            {
                {0, 0, 0},
                {dst_width, dst_height, 1},
            },
    };
    vkCmdBlitImage(cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_LINEAR);
  }

  if (mip_levels > 1) {
    VK_UI_TransitionImageMipRange(
        cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, mip_levels - 1,
        VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
  }
  VK_UI_TransitionImageMipRange(
      cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, mip_levels - 1, 1,
      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
  return true;
}

static void VK_UI_BoxDownsampleRGBA(const byte *src, int src_w, int src_h,
                                    byte *dst, int dst_w, int dst_h)
{
    for (int y = 0; y < dst_h; ++y) {
        const int sy0 = min(y * 2, src_h - 1);
        const int sy1 = min(sy0 + 1, src_h - 1);
        for (int x = 0; x < dst_w; ++x) {
            const int sx0 = min(x * 2, src_w - 1);
            const int sx1 = min(sx0 + 1, src_w - 1);
            const byte *p00 = src + ((size_t)sy0 * (size_t)src_w + (size_t)sx0) * 4u;
            const byte *p10 = src + ((size_t)sy0 * (size_t)src_w + (size_t)sx1) * 4u;
            const byte *p01 = src + ((size_t)sy1 * (size_t)src_w + (size_t)sx0) * 4u;
            const byte *p11 = src + ((size_t)sy1 * (size_t)src_w + (size_t)sx1) * 4u;
            byte *out = dst + ((size_t)y * (size_t)dst_w + (size_t)x) * 4u;
            out[0] = (byte)(((unsigned)p00[0] + p10[0] + p01[0] + p11[0] + 2u) >> 2);
            out[1] = (byte)(((unsigned)p00[1] + p10[1] + p01[1] + p11[1] + 2u) >> 2);
            out[2] = (byte)(((unsigned)p00[2] + p10[2] + p01[2] + p11[2] + 2u) >> 2);
            out[3] = (byte)(((unsigned)p00[3] + p10[3] + p01[3] + p11[3] + 2u) >> 2);
        }
    }
}

static bool VK_UI_UploadImageDataCpuMips(vk_ui_image_t *image, int width, int height,
                                         const byte *rgba, VkImageLayout old_layout)
{
    const uint32_t mip_levels = min(max(image->mip_levels, 1u), (uint32_t)R_KTX2_MAX_MIP_LEVELS);
    VkBufferImageCopy regions[R_KTX2_MAX_MIP_LEVELS];
    size_t mip_offsets[R_KTX2_MAX_MIP_LEVELS];
    int mip_w[R_KTX2_MAX_MIP_LEVELS];
    int mip_h[R_KTX2_MAX_MIP_LEVELS];
    size_t total_bytes = 0;

    int w = width, h = height;
    for (uint32_t level = 0; level < mip_levels; ++level) {
        size_t sz = 0;
        if (!VK_UI_TextureByteSize(w, h, 4u, &sz))
            return false;
        mip_offsets[level] = total_bytes;
        mip_w[level] = w;
        mip_h[level] = h;
        total_bytes += sz;
        w = max(w >> 1, 1);
        h = max(h >> 1, 1);
    }

    const bool srgb_mips = (VK_UI_ImageFormat(image) == VK_FORMAT_R8G8B8A8_SRGB);
    const size_t base_bytes = (size_t)width * (size_t)height * 4u;
    const size_t tail_bytes = total_bytes - base_bytes;

    // Generate mip chain in cached system RAM rather than reading back from
    // uncached write-combined staging memory, then copy sequentially.
    byte *mip_buf = (mip_levels > 1u && tail_bytes) ? malloc(tail_bytes) : NULL;
    if (mip_buf) {
        const byte *prev_ptr = rgba;
        for (uint32_t level = 1; level < mip_levels; ++level) {
            byte *dst_ptr = mip_buf + (mip_offsets[level] - base_bytes);
            if (srgb_mips) {
                VK_UI_BoxDownsampleSrgbRGBA(prev_ptr,
                                            mip_w[level - 1], mip_h[level - 1],
                                            dst_ptr, mip_w[level], mip_h[level]);
            } else {
                VK_UI_BoxDownsampleRGBA(prev_ptr,
                                        mip_w[level - 1], mip_h[level - 1],
                                        dst_ptr, mip_w[level], mip_h[level]);
            }
            prev_ptr = dst_ptr;
        }
    }

    if (vk_ui.upload_batch_active && old_layout == VK_IMAGE_LAYOUT_UNDEFINED &&
        total_bytes <= VK_UI_UPLOAD_BATCH_CAPACITY) {
        if (!vk_ui.upload_batch_staging_buffer) {
            if (VK_UI_CreateBuffer(VK_UI_UPLOAD_BATCH_CAPACITY,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   &vk_ui.upload_batch_staging_buffer,
                                   &vk_ui.upload_batch_staging_memory,
                                   &vk_ui.upload_batch_staging_mapped)) {
                vk_ui.upload_batch_staging_capacity = VK_UI_UPLOAD_BATCH_CAPACITY;
                vk_ui.upload_batch_staging_used = 0;
            }
        }
        if (vk_ui.upload_batch_staging_buffer && vk_ui.upload_batch_staging_mapped) {
            size_t aligned = (vk_ui.upload_batch_staging_used + 255u) & ~(size_t)255u;
            if (aligned + total_bytes > vk_ui.upload_batch_staging_capacity) {
                if (!VK_UI_FlushUploadBatchKeepActive()) {
                    free(mip_buf);
                    return false;
                }
                aligned = 0;
            }
            if (!vk_ui.upload_batch_cmd) {
                if (!VK_UI_BeginImmediate(&vk_ui.upload_batch_cmd)) {
                    free(mip_buf);
                    return false;
                }
            }
            byte *base = (byte *)vk_ui.upload_batch_staging_mapped + aligned;
            memcpy(base, rgba, base_bytes);
            if (mip_levels > 1u) {
                if (mip_buf) {
                    memcpy(base + base_bytes, mip_buf, tail_bytes);
                } else {
                    for (uint32_t level = 1; level < mip_levels; ++level) {
                        if (srgb_mips) {
                            VK_UI_BoxDownsampleSrgbRGBA(base + mip_offsets[level - 1],
                                                        mip_w[level - 1], mip_h[level - 1],
                                                        base + mip_offsets[level],
                                                        mip_w[level], mip_h[level]);
                        } else {
                            VK_UI_BoxDownsampleRGBA(base + mip_offsets[level - 1],
                                                    mip_w[level - 1], mip_h[level - 1],
                                                    base + mip_offsets[level],
                                                    mip_w[level], mip_h[level]);
                        }
                    }
                }
            }
            free(mip_buf);
            for (uint32_t level = 0; level < mip_levels; ++level) {
                regions[level] = (VkBufferImageCopy) {
                    .bufferOffset = (VkDeviceSize)(aligned + mip_offsets[level]),
                    .imageSubresource = {
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = level,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                    .imageOffset = { 0, 0, 0 },
                    .imageExtent = { (uint32_t)mip_w[level], (uint32_t)mip_h[level], 1u },
                };
            }
            VK_UI_TransitionImageMipRange(
                vk_ui.upload_batch_cmd, image->image, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, mip_levels,
                0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            vkCmdCopyBufferToImage(vk_ui.upload_batch_cmd, vk_ui.upload_batch_staging_buffer,
                                   image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   mip_levels, regions);
            VK_UI_TransitionImageMipRange(
                vk_ui.upload_batch_cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, mip_levels,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            vk_ui.upload_batch_staging_used = aligned + total_bytes;
            vk_ui.upload_batch_count++;
            image->width = width;
            image->height = height;
            image->gpu_bytes = (uint32_t)min(total_bytes, (size_t)UINT32_MAX);
            return true;
        }
    }

    if (vk_ui.upload_batch_count) {
        if (!VK_UI_FlushUploadBatchKeepActive()) {
            free(mip_buf);
            return false;
        }
    }

    VkBuffer staging_buffer = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *staging_mapped = NULL;
    if (!VK_UI_CreateBuffer(total_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            &staging_buffer, &staging_memory, &staging_mapped)) {
        free(mip_buf);
        return false;
    }

    byte *base = (byte *)staging_mapped;
    memcpy(base, rgba, base_bytes);
    if (mip_levels > 1u) {
        if (mip_buf) {
            memcpy(base + base_bytes, mip_buf, tail_bytes);
        } else {
            for (uint32_t level = 1; level < mip_levels; ++level) {
                if (srgb_mips) {
                    VK_UI_BoxDownsampleSrgbRGBA(base + mip_offsets[level - 1],
                                                mip_w[level - 1], mip_h[level - 1],
                                                base + mip_offsets[level],
                                                mip_w[level], mip_h[level]);
                } else {
                    VK_UI_BoxDownsampleRGBA(base + mip_offsets[level - 1],
                                            mip_w[level - 1], mip_h[level - 1],
                                            base + mip_offsets[level],
                                            mip_w[level], mip_h[level]);
                }
            }
        }
    }
    free(mip_buf);

    for (uint32_t level = 0; level < mip_levels; ++level) {
        regions[level] = (VkBufferImageCopy) {
            .bufferOffset = (VkDeviceSize)mip_offsets[level],
            .imageSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel = level,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
            .imageOffset = { 0, 0, 0 },
            .imageExtent = { (uint32_t)mip_w[level], (uint32_t)mip_h[level], 1u },
        };
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!VK_UI_BeginImmediate(&cmd)) {
        VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
        return false;
    }

    const VkPipelineStageFlags old_stage =
        old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    const VkAccessFlags old_access =
        old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            ? VK_ACCESS_SHADER_READ_BIT : 0;

    VK_UI_TransitionImageMipRange(
        cmd, image->image, old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
        mip_levels, old_access, VK_ACCESS_TRANSFER_WRITE_BIT, old_stage,
        VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdCopyBufferToImage(cmd, staging_buffer, image->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels, regions);
    VK_UI_TransitionImageMipRange(
        cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, mip_levels,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

    bool ok = VK_UI_EndImmediate(cmd);
    VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
    if (ok) {
        image->width = width;
        image->height = height;
        image->gpu_bytes = (uint32_t)min(total_bytes, (size_t)UINT32_MAX);
    }
    return ok;
}

static bool VK_UI_UploadCompressedImageData(vk_ui_image_t *image,
                                            const r_compressed_image_t *cimg,
                                            uint32_t start_mip)
{
    if (!image || !cimg || !cimg->data || start_mip >= cimg->mip_count) {
        return false;
    }
    const uint32_t uploaded_mips = min(cimg->mip_count - start_mip, (uint32_t)R_KTX2_MAX_MIP_LEVELS);
    VkBufferImageCopy regions[R_KTX2_MAX_MIP_LEVELS];
    size_t mip_rel_offsets[R_KTX2_MAX_MIP_LEVELS];
    size_t total_bytes = 0;

    for (uint32_t m = 0; m < uploaded_mips; ++m) {
        total_bytes = (total_bytes + 15u) & ~(size_t)15u;
        mip_rel_offsets[m] = total_bytes;
        total_bytes += cimg->mips[start_mip + m].size;
    }
    if (!total_bytes) {
        return false;
    }

    if (vk_ui.upload_batch_active && total_bytes <= VK_UI_UPLOAD_BATCH_CAPACITY) {
        if (!vk_ui.upload_batch_staging_buffer) {
            if (VK_UI_CreateBuffer(VK_UI_UPLOAD_BATCH_CAPACITY,
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   &vk_ui.upload_batch_staging_buffer,
                                   &vk_ui.upload_batch_staging_memory,
                                   &vk_ui.upload_batch_staging_mapped)) {
                vk_ui.upload_batch_staging_capacity = VK_UI_UPLOAD_BATCH_CAPACITY;
                vk_ui.upload_batch_staging_used = 0;
            }
        }
        if (vk_ui.upload_batch_staging_buffer && vk_ui.upload_batch_staging_mapped) {
            size_t aligned = (vk_ui.upload_batch_staging_used + 255u) & ~(size_t)255u;
            if (aligned + total_bytes > vk_ui.upload_batch_staging_capacity) {
                if (!VK_UI_FlushUploadBatchKeepActive()) {
                    return false;
                }
                aligned = 0;
            }
            if (!vk_ui.upload_batch_cmd) {
                if (!VK_UI_BeginImmediate(&vk_ui.upload_batch_cmd)) {
                    return false;
                }
            }
            byte *dst = (byte *)vk_ui.upload_batch_staging_mapped + aligned;
            for (uint32_t m = 0; m < uploaded_mips; ++m) {
                const r_tex_mip_level_t *mip = &cimg->mips[start_mip + m];
                memcpy(dst + mip_rel_offsets[m], cimg->data + mip->offset, mip->size);
                regions[m] = (VkBufferImageCopy) {
                    .bufferOffset = (VkDeviceSize)(aligned + mip_rel_offsets[m]),
                    .imageSubresource = {
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = m,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                    .imageOffset = { 0, 0, 0 },
                    .imageExtent = { mip->width, mip->height, 1u },
                };
            }
            VK_UI_TransitionImageMipRange(
                vk_ui.upload_batch_cmd, image->image, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, uploaded_mips,
                0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            vkCmdCopyBufferToImage(vk_ui.upload_batch_cmd, vk_ui.upload_batch_staging_buffer,
                                   image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   uploaded_mips, regions);
            VK_UI_TransitionImageMipRange(
                vk_ui.upload_batch_cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, uploaded_mips,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            vk_ui.upload_batch_staging_used = aligned + total_bytes;
            vk_ui.upload_batch_count++;
            image->width = (int)cimg->mips[start_mip].width;
            image->height = (int)cimg->mips[start_mip].height;
            image->gpu_bytes = (uint32_t)min(total_bytes, (size_t)UINT32_MAX);
            return true;
        }
    }

    if (vk_ui.upload_batch_count) {
    if (!VK_UI_FlushUploadBatchKeepActive()) {
      return false;
    }
  }

  VkBuffer staging_buffer = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *staging_mapped = NULL;
    if (!VK_UI_CreateBuffer(total_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            &staging_buffer, &staging_memory, &staging_mapped)) {
        return false;
    }

    byte *dst = (byte *)staging_mapped;
    for (uint32_t m = 0; m < uploaded_mips; ++m) {
        const r_tex_mip_level_t *mip = &cimg->mips[start_mip + m];
        memcpy(dst + mip_rel_offsets[m], cimg->data + mip->offset, mip->size);
        regions[m] = (VkBufferImageCopy) {
            .bufferOffset = (VkDeviceSize)mip_rel_offsets[m],
            .imageSubresource = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel = m,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
            .imageOffset = { 0, 0, 0 },
            .imageExtent = { mip->width, mip->height, 1u },
        };
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!VK_UI_BeginImmediate(&cmd)) {
        VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
        return false;
    }

    VK_UI_TransitionImageMipRange(
        cmd, image->image, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, uploaded_mips,
        0, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdCopyBufferToImage(cmd, staging_buffer, image->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           uploaded_mips, regions);
    VK_UI_TransitionImageMipRange(
        cmd, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, uploaded_mips,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

    bool ok = VK_UI_EndImmediate(cmd);
    VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
    if (ok) {
        image->width = (int)cimg->mips[start_mip].width;
        image->height = (int)cimg->mips[start_mip].height;
        image->gpu_bytes = (uint32_t)min(total_bytes, (size_t)UINT32_MAX);
    }
    return ok;
}

static bool VK_UI_UploadImageData(vk_ui_image_t *image, int width, int height,
                                  const byte *rgba, VkImageLayout old_layout) {
  const VkFormat fmt = VK_UI_ImageFormat(image);
  if (image->mip_levels > 1u &&
      (fmt == VK_FORMAT_R8G8B8A8_SRGB ||
       (r_gpu_mipmaps && !r_gpu_mipmaps->integer &&
        fmt == VK_FORMAT_R8G8B8A8_UNORM))) {
    return VK_UI_UploadImageDataCpuMips(image, width, height, rgba, old_layout);
  }
  const size_t bpp = VK_UI_ImageBytesPerPixel(image);
  size_t pixel_size;
  if (!VK_UI_TextureByteSize(width, height, bpp, &pixel_size)) {
    Com_SetLastError("Vulkan UI: image upload size overflow");
    return false;
  }

  if (vk_ui.upload_batch_active && old_layout == VK_IMAGE_LAYOUT_UNDEFINED &&
      pixel_size <= VK_UI_UPLOAD_BATCH_CAPACITY) {
    if (!vk_ui.upload_batch_staging_buffer) {
      if (VK_UI_CreateBuffer(VK_UI_UPLOAD_BATCH_CAPACITY,
                             VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                             &vk_ui.upload_batch_staging_buffer,
                             &vk_ui.upload_batch_staging_memory,
                             &vk_ui.upload_batch_staging_mapped)) {
        vk_ui.upload_batch_staging_capacity = VK_UI_UPLOAD_BATCH_CAPACITY;
        vk_ui.upload_batch_staging_used = 0;
      }
    }
    if (vk_ui.upload_batch_staging_buffer && vk_ui.upload_batch_staging_mapped) {
      size_t aligned = (vk_ui.upload_batch_staging_used + 255u) & ~(size_t)255u;
      if (aligned + pixel_size > vk_ui.upload_batch_staging_capacity) {
        if (!VK_UI_FlushUploadBatchKeepActive()) {
          return false;
        }
        aligned = 0;
      }
      if (!vk_ui.upload_batch_cmd) {
        if (!VK_UI_BeginImmediate(&vk_ui.upload_batch_cmd)) {
          return false;
        }
      }
      memcpy((byte *)vk_ui.upload_batch_staging_mapped + aligned, rgba, pixel_size);
      VK_UI_RecordUploadImageCommands(vk_ui.upload_batch_cmd,
                                      vk_ui.upload_batch_staging_buffer,
                                      (VkDeviceSize)aligned,
                                      image, width, height, old_layout);
      vk_ui.upload_batch_staging_used = aligned + pixel_size;
      vk_ui.upload_batch_count++;
      image->width = width;
      image->height = height;
      image->gpu_bytes = (uint32_t)min(
          image->mip_levels > 1u ? (pixel_size * 4u) / 3u : pixel_size,
          (size_t)UINT32_MAX);
      return true;
    }
  }

  if (vk_ui.upload_batch_count) {
    if (!VK_UI_FlushUploadBatchKeepActive()) {
      return false;
    }
  }

  VkBuffer staging_buffer = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  void *staging_mapped = NULL;

  if (!VK_UI_CreateBuffer(pixel_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          &staging_buffer, &staging_memory, &staging_mapped)) {
    return false;
  }

  memcpy(staging_mapped, rgba, pixel_size);

  VkCommandBuffer cmd = VK_NULL_HANDLE;
  if (!VK_UI_BeginImmediate(&cmd)) {
    VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
    return false;
  }

  VK_UI_RecordUploadImageCommands(cmd, staging_buffer, 0, image, width, height,
                                  old_layout);

  bool ok = VK_UI_EndImmediate(cmd);
  VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);

  if (!ok) {
    return false;
  }

  image->width = width;
  image->height = height;
  image->gpu_bytes = (uint32_t)min(
      image->mip_levels > 1u ? (pixel_size * 4u) / 3u : pixel_size,
      (size_t)UINT32_MAX);

  return true;
}

static bool VK_UI_UploadImageDataSubRect(vk_ui_image_t *image, int x, int y,
                                         int width, int height,
                                         const byte *rgba, VkImageLayout old_layout)
{
    const size_t bpp = VK_UI_ImageBytesPerPixel(image);
    size_t pixel_size;
    if (!VK_UI_TextureByteSize(width, height, bpp, &pixel_size)) {
        Com_SetLastError("Vulkan UI: image upload size overflow");
        return false;
    }

    if (vk_ui.upload_batch_count) {
    if (!VK_UI_FlushUploadBatchKeepActive()) {
      return false;
    }
  }

  VkBuffer staging_buffer = VK_NULL_HANDLE;
    VkDeviceMemory staging_memory = VK_NULL_HANDLE;
    void *staging_mapped = NULL;

    if (!VK_UI_CreateBuffer(pixel_size,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            &staging_buffer,
                            &staging_memory,
                            &staging_mapped)) {
        return false;
    }

    memcpy(staging_mapped, rgba, pixel_size);

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!VK_UI_BeginImmediate(&cmd)) {
        VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
        return false;
    }

    VkImageMemoryBarrier to_transfer = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = old_layout,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };

    if (old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        to_transfer.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    } else {
        to_transfer.srcAccessMask = 0;
        to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    }

    vkCmdPipelineBarrier(cmd,
                         old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                             ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                             : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,
                         0, NULL,
                         0, NULL,
                         1, &to_transfer);

    VkBufferImageCopy copy_region = {
        .bufferOffset = 0,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .imageOffset = { x, y, 0 },
        .imageExtent = {
            .width = (uint32_t)width,
            .height = (uint32_t)height,
            .depth = 1,
        },
    };

    vkCmdCopyBufferToImage(cmd, staging_buffer, image->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &copy_region);

    VkImageMemoryBarrier to_shader = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };

    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0,
                         0, NULL,
                         0, NULL,
                         1, &to_shader);

    bool ok = VK_UI_EndImmediate(cmd);
    VK_UI_DestroyBuffer(&staging_buffer, &staging_memory, &staging_mapped);
    return ok;
}

static bool VK_UI_EnsureImageStagingSpace(vk_ui_frame_buffers_t *frame,
                                          size_t bytes,
                                          size_t *out_offset)
{
    if (!frame || !bytes || !out_offset) {
        return false;
    }

    const size_t align = 256u;
    const size_t aligned_used = (frame->image_staging_used + (align - 1u)) & ~(align - 1u);
    if (aligned_used < frame->image_staging_used || bytes > SIZE_MAX - aligned_used) {
        Com_SetLastError("Vulkan UI: per-frame image staging size overflow");
        return false;
    }
    const size_t required = aligned_used + bytes;

    if (required > frame->image_staging_capacity ||
        !frame->image_staging_buffer || !frame->image_staging_mapped) {
        size_t new_capacity = frame->image_staging_capacity
            ? frame->image_staging_capacity : (512u * 1024u);
        while (new_capacity < required) {
            if (new_capacity > SIZE_MAX / 2u) {
                new_capacity = required;
                break;
            }
            new_capacity *= 2u;
        }

        VkBuffer new_buffer = VK_NULL_HANDLE;
        VkDeviceMemory new_memory = VK_NULL_HANDLE;
        void *new_mapped = NULL;
        if (!VK_UI_CreateBuffer(new_capacity,
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                &new_buffer, &new_memory, &new_mapped)) {
            return false;
        }

        if (frame->image_staging_used && frame->image_staging_mapped) {
            memcpy(new_mapped, frame->image_staging_mapped, frame->image_staging_used);
        }

        VK_UI_DestroyBuffer(&frame->image_staging_buffer,
                            &frame->image_staging_memory,
                            &frame->image_staging_mapped);
        frame->image_staging_buffer = new_buffer;
        frame->image_staging_memory = new_memory;
        frame->image_staging_mapped = new_mapped;
        frame->image_staging_capacity = new_capacity;
    }

    *out_offset = aligned_used;
    frame->image_staging_used = required;
    return true;
}

static bool VK_UI_QueueImageSubRectUpload(vk_ui_image_t *image, int x, int y,
                                          int width, int height,
                                          const byte *rgba, int src_stride_pixels)
{
    vk_ui_frame_buffers_t *frame = VK_UI_CurrentFrameBuffers();
    if (!frame || !vk_ui.frame_upload_open || !image || !image->image ||
        !rgba || width <= 0 || height <= 0 || image->mip_levels > 1) {
        return false;
    }

    const size_t bpp = VK_UI_ImageBytesPerPixel(image);
    size_t pixel_size = 0;
    size_t row_bytes = 0;
    if (!VK_UI_TextureByteSize(width, height, bpp, &pixel_size) ||
        !VK_UI_TextureByteSize(width, 1, bpp, &row_bytes)) {
        Com_SetLastError("Vulkan UI: image upload size overflow");
        return false;
    }

    if (frame->pending_image_upload_count >= frame->pending_image_upload_capacity) {
        uint32_t new_cap = frame->pending_image_upload_capacity
            ? frame->pending_image_upload_capacity * 2u : 16u;
        vk_ui_pending_image_upload_t *resized = realloc(
            frame->pending_image_uploads,
            (size_t)new_cap * sizeof(*resized));
        if (!resized) {
            Com_SetLastError("Vulkan UI: out of memory for pending image upload queue");
            return false;
        }
        frame->pending_image_uploads = resized;
        frame->pending_image_upload_capacity = new_cap;
    }

    size_t offset = 0;
    if (!VK_UI_EnsureImageStagingSpace(frame, pixel_size, &offset)) {
        return false;
    }

    byte *dst = (byte *)frame->image_staging_mapped + offset;
    if (src_stride_pixels <= 0 || src_stride_pixels == width) {
        memcpy(dst, rgba, pixel_size);
    } else {
        for (int row = 0; row < height; ++row) {
            const byte *src_row = rgba +
                (((size_t)(y + row) * (size_t)src_stride_pixels + (size_t)x) * bpp);
            memcpy(dst + (size_t)row * row_bytes, src_row, row_bytes);
        }
    }

    frame->pending_image_uploads[frame->pending_image_upload_count++] =
        (vk_ui_pending_image_upload_t) {
            .image = image->image,
            .buffer_offset = (VkDeviceSize)offset,
            .x = x,
            .y = y,
            .width = width,
            .height = height,
        };
    return true;
}

static void VK_UI_RecordPendingImageUploads(VkCommandBuffer cmd,
                                            vk_ui_frame_buffers_t *frame)
{
    if (!cmd || !frame || !frame->pending_image_upload_count) {
        return;
    }
    if (!frame->image_staging_buffer) {
        frame->pending_image_upload_count = 0;
        frame->image_staging_used = 0;
        return;
    }

    VkBufferImageCopy stack_regions[64];
    uint32_t i = 0;
    while (i < frame->pending_image_upload_count) {
        const VkImage target_image = frame->pending_image_uploads[i].image;
        if (!target_image || frame->pending_image_uploads[i].width <= 0 ||
            frame->pending_image_uploads[i].height <= 0) {
            ++i;
            continue;
        }

        uint32_t end = i + 1;
        while (end < frame->pending_image_upload_count &&
               frame->pending_image_uploads[end].image == target_image &&
               frame->pending_image_uploads[end].width > 0 &&
               frame->pending_image_uploads[end].height > 0) {
            ++end;
        }

        const uint32_t region_count = end - i;
        VkBufferImageCopy *regions = stack_regions;
        if (region_count > q_countof(stack_regions)) {
            regions = malloc((size_t)region_count * sizeof(*regions));
            if (!regions) {
                regions = stack_regions;
            }
        }

        VkImageMemoryBarrier to_transfer = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = target_image,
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
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, NULL, 0, NULL, 1, &to_transfer);

        if (regions == stack_regions && region_count > q_countof(stack_regions)) {
            for (uint32_t k = i; k < end; ++k) {
                const vk_ui_pending_image_upload_t *up = &frame->pending_image_uploads[k];
                VkBufferImageCopy copy_region = {
                    .bufferOffset = up->buffer_offset,
                    .bufferRowLength = 0,
                    .bufferImageHeight = 0,
                    .imageSubresource = {
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = 0,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                    .imageOffset = { up->x, up->y, 0 },
                    .imageExtent = {
                        .width = (uint32_t)up->width,
                        .height = (uint32_t)up->height,
                        .depth = 1,
                    },
                };
                vkCmdCopyBufferToImage(cmd, frame->image_staging_buffer, target_image,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       1, &copy_region);
            }
        } else {
            for (uint32_t r = 0; r < region_count; ++r) {
                const vk_ui_pending_image_upload_t *up = &frame->pending_image_uploads[i + r];
                regions[r] = (VkBufferImageCopy) {
                    .bufferOffset = up->buffer_offset,
                    .bufferRowLength = 0,
                    .bufferImageHeight = 0,
                    .imageSubresource = {
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = 0,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                    .imageOffset = { up->x, up->y, 0 },
                    .imageExtent = {
                        .width = (uint32_t)up->width,
                        .height = (uint32_t)up->height,
                        .depth = 1,
                    },
                };
            }
            vkCmdCopyBufferToImage(cmd, frame->image_staging_buffer, target_image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   region_count, regions);
            if (regions != stack_regions) {
                free(regions);
            }
        }

        VkImageMemoryBarrier to_shader = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = target_image,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, NULL, 0, NULL, 1, &to_shader);

        i = end;
    }

    frame->pending_image_upload_count = 0;
    frame->image_staging_used = 0;
}

static bool VK_UI_SetImagePixels(vk_ui_image_t *image, int width, int height, const byte *rgba)
{
    if (!image || !rgba || width <= 0 || height <= 0) {
        return false;
    }

    bool needs_recreate = (image->image == VK_NULL_HANDLE || image->view == VK_NULL_HANDLE ||
                           image->width != width || image->height != height);

    if (needs_recreate) {
        const bool had_existing = (image->image != VK_NULL_HANDLE || image->view != VK_NULL_HANDLE);
        const bool had_descriptor_set = (image->descriptor_set != VK_NULL_HANDLE);
        if (had_existing) {
            VK_Debug_RecordWaitIdle(true);
            vkDeviceWaitIdle(vk_ui.ctx->device);
            /* Preserve image->descriptor_set and PBR maps across in-place resizes
             * (such as PERF-13 mip streaming promotions/demotions) so cached world/
             * entity VkDescriptorSet handles never dangle. */
            VK_UI_DestroyImageStorageOnly(image);
        }

        byte *fallback_buf = NULL;
        const byte *upload_rgba = rgba;
        int upload_w = width;
        int upload_h = height;

        while (!VK_UI_CreateImageStorage(image, upload_w, upload_h)) {
            if (VK_UI_ImageBytesPerPixel(image) != 4u || (upload_w <= 64 && upload_h <= 64)) {
                goto fail_recreate;
            }
            int next_w = max(upload_w >> 1, 1);
            int next_h = max(upload_h >> 1, 1);
            size_t next_bytes = 0;
            if (!VK_UI_TextureByteSize(next_w, next_h, 4, &next_bytes)) {
                goto fail_recreate;
            }
            byte *next_buf = malloc(next_bytes);
            if (!next_buf) {
                goto fail_recreate;
            }
            VK_UI_MipMapRgba(upload_rgba, upload_w, upload_h, next_buf);
            free(fallback_buf);
            fallback_buf = next_buf;
            upload_rgba = fallback_buf;
            upload_w = next_w;
            upload_h = next_h;
            Com_MemBudget_NoteOOMFallback("vulkan-texture-downscale");
        }

        if (!VK_UI_AllocDescriptorSet(image)) {
            goto fail_recreate;
        }

        if (!VK_UI_UploadImageData(image, upload_w, upload_h, upload_rgba, VK_IMAGE_LAYOUT_UNDEFINED)) {
            goto fail_recreate;
        }

        free(fallback_buf);
        VK_UI_UpdateDescriptorSet(image);
        if (had_existing) {
            /* Notify VK_World bindless MDI descriptor table to refresh the replaced VkImageView. */
            vk_ui.sampler_generation++;
        }
        return true;

fail_recreate:
        free(fallback_buf);
        if (had_descriptor_set) {
            VK_UI_DestroyImageStorageOnly(image);
            vk_ui_image_t *white = VK_UI_ImageForHandle(vk_ui.white_image);
            if (white && white->view) {
                image->view = white->view;
                VK_UI_UpdateDescriptorSet(image);
                image->view = VK_NULL_HANDLE;
            }
            vk_ui.sampler_generation++;
        } else {
            VK_UI_DestroyImageResources(image);
        }
        return false;
    }

    if (vk_ui.frame_upload_open && image->mip_levels == 1 &&
        VK_UI_QueueImageSubRectUpload(image, 0, 0, width, height, rgba, 0)) {
        return true;
    }

    if (!VK_UI_UploadImageData(image, width, height, rgba, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) {
        return false;
    }

    // The image view and sampler bindings did not change. Rewriting a
    // descriptor already bound by another frame is invalid, so retain the
    // existing set for ordinary pixel updates.
    return true;
}

static bool VK_UI_ImageHasTransparency(const byte *rgba, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (rgba[i * 4 + 3] != 255) {
            return true;
        }
    }

    return false;
}

static void VK_UI_Unpack8ToRgba(uint32_t *out, const uint8_t *in, int width, int height)
{
    int x, y, p;

    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            p = *in;
            if (p == 255) {
                // Transparent index; borrow nearby color to avoid fringes.
                if (y > 0 && *(in - width) != 255) {
                    p = *(in - width);
                } else if (y < height - 1 && *(in + width) != 255) {
                    p = *(in + width);
                } else if (x > 0 && *(in - 1) != 255) {
                    p = *(in - 1);
                } else if (x < width - 1 && *(in + 1) != 255) {
                    p = *(in + 1);
                } else if (y > 0 && x > 0 && *(in - width - 1) != 255) {
                    p = *(in - width - 1);
                } else if (y > 0 && x < width - 1 && *(in - width + 1) != 255) {
                    p = *(in - width + 1);
                } else if (y < height - 1 && x > 0 && *(in + width - 1) != 255) {
                    p = *(in + width - 1);
                } else if (y < height - 1 && x < width - 1 && *(in + width + 1) != 255) {
                    p = *(in + width + 1);
                } else {
                    p = 0;
                }
                *out = d_8to24table[p] & COLOR_U32_RGBA(255, 255, 255, 0);
            } else {
                *out = d_8to24table[p];
            }

            in++;
            out++;
        }
    }
}

static bool VK_UI_LoadPcxRgba(const byte *raw_data, size_t raw_len,
                              bool alpha_key,
                              int *out_w, int *out_h, byte **out_rgba)
{
    if (!raw_data || raw_len < sizeof(dpcx_t) || !out_w || !out_h || !out_rgba) {
        return false;
    }

    const dpcx_t *pcx = (const dpcx_t *)raw_data;
    if (pcx->manufacturer != 10 || pcx->version != 5 ||
        pcx->encoding != 1 || pcx->bits_per_pixel != 8 ||
        (pcx->color_planes != 1 && pcx->color_planes != 3)) {
        return false;
    }

    int width = (LittleShort(pcx->xmax) - LittleShort(pcx->xmin)) + 1;
    int height = (LittleShort(pcx->ymax) - LittleShort(pcx->ymin)) + 1;
    int scan = LittleShort(pcx->bytes_per_line);

    int max_w = (Com_GameIsKingpin() || pcx->color_planes == 3) ? VK_UI_MAX_TEXTURE_SIZE : 640;
    int max_h = (Com_GameIsKingpin() || pcx->color_planes == 3) ? VK_UI_MAX_TEXTURE_SIZE : 480;
    if (width < 1 || height < 1 || width > max_w || height > max_h ||
        scan < width || scan > VK_UI_MAX_TEXTURE_SIZE) {
        return false;
    }

    const byte *raw = pcx->data;
    const byte *end = raw_data + raw_len;

    if (pcx->color_planes == 3) {
        size_t rgba_bytes;
        if (!VK_UI_TextureByteSize(width, height, sizeof(uint32_t), &rgba_bytes)) {
            return false;
        }
        int scanline_len = scan * 3;
        byte *scanline = malloc((size_t)scanline_len);
        byte *rgba = malloc(rgba_bytes);
        if (!scanline || !rgba) {
            free(scanline);
            free(rgba);
            return false;
        }
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < scanline_len;) {
                if (raw >= end) {
                    free(scanline);
                    free(rgba);
                    return false;
                }
                int data_byte = *raw++;
                int run_length = 1;
                if ((data_byte & 0xC0) == 0xC0) {
                    run_length = data_byte & 0x3F;
                    if (x + run_length > scanline_len || raw >= end) {
                        free(scanline);
                        free(rgba);
                        return false;
                    }
                    data_byte = *raw++;
                }
                while (run_length--) {
                    scanline[x++] = (byte)data_byte;
                }
            }
            byte *dst = rgba + (size_t)y * (size_t)width * 4u;
            for (int x = 0; x < width; x++, dst += 4) {
                dst[0] = scanline[x];
                dst[1] = scanline[x + scan];
                dst[2] = scanline[x + scan * 2];
                dst[3] = 255;
            }
        }
        free(scanline);
        *out_w = width;
        *out_h = height;
        *out_rgba = rgba;
        return true;
    }

    size_t indexed_bytes;
    if (!VK_UI_TextureByteSize(width, height, sizeof(uint8_t), &indexed_bytes)) {
        return false;
    }

    uint8_t *indexed = malloc(indexed_bytes);
    if (!indexed) {
        return false;
    }

    for (int y = 0; y < height; y++) {
        uint8_t *dst = indexed + (size_t)y * (size_t)width;
        for (int x = 0; x < scan;) {
            if (raw >= end) {
                free(indexed);
                return false;
            }

            int data_byte = *raw++;
            int run_length = 1;

            if ((data_byte & 0xC0) == 0xC0) {
                run_length = data_byte & 0x3F;
                if (x + run_length > scan || raw >= end) {
                    free(indexed);
                    return false;
                }
                data_byte = *raw++;
            }

            while (run_length--) {
                if (x < width) {
                    dst[x] = (uint8_t)data_byte;
                }
                x++;
            }
        }
    }

    size_t rgba_bytes;
    if (!VK_UI_TextureByteSize(width, height, sizeof(uint32_t), &rgba_bytes)) {
        free(indexed);
        return false;
    }

    uint32_t *rgba = malloc(rgba_bytes);
    if (!rgba) {
        free(indexed);
        return false;
    }

    if (Com_GameIsKingpin() && raw_len >= 769 && raw_data[raw_len - 769] == 0x0C) {
        const byte *pcx_pal = raw_data + raw_len - 768;
        const size_t npix = (size_t)width * (size_t)height;
        for (size_t i = 0; i < npix; i++) {
            byte p = indexed[i];
            if (alpha_key && p == 255) {
                rgba[i] = COLOR_RGBA(0, 0, 0, 0).u32;
            } else {
                const byte *c = pcx_pal + p * 3;
                rgba[i] = COLOR_RGB(c[0], c[1], c[2]).u32;
            }
        }
    } else {
        VK_UI_Unpack8ToRgba(rgba, indexed, width, height);
    }
    free(indexed);

    *out_w = width;
    *out_h = height;
    *out_rgba = (byte *)rgba;
    return true;
}

static bool VK_UI_LoadWalRgba(const byte *raw_data, size_t raw_len,
                              int *out_w, int *out_h, byte **out_rgba)
{
    if (!raw_data || !out_w || !out_h || !out_rgba) {
        return false;
    }

    if (DK_IsWalV3(raw_data, raw_len)) {
        int dw = 0, dh = 0;
        byte *rgba = NULL;
        bool has_alpha = false;
        if (!DK_DecodeWAL(raw_data, raw_len, &rgba, &dw, &dh, &has_alpha, NULL) ||
            !rgba || dw < 1 || dh < 1 ||
            dw > VK_UI_MAX_TEXTURE_SIZE || dh > VK_UI_MAX_TEXTURE_SIZE) {
            free(rgba);
            return false;
        }
        *out_w = dw;
        *out_h = dh;
        *out_rgba = rgba;
        return true;
    }

    if (raw_len < sizeof(miptex_t)) {
        return false;
    }

    const miptex_t *mt = (const miptex_t *)raw_data;
    uint32_t width = LittleLong(mt->width);
    uint32_t height = LittleLong(mt->height);

    if (width < 1 || height < 1 || width > VK_UI_MAX_TEXTURE_SIZE || height > VK_UI_MAX_TEXTURE_SIZE) {
        return false;
    }

    size_t indexed_bytes;
    if (!VK_UI_TextureByteSize((int)width, (int)height, 1, &indexed_bytes)) {
        return false;
    }

    uint32_t size = (uint32_t)indexed_bytes;
    uint32_t offset = LittleLong(mt->offsets[0]);
    if (offset + size < offset || offset + size > raw_len) {
        return false;
    }

    size_t rgba_bytes;
    if (!VK_UI_TextureByteSize((int)width, (int)height, sizeof(uint32_t), &rgba_bytes)) {
        return false;
    }

    uint32_t *rgba = malloc(rgba_bytes);
    if (!rgba) {
        return false;
    }

    VK_UI_Unpack8ToRgba(rgba, (const uint8_t *)mt + offset, (int)width, (int)height);

    *out_w = (int)width;
    *out_h = (int)height;
    *out_rgba = (byte *)rgba;
    return true;
}

static const char *VK_UI_PathExtension(const char *path)
{
    if (!path || !*path) {
        return NULL;
    }

    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *sep = slash;
    if (!sep || (backslash && backslash > sep)) {
        sep = backslash;
    }

    if (!dot || (sep && dot < sep)) {
        return NULL;
    }

    return dot;
}

// Preserve the source encoding class that affects legacy draw-state choices.
// The uploaded texture is always RGBA, but OpenGL still distinguishes indexed
// image encodings when it chooses alpha test versus blending for sprites.
static imageflags_t VK_UI_EncodedImageFlags(const char *path,
                                            const byte *file_data,
                                            size_t file_len)
{
    const char *ext = VK_UI_PathExtension(path);
    if (ext && (!Q_stricmp(ext, ".pcx") || !Q_stricmp(ext, ".wal") ||
                !Q_stricmp(ext, ".swl") || !Q_stricmp(ext, ".m8"))) {
        return IF_PALETTED;
    }

    // TGA image types 1 and 9 use a color map.  PNG stores its color type in
    // the IHDR data byte after the eight-byte signature, length, type, width,
    // height, and bit-depth fields.  Keep this lightweight detection local to
    // the loader so a truecolour override of a legacy PCX remains truecolour.
    if (ext && !Q_stricmp(ext, ".tga") && file_len >= 3 &&
        (file_data[2] == 1 || file_data[2] == 9)) {
        return IF_PALETTED;
    }
    if (ext && !Q_stricmp(ext, ".png") && file_len >= 26 &&
        !memcmp(file_data, "\x89PNG\r\n\x1a\n", 8) && file_data[25] == 3) {
        return IF_PALETTED;
    }

    return IF_NONE;
}

static bool VK_UI_LoadRgbaFromFile(const char *path, imagetype_t type, bool alpha_key_zero,
                                   int *out_w, int *out_h,
                                   byte **out_rgba, imageflags_t *out_flags);

static bool anox_vk_atd_load_rgba(const char *vpath, byte **out_rgba, int *out_w, int *out_h, void *user)
{
    const char *atd_path = (const char *)user;
    if (!vpath || !*vpath) {
        return false;
    }

    char atd_dir[MAX_QPATH] = { 0 };
    char atd_root[32] = { 0 };
    if (atd_path && *atd_path) {
        const char *last_slash = strrchr(atd_path, '/');
        if (last_slash) {
            size_t dlen = (size_t)(last_slash - atd_path + 1);
            if (dlen < sizeof(atd_dir)) {
                memcpy(atd_dir, atd_path, dlen);
                atd_dir[dlen] = '\0';
            }
        }
        const char *first_slash = strchr(atd_path, '/');
        if (first_slash) {
            size_t rlen = (size_t)(first_slash - atd_path + 1);
            if (rlen < sizeof(atd_root)) {
                memcpy(atd_root, atd_path, rlen);
                atd_root[rlen] = '\0';
            }
        }
    }

    const char *prefixes[7] = {
        "",
        atd_dir[0] ? atd_dir : NULL,
        atd_root[0] ? atd_root : NULL,
        "textures/",
        "models/",
        "graphics/",
        "gameflow/"
    };
    static const char *const alt_exts[] = { ".tga", ".png", ".pcx", ".bmp" };

    for (size_t p = 0; p < q_countof(prefixes); p++) {
        if (!prefixes[p]) {
            continue;
        }
        char cand[MAX_QPATH];
        if (Q_snprintf(cand, sizeof(cand), "%s%s", prefixes[p], vpath) >= sizeof(cand)) {
            continue;
        }
        FS_NormalizePath(cand);
        const char *cext = VK_UI_PathExtension(cand);
        if (!cext || Q_stricmp(cext, ".atd") != 0) {
            if (VK_UI_LoadRgbaFromFile(cand, IT_WALL, false, out_w, out_h, out_rgba, NULL)) {
                return true;
            }
        }
        char stem[MAX_QPATH];
        COM_StripExtension(stem, cand, sizeof(stem));
        for (size_t e = 0; e < q_countof(alt_exts); e++) {
            char alt[MAX_QPATH];
            if (Q_snprintf(alt, sizeof(alt), "%s%s", stem, alt_exts[e]) < sizeof(alt) &&
                VK_UI_LoadRgbaFromFile(alt, IT_WALL, false, out_w, out_h, out_rgba, NULL)) {
                return true;
            }
        }
    }
    return false;
}

static bool VK_UI_LoadRgbaFromFileEx(const char *path, imagetype_t type, bool alpha_key_zero,
                                     int *out_w, int *out_h,
                                     byte **out_rgba, imageflags_t *out_flags,
                                     r_compressed_image_t *out_compressed,
                                     unsigned fs_flags, bool parallel_io)
{
    if (!path || !*path || !out_w || !out_h || !out_rgba) {
        return false;
    }
    if (out_flags) {
        *out_flags = IF_NONE;
    }
    if (out_compressed) {
        memset(out_compressed, 0, sizeof(*out_compressed));
    }

    byte *file_data = NULL;
    size_t file_size = 0;
    if (parallel_io) {
        if (FS_LoadFileMallocParallelEx(path, fs_flags, &file_data, &file_size) < 0 || !file_data) {
            return false;
        }
    } else {
        int file_len = FS_LoadFileEx(path, (void **)&file_data, fs_flags, TAG_FILESYSTEM);
        if (file_len < 0 || !file_data) {
            return false;
        }
        file_size = (size_t)file_len;
    }

    imageflags_t encoded_flags = VK_UI_EncodedImageFlags(
        path, file_data, file_size);

    int width = 0;
    int height = 0;
    byte *native_rgba = NULL;

    const char *ext = VK_UI_PathExtension(path);
    const bool allow_gpu_bc = out_compressed && r_gpu_compressed_textures &&
                              r_gpu_compressed_textures->integer &&
                              vk_ui.ctx && vk_ui.ctx->bc_compression_supported;

    if (allow_gpu_bc && ext && (!Q_stricmp(ext, ".dds") || !Q_stricmp(ext, ".ktx2"))) {
        r_compressed_image_t cimg;
        memset(&cimg, 0, sizeof(cimg));
        int pret = !Q_stricmp(ext, ".dds")
            ? R_ParseDDS(file_data, file_size, &cimg, malloc, free)
            : R_ParseKTX2(file_data, file_size, &cimg, malloc, free);
        if (pret == Q_ERR_SUCCESS && R_CompressedFormat_IsBC(cimg.format) &&
            cimg.width >= 1 && cimg.height >= 1 &&
            VK_UI_CompressedVkFormat(cimg.format) != VK_FORMAT_UNDEFINED) {
            if (parallel_io) free(file_data); else FS_FreeFile(file_data);
            *out_compressed = cimg;
            *out_w = (int)cimg.width;
            *out_h = (int)cimg.height;
            *out_rgba = NULL;
            if (out_flags) {
                *out_flags = encoded_flags;
            }
            return true;
        }
        R_FreeCompressedImage(&cimg, free);
    }

    if (ext && !Q_stricmp(ext, ".pcx")) {
        bool alpha_key = (type == IT_PIC || type == IT_SPRITE);
        if (VK_UI_LoadPcxRgba(file_data, file_size, alpha_key, &width, &height, &native_rgba)) {
            if (parallel_io) free(file_data); else FS_FreeFile(file_data);
            *out_w = width;
            *out_h = height;
            *out_rgba = native_rgba;
            if (out_flags) {
                *out_flags = encoded_flags;
            }
            return true;
        }
    } else if (ext && !Q_stricmp(ext, ".wal")) {
        if (VK_UI_LoadWalRgba(file_data, file_size, &width, &height, &native_rgba)) {
            if (parallel_io) free(file_data); else FS_FreeFile(file_data);
            *out_w = width;
            *out_h = height;
            *out_rgba = native_rgba;
            if (out_flags) {
                *out_flags = encoded_flags;
            }
            return true;
        }
    } else if (!parallel_io && ext && !Q_stricmp(ext, ".swl")) {
        sin_swl_info_t swl_info;
        byte *z_rgba = NULL;
        if (Sin_DecodeSWL(file_data, file_size, &swl_info, &z_rgba) && z_rgba) {
            size_t bytes = (size_t)swl_info.width * (size_t)swl_info.height * 4u;
            native_rgba = (byte *)malloc(bytes);
            if (native_rgba) {
                memcpy(native_rgba, z_rgba, bytes);
                Z_Free(z_rgba);
                FS_FreeFile(file_data);
                *out_w = (int)swl_info.width;
                *out_h = (int)swl_info.height;
                *out_rgba = native_rgba;
                if (out_flags) {
                    *out_flags = encoded_flags | IF_PALETTED | (swl_info.has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
                }
                return true;
            }
            Z_Free(z_rgba);
        }
    } else if (!parallel_io && ext && !Q_stricmp(ext, ".lmp")) {
        bool has_alpha = false;
        byte *z_rgba = NULL;
        if (Q1_DecodeQPic(file_data, file_size, &width, &height, &z_rgba, &has_alpha) == Q_ERR_SUCCESS &&
            z_rgba && width > 0 && height > 0) {
            size_t bytes = (size_t)width * (size_t)height * 4;
            native_rgba = (byte *)malloc(bytes);
            if (native_rgba) {
                memcpy(native_rgba, z_rgba, bytes);
                Z_Free(z_rgba);
                FS_FreeFile(file_data);
                *out_w = width;
                *out_h = height;
                *out_rgba = native_rgba;
                if (out_flags) {
                    *out_flags = encoded_flags | IF_PALETTED | (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
                }
                return true;
            }
            Z_Free(z_rgba);
        }
    } else if (!parallel_io && ext && !Q_stricmp(ext, ".m8")) {
        byte *z_rgba = NULL;
        h2_tex_info_t info;
        if (H2_DecodeM8(file_data, file_size, alpha_key_zero, &z_rgba, &info) == Q_ERR_SUCCESS &&
            z_rgba && info.width > 0 && info.height > 0 &&
            info.width <= VK_UI_MAX_TEXTURE_SIZE && info.height <= VK_UI_MAX_TEXTURE_SIZE) {
            if (type == IT_PIC && !info.has_alpha &&
                Q_stristr(path, "sprites/fx/crosshair_")) {
                info.has_alpha = H2_ApplyAdditivePicAlpha(z_rgba, info.width, info.height);
            }
            size_t bytes = (size_t)info.width * (size_t)info.height * 4u;
            native_rgba = (byte *)malloc(bytes);
            if (native_rgba) {
                memcpy(native_rgba, z_rgba, bytes);
                Z_Free(z_rgba);
                FS_FreeFile(file_data);
                *out_w = info.width;
                *out_h = info.height;
                *out_rgba = native_rgba;
                if (out_flags) {
                    *out_flags = encoded_flags | IF_PALETTED |
                        (info.has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
                }
                return true;
            }
            Z_Free(z_rgba);
        }
    } else if (!parallel_io && ext && !Q_stricmp(ext, ".m32")) {
        byte *z_rgba = NULL;
        int m32_w = 0, m32_h = 0;
        bool m32_alpha = false;
        bool m32_ok = false;
        if (Com_GameIsSoF()) {
            sof_m32_info_t info;
            if (SoF_DecodeM32(file_data, file_size, &z_rgba, &info) == Q_ERR_SUCCESS && z_rgba) {
                m32_w = info.width;
                m32_h = info.height;
                m32_alpha = info.has_alpha;
                m32_ok = true;
            }
        } else {
            h2_tex_info_t info;
            if (H2_DecodeM32(file_data, file_size, &z_rgba, &info) == Q_ERR_SUCCESS && z_rgba) {
                m32_w = info.width;
                m32_h = info.height;
                m32_alpha = info.has_alpha;
                m32_ok = true;
            }
        }
        if (m32_ok && m32_w > 0 && m32_h > 0 &&
            m32_w <= VK_UI_MAX_TEXTURE_SIZE && m32_h <= VK_UI_MAX_TEXTURE_SIZE) {
            size_t bytes = (size_t)m32_w * (size_t)m32_h * 4u;
            native_rgba = (byte *)malloc(bytes);
            if (native_rgba) {
                memcpy(native_rgba, z_rgba, bytes);
                Z_Free(z_rgba);
                FS_FreeFile(file_data);
                *out_w = m32_w;
                *out_h = m32_h;
                *out_rgba = native_rgba;
                if (out_flags) {
                    *out_flags = encoded_flags | (m32_alpha ? IF_TRANSPARENT : IF_OPAQUE);
                }
                return true;
            }
        }
        if (z_rgba)
            Z_Free(z_rgba);
    } else if (!parallel_io && ext && !Q_stricmp(ext, ".bmp")) {
        bool has_alpha = false;
        byte *bmp_rgba = NULL;
        bool bmp_ok = Com_GameIsDaikatana()
            ? DK_DecodeBMP(file_data, file_size, true,
                           &bmp_rgba, &width, &height, &has_alpha)
            : Anox_DecodeBMP(file_data, file_size, malloc,
                             &bmp_rgba, &width, &height, &has_alpha);
        if (bmp_ok && bmp_rgba && width > 0 && height > 0 &&
            width <= VK_UI_MAX_TEXTURE_SIZE && height <= VK_UI_MAX_TEXTURE_SIZE) {
            FS_FreeFile(file_data);
            *out_w = width;
            *out_h = height;
            *out_rgba = bmp_rgba;
            if (out_flags) {
                *out_flags = encoded_flags | (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
            }
            return true;
        }
        free(bmp_rgba);
    } else if (ext && !Q_stricmp(ext, ".dds")) {
        bool has_alpha = false;
        int dds_ret = R_DecodeDDS(file_data, file_size,
                                  &width, &height, &native_rgba,
                                  &has_alpha, malloc);
        if (dds_ret >= 0) {
            if (parallel_io) free(file_data); else FS_FreeFile(file_data);
            *out_w = width;
            *out_h = height;
            *out_rgba = native_rgba;
            if (out_flags) {
                *out_flags = encoded_flags;
            }
            return true;
        }
    } else if (!parallel_io && ext && !Q_stricmp(ext, ".atd")) {
        anox_atd_desc_t desc;
        bool has_alpha = false;
        if (Anox_ParseATD((const char *)file_data, file_size, &desc) &&
            Anox_SynthesizeATD(&desc, anox_vk_atd_load_rgba, free, (void *)path,
                               malloc, &native_rgba, &width, &height, &has_alpha)) {
            FS_FreeFile(file_data);
            *out_w = width;
            *out_h = height;
            *out_rgba = native_rgba;
            if (out_flags) {
                *out_flags = encoded_flags | (has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
            }
            return true;
        }
    }

    byte *decoded = NULL;
    bool has_alpha = false;
    bool ok = R_ImageCodec_DecodeMemoryMalloc(file_data, file_size, ext,
                                              &width, &height, &decoded, &has_alpha);
    if (parallel_io) free(file_data); else FS_FreeFile(file_data);

    if (!ok || !decoded || width <= 0 || height <= 0) {
        free(decoded);
        return false;
    }

    *out_w = width;
    *out_h = height;
    *out_rgba = decoded;
    if (out_flags) {
        *out_flags = encoded_flags;
    }
    return true;
}

static bool VK_UI_LoadRgbaFromFile(const char *path, imagetype_t type, bool alpha_key_zero,
                                   int *out_w, int *out_h,
                                   byte **out_rgba, imageflags_t *out_flags)
{
    return VK_UI_LoadRgbaFromFileEx(path, type, alpha_key_zero, out_w, out_h, out_rgba, out_flags,
                                    NULL, FS_PATH_ANY, false);
}

static bool VK_UI_NormalizeImagePath(char *out_name, size_t out_size,
                                     const char *name, imagetype_t type)
{
    if (!out_name || !out_size || !name || !*name) {
        return false;
    }

    size_t len = 0;

    if (type == IT_PIC || type == IT_FONT) {
        if (*name == '/' || *name == '\\') {
            len = FS_NormalizePathBuffer(out_name, name + 1, out_size);
            if (type == IT_PIC && len < out_size) {
                len = COM_DefaultExtension(out_name,
                                           Com_GameIsHeretic2() ? ".m8" : ".pcx",
                                           out_size);
            }
        } else if (type == IT_FONT && (strchr(name, '/') || strchr(name, '\\'))) {
            if (Com_GameIsHeretic2() &&
                Q_strncasecmp(name, "pics/", 5) != 0 &&
                Q_strncasecmp(name, "fonts/", 6) != 0) {
                len = Q_concat(out_name, out_size, "pics/", name);
                if (len < out_size) {
                    FS_NormalizePath(out_name);
                    len = COM_DefaultExtension(out_name, ".m32", out_size);
                }
            } else {
                len = FS_NormalizePathBuffer(out_name, name, out_size);
                if (Com_GameIsHeretic2() && len < out_size) {
                    len = COM_DefaultExtension(out_name, ".m32", out_size);
                } else if (Com_GameIsAnachronox() && len < out_size) {
                    len = COM_DefaultExtension(out_name, ".tga", out_size);
                }
            }
        } else if (Com_GameIsAnachronox()) {
            if (!Q_stricmp(name, "conchars") || !Q_stricmp(name, "conchars.pcx")) {
                len = Q_strlcpy(out_name, "graphics/fonts/conchars.pcx", out_size);
            } else if (!Q_stricmpn(name, "graphics/", 9) || !Q_stricmpn(name, "pics/", 5) ||
                       !Q_stricmpn(name, "textures/", 9) || !Q_stricmpn(name, "models/", 7)) {
                len = FS_NormalizePathBuffer(out_name, name, out_size);
                if (len < out_size) {
                    len = COM_DefaultExtension(out_name, ".tga", out_size);
                }
            } else {
                len = Q_concat(out_name, out_size, "graphics/", name);
                if (len < out_size) {
                    FS_NormalizePath(out_name);
                    len = COM_DefaultExtension(out_name, ".tga", out_size);
                }
            }
        } else {
            len = Q_concat(out_name, out_size, "pics/", name);
            if (len < out_size) {
                FS_NormalizePath(out_name);
                len = COM_DefaultExtension(out_name,
                                           Com_GameIsHeretic2() ? ".m8" : ".pcx",
                                           out_size);
            }
        }
    } else {
        if (*name == '/' || *name == '\\') {
            len = FS_NormalizePathBuffer(out_name, name + 1, out_size);
        } else {
            len = FS_NormalizePathBuffer(out_name, name, out_size);
        }
    }

    if (len >= out_size) {
        return false;
    }

    return true;
}

static bool VK_UI_ReplaceExtension(char *path, size_t path_size, const char *ext)
{
    if (!path || !*path || !ext || !*ext) {
        return false;
    }

    char *dot = strrchr(path, '.');
    char *slash = strrchr(path, '/');
    char *backslash = strrchr(path, '\\');
    char *sep = slash;
    if (!sep || (backslash && backslash > sep)) {
        sep = backslash;
    }

    if (!dot || (sep && dot < sep)) {
        size_t len = strlen(path);
        if (len + strlen(ext) >= path_size) {
            return false;
        }
        Q_strlcat(path, ext, path_size);
        return true;
    }

    size_t base_len = (size_t)(dot - path);
    if (base_len + strlen(ext) >= path_size) {
        return false;
    }

    path[base_len] = '\0';
    Q_strlcat(path, ext, path_size);
    return true;
}

static bool VK_UI_ExtensionIsPaletted(const char *ext)
{
    if (!ext) {
        return false;
    }
    return !Q_stricmp(ext, ".wal") || !Q_stricmp(ext, ".swl") || !Q_stricmp(ext, ".pcx") ||
           !Q_stricmp(ext, ".m8")  || !Q_stricmp(ext, ".m32") || !Q_stricmp(ext, ".bmp") ||
           !Q_stricmp(ext, ".lmp");
}

static void VK_UI_ReadPalettedDimensions(const char *path, bool is_wal, bool is_swl,
                                         int *out_w, int *out_h,
                                         unsigned winning_path, bool parallel_io)
{
    const char *ext = VK_UI_PathExtension(path);
    const bool is_m8 = ext && !Q_stricmp(ext, ".m8");
    const bool is_m32 = ext && !Q_stricmp(ext, ".m32");
    const bool is_bmp = ext && !Q_stricmp(ext, ".bmp");
    const bool is_lmp = ext && !Q_stricmp(ext, ".lmp");
    uint32_t w = 0;
    uint32_t h = 0;

    if (parallel_io) {
        byte *buf = NULL;
        size_t len = 0;
        if (winning_path) {
            FS_LoadFileMallocParallelEx(path, winning_path, &buf, &len);
        }
        if (!buf && winning_path != FS_PATH_BASE) {
            FS_LoadFileMallocParallelEx(path, FS_PATH_BASE, &buf, &len);
        }
        if (!buf) {
            return;
        }
        if (is_m8 || is_m32) {
            size_t need = is_m32 ? H2_M32_HEADER_SIZE : H2_M8_HEADER_SIZE;
            int iw = 0, ih = 0;
            if (len >= need && H2_ReadTextureDimensions(buf, need, is_m32, &iw, &ih)) {
                w = (uint32_t)iw;
                h = (uint32_t)ih;
            }
        } else if (is_bmp) {
            if (len >= 26 && buf[0] == 'B' && buf[1] == 'M' && RL32(buf + 14) >= 12u) {
                int32_t bw = (int32_t)RL32(buf + 18);
                int32_t bh = (int32_t)RL32(buf + 22);
                if (bw > 0 && bh != 0) {
                    w = (uint32_t)bw;
                    h = (uint32_t)(bh < 0 ? -bh : bh);
                }
            }
        } else if (is_lmp) {
            if (len >= 8) {
                w = RL32(buf + 0);
                h = RL32(buf + 4);
            }
        } else if (is_wal && len >= sizeof(miptex_t)) {
            if (Com_GameIsDaikatana() && buf[0] == DK_WAL_VERSION) {
                w = RL32(buf + 36);
                h = RL32(buf + 40);
            } else {
                const miptex_t *mt = (const miptex_t *)buf;
                w = LittleLong(mt->width);
                h = LittleLong(mt->height);
            }
        } else if (is_swl && len >= 72) {
            w = RL32(buf + 64);
            h = RL32(buf + 68);
        } else if (!is_wal && !is_swl && len >= sizeof(dpcx_t)) {
            const dpcx_t *pcx = (const dpcx_t *)buf;
            int xmin = LittleShort(pcx->xmin);
            int ymin = LittleShort(pcx->ymin);
            int xmax = LittleShort(pcx->xmax);
            int ymax = LittleShort(pcx->ymax);
            if (xmax >= xmin && ymax >= ymin) {
                w = (uint32_t)(xmax - xmin + 1);
                h = (uint32_t)(ymax - ymin + 1);
            }
        }
        free(buf);
    } else {
        qhandle_t f = 0;
        if (winning_path) {
            FS_OpenFile(path, &f, FS_MODE_READ | FS_FLAG_LOADFILE | winning_path);
        }
        if (!f && winning_path != FS_PATH_BASE) {
            FS_OpenFile(path, &f, FS_MODE_READ | FS_FLAG_LOADFILE | FS_PATH_BASE);
        }
        if (!f) {
            return;
        }

        if (is_m8 || is_m32) {
            byte hdr[H2_M8_HEADER_SIZE];
            size_t need = is_m32 ? H2_M32_HEADER_SIZE : H2_M8_HEADER_SIZE;
            int iw = 0, ih = 0;
            if (FS_Read(hdr, need, f) == (int)need &&
                H2_ReadTextureDimensions(hdr, need, is_m32, &iw, &ih)) {
                w = (uint32_t)iw;
                h = (uint32_t)ih;
            }
        } else if (is_bmp) {
            byte hdr[26];
            if (FS_Read(hdr, sizeof(hdr), f) == (int)sizeof(hdr) &&
                hdr[0] == 'B' && hdr[1] == 'M' && RL32(hdr + 14) >= 12u) {
                int32_t bw = (int32_t)RL32(hdr + 18);
                int32_t bh = (int32_t)RL32(hdr + 22);
                if (bw > 0 && bh != 0) {
                    w = (uint32_t)bw;
                    h = (uint32_t)(bh < 0 ? -bh : bh);
                }
            }
        } else if (is_lmp) {
            byte hdr[8];
            if (FS_Read(hdr, sizeof(hdr), f) == (int)sizeof(hdr)) {
                w = RL32(hdr + 0);
                h = RL32(hdr + 4);
            }
        } else if (is_wal) {
            miptex_t mt;
            if (FS_Read(&mt, sizeof(mt), f) == sizeof(mt)) {
                if (Com_GameIsDaikatana() && ((const byte *)&mt)[0] == DK_WAL_VERSION) {
                    w = RL32((const byte *)&mt + 36);
                    h = RL32((const byte *)&mt + 40);
                } else {
                    w = LittleLong(mt.width);
                    h = LittleLong(mt.height);
                }
            }
        } else if (is_swl) {
            byte swl_hdr[72];
            if (FS_Read(swl_hdr, sizeof(swl_hdr), f) == sizeof(swl_hdr)) {
                w = RL32(swl_hdr + 64);
                h = RL32(swl_hdr + 68);
            }
        } else {
            dpcx_t pcx;
            if (FS_Read(&pcx, sizeof(pcx), f) == sizeof(pcx)) {
                int xmin = LittleShort(pcx.xmin);
                int ymin = LittleShort(pcx.ymin);
                int xmax = LittleShort(pcx.xmax);
                int ymax = LittleShort(pcx.ymax);
                if (xmax >= xmin && ymax >= ymin) {
                    w = (uint32_t)(xmax - xmin + 1);
                    h = (uint32_t)(ymax - ymin + 1);
                }
            }
        }
        FS_CloseFile(f);
    }

    if (w >= 1 && w <= VK_UI_MAX_TEXTURE_SIZE &&
        h >= 1 && h <= VK_UI_MAX_TEXTURE_SIZE) {
        *out_w = (int)w;
        *out_h = (int)h;
    }
}

static bool VK_UI_NeedOverrideImage(imagetype_t type, bool paletted)
{
    cvar_t *override_textures = vk_r_override_textures ? vk_r_override_textures
                                                       : Cvar_Get("r_override_textures", "1", CVAR_FILES);
    cvar_t *texture_overrides = vk_r_texture_overrides ? vk_r_texture_overrides
                                                       : Cvar_Get("r_texture_overrides", "-1", CVAR_FILES);
    if (!override_textures || override_textures->integer < 1) {
        return false;
    }
    if (override_textures->integer == 1 && !paletted) {
        return false;
    }
    if (texture_overrides && !(texture_overrides->integer & (1 << type))) {
        return false;
    }
    return true;
}

static bool VK_UI_LoadImageData(const char *normalized_name, imagetype_t type,
                                imageflags_t req_flags, bool use_overrides,
                                bool alpha_key_zero,
                                int *out_w, int *out_h,
                                int *out_logical_w, int *out_logical_h,
                                byte **out_rgba, imageflags_t *out_flags,
                                r_compressed_image_t *out_compressed,
                                bool parallel_io)
{
    if (out_flags) {
        *out_flags = IF_NONE;
    }
    if (out_compressed) {
        memset(out_compressed, 0, sizeof(*out_compressed));
    }

    if (!parallel_io) {
        FS_RefreshDirtyDirIndices();
    }

    const unsigned path_passes[2] = { FS_PATH_GAME, FS_PATH_BASE };
    const int start_pass = FS_IsModActive() ? 0 : 1;
    if (req_flags & IF_KEEP_EXTENSION) {
        for (int p = start_pass; p < 2; ++p) {
            if (VK_UI_LoadRgbaFromFileEx(normalized_name, type, alpha_key_zero, out_w, out_h,
                                         out_rgba, out_flags, out_compressed,
                                         path_passes[p], parallel_io)) {
                if (out_logical_w)
                    *out_logical_w = *out_w;
                if (out_logical_h)
                    *out_logical_h = *out_h;
                return true;
            }
        }
        return false;
    }

    const char *ext = VK_UI_PathExtension(normalized_name);
    bool is_wal = ext && !Q_stricmp(ext, ".wal");
    bool is_swl = ext && !Q_stricmp(ext, ".swl");
    bool paletted = VK_UI_ExtensionIsPaletted(ext);
    uint32_t orig_ext_bit = ext ? FS_DirIndex_ExtBit(ext) : FS_EXT_BIT_NONE;
    char candidate[MAX_QPATH];
    char stem_buf[MAX_QPATH];
    COM_StripExtension(stem_buf, normalized_name, sizeof(stem_buf));

    if (Com_GameIsPaintball2()) {
        char hr4_base[MAX_QPATH];
        if (Paintball2_BuildHr4Path(normalized_name, hr4_base, sizeof(hr4_base))) {
            static const char *const hr4_exts[] = { ".png", ".tga", ".jpg", ".dds", ".ktx2" };
            static const uint32_t hr4_bits[] = {
                FS_EXT_BIT_PNG, FS_EXT_BIT_TGA, FS_EXT_BIT_JPG, FS_EXT_BIT_DDS, FS_EXT_BIT_KTX2
            };
            char hr4_stem[MAX_QPATH];
            COM_StripExtension(hr4_stem, hr4_base, sizeof(hr4_stem));
            for (int p = start_pass; p < 2; ++p) {
                uint32_t hr4_mask = hr4_stem[0] ? FS_QueryStemExts(hr4_stem, path_passes[p]) : UINT32_MAX;
                if (hr4_mask == FS_EXT_BIT_NONE) {
                    continue;
                }
                for (size_t i = 0; i < q_countof(hr4_exts); ++i) {
                    if (!(hr4_mask & hr4_bits[i])) {
                        continue;
                    }
                    Q_strlcpy(candidate, hr4_base, sizeof(candidate));
                    if (!VK_UI_ReplaceExtension(candidate, sizeof(candidate), hr4_exts[i])) {
                        continue;
                    }
                    if (VK_UI_LoadRgbaFromFileEx(candidate, type, alpha_key_zero, out_w, out_h,
                                                 out_rgba, out_flags, out_compressed,
                                                 path_passes[p], parallel_io)) {
                        int lw = max(1, *out_w / 4);
                        int lh = max(1, *out_h / 4);
                        Paintball2_OverrideLogicalDimensions(normalized_name, &lw, &lh);
                        if (out_logical_w)
                            *out_logical_w = lw;
                        if (out_logical_h)
                            *out_logical_h = lh;
                        return true;
                    }
                }
            }
        }
    }

    if (Com_GameIsAnachronox()) {
        static const char *const anox_exts[] = { ".atd", ".tga", ".png", ".pcx", ".bmp", ".jpg", ".dds", ".ktx2" };
        static const uint32_t anox_bits[] = {
            FS_EXT_BIT_OTHER, FS_EXT_BIT_TGA, FS_EXT_BIT_PNG, FS_EXT_BIT_PCX,
            FS_EXT_BIT_BMP, FS_EXT_BIT_JPG, FS_EXT_BIT_DDS, FS_EXT_BIT_KTX2
        };
        for (int p = start_pass; p < 2; ++p) {
            uint32_t stem_exts = stem_buf[0] ? FS_QueryStemExts(stem_buf, path_passes[p]) : UINT32_MAX;
            if (stem_exts == FS_EXT_BIT_NONE) {
                continue;
            }
            for (size_t i = 0; i < q_countof(anox_exts); ++i) {
                if (!(stem_exts & anox_bits[i])) {
                    continue;
                }
                Q_strlcpy(candidate, normalized_name, sizeof(candidate));
                if (!VK_UI_ReplaceExtension(candidate, sizeof(candidate), anox_exts[i])) {
                    continue;
                }
                if (VK_UI_LoadRgbaFromFileEx(candidate, type, alpha_key_zero, out_w, out_h,
                                             out_rgba, out_flags, out_compressed,
                                             path_passes[p], parallel_io)) {
                    if (out_logical_w)
                        *out_logical_w = *out_w;
                    if (out_logical_h)
                        *out_logical_h = *out_h;
                    return true;
                }
            }
        }
    }

    // Match the GL renderer's mod-before-base precedence and r_override_textures /
    // r_texture_overrides behavior: search active mod paths (FS_PATH_GAME) across
    // overrides and original formats before falling back to base paths (FS_PATH_BASE).
    static const char *const override_exts[] = { ".png", ".jpg", ".tga", ".dds", ".ktx2" };
    static const uint32_t override_bits[] = {
        FS_EXT_BIT_PNG, FS_EXT_BIT_JPG, FS_EXT_BIT_TGA, FS_EXT_BIT_DDS, FS_EXT_BIT_KTX2
    };
    static const struct {
        const char *ext;
        uint32_t    bit;
    } fallback_exts[] = {
        { ".m32",  FS_EXT_BIT_M32 },
        { ".m8",   FS_EXT_BIT_M8 },
        { ".wal",  FS_EXT_BIT_WAL },
        { ".swl",  FS_EXT_BIT_OTHER },
        { ".lmp",  FS_EXT_BIT_LMP },
        { ".bmp",  FS_EXT_BIT_BMP },
        { ".atd",  FS_EXT_BIT_OTHER },
        { ".dds",  FS_EXT_BIT_DDS },
        { ".ktx2", FS_EXT_BIT_KTX2 },
        { ".png",  FS_EXT_BIT_PNG },
        { ".tga",  FS_EXT_BIT_TGA },
        { ".jpg",  FS_EXT_BIT_JPG },
        { ".jpeg", FS_EXT_BIT_JPG },
        { ".pcx",  FS_EXT_BIT_PCX },
    };

    for (int p = start_pass; p < 2; ++p) {
        const unsigned pflag = path_passes[p];
        const uint32_t stem_exts = stem_buf[0] ? FS_QueryStemExts(stem_buf, pflag) : UINT32_MAX;
        if (stem_exts == FS_EXT_BIT_NONE) {
            continue;
        }

        if (use_overrides) {
            for (size_t i = 0; i < q_countof(override_exts); ++i) {
                if (!(stem_exts & override_bits[i])) {
                    continue;
                }
                Q_strlcpy(candidate, normalized_name, sizeof(candidate));
                if (!VK_UI_ReplaceExtension(candidate, sizeof(candidate), override_exts[i])) {
                    continue;
                }

                if (VK_UI_LoadRgbaFromFileEx(candidate, type, alpha_key_zero, out_w, out_h,
                                             out_rgba, out_flags, out_compressed,
                                             pflag, parallel_io)) {
                    int lw = *out_w;
                    int lh = *out_h;
                    if (paletted) {
                        uint32_t dim_exts = stem_exts;
                        if (pflag != FS_PATH_BASE && stem_buf[0]) {
                            dim_exts |= FS_QueryStemExts(stem_buf, FS_PATH_BASE);
                        }
                        if (!orig_ext_bit || (dim_exts & orig_ext_bit)) {
                            VK_UI_ReadPalettedDimensions(normalized_name, is_wal, is_swl,
                                                         &lw, &lh, pflag, parallel_io);
                        }
                    }
                    if (Com_GameIsPaintball2())
                        Paintball2_OverrideLogicalDimensions(normalized_name, &lw, &lh);
                    if (out_logical_w)
                        *out_logical_w = lw;
                    if (out_logical_h)
                        *out_logical_h = lh;
                    return true;
                }
            }
        }

        if ((!orig_ext_bit || (stem_exts & orig_ext_bit)) &&
            VK_UI_LoadRgbaFromFileEx(normalized_name, type, alpha_key_zero, out_w, out_h,
                                     out_rgba, out_flags, out_compressed,
                                     pflag, parallel_io)) {
            int lw = *out_w;
            int lh = *out_h;
            if (Com_GameIsPaintball2())
                Paintball2_OverrideLogicalDimensions(normalized_name, &lw, &lh);
            if (out_logical_w)
                *out_logical_w = lw;
            if (out_logical_h)
                *out_logical_h = lh;
            return true;
        }

        if (Com_GameIsSoF() && (stem_exts & FS_EXT_BIT_M32)) {
            Q_strlcpy(candidate, normalized_name, sizeof(candidate));
            if (VK_UI_ReplaceExtension(candidate, sizeof(candidate), ".m32") &&
                VK_UI_LoadRgbaFromFileEx(candidate, type, alpha_key_zero, out_w, out_h,
                                         out_rgba, out_flags, out_compressed,
                                         pflag, parallel_io)) {
                if (out_logical_w)
                    *out_logical_w = *out_w;
                if (out_logical_h)
                    *out_logical_h = *out_h;
                return true;
            }
        }

        for (size_t i = 0; i < q_countof(fallback_exts); ++i) {
            const char *fext = fallback_exts[i].ext;
            const uint32_t fbit = fallback_exts[i].bit;
            if (!(stem_exts & fbit)) {
                continue;
            }
            if (ext && !Q_stricmp(ext, fext)) {
                continue;
            }
            if (use_overrides &&
                (fbit == FS_EXT_BIT_PNG || fbit == FS_EXT_BIT_TGA ||
                 fbit == FS_EXT_BIT_DDS || fbit == FS_EXT_BIT_KTX2 ||
                 (fbit == FS_EXT_BIT_JPG && !Q_stricmp(fext, ".jpg")))) {
                continue;
            }
            if (!Com_GameIsHeretic2() && (fbit == FS_EXT_BIT_M32 || fbit == FS_EXT_BIT_M8)) {
                continue;
            }
            if (!Com_GameIsSiN() && !Q_stricmp(fext, ".swl")) {
                continue;
            }
            if (!Com_GameIsAnachronox() && !Q_stricmp(fext, ".atd")) {
                continue;
            }
            if (fbit == FS_EXT_BIT_LMP && !Com_GameUsesQ1Runtime()) {
                continue;
            }
            if (fbit == FS_EXT_BIT_BMP && !Com_GameIsDaikatana() && !Com_GameIsAnachronox()) {
                continue;
            }
            if (fbit == FS_EXT_BIT_WAL && type != IT_WALL && !Com_GameIsDaikatana()) {
                continue;
            }
            Q_strlcpy(candidate, normalized_name, sizeof(candidate));
            if (!VK_UI_ReplaceExtension(candidate, sizeof(candidate), fext)) {
                continue;
            }

            if (VK_UI_LoadRgbaFromFileEx(candidate, type, alpha_key_zero, out_w, out_h,
                                         out_rgba, out_flags, out_compressed,
                                         pflag, parallel_io)) {
                int lw = *out_w;
                int lh = *out_h;
                if (paletted && !VK_UI_ExtensionIsPaletted(fext)) {
                    uint32_t dim_exts = stem_exts;
                    if (pflag != FS_PATH_BASE && stem_buf[0]) {
                        dim_exts |= FS_QueryStemExts(stem_buf, FS_PATH_BASE);
                    }
                    if (!orig_ext_bit || (dim_exts & orig_ext_bit)) {
                        VK_UI_ReadPalettedDimensions(normalized_name, is_wal, is_swl,
                                                     &lw, &lh, pflag, parallel_io);
                    }
                }
                if (Com_GameIsPaintball2())
                    Paintball2_OverrideLogicalDimensions(normalized_name, &lw, &lh);
                if (out_logical_w)
                    *out_logical_w = lw;
                if (out_logical_h)
                    *out_logical_h = lh;
                return true;
            }
        }

        /* Soldier of Fortune animated .ifl frame lists: resolve first frame */
        if (Com_GameIsSoF() && !parallel_io) {
            Q_strlcpy(candidate, normalized_name, sizeof(candidate));
            if (VK_UI_ReplaceExtension(candidate, sizeof(candidate), ".ifl")) {
                char *ifl_buf = NULL;
                int ifl_len = FS_LoadFileEx(candidate, (void **)&ifl_buf, pflag, TAG_RENDERER);
                if (ifl_buf && ifl_len > 0) {
                    char base_dir[MAX_QPATH];
                    const char *slash = strrchr(candidate, '/');
                    if (slash) {
                        size_t dlen = min((size_t)(slash - candidate), sizeof(base_dir) - 1u);
                        memcpy(base_dir, candidate, dlen);
                        base_dir[dlen] = '\0';
                    } else {
                        base_dir[0] = '\0';
                    }
                    char resolved[MAX_QPATH];
                    bool has_first = SoF_ResolveIFLFirstFrame(ifl_buf, (size_t)ifl_len, base_dir,
                                                              resolved, sizeof(resolved));
                    FS_FreeFile(ifl_buf);
                    if (has_first &&
                        VK_UI_LoadRgbaFromFileEx(resolved, type, alpha_key_zero, out_w, out_h,
                                                 out_rgba, out_flags, out_compressed,
                                                 pflag, false)) {
                        if (out_logical_w)
                            *out_logical_w = *out_w;
                        if (out_logical_h)
                            *out_logical_h = *out_h;
                        return true;
                    }
                } else if (ifl_buf) {
                    FS_FreeFile(ifl_buf);
                }
            }
        }
    }

    return false;
}

// Glow companions have a canonical PCX name. Keep the configured truecolour
// replacement preference and mod-before-base precedence without using the
// generic image fallback list: a same-stem WAL is base wall data, never glow.
static bool VK_UI_LoadGlowmapData(const char *canonical_name, imagetype_t type,
                                  int *out_w, int *out_h, byte **out_rgba,
                                  bool parallel_io)
{
    static const char *const override_exts[] = { ".png", ".tga", ".dds", ".ktx2" };
    static const uint32_t override_bits[] = {
        FS_EXT_BIT_PNG, FS_EXT_BIT_TGA, FS_EXT_BIT_DDS, FS_EXT_BIT_KTX2
    };
    const unsigned path_passes[2] = { FS_PATH_GAME, FS_PATH_BASE };
    const int start_pass = FS_IsModActive() ? 0 : 1;
    const bool use_overrides = VK_UI_NeedOverrideImage(type, true);
    char candidate[MAX_QPATH];
    char stem_buf[MAX_QPATH];
    COM_StripExtension(stem_buf, canonical_name, sizeof(stem_buf));

    if (!parallel_io) {
        FS_RefreshDirtyDirIndices();
    }

    for (int p = start_pass; p < 2; ++p) {
        const unsigned pflag = path_passes[p];
        const uint32_t stem_exts = stem_buf[0] ? FS_QueryStemExts(stem_buf, pflag) : UINT32_MAX;
        if (stem_exts == FS_EXT_BIT_NONE) {
            continue;
        }
        if (use_overrides) {
            for (size_t i = 0; i < q_countof(override_exts); ++i) {
                if (!(stem_exts & override_bits[i])) {
                    continue;
                }
                Q_strlcpy(candidate, canonical_name, sizeof(candidate));
                if (!VK_UI_ReplaceExtension(candidate, sizeof(candidate), override_exts[i])) {
                    continue;
                }
                if (VK_UI_LoadRgbaFromFileEx(candidate, type, false, out_w, out_h, out_rgba,
                                             NULL, NULL, pflag, parallel_io)) {
                    return true;
                }
            }
        }

        if ((stem_exts & FS_EXT_BIT_PCX) &&
            VK_UI_LoadRgbaFromFileEx(canonical_name, type, false, out_w, out_h, out_rgba,
                                     NULL, NULL, pflag, parallel_io)) {
            return true;
        }
    }

    return false;
}
static byte *VK_UI_MipStreamDownsample(const byte *src, int src_w, int src_h,
                                       int ceil_dim, int *out_w, int *out_h)
{
    int w = src_w;
    int h = src_h;
    byte *buf = malloc((size_t)w * (size_t)h * 4u);
    if (!buf) {
        return NULL;
    }
    memcpy(buf, src, (size_t)w * (size_t)h * 4u);
    while ((w > ceil_dim || h > ceil_dim) && (w > 1 || h > 1)) {
        int nw = max(w >> 1, 1);
        int nh = max(h >> 1, 1);
        byte *next = malloc((size_t)nw * (size_t)nh * 4u);
        if (!next) {
            free(buf);
            return NULL;
        }
        for (int y = 0; y < nh; y++) {
            int sy0 = min(y * 2, h - 1);
            int sy1 = min(sy0 + 1, h - 1);
            for (int x = 0; x < nw; x++) {
                int sx0 = min(x * 2, w - 1);
                int sx1 = min(sx0 + 1, w - 1);
                const byte *p00 = buf + ((size_t)sy0 * (size_t)w + (size_t)sx0) * 4u;
                const byte *p10 = buf + ((size_t)sy0 * (size_t)w + (size_t)sx1) * 4u;
                const byte *p01 = buf + ((size_t)sy1 * (size_t)w + (size_t)sx0) * 4u;
                const byte *p11 = buf + ((size_t)sy1 * (size_t)w + (size_t)sx1) * 4u;
                byte *dst = next + ((size_t)y * (size_t)nw + (size_t)x) * 4u;
                for (int c = 0; c < 4; c++) {
                    dst[c] = (byte)(((unsigned)p00[c] + p10[c] + p01[c] + p11[c] + 2u) >> 2);
                }
            }
        }
        free(buf);
        buf = next;
        w = nw;
        h = nh;
    }
    *out_w = w;
    *out_h = h;
    return buf;
}

static qhandle_t VK_UI_CreateImage(const char *name, imagetype_t type, imageflags_t flags,
                                   int width, int height, const byte *rgba)
{
    qhandle_t handle = 0;
    vk_ui_image_t *image = VK_UI_AllocImageSlot(&handle);
    if (!image) {
        return 0;
    }

    memset(image, 0, sizeof(*image));
    image->in_use = true;
    image->freshly_created = true;
    image->last_reg_seq = vk_ui.registration_sequence;
    image->fs_generation = R_TexLru_GetFsGeneration();
    image->type = type;
    image->flags = flags;
    image->format = VK_UI_UseSrgbFormat(type, flags)
        ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    image->bytes_per_pixel = 4u;
    image->width = width;
    image->height = height;
    image->logical_width = width;
    image->logical_height = height;
    image->transparent = VK_UI_ImageHasTransparency(rgba, (size_t)width * (size_t)height);

    if (name) {
        Q_strlcpy(image->name, name, sizeof(image->name));
    }

    if (image->transparent) {
        image->flags = (image->flags & ~IF_OPAQUE) | IF_TRANSPARENT;
    } else {
        image->flags = (image->flags & ~IF_TRANSPARENT) | IF_OPAQUE;
    }

    byte *saturation_rgba = NULL;
    if (!VK_UI_ApplyTextureSaturation(image, width, height, rgba,
                                       &saturation_rgba)) {
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }

    const byte *upload_rgba = saturation_rgba ? saturation_rgba : rgba;
    byte *gamma_rgba = NULL;
    if (!VK_UI_ApplyTextureGamma(image, width, height, upload_rgba,
                                 &gamma_rgba)) {
        free(saturation_rgba);
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }
    if (gamma_rgba) {
        upload_rgba = gamma_rgba;
    }
    byte *picmip_rgba = NULL;
    if (!VK_UI_ApplyPicmip(image, &width, &height, upload_rgba,
                           &picmip_rgba)) {
        free(gamma_rgba);
        free(saturation_rgba);
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }
    if (picmip_rgba) {
        upload_rgba = picmip_rgba;
        image->transparent = VK_UI_ImageHasTransparency(
            upload_rgba, (size_t)width * (size_t)height);
    }

    const bool stream_eligible =
        R_MipStream_IsEnabled() && name && *name && name[0] != '*' &&
        (type == IT_WALL || type == IT_SKIN) &&
        !(flags & (IF_CUBEMAP | IF_PERMANENT | IF_SCRAP | IF_SPECIAL | IF_CLASSIC_SKY));
    const int ceil_dim = R_MipStream_EntryCeiling();
    const int full_w = width;
    const int full_h = height;
    byte *stream_tail_rgba = NULL;
    bool loaded_tail_only = false;
    if (stream_eligible && (width > ceil_dim || height > ceil_dim)) {
        int tw = 0, th = 0;
        stream_tail_rgba = VK_UI_MipStreamDownsample(upload_rgba, width, height, ceil_dim, &tw, &th);
        if (stream_tail_rgba) {
            upload_rgba = stream_tail_rgba;
            width = tw;
            height = th;
            loaded_tail_only = true;
        }
    }

    if (!VK_UI_SetImagePixels(image, width, height, upload_rgba)) {
        free(stream_tail_rgba);
        free(picmip_rgba);
        free(gamma_rgba);
        free(saturation_rgba);
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }

    free(stream_tail_rgba);
    free(picmip_rgba);
    free(gamma_rgba);
    free(saturation_rgba);

    if (stream_eligible) {
        uint32_t full_b = loaded_tail_only
            ? max((uint32_t)min((uint64_t)full_w * (uint64_t)full_h * 16ULL / 3ULL,
                                (uint64_t)UINT32_MAX),
                  image->gpu_bytes)
            : image->gpu_bytes;
        R_MipStream_RegisterTexture(handle, name, full_w, full_h, width, height,
                                    image->gpu_bytes, full_b,
                                    !loaded_tail_only);
    }

    VK_UI_NameTableInsert(handle);
    return handle;
}

static qhandle_t VK_UI_CreateCompressedImage(const char *name, imagetype_t type,
                                             imageflags_t flags,
                                             const r_compressed_image_t *cimg)
{
    if (!cimg || !cimg->data || cimg->mip_count == 0) {
        return 0;
    }

    const bool use_srgb = VK_UI_UseSrgbFormat(type, flags);
    const VkFormat vk_fmt = use_srgb
        ? VK_UI_CompressedVkFormatForColorSpace(cimg->format, true)
        : VK_UI_CompressedVkFormat(cimg->format);
    if (vk_fmt == VK_FORMAT_UNDEFINED) {
        return 0;
    }

    vk_ui_image_t probe = { .type = type, .flags = flags };
    if (name) {
        Q_strlcpy(probe.name, name, sizeof(probe.name));
    }
    if (VK_UI_ShouldApplyTextureSaturation(&probe)) {
        return 0;
    }

    uint32_t start_mip = 0;
    if (VK_UI_ShouldPicmip(&probe) && r_picmip && r_picmip->integer > 0) {
        int shift = Cvar_ClampInteger(r_picmip, 0, 31);
        if (shift > 0 && cimg->mip_count > 1u) {
            start_mip = min((uint32_t)shift, cimg->mip_count - 1u);
        } else if (shift > 0) {
            return 0;
        }
    }

    const uint32_t max_dim = vk_ui.ctx && vk_ui.ctx->max_texture_size
        ? vk_ui.ctx->max_texture_size : VK_UI_MAX_TEXTURE_SIZE;
    while (start_mip + 1u < cimg->mip_count &&
           (cimg->mips[start_mip].width > max_dim ||
            cimg->mips[start_mip].height > max_dim)) {
        start_mip++;
    }
    if (cimg->mips[start_mip].width > max_dim ||
        cimg->mips[start_mip].height > max_dim) {
        return 0;
    }

    qhandle_t handle = 0;
    vk_ui_image_t *image = VK_UI_AllocImageSlot(&handle);
    if (!image) {
        return 0;
    }

    const uint32_t uploaded_mips = min(cimg->mip_count - start_mip, (uint32_t)R_KTX2_MAX_MIP_LEVELS);
    const int base_w = (int)cimg->mips[start_mip].width;
    const int base_h = (int)cimg->mips[start_mip].height;

    memset(image, 0, sizeof(*image));
    image->in_use = true;
    image->freshly_created = true;
    image->last_reg_seq = vk_ui.registration_sequence;
    image->fs_generation = R_TexLru_GetFsGeneration();
    image->type = type;
    image->flags = flags | (cimg->has_alpha ? IF_TRANSPARENT : IF_OPAQUE);
    image->transparent = cimg->has_alpha;
    image->width = base_w;
    image->height = base_h;
    image->logical_width = (int)cimg->width;
    image->logical_height = (int)cimg->height;
    image->format = vk_fmt;
    image->mip_levels = uploaded_mips;
    image->bytes_per_pixel = 1u;
    if (name) {
        Q_strlcpy(image->name, name, sizeof(image->name));
    }

    if (!VK_UI_CreateImageStorage(image, base_w, base_h) ||
        !VK_UI_AllocDescriptorSet(image) ||
        !VK_UI_UploadCompressedImageData(image, cimg, start_mip)) {
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }

    VK_UI_UpdateDescriptorSet(image);
    VK_UI_NameTableInsert(handle);
    return handle;
}

// OpenGL discovers glow replacements from the base image name and always
// reads an exact *_glow.pcx file. Keep that data relationship in Vulkan's
// image registry rather than treating it as a second UI draw texture. Walls
// consume glow alpha in the lightmap path; skins consume premultiplied RGB in
// the entity emission path.
static void VK_UI_AssociateGlowmap(qhandle_t base_handle)
{
    vk_ui_image_t *base = VK_UI_ImageForHandle(base_handle);
    if (!base || base->internal_glowmap || base->glow_image ||
        (base->flags & IF_SPECIAL) || !vk_r_glowmaps ||
        !vk_r_glowmaps->integer ||
        (base->type != IT_WALL && base->type != IT_SKIN)) {
        return;
    }

    char glow_name[MAX_QPATH];
    Q_strlcpy(glow_name, base->name, sizeof(glow_name));
    if (!VK_UI_ReplaceExtension(glow_name, sizeof(glow_name), "_glow.pcx")) {
        return;
    }

    if (VK_UI_GlowMissCheck(glow_name, base->type)) {
        return;
    }

    int width = 0;
    int height = 0;
    byte *rgba = NULL;
    // Glow companions preserve the default truecolour sibling preference,
    // then use the exact *_glow.pcx file. This is native Vulkan texture
    // registration and never uses a same-stem base WAL as glow data.
    if (!VK_UI_LoadGlowmapData(glow_name, base->type, &width, &height, &rgba, false)) {
        VK_UI_GlowMissRecord(glow_name, base->type);
        return;
    }

    if (base->type == IT_SKIN) {
        size_t pixel_count;
        if (VK_UI_TexturePixelCount(width, height, &pixel_count)) {
            for (size_t i = 0; i < pixel_count; ++i) {
                byte *pixel = &rgba[i * 4];
                const float alpha = pixel[3] * (1.0f / 255.0f);
                pixel[0] = (byte)(pixel[0] * alpha);
                pixel[1] = (byte)(pixel[1] * alpha);
                pixel[2] = (byte)(pixel[2] * alpha);
            }
        }
    }

    // Creating an image can grow the registry, so don't retain `base` across
    // the allocation. Reuse its material flags/type for matching sampler
    // wrapping, as OpenGL does for a paired skin or wall texture.
    const imagetype_t type = base->type;
    // GL uploads glow companions as turbulent to skip material colour
    // adjustment. Keep that native data contract so desaturation applies only
    // to the base wall material.
    const imageflags_t flags = base->flags | IF_TURBULENT;
    qhandle_t glow_handle = VK_UI_CreateImage(glow_name, type, flags,
                                              width, height, rgba);
    free(rgba);
    if (!glow_handle) {
        return;
    }

    vk_ui_image_t *glow = VK_UI_ImageForHandle(glow_handle);
    base = VK_UI_ImageForHandle(base_handle);
    if (!base || !glow) {
        return;
    }

    glow->internal_glowmap = true;
    base->glow_image = glow_handle;
    // Only stall the device if the base descriptor set has already been
    // handed to a frame's command buffer. Freshly created textures during
    // registration have never been bound yet.
    if (!base->freshly_created) {
        VK_Debug_RecordWaitIdle(true);
        vkDeviceWaitIdle(vk_ui.ctx->device);
    }
    VK_UI_UpdateDescriptorSet(base);
}

static void VK_UI_EnsureDefaultImages(void)
{
    if (vk_ui.white_image && vk_ui.missing_image) {
        return;
    }

    static const byte white_rgba[4] = { 255, 255, 255, 255 };

    static const byte missing_rgba[4 * 4] = {
        255, 0, 255, 255,   0, 0, 0, 255,
        0, 0, 0, 255,       255, 0, 255, 255,
    };

    if (!vk_ui.white_image) {
        vk_ui.white_image = VK_UI_CreateImage("**white**", IT_PIC, IF_PERMANENT | IF_SPECIAL,
                                              1, 1, white_rgba);
    }

    if (!vk_ui.missing_image) {
        vk_ui.missing_image = VK_UI_CreateImage("**missing**", IT_PIC, IF_PERMANENT | IF_SPECIAL,
                                                2, 2, missing_rgba);
    }
}

static VkRect2D VK_UI_DefaultScissor(void)
{
    const int cx = R_CropActive() ? max(0, r_config.crop_x) : 0;
    const int cy = R_CropActive() ? max(0, r_config.crop_y) : 0;
    VkRect2D scissor = {
        .offset = { cx, cy },
        .extent = {
            .width = (uint32_t)max(r_config.width, 0),
            .height = (uint32_t)max(r_config.height, 0),
        },
    };

    return scissor;
}

static VkRect2D VK_UI_CurrentScissor(void)
{
    if (!vk_ui.clip_enabled) {
        return VK_UI_DefaultScissor();
    }

    int left = max(0, vk_ui.clip_pixels.left);
    int top = max(0, vk_ui.clip_pixels.top);
    int right = min(r_config.width, vk_ui.clip_pixels.right);
    int bottom = min(r_config.height, vk_ui.clip_pixels.bottom);

    if (right <= left || bottom <= top) {
        VkRect2D empty = { .offset = { 0, 0 }, .extent = { 0, 0 } };
        return empty;
    }

    const int cx = R_CropActive() ? max(0, r_config.crop_x) : 0;
    const int cy = R_CropActive() ? max(0, r_config.crop_y) : 0;
    VkRect2D scissor = {
        .offset = { cx + left, cy + top },
        .extent = {
            .width = (uint32_t)(right - left),
            .height = (uint32_t)(bottom - top),
        },
    };

    return scissor;
}

static inline float VK_UI_VirtualWidthScaled(void)
{
    float width = vk_ui.virtual_width * vk_ui.scale;
    if (width <= 0.0f) {
        width = 1.0f;
    }
    return width;
}

static inline float VK_UI_VirtualHeightScaled(void)
{
    float height = vk_ui.virtual_height * vk_ui.scale;
    if (height <= 0.0f) {
        height = 1.0f;
    }
    return height;
}

static inline void VK_UI_ToNdc(float x, float y, float *out_x, float *out_y)
{
    float vw = VK_UI_VirtualWidthScaled();
    float vh = VK_UI_VirtualHeightScaled();

    *out_x = (x / vw) * 2.0f - 1.0f;
    *out_y = 1.0f - (y / vh) * 2.0f;
}

static void VK_UI_ResolvePic(qhandle_t *inout_pic)
{
    if (*inout_pic == 0) {
        *inout_pic = vk_ui.white_image;
    }

    vk_ui_image_t *image = VK_UI_ImageForHandle(*inout_pic);
    if (!image || !image->descriptor_set) {
        *inout_pic = vk_ui.missing_image ? vk_ui.missing_image : vk_ui.white_image;
    }
}

static bool VK_UI_EnqueueQuad(float x, float y, float w, float h,
                              float s1, float t1, float s2, float t2,
                              color_t color, qhandle_t pic)
{
    if (w == 0.0f || h == 0.0f) {
        return true;
    }

    VK_UI_EnsureDefaultImages();
    VK_UI_ResolvePic(&pic);

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || !image->descriptor_set) {
        return false;
    }
    image->freshly_created = false;

    uint32_t needed_vertices = 0;
    uint32_t needed_indices = 0;
    uint32_t needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.vertex_count, 4, &needed_vertices, "vertex") ||
        !VK_UI_AddCount(vk_ui.index_count, 6, &needed_indices, "index") ||
        !VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "draw") ||
        !VK_UI_EnsureDrawCapacity(needed_vertices, needed_indices, needed_draws)) {
        return false;
    }

    uint32_t base_vertex = vk_ui.vertex_count;
    uint32_t base_index = vk_ui.index_count;

    float x0, y0, x1, y1;
    VK_UI_ToNdc(x, y, &x0, &y0);
    VK_UI_ToNdc(x + w, y + h, &x1, &y1);

    vk_ui.vertices[vk_ui.vertex_count + 0] = (vk_ui_vertex_t){ .pos = { x0, y0 }, .uv = { s1, t1 }, .color = color.u32 };
    vk_ui.vertices[vk_ui.vertex_count + 1] = (vk_ui_vertex_t){ .pos = { x1, y0 }, .uv = { s2, t1 }, .color = color.u32 };
    vk_ui.vertices[vk_ui.vertex_count + 2] = (vk_ui_vertex_t){ .pos = { x1, y1 }, .uv = { s2, t2 }, .color = color.u32 };
    vk_ui.vertices[vk_ui.vertex_count + 3] = (vk_ui_vertex_t){ .pos = { x0, y1 }, .uv = { s1, t2 }, .color = color.u32 };

    vk_ui.indices[vk_ui.index_count + 0] = base_vertex + 0;
    vk_ui.indices[vk_ui.index_count + 1] = base_vertex + 2;
    vk_ui.indices[vk_ui.index_count + 2] = base_vertex + 3;
    vk_ui.indices[vk_ui.index_count + 3] = base_vertex + 0;
    vk_ui.indices[vk_ui.index_count + 4] = base_vertex + 1;
    vk_ui.indices[vk_ui.index_count + 5] = base_vertex + 2;

    vk_ui.vertex_count = needed_vertices;
    vk_ui.index_count = needed_indices;

    VkRect2D scissor = VK_UI_CurrentScissor();

    if (vk_ui.draw_count > 0) {
        vk_ui_draw_t *prev = &vk_ui.draws[vk_ui.draw_count - 1];
        if (!prev->mesh3d_cmd_plus1 &&
            !prev->sdf_cmd_plus1 &&
            prev->layer_id == vk_ui.current_layer_id &&
            prev->descriptor_set == image->descriptor_set &&
            prev->blend_mode == R_UI_BLEND_ALPHA &&
            prev->scissor.offset.x == scissor.offset.x &&
            prev->scissor.offset.y == scissor.offset.y &&
            prev->scissor.extent.width == scissor.extent.width &&
            prev->scissor.extent.height == scissor.extent.height &&
            prev->first_index + prev->index_count == base_index) {
            prev->index_count += 6;
            return true;
        }
    }

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    draw->first_index = base_index;
    draw->index_count = 6;
    draw->descriptor_set = image->descriptor_set;
    draw->scissor = scissor;
    draw->showtris_first_vertex = 0;
    draw->showtris_vertex_count = 0;
    draw->mesh3d_cmd_plus1 = 0;
    draw->sdf_cmd_plus1 = 0;
    draw->blend_mode = R_UI_BLEND_ALPHA;
    draw->layer_id = vk_ui.current_layer_id;

    return true;
}

// Emits an 8-vertex vignette ring (solid outer edge fading to a transparent
// inner rect), mirroring the GL renderer's GL_DrawVignette.
static bool VK_UI_EnqueueVignette(float x, float y, float w, float h,
                                  float frac, color_t outer)
{
    static const uint32_t ring_indices[24] = {
        0, 5, 4, 0, 1, 5, 1, 6, 5, 1, 2, 6,
        6, 2, 3, 6, 3, 7, 0, 7, 3, 0, 4, 7
    };

    VK_UI_EnsureDefaultImages();

    vk_ui_image_t *image = VK_UI_ImageForHandle(vk_ui.white_image);
    if (!image || !image->descriptor_set) {
        return false;
    }

    uint32_t needed_vertices = 0;
    uint32_t needed_indices = 0;
    uint32_t needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.vertex_count, 8, &needed_vertices, "vertex") ||
        !VK_UI_AddCount(vk_ui.index_count, 24, &needed_indices, "index") ||
        !VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "draw") ||
        !VK_UI_EnsureDrawCapacity(needed_vertices, needed_indices, needed_draws)) {
        return false;
    }

    color_t inner = outer;
    inner.a = 0;

    float distance = min(w, h) * frac;
    float corners[8][2] = {
        { x, y },
        { x + w, y },
        { x + w, y + h },
        { x, y + h },
        { x + distance, y + distance },
        { x + w - distance, y + distance },
        { x + w - distance, y + h - distance },
        { x + distance, y + h - distance },
    };

    uint32_t base_vertex = vk_ui.vertex_count;
    uint32_t base_index = vk_ui.index_count;

    for (int i = 0; i < 8; i++) {
        float nx, ny;
        VK_UI_ToNdc(corners[i][0], corners[i][1], &nx, &ny);
        vk_ui.vertices[vk_ui.vertex_count + i] = (vk_ui_vertex_t){
            .pos = { nx, ny },
            .uv = { 0.0f, 0.0f },
            .color = (i < 4) ? outer.u32 : inner.u32,
        };
    }

    for (int i = 0; i < 24; i++) {
        vk_ui.indices[vk_ui.index_count + i] = base_vertex + ring_indices[i];
    }

    vk_ui.vertex_count = needed_vertices;
    vk_ui.index_count = needed_indices;

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    draw->first_index = base_index;
    draw->index_count = 24;
    draw->descriptor_set = image->descriptor_set;
    draw->scissor = VK_UI_CurrentScissor();
    draw->showtris_first_vertex = 0;
    draw->showtris_vertex_count = 0;
    draw->mesh3d_cmd_plus1 = 0;
    draw->sdf_cmd_plus1 = 0;
    draw->blend_mode = R_UI_BLEND_ALPHA;
    draw->layer_id = vk_ui.current_layer_id;

    return true;
}

void VK_UI_DrawScreenBlend(const refdef_t *fd, float vignette_frac)
{
    if (!fd) {
        return;
    }

    // The refdef rect is in real pixel coordinates; convert to the current
    // virtual 2D coordinate space used by the UI queue.
    float sx = VK_UI_VirtualWidthScaled() / (float)max(r_config.width, 1);
    float sy = VK_UI_VirtualHeightScaled() / (float)max(r_config.height, 1);
    float x = (float)fd->x * sx;
    float y = (float)fd->y * sy;
    float w = (float)fd->width * sx;
    float h = (float)fd->height * sy;

    if (fd->screen_blend[3] > 0.0f) {
        color_t color = COLOR_RGBA(
            (uint8_t)(Q_clipf(fd->screen_blend[0], 0.0f, 1.0f) * 255.0f + 0.5f),
            (uint8_t)(Q_clipf(fd->screen_blend[1], 0.0f, 1.0f) * 255.0f + 0.5f),
            (uint8_t)(Q_clipf(fd->screen_blend[2], 0.0f, 1.0f) * 255.0f + 0.5f),
            (uint8_t)(Q_clipf(fd->screen_blend[3], 0.0f, 1.0f) * 255.0f + 0.5f));
        VK_UI_EnqueueQuad(x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f,
                          color, vk_ui.white_image);
    }

    if (fd->damage_blend[3] > 0.0f) {
        color_t outer = COLOR_RGBA(
            (uint8_t)(Q_clipf(fd->damage_blend[0], 0.0f, 1.0f) * 255.0f + 0.5f),
            (uint8_t)(Q_clipf(fd->damage_blend[1], 0.0f, 1.0f) * 255.0f + 0.5f),
            (uint8_t)(Q_clipf(fd->damage_blend[2], 0.0f, 1.0f) * 255.0f + 0.5f),
            (uint8_t)(Q_clipf(fd->damage_blend[3], 0.0f, 1.0f) * 255.0f + 0.5f));
        if (vignette_frac > 0.0f) {
            VK_UI_EnqueueVignette(x, y, w, h, vignette_frac, outer);
        } else {
            VK_UI_EnqueueQuad(x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f,
                              outer, vk_ui.white_image);
        }
    }
}

static bool VK_UI_EnqueueRotatedQuad(float x, float y, float w, float h,
                                     float s1, float t1, float s2, float t2,
                                     float angle, float pivot_x, float pivot_y,
                                     color_t color, qhandle_t pic)
{
    if (w == 0.0f || h == 0.0f) {
        return true;
    }

    VK_UI_EnsureDefaultImages();
    VK_UI_ResolvePic(&pic);

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || !image->descriptor_set) {
        return false;
    }
    image->freshly_created = false;

    uint32_t needed_vertices = 0;
    uint32_t needed_indices = 0;
    uint32_t needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.vertex_count, 4, &needed_vertices, "vertex") ||
        !VK_UI_AddCount(vk_ui.index_count, 6, &needed_indices, "index") ||
        !VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "draw") ||
        !VK_UI_EnsureDrawCapacity(needed_vertices, needed_indices, needed_draws)) {
        return false;
    }

    float hw = w * 0.5f;
    float hh = h * 0.5f;

    float local_x[4] = {
        -hw + pivot_x,
         hw + pivot_x,
         hw + pivot_x,
        -hw + pivot_x,
    };

    float local_y[4] = {
        -hh + pivot_y,
        -hh + pivot_y,
         hh + pivot_y,
         hh + pivot_y,
    };

    float u[4] = { s1, s2, s2, s1 };
    float v[4] = { t1, t1, t2, t2 };

    float s = sinf(angle);
    float c = cosf(angle);

    uint32_t base_vertex = vk_ui.vertex_count;
    uint32_t base_index = vk_ui.index_count;

    for (int i = 0; i < 4; ++i) {
        float rx = local_x[i] * c - local_y[i] * s;
        float ry = local_x[i] * s + local_y[i] * c;

        float ndc_x, ndc_y;
        VK_UI_ToNdc(rx + x, ry + y, &ndc_x, &ndc_y);

        vk_ui.vertices[vk_ui.vertex_count + i] = (vk_ui_vertex_t){
            .pos = { ndc_x, ndc_y },
            .uv = { u[i], v[i] },
            .color = color.u32,
        };
    }

    vk_ui.indices[vk_ui.index_count + 0] = base_vertex + 0;
    vk_ui.indices[vk_ui.index_count + 1] = base_vertex + 2;
    vk_ui.indices[vk_ui.index_count + 2] = base_vertex + 3;
    vk_ui.indices[vk_ui.index_count + 3] = base_vertex + 0;
    vk_ui.indices[vk_ui.index_count + 4] = base_vertex + 1;
    vk_ui.indices[vk_ui.index_count + 5] = base_vertex + 2;

    vk_ui.vertex_count = needed_vertices;
    vk_ui.index_count = needed_indices;

    VkRect2D scissor = VK_UI_CurrentScissor();

    if (vk_ui.draw_count > 0) {
        vk_ui_draw_t *prev = &vk_ui.draws[vk_ui.draw_count - 1];
        if (!prev->mesh3d_cmd_plus1 &&
            !prev->sdf_cmd_plus1 &&
            prev->layer_id == vk_ui.current_layer_id &&
            prev->descriptor_set == image->descriptor_set &&
            prev->blend_mode == R_UI_BLEND_ALPHA &&
            prev->scissor.offset.x == scissor.offset.x &&
            prev->scissor.offset.y == scissor.offset.y &&
            prev->scissor.extent.width == scissor.extent.width &&
            prev->scissor.extent.height == scissor.extent.height &&
            prev->first_index + prev->index_count == base_index) {
            prev->index_count += 6;
            return true;
        }
    }

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    draw->first_index = base_index;
    draw->index_count = 6;
    draw->descriptor_set = image->descriptor_set;
    draw->scissor = scissor;
    draw->showtris_first_vertex = 0;
    draw->showtris_vertex_count = 0;
    draw->mesh3d_cmd_plus1 = 0;
    draw->sdf_cmd_plus1 = 0;
    draw->blend_mode = R_UI_BLEND_ALPHA;
    draw->layer_id = vk_ui.current_layer_id;

    return true;
}

bool VK_UI_Init(vk_context_t *ctx)
{
    memset(&vk_ui, 0, sizeof(vk_ui));

    if (!ctx) {
        Com_SetLastError("Vulkan UI: context is missing");
        return false;
    }

    vk_ui.ctx = ctx;
    vk_ui.initialized = true;
    vk_ui.scale = 1.0f;
    vk_ui.registration_sequence = 1;

    // Pre-populate BC format support cache on the main thread so parallel
    // texture prefetch workers never race on compressed_fmt_queried_mask.
    for (int f = (int)R_TEX_FMT_BC1_RGB; f <= (int)R_TEX_FMT_BC7; ++f) {
        (void)VK_UI_CompressedVkFormat((r_tex_compressed_fmt_t)f);
    }
    // This is shared renderer material policy, not an OpenGL route. Mark it
    // CVAR_FILES like OpenGL so image registrations refresh after a toggle.
    vk_r_glowmaps = Cvar_Get("r_glowmaps", "1", CVAR_FILES);
    vk_r_override_textures = Cvar_Get("r_override_textures", "1", CVAR_FILES);
    vk_r_texture_overrides = Cvar_Get("r_texture_overrides", "-1", CVAR_FILES);
    // The shared preference drives native samplers; vk_anisotropy remains a
    // Vulkan-specific compatibility alias for existing configs and scripts.
    VK_UI_RegisterAnisotropyCvars(ctx);
    VK_UI_RegisterTextureFilterCvars();
    VK_UI_RegisterTextureSaturationCvars();
    VK_UI_RegisterGammaCvars();
    // Match the shared OpenGL material upload-quality policy. These values
    // are consumed at native image registration, so CVAR_FILES requests the
    // normal image refresh when a player changes quality.
    r_picmip = Cvar_Get("r_picmip", "0", CVAR_ARCHIVE | CVAR_FILES);
    r_nomip = Cvar_Get("r_nomip", "0", CVAR_ARCHIVE | CVAR_FILES);
    r_picmip_filter = Cvar_Get("r_picmip_filter", "3",
                               CVAR_ARCHIVE | CVAR_FILES);
    r_picmip_filter_legacy = Cvar_Get("r_picmipFilter", r_picmip_filter->string,
                                      CVAR_NOARCHIVE);
    R_CvarSync_Register(r_picmip_filter, r_picmip_filter_legacy, NULL);
    vk_gl_downsample_skins = Cvar_Get("gl_downsample_skins", "1",
                                      CVAR_FILES);
    vk_bilerp_chars = Cvar_Get("vk_bilerp_chars", "0", CVAR_ARCHIVE);
    vk_bilerp_chars->changed = VK_UI_BilerpChanged;
    vk_bilerp_pics = Cvar_Get("vk_bilerp_pics", "0", CVAR_ARCHIVE);
    vk_bilerp_pics->changed = VK_UI_BilerpChanged;
    vk_bilerp_skies = Cvar_Get("vk_bilerp_skies", "1", CVAR_ARCHIVE);
    vk_bilerp_skies->changed = VK_UI_BilerpChanged;
    r_gpu_compressed_textures = Cvar_Get("r_gpu_compressed_textures", "1",
                                         CVAR_ARCHIVE | CVAR_FILES);
    r_gpu_mipmaps = Cvar_Get("r_gpu_mipmaps", "1", CVAR_ARCHIVE | CVAR_FILES);
    vk_r_texture_lru_mb = Cvar_Get("r_texture_lru_mb", "-1", CVAR_ARCHIVE);

    if (!VK_UI_EnsureImageCapacity(VK_UI_INITIAL_IMAGE_CAPACITY)) {
        goto fail;
    }

    if (!VK_UI_EnsureHostBuffers()) {
        goto fail;
    }

    if (!VK_UI_CreateSamplers(ctx, &vk_ui.sampler_repeat,
                              &vk_ui.sampler_clamp,
                              &vk_ui.sampler_nearest_repeat,
                              &vk_ui.sampler_nearest_clamp,
                              &vk_ui.sampler_material_repeat)) {
        goto fail;
    }

    VkDescriptorSetLayoutBinding bindings[4] = {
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

    VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = q_countof(bindings),
        .pBindings = bindings,
    };

    if (!VK_UI_Check(vkCreateDescriptorSetLayout(ctx->device, &layout_info, NULL,
                                                 &vk_ui.descriptor_set_layout),
                     "vkCreateDescriptorSetLayout")) {
        goto fail;
    }

    VkDescriptorPoolSize pool_size = {
        .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 32768,
    };

    VkDescriptorPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 8192,
        .poolSizeCount = 1,
        .pPoolSizes = &pool_size,
    };

    if (!VK_UI_Check(vkCreateDescriptorPool(ctx->device, &pool_info, NULL, &vk_ui.descriptor_pool),
                     "vkCreateDescriptorPool")) {
        goto fail;
    }

    VkPipelineLayoutCreateInfo pipeline_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &vk_ui.descriptor_set_layout,
    };

    if (!VK_UI_Check(vkCreatePipelineLayout(ctx->device, &pipeline_layout_info, NULL,
                                            &vk_ui.pipeline_layout),
                     "vkCreatePipelineLayout")) {
        goto fail;
    }

    VkPushConstantRange sdf_pc_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = sizeof(vk_ui_sdf_pc_t),
    };
    VkPipelineLayoutCreateInfo sdf_layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 0,
        .pSetLayouts = NULL,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &sdf_pc_range,
    };
    if (!VK_UI_Check(vkCreatePipelineLayout(ctx->device, &sdf_layout_info, NULL,
                                            &vk_ui.sdf_pipeline_layout),
                     "vkCreatePipelineLayout(sdf)")) {
        goto fail;
    }

    if (!VK_Mesh3D_Init(ctx)) {
        goto fail;
    }

    VK_UI_RefreshVirtualMetrics();
    return true;

fail:
    VK_UI_Shutdown(ctx);
    return false;
}

static void VK_UI_DestroyLayerPool(void)
{
    if (!vk_ui.ctx || !vk_ui.ctx->device)
        return;
    VkDevice dev = vk_ui.ctx->device;
    for (uint32_t f = 0; f < VK_MAX_FRAMES_IN_FLIGHT; ++f) {
        for (uint32_t i = 0; i < R_UI_MAX_OFFSCREEN_LAYERS; ++i) {
            vk_ui_layer_target_t *lt = &vk_ui.layers[f][i];
            if (lt->descriptor_set) {
                VK_UI_DestroyExternalImageDescriptor(&lt->descriptor_set);
            }
            if (lt->fb) {
                vkDestroyFramebuffer(dev, lt->fb, NULL);
                lt->fb = VK_NULL_HANDLE;
            }
            if (lt->view) {
                vkDestroyImageView(dev, lt->view, NULL);
                lt->view = VK_NULL_HANDLE;
            }
            if (lt->image) {
                VkImage img = lt->image;
                vkDestroyImage(dev, img, NULL);
                VK_Alloc_FreeImage(vk_ui.ctx, img);
                lt->image = VK_NULL_HANDLE;
                lt->memory = VK_NULL_HANDLE;
            }
            lt->width = 0;
            lt->height = 0;
            lt->active = false;
        }
    }
    if (vk_ui.layer_pipeline) {
        vkDestroyPipeline(dev, vk_ui.layer_pipeline, NULL);
        vk_ui.layer_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.layer_premul_pipeline) {
        vkDestroyPipeline(dev, vk_ui.layer_premul_pipeline, NULL);
        vk_ui.layer_premul_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.layer_add_pipeline) {
        vkDestroyPipeline(dev, vk_ui.layer_add_pipeline, NULL);
        vk_ui.layer_add_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.layer_replace_pipeline) {
        vkDestroyPipeline(dev, vk_ui.layer_replace_pipeline, NULL);
        vk_ui.layer_replace_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.layer_sdf_pipeline) {
        vkDestroyPipeline(dev, vk_ui.layer_sdf_pipeline, NULL);
        vk_ui.layer_sdf_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.layer_render_pass) {
        vkDestroyRenderPass(dev, vk_ui.layer_render_pass, NULL);
        vk_ui.layer_render_pass = VK_NULL_HANDLE;
    }
    vk_ui.layer_sp = 0;
    vk_ui.layer_alloc_count = 0;
    vk_ui.layer_record_count = 0;
    vk_ui.current_layer_id = 0;
    vk_ui.layer_used_mask = 0;
}

static bool VK_UI_CreateSdfPipelineForPass(vk_context_t *ctx,
                                           VkRenderPass render_pass,
                                           VkSampleCountFlagBits samples,
                                           uint32_t color_attachment_count,
                                           VkPipeline *out_pipeline)
{
    if (!ctx || !ctx->device || !render_pass || !vk_ui.sdf_pipeline_layout || !out_pipeline)
        return false;

    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vert_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_ui_sdf_vert_spv_size,
        .pCode = vk_ui_sdf_vert_spv,
    };
    if (!VK_UI_Check(vkCreateShaderModule(ctx->device, &vert_info, NULL, &vert_shader),
                     "vkCreateShaderModule(sdf vert)")) {
        return false;
    }
    VkShaderModuleCreateInfo frag_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_ui_sdf_frag_spv_size,
        .pCode = vk_ui_sdf_frag_spv,
    };
    if (!VK_UI_Check(vkCreateShaderModule(ctx->device, &frag_info, NULL, &frag_shader),
                     "vkCreateShaderModule(sdf frag)")) {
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
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .primitiveRestartEnable = VK_FALSE,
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
        .rasterizationSamples = samples,
    };
    VkPipelineColorBlendAttachmentState blend_att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendAttachmentState blend_atts[2] = {
        blend_att,
        ctx->independent_blend_supported
            ? (VkPipelineColorBlendAttachmentState) {
                .blendEnable = VK_FALSE,
                .colorWriteMask = 0,
            }
            : blend_att,
    };
    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = (color_attachment_count > 1u) ? 2u : 1u,
        .pAttachments = blend_atts,
    };
    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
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
        .layout = vk_ui.sdf_pipeline_layout,
        .renderPass = render_pass,
        .subpass = 0,
    };
    bool ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                                    &pinfo, NULL, out_pipeline),
                          "vkCreateGraphicsPipelines(sdf)");
    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);
    return ok;
}

void VK_UI_DestroySwapchainResources(vk_context_t *ctx)
{
    (void)ctx;

    if (!vk_ui.initialized || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }

    VK_UI_DestroyLayerPool();
    VK_Mesh3D_DestroySwapchainResources(vk_ui.ctx);

    if (vk_ui.sdf_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.sdf_pipeline, NULL);
        vk_ui.sdf_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.scene_sdf_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.scene_sdf_pipeline, NULL);
        vk_ui.scene_sdf_pipeline = VK_NULL_HANDLE;
    }

    if (vk_ui.pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.pipeline, NULL);
        vk_ui.pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.premul_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.premul_pipeline, NULL);
        vk_ui.premul_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.add_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.add_pipeline, NULL);
        vk_ui.add_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.replace_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.replace_pipeline, NULL);
        vk_ui.replace_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.showtris_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.showtris_pipeline, NULL);
        vk_ui.showtris_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.scene_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.scene_pipeline, NULL);
        vk_ui.scene_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.scene_premul_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.scene_premul_pipeline, NULL);
        vk_ui.scene_premul_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.scene_add_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.scene_add_pipeline, NULL);
        vk_ui.scene_add_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.scene_replace_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.scene_replace_pipeline, NULL);
        vk_ui.scene_replace_pipeline = VK_NULL_HANDLE;
    }
    if (vk_ui.scene_showtris_pipeline) {
        vkDestroyPipeline(vk_ui.ctx->device, vk_ui.scene_showtris_pipeline, NULL);
        vk_ui.scene_showtris_pipeline = VK_NULL_HANDLE;
    }

    vk_ui.swapchain_ready = false;
}

bool VK_UI_CreateSwapchainResources(vk_context_t *ctx)
{
    if (!vk_ui.initialized || !ctx || !ctx->presentation_render_pass) {
        return false;
    }

    VK_UI_DestroySwapchainResources(ctx);

    VkShaderModule vert_shader = VK_NULL_HANDLE;
    VkShaderModule frag_shader = VK_NULL_HANDLE;

    VkShaderModuleCreateInfo vert_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_ui2d_vert_spv_size,
        .pCode = vk_ui2d_vert_spv,
    };

    if (!VK_UI_Check(vkCreateShaderModule(ctx->device, &vert_info, NULL, &vert_shader),
                     "vkCreateShaderModule(vert)")) {
        return false;
    }

    VkShaderModuleCreateInfo frag_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = vk_ui2d_frag_spv_size,
        .pCode = vk_ui2d_frag_spv,
    };

    if (!VK_UI_Check(vkCreateShaderModule(ctx->device, &frag_info, NULL, &frag_shader),
                     "vkCreateShaderModule(frag)")) {
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        return false;
    }

    VkPipelineShaderStageCreateInfo shader_stages[2] = {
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

    VkVertexInputBindingDescription binding_desc = {
        .binding = 0,
        .stride = sizeof(vk_ui_vertex_t),
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };

    VkVertexInputAttributeDescription attribs[3] = {
        {
            .location = 0,
            .binding = 0,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_ui_vertex_t, pos),
        },
        {
            .location = 1,
            .binding = 0,
            .format = VK_FORMAT_R32G32_SFLOAT,
            .offset = offsetof(vk_ui_vertex_t, uv),
        },
        {
            .location = 2,
            .binding = 0,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .offset = offsetof(vk_ui_vertex_t, color),
        },
    };

    VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding_desc,
        .vertexAttributeDescriptionCount = q_countof(attribs),
        .pVertexAttributeDescriptions = attribs,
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
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .depthBiasEnable = VK_FALSE,
        .lineWidth = 1.0f,
    };

    VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        .sampleShadingEnable = VK_FALSE,
    };

    VkPipelineColorBlendAttachmentState blend_attachment = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                          VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT,
    };

    VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .logicOpEnable = VK_FALSE,
        .attachmentCount = 1,
        .pAttachments = &blend_attachment,
    };

    VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
        .depthBoundsTestEnable = VK_FALSE,
        .stencilTestEnable = VK_FALSE,
    };

    VkDynamicState dynamic_states[2] = {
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
        .layout = vk_ui.pipeline_layout,
        .renderPass = ctx->presentation_render_pass,
        .subpass = 0,
    };

    bool ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                                    &pipeline_info, NULL, &vk_ui.pipeline),
                          "vkCreateGraphicsPipelines");
    if (ok) {
        blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                                   &pipeline_info, NULL, &vk_ui.premul_pipeline),
                         "vkCreateGraphicsPipelines(premul)");
    }
    if (ok) {
        blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                                   &pipeline_info, NULL, &vk_ui.add_pipeline),
                         "vkCreateGraphicsPipelines(add)");
    }
    if (ok) {
        blend_attachment.blendEnable = VK_FALSE;
        ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1,
                                                   &pipeline_info, NULL, &vk_ui.replace_pipeline),
                         "vkCreateGraphicsPipelines(replace)");
        blend_attachment.blendEnable = VK_TRUE;
    }
    if (ok) {
        blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                    1, &pipeline_info, NULL,
                                                    &vk_ui.showtris_pipeline),
                         "vkCreateGraphicsPipelines(show-tris)");
    }

    // Always build dedicated scene_render_pass UI pipelines matching its exact
    // rasterization sample count and color attachment count (1 or 2 for bloom MRT)
    // so UI recorded inside ctx->scene_render_pass never violates render-pass
    // compatibility even when scene_samples == 1 or scene_bloom_mrt_active is true.
    if (ok && ctx->scene_render_pass) {
        VkPipelineColorBlendAttachmentState scene_blend_attachments[2] = {
            blend_attachment,
            {
                .blendEnable = VK_FALSE,
                .colorWriteMask = 0,
            },
        };
        VkPipelineColorBlendStateCreateInfo scene_blend = blend;
        scene_blend.attachmentCount = ctx->scene_bloom_mrt_active ? 2u : 1u;
        scene_blend.pAttachments = scene_blend_attachments;

#define VK_UI_SYNC_SCENE_MRT_BLEND1() \
        do { \
            if (!ctx->independent_blend_supported) { \
                scene_blend_attachments[1] = scene_blend_attachments[0]; \
            } \
        } while (0)

        multisample.rasterizationSamples = ctx->scene_samples;
        pipeline_info.renderPass = ctx->scene_render_pass;
        pipeline_info.pColorBlendState = &scene_blend;
        input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        VK_UI_SYNC_SCENE_MRT_BLEND1();
        ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                    1, &pipeline_info, NULL,
                                                    &vk_ui.scene_pipeline),
                         "vkCreateGraphicsPipelines(scene)");
        if (ok) {
            scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            VK_UI_SYNC_SCENE_MRT_BLEND1();
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                       1, &pipeline_info, NULL,
                                                       &vk_ui.scene_premul_pipeline),
                             "vkCreateGraphicsPipelines(scene premul)");
        }
        if (ok) {
            scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            VK_UI_SYNC_SCENE_MRT_BLEND1();
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                       1, &pipeline_info, NULL,
                                                       &vk_ui.scene_add_pipeline),
                             "vkCreateGraphicsPipelines(scene add)");
        }
        if (ok) {
            scene_blend_attachments[0].blendEnable = VK_FALSE;
            VK_UI_SYNC_SCENE_MRT_BLEND1();
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                       1, &pipeline_info, NULL,
                                                       &vk_ui.scene_replace_pipeline),
                             "vkCreateGraphicsPipelines(scene replace)");
            scene_blend_attachments[0].blendEnable = VK_TRUE;
        }
        if (ok) {
            scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            VK_UI_SYNC_SCENE_MRT_BLEND1();
            input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                        1, &pipeline_info, NULL,
                                                        &vk_ui.scene_showtris_pipeline),
                             "vkCreateGraphicsPipelines(scene show-tris)");
        }
#undef VK_UI_SYNC_SCENE_MRT_BLEND1

        if (ok && ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT &&
            ctx->scene_single_sample_render_pass != VK_NULL_HANDLE) {
            VkPipeline ss_pipe = VK_NULL_HANDLE;
            scene_blend.attachmentCount = 1u;
            multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            pipeline_info.renderPass = ctx->scene_single_sample_render_pass;
            input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                        1, &pipeline_info, NULL, &ss_pipe),
                             "vkCreateGraphicsPipelines(scene 1x)");
            if (ok && !VK_RegisterScenePipelineVariant(ctx, vk_ui.scene_pipeline, ss_pipe)) {
                vkDestroyPipeline(ctx->device, ss_pipe, NULL);
                ok = false;
            }
            if (ok) {
                ss_pipe = VK_NULL_HANDLE;
                scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                           1, &pipeline_info, NULL, &ss_pipe),
                                 "vkCreateGraphicsPipelines(scene premul 1x)");
                if (ok && !VK_RegisterScenePipelineVariant(ctx, vk_ui.scene_premul_pipeline, ss_pipe)) {
                    vkDestroyPipeline(ctx->device, ss_pipe, NULL);
                    ok = false;
                }
            }
            if (ok) {
                ss_pipe = VK_NULL_HANDLE;
                scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
                ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                           1, &pipeline_info, NULL, &ss_pipe),
                                 "vkCreateGraphicsPipelines(scene add 1x)");
                if (ok && !VK_RegisterScenePipelineVariant(ctx, vk_ui.scene_add_pipeline, ss_pipe)) {
                    vkDestroyPipeline(ctx->device, ss_pipe, NULL);
                    ok = false;
                }
            }
            if (ok) {
                ss_pipe = VK_NULL_HANDLE;
                scene_blend_attachments[0].blendEnable = VK_FALSE;
                ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                           1, &pipeline_info, NULL, &ss_pipe),
                                 "vkCreateGraphicsPipelines(scene replace 1x)");
                scene_blend_attachments[0].blendEnable = VK_TRUE;
                if (ok && !VK_RegisterScenePipelineVariant(ctx, vk_ui.scene_replace_pipeline, ss_pipe)) {
                    vkDestroyPipeline(ctx->device, ss_pipe, NULL);
                    ok = false;
                }
            }
            if (ok) {
                ss_pipe = VK_NULL_HANDLE;
                scene_blend_attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                scene_blend_attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
                ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache,
                                                            1, &pipeline_info, NULL, &ss_pipe),
                                 "vkCreateGraphicsPipelines(scene show-tris 1x)");
                if (ok && !VK_RegisterScenePipelineVariant(ctx, vk_ui.scene_showtris_pipeline, ss_pipe)) {
                    vkDestroyPipeline(ctx->device, ss_pipe, NULL);
                    ok = false;
                }
            }
        }
    }

    vkDestroyShaderModule(ctx->device, vert_shader, NULL);
    vkDestroyShaderModule(ctx->device, frag_shader, NULL);

    if (ok) {
        ok = VK_UI_CreateSdfPipelineForPass(ctx, ctx->presentation_render_pass,
                                            VK_SAMPLE_COUNT_1_BIT, 1u,
                                            &vk_ui.sdf_pipeline);
    }
    if (ok && ctx->scene_render_pass) {
        ok = VK_UI_CreateSdfPipelineForPass(ctx, ctx->scene_render_pass,
                                            ctx->scene_samples,
                                            ctx->scene_bloom_mrt_active ? 2u : 1u,
                                            &vk_ui.scene_sdf_pipeline);
        if (ok && ctx->scene_samples != VK_SAMPLE_COUNT_1_BIT &&
            ctx->scene_single_sample_render_pass != VK_NULL_HANDLE) {
            VkPipeline ss_sdf = VK_NULL_HANDLE;
            ok = VK_UI_CreateSdfPipelineForPass(ctx, ctx->scene_single_sample_render_pass,
                                                VK_SAMPLE_COUNT_1_BIT, 1u,
                                                &ss_sdf);
            if (ok && !VK_RegisterScenePipelineVariant(ctx, vk_ui.scene_sdf_pipeline, ss_sdf)) {
                vkDestroyPipeline(ctx->device, ss_sdf, NULL);
                ok = false;
            }
        }
    }

    if (!ok) {
        VK_UI_DestroySwapchainResources(ctx);
        return false;
    }

    if (!VK_Mesh3D_CreateSwapchainResources(ctx)) {
        VK_UI_DestroySwapchainResources(ctx);
        return false;
    }

    vk_ui.swapchain_ready = true;
    return true;
}

void VK_UI_Shutdown(vk_context_t *ctx)
{
    if (!vk_ui.initialized) {
        return;
    }

    VK_UI_DrainMipStreaming();

    VK_UI_UnregisterAnisotropyCvars();
    VK_UI_UnregisterTextureFilterCvars();
    VK_UI_UnregisterTextureSaturationCvars();
    VK_UI_UnregisterGammaCvars();
    if (vk_bilerp_chars) {
        vk_bilerp_chars->changed = NULL;
    }
    if (vk_bilerp_pics) {
        vk_bilerp_pics->changed = NULL;
    }
    if (vk_bilerp_skies) {
        vk_bilerp_skies->changed = NULL;
    }

    if (!ctx) {
        ctx = vk_ui.ctx;
    }

    if (ctx && ctx->device) {
        VK_UI_FlushUploadBatch();
        vkDeviceWaitIdle(ctx->device);
    }

    VK_UI_DestroySwapchainResources(ctx);
    VK_Mesh3D_Shutdown(ctx);

    if (vk_ui.geoms) {
        for (uint32_t i = 1; i < vk_ui.geom_capacity; ++i) {
            if (vk_ui.geoms[i].in_use) {
                free(vk_ui.geoms[i].verts);
                free(vk_ui.geoms[i].indices);
            }
        }
        free(vk_ui.geoms);
        vk_ui.geoms = NULL;
        vk_ui.geom_capacity = 0;
        vk_ui.geom_free_head = 0;
    }

    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        if (!vk_ui.images[i].in_use) {
            continue;
        }
        VK_UI_DestroyImageResources(&vk_ui.images[i]);
    }

    if (ctx && ctx->device) {
        if (vk_ui.pipeline_layout) {
            vkDestroyPipelineLayout(ctx->device, vk_ui.pipeline_layout, NULL);
            vk_ui.pipeline_layout = VK_NULL_HANDLE;
        }
        if (vk_ui.sdf_pipeline_layout) {
            vkDestroyPipelineLayout(ctx->device, vk_ui.sdf_pipeline_layout, NULL);
            vk_ui.sdf_pipeline_layout = VK_NULL_HANDLE;
        }

        if (vk_ui.descriptor_pool) {
            vkDestroyDescriptorPool(ctx->device, vk_ui.descriptor_pool, NULL);
            vk_ui.descriptor_pool = VK_NULL_HANDLE;
        }

        if (vk_ui.descriptor_set_layout) {
            vkDestroyDescriptorSetLayout(ctx->device, vk_ui.descriptor_set_layout, NULL);
            vk_ui.descriptor_set_layout = VK_NULL_HANDLE;
        }

        VK_UI_DestroySamplers(ctx->device, &vk_ui.sampler_repeat,
                              &vk_ui.sampler_clamp,
                              &vk_ui.sampler_nearest_repeat,
                              &vk_ui.sampler_nearest_clamp,
                              &vk_ui.sampler_material_repeat);

        for (uint32_t i = 0; i < VK_MAX_FRAMES_IN_FLIGHT; ++i) {
            vk_ui_frame_buffers_t *frame = &vk_ui.frame_buffers[i];
            VK_UI_DestroyBuffer(&frame->vertex_staging_buffer,
                                &frame->vertex_staging_memory,
                                &frame->vertex_staging_mapped);
            VK_UI_DestroyBuffer(&frame->vertex_buffer, &frame->vertex_memory,
                                NULL);
            frame->vertex_buffer_bytes = 0;
            frame->vertex_upload_bytes = 0;
            VK_UI_DestroyBuffer(&frame->index_staging_buffer,
                                &frame->index_staging_memory,
                                &frame->index_staging_mapped);
            VK_UI_DestroyBuffer(&frame->index_buffer, &frame->index_memory,
                                NULL);
            frame->index_buffer_bytes = 0;
            frame->index_upload_bytes = 0;
            VK_UI_DestroyBuffer(&frame->showtris_vertex_staging_buffer,
                                &frame->showtris_vertex_staging_memory,
                                &frame->showtris_vertex_staging_mapped);
            VK_UI_DestroyBuffer(&frame->showtris_vertex_buffer,
                                &frame->showtris_vertex_memory, NULL);
            frame->showtris_vertex_buffer_bytes = 0;
            frame->showtris_vertex_upload_bytes = 0;
            VK_UI_DestroyBuffer(&frame->image_staging_buffer,
                                &frame->image_staging_memory,
                                &frame->image_staging_mapped);
            frame->image_staging_capacity = 0;
            frame->image_staging_used = 0;
            free(frame->pending_image_uploads);
            frame->pending_image_uploads = NULL;
            frame->pending_image_upload_count = 0;
            frame->pending_image_upload_capacity = 0;
        }
        VK_UI_DestroyBuffer(&vk_ui.upload_batch_staging_buffer,
                            &vk_ui.upload_batch_staging_memory,
                            &vk_ui.upload_batch_staging_mapped);
        vk_ui.upload_batch_staging_capacity = 0;
        vk_ui.upload_batch_staging_used = 0;
    }

    free(vk_ui.name_table);
    free(vk_ui.images);
    free(vk_ui.vertices);
    free(vk_ui.showtris_vertices);
    free(vk_ui.indices);
    free(vk_ui.draws);
    free(vk_ui.sdf_cmds);
    memset(vk_glow_miss_cache, 0, sizeof(vk_glow_miss_cache));
    vk_glow_miss_fs_gen = 0;
    memset(vk_img_miss_cache, 0, sizeof(vk_img_miss_cache));
    vk_img_miss_fs_gen = 0;
    vk_tex_evictions_total = 0;
    R_MipStream_Reset();
    R_AssetResidency_SetCategory(R_ASSET_CAT_TEXTURES, 0, 0, 0, 0, 0);

    memset(&vk_ui, 0, sizeof(vk_ui));
}

void VK_UI_BeginFrame(void)
{
    if (!vk_ui.initialized) {
        return;
    }

    if (vk_ui.upload_batch_active || vk_ui.upload_batch_count) {
        VK_UI_FlushUploadBatch();
    }

    VK_UI_RefreshVirtualMetrics();
    VK_UI_EnsureDefaultImages();

    vk_ui.draw_count = 0;
    vk_ui.sdf_cmd_count = 0;
    vk_ui.vertex_count = 0;
    vk_ui.index_count = 0;
    vk_ui.showtris_vertex_count = 0;
    vk_ui.clip_enabled = false;
    vk_ui.scale = 1.0f;
    vk_ui.layer_sp = 0;
    vk_ui.layer_alloc_count = 0;
    vk_ui.layer_record_count = 0;
    vk_ui.current_layer_id = 0;
    vk_ui.layer_used_mask = 0;
    const uint32_t cur_slot = (vk_ui.ctx && vk_ui.ctx->frame_count)
        ? (vk_ui.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;
    for (uint32_t i = 0; i < R_UI_MAX_OFFSCREEN_LAYERS; ++i)
        vk_ui.layers[cur_slot][i].active = false;
    vk_ui.frame_upload_open = true;
    VK_Mesh3D_BeginFrame();
}

void VK_UI_EndFrame(void)
{
    vk_ui.frame_upload_open = false;
}

void VK_UI_EnqueueMesh3DCmd(uint32_t cmd_index)
{
    if (!vk_ui.initialized) {
        return;
    }

    uint32_t needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "draw") ||
        !VK_UI_EnsureDrawCapacity(vk_ui.vertex_count, vk_ui.index_count, needed_draws)) {
        return;
    }

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    memset(draw, 0, sizeof(*draw));
    draw->mesh3d_cmd_plus1 = cmd_index + 1u;
}

static void VK_UI_RecordOffscreenLayers(VkCommandBuffer cmd);

void VK_UI_RecordUploads(VkCommandBuffer cmd)
{
    vk_ui_frame_buffers_t *frame = VK_UI_CurrentFrameBuffers();
    if (!frame) {
        return;
    }
    VK_UI_RecordPendingImageUploads(cmd, frame);
    VK_Mesh3D_RecordUploads(cmd);
    frame->vertex_upload_bytes = 0;
    frame->index_upload_bytes = 0;
    frame->showtris_vertex_upload_bytes = 0;

    if (!cmd || !vk_ui.initialized || !vk_ui.draw_count ||
        !vk_ui.vertex_count || !vk_ui.index_count ||
        !VK_UI_EnsureGpuBuffers(frame)) {
        if (cmd && vk_ui.initialized && vk_ui.layer_used_mask)
            VK_UI_RecordOffscreenLayers(cmd);
        return;
    }

    bool showtris_ready = VK_UI_BuildShowTris();
    if (!showtris_ready) {
        vk_ui.showtris_vertex_count = 0;
    } else if (vk_ui.showtris_vertex_count) {
        showtris_ready = VK_UI_EnsureShowTrisGpuBuffer(frame);
        if (!showtris_ready) {
            vk_ui.showtris_vertex_count = 0;
        }
    }

    size_t vertex_bytes;
    size_t index_bytes;
    size_t showtris_vertex_bytes = 0;
    if (!VK_UI_ArrayBytes(sizeof(*vk_ui.vertices), vk_ui.vertex_count,
                          &vertex_bytes, "vertex frame upload") ||
        !VK_UI_ArrayBytes(sizeof(*vk_ui.indices), vk_ui.index_count,
                          &index_bytes, "index frame upload") ||
        (showtris_ready && vk_ui.showtris_vertex_count &&
         !VK_UI_ArrayBytes(sizeof(*vk_ui.showtris_vertices),
                           vk_ui.showtris_vertex_count,
                           &showtris_vertex_bytes,
                           "show-tris vertex frame upload")) ||
        !frame->vertex_staging_mapped || !frame->index_staging_mapped) {
        return;
    }
    if (showtris_vertex_bytes &&
        (!frame->showtris_vertex_staging_mapped ||
         !frame->showtris_vertex_buffer)) {
        return;
    }

    memcpy(frame->vertex_staging_mapped, vk_ui.vertices, vertex_bytes);
    memcpy(frame->index_staging_mapped, vk_ui.indices, index_bytes);
    if (showtris_vertex_bytes) {
        memcpy(frame->showtris_vertex_staging_mapped, vk_ui.showtris_vertices,
               showtris_vertex_bytes);
    }
    frame->vertex_upload_bytes = vertex_bytes;
    frame->index_upload_bytes = index_bytes;
    frame->showtris_vertex_upload_bytes = showtris_vertex_bytes;
    VK_Debug_RecordUpload(VK_DEBUG_DOMAIN_UI,
                          vertex_bytes + index_bytes + showtris_vertex_bytes);

    const VkBufferCopy vertex_copy = { .size = vertex_bytes };
    const VkBufferCopy index_copy = { .size = index_bytes };
    vkCmdCopyBuffer(cmd, frame->vertex_staging_buffer, frame->vertex_buffer,
                    1, &vertex_copy);
    vkCmdCopyBuffer(cmd, frame->index_staging_buffer, frame->index_buffer,
                    1, &index_copy);
    if (showtris_vertex_bytes) {
        const VkBufferCopy showtris_copy = { .size = showtris_vertex_bytes };
        vkCmdCopyBuffer(cmd, frame->showtris_vertex_staging_buffer,
                        frame->showtris_vertex_buffer, 1, &showtris_copy);
    }

    VkBufferMemoryBarrier barriers[3] = {
        {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = frame->vertex_buffer,
            .size = vertex_bytes,
        },
        {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_INDEX_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = frame->index_buffer,
            .size = index_bytes,
        },
    };
    uint32_t barrier_count = 2;
    if (showtris_vertex_bytes) {
        barriers[barrier_count++] = (VkBufferMemoryBarrier) {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = frame->showtris_vertex_buffer,
            .size = showtris_vertex_bytes,
        };
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, NULL,
                         barrier_count, barriers, 0, NULL);
    if (vk_ui.layer_used_mask)
        VK_UI_RecordOffscreenLayers(cmd);
}

static void VK_UI_RecordWithPipelines(VkCommandBuffer cmd,
                                      const VkExtent2D *extent,
                                      bool in_scene_pass,
                                      uint8_t filter_layer_id,
                                      uint32_t first_draw,
                                      uint32_t end_draw,
                                      VkPipeline pipeline,
                                      VkPipeline premul_pipeline,
                                      VkPipeline add_pipeline,
                                      VkPipeline replace_pipeline,
                                      VkPipeline sdf_pipeline,
                                      VkPipeline showtris_pipeline)
{
    vk_ui_frame_buffers_t *frame = VK_UI_CurrentFrameBuffers();
    if (!vk_ui.initialized || !vk_ui.swapchain_ready || !pipeline ||
        !extent || !vk_ui.draw_count || !frame) {
        return;
    }

    const uint32_t clamped_end = min(end_draw, vk_ui.draw_count);
    if (first_draw >= clamped_end) {
        return;
    }

    VK_Mesh3D_InvalidateBindState();

    const bool has_2d_buffers = vk_ui.vertex_count > 0 && vk_ui.index_count > 0 &&
        frame->vertex_buffer && frame->index_buffer &&
        frame->vertex_upload_bytes && frame->index_upload_bytes;

    const bool apply_crop = (filter_layer_id == 0) && R_CropActive();
    const uint32_t cx = apply_crop
        ? (uint32_t)max(0, min(r_config.crop_x, (int)extent->width)) : 0u;
    const uint32_t cy = apply_crop
        ? (uint32_t)max(0, min(r_config.crop_y, (int)extent->height)) : 0u;
    const uint32_t cw = (apply_crop && r_config.width > 0)
        ? min((uint32_t)r_config.width, extent->width - cx) : extent->width;
    const uint32_t ch = (apply_crop && r_config.height > 0)
        ? min((uint32_t)r_config.height, extent->height - cy) : extent->height;
    VkViewport viewport = {
        .x = (float)cx,
        .y = (float)(cy + ch),
        .width = (float)cw,
        .height = -(float)ch,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };

    bool viewport_bound = false;
    bool buffers_bound = false;
    bool scissor_valid = false;
    VkRect2D last_scissor = { { 0, 0 }, { 0, 0 } };
    VkPipeline bound_pipeline = VK_NULL_HANDLE;
    VkDescriptorSet last_set = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;

    for (uint32_t i = first_draw; i < clamped_end; ++i) {
        const vk_ui_draw_t *draw = &vk_ui.draws[i];
        if (draw->layer_id != filter_layer_id) {
            continue;
        }
        if (draw->mesh3d_cmd_plus1) {
            VK_Mesh3D_RecordCmd(cmd, extent, in_scene_pass, draw->mesh3d_cmd_plus1 - 1u);
            viewport_bound = false;
            buffers_bound = false;
            scissor_valid = false;
            bound_pipeline = VK_NULL_HANDLE;
            last_set = VK_NULL_HANDLE;
            continue;
        }

        if (draw->sdf_cmd_plus1) {
            uint32_t sidx = draw->sdf_cmd_plus1 - 1u;
            if (!sdf_pipeline || !vk_ui.sdf_pipeline_layout ||
                sidx >= vk_ui.sdf_cmd_count ||
                draw->scissor.extent.width == 0 || draw->scissor.extent.height == 0) {
                continue;
            }
            if (!viewport_bound) {
                VK_Mesh3D_InvalidateBindState();
                vkCmdSetViewport(cmd, 0, 1, &viewport);
                viewport_bound = true;
            }
            if (sdf_pipeline != bound_pipeline) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sdf_pipeline);
                bound_pipeline = sdf_pipeline;
                last_set = VK_NULL_HANDLE;
            }
            if (!scissor_valid ||
                draw->scissor.offset.x != last_scissor.offset.x ||
                draw->scissor.offset.y != last_scissor.offset.y ||
                draw->scissor.extent.width != last_scissor.extent.width ||
                draw->scissor.extent.height != last_scissor.extent.height) {
                vkCmdSetScissor(cmd, 0, 1, &draw->scissor);
                last_scissor = draw->scissor;
                scissor_valid = true;
            }
            const vk_ui_sdf_cmd_t *sc = &vk_ui.sdf_cmds[sidx];
            vkCmdPushConstants(cmd, vk_ui.sdf_pipeline_layout,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(sc->pc), &sc->pc);
            vkCmdDraw(cmd, 4, 1, 0, 0);
            VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_UI, 4, 0);
            continue;
        }

        if (!has_2d_buffers || !draw->index_count || !draw->descriptor_set ||
            draw->scissor.extent.width == 0 || draw->scissor.extent.height == 0) {
            continue;
        }

        if (draw->first_index >= vk_ui.index_count ||
            draw->index_count > (vk_ui.index_count - draw->first_index)) {
            Com_WPrintf("Vulkan UI: skipping invalid draw range first=%u count=%u total=%u\n",
                        draw->first_index, draw->index_count, vk_ui.index_count);
            continue;
        }

        VkPipeline wanted = pipeline;
        if (draw->blend_mode == R_UI_BLEND_PREMUL && premul_pipeline) {
            wanted = premul_pipeline;
        } else if (draw->blend_mode == R_UI_BLEND_ADD && add_pipeline) {
            wanted = add_pipeline;
        } else if (draw->blend_mode == R_UI_BLEND_REPLACE && replace_pipeline) {
            wanted = replace_pipeline;
        }
        if (!viewport_bound) {
            VK_Mesh3D_InvalidateBindState();
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            viewport_bound = true;
        }
        if (!buffers_bound) {
            vkCmdBindVertexBuffers(cmd, 0, 1, &frame->vertex_buffer, &offset);
            vkCmdBindIndexBuffer(cmd, frame->index_buffer, 0, VK_INDEX_TYPE_UINT32);
            buffers_bound = true;
        }
        if (wanted != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wanted);
            bound_pipeline = wanted;
        }

        if (!scissor_valid ||
            draw->scissor.offset.x != last_scissor.offset.x ||
            draw->scissor.offset.y != last_scissor.offset.y ||
            draw->scissor.extent.width != last_scissor.extent.width ||
            draw->scissor.extent.height != last_scissor.extent.height) {
            vkCmdSetScissor(cmd, 0, 1, &draw->scissor);
            last_scissor = draw->scissor;
            scissor_valid = true;
        }
        if (draw->descriptor_set != last_set) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    vk_ui.pipeline_layout,
                                    0, 1, &draw->descriptor_set,
                                    0, NULL);
            last_set = draw->descriptor_set;
        }
        vkCmdDrawIndexed(cmd, draw->index_count, 1, draw->first_index, 0, 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_UI, 0, draw->index_count);
    }

    if (filter_layer_id != 0 ||
        !VK_Debug_ShowTris(VK_DEBUG_SHOWTRIS_PIC) ||
        !showtris_pipeline || !vk_ui.showtris_vertex_count ||
        !frame->showtris_vertex_buffer ||
        !frame->showtris_vertex_upload_bytes) {
        return;
    }

    const VkDescriptorSet white_set =
        VK_UI_GetDescriptorSetForImage(vk_ui.white_image);
    if (!white_set) {
        return;
    }
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      showtris_pipeline);
    vkCmdBindVertexBuffers(cmd, 0, 1, &frame->showtris_vertex_buffer,
                           &offset);
    for (uint32_t i = first_draw; i < clamped_end; ++i) {
        const vk_ui_draw_t *draw = &vk_ui.draws[i];
        if (!draw->showtris_vertex_count ||
            draw->showtris_first_vertex >= vk_ui.showtris_vertex_count ||
            draw->showtris_vertex_count >
                vk_ui.showtris_vertex_count - draw->showtris_first_vertex ||
            draw->scissor.extent.width == 0 || draw->scissor.extent.height == 0) {
            continue;
        }
        vkCmdSetScissor(cmd, 0, 1, &draw->scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                vk_ui.pipeline_layout, 0, 1, &white_set,
                                0, NULL);
        vkCmdDraw(cmd, draw->showtris_vertex_count, 1,
                  draw->showtris_first_vertex, 0);
        VK_Debug_RecordDraw(VK_DEBUG_DOMAIN_UI,
                            draw->showtris_vertex_count, 0);
    }
}

uint32_t VK_UI_GetDrawCount(void)
{
    return vk_ui.draw_count;
}

void VK_UI_RecordRange(VkCommandBuffer cmd, const VkExtent2D *extent,
                       uint32_t first_draw, uint32_t end_draw)
{
    VK_UI_RecordWithPipelines(cmd, extent,
                              false, 0, first_draw, end_draw,
                              vk_ui.pipeline,
                              vk_ui.premul_pipeline,
                              vk_ui.add_pipeline,
                              vk_ui.replace_pipeline,
                              vk_ui.sdf_pipeline,
                              vk_ui.showtris_pipeline);
}

void VK_UI_Record(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_UI_RecordRange(cmd, extent, 0u, vk_ui.draw_count);
}

void VK_UI_RecordSceneRange(VkCommandBuffer cmd, const VkExtent2D *extent,
                            uint32_t first_draw, uint32_t end_draw)
{
    const bool use_scene_pipelines = vk_ui.ctx && vk_ui.scene_pipeline != VK_NULL_HANDLE;
    VkPipeline pipe = use_scene_pipelines
        ? VK_SelectScenePipeline(vk_ui.ctx, vk_ui.scene_pipeline)
        : vk_ui.pipeline;
    VkPipeline premul = use_scene_pipelines
        ? VK_SelectScenePipeline(vk_ui.ctx, vk_ui.scene_premul_pipeline)
        : vk_ui.premul_pipeline;
    VkPipeline add = use_scene_pipelines
        ? VK_SelectScenePipeline(vk_ui.ctx, vk_ui.scene_add_pipeline)
        : vk_ui.add_pipeline;
    VkPipeline replace = use_scene_pipelines
        ? VK_SelectScenePipeline(vk_ui.ctx, vk_ui.scene_replace_pipeline)
        : vk_ui.replace_pipeline;
    VkPipeline sdf = (use_scene_pipelines && vk_ui.scene_sdf_pipeline != VK_NULL_HANDLE)
        ? VK_SelectScenePipeline(vk_ui.ctx, vk_ui.scene_sdf_pipeline)
        : vk_ui.sdf_pipeline;
    VkPipeline showtris = use_scene_pipelines
        ? VK_SelectScenePipeline(vk_ui.ctx, vk_ui.scene_showtris_pipeline)
        : vk_ui.showtris_pipeline;
    VK_UI_RecordWithPipelines(cmd, extent,
                              true, 0, first_draw, end_draw,
                              pipe, premul, add, replace, sdf, showtris);
}

void VK_UI_RecordScene(VkCommandBuffer cmd, const VkExtent2D *extent)
{
    VK_UI_RecordSceneRange(cmd, extent, 0u, vk_ui.draw_count);
}

float VK_UI_ClampScale(cvar_t *var)
{
    if (!var) {
        return 1.0f;
    }

    int dpi_scale = (vid && vid->get_dpi_scale) ? vid->get_dpi_scale() : 1;
    float requested = 0.0f;

    if (var->value) {
        requested = Cvar_ClampValue(var, 1.0f, 10.0f);
    }

    return Aspect_ClampScale(r_config.width, r_config.height, dpi_scale, requested);
}

void VK_UI_SetScale(float scale)
{
    if (scale <= 0.0f) {
        scale = 1.0f;
    }

    vk_ui.scale = scale;
}

void VK_UI_SetClipRect(const clipRect_t *clip)
{
    if (!clip) {
clear:
        vk_ui.clip_enabled = false;
        memset(&vk_ui.clip_pixels, 0, sizeof(vk_ui.clip_pixels));
        return;
    }

    float scale = 1.0f / (vk_ui.scale > 0.0f ? vk_ui.scale : 1.0f);
    clipRect_t pixel_clip;
    pixel_clip.left = (int)(clip->left * scale);
    pixel_clip.top = (int)(clip->top * scale);
    pixel_clip.right = (int)(clip->right * scale);
    pixel_clip.bottom = (int)(clip->bottom * scale);

    if (pixel_clip.left < 0)
        pixel_clip.left = 0;
    if (pixel_clip.top < 0)
        pixel_clip.top = 0;
    if (pixel_clip.right > r_config.width)
        pixel_clip.right = r_config.width;
    if (pixel_clip.bottom > r_config.height)
        pixel_clip.bottom = r_config.height;
    if (pixel_clip.right < pixel_clip.left || pixel_clip.bottom < pixel_clip.top)
        goto clear;

    vk_ui.clip_pixels = pixel_clip;
    vk_ui.clip_enabled = true;
}

void VK_UI_UpdateAssetResidency(uint32_t evictions)
{
    vk_tex_evictions_total += evictions;
    uint64_t vram = 0;
    uint32_t cnt = 0;
    for (uint32_t i = 1; i < vk_ui.image_capacity; i++) {
        const vk_ui_image_t *img = &vk_ui.images[i];
        if (!img->in_use) {
            continue;
        }
        cnt++;
        vram += img->gpu_bytes
            ? (uint64_t)img->gpu_bytes
            : (uint64_t)max(img->width, 1) * (uint64_t)max(img->height, 1) * 4ULL;
        vram += (uint64_t)img->pbr_vram_bytes;
    }
    r_mip_stream_stats_t ms;
    R_MipStream_GetStats(&ms);
    R_AssetResidency_SetCategory(R_ASSET_CAT_TEXTURES, 0, vram, cnt,
                                 vk_tex_evictions_total + ms.demotion_count,
                                 R_MipStream_GetBudgetBytes());
}

#define VK_MIP_ASYNC_SLOTS 2

typedef struct {
    bool              in_flight;
    qhandle_t         handle;
    char              name[MAX_QPATH];
    imagetype_t       type;
    imageflags_t      flags;
    bool              use_ov;
    bool              alpha_key_zero;
    byte             *rgba;
    int               w;
    int               h;
    bool              ok;
    job_list_handle_t job;
} vk_mip_async_slot_t;

static vk_mip_async_slot_t vk_mip_async[VK_MIP_ASYNC_SLOTS];
static uint64_t vk_ui_mip_frame = 0;

static bool VK_UI_ExtensionSafeForAsyncMipWorker(const char *ext)
{
    if (!ext || !*ext) {
        return true;
    }
    if (!Q_stricmp(ext, ".swl") || !Q_stricmp(ext, ".lmp") ||
        !Q_stricmp(ext, ".m8") || !Q_stricmp(ext, ".m32") ||
        !Q_stricmp(ext, ".bmp") || !Q_stricmp(ext, ".atd")) {
        return false;
    }
    return true;
}

static bool VK_UI_MipStreamUploadProcessed(vk_ui_image_t *image, int width, int height,
                                           const byte *rgba, bool downsample_tail, int ceil_dim)
{
    if (!image || !rgba || width <= 0 || height <= 0) {
        return false;
    }
    byte *saturation_rgba = NULL;
    if (!VK_UI_ApplyTextureSaturation(image, width, height, rgba, &saturation_rgba)) {
        return false;
    }
    const byte *upload_rgba = saturation_rgba ? saturation_rgba : rgba;
    byte *gamma_rgba = NULL;
    if (!VK_UI_ApplyTextureGamma(image, width, height, upload_rgba, &gamma_rgba)) {
        free(saturation_rgba);
        return false;
    }
    if (gamma_rgba) {
        upload_rgba = gamma_rgba;
    }
    byte *picmip_rgba = NULL;
    if (!VK_UI_ApplyPicmip(image, &width, &height, upload_rgba, &picmip_rgba)) {
        free(gamma_rgba);
        free(saturation_rgba);
        return false;
    }
    if (picmip_rgba) {
        upload_rgba = picmip_rgba;
    }
    byte *tail_rgba = NULL;
    if (downsample_tail && (width > ceil_dim || height > ceil_dim)) {
        int tw = 0, th = 0;
        tail_rgba = VK_UI_MipStreamDownsample(upload_rgba, width, height, ceil_dim, &tw, &th);
        if (!tail_rgba) {
            free(picmip_rgba);
            free(gamma_rgba);
            free(saturation_rgba);
            return false;
        }
        upload_rgba = tail_rgba;
        width = tw;
        height = th;
    }
    bool ok = VK_UI_SetImagePixels(image, width, height, upload_rgba);
    free(tail_rgba);
    free(picmip_rgba);
    free(gamma_rgba);
    free(saturation_rgba);
    return ok;
}

static void VK_UI_MipStreamWorkerDecode(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    vk_mip_async_slot_t *slot = (vk_mip_async_slot_t *)user;
    (void)item_index;
    (void)ctx;
    slot->ok = VK_UI_LoadImageData(slot->name, slot->type, slot->flags,
                                   slot->use_ov, slot->alpha_key_zero,
                                   &slot->w, &slot->h, NULL, NULL,
                                   &slot->rgba, NULL, NULL, true);
}

static void VK_UI_DrainMipStreaming(void)
{
    for (int i = 0; i < VK_MIP_ASYNC_SLOTS; i++) {
        vk_mip_async_slot_t *slot = &vk_mip_async[i];
        if (!slot->in_flight)
            continue;
        Jobs_WaitList(slot->job);
        if (slot->rgba)
            free(slot->rgba);
        R_MipStream_CancelUpgrade(slot->handle);
        memset(slot, 0, sizeof(*slot));
    }
}

static void VK_UI_DrainMipStreamingForHandle(qhandle_t handle)
{
    for (int i = 0; i < VK_MIP_ASYNC_SLOTS; i++) {
        vk_mip_async_slot_t *slot = &vk_mip_async[i];
        if (!slot->in_flight || slot->handle != handle)
            continue;
        Jobs_WaitList(slot->job);
        if (slot->rgba)
            free(slot->rgba);
        memset(slot, 0, sizeof(*slot));
    }
}

void VK_UI_TouchImageForStreaming(qhandle_t handle, float distance)
{
    if (!vk_ui.initialized || handle <= 0 || !R_MipStream_IsEnabled()) {
        return;
    }
    R_MipStream_Touch(handle, distance, vk_ui_mip_frame);
}

void VK_UI_TickMipStreaming(uint64_t frame_num)
{
    vk_ui_mip_frame = frame_num;
    if (!vk_ui.initialized || !R_MipStream_IsEnabled()) {
        VK_UI_DrainMipStreaming();
        return;
    }

    bool changed = false;

    /* 1. Retire completed PERF-12 async worker decodes on main thread */
    int active_async = 0;
    for (int i = 0; i < VK_MIP_ASYNC_SLOTS; i++) {
        vk_mip_async_slot_t *slot = &vk_mip_async[i];
        if (!slot->in_flight)
            continue;
        if (!Jobs_IsListComplete(slot->job)) {
            active_async++;
            continue;
        }
        Jobs_WaitList(slot->job);
        vk_ui_image_t *img = VK_UI_ImageForHandle(slot->handle);
        const bool same_tex = img && img->in_use && img->name[0] &&
                              !Q_stricmp(img->name, slot->name);
        bool uploaded = false;
        if (same_tex && slot->ok && slot->rgba && slot->w > 0 && slot->h > 0) {
            uploaded = VK_UI_MipStreamUploadProcessed(img, slot->w, slot->h,
                                                      slot->rgba, false, 0);
            if (uploaded) {
                changed = true;
            }
        }
        if (slot->rgba)
            free(slot->rgba);
        if (same_tex) {
            if (uploaded) {
                R_MipStream_MarkFullResident(slot->handle, frame_num);
            } else {
                R_MipStream_CancelUpgradeWithBackoff(slot->handle, frame_num);
            }
        }
        memset(slot, 0, sizeof(*slot));
    }

    /* 2. Dispatch budget-gated upgrades */
    const uint64_t budget = R_MipStream_GetBudgetBytes();
    const bool use_async = FS_ParallelIoEnabled() && Jobs_IsThreaded();
    for (int step = active_async; step < VK_MIP_ASYNC_SLOTS; step++) {
        qhandle_t h = 0;
        char name[MAX_QPATH];
        if (!R_MipStream_PopNextUpgradeBudgeted(budget, frame_num, &h, name, sizeof(name))) {
            break;
        }
        vk_ui_image_t *img = VK_UI_ImageForHandle(h);
        if (!img || !img->in_use || !img->name[0]) {
            R_MipStream_UnregisterTexture(h);
            continue;
        }
        const char *ext = VK_UI_PathExtension(img->name);
        const bool use_ov = VK_UI_NeedOverrideImage(img->type, VK_UI_ExtensionIsPaletted(ext));
        const bool alpha_key_zero = (img->type == IT_PIC || img->type == IT_FONT ||
                                     img->type == IT_SPRITE || (img->flags & IF_TRANSPARENT));
        if (use_async && VK_UI_ExtensionSafeForAsyncMipWorker(ext)) {
            vk_mip_async_slot_t *free_slot = NULL;
            for (int s = 0; s < VK_MIP_ASYNC_SLOTS; s++) {
                if (!vk_mip_async[s].in_flight) {
                    free_slot = &vk_mip_async[s];
                    break;
                }
            }
            if (free_slot) {
                memset(free_slot, 0, sizeof(*free_slot));
                free_slot->handle = h;
                Q_strlcpy(free_slot->name, img->name, sizeof(free_slot->name));
                free_slot->type = img->type;
                free_slot->flags = img->flags;
                free_slot->use_ov = use_ov;
                free_slot->alpha_key_zero = alpha_key_zero;
                job_item_desc_t item = {
                    .fn = VK_UI_MipStreamWorkerDecode,
                    .user = free_slot,
                };
                job_list_desc_t desc = {
                    .name = "vk_mip_decode",
                    .priority = JOB_PRIORITY_LOW,
                    .items = &item,
                    .item_count = 1u,
                };
                if (Jobs_SubmitList(&desc, &free_slot->job) == JOB_SUBMIT_OK) {
                    free_slot->in_flight = true;
                    continue;
                }
                memset(free_slot, 0, sizeof(*free_slot));
            }
        }

        int fw = 0, fh = 0;
        byte *rgba = NULL;
        bool uploaded = false;
        if (VK_UI_LoadImageData(img->name, img->type, img->flags, use_ov, alpha_key_zero,
                                &fw, &fh, NULL, NULL, &rgba, NULL, NULL, false) &&
            rgba && fw > 0 && fh > 0) {
            uploaded = VK_UI_MipStreamUploadProcessed(img, fw, fh, rgba, false, 0);
            if (uploaded) {
                changed = true;
            }
        }
        free(rgba);
        if (uploaded) {
            R_MipStream_MarkFullResident(h, frame_num);
        } else {
            R_MipStream_CancelUpgradeWithBackoff(h, frame_num);
        }
    }

    /* 3. Enforce r_textureMemoryLimit via LRU demotion to tail mips */
    qhandle_t demoted[8];
    uint32_t dcnt = R_MipStream_EnforceBudget(budget, frame_num, demoted, 8u);
    const int ceil_dim = R_MipStream_EntryCeiling();
    for (uint32_t i = 0; i < dcnt; i++) {
        vk_ui_image_t *img = VK_UI_ImageForHandle(demoted[i]);
        if (!img || !img->in_use || !img->name[0]) {
            continue;
        }
        int fw = 0, fh = 0;
        byte *rgba = NULL;
        const char *ext = VK_UI_PathExtension(img->name);
        const bool use_ov = VK_UI_NeedOverrideImage(img->type, VK_UI_ExtensionIsPaletted(ext));
        const bool alpha_key_zero = (img->type == IT_PIC || img->type == IT_FONT ||
                                     img->type == IT_SPRITE || (img->flags & IF_TRANSPARENT));
        if (VK_UI_LoadImageData(img->name, img->type, img->flags, use_ov, alpha_key_zero,
                                &fw, &fh, NULL, NULL, &rgba, NULL, NULL, false) &&
            rgba && fw > 0 && fh > 0) {
            if (VK_UI_MipStreamUploadProcessed(img, fw, fh, rgba, true, ceil_dim)) {
                changed = true;
            }
        }
        free(rgba);
    }
    if (changed) {
        VK_UI_UpdateAssetResidency(0);
    }
}

qhandle_t VK_UI_RegisterImage(const char *name, imagetype_t type, imageflags_t flags)
{
    if (!vk_ui.initialized || !name || !*name) {
        return 0;
    }

    VK_UI_EnsureDefaultImages();
    FS_RefreshDirtyDirIndices();

    char normalized[MAX_QPATH];
    const bool optional_or_2d = (flags & IF_OPTIONAL) || type == IT_PIC || type == IT_FONT;
    if (!VK_UI_NormalizeImagePath(normalized, sizeof(normalized), name, type)) {
        return optional_or_2d ? 0 : vk_ui.missing_image;
    }

    vk_ui_image_t *existing = VK_UI_FindImageByName(normalized, type);
    if (existing) {
        if (existing->last_reg_seq != vk_ui.registration_sequence) {
            R_LoadPerf_RecordLruHit(true);
        }
        existing->flags |= (flags & IF_PERMANENT);
        existing->last_reg_seq = vk_ui.registration_sequence;
        if (existing->glow_image) {
            VK_UI_TouchImage(existing->glow_image);
        }
        return (qhandle_t)(existing - vk_ui.images);
    }
    if (!(flags & IF_PERMANENT) && VK_UI_ImgMissCheck(normalized, type)) {
        return optional_or_2d ? 0 : vk_ui.missing_image;
    }
    R_LoadPerf_RecordLruHit(false);

    int width = 0;
    int height = 0;
    int logical_width = 0;
    int logical_height = 0;
    byte *rgba = NULL;
    imageflags_t loaded_flags = IF_NONE;
    r_compressed_image_t compressed;
    memset(&compressed, 0, sizeof(compressed));

    const char *norm_ext = VK_UI_PathExtension(normalized);
    const bool norm_paletted = VK_UI_ExtensionIsPaletted(norm_ext);
    const bool use_overrides = VK_UI_NeedOverrideImage(type, norm_paletted);
    const bool alpha_key_zero = (type == IT_PIC || type == IT_FONT ||
                                 type == IT_SPRITE || (flags & IF_TRANSPARENT));
    uint64_t t_dec = R_LoadPerf_BeginStage();
    if (!VK_UI_LoadImageData(normalized, type, flags, use_overrides, alpha_key_zero, &width, &height,
                             &logical_width, &logical_height,
                             &rgba, &loaded_flags, &compressed, false)) {
        R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_dec);
        if (!(flags & IF_PERMANENT)) {
            VK_UI_ImgMissRecord(normalized, type);
        }
        if (optional_or_2d) {
            return 0;
        }
        return vk_ui.missing_image;
    }
    R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_dec);

    qhandle_t handle = 0;
    uint64_t t_up = R_LoadPerf_BeginStage();
    if (compressed.data) {
        handle = VK_UI_CreateCompressedImage(normalized, type,
                                             flags | loaded_flags, &compressed);
        if (handle) {
            R_LoadPerf_RecordBcnUpload();
        } else {
            bool has_alpha = false;
            if (R_DecodeCompressedToRGBA(&compressed, &rgba, &has_alpha, malloc) == Q_ERR_SUCCESS && rgba) {
                handle = VK_UI_CreateImage(normalized, type,
                                           flags | loaded_flags,
                                           (int)compressed.width,
                                           (int)compressed.height, rgba);
                free(rgba);
                rgba = NULL;
            }
        }
        R_FreeCompressedImage(&compressed, free);
    } else {
        handle = VK_UI_CreateImage(normalized, type,
                                   flags | loaded_flags,
                                   width, height, rgba);
        if (handle && R_Material_IsActive() && (type == IT_WALL || type == IT_SKIN)) {
            VK_UI_EnsureImagePbr(handle, rgba, width, height, 0, 0);
        }
        free(rgba);
    }
    R_LoadPerf_EndStage(LOAD_STAGE_GPU_UPLOAD, t_up);

    if (!handle) {
        return vk_ui.missing_image;
    }

    vk_ui_image_t *created = VK_UI_ImageForHandle(handle);
    if (created && logical_width > 0 && logical_height > 0) {
        created->logical_width = logical_width;
        created->logical_height = logical_height;
    }

    VK_UI_AssociateGlowmap(handle);
    // VK_UI_AssociateGlowmap may grow vk_ui.images via realloc; re-fetch before dereferencing.
    created = VK_UI_ImageForHandle(handle);
    if (R_Material_IsActive() && (type == IT_WALL || type == IT_SKIN) &&
        created && !created->pbr_built_mode) {
        VK_UI_EnsureImagePbr(handle, NULL, 0, 0, 0, 0);
    }

    return handle;
}

static void VK_UI_AttachPrefetchedGlowmap(qhandle_t base_handle, const char *glow_name,
                                          int width, int height, const byte *rgba)
{
    vk_ui_image_t *base = VK_UI_ImageForHandle(base_handle);
    if (!base || base->internal_glowmap || base->glow_image || !rgba || width <= 0 || height <= 0) {
        return;
    }

    const imagetype_t type = base->type;
    const imageflags_t flags = base->flags | IF_TURBULENT;
    qhandle_t glow_handle = VK_UI_CreateImage(glow_name, type, flags, width, height, rgba);
    if (!glow_handle) {
        return;
    }

    vk_ui_image_t *glow = VK_UI_ImageForHandle(glow_handle);
    base = VK_UI_ImageForHandle(base_handle);
    if (!base || !glow) {
        return;
    }

    glow->internal_glowmap = true;
    base->glow_image = glow_handle;
    if (!base->freshly_created) {
        VK_Debug_RecordWaitIdle(true);
        vkDeviceWaitIdle(vk_ui.ctx->device);
    }
    VK_UI_UpdateDescriptorSet(base);
}

typedef struct {
    char                 normalized[MAX_QPATH];
    imagetype_t          type;
    bool                 use_overrides;
    bool                 want_glow;
    imageflags_t         flags;
    int                  width;
    int                  height;
    int                  logical_width;
    int                  logical_height;
    byte                *rgba;
    imageflags_t         loaded_flags;
    r_compressed_image_t compressed;
    bool                 ok;
    /* Parallel glowmap companion */
    char                 glow_name[MAX_QPATH];
    int                  glow_width;
    int                  glow_height;
    byte                *glow_rgba;
    bool                 glow_ok;
    bool                 glow_missing;
} vk_ui_prefetch_item_t;

typedef struct {
    vk_ui_prefetch_item_t *items;
} vk_ui_prefetch_ctx_t;

static void VK_UI_PrefetchWorkerFn(void *user, uint32_t begin, uint32_t end,
                                   job_exec_ctx_t *ctx)
{
    vk_ui_prefetch_ctx_t *p = (vk_ui_prefetch_ctx_t *)user;
    (void)ctx;
    for (uint32_t i = begin; i < end; ++i) {
        vk_ui_prefetch_item_t *it = &p->items[i];
        const bool alpha_key_zero = (it->type == IT_PIC || it->type == IT_FONT ||
                                     it->type == IT_SPRITE || (it->flags & IF_TRANSPARENT));
        it->ok = VK_UI_LoadImageData(it->normalized, it->type, it->flags, it->use_overrides,
                                     alpha_key_zero,
                                     &it->width, &it->height,
                                     &it->logical_width, &it->logical_height,
                                     &it->rgba, &it->loaded_flags,
                                     &it->compressed, true);
        if (it->ok && it->want_glow) {
            Q_strlcpy(it->glow_name, it->normalized, sizeof(it->glow_name));
            if (VK_UI_ReplaceExtension(it->glow_name, sizeof(it->glow_name), "_glow.pcx")) {
                if (VK_UI_LoadGlowmapData(it->glow_name, it->type,
                                          &it->glow_width, &it->glow_height,
                                          &it->glow_rgba, true) &&
                    it->glow_rgba && it->glow_width > 0 && it->glow_height > 0) {
                    if (it->type == IT_SKIN) {
                        size_t pixel_count = 0;
                        if (VK_UI_TexturePixelCount(it->glow_width, it->glow_height, &pixel_count)) {
                            for (size_t k = 0; k < pixel_count; ++k) {
                                byte *px = &it->glow_rgba[k * 4u];
                                const float alpha = px[3] * (1.0f / 255.0f);
                                px[0] = (byte)(px[0] * alpha);
                                px[1] = (byte)(px[1] * alpha);
                                px[2] = (byte)(px[2] * alpha);
                            }
                        }
                    }
                    it->glow_ok = true;
                } else {
                    free(it->glow_rgba);
                    it->glow_rgba = NULL;
                    it->glow_missing = true;
                }
            }
        }
    }
}

static void VK_UI_PrefetchBatchInternal(const char *const *paths,
                                        const imagetype_t *types_arr,
                                        imagetype_t default_type,
                                        const imageflags_t *flags_arr,
                                        uint32_t count)
{
    if (!vk_ui.initialized || !paths || count < 2u ||
        !FS_ParallelIoEnabled() || !Jobs_IsThreaded()) {
        return;
    }

    VK_UI_EnsureDefaultImages();
    FS_RefreshDirtyDirIndices();

    vk_ui_prefetch_item_t *items = calloc(count, sizeof(*items));
    if (!items) {
        return;
    }

    const bool glow_enabled = vk_r_glowmaps && vk_r_glowmaps->integer;

    uint32_t dedup_cap = 64u;
    while (dedup_cap < count * 2u && dedup_cap < (1u << 20)) {
        dedup_cap <<= 1u;
    }
    const uint32_t dedup_mask = dedup_cap - 1u;
    int32_t *dedup_ht = malloc((size_t)dedup_cap * sizeof(*dedup_ht));
    if (dedup_ht) {
        memset(dedup_ht, 0xFF, (size_t)dedup_cap * sizeof(*dedup_ht));
    }

    uint32_t unique = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!paths[i] || !*paths[i]) {
            continue;
        }
        const imagetype_t type = types_arr ? types_arr[i] : default_type;
        if (type == IT_SKY) {
            continue;
        }
        const imageflags_t fl = flags_arr ? flags_arr[i] : ((type == IT_WALL) ? IF_REPEAT : IF_NONE);
        if (fl & IF_SPECIAL) {
            continue;
        }
        char normalized[MAX_QPATH];
        if (!VK_UI_NormalizeImagePath(normalized, sizeof(normalized), paths[i], type)) {
            continue;
        }
        if (VK_UI_FindImageByName(normalized, type)) {
            continue;
        }
        if (!(fl & IF_PERMANENT) && VK_UI_ImgMissCheck(normalized, type)) {
            continue;
        }
        bool dup = false;
        if (dedup_ht) {
            uint32_t h = 2166136261u ^ ((uint32_t)type * 16777619u);
            for (const unsigned char *s = (const unsigned char *)normalized; *s; ++s) {
                unsigned char c = *s;
                if (c >= 'A' && c <= 'Z') {
                    c = (unsigned char)(c - 'A' + 'a');
                }
                h = (h ^ c) * 16777619u;
            }
            uint32_t slot = h & dedup_mask;
            while (dedup_ht[slot] >= 0) {
                const vk_ui_prefetch_item_t *cand = &items[dedup_ht[slot]];
                if (cand->type == type && !Q_stricmp(cand->normalized, normalized)) {
                    dup = true;
                    break;
                }
                slot = (slot + 1u) & dedup_mask;
            }
            if (!dup) {
                dedup_ht[slot] = (int32_t)unique;
            }
        } else {
            for (uint32_t k = 0; k < unique; ++k) {
                if (items[k].type == type && !Q_stricmp(items[k].normalized, normalized)) {
                    dup = true;
                    break;
                }
            }
        }
        if (dup) {
            continue;
        }
        Q_strlcpy(items[unique].normalized, normalized, sizeof(items[unique].normalized));
        const char *pext = VK_UI_PathExtension(normalized);
        const bool ppal = VK_UI_ExtensionIsPaletted(pext);
        items[unique].type = type;
        items[unique].use_overrides = VK_UI_NeedOverrideImage(type, ppal);
        items[unique].flags = fl;
        items[unique].want_glow = glow_enabled && (type == IT_WALL || type == IT_SKIN);
        unique++;
    }
    free(dedup_ht);

    if (unique >= 2u) {
        uint64_t t_dec = R_LoadPerf_BeginStage();
        vk_ui_prefetch_ctx_t pctx = { .items = items };
        Jobs_ParallelFor("vk_map_tex_prefetch", unique, 2u, JOB_PRIORITY_HIGH,
                         VK_UI_PrefetchWorkerFn, &pctx, NULL);
        R_LoadPerf_RecordParallelJob();
        R_LoadPerf_EndStage(LOAD_STAGE_IMAGE_DECODE, t_dec);

        const bool pbr_batched = R_Material_IsActive();
        if (pbr_batched) {
            VK_PBR_BeginUploadBatch();
        }

        for (uint32_t i = 0; i < unique; ++i) {
            vk_ui_prefetch_item_t *it = &items[i];
            if (!it->ok) {
                if (!(it->flags & IF_PERMANENT)) {
                    VK_UI_ImgMissRecord(it->normalized, it->type);
                }
                R_FreeCompressedImage(&it->compressed, free);
                free(it->rgba);
                free(it->glow_rgba);
                continue;
            }
            if (VK_UI_FindImageByName(it->normalized, it->type)) {
                R_FreeCompressedImage(&it->compressed, free);
                free(it->rgba);
                free(it->glow_rgba);
                continue;
            }
            R_LoadPerf_RecordLruHit(false);
            qhandle_t handle = 0;
            uint64_t t_up = R_LoadPerf_BeginStage();
            if (it->compressed.data) {
                handle = VK_UI_CreateCompressedImage(it->normalized, it->type,
                                                     it->flags | it->loaded_flags,
                                                     &it->compressed);
                if (handle) {
                    R_LoadPerf_RecordBcnUpload();
                } else {
                    bool has_alpha = false;
                    byte *fallback_rgba = NULL;
                    if (R_DecodeCompressedToRGBA(&it->compressed, &fallback_rgba,
                                                 &has_alpha, malloc) == Q_ERR_SUCCESS &&
                        fallback_rgba) {
                        handle = VK_UI_CreateImage(it->normalized, it->type,
                                                   it->flags | it->loaded_flags,
                                                   (int)it->compressed.width,
                                                   (int)it->compressed.height,
                                                   fallback_rgba);
                        free(fallback_rgba);
                    }
                }
                R_FreeCompressedImage(&it->compressed, free);
            } else if (it->rgba) {
                handle = VK_UI_CreateImage(it->normalized, it->type,
                                           it->flags | it->loaded_flags,
                                           it->width, it->height, it->rgba);
                if (handle && R_Material_IsActive() && (it->type == IT_WALL || it->type == IT_SKIN)) {
                    VK_UI_EnsureImagePbr(handle, it->rgba, it->width, it->height, 0, 0);
                }
                free(it->rgba);
            }

            if (handle) {
                vk_ui_image_t *created = VK_UI_ImageForHandle(handle);
                if (created && it->logical_width > 0 && it->logical_height > 0) {
                    created->logical_width = it->logical_width;
                    created->logical_height = it->logical_height;
                }
                if (it->glow_ok && it->glow_rgba) {
                    VK_UI_AttachPrefetchedGlowmap(handle, it->glow_name,
                                                  it->glow_width, it->glow_height,
                                                  it->glow_rgba);
                    free(it->glow_rgba);
                    it->glow_rgba = NULL;
                } else {
                    free(it->glow_rgba);
                    it->glow_rgba = NULL;
                    if (it->glow_missing && it->glow_name[0]) {
                        VK_UI_GlowMissRecord(it->glow_name, it->type);
                    } else if (it->want_glow) {
                        VK_UI_AssociateGlowmap(handle);
                    }
                }
                created = VK_UI_ImageForHandle(handle);
                if (R_Material_IsActive() && (it->type == IT_WALL || it->type == IT_SKIN) &&
                    created && !created->pbr_built_mode) {
                    VK_UI_EnsureImagePbr(handle, NULL, 0, 0, 0, 0);
                }
            } else {
                free(it->glow_rgba);
            }
            R_LoadPerf_EndStage(LOAD_STAGE_GPU_UPLOAD, t_up);
        }

        if (pbr_batched) {
            VK_PBR_FlushUploadBatch();
        }
    }

    free(items);
}

void VK_UI_PrefetchMapImages(const char *const *paths,
                             const imageflags_t *flags_arr,
                             uint32_t count, imagetype_t type)
{
    VK_UI_PrefetchBatchInternal(paths, NULL, type, flags_arr, count);
}

void VK_UI_PrefetchImages(const char *const *paths,
                          const imagetype_t *types,
                          const imageflags_t *flags_arr,
                          int count)
{
    if (!paths || count < 2) {
        return;
    }
    VK_UI_PrefetchBatchInternal(paths, types, IT_PIC, flags_arr, (uint32_t)count);
}

qhandle_t VK_UI_RegisterRawImage(const char *name, int width, int height, byte *pic,
                                 imagetype_t type, imageflags_t flags)
{
    if (!vk_ui.initialized || width <= 0 || height <= 0 || !pic) {
        return 0;
    }

    VK_UI_EnsureDefaultImages();

    const char *resolved_name = name ? name : "**raw**";
    vk_ui_image_t *existing = VK_UI_FindImageByName(resolved_name, type);
    if (existing) {
        const VkFormat want_fmt = VK_UI_UseSrgbFormat(type, flags)
            ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        bool format_recreated = false;
        if (VK_UI_ImageFormat(existing) != want_fmt) {
            VK_Debug_RecordWaitIdle(true);
            vkDeviceWaitIdle(vk_ui.ctx->device);
            VK_UI_DestroyImageResources(existing);
            existing->format = want_fmt;
            existing->bytes_per_pixel = 4u;
            format_recreated = true;
        }
        if (!VK_UI_SetImagePixels(existing, width, height, pic)) {
            if (format_recreated) {
                qhandle_t h = (qhandle_t)(existing - vk_ui.images);
                VK_UI_NameTableRemove(h, existing->name, existing->type);
                VK_UI_DestroyImageResources(existing);
                memset(existing, 0, sizeof(*existing));
            }
            return 0;
        }

        existing->flags = flags;
        existing->last_reg_seq = vk_ui.registration_sequence;
        if (existing->glow_image) {
            VK_UI_TouchImage(existing->glow_image);
        }
        existing->transparent = VK_UI_ImageHasTransparency(pic, (size_t)width * (size_t)height);
        if (existing->transparent) {
            existing->flags |= IF_TRANSPARENT;
        } else {
            existing->flags |= IF_OPAQUE;
        }

        return (qhandle_t)(existing - vk_ui.images);
    }

    qhandle_t raw_h = VK_UI_CreateImage(resolved_name, type, flags, width, height, pic);
    if (raw_h && R_Material_IsActive() && (type == IT_WALL || type == IT_SKIN)) {
        VK_UI_EnsureImagePbr(raw_h, pic, width, height, 0, 0);
    }
    return raw_h;
}

static bool VK_UI_DecodeVfsRgbaForPbr(const char *path, int *out_w, int *out_h, byte **out_rgba)
{
    if (!path || !path[0] || !out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;
    byte *raw = NULL;
    int len = FS_LoadFile(path, (void **)&raw);
    if (len <= 0 || !raw) {
        return false;
    }
    const char *ext = COM_FileExtension(path);
    bool ok = R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, ext,
                                              out_w, out_h, out_rgba, NULL);
    FS_FreeFile(raw);
    return ok;
}

static void VK_UI_WaitGpuIdleOnce(bool *gpu_synced)
{
    if ((gpu_synced && *gpu_synced) || !vk_ui.ctx || !vk_ui.ctx->device) {
        return;
    }
    VK_Debug_RecordWaitIdle(true);
    vkDeviceWaitIdle(vk_ui.ctx->device);
    if (gpu_synced) {
        *gpu_synced = true;
    }
}

static void VK_UI_ReleaseImagePbrEx(vk_ui_image_t *image, qhandle_t handle,
                                    bool clear_mat_meta, bool *gpu_synced)
{
    if (!image) {
        return;
    }
    if (!image->freshly_created &&
        (image->pbr_normal_image || image->pbr_normal_view ||
         image->pbr_orm_image || image->pbr_orm_view ||
         (image->descriptor_set && image->view))) {
        VK_UI_WaitGpuIdleOnce(gpu_synced);
    }
    if (image->pbr_normal_image || image->pbr_normal_view) {
        VK_PBR_DestroyImage(&image->pbr_normal_image, &image->pbr_normal_memory, &image->pbr_normal_view);
    }
    if (image->pbr_orm_image || image->pbr_orm_view) {
        VK_PBR_DestroyImage(&image->pbr_orm_image, &image->pbr_orm_memory, &image->pbr_orm_view);
    }
    image->pbr_flags = 0;
    image->pbr_built_mode = 0;
    image->pbr_vram_bytes = 0;
    if (image->descriptor_set && image->view) {
        VK_UI_UpdateDescriptorSet(image);
    }
    r_material_t *mat = R_Material_FindByHandle(handle);
    if (mat) {
        mat->normal_handle = 0;
        mat->orm_handle = 0;
        mat->pbr_vram_bytes = 0;
        mat->flags &= ~(R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_HAS_ORM |
                        R_MAT_FLAG_HAS_HEIGHT | R_MAT_FLAG_SYNTH_PBR);
        if (clear_mat_meta) {
            mat->flags &= ~R_MAT_FLAG_AUTHORED_PBR;
            mat->source = R_MAT_SRC_LEGACY;
        }
    }
}

void VK_UI_ReleaseAllPbrMaterials(void)
{
    if (!vk_ui.initialized || !vk_ui.images) {
        return;
    }
    bool gpu_synced = false;
    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        vk_ui_image_t *img = &vk_ui.images[i];
        if (img->in_use && (img->pbr_normal_view || img->pbr_orm_view || img->pbr_built_mode)) {
            VK_UI_ReleaseImagePbrEx(img, (qhandle_t)i, false, &gpu_synced);
        }
    }
}

static void VK_UI_EnsureImagePbrSynced(qhandle_t handle, const byte *opt_diffuse_rgba,
                                       int opt_w, int opt_h,
                                       surfflags_t surf_flags, int step_id,
                                       bool *gpu_synced)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
    if (!image || image->internal_glowmap || !image->name[0] || !image->view) {
        return;
    }
    if (image->type != IT_WALL && image->type != IT_SKIN) {
        return;
    }
    const int mode = R_Material_GetMode();
    if (mode <= R_PBR_MODE_OFF) {
        return;
    }
    if (image->pbr_built_mode == mode &&
        (!opt_diffuse_rgba || (image->pbr_flags & (R_MAT_FLAG_AUTHORED_PBR | R_MAT_FLAG_SYNTH_PBR)))) {
        return;
    }
    if (image->pbr_built_mode > 0) {
        VK_UI_ReleaseImagePbrEx(image, handle, false, gpu_synced);
    }

    r_material_t *mat = R_Material_Register(image->name, image->type, surf_flags, step_id, handle);
    r_mat_override_t ovr;
    bool has_mat = R_Material_LoadMatFile(image->name, &ovr);
    r_mat_companion_paths_t comp;
    bool has_comp = R_Material_DiscoverCompanions(image->name, image->type,
                                                  has_mat ? &ovr : NULL, &comp);
    if (!has_comp && mat && (mat->flags & R_MAT_FLAG_AUTHORED_PBR) &&
        (mat->authored_normal_path[0] || mat->authored_mr_path[0])) {
        memset(&comp, 0, sizeof(comp));
        if (mat->authored_normal_path[0]) {
            Q_strlcpy(comp.normal_path, mat->authored_normal_path, sizeof(comp.normal_path));
        }
        if (mat->authored_mr_path[0]) {
            Q_strlcpy(comp.orm_path, mat->authored_mr_path, sizeof(comp.orm_path));
            comp.orm_layout = R_ORM_LAYOUT_ORM;
        }
        has_comp = true;
    }

    float mat_rough = 0.85f;
    float mat_metal = 0.0f;
    float mat_ior   = 1.5f;
    float mat_sss_s = 0.0f;
    vec3_t mat_sss_c = { 1.0f, 0.35f, 0.22f };
    float mat_cc_s  = 0.0f;
    float mat_cc_r  = 0.12f;
    float mat_wet_s = 1.0f;
    float mat_pom_s = 0.0f;
    uint32_t flags  = 0u;
    if (has_mat && mat) {
        R_Material_ApplyOverride(mat, &ovr, R_MAT_SRC_MAT_FILE);
        mat_rough = mat->roughness;
        mat_metal = mat->metallic;
        mat_ior   = mat->ior;
        mat_sss_s = mat->subsurface_strength;
        VectorCopy(mat->subsurface_color, mat_sss_c);
        mat_cc_s  = mat->clearcoat_strength;
        mat_cc_r  = mat->clearcoat_roughness;
        mat_wet_s = mat->wetness_scale;
        mat_pom_s = mat->parallax_scale;
        flags    |= mat->flags;
    } else if (mat && (mat->flags & R_MAT_FLAG_AUTHORED_PBR)) {
        mat_rough = mat->roughness;
        mat_metal = mat->metallic;
        mat_ior   = mat->ior;
        mat_sss_s = mat->subsurface_strength;
        VectorCopy(mat->subsurface_color, mat_sss_c);
        mat_cc_s  = mat->clearcoat_strength;
        mat_cc_r  = mat->clearcoat_roughness;
        mat_wet_s = mat->wetness_scale;
        mat_pom_s = mat->parallax_scale;
        flags    |= mat->flags;
    }

    uint32_t vram = 0;
    byte *orm_upload = NULL;
    int orm_w = 0, orm_h = 0;

    if (has_comp) {
        byte *norm_raw = NULL, *h_raw = NULL, *norm_packed = NULL;
        int nw = 0, nh = 0, hw = 0, hh = 0, out_w = 0, out_h = 0;
        bool has_h = false;
        if (comp.normal_path[0]) VK_UI_DecodeVfsRgbaForPbr(comp.normal_path, &nw, &nh, &norm_raw);
        if (comp.height_path[0]) VK_UI_DecodeVfsRgbaForPbr(comp.height_path, &hw, &hh, &h_raw);
        if (R_Material_BuildNormalHeightRgba(norm_raw, nw, nh, comp.normal_is_bump,
                                             comp.normal_dx_y || ((flags & R_MAT_FLAG_DX_NORMAL_Y) != 0),
                                             h_raw, hw, hh,
                                             &out_w, &out_h, &norm_packed, &has_h)) {
            if (VK_PBR_UploadImage2D(norm_packed, out_w, out_h, VK_FORMAT_R8G8B8A8_UNORM, 4u, true,
                                     &image->pbr_normal_image, &image->pbr_normal_memory, &image->pbr_normal_view)) {
                flags |= R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_AUTHORED_PBR;
                if (has_h) {
                    flags |= R_MAT_FLAG_HAS_HEIGHT;
                }
                vram += (uint32_t)((size_t)out_w * (size_t)out_h * 4u * 4u / 3u);
            }
        }
        free(norm_raw);
        free(h_raw);
        free(norm_packed);

        byte *orm_raw = NULL, *ao_raw = NULL, *r_raw = NULL, *m_raw = NULL, *s_raw = NULL, *g_raw = NULL;
        int ow = 0, oh = 0, aw = 0, ah = 0, rw = 0, rh = 0, mw = 0, mh = 0, sw = 0, sh = 0, gw = 0, gh = 0;
        if (comp.orm_path[0])       VK_UI_DecodeVfsRgbaForPbr(comp.orm_path, &ow, &oh, &orm_raw);
        if (comp.ao_path[0])        VK_UI_DecodeVfsRgbaForPbr(comp.ao_path, &aw, &ah, &ao_raw);
        if (comp.roughness_path[0]) VK_UI_DecodeVfsRgbaForPbr(comp.roughness_path, &rw, &rh, &r_raw);
        if (comp.metallic_path[0])  VK_UI_DecodeVfsRgbaForPbr(comp.metallic_path, &mw, &mh, &m_raw);
        if (comp.spec_path[0])      VK_UI_DecodeVfsRgbaForPbr(comp.spec_path, &sw, &sh, &s_raw);
        if (comp.gloss_path[0])     VK_UI_DecodeVfsRgbaForPbr(comp.gloss_path, &gw, &gh, &g_raw);
        if (R_Material_PackOrmRgba(orm_raw, ow, oh, comp.orm_layout,
                                   ao_raw, aw, ah, r_raw, rw, rh, m_raw, mw, mh,
                                   s_raw, sw, sh, g_raw, gw, gh,
                                   &orm_w, &orm_h, &orm_upload)) {
            flags |= R_MAT_FLAG_HAS_ORM | R_MAT_FLAG_AUTHORED_PBR;
            float r_mul = (has_mat && ovr.has_roughness) ? mat_rough : 1.0f;
            float m_mul = (has_mat && ovr.has_metallic)  ? mat_metal : 1.0f;
            if (r_mul != 1.0f || m_mul != 1.0f) {
                size_t cnt = (size_t)orm_w * (size_t)orm_h;
                for (size_t p = 0; p < cnt; ++p) {
                    int rv = (int)(orm_upload[p * 4u + 1u] * r_mul + 0.5f);
                    int mv = (int)(orm_upload[p * 4u + 2u] * m_mul + 0.5f);
                    orm_upload[p * 4u + 1u] = (byte)Q_clip(rv, 13, 255);
                    orm_upload[p * 4u + 2u] = (byte)Q_clip(mv, 0, 255);
                }
            }
        }
        free(orm_raw);
        free(ao_raw);
        free(r_raw);
        free(m_raw);
        free(s_raw);
        free(g_raw);
    } else if (mode >= R_PBR_MODE_HEURISTIC && !has_mat &&
               !(flags & R_MAT_FLAG_AUTHORED_PBR)) {
        byte *decoded = NULL;
        const byte *src_rgba = opt_diffuse_rgba;
        int sw = opt_w, sh = opt_h;
        if (!src_rgba || sw <= 0 || sh <= 0) {
            int lw = 0, lh = 0;
            imageflags_t lf = IF_NONE;
            r_compressed_image_t cimg;
            memset(&cimg, 0, sizeof(cimg));
            if (VK_UI_LoadImageData(image->name, image->type, image->flags, true, false,
                                    &sw, &sh, &lw, &lh, &decoded, &lf, &cimg, false)) {
                if (!decoded && cimg.data) {
                    bool ha = false;
                    if (R_DecodeCompressedToRGBA(&cimg, &decoded, &ha, malloc) == Q_ERR_SUCCESS) {
                        sw = (int)cimg.width;
                        sh = (int)cimg.height;
                    }
                }
                R_FreeCompressedImage(&cimg, free);
                src_rgba = decoded;
            }
            if (!src_rgba) {
                const bsp_t *bsp = VK_World_GetBsp();
                if (bsp && bsp->q1_data && bsp->q1_data->miptex) {
                    if (Q_strncasecmp(image->name, "*q1tex_", 7) == 0) {
                        unsigned chk = 0;
                        int idx = -1;
                        if (sscanf(image->name + 7, "%x_%d_", &chk, &idx) == 2 &&
                            idx >= 0 && idx < bsp->q1_data->num_miptex) {
                            const q1_miptex_t *mt = &bsp->q1_data->miptex[idx];
                            if (mt->rgba && mt->width > 0 && mt->height > 0) {
                                src_rgba = mt->rgba;
                                sw = mt->width;
                                sh = mt->height;
                            }
                        }
                    }
                    if (!src_rgba) {
                        const char *slash = strrchr(image->name, '/');
                        const char *base = slash ? slash + 1 : image->name;
                        char stem[MAX_QPATH];
                        COM_StripExtension(stem, base, sizeof(stem));
                        for (int i = 0; i < bsp->q1_data->num_miptex; ++i) {
                            const q1_miptex_t *mt = &bsp->q1_data->miptex[i];
                            if (mt->rgba && mt->width > 0 && mt->height > 0 &&
                                (Q_stricmp(mt->name, stem) == 0 || Q_stricmp(mt->name, base) == 0)) {
                                src_rgba = mt->rgba;
                                sw = mt->width;
                                sh = mt->height;
                                break;
                            }
                        }
                    }
                }
            }
        }
        if (src_rgba && sw > 0 && sh > 0) {
            byte *snorm = NULL;
            int dw = 0, dh = 0;
            r_mat_heuristic_class_t cls = R_MAT_CLASS_DEFAULT;
            if (R_Material_SynthesizeHeuristicRgba(image->name, surf_flags, step_id,
                                                   src_rgba, sw, sh, R_Material_MaxSynthDim(),
                                                   &dw, &dh, &snorm, &orm_upload, &cls)) {
                if (VK_PBR_UploadImage2D(snorm, dw, dh, VK_FORMAT_R8G8B8A8_UNORM, 4u, true,
                                         &image->pbr_normal_image, &image->pbr_normal_memory, &image->pbr_normal_view)) {
                    orm_w = dw;
                    orm_h = dh;
                    flags |= R_MAT_FLAG_HAS_NORMAL | R_MAT_FLAG_HAS_ORM |
                             R_MAT_FLAG_HAS_HEIGHT | R_MAT_FLAG_SYNTH_PBR;
                    R_Material_HeuristicExtendedParams(image->name, surf_flags, step_id, cls,
                                                       &mat_sss_s, mat_sss_c,
                                                       &mat_cc_s, &mat_cc_r, &mat_wet_s);
                    vram += (uint32_t)((size_t)dw * (size_t)dh * 4u * 4u / 3u);
                    if (mat) {
                        mat->heuristic_class = cls;
                        mat->source = R_MAT_SRC_HEURISTIC;
                        mat->subsurface_strength = mat_sss_s;
                        VectorCopy(mat_sss_c, mat->subsurface_color);
                        mat->clearcoat_strength = mat_cc_s;
                        mat->clearcoat_roughness = mat_cc_r;
                        mat->wetness_scale = mat_wet_s;
                    }
                } else {
                    free(orm_upload);
                    orm_upload = NULL;
                }
            }
            free(snorm);
        }
        free(decoded);
    }

    const bool mat_pbr = (flags & (R_MAT_FLAG_AUTHORED_PBR | R_MAT_FLAG_SYNTH_PBR)) != 0;
    if (mat_pbr && !orm_upload) {
        /* Material has .mat scalar or normal map only: synthesize 1x1 ORM with packed flags */
        orm_w = 1;
        orm_h = 1;
        orm_upload = (byte *)malloc(4u);
        if (orm_upload) {
            orm_upload[0] = 255;
            orm_upload[1] = (byte)Q_clip((int)(mat_rough * 255.0f + 0.5f), 13, 255);
            orm_upload[2] = (byte)Q_clip((int)(mat_metal * 255.0f + 0.5f), 0, 255);
            orm_upload[3] = 255;
            flags |= R_MAT_FLAG_HAS_ORM;
        }
    }

    if (orm_upload && orm_w > 0 && orm_h > 0) {
        /* Pack compact deduplicated extended-material slot index [1..255] into
         * constant ORM alpha channel (zero push-constant expansion; slot 0 = legacy). */
        uint32_t mask4 = 0u;
        if (image->pbr_normal_view)     mask4 |= 1u;
        if (flags & R_MAT_FLAG_HAS_ORM) mask4 |= 2u;
        if (flags & R_MAT_FLAG_HAS_HEIGHT) mask4 |= 4u;
        if (mat_pbr)                    mask4 |= 8u;
        r_pbr_ext_mat_gpu_t ext_entry;
        memset(&ext_entry, 0, sizeof(ext_entry));
        ext_entry.p0[0] = R_PBR_IorToF0(mat_ior);
        ext_entry.p0[1] = mat_sss_s;
        ext_entry.p0[2] = mat_cc_s;
        ext_entry.p0[3] = mat_cc_r;
        ext_entry.p1[0] = mat_sss_c[0];
        ext_entry.p1[1] = mat_sss_c[1];
        ext_entry.p1[2] = mat_sss_c[2];
        ext_entry.p1[3] = mat_wet_s;
        ext_entry.p2[0] = (float)mask4;
        ext_entry.p2[1] = mat_pom_s;
        byte packed_a = R_Material_AllocExtSlot(&ext_entry);
        size_t cnt = (size_t)orm_w * (size_t)orm_h;
        for (size_t p = 0; p < cnt; ++p) {
            orm_upload[p * 4u + 3u] = packed_a;
        }
        if (VK_PBR_UploadImage2D(orm_upload, orm_w, orm_h, VK_FORMAT_R8G8B8A8_UNORM, 4u,
                                 (orm_w > 1 || orm_h > 1),
                                 &image->pbr_orm_image, &image->pbr_orm_memory, &image->pbr_orm_view)) {
            if (orm_w > 1 || orm_h > 1) {
                vram += (uint32_t)((size_t)orm_w * (size_t)orm_h * 4u * 4u / 3u);
            }
        }
        free(orm_upload);
    }

    image->pbr_flags = flags;
    image->pbr_vram_bytes = vram;
    image->pbr_built_mode = mode;

    if (image->descriptor_set && (image->pbr_normal_view || image->pbr_orm_view)) {
        if (!image->freshly_created) {
            VK_UI_WaitGpuIdleOnce(gpu_synced);
        }
        VK_UI_UpdateDescriptorSet(image);
    }

    if (mat) {
        mat->flags |= flags | (image->glow_image ? R_MAT_FLAG_HAS_GLOW : 0u);
        mat->pbr_vram_bytes = vram;
        if (image->pbr_normal_view) mat->normal_handle = handle;
        if (image->pbr_orm_view)    mat->orm_handle    = handle;
        if (has_comp && mat->source == R_MAT_SRC_LEGACY) {
            mat->source = R_MAT_SRC_COMPANION;
        }
    }
}

void VK_UI_EnsureImagePbr(qhandle_t handle, const byte *opt_diffuse_rgba,
                          int opt_w, int opt_h,
                          surfflags_t surf_flags, int step_id)
{
    bool gpu_synced = false;
    VK_UI_EnsureImagePbrSynced(handle, opt_diffuse_rgba, opt_w, opt_h,
                               surf_flags, step_id, &gpu_synced);
}

static bool VK_UI_DecodeMemOrVfsRgbaForPbr(const char *path,
                                           const byte *embedded_data, size_t embedded_size,
                                           const char *embedded_ext,
                                           int *out_w, int *out_h, byte **out_rgba)
{
    if (embedded_data && embedded_size > 0) {
        const char *ext = (embedded_ext && embedded_ext[0]) ? embedded_ext : ".png";
        if (R_ImageCodec_DecodeMemoryMalloc(embedded_data, embedded_size, ext,
                                            out_w, out_h, out_rgba, NULL)) {
            return true;
        }
    }
    if (path && path[0]) {
        return VK_UI_DecodeVfsRgbaForPbr(path, out_w, out_h, out_rgba);
    }
    return false;
}

void VK_UI_ApplyAuthoredPbrEx(qhandle_t handle, float roughness, float metallic,
                              float normal_scale,
                              const char *normal_path,
                              const byte *normal_data, size_t normal_size, const char *normal_ext,
                              const char *mr_path,
                              const byte *mr_data, size_t mr_size, const char *mr_ext)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
    if (!image || image->internal_glowmap || !image->name[0] || !image->view) {
        return;
    }
    const float r = Q_clipf(roughness, 0.04f, 1.0f);
    const float m = Q_clipf(metallic, 0.0f, 1.0f);
    const float nscale = isfinite(normal_scale) ? Q_clipf(normal_scale, 0.0f, 4.0f) : 1.0f;
    r_material_t *mat = R_Material_Register(image->name, image->type, 0, -1, handle);
    if (mat) {
        mat->roughness = r;
        mat->metallic = m;
        mat->flags |= R_MAT_FLAG_AUTHORED_PBR;
        mat->source = R_MAT_SRC_MAT_FILE;
        if (normal_path && normal_path[0]) {
            Q_strlcpy(mat->authored_normal_path, normal_path, sizeof(mat->authored_normal_path));
        }
        if (mr_path && mr_path[0]) {
            Q_strlcpy(mat->authored_mr_path, mr_path, sizeof(mat->authored_mr_path));
        }
    }

    const int mode = R_Material_GetMode();
    if (mode <= R_PBR_MODE_OFF) {
        return;
    }

    bool gpu_synced = false;
    if (image->pbr_built_mode > 0) {
        VK_UI_ReleaseImagePbrEx(image, handle, false, &gpu_synced);
    }

    uint32_t flags = R_MAT_FLAG_AUTHORED_PBR;
    uint32_t vram = 0;

    if ((normal_path && normal_path[0]) || (normal_data && normal_size > 0)) {
        byte *norm_raw = NULL, *norm_packed = NULL;
        int nw = 0, nh = 0, out_w = 0, out_h = 0;
        bool has_h = false;
        if (VK_UI_DecodeMemOrVfsRgbaForPbr(normal_path, normal_data, normal_size, normal_ext,
                                           &nw, &nh, &norm_raw) &&
            R_Material_BuildNormalHeightRgba(norm_raw, nw, nh, false, false,
                                             NULL, 0, 0, &out_w, &out_h,
                                             &norm_packed, &has_h)) {
            if (fabsf(nscale - 1.0f) > 1e-3f && norm_packed && out_w > 0 && out_h > 0) {
                const size_t cnt = (size_t)out_w * (size_t)out_h;
                for (size_t p = 0; p < cnt; ++p) {
                    float nx = ((float)norm_packed[p * 4u + 0u] / 255.0f * 2.0f - 1.0f) * nscale;
                    float ny = ((float)norm_packed[p * 4u + 1u] / 255.0f * 2.0f - 1.0f) * nscale;
                    float nz = ((float)norm_packed[p * 4u + 2u] / 255.0f * 2.0f - 1.0f);
                    float len = sqrtf(nx * nx + ny * ny + nz * nz);
                    if (len > 1e-5f) { nx /= len; ny /= len; nz /= len; }
                    else { nx = 0.0f; ny = 0.0f; nz = 1.0f; }
                    norm_packed[p * 4u + 0u] = (byte)Q_clip((int)((nx * 0.5f + 0.5f) * 255.0f + 0.5f), 0, 255);
                    norm_packed[p * 4u + 1u] = (byte)Q_clip((int)((ny * 0.5f + 0.5f) * 255.0f + 0.5f), 0, 255);
                    norm_packed[p * 4u + 2u] = (byte)Q_clip((int)((nz * 0.5f + 0.5f) * 255.0f + 0.5f), 0, 255);
                }
            }
            if (VK_PBR_UploadImage2D(norm_packed, out_w, out_h, VK_FORMAT_R8G8B8A8_UNORM, 4u, true,
                                     &image->pbr_normal_image, &image->pbr_normal_memory,
                                     &image->pbr_normal_view)) {
                flags |= R_MAT_FLAG_HAS_NORMAL;
                vram += (uint32_t)((size_t)out_w * (size_t)out_h * 4u * 4u / 3u);
            }
        }
        free(norm_raw);
        free(norm_packed);
    }

    byte *orm_upload = NULL;
    int orm_w = 0, orm_h = 0;
    if ((mr_path && mr_path[0]) || (mr_data && mr_size > 0)) {
        byte *mr_raw = NULL;
        int mw = 0, mh = 0;
        if (VK_UI_DecodeMemOrVfsRgbaForPbr(mr_path, mr_data, mr_size, mr_ext,
                                           &mw, &mh, &mr_raw) && mr_raw && mw > 0 && mh > 0) {
            const size_t cnt = (size_t)mw * (size_t)mh;
            for (size_t p = 0; p < cnt; ++p) {
                int rv = (int)(mr_raw[p * 4u + 1u] * r + 0.5f);
                int mv = (int)(mr_raw[p * 4u + 2u] * m + 0.5f);
                mr_raw[p * 4u + 0u] = 255;
                mr_raw[p * 4u + 1u] = (byte)Q_clip(rv, 13, 255);
                mr_raw[p * 4u + 2u] = (byte)Q_clip(mv, 0, 255);
                mr_raw[p * 4u + 3u] = 255;
            }
            orm_upload = mr_raw;
            orm_w = mw;
            orm_h = mh;
            flags |= R_MAT_FLAG_HAS_ORM;
        }
    }
    if (!orm_upload) {
        orm_w = 1;
        orm_h = 1;
        orm_upload = (byte *)malloc(4u);
        if (orm_upload) {
            orm_upload[0] = 255;
            orm_upload[1] = (byte)Q_clip((int)(r * 255.0f + 0.5f), 13, 255);
            orm_upload[2] = (byte)Q_clip((int)(m * 255.0f + 0.5f), 0, 255);
            orm_upload[3] = 255;
            flags |= R_MAT_FLAG_HAS_ORM;
        }
    }

    if (orm_upload && orm_w > 0 && orm_h > 0) {
        uint32_t mask4 = 8u | 2u | (image->pbr_normal_view ? 1u : 0u);
        r_pbr_ext_mat_gpu_t ext_entry;
        memset(&ext_entry, 0, sizeof(ext_entry));
        ext_entry.p0[0] = R_PBR_IorToF0(1.5f);
        ext_entry.p0[3] = 0.12f;
        ext_entry.p1[0] = 1.0f; ext_entry.p1[1] = 0.35f; ext_entry.p1[2] = 0.22f; ext_entry.p1[3] = 1.0f;
        ext_entry.p2[0] = (float)mask4;
        byte packed_a = R_Material_AllocExtSlot(&ext_entry);
        const size_t cnt = (size_t)orm_w * (size_t)orm_h;
        for (size_t p = 0; p < cnt; ++p) {
            orm_upload[p * 4u + 3u] = packed_a;
        }
        if (VK_PBR_UploadImage2D(orm_upload, orm_w, orm_h, VK_FORMAT_R8G8B8A8_UNORM, 4u,
                                 (orm_w > 1 || orm_h > 1),
                                 &image->pbr_orm_image, &image->pbr_orm_memory, &image->pbr_orm_view)) {
            if (orm_w > 1 || orm_h > 1) {
                vram += (uint32_t)((size_t)orm_w * (size_t)orm_h * 4u * 4u / 3u);
            }
        }
        free(orm_upload);
    }

    image->pbr_flags = flags;
    image->pbr_vram_bytes = vram;
    image->pbr_built_mode = mode;

    if (image->descriptor_set && (image->pbr_normal_view || image->pbr_orm_view)) {
        if (!image->freshly_created) {
            VK_UI_WaitGpuIdleOnce(&gpu_synced);
        }
        VK_UI_UpdateDescriptorSet(image);
    }
    if (mat) {
        mat->flags = flags;
        mat->pbr_vram_bytes = vram;
        if (image->pbr_normal_view) mat->normal_handle = handle;
        if (image->pbr_orm_view)    mat->orm_handle    = handle;
    }
}

void VK_UI_ApplyAuthoredPbr(qhandle_t handle, float roughness, float metallic,
                            const char *normal_path, const char *mr_path)
{
    VK_UI_ApplyAuthoredPbrEx(handle, roughness, metallic, 1.0f,
                             normal_path, NULL, 0, NULL,
                             mr_path, NULL, 0, NULL);
}

void VK_UI_EnsureAllActiveMaterialsPbr(void)
{
    if (!vk_ui.initialized || !vk_ui.images || !R_Material_IsActive()) {
        return;
    }
    const int mode = R_Material_GetMode();
    bool gpu_synced = false;
    VK_PBR_BeginUploadBatch();
    for (uint32_t i = 1; i < vk_ui.image_capacity; ++i) {
        vk_ui_image_t *img = &vk_ui.images[i];
        if (!img->in_use || img->internal_glowmap || !img->view) {
            continue;
        }
        if (img->type != IT_WALL && img->type != IT_SKIN) {
            continue;
        }
        if (img->pbr_built_mode != mode) {
            VK_UI_EnsureImagePbrSynced((qhandle_t)i, NULL, 0, 0, 0, 0, &gpu_synced);
        }
    }
    VK_PBR_FlushUploadBatch();
}

qhandle_t VK_UI_RegisterRawImageRGBA16F(const char *name, int width, int height,
                                        const uint16_t *pic_rgba16f,
                                        imagetype_t type, imageflags_t flags)
{
    if (!vk_ui.initialized || width <= 0 || height <= 0 || !pic_rgba16f) {
        return 0;
    }

    VK_UI_EnsureDefaultImages();

    const char *resolved_name = name ? name : "**raw_hdr**";
    vk_ui_image_t *existing = VK_UI_FindImageByName(resolved_name, type);
    if (existing) {
        bool format_recreated = false;
        if (VK_UI_ImageFormat(existing) != VK_FORMAT_R16G16B16A16_SFLOAT) {
            VK_Debug_RecordWaitIdle(true);
            vkDeviceWaitIdle(vk_ui.ctx->device);
            VK_UI_DestroyImageResources(existing);
            existing->format = VK_FORMAT_R16G16B16A16_SFLOAT;
            existing->bytes_per_pixel = 8u;
            format_recreated = true;
        }
        if (!VK_UI_SetImagePixels(existing, width, height, (const byte *)pic_rgba16f)) {
            if (format_recreated) {
                qhandle_t h = (qhandle_t)(existing - vk_ui.images);
                VK_UI_NameTableRemove(h, existing->name, existing->type);
                VK_UI_DestroyImageResources(existing);
                memset(existing, 0, sizeof(*existing));
            }
            return 0;
        }
        existing->flags = flags | IF_OPAQUE;
        existing->last_reg_seq = vk_ui.registration_sequence;
        existing->transparent = false;
        return (qhandle_t)(existing - vk_ui.images);
    }

    qhandle_t handle = 0;
    vk_ui_image_t *image = VK_UI_AllocImageSlot(&handle);
    if (!image) {
        return 0;
    }

    memset(image, 0, sizeof(*image));
    image->in_use = true;
    image->type = type;
    image->flags = flags | IF_OPAQUE;
    image->width = width;
    image->height = height;
    image->logical_width = width;
    image->logical_height = height;
    image->format = VK_FORMAT_R16G16B16A16_SFLOAT;
    image->bytes_per_pixel = 8u;
    image->transparent = false;
    Q_strlcpy(image->name, resolved_name, sizeof(image->name));

    if (!VK_UI_SetImagePixels(image, width, height, (const byte *)pic_rgba16f)) {
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }

    image->freshly_created = true;
    image->last_reg_seq = vk_ui.registration_sequence;
    image->fs_generation = R_TexLru_GetFsGeneration();
    VK_UI_NameTableInsert(handle);
    return handle;
}

qhandle_t VK_UI_RegisterLightmapAtlas(const char *name, int width, int height,
                                      const void *pixels, bool is_rgba16f,
                                      bool request_storage, bool nearest_filter)
{
    if (!vk_ui.initialized || width <= 0 || height <= 0 || !pixels) {
        return 0;
    }

    VK_UI_EnsureDefaultImages();

    const char *resolved_name = name ? name : "**lightmap**";
    const VkFormat target_fmt = is_rgba16f ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    const uint32_t target_bpp = is_rgba16f ? 8u : 4u;
    const bool want_storage = request_storage && VK_UI_SupportsStorageFormat(target_fmt);
    const imageflags_t filter_flag = nearest_filter ? IF_NEAREST : IF_LINEAR;
    const imageflags_t target_flags = IF_REPEAT | IF_OPAQUE | filter_flag;

    vk_ui_image_t *existing = VK_UI_FindImageByName(resolved_name, IT_SPRITE);
    if (existing) {
        bool format_recreated = false;
        const bool filter_changed =
            ((existing->flags & (IF_NEAREST | IF_LINEAR)) != filter_flag);
        if (VK_UI_ImageFormat(existing) != target_fmt || existing->storage_image != want_storage) {
            VK_Debug_RecordWaitIdle(true);
            vkDeviceWaitIdle(vk_ui.ctx->device);
            VK_UI_DestroyImageResources(existing);
            existing->format = target_fmt;
            existing->bytes_per_pixel = target_bpp;
            existing->storage_image = want_storage;
            format_recreated = true;
        }
        existing->flags = target_flags;
        if (!VK_UI_SetImagePixels(existing, width, height, (const byte *)pixels)) {
            if (format_recreated) {
                qhandle_t h = (qhandle_t)(existing - vk_ui.images);
                VK_UI_NameTableRemove(h, existing->name, existing->type);
                VK_UI_DestroyImageResources(existing);
                memset(existing, 0, sizeof(*existing));
            }
            return 0;
        }
        if (filter_changed && !format_recreated && existing->descriptor_set) {
            VK_UI_UpdateDescriptorSet(existing);
        }
        existing->last_reg_seq = vk_ui.registration_sequence;
        existing->transparent = false;
        return (qhandle_t)(existing - vk_ui.images);
    }

    qhandle_t handle = 0;
    vk_ui_image_t *image = VK_UI_AllocImageSlot(&handle);
    if (!image) {
        return 0;
    }

    memset(image, 0, sizeof(*image));
    image->in_use = true;
    image->freshly_created = true;
    image->storage_image = want_storage;
    image->last_reg_seq = vk_ui.registration_sequence;
    image->fs_generation = R_TexLru_GetFsGeneration();
    image->type = IT_SPRITE;
    image->flags = target_flags;
    image->width = width;
    image->height = height;
    image->logical_width = width;
    image->logical_height = height;
    image->format = target_fmt;
    image->bytes_per_pixel = target_bpp;
    image->transparent = false;
    Q_strlcpy(image->name, resolved_name, sizeof(image->name));

    if (!VK_UI_SetImagePixels(image, width, height, (const byte *)pixels)) {
        VK_UI_DestroyImageResources(image);
        memset(image, 0, sizeof(*image));
        return 0;
    }

    VK_UI_NameTableInsert(handle);
    return handle;
}

bool VK_UI_ImageHasStorageUsage(qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    return image ? image->storage_image : false;
}

VkFormat VK_UI_GetImageFormat(qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    return image ? VK_UI_ImageFormat(image) : VK_FORMAT_UNDEFINED;
}

void VK_UI_AttachGlowmapPath(qhandle_t base_handle, const char *glow_path)
{
    vk_ui_image_t *base = VK_UI_ImageForHandle(base_handle);
    if (!base || base->internal_glowmap || base->glow_image ||
        !glow_path || !glow_path[0] ||
        !vk_r_glowmaps || !vk_r_glowmaps->integer ||
        base->type == IT_PIC || base->type == IT_FONT) {
        return;
    }

    qhandle_t glow_handle = VK_UI_RegisterImage(glow_path, base->type,
                                                (base->flags & IF_REPEAT) | IF_KEEP_EXTENSION | IF_OPTIONAL);
    if (!glow_handle || glow_handle == base_handle) {
        return;
    }

    base = VK_UI_ImageForHandle(base_handle);
    if (!base) {
        return;
    }
    base->glow_image = glow_handle;
    if (!base->freshly_created) {
        VK_Debug_RecordWaitIdle(true);
        vkDeviceWaitIdle(vk_ui.ctx->device);
    }
    VK_UI_UpdateDescriptorSet(base);
}

void VK_UI_AttachRawGlowmap(qhandle_t base_handle, int width, int height, const byte *glow_rgba)
{
    vk_ui_image_t *base = VK_UI_ImageForHandle(base_handle);
    if (!base || base->internal_glowmap || base->glow_image ||
        !glow_rgba || width <= 0 || height <= 0 ||
        !vk_r_glowmaps || !vk_r_glowmaps->integer ||
        (base->type != IT_WALL && base->type != IT_SKIN)) {
        return;
    }

    char glow_name[MAX_QPATH];
    Q_snprintf(glow_name, sizeof(glow_name), "%s_q1glow", base->name);

    const imagetype_t type = base->type;
    const imageflags_t flags = base->flags | IF_TURBULENT;
    qhandle_t glow_handle = VK_UI_CreateImage(glow_name, type, flags, width, height, glow_rgba);
    if (!glow_handle) {
        return;
    }

    vk_ui_image_t *glow = VK_UI_ImageForHandle(glow_handle);
    base = VK_UI_ImageForHandle(base_handle);
    if (!base || !glow) {
        return;
    }

    glow->internal_glowmap = true;
    base->glow_image = glow_handle;
    if (!base->freshly_created) {
        VK_Debug_RecordWaitIdle(true);
        vkDeviceWaitIdle(vk_ui.ctx->device);
    }
    VK_UI_UpdateDescriptorSet(base);
}

void VK_UI_AttachLightmapCompanion(qhandle_t base_handle, int width, int height, const byte *rgba)
{
    vk_ui_image_t *base = VK_UI_ImageForHandle(base_handle);
    if (!base || base->internal_glowmap || !rgba || width <= 0 || height <= 0 ||
        (base->type != IT_SPRITE && base->type != IT_PIC)) {
        return;
    }

    if (base->glow_image) {
        vk_ui_image_t *existing = VK_UI_ImageForHandle(base->glow_image);
        if (existing && existing->in_use) {
            if (!VK_UI_SetImagePixels(existing, width, height, rgba)) {
                return;
            }
            base = VK_UI_ImageForHandle(base_handle);
            if (!base) {
                return;
            }
            if (!base->freshly_created) {
                VK_Debug_RecordWaitIdle(true);
                vkDeviceWaitIdle(vk_ui.ctx->device);
            }
            VK_UI_UpdateDescriptorSet(base);
            return;
        }
        base->glow_image = 0;
    }

    char comp_name[MAX_QPATH];
    Q_snprintf(comp_name, sizeof(comp_name), "%s_deluxe", base->name);

    // Deluxemaps store linear tangent-space XYZ vectors (never sRGB).
    // IT_PIC with IF_REPEAT | IF_LINEAR | IF_SPECIAL selects R8G8B8A8_UNORM without picmip/gamma.
    const imageflags_t flags = IF_REPEAT | IF_LINEAR | IF_SPECIAL | IF_OPAQUE;
    qhandle_t comp_handle = VK_UI_CreateImage(comp_name, IT_PIC, flags, width, height, rgba);
    if (!comp_handle) {
        return;
    }

    vk_ui_image_t *comp = VK_UI_ImageForHandle(comp_handle);
    base = VK_UI_ImageForHandle(base_handle);
    if (!base || !comp) {
        return;
    }

    comp->internal_glowmap = true;
    base->glow_image = comp_handle;
    if (!base->freshly_created) {
        VK_Debug_RecordWaitIdle(true);
        vkDeviceWaitIdle(vk_ui.ctx->device);
    }
    VK_UI_UpdateDescriptorSet(base);
}

void VK_UI_UnregisterImage(qhandle_t handle)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
    if (!image) {
        return;
    }

    // Glow images are private companions. Their base image owns their
    // descriptor reference and lifetime, so an accidental external release
    // cannot leave a material descriptor pointing at a destroyed view.
    if (image->internal_glowmap) {
        return;
    }

    if (handle == vk_ui.white_image || handle == vk_ui.missing_image) {
        return;
    }

    if (handle == vk_ui.raw_image) {
        vk_ui.raw_image = 0;
    }

    const qhandle_t glow_handle = image->glow_image;
    image->glow_image = 0;
    VK_UI_DrainMipStreamingForHandle(handle);
    VK_UI_NameTableRemove(handle, image->name, image->type);
    R_MipStream_UnregisterTexture(handle);
    VK_UI_DestroyImageResources(image);
    memset(image, 0, sizeof(*image));

    vk_ui_image_t *glow = VK_UI_ImageForHandle(glow_handle);
    if (glow && glow->internal_glowmap) {
        VK_UI_NameTableRemove(glow_handle, glow->name, glow->type);
        VK_UI_DestroyImageResources(glow);
        memset(glow, 0, sizeof(*glow));
    }
}

uint32_t VK_UI_GetActiveImageCount(void)
{
    if (!vk_ui.initialized || !vk_ui.images) {
        return 0;
    }
    uint32_t count = 0;
    for (uint32_t i = 1; i < vk_ui.image_capacity; i++) {
        if (vk_ui.images[i].in_use) {
            count++;
        }
    }
    return count;
}

bool VK_UI_GetPicSize(int *w, int *h, qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image) {
        if (w) {
            *w = 0;
        }
        if (h) {
            *h = 0;
        }
        return false;
    }

    if (w) {
        *w = image->logical_width > 0 ? image->logical_width : image->width;
    }

    if (h) {
        *h = image->logical_height > 0 ? image->logical_height : image->height;
    }

    return image->transparent;
}

bool VK_UI_GetUploadSize(int *w, int *h, qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image) {
        if (w) {
            *w = 0;
        }
        if (h) {
            *h = 0;
        }
        return false;
    }

    if (w) {
        *w = image->width;
    }

    if (h) {
        *h = image->height;
    }

    return image->transparent;
}

bool VK_UI_IsImageTransparent(qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image) {
        return false;
    }

    return image->transparent;
}

imageflags_t VK_UI_GetImageFlags(qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    return image ? image->flags : IF_NONE;
}

VkDescriptorSetLayout VK_UI_GetDescriptorSetLayout(void)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }

    return vk_ui.descriptor_set_layout;
}

VkDescriptorSet VK_UI_GetDescriptorSetForImage(qhandle_t pic)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }

    VK_UI_EnsureDefaultImages();
    VK_UI_ResolvePic(&pic);

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image) {
        return VK_NULL_HANDLE;
    }
    image->freshly_created = false;

    return image->descriptor_set;
}

VkImageView VK_UI_GetImageView(qhandle_t pic)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    return image ? image->view : VK_NULL_HANDLE;
}

VkImage VK_UI_GetImage(qhandle_t pic)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    return image ? image->image : VK_NULL_HANDLE;
}

uint32_t VK_UI_GetSamplerGeneration(void)
{
    return vk_ui.sampler_generation;
}

static VkSampler VK_UI_SamplerForImage(const vk_ui_image_t *image)
{
    if (!image) {
        return vk_ui.sampler_repeat;
    }
    if (image->type == IT_WALL || image->type == IT_SKIN) {
        return vk_ui.sampler_material_repeat;
    }
    const bool repeat = (image->flags & IF_REPEAT) != 0;
    const bool nearest = (image->flags & IF_NEAREST) != 0;
    return nearest
        ? (repeat ? vk_ui.sampler_nearest_repeat : vk_ui.sampler_nearest_clamp)
        : (repeat ? vk_ui.sampler_repeat : vk_ui.sampler_clamp);
}

bool VK_UI_GetMaterialImageInfos(qhandle_t pic,
                                 VkDescriptorImageInfo *out_diffuse,
                                 VkDescriptorImageInfo *out_glow)
{
    if (!vk_ui.initialized || !out_diffuse) {
        return false;
    }
    VK_UI_EnsureDefaultImages();
    VK_UI_ResolvePic(&pic);

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || !image->view) {
        return false;
    }
    image->freshly_created = false;

    out_diffuse->sampler = VK_UI_SamplerForImage(image);
    out_diffuse->imageView = image->view;
    out_diffuse->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    if (out_glow) {
        vk_ui_image_t *glow = VK_UI_ImageForHandle(image->glow_image);
        if (glow && glow->view) {
            out_glow->sampler = VK_UI_SamplerForImage(glow);
            out_glow->imageView = glow->view;
            out_glow->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        } else {
            vk_ui_image_t *white = VK_UI_ImageForHandle(vk_ui.white_image);
            out_glow->sampler = white ? VK_UI_SamplerForImage(white) : out_diffuse->sampler;
            out_glow->imageView = (white && white->view) ? white->view : image->view;
            out_glow->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    return true;
}

bool VK_UI_HasGlowmap(qhandle_t pic)
{
    if (!vk_ui.initialized) {
        return false;
    }

    vk_ui_image_t *base = VK_UI_ImageForHandle(pic);
    vk_ui_image_t *glow = base ? VK_UI_ImageForHandle(base->glow_image) : NULL;
    return glow && glow->descriptor_set;
}

bool VK_UI_GetRtImageInfo(qhandle_t pic, vk_ui_rt_image_info_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!vk_ui.initialized) {
        return false;
    }
    VK_UI_EnsureDefaultImages();
    VK_UI_ResolvePic(&pic);

    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || !image->view) {
        return false;
    }
    image->freshly_created = false;

    out->albedo_view = image->view;
    out->albedo_sampler = VK_UI_SamplerForImage(image);
    out->normal_view = image->pbr_normal_view;
    out->orm_view = image->pbr_orm_view;
    out->format = image->format;
    out->pbr_flags = image->pbr_flags;
    out->transparent = image->transparent;
    out->name = image->name;

    vk_ui_image_t *glow = VK_UI_ImageForHandle(image->glow_image);
    if (glow && glow->view) {
        out->glow_view = glow->view;
        out->has_glowmap = true;
    }
    return true;
}

VkImageView VK_UI_GetWhiteImageView(void)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }
    VK_UI_EnsureDefaultImages();
    vk_ui_image_t *white = VK_UI_ImageForHandle(vk_ui.white_image);
    return white ? white->view : VK_NULL_HANDLE;
}

VkSampler VK_UI_GetMaterialRepeatSampler(void)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }
    return vk_ui.sampler_material_repeat ? vk_ui.sampler_material_repeat : vk_ui.sampler_repeat;
}

VkSampler VK_UI_GetLinearClampSampler(void)
{
    if (!vk_ui.initialized) {
        return VK_NULL_HANDLE;
    }
    return vk_ui.sampler_clamp;
}

bool VK_UI_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
    if (!image || !pic || width <= 0 || height <= 0) {
        return false;
    }

    size_t pixels;
    if (!VK_UI_TexturePixelCount(width, height, &pixels)) {
        Com_SetLastError("Vulkan UI: image transparency size overflow");
        return false;
    }

    if (!VK_UI_SetImagePixels(image, width, height, pic)) {
        return false;
    }

    image->transparent = VK_UI_ImageHasTransparency(pic, pixels);
    if (image->transparent) {
        image->flags |= IF_TRANSPARENT;
        image->flags &= ~IF_OPAQUE;
    } else {
        image->flags |= IF_OPAQUE;
        image->flags &= ~IF_TRANSPARENT;
    }

    return true;
}

bool VK_UI_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width,
                                  int height, const byte *pic) {
  vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
  if (!image || !image->image || !image->view || !pic || width <= 0 ||
      height <= 0) {
    return false;
  }

  // A partial level-zero rewrite cannot preserve the derived material
  // levels. Dynamic callers use single-level pictures/raw images; require a
  // complete update for a registered wall or skin instead of sampling stale
  // mip data after the edit.
  if (image->mip_levels > 1) {
    Com_SetLastError(
        "Vulkan UI: material sub-rect update requires a full image upload");
    return false;
  }

  if (image->width <= 0 || image->height <= 0 || x < 0 || y < 0 ||
      width > image->width || height > image->height ||
      x > image->width - width || y > image->height - height) {
    Com_SetLastError("Vulkan UI: sub-rect update out of bounds");
    return false;
  }

  if (vk_ui.frame_upload_open &&
      VK_UI_QueueImageSubRectUpload(image, x, y, width, height, pic, 0)) {
    return true;
  }

  return VK_UI_UploadImageDataSubRect(image, x, y, width, height, pic,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

bool VK_UI_UpdateImageRGBASubRectRows(qhandle_t handle, int x, int y,
                                      int width, int height,
                                      const byte *atlas_rgba,
                                      int atlas_stride_pixels) {
  vk_ui_image_t *image = VK_UI_ImageForHandle(handle);
  if (!image || !image->image || !image->view || !atlas_rgba || width <= 0 ||
      height <= 0 || atlas_stride_pixels < x + width) {
    return false;
  }

  if (image->mip_levels > 1) {
    Com_SetLastError(
        "Vulkan UI: material sub-rect update requires a full image upload");
    return false;
  }

  if (image->width <= 0 || image->height <= 0 || x < 0 || y < 0 ||
      width > image->width || height > image->height ||
      x > image->width - width || y > image->height - height) {
    Com_SetLastError("Vulkan UI: sub-rect update out of bounds");
    return false;
  }

  if (vk_ui.frame_upload_open &&
      VK_UI_QueueImageSubRectUpload(image, x, y, width, height, atlas_rgba,
                                    atlas_stride_pixels)) {
    return true;
  }

  const size_t bpp = VK_UI_ImageBytesPerPixel(image);
  size_t bytes = 0;
  size_t row_bytes = 0;
  if (!VK_UI_TextureByteSize(width, height, bpp, &bytes) ||
      !VK_UI_TextureByteSize(width, 1, bpp, &row_bytes)) {
    Com_SetLastError("Vulkan UI: sub-rect upload size overflow");
    return false;
  }

  byte *rect_rgba = malloc(bytes);
  if (!rect_rgba) {
    Com_SetLastError("Vulkan UI: out of memory for sub-rect upload");
    return false;
  }
  for (int row = 0; row < height; ++row) {
    const byte *src = atlas_rgba +
        (((size_t)(y + row) * (size_t)atlas_stride_pixels + (size_t)x) * bpp);
    memcpy(rect_rgba + (size_t)row * row_bytes, src, row_bytes);
  }

  bool ok = VK_UI_UploadImageDataSubRect(
      image, x, y, width, height, rect_rgba,
      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  free(rect_rgba);
  return ok;
}

void VK_UI_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic) {
  if (!pic || pic_w <= 0 || pic_h <= 0) {
    return;
  }

  if (vk_ui.raw_image) {
    if (VK_UI_UpdateImageRGBA(vk_ui.raw_image, pic_w, pic_h,
                              (const byte *)pic)) {
      return;
    }

    if (vk_ui.ctx && vk_ui.ctx->device) {
      VK_Debug_RecordWaitIdle(true);
      vkDeviceWaitIdle(vk_ui.ctx->device);
    }
    VK_UI_UnregisterImage(vk_ui.raw_image);
    vk_ui.raw_image = 0;
  }

  vk_ui.raw_image = VK_UI_RegisterRawImage("**rawpic**", pic_w, pic_h,
                                           (byte *)pic, IT_PIC, IF_NONE);
}

void VK_UI_DrawStretchRaw(int x, int y, int w, int h)
{
    if (!vk_ui.raw_image) {
        return;
    }

    VK_UI_DrawStretchPic(x, y, w, h, COLOR_WHITE, vk_ui.raw_image);
}

void VK_UI_DrawPic(int x, int y, color_t color, qhandle_t pic)
{
    int w = 0;
    int h = 0;
    VK_UI_GetPicSize(&w, &h, pic);
    if (w <= 0 || h <= 0) {
        return;
    }

    VK_UI_DrawStretchPic(x, y, w, h, color, pic);
}

void VK_UI_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    VK_UI_DrawStretchSubPic(x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, color, pic);
}

void VK_UI_DrawStretchSubPic(int x, int y, int w, int h,
                             float s1, float t1, float s2, float t2,
                             color_t color, qhandle_t pic)
{
    VK_UI_EnqueueQuad((float)x, (float)y, (float)w, (float)h,
                      s1, t1, s2, t2,
                      color, pic);
}

void VK_UI_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle,
                                int pivot_x, int pivot_y, qhandle_t pic)
{
    VK_UI_EnqueueRotatedQuad((float)x, (float)y, (float)w, (float)h,
                             0.0f, 0.0f, 1.0f, 1.0f,
                             angle,
                             (float)pivot_x, (float)pivot_y,
                             color, pic);
}

void VK_UI_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic)
{
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || w <= 0 || h <= 0 || image->width <= 0 || image->height <= 0) {
        return;
    }

    float aspect = (float)image->width / (float)image->height;

    float scale_w = (float)w;
    float scale_h = (float)h * aspect;
    float scale = max(scale_w, scale_h);

    float s = (1.0f - scale_w / scale) * 0.5f;
    float t = (1.0f - scale_h / scale) * 0.5f;

    VK_UI_DrawStretchSubPic(x, y, w, h, s, t, 1.0f - s, 1.0f - t, color, pic);
}

void VK_UI_TileClear(int x, int y, int w, int h, qhandle_t pic)
{
    const float div64 = 1.0f / 64.0f;

    VK_UI_DrawStretchSubPic(x, y, w, h,
                            x * div64,
                            y * div64,
                            (x + w) * div64,
                            (y + h) * div64,
                            COLOR_WHITE,
                            pic);
}

void VK_UI_DrawFill32(int x, int y, int w, int h, color_t color)
{
    if (!w || !h) {
        return;
    }

    VK_UI_DrawStretchPic(x, y, w, h, color, vk_ui.white_image);
}

void VK_UI_DrawFill8(int x, int y, int w, int h, int c)
{
    if (!w || !h) {
        return;
    }

    VK_UI_DrawFill32(x, y, w, h, COLOR_U32(d_8to24table[c & 0xff]));
}

static inline void VK_UI_TransformPoint(float x, float y, float tx, float ty,
                                        const float *m, float *ox, float *oy)
{
    float lx = x + tx;
    float ly = y + ty;
    if (!m) {
        *ox = lx;
        *oy = ly;
        return;
    }
    float px = m[0] * lx + m[4] * ly + m[12];
    float py = m[1] * lx + m[5] * ly + m[13];
    float pw = m[3] * lx + m[7] * ly + m[15];
    if (pw != 0.0f && pw != 1.0f) {
        float inv_w = 1.0f / pw;
        px *= inv_w;
        py *= inv_w;
    }
    *ox = px;
    *oy = py;
}

r_ui_geom_t VK_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                  const uint32_t *indices, uint32_t num_indices)
{
    r_ui_geom_t out = { 0 };
    if (!vk_ui.initialized || !verts || !indices || !num_verts || !num_indices || (num_indices % 3) != 0)
        return out;

    uint32_t slot_idx = vk_ui.geom_free_head;
    if (slot_idx) {
        vk_ui.geom_free_head = vk_ui.geoms[slot_idx].next_free;
        vk_ui.geoms[slot_idx].next_free = 0;
    } else {
        uint32_t old_cap = vk_ui.geom_capacity;
        uint32_t new_cap = old_cap ? old_cap * 2u : 256u;
        vk_ui_geom_slot_t *grown = realloc(vk_ui.geoms, new_cap * sizeof(*grown));
        if (!grown)
            return out;
        memset(grown + old_cap, 0, (new_cap - old_cap) * sizeof(*grown));
        uint32_t first_new = old_cap ? old_cap : 1u;
        for (uint32_t i = first_new + 1u; i < new_cap; ++i) {
            grown[i].next_free = (i + 1u < new_cap) ? (i + 1u) : 0u;
        }
        vk_ui.geom_free_head = (first_new + 1u < new_cap) ? (first_new + 1u) : 0u;
        slot_idx = first_new;
        vk_ui.geoms = grown;
        vk_ui.geom_capacity = new_cap;
    }

    r_ui_vertex_t *vcopy = malloc((size_t)num_verts * sizeof(*vcopy));
    uint32_t *icopy = malloc((size_t)num_indices * sizeof(*icopy));
    if (!vcopy || !icopy) {
        free(vcopy);
        free(icopy);
        vk_ui.geoms[slot_idx].next_free = vk_ui.geom_free_head;
        vk_ui.geom_free_head = slot_idx;
        return out;
    }
    memcpy(vcopy, verts, (size_t)num_verts * sizeof(*vcopy));
    memcpy(icopy, indices, (size_t)num_indices * sizeof(*icopy));

    vk_ui.geoms[slot_idx].in_use = true;
    vk_ui.geoms[slot_idx].verts = vcopy;
    vk_ui.geoms[slot_idx].num_verts = num_verts;
    vk_ui.geoms[slot_idx].indices = icopy;
    vk_ui.geoms[slot_idx].num_indices = num_indices;
    out.handle = slot_idx;
    return out;
}

void VK_UI_ReleaseGeometry(r_ui_geom_t geom)
{
    if (!geom.handle || geom.handle >= vk_ui.geom_capacity)
        return;
    vk_ui_geom_slot_t *slot = &vk_ui.geoms[geom.handle];
    if (!slot->in_use)
        return;
    free(slot->verts);
    free(slot->indices);
    memset(slot, 0, sizeof(*slot));
    slot->next_free = vk_ui.geom_free_head;
    vk_ui.geom_free_head = geom.handle;
}

void VK_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                        const uint32_t *indices, uint32_t num_indices,
                        float tx, float ty, const float *transform_4x4,
                        qhandle_t texture, r_ui_blend_t blend,
                        const clipRect_t *scissor_px)
{
    if (!vk_ui.initialized || !verts || !indices || !num_verts || !num_indices || (num_indices % 3) != 0)
        return;

    VkRect2D scissor;
    if (scissor_px) {
        int left = max(0, scissor_px->left);
        int top = max(0, scissor_px->top);
        int right = min(r_config.width, scissor_px->right);
        int bottom = min(r_config.height, scissor_px->bottom);
        if (right <= left || bottom <= top)
            return;
        const int cx = R_CropActive() ? max(0, r_config.crop_x) : 0;
        const int cy = R_CropActive() ? max(0, r_config.crop_y) : 0;
        scissor.offset.x = cx + left;
        scissor.offset.y = cy + top;
        scissor.extent.width = (uint32_t)(right - left);
        scissor.extent.height = (uint32_t)(bottom - top);
    } else {
        scissor = VK_UI_DefaultScissor();
    }
    if (scissor.extent.width == 0 || scissor.extent.height == 0)
        return;

    VK_UI_EnsureDefaultImages();
    qhandle_t pic = texture;
    VK_UI_ResolvePic(&pic);
    vk_ui_image_t *image = VK_UI_ImageForHandle(pic);
    if (!image || !image->descriptor_set)
        return;

    uint32_t needed_vertices = 0;
    uint32_t needed_indices = 0;
    uint32_t needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.vertex_count, num_verts, &needed_vertices, "vertex") ||
        !VK_UI_AddCount(vk_ui.index_count, num_indices, &needed_indices, "index") ||
        !VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "draw") ||
        !VK_UI_EnsureDrawCapacity(needed_vertices, needed_indices, needed_draws)) {
        return;
    }

    uint32_t base_vertex = vk_ui.vertex_count;
    uint32_t base_index = vk_ui.index_count;
    float inv_w = r_config.width > 0 ? (2.0f / (float)r_config.width) : 0.0f;
    float inv_h = r_config.height > 0 ? (2.0f / (float)r_config.height) : 0.0f;

    for (uint32_t i = 0; i < num_verts; ++i) {
        float px, py;
        VK_UI_TransformPoint(verts[i].pos[0], verts[i].pos[1], tx, ty,
                             transform_4x4, &px, &py);
        vk_ui.vertices[base_vertex + i] = (vk_ui_vertex_t){
            .pos = { px * inv_w - 1.0f, 1.0f - py * inv_h },
            .uv = { verts[i].uv[0], verts[i].uv[1] },
            .color = verts[i].rgba,
        };
    }

    for (uint32_t i = 0; i < num_indices; ++i) {
        uint32_t idx = indices[i] < num_verts ? indices[i] : 0;
        vk_ui.indices[base_index + i] = base_vertex + idx;
    }

    vk_ui.vertex_count = needed_vertices;
    vk_ui.index_count = needed_indices;

    uint8_t blend_mode = (uint8_t)blend;
    if (vk_ui.draw_count > 0) {
        vk_ui_draw_t *prev = &vk_ui.draws[vk_ui.draw_count - 1];
        if (!prev->mesh3d_cmd_plus1 &&
            !prev->sdf_cmd_plus1 &&
            prev->layer_id == vk_ui.current_layer_id &&
            prev->descriptor_set == image->descriptor_set &&
            prev->blend_mode == blend_mode &&
            prev->scissor.offset.x == scissor.offset.x &&
            prev->scissor.offset.y == scissor.offset.y &&
            prev->scissor.extent.width == scissor.extent.width &&
            prev->scissor.extent.height == scissor.extent.height &&
            prev->first_index + prev->index_count == base_index) {
            prev->index_count += num_indices;
            return;
        }
    }

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    draw->first_index = base_index;
    draw->index_count = num_indices;
    draw->descriptor_set = image->descriptor_set;
    draw->scissor = scissor;
    draw->showtris_first_vertex = 0;
    draw->showtris_vertex_count = 0;
    draw->mesh3d_cmd_plus1 = 0;
    draw->sdf_cmd_plus1 = 0;
    draw->blend_mode = blend_mode;
    draw->layer_id = vk_ui.current_layer_id;
}

void VK_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                          const float *transform_4x4, qhandle_t texture,
                          r_ui_blend_t blend, const clipRect_t *scissor_px)
{
    if (!geom.handle || geom.handle >= vk_ui.geom_capacity)
        return;
    const vk_ui_geom_slot_t *slot = &vk_ui.geoms[geom.handle];
    if (!slot->in_use)
        return;
    VK_UI_DrawGeometry(slot->verts, slot->num_verts,
                       slot->indices, slot->num_indices,
                       tx, ty, transform_4x4, texture, blend, scissor_px);
}

static VkRect2D VK_UI_ScissorFromPx(const clipRect_t *scissor_px, bool apply_crop)
{
    if (!scissor_px) {
        if (!apply_crop) {
            VkRect2D full = {
                .offset = { 0, 0 },
                .extent = { (uint32_t)max(r_config.width, 0), (uint32_t)max(r_config.height, 0) },
            };
            return full;
        }
        return VK_UI_DefaultScissor();
    }
    int left = max(0, scissor_px->left);
    int top = max(0, scissor_px->top);
    int right = min(r_config.width, scissor_px->right);
    int bottom = min(r_config.height, scissor_px->bottom);
    VkRect2D sc = { { 0, 0 }, { 0, 0 } };
    if (right <= left || bottom <= top)
        return sc;
    const int cx = (apply_crop && R_CropActive()) ? max(0, r_config.crop_x) : 0;
    const int cy = (apply_crop && R_CropActive()) ? max(0, r_config.crop_y) : 0;
    sc.offset.x = cx + left;
    sc.offset.y = cy + top;
    sc.extent.width = (uint32_t)(right - left);
    sc.extent.height = (uint32_t)(bottom - top);
    return sc;
}

void VK_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel,
                              const clipRect_t *scissor_px)
{
    if (!vk_ui.initialized || !panel || panel->w <= 0.5f || panel->h <= 0.5f)
        return;

    VkRect2D scissor = VK_UI_ScissorFromPx(scissor_px, vk_ui.current_layer_id == 0);
    if (scissor.extent.width == 0 || scissor.extent.height == 0)
        return;

    if (vk_ui.sdf_cmd_count >= vk_ui.sdf_cmd_capacity) {
        uint32_t new_cap = vk_ui.sdf_cmd_capacity ? vk_ui.sdf_cmd_capacity * 2u : 128u;
        vk_ui_sdf_cmd_t *grown = realloc(vk_ui.sdf_cmds, (size_t)new_cap * sizeof(*grown));
        if (!grown)
            return;
        vk_ui.sdf_cmds = grown;
        vk_ui.sdf_cmd_capacity = new_cap;
    }

    uint32_t needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "sdf draw") ||
        !VK_UI_EnsureDrawCapacity(vk_ui.vertex_count, vk_ui.index_count, needed_draws)) {
        return;
    }

    uint32_t sidx = vk_ui.sdf_cmd_count++;
    vk_ui_sdf_cmd_t *sc = &vk_ui.sdf_cmds[sidx];
    sc->pc.rect[0] = panel->x;
    sc->pc.rect[1] = panel->y;
    sc->pc.rect[2] = panel->w;
    sc->pc.rect[3] = panel->h;
    sc->pc.params[0] = (float)max(r_config.width, 1);
    sc->pc.params[1] = (float)max(r_config.height, 1);
    sc->pc.params[2] = panel->radius;
    sc->pc.params[3] = panel->border_width;
    sc->pc.colors[0] = panel->fill_rgba;
    sc->pc.colors[1] = panel->border_rgba;
    sc->pc.colors[2] = panel->glow_rgba;
    sc->pc.colors[3] = 0u;

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    memset(draw, 0, sizeof(*draw));
    draw->scissor = scissor;
    draw->sdf_cmd_plus1 = sidx + 1u;
    draw->layer_id = vk_ui.current_layer_id;
}

static bool VK_UI_EnsureLayerRenderPassAndPipelines(void)
{
    vk_context_t *ctx = vk_ui.ctx;
    if (!ctx || !ctx->device)
        return false;
    if (vk_ui.layer_render_pass && vk_ui.layer_pipeline && vk_ui.layer_premul_pipeline &&
        vk_ui.layer_add_pipeline && vk_ui.layer_replace_pipeline && vk_ui.layer_sdf_pipeline) {
        return true;
    }

    if (!vk_ui.layer_render_pass) {
        VkAttachmentDescription color_att = {
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkAttachmentReference color_ref = {
            .attachment = 0,
            .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        };
        VkSubpassDescription subpass = {
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color_ref,
        };
        VkSubpassDependency deps[2] = {
            {
                .srcSubpass = VK_SUBPASS_EXTERNAL,
                .dstSubpass = 0,
                .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
            },
            {
                .srcSubpass = 0,
                .dstSubpass = VK_SUBPASS_EXTERNAL,
                .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
            },
        };
        VkRenderPassCreateInfo rp_info = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = 1,
            .pAttachments = &color_att,
            .subpassCount = 1,
            .pSubpasses = &subpass,
            .dependencyCount = q_countof(deps),
            .pDependencies = deps,
        };
        if (!VK_UI_Check(vkCreateRenderPass(ctx->device, &rp_info, NULL, &vk_ui.layer_render_pass),
                         "vkCreateRenderPass(ui layer)")) {
            return false;
        }
    }

    if (!vk_ui.layer_pipeline) {
        VkShaderModule vert_shader = VK_NULL_HANDLE;
        VkShaderModule frag_shader = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo vert_info = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vk_ui2d_vert_spv_size,
            .pCode = vk_ui2d_vert_spv,
        };
        VkShaderModuleCreateInfo frag_info = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vk_ui2d_frag_spv_size,
            .pCode = vk_ui2d_frag_spv,
        };
        if (!VK_UI_Check(vkCreateShaderModule(ctx->device, &vert_info, NULL, &vert_shader),
                         "vkCreateShaderModule(layer vert)") ||
            !VK_UI_Check(vkCreateShaderModule(ctx->device, &frag_info, NULL, &frag_shader),
                         "vkCreateShaderModule(layer frag)")) {
            if (vert_shader) vkDestroyShaderModule(ctx->device, vert_shader, NULL);
            if (frag_shader) vkDestroyShaderModule(ctx->device, frag_shader, NULL);
            return false;
        }

        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert_shader, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag_shader, .pName = "main" },
        };
        VkVertexInputBindingDescription binding_desc = {
            .binding = 0, .stride = sizeof(vk_ui_vertex_t), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
        };
        VkVertexInputAttributeDescription attribs[3] = {
            { .location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(vk_ui_vertex_t, pos) },
            { .location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(vk_ui_vertex_t, uv) },
            { .location = 2, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = offsetof(vk_ui_vertex_t, color) },
        };
        VkPipelineVertexInputStateCreateInfo vi = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding_desc,
            .vertexAttributeDescriptionCount = q_countof(attribs), .pVertexAttributeDescriptions = attribs,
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
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
        };
        VkPipelineMultisampleStateCreateInfo ms = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        };
        VkPipelineColorBlendAttachmentState ba = {
            .blendEnable = VK_TRUE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
        };
        VkPipelineColorBlendStateCreateInfo cb = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &ba,
        };
        VkPipelineDepthStencilStateCreateInfo ds = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthCompareOp = VK_COMPARE_OP_ALWAYS,
        };
        VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = 2, .pDynamicStates = dyn,
        };
        VkGraphicsPipelineCreateInfo pi = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2, .pStages = stages,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia,
            .pViewportState = &vp, .pRasterizationState = &rs,
            .pMultisampleState = &ms, .pDepthStencilState = &ds,
            .pColorBlendState = &cb, .pDynamicState = &dy,
            .layout = vk_ui.pipeline_layout,
            .renderPass = vk_ui.layer_render_pass,
        };
        bool ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1, &pi, NULL, &vk_ui.layer_pipeline),
                              "vkCreateGraphicsPipelines(layer)");
        if (ok) {
            ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1, &pi, NULL, &vk_ui.layer_premul_pipeline),
                             "vkCreateGraphicsPipelines(layer premul)");
        }
        if (ok) {
            ba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1, &pi, NULL, &vk_ui.layer_add_pipeline),
                             "vkCreateGraphicsPipelines(layer add)");
        }
        if (ok) {
            ba.blendEnable = VK_FALSE;
            ok = VK_UI_Check(vkCreateGraphicsPipelines(ctx->device, ctx->pipeline_cache, 1, &pi, NULL, &vk_ui.layer_replace_pipeline),
                             "vkCreateGraphicsPipelines(layer replace)");
        }
        vkDestroyShaderModule(ctx->device, vert_shader, NULL);
        vkDestroyShaderModule(ctx->device, frag_shader, NULL);
        if (!ok)
            return false;
    }

    if (!vk_ui.layer_sdf_pipeline) {
        if (!VK_UI_CreateSdfPipelineForPass(ctx, vk_ui.layer_render_pass,
                                            VK_SAMPLE_COUNT_1_BIT, 1u,
                                            &vk_ui.layer_sdf_pipeline)) {
            return false;
        }
    }
    return true;
}

static bool VK_UI_EnsureLayerTarget(vk_ui_layer_target_t *lt, uint32_t w, uint32_t h)
{
    vk_context_t *ctx = vk_ui.ctx;
    if (!ctx || !ctx->device || !lt || !w || !h)
        return false;
    if (lt->image && lt->view && lt->fb && lt->descriptor_set &&
        lt->width == w && lt->height == h) {
        return true;
    }

    VkDevice dev = ctx->device;
    if (lt->descriptor_set || lt->fb || lt->view || lt->image) {
        (void)VK_WaitForSubmittedFrames(ctx, "UI layer resize");
    }
    if (lt->descriptor_set) VK_UI_DestroyExternalImageDescriptor(&lt->descriptor_set);
    if (lt->fb) { vkDestroyFramebuffer(dev, lt->fb, NULL); lt->fb = VK_NULL_HANDLE; }
    if (lt->view) { vkDestroyImageView(dev, lt->view, NULL); lt->view = VK_NULL_HANDLE; }
    if (lt->image) {
        VkImage img = lt->image;
        vkDestroyImage(dev, img, NULL);
        VK_Alloc_FreeImage(ctx, img);
        lt->image = VK_NULL_HANDLE;
        lt->memory = VK_NULL_HANDLE;
    }

    VkImageCreateInfo ii = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { w, h, 1 },
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (!VK_UI_Check(vkCreateImage(dev, &ii, NULL, &lt->image), "vkCreateImage(ui layer)"))
        return false;
    if (!VK_Alloc_BindImageTracked(ctx, lt->image, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                   &lt->memory, "UI offscreen layer")) {
        vkDestroyImage(dev, lt->image, NULL);
        lt->image = VK_NULL_HANDLE;
        return false;
    }
    VkImageViewCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = lt->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1 },
    };
    if (!VK_UI_Check(vkCreateImageView(dev, &vi, NULL, &lt->view), "vkCreateImageView(ui layer)"))
        return false;
    VkFramebufferCreateInfo fi = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = vk_ui.layer_render_pass,
        .attachmentCount = 1,
        .pAttachments = &lt->view,
        .width = w,
        .height = h,
        .layers = 1,
    };
    if (!VK_UI_Check(vkCreateFramebuffer(dev, &fi, NULL, &lt->fb), "vkCreateFramebuffer(ui layer)"))
        return false;
    lt->descriptor_set = VK_UI_CreateExternalImageDescriptor(lt->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!lt->descriptor_set)
        return false;
    lt->width = w;
    lt->height = h;
    return true;
}

static void VK_UI_RecordOffscreenLayers(VkCommandBuffer cmd)
{
    if (!cmd || !vk_ui.layer_used_mask || !vk_ui.layer_render_pass || !vk_ui.ctx)
        return;

    const uint32_t frame_slot = vk_ui.ctx->frame_count
        ? (vk_ui.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;

    /* Record nested layers in strict post-order (children popped before parents)
     * so any child layer transitions to SHADER_READ_ONLY_OPTIMAL before its
     * parent composites it. */
    uint8_t order[R_UI_MAX_OFFSCREEN_LAYERS];
    uint32_t order_count = 0;
    uint8_t emitted_mask = 0;
    for (uint32_t i = 0; i < vk_ui.layer_record_count && i < R_UI_MAX_OFFSCREEN_LAYERS; ++i) {
        uint8_t lid = vk_ui.layer_record_order[i];
        if (lid >= 1u && lid <= R_UI_MAX_OFFSCREEN_LAYERS) {
            uint8_t bit = (uint8_t)(1u << (lid - 1u));
            if ((vk_ui.layer_used_mask & bit) && !(emitted_mask & bit)) {
                order[order_count++] = lid;
                emitted_mask |= bit;
            }
        }
    }
    for (int s = vk_ui.layer_sp - 1; s >= 0 && order_count < R_UI_MAX_OFFSCREEN_LAYERS; --s) {
        uint8_t lid = vk_ui.layer_stack[s];
        if (lid >= 1u && lid <= R_UI_MAX_OFFSCREEN_LAYERS) {
            uint8_t bit = (uint8_t)(1u << (lid - 1u));
            if ((vk_ui.layer_used_mask & bit) && !(emitted_mask & bit)) {
                order[order_count++] = lid;
                emitted_mask |= bit;
            }
        }
    }
    for (uint32_t i = 0; i < R_UI_MAX_OFFSCREEN_LAYERS && order_count < R_UI_MAX_OFFSCREEN_LAYERS; ++i) {
        uint8_t bit = (uint8_t)(1u << i);
        if ((vk_ui.layer_used_mask & bit) && !(emitted_mask & bit)) {
            order[order_count++] = (uint8_t)(i + 1u);
            emitted_mask |= bit;
        }
    }

    for (uint32_t oi = 0; oi < order_count; ++oi) {
        const uint32_t slot_idx = (uint32_t)(order[oi] - 1u);
        vk_ui_layer_target_t *lt = &vk_ui.layers[frame_slot][slot_idx];
        if (!lt->fb || !lt->width || !lt->height)
            continue;
        VkClearValue clear = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 0.0f } } };
        VkRenderPassBeginInfo rp_begin = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = vk_ui.layer_render_pass,
            .framebuffer = lt->fb,
            .renderArea = { { 0, 0 }, { lt->width, lt->height } },
            .clearValueCount = 1,
            .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);
        VkExtent2D ext = { lt->width, lt->height };
        VK_UI_RecordWithPipelines(cmd, &ext, false, order[oi], 0u, vk_ui.draw_count,
                                  vk_ui.layer_pipeline, vk_ui.layer_premul_pipeline,
                                  vk_ui.layer_add_pipeline, vk_ui.layer_replace_pipeline,
                                  vk_ui.layer_sdf_pipeline, VK_NULL_HANDLE);
        vkCmdEndRenderPass(cmd);
    }
}

uint32_t VK_UI_PushLayer(const clipRect_t *scissor_px)
{
    (void)scissor_px;
    if (!vk_ui.initialized || !vk_ui.swapchain_ready || !vk_ui.ctx ||
        vk_ui.layer_sp >= R_UI_MAX_OFFSCREEN_LAYERS ||
        vk_ui.layer_alloc_count >= R_UI_MAX_OFFSCREEN_LAYERS) {
        return 0u;
    }

    const uint32_t frame_slot = vk_ui.ctx->frame_count
        ? (vk_ui.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;
    const uint32_t slot_idx = vk_ui.layer_alloc_count;

    const uint32_t w = (uint32_t)max(r_config.width, 1);
    const uint32_t h = (uint32_t)max(r_config.height, 1);
    if (!VK_UI_EnsureLayerRenderPassAndPipelines() ||
        !VK_UI_EnsureLayerTarget(&vk_ui.layers[frame_slot][slot_idx], w, h)) {
        return 0u;
    }

    vk_ui.layer_alloc_count++;
    vk_ui.layers[frame_slot][slot_idx].active = true;
    vk_ui.layer_used_mask |= (uint8_t)(1u << slot_idx);
    vk_ui.layer_stack[vk_ui.layer_sp++] = (uint8_t)(slot_idx + 1u);
    vk_ui.current_layer_id = (uint8_t)(slot_idx + 1u);
    return slot_idx + 1u;
}

void VK_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                          r_ui_blend_t blend, float opacity,
                          const clipRect_t *scissor_px)
{
    if (!vk_ui.initialized || !vk_ui.ctx || !src_layer || src_layer > R_UI_MAX_OFFSCREEN_LAYERS)
        return;
    const uint32_t frame_slot = vk_ui.ctx->frame_count
        ? (vk_ui.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;
    const vk_ui_layer_target_t *src = &vk_ui.layers[frame_slot][src_layer - 1u];
    if (!src->descriptor_set)
        return;

    uint8_t target_layer = 0;
    if (dst_layer && dst_layer <= R_UI_MAX_OFFSCREEN_LAYERS) {
        target_layer = (uint8_t)dst_layer;
    } else if (vk_ui.layer_sp > 1) {
        target_layer = vk_ui.layer_stack[vk_ui.layer_sp - 2];
    }

    VkRect2D scissor = VK_UI_ScissorFromPx(scissor_px, target_layer == 0);
    if (scissor.extent.width == 0 || scissor.extent.height == 0)
        return;

    uint32_t needed_vertices = 0, needed_indices = 0, needed_draws = 0;
    if (!VK_UI_AddCount(vk_ui.vertex_count, 4, &needed_vertices, "layer vertex") ||
        !VK_UI_AddCount(vk_ui.index_count, 6, &needed_indices, "layer index") ||
        !VK_UI_AddCount(vk_ui.draw_count, 1, &needed_draws, "layer draw") ||
        !VK_UI_EnsureDrawCapacity(needed_vertices, needed_indices, needed_draws)) {
        return;
    }

    float op = Q_clipf(opacity, 0.0f, 1.0f);
    uint8_t a8 = (uint8_t)(op * 255.0f + 0.5f);
    uint32_t rgba = COLOR_RGBA(a8, a8, a8, a8).u32;

    uint32_t bv = vk_ui.vertex_count;
    uint32_t bi = vk_ui.index_count;
    vk_ui.vertices[bv + 0] = (vk_ui_vertex_t){ .pos = { -1.0f,  1.0f }, .uv = { 0.0f, 0.0f }, .color = rgba };
    vk_ui.vertices[bv + 1] = (vk_ui_vertex_t){ .pos = {  1.0f,  1.0f }, .uv = { 1.0f, 0.0f }, .color = rgba };
    vk_ui.vertices[bv + 2] = (vk_ui_vertex_t){ .pos = {  1.0f, -1.0f }, .uv = { 1.0f, 1.0f }, .color = rgba };
    vk_ui.vertices[bv + 3] = (vk_ui_vertex_t){ .pos = { -1.0f, -1.0f }, .uv = { 0.0f, 1.0f }, .color = rgba };
    vk_ui.indices[bi + 0] = bv + 0;
    vk_ui.indices[bi + 1] = bv + 2;
    vk_ui.indices[bi + 2] = bv + 3;
    vk_ui.indices[bi + 3] = bv + 0;
    vk_ui.indices[bi + 4] = bv + 1;
    vk_ui.indices[bi + 5] = bv + 2;
    vk_ui.vertex_count = needed_vertices;
    vk_ui.index_count = needed_indices;

    vk_ui_draw_t *draw = &vk_ui.draws[vk_ui.draw_count++];
    memset(draw, 0, sizeof(*draw));
    draw->first_index = bi;
    draw->index_count = 6;
    draw->descriptor_set = src->descriptor_set;
    draw->scissor = scissor;
    draw->blend_mode = (uint8_t)blend;
    draw->layer_id = target_layer;
}

void VK_UI_PopLayer(void)
{
    if (vk_ui.layer_sp <= 0)
        return;
    uint8_t popped = vk_ui.layer_stack[--vk_ui.layer_sp];
    if (popped > 0 && popped <= R_UI_MAX_OFFSCREEN_LAYERS) {
        const uint32_t frame_slot = (vk_ui.ctx && vk_ui.ctx->frame_count)
            ? (vk_ui.ctx->current_frame % VK_MAX_FRAMES_IN_FLIGHT) : 0u;
        vk_ui.layers[frame_slot][popped - 1u].active = false;
        if (vk_ui.layer_record_count < R_UI_MAX_OFFSCREEN_LAYERS)
            vk_ui.layer_record_order[vk_ui.layer_record_count++] = popped;
    }
    vk_ui.current_layer_id = (vk_ui.layer_sp > 0) ? vk_ui.layer_stack[vk_ui.layer_sp - 1] : 0;
}
