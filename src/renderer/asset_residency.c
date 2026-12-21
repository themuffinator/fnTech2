/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * PERF-13: Unified AssetResidency table (listAssetResidency), progressive
 * texture mip streaming priority & LRU budget queue, and adaptive shadow
 * tier + dual-watermark VRAM hysteresis.
 */

#include "renderer/asset_residency.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static r_asset_cat_stats_t  r_res_cats[R_ASSET_CAT_COUNT];
static uint64_t             r_res_vram_usage;
static uint64_t             r_res_vram_budget;

static r_mip_stream_entry_t r_mip_entries[R_MIP_STREAM_MAX_ENTRIES];
static uint32_t             r_mip_count;
static uint32_t             r_mip_demotions;

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_mipStreaming;
static cvar_t *r_textureMemoryLimit;
static bool    r_res_cvars_registered;

static void R_ListAssetResidency_f(void)
{
    R_AssetResidency_PrintReport();
}
#endif

const char *R_AssetResidency_CategoryName(r_asset_category_t cat)
{
    switch (cat) {
    case R_ASSET_CAT_TEXTURES:    return "textures";
    case R_ASSET_CAT_MODELS:      return "models";
    case R_ASSET_CAT_SHADOWS:     return "shadows";
    case R_ASSET_CAT_VOLUMETRICS: return "volumetrics";
    case R_ASSET_CAT_AUDIO:       return "audio";
    default:                      return "unknown";
    }
}

void R_AssetResidency_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_res_cvars_registered) {
        return;
    }
    r_mipStreaming = Cvar_Get("r_mipStreaming", "0", CVAR_ARCHIVE);
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8)
    r_textureMemoryLimit = Cvar_Get("r_textureMemoryLimit", "512", CVAR_ARCHIVE);
#else
    r_textureMemoryLimit = Cvar_Get("r_textureMemoryLimit", "192", CVAR_ARCHIVE);
#endif
    Cmd_AddCommand("listAssetResidency", R_ListAssetResidency_f);
    r_res_cvars_registered = true;
#endif
}

void R_AssetResidency_Init(void)
{
    R_AssetResidency_RegisterCvars();
    memset(r_res_cats, 0, sizeof(r_res_cats));
    r_res_vram_usage = 0;
    r_res_vram_budget = 0;
    R_MipStream_Reset();
}

void R_AssetResidency_Shutdown(void)
{
    memset(r_res_cats, 0, sizeof(r_res_cats));
    R_MipStream_Reset();
}

void R_AssetResidency_SetCategory(r_asset_category_t cat,
                                  uint64_t ram_bytes,
                                  uint64_t vram_bytes,
                                  uint32_t item_count,
                                  uint32_t eviction_count,
                                  uint64_t budget_bytes)
{
    if ((unsigned)cat >= R_ASSET_CAT_COUNT) {
        return;
    }
    r_res_cats[cat].ram_bytes = ram_bytes;
    r_res_cats[cat].vram_bytes = vram_bytes;
    r_res_cats[cat].item_count = item_count;
    r_res_cats[cat].eviction_count = eviction_count;
    r_res_cats[cat].budget_bytes = budget_bytes;
}

void R_AssetResidency_SetDeviceVramPressure(uint64_t usage_bytes, uint64_t budget_bytes)
{
    r_res_vram_usage = usage_bytes;
    r_res_vram_budget = budget_bytes;
}

void R_AssetResidency_GetSnapshot(r_asset_residency_snapshot_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < R_ASSET_CAT_COUNT; ++i) {
        out->categories[i] = r_res_cats[i];
        out->total_ram_bytes += r_res_cats[i].ram_bytes;
        out->total_vram_bytes += r_res_cats[i].vram_bytes;
        out->total_evictions += r_res_cats[i].eviction_count;
    }
    out->vram_device_usage_bytes = r_res_vram_usage;
    out->vram_device_budget_bytes = r_res_vram_budget;
    if (r_res_vram_budget > 0) {
        out->vram_pressure_pct =
            (float)((double)r_res_vram_usage * 100.0 / (double)r_res_vram_budget);
    }
}

