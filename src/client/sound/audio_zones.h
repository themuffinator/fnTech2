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
 * BSP Acoustic Zone (.azb) binary format & runtime evaluator (AUD-03).
 *
 * Clean-room C99 implementation compatible with fnTech3's FQAZ v1/v2/v3
 * binary sidecar layout (GPL-2.0-or-later). Supports strict bounds/malformed-
 * input validation, priority + smallest-volume zone selection, and portal
 * crossfade blending between adjacent rooms.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AZB_MAGIC_0                     'F'
#define AZB_MAGIC_1                     'Q'
#define AZB_MAGIC_2                     'A'
#define AZB_MAGIC_3                     'Z'

#define AZB_VERSION_LEGACY              1u
#define AZB_VERSION_METADATA            2u
#define AZB_VERSION_PORTAL_TUNING       3u
#define AZB_VERSION_CURRENT             AZB_VERSION_PORTAL_TUNING

#define AZB_MAX_ZONES                   1024u
#define AZB_MAX_ZONE_PORTALS            16u
#define AZB_MAX_NAME_BYTES              63u
#define AZB_MAX_FILE_BYTES              (1024u * 1024u)
#define AZB_DEFAULT_TRANSITION_MS       650u
#define AZB_DEFAULT_PORTAL_BLEND_DIST   192.0f
#define AZB_MIN_PORTAL_BLEND_DIST       1.0f
#define AZB_MAX_PORTAL_BLEND_DIST       4096.0f
#define AZB_DEFAULT_PORTAL_MIN_BLEND    0.02f
#define AZB_DEFAULT_PORTAL_MAX_BLEND    0.45f

typedef enum {
    AZB_PRESET_SMALL_ROOM   = 0,
    AZB_PRESET_ROOM         = 1,
    AZB_PRESET_STONE_ROOM   = 2,
    AZB_PRESET_HALLWAY      = 3,
    AZB_PRESET_HALL         = 4,
    AZB_PRESET_OUTDOORS     = 5,
    AZB_PRESET_UNDERWATER   = 6,
    AZB_PRESET_COUNT
} azb_preset_t;

typedef enum {
    AZB_MAT_UNKNOWN = 0,
    AZB_MAT_NEUTRAL = 1,
    AZB_MAT_STONE   = 2,
    AZB_MAT_METAL   = 3,
    AZB_MAT_LIQUID  = 4,
    AZB_MAT_SKY     = 5,
    AZB_MAT_SOFT    = 6,
    AZB_MAT_COUNT
} azb_material_t;

enum {
    AZB_FLAG_GENERATED  = (1u << 0),
    AZB_FLAG_OUTDOOR    = (1u << 1),
    AZB_FLAG_UNDERWATER = (1u << 2),
};

typedef enum {
    AZB_CURVE_SMOOTH    = 0,
    AZB_CURVE_LINEAR    = 1,
    AZB_CURVE_EASE_IN   = 2,
    AZB_CURVE_EASE_OUT  = 3,
    AZB_CURVE_COUNT
} azb_portal_curve_t;

typedef struct {
    uint32_t    target_zone;
    float       mins[3];
    float       maxs[3];
    float       openness;
    float       blend_distance;
    float       min_blend;
    float       max_blend;
    uint8_t     blend_curve;
} azb_portal_t;

typedef struct {
    float           mins[3];
    float           maxs[3];
    int             preset;
    float           reverb_gain;
    float           occlusion_multiplier;
    float           direct_lf;
    float           direct_hf;
    float           wet_lf;
    float           wet_hf;
    int             transition_ms;
    int             priority;
    uint8_t         material_class;
    uint8_t         flags;
    char            name[AZB_MAX_NAME_BYTES + 1];
    uint16_t        num_portals;
    azb_portal_t    portals[AZB_MAX_ZONE_PORTALS];
} azb_zone_t;

typedef struct {
    float       mins[3];
    float       maxs[3];
    uint32_t    zone_idx;
    uint32_t    _pad;
} azb_accel_box_t;

typedef struct {
    uint32_t        version;
    uint32_t        num_zones;
    azb_zone_t      *zones;
    azb_accel_box_t *accel_boxes; /* pre-sorted (priority DESC, volume ASC) for cache-compact O(k) early-exit */
} azb_zone_set_t;

typedef struct {
    const azb_zone_t    *primary;
    const azb_zone_t    *portal_target;
    float               portal_blend;
    int                 primary_preset;
    int                 secondary_preset;
    float               reverb_gain;
    float               occlusion_multiplier;
    float               direct_lf;
    float               direct_hf;
    float               wet_lf;
    float               wet_hf;
    int                 transition_ms;
    bool                is_outdoor;
    bool                is_underwater;
} azb_eval_result_t;

typedef struct {
    uint32_t    num_zones;
    uint32_t    total_portals;
    uint32_t    non_reciprocal_portals;
    uint32_t    oversized_zones;
    uint32_t    samples_tested;
    uint32_t    samples_covered;
    float       coverage_ratio;
    /* AUD-05: Leaf-centric playable-space coverage metrics when BSP leaves are supplied */
    uint32_t    playable_samples_tested;
    uint32_t    playable_samples_covered;
    float       playable_coverage_ratio;
    float       bounds_mins[3];
    float       bounds_maxs[3];
} azb_audit_report_t;

const char *AZB_PresetName(int preset);
const char *AZB_MaterialName(int mat);
const char *AZB_CurveName(int curve);
int AZB_ParsePresetName(const char *name);
int AZB_ParseMaterialName(const char *name);
int AZB_ParseCurveName(const char *name);

void AZB_FreeSet(azb_zone_set_t *set);

/* Strict bounds-checked FQAZ v1/v2/v3 parser. Rejects truncated, oversize,
 * NaN/Inf, invalid preset/material/curve, zero-volume, out-of-range portal,
 * or trailing-byte inputs cleanly without leaking memory. */
bool AZB_ParseBinary(const uint8_t *data, size_t len,
                     azb_zone_set_t *out_set,
                     char *err_buf, size_t err_size);

/* Serialize a validated zone set to FQAZ v3 binary format (caller frees *out_data via free()). */
bool AZB_SerializeBinary(const azb_zone_set_t *set,
                         uint8_t **out_data, size_t *out_len);

/* Evaluate active zone + best portal blend for a listener position. */
bool AZB_Evaluate(const azb_zone_set_t *set,
                  const float origin[3],
                  azb_eval_result_t *out_eval);

/* Deterministic coverage, scale, and portal reciprocity audit. */
void AZB_Audit(const azb_zone_set_t *set,
               int sample_budget,
               azb_audit_report_t *out_report);

/* AUD-05: Extended audit additionally measuring coverage over explicit playable-space
 * points (e.g. non-solid BSP leaf centers) separate from global AABB sky/void corners. */
void AZB_AuditWithPoints(const azb_zone_set_t *set,
                         int sample_budget,
                         const float (*playable_pts)[3],
                         size_t num_playable_pts,
                         azb_audit_report_t *out_report);

#ifdef __cplusplus
}
#endif
