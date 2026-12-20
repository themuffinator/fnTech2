/*
Copyright (C) 1997-2001 Id Software, Inc.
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

#include "renderer/md5_loader.h"

#define JSMN_STATIC
#include "common/jsmn.h"
#include "format/md2.h"
#ifndef FNTECH2_JOBS_TEST_ONLY
#include "renderer/model_subdiv.h"
#endif

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define R_MD5_NUM_ANIM_BITS 6u

typedef struct {
    vec3_t pos;
    quat_t orient;
} r_md5_base_joint_t;

typedef struct {
    char     name[R_MD5_MAX_JOINTNAME];
    int32_t  parent;
    uint32_t flags;
    uint32_t start_index;
    bool     scale_pos;
} r_md5_joint_info_t;

typedef struct {
    const char *p;
    uint32_t    line;
    char       *err_buf;
    size_t      err_cap;
} r_md5_lex_t;

static void md5_set_err(r_md5_lex_t *lex, const char *msg)
{
    if (lex && lex->err_buf && lex->err_cap > 0) {
        Q_snprintf(lex->err_buf, lex->err_cap, "Line %u: %s", lex->line, msg ? msg : "parse error");
    }
}

static inline const char *md5_skip_ws(const char *p, uint32_t *line_p)
{
    for (;;) {
        unsigned char c = (unsigned char)*p;
        if (c == 0) {
            return p;
        }
        if (c <= ' ') {
            if (c == '\n' && line_p) {
                (*line_p)++;
            }
            p++;
            continue;
        }
        if (c == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n') {
                p++;
            }
            continue;
        }
        if (c == '/' && p[1] == '*') {
            p += 2;
            while (*p) {
                if (p[0] == '*' && p[1] == '/') {
                    p += 2;
                    break;
                }
                if (*p == '\n' && line_p) {
                    (*line_p)++;
                }
                p++;
            }
            continue;
        }
        return p;
    }
}

static bool md5_expect(r_md5_lex_t *lex, const char *expect)
{
    const char *p = md5_skip_ws(lex->p, &lex->line);
    size_t elen = strlen(expect);
    if (strncmp(p, expect, elen) != 0) {
        md5_set_err(lex, "unexpected token");
        return false;
    }
    unsigned char next = (unsigned char)p[elen];
    if (next > ' ' && next != '/' && expect[0] != '{' && expect[0] != '}' &&
        expect[0] != '(' && expect[0] != ')') {
        md5_set_err(lex, "unexpected token");
        return false;
    }
    lex->p = p + elen;
    return true;
}

static bool md5_skip_token(r_md5_lex_t *lex)
{
    const char *p = md5_skip_ws(lex->p, &lex->line);
    if (!*p) {
        return false;
    }
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (*p == '\n') {
                lex->line++;
            }
            p++;
        }
        if (*p == '"') {
            p++;
        }
        lex->p = p;
        return true;
    }
    while ((unsigned char)*p > ' ') {
        if (p[0] == '/' && (p[1] == '/' || p[1] == '*')) {
            break;
        }
        p++;
    }
    lex->p = p;
    return true;
}

static bool md5_read_token(r_md5_lex_t *lex, char *out, size_t out_cap)
{
    const char *p = md5_skip_ws(lex->p, &lex->line);
    if (!*p) {
        if (out && out_cap) {
            out[0] = '\0';
        }
        return false;
    }
    size_t n = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (*p == '\n') {
                lex->line++;
            }
            if (out && n + 1 < out_cap) {
                out[n++] = *p;
            }
            p++;
        }
        if (*p == '"') {
            p++;
        }
    } else {
        while ((unsigned char)*p > ' ') {
            if (p[0] == '/' && (p[1] == '/' || p[1] == '*')) {
                break;
            }
            if (out && n + 1 < out_cap) {
                out[n++] = *p;
            }
            p++;
        }
    }
    if (out && out_cap) {
        out[n] = '\0';
    }
    lex->p = p;
    return true;
}

static const double md5_pow10_pos[23] = {
    1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
    1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
    1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
};

bool R_MD5_ParseFloatFast(const char **cursor, float *out_val)
{
    if (!cursor || !*cursor || !out_val) {
        return false;
    }
    const char *p = md5_skip_ws(*cursor, NULL);
    const char *start = p;
    if (!*p) {
        return false;
    }

    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    } else if (*p == '+') {
        p++;
    }

    uint64_t mant = 0;
    int digits = 0;
    int frac_digits = 0;
    bool overflow = false;

    while ((unsigned char)(*p - '0') <= 9u) {
        if (digits < 18) {
            mant = mant * 10ULL + (uint64_t)(*p - '0');
            if (mant != 0) {
                digits++;
            }
        } else {
            overflow = true;
        }
        p++;
    }
    bool has_int = (p > start + (neg || *start == '+' ? 1 : 0));

    if (*p == '.') {
        p++;
        while ((unsigned char)(*p - '0') <= 9u) {
            if (digits < 18) {
                mant = mant * 10ULL + (uint64_t)(*p - '0');
                if (mant != 0) {
                    digits++;
                }
                frac_digits++;
            } else {
                overflow = true;
            }
            p++;
        }
    }

    if (!has_int && frac_digits == 0) {
        /* Fallback for NaN/Inf/hex floats if any */
        char *endp = NULL;
        float v = strtof(start, &endp);
        if (endp == start || ((unsigned char)*endp > ' ' && *endp != ')' && *endp != '}')) {
            return false;
        }
        *out_val = v;
        *cursor = endp;
        return true;
    }

    int exp10 = -frac_digits;
    if (*p == 'e' || *p == 'E') {
        const char *ep = p + 1;
        bool eneg = false;
        if (*ep == '-') {
            eneg = true;
            ep++;
        } else if (*ep == '+') {
            ep++;
        }
        if ((unsigned char)(*ep - '0') > 9u) {
            return false;
        }
        int ev = 0;
        while ((unsigned char)(*ep - '0') <= 9u) {
            if (ev < 1000) {
                ev = ev * 10 + (*ep - '0');
            }
            ep++;
        }
        exp10 += eneg ? -ev : ev;
        p = ep;
    }

    /* Check valid delimiter */
    if ((unsigned char)*p > ' ' && *p != ')' && *p != '}' &&
        !(p[0] == '/' && (p[1] == '/' || p[1] == '*'))) {
        return false;
    }

    if (overflow || exp10 > 22 || exp10 < -22) {
        /* Exact fallback for extreme exponents or >18 significant digits */
        char tmp[128];
        size_t tlen = (size_t)(p - start);
        if (tlen >= sizeof(tmp)) {
            return false;
        }
        memcpy(tmp, start, tlen);
        tmp[tlen] = '\0';
        char *endp = NULL;
        float v = strtof(tmp, &endp);
        if (endp != tmp + tlen) {
            return false;
        }
        *out_val = v;
        *cursor = p;
        return true;
    }

    double d = (double)mant;
    if (exp10 > 0) {
        d *= md5_pow10_pos[exp10];
    } else if (exp10 < 0) {
        d /= md5_pow10_pos[-exp10];
    }
    if (neg) {
        d = -d;
    }
    *out_val = (float)d;
    *cursor = p;
    return true;
}

