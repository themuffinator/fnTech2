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

#include "format/anox_model.h"
#include "format/md2.h"
#include "common/error.h"
#if !defined(FNTECH2_ANOX_NO_VFS)
#include "common/common.h"
#include "common/files.h"
#else
void Com_SetLastError(const char *msg);
#endif
#include "common/intreadwrite.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void anox_normalize_relpath(const char *in, char *out, size_t out_size)
{
    if (!out || !out_size)
        return;
    out[0] = '\0';
    if (!in)
        return;

    while (*in && (*in == ' ' || *in == '\t' || *in == '"' || *in == '\'' || *in == '/' || *in == '\\'))
        in++;

    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < out_size; i++) {
        char c = in[i];
        if (c == '"' || c == '\'' || c == '\r' || c == '\n')
            break;
        if (c == '\\')
            c = '/';
        if (c == '/' && j > 0 && out[j - 1] == '/')
            continue;
        out[j++] = c;
    }
    while (j > 0 && (out[j - 1] == ' ' || out[j - 1] == '\t'))
        j--;
    out[j] = '\0';
}

static void anox_dir_of_path(const char *path, char *out_dir, size_t out_size)
{
    out_dir[0] = '\0';
    if (!path || !*path)
        return;
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash))
        slash = bslash;
    if (!slash)
        return;
    size_t len = (size_t)(slash - path + 1);
    if (len >= out_size)
        len = out_size - 1;
    memcpy(out_dir, path, len);
    out_dir[len] = '\0';
    for (size_t i = 0; i < len; i++) {
        if (out_dir[i] == '\\')
            out_dir[i] = '/';
    }
}

static bool anox_vfs_exists(const char *path)
{
#if defined(FNTECH2_ANOX_NO_VFS)
    (void)path;
    return false;
#else
    return FS_FileExists(path);
#endif
}

static bool anox_probe_skin_stem(const char *stem, char *out, size_t out_size)
{
    static const char *const exts[] = { ".atd", ".tga", ".png", ".pcx", ".bmp" };
    for (size_t i = 0; i < q_countof(exts); i++) {
        char cand[MAX_QPATH];
        if (Q_snprintf(cand, sizeof(cand), "%s%s", stem, exts[i]) < sizeof(cand) &&
            anox_vfs_exists(cand)) {
            Q_strlcpy(out, cand, out_size);
            return true;
        }
    }
    return false;
}

void Anox_ResolveModelSkinPath(const char *raw_skin, const char *model_path,
                               char *out, size_t out_size)
{
    if (!out || !out_size)
        return;
    out[0] = '\0';
    if (!raw_skin || !*raw_skin)
        return;

    char clean[MAX_QPATH];
    anox_normalize_relpath(raw_skin, clean, sizeof(clean));
    if (!clean[0])
        return;

    /* Extract stem without extension for extension probing. */
    char clean_stem[MAX_QPATH];
    COM_StripExtension(clean_stem, clean, sizeof(clean_stem));

    /* Extract basename in case the skin stored a legacy author path. */
    const char *base = strrchr(clean_stem, '/');
    base = base ? (base + 1) : clean_stem;

    char model_dir[MAX_QPATH];
    anox_dir_of_path(model_path, model_dir, sizeof(model_dir));

    /* Parent directory of model_dir (e.g. models/newface/boots/ from .../model/) */
    char parent_dir[MAX_QPATH] = { 0 };
    if (model_dir[0]) {
        size_t mdlen = strlen(model_dir);
        if (mdlen > 1) {
            char trimmed[MAX_QPATH];
            Q_strlcpy(trimmed, model_dir, sizeof(trimmed));
            trimmed[mdlen - 1] = '\0';
            anox_dir_of_path(trimmed, parent_dir, sizeof(parent_dir));
        }
    }

    /* 1. Direct path + preferred extensions */
    if (anox_probe_skin_stem(clean_stem, out, out_size))
        return;
    if (anox_vfs_exists(clean)) {
        Q_strlcpy(out, clean, out_size);
        return;
    }

    /* 2. Relative to model_dir */
    if (model_dir[0]) {
        char cand[MAX_QPATH];
        if (Q_snprintf(cand, sizeof(cand), "%s%s", model_dir, clean_stem) < sizeof(cand) &&
            anox_probe_skin_stem(cand, out, out_size)) {
            return;
        }
        if (Q_snprintf(cand, sizeof(cand), "%s%s", model_dir, base) < sizeof(cand) &&
            anox_probe_skin_stem(cand, out, out_size)) {
            return;
        }
    }

    /* 3. Relative to parent_dir/skin/ (Anachronox character convention) */
    if (parent_dir[0]) {
        char cand[MAX_QPATH];
        if (Q_snprintf(cand, sizeof(cand), "%sskin/%s", parent_dir, base) < sizeof(cand) &&
            anox_probe_skin_stem(cand, out, out_size)) {
            return;
        }
        if (Q_snprintf(cand, sizeof(cand), "%s%s", parent_dir, base) < sizeof(cand) &&
            anox_probe_skin_stem(cand, out, out_size)) {
            return;
        }
    }

    /* 4. Under models/ or textures/ */
    {
        static const char *const roots[] = { "models/", "textures/", "graphics/" };
        for (size_t r = 0; r < q_countof(roots); r++) {
            char cand[MAX_QPATH];
            if (Q_snprintf(cand, sizeof(cand), "%s%s", roots[r], clean_stem) < sizeof(cand) &&
                anox_probe_skin_stem(cand, out, out_size)) {
                return;
            }
        }
    }

    /* Fallback: keep normalized path with .tga extension if none was given. */
    if (Q_snprintf(out, out_size, "%s.tga", clean_stem) >= out_size)
        Q_strlcpy(out, clean, out_size);
}

