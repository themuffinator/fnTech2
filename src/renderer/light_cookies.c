/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-15: Single-TMU projected light cookie, 360-degree octahedral gobo,
 * IESNA LM-63 photometric profile parser/atlas, and GPU HDR corona collector.
 */

#include "renderer/light_cookies.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "renderer/image_codec.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    char name[MAX_QPATH];
    bool occupied;
} r_cookie_slot_t;

static byte            *r_cookie_atlas;
static int              r_cookie_layers;
static uint32_t         r_cookie_generation;
static r_cookie_slot_t  r_cookie_slots[R_LIGHT_COOKIE_MAX_LAYERS];

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_light_cookies;
static cvar_t *r_light_ies;
static cvar_t *r_coronas;
static cvar_t *r_corona_scale;
static bool    r_cookie_cvars_registered;
#endif

static inline float r_lc_sign_nz(float v)
{
    return (v >= 0.0f) ? 1.0f : -1.0f;
}

void R_LightCookies_DirToOctUV(const vec3_t dir, float *out_u, float *out_v)
{
    if (!out_u || !out_v) {
        return;
    }
    float x = dir[0], y = dir[1], z = dir[2];
    float len = sqrtf(x * x + y * y + z * z);
    if (len < 1e-6f) {
        *out_u = 0.5f;
        *out_v = 0.5f;
        return;
    }
    x /= len;
    y /= len;
    z /= len;
    float l1 = fabsf(x) + fabsf(y) + fabsf(z);
    float px = x / l1;
    float py = y / l1;
    if (z < 0.0f) {
        float ox = (1.0f - fabsf(py)) * r_lc_sign_nz(px);
        float oy = (1.0f - fabsf(px)) * r_lc_sign_nz(py);
        px = ox;
        py = oy;
    }
    *out_u = Q_clipf(px * 0.5f + 0.5f, 0.0f, 1.0f);
    *out_v = Q_clipf(py * 0.5f + 0.5f, 0.0f, 1.0f);
}

void R_LightCookies_OctUVToDir(float u, float v, vec3_t out_dir)
{
    if (!out_dir) {
        return;
    }
    float x = Q_clipf(u, 0.0f, 1.0f) * 2.0f - 1.0f;
    float y = Q_clipf(v, 0.0f, 1.0f) * 2.0f - 1.0f;
    float z = 1.0f - fabsf(x) - fabsf(y);
    if (z < 0.0f) {
        float fx = (1.0f - fabsf(y)) * r_lc_sign_nz(x);
        float fy = (1.0f - fabsf(x)) * r_lc_sign_nz(y);
        x = fx;
        y = fy;
    }
    float len = sqrtf(x * x + y * y + z * z);
    if (len < 1e-6f) {
        VectorSet(out_dir, 0.0f, 0.0f, 1.0f);
        return;
    }
    out_dir[0] = x / len;
    out_dir[1] = y / len;
    out_dir[2] = z / len;
}

static bool r_ies_next_float(const char **pp, float *out_val)
{
    const char *p = *pp;
    while (*p && ((unsigned char)*p <= ' ' || *p == ',')) {
        p++;
    }
    if (!*p) {
        *pp = p;
        return false;
    }
    char *end = NULL;
    float v = strtof(p, &end);
    if (!end || end == p || !isfinite(v)) {
        return false;
    }
    *pp = end;
    *out_val = v;
    return true;
}

