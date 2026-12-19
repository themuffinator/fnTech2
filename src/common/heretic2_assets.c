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
 * Clean-room Heretic II asset parsers and bakers (.m8, .m32, .fm, .fnt, .bk,
 * levelmsg/gamemsg line tables, and CS_MODELS / CS_SOUNDS path decompression).
 */

#include "format/heretic2.h"
#include "common/common.h"
#include "common/error.h"
#include "common/math.h"
#include "common/zone.h"

#include <math.h>
#include <string.h>

static uint32_t h2_read_u32(const byte *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int32_t h2_read_i32(const byte *p)
{
    return (int32_t)h2_read_u32(p);
}

static int16_t h2_read_i16(const byte *p)
{
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static float h2_read_f32(const byte *p)
{
    uint32_t u = h2_read_u32(p);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static void h2_bleed_transparent_rgb(byte *rgba, int w, int h)
{
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            byte *dst = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            if (dst[3] != 0)
                continue;
            unsigned r = 0, g = 0, b = 0, cnt = 0;
            for (int dy = -1; dy <= 1; dy++) {
                int ny = y + dy;
                if (ny < 0 || ny >= h)
                    continue;
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx;
                    if (nx < 0 || nx >= w || (dx == 0 && dy == 0))
                        continue;
                    const byte *nb = rgba + ((size_t)ny * (size_t)w + (size_t)nx) * 4u;
                    if (nb[3] != 0) {
                        r += nb[0];
                        g += nb[1];
                        b += nb[2];
                        cnt++;
                    }
                }
            }
            if (cnt > 0) {
                dst[0] = (byte)(r / cnt);
                dst[1] = (byte)(g / cnt);
                dst[2] = (byte)(b / cnt);
            }
        }
    }
}