bool R_MD5_ParseUintFast(const char **cursor, uint32_t min_v, uint32_t max_v, uint32_t *out_val)
{
    if (!cursor || !*cursor || !out_val) {
        return false;
    }
    const char *p = md5_skip_ws(*cursor, NULL);
    if ((unsigned char)(*p - '0') > 9u) {
        return false;
    }
    uint64_t v = 0;
    while ((unsigned char)(*p - '0') <= 9u) {
        v = v * 10ULL + (uint64_t)(*p - '0');
        if (v > (uint64_t)max_v) {
            return false;
        }
        p++;
    }
    if ((unsigned char)*p > ' ' && *p != ')' && *p != '}' &&
        !(p[0] == '/' && (p[1] == '/' || p[1] == '*'))) {
        return false;
    }
    if (v < (uint64_t)min_v || v > (uint64_t)max_v) {
        return false;
    }
    *out_val = (uint32_t)v;
    *cursor = p;
    return true;
}

bool R_MD5_ParseIntFast(const char **cursor, int32_t min_v, int32_t max_v, int32_t *out_val)
{
    if (!cursor || !*cursor || !out_val) {
        return false;
    }
    const char *p = md5_skip_ws(*cursor, NULL);
    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    } else if (*p == '+') {
        p++;
    }
    if ((unsigned char)(*p - '0') > 9u) {
        return false;
    }
    int64_t v = 0;
    while ((unsigned char)(*p - '0') <= 9u) {
        v = v * 10LL + (int64_t)(*p - '0');
        if (v > 2147483648LL) {
            return false;
        }
        p++;
    }
    if ((unsigned char)*p > ' ' && *p != ')' && *p != '}' &&
        !(p[0] == '/' && (p[1] == '/' || p[1] == '*'))) {
        return false;
    }
    if (neg) {
        v = -v;
    }
    if (v < (int64_t)min_v || v > (int64_t)max_v) {
        return false;
    }
    *out_val = (int32_t)v;
    *cursor = p;
    return true;
}

static inline bool md5_lex_float(r_md5_lex_t *lex, float *out_v)
{
    lex->p = md5_skip_ws(lex->p, &lex->line);
    if (!R_MD5_ParseFloatFast(&lex->p, out_v)) {
        md5_set_err(lex, "expected float");
        return false;
    }
    return true;
}

static inline bool md5_lex_uint(r_md5_lex_t *lex, uint32_t min_v, uint32_t max_v, uint32_t *out_v)
{
    lex->p = md5_skip_ws(lex->p, &lex->line);
    if (!R_MD5_ParseUintFast(&lex->p, min_v, max_v, out_v)) {
        md5_set_err(lex, "expected uint in range");
        return false;
    }
    return true;
}

static inline bool md5_lex_int(r_md5_lex_t *lex, int32_t min_v, int32_t max_v, int32_t *out_v)
{
    lex->p = md5_skip_ws(lex->p, &lex->line);
    if (!R_MD5_ParseIntFast(&lex->p, min_v, max_v, out_v)) {
        md5_set_err(lex, "expected int in range");
        return false;
    }
    return true;
}

static bool md5_lex_vec3(r_md5_lex_t *lex, vec3_t out)
{
    return md5_expect(lex, "(") &&
           md5_lex_float(lex, &out[0]) &&
           md5_lex_float(lex, &out[1]) &&
           md5_lex_float(lex, &out[2]) &&
           md5_expect(lex, ")");
}

static inline uint32_t md5_hash_vec3_key(const float v[3])
{
    uint32_t u[3];
    memcpy(u, v, sizeof(u));
    uint32_t h = 2166136261u;
    h = (h ^ u[0]) * 16777619u;
    h = (h ^ u[1]) * 16777619u;
    h = (h ^ u[2]) * 16777619u;
    return h ? h : 1u;
}

/* Fast O(V + T) normal computation:
 * - Maps unique bind-pose positions to compact pos_id[] ONCE in the vertex loop.
 * - Accumulates angle-weighted face normals directly by pos_id[] with ZERO hash lookups.
 * - Precomputes conjugate joint orientations ONCE outside the vertex loop. */