bool R_LightCookies_ParseIESBuffer(const char *text, r_ies_profile_t *out)
{
    if (!text || !text[0] || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    /* Locate start-of-line TILT= line per IESNA LM-63 specification */
    const char *tilt = NULL;
    for (const char *scan = text; *scan; ) {
        const char *ls = scan;
        while (*ls == ' ' || *ls == '\t') {
            ls++;
        }
        if (!Q_strncasecmp(ls, "TILT=", 5)) {
            tilt = ls;
            break;
        }
        while (*scan && *scan != '\n') {
            scan++;
        }
        if (*scan == '\n') {
            scan++;
        }
    }
    if (!tilt) {
        return false;
    }
    const char *tilt_val = tilt + 5;
    while (*tilt_val == ' ' || *tilt_val == '\t') {
        tilt_val++;
    }
    const bool tilt_include = !Q_strncasecmp(tilt_val, "INCLUDE", 7);

    const char *p = tilt;
    while (*p && *p != '\n' && *p != '\r') {
        p++;
    }
    while (*p == '\n' || *p == '\r') {
        p++;
    }

    if (tilt_include) {
        /* IESNA LM-63 TILT=INCLUDE: lamp_to_luminaire_geometry, num_tilt_angles,
         * followed by num_tilt_angles angles and num_tilt_angles multiplying factors. */
        float geom_f = 0.0f, num_tilt_f = 0.0f;
        if (!r_ies_next_float(&p, &geom_f) || !r_ies_next_float(&p, &num_tilt_f) ||
            num_tilt_f < 0.0f || num_tilt_f > 1024.0f) {
            return false;
        }
        int num_tilt = (int)lroundf(num_tilt_f);
        for (int i = 0; i < num_tilt * 2; ++i) {
            float dummy = 0.0f;
            if (!r_ies_next_float(&p, &dummy)) {
                return false;
            }
        }
    }

    /* Header numbers:
     * num_lamps, lumens_per_lamp, multiplier, num_vert, num_horiz,
     * photometric_type, units_type, width, length, height,
     * ballast_factor, future_use, input_watts */
    float hdr[13];
    for (int i = 0; i < 13; ++i) {
        if (!r_ies_next_float(&p, &hdr[i])) {
            return false;
        }
    }

    const float mult = hdr[2];
    if (hdr[3] < 2.0f || hdr[3] > 181.0f || hdr[4] < 1.0f || hdr[4] > 361.0f ||
        !isfinite(mult) || mult < 0.0f) {
        return false;
    }
    const int n_vert = (int)lroundf(hdr[3]);
    const int n_horiz = (int)lroundf(hdr[4]);
    if (n_vert < 2 || n_vert > 181 || n_horiz < 1 || n_horiz > 361) {
        return false;
    }

    for (int v = 0; v < n_vert; ++v) {
        float ang = 0.0f;
        if (!r_ies_next_float(&p, &ang) || ang < -1.0f || ang > 181.0f) {
            return false;
        }
        float clamped = Q_clipf(ang, 0.0f, 180.0f);
        if (v > 0 && clamped < out->vertical_angles[v - 1]) {
            return false;
        }
        out->vertical_angles[v] = clamped;
    }
    for (int h = 0; h < n_horiz; ++h) {
        float ang = 0.0f;
        if (!r_ies_next_float(&p, &ang) || ang < -1.0f || ang > 361.0f) {
            return false;
        }
        out->horizontal_angles[h] = Q_clipf(ang, 0.0f, 360.0f);
    }

    float accum[181];
    memset(accum, 0, sizeof(accum));
    float max_cd = 0.0f;
    for (int h = 0; h < n_horiz; ++h) {
        for (int v = 0; v < n_vert; ++v) {
            float cd = 0.0f;
            if (!r_ies_next_float(&p, &cd)) {
                return false;
            }
            if (cd < 0.0f) {
                cd = 0.0f;
            }
            cd *= mult;
            if (!isfinite(cd) || !isfinite(accum[v] + cd)) {
                return false;
            }
            accum[v] += cd;
        }
    }

    const float inv_h = 1.0f / (float)n_horiz;
    for (int v = 0; v < n_vert; ++v) {
        accum[v] *= inv_h;
        if (!isfinite(accum[v])) {
            return false;
        }
        if (accum[v] > max_cd) {
            max_cd = accum[v];
        }
    }
    if (!isfinite(max_cd) || max_cd <= 1e-6f) {
        return false;
    }

    const float inv_max = 1.0f / max_cd;
    for (int v = 0; v < n_vert; ++v) {
        out->normalized_profile[v] = Q_clipf(accum[v] * inv_max, 0.0f, 1.0f);
    }
    out->num_vertical_angles = n_vert;
    out->num_horizontal_angles = n_horiz;
    out->max_candela = max_cd;
    out->valid = true;
    return true;
}

float R_LightCookies_EvalIESAngle(const r_ies_profile_t *ies, float vertical_deg)
{
    if (!ies || !ies->valid || ies->num_vertical_angles < 2) {
        return 1.0f;
    }
    const float deg = Q_clipf(vertical_deg, 0.0f, 180.0f);
    const int n = ies->num_vertical_angles;
    if (deg <= ies->vertical_angles[0]) {
        return ies->normalized_profile[0];
    }
    if (deg >= ies->vertical_angles[n - 1]) {
        return ies->normalized_profile[n - 1];
    }
    for (int i = 0; i < n - 1; ++i) {
        float a0 = ies->vertical_angles[i];
        float a1 = ies->vertical_angles[i + 1];
        if (deg >= a0 && deg <= a1) {
            float span = max(a1 - a0, 1e-4f);
            float t = (deg - a0) / span;
            return ies->normalized_profile[i] * (1.0f - t) +
                   ies->normalized_profile[i + 1] * t;
        }
    }
    return ies->normalized_profile[n - 1];
}

void R_LightCookies_BakeIESToSliceRgba(const r_ies_profile_t *ies,
                                       int dim, bool octahedral,
                                       byte *out_rgba)
{
    if (!ies || !out_rgba || dim <= 0) {
        return;
    }
    const float inv = 1.0f / (float)dim;
    for (int y = 0; y < dim; ++y) {
        const float v = ((float)y + 0.5f) * inv;
        for (int x = 0; x < dim; ++x) {
            const float u = ((float)x + 0.5f) * inv;
            float deg = 0.0f;
            if (octahedral) {
                vec3_t dir;
                R_LightCookies_OctUVToDir(u, v, dir);
                /* Vertical angle from downward nadir (-Z = 0 deg, +Z = 180 deg) */
                deg = acosf(Q_clipf(-dir[2], -1.0f, 1.0f)) * (180.0f / (float)M_PI);
            } else {
                float dx = (u - 0.5f) * 2.0f;
                float dy = (v - 0.5f) * 2.0f;
                float r = Q_clipf(sqrtf(dx * dx + dy * dy), 0.0f, 1.0f);
                deg = r * 90.0f;
            }
            float val = R_LightCookies_EvalIESAngle(ies, deg);
            byte c = (byte)Q_clip((int)lroundf(val * 255.0f), 0, 255);
            byte *px = out_rgba + ((size_t)y * (size_t)dim + (size_t)x) * 4u;
            px[0] = c;
            px[1] = c;
            px[2] = c;
            px[3] = 255;
        }
    }
}

static void r_lc_generate_builtin_slice(int idx, int dim, byte *dst)
{
    const float inv = 1.0f / (float)dim;
    if (idx == R_COOKIE_IES_SCONCE) {
        /* Built-in clean-room architectural sconce IESNA LM-63 profile */
        static const char builtin_ies[] =
            "IESNA:LM-63-2002\n"
            "TILT=NONE\n"
            "1 1000 1.0 13 1 1 2 0 0 0\n"
            "1.0 1.0 18.0\n"
            "0 15 30 45 60 75 90 105 120 135 150 165 180\n"
            "0\n"
            "950 880 720 480 260 110 35 60 180 420 680 810 860\n";
        r_ies_profile_t ies;
        if (R_LightCookies_ParseIESBuffer(builtin_ies, &ies)) {
            R_LightCookies_BakeIESToSliceRgba(&ies, dim, true, dst);
            return;
        }
    }

    for (int y = 0; y < dim; ++y) {
        const float v = ((float)y + 0.5f) * inv;
        for (int x = 0; x < dim; ++x) {
            const float u = ((float)x + 0.5f) * inv;
            float r_c = 1.0f, g_c = 1.0f, b_c = 1.0f;

            if (idx == R_COOKIE_FLASHLIGHT_OPTIC) {
                /* Realistic Fresnel flashlight beam: bright hotspot + subtle concentric rings + soft edge */
                float dx = (u - 0.5f) * 2.0f;
                float dy = (v - 0.5f) * 2.0f;
                float rad = sqrtf(dx * dx + dy * dy);
                float edge = 1.0f - Q_clipf((rad - 0.72f) / 0.28f, 0.0f, 1.0f);
                edge = edge * edge * (3.0f - 2.0f * edge);
                float hotspot = 0.55f + 0.45f * expf(-rad * rad * 4.5f);
                float ring = 1.0f + 0.09f * cosf(rad * 18.0f) * expf(-rad * 1.6f);
                float v_val = Q_clipf(hotspot * ring * edge, 0.0f, 1.0f);
                r_c = v_val;
                g_c = v_val * 0.99f;
                b_c = v_val * 0.96f;
            } else if (idx == R_COOKIE_GRATE_SPOT) {
                /* Industrial steel grate shadow projection */
                float dx = (u - 0.5f) * 2.0f;
                float dy = (v - 0.5f) * 2.0f;
                float rad = sqrtf(dx * dx + dy * dy);
                float circle = 1.0f - Q_clipf((rad - 0.80f) / 0.20f, 0.0f, 1.0f);
                float gx = fabsf(fmodf(u * 6.0f, 1.0f) - 0.5f);
                float gy = fabsf(fmodf(v * 6.0f, 1.0f) - 0.5f);
                float bar = (gx < 0.09f || gy < 0.09f) ? 0.14f : 1.0f;
                r_c = g_c = b_c = circle * bar;
            } else if (idx == R_COOKIE_CAGE_OCTA) {
                /* 360-degree octahedral industrial lamp cage */
                vec3_t d;
                R_LightCookies_OctUVToDir(u, v, d);
                float az = atan2f(d[1], d[0]);
                float rib = fabsf(sinf(az * 4.0f));
                float band = fabsf(d[2]);
                float cage = (rib < 0.12f || fabsf(band - 0.42f) < 0.06f) ? 0.20f : 1.0f;
                r_c = g_c = b_c = cage;
            } else if (idx == R_COOKIE_HAZARD_BEACON) {
                /* Dual opposing searchlight lobes for rotating hazard beacons */
                vec3_t d;
                R_LightCookies_OctUVToDir(u, v, d);
                float horiz = sqrtf(d[0] * d[0] + d[1] * d[1]);
                float beam = powf(Q_clipf(fabsf(d[0]) / max(horiz, 1e-4f), 0.0f, 1.0f), 6.0f);
                float elev = expf(-d[2] * d[2] * 7.0f);
                float v_val = Q_clipf(0.08f + 0.92f * beam * elev, 0.0f, 1.0f);
                r_c = v_val;
                g_c = v_val * 0.45f;
                b_c = v_val * 0.12f;
            } else if (idx == R_COOKIE_STAINED_GLASS) {
                /* Gothic stained-glass colored light filter */
                float lead = (fabsf(u - 0.5f) < 0.03f || fabsf(v - 0.5f) < 0.03f) ? 0.12f : 1.0f;
                float q = ((u < 0.5f) ^ (v < 0.5f)) ? 1.0f : 0.0f;
                r_c = (0.35f + 0.65f * q) * lead;
                g_c = (0.45f + 0.35f * (1.0f - q)) * lead;
                b_c = (0.95f - 0.55f * q) * lead;
            } else if (idx == R_COOKIE_WATER_CAUSTIC) {
                /* Procedural caustic ceiling gobo */
                float a = sinf(u * 25.1327f + sinf(v * 18.8495f)) *
                          cosf(v * 25.1327f - cosf(u * 18.8495f));
                float c = powf(Q_clipf(0.5f + 0.5f * a, 0.0f, 1.0f), 2.5f);
                float v_val = 0.35f + 0.65f * c;
                r_c = v_val * 0.78f;
                g_c = v_val * 0.95f;
                b_c = v_val;
            }

            byte *px = dst + ((size_t)y * (size_t)dim + (size_t)x) * 4u;
            px[0] = (byte)Q_clip((int)lroundf(r_c * 255.0f), 0, 255);
            px[1] = (byte)Q_clip((int)lroundf(g_c * 255.0f), 0, 255);
            px[2] = (byte)Q_clip((int)lroundf(b_c * 255.0f), 0, 255);
            px[3] = 255;
        }
    }
}

static bool r_lc_ensure_atlas_allocated(void)
{
    if (r_cookie_atlas) {
        return true;
    }
    const size_t slice_bytes = (size_t)R_LIGHT_COOKIE_DIM * (size_t)R_LIGHT_COOKIE_DIM * 4u;
    r_cookie_atlas = (byte *)calloc(R_LIGHT_COOKIE_MAX_LAYERS, slice_bytes);
    if (!r_cookie_atlas) {
        return false;
    }
    memset(r_cookie_slots, 0, sizeof(r_cookie_slots));
    for (int i = 0; i < R_COOKIE_BUILTIN_COUNT; ++i) {
        r_lc_generate_builtin_slice(i, R_LIGHT_COOKIE_DIM, r_cookie_atlas + slice_bytes * (size_t)i);
        r_cookie_slots[i].occupied = true;
        Q_snprintf(r_cookie_slots[i].name, sizeof(r_cookie_slots[i].name), "builtin_%d", i);
    }
    r_cookie_layers = R_COOKIE_BUILTIN_COUNT;
    r_cookie_generation++;
    return true;
}

void R_LightCookies_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_cookie_cvars_registered) {
        return;
    }
    r_light_cookies = Cvar_Get("r_light_cookies", "0", CVAR_ARCHIVE);
    r_light_ies     = Cvar_Get("r_light_ies", "0", CVAR_ARCHIVE);
    r_coronas       = Cvar_Get("r_coronas", "0", CVAR_ARCHIVE);
    r_corona_scale  = Cvar_Get("r_corona_scale", "1.0", CVAR_ARCHIVE);
    r_cookie_cvars_registered = true;
