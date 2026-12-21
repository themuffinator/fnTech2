/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Clean-room Daikatana DKM ("DKMD" v1 & v2) multi-surface model baker.
 *
 * Binary format reference:
 *   - GPL-2.0-or-later yquake2/ref_vk DKM header/frame conventions
 *   - Public Daikatana DKM format documentation & black-box verification
 *     against official Daikatana Demo pak3.pak (138 v1 + 154 v2 models).
 *
 * Key properties preserved:
 *   - Full 11-10-11 bit vertex unpacking in v2 (X: bits 31..21, Y: bits 20..11,
 *     Z: bits 10..0) without 8-bit down-quantization.
 *   - Model-level translate[3] added to every frame's translate[3].
 *   - Per-(surfaceIndex, skinIndex) sub-mesh splitting from glcmds (or fallback
 *     to ofs_tris when num_glcmds == 0).
 *   - Hardpoint/reference surfaces (hp_*, hr_*, unused, DKM_SRF_HARDPOINT,
 *     DKM_SRF_NODRAW) filtered out from visual meshes.
 */

#include "format/dkm.h"
#include "common/error.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#ifndef FNTECH2_DKM_NO_VFS
#include "common/common.h"
#include "common/files.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t    ident;
    uint32_t    version;
    vec3_t      translate;
    uint32_t    framesize;
    uint32_t    num_skins;
    uint32_t    num_xyz;
    uint32_t    num_st;
    uint32_t    num_tris;
    uint32_t    num_glcmds;
    uint32_t    num_frames;
    uint32_t    num_surf;
    uint32_t    ofs_skins;
    uint32_t    ofs_st;
    uint32_t    ofs_tris;
    uint32_t    ofs_frames;
    uint32_t    ofs_glcmds;
    uint32_t    ofs_surf;
    uint32_t    ofs_end;
    uint32_t    num_sequences;
    uint32_t    ofs_sequences;
} dkm_parsed_header_t;

typedef struct {
    char        name[DKM_SURFACE_NAME_LEN + 1];
    uint32_t    flags;
    int32_t     skinindex;
    int32_t     skinwidth;
    int32_t     skinheight;
    int32_t     num_uvframes;
    bool        hidden;
} dkm_parsed_surface_t;

typedef struct {
    uint32_t    xyz_index;
    float       u;
    float       v;
} dkm_mesh_vert_key_t;

typedef struct {
    int32_t             surf_idx;
    int32_t             skin_idx;
    dkm_mesh_vert_key_t *verts;
    uint32_t            num_verts;
    uint32_t            cap_verts;
    uint32_t            *hash_slots; /* 0 = empty, idx + 1 = occupied */
    uint32_t            hash_cap;    /* power of two */
    uint32_t            *indices;
    uint32_t            num_indices;
    uint32_t            cap_indices;
} dkm_mesh_builder_t;

static bool dkm_surface_is_hidden(const char *name, uint32_t flags)
{
    if (flags & (DKM_SRF_NODRAW | DKM_SRF_HARDPOINT))
        return true;
    if (!name || !name[0])
        return false;
    if (!Q_strncasecmp(name, "hp_", 3) ||
        !Q_strncasecmp(name, "hr_", 3) ||
        !Q_stricmp(name, "unused")) {
        return true;
    }
    return false;
}

static bool dkm_parse_header(const byte *raw, size_t raw_len, dkm_parsed_header_t *hdr)
{
    if (!raw || !hdr || raw_len < DKM_HEADER_SIZE_MIN)
        return false;

    memset(hdr, 0, sizeof(*hdr));
    hdr->ident      = RL32(raw + 0);
    hdr->version    = RL32(raw + 4);
    hdr->translate[0] = LongToFloat(RL32(raw + 8));
    hdr->translate[1] = LongToFloat(RL32(raw + 12));
    hdr->translate[2] = LongToFloat(RL32(raw + 16));
    hdr->framesize  = RL32(raw + 20);
    hdr->num_skins  = RL32(raw + 24);
    hdr->num_xyz    = RL32(raw + 28);
    hdr->num_st     = RL32(raw + 32);
    hdr->num_tris   = RL32(raw + 36);
    hdr->num_glcmds = RL32(raw + 40);
    hdr->num_frames = RL32(raw + 44);
    hdr->num_surf   = RL32(raw + 48);
    hdr->ofs_skins  = RL32(raw + 52);
    hdr->ofs_st     = RL32(raw + 56);
    hdr->ofs_tris   = RL32(raw + 60);
    hdr->ofs_frames = RL32(raw + 64);
    hdr->ofs_glcmds = RL32(raw + 68);
    hdr->ofs_surf   = RL32(raw + 72);
    hdr->ofs_end    = RL32(raw + 76);

    if (hdr->ident != DKM_IDENT)
        return false;
    if (hdr->version != DKM_VERSION_1 && hdr->version != DKM_VERSION_2)
        return false;

    /* Embedded sequence table exists when header spans 88 bytes before first data block */
    if (raw_len >= DKM_HEADER_SIZE_SEQ &&
        (hdr->ofs_skins == 0 || hdr->ofs_skins >= DKM_HEADER_SIZE_SEQ) &&
        (hdr->ofs_frames == 0 || hdr->ofs_frames >= DKM_HEADER_SIZE_SEQ)) {
        uint32_t nseq = RL32(raw + 80);
        uint32_t oseq = RL32(raw + 84);
        if (nseq > 0 && nseq <= DKM_MAX_SEQUENCES &&
            oseq >= DKM_HEADER_SIZE_SEQ &&
            (uint64_t)oseq + (uint64_t)nseq * DKM_SEQUENCE_SIZE <= raw_len) {
            hdr->num_sequences = nseq;
            hdr->ofs_sequences = oseq;
        }
    }

    return true;
}

