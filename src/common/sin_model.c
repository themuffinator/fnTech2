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

#include "shared/shared.h"
#include "common/common.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "format/sin.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SIN_SBM_MAX_XYZ     16384u
#define SIN_SBM_MAX_ST      32768u
#define SIN_SBM_MAX_TRIS    16384u
#define SIN_SBM_MAX_GROUPS  64u
#define SIN_SAM_MAX_FRAMES  4096u

static void sin_strip_c_comments(char *buf)
{
    char *p = buf;
    while (*p) {
        if (p[0] == '/' && p[1] == '*') {
            p[0] = ' ';
            p[1] = ' ';
            p += 2;
            while (*p) {
                if (p[0] == '*' && p[1] == '/') {
                    p[0] = ' ';
                    p[1] = ' ';
                    p += 2;
                    break;
                }
                if (*p != '\n' && *p != '\r')
                    *p = ' ';
                p++;
            }
        } else if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n' && *p != '\r') {
                *p = ' ';
                p++;
            }
        } else {
            p++;
        }
    }
}

static bool sin_is_image_ext(const char *s)
{
    const char *ext = COM_FileExtension(s);
    if (!ext || !*ext)
        return false;
    return !Q_stricmp(ext, ".tga") || !Q_stricmp(ext, ".pcx") ||
           !Q_stricmp(ext, ".swl") || !Q_stricmp(ext, ".dds") ||
           !Q_stricmp(ext, ".png") || !Q_stricmp(ext, ".jpg");
}

static void sin_join_path(const char *base_dir, const char *rel, char *out, size_t out_size)
{
    if (!rel || !rel[0]) {
        out[0] = '\0';
        return;
    }
    if (!base_dir || !base_dir[0] || strchr(rel, '/') || strchr(rel, '\\')) {
        Q_strlcpy(out, rel, out_size);
    } else {
        Q_concat(out, out_size, base_dir, "/", rel);
    }
    FS_NormalizePath(out);
}

static int sin_tokenize_line(const char *line, char tokens[][MAX_QPATH], int max_tokens)
{
    int count = 0;
    const char *p = line;

    while (*p && count < max_tokens) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        if (!*p)
            break;

        size_t len = 0;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && *p != '\r' && *p != '\n') {
                if (len + 1 < MAX_QPATH)
                    tokens[count][len++] = *p;
                p++;
            }
            if (*p == '"')
                p++;
        } else if (*p == '{' || *p == '}') {
            tokens[count][len++] = *p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
                   *p != '{' && *p != '}') {
                if (len + 1 < MAX_QPATH)
                    tokens[count][len++] = *p;
                p++;
            }
        }
        tokens[count][len] = '\0';
        if (len > 0)
            count++;
    }
    return count;
}

typedef struct {
    int     group_id;
    char    name[64];
    int     flags;
    float   damage;
} sin_def_group_desc_t;