void R_AssetResidency_PrintReport(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_asset_residency_snapshot_t snap;
    R_AssetResidency_GetSnapshot(&snap);
    r_mip_stream_stats_t ms;
    R_MipStream_GetStats(&ms);

    Com_Printf("AssetResidency (PERF-13): total RAM=%.2f MB, VRAM=%.2f MB, evictions=%u\n",
               (double)snap.total_ram_bytes / (1024.0 * 1024.0),
               (double)snap.total_vram_bytes / (1024.0 * 1024.0),
               snap.total_evictions);
    for (int i = 0; i < R_ASSET_CAT_COUNT; ++i) {
        const r_asset_cat_stats_t *c = &snap.categories[i];
        Com_Printf("  %-12s items=%-5u RAM=%7.2f MB  VRAM=%7.2f MB  budget=%7.2f MB  evict=%u\n",
                   R_AssetResidency_CategoryName((r_asset_category_t)i),
                   c->item_count,
                   (double)c->ram_bytes / (1024.0 * 1024.0),
                   (double)c->vram_bytes / (1024.0 * 1024.0),
                   (double)c->budget_bytes / (1024.0 * 1024.0),
                   c->eviction_count);
    }
    if (snap.vram_device_budget_bytes > 0) {
        Com_Printf("  Device VRAM: %.2f / %.2f MB (%.1f%%)\n",
                   (double)snap.vram_device_usage_bytes / (1024.0 * 1024.0),
                   (double)snap.vram_device_budget_bytes / (1024.0 * 1024.0),
                   snap.vram_pressure_pct);
    }
    Com_Printf("  MipStreaming: %s (ceil=%d px, limit=%.0f MB, resident=%.2f MB, full=%u, tail=%u, demotions=%u)\n",
               ms.enabled ? "on" : "off",
               ms.entry_ceil_dim,
               (double)ms.memory_limit_bytes / (1024.0 * 1024.0),
               (double)ms.resident_bytes / (1024.0 * 1024.0),
               ms.full_res_count,
               ms.tail_only_count,
               ms.demotion_count);
#endif
}

size_t R_AssetResidency_FormatTelemetryJson(char *buf, size_t buf_size)
{
    if (!buf || !buf_size) {
        return 0;
    }
    r_asset_residency_snapshot_t snap;
    R_AssetResidency_GetSnapshot(&snap);
    r_mip_stream_stats_t ms;
    R_MipStream_GetStats(&ms);

    int n = Q_snprintf(
        buf, buf_size,
        "{\"ram_bytes\":%llu,\"vram_bytes\":%llu,\"evictions\":%u,"
        "\"vram_pressure_pct\":%.1f,"
        "\"mip_streaming\":%d,\"mip_full\":%u,\"mip_tail\":%u,\"mip_demotions\":%u,"
        "\"textures_vram\":%llu,\"models_vram\":%llu,\"shadows_vram\":%llu,"
        "\"volumetrics_vram\":%llu,\"audio_ram\":%llu}",
        (unsigned long long)snap.total_ram_bytes,
        (unsigned long long)snap.total_vram_bytes,
        snap.total_evictions,
        snap.vram_pressure_pct,
        ms.enabled ? 1 : 0,
        ms.full_res_count,
        ms.tail_only_count,
        ms.demotion_count,
        (unsigned long long)snap.categories[R_ASSET_CAT_TEXTURES].vram_bytes,
        (unsigned long long)snap.categories[R_ASSET_CAT_MODELS].vram_bytes,
        (unsigned long long)snap.categories[R_ASSET_CAT_SHADOWS].vram_bytes,
        (unsigned long long)snap.categories[R_ASSET_CAT_VOLUMETRICS].vram_bytes,
        (unsigned long long)snap.categories[R_ASSET_CAT_AUDIO].ram_bytes);
    return (n > 0) ? (size_t)min(n, (int)buf_size - 1) : 0;
}

