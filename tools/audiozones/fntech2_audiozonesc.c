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
 * fntech2-audiozonesc — Offline BSP Acoustic Zone Compiler & Auditor (AUD-03)
 *
 * Clean-room standalone CLI tool compiling hand-authored .audiozones text files
 * and/or analyzing id Tech 2 (Q2 IBSP v38, Q2RE QBSP) and Quake 1 (BSP29, 2PSB,
 * BSP2) geometry into validated FQAZ v3 .azb acoustic zone sidecars.
 */

#include "client/sound/audio_zones.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8u);
}

static int16_t rd_i16(const uint8_t *p)
{
    return (int16_t)rd_u16(p);
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

static int32_t rd_i32(const uint8_t *p)
{
    return (int32_t)rd_u32(p);
}

static float rd_f32(const uint8_t *p)
{
    uint32_t u = rd_u32(p);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static bool streq_ci(const char *a, const char *b)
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

static bool contains_ci(const char *hay, const char *needle)
{
    if (!hay || !needle || !*needle) return false;
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == n)
            return true;
    }
    return false;
}

static float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint8_t *read_entire_file(const char *path, size_t *out_len)
{
    *out_len = 0;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 256L * 1024L * 1024L) {
        fclose(fp);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[sz] = 0;
    fclose(fp);
    *out_len = (size_t)sz;
    return buf;
}

static bool write_entire_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return false;
    bool ok = (fwrite(data, 1, len, fp) == len);
    if (fclose(fp) != 0)
        ok = false;
    return ok;
}

/* -------------------------------------------------------------------------
 * Hand-authored .audiozones text parser
 * ------------------------------------------------------------------------- */

typedef struct {
    const char  *p;
    const char  *end;
} text_cursor_t;

static void skip_ws_and_comments(text_cursor_t *c)
{
    while (c->p < c->end) {
        if (isspace((unsigned char)*c->p)) {
            c->p++;
        } else if (c->p + 1 < c->end && c->p[0] == '/' && c->p[1] == '/') {
            c->p += 2;
            while (c->p < c->end && *c->p != '\n')
                c->p++;
        } else if (*c->p == '#') {
            while (c->p < c->end && *c->p != '\n')
                c->p++;
        } else {
            break;
        }
    }
}

static bool next_token(text_cursor_t *c, char *out, size_t out_sz)
{
    skip_ws_and_comments(c);
    if (c->p >= c->end)
        return false;

    size_t n = 0;
    if (*c->p == '"') {
        c->p++;
        while (c->p < c->end && *c->p != '"') {
            if (n + 1 < out_sz)
                out[n++] = *c->p;
            c->p++;
        }
        if (c->p < c->end && *c->p == '"')
            c->p++;
        out[n] = '\0';
        return true;
    }

    if (*c->p == '{' || *c->p == '}') {
        if (out_sz >= 2) {
            out[0] = *c->p;
            out[1] = '\0';
        }
        c->p++;
        return true;
    }

    while (c->p < c->end && !isspace((unsigned char)*c->p) &&
           *c->p != '{' && *c->p != '}' && *c->p != '"') {
        if (n + 1 < out_sz)
            out[n++] = *c->p;
        c->p++;
    }
    out[n] = '\0';
    return n > 0;
}

typedef struct {
    char            target_name[AZB_MAX_NAME_BYTES + 1];
    int             target_index;
    azb_portal_t    portal;
} pending_portal_t;

typedef struct {
    azb_zone_t          zone;
    int                 num_pending;
    pending_portal_t    pending[AZB_MAX_ZONE_PORTALS];
} parsed_zone_t;