static bool sin_parse_sbm_groups(const byte *raw, size_t len, sin_baked_model_t *model)
{
    if (!raw || len < SIN_SBM_HEADER_SIZE)
        return false;

    uint32_t ident = RL32(raw + 0);
    uint32_t ver   = RL32(raw + 4);
    uint32_t nxyz  = RL32(raw + 8);
    uint32_t nst   = RL32(raw + 12);
    uint32_t ngrp  = RL32(raw + 16);
    uint32_t ost   = RL32(raw + 20);
    uint32_t oend  = RL32(raw + 24);

    if (ident != SIN_SBM_IDENT || ver != SIN_SBM_VERSION)
        return false;
    if (nxyz < 1 || nxyz > SIN_SBM_MAX_XYZ || nst < 1 || nst > SIN_SBM_MAX_ST)
        return false;
    if (ngrp < 1 || ngrp > SIN_SBM_MAX_GROUPS)
        return false;
    if (oend > len || (uint64_t)SIN_SBM_HEADER_SIZE + (uint64_t)ngrp * SIN_SBM_GROUP_SIZE > oend)
        return false;
    if ((uint64_t)ost + (uint64_t)nst * 8u > oend)
        return false;

    model->num_xyz = (int)nxyz;
    model->num_groups = (int)ngrp;
    model->groups = Z_Mallocz(sizeof(sin_baked_mesh_t) * ngrp);

    for (uint32_t g = 0; g < ngrp; g++) {
        size_t go = (size_t)SIN_SBM_HEADER_SIZE + (size_t)g * SIN_SBM_GROUP_SIZE;
        uint32_t gid    = RL32(raw + go + 0);
        uint32_t ntris  = RL32(raw + go + 4);
        uint32_t otris  = RL32(raw + go + 16);
        uint32_t gend   = RL32(raw + go + 20);

        if (ntris < 1 || ntris > SIN_SBM_MAX_TRIS)
            return false;
        uint64_t tri_abs = (uint64_t)go + (uint64_t)otris;
        uint64_t end_abs = (uint64_t)go + (uint64_t)gend;
        if (tri_abs > oend || end_abs > oend || tri_abs + (uint64_t)ntris * SIN_SBM_TRI_SIZE > oend)
            return false;

        sin_baked_mesh_t *gm = &model->groups[g];
        gm->group_id = (int)gid;
        gm->damage_multiplier = 1.0f;
        Q_snprintf(gm->group_name, sizeof(gm->group_name), "group_%u", gid);

        size_t max_verts = (size_t)ntris * 3u;
        uint16_t *v_xyz = Z_Malloc(max_verts * sizeof(uint16_t));
        uint16_t *v_st  = Z_Malloc(max_verts * sizeof(uint16_t));
        uint16_t *indices = Z_Malloc(max_verts * sizeof(uint16_t));
        uint16_t *raw_tris = Z_Malloc(max_verts * sizeof(uint16_t));
        size_t ht_cap = 64;
        while (ht_cap < max_verts * 2u)
            ht_cap <<= 1;
        size_t ht_mask = ht_cap - 1u;
        int32_t *ht = Z_Malloc(ht_cap * sizeof(int32_t));
        memset(ht, 0xFF, ht_cap * sizeof(int32_t));
        int unique_verts = 0;

        for (uint32_t t = 0; t < ntris; t++) {
            const byte *tp = raw + (size_t)tri_abs + (size_t)t * SIN_SBM_TRI_SIZE;
            for (int c = 0; c < 3; c++) {
                uint16_t xidx = RL16(tp + (size_t)c * 2u);
                uint16_t sidx = RL16(tp + 6u + (size_t)c * 2u);
                if (xidx >= nxyz || sidx >= nst) {
                    Z_Free(ht);
                    Z_Free(v_xyz);
                    Z_Free(v_st);
                    Z_Free(indices);
                    Z_Free(raw_tris);
                    return false;
                }
                raw_tris[t * 3u + (uint32_t)c] = xidx;

                uint32_t key = ((uint32_t)xidx << 16) | (uint32_t)sidx;
                size_t slot = ((key * 2654435761u) >> 16) & ht_mask;
                int found = -1;
                while (ht[slot] >= 0) {
                    int u = ht[slot];
                    if (v_xyz[u] == xidx && v_st[u] == sidx) {
                        found = u;
                        break;
                    }
                    slot = (slot + 1u) & ht_mask;
                }
                if (found < 0) {
                    if (unique_verts >= 65535) {
                        Z_Free(ht);
                        Z_Free(v_xyz);
                        Z_Free(v_st);
                        Z_Free(indices);
                        Z_Free(raw_tris);
                        return false;
                    }
                    found = unique_verts++;
                    v_xyz[found] = xidx;
                    v_st[found] = sidx;
                    ht[slot] = found;
                }
                indices[t * 3u + (uint32_t)c] = (uint16_t)found;
            }
        }
        Z_Free(ht);

        gm->num_verts = unique_verts;
        gm->num_tris = (int)ntris;
        gm->num_indices = (int)(ntris * 3u);
        gm->indices = indices;
        gm->raw_tris_xyz = raw_tris;
        gm->vert_map = Z_Malloc((size_t)unique_verts * sizeof(uint16_t));
        gm->texcoords = Z_Malloc((size_t)unique_verts * 2u * sizeof(float));

        for (int u = 0; u < unique_verts; u++) {
            gm->vert_map[u] = v_xyz[u];
            const byte *stp = raw + ost + (size_t)v_st[u] * 8u;
            gm->texcoords[u * 2 + 0] = LongToFloat(RL32(stp + 0));
            gm->texcoords[u * 2 + 1] = LongToFloat(RL32(stp + 4));
        }

        Z_Free(v_xyz);
        Z_Free(v_st);
    }

    return true;
}

typedef struct {
    char                path[MAX_QPATH];
    int                 first_frame;
    int                 num_frames;
    float               total_time;
    vec3_t              delta;
} sin_loaded_sam_t;