/* =========================================================================
 * MDA1 Text Material/Profile Parser
 * ========================================================================= */

static bool mda_next_token(const char **pp, const char *end, char *tok, size_t tok_sz)
{
    const char *p = *pp;
    while (p < end) {
        /* Skip whitespace */
        while (p < end && ((unsigned char)*p <= ' '))
            p++;
        if (p >= end)
            break;
        /* Stop at ASCII-armored binary trailing sections ($ANIP, $BONE, $MRPH, etc.) */
        if (*p == '$') {
            *pp = end;
            return false;
        }
        /* Skip // line comments */
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            while (p < end && *p != '\n')
                p++;
            continue;
        }
        /* Skip C-style block comments */
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (p + 1 < end)
                p += 2;
            continue;
        }
        break;
    }

    if (p >= end) {
        *pp = end;
        return false;
    }

    if (*p == '{' || *p == '}') {
        tok[0] = *p++;
        tok[1] = '\0';
        *pp = p;
        return true;
    }

    size_t len = 0;
    if (*p == '"') {
        p++;
        while (p < end && *p != '"' && *p != '\n' && *p != '\r') {
            if (len + 1 < tok_sz)
                tok[len++] = *p;
            p++;
        }
        if (p < end && *p == '"')
            p++;
    } else {
        while (p < end && (unsigned char)*p > ' ' && *p != '{' && *p != '}') {
            if (len + 1 < tok_sz)
                tok[len++] = *p;
            p++;
        }
    }

    tok[len] = '\0';
    *pp = p;
    return true;
}

static void mda_skip_block(const char **pp, const char *end)
{
    char tok[64];
    int depth = 1;
    while (depth > 0 && mda_next_token(pp, end, tok, sizeof(tok))) {
        if (tok[0] == '{' && tok[1] == '\0')
            depth++;
        else if (tok[0] == '}' && tok[1] == '\0')
            depth--;
    }
}

static void mda_parse_pass(const char **pp, const char *end,
                           anox_mda_skin_t *skin, bool is_primary_pass)
{
    char tok[MAX_QPATH];
    while (mda_next_token(pp, end, tok, sizeof(tok))) {
        if (tok[0] == '}' && tok[1] == '\0')
            break;
        if (tok[0] == '{' && tok[1] == '\0') {
            mda_skip_block(pp, end);
            continue;
        }
        if (!Q_stricmp(tok, "map") || !Q_stricmp(tok, "clampmap")) {
            char val[MAX_QPATH];
            if (mda_next_token(pp, end, val, sizeof(val))) {
                if (is_primary_pass || !skin->map_path[0])
                    anox_normalize_relpath(val, skin->map_path, sizeof(skin->map_path));
            }
        } else if (!Q_stricmp(tok, "alphafunc")) {
            char val[64];
            if (mda_next_token(pp, end, val, sizeof(val)) && is_primary_pass) {
                if (!Q_stricmp(val, "ge128") || !Q_stricmp(val, "gt0") || !Q_stricmp(val, "lt128"))
                    skin->alpha_test = true;
            }
        } else if (!Q_stricmp(tok, "blendmode")) {
            char val[64];
            if (mda_next_token(pp, end, val, sizeof(val)) && is_primary_pass) {
                if (!Q_stricmp(val, "add"))
                    skin->additive = true;
            }
        } else if (!Q_stricmp(tok, "cull")) {
            char val[64];
            if (mda_next_token(pp, end, val, sizeof(val)) && is_primary_pass) {
                if (!Q_stricmp(val, "disable") || !Q_stricmp(val, "none"))
                    skin->no_cull = true;
            }
        }
    }
}

static void mda_parse_profile(const char **pp, const char *end,
                              anox_mda_skin_t *skins, uint32_t *out_num_skins)
{
    uint32_t count = 0;
    char tok[MAX_QPATH];
    while (mda_next_token(pp, end, tok, sizeof(tok))) {
        if (tok[0] == '}' && tok[1] == '\0')
            break;
        if (tok[0] == '{' && tok[1] == '\0') {
            mda_skip_block(pp, end);
            continue;
        }
        if (!Q_stricmp(tok, "skin")) {
            char next[MAX_QPATH];
            if (!mda_next_token(pp, end, next, sizeof(next)))
                break;
            if (next[0] != '{' || next[1] != '\0')
                continue;

            anox_mda_skin_t skin;
            memset(&skin, 0, sizeof(skin));
            int pass_idx = 0;
            while (mda_next_token(pp, end, tok, sizeof(tok))) {
                if (tok[0] == '}' && tok[1] == '\0')
                    break;
                if (tok[0] == '{' && tok[1] == '\0') {
                    mda_skip_block(pp, end);
                    continue;
                }
                if (!Q_stricmp(tok, "pass")) {
                    char brace[16];
                    if (mda_next_token(pp, end, brace, sizeof(brace)) &&
                        brace[0] == '{' && brace[1] == '\0') {
                        mda_parse_pass(pp, end, &skin, pass_idx == 0);
                        pass_idx++;
                    }
                }
            }
            if (count < ANOX_MDA_MAX_SKINS) {
                skins[count++] = skin;
            }
        }
    }
    *out_num_skins = count;
}