static bool parse_audiozones_text(const char *text, size_t len,
                                  azb_zone_set_t *out_set,
                                  char *err, size_t err_sz)
{
    text_cursor_t cur = { text, text + len };
    char tok[128];

    parsed_zone_t *list = (parsed_zone_t *)calloc(AZB_MAX_ZONES, sizeof(*list));
    if (!list) {
        snprintf(err, err_sz, "out of memory");
        return false;
    }
    uint32_t count = 0;

    while (next_token(&cur, tok, sizeof(tok))) {
        if (streq_ci(tok, "audiozones")) {
            next_token(&cur, tok, sizeof(tok)); /* version number */
            continue;
        }
        if (!streq_ci(tok, "zone")) {
            snprintf(err, err_sz, "unexpected top-level token '%s'", tok);
            free(list);
            return false;
        }
        if (count >= AZB_MAX_ZONES) {
            snprintf(err, err_sz, "exceeded max zones (%u)", AZB_MAX_ZONES);
            free(list);
            return false;
        }

        parsed_zone_t *pz = &list[count];
        azb_zone_t *z = &pz->zone;
        z->preset = AZB_PRESET_ROOM;
        z->reverb_gain = 1.0f;
        z->occlusion_multiplier = 1.0f;
        z->direct_lf = 1.0f;
        z->direct_hf = 1.0f;
        z->wet_lf = 1.0f;
        z->wet_hf = 1.0f;
        z->transition_ms = (int)AZB_DEFAULT_TRANSITION_MS;
        z->priority = 0;
        z->material_class = (uint8_t)AZB_MAT_UNKNOWN;

        if (!next_token(&cur, tok, sizeof(tok))) {
            snprintf(err, err_sz, "missing zone name");
            free(list);
            return false;
        }
        snprintf(z->name, sizeof(z->name), "%.63s", tok);

        if (!next_token(&cur, tok, sizeof(tok)) || strcmp(tok, "{") != 0) {
            snprintf(err, err_sz, "expected '{' after zone '%s'", z->name);
            free(list);
            return false;
        }

        bool has_bounds = false;
        while (next_token(&cur, tok, sizeof(tok))) {
            if (strcmp(tok, "}") == 0)
                break;

            if (streq_ci(tok, "bounds")) {
                float vals[6];
                for (int i = 0; i < 6; i++) {
                    if (!next_token(&cur, tok, sizeof(tok))) {
                        snprintf(err, err_sz, "truncated bounds in zone '%s'", z->name);
                        free(list);
                        return false;
                    }
                    vals[i] = (float)atof(tok);
                }
                z->mins[0] = vals[0]; z->mins[1] = vals[1]; z->mins[2] = vals[2];
                z->maxs[0] = vals[3]; z->maxs[1] = vals[4]; z->maxs[2] = vals[5];
                has_bounds = true;
            } else if (streq_ci(tok, "environment") || streq_ci(tok, "preset")) {
                if (next_token(&cur, tok, sizeof(tok))) {
                    int p = AZB_ParsePresetName(tok);
                    if (p >= 0) z->preset = p;
                }
            } else if (streq_ci(tok, "material")) {
                if (next_token(&cur, tok, sizeof(tok))) {
                    int m = AZB_ParseMaterialName(tok);
                    if (m >= 0) z->material_class = (uint8_t)m;
                }
            } else if (streq_ci(tok, "flag")) {
                if (next_token(&cur, tok, sizeof(tok))) {
                    if (streq_ci(tok, "outdoor")) z->flags |= AZB_FLAG_OUTDOOR;
                    else if (streq_ci(tok, "underwater")) z->flags |= AZB_FLAG_UNDERWATER;
                }
            } else if (streq_ci(tok, "outdoor")) {
                if (next_token(&cur, tok, sizeof(tok)) && (streq_ci(tok, "true") || strcmp(tok, "1") == 0))
                    z->flags |= AZB_FLAG_OUTDOOR;
            } else if (streq_ci(tok, "underwater")) {
                if (next_token(&cur, tok, sizeof(tok)) && (streq_ci(tok, "true") || strcmp(tok, "1") == 0))
                    z->flags |= AZB_FLAG_UNDERWATER;
            } else if (streq_ci(tok, "reverbGain")) {
                if (next_token(&cur, tok, sizeof(tok))) z->reverb_gain = clampf((float)atof(tok), 0.0f, 4.0f);
            } else if (streq_ci(tok, "occlusionMultiplier")) {
                if (next_token(&cur, tok, sizeof(tok))) z->occlusion_multiplier = clampf((float)atof(tok), 0.0f, 4.0f);
            } else if (streq_ci(tok, "lpfBias") || streq_ci(tok, "directHF")) {
                if (next_token(&cur, tok, sizeof(tok))) {
                    float v = clampf((float)atof(tok), 0.0f, 1.0f);
                    z->direct_hf = v;
                    z->wet_hf = v;
                }
            } else if (streq_ci(tok, "hpfBias") || streq_ci(tok, "directLF")) {
                if (next_token(&cur, tok, sizeof(tok))) {
                    float v = clampf((float)atof(tok), 0.0f, 1.0f);
                    z->direct_lf = v;
                    z->wet_lf = v;
                }
            } else if (streq_ci(tok, "transitionMs")) {
                if (next_token(&cur, tok, sizeof(tok))) z->transition_ms = atoi(tok);
            } else if (streq_ci(tok, "priority")) {
                if (next_token(&cur, tok, sizeof(tok))) z->priority = atoi(tok);
            } else if (streq_ci(tok, "portal")) {
                char pname[AZB_MAX_NAME_BYTES + 1] = { 0 };
                if (!next_token(&cur, tok, sizeof(tok))) {
                    snprintf(err, err_sz, "missing portal target in zone '%s'", z->name);
                    free(list);
                    return false;
                }
                snprintf(pname, sizeof(pname), "%.63s", tok);
                if (!next_token(&cur, tok, sizeof(tok)) || strcmp(tok, "{") != 0) {
                    snprintf(err, err_sz, "expected '{' in portal '%s'", pname);
                    free(list);
                    return false;
                }
                pending_portal_t pp;
                memset(&pp, 0, sizeof(pp));
                snprintf(pp.target_name, sizeof(pp.target_name), "%s", pname);
                pp.target_index = -1;
                pp.portal.openness = 0.5f;
                pp.portal.blend_distance = AZB_DEFAULT_PORTAL_BLEND_DIST;
                pp.portal.min_blend = AZB_DEFAULT_PORTAL_MIN_BLEND;
                pp.portal.max_blend = AZB_DEFAULT_PORTAL_MAX_BLEND;
                pp.portal.blend_curve = (uint8_t)AZB_CURVE_SMOOTH;

                while (next_token(&cur, tok, sizeof(tok))) {
                    if (strcmp(tok, "}") == 0)
                        break;
                    if (streq_ci(tok, "bounds")) {
                        float vals[6] = { 0 };
                        int read_n = 0;
                        for (; read_n < 6 && next_token(&cur, tok, sizeof(tok)); read_n++)
                            vals[read_n] = (float)atof(tok);
                        if (read_n == 6) {
                            pp.portal.mins[0] = vals[0]; pp.portal.mins[1] = vals[1]; pp.portal.mins[2] = vals[2];
                            pp.portal.maxs[0] = vals[3]; pp.portal.maxs[1] = vals[4]; pp.portal.maxs[2] = vals[5];
                        }
                    } else if (streq_ci(tok, "openness")) {
                        if (next_token(&cur, tok, sizeof(tok))) pp.portal.openness = clampf((float)atof(tok), 0.0f, 1.0f);
                    } else if (streq_ci(tok, "blendDistance")) {
                        if (next_token(&cur, tok, sizeof(tok))) pp.portal.blend_distance = clampf((float)atof(tok), AZB_MIN_PORTAL_BLEND_DIST, AZB_MAX_PORTAL_BLEND_DIST);
                    } else if (streq_ci(tok, "minBlend")) {
                        if (next_token(&cur, tok, sizeof(tok))) pp.portal.min_blend = clampf((float)atof(tok), 0.0f, 1.0f);
                    } else if (streq_ci(tok, "maxBlend")) {
                        if (next_token(&cur, tok, sizeof(tok))) pp.portal.max_blend = clampf((float)atof(tok), 0.0f, 1.0f);
                    } else if (streq_ci(tok, "curve")) {
                        if (next_token(&cur, tok, sizeof(tok))) {
                            int cv = AZB_ParseCurveName(tok);
                            if (cv >= 0) pp.portal.blend_curve = (uint8_t)cv;
                        }
                    } else if (streq_ci(tok, "targetZone")) {
                        if (next_token(&cur, tok, sizeof(tok))) pp.target_index = atoi(tok);
                    }
                }
                if (pz->num_pending < (int)AZB_MAX_ZONE_PORTALS) {
                    pz->pending[pz->num_pending++] = pp;
                }
            }
        }

        if (!has_bounds) {
            snprintf(err, err_sz, "zone '%s' is missing bounds", z->name);
            free(list);
            return false;
        }
        count++;
    }

    if (count == 0) {
        snprintf(err, err_sz, "no zones defined");
        free(list);
        return false;
    }

    azb_zone_t *zones = (azb_zone_t *)calloc(count, sizeof(*zones));
    if (!zones) {
        free(list);
        snprintf(err, err_sz, "out of memory");
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        zones[i] = list[i].zone;
        zones[i].num_portals = 0;
        for (int p = 0; p < list[i].num_pending; p++) {
            const pending_portal_t *pp = &list[i].pending[p];
            int target = pp->target_index;
            if (target < 0) {
                for (uint32_t k = 0; k < count; k++) {
                    if (streq_ci(list[k].zone.name, pp->target_name)) {
                        target = (int)k;
                        break;
                    }
                }
            }
            if (target >= 0 && (uint32_t)target < count && (uint32_t)target != i &&
                zones[i].num_portals < AZB_MAX_ZONE_PORTALS) {
                azb_portal_t portal = pp->portal;
                portal.target_zone = (uint32_t)target;
                zones[i].portals[zones[i].num_portals++] = portal;
            }
        }
    }

    free(list);
    out_set->version = AZB_VERSION_CURRENT;
    out_set->num_zones = count;
    out_set->zones = zones;
    return true;
}

/* -------------------------------------------------------------------------
 * Clean-room id Tech 2 (IBSP v38 / QBSP) & Quake 1 (BSP29 / 2PSB / BSP2)
 * Leaf-Region Acoustic Zone Generator
 * ------------------------------------------------------------------------- */

typedef struct {
    float       mins[3];
    float       maxs[3];
    float       leaf_volume;
    int         sky_votes;
    int         liquid_votes;
    int         metal_votes;
    int         stone_votes;
    int         soft_votes;
    bool        underwater;
    bool        alive;
} region_t;

