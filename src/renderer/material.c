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
 * REND-10: Unified legacy + PBR material registry, zero-config companion
 * discovery & ORM packing, .mat / extended .script overrides, bounded
 * heuristic stock PBR synthesis, job-parallelized tangent frame generation,
 * clean-room energy-compensated Cook-Torrance GGX math, split-sum IBL BRDF
 * LUT & skybox GGX prefiltering, and auto-synthesized box-parallax probes.
 */

#include "renderer/material.h"
#include "common/jobs.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "renderer/tex_lru.h"
#include "system/system.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#include <intrin.h>
static volatile long r_pbr_ext_spinlock = 0;
static inline void r_pbr_ext_lock(void)
{
    while (_InterlockedExchange(&r_pbr_ext_spinlock, 1L) != 0L) {
        _mm_pause();
    }
}
static inline void r_pbr_ext_unlock(void)
{
    _InterlockedExchange(&r_pbr_ext_spinlock, 0L);
}
#else
static volatile int r_pbr_ext_spinlock = 0;
static inline void r_pbr_ext_lock(void)
{
    while (__atomic_test_and_set(&r_pbr_ext_spinlock, __ATOMIC_ACQUIRE)) {
    }
}
static inline void r_pbr_ext_unlock(void)
{
    __atomic_clear(&r_pbr_ext_spinlock, __ATOMIC_RELEASE);
}
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define R_MAT_MISS_SLOTS    4096u
#define R_MAT_STEM_BUCKETS  4096u

typedef struct {
    uint64_t hash;
    uint8_t  type;
    bool     occupied;
} r_mat_miss_entry_t;

#define R_MAT_HANDLE_HASH_CAP  8192u
#define R_MAT_HANDLE_HASH_MASK (R_MAT_HANDLE_HASH_CAP - 1u)
/* 0 = empty, UINT16_MAX = tombstone, 1..R_MATERIAL_MAX_ENTRIES = slot + 1 */
static uint16_t r_mat_handle_hash[R_MAT_HANDLE_HASH_CAP];

static inline uint32_t r_mat_hash_handle(qhandle_t handle)
{
    uint32_t h = (uint32_t)handle;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h & R_MAT_HANDLE_HASH_MASK;
}

static r_material_t          r_materials[R_MATERIAL_MAX_ENTRIES];
static int16_t               r_mat_stem_head[R_MAT_STEM_BUCKETS];
static int16_t               r_mat_stem_next[R_MATERIAL_MAX_ENTRIES];
static uint64_t              r_mat_stem_hash[R_MATERIAL_MAX_ENTRIES];
static bool                  r_mat_index_ready;
static uint32_t              r_material_count;
static uint32_t              r_material_free_hint;

#ifndef FNTECH2_JOBS_TEST_ONLY
static void r_mat_reset_vfs_presence(void);
#endif

static void r_mat_handle_hash_insert(qhandle_t handle, uint32_t slot_idx)
{
    if (!handle) {
        return;
    }
    uint32_t pos = r_mat_hash_handle(handle);
    uint32_t first_tomb = UINT32_MAX;
    for (uint32_t p = 0; p < R_MAT_HANDLE_HASH_CAP; ++p) {
        uint32_t idx = (pos + p) & R_MAT_HANDLE_HASH_MASK;
        uint16_t v = r_mat_handle_hash[idx];
        if (v == 0u) {
            uint32_t target = (first_tomb != UINT32_MAX) ? first_tomb : idx;
            r_mat_handle_hash[target] = (uint16_t)(slot_idx + 1u);
            return;
        }
        if (v == UINT16_MAX) {
            if (first_tomb == UINT32_MAX) first_tomb = idx;
            continue;
        }
        if (r_materials[v - 1u].base_handle == handle) {
            r_mat_handle_hash[idx] = (uint16_t)(slot_idx + 1u);
            return;
        }
    }
    if (first_tomb != UINT32_MAX) {
        r_mat_handle_hash[first_tomb] = (uint16_t)(slot_idx + 1u);
    }
}

static void r_mat_handle_hash_remove(qhandle_t handle)
{
    if (!handle) {
        return;
    }
    uint32_t pos = r_mat_hash_handle(handle);
    for (uint32_t p = 0; p < R_MAT_HANDLE_HASH_CAP; ++p) {
        uint32_t idx = (pos + p) & R_MAT_HANDLE_HASH_MASK;
        uint16_t v = r_mat_handle_hash[idx];
        if (v == 0u) {
            return;
        }
        if (v != UINT16_MAX && r_materials[v - 1u].base_handle == handle) {
            r_mat_handle_hash[idx] = UINT16_MAX;
            return;
        }
    }
}

static r_pbr_probe_set_t     r_pbr_probes;
static r_pbr_ext_mat_table_t r_pbr_ext_table;
static float                 r_pbr_rain_wetness;
static float                 r_pbr_map_wetness;
static bool                  r_pbr_sky_ibl_valid;
static bool                  r_material_initialized;

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_pbr;
static cvar_t *r_pbr_normal_scale;
static cvar_t *r_pbr_ibl_strength;
static cvar_t *r_pbr_spec_aa;
static cvar_t *r_parallax;
static cvar_t *r_parallax_scale;
static cvar_t *r_pbr_probes_cvar;
static cvar_t *r_pbr_deluxemap_cvar;
static cvar_t *r_pbr_debug;
static cvar_t *r_pbr_sss;
static cvar_t *r_pbr_clearcoat;
static cvar_t *r_weather_wetness;
static cvar_t *r_weather_wetness_amount;
static bool    r_material_cvars_registered;

static r_mat_miss_entry_t r_mat_miss_cache[R_MAT_MISS_SLOTS];
static uint64_t           r_mat_miss_fs_gen;
#endif

#ifndef FNTECH2_JOBS_TEST_ONLY
static uint64_t r_mat_fnv1a(const char *s)
{
    uint64_t h = 14695981039346656037ULL;
    if (!s) {
        return h;
    }
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        unsigned char c = (unsigned char)tolower(*p);
        if (c == '\\') {
            c = '/';
        }
        h ^= (uint64_t)c;
        h *= 1099511628211ULL;
    }
    return h;
}
#endif

static void r_mat_normalize_stem(const char *in_path, char *out_stem, size_t out_size)
{
    if (!out_stem || !out_size) {
        return;
    }
    out_stem[0] = '\0';
    if (!in_path || !in_path[0]) {
        return;
    }
    /* Map internal Q1 BSP miptex names (*q1tex_<crc>_<idx>_<mtname>) to
     * real VFS stems (textures/<mtname>) so authored Q1 PBR packs work and
     * leading '*' never enters FS_FileExistsEx/FS_LoadFile. */
    char q1_mapped[MAX_QPATH];
    if (Q_strncasecmp(in_path, "*q1tex_", 7) == 0) {
        const char *p = in_path + 7;
        const char *u1 = strchr(p, '_');
        const char *u2 = u1 ? strchr(u1 + 1, '_') : NULL;
        if (u2 && u2[1] && u2[1] != '*') {
            if (Q_snprintf(q1_mapped, sizeof(q1_mapped), "textures/%s", u2 + 1) < sizeof(q1_mapped)) {
                in_path = q1_mapped;
            }
        }
    }
    while (*in_path == '/' || *in_path == '\\') {
        in_path++;
    }
    size_t len = 0;
    for (const char *p = in_path; *p && len + 1 < out_size; ++p) {
        char c = *p;
        if (c == '\\') {
            c = '/';
        }
        out_stem[len++] = (char)tolower((unsigned char)c);
    }
    out_stem[len] = '\0';

    /* Strip trailing extension if after last '/' */
    char *slash = strrchr(out_stem, '/');
    char *dot = strrchr(out_stem, '.');
    if (dot && (!slash || dot > slash)) {
        *dot = '\0';
    }
}

/* =========================================================================
 * Lifecycle & Cvars
 * ========================================================================= */

#ifndef FNTECH2_JOBS_TEST_ONLY
static void R_MaterialInfo_f(void)
{
    R_Material_PrintInfo();
    if (Cmd_Argc() > 1) {
        const char *filter = Cmd_Argv(1);
        uint32_t shown = 0;
        for (uint32_t i = 0; i < r_material_count && shown < 20; ++i) {
            const r_material_t *m = &r_materials[i];
            if (!m->in_use) {
                continue;
            }
            if (Q_stricmp(filter, "all") != 0 && !Q_stristr(m->name, filter)) {
                continue;
            }
            Com_Printf("  [%u] '%s' type=%d src=%d cls=%d flags=0x%x vram=%u\n",
                       i, m->name, (int)m->type, (int)m->source,
                       (int)m->heuristic_class, m->flags, m->pbr_vram_bytes);
            shown++;
        }
    }
}
#endif

void R_Material_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_material_cvars_registered) {
        return;
    }
    r_pbr                = Cvar_Get("r_pbr", "0", CVAR_ARCHIVE);
    r_pbr_normal_scale   = Cvar_Get("r_pbr_normal_scale", "1.0", CVAR_ARCHIVE);
    r_pbr_ibl_strength   = Cvar_Get("r_pbr_ibl_strength", "1.0", CVAR_ARCHIVE);
    r_pbr_spec_aa        = Cvar_Get("r_pbr_spec_aa", "1", CVAR_ARCHIVE);
    r_parallax           = Cvar_Get("r_parallax", "0", CVAR_ARCHIVE);
    r_parallax_scale     = Cvar_Get("r_parallax_scale", "0.03", CVAR_ARCHIVE);
    r_pbr_probes_cvar        = Cvar_Get("r_pbr_probes", "1", CVAR_ARCHIVE);
    r_pbr_deluxemap_cvar     = Cvar_Get("r_pbr_deluxemap", "1", CVAR_ARCHIVE);
    r_pbr_debug              = Cvar_Get("r_pbr_debug", "0", 0);
    r_pbr_sss                = Cvar_Get("r_pbr_sss", "0", CVAR_ARCHIVE);
    r_pbr_clearcoat          = Cvar_Get("r_pbr_clearcoat", "0", CVAR_ARCHIVE);
    r_weather_wetness        = Cvar_Get("r_weather_wetness", "0", CVAR_ARCHIVE);
    r_weather_wetness_amount = Cvar_Get("r_weather_wetness_amount", "1.0", CVAR_ARCHIVE);
    Cmd_AddCommand("r_material_info", R_MaterialInfo_f);
    r_material_cvars_registered = true;
#endif
}

static void r_material_reset_indices(void)
{
    memset(r_mat_handle_hash, 0, sizeof(r_mat_handle_hash));
    memset(r_mat_stem_head, 0xff, sizeof(r_mat_stem_head));
    memset(r_mat_stem_next, 0xff, sizeof(r_mat_stem_next));
    memset(r_mat_stem_hash, 0, sizeof(r_mat_stem_hash));
    r_mat_index_ready = true;
}

static inline void r_material_ensure_indices(void)
{
    if (!r_mat_index_ready) {
        r_material_reset_indices();
    }
}

void R_Material_Init(void)
{
    R_Material_RegisterCvars();
    if (r_material_initialized) {
        return;
    }
    memset(r_materials, 0, sizeof(r_materials));
    r_material_reset_indices();
    r_material_count = 0;
    r_material_free_hint = 0;
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_mat_reset_vfs_presence();
#endif
    memset(&r_pbr_probes, 0, sizeof(r_pbr_probes));
    R_Material_ResetExtTable();
    r_pbr_rain_wetness = 0.0f;
    r_pbr_map_wetness = 0.0f;
    r_pbr_sky_ibl_valid = false;
    r_material_initialized = true;
}

void R_Material_Shutdown(void)
{
    memset(r_materials, 0, sizeof(r_materials));
    r_material_reset_indices();
    r_material_count = 0;
    r_material_free_hint = 0;
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_mat_reset_vfs_presence();
#endif
    memset(&r_pbr_probes, 0, sizeof(r_pbr_probes));
    R_Material_ResetExtTable();
    r_pbr_rain_wetness = 0.0f;
    r_pbr_map_wetness = 0.0f;
    r_pbr_sky_ibl_valid = false;
    r_material_initialized = false;
}

void R_Material_ResetForMap(void)
{
    memset(&r_pbr_probes, 0, sizeof(r_pbr_probes));
    /* Do NOT reset r_pbr_ext_table across map transitions: PERF-11 cross-map
     * texture LRU retains ORM textures whose alpha channel carries deduplicated
     * slot indices into r_pbr_ext_table. Table resets only on full shutdown. */
    r_pbr_rain_wetness = 0.0f;
    r_pbr_map_wetness = 0.0f;
    r_pbr_sky_ibl_valid = false;
}

int R_Material_GetMode(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_pbr) {
        r_pbr = Cvar_FindVar("r_pbr");
    }
    if (r_pbr) {
        return Q_clip(r_pbr->integer, R_PBR_MODE_OFF, R_PBR_MODE_HEURISTIC);
    }
#endif
    return R_PBR_MODE_OFF;
}

bool R_Material_IsActive(void)
{
    return R_Material_GetMode() > R_PBR_MODE_OFF;
}

int R_Material_MaxSynthDim(void)
{
    /* Keep 32-bit x86 virtual-address footprint compact while preserving
     * crisp micro-normal/roughness detail on 64-bit hosts. */
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8)
    return 512;
#else
    return 256;
#endif
}

void R_Material_GetFrameParams(r_pbr_frame_params_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->pbr_mode       = R_Material_GetMode();
    out->normal_scale   = 1.0f;
    out->ibl_strength   = 1.0f;
    out->parallax_scale = 0.03f;
    out->spec_aa        = true;
    out->probes_enabled = true;
    out->deluxemap      = true;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_parallax) {
        out->parallax_mode = Q_clip(r_parallax->integer, 0, 2);
    }
    if (r_parallax_scale) {
        out->parallax_scale = Q_clipf(r_parallax_scale->value, 0.0f, 0.1f);
    }
    if (r_pbr_normal_scale) {
        out->normal_scale = Q_clipf(r_pbr_normal_scale->value, 0.0f, 2.0f);
    }
    if (r_pbr_ibl_strength) {
        out->ibl_strength = Q_clipf(r_pbr_ibl_strength->value, 0.0f, 2.0f);
    }
    if (r_pbr_spec_aa) {
        out->spec_aa = (r_pbr_spec_aa->integer != 0);
    }
    if (r_pbr_probes_cvar) {
        out->probes_enabled = (r_pbr_probes_cvar->integer != 0);
    }
    if (r_pbr_deluxemap_cvar) {
        out->deluxemap = (r_pbr_deluxemap_cvar->integer != 0);
    }
    if (r_pbr_debug) {
        out->debug_mode = Q_clip(r_pbr_debug->integer, 0, 6);
    }
    if (r_pbr_sss) {
        out->sss_enabled = (r_pbr_sss->integer != 0);
    }
    if (r_pbr_clearcoat) {
        out->clearcoat_enabled = (r_pbr_clearcoat->integer != 0);
    }
    if (r_weather_wetness) {
        out->wetness_mode = Q_clip(r_weather_wetness->integer, 0, 2);
    }
    {
        float amt = r_weather_wetness_amount ? Q_clipf(r_weather_wetness_amount->value, 0.0f, 1.0f) : 1.0f;
        if (out->wetness_mode >= 2) {
            out->wetness_effective = amt;
        } else if (out->wetness_mode == 1) {
            float drv = max(r_pbr_rain_wetness, r_pbr_map_wetness);
            out->wetness_effective = Q_clipf(drv * amt, 0.0f, 1.0f);
        } else {
            out->wetness_effective = 0.0f;
        }
    }
#endif
}

bool R_Material_UseDeluxemap(void)
{
    if (!R_Material_IsActive()) {
        return false;
    }
#ifndef FNTECH2_JOBS_TEST_ONLY
    return r_pbr_deluxemap_cvar ? (r_pbr_deluxemap_cvar->integer != 0) : true;
#else
    return true;
#endif
}

/* =========================================================================
 * Unified Material Registry
 * ========================================================================= */

static void r_material_init_defaults(r_material_t *mat, const char *name,
                                     imagetype_t type, surfflags_t surf_flags,
                                     int step_id, qhandle_t base_handle)
{
    memset(mat, 0, sizeof(*mat));
    mat->in_use         = true;
    mat->type           = type;
    mat->surf_flags     = surf_flags;
    mat->step_id        = step_id;
    mat->base_handle    = base_handle;
    mat->source         = R_MAT_SRC_LEGACY;
    mat->roughness      = 0.85f;
    mat->metallic       = 0.0f;
    mat->ao_strength    = 1.0f;
    mat->normal_scale   = 1.0f;
    mat->emissive_scale = 1.0f;
    mat->parallax_scale = 0.0f;
    mat->ior                 = 1.5f;
    mat->alpha_cutoff        = 0.666f;
    mat->subsurface_strength = 0.0f;
    VectorSet(mat->subsurface_color, 1.0f, 0.35f, 0.22f);
    mat->clearcoat_strength  = 0.0f;
    mat->clearcoat_roughness = 0.12f;
    mat->wetness_scale       = 1.0f;
    if (name && name[0]) {
        Q_strlcpy(mat->name, name, sizeof(mat->name));
    }
}

static uint64_t r_material_hash_stem(const char *stem, imagetype_t type)
{
    uint64_t h = 14695981039346656037ULL ^ (uint64_t)type;
    for (const unsigned char *p = (const unsigned char *)stem; *p; ++p) {
        h ^= (uint64_t)(unsigned char)tolower(*p);
        h *= 1099511628211ULL;
    }
    return h ? h : 1ULL;
}