int H2_DecodeM8(const void *rawdata, size_t length, bool alpha_key_zero,
                byte **out_rgba, h2_tex_info_t *out_info)
{
    if (!rawdata || !out_rgba || length < H2_M8_HEADER_SIZE)
        return Q_ERR_FILE_TOO_SMALL;

    *out_rgba = NULL;
    const byte *buf = (const byte *)rawdata;

    int32_t version = h2_read_i32(buf + 0);
    if (version != H2_M8_VERSION) {
        Com_SetLastError("Invalid .m8 version");
        return Q_ERR_INVALID_FORMAT;
    }

    uint32_t w = h2_read_u32(buf + 36);
    uint32_t h = h2_read_u32(buf + 100);
    uint32_t ofs0 = h2_read_u32(buf + 164);
    if (w < 1u || h < 1u || w > H2_MAX_TEXTURE_DIM || h > H2_MAX_TEXTURE_DIM) {
        Com_SetLastError("Invalid .m8 dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    uint64_t npixels = (uint64_t)w * (uint64_t)h;
    if (ofs0 < H2_M8_HEADER_SIZE || (uint64_t)ofs0 > length || npixels > length - (uint64_t)ofs0) {
        Com_SetLastError("Truncated .m8 pixel data");
        return Q_ERR_INVALID_FORMAT;
    }

    const byte *palette = buf + 260;
    uint32_t flags = h2_read_u32(buf + 1028);
    uint32_t contents = h2_read_u32(buf + 1032);
    uint32_t value = h2_read_u32(buf + 1036);

    bool use_alpha_zero = alpha_key_zero || ((flags & H2_SURF_ALPHA_TEXTURE) != 0u);
    byte *rgba = Z_Malloc((size_t)npixels * 4u);
    const byte *src = buf + ofs0;
    bool has_alpha = false;

    for (uint64_t i = 0; i < npixels; i++) {
        byte idx = src[i];
        byte *dst = rgba + i * 4u;
        if (use_alpha_zero && idx == 0) {
            dst[0] = 0;
            dst[1] = 0;
            dst[2] = 0;
            dst[3] = 0;
            has_alpha = true;
        } else {
            dst[0] = palette[(size_t)idx * 3u + 0u];
            dst[1] = palette[(size_t)idx * 3u + 1u];
            dst[2] = palette[(size_t)idx * 3u + 2u];
            dst[3] = 255;
        }
    }

    if (has_alpha)
        h2_bleed_transparent_rgb(rgba, (int)w, (int)h);

    *out_rgba = rgba;
    if (out_info) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->width = (int)w;
        out_info->height = (int)h;
        out_info->flags = flags;
        out_info->contents = contents;
        out_info->value = value;
        out_info->has_alpha = has_alpha;
        memcpy(out_info->animname, buf + 228, 32);
        out_info->animname[32] = '\0';
    }
    return Q_ERR_SUCCESS;
}

bool H2_ApplyAdditivePicAlpha(byte *rgba, int width, int height)
{
    if (!rgba || width < 1 || height < 1)
        return false;

    size_t npixels = (size_t)width * (size_t)height;
    int peak = 0;
    for (size_t i = 0; i < npixels; i++) {
        const byte *px = rgba + i * 4u;
        int v = max((int)px[0], max((int)px[1], (int)px[2]));
        if (v > peak)
            peak = v;
    }
    if (peak <= 0)
        return false;

    bool has_alpha = false;
    for (size_t i = 0; i < npixels; i++) {
        byte *px = rgba + i * 4u;
        int v = max((int)px[0], max((int)px[1], (int)px[2]));
        if (v <= 0) {
            px[0] = 0;
            px[1] = 0;
            px[2] = 0;
            px[3] = 0;
            has_alpha = true;
        } else {
            int a = (v * 255 + peak / 2) / peak;
            px[0] = (byte)min(255, ((int)px[0] * 255 + peak / 2) / peak);
            px[1] = (byte)min(255, ((int)px[1] * 255 + peak / 2) / peak);
            px[2] = (byte)min(255, ((int)px[2] * 255 + peak / 2) / peak);
            px[3] = (byte)Q_clip(a, 1, 255);
            if (px[3] < 255)
                has_alpha = true;
        }
    }

    if (has_alpha)
        h2_bleed_transparent_rgb(rgba, width, height);

    return has_alpha;
}

int H2_DecodeM32(const void *rawdata, size_t length,
                 byte **out_rgba, h2_tex_info_t *out_info)
{
    if (!rawdata || !out_rgba || length < H2_M32_HEADER_SIZE)
        return Q_ERR_FILE_TOO_SMALL;

    *out_rgba = NULL;
    const byte *buf = (const byte *)rawdata;

    int32_t version = h2_read_i32(buf + 0);
    if (version != H2_M32_VERSION) {
        Com_SetLastError("Invalid .m32 version");
        return Q_ERR_INVALID_FORMAT;
    }

    uint32_t w = h2_read_u32(buf + 516);
    uint32_t h = h2_read_u32(buf + 580);
    uint32_t ofs0 = h2_read_u32(buf + 644);
    if (w < 1u || h < 1u || w > H2_MAX_TEXTURE_DIM || h > H2_MAX_TEXTURE_DIM) {
        Com_SetLastError("Invalid .m32 dimensions");
        return Q_ERR_INVALID_FORMAT;
    }

    uint64_t byte_len = (uint64_t)w * (uint64_t)h * 4u;
    if (ofs0 < H2_M32_HEADER_SIZE || (uint64_t)ofs0 > length || byte_len > length - (uint64_t)ofs0) {
        Com_SetLastError("Truncated .m32 pixel data");
        return Q_ERR_INVALID_FORMAT;
    }

    byte *rgba = Z_Malloc((size_t)byte_len);
    memcpy(rgba, buf + ofs0, (size_t)byte_len);

    bool has_alpha = false;
    uint64_t npixels = (uint64_t)w * (uint64_t)h;
    for (uint64_t i = 0; i < npixels; i++) {
        if (rgba[i * 4u + 3u] < 255) {
            has_alpha = true;
            break;
        }
    }

    *out_rgba = rgba;
    if (out_info) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->width = (int)w;
        out_info->height = (int)h;
        out_info->flags = h2_read_u32(buf + 708);
        out_info->contents = h2_read_u32(buf + 712);
        out_info->value = h2_read_u32(buf + 716);
        out_info->has_alpha = has_alpha;
        memcpy(out_info->animname, buf + 260, 127);
        out_info->animname[127] = '\0';
    }
    return Q_ERR_SUCCESS;
}

