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
 * Lightweight zero-allocation per-frame Render Graph & LRU Transient Target
 * Pool (PERF-12), shared between OpenGL and Vulkan backends.
 *
 * Manages frame pass ordering, exact transient resource lifetime intervals
 * [first_pass, last_pass], memory-saving lifetime aliasing across non-overlapping
 * targets, batched per-pass layout transitions, and 30-second idle VRAM eviction.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_RG_MAX_PASSES         32u
#define R_RG_MAX_RESOURCES      64u
#define R_RG_MAX_POOL_SLOTS     64u
#define R_RG_MAX_PASS_IO        12u
#define R_RG_MAX_BARRIERS       128u
#define R_RG_INVALID_RESOURCE   UINT32_MAX
#define R_RG_INVALID_SLOT       UINT32_MAX
#define R_RG_IDLE_EVICT_MS      30000ULL

typedef enum {
    R_RG_PASS_GRAPHICS = 0,
    R_RG_PASS_COMPUTE  = 1,
    R_RG_PASS_TRANSFER = 2
} r_rg_pass_kind_t;

typedef enum {
    R_RG_USAGE_COLOR_ATTACH   = 1u << 0,
    R_RG_USAGE_DEPTH_ATTACH   = 1u << 1,
    R_RG_USAGE_SAMPLED        = 1u << 2,
    R_RG_USAGE_STORAGE        = 1u << 3,
    R_RG_USAGE_TRANSFER_SRC   = 1u << 4,
    R_RG_USAGE_TRANSFER_DST   = 1u << 5
} r_rg_usage_t;

typedef enum {
    R_RG_STATE_UNDEFINED = 0,
    R_RG_STATE_COLOR_WRITE,
    R_RG_STATE_DEPTH_WRITE,
    R_RG_STATE_SHADER_READ,
    R_RG_STATE_COMPUTE_WRITE,
    R_RG_STATE_TRANSFER_SRC,
    R_RG_STATE_TRANSFER_DST,
    R_RG_STATE_PRESENT
} r_rg_state_t;

typedef struct {
    uint32_t    width;
    uint32_t    height;
    uint32_t    format_key;
    uint32_t    samples;
    uint32_t    usage;
    uint64_t    estimated_bytes;
} r_rg_image_desc_t;

typedef struct {
    char                name[32];
    r_rg_image_desc_t   desc;
    bool                is_external;
    uint32_t            first_pass;
    uint32_t            last_pass;
    uint32_t            physical_slot;
    r_rg_state_t        initial_state;
    r_rg_state_t        current_state;
} r_rg_resource_t;

typedef struct {
    uint32_t        resource_id;
    r_rg_state_t    required_state;
} r_rg_pass_access_t;

typedef struct {
    char                name[32];
    r_rg_pass_kind_t    kind;
    bool                uses_dynamic_rendering;
    r_rg_pass_access_t  reads[R_RG_MAX_PASS_IO];
    uint32_t            read_count;
    r_rg_pass_access_t  writes[R_RG_MAX_PASS_IO];
    uint32_t            write_count;
    uint32_t            barrier_offset;
    uint32_t            barrier_count;
} r_rg_pass_t;

typedef struct {
    uint32_t        pass_index;
    uint32_t        resource_id;
    uint32_t        physical_slot;
    r_rg_state_t    old_state;
    r_rg_state_t    new_state;
} r_rg_barrier_t;

typedef struct {
    bool                occupied;
    r_rg_image_desc_t   desc;
    uint64_t            last_used_frame;
    uint64_t            last_used_ms;
    uint32_t            busy_until_pass; /* scratch during compile */
    uint64_t            backend_handle;
    void               *backend_ptr;
} r_rg_pool_slot_t;

typedef void (*r_rg_evict_fn_t)(r_rg_pool_slot_t *slot, uint32_t slot_index, void *userdata);

typedef struct {
    r_rg_pool_slot_t    slots[R_RG_MAX_POOL_SLOTS];
    uint32_t            max_slots;
    uint64_t            max_bytes;
    uint64_t            live_bytes;
    uint32_t            live_count;
    uint64_t            total_evictions;
    uint64_t            idle_evictions;
    uint64_t            reuse_hits;
    uint64_t            alloc_misses;
} r_rg_pool_t;

typedef struct {
    r_rg_resource_t     resources[R_RG_MAX_RESOURCES];
    uint32_t            resource_count;
    r_rg_pass_t         passes[R_RG_MAX_PASSES];
    uint32_t            pass_count;
    r_rg_barrier_t      barriers[R_RG_MAX_BARRIERS];
    uint32_t            barrier_count;
    uint32_t            aliased_resources;
    uint32_t            transient_resources;
    bool                compiled;
} r_rg_t;

void R_RG_PoolInit(r_rg_pool_t *pool, uint32_t max_slots, uint64_t max_bytes);
void R_RG_PoolReset(r_rg_pool_t *pool, r_rg_evict_fn_t on_evict, void *userdata);
uint32_t R_RG_PoolEvictIdle(r_rg_pool_t *pool,
                            uint64_t now_ms,
                            uint64_t idle_timeout_ms,
                            r_rg_evict_fn_t on_evict,
                            void *userdata);

void R_RG_BeginFrame(r_rg_t *rg);
uint32_t R_RG_DeclareTransient(r_rg_t *rg, const char *name, const r_rg_image_desc_t *desc);
uint32_t R_RG_ImportExternal(r_rg_t *rg, const char *name, const r_rg_image_desc_t *desc,
                             r_rg_state_t initial_state);
uint32_t R_RG_AddPass(r_rg_t *rg, const char *name, r_rg_pass_kind_t kind,
                      bool uses_dynamic_rendering);
bool R_RG_PassRead(r_rg_t *rg, uint32_t pass_idx, uint32_t res_id, r_rg_state_t state);
bool R_RG_PassWrite(r_rg_t *rg, uint32_t pass_idx, uint32_t res_id, r_rg_state_t state);

bool R_RG_Compile(r_rg_t *rg, r_rg_pool_t *pool, uint64_t frame_index, uint64_t now_ms,
                  r_rg_evict_fn_t on_evict, void *userdata);

#ifdef __cplusplus
}
#endif