#endif
}

void R_LightCookies_Init(void)
{
    R_LightCookies_RegisterCvars();
}

#define R_COOKIE_NEG_CACHE_MAX 64

static char r_cookie_neg_cache[R_COOKIE_NEG_CACHE_MAX][MAX_QPATH];
static int  r_cookie_neg_count;

static bool r_lc_neg_cache_contains(const char *path)
{
    for (int i = 0; i < r_cookie_neg_count; ++i) {
        if (!Q_stricmp(r_cookie_neg_cache[i], path)) {
            return true;
        }
    }
    return false;
}

static void r_lc_neg_cache_add(const char *path)
{
    if (!path || !path[0] || r_lc_neg_cache_contains(path)) {
        return;
    }
    if (r_cookie_neg_count < R_COOKIE_NEG_CACHE_MAX) {
        Q_strlcpy(r_cookie_neg_cache[r_cookie_neg_count++], path, sizeof(r_cookie_neg_cache[0]));
    }
}

void R_LightCookies_Shutdown(void)
{
    free(r_cookie_atlas);
    r_cookie_atlas = NULL;
    r_cookie_layers = 0;
    memset(r_cookie_slots, 0, sizeof(r_cookie_slots));
    r_cookie_neg_count = 0;
    r_cookie_generation++;
}

