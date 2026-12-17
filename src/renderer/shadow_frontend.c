/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "renderer/shadow_frontend.h"
#include "renderer/hw_caps.h"
#include "renderer/map_lights.h"
#include "common/relight.h"
#include "common/jobs.h"
#include "renderer/cvar_sync.h"

#include "common/common.h"
#include "common/error.h"
#include "common/math.h"
#include "common/zone.h"
#include "common/files.h"
#include "refresh/debug.h"
#include "system/system.h"

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void R_AddDebugLine(const vec3_t start, const vec3_t end, color_t color,
                    uint32_t time, qboolean depth_test);
void R_AddDebugBounds(const vec3_t mins, const vec3_t maxs, color_t color,
                      uint32_t time, qboolean depth_test);
void R_AddDebugSphere(const vec3_t origin, float radius, color_t color,
                      uint32_t time, qboolean depth_test);
void R_AddDebugText(const vec3_t origin, const vec3_t angles,
                    const char *text, float size, color_t color,
                    uint32_t time, qboolean depth_test);

// Right-handed (forward, left, up) bases with det([axis[0], axis[1], axis[2]]) == +1
// so Matrix_FromOriginAxis preserves Quake II CW front-face winding identically
// across all 6 cube faces on both OpenGL and Vulkan shadow passes.
static const vec3_t shadow_point_face_axis[SHADOW_FRONTEND_POINT_FACES][3] = {
    {{ 1,  0,  0}, { 0,  0, -1}, { 0,  1,  0}},
    {{-1,  0,  0}, { 0,  0,  1}, { 0,  1,  0}},
    {{ 0,  1,  0}, { 1,  0,  0}, { 0,  0, -1}},
    {{ 0, -1,  0}, {-1,  0,  0}, { 0,  0, -1}},
    {{ 0,  0,  1}, { 1,  0,  0}, { 0,  1,  0}},
    {{ 0,  0, -1}, {-1,  0,  0}, { 0,  1,  0}},
};

#define SHADOW_CASTER_MOTION_PRUNE_SEC    4.0
#define SHADOW_CASTER_MOTION_MAX_CAP      4096u

// Score multiplier for lights that were selected last frame. A challenger
// must beat an incumbent by this margin before the selection changes, which
// keeps shadows from popping in and out as the camera moves across the
// score boundary.
#define SHADOW_SELECT_HYSTERESIS 1.35f

static const char *const shadow_dirty_names[] = {
    "moved-caster",
    "animated-caster",
    "light-params",
    "filter-family",
    "world-bsp",
    "eviction",
    "new-page",
};

static void ShadowFrontend_DebugDraw(const shadow_frontend_state_t *state,
                                     const shadow_frontend_policy_t *policy);

void ShadowFrontend_InitViewCull(const shadow_view_desc_t *view,
                                 shadow_view_cull_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!view) {
        return;
    }

    out->is_sun = (view->view_type == SHADOW_VIEW_SUN_CASCADE);
    VectorCopy(view->origin, out->origin);
    for (int i = 0; i < 3; i++) {
        VectorCopy(view->axis[i], out->axis[i]);
    }
    out->near_z = view->near_z;
    out->far_z = view->far_z;
    out->half_ortho = max(view->ortho_size * 0.5f, 64.0f);

    if (!out->is_sun) {
        float half_x = DEG2RAD(Q_clipf(view->fov_x, 1.0f, 178.0f)) * 0.5f;
        float half_y = DEG2RAD(Q_clipf(view->fov_y, 1.0f, 178.0f)) * 0.5f;
        float sx = sinf(half_x);
        float cx = cosf(half_x);
        float sy = sinf(half_y);
        float cy = cosf(half_y);

        // Inward-pointing unit normals for the 4 side frustum planes passing
        // through view->origin (axis[0] = forward, axis[1] = left, axis[2] = up).
        for (int i = 0; i < 3; i++) {
            out->frustum_normals[0][i] = sx * view->axis[0][i] - cx * view->axis[1][i];
            out->frustum_normals[1][i] = sx * view->axis[0][i] + cx * view->axis[1][i];
            out->frustum_normals[2][i] = sy * view->axis[0][i] - cy * view->axis[2][i];
            out->frustum_normals[3][i] = sy * view->axis[0][i] + cy * view->axis[2][i];
        }
    }
}

static inline float ShadowFrontend_BoxExtentOnAxis(const vec3_t extents,
                                                   const vec3_t axis)
{
    return fabsf(axis[0]) * extents[0] +
           fabsf(axis[1]) * extents[1] +
           fabsf(axis[2]) * extents[2];
}

shadow_cull_result_t ShadowFrontend_ViewCullClassifyBounds(
    const shadow_view_cull_t *cull, const vec3_t mins, const vec3_t maxs)
{
    if (!cull) {
        return SHADOW_CULL_INSIDE;
    }

    vec3_t center, extents, delta;
    center[0] = (mins[0] + maxs[0]) * 0.5f;
    center[1] = (mins[1] + maxs[1]) * 0.5f;
    center[2] = (mins[2] + maxs[2]) * 0.5f;
    extents[0] = (maxs[0] - mins[0]) * 0.5f;
    extents[1] = (maxs[1] - mins[1]) * 0.5f;
    extents[2] = (maxs[2] - mins[2]) * 0.5f;
    VectorSubtract(center, cull->origin, delta);

    if (cull->is_sun) {
        float side = fabsf(DotProduct(delta, cull->axis[1]));
        float r_side = ShadowFrontend_BoxExtentOnAxis(extents, cull->axis[1]);
        if (side > cull->half_ortho + r_side) {
            return SHADOW_CULL_OUTSIDE;
        }
        float up = fabsf(DotProduct(delta, cull->axis[2]));
        float r_up = ShadowFrontend_BoxExtentOnAxis(extents, cull->axis[2]);
        if (up > cull->half_ortho + r_up) {
            return SHADOW_CULL_OUTSIDE;
        }
        float forward = -DotProduct(delta, cull->axis[0]);
        float r_fwd = ShadowFrontend_BoxExtentOnAxis(extents, cull->axis[0]);
        if (forward + r_fwd < cull->near_z || forward - r_fwd > cull->far_z) {
            return SHADOW_CULL_OUTSIDE;
        }
        if (side + r_side <= cull->half_ortho &&
            up + r_up <= cull->half_ortho &&
            forward - r_fwd >= cull->near_z &&
            forward + r_fwd <= cull->far_z) {
            return SHADOW_CULL_INSIDE;
        }
        return SHADOW_CULL_INTERSECT;
    }

    float forward = DotProduct(delta, cull->axis[0]);
    float r_fwd = ShadowFrontend_BoxExtentOnAxis(extents, cull->axis[0]);
    if (forward + r_fwd < cull->near_z || forward - r_fwd > cull->far_z) {
        return SHADOW_CULL_OUTSIDE;
    }
    bool all_inside = (forward - r_fwd >= cull->near_z) &&
                      (forward + r_fwd <= cull->far_z);

    for (int i = 0; i < 4; i++) {
        const vec_t *n = cull->frustum_normals[i];
        float d = DotProduct(delta, n);
        float r = ShadowFrontend_BoxExtentOnAxis(extents, n);
        if (d + r < 0.0f) {
            return SHADOW_CULL_OUTSIDE;
        }
        if (d - r < 0.0f) {
            all_inside = false;
        }
    }

    // Also test against the light's Euclidean far sphere using closest and
    // farthest points on the AABB.
    float min_dist2 = 0.0f;
    float max_dist2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (cull->origin[i] < mins[i]) {
            float d = mins[i] - cull->origin[i];
            min_dist2 += d * d;
        } else if (cull->origin[i] > maxs[i]) {
            float d = cull->origin[i] - maxs[i];
            min_dist2 += d * d;
        }
        if (all_inside) {
            float d_lo = fabsf(cull->origin[i] - mins[i]);
            float d_hi = fabsf(cull->origin[i] - maxs[i]);
            float d_max = max(d_lo, d_hi);
            max_dist2 += d_max * d_max;
        }
    }
    float far2 = cull->far_z * cull->far_z;
    if (min_dist2 > far2) {
        return SHADOW_CULL_OUTSIDE;
    }
    return (all_inside && max_dist2 <= far2)
        ? SHADOW_CULL_INSIDE
        : SHADOW_CULL_INTERSECT;
}

bool ShadowFrontend_ViewCullTouchesBounds(const shadow_view_cull_t *cull,
                                          const vec3_t mins,
                                          const vec3_t maxs)
{
    return ShadowFrontend_ViewCullClassifyBounds(cull, mins, maxs) !=
           SHADOW_CULL_OUTSIDE;
}

static void ShadowFrontend_AddPointToBounds(const vec3_t point,
                                            vec3_t mins,
                                            vec3_t maxs)
{
    for (int i = 0; i < 3; i++) {
        if (point[i] < mins[i]) {
            mins[i] = point[i];
        }
        if (point[i] > maxs[i]) {
            maxs[i] = point[i];
        }
    }
}

typedef bool (*shadow_bsp_leaf_visitor_t)(const mleaf_t *leaf, void *userdata);

// Iterative stack-based BSP leaf traversal bounded by tree depth rather than
// leaf count, eliminating both recursion and the 128/256-leaf overflow cliff
// on large-radius lights.
static bool ShadowFrontend_VisitBoxLeafs(const bsp_t *bsp,
                                         const vec3_t mins,
                                         const vec3_t maxs,
                                         shadow_bsp_leaf_visitor_t visitor,
                                         void *userdata,
                                         bool *overflow)
{
    if (overflow) {
        *overflow = false;
    }
    if (!bsp || !bsp->nodes || !visitor) {
        return false;
    }

    const mnode_t *stack[256];
    int sp = 0;
    const mnode_t *node = bsp->nodes;

    for (;;) {
        while (node && node->plane) {
            box_plane_t side = BoxOnPlaneSideFast(mins, maxs, node->plane);
            if (side == BOX_INFRONT) {
                node = node->children[0];
            } else if (side == BOX_BEHIND) {
                node = node->children[1];
            } else {
                if (sp < (int)q_countof(stack)) {
                    stack[sp++] = node->children[1];
                } else {
                    if (overflow) {
                        *overflow = true;
                    }
                    return false;
                }
                node = node->children[0];
            }
        }

        if (node) {
            if (!visitor((const mleaf_t *)node, userdata)) {
                return true;
            }
        }

        if (sp <= 0) {
            return true;
        }
        node = stack[--sp];
    }
}

static size_t ShadowFrontend_MaskBytes(const bsp_t *bsp)
{
    if (bsp && bsp->visrowsize > 0 &&
        (size_t)bsp->visrowsize <= sizeof(((visrow_t *)0)->b)) {
        // Round up to whole unsigned longs; overlap tests read word-wise.
        size_t longs = VIS_FAST_LONGS(bsp->visrowsize);
        return longs * sizeof(unsigned long);
    }
    return 64u;
}

static void ShadowFrontend_MaskClearBytes(uint8_t *mask, size_t bytes)
{
    if (mask && bytes > 0) {
        memset(mask, 0, bytes);
    }
}

static void ShadowFrontend_MaskSetByte(uint8_t *mask, size_t bytes, int cluster)
{
    if (!mask || cluster < 0) {
        return;
    }
    size_t byte_index = (size_t)(cluster >> 3);
    if (byte_index < bytes) {
        mask[byte_index] |= (uint8_t)(1u << (cluster & 7));
    }
}

static bool ShadowFrontend_MaskOverlapBytes(const uint8_t *a,
                                            const uint8_t *b,
                                            size_t bytes)
{
    if (!a || !b || bytes == 0) {
        return false;
    }
    size_t longs = bytes / sizeof(unsigned long);
    const unsigned long *la = (const unsigned long *)a;
    const unsigned long *lb = (const unsigned long *)b;
    for (size_t i = 0; i < longs; i++) {
        if (la[i] & lb[i]) {
            return true;
        }
    }
    for (size_t i = longs * sizeof(unsigned long); i < bytes; i++) {
        if (a[i] & b[i]) {
            return true;
        }
    }
    return false;
}