static bool md5_compute_normals_fast(r_md5_mesh_t *mesh,
                                     const r_md5_base_joint_t *base_joints,
                                     uint32_t num_joints)
{
    if (!mesh || !mesh->num_verts) {
        return true;
    }

    const uint32_t nv = mesh->num_verts;
    uint32_t ht_cap = 16u;
    while (ht_cap < nv * 2u && ht_cap < (1u << 20)) {
        ht_cap <<= 1;
    }
    const uint32_t ht_mask = ht_cap - 1u;

    vec3_t   *final_verts = (vec3_t *)malloc((size_t)nv * sizeof(*final_verts));
    uint32_t *pos_id      = (uint32_t *)malloc((size_t)nv * sizeof(*pos_id));
    vec3_t   *unique_pos  = (vec3_t *)malloc((size_t)nv * sizeof(*unique_pos));
    vec3_t   *unique_nrm  = (vec3_t *)calloc((size_t)nv, sizeof(*unique_nrm));
    uint32_t *ht_slots    = (uint32_t *)malloc((size_t)ht_cap * sizeof(*ht_slots));
    quat_t   *inv_orient  = (quat_t *)malloc((size_t)num_joints * sizeof(*inv_orient));

    if (!final_verts || !pos_id || !unique_pos || !unique_nrm || !ht_slots || !inv_orient) {
        free(final_verts);
        free(pos_id);
        free(unique_pos);
        free(unique_nrm);
        free(ht_slots);
        free(inv_orient);
        return false;
    }

    memset(ht_slots, 0, (size_t)ht_cap * sizeof(*ht_slots)); /* 0 = empty, id + 1 = occupied */

    for (uint32_t j = 0; j < num_joints; j++) {
        Quat_Conjugate(base_joints[j].orient, inv_orient[j]);
    }

    uint32_t num_unique = 0;
    for (uint32_t i = 0; i < nv; i++) {
        const r_md5_vertex_t *vert = &mesh->vertices[i];
        vec3_t pos = { 0.0f, 0.0f, 0.0f };
        for (uint32_t j = 0; j < vert->count; j++) {
            const uint32_t widx = (uint32_t)vert->start + j;
            const r_md5_weight_t *w = &mesh->weights[widx];
            const r_md5_base_joint_t *jt = &base_joints[mesh->jointnums[widx]];
            vec3_t wv;
            Quat_RotatePoint(jt->orient, w->pos, wv);
            pos[0] += (jt->pos[0] + wv[0]) * w->bias;
            pos[1] += (jt->pos[1] + wv[1]) * w->bias;
            pos[2] += (jt->pos[2] + wv[2]) * w->bias;
        }
        /* Canonicalize -0.0f to +0.0f for consistent bitwise hashing */
        if (pos[0] == 0.0f) pos[0] = 0.0f;
        if (pos[1] == 0.0f) pos[1] = 0.0f;
        if (pos[2] == 0.0f) pos[2] = 0.0f;
        VectorCopy(pos, final_verts[i]);

        uint32_t slot = md5_hash_vec3_key(pos) & ht_mask;
        uint32_t uid = 0;
        for (;;) {
            uint32_t cur = ht_slots[slot];
            if (cur == 0u) {
                uid = num_unique++;
                VectorCopy(pos, unique_pos[uid]);
                ht_slots[slot] = uid + 1u;
                break;
            }
            uint32_t cand = cur - 1u;
            if (unique_pos[cand][0] == pos[0] &&
                unique_pos[cand][1] == pos[1] &&
                unique_pos[cand][2] == pos[2]) {
                uid = cand;
                break;
            }
            slot = (slot + 1u) & ht_mask;
        }
        pos_id[i] = uid;
    }

    for (uint32_t i = 0; i + 2u < mesh->num_indices; i += 3u) {
        const uint16_t i0 = mesh->indices[i + 0u];
        const uint16_t i1 = mesh->indices[i + 1u];
        const uint16_t i2 = mesh->indices[i + 2u];
        const float *p0 = final_verts[i0];
        const float *p1 = final_verts[i1];
        const float *p2 = final_verts[i2];

        vec3_t d1, d2;
        VectorSubtract(p2, p0, d1);
        VectorSubtract(p1, p0, d2);
        VectorNormalize(d1);
        VectorNormalize(d2);

        vec3_t norm;
        CrossProduct(d1, d2, norm);
        VectorNormalize(norm);

        float angle = acosf(Q_clipf(DotProduct(d1, d2), -1.0f, 1.0f));
        VectorScale(norm, angle, norm);

        VectorAdd(unique_nrm[pos_id[i0]], norm, unique_nrm[pos_id[i0]]);
        VectorAdd(unique_nrm[pos_id[i1]], norm, unique_nrm[pos_id[i1]]);
        VectorAdd(unique_nrm[pos_id[i2]], norm, unique_nrm[pos_id[i2]]);
    }

    for (uint32_t u = 0; u < num_unique; u++) {
        VectorNormalize(unique_nrm[u]);
    }

    for (uint32_t i = 0; i < nv; i++) {
        r_md5_vertex_t *vert = &mesh->vertices[i];
        const float *norm = unique_nrm[pos_id[i]];
        vec3_t acc = { 0.0f, 0.0f, 0.0f };
        for (uint32_t j = 0; j < vert->count; j++) {
            const uint32_t widx = (uint32_t)vert->start + j;
            const r_md5_weight_t *w = &mesh->weights[widx];
            vec3_t wv;
            Quat_RotatePoint(inv_orient[mesh->jointnums[widx]], norm, wv);
            acc[0] += wv[0] * w->bias;
            acc[1] += wv[1] * w->bias;
            acc[2] += wv[2] * w->bias;
        }
        VectorCopy(acc, vert->normal);
    }

    free(final_verts);
    free(pos_id);
    free(unique_pos);
    free(unique_nrm);
    free(ht_slots);
    free(inv_orient);
    return true;
}

static void md5_build_frame_skeleton(const r_md5_joint_info_t *joint_infos,
                                     const r_md5_base_joint_t *base_frame,
                                     const float *anim_frame_data,
                                     r_md5_joint_t *skeleton_frame,
                                     uint32_t num_joints)
{
    for (uint32_t i = 0; i < num_joints; i++) {
        const r_md5_base_joint_t *base = &base_frame[i];
        vec3_t animated_pos;
        quat_t animated_orient;
        VectorCopy(base->pos, animated_pos);
        Vector4Copy(base->orient, animated_orient);

        const uint32_t flags = joint_infos[i].flags;
        if (flags) {
            const float *src = anim_frame_data + joint_infos[i].start_index;
            if (flags & BIT(0)) animated_pos[0]    = *src++;
            if (flags & BIT(1)) animated_pos[1]    = *src++;
            if (flags & BIT(2)) animated_pos[2]    = *src++;
            if (flags & BIT(3)) animated_orient[0] = *src++;
            if (flags & BIT(4)) animated_orient[1] = *src++;
            if (flags & BIT(5)) animated_orient[2] = *src++;
        }

        Quat_ComputeW(animated_orient);

        r_md5_joint_t *this_joint = &skeleton_frame[i];
        if (joint_infos[i].scale_pos) {
            VectorScale(animated_pos, this_joint->scale, animated_pos);
        }

        const int32_t parent = joint_infos[i].parent;
        if (parent < 0) {
            VectorCopy(animated_pos, this_joint->pos);
            Vector4Copy(animated_orient, this_joint->orient);
            Quat_ToAxis(this_joint->orient, this_joint->axis);
            continue;
        }

        const r_md5_joint_t *pjoint = &skeleton_frame[parent];
        vec3_t rotated_pos;
        Quat_RotatePoint(pjoint->orient, animated_pos, rotated_pos);
        VectorAdd(pjoint->pos, rotated_pos, this_joint->pos);

        Quat_MultiplyQuat(pjoint->orient, animated_orient, this_joint->orient);
        Quat_Normalize(this_joint->orient);
        Quat_ToAxis(this_joint->orient, this_joint->axis);
    }
}

static void md5_apply_scale_json(r_md5_parsed_t *mdl,
                                 const char *scale_text,
                                 size_t scale_len,
                                 r_md5_joint_info_t *joint_infos)
{
    if (!mdl || !scale_text || !scale_len || !joint_infos) {
        return;
    }

    jsmn_parser parser;
    jsmntok_t *tokens = (jsmntok_t *)malloc(4096u * sizeof(*tokens));
    if (!tokens) {
        return;
    }

    jsmn_init(&parser);
    int ret = jsmn_parse(&parser, scale_text, scale_len, tokens, 4096);
    if (ret <= 0 || tokens[0].type != JSMN_OBJECT) {
        free(tokens);
        return;
    }

    const jsmntok_t *tok = &tokens[1];
    const jsmntok_t *end = tokens + ret;

    while (tok < end) {
        if (tok->type != JSMN_STRING) {
            break;
        }
        size_t jlen = (size_t)(tok->end - tok->start);
        int32_t joint_id = -1;
        for (uint32_t i = 0; i < mdl->num_joints; i++) {
            if (strlen(joint_infos[i].name) == jlen &&
                memcmp(scale_text + tok->start, joint_infos[i].name, jlen) == 0) {
                joint_id = (int32_t)i;
                break;
            }
        }
        if (++tok == end || tok->type != JSMN_OBJECT) {
            break;
        }
        int num_keys = tok->size;
        if (end - ++tok < num_keys * 2) {
            break;
        }
        for (int i = 0; i < num_keys; i++) {
            const jsmntok_t *key = tok++;
            const jsmntok_t *val = tok++;
            if (key->type != JSMN_STRING || val->type != JSMN_PRIMITIVE) {
                free(tokens);
                return;
            }
            if (joint_id < 0) {
                continue;
            }
            size_t klen = (size_t)(key->end - key->start);
            if (klen == 15 && memcmp(scale_text + key->start, "scale_positions", 15) == 0) {
                joint_infos[joint_id].scale_pos = (scale_text[val->start] == 't');
            } else {
                char kbuf[32];
                char vbuf[64];
                if (klen < sizeof(kbuf)) {
                    memcpy(kbuf, scale_text + key->start, klen);
                    kbuf[klen] = '\0';
                    uint32_t frame_id = (uint32_t)strtoul(kbuf, NULL, 10);
                    if (frame_id < mdl->num_frames) {
                        size_t vlen = (size_t)(val->end - val->start);
                        if (vlen < sizeof(vbuf)) {
                            memcpy(vbuf, scale_text + val->start, vlen);
                            vbuf[vlen] = '\0';
                            const char *vp = vbuf;
                            float sv = 1.0f;
                            if (R_MD5_ParseFloatFast(&vp, &sv)) {
                                mdl->skeleton_frames[(size_t)frame_id * mdl->num_joints + (uint32_t)joint_id].scale = sv;
                            }
                        }
                    }
                }
            }
        }
    }

    free(tokens);
}