void R_LightCookies_ResetForMap(void)
{
    r_cookie_neg_count = 0;
    if (r_cookie_atlas) {
        for (int i = R_COOKIE_BUILTIN_COUNT; i < R_LIGHT_COOKIE_MAX_LAYERS; ++i) {
            r_cookie_slots[i].occupied = false;
            r_cookie_slots[i].name[0] = '\0';
        }
        r_cookie_layers = R_COOKIE_BUILTIN_COUNT;
        r_cookie_generation++;
    }
}

bool R_LightCookies_IsAtlasActive(void)
{
    r_light_cookies_params_t p;
    R_LightCookies_GetParams(&p);
    return p.cookies_enabled || p.ies_enabled;
}

void R_LightCookies_GetParams(r_light_cookies_params_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->corona_scale = 1.0f;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_cookie_cvars_registered) {
        R_LightCookies_RegisterCvars();
    }
    out->cookies_enabled = r_light_cookies && (r_light_cookies->integer != 0);
    out->ies_enabled     = r_light_ies && (r_light_ies->integer != 0);
    out->coronas_enabled = r_coronas && (r_coronas->integer != 0);
    out->corona_scale    = r_corona_scale ? Q_clipf(r_corona_scale->value, 0.25f, 4.0f) : 1.0f;