bool H2_ReadTextureDimensions(const void *rawdata, size_t length, bool is_m32,
                              int *out_width, int *out_height)
{
    if (!rawdata || !out_width || !out_height)
        return false;
    const byte *buf = (const byte *)rawdata;
    if (is_m32) {
        if (length < H2_M32_HEADER_SIZE || h2_read_i32(buf) != H2_M32_VERSION)
            return false;
        uint32_t w = h2_read_u32(buf + 516);
        uint32_t h = h2_read_u32(buf + 580);
        if (w < 1u || h < 1u || w > H2_MAX_TEXTURE_DIM || h > H2_MAX_TEXTURE_DIM)
            return false;
        *out_width = (int)w;
        *out_height = (int)h;
        return true;
    } else {
        if (length < H2_M8_HEADER_SIZE || h2_read_i32(buf) != H2_M8_VERSION)
            return false;
        uint32_t w = h2_read_u32(buf + 36);
        uint32_t h = h2_read_u32(buf + 100);
        if (w < 1u || h < 1u || w > H2_MAX_TEXTURE_DIM || h > H2_MAX_TEXTURE_DIM)
            return false;
        *out_width = (int)w;
        *out_height = (int)h;
        return true;
    }
}

/* -------------------------------------------------------------------------
 * .fm Flex Model baker
 * ------------------------------------------------------------------------- */

bool H2_IsFlexModelBuffer(const void *rawdata, size_t length)
{
    if (!rawdata || length < H2_FM_CHUNK_HDR_SIZE + H2_FM_HEADER_SIZE)
        return false;
    const byte *b = (const byte *)rawdata;
    return memcmp(b, "header\0", 7) == 0 &&
           h2_read_i32(b + 32) == H2_FM_HEADER_VER &&
           h2_read_u32(b + 36) == H2_FM_HEADER_SIZE;
}

typedef struct {
    int16_t xyz;
    int16_t st;
} h2_fm_pair_t;

