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
 * Cross-map LRU texture/asset retention budget manager (PERF-11).
 *
 * Allows non-permanent map textures to survive map transitions (e.g. base1 ->
 * base2 or map restart) up to a strict VRAM/RSS byte cap, evicting oldest
 * unused registrations first and immediately invalidating on mod/FS/video
 * restarts.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t    item_index;
    uint32_t    last_registration_seq;
    uint64_t    estimated_bytes;
    bool        keep;
} r_lru_candidate_t;

/* Decide which unreferenced items (`last_registration_seq != current_seq`) to
   retain across map transitions under `budget_bytes`.
   Sets `candidates[i].keep = true` for newest-used items fitting within budget,
   and `false` for items that must be freed immediately.
   Returns total retained bytes. */
uint64_t R_TexLru_SelectRetained(r_lru_candidate_t *candidates,
                                 uint32_t count,
                                 uint64_t budget_bytes,
                                 uint32_t *out_retained_count,
                                 uint32_t *out_evicted_count);

/* Global filesystem/mod generation counter incremented on FS_Restart so any
   retained cross-map textures are strictly invalidated across mod switches. */
void     R_TexLru_BumpFsGeneration(void);
uint64_t R_TexLru_GetFsGeneration(void);

/* Default retention budget scaled by architecture (32-bit vs 64-bit) & VRAM. */
uint64_t R_TexLru_DefaultBudgetBytes(bool is_64bit, uint32_t vram_mib);

#ifdef __cplusplus
}
#endif