static void vote_texture_material(const char *tex, uint32_t surf_flags, region_t *r)
{
    if (surf_flags & 0x04u) /* Q2 SURF_SKY */
        r->sky_votes += 4;
    if (surf_flags & 0x08u) /* Q2 SURF_WARP */
        r->liquid_votes += 3;

    if (!tex || !tex[0])
        return;

    if (contains_ci(tex, "sky"))
        r->sky_votes += 4;
    else if (contains_ci(tex, "water") || contains_ci(tex, "lava") || contains_ci(tex, "slime") || tex[0] == '*')
        r->liquid_votes += 3;
    else if (contains_ci(tex, "metal") || contains_ci(tex, "steel") || contains_ci(tex, "pipe") ||
             contains_ci(tex, "grate") || contains_ci(tex, "vent") || contains_ci(tex, "tech") ||
             contains_ci(tex, "plat") || contains_ci(tex, "door") || contains_ci(tex, "comp"))
        r->metal_votes += 2;
    else if (contains_ci(tex, "wood") || contains_ci(tex, "crate") || contains_ci(tex, "carpet") ||
             contains_ci(tex, "dirt") || contains_ci(tex, "grass") || contains_ci(tex, "snow") ||
             contains_ci(tex, "sand") || contains_ci(tex, "mud"))
        r->soft_votes += 2;
    else
        r->stone_votes += 1;
}

static float box_volume(const float mins[3], const float maxs[3])
{
    float dx = maxs[0] - mins[0];
    float dy = maxs[1] - mins[1];
    float dz = maxs[2] - mins[2];
    if (dx <= 0.0f || dy <= 0.0f || dz <= 0.0f)
        return 0.0f;
    return dx * dy * dz;
}

/* Compute contact area & quad between two axis-aligned boxes touching within eps. */
static float box_contact_quad(const float a_min[3], const float a_max[3],
                              const float b_min[3], const float b_max[3],
                              float eps,
                              float out_min[3], float out_max[3])
{
    int touch_axis = -1;
    float touch_coord = 0.0f;
    float o_min[3], o_max[3];

    for (int axis = 0; axis < 3; axis++) {
        o_min[axis] = fmaxf(a_min[axis], b_min[axis]);
        o_max[axis] = fminf(a_max[axis], b_max[axis]);
        float gap = o_min[axis] - o_max[axis];
        if (gap > eps)
            return 0.0f;
        if (gap >= -eps) {
            if (touch_axis >= 0)
                return 0.0f; /* edge/corner touch only */
            touch_axis = axis;
            touch_coord = 0.5f * (o_min[axis] + o_max[axis]);
        }
    }

    if (touch_axis < 0) {
        /* Slight overlap: pick narrowest overlap axis as interface */
        float best_thick = 1e30f;
        for (int axis = 0; axis < 3; axis++) {
            float thick = o_max[axis] - o_min[axis];
            if (thick < best_thick) {
                best_thick = thick;
                touch_axis = axis;
                touch_coord = 0.5f * (o_min[axis] + o_max[axis]);
            }
        }
    }

    int a1 = (touch_axis + 1) % 3;
    int a2 = (touch_axis + 2) % 3;
    float s1 = o_max[a1] - o_min[a1];
    float s2 = o_max[a2] - o_min[a2];
    if (s1 <= 4.0f || s2 <= 4.0f)
        return 0.0f;

    if (out_min && out_max) {
        out_min[0] = o_min[0]; out_min[1] = o_min[1]; out_min[2] = o_min[2];
        out_max[0] = o_max[0]; out_max[1] = o_max[1]; out_max[2] = o_max[2];
        out_min[touch_axis] = touch_coord;
        out_max[touch_axis] = touch_coord;
    }
    return s1 * s2;
}

static float smaller_face_area(const float a_min[3], const float a_max[3],
                               const float b_min[3], const float b_max[3],
                               const float q_min[3], const float q_max[3])
{
    int axis = 0;
    for (int i = 0; i < 3; i++) {
        if (fabsf(q_max[i] - q_min[i]) < 1e-3f) {
            axis = i;
            break;
        }
    }
    int a1 = (axis + 1) % 3;
    int a2 = (axis + 2) % 3;
    float area_a = (a_max[a1] - a_min[a1]) * (a_max[a2] - a_min[a2]);
    float area_b = (b_max[a1] - b_min[a1]) * (b_max[a2] - b_min[a2]);
    float m = fminf(area_a, area_b);
    return m > 1.0f ? m : 1.0f;
}