int H2_BakeFM(const void *rawdata, size_t length, h2_baked_fm_t *out)
{
    if (!rawdata || !out)
        return Q_ERR_INVALID_FORMAT;

    memset(out, 0, sizeof(*out));
    if (!H2_IsFlexModelBuffer(rawdata, length)) {
        Com_SetLastError("Invalid .fm header");
        return Q_ERR_INVALID_FORMAT;
    }

    const byte *buf = (const byte *)rawdata;
    const byte *hdr_data = NULL;
    const byte *skin_data = NULL;  size_t skin_size = 0;
    const byte *st_data = NULL;    size_t st_size = 0;
    const byte *tris_data = NULL;  size_t tris_size = 0;
    const byte *frame_data = NULL; size_t frame_size_total = 0;
    const byte *nodes_data = NULL; size_t nodes_size = 0;
    const byte *ref_data = NULL;   size_t ref_size = 0;
    const byte *skel_data = NULL;  size_t skel_size = 0;

    size_t pos = 0;
    while (pos + H2_FM_CHUNK_HDR_SIZE <= length) {
        char ident[33];
        memcpy(ident, buf + pos, 32);
        ident[32] = '\0';
        int32_t ver = h2_read_i32(buf + pos + 32);
        uint32_t sz = h2_read_u32(buf + pos + 36);
        size_t body_ofs = pos + H2_FM_CHUNK_HDR_SIZE;
        if ((uint64_t)sz > length - body_ofs) {
            Com_SetLastError("Truncated .fm chunk");
            return Q_ERR_INVALID_FORMAT;
        }
        const byte *body = buf + body_ofs;

        if (!strcmp(ident, "header") && ver == H2_FM_HEADER_VER && sz == H2_FM_HEADER_SIZE) {
            hdr_data = body;
        } else if (!strcmp(ident, "skin") && ver == H2_FM_SKIN_VER) {
            skin_data = body; skin_size = sz;
        } else if (!strcmp(ident, "st coord") && ver == H2_FM_ST_VER) {
            st_data = body; st_size = sz;
        } else if (!strcmp(ident, "tris") && ver == H2_FM_TRIS_VER) {
            tris_data = body; tris_size = sz;
        } else if (!strcmp(ident, "frames") && ver == H2_FM_FRAMES_VER) {
            frame_data = body; frame_size_total = sz;
        } else if (!strcmp(ident, "mesh nodes") && ver == H2_FM_MESH_NODES_VER) {
            nodes_data = body; nodes_size = sz;
        } else if (!strcmp(ident, "references") && ver == 1) {
            ref_data = body; ref_size = sz;
        } else if (!strcmp(ident, "skeleton") && ver == 1) {
            skel_data = body; skel_size = sz;
        }

        pos = body_ofs + sz;
    }

    if (!hdr_data || !st_data || !tris_data || !frame_data) {
        Com_SetLastError("Missing required .fm chunks");
        return Q_ERR_INVALID_FORMAT;
    }

    int32_t skin_w = h2_read_i32(hdr_data + 0);
    int32_t skin_h = h2_read_i32(hdr_data + 4);
    int32_t frame_stride = h2_read_i32(hdr_data + 8);
    int32_t num_skins = h2_read_i32(hdr_data + 12);
    int32_t num_xyz = h2_read_i32(hdr_data + 16);
    int32_t num_st = h2_read_i32(hdr_data + 20);
    int32_t num_tris = h2_read_i32(hdr_data + 24);
    int32_t num_frames = h2_read_i32(hdr_data + 32);
    int32_t num_nodes = h2_read_i32(hdr_data + 36);

    if (skin_w < 1 || skin_h < 1 || skin_w > (int32_t)H2_MAX_TEXTURE_DIM || skin_h > (int32_t)H2_MAX_TEXTURE_DIM ||
        num_xyz < 3 || num_xyz > (int32_t)H2_FM_MAX_VERTS ||
        num_st < 1 || num_st > 65536 ||
        num_tris < 1 || num_tris > (int32_t)H2_FM_MAX_TRIANGLES ||
        num_frames < 1 || num_frames > (int32_t)H2_FM_MAX_FRAMES ||
        num_skins < 0 || num_skins > (int32_t)H2_FM_MAX_SKINS ||
        num_nodes < 0 || num_nodes > (int32_t)H2_FM_MAX_MESH_NODES) {
        Com_SetLastError("Out-of-range .fm header counts");
        return Q_ERR_INVALID_FORMAT;
    }

    size_t min_frame_stride = 40u + (size_t)num_xyz * 4u;
    if (frame_stride < (int32_t)min_frame_stride ||
        (uint64_t)num_frames * (uint64_t)frame_stride > frame_size_total ||
        (uint64_t)num_st * 4u > st_size ||
        (uint64_t)num_tris * 12u > tris_size ||
        (num_skins > 0 && (!skin_data || (uint64_t)num_skins * H2_FM_SKINNAME > skin_size))) {
        Com_SetLastError("Truncated .fm geometry arrays");
        return Q_ERR_INVALID_FORMAT;
    }

    bool use_nodes = (nodes_data != NULL && num_nodes > 0 &&
                      (uint64_t)num_nodes * H2_FM_MESH_NODE_SIZE <= nodes_size);
    uint32_t mesh_count = use_nodes ? (uint32_t)num_nodes : 1u;

    out->num_frames = (uint32_t)num_frames;
    out->num_skins = (uint32_t)num_skins;
    out->num_meshes = mesh_count;
    out->skin_width = skin_w;
    out->skin_height = skin_h;

    if (skel_data && skel_size >= 4u)
        out->skeletal_type = h2_read_i32(skel_data);
    if (ref_data && ref_size >= 4u && num_frames > 0) {
        size_t per_frame = (ref_size - 4u) / (size_t)num_frames;
        out->num_ref_points = (int)(per_frame / 36u);
    }

    if (num_skins > 0) {
        out->skins = Z_Mallocz((size_t)num_skins * H2_FM_SKINNAME);
        for (int s = 0; s < num_skins; s++) {
            memcpy(out->skins[s], skin_data + (size_t)s * H2_FM_SKINNAME, H2_FM_SKINNAME - 1u);
            out->skins[s][H2_FM_SKINNAME - 1u] = '\0';
        }
    }

    out->frames = Z_Mallocz((size_t)num_frames * sizeof(*out->frames));
    for (int f = 0; f < num_frames; f++) {
        const byte *fp = frame_data + (size_t)f * (size_t)frame_stride;
        float sc[3] = { h2_read_f32(fp + 0), h2_read_f32(fp + 4), h2_read_f32(fp + 8) };
        float tr[3] = { h2_read_f32(fp + 12), h2_read_f32(fp + 16), h2_read_f32(fp + 20) };
        memcpy(out->frames[f].name, fp + 24, 15);
        out->frames[f].name[15] = '\0';

        ClearBounds(out->frames[f].bounds[0], out->frames[f].bounds[1]);
        const byte *vp = fp + 40;
        for (int v = 0; v < num_xyz; v++, vp += 4) {
            vec3_t p = {
                vp[0] * sc[0] + tr[0],
                vp[1] * sc[1] + tr[1],
                vp[2] * sc[2] + tr[2]
            };
            AddPointToBounds(p, out->frames[f].bounds[0], out->frames[f].bounds[1]);
        }
        out->frames[f].radius = RadiusFromBounds(out->frames[f].bounds[0], out->frames[f].bounds[1]);
    }

    /* Validate triangle indices up front before allocating per-mesh geometry */
    for (int t = 0; t < num_tris; t++) {
        const byte *tp = tris_data + (size_t)t * 12u;
        for (int k = 0; k < 3; k++) {
            int16_t vi = h2_read_i16(tp + k * 2);
            int16_t ti = h2_read_i16(tp + 6 + k * 2);
            if (vi < 0 || vi >= num_xyz || ti < 0 || ti >= num_st) {
                H2_FreeBakedFM(out);
                Com_SetLastError("Out-of-range .fm triangle vertex/ST index");
                return Q_ERR_INVALID_FORMAT;
            }
        }
    }

    out->meshes = Z_Mallocz((size_t)mesh_count * sizeof(*out->meshes));
    float inv_w = 1.0f / (float)skin_w;
    float inv_h = 1.0f / (float)skin_h;

    /* Scratch pair array & hash table reused across mesh nodes (max 3 * MAX_FM_TRIANGLES) */
    size_t max_pairs = (size_t)num_tris * 3u;
    h2_fm_pair_t *pairs = Z_Malloc(max_pairs * sizeof(*pairs));
    uint16_t *mesh_indices = Z_Malloc(max_pairs * sizeof(*mesh_indices));
    size_t ht_cap = 64;
    while (ht_cap < max_pairs * 2u)
        ht_cap <<= 1;
    size_t ht_mask = ht_cap - 1u;
    uint32_t *ht = Z_Malloc(ht_cap * sizeof(*ht));

    for (uint32_t m = 0; m < mesh_count; m++) {
        const byte *node_tri_bits = use_nodes ? (nodes_data + (size_t)m * H2_FM_MESH_NODE_SIZE) : NULL;
        uint32_t m_tris = 0;
        uint32_t m_verts = 0;
        memset(ht, 0xFF, ht_cap * sizeof(*ht));

        for (int t = 0; t < num_tris; t++) {
            if (node_tri_bits) {
                if ((node_tri_bits[t >> 3] & (1u << (t & 7))) == 0u)
                    continue;
            }
            const byte *tp = tris_data + (size_t)t * 12u;
            for (int k = 0; k < 3; k++) {
                int16_t vi = h2_read_i16(tp + k * 2);
                int16_t ti = h2_read_i16(tp + 6 + k * 2);
                uint32_t key = ((uint32_t)(uint16_t)vi << 16) | (uint32_t)(uint16_t)ti;
                size_t slot = ((key * 2654435761u) >> 16) & ht_mask;
                uint32_t found = UINT32_MAX;
                while (ht[slot] != UINT32_MAX) {
                    uint32_t p = ht[slot];
                    if (pairs[p].xyz == vi && pairs[p].st == ti) {
                        found = p;
                        break;
                    }
                    slot = (slot + 1u) & ht_mask;
                }
                if (found == UINT32_MAX) {
                    found = m_verts;
                    pairs[m_verts].xyz = vi;
                    pairs[m_verts].st = ti;
                    ht[slot] = m_verts;
                    m_verts++;
                }
                mesh_indices[m_tris * 3u + (uint32_t)k] = (uint16_t)found;
            }
            m_tris++;
        }

        h2_fm_baked_mesh_t *dm = &out->meshes[m];
        dm->num_tris = m_tris;
        dm->num_indices = m_tris * 3u;
        dm->num_verts = m_verts;
        if (m_tris == 0 || m_verts == 0)
            continue;

        dm->indices = Z_Malloc((size_t)dm->num_indices * sizeof(uint16_t));
        memcpy(dm->indices, mesh_indices, (size_t)dm->num_indices * sizeof(uint16_t));

        dm->tcoords = Z_Malloc((size_t)m_verts * sizeof(*dm->tcoords));
        for (uint32_t v = 0; v < m_verts; v++) {
            const byte *sp = st_data + (size_t)pairs[v].st * 4u;
            dm->tcoords[v][0] = ((float)h2_read_i16(sp + 0) + 0.5f) * inv_w;
            dm->tcoords[v][1] = ((float)h2_read_i16(sp + 2) + 0.5f) * inv_h;
        }

        size_t total_verts = (size_t)num_frames * (size_t)m_verts;
        dm->positions = Z_Malloc(total_verts * sizeof(*dm->positions));
        dm->normals = Z_Malloc(total_verts * sizeof(*dm->normals));

        for (int f = 0; f < num_frames; f++) {
            const byte *fp = frame_data + (size_t)f * (size_t)frame_stride;
            float sc[3] = { h2_read_f32(fp + 0), h2_read_f32(fp + 4), h2_read_f32(fp + 8) };
            float tr[3] = { h2_read_f32(fp + 12), h2_read_f32(fp + 16), h2_read_f32(fp + 20) };
            const byte *vp = fp + 40;
            size_t base = (size_t)f * (size_t)m_verts;
            for (uint32_t v = 0; v < m_verts; v++) {
                const byte *sv = vp + (size_t)pairs[v].xyz * 4u;
                dm->positions[base + v][0] = sv[0] * sc[0] + tr[0];
                dm->positions[base + v][1] = sv[1] * sc[1] + tr[1];
                dm->positions[base + v][2] = sv[2] * sc[2] + tr[2];
                unsigned ni = sv[3];
                if (ni >= NUMVERTEXNORMALS)
                    ni = 0;
                VectorCopy(bytedirs[ni], dm->normals[base + v]);
            }
        }
    }

    Z_Free(ht);
    Z_Free(mesh_indices);
    Z_Free(pairs);
    return Q_ERR_SUCCESS;
}