static uint32_t dkm_vert_hash(uint32_t xyz_idx, float u, float v)
{
    float un = (u == 0.0f) ? 0.0f : u;
    float vn = (v == 0.0f) ? 0.0f : v;
    uint32_t ub = 0, vb = 0;
    memcpy(&ub, &un, sizeof(ub));
    memcpy(&vb, &vn, sizeof(vb));
    uint32_t h = xyz_idx * 2654435761u;
    h ^= ub * 2246822519u;
    h ^= (h >> 16);
    h ^= vb * 3266489917u;
    h ^= (h >> 13);
    h *= 668265263u;
    h ^= (h >> 16);
    return h;
}

static bool dkm_builder_grow_hash(dkm_mesh_builder_t *b, uint32_t min_cap)
{
    uint32_t new_cap = b->hash_cap ? b->hash_cap * 2u : 128u;
    while (new_cap < min_cap)
        new_cap *= 2u;

    uint32_t *slots = calloc((size_t)new_cap, sizeof(*slots));
    if (!slots)
        return false;

    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < b->num_verts; i++) {
        uint32_t pos = dkm_vert_hash(b->verts[i].xyz_index, b->verts[i].u, b->verts[i].v) & mask;
        while (slots[pos] != 0u)
            pos = (pos + 1u) & mask;
        slots[pos] = i + 1u;
    }

    free(b->hash_slots);
    b->hash_slots = slots;
    b->hash_cap = new_cap;
    return true;
}

static bool dkm_builder_add_vert(dkm_mesh_builder_t *b, uint32_t xyz_idx, float u, float v, uint32_t *out_idx)
{
    uint32_t h = dkm_vert_hash(xyz_idx, u, v);

    /* O(1) open-addressed lookup for identical (xyz, u, v) vertex inside this sub-mesh */
    if (b->hash_cap > 0u) {
        uint32_t mask = b->hash_cap - 1u;
        uint32_t pos = h & mask;
        while (b->hash_slots[pos] != 0u) {
            uint32_t i = b->hash_slots[pos] - 1u;
            if (b->verts[i].xyz_index == xyz_idx &&
                b->verts[i].u == u &&
                b->verts[i].v == v) {
                *out_idx = i;
                return true;
            }
            pos = (pos + 1u) & mask;
        }
    }

    if (b->num_verts >= DKM_MAX_VERTS)
        return false;

    if (b->num_verts == b->cap_verts) {
        uint32_t new_cap = b->cap_verts ? b->cap_verts * 2u : 64u;
        if (new_cap > DKM_MAX_VERTS)
            new_cap = DKM_MAX_VERTS;
        dkm_mesh_vert_key_t *nv = realloc(b->verts, (size_t)new_cap * sizeof(*nv));
        if (!nv)
            return false;
        b->verts = nv;
        b->cap_verts = new_cap;
    }

    /* Maintain load factor <= 0.5 before inserting */
    if (b->hash_cap == 0u || (b->num_verts + 1u) * 2u > b->hash_cap) {
        if (!dkm_builder_grow_hash(b, (b->num_verts + 1u) * 2u))
            return false;
    }

    uint32_t idx = b->num_verts++;
    b->verts[idx].xyz_index = xyz_idx;
    b->verts[idx].u = u;
    b->verts[idx].v = v;

    uint32_t mask = b->hash_cap - 1u;
    uint32_t pos = h & mask;
    while (b->hash_slots[pos] != 0u)
        pos = (pos + 1u) & mask;
    b->hash_slots[pos] = idx + 1u;

    *out_idx = idx;
    return true;
}