static bool sin_append_sam_frames(const byte *raw, size_t len, sin_baked_model_t *model,
                                  int *frame_cap, sin_loaded_sam_t *out_sam)
{
    if (!raw || len < SIN_SAM_HEADER_SIZE)
        return false;

    uint32_t ident = RL32(raw + 0);
    uint32_t ver   = RL32(raw + 4);
    if (ident != SIN_SAM_IDENT || ver != SIN_SAM_VERSION)
        return false;

    vec3_t delta;
    delta[0] = LongToFloat(RL32(raw + 96));
    delta[1] = LongToFloat(RL32(raw + 100));
    delta[2] = LongToFloat(RL32(raw + 104));
    float total_time = LongToFloat(RL32(raw + 108));
    uint32_t nxyz = RL32(raw + 112);
    uint32_t nframes = RL32(raw + 116);
    uint32_t oframes = RL32(raw + 120);
    uint32_t oend = RL32(raw + 124);

    if ((int)nxyz != model->num_xyz || nframes < 1 || nframes > SIN_SAM_MAX_FRAMES)
        return false;
    if (oend > len || oframes >= oend)
        return false;
    if ((uint64_t)oframes + (uint64_t)nframes * SIN_SAM_FRAME_SIZE > oend)
        return false;

    /* Pre-validate every frame's vertex slice before growing or mutating model->frames. */
    size_t vbytes = (size_t)nxyz * 4u;
    for (uint32_t fi = 0; fi < nframes; fi++) {
        uint64_t fh_ofs = (uint64_t)oframes + (uint64_t)fi * SIN_SAM_FRAME_SIZE;
        const byte *fh = raw + (size_t)fh_ofs;
        uint32_t overts = RL32(fh + 40);
        if ((uint64_t)overts > oend || fh_ofs > oend - (uint64_t)overts)
            return false;
        uint64_t vabs = fh_ofs + (uint64_t)overts;
        if ((uint64_t)vbytes > oend - vabs)
            return false;
    }

    int start_frame = model->num_frames;
    int needed = start_frame + (int)nframes;
    if (needed > *frame_cap) {
        int new_cap = *frame_cap ? *frame_cap * 2 : 64;
        while (new_cap < needed)
            new_cap *= 2;
        sin_baked_frame_t *nf = Z_Mallocz((size_t)new_cap * sizeof(*nf));
        if (model->frames) {
            memcpy(nf, model->frames, (size_t)model->num_frames * sizeof(*nf));
            Z_Free(model->frames);
        }
        model->frames = nf;
        *frame_cap = new_cap;
    }

    for (uint32_t fi = 0; fi < nframes; fi++) {
        uint64_t fh_ofs = (uint64_t)oframes + (uint64_t)fi * SIN_SAM_FRAME_SIZE;
        const byte *fh = raw + (size_t)fh_ofs;
        uint32_t overts = RL32(fh + 40);
        /* In SiN SAM v1, each frame's ofs_verts is relative to that frame header's offset. */
        uint64_t vabs = fh_ofs + (uint64_t)overts;

        sin_baked_frame_t *df = &model->frames[start_frame + (int)fi];
        df->delta[0]     = LongToFloat(RL32(fh + 0));
        df->delta[1]     = LongToFloat(RL32(fh + 4));
        df->delta[2]     = LongToFloat(RL32(fh + 8));
        df->time         = LongToFloat(RL32(fh + 12));
        df->scale[0]     = LongToFloat(RL32(fh + 16));
        df->scale[1]     = LongToFloat(RL32(fh + 20));
        df->scale[2]     = LongToFloat(RL32(fh + 24));
        df->translate[0] = LongToFloat(RL32(fh + 28));
        df->translate[1] = LongToFloat(RL32(fh + 32));
        df->translate[2] = LongToFloat(RL32(fh + 36));
        df->packed_verts = Z_Malloc(vbytes);
        memcpy(df->packed_verts, raw + (size_t)vabs, vbytes);

        ClearBounds(df->mins, df->maxs);
        for (uint32_t v = 0; v < nxyz; v++) {
            const byte *pv = df->packed_verts + (size_t)v * 4u;
            vec3_t p;
            p[0] = ((float)pv[0] * df->scale[0] + df->translate[0]) * model->scale + model->origin[0];
            p[1] = ((float)pv[1] * df->scale[1] + df->translate[1]) * model->scale + model->origin[1];
            p[2] = ((float)pv[2] * df->scale[2] + df->translate[2]) * model->scale + model->origin[2];
            AddPointToBounds(p, df->mins, df->maxs);
        }
        df->radius = RadiusFromBounds(df->mins, df->maxs);
        AddPointToBounds(df->mins, model->mins, model->maxs);
        AddPointToBounds(df->maxs, model->mins, model->maxs);
    }

    model->num_frames = needed;
    model->radius = RadiusFromBounds(model->mins, model->maxs);

    out_sam->first_frame = start_frame;
    out_sam->num_frames = (int)nframes;
    out_sam->total_time = total_time > 0.0f ? total_time : (float)nframes * 0.1f;
    VectorCopy(delta, out_sam->delta);
    return true;
}

static void sin_add_cmd(sin_baked_model_t *model, int *cmd_cap, int anim_idx,
                        int frame_idx, bool is_server, char tokens[][MAX_QPATH],
                        int first_arg, int num_tokens)
{
    int nargs = num_tokens - first_arg;
    if (nargs <= 0)
        return;
    if (nargs > SIN_MAX_CMD_ARGS)
        nargs = SIN_MAX_CMD_ARGS;

    if (model->num_cmds >= *cmd_cap) {
        int new_cap = *cmd_cap ? *cmd_cap * 2 : 32;
        sin_baked_cmd_t *nc = Z_Mallocz((size_t)new_cap * sizeof(*nc));
        if (model->cmds) {
            memcpy(nc, model->cmds, (size_t)model->num_cmds * sizeof(*nc));
            Z_Free(model->cmds);
        }
        model->cmds = nc;
        *cmd_cap = new_cap;
    }

    sin_baked_cmd_t *cmd = &model->cmds[model->num_cmds++];
    cmd->anim_index = anim_idx;
    cmd->frame_index = frame_idx;
    cmd->is_server = is_server;
    cmd->num_args = nargs;
    for (int i = 0; i < nargs; i++)
        cmd->args[i] = Z_CopyString(tokens[first_arg + i]);
}

