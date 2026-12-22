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
 * REND-23: Versioned 3D Portal Sky Replacements (`fntech2.sky3d` v1.0)
 * Shared frontend: semantic format versioning, strict JSON descriptor parser,
 * single-chain "extends" inheritance, multi-profile asset resolver (env maps,
 * scrolling cloud skies, and per-map overrides), sky camera & cubemap face
 * math, and glTF scene-graph/instancing draw-list builder.
 */

#include "renderer/sky3d.h"
#include "renderer/taa.h"
#include "common/math.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/fs_index.h"
#include "common/game_profile.h"
#include "common/sidecar_pkg.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKY3D_MAX_JSON_DEPTH 24

/* =========================================================================
 * Minimal strict bounds-checked JSON helpers (zero external deps)
 * ========================================================================= */

typedef struct {
    const char *start;
    size_t      len;
} sky_jslice_t;

static void sky_j_skip_ws(const char **pp, const char *end)
{
    const char *p = *pp;
    while (p < end && ((unsigned char)*p <= ' ')) {
        p++;
    }
    *pp = p;
}

static bool sky_j_parse_string(const char **pp, const char *end, char *out, size_t out_size)
{
    sky_j_skip_ws(pp, end);
    const char *p = *pp;
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    size_t len = 0;
    while (p < end && *p != '"') {
        unsigned char ch = (unsigned char)*p++;
        if (ch < 0x20u) {
            return false;
        }
        if (ch == '\\') {
            if (p >= end) {
                return false;
            }
            char esc = *p++;
            switch (esc) {
            case '"':  ch = '"';  break;
            case '\\': ch = '\\'; break;
            case '/':  ch = '/';  break;
            case 'b':  ch = '\b'; break;
            case 'f':  ch = '\f'; break;
            case 'n':  ch = '\n'; break;
            case 'r':  ch = '\r'; break;
            case 't':  ch = '\t'; break;
            case 'u':
                if (end - p < 4) return false;
                for (int k = 0; k < 4; ++k) {
                    if (!isxdigit((unsigned char)p[k])) return false;
                }
                p += 4;
                ch = '?';
                break;
            default:
                return false;
            }
        }
        if (out && out_size > 0 && len + 1u < out_size) {
            out[len++] = (char)ch;
        }
    }
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    if (out && out_size > 0) {
        out[len] = '\0';
    }
    *pp = p;
    return true;
}

