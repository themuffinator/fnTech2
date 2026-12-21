/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-20: Clean-room crease-preserving load-time Phong subdivision with
 * 3D UV-seam welding, flat-cap preservation, top-4 normalized skinning
 * weights, and strict base-vertex bounds isolation.
 */

#include "renderer/model_subdiv.h"

#ifndef FNTECH2_JOBS_TEST_ONLY
#include "common/common.h"
#include "common/cvar.h"
#include "common/jobs.h"
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define R_SUBDIV_POS_QUANT 256.0f /* 1/256 world unit seam weld tolerance */
#define R_SUBDIV_PHONG_ALPHA 0.625f /* Boubekeur & Alexa Phong tessellation shape factor */

#ifndef FNTECH2_JOBS_TEST_ONLY
static cvar_t *r_model_subdivision;
static cvar_t *r_model_subdivision_crease;
static bool    r_subdiv_cvars_registered;
#endif

void R_ModelSubdiv_RegisterCvars(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (r_subdiv_cvars_registered) {
        return;
    }
    r_model_subdivision        = Cvar_Get("r_model_subdivision", "0", CVAR_ARCHIVE);
    r_model_subdivision_crease = Cvar_Get("r_model_subdivision_crease", "45.0", CVAR_ARCHIVE);
    r_subdiv_cvars_registered = true;
#endif
}

int R_ModelSubdiv_GetLevel(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_model_subdivision) {
        r_model_subdivision = Cvar_FindVar("r_model_subdivision");
    }
    if (r_model_subdivision) {
        return Q_clip(r_model_subdivision->integer, 0, 2);
    }
#endif
    return 0;
}

float R_ModelSubdiv_GetCreaseDegrees(void)
{
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (!r_model_subdivision_crease) {
        r_model_subdivision_crease = Cvar_FindVar("r_model_subdivision_crease");
    }
    if (r_model_subdivision_crease) {
        return Q_clipf(r_model_subdivision_crease->value, 5.0f, 175.0f);
    }
#endif
    return 45.0f;
}

typedef struct {
    int32_t qx, qy, qz;
    uint32_t first_idx;
    bool     used;
} r_pos_hash_t;

static uint32_t r_subdiv_hash_qpos(int32_t x, int32_t y, int32_t z)
{
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h;
}

static bool r_subdiv_mul_size(size_t a, size_t b, size_t *out)
{
    if (!out) {
        return false;
    }
    if (a != 0u && b > SIZE_MAX / a) {
        return false;
    }
    *out = a * b;
    return true;
}

static bool r_subdiv_quantize_coord(float v, int32_t *out)
{
    if (!isfinite(v)) {
        return false;
    }
    /* Clamp safely within int32_t range before llroundf */
    const float limit = 8000000.0f;
    float clamped = Q_clipf(v, -limit, limit);
    *out = (int32_t)llroundf(clamped * R_SUBDIV_POS_QUANT);
    return true;
}

static uint32_t r_subdiv_next_pow2(uint32_t v)
{
    uint32_t p = 16u;
    while (p < v && p < (1u << 24)) {
        p <<= 1;
    }
    return p;
}

/* Build canonical welded 3D position IDs + area-weighted welded smooth normals so UV-seam splits
 * NEVER crack open during Phong edge projection. Optional multi-frame verification prevents
 * welding unrelated limbs that happen to touch on Frame 0 but separate on later frames. */