bool Sin_LoadBakedModelFromMemory(const char *path, const byte *raw, size_t len, sin_baked_model_t **out_model)
{
    if (!path || !raw || len < 4 || !out_model)
        return false;
    *out_model = NULL;

    sin_baked_model_t *model = Z_Mallocz(sizeof(*model));
    Q_strlcpy(model->name, path, sizeof(model->name));
    model->scale = 1.0f;
    ClearBounds(model->mins, model->maxs);

    uint32_t magic = RL32(raw);

    // Case 1: standalone .sbm file
    if (magic == SIN_SBM_IDENT) {
        if (!sin_parse_sbm_groups(raw, len, model)) {
            Sin_FreeBakedModel(model);
            return false;
        }
        Q_strlcpy(model->sbm_path, path, sizeof(model->sbm_path));

        // Try companion .sam with the same stem
        char sam_path[MAX_QPATH];
        COM_StripExtension(sam_path, path, sizeof(sam_path));
        Q_strlcat(sam_path, ".sam", sizeof(sam_path));
        byte *sam_raw = NULL;
        int sam_len = FS_LoadFile(sam_path, (void **)&sam_raw);
        int frame_cap = 0;
        if (sam_raw && sam_len >= SIN_SAM_HEADER_SIZE) {
            sin_loaded_sam_t loaded_sam;
            memset(&loaded_sam, 0, sizeof(loaded_sam));
            if (sin_append_sam_frames(sam_raw, (size_t)sam_len, model, &frame_cap, &loaded_sam)) {
                model->anims = Z_Mallocz(sizeof(sin_baked_anim_t));
                model->num_anims = 1;
                Q_strlcpy(model->anims[0].name, "idle", sizeof(model->anims[0].name));
                Q_strlcpy(model->anims[0].sam_path, sam_path, sizeof(model->anims[0].sam_path));
                model->anims[0].first_frame = loaded_sam.first_frame;
                model->anims[0].num_frames = loaded_sam.num_frames;
                model->anims[0].total_time = loaded_sam.total_time;
                VectorCopy(loaded_sam.delta, model->anims[0].delta);
            }
        }
        if (sam_raw)
            FS_FreeFile(sam_raw);

        if (model->num_frames == 0) {
            // Synthesize 1 rest frame so bounds/renderers always have >= 1 frame
            if (model->frames) {
                Z_Free(model->frames);
                model->frames = NULL;
            }
            model->frames = Z_Mallocz(sizeof(sin_baked_frame_t));
            model->num_frames = 1;
            model->frames[0].scale[0] = 1.0f;
            model->frames[0].scale[1] = 1.0f;
            model->frames[0].scale[2] = 1.0f;
            model->frames[0].packed_verts = Z_Mallocz((size_t)model->num_xyz * 4u);
            VectorSet(model->frames[0].mins, -16, -16, -16);
            VectorSet(model->frames[0].maxs,  16,  16,  16);
            model->frames[0].radius = 28.0f;
            VectorCopy(model->frames[0].mins, model->mins);
            VectorCopy(model->frames[0].maxs, model->maxs);
            model->radius = 28.0f;
        }

        *out_model = model;
        return true;
    }

    // Case 2: SDEF (.def) model definition file
    if (memcmp(raw, "SDEF", 4) != 0) {
        Sin_FreeBakedModel(model);
        return false;
    }

    char *text = Z_Malloc(len + 1);
    memcpy(text, raw, len);
    text[len] = '\0';
    sin_strip_c_comments(text);

    sin_def_group_desc_t group_descs[SIN_MAX_MODEL_GROUPS];
    int num_group_descs = 0;

    sin_baked_skin_t *skins = Z_Mallocz(sizeof(*skins) * SIN_MAX_MODEL_SKINS);
    sin_baked_anim_t *anims = Z_Mallocz(sizeof(*anims) * SIN_MAX_MODEL_ANIMS);
    sin_baked_bone_t *bones = Z_Mallocz(sizeof(*bones) * SIN_MAX_MODEL_BONES);
    sin_baked_alias_t *aliases = Z_Mallocz(sizeof(*aliases) * SIN_MAX_MODEL_ALIASES);
    int num_skins = 0, num_anims = 0, num_bones = 0, num_aliases = 0;
    int cmd_cap = 0;

    enum { SEC_DECL = 0, SEC_PRECACHE, SEC_INIT, SEC_MAIN } section = SEC_DECL;
    int cur_main_anim = -1;
    int brace_depth = 0;

    char *cursor = text;
    // Skip SDEF magic line
    while (*cursor && *cursor != '\n')
        cursor++;
    if (*cursor == '\n')
        cursor++;

    while (*cursor) {
        char *line = cursor;
        while (*cursor && *cursor != '\n')
            cursor++;
        if (*cursor == '\n')
            *cursor++ = '\0';

        char tok[40][MAX_QPATH];
        int ntok = sin_tokenize_line(line, tok, 40);
        if (ntok == 0)
            continue;

        if (!Q_stricmp(tok[0], "!precache:")) {
            section = SEC_PRECACHE;
            continue;
        }
        if (!Q_stricmp(tok[0], "!init:")) {
            section = SEC_INIT;
            continue;
        }
        if (!Q_stricmp(tok[0], "!main:")) {
            section = SEC_MAIN;
            cur_main_anim = -1;
            brace_depth = 0;
            continue;
        }

        if (section == SEC_DECL) {
            if (!Q_stricmp(tok[0], "path") && ntok >= 2) {
                Q_strlcpy(model->base_path, tok[1], sizeof(model->base_path));
                FS_NormalizePath(model->base_path);
            } else if (!Q_stricmp(tok[0], "scale") && ntok >= 2) {
                float s = (float)atof(tok[1]);
                if (s > 0.0f && s < 1000.0f)
                    model->scale = s;
            } else if (!Q_stricmp(tok[0], "origin") && ntok >= 4) {
                model->origin[0] = (float)atof(tok[1]);
                model->origin[1] = (float)atof(tok[2]);
                model->origin[2] = (float)atof(tok[3]);
            } else if (!Q_stricmp(tok[0], "id") && ntok >= 4) {
                int gid = atoi(tok[1]);
                sin_def_group_desc_t *gd = NULL;
                if (num_group_descs < SIN_MAX_MODEL_GROUPS) {
                    gd = &group_descs[num_group_descs++];
                    memset(gd, 0, sizeof(*gd));
                    gd->group_id = gid;
                    gd->damage = 1.0f;
                }
                for (int ti = 2; ti < ntok; ti++) {
                    if (!Q_stricmp(tok[ti], "group") && ti + 1 < ntok) {
                        if (gd)
                            Q_strlcpy(gd->name, tok[ti + 1], sizeof(gd->name));
                        ti++;
                    } else if ((!Q_stricmp(tok[ti], "damage") ||
                                !Q_stricmp(tok[ti], "damagemultiplier")) && ti + 1 < ntok) {
                        if (gd)
                            gd->damage = (float)atof(tok[ti + 1]);
                        ti++;
                    } else if (!Q_stricmp(tok[ti], "bone") && ti + 1 < ntok) {
                        if (num_bones < SIN_MAX_MODEL_BONES) {
                            sin_baked_bone_t *bn = &bones[num_bones++];
                            memset(bn, 0, sizeof(*bn));
                            Q_strlcpy(bn->name, tok[ti + 1], sizeof(bn->name));
                            if (gd)
                                Q_strlcpy(bn->group_name, gd->name, sizeof(bn->group_name));
                            bn->group_index = gid;
                            bn->tri_num = 0;
                            if (ti + 4 < ntok) {
                                bn->orientation[0] = (float)atof(tok[ti + 2]);
                                bn->orientation[1] = (float)atof(tok[ti + 3]);
                                bn->orientation[2] = (float)atof(tok[ti + 4]);
                                ti += 3;
                            }
                        }
                        ti++;
                    } else if (gd) {
                        if (!Q_stricmp(tok[ti], "fullbright")) gd->flags |= 0x0004;
                        else if (!Q_stricmp(tok[ti], "nodraw")) gd->flags |= 0x0080;
                        else if (!Q_stricmp(tok[ti], "translucent33")) gd->flags |= 0x0020;
                        else if (!Q_stricmp(tok[ti], "translucent66")) gd->flags |= 0x0040;
                        else if (!Q_stricmp(tok[ti], "masked")) gd->flags |= 0x4000;
                        else if (!Q_stricmp(tok[ti], "twosided")) gd->flags |= 0x8000;
                        else if (!Q_stricmp(tok[ti], "ricochet")) gd->flags |= 0x1000;
                    }
                }
            } else if (!Q_stricmp(tok[0], "hd_id")) {
                // SiN Reloaded optional HD mapping directive
                continue;
            } else if (COM_FileExtension(tok[0]) && !Q_stricmp(COM_FileExtension(tok[0]), ".sbm")) {
                sin_join_path(model->base_path, tok[0], model->sbm_path, sizeof(model->sbm_path));
            } else if (ntok >= 2 && COM_FileExtension(tok[1]) &&
                       !Q_stricmp(COM_FileExtension(tok[1]), ".sam")) {
                if (num_anims < SIN_MAX_MODEL_ANIMS) {
                    sin_baked_anim_t *an = &anims[num_anims++];
                    Q_strlcpy(an->name, tok[0], sizeof(an->name));
                    sin_join_path(model->base_path, tok[1], an->sam_path, sizeof(an->sam_path));
                }
            } else if (ntok >= 2 && sin_is_image_ext(tok[1])) {
                if (num_skins < SIN_MAX_MODEL_SKINS) {
                    sin_baked_skin_t *sk = &skins[num_skins++];
                    Q_strlcpy(sk->name, tok[0], sizeof(sk->name));
                    sin_join_path(model->base_path, tok[1], sk->path, sizeof(sk->path));
                }
            }
        } else if (section == SEC_PRECACHE) {
            if (ntok >= 4 && (!Q_stricmp(tok[0], "server") || !Q_stricmp(tok[0], "client")) &&
                !Q_stricmp(tok[1], "aliascache")) {
                if (num_aliases < SIN_MAX_MODEL_ALIASES) {
                    sin_baked_alias_t *al = &aliases[num_aliases++];
                    al->is_server = !Q_stricmp(tok[0], "server");
                    Q_strlcpy(al->alias, tok[2], sizeof(al->alias));
                    Q_strlcpy(al->target, tok[3], sizeof(al->target));
                    al->weight = (ntok >= 5) ? (float)atof(tok[4]) : 1.0f;
                    if (al->weight <= 0.0f)
                        al->weight = 1.0f;
                }
            }
        } else if (section == SEC_INIT) {
            if (ntok >= 4 && (!Q_stricmp(tok[0], "server") || !Q_stricmp(tok[0], "client")) &&
                (!Q_stricmp(tok[1], "alias") || !Q_stricmp(tok[1], "aliascache"))) {
                if (num_aliases < SIN_MAX_MODEL_ALIASES) {
                    sin_baked_alias_t *al = &aliases[num_aliases++];
                    al->is_server = !Q_stricmp(tok[0], "server");
                    Q_strlcpy(al->alias, tok[2], sizeof(al->alias));
                    Q_strlcpy(al->target, tok[3], sizeof(al->target));
                    al->weight = (ntok >= 5) ? (float)atof(tok[4]) : 1.0f;
                    if (al->weight <= 0.0f)
                        al->weight = 1.0f;
                }
            }
            if (ntok >= 2 && (!Q_stricmp(tok[0], "server") || !Q_stricmp(tok[0], "client"))) {
                bool is_srv = !Q_stricmp(tok[0], "server");
                sin_add_cmd(model, &cmd_cap, -1, -1, is_srv, tok, 1, ntok);
            }
        } else if (section == SEC_MAIN) {
            if (ntok == 1 && !strcmp(tok[0], "{")) {
                brace_depth++;
            } else if (ntok == 1 && !strcmp(tok[0], "}")) {
                if (brace_depth > 0)
                    brace_depth--;
                if (brace_depth == 0)
                    cur_main_anim = -1;
            } else if (brace_depth == 0) {
                cur_main_anim = -1;
                for (int a = 0; a < num_anims; a++) {
                    if (!Q_stricmp(anims[a].name, tok[0])) {
                        cur_main_anim = a;
                        break;
                    }
                }
                if (ntok >= 2 && !strcmp(tok[1], "{"))
                    brace_depth++;
            } else if (cur_main_anim >= 0 && ntok >= 3) {
                int fnum = -1;
                int role_idx = 1;
                if (!Q_stricmp(tok[0], "entry"))
                    fnum = 0;
                else if (!Q_stricmp(tok[0], "exit") || !Q_stricmp(tok[0], "every"))
                    fnum = -1;
                else if (isdigit((unsigned char)tok[0][0]))
                    fnum = atoi(tok[0]);
                else
                    role_idx = 0;

                if (role_idx < ntok &&
                    (!Q_stricmp(tok[role_idx], "server") || !Q_stricmp(tok[role_idx], "client"))) {
                    bool is_srv = !Q_stricmp(tok[role_idx], "server");
                    sin_add_cmd(model, &cmd_cap, cur_main_anim, fnum, is_srv,
                                tok, role_idx + 1, ntok);
                }
            }
        }
    }

    Z_Free(text);

    if (!model->sbm_path[0]) {
        Z_Free(skins);
        Z_Free(anims);
        Z_Free(bones);
        Z_Free(aliases);
        Sin_FreeBakedModel(model);
        return false;
    }

    // Load base SBM geometry
    byte *sbm_raw = NULL;
    int sbm_len = FS_LoadFile(model->sbm_path, (void **)&sbm_raw);
    if (!sbm_raw || sbm_len < SIN_SBM_HEADER_SIZE ||
        !sin_parse_sbm_groups(sbm_raw, (size_t)sbm_len, model)) {
        if (sbm_raw)
            FS_FreeFile(sbm_raw);
        Z_Free(skins);
        Z_Free(anims);
        Z_Free(bones);
        Z_Free(aliases);
        Sin_FreeBakedModel(model);
        return false;
    }
    FS_FreeFile(sbm_raw);

    // Apply SDEF group metadata (names, damage multipliers, flags) to SBM groups
    for (int g = 0; g < model->num_groups; g++) {
        sin_baked_mesh_t *gm = &model->groups[g];
        for (int d = 0; d < num_group_descs; d++) {
            if (group_descs[d].group_id == gm->group_id) {
                if (group_descs[d].name[0])
                    Q_strlcpy(gm->group_name, group_descs[d].name, sizeof(gm->group_name));
                gm->damage_multiplier = group_descs[d].damage;
                gm->group_flags = group_descs[d].flags;
                break;
            }
        }
    }

    // Resolve bone group_index from SBM group_id to 0-based mesh index
    for (int b = 0; b < num_bones; b++) {
        int raw_gid = bones[b].group_index;
        bones[b].group_index = 0;
        for (int g = 0; g < model->num_groups; g++) {
            if (model->groups[g].group_id == raw_gid) {
                bones[b].group_index = g;
                break;
            }
        }
    }

    // Load all unique SAM animation files referenced by SDEF
    sin_loaded_sam_t *loaded_sams = Z_Mallocz(sizeof(*loaded_sams) * (size_t)(num_anims + 1));
    int num_loaded_sams = 0;
    int frame_cap = 0;

    for (int a = 0; a < num_anims; a++) {
        int found = -1;
        for (int s = 0; s < num_loaded_sams; s++) {
            if (!Q_stricmp(loaded_sams[s].path, anims[a].sam_path)) {
                found = s;
                break;
            }
        }
        if (found < 0) {
            byte *sam_raw = NULL;
            int sam_len = FS_LoadFile(anims[a].sam_path, (void **)&sam_raw);
            if (sam_raw && sam_len >= SIN_SAM_HEADER_SIZE) {
                sin_loaded_sam_t *ls = &loaded_sams[num_loaded_sams];
                Q_strlcpy(ls->path, anims[a].sam_path, sizeof(ls->path));
                if (sin_append_sam_frames(sam_raw, (size_t)sam_len, model, &frame_cap, ls)) {
                    found = num_loaded_sams++;
                }
            }
            if (sam_raw)
                FS_FreeFile(sam_raw);
        }

        if (found >= 0) {
            anims[a].first_frame = loaded_sams[found].first_frame;
            anims[a].num_frames = loaded_sams[found].num_frames;
            anims[a].total_time = loaded_sams[found].total_time;
            VectorCopy(loaded_sams[found].delta, anims[a].delta);
        }
    }
    Z_Free(loaded_sams);

    if (model->num_frames == 0) {
        if (model->frames) {
            Z_Free(model->frames);
            model->frames = NULL;
        }
        model->frames = Z_Mallocz(sizeof(sin_baked_frame_t));
        model->num_frames = 1;
        model->frames[0].scale[0] = 1.0f;
        model->frames[0].scale[1] = 1.0f;
        model->frames[0].scale[2] = 1.0f;
        model->frames[0].packed_verts = Z_Mallocz((size_t)model->num_xyz * 4u);
        VectorSet(model->frames[0].mins, -16, -16, -16);
        VectorSet(model->frames[0].maxs,  16,  16,  16);
        model->frames[0].radius = 28.0f;
        VectorCopy(model->frames[0].mins, model->mins);
        VectorCopy(model->frames[0].maxs, model->maxs);
        model->radius = 28.0f;
    }

    model->num_skins = num_skins;
    model->skins = num_skins ? Z_Malloc(sizeof(*skins) * (size_t)num_skins) : NULL;
    if (model->skins)
        memcpy(model->skins, skins, sizeof(*skins) * (size_t)num_skins);

    model->num_anims = num_anims;
    model->anims = num_anims ? Z_Malloc(sizeof(*anims) * (size_t)num_anims) : NULL;
    if (model->anims)
        memcpy(model->anims, anims, sizeof(*anims) * (size_t)num_anims);

    model->num_bones = num_bones;
    model->bones = num_bones ? Z_Malloc(sizeof(*bones) * (size_t)num_bones) : NULL;
    if (model->bones)
        memcpy(model->bones, bones, sizeof(*bones) * (size_t)num_bones);

    model->num_aliases = num_aliases;
    model->aliases = num_aliases ? Z_Malloc(sizeof(*aliases) * (size_t)num_aliases) : NULL;
    if (model->aliases)
        memcpy(model->aliases, aliases, sizeof(*aliases) * (size_t)num_aliases);

    Z_Free(skins);
    Z_Free(anims);
    Z_Free(bones);
    Z_Free(aliases);

    *out_model = model;
    return true;
}

