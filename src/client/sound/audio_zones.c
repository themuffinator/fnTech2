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

#include "audio_zones.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_preset_names[AZB_PRESET_COUNT] = {
    "small-room",
    "room",
    "stone-room",
    "hallway",
    "hall",
    "outdoors",
    "underwater",
};

static const char *const k_material_names[AZB_MAT_COUNT] = {
    "unknown",
    "neutral",
    "stone",
    "metal",
    "liquid",
    "sky",
    "soft",
};

static const char *const k_curve_names[AZB_CURVE_COUNT] = {
    "smooth",
    "linear",
    "ease-in",
    "ease-out",
};

static bool azb_streq_ci(const char *a, const char *b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static float azb_clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void azb_set_err(char *buf, size_t sz, const char *msg)
{
    if (buf && sz > 0) {
        snprintf(buf, sz, "%s", msg ? msg : "unknown error");
    }
}

const char *AZB_PresetName(int preset)
{
    if (preset >= 0 && preset < AZB_PRESET_COUNT)
        return k_preset_names[preset];
    return "room";
}

const char *AZB_MaterialName(int mat)
{
    if (mat >= 0 && mat < AZB_MAT_COUNT)
        return k_material_names[mat];
    return "unknown";
}

const char *AZB_CurveName(int curve)
{
    if (curve >= 0 && curve < AZB_CURVE_COUNT)
        return k_curve_names[curve];
    return "smooth";
}

int AZB_ParsePresetName(const char *name)
{
    for (int i = 0; i < AZB_PRESET_COUNT; i++) {
        if (azb_streq_ci(name, k_preset_names[i]))
            return i;
    }
    return -1;
}

int AZB_ParseMaterialName(const char *name)
{
    for (int i = 0; i < AZB_MAT_COUNT; i++) {
        if (azb_streq_ci(name, k_material_names[i]))
            return i;
    }
    return -1;
}

int AZB_ParseCurveName(const char *name)
{
    for (int i = 0; i < AZB_CURVE_COUNT; i++) {
        if (azb_streq_ci(name, k_curve_names[i]))
            return i;
    }
    return -1;
}

void AZB_FreeSet(azb_zone_set_t *set)
{
    if (!set)
        return;
    free(set->accel_boxes);
    free(set->zones);
    memset(set, 0, sizeof(*set));
}

static bool azb_read_u8(const uint8_t **cur, const uint8_t *end, uint8_t *out)
{
    if (!cur || !*cur || !end || *cur >= end)
        return false;
    *out = *(*cur)++;
    return true;
}

static bool azb_read_u16(const uint8_t **cur, const uint8_t *end, uint16_t *out)
{
    if (!cur || !*cur || !end || (size_t)(end - *cur) < 2u)
        return false;
    const uint8_t *p = *cur;
    *out = (uint16_t)p[0] | ((uint16_t)p[1] << 8u);
    *cur = p + 2;
    return true;
}

static bool azb_read_u32(const uint8_t **cur, const uint8_t *end, uint32_t *out)
{
    if (!cur || !*cur || !end || (size_t)(end - *cur) < 4u)
        return false;
    const uint8_t *p = *cur;
    *out = (uint32_t)p[0] |
           ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
    *cur = p + 4;
    return true;
}

static bool azb_read_i32(const uint8_t **cur, const uint8_t *end, int32_t *out)
{
    uint32_t u = 0;
    if (!azb_read_u32(cur, end, &u))
        return false;
    *out = (int32_t)u;
    return true;
}

static bool azb_read_f32(const uint8_t **cur, const uint8_t *end, float *out)
{
    uint32_t bits = 0;
    if (!azb_read_u32(cur, end, &bits))
        return false;
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    if (!isfinite(v))
        return false;
    *out = v;
    return true;
}

static bool azb_read_vec3(const uint8_t **cur, const uint8_t *end, float out[3])
{
    return azb_read_f32(cur, end, &out[0]) &&
           azb_read_f32(cur, end, &out[1]) &&
           azb_read_f32(cur, end, &out[2]);
}

static void azb_normalize_bounds(float mins[3], float maxs[3])
{
    for (int i = 0; i < 3; i++) {
        if (mins[i] > maxs[i]) {
            float tmp = mins[i];
            mins[i] = maxs[i];
            maxs[i] = tmp;
        }
    }
}

static azb_accel_box_t *azb_build_accel_boxes(const azb_zone_t *zones, uint32_t num_zones);

bool AZB_ParseBinary(const uint8_t *data, size_t len,
                     azb_zone_set_t *out_set,
                     char *err_buf, size_t err_size)
{
    if (!out_set) {
        azb_set_err(err_buf, err_size, "null output set");
        return false;
    }
    memset(out_set, 0, sizeof(*out_set));

    if (!data || len < 12u) {
        azb_set_err(err_buf, err_size, "truncated header");
        return false;
    }
    if (len > AZB_MAX_FILE_BYTES) {
        azb_set_err(err_buf, err_size, "file exceeds maximum 1 MiB limit");
        return false;
    }
    if (data[0] != AZB_MAGIC_0 || data[1] != AZB_MAGIC_1 ||
        data[2] != AZB_MAGIC_2 || data[3] != AZB_MAGIC_3) {
        azb_set_err(err_buf, err_size, "bad magic (expected FQAZ)");
        return false;
    }

    const uint8_t *cur = data + 4;
    const uint8_t *end = data + len;
    uint32_t version = 0;
    uint32_t zone_count = 0;
    if (!azb_read_u32(&cur, end, &version) || !azb_read_u32(&cur, end, &zone_count)) {
        azb_set_err(err_buf, err_size, "truncated header");
        return false;
    }
    if (version != AZB_VERSION_LEGACY &&
        version != AZB_VERSION_METADATA &&
        version != AZB_VERSION_PORTAL_TUNING) {
        azb_set_err(err_buf, err_size, "unsupported .azb version");
        return false;
    }
    if (zone_count == 0 || zone_count > AZB_MAX_ZONES) {
        azb_set_err(err_buf, err_size, zone_count == 0 ? "no zones" : "too many zones");
        return false;
    }

    azb_zone_t *zones = (azb_zone_t *)calloc(zone_count, sizeof(*zones));
    if (!zones) {
        azb_set_err(err_buf, err_size, "out of memory");
        return false;
    }

    for (uint32_t i = 0; i < zone_count; i++) {
        azb_zone_t *z = &zones[i];
        uint32_t preset_idx = 0;
        uint32_t trans_ms = 0;
        int32_t prio = 0;
        uint8_t name_len = 0;

        if (!azb_read_vec3(&cur, end, z->mins) ||
            !azb_read_vec3(&cur, end, z->maxs) ||
            !azb_read_u32(&cur, end, &preset_idx) ||
            !azb_read_f32(&cur, end, &z->reverb_gain) ||
            !azb_read_f32(&cur, end, &z->occlusion_multiplier) ||
            !azb_read_f32(&cur, end, &z->direct_lf) ||
            !azb_read_f32(&cur, end, &z->direct_hf) ||
            !azb_read_f32(&cur, end, &z->wet_lf) ||
            !azb_read_f32(&cur, end, &z->wet_hf) ||
            !azb_read_u32(&cur, end, &trans_ms) ||
            !azb_read_i32(&cur, end, &prio) ||
            !azb_read_u8(&cur, end, &name_len)) {
            azb_set_err(err_buf, err_size, "truncated zone record");
            goto fail;
        }

        if (preset_idx >= (uint32_t)AZB_PRESET_COUNT) {
            azb_set_err(err_buf, err_size, "unknown preset index");
            goto fail;
        }
        if (name_len == 0 || name_len > AZB_MAX_NAME_BYTES ||
            (size_t)(end - cur) < (size_t)name_len) {
            azb_set_err(err_buf, err_size, "invalid zone name length");
            goto fail;
        }

        azb_normalize_bounds(z->mins, z->maxs);
        if (z->mins[0] == z->maxs[0] || z->mins[1] == z->maxs[1] || z->mins[2] == z->maxs[2]) {
            azb_set_err(err_buf, err_size, "zero-volume zone bounds");
            goto fail;
        }

        z->preset = (int)preset_idx;
        z->reverb_gain = azb_clampf(z->reverb_gain, 0.0f, 4.0f);
        z->occlusion_multiplier = azb_clampf(z->occlusion_multiplier, 0.0f, 4.0f);
        z->direct_lf = azb_clampf(z->direct_lf, 0.0f, 1.0f);
        z->direct_hf = azb_clampf(z->direct_hf, 0.0f, 1.0f);
        z->wet_lf = azb_clampf(z->wet_lf, 0.0f, 1.0f);
        z->wet_hf = azb_clampf(z->wet_hf, 0.0f, 1.0f);
        z->transition_ms = (trans_ms > 10000u) ? 10000 : (int)trans_ms;
        z->priority = (int)prio;

        memcpy(z->name, cur, name_len);
        z->name[name_len] = '\0';
        cur += name_len;

        if (version >= AZB_VERSION_METADATA) {
            uint8_t mat_cls = 0;
            uint8_t flags = 0;
            uint16_t portal_count = 0;
            if (!azb_read_u8(&cur, end, &mat_cls) ||
                !azb_read_u8(&cur, end, &flags) ||
                !azb_read_u16(&cur, end, &portal_count)) {
                azb_set_err(err_buf, err_size, "truncated zone metadata");
                goto fail;
            }
            if (mat_cls >= (uint8_t)AZB_MAT_COUNT) {
                azb_set_err(err_buf, err_size, "unknown zone material class");
                goto fail;
            }
            if (portal_count > AZB_MAX_ZONE_PORTALS) {
                azb_set_err(err_buf, err_size, "too many zone portals");
                goto fail;
            }
            z->material_class = mat_cls;
            z->flags = (uint8_t)(flags & (AZB_FLAG_GENERATED | AZB_FLAG_OUTDOOR | AZB_FLAG_UNDERWATER));
            z->num_portals = portal_count;

            for (uint16_t p = 0; p < portal_count; p++) {
                azb_portal_t *zp = &z->portals[p];
                zp->blend_distance = AZB_DEFAULT_PORTAL_BLEND_DIST;
                zp->min_blend = AZB_DEFAULT_PORTAL_MIN_BLEND;
                zp->max_blend = AZB_DEFAULT_PORTAL_MAX_BLEND;
                zp->blend_curve = (uint8_t)AZB_CURVE_SMOOTH;

                if (!azb_read_u32(&cur, end, &zp->target_zone) ||
                    !azb_read_vec3(&cur, end, zp->mins) ||
                    !azb_read_vec3(&cur, end, zp->maxs) ||
                    !azb_read_f32(&cur, end, &zp->openness)) {
                    azb_set_err(err_buf, err_size, "truncated zone portal record");
                    goto fail;
                }
                if (version >= AZB_VERSION_PORTAL_TUNING) {
                    if (!azb_read_f32(&cur, end, &zp->blend_distance) ||
                        !azb_read_f32(&cur, end, &zp->min_blend) ||
                        !azb_read_f32(&cur, end, &zp->max_blend) ||
                        !azb_read_u8(&cur, end, &zp->blend_curve)) {
                        azb_set_err(err_buf, err_size, "truncated zone portal tuning");
                        goto fail;
                    }
                }
                if (zp->target_zone >= zone_count ||
                    zp->blend_curve >= (uint8_t)AZB_CURVE_COUNT) {
                    azb_set_err(err_buf, err_size, "invalid zone portal record");
                    goto fail;
                }
                azb_normalize_bounds(zp->mins, zp->maxs);
                zp->openness = azb_clampf(zp->openness, 0.0f, 1.0f);
                zp->blend_distance = azb_clampf(zp->blend_distance,
                                                AZB_MIN_PORTAL_BLEND_DIST,
                                                AZB_MAX_PORTAL_BLEND_DIST);
                zp->min_blend = azb_clampf(zp->min_blend, 0.0f, 1.0f);
                zp->max_blend = azb_clampf(zp->max_blend, 0.0f, 1.0f);
                if (zp->min_blend > zp->max_blend) {
                    float tmp = zp->min_blend;
                    zp->min_blend = zp->max_blend;
                    zp->max_blend = tmp;
                }
            }
        }
    }

    if (cur != end) {
        azb_set_err(err_buf, err_size, "trailing bytes after zone table");
        goto fail;
    }

    out_set->version = version;
    out_set->num_zones = zone_count;
    out_set->zones = zones;
    out_set->accel_boxes = azb_build_accel_boxes(zones, zone_count);
    return true;

fail:
    free(zones);
    return false;
}

typedef struct {
    uint8_t *data;
    size_t  len;
    size_t  cap;
    bool    oom;
} azb_writer_t;

typedef struct {
    uint32_t    zone_idx;
    int         priority;
    float       volume;
} azb_sort_key_t;

static int azb_cmp_accel_key(const void *a, const void *b)
{
    const azb_sort_key_t *ka = (const azb_sort_key_t *)a;
    const azb_sort_key_t *kb = (const azb_sort_key_t *)b;
    if (ka->priority != kb->priority)
        return (ka->priority > kb->priority) ? -1 : 1;
    if (ka->volume < kb->volume)
        return -1;
    if (ka->volume > kb->volume)
        return 1;
    return (ka->zone_idx < kb->zone_idx) ? -1 : (ka->zone_idx > kb->zone_idx ? 1 : 0);
}

static azb_accel_box_t *azb_build_accel_boxes(const azb_zone_t *zones, uint32_t num_zones)
{
    if (!zones || num_zones == 0)
        return NULL;
    azb_sort_key_t *keys = (azb_sort_key_t *)malloc((size_t)num_zones * sizeof(*keys));
    azb_accel_box_t *boxes = (azb_accel_box_t *)malloc((size_t)num_zones * sizeof(*boxes));
    if (!keys || !boxes) {
        free(keys);
        free(boxes);
        return NULL;
    }
    for (uint32_t i = 0; i < num_zones; i++) {
        keys[i].zone_idx = i;
        keys[i].priority = zones[i].priority;
        keys[i].volume = (zones[i].maxs[0] - zones[i].mins[0]) *
                         (zones[i].maxs[1] - zones[i].mins[1]) *
                         (zones[i].maxs[2] - zones[i].mins[2]);
    }
    qsort(keys, num_zones, sizeof(*keys), azb_cmp_accel_key);
    for (uint32_t i = 0; i < num_zones; i++) {
        uint32_t zi = keys[i].zone_idx;
        boxes[i].mins[0] = zones[zi].mins[0];
        boxes[i].mins[1] = zones[zi].mins[1];
        boxes[i].mins[2] = zones[zi].mins[2];
        boxes[i].maxs[0] = zones[zi].maxs[0];
        boxes[i].maxs[1] = zones[zi].maxs[1];
        boxes[i].maxs[2] = zones[zi].maxs[2];
        boxes[i].zone_idx = zi;
        boxes[i]._pad = 0;
    }
    free(keys);
    return boxes;
}

static void azb_w_reserve(azb_writer_t *w, size_t extra)
{
    if (w->oom)
        return;
    if (w->len + extra <= w->cap)
        return;
    size_t ncap = w->cap ? w->cap * 2 : 1024;
    while (ncap < w->len + extra)
        ncap *= 2;
    if (ncap > AZB_MAX_FILE_BYTES) {
        w->oom = true;
        return;
    }
    uint8_t *nb = (uint8_t *)realloc(w->data, ncap);
    if (!nb) {
        w->oom = true;
        return;
    }
    w->data = nb;
    w->cap = ncap;
}

static void azb_w_u8(azb_writer_t *w, uint8_t v)
{
    azb_w_reserve(w, 1);
    if (!w->oom) w->data[w->len++] = v;
}

static void azb_w_u16(azb_writer_t *w, uint16_t v)
{
    azb_w_reserve(w, 2);
    if (!w->oom) {
        w->data[w->len++] = (uint8_t)(v & 0xffu);
        w->data[w->len++] = (uint8_t)((v >> 8u) & 0xffu);
    }
}

static void azb_w_u32(azb_writer_t *w, uint32_t v)
{
    azb_w_reserve(w, 4);
    if (!w->oom) {
        w->data[w->len++] = (uint8_t)(v & 0xffu);
        w->data[w->len++] = (uint8_t)((v >> 8u) & 0xffu);
        w->data[w->len++] = (uint8_t)((v >> 16u) & 0xffu);
        w->data[w->len++] = (uint8_t)((v >> 24u) & 0xffu);
    }
}

static void azb_w_f32(azb_writer_t *w, float f)
{
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    azb_w_u32(w, bits);
}

static void azb_w_vec3(azb_writer_t *w, const float v[3])
{
    azb_w_f32(w, v[0]);
    azb_w_f32(w, v[1]);
    azb_w_f32(w, v[2]);
}

bool AZB_SerializeBinary(const azb_zone_set_t *set,
                         uint8_t **out_data, size_t *out_len)
{
    if (!set || !out_data || !out_len || !set->zones ||
        set->num_zones == 0 || set->num_zones > AZB_MAX_ZONES) {
        return false;
    }

    azb_writer_t w;
    memset(&w, 0, sizeof(w));

    azb_w_u8(&w, AZB_MAGIC_0);
    azb_w_u8(&w, AZB_MAGIC_1);
    azb_w_u8(&w, AZB_MAGIC_2);
    azb_w_u8(&w, AZB_MAGIC_3);
    azb_w_u32(&w, AZB_VERSION_CURRENT);
    azb_w_u32(&w, set->num_zones);

    for (uint32_t i = 0; i < set->num_zones; i++) {
        const azb_zone_t *z = &set->zones[i];
        size_t nlen = strlen(z->name);
        if (nlen == 0 || nlen > AZB_MAX_NAME_BYTES) {
            free(w.data);
            return false;
        }
        azb_w_vec3(&w, z->mins);
        azb_w_vec3(&w, z->maxs);
        azb_w_u32(&w, (uint32_t)z->preset);
        azb_w_f32(&w, z->reverb_gain);
        azb_w_f32(&w, z->occlusion_multiplier);
        azb_w_f32(&w, z->direct_lf);
        azb_w_f32(&w, z->direct_hf);
        azb_w_f32(&w, z->wet_lf);
        azb_w_f32(&w, z->wet_hf);
        azb_w_u32(&w, (uint32_t)(z->transition_ms < 0 ? 0 : z->transition_ms));
        azb_w_u32(&w, (uint32_t)(int32_t)z->priority);
        azb_w_u8(&w, (uint8_t)nlen);
        azb_w_reserve(&w, nlen);
        if (!w.oom) {
            memcpy(w.data + w.len, z->name, nlen);
            w.len += nlen;
        }

        uint16_t pcount = z->num_portals;
        if (pcount > AZB_MAX_ZONE_PORTALS)
            pcount = AZB_MAX_ZONE_PORTALS;
        azb_w_u8(&w, z->material_class);
        azb_w_u8(&w, z->flags);
        azb_w_u16(&w, pcount);
        for (uint16_t p = 0; p < pcount; p++) {
            const azb_portal_t *zp = &z->portals[p];
            azb_w_u32(&w, zp->target_zone);
            azb_w_vec3(&w, zp->mins);
            azb_w_vec3(&w, zp->maxs);
            azb_w_f32(&w, zp->openness);
            azb_w_f32(&w, zp->blend_distance);
            azb_w_f32(&w, zp->min_blend);
            azb_w_f32(&w, zp->max_blend);
            azb_w_u8(&w, zp->blend_curve);
        }
    }

    if (w.oom) {
        free(w.data);
        return false;
    }

    *out_data = w.data;
    *out_len = w.len;
    return true;
}

static bool azb_zone_contains(const azb_zone_t *z, const float origin[3])
{
    return origin[0] >= z->mins[0] && origin[0] <= z->maxs[0] &&
           origin[1] >= z->mins[1] && origin[1] <= z->maxs[1] &&
           origin[2] >= z->mins[2] && origin[2] <= z->maxs[2];
}

static float azb_zone_volume(const azb_zone_t *z)
{
    return (z->maxs[0] - z->mins[0]) *
           (z->maxs[1] - z->mins[1]) *
           (z->maxs[2] - z->mins[2]);
}

static float azb_dist_to_bounds(const float origin[3], const float mins[3], const float maxs[3])
{
    float d2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        float d = 0.0f;
        if (origin[i] < mins[i]) d = mins[i] - origin[i];
        else if (origin[i] > maxs[i]) d = origin[i] - maxs[i];
        d2 += d * d;
    }
    return sqrtf(d2);
}