r_material_t *R_Material_FindByHandle(qhandle_t base_handle)
{
    if (base_handle <= 0) {
        return NULL;
    }
    r_material_ensure_indices();
    uint32_t pos = r_mat_hash_handle(base_handle);
    for (uint32_t p = 0; p < R_MAT_HANDLE_HASH_CAP; ++p) {
        uint32_t idx = (pos + p) & R_MAT_HANDLE_HASH_MASK;
        uint16_t v = r_mat_handle_hash[idx];
        if (v == 0u) {
            return NULL;
        }
        if (v != UINT16_MAX) {
            r_material_t *m = &r_materials[v - 1u];
            if (m->in_use && m->base_handle == base_handle) {
                return m;
            }
        }
    }
    return NULL;
}

static void r_material_strip_stem(const char *src, char *out, size_t out_size)
{
    if (!src || !out || out_size == 0) {
        if (out && out_size) {
            out[0] = '\0';
        }
        return;
    }
    const char *p = src;
    while (*p == '/' || *p == '\\') {
        p++;
    }
    if (!Q_strncasecmp(p, "textures/", 9) || !Q_strncasecmp(p, "textures\\", 9)) {
        p += 9;
    }
    Q_strlcpy(out, p, out_size);
    for (char *q = out; *q; ++q) {
        if (*q == '\\') {
            *q = '/';
        }
    }
    char *dot = strrchr(out, '.');
    char *slash = strrchr(out, '/');
    if (dot && (!slash || dot > slash)) {
        *dot = '\0';
    }
}

static void r_material_link_stem(uint32_t idx)
{
    char stem[MAX_QPATH];
    r_material_strip_stem(r_materials[idx].name, stem, sizeof(stem));
    if (!stem[0]) {
        r_mat_stem_hash[idx] = 0;
        r_mat_stem_next[idx] = -1;
        return;
    }
    uint64_t h = r_material_hash_stem(stem, r_materials[idx].type);
    uint32_t b = (uint32_t)(h & (R_MAT_STEM_BUCKETS - 1u));
    r_mat_stem_hash[idx] = h;
    r_mat_stem_next[idx] = r_mat_stem_head[b];
    r_mat_stem_head[b] = (int16_t)idx;
}

static void r_material_unlink_stem(uint32_t idx)
{
    uint64_t h = r_mat_stem_hash[idx];
    if (!h) {
        return;
    }
    uint32_t b = (uint32_t)(h & (R_MAT_STEM_BUCKETS - 1u));
    int16_t *pp = &r_mat_stem_head[b];
    while (*pp >= 0) {
        if ((uint32_t)(*pp) == idx) {
            *pp = r_mat_stem_next[idx];
            break;
        }
        pp = &r_mat_stem_next[*pp];
    }
    r_mat_stem_next[idx] = -1;
    r_mat_stem_hash[idx] = 0;
}

r_material_t *R_Material_FindByName(const char *name, imagetype_t type)
{
    if (!name || !name[0]) {
        return NULL;
    }
    r_material_ensure_indices();
    char query_stem[MAX_QPATH];
    r_material_strip_stem(name, query_stem, sizeof(query_stem));
    if (!query_stem[0]) {
        return NULL;
    }
    const uint64_t h = r_material_hash_stem(query_stem, type);
    const uint32_t b = (uint32_t)(h & (R_MAT_STEM_BUCKETS - 1u));
    r_material_t *stem_match = NULL;
    for (int16_t idx = r_mat_stem_head[b]; idx >= 0; idx = r_mat_stem_next[idx]) {
        r_material_t *m = &r_materials[idx];
        if (!m->in_use || m->type != type || r_mat_stem_hash[idx] != h) {
            continue;
        }
        if (!Q_stricmp(m->name, name)) {
            return m;
        }
        if (!stem_match) {
            char cand_stem[MAX_QPATH];
            r_material_strip_stem(m->name, cand_stem, sizeof(cand_stem));
            if (cand_stem[0] && !Q_stricmp(cand_stem, query_stem)) {
                stem_match = m;
            }
        }
    }
    return stem_match;
}

r_material_t *R_Material_Register(const char *name, imagetype_t type,
                                  surfflags_t surf_flags, int step_id,
                                  qhandle_t base_handle)
{
    r_material_ensure_indices();
    r_material_t *existing = base_handle ? R_Material_FindByHandle(base_handle) : NULL;
    if (!existing && name && name[0]) {
        existing = R_Material_FindByName(name, type);
    }
    if (existing) {
        if (base_handle && existing->base_handle != base_handle) {
            if (existing->base_handle) {
                r_mat_handle_hash_remove(existing->base_handle);
            }
            existing->base_handle = base_handle;
            r_mat_handle_hash_insert(base_handle, (uint32_t)(existing - r_materials));
        }
        if (surf_flags) {
            existing->surf_flags |= surf_flags;
        }
        if (step_id > 0 && existing->step_id <= 0) {
            existing->step_id = step_id;
        }
        return existing;
    }

    r_material_t *slot = NULL;
    if (r_material_free_hint < r_material_count && !r_materials[r_material_free_hint].in_use) {
        slot = &r_materials[r_material_free_hint];
    } else if (r_material_free_hint < r_material_count) {
        for (uint32_t i = r_material_free_hint; i < r_material_count; ++i) {
            if (!r_materials[i].in_use) {
                slot = &r_materials[i];
                break;
            }
        }
    }
    if (!slot) {
        if (r_material_count >= R_MATERIAL_MAX_ENTRIES) {
            return NULL;
        }
        slot = &r_materials[r_material_count++];
        r_material_free_hint = r_material_count;
    } else {
        r_material_free_hint = (uint32_t)(slot - r_materials) + 1u;
    }
    const uint32_t slot_idx = (uint32_t)(slot - r_materials);
    r_material_init_defaults(slot, name, type, surf_flags, step_id, base_handle);
    if (base_handle) {
        r_mat_handle_hash_insert(base_handle, slot_idx);
    }
    r_material_link_stem(slot_idx);
    return slot;
}

void R_Material_UnregisterHandle(qhandle_t base_handle)
{
    r_material_t *mat = R_Material_FindByHandle(base_handle);
    if (mat) {
        const uint32_t idx = (uint32_t)(mat - r_materials);
        r_material_unlink_stem(idx);
        r_mat_handle_hash_remove(base_handle);
        memset(mat, 0, sizeof(*mat));
        if (idx < r_material_free_hint) {
            r_material_free_hint = idx;
        }
    }
}

void R_Material_SetSurfaceContext(qhandle_t base_handle,
                                  surfflags_t surf_flags, int step_id)
{
    r_material_t *mat = R_Material_FindByHandle(base_handle);
    if (!mat) {
        return;
    }
    mat->surf_flags |= surf_flags;
    if (step_id > 0) {
        mat->step_id = step_id;
    }
}

void R_Material_ApplyScript(r_material_t *mat, const kmq2_skin_script_t *script)
{
    if (!mat || !script || !script->has_script) {
        return;
    }
    if (script->twosided) {
        mat->flags |= R_MAT_FLAG_TWO_SIDED;
    }
    if (script->alphatest) {
        mat->flags |= R_MAT_FLAG_ALPHA_TEST;
    }
    if (script->portal) {
        mat->portal = true;
    }
    if (script->camera_target[0]) {
        Q_strlcpy(mat->camera_target, script->camera_target, sizeof(mat->camera_target));
    }
    if (!script->has_pbr) {
        return;
    }
    if (script->has_roughness) {
        mat->roughness = Q_clipf(script->roughness, 0.04f, 1.0f);
    }
    if (script->has_metallic) {
        mat->metallic = Q_clipf(script->metallic, 0.0f, 1.0f);
    }
    if (script->has_normal_scale) {
        mat->normal_scale = Q_clipf(script->normal_scale, 0.0f, 4.0f);
    }
    if (script->has_ao) {
        mat->ao_strength = Q_clipf(script->ao_strength, 0.0f, 1.0f);
    }
    if (script->has_emissive_scale) {
        mat->emissive_scale = Q_clipf(script->emissive_scale, 0.0f, 16.0f);
    }
    if (script->has_parallax_scale) {
        mat->parallax_scale = Q_clipf(script->parallax_scale, 0.0f, 0.25f);
    }
    if (script->has_ior) {
        mat->ior = Q_clipf(script->ior, 1.0f, 3.0f);
    }
    if (script->has_alpha_cutoff) {
        mat->alpha_cutoff = Q_clipf(script->alpha_cutoff, 0.0f, 1.0f);
    }
    if (script->dx_normal_y) {
        mat->flags |= R_MAT_FLAG_DX_NORMAL_Y;
    }
    if (script->has_subsurface_strength) {
        mat->subsurface_strength = Q_clipf(script->subsurface_strength, 0.0f, 1.0f);
    }
    if (script->has_subsurface_color) {
        VectorCopy(script->subsurface_color, mat->subsurface_color);
    }
    if (script->has_clearcoat_strength) {
        mat->clearcoat_strength = Q_clipf(script->clearcoat_strength, 0.0f, 1.0f);
    }
    if (script->has_clearcoat_roughness) {
        mat->clearcoat_roughness = Q_clipf(script->clearcoat_roughness, 0.04f, 1.0f);
    }
    if (script->has_wetness_scale) {
        mat->wetness_scale = Q_clipf(script->wetness_scale, 0.0f, 2.0f);
    }
    mat->flags |= R_MAT_FLAG_AUTHORED_PBR;
    mat->source = R_MAT_SRC_SCRIPT;
}

void R_Material_ApplyOverride(r_material_t *mat, const r_mat_override_t *ovr,
                              r_mat_source_t src)
{
    if (!mat || !ovr || !ovr->has_override) {
        return;
    }
    if (ovr->has_roughness) {
        mat->roughness = Q_clipf(ovr->roughness, 0.04f, 1.0f);
    }
    if (ovr->has_metallic) {
        mat->metallic = Q_clipf(ovr->metallic, 0.0f, 1.0f);
    }
    if (ovr->has_normal_scale) {
        mat->normal_scale = Q_clipf(ovr->normal_scale, 0.0f, 4.0f);
    }
    if (ovr->has_ao) {
        mat->ao_strength = Q_clipf(ovr->ao_strength, 0.0f, 1.0f);
    }
    if (ovr->has_emissive_scale) {
        mat->emissive_scale = Q_clipf(ovr->emissive_scale, 0.0f, 16.0f);
    }
    if (ovr->has_parallax_scale) {
        mat->parallax_scale = Q_clipf(ovr->parallax_scale, 0.0f, 0.25f);
    }
    if (ovr->has_ior) {
        mat->ior = Q_clipf(ovr->ior, 1.0f, 3.0f);
    }
    if (ovr->has_alpha_cutoff) {
        mat->alpha_cutoff = Q_clipf(ovr->alpha_cutoff, 0.0f, 1.0f);
    }
    if (ovr->has_subsurface_strength) {
        mat->subsurface_strength = Q_clipf(ovr->subsurface_strength, 0.0f, 1.0f);
    }
    if (ovr->has_subsurface_color) {
        VectorCopy(ovr->subsurface_color, mat->subsurface_color);
    }
    if (ovr->has_clearcoat_strength) {
        mat->clearcoat_strength = Q_clipf(ovr->clearcoat_strength, 0.0f, 1.0f);
    }
    if (ovr->has_clearcoat_roughness) {
        mat->clearcoat_roughness = Q_clipf(ovr->clearcoat_roughness, 0.04f, 1.0f);
    }
    if (ovr->has_wetness_scale) {
        mat->wetness_scale = Q_clipf(ovr->wetness_scale, 0.0f, 2.0f);
    }
    if (ovr->portal) {
        mat->portal = true;
    }
    if (ovr->camera_target[0]) {
        Q_strlcpy(mat->camera_target, ovr->camera_target, sizeof(mat->camera_target));
    }
    if (ovr->two_sided) {
        mat->flags |= R_MAT_FLAG_TWO_SIDED;
    }
    if (ovr->dx_normal_y) {
        mat->flags |= R_MAT_FLAG_DX_NORMAL_Y;
    }
    mat->flags |= R_MAT_FLAG_AUTHORED_PBR;
    mat->source = src;
}

/* =========================================================================
 * .mat Material File Parser (JSON & Key-Value Text)
 * ========================================================================= */

static bool r_mat_next_tok(const char **pp, char *out, size_t out_size)
{
    const char *p = *pp;
    while (*p) {
        while (*p && ((unsigned char)*p <= ' ' || *p == ',' || *p == ':' || *p == '=' ||
                      *p == '{' || *p == '}' || *p == '[' || *p == ']')) {
            p++;
        }
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) {
                p++;
            }
            if (p[0] == '*' && p[1] == '/') {
                p += 2;
            }
            continue;
        }
        if (*p == '#') {
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }
        break;
    }
    if (!*p) {
        *pp = p;
        return false;
    }

    size_t len = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && *p != '\n' && *p != '\r') {
            if (*p == '\\' && p[1]) {
                p++;
            }
            if (len + 1 < out_size) {
                out[len++] = *p;
            }
            p++;
        }
        if (*p == '"') {
            p++;
        }
    } else {
        while (*p && (unsigned char)*p > ' ' && *p != ',' && *p != ':' && *p != '=' &&
               *p != '{' && *p != '}' && *p != '[' && *p != ']' && *p != '"') {
            if (len + 1 < out_size) {
                out[len++] = *p;
            }
            p++;
        }
    }
    out[len] = '\0';
    *pp = p;
    return len > 0;
}

static bool r_mat_parse_float(const char *s, float *out)
{
    if (!s || !s[0] || !out) {
        return false;
    }
    char *ep = NULL;
    float v = strtof(s, &ep);
    if (!ep || ep == s || !isfinite(v)) {
        return false;
    }
    while (*ep && (unsigned char)*ep <= ' ') {
        ep++;
    }
    if (*ep != '\0') {
        return false;
    }
    *out = v;
    return true;
}

static bool r_mat_parse_bool(const char *s)
{
    return s && (!Q_stricmp(s, "1") || !Q_stricmp(s, "true") || !Q_stricmp(s, "yes"));
}