static bool dkm_builder_add_tri(dkm_mesh_builder_t *b, uint32_t i0, uint32_t i1, uint32_t i2)
{
    if (b->num_indices / 3u >= DKM_MAX_TRIS)
        return false;

    if (b->num_indices + 3u > b->cap_indices) {
        uint32_t new_cap = b->cap_indices ? b->cap_indices * 2u : 192u;
        if (new_cap > DKM_MAX_TRIS * 3u)
            new_cap = DKM_MAX_TRIS * 3u;
        if (new_cap < b->num_indices + 3u)
            return false;
        uint32_t *ni = realloc(b->indices, (size_t)new_cap * sizeof(*ni));
        if (!ni)
            return false;
        b->indices = ni;
        b->cap_indices = new_cap;
    }

    b->indices[b->num_indices++] = i0;
    b->indices[b->num_indices++] = i1;
    b->indices[b->num_indices++] = i2;
    return true;
}

static dkm_mesh_builder_t *dkm_find_or_add_builder(dkm_mesh_builder_t *builders,
                                                   uint32_t *num_builders,
                                                   int32_t surf_idx,
                                                   int32_t skin_idx)
{
    for (uint32_t i = 0; i < *num_builders; i++) {
        if (builders[i].surf_idx == surf_idx && builders[i].skin_idx == skin_idx)
            return &builders[i];
    }
    if (*num_builders >= DKM_MAX_MESHES)
        return NULL;

    dkm_mesh_builder_t *b = &builders[(*num_builders)++];
    memset(b, 0, sizeof(*b));
    b->surf_idx = surf_idx;
    b->skin_idx = skin_idx;
    return b;
}

static void dkm_free_builders(dkm_mesh_builder_t *builders, uint32_t num_builders)
{
    for (uint32_t i = 0; i < num_builders; i++) {
        free(builders[i].verts);
        free(builders[i].hash_slots);
        free(builders[i].indices);
    }
}

void DKM_FreeBaked(dkm_baked_t *baked)
{
    if (!baked)
        return;

    if (baked->meshes) {
        for (uint32_t i = 0; i < baked->num_meshes; i++) {
            free(baked->meshes[i].tcoords);
            free(baked->meshes[i].indices);
            free(baked->meshes[i].positions);
            free(baked->meshes[i].normals);
        }
        free(baked->meshes);
    }
    free(baked->frame_mins);
    free(baked->frame_maxs);
    free(baked->frame_radius);
    free(baked->sequences);
    memset(baked, 0, sizeof(*baked));
}

