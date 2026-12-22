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

#include "budget.h"

#include <stdlib.h>

void S_AudioBudget_RequestLoop(s_loop_reload_t *request, int slot_index,
                               size_t evicted_bytes, float gain)
{
    if (!evicted_bytes || !(gain > 0.0f) || slot_index < 0)
        return;
    if (!request->bytes || evicted_bytes < request->bytes) {
        request->slot_index = slot_index;
        request->bytes = evicted_bytes;
    }
}

bool S_AudioBudget_LoopFits(size_t bytes, size_t protected_bytes, size_t target)
{
    return bytes && (!target || (protected_bytes < target && bytes <= target - protected_bytes));
}

size_t S_AudioBudget_EffectiveTargetBytes(int budget_mb,
                                          int mem_pressure,
                                          bool aggressive_trim)
{
    if (budget_mb > 1024)
        budget_mb = 1024;

    if (budget_mb <= 0) {
        if (aggressive_trim)
            return 8u * 1024u * 1024u;
        if (mem_pressure >= 2)
            return 16u * 1024u * 1024u;
        if (mem_pressure == 1)
            return 32u * 1024u * 1024u;
        return 0; /* unlimited */
    }

    size_t base = (size_t)budget_mb * 1024u * 1024u;
    size_t target = base;
    if (mem_pressure >= 2)
        target = base / 2u;
    else if (mem_pressure == 1)
        target = (base * 3u) / 4u;
    if (aggressive_trim) {
        /* The normal 4 MiB trim floor must never relax a tighter budget. */
        size_t trim = base / 2u;
        if (trim < 4u * 1024u * 1024u)
            trim = 4u * 1024u * 1024u;
        if (trim < target)
            target = trim;
    }
    return target;
}

typedef struct {
    int         slot_index;
    size_t      bytes;
    uint64_t    last_used_seq;
    bool        prior_level;
} evict_cand_t;

static int cmp_evict_cand(const void *a, const void *b)
{
    const evict_cand_t *ca = (const evict_cand_t *)a;
    const evict_cand_t *cb = (const evict_cand_t *)b;

    /* Evict prior-level idle sounds strictly before current-level sounds. */
    if (ca->prior_level != cb->prior_level)
        return ca->prior_level ? -1 : 1;

    /* Evict least-recently-used first. */
    if (ca->last_used_seq < cb->last_used_seq)
        return -1;
    if (ca->last_used_seq > cb->last_used_seq)
        return 1;

    /* Tie-break by larger payload first to reach budget in fewer evictions. */
    if (ca->bytes > cb->bytes)
        return -1;
    if (ca->bytes < cb->bytes)
        return 1;

    return ca->slot_index - cb->slot_index;
}

size_t S_AudioBudget_SelectEvictions(const s_budget_item_t *items,
                                     size_t count,
                                     size_t target_bytes,
                                     bool evict_all_idle,
                                     int *out_evict_slots,
                                     size_t max_evict,
                                     size_t *out_freed_bytes)
{
    if (out_freed_bytes)
        *out_freed_bytes = 0;
    if (!items || count == 0 || !out_evict_slots || max_evict == 0)
        return 0;

    size_t total_bytes = 0;
    size_t idle_count = 0;
    for (size_t i = 0; i < count; i++) {
        total_bytes += items[i].bytes;
        if (!items[i].in_use && items[i].bytes > 0)
            idle_count++;
    }

    if (idle_count == 0)
        return 0;
    if (!evict_all_idle && (target_bytes == 0 || total_bytes <= target_bytes))
        return 0;

    evict_cand_t stack_cands[256];
    evict_cand_t *cands = stack_cands;
    if (idle_count > 256u) {
        cands = (evict_cand_t *)malloc(idle_count * sizeof(*cands));
        if (!cands)
            return 0;
    }

    size_t nc = 0;
    for (size_t i = 0; i < count; i++) {
        if (!items[i].in_use && items[i].bytes > 0) {
            cands[nc].slot_index = items[i].slot_index;
            cands[nc].bytes = items[i].bytes;
            cands[nc].last_used_seq = items[i].last_used_seq;
            cands[nc].prior_level = items[i].prior_level;
            nc++;
        }
    }

    qsort(cands, nc, sizeof(*cands), cmp_evict_cand);

    size_t out_n = 0;
    size_t freed = 0;
    for (size_t i = 0; i < nc && out_n < max_evict; i++) {
        if (!evict_all_idle && total_bytes - freed <= target_bytes)
            break;
        out_evict_slots[out_n++] = cands[i].slot_index;
        freed += cands[i].bytes;
    }

    if (cands != stack_cands)
        free(cands);
    if (out_freed_bytes)
        *out_freed_bytes = freed;
    return out_n;
}