bool R_Material_ParseMatBuffer(const char *text, r_mat_override_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->roughness      = 0.85f;
    out->metallic       = 0.0f;
    out->normal_scale   = 1.0f;
    out->ao_strength    = 1.0f;
    out->emissive_scale = 1.0f;
    out->parallax_scale = 0.0f;
    out->ior                 = 1.5f;
    out->alpha_cutoff        = 0.666f;
    out->subsurface_strength = 0.0f;
    VectorSet(out->subsurface_color, 1.0f, 0.35f, 0.22f);
    out->clearcoat_strength  = 0.0f;
    out->clearcoat_roughness = 0.12f;
    out->wetness_scale       = 1.0f;
    if (!text || !text[0]) {
        return false;
    }

    const char *p = text;
    char key[64];
    char val[MAX_QPATH];
    while (r_mat_next_tok(&p, key, sizeof(key))) {
        if (!r_mat_next_tok(&p, val, sizeof(val))) {
            break;
        }
        if (!Q_stricmp(key, "roughness")) {
            out->roughness = Q_clipf((float)atof(val), 0.04f, 1.0f);
            out->has_roughness = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "metallic") || !Q_stricmp(key, "metalness")) {
            out->metallic = Q_clipf((float)atof(val), 0.0f, 1.0f);
            out->has_metallic = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "normalScale") || !Q_stricmp(key, "normal_scale")) {
            out->normal_scale = Q_clipf((float)atof(val), 0.0f, 4.0f);
            out->has_normal_scale = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "ao") || !Q_stricmp(key, "aoStrength") || !Q_stricmp(key, "ao_strength")) {
            out->ao_strength = Q_clipf((float)atof(val), 0.0f, 1.0f);
            out->has_ao = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "emissiveScale") || !Q_stricmp(key, "emissive_scale")) {
            out->emissive_scale = Q_clipf((float)atof(val), 0.0f, 16.0f);
            out->has_emissive_scale = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "parallaxScale") || !Q_stricmp(key, "parallax_scale")) {
            out->parallax_scale = Q_clipf((float)atof(val), 0.0f, 0.25f);
            out->has_parallax_scale = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "ior")) {
            out->ior = Q_clipf((float)atof(val), 1.0f, 3.0f);
            out->has_ior = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "alphaCutoff") || !Q_stricmp(key, "alpha_cutoff")) {
            out->alpha_cutoff = Q_clipf((float)atof(val), 0.0f, 1.0f);
            out->has_alpha_cutoff = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "twoSided") || !Q_stricmp(key, "two_sided") || !Q_stricmp(key, "twosided")) {
            out->two_sided = r_mat_parse_bool(val);
            out->has_override = true;
        } else if (!Q_stricmp(key, "dxNormalY") || !Q_stricmp(key, "dx_normal_y") || !Q_stricmp(key, "flipNormalY")) {
            out->dx_normal_y = r_mat_parse_bool(val);
            out->has_override = true;
        } else if (!Q_stricmp(key, "albedo") || !Q_stricmp(key, "diffuse")) {
            Q_strlcpy(out->albedo_path, val, sizeof(out->albedo_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "normal") || !Q_stricmp(key, "normalMap") || !Q_stricmp(key, "normal_map")) {
            Q_strlcpy(out->normal_path, val, sizeof(out->normal_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "height") || !Q_stricmp(key, "heightMap") || !Q_stricmp(key, "height_map")) {
            Q_strlcpy(out->height_path, val, sizeof(out->height_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "orm") || !Q_stricmp(key, "ormMap") || !Q_stricmp(key, "orm_map")) {
            Q_strlcpy(out->orm_path, val, sizeof(out->orm_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "roughnessMap") || !Q_stricmp(key, "roughness_map")) {
            Q_strlcpy(out->roughness_path, val, sizeof(out->roughness_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "metallicMap") || !Q_stricmp(key, "metallic_map")) {
            Q_strlcpy(out->metallic_path, val, sizeof(out->metallic_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "aoMap") || !Q_stricmp(key, "ao_map")) {
            Q_strlcpy(out->ao_path, val, sizeof(out->ao_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "emissive") || !Q_stricmp(key, "glow") || !Q_stricmp(key, "emissiveMap")) {
            Q_strlcpy(out->glow_path, val, sizeof(out->glow_path));
            out->has_override = true;
        } else if (!Q_stricmp(key, "subsurface") || !Q_stricmp(key, "subsurface_strength") ||
                   !Q_stricmp(key, "subsurfaceStrength")) {
            out->subsurface_strength = Q_clipf((float)atof(val), 0.0f, 1.0f);
            out->has_subsurface_strength = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "subsurface_color") || !Q_stricmp(key, "subsurfaceColor")) {
            float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f;
            if (sscanf(val, "%f %f %f", &c0, &c1, &c2) == 3 &&
                isfinite(c0) && isfinite(c1) && isfinite(c2)) {
                out->subsurface_color[0] = Q_clipf(c0, 0.0f, 1.0f);
                out->subsurface_color[1] = Q_clipf(c1, 0.0f, 1.0f);
                out->subsurface_color[2] = Q_clipf(c2, 0.0f, 1.0f);
                out->has_subsurface_color = true;
                out->has_override = true;
            } else if (r_mat_parse_float(val, &c0)) {
                const char *saved_p = p;
                char v1[32], v2[32];
                if (r_mat_next_tok(&p, v1, sizeof(v1)) && r_mat_parse_float(v1, &c1) &&
                    r_mat_next_tok(&p, v2, sizeof(v2)) && r_mat_parse_float(v2, &c2)) {
                    out->subsurface_color[0] = Q_clipf(c0, 0.0f, 1.0f);
                    out->subsurface_color[1] = Q_clipf(c1, 0.0f, 1.0f);
                    out->subsurface_color[2] = Q_clipf(c2, 0.0f, 1.0f);
                    out->has_subsurface_color = true;
                    out->has_override = true;
                } else {
                    p = saved_p; /* do not consume subsequent keys on malformed 1-float entry */
                }
            }
        } else if (!Q_stricmp(key, "clearcoat") || !Q_stricmp(key, "clearcoat_strength") ||
                   !Q_stricmp(key, "clearcoatStrength")) {
            out->clearcoat_strength = Q_clipf((float)atof(val), 0.0f, 1.0f);
            out->has_clearcoat_strength = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "clearcoat_roughness") || !Q_stricmp(key, "clearcoatRoughness")) {
            out->clearcoat_roughness = Q_clipf((float)atof(val), 0.04f, 1.0f);
            out->has_clearcoat_roughness = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "wetness_scale") || !Q_stricmp(key, "wetnessScale")) {
            out->wetness_scale = Q_clipf((float)atof(val), 0.0f, 2.0f);
            out->has_wetness_scale = true;
            out->has_override = true;
        } else if (!Q_stricmp(key, "portal")) {
            out->portal = (!Q_stricmp(val, "true") || atoi(val) != 0);
            out->has_override = true;
        } else if (!Q_stricmp(key, "camera") || !Q_stricmp(key, "camera_target")) {
            Q_strlcpy(out->camera_target, val, sizeof(out->camera_target));
            out->has_override = true;
        }
    }
    return out->has_override;
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static bool r_mat_miss_check(const char *key, uint8_t kind)
{
    uint64_t gen = (uint64_t)R_TexLru_GetFsGeneration();
    if (gen != r_mat_miss_fs_gen) {
        memset(r_mat_miss_cache, 0, sizeof(r_mat_miss_cache));
        r_mat_miss_fs_gen = gen;
    }
    uint64_t h = r_mat_fnv1a(key) ^ ((uint64_t)kind * 0x9e3779b97f4a7c15ULL);
    uint32_t mask = R_MAT_MISS_SLOTS - 1u;
    for (uint32_t probe = 0; probe < 12u; ++probe) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!r_mat_miss_cache[idx].occupied) {
            return false;
        }
        if (r_mat_miss_cache[idx].hash == h && r_mat_miss_cache[idx].type == kind) {
            return true;
        }
    }
    return false;
}

static void r_mat_miss_record(const char *key, uint8_t kind)
{
    uint64_t gen = (uint64_t)R_TexLru_GetFsGeneration();
    if (gen != r_mat_miss_fs_gen) {
        memset(r_mat_miss_cache, 0, sizeof(r_mat_miss_cache));
        r_mat_miss_fs_gen = gen;
    }
    uint64_t h = r_mat_fnv1a(key) ^ ((uint64_t)kind * 0x9e3779b97f4a7c15ULL);
    uint32_t mask = R_MAT_MISS_SLOTS - 1u;
    uint32_t slot = (uint32_t)h & mask;
    for (uint32_t probe = 0; probe < 12u; ++probe) {
        uint32_t idx = ((uint32_t)h + probe) & mask;
        if (!r_mat_miss_cache[idx].occupied ||
            (r_mat_miss_cache[idx].hash == h && r_mat_miss_cache[idx].type == kind)) {
            slot = idx;
            break;
        }
    }
    r_mat_miss_cache[slot].hash = h;
    r_mat_miss_cache[slot].type = kind;
    r_mat_miss_cache[slot].occupied = true;
}

/* O(1) VFS presence + Bloom filter pre-index for .mat files and PBR/glow
 * companion textures so textures without companions skip up to 126 VFS probes
 * per texture even when a pack contains some companion assets. */
#define R_MAT_BLOOM_PBR_WORDS   256u /* 16384 bits */
#define R_MAT_BLOOM_AUX_WORDS    64u /*  4096 bits */
static uint64_t r_mat_vfs_gen;
static bool     r_mat_vfs_scanned;
static bool     r_mat_vfs_any_mat;
static bool     r_mat_vfs_any_pbr_companion;
static bool     r_mat_vfs_any_glow_companion;
static uint64_t r_mat_file_bloom[R_MAT_BLOOM_AUX_WORDS];
static uint64_t r_mat_pbr_bloom[R_MAT_BLOOM_PBR_WORDS];
static uint64_t r_mat_glow_bloom[R_MAT_BLOOM_AUX_WORDS];

static void r_mat_reset_vfs_presence(void)
{
    r_mat_vfs_scanned = false;
    r_mat_vfs_gen = 0;
    r_mat_vfs_any_mat = false;
    r_mat_vfs_any_pbr_companion = false;
    r_mat_vfs_any_glow_companion = false;
    memset(r_mat_file_bloom, 0, sizeof(r_mat_file_bloom));
    memset(r_mat_pbr_bloom, 0, sizeof(r_mat_pbr_bloom));
    memset(r_mat_glow_bloom, 0, sizeof(r_mat_glow_bloom));
}

static inline void r_mat_bloom_set(uint64_t *bits, uint32_t num_words, uint64_t h)
{
    uint32_t mask = (num_words * 64u) - 1u;
    uint32_t b1 = (uint32_t)h & mask;
    uint32_t b2 = (uint32_t)((h >> 32) ^ (h >> 17)) & mask;
    bits[b1 >> 6] |= (1ULL << (b1 & 63u));
    bits[b2 >> 6] |= (1ULL << (b2 & 63u));
}

static inline bool r_mat_bloom_test(const uint64_t *bits, uint32_t num_words, uint64_t h)
{
    uint32_t mask = (num_words * 64u) - 1u;
    uint32_t b1 = (uint32_t)h & mask;
    uint32_t b2 = (uint32_t)((h >> 32) ^ (h >> 17)) & mask;
    return ((bits[b1 >> 6] & (1ULL << (b1 & 63u))) != 0ULL) &&
           ((bits[b2 >> 6] & (1ULL << (b2 & 63u))) != 0ULL);
}

static bool r_mat_name_has_suffix_ci(const char *stem, size_t stem_len, const char *suf, size_t *out_slen)
{
    size_t slen = strlen(suf);
    if (stem_len <= slen)
        return false;
    if (Q_stricmpn(stem + stem_len - slen, suf, slen) == 0) {
        if (out_slen)
            *out_slen = slen;
        return true;
    }
    return false;
}

static void r_mat_ensure_vfs_presence(void)
{
    uint64_t gen = FS_GetGeneration() ^ ((uint64_t)R_TexLru_GetFsGeneration() << 32);
    if (r_mat_vfs_scanned && r_mat_vfs_gen == gen) {
        return;
    }
    r_mat_reset_vfs_presence();
    r_mat_vfs_scanned = true;
    r_mat_vfs_gen = gen;

    int count = 0;
    void **files = FS_ListFiles("", ".mat",
                                FS_SEARCH_SAVEPATH | FS_SEARCH_RECURSIVE | FS_SEARCH_STRIPEXT,
                                &count);
    if (files) {
        char norm[MAX_QPATH];
        for (int i = 0; i < count; ++i) {
            const char *s = (const char *)files[i];
            if (!s || !s[0])
                continue;
            r_mat_normalize_stem(s, norm, sizeof(norm));
            if (norm[0]) {
                r_mat_vfs_any_mat = true;
                r_mat_bloom_set(r_mat_file_bloom, R_MAT_BLOOM_AUX_WORDS, r_mat_fnv1a(norm));
            }
        }
        FS_FreeList(files);
    }

    static const char *const pbr_sufs[] = {
        "_nh", "_n", "_norm", "_normal", "_bump",
        "_h", "_height", "_disp",
        "_orm", "_arm", "_rmo", "_mrao",
        "_ao", "_occ", "_rough", "_roughness",
        "_metal", "_metallic", "_spec", "_specular",
        "_gloss", "_glossiness"
    };
    static const char *const glow_sufs[] = { "_emissive", "_glow", "_luma" };

    count = 0;
    files = FS_ListFiles("", ".ktx2;.dds;.png;.tga;.jpg",
                         FS_SEARCH_SAVEPATH | FS_SEARCH_RECURSIVE | FS_SEARCH_STRIPEXT,
                         &count);
    if (files) {
        char norm[MAX_QPATH];
        for (int i = 0; i < count; ++i) {
            const char *s = (const char *)files[i];
            if (!s || !s[0])
                continue;
            if (!strrchr(s, '_'))
                continue;
            r_mat_normalize_stem(s, norm, sizeof(norm));
            size_t len = strlen(norm);
            if (!len)
                continue;
            size_t slen = 0;
            for (size_t k = 0; k < q_countof(pbr_sufs); ++k) {
                if (r_mat_name_has_suffix_ci(norm, len, pbr_sufs[k], &slen)) {
                    norm[len - slen] = '\0';
                    r_mat_vfs_any_pbr_companion = true;
                    r_mat_bloom_set(r_mat_pbr_bloom, R_MAT_BLOOM_PBR_WORDS, r_mat_fnv1a(norm));
                    goto next_companion_file;
                }
            }
            for (size_t k = 0; k < q_countof(glow_sufs); ++k) {
                if (r_mat_name_has_suffix_ci(norm, len, glow_sufs[k], &slen)) {
                    norm[len - slen] = '\0';
                    r_mat_vfs_any_glow_companion = true;
                    r_mat_bloom_set(r_mat_glow_bloom, R_MAT_BLOOM_AUX_WORDS, r_mat_fnv1a(norm));
                    break;
                }
            }
next_companion_file:
            ;
        }
        FS_FreeList(files);
    }
}

static bool r_mat_probe_image_stem(const char *stem, char *out_path, size_t out_size)
{
    if (!stem || !stem[0] || strchr(stem, '*') || strchr(stem, '?')) {
        return false;
    }
    static const char *const exts[] = { "ktx2", "dds", "png", "tga", "jpg" };
    char candidate[MAX_QPATH];
    for (size_t i = 0; i < q_countof(exts); ++i) {
        if (Q_snprintf(candidate, sizeof(candidate), "%s.%s", stem, exts[i]) >= sizeof(candidate)) {
            continue;
        }
        if (FS_FileExistsEx(candidate, FS_TYPE_ANY)) {
            Q_strlcpy(out_path, candidate, out_size);
            return true;
        }
    }
    return false;
}
#endif

bool R_Material_LoadMatFile(const char *base_name, r_mat_override_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!base_name || !base_name[0]) {
        return false;
    }
    r_mat_ensure_vfs_presence();
    if (!r_mat_vfs_any_mat) {
        return false;
    }
    char stem[MAX_QPATH];
    r_mat_normalize_stem(base_name, stem, sizeof(stem));
    if (!stem[0] || strchr(stem, '*') || strchr(stem, '?') ||
        !r_mat_bloom_test(r_mat_file_bloom, R_MAT_BLOOM_AUX_WORDS, r_mat_fnv1a(stem)) ||
        r_mat_miss_check(stem, 1)) {
        return false;
    }
    char mat_path[MAX_QPATH];
    if (Q_snprintf(mat_path, sizeof(mat_path), "%s.mat", stem) >= sizeof(mat_path)) {
        return false;
    }
    char *buf = NULL;
    int len = FS_LoadFile(mat_path, (void **)&buf);
    if (len <= 0 || !buf) {
        r_mat_miss_record(stem, 1);
        return false;
    }
    bool ok = R_Material_ParseMatBuffer(buf, out);
    FS_FreeFile(buf);
    return ok;
#else
    (void)base_name;
    return false;
#endif
}

bool R_Material_DiscoverCompanions(const char *base_name, imagetype_t type,
                                   const r_mat_override_t *ovr,
                                   r_mat_companion_paths_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!base_name || !base_name[0]) {
        return false;
    }
    if (type != IT_WALL && type != IT_SKIN) {
        return false;
    }

#ifndef FNTECH2_JOBS_TEST_ONLY
    char stem[MAX_QPATH];
    r_mat_normalize_stem(base_name, stem, sizeof(stem));
    if (!stem[0]) {
        return false;
    }

    if (ovr && ovr->has_override) {
        if (ovr->normal_path[0] && FS_FileExistsEx(ovr->normal_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->normal_path, ovr->normal_path, sizeof(out->normal_path));
            out->normal_dx_y = ovr->dx_normal_y;
            out->any_pbr_found = true;
        }
        if (ovr->height_path[0] && FS_FileExistsEx(ovr->height_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->height_path, ovr->height_path, sizeof(out->height_path));
            out->normal_has_height = true;
            out->any_pbr_found = true;
        }
        if (ovr->orm_path[0] && FS_FileExistsEx(ovr->orm_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->orm_path, ovr->orm_path, sizeof(out->orm_path));
            out->orm_layout = R_ORM_LAYOUT_ORM;
            out->any_pbr_found = true;
        }
        if (ovr->ao_path[0] && FS_FileExistsEx(ovr->ao_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->ao_path, ovr->ao_path, sizeof(out->ao_path));
            out->any_pbr_found = true;
        }
        if (ovr->roughness_path[0] && FS_FileExistsEx(ovr->roughness_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->roughness_path, ovr->roughness_path, sizeof(out->roughness_path));
            out->any_pbr_found = true;
        }
        if (ovr->metallic_path[0] && FS_FileExistsEx(ovr->metallic_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->metallic_path, ovr->metallic_path, sizeof(out->metallic_path));
            out->any_pbr_found = true;
        }
        if (ovr->glow_path[0] && FS_FileExistsEx(ovr->glow_path, FS_TYPE_ANY)) {
            Q_strlcpy(out->glow_path, ovr->glow_path, sizeof(out->glow_path));
        }
    }

    if (!out->any_pbr_found && r_mat_miss_check(stem, 2)) {
        return false;
    }

    r_mat_ensure_vfs_presence();
    const uint64_t stem_hash = r_mat_fnv1a(stem);
    const bool may_have_pbr = r_mat_vfs_any_pbr_companion &&
                              r_mat_bloom_test(r_mat_pbr_bloom, R_MAT_BLOOM_PBR_WORDS, stem_hash);
    const bool may_have_glow = r_mat_vfs_any_glow_companion &&
                               r_mat_bloom_test(r_mat_glow_bloom, R_MAT_BLOOM_AUX_WORDS, stem_hash);
    if (!may_have_pbr && !may_have_glow) {
        if (!out->any_pbr_found) {
            r_mat_miss_record(stem, 2);
        }
        return out->any_pbr_found;
    }

    char probe[MAX_QPATH];
    if (may_have_pbr && !out->normal_path[0]) {
        static const struct { const char *suf; bool bump; bool has_h; } norm_sufs[] = {
            { "_nh",     false, true  },
            { "_n",      false, false },
            { "_norm",   false, false },
            { "_normal", false, false },
            { "_bump",   true,  true  },
        };
        for (size_t i = 0; i < q_countof(norm_sufs); ++i) {
            if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, norm_sufs[i].suf) < sizeof(probe) &&
                r_mat_probe_image_stem(probe, out->normal_path, sizeof(out->normal_path))) {
                out->normal_is_bump = norm_sufs[i].bump;
                out->normal_has_height = norm_sufs[i].has_h;
                out->any_pbr_found = true;
                break;
            }
        }
    }

    if (may_have_pbr && !out->height_path[0]) {
        static const char *const h_sufs[] = { "_h", "_height", "_disp" };
        for (size_t i = 0; i < q_countof(h_sufs); ++i) {
            if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, h_sufs[i]) < sizeof(probe) &&
                r_mat_probe_image_stem(probe, out->height_path, sizeof(out->height_path))) {
                out->normal_has_height = true;
                out->any_pbr_found = true;
                break;
            }
        }
    }

    if (may_have_pbr && !out->orm_path[0]) {
        static const struct { const char *suf; r_orm_layout_t layout; } orm_sufs[] = {
            { "_orm",  R_ORM_LAYOUT_ORM  },
            { "_arm",  R_ORM_LAYOUT_ORM  },
            { "_rmo",  R_ORM_LAYOUT_RMO  },
            { "_mrao", R_ORM_LAYOUT_MRAO },
        };
        for (size_t i = 0; i < q_countof(orm_sufs); ++i) {
            if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, orm_sufs[i].suf) < sizeof(probe) &&
                r_mat_probe_image_stem(probe, out->orm_path, sizeof(out->orm_path))) {
                out->orm_layout = orm_sufs[i].layout;
                out->any_pbr_found = true;
                break;
            }
        }
    }

    if (may_have_pbr && !out->orm_path[0]) {
        if (!out->ao_path[0]) {
            static const char *const ao_sufs[] = { "_ao", "_occ" };
            for (size_t i = 0; i < q_countof(ao_sufs); ++i) {
                if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, ao_sufs[i]) < sizeof(probe) &&
                    r_mat_probe_image_stem(probe, out->ao_path, sizeof(out->ao_path))) {
                    out->any_pbr_found = true;
                    break;
                }
            }
        }
        if (!out->roughness_path[0]) {
            static const char *const r_sufs[] = { "_rough", "_roughness" };
            for (size_t i = 0; i < q_countof(r_sufs); ++i) {
                if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, r_sufs[i]) < sizeof(probe) &&
                    r_mat_probe_image_stem(probe, out->roughness_path, sizeof(out->roughness_path))) {
                    out->any_pbr_found = true;
                    break;
                }
            }
        }
        if (!out->metallic_path[0]) {
            static const char *const m_sufs[] = { "_metal", "_metallic" };
            for (size_t i = 0; i < q_countof(m_sufs); ++i) {
                if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, m_sufs[i]) < sizeof(probe) &&
                    r_mat_probe_image_stem(probe, out->metallic_path, sizeof(out->metallic_path))) {
                    out->any_pbr_found = true;
                    break;
                }
            }
        }
        if (!out->roughness_path[0] && !out->metallic_path[0]) {
            static const char *const s_sufs[] = { "_spec", "_specular" };
            for (size_t i = 0; i < q_countof(s_sufs); ++i) {
                if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, s_sufs[i]) < sizeof(probe) &&
                    r_mat_probe_image_stem(probe, out->spec_path, sizeof(out->spec_path))) {
                    out->any_pbr_found = true;
                    break;
                }
            }
            static const char *const g_sufs[] = { "_gloss", "_glossiness" };
            for (size_t i = 0; i < q_countof(g_sufs); ++i) {
                if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, g_sufs[i]) < sizeof(probe) &&
                    r_mat_probe_image_stem(probe, out->gloss_path, sizeof(out->gloss_path))) {
                    out->any_pbr_found = true;
                    break;
                }
            }
        }
    }

    if (may_have_glow && !out->glow_path[0]) {
        static const char *const e_sufs[] = { "_emissive", "_glow", "_luma" };
        for (size_t i = 0; i < q_countof(e_sufs); ++i) {
            if (Q_snprintf(probe, sizeof(probe), "%s%s", stem, e_sufs[i]) < sizeof(probe) &&
                r_mat_probe_image_stem(probe, out->glow_path, sizeof(out->glow_path))) {
                break;
            }
        }
    }

    if (!out->any_pbr_found) {
        r_mat_miss_record(stem, 2);
    }
    return out->any_pbr_found;