static bool r_subdiv_build_welds(const r_subdiv_vertex_t *verts,
                                 uint32_t num_verts,
                                 uint32_t num_frames,
                                 const uint32_t *indices,
                                 uint32_t num_indices,
                                 uint32_t *out_weld_id,
                                 vec3_t *out_smooth_norm,
                                 uint32_t *out_weld_count)
{
    if (num_verts == 0 || num_verts > (1u << 22)) {
        return false;
    }
    const uint32_t cap = r_subdiv_next_pow2(num_verts * 2u + 16u);
    if (cap <= num_verts) {
        return false;
    }
    const uint32_t mask = cap - 1u;
    r_pos_hash_t *ht = (r_pos_hash_t *)calloc(cap, sizeof(r_pos_hash_t));
    vec3_t *acc_norm = (vec3_t *)calloc(num_verts, sizeof(vec3_t));
    if (!ht || !acc_norm) {
        free(ht);
        free(acc_norm);
        return false;
    }

    uint32_t welds = 0;
    for (uint32_t i = 0; i < num_verts; ++i) {
        int32_t qx = 0, qy = 0, qz = 0;
        if (!r_subdiv_quantize_coord(verts[i].pos[0], &qx) ||
            !r_subdiv_quantize_coord(verts[i].pos[1], &qy) ||
            !r_subdiv_quantize_coord(verts[i].pos[2], &qz)) {
            free(ht);
            free(acc_norm);
            return false;
        }
        uint32_t slot = r_subdiv_hash_qpos(qx, qy, qz) & mask;
        bool placed = false;
        for (uint32_t probe = 0; probe < cap; ++probe) {
            uint32_t idx = (slot + probe) & mask;
            if (!ht[idx].used) {
                ht[idx].used = true;
                ht[idx].qx = qx;
                ht[idx].qy = qy;
                ht[idx].qz = qz;
                ht[idx].first_idx = i;
                out_weld_id[i] = i;
                placed = true;
                break;
            }
            if (ht[idx].qx == qx && ht[idx].qy == qy && ht[idx].qz == qz) {
                uint32_t cand = ht[idx].first_idx;
                bool stays_welded = true;
                if (num_frames > 1u) {
                    const uint32_t check_frames[3] = {
                        num_frames / 2u,
                        num_frames - 1u,
                        (num_frames > 3u) ? (num_frames / 4u) : (num_frames - 1u)
                    };
                    for (int cf = 0; cf < 3; ++cf) {
                        const r_subdiv_vertex_t *fv = &verts[(size_t)check_frames[cf] * (size_t)num_verts];
                        vec3_t d;
                        VectorSubtract(fv[i].pos, fv[cand].pos, d);
                        if (DotProduct(d, d) > 1e-4f) {
                            stays_welded = false;
                            break;
                        }
                    }
                }
                if (stays_welded) {
                    out_weld_id[i] = cand;
                    welds++;
                    placed = true;
                    break;
                }
            }
        }
        if (!placed) {
            free(ht);
            free(acc_norm);
            return false;
        }
    }

    /* Accumulate area-weighted face normals per welded 3D position */
    const uint32_t tri_count = num_indices / 3u;
    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t i0 = indices[t * 3u + 0u];
        uint32_t i1 = indices[t * 3u + 1u];
        uint32_t i2 = indices[t * 3u + 2u];
        if (i0 >= num_verts || i1 >= num_verts || i2 >= num_verts) {
            continue;
        }
        vec3_t e1, e2, fn;
        VectorSubtract(verts[i1].pos, verts[i0].pos, e1);
        VectorSubtract(verts[i2].pos, verts[i0].pos, e2);
        CrossProduct(e1, e2, fn);
        uint32_t w0 = out_weld_id[i0];
        uint32_t w1 = out_weld_id[i1];
        uint32_t w2 = out_weld_id[i2];
        VectorAdd(acc_norm[w0], fn, acc_norm[w0]);
        VectorAdd(acc_norm[w1], fn, acc_norm[w1]);
        VectorAdd(acc_norm[w2], fn, acc_norm[w2]);
    }

    for (uint32_t i = 0; i < num_verts; ++i) {
        if (out_weld_id[i] != i) {
            continue;
        }
        vec3_t wn;
        VectorCopy(acc_norm[i], wn);
        float len = VectorLength(wn);
        if (isfinite(len) && len > 1e-6f) {
            VectorScale(wn, 1.0f / len, out_smooth_norm[i]);
        } else {
            VectorCopy(verts[i].normal, wn);
            float nlen = VectorLength(wn);
            if (isfinite(nlen) && nlen > 1e-6f) {
                VectorScale(wn, 1.0f / nlen, out_smooth_norm[i]);
            } else {
                VectorSet(out_smooth_norm[i], 0.0f, 0.0f, 1.0f);
            }
        }
    }
    for (uint32_t i = 0; i < num_verts; ++i) {
        uint32_t w = out_weld_id[i];
        if (w != i) {
            VectorCopy(out_smooth_norm[w], out_smooth_norm[i]);
        }
    }

    if (out_weld_count) {
        *out_weld_count += welds;
    }
    free(ht);
    free(acc_norm);
    return true;
}

typedef struct {
    uint64_t key; /* min(a, b) << 32 | max(a, b) */
    uint32_t mid_idx;
    bool     used;
} r_edge_map_t;

typedef struct {
    uint64_t weld_edge_key;
    vec3_t   n0;
    vec3_t   n1;
    int      face_count;
    bool     used;
} r_crease_edge_t;

static uint64_t r_make_edge_key(uint32_t a, uint32_t b)
{
    uint32_t lo = min(a, b);
    uint32_t hi = max(a, b);
    return ((uint64_t)lo << 32) | (uint64_t)hi;
}

static uint32_t r_hash_u64(uint64_t k)
{
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return (uint32_t)k;
}

static void r_subdiv_sanitize_vertex_skinning(r_subdiv_vertex_t *v)
{
    float sum = 0.0f;
    for (int k = 0; k < 4; ++k) {
        if (!isfinite(v->weights[k]) || v->weights[k] <= 1e-6f) {
            v->weights[k] = 0.0f;
            if (k > 0) {
                v->joints[k] = 0u;
            }
        } else {
            sum += v->weights[k];
        }
    }
    if (sum > 1e-6f) {
        float inv = 1.0f / sum;
        for (int k = 0; k < 4; ++k) {
            v->weights[k] *= inv;
        }
    } else {
        v->weights[0] = 1.0f;
        v->weights[1] = v->weights[2] = v->weights[3] = 0.0f;
        v->joints[1] = v->joints[2] = v->joints[3] = 0u;
    }
}

/* Combine and renormalize top-4 skeletal skinning weights from two endpoints */
static void r_subdiv_blend_skinning(const r_subdiv_vertex_t *a,
                                    const r_subdiv_vertex_t *b,
                                    uint16_t out_j[4],
                                    float out_w[4])
{
    uint16_t joints[8];
    float    weights[8];
    int      count = 0;

    for (int src = 0; src < 2; ++src) {
        const r_subdiv_vertex_t *v = (src == 0) ? a : b;
        for (int k = 0; k < 4; ++k) {
            float w = v->weights[k] * 0.5f;
            if (!isfinite(w) || w <= 1e-6f) {
                continue;
            }
            uint16_t j = v->joints[k];
            bool merged = false;
            for (int c = 0; c < count; ++c) {
                if (joints[c] == j) {
                    weights[c] += w;
                    merged = true;
                    break;
                }
            }
            if (!merged && count < 8) {
                joints[count] = j;
                weights[count] = w;
                count++;
            }
        }
    }

    /* Sort descending by weight, keep top 4, normalize to 1.0 */
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            if (weights[j] > weights[i]) {
                float tw = weights[i]; weights[i] = weights[j]; weights[j] = tw;
                uint16_t tj = joints[i]; joints[i] = joints[j]; joints[j] = tj;
            }
        }
    }

    float sum = 0.0f;
    for (int k = 0; k < 4; ++k) {
        if (k < count) {
            out_j[k] = joints[k];
            out_w[k] = weights[k];
            sum += weights[k];
        } else {
            out_j[k] = 0;
            out_w[k] = 0.0f;
        }
    }
    if (isfinite(sum) && sum > 1e-6f) {
        float inv = 1.0f / sum;
        for (int k = 0; k < 4; ++k) {
            out_w[k] *= inv;
        }
    } else {
        out_j[0] = a->joints[0];
        out_w[0] = 1.0f;
        out_j[1] = out_j[2] = out_j[3] = 0;
        out_w[1] = out_w[2] = out_w[3] = 0.0f;
    }
}