int DKM_BakeFromBuffer(const char *model_name,
                       const void *raw_data, size_t raw_len,
                       dkm_baked_t *out)
{
    (void)model_name;
    if (!raw_data || !out)
        return Q_ERR(EINVAL);

    memset(out, 0, sizeof(*out));
    const byte *raw = (const byte *)raw_data;

    dkm_parsed_header_t hdr;
    if (!dkm_parse_header(raw, raw_len, &hdr))
        return Q_ERR_UNKNOWN_FORMAT;

    if (hdr.ofs_end > raw_len)
        return Q_ERR_INVALID_FORMAT;

    if (hdr.num_xyz < 3 || hdr.num_xyz > DKM_MAX_VERTS ||
        hdr.num_frames < 1 || hdr.num_frames > DKM_MAX_FRAMES ||
        hdr.num_skins > DKM_MAX_SKINS ||
        hdr.num_surf > DKM_MAX_SURFACES ||
        hdr.num_tris > DKM_MAX_TRIS) {
        return Q_ERR_INVALID_FORMAT;
    }

    const size_t vert_stride = (hdr.version == DKM_VERSION_2) ? 5u : 4u;
    const size_t min_framesize = 40u + (size_t)hdr.num_xyz * vert_stride;
    if (hdr.framesize < min_framesize)
        return Q_ERR_INVALID_FORMAT;

    if (hdr.num_skins > 0 &&
        (uint64_t)hdr.ofs_skins + (uint64_t)hdr.num_skins * DKM_SKIN_NAME_LEN > raw_len) {
        return Q_ERR_INVALID_FORMAT;
    }
    if ((uint64_t)hdr.ofs_frames + (uint64_t)hdr.num_frames * (uint64_t)hdr.framesize > raw_len)
        return Q_ERR_INVALID_FORMAT;
    if (hdr.num_glcmds > 0 &&
        (uint64_t)hdr.ofs_glcmds + (uint64_t)hdr.num_glcmds * 4u > raw_len) {
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr.num_surf > 0 &&
        (uint64_t)hdr.ofs_surf + (uint64_t)hdr.num_surf * DKM_SURFACE_SIZE > raw_len) {
        return Q_ERR_INVALID_FORMAT;
    }

    /* Parse skins */
    char skins[DKM_MAX_SKINS][MAX_QPATH];
    memset(skins, 0, sizeof(skins));
    for (uint32_t s = 0; s < hdr.num_skins; s++) {
        const char *src = (const char *)(raw + hdr.ofs_skins + (size_t)s * DKM_SKIN_NAME_LEN);
        size_t slen = Q_strnlen(src, DKM_SKIN_NAME_LEN);
        if (slen >= MAX_QPATH)
            slen = MAX_QPATH - 1;
        memcpy(skins[s], src, slen);
        skins[s][slen] = '\0';
        for (size_t c = 0; c < slen; c++) {
            if (skins[s][c] == '\\')
                skins[s][c] = '/';
        }
    }

    /* Parse surfaces */
    dkm_parsed_surface_t surfs[DKM_MAX_SURFACES];
    memset(surfs, 0, sizeof(surfs));
    for (uint32_t s = 0; s < hdr.num_surf; s++) {
        const byte *sp = raw + hdr.ofs_surf + (size_t)s * DKM_SURFACE_SIZE;
        size_t nlen = Q_strnlen((const char *)sp, DKM_SURFACE_NAME_LEN);
        memcpy(surfs[s].name, sp, nlen);
        surfs[s].name[nlen] = '\0';
        surfs[s].flags        = RL32(sp + 32);
        surfs[s].skinindex    = (int32_t)RL32(sp + 36);
        surfs[s].skinwidth    = (int32_t)RL32(sp + 40);
        surfs[s].skinheight   = (int32_t)RL32(sp + 44);
        surfs[s].num_uvframes = (int32_t)RL32(sp + 48);
        surfs[s].hidden       = dkm_surface_is_hidden(surfs[s].name, surfs[s].flags);
    }

    /* Build per-(surface, skin) triangle sub-meshes */
    dkm_mesh_builder_t builders[DKM_MAX_MESHES];
    uint32_t num_builders = 0;

    if (hdr.num_glcmds > 0) {
        const byte *cmd_base = raw + hdr.ofs_glcmds;
        size_t cmd_pos = 0;
        const size_t cmd_count = hdr.num_glcmds;

        while (cmd_pos < cmd_count) {
            int32_t count = (int32_t)RL32(cmd_base + cmd_pos * 4u);
            cmd_pos++;
            if (count == 0)
                break;

            bool is_fan = (count < 0);
            uint32_t nverts = is_fan ? (uint32_t)(-(int64_t)count) : (uint32_t)count;
            if (nverts < 3 || nverts > 4096u || cmd_pos + 2u + (size_t)nverts * 3u > cmd_count) {
                dkm_free_builders(builders, num_builders);
                return Q_ERR_INVALID_FORMAT;
            }

            int32_t skin_idx = (int32_t)RL32(cmd_base + (cmd_pos + 0) * 4u);
            int32_t surf_idx = (int32_t)RL32(cmd_base + (cmd_pos + 1) * 4u);
            cmd_pos += 2u;

            bool skip_surf = false;
            if (surf_idx >= 0 && (uint32_t)surf_idx < hdr.num_surf && surfs[surf_idx].hidden)
                skip_surf = true;

            if (skip_surf) {
                cmd_pos += (size_t)nverts * 3u;
                continue;
            }

            if (skin_idx < 0 || (uint32_t)skin_idx >= hdr.num_skins) {
                if (surf_idx >= 0 && (uint32_t)surf_idx < hdr.num_surf &&
                    surfs[surf_idx].skinindex >= 0 &&
                    (uint32_t)surfs[surf_idx].skinindex < hdr.num_skins) {
                    skin_idx = surfs[surf_idx].skinindex;
                } else {
                    skin_idx = 0;
                }
            }

            dkm_mesh_builder_t *b = dkm_find_or_add_builder(builders, &num_builders, surf_idx, skin_idx);
            if (!b) {
                dkm_free_builders(builders, num_builders);
                return Q_ERR_INVALID_FORMAT;
            }

            uint32_t run_indices[4096];
            for (uint32_t v = 0; v < nverts; v++) {
                uint32_t xyz_idx = RL32(cmd_base + (cmd_pos + 0) * 4u);
                float u = LongToFloat(RL32(cmd_base + (cmd_pos + 1) * 4u));
                float t = LongToFloat(RL32(cmd_base + (cmd_pos + 2) * 4u));
                cmd_pos += 3u;

                if (xyz_idx >= hdr.num_xyz) {
                    dkm_free_builders(builders, num_builders);
                    return Q_ERR_INVALID_FORMAT;
                }
                if (!dkm_builder_add_vert(b, xyz_idx, u, t, &run_indices[v])) {
                    dkm_free_builders(builders, num_builders);
                    return Q_ERR(ENOMEM);
                }
            }

            if (is_fan) {
                for (uint32_t k = 1; k + 1u < nverts; k++) {
                    if (!dkm_builder_add_tri(b, run_indices[0], run_indices[k], run_indices[k + 1u])) {
                        dkm_free_builders(builders, num_builders);
                        return Q_ERR(ENOMEM);
                    }
                }
            } else {
                for (uint32_t k = 0; k + 2u < nverts; k++) {
                    bool ok;
                    if ((k & 1u) == 0u)
                        ok = dkm_builder_add_tri(b, run_indices[k], run_indices[k + 1u], run_indices[k + 2u]);
                    else
                        ok = dkm_builder_add_tri(b, run_indices[k], run_indices[k + 2u], run_indices[k + 1u]);
                    if (!ok) {
                        dkm_free_builders(builders, num_builders);
                        return Q_ERR(ENOMEM);
                    }
                }
            }
        }
    } else if (hdr.num_tris > 0 && hdr.num_st > 0) {
        /* Fallback path when a DKM omits glcmds and stores only ofs_tris + ofs_st */
        if ((uint64_t)hdr.ofs_tris + (uint64_t)hdr.num_tris * DKM_TRIANGLE_SIZE > raw_len ||
            (uint64_t)hdr.ofs_st + (uint64_t)hdr.num_st * 4u > raw_len) {
            return Q_ERR_INVALID_FORMAT;
        }
        const byte *tri_base = raw + hdr.ofs_tris;
        const byte *st_base = raw + hdr.ofs_st;
        for (uint32_t t = 0; t < hdr.num_tris; t++) {
            const byte *tp = tri_base + (size_t)t * DKM_TRIANGLE_SIZE;
            int32_t surf_idx = (int16_t)RL16(tp + 0);
            if (surf_idx >= 0 && (uint32_t)surf_idx < hdr.num_surf && surfs[surf_idx].hidden)
                continue;
            int32_t skin_idx = 0;
            float inv_w = 1.0f / 256.0f;
            float inv_h = 1.0f / 256.0f;
            if (surf_idx >= 0 && (uint32_t)surf_idx < hdr.num_surf) {
                skin_idx = surfs[surf_idx].skinindex;
                if (surfs[surf_idx].skinwidth > 0)
                    inv_w = 1.0f / (float)surfs[surf_idx].skinwidth;
                if (surfs[surf_idx].skinheight > 0)
                    inv_h = 1.0f / (float)surfs[surf_idx].skinheight;
            }
            if (skin_idx < 0 || (uint32_t)skin_idx >= hdr.num_skins)
                skin_idx = 0;
            dkm_mesh_builder_t *b = dkm_find_or_add_builder(builders, &num_builders, surf_idx, skin_idx);
            if (!b) {
                dkm_free_builders(builders, num_builders);
                return Q_ERR_INVALID_FORMAT;
            }
            uint32_t tri_idx[3];
            for (int c = 0; c < 3; c++) {
                uint16_t xyz = RL16(tp + 4 + c * 2);
                uint16_t st  = RL16(tp + 10 + c * 2);
                if (xyz >= hdr.num_xyz || st >= hdr.num_st) {
                    dkm_free_builders(builders, num_builders);
                    return Q_ERR_INVALID_FORMAT;
                }
                int16_t s_coord = (int16_t)RL16(st_base + (size_t)st * 4u + 0);
                int16_t t_coord = (int16_t)RL16(st_base + (size_t)st * 4u + 2);
                if (!dkm_builder_add_vert(b, xyz, (float)s_coord * inv_w, (float)t_coord * inv_h, &tri_idx[c])) {
                    dkm_free_builders(builders, num_builders);
                    return Q_ERR(ENOMEM);
                }
            }
            if (!dkm_builder_add_tri(b, tri_idx[0], tri_idx[1], tri_idx[2])) {
                dkm_free_builders(builders, num_builders);
                return Q_ERR(ENOMEM);
            }
        }
    }

    /* Count non-empty sub-meshes */
    uint32_t valid_meshes = 0;
    for (uint32_t i = 0; i < num_builders; i++) {
        if (builders[i].num_verts > 0 && builders[i].num_indices >= 3)
            valid_meshes++;
    }
    if (valid_meshes == 0) {
        dkm_free_builders(builders, num_builders);
        return Q_ERR_INVALID_FORMAT;
    }

    out->version = hdr.version;
    out->num_frames = hdr.num_frames;
    out->num_meshes = valid_meshes;
    out->frame_mins = calloc(hdr.num_frames, sizeof(vec3_t));
    out->frame_maxs = calloc(hdr.num_frames, sizeof(vec3_t));
    out->frame_radius = calloc(hdr.num_frames, sizeof(float));
    out->meshes = calloc(valid_meshes, sizeof(dkm_baked_mesh_t));
    if (!out->frame_mins || !out->frame_maxs || !out->frame_radius || !out->meshes) {
        dkm_free_builders(builders, num_builders);
        DKM_FreeBaked(out);
        return Q_ERR(ENOMEM);
    }

    if (hdr.num_sequences > 0) {
        out->sequences = calloc(hdr.num_sequences, sizeof(dkm_sequence_t));
        if (!out->sequences) {
            dkm_free_builders(builders, num_builders);
            DKM_FreeBaked(out);
            return Q_ERR(ENOMEM);
        }
        out->num_sequences = hdr.num_sequences;
        for (uint32_t s = 0; s < hdr.num_sequences; s++) {
            const byte *sp = raw + hdr.ofs_sequences + (size_t)s * DKM_SEQUENCE_SIZE;
            size_t nlen = Q_strnlen((const char *)sp, DKM_SEQUENCE_NAME_LEN);
            memcpy(out->sequences[s].name, sp, nlen);
            out->sequences[s].name[nlen] = '\0';
            out->sequences[s].first_frame = (int32_t)RL32(sp + 16);
            out->sequences[s].last_frame  = (int32_t)RL32(sp + 20);
        }
    }

    /* Decode all raw frame vertices once into temporary [num_xyz] scratch per frame */
    vec3_t *frame_xyz = malloc((size_t)hdr.num_xyz * sizeof(vec3_t));
    vec3_t *frame_nrm = malloc((size_t)hdr.num_xyz * sizeof(vec3_t));
    if (!frame_xyz || !frame_nrm) {
        free(frame_xyz);
        free(frame_nrm);
        dkm_free_builders(builders, num_builders);
        DKM_FreeBaked(out);
        return Q_ERR(ENOMEM);
    }

    /* Allocate baked mesh buffers */
    uint32_t mesh_out_idx = 0;
    uint32_t builder_map[DKM_MAX_MESHES];
    static const uint64_t DKM_MAX_MODEL_VERTEX_BYTES = 128ULL * 1024ULL * 1024ULL;
    uint64_t total_vbuf_bytes = 0;

    for (uint32_t i = 0; i < num_builders; i++) {
        dkm_mesh_builder_t *b = &builders[i];
        if (b->num_verts == 0 || b->num_indices < 3)
            continue;

        uint64_t total_verts64 = (uint64_t)hdr.num_frames * (uint64_t)b->num_verts;
        uint64_t mesh_bytes = total_verts64 * (uint64_t)(sizeof(vec3_t) * 2u);
        if (total_verts64 > (uint64_t)(SIZE_MAX / sizeof(vec3_t)) ||
            mesh_bytes > DKM_MAX_MODEL_VERTEX_BYTES ||
            total_vbuf_bytes > DKM_MAX_MODEL_VERTEX_BYTES - mesh_bytes) {
            free(frame_xyz);
            free(frame_nrm);
            dkm_free_builders(builders, num_builders);
            DKM_FreeBaked(out);
            return Q_ERR_INVALID_FORMAT;
        }
        total_vbuf_bytes += mesh_bytes;

        builder_map[mesh_out_idx] = i;
        dkm_baked_mesh_t *dm = &out->meshes[mesh_out_idx++];

        if (b->surf_idx >= 0 && (uint32_t)b->surf_idx < hdr.num_surf) {
            Q_strlcpy(dm->name, surfs[b->surf_idx].name, sizeof(dm->name));
            dm->flags = surfs[b->surf_idx].flags;
        } else {
            Q_snprintf(dm->name, sizeof(dm->name), "surf_%u", mesh_out_idx);
        }

        dm->num_verts = b->num_verts;
        dm->num_tris = b->num_indices / 3u;

        /* Put the surface's selected skin at slot 0, then remaining skins for skinnum overrides */
        if (hdr.num_skins > 0) {
            uint32_t primary = (b->skin_idx >= 0 && (uint32_t)b->skin_idx < hdr.num_skins)
                                   ? (uint32_t)b->skin_idx : 0u;
            Q_strlcpy(dm->skin_names[0], skins[primary], sizeof(dm->skin_names[0]));
            dm->num_skins = 1;
            for (uint32_t s = 0; s < hdr.num_skins && dm->num_skins < DKM_MAX_SKINS; s++) {
                if (s == primary)
                    continue;
                Q_strlcpy(dm->skin_names[dm->num_skins], skins[s], sizeof(dm->skin_names[0]));
                dm->num_skins++;
            }
        }

        size_t total_verts = (size_t)hdr.num_frames * (size_t)dm->num_verts;
        dm->tcoords   = malloc((size_t)dm->num_verts * sizeof(vec2_t));
        dm->indices   = malloc((size_t)b->num_indices * sizeof(uint32_t));
        dm->positions = malloc(total_verts * sizeof(vec3_t));
        dm->normals   = malloc(total_verts * sizeof(vec3_t));
        if (!dm->tcoords || !dm->indices || !dm->positions || !dm->normals) {
            free(frame_xyz);
            free(frame_nrm);
            dkm_free_builders(builders, num_builders);
            DKM_FreeBaked(out);
            return Q_ERR(ENOMEM);
        }

        for (uint32_t v = 0; v < dm->num_verts; v++) {
            dm->tcoords[v][0] = b->verts[v].u;
            dm->tcoords[v][1] = b->verts[v].v;
        }
        memcpy(dm->indices, b->indices, (size_t)b->num_indices * sizeof(uint32_t));
    }

    /* Bake every animation frame at full precision */
    for (uint32_t f = 0; f < hdr.num_frames; f++) {
        const byte *fp = raw + hdr.ofs_frames + (size_t)f * (size_t)hdr.framesize;
        vec3_t fscale, ftrans;
        fscale[0] = LongToFloat(RL32(fp + 0));
        fscale[1] = LongToFloat(RL32(fp + 4));
        fscale[2] = LongToFloat(RL32(fp + 8));
        ftrans[0] = LongToFloat(RL32(fp + 12));
        ftrans[1] = LongToFloat(RL32(fp + 16));
        ftrans[2] = LongToFloat(RL32(fp + 20));

        const byte *vp = fp + 40;
        vec3_t mins, maxs;
        ClearBounds(mins, maxs);

        for (uint32_t v = 0; v < hdr.num_xyz; v++) {
            float vx, vy, vz;
            uint8_t nidx;
            if (hdr.version == DKM_VERSION_1) {
                vx = (float)vp[0];
                vy = (float)vp[1];
                vz = (float)vp[2];
                nidx = vp[3];
                vp += 4;
            } else {
                uint32_t packed = RL32(vp);
                vx = (float)((packed & 0xFFE00000u) >> 21);
                vy = (float)((packed & 0x001FF800u) >> 11);
                vz = (float)(packed & 0x000007FFu);
                nidx = vp[4];
                vp += 5;
            }

            frame_xyz[v][0] = vx * fscale[0] + ftrans[0];
            frame_xyz[v][1] = vy * fscale[1] + ftrans[1];
            frame_xyz[v][2] = vz * fscale[2] + ftrans[2];
            AddPointToBounds(frame_xyz[v], mins, maxs);

            if (nidx < NUMVERTEXNORMALS) {
                VectorCopy(bytedirs[nidx], frame_nrm[v]);
            } else {
                VectorSet(frame_nrm[v], 0.0f, 0.0f, 1.0f);
            }
        }

        VectorCopy(mins, out->frame_mins[f]);
        VectorCopy(maxs, out->frame_maxs[f]);
        out->frame_radius[f] = RadiusFromBounds(mins, maxs);

        for (uint32_t m = 0; m < out->num_meshes; m++) {
            const dkm_mesh_builder_t *b = &builders[builder_map[m]];
            dkm_baked_mesh_t *dm = &out->meshes[m];
            size_t base = (size_t)f * (size_t)dm->num_verts;
            for (uint32_t v = 0; v < dm->num_verts; v++) {
                uint32_t src_v = b->verts[v].xyz_index;
                VectorCopy(frame_xyz[src_v], dm->positions[base + v]);
                VectorCopy(frame_nrm[src_v], dm->normals[base + v]);
            }
        }
    }

    free(frame_xyz);
    free(frame_nrm);
    dkm_free_builders(builders, num_builders);
    return Q_ERR_SUCCESS;
}