#else
    (void)ovr;
    return false;
#endif
}

/* =========================================================================
 * Companion Image Packing, Height-to-Normal, & Bounded Heuristic Synthesis
 * ========================================================================= */

static inline byte r_f2b(float v)
{
    int i = (int)(Q_clipf(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    return (byte)Q_clip(i, 0, 255);
}

static void r_sample_rgba_bilinear(const byte *src, int sw, int sh,
                                   float u, float v, float out_rgba[4])
{
    float fx = u * (float)sw - 0.5f;
    float fy = v * (float)sh - 0.5f;
    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;
    int x1 = x0 + 1;
    int y1 = y0 + 1;
    x0 = ((x0 % sw) + sw) % sw;
    y0 = ((y0 % sh) + sh) % sh;
    x1 = ((x1 % sw) + sw) % sw;
    y1 = ((y1 % sh) + sh) % sh;

    const byte *p00 = src + ((size_t)y0 * (size_t)sw + (size_t)x0) * 4u;
    const byte *p10 = src + ((size_t)y0 * (size_t)sw + (size_t)x1) * 4u;
    const byte *p01 = src + ((size_t)y1 * (size_t)sw + (size_t)x0) * 4u;
    const byte *p11 = src + ((size_t)y1 * (size_t)sw + (size_t)x1) * 4u;
    const float w00 = (1.0f - tx) * (1.0f - ty);
    const float w10 = tx * (1.0f - ty);
    const float w01 = (1.0f - tx) * ty;
    const float w11 = tx * ty;
    for (int c = 0; c < 4; ++c) {
        out_rgba[c] = (p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11) * (1.0f / 255.0f);
    }
}

static float r_luma_rgba_at(const byte *rgba, int w, int h, int x, int y)
{
    x = ((x % w) + w) % w;
    y = ((y % h) + h) % h;
    const byte *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    return (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) * (1.0f / 255.0f);
}

bool R_Material_BuildNormalHeightRgba(const byte *normal_rgba, int nw, int nh,
                                      bool is_bump, bool dx_normal_y,
                                      const byte *height_rgba, int hw, int hh,
                                      int *out_w, int *out_h,
                                      byte **out_rgba, bool *out_has_height)
{
    if (!out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;
    if (out_has_height) {
        *out_has_height = false;
    }

    int w = 0, h = 0;
    if (normal_rgba && nw > 0 && nh > 0) {
        w = nw;
        h = nh;
    } else if (height_rgba && hw > 0 && hh > 0) {
        w = hw;
        h = hh;
        is_bump = true;
        normal_rgba = height_rgba;
        nw = hw;
        nh = hh;
    } else {
        return false;
    }

    size_t bytes = (size_t)w * (size_t)h * 4u;
    byte *dst = (byte *)malloc(bytes);
    if (!dst) {
        return false;
    }

    bool any_height_variation = false;
    byte first_h = 128;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            byte *out = dst + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            float nx, ny, nz;
            float hv = 0.5f;

            if (is_bump) {
                /* 3x3 Sobel height-to-normal */
                float tl = r_luma_rgba_at(normal_rgba, nw, nh, x - 1, y - 1);
                float tc = r_luma_rgba_at(normal_rgba, nw, nh, x,     y - 1);
                float tr = r_luma_rgba_at(normal_rgba, nw, nh, x + 1, y - 1);
                float ml = r_luma_rgba_at(normal_rgba, nw, nh, x - 1, y);
                float mc = r_luma_rgba_at(normal_rgba, nw, nh, x,     y);
                float mr = r_luma_rgba_at(normal_rgba, nw, nh, x + 1, y);
                float bl = r_luma_rgba_at(normal_rgba, nw, nh, x - 1, y + 1);
                float bc = r_luma_rgba_at(normal_rgba, nw, nh, x,     y + 1);
                float br = r_luma_rgba_at(normal_rgba, nw, nh, x + 1, y + 1);
                float dx = (tr + 2.0f * mr + br) - (tl + 2.0f * ml + bl);
                float dy = (bl + 2.0f * bc + br) - (tl + 2.0f * tc + tr);
                const float strength = 2.0f;
                nx = -dx * strength;
                ny = -dy * strength;
                nz = 1.0f;
                float inv = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
                nx *= inv;
                ny *= inv;
                nz *= inv;
                hv = mc;
            } else {
                const byte *sp = normal_rgba + ((size_t)y * (size_t)nw + (size_t)x) * 4u;
                nx = sp[0] * (2.0f / 255.0f) - 1.0f;
                ny = sp[1] * (2.0f / 255.0f) - 1.0f;
                if (dx_normal_y) {
                    ny = -ny;
                }
                if (sp[2] <= 2) {
                    /* Two-channel RG / BC5 normal map: reconstruct Z cleanly */
                    float z2 = 1.0f - (nx * nx + ny * ny);
                    nz = sqrtf(z2 > 0.0f ? z2 : 0.0f);
                } else {
                    nz = sp[2] * (2.0f / 255.0f) - 1.0f;
                }
                float len = sqrtf(nx * nx + ny * ny + nz * nz);
                if (len > 1e-4f) {
                    nx /= len;
                    ny /= len;
                    nz /= len;
                } else {
                    nx = 0.0f;
                    ny = 0.0f;
                    nz = 1.0f;
                }
                hv = sp[3] * (1.0f / 255.0f);
            }

            if (height_rgba && hw > 0 && hh > 0) {
                float s[4];
                r_sample_rgba_bilinear(height_rgba, hw, hh,
                                       ((float)x + 0.5f) / (float)w,
                                       ((float)y + 0.5f) / (float)h, s);
                hv = 0.299f * s[0] + 0.587f * s[1] + 0.114f * s[2];
                any_height_variation = true;
            }

            byte hb = r_f2b(hv);
            if (x == 0 && y == 0) {
                first_h = hb;
            } else if (abs((int)hb - (int)first_h) > 2) {
                any_height_variation = true;
            }

            out[0] = r_f2b(nx * 0.5f + 0.5f);
            out[1] = r_f2b(ny * 0.5f + 0.5f);
            out[2] = r_f2b(nz * 0.5f + 0.5f);
            out[3] = hb;
        }
    }

    *out_w = w;
    *out_h = h;
    *out_rgba = dst;
    if (out_has_height) {
        *out_has_height = any_height_variation || is_bump || (height_rgba != NULL);
    }
    return true;
}

bool R_Material_PackOrmRgba(const byte *orm_rgba, int ow, int oh, r_orm_layout_t layout,
                            const byte *ao_rgba, int aw, int ah,
                            const byte *rough_rgba, int rw, int rh,
                            const byte *metal_rgba, int mw, int mh,
                            const byte *spec_rgba, int sw, int sh,
                            const byte *gloss_rgba, int gw, int gh,
                            int *out_w, int *out_h, byte **out_rgba)
{
    if (!out_w || !out_h || !out_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_rgba = NULL;

    int w = 0, h = 0;
    const struct { const byte *p; int iw; int ih; } inputs[] = {
        { orm_rgba,   ow, oh },
        { rough_rgba, rw, rh },
        { metal_rgba, mw, mh },
        { ao_rgba,    aw, ah },
        { spec_rgba,  sw, sh },
        { gloss_rgba, gw, gh },
    };
    for (size_t i = 0; i < q_countof(inputs); ++i) {
        if (inputs[i].p && inputs[i].iw > 0 && inputs[i].ih > 0) {
            if (inputs[i].iw > w) w = inputs[i].iw;
            if (inputs[i].ih > h) h = inputs[i].ih;
        }
    }
    if (w <= 0 || h <= 0) {
        return false;
    }

    size_t bytes = (size_t)w * (size_t)h * 4u;
    byte *dst = (byte *)malloc(bytes);
    if (!dst) {
        return false;
    }

    /* Fast 1:1 path when all provided inputs already match target (w, h):
     * avoids 4-tap bilinear float interpolation on every texel. */
    const bool exact_1to1 =
        (!orm_rgba   || (ow == w && oh == h)) &&
        (!ao_rgba    || (aw == w && ah == h)) &&
        (!rough_rgba || (rw == w && rh == h)) &&
        (!metal_rgba || (mw == w && mh == h)) &&
        (!spec_rgba  || (sw == w && sh == h)) &&
        (!gloss_rgba || (gw == w && gh == h));

    if (exact_1to1) {
        const size_t npix = (size_t)w * (size_t)h;
        for (size_t idx = 0; idx < npix; ++idx) {
            const size_t p4 = idx * 4u;
            byte out_ao = 255;
            byte out_r = 217; /* 0.85 */
            byte out_m = 0;

            if (orm_rgba) {
                if (layout == R_ORM_LAYOUT_RMO) {
                    out_r  = orm_rgba[p4 + 0];
                    out_m  = orm_rgba[p4 + 1];
                    out_ao = orm_rgba[p4 + 2];
                } else if (layout == R_ORM_LAYOUT_MRAO) {
                    out_m  = orm_rgba[p4 + 0];
                    out_r  = orm_rgba[p4 + 1];
                    out_ao = orm_rgba[p4 + 2];
                } else {
                    out_ao = orm_rgba[p4 + 0];
                    out_r  = orm_rgba[p4 + 1];
                    out_m  = orm_rgba[p4 + 2];
                }
            } else {
                if (ao_rgba) {
                    out_ao = ao_rgba[p4 + 0];
                }
                if (rough_rgba) {
                    out_r = rough_rgba[p4 + 0];
                } else if (gloss_rgba) {
                    out_r = (byte)(255u - gloss_rgba[p4 + 0]);
                }
                if (metal_rgba) {
                    out_m = metal_rgba[p4 + 0];
                } else if (spec_rgba) {
                    byte sr = spec_rgba[p4 + 0];
                    byte sg = spec_rgba[p4 + 1];
                    byte sb = spec_rgba[p4 + 2];
                    byte smax = (sr > sg) ? ((sr > sb) ? sr : sb) : ((sg > sb) ? sg : sb);
                    float max_c = (float)smax * (1.0f / 255.0f);
                    out_m = r_f2b(Q_clipf((max_c - 0.35f) / 0.55f, 0.0f, 1.0f));
                    if (!rough_rgba && !gloss_rgba) {
                        out_r = r_f2b(Q_clipf(1.0f - max_c * 0.75f, 0.15f, 0.92f));
                    }
                }
            }
            if (out_r < 10) out_r = 10; /* clamp >= 0.04 */
            dst[p4 + 0] = out_ao;
            dst[p4 + 1] = out_r;
            dst[p4 + 2] = out_m;
            dst[p4 + 3] = 255;
        }
        *out_w = w;
        *out_h = h;
        *out_rgba = dst;
        return true;
    }

    for (int y = 0; y < h; ++y) {
        float v = ((float)y + 0.5f) / (float)h;
        for (int x = 0; x < w; ++x) {
            float u = ((float)x + 0.5f) / (float)w;
            float ao = 1.0f;
            float rough = 0.85f;
            float metal = 0.0f;
            float s[4];

            if (orm_rgba && ow > 0 && oh > 0) {
                r_sample_rgba_bilinear(orm_rgba, ow, oh, u, v, s);
                if (layout == R_ORM_LAYOUT_RMO) {
                    rough = s[0];
                    metal = s[1];
                    ao    = s[2];
                } else if (layout == R_ORM_LAYOUT_MRAO) {
                    metal = s[0];
                    rough = s[1];
                    ao    = s[2];
                } else {
                    ao    = s[0];
                    rough = s[1];
                    metal = s[2];
                }
            } else {
                if (ao_rgba && aw > 0 && ah > 0) {
                    r_sample_rgba_bilinear(ao_rgba, aw, ah, u, v, s);
                    ao = s[0];
                }
                if (rough_rgba && rw > 0 && rh > 0) {
                    r_sample_rgba_bilinear(rough_rgba, rw, rh, u, v, s);
                    rough = s[0];
                } else if (gloss_rgba && gw > 0 && gh > 0) {
                    r_sample_rgba_bilinear(gloss_rgba, gw, gh, u, v, s);
                    rough = 1.0f - s[0];
                }
                if (metal_rgba && mw > 0 && mh > 0) {
                    r_sample_rgba_bilinear(metal_rgba, mw, mh, u, v, s);
                    metal = s[0];
                } else if (spec_rgba && sw > 0 && sh > 0) {
                    r_sample_rgba_bilinear(spec_rgba, sw, sh, u, v, s);
                    float max_c = max(s[0], max(s[1], s[2]));
                    /* Legacy specular -> metallic heuristic (high spec intensity -> conductor) */
                    metal = Q_clipf((max_c - 0.35f) / 0.55f, 0.0f, 1.0f);
                    if (!rough_rgba && !gloss_rgba) {
                        rough = Q_clipf(1.0f - max_c * 0.75f, 0.15f, 0.92f);
                    }
                }
            }

            byte *out = dst + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            out[0] = r_f2b(ao);
            out[1] = r_f2b(Q_clipf(rough, 0.04f, 1.0f));
            out[2] = r_f2b(Q_clipf(metal, 0.0f, 1.0f));
            out[3] = 255;
        }
    }

    *out_w = w;
    *out_h = h;
    *out_rgba = dst;
    return true;
}

static bool r_name_has_any(const char *lower, const char *const *tokens, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (strstr(lower, tokens[i])) {
            return true;
        }
    }
    return false;
}

r_mat_heuristic_class_t R_Material_ClassifyHeuristic(const char *tex_name,
                                                     surfflags_t surf_flags,
                                                     int step_id,
                                                     float *out_base_rough,
                                                     float *out_base_metal,
                                                     float *out_normal_strength)
{
    r_mat_heuristic_class_t cls = R_MAT_CLASS_DEFAULT;
    float rough = 0.80f;
    float metal = 0.0f;
    float nstr  = 1.15f;

    char lower[MAX_QPATH];
    r_mat_normalize_stem(tex_name ? tex_name : "", lower, sizeof(lower));

    static const char *const tok_metal[] = {
        "metal", "iron", "steel", "pipe", "grate", "vent", "girder", "beam",
        "door", "plate", "rivet", "chain", "bronze", "gold", "chrome", "brass",
        "rust", "duct", "rail", "crate_m", "armor", "weapon", "/w_", "/v_"
    };
    static const char *const tok_tech[] = {
        "comp", "tech", "panel", "console", "screen", "switch", "button",
        "trim", "mach", "lift", "elev", "power", "reactor", "laser", "energy"
    };
    static const char *const tok_tech_dir[] = {
        "base", "e1u", "e2u", "e3u", "fact"
    };
    static const char *const tok_wood[] = {
        "wood", "crate", "plank", "timber", "log", "bark", "barrel", "box"
    };
    static const char *const tok_glass[] = {
        "glass", "window", "wndw", "mirror", "lens", "crystal", "ice"
    };
    static const char *const tok_dirt[] = {
        "dirt", "mud", "sand", "gravel", "grass", "moss", "earth", "soil", "cliff", "cave"
    };
    static const char *const tok_snow[] = {
        "snow", "frost"
    };
    static const char *const tok_flesh[] = {
        "flesh", "skin", "meat", "blood", "gibs", "body", "strogg", "marine", "player", "monster"
    };
    static const char *const tok_concrete[] = {
        "conc", "stone", "rock", "brick", "wall", "floor", "ceil", "tile", "cement", "stucco", "cobble", "slate"
    };

    if (surf_flags & SURF_WARP) {
        cls = R_MAT_CLASS_LIQUID;
        rough = 0.14f;
        metal = 0.0f;
        nstr  = 0.85f;
    } else if (surf_flags & SURF_SLICK) {
        cls = R_MAT_CLASS_SLICK;
        rough = 0.24f;
        metal = 0.0f;
        nstr  = 0.90f;
    } else if (surf_flags & SURF_LIGHT) {
        cls = R_MAT_CLASS_EMISSIVE;
        rough = 0.35f;
        metal = 0.15f;
        nstr  = 0.90f;
    } else if ((surf_flags & (SURF_TRANS33 | SURF_TRANS66)) &&
               r_name_has_any(lower, tok_glass, q_countof(tok_glass))) {
        cls = R_MAT_CLASS_GLASS;
        rough = 0.12f;
        metal = 0.0f;
        nstr  = 0.50f;
    } else if (r_name_has_any(lower, tok_glass, q_countof(tok_glass))) {
        cls = R_MAT_CLASS_GLASS;
        rough = 0.16f;
        metal = 0.0f;
        nstr  = 0.60f;
    } else if (r_name_has_any(lower, tok_metal, q_countof(tok_metal)) ||
               step_id == FOOTSTEP_ID_LADDER) {
        cls = R_MAT_CLASS_METAL;
        rough = 0.44f;
        metal = 0.62f; /* Bounded weathered metal — never raw mirror chrome */
        nstr  = 1.25f;
    } else if (r_name_has_any(lower, tok_tech, q_countof(tok_tech))) {
        cls = R_MAT_CLASS_TECH;
        rough = 0.52f;
        metal = 0.42f;
        nstr  = 1.20f;
    } else if (r_name_has_any(lower, tok_wood, q_countof(tok_wood))) {
        cls = R_MAT_CLASS_WOOD;
        rough = 0.78f;
        metal = 0.0f;
        nstr  = 1.30f;
    } else if (r_name_has_any(lower, tok_snow, q_countof(tok_snow))) {
        cls = R_MAT_CLASS_SNOW;
        rough = 0.68f;
        metal = 0.0f;
        nstr  = 0.95f;
    } else if (r_name_has_any(lower, tok_dirt, q_countof(tok_dirt))) {
        cls = R_MAT_CLASS_DIRT;
        rough = 0.88f;
        metal = 0.0f;
        nstr  = 1.45f;
    } else if (r_name_has_any(lower, tok_flesh, q_countof(tok_flesh))) {
        cls = R_MAT_CLASS_FLESH;
        rough = 0.64f;
        metal = 0.0f;
        nstr  = 1.05f;
    } else if (r_name_has_any(lower, tok_concrete, q_countof(tok_concrete))) {
        cls = R_MAT_CLASS_CONCRETE;
        rough = 0.84f;
        metal = 0.0f;
        nstr  = 1.35f;
    } else if (r_name_has_any(lower, tok_tech_dir, q_countof(tok_tech_dir))) {
        cls = R_MAT_CLASS_TECH;
        rough = 0.56f;
        metal = 0.35f;
        nstr  = 1.18f;
    }

    if (out_base_rough)      *out_base_rough      = rough;
    if (out_base_metal)      *out_base_metal      = metal;
    if (out_normal_strength) *out_normal_strength = nstr;
    return cls;
}

typedef struct {
    const byte *src;
    int         sw, sh;
    int         dw, dh;
    float       base_rough;
    float       base_metal;
    float       nstr;
    byte       *out_norm;
    byte       *out_orm;
} r_synth_job_t;

static void r_synth_rows_job(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    const r_synth_job_t *j = (const r_synth_job_t *)user;
    (void)ctx;

    const int dw = j->dw;
    const int dh = j->dh;
    const int sw = j->sw;
    const int sh = j->sh;
    const float inv_dw = 1.0f / (float)dw;
    const float inv_dh = 1.0f / (float)dh;

    for (uint32_t y = begin; y < end; ++y) {
        const float v = ((float)y + 0.5f) * inv_dh;
        const int sy = Q_clip((int)(v * (float)sh), 0, sh - 1);
        for (int x = 0; x < dw; ++x) {
            const float u = ((float)x + 0.5f) * inv_dw;
            const int sx = Q_clip((int)(u * (float)sw), 0, sw - 1);

            float tl = r_luma_rgba_at(j->src, sw, sh, sx - 1, sy - 1);
            float tc = r_luma_rgba_at(j->src, sw, sh, sx,     sy - 1);
            float tr = r_luma_rgba_at(j->src, sw, sh, sx + 1, sy - 1);
            float ml = r_luma_rgba_at(j->src, sw, sh, sx - 1, sy);
            float mc = r_luma_rgba_at(j->src, sw, sh, sx,     sy);
            float mr = r_luma_rgba_at(j->src, sw, sh, sx + 1, sy);
            float bl = r_luma_rgba_at(j->src, sw, sh, sx - 1, sy + 1);
            float bc = r_luma_rgba_at(j->src, sw, sh, sx,     sy + 1);
            float br = r_luma_rgba_at(j->src, sw, sh, sx + 1, sy + 1);

            float dx = (tr + 2.0f * mr + br) - (tl + 2.0f * ml + bl);
            float dy = (bl + 2.0f * bc + br) - (tl + 2.0f * tc + tr);

            float nx = -dx * j->nstr;
            float ny = -dy * j->nstr;
            float nz = 1.0f;
            float inv = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
            nx *= inv;
            ny *= inv;
            nz *= inv;

            /* Local neighborhood average -> cavity AO + bounded roughness modulation */
            float avg = (tl + tc + tr + ml + mc + mr + bl + bc + br) * (1.0f / 9.0f);
            float cavity = Q_clipf(1.0f - max(0.0f, avg - mc) * 1.4f, 0.58f, 1.0f);
            float rough_var = (avg - mc) * 0.22f + fabsf(dx) * 0.05f + fabsf(dy) * 0.05f;
            float rough = Q_clipf(j->base_rough + rough_var,
                                  max(0.14f, j->base_rough - 0.14f),
                                  min(0.96f, j->base_rough + 0.14f));

            /* Modulate metallic gently by luminance on weathered metals; strictly 0 for non-metals */
            float metal = 0.0f;
            if (j->base_metal > 0.01f) {
                metal = Q_clipf(j->base_metal * (0.65f + 0.55f * mc), 0.0f, 0.78f);
            }

            size_t idx = ((size_t)y * (size_t)dw + (size_t)x) * 4u;
            j->out_norm[idx + 0] = r_f2b(nx * 0.5f + 0.5f);
            j->out_norm[idx + 1] = r_f2b(ny * 0.5f + 0.5f);
            j->out_norm[idx + 2] = r_f2b(nz * 0.5f + 0.5f);
            j->out_norm[idx + 3] = r_f2b(mc);

            j->out_orm[idx + 0] = r_f2b(cavity);
            j->out_orm[idx + 1] = r_f2b(rough);
            j->out_orm[idx + 2] = r_f2b(metal);
            j->out_orm[idx + 3] = 255;
        }
    }
}

bool R_Material_SynthesizeHeuristicRgba(const char *tex_name,
                                        surfflags_t surf_flags, int step_id,
                                        const byte *diffuse_rgba, int w, int h,
                                        int max_dim,
                                        int *out_w, int *out_h,
                                        byte **out_normal_rgba,
                                        byte **out_orm_rgba,
                                        r_mat_heuristic_class_t *out_class)
{
    if (!diffuse_rgba || w <= 0 || h <= 0 || !out_w || !out_h ||
        !out_normal_rgba || !out_orm_rgba) {
        return false;
    }
    *out_w = 0;
    *out_h = 0;
    *out_normal_rgba = NULL;
    *out_orm_rgba = NULL;

    if (max_dim <= 0) {
        max_dim = R_Material_MaxSynthDim();
    }
    int dw = w;
    int dh = h;
    while (dw > max_dim || dh > max_dim) {
        dw = max(dw >> 1, 1);
        dh = max(dh >> 1, 1);
    }

    float base_rough = 0.80f;
    float base_metal = 0.0f;
    float nstr = 1.15f;
    r_mat_heuristic_class_t cls = R_Material_ClassifyHeuristic(
        tex_name, surf_flags, step_id, &base_rough, &base_metal, &nstr);
    if (out_class) {
        *out_class = cls;
    }

    size_t bytes = (size_t)dw * (size_t)dh * 4u;
    byte *norm = (byte *)malloc(bytes);
    byte *orm  = (byte *)malloc(bytes);
    if (!norm || !orm) {
        free(norm);
        free(orm);
        return false;
    }

    r_synth_job_t job = {
        .src        = diffuse_rgba,
        .sw         = w,
        .sh         = h,
        .dw         = dw,
        .dh         = dh,
        .base_rough = base_rough,
        .base_metal = base_metal,
        .nstr       = nstr,
        .out_norm   = norm,
        .out_orm    = orm,
    };

    if (dh >= 64) {
        Jobs_ParallelFor("pbr_synth", (uint32_t)dh, 32u, JOB_PRIORITY_NORMAL,
                         r_synth_rows_job, &job, NULL);
    } else {
        r_synth_rows_job(&job, 0u, (uint32_t)dh, NULL);
    }

    *out_w = dw;
    *out_h = dh;
    *out_normal_rgba = norm;
    *out_orm_rgba = orm;
    return true;
}

/* =========================================================================
 * Clean-Room Energy-Compensated Cook-Torrance GGX Math
 * ========================================================================= */

float R_PBR_SrgbToLinear(float c)
{
    c = Q_clipf(c, 0.0f, 1.0f);
    if (c <= 0.04045f) {
        return c * (1.0f / 12.92f);
    }
    return powf((c + 0.055f) * (1.0f / 1.055f), 2.4f);
}

float R_PBR_LegacyLightToLinearIrradiance(float srgb_light)
{
    if (srgb_light <= 0.0f) {
        return 0.0f;
    }
    /* Match diffuse Lambertian BRDF (albedo / pi): multiplying linear light by pi
     * guarantees matte legacy and PBR surfaces agree in base brightness. */
    float lin = (srgb_light <= 1.0f)
        ? R_PBR_SrgbToLinear(srgb_light)
        : powf(srgb_light, 2.2f);
    return (float)M_PI * lin;
}

float R_PBR_IorToF0(float ior)
{
    ior = Q_clipf(ior, 1.0f, 3.0f);
    float r = (ior - 1.0f) / (ior + 1.0f);
    return r * r;
}

float R_PBR_GGX_NDF(float NdotH, float alpha)
{
    NdotH = Q_clipf(NdotH, 0.0f, 1.0f);
    float a = max(alpha, 0.0016f);
    float a2 = a * a;
    float d = (NdotH * NdotH) * (a2 - 1.0f) + 1.0f;
    return a2 / max((float)M_PI * d * d, 1e-7f);
}

float R_PBR_SmithGGX_Vis(float NdotV, float NdotL, float alpha)
{
    NdotV = max(NdotV, 1e-4f);
    NdotL = max(NdotL, 1e-4f);
    float a = max(alpha, 0.0016f);
    float a2 = a * a;
    float ggx_v = NdotL * sqrtf(NdotV * NdotV * (1.0f - a2) + a2);
    float ggx_l = NdotV * sqrtf(NdotL * NdotL * (1.0f - a2) + a2);
    return 0.5f / max(ggx_v + ggx_l, 1e-6f);
}

void R_PBR_SchlickFresnel(float VdotH, const vec3_t F0, vec3_t out_F)
{
    float m = 1.0f - Q_clipf(VdotH, 0.0f, 1.0f);
    float m2 = m * m;
    float m5 = m2 * m2 * m;
    for (int i = 0; i < 3; ++i) {
        out_F[i] = F0[i] + (1.0f - F0[i]) * m5;
    }
}

void R_PBR_MultiScatterComp(const vec3_t F0, float Ess, vec3_t out_comp)
{
    /* Fdez-Aguera / Turquin multiple-scattering GGX energy compensation:
     * comp = 1 + F0 * (1 / Ess - 1), restoring rough-conductor furnace energy. */
    float ess = Q_clipf(Ess, 0.05f, 1.0f);
    float inv_term = (1.0f / ess) - 1.0f;
    for (int i = 0; i < 3; ++i) {
        out_comp[i] = 1.0f + Q_clipf(F0[i], 0.0f, 1.0f) * inv_term;
    }
}

float R_PBR_ToksvigRoughness(float roughness, float avg_normal_len)
{
    float r = Q_clipf(roughness, 0.04f, 1.0f);
    float len = Q_clipf(avg_normal_len, 0.1f, 1.0f);
    float variance = (1.0f - len) / max(len, 0.1f);
    float a2 = r * r;
    float a2_eff = Q_clipf(a2 + variance * 0.5f, 0.0016f, 1.0f);
    return sqrtf(a2_eff);
}

void R_PBR_MultiBounceAO(float ao, const vec3_t albedo, vec3_t out_ao)
{
    /* Jimenez et al. (SIGGRAPH 2016) multi-bounce colored AO approximation */
    float x = Q_clipf(ao, 0.0f, 1.0f);
    for (int i = 0; i < 3; ++i) {
        float c = Q_clipf(albedo[i], 0.0f, 1.0f);
        float a =  2.0404f * c - 0.3324f;
        float b = -4.7951f * c + 0.6417f;
        float d =  2.7552f * c + 0.6903f;
        out_ao[i] = Q_clipf(x * ((x * a + b) * x + d), 0.0f, 1.0f);
    }
}

float R_PBR_SpecularAO(float NdotV, float ao, float roughness)
{
    /* Lagarde & de Rousiers (SIGGRAPH 2014) specular occlusion */
    float nv = Q_clipf(NdotV, 0.0f, 1.0f);
    float o = Q_clipf(ao, 0.0f, 1.0f);
    float r = Q_clipf(roughness, 0.04f, 1.0f);
    return Q_clipf(powf(nv + o, exp2f(-16.0f * r - 1.0f)) - 1.0f + o, 0.0f, 1.0f);
}

float R_PBR_HorizonOcclusion(const vec3_t R, const vec3_t N_geom)
{
    float h = Q_clipf(1.0f + 1.3f * DotProduct(R, N_geom), 0.0f, 1.0f);
    return h * h;
}

void R_PBR_EvalDirectBRDF(const vec3_t N, const vec3_t V, const vec3_t L,
                          const vec3_t albedo, float roughness, float metallic,
                          float ior, float Ess, vec3_t out_brdf)
{
    float NdotL = DotProduct(N, L);
    float NdotV = DotProduct(N, V);
    if (NdotL <= 0.0f || NdotV <= 0.0f) {
        VectorClear(out_brdf);
        return;
    }

    vec3_t H;
    VectorAdd(V, L, H);
    float hlen = VectorLength(H);
    if (hlen < 1e-6f) {
        VectorClear(out_brdf);
        return;
    }
    VectorScale(H, 1.0f / hlen, H);

    float NdotH = max(DotProduct(N, H), 0.0f);
    float VdotH = max(DotProduct(V, H), 0.0f);

    float r = Q_clipf(roughness, 0.04f, 1.0f);
    float alpha = r * r;
    float m = Q_clipf(metallic, 0.0f, 1.0f);
    float f0_dielectric = R_PBR_IorToF0(ior);

    vec3_t F0, F, ms_comp;
    for (int i = 0; i < 3; ++i) {
        F0[i] = f0_dielectric * (1.0f - m) + Q_clipf(albedo[i], 0.0f, 1.0f) * m;
    }
    R_PBR_SchlickFresnel(VdotH, F0, F);
    R_PBR_MultiScatterComp(F0, Ess, ms_comp);

    float D = R_PBR_GGX_NDF(NdotH, alpha);
    float Vis = R_PBR_SmithGGX_Vis(NdotV, NdotL, alpha);

    const float inv_pi = (float)(1.0 / M_PI);
    for (int i = 0; i < 3; ++i) {
        float spec = D * Vis * F[i] * ms_comp[i];
        float kd = (1.0f - F[i]) * (1.0f - m);
        float diff = kd * Q_clipf(albedo[i], 0.0f, 1.0f) * inv_pi;
        out_brdf[i] = max(diff + spec, 0.0f);
    }
}

/* =========================================================================
 * REND-16: Extended PBR (SSS, Energy-Conserving Clearcoat, Outdoor Wetness)
 * ========================================================================= */

void R_Material_HeuristicExtendedParams(const char *tex_name,
                                        surfflags_t surf_flags,
                                        int step_id,
                                        r_mat_heuristic_class_t cls,
                                        float *out_sss_strength,
                                        vec3_t out_sss_color,
                                        float *out_cc_strength,
                                        float *out_cc_roughness,
                                        float *out_wetness_scale)
{
    (void)step_id;
    float sss = 0.0f;
    vec3_t sss_col = { 1.0f, 0.35f, 0.22f };
    float cc = 0.0f;
    float cc_r = 0.12f;
    float wet = 1.0f;

    char lower[MAX_QPATH];
    r_mat_normalize_stem(tex_name ? tex_name : "", lower, sizeof(lower));

    static const char *const tok_foliage[] = { "leaf", "leaves", "vine", "foliage", "plant", "moss", "bush", "fern", "grass" };
    static const char *const tok_banner[]  = { "banner", "flag", "cloth", "curtain", "tent", "fabric", "carpet" };
    static const char *const tok_slime[]   = { "slime", "acid", "ooze", "goo", "bio", "sludge" };
    static const char *const tok_crystal[] = { "crystal", "gem", "amber", "jade", "ice", "wax" };
    static const char *const tok_visor[]   = { "visor", "helmet", "paint", "armor", "armour", "car", "enamel", "lacquer" };

    if (cls == R_MAT_CLASS_FLESH) {
        sss = 0.45f;
        VectorSet(sss_col, 0.95f, 0.28f, 0.18f);
        wet = 0.85f;
    } else if (r_name_has_any(lower, tok_foliage, q_countof(tok_foliage))) {
        sss = 0.48f;
        VectorSet(sss_col, 0.48f, 0.88f, 0.25f);
        wet = 1.15f;
    } else if (r_name_has_any(lower, tok_slime, q_countof(tok_slime))) {
        sss = 0.55f;
        VectorSet(sss_col, 0.35f, 0.95f, 0.22f);
        cc = 0.65f;
        cc_r = 0.08f;
    } else if (r_name_has_any(lower, tok_crystal, q_countof(tok_crystal))) {
        sss = 0.40f;
        VectorSet(sss_col, 0.72f, 0.90f, 1.0f);
        cc = 0.70f;
        cc_r = 0.07f;
    } else if (r_name_has_any(lower, tok_banner, q_countof(tok_banner))) {
        sss = 0.30f;
        VectorSet(sss_col, 0.92f, 0.85f, 0.76f);
        wet = 0.55f;
    }

    if (cls == R_MAT_CLASS_GLASS || cls == R_MAT_CLASS_SLICK) {
        cc = max(cc, 0.75f);
        cc_r = 0.06f;
    } else if (r_name_has_any(lower, tok_visor, q_countof(tok_visor))) {
        cc = max(cc, 0.55f);
        cc_r = 0.12f;
    } else if (cls == R_MAT_CLASS_TECH) {
        cc = max(cc, 0.25f);
        cc_r = 0.18f;
    }

    if (cls == R_MAT_CLASS_EMISSIVE || (surf_flags & SURF_LIGHT)) {
        wet = 0.15f;
    }

    if (out_sss_strength)  *out_sss_strength = sss;
    if (out_sss_color)     VectorCopy(sss_col, out_sss_color);
    if (out_cc_strength)   *out_cc_strength = cc;
    if (out_cc_roughness)  *out_cc_roughness = cc_r;
    if (out_wetness_scale) *out_wetness_scale = wet;
}

static void r_material_reset_ext_table_locked(void)
{
    memset(&r_pbr_ext_table, 0, sizeof(r_pbr_ext_table));
    /* Slot 0 is always neutral legacy/non-PBR fallback */
    r_pbr_ext_table.entries[0].p0[0] = 0.04f;
    r_pbr_ext_table.entries[0].p0[3] = 0.12f;
    r_pbr_ext_table.entries[0].p1[3] = 1.0f;
    r_pbr_ext_table.count = 1u;
    r_pbr_ext_table.generation++;
}

void R_Material_ResetExtTable(void)
{
    r_pbr_ext_lock();
    r_material_reset_ext_table_locked();
    r_pbr_ext_unlock();
}

static bool r_ext_mat_equal(const r_pbr_ext_mat_gpu_t *a, const r_pbr_ext_mat_gpu_t *b)
{
    for (int i = 0; i < 4; ++i) {
        if (fabsf(a->p0[i] - b->p0[i]) > 0.005f ||
            fabsf(a->p1[i] - b->p1[i]) > 0.005f ||
            fabsf(a->p2[i] - b->p2[i]) > 0.005f) {
            return false;
        }
    }
    return true;
}

uint8_t R_Material_AllocExtSlot(const r_pbr_ext_mat_gpu_t *entry)
{
    if (!entry) {
        return 0;
    }
    r_pbr_ext_lock();
    if (r_pbr_ext_table.count == 0) {
        r_material_reset_ext_table_locked();
    }
    for (uint32_t i = 1; i < r_pbr_ext_table.count; ++i) {
        if (r_ext_mat_equal(&r_pbr_ext_table.entries[i], entry)) {
            r_pbr_ext_unlock();
            return (uint8_t)i;
        }
    }
    if (r_pbr_ext_table.count < R_PBR_MAX_EXT_MATS) {
        uint32_t slot = r_pbr_ext_table.count;
        r_pbr_ext_table.entries[slot] = *entry;
        r_pbr_ext_table.count = slot + 1u;
        r_pbr_ext_table.generation++;
        r_pbr_ext_unlock();
        return (uint8_t)slot;
    }
    /* Table full: match closest mask4 entry */
    for (uint32_t i = 1; i < r_pbr_ext_table.count; ++i) {
        if (fabsf(r_pbr_ext_table.entries[i].p2[0] - entry->p2[0]) < 0.5f) {
            r_pbr_ext_unlock();
            return (uint8_t)i;
        }
    }
    r_pbr_ext_unlock();
    return 1;
}

const r_pbr_ext_mat_table_t *R_Material_GetExtTable(void)
{
    r_pbr_ext_lock();
    if (r_pbr_ext_table.count == 0) {
        r_material_reset_ext_table_locked();
    }
    r_pbr_ext_unlock();
    return &r_pbr_ext_table;
}

void R_Material_CopyExtTable(r_pbr_ext_mat_table_t *out)
{
    if (!out) {
        return;
    }
    r_pbr_ext_lock();
    if (r_pbr_ext_table.count == 0) {
        r_material_reset_ext_table_locked();
    }
    *out = r_pbr_ext_table;
    r_pbr_ext_unlock();
}

void R_Material_NotifyRainActivity(float intensity)
{
    float v = Q_clipf(intensity, 0.0f, 1.0f);
    if (v > r_pbr_rain_wetness) {
        r_pbr_rain_wetness = v;
    }
}

void R_Material_SetMapWeatherWetness(float wetness)
{
    r_pbr_map_wetness = Q_clipf(wetness, 0.0f, 1.0f);
}

void R_Material_TickWeather(float dt_sec)
{
    if (r_pbr_rain_wetness > 0.0f && dt_sec > 0.0f) {
        /* Gentle 12-second drying decay once rain particles cease */
        r_pbr_rain_wetness = max(r_pbr_rain_wetness - dt_sec * (1.0f / 12.0f), 0.0f);
    }
}

float R_PBR_ComputeWetnessMask(float sky_exposure, float weather_wetness,
                               float mat_wetness_scale)
{
    /* Strictly 0 on roofed indoor surfaces (sky_exposure <= 0.02) */
    if (sky_exposure <= 0.02f || weather_wetness <= 0.001f || mat_wetness_scale <= 0.001f) {
        return 0.0f;
    }
    float sky_t = Q_clipf((sky_exposure - 0.02f) / 0.38f, 0.0f, 1.0f);
    sky_t = sky_t * sky_t * (3.0f - 2.0f * sky_t);
    return Q_clipf(sky_t * weather_wetness * mat_wetness_scale, 0.0f, 1.0f);
}

void R_PBR_EvalExtendedBRDF(const vec3_t N, const vec3_t V, const vec3_t L,
                            const vec3_t albedo, float roughness, float metallic,
                            float ior, float Ess,
                            float sss_strength, const vec3_t sss_color,
                            float cc_strength, float cc_roughness, float Ess_cc,
                            vec3_t out_brdf)
{
    float NdotL = DotProduct(N, L);
    float NdotV = DotProduct(N, V);
    if (NdotV <= 0.0f) {
        VectorClear(out_brdf);
        return;
    }

    const float m = Q_clipf(metallic, 0.0f, 1.0f);
    const float sss = Q_clipf(sss_strength, 0.0f, 1.0f) * (1.0f - m);
    const float cc = Q_clipf(cc_strength, 0.0f, 1.0f);
    const float inv_pi = (float)(1.0 / M_PI);

    vec3_t base = { 0.0f, 0.0f, 0.0f };
    float Fc_atten = 1.0f;
    float spec_cc = 0.0f;

    if (NdotL > 0.0f) {
        R_PBR_EvalDirectBRDF(N, V, L, albedo, roughness, metallic, ior, Ess, base);
        if (cc > 1e-4f) {
            vec3_t H;
            VectorAdd(V, L, H);
            float hlen = VectorLength(H);
            if (hlen > 1e-6f) {
                VectorScale(H, 1.0f / hlen, H);
                float NdotH = max(DotProduct(N, H), 0.0f);
                float VdotH = max(DotProduct(V, H), 0.0f);
                float r_cc = Q_clipf(cc_roughness, 0.04f, 1.0f);
                float a_cc = r_cc * r_cc;
                float D_cc = R_PBR_GGX_NDF(NdotH, a_cc);
                float Vis_cc = R_PBR_SmithGGX_Vis(NdotV, NdotL, a_cc);
                float schlick = powf(Q_clipf(1.0f - VdotH, 0.0f, 1.0f), 5.0f);
                float F_cc = 0.04f + 0.96f * schlick;
                float ms_cc = 1.0f + 0.04f * (1.0f / max(Ess_cc, 0.05f) - 1.0f);
                Fc_atten = 1.0f - cc * F_cc;
                spec_cc = cc * D_cc * Vis_cc * F_cc * ms_cc;
            }
        }
    }

    vec3_t sss_term = { 0.0f, 0.0f, 0.0f };
    if (sss > 1e-4f && sss_color) {
        /* Energy-conserving wrap-diffuse terminator bleed + back-lit transmission */
        const float wrap = 0.45f * sss;
        const float ndl_wrap = max((NdotL + wrap) / (1.0f + wrap), 0.0f);
        const float wrap_extra = max(ndl_wrap / (1.0f + wrap) - max(NdotL, 0.0f), 0.0f);
        vec3_t back_h;
        for (int i = 0; i < 3; ++i) {
            back_h[i] = -L[i] + N[i] * 0.35f;
        }
        float bh_len = VectorLength(back_h);
        float back_lit = 0.0f;
        if (bh_len > 1e-5f) {
            VectorScale(back_h, 1.0f / bh_len, back_h);
            back_lit = powf(Q_clipf(DotProduct(V, back_h), 0.0f, 1.0f), 3.0f) *
                       Q_clipf(0.35f - NdotL * 0.5f, 0.0f, 1.0f);
        }
        for (int i = 0; i < 3; ++i) {
            float sc = Q_clipf(sss_color[i], 0.0f, 1.0f);
            float alb = Q_clipf(albedo[i], 0.0f, 1.0f);
            sss_term[i] = sss * sc * alb * inv_pi * (wrap_extra + back_lit * 0.45f);
        }
    }

    for (int i = 0; i < 3; ++i) {
        out_brdf[i] = max((base[i] + sss_term[i]) * Fc_atten + spec_cc, 0.0f);
    }
}

/* =========================================================================
 * Job-Parallelized Tangent-Space Generation (BSP & MikkTSpace-Compatible Mesh)
 * ========================================================================= */

void R_Tangent_ComputeBspVertex(const vec3_t normal,
                                const vec3_t s_axis,
                                const vec3_t t_axis,
                                vec4_t out_tangent)
{
    vec3_t n = { normal[0], normal[1], normal[2] };
    float nlen = VectorLength(n);
    if (nlen < 1e-6f) {
        Vector4Set(out_tangent, 1.0f, 0.0f, 0.0f, 1.0f);
        return;
    }
    VectorScale(n, 1.0f / nlen, n);

    /* Gram-Schmidt orthogonalization: T = normalize(s_axis - N * dot(N, s_axis)) */
    float nds = DotProduct(n, s_axis);
    vec3_t t;
    VectorMA(s_axis, -nds, n, t);
    float tlen = VectorLength(t);
    if (tlen < 1e-5f) {
        /* Fallback orthogonal axis when s_axis is collinear with normal */
        vec3_t ref = { 0.0f, 0.0f, 1.0f };
        if (fabsf(n[2]) > 0.9f) {
            VectorSet(ref, 1.0f, 0.0f, 0.0f);
        }
        CrossProduct(ref, n, t);
        tlen = VectorLength(t);
    }
    VectorScale(t, 1.0f / max(tlen, 1e-6f), t);

    vec3_t b_calc;
    CrossProduct(n, t, b_calc);
    float handedness = (DotProduct(b_calc, t_axis) < 0.0f) ? -1.0f : 1.0f;

    out_tangent[0] = t[0];
    out_tangent[1] = t[1];
    out_tangent[2] = t[2];
    out_tangent[3] = handedness;
}

typedef struct {
    const float *normals;
    size_t       norm_stride;
    const vec3_t *tan_acc;
    const vec3_t *bitan_acc;
    vec4_t       *out_tangents;
} r_tan_ortho_job_t;

static void r_tan_ortho_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    const r_tan_ortho_job_t *j = (const r_tan_ortho_job_t *)user;
    (void)ctx;
    for (uint32_t v = begin; v < end; ++v) {
        const float *np = j->normals + (size_t)v * j->norm_stride;
        R_Tangent_ComputeBspVertex(np, j->tan_acc[v], j->bitan_acc[v], j->out_tangents[v]);
    }
}