static uint64_t ShadowFrontend_Mix64(uint64_t z)
{
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static uint64_t ShadowFrontend_Hash64U32(uint64_t hash, uint32_t value)
{
    return (hash ^ (uint64_t)value) * 1099511628211ULL;
}

static uint64_t ShadowFrontend_Hash64FloatBits(uint64_t hash, float value)
{
    if (value == 0.0f) {
        value = 0.0f; // canonicalize -0.0f to +0.0f
    }
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return ShadowFrontend_Hash64U32(hash, bits);
}

static uint8_t *ShadowFrontend_LightVisRow(shadow_frontend_state_t *state,
                                           int light_index)
{
    if (!state || !state->light_vis_slab || state->visrow_bytes == 0 ||
        light_index < 0 || light_index >= SHADOW_FRONTEND_MAX_LIGHTS) {
        return NULL;
    }
    return state->light_vis_slab + (size_t)light_index * state->visrow_bytes;
}

static const uint8_t *ShadowFrontend_LightVisRowConst(
    const shadow_frontend_state_t *state, int light_index)
{
    if (!state || !state->light_vis_slab || state->visrow_bytes == 0 ||
        light_index < 0 || light_index >= SHADOW_FRONTEND_MAX_LIGHTS) {
        return NULL;
    }
    return state->light_vis_slab + (size_t)light_index * state->visrow_bytes;
}

static uint8_t *ShadowFrontend_LightWorldPvsRow(shadow_frontend_state_t *state,
                                                int light_index)
{
    if (!state || !state->light_world_pvs_slab || state->visrow_bytes == 0 ||
        light_index < 0 || light_index >= SHADOW_FRONTEND_MAX_LIGHTS) {
        return NULL;
    }
    return state->light_world_pvs_slab + (size_t)light_index * state->visrow_bytes;
}

static uint8_t *ShadowFrontend_CasterVisRow(shadow_frontend_state_t *state,
                                            int caster_index)
{
    if (!state || !state->caster_vis_slab || state->visrow_bytes == 0 ||
        caster_index < 0 || caster_index >= state->caster_vis_capacity) {
        return NULL;
    }
    return state->caster_vis_slab + (size_t)caster_index * state->visrow_bytes;
}

static const uint8_t *ShadowFrontend_CasterVisRowConst(
    const shadow_frontend_state_t *state, int caster_index)
{
    if (!state || !state->caster_vis_slab || state->visrow_bytes == 0 ||
        caster_index < 0 || caster_index >= state->caster_vis_capacity) {
        return NULL;
    }
    return state->caster_vis_slab + (size_t)caster_index * state->visrow_bytes;
}

static bool ShadowFrontend_EnsureVisSlabs(shadow_frontend_state_t *state,
                                          const bsp_t *bsp)
{
    if (!state) {
        return false;
    }
    size_t needed = ShadowFrontend_MaskBytes(bsp);
    if (state->visrow_bytes == needed && state->light_vis_slab &&
        state->light_world_pvs_slab && state->cached_pvs2_mask) {
        return true;
    }

    free(state->light_vis_slab);
    free(state->light_world_pvs_slab);
    free(state->caster_vis_slab);
    free(state->cached_pvs2_mask);
    state->light_vis_slab = NULL;
    state->light_world_pvs_slab = NULL;
    state->caster_vis_slab = NULL;
    state->caster_vis_capacity = 0;
    state->cached_pvs2_mask = NULL;
    state->visrow_bytes = 0;
    state->cached_pvs2_valid = false;
    state->cached_pvs2_bsp = NULL;
    state->cached_pvs2_cluster1 = -2;
    state->cached_pvs2_cluster2 = -2;

    uint8_t *light_slab = calloc(SHADOW_FRONTEND_MAX_LIGHTS, needed);
    uint8_t *pvs_slab = calloc(SHADOW_FRONTEND_MAX_LIGHTS, needed);
    uint8_t *pvs2_mask = calloc(1, needed);
    if (!light_slab || !pvs_slab || !pvs2_mask) {
        free(light_slab);
        free(pvs_slab);
        free(pvs2_mask);
        return false;
    }

    state->light_vis_slab = light_slab;
    state->light_world_pvs_slab = pvs_slab;
    state->cached_pvs2_mask = pvs2_mask;
    state->visrow_bytes = needed;
    return true;
}

static bool ShadowFrontend_EnsureCasterCapacity(shadow_frontend_state_t *state,
                                                int needed)
{
    if (!state || needed <= 0) {
        return true;
    }
    if (needed > SHADOW_FRONTEND_MAX_CASTERS) {
        needed = SHADOW_FRONTEND_MAX_CASTERS;
    }
    if (needed <= state->caster_capacity && state->casters &&
        (state->visrow_bytes == 0 ||
         (needed <= state->caster_vis_capacity && state->caster_vis_slab))) {
        return true;
    }

    int new_cap = max(state->caster_capacity, 64);
    while (new_cap < needed) {
        new_cap = min(new_cap * 2, SHADOW_FRONTEND_MAX_CASTERS);
    }

    if (new_cap > state->caster_capacity || !state->casters) {
        shadow_caster_t *grown = realloc(state->casters,
                                         (size_t)new_cap * sizeof(*grown));
        if (!grown) {
            return false;
        }
        state->casters = grown;
        state->caster_capacity = new_cap;
    }

    if (state->visrow_bytes > 0 &&
        (new_cap > state->caster_vis_capacity || !state->caster_vis_slab)) {
        uint8_t *grown_vis = realloc(state->caster_vis_slab,
                                     (size_t)new_cap * state->visrow_bytes);
        if (!grown_vis) {
            return false;
        }
        state->caster_vis_slab = grown_vis;
        state->caster_vis_capacity = new_cap;
    }
    return true;
}

static bool ShadowFrontend_EnsureViewCasterCapacity(shadow_frontend_state_t *state,
                                                    int needed)
{
    if (!state || needed <= 0) {
        return true;
    }
    if (needed > SHADOW_FRONTEND_MAX_VIEW_CASTERS) {
        return false;
    }
    if (needed <= state->view_caster_index_capacity &&
        state->view_caster_indices) {
        return true;
    }
    int new_cap = max(state->view_caster_index_capacity, 1024);
    while (new_cap < needed) {
        if (new_cap >= SHADOW_FRONTEND_MAX_VIEW_CASTERS / 2) {
            new_cap = SHADOW_FRONTEND_MAX_VIEW_CASTERS;
            break;
        }
        new_cap *= 2;
    }
    int *grown = realloc(state->view_caster_indices,
                         (size_t)new_cap * sizeof(*grown));
    if (!grown) {
        return false;
    }
    state->view_caster_indices = grown;
    state->view_caster_index_capacity = new_cap;
    return true;
}

static uint32_t ShadowFrontend_HashU32(uint32_t hash, uint32_t value)
{
    return (hash ^ value) * 16777619u;
}

static uint32_t ShadowFrontend_HashI32(uint32_t hash, int32_t value)
{
    return ShadowFrontend_HashU32(hash, (uint32_t)value);
}

static int32_t ShadowFrontend_Quantize(float value, float scale)
{
    double quantized = (double)value * (double)scale;

    if (!isfinite(quantized)) {
        return 0;
    }
    if (quantized <= (double)INT32_MIN) {
        return INT32_MIN;
    }
    if (quantized >= (double)INT32_MAX) {
        return INT32_MAX;
    }
    return (int32_t)llround(quantized);
}

static uint32_t ShadowFrontend_HashFloatQ(uint32_t hash, float value, float scale)
{
    return ShadowFrontend_HashI32(hash, ShadowFrontend_Quantize(value, scale));
}

static uint32_t ShadowFrontend_HashFloatBits(uint32_t hash, float value)
{
    if (value == 0.0f) {
        value = 0.0f; // canonicalize -0.0f to +0.0f
    }
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return ShadowFrontend_HashU32(hash, bits);
}

typedef struct {
    cvar_t *primary;
    cvar_t *alias;
} shadow_cvar_alias_pair_t;

static shadow_cvar_alias_pair_t *shadow_cvar_aliases;
static int shadow_cvar_alias_count;
static int shadow_cvar_alias_capacity;

static void ShadowFrontend_UnregisterCvarAliases(void)
{
    for (int i = 0; i < shadow_cvar_alias_count; i++) {
        R_CvarSync_Unregister(shadow_cvar_aliases[i].primary,
                              shadow_cvar_aliases[i].alias);
    }
    free(shadow_cvar_aliases);
    shadow_cvar_aliases = NULL;
    shadow_cvar_alias_count = 0;
    shadow_cvar_alias_capacity = 0;
}

static void ShadowFrontend_RegisterCvarAliasPair(cvar_t *primary,
                                                 cvar_t *alias)
{
    if (!primary || !alias || primary == alias) {
        return;
    }

    if (shadow_cvar_alias_count >= shadow_cvar_alias_capacity) {
        int new_cap = shadow_cvar_alias_capacity ? shadow_cvar_alias_capacity * 2 : 32;
        shadow_cvar_alias_pair_t *grown =
            realloc(shadow_cvar_aliases, (size_t)new_cap * sizeof(*grown));
        if (!grown) {
            return;
        }
        shadow_cvar_aliases = grown;
        shadow_cvar_alias_capacity = new_cap;
    }

    R_CvarSync_Register(primary, alias, NULL);
    shadow_cvar_aliases[shadow_cvar_alias_count++] =
        (shadow_cvar_alias_pair_t){ primary, alias };
}

static cvar_t *ShadowFrontend_CvarAlias(cvar_t *primary, cvar_t *alias)
{
    return primary ? primary : alias;
}

static int ShadowFrontend_CvarInteger(cvar_t *primary, cvar_t *alias)
{
    cvar_t *var = ShadowFrontend_CvarAlias(primary, alias);
    return var ? var->integer : 0;
}

static float ShadowFrontend_CvarValue(cvar_t *primary, cvar_t *alias)
{
    cvar_t *var = ShadowFrontend_CvarAlias(primary, alias);
    return var ? var->value : 0.0f;
}

static float ShadowFrontend_CvarFiniteValue(cvar_t *primary, cvar_t *alias,
                                            float fallback)
{
    float value = ShadowFrontend_CvarValue(primary, alias);
    return isfinite(value) ? value : fallback;
}

q_unused static const char *ShadowFrontend_CvarString(cvar_t *primary, cvar_t *alias)
{
    cvar_t *var = ShadowFrontend_CvarAlias(primary, alias);
    return var ? var->string : "";
}

static void ShadowFrontend_ParseVec3(const char *text, const vec3_t fallback, vec3_t out)
{
    if (!text || sscanf(text, "%f %f %f", &out[0], &out[1], &out[2]) != 3 ||
        !isfinite(out[0]) || !isfinite(out[1]) || !isfinite(out[2])) {
        VectorCopy(fallback, out);
    }
}

static cvar_t *ShadowFrontend_RegisterAlias(const char *prefix,
                                            const char *suffix,
                                            cvar_t *primary)
{
    if (!prefix || !*prefix || !primary) {
        return NULL;
    }

    char name[64];
    Q_snprintf(name, sizeof(name), "%s_%s", prefix, suffix);
    cvar_t *alias = Cvar_Get(name, primary->string,
                             (primary->flags & ~CVAR_ARCHIVE) | CVAR_NOARCHIVE);
    ShadowFrontend_RegisterCvarAliasPair(primary, alias);
    return alias;
}

void ShadowFrontend_Init(shadow_frontend_state_t *state)
{
    if (!state) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->cached_pvs2_cluster1 = -2;
    state->cached_pvs2_cluster2 = -2;
    state->next_page_generation = 1;
    state->current_time_sec = 0.0;
    state->last_active_time_sec = 0.0;
    state->dt_sec = 1.0 / 60.0;
}

void ShadowFrontend_Reset(shadow_frontend_state_t *state)
{
    if (!state) {
        return;
    }
    state->world_bsp = NULL;
    state->world_revision = 0;
    state->light_count = 0;
    state->selected_light_count = 0;
    state->caster_count = 0;
    state->view_count = 0;
    state->view_caster_index_count = 0;
    state->frozen_selected_light_count = 0;
    state->frozen_selection_valid = false;
    state->prev_selected_id_count = 0;
    state->fairness_count = 0;
    memset(state->fairness, 0, sizeof(state->fairness));
    memset(state->resident, 0, sizeof(state->resident));
    state->cached_pvs2_bsp = NULL;
    state->cached_pvs2_cluster1 = -2;
    state->cached_pvs2_cluster2 = -2;
    state->cached_pvs2_valid = false;
    state->model_cache_bsp = NULL;
    state->model_cache_world_rev = 0;
    if (state->model_cache && state->model_cache_capacity > 0) {
        memset(state->model_cache, 0,
               (size_t)state->model_cache_capacity * sizeof(*state->model_cache));
    }
    if (state->caster_motion && state->caster_motion_capacity > 0) {
        memset(state->caster_motion, 0,
               (size_t)state->caster_motion_capacity * sizeof(*state->caster_motion));
    }
    state->caster_motion_count = 0;
    memset(&state->stats, 0, sizeof(state->stats));
}

void ShadowFrontend_Shutdown(shadow_frontend_state_t *state)
{
    if (!state) {
        return;
    }
    ShadowFrontend_UnregisterCvarAliases();
    free(state->casters);
    free(state->view_caster_indices);
    free(state->mt_work);
    free(state->mt_light_casters);
    free(state->mt_view_caster_buf);
    free(state->light_vis_slab);
    free(state->light_world_pvs_slab);
    free(state->caster_vis_slab);
    free(state->cached_pvs2_mask);
    free(state->model_cache);
    free(state->caster_motion);
    ShadowFrontend_Init(state);
}

void ShadowFrontend_RegisterCvars(shadow_frontend_cvars_t *vars,
                                  const char *backend_prefix)
{
    if (!vars) {
        return;
    }

    ShadowFrontend_UnregisterCvarAliases();
    memset(vars, 0, sizeof(*vars));

    vars->enabled = Cvar_Get("r_shadowmaps", "1", CVAR_ARCHIVE);
    vars->size = Cvar_Get("r_shadowmap_size", "512", CVAR_ARCHIVE);
    vars->lights = Cvar_Get("r_shadowmap_lights", "6", CVAR_ARCHIVE);
    vars->dynamic = Cvar_Get("r_shadowmap_dynamic", "1", CVAR_ARCHIVE);
    vars->classic_dlights = Cvar_Get("r_shadowmaps_classic_dlights", "0", CVAR_ARCHIVE);
    vars->cache_mode = Cvar_Get("r_shadowmap_cache_mode", "1", CVAR_ARCHIVE);
    vars->filter = Cvar_Get("r_shadow_filter", "1", CVAR_ARCHIVE);
    vars->pcss_max_lights = Cvar_Get("r_shadow_pcss_max_lights", "1", CVAR_ARCHIVE);
    vars->bias_slope = Cvar_Get("r_shadow_bias_slope", "1.0", CVAR_ARCHIVE);
    vars->normal_offset = Cvar_Get("r_shadow_normal_offset", "0.5", CVAR_ARCHIVE);
    vars->bias_scale = Cvar_Get("r_shadow_bias_scale", "1.0", CVAR_ARCHIVE);
    vars->softness = Cvar_Get("r_shadow_softness", "1.0", CVAR_ARCHIVE);
    vars->debug_light = Cvar_Get("r_shadow_debug_light", "-1", 0);
    vars->debug_draw = Cvar_Get("r_shadow_draw_debug", "0", 0);
    vars->freeze_selection = Cvar_Get("r_shadow_freeze_selection", "0", 0);
    vars->freeze_dirtying = Cvar_Get("r_shadow_freeze_dirtying", "0", 0);
    vars->alpha_mode = Cvar_Get("r_shadow_alpha_mode", "0", CVAR_ARCHIVE);
    vars->model_exclusion_list = Cvar_Get("r_shadow_model_exclusion_list", "", CVAR_ARCHIVE);
    // Off by default: the receivers currently modulate the WHOLE baked
    // lightmap by the sun visibility factor, so any surface occluded from
    // the sun direction (i.e. every interior under a roof) loses all of its
    // baked light, not just a sun term. Until sun light is separated from
    // the lightmap, sun shadows are opt-in.
    vars->sun_enabled = Cvar_Get("r_shadow_sun", "0", CVAR_ARCHIVE);
    ShadowFrontend_RegisterCvarAliasPair(
        vars->sun_enabled, Cvar_Get("r_csmShadows", vars->sun_enabled->string, CVAR_NOARCHIVE));
    vars->sun_cascades = Cvar_Get("r_shadow_sun_cascades", "3", CVAR_ARCHIVE);
    vars->sun_resolution = Cvar_Get("r_shadow_sun_resolution", "1024", CVAR_ARCHIVE);
    vars->sun_direction = Cvar_Get("r_shadow_sun_direction", "0.3 0.5 -1", CVAR_ARCHIVE);
    vars->sun_distance = Cvar_Get("r_shadow_sun_distance", "4096", CVAR_ARCHIVE);
    vars->sun_size = Cvar_Get("r_shadow_sun_size", "4096", CVAR_ARCHIVE);
    vars->sun_angle = Cvar_Get("r_shadow_sun_angle", "1.0", CVAR_ARCHIVE);
    vars->csm_stable_cascades = Cvar_Get("r_shadow_csm_stable_cascades", "2", CVAR_ARCHIVE);
    vars->csm_far_map = Cvar_Get("r_shadow_csm_far_map", "1", CVAR_ARCHIVE);
    vars->residency_sec = Cvar_Get("r_shadow_residency_sec", "2.0", CVAR_ARCHIVE);
    vars->idle_release_sec = Cvar_Get("r_shadow_idle_release_sec", "30.0", CVAR_ARCHIVE);
    vars->fairness_aging = Cvar_Get("r_shadow_fairness_aging", "1", CVAR_ARCHIVE);
    vars->offscreen_cull = Cvar_Get("r_shadow_offscreen_cull", "1", CVAR_ARCHIVE);
    vars->atlas_budget_mpix = Cvar_Get("r_shadow_atlas_budget_mpix", "0", CVAR_ARCHIVE);
    vars->cull_faces = Cvar_Get("r_shadow_cull_faces", "1", CVAR_ARCHIVE);
    vars->lod = Cvar_Get("r_shadow_lod", "1", CVAR_ARCHIVE);
    vars->update_budget = Cvar_Get("r_shadow_update_budget", "12", CVAR_ARCHIVE);
    vars->cull = Cvar_Get("r_shadow_cull", "1", CVAR_ARCHIVE);
    vars->adaptive_res = Cvar_Get("r_shadow_adaptive_res", "0", CVAR_ARCHIVE);
    vars->auto_budget = Cvar_Get("r_shadow_auto_budget", "0", CVAR_ARCHIVE);
    vars->perface_cache = Cvar_Get("r_shadow_perface_cache", "0", CVAR_ARCHIVE);
    vars->dual_cube = Cvar_Get("r_shadow_dual_cube", "0", CVAR_ARCHIVE);
    vars->cached_sun_dir_modified = -1;
    vars->cached_exclusion_modified = -1;
    vars->cached_exclusion_generation = 1;

    vars->alias_enabled = ShadowFrontend_RegisterAlias(backend_prefix, "shadowmaps", vars->enabled);
    vars->alias_size = ShadowFrontend_RegisterAlias(backend_prefix, "shadowmap_size", vars->size);
    // Preserve backward compatibility with older configs that wrote r_shadow_res.
    ShadowFrontend_RegisterCvarAliasPair(
        vars->size, Cvar_Get("r_shadow_res", vars->size->string, CVAR_NOARCHIVE));
    vars->alias_lights = ShadowFrontend_RegisterAlias(backend_prefix, "shadowmap_lights", vars->lights);
    vars->alias_dynamic = ShadowFrontend_RegisterAlias(backend_prefix, "shadowmap_dynamic", vars->dynamic);
    vars->alias_cache_mode = ShadowFrontend_RegisterAlias(backend_prefix, "shadowmap_cache_mode", vars->cache_mode);
    vars->alias_filter = ShadowFrontend_RegisterAlias(backend_prefix, "shadowmap_filter", vars->filter);
    vars->alias_pcss_max_lights = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_pcss_max_lights", vars->pcss_max_lights);
    vars->alias_bias_slope = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_bias_slope", vars->bias_slope);
    vars->alias_normal_offset = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_normal_offset", vars->normal_offset);
    vars->alias_bias_scale = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_bias_scale", vars->bias_scale);
    vars->alias_softness = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_softness", vars->softness);
    vars->alias_debug_light = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_debug_light", vars->debug_light);
    vars->alias_debug_draw = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_draw_debug", vars->debug_draw);
    vars->alias_freeze_selection = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_freeze_selection", vars->freeze_selection);
    vars->alias_freeze_dirtying = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_freeze_dirtying", vars->freeze_dirtying);
    vars->alias_alpha_mode = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_alpha_mode", vars->alpha_mode);
    vars->alias_model_exclusion_list = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_model_exclusion_list", vars->model_exclusion_list);
    vars->alias_sun_enabled = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_sun", vars->sun_enabled);
    vars->alias_sun_cascades = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_sun_cascades", vars->sun_cascades);
    vars->alias_sun_resolution = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_sun_resolution", vars->sun_resolution);
    vars->alias_sun_direction = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_sun_direction", vars->sun_direction);
    vars->alias_sun_distance = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_sun_distance", vars->sun_distance);
    vars->alias_sun_size = ShadowFrontend_RegisterAlias(backend_prefix, "shadow_sun_size", vars->sun_size);
}

void ShadowFrontend_DefaultPolicy(shadow_frontend_policy_t *policy)
{
    if (!policy) {
        return;
    }

    memset(policy, 0, sizeof(*policy));
    policy->enabled = true;
    policy->dynamic_lights = true;
    policy->cull_cube_faces = true;
    policy->distance_lod = true;
    policy->csm_far_map = true;
    policy->fairness_aging = true;
    policy->offscreen_cull = true;
    policy->max_lights = 6;
    policy->default_resolution = 512;
    policy->min_resolution = 64;
    policy->max_resolution = 4096;
    policy->pcss_max_lights = 1;
    policy->sun_cascades = 3;
    policy->sun_resolution = 1024;
    policy->csm_stable_cascades = 2;
    policy->update_budget = 12;
    policy->debug_light = -1;
    policy->cull_mode = 1;
    policy->slope_bias = 1.0f;
    policy->normal_offset = 0.5f;
    policy->bias_scale = 1.0f;
    policy->softness = 1.0f;
    policy->sun_distance = 4096.0f;
    policy->sun_size = 4096.0f;
    policy->sun_angle_deg = 1.0f;
    policy->residency_sec = (float)SHADOW_RESIDENCY_DEFAULT_SEC;
    policy->idle_release_sec = (float)SHADOW_IDLE_RELEASE_DEFAULT_SEC;
    policy->atlas_budget_texels = 0; /* 0 = auto from hardware caps */
    VectorSet(policy->sun_direction, 0.3f, 0.5f, -1.0f);
    VectorNormalize(policy->sun_direction);
    policy->filter_family = SHADOW_FILTER_PCF;
    policy->cache_mode = SHADOW_CACHE_STATIC_REUSE;
    policy->exclusion_generation = 1;
    policy->model_exclusion_list[0] = '\0';
}

void ShadowFrontend_PolicyFromCvars(shadow_frontend_cvars_t *vars,
                                    shadow_frontend_policy_t *policy)
{
    ShadowFrontend_DefaultPolicy(policy);
    if (!vars || !policy) {
        return;
    }

    policy->enabled = ShadowFrontend_CvarInteger(vars->enabled, vars->alias_enabled) != 0;
    policy->dynamic_lights = ShadowFrontend_CvarInteger(vars->dynamic, vars->alias_dynamic) != 0;
    policy->classic_dlights = vars->classic_dlights && vars->classic_dlights->integer != 0;
    policy->freeze_selection =
        ShadowFrontend_CvarInteger(vars->freeze_selection, vars->alias_freeze_selection) != 0;
    policy->freeze_dirtying =
        ShadowFrontend_CvarInteger(vars->freeze_dirtying, vars->alias_freeze_dirtying) != 0;
    policy->sun_enabled =
        ShadowFrontend_CvarInteger(vars->sun_enabled, vars->alias_sun_enabled) != 0;
    policy->cull_cube_faces = !vars->cull_faces || vars->cull_faces->integer != 0;
    policy->distance_lod = !vars->lod || vars->lod->integer != 0;
    policy->csm_far_map = !vars->csm_far_map || vars->csm_far_map->integer != 0;
    policy->fairness_aging = !vars->fairness_aging || vars->fairness_aging->integer != 0;
    policy->offscreen_cull = !vars->offscreen_cull || vars->offscreen_cull->integer != 0;
    policy->adaptive_res = vars->adaptive_res && vars->adaptive_res->integer != 0;
    policy->auto_budget = vars->auto_budget && vars->auto_budget->integer != 0;
    policy->perface_cache = vars->perface_cache && vars->perface_cache->integer != 0;
    policy->dual_cube = vars->dual_cube && vars->dual_cube->integer != 0;
    policy->max_lights =
        Q_clip(ShadowFrontend_CvarInteger(vars->lights, vars->alias_lights),
               0, SHADOW_FRONTEND_MAX_LIGHTS);
    policy->default_resolution =
        Q_clip(ShadowFrontend_CvarInteger(vars->size, vars->alias_size),
               64, 4096);
    policy->pcss_max_lights =
        Q_clip(ShadowFrontend_CvarInteger(vars->pcss_max_lights, vars->alias_pcss_max_lights),
               0, SHADOW_FRONTEND_MAX_LIGHTS);
    policy->sun_cascades =
        Q_clip(ShadowFrontend_CvarInteger(vars->sun_cascades, vars->alias_sun_cascades),
               1, SHADOW_FRONTEND_MAX_SUN_CASCADES);
    policy->sun_resolution =
        Q_clip(ShadowFrontend_CvarInteger(vars->sun_resolution, vars->alias_sun_resolution),
               64, 4096);
    policy->csm_stable_cascades = vars->csm_stable_cascades
        ? Q_clip(vars->csm_stable_cascades->integer, 0, SHADOW_FRONTEND_MAX_SUN_CASCADES)
        : 2;
    policy->sun_angle_deg = vars->sun_angle && isfinite(vars->sun_angle->value)
        ? Q_clipf(vars->sun_angle->value, 0.1f, 10.0f)
        : 1.0f;
    policy->residency_sec = vars->residency_sec && isfinite(vars->residency_sec->value)
        ? Q_clipf(vars->residency_sec->value, 0.25f, 30.0f)
        : (float)SHADOW_RESIDENCY_DEFAULT_SEC;
    policy->idle_release_sec = vars->idle_release_sec && isfinite(vars->idle_release_sec->value)
        ? Q_clipf(vars->idle_release_sec->value, 0.0f, 300.0f)
        : (float)SHADOW_IDLE_RELEASE_DEFAULT_SEC;
    if (vars->atlas_budget_mpix && isfinite(vars->atlas_budget_mpix->value) &&
        vars->atlas_budget_mpix->value > 0.0f) {
        double mpix = (double)Q_clipf(vars->atlas_budget_mpix->value, 1.0f, 128.0f);
        policy->atlas_budget_texels = (uint64_t)(mpix * 1024.0 * 1024.0);
    } else {
        const r_hw_caps_t *caps = R_GetActiveHwCaps();
        if (caps && caps->info.valid) {
            if (!caps->is_64bit_process ||
                (caps->vram_budget_mib > 0 && caps->vram_budget_mib <= 2048u) ||
                caps->effective_tier <= R_TIER_BASELINE) {
                policy->atlas_budget_texels = 12ULL * 1024ULL * 1024ULL;
            } else if (caps->effective_tier >= R_TIER_GPU_DRIVEN &&
                       (caps->vram_budget_mib == 0 || caps->vram_budget_mib >= 6144u)) {
                policy->atlas_budget_texels = 48ULL * 1024ULL * 1024ULL;
            } else {
                policy->atlas_budget_texels = 24ULL * 1024ULL * 1024ULL;
            }
        } else {
            policy->atlas_budget_texels = 24ULL * 1024ULL * 1024ULL;
        }
    }
    policy->update_budget = vars->update_budget
        ? Q_clip(vars->update_budget->integer, 0, SHADOW_FRONTEND_MAX_VIEWS)
        : 12;
    policy->debug_light = ShadowFrontend_CvarInteger(vars->debug_light, vars->alias_debug_light);
    policy->debug_draw = ShadowFrontend_CvarInteger(vars->debug_draw, vars->alias_debug_draw);
    policy->alpha_mode = Q_clip(
        ShadowFrontend_CvarInteger(vars->alpha_mode, vars->alias_alpha_mode),
        0, 1);
    policy->cull_mode = vars->cull
        ? Q_clip(vars->cull->integer, 0, 2)
        : 1;

    cvar_t *excl_var = ShadowFrontend_CvarAlias(vars->model_exclusion_list,
                                                vars->alias_model_exclusion_list);
    int excl_mod = excl_var ? excl_var->modified_count : 0;
    if (vars->cached_exclusion_modified != excl_mod) {
        Q_strlcpy(vars->cached_exclusion_list, excl_var ? excl_var->string : "",
                  sizeof(vars->cached_exclusion_list));
        vars->cached_exclusion_modified = excl_mod;
        vars->cached_exclusion_generation++;
        if (vars->cached_exclusion_generation == 0) {
            vars->cached_exclusion_generation = 1;
        }
    }
    policy->exclusion_generation = vars->cached_exclusion_generation;
    if (vars->cached_exclusion_list[0]) {
        Q_strlcpy(policy->model_exclusion_list, vars->cached_exclusion_list,
                  sizeof(policy->model_exclusion_list));
    } else {
        policy->model_exclusion_list[0] = '\0';
    }

    policy->slope_bias = Q_clipf(ShadowFrontend_CvarFiniteValue(
                                     vars->bias_slope, vars->alias_bias_slope, 1.0f),
                                 0.0f, 16.0f);
    policy->normal_offset = Q_clipf(ShadowFrontend_CvarFiniteValue(
                                        vars->normal_offset, vars->alias_normal_offset, 0.5f),
                                    0.0f, 16.0f);
    policy->bias_scale = Q_clipf(ShadowFrontend_CvarFiniteValue(
                                     vars->bias_scale, vars->alias_bias_scale, 1.0f),
                                 0.0f, 16.0f);
    policy->softness = Q_clipf(ShadowFrontend_CvarFiniteValue(
                                   vars->softness, vars->alias_softness, 1.0f),
                               0.25f, 4.0f);
    policy->sun_distance =
        Q_clipf(ShadowFrontend_CvarFiniteValue(
                    vars->sun_distance, vars->alias_sun_distance, 4096.0f),
                128.0f, 65536.0f);
    policy->sun_size =
        Q_clipf(ShadowFrontend_CvarFiniteValue(
                    vars->sun_size, vars->alias_sun_size, 4096.0f),
                128.0f, 65536.0f);

    cvar_t *sun_var = ShadowFrontend_CvarAlias(vars->sun_direction,
                                               vars->alias_sun_direction);
    int sun_mod = sun_var ? sun_var->modified_count : 0;
    if (vars->cached_sun_dir_modified != sun_mod) {
        const vec3_t fallback_sun = {0.3f, 0.5f, -1.0f};
        ShadowFrontend_ParseVec3(sun_var ? sun_var->string : NULL,
                                 fallback_sun, vars->cached_sun_direction);
        if (VectorNormalize(vars->cached_sun_direction) <= 0.0f) {
            VectorCopy(fallback_sun, vars->cached_sun_direction);
            VectorNormalize(vars->cached_sun_direction);
        }
        vars->cached_sun_dir_modified = sun_mod;
    }
    VectorCopy(vars->cached_sun_direction, policy->sun_direction);

    int filter = ShadowFrontend_CvarInteger(vars->filter, vars->alias_filter);
    filter = Q_clip(filter, (int)SHADOW_FILTER_HARD, (int)SHADOW_FILTER_PCSS);
    policy->filter_family = (shadow_filter_family_t)filter;

    int cache_mode = ShadowFrontend_CvarInteger(vars->cache_mode, vars->alias_cache_mode);
    cache_mode = Q_clip(cache_mode, (int)SHADOW_CACHE_NONE,
                        (int)SHADOW_CACHE_WORLD_ONLY);
    policy->cache_mode = (shadow_cache_mode_t)cache_mode;
}

void ShadowFrontend_BeginMainVisibilityGuard(shadow_frontend_state_t *state,
                                             unsigned visframe,
                                             int viewcluster1,
                                             int viewcluster2)
{
    if (!state) {
        return;
    }

    state->guard_visframe = visframe;
    state->guard_viewcluster1 = viewcluster1;
    state->guard_viewcluster2 = viewcluster2;
    state->guard_active = true;
}

void ShadowFrontend_EndMainVisibilityGuard(shadow_frontend_state_t *state,
                                           unsigned visframe,
                                           int viewcluster1,
                                           int viewcluster2,
                                           const char *backend_name)
{
    if (!state || !state->guard_active) {
        return;
    }

    state->guard_active = false;
    if (state->guard_visframe != visframe ||
        state->guard_viewcluster1 != viewcluster1 ||
        state->guard_viewcluster2 != viewcluster2) {
        Com_Error(ERR_DROP,
                  "%s shadow frontend mutated main-view visibility state "
                  "(visframe %u->%u clusters %d/%d->%d/%d)",
                  backend_name ? backend_name : "renderer",
                  state->guard_visframe, visframe,
                  state->guard_viewcluster1, state->guard_viewcluster2,
                  viewcluster1, viewcluster2);
    }
}

static uint32_t ShadowFrontend_WorldRevision(const bsp_t *bsp)
{
    if (!bsp) {
        return 0;
    }
    return bsp->checksum ? bsp->checksum : (uint32_t)(uintptr_t)bsp;
}

static int ShadowFrontend_LeafClusterAtPoint(const bsp_t *bsp, const vec3_t point)
{
    if (!bsp || !bsp->nodes) {
        return -1;
    }
    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, point);
    return leaf ? leaf->cluster : -1;
}

static bool ShadowFrontend_AreaAllowsLeaf(const refdef_t *fd,
                                          const mleaf_t *leaf)
{
    if (!fd || !fd->areabits || !leaf || leaf->area < 0 ||
        leaf->area >= MAX_MAP_AREAS) {
        return true;
    }
    return Q_IsBitSet(fd->areabits, leaf->area) != 0;
}

typedef struct {
    uint8_t *mask;
    size_t mask_bytes;
    bool any;
} shadow_box_clusters_ctx_t;

static bool ShadowFrontend_BoxClustersVisitor(const mleaf_t *leaf, void *userdata)
{
    shadow_box_clusters_ctx_t *ctx = userdata;
    if (leaf && leaf->cluster >= 0) {
        ShadowFrontend_MaskSetByte(ctx->mask, ctx->mask_bytes, leaf->cluster);
        ctx->any = true;
    }
    return true;
}

static bool ShadowFrontend_BoxClusters(const bsp_t *bsp,
                                       const vec3_t mins,
                                       const vec3_t maxs,
                                       uint8_t *mask,
                                       size_t mask_bytes)
{
    ShadowFrontend_MaskClearBytes(mask, mask_bytes);
    if (!bsp || !bsp->nodes || !mask || mask_bytes == 0) {
        return false;
    }

    shadow_box_clusters_ctx_t ctx = {
        .mask = mask,
        .mask_bytes = mask_bytes,
        .any = false,
    };
    bool overflow = false;
    ShadowFrontend_VisitBoxLeafs(bsp, mins, maxs,
                                 ShadowFrontend_BoxClustersVisitor, &ctx,
                                 &overflow);
    if (overflow) {
        ShadowFrontend_MaskClearBytes(mask, mask_bytes);
        return false;
    }

    if (!ctx.any) {
        vec3_t center;
        VectorAvg(mins, maxs, center);
        int cluster = ShadowFrontend_LeafClusterAtPoint(bsp, center);
        ShadowFrontend_MaskSetByte(mask, mask_bytes, cluster);
        ctx.any = cluster >= 0;
    }
    return ctx.any;
}

typedef struct {
    bool valid;
    vec3_t origin;
    vec3_t forward;
    vec3_t normals[4]; // inward unit normals of the 4 camera frustum side planes
} shadow_cam_frustum_t;

static void ShadowFrontend_BuildCameraFrustum(const refdef_t *fd,
                                              shadow_cam_frustum_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!fd || fd->fov_x <= 1.0f || fd->fov_y <= 1.0f ||
        fd->fov_x >= 178.0f || fd->fov_y >= 178.0f) {
        return;
    }

    vec3_t axis[3];
    AnglesToAxis(fd->viewangles, axis);
    float half_x = DEG2RAD(fd->fov_x) * 0.5f;
    float half_y = DEG2RAD(fd->fov_y) * 0.5f;
    float sx = sinf(half_x), cx = cosf(half_x);
    float sy = sinf(half_y), cy = cosf(half_y);

    VectorCopy(fd->vieworg, out->origin);
    VectorCopy(axis[0], out->forward);
    for (int i = 0; i < 3; i++) {
        out->normals[0][i] = sx * axis[0][i] - cx * axis[1][i];
        out->normals[1][i] = sx * axis[0][i] + cx * axis[1][i];
        out->normals[2][i] = sy * axis[0][i] - cy * axis[2][i];
        out->normals[3][i] = sy * axis[0][i] + cy * axis[2][i];
    }
    out->valid = true;
}

static bool ShadowFrontend_CameraFrustumTouchesSphere(
    const shadow_cam_frustum_t *cam,
    const vec3_t center,
    float radius)
{
    if (!cam || !cam->valid) {
        return true;
    }
    vec3_t delta;
    VectorSubtract(center, cam->origin, delta);
    if (DotProduct(delta, cam->forward) < -radius) {
        return false;
    }
    for (int p = 0; p < 4; p++) {
        if (DotProduct(delta, cam->normals[p]) < -radius) {
            return false;
        }
    }
    return true;
}

