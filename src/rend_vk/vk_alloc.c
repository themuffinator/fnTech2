/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "vk_alloc.h"
#include "vk_debug.h"
#include "common/mem_budget.h"
#include "system/system.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef CRITICAL_SECTION vk_alloc_mutex_t;
static inline void vk_alloc_mutex_init(vk_alloc_mutex_t *m) { InitializeCriticalSection(m); }
static inline void vk_alloc_mutex_destroy(vk_alloc_mutex_t *m) { DeleteCriticalSection(m); }
static inline void vk_alloc_mutex_lock(vk_alloc_mutex_t *m) { EnterCriticalSection(m); }
static inline void vk_alloc_mutex_unlock(vk_alloc_mutex_t *m) { LeaveCriticalSection(m); }
#else
#include <pthread.h>
typedef pthread_mutex_t vk_alloc_mutex_t;
static inline void vk_alloc_mutex_init(vk_alloc_mutex_t *m) { pthread_mutex_init(m, NULL); }
static inline void vk_alloc_mutex_destroy(vk_alloc_mutex_t *m) { pthread_mutex_destroy(m); }
static inline void vk_alloc_mutex_lock(vk_alloc_mutex_t *m) { pthread_mutex_lock(m); }
static inline void vk_alloc_mutex_unlock(vk_alloc_mutex_t *m) { pthread_mutex_unlock(m); }
#endif

#define VK_ALLOC_DEVICE_BLOCK_SIZE_DEFAULT (32ULL * 1024ULL * 1024ULL)
#define VK_ALLOC_HOST_BLOCK_SIZE_DEFAULT   (16ULL * 1024ULL * 1024ULL)
#define VK_ALLOC_DEVICE_BLOCK_SIZE_SMALL   (8ULL * 1024ULL * 1024ULL)
#define VK_ALLOC_HOST_BLOCK_SIZE_SMALL     (4ULL * 1024ULL * 1024ULL)

typedef struct vk_alloc_span_s {
    VkDeviceSize offset;
    VkDeviceSize size;
} vk_alloc_span_t;

typedef struct vk_alloc_block_s {
    VkDeviceMemory memory;
    VkDeviceSize size;
    VkDeviceSize used_bytes;
    void *mapped;
    uint32_t memory_type_index;
    bool is_image;
    bool dedicated;
    bool in_use;
    uint64_t empty_since_ms;
    vk_alloc_span_t *free_spans;
    uint32_t free_span_count;
    uint32_t free_span_capacity;
    VkDeviceSize max_free_span_size;
} vk_alloc_block_t;

typedef struct vk_alloc_entry_s {
    uint64_t handle;
    vk_allocation_t alloc;
    uint8_t state; /* 0 = empty, 1 = occupied, 2 = tombstone */
} vk_alloc_entry_t;

typedef struct vk_alloc_table_s {
    vk_alloc_entry_t *entries;
    uint32_t capacity;
    uint32_t count;
    uint32_t used;
} vk_alloc_table_t;

struct vk_allocator_s {
    vk_alloc_mutex_t mutex;
    VkPhysicalDeviceMemoryProperties mem_props;
    vk_alloc_block_t *blocks;
    uint32_t block_count;
    uint32_t block_capacity;
    vk_alloc_table_t buffer_table;
    vk_alloc_table_t image_table;
    uint32_t total_vk_allocs;
    uint32_t live_vk_blocks;
    uint32_t idle_reclaimed_blocks;
    uint64_t live_allocated_bytes;
    uint32_t oom_fallback_count;
    VkDeviceSize device_block_size;
    VkDeviceSize host_block_size;
};

static uint64_t VK_Alloc_HashHandle(uint64_t x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return x;
}

static bool VK_Alloc_TableRehash(vk_alloc_table_t *table, uint32_t new_cap)
{
    vk_alloc_entry_t *entries = calloc(new_cap, sizeof(*entries));
    if (!entries) {
        return false;
    }
    const uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < table->capacity; ++i) {
        if (table->entries[i].state != 1u) {
            continue;
        }
        uint32_t idx = (uint32_t)VK_Alloc_HashHandle(table->entries[i].handle) & mask;
        while (entries[idx].state == 1u) {
            idx = (idx + 1u) & mask;
        }
        entries[idx] = table->entries[i];
    }
    free(table->entries);
    table->entries = entries;
    table->capacity = new_cap;
    table->used = table->count;
    return true;
}