bool DKM_FindSequenceInBuffer(const void *raw_data, size_t raw_len,
                              const char *prefix,
                              int *out_first, int *out_last)
{
    if (!raw_data || !prefix || !prefix[0] || !out_first || !out_last)
        return false;

    const byte *raw = (const byte *)raw_data;
    dkm_parsed_header_t hdr;
    if (!dkm_parse_header(raw, raw_len, &hdr))
        return false;

    size_t plen = strlen(prefix);

    /* Pass 1: check embedded sequence table for exact match, then prefix match */
    if (hdr.num_sequences > 0) {
        for (int pass = 0; pass < 2; pass++) {
            for (uint32_t s = 0; s < hdr.num_sequences; s++) {
                const byte *sp = raw + hdr.ofs_sequences + (size_t)s * DKM_SEQUENCE_SIZE;
                char name[DKM_SEQUENCE_NAME_LEN + 1];
                size_t nlen = Q_strnlen((const char *)sp, DKM_SEQUENCE_NAME_LEN);
                memcpy(name, sp, nlen);
                name[nlen] = '\0';
                bool hit = (pass == 0) ? (Q_stricmp(name, prefix) == 0)
                                       : (Q_strncasecmp(name, prefix, plen) == 0);
                if (hit) {
                    int first = (int)(int32_t)RL32(sp + 16);
                    int last  = (int)(int32_t)RL32(sp + 20);
                    if (first >= 0 && last >= first && (uint32_t)last < hdr.num_frames) {
                        *out_first = first;
                        *out_last = last;
                        return true;
                    }
                }
            }
        }
    }

    /* Pass 2: scan frame names for matching prefix */
    if ((uint64_t)hdr.ofs_frames + (uint64_t)hdr.num_frames * (uint64_t)hdr.framesize > raw_len ||
        hdr.framesize < 40u) {
        return false;
    }

    int first = -1, last = -1;
    for (uint32_t f = 0; f < hdr.num_frames; f++) {
        char fname[17];
        memcpy(fname, raw + hdr.ofs_frames + (size_t)f * (size_t)hdr.framesize + 24, 16);
        fname[16] = '\0';
        if (!Q_strncasecmp(fname, prefix, plen)) {
            if (first < 0)
                first = (int)f;
            last = (int)f;
        } else if (first >= 0) {
            break;
        }
    }

    if (first >= 0) {
        *out_first = first;
        *out_last = last;
        return true;
    }
    return false;
}