static bool r_subdiv_pass(const r_subdiv_vertex_t *in_verts,
                          uint32_t in_num_verts,
                          const uint32_t *in_indices,
                          uint32_t in_num_indices,
                          float crease_cos,
                          bool has_skinning,
                          r_subdiv_vertex_t **out_verts,
                          uint32_t *out_num_verts,
                          uint32_t **out_indices,
                          uint32_t *out_num_indices,
                          uint32_t *io_welds,
                          uint32_t *io_creases)
{
    const uint32_t tri_count = in_num_indices / 3u;
    if (tri_count == 0 || tri_count > (1u << 21) || in_num_verts > (1u << 22)) {
        return false;
    }

    uint32_t *weld_id = (uint32_t *)malloc((size_t)in_num_verts * sizeof(uint32_t));
    vec3_t   *smooth_n = (vec3_t *)malloc((size_t)in_num_verts * sizeof(vec3_t));
    if (!weld_id || !smooth_n) {
        free(weld_id);
        free(smooth_n);
        return false;
    }
    if (!r_subdiv_build_welds(in_verts, in_num_verts, 1u, in_indices, in_num_indices,
                              weld_id, smooth_n, io_welds)) {
        free(weld_id);
        free(smooth_n);
        return false;
    }

    /* Build welded-edge dihedral table (~1.5x unique edges per tri -> tri_count*3 gives <=50% load) */
    const uint64_t need_edge_slots = (uint64_t)tri_count * 3u + 16u;
    if (need_edge_slots >= (1ull << 24)) {
        free(weld_id);
        free(smooth_n);
        return false;
    }
    const uint32_t edge_cap = r_subdiv_next_pow2((uint32_t)need_edge_slots);
    const uint32_t edge_mask = edge_cap - 1u;
    r_crease_edge_t *ce_tab = (r_crease_edge_t *)calloc(edge_cap, sizeof(r_crease_edge_t));
    r_edge_map_t    *em_tab = (r_edge_map_t *)calloc(edge_cap, sizeof(r_edge_map_t));
    if (!ce_tab || !em_tab) {
        free(weld_id);
        free(smooth_n);
        free(ce_tab);
        free(em_tab);
        return false;
    }

    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t idx[3] = { in_indices[t * 3u], in_indices[t * 3u + 1u], in_indices[t * 3u + 2u] };
        vec3_t e1, e2, fn;
        VectorSubtract(in_verts[idx[1]].pos, in_verts[idx[0]].pos, e1);
        VectorSubtract(in_verts[idx[2]].pos, in_verts[idx[0]].pos, e2);
        CrossProduct(e1, e2, fn);
        float flen2 = DotProduct(fn, fn);
        if (!isfinite(flen2) || flen2 <= 1e-12f) {
            continue;
        }
        VectorScale(fn, 1.0f / sqrtf(flen2), fn);
        for (int e = 0; e < 3; ++e) {
            uint32_t wa = weld_id[idx[e]];
            uint32_t wb = weld_id[idx[(e + 1) % 3]];
            if (wa == wb) {
                continue;
            }
            uint64_t wk = r_make_edge_key(wa, wb);
            uint32_t slot = r_hash_u64(wk) & edge_mask;
            for (uint32_t p = 0; p < edge_cap; ++p) {
                uint32_t s = (slot + p) & edge_mask;
                if (!ce_tab[s].used) {
                    ce_tab[s].used = true;
                    ce_tab[s].weld_edge_key = wk;
                    VectorCopy(fn, ce_tab[s].n0);
                    ce_tab[s].face_count = 1;
                    break;
                }
                if (ce_tab[s].weld_edge_key == wk) {
                    if (ce_tab[s].face_count == 1) {
                        VectorCopy(fn, ce_tab[s].n1);
                    }
                    ce_tab[s].face_count++;
                    break;
                }
            }
        }
    }

    const uint64_t max_new_verts64 = (uint64_t)in_num_verts + (uint64_t)tri_count * 3u;
    size_t vbuf_bytes = 0, ibuf_bytes = 0;
    if (max_new_verts64 > (1ull << 23) ||
        !r_subdiv_mul_size((size_t)max_new_verts64, sizeof(r_subdiv_vertex_t), &vbuf_bytes) ||
        !r_subdiv_mul_size((size_t)tri_count * 12u, sizeof(uint32_t), &ibuf_bytes)) {
        free(weld_id);
        free(smooth_n);
        free(ce_tab);
        free(em_tab);
        return false;
    }
    r_subdiv_vertex_t *vbuf = (r_subdiv_vertex_t *)malloc(vbuf_bytes);
    uint32_t *ibuf = (uint32_t *)malloc(ibuf_bytes);
    if (!vbuf || !ibuf) {
        free(weld_id);
        free(smooth_n);
        free(ce_tab);
        free(em_tab);
        free(vbuf);
        free(ibuf);
        return false;
    }

    /* Preserve original vertices strictly at [0 .. in_num_verts - 1] */
    memcpy(vbuf, in_verts, (size_t)in_num_verts * sizeof(r_subdiv_vertex_t));
    if (has_skinning) {
        for (uint32_t vi = 0; vi < in_num_verts; ++vi) {
            r_subdiv_sanitize_vertex_skinning(&vbuf[vi]);
        }
    }
    uint32_t vcount = in_num_verts;
    uint32_t icount = 0;

    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t v0 = in_indices[t * 3u + 0u];
        uint32_t v1 = in_indices[t * 3u + 1u];
        uint32_t v2 = in_indices[t * 3u + 2u];
        if (v0 == v1 || v1 == v2 || v2 == v0) {
            continue;
        }
        uint32_t edges[3][2] = { { v0, v1 }, { v1, v2 }, { v2, v0 } };
        uint32_t mids[3];

        for (int e = 0; e < 3; ++e) {
            uint32_t a = edges[e][0];
            uint32_t b = edges[e][1];
            uint64_t ek = r_make_edge_key(a, b);
            uint32_t slot = r_hash_u64(ek) & edge_mask;
            uint32_t mid = UINT32_MAX;

            for (uint32_t p = 0; p < edge_cap; ++p) {
                uint32_t s = (slot + p) & edge_mask;
                if (!em_tab[s].used) {
                    mid = vcount++;
                    em_tab[s].used = true;
                    em_tab[s].key = ek;
                    em_tab[s].mid_idx = mid;

                    /* Check dihedral crease / flat-cap / boundary on welded edge */
                    bool is_crease = (weld_id[a] == weld_id[b]);
                    if (!is_crease) {
                        uint64_t wk = r_make_edge_key(weld_id[a], weld_id[b]);
                        uint32_t cslot = r_hash_u64(wk) & edge_mask;
                        for (uint32_t cp = 0; cp < edge_cap; ++cp) {
                            uint32_t cs = (cslot + cp) & edge_mask;
                            if (!ce_tab[cs].used) {
                                break;
                            }
                            if (ce_tab[cs].weld_edge_key == wk) {
                                if (ce_tab[cs].face_count != 2 ||
                                    DotProduct(ce_tab[cs].n0, ce_tab[cs].n1) < crease_cos) {
                                    is_crease = true;
                                }
                                break;
                            }
                        }
                    }

                    /* Use canonical welded positions & welded smooth normals for Phong projection
                     * so split UV seams compute bit-identical 3D midpoints (0 cracks). */
                    const r_subdiv_vertex_t *va = &in_verts[a];
                    const r_subdiv_vertex_t *vb = &in_verts[b];
                    const vec3_t *pa = &in_verts[weld_id[a]].pos;
                    const vec3_t *pb = &in_verts[weld_id[b]].pos;
                    const vec3_t *na = &smooth_n[a];
                    const vec3_t *nb = &smooth_n[b];

                    vec3_t mid_lin;
                    for (int k = 0; k < 3; ++k) {
                        mid_lin[k] = 0.5f * ((*pa)[k] + (*pb)[k]);
                    }

                    r_subdiv_vertex_t mv;
                    memset(&mv, 0, sizeof(mv));

                    if (is_crease || DotProduct(*na, *nb) < crease_cos || DotProduct(*na, *nb) > 0.9995f) {
                        /* Flat cap or hard crease: exact linear midpoint (preserves sharp edges) */
                        VectorCopy(mid_lin, mv.pos);
                        if (is_crease && io_creases) {
                            (*io_creases)++;
                        }
                    } else {
                        /* Tangent-plane Phong midpoint projection */
                        vec3_t d_a, d_b, p_a, p_b;
                        VectorSubtract(mid_lin, *pa, d_a);
                        VectorSubtract(mid_lin, *pb, d_b);
                        float dot_a = DotProduct(d_a, *na);
                        float dot_b = DotProduct(d_b, *nb);
                        VectorMA(mid_lin, -dot_a, *na, p_a);
                        VectorMA(mid_lin, -dot_b, *nb, p_b);
                        for (int k = 0; k < 3; ++k) {
                            float phong = 0.5f * (p_a[k] + p_b[k]);
                            mv.pos[k] = mid_lin[k] * (1.0f - R_SUBDIV_PHONG_ALPHA) +
                                        phong * R_SUBDIV_PHONG_ALPHA;
                        }
                    }

                    /* Interpolate normal, UV, and top-4 skinning weights */
                    for (int k = 0; k < 3; ++k) {
                        mv.normal[k] = va->normal[k] + vb->normal[k];
                    }
                    if (VectorLength(mv.normal) > 1e-6f) {
                        VectorNormalize(mv.normal);
                    } else {
                        VectorCopy(va->normal, mv.normal);
                    }
                    mv.uv[0] = 0.5f * (va->uv[0] + vb->uv[0]);
                    mv.uv[1] = 0.5f * (va->uv[1] + vb->uv[1]);
                    if (has_skinning) {
                        r_subdiv_blend_skinning(va, vb, mv.joints, mv.weights);
                    }
                    vbuf[mid] = mv;
                    break;
                }
                if (em_tab[s].key == ek) {
                    mid = em_tab[s].mid_idx;
                    break;
                }
            }
            if (mid == UINT32_MAX || mid >= (uint32_t)max_new_verts64) {
                free(weld_id);
                free(smooth_n);
                free(ce_tab);
                free(em_tab);
                free(vbuf);
                free(ibuf);
                return false;
            }
            mids[e] = mid;
        }

        /* 1 triangle -> 4 winding-preserving sub-triangles */
        uint32_t m01 = mids[0], m12 = mids[1], m20 = mids[2];
        ibuf[icount++] = v0;  ibuf[icount++] = m01; ibuf[icount++] = m20;
        ibuf[icount++] = m01; ibuf[icount++] = v1;  ibuf[icount++] = m12;
        ibuf[icount++] = m20; ibuf[icount++] = m12; ibuf[icount++] = v2;
        ibuf[icount++] = m01; ibuf[icount++] = m12; ibuf[icount++] = m20;
    }

    free(weld_id);
    free(smooth_n);
    free(ce_tab);
    free(em_tab);

    if (icount == 0u) {
        free(vbuf);
        free(ibuf);
        return false;
    }

    *out_verts = vbuf;
    *out_num_verts = vcount;
    *out_indices = ibuf;
    *out_num_indices = icount;
    return true;
}

