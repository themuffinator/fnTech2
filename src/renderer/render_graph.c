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

#include "renderer/render_graph.h"

#include <stdio.h>
#include <string.h>

static bool rg_desc_compatible(const r_rg_image_desc_t *a, const r_rg_image_desc_t *b)
{
    return a->width == b->width &&
           a->height == b->height &&
           a->format_key == b->format_key &&
           a->samples == b->samples &&
           (a->usage & b->usage) == b->usage;
}

static bool rg_desc_exact(const r_rg_image_desc_t *a, const r_rg_image_desc_t *b)
{
    return a->width == b->width &&
           a->height == b->height &&
           a->format_key == b->format_key &&
           a->samples == b->samples &&
           a->usage == b->usage;
}

void R_RG_PoolInit(r_rg_pool_t *pool, uint32_t max_slots, uint64_t max_bytes)
{
    if (!pool) {
        return;
    }
    memset(pool, 0, sizeof(*pool));
    if (max_slots == 0 || max_slots > R_RG_MAX_POOL_SLOTS) {
        max_slots = R_RG_MAX_POOL_SLOTS;
    }
    pool->max_slots = max_slots;
    pool->max_bytes = max_bytes;
}

static void rg_pool_evict_slot(r_rg_pool_t *pool, uint32_t idx,
                               bool is_idle, r_rg_evict_fn_t on_evict, void *userdata)
{
    r_rg_pool_slot_t *s = &pool->slots[idx];
    if (!s->occupied) {
        return;
    }
    if (on_evict) {
        on_evict(s, idx, userdata);
    }
    if (pool->live_bytes >= s->desc.estimated_bytes) {
        pool->live_bytes -= s->desc.estimated_bytes;
    } else {
        pool->live_bytes = 0;
    }
    if (pool->live_count > 0) {
        pool->live_count--;
    }
    pool->total_evictions++;
    if (is_idle) {
        pool->idle_evictions++;
    }
    memset(s, 0, sizeof(*s));
}

void R_RG_PoolReset(r_rg_pool_t *pool, r_rg_evict_fn_t on_evict, void *userdata)
{
    if (!pool) {
        return;
    }
    for (uint32_t i = 0; i < R_RG_MAX_POOL_SLOTS; i++) {
        if (pool->slots[i].occupied) {
            rg_pool_evict_slot(pool, i, false, on_evict, userdata);
        }
    }
}

uint32_t R_RG_PoolEvictIdle(r_rg_pool_t *pool,
                            uint64_t now_ms,
                            uint64_t idle_timeout_ms,
                            r_rg_evict_fn_t on_evict,
                            void *userdata)
{
    if (!pool || idle_timeout_ms == 0) {
        return 0;
    }
    uint32_t evicted = 0;
    for (uint32_t i = 0; i < pool->max_slots; i++) {
        r_rg_pool_slot_t *s = &pool->slots[i];
        if (!s->occupied) {
            continue;
        }
        if (now_ms >= s->last_used_ms && (now_ms - s->last_used_ms) >= idle_timeout_ms) {
            rg_pool_evict_slot(pool, i, true, on_evict, userdata);
            evicted++;
        }
    }
    return evicted;
}