bool R_MipStream_IsEnabled(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_mipStreaming) {
        r_mipStreaming = Cvar_FindVar("r_mipStreaming");
    }
    return r_mipStreaming && (r_mipStreaming->integer != 0);
#else
    return false;
#endif
}

int R_MipStream_EntryCeiling(void)
{
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8)
    return R_MIP_ENTRY_CEIL_64BIT;
#else
    return R_MIP_ENTRY_CEIL_32BIT;
#endif
}

uint64_t R_MipStream_GetBudgetBytes(void)
{
    uint64_t mb = 512ULL;
#if !(defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8))
    mb = 192ULL;
#endif
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_textureMemoryLimit) {
        r_textureMemoryLimit = Cvar_FindVar("r_textureMemoryLimit");
    }
    if (r_textureMemoryLimit && r_textureMemoryLimit->integer > 0) {
        mb = (uint64_t)Q_clip(r_textureMemoryLimit->integer, 32, 4096);
    }
#endif
#if !(defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8))
    /* Hard 32-bit VA ceiling guard */
    if (mb > 384ULL) {
        mb = 384ULL;
    }
#endif
    return mb * 1024ULL * 1024ULL;
}

#define R_MIP_HASH_CAP  8192u
#define R_MIP_HASH_MASK (R_MIP_HASH_CAP - 1u)
/* 0 = empty, 1..R_MIP_STREAM_MAX_ENTRIES = slot + 1 (backward-shift deletion, no tombstones) */
static uint16_t r_mip_hash[R_MIP_HASH_CAP];

static inline uint32_t r_mip_hash_handle(qhandle_t handle)
{
    uint32_t h = (uint32_t)handle;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h & R_MIP_HASH_MASK;
}

static void r_mip_hash_insert(qhandle_t handle, uint32_t slot_idx)
{
    uint32_t pos = r_mip_hash_handle(handle);
    for (uint32_t p = 0; p < R_MIP_HASH_CAP; ++p) {
        uint32_t idx = (pos + p) & R_MIP_HASH_MASK;
        uint16_t v = r_mip_hash[idx];
        if (v == 0u || r_mip_entries[v - 1u].handle == handle) {
            r_mip_hash[idx] = (uint16_t)(slot_idx + 1u);
            return;
        }
    }
}

static void r_mip_hash_remove(qhandle_t handle)
{
    uint32_t pos = r_mip_hash_handle(handle);
    uint32_t hole = UINT32_MAX;
    for (uint32_t p = 0; p < R_MIP_HASH_CAP; ++p) {
        uint32_t idx = (pos + p) & R_MIP_HASH_MASK;
        uint16_t v = r_mip_hash[idx];
        if (v == 0u) {
            return;
        }
        if (r_mip_entries[v - 1u].handle == handle) {
            hole = idx;
            break;
        }
    }
    if (hole == UINT32_MAX) {
        return;
    }

    /* Backward-shift subsequent cluster entries so no tombstones accumulate. */
    uint32_t scan = (hole + 1u) & R_MIP_HASH_MASK;
    for (uint32_t p = 1; p < R_MIP_HASH_CAP; ++p) {
        uint16_t v = r_mip_hash[scan];
        if (v == 0u) {
            break;
        }
        uint32_t home = r_mip_hash_handle(r_mip_entries[v - 1u].handle);
        uint32_t dist_home = (scan - home) & R_MIP_HASH_MASK;
        uint32_t dist_hole = (scan - hole) & R_MIP_HASH_MASK;
        if (dist_home >= dist_hole) {
            r_mip_hash[hole] = v;
            hole = scan;
        }
        scan = (scan + 1u) & R_MIP_HASH_MASK;
    }
    r_mip_hash[hole] = 0u;
}

void R_MipStream_Reset(void)
{
    memset(r_mip_entries, 0, sizeof(r_mip_entries));
    memset(r_mip_hash, 0, sizeof(r_mip_hash));
    r_mip_count = 0;
    r_mip_demotions = 0;
}