bool R_ModelSubdiv_Apply(const r_subdiv_vertex_t *in_verts,
                         uint32_t in_num_verts,
                         const uint32_t *in_indices,
                         uint32_t in_num_indices,
                         int level,
                         float crease_degrees,
                         bool has_skinning,
                         r_subdiv_mesh_t *out_mesh)
{
    if (!in_verts || !in_indices || in_num_verts == 0 || in_num_indices < 3 ||
        (in_num_indices % 3u) != 0 || !out_mesh) {
        return false;
    }
    memset(out_mesh, 0, sizeof(*out_mesh));

    /* Validate all input indices strictly within bounds */
    for (uint32_t i = 0; i < in_num_indices; ++i) {
        if (in_indices[i] >= in_num_verts) {
            return false;
        }
    }

    int clamped_level = Q_clip(level, 0, 2);
    float crease_rad = Q_clipf(crease_degrees, 5.0f, 175.0f) * ((float)M_PI / 180.0f);
    float crease_cos = cosf(crease_rad);

    r_subdiv_vertex_t *cur_v = (r_subdiv_vertex_t *)malloc((size_t)in_num_verts * sizeof(r_subdiv_vertex_t));
    uint32_t *cur_i = (uint32_t *)malloc((size_t)in_num_indices * sizeof(uint32_t));
    if (!cur_v || !cur_i) {
        free(cur_v);
        free(cur_i);
        return false;
    }
    memcpy(cur_v, in_verts, (size_t)in_num_verts * sizeof(r_subdiv_vertex_t));
    memcpy(cur_i, in_indices, (size_t)in_num_indices * sizeof(uint32_t));
    uint32_t cur_nv = in_num_verts;
    uint32_t cur_ni = in_num_indices;

    uint32_t total_welds = 0;
    uint32_t total_creases = 0;

    for (int pass = 0; pass < clamped_level; ++pass) {
        r_subdiv_vertex_t *next_v = NULL;
        uint32_t *next_i = NULL;
        uint32_t next_nv = 0, next_ni = 0;
        if (!r_subdiv_pass(cur_v, cur_nv, cur_i, cur_ni, crease_cos, has_skinning,
                           &next_v, &next_nv, &next_i, &next_ni,
                           &total_welds, &total_creases)) {
            free(cur_v);
            free(cur_i);
            return false;
        }
        free(cur_v);
        free(cur_i);
        cur_v = next_v;
        cur_i = next_i;
        cur_nv = next_nv;
        cur_ni = next_ni;
    }

    out_mesh->vertices = cur_v;
    out_mesh->num_vertices = cur_nv;
    out_mesh->base_num_vertices = in_num_verts;
    out_mesh->indices = cur_i;
    out_mesh->num_indices = cur_ni;
    out_mesh->seam_welds = total_welds;
    out_mesh->crease_edges = total_creases;
    R_ModelSubdiv_ComputeBaseBounds(out_mesh, out_mesh->base_mins, out_mesh->base_maxs);
    return true;
}