#else
    out->cookies_enabled = (r_cookie_atlas != NULL);
    out->ies_enabled     = (r_cookie_atlas != NULL);
    out->coronas_enabled = true;
    out->corona_scale    = 1.0f;
#endif
    if (!out->cookies_enabled && !out->ies_enabled) {
        /* Strictly 0 B CPU/GPU footprint when disabled */
        if (r_cookie_atlas) {
            R_LightCookies_Shutdown();
        }
        return;
    }
    out->layer_count = r_cookie_layers;
    out->atlas_generation = r_cookie_generation;
    out->atlas_vram_bytes = r_cookie_atlas
                                ? (uint64_t)R_LIGHT_COOKIE_DIM * (uint64_t)R_LIGHT_COOKIE_DIM *
                                      4ULL * (uint64_t)max(r_cookie_layers, 1)
                                : 0ULL;
}

int R_LightCookies_RegisterCustom(const char *path, bool is_ies)
{
    if (!path || !path[0]) {
        return R_COOKIE_NONE;
    }
    if (!Q_stricmp(path, "flashlight"))    return R_COOKIE_FLASHLIGHT_OPTIC;
    if (!Q_stricmp(path, "grate"))         return R_COOKIE_GRATE_SPOT;
    if (!Q_stricmp(path, "cage"))          return R_COOKIE_CAGE_OCTA;
    if (!Q_stricmp(path, "beacon"))        return R_COOKIE_HAZARD_BEACON;
    if (!Q_stricmp(path, "stained_glass")) return R_COOKIE_STAINED_GLASS;
    if (!Q_stricmp(path, "caustic"))       return R_COOKIE_WATER_CAUSTIC;
    if (!Q_stricmp(path, "ies_sconce"))    return R_COOKIE_IES_SCONCE;

#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_cookie_cvars_registered) {
        R_LightCookies_RegisterCvars();
    }
    if (!(r_light_cookies && r_light_cookies->integer != 0) &&
        !(r_light_ies && r_light_ies->integer != 0)) {
        return R_COOKIE_NONE;
    }
