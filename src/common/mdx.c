/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime MDX (IDPX v4) multi-subobject model baker
and per-subobject bounding-box loader.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "shared/shared.h"
#include "common/error.h"
#include "format/mdx.h"

void Com_SetLastError(const char *msg);
size_t FS_NormalizePathBuffer(char *out, const char *in, size_t size);

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint16_t    xyz_index;
    uint32_t    s_bits;
    uint32_t    t_bits;
} mdx_vert_key_t;

typedef struct {
    mdx_vert_key_t  *keys;
    uint32_t        num_verts;
    uint32_t        cap_verts;

    uint16_t        *indices;
    uint32_t        num_indices;
    uint32_t        cap_indices;

    uint32_t        *hash_table;
    uint32_t        hash_cap;
} mdx_subobj_builder_t;

static uint32_t mdx_read_u32(const byte *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return LittleLong(v);
}

static float mdx_read_f32(const byte *p)
{
    return LongToFloat(mdx_read_u32(p));
}

static bool mdx_parse_header(const void *rawdata, size_t length, dmdxheader_t *hdr)
{
    if (!rawdata || !hdr || length < sizeof(*hdr)) {
        return false;
    }

    const byte *src = (const byte *)rawdata;
    uint32_t *dst = (uint32_t *)hdr;
    const size_t words = sizeof(*hdr) / sizeof(uint32_t);
    for (size_t i = 0; i < words; i++) {
        dst[i] = mdx_read_u32(src + i * 4u);
    }
    return true;
}

static int mdx_validate_header(const dmdxheader_t *hdr, size_t length)
{
    if (hdr->ident != MDX_IDENT || hdr->version != MDX_VERSION) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    if (hdr->num_frames < 1u || hdr->num_frames > MDX_MAX_FRAMES) {
        Com_SetLastError("MDX invalid frame count");
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr->num_xyz < 3u || hdr->num_xyz > MDX_MAX_VERTS) {
        Com_SetLastError("MDX invalid vertex count");
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr->num_tris > MDX_MAX_TRIS) {
        Com_SetLastError("MDX too many triangles");
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr->num_skins > MDX_MAX_SKINS) {
        Com_SetLastError("MDX too many skins");
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr->num_subobjects < 1u || hdr->num_subobjects > MDX_MAX_SUBOBJECTS) {
        Com_SetLastError("MDX invalid subobject count");
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr->num_glcmds > MDX_MAX_GLCMDS) {
        Com_SetLastError("MDX too many glcmds");
        return Q_ERR_INVALID_FORMAT;
    }

    const uint64_t min_framesize = (uint64_t)MDX_FRAME_HEADER_SIZE +
                                   (uint64_t)hdr->num_xyz * sizeof(dmdxtrivertx_t);
    if ((uint64_t)hdr->framesize < min_framesize || hdr->framesize > 65536u) {
        Com_SetLastError("MDX invalid framesize");
        return Q_ERR_INVALID_FORMAT;
    }

    if ((uint64_t)hdr->ofs_frames + (uint64_t)hdr->num_frames * (uint64_t)hdr->framesize > (uint64_t)length) {
        Com_SetLastError("MDX frames exceed file length");
        return Q_ERR_INVALID_FORMAT;
    }
    if (hdr->num_skins > 0u &&
        (uint64_t)hdr->ofs_skins + (uint64_t)hdr->num_skins * (uint64_t)MDX_MAX_SKINNAME > (uint64_t)length) {
        Com_SetLastError("MDX skins exceed file length");
        return Q_ERR_INVALID_FORMAT;
    }
    if ((uint64_t)hdr->ofs_glcmds + (uint64_t)hdr->num_glcmds * 4ull > (uint64_t)length) {
        Com_SetLastError("MDX glcmds exceed file length");
        return Q_ERR_INVALID_FORMAT;
    }
    return Q_ERR_SUCCESS;
}

static uint32_t mdx_hash_vert_key(const mdx_vert_key_t *k)
{
    uint64_t h = (uint64_t)k->xyz_index;
    h ^= ((uint64_t)k->s_bits << 16) ^ ((uint64_t)k->t_bits << 32);
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return (uint32_t)h;
}