void R_MD5_FreeParsed(r_md5_parsed_t *parsed)
{
    if (!parsed) {
        return;
    }
    if (parsed->meshes) {
        for (uint32_t i = 0; i < parsed->num_meshes; i++) {
            free(parsed->meshes[i].vertices);
            free(parsed->meshes[i].tcoords);
            free(parsed->meshes[i].indices);
            free(parsed->meshes[i].weights);
            free(parsed->meshes[i].jointnums);
        }
        free(parsed->meshes);
    }
    free(parsed->skeleton_frames);
    memset(parsed, 0, sizeof(*parsed));
}

bool R_MD5_Parse(const char *mesh_text,
                 const char *anim_text,
                 const char *opt_scale_text,
                 size_t opt_scale_len,
                 const r_md5_parse_opts_t *opts,
                 r_md5_parsed_t *out,
                 char *err_buf,
                 size_t err_cap)
{
    if (!mesh_text || !anim_text || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (err_buf && err_cap) {
        err_buf[0] = '\0';
    }

    const uint32_t max_verts   = (opts && opts->max_verts)   ? opts->max_verts   : R_MD5_MAX_VERTICES;
    const uint32_t max_indices = (opts && opts->max_indices) ? opts->max_indices : R_MD5_MAX_INDICES;
    const uint32_t max_weights = (opts && opts->max_weights) ? opts->max_weights : R_MD5_MAX_WEIGHTS;
    const uint32_t max_frames  = (opts && opts->max_frames)  ? opts->max_frames  : R_MD5_MAX_FRAMES;

    r_md5_base_joint_t *base_joints = (r_md5_base_joint_t *)calloc(R_MD5_MAX_JOINTS, sizeof(*base_joints));
    r_md5_joint_info_t *joint_infos = NULL;
    r_md5_base_joint_t *base_frame = NULL;
    float *anim_frame_data = NULL;
    r_md5_parsed_t parsed;
    memset(&parsed, 0, sizeof(parsed));
    if (!base_joints) {
        if (err_buf && err_cap)
            Q_strlcpy(err_buf, "out of memory", err_cap);
        goto fail;
    }

    /* -------- Phase 1: Parse .md5mesh -------- */
    r_md5_lex_t lex = { .p = mesh_text, .line = 1, .err_buf = err_buf, .err_cap = err_cap };

    if (!md5_expect(&lex, "MD5Version") || !md5_expect(&lex, "10") ||
        !md5_expect(&lex, "commandline") || !md5_skip_token(&lex) ||
        !md5_expect(&lex, "numJoints") || !md5_lex_uint(&lex, 1, R_MD5_MAX_JOINTS, &parsed.num_joints) ||
        !md5_expect(&lex, "numMeshes") || !md5_lex_uint(&lex, 1, R_MD5_MAX_MESHES, &parsed.num_meshes) ||
        !md5_expect(&lex, "joints") || !md5_expect(&lex, "{")) {
        goto fail;
    }

    int q1_gun_joint = -1;
    int q1_axe_joint = -1;
    for (uint32_t i = 0; i < parsed.num_joints; i++) {
        char jname[R_MD5_MAX_JOINTNAME];
        if (!md5_read_token(&lex, jname, sizeof(jname))) {
            md5_set_err(&lex, "expected joint name");
            goto fail;
        }
        if (opts && opts->q1_split_player_weapons) {
            if (!Q_stricmp(jname, "Gun")) {
                q1_gun_joint = (int)i;
            } else if (!Q_stricmp(jname, "Axe")) {
                q1_axe_joint = (int)i;
            }
        }
        if (!md5_skip_token(&lex) ||
            !md5_lex_vec3(&lex, base_joints[i].pos) ||
            !md5_lex_vec3(&lex, base_joints[i].orient)) {
            goto fail;
        }
        Quat_ComputeW(base_joints[i].orient);
    }
    if (!md5_expect(&lex, "}")) {
        goto fail;
    }

    parsed.meshes = (r_md5_mesh_t *)calloc(parsed.num_meshes, sizeof(*parsed.meshes));
    if (!parsed.meshes) {
        md5_set_err(&lex, "out of memory");
        goto fail;
    }

    for (uint32_t m = 0; m < parsed.num_meshes; m++) {
        r_md5_mesh_t *mesh = &parsed.meshes[m];
        if (!md5_expect(&lex, "mesh") || !md5_expect(&lex, "{") ||
            !md5_expect(&lex, "shader") || !md5_skip_token(&lex) ||
            !md5_expect(&lex, "numverts") || !md5_lex_uint(&lex, 0, max_verts, &mesh->num_verts)) {
            goto fail;
        }

        if (mesh->num_verts > 0) {
            mesh->vertices = (r_md5_vertex_t *)calloc(mesh->num_verts, sizeof(*mesh->vertices));
            mesh->tcoords  = (r_md5_tc_t *)calloc(mesh->num_verts, sizeof(*mesh->tcoords));
            if (!mesh->vertices || !mesh->tcoords) {
                md5_set_err(&lex, "out of memory");
                goto fail;
            }
        }

        for (uint32_t v = 0; v < mesh->num_verts; v++) {
            uint32_t vi = 0, start = 0, count = 0;
            if (!md5_expect(&lex, "vert") ||
                !md5_lex_uint(&lex, 0, mesh->num_verts - 1u, &vi) ||
                !md5_expect(&lex, "(") ||
                !md5_lex_float(&lex, &mesh->tcoords[vi].st[0]) ||
                !md5_lex_float(&lex, &mesh->tcoords[vi].st[1]) ||
                !md5_expect(&lex, ")") ||
                !md5_lex_uint(&lex, 0, UINT16_MAX, &start) ||
                !md5_lex_uint(&lex, 0, UINT16_MAX, &count)) {
                goto fail;
            }
            mesh->vertices[vi].start = (uint16_t)start;
            mesh->vertices[vi].count = (uint16_t)count;
        }

        uint32_t num_tris = 0;
        if (!md5_expect(&lex, "numtris") ||
            !md5_lex_uint(&lex, 0, max_indices / 3u, &num_tris)) {
            goto fail;
        }
        if (num_tris && !mesh->num_verts) {
            md5_set_err(&lex, "mesh has triangles without vertices");
            goto fail;
        }
        mesh->num_indices = num_tris * 3u;
        if (mesh->num_indices > 0) {
            mesh->indices = (uint16_t *)calloc(mesh->num_indices, sizeof(*mesh->indices));
            if (!mesh->indices) {
                md5_set_err(&lex, "out of memory");
                goto fail;
            }
        }
        for (uint32_t t = 0; t < num_tris; t++) {
            uint32_t ti = 0, idx0 = 0, idx1 = 0, idx2 = 0;
            if (!md5_expect(&lex, "tri") ||
                !md5_lex_uint(&lex, 0, num_tris - 1u, &ti) ||
                !md5_lex_uint(&lex, 0, mesh->num_verts - 1u, &idx0) ||
                !md5_lex_uint(&lex, 0, mesh->num_verts - 1u, &idx1) ||
                !md5_lex_uint(&lex, 0, mesh->num_verts - 1u, &idx2)) {
                goto fail;
            }
            mesh->indices[ti * 3u + 0u] = (uint16_t)idx0;
            mesh->indices[ti * 3u + 1u] = (uint16_t)idx1;
            mesh->indices[ti * 3u + 2u] = (uint16_t)idx2;
        }

        if (!md5_expect(&lex, "numweights") ||
            !md5_lex_uint(&lex, 0, max_weights, &mesh->num_weights)) {
            goto fail;
        }
        if (mesh->num_weights > 0) {
            mesh->weights   = (r_md5_weight_t *)calloc(mesh->num_weights, sizeof(*mesh->weights));
            mesh->jointnums = (uint8_t *)calloc(mesh->num_weights, sizeof(*mesh->jointnums));
            if (!mesh->weights || !mesh->jointnums) {
                md5_set_err(&lex, "out of memory");
                goto fail;
            }
        }
        for (uint32_t w = 0; w < mesh->num_weights; w++) {
            uint32_t wi = 0, jn = 0;
            if (!md5_expect(&lex, "weight") ||
                !md5_lex_uint(&lex, 0, mesh->num_weights - 1u, &wi) ||
                !md5_lex_uint(&lex, 0, parsed.num_joints - 1u, &jn) ||
                !md5_lex_float(&lex, &mesh->weights[wi].bias) ||
                !md5_lex_vec3(&lex, mesh->weights[wi].pos)) {
                goto fail;
            }
            mesh->jointnums[wi] = (uint8_t)jn;
        }

        if (!md5_expect(&lex, "}")) {
            goto fail;
        }

        for (uint32_t v = 0; v < mesh->num_verts; v++) {
            if ((uint32_t)mesh->vertices[v].start + (uint32_t)mesh->vertices[v].count > mesh->num_weights) {
                md5_set_err(&lex, "bad vert start/count");
                goto fail;
            }
        }

        if (!md5_compute_normals_fast(mesh, base_joints, parsed.num_joints)) {
            md5_set_err(&lex, "out of memory computing normals");
            goto fail;
        }

#ifndef FNTECH2_JOBS_TEST_ONLY
        if (opts && opts->subdiv_level > 0 && mesh->num_verts >= 3u &&
            mesh->num_indices >= 3u && (mesh->num_indices % 3u) == 0u) {
            int level = opts->subdiv_level;
            while (level > 0) {
                uint64_t est_tris = (uint64_t)(mesh->num_indices / 3u) << (2 * level);
                uint64_t est_verts = (uint64_t)mesh->num_verts + est_tris * 3ULL;
                uint64_t est_weights = (uint64_t)mesh->num_weights +
                                       (est_verts - (uint64_t)mesh->num_verts) * 4ULL;
                if (est_verts <= max_verts && est_verts <= UINT16_MAX &&
                    est_tris * 3ULL <= max_indices &&
                    est_weights <= max_weights && est_weights <= UINT16_MAX) {
                    break;
                }
                level--;
            }
            if (level > 0) {
                r_subdiv_vertex_t *in_v = (r_subdiv_vertex_t *)calloc(mesh->num_verts, sizeof(*in_v));
                uint32_t *in_i = (uint32_t *)malloc((size_t)mesh->num_indices * sizeof(*in_i));
                if (in_v && in_i) {
                    for (uint32_t ii = 0; ii < mesh->num_indices; ii++)
                        in_i[ii] = (uint32_t)mesh->indices[ii];
                    for (uint32_t vi = 0; vi < mesh->num_verts; vi++) {
                        const r_md5_vertex_t *mv = &mesh->vertices[vi];
                        vec3_t bp = { 0, 0, 0 };
                        uint16_t top_j[4] = { 0, 0, 0, 0 };
                        float top_w[4] = { 0, 0, 0, 0 };
                        for (uint32_t wi = 0; wi < mv->count; wi++) {
                            uint32_t widx = (uint32_t)mv->start + wi;
                            const r_md5_weight_t *wt = &mesh->weights[widx];
                            uint8_t jn = mesh->jointnums[widx];
                            const r_md5_base_joint_t *jt = &base_joints[jn];
                            vec3_t wv;
                            Quat_RotatePoint(jt->orient, wt->pos, wv);
                            VectorAdd(jt->pos, wv, wv);
                            VectorMA(bp, wt->bias, wv, bp);
                            int min_k = 0;
                            for (int k = 1; k < 4; k++)
                                if (top_w[k] < top_w[min_k]) min_k = k;
                            if (wt->bias > top_w[min_k]) {
                                top_w[min_k] = wt->bias;
                                top_j[min_k] = (uint16_t)jn;
                            }
                        }
                        float wsum = top_w[0] + top_w[1] + top_w[2] + top_w[3];
                        if (wsum > 1e-6f) {
                            for (int k = 0; k < 4; k++) top_w[k] /= wsum;
                        } else {
                            top_w[0] = 1.0f;
                        }
                        VectorCopy(bp, in_v[vi].pos);
                        in_v[vi].uv[0] = mesh->tcoords[vi].st[0];
                        in_v[vi].uv[1] = mesh->tcoords[vi].st[1];
                        for (int k = 0; k < 4; k++) {
                            in_v[vi].joints[k] = top_j[k];
                            in_v[vi].weights[k] = top_w[k];
                        }
                    }
                    r_subdiv_mesh_t sm;
                    if (R_ModelSubdiv_Apply(in_v, mesh->num_verts, in_i, mesh->num_indices,
                                            level, opts->subdiv_crease_deg, true, &sm) &&
                        sm.num_vertices <= max_verts && sm.num_vertices <= UINT16_MAX &&
                        sm.num_indices <= max_indices) {
                        uint32_t extra_weights = 0;
                        for (uint32_t vi = mesh->num_verts; vi < sm.num_vertices; vi++) {
                            uint32_t vw = 0;
                            for (int k = 0; k < 4; k++)
                                if (sm.vertices[vi].weights[k] > 1e-5f) vw++;
                            extra_weights += (vw > 0u) ? vw : 1u;
                        }
                        uint32_t total_weights = mesh->num_weights + extra_weights;
                        if (total_weights <= max_weights && total_weights <= UINT16_MAX) {
                            r_md5_vertex_t *nv = (r_md5_vertex_t *)calloc(sm.num_vertices, sizeof(*nv));
                            r_md5_tc_t     *nt = (r_md5_tc_t *)calloc(sm.num_vertices, sizeof(*nt));
                            uint16_t       *ni = (uint16_t *)malloc((size_t)sm.num_indices * sizeof(*ni));
                            r_md5_weight_t *nw = (r_md5_weight_t *)calloc(total_weights, sizeof(*nw));
                            uint8_t        *nj = (uint8_t *)calloc(total_weights, sizeof(*nj));
                            if (nv && nt && ni && nw && nj) {
                                memcpy(nv, mesh->vertices, (size_t)mesh->num_verts * sizeof(*nv));
                                memcpy(nw, mesh->weights, (size_t)mesh->num_weights * sizeof(*nw));
                                memcpy(nj, mesh->jointnums, (size_t)mesh->num_weights * sizeof(*nj));
                                for (uint32_t vi = 0; vi < sm.num_vertices; vi++) {
                                    nt[vi].st[0] = sm.vertices[vi].uv[0];
                                    nt[vi].st[1] = sm.vertices[vi].uv[1];
                                }
                                for (uint32_t ii = 0; ii < sm.num_indices; ii++)
                                    ni[ii] = (uint16_t)sm.indices[ii];
                                uint32_t wcur = mesh->num_weights;
                                for (uint32_t vi = mesh->num_verts; vi < sm.num_vertices; vi++) {
                                    const r_subdiv_vertex_t *sv = &sm.vertices[vi];
                                    nv[vi].start = (uint16_t)wcur;
                                    uint16_t wcnt = 0;
                                    for (int k = 0; k < 4; k++) {
                                        if (sv->weights[k] <= 1e-5f) continue;
                                        uint16_t jn = (sv->joints[k] < (uint16_t)parsed.num_joints) ? sv->joints[k] : 0;
                                        const r_md5_base_joint_t *jt = &base_joints[jn];
                                        vec3_t rel, jpos;
                                        quat_t invq;
                                        VectorSubtract(sv->pos, jt->pos, rel);
                                        Quat_Conjugate(jt->orient, invq);
                                        Quat_RotatePoint(invq, rel, jpos);
                                        nw[wcur].bias = sv->weights[k];
                                        VectorCopy(jpos, nw[wcur].pos);
                                        nj[wcur] = (uint8_t)jn;
                                        wcur++;
                                        wcnt++;
                                    }
                                    if (wcnt == 0u) {
                                        uint16_t jn = (sv->joints[0] < (uint16_t)parsed.num_joints) ? sv->joints[0] : 0;
                                        const r_md5_base_joint_t *jt = &base_joints[jn];
                                        vec3_t rel, jpos;
                                        quat_t invq;
                                        VectorSubtract(sv->pos, jt->pos, rel);
                                        Quat_Conjugate(jt->orient, invq);
                                        Quat_RotatePoint(invq, rel, jpos);
                                        nw[wcur].bias = 1.0f;
                                        VectorCopy(jpos, nw[wcur].pos);
                                        nj[wcur] = (uint8_t)jn;
                                        wcur++;
                                        wcnt = 1u;
                                    }
                                    nv[vi].count = wcnt;
                                }
                                free(mesh->vertices);
                                free(mesh->tcoords);
                                free(mesh->indices);
                                free(mesh->weights);
                                free(mesh->jointnums);
                                mesh->vertices = nv;
                                mesh->tcoords = nt;
                                mesh->indices = ni;
                                mesh->weights = nw;
                                mesh->jointnums = nj;
                                mesh->num_verts = sm.num_vertices;
                                mesh->num_indices = sm.num_indices;
                                mesh->num_weights = wcur;
                                (void)md5_compute_normals_fast(mesh, base_joints, parsed.num_joints);
                            } else {
                                free(nv); free(nt); free(ni); free(nw); free(nj);
                            }
                        }
                    }
                    R_ModelSubdiv_Free(&sm);
                }
                free(in_v);
                free(in_i);
            }
        }
#endif
    }

    /* Split Q1RE progs/player.md5mesh into Body (0), Gun (1), and Axe (2) submeshes */
    if (opts && opts->q1_split_player_weapons && parsed.num_meshes == 1u &&
        (q1_gun_joint >= 0 || q1_axe_joint >= 0) && 3u <= R_MD5_MAX_MESHES) {
        r_md5_mesh_t *src = &parsed.meshes[0];
        if (src->num_verts > 0u && src->num_indices >= 3u && (src->num_indices % 3u) == 0u) {
            uint8_t *vcat = (uint8_t *)calloc(src->num_verts, 1);
            if (vcat) {
                for (uint32_t vi = 0; vi < src->num_verts; vi++) {
                    const r_md5_vertex_t *mv = &src->vertices[vi];
                    float w_gun = 0.0f, w_axe = 0.0f;
                    for (uint32_t wi = 0; wi < mv->count; wi++) {
                        uint32_t idx = (uint32_t)mv->start + wi;
                        if (idx >= src->num_weights) break;
                        int jn = (int)src->jointnums[idx];
                        if (jn == q1_gun_joint) w_gun += src->weights[idx].bias;
                        else if (jn == q1_axe_joint) w_axe += src->weights[idx].bias;
                    }
                    if (w_gun > 0.5f) vcat[vi] = 1;
                    else if (w_axe > 0.5f) vcat[vi] = 2;
                }
                uint32_t tri_counts[3] = { 0, 0, 0 };
                uint32_t num_tris = src->num_indices / 3u;
                for (uint32_t ti = 0; ti < num_tris; ti++) {
                    uint8_t c0 = vcat[src->indices[ti * 3u + 0u]];
                    uint8_t c1 = vcat[src->indices[ti * 3u + 1u]];
                    uint8_t c2 = vcat[src->indices[ti * 3u + 2u]];
                    uint8_t b = (c0 == 1 && c1 == 1 && c2 == 1) ? 1 :
                                (c0 == 2 && c1 == 2 && c2 == 2) ? 2 : 0;
                    tri_counts[b]++;
                }
                if (tri_counts[0] > 0u && tri_counts[1] > 0u) {
                    uint32_t num_out = (tri_counts[2] > 0u) ? 3u : 2u;
                    r_md5_mesh_t *split = (r_md5_mesh_t *)calloc(num_out, sizeof(*split));
                    bool alloc_ok = (split != NULL);
                    for (uint32_t m = 0; alloc_ok && m < num_out; m++) {
                        r_md5_mesh_t *dm = &split[m];
                        dm->num_verts = src->num_verts;
                        dm->num_weights = src->num_weights;
                        dm->num_indices = tri_counts[m] * 3u;
                        dm->vertices  = (r_md5_vertex_t *)malloc((size_t)dm->num_verts * sizeof(*dm->vertices));
                        dm->tcoords   = (r_md5_tc_t *)malloc((size_t)dm->num_verts * sizeof(*dm->tcoords));
                        dm->weights   = (r_md5_weight_t *)malloc((size_t)dm->num_weights * sizeof(*dm->weights));
                        dm->jointnums = (uint8_t *)malloc((size_t)dm->num_weights * sizeof(*dm->jointnums));
                        dm->indices   = (uint16_t *)malloc((size_t)dm->num_indices * sizeof(*dm->indices));
                        if (!dm->vertices || !dm->tcoords || !dm->weights || !dm->jointnums || !dm->indices) {
                            alloc_ok = false;
                            break;
                        }
                        memcpy(dm->vertices, src->vertices, (size_t)dm->num_verts * sizeof(*dm->vertices));
                        memcpy(dm->tcoords, src->tcoords, (size_t)dm->num_verts * sizeof(*dm->tcoords));
                        memcpy(dm->weights, src->weights, (size_t)dm->num_weights * sizeof(*dm->weights));
                        memcpy(dm->jointnums, src->jointnums, (size_t)dm->num_weights * sizeof(*dm->jointnums));
                    }
                    if (alloc_ok) {
                        uint32_t cur[3] = { 0, 0, 0 };
                        for (uint32_t ti = 0; ti < num_tris; ti++) {
                            uint16_t i0 = src->indices[ti * 3u + 0u];
                            uint16_t i1 = src->indices[ti * 3u + 1u];
                            uint16_t i2 = src->indices[ti * 3u + 2u];
                            uint8_t c0 = vcat[i0], c1 = vcat[i1], c2 = vcat[i2];
                            uint8_t b = (c0 == 1 && c1 == 1 && c2 == 1) ? 1 :
                                        (num_out > 2u && c0 == 2 && c1 == 2 && c2 == 2) ? 2 : 0;
                            split[b].indices[cur[b]++] = i0;
                            split[b].indices[cur[b]++] = i1;
                            split[b].indices[cur[b]++] = i2;
                        }
                        free(src->vertices);
                        free(src->tcoords);
                        free(src->indices);
                        free(src->weights);
                        free(src->jointnums);
                        free(parsed.meshes);
                        parsed.meshes = split;
                        parsed.num_meshes = num_out;
                    } else if (split) {
                        for (uint32_t m = 0; m < num_out; m++) {
                            free(split[m].vertices);
                            free(split[m].tcoords);
                            free(split[m].weights);
                            free(split[m].jointnums);
                            free(split[m].indices);
                        }
                        free(split);
                    }
                }
                free(vcat);
            }
        }
    }

    /* -------- Phase 2: Parse .md5anim -------- */
    joint_infos = (r_md5_joint_info_t *)calloc(R_MD5_MAX_JOINTS, sizeof(*joint_infos));
    base_frame = (r_md5_base_joint_t *)calloc(R_MD5_MAX_JOINTS, sizeof(*base_frame));
    anim_frame_data = (float *)calloc(R_MD5_MAX_JOINTS * R_MD5_NUM_ANIM_BITS, sizeof(*anim_frame_data));
    if (!joint_infos || !base_frame || !anim_frame_data) {
        md5_set_err(&lex, "out of memory");
        goto fail;
    }

    lex.p = anim_text;
    lex.line = 1;

    uint32_t anim_joints = 0;
    uint32_t num_animated_components = 0;
    if (!md5_expect(&lex, "MD5Version") || !md5_expect(&lex, "10") ||
        !md5_expect(&lex, "commandline") || !md5_skip_token(&lex) ||
        !md5_expect(&lex, "numFrames") || !md5_lex_uint(&lex, 1, max_frames, &parsed.num_frames) ||
        !md5_expect(&lex, "numJoints") || !md5_lex_uint(&lex, 1, R_MD5_MAX_JOINTS, &anim_joints) ||
        anim_joints != parsed.num_joints ||
        !md5_expect(&lex, "frameRate") || !md5_skip_token(&lex) ||
        !md5_expect(&lex, "numAnimatedComponents") ||
        !md5_lex_uint(&lex, 0, parsed.num_joints * R_MD5_NUM_ANIM_BITS, &num_animated_components) ||
        !md5_expect(&lex, "hierarchy") || !md5_expect(&lex, "{")) {
        if (anim_joints != parsed.num_joints) {
            md5_set_err(&lex, "numJoints mismatch");
        }
        goto fail;
    }

    for (uint32_t i = 0; i < parsed.num_joints; i++) {
        r_md5_joint_info_t *ji = &joint_infos[i];
        ji->scale_pos = false;
        if (!md5_read_token(&lex, ji->name, sizeof(ji->name)) ||
            !md5_lex_int(&lex, -1, (int32_t)parsed.num_joints - 1, &ji->parent) ||
            !md5_lex_uint(&lex, 0, UINT32_MAX, &ji->flags) ||
            !md5_lex_uint(&lex, 0, num_animated_components, &ji->start_index)) {
            goto fail;
        }
        uint32_t ncomp = 0;
        for (uint32_t c = 0; c < R_MD5_NUM_ANIM_BITS; c++) {
            if (ji->flags & BIT(c)) {
                ncomp++;
            }
        }
        if (ji->start_index + ncomp > num_animated_components || ji->parent >= (int32_t)i) {
            md5_set_err(&lex, "bad hierarchy joint info");
            goto fail;
        }
    }
    if (!md5_expect(&lex, "}")) {
        goto fail;
    }

    /* Skip bounds { ... } directly without parsing 10 tokens/frame */
    if (!md5_expect(&lex, "bounds") || !md5_expect(&lex, "{")) {
        goto fail;
    }
    {
        const char *p = lex.p;
        while (*p && *p != '}') {
            if (*p == '\n') {
                lex.line++;
                p++;
            } else if (p[0] == '/' && p[1] == '/') {
                p += 2;
                while (*p && *p != '\n') p++;
            } else if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\n') lex.line++;
                    p++;
                }
                if (*p == '"') p++;
            } else {
                p++;
            }
        }
        lex.p = p;
    }
    if (!md5_expect(&lex, "}") ||
        !md5_expect(&lex, "baseframe") || !md5_expect(&lex, "{")) {
        goto fail;
    }

    for (uint32_t i = 0; i < parsed.num_joints; i++) {
        if (!md5_lex_vec3(&lex, base_frame[i].pos) ||
            !md5_lex_vec3(&lex, base_frame[i].orient)) {
            goto fail;
        }
        Quat_ComputeW(base_frame[i].orient);
    }
    if (!md5_expect(&lex, "}")) {
        goto fail;
    }

    const size_t total_joints = (size_t)parsed.num_frames * (size_t)parsed.num_joints;
    parsed.skeleton_frames = (r_md5_joint_t *)calloc(total_joints, sizeof(*parsed.skeleton_frames));
    if (!parsed.skeleton_frames) {
        md5_set_err(&lex, "out of memory for skeleton frames");
        goto fail;
    }
    for (size_t i = 0; i < total_joints; i++) {
        parsed.skeleton_frames[i].scale = 1.0f;
    }

    if (opt_scale_text && opt_scale_len > 0) {
        md5_apply_scale_json(&parsed, opt_scale_text, opt_scale_len, joint_infos);
    }

    for (uint32_t f = 0; f < parsed.num_frames; f++) {
        uint32_t frame_index = 0;
        if (!md5_expect(&lex, "frame") ||
            !md5_lex_uint(&lex, 0, parsed.num_frames - 1u, &frame_index) ||
            !md5_expect(&lex, "{")) {
            goto fail;
        }
        for (uint32_t j = 0; j < num_animated_components; j++) {
            if (!md5_lex_float(&lex, &anim_frame_data[j])) {
                goto fail;
            }
        }
        if (!md5_expect(&lex, "}")) {
            goto fail;
        }
        md5_build_frame_skeleton(joint_infos, base_frame, anim_frame_data,
                                 &parsed.skeleton_frames[(size_t)frame_index * parsed.num_joints],
                                 parsed.num_joints);
    }

    free(base_joints);
    free(joint_infos);
    free(base_frame);
    free(anim_frame_data);
    *out = parsed;
    return true;