void H2_FreeBakedFM(h2_baked_fm_t *baked)
{
    if (!baked)
        return;
    if (baked->meshes) {
        for (uint32_t i = 0; i < baked->num_meshes; i++) {
            Z_Free(baked->meshes[i].tcoords);
            Z_Free(baked->meshes[i].indices);
            Z_Free(baked->meshes[i].positions);
            Z_Free(baked->meshes[i].normals);
        }
        Z_Free(baked->meshes);
    }
    Z_Free(baked->frames);
    Z_Free(baked->skins);
    memset(baked, 0, sizeof(*baked));
}

/* -------------------------------------------------------------------------
 * .fnt proportional font parser
 * ------------------------------------------------------------------------- */

int H2_ParseFNT(const void *rawdata, size_t length, h2_font_t *out)
{
    if (!rawdata || !out || length < H2_FNT_FILE_SIZE)
        return Q_ERR_FILE_TOO_SMALL;

    memset(out, 0, sizeof(*out));
    const byte *buf = (const byte *)rawdata;
    for (int i = 0; i < H2_FNT_NUM_CHARS; i++) {
        const byte *e = buf + (size_t)i * H2_FNT_ENTRY_SIZE;
        h2_fnt_glyph_t *g = &out->glyphs[i];
        g->u1 = h2_read_f32(e + 0);
        g->v1 = h2_read_f32(e + 4);
        g->u2 = h2_read_f32(e + 8);
        g->v2 = h2_read_f32(e + 12);
        g->width = h2_read_i32(e + 16);
        g->height = h2_read_i32(e + 20);
        g->y_offset = h2_read_i32(e + 24);
        if (g->width < 0 || g->width > 256 || g->height < 0 || g->height > 256) {
            memset(out, 0, sizeof(*out));
            Com_SetLastError("Invalid .fnt glyph metrics");
            return Q_ERR_INVALID_FORMAT;
        }
    }
    out->valid = true;
    return Q_ERR_SUCCESS;
}