bool Anox_ParseMDA(const char *text, size_t len, anox_mda_desc_t *out)
{
    if (!text || len < 4 || !out)
        return false;
    memset(out, 0, sizeof(*out));

    if (memcmp(text, "MDA1", 4) != 0)
        return false;

    const char *p = text + 4;
    const char *end = text + len;
    char tok[MAX_QPATH];
    bool have_profile = false;
    bool have_dflt = false;

    while (mda_next_token(&p, end, tok, sizeof(tok))) {
        if (!Q_stricmp(tok, "basemodel")) {
            char val[MAX_QPATH];
            if (mda_next_token(&p, end, val, sizeof(val)))
                anox_normalize_relpath(val, out->basemodel, sizeof(out->basemodel));
        } else if (!Q_stricmp(tok, "headtri")) {
            char a[32], b[32], c[32];
            if (mda_next_token(&p, end, a, sizeof(a)) &&
                mda_next_token(&p, end, b, sizeof(b)) &&
                mda_next_token(&p, end, c, sizeof(c))) {
                out->headtri[0] = atoi(a);
                out->headtri[1] = atoi(b);
                out->headtri[2] = atoi(c);
                out->has_headtri = true;
            }
        } else if (!Q_stricmp(tok, "profile")) {
            char next[MAX_QPATH];
            char prof_name[64] = { 0 };
            if (!mda_next_token(&p, end, next, sizeof(next)))
                break;
            if (next[0] != '{' || next[1] != '\0') {
                Q_strlcpy(prof_name, next, sizeof(prof_name));
                if (!mda_next_token(&p, end, next, sizeof(next)))
                    break;
                if (next[0] != '{' || next[1] != '\0')
                    continue;
            }

            anox_mda_skin_t prof_skins[ANOX_MDA_MAX_SKINS];
            uint32_t prof_count = 0;
            mda_parse_profile(&p, end, prof_skins, &prof_count);

            bool is_dflt = (!prof_name[0] || !Q_stricmp(prof_name, "DFLT"));
            if (prof_count > 0 && (!have_profile || (is_dflt && !have_dflt))) {
                memset(out->skins, 0, sizeof(out->skins));
                memcpy(out->skins, prof_skins, prof_count * sizeof(prof_skins[0]));
                out->num_skins = prof_count;
                have_profile = true;
                if (is_dflt)
                    have_dflt = true;
            }
        } else if (tok[0] == '{' && tok[1] == '\0') {
            mda_skip_block(&p, end);
        }
    }

    return out->basemodel[0] != '\0';
}

/* =========================================================================
 * Anachronox MD2 v15 Loader (ver_hi 0/1/2 + Multi-Surface Strip Partition)
 * ========================================================================= */

typedef struct {
    uint16_t xyz_idx;
    float    s;
    float    t;
} anox_mesh_vert_t;

typedef struct {
    anox_mesh_vert_t *verts;
    uint32_t          num_verts;
    uint32_t          cap_verts;
    uint32_t         *indices;
    uint32_t          num_indices;
    uint32_t          cap_indices;
    uint32_t         *hash;
    uint32_t          hash_cap;
} anox_mesh_builder_t;

static void anox_builder_free(anox_mesh_builder_t *b)
{
    free(b->verts);
    free(b->indices);
    free(b->hash);
    memset(b, 0, sizeof(*b));
}

static uint32_t anox_quantize_uv(float v)
{
    if (!isfinite(v))
        return 0u;
    float scaled = Q_clipf(v * 65536.0f + 0.5f, -2147483520.0f, 2147483520.0f);
    int32_t q = (int32_t)floorf(scaled);
    return (uint32_t)q;
}

static uint64_t anox_vert_key(uint16_t xyz, float s, float t)
{
    uint64_t k = (uint64_t)xyz;
    k ^= ((uint64_t)anox_quantize_uv(s) << 16);
    k ^= ((uint64_t)anox_quantize_uv(t) << 37);
    k ^= k >> 33;
    k *= UINT64_C(0xff51afd7ed558ccd);
    k ^= k >> 33;
    return k;
}

static bool anox_builder_rehash(anox_mesh_builder_t *b, uint32_t new_cap)
{
    uint32_t *nh = (uint32_t *)malloc((size_t)new_cap * sizeof(uint32_t));
    if (!nh)
        return false;
    memset(nh, 0xFF, (size_t)new_cap * sizeof(uint32_t));
    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < b->num_verts; i++) {
        uint32_t slot = (uint32_t)anox_vert_key(b->verts[i].xyz_idx, b->verts[i].s, b->verts[i].t) & mask;
        while (nh[slot] != UINT32_MAX)
            slot = (slot + 1u) & mask;
        nh[slot] = i;
    }
    free(b->hash);
    b->hash = nh;
    b->hash_cap = new_cap;
    return true;
}