static bool extract_q2_leaves(const uint8_t *data, size_t len, bool is_qbsp,
                              region_t **out_regions, size_t *out_count,
                              char *err, size_t err_sz)
{
    /* Q2 IBSP / QBSP header: 4-byte magic + 4-byte version + 19 lumps (offset, length) */
    if (len < 8u + 19u * 8u) {
        snprintf(err, err_sz, "truncated Q2 BSP header");
        return false;
    }

    uint32_t tex_ofs  = rd_u32(data + 8 + 5 * 8);
    uint32_t tex_len  = rd_u32(data + 8 + 5 * 8 + 4);
    uint32_t face_ofs = rd_u32(data + 8 + 6 * 8);
    uint32_t face_len = rd_u32(data + 8 + 6 * 8 + 4);
    uint32_t leaf_ofs = rd_u32(data + 8 + 8 * 8);
    uint32_t leaf_len = rd_u32(data + 8 + 8 * 8 + 4);
    uint32_t lface_ofs = rd_u32(data + 8 + 9 * 8);
    uint32_t lface_len = rd_u32(data + 8 + 9 * 8 + 4);
    uint32_t mod_ofs  = rd_u32(data + 8 + 13 * 8);
    uint32_t mod_len  = rd_u32(data + 8 + 13 * 8 + 4);

    if (leaf_ofs > len || leaf_len > len - leaf_ofs ||
        tex_ofs > len || tex_len > len - tex_ofs ||
        face_ofs > len || face_len > len - face_ofs ||
        lface_ofs > len || lface_len > len - lface_ofs) {
        snprintf(err, err_sz, "Q2 BSP lump out of file bounds");
        return false;
    }

    float world_min[3] = { -16384.f, -16384.f, -16384.f };
    float world_max[3] = {  16384.f,  16384.f,  16384.f };
    if (mod_len >= 48u && mod_ofs <= len && 48u <= len - mod_ofs) {
        for (int i = 0; i < 3; i++) {
            world_min[i] = rd_f32(data + mod_ofs + i * 4);
            world_max[i] = rd_f32(data + mod_ofs + 12 + i * 4);
        }
    }

    const size_t leaf_stride = is_qbsp ? 52u : 28u;
    const size_t face_stride = is_qbsp ? 28u : 20u;
    const size_t lface_stride = is_qbsp ? 4u : 2u;
    const size_t tex_stride = 76u;

    size_t num_leafs = leaf_len / leaf_stride;
    size_t num_faces = face_len / face_stride;
    size_t num_lfaces = lface_len / lface_stride;
    size_t num_tex = tex_len / tex_stride;

    region_t *regs = (region_t *)calloc(num_leafs > 0 ? num_leafs : 1, sizeof(*regs));
    if (!regs) {
        snprintf(err, err_sz, "out of memory");
        return false;
    }

    size_t count = 0;
    for (size_t i = 1; i < num_leafs; i++) {
        const uint8_t *lp = data + leaf_ofs + i * leaf_stride;
        uint32_t contents = rd_u32(lp + 0);
        int32_t cluster = is_qbsp ? rd_i32(lp + 4) : (int32_t)rd_i16(lp + 4);
        if (cluster < 0)
            continue;
        if (contents & 1u) /* CONTENTS_SOLID */
            continue;

        region_t r;
        memset(&r, 0, sizeof(r));
        r.alive = true;
        r.underwater = (contents & (32u | 16u | 8u)) != 0; /* WATER | SLIME | LAVA */

        if (is_qbsp) {
            bool valid_coords = true;
            for (int a = 0; a < 3; a++) {
                float mn = rd_f32(lp + 12 + a * 4);
                float mx = rd_f32(lp + 24 + a * 4);
                if (!isfinite(mn) || !isfinite(mx)) {
                    valid_coords = false;
                    break;
                }
                r.mins[a] = clampf(mn, world_min[a], world_max[a]);
                r.maxs[a] = clampf(mx, world_min[a], world_max[a]);
            }
            if (!valid_coords)
                continue;
        } else {
            for (int a = 0; a < 3; a++) {
                r.mins[a] = clampf((float)rd_i16(lp + 8 + a * 2), world_min[a], world_max[a]);
                r.maxs[a] = clampf((float)rd_i16(lp + 14 + a * 2), world_min[a], world_max[a]);
            }
        }

        for (int a = 0; a < 3; a++) {
            if (r.mins[a] > r.maxs[a]) {
                float t = r.mins[a]; r.mins[a] = r.maxs[a]; r.maxs[a] = t;
            }
        }
        r.leaf_volume = box_volume(r.mins, r.maxs);
        if (r.leaf_volume < 64.0f)
            continue;

        uint32_t first_lf = is_qbsp ? rd_u32(lp + 36) : (uint32_t)rd_u16(lp + 20);
        uint32_t num_lf   = is_qbsp ? rd_u32(lp + 40) : (uint32_t)rd_u16(lp + 22);
        for (uint32_t k = 0; k < num_lf && first_lf + k < num_lfaces; k++) {
            const uint8_t *lfp = data + lface_ofs + (size_t)(first_lf + k) * lface_stride;
            uint32_t fidx = is_qbsp ? rd_u32(lfp) : (uint32_t)rd_u16(lfp);
            if (fidx >= num_faces)
                continue;
            const uint8_t *fp = data + face_ofs + (size_t)fidx * face_stride;
            int32_t tidx = is_qbsp ? rd_i32(fp + 16) : (int32_t)rd_i16(fp + 10);
            if (tidx < 0 || (size_t)tidx >= num_tex)
                continue;
            const uint8_t *tp = data + tex_ofs + (size_t)tidx * tex_stride;
            uint32_t sflags = rd_u32(tp + 32);
            char tname[33];
            memcpy(tname, tp + 40, 32);
            tname[32] = '\0';
            vote_texture_material(tname, sflags, &r);
        }

        regs[count++] = r;
    }

    *out_regions = regs;
    *out_count = count;
    return count > 0;
}

static bool extract_q1_leaves(const uint8_t *data, size_t len, uint32_t ident,
                              region_t **out_regions, size_t *out_count,
                              char *err, size_t err_sz)
{
    /* Q1 BSP29 / 2PSB / BSP2 header: 4-byte version/magic + 15 lumps */
    if (len < 4u + 15u * 8u) {
        snprintf(err, err_sz, "truncated Q1 BSP header");
        return false;
    }

    bool is_2psb = (ident == (uint32_t)('2' | ('P' << 8) | ('S' << 16) | ('B' << 24)));
    bool is_bsp2 = (ident == (uint32_t)('B' | ('S' << 8) | ('P' << 16) | ('2' << 24)));

    uint32_t miptex_ofs = rd_u32(data + 4 + 2 * 8);
    uint32_t miptex_len = rd_u32(data + 4 + 2 * 8 + 4);
    uint32_t tex_ofs    = rd_u32(data + 4 + 6 * 8);
    uint32_t tex_len    = rd_u32(data + 4 + 6 * 8 + 4);
    uint32_t face_ofs   = rd_u32(data + 4 + 7 * 8);
    uint32_t face_len   = rd_u32(data + 4 + 7 * 8 + 4);
    uint32_t leaf_ofs   = rd_u32(data + 4 + 10 * 8);
    uint32_t leaf_len   = rd_u32(data + 4 + 10 * 8 + 4);
    uint32_t mark_ofs   = rd_u32(data + 4 + 11 * 8);
    uint32_t mark_len   = rd_u32(data + 4 + 11 * 8 + 4);

    if (leaf_ofs > len || leaf_len > len - leaf_ofs ||
        tex_ofs > len || tex_len > len - tex_ofs ||
        face_ofs > len || face_len > len - face_ofs ||
        mark_ofs > len || mark_len > len - mark_ofs) {
        snprintf(err, err_sz, "Q1 BSP lump out of file bounds");
        return false;
    }

    const size_t leaf_stride = is_bsp2 ? 44u : (is_2psb ? 32u : 28u);
    const size_t face_stride = (is_bsp2 || is_2psb) ? 28u : 20u;
    const size_t mark_stride = (is_bsp2 || is_2psb) ? 4u : 2u;
    const size_t tex_stride = 40u;

    size_t num_leafs = leaf_len / leaf_stride;
    size_t num_faces = face_len / face_stride;
    size_t num_marks = mark_len / mark_stride;
    size_t num_tex = tex_len / tex_stride;

    uint32_t num_miptex = 0;
    if (miptex_len >= 4u && miptex_ofs <= len && miptex_len <= len - miptex_ofs) {
        num_miptex = rd_u32(data + miptex_ofs);
        if (num_miptex > (miptex_len - 4u) / 4u)
            num_miptex = 0;
    }

    region_t *regs = (region_t *)calloc(num_leafs > 0 ? num_leafs : 1, sizeof(*regs));
    if (!regs) {
        snprintf(err, err_sz, "out of memory");
        return false;
    }

    size_t count = 0;
    for (size_t i = 1; i < num_leafs; i++) {
        const uint8_t *lp = data + leaf_ofs + i * leaf_stride;
        int32_t contents = rd_i32(lp + 0);
        if (contents == -2) /* Q1 CONTENTS_SOLID */
            continue;

        region_t r;
        memset(&r, 0, sizeof(r));
        r.alive = true;
        r.underwater = (contents == -3 || contents == -4 || contents == -5); /* WATER/SLIME/LAVA */

        uint32_t first_m = 0, num_m = 0;
        if (is_bsp2) {
            bool valid_coords = true;
            for (int a = 0; a < 3; a++) {
                float mn = rd_f32(lp + 8 + a * 4);
                float mx = rd_f32(lp + 20 + a * 4);
                if (!isfinite(mn) || !isfinite(mx)) {
                    valid_coords = false;
                    break;
                }
                r.mins[a] = mn;
                r.maxs[a] = mx;
            }
            if (!valid_coords)
                continue;
            first_m = rd_u32(lp + 32);
            num_m = rd_u32(lp + 36);
        } else if (is_2psb) {
            for (int a = 0; a < 3; a++) {
                r.mins[a] = (float)rd_i16(lp + 8 + a * 2);
                r.maxs[a] = (float)rd_i16(lp + 14 + a * 2);
            }
            first_m = rd_u32(lp + 20);
            num_m = rd_u32(lp + 24);
        } else {
            for (int a = 0; a < 3; a++) {
                r.mins[a] = (float)rd_i16(lp + 8 + a * 2);
                r.maxs[a] = (float)rd_i16(lp + 14 + a * 2);
            }
            first_m = (uint32_t)rd_u16(lp + 20);
            num_m = (uint32_t)rd_u16(lp + 22);
        }

        for (int a = 0; a < 3; a++) {
            if (r.mins[a] > r.maxs[a]) {
                float t = r.mins[a]; r.mins[a] = r.maxs[a]; r.maxs[a] = t;
            }
        }
        r.leaf_volume = box_volume(r.mins, r.maxs);
        if (r.leaf_volume < 64.0f)
            continue;

        for (uint32_t k = 0; k < num_m && first_m + k < num_marks; k++) {
            const uint8_t *mp = data + mark_ofs + (size_t)(first_m + k) * mark_stride;
            uint32_t fidx = (is_bsp2 || is_2psb) ? rd_u32(mp) : (uint32_t)rd_u16(mp);
            if (fidx >= num_faces)
                continue;
            const uint8_t *fp = data + face_ofs + (size_t)fidx * face_stride;
            int32_t tidx = (is_bsp2 || is_2psb) ? rd_i32(fp + 16) : (int32_t)rd_i16(fp + 10);
            if (tidx < 0 || (size_t)tidx >= num_tex)
                continue;
            const uint8_t *tp = data + tex_ofs + (size_t)tidx * tex_stride;
            int32_t miptex = rd_i32(tp + 32);
            char tname[17] = { 0 };
            if (miptex >= 0 && (uint32_t)miptex < num_miptex) {
                int32_t rel = rd_i32(data + miptex_ofs + 4u + (size_t)miptex * 4u);
                if (rel >= 0 && miptex_len >= 16u && (uint32_t)rel <= miptex_len - 16u) {
                    memcpy(tname, data + miptex_ofs + (size_t)rel, 16);
                    tname[16] = '\0';
                }
            }
            vote_texture_material(tname, 0, &r);
        }

        regs[count++] = r;
    }

    *out_regions = regs;
    *out_count = count;
    return count > 0;
}