void R_Tangent_ComputeMesh(const float *positions, size_t pos_stride_floats,
                           const float *normals, size_t norm_stride_floats,
                           const float *uvs, size_t uv_stride_floats,
                           uint32_t num_verts,
                           const uint32_t *indices, uint32_t num_indices,
                           vec4_t *out_tangents)
{
    if (!positions || !normals || !uvs || !out_tangents || !num_verts) {
        return;
    }

    vec3_t *tan_acc   = (vec3_t *)calloc(num_verts, sizeof(vec3_t));
    vec3_t *bitan_acc = (vec3_t *)calloc(num_verts, sizeof(vec3_t));
    if (!tan_acc || !bitan_acc) {
        free(tan_acc);
        free(bitan_acc);
        for (uint32_t v = 0; v < num_verts; ++v) {
            Vector4Set(out_tangents[v], 1.0f, 0.0f, 0.0f, 1.0f);
        }
        return;
    }

    const uint32_t tri_count = indices ? (num_indices / 3u) : (num_verts / 3u);
    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t i0 = indices ? indices[t * 3u + 0u] : (t * 3u + 0u);
        uint32_t i1 = indices ? indices[t * 3u + 1u] : (t * 3u + 1u);
        uint32_t i2 = indices ? indices[t * 3u + 2u] : (t * 3u + 2u);
        if (i0 >= num_verts || i1 >= num_verts || i2 >= num_verts) {
            continue;
        }
        const float *p0 = positions + (size_t)i0 * pos_stride_floats;
        const float *p1 = positions + (size_t)i1 * pos_stride_floats;
        const float *p2 = positions + (size_t)i2 * pos_stride_floats;
        const float *u0 = uvs + (size_t)i0 * uv_stride_floats;
        const float *u1 = uvs + (size_t)i1 * uv_stride_floats;
        const float *u2 = uvs + (size_t)i2 * uv_stride_floats;

        vec3_t e1 = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
        vec3_t e2 = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
        float du1 = u1[0] - u0[0];
        float dv1 = u1[1] - u0[1];
        float du2 = u2[0] - u0[0];
        float dv2 = u2[1] - u0[1];
        float det = du1 * dv2 - du2 * dv1;
        if (fabsf(det) < 1e-8f) {
            continue;
        }
        float inv_det = 1.0f / det;
        vec3_t face_t = {
            (dv2 * e1[0] - dv1 * e2[0]) * inv_det,
            (dv2 * e1[1] - dv1 * e2[1]) * inv_det,
            (dv2 * e1[2] - dv1 * e2[2]) * inv_det,
        };
        vec3_t face_b = {
            (-du2 * e1[0] + du1 * e2[0]) * inv_det,
            (-du2 * e1[1] + du1 * e2[1]) * inv_det,
            (-du2 * e1[2] + du1 * e2[2]) * inv_det,
        };

        /* Weight by triangle area (cross-product magnitude) */
        vec3_t cross;
        CrossProduct(e1, e2, cross);
        float weight = max(VectorLength(cross), 1e-6f);
        VectorMA(tan_acc[i0],   weight, face_t, tan_acc[i0]);
        VectorMA(tan_acc[i1],   weight, face_t, tan_acc[i1]);
        VectorMA(tan_acc[i2],   weight, face_t, tan_acc[i2]);
        VectorMA(bitan_acc[i0], weight, face_b, bitan_acc[i0]);
        VectorMA(bitan_acc[i1], weight, face_b, bitan_acc[i1]);
        VectorMA(bitan_acc[i2], weight, face_b, bitan_acc[i2]);
    }

    r_tan_ortho_job_t job = {
        .normals      = normals,
        .norm_stride  = norm_stride_floats,
        .tan_acc      = tan_acc,
        .bitan_acc    = bitan_acc,
        .out_tangents = out_tangents,
    };
    if (num_verts >= 512u) {
        Jobs_ParallelFor("pbr_tangent", num_verts, 256u, JOB_PRIORITY_NORMAL,
                         r_tan_ortho_range, &job, NULL);
    } else {
        r_tan_ortho_range(&job, 0u, num_verts, NULL);
    }

    free(tan_acc);
    free(bitan_acc);
}