static inline void rg_copy_name(char *dst, size_t dst_size, const char *src)
{
    if (!dst || !dst_size) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void R_RG_BeginFrame(r_rg_t *rg)
{
    if (!rg) {
        return;
    }
    rg->resource_count = 0;
    rg->pass_count = 0;
    rg->barrier_count = 0;
    rg->aliased_resources = 0;
    rg->transient_resources = 0;
    rg->compiled = false;
}

static uint32_t rg_add_resource(r_rg_t *rg, const char *name,
                                const r_rg_image_desc_t *desc,
                                bool is_external, r_rg_state_t initial_state)
{
    if (!rg || !desc || rg->resource_count >= R_RG_MAX_RESOURCES) {
        return R_RG_INVALID_RESOURCE;
    }
    uint32_t id = rg->resource_count++;
    r_rg_resource_t *r = &rg->resources[id];
    memset(r, 0, sizeof(*r));
    rg_copy_name(r->name, sizeof(r->name), name);
    r->desc = *desc;
    if (r->desc.samples == 0) {
        r->desc.samples = 1u;
    }
    r->is_external = is_external;
    r->first_pass = UINT32_MAX;
    r->last_pass = 0;
    r->physical_slot = R_RG_INVALID_SLOT;
    r->initial_state = initial_state;
    r->current_state = initial_state;
    return id;
}

uint32_t R_RG_DeclareTransient(r_rg_t *rg, const char *name, const r_rg_image_desc_t *desc)
{
    return rg_add_resource(rg, name, desc, false, R_RG_STATE_UNDEFINED);
}

uint32_t R_RG_ImportExternal(r_rg_t *rg, const char *name, const r_rg_image_desc_t *desc,
                             r_rg_state_t initial_state)
{
    return rg_add_resource(rg, name, desc, true, initial_state);
}

uint32_t R_RG_AddPass(r_rg_t *rg, const char *name, r_rg_pass_kind_t kind,
                      bool uses_dynamic_rendering)
{
    if (!rg || rg->pass_count >= R_RG_MAX_PASSES) {
        return UINT32_MAX;
    }
    uint32_t idx = rg->pass_count++;
    r_rg_pass_t *p = &rg->passes[idx];
    memset(p, 0, sizeof(*p));
    rg_copy_name(p->name, sizeof(p->name), name);
    p->kind = kind;
    p->uses_dynamic_rendering = uses_dynamic_rendering;
    return idx;
}

static void rg_touch_lifetime(r_rg_t *rg, uint32_t pass_idx, uint32_t res_id)
{
    r_rg_resource_t *r = &rg->resources[res_id];
    if (pass_idx < r->first_pass) {
        r->first_pass = pass_idx;
    }
    if (pass_idx > r->last_pass) {
        r->last_pass = pass_idx;
    }
}

bool R_RG_PassRead(r_rg_t *rg, uint32_t pass_idx, uint32_t res_id, r_rg_state_t state)
{
    if (!rg || pass_idx >= rg->pass_count || res_id >= rg->resource_count) {
        return false;
    }
    r_rg_pass_t *p = &rg->passes[pass_idx];
    if (p->read_count >= R_RG_MAX_PASS_IO) {
        return false;
    }
    p->reads[p->read_count++] = (r_rg_pass_access_t){
        .resource_id = res_id,
        .required_state = state,
    };
    rg_touch_lifetime(rg, pass_idx, res_id);
    return true;
}

bool R_RG_PassWrite(r_rg_t *rg, uint32_t pass_idx, uint32_t res_id, r_rg_state_t state)
{
    if (!rg || pass_idx >= rg->pass_count || res_id >= rg->resource_count) {
        return false;
    }
    r_rg_pass_t *p = &rg->passes[pass_idx];
    if (p->write_count >= R_RG_MAX_PASS_IO) {
        return false;
    }
    p->writes[p->write_count++] = (r_rg_pass_access_t){
        .resource_id = res_id,
        .required_state = state,
    };
    rg_touch_lifetime(rg, pass_idx, res_id);
    return true;
}

static uint32_t rg_pool_acquire_slot(r_rg_pool_t *pool,
                                     const r_rg_image_desc_t *desc,
                                     uint32_t first_pass,
                                     uint32_t last_pass,
                                     uint64_t frame_index,
                                     uint64_t now_ms,
                                     bool *out_was_aliased,
                                     r_rg_evict_fn_t on_evict,
                                     void *userdata)
{
    *out_was_aliased = false;
    if (!pool || pool->max_slots == 0) {
        return R_RG_INVALID_SLOT;
    }

    /* 1. Prefer exact-match slot whose active lifetime does not overlap [first_pass, last_pass]. */
    for (uint32_t i = 0; i < pool->max_slots; i++) {
        r_rg_pool_slot_t *s = &pool->slots[i];
        if (!s->occupied) {
            continue;
        }
        bool non_overlapping = (s->busy_until_pass == UINT32_MAX) || (s->busy_until_pass < first_pass);
        if (non_overlapping && rg_desc_exact(&s->desc, desc)) {
            if (s->busy_until_pass != UINT32_MAX && s->last_used_frame == frame_index) {
                *out_was_aliased = true;
            }
            s->busy_until_pass = last_pass;
            s->last_used_frame = frame_index;
            s->last_used_ms = now_ms;
            pool->reuse_hits++;
            return i;
        }
    }

    /* 2. Fall back to compatible superset usage slot that is non-overlapping. */
    for (uint32_t i = 0; i < pool->max_slots; i++) {
        r_rg_pool_slot_t *s = &pool->slots[i];
        if (!s->occupied) {
            continue;
        }
        bool non_overlapping = (s->busy_until_pass == UINT32_MAX) || (s->busy_until_pass < first_pass);
        if (non_overlapping && rg_desc_compatible(&s->desc, desc)) {
            if (s->busy_until_pass != UINT32_MAX && s->last_used_frame == frame_index) {
                *out_was_aliased = true;
            }
            s->busy_until_pass = last_pass;
            s->last_used_frame = frame_index;
            s->last_used_ms = now_ms;
            pool->reuse_hits++;
            return i;
        }
    }

    /* 3. Enforce byte budget by evicting oldest LRU unused slots (not used in this frame). */
    while (pool->max_bytes > 0 &&
           pool->live_bytes + desc->estimated_bytes > pool->max_bytes) {
        uint32_t lru_idx = R_RG_INVALID_SLOT;
        uint64_t lru_frame = UINT64_MAX;
        for (uint32_t i = 0; i < pool->max_slots; i++) {
            const r_rg_pool_slot_t *s = &pool->slots[i];
            if (!s->occupied || s->busy_until_pass != UINT32_MAX) {
                continue;
            }
            if (s->last_used_frame < lru_frame) {
                lru_frame = s->last_used_frame;
                lru_idx = i;
            }
        }
        if (lru_idx == R_RG_INVALID_SLOT) {
            break;
        }
        rg_pool_evict_slot(pool, lru_idx, false, on_evict, userdata);
    }

    /* 4. Allocate a free slot, or evict oldest LRU unused slot if pool is full. */
    uint32_t slot_idx = R_RG_INVALID_SLOT;
    for (uint32_t i = 0; i < pool->max_slots; i++) {
        if (!pool->slots[i].occupied) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx == R_RG_INVALID_SLOT) {
        uint64_t lru_frame = UINT64_MAX;
        for (uint32_t i = 0; i < pool->max_slots; i++) {
            const r_rg_pool_slot_t *s = &pool->slots[i];
            if (s->occupied && s->busy_until_pass == UINT32_MAX &&
                s->last_used_frame < lru_frame) {
                lru_frame = s->last_used_frame;
                slot_idx = i;
            }
        }
        if (slot_idx == R_RG_INVALID_SLOT) {
            return R_RG_INVALID_SLOT;
        }
        rg_pool_evict_slot(pool, slot_idx, false, on_evict, userdata);
    }

    r_rg_pool_slot_t *dst = &pool->slots[slot_idx];
    memset(dst, 0, sizeof(*dst));
    dst->occupied = true;
    dst->desc = *desc;
    dst->last_used_frame = frame_index;
    dst->last_used_ms = now_ms;
    dst->busy_until_pass = last_pass;
    pool->live_count++;
    pool->live_bytes += desc->estimated_bytes;
    pool->alloc_misses++;
    return slot_idx;
}

static inline bool rg_state_is_write(r_rg_state_t state)
{
    return state == R_RG_STATE_COLOR_WRITE ||
           state == R_RG_STATE_DEPTH_WRITE ||
           state == R_RG_STATE_COMPUTE_WRITE ||
           state == R_RG_STATE_TRANSFER_DST;
}

static void rg_emit_barrier(r_rg_t *rg, uint32_t pass_idx,
                            uint32_t res_id, r_rg_state_t target_state,
                            r_rg_state_t slot_state[R_RG_MAX_POOL_SLOTS])
{
    r_rg_resource_t *r = &rg->resources[res_id];
    const bool has_slot = (!r->is_external &&
                           r->physical_slot != R_RG_INVALID_SLOT &&
                           r->physical_slot < R_RG_MAX_POOL_SLOTS);
    r_rg_state_t prev_state = r->current_state;
    if (has_slot && prev_state == R_RG_STATE_UNDEFINED &&
        slot_state[r->physical_slot] != R_RG_STATE_UNDEFINED) {
        prev_state = slot_state[r->physical_slot];
    }

    const bool need_barrier = (prev_state != target_state) ||
                              (rg_state_is_write(target_state) && prev_state != R_RG_STATE_UNDEFINED);
    if (!need_barrier) {
        r->current_state = target_state;
        if (has_slot) {
            slot_state[r->physical_slot] = target_state;
        }
        return;
    }
    if (rg->barrier_count < R_RG_MAX_BARRIERS) {
        rg->barriers[rg->barrier_count++] = (r_rg_barrier_t){
            .pass_index = pass_idx,
            .resource_id = res_id,
            .physical_slot = r->physical_slot,
            .old_state = prev_state,
            .new_state = target_state,
        };
        rg->passes[pass_idx].barrier_count++;
    }
    r->current_state = target_state;
    if (has_slot) {
        slot_state[r->physical_slot] = target_state;
    }
}

bool R_RG_Compile(r_rg_t *rg, r_rg_pool_t *pool, uint64_t frame_index, uint64_t now_ms,
                  r_rg_evict_fn_t on_evict, void *userdata)
{
    if (!rg) {
        return false;
    }

    rg->barrier_count = 0;
    rg->aliased_resources = 0;
    rg->transient_resources = 0;
    rg->compiled = false;

    for (uint32_t i = 0; i < rg->resource_count; i++) {
        rg->resources[i].current_state = rg->resources[i].initial_state;
        if (!rg->resources[i].is_external) {
            rg->resources[i].physical_slot = R_RG_INVALID_SLOT;
        }
    }

    if (pool) {
        for (uint32_t i = 0; i < pool->max_slots; i++) {
            pool->slots[i].busy_until_pass = UINT32_MAX;
        }
    }

    /* Assign physical pool slots in first_pass chronological order so greedy
       interval aliasing maximizes reuse across non-overlapping transient targets. */
    uint32_t order[R_RG_MAX_RESOURCES];
    uint32_t order_count = 0;
    for (uint32_t i = 0; i < rg->resource_count; i++) {
        if (!rg->resources[i].is_external && rg->resources[i].first_pass != UINT32_MAX) {
            order[order_count++] = i;
        }
    }
    /* Insertion sort (zero allocation, tiny N <= 64) by first_pass ascending */
    for (uint32_t i = 1; i < order_count; i++) {
        uint32_t key = order[i];
        uint32_t key_fp = rg->resources[key].first_pass;
        int j = (int)i - 1;
        while (j >= 0 && rg->resources[order[j]].first_pass > key_fp) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }

    for (uint32_t i = 0; i < order_count; i++) {
        r_rg_resource_t *r = &rg->resources[order[i]];
        rg->transient_resources++;
        if (pool) {
            bool aliased = false;
            r->physical_slot = rg_pool_acquire_slot(
                pool, &r->desc, r->first_pass, r->last_pass,
                frame_index, now_ms, &aliased, on_evict, userdata);
            if (r->physical_slot == R_RG_INVALID_SLOT) {
                return false;
            }
            if (aliased) {
                rg->aliased_resources++;
            }
        }
    }

    r_rg_state_t slot_state[R_RG_MAX_POOL_SLOTS];
    for (uint32_t i = 0; i < R_RG_MAX_POOL_SLOTS; i++) {
        slot_state[i] = R_RG_STATE_UNDEFINED;
    }

    /* Compute batched pre-pass state transitions */
    for (uint32_t p = 0; p < rg->pass_count; p++) {
        r_rg_pass_t *pass = &rg->passes[p];
        pass->barrier_offset = rg->barrier_count;
        pass->barrier_count = 0;
        for (uint32_t i = 0; i < pass->read_count; i++) {
            rg_emit_barrier(rg, p, pass->reads[i].resource_id, pass->reads[i].required_state, slot_state);
        }
        for (uint32_t i = 0; i < pass->write_count; i++) {
            rg_emit_barrier(rg, p, pass->writes[i].resource_id, pass->writes[i].required_state, slot_state);
        }
    }

    rg->compiled = true;
    return true;
}