static float azb_portal_blend(const azb_portal_t *p, const float origin[3])
{
    if (p->openness <= 0.0f || p->blend_distance <= 0.0f)
        return 0.0f;
    float dist = azb_dist_to_bounds(origin, p->mins, p->maxs);
    if (dist >= p->blend_distance)
        return 0.0f;

    float prox = azb_clampf(1.0f - (dist / p->blend_distance), 0.0f, 1.0f);
    float shaped = prox;
    switch ((azb_portal_curve_t)p->blend_curve) {
    case AZB_CURVE_LINEAR:
        shaped = prox;
        break;
    case AZB_CURVE_EASE_IN:
        shaped = prox * prox;
        break;
    case AZB_CURVE_EASE_OUT: {
        float inv = 1.0f - prox;
        shaped = 1.0f - inv * inv;
        break;
    }
    case AZB_CURVE_SMOOTH:
    default:
        shaped = prox * prox * (3.0f - 2.0f * prox);
        break;
    }

    float inf = shaped * azb_clampf(p->openness, 0.0f, 1.0f);
    if (inf <= p->min_blend)
        return 0.0f;
    return azb_clampf(inf, 0.0f, p->max_blend);
}

bool AZB_Evaluate(const azb_zone_set_t *set,
                  const float origin[3],
                  azb_eval_result_t *out_eval)
{
    if (!out_eval)
        return false;
    memset(out_eval, 0, sizeof(*out_eval));

    if (!set || !set->zones || set->num_zones == 0 || !origin)
        return false;

    const azb_zone_t *best = NULL;

    if (set->accel_boxes) {
        /* Cache-compact 32-byte SoA AABBs pre-sorted by (priority DESC, volume ASC):
         * first containing box is guaranteed to be the winning zone. */
        const float ox = origin[0], oy = origin[1], oz = origin[2];
        const azb_accel_box_t *boxes = set->accel_boxes;
        for (uint32_t i = 0; i < set->num_zones; i++) {
            const azb_accel_box_t *b = &boxes[i];
            if (ox >= b->mins[0] && ox <= b->maxs[0] &&
                oy >= b->mins[1] && oy <= b->maxs[1] &&
                oz >= b->mins[2] && oz <= b->maxs[2]) {
                best = &set->zones[b->zone_idx];
                break;
            }
        }
    } else {
        float best_vol = 0.0f;
        for (uint32_t i = 0; i < set->num_zones; i++) {
            const azb_zone_t *z = &set->zones[i];
            if (!azb_zone_contains(z, origin))
                continue;
            float vol = azb_zone_volume(z);
            if (!best || z->priority > best->priority ||
                (z->priority == best->priority && vol < best_vol)) {
                best = z;
                best_vol = vol;
            }
        }
    }

    if (!best)
        return false;

    const azb_zone_t *target = NULL;
    float best_blend = 0.0f;
    for (uint16_t p = 0; p < best->num_portals; p++) {
        const azb_portal_t *zp = &best->portals[p];
        if (zp->target_zone >= set->num_zones)
            continue;
        const azb_zone_t *cand = &set->zones[zp->target_zone];
        if (cand == best)
            continue;
        float b = azb_portal_blend(zp, origin);
        if (b > best_blend) {
            best_blend = b;
            target = cand;
        }
    }

    out_eval->primary = best;
    out_eval->portal_target = (best_blend > 0.0f) ? target : NULL;
    out_eval->portal_blend = out_eval->portal_target ? best_blend : 0.0f;
    out_eval->primary_preset = best->preset;
    out_eval->secondary_preset = out_eval->portal_target ? out_eval->portal_target->preset : best->preset;
    out_eval->transition_ms = best->transition_ms;
    out_eval->is_outdoor = (best->flags & AZB_FLAG_OUTDOOR) != 0 || best->preset == AZB_PRESET_OUTDOORS;
    out_eval->is_underwater = (best->flags & AZB_FLAG_UNDERWATER) != 0 || best->preset == AZB_PRESET_UNDERWATER;

    if (out_eval->portal_target) {
        float t = out_eval->portal_blend;
        const azb_zone_t *b = out_eval->portal_target;
        out_eval->reverb_gain = best->reverb_gain + (b->reverb_gain - best->reverb_gain) * t;
        out_eval->occlusion_multiplier = best->occlusion_multiplier + (b->occlusion_multiplier - best->occlusion_multiplier) * t;
        out_eval->direct_lf = best->direct_lf + (b->direct_lf - best->direct_lf) * t;
        out_eval->direct_hf = best->direct_hf + (b->direct_hf - best->direct_hf) * t;
        out_eval->wet_lf = best->wet_lf + (b->wet_lf - best->wet_lf) * t;
        out_eval->wet_hf = best->wet_hf + (b->wet_hf - best->wet_hf) * t;
    } else {
        out_eval->reverb_gain = best->reverb_gain;
        out_eval->occlusion_multiplier = best->occlusion_multiplier;
        out_eval->direct_lf = best->direct_lf;
        out_eval->direct_hf = best->direct_hf;
        out_eval->wet_lf = best->wet_lf;
        out_eval->wet_hf = best->wet_hf;
    }

    return true;
}