#ifndef FNTECH2_DKM_NO_VFS
void DKM_ResolveSkinPath(const char *model_path, const char *raw_skin,
                         char *out_path, size_t out_size)
{
    if (!out_path || out_size == 0)
        return;
    out_path[0] = '\0';
    if (!raw_skin || !raw_skin[0])
        return;

    char norm[MAX_QPATH];
    Q_strlcpy(norm, raw_skin, sizeof(norm));
    for (char *p = norm; *p; p++) {
        if (*p == '\\')
            *p = '/';
    }
    const char *skin = norm;
    while (*skin == '/')
        skin++;

    /* 1. Try exact path */
    if (FS_FileExists(skin)) {
        Q_strlcpy(out_path, skin, out_size);
        return;
    }

    /* 2. Strip extension and try Daikatana skin extensions (.wal, .tga, .bmp, .pcx, .png) */
    static const char *const exts[] = { ".wal", ".tga", ".bmp", ".pcx", ".png" };
    char stem[MAX_QPATH];
    COM_StripExtension(stem, skin, sizeof(stem));

    for (size_t i = 0; i < q_countof(exts); i++) {
        char cand[MAX_QPATH];
        if (Q_concat(cand, sizeof(cand), stem, exts[i]) < sizeof(cand) && FS_FileExists(cand)) {
            Q_strlcpy(out_path, cand, out_size);
            return;
        }
    }

    /* 3. Try skins/<basename>.<ext> and <model_dir>/<basename>.<ext> */
    const char *base = strrchr(stem, '/');
    const char *leaf = base ? (base + 1) : stem;
    for (size_t i = 0; i < q_countof(exts); i++) {
        char cand[MAX_QPATH];
        if (Q_concat(cand, sizeof(cand), "skins/", leaf, exts[i]) < sizeof(cand) && FS_FileExists(cand)) {
            Q_strlcpy(out_path, cand, out_size);
            return;
        }
    }

    if (model_path && model_path[0]) {
        char dir[MAX_QPATH];
        Q_strlcpy(dir, model_path, sizeof(dir));
        char *slash = strrchr(dir, '/');
        if (slash) {
            slash[1] = '\0';
            for (size_t i = 0; i < q_countof(exts); i++) {
                char cand[MAX_QPATH];
                if (Q_concat(cand, sizeof(cand), dir, leaf, exts[i]) < sizeof(cand) && FS_FileExists(cand)) {
                    Q_strlcpy(out_path, cand, out_size);
                    return;
                }
            }
        }
    }

    Q_strlcpy(out_path, skin, out_size);
}

int DKM_LoadBaked(const char *model_path, const void *raw_data, size_t raw_len,
                  dkm_baked_t *out)
{
    int ret = DKM_BakeFromBuffer(model_path, raw_data, raw_len, out);
    if (ret < 0)
        return ret;

    for (uint32_t m = 0; m < out->num_meshes; m++) {
        dkm_baked_mesh_t *dm = &out->meshes[m];
        for (uint32_t s = 0; s < dm->num_skins; s++) {
            char resolved[MAX_QPATH];
            DKM_ResolveSkinPath(model_path, dm->skin_names[s], resolved, sizeof(resolved));
            if (resolved[0])
                Q_strlcpy(dm->skin_names[s], resolved, sizeof(dm->skin_names[s]));
        }
    }

    return Q_ERR_SUCCESS;
}
#endif
