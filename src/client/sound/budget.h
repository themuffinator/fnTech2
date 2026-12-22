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
 * Bounded audio memory budget & LRU idle-sample eviction policy (AUD-04).
 * Pure, standalone C99 helper for deterministic unit testing and live eviction.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int         slot_index;
    size_t      bytes;
    uint64_t    last_used_seq;
    bool        in_use;             /* active channel or pending playsound -> NEVER evict */
    bool        prior_level;        /* registration_sequence != current -> evict first */
} s_budget_item_t;

/* Gather at most one audible cache miss per sound update. The smallest
 * payload wins so an oversized loop cannot starve other audible sounds. */
typedef struct {
    size_t      bytes;
    int         slot_index;
} s_loop_reload_t;

void S_AudioBudget_RequestLoop(s_loop_reload_t *request, int slot_index,
                               size_t evicted_bytes, float gain);
bool S_AudioBudget_LoopFits(size_t bytes, size_t protected_bytes, size_t target);

/* Compute effective byte cap given configured budget_mb, memory pressure level
 * (0=normal, 1=elevated, 2=critical), and aggressive OS low-memory trim flag.
 * Returns 0 when unconstrained (and not aggressive). */
size_t S_AudioBudget_EffectiveTargetBytes(int budget_mb,
                                          int mem_pressure,
                                          bool aggressive_trim);

/* Select slot indices to evict from `items[0..count-1]` so resident bytes drop
 * to <= `target_bytes` (or all idle prior-level/idle items when `evict_all_idle`).
 * Strictly preserves every item with `in_use == true`.
 * Writes selected slot indices to `out_evict_slots[0..max_evict-1]` in eviction
 * order (prior-level oldest first, then current-level oldest) and returns count. */
size_t S_AudioBudget_SelectEvictions(const s_budget_item_t *items,
                                     size_t count,
                                     size_t target_bytes,
                                     bool evict_all_idle,
                                     int *out_evict_slots,
                                     size_t max_evict,
                                     size_t *out_freed_bytes);

#ifdef __cplusplus
}
#endif