typedef struct {
    uint32_t a, b, mid;
    bool     is_crease;
} r_mf_edge_rec_t;

typedef struct {
    const r_subdiv_vertex_t *in_frames;
    const uint32_t          *in_indices;
    const uint32_t          *weld_id;
    const vec3_t            *smooth_n0;
    const r_mf_edge_rec_t   *new_edges;
    r_subdiv_vertex_t       *vframes;
    uint32_t                 in_num_verts;
    uint32_t                 vcount;
    uint32_t                 tri_count;
    uint32_t                 new_edge_count;
    float                    crease_cos;
    bool                     has_skinning;
    volatile int             failed;
} r_mf_subdiv_job_t;

static void r_mf_subdiv_frame_range(void *user, uint32_t begin, uint32_t end)
{
    r_mf_subdiv_job_t *j = (r_mf_subdiv_job_t *)user;
    if (j->failed) {
        return;
    }
    vec3_t *acc_norm = (vec3_t *)malloc((size_t)j->in_num_verts * sizeof(vec3_t));
    vec3_t *frame_sn = (vec3_t *)malloc((size_t)j->in_num_verts * sizeof(vec3_t));
    if (!acc_norm || !frame_sn) {
        j->failed = 1;
        free(acc_norm);
        free(frame_sn);
        return;
    }

    for (uint32_t f = begin; f < end; ++f) {
        const r_subdiv_vertex_t *src = &j->in_frames[(size_t)f * (size_t)j->in_num_verts];
        r_subdiv_vertex_t *dst = &j->vframes[(size_t)f * (size_t)j->vcount];
        memcpy(dst, src, (size_t)j->in_num_verts * sizeof(r_subdiv_vertex_t));
        if (j->has_skinning) {
            for (uint32_t vi = 0; vi < j->in_num_verts; ++vi) {
                r_subdiv_sanitize_vertex_skinning(&dst[vi]);
            }
        }

        const vec3_t *sn = j->smooth_n0;
        if (f > 0) {
            memset(acc_norm, 0, (size_t)j->in_num_verts * sizeof(vec3_t));
            for (uint32_t t = 0; t < j->tri_count; ++t) {
                uint32_t i0 = j->in_indices[t * 3u + 0u];
                uint32_t i1 = j->in_indices[t * 3u + 1u];
                uint32_t i2 = j->in_indices[t * 3u + 2u];
                vec3_t e1, e2, fn;
                VectorSubtract(src[i1].pos, src[i0].pos, e1);
                VectorSubtract(src[i2].pos, src[i0].pos, e2);
                CrossProduct(e1, e2, fn);
                VectorAdd(acc_norm[j->weld_id[i0]], fn, acc_norm[j->weld_id[i0]]);
                VectorAdd(acc_norm[j->weld_id[i1]], fn, acc_norm[j->weld_id[i1]]);
                VectorAdd(acc_norm[j->weld_id[i2]], fn, acc_norm[j->weld_id[i2]]);
            }
            for (uint32_t i = 0; i < j->in_num_verts; ++i) {
                if (j->weld_id[i] != i) {
                    continue;
                }
                vec3_t wn;
                VectorCopy(acc_norm[i], wn);
                float len = VectorLength(wn);
                if (isfinite(len) && len > 1e-6f) VectorScale(wn, 1.0f / len, frame_sn[i]);
                else {
                    VectorCopy(src[i].normal, wn);
                    float nl = VectorLength(wn);
                    if (isfinite(nl) && nl > 1e-6f) VectorScale(wn, 1.0f / nl, frame_sn[i]);
                    else VectorSet(frame_sn[i], 0.0f, 0.0f, 1.0f);
                }
            }
            for (uint32_t i = 0; i < j->in_num_verts; ++i) {
                uint32_t w = j->weld_id[i];
                if (w != i) {
                    VectorCopy(frame_sn[w], frame_sn[i]);
                }
            }
            sn = frame_sn;
        }

        for (uint32_t ei = 0; ei < j->new_edge_count; ++ei) {
            const r_mf_edge_rec_t *er = &j->new_edges[ei];
            const r_subdiv_vertex_t *va = &src[er->a];
            const r_subdiv_vertex_t *vb = &src[er->b];
            const vec3_t *pa = &src[j->weld_id[er->a]].pos;
            const vec3_t *pb = &src[j->weld_id[er->b]].pos;
            const vec3_t *na = &sn[er->a];
            const vec3_t *nb = &sn[er->b];

            vec3_t mid_lin;
            for (int k = 0; k < 3; ++k) {
                mid_lin[k] = 0.5f * ((*pa)[k] + (*pb)[k]);
            }
            r_subdiv_vertex_t mv;
            memset(&mv, 0, sizeof(mv));
            float ndot = DotProduct(*na, *nb);
            if (er->is_crease || ndot < j->crease_cos || ndot > 0.9995f) {
                VectorCopy(mid_lin, mv.pos);
            } else {
                vec3_t d_a, d_b, p_a, p_b;
                VectorSubtract(mid_lin, *pa, d_a);
                VectorSubtract(mid_lin, *pb, d_b);
                VectorMA(mid_lin, -DotProduct(d_a, *na), *na, p_a);
                VectorMA(mid_lin, -DotProduct(d_b, *nb), *nb, p_b);
                for (int k = 0; k < 3; ++k) {
                    float phong = 0.5f * (p_a[k] + p_b[k]);
                    mv.pos[k] = mid_lin[k] * (1.0f - R_SUBDIV_PHONG_ALPHA) +
                                phong * R_SUBDIV_PHONG_ALPHA;
                }
            }
            for (int k = 0; k < 3; ++k) {
                mv.normal[k] = va->normal[k] + vb->normal[k];
            }
            if (VectorLength(mv.normal) > 1e-6f) VectorNormalize(mv.normal);
            else VectorCopy(va->normal, mv.normal);
            mv.uv[0] = 0.5f * (va->uv[0] + vb->uv[0]);
            mv.uv[1] = 0.5f * (va->uv[1] + vb->uv[1]);
            if (j->has_skinning) {
                r_subdiv_blend_skinning(va, vb, mv.joints, mv.weights);
            }
            dst[er->mid] = mv;
        }
    }

    free(acc_norm);
    free(frame_sn);
}