#endif
    if (!r_lc_ensure_atlas_allocated()) {
        return R_COOKIE_NONE;
    }
    for (int i = R_COOKIE_BUILTIN_COUNT; i < r_cookie_layers; ++i) {
        if (r_cookie_slots[i].occupied && !Q_stricmp(r_cookie_slots[i].name, path)) {
            return i;
        }
    }
    if (r_lc_neg_cache_contains(path)) {
        return R_COOKIE_NONE;
    }
    if (r_cookie_layers >= R_LIGHT_COOKIE_MAX_LAYERS) {
        return R_COOKIE_NONE;
    }

#ifndef FNTECH2_JOBS_TEST_ONLY
    byte *raw = NULL;
    int len = FS_LoadFile(path, (void **)&raw);
    if (len <= 0 || !raw) {
        r_lc_neg_cache_add(path);
        return R_COOKIE_NONE;
    }
    const size_t slice_bytes = (size_t)R_LIGHT_COOKIE_DIM * (size_t)R_LIGHT_COOKIE_DIM * 4u;
    int slot = r_cookie_layers;
    byte *dst = r_cookie_atlas + slice_bytes * (size_t)slot;

    bool ok = false;
    const char *fext = COM_FileExtension(path);
    if (fext && *fext == '.') {
        fext++;
    }
    if (is_ies || (fext && !Q_stricmp(fext, "ies"))) {
        char *txt = (char *)malloc((size_t)len + 1u);
        if (txt) {
            memcpy(txt, raw, (size_t)len);
            txt[len] = '\0';
            r_ies_profile_t ies;
            if (R_LightCookies_ParseIESBuffer(txt, &ies)) {
                R_LightCookies_BakeIESToSliceRgba(&ies, R_LIGHT_COOKIE_DIM, true, dst);
                ok = true;
            }
            free(txt);
        }
    } else {
        int sw = 0, sh = 0;
        byte *rgba = NULL;
        if (R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, COM_FileExtension(path),
                                            &sw, &sh, &rgba, NULL) &&
            rgba && sw > 0 && sh > 0) {
            for (int y = 0; y < R_LIGHT_COOKIE_DIM; ++y) {
                int sy = Q_clip((y * sh) / R_LIGHT_COOKIE_DIM, 0, sh - 1);
                for (int x = 0; x < R_LIGHT_COOKIE_DIM; ++x) {
                    int sx = Q_clip((x * sw) / R_LIGHT_COOKIE_DIM, 0, sw - 1);
                    const byte *sp = rgba + ((size_t)sy * (size_t)sw + (size_t)sx) * 4u;
                    byte *dp = dst + ((size_t)y * (size_t)R_LIGHT_COOKIE_DIM + (size_t)x) * 4u;
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = 255;
                }
            }
            free(rgba);
            ok = true;
        }
    }
    FS_FreeFile(raw);
    if (!ok) {
        r_lc_neg_cache_add(path);
        return R_COOKIE_NONE;
    }
    r_cookie_slots[slot].occupied = true;
    Q_strlcpy(r_cookie_slots[slot].name, path, sizeof(r_cookie_slots[slot].name));
    r_cookie_layers++;
    r_cookie_generation++;
    return slot;