static bool sky_j_skip_value(const char **pp, const char *end, int depth)
{
    if (depth > SKY3D_MAX_JSON_DEPTH) {
        return false;
    }
    sky_j_skip_ws(pp, end);
    const char *p = *pp;
    if (p >= end) {
        return false;
    }
    if (*p == '"') {
        return sky_j_parse_string(pp, end, NULL, 0);
    }
    if (*p == '{') {
        p++;
        sky_j_skip_ws(&p, end);
        if (p < end && *p == '}') {
            *pp = p + 1;
            return true;
        }
        while (p < end) {
            if (!sky_j_parse_string(&p, end, NULL, 0)) return false;
            sky_j_skip_ws(&p, end);
            if (p >= end || *p != ':') return false;
            p++;
            if (!sky_j_skip_value(&p, end, depth + 1)) return false;
            sky_j_skip_ws(&p, end);
            if (p < end && *p == ',') {
                p++;
                sky_j_skip_ws(&p, end);
                if (p < end && *p == '}') return false; /* reject trailing comma */
            } else if (p < end && *p == '}') {
                *pp = p + 1;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }
    if (*p == '[') {
        p++;
        sky_j_skip_ws(&p, end);
        if (p < end && *p == ']') {
            *pp = p + 1;
            return true;
        }
        while (p < end) {
            if (!sky_j_skip_value(&p, end, depth + 1)) return false;
            sky_j_skip_ws(&p, end);
            if (p < end && *p == ',') {
                p++;
                sky_j_skip_ws(&p, end);
                if (p < end && *p == ']') return false; /* reject trailing comma */
            } else if (p < end && *p == ']') {
                *pp = p + 1;
                return true;
            } else {
                return false;
            }
        }
        return false;
    }
    if (end - p >= 4 && !memcmp(p, "true", 4)) {
        *pp = p + 4;
        return true;
    }
    if (end - p >= 5 && !memcmp(p, "false", 5)) {
        *pp = p + 5;
        return true;
    }
    if (end - p >= 4 && !memcmp(p, "null", 4)) {
        *pp = p + 4;
        return true;
    }
    /* JSON number */
    const char *ns = p;
    if (*p == '-') p++;
    if (p >= end || !isdigit((unsigned char)*p)) return false;
    while (p < end && isdigit((unsigned char)*p)) p++;
    if (p < end && *p == '.') {
        p++;
        if (p >= end || !isdigit((unsigned char)*p)) return false;
        while (p < end && isdigit((unsigned char)*p)) p++;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-')) p++;
        if (p >= end || !isdigit((unsigned char)*p)) return false;
        while (p < end && isdigit((unsigned char)*p)) p++;
    }
    if (p == ns) return false;
    *pp = p;
    return true;
}

static bool sky_j_validate_object(const char *start, const char *end)
{
    const char *p = start;
    sky_j_skip_ws(&p, end);
    if (p >= end || *p != '{') return false;
    if (!sky_j_skip_value(&p, end, 0)) return false;
    sky_j_skip_ws(&p, end);
    return p == end;
}

static bool sky_j_find_key(const char *obj_start, const char *obj_end,
                           const char *target, sky_jslice_t *out)
{
    const char *p = obj_start;
    sky_j_skip_ws(&p, obj_end);
    if (p >= obj_end || *p != '{') return false;
    p++;
    sky_j_skip_ws(&p, obj_end);
    if (p < obj_end && *p == '}') return false;
    while (p < obj_end) {
        char key[128];
        if (!sky_j_parse_string(&p, obj_end, key, sizeof(key))) return false;
        sky_j_skip_ws(&p, obj_end);
        if (p >= obj_end || *p != ':') return false;
        p++;
        sky_j_skip_ws(&p, obj_end);
        const char *vs = p;
        if (!sky_j_skip_value(&p, obj_end, 1)) return false;
        if (!strcmp(key, target)) {
            out->start = vs;
            out->len = (size_t)(p - vs);
            return true;
        }
        sky_j_skip_ws(&p, obj_end);
        if (p < obj_end && *p == ',') {
            p++;
        } else {
            break;
        }
    }
    return false;
}

static bool sky_j_to_string(sky_jslice_t s, char *out, size_t out_size)
{
    const char *p = s.start;
    return sky_j_parse_string(&p, s.start + s.len, out, out_size);
}

static bool sky_j_to_int(sky_jslice_t s, int *out)
{
    if (!s.start || !s.len || s.len >= 32) return false;
    char tmp[32];
    memcpy(tmp, s.start, s.len);
    tmp[s.len] = '\0';
    errno = 0;
    char *ep = NULL;
    long v = strtol(tmp, &ep, 10);
    if (!ep || ep == tmp || *ep != '\0' || errno == ERANGE || v < INT_MIN || v > INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

static bool sky_j_to_float(sky_jslice_t s, float *out)
{
    if (!s.start || !s.len || s.len >= 48) return false;
    char tmp[48];
    memcpy(tmp, s.start, s.len);
    tmp[s.len] = '\0';
    errno = 0;
    char *ep = NULL;
    float v = strtof(tmp, &ep);
    if (!ep || ep == tmp || *ep != '\0' || errno == ERANGE || !isfinite(v)) {
        return false;
    }
    *out = v;
    return true;
}

static bool sky_j_to_bool(sky_jslice_t s, bool *out)
{
    if (!s.start || !s.len || !out) return false;
    if (s.len == 4u && !memcmp(s.start, "true", 4u)) { *out = true; return true; }
    if (s.len == 5u && !memcmp(s.start, "false", 5u)) { *out = false; return true; }
    return false;
}

static int sky_j_iter_array(sky_jslice_t arr, sky_jslice_t *out, int max_elems)
{
    const char *p = arr.start;
    const char *end = arr.start + arr.len;
    sky_j_skip_ws(&p, end);
    if (p >= end || *p != '[') return -1;
    p++;
    sky_j_skip_ws(&p, end);
    if (p >= end) return -1;
    if (*p == ']') return 0;
    int n = 0;
    while (p < end) {
        sky_j_skip_ws(&p, end);
        if (p >= end || *p == ']') return -1;
        const char *vs = p;
        if (!sky_j_skip_value(&p, end, 1)) return -1;
        if (n < max_elems) {
            out[n].start = vs;
            out[n].len = (size_t)(p - vs);
        }
        n++;
        sky_j_skip_ws(&p, end);
        if (p < end && *p == ',') {
            p++;
        } else if (p < end && *p == ']') {
            return min(n, max_elems);
        } else {
            return -1;
        }
    }
    return -1;
}

static bool sky_j_parse_floats_exact(sky_jslice_t arr, float *out, int count)
{
    sky_jslice_t elems[4];
    if (count <= 0 || count > 4) return false;
    int n = sky_j_iter_array(arr, elems, 4);
    if (n != count) return false;
    for (int i = 0; i < count; ++i) {
        if (!sky_j_to_float(elems[i], &out[i])) return false;
    }
    return true;
}

static bool sky_validate_rel_qpath(const char *path)
{
    if (!path || !path[0]) return false;
    if (path[0] == '/' || path[0] == '\\') return false;
    if (strchr(path, ':') != NULL || strchr(path, '\\') != NULL) return false;
    const char *seg = path;
    for (size_t i = 0; ; ++i) {
        unsigned char c = (unsigned char)path[i];
        if (c == '\0' || c == '/') {
            size_t slen = (size_t)(&path[i] - seg);
            if (slen == 0) return false;
            if ((slen == 1 && seg[0] == '.') ||
                (slen == 2 && seg[0] == '.' && seg[1] == '.')) {
                return false;
            }
            if (c == '\0') break;
            seg = &path[i + 1];
        } else if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

static void sky_set_err(char *err_buf, size_t err_size, const char *fmt, ...)
{
    if (!err_buf || !err_size) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err_buf, err_size, fmt, ap);
    va_end(ap);
    err_buf[err_size - 1u] = '\0';
}

/* =========================================================================
 * Version & Feature Registry
 * ========================================================================= */

typedef struct {
    const char *name;
    uint32_t    bit;
} sky_feature_entry_t;

static const sky_feature_entry_t sky_feature_table[] = {
    { "parallax_camera",  R_SKY3D_FEAT_PARALLAX_CAMERA },
    { "pbr_materials",    R_SKY3D_FEAT_PBR_MATERIALS   },
    { "unlit_materials",  R_SKY3D_FEAT_UNLIT_MATERIALS },
    { "hdr_emissive",     R_SKY3D_FEAT_HDR_EMISSIVE    },
    { "animated_nodes",   R_SKY3D_FEAT_ANIMATED_NODES  },
    { "instancing",       R_SKY3D_FEAT_INSTANCING      },
    { "atmosphere",       R_SKY3D_FEAT_ATMOSPHERE      },
    { "cloud_dome",       R_SKY3D_FEAT_CLOUD_DOME      },
    { "hdr_ibl",          R_SKY3D_FEAT_HDR_IBL         },
    { "sun_sync",         R_SKY3D_FEAT_SUN_SYNC        },
    { "world_fog_couple", R_SKY3D_FEAT_WORLD_FOG       },
    { "ktx2_textures",    R_SKY3D_FEAT_KTX2_TEXTURES   },
    { "extends",          R_SKY3D_FEAT_EXTENDS         },
};

uint32_t R_Sky3D_FeatureBitFromName(const char *name)
{
    if (!name || !name[0]) return R_SKY3D_FEAT_NONE;
    for (size_t i = 0; i < q_countof(sky_feature_table); ++i) {
        if (!Q_stricmp(name, sky_feature_table[i].name)) {
            return sky_feature_table[i].bit;
        }
    }
    return R_SKY3D_FEAT_NONE;
}

bool R_Sky3D_ParseVersionString(const char *str, uint16_t *out_major, uint16_t *out_minor)
{
    if (!str || !str[0] || !out_major || !out_minor) {
        return false;
    }
    const char *dot = strchr(str, '.');
    if (!dot || dot == str || dot[1] == '\0' || strchr(dot + 1, '.') != NULL) {
        return false;
    }
    uint32_t maj = 0, minv = 0;
    for (const char *p = str; p < dot; ++p) {
        if (!isdigit((unsigned char)*p)) return false;
        maj = maj * 10u + (uint32_t)(*p - '0');
        if (maj > 65535u) return false;
    }
    for (const char *p = dot + 1; *p; ++p) {
        if (!isdigit((unsigned char)*p)) return false;
        minv = minv * 10u + (uint32_t)(*p - '0');
        if (minv > 65535u) return false;
    }
    *out_major = (uint16_t)maj;
    *out_minor = (uint16_t)minv;
    return true;
}

const char *R_Sky3D_ParseStatusName(r_sky3d_parse_status_t st)
{
    switch (st) {
    case R_SKY3D_OK:                      return "ok";
    case R_SKY3D_ERR_MALFORMED_JSON:      return "malformed_json";
    case R_SKY3D_ERR_BAD_SCHEMA:          return "bad_schema";
    case R_SKY3D_ERR_UNSUPPORTED_MAJOR:   return "unsupported_major_version";
    case R_SKY3D_ERR_READER_TOO_OLD:      return "reader_too_old";
    case R_SKY3D_ERR_UNSUPPORTED_FEATURE: return "unsupported_required_feature";
    case R_SKY3D_ERR_INVALID_VALUE:       return "invalid_value";
    case R_SKY3D_ERR_INHERIT_CYCLE:       return "inheritance_cycle";
    case R_SKY3D_ERR_MISSING_PARENT:      return "missing_parent";
    default:                              return "unknown";
    }
}

const char *R_Sky3D_MatchKindName(r_sky3d_match_kind_t mk)
{
    switch (mk) {
    case R_SKY3D_MATCH_NONE:        return "none";
    case R_SKY3D_MATCH_OVERRIDE:    return "override";
    case R_SKY3D_MATCH_MAP_CRC:     return "map_crc";
    case R_SKY3D_MATCH_MAP_NAME:    return "map_name";
    case R_SKY3D_MATCH_PROFILE_ENV: return "profile_env";
    case R_SKY3D_MATCH_ENV:         return "env";
    case R_SKY3D_MATCH_PROFILE_CLD: return "profile_cloud";
    case R_SKY3D_MATCH_CLOUD:       return "cloud";
    default:                        return "unknown";
    }
}

void R_Sky3D_InitDefaultDesc(r_sky3d_desc_t *desc)
{
    if (!desc) return;
    memset(desc, 0, sizeof(*desc));

    desc->version.format_major = R_SKY3D_READER_MAJOR;
    desc->version.format_minor = R_SKY3D_READER_MINOR;
    desc->version.min_reader_major = 1u;
    desc->version.min_reader_minor = 0u;

    desc->up_axis = R_SKY3D_UP_Y;
    desc->unit_scale = 32.0f;

    Q_strlcpy(desc->camera.anchor_node, "FNTECH2_SKY_ANCHOR", sizeof(desc->camera.anchor_node));
    VectorSet(desc->camera.anchor_offset, 0.0f, 0.0f, 0.0f);
    VectorSet(desc->camera.world_reference, 0.0f, 0.0f, 0.0f);
    desc->camera.use_map_center_ref = true;
    VectorSet(desc->camera.parallax_scale, 0.0625f, 0.0625f, 0.025f);
    VectorSet(desc->camera.clamp_mins, -2048.0f, -2048.0f, -512.0f);
    VectorSet(desc->camera.clamp_maxs, 2048.0f, 2048.0f, 1024.0f);
    desc->camera.yaw_offset_deg = 0.0f;
    desc->camera.inherit_skyrotate = true;
    desc->camera.near_clip = 1.0f;
    desc->camera.far_clip = 65536.0f;

    desc->backdrop.type = R_SKY3D_BACKDROP_ATMOSPHERE;
    VectorSet(desc->backdrop.zenith_color, 0.10f, 0.24f, 0.56f);
    VectorSet(desc->backdrop.horizon_color, 0.62f, 0.72f, 0.86f);
    VectorSet(desc->backdrop.nadir_color, 0.08f, 0.07f, 0.07f);
    desc->backdrop.turbidity = 2.5f;
    desc->backdrop.mie_strength = 0.35f;
    desc->backdrop.mie_g = 0.78f;
    desc->backdrop.exposure = 1.0f;
    desc->backdrop.sun_disk_size = 0.022f;
    desc->backdrop.sun_disk_intensity = 6.0f;
    desc->backdrop.stars_intensity = 0.0f;

    desc->backdrop.clouds.mode = R_SKY3D_CLOUDS_NONE;
    VectorSet(desc->backdrop.clouds.color_lit, 0.98f, 0.94f, 0.88f);
    VectorSet(desc->backdrop.clouds.color_shadow, 0.26f, 0.30f, 0.40f);
    desc->backdrop.clouds.coverage = 0.52f;
    desc->backdrop.clouds.density = 1.15f;
    desc->backdrop.clouds.altitude = 1800.0f;
    desc->backdrop.clouds.thickness = 450.0f;
    desc->backdrop.clouds.scale = 1.0f;
    desc->backdrop.clouds.wind[0] = 0.018f;
    desc->backdrop.clouds.wind[1] = 0.010f;
    desc->backdrop.clouds.silver_lining_g = 0.68f;

    desc->lighting.sun_sync = R_SKY3D_SUN_SYNC_AUTO;
    desc->lighting.has_sun_dir = false;
    VectorSet(desc->lighting.sun_dir, 0.45f, 0.35f, 0.82f);
    VectorNormalize(desc->lighting.sun_dir);
    VectorSet(desc->lighting.sun_color, 1.0f, 0.92f, 0.80f);
    desc->lighting.sun_intensity = 2.5f;
    VectorSet(desc->lighting.ambient_sky, 0.28f, 0.34f, 0.46f);
    VectorSet(desc->lighting.ambient_ground, 0.12f, 0.11f, 0.10f);
    desc->lighting.sky_fog_enabled = false;
    VectorSet(desc->lighting.sky_fog_color, 0.55f, 0.62f, 0.72f);
    desc->lighting.sky_fog_start = 1536.0f;
    desc->lighting.sky_fog_density = 0.00018f;
    desc->lighting.world_fog_influence = 0.75f;
    desc->lighting.ibl_resolution = 128u;
    desc->lighting.ibl_exposure = 1.0f;
}

r_sky3d_parse_status_t R_Sky3D_ParseDescriptorJson(const char *json,
                                                   size_t len,
                                                   r_sky3d_desc_t *out_desc,
                                                   char *err_buf,
                                                   size_t err_size)
{
    if (err_buf && err_size) err_buf[0] = '\0';
    if (!json || !len || len > R_SKY3D_MAX_JSON_BYTES || !out_desc) {
        sky_set_err(err_buf, err_size, "empty or oversized sky3d JSON payload");
        return R_SKY3D_ERR_MALFORMED_JSON;
    }

    const char *j0 = json;
    const char *j1 = json + len;
    if (!sky_j_validate_object(j0, j1)) {
        sky_set_err(err_buf, err_size, "malformed JSON object");
        return R_SKY3D_ERR_MALFORMED_JSON;
    }

    r_sky3d_desc_t d;
    R_Sky3D_InitDefaultDesc(&d);

    /* 1. Strict schema & semantic versioning validation */
    sky_jslice_t f, sub;
    char schema[64] = { 0 };
    if (!sky_j_find_key(j0, j1, "schema", &f) || !sky_j_to_string(f, schema, sizeof(schema))) {
        sky_set_err(err_buf, err_size, "missing required string field 'schema'");
        return R_SKY3D_ERR_BAD_SCHEMA;
    }

    bool schema_v1_alias = false;
    if (!strcmp(schema, R_SKY3D_SCHEMA_V1_ALIAS)) {
        schema_v1_alias = true;
        d.version.format_major = 1u;
        d.version.format_minor = 0u;
    } else if (strcmp(schema, R_SKY3D_SCHEMA_NAME) != 0) {
        sky_set_err(err_buf, err_size, "unknown schema '%s' (expected '%s' or '%s')",
                    schema, R_SKY3D_SCHEMA_NAME, R_SKY3D_SCHEMA_V1_ALIAS);
        return R_SKY3D_ERR_BAD_SCHEMA;
    }

    bool has_explicit_version = false;
    if (sky_j_find_key(j0, j1, "format_version", &f)) {
        char vstr[32] = { 0 };
        if (!sky_j_to_string(f, vstr, sizeof(vstr)) ||
            !R_Sky3D_ParseVersionString(vstr, &d.version.format_major, &d.version.format_minor)) {
            sky_set_err(err_buf, err_size, "invalid 'format_version' (expected \"MAJOR.MINOR\")");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        has_explicit_version = true;
    } else {
        int vmaj = -1, vmin = 0;
        if (sky_j_find_key(j0, j1, "version_major", &f)) {
            if (!sky_j_to_int(f, &vmaj) || vmaj < 0 || vmaj > 65535) {
                sky_set_err(err_buf, err_size, "invalid 'version_major'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            if (sky_j_find_key(j0, j1, "version_minor", &f)) {
                if (!sky_j_to_int(f, &vmin) || vmin < 0 || vmin > 65535) {
                    sky_set_err(err_buf, err_size, "invalid 'version_minor'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
            }
            d.version.format_major = (uint16_t)vmaj;
            d.version.format_minor = (uint16_t)vmin;
            has_explicit_version = true;
        }
    }

    if (!schema_v1_alias && !has_explicit_version) {
        sky_set_err(err_buf, err_size, "schema '%s' requires explicit 'format_version'", schema);
        return R_SKY3D_ERR_BAD_SCHEMA;
    }

    if (d.version.format_major == 0u || d.version.format_major > R_SKY3D_READER_MAJOR) {
        sky_set_err(err_buf, err_size,
                    "unsupported format major version %u.%u (engine reader supports up to %u.x)",
                    d.version.format_major, d.version.format_minor, R_SKY3D_READER_MAJOR);
        return R_SKY3D_ERR_UNSUPPORTED_MAJOR;
    }

    if (sky_j_find_key(j0, j1, "min_reader_version", &f)) {
        char vstr[32] = { 0 };
        if (!sky_j_to_string(f, vstr, sizeof(vstr)) ||
            !R_Sky3D_ParseVersionString(vstr, &d.version.min_reader_major, &d.version.min_reader_minor)) {
            sky_set_err(err_buf, err_size, "invalid 'min_reader_version' (expected \"MAJOR.MINOR\")");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
    } else {
        int rmaj = 1, rmin = 0;
        if (sky_j_find_key(j0, j1, "min_reader_major", &f)) {
            if (!sky_j_to_int(f, &rmaj) || rmaj < 1 || rmaj > 65535) {
                sky_set_err(err_buf, err_size, "invalid 'min_reader_major'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.version.min_reader_major = (uint16_t)rmaj;
        }
        if (sky_j_find_key(j0, j1, "min_reader_minor", &f)) {
            if (!sky_j_to_int(f, &rmin) || rmin < 0 || rmin > 65535) {
                sky_set_err(err_buf, err_size, "invalid 'min_reader_minor'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.version.min_reader_minor = (uint16_t)rmin;
        }
    }

    if (d.version.min_reader_major > R_SKY3D_READER_MAJOR ||
        (d.version.min_reader_major == R_SKY3D_READER_MAJOR &&
         d.version.min_reader_minor > R_SKY3D_READER_MINOR)) {
        sky_set_err(err_buf, err_size,
                    "requires fntech2.sky3d reader >= %u.%u (current reader is %u.%u)",
                    d.version.min_reader_major, d.version.min_reader_minor,
                    R_SKY3D_READER_MAJOR, R_SKY3D_READER_MINOR);
        return R_SKY3D_ERR_READER_TOO_OLD;
    }

    /* 2. Feature negotiation (required_features strict, optional_features advisory) */
    if (sky_j_find_key(j0, j1, "required_features", &f)) {
        sky_jslice_t arr[32];
        int n = sky_j_iter_array(f, arr, 32);
        if (n < 0) {
            sky_set_err(err_buf, err_size, "'required_features' must be a JSON string array");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        for (int i = 0; i < n; ++i) {
            char tok[64] = { 0 };
            if (!sky_j_to_string(arr[i], tok, sizeof(tok)) || !tok[0]) {
                sky_set_err(err_buf, err_size, "non-string token in 'required_features'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            uint32_t bit = R_Sky3D_FeatureBitFromName(tok);
            if (!bit) {
                sky_set_err(err_buf, err_size, "unsupported required feature '%s'", tok);
                return R_SKY3D_ERR_UNSUPPORTED_FEATURE;
            }
            d.version.required_features |= bit;
        }
    }

    if (sky_j_find_key(j0, j1, "optional_features", &f)) {
        sky_jslice_t arr[32];
        int n = sky_j_iter_array(f, arr, 32);
        if (n < 0) {
            sky_set_err(err_buf, err_size, "'optional_features' must be a JSON string array");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        for (int i = 0; i < n; ++i) {
            char tok[64] = { 0 };
            if (!sky_j_to_string(arr[i], tok, sizeof(tok)) || !tok[0]) {
                sky_set_err(err_buf, err_size, "non-string token in 'optional_features'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            uint32_t bit = R_Sky3D_FeatureBitFromName(tok);
            if (bit) {
                d.version.optional_features |= bit;
            } else {
                d.version.unknown_optional_count++;
            }
        }
    }

    /* 3. Top-level asset & basis settings */
    if (sky_j_find_key(j0, j1, "extends", &f)) {
        if (!sky_j_to_string(f, d.extends_ref, sizeof(d.extends_ref)) ||
            !sky_validate_rel_qpath(d.extends_ref)) {
            sky_set_err(err_buf, err_size, "invalid relative path in 'extends'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
    }
    if (sky_j_find_key(j0, j1, "scene", &f)) {
        if (!sky_j_to_string(f, d.scene_path, sizeof(d.scene_path)) ||
            !sky_validate_rel_qpath(d.scene_path)) {
            sky_set_err(err_buf, err_size, "invalid relative path in 'scene'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        d.explicit_fields |= R_SKY3D_FLD_SCENE;
    }
    if (sky_j_find_key(j0, j1, "fallback_cubemap", &f)) {
        if (!sky_j_to_string(f, d.fallback_cubemap, sizeof(d.fallback_cubemap))) {
            sky_set_err(err_buf, err_size, "invalid 'fallback_cubemap'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        d.explicit_fields |= R_SKY3D_FLD_FALLBACK_CUBE;
    }
    if (sky_j_find_key(j0, j1, "up_axis", &f)) {
        char ax[16] = { 0 };
        if (!sky_j_to_string(f, ax, sizeof(ax))) {
            sky_set_err(err_buf, err_size, "invalid 'up_axis'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        if (!Q_stricmp(ax, "y") || !Q_stricmp(ax, "+y")) {
            d.up_axis = R_SKY3D_UP_Y;
        } else if (!Q_stricmp(ax, "z") || !Q_stricmp(ax, "+z")) {
            d.up_axis = R_SKY3D_UP_Z;
            if (!(d.explicit_fields & R_SKY3D_FLD_UNIT_SCALE)) {
                d.unit_scale = 1.0f;
            }
        } else {
            sky_set_err(err_buf, err_size, "unknown 'up_axis' '%s' (expected \"y\" or \"z\")", ax);
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        d.explicit_fields |= R_SKY3D_FLD_UP_AXIS;
    }
    if (sky_j_find_key(j0, j1, "unit_scale", &f)) {
        float us = 0.0f;
        if (!sky_j_to_float(f, &us) || us <= 0.0001f || us > 4096.0f) {
            sky_set_err(err_buf, err_size, "invalid 'unit_scale' (must be in (0.0001, 4096])");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        d.unit_scale = us;
        d.explicit_fields |= R_SKY3D_FLD_UNIT_SCALE;
    }

    /* 4. Camera section */
    if (sky_j_find_key(j0, j1, "camera", &sub)) {
        const char *c0 = sub.start, *c1 = c0 + sub.len;
        if (sky_j_find_key(c0, c1, "anchor_node", &f)) {
            if (!sky_j_to_string(f, d.camera.anchor_node, sizeof(d.camera.anchor_node))) {
                sky_set_err(err_buf, err_size, "invalid 'camera.anchor_node'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_ANCHOR_NODE;
        }
        if (sky_j_find_key(c0, c1, "anchor_offset", &f)) {
            if (!sky_j_parse_floats_exact(f, d.camera.anchor_offset, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'camera.anchor_offset' (expected [x,y,z])");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_ANCHOR_OFFSET;
        }
        if (sky_j_find_key(c0, c1, "world_reference", &f)) {
            if (!sky_j_parse_floats_exact(f, d.camera.world_reference, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'camera.world_reference' (expected [x,y,z])");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.camera.use_map_center_ref = false;
            d.explicit_fields |= R_SKY3D_FLD_WORLD_REF | R_SKY3D_FLD_MAP_CENTER_REF;
        }
        if (sky_j_find_key(c0, c1, "use_map_center_ref", &f)) {
            if (!sky_j_to_bool(f, &d.camera.use_map_center_ref)) {
                sky_set_err(err_buf, err_size, "invalid 'camera.use_map_center_ref'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_MAP_CENTER_REF;
        }
        if (sky_j_find_key(c0, c1, "parallax_scale", &f)) {
            float scalar = 0.0f;
            if (sky_j_to_float(f, &scalar)) {
                if (scalar < 0.0f || scalar > 4.0f) {
                    sky_set_err(err_buf, err_size, "out-of-range 'camera.parallax_scale'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                VectorSet(d.camera.parallax_scale, scalar, scalar, scalar);
            } else if (sky_j_parse_floats_exact(f, d.camera.parallax_scale, 3)) {
                for (int k = 0; k < 3; ++k) {
                    if (d.camera.parallax_scale[k] < 0.0f || d.camera.parallax_scale[k] > 4.0f) {
                        sky_set_err(err_buf, err_size, "out-of-range 'camera.parallax_scale'");
                        return R_SKY3D_ERR_INVALID_VALUE;
                    }
                }
            } else {
                sky_set_err(err_buf, err_size, "invalid 'camera.parallax_scale'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_PARALLAX;
        }
        bool has_cmin = sky_j_find_key(c0, c1, "clamp_mins", &f);
        if (has_cmin && !sky_j_parse_floats_exact(f, d.camera.clamp_mins, 3)) {
            sky_set_err(err_buf, err_size, "invalid 'camera.clamp_mins'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        bool has_cmax = sky_j_find_key(c0, c1, "clamp_maxs", &f);
        if (has_cmax && !sky_j_parse_floats_exact(f, d.camera.clamp_maxs, 3)) {
            sky_set_err(err_buf, err_size, "invalid 'camera.clamp_maxs'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        if (has_cmin || has_cmax) {
            for (int k = 0; k < 3; ++k) {
                if (d.camera.clamp_mins[k] > d.camera.clamp_maxs[k]) {
                    sky_set_err(err_buf, err_size, "inverted camera clamp bounds (mins > maxs)");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
            }
            d.explicit_fields |= R_SKY3D_FLD_CLAMP;
        }
        if (sky_j_find_key(c0, c1, "yaw_offset_deg", &f)) {
            if (!sky_j_to_float(f, &d.camera.yaw_offset_deg)) {
                sky_set_err(err_buf, err_size, "invalid 'camera.yaw_offset_deg'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_YAW_OFFSET;
        }
        if (sky_j_find_key(c0, c1, "inherit_skyrotate", &f)) {
            if (!sky_j_to_bool(f, &d.camera.inherit_skyrotate)) {
                sky_set_err(err_buf, err_size, "invalid 'camera.inherit_skyrotate'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_INHERIT_ROT;
        }
        bool has_near = sky_j_find_key(c0, c1, "near", &f);
        if (has_near && !sky_j_to_float(f, &d.camera.near_clip)) {
            sky_set_err(err_buf, err_size, "invalid 'camera.near'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        bool has_far = sky_j_find_key(c0, c1, "far", &f);
        if (has_far && !sky_j_to_float(f, &d.camera.far_clip)) {
            sky_set_err(err_buf, err_size, "invalid 'camera.far'");
            return R_SKY3D_ERR_INVALID_VALUE;
        }
        if (has_near || has_far) {
            if (d.camera.near_clip <= 0.01f || d.camera.far_clip <= d.camera.near_clip + 1.0f) {
                sky_set_err(err_buf, err_size, "invalid camera clip planes (near <= 0.01 or far <= near)");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_NEAR_FAR;
        }
    }

    /* 5. Backdrop & Clouds section */
    if (sky_j_find_key(j0, j1, "backdrop", &sub)) {
        const char *b0 = sub.start, *b1 = b0 + sub.len;
        if (sky_j_find_key(b0, b1, "type", &f)) {
            char bt[32] = { 0 };
            if (!sky_j_to_string(f, bt, sizeof(bt))) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.type'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            if (!Q_stricmp(bt, "atmosphere"))    d.backdrop.type = R_SKY3D_BACKDROP_ATMOSPHERE;
            else if (!Q_stricmp(bt, "gradient")) d.backdrop.type = R_SKY3D_BACKDROP_GRADIENT;
            else if (!Q_stricmp(bt, "cubemap"))  d.backdrop.type = R_SKY3D_BACKDROP_CUBEMAP;
            else if (!Q_stricmp(bt, "none"))     d.backdrop.type = R_SKY3D_BACKDROP_NONE;
            else {
                sky_set_err(err_buf, err_size, "unknown 'backdrop.type' '%s'", bt);
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_TYPE;
        }
        if (sky_j_find_key(b0, b1, "zenith_color", &f)) {
            if (!sky_j_parse_floats_exact(f, d.backdrop.zenith_color, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.zenith_color'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_COLORS;
        }
        if (sky_j_find_key(b0, b1, "horizon_color", &f)) {
            if (!sky_j_parse_floats_exact(f, d.backdrop.horizon_color, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.horizon_color'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_COLORS;
        }
        if (sky_j_find_key(b0, b1, "nadir_color", &f)) {
            if (!sky_j_parse_floats_exact(f, d.backdrop.nadir_color, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.nadir_color'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_COLORS;
        }
        if (sky_j_find_key(b0, b1, "turbidity", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.turbidity) || d.backdrop.turbidity < 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.turbidity'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_ATMO;
        }
        if (sky_j_find_key(b0, b1, "mie_strength", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.mie_strength) || d.backdrop.mie_strength < 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.mie_strength'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_ATMO;
        }
        if (sky_j_find_key(b0, b1, "mie_g", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.mie_g) || d.backdrop.mie_g < -0.99f || d.backdrop.mie_g > 0.99f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.mie_g'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_ATMO;
        }
        if (sky_j_find_key(b0, b1, "exposure", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.exposure) || d.backdrop.exposure <= 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.exposure'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_ATMO;
        }
        if (sky_j_find_key(b0, b1, "sun_disk_size", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.sun_disk_size) || d.backdrop.sun_disk_size < 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.sun_disk_size'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_ATMO;
        }
        if (sky_j_find_key(b0, b1, "sun_disk_intensity", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.sun_disk_intensity) || d.backdrop.sun_disk_intensity < 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.sun_disk_intensity'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_ATMO;
        }
        if (sky_j_find_key(b0, b1, "stars_intensity", &f)) {
            if (!sky_j_to_float(f, &d.backdrop.stars_intensity) || d.backdrop.stars_intensity < 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'backdrop.stars_intensity'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_BACKDROP_STARS;
        }
        if (sky_j_find_key(b0, b1, "env_ktx2", &f)) {
            if (!sky_j_to_string(f, d.backdrop.env_ktx2_path, sizeof(d.backdrop.env_ktx2_path)) ||
                !sky_validate_rel_qpath(d.backdrop.env_ktx2_path)) {
                sky_set_err(err_buf, err_size, "invalid relative path in 'backdrop.env_ktx2'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_ENV_KTX2;
        }

        sky_jslice_t cld;
        if (sky_j_find_key(b0, b1, "clouds", &cld)) {
            const char *k0 = cld.start, *k1 = k0 + cld.len;
            if (sky_j_find_key(k0, k1, "mode", &f)) {
                char cm[32] = { 0 };
                if (!sky_j_to_string(f, cm, sizeof(cm))) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.mode'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                if (!Q_stricmp(cm, "none"))            d.backdrop.clouds.mode = R_SKY3D_CLOUDS_NONE;
                else if (!Q_stricmp(cm, "dual_dome"))  d.backdrop.clouds.mode = R_SKY3D_CLOUDS_DUAL_DOME;
                else if (!Q_stricmp(cm, "volumetric")) d.backdrop.clouds.mode = R_SKY3D_CLOUDS_VOLUMETRIC;
                else {
                    sky_set_err(err_buf, err_size, "unknown 'backdrop.clouds.mode' '%s'", cm);
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_MODE;
            }
            if (sky_j_find_key(k0, k1, "color_lit", &f)) {
                if (!sky_j_parse_floats_exact(f, d.backdrop.clouds.color_lit, 3)) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.color_lit'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_COLORS;
            }
            if (sky_j_find_key(k0, k1, "color_shadow", &f)) {
                if (!sky_j_parse_floats_exact(f, d.backdrop.clouds.color_shadow, 3)) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.color_shadow'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_COLORS;
            }
            if (sky_j_find_key(k0, k1, "coverage", &f)) {
                if (!sky_j_to_float(f, &d.backdrop.clouds.coverage) ||
                    d.backdrop.clouds.coverage < 0.0f || d.backdrop.clouds.coverage > 1.0f) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.coverage'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "density", &f)) {
                if (!sky_j_to_float(f, &d.backdrop.clouds.density) || d.backdrop.clouds.density < 0.0f) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.density'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "altitude", &f)) {
                if (!sky_j_to_float(f, &d.backdrop.clouds.altitude) || d.backdrop.clouds.altitude <= 0.0f) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.altitude'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "thickness", &f)) {
                if (!sky_j_to_float(f, &d.backdrop.clouds.thickness) || d.backdrop.clouds.thickness <= 0.0f) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.thickness'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "scale", &f)) {
                if (!sky_j_to_float(f, &d.backdrop.clouds.scale) || d.backdrop.clouds.scale <= 0.0f) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.scale'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "wind", &f)) {
                if (!sky_j_parse_floats_exact(f, d.backdrop.clouds.wind, 2)) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.wind'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "silver_lining_g", &f)) {
                if (!sky_j_to_float(f, &d.backdrop.clouds.silver_lining_g) ||
                    d.backdrop.clouds.silver_lining_g < -0.99f || d.backdrop.clouds.silver_lining_g > 0.99f) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.silver_lining_g'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUDS_PARAMS;
            }
            if (sky_j_find_key(k0, k1, "layer0", &f)) {
                if (!sky_j_to_string(f, d.backdrop.clouds.layer0_path, sizeof(d.backdrop.clouds.layer0_path)) ||
                    !sky_validate_rel_qpath(d.backdrop.clouds.layer0_path)) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.layer0'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUD_TEXTURES;
            }
            if (sky_j_find_key(k0, k1, "layer1", &f)) {
                if (!sky_j_to_string(f, d.backdrop.clouds.layer1_path, sizeof(d.backdrop.clouds.layer1_path)) ||
                    !sky_validate_rel_qpath(d.backdrop.clouds.layer1_path)) {
                    sky_set_err(err_buf, err_size, "invalid 'backdrop.clouds.layer1'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.explicit_fields |= R_SKY3D_FLD_CLOUD_TEXTURES;
            }
        }
    }

    /* 6. Lighting, Fog & IBL section */
    if (sky_j_find_key(j0, j1, "lighting", &sub)) {
        const char *l0 = sub.start, *l1 = l0 + sub.len;
        if (sky_j_find_key(l0, l1, "sun_sync", &f)) {
            char ss[32] = { 0 };
            if (!sky_j_to_string(f, ss, sizeof(ss))) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sun_sync'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            if (!Q_stricmp(ss, "auto"))                  d.lighting.sun_sync = R_SKY3D_SUN_SYNC_AUTO;
            else if (!Q_stricmp(ss, "sky_overrides_map")) d.lighting.sun_sync = R_SKY3D_SUN_SYNC_SKY_OVERRIDE;
            else if (!Q_stricmp(ss, "map_overrides_sky")) d.lighting.sun_sync = R_SKY3D_SUN_SYNC_MAP_OVERRIDE;
            else if (!Q_stricmp(ss, "independent"))       d.lighting.sun_sync = R_SKY3D_SUN_SYNC_INDEPENDENT;
            else {
                sky_set_err(err_buf, err_size, "unknown 'lighting.sun_sync' '%s'", ss);
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_SUN_SYNC;
        }
        if (sky_j_find_key(l0, l1, "sun_node", &f)) {
            if (!sky_j_to_string(f, d.lighting.sun_node, sizeof(d.lighting.sun_node))) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sun_node'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_SUN_NODE;
        }
        if (sky_j_find_key(l0, l1, "sun_dir", &f)) {
            if (!sky_j_parse_floats_exact(f, d.lighting.sun_dir, 3) ||
                VectorNormalize(d.lighting.sun_dir) < 1e-4f) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sun_dir'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.lighting.has_sun_dir = true;
            d.explicit_fields |= R_SKY3D_FLD_SUN_DIR;
        } else {
            float az = 0.0f, el = 0.0f;
            bool has_az = sky_j_find_key(l0, l1, "sun_azimuth_deg", &f) && sky_j_to_float(f, &az);
            bool has_el = sky_j_find_key(l0, l1, "sun_elevation_deg", &f) && sky_j_to_float(f, &el);
            if (has_az || has_el) {
                float ar = DEG2RAD(az);
                float er = DEG2RAD(Q_clipf(el, -89.0f, 89.0f));
                d.lighting.sun_dir[0] = cosf(er) * cosf(ar);
                d.lighting.sun_dir[1] = cosf(er) * sinf(ar);
                d.lighting.sun_dir[2] = sinf(er);
                VectorNormalize(d.lighting.sun_dir);
                d.lighting.has_sun_dir = true;
                d.explicit_fields |= R_SKY3D_FLD_SUN_DIR;
            }
        }
        if (sky_j_find_key(l0, l1, "sun_color", &f)) {
            if (!sky_j_parse_floats_exact(f, d.lighting.sun_color, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sun_color'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_SUN_COLOR;
        }
        if (sky_j_find_key(l0, l1, "sun_intensity", &f)) {
            if (!sky_j_to_float(f, &d.lighting.sun_intensity) || d.lighting.sun_intensity < 0.0f) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sun_intensity'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_SUN_INTENSITY;
        }
        if (sky_j_find_key(l0, l1, "ambient_sky", &f)) {
            if (!sky_j_parse_floats_exact(f, d.lighting.ambient_sky, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.ambient_sky'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_AMBIENT;
        }
        if (sky_j_find_key(l0, l1, "ambient_ground", &f)) {
            if (!sky_j_parse_floats_exact(f, d.lighting.ambient_ground, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.ambient_ground'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_AMBIENT;
        }
        sky_jslice_t fog_sl;
        if (sky_j_find_key(l0, l1, "sky_fog", &fog_sl)) {
            const char *f0 = fog_sl.start, *f1 = f0 + fog_sl.len;
            d.lighting.sky_fog_enabled = true;
            if (sky_j_find_key(f0, f1, "enabled", &f)) {
                if (!sky_j_to_bool(f, &d.lighting.sky_fog_enabled)) {
                    sky_set_err(err_buf, err_size, "invalid 'lighting.sky_fog.enabled'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
            }
            if (sky_j_find_key(f0, f1, "color", &f) &&
                !sky_j_parse_floats_exact(f, d.lighting.sky_fog_color, 3)) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sky_fog.color'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            if (sky_j_find_key(f0, f1, "start", &f) &&
                (!sky_j_to_float(f, &d.lighting.sky_fog_start) || d.lighting.sky_fog_start < 0.0f)) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sky_fog.start'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            if (sky_j_find_key(f0, f1, "density", &f) &&
                (!sky_j_to_float(f, &d.lighting.sky_fog_density) || d.lighting.sky_fog_density < 0.0f)) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.sky_fog.density'");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_SKY_FOG;
        }
        if (sky_j_find_key(l0, l1, "world_fog_influence", &f)) {
            if (!sky_j_to_float(f, &d.lighting.world_fog_influence) ||
                d.lighting.world_fog_influence < 0.0f || d.lighting.world_fog_influence > 1.0f) {
                sky_set_err(err_buf, err_size, "invalid 'lighting.world_fog_influence' (must be in [0, 1])");
                return R_SKY3D_ERR_INVALID_VALUE;
            }
            d.explicit_fields |= R_SKY3D_FLD_WORLD_FOG_INF;
        }
        sky_jslice_t ibl_sl;
        if (sky_j_find_key(l0, l1, "ibl", &ibl_sl)) {
            const char *i0 = ibl_sl.start, *i1 = i0 + ibl_sl.len;
            int res = (int)d.lighting.ibl_resolution;
            if (sky_j_find_key(i0, i1, "resolution", &f)) {
                if (!sky_j_to_int(f, &res) || res < 32 || res > 512) {
                    sky_set_err(err_buf, err_size, "invalid 'lighting.ibl.resolution' (expected 32..512)");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
                d.lighting.ibl_resolution = (uint32_t)res;
            }
            if (sky_j_find_key(i0, i1, "exposure_scale", &f)) {
                if (!sky_j_to_float(f, &d.lighting.ibl_exposure) || d.lighting.ibl_exposure <= 0.0f) {
                    sky_set_err(err_buf, err_size, "invalid 'lighting.ibl.exposure_scale'");
                    return R_SKY3D_ERR_INVALID_VALUE;
                }
            }
            d.explicit_fields |= R_SKY3D_FLD_IBL;
        }
    }

    *out_desc = d;
    return R_SKY3D_OK;
}

void R_Sky3D_MergeDescriptor(const r_sky3d_desc_t *parent,
                             const r_sky3d_desc_t *child,
                             r_sky3d_desc_t *out_merged)
{
    if (!parent || !child || !out_merged) return;
    r_sky3d_desc_t m = *parent;
    const uint64_t cf = child->explicit_fields;

    /* Preserve the highest format version & union of feature bits */
    if (child->version.format_major > m.version.format_major ||
        (child->version.format_major == m.version.format_major &&
         child->version.format_minor > m.version.format_minor)) {
        m.version.format_major = child->version.format_major;
        m.version.format_minor = child->version.format_minor;
    }
    if (child->version.min_reader_major > m.version.min_reader_major ||
        (child->version.min_reader_major == m.version.min_reader_major &&
         child->version.min_reader_minor > m.version.min_reader_minor)) {
        m.version.min_reader_major = child->version.min_reader_major;
        m.version.min_reader_minor = child->version.min_reader_minor;
    }
    m.version.required_features |= child->version.required_features;
    m.version.optional_features |= child->version.optional_features;
    m.version.unknown_optional_count += child->version.unknown_optional_count;
    m.explicit_fields |= cf;
    if (child->source_path[0]) {
        Q_strlcpy(m.source_path, child->source_path, sizeof(m.source_path));
    }
    Q_strlcpy(m.extends_ref, child->extends_ref, sizeof(m.extends_ref));

    if (cf & R_SKY3D_FLD_SCENE)          Q_strlcpy(m.scene_path, child->scene_path, sizeof(m.scene_path));
    if (cf & R_SKY3D_FLD_UP_AXIS)        m.up_axis = child->up_axis;
    if (cf & R_SKY3D_FLD_UNIT_SCALE)     m.unit_scale = child->unit_scale;
    if (cf & R_SKY3D_FLD_ANCHOR_NODE)    Q_strlcpy(m.camera.anchor_node, child->camera.anchor_node, sizeof(m.camera.anchor_node));
    if (cf & R_SKY3D_FLD_ANCHOR_OFFSET)  VectorCopy(child->camera.anchor_offset, m.camera.anchor_offset);
    if (cf & R_SKY3D_FLD_WORLD_REF)      VectorCopy(child->camera.world_reference, m.camera.world_reference);
    if (cf & R_SKY3D_FLD_MAP_CENTER_REF) m.camera.use_map_center_ref = child->camera.use_map_center_ref;
    if (cf & R_SKY3D_FLD_PARALLAX)       VectorCopy(child->camera.parallax_scale, m.camera.parallax_scale);
    if (cf & R_SKY3D_FLD_CLAMP) {
        VectorCopy(child->camera.clamp_mins, m.camera.clamp_mins);
        VectorCopy(child->camera.clamp_maxs, m.camera.clamp_maxs);
    }
    if (cf & R_SKY3D_FLD_YAW_OFFSET)     m.camera.yaw_offset_deg = child->camera.yaw_offset_deg;
    if (cf & R_SKY3D_FLD_INHERIT_ROT)    m.camera.inherit_skyrotate = child->camera.inherit_skyrotate;
    if (cf & R_SKY3D_FLD_NEAR_FAR) {
        m.camera.near_clip = child->camera.near_clip;
        m.camera.far_clip = child->camera.far_clip;
    }
    if (cf & R_SKY3D_FLD_BACKDROP_TYPE)  m.backdrop.type = child->backdrop.type;
    if (cf & R_SKY3D_FLD_BACKDROP_COLORS) {
        VectorCopy(child->backdrop.zenith_color, m.backdrop.zenith_color);
        VectorCopy(child->backdrop.horizon_color, m.backdrop.horizon_color);
        VectorCopy(child->backdrop.nadir_color, m.backdrop.nadir_color);
    }
    if (cf & R_SKY3D_FLD_BACKDROP_ATMO) {
        m.backdrop.turbidity = child->backdrop.turbidity;
        m.backdrop.mie_strength = child->backdrop.mie_strength;
        m.backdrop.mie_g = child->backdrop.mie_g;
        m.backdrop.exposure = child->backdrop.exposure;
        m.backdrop.sun_disk_size = child->backdrop.sun_disk_size;
        m.backdrop.sun_disk_intensity = child->backdrop.sun_disk_intensity;
    }
    if (cf & R_SKY3D_FLD_BACKDROP_STARS) m.backdrop.stars_intensity = child->backdrop.stars_intensity;
    if (cf & R_SKY3D_FLD_ENV_KTX2)       Q_strlcpy(m.backdrop.env_ktx2_path, child->backdrop.env_ktx2_path, sizeof(m.backdrop.env_ktx2_path));
    if (cf & R_SKY3D_FLD_CLOUDS_MODE)    m.backdrop.clouds.mode = child->backdrop.clouds.mode;
    if (cf & R_SKY3D_FLD_CLOUDS_COLORS) {
        VectorCopy(child->backdrop.clouds.color_lit, m.backdrop.clouds.color_lit);
        VectorCopy(child->backdrop.clouds.color_shadow, m.backdrop.clouds.color_shadow);
    }
    if (cf & R_SKY3D_FLD_CLOUDS_PARAMS) {
        m.backdrop.clouds.coverage = child->backdrop.clouds.coverage;
        m.backdrop.clouds.density = child->backdrop.clouds.density;
        m.backdrop.clouds.altitude = child->backdrop.clouds.altitude;
        m.backdrop.clouds.thickness = child->backdrop.clouds.thickness;
        m.backdrop.clouds.scale = child->backdrop.clouds.scale;
        m.backdrop.clouds.wind[0] = child->backdrop.clouds.wind[0];
        m.backdrop.clouds.wind[1] = child->backdrop.clouds.wind[1];
        m.backdrop.clouds.silver_lining_g = child->backdrop.clouds.silver_lining_g;
    }
    if (cf & R_SKY3D_FLD_CLOUD_TEXTURES) {
        Q_strlcpy(m.backdrop.clouds.layer0_path, child->backdrop.clouds.layer0_path, sizeof(m.backdrop.clouds.layer0_path));
        Q_strlcpy(m.backdrop.clouds.layer1_path, child->backdrop.clouds.layer1_path, sizeof(m.backdrop.clouds.layer1_path));
    }
    if (cf & R_SKY3D_FLD_SUN_SYNC)       m.lighting.sun_sync = child->lighting.sun_sync;
    if (cf & R_SKY3D_FLD_SUN_NODE)       Q_strlcpy(m.lighting.sun_node, child->lighting.sun_node, sizeof(m.lighting.sun_node));
    if (cf & R_SKY3D_FLD_SUN_DIR) {
        m.lighting.has_sun_dir = child->lighting.has_sun_dir;
        VectorCopy(child->lighting.sun_dir, m.lighting.sun_dir);
    }
    if (cf & R_SKY3D_FLD_SUN_COLOR)      VectorCopy(child->lighting.sun_color, m.lighting.sun_color);
    if (cf & R_SKY3D_FLD_SUN_INTENSITY)  m.lighting.sun_intensity = child->lighting.sun_intensity;
    if (cf & R_SKY3D_FLD_AMBIENT) {
        VectorCopy(child->lighting.ambient_sky, m.lighting.ambient_sky);
        VectorCopy(child->lighting.ambient_ground, m.lighting.ambient_ground);
    }
    if (cf & R_SKY3D_FLD_SKY_FOG) {
        m.lighting.sky_fog_enabled = child->lighting.sky_fog_enabled;
        VectorCopy(child->lighting.sky_fog_color, m.lighting.sky_fog_color);
        m.lighting.sky_fog_start = child->lighting.sky_fog_start;
        m.lighting.sky_fog_density = child->lighting.sky_fog_density;
    }
    if (cf & R_SKY3D_FLD_WORLD_FOG_INF)  m.lighting.world_fog_influence = child->lighting.world_fog_influence;
    if (cf & R_SKY3D_FLD_IBL) {
        m.lighting.ibl_resolution = child->lighting.ibl_resolution;
        m.lighting.ibl_exposure = child->lighting.ibl_exposure;
    }
    if (cf & R_SKY3D_FLD_FALLBACK_CUBE)  Q_strlcpy(m.fallback_cubemap, child->fallback_cubemap, sizeof(m.fallback_cubemap));

    *out_merged = m;
}

/* =========================================================================
 * Linear Algebra, Basis Conversion, Camera & Draw-List Evaluation
 * ========================================================================= */

static void sky_mat4_mul(float out[16], const float a[16], const float b[16])
{
    float tmp[16];
    for (int col = 0; col < 4; ++col) {
        const float b0 = b[col * 4 + 0];
        const float b1 = b[col * 4 + 1];
        const float b2 = b[col * 4 + 2];
        const float b3 = b[col * 4 + 3];
        for (int row = 0; row < 4; ++row) {
            tmp[col * 4 + row] =
                a[0 * 4 + row] * b0 +
                a[1 * 4 + row] * b1 +
                a[2 * 4 + row] * b2 +
                a[3 * 4 + row] * b3;
        }
    }
    memcpy(out, tmp, sizeof(tmp));
}

static bool sky_mat4_invert(const float m[16], float inv_out[16])
{
    float inv[16];
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];

    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];

    inv[2]  =  m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];

    inv[3]  = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9]  + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10] - m[0]*m[6]*m[9]  - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];

    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (!isfinite(det) || fabsf(det) < 1e-12f) {
        memset(inv_out, 0, sizeof(float) * 16u);
        inv_out[0] = inv_out[5] = inv_out[10] = inv_out[15] = 1.0f;
        return false;
    }
    float idet = 1.0f / det;
    for (int i = 0; i < 16; ++i) {
        inv_out[i] = inv[i] * idet;
    }
    return true;
}

static void sky_normal_mat3_from_mat4(const float m[16], float out_n[9])
{
    /* Cofactor / inverse-transpose of upper-left 3x3 (column-major) */
    const float a00 = m[0], a10 = m[1], a20 = m[2];
    const float a01 = m[4], a11 = m[5], a21 = m[6];
    const float a02 = m[8], a12 = m[9], a22 = m[10];

    float c00 =  (a11 * a22 - a12 * a21);
    float c10 = -(a01 * a22 - a02 * a21);
    float c20 =  (a01 * a12 - a02 * a11);
    float c01 = -(a10 * a22 - a12 * a20);
    float c11 =  (a00 * a22 - a02 * a20);
    float c21 = -(a00 * a12 - a02 * a10);
    float c02 =  (a10 * a21 - a11 * a20);
    float c12 = -(a00 * a21 - a01 * a20);
    float c22 =  (a00 * a11 - a01 * a10);

    float det = a00 * c00 + a01 * c01 + a02 * c02;
    if (!isfinite(det) || fabsf(det) < 1e-12f) {
        out_n[0] = 1.0f; out_n[1] = 0.0f; out_n[2] = 0.0f;
        out_n[3] = 0.0f; out_n[4] = 1.0f; out_n[5] = 0.0f;
        out_n[6] = 0.0f; out_n[7] = 0.0f; out_n[8] = 1.0f;
        return;
    }
    float idet = 1.0f / det;
    out_n[0] = c00 * idet; out_n[1] = c10 * idet; out_n[2] = c20 * idet;
    out_n[3] = c01 * idet; out_n[4] = c11 * idet; out_n[5] = c21 * idet;
    out_n[6] = c02 * idet; out_n[7] = c12 * idet; out_n[8] = c22 * idet;
}

static void sky_trs_to_mat4(const vec3_t t, const vec4_t r, const vec3_t s, float m[16])
{
    const float x = r[0], y = r[1], z = r[2], w = r[3];
    const float xx = x * x, yy = y * y, zz = z * z;
    const float xy = x * y, xz = x * z, yz = y * z;
    const float wx = w * x, wy = w * y, wz = w * z;

    m[0]  = (1.0f - 2.0f * (yy + zz)) * s[0];
    m[1]  = (2.0f * (xy + wz))        * s[0];
    m[2]  = (2.0f * (xz - wy))        * s[0];
    m[3]  = 0.0f;

    m[4]  = (2.0f * (xy - wz))        * s[1];
    m[5]  = (1.0f - 2.0f * (xx + zz)) * s[1];
    m[6]  = (2.0f * (yz + wx))        * s[1];
    m[7]  = 0.0f;

    m[8]  = (2.0f * (xz + wy))        * s[2];
    m[9]  = (2.0f * (yz - wx))        * s[2];
    m[10] = (1.0f - 2.0f * (xx + yy)) * s[2];
    m[11] = 0.0f;

    m[12] = t[0];
    m[13] = t[1];
    m[14] = t[2];
    m[15] = 1.0f;
}

void R_Sky3D_BuildBasisMatrix(r_sky3d_up_axis_t up_axis, float unit_scale, float out_mat[16])
{
    if (!out_mat) return;
    memset(out_mat, 0, sizeof(float) * 16u);
    const float s = (isfinite(unit_scale) && unit_scale > 1e-5f) ? unit_scale : 1.0f;
    if (up_axis == R_SKY3D_UP_Z) {
        out_mat[0]  = s;
        out_mat[5]  = s;
        out_mat[10] = s;
        out_mat[15] = 1.0f;
    } else {
        /* Proper right-handed SO(3) rotation (det = +1, zero winding flip):
         * glTF (+X right, +Y up, -Z forward) -> Quake (+X forward, +Y left, +Z up)
         * q.x = -g.z * s,  q.y = -g.x * s,  q.z = +g.y * s */
        out_mat[1]  = -s; /* col 0 (glTF X) -> Quake -Y */
        out_mat[6]  =  s; /* col 1 (glTF Y) -> Quake +Z */
        out_mat[8]  = -s; /* col 2 (glTF Z) -> Quake -X */
        out_mat[15] =  1.0f;
    }
}

static void sky_build_view_proj(const vec3_t org,
                                const vec3_t forward,
                                const vec3_t right,
                                const vec3_t up,
                                float fov_x,
                                float fov_y,
                                float znear,
                                float zfar,
                                float jitter_ndc_x,
                                float jitter_ndc_y,
                                bool vulkan_clip,
                                r_sky3d_camera_t *out_cam)
{
    fov_x = Q_clipf(isfinite(fov_x) ? fov_x : 90.0f, 1.0f, 179.0f);
    fov_y = Q_clipf(isfinite(fov_y) ? fov_y : 60.0f, 1.0f, 179.0f);
    znear = max(isfinite(znear) ? znear : 1.0f, 0.05f);
    zfar  = max(isfinite(zfar) ? zfar : 65536.0f, znear + 16.0f);

    VectorCopy(org, out_cam->origin);
    VectorCopy(forward, out_cam->forward);
    VectorCopy(right, out_cam->right);
    VectorCopy(up, out_cam->up);
    out_cam->fov_x = fov_x;
    out_cam->fov_y = fov_y;
    out_cam->near_clip = znear;
    out_cam->far_clip = zfar;

    /* Column-major view matrix matching R_BuildViewPushEx:
     * eye +X = right, eye +Y = up, eye -Z = forward */
    float *v = out_cam->view_mat;
    v[0]  = right[0];    v[4]  = right[1];    v[8]  = right[2];    v[12] = -DotProduct(right, org);
    v[1]  = up[0];       v[5]  = up[1];       v[9]  = up[2];       v[13] = -DotProduct(up, org);
    v[2]  = -forward[0]; v[6]  = -forward[1]; v[10] = -forward[2]; v[14] =  DotProduct(forward, org);
    v[3]  = 0.0f;        v[7]  = 0.0f;        v[11] = 0.0f;        v[15] =  1.0f;

    const float fx = 1.0f / max(tanf(fov_x * (M_PIf / 360.0f)), 1e-5f);
    const float fy = 1.0f / max(tanf(fov_y * (M_PIf / 360.0f)), 1e-5f);
    const float depth = max(zfar - znear, 1e-4f);

    float *p = out_cam->proj_mat;
    memset(p, 0, sizeof(float) * 16u);
    p[0]  = fx;
    p[5]  = fy;
    p[11] = -1.0f;
    if (vulkan_clip) {
        /* Vulkan depth [0, 1] (negative viewport height handles Y-up parity with GL) */
        p[10] = -zfar / depth;
        p[14] = -(zfar * znear) / depth;
    } else {
        /* OpenGL depth [-1, 1] */
        p[10] = -(zfar + znear) / depth;
        p[14] = -(2.0f * zfar * znear) / depth;
    }

    if (jitter_ndc_x != 0.0f || jitter_ndc_y != 0.0f) {
        R_TAA_ApplyProjectionJitter(p, jitter_ndc_x, jitter_ndc_y);
    }

    sky_mat4_mul(out_cam->view_proj, out_cam->proj_mat, out_cam->view_mat);
    sky_mat4_invert(out_cam->view_proj, out_cam->inv_view_proj);
}

void R_Sky3D_ComputeCamera(const r_sky3d_scene_t *scene,
                           const vec3_t world_vieworg,
                           const vec3_t world_viewangles,
                           float fov_x,
                           float fov_y,
                           float jitter_ndc_x,
                           float jitter_ndc_y,
                           float parallax_mult,
                           float sky_rotate,
                           bool sky_autorotate,
                           const vec3_t sky_axis,
                           float time_sec,
                           bool vulkan_clip,
                           r_sky3d_camera_t *out_cam)
{
    if (!scene || !out_cam) return;
    memset(out_cam, 0, sizeof(*out_cam));
    out_cam->sky_rot[0][0] = 1.0f;
    out_cam->sky_rot[1][1] = 1.0f;
    out_cam->sky_rot[2][2] = 1.0f;

    const r_sky3d_camera_cfg_t *cc = &scene->desc.camera;
    const float pmult = Q_clipf(isfinite(parallax_mult) ? parallax_mult : 1.0f, 0.0f, 2.0f);

    /* Relative world displacement -> parallax-scaled sky displacement */
    vec3_t delta, scaled;
    VectorSubtract(world_vieworg, cc->world_reference, delta);
    scaled[0] = delta[0] * cc->parallax_scale[0] * pmult;
    scaled[1] = delta[1] * cc->parallax_scale[1] * pmult;
    scaled[2] = delta[2] * cc->parallax_scale[2] * pmult;

    /* Apply optional yaw offset around +Z */
    const float yaw_rad = DEG2RAD(cc->yaw_offset_deg);
    const float cy = cosf(yaw_rad), sy = sinf(yaw_rad);
    vec3_t rot_scaled = {
        scaled[0] * cy - scaled[1] * sy,
        scaled[0] * sy + scaled[1] * cy,
        scaled[2]
    };

    vec3_t sky_org;
    for (int k = 0; k < 3; ++k) {
        float v = scene->resolved_anchor[k] + rot_scaled[k];
        sky_org[k] = Q_clipf(v,
                             scene->resolved_anchor[k] + cc->clamp_mins[k],
                             scene->resolved_anchor[k] + cc->clamp_maxs[k]);
    }

    /* Compose view orientation with yaw_offset and optional map skyrotate */
    vec3_t eff_angles;
    VectorCopy(world_viewangles, eff_angles);
    eff_angles[YAW] += cc->yaw_offset_deg;
    VectorCopy(eff_angles, out_cam->viewangles);

    vec3_t fwd, right, up;
    AngleVectors(eff_angles, fwd, right, up);

    if (cc->inherit_skyrotate && fabsf(sky_rotate) > 1e-4f && sky_axis) {
        vec3_t norm_axis;
        if (VectorNormalize2(sky_axis, norm_axis) > 1e-4f) {
            float angle = sky_autorotate ? (time_sec * sky_rotate) : sky_rotate;
            vec3_t rmat[3];
            SetupRotationMatrix(rmat, norm_axis, angle);
            /* Inverse rotation on camera basis matches legacy SkyInverseRotate */
            vec3_t nf, nr, nu;
            for (int k = 0; k < 3; ++k) {
                nf[k] = rmat[0][k] * fwd[0]   + rmat[1][k] * fwd[1]   + rmat[2][k] * fwd[2];
                nr[k] = rmat[0][k] * right[0] + rmat[1][k] * right[1] + rmat[2][k] * right[2];
                nu[k] = rmat[0][k] * up[0]    + rmat[1][k] * up[1]    + rmat[2][k] * up[2];
                out_cam->sky_rot[k][0] = rmat[k][0];
                out_cam->sky_rot[k][1] = rmat[k][1];
                out_cam->sky_rot[k][2] = rmat[k][2];
            }
            VectorNormalize(nf);
            VectorNormalize(nr);
            VectorNormalize(nu);
            VectorCopy(nf, fwd);
            VectorCopy(nr, right);
            VectorCopy(nu, up);
        }
    }

    sky_build_view_proj(sky_org, fwd, right, up,
                        fov_x, fov_y,
                        cc->near_clip, cc->far_clip,
                        jitter_ndc_x, jitter_ndc_y,
                        vulkan_clip, out_cam);
}

void R_Sky3D_ComputeCubemapFaceCamera(const r_sky3d_scene_t *scene,
                                      int face,
                                      bool vulkan_clip,
                                      r_sky3d_camera_t *out_cam)
{
    if (!scene || !out_cam) return;
    memset(out_cam, 0, sizeof(*out_cam));
    out_cam->sky_rot[0][0] = 1.0f;
    out_cam->sky_rot[1][1] = 1.0f;
    out_cam->sky_rot[2][2] = 1.0f;

    /* Quake II face convention matching vk_world_sky.frag / src/refresh/sky.c:
     * 0: +X (rt), 1: -X (lf), 2: +Y (bk), 3: -Y (ft), 4: +Z (up), 5: -Z (dn) */
    static const vec3_t face_fwd[6] = {
        {  1,  0,  0 },
        { -1,  0,  0 },
        {  0,  1,  0 },
        {  0, -1,  0 },
        {  0,  0,  1 },
        {  0,  0, -1 },
    };
    static const vec3_t face_right[6] = {
        {  0, -1,  0 },
        {  0,  1,  0 },
        {  1,  0,  0 },
        { -1,  0,  0 },
        {  0, -1,  0 },
        {  0, -1,  0 },
    };
    static const vec3_t face_up[6] = {
        {  0,  0,  1 },
        {  0,  0,  1 },
        {  0,  0,  1 },
        {  0,  0,  1 },
        { -1,  0,  0 },
        {  1,  0,  0 },
    };
    face = Q_clip(face, 0, 5);

    sky_build_view_proj(scene->resolved_anchor,
                        face_fwd[face], face_right[face], face_up[face],
                        90.0f, 90.0f,
                        scene->desc.camera.near_clip, scene->desc.camera.far_clip,
                        0.0f, 0.0f,
                        vulkan_clip, out_cam);
}

static int sky_cmp_draw_item(const void *a, const void *b)
{
    const r_sky3d_draw_item_t *da = (const r_sky3d_draw_item_t *)a;
    const r_sky3d_draw_item_t *db = (const r_sky3d_draw_item_t *)b;
    /* Opaque / masked before alpha_blend; alpha_blend sorted back-to-front */
    if (da->alpha_blend != db->alpha_blend) {
        return da->alpha_blend ? 1 : -1;
    }
    if (da->alpha_blend) {
        if (da->sort_dist_sq > db->sort_dist_sq) return -1;
        if (da->sort_dist_sq < db->sort_dist_sq) return 1;
        return 0;
    }
    if (da->material_index != db->material_index) {
        return (da->material_index < db->material_index) ? -1 : 1;
    }
    return (da->primitive_index < db->primitive_index) ? -1 :
           ((da->primitive_index > db->primitive_index) ? 1 : 0);
}

static bool sky_has_drawable_model(const r_sky3d_scene_t *scene)
{
    if (!scene || !scene->active || !scene->has_gltf_scene) return false;
    const r_gltf_model_t *gm = &scene->model;
    return gm->primitives && gm->num_primitives && gm->num_primitives <= R_GLTF_MAX_PRIMS &&
           gm->num_meshes <= R_GLTF_MAX_MESHES && gm->num_scene_nodes <= R_GLTF_MAX_NODES &&
           (!gm->num_scene_nodes || gm->scene_nodes);
}

static uint32_t sky_instance_count(const r_gltf_scene_node_t *node)
{
    return node->instances && node->num_instances ? min(node->num_instances, R_GLTF_MAX_INSTANCES) : 1u;
}

uint32_t R_Sky3D_CountDraws(const r_sky3d_scene_t *scene)
{
    if (!sky_has_drawable_model(scene)) return 0;
    const r_gltf_model_t *gm = &scene->model;
    if (!gm->num_scene_nodes) return gm->num_primitives;

    uint32_t prim_counts[R_GLTF_MAX_MESHES] = { 0 };
    for (uint32_t i = 0; i < gm->num_primitives; ++i) {
        uint32_t mesh = (uint32_t)gm->primitives[i].mesh_index;
        if (mesh < gm->num_meshes) ++prim_counts[mesh];
    }
    uint32_t total = 0;
    for (uint32_t i = 0; i < gm->num_scene_nodes; ++i) {
        const r_gltf_scene_node_t *node = &gm->scene_nodes[i];
        uint32_t mesh = (uint32_t)node->mesh_index;
        if (mesh >= gm->num_meshes) continue;
        total += prim_counts[mesh] * sky_instance_count(node);
        if (total >= R_SKY3D_MAX_DRAW_INSTANCES) return R_SKY3D_MAX_DRAW_INSTANCES;
    }
    return total;
}

static void sky_fill_draw_item(const r_gltf_model_t *gm, uint32_t pi, const float model[16],
                               const float normal[9], float dist_sq, r_sky3d_draw_item_t *it)
{
    int mi = gm->primitives[pi].material_index;
    const r_gltf_material_t *mat = gm->materials && (uint32_t)mi < gm->num_materials
        ? &gm->materials[mi] : NULL;
    it->primitive_index = pi;
    it->material_index = mi;
    memcpy(it->model_mat, model, sizeof(it->model_mat));
    memcpy(it->normal_mat, normal, sizeof(it->normal_mat));
    it->sort_dist_sq = dist_sq;
    it->alpha_blend = mat && mat->alpha_blend;
    it->alpha_mask = mat && mat->alpha_mask;
    it->double_sided = mat && mat->double_sided;
    it->unlit = mat && mat->unlit;
}

uint32_t R_Sky3D_BuildDrawList(const r_sky3d_scene_t *scene,
                               const vec3_t cam_org,
                               float time_sec,
                               bool allow_anim,
                               r_sky3d_draw_item_t *out_items,
                               uint32_t max_items)
{
    if (!sky_has_drawable_model(scene) || !out_items || !max_items) {
        return 0u;
    }
    const r_gltf_model_t *gm = &scene->model;
    max_items = min(max_items, R_SKY3D_MAX_DRAW_INSTANCES);

    float basis[16];
    R_Sky3D_BuildBasisMatrix(scene->desc.up_axis, scene->desc.unit_scale, basis);

    uint32_t count = 0;

    if (gm->num_scene_nodes > 0) {
        /* Build one chain per mesh in file order. Avoid scanning unrelated
         * primitives for each instance, including nodes with empty meshes. */
        uint32_t first[R_GLTF_MAX_MESHES], next[R_GLTF_MAX_PRIMS];
        for (uint32_t i = 0; i < gm->num_meshes; ++i) first[i] = gm->num_primitives;
        for (uint32_t i = gm->num_primitives; i-- > 0;) {
            uint32_t mesh = (uint32_t)gm->primitives[i].mesh_index;
            if (mesh >= gm->num_meshes) continue;
            next[i] = first[mesh];
            first[mesh] = i;
        }
        const uint32_t nn = gm->num_scene_nodes;
        float stack_mats[64 * 16];
        float *heap_mats = NULL;
        const bool animate = allow_anim && scene->has_animations && time_sec > 0.0f;
        const float *node_mats = scene->initial_node_mats;
        if (animate || !node_mats) {
            if (nn > 64u) heap_mats = (float *)malloc((size_t)nn * 16u * sizeof(float));
            float *scratch = nn > 64u ? heap_mats : stack_mats;
            if (scratch) {
                R_Gltf_EvaluateNodes(gm, 0u, animate ? time_sec : 0.0f, scratch);
                node_mats = scratch;
            }
            if (!node_mats) return 0u;
        }

        for (uint32_t ni = 0; ni < nn && count < max_items; ++ni) {
            const r_gltf_scene_node_t *sn = &gm->scene_nodes[ni];
            if ((uint32_t)sn->mesh_index >= gm->num_meshes ||
                first[sn->mesh_index] == gm->num_primitives) {
                continue;
            }
            const float *nmat = node_mats + (size_t)ni * 16u;
            const uint32_t ninst = sky_instance_count(sn);

            for (uint32_t ii = 0; ii < ninst && count < max_items; ++ii) {
                float gltf_world[16];
                if (sn->instances && sn->num_instances > 0) {
                    float imat[16];
                    sky_trs_to_mat4(sn->instances[ii].translation,
                                    sn->instances[ii].rotation,
                                    sn->instances[ii].scale, imat);
                    sky_mat4_mul(gltf_world, nmat, imat);
                } else {
                    memcpy(gltf_world, nmat, sizeof(gltf_world));
                }

                float quake_model[16];
                sky_mat4_mul(quake_model, basis, gltf_world);
                float nrm_mat[9];
                sky_normal_mat3_from_mat4(quake_model, nrm_mat);

                vec3_t obj_pos = { quake_model[12], quake_model[13], quake_model[14] };
                float dist_sq = cam_org ? DistanceSquared(obj_pos, cam_org) : 0.0f;

                for (uint32_t pi = first[sn->mesh_index]; pi < gm->num_primitives && count < max_items; pi = next[pi]) {
                    sky_fill_draw_item(gm, pi, quake_model, nrm_mat, dist_sq, &out_items[count++]);
                }
            }
        }
        free(heap_mats);
    } else {
        /* Fallback when a glTF asset omits the nodes[] array */
        float nrm_mat[9];
        sky_normal_mat3_from_mat4(basis, nrm_mat);
        for (uint32_t pi = 0; pi < gm->num_primitives && count < max_items; ++pi) {
            sky_fill_draw_item(gm, pi, basis, nrm_mat, 0.0f, &out_items[count++]);
        }
    }

    /* A run of opaque instances often arrives fully sorted. */
    for (uint32_t i = 1; i < count; ++i) {
        if (sky_cmp_draw_item(&out_items[i - 1], &out_items[i]) > 0) {
            qsort(out_items, count, sizeof(r_sky3d_draw_item_t), sky_cmp_draw_item);
            break;
        }
    }
    return count;
}

/* =========================================================================
 * Runtime State, Multi-Profile Resolution & Console Commands
 * ========================================================================= */

static r_sky3d_scene_t g_sky3d;
static r_sky3d_stats_t g_sky3d_stats;
static char            g_sky3d_map_name[MAX_QPATH];
static uint32_t        g_sky3d_bsp_checksum;
static vec3_t          g_sky3d_world_center;
static char            g_sky3d_classic_sky_tex[MAX_QPATH];
static char            g_sky3d_env_sky_name[MAX_QPATH];
static float           g_sky3d_world_sky_rotate;
static bool            g_sky3d_world_sky_autorotate;
static vec3_t          g_sky3d_world_sky_axis = { 0.0f, 0.0f, 1.0f };

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_sky3d;
static cvar_t *r_sky3d_parallax;
static cvar_t *r_sky3d_anim;
static cvar_t *r_sky3d_clouds;
static cvar_t *r_sky3d_reflections;
static cvar_t *r_sky3d_override;
static cvar_t *r_sky3d_debug;
static bool    g_sky3d_cmds_registered;
static uint64_t g_sky3d_vfs_gen;
static bool    g_sky3d_vfs_scanned;
static bool    g_sky3d_vfs_has_candidates;

static void sky3d_clear_scene(void)
{
    uint32_t next_gen = g_sky3d.generation + 1u;
    free(g_sky3d.initial_node_mats);
    if (g_sky3d.has_gltf_scene) {
        R_Gltf_Free(&g_sky3d.model);
    }
    memset(&g_sky3d, 0, sizeof(g_sky3d));
    g_sky3d.generation = next_gen;
    memset(&g_sky3d_stats, 0, sizeof(g_sky3d_stats));
}

static bool sky3d_vfs_any_candidates(void)
{
    uint64_t gen = FS_GetGeneration();
    if (g_sky3d_vfs_scanned && g_sky3d_vfs_gen == gen) {
        return g_sky3d_vfs_has_candidates;
    }
    g_sky3d_vfs_scanned = true;
    g_sky3d_vfs_gen = gen;
    g_sky3d_vfs_has_candidates =
        FS_HasAnyFileWithExt(FS_EXT_BIT_JSON | FS_EXT_BIT_GLB, 0);
    return g_sky3d_vfs_has_candidates;
}

static bool sky3d_load_file_vfs_or_sidecar(const char *qpath, byte **out_buf, size_t *out_len)
{
    *out_buf = NULL;
    *out_len = 0;
    if (!qpath || !qpath[0]) return false;

    void *raw = NULL;
    int len = FS_LoadFile(qpath, &raw);
    if (len > 0 && raw) {
        byte *copy = (byte *)malloc((size_t)len + 1u);
        if (!copy) {
            FS_FreeFile(raw);
            return false;
        }
        memcpy(copy, raw, (size_t)len);
        copy[len] = '\0';
        FS_FreeFile(raw);
        *out_buf = copy;
        *out_len = (size_t)len;
        return true;
    }
    if (raw) FS_FreeFile(raw);

    void *sc = NULL;
    size_t sc_len = 0;
    if (FS_SidecarPkg_LoadFile(qpath, &sc, &sc_len) && sc && sc_len > 0) {
        byte *copy = (byte *)malloc(sc_len + 1u);
        if (!copy) {
            FS_SidecarPkg_Free(sc);
            return false;
        }
        memcpy(copy, sc, sc_len);
        copy[sc_len] = '\0';
        FS_SidecarPkg_Free(sc);
        *out_buf = copy;
        *out_len = sc_len;
        return true;
    }
    FS_SidecarPkg_Free(sc);
    return false;
}

static bool sky3d_resolve_extends_path(const char *extends_ref, char *out_path, size_t out_size)
{
    if (!extends_ref || !extends_ref[0] || !out_path || !out_size) return false;
    if (Q_stristr(extends_ref, ".sky.json")) {
        if (!Q_strncasecmp(extends_ref, "skies/", 6)) {
            Q_strlcpy(out_path, extends_ref, out_size);
        } else {
            Q_snprintf(out_path, out_size, "skies/%s", extends_ref);
        }
        return true;
    }
    if (!Q_strncasecmp(extends_ref, "skies/", 6)) {
        Q_snprintf(out_path, out_size, "%s.sky.json", extends_ref);
    } else {
        Q_snprintf(out_path, out_size, "skies/%s.sky.json", extends_ref);
    }
    return true;
}

static r_sky3d_parse_status_t sky3d_load_desc_recursive(const char *qpath,
                                                        uint32_t depth,
                                                        char visited[][MAX_QPATH],
                                                        uint32_t *visited_count,
                                                        r_sky3d_desc_t *out_desc,
                                                        char *err_buf,
                                                        size_t err_size)
{
    if (depth > R_SKY3D_MAX_EXTENDS_DEPTH) {
        sky_set_err(err_buf, err_size, "inheritance depth exceeded maximum (%u)", R_SKY3D_MAX_EXTENDS_DEPTH);
        return R_SKY3D_ERR_INHERIT_CYCLE;
    }
    for (uint32_t i = 0; i < *visited_count; ++i) {
        if (!Q_stricmp(visited[i], qpath)) {
            sky_set_err(err_buf, err_size, "inheritance cycle detected at '%s'", qpath);
            return R_SKY3D_ERR_INHERIT_CYCLE;
        }
    }
    if (*visited_count < R_SKY3D_MAX_EXTENDS_DEPTH + 2u) {
        Q_strlcpy(visited[(*visited_count)++], qpath, MAX_QPATH);
    }

    byte *buf = NULL;
    size_t len = 0;
    if (!sky3d_load_file_vfs_or_sidecar(qpath, &buf, &len)) {
        sky_set_err(err_buf, err_size, "failed to load '%s'", qpath);
        return (depth > 0) ? R_SKY3D_ERR_MISSING_PARENT : R_SKY3D_ERR_MALFORMED_JSON;
    }

    r_sky3d_desc_t child;
    r_sky3d_parse_status_t st = R_Sky3D_ParseDescriptorJson((const char *)buf, len, &child, err_buf, err_size);
    free(buf);
    if (st != R_SKY3D_OK) {
        return st;
    }
    Q_strlcpy(child.source_path, qpath, sizeof(child.source_path));

    if (child.extends_ref[0]) {
        char parent_path[MAX_QPATH];
        sky3d_resolve_extends_path(child.extends_ref, parent_path, sizeof(parent_path));
        r_sky3d_desc_t parent;
        st = sky3d_load_desc_recursive(parent_path, depth + 1u, visited, visited_count,
                                       &parent, err_buf, err_size);
        if (st != R_SKY3D_OK) {
            return st;
        }
        R_Sky3D_MergeDescriptor(&parent, &child, out_desc);
    } else {
        *out_desc = child;
    }
    return R_SKY3D_OK;
}

static bool sky3d_candidate_exists(const char *qpath)
{
    if (!qpath || !qpath[0]) return false;
    if (FS_FileExistsEx(qpath, FS_TYPE_ANY)) return true;
    void *sc = NULL;
    size_t sc_len = 0;
    bool ok = FS_SidecarPkg_LoadFile(qpath, &sc, &sc_len) && sc && sc_len > 0;
    FS_SidecarPkg_Free(sc);
    return ok;
}

static void sky3d_extract_scene_metadata(r_sky3d_scene_t *sc)
{
    /* 1. Resolve anchor from named glTF node (if present) + anchor_offset */
    VectorCopy(sc->desc.camera.anchor_offset, sc->resolved_anchor);
    if (sc->desc.camera.use_map_center_ref) {
        VectorCopy(g_sky3d_world_center, sc->desc.camera.world_reference);
    }

    float basis[16];
    R_Sky3D_BuildBasisMatrix(sc->desc.up_axis, sc->desc.unit_scale, basis);

    sc->has_animations = (sc->has_gltf_scene && sc->model.num_animations > 0);
    sc->num_lights = 0;
    sc->has_effective_sun = false;

    if (sc->has_gltf_scene && sc->model.scene_nodes && sc->model.num_scene_nodes > 0) {
        const uint32_t nn = sc->model.num_scene_nodes;
        float *node_mats = (float *)malloc((size_t)nn * 16u * sizeof(float));
        if (node_mats) {
            R_Gltf_EvaluateNodes(&sc->model, 0u, 0.0f, node_mats);

            if (sc->desc.camera.anchor_node[0]) {
                int ai = R_Gltf_FindSceneNode(&sc->model, sc->desc.camera.anchor_node);
                if (ai >= 0) {
                    float qm[16];
                    sky_mat4_mul(qm, basis, node_mats + (size_t)ai * 16u);
                    sc->resolved_anchor[0] = qm[12] + sc->desc.camera.anchor_offset[0];
                    sc->resolved_anchor[1] = qm[13] + sc->desc.camera.anchor_offset[1];
                    sc->resolved_anchor[2] = qm[14] + sc->desc.camera.anchor_offset[2];
                }
            }

            /* Extract KHR_lights_punctual scene lights into Quake Z-up space */
            int sun_node_idx = sc->desc.lighting.sun_node[0]
                ? R_Gltf_FindSceneNode(&sc->model, sc->desc.lighting.sun_node)
                : -1;
            for (uint32_t ni = 0; ni < nn && sc->num_lights < R_SKY3D_MAX_SKY_LIGHTS; ++ni) {
                int li = sc->model.scene_nodes[ni].light_index;
                if (li < 0 || (uint32_t)li >= sc->model.num_lights) continue;
                const r_gltf_light_t *gl = &sc->model.lights[li];
                float qm[16];
                sky_mat4_mul(qm, basis, node_mats + (size_t)ni * 16u);

                r_sky3d_light_t *sl = &sc->lights[sc->num_lights++];
                sl->kind = gl->kind;
                VectorSet(sl->position, qm[12], qm[13], qm[14]);
                /* glTF lights emit along local -Z -> transform column 2 negated */
                VectorSet(sl->direction, -qm[8], -qm[9], -qm[10]);
                if (VectorNormalize(sl->direction) < 1e-4f) {
                    VectorSet(sl->direction, 0.0f, 0.0f, -1.0f);
                }
                VectorCopy(gl->color, sl->color);
                sl->intensity = gl->intensity;
                sl->range = gl->range * sc->desc.unit_scale;
                sl->inner_cone_cos = gl->inner_cone_cos;
                sl->outer_cone_cos = gl->outer_cone_cos;

                if (gl->kind == R_GLTF_LIGHT_DIRECTIONAL &&
                    (!sc->has_effective_sun || (int)ni == sun_node_idx)) {
                    /* Sun direction toward sun is opposite of light emission direction */
                    VectorNegate(sl->direction, sc->effective_sun_dir);
                    VectorCopy(sl->color, sc->effective_sun_color);
                    sc->effective_sun_intensity = max(sl->intensity, 0.1f);
                    sc->has_effective_sun = true;
                }
            }
            sc->initial_node_mats = node_mats;
        }
    }

    /* Descriptor sun overrides/defaults */
    if (sc->desc.lighting.has_sun_dir || !sc->has_effective_sun) {
        VectorCopy(sc->desc.lighting.sun_dir, sc->effective_sun_dir);
        if (VectorNormalize(sc->effective_sun_dir) < 1e-4f) {
            VectorSet(sc->effective_sun_dir, 0.45f, 0.35f, 0.82f);
            VectorNormalize(sc->effective_sun_dir);
        }
        VectorCopy(sc->desc.lighting.sun_color, sc->effective_sun_color);
        sc->effective_sun_intensity = sc->desc.lighting.sun_intensity;
        sc->has_effective_sun = (sc->desc.lighting.has_sun_dir ||
                                 sc->desc.backdrop.type == R_SKY3D_BACKDROP_ATMOSPHERE);
    }
    if (sc->desc.explicit_fields & R_SKY3D_FLD_SUN_COLOR) {
        VectorCopy(sc->desc.lighting.sun_color, sc->effective_sun_color);
    }
    if (sc->desc.explicit_fields & R_SKY3D_FLD_SUN_INTENSITY) {
        sc->effective_sun_intensity = sc->desc.lighting.sun_intensity;
    }
}

static bool sky3d_try_activate_path(const char *path, r_sky3d_match_kind_t match_kind)
{
    if (!path || !path[0]) return false;
    const bool is_json = (Q_stristr(path, ".json") != NULL);

    r_sky3d_desc_t desc;
    r_gltf_model_t model;
    memset(&model, 0, sizeof(model));
    bool has_model = false;
    char err[256] = { 0 };

    if (is_json) {
        char visited[R_SKY3D_MAX_EXTENDS_DEPTH + 2u][MAX_QPATH];
        uint32_t vcnt = 0;
        r_sky3d_parse_status_t st = sky3d_load_desc_recursive(path, 0u, visited, &vcnt,
                                                              &desc, err, sizeof(err));
        if (st != R_SKY3D_OK) {
            Com_WPrintf("sky3d: rejected '%s' (%s): %s — falling back to stock sky\n",
                        path, R_Sky3D_ParseStatusName(st), err);
            return false;
        }
        if (desc.scene_path[0]) {
            if (R_Gltf_LoadFromVfs(desc.scene_path, &model)) {
                has_model = true;
            } else {
                Com_WPrintf("sky3d: failed to load glTF scene '%s' referenced by '%s'\n",
                            desc.scene_path, path);
                return false;
            }
        }
    } else {
        /* Standalone .glb / .gltf with optional embedded extras.fntech2_sky */
        if (!R_Gltf_LoadFromVfs(path, &model)) {
            Com_WPrintf("sky3d: failed to load glTF sky '%s'\n", path);
            return false;
        }
        has_model = true;
        if (model.extras_sky_json && model.extras_sky_json[0]) {
            r_sky3d_parse_status_t st = R_Sky3D_ParseDescriptorJson(
                model.extras_sky_json, strlen(model.extras_sky_json),
                &desc, err, sizeof(err));
            if (st != R_SKY3D_OK) {
                Com_WPrintf("sky3d: rejected embedded sky descriptor in '%s' (%s): %s\n",
                            path, R_Sky3D_ParseStatusName(st), err);
                R_Gltf_Free(&model);
                return false;
            }
        } else {
            R_Sky3D_InitDefaultDesc(&desc);
        }
        Q_strlcpy(desc.source_path, path, sizeof(desc.source_path));
        Q_strlcpy(desc.scene_path, path, sizeof(desc.scene_path));
    }

    sky3d_clear_scene();
    g_sky3d.active = true;
    g_sky3d.has_gltf_scene = has_model;
    g_sky3d.match_kind = match_kind;
    g_sky3d.desc = desc;
    if (has_model) {
        g_sky3d.model = model;
    }
    sky3d_extract_scene_metadata(&g_sky3d);

    Com_DPrintf("sky3d: active [%s] '%s' (format v%u.%u, min_reader %u.%u, gltf=%d, prims=%u, nodes=%u)\n",
                R_Sky3D_MatchKindName(match_kind),
                g_sky3d.desc.source_path,
                g_sky3d.desc.version.format_major, g_sky3d.desc.version.format_minor,
                g_sky3d.desc.version.min_reader_major, g_sky3d.desc.version.min_reader_minor,
                has_model ? 1 : 0,
                has_model ? g_sky3d.model.num_primitives : 0u,
                has_model ? g_sky3d.model.num_scene_nodes : 0u);
    return true;
}

static void sky3d_sanitize_stem(const char *in, char *out, size_t out_size)
{
    if (!in || !in[0] || !out || !out_size) {
        if (out && out_size) out[0] = '\0';
        return;
    }
    char bare[MAX_QPATH];
    COM_StripExtension(bare, in, sizeof(bare));
    const char *slash = strrchr(bare, '/');
    const char *bslash = strrchr(bare, '\\');
    const char *base = bare;
    if (slash && (!bslash || slash > bslash)) base = slash + 1;
    else if (bslash) base = bslash + 1;
    while (*base == '*') base++;
    size_t j = 0;
    for (size_t i = 0; base[i] && j + 1u < out_size; ++i) {
        unsigned char c = (unsigned char)base[i];
        if (isalnum(c) || c == '_' || c == '-' || c == '.') {
            out[j++] = (char)tolower(c);
        }
    }
    out[j] = '\0';
}

static const char *const sky3d_extensions[] = { ".sky.json", ".glb", ".gltf" };

static bool sky3d_try_env(const char *profile, const char *stem, size_t len)
{
    char cand[MAX_QPATH];
    for (size_t e = 0; e < q_countof(sky3d_extensions); ++e) {
        if (Q_snprintf(cand, sizeof(cand), "skies/%s%senv/%.*s%s",
                       profile ? profile : "", profile ? "/" : "",
                       (int)len, stem, sky3d_extensions[e]) < sizeof(cand) &&
            sky3d_candidate_exists(cand) &&
            sky3d_try_activate_path(cand, profile ? R_SKY3D_MATCH_PROFILE_ENV : R_SKY3D_MATCH_ENV))
            return true;
    }
    return false;
}

static void sky3d_resolve_active(void)
{
    if (!r_sky3d || r_sky3d->integer <= 0) {
        if (g_sky3d.active) {
            sky3d_clear_scene();
        }
        return;
    }

    const bool has_override = (r_sky3d_override && r_sky3d_override->string[0] != '\0');
    if (!has_override && !sky3d_vfs_any_candidates()) {
        if (g_sky3d.active) {
            sky3d_clear_scene();
        }
        return;
    }

    char cand[MAX_QPATH];

    /* 1. Explicit console override (r_sky3d_override) */
    if (has_override) {
        const char *ov = r_sky3d_override->string;
        if (sky3d_candidate_exists(ov) && sky3d_try_activate_path(ov, R_SKY3D_MATCH_OVERRIDE)) {
            return;
        }
        if (Q_snprintf(cand, sizeof(cand), "skies/%s.sky.json", ov) < sizeof(cand) &&
            sky3d_candidate_exists(cand) && sky3d_try_activate_path(cand, R_SKY3D_MATCH_OVERRIDE)) {
            return;
        }
        if (Q_snprintf(cand, sizeof(cand), "skies/env/%s.sky.json", ov) < sizeof(cand) &&
            sky3d_candidate_exists(cand) && sky3d_try_activate_path(cand, R_SKY3D_MATCH_OVERRIDE)) {
            return;
        }
        if (Q_snprintf(cand, sizeof(cand), "skies/env/%s.glb", ov) < sizeof(cand) &&
            sky3d_candidate_exists(cand) && sky3d_try_activate_path(cand, R_SKY3D_MATCH_OVERRIDE)) {
            return;
        }
    }

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const char *prof_key = (prof && prof->key && prof->key[0]) ? prof->key : NULL;

    char map_stem[MAX_QPATH] = { 0 };
    sky3d_sanitize_stem(g_sky3d_map_name, map_stem, sizeof(map_stem));

    /* 2. Per-map CRC override: skies/maps/<map>@<crc4>.{sky.json,glb,gltf} */
    if (map_stem[0] && g_sky3d_bsp_checksum != 0u) {
        uint16_t crc4 = (uint16_t)(g_sky3d_bsp_checksum & 0xFFFFu);
        for (size_t e = 0; e < q_countof(sky3d_extensions); ++e) {
            if (Q_snprintf(cand, sizeof(cand), "skies/maps/%s@%04x%s", map_stem, crc4, sky3d_extensions[e]) < sizeof(cand) &&
                sky3d_candidate_exists(cand) &&
                sky3d_try_activate_path(cand, R_SKY3D_MATCH_MAP_CRC)) {
                return;
            }
        }
    }

    /* 3. Per-map name override: skies/maps/<map>.{sky.json,glb,gltf} */
    if (map_stem[0]) {
        for (size_t e = 0; e < q_countof(sky3d_extensions); ++e) {
            if (Q_snprintf(cand, sizeof(cand), "skies/maps/%s%s", map_stem, sky3d_extensions[e]) < sizeof(cand) &&
                sky3d_candidate_exists(cand) &&
                sky3d_try_activate_path(cand, R_SKY3D_MATCH_MAP_NAME)) {
                return;
            }
        }
    }

    /* 4. Stock env-map replacement (profile-scoped, then generic) */
    char env_stem[MAX_QPATH] = { 0 };
    sky3d_sanitize_stem(g_sky3d_env_sky_name, env_stem, sizeof(env_stem));
    if (env_stem[0]) {
        /* Stock Quake II sky names often include a face separator (unit1_).
           Prefer the exact name within each scope, then try without it. */
        size_t len = strlen(env_stem);
        bool trim = len > 1 && env_stem[len - 1] == '_';
        if (prof_key && (sky3d_try_env(prof_key, env_stem, len) ||
                         (trim && sky3d_try_env(prof_key, env_stem, len - 1))))
            return;
        if (sky3d_try_env(NULL, env_stem, len) ||
            (trim && sky3d_try_env(NULL, env_stem, len - 1)))
            return;
    }

    /* 5. Stock scrolling cloud-sky replacement (profile-scoped, then generic) */
    char cld_stem[MAX_QPATH] = { 0 };
    sky3d_sanitize_stem(g_sky3d_classic_sky_tex, cld_stem, sizeof(cld_stem));
    if (cld_stem[0]) {
        if (prof_key) {
            for (size_t e = 0; e < q_countof(sky3d_extensions); ++e) {
                if (Q_snprintf(cand, sizeof(cand), "skies/%s/cloud/%s%s", prof_key, cld_stem, sky3d_extensions[e]) < sizeof(cand) &&
                    sky3d_candidate_exists(cand) &&
                    sky3d_try_activate_path(cand, R_SKY3D_MATCH_PROFILE_CLD)) {
                    return;
                }
            }
        }
        for (size_t e = 0; e < q_countof(sky3d_extensions); ++e) {
            if (Q_snprintf(cand, sizeof(cand), "skies/cloud/%s%s", cld_stem, sky3d_extensions[e]) < sizeof(cand) &&
                sky3d_candidate_exists(cand) &&
                sky3d_try_activate_path(cand, R_SKY3D_MATCH_CLOUD)) {
                return;
            }
        }
    }

    if (g_sky3d.active) {
        sky3d_clear_scene();
    }
}

static void sky3d_cvar_changed(cvar_t *self)
{
    (void)self;
    g_sky3d_vfs_scanned = false;
    sky3d_resolve_active();
}

static void R_Sky3D_Info_f(void)
{
    Com_Printf("fntech2 3D Portal Sky reader v%u.%u (r_sky3d=%d)\n",
               R_SKY3D_READER_MAJOR, R_SKY3D_READER_MINOR,
               r_sky3d ? r_sky3d->integer : 0);
    if (!g_sky3d.active) {
        Com_Printf("  status: inactive (stock sky) | map=%s env=%s cloud=%s\n",
                   g_sky3d_map_name[0] ? g_sky3d_map_name : "<none>",
                   g_sky3d_env_sky_name[0] ? g_sky3d_env_sky_name : "<none>",
                   g_sky3d_classic_sky_tex[0] ? g_sky3d_classic_sky_tex : "<none>");
        return;
    }
    const r_sky3d_desc_t *d = &g_sky3d.desc;
    Com_Printf("  status: ACTIVE (%s) | mode=%d | gen=%u\n",
               R_Sky3D_MatchKindName(g_sky3d.match_kind),
               (int)R_Sky3D_GetEffectiveMode(),
               g_sky3d.generation);
    Com_Printf("  source: %s (format v%u.%u, min_reader v%u.%u, req=0x%x, opt=0x%x, unk_opt=%u)\n",
               d->source_path,
               d->version.format_major, d->version.format_minor,
               d->version.min_reader_major, d->version.min_reader_minor,
               d->version.required_features, d->version.optional_features,
               d->version.unknown_optional_count);
    Com_Printf("  scene:  %s | prims=%u nodes=%u lights=%u anims=%u\n",
               d->scene_path[0] ? d->scene_path : "<procedural-only>",
               g_sky3d.has_gltf_scene ? g_sky3d.model.num_primitives : 0u,
               g_sky3d.has_gltf_scene ? g_sky3d.model.num_scene_nodes : 0u,
               g_sky3d.num_lights,
               g_sky3d.has_gltf_scene ? g_sky3d.model.num_animations : 0u);
    Com_Printf("  camera: anchor=(%.1f %.1f %.1f) parallax=(%.4f %.4f %.4f) yaw=%.1f clip=[%.1f..%.1f]\n",
               g_sky3d.resolved_anchor[0], g_sky3d.resolved_anchor[1], g_sky3d.resolved_anchor[2],
               d->camera.parallax_scale[0], d->camera.parallax_scale[1], d->camera.parallax_scale[2],
               d->camera.yaw_offset_deg, d->camera.near_clip, d->camera.far_clip);
    Com_Printf("  stats:  draws=%u tris=%u stencil=%d indoors=%d ibl=%d vram=%.2f MiB\n",
               g_sky3d_stats.draws_this_frame, g_sky3d_stats.triangles_this_frame,
               g_sky3d_stats.used_stencil_path ? 1 : 0,
               g_sky3d_stats.skipped_indoors ? 1 : 0,
               g_sky3d_stats.ibl_baked ? 1 : 0,
               (double)g_sky3d_stats.vram_bytes / (1024.0 * 1024.0));
}

static void R_Sky3D_Reload_f(void)
{
    R_Sky3D_Reload();
    R_Sky3D_Info_f();
}
#endif

void R_Sky3D_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_sky3d) {
        r_sky3d = Cvar_Get("r_sky3d", "2", CVAR_ARCHIVE);
    }
    r_sky3d->changed = sky3d_cvar_changed;
    if (!r_sky3d_parallax) {
        r_sky3d_parallax = Cvar_Get("r_sky3d_parallax", "1.0", CVAR_ARCHIVE);
    }
    if (!r_sky3d_anim) {
        r_sky3d_anim = Cvar_Get("r_sky3d_anim", "1", CVAR_ARCHIVE);
    }
    if (!r_sky3d_clouds) {
        r_sky3d_clouds = Cvar_Get("r_sky3d_clouds", "2", CVAR_ARCHIVE);
    }
    if (!r_sky3d_reflections) {
        r_sky3d_reflections = Cvar_Get("r_sky3d_reflections", "0", CVAR_ARCHIVE);
    }
    if (!r_sky3d_override) {
        r_sky3d_override = Cvar_Get("r_sky3d_override", "", 0);
    }
    r_sky3d_override->changed = sky3d_cvar_changed;
    if (!r_sky3d_debug) {
        r_sky3d_debug = Cvar_Get("r_sky3d_debug", "0", 0);
    }
#endif
}

void R_Sky3D_Init(void)
{
    R_Sky3D_RegisterCvars();
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!g_sky3d_cmds_registered) {
        Cmd_AddCommand("sky3dinfo", R_Sky3D_Info_f);
        Cmd_AddCommand("sky3d_reload", R_Sky3D_Reload_f);
        g_sky3d_cmds_registered = true;
    }
#endif
}

void R_Sky3D_Shutdown(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (g_sky3d_cmds_registered) {
        Cmd_RemoveCommand("sky3dinfo");
        Cmd_RemoveCommand("sky3d_reload");
        g_sky3d_cmds_registered = false;
    }
    if (r_sky3d && r_sky3d->changed == sky3d_cvar_changed) {
        r_sky3d->changed = NULL;
    }
    if (r_sky3d_override && r_sky3d_override->changed == sky3d_cvar_changed) {
        r_sky3d_override->changed = NULL;
    }
    sky3d_clear_scene();
    g_sky3d_vfs_scanned = false;
#endif
}

r_sky3d_mode_t R_Sky3D_GetEffectiveMode(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_sky3d || !g_sky3d.active) {
        return R_SKY3D_MODE_OFF;
    }
    int v = Q_clip(r_sky3d->integer, 0, 2);
    return (r_sky3d_mode_t)v;
#else
    return g_sky3d.active ? R_SKY3D_MODE_LIVE : R_SKY3D_MODE_OFF;
#endif
}

bool R_Sky3D_IsActive(void)
{
    return R_Sky3D_GetEffectiveMode() != R_SKY3D_MODE_OFF;
}

bool R_Sky3D_IsLivePortalActive(void)
{
    return R_Sky3D_GetEffectiveMode() == R_SKY3D_MODE_LIVE;
}

bool R_Sky3D_IsBakedCubeActive(void)
{
    return R_Sky3D_GetEffectiveMode() == R_SKY3D_MODE_BAKED_CUBE;
}

float R_Sky3D_GetParallaxMultiplier(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_sky3d_debug && r_sky3d_debug->integer == 2) {
        return 0.0f;
    }
    return r_sky3d_parallax ? Q_clipf(r_sky3d_parallax->value, 0.0f, 2.0f) : 1.0f;
#else
    return 1.0f;
#endif
}

bool R_Sky3D_IsAnimEnabled(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    return !r_sky3d_anim || r_sky3d_anim->integer != 0;
#else
    return true;
#endif
}

int R_Sky3D_GetCloudQuality(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    return r_sky3d_clouds ? Q_clip(r_sky3d_clouds->integer, 0, 2) : 2;
#else
    return 2;
#endif
}

int R_Sky3D_GetDebugMode(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    return r_sky3d_debug ? r_sky3d_debug->integer : 0;
#else
    return 0;
#endif
}

bool R_Sky3D_WantsLiveReflections(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    return r_sky3d_reflections && r_sky3d_reflections->integer != 0;
#else
    return false;
#endif
}

void R_Sky3D_OnMapLoaded(const char *map_name,
                         uint32_t bsp_checksum,
                         const vec3_t world_center,
                         const char *classic_sky_tex)
{
    Q_strlcpy(g_sky3d_map_name, map_name ? map_name : "", sizeof(g_sky3d_map_name));
    g_sky3d_bsp_checksum = bsp_checksum;
    if (world_center) {
        VectorCopy(world_center, g_sky3d_world_center);
    } else {
        VectorClear(g_sky3d_world_center);
    }
    Q_strlcpy(g_sky3d_classic_sky_tex, classic_sky_tex ? classic_sky_tex : "",
              sizeof(g_sky3d_classic_sky_tex));
    g_sky3d_env_sky_name[0] = '\0';
    g_sky3d_world_sky_rotate = 0.0f;
    g_sky3d_world_sky_autorotate = false;
    VectorSet(g_sky3d_world_sky_axis, 0.0f, 0.0f, 1.0f);
#ifndef FNTECH2_JOBS_TEST_ONLY
    g_sky3d_vfs_scanned = false;
    sky3d_resolve_active();
#endif
}

void R_Sky3D_OnSkyChanged(const char *sky_name,
                          float rotate,
                          bool autorotate,
                          const vec3_t axis)
{
    Q_strlcpy(g_sky3d_env_sky_name, sky_name ? sky_name : "", sizeof(g_sky3d_env_sky_name));
    g_sky3d_world_sky_rotate = isfinite(rotate) ? rotate : 0.0f;
    g_sky3d_world_sky_autorotate = autorotate;
    float length = axis ? VectorNormalize2(axis, g_sky3d_world_sky_axis) : 0.0f;
    if (!isfinite(length) || length < 1e-4f) {
        VectorSet(g_sky3d_world_sky_axis, 0.0f, 0.0f, 1.0f);
    }
#ifndef FNTECH2_JOBS_TEST_ONLY
    sky3d_resolve_active();
#endif
}

void R_Sky3D_Reload(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    g_sky3d_vfs_scanned = false;
    sky3d_clear_scene();
    sky3d_resolve_active();
#endif
}

const r_sky3d_scene_t *R_Sky3D_GetScene(void)
{
    return &g_sky3d;
}

uint32_t R_Sky3D_GetGeneration(void)
{
    return g_sky3d.generation;
}

void R_Sky3D_GetWorldSkyRotation(float *out_rotate, bool *out_autorotate, vec3_t out_axis)
{
    if (out_rotate) *out_rotate = g_sky3d_world_sky_rotate;
    if (out_autorotate) *out_autorotate = g_sky3d_world_sky_autorotate;
    if (out_axis) VectorCopy(g_sky3d_world_sky_axis, out_axis);
}

bool R_Sky3D_GetWorldSun(vec3_t out_sun_dir_to_ground,
                         vec3_t out_sun_color,
                         float *out_sun_intensity,
                         vec3_t out_sky_ambient,
                         bool *out_override_map)
{
    if (!R_Sky3D_IsActive() || !g_sky3d.has_effective_sun) {
        return false;
    }
    const r_sky3d_sun_sync_t sync = g_sky3d.desc.lighting.sun_sync;
    if (sync == R_SKY3D_SUN_SYNC_INDEPENDENT || sync == R_SKY3D_SUN_SYNC_MAP_OVERRIDE) {
        return false;
    }
    if (out_sun_dir_to_ground) {
        /* Convert unit vector TOWARD sun -> unit vector FROM sun toward ground (z < 0) */
        VectorNegate(g_sky3d.effective_sun_dir, out_sun_dir_to_ground);
        if (out_sun_dir_to_ground[2] > -0.15f) {
            out_sun_dir_to_ground[2] = -0.15f;
        }
        VectorNormalize(out_sun_dir_to_ground);
    }
    if (out_sun_color) {
        VectorCopy(g_sky3d.effective_sun_color, out_sun_color);
    }
    if (out_sun_intensity) {
        *out_sun_intensity = Q_clipf(g_sky3d.effective_sun_intensity, 0.1f, 8.0f);
    }
    if (out_sky_ambient) {
        VectorCopy(g_sky3d.desc.lighting.ambient_sky, out_sky_ambient);
    }
    if (out_override_map) {
        *out_override_map = (sync == R_SKY3D_SUN_SYNC_SKY_OVERRIDE);
    }
    return true;
}

void R_Sky3D_SetRuntimeStats(const r_sky3d_stats_t *stats)
{
    if (stats) {
        g_sky3d_stats = *stats;
    } else {
        memset(&g_sky3d_stats, 0, sizeof(g_sky3d_stats));
    }
}

void R_Sky3D_GetRuntimeStats(r_sky3d_stats_t *out)
{
    if (out) {
        *out = g_sky3d_stats;
    }
}