static bool VK_Alloc_TableInsert(vk_alloc_table_t *table, uint64_t handle,
                                 const vk_allocation_t *alloc)
{
    if (!table->capacity || (table->used + 1u) * 10u >= table->capacity * 7u) {
        uint32_t new_cap = table->capacity ? table->capacity * 2u : 256u;
        if (table->capacity && table->count * 4u < table->capacity) {
            new_cap = table->capacity;
        }
        if (!VK_Alloc_TableRehash(table, new_cap)) {
            return false;
        }
    }
    const uint32_t mask = table->capacity - 1u;
    uint32_t idx = (uint32_t)VK_Alloc_HashHandle(handle) & mask;
    uint32_t first_tomb = UINT32_MAX;
    for (;;) {
        vk_alloc_entry_t *e = &table->entries[idx];
        if (e->state == 0u) {
            vk_alloc_entry_t *dst = (first_tomb != UINT32_MAX)
                ? &table->entries[first_tomb] : e;
            if (dst->state == 0u) {
                table->used++;
            }
            dst->handle = handle;
            dst->alloc = *alloc;
            dst->state = 1u;
            table->count++;
            return true;
        }
        if (e->state == 1u && e->handle == handle) {
            e->alloc = *alloc;
            return true;
        }
        if (e->state == 2u && first_tomb == UINT32_MAX) {
            first_tomb = idx;
        }
        idx = (idx + 1u) & mask;
    }
}

static bool VK_Alloc_TableRemove(vk_alloc_table_t *table, uint64_t handle,
                                 vk_allocation_t *out_alloc)
{
    if (!table->capacity || !table->count) {
        return false;
    }
    const uint32_t mask = table->capacity - 1u;
    uint32_t idx = (uint32_t)VK_Alloc_HashHandle(handle) & mask;
    for (uint32_t probe = 0; probe < table->capacity; ++probe) {
        vk_alloc_entry_t *e = &table->entries[idx];
        if (e->state == 0u) {
            return false;
        }
        if (e->state == 1u && e->handle == handle) {
            if (out_alloc) {
                *out_alloc = e->alloc;
            }
            e->state = 2u;
            e->handle = 0;
            memset(&e->alloc, 0, sizeof(e->alloc));
            table->count--;
            return true;
        }
        idx = (idx + 1u) & mask;
    }
    return false;
}

static uint32_t VK_Alloc_FindMemoryType(const vk_allocator_t *alloc,
                                        uint32_t type_filter,
                                        VkMemoryPropertyFlags properties)
{
    for (uint32_t i = 0; i < alloc->mem_props.memoryTypeCount; ++i) {
        if ((type_filter & BIT(i)) &&
            (alloc->mem_props.memoryTypes[i].propertyFlags & properties) ==
                properties) {
            return i;
        }
    }
    return UINT32_MAX;
}