static inline uint32_t r_pack_snorm10(float v)
{
    int i = (int)lrintf(Q_clipf(v, -1.0f, 1.0f) * 511.0f);
    return ((uint32_t)i) & 0x3FFu;
}

static inline float r_unpack_snorm10(uint32_t bits)
{
    int32_t s = (int32_t)(bits & 0x3FFu);
    if (s & 0x200) {
        s |= ~0x3FF;
    }
    return Q_clipf((float)s * (1.0f / 511.0f), -1.0f, 1.0f);
}

uint32_t R_Tangent_PackSnorm10_10_10_2(const vec4_t t)
{
    uint32_t x = r_pack_snorm10(t[0]);
    uint32_t y = r_pack_snorm10(t[1]);
    uint32_t z = r_pack_snorm10(t[2]);
    uint32_t w = (t[3] < 0.0f) ? 3u : 1u; /* 2-bit signed: -1 => 0b11, +1 => 0b01 */
    return x | (y << 10) | (z << 20) | (w << 30);
}

void R_Tangent_UnpackSnorm10_10_10_2(uint32_t packed, vec4_t out)
{
    out[0] = r_unpack_snorm10(packed);
    out[1] = r_unpack_snorm10(packed >> 10);
    out[2] = r_unpack_snorm10(packed >> 20);
    out[3] = ((packed >> 30) & 2u) ? -1.0f : 1.0f;
}

