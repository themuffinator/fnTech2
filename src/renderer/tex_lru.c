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

#include "renderer/tex_lru.h"

#include <stdlib.h>

static uint64_t g_tex_lru_fs_generation = 1;

static int tex_lru_cmp_newest_first(const void *a, const void *b)
{
    const r_lru_candidate_t *ca = (const r_lru_candidate_t *)a;
    const r_lru_candidate_t *cb = (const r_lru_candidate_t *)b;
    if (ca->last_registration_seq != cb->last_registration_seq) {
        return (cb->last_registration_seq > ca->last_registration_seq) ? 1 : -1;
    }
    if (ca->estimated_bytes != cb->estimated_bytes) {
        return (ca->estimated_bytes < cb->estimated_bytes) ? -1 : 1;
    }
    return (ca->item_index < cb->item_index) ? -1 : (ca->item_index > cb->item_index ? 1 : 0);
}

uint64_t R_TexLru_SelectRetained(r_lru_candidate_t *candidates,
                                 uint32_t count,
                                 uint64_t budget_bytes,
                                 uint32_t *out_retained_count,
                                 uint32_t *out_evicted_count)
{
    uint32_t retained = 0;
    uint32_t evicted = 0;
    uint64_t used = 0;

    if (!candidates || count == 0) {
        if (out_retained_count) *out_retained_count = 0;
        if (out_evicted_count) *out_evicted_count = 0;
        return 0;
    }

    if (budget_bytes == 0) {
        for (uint32_t i = 0; i < count; i++) {
            candidates[i].keep = false;
        }
        if (out_retained_count) *out_retained_count = 0;
        if (out_evicted_count) *out_evicted_count = count;
        return 0;
    }

    qsort(candidates, count, sizeof(*candidates), tex_lru_cmp_newest_first);

    for (uint32_t i = 0; i < count; i++) {
        uint64_t sz = candidates[i].estimated_bytes;
        if (sz <= budget_bytes && used <= budget_bytes - sz) {
            candidates[i].keep = true;
            used += sz;
            retained++;
        } else {
            candidates[i].keep = false;
            evicted++;
        }
    }

    if (out_retained_count) *out_retained_count = retained;
    if (out_evicted_count) *out_evicted_count = evicted;
    return used;
}

void R_TexLru_BumpFsGeneration(void)
{
    g_tex_lru_fs_generation++;
}

uint64_t R_TexLru_GetFsGeneration(void)
{
    return g_tex_lru_fs_generation;
}

uint64_t R_TexLru_DefaultBudgetBytes(bool is_64bit, uint32_t vram_mib)
{
    if (!is_64bit) {
        /* 32-bit VA space: keep cross-map retention conservative (64 MiB max) */
        return 64ULL * 1024ULL * 1024ULL;
    }
    if (vram_mib > 0 && vram_mib <= 2048u) {
        return 96ULL * 1024ULL * 1024ULL;
    }
    if (vram_mib > 0 && vram_mib <= 4096u) {
        return 192ULL * 1024ULL * 1024ULL;
    }
    return 256ULL * 1024ULL * 1024ULL;
}