#ifndef FNTECH2_JOBS_TEST_ONLY
static void r_mf_subdiv_job_cb(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    (void)ctx;
    r_mf_subdiv_frame_range(user, begin, end);
}
#endif

static bool r_subdiv_pass_multiframe(const r_subdiv_vertex_t *in_frames,
                                     uint32_t num_frames,
                                     uint32_t in_num_verts,
                                     const uint32_t *in_indices,
                                     uint32_t in_num_indices,
                                     float crease_cos,
                                     bool has_skinning,
                                     r_subdiv_vertex_t **out_frames,
                                     uint32_t *out_num_verts,
                                     uint32_t **out_indices,
                                     uint32_t *out_num_indices)
{
    const uint32_t tri_count = in_num_indices / 3u;
    if (tri_count == 0 || num_frames == 0 || tri_count > (1u << 21) || in_num_verts > (1u << 22)) {
        return false;
    }

    /* 1. Lock seam weld IDs (verified across sampled frames) & dihedral crease flags */
    uint32_t *weld_id = (uint32_t *)malloc((size_t)in_num_verts * sizeof(uint32_t));
    vec3_t   *smooth_n0 = (vec3_t *)malloc((size_t)in_num_verts * sizeof(vec3_t));
    if (!weld_id || !smooth_n0) {
        free(weld_id);
        free(smooth_n0);
        return false;
    }
    if (!r_subdiv_build_welds(in_frames, in_num_verts, num_frames, in_indices, in_num_indices,
                              weld_id, smooth_n0, NULL)) {
        free(weld_id);
        free(smooth_n0);
        return false;
    }

    const uint64_t need_edge_slots = (uint64_t)tri_count * 3u + 16u;
    if (need_edge_slots >= (1ull << 24)) {
        free(weld_id);
        free(smooth_n0);
        return false;
    }
    const uint32_t edge_cap = r_subdiv_next_pow2((uint32_t)need_edge_slots);
    const uint32_t edge_mask = edge_cap - 1u;
    r_crease_edge_t *ce_tab = (r_crease_edge_t *)calloc(edge_cap, sizeof(r_crease_edge_t));
    r_edge_map_t    *em_tab = (r_edge_map_t *)calloc(edge_cap, sizeof(r_edge_map_t));
    if (!ce_tab || !em_tab) {
        free(weld_id); free(smooth_n0); free(ce_tab); free(em_tab);
        return false;
    }

    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t idx[3] = { in_indices[t * 3u], in_indices[t * 3u + 1u], in_indices[t * 3u + 2u] };
        vec3_t e1, e2, fn;
        VectorSubtract(in_frames[idx[1]].pos, in_frames[idx[0]].pos, e1);
        VectorSubtract(in_frames[idx[2]].pos, in_frames[idx[0]].pos, e2);
        CrossProduct(e1, e2, fn);
        float flen2 = DotProduct(fn, fn);
        if (!isfinite(flen2) || flen2 <= 1e-12f) {
            continue;
        }
        VectorScale(fn, 1.0f / sqrtf(flen2), fn);
        for (int e = 0; e < 3; ++e) {
            uint32_t wa = weld_id[idx[e]];
            uint32_t wb = weld_id[idx[(e + 1) % 3]];
            if (wa == wb) {
                continue;
            }
            uint64_t wk = r_make_edge_key(wa, wb);
            uint32_t slot = r_hash_u64(wk) & edge_mask;
            for (uint32_t p = 0; p < edge_cap; ++p) {
                uint32_t s = (slot + p) & edge_mask;
                if (!ce_tab[s].used) {
                    ce_tab[s].used = true;
                    ce_tab[s].weld_edge_key = wk;
                    VectorCopy(fn, ce_tab[s].n0);
                    ce_tab[s].face_count = 1;
                    break;
                }
                if (ce_tab[s].weld_edge_key == wk) {
                    if (ce_tab[s].face_count == 1) VectorCopy(fn, ce_tab[s].n1);
                    ce_tab[s].face_count++;
                    break;
                }
            }
        }
    }

    /* 2. Build deterministic midpoint edge list & subdivided index buffer ONCE */
    const uint32_t max_new_edges = tri_count * 3u;
    size_t edges_bytes = 0, ibuf_bytes = 0;
    if (!r_subdiv_mul_size((size_t)max_new_edges, sizeof(r_mf_edge_rec_t), &edges_bytes) ||
        !r_subdiv_mul_size((size_t)tri_count * 12u, sizeof(uint32_t), &ibuf_bytes)) {
        free(weld_id); free(smooth_n0); free(ce_tab); free(em_tab);
        return false;
    }
    r_mf_edge_rec_t *new_edges = (r_mf_edge_rec_t *)malloc(edges_bytes);
    uint32_t *ibuf = (uint32_t *)malloc(ibuf_bytes);
    if (!new_edges || !ibuf) {
        free(weld_id); free(smooth_n0); free(ce_tab); free(em_tab);
        free(new_edges); free(ibuf);
        return false;
    }

    uint32_t vcount = in_num_verts;
    uint32_t new_edge_count = 0;
    uint32_t icount = 0;

    for (uint32_t t = 0; t < tri_count; ++t) {
        uint32_t v0 = in_indices[t * 3u + 0u];
        uint32_t v1 = in_indices[t * 3u + 1u];
        uint32_t v2 = in_indices[t * 3u + 2u];
        if (v0 == v1 || v1 == v2 || v2 == v0) {
            continue;
        }
        uint32_t edges[3][2] = { { v0, v1 }, { v1, v2 }, { v2, v0 } };
        uint32_t mids[3];

        for (int e = 0; e < 3; ++e) {
            uint32_t a = edges[e][0], b = edges[e][1];
            uint64_t ek = r_make_edge_key(a, b);
            uint32_t slot = r_hash_u64(ek) & edge_mask;
            uint32_t mid = UINT32_MAX;
            for (uint32_t p = 0; p < edge_cap; ++p) {
                uint32_t s = (slot + p) & edge_mask;
                if (!em_tab[s].used) {
                    if (new_edge_count >= max_new_edges) {
                        mid = UINT32_MAX;
                        break;
                    }
                    mid = vcount++;
                    em_tab[s].used = true;
                    em_tab[s].key = ek;
                    em_tab[s].mid_idx = mid;

                    bool is_crease = (weld_id[a] == weld_id[b]);
                    if (!is_crease) {
                        uint64_t wk = r_make_edge_key(weld_id[a], weld_id[b]);
                        uint32_t cslot = r_hash_u64(wk) & edge_mask;
                        for (uint32_t cp = 0; cp < edge_cap; ++cp) {
                            uint32_t cs = (cslot + cp) & edge_mask;
                            if (!ce_tab[cs].used) break;
                            if (ce_tab[cs].weld_edge_key == wk) {
                                if (ce_tab[cs].face_count != 2 ||
                                    DotProduct(ce_tab[cs].n0, ce_tab[cs].n1) < crease_cos) {
                                    is_crease = true;
                                }
                                break;
                            }
                        }
                    }
                    new_edges[new_edge_count++] = (r_mf_edge_rec_t){ a, b, mid, is_crease };
                    break;
                }
                if (em_tab[s].key == ek) {
                    mid = em_tab[s].mid_idx;
                    break;
                }
            }
            if (mid == UINT32_MAX) {
                free(weld_id); free(smooth_n0); free(ce_tab); free(em_tab);
                free(new_edges); free(ibuf);
                return false;
            }
            mids[e] = mid;
        }
        uint32_t m01 = mids[0], m12 = mids[1], m20 = mids[2];
        ibuf[icount++] = v0;  ibuf[icount++] = m01; ibuf[icount++] = m20;
        ibuf[icount++] = m01; ibuf[icount++] = v1;  ibuf[icount++] = m12;
        ibuf[icount++] = m20; ibuf[icount++] = m12; ibuf[icount++] = v2;
        ibuf[icount++] = m01; ibuf[icount++] = m12; ibuf[icount++] = m20;
    }

    free(ce_tab);
    free(em_tab);

    if (icount == 0u) {
        free(weld_id); free(smooth_n0); free(new_edges); free(ibuf);
        return false;
    }

    /* 3. Evaluate Phong midpoints across all frames using overflow-checked allocation */
    size_t total_frame_verts = 0, vframes_bytes = 0;
    if (!r_subdiv_mul_size((size_t)num_frames, (size_t)vcount, &total_frame_verts) ||
        !r_subdiv_mul_size(total_frame_verts, sizeof(r_subdiv_vertex_t), &vframes_bytes)) {
        free(weld_id); free(smooth_n0); free(new_edges); free(ibuf);
        return false;
    }
    r_subdiv_vertex_t *vframes = (r_subdiv_vertex_t *)malloc(vframes_bytes);
    if (!vframes) {
        free(weld_id); free(smooth_n0); free(new_edges); free(ibuf);
        return false;
    }

    r_mf_subdiv_job_t mf_job = {
        .in_frames      = in_frames,
        .in_indices     = in_indices,
        .weld_id        = weld_id,
        .smooth_n0      = smooth_n0,
        .new_edges      = new_edges,
        .vframes        = vframes,
        .in_num_verts   = in_num_verts,
        .vcount         = vcount,
        .tri_count      = tri_count,
        .new_edge_count = new_edge_count,
        .crease_cos     = crease_cos,
        .has_skinning   = has_skinning,
    };
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (Jobs_IsThreaded() && num_frames >= 8u) {
        Jobs_ParallelFor("model_subdiv_mf", num_frames, 4u, JOB_PRIORITY_NORMAL,
                         r_mf_subdiv_job_cb, &mf_job, NULL);
    } else