/* =========================================================================
 * Split-Sum GGX BRDF Integration LUT & Skybox GGX Prefiltered Environment
 * ========================================================================= */

static float r_radical_inverse_vdc(uint32_t bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return (float)bits * 2.3283064365386963e-10f;
}

static void r_importance_sample_ggx(float xi0, float xi1, float alpha,
                                    const vec3_t N, vec3_t out_H)
{
    float phi = (float)(2.0 * M_PI) * xi0;
    float a2 = alpha * alpha;
    float cos_theta = sqrtf(max((1.0f - xi1) / max(1.0f + (a2 - 1.0f) * xi1, 1e-6f), 0.0f));
    float sin_theta = sqrtf(max(1.0f - cos_theta * cos_theta, 0.0f));

    vec3_t h_tan = { cosf(phi) * sin_theta, sinf(phi) * sin_theta, cos_theta };
    vec3_t up = { 0.0f, 0.0f, 1.0f };
    if (fabsf(N[2]) > 0.999f) {
        VectorSet(up, 1.0f, 0.0f, 0.0f);
    }
    vec3_t tan_x, tan_y;
    CrossProduct(up, N, tan_x);
    VectorNormalize(tan_x);
    CrossProduct(N, tan_x, tan_y);

    out_H[0] = tan_x[0] * h_tan[0] + tan_y[0] * h_tan[1] + N[0] * h_tan[2];
    out_H[1] = tan_x[1] * h_tan[0] + tan_y[1] * h_tan[1] + N[1] * h_tan[2];
    out_H[2] = tan_x[2] * h_tan[0] + tan_y[2] * h_tan[1] + N[2] * h_tan[2];
    VectorNormalize(out_H);
}

static float r_smith_g_ibl(float NdotV, float NdotL, float alpha)
{
    /* Height-correlated Smith G2 for GGX importance sampling */
    float a2 = alpha * alpha;
    float gv = NdotL * sqrtf(NdotV * NdotV * (1.0f - a2) + a2);
    float gl = NdotV * sqrtf(NdotL * NdotL * (1.0f - a2) + a2);
    return (2.0f * NdotL * NdotV) / max(gv + gl, 1e-6f);
}

typedef struct {
    int    size;
    float *out_rgba32f;
} r_brdf_lut_job_t;

static void r_brdf_lut_rows(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    const r_brdf_lut_job_t *j = (const r_brdf_lut_job_t *)user;
    (void)ctx;
    const int size = j->size;
    const uint32_t sample_count = 128u;
    const vec3_t N = { 0.0f, 0.0f, 1.0f };

    for (uint32_t y = begin; y < end; ++y) {
        float roughness = Q_clipf(((float)y + 0.5f) / (float)size, 0.04f, 1.0f);
        float alpha = roughness * roughness;
        for (int x = 0; x < size; ++x) {
            float NdotV = Q_clipf(((float)x + 0.5f) / (float)size, 1e-3f, 1.0f);
            vec3_t V = { sqrtf(max(1.0f - NdotV * NdotV, 0.0f)), 0.0f, NdotV };

            float A = 0.0f;
            float B = 0.0f;
            for (uint32_t i = 0; i < sample_count; ++i) {
                float xi0 = (float)i / (float)sample_count;
                float xi1 = r_radical_inverse_vdc(i);
                vec3_t H;
                r_importance_sample_ggx(xi0, xi1, alpha, N, H);
                float VdotH = max(DotProduct(V, H), 0.0f);
                vec3_t L;
                VectorScale(H, 2.0f * VdotH, L);
                VectorSubtract(L, V, L);

                float NdotL = L[2];
                float NdotH = max(H[2], 1e-5f);
                if (NdotL > 0.0f) {
                    float G = r_smith_g_ibl(NdotV, NdotL, alpha);
                    float G_vis = (G * VdotH) / max(NdotH * NdotV, 1e-5f);
                    float m = 1.0f - VdotH;
                    float m2 = m * m;
                    float Fc = m2 * m2 * m;
                    A += (1.0f - Fc) * G_vis;
                    B += Fc * G_vis;
                }
            }
            A /= (float)sample_count;
            B /= (float)sample_count;
            float ess = Q_clipf(A + B, 0.05f, 1.0f);

            float *dst = j->out_rgba32f + ((size_t)y * (size_t)size + (size_t)x) * 4u;
            dst[0] = Q_clipf(A, 0.0f, 1.0f);
            dst[1] = Q_clipf(B, 0.0f, 1.0f);
            dst[2] = ess;
            dst[3] = 1.0f;
        }
    }
}

void R_IBL_GenerateBrdfLut(int size, float *out_rgba32f)
{
    if (size <= 0 || !out_rgba32f) {
        return;
    }
    r_brdf_lut_job_t job = { .size = size, .out_rgba32f = out_rgba32f };
    if (size >= 32) {
        Jobs_ParallelFor("pbr_brdf_lut", (uint32_t)size, 16u, JOB_PRIORITY_NORMAL,
                         r_brdf_lut_rows, &job, NULL);
    } else {
        r_brdf_lut_rows(&job, 0u, (uint32_t)size, NULL);
    }
}

void R_IBL_SampleBrdfLutCpu(const float *lut_rgba32f, int size,
                            float NdotV, float roughness,
                            float *out_scale, float *out_bias, float *out_ess)
{
    if (!lut_rgba32f || size <= 0) {
        if (out_scale) *out_scale = 1.0f;
        if (out_bias)  *out_bias  = 0.0f;
        if (out_ess)   *out_ess   = 1.0f;
        return;
    }
    float fx = Q_clipf(NdotV, 0.0f, 1.0f) * (float)(size - 1);
    float fy = Q_clipf(roughness, 0.0f, 1.0f) * (float)(size - 1);
    int x0 = Q_clip((int)floorf(fx), 0, size - 1);
    int y0 = Q_clip((int)floorf(fy), 0, size - 1);
    int x1 = min(x0 + 1, size - 1);
    int y1 = min(y0 + 1, size - 1);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;

    const float *p00 = lut_rgba32f + ((size_t)y0 * (size_t)size + (size_t)x0) * 4u;
    const float *p10 = lut_rgba32f + ((size_t)y0 * (size_t)size + (size_t)x1) * 4u;
    const float *p01 = lut_rgba32f + ((size_t)y1 * (size_t)size + (size_t)x0) * 4u;
    const float *p11 = lut_rgba32f + ((size_t)y1 * (size_t)size + (size_t)x1) * 4u;
    float w00 = (1.0f - tx) * (1.0f - ty);
    float w10 = tx * (1.0f - ty);
    float w01 = (1.0f - tx) * ty;
    float w11 = tx * ty;

    float sc = p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11;
    float bi = p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11;
    float es = p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11;
    if (out_scale) *out_scale = sc;
    if (out_bias)  *out_bias  = bi;
    if (out_ess)   *out_ess   = es;
}

size_t R_IBL_CalcEnvMipFloats(int env_w, int env_h, int mip_count)
{
    size_t total = 0;
    int w = max(env_w, 1);
    int h = max(env_h, 1);
    for (int m = 0; m < mip_count; ++m) {
        total += (size_t)w * (size_t)h * 4u;
        w = max(w >> 1, 1);
        h = max(h >> 1, 1);
    }
    return total;
}

static float r_ibl_srgb_lut[256];
static bool  r_ibl_srgb_lut_ready;

static void r_ibl_ensure_srgb_lut(void)
{
    if (r_ibl_srgb_lut_ready)
        return;
    for (int i = 0; i < 256; ++i) {
        r_ibl_srgb_lut[i] = R_PBR_SrgbToLinear((float)i * (1.0f / 255.0f));
    }
    r_ibl_srgb_lut_ready = true;
}

static inline float r_ibl_srgb_approx(float s)
{
    float fi = Q_clipf(s, 0.0f, 1.0f) * 255.0f;
    int i0 = (int)fi;
    int i1 = min(i0 + 1, 255);
    float t = fi - (float)i0;
    return r_ibl_srgb_lut[i0] + (r_ibl_srgb_lut[i1] - r_ibl_srgb_lut[i0]) * t;
}

static void r_ibl_sample_skybox_linear(const byte *const faces_rgba[6],
                                       const int face_w[6], const int face_h[6],
                                       const vec3_t dir, vec3_t out_lin)
{
    /* Standard Quake 2 skybox face ordering: 0=rt(+X), 1=bk(-Y), 2=lf(-X), 3=ft(+Y), 4=up(+Z), 5=dn(-Z) */
    bool has_any = false;
    if (faces_rgba) {
        for (int i = 0; i < 6; ++i) {
            if (faces_rgba[i] && face_w && face_h && face_w[i] > 0 && face_h[i] > 0) {
                has_any = true;
                break;
            }
        }
    }
    if (!has_any) {
        /* Neutral industrial indoor fallback hemisphere (warm ceiling, cool floor) */
        float z = Q_clipf(dir[2] * 0.5f + 0.5f, 0.0f, 1.0f);
        out_lin[0] = 0.045f + 0.145f * z;
        out_lin[1] = 0.050f + 0.135f * z;
        out_lin[2] = 0.060f + 0.120f * z;
        return;
    }

    float ax = fabsf(dir[0]);
    float ay = fabsf(dir[1]);
    float az = fabsf(dir[2]);
    int face = 4;
    float u = 0.5f, v = 0.5f;

    if (ax >= ay && ax >= az) {
        float inv = 1.0f / max(ax, 1e-5f);
        if (dir[0] >= 0.0f) {
            face = 0; /* +X (rt) */
            u = 0.5f * (-dir[1] * inv + 1.0f);
            v = 0.5f * (-dir[2] * inv + 1.0f);
        } else {
            face = 2; /* -X (lf) */
            u = 0.5f * (dir[1] * inv + 1.0f);
            v = 0.5f * (-dir[2] * inv + 1.0f);
        }
    } else if (ay >= ax && ay >= az) {
        float inv = 1.0f / max(ay, 1e-5f);
        if (dir[1] >= 0.0f) {
            face = 3; /* +Y (ft) */
            u = 0.5f * (dir[0] * inv + 1.0f);
            v = 0.5f * (-dir[2] * inv + 1.0f);
        } else {
            face = 1; /* -Y (bk) */
            u = 0.5f * (-dir[0] * inv + 1.0f);
            v = 0.5f * (-dir[2] * inv + 1.0f);
        }
    } else {
        float inv = 1.0f / max(az, 1e-5f);
        if (dir[2] >= 0.0f) {
            face = 4; /* +Z (up) */
            u = 0.5f * (dir[0] * inv + 1.0f);
            v = 0.5f * (dir[1] * inv + 1.0f);
        } else {
            face = 5; /* -Z (dn) */
            u = 0.5f * (dir[0] * inv + 1.0f);
            v = 0.5f * (-dir[1] * inv + 1.0f);
        }
    }

    if (!faces_rgba[face] || face_w[face] <= 0 || face_h[face] <= 0) {
        VectorSet(out_lin, 0.08f, 0.08f, 0.09f);
        return;
    }

    float s[4];
    r_sample_rgba_bilinear(faces_rgba[face], face_w[face], face_h[face],
                           Q_clipf(u, 0.0f, 1.0f), Q_clipf(v, 0.0f, 1.0f), s);
    out_lin[0] = r_ibl_srgb_approx(s[0]);
    out_lin[1] = r_ibl_srgb_approx(s[1]);
    out_lin[2] = r_ibl_srgb_approx(s[2]);
}

static void r_ibl_equirect_to_dir(float u, float v, vec3_t out_dir)
{
    /* Matches GLSL: u = atan(dir.y, dir.x) / (2*pi) + 0.5, v = acos(dir.z) / pi */
    float phi = (u - 0.5f) * (float)(2.0 * M_PI);
    float theta = v * (float)M_PI;
    float sin_t = sinf(theta);
    out_dir[0] = sin_t * cosf(phi);
    out_dir[1] = sin_t * sinf(phi);
    out_dir[2] = cosf(theta);
}

typedef struct {
    const byte *const *faces_rgba;
    const int         *face_w;
    const int         *face_h;
    int                w;
    int                h;
    float              roughness;
    float             *dst;
} r_ibl_mip_job_t;

static void r_ibl_mip_rows(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    const r_ibl_mip_job_t *j = (const r_ibl_mip_job_t *)user;
    (void)ctx;
    const uint32_t samples = (j->roughness <= 0.02f) ? 1u : 32u;
    const float alpha = max(j->roughness * j->roughness, 0.002f);

    for (uint32_t y = begin; y < end; ++y) {
        float v = ((float)y + 0.5f) / (float)j->h;
        for (int x = 0; x < j->w; ++x) {
            float u = ((float)x + 0.5f) / (float)j->w;
            vec3_t N;
            r_ibl_equirect_to_dir(u, v, N);
            vec3_t acc = { 0.0f, 0.0f, 0.0f };
            float w_sum = 0.0f;

            if (samples == 1u) {
                r_ibl_sample_skybox_linear(j->faces_rgba, j->face_w, j->face_h, N, acc);
                w_sum = 1.0f;
            } else {
                for (uint32_t i = 0; i < samples; ++i) {
                    float xi0 = (float)i / (float)samples;
                    float xi1 = r_radical_inverse_vdc(i);
                    vec3_t H, L, col;
                    r_importance_sample_ggx(xi0, xi1, alpha, N, H);
                    float ndh = max(DotProduct(N, H), 0.0f);
                    VectorScale(H, 2.0f * ndh, L);
                    VectorSubtract(L, N, L);
                    float ndl = DotProduct(N, L);
                    if (ndl > 0.0f) {
                        r_ibl_sample_skybox_linear(j->faces_rgba, j->face_w, j->face_h, L, col);
                        VectorMA(acc, ndl, col, acc);
                        w_sum += ndl;
                    }
                }
            }

            float inv_w = (w_sum > 1e-5f) ? (1.0f / w_sum) : 0.0f;
            float *out = j->dst + ((size_t)y * (size_t)j->w + (size_t)x) * 4u;
            out[0] = acc[0] * inv_w;
            out[1] = acc[1] * inv_w;
            out[2] = acc[2] * inv_w;
            out[3] = 1.0f;
        }
    }
}

void R_IBL_GenerateEnvFromSkybox(const byte *const faces_rgba[6],
                                 const int face_w[6], const int face_h[6],
                                 int env_w, int env_h, int mip_count,
                                 float *out_mips_rgba32f,
                                 vec3_t out_sh_irradiance[9])
{
    if (!out_mips_rgba32f || env_w <= 0 || env_h <= 0 || mip_count <= 0) {
        return;
    }
    r_ibl_ensure_srgb_lut();

    float *cursor = out_mips_rgba32f;
    int w = env_w;
    int h = env_h;
    for (int m = 0; m < mip_count; ++m) {
        float rough = (mip_count > 1) ? ((float)m / (float)(mip_count - 1)) : 0.0f;
        r_ibl_mip_job_t job = {
            .faces_rgba = faces_rgba,
            .face_w     = face_w,
            .face_h     = face_h,
            .w          = w,
            .h          = h,
            .roughness  = rough,
            .dst        = cursor,
        };
        if (h >= 16) {
            Jobs_ParallelFor("pbr_ibl_env", (uint32_t)h, 8u, JOB_PRIORITY_NORMAL,
                             r_ibl_mip_rows, &job, NULL);
        } else {
            r_ibl_mip_rows(&job, 0u, (uint32_t)h, NULL);
        }
        cursor += (size_t)w * (size_t)h * 4u;
        w = max(w >> 1, 1);
        h = max(h >> 1, 1);
    }

    if (out_sh_irradiance) {
        memset(out_sh_irradiance, 0, sizeof(vec3_t) * 9u);
        double w_total = 0.0;
        for (int y = 0; y < env_h; ++y) {
            float v = ((float)y + 0.5f) / (float)env_h;
            float sin_theta = sinf(v * (float)M_PI);
            for (int x = 0; x < env_w; ++x) {
                float u = ((float)x + 0.5f) / (float)env_w;
                vec3_t d;
                r_ibl_equirect_to_dir(u, v, d);
                const float *rgb = out_mips_rgba32f + ((size_t)y * (size_t)env_w + (size_t)x) * 4u;
                float weight = max(sin_theta, 1e-4f);
                w_total += (double)weight;

                float sh[9];
                sh[0] = 0.282095f;
                sh[1] = 0.488603f * d[1];
                sh[2] = 0.488603f * d[2];
                sh[3] = 0.488603f * d[0];
                sh[4] = 1.092548f * d[0] * d[1];
                sh[5] = 1.092548f * d[1] * d[2];
                sh[6] = 0.315392f * (3.0f * d[2] * d[2] - 1.0f);
                sh[7] = 1.092548f * d[0] * d[2];
                sh[8] = 0.546274f * (d[0] * d[0] - d[1] * d[1]);
                for (int b = 0; b < 9; ++b) {
                    out_sh_irradiance[b][0] += rgb[0] * sh[b] * weight;
                    out_sh_irradiance[b][1] += rgb[1] * sh[b] * weight;
                    out_sh_irradiance[b][2] += rgb[2] * sh[b] * weight;
                }
            }
        }
        float norm = (w_total > 1e-6) ? (float)((4.0 * M_PI) / w_total) : 0.0f;
        for (int b = 0; b < 9; ++b) {
            VectorScale(out_sh_irradiance[b], norm, out_sh_irradiance[b]);
        }
    }
}