static bool mdx_builder_rehash(mdx_subobj_builder_t *b, uint32_t new_cap)
{
    uint32_t *table = (uint32_t *)malloc((size_t)new_cap * sizeof(uint32_t));
    if (!table) {
        return false;
    }
    memset(table, 0xFF, (size_t)new_cap * sizeof(uint32_t));
    uint32_t mask = new_cap - 1u;

    for (uint32_t i = 0; i < b->num_verts; i++) {
        uint32_t slot = mdx_hash_vert_key(&b->keys[i]) & mask;
        while (table[slot] != UINT32_MAX) {
            slot = (slot + 1u) & mask;
        }
        table[slot] = i;
    }

    free(b->hash_table);
    b->hash_table = table;
    b->hash_cap = new_cap;
    return true;
}

static bool mdx_builder_add_vert(mdx_subobj_builder_t *b, uint16_t xyz_index,
                                 uint32_t s_bits, uint32_t t_bits,
                                 uint16_t *out_vert_idx)
{
    mdx_vert_key_t key = { xyz_index, s_bits, t_bits };

    if (!b->hash_table) {
        if (!mdx_builder_rehash(b, 64u)) {
            return false;
        }
    } else if ((b->num_verts + 1u) * 2u > b->hash_cap) {
        if (b->hash_cap >= (1u << 20)) {
            return false;
        }
        if (!mdx_builder_rehash(b, b->hash_cap << 1)) {
            return false;
        }
    }

    uint32_t mask = b->hash_cap - 1u;
    uint32_t slot = mdx_hash_vert_key(&key) & mask;
    while (b->hash_table[slot] != UINT32_MAX) {
        uint32_t existing = b->hash_table[slot];
        const mdx_vert_key_t *ek = &b->keys[existing];
        if (ek->xyz_index == key.xyz_index &&
            ek->s_bits == key.s_bits &&
            ek->t_bits == key.t_bits) {
            *out_vert_idx = (uint16_t)existing;
            return true;
        }
        slot = (slot + 1u) & mask;
    }

    if (b->num_verts >= UINT16_MAX) {
        return false;
    }
    if (b->num_verts >= b->cap_verts) {
        uint32_t next_cap = b->cap_verts ? b->cap_verts * 2u : 64u;
        if (next_cap > UINT16_MAX) {
            next_cap = UINT16_MAX;
        }
        mdx_vert_key_t *nk = (mdx_vert_key_t *)realloc(b->keys, (size_t)next_cap * sizeof(*nk));
        if (!nk) {
            return false;
        }
        b->keys = nk;
        b->cap_verts = next_cap;
    }

    uint32_t idx = b->num_verts++;
    b->keys[idx] = key;
    b->hash_table[slot] = idx;
    *out_vert_idx = (uint16_t)idx;
    return true;
}

static bool mdx_builder_add_tri(mdx_subobj_builder_t *b, uint16_t i0, uint16_t i1, uint16_t i2)
{
    if (b->num_indices > MDX_MAX_TRIS * 3u - 3u) {
        return false;
    }
    if (b->num_indices + 3u > b->cap_indices) {
        uint32_t next_cap = b->cap_indices ? b->cap_indices * 2u : 192u;
        while (next_cap < b->num_indices + 3u) {
            next_cap *= 2u;
        }
        uint16_t *ni = (uint16_t *)realloc(b->indices, (size_t)next_cap * sizeof(*ni));
        if (!ni) {
            return false;
        }
        b->indices = ni;
        b->cap_indices = next_cap;
    }
    b->indices[b->num_indices++] = i0;
    b->indices[b->num_indices++] = i1;
    b->indices[b->num_indices++] = i2;
    return true;
}

static void mdx_builder_free(mdx_subobj_builder_t *b)
{
    free(b->keys);
    free(b->indices);
    free(b->hash_table);
    memset(b, 0, sizeof(*b));
}