static bool ShadowFrontend_CameraFrustumTouchesCubeFace(
    const shadow_cam_frustum_t *cam,
    const vec3_t light_origin,
    float light_radius,
    const vec3_t face_axis[3],
    float fov_deg)
{
    if (!cam || !cam->valid) {
        return true;
    }
    // 5-vertex convex pyramid of the cube face: apex at light_origin + 4 far
    // corners at distance light_radius (with 5% safety pad on tan_half).
    float tan_half = tanf(DEG2RAD(Q_clipf(fov_deg, 1.0f, 176.0f)) * 0.5f) * 1.05f;
    float far_r = max(light_radius, 1.0f);
    vec3_t verts[5];
    VectorCopy(light_origin, verts[0]);
    for (int c = 0; c < 4; c++) {
        float sx = (c & 1) ? 1.0f : -1.0f;
        float sy = (c & 2) ? 1.0f : -1.0f;
        vec3_t p;
        VectorMA(light_origin, far_r, face_axis[0], p);
        VectorMA(p, sx * far_r * tan_half, face_axis[1], p);
        VectorMA(p, sy * far_r * tan_half, face_axis[2], p);
        VectorCopy(p, verts[1 + c]);
    }

    // Check forward (camera near) plane: if all 5 vertices are behind the camera.
    bool any_in_front = false;
    for (int v = 0; v < 5; v++) {
        vec3_t d;
        VectorSubtract(verts[v], cam->origin, d);
        if (DotProduct(d, cam->forward) >= -4.0f) {
            any_in_front = true;
            break;
        }
    }
    if (!any_in_front) {
        return false;
    }

    // Check each of the 4 camera frustum side planes.
    for (int p = 0; p < 4; p++) {
        bool any_inside = false;
        for (int v = 0; v < 5; v++) {
            vec3_t d;
            VectorSubtract(verts[v], cam->origin, d);
            if (DotProduct(d, cam->normals[p]) >= -4.0f) {
                any_inside = true;
                break;
            }
        }
        if (!any_inside) {
            return false;
        }
    }
    return true;
}

typedef struct {
    const shadow_frontend_state_t *state;
    const refdef_t *fd;
    uint8_t *out_clusters;
    size_t mask_bytes;
    bool area_ok;
    bool pvs2_ok;
    bool any_leaf;
    bool any_cluster;
} shadow_probe_light_ctx_t;

static bool ShadowFrontend_ProbeLightVisitor(const mleaf_t *leaf, void *userdata)
{
    shadow_probe_light_ctx_t *ctx = userdata;
    if (!leaf) {
        return true;
    }
    ctx->any_leaf = true;
    if (!ctx->area_ok && ShadowFrontend_AreaAllowsLeaf(ctx->fd, leaf)) {
        ctx->area_ok = true;
    }
    if (leaf->cluster >= 0) {
        ctx->any_cluster = true;
        if (!ctx->pvs2_ok) {
            size_t bi = (size_t)(leaf->cluster >> 3);
            if (bi < ctx->state->visrow_bytes &&
                (ctx->state->cached_pvs2_mask[bi] &
                 (uint8_t)(1u << (leaf->cluster & 7)))) {
                ctx->pvs2_ok = true;
            }
        }
        if (ctx->out_clusters) {
            ShadowFrontend_MaskSetByte(ctx->out_clusters, ctx->mask_bytes,
                                       leaf->cluster);
        }
    }
    // Early-out once both area and PVS2 are satisfied when cluster collection
    // is not requested.
    if (!ctx->out_clusters && ctx->area_ok && ctx->pvs2_ok) {
        return false;
    }
    return true;
}

// Single-pass light sphere probe: deduplicates AreaAllowsLight, LightTouchesPVS2,
// and UpdateLightInfluenceClusters into one iterative BSP leaf traversal.
static bool ShadowFrontend_ProbeLightSphere(const shadow_frontend_state_t *state,
                                            const refdef_t *fd,
                                            const bsp_t *bsp,
                                            const vec3_t center,
                                            float radius,
                                            bool *out_area_ok,
                                            bool *out_pvs2_ok,
                                            uint8_t *out_clusters,
                                            size_t mask_bytes,
                                            bool *out_clusters_valid)
{
    bool area_needed = (fd && fd->areabits && bsp && bsp->nodes);
    bool pvs2_needed = (state && state->cached_pvs2_valid &&
                        state->cached_pvs2_mask && bsp && bsp->nodes);
    if (out_clusters && mask_bytes > 0) {
        ShadowFrontend_MaskClearBytes(out_clusters, mask_bytes);
    }
    if (!bsp || !bsp->nodes) {
        if (out_area_ok) *out_area_ok = true;
        if (out_pvs2_ok) *out_pvs2_ok = true;
        if (out_clusters_valid) *out_clusters_valid = false;
        return true;
    }

    vec3_t mins, maxs;
    float r = max(radius, 0.0f);
    for (int i = 0; i < 3; i++) {
        mins[i] = center[i] - r;
        maxs[i] = center[i] + r;
    }

    shadow_probe_light_ctx_t ctx = {
        .state = state,
        .fd = fd,
        .out_clusters = out_clusters,
        .mask_bytes = mask_bytes,
        .area_ok = !area_needed,
        .pvs2_ok = !pvs2_needed,
        .any_leaf = false,
        .any_cluster = false,
    };
    bool overflow = false;
    ShadowFrontend_VisitBoxLeafs(bsp, mins, maxs,
                                 ShadowFrontend_ProbeLightVisitor, &ctx,
                                 &overflow);
    if (overflow) {
        if (out_area_ok) *out_area_ok = true;
        if (out_pvs2_ok) *out_pvs2_ok = true;
        if (out_clusters_valid) *out_clusters_valid = false;
        return true;
    }

    if (!ctx.any_leaf) {
        const mleaf_t *pt = BSP_PointLeaf(bsp->nodes, center);
        if (!ctx.area_ok) {
            ctx.area_ok = ShadowFrontend_AreaAllowsLeaf(fd, pt);
        }
        int c = pt ? pt->cluster : -1;
        if (!ctx.pvs2_ok) {
            ctx.pvs2_ok = (c < 0) ||
                ((size_t)(c >> 3) < state->visrow_bytes &&
                 (state->cached_pvs2_mask[c >> 3] & (uint8_t)(1u << (c & 7))) != 0);
        }
        if (out_clusters && c >= 0) {
            ShadowFrontend_MaskSetByte(out_clusters, mask_bytes, c);
            ctx.any_cluster = true;
        }
    }

    if (out_area_ok) *out_area_ok = ctx.area_ok;
    if (out_pvs2_ok) *out_pvs2_ok = ctx.pvs2_ok;
    if (out_clusters_valid) *out_clusters_valid = ctx.any_cluster;
    return ctx.area_ok && ctx.pvs2_ok;
}

static void ShadowFrontend_UpdatePVS2(shadow_frontend_state_t *state,
                                      const refdef_t *fd,
                                      const bsp_t *bsp)
{
    if (!state) {
        return;
    }
    state->cached_pvs2_valid = false;
    if (!fd || !bsp || !bsp->vis || !bsp->nodes) {
        return;
    }
    if (!ShadowFrontend_EnsureVisSlabs(state, bsp)) {
        return;
    }

    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, fd->vieworg);
    int cluster1 = leaf ? leaf->cluster : -1;
    int cluster2 = cluster1;

    vec3_t tmp;
    VectorCopy(fd->vieworg, tmp);
    if (leaf && !leaf->contents[0]) {
        tmp[2] -= 16.0f;
    } else {
        tmp[2] += 16.0f;
    }
    leaf = BSP_PointLeaf(bsp->nodes, tmp);
    if (leaf && !(leaf->contents[0] & CONTENTS_SOLID)) {
        cluster2 = leaf->cluster;
    }

    if (cluster1 < 0) {
        return;
    }

    if (state->cached_pvs2_bsp == bsp &&
        state->cached_pvs2_cluster1 == cluster1 &&
        state->cached_pvs2_cluster2 == cluster2) {
        state->cached_pvs2_valid = true;
        return;
    }

    visrow_t vis1;
    BSP_ClusterVis(bsp, &vis1, cluster1, DVIS_PVS2);
    size_t copy_bytes = min(state->visrow_bytes, sizeof(vis1.b));
    memcpy(state->cached_pvs2_mask, vis1.b, copy_bytes);
    if (cluster1 != cluster2 && cluster2 >= 0) {
        visrow_t vis2;
        BSP_ClusterVis(bsp, &vis2, cluster2, DVIS_PVS2);
        for (size_t i = 0; i < copy_bytes; i++) {
            state->cached_pvs2_mask[i] |= vis2.b[i];
        }
    }

    state->cached_pvs2_bsp = bsp;
    state->cached_pvs2_cluster1 = cluster1;
    state->cached_pvs2_cluster2 = cluster2;
    state->cached_pvs2_valid = true;
}

static uint32_t ShadowFrontend_LightOwnerId(const dlight_t *dl, int index)
{
    if (dl->shadow == DL_SHADOW_DYNAMIC) {
        uint32_t id = dl->shadow_stable_id;
        if (id) {
            id = ShadowFrontend_HashU32(2166136261u, 0x44594e4bu);
            id = ShadowFrontend_HashU32(id, dl->shadow_stable_id);
        } else {
            id = 2166136261u;
            id = ShadowFrontend_HashU32(id, 0x44594e41u);
            id = ShadowFrontend_HashU32(id, (uint32_t)index);
            id = ShadowFrontend_HashU32(id, (uint32_t)dl->light_type);
            id = ShadowFrontend_HashU32(id, (uint32_t)dl->shadow_owner_entity);
            id = ShadowFrontend_HashU32(id, (uint32_t)dl->shadow_source_index);
        }
        return id ? id : 1u;
    }

    if (dl->shadow_source_index >= 0) {
        uint32_t hash = 2166136261u;
        hash = ShadowFrontend_HashU32(hash, 0x43534c54u);
        hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow_source_index);
        hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow_owner_entity);
        hash = ShadowFrontend_HashU32(hash, dl->shadow_ignore_owner_casters ? 1u : 0u);
        hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow);
        hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->light_type);
        return hash ? hash : 1u;
    }

    uint32_t hash = 2166136261u;
    hash = ShadowFrontend_HashU32(hash, (uint32_t)index);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow_owner_entity);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow_source_index);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow_resolution);
    hash = ShadowFrontend_HashU32(hash, dl->shadow_ignore_owner_casters ? 1u : 0u);
    hash = ShadowFrontend_HashFloatQ(hash, dl->origin[0], 8.0f);
    hash = ShadowFrontend_HashFloatQ(hash, dl->origin[1], 8.0f);
    hash = ShadowFrontend_HashFloatQ(hash, dl->origin[2], 8.0f);
    hash = ShadowFrontend_HashFloatQ(hash, dl->radius, 8.0f);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->shadow);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)dl->light_type);
    return hash ? hash : 1u;
}

// Identity that stays stable while a light moves: configstring index for
// authored shadowlights, owner entity for tracked lights (flashlights),
// otherwise the position-derived owner id. Used only for hysteresis.
static uint32_t ShadowFrontend_LightStableId(const shadow_light_desc_t *light)
{
    if (light->source_configstring >= 0) {
        return 0x43530000u ^ (uint32_t)light->source_configstring;
    }
    if (light->owner_entity > 0) {
        return 0x454e0000u ^ (uint32_t)light->owner_entity;
    }
    return light->owner_id;
}

static int ShadowFrontend_FindPrevSelectedIndex(const shadow_frontend_state_t *state,
                                                uint32_t stable_id)
{
    for (int i = 0; i < state->prev_selected_id_count; i++) {
        if (state->prev_selected_ids[i] == stable_id) {
            return i;
        }
    }
    return -1;
}

static void ShadowFrontend_RecordSelectedIds(shadow_frontend_state_t *state)
{
    int count = 0;
    for (int i = 0; i < state->selected_light_count &&
         count < SHADOW_FRONTEND_MAX_LIGHTS; i++) {
        int light_index = state->selected_light_indices[i];
        if (light_index < 0 || light_index >= state->light_count) {
            continue;
        }
        state->prev_selected_ids[count] =
            ShadowFrontend_LightStableId(&state->lights[light_index]);
        state->prev_selected_lod_res[count] = state->lights[light_index].resolution;
        state->prev_selected_lod_frames[count] = state->lights[light_index].lod_frames_held;
        count++;
    }
    state->prev_selected_id_count = count;
}

static float ShadowFrontend_LightScore(const refdef_t *fd,
                                       const shadow_cam_frustum_t *cam,
                                       const dlight_t *dl,
                                       dlight_shadow_t source_shadow)
{
    vec3_t delta;
    VectorSubtract(dl->sphere, fd->vieworg, delta);
    float dist = sqrtf(max(VectorLengthSquared(delta), 1.0f));
    float radius = max(dl->sphere[3], dl->radius);
    float projected = radius / max(dist, 1.0f);
    float score = max(dl->intensity, 0.05f) * (radius + 64.0f) * (1.0f + projected);

    if (source_shadow == DL_SHADOW_LIGHT) {
        score *= 1.35f;
    } else if (source_shadow == DL_SHADOW_DYNAMIC) {
        score *= 1.05f;
    }

    // Bias selection toward lights whose influence sphere intersects the active
    // camera frustum so visible lights outrank behind-the-back lights.
    if (cam && cam->valid) {
        if (ShadowFrontend_CameraFrustumTouchesSphere(cam, dl->sphere, radius)) {
            score *= 1.35f;
        } else {
            score *= 0.65f;
        }
    }

    return score;
}

static int ShadowFrontend_SnapPotResolution(int requested,
                                            const shadow_frontend_policy_t *policy)
{
    int clamped = Q_clip(requested, policy->min_resolution, policy->max_resolution);
    int pot = 64;
    while ((pot << 1) <= clamped && pot < 4096) {
        pot <<= 1;
    }
    return Q_clip(pot, policy->min_resolution, policy->max_resolution);
}

static int ShadowFrontend_ApplyDistanceLod(const refdef_t *fd,
                                           const shadow_frontend_policy_t *policy,
                                           const vec3_t light_origin,
                                           float light_radius,
                                           int base_resolution,
                                           int prev_resolution)
{
    int res = base_resolution;
    if (!policy || !policy->distance_lod || !fd ||
        fd->fov_x <= 1.0f || fd->fov_y <= 1.0f) {
        return res;
    }
    float dist = VectorDistance(light_origin, fd->vieworg);
    float r = max(light_radius, 32.0f);

    int res_near = ShadowFrontend_SnapPotResolution(base_resolution, policy);
    int res_mid  = ShadowFrontend_SnapPotResolution(base_resolution >> 1, policy);
    int res_far  = ShadowFrontend_SnapPotResolution(base_resolution >> 2, policy);

    if (prev_resolution > 0) {
        // Apply a +/-10% distance hysteresis band around the 2.5*r and 5.0*r
        // thresholds so walking back and forth across an LOD boundary never
        // thrashes resolution pools or evicts cached shadow pages.
        if (prev_resolution >= res_near) {
            if (dist > r * 5.5f) {
                return res_far;
            }
            if (dist > r * 2.75f) {
                return res_mid;
            }
            return res_near;
        }
        if (prev_resolution >= res_mid) {
            if (dist < r * 2.25f) {
                return res_near;
            }
            if (dist > r * 5.5f) {
                return res_far;
            }
            return res_mid;
        }
        if (dist < r * 2.25f) {
            return res_near;
        }
        if (dist < r * 4.5f) {
            return res_mid;
        }
        return res_far;
    }

    if (dist > r * 5.0f) {
        return res_far;
    }
    if (dist > r * 2.5f) {
        return res_mid;
    }
    return res_near;
}

static void ShadowFrontend_InsertSelected(shadow_frontend_state_t *state,
                                          int light_index)
{
    float score = state->lights[light_index].score;
    int pos = state->selected_light_count;
    while (pos > 0) {
        int prev = state->selected_light_indices[pos - 1];
        if (state->lights[prev].score > score) {
            break;
        }
        if (state->lights[prev].score == score &&
            state->lights[prev].source_index < state->lights[light_index].source_index) {
            break;
        }
        state->selected_light_indices[pos] = prev;
        pos--;
    }
    state->selected_light_indices[pos] = light_index;
    state->selected_light_count++;
}

static void ShadowFrontend_CollectLights(shadow_frontend_state_t *state,
                                         const refdef_t *fd,
                                         const bsp_t *bsp,
                                         const shadow_frontend_policy_t *policy,
                                         const shadow_cam_frustum_t *cam,
                                         bool reserve_sun_slot)
{
    if (!fd || !fd->dlights || fd->num_dlights <= 0 || policy->max_lights <= 0) {
        return;
    }

    int light_capacity = SHADOW_FRONTEND_MAX_LIGHTS - (reserve_sun_slot ? 1 : 0);
    light_capacity = max(light_capacity, 0);
    for (int i = 0; i < fd->num_dlights && state->light_count < light_capacity; i++) {
        const dlight_t *dl = &fd->dlights[i];
        dlight_t promoted_dl;
        if (dl->shadow == DL_SHADOW_NONE) {
            /* REND-06: Optional classic-q2 dynamic-light shadowmaps. Promote
             * bright dynamic weapon/projectile/explosion lights into GPU
             * cubemap shadow casters when r_shadowmaps_classic_dlights 1. */
            if (!policy->classic_dlights || !policy->dynamic_lights) {
                continue;
            }
            if (!isfinite(dl->radius) || dl->radius < 96.0f) {
                continue;
            }
            const float lum = max(dl->color[0], max(dl->color[1], dl->color[2]));
            if (!isfinite(lum) || lum < 0.08f) {
                continue;
            }
            promoted_dl = *dl;
            promoted_dl.shadow = DL_SHADOW_DYNAMIC;
            if (promoted_dl.intensity <= 0.0f) {
                promoted_dl.intensity = 1.0f;
            }
            if (promoted_dl.shadow_resolution <= 0) {
                promoted_dl.shadow_resolution = min(policy->default_resolution, 256);
            }
            /* Quantized spatial key keeps moving projectile slots coherent. */
            uint32_t qx = (uint32_t)(int32_t)floorf(promoted_dl.origin[0] * (1.0f / 64.0f));
            uint32_t qy = (uint32_t)(int32_t)floorf(promoted_dl.origin[1] * (1.0f / 64.0f));
            uint32_t qz = (uint32_t)(int32_t)floorf(promoted_dl.origin[2] * (1.0f / 64.0f));
            promoted_dl.shadow_stable_id = 0xC1A50000u ^
                ShadowFrontend_HashU32(ShadowFrontend_HashU32(qx, qy), qz);
            dl = &promoted_dl;
        }
        if (dl->shadow == DL_SHADOW_DYNAMIC && !policy->dynamic_lights) {
            continue;
        }
        if (!isfinite(dl->origin[0]) || !isfinite(dl->origin[1]) ||
            !isfinite(dl->origin[2]) || !isfinite(dl->radius) ||
            dl->radius <= 0.0f) {
            continue;
        }

        // Sanitize optional/auxiliary light parameters so malformed/NaN dlights
        // cannot poison scoring, frustum tests, or shadow matrices.
        dlight_t safe_dl = *dl;
        if (!isfinite(safe_dl.intensity) || safe_dl.intensity < 0.0f) {
            safe_dl.intensity = 0.0f;
        }
        if (!isfinite(safe_dl.conecos)) {
            safe_dl.conecos = 0.0f;
        }
        for (int c = 0; c < 3; c++) {
            if (!isfinite(safe_dl.color[c])) {
                safe_dl.color[c] = 0.0f;
            }
            if (!isfinite(safe_dl.cone[c])) {
                safe_dl.cone[c] = 0.0f;
            }
        }
        if (!isfinite(safe_dl.sphere[0]) || !isfinite(safe_dl.sphere[1]) ||
            !isfinite(safe_dl.sphere[2]) || !isfinite(safe_dl.sphere[3]) ||
            safe_dl.sphere[3] <= 0.0f) {
            VectorCopy(safe_dl.origin, safe_dl.sphere);
            safe_dl.sphere[3] = safe_dl.radius;
        }
        if (!isfinite(safe_dl.fade[0])) safe_dl.fade[0] = 0.0f;
        if (!isfinite(safe_dl.fade[1])) safe_dl.fade[1] = 0.0f;
        dl = &safe_dl;

        state->stats.candidate_lights++;

        bool area_ok = true;
        bool pvs2_ok = true;

        // Single-pass BSP leaf probe merges area test and PVS2 test with
        // early-out on first visible leaf; influence clusters are populated
        // afterward only for the winning selected lights.
        bool is_narrow_cone = false;
        float cone_angle = dl->conecos != 0.0f
            ? acosf(Q_clipf(dl->conecos, -1.0f, 1.0f))
            : 0.0f;
        if ((dl->conecos != 0.0f || dl->light_type == DLIGHT_SPOT) &&
            cone_angle > 0.0f && cone_angle < DEG2RAD(85.0f)) {
            is_narrow_cone = true;
        }

        const vec_t *probe_center = is_narrow_cone ? dl->sphere : dl->origin;
        float probe_radius = is_narrow_cone
            ? max(dl->sphere[3], 1.0f)
            : max(dl->radius, 1.0f);
        ShadowFrontend_ProbeLightSphere(state, fd, bsp, probe_center, probe_radius,
                                        &area_ok, &pvs2_ok, NULL, 0, NULL);
        if ((!area_ok || !pvs2_ok) &&
            (!VectorCompare(probe_center, dl->sphere) ||
             max(dl->sphere[3], dl->radius) > probe_radius + 0.5f)) {
            bool a2 = area_ok, p2 = pvs2_ok;
            ShadowFrontend_ProbeLightSphere(state, fd, bsp, dl->sphere,
                                            max(dl->sphere[3], dl->radius),
                                            &a2, &p2, NULL, 0, NULL);
            area_ok = area_ok || a2;
            pvs2_ok = pvs2_ok || p2;
        }
        if (!area_ok) {
            state->stats.area_rejects++;
            continue;
        }
        if (!pvs2_ok) {
            state->stats.pvs2_rejects++;
            continue;
        }

        shadow_light_desc_t *desc = &state->lights[state->light_count];
        memset(desc, 0, sizeof(*desc));
        desc->source_index = (uint32_t)i;
        desc->owner_id = ShadowFrontend_LightOwnerId(dl, i);
        desc->source_shadow = (dlight_shadow_t)dl->shadow;
        desc->owner_entity = dl->shadow_owner_entity;
        desc->source_configstring = dl->shadow_source_index;
        desc->ignore_owner_casters = dl->shadow_ignore_owner_casters;
        desc->tracked_entity = dl->shadow_owner_entity > 0;
        desc->cone_angle = cone_angle;
        // Single perspective shadow maps can cover spotlight half-angles up to
        // 85 degrees cleanly; wider cones (e.g., 120-degree retail map lights)
        // use 6-face cubemap shadow pages while preserving exact spotlight
        // cone shading in the receiver shader.
        if (is_narrow_cone) {
            desc->light_class = SHADOW_LIGHT_CLASS_CONE;
        } else if (desc->tracked_entity) {
            desc->light_class = SHADOW_LIGHT_CLASS_TRACKED_ENTITY;
        } else {
            desc->light_class = SHADOW_LIGHT_CLASS_POINT;
        }
        VectorCopy(dl->origin, desc->origin);
        VectorCopy(dl->color, desc->color);
        VectorCopy(dl->cone, desc->direction);
        VectorCopy(dl->sphere, desc->influence_sphere);
        desc->influence_sphere[3] = max(dl->sphere[3], 1.0f);
        if (VectorLengthSquared(desc->direction) < 1e-6f) {
            VectorSet(desc->direction, 0.0f, 0.0f, -1.0f);
        } else {
            VectorNormalize(desc->direction);
        }
        desc->radius = max(dl->radius, 1.0f);
        desc->intensity = dl->intensity;
        desc->fade_start = dl->fade[0];
        desc->fade_end = dl->fade[1];
        int base_res = dl->shadow_resolution > 0
            ? dl->shadow_resolution
            : policy->default_resolution;
        uint32_t stable_id = ShadowFrontend_LightStableId(desc);
        int prev_idx = ShadowFrontend_FindPrevSelectedIndex(state, stable_id);
        int prev_lod_res = prev_idx >= 0 ? state->prev_selected_lod_res[prev_idx] : 0;
        uint32_t prev_lod_frames = prev_idx >= 0 ? state->prev_selected_lod_frames[prev_idx] : 0u;
        if (policy->adaptive_res || state->vram_budget_state.pressure_tier_step > 0) {
            const float view_dist = VectorDistance(fd->vieworg, desc->origin);
            uint32_t next_frames = 0u;
            const int hi_res = min(base_res, policy->max_resolution);
            const int lo_res = max(policy->min_resolution, 128);
            desc->resolution = R_ShadowBudget_SelectAdaptiveTier(
                desc->radius, view_dist, prev_lod_res, prev_lod_frames,
                lo_res, max(hi_res, lo_res),
                state->vram_budget_state.pressure_tier_step, &next_frames);
            desc->lod_frames_held = next_frames;
        } else {
            desc->resolution = ShadowFrontend_ApplyDistanceLod(
                fd, policy, desc->origin, desc->radius, base_res, prev_lod_res);
            desc->lod_frames_held = 0u;
        }
        desc->lightstyle = dl->shadow_lightstyle;
        desc->strict_pvs2 = dl->shadow_strict_pvs;
        desc->influence_clusters_valid = false;
        desc->world_pvs_cluster = -1;
        desc->world_pvs_valid = false;
        desc->score = ShadowFrontend_LightScore(fd, cam, dl, (dlight_shadow_t)dl->shadow);
        if (prev_idx >= 0) {
            desc->score *= SHADOW_SELECT_HYSTERESIS;
        } else if (policy->fairness_aging) {
            /* Anti-starvation aging for secondary lights passed over in prior frames */
            for (int fi = 0; fi < state->fairness_count; ++fi) {
                if (state->fairness[fi].owner_id == desc->owner_id &&
                    state->fairness[fi].starved_seconds > 0.15) {
                    float boost = 1.0f + min((float)state->fairness[fi].starved_seconds * 0.25f, 1.0f);
                    desc->score *= boost;
                    state->stats.fairness_promotions++;
                    break;
                }
            }
        }
        if (desc->tracked_entity) {
            state->stats.tracked_entity_lights++;
        }
        if (desc->source_configstring >= 0) {
            state->stats.configstring_lights++;
        }

        ShadowFrontend_InsertSelected(state, state->light_count);
        state->light_count++;
    }
}