static int cmp_region_minx(const void *pa, const void *pb)
{
    const region_t *a = (const region_t *)pa;
    const region_t *b = (const region_t *)pb;
    if (a->alive != b->alive)
        return a->alive ? -1 : 1;
    if (a->mins[0] < b->mins[0]) return -1;
    if (a->mins[0] > b->mins[0]) return 1;
    if (a->mins[1] < b->mins[1]) return -1;
    if (a->mins[1] > b->mins[1]) return 1;
    return 0;
}

static void merge_regions(region_t *regs, size_t count, size_t max_zones)
{
    /* Multi-pass room-scale region merging: merge touching leaves with matching
     * liquid state whenever the combined AABB stays reasonably tight against
     * contained leaf volume, then coarsen if count > max_zones. */
    static const float fill_thresholds[] = { 0.72f, 0.56f, 0.42f, 0.28f, 0.16f };
    static const float open_thresholds[] = { 0.55f, 0.40f, 0.28f, 0.15f, 0.05f };

    size_t alive = count;
    for (size_t pass = 0; pass < sizeof(fill_thresholds) / sizeof(fill_thresholds[0]); pass++) {
        if (pass >= 3 && alive <= max_zones)
            break;

        bool any_merged = true;
        int rounds = 0;
        while (any_merged && rounds < 6) {
            any_merged = false;
            rounds++;
            /* Sort live regions by mins[0] for 1D sweep-and-prune */
            qsort(regs, count, sizeof(*regs), cmp_region_minx);
            size_t live_end = count;
            while (live_end > 0 && !regs[live_end - 1].alive)
                live_end--;

            for (size_t i = 0; i < live_end; i++) {
                if (!regs[i].alive) continue;
                int best_j = -1;
                float best_score = 0.0f;
                float max_x_limit = regs[i].maxs[0] + 4.0f;

                for (size_t j = i + 1; j < live_end; j++) {
                    if (!regs[j].alive) continue;
                    if (regs[j].mins[0] > max_x_limit)
                        break;
                    if (regs[i].underwater != regs[j].underwater) continue;

                    float qmin[3], qmax[3];
                    float area = box_contact_quad(regs[i].mins, regs[i].maxs,
                                                  regs[j].mins, regs[j].maxs,
                                                  4.0f, qmin, qmax);
                    if (area <= 0.0f) continue;

                    float face_area = smaller_face_area(regs[i].mins, regs[i].maxs,
                                                        regs[j].mins, regs[j].maxs,
                                                        qmin, qmax);
                    float openness = area / face_area;
                    if (openness < open_thresholds[pass]) continue;

                    float umin[3], umax[3];
                    for (int a = 0; a < 3; a++) {
                        umin[a] = fminf(regs[i].mins[a], regs[j].mins[a]);
                        umax[a] = fmaxf(regs[i].maxs[a], regs[j].maxs[a]);
                    }
                    float uvol = box_volume(umin, umax);
                    if (uvol <= 1.0f) continue;

                    /* Cap single room extent to keep distinct rooms separate */
                    if ((umax[0] - umin[0]) > 2048.f || (umax[1] - umin[1]) > 2048.f || (umax[2] - umin[2]) > 1536.f) {
                        if (alive <= max_zones) continue;
                    }

                    float fill = (regs[i].leaf_volume + regs[j].leaf_volume) / uvol;
                    if (fill < fill_thresholds[pass]) continue;

                    float score = openness * fill;
                    if (score > best_score) {
                        best_score = score;
                        best_j = (int)j;
                    }
                }

                if (best_j >= 0) {
                    region_t *a = &regs[i];
                    region_t *b = &regs[best_j];
                    for (int k = 0; k < 3; k++) {
                        a->mins[k] = fminf(a->mins[k], b->mins[k]);
                        a->maxs[k] = fmaxf(a->maxs[k], b->maxs[k]);
                    }
                    a->leaf_volume += b->leaf_volume;
                    a->sky_votes += b->sky_votes;
                    a->liquid_votes += b->liquid_votes;
                    a->metal_votes += b->metal_votes;
                    a->stone_votes += b->stone_votes;
                    a->soft_votes += b->soft_votes;
                    b->alive = false;
                    alive--;
                    any_merged = true;
                }
            }
        }
    }

    /* Hard cap to max_zones by merging smallest remaining touching/nearest pairs,
     * preserving underwater vs dry separation whenever a same-state partner exists. */
    while (alive > max_zones) {
        int best_i = -1, best_j = -1;
        float best_vol = 1e30f;
        for (size_t i = 0; i < count; i++) {
            if (!regs[i].alive) continue;
            float vi = box_volume(regs[i].mins, regs[i].maxs);
            if (vi < best_vol) {
                best_vol = vi;
                best_i = (int)i;
            }
        }
        if (best_i < 0) break;

        for (int allow_cross_liquid = 0; allow_cross_liquid < 2 && best_j < 0; allow_cross_liquid++) {
            float best_dist = 1e30f;
            for (size_t j = 0; j < count; j++) {
                if (!regs[j].alive || (int)j == best_i) continue;
                if (!allow_cross_liquid && regs[j].underwater != regs[best_i].underwater)
                    continue;
                float d2 = 0.0f;
                for (int k = 0; k < 3; k++) {
                    float ci = 0.5f * (regs[best_i].mins[k] + regs[best_i].maxs[k]);
                    float cj = 0.5f * (regs[j].mins[k] + regs[j].maxs[k]);
                    float d = ci - cj;
                    d2 += d * d;
                }
                if (d2 < best_dist) {
                    best_dist = d2;
                    best_j = (int)j;
                }
            }
        }
        if (best_j < 0) break;

        region_t *a = &regs[best_j];
        region_t *b = &regs[best_i];
        for (int k = 0; k < 3; k++) {
            a->mins[k] = fminf(a->mins[k], b->mins[k]);
            a->maxs[k] = fmaxf(a->maxs[k], b->maxs[k]);
        }
        a->leaf_volume += b->leaf_volume;
        a->sky_votes += b->sky_votes;
        a->liquid_votes += b->liquid_votes;
        a->metal_votes += b->metal_votes;
        a->stone_votes += b->stone_votes;
        a->soft_votes += b->soft_votes;
        b->alive = false;
        alive--;
    }
}