#endif
    {
        r_mf_subdiv_frame_range(&mf_job, 0u, num_frames);
    }

    free(weld_id);
    free(smooth_n0);
    free(new_edges);

    if (mf_job.failed) {
        free(vframes);
        free(ibuf);
        return false;
    }

    *out_frames = vframes;
    *out_num_verts = vcount;
    *out_indices = ibuf;
    *out_num_indices = icount;
    return true;
}

bool R_ModelSubdiv_ApplyMultiFrame(const r_subdiv_vertex_t *in_frames,
                                   uint32_t num_frames,
                                   uint32_t in_num_verts,
                                   const uint32_t *in_indices,
                                   uint32_t in_num_indices,
                                   int level,
                                   float crease_degrees,
                                   bool has_skinning,
                                   r_subdiv_vertex_t **out_frames_verts,
                                   uint32_t *out_num_verts,
                                   uint32_t **out_indices,
                                   uint32_t *out_num_indices)
{
    if (!in_frames || !in_indices || num_frames == 0 || in_num_verts == 0 ||
        in_num_indices < 3 || (in_num_indices % 3u) != 0 ||
        !out_frames_verts || !out_num_verts || !out_indices || !out_num_indices) {
        return false;
    }
    *out_frames_verts = NULL;
    *out_num_verts = 0;
    *out_indices = NULL;
    *out_num_indices = 0;

    for (uint32_t i = 0; i < in_num_indices; ++i) {
        if (in_indices[i] >= in_num_verts) {
            return false;
        }
    }

    int clamped_level = Q_clip(level, 0, 2);
    float crease_rad = Q_clipf(crease_degrees, 5.0f, 175.0f) * ((float)M_PI / 180.0f);
    float crease_cos = cosf(crease_rad);

    size_t init_verts = 0, init_vbytes = 0, init_ibytes = 0;
    if (!r_subdiv_mul_size((size_t)num_frames, (size_t)in_num_verts, &init_verts) ||
        !r_subdiv_mul_size(init_verts, sizeof(r_subdiv_vertex_t), &init_vbytes) ||
        !r_subdiv_mul_size((size_t)in_num_indices, sizeof(uint32_t), &init_ibytes)) {
        return false;
    }
    r_subdiv_vertex_t *cur_v = (r_subdiv_vertex_t *)malloc(init_vbytes);
    uint32_t *cur_i = (uint32_t *)malloc(init_ibytes);
    if (!cur_v || !cur_i) {
        free(cur_v);
        free(cur_i);
        return false;
    }
    memcpy(cur_v, in_frames, init_vbytes);
    memcpy(cur_i, in_indices, init_ibytes);
    uint32_t cur_nv = in_num_verts;
    uint32_t cur_ni = in_num_indices;

    for (int pass = 0; pass < clamped_level; ++pass) {
        r_subdiv_vertex_t *next_v = NULL;
        uint32_t *next_i = NULL;
        uint32_t next_nv = 0, next_ni = 0;
        if (!r_subdiv_pass_multiframe(cur_v, num_frames, cur_nv, cur_i, cur_ni,
                                      crease_cos, has_skinning,
                                      &next_v, &next_nv, &next_i, &next_ni)) {
            free(cur_v);
            free(cur_i);
            return false;
        }
        free(cur_v);
        free(cur_i);
        cur_v = next_v;
        cur_i = next_i;
        cur_nv = next_nv;
        cur_ni = next_ni;
    }

    *out_frames_verts = cur_v;
    *out_num_verts = cur_nv;
    *out_indices = cur_i;
    *out_num_indices = cur_ni;
    return true;
}