bool Sin_LoadBakedModel(const char *path, sin_baked_model_t **out_model)
{
    if (!path || !path[0] || !out_model)
        return false;

    char resolved[MAX_QPATH];
    Sin_ResolveModelPath(path, resolved, sizeof(resolved));

    byte *raw = NULL;
    int len = FS_LoadFile(resolved, (void **)&raw);
    if (!raw || len < 4) {
        if (raw)
            FS_FreeFile(raw);
        return false;
    }

    bool ok = Sin_LoadBakedModelFromMemory(resolved, raw, (size_t)len, out_model);
    FS_FreeFile(raw);
    return ok;
}

void Sin_FreeBakedModel(sin_baked_model_t *model)
{
    if (!model)
        return;

    if (model->groups) {
        for (int g = 0; g < model->num_groups; g++) {
            Z_Free(model->groups[g].indices);
            Z_Free(model->groups[g].texcoords);
            Z_Free(model->groups[g].vert_map);
            Z_Free(model->groups[g].raw_tris_xyz);
        }
        Z_Free(model->groups);
    }
    if (model->frames) {
        for (int f = 0; f < model->num_frames; f++)
            Z_Free(model->frames[f].packed_verts);
        Z_Free(model->frames);
    }
    if (model->cmds) {
        for (int c = 0; c < model->num_cmds; c++) {
            for (int a = 0; a < model->cmds[c].num_args; a++)
                Z_Free(model->cmds[c].args[a]);
        }
        Z_Free(model->cmds);
    }
    Z_Free(model->anims);
    Z_Free(model->skins);
    Z_Free(model->bones);
    Z_Free(model->aliases);
    Z_Free(model);
}