static bool extract_bsp_regions(const uint8_t *data, size_t len,
                                region_t **out_regs, size_t *out_count,
                                char *err, size_t err_sz)
{
    if (len < 16u) {
        snprintf(err, err_sz, "file too small to be a BSP");
        return false;
    }

    uint32_t ident = rd_u32(data);
    uint32_t ver = rd_u32(data + 4);
    bool ok = false;

    if (memcmp(data, "IBSP", 4) == 0 && ver == 38u) {
        ok = extract_q2_leaves(data, len, false, out_regs, out_count, err, err_sz);
    } else if (memcmp(data, "QBSP", 4) == 0 && ver == 38u) {
        ok = extract_q2_leaves(data, len, true, out_regs, out_count, err, err_sz);
    } else if (ident == 29u || memcmp(data, "2PSB", 4) == 0 || memcmp(data, "BSP2", 4) == 0) {
        ok = extract_q1_leaves(data, len, ident, out_regs, out_count, err, err_sz);
    } else {
        snprintf(err, err_sz, "unsupported BSP format (expected Q2 IBSP38/QBSP or Q1 BSP29/2PSB/BSP2)");
        return false;
    }

    if (!ok || *out_count == 0) {
        free(*out_regs);
        *out_regs = NULL;
        *out_count = 0;
        if (!err[0]) snprintf(err, err_sz, "no acoustic leaves extracted from BSP");
        return false;
    }
    return true;
}

static bool extract_playable_leaf_centers(const uint8_t *data, size_t len,
                                          float (**out_pts)[3], size_t *out_count,
                                          char *err, size_t err_sz)
{
    region_t *regs = NULL;
    size_t count = 0;
    if (!extract_bsp_regions(data, len, &regs, &count, err, err_sz))
        return false;

    float (*pts)[3] = (float (*)[3])malloc(count * sizeof(*pts));
    if (!pts) {
        free(regs);
        snprintf(err, err_sz, "out of memory");
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        pts[i][0] = 0.5f * (regs[i].mins[0] + regs[i].maxs[0]);
        pts[i][1] = 0.5f * (regs[i].mins[1] + regs[i].maxs[1]);
        pts[i][2] = 0.5f * (regs[i].mins[2] + regs[i].maxs[2]);
    }
    free(regs);
    *out_pts = pts;
    *out_count = count;
    return true;
}