static void ShadowFrontend_CollectSunLight(shadow_frontend_state_t *state,
                                           const refdef_t *fd,
                                           const shadow_frontend_policy_t *policy,
                                           const r_map_lighting_info_t *ml_info)
{
    if (!state || !fd || !policy || !ml_info || !ml_info->sun_active ||
        state->light_count >= SHADOW_FRONTEND_MAX_LIGHTS) {
        return;
    }

    vec3_t sun_dir;
    vec3_t sun_col;
    VectorCopy(ml_info->sun_dir, sun_dir);
    VectorCopy(ml_info->sun_color, sun_col);

    shadow_light_desc_t *desc = &state->lights[state->light_count];
    memset(desc, 0, sizeof(*desc));
    desc->light_class = SHADOW_LIGHT_CLASS_SUN;
    desc->source_index = UINT32_MAX;
    desc->owner_id = 0x53554e31u;
    desc->source_shadow = DL_SHADOW_LIGHT;
    VectorMA(fd->vieworg, -policy->sun_distance, sun_dir, desc->origin);
    VectorCopy(sun_col, desc->color);
    VectorCopy(sun_dir, desc->direction);
    VectorCopy(desc->origin, desc->influence_sphere);
    desc->influence_sphere[3] = max(policy->sun_size, 1.0f);
    desc->radius = policy->sun_distance;
    desc->intensity = max(ml_info->sun_intensity, 0.1f);
    desc->resolution = policy->sun_resolution;
    desc->strict_pvs2 = false;
    desc->score = FLT_MAX * 0.5f;

    ShadowFrontend_InsertSelected(state, state->light_count);
    state->light_count++;
    state->stats.candidate_lights++;
}

static int ShadowFrontend_LocalPageBudget(const shadow_frontend_policy_t *policy,
                                          const shadow_backend_ops_t *backend)
{
    int max_pages = (backend && backend->max_pages > 0)
        ? min(backend->max_pages, SHADOW_FRONTEND_MAX_RESIDENT_PAGES)
        : SHADOW_FRONTEND_MAX_RESIDENT_PAGES;
    const r_map_lighting_info_t *ml_info = R_MapLights_GetLastInfo();
    const bool sun_on = (policy && policy->sun_enabled) ||
                        (ml_info && ml_info->sun_active);
    int sun_pages = (policy && sun_on)
        ? min(max(policy->sun_cascades, 0), max_pages)
        : 0;
    return max(0, max_pages - sun_pages);
}

static int ShadowFrontend_LightPageCost(const shadow_light_desc_t *light)
{
    if (!light || light->light_class == SHADOW_LIGHT_CLASS_SUN) {
        return 0;
    }
    return light->light_class == SHADOW_LIGHT_CLASS_CONE
        ? 1
        : SHADOW_FRONTEND_POINT_FACES;
}

static void ShadowFrontend_FinalizeLightSelection(shadow_frontend_state_t *state,
                                                  const shadow_frontend_policy_t *policy,
                                                  const shadow_backend_ops_t *backend)
{
    if (!state || !policy) {
        return;
    }

    int sorted[SHADOW_FRONTEND_MAX_LIGHTS];
    int sorted_count = state->selected_light_count;
    memcpy(sorted, state->selected_light_indices, sizeof(sorted));

    for (int i = 0; i < state->light_count; i++) {
        state->lights[i].selected = false;
    }

    const int local_page_budget = ShadowFrontend_LocalPageBudget(policy, backend);
    int used_local_pages = 0;
    state->selected_light_count = 0;
    int local_selected = 0;
    for (int i = 0; i < sorted_count; i++) {
        int light_index = sorted[i];
        if (light_index < 0 || light_index >= state->light_count) {
            continue;
        }

        shadow_light_desc_t *light = &state->lights[light_index];
        if (light->light_class != SHADOW_LIGHT_CLASS_SUN) {
            int page_cost = ShadowFrontend_LightPageCost(light);
            if (local_selected >= policy->max_lights ||
                used_local_pages + page_cost > local_page_budget) {
                continue;
            }
            used_local_pages += page_cost;
            local_selected++;
        }

        light->selected = true;
        state->selected_light_indices[state->selected_light_count++] = light_index;
    }

    state->stats.selected_lights = state->selected_light_count;

    /* Update fairness aging table for starved secondary lights */
    if (policy->fairness_aging) {
        const double dt = max(state->dt_sec, 1.0 / 240.0);
        for (int i = 0; i < state->light_count; ++i) {
            const shadow_light_desc_t *light = &state->lights[i];
            if (light->light_class == SHADOW_LIGHT_CLASS_SUN) {
                continue;
            }
            int slot = -1;
            for (int f = 0; f < state->fairness_count; ++f) {
                if (state->fairness[f].owner_id == light->owner_id) {
                    slot = f;
                    break;
                }
            }
            if (light->selected) {
                if (slot >= 0) {
                    state->fairness[slot].starved_seconds = 0.0;
                    state->fairness[slot].last_seen_frame = state->frame_number;
                }
            } else {
                if (slot < 0) {
                    if (state->fairness_count < SHADOW_FRONTEND_MAX_LIGHTS) {
                        slot = state->fairness_count++;
                    } else {
                        slot = 0;
                        for (int f = 1; f < state->fairness_count; ++f) {
                            if (state->fairness[f].last_seen_frame <
                                state->fairness[slot].last_seen_frame) {
                                slot = f;
                            }
                        }
                    }
                    state->fairness[slot].owner_id = light->owner_id;
                    state->fairness[slot].starved_seconds = 0.0;
                }
                state->fairness[slot].starved_seconds =
                    min(state->fairness[slot].starved_seconds + dt, 8.0);
                state->fairness[slot].last_seen_frame = state->frame_number;
            }
        }
    }
}

static void ShadowFrontend_SaveFrozenSelection(shadow_frontend_state_t *state)
{
    state->frozen_selected_light_count = state->selected_light_count;
    for (int i = 0; i < state->selected_light_count; i++) {
        int light_index = state->selected_light_indices[i];
        state->frozen_owner_ids[i] = state->lights[light_index].owner_id;
    }
    state->frozen_selection_valid = state->selected_light_count > 0;
}

static void ShadowFrontend_ApplyFrozenSelection(shadow_frontend_state_t *state)
{
    if (!state->frozen_selection_valid) {
        ShadowFrontend_SaveFrozenSelection(state);
        return;
    }

    int frozen_count = state->frozen_selected_light_count;
    int selected_count = 0;
    for (int i = 0; i < state->light_count; i++) {
        state->lights[i].selected = false;
    }

    for (int f = 0; f < frozen_count && selected_count < SHADOW_FRONTEND_MAX_LIGHTS; f++) {
        uint32_t owner_id = state->frozen_owner_ids[f];
        for (int i = 0; i < state->light_count; i++) {
            if (state->lights[i].owner_id == owner_id) {
                state->lights[i].selected = true;
                state->selected_light_indices[selected_count++] = i;
                break;
            }
        }
    }

    if (!selected_count) {
        for (int i = 0; i < state->selected_light_count; i++) {
            int light_index = state->selected_light_indices[i];
            if (light_index >= 0 && light_index < state->light_count) {
                state->lights[light_index].selected = true;
            }
        }
        ShadowFrontend_SaveFrozenSelection(state);
        return;
    }

    state->selected_light_count = selected_count;
    state->stats.selected_lights = selected_count;
}

static void ShadowFrontend_PopulateSelectedLightClusters(shadow_frontend_state_t *state,
                                                         const bsp_t *bsp)
{
    if (!state || !bsp || !bsp->nodes || !state->light_vis_slab || state->visrow_bytes == 0) {
        return;
    }
    for (int i = 0; i < state->selected_light_count; i++) {
        int light_slot = state->selected_light_indices[i];
        if (light_slot < 0 || light_slot >= state->light_count) {
            continue;
        }
        shadow_light_desc_t *light = &state->lights[light_slot];
        if (light->light_class == SHADOW_LIGHT_CLASS_SUN) {
            light->influence_clusters_valid = false;
            continue;
        }
        uint8_t *vis_row = ShadowFrontend_LightVisRow(state, light_slot);
        if (!vis_row) {
            continue;
        }
        const bool is_cone = (light->light_class == SHADOW_LIGHT_CLASS_CONE);
        const vec_t *center = is_cone ? light->influence_sphere : light->origin;
        float r = is_cone ? max(light->influence_sphere[3], 1.0f) : max(light->radius, 1.0f);
        vec3_t mins, maxs;
        for (int a = 0; a < 3; a++) {
            mins[a] = center[a] - r;
            maxs[a] = center[a] + r;
        }
        light->influence_clusters_valid =
            ShadowFrontend_BoxClusters(bsp, mins, maxs, vis_row, state->visrow_bytes);
    }
}

static bool ShadowFrontend_EntityCasts(const entity_t *ent,
                                       const shadow_frontend_policy_t *policy)
{
    if (!ent) {
        return false;
    }
    if (!isfinite(ent->origin[0]) || !isfinite(ent->origin[1]) ||
        !isfinite(ent->origin[2]) || !isfinite(ent->angles[0]) ||
        !isfinite(ent->angles[1]) || !isfinite(ent->angles[2])) {
        return false;
    }
    if (ent->flags & (RF_BEAM | RF_NOSHADOW | RF_FLARE)) {
        return false;
    }
    if (ent->flags & RF_WEAPONMODEL) {
        return false;
    }
    if (!ent->model && !(ent->flags & RF_CASTSHADOW)) {
        return false;
    }
    if ((ent->flags & RF_TRANSLUCENT) && policy->alpha_mode == 0) {
        return false;
    }
    return true;
}

static bool ShadowFrontend_ModelNameMatchesToken(const char *model_name,
                                                 const char *token,
                                                 size_t token_len)
{
    if (!model_name || !*model_name || !token || !token_len) {
        return false;
    }

    char scratch[MAX_QPATH];
    token_len = min(token_len, sizeof(scratch) - 1);
    memcpy(scratch, token, token_len);
    scratch[token_len] = '\0';

    if (!scratch[0]) {
        return false;
    }
    return !Q_stricmp(model_name, scratch) ||
           Q_strcasestr(model_name, scratch) != NULL;
}

static bool ShadowFrontend_ModelExcluded(const shadow_backend_ops_t *backend,
                                         const entity_t *ent,
                                         const bsp_t *bsp,
                                         const shadow_frontend_policy_t *policy)
{
    if (!backend || !backend->model_name || !ent || !policy ||
        !policy->model_exclusion_list[0]) {
        return false;
    }

    const char *model_name =
        backend->model_name(backend->userdata, ent->model, bsp);
    if (!model_name || !*model_name) {
        return false;
    }

    const char *s = policy->model_exclusion_list;
    while (*s) {
        while (*s == ' ' || *s == '\t' || *s == ',' || *s == ';') {
            s++;
        }
        const char *start = s;
        while (*s && *s != ',' && *s != ';' && *s != '\t' && *s != ' ') {
            s++;
        }
        if (ShadowFrontend_ModelNameMatchesToken(model_name, start,
                                                 (size_t)(s - start))) {
            return true;
        }
    }
    return false;
}

static bool ShadowFrontend_ModelNameContains(const char *model_name,
                                             const char *needle)
{
    return model_name && needle && *needle &&
           Q_strcasestr(model_name, needle) != NULL;
}

static bool ShadowFrontend_ModelIsTransientNoShadow(
    const shadow_backend_ops_t *backend,
    const entity_t *ent,
    const bsp_t *bsp)
{
    if (!backend || !backend->model_name || !ent || !ent->model) {
        return false;
    }

    const char *model_name =
        backend->model_name(backend->userdata, ent->model, bsp);
    if (!model_name || !*model_name) {
        return false;
    }

    static const char *const transient_model_tokens[] = {
        "sprites/",
        ".sp2",
        "models/objects/laser/",
        "models/objects/rocket/",
        "models/objects/grenade",
        "models/objects/boomrang/",
        "models/objects/loogy/",
        "models/objects/trap/",
        "models/objects/ionripper/",
        "models/objects/explode/",
        "models/objects/r_explode/",
        "models/objects/bfg_explo/",
        "models/objects/smoke/",
        "models/objects/flash/",
        "models/projectiles/",
        "models/proj/"
    };

    for (size_t i = 0; i < q_countof(transient_model_tokens); i++) {
        if (ShadowFrontend_ModelNameContains(model_name,
                                             transient_model_tokens[i])) {
            return true;
        }
    }
    return false;
}

static bool ShadowFrontend_CheckModelExcludedCached(
    shadow_frontend_state_t *state,
    const shadow_backend_ops_t *backend,
    const entity_t *ent,
    const bsp_t *bsp,
    const shadow_frontend_policy_t *policy)
{
    if (!ent || !ent->model || !backend || !backend->model_name) {
        return false;
    }

    // Invalidate per-handle cache when map or exclusion list changes.
    uint32_t excl_gen = policy ? policy->exclusion_generation : 0u;
    if (state->model_cache_bsp != bsp ||
        state->model_cache_world_rev != state->world_revision ||
        state->model_cache_exclusion_gen != excl_gen) {
        if (state->model_cache && state->model_cache_capacity > 0) {
            memset(state->model_cache, 0,
                   (size_t)state->model_cache_capacity * sizeof(*state->model_cache));
        }
        state->model_cache_bsp = bsp;
        state->model_cache_world_rev = state->world_revision;
        state->model_cache_exclusion_gen = excl_gen;
    }

    uint32_t h = (uint32_t)ent->model;
    if (h < SHADOW_FRONTEND_MODEL_CACHE_MAX) {
        if (h >= state->model_cache_capacity) {
            uint32_t new_cap = max(state->model_cache_capacity, 256u);
            while (new_cap <= h && new_cap < SHADOW_FRONTEND_MODEL_CACHE_MAX) {
                new_cap *= 2u;
            }
            new_cap = min(new_cap, (uint32_t)SHADOW_FRONTEND_MODEL_CACHE_MAX);
            shadow_model_cache_entry_t *grown = realloc(
                state->model_cache, (size_t)new_cap * sizeof(*grown));
            if (grown) {
                memset(grown + state->model_cache_capacity, 0,
                       (size_t)(new_cap - state->model_cache_capacity) * sizeof(*grown));
                state->model_cache = grown;
                state->model_cache_capacity = new_cap;
            }
        }
        if (state->model_cache && h < state->model_cache_capacity) {
            uint8_t flags = state->model_cache[h].flags;
            if (flags & BIT(0)) {
                return (flags & (BIT(1) | BIT(2))) != 0;
            }
            uint8_t computed = BIT(0);
            if (ShadowFrontend_ModelExcluded(backend, ent, bsp, policy)) {
                computed |= BIT(1);
            } else if (ShadowFrontend_ModelIsTransientNoShadow(backend, ent, bsp)) {
                computed |= BIT(2);
            }
            state->model_cache[h].flags = computed;
            return (computed & (BIT(1) | BIT(2))) != 0;
        }
    }

    return ShadowFrontend_ModelExcluded(backend, ent, bsp, policy) ||
           ShadowFrontend_ModelIsTransientNoShadow(backend, ent, bsp);
}

static void ShadowFrontend_CasterTouchedClusters(shadow_frontend_state_t *state,
                                                 int caster_index,
                                                 shadow_caster_t *caster,
                                                 const bsp_t *bsp)
{
    uint8_t *row = ShadowFrontend_CasterVisRow(state, caster_index);
    caster->touched_clusters_valid =
        ShadowFrontend_BoxClusters(bsp, caster->bounds[0], caster->bounds[1],
                                   row, state->visrow_bytes);
}

static void ShadowFrontend_TransformEntityBounds(const entity_t *ent,
                                                 const vec3_t local_mins,
                                                 const vec3_t local_maxs,
                                                 vec3_t world_mins,
                                                 vec3_t world_maxs)
{
    ClearBounds(world_mins, world_maxs);

    vec3_t axis[3];
    AnglesToAxis(ent->angles, axis);
    for (int i = 0; i < 3; i++) {
        float scale = (isfinite(ent->scale[i]) && ent->scale[i] != 0.0f)
            ? ent->scale[i]
            : 1.0f;
        if (i == 1 && (ent->flags & RF_MIRRORMODEL)) {
            scale = -scale;
        }
        VectorScale(axis[i], scale, axis[i]);
    }

    for (int corner = 0; corner < 8; corner++) {
        vec3_t point;
        VectorCopy(ent->origin, point);
        for (int i = 0; i < 3; i++) {
            float local = (corner & BIT(i)) ? local_maxs[i] : local_mins[i];
            VectorMA(point, local, axis[i], point);
        }
        ShadowFrontend_AddPointToBounds(point, world_mins, world_maxs);
    }
}

static float ShadowFrontend_BoundsRadius(const vec3_t mins, const vec3_t maxs)
{
    vec3_t extents;
    VectorSubtract(maxs, mins, extents);
    return VectorLength(extents) * 0.5f;
}

static bool ShadowFrontend_ResolveCasterBounds(const shadow_backend_ops_t *backend,
                                               const entity_t *ent,
                                               const bsp_t *bsp,
                                               vec3_t world_mins,
                                               vec3_t world_maxs,
                                               float *radius)
{
    vec3_t local_mins, local_maxs;
    bool resolved = false;

    if (backend && backend->resolve_caster_bounds) {
        resolved = backend->resolve_caster_bounds(backend->userdata, ent, bsp,
                                                  local_mins, local_maxs);
        if (!resolved && !ent->model && (ent->flags & RF_CASTSHADOW)) {
            VectorSet(local_mins, -16.0f, -16.0f, -24.0f);
            VectorSet(local_maxs,  16.0f,  16.0f,  32.0f);
            resolved = true;
        }
    } else if (ent->model) {
        VectorSet(local_mins, -32.0f, -32.0f, -32.0f);
        VectorSet(local_maxs,  32.0f,  32.0f,  32.0f);
        resolved = true;
    } else if (ent->flags & RF_CASTSHADOW) {
        VectorSet(local_mins, -16.0f, -16.0f, -24.0f);
        VectorSet(local_maxs,  16.0f,  16.0f,  32.0f);
        resolved = true;
    }

    if (!resolved) {
        return false;
    }

    ShadowFrontend_TransformEntityBounds(ent, local_mins, local_maxs,
                                         world_mins, world_maxs);
    *radius = ShadowFrontend_BoundsRadius(world_mins, world_maxs);
    return *radius > 0.0f;
}

static bool ShadowFrontend_RehashCasterMotion(shadow_frontend_state_t *state,
                                              uint32_t new_cap)
{
    if (!state || new_cap == 0 || (new_cap & (new_cap - 1u)) != 0) {
        return false;
    }
    shadow_caster_motion_entry_t *table = calloc(new_cap, sizeof(*table));
    if (!table) {
        return false;
    }

    uint32_t mask = new_cap - 1u;
    uint32_t kept = 0;
    if (state->caster_motion && state->caster_motion_capacity > 0) {
        for (uint32_t i = 0; i < state->caster_motion_capacity; i++) {
            const shadow_caster_motion_entry_t *src = &state->caster_motion[i];
            if (src->entity_id == 0) {
                continue;
            }
            if (state->current_time_sec - src->last_seen_time >
                SHADOW_CASTER_MOTION_PRUNE_SEC) {
                continue;
            }
            uint32_t slot = ShadowFrontend_HashU32(2166136261u, src->entity_id) & mask;
            while (table[slot].entity_id != 0) {
                slot = (slot + 1u) & mask;
            }
            table[slot] = *src;
            kept++;
        }
    }

    free(state->caster_motion);
    state->caster_motion = table;
    state->caster_motion_capacity = new_cap;
    state->caster_motion_count = kept;
    return true;
}

static void ShadowFrontend_TrackCasterMotion(shadow_frontend_state_t *state,
                                             const entity_t *ent,
                                             bool shadow_only,
                                             bool *out_dynamic,
                                             bool *out_animated)
{
    bool dynamic = !VectorCompare(ent->origin, ent->oldorigin) || shadow_only;
    bool animated = ent->frame != ent->oldframe;

    if (!state || ent->id == 0) {
        *out_dynamic = dynamic;
        *out_animated = animated;
        return;
    }

    uint32_t entity_id = (uint32_t)ent->id;
    if (!state->caster_motion || state->caster_motion_capacity == 0) {
        if (!ShadowFrontend_RehashCasterMotion(state, 256u)) {
            *out_dynamic = dynamic;
            *out_animated = animated;
            return;
        }
    } else if ((state->caster_motion_count + 1u) * 2u >
               state->caster_motion_capacity) {
        // First prune stale entries at the current capacity; grow only if live
        // entries still exceed 50% load factor.
        ShadowFrontend_RehashCasterMotion(state, state->caster_motion_capacity);
        if ((state->caster_motion_count + 1u) * 2u >
                state->caster_motion_capacity &&
            state->caster_motion_capacity < SHADOW_CASTER_MOTION_MAX_CAP) {
            ShadowFrontend_RehashCasterMotion(state,
                                              state->caster_motion_capacity * 2u);
        }
    }

    uint32_t mask = state->caster_motion_capacity - 1u;
    uint32_t slot = ShadowFrontend_HashU32(2166136261u, entity_id) & mask;
    shadow_caster_motion_entry_t *entry = NULL;
    for (uint32_t probe = 0; probe < state->caster_motion_capacity; probe++) {
        shadow_caster_motion_entry_t *cand = &state->caster_motion[slot];
        if (cand->entity_id == entity_id || cand->entity_id == 0) {
            entry = cand;
            break;
        }
        slot = (slot + 1u) & mask;
    }

    if (!entry) {
        *out_dynamic = dynamic;
        *out_animated = animated;
        return;
    }

    vec3_t safe_scale;
    for (int i = 0; i < 3; i++) {
        safe_scale[i] = isfinite(ent->scale[i]) ? ent->scale[i] : 0.0f;
    }
    float safe_backlerp = isfinite(ent->backlerp) ? ent->backlerp : 0.0f;

    if (entry->entity_id == 0) {
        entry->entity_id = entity_id;
        entry->dynamic_until_time = (dynamic || animated)
            ? (state->current_time_sec + SHADOW_CASTER_LIVE_WINDOW_SEC)
            : 0.0;
        state->caster_motion_count++;
    } else {
        bool pose_changed =
            entry->frame != ent->frame ||
            ((ent->frame != ent->oldframe || entry->frame != entry->oldframe) &&
             (entry->oldframe != ent->oldframe ||
              entry->backlerp != safe_backlerp));
        bool xform_changed =
            entry->model != ent->model ||
            !VectorCompare(entry->origin, ent->origin) ||
            !VectorCompare(entry->angles, ent->angles) ||
            !VectorCompare(entry->scale, safe_scale);

        if (pose_changed) {
            animated = true;
        }
        if (xform_changed || pose_changed || dynamic || animated) {
            entry->dynamic_until_time =
                state->current_time_sec + SHADOW_CASTER_LIVE_WINDOW_SEC;
        }
    }

    entry->last_seen_frame = state->frame_number;
    entry->last_seen_time = state->current_time_sec;
    entry->model = ent->model;
    entry->frame = ent->frame;
    entry->oldframe = ent->oldframe;
    entry->backlerp = safe_backlerp;
    VectorCopy(ent->origin, entry->origin);
    VectorCopy(ent->angles, entry->angles);
    VectorCopy(safe_scale, entry->scale);

    *out_dynamic = dynamic ||
        (entry->dynamic_until_time > state->current_time_sec);
    *out_animated = animated;
}

static uint64_t ShadowFrontend_HashCaster64(const shadow_caster_t *caster);
static bool ShadowFrontend_LightIntersectsCaster(const shadow_light_desc_t *light,
                                                 const shadow_caster_t *caster);