static r_mip_stream_entry_t *r_mip_find(qhandle_t handle)
{
    if (handle <= 0) {
        return NULL;
    }
    uint32_t pos = r_mip_hash_handle(handle);
    for (uint32_t p = 0; p < R_MIP_HASH_CAP; ++p) {
        uint32_t idx = (pos + p) & R_MIP_HASH_MASK;
        uint16_t v = r_mip_hash[idx];
        if (v == 0u) {
            return NULL;
        }
        r_mip_stream_entry_t *e = &r_mip_entries[v - 1u];
        if (e->in_use && e->handle == handle) {
            return e;
        }
    }
    return NULL;
}

void R_MipStream_RegisterTexture(qhandle_t handle, const char *name,
                                 int full_w, int full_h,
                                 int resident_w, int resident_h,
                                 uint32_t tail_bytes, uint32_t full_bytes,
                                 bool full_resident)
{
    if (handle <= 0) {
        return;
    }
    r_mip_stream_entry_t *e = r_mip_find(handle);
    uint32_t slot_idx = 0;
    if (!e) {
        for (uint32_t i = 0; i < r_mip_count; ++i) {
            if (!r_mip_entries[i].in_use) {
                e = &r_mip_entries[i];
                slot_idx = i;
                break;
            }
        }
        if (!e) {
            if (r_mip_count >= R_MIP_STREAM_MAX_ENTRIES) {
                return;
            }
            slot_idx = r_mip_count++;
            e = &r_mip_entries[slot_idx];
        }
    } else {
        slot_idx = (uint32_t)(e - r_mip_entries);
    }
    memset(e, 0, sizeof(*e));
    e->in_use = true;
    e->handle = handle;
    if (name) {
        Q_strlcpy(e->name, name, sizeof(e->name));
    }
    e->full_width = max(full_w, 1);
    e->full_height = max(full_h, 1);
    e->resident_width = max(resident_w, 1);
    e->resident_height = max(resident_h, 1);
    e->tail_bytes = tail_bytes;
    e->full_bytes = max(full_bytes, tail_bytes);
    e->state = full_resident ? R_MIP_STATE_FULL_RES : R_MIP_STATE_TAIL_ONLY;
    e->priority = full_resident ? 0.0f : 1.0f;
    r_mip_hash_insert(handle, slot_idx);
}

void R_MipStream_UnregisterTexture(qhandle_t handle)
{
    r_mip_stream_entry_t *e = r_mip_find(handle);
    if (e) {
        r_mip_hash_remove(handle);
        e->in_use = false;
    }
}

void R_MipStream_Touch(qhandle_t handle, float distance, uint64_t frame_num)
{
    r_mip_stream_entry_t *e = r_mip_find(handle);
    if (!e) {
        return;
    }
    float d = max(distance, 16.0f);
    float p = 1024.0f / d;
    if (frame_num > e->last_used_frame) {
        /* Decay priority from earlier frames so distant textures do not stay pinned forever */
        e->priority = p;
    } else if (p > e->priority) {
        e->priority = p;
    }
    e->last_used_frame = frame_num;
}