static bool anox_builder_add_vert(anox_mesh_builder_t *b, uint16_t xyz, float s, float t, uint32_t *out_idx)
{
    if ((b->num_verts + 1u) * 2u >= b->hash_cap) {
        uint32_t nc = b->hash_cap ? (b->hash_cap << 1) : 256u;
        if (!anox_builder_rehash(b, nc))
            return false;
    }

    uint32_t qs = anox_quantize_uv(s);
    uint32_t qt = anox_quantize_uv(t);
    uint32_t mask = b->hash_cap - 1u;
    uint32_t slot = (uint32_t)anox_vert_key(xyz, s, t) & mask;
    while (b->hash[slot] != UINT32_MAX) {
        uint32_t existing = b->hash[slot];
        if (b->verts[existing].xyz_idx == xyz &&
            anox_quantize_uv(b->verts[existing].s) == qs &&
            anox_quantize_uv(b->verts[existing].t) == qt) {
            *out_idx = existing;
            return true;
        }
        slot = (slot + 1u) & mask;
    }

    if (b->num_verts >= b->cap_verts) {
        uint32_t nc = b->cap_verts ? (b->cap_verts * 2u) : 128u;
        anox_mesh_vert_t *nv = (anox_mesh_vert_t *)realloc(b->verts, (size_t)nc * sizeof(*nv));
        if (!nv)
            return false;
        b->verts = nv;
        b->cap_verts = nc;
    }

    uint32_t idx = b->num_verts++;
    b->verts[idx].xyz_idx = xyz;
    b->verts[idx].s = s;
    b->verts[idx].t = t;
    b->hash[slot] = idx;
    *out_idx = idx;
    return true;
}

static bool anox_builder_add_tri(anox_mesh_builder_t *b, uint32_t i0, uint32_t i1, uint32_t i2)
{
    if (i0 == i1 || i1 == i2 || i0 == i2)
        return true; /* skip degenerate strip/fan bridge triangle */
    if (b->num_indices + 3u > b->cap_indices) {
        uint32_t nc = b->cap_indices ? (b->cap_indices * 2u) : 384u;
        while (nc < b->num_indices + 3u)
            nc *= 2u;
        uint32_t *ni = (uint32_t *)realloc(b->indices, (size_t)nc * sizeof(*ni));
        if (!ni)
            return false;
        b->indices = ni;
        b->cap_indices = nc;
    }
    b->indices[b->num_indices++] = i0;
    b->indices[b->num_indices++] = i1;
    b->indices[b->num_indices++] = i2;
    return true;
}

static void anox_decode_frame_xyz(const byte *frame_data, uint32_t ver_hi,
                                  uint32_t num_xyz, vec3_t *out_xyz)
{
    vec3_t scale, translate;
    scale[0] = LongToFloat(RL32(frame_data + 0));
    scale[1] = LongToFloat(RL32(frame_data + 4));
    scale[2] = LongToFloat(RL32(frame_data + 8));
    translate[0] = LongToFloat(RL32(frame_data + 12));
    translate[1] = LongToFloat(RL32(frame_data + 16));
    translate[2] = LongToFloat(RL32(frame_data + 20));

    const byte *vptr = frame_data + 40;
    const size_t stride = (ver_hi == 0u) ? 5u : ((ver_hi == 1u) ? 6u : 8u);

    for (uint32_t i = 0; i < num_xyz; i++, vptr += stride) {
        float vx, vy, vz;
        if (ver_hi == 0u) {
            vx = (float)vptr[0];
            vy = (float)vptr[1];
            vz = (float)vptr[2];
        } else if (ver_hi == 1u) {
            uint32_t packed = RL32(vptr);
            vx = (float)(packed & 0x7FFu);
            vy = (float)((packed >> 11) & 0x3FFu);
            vz = (float)((packed >> 21) & 0x7FFu);
        } else {
            vx = (float)RL16(vptr + 0);
            vy = (float)RL16(vptr + 2);
            vz = (float)RL16(vptr + 4);
        }
        out_xyz[i][0] = vx * scale[0] + translate[0];
        out_xyz[i][1] = vy * scale[1] + translate[1];
        out_xyz[i][2] = vz * scale[2] + translate[2];
    }
}

void Anox_FreeBakedModel(anox_baked_model_t *baked)
{
    if (!baked)
        return;
    if (baked->meshes) {
        for (uint32_t i = 0; i < baked->num_meshes; i++) {
            free(baked->meshes[i].skin_names);
            free(baked->meshes[i].positions);
            free(baked->meshes[i].normals);
            free(baked->meshes[i].tcoords);
            free(baked->meshes[i].indices);
        }
        free(baked->meshes);
    }
    free(baked->frame_mins);
    free(baked->frame_maxs);
    free(baked->frame_radius);
    memset(baked, 0, sizeof(*baked));
}