void Sin_EvaluateVertex(const sin_baked_model_t *model, int frame_idx, int xyz_idx,
                        vec3_t out_pos, vec3_t out_normal)
{
    if (!model || !model->frames || model->num_frames <= 0 ||
        xyz_idx < 0 || xyz_idx >= model->num_xyz) {
        if (out_pos)
            VectorClear(out_pos);
        if (out_normal)
            VectorSet(out_normal, 0, 0, 1);
        return;
    }

    if (frame_idx < 0 || frame_idx >= model->num_frames)
        frame_idx = 0;

    const sin_baked_frame_t *fr = &model->frames[frame_idx];
    const byte *pv = fr->packed_verts + (size_t)xyz_idx * 4u;

    if (out_pos) {
        out_pos[0] = ((float)pv[0] * fr->scale[0] + fr->translate[0]) * model->scale + model->origin[0];
        out_pos[1] = ((float)pv[1] * fr->scale[1] + fr->translate[1]) * model->scale + model->origin[1];
        out_pos[2] = ((float)pv[2] * fr->scale[2] + fr->translate[2]) * model->scale + model->origin[2];
    }

    if (out_normal) {
        unsigned nidx = pv[3];
        if (nidx < NUMVERTEXNORMALS) {
            VectorCopy(bytedirs[nidx], out_normal);
        } else {
            VectorSet(out_normal, 0, 0, 1);
        }
    }
}