bool R_MipStream_PopNextUpgradeBudgeted(uint64_t budget_bytes, uint64_t frame_num,
                                        qhandle_t *out_handle,
                                        char *out_name, size_t name_size)
{
    uint64_t current_resident = 0;
    if (budget_bytes > 0) {
        for (uint32_t i = 0; i < r_mip_count; ++i) {
            const r_mip_stream_entry_t *e = &r_mip_entries[i];
            if (!e->in_use) {
                continue;
            }
            /* Count in-flight STREAMING entries at full_bytes so concurrent
             * async worker decodes cannot overshoot the budget watermark. */
            current_resident += (e->state != R_MIP_STATE_TAIL_ONLY)
                                    ? e->full_bytes : e->tail_bytes;
        }
    }

    /* 92% upgrade headroom ceiling prevents upgrade -> immediate-evict thrash */
    const uint64_t upgrade_ceil = (budget_bytes > 0)
                                      ? ((budget_bytes * 92ULL) / 100ULL)
                                      : 0ULL;

    r_mip_stream_entry_t *best = NULL;
    float best_score = -1.0f;
    for (uint32_t i = 0; i < r_mip_count; ++i) {
        r_mip_stream_entry_t *e = &r_mip_entries[i];
        if (!e->in_use || e->state != R_MIP_STATE_TAIL_ONLY) {
            continue;
        }
        const uint64_t delta = (e->full_bytes > e->tail_bytes)
                                   ? (uint64_t)(e->full_bytes - e->tail_bytes) : 0ULL;
        if (budget_bytes > 0) {
            /* Respect cooldown after LRU demotion unless player moved very close */
            const bool urgent_near = (e->last_used_frame + 4u >= frame_num) &&
                                     (e->priority >= 4.0f);
            if (e->demoted_frame > 0 && frame_num < e->demoted_frame + 120u &&
                !urgent_near) {
                continue;
            }
            if (current_resident + delta > upgrade_ceil) {
                continue;
            }
        }
        float recency = (e->last_used_frame + 4u >= frame_num) ? 2.0f : 0.25f;
        float score = (e->priority + 0.01f) * recency;
        if (score > best_score) {
            best_score = score;
            best = e;
        }
    }
    if (!best) {
        return false;
    }
    best->state = R_MIP_STATE_STREAMING;
    if (out_handle) {
        *out_handle = best->handle;
    }
    if (out_name && name_size) {
        Q_strlcpy(out_name, best->name, name_size);
    }
    return true;
}

bool R_MipStream_PopNextUpgrade(uint64_t frame_num, qhandle_t *out_handle,
                                char *out_name, size_t name_size)
{
    uint64_t budget = R_MipStream_IsEnabled() ? R_MipStream_GetBudgetBytes() : 0ULL;
    return R_MipStream_PopNextUpgradeBudgeted(budget, frame_num, out_handle,
                                              out_name, name_size);
}

void R_MipStream_CancelUpgrade(qhandle_t handle)
{
    r_mip_stream_entry_t *e = r_mip_find(handle);
    if (e && e->state == R_MIP_STATE_STREAMING) {
        e->state = R_MIP_STATE_TAIL_ONLY;
    }
}

void R_MipStream_CancelUpgradeWithBackoff(qhandle_t handle, uint64_t frame_num)
{
    r_mip_stream_entry_t *e = r_mip_find(handle);
    if (e && e->state == R_MIP_STATE_STREAMING) {
        e->state = R_MIP_STATE_TAIL_ONLY;
        e->demoted_frame = max(frame_num, 1ULL);
        e->priority = 0.0f;
    }
}

void R_MipStream_MarkFullResident(qhandle_t handle, uint64_t frame_num)
{
    r_mip_stream_entry_t *e = r_mip_find(handle);
    if (!e) {
        return;
    }
    e->state = R_MIP_STATE_FULL_RES;
    e->resident_width = e->full_width;
    e->resident_height = e->full_height;
    e->last_used_frame = frame_num;
    e->demoted_frame = 0;
    e->priority = 0.0f;
}