static uint32_t VK_Alloc_FindFallbackMemoryType(const vk_allocator_t *alloc,
                                                uint32_t type_filter,
                                                VkMemoryPropertyFlags required_props,
                                                uint32_t excluded_heap)
{
    for (uint32_t i = 0; i < alloc->mem_props.memoryTypeCount; ++i) {
        if (!(type_filter & BIT(i))) {
            continue;
        }
        const VkMemoryType *mt = &alloc->mem_props.memoryTypes[i];
        if (mt->heapIndex == excluded_heap) {
            continue;
        }
        if ((mt->propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
            continue;
        }
        if ((mt->propertyFlags & required_props) == required_props) {
            return i;
        }
    }
    return UINT32_MAX;
}

static VkDeviceSize VK_Alloc_AlignUp(VkDeviceSize value, VkDeviceSize align)
{
    if (align <= 1) {
        return value;
    }
    const VkDeviceSize rem = value % align;
    return rem ? (value + (align - rem)) : value;
}

static bool VK_Alloc_EnsureSpanCapacity(vk_alloc_block_t *block, uint32_t needed)
{
    if (needed <= block->free_span_capacity) {
        return true;
    }
    uint32_t new_cap = block->free_span_capacity ? block->free_span_capacity * 2u : 16u;
    while (new_cap < needed) {
        new_cap *= 2u;
    }
    vk_alloc_span_t *grown = realloc(block->free_spans,
                                     (size_t)new_cap * sizeof(*grown));
    if (!grown) {
        return false;
    }
    block->free_spans = grown;
    block->free_span_capacity = new_cap;
    return true;
}

static void VK_Alloc_RecomputeMaxSpan(vk_alloc_block_t *block)
{
    VkDeviceSize best = 0;
    for (uint32_t i = 0; i < block->free_span_count; ++i) {
        if (block->free_spans[i].size > best) {
            best = block->free_spans[i].size;
        }
    }
    block->max_free_span_size = best;
}

static bool VK_Alloc_TryBlock(vk_alloc_block_t *block,
                              VkDeviceSize size,
                              VkDeviceSize alignment,
                              VkDeviceSize *out_offset)
{
    if (block->max_free_span_size < size) {
        return false;
    }

    for (uint32_t i = 0; i < block->free_span_count; ++i) {
        const VkDeviceSize span_start = block->free_spans[i].offset;
        const VkDeviceSize span_orig_size = block->free_spans[i].size;
        if (span_orig_size < size) {
            continue;
        }
        const VkDeviceSize span_end = span_start + span_orig_size;
        const VkDeviceSize aligned = VK_Alloc_AlignUp(span_start, alignment);
        if (aligned < span_start || aligned > span_end ||
            size > span_end - aligned) {
            continue;
        }

        const VkDeviceSize alloc_end = aligned + size;
        const VkDeviceSize prefix = aligned - span_start;
        const VkDeviceSize suffix = span_end - alloc_end;

        if (prefix > 0 && suffix > 0) {
            if (!VK_Alloc_EnsureSpanCapacity(block, block->free_span_count + 1u)) {
                return false;
            }
            memmove(&block->free_spans[i + 2u], &block->free_spans[i + 1u],
                    (size_t)(block->free_span_count - (i + 1u)) *
                        sizeof(*block->free_spans));
            block->free_spans[i].offset = span_start;
            block->free_spans[i].size = prefix;
            block->free_spans[i + 1u].offset = alloc_end;
            block->free_spans[i + 1u].size = suffix;
            block->free_span_count++;
        } else if (prefix > 0) {
            block->free_spans[i].offset = span_start;
            block->free_spans[i].size = prefix;
        } else if (suffix > 0) {
            block->free_spans[i].offset = alloc_end;
            block->free_spans[i].size = suffix;
        } else {
            memmove(&block->free_spans[i], &block->free_spans[i + 1u],
                    (size_t)(block->free_span_count - (i + 1u)) *
                        sizeof(*block->free_spans));
            block->free_span_count--;
        }

        if (span_orig_size == block->max_free_span_size) {
            VK_Alloc_RecomputeMaxSpan(block);
        }
        block->used_bytes += size;
        block->empty_since_ms = 0;
        *out_offset = aligned;
        return true;
    }

    return false;
}

static void VK_Alloc_DestroyBlock(vk_context_t *ctx, vk_alloc_block_t *block)
{
    if (!block || !block->in_use) {
        return;
    }
    if (ctx && ctx->device && block->memory) {
        if (block->mapped) {
            vkUnmapMemory(ctx->device, block->memory);
            block->mapped = NULL;
        }
        vkFreeMemory(ctx->device, block->memory, NULL);
        block->memory = VK_NULL_HANDLE;
    }
    free(block->free_spans);
    memset(block, 0, sizeof(*block));
}

static uint32_t VK_Alloc_CreateBlock(vk_context_t *ctx,
                                     uint32_t memory_type_index,
                                     VkDeviceSize block_size,
                                     bool is_image,
                                     bool host_visible,
                                     bool dedicated,
                                     const char *what)
{
    vk_allocator_t *alloc = ctx->allocator;
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < alloc->block_count; ++i) {
        if (!alloc->blocks[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot == UINT32_MAX) {
        if (alloc->block_count >= alloc->block_capacity) {
            uint32_t new_cap = alloc->block_capacity ? alloc->block_capacity * 2u : 16u;
            vk_alloc_block_t *grown = realloc(alloc->blocks,
                                              (size_t)new_cap * sizeof(*grown));
            if (!grown) {
                Com_SetLastError("Vulkan allocator: out of memory for block table");
                return UINT32_MAX;
            }
            memset(grown + alloc->block_capacity, 0,
                   (size_t)(new_cap - alloc->block_capacity) * sizeof(*grown));
            alloc->blocks = grown;
            alloc->block_capacity = new_cap;
        }
        slot = alloc->block_count++;
    }

    vk_alloc_block_t *block = &alloc->blocks[slot];
    memset(block, 0, sizeof(*block));

    VkMemoryAllocateInfo alloc_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = block_size,
        .memoryTypeIndex = memory_type_index,
    };
    VkResult result = vkAllocateMemory(ctx->device, &alloc_info, NULL, &block->memory);
    if (result != VK_SUCCESS) {
        Com_SetLastError(va("Vulkan allocator: vkAllocateMemory(%s, %llu) failed (%d)",
                            what ? what : "block",
                            (unsigned long long)block_size, (int)result));
        return UINT32_MAX;
    }

    if (host_visible) {
        result = vkMapMemory(ctx->device, block->memory, 0, block_size, 0, &block->mapped);
        if (result != VK_SUCCESS) {
            vkFreeMemory(ctx->device, block->memory, NULL);
            block->memory = VK_NULL_HANDLE;
            Com_SetLastError(va("Vulkan allocator: vkMapMemory(%s) failed (%d)",
                                what ? what : "block", (int)result));
            return UINT32_MAX;
        }
    }

    if (!VK_Alloc_EnsureSpanCapacity(block, 1u)) {
        if (block->mapped) {
            vkUnmapMemory(ctx->device, block->memory);
            block->mapped = NULL;
        }
        vkFreeMemory(ctx->device, block->memory, NULL);
        block->memory = VK_NULL_HANDLE;
        Com_SetLastError("Vulkan allocator: out of memory for free span table");
        return UINT32_MAX;
    }

    block->size = block_size;
    block->used_bytes = 0;
    block->memory_type_index = memory_type_index;
    block->is_image = is_image;
    block->dedicated = dedicated;
    block->in_use = true;
    block->free_spans[0] = (vk_alloc_span_t){ .offset = 0, .size = block_size };
    block->free_span_count = 1u;
    block->max_free_span_size = block_size;

    alloc->total_vk_allocs++;
    alloc->live_vk_blocks++;
    alloc->live_allocated_bytes += (uint64_t)block_size;
    VK_Debug_RecordAllocation((uint64_t)block_size);
    return slot;
}

bool VK_Alloc_Init(vk_context_t *ctx)
{
    if (!ctx || !ctx->physical_device || !ctx->device) {
        return false;
    }
    if (ctx->allocator) {
        return true;
    }
    vk_allocator_t *alloc = calloc(1, sizeof(*alloc));
    if (!alloc) {
        Com_SetLastError("Vulkan allocator: out of memory");
        return false;
    }
    vk_alloc_mutex_init(&alloc->mutex);
    vkGetPhysicalDeviceMemoryProperties(ctx->physical_device, &alloc->mem_props);
    const bool constrained =
        (sizeof(void *) <= 4) ||
        (ctx->local_vram_mib > 0 && ctx->local_vram_mib <= 2048u) ||
        (ctx->device_type == VK_PHYSICAL_DEVICE_TYPE_CPU);
    alloc->device_block_size = constrained
        ? VK_ALLOC_DEVICE_BLOCK_SIZE_SMALL
        : VK_ALLOC_DEVICE_BLOCK_SIZE_DEFAULT;
    alloc->host_block_size = constrained
        ? VK_ALLOC_HOST_BLOCK_SIZE_SMALL
        : VK_ALLOC_HOST_BLOCK_SIZE_DEFAULT;
    ctx->allocator = alloc;
    return true;
}

void VK_Alloc_Shutdown(vk_context_t *ctx)
{
    if (!ctx || !ctx->allocator) {
        return;
    }
    vk_allocator_t *alloc = ctx->allocator;
    for (uint32_t i = 0; i < alloc->block_count; ++i) {
        if (alloc->blocks[i].in_use) {
            VK_Alloc_DestroyBlock(ctx, &alloc->blocks[i]);
        }
    }
    free(alloc->buffer_table.entries);
    free(alloc->image_table.entries);
    free(alloc->blocks);
    vk_alloc_mutex_destroy(&alloc->mutex);
    free(alloc);
    ctx->allocator = NULL;
}

static uint32_t VK_Alloc_TrimLocked(vk_context_t *ctx)
{
    vk_allocator_t *alloc = ctx->allocator;
    uint32_t freed = 0;
    for (uint32_t i = 0; i < alloc->block_count; ++i) {
        vk_alloc_block_t *block = &alloc->blocks[i];
        if (!block->in_use || block->used_bytes != 0) {
            continue;
        }
        if (alloc->live_allocated_bytes >= (uint64_t)block->size) {
            alloc->live_allocated_bytes -= (uint64_t)block->size;
        } else {
            alloc->live_allocated_bytes = 0;
        }
        if (alloc->live_vk_blocks) {
            alloc->live_vk_blocks--;
        }
        VK_Alloc_DestroyBlock(ctx, block);
        freed++;
    }
    return freed;
}

uint32_t VK_Alloc_Trim(vk_context_t *ctx)
{
    if (!ctx || !ctx->allocator) {
        return 0;
    }
    vk_alloc_mutex_lock(&ctx->allocator->mutex);
    uint32_t freed = VK_Alloc_TrimLocked(ctx);
    vk_alloc_mutex_unlock(&ctx->allocator->mutex);
    return freed;
}

static bool VK_Alloc_TryExistingBlocks(vk_allocator_t *alloc,
                                       uint32_t mem_type,
                                       bool is_image,
                                       bool host_visible,
                                       VkDeviceSize size,
                                       VkDeviceSize align,
                                       vk_allocation_t *out_alloc)
{
    for (uint32_t i = 0; i < alloc->block_count; ++i) {
        vk_alloc_block_t *block = &alloc->blocks[i];
        if (!block->in_use || block->dedicated ||
            block->memory_type_index != mem_type ||
            block->is_image != is_image ||
            (host_visible != (block->mapped != NULL))) {
            continue;
        }
        VkDeviceSize offset = 0;
        if (VK_Alloc_TryBlock(block, size, align, &offset)) {
            out_alloc->memory = block->memory;
            out_alloc->offset = offset;
            out_alloc->size = size;
            out_alloc->mapped = block->mapped
                ? (byte *)block->mapped + offset : NULL;
            out_alloc->block_index = i;
            out_alloc->valid = true;
            return true;
        }
    }
    return false;
}

static uint32_t VK_Alloc_CreateBlockWithStepDown(vk_context_t *ctx,
                                                 uint32_t mem_type,
                                                 VkDeviceSize req_size,
                                                 VkDeviceSize default_block,
                                                 bool is_image,
                                                 bool host_visible,
                                                 bool dedicated,
                                                 const char *what)
{
    VkDeviceSize attempt = dedicated ? req_size : default_block;
    uint32_t block_index = VK_Alloc_CreateBlock(ctx, mem_type, attempt,
                                                is_image, host_visible,
                                                dedicated, what);
    if (block_index != UINT32_MAX) {
        return block_index;
    }

    // Step 1: reclaim idle pooled blocks before retrying.
    if (VK_Alloc_TrimLocked(ctx) > 0) {
        block_index = VK_Alloc_CreateBlock(ctx, mem_type, attempt,
                                           is_image, host_visible,
                                           dedicated, what);
        if (block_index != UINT32_MAX) {
            return block_index;
        }
    }

    // Step 2: step pooled block size down by halves down to exact dedicated size.
    if (!dedicated && attempt > req_size) {
        VkDeviceSize step = attempt / 2u;
        while (step >= req_size && step >= (1024ULL * 1024ULL)) {
            block_index = VK_Alloc_CreateBlock(ctx, mem_type, step,
                                               is_image, host_visible,
                                               false, what);
            if (block_index != UINT32_MAX) {
                ctx->allocator->oom_fallback_count++;
                Com_MemBudget_NoteOOMFallback("vulkan-pool-stepdown");
                return block_index;
            }
            step /= 2u;
        }

        block_index = VK_Alloc_CreateBlock(ctx, mem_type, req_size,
                                           is_image, host_visible,
                                           true, what);
        if (block_index != UINT32_MAX) {
            ctx->allocator->oom_fallback_count++;
            Com_MemBudget_NoteOOMFallback("vulkan-dedicated-fallback");
            return block_index;
        }
    }

    return UINT32_MAX;
}

bool VK_Alloc_Memory(vk_context_t *ctx,
                     const VkMemoryRequirements *requirements,
                     VkMemoryPropertyFlags properties,
                     bool is_image,
                     vk_allocation_t *out_alloc,
                     const char *what)
{
    if (!ctx || !ctx->device || !ctx->allocator || !requirements || !out_alloc) {
        return false;
    }
    memset(out_alloc, 0, sizeof(*out_alloc));
    if (requirements->size == 0) {
        return false;
    }

    vk_allocator_t *alloc = ctx->allocator;
    vk_alloc_mutex_lock(&alloc->mutex);

    uint32_t mem_type = VK_Alloc_FindMemoryType(
        alloc, requirements->memoryTypeBits, properties);
    if (mem_type == UINT32_MAX) {
        vk_alloc_mutex_unlock(&alloc->mutex);
        Com_SetLastError(va("Vulkan allocator: no memory type for %s",
                            what ? what : "resource"));
        return false;
    }

    bool host_visible = (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
    const VkDeviceSize default_block = host_visible
        ? alloc->host_block_size : alloc->device_block_size;
    const VkDeviceSize align = max(requirements->alignment, (VkDeviceSize)256);
    const bool dedicated = requirements->size > ((default_block * 3u) / 4u);

    if (!dedicated && VK_Alloc_TryExistingBlocks(alloc, mem_type, is_image, host_visible,
                                                 requirements->size, align, out_alloc)) {
        vk_alloc_mutex_unlock(&alloc->mutex);
        return true;
    }

    uint32_t block_index = VK_Alloc_CreateBlockWithStepDown(
        ctx, mem_type, requirements->size, default_block,
        is_image, host_visible, dedicated, what);

    // Step 3: if DEVICE_LOCAL VRAM is exhausted, fall back to a non-device-local
    // system-memory heap compatible with requirements->memoryTypeBits.
    if (block_index == UINT32_MAX &&
        (properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
        VkMemoryPropertyFlags fallback_props =
            properties & ~(VkMemoryPropertyFlags)VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        uint32_t excluded_heap = alloc->mem_props.memoryTypes[mem_type].heapIndex;
        uint32_t fallback_type = VK_Alloc_FindFallbackMemoryType(
            alloc, requirements->memoryTypeBits, fallback_props, excluded_heap);
        if (fallback_type != UINT32_MAX && fallback_type != mem_type) {
            bool fb_host_visible = (fallback_props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
            if (!dedicated && VK_Alloc_TryExistingBlocks(alloc, fallback_type, is_image,
                                                         fb_host_visible, requirements->size,
                                                         align, out_alloc)) {
                alloc->oom_fallback_count++;
                vk_alloc_mutex_unlock(&alloc->mutex);
                Com_MemBudget_NoteOOMFallback("vulkan-sysram-fallback");
                return true;
            }
            block_index = VK_Alloc_CreateBlockWithStepDown(
                ctx, fallback_type, requirements->size,
                fb_host_visible ? alloc->host_block_size : default_block,
                is_image, fb_host_visible, true, what);
            if (block_index != UINT32_MAX) {
                alloc->oom_fallback_count++;
                Com_MemBudget_NoteOOMFallback("vulkan-sysram-fallback");
            }
        }
    }

    if (block_index == UINT32_MAX) {
        vk_alloc_mutex_unlock(&alloc->mutex);
        return false;
    }

    vk_alloc_block_t *block = &alloc->blocks[block_index];
    VkDeviceSize offset = 0;
    if (!VK_Alloc_TryBlock(block, requirements->size, align, &offset)) {
        if (alloc->live_allocated_bytes >= (uint64_t)block->size) {
            alloc->live_allocated_bytes -= (uint64_t)block->size;
        } else {
            alloc->live_allocated_bytes = 0;
        }
        VK_Alloc_DestroyBlock(ctx, block);
        if (alloc->live_vk_blocks) {
            alloc->live_vk_blocks--;
        }
        vk_alloc_mutex_unlock(&alloc->mutex);
        return false;
    }

    out_alloc->memory = block->memory;
    out_alloc->offset = offset;
    out_alloc->size = requirements->size;
    out_alloc->mapped = block->mapped ? (byte *)block->mapped + offset : NULL;
    out_alloc->block_index = block_index;
    out_alloc->valid = true;
    vk_alloc_mutex_unlock(&alloc->mutex);
    return true;
}

static void VK_Alloc_FreeLocked(vk_context_t *ctx, vk_allocation_t *allocation)
{
    vk_allocator_t *alloc = ctx->allocator;
    if (allocation->block_index >= alloc->block_count) {
        memset(allocation, 0, sizeof(*allocation));
        return;
    }
    vk_alloc_block_t *block = &alloc->blocks[allocation->block_index];
    if (!block->in_use || block->memory != allocation->memory) {
        memset(allocation, 0, sizeof(*allocation));
        return;
    }

    if (block->used_bytes >= allocation->size) {
        block->used_bytes -= allocation->size;
    } else {
        block->used_bytes = 0;
    }
    if (block->used_bytes == 0 && !block->dedicated) {
        block->empty_since_ms = Sys_Milliseconds();
    }

    if (block->used_bytes == 0) {
        bool release_block = block->dedicated;
        if (!release_block) {
            // Reclaim empty mapped host slabs immediately on 32-bit to preserve VA,
            // and keep at most one idle pooled block per (memory_type, is_image) bucket.
            if (sizeof(void *) == 4 && block->mapped != NULL) {
                release_block = true;
            } else {
                for (uint32_t i = 0; i < alloc->block_count; ++i) {
                    if (i == allocation->block_index)
                        continue;
                    const vk_alloc_block_t *other = &alloc->blocks[i];
                    if (other->in_use && !other->dedicated && other->used_bytes == 0 &&
                        other->memory_type_index == block->memory_type_index &&
                        other->is_image == block->is_image &&
                        (other->mapped != NULL) == (block->mapped != NULL)) {
                        release_block = true;
                        break;
                    }
                }
            }
        }
        if (release_block) {
            if (alloc->live_allocated_bytes >= (uint64_t)block->size) {
                alloc->live_allocated_bytes -= (uint64_t)block->size;
            }
            if (alloc->live_vk_blocks) {
                alloc->live_vk_blocks--;
            }
            VK_Alloc_DestroyBlock(ctx, block);
            memset(allocation, 0, sizeof(*allocation));
            return;
        }
    }

    const VkDeviceSize start = allocation->offset;
    const VkDeviceSize size = allocation->size;
    uint32_t lo = 0;
    uint32_t hi = block->free_span_count;
    while (lo < hi) {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (block->free_spans[mid].offset < start) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    const uint32_t insert_pos = lo;

    const bool merge_prev = insert_pos > 0 &&
        block->free_spans[insert_pos - 1u].offset +
            block->free_spans[insert_pos - 1u].size == start;
    const bool merge_next = insert_pos < block->free_span_count &&
        start + size == block->free_spans[insert_pos].offset;

    VkDeviceSize resulting_span_size = size;
    if (merge_prev && merge_next) {
        block->free_spans[insert_pos - 1u].size +=
            size + block->free_spans[insert_pos].size;
        resulting_span_size = block->free_spans[insert_pos - 1u].size;
        memmove(&block->free_spans[insert_pos],
                &block->free_spans[insert_pos + 1u],
                (size_t)(block->free_span_count - (insert_pos + 1u)) *
                    sizeof(*block->free_spans));
        block->free_span_count--;
    } else if (merge_prev) {
        block->free_spans[insert_pos - 1u].size += size;
        resulting_span_size = block->free_spans[insert_pos - 1u].size;
    } else if (merge_next) {
        block->free_spans[insert_pos].offset = start;
        block->free_spans[insert_pos].size += size;
        resulting_span_size = block->free_spans[insert_pos].size;
    } else if (VK_Alloc_EnsureSpanCapacity(block, block->free_span_count + 1u)) {
        memmove(&block->free_spans[insert_pos + 1u],
                &block->free_spans[insert_pos],
                (size_t)(block->free_span_count - insert_pos) *
                    sizeof(*block->free_spans));
        block->free_spans[insert_pos].offset = start;
        block->free_spans[insert_pos].size = size;
        block->free_span_count++;
    } else {
        /* Span was not inserted on OOM; do not advertise an unreachable max_free_span_size. */
        resulting_span_size = 0;
    }
    if (resulting_span_size > block->max_free_span_size) {
        block->max_free_span_size = resulting_span_size;
    }

    memset(allocation, 0, sizeof(*allocation));
}

void VK_Alloc_Free(vk_context_t *ctx, vk_allocation_t *allocation)
{
    if (!allocation || !allocation->valid) {
        if (allocation) {
            memset(allocation, 0, sizeof(*allocation));
        }
        return;
    }
    if (!ctx || !ctx->allocator) {
        memset(allocation, 0, sizeof(*allocation));
        return;
    }
    vk_alloc_mutex_lock(&ctx->allocator->mutex);
    VK_Alloc_FreeLocked(ctx, allocation);
    vk_alloc_mutex_unlock(&ctx->allocator->mutex);
}

bool VK_Alloc_BindBuffer(vk_context_t *ctx,
                         VkBuffer buffer,
                         VkMemoryPropertyFlags properties,
                         vk_allocation_t *out_alloc,
                         void **out_mapped,
                         const char *what)
{
    if (!ctx || !ctx->device || !buffer || !out_alloc) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, buffer, &req);
    if (!VK_Alloc_Memory(ctx, &req, properties, false, out_alloc, what)) {
        return false;
    }
    VkResult result = vkBindBufferMemory(ctx->device, buffer,
                                         out_alloc->memory, out_alloc->offset);
    if (result != VK_SUCCESS) {
        VK_Alloc_Free(ctx, out_alloc);
        Com_SetLastError(va("Vulkan allocator: vkBindBufferMemory(%s) failed (%d)",
                            what ? what : "buffer", (int)result));
        return false;
    }
    if (out_mapped) {
        *out_mapped = out_alloc->mapped;
    }
    return true;
}

bool VK_Alloc_BindImage(vk_context_t *ctx,
                        VkImage image,
                        VkMemoryPropertyFlags properties,
                        vk_allocation_t *out_alloc,
                        const char *what)
{
    if (!ctx || !ctx->device || !image || !out_alloc) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, image, &req);
    if (!VK_Alloc_Memory(ctx, &req, properties, true, out_alloc, what)) {
        return false;
    }
    VkResult result = vkBindImageMemory(ctx->device, image,
                                        out_alloc->memory, out_alloc->offset);
    if (result != VK_SUCCESS) {
        VK_Alloc_Free(ctx, out_alloc);
        Com_SetLastError(va("Vulkan allocator: vkBindImageMemory(%s) failed (%d)",
                            what ? what : "image", (int)result));
        return false;
    }
    return true;
}

#define VK_HANDLE_KEY(h) VK_HandleU64(h)

bool VK_Alloc_BindBufferTracked(vk_context_t *ctx,
                                VkBuffer buffer,
                                VkMemoryPropertyFlags properties,
                                VkDeviceMemory *out_memory,
                                void **out_mapped,
                                const char *what)
{
    if (!ctx || !ctx->allocator || !buffer) {
        return false;
    }
    vk_allocation_t alloc;
    void *mapped = NULL;
    if (!VK_Alloc_BindBuffer(ctx, buffer, properties, &alloc,
                             out_mapped ? &mapped : NULL, what)) {
        return false;
    }
    vk_alloc_mutex_lock(&ctx->allocator->mutex);
    bool inserted = VK_Alloc_TableInsert(&ctx->allocator->buffer_table,
                                         VK_HANDLE_KEY(buffer), &alloc);
    if (!inserted) {
        VK_Alloc_FreeLocked(ctx, &alloc);
    }
    vk_alloc_mutex_unlock(&ctx->allocator->mutex);
    if (!inserted) {
        Com_SetLastError("Vulkan allocator: out of memory for buffer tracking table");
        return false;
    }
    if (out_memory) {
        *out_memory = alloc.memory;
    }
    if (out_mapped) {
        *out_mapped = mapped;
    }
    return true;
}

void VK_Alloc_FreeBuffer(vk_context_t *ctx, VkBuffer buffer)
{
    if (!ctx || !ctx->allocator || !buffer) {
        return;
    }
    vk_alloc_mutex_lock(&ctx->allocator->mutex);
    vk_allocation_t alloc;
    if (VK_Alloc_TableRemove(&ctx->allocator->buffer_table,
                             VK_HANDLE_KEY(buffer), &alloc)) {
        VK_Alloc_FreeLocked(ctx, &alloc);
    }
    vk_alloc_mutex_unlock(&ctx->allocator->mutex);
}

bool VK_Alloc_BindImageTracked(vk_context_t *ctx,
                               VkImage image,
                               VkMemoryPropertyFlags properties,
                               VkDeviceMemory *out_memory,
                               const char *what)
{
    if (!ctx || !ctx->allocator || !image) {
        return false;
    }
    vk_allocation_t alloc;
    if (!VK_Alloc_BindImage(ctx, image, properties, &alloc, what)) {
        return false;
    }
    vk_alloc_mutex_lock(&ctx->allocator->mutex);
    bool inserted = VK_Alloc_TableInsert(&ctx->allocator->image_table,
                                         VK_HANDLE_KEY(image), &alloc);
    if (!inserted) {
        VK_Alloc_FreeLocked(ctx, &alloc);
    }
    vk_alloc_mutex_unlock(&ctx->allocator->mutex);
    if (!inserted) {
        Com_SetLastError("Vulkan allocator: out of memory for image tracking table");
        return false;
    }
    if (out_memory) {
        *out_memory = alloc.memory;
    }
    return true;
}

void VK_Alloc_FreeImage(vk_context_t *ctx, VkImage image)
{
    if (!ctx || !ctx->allocator || !image) {
        return;
    }
    vk_alloc_mutex_lock(&ctx->allocator->mutex);
    vk_allocation_t alloc;
    if (VK_Alloc_TableRemove(&ctx->allocator->image_table,
                             VK_HANDLE_KEY(image), &alloc)) {
        VK_Alloc_FreeLocked(ctx, &alloc);
    }
    vk_alloc_mutex_unlock(&ctx->allocator->mutex);
}

uint32_t VK_Alloc_GetTotalVkAllocations(const vk_context_t *ctx)
{
    return (ctx && ctx->allocator) ? ctx->allocator->total_vk_allocs : 0u;
}

uint32_t VK_Alloc_GetLiveVkBlocks(const vk_context_t *ctx)
{
    return (ctx && ctx->allocator) ? ctx->allocator->live_vk_blocks : 0u;
}

uint64_t VK_Alloc_GetLiveAllocatedBytes(const vk_context_t *ctx)
{
    return (ctx && ctx->allocator) ? ctx->allocator->live_allocated_bytes : 0u;
}

uint32_t VK_Alloc_GetOomFallbackCount(const vk_context_t *ctx)
{
    return (ctx && ctx->allocator) ? ctx->allocator->oom_fallback_count : 0u;
}

uint32_t VK_Alloc_ReclaimIdleBlocks(vk_context_t *ctx, uint64_t now_ms, uint64_t idle_timeout_ms)
{
    if (!ctx || !ctx->allocator || !ctx->device || idle_timeout_ms == 0) {
        return 0;
    }
    vk_allocator_t *alloc = ctx->allocator;
    vk_alloc_mutex_lock(&alloc->mutex);
    uint32_t reclaimed = 0;
    for (uint32_t i = 0; i < alloc->block_count; ++i) {
        vk_alloc_block_t *block = &alloc->blocks[i];
        if (!block->in_use || block->dedicated || block->used_bytes != 0 ||
            block->empty_since_ms == 0) {
            continue;
        }
        if (now_ms >= block->empty_since_ms &&
            (now_ms - block->empty_since_ms) >= idle_timeout_ms) {
            if (alloc->live_allocated_bytes >= (uint64_t)block->size) {
                alloc->live_allocated_bytes -= (uint64_t)block->size;
            }
            if (alloc->live_vk_blocks) {
                alloc->live_vk_blocks--;
            }
            VK_Alloc_DestroyBlock(ctx, block);
            alloc->idle_reclaimed_blocks++;
            reclaimed++;
        }
    }
    vk_alloc_mutex_unlock(&alloc->mutex);
    return reclaimed;
}

uint64_t VK_Alloc_GetDeviceSlabBytes(const vk_context_t *ctx)
{
    return (ctx && ctx->allocator) ? (uint64_t)ctx->allocator->device_block_size : 0;
}

uint64_t VK_Alloc_GetHostSlabBytes(const vk_context_t *ctx)
{
    return (ctx && ctx->allocator) ? (uint64_t)ctx->allocator->host_block_size : 0;
}