bool Sin_ComputeBoneTransform(const sin_baked_model_t *model, int group_idx, int tri_num,
                              const vec3_t orientation, int anim, int frame, float scale,
                              vec3_t out_trans[3], vec3_t out_pos)
{
    if (!model || group_idx < 0 || group_idx >= model->num_groups)
        return false;

    const sin_baked_mesh_t *gm = &model->groups[group_idx];
    if (!gm->raw_tris_xyz || tri_num < 0 || tri_num >= gm->num_tris)
        return false;

    int lin_frame = frame;
    if (anim >= 0 && anim < model->num_anims && model->anims[anim].num_frames > 0) {
        int clamped = frame;
        if (clamped < 0) clamped = 0;
        if (clamped >= model->anims[anim].num_frames) clamped = model->anims[anim].num_frames - 1;
        lin_frame = model->anims[anim].first_frame + clamped;
    }
    if (lin_frame < 0 || lin_frame >= model->num_frames)
        lin_frame = 0;

    vec3_t v[3], ntmp;
    for (int c = 0; c < 3; c++) {
        Sin_EvaluateVertex(model, lin_frame, gm->raw_tris_xyz[tri_num * 3 + c], v[c], ntmp);
        if (scale > 0.0f && scale != 1.0f)
            VectorScale(v[c], scale, v[c]);
    }

    // Build orthonormal triangle frame
    vec3_t e1, e2, fwd, right, up;
    VectorSubtract(v[1], v[0], e1);
    VectorSubtract(v[2], v[0], e2);
    if (VectorNormalize2(e1, fwd) < 1e-6f)
        VectorSet(fwd, 1, 0, 0);
    CrossProduct(fwd, e2, up);
    if (VectorNormalize(up) < 1e-6f)
        VectorSet(up, 0, 0, 1);
    CrossProduct(up, fwd, right);
    VectorNormalize(right);

    vec3_t base_mat[3];
    VectorCopy(fwd, base_mat[0]);
    VectorCopy(right, base_mat[1]);
    VectorCopy(up, base_mat[2]);

    if (orientation && (orientation[0] != 0.0f || orientation[1] != 0.0f || orientation[2] != 0.0f)) {
        vec3_t rot_mat[3];
        AnglesToAxis(orientation, rot_mat);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                out_trans[r][c] = base_mat[r][0] * rot_mat[0][c] +
                                  base_mat[r][1] * rot_mat[1][c] +
                                  base_mat[r][2] * rot_mat[2][c];
            }
        }
    } else {
        memcpy(out_trans, base_mat, sizeof(base_mat));
    }

    out_pos[0] = (v[0][0] + v[1][0] + v[2][0]) * (1.0f / 3.0f);
    out_pos[1] = (v[0][1] + v[1][1] + v[2][1]) * (1.0f / 3.0f);
    out_pos[2] = (v[0][2] + v[1][2] + v[2][2]) * (1.0f / 3.0f);
    return true;
}