uint32_t R_MipStream_EnforceBudget(uint64_t budget_bytes, uint64_t frame_num,
                                   qhandle_t *out_demoted, uint32_t max_demoted)
{
    if (budget_bytes == 0) {
        return 0;
    }
    uint64_t resident = 0;
    for (uint32_t i = 0; i < r_mip_count; ++i) {
        const r_mip_stream_entry_t *e = &r_mip_entries[i];
        if (!e->in_use) {
            continue;
        }
        resident += (e->state == R_MIP_STATE_FULL_RES) ? e->full_bytes : e->tail_bytes;
    }
    if (resident <= budget_bytes) {
        return 0;
    }

    uint32_t demoted = 0;
    while (resident > budget_bytes && (!out_demoted || demoted < max_demoted)) {
        r_mip_stream_entry_t *victim = NULL;
        uint64_t oldest = UINT64_MAX;
        for (uint32_t i = 0; i < r_mip_count; ++i) {
            r_mip_stream_entry_t *e = &r_mip_entries[i];
            if (!e->in_use || e->state != R_MIP_STATE_FULL_RES) {
                continue;
            }
            if (e->full_bytes <= e->tail_bytes) {
                continue;
            }
            /* Avoid thrashing textures actively touched on this exact frame unless forced */
            uint64_t key = e->last_used_frame + ((e->last_used_frame >= frame_num) ? 1000000ULL : 0ULL);
            if (key < oldest) {
                oldest = key;
                victim = e;
            }
        }
        if (!victim) {
            break;
        }
        uint64_t saved = victim->full_bytes - victim->tail_bytes;
        victim->state = R_MIP_STATE_TAIL_ONLY;
        int ceil_dim = R_MipStream_EntryCeiling();
        int rw = victim->full_width;
        int rh = victim->full_height;
        while (rw > ceil_dim || rh > ceil_dim) {
            rw = max(rw >> 1, 1);
            rh = max(rh >> 1, 1);
        }
        victim->resident_width = rw;
        victim->resident_height = rh;
        victim->demoted_frame = max(frame_num, 1ULL);
        victim->priority = 0.0f;
        resident = (resident > saved) ? (resident - saved) : 0;
        r_mip_demotions++;
        if (out_demoted) {
            out_demoted[demoted] = victim->handle;
        }
        demoted++;
    }
    return demoted;
}

void R_MipStream_GetStats(r_mip_stream_stats_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->enabled = R_MipStream_IsEnabled();
    out->entry_ceil_dim = R_MipStream_EntryCeiling();
    out->memory_limit_bytes = R_MipStream_GetBudgetBytes();
    out->demotion_count = r_mip_demotions;

    for (uint32_t i = 0; i < r_mip_count; ++i) {
        const r_mip_stream_entry_t *e = &r_mip_entries[i];
        if (!e->in_use) {
            continue;
        }
        out->tracked_count++;
        if (e->state == R_MIP_STATE_FULL_RES) {
            out->full_res_count++;
            out->resident_bytes += e->full_bytes;
        } else {
            out->tail_only_count++;
            out->resident_bytes += e->tail_bytes;
            if (e->state == R_MIP_STATE_TAIL_ONLY) {
                out->pending_upgrades++;
            }
        }
    }
}

static int r_shadow_clamp_pow2_tier(int res, int min_res, int max_res)
{
    static const int tiers[] = { 128, 256, 512, 1024, 2048 };
    int lo = max(min_res, 128);
    int hi = min(max_res, 2048);
    int clamped = Q_clip(res, lo, hi);
    int best = tiers[0];
    for (size_t i = 0; i < q_countof(tiers); ++i) {
        if (tiers[i] >= lo && tiers[i] <= hi) {
            if (tiers[i] <= clamped) {
                best = tiers[i];
            }
        }
    }
    return best;
}