#else
    (void)is_ies;
    return R_COOKIE_NONE;
#endif
}

const byte *R_LightCookies_GetAtlasRgba(int *out_dim, int *out_layers,
                                        uint32_t *out_generation)
{
    if (!r_lc_ensure_atlas_allocated()) {
        return NULL;
    }
    if (out_dim)        *out_dim        = R_LIGHT_COOKIE_DIM;
    if (out_layers)     *out_layers     = r_cookie_layers;
    if (out_generation) *out_generation = r_cookie_generation;
    return r_cookie_atlas;
}

int R_LightCookies_AssignDefaultCookie(const dlight_t *dl, bool cookies_on,
                                       bool ies_on)
{
    if (!dl || (!cookies_on && !ies_on)) {
        return R_COOKIE_NONE;
    }
    if (dl->cookie_index > 0 && dl->cookie_index < R_LIGHT_COOKIE_MAX_LAYERS &&
        (dl->cookie_index < R_COOKIE_BUILTIN_COUNT || dl->cookie_index < r_cookie_layers)) {
        return (int)dl->cookie_index;
    }
    if (cookies_on && ((dl->cone[3] > 0.0f && dl->cone[3] < 85.0f) || dl->conecos > 0.087f)) {
        return R_COOKIE_FLASHLIGHT_OPTIC;
    }
    if (ies_on && dl->radius >= 180.0f) {
        return R_COOKIE_IES_SCONCE;
    }
    return R_COOKIE_NONE;
}