void AZB_AuditWithPoints(const azb_zone_set_t *set,
                         int sample_budget,
                         const float (*playable_pts)[3],
                         size_t num_playable_pts,
                         azb_audit_report_t *out_report)
{
    if (!out_report)
        return;
    memset(out_report, 0, sizeof(*out_report));

    if (!set || !set->zones || set->num_zones == 0)
        return;

    out_report->num_zones = set->num_zones;
    for (int a = 0; a < 3; a++) {
        out_report->bounds_mins[a] = set->zones[0].mins[a];
        out_report->bounds_maxs[a] = set->zones[0].maxs[a];
    }

    for (uint32_t i = 0; i < set->num_zones; i++) {
        const azb_zone_t *z = &set->zones[i];
        for (int a = 0; a < 3; a++) {
            if (z->mins[a] < out_report->bounds_mins[a]) out_report->bounds_mins[a] = z->mins[a];
            if (z->maxs[a] > out_report->bounds_maxs[a]) out_report->bounds_maxs[a] = z->maxs[a];
        }
        out_report->total_portals += z->num_portals;
        for (uint16_t p = 0; p < z->num_portals; p++) {
            uint32_t tgt = z->portals[p].target_zone;
            if (tgt >= set->num_zones) {
                out_report->non_reciprocal_portals++;
                continue;
            }
            const azb_zone_t *tz = &set->zones[tgt];
            bool found_back = false;
            for (uint16_t q = 0; q < tz->num_portals; q++) {
                if (tz->portals[q].target_zone == i) {
                    found_back = true;
                    break;
                }
            }
            if (!found_back)
                out_report->non_reciprocal_portals++;
        }
    }

    float total_vol = (out_report->bounds_maxs[0] - out_report->bounds_mins[0]) *
                      (out_report->bounds_maxs[1] - out_report->bounds_mins[1]) *
                      (out_report->bounds_maxs[2] - out_report->bounds_mins[2]);
    if (total_vol > 1.0f && set->num_zones > 1u) {
        for (uint32_t i = 0; i < set->num_zones; i++) {
            if (azb_zone_volume(&set->zones[i]) > total_vol * 0.5f)
                out_report->oversized_zones++;
        }
    }

    if (sample_budget <= 0)
        sample_budget = 512;
    int side = (int)cbrtf((float)sample_budget);
    if (side < 2) side = 2;
    if (side > 32) side = 32;

    uint32_t tested = 0;
    uint32_t covered = 0;
    for (int ix = 0; ix < side; ix++) {
        float fx = ((float)ix + 0.5f) / (float)side;
        float x = out_report->bounds_mins[0] + fx * (out_report->bounds_maxs[0] - out_report->bounds_mins[0]);
        for (int iy = 0; iy < side; iy++) {
            float fy = ((float)iy + 0.5f) / (float)side;
            float y = out_report->bounds_mins[1] + fy * (out_report->bounds_maxs[1] - out_report->bounds_mins[1]);
            for (int iz = 0; iz < side; iz++) {
                float fz = ((float)iz + 0.5f) / (float)side;
                float z = out_report->bounds_mins[2] + fz * (out_report->bounds_maxs[2] - out_report->bounds_mins[2]);
                float pt[3] = { x, y, z };
                azb_eval_result_t ev;
                tested++;
                if (AZB_Evaluate(set, pt, &ev))
                    covered++;
            }
        }
    }
    out_report->samples_tested = tested;
    out_report->samples_covered = covered;
    out_report->coverage_ratio = tested ? ((float)covered / (float)tested) : 0.0f;

    if (playable_pts && num_playable_pts > 0) {
        uint32_t p_tested = 0;
        uint32_t p_covered = 0;
        for (size_t i = 0; i < num_playable_pts; i++) {
            azb_eval_result_t ev;
            p_tested++;
            if (AZB_Evaluate(set, playable_pts[i], &ev))
                p_covered++;
        }
        out_report->playable_samples_tested = p_tested;
        out_report->playable_samples_covered = p_covered;
        out_report->playable_coverage_ratio = p_tested ? ((float)p_covered / (float)p_tested) : 0.0f;
    }
}

void AZB_Audit(const azb_zone_set_t *set,
               int sample_budget,
               azb_audit_report_t *out_report)
{
    AZB_AuditWithPoints(set, sample_budget, NULL, 0, out_report);
}