static void ShadowFrontend_CollectCasters(shadow_frontend_state_t *state,
                                          const refdef_t *fd,
                                          const bsp_t *bsp,
                                          const shadow_frontend_policy_t *policy,
                                          const shadow_backend_ops_t *backend)
{
    if (!fd || !fd->entities || fd->num_entities <= 0) {
        return;
    }
    if (state->selected_light_count <= 0 ||
        policy->cache_mode == SHADOW_CACHE_WORLD_ONLY) {
        return;
    }

    for (int i = 0; i < fd->num_entities && state->caster_count < SHADOW_FRONTEND_MAX_CASTERS; i++) {
        const entity_t *ent = &fd->entities[i];
        if (!ShadowFrontend_EntityCasts(ent, policy)) {
            continue;
        }
        if (ShadowFrontend_CheckModelExcludedCached(state, backend, ent, bsp, policy)) {
            state->stats.model_excluded_casters++;
            continue;
        }

        vec3_t bounds[2];
        float radius = 0.0f;
        if (!ShadowFrontend_ResolveCasterBounds(backend, ent, bsp,
                                                bounds[0], bounds[1], &radius)) {
            continue;
        }

        if (!ShadowFrontend_EnsureCasterCapacity(state, state->caster_count + 1)) {
            break;
        }

        int caster_idx = state->caster_count;
        shadow_caster_t *caster = &state->casters[caster_idx];
        memset(caster, 0, sizeof(*caster));
        caster->source_index = (uint32_t)i;
        caster->entity_id = ent->id
            ? (uint32_t)ent->id
            : (0x80000000u | (uint32_t)(i + 1));
        caster->model = ent->model;
        caster->flags = ent->flags;
        caster->entity = *ent;
        caster->entity.next = NULL;
        VectorCopy(ent->origin, caster->origin);
        VectorCopy(ent->oldorigin, caster->oldorigin);
        VectorAvg(bounds[0], bounds[1], caster->center);
        caster->shadow_only = (ent->flags & RF_CASTSHADOW) && (ent->flags & RF_VIEWERMODEL);
        ShadowFrontend_TrackCasterMotion(state, ent, caster->shadow_only,
                                         &caster->dynamic, &caster->animated);
        caster->owner_entity = ent->owner_entity;
        caster->radius = max(radius, 1.0f);
        VectorCopy(bounds[0], caster->bounds[0]);
        VectorCopy(bounds[1], caster->bounds[1]);
        caster->hash64 = ShadowFrontend_HashCaster64(caster);

        // Only traverse BSP leaves for caster clusters when at least one
        // selected non-sun light with a valid cluster mask intersects this caster.
        bool needs_clusters = false;
        if (bsp && bsp->nodes && state->visrow_bytes > 0) {
            for (int l = 0; l < state->selected_light_count; l++) {
                const shadow_light_desc_t *light =
                    &state->lights[state->selected_light_indices[l]];
                if (light->light_class != SHADOW_LIGHT_CLASS_SUN &&
                    light->influence_clusters_valid &&
                    ShadowFrontend_LightIntersectsCaster(light, caster)) {
                    needs_clusters = true;
                    break;
                }
            }
        }
        if (needs_clusters) {
            ShadowFrontend_CasterTouchedClusters(state, caster_idx, caster, bsp);
        }

        if (caster->dynamic || caster->animated) {
            state->stats.dynamic_casters++;
        }
        state->caster_count++;
    }

    state->stats.casters = state->caster_count;
}

static bool ShadowFrontend_BoundsSphereIntersectsCaster(const vec3_t center,
                                                        float radius,
                                                        const shadow_caster_t *caster)
{
    float dist2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (center[i] < caster->bounds[0][i]) {
            float d = caster->bounds[0][i] - center[i];
            dist2 += d * d;
        } else if (center[i] > caster->bounds[1][i]) {
            float d = center[i] - caster->bounds[1][i];
            dist2 += d * d;
        }
    }
    return dist2 <= radius * radius;
}

static bool ShadowFrontend_SphereIntersectsCaster(const shadow_light_desc_t *light,
                                                  const shadow_caster_t *caster)
{
    return ShadowFrontend_BoundsSphereIntersectsCaster(light->origin,
                                                       light->radius,
                                                       caster);
}

static bool ShadowFrontend_ConeIntersectsCaster(const shadow_light_desc_t *light,
                                                const shadow_caster_t *caster)
{
    if (!ShadowFrontend_BoundsSphereIntersectsCaster(light->influence_sphere,
                                                     max(light->influence_sphere[3], 1.0f),
                                                     caster)) {
        return false;
    }

    vec3_t to_caster;
    VectorSubtract(caster->center, light->origin, to_caster);
    float dist = VectorNormalize(to_caster);
    if (dist <= caster->radius) {
        return true;
    }

    // Exact cone-sphere angular test: cos(theta + alpha) = cos(theta)*cos(alpha)
    // - sin(theta)*sin(alpha), with a 5-degree guard covering the cone view's
    // maximum 4.5-degree softness/PCF guard band plus safety margin.
    float theta = min(max(light->cone_angle, 0.001f) + DEG2RAD(5.0f),
                      (float)M_PI * 0.5f);
    float sin_alpha = min(caster->radius / dist, 1.0f);
    float cos_alpha = sqrtf(max(0.0f, 1.0f - sin_alpha * sin_alpha));
    float cos_limit = cosf(theta) * cos_alpha - sinf(theta) * sin_alpha;
    return DotProduct(light->direction, to_caster) >= cos_limit;
}

static bool ShadowFrontend_LightTouchesCasterClusters(const shadow_frontend_state_t *state,
                                                      const bsp_t *bsp,
                                                      int light_slot,
                                                      const shadow_light_desc_t *light,
                                                      int caster_index,
                                                      const shadow_caster_t *caster)
{
    if (!bsp || !light || !caster ||
        light->light_class == SHADOW_LIGHT_CLASS_SUN ||
        !light->influence_clusters_valid ||
        !caster->touched_clusters_valid) {
        return true;
    }

    const uint8_t *light_vis = ShadowFrontend_LightVisRowConst(state, light_slot);
    const uint8_t *caster_vis = ShadowFrontend_CasterVisRowConst(state, caster_index);
    if (!light_vis || !caster_vis) {
        return true;
    }
    return ShadowFrontend_MaskOverlapBytes(light_vis, caster_vis, state->visrow_bytes);
}

static bool ShadowFrontend_LightIntersectsCaster(const shadow_light_desc_t *light,
                                                 const shadow_caster_t *caster)
{
    if (light->light_class == SHADOW_LIGHT_CLASS_SUN) {
        return true;
    }
    if (light->light_class == SHADOW_LIGHT_CLASS_CONE) {
        return ShadowFrontend_ConeIntersectsCaster(light, caster);
    }
    return ShadowFrontend_SphereIntersectsCaster(light, caster);
}

static bool ShadowFrontend_LightIgnoresOwnerCaster(const shadow_light_desc_t *light,
                                                   const shadow_caster_t *caster)
{
    if (!light->ignore_owner_casters || light->owner_entity <= 0 ||
        caster->owner_entity != light->owner_entity) {
        return false;
    }

    return caster->shadow_only || (caster->flags & RF_WEAPONMODEL);
}

static bool ShadowFrontend_ShadowVolumeTouchesCamera(
    const shadow_cam_frustum_t *cam,
    const shadow_light_desc_t *light,
    const shadow_caster_t *caster)
{
    if (!cam || !cam->valid || !light || !caster) {
        return true;
    }
    /* If caster itself touches camera frustum, it cannot be culled. */
    if (ShadowFrontend_CameraFrustumTouchesSphere(cam, caster->center, caster->radius)) {
        return true;
    }

    /* Extrude caster sphere along the light shadow ray to test whether its
     * projected shadow can enter the camera frustum. */
    vec3_t ray_dir;
    float extrude_len = 0.0f;
    if (light->light_class == SHADOW_LIGHT_CLASS_SUN) {
        VectorCopy(light->direction, ray_dir);
        extrude_len = min(light->radius, 2048.0f);
    } else {
        VectorSubtract(caster->center, light->origin, ray_dir);
        float dist = VectorNormalize(ray_dir);
        if (dist <= caster->radius + 1.0f) {
            return true;
        }
        extrude_len = max(light->radius - dist, 0.0f);
    }
    if (extrude_len <= 1.0f) {
        return false;
    }

    /* Capsule approximation: test endpoints + midpoint sphere along shadow sweep */
    vec3_t far_pt, mid_pt;
    VectorMA(caster->center, extrude_len, ray_dir, far_pt);
    VectorAvg(caster->center, far_pt, mid_pt);
    float sweep_radius = caster->radius + extrude_len * 0.5f;
    if (!ShadowFrontend_CameraFrustumTouchesSphere(cam, mid_pt, sweep_radius)) {
        return false;
    }
    /* Finer 3-sphere check along extruded shadow shaft */
    float seg_r = caster->radius * 1.5f + extrude_len * 0.25f;
    vec3_t q1, q3;
    VectorMA(caster->center, extrude_len * 0.25f, ray_dir, q1);
    VectorMA(caster->center, extrude_len * 0.75f, ray_dir, q3);
    return ShadowFrontend_CameraFrustumTouchesSphere(cam, q1, seg_r) ||
           ShadowFrontend_CameraFrustumTouchesSphere(cam, q3, seg_r) ||
           ShadowFrontend_CameraFrustumTouchesSphere(cam, far_pt, caster->radius * 2.0f);
}

static int ShadowFrontend_CollectLightCasters(shadow_frontend_state_t *state,
                                              const bsp_t *bsp,
                                              const shadow_frontend_policy_t *policy,
                                              const shadow_cam_frustum_t *cam,
                                              int light_slot,
                                              const shadow_light_desc_t *light,
                                              int *out_indices,
                                              int max_indices)
{
    int count = 0;
    for (int i = 0; i < state->caster_count && count < max_indices; i++) {
        const shadow_caster_t *caster = &state->casters[i];

        if (ShadowFrontend_LightIgnoresOwnerCaster(light, caster)) {
            state->stats.owner_excluded_casters++;
            continue;
        }

        state->stats.overlap_checks++;
        if (!ShadowFrontend_LightIntersectsCaster(light, caster)) {
            continue;
        }

        if (policy && policy->offscreen_cull && cam && cam->valid &&
            (caster->animated || caster->dynamic) &&
            !ShadowFrontend_ShadowVolumeTouchesCamera(cam, light, caster)) {
            state->stats.offscreen_shadow_vol_culled++;
            continue;
        }

        if (!ShadowFrontend_LightTouchesCasterClusters(state, bsp, light_slot,
                                                       light, i, caster)) {
            continue;
        }

        out_indices[count++] = i;
    }
    return count;
}

static uint64_t ShadowFrontend_HashCaster64(const shadow_caster_t *caster)
{
    uint64_t h = 14695981039346656037ULL;
    h = ShadowFrontend_Hash64U32(h, caster->entity_id);
    h = ShadowFrontend_Hash64U32(h, (uint32_t)caster->model);
    h = ShadowFrontend_Hash64U32(h, (uint32_t)caster->flags);
    h = ShadowFrontend_Hash64U32(h, (uint32_t)(caster->flags >> 32));
    h = ShadowFrontend_Hash64U32(h, caster->dynamic ? 1u : 0u);
    h = ShadowFrontend_Hash64U32(h, caster->animated ? 1u : 0u);
    h = ShadowFrontend_Hash64U32(h, caster->shadow_only ? 1u : 0u);
    h = ShadowFrontend_Hash64U32(h, (uint32_t)caster->owner_entity);
    h = ShadowFrontend_Hash64U32(h, caster->entity.frame);
    if (caster->entity.frame != caster->entity.oldframe) {
        h = ShadowFrontend_Hash64U32(h, caster->entity.oldframe);
        h = ShadowFrontend_Hash64FloatBits(h, caster->entity.backlerp);
    }
    h = ShadowFrontend_Hash64U32(h, (uint32_t)caster->entity.skinnum);
    for (int j = 0; j < 3; j++) {
        h = ShadowFrontend_Hash64FloatBits(h, caster->entity.origin[j]);
        h = ShadowFrontend_Hash64FloatBits(h, caster->entity.oldorigin[j]);
        h = ShadowFrontend_Hash64FloatBits(h, caster->entity.angles[j]);
        h = ShadowFrontend_Hash64FloatBits(h, caster->entity.scale[j]);
        h = ShadowFrontend_Hash64FloatBits(h, caster->bounds[0][j]);
        h = ShadowFrontend_Hash64FloatBits(h, caster->bounds[1][j]);
    }
    return ShadowFrontend_Mix64(h);
}

static uint64_t ShadowFrontend_CombineOrderIndependentHash(uint64_t acc_xor,
                                                           uint64_t acc_sum,
                                                           uint32_t count)
{
    if (count == 0) {
        return 0;
    }
    uint64_t combined = ShadowFrontend_Mix64(acc_xor ^ (uint64_t)count * 0x9e3779b97f4a7c15ULL) ^
                        ShadowFrontend_Mix64(acc_sum + 0x517cc1b727220a95ULL);
    return combined ? combined : 1ULL;
}

static shadow_storage_family_t ShadowFrontend_StorageForFilter(shadow_filter_family_t filter)
{
    return (filter == SHADOW_FILTER_VSM || filter == SHADOW_FILTER_EVSM)
        ? SHADOW_STORAGE_MOMENT
        : SHADOW_STORAGE_DEPTH_COMPARE;
}

static uint32_t ShadowFrontend_ProjectionHash(const shadow_light_desc_t *light,
                                              float key_radius,
                                              float key_cone_angle,
                                              int resolution,
                                              shadow_filter_family_t filter,
                                              shadow_view_type_t view_type,
                                              const shadow_frontend_policy_t *policy)
{
    uint32_t hash = 2166136261u;
    if (light->source_shadow != DL_SHADOW_DYNAMIC &&
        view_type != SHADOW_VIEW_SUN_CASCADE) {
        hash = ShadowFrontend_HashFloatQ(hash, key_radius, 8.0f);
        hash = ShadowFrontend_HashFloatQ(hash, key_cone_angle, 4096.0f);
    }
    hash = ShadowFrontend_HashU32(hash, (uint32_t)resolution);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)filter);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)light->light_class);

    // Depth bias and backface cull mode are baked into the cached page during
    // rasterization, so live policy changes must invalidate prior cached depth.
    hash = ShadowFrontend_HashFloatQ(hash, policy->slope_bias, 65536.0f);
    hash = ShadowFrontend_HashFloatQ(hash, policy->bias_scale, 65536.0f);
    hash = ShadowFrontend_HashU32(hash, (uint32_t)policy->cull_mode);

    // Point and cone views widen their projection according to the filter
    // footprint so PCF taps stay inside the page instead of clamping at edges.
    if (view_type == SHADOW_VIEW_POINT_FACE || view_type == SHADOW_VIEW_CONE) {
        hash = ShadowFrontend_HashFloatQ(hash, policy->softness, 65536.0f);
    }
    if (view_type == SHADOW_VIEW_POINT_FACE) {
        hash = ShadowFrontend_HashU32(hash, policy->dual_cube ? 1u : 0u);
    }
    return hash;
}

static void ShadowFrontend_FillCacheKey(shadow_cache_key_t *key,
                                        const shadow_frontend_state_t *state,
                                        const shadow_light_desc_t *light,
                                        const vec3_t key_origin,
                                        float key_radius,
                                        float key_cone_angle,
                                        shadow_view_type_t view_type,
                                        int face,
                                        int cascade,
                                        int resolution,
                                        shadow_filter_family_t filter,
                                        shadow_storage_family_t storage,
                                        const shadow_frontend_policy_t *policy,
                                        const vec3_t direction)
{
    memset(key, 0, sizeof(*key));
    key->owner_id = light->owner_id;
    key->world_revision = state->world_revision;
    key->projection_hash = ShadowFrontend_ProjectionHash(
        light, key_radius, key_cone_angle, resolution, filter, view_type, policy);
    if (light->source_shadow == DL_SHADOW_DYNAMIC ||
        view_type == SHADOW_VIEW_SUN_CASCADE) {
        // Dynamic effect lights and camera-following sun cascades stay in a
        // stable resident page slot; exact view transform/projection changes
        // still dirty the page via view->content_hash without churning
        // page generations or evicting slots.
        for (int i = 0; i < 3; i++) {
            key->origin_q[i] = 0;
            key->direction_q[i] = 0;
        }
    } else {
        for (int i = 0; i < 3; i++) {
            key->origin_q[i] = ShadowFrontend_Quantize(key_origin[i], 8.0f);
            key->direction_q[i] = ShadowFrontend_Quantize(direction[i], 32767.0f);
        }
    }
    key->resolution = (uint16_t)resolution;
    key->view_type = (uint8_t)view_type;
    key->face = (int8_t)face;
    key->cascade = (int8_t)cascade;
    key->filter_family = (uint8_t)filter;
    key->storage_family = (uint8_t)storage;
}

// Page residency deliberately stays stable for dynamic-effect sources so a
// moving light cannot churn array slots.  A resident page still needs to be
// re-rendered whenever its actual projection changes, however.  Hash the
// complete CPU view contract bit-for-bit rather than treating the broad
// "dynamic" category as permanently dirty.  That preserves correctness for
// sub-texel motion while allowing genuinely unchanged pages to be reused.
static uint32_t ShadowFrontend_ViewContentHash(const shadow_view_desc_t *view)
{
    uint32_t hash = 2166136261u;
    if (!view) {
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        hash = ShadowFrontend_HashFloatBits(hash, view->origin[i]);
        for (int j = 0; j < 3; j++) {
            hash = ShadowFrontend_HashFloatBits(hash, view->axis[i][j]);
        }
    }
    hash = ShadowFrontend_HashFloatBits(hash, view->fov_x);
    hash = ShadowFrontend_HashFloatBits(hash, view->fov_y);
    hash = ShadowFrontend_HashFloatBits(hash, view->ortho_size);
    hash = ShadowFrontend_HashFloatBits(hash, view->near_z);
    hash = ShadowFrontend_HashFloatBits(hash, view->far_z);
    return hash ? hash : 1u;
}

static bool ShadowFrontend_CacheKeyEqual(const shadow_cache_key_t *a,
                                         const shadow_cache_key_t *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

static int ShadowFrontend_FindResident(const shadow_frontend_state_t *state,
                                       const shadow_cache_key_t *key,
                                       const shadow_frontend_policy_t *policy,
                                       const shadow_backend_ops_t *backend)
{
    int local_limit = ShadowFrontend_LocalPageBudget(policy, backend);
    int max_pages = (backend && backend->max_pages > 0)
        ? min(backend->max_pages, SHADOW_FRONTEND_MAX_RESIDENT_PAGES)
        : SHADOW_FRONTEND_MAX_RESIDENT_PAGES;

    if (key && key->view_type == SHADOW_VIEW_SUN_CASCADE) {
        int slot = local_limit + max((int)key->cascade, 0);
        if (slot >= 0 && slot < max_pages && state->resident[slot].valid &&
            ShadowFrontend_CacheKeyEqual(&state->resident[slot].key, key)) {
            return slot;
        }
        return -1;
    }

    int limit = min(local_limit, max_pages);
    for (int i = 0; i < limit; i++) {
        if (state->resident[i].valid &&
            ShadowFrontend_CacheKeyEqual(&state->resident[i].key, key)) {
            return i;
        }
    }
    return -1;
}

static int ShadowFrontend_AllocResident(shadow_frontend_state_t *state,
                                        const shadow_cache_key_t *key,
                                        const shadow_frontend_policy_t *policy,
                                        const shadow_backend_ops_t *backend,
                                        uint32_t *dirty_reasons)
{
    int local_limit = ShadowFrontend_LocalPageBudget(policy, backend);
    int max_pages = (backend && backend->max_pages > 0)
        ? min(backend->max_pages, SHADOW_FRONTEND_MAX_RESIDENT_PAGES)
        : SHADOW_FRONTEND_MAX_RESIDENT_PAGES;

    if (key && key->view_type == SHADOW_VIEW_SUN_CASCADE) {
        // Deterministically map cascade k -> local_limit + k so receiver
        // shaders sampling (sun_first_page + cascade) always visit cascades
        // in strict near-to-far order even after r_shadow_sun_cascades changes.
        int slot = Q_clip(local_limit + max((int)key->cascade, 0),
                          0, max(0, max_pages - 1));
        bool was_valid = state->resident[slot].valid;
        state->resident[slot].valid = true;
        state->resident[slot].key = *key;
        state->resident[slot].page.index = (uint32_t)slot;
        state->resident[slot].page.generation = state->next_page_generation++;
        state->resident[slot].dirty_reasons = was_valid
            ? SHADOW_DIRTY_EVICTION
            : SHADOW_DIRTY_NEW_PAGE;
        state->resident[slot].caster_hash = 0;
        state->resident[slot].static_caster_hash = 0;
        state->resident[slot].dynamic_caster_hash = 0;
        state->resident[slot].content_hash = 0;
        state->resident[slot].has_static_layer = false;
        state->resident[slot].consecutive_light_moves = 0;
        if (was_valid) {
            state->stats.evictions++;
            *dirty_reasons |= SHADOW_DIRTY_EVICTION;
        } else {
            *dirty_reasons |= SHADOW_DIRTY_NEW_PAGE;
        }
        return slot;
    }

    int first = 0;
    int limit = min(local_limit, max_pages);
    first = Q_clip(first, 0, max(0, max_pages - 1));
    limit = Q_clip(limit, first + 1, max(first + 1, max_pages));

    for (int i = first; i < limit; i++) {
        if (!state->resident[i].valid) {
            state->resident[i].valid = true;
            state->resident[i].key = *key;
            state->resident[i].page.index = (uint32_t)i;
            state->resident[i].page.generation = state->next_page_generation++;
            state->resident[i].dirty_reasons = SHADOW_DIRTY_NEW_PAGE;
            state->resident[i].caster_hash = 0;
            state->resident[i].static_caster_hash = 0;
            state->resident[i].dynamic_caster_hash = 0;
            state->resident[i].content_hash = 0;
            state->resident[i].has_static_layer = false;
            state->resident[i].consecutive_light_moves = 0;
            *dirty_reasons |= SHADOW_DIRTY_NEW_PAGE;
            return i;
        }
    }

    /* Framerate-independent residency window: prefer evicting slots idle longer
     * than policy->residency_sec before touching warm static caches. */
    const double residency_sec = policy ? max((double)policy->residency_sec, 0.1) : SHADOW_RESIDENCY_DEFAULT_SEC;
    int victim = -1;
    double oldest_expired_time = DBL_MAX;
    int fallback_victim = first;
    for (int i = first; i < limit; i++) {
        double age = state->current_time_sec - state->resident[i].last_used_time;
        if (age >= residency_sec && state->resident[i].last_used_time < oldest_expired_time) {
            oldest_expired_time = state->resident[i].last_used_time;
            victim = i;
        }
        if (state->resident[i].last_used_time < state->resident[fallback_victim].last_used_time ||
            (state->resident[i].last_used_time == state->resident[fallback_victim].last_used_time &&
             state->resident[i].last_used_frame < state->resident[fallback_victim].last_used_frame)) {
            fallback_victim = i;
        }
    }
    if (victim < 0) {
        victim = fallback_victim;
    }

    state->resident[victim].valid = true;
    state->resident[victim].key = *key;
    state->resident[victim].page.index = (uint32_t)victim;
    state->resident[victim].page.generation = state->next_page_generation++;
    state->resident[victim].dirty_reasons = SHADOW_DIRTY_EVICTION;
    state->resident[victim].caster_hash = 0;
    state->resident[victim].static_caster_hash = 0;
    state->resident[victim].dynamic_caster_hash = 0;
    state->resident[victim].content_hash = 0;
    state->resident[victim].has_static_layer = false;
    state->resident[victim].consecutive_light_moves = 0;
    state->stats.evictions++;
    *dirty_reasons |= SHADOW_DIRTY_EVICTION;
    return victim;
}

float ShadowFrontend_SnapLogLadder8(float radius)
{
    if (!isfinite(radius) || radius <= 1.0f) {
        return 1.0f;
    }
    /* 8-step-per-doubling logarithmic ladder keeps near-cascade ortho size
     * strictly invariant to camera turns and subtle aspect/FOV jitter. */
    float steps = ceilf(log2f(radius) * 8.0f);
    return exp2f(steps * 0.125f);
}

int ShadowFrontend_ClipFrustumToSourcePlane(const vec3_t corners[8],
                                            const vec3_t source_origin,
                                            const vec3_t light_dir,
                                            float light_near_w,
                                            vec3_t out_pts[32])
{
    if (!corners || !source_origin || !light_dir || !out_pts) {
        return 0;
    }

    /* 12 undirected edges of the 8-corner frustum slice (0..3 near, 4..7 far).
     * Clip against the light-space source plane:
     *   w(p) = dot(p - source_origin, light_dir) >= light_near_w
     * eliminating upward-look cascade collapse (mixed-w-signs). */
    static const int edges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7},
    };

    float w[8];
    int out_count = 0;
    for (int i = 0; i < 8; ++i) {
        vec3_t d;
        VectorSubtract(corners[i], source_origin, d);
        w[i] = DotProduct(d, light_dir);
        if (w[i] >= light_near_w && out_count < 32) {
            VectorCopy(corners[i], out_pts[out_count]);
            out_count++;
        }
    }

    for (int e = 0; e < 12 && out_count < 32; ++e) {
        int a = edges[e][0];
        int b = edges[e][1];
        bool in_a = (w[a] >= light_near_w);
        bool in_b = (w[b] >= light_near_w);
        if (in_a == in_b) {
            continue;
        }
        float denom = w[b] - w[a];
        float t = (fabsf(denom) > 1e-6f)
            ? Q_clipf((light_near_w - w[a]) / denom, 0.0f, 1.0f)
            : 0.5f;
        LerpVector(corners[a], corners[b], t, out_pts[out_count]);
        out_count++;
    }

    /* Safety fallback if entire slice lies behind source plane */
    if (out_count == 0) {
        for (int i = 0; i < 8; ++i) {
            VectorCopy(corners[i], out_pts[out_count]);
            out_count++;
        }
    }
    return out_count;
}