int Anox_LoadMD2Baked(const char *model_path, const void *raw, size_t len,
                      anox_baked_model_t *out)
{
    if (!raw || !out)
        return Q_ERR_INVALID_FORMAT;
    memset(out, 0, sizeof(*out));

    if (len < ANOX_MD2_HEADER_SIZE)
        return Q_ERR_FILE_TOO_SMALL;

    const byte *bytes = (const byte *)raw;
    uint32_t ident = RL32(bytes + 0);
    uint32_t version = RL32(bytes + 4);
    if (ident != MD2_IDENT || (version & 0xFFFFu) != ANOX_MD2_VERSION)
        return Q_ERR_UNKNOWN_FORMAT;

    uint32_t ver_hi = version >> 16;
    if (ver_hi > 2u) {
        Com_SetLastError("Unsupported Anachronox MD2 v15 vertex packing");
        return Q_ERR_INVALID_FORMAT;
    }

    uint32_t skinwidth    = RL32(bytes + 8);
    uint32_t skinheight   = RL32(bytes + 12);
    uint32_t framesize    = RL32(bytes + 16);
    uint32_t num_skins    = RL32(bytes + 20);
    uint32_t num_xyz      = RL32(bytes + 24);
    uint32_t num_st       = RL32(bytes + 28);
    uint32_t num_tris     = RL32(bytes + 32);
    uint32_t num_glcmds   = RL32(bytes + 36);
    uint32_t num_frames   = RL32(bytes + 40);
    uint32_t ofs_skins    = RL32(bytes + 44);
    uint32_t ofs_st       = RL32(bytes + 48);
    uint32_t ofs_tris     = RL32(bytes + 52);
    uint32_t ofs_frames   = RL32(bytes + 56);
    uint32_t ofs_glcmds   = RL32(bytes + 60);
    uint32_t num_surfaces = RL32(bytes + 68);
    uint32_t ofs_surfaces = RL32(bytes + 72);

    uint32_t vbytes = (ver_hi == 0u) ? 5u : ((ver_hi == 1u) ? 6u : 8u);
    if (num_xyz == 0 || num_xyz > 32768u || num_frames == 0 || num_frames > 16384u)
        return Q_ERR_INVALID_FORMAT;
    if (framesize < 40u + num_xyz * vbytes)
        return Q_ERR_INVALID_FORMAT;
    if ((uint64_t)ofs_frames + (uint64_t)num_frames * (uint64_t)framesize > (uint64_t)len)
        return Q_ERR_INVALID_FORMAT;
    if (num_skins > 64u || (uint64_t)ofs_skins + (uint64_t)num_skins * 64u > (uint64_t)len)
        return Q_ERR_INVALID_FORMAT;
    if (num_surfaces > 64u)
        return Q_ERR_INVALID_FORMAT;

    /* Extract skin names from MD2 header. */
    char raw_skins[64][MAX_QPATH];
    memset(raw_skins, 0, sizeof(raw_skins));
    for (uint32_t s = 0; s < num_skins; s++) {
        char tmp[65];
        memcpy(tmp, bytes + ofs_skins + s * 64u, 64u);
        tmp[64] = '\0';
        Anox_ResolveModelSkinPath(tmp, model_path, raw_skins[s], sizeof(raw_skins[s]));
    }

    /* Decide whether to partition via ofs_glcmds + ofs_surfaces or fall back to ofs_tris. */
    bool use_glcmds = false;
    uint32_t mesh_count = 1u;
    uint16_t surf_strip_counts[64] = { 0 };

    if (num_glcmds > 0 &&
        (uint64_t)ofs_glcmds + (uint64_t)num_glcmds * 4u <= (uint64_t)len) {
        if (num_surfaces > 0 &&
            (uint64_t)ofs_surfaces + (uint64_t)num_surfaces * 2u <= (uint64_t)len) {
            uint32_t total_declared = 0;
            for (uint32_t m = 0; m < num_surfaces; m++) {
                surf_strip_counts[m] = RL16(bytes + ofs_surfaces + m * 2u);
                total_declared += surf_strip_counts[m];
            }
            if (total_declared > 0) {
                use_glcmds = true;
                mesh_count = num_surfaces;
            }
        }
        if (!use_glcmds && num_tris == 0) {
            use_glcmds = true;
            mesh_count = 1u;
            surf_strip_counts[0] = 0xFFFFu;
        }
    }

    anox_mesh_builder_t *builders = (anox_mesh_builder_t *)calloc(mesh_count, sizeof(*builders));
    if (!builders)
        return Q_ERR(ENOMEM);

    uint32_t *strip_v = NULL;
    int ret = Q_ERR_SUCCESS;
    if (use_glcmds) {
        strip_v = (uint32_t *)malloc(4096u * sizeof(*strip_v));
        if (!strip_v) {
            ret = Q_ERR(ENOMEM);
            goto fail_builders;
        }
        size_t pos = ofs_glcmds;
        size_t gl_end = ofs_glcmds + (size_t)num_glcmds * 4u;
        uint32_t cur_mesh = 0;
        uint32_t strips_in_mesh = 0;

        while (cur_mesh < mesh_count && surf_strip_counts[cur_mesh] == 0)
            cur_mesh++;

        while (pos + 4u <= gl_end && cur_mesh < mesh_count) {
            int32_t cmd = (int32_t)RL32(bytes + pos);
            pos += 4u;
            if (cmd == 0)
                break;

            bool is_fan = (cmd < 0);
            uint32_t count = is_fan ? (uint32_t)(-(int64_t)cmd) : (uint32_t)cmd;
            if (count < 3u || count > 4096u || pos + (size_t)count * 12u > gl_end) {
                ret = Q_ERR_INVALID_FORMAT;
                goto fail_builders;
            }

            anox_mesh_builder_t *b = &builders[cur_mesh];
            for (uint32_t k = 0; k < count; k++) {
                float s = LongToFloat(RL32(bytes + pos + 0));
                float t = LongToFloat(RL32(bytes + pos + 4));
                uint32_t xyz_idx = RL32(bytes + pos + 8);
                pos += 12u;
                if (xyz_idx >= num_xyz) {
                    ret = Q_ERR_INVALID_FORMAT;
                    goto fail_builders;
                }
                if (!anox_builder_add_vert(b, (uint16_t)xyz_idx, s, t, &strip_v[k])) {
                    ret = Q_ERR(ENOMEM);
                    goto fail_builders;
                }
            }

            if (is_fan) {
                for (uint32_t k = 0; k + 2u < count; k++) {
                    if (!anox_builder_add_tri(b, strip_v[0], strip_v[k + 1u], strip_v[k + 2u])) {
                        ret = Q_ERR(ENOMEM);
                        goto fail_builders;
                    }
                }
            } else {
                for (uint32_t k = 0; k + 2u < count; k++) {
                    uint32_t a = (k & 1u) ? strip_v[k + 1u] : strip_v[k];
                    uint32_t bv = (k & 1u) ? strip_v[k] : strip_v[k + 1u];
                    uint32_t c = strip_v[k + 2u];
                    if (!anox_builder_add_tri(b, a, bv, c)) {
                        ret = Q_ERR(ENOMEM);
                        goto fail_builders;
                    }
                }
            }

            strips_in_mesh++;
            if (surf_strip_counts[cur_mesh] != 0xFFFFu &&
                strips_in_mesh >= surf_strip_counts[cur_mesh]) {
                cur_mesh++;
                strips_in_mesh = 0;
                while (cur_mesh < mesh_count && surf_strip_counts[cur_mesh] == 0)
                    cur_mesh++;
            }
        }
    } else {
        /* Fallback: decode ofs_tris + ofs_st directly as a single mesh. */
        if (num_tris == 0 || num_st == 0 || skinwidth == 0 || skinheight == 0 ||
            (uint64_t)ofs_st + (uint64_t)num_st * 4u > (uint64_t)len ||
            (uint64_t)ofs_tris + (uint64_t)num_tris * 12u > (uint64_t)len) {
            ret = Q_ERR_INVALID_FORMAT;
            goto fail_builders;
        }
        float inv_w = 1.0f / (float)skinwidth;
        float inv_h = 1.0f / (float)skinheight;
        anox_mesh_builder_t *b = &builders[0];
        for (uint32_t t = 0; t < num_tris; t++) {
            const byte *tp = bytes + ofs_tris + t * 12u;
            uint32_t idx[3];
            for (int k = 0; k < 3; k++) {
                uint16_t vi = RL16(tp + k * 2);
                uint16_t ti = RL16(tp + 6 + k * 2);
                if (vi >= num_xyz || ti >= num_st) {
                    ret = Q_ERR_INVALID_FORMAT;
                    goto fail_builders;
                }
                int16_t s_i = (int16_t)RL16(bytes + ofs_st + ti * 4u + 0);
                int16_t t_i = (int16_t)RL16(bytes + ofs_st + ti * 4u + 2);
                if (!anox_builder_add_vert(b, vi, (float)s_i * inv_w, (float)t_i * inv_h, &idx[k])) {
                    ret = Q_ERR(ENOMEM);
                    goto fail_builders;
                }
            }
            if (!anox_builder_add_tri(b, idx[0], idx[1], idx[2])) {
                ret = Q_ERR(ENOMEM);
                goto fail_builders;
            }
        }
    }

    /* Count non-empty surface meshes while preserving surface index -> skin mapping. */
    uint32_t valid_meshes = 0;
    for (uint32_t m = 0; m < mesh_count; m++) {
        if (builders[m].num_verts > 0 && builders[m].num_indices >= 3u)
            valid_meshes++;
    }
    if (valid_meshes == 0) {
        ret = Q_ERR_INVALID_FORMAT;
        goto fail_builders;
    }

    out->num_frames = num_frames;
    out->num_meshes = valid_meshes;
    out->frame_mins = (vec3_t *)calloc(num_frames, sizeof(vec3_t));
    out->frame_maxs = (vec3_t *)calloc(num_frames, sizeof(vec3_t));
    out->frame_radius = (float *)calloc(num_frames, sizeof(float));
    out->meshes = (anox_baked_mesh_t *)calloc(valid_meshes, sizeof(anox_baked_mesh_t));
    vec3_t *frame_xyz = (vec3_t *)malloc((size_t)num_xyz * sizeof(vec3_t));
    vec3_t *frame_nrm = (vec3_t *)malloc((size_t)num_xyz * sizeof(vec3_t));

    if (!out->frame_mins || !out->frame_maxs || !out->frame_radius || !out->meshes ||
        !frame_xyz || !frame_nrm) {
        free(frame_xyz);
        free(frame_nrm);
        Anox_FreeBakedModel(out);
        ret = Q_ERR(ENOMEM);
        goto fail_builders;
    }

    /* Allocate each baked mesh and populate UVs, indices, and skin name. */
    uint32_t mesh_map[64];
    uint32_t out_m = 0;
    for (uint32_t m = 0; m < mesh_count; m++) {
        if (builders[m].num_verts == 0 || builders[m].num_indices < 3u) {
            mesh_map[m] = UINT32_MAX;
            continue;
        }
        mesh_map[m] = out_m;
        anox_baked_mesh_t *dm = &out->meshes[out_m++];
        const anox_mesh_builder_t *b = &builders[m];

        dm->num_verts = b->num_verts;
        dm->num_tris = b->num_indices / 3u;
        dm->num_skins = 1u;
        uint64_t frame_vert_count = (uint64_t)num_frames * (uint64_t)dm->num_verts;
        uint64_t frame_vert_bytes = frame_vert_count * (uint64_t)sizeof(vec3_t);
        if (frame_vert_count > (UINT64_MAX / sizeof(vec3_t)) ||
            frame_vert_bytes > (256ull * 1024ull * 1024ull) ||
            frame_vert_bytes > SIZE_MAX) {
            free(frame_xyz);
            free(frame_nrm);
            Anox_FreeBakedModel(out);
            ret = Q_ERR_INVALID_FORMAT;
            goto fail_builders;
        }
        dm->skin_names = (char (*)[MAX_QPATH])calloc(1, MAX_QPATH);
        dm->positions = (vec3_t *)malloc((size_t)frame_vert_bytes);
        dm->normals = (vec3_t *)malloc((size_t)frame_vert_bytes);
        dm->tcoords = (vec2_t *)malloc((size_t)dm->num_verts * sizeof(vec2_t));
        dm->indices = (uint32_t *)malloc((size_t)b->num_indices * sizeof(uint32_t));
        if (!dm->skin_names || !dm->positions || !dm->normals || !dm->tcoords || !dm->indices) {
            free(frame_xyz);
            free(frame_nrm);
            Anox_FreeBakedModel(out);
            ret = Q_ERR(ENOMEM);
            goto fail_builders;
        }

        if (m < num_skins && raw_skins[m][0]) {
            Q_strlcpy(dm->skin_names[0], raw_skins[m], MAX_QPATH);
        } else if (num_skins > 0 && raw_skins[0][0]) {
            Q_strlcpy(dm->skin_names[0], raw_skins[0], MAX_QPATH);
        }

        for (uint32_t v = 0; v < dm->num_verts; v++) {
            dm->tcoords[v][0] = b->verts[v].s;
            dm->tcoords[v][1] = b->verts[v].t;
        }
        memcpy(dm->indices, b->indices, (size_t)b->num_indices * sizeof(uint32_t));
    }

    /* Decode every frame's vertices and compute clean-room smooth outward normals. */
    for (uint32_t f = 0; f < num_frames; f++) {
        const byte *fp = bytes + ofs_frames + (size_t)f * (size_t)framesize;
        anox_decode_frame_xyz(fp, ver_hi, num_xyz, frame_xyz);
        memset(frame_nrm, 0, (size_t)num_xyz * sizeof(vec3_t));

        vec3_t mins, maxs;
        ClearBounds(mins, maxs);
        for (uint32_t v = 0; v < num_xyz; v++)
            AddPointToBounds(frame_xyz[v], mins, maxs);
        VectorCopy(mins, out->frame_mins[f]);
        VectorCopy(maxs, out->frame_maxs[f]);
        out->frame_radius[f] = RadiusFromBounds(mins, maxs);

        /* Accumulate area-weighted outward face normals across all surfaces
         * (CW front-facing winding => Cross(c - a, b - a) points outward). */
        for (uint32_t m = 0; m < mesh_count; m++) {
            if (mesh_map[m] == UINT32_MAX)
                continue;
            const anox_mesh_builder_t *b = &builders[m];
            for (uint32_t i = 0; i + 2u < b->num_indices; i += 3u) {
                uint16_t ia = b->verts[b->indices[i + 0]].xyz_idx;
                uint16_t ib = b->verts[b->indices[i + 1]].xyz_idx;
                uint16_t ic = b->verts[b->indices[i + 2]].xyz_idx;
                vec3_t e1, e2, fn;
                VectorSubtract(frame_xyz[ic], frame_xyz[ia], e1);
                VectorSubtract(frame_xyz[ib], frame_xyz[ia], e2);
                CrossProduct(e1, e2, fn);
                VectorAdd(frame_nrm[ia], fn, frame_nrm[ia]);
                VectorAdd(frame_nrm[ib], fn, frame_nrm[ib]);
                VectorAdd(frame_nrm[ic], fn, frame_nrm[ic]);
            }
        }

        for (uint32_t v = 0; v < num_xyz; v++) {
            if (VectorNormalize(frame_nrm[v]) < 1e-6f) {
                frame_nrm[v][0] = 0.0f;
                frame_nrm[v][1] = 0.0f;
                frame_nrm[v][2] = 1.0f;
            }
        }

        for (uint32_t m = 0; m < mesh_count; m++) {
            uint32_t om = mesh_map[m];
            if (om == UINT32_MAX)
                continue;
            anox_baked_mesh_t *dm = &out->meshes[om];
            const anox_mesh_builder_t *b = &builders[m];
            size_t base = (size_t)f * (size_t)dm->num_verts;
            for (uint32_t v = 0; v < dm->num_verts; v++) {
                uint16_t xi = b->verts[v].xyz_idx;
                VectorCopy(frame_xyz[xi], dm->positions[base + v]);
                VectorCopy(frame_nrm[xi], dm->normals[base + v]);
            }
        }
    }

    free(frame_xyz);
    free(frame_nrm);

fail_builders:
    free(strip_v);
    for (uint32_t m = 0; m < mesh_count; m++)
        anox_builder_free(&builders[m]);
    free(builders);
    return ret;
}