void R_ModelSubdiv_Free(r_subdiv_mesh_t *mesh)
{
    if (!mesh) {
        return;
    }
    free(mesh->vertices);
    free(mesh->indices);
    memset(mesh, 0, sizeof(*mesh));
}

void R_ModelSubdiv_ComputeBaseBounds(const r_subdiv_mesh_t *mesh,
                                     vec3_t out_mins, vec3_t out_maxs)
{
    if (!mesh || !mesh->vertices || mesh->base_num_vertices == 0) {
        if (out_mins) VectorClear(out_mins);
        if (out_maxs) VectorClear(out_maxs);
        return;
    }
    vec3_t mins, maxs;
    VectorCopy(mesh->vertices[0].pos, mins);
    VectorCopy(mesh->vertices[0].pos, maxs);
    const uint32_t lim = min(mesh->base_num_vertices, mesh->num_vertices);
    for (uint32_t i = 1; i < lim; ++i) {
        for (int k = 0; k < 3; ++k) {
            float v = mesh->vertices[i].pos[k];
            if (v < mins[k]) mins[k] = v;
            if (v > maxs[k]) maxs[k] = v;
        }
    }
    if (out_mins) VectorCopy(mins, out_mins);
    if (out_maxs) VectorCopy(maxs, out_maxs);
}