static bool generate_zones_from_bsp(const uint8_t *data, size_t len,
                                    size_t max_zones,
                                    azb_zone_set_t *out_set,
                                    char *err, size_t err_sz)
{
    region_t *regs = NULL;
    size_t count = 0;
    if (!extract_bsp_regions(data, len, &regs, &count, err, err_sz))
        return false;

    if (max_zones == 0 || max_zones > AZB_MAX_ZONES)
        max_zones = 128;

    merge_regions(regs, count, max_zones);

    /* Collect surviving regions */
    uint32_t out_n = 0;
    for (size_t i = 0; i < count; i++) {
        if (regs[i].alive) out_n++;
    }
    if (out_n == 0) {
        free(regs);
        snprintf(err, err_sz, "no surviving zones after merge");
        return false;
    }

    azb_zone_t *zones = (azb_zone_t *)calloc(out_n, sizeof(*zones));
    if (!zones) {
        free(regs);
        snprintf(err, err_sz, "out of memory");
        return false;
    }

    uint32_t idx = 0;
    for (size_t i = 0; i < count; i++) {
        if (!regs[i].alive) continue;
        const region_t *r = &regs[i];
        azb_zone_t *z = &zones[idx];

        memcpy(z->mins, r->mins, sizeof(z->mins));
        memcpy(z->maxs, r->maxs, sizeof(z->maxs));

        float dx = z->maxs[0] - z->mins[0];
        float dy = z->maxs[1] - z->mins[1];
        float dz = z->maxs[2] - z->mins[2];
        float avg_dim = (dx + dy + dz) / 3.0f;
        float horiz_max = fmaxf(dx, dy);
        float horiz_min = fmaxf(1.0f, fminf(dx, dy));
        float aspect = horiz_max / horiz_min;

        int total_votes = r->sky_votes + r->liquid_votes + r->metal_votes + r->stone_votes + r->soft_votes;
        bool is_outdoor = (total_votes > 0 && (float)r->sky_votes / (float)total_votes >= 0.25f);
        if (avg_dim > 1600.0f && r->sky_votes > 0)
            is_outdoor = true;

        z->flags = AZB_FLAG_GENERATED;
        if (r->underwater) {
            z->preset = AZB_PRESET_UNDERWATER;
            z->material_class = (uint8_t)AZB_MAT_LIQUID;
            z->flags |= AZB_FLAG_UNDERWATER;
            z->reverb_gain = 1.0f;
            z->direct_hf = 0.35f;
            z->wet_hf = 0.40f;
        } else if (is_outdoor) {
            z->preset = AZB_PRESET_OUTDOORS;
            z->material_class = (uint8_t)AZB_MAT_SKY;
            z->flags |= AZB_FLAG_OUTDOOR;
            z->reverb_gain = 0.65f;
            z->direct_hf = 1.0f;
            z->wet_hf = 0.90f;
        } else {
            if (r->metal_votes >= r->stone_votes && r->metal_votes >= r->soft_votes)
                z->material_class = (uint8_t)AZB_MAT_METAL;
            else if (r->soft_votes > r->stone_votes)
                z->material_class = (uint8_t)AZB_MAT_SOFT;
            else
                z->material_class = (uint8_t)AZB_MAT_STONE;

            if (avg_dim < 200.0f) {
                z->preset = AZB_PRESET_SMALL_ROOM;
            } else if (aspect >= 2.2f && horiz_min < 280.0f) {
                z->preset = AZB_PRESET_HALLWAY;
            } else if (avg_dim >= 680.0f) {
                z->preset = AZB_PRESET_HALL;
            } else if (z->material_class == AZB_MAT_STONE || z->material_class == AZB_MAT_METAL) {
                z->preset = AZB_PRESET_STONE_ROOM;
            } else {
                z->preset = AZB_PRESET_ROOM;
            }
            z->reverb_gain = (z->material_class == AZB_MAT_SOFT) ? 0.75f : 1.0f;
            z->direct_hf = 1.0f;
            z->wet_hf = (z->material_class == AZB_MAT_SOFT) ? 0.75f : 0.95f;
        }

        z->occlusion_multiplier = 1.0f;
        z->direct_lf = 1.0f;
        z->wet_lf = 1.0f;
        z->transition_ms = (int)AZB_DEFAULT_TRANSITION_MS;
        /* Negative priority ordered inversely by volume so tightest zone always wins,
         * and hand-authored overrides (priority >= 0) always take precedence. */
        z->priority = -1000 - (int)(idx + 1u);
        snprintf(z->name, sizeof(z->name), "bsp_%s_%03u", AZB_PresetName(z->preset), idx);
        idx++;
    }

    /* Assign strict ascending-volume negative priorities so tighter boxes beat larger ones. */
    for (uint32_t i = 0; i < out_n; i++) {
        float vi = box_volume(zones[i].mins, zones[i].maxs);
        int rank = 0;
        for (uint32_t j = 0; j < out_n; j++) {
            float vj = box_volume(zones[j].mins, zones[j].maxs);
            if (vj < vi || (vj == vi && j < i))
                rank++;
        }
        zones[i].priority = -1 - rank;
    }

    /* Synthesize reciprocal portal hints between genuinely touching zones */
    for (uint32_t i = 0; i < out_n; i++) {
        for (uint32_t j = i + 1; j < out_n; j++) {
            float qmin[3], qmax[3];
            float area = box_contact_quad(zones[i].mins, zones[i].maxs,
                                          zones[j].mins, zones[j].maxs,
                                          8.0f, qmin, qmax);
            if (area < 256.0f)
                continue;
            if (zones[i].num_portals >= AZB_MAX_ZONE_PORTALS ||
                zones[j].num_portals >= AZB_MAX_ZONE_PORTALS)
                continue;

            float farea = smaller_face_area(zones[i].mins, zones[i].maxs,
                                            zones[j].mins, zones[j].maxs,
                                            qmin, qmax);
            float openness = clampf(area / farea, 0.1f, 1.0f);
            float diag = sqrtf((qmax[0] - qmin[0]) * (qmax[0] - qmin[0]) +
                               (qmax[1] - qmin[1]) * (qmax[1] - qmin[1]) +
                               (qmax[2] - qmin[2]) * (qmax[2] - qmin[2]));
            float blend_dist = clampf(diag * 0.85f, 96.0f, 384.0f);
            uint8_t curve = (openness >= 0.65f) ? (uint8_t)AZB_CURVE_EASE_OUT
                          : (openness <= 0.25f) ? (uint8_t)AZB_CURVE_EASE_IN
                                                : (uint8_t)AZB_CURVE_SMOOTH;

            azb_portal_t p;
            memset(&p, 0, sizeof(p));
            memcpy(p.mins, qmin, sizeof(p.mins));
            memcpy(p.maxs, qmax, sizeof(p.maxs));
            p.openness = openness;
            p.blend_distance = blend_dist;
            p.min_blend = AZB_DEFAULT_PORTAL_MIN_BLEND;
            p.max_blend = clampf(0.15f + 0.35f * openness, 0.10f, 0.50f);
            p.blend_curve = curve;

            p.target_zone = j;
            zones[i].portals[zones[i].num_portals++] = p;
            p.target_zone = i;
            zones[j].portals[zones[j].num_portals++] = p;
        }
    }

    free(regs);
    out_set->version = AZB_VERSION_CURRENT;
    out_set->num_zones = out_n;
    out_set->zones = zones;
    return true;
}

static bool merge_zone_sets(azb_zone_set_t *base, const azb_zone_set_t *overlay)
{
    if (!base || !overlay || overlay->num_zones == 0)
        return true;

    uint32_t total = base->num_zones + overlay->num_zones;
    if (total > AZB_MAX_ZONES)
        total = AZB_MAX_ZONES;

    azb_zone_t *combined = (azb_zone_t *)realloc(base->zones, (size_t)total * sizeof(*combined));
    if (!combined)
        return false;

    uint32_t offset = base->num_zones;
    uint32_t add = total - offset;
    for (uint32_t i = 0; i < add; i++) {
        azb_zone_t z = overlay->zones[i];
        z.flags &= (uint8_t)~AZB_FLAG_GENERATED;
        uint16_t kept_portals = 0;
        for (uint16_t p = 0; p < z.num_portals; p++) {
            uint32_t target = z.portals[p].target_zone + offset;
            if (target < total) {
                azb_portal_t pt = z.portals[p];
                pt.target_zone = target;
                z.portals[kept_portals++] = pt;
            }
        }
        z.num_portals = kept_portals;
        combined[offset + i] = z;
    }

    base->zones = combined;
    base->num_zones = total;
    return true;
}

static void print_usage(void)
{
    printf("Usage:\n"
           "  fntech2-audiozonesc -o <out.azb> <input.audiozones>\n"
           "  fntech2-audiozonesc --from-bsp [--max-zones N] [--merge <override.audiozones>] -o <out.azb> <map.bsp>\n"
           "  fntech2-audiozonesc --dump <file.azb>\n"
           "  fntech2-audiozonesc --audit [--strict] [--samples N] [--bsp <map.bsp>] <file.azb>\n");
}