int Anox_LoadMDABaked(const char *mda_path, const void *raw, size_t len,
                      anox_baked_model_t *out)
{
#if defined(FNTECH2_ANOX_NO_VFS)
    (void)mda_path;
    (void)raw;
    (void)len;
    if (out)
        memset(out, 0, sizeof(*out));
    return Q_ERR_FAILURE;
#else
    if (!raw || !out)
        return Q_ERR_INVALID_FORMAT;
    memset(out, 0, sizeof(*out));

    anox_mda_desc_t desc;
    if (!Anox_ParseMDA((const char *)raw, len, &desc))
        return Q_ERR_INVALID_FORMAT;

    char md2_path[MAX_QPATH];
    Q_strlcpy(md2_path, desc.basemodel, sizeof(md2_path));
    if (!FS_FileExists(md2_path) && Q_stricmpn(md2_path, "models/", 7) != 0) {
        char prefixed[MAX_QPATH];
        if (Q_snprintf(prefixed, sizeof(prefixed), "models/%s", desc.basemodel) < sizeof(prefixed) &&
            FS_FileExists(prefixed)) {
            Q_strlcpy(md2_path, prefixed, sizeof(md2_path));
        }
    }

    void *md2_raw = NULL;
    int md2_len = FS_LoadFile(md2_path, &md2_raw);
    if (md2_len <= 0 || !md2_raw) {
        if (md2_raw)
            FS_FreeFile(md2_raw);
        return md2_len < 0 ? md2_len : Q_ERR(ENOENT);
    }

    int ret = Anox_LoadMD2Baked(md2_path, md2_raw, (size_t)md2_len, out);
    FS_FreeFile(md2_raw);
    if (ret < 0)
        return ret;

    /* Apply MDA profile skin overrides per surface mesh. */
    for (uint32_t m = 0; m < out->num_meshes && m < desc.num_skins; m++) {
        const anox_mda_skin_t *ms = &desc.skins[m];
        anox_baked_mesh_t *dm = &out->meshes[m];
        if (ms->map_path[0]) {
            char resolved[MAX_QPATH];
            Anox_ResolveModelSkinPath(ms->map_path, mda_path ? mda_path : md2_path,
                                      resolved, sizeof(resolved));
            if (resolved[0] && dm->skin_names)
                Q_strlcpy(dm->skin_names[0], resolved, MAX_QPATH);
        }
        dm->alpha_test = ms->alpha_test;
        dm->additive = ms->additive;
        dm->no_cull = ms->no_cull;
    }

    return Q_ERR_SUCCESS;
#endif
}