static float ShadowFrontend_SunSplitDistance(float near_dist,
                                             float far_dist,
                                             float p)
{
    p = Q_clipf(p, 0.0f, 1.0f);
    near_dist = max(near_dist, 1.0f);
    far_dist = max(far_dist, near_dist + 1.0f);

    // Practical Split Scheme (PSSM, lambda = 0.75) concentrates texel density
    // in near-field Cascade 0 while smoothly covering far cascades out to far_dist.
    float uniform_split = near_dist + (far_dist - near_dist) * p;
    float log_split = near_dist * powf(far_dist / near_dist, p);
    return uniform_split * 0.25f + log_split * 0.75f;
}

static void ShadowFrontend_FitSunCascade(shadow_view_desc_t *view,
                                         const refdef_t *fd,
                                         const bsp_t *world_bsp,
                                         const shadow_frontend_policy_t *policy,
                                         const vec3_t axis[3])
{
    if (!view || !fd || !policy) {
        return;
    }

    int cascade_count = max(policy->sun_cascades, 1);
    int cascade = (int)Q_clipf((float)view->cascade, 0.0f,
                               (float)cascade_count - 1.0f);
    view->is_far_cascade = false;
    view->far_hold_margin = 0.0f;

    /* Crop-texel guard band sized strictly in this cascade's own texels */
    const float filter_texels = (view->filter_family == SHADOW_FILTER_PCSS)
        ? (3.5f * max(policy->softness, 0.5f))
        : (1.6f * max(policy->softness, 0.5f));
    const float guard_texels = filter_texels + 0.75f + min(policy->normal_offset, 2.0f);

    /* Compute world BSP bounds in light space once so every cascade pulls its
     * up-sun plane past the highest roof/tower and never bloats beyond the map. */
    bool has_world_bounds = false;
    vec3_t world_center = { 0.0f, 0.0f, 0.0f };
    vec3_t world_extents = { 0.0f, 0.0f, 0.0f };
    float world_uv_radius = max(policy->sun_size * 0.5f, 1024.0f);
    float world_up_dot = 0.0f;
    float world_down_dot = 0.0f;
    if (world_bsp && world_bsp->nodes && world_bsp->numnodes > 0) {
        vec3_t mins, maxs;
        VectorCopy(world_bsp->nodes[0].mins, mins);
        VectorCopy(world_bsp->nodes[0].maxs, maxs);
        if (isfinite(mins[0]) && isfinite(maxs[0]) && maxs[0] > mins[0] &&
            isfinite(mins[1]) && isfinite(maxs[1]) && maxs[1] > mins[1] &&
            isfinite(mins[2]) && isfinite(maxs[2]) && maxs[2] > mins[2]) {
            has_world_bounds = true;
            VectorAvg(mins, maxs, world_center);
            world_extents[0] = (maxs[0] - mins[0]) * 0.5f;
            world_extents[1] = (maxs[1] - mins[1]) * 0.5f;
            world_extents[2] = (maxs[2] - mins[2]) * 0.5f;
            float half_u = ShadowFrontend_BoxExtentOnAxis(world_extents, axis[1]);
            float half_v = ShadowFrontend_BoxExtentOnAxis(world_extents, axis[2]);
            world_uv_radius = max(max(half_u, half_v), 256.0f);
            float fwd_center = DotProduct(world_center, axis[0]);
            float fwd_ext = ShadowFrontend_BoxExtentOnAxis(world_extents, axis[0]);
            /* axis[0] = sun_dir (downward): min dot = highest up-sun roof,
             * max dot = deepest down-sun floor. */
            world_up_dot = fwd_center - fwd_ext;
            world_down_dot = fwd_center + fwd_ext;
        }
    }

    /* Cached whole-light far cascade: final slot covers static whole-map /
     * coarse-grid bounds so static far scenery reuses cached depth across frames
     * with a per-pixel 5% crop hold fade from the previous cascade. */
    const bool use_far_map = policy->csm_far_map && cascade_count >= 2 &&
                             cascade == cascade_count - 1;
    if (use_far_map) {
        vec3_t far_center;
        VectorCopy(world_center, far_center);
        float far_radius = world_uv_radius;
        const float max_far_rad = max(policy->sun_distance, policy->sun_size * 0.5f);
        if (far_radius > max_far_rad) {
            /* Very large outdoor map: anchor far map to quantized 512u grid cells
             * around camera so it still stays static across normal movement. */
            for (int a = 0; a < 3; ++a) {
                far_center[a] = floorf(fd->vieworg[a] / 512.0f + 0.5f) * 512.0f;
            }
            far_radius = max_far_rad;
        }

        float snapped_r = ShadowFrontend_SnapLogLadder8(far_radius);
        int res = max(view->resolution, 64);
        float guard_scale = 1.0f + (2.0f * guard_texels) / (float)res;
        float ortho_size = max(snapped_r * 2.0f * guard_scale, 256.0f);

        float c_dot = DotProduct(far_center, axis[0]);
        float down_dot = c_dot + snapped_r + 256.0f;
        float up_dot = c_dot - snapped_r - 256.0f;
        if (has_world_bounds) {
            down_dot = world_down_dot + 128.0f;
            up_dot = world_up_dot - 128.0f;
        }

        vec3_t origin;
        VectorMA(far_center, down_dot - c_dot, axis[0], origin);
        float texel = ortho_size / (float)res;
        float depth_snap = 16.0f;
        if (texel > 0.0f) {
            float side = DotProduct(origin, axis[1]);
            float up = DotProduct(origin, axis[2]);
            float fwd = DotProduct(origin, axis[0]);
            depth_snap = min(texel, 32.0f);
            VectorMA(origin, floorf(side / texel + 0.5f) * texel - side, axis[1], origin);
            VectorMA(origin, floorf(up / texel + 0.5f) * texel - up, axis[2], origin);
            VectorMA(origin, floorf(fwd / depth_snap + 0.5f) * depth_snap - fwd, axis[0], origin);
        }

        VectorCopy(origin, view->origin);
        view->ortho_size = ortho_size;
        view->near_z = 0.0f;
        view->far_z = max((down_dot - up_dot) + depth_snap * 2.0f, 512.0f);
        view->is_far_cascade = true;
        view->far_hold_margin = SHADOW_CSM_FAR_HOLD_MARGIN;
        return;
    }

    vec3_t view_axis[3];
    AnglesToAxis(fd->viewangles, view_axis);
    float tan_x = tanf(DEG2RAD(max(fd->fov_x, 1.0f)) * 0.5f);
    float tan_y = tanf(DEG2RAD(max(fd->fov_y, 1.0f)) * 0.5f);
    int res = max(view->resolution, 64);
    float guard_scale = 1.0f + (2.0f * guard_texels) / (float)res;

    int fitted_count = (policy->csm_far_map && cascade_count >= 2)
        ? (cascade_count - 1)
        : cascade_count;
    float near_dist = 4.0f;
    float far_dist = max(policy->sun_distance * (fitted_count < cascade_count ? 0.55f : 1.0f),
                         near_dist + 64.0f);
    if (has_world_bounds && fitted_count < cascade_count) {
        /* Never let fitted cascades bloat coarser than the whole-map far
         * cascade: size fitted far_dist proportionally to the map's light-space
         * footprint so Cascade 0..N-2 stay strictly sharper than Cascade N-1. */
        float max_far_ortho = min(world_uv_radius, max(policy->sun_distance, policy->sun_size * 0.5f)) *
                              2.0f * guard_scale;
        float frustum_rad_per_dist = sqrtf(0.25f + tan_x * tan_x + tan_y * tan_y);
        float map_fitted_far = max((max_far_ortho * 0.78f) / max(2.0f * frustum_rad_per_dist, 1.0f),
                                   384.0f);
        far_dist = min(far_dist, map_fitted_far);
    }

    float split_near = min(14.0f, far_dist * 0.25f);
    float split0 = cascade == 0
        ? near_dist
        : ShadowFrontend_SunSplitDistance(split_near, far_dist,
                                          (float)cascade / (float)fitted_count);
    float split1 = (cascade + 1 >= fitted_count)
        ? far_dist
        : ShadowFrontend_SunSplitDistance(split_near, far_dist,
                                          (float)(cascade + 1) / (float)fitted_count);

    /* Build 8 world-space frustum slice corners */
    vec3_t corners[8];
    const float dists[2] = { split0, split1 };
    for (int d = 0; d < 2; ++d) {
        float dist = dists[d];
        float hx = dist * tan_x;
        float hy = dist * tan_y;
        vec3_t c;
        VectorMA(fd->vieworg, dist, view_axis[0], c);
        static const float sx[4] = { -1.0f,  1.0f,  1.0f, -1.0f };
        static const float sy[4] = { -1.0f, -1.0f,  1.0f,  1.0f };
        for (int k = 0; k < 4; ++k) {
            vec3_t pt;
            VectorMA(c, sx[k] * hx, view_axis[1], pt);
            VectorMA(pt, sy[k] * hy, view_axis[2], pt);
            VectorCopy(pt, corners[d * 4 + k]);
        }
    }

    /* Source-plane frustum clipping prevents mixed-w-signs collapse when
     * looking up toward or directly along the sun vector. */
    vec3_t source_origin;
    VectorMA(fd->vieworg, -policy->sun_distance, axis[0], source_origin);
    vec3_t clipped[32];
    int clipped_count = ShadowFrontend_ClipFrustumToSourcePlane(
        corners, source_origin, axis[0], 1.0f, clipped);

    vec3_t center;
    float ortho_size;
    float recv_half_depth;

    if (cascade < policy->csm_stable_cascades) {
        /* Turn-steady sphere-fitted near cascades snapped on an 8-step/doubling
         * logarithmic ladder eliminate rotational shadow swimming. */
        float mid_dist = 0.5f * (split0 + split1);
        float half_len = 0.5f * (split1 - split0);
        float far_hx = split1 * tan_x;
        float far_hy = split1 * tan_y;
        float sphere_radius = sqrtf(half_len * half_len +
                                    far_hx * far_hx +
                                    far_hy * far_hy);
        VectorMA(fd->vieworg, mid_dist, view_axis[0], center);

        float snapped_r = ShadowFrontend_SnapLogLadder8(max(sphere_radius, 32.0f));
        ortho_size = max(snapped_r * 2.0f * guard_scale, 128.0f);
        recv_half_depth = snapped_r;
    } else {
        /* Tight source-plane-clipped AABB bounds for mid/far fitted cascades */
        float min_u = FLT_MAX, max_u = -FLT_MAX;
        float min_v = FLT_MAX, max_v = -FLT_MAX;
        float min_w = FLT_MAX, max_w = -FLT_MAX;
        for (int i = 0; i < clipped_count; ++i) {
            float u = DotProduct(clipped[i], axis[1]);
            float v = DotProduct(clipped[i], axis[2]);
            float w = DotProduct(clipped[i], axis[0]);
            if (u < min_u) min_u = u;
            if (u > max_u) max_u = u;
            if (v < min_v) min_v = v;
            if (v > max_v) max_v = v;
            if (w < min_w) min_w = w;
            if (w > max_w) max_w = w;
        }
        float mid_u = 0.5f * (min_u + max_u);
        float mid_v = 0.5f * (min_v + max_v);
        float mid_w = 0.5f * (min_w + max_w);
        VectorScale(axis[1], mid_u, center);
        VectorMA(center, mid_v, axis[2], center);
        VectorMA(center, mid_w, axis[0], center);

        float extent_uv = max(max_u - min_u, max_v - min_v);
        ortho_size = max(extent_uv * guard_scale, 128.0f);
        recv_half_depth = max(0.5f * (max_w - min_w), 64.0f);
    }

    if (policy->sun_size > 0.0f) {
        float split_frac = Q_clipf(split1 / max(policy->sun_distance, 1.0f), 0.0f, 1.0f);
        float policy_min_size = policy->sun_size * split_frac * 0.5f;
        ortho_size = max(ortho_size, policy_min_size);
    }

    /* Pull the up-sun near plane past the entire map's up-sun extent so tall
     * roofs, arches, and towers above the cascade never clip and leak sun. */
    float c_dot = DotProduct(center, axis[0]);
    float down_offset;
    float depth_span;
    if (has_world_bounds) {
        float down_dot = max(min(c_dot + recv_half_depth + 64.0f,
                                 world_down_dot + 128.0f),
                             c_dot + 64.0f);
        float up_dot = min(c_dot - recv_half_depth - 64.0f,
                           world_up_dot - 128.0f);
        float max_span = max(policy->sun_distance * 2.0f, 4096.0f);
        depth_span = min(down_dot - up_dot, max_span);
        down_offset = down_dot - c_dot;
    } else {
        float depth_radius = ceilf((recv_half_depth + 512.0f) * 0.0625f) * 16.0f;
        depth_radius = Q_clipf(depth_radius, 128.0f, policy->sun_distance);
        down_offset = depth_radius;
        depth_span = depth_radius * 2.0f;
    }

    vec3_t origin;
    VectorMA(center, down_offset, axis[0], origin);

    float texel = ortho_size / (float)res;
    float depth_snap = 0.0f;
    if (texel > 0.0f) {
        float side = DotProduct(origin, axis[1]);
        float up = DotProduct(origin, axis[2]);
        float fwd = DotProduct(origin, axis[0]);
        depth_snap = min(texel, 32.0f);
        float snapped_side = floorf(side / texel + 0.5f) * texel;
        float snapped_up = floorf(up / texel + 0.5f) * texel;
        float snapped_fwd = floorf(fwd / depth_snap + 0.5f) * depth_snap;
        VectorMA(origin, snapped_side - side, axis[1], origin);
        VectorMA(origin, snapped_up - up, axis[2], origin);
        VectorMA(origin, snapped_fwd - fwd, axis[0], origin);
    }

    VectorCopy(origin, view->origin);
    view->ortho_size = ortho_size;
    view->near_z = 0.0f;
    view->far_z = max(depth_span + (has_world_bounds ? depth_snap * 2.0f : 0.0f), 256.0f);
}

void ShadowFrontend_PlanTileAtlasBudget(int *resolutions,
                                        const bool *is_sun,
                                        int view_count,
                                        int min_resolution,
                                        uint64_t budget_texels,
                                        int *out_halves,
                                        int *out_handbacks,
                                        uint64_t *out_used_texels)
{
    if (out_halves) *out_halves = 0;
    if (out_handbacks) *out_handbacks = 0;
    if (out_used_texels) *out_used_texels = 0;
    if (!resolutions || view_count <= 0) {
        return;
    }

    int orig_res[SHADOW_FRONTEND_MAX_VIEWS];
    int count = min(view_count, SHADOW_FRONTEND_MAX_VIEWS);
    uint64_t used = 0;
    for (int i = 0; i < count; ++i) {
        orig_res[i] = max(resolutions[i], min_resolution);
        resolutions[i] = orig_res[i];
        used += (uint64_t)resolutions[i] * (uint64_t)resolutions[i];
    }

    if (budget_texels == 0 || used <= budget_texels) {
        if (out_used_texels) *out_used_texels = used;
        return;
    }

    int halves = 0;
    int handbacks = 0;
    min_resolution = max(min_resolution, 64);

    /* Phase 1: Fit into texel budget by halving largest tiles (preferring
     * non-sun tiles first, then sun cascades if still over budget). */
    while (used > budget_texels) {
        int best = -1;
        for (int pass = 0; pass < 2 && best < 0; ++pass) {
            for (int i = 0; i < count; ++i) {
                bool sun = is_sun && is_sun[i];
                if ((pass == 0 && sun) || (pass == 1 && !sun)) {
                    continue;
                }
                if (resolutions[i] > min_resolution) {
                    if (best < 0 || resolutions[i] > resolutions[best]) {
                        best = i;
                    }
                }
            }
        }
        if (best < 0) {
            break;
        }
        uint64_t old_area = (uint64_t)resolutions[best] * (uint64_t)resolutions[best];
        resolutions[best] = max(resolutions[best] >> 1, min_resolution);
        uint64_t new_area = (uint64_t)resolutions[best] * (uint64_t)resolutions[best];
        used -= (old_area - new_area);
        halves++;
    }

    /* Phase 2: Largest-first tile hand-back: whenever a large tile (such as a
     * sun cascade) halved and left slack in the atlas, immediately hand back
     * freed tile budget largest-first to halved views that now fit! */
    for (;;) {
        int best = -1;
        uint64_t best_delta = 0;
        for (int i = 0; i < count; ++i) {
            if (resolutions[i] >= orig_res[i]) {
                continue;
            }
            int next_r = min(resolutions[i] << 1, orig_res[i]);
            uint64_t old_area = (uint64_t)resolutions[i] * (uint64_t)resolutions[i];
            uint64_t new_area = (uint64_t)next_r * (uint64_t)next_r;
            uint64_t delta = new_area - old_area;
            if (used + delta <= budget_texels) {
                if (best < 0 || delta > best_delta) {
                    best = i;
                    best_delta = delta;
                }
            }
        }
        if (best < 0) {
            break;
        }
        resolutions[best] = min(resolutions[best] << 1, orig_res[best]);
        used += best_delta;
        handbacks++;
    }

    if (out_halves) *out_halves = halves;
    if (out_handbacks) *out_handbacks = handbacks;
    if (out_used_texels) *out_used_texels = used;
}

static float ShadowFrontend_CubeFaceGuardDeg(int resolution,
                                             shadow_filter_family_t filter_family,
                                             float softness)
{
    float texel_deg = 90.0f / (float)max(resolution, 64);
    float s = Q_clipf(softness, 0.25f, 4.0f);
    if (filter_family == SHADOW_FILTER_PCSS) {
        return Q_clipf(texel_deg * (4.5f * s + 4.0f), 1.0f, 7.5f);
    }
    return Q_clipf(texel_deg * (2.2f * s + 2.0f), 0.5f, 4.5f);
}

static void ShadowFrontend_AssignPage(shadow_frontend_state_t *state,
                                      shadow_view_desc_t *view,
                                      bool has_animated_caster,
                                      const shadow_frontend_policy_t *policy,
                                      const shadow_backend_ops_t *backend)
{
    int resident = ShadowFrontend_FindResident(state, &view->cache_key,
                                               policy, backend);
    if (resident < 0) {
        resident = ShadowFrontend_AllocResident(state, &view->cache_key, policy,
                                                backend, &view->dirty_reasons);
    }

    shadow_resident_view_t *slot = &state->resident[resident];
    view->page = slot->page;
    slot->last_used_frame = state->frame_number;
    slot->last_used_time = state->current_time_sec;

    bool static_changed = (view->dirty_reasons != SHADOW_DIRTY_NONE);
    const bool fresh_page = (view->dirty_reasons & (SHADOW_DIRTY_NEW_PAGE |
                                                    SHADOW_DIRTY_EVICTION |
                                                    SHADOW_DIRTY_WORLD_BSP |
                                                    SHADOW_DIRTY_FILTER_FAMILY)) != 0;
    if (policy->cache_mode == SHADOW_CACHE_NONE) {
        view->dirty_reasons |= SHADOW_DIRTY_LIGHT_PARAMS;
        static_changed = true;
    }
    if (!policy->freeze_dirtying &&
        policy->cache_mode == SHADOW_CACHE_STATIC_REUSE) {
        if (slot->content_hash != view->content_hash) {
            view->dirty_reasons |= SHADOW_DIRTY_LIGHT_PARAMS;
            static_changed = true;
            if (!fresh_page && slot->content_hash != 0 &&
                slot->consecutive_light_moves < 255u) {
                slot->consecutive_light_moves++;
            }
        } else if (!fresh_page) {
            slot->consecutive_light_moves = 0;
        }
        if (slot->static_caster_hash != view->static_caster_hash) {
            view->dirty_reasons |= SHADOW_DIRTY_MOVED_CASTER;
            static_changed = true;
        }
        if (slot->dynamic_caster_hash != view->dynamic_caster_hash) {
            view->dirty_reasons |= has_animated_caster
                ? SHADOW_DIRTY_ANIMATED_CASTER
                : SHADOW_DIRTY_MOVED_CASTER;
        }
    }
    if (slot->dirty_reasons) {
        view->dirty_reasons |= slot->dirty_reasons;
        if (slot->dirty_reasons & (SHADOW_DIRTY_NEW_PAGE | SHADOW_DIRTY_EVICTION |
                                   SHADOW_DIRTY_LIGHT_PARAMS | SHADOW_DIRTY_WORLD_BSP |
                                   SHADOW_DIRTY_FILTER_FAMILY)) {
            static_changed = true;
        }
    }
    if (view->dirty_reasons) {
        slot->dirty_reasons = view->dirty_reasons;
    }

    view->static_dirty = static_changed || !slot->has_static_layer;
    view->dynamic_only = (view->dirty_reasons != SHADOW_DIRTY_NONE) &&
                         !view->static_dirty;
    // Continuously moving views (camera-following sun cascades, player
    // flashlights, flying projectiles) invalidate their static copy every
    // frame; skip splitting into two render passes + static layer blit until
    // the view settles for a frame.
    view->skip_static_save =
        !policy->freeze_dirtying &&
        policy->cache_mode == SHADOW_CACHE_STATIC_REUSE &&
        slot->consecutive_light_moves >= 2u;
    view->dual_cube_split =
        policy->dual_cube &&
        view->view_type == SHADOW_VIEW_POINT_FACE &&
        view->storage_family == SHADOW_STORAGE_DEPTH_COMPARE &&
        policy->cache_mode == SHADOW_CACHE_STATIC_REUSE &&
        !view->skip_static_save;
    if (view->dynamic_only) {
        state->stats.dynamic_only_views++;
        if (view->dual_cube_split) {
            state->stats.dual_cube_copyfree_views++;
        }
    }
}

typedef struct {
    shadow_view_desc_t  view;
    shadow_view_cull_t  cull;
    int                 light_slot;
    int                 light_caster_first;
    int                 light_caster_count;
    int                 static_count;
    int                 dynamic_count;
    uint32_t            caster_hash;
    uint64_t            static_hash;
    uint64_t            dynamic_hash;
    bool                has_animated;
} shadow_mt_view_work_t;

typedef struct {
    const shadow_frontend_state_t *state;
    const int                     *light_casters;
    int                           *view_caster_buf;
    int                            stride;
    shadow_mt_view_work_t         *work;
} shadow_mt_fanout_ctx_t;

static bool ShadowFrontend_EnsureMtWork(shadow_frontend_state_t *state, int needed)
{
    if (needed <= state->mt_work_capacity && state->mt_work) {
        return true;
    }
    int cap = max(needed, SHADOW_FRONTEND_MAX_VIEWS);
    shadow_mt_view_work_t *p = (shadow_mt_view_work_t *)realloc(
        state->mt_work, (size_t)cap * sizeof(*p));
    if (!p) {
        return false;
    }
    state->mt_work = p;
    state->mt_work_capacity = cap;
    return true;
}

static bool ShadowFrontend_EnsureMtLightCasters(shadow_frontend_state_t *state, int needed)
{
    if (needed <= state->mt_light_casters_capacity && state->mt_light_casters) {
        return true;
    }
    int cap = max(state->mt_light_casters_capacity, 256);
    while (cap < needed) {
        cap *= 2;
    }
    int *p = (int *)realloc(state->mt_light_casters, (size_t)cap * sizeof(*p));
    if (!p) {
        return false;
    }
    state->mt_light_casters = p;
    state->mt_light_casters_capacity = cap;
    return true;
}

static bool ShadowFrontend_EnsureMtViewCasterBuf(shadow_frontend_state_t *state, int needed)
{
    if (needed <= state->mt_view_caster_buf_capacity && state->mt_view_caster_buf) {
        return true;
    }
    int cap = max(state->mt_view_caster_buf_capacity, 512);
    while (cap < needed) {
        cap *= 2;
    }
    int *p = (int *)realloc(state->mt_view_caster_buf, (size_t)cap * sizeof(*p));
    if (!p) {
        return false;
    }
    state->mt_view_caster_buf = p;
    state->mt_view_caster_buf_capacity = cap;
    return true;
}