fail:
    free(base_joints);
    free(joint_infos);
    free(base_frame);
    free(anim_frame_data);
    R_MD5_FreeParsed(&parsed);
    return false;
}

void R_MD2_FreeMeta(r_md2_meta_t *meta)
{
    if (!meta) {
        return;
    }
    free(meta->skin_names);
    free(meta->frames);
    memset(meta, 0, sizeof(*meta));
}

bool R_MD2_ParseMetaAndBounds(const byte *rawdata, size_t length, r_md2_meta_t *out)
{
    if (!rawdata || !out || length < sizeof(dmd2header_t)) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    dmd2header_t hdr;
    memcpy(&hdr, rawdata, sizeof(hdr));
    hdr.ident      = LittleLong(hdr.ident);
    hdr.version    = LittleLong(hdr.version);
    hdr.skinwidth  = LittleLong(hdr.skinwidth);
    hdr.skinheight = LittleLong(hdr.skinheight);
    hdr.framesize  = LittleLong(hdr.framesize);
    hdr.num_skins  = LittleLong(hdr.num_skins);
    hdr.num_xyz    = LittleLong(hdr.num_xyz);
    hdr.num_st     = LittleLong(hdr.num_st);
    hdr.num_tris   = LittleLong(hdr.num_tris);
    hdr.num_glcmds = LittleLong(hdr.num_glcmds);
    hdr.num_frames = LittleLong(hdr.num_frames);
    hdr.ofs_skins  = LittleLong(hdr.ofs_skins);
    hdr.ofs_st     = LittleLong(hdr.ofs_st);
    hdr.ofs_tris   = LittleLong(hdr.ofs_tris);
    hdr.ofs_frames = LittleLong(hdr.ofs_frames);
    hdr.ofs_glcmds = LittleLong(hdr.ofs_glcmds);
    hdr.ofs_end    = LittleLong(hdr.ofs_end);
    if (hdr.ident != MD2_IDENT || hdr.version != MD2_VERSION) {
        return false;
    }
    if (hdr.num_frames < 1 || hdr.num_frames > MD2_MAX_FRAMES ||
        hdr.num_skins > MD2_MAX_SKINS ||
        hdr.num_xyz < 3 || hdr.num_xyz > MD2_MAX_VERTS ||
        hdr.num_tris < 1 || hdr.num_tris > MD2_MAX_TRIANGLES ||
        hdr.skinwidth < 1 || hdr.skinwidth > MD2_MAX_SKINWIDTH ||
        hdr.skinheight < 1 || hdr.skinheight > MD2_MAX_SKINHEIGHT) {
        return false;
    }
    const size_t expected_framesize = sizeof(dmd2frame_t) + ((size_t)hdr.num_xyz - 1u) * sizeof(dmd2trivertx_t);
    if (hdr.framesize < expected_framesize ||
        (uint64_t)hdr.ofs_skins + (uint64_t)hdr.num_skins * MD2_MAX_SKINNAME > (uint64_t)length ||
        (uint64_t)hdr.ofs_frames + (uint64_t)hdr.num_frames * (uint64_t)hdr.framesize > (uint64_t)length) {
        return false;
    }

    out->num_frames = (uint32_t)hdr.num_frames;
    out->num_skins  = (uint32_t)hdr.num_skins;
    if (hdr.num_skins > 0) {
        out->skin_names = calloc((size_t)hdr.num_skins, MAX_QPATH);
        if (!out->skin_names) {
            goto fail;
        }
        const char *src_skin = (const char *)rawdata + hdr.ofs_skins;
        for (uint32_t i = 0; i < (uint32_t)hdr.num_skins; i++) {
            if (!Q_memccpy(out->skin_names[i], src_skin, 0, MAX_QPATH)) {
                goto fail;
            }
            src_skin += MD2_MAX_SKINNAME;
        }
    }

    out->frames = (r_md2_meta_frame_t *)calloc((size_t)hdr.num_frames, sizeof(*out->frames));
    if (!out->frames) {
        goto fail;
    }

    const byte *src_ptr = rawdata + hdr.ofs_frames;
    for (uint32_t f = 0; f < (uint32_t)hdr.num_frames; f++) {
        const dmd2frame_t *sf = (const dmd2frame_t *)src_ptr;
        r_md2_meta_frame_t *df = &out->frames[f];
        LittleVector(sf->scale, df->scale);
        LittleVector(sf->translate, df->translate);

        uint8_t bmin[3] = { 255, 255, 255 };
        uint8_t bmax[3] = { 0, 0, 0 };
        const dmd2trivertx_t *verts = sf->verts;
        for (uint32_t v = 0; v < (uint32_t)hdr.num_xyz; v++) {
            uint8_t x = verts[v].v[0];
            uint8_t y = verts[v].v[1];
            uint8_t z = verts[v].v[2];
            if (x < bmin[0]) bmin[0] = x;
            if (x > bmax[0]) bmax[0] = x;
            if (y < bmin[1]) bmin[1] = y;
            if (y > bmax[1]) bmax[1] = y;
            if (z < bmin[2]) bmin[2] = z;
            if (z > bmax[2]) bmax[2] = z;
        }
        vec3_t mins = { (float)bmin[0] * df->scale[0], (float)bmin[1] * df->scale[1], (float)bmin[2] * df->scale[2] };
        vec3_t maxs = { (float)bmax[0] * df->scale[0], (float)bmax[1] * df->scale[1], (float)bmax[2] * df->scale[2] };
        df->radius = RadiusFromBounds(mins, maxs);
        VectorAdd(mins, df->translate, df->bounds[0]);
        VectorAdd(maxs, df->translate, df->bounds[1]);

        src_ptr += hdr.framesize;
    }

    return true;

fail:
    R_MD2_FreeMeta(out);
    return false;
}