int MDX_BakeFromBuffer(const char *model_name,
                       const void *rawdata, size_t length,
                       mdx_baked_t *out)
{
    (void)model_name;

    if (!out) {
        return Q_ERR_INVALID_PATH;
    }
    memset(out, 0, sizeof(*out));

    if (!rawdata || length < sizeof(dmdxheader_t)) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    dmdxheader_t hdr;
    if (!mdx_parse_header(rawdata, length, &hdr)) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    int ret = mdx_validate_header(&hdr, length);
    if (ret < 0) {
        return ret;
    }

    mdx_subobj_builder_t builders[MDX_MAX_SUBOBJECTS];
    memset(builders, 0, sizeof(builders));

    const byte *raw = (const byte *)rawdata;
    const byte *gl_base = raw + hdr.ofs_glcmds;
    uint32_t pos = 0;
    uint32_t total_tris = 0;
    uint16_t *cmd_verts = NULL;
    uint32_t cmd_verts_cap = 0;

    while (pos < hdr.num_glcmds) {
        int32_t count = (int32_t)mdx_read_u32(gl_base + (size_t)pos * 4u);
        pos++;
        if (count == 0) {
            break;
        }
        if (pos >= hdr.num_glcmds) {
            Com_SetLastError("MDX truncated glcmd subobject id");
            ret = Q_ERR_INVALID_FORMAT;
            goto fail;
        }

        uint32_t subobj_id = mdx_read_u32(gl_base + (size_t)pos * 4u);
        pos++;

        bool is_fan = (count < 0);
        uint32_t nverts = is_fan ? (uint32_t)(-(int64_t)count) : (uint32_t)count;
        if (nverts < 3u || nverts > MDX_MAX_VERTS) {
            Com_SetLastError("MDX invalid glcmd vertex count");
            ret = Q_ERR_INVALID_FORMAT;
            goto fail;
        }
        if ((uint64_t)pos + (uint64_t)nverts * 3ull > (uint64_t)hdr.num_glcmds) {
            Com_SetLastError("MDX glcmd vertex data overrun");
            ret = Q_ERR_INVALID_FORMAT;
            goto fail;
        }
        if (subobj_id >= hdr.num_subobjects) {
            Com_SetLastError("MDX glcmd subobject id out of range");
            ret = Q_ERR_INVALID_FORMAT;
            goto fail;
        }

        if (nverts > cmd_verts_cap) {
            uint16_t *nv = (uint16_t *)realloc(cmd_verts, (size_t)nverts * sizeof(*nv));
            if (!nv) {
                ret = Q_ERR(ENOMEM);
                goto fail;
            }
            cmd_verts = nv;
            cmd_verts_cap = nverts;
        }

        mdx_subobj_builder_t *b = &builders[subobj_id];
        for (uint32_t i = 0; i < nverts; i++) {
            uint32_t s_bits = mdx_read_u32(gl_base + ((size_t)pos + 0u) * 4u);
            uint32_t t_bits = mdx_read_u32(gl_base + ((size_t)pos + 1u) * 4u);
            uint32_t v_idx = mdx_read_u32(gl_base + ((size_t)pos + 2u) * 4u);
            pos += 3u;

            if (v_idx >= hdr.num_xyz) {
                Com_SetLastError("MDX glcmd vertex index out of range");
                ret = Q_ERR_INVALID_FORMAT;
                goto fail;
            }

            if (!mdx_builder_add_vert(b, (uint16_t)v_idx, s_bits, t_bits, &cmd_verts[i])) {
                ret = Q_ERR(ENOMEM);
                goto fail;
            }
        }

        if (!is_fan) {
            // Triangle strip: (0,1,2), then alternate (j-1,j-2,j) and (j-2,j-1,j)
            for (uint32_t j = 2; j < nverts; j++) {
                uint16_t i0, i1, i2;
                if (j & 1u) {
                    i0 = cmd_verts[j - 1u];
                    i1 = cmd_verts[j - 2u];
                    i2 = cmd_verts[j];
                } else {
                    i0 = cmd_verts[j - 2u];
                    i1 = cmd_verts[j - 1u];
                    i2 = cmd_verts[j];
                }
                if (!mdx_builder_add_tri(b, i0, i1, i2)) {
                    Com_SetLastError("MDX triangle limit exceeded");
                    ret = Q_ERR_INVALID_FORMAT;
                    goto fail;
                }
                total_tris++;
            }
        } else {
            // Triangle fan: (0, j-1, j)
            for (uint32_t j = 2; j < nverts; j++) {
                if (!mdx_builder_add_tri(b, cmd_verts[0], cmd_verts[j - 1u], cmd_verts[j])) {
                    Com_SetLastError("MDX triangle limit exceeded");
                    ret = Q_ERR_INVALID_FORMAT;
                    goto fail;
                }
                total_tris++;
            }
        }
    }

    free(cmd_verts);
    cmd_verts = NULL;

    if (total_tris == 0u) {
        Com_SetLastError("MDX has no valid triangles");
        ret = Q_ERR_INVALID_FORMAT;
        goto fail;
    }

    out->num_frames = hdr.num_frames;
    out->num_subobjects = hdr.num_subobjects;
    out->num_skins = hdr.num_skins;

    for (uint32_t s = 0; s < hdr.num_skins; s++) {
        const char *src_skin = (const char *)(raw + hdr.ofs_skins + (size_t)s * MDX_MAX_SKINNAME);
        char clean[MDX_MAX_SKINNAME + 1];
        memcpy(clean, src_skin, MDX_MAX_SKINNAME);
        clean[MDX_MAX_SKINNAME] = '\0';
        FS_NormalizePathBuffer(out->skin_names[s], clean, sizeof(out->skin_names[s]));
    }

    out->frames = (mdx_baked_frame_t *)calloc(hdr.num_frames, sizeof(*out->frames));
    out->meshes = (mdx_baked_mesh_t *)calloc(hdr.num_subobjects, sizeof(*out->meshes));
    if (!out->frames || !out->meshes) {
        ret = Q_ERR(ENOMEM);
        goto fail;
    }

    // Populate frame headers and per-frame bounds across all vertices
    for (uint32_t f = 0; f < hdr.num_frames; f++) {
        const byte *fp = raw + hdr.ofs_frames + (size_t)f * hdr.framesize;
        mdx_baked_frame_t *df = &out->frames[f];
        df->scale[0] = mdx_read_f32(fp + 0u);
        df->scale[1] = mdx_read_f32(fp + 4u);
        df->scale[2] = mdx_read_f32(fp + 8u);
        df->translate[0] = mdx_read_f32(fp + 12u);
        df->translate[1] = mdx_read_f32(fp + 16u);
        df->translate[2] = mdx_read_f32(fp + 20u);
        memcpy(df->name, fp + 24u, 15u);
        df->name[15] = '\0';

        const dmdxtrivertx_t *src_verts = (const dmdxtrivertx_t *)(fp + MDX_FRAME_HEADER_SIZE);
        vec3_t vmin = { 255.0f, 255.0f, 255.0f };
        vec3_t vmax = { 0.0f, 0.0f, 0.0f };
        for (uint32_t v = 0; v < hdr.num_xyz; v++) {
            for (int k = 0; k < 3; k++) {
                float val = (float)src_verts[v].v[k];
                if (val < vmin[k]) vmin[k] = val;
                if (val > vmax[k]) vmax[k] = val;
            }
        }
        for (int k = 0; k < 3; k++) {
            df->mins[k] = vmin[k] * df->scale[k] + df->translate[k];
            df->maxs[k] = vmax[k] * df->scale[k] + df->translate[k];
        }
        vec3_t rmins, rmaxs;
        VectorSubtract(df->mins, df->translate, rmins);
        VectorSubtract(df->maxs, df->translate, rmaxs);
        df->radius = RadiusFromBounds(df->mins, df->maxs);
        (void)rmins;
        (void)rmaxs;
    }

    // Build per-subobject meshes
    for (uint32_t m = 0; m < hdr.num_subobjects; m++) {
        const mdx_subobj_builder_t *b = &builders[m];
        mdx_baked_mesh_t *dm = &out->meshes[m];

        if (b->num_indices < 3u || b->num_verts < 3u) {
            // Preserve empty subobject slot so subobject ID == mesh index
            continue;
        }

        dm->num_verts = b->num_verts;
        dm->num_tris = b->num_indices / 3u;
        dm->tcoords = (vec2_t *)calloc(dm->num_verts, sizeof(*dm->tcoords));
        dm->indices = (uint16_t *)malloc((size_t)b->num_indices * sizeof(*dm->indices));
        size_t total_frame_verts = (size_t)hdr.num_frames * (size_t)dm->num_verts;
        dm->frame_verts = (dmdxtrivertx_t *)malloc(total_frame_verts * sizeof(*dm->frame_verts));
        if (!dm->tcoords || !dm->indices || !dm->frame_verts) {
            ret = Q_ERR(ENOMEM);
            goto fail;
        }

        memcpy(dm->indices, b->indices, (size_t)b->num_indices * sizeof(*dm->indices));

        for (uint32_t v = 0; v < dm->num_verts; v++) {
            dm->tcoords[v][0] = LongToFloat(b->keys[v].s_bits);
            dm->tcoords[v][1] = LongToFloat(b->keys[v].t_bits);
        }

        for (uint32_t f = 0; f < hdr.num_frames; f++) {
            const byte *fp = raw + hdr.ofs_frames + (size_t)f * hdr.framesize;
            const dmdxtrivertx_t *src_verts = (const dmdxtrivertx_t *)(fp + MDX_FRAME_HEADER_SIZE);
            dmdxtrivertx_t *dst_verts = &dm->frame_verts[(size_t)f * (size_t)dm->num_verts];
            for (uint32_t v = 0; v < dm->num_verts; v++) {
                dst_verts[v] = src_verts[b->keys[v].xyz_index];
            }
        }
    }

    for (uint32_t m = 0; m < MDX_MAX_SUBOBJECTS; m++) {
        mdx_builder_free(&builders[m]);
    }
    return Q_ERR_SUCCESS;

fail:
    free(cmd_verts);
    for (uint32_t m = 0; m < MDX_MAX_SUBOBJECTS; m++) {
        mdx_builder_free(&builders[m]);
    }
    MDX_FreeBaked(out);
    return ret;
}