int main(int argc, char **argv)
{
    bool from_bsp = false;
    bool dump_mode = false;
    bool audit_mode = false;
    bool strict = false;
    size_t max_zones = 128;
    int audit_samples = 4096;
    const char *out_path = NULL;
    const char *merge_path = NULL;
    const char *audit_bsp_path = NULL;
    const char *in_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--from-bsp") == 0) {
            from_bsp = true;
        } else if (strcmp(argv[i], "--dump") == 0) {
            dump_mode = true;
        } else if (strcmp(argv[i], "--audit") == 0) {
            audit_mode = true;
        } else if (strcmp(argv[i], "--strict") == 0) {
            strict = true;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "--merge") == 0 && i + 1 < argc) {
            merge_path = argv[++i];
        } else if (strcmp(argv[i], "--bsp") == 0 && i + 1 < argc) {
            audit_bsp_path = argv[++i];
        } else if (strcmp(argv[i], "--max-zones") == 0 && i + 1 < argc) {
            max_zones = (size_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--samples") == 0 && i + 1 < argc) {
            audit_samples = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage();
            return 0;
        } else if (!in_path) {
            in_path = argv[i];
        } else {
            fprintf(stderr, "Unexpected argument: %s\n", argv[i]);
            return 2;
        }
    }

    if (!in_path) {
        print_usage();
        return 2;
    }

    size_t in_len = 0;
    uint8_t *in_data = read_entire_file(in_path, &in_len);
    if (!in_data) {
        fprintf(stderr, "Failed to read input file: %s\n", in_path);
        return 1;
    }

    char err[256] = { 0 };
    azb_zone_set_t set;
    memset(&set, 0, sizeof(set));

    if (dump_mode || audit_mode) {
        if (!AZB_ParseBinary(in_data, in_len, &set, err, sizeof(err))) {
            fprintf(stderr, "Invalid .azb '%s': %s\n", in_path, err);
            free(in_data);
            return 1;
        }
        if (dump_mode) {
            printf("AZB %s: version=%u zones=%u\n", in_path, set.version, set.num_zones);
            for (uint32_t i = 0; i < set.num_zones; i++) {
                const azb_zone_t *z = &set.zones[i];
                printf("  [%u] %-24s preset=%-10s mat=%-7s prio=%5d portals=%u bounds=(%.0f,%.0f,%.0f)-(%.0f,%.0f,%.0f)\n",
                       i, z->name, AZB_PresetName(z->preset), AZB_MaterialName(z->material_class),
                       z->priority, z->num_portals,
                       z->mins[0], z->mins[1], z->mins[2],
                       z->maxs[0], z->maxs[1], z->maxs[2]);
            }
        }
        int exit_code = 0;
        if (audit_mode) {
            float (*playable_pts)[3] = NULL;
            size_t num_playable_pts = 0;
            if (audit_bsp_path) {
                size_t blen = 0;
                uint8_t *bdata = read_entire_file(audit_bsp_path, &blen);
                if (!bdata) {
                    fprintf(stderr, "Failed to read audit BSP '%s'\n", audit_bsp_path);
                    AZB_FreeSet(&set);
                    free(in_data);
                    return 1;
                }
                if (!extract_playable_leaf_centers(bdata, blen, &playable_pts, &num_playable_pts, err, sizeof(err))) {
                    fprintf(stderr, "Warning: could not extract playable leaves from '%s': %s\n", audit_bsp_path, err);
                }
                free(bdata);
            }
            azb_audit_report_t rep;
            AZB_AuditWithPoints(&set, audit_samples, playable_pts, num_playable_pts, &rep);
            if (rep.playable_samples_tested > 0) {
                printf("Audit %s: zones=%u portals=%u non_reciprocal=%u oversized=%u aabb_coverage=%.1f%% (%u/%u) playable_leaf_coverage=%.1f%% (%u/%u)\n",
                       in_path, rep.num_zones, rep.total_portals, rep.non_reciprocal_portals,
                       rep.oversized_zones, rep.coverage_ratio * 100.0f,
                       rep.samples_covered, rep.samples_tested,
                       rep.playable_coverage_ratio * 100.0f,
                       rep.playable_samples_covered, rep.playable_samples_tested);
            } else {
                printf("Audit %s: zones=%u portals=%u non_reciprocal=%u oversized=%u coverage=%.1f%% (%u/%u)\n",
                       in_path, rep.num_zones, rep.total_portals, rep.non_reciprocal_portals,
                       rep.oversized_zones, rep.coverage_ratio * 100.0f,
                       rep.samples_covered, rep.samples_tested);
            }
            bool cov_fail = rep.playable_samples_tested > 0
                ? (rep.playable_coverage_ratio < 0.85f)
                : (rep.coverage_ratio < 0.05f);
            if (strict && (rep.non_reciprocal_portals > 0 || cov_fail)) {
                fprintf(stderr, "Strict audit failed (non_reciprocal=%u, aabb=%.1f%%, playable=%.1f%%)\n",
                        rep.non_reciprocal_portals, rep.coverage_ratio * 100.0f,
                        rep.playable_coverage_ratio * 100.0f);
                exit_code = 1;
            }
            free(playable_pts);
        }
        AZB_FreeSet(&set);
        free(in_data);
        return exit_code;
    }

    if (!out_path) {
        fprintf(stderr, "Missing -o <output.azb>\n");
        free(in_data);
        return 2;
    }

    float (*compile_playable_pts)[3] = NULL;
    size_t compile_playable_count = 0;
    if (from_bsp) {
        char p_err[128] = { 0 };
        extract_playable_leaf_centers(in_data, in_len, &compile_playable_pts, &compile_playable_count, p_err, sizeof(p_err));
    }

    bool ok = from_bsp
        ? generate_zones_from_bsp(in_data, in_len, max_zones, &set, err, sizeof(err))
        : parse_audiozones_text((const char *)in_data, in_len, &set, err, sizeof(err));
    free(in_data);

    if (!ok) {
        free(compile_playable_pts);
        fprintf(stderr, "Compile failed for '%s': %s\n", in_path, err);
        return 1;
    }

    if (merge_path) {
        size_t mlen = 0;
        uint8_t *mdata = read_entire_file(merge_path, &mlen);
        if (!mdata) {
            fprintf(stderr, "Failed to read merge file: %s\n", merge_path);
            free(compile_playable_pts);
            AZB_FreeSet(&set);
            return 1;
        }
        azb_zone_set_t overlay;
        memset(&overlay, 0, sizeof(overlay));
        if (!parse_audiozones_text((const char *)mdata, mlen, &overlay, err, sizeof(err))) {
            fprintf(stderr, "Failed to parse merge file '%s': %s\n", merge_path, err);
            free(mdata);
            free(compile_playable_pts);
            AZB_FreeSet(&set);
            return 1;
        }
        free(mdata);
        if (!merge_zone_sets(&set, &overlay)) {
            fprintf(stderr, "Failed to merge overlay zones\n");
            AZB_FreeSet(&overlay);
            free(compile_playable_pts);
            AZB_FreeSet(&set);
            return 1;
        }
        AZB_FreeSet(&overlay);
    }

    uint8_t *bin = NULL;
    size_t bin_len = 0;
    if (!AZB_SerializeBinary(&set, &bin, &bin_len)) {
        fprintf(stderr, "Failed to serialize .azb binary\n");
        free(compile_playable_pts);
        AZB_FreeSet(&set);
        return 1;
    }

    /* Round-trip verify through exact runtime parser before writing to disk. */
    azb_zone_set_t verify;
    if (!AZB_ParseBinary(bin, bin_len, &verify, err, sizeof(err))) {
        fprintf(stderr, "Internal error: generated .azb failed parser verification: %s\n", err);
        free(bin);
        free(compile_playable_pts);
        AZB_FreeSet(&set);
        return 1;
    }
    AZB_FreeSet(&verify);

    if (!write_entire_file(out_path, bin, bin_len)) {
        fprintf(stderr, "Failed to write output file: %s\n", out_path);
        free(bin);
        free(compile_playable_pts);
        AZB_FreeSet(&set);
        return 1;
    }

    if (compile_playable_pts && compile_playable_count > 0) {
        azb_audit_report_t rep;
        AZB_AuditWithPoints(&set, 2048, compile_playable_pts, compile_playable_count, &rep);
        printf("Wrote %s (%zu bytes, %u zones, aabb=%.1f%%, playable_leaves=%.1f%% [%u/%u])\n",
               out_path, bin_len, set.num_zones,
               rep.coverage_ratio * 100.0f,
               rep.playable_coverage_ratio * 100.0f,
               rep.playable_samples_covered, rep.playable_samples_tested);
    } else {
        printf("Wrote %s (%zu bytes, %u zones)\n", out_path, bin_len, set.num_zones);
    }
    free(compile_playable_pts);
    free(bin);
    AZB_FreeSet(&set);
    return 0;
}
