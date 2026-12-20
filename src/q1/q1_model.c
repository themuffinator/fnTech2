/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/q1_model.h"
#include "q1/h2_defs.h"
#include "q1/q1_bsp.h"
#include "q1/q1_wad.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/error.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/zone.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define Q1_MAX_MDL_VERTS    4096
#define Q1_MAX_MDL_TRIS     8192
#define Q1_MAX_MDL_FRAMES   2048
#define Q1_MAX_MDL_SKINS    256
#define Q1_MAX_SKIN_DIM     2048
#define Q1_MAX_SPR_FRAMES   256
#define Q1_MAX_SPR_DIM      2048
#define Q1_MAX_META_MODELS  512
#define Q1_MAX_GROUP_SUB    64

#define Q1_FRAME_FLAG_AXE   BIT(0)
#define Q1_FRAME_FLAG_DEATH BIT(1)

typedef struct {
    int     first_flat;
    int     count;
    float   intervals[Q1_MAX_GROUP_SUB];
} q1_group_range_t;

typedef struct {
    char                name[MAX_QPATH];
    int                 flags;
    int                 num_pose_groups;
    q1_group_range_t    *pose_groups;
    int                 num_skin_groups;
    q1_group_range_t    *skin_groups;
    int                 num_flat_frames;
    uint8_t             *frame_flags;
    bool                has_weapon_submeshes;
    int8_t              gun_mesh_index;
    int8_t              axe_mesh_index;
    int                 skin_w;
    int                 skin_h;
    int                 num_indexed_skins;
    byte                **indexed_skins;
    bool                has_muzzle_tip;
    vec3_t              muzzle_tip;
} q1_model_meta_t;

static q1_model_meta_t  q1_meta[Q1_MAX_META_MODELS];
static int              q1_num_meta;

static void Q1_ModelMeta_FreeSkins(q1_model_meta_t *m)
{
    if (!m) return;
    if (m->indexed_skins) {
        for (int s = 0; s < m->num_indexed_skins; s++) {
            Z_Freep(&m->indexed_skins[s]);
        }
        Z_Freep(&m->indexed_skins);
    }
    m->num_indexed_skins = 0;
    m->skin_w = 0;
    m->skin_h = 0;
}

void Q1_ModelMeta_Clear(void)
{
    for (int i = 0; i < q1_num_meta; i++) {
        Z_Freep(&q1_meta[i].pose_groups);
        Z_Freep(&q1_meta[i].skin_groups);
        Z_Freep(&q1_meta[i].frame_flags);
        Q1_ModelMeta_FreeSkins(&q1_meta[i]);
    }
    memset(q1_meta, 0, sizeof(q1_meta));
    q1_num_meta = 0;
}

static q1_model_meta_t *Q1_ModelMeta_FindOrAlloc(const char *name)
{
    if (!name || !name[0]) {
        return NULL;
    }
    for (int i = 0; i < q1_num_meta; i++) {
        if (!FS_pathcmp(q1_meta[i].name, name)) {
            Z_Freep(&q1_meta[i].pose_groups);
            Z_Freep(&q1_meta[i].skin_groups);
            Z_Freep(&q1_meta[i].frame_flags);
            Q1_ModelMeta_FreeSkins(&q1_meta[i]);
            q1_meta[i].num_pose_groups = 0;
            q1_meta[i].num_skin_groups = 0;
            q1_meta[i].num_flat_frames = 0;
            q1_meta[i].has_weapon_submeshes = false;
            q1_meta[i].gun_mesh_index = -1;
            q1_meta[i].axe_mesh_index = -1;
            q1_meta[i].has_muzzle_tip = false;
            VectorClear(q1_meta[i].muzzle_tip);
            return &q1_meta[i];
        }
    }
    if (q1_num_meta >= Q1_MAX_META_MODELS) {
        return NULL;
    }
    q1_model_meta_t *m = &q1_meta[q1_num_meta++];
    memset(m, 0, sizeof(*m));
    m->gun_mesh_index = -1;
    m->axe_mesh_index = -1;
    Q_strlcpy(m->name, name, sizeof(m->name));
    return m;
}

static const q1_model_meta_t *Q1_ModelMeta_Find(const char *name)
{
    if (!name || !name[0]) {
        return NULL;
    }
    for (int i = 0; i < q1_num_meta; i++) {
        if (!FS_pathcmp(q1_meta[i].name, name)) {
            return &q1_meta[i];
        }
    }
    return NULL;
}

int Q1_ModelMeta_Flags(const char *model_name)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    return m ? m->flags : 0;
}

static int Q1_ResolveGroup(const q1_group_range_t *groups, int num_groups, int idx, float time)
{
    if (!groups || num_groups <= 0) {
        return idx;
    }
    if (idx < 0 || idx >= num_groups) {
        idx = 0;
    }
    const q1_group_range_t *g = &groups[idx];
    if (g->count <= 1) {
        return g->first_flat;
    }

    float full = g->intervals[g->count - 1];
    if (full <= 0.0f) {
        return g->first_flat;
    }
    float target = time - floorf(time / full) * full;
    for (int i = 0; i < g->count - 1; i++) {
        if (g->intervals[i] > target) {
            return g->first_flat + i;
        }
    }
    return g->first_flat + g->count - 1;
}

int Q1_ModelMeta_ResolveFrame(const char *model_name, int pose, float time)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->pose_groups) {
        return pose;
    }
    return Q1_ResolveGroup(m->pose_groups, m->num_pose_groups, pose, time);
}

int Q1_ModelMeta_ResolveSkin(const char *model_name, int skin, float time)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->skin_groups) {
        return max(0, skin);
    }
    return Q1_ResolveGroup(m->skin_groups, m->num_skin_groups, skin, time);
}

bool Q1_ModelMeta_HasWeaponSubmeshes(const char *model_name, int *out_gun_mesh, int *out_axe_mesh)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->has_weapon_submeshes) {
        if (out_gun_mesh) *out_gun_mesh = -1;
        if (out_axe_mesh) *out_axe_mesh = -1;
        return false;
    }
    if (out_gun_mesh) *out_gun_mesh = m->gun_mesh_index;
    if (out_axe_mesh) *out_axe_mesh = m->axe_mesh_index;
    return true;
}

bool Q1_ModelMeta_IsAxeFrame(const char *model_name, int flat_frame)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->frame_flags || flat_frame < 0 || flat_frame >= m->num_flat_frames) {
        return false;
    }
    return (m->frame_flags[flat_frame] & Q1_FRAME_FLAG_AXE) != 0;
}

bool Q1_ModelMeta_IsDeathFrame(const char *model_name, int flat_frame)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->frame_flags || flat_frame < 0 || flat_frame >= m->num_flat_frames) {
        return false;
    }
    return (m->frame_flags[flat_frame] & Q1_FRAME_FLAG_DEATH) != 0;
}

bool Q1_ModelMeta_GetMuzzleTip(const char *model_name, vec3_t out_tip)
{
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->has_muzzle_tip) {
        return false;
    }
    if (out_tip) {
        VectorCopy(m->muzzle_tip, out_tip);
    }
    return true;
}