/* =========================================================================
 * MD2 v15 Frame-Name Animation Scanner
 * ========================================================================= */

static void anox_track_anim(int frame, int *first, int *count)
{
    if (*count == 0) {
        *first = frame;
        *count = 1;
    } else if (frame == *first + *count) {
        (*count)++;
    }
}

bool Anox_ScanMD2AnimRanges(const void *raw, size_t len, anox_anim_ranges_t *out)
{
    if (!raw || len < ANOX_MD2_HEADER_SIZE || !out)
        return false;
    memset(out, 0, sizeof(*out));

    const byte *bytes = (const byte *)raw;
    uint32_t ident = RL32(bytes + 0);
    uint32_t version = RL32(bytes + 4);
    if (ident != MD2_IDENT || (version & 0xFFFFu) != ANOX_MD2_VERSION)
        return false;

    uint32_t framesize  = RL32(bytes + 16);
    uint32_t num_frames = RL32(bytes + 40);
    uint32_t ofs_frames = RL32(bytes + 56);
    if (framesize < 40u || num_frames == 0 ||
        (uint64_t)ofs_frames + (uint64_t)num_frames * (uint64_t)framesize > (uint64_t)len) {
        return false;
    }

    out->total_frames = (int)num_frames;
    for (uint32_t f = 0; f < num_frames; f++) {
        char fname[17];
        memcpy(fname, bytes + ofs_frames + (size_t)f * (size_t)framesize + 24u, 16u);
        fname[16] = '\0';

        if (!Q_stricmpn(fname, "amb", 3) || !Q_stricmpn(fname, "idle", 4) ||
            !Q_stricmpn(fname, "stand", 5) || !Q_stricmpn(fname, "wait", 4)) {
            anox_track_anim((int)f, &out->idle_first, &out->idle_count);
        } else if (!Q_stricmpn(fname, "walk", 4)) {
            anox_track_anim((int)f, &out->walk_first, &out->walk_count);
        } else if (!Q_stricmpn(fname, "run", 3)) {
            anox_track_anim((int)f, &out->run_first, &out->run_count);
        } else if (!Q_stricmpn(fname, "atak", 4) || !Q_stricmpn(fname, "att", 3) ||
                   !Q_stricmpn(fname, "hit", 3) || !Q_stricmpn(fname, "cast", 4)) {
            anox_track_anim((int)f, &out->attack_first, &out->attack_count);
        }
    }

    if (out->idle_count == 0) {
        out->idle_first = 0;
        out->idle_count = min((int)num_frames, 12);
    }
    if (out->walk_count == 0) {
        out->walk_first = out->idle_first;
        out->walk_count = out->idle_count;
    }
    if (out->run_count == 0) {
        out->run_first = out->walk_first;
        out->run_count = out->walk_count;
    }
    if (out->attack_count == 0) {
        out->attack_first = out->idle_first;
        out->attack_count = out->idle_count;
    }
    return true;
}