/* -------------------------------------------------------------------------
 * .bk tiled book/background parser
 * ------------------------------------------------------------------------- */

int H2_ParseBK(const void *rawdata, size_t length, h2_bk_t *out)
{
    if (!rawdata || !out || length < H2_BK_HEADER_SIZE)
        return Q_ERR_FILE_TOO_SMALL;

    memset(out, 0, sizeof(*out));
    const byte *buf = (const byte *)rawdata;
    if (buf[0] != H2_BK_MAGIC_0 || buf[1] != H2_BK_MAGIC_1 ||
        buf[2] != H2_BK_MAGIC_2 || buf[3] != H2_BK_MAGIC_3) {
        Com_SetLastError("Invalid .bk magic");
        return Q_ERR_INVALID_FORMAT;
    }

    int32_t ver = h2_read_i32(buf + 4);
    uint32_t count = h2_read_u32(buf + 8);
    int32_t total_w = h2_read_i32(buf + 12);
    int32_t total_h = h2_read_i32(buf + 16);

    if (ver != H2_BK_VERSION || count == 0 || count > H2_BK_MAX_TILES ||
        total_w <= 0 || total_h <= 0 || total_w > 8192 || total_h > 8192) {
        Com_SetLastError("Invalid .bk header");
        return Q_ERR_INVALID_FORMAT;
    }

    if ((uint64_t)H2_BK_HEADER_SIZE + (uint64_t)count * H2_BK_TILE_SIZE > length) {
        Com_SetLastError("Truncated .bk tile table");
        return Q_ERR_INVALID_FORMAT;
    }

    out->width = total_w;
    out->height = total_h;
    out->num_tiles = count;

    for (uint32_t i = 0; i < count; i++) {
        const byte *tp = buf + H2_BK_HEADER_SIZE + (size_t)i * H2_BK_TILE_SIZE;
        h2_bk_tile_t *t = &out->tiles[i];
        t->x = h2_read_i32(tp + 0);
        t->y = h2_read_i32(tp + 4);
        t->w = h2_read_i32(tp + 8);
        t->h = h2_read_i32(tp + 12);
        memcpy(t->name, tp + 16, 63);
        t->name[63] = '\0';
    }

    return Q_ERR_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Configstring path token expansion & localization
 * ------------------------------------------------------------------------- */

size_t H2_ExpandModelPath(const char *src, char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0)
        return 0;
    dst[0] = '\0';
    if (!src || !src[0])
        return 0;

    const unsigned char *s = (const unsigned char *)src;
    const char *prefix = "";
    if (s[0] == 0xFCu) {
        prefix = "models/objects/";
        s++;
    } else if (s[0] == 0xFDu) {
        prefix = "models/monsters/";
        s++;
    } else if (s[0] == 0xFEu) {
        prefix = "models/";
        s++;
    }

    size_t body_len = strlen((const char *)s);
    const char *suffix = "";
    if (body_len > 0 && s[body_len - 1] == 0xFEu) {
        suffix = "/tris.fm";
        body_len--;
    }

    char body[MAX_QPATH];
    if (body_len >= sizeof(body))
        body_len = sizeof(body) - 1;
    memcpy(body, s, body_len);
    body[body_len] = '\0';

    return Q_snprintf(dst, dst_size, "%s%s%s", prefix, body, suffix);
}