static uint8_t Q1_ClassifyFrameNameFlags(const byte *raw_name16)
{
    char fname[17];
    memcpy(fname, raw_name16, 16);
    fname[16] = '\0';
    if (!Q_strncasecmp(fname, "death", 5) || !Q_strncasecmp(fname, "axdeth", 6)) {
        return Q1_FRAME_FLAG_DEATH;
    }
    if (!Q_strncasecmp(fname, "ax", 2)) {
        return Q1_FRAME_FLAG_AXE;
    }
    return 0;
}

static bool Q1_IsWeaponSplitPlayerPath(const char *path, bool *out_is_playham)
{
    if (out_is_playham) {
        *out_is_playham = false;
    }
    if (!path || !path[0]) {
        return false;
    }
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    if (!Q_stricmp(base, "player.mdl")) {
        return true;
    }
    if (!Q_stricmp(base, "playham.mdl")) {
        if (out_is_playham) {
            *out_is_playham = true;
        }
        return true;
    }
    return false;
}

static int Q1_UF_Find(int *parent, int x)
{
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

static void Q1_UF_Union(int *parent, int a, int b)
{
    a = Q1_UF_Find(parent, a);
    b = Q1_UF_Find(parent, b);
    if (a != b) {
        parent[b] = a;
    }
}

static q1_baked_skin_t *Q1_CloneBakedSkins(const q1_baked_skin_t *src, uint32_t num_skins)
{
    q1_baked_skin_t *dst = Z_Mallocz(sizeof(q1_baked_skin_t) * (size_t)num_skins);
    for (uint32_t s = 0; s < num_skins; s++) {
        const size_t px_bytes = (size_t)src[s].width * (size_t)src[s].height * 4u;
        dst[s].width = src[s].width;
        dst[s].height = src[s].height;
        dst[s].transparent = src[s].transparent;
        if (src[s].rgba && px_bytes > 0) {
            dst[s].rgba = Z_Malloc(px_bytes);
            memcpy(dst[s].rgba, src[s].rgba, px_bytes);
        }
        if (src[s].glow_rgba && px_bytes > 0) {
            dst[s].glow_rgba = Z_Malloc(px_bytes);
            memcpy(dst[s].glow_rgba, src[s].glow_rgba, px_bytes);
        }
    }
    return dst;
}

/* Split Q1 progs/player.mdl (Body/Gun/Axe) or Hipnotic progs/playham.mdl (Body/Hammer)
 * into separate submeshes by connected-component topology so held weapons can be shaded
 * independently without modifying the player body or breaking NetQuake wire compatibility. */
static bool Q1_TrySplitPlayerWeaponMeshes(const char *path,
                                          int num_raw_verts,
                                          uint32_t out_num_verts,
                                          int numtris,
                                          uint32_t total_frames,
                                          uint32_t total_skins,
                                          const uint32_t *src_vert,
                                          const uint32_t *indices,
                                          const vec3_t *positions,
                                          const vec3_t *normals,
                                          const vec2_t *tcoords,
                                          const q1_baked_skin_t *skins,
                                          const uint8_t *frame_flags,
                                          q1_baked_alias_t *out,
                                          int8_t *out_gun_mesh,
                                          int8_t *out_axe_mesh)
{
    bool is_playham = false;
    if (!Q1_IsWeaponSplitPlayerPath(path, &is_playham) ||
        num_raw_verts <= 0 || numtris <= 0 || total_frames == 0 || !src_vert) {
        return false;
    }

    int *parent = Z_Malloc(sizeof(int) * (size_t)num_raw_verts);
    for (int v = 0; v < num_raw_verts; v++) {
        parent[v] = v;
    }
    for (int t = 0; t < numtris; t++) {
        uint32_t a = src_vert[indices[t * 3 + 0]];
        uint32_t b = src_vert[indices[t * 3 + 1]];
        uint32_t c = src_vert[indices[t * 3 + 2]];
        if (a < (uint32_t)num_raw_verts && b < (uint32_t)num_raw_verts && c < (uint32_t)num_raw_verts) {
            Q1_UF_Union(parent, (int)a, (int)b);
            Q1_UF_Union(parent, (int)b, (int)c);
        }
    }

    int *comp_vert_count = Z_Mallocz(sizeof(int) * (size_t)num_raw_verts);
    int body_root = -1;
    int body_verts = 0;
    for (int v = 0; v < num_raw_verts; v++) {
        int r = Q1_UF_Find(parent, v);
        comp_vert_count[r]++;
        if (comp_vert_count[r] > body_verts) {
            body_verts = comp_vert_count[r];
            body_root = r;
        }
    }

    /* Reference frames for classifying Gun vs Axe vs Muzzle flash */
    uint32_t axe_ref = 0;
    uint32_t gun_ref = 0;
    bool have_axe_ref = false;
    bool have_gun_ref = false;
    if (!is_playham && frame_flags) {
        for (uint32_t f = 0; f < total_frames; f++) {
            if (!have_axe_ref && (frame_flags[f] & Q1_FRAME_FLAG_AXE)) {
                axe_ref = f;
                have_axe_ref = true;
            }
            if (!have_gun_ref && !(frame_flags[f] & (Q1_FRAME_FLAG_AXE | Q1_FRAME_FLAG_DEATH))) {
                gun_ref = f;
                have_gun_ref = true;
            }
            if (have_axe_ref && have_gun_ref) {
                break;
            }
        }
    }
    if (!is_playham && (!have_axe_ref || !have_gun_ref)) {
        Z_Free(parent);
        Z_Free(comp_vert_count);
        return false;
    }

    int8_t *comp_bucket = Z_Mallocz(sizeof(int8_t) * (size_t)num_raw_verts);
    vec3_t *mins_a = Z_Malloc(sizeof(vec3_t) * (size_t)num_raw_verts);
    vec3_t *maxs_a = Z_Malloc(sizeof(vec3_t) * (size_t)num_raw_verts);
    vec3_t *mins_g = Z_Malloc(sizeof(vec3_t) * (size_t)num_raw_verts);
    vec3_t *maxs_g = Z_Malloc(sizeof(vec3_t) * (size_t)num_raw_verts);
    for (int v = 0; v < num_raw_verts; v++) {
        ClearBounds(mins_a[v], maxs_a[v]);
        ClearBounds(mins_g[v], maxs_g[v]);
    }

    const size_t base_a = (size_t)axe_ref * (size_t)out_num_verts;
    const size_t base_g = (size_t)gun_ref * (size_t)out_num_verts;
    for (int v = 0; v < num_raw_verts; v++) {
        int r = Q1_UF_Find(parent, v);
        AddPointToBounds(positions[base_a + (size_t)v], mins_a[r], maxs_a[r]);
        AddPointToBounds(positions[base_g + (size_t)v], mins_g[r], maxs_g[r]);
    }

    for (int r = 0; r < num_raw_verts; r++) {
        if (comp_vert_count[r] <= 0 || r == body_root) {
            continue;
        }
        if (is_playham) {
            /* In Hipnotic playham.mdl frame 0 (hamrun1), the held Mjolnir hammer
             * sits out front (center X > 6), while the slung back gun is at X < 0. */
            float cx = 0.5f * (mins_g[r][0] + maxs_g[r][0]);
            if (cx > 6.0f) {
                comp_bucket[r] = 1;
            }
        } else {
            vec3_t sa, sg;
            VectorSubtract(maxs_a[r], mins_a[r], sa);
            VectorSubtract(maxs_g[r], mins_g[r], sg);
            float diag_a = VectorLength(sa);
            float diag_g = VectorLength(sg);
            float cx_g = 0.5f * (mins_g[r][0] + maxs_g[r][0]);

            if (diag_a < 10.0f && diag_g < 10.0f) {
                /* Collapsed muzzle-flash component: keep attached to body */
                comp_bucket[r] = 0;
            } else if (diag_a >= 10.0f && diag_a > diag_g * 2.0f) {
                /* Extended during axe frames, collapsed during gun frames -> Axe */
                comp_bucket[r] = 2;
            } else if (diag_g >= 10.0f && cx_g > 0.0f) {
                /* Extended in front during gun frames -> Gun */
                comp_bucket[r] = 1;
            }
        }
    }

    Z_Free(mins_a);
    Z_Free(maxs_a);
    Z_Free(mins_g);
    Z_Free(maxs_g);

    uint32_t tri_counts[3] = { 0, 0, 0 };
    uint8_t *tri_bucket = Z_Malloc((size_t)numtris);
    for (int t = 0; t < numtris; t++) {
        uint32_t rv = src_vert[indices[t * 3 + 0]];
        int8_t b = (rv < (uint32_t)num_raw_verts) ? comp_bucket[Q1_UF_Find(parent, (int)rv)] : 0;
        if (b < 0 || b > 2) b = 0;
        tri_bucket[t] = (uint8_t)b;
        tri_counts[b]++;
    }

    Z_Free(parent);
    Z_Free(comp_vert_count);
    Z_Free(comp_bucket);

    if (tri_counts[0] == 0 || tri_counts[1] == 0) {
        Z_Free(tri_bucket);
        return false;
    }

    const uint32_t num_out_meshes = (tri_counts[2] > 0) ? 3u : 2u;
    q1_baked_mesh_t *meshes = Z_Mallocz(sizeof(q1_baked_mesh_t) * num_out_meshes);
    uint32_t *vremap = Z_Malloc(sizeof(uint32_t) * (size_t)out_num_verts);

    for (uint32_t m = 0; m < num_out_meshes; m++) {
        for (uint32_t v = 0; v < out_num_verts; v++) {
            vremap[v] = UINT32_MAX;
        }
        uint32_t sub_verts = 0;
        for (int t = 0; t < numtris; t++) {
            if (tri_bucket[t] != m) continue;
            for (int k = 0; k < 3; k++) {
                uint32_t ov = indices[t * 3 + k];
                if (vremap[ov] == UINT32_MAX) {
                    vremap[ov] = sub_verts++;
                }
            }
        }

        q1_baked_mesh_t *dm = &meshes[m];
        dm->num_verts = sub_verts;
        dm->num_tris = tri_counts[m];
        dm->num_skins = total_skins;
        dm->positions = Z_Malloc(sizeof(vec3_t) * (size_t)total_frames * (size_t)sub_verts);
        dm->normals   = Z_Malloc(sizeof(vec3_t) * (size_t)total_frames * (size_t)sub_verts);
        dm->tcoords   = Z_Malloc(sizeof(vec2_t) * (size_t)sub_verts);
        dm->indices   = Z_Malloc(sizeof(uint32_t) * (size_t)tri_counts[m] * 3u);
        dm->skins     = Q1_CloneBakedSkins(skins, total_skins);

        for (uint32_t ov = 0; ov < out_num_verts; ov++) {
            uint32_t nv = vremap[ov];
            if (nv == UINT32_MAX) continue;
            dm->tcoords[nv][0] = tcoords[ov][0];
            dm->tcoords[nv][1] = tcoords[ov][1];
            for (uint32_t f = 0; f < total_frames; f++) {
                const size_t sidx = (size_t)f * (size_t)out_num_verts + ov;
                const size_t didx = (size_t)f * (size_t)sub_verts + nv;
                VectorCopy(positions[sidx], dm->positions[didx]);
                VectorCopy(normals[sidx], dm->normals[didx]);
            }
        }

        uint32_t icur = 0;
        for (int t = 0; t < numtris; t++) {
            if (tri_bucket[t] != m) continue;
            dm->indices[icur++] = vremap[indices[t * 3 + 0]];
            dm->indices[icur++] = vremap[indices[t * 3 + 1]];
            dm->indices[icur++] = vremap[indices[t * 3 + 2]];
        }
    }

    Z_Free(vremap);
    Z_Free(tri_bucket);

    out->num_meshes = num_out_meshes;
    out->meshes = meshes;
    if (out_gun_mesh) *out_gun_mesh = 1;
    if (out_axe_mesh) *out_axe_mesh = (num_out_meshes > 2u) ? 2 : -1;
    return true;
}

bool Q1_BuildTranslatedModelSkin(const char *model_name, int skin_index,
                                 int top_color, int bottom_color,
                                 int *out_w, int *out_h,
                                 byte **out_rgba, bool *out_transparent)
{
    if (!model_name || !model_name[0] || !out_rgba) {
        return false;
    }
    const q1_model_meta_t *m = Q1_ModelMeta_Find(model_name);
    if (!m || !m->indexed_skins || m->num_indexed_skins <= 0 || m->skin_w <= 0 || m->skin_h <= 0) {
        return false;
    }
    int si = (skin_index >= 0 && skin_index < m->num_indexed_skins) ? skin_index : 0;
    const byte *src = m->indexed_skins[si];
    if (!src) {
        return false;
    }

    byte map[256];
    Q1_BuildPlayerColorMap(map, top_color, bottom_color);

    const size_t pixels = (size_t)m->skin_w * (size_t)m->skin_h;
    byte *translated = Z_Malloc(pixels);
    for (size_t i = 0; i < pixels; i++) {
        translated[i] = map[src[i]];
    }

    const bool holey = (m->flags & Q1_MF_HOLEY) != 0;
    byte *rgba = Z_Malloc(pixels * 4);
    Q1_UnpackIndexedRGBA(translated, m->skin_w, m->skin_h, holey, false, rgba, NULL);
    Z_Free(translated);

    if (out_w) *out_w = m->skin_w;
    if (out_h) *out_h = m->skin_h;
    if (out_transparent) *out_transparent = holey;
    *out_rgba = rgba;
    return true;
}

bool Q1_BuildTranslatedPlayerSkin(int top_color, int bottom_color,
                                  int *out_w, int *out_h, byte **out_rgba)
{
    return Q1_BuildTranslatedModelSkin("progs/player.mdl", 0, top_color, bottom_color,
                                       out_w, out_h, out_rgba, NULL);
}

void Q1_FreeBakedAlias(q1_baked_alias_t *baked)
{
    if (!baked) {
        return;
    }
    if (baked->meshes) {
        for (uint32_t m = 0; m < baked->num_meshes; m++) {
            q1_baked_mesh_t *mesh = &baked->meshes[m];
            Z_Freep(&mesh->positions);
            Z_Freep(&mesh->normals);
            Z_Freep(&mesh->tcoords);
            Z_Freep(&mesh->indices);
            if (mesh->skins) {
                for (uint32_t s = 0; s < mesh->num_skins; s++) {
                    Z_Freep(&mesh->skins[s].rgba);
                    Z_Freep(&mesh->skins[s].glow_rgba);
                }
                Z_Freep(&mesh->skins);
            }
        }
        Z_Freep(&baked->meshes);
    }
    Z_Freep(&baked->frame_mins);
    Z_Freep(&baked->frame_maxs);
    Z_Freep(&baked->frame_radius);
    memset(baked, 0, sizeof(*baked));
}

int Q1_LoadBakedMDL(const char *path, const byte *raw, size_t len, q1_baked_alias_t *out)
{
    if (!raw || !out) {
        return Q_ERR_INVALID_FORMAT;
    }
    memset(out, 0, sizeof(*out));

    if (len < 84) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const uint32_t ident = RL32(raw + 0);
    const uint32_t version = RL32(raw + 4);
    const bool is_rapo = (ident == H2_MDL_IDENT && version == H2_MDL_VERSION);
    if (!is_rapo && (ident != Q1_MDL_IDENT || version != Q1_MDL_VERSION)) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    if (is_rapo && len < 88) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    if (!Q1_Palette_IsLoaded()) {
        Q1_Palette_Load();
    }

    vec3_t scale, scale_origin;
    scale[0]        = LongToFloat(RL32(raw + 8));
    scale[1]        = LongToFloat(RL32(raw + 12));
    scale[2]        = LongToFloat(RL32(raw + 16));
    scale_origin[0] = LongToFloat(RL32(raw + 20));
    scale_origin[1] = LongToFloat(RL32(raw + 24));
    scale_origin[2] = LongToFloat(RL32(raw + 28));

    const int32_t numskins   = (int32_t)RL32(raw + 48);
    const int32_t skinwidth  = (int32_t)RL32(raw + 52);
    const int32_t skinheight = (int32_t)RL32(raw + 56);
    const int32_t numverts   = (int32_t)RL32(raw + 60);
    const int32_t numtris    = (int32_t)RL32(raw + 64);
    const int32_t numframes  = (int32_t)RL32(raw + 68);
    const int32_t mdl_flags  = (int32_t)RL32(raw + 76);
    const int32_t num_st     = is_rapo ? (int32_t)RL32(raw + 84) : numverts;

    if (numskins < 1 || numskins > Q1_MAX_MDL_SKINS ||
        skinwidth < 1 || skinwidth > Q1_MAX_SKIN_DIM ||
        skinheight < 1 || skinheight > Q1_MAX_SKIN_DIM ||
        numverts < 1 || numverts > Q1_MAX_MDL_VERTS ||
        num_st < 1 || num_st > Q1_MAX_MDL_VERTS * 2 ||
        numtris < 1 || numtris > Q1_MAX_MDL_TRIS ||
        numframes < 1 || numframes > Q1_MAX_MDL_FRAMES) {
        Com_SetLastError("Q1/H2 MDL header counts out of range");
        return Q_ERR_INVALID_FORMAT;
    }

    const size_t skin_bytes = (size_t)skinwidth * (size_t)skinheight;
    size_t pos = is_rapo ? 88u : 84u;

    // Pass 1: parse skins (single or group)
    uint32_t total_skins = 0;
    q1_group_range_t *skin_groups = Z_Mallocz(sizeof(q1_group_range_t) * (size_t)numskins);
    const byte **skin_ptrs = NULL;
    uint32_t skin_cap = 0;

    for (int i = 0; i < numskins; i++) {
        if (pos + 4 > len) goto fail_skins;
        int32_t stype = (int32_t)RL32(raw + pos);
        pos += 4;
        if (stype == 0) {
            if (pos + skin_bytes > len) goto fail_skins;
            skin_groups[i].first_flat = (int)total_skins;
            skin_groups[i].count = 1;
            skin_groups[i].intervals[0] = 0.1f;
            if (total_skins >= skin_cap) {
                skin_cap = skin_cap ? skin_cap * 2 : 16;
                skin_ptrs = Z_Realloc(skin_ptrs, sizeof(const byte *) * skin_cap);
            }
            skin_ptrs[total_skins++] = raw + pos;
            pos += skin_bytes;
        } else {
            if (pos + 4 > len) goto fail_skins;
            int32_t gcount = (int32_t)RL32(raw + pos);
            pos += 4;
            if (gcount < 1 || gcount > Q1_MAX_GROUP_SUB) goto fail_skins;
            if (pos + (size_t)gcount * 4 + (size_t)gcount * skin_bytes > len) goto fail_skins;

            skin_groups[i].first_flat = (int)total_skins;
            skin_groups[i].count = gcount;
            for (int g = 0; g < gcount; g++) {
                float iv = LongToFloat(RL32(raw + pos + (size_t)g * 4));
                float prev = (g > 0) ? skin_groups[i].intervals[g - 1] : 0.0f;
                skin_groups[i].intervals[g] = (iv > prev) ? iv : (prev + 0.1f);
            }
            pos += (size_t)gcount * 4;
            for (int g = 0; g < gcount; g++) {
                if (total_skins >= skin_cap) {
                    skin_cap = skin_cap ? skin_cap * 2 : 16;
                    skin_ptrs = Z_Realloc(skin_ptrs, sizeof(const byte *) * skin_cap);
                }
                skin_ptrs[total_skins++] = raw + pos;
                pos += skin_bytes;
            }
        }
    }

    // Pass 2: ST verts and triangles (IDPO: numverts STs + 16B tris; RAPO v50: num_st STs + 16B dh2triangle_t)
    const size_t st_size = (size_t)num_st * 12;
    const size_t tri_size = (size_t)numtris * 16;
    if (pos + st_size + tri_size > len) {
        goto fail_skins;
    }
    const byte *st_raw = raw + pos;
    pos += st_size;
    const byte *tri_raw = raw + pos;
    pos += tri_size;

    // Pass 3: scan frames (single or group)
    uint32_t total_frames = 0;
    q1_group_range_t *pose_groups = Z_Mallocz(sizeof(q1_group_range_t) * (size_t)numframes);
    const byte **frame_vert_ptrs = NULL;
    uint8_t *frame_flags = NULL;
    uint32_t frame_cap = 0;
    const size_t frame_verts_bytes = (size_t)numverts * 4;

    for (int i = 0; i < numframes; i++) {
        if (pos + 4 > len) goto fail_frames;
        int32_t ftype = (int32_t)RL32(raw + pos);
        pos += 4;
        if (ftype == 0) {
            // daliasframe_t: bboxmin(4) + bboxmax(4) + name(16) = 24 bytes, then numverts * 4
            if (pos + 24 + frame_verts_bytes > len) goto fail_frames;
            pose_groups[i].first_flat = (int)total_frames;
            pose_groups[i].count = 1;
            pose_groups[i].intervals[0] = 0.1f;
            if (total_frames >= frame_cap) {
                frame_cap = frame_cap ? frame_cap * 2 : 32;
                frame_vert_ptrs = Z_Realloc(frame_vert_ptrs, sizeof(const byte *) * frame_cap);
                frame_flags = Z_Realloc(frame_flags, sizeof(uint8_t) * frame_cap);
            }
            frame_flags[total_frames] = Q1_ClassifyFrameNameFlags(raw + pos + 8);
            frame_vert_ptrs[total_frames++] = raw + pos + 24;
            pos += 24 + frame_verts_bytes;
        } else {
            // daliasgroup_t: numframes(4) + bboxmin(4) + bboxmax(4) = 12 bytes
            if (pos + 12 > len) goto fail_frames;
            int32_t gcount = (int32_t)RL32(raw + pos);
            pos += 12;
            if (gcount < 1 || gcount > Q1_MAX_GROUP_SUB) goto fail_frames;
            if (pos + (size_t)gcount * 4 + (size_t)gcount * (24 + frame_verts_bytes) > len) {
                goto fail_frames;
            }
            pose_groups[i].first_flat = (int)total_frames;
            pose_groups[i].count = gcount;
            for (int g = 0; g < gcount; g++) {
                float iv = LongToFloat(RL32(raw + pos + (size_t)g * 4));
                pose_groups[i].intervals[g] = (iv > 0.0f) ? iv : (0.1f * (float)(g + 1));
            }
            pos += (size_t)gcount * 4;
            for (int g = 0; g < gcount; g++) {
                if (total_frames >= frame_cap) {
                    frame_cap = frame_cap ? frame_cap * 2 : 32;
                    frame_vert_ptrs = Z_Realloc(frame_vert_ptrs, sizeof(const byte *) * frame_cap);
                    frame_flags = Z_Realloc(frame_flags, sizeof(uint8_t) * frame_cap);
                }
                frame_flags[total_frames] = Q1_ClassifyFrameNameFlags(raw + pos + 8);
                frame_vert_ptrs[total_frames++] = raw + pos + 24;
                pos += 24 + frame_verts_bytes;
            }
        }
    }

    // Build deduplicated vertex/ST list handling onseam backface s += skinwidth/2
    uint32_t out_num_verts = 0;
    uint32_t *indices = Z_Malloc(sizeof(uint32_t) * (size_t)numtris * 3);
    uint32_t *src_vert = NULL;
    vec2_t *tcoords = NULL;
    const float inv_w = 1.0f / (float)skinwidth;
    const float inv_h = 1.0f / (float)skinheight;

    if (is_rapo) {
        // RAPO v50 (Hexen II Portal of Praevus): separate uint16 vertindex[3] & stindex[3] per triangle
        uint32_t max_pairs = (uint32_t)numtris * 3;
        uint32_t *pair_v = Z_Malloc(sizeof(uint32_t) * max_pairs);
        uint32_t *pair_t = Z_Malloc(sizeof(uint32_t) * max_pairs);
        uint32_t ht_cap = 64u;
        while (ht_cap < max_pairs * 2u && ht_cap < (1u << 20)) {
            ht_cap <<= 1u;
        }
        const uint32_t ht_mask = ht_cap - 1u;
        int32_t *pair_ht = Z_Malloc(sizeof(int32_t) * ht_cap);
        memset(pair_ht, 0xFF, sizeof(int32_t) * ht_cap);

        for (int t = 0; t < numtris; t++) {
            const byte *tr = tri_raw + (size_t)t * 16;
            const int32_t facesfront = (int32_t)RL32(tr + 0);
            for (int k = 0; k < 3; k++) {
                const uint32_t v = RL16(tr + 4 + (size_t)k * 2);
                uint32_t st_idx = RL16(tr + 10 + (size_t)k * 2);
                if (v >= (uint32_t)numverts || st_idx >= (uint32_t)num_st) {
                    Z_Free(pair_ht);
                    Z_Free(pair_v);
                    Z_Free(pair_t);
                    Z_Free(indices);
                    goto fail_frames;
                }
                const int32_t onseam = (int32_t)RL32(st_raw + (size_t)st_idx * 12);
                if (onseam && !facesfront) {
                    st_idx += (uint32_t)num_st;
                }
                uint32_t slot = ((v * 2654435761u) ^ (st_idx * 2246822519u)) & ht_mask;
                uint32_t found = out_num_verts;
                while (pair_ht[slot] >= 0) {
                    uint32_t m = (uint32_t)pair_ht[slot];
                    if (pair_v[m] == v && pair_t[m] == st_idx) {
                        found = m;
                        break;
                    }
                    slot = (slot + 1u) & ht_mask;
                }
                if (found == out_num_verts) {
                    pair_v[out_num_verts] = v;
                    pair_t[out_num_verts] = st_idx;
                    pair_ht[slot] = (int32_t)out_num_verts;
                    out_num_verts++;
                }
                indices[t * 3 + k] = found;
            }
        }
        Z_Free(pair_ht);

        if (out_num_verts > UINT16_MAX) {
            Z_Free(pair_v);
            Z_Free(pair_t);
            Z_Free(indices);
            goto fail_frames;
        }

        src_vert = Z_Malloc(sizeof(uint32_t) * out_num_verts);
        tcoords  = Z_Malloc(sizeof(vec2_t) * out_num_verts);
        for (uint32_t i = 0; i < out_num_verts; i++) {
            src_vert[i] = pair_v[i];
            bool back = pair_t[i] >= (uint32_t)num_st;
            uint32_t raw_st = back ? (pair_t[i] - (uint32_t)num_st) : pair_t[i];
            const byte *st = st_raw + (size_t)raw_st * 12;
            const int32_t s = (int32_t)RL32(st + 4);
            const int32_t tc_t = (int32_t)RL32(st + 8);
            tcoords[i][0] = ((float)(back ? (s + skinwidth / 2) : s) + 0.5f) * inv_w;
            tcoords[i][1] = ((float)tc_t + 0.5f) * inv_h;
        }
        Z_Free(pair_v);
        Z_Free(pair_t);
    } else {
        int32_t *back_remap = Z_Malloc(sizeof(int32_t) * (size_t)numverts);
        for (int i = 0; i < numverts; i++) back_remap[i] = -1;

        out_num_verts = (uint32_t)numverts;
        for (int t = 0; t < numtris; t++) {
            const byte *tr = tri_raw + (size_t)t * 16;
            const int32_t facesfront = (int32_t)RL32(tr + 0);
            for (int k = 0; k < 3; k++) {
                const uint32_t v = RL32(tr + 4 + (size_t)k * 4);
                if (v >= (uint32_t)numverts) {
                    Z_Free(back_remap);
                    Z_Free(indices);
                    goto fail_frames;
                }
                const int32_t onseam = (int32_t)RL32(st_raw + (size_t)v * 12);
                if (onseam && !facesfront) {
                    if (back_remap[v] < 0) {
                        back_remap[v] = (int32_t)(out_num_verts++);
                    }
                    indices[t * 3 + k] = (uint32_t)back_remap[v];
                } else {
                    indices[t * 3 + k] = v;
                }
            }
        }

        if (out_num_verts > UINT16_MAX) {
            Z_Free(back_remap);
            Z_Free(indices);
            goto fail_frames;
        }

        src_vert = Z_Malloc(sizeof(uint32_t) * out_num_verts);
        tcoords = Z_Malloc(sizeof(vec2_t) * out_num_verts);
        for (int v = 0; v < numverts; v++) {
            const byte *st = st_raw + (size_t)v * 12;
            const int32_t s = (int32_t)RL32(st + 4);
            const int32_t tc_t = (int32_t)RL32(st + 8);
            src_vert[v] = (uint32_t)v;
            tcoords[v][0] = ((float)s + 0.5f) * inv_w;
            tcoords[v][1] = ((float)tc_t + 0.5f) * inv_h;

            if (back_remap[v] >= 0) {
                int bv = back_remap[v];
                src_vert[bv] = (uint32_t)v;
                tcoords[bv][0] = ((float)(s + skinwidth / 2) + 0.5f) * inv_w;
                tcoords[bv][1] = ((float)tc_t + 0.5f) * inv_h;
            }
        }
        Z_Free(back_remap);
    }

    // Build baked positions, normals, frame bounds (overflow-checked for 32-bit hosts)
    const uint64_t fv_count = (uint64_t)total_frames * (uint64_t)out_num_verts;
    const uint64_t fv_bytes = fv_count * (uint64_t)sizeof(vec3_t);
    if (fv_count > (UINT64_MAX / sizeof(vec3_t)) ||
        fv_bytes > (256ull * 1024ull * 1024ull) ||
        fv_bytes > SIZE_MAX) {
        Z_Free(src_vert);
        Z_Free(tcoords);
        Z_Free(indices);
        goto fail_frames;
    }
    vec3_t *positions = Z_Malloc((size_t)fv_bytes);
    vec3_t *normals   = Z_Malloc((size_t)fv_bytes);
    vec3_t *fmins     = Z_Malloc(sizeof(vec3_t) * (size_t)total_frames);
    vec3_t *fmaxs     = Z_Malloc(sizeof(vec3_t) * (size_t)total_frames);
    float  *fradius   = Z_Malloc(sizeof(float)  * (size_t)total_frames);

    for (uint32_t f = 0; f < total_frames; f++) {
        const byte *fv = frame_vert_ptrs[f];
        vec3_t mins, maxs;
        ClearBounds(mins, maxs);
        const size_t base = (size_t)f * (size_t)out_num_verts;
        for (uint32_t v = 0; v < out_num_verts; v++) {
            const byte *tv = fv + (size_t)src_vert[v] * 4;
            vec3_t p;
            p[0] = (float)tv[0] * scale[0] + scale_origin[0];
            p[1] = (float)tv[1] * scale[1] + scale_origin[1];
            p[2] = (float)tv[2] * scale[2] + scale_origin[2];
            VectorCopy(p, positions[base + v]);
            AddPointToBounds(p, mins, maxs);

            uint8_t nidx = tv[3];
            if (nidx >= NUMVERTEXNORMALS) nidx = 0;
            VectorCopy(bytedirs[nidx], normals[base + v]);
        }
        VectorCopy(mins, fmins[f]);
        VectorCopy(maxs, fmaxs[f]);
        fradius[f] = RadiusFromBounds(mins, maxs);
    }

    /* Extract geometric frame-0 front muzzle tip (MDL local x_fwd, y_left, z_up)
     * as an automatic barrel-tip fallback for custom mod viewmodels. */
    bool has_mdl_tip = false;
    vec3_t mdl_tip = { 0.0f, 0.0f, 0.0f };
    if (total_frames > 0 && out_num_verts > 0 && fmaxs[0][0] > 4.0f) {
        const float max_x = fmaxs[0][0];
        const float thresh_x = max_x - 2.5f;
        double sum_y = 0.0, sum_z = 0.0;
        uint32_t front_cnt = 0;
        for (uint32_t v = 0; v < out_num_verts; v++) {
            if (positions[v][0] >= thresh_x) {
                sum_y += (double)positions[v][1];
                sum_z += (double)positions[v][2];
                front_cnt++;
            }
        }
        if (front_cnt > 0) {
            mdl_tip[0] = max_x;
            mdl_tip[1] = (float)(sum_y / (double)front_cnt);
            mdl_tip[2] = (float)(sum_z / (double)front_cnt);
            has_mdl_tip = true;
        }
    }

    // Unpack embedded skins (Q1 opaque or MF_HOLEY index-255 alpha-test, or Hexen II T7G1/T4A4/Holey)
    q1_baked_skin_t *skins = Z_Mallocz(sizeof(q1_baked_skin_t) * (size_t)total_skins);
    const bool use_h2_trans = (Com_GameIsHexen2Family() || is_rapo) &&
                              ((mdl_flags & (H2_MF_TRANSPARENT | H2_MF_HOLEY | H2_MF_SPECIAL_TRANS)) != 0);
    const bool q1_holey = (!use_h2_trans) && ((mdl_flags & Q1_MF_HOLEY) != 0);
    for (uint32_t s = 0; s < total_skins; s++) {
        skins[s].width = skinwidth;
        skins[s].height = skinheight;
        skins[s].rgba = Z_Malloc(skin_bytes * 4);
        if (use_h2_trans) {
            H2_UnpackSkinRGBA(skin_ptrs[s], skinwidth, skinheight,
                              mdl_flags, skins[s].rgba, &skins[s].transparent);
        } else {
            Q1_UnpackIndexedRGBA(skin_ptrs[s], skinwidth, skinheight,
                                 q1_holey, false, skins[s].rgba, NULL);
            skins[s].transparent = q1_holey;
        }

        /* Hexen II T4A4 (H2_MF_SPECIAL_TRANS) packs palette hi-nibble + alpha lo-nibble
         * and T7G1 (H2_MF_TRANSPARENT) uses odd indices as 50% translucent; raw bytes >= 224
         * are not opaque Q1 fullbright palette entries, so skip Q1 fullbright extraction. */
        const bool skip_fullbright = use_h2_trans &&
            ((mdl_flags & (H2_MF_TRANSPARENT | H2_MF_SPECIAL_TRANS)) != 0);
        if (!skip_fullbright) {
            byte *glow = Z_Malloc(skin_bytes * 4);
            if (Q1_ExtractFullbrightRGBA(skin_ptrs[s], skinwidth, skinheight, q1_holey, glow)) {
                cvar_t *gm = Cvar_FindVar("r_glowmaps");
                if (!gm || gm->integer) {
                    Q1_MaskFullbrightDiffuseRGBA(skin_ptrs[s], skinwidth, skinheight,
                                                 q1_holey, skins[s].rgba);
                }
                skins[s].glow_rgba = glow;
            } else {
                Z_Free(glow);
            }
        }
    }

    bool split_weapon_meshes = false;
    int8_t gun_mesh_idx = -1;
    int8_t axe_mesh_idx = -1;
    if (!is_rapo && Q1_TrySplitPlayerWeaponMeshes(path, numverts, out_num_verts, numtris,
                                                  total_frames, total_skins, src_vert, indices,
                                                  positions, normals, tcoords, skins, frame_flags,
                                                  out, &gun_mesh_idx, &axe_mesh_idx)) {
        split_weapon_meshes = true;
        Z_Free(positions);
        Z_Free(normals);
        Z_Free(tcoords);
        Z_Free(indices);
        for (uint32_t s = 0; s < total_skins; s++) {
            Z_Freep(&skins[s].rgba);
            Z_Freep(&skins[s].glow_rgba);
        }
        Z_Free(skins);
        positions = NULL;
        normals = NULL;
        tcoords = NULL;
        indices = NULL;
        skins = NULL;
    }
    Z_Free(src_vert);

    // Record metadata for frame/skin groups, flags, weapon submeshes, and indexed skins (for #57 player color translation)
    if (path && path[0]) {
        q1_model_meta_t *meta = Q1_ModelMeta_FindOrAlloc(path);
        if (meta) {
            meta->flags = mdl_flags;
            meta->num_pose_groups = numframes;
            meta->pose_groups = pose_groups;
            meta->num_skin_groups = numskins;
            meta->skin_groups = skin_groups;
            meta->num_flat_frames = (int)total_frames;
            meta->frame_flags = frame_flags;
            meta->has_weapon_submeshes = split_weapon_meshes;
            meta->gun_mesh_index = gun_mesh_idx;
            meta->axe_mesh_index = axe_mesh_idx;
            meta->has_muzzle_tip = has_mdl_tip;
            VectorCopy(mdl_tip, meta->muzzle_tip);
            pose_groups = NULL;
            skin_groups = NULL;
            frame_flags = NULL;

            if (!is_rapo && total_skins > 0 && skin_bytes > 0 && skin_bytes <= (2048u * 2048u)) {
                meta->indexed_skins = Z_Mallocz(sizeof(byte *) * (size_t)total_skins);
                meta->num_indexed_skins = (int)total_skins;
                meta->skin_w = skinwidth;
                meta->skin_h = skinheight;
                for (uint32_t s = 0; s < total_skins; s++) {
                    meta->indexed_skins[s] = Z_Malloc(skin_bytes);
                    memcpy(meta->indexed_skins[s], skin_ptrs[s], skin_bytes);
                }
            }
        }
    }

    Z_Free(pose_groups);
    Z_Free(skin_groups);
    Z_Free(frame_flags);
    Z_Free(skin_ptrs);
    Z_Free(frame_vert_ptrs);

    out->num_frames = total_frames;
    out->mdl_flags = mdl_flags;
    if (!split_weapon_meshes) {
        out->num_meshes = 1;
        out->meshes = Z_Mallocz(sizeof(q1_baked_mesh_t));
        out->meshes[0].num_verts = out_num_verts;
        out->meshes[0].num_tris = (uint32_t)numtris;
        out->meshes[0].num_skins = total_skins;
        out->meshes[0].positions = positions;
        out->meshes[0].normals = normals;
        out->meshes[0].tcoords = tcoords;
        out->meshes[0].indices = indices;
        out->meshes[0].skins = skins;
    }
    out->frame_mins = fmins;
    out->frame_maxs = fmaxs;
    out->frame_radius = fradius;
    return Q_ERR_SUCCESS;

fail_frames:
    Z_Free(pose_groups);
    Z_Free(frame_vert_ptrs);
    Z_Free(frame_flags);
fail_skins:
    Z_Free(skin_groups);
    Z_Free(skin_ptrs);
    Com_SetLastError("Truncated or malformed Quake 1 MDL");
    return Q_ERR_INVALID_FORMAT;
}

int Q1_LoadBakedBSPItem(const char *path, const byte *raw, size_t len, q1_baked_alias_t *out)
{
    if (!raw || !out || !BSP_IsQ1Header(raw, len)) {
        return Q_ERR_UNKNOWN_FORMAT;
    }
    memset(out, 0, sizeof(*out));

    bsp_t *bsp = NULL;
    int ret = Q_ERR_FAILURE;
    if (path && path[0] && path[0] != '*') {
        ret = BSP_Load(path, &bsp);
    }
    if (ret < 0 || !bsp) {
        ret = BSP_LoadQ1(path ? path : "*q1item.bsp", raw, len, &bsp);
    }
    if (ret < 0 || !bsp || !bsp->q1_data) {
        return ret < 0 ? ret : Q_ERR_INVALID_FORMAT;
    }

#if USE_REF
    const q1_bsp_data_t *q1 = bsp->q1_data;
    if (bsp->numfaces <= 0 || q1->num_miptex <= 0) {
        BSP_Free(bsp);
        return Q_ERR_INVALID_FORMAT;
    }

    // Group faces by miptex index
    uint32_t *mt_tris  = Z_Mallocz(sizeof(uint32_t) * (size_t)q1->num_miptex);
    uint32_t *mt_verts = Z_Mallocz(sizeof(uint32_t) * (size_t)q1->num_miptex);
    uint32_t active_meshes = 0;

    for (int f = 0; f < bsp->numfaces; f++) {
        const mface_t *face = &bsp->faces[f];
        int ti = (int)(face->texinfo - bsp->texinfo);
        if (ti < 0 || ti >= bsp->numtexinfo || face->numsurfedges < 3) continue;
        int mt = q1->texinfo_miptex[ti];
        if (mt < 0 || mt >= q1->num_miptex) continue;
        if (mt_tris[mt] == 0) active_meshes++;
        mt_tris[mt] += (uint32_t)(face->numsurfedges - 2);
        mt_verts[mt] += (uint32_t)face->numsurfedges;
    }

    if (active_meshes == 0) {
        Z_Free(mt_tris);
        Z_Free(mt_verts);
        BSP_Free(bsp);
        return Q_ERR_INVALID_FORMAT;
    }

    out->num_frames = 1;
    out->num_meshes = active_meshes;
    out->meshes = Z_Mallocz(sizeof(q1_baked_mesh_t) * active_meshes);
    out->frame_mins = Z_Mallocz(sizeof(vec3_t));
    out->frame_maxs = Z_Mallocz(sizeof(vec3_t));
    out->frame_radius = Z_Mallocz(sizeof(float));

    vec3_t mins, maxs;
    ClearBounds(mins, maxs);

    uint32_t m_out = 0;
    for (int mt_idx = 0; mt_idx < q1->num_miptex; mt_idx++) {
        if (mt_tris[mt_idx] == 0) continue;
        const q1_miptex_t *mt = &q1->miptex[mt_idx];
        q1_baked_mesh_t *mesh = &out->meshes[m_out++];

        mesh->num_verts = mt_verts[mt_idx];
        mesh->num_tris = mt_tris[mt_idx];
        mesh->num_skins = 1;
        mesh->positions = Z_Malloc(sizeof(vec3_t) * mesh->num_verts);
        mesh->normals = Z_Malloc(sizeof(vec3_t) * mesh->num_verts);
        mesh->tcoords = Z_Malloc(sizeof(vec2_t) * mesh->num_verts);
        mesh->indices = Z_Malloc(sizeof(uint32_t) * mesh->num_tris * 3);
        mesh->skins = Z_Mallocz(sizeof(q1_baked_skin_t));

        const uint64_t px_bytes64 = (uint64_t)mt->width * (uint64_t)mt->height * 4ull;
        const size_t px_bytes = (px_bytes64 <= SIZE_MAX) ? (size_t)px_bytes64 : 0;
        mesh->skins[0].width = mt->width;
        mesh->skins[0].height = mt->height;
        if (px_bytes > 0 && mt->rgba) {
            mesh->skins[0].rgba = Z_Malloc(px_bytes);
            memcpy(mesh->skins[0].rgba, mt->rgba, px_bytes);
            if (mt->glow_rgba) {
                mesh->skins[0].glow_rgba = Z_Malloc(px_bytes);
                memcpy(mesh->skins[0].glow_rgba, mt->glow_rgba, px_bytes);
            }
        }

        const float inv_w = (mt->width > 0) ? (1.0f / (float)mt->width) : (1.0f / 64.0f);
        const float inv_h = (mt->height > 0) ? (1.0f / (float)mt->height) : (1.0f / 64.0f);

        uint32_t vcur = 0;
        uint32_t icur = 0;
        for (int f = 0; f < bsp->numfaces; f++) {
            const mface_t *face = &bsp->faces[f];
            int ti = (int)(face->texinfo - bsp->texinfo);
            if (ti < 0 || ti >= bsp->numtexinfo || face->numsurfedges < 3) continue;
            if (q1->texinfo_miptex[ti] != mt_idx) continue;

            vec3_t nrm;
            if (face->drawflags & DSURF_PLANEBACK) {
                VectorNegate(face->plane->normal, nrm);
            } else {
                VectorCopy(face->plane->normal, nrm);
            }

            const uint32_t first_v = vcur;
            for (int e = 0; e < face->numsurfedges; e++) {
                const msurfedge_t *se = &face->firstsurfedge[e];
                const medge_t *edge = &bsp->edges[se->edge];
                const vec_t *pt = bsp->vertices[edge->v[se->vert]].point;

                VectorCopy(pt, mesh->positions[vcur]);
                VectorCopy(nrm, mesh->normals[vcur]);
                mesh->tcoords[vcur][0] = (DotProduct(pt, face->texinfo->axis[0]) + face->texinfo->offset[0]) * inv_w;
                mesh->tcoords[vcur][1] = (DotProduct(pt, face->texinfo->axis[1]) + face->texinfo->offset[1]) * inv_h;
                AddPointToBounds(pt, mins, maxs);
                vcur++;
            }

            for (int e = 1; e < face->numsurfedges - 1; e++) {
                mesh->indices[icur++] = first_v;
                mesh->indices[icur++] = first_v + (uint32_t)e;
                mesh->indices[icur++] = first_v + (uint32_t)(e + 1);
            }
        }
    }

    VectorCopy(mins, out->frame_mins[0]);
    VectorCopy(maxs, out->frame_maxs[0]);
    out->frame_radius[0] = RadiusFromBounds(mins, maxs);

    Z_Free(mt_tris);
    Z_Free(mt_verts);
    BSP_Free(bsp);
    return Q_ERR_SUCCESS;
#else
    BSP_Free(bsp);
    return Q_ERR_INVALID_FORMAT;
#endif
}

void Q1_FreeBakedSPR(q1_baked_spr_t *spr)
{
    if (!spr) {
        return;
    }
    if (spr->frames) {
        for (uint32_t i = 0; i < spr->num_frames; i++) {
            Z_Freep(&spr->frames[i].rgba);
        }
        Z_Freep(&spr->frames);
    }
    memset(spr, 0, sizeof(*spr));
}

int Q1_LoadBakedSPR(const char *path, const byte *raw, size_t len, q1_baked_spr_t *out)
{
    if (!raw || !out) {
        return Q_ERR_INVALID_FORMAT;
    }
    memset(out, 0, sizeof(*out));

    if (len < 36) {
        return Q_ERR_FILE_TOO_SMALL;
    }

    const uint32_t ident = RL32(raw + 0);
    const uint32_t version = RL32(raw + 4);
    if (ident != Q1_SPR_IDENT || (version != Q1_SPR_VERSION && version != H2_SPR_VERSION_2)) {
        return Q_ERR_UNKNOWN_FORMAT;
    }

    if (!Q1_Palette_IsLoaded()) {
        Q1_Palette_Load();
    }

    const int32_t spr_type  = (int32_t)RL32(raw + 8);
    const int32_t numframes = (int32_t)RL32(raw + 24);
    if (numframes < 1 || numframes > Q1_MAX_SPR_FRAMES) {
        return Q_ERR_INVALID_FORMAT;
    }

    size_t pos = 36;
    q1_group_range_t *pose_groups = Z_Mallocz(sizeof(q1_group_range_t) * (size_t)numframes);
    q1_baked_spr_frame_t *frames = NULL;
    uint32_t frame_count = 0;
    uint32_t frame_cap = 0;

    for (int i = 0; i < numframes; i++) {
        if (pos + 4 > len) goto fail;
        int32_t ftype = (int32_t)RL32(raw + pos);
        pos += 4;
        int32_t gcount = 1;
        pose_groups[i].first_flat = (int)frame_count;
        if (ftype == 0) {
            pose_groups[i].count = 1;
            pose_groups[i].intervals[0] = 0.1f;
        } else {
            if (pos + 4 > len) goto fail;
            gcount = (int32_t)RL32(raw + pos);
            pos += 4;
            if (gcount < 1 || gcount > Q1_MAX_GROUP_SUB) goto fail;
            if (pos + (size_t)gcount * 4 > len) goto fail;
            pose_groups[i].count = gcount;
            for (int g = 0; g < gcount; g++) {
                float iv = LongToFloat(RL32(raw + pos + (size_t)g * 4));
                pose_groups[i].intervals[g] = (iv > 0.0f) ? iv : (0.1f * (float)(g + 1));
            }
            pos += (size_t)gcount * 4;
        }

        for (int g = 0; g < gcount; g++) {
            if (pos + 16 > len) goto fail;
            int32_t ox = (int32_t)RL32(raw + pos + 0);
            int32_t oy = (int32_t)RL32(raw + pos + 4);
            int32_t w  = (int32_t)RL32(raw + pos + 8);
            int32_t h  = (int32_t)RL32(raw + pos + 12);
            pos += 16;

            if (w < 1 || h < 1 || w > Q1_MAX_SPR_DIM || h > Q1_MAX_SPR_DIM) goto fail;
            const size_t px_count = (size_t)w * (size_t)h;
            if (pos + px_count > len) goto fail;

            if (frame_count >= frame_cap) {
                frame_cap = frame_cap ? frame_cap * 2 : 16;
                frames = Z_Realloc(frames, sizeof(q1_baked_spr_frame_t) * frame_cap);
            }
            q1_baked_spr_frame_t *df = &frames[frame_count++];
            df->width = w;
            df->height = h;
            df->origin_x = -ox;
            df->origin_y = oy;
            df->rgba = Z_Malloc(px_count * 4);
            Q1_UnpackIndexedRGBA(raw + pos, w, h, true, false, df->rgba, NULL);
            pos += px_count;
        }
    }

    if (path && path[0]) {
        q1_model_meta_t *meta = Q1_ModelMeta_FindOrAlloc(path);
        if (meta) {
            meta->flags = 0;
            meta->num_pose_groups = numframes;
            meta->pose_groups = pose_groups;
            pose_groups = NULL;
        }
    }
    Z_Free(pose_groups);

    out->spr_type = spr_type;
    out->num_frames = frame_count;
    out->frames = frames;
    return Q_ERR_SUCCESS;

fail:
    Z_Free(pose_groups);
    if (frames) {
        for (uint32_t i = 0; i < frame_count; i++) {
            Z_Freep(&frames[i].rgba);
        }
        Z_Free(frames);
    }
    Com_SetLastError("Truncated or malformed Quake 1 SPR");
    return Q_ERR_INVALID_FORMAT;
}