/* =========================================================================
 * Auto-Synthesized Per-Area / Per-Cluster Box-Parallax Reflection Probes
 * ========================================================================= */

typedef struct {
    bool   used;
    vec3_t mins;
    vec3_t maxs;
    double face_rgb[6][3];
    double face_w[6];
} r_probe_accum_t;

void R_Probes_BuildFromBsp(const bsp_t *bsp, r_pbr_probe_set_t *out)
{
    if (!out) {
        return;
    }
    uint32_t next_gen = out->generation + 1u;
    if (!next_gen) {
        next_gen = 1u;
    }
    memset(out, 0, sizeof(*out));
    out->generation = next_gen;

    if (!bsp || !bsp->faces || bsp->numfaces <= 0 || !bsp->vertices || !bsp->edges || !bsp->surfedges) {
        return;
    }

#ifndef FNTECH2_JOBS_TEST_ONLY
    const uint64_t t0 = Sys_Milliseconds();
#endif
    out->has_deluxemap = (bsp->deluxemap != NULL && bsp->numdeluxemapbytes > 0);

    r_probe_accum_t buckets[R_PBR_MAX_PROBES];
    memset(buckets, 0, sizeof(buckets));
    for (uint32_t i = 0; i < R_PBR_MAX_PROBES; ++i) {
        ClearBounds(buckets[i].mins, buckets[i].maxs);
    }

    const bool use_areas = (bsp->numareas > 1 && bsp->leafs && bsp->numleafs > 1);
    if (use_areas) {
        for (int li = 1; li < bsp->numleafs; ++li) {
            const mleaf_t *leaf = &bsp->leafs[li];
            if (leaf->area <= 0 || leaf->numleaffaces <= 0 || !leaf->firstleafface) {
                continue;
            }
            uint32_t bi = (uint32_t)(leaf->area - 1) % R_PBR_MAX_PROBES;
            r_probe_accum_t *b = &buckets[bi];
            b->used = true;
            AddPointToBounds(leaf->mins, b->mins, b->maxs);
            AddPointToBounds(leaf->maxs, b->mins, b->maxs);

            for (int fi = 0; fi < leaf->numleaffaces; ++fi) {
                const mface_t *f = leaf->firstleafface[fi];
                if (!f || !f->plane || !f->lightmap) {
                    continue;
                }
                /* Sample center luxel of face in linear space */
                int lmw = (f->lm_width > 0) ? f->lm_width : 1;
                int lmh = (f->lm_height > 0) ? f->lm_height : 1;
                int cx = lmw / 2;
                int cy = lmh / 2;
                const byte *lp = f->lightmap + ((size_t)cy * (size_t)lmw + (size_t)cx) * 3u;
                float r = R_PBR_SrgbToLinear(lp[0] * (1.0f / 255.0f));
                float g = R_PBR_SrgbToLinear(lp[1] * (1.0f / 255.0f));
                float bl = R_PBR_SrgbToLinear(lp[2] * (1.0f / 255.0f));

                vec3_t fn;
                if (f->drawflags & DSURF_PLANEBACK) {
                    VectorNegate(f->plane->normal, fn);
                } else {
                    VectorCopy(f->plane->normal, fn);
                }
                /* A face whose normal points in -D sits on the +D wall of the room */
                vec3_t dir = { -fn[0], -fn[1], -fn[2] };
                const float ax = fabsf(dir[0]);
                const float ay = fabsf(dir[1]);
                const float az = fabsf(dir[2]);
                int axis_face = 0;
                if (ax >= ay && ax >= az) {
                    axis_face = (dir[0] >= 0.0f) ? 0 : 1;
                } else if (ay >= ax && ay >= az) {
                    axis_face = (dir[1] >= 0.0f) ? 2 : 3;
                } else {
                    axis_face = (dir[2] >= 0.0f) ? 4 : 5;
                }
                double w = (double)(lmw * lmh);
                b->face_rgb[axis_face][0] += (double)r * w;
                b->face_rgb[axis_face][1] += (double)g * w;
                b->face_rgb[axis_face][2] += (double)bl * w;
                b->face_w[axis_face] += w;
            }
        }
    } else {
        /* Fallback single/grid spatial probe from faces when area table is absent */
        r_probe_accum_t *b = &buckets[0];
        for (int fi = 0; fi < bsp->numfaces; ++fi) {
            const mface_t *f = &bsp->faces[fi];
            if (!f->plane || !f->lightmap) {
                continue;
            }
            b->used = true;
            for (int e = 0; e < f->numsurfedges; ++e) {
                const msurfedge_t *se = &f->firstsurfedge[e];
                uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                if ((int)vidx < bsp->numvertices) {
                    AddPointToBounds(bsp->vertices[vidx].point, b->mins, b->maxs);
                }
            }
            int lmw = (f->lm_width > 0) ? f->lm_width : 1;
            int lmh = (f->lm_height > 0) ? f->lm_height : 1;
            int cx = lmw / 2;
            int cy = lmh / 2;
            const byte *lp = f->lightmap + ((size_t)cy * (size_t)lmw + (size_t)cx) * 3u;
            float r = R_PBR_SrgbToLinear(lp[0] * (1.0f / 255.0f));
            float g = R_PBR_SrgbToLinear(lp[1] * (1.0f / 255.0f));
            float bl = R_PBR_SrgbToLinear(lp[2] * (1.0f / 255.0f));
            vec3_t fn;
            if (f->drawflags & DSURF_PLANEBACK) {
                VectorNegate(f->plane->normal, fn);
            } else {
                VectorCopy(f->plane->normal, fn);
            }
            vec3_t dir = { -fn[0], -fn[1], -fn[2] };
            int axis_face = (fabsf(dir[0]) >= fabsf(dir[1]) && fabsf(dir[0]) >= fabsf(dir[2]))
                ? (dir[0] >= 0.0f ? 0 : 1)
                : (fabsf(dir[1]) >= fabsf(dir[2]) ? (dir[1] >= 0.0f ? 2 : 3) : (dir[2] >= 0.0f ? 4 : 5));
            double w = (double)(lmw * lmh);
            b->face_rgb[axis_face][0] += (double)r * w;
            b->face_rgb[axis_face][1] += (double)g * w;
            b->face_rgb[axis_face][2] += (double)bl * w;
            b->face_w[axis_face] += w;
        }
    }

    for (uint32_t i = 0; i < R_PBR_MAX_PROBES && out->count < R_PBR_MAX_PROBES; ++i) {
        const r_probe_accum_t *b = &buckets[i];
        if (!b->used || b->mins[0] > b->maxs[0]) {
            continue;
        }
        double total_w = 0.0;
        double avg_rgb[3] = { 0.0, 0.0, 0.0 };
        for (int f = 0; f < 6; ++f) {
            total_w += b->face_w[f];
            avg_rgb[0] += b->face_rgb[f][0];
            avg_rgb[1] += b->face_rgb[f][1];
            avg_rgb[2] += b->face_rgb[f][2];
        }
        if (total_w <= 0.0) {
            continue;
        }
        avg_rgb[0] /= total_w;
        avg_rgb[1] /= total_w;
        avg_rgb[2] /= total_w;

        r_pbr_probe_gpu_t *dst = &out->probes[out->count++];
        vec3_t center, extent;
        for (int a = 0; a < 3; ++a) {
            float mn = b->mins[a] - 16.0f;
            float mx = b->maxs[a] + 16.0f;
            dst->mins_weight[a] = mn;
            dst->maxs_pad[a] = mx;
            center[a] = 0.5f * (mn + mx);
            extent[a] = 0.5f * (mx - mn);
        }
        dst->mins_weight[3] = 1.0f;
        dst->maxs_pad[3] = max(32.0f, min(extent[0], min(extent[1], extent[2])) * 0.25f);
        dst->center_radius[0] = center[0];
        dst->center_radius[1] = center[1];
        dst->center_radius[2] = center[2];
        dst->center_radius[3] = max(VectorLength(extent), 64.0f);

        for (int f = 0; f < 6; ++f) {
            if (b->face_w[f] > 0.0) {
                dst->faces[f][0] = (float)(b->face_rgb[f][0] / b->face_w[f]);
                dst->faces[f][1] = (float)(b->face_rgb[f][1] / b->face_w[f]);
                dst->faces[f][2] = (float)(b->face_rgb[f][2] / b->face_w[f]);
            } else {
                dst->faces[f][0] = (float)avg_rgb[0];
                dst->faces[f][1] = (float)avg_rgb[1];
                dst->faces[f][2] = (float)avg_rgb[2];
            }
            dst->faces[f][3] = 1.0f;
        }
    }

#ifndef FNTECH2_JOBS_TEST_ONLY
    out->build_ms = (float)(Sys_Milliseconds() - t0);
#endif
}

void R_Probes_BoxParallaxDir(const vec3_t world_pos, const vec3_t refl_dir,
                             const vec3_t box_mins, const vec3_t box_maxs,
                             const vec3_t probe_center, vec3_t out_dir)
{
    /* Standard Lagarde box-projected parallax correction for local reflection probes */
    float t_min = 1e30f;
    for (int a = 0; a < 3; ++a) {
        float d = refl_dir[a];
        if (fabsf(d) < 1e-6f) {
            continue;
        }
        float t1 = (box_maxs[a] - world_pos[a]) / d;
        float t2 = (box_mins[a] - world_pos[a]) / d;
        float t_far = max(t1, t2);
        if (t_far > 0.0f && t_far < t_min) {
            t_min = t_far;
        }
    }
    if (t_min >= 1e29f) {
        VectorCopy(refl_dir, out_dir);
        VectorNormalize(out_dir);
        return;
    }
    vec3_t hit;
    VectorMA(world_pos, t_min, refl_dir, hit);
    VectorSubtract(hit, probe_center, out_dir);
    if (VectorLength(out_dir) < 1e-5f) {
        VectorCopy(refl_dir, out_dir);
    }
    VectorNormalize(out_dir);
}

void R_Probes_EvalCpu(const r_pbr_probe_set_t *set,
                      const vec3_t world_pos, const vec3_t refl_dir,
                      vec3_t out_color, float *out_weight)
{
    VectorClear(out_color);
    if (out_weight) {
        *out_weight = 0.0f;
    }
    if (!set || !set->count) {
        return;
    }

    vec3_t acc = { 0.0f, 0.0f, 0.0f };
    float w_sum = 0.0f;
    for (uint32_t i = 0; i < set->count; ++i) {
        const r_pbr_probe_gpu_t *p = &set->probes[i];
        if (p->mins_weight[3] <= 0.0f) {
            continue;
        }
        float margin = max(p->maxs_pad[3], 16.0f);
        float w = 1.0f;
        for (int a = 0; a < 3; ++a) {
            float d_lo = world_pos[a] - p->mins_weight[a];
            float d_hi = p->maxs_pad[a] - world_pos[a];
            float d_in = min(d_lo, d_hi);
            if (d_in <= -margin) {
                w = 0.0f;
                break;
            }
            float edge = Q_clipf((d_in + margin) / (2.0f * margin), 0.0f, 1.0f);
            w *= edge * edge * (3.0f - 2.0f * edge);
        }
        if (w <= 1e-4f) {
            continue;
        }

        vec3_t pdir;
        R_Probes_BoxParallaxDir(world_pos, refl_dir, p->mins_weight, p->maxs_pad,
                                p->center_radius, pdir);
        vec3_t sq = { pdir[0] * pdir[0], pdir[1] * pdir[1], pdir[2] * pdir[2] };
        int ix = (pdir[0] >= 0.0f) ? 0 : 1;
        int iy = (pdir[1] >= 0.0f) ? 2 : 3;
        int iz = (pdir[2] >= 0.0f) ? 4 : 5;
        vec3_t c = {
            sq[0] * p->faces[ix][0] + sq[1] * p->faces[iy][0] + sq[2] * p->faces[iz][0],
            sq[0] * p->faces[ix][1] + sq[1] * p->faces[iy][1] + sq[2] * p->faces[iz][1],
            sq[0] * p->faces[ix][2] + sq[1] * p->faces[iy][2] + sq[2] * p->faces[iz][2],
        };
        VectorMA(acc, w, c, acc);
        w_sum += w;
    }

    if (w_sum > 1e-5f) {
        VectorScale(acc, 1.0f / w_sum, out_color);
        if (out_weight) {
            *out_weight = Q_clipf(w_sum, 0.0f, 1.0f);
        }
    }
}

const r_pbr_probe_set_t *R_Material_GetProbes(void)
{
    return &r_pbr_probes;
}

void R_Material_BuildProbesForBsp(const bsp_t *bsp)
{
    R_Probes_BuildFromBsp(bsp, &r_pbr_probes);
}

void R_Material_SetSkyIblValid(bool valid)
{
    r_pbr_sky_ibl_valid = valid;
}

/* =========================================================================
 * Diagnostics & Telemetry
 * ========================================================================= */

void R_Material_GetStats(r_material_stats_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    for (uint32_t i = 0; i < r_material_count; ++i) {
        const r_material_t *m = &r_materials[i];
        if (!m->in_use) {
            continue;
        }
        out->total_materials++;
        if (m->flags & R_MAT_FLAG_AUTHORED_PBR) out->authored_pbr_count++;
        if (m->flags & R_MAT_FLAG_SYNTH_PBR)    out->heuristic_pbr_count++;
        if (m->flags & R_MAT_FLAG_HAS_NORMAL)   out->normal_map_count++;
        if (m->flags & R_MAT_FLAG_HAS_ORM)      out->orm_map_count++;
        if (m->flags & R_MAT_FLAG_HAS_HEIGHT)   out->height_map_count++;
        if (m->flags & R_MAT_FLAG_HAS_GLOW)     out->glow_map_count++;
        out->pbr_vram_bytes += m->pbr_vram_bytes;
    }
    out->probe_count    = r_pbr_probes.count;
    out->has_deluxemap  = r_pbr_probes.has_deluxemap;
    out->has_skybox_ibl = r_pbr_sky_ibl_valid;
}

void R_Material_PrintInfo(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    r_material_stats_t s;
    r_pbr_frame_params_t p;
    R_Material_GetStats(&s);
    R_Material_GetFrameParams(&p);
    Com_Printf("PBR(REND-10): mode=%d (%s) parallax=%d spec_aa=%d ibl=%.2f "
               "materials=%u authored=%u heuristic=%u normal=%u orm=%u height=%u glow=%u "
               "probes=%u deluxemap=%d sky_ibl=%d pbr_vram=%.2f MB\n",
               p.pbr_mode,
               p.pbr_mode == 2 ? "heuristic" : (p.pbr_mode == 1 ? "authored" : "off"),
               p.parallax_mode, p.spec_aa ? 1 : 0, p.ibl_strength,
               s.total_materials, s.authored_pbr_count, s.heuristic_pbr_count,
               s.normal_map_count, s.orm_map_count, s.height_map_count, s.glow_map_count,
               s.probe_count, s.has_deluxemap ? 1 : 0, s.has_skybox_ibl ? 1 : 0,
               (double)s.pbr_vram_bytes / (1024.0 * 1024.0));
#endif
}

size_t R_Material_FormatTelemetryJson(char *buf, size_t buf_size)
{
    if (!buf || !buf_size) {
        return 0;
    }
    r_material_stats_t s;
    r_pbr_frame_params_t p;
    R_Material_GetStats(&s);
    R_Material_GetFrameParams(&p);
    return Q_snprintf(
        buf, buf_size,
        "\"pbr\":{\"mode\":%d,\"parallax\":%d,\"spec_aa\":%d,\"ibl_strength\":%.3f,"
        "\"materials\":%u,\"authored\":%u,\"heuristic\":%u,\"normals\":%u,\"orms\":%u,"
        "\"heights\":%u,\"glows\":%u,\"probes\":%u,\"deluxemap\":%d,\"sky_ibl\":%d,"
        "\"vram_bytes\":%llu}",
        p.pbr_mode, p.parallax_mode, p.spec_aa ? 1 : 0, p.ibl_strength,
        s.total_materials, s.authored_pbr_count, s.heuristic_pbr_count,
        s.normal_map_count, s.orm_map_count, s.height_map_count, s.glow_map_count,
        s.probe_count, s.has_deluxemap ? 1 : 0, s.has_skybox_ibl ? 1 : 0,
        (unsigned long long)s.pbr_vram_bytes);
}