size_t H2_ExpandSoundPath(const char *src, char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0)
        return 0;
    dst[0] = '\0';
    if (!src || !src[0])
        return 0;

    const unsigned char *s = (const unsigned char *)src;
    const char *prefix = "";
    switch (s[0]) {
    case 0xF7u: prefix = "items/";      s++; break;
    case 0xF8u: prefix = "player/";     s++; break;
    case 0xF9u: prefix = "weapons/";    s++; break;
    case 0xFAu: prefix = "monsters/";   s++; break;
    case 0xFBu: prefix = "misc/";       s++; break;
    case 0xFCu: prefix = "doors/";      s++; break;
    case 0xFDu: prefix = "Cinematics/"; s++; break;
    case 0xFEu: prefix = "Ambient/";    s++; break;
    default: break;
    }

    size_t body_len = strlen((const char *)s);
    const char *suffix = "";
    if (body_len > 0 && s[body_len - 1] == 0xFEu) {
        suffix = ".wav";
        body_len--;
    }

    char body[MAX_QPATH];
    if (body_len >= sizeof(body))
        body_len = sizeof(body) - 1;
    memcpy(body, s, body_len);
    body[body_len] = '\0';

    return Q_snprintf(dst, dst_size, "%s%s%s", prefix, body, suffix);
}