int R_ShadowBudget_SelectAdaptiveTier(float light_radius, float view_dist,
                                      int current_res, uint32_t frames_held,
                                      int min_res, int max_res,
                                      int vram_step_down,
                                      uint32_t *out_next_frames_held)
{
    /* Screen-coverage proxy = radius / max(view_dist, 64) */
    const float rad = max(light_radius, 32.0f);
    const float dist = max(view_dist, 64.0f);
    const float ratio = rad / dist;

    int base_desired = 128;
    if (ratio >= 0.85f)      base_desired = 2048;
    else if (ratio >= 0.45f) base_desired = 1024;
    else if (ratio >= 0.22f) base_desired = 512;
    else if (ratio >= 0.10f) base_desired = 256;
    else                     base_desired = 128;

    /* Apply dual-watermark VRAM pressure step-down to distant lights */
    int step = Q_clip(vram_step_down, 0, 3);
    int desired = base_desired;
    bool vram_forced_down = false;
    if (step > 0 && ratio < 0.70f) {
        desired >>= step;
        vram_forced_down = (desired < base_desired);
    }

    desired = r_shadow_clamp_pow2_tier(desired, min_res, max_res);

    if (current_res <= 0) {
        if (out_next_frames_held) *out_next_frames_held = 0;
        return desired;
    }

    int cur = r_shadow_clamp_pow2_tier(current_res, min_res, max_res);
    if (desired == cur) {
        /* Reset pending-transition hold counter whenever desired matches current */
        if (out_next_frames_held) *out_next_frames_held = 0u;
        return cur;
    }

    /* Spatial +/-10% deadband around tier boundaries to prevent jitter-induced transitions
     * (bypassed when VRAM pressure actively forces a step-down so auto-budget can act). */
    if (desired > cur) {
        float up_thresh = 0.0f;
        if (cur <= 128)      up_thresh = 0.10f * 1.10f;
        else if (cur <= 256) up_thresh = 0.22f * 1.10f;
        else if (cur <= 512) up_thresh = 0.45f * 1.10f;
        else                 up_thresh = 0.85f * 1.10f;
        if (ratio < up_thresh) {
            if (out_next_frames_held) *out_next_frames_held = 0u;
            return cur;
        }
    } else if (!vram_forced_down) {
        float down_thresh = 1.0f;
        if (cur >= 2048)     down_thresh = 0.85f * 0.90f;
        else if (cur >= 1024) down_thresh = 0.45f * 0.90f;
        else if (cur >= 512) down_thresh = 0.22f * 0.90f;
        else                 down_thresh = 0.10f * 0.90f;
        if (ratio > down_thresh) {
            if (out_next_frames_held) *out_next_frames_held = 0u;
            return cur;
        }
    }

    /* Consecutive-frame hysteresis hold to guarantee 0 cache-thrash oscillation */
    const uint32_t hold_min = (desired < cur) ? 30u : 24u;
    if (frames_held + 1u < hold_min) {
        if (out_next_frames_held) *out_next_frames_held = frames_held + 1u;
        return cur;
    }

    /* Step at most one power-of-two tier per transition */
    int next = (desired > cur) ? (cur << 1) : (cur >> 1);
    next = r_shadow_clamp_pow2_tier(next, min_res, max_res);
    if (out_next_frames_held) {
        *out_next_frames_held = 0u;
    }
    return next;
}

int R_ShadowBudget_UpdateVramWatermark(r_shadow_vram_budget_state_t *st,
                                       float vram_usage_ratio,
                                       bool auto_budget_enabled)
{
    if (!st) {
        return 0;
    }
    st->last_pressure_ratio = Q_clipf(vram_usage_ratio, 0.0f, 1.5f);
    if (!auto_budget_enabled) {
        st->pressure_tier_step = 0;
        st->frames_in_state = 0;
        st->last_band = 0;
        return 0;
    }

    /* Dual watermark: step down above 90%, recover only below 80% after consecutive hold
     * within the SAME band (prevents 1-frame spike from inheriting recovery count). */
    if (st->last_pressure_ratio >= 0.90f) {
        if (st->last_band != 1) {
            st->frames_in_state = 0;
            st->last_band = 1;
        }
        st->frames_in_state++;
        if (st->pressure_tier_step < 3 && st->frames_in_state >= 12u) {
            st->pressure_tier_step++;
            st->frames_in_state = 0;
            st->transitions++;
        }
    } else if (st->last_pressure_ratio <= 0.80f) {
        if (st->last_band != -1) {
            st->frames_in_state = 0;
            st->last_band = -1;
        }
        st->frames_in_state++;
        if (st->pressure_tier_step > 0 && st->frames_in_state >= 45u) {
            st->pressure_tier_step--;
            st->frames_in_state = 0;
            st->transitions++;
        }
    } else {
        /* Deadband (80..90%): reset consecutive pressure/recovery counter */
        st->frames_in_state = 0;
        st->last_band = 0;
    }
    return st->pressure_tier_step;
}