static void ShadowFrontend_PrepareViewWork(shadow_frontend_state_t *state,
                                           const refdef_t *fd,
                                           const shadow_frontend_policy_t *policy,
                                           shadow_filter_family_t filter_family,
                                           int light_slot,
                                           const shadow_light_desc_t *light,
                                           int light_caster_first,
                                           int light_caster_count,
                                           shadow_view_type_t view_type,
                                           int face,
                                           int cascade,
                                           const vec3_t axis[3],
                                           shadow_mt_view_work_t *w)
{
    memset(w, 0, sizeof(*w));
    w->light_slot = light_slot;
    w->light_caster_first = light_caster_first;
    w->light_caster_count = light_caster_count;

    shadow_view_desc_t *view = &w->view;
    view->view_type = view_type;
    view->light_index = light->source_index;
    view->face = face;
    view->cascade = cascade;
    view->resolution = view_type == SHADOW_VIEW_SUN_CASCADE
        ? Q_clip(policy->sun_resolution, policy->min_resolution, policy->max_resolution)
        : Q_clip(light->resolution, policy->min_resolution, policy->max_resolution);
    view->filter_family = filter_family;
    view->storage_family = ShadowFrontend_StorageForFilter(filter_family);
    view->light_pvs = NULL;
    view->light_pvs_bytes = 0;

    VectorCopy(light->origin, view->origin);
    for (int a = 0; a < 3; a++) {
        VectorCopy(axis[a], view->axis[a]);
    }
    if (view_type == SHADOW_VIEW_SUN_CASCADE) {
        view->fov_x = 0.0f;
    } else if (view_type == SHADOW_VIEW_CONE) {
        float base_fov = RAD2DEG(max(light->cone_angle, DEG2RAD(1.0f))) * 2.0f;
        float texel_deg = base_fov / (float)max(view->resolution, 64);
        float guard = Q_clipf(texel_deg * (2.2f * policy->softness + 2.0f),
                              0.5f, 4.5f);
        view->fov_x = min(base_fov + 2.0f * guard, 176.0f);
    } else {
        float guard = ShadowFrontend_CubeFaceGuardDeg(
            view->resolution, filter_family, policy->softness);
        view->fov_x = 90.0f + 2.0f * guard;
    }
    view->fov_y = view->fov_x;
    view->ortho_size = view_type == SHADOW_VIEW_SUN_CASCADE
        ? policy->sun_size * ((float)cascade + 1.0f) / (float)max(policy->sun_cascades, 1)
        : 0.0f;
    view->near_z = view_type == SHADOW_VIEW_SUN_CASCADE ? 0.0f : 2.0f;
    view->far_z = view_type == SHADOW_VIEW_SUN_CASCADE
        ? policy->sun_distance
        : max(light->radius, view->near_z + 1.0f);
    if (view_type == SHADOW_VIEW_SUN_CASCADE) {
        ShadowFrontend_FitSunCascade(view, fd, state->world_bsp, policy, axis);
    }

    const vec_t *key_origin = (view_type == SHADOW_VIEW_SUN_CASCADE)
        ? view->origin : light->origin;
    float key_radius = (view_type == SHADOW_VIEW_SUN_CASCADE)
        ? view->far_z : light->radius;
    float key_cone_angle = (view_type == SHADOW_VIEW_SUN_CASCADE)
        ? view->ortho_size : light->cone_angle;
    ShadowFrontend_FillCacheKey(&view->cache_key, state, light,
                                key_origin, key_radius, key_cone_angle,
                                view_type, face, cascade,
                                view->resolution, view->filter_family,
                                view->storage_family, policy, axis[0]);
    if (light_caster_count > 0) {
        ShadowFrontend_InitViewCull(view, &w->cull);
    }
}

static void ShadowFrontend_CullViewRangeJob(void *user, uint32_t begin, uint32_t end,
                                            job_exec_ctx_t *ctx)
{
    shadow_mt_fanout_ctx_t *f = (shadow_mt_fanout_ctx_t *)user;
    (void)ctx;

    for (uint32_t vi = begin; vi < end; vi++) {
        shadow_mt_view_work_t *w = &f->work[vi];
        if (w->light_caster_count <= 0) {
            continue;
        }
        int *static_out = f->view_caster_buf + (size_t)vi * (size_t)(2 * f->stride);
        int *dynamic_out = static_out + f->stride;
        const int *lc = f->light_casters + w->light_caster_first;
        int static_count = 0;
        int dynamic_count = 0;
        bool has_animated = false;
        uint64_t static_xor = 0, static_sum = 0;
        uint64_t dyn_xor = 0, dyn_sum = 0;

        for (int k = 0; k < w->light_caster_count; k++) {
            int ci = lc[k];
            const shadow_caster_t *caster = &f->state->casters[ci];
            if (!ShadowFrontend_ViewCullTouchesBounds(&w->cull,
                                                      caster->bounds[0],
                                                      caster->bounds[1])) {
                continue;
            }
            uint64_t ch = caster->hash64 ? caster->hash64
                                         : ShadowFrontend_HashCaster64(caster);
            if (caster->dynamic || caster->animated) {
                if (dynamic_count < f->stride) {
                    dynamic_out[dynamic_count++] = ci;
                    dyn_xor ^= ch;
                    dyn_sum += ch;
                    if (caster->animated) {
                        has_animated = true;
                    }
                }
            } else {
                if (static_count < f->stride) {
                    static_out[static_count++] = ci;
                    static_xor ^= ch;
                    static_sum += ch;
                }
            }
        }

        int count = static_count + dynamic_count;
        uint64_t s_hash = ShadowFrontend_CombineOrderIndependentHash(
            static_xor, static_sum, (uint32_t)static_count);
        uint64_t d_hash = ShadowFrontend_CombineOrderIndependentHash(
            dyn_xor, dyn_sum, (uint32_t)dynamic_count);
        uint64_t total_hash = count
            ? ShadowFrontend_CombineOrderIndependentHash(
                  static_xor ^ dyn_xor, static_sum + dyn_sum, (uint32_t)count)
            : 0ULL;
        uint32_t folded = (uint32_t)(total_hash ^ (total_hash >> 32));
        if (count && !folded) {
            folded = 1u;
        }
        w->static_count = static_count;
        w->dynamic_count = dynamic_count;
        w->static_hash = s_hash;
        w->dynamic_hash = d_hash;
        w->caster_hash = folded;
        w->has_animated = has_animated;
    }
}

static void ShadowFrontend_PrepareLightWorldPvs(shadow_frontend_state_t *state,
                                                const bsp_t *bsp,
                                                int light_slot,
                                                shadow_light_desc_t *light,
                                                const uint8_t **out_pvs,
                                                int *out_pvs_bytes)
{
    *out_pvs = NULL;
    *out_pvs_bytes = 0;
    if (!state || !bsp || !bsp->vis || !bsp->nodes || !light ||
        light->light_class == SHADOW_LIGHT_CLASS_SUN ||
        !state->light_world_pvs_slab || state->visrow_bytes == 0) {
        return;
    }
    uint8_t *dst = ShadowFrontend_LightWorldPvsRow(state, light_slot);
    if (!dst) {
        return;
    }
    if (light->world_pvs_valid) {
        *out_pvs = dst;
        *out_pvs_bytes = (int)min(state->visrow_bytes, sizeof(((visrow_t *)0)->b));
        return;
    }
    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, light->origin);
    if (!leaf || leaf->cluster < 0) {
        return;
    }
    visrow_t pvs;
    BSP_ClusterVis(bsp, &pvs, leaf->cluster, DVIS_PVS);
    size_t bytes = min(state->visrow_bytes, sizeof(pvs.b));
    memcpy(dst, pvs.b, bytes);
    light->world_pvs_cluster = leaf->cluster;
    light->world_pvs_valid = true;
    *out_pvs = dst;
    *out_pvs_bytes = (int)bytes;
}

static void ShadowFrontend_BuildViews(shadow_frontend_state_t *state,
                                      const refdef_t *fd,
                                      const bsp_t *bsp,
                                      const shadow_frontend_policy_t *policy,
                                      const shadow_backend_ops_t *backend,
                                      const shadow_cam_frustum_t *cam)
{
    // Invalidate resident pages whose filter or storage family is no longer
    // compatible with the active policy so runtime filter changes immediately
    // recycle low page indices instead of stacking dead slots behind them.
    const shadow_storage_family_t active_storage =
        ShadowFrontend_StorageForFilter(policy->filter_family);
    for (int i = 0; i < SHADOW_FRONTEND_MAX_RESIDENT_PAGES; i++) {
        shadow_resident_view_t *slot = &state->resident[i];
        if (!slot->valid) {
            continue;
        }
        const bool filter_ok =
            slot->key.filter_family == (uint8_t)policy->filter_family ||
            (policy->filter_family == SHADOW_FILTER_PCSS &&
             slot->key.filter_family == (uint8_t)SHADOW_FILTER_PCF);
        if (!filter_ok || slot->key.storage_family != (uint8_t)active_storage) {
            slot->valid = false;
            slot->has_static_layer = false;
            slot->consecutive_light_moves = 0;
            slot->dirty_reasons = SHADOW_DIRTY_NONE;
        }
    }

    if (state->selected_light_count <= 0 ||
        !ShadowFrontend_EnsureMtWork(state, SHADOW_FRONTEND_MAX_VIEWS)) {
        state->stats.views = state->view_count;
        return;
    }

    shadow_mt_view_work_t *work = (shadow_mt_view_work_t *)state->mt_work;
    int pending = 0;
    int light_casters_used = 0;
    int max_light_casters = 0;
    int total_caster_work = 0;

    int pcss_remaining = policy->filter_family == SHADOW_FILTER_PCSS
        ? policy->pcss_max_lights
        : 0;

    for (int i = 0; i < state->selected_light_count && pending < SHADOW_FRONTEND_MAX_VIEWS; i++) {
        int light_slot = state->selected_light_indices[i];
        shadow_light_desc_t *light = &state->lights[light_slot];
        shadow_filter_family_t filter_family = policy->filter_family;
        if (policy->filter_family == SHADOW_FILTER_PCSS) {
            if (pcss_remaining > 0) {
                pcss_remaining--;
            } else {
                filter_family = SHADOW_FILTER_PCF;
                state->stats.pcss_fallback_views++;
            }
        }

        int light_caster_first = light_casters_used;
        int light_caster_count = 0;
        if (policy->cache_mode != SHADOW_CACHE_WORLD_ONLY && state->caster_count > 0) {
            int max_add = min(state->caster_count, SHADOW_FRONTEND_MAX_CASTERS);
            if (ShadowFrontend_EnsureMtLightCasters(state, light_casters_used + max_add)) {
                light_caster_count = ShadowFrontend_CollectLightCasters(
                    state, bsp, policy, cam, light_slot, light,
                    state->mt_light_casters + light_casters_used, max_add);
                light_casters_used += light_caster_count;
                if (light_caster_count > max_light_casters) {
                    max_light_casters = light_caster_count;
                }
            }
        }

        if (light->light_class == SHADOW_LIGHT_CLASS_SUN) {
            vec3_t axis[3];
            VectorCopy(light->direction, axis[0]);
            MakeNormalVectors(axis[0], axis[1], axis[2]);
            // MakeNormalVectors builds (forward, right, up) with det == -1;
            // Matrix_FromOriginAxis expects right-handed (forward, left, up).
            VectorInverse(axis[1]);
            int sc = min(policy->sun_cascades, SHADOW_FRONTEND_MAX_SUN_CASCADES);
            for (int cascade = 0; cascade < sc && pending < SHADOW_FRONTEND_MAX_VIEWS; cascade++) {
                ShadowFrontend_PrepareViewWork(
                    state, fd, policy, filter_family, light_slot, light,
                    light_caster_first, light_caster_count,
                    SHADOW_VIEW_SUN_CASCADE, -1, cascade, (const vec3_t *)axis,
                    &work[pending++]);
                total_caster_work += light_caster_count;
            }
        } else if (light->light_class == SHADOW_LIGHT_CLASS_CONE) {
            vec3_t axis[3];
            VectorCopy(light->direction, axis[0]);
            MakeNormalVectors(axis[0], axis[1], axis[2]);
            // Convert (forward, right, up) to right-handed (forward, left, up).
            VectorInverse(axis[1]);
            ShadowFrontend_PrepareViewWork(
                state, fd, policy, filter_family, light_slot, light,
                light_caster_first, light_caster_count,
                SHADOW_VIEW_CONE, 0, -1, (const vec3_t *)axis,
                &work[pending++]);
            total_caster_work += light_caster_count;
        } else {
            int view_res = Q_clip(light->resolution,
                                  policy->min_resolution,
                                  policy->max_resolution);
            float guard = ShadowFrontend_CubeFaceGuardDeg(
                view_res, filter_family, policy->softness);
            float face_fov = 90.0f + 2.0f * guard;
            for (int face = 0; face < SHADOW_FRONTEND_POINT_FACES && pending < SHADOW_FRONTEND_MAX_VIEWS; face++) {
                if (policy->cull_cube_faces && cam && cam->valid &&
                    !ShadowFrontend_CameraFrustumTouchesCubeFace(
                        cam, light->origin, light->radius,
                        shadow_point_face_axis[face], face_fov)) {
                    state->stats.culled_cube_faces++;
                    continue;
                }
                ShadowFrontend_PrepareViewWork(
                    state, fd, policy, filter_family, light_slot, light,
                    light_caster_first, light_caster_count,
                    SHADOW_VIEW_POINT_FACE, face, -1, shadow_point_face_axis[face],
                    &work[pending++]);
                total_caster_work += light_caster_count;
            }
        }
    }

    /* Dynamic tile atlas budgeting & largest-first hand-back */
    if (pending > 0) {
        int res_list[SHADOW_FRONTEND_MAX_VIEWS];
        bool sun_list[SHADOW_FRONTEND_MAX_VIEWS];
        for (int b = 0; b < pending; ++b) {
            res_list[b] = work[b].view.resolution;
            sun_list[b] = (work[b].view.view_type == SHADOW_VIEW_SUN_CASCADE);
        }
        int halves = 0, handbacks = 0;
        uint64_t used_texels = 0;
        ShadowFrontend_PlanTileAtlasBudget(res_list, sun_list, pending,
                                           policy->min_resolution,
                                           policy->atlas_budget_texels,
                                           &halves, &handbacks, &used_texels);
        state->stats.atlas_tile_halves = halves;
        state->stats.atlas_tile_handbacks = handbacks;
        state->stats.atlas_used_texels = used_texels;
        state->stats.atlas_budget_texels = policy->atlas_budget_texels;

        if (halves > 0) {
            for (int b = 0; b < pending; ++b) {
                if (work[b].view.resolution != res_list[b]) {
                    shadow_view_desc_t *v = &work[b].view;
                    v->resolution = res_list[b];
                    shadow_light_desc_t *l = &state->lights[work[b].light_slot];
                    if (v->view_type != SHADOW_VIEW_SUN_CASCADE &&
                        l->resolution > v->resolution) {
                        l->resolution = v->resolution;
                    }
                    if (v->view_type == SHADOW_VIEW_SUN_CASCADE) {
                        ShadowFrontend_FitSunCascade(v, fd, state->world_bsp, policy,
                                                     (const vec3_t *)v->axis);
                        ShadowFrontend_InitViewCull(v, &work[b].cull);
                    }
                    const vec_t *key_origin = (v->view_type == SHADOW_VIEW_SUN_CASCADE)
                        ? v->origin : l->origin;
                    float key_radius = (v->view_type == SHADOW_VIEW_SUN_CASCADE)
                        ? v->far_z : l->radius;
                    float key_cone = (v->view_type == SHADOW_VIEW_SUN_CASCADE)
                        ? v->ortho_size : l->cone_angle;
                    ShadowFrontend_FillCacheKey(&v->cache_key, state, l,
                                                key_origin, key_radius, key_cone,
                                                v->view_type, v->face, v->cascade,
                                                v->resolution, v->filter_family,
                                                v->storage_family, policy, v->axis[0]);
                }
            }
        }
    }

    int stride = max_light_casters;
    if (policy->cache_mode != SHADOW_CACHE_WORLD_ONLY && pending > 0 && stride > 0) {
        if (ShadowFrontend_EnsureMtViewCasterBuf(state, pending * 2 * stride)) {
            shadow_mt_fanout_ctx_t fan = {
                .state = state,
                .light_casters = state->mt_light_casters,
                .view_caster_buf = state->mt_view_caster_buf,
                .stride = stride,
                .work = work,
            };
            if (Jobs_IsThreaded() && pending >= 2 && total_caster_work >= 16) {
                Jobs_ParallelFor("shadow_view_cull", (uint32_t)pending, 1u,
                                 JOB_PRIORITY_HIGH, ShadowFrontend_CullViewRangeJob,
                                 &fan, NULL);
            } else {
                ShadowFrontend_CullViewRangeJob(&fan, 0u, (uint32_t)pending, NULL);
            }
        } else {
            stride = 0;
        }
    }

    /* Commit views in exact deterministic order */
    for (int b = 0; b < pending && state->view_count < SHADOW_FRONTEND_MAX_VIEWS; b++) {
        shadow_mt_view_work_t *w = &work[b];
        shadow_view_desc_t *view = &state->views[state->view_count];
        *view = w->view;
        view->caster_first = state->view_caster_index_count;

        if (view->storage_family == SHADOW_STORAGE_MOMENT) {
            state->stats.moment_views++;
        } else {
            state->stats.depth_compare_views++;
        }
        if (view->filter_family == SHADOW_FILTER_PCSS) {
            state->stats.pcss_views++;
        }

        int total_c = w->static_count + w->dynamic_count;
        if (stride > 0 && total_c > 0 && ShadowFrontend_EnsureViewCasterCapacity(
                state, state->view_caster_index_count + total_c)) {
            const int *static_in = state->mt_view_caster_buf + (size_t)b * (size_t)(2 * stride);
            const int *dynamic_in = static_in + stride;
            if (w->static_count > 0) {
                memcpy(&state->view_caster_indices[state->view_caster_index_count],
                       static_in, (size_t)w->static_count * sizeof(int));
                state->view_caster_index_count += w->static_count;
            }
            if (w->dynamic_count > 0) {
                memcpy(&state->view_caster_indices[state->view_caster_index_count],
                       dynamic_in, (size_t)w->dynamic_count * sizeof(int));
                state->view_caster_index_count += w->dynamic_count;
            }
            view->caster_count = total_c;
            view->static_caster_count = w->static_count;
            view->dynamic_caster_count = w->dynamic_count;
            view->caster_hash = w->caster_hash;
            view->static_caster_hash = w->static_hash;
            view->dynamic_caster_hash = w->dynamic_hash;
        } else {
            view->caster_count = 0;
            view->static_caster_count = 0;
            view->dynamic_caster_count = 0;
            view->caster_hash = 0;
            view->static_caster_hash = 0;
            view->dynamic_caster_hash = 0;
        }

        view->content_hash = ShadowFrontend_ViewContentHash(view);
        ShadowFrontend_AssignPage(state, view, w->has_animated, policy, backend);
        if (view->dirty_reasons) {
            state->stats.dirtied_views++;
            if (view->view_type == SHADOW_VIEW_POINT_FACE) {
                state->stats.perface_dirty_faces++;
            }
        } else {
            state->stats.reused_views++;
            if (view->view_type == SHADOW_VIEW_POINT_FACE) {
                state->stats.perface_reused_faces++;
            }
        }
        if (view->is_far_cascade &&
            (!view->dirty_reasons || view->dynamic_only)) {
            state->stats.far_cascade_cached = 1;
        }
        state->view_light_slots[state->view_count] = w->light_slot;
        state->view_count++;
    }

    state->stats.views = state->view_count;
}

static bool ShadowFrontend_BackendSupportsView(const shadow_backend_ops_t *backend,
                                               const shadow_view_desc_t *view)
{
    if (!backend) {
        return false;
    }
    if (view->storage_family == SHADOW_STORAGE_DEPTH_COMPARE &&
        !backend->supports_depth_compare_pages) {
        return false;
    }
    if (view->storage_family == SHADOW_STORAGE_MOMENT &&
        !backend->supports_moment_pages) {
        return false;
    }
    if (!backend->supports_array_2d_pages && !backend->supports_cube_array_pages) {
        return false;
    }
    if (backend->max_resolution > 0 && view->resolution > backend->max_resolution) {
        return false;
    }
    if (backend->max_pages > 0 && (int)view->page.index >= backend->max_pages) {
        return false;
    }
    return true;
}

static void ShadowFrontend_RunBackend(shadow_frontend_state_t *state,
                                      const shadow_frontend_policy_t *policy,
                                      const shadow_backend_ops_t *backend)
{
    if (!backend) {
        return;
    }

    uint32_t supported_views = 0;
    for (int i = 0; i < state->view_count; i++) {
        const shadow_view_desc_t *view = &state->views[i];
        if (!ShadowFrontend_BackendSupportsView(backend, view)) {
            continue;
        }
        supported_views++;
    }
    uint32_t required_page_count = max(1u, supported_views);

    if (backend->begin_frame) {
        backend->begin_frame(backend->userdata, policy, required_page_count);
    }
    if (backend->prepare_pools && state->view_count > 0) {
        backend->prepare_pools(backend->userdata, state->views, state->view_count);
    }

    // Pass 1: ensure/allocate backend storage and register uniforms for all
    // supported views before rendering any view, so a mid-frame resolution or
    // capacity growth in a later view never destroys earlier views' depth or
    // leaves them with stale resolution/texel uniforms.
    bool supported[SHADOW_FRONTEND_MAX_VIEWS];
    bool backend_allocated[SHADOW_FRONTEND_MAX_VIEWS];
    int last_alloc_index = -1;
    for (int i = 0; i < state->view_count; i++) {
        shadow_view_desc_t *view = &state->views[i];
        supported[i] = ShadowFrontend_BackendSupportsView(backend, view);
        backend_allocated[i] = false;
        if (!supported[i]) {
            state->stats.unsupported_views++;
            continue;
        }
        if (backend->ensure_page && backend->ensure_page(backend->userdata, view)) {
            state->stats.backend_allocations++;
            backend_allocated[i] = true;
            last_alloc_index = i;
            // A freshly allocated backend layer cannot reuse a prior static copy.
            view->static_dirty = true;
            view->dynamic_only = false;
        }
    }

    // Pass 1B: if a later view triggered a backend reallocation, re-sync all
    // earlier supported views so they pick up the final resolution/pool state
    // and get re-rendered cleanly in Pass 2 within the same frame.
    if (last_alloc_index > 0 && backend->ensure_page) {
        for (int i = 0; i < last_alloc_index; i++) {
            if (!supported[i]) {
                continue;
            }
            shadow_view_desc_t *view = &state->views[i];
            if (backend->ensure_page(backend->userdata, view)) {
                if (!backend_allocated[i]) {
                    state->stats.backend_allocations++;
                    backend_allocated[i] = true;
                }
                view->static_dirty = true;
                view->dynamic_only = false;
            }
        }
    }

    // Pass 2: render dirty or freshly allocated views respecting the dynamic
    // update budget cursor.
    int dynamic_updates = 0;
    const int budget = (policy && policy->cache_mode != SHADOW_CACHE_NONE)
        ? policy->update_budget
        : 0;
    const int start_offset = (state->view_count > 0 && budget > 0)
        ? (int)(state->budget_cursor % (uint32_t)state->view_count)
        : 0;

    for (int k = 0; k < state->view_count; k++) {
        int i = (start_offset + k) % state->view_count;
        if (!supported[i]) {
            continue;
        }
        shadow_view_desc_t *view = &state->views[i];
        if (policy->cache_mode != SHADOW_CACHE_NONE && !view->dirty_reasons &&
            !backend_allocated[i]) {
            continue;
        }

        // Critical views (new/evicted/reallocated pages, world/filter changes,
        // and sun cascades) always render immediately; only steady-state dynamic
        // refreshes stagger once the per-frame budget is saturated.
        const bool critical = backend_allocated[i] ||
            view->view_type == SHADOW_VIEW_SUN_CASCADE ||
            policy->cache_mode == SHADOW_CACHE_NONE ||
            (view->dirty_reasons & (SHADOW_DIRTY_NEW_PAGE | SHADOW_DIRTY_EVICTION |
                                    SHADOW_DIRTY_WORLD_BSP | SHADOW_DIRTY_FILTER_FAMILY)) != 0;
        if (!critical && budget > 0 && dynamic_updates >= budget) {
            state->stats.deferred_budget_views++;
            continue;
        }

        if (!view->light_pvs && (!view->dynamic_only || policy->cache_mode == SHADOW_CACHE_NONE)) {
            int lslot = state->view_light_slots[i];
            if (lslot >= 0 && lslot < state->light_count) {
                ShadowFrontend_PrepareLightWorldPvs(state, state->world_bsp, lslot,
                                                    &state->lights[lslot],
                                                    &view->light_pvs,
                                                    &view->light_pvs_bytes);
            }
        }

        const int *view_casters = (view->caster_count > 0 && state->view_caster_indices)
            ? &state->view_caster_indices[view->caster_first]
            : NULL;
        if (backend->render_view &&
            backend->render_view(backend->userdata, view,
                                 state->casters,
                                 view_casters,
                                 view->caster_count)) {
            state->stats.backend_rendered_views++;
            if (!critical) {
                dynamic_updates++;
            }
            if (!policy->freeze_dirtying) {
                uint32_t idx = view->page.index;
                if (idx < SHADOW_FRONTEND_MAX_RESIDENT_PAGES &&
                    state->resident[idx].valid &&
                    ShadowFrontend_CacheKeyEqual(&state->resident[idx].key,
                                                 &view->cache_key)) {
                    state->resident[idx].dirty_reasons = SHADOW_DIRTY_NONE;
                    state->resident[idx].caster_hash = view->caster_hash;
                    state->resident[idx].static_caster_hash = view->static_caster_hash;
                    state->resident[idx].dynamic_caster_hash = view->dynamic_caster_hash;
                    state->resident[idx].content_hash = view->content_hash;
                    state->resident[idx].has_static_layer = !view->skip_static_save;
                }
            }
        }
    }
    if (state->stats.deferred_budget_views > 0) {
        state->budget_cursor += (uint32_t)max(dynamic_updates, 1);
    }

    if (backend->end_frame) {
        backend->end_frame(backend->userdata, &state->stats);
    }
}