uint32_t R_Coronas_Collect(const refdef_t *fd,
                           const r_map_light_t *map_lights,
                           uint32_t map_light_count,
                           r_corona_draw_t *out_coronas,
                           uint32_t max_coronas)
{
    if (!fd || !out_coronas || !max_coronas) {
        return 0;
    }
    r_light_cookies_params_t p;
    R_LightCookies_GetParams(&p);
    if (!p.coronas_enabled) {
        return 0;
    }

    vec3_t fwd;
    AngleVectors(fd->viewangles, fwd, NULL, NULL);

    uint32_t count = 0;
    const uint32_t cap = min(max_coronas, (uint32_t)R_CORONA_MAX_DRAW);

    /* 1. Bright dynamic lights */
    for (int i = 0; i < fd->num_dlights && count < cap; ++i) {
        const dlight_t *dl = &fd->dlights[i];
        if (dl->radius < 72.0f || dl->intensity <= 0.15f) {
            continue;
        }
        vec3_t delta;
        VectorSubtract(dl->origin, fd->vieworg, delta);
        if (DotProduct(delta, fwd) <= 16.0f) {
            continue;
        }
        float dist2 = VectorLengthSquared(delta);
        if (dist2 < (28.0f * 28.0f) || dist2 > (2048.0f * 2048.0f)) {
            continue;
        }
        float dist = sqrtf(dist2);
        /* Near-camera fade (28..84u) and distance falloff */
        float near_f = Q_clipf((dist - 28.0f) / 56.0f, 0.0f, 1.0f);
        float far_f  = 1.0f - Q_clipf((dist - 1200.0f) / 848.0f, 0.0f, 1.0f);
        r_corona_draw_t *c = &out_coronas[count++];
        VectorCopy(dl->origin, c->origin);
        VectorCopy(dl->color, c->color);
        c->radius = Q_clipf(dl->radius * 0.14f, 10.0f, 44.0f) * p.corona_scale;
        c->intensity = Q_clipf(dl->intensity * 0.35f, 0.08f, 0.95f) * near_f * far_f;
    }

    /* 2. Hero map lights (fixtures / emissive proxies) */
    for (uint32_t i = 0; i < map_light_count && count < cap; ++i) {
        const r_map_light_t *ml = &map_lights[i];
        if (ml->start_off || ml->radius < 140.0f || ml->intensity < 0.35f) {
            continue;
        }
        vec3_t delta;
        VectorSubtract(ml->origin, fd->vieworg, delta);
        if (DotProduct(delta, fwd) <= 16.0f) {
            continue;
        }
        float dist2 = VectorLengthSquared(delta);
        if (dist2 < (40.0f * 40.0f) || dist2 > (1800.0f * 1800.0f)) {
            continue;
        }
        float dist = sqrtf(dist2);
        /* Deduplicate against already collected nearby dlights */
        bool dup = false;
        for (uint32_t j = 0; j < count; ++j) {
            vec3_t d;
            VectorSubtract(ml->origin, out_coronas[j].origin, d);
            if (VectorLengthSquared(d) < 36.0f * 36.0f) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        float near_f = Q_clipf((dist - 40.0f) / 64.0f, 0.0f, 1.0f);
        float far_f  = 1.0f - Q_clipf((dist - 1024.0f) / 776.0f, 0.0f, 1.0f);
        r_corona_draw_t *c = &out_coronas[count++];
        VectorCopy(ml->origin, c->origin);
        VectorCopy(ml->color, c->color);
        c->radius = Q_clipf(ml->radius * 0.11f, 8.0f, 36.0f) * p.corona_scale;
        c->intensity = Q_clipf(ml->intensity * 0.24f, 0.05f, 0.65f) * near_f * far_f;
    }

    return count;
}