bool H2_LookupMessageLine(const char *file_text, size_t file_len,
                          int line_index_1based,
                          char *out_text, size_t text_size,
                          char *out_wav, size_t wav_size)
{
    if (out_text && text_size)
        out_text[0] = '\0';
    if (out_wav && wav_size)
        out_wav[0] = '\0';
    if (!file_text || file_len == 0 || line_index_1based <= 0)
        return false;

    int cur_line = 1;
    size_t pos = 0;
    while (pos < file_len) {
        size_t line_start = pos;
        while (pos < file_len && file_text[pos] != '\n' && file_text[pos] != '\r')
            pos++;
        size_t line_end = pos;
        if (pos < file_len && file_text[pos] == '\r')
            pos++;
        if (pos < file_len && file_text[pos] == '\n')
            pos++;

        if (cur_line == line_index_1based) {
            if (line_end <= line_start)
                return false;
            const char *line = file_text + line_start;
            size_t len = line_end - line_start;

            /* Strip trailing '@' marker used on some gamemsg/levelmsg entries */
            while (len > 0 && (line[len - 1] == '@' || line[len - 1] == '\r'))
                len--;

            const char *hash = memchr(line, '#', len);
            size_t tlen = hash ? (size_t)(hash - line) : len;
            if (out_text && text_size) {
                size_t copy = tlen < text_size - 1 ? tlen : text_size - 1;
                memcpy(out_text, line, copy);
                out_text[copy] = '\0';
            }
            if (hash && out_wav && wav_size) {
                const char *wsrc = hash + 1;
                size_t wlen = len - tlen - 1;
                size_t copy = wlen < wav_size - 1 ? wlen : wav_size - 1;
                memcpy(out_wav, wsrc, copy);
                out_wav[copy] = '\0';
            }
            return tlen > 0;
        }
        cur_line++;
    }
    return false;
}

const char *H2_MaterialNameForSurfFlags(uint32_t surf_flags)
{
    static const char *const materials[16] = {
        "gravel", "metal", "stone", "wood",
        "water",  "snow",  "ice",   "dirt",
        "grass",  "sand",  "glass", "flesh",
        "stone",  "stone", "stone", "stone"
    };
    return materials[(surf_flags >> H2_SURF_MATERIAL_SHIFT) & 0x0Fu];
}