void MDX_FreeBaked(mdx_baked_t *baked)
{
    if (!baked) {
        return;
    }
    if (baked->meshes) {
        for (uint32_t m = 0; m < baked->num_subobjects; m++) {
            free(baked->meshes[m].tcoords);
            free(baked->meshes[m].indices);
            free(baked->meshes[m].frame_verts);
        }
        free(baked->meshes);
    }
    free(baked->frames);
    memset(baked, 0, sizeof(*baked));
}

int MDX_LoadObjectBoundsFromBuffer(const void *rawdata, size_t length,
                                   mdx_object_bounds_t *out)
{
    if (!out) {
        return Q_ERR_INVALID_PATH;
    }
    memset(out, 0, sizeof(*out));

    if (!rawdata || length < sizeof(dmdxheader_t)) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    dmdxheader_t hdr;
    if (!mdx_parse_header(rawdata, length, &hdr)) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    if (hdr.ident != MDX_IDENT || hdr.version != MDX_VERSION) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    if (hdr.num_frames < 1u || hdr.num_frames > MDX_MAX_FRAMES ||
        hdr.num_subobjects < 1u || hdr.num_subobjects > MDX_MAX_SUBOBJECTS) {
        Com_SetLastError("MDX invalid object bounds dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    const uint64_t total_boxes = (uint64_t)hdr.num_subobjects * (uint64_t)hdr.num_frames;
    const uint64_t total_bytes = total_boxes * sizeof(mdx_frame_bbox_t);
    if ((uint64_t)hdr.ofs_bbox_frames + total_bytes > (uint64_t)length) {
        Com_SetLastError("MDX bbox frames exceed file length");
        return Q_ERR_INVALID_FORMAT;
    }

    mdx_frame_bbox_t *boxes = (mdx_frame_bbox_t *)malloc((size_t)total_bytes);
    if (!boxes) {
        return Q_ERR(ENOMEM);
    }

    const byte *src = (const byte *)rawdata + hdr.ofs_bbox_frames;
    for (uint64_t i = 0; i < total_boxes; i++) {
        const byte *p = src + (size_t)i * sizeof(mdx_frame_bbox_t);
        boxes[i].mins[0] = mdx_read_f32(p + 0u);
        boxes[i].mins[1] = mdx_read_f32(p + 4u);
        boxes[i].mins[2] = mdx_read_f32(p + 8u);
        boxes[i].maxs[0] = mdx_read_f32(p + 12u);
        boxes[i].maxs[1] = mdx_read_f32(p + 16u);
        boxes[i].maxs[2] = mdx_read_f32(p + 20u);
    }

    out->num_frames = hdr.num_frames;
    out->num_subobjects = hdr.num_subobjects;
    out->bboxes = boxes;
    return Q_ERR_SUCCESS;
}

void MDX_FreeObjectBounds(mdx_object_bounds_t *bounds)
{
    if (!bounds) {
        return;
    }
    free(bounds->bboxes);
    memset(bounds, 0, sizeof(*bounds));
}