bool ShadowFrontend_IsIdleForRelease(const shadow_frontend_state_t *state,
                                     const shadow_frontend_policy_t *policy)
{
    if (!state || !policy || policy->idle_release_sec <= 0.0f) {
        return false;
    }
    if (state->idle_vram_released) {
        return false;
    }
    if (state->view_count > 0) {
        return false;
    }
    if (state->last_active_time_sec <= 0.0) {
        return false;
    }
    return (state->current_time_sec - state->last_active_time_sec) >=
           (double)policy->idle_release_sec;
}

void ShadowFrontend_BuildFrame(shadow_frontend_state_t *state,
                               const refdef_t *fd,
                               const bsp_t *world_bsp,
                               const shadow_frontend_policy_t *policy,
                               const shadow_backend_ops_t *backend)
{
    if (!state || !policy) {
        return;
    }

    state->frame_number++;
    double wall_sec = (double)Sys_Microseconds() * 1e-6;
    double dt = 0.0;
    if (fd && isfinite(fd->frametime) && fd->frametime > 0.0f) {
        dt = Q_clipf(fd->frametime, 0.0001f, 0.25f);
    } else if (state->last_wall_time_sec > 0.0 && wall_sec > state->last_wall_time_sec) {
        dt = min(wall_sec - state->last_wall_time_sec, 0.25);
    } else {
        dt = 1.0 / 60.0;
    }
    state->last_wall_time_sec = wall_sec;
    state->dt_sec = dt;
    state->current_time_sec += dt;

    uint32_t new_world_rev = ShadowFrontend_WorldRevision(world_bsp);
    if (state->world_bsp != world_bsp || state->world_revision != new_world_rev) {
        if (state->caster_motion && state->caster_motion_capacity > 0) {
            memset(state->caster_motion, 0,
                   (size_t)state->caster_motion_capacity * sizeof(*state->caster_motion));
            state->caster_motion_count = 0;
        }
        state->fairness_count = 0;
    }
    state->world_bsp = world_bsp;
    state->world_revision = new_world_rev;
    {
        r_asset_residency_snapshot_t snap;
        R_AssetResidency_GetSnapshot(&snap);
        float vram_ratio = 0.0f;
        if (snap.vram_device_budget_bytes > 0) {
            vram_ratio = (float)((double)snap.vram_device_usage_bytes /
                                 (double)snap.vram_device_budget_bytes);
        } else if (policy->atlas_budget_texels > 0 && state->stats.atlas_used_texels > 0) {
            vram_ratio = (float)((double)state->stats.atlas_used_texels /
                                 (double)policy->atlas_budget_texels);
        }
        R_ShadowBudget_UpdateVramWatermark(&state->vram_budget_state,
                                           vram_ratio, policy->auto_budget);
    }
    state->light_count = 0;
    state->selected_light_count = 0;
    state->caster_count = 0;
    state->view_count = 0;
    state->view_caster_index_count = 0;
    memset(state->selected_light_indices, 0, sizeof(state->selected_light_indices));
    memset(&state->stats, 0, sizeof(state->stats));
    state->stats.idle_vram_releases = (int)state->idle_vram_release_count;
    state->stats.vram_pressure_step = state->vram_budget_state.pressure_tier_step;
    state->stats.vram_budget_transitions = (int)state->vram_budget_state.transitions;

    if (!policy->enabled || !fd || (fd->rdflags & RDF_NOWORLDMODEL)) {
        if (ShadowFrontend_IsIdleForRelease(state, policy) && !state->idle_vram_released) {
            memset(state->resident, 0, sizeof(state->resident));
            state->idle_vram_released = true;
            state->idle_vram_release_count++;
            state->stats.idle_vram_releases = (int)state->idle_vram_release_count;
    state->stats.vram_pressure_step = state->vram_budget_state.pressure_tier_step;
    state->stats.vram_budget_transitions = (int)state->vram_budget_state.transitions;
        }
        ShadowFrontend_RunBackend(state, policy, backend);
        return;
    }

    if (world_bsp) {
        (void)ShadowFrontend_EnsureVisSlabs(state, world_bsp);
    }

    shadow_cam_frustum_t cam_frustum;
    ShadowFrontend_BuildCameraFrustum(fd, &cam_frustum);

    ShadowFrontend_UpdatePVS2(state, fd, world_bsp);
    r_map_lighting_info_t ml_info;
    R_MapLights_ResolveFrameState(world_bsp, policy->sun_direction,
                                  policy->sun_enabled, &ml_info);
    ShadowFrontend_CollectLights(state, fd, world_bsp, policy, &cam_frustum,
                                 policy->sun_enabled || ml_info.sun_active);
    ShadowFrontend_CollectSunLight(state, fd, policy, &ml_info);
    ShadowFrontend_FinalizeLightSelection(state, policy, backend);
    if (policy->freeze_selection) {
        ShadowFrontend_ApplyFrozenSelection(state);
    } else {
        ShadowFrontend_SaveFrozenSelection(state);
    }
    ShadowFrontend_PopulateSelectedLightClusters(state, world_bsp);
    ShadowFrontend_RecordSelectedIds(state);
    ShadowFrontend_CollectCasters(state, fd, world_bsp, policy, backend);
    ShadowFrontend_BuildViews(state, fd, world_bsp, policy, backend, &cam_frustum);
    if (state->view_count > 0) {
        state->last_active_time_sec = state->current_time_sec;
        state->idle_vram_released = false;
    } else if (ShadowFrontend_IsIdleForRelease(state, policy)) {
        memset(state->resident, 0, sizeof(state->resident));
        state->idle_vram_released = true;
        state->idle_vram_release_count++;
        state->stats.idle_vram_releases = (int)state->idle_vram_release_count;
    }
    ShadowFrontend_DebugDraw(state, policy);
    ShadowFrontend_RunBackend(state, policy, backend);
}

const shadow_frontend_stats_t *ShadowFrontend_GetStats(const shadow_frontend_state_t *state)
{
    return state ? &state->stats : NULL;
}

const char *ShadowFrontend_FilterName(shadow_filter_family_t filter)
{
    switch (filter) {
    case SHADOW_FILTER_HARD:
        return "hard";
    case SHADOW_FILTER_PCF:
        return "pcf";
    case SHADOW_FILTER_VSM:
        return "vsm";
    case SHADOW_FILTER_EVSM:
        return "evsm";
    case SHADOW_FILTER_PCSS:
        return "pcss";
    default:
        return "unknown";
    }
}

const char *ShadowFrontend_StorageName(shadow_storage_family_t storage)
{
    switch (storage) {
    case SHADOW_STORAGE_DEPTH_COMPARE:
        return "depth-compare";
    case SHADOW_STORAGE_MOMENT:
        return "moment";
    default:
        return "unknown";
    }
}

const char *ShadowFrontend_DirtyReasonString(uint32_t reasons,
                                             char *buffer,
                                             size_t size)
{
    if (!buffer || !size) {
        return "";
    }

    buffer[0] = '\0';
    if (!reasons) {
        Q_strlcpy(buffer, "clean", size);
        return buffer;
    }

    for (size_t i = 0; i < q_countof(shadow_dirty_names); i++) {
        if (!(reasons & BIT(i))) {
            continue;
        }
        if (buffer[0]) {
            Q_strlcat(buffer, "|", size);
        }
        Q_strlcat(buffer, shadow_dirty_names[i], size);
    }
    return buffer;
}

static const char *ShadowFrontend_LightClassName(shadow_light_class_t light_class)
{
    switch (light_class) {
    case SHADOW_LIGHT_CLASS_POINT:
        return "point";
    case SHADOW_LIGHT_CLASS_CONE:
        return "cone";
    case SHADOW_LIGHT_CLASS_SUN:
        return "sun";
    case SHADOW_LIGHT_CLASS_TRACKED_ENTITY:
        return "tracked-entity";
    default:
        return "unknown";
    }
}

static const char *ShadowFrontend_ViewTypeName(shadow_view_type_t view_type)
{
    switch (view_type) {
    case SHADOW_VIEW_POINT_FACE:
        return "point-face";
    case SHADOW_VIEW_CONE:
        return "cone";
    case SHADOW_VIEW_SUN_CASCADE:
        return "sun-cascade";
    default:
        return "unknown";
    }
}

static void ShadowFrontend_DebugDrawCascade(const shadow_view_desc_t *view,
                                            color_t color,
                                            uint32_t time)
{
    float half = max(view->ortho_size * 0.5f, 64.0f);
    vec3_t p[4];
    VectorCopy(view->origin, p[0]);
    VectorCopy(view->origin, p[1]);
    VectorCopy(view->origin, p[2]);
    VectorCopy(view->origin, p[3]);
    VectorMA(p[0],  half, view->axis[1], p[0]);
    VectorMA(p[0],  half, view->axis[2], p[0]);
    VectorMA(p[1], -half, view->axis[1], p[1]);
    VectorMA(p[1],  half, view->axis[2], p[1]);
    VectorMA(p[2], -half, view->axis[1], p[2]);
    VectorMA(p[2], -half, view->axis[2], p[2]);
    VectorMA(p[3],  half, view->axis[1], p[3]);
    VectorMA(p[3], -half, view->axis[2], p[3]);

    R_AddDebugLine(p[0], p[1], color, time, false);
    R_AddDebugLine(p[1], p[2], color, time, false);
    R_AddDebugLine(p[2], p[3], color, time, false);
    R_AddDebugLine(p[3], p[0], color, time, false);

    vec3_t far_point;
    VectorMA(view->origin, -view->far_z, view->axis[0], far_point);
    R_AddDebugLine(view->origin, far_point, color, time, false);
}

static bool ShadowFrontend_DebugLightMatches(const shadow_light_desc_t *light,
                                             int focus)
{
    if (focus < 0 || !light) {
        return true;
    }
    return (int)light->source_index == focus ||
           light->owner_entity == focus ||
           light->source_configstring == focus;
}

static const shadow_light_desc_t *ShadowFrontend_DebugFindLight(
    const shadow_frontend_state_t *state,
    uint32_t source_index)
{
    if (!state) {
        return NULL;
    }
    for (int i = 0; i < state->light_count; i++) {
        if (state->lights[i].source_index == source_index) {
            return &state->lights[i];
        }
    }
    return NULL;
}

static void ShadowFrontend_DebugDraw(const shadow_frontend_state_t *state,
                                     const shadow_frontend_policy_t *policy)
{
    if (!state || !policy || !policy->debug_draw) {
        return;
    }

    const uint32_t time = 50;
    const int focus = policy->debug_light;
    const int draw = policy->debug_draw;

    if (draw & (SHADOWDBG_DRAW_ALL_LIGHTS | SHADOWDBG_DRAW_SELECTED |
                SHADOWDBG_DRAW_CONES | SHADOWDBG_DRAW_TEXT)) {
        for (int i = 0; i < state->light_count; i++) {
            const shadow_light_desc_t *light = &state->lights[i];
            if (!ShadowFrontend_DebugLightMatches(light, focus)) {
                continue;
            }
            if (light->light_class == SHADOW_LIGHT_CLASS_SUN) {
                continue;
            }

            bool selected = light->selected;
            if ((draw & SHADOWDBG_DRAW_ALL_LIGHTS) ||
                (selected && (draw & SHADOWDBG_DRAW_SELECTED))) {
                color_t color = selected
                    ? COLOR_SETA_U8(COLOR_YELLOW, 180)
                    : COLOR_SETA_U8(COLOR_CYAN, 72);
                R_AddDebugSphere(light->origin, light->radius, color, time, false);
            }

            if ((draw & SHADOWDBG_DRAW_CONES) &&
                light->light_class == SHADOW_LIGHT_CLASS_CONE) {
                vec3_t end;
                VectorMA(light->origin, light->radius, light->direction, end);
                R_AddDebugLine(light->origin, end,
                               COLOR_SETA_U8(COLOR_MAGENTA, 180),
                               time, false);
            }

            if (draw & SHADOWDBG_DRAW_TEXT) {
                R_AddDebugText(light->origin, NULL,
                               va("shadow src=%u class=%s res=%d sel=%d",
                                  light->source_index,
                                  ShadowFrontend_LightClassName(light->light_class),
                                  light->resolution,
                                  selected ? 1 : 0),
                               0.16f,
                               selected ? COLOR_YELLOW : COLOR_CYAN,
                               time, false);
            }
        }
    }

    if (draw & (SHADOWDBG_DRAW_CSM | SHADOWDBG_DRAW_TEXT |
                SHADOWDBG_DRAW_CASTERS | SHADOWDBG_DRAW_WIREFRAMES)) {
        int drawn_casters = 0;
        for (int i = 0; i < state->view_count; i++) {
            const shadow_view_desc_t *view = &state->views[i];
            const shadow_light_desc_t *light =
                ShadowFrontend_DebugFindLight(state, view->light_index);
            if (focus >= 0 && !ShadowFrontend_DebugLightMatches(light, focus)) {
                continue;
            }

            if ((draw & SHADOWDBG_DRAW_CSM) &&
                view->view_type == SHADOW_VIEW_SUN_CASCADE) {
                ShadowFrontend_DebugDrawCascade(
                    view, COLOR_SETA_U8(COLOR_BLUE, 160), time);
            }

            if (draw & SHADOWDBG_DRAW_TEXT) {
                R_AddDebugText(view->origin, NULL,
                               va("page=%u dirty=%08x casters=%d",
                                  view->page.index,
                                  view->dirty_reasons,
                                  view->caster_count),
                               0.14f, COLOR_WHITE, time, false);
            }

            if (!(draw & SHADOWDBG_DRAW_CASTERS)) {
                continue;
            }

            int limit = min(view->caster_count, 64 - drawn_casters);
            for (int c = 0; c < limit; c++) {
                int caster_index =
                    state->view_caster_indices[view->caster_first + c];
                if (caster_index < 0 || caster_index >= state->caster_count) {
                    continue;
                }
                const shadow_caster_t *caster = &state->casters[caster_index];
                color_t color = caster->dynamic
                    ? COLOR_SETA_U8(COLOR_GREEN, 150)
                    : COLOR_SETA_U8(COLOR_WHITE, 90);
                R_AddDebugBounds(caster->bounds[0], caster->bounds[1],
                                 color, time, false);
                drawn_casters++;
            }
            if (drawn_casters >= 64) {
                break;
            }
        }
    }
}

void ShadowFrontend_Dump(const shadow_frontend_state_t *state,
                         const shadow_frontend_policy_t *policy,
                         const shadow_backend_ops_t *backend,
                         int focus_light)
{
    if (!state) {
        Com_Printf("Shadow frontend is not initialized.\n");
        return;
    }

    const shadow_frontend_stats_t *s = &state->stats;
    Com_Printf("---- Shadow Frontend Dump ----\n");
    Com_Printf("frame=%u world=%08x backend=%s materialization=%s\n",
               state->frame_number, state->world_revision,
               backend && backend->backend_name ? backend->backend_name : "<none>",
               backend && backend->describe_materialization
                   ? backend->describe_materialization(backend->userdata)
                   : "<unreported>");
    if (policy) {
        Com_Printf("policy enabled=%d filter=%s cache=%d max_lights=%d size=%d sun=%d/%d alpha=%d excluded_models=\"%s\"\n",
                   policy->enabled ? 1 : 0,
                   ShadowFrontend_FilterName(policy->filter_family),
                   policy->cache_mode, policy->max_lights,
                   policy->default_resolution,
                   policy->sun_enabled ? 1 : 0, policy->sun_cascades,
                   policy->alpha_mode, policy->model_exclusion_list);
        Com_Printf("policy bias_slope=%.4g normal_offset=%.4g bias_scale=%.4g softness=%.4g sun_distance=%.4g sun_size=%.4g\n",
                   policy->slope_bias, policy->normal_offset,
                   policy->bias_scale, policy->softness,
                   policy->sun_distance, policy->sun_size);
    }
    Com_Printf("stats candidates=%d selected=%d views=%d casters=%d dynamic=%d pvs2_rejects=%d area_rejects=%d\n",
               s->candidate_lights, s->selected_lights, s->views,
               s->casters, s->dynamic_casters, s->pvs2_rejects,
               s->area_rejects);
    Com_Printf("stats overlap_checks=%d dirtied=%d reused=%d evictions=%d allocations=%d rendered=%d unsupported=%d\n",
               s->overlap_checks, s->dirtied_views, s->reused_views,
               s->evictions, s->backend_allocations,
               s->backend_rendered_views, s->unsupported_views);
    Com_Printf("stats depth_views=%d moment_views=%d pcss_views=%d pcss_fallback=%d tracked_lights=%d configstring_lights=%d model_excluded=%d owner_excluded=%d\n",
               s->depth_compare_views, s->moment_views, s->pcss_views,
               s->pcss_fallback_views, s->tracked_entity_lights,
               s->configstring_lights, s->model_excluded_casters,
               s->owner_excluded_casters);
    Com_Printf("stats culled_faces=%d deferred_budget=%d dynamic_only=%d offscreen_vol_culled=%d fairness_promo=%d far_cached=%d\n",
               s->culled_cube_faces, s->deferred_budget_views,
               s->dynamic_only_views, s->offscreen_shadow_vol_culled,
               s->fairness_promotions, s->far_cascade_cached);
    Com_Printf("stats atlas_used=%.2fMPix atlas_budget=%.2fMPix halves=%d handbacks=%d idle_releases=%d\n",
               (double)s->atlas_used_texels / 1000000.0,
               (double)s->atlas_budget_texels / 1000000.0,
               s->atlas_tile_halves, s->atlas_tile_handbacks,
               s->idle_vram_releases);

    Com_Printf("lights (%d):\n", state->light_count);
    for (int i = 0; i < state->light_count; i++) {
        const shadow_light_desc_t *light = &state->lights[i];
        if (focus_light >= 0 && (int)light->source_index != focus_light &&
            light->owner_entity != focus_light &&
            light->source_configstring != focus_light) {
            continue;
        }
        Com_Printf("  [%d] src=%u owner=%u ent=%d cs=%d shadow=%d class=%s tracked=%d selected=%d strict=%d res=%d radius=%.1f intensity=%.2f score=%.3f origin=(%.1f %.1f %.1f)\n",
                   i, light->source_index, light->owner_id,
                   light->owner_entity, light->source_configstring,
                   light->source_shadow,
                   ShadowFrontend_LightClassName(light->light_class),
                   light->tracked_entity ? 1 : 0, light->selected ? 1 : 0,
                   light->strict_pvs2 ? 1 : 0, light->resolution,
                   light->radius, light->intensity, light->score,
                   light->origin[0], light->origin[1], light->origin[2]);
    }

    Com_Printf("views (%d):\n", state->view_count);
    for (int i = 0; i < state->view_count; i++) {
        const shadow_view_desc_t *view = &state->views[i];
        if (focus_light >= 0 && (int)view->light_index != focus_light) {
            continue;
        }
        char dirty[128];
        Com_Printf("  [%d] light=%u type=%s face=%d cascade=%d res=%d page=%u:%u filter=%s storage=%s casters=%d dynamic=%d save_static=%d dirty=%s\n",
                   i, view->light_index,
                   ShadowFrontend_ViewTypeName(view->view_type),
                   view->face, view->cascade, view->resolution,
                   view->page.index,
                   view->page.generation,
                   ShadowFrontend_FilterName(view->filter_family),
                   ShadowFrontend_StorageName(view->storage_family),
                   view->caster_count, view->dynamic_caster_count,
                   view->skip_static_save ? 0 : 1,
                   ShadowFrontend_DirtyReasonString(view->dirty_reasons,
                                                    dirty, sizeof(dirty)));
        if (focus_light >= 0) {
            int print_count = min(view->caster_count, 16);
            for (int c = 0; c < print_count; c++) {
                int caster_index = state->view_caster_indices[view->caster_first + c];
                if (caster_index < 0 || caster_index >= state->caster_count) {
                    continue;
                }
                const shadow_caster_t *caster = &state->casters[caster_index];
                Com_Printf("      caster[%d] ent=%u src=%u dyn=%d anim=%d flags=%016"PRIx64" bounds=(%.1f %.1f %.1f)-(%.1f %.1f %.1f)\n",
                           caster_index, caster->entity_id,
                           caster->source_index, caster->dynamic ? 1 : 0,
                           caster->animated ? 1 : 0, caster->flags,
                           caster->bounds[0][0], caster->bounds[0][1],
                           caster->bounds[0][2], caster->bounds[1][0],
                           caster->bounds[1][1], caster->bounds[1][2]);
            }
            if (view->caster_count > print_count) {
                Com_Printf("      ... %d more casters\n",
                           view->caster_count - print_count);
            }
        }
    }
    Com_Printf("------------------------------\n");
}

void ShadowFrontend_Report(const shadow_frontend_state_t *state,
                           const shadow_frontend_policy_t *policy,
                           const shadow_backend_ops_t *backend)
{
    if (!state) {
        Com_Printf("Shadow frontend is not initialized.\n");
        return;
    }

    const shadow_frontend_stats_t *s = &state->stats;
    const r_map_lighting_info_t *ml = R_MapLights_GetLastInfo();
    const r_gi_grid_t *gi = R_MapLights_GetGiGrid();

    Com_Printf("==== REND-11 Lighting & Shadow Report ====\n");
    Com_Printf("backend=%s materialization=%s frame=%u dt=%.2fms\n",
               backend && backend->backend_name ? backend->backend_name : "<none>",
               backend && backend->describe_materialization
                   ? backend->describe_materialization(backend->userdata)
                   : "<unreported>",
               state->frame_number, state->dt_sec * 1000.0);
    if (ml) {
        Com_Printf("lighting mode=%s sun=%s src=%s dir=(%.2f %.2f %.2f) color=(%.2f %.2f %.2f) intensity=%.2f\n",
                   R_LightingMode_Name(ml->mode),
                   ml->sun_active ? "on" : "off",
                   R_SunSource_Name(ml->sun_source),
                   ml->sun_dir[0], ml->sun_dir[1], ml->sun_dir[2],
                   ml->sun_color[0], ml->sun_color[1], ml->sun_color[2],
                   ml->sun_intensity);
        Com_Printf("map_lights entity=%u emissive=%u sidecar=%u injected=%u sky_faces=%u build=%.2fms\n",
                   ml->entity_light_count, ml->emissive_light_count,
                   ml->sidecar_light_count, ml->injected_light_count,
                   ml->sky_face_count, ml->build_ms);
        Com_Printf("gi mode=%d strength=%.2f direct_scale=%.2f grid=%s(%ux%ux%u gen=%u) ssao=%d(str=%.2f rad=%.1f)\n",
                   ml->gi_mode, ml->gi_strength, ml->direct_scale,
                   (gi && gi->valid) ? "ready" : "inactive",
                   (unsigned)R_GI_GRID_X, (unsigned)R_GI_GRID_Y, (unsigned)R_GI_GRID_Z,
                   gi ? gi->generation : 0u,
                   ml->ssao_mode, ml->ssao_strength, ml->ssao_radius);
    }
    if (policy) {
        Com_Printf("shadows enabled=%d filter=%s max_lights=%d base_res=%d max_res=%d sun_angle=%.2fdeg\n",
                   policy->enabled ? 1 : 0,
                   ShadowFrontend_FilterName(policy->filter_family),
                   policy->max_lights, policy->default_resolution,
                   policy->max_resolution, policy->sun_angle_deg);
        Com_Printf("csm cascades=%d stable_near=%d far_map=%d far_cached=%d residency=%.2fs idle_release=%.1fs\n",
                   policy->sun_cascades, policy->csm_stable_cascades,
                   policy->csm_far_map ? 1 : 0, s->far_cascade_cached,
                   policy->residency_sec, policy->idle_release_sec);
    }
    int resident_pages = 0;
    for (int i = 0; i < SHADOW_FRONTEND_MAX_RESIDENT_PAGES; i++) {
        if (state->resident[i].valid) {
            resident_pages++;
        }
    }
    Com_Printf("atlas used=%.2f/%.2f MPix halves=%d handbacks=%d pages_resident=%d evictions=%d idle_releases=%d\n",
               (double)s->atlas_used_texels / 1000000.0,
               (double)s->atlas_budget_texels / 1000000.0,
               s->atlas_tile_halves, s->atlas_tile_handbacks,
               resident_pages, s->evictions, s->idle_vram_releases);
    Com_Printf("frame lights=%d/%d views=%d dirtied=%d reused=%d rendered=%d dynamic_only=%d deferred=%d\n",
               s->selected_lights, s->candidate_lights, s->views,
               s->dirtied_views, s->reused_views, s->backend_rendered_views,
               s->dynamic_only_views, s->deferred_budget_views);
    Com_Printf("culling pvs2=%d area=%d cube_faces=%d offscreen_shadow_vol=%d fairness_promo=%d\n",
               s->pvs2_rejects, s->area_rejects, s->culled_cube_faces,
               s->offscreen_shadow_vol_culled, s->fairness_promotions);
    Com_Printf("perf13 adaptive=%d auto_budget=%d(step=%d trans=%u) perface=%d(reused=%d dirty=%d) dual_cube=%d(copyfree=%d)\n",
               (policy && policy->adaptive_res) ? 1 : 0,
               (policy && policy->auto_budget) ? 1 : 0,
               state->vram_budget_state.pressure_tier_step,
               state->vram_budget_state.transitions,
               (policy && policy->perface_cache) ? 1 : 0,
               s->perface_reused_faces, s->perface_dirty_faces,
               (policy && policy->dual_cube) ? 1 : 0,
               s->dual_cube_copyfree_views);
    Com_Printf("==========================================\n");
}
