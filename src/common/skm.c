/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

SKM1 skeletal model baker and Paintball 2 asset helpers, adapted from the
GPL-2.0-or-later SKM1 format in Victor Luchits' QFusion and Digital Paint:
Paintball 2 (https://github.com/rorgoroth/DigitalPaintball2).

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "format/skm.h"
#include "common/error.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#ifndef FNTECH2_SKM_NO_VFS
#include "common/common.h"
#include "common/files.h"
#include "common/jobs.h"
#else
void Com_SetLastError(const char *msg);
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float   quat[4];
    vec3_t  origin;
} skm_bonepose_t;

typedef struct {
    int32_t parent;
} skm_bone_t;

static void skm_quat_mul(const float q1[4], const float q2[4], float out[4])
{
    out[0] = q1[3] * q2[0] + q1[0] * q2[3] + q1[1] * q2[2] - q1[2] * q2[1];
    out[1] = q1[3] * q2[1] + q1[1] * q2[3] + q1[2] * q2[0] - q1[0] * q2[2];
    out[2] = q1[3] * q2[2] + q1[2] * q2[3] + q1[0] * q2[1] - q1[1] * q2[0];
    out[3] = q1[3] * q2[3] - q1[0] * q2[0] - q1[1] * q2[1] - q1[2] * q2[2];
}

static void skm_quat_transform(const float q[4], const vec3_t v, vec3_t out)
{
    float x2 = q[0] + q[0];
    float y2 = q[1] + q[1];
    float z2 = q[2] + q[2];
    float xx = q[0] * x2;
    float xy = q[0] * y2;
    float xz = q[0] * z2;
    float yy = q[1] * y2;
    float yz = q[1] * z2;
    float zz = q[2] * z2;
    float wx = q[3] * x2;
    float wy = q[3] * y2;
    float wz = q[3] * z2;

    out[0] = (1.0f - yy - zz) * v[0] + (xy - wz) * v[1] + (xz + wy) * v[2];
    out[1] = (xy + wz) * v[0] + (1.0f - xx - zz) * v[1] + (yz - wx) * v[2];
    out[2] = (xz - wy) * v[0] + (yz + wx) * v[1] + (1.0f - xx - yy) * v[2];
}

static void skm_concat_transforms(const float q1[4], const vec3_t v1,
                                  const float q2[4], const vec3_t v2,
                                  float out_q[4], vec3_t out_v)
{
    vec3_t rotated;
    skm_quat_mul(q1, q2, out_q);
    skm_quat_transform(q1, v2, rotated);
    out_v[0] = v1[0] + rotated[0];
    out_v[1] = v1[1] + rotated[1];
    out_v[2] = v1[2] + rotated[2];
}

static void skm_strip_lod_suffix(char *name)
{
    size_t len = strlen(name);
    if (len <= 2)
        return;
    if (name[len - 2] == '_' && name[len - 1] >= '0' && name[len - 1] <= '3')
        name[len - 2] = '\0';
}

static bool skm_check_range(uint64_t offset, uint64_t count, uint64_t elem_size, size_t total_len)
{
    if (offset > total_len)
        return false;
    if (elem_size != 0 && count > (total_len - offset) / elem_size)
        return false;
    return true;
}

static uint32_t skm_read_u32(const byte *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return LittleLong(v);
}

static int32_t skm_read_i32(const byte *p)
{
    return (int32_t)skm_read_u32(p);
}

static float skm_read_f32(const byte *p)
{
    float v;
    memcpy(&v, p, sizeof(v));
    return LittleFloat(v);
}

#ifndef FNTECH2_SKM_NO_VFS
typedef struct {
    const byte         *skm;
    const byte         *skp;
    const skm_bone_t   *bones;
    uint32_t            pose_nbones;
    uint32_t            pose_ofsframes;
    uint32_t            skm_nmeshes;
    uint32_t            skm_ofsmesh;
    skm_baked_t        *out;
    job_cancel_token_t *oom_cancel;
} skm_bake_job_t;

static void skm_bake_frame_range(void *user, uint32_t begin, uint32_t end, job_exec_ctx_t *ctx)
{
    const skm_bake_job_t *j = (const skm_bake_job_t *)user;
    (void)ctx;
    if (j->oom_cancel && Jobs_CancelTokenIsCancelled(j->oom_cancel))
        return;
    skm_bonepose_t *local_poses = (skm_bonepose_t *)malloc((size_t)j->pose_nbones * sizeof(*local_poses));
    skm_bonepose_t *world_poses = (skm_bonepose_t *)malloc((size_t)j->pose_nbones * sizeof(*world_poses));
    if (!local_poses || !world_poses) {
        free(local_poses);
        free(world_poses);
        if (j->oom_cancel)
            Jobs_CancelTokenRequest(j->oom_cancel);
        return;
    }

    for (uint32_t f = begin; f < end; f++) {
        const byte *fp = j->skp + j->pose_ofsframes + (size_t)f * sizeof(dskpframe_t);
        uint32_t ofs_bp = skm_read_u32(fp + SKM_MAX_NAME);

        for (uint32_t b = 0; b < j->pose_nbones; b++) {
            const byte *bp = j->skp + ofs_bp + (size_t)b * sizeof(dskpbonepose_t);
            for (int k = 0; k < 4; k++)
                local_poses[b].quat[k] = skm_read_f32(bp + (size_t)k * 4u);
            for (int k = 0; k < 3; k++)
                local_poses[b].origin[k] = skm_read_f32(bp + 16u + (size_t)k * 4u);

            int32_t parent = j->bones[b].parent;
            if (parent < 0) {
                world_poses[b] = local_poses[b];
            } else {
                skm_concat_transforms(world_poses[parent].quat, world_poses[parent].origin,
                                      local_poses[b].quat, local_poses[b].origin,
                                      world_poses[b].quat, world_poses[b].origin);
            }
        }

        ClearBounds(j->out->frame_mins[f], j->out->frame_maxs[f]);

        for (uint32_t m = 0; m < j->skm_nmeshes; m++) {
            const byte *mp = j->skm + j->skm_ofsmesh + (size_t)m * sizeof(dskmmesh_t);
            skm_baked_mesh_t *dst = &j->out->meshes[m];
            uint32_t ofs_verts = skm_read_u32(mp + 140);
            size_t cursor = ofs_verts;
            size_t base_v = (size_t)f * (size_t)dst->num_verts;

            for (uint32_t v = 0; v < dst->num_verts; v++) {
                uint32_t vbones = skm_read_u32(j->skm + cursor);
                cursor += sizeof(uint32_t);

                vec3_t pos = { 0.0f, 0.0f, 0.0f };
                vec3_t nrm = { 0.0f, 0.0f, 0.0f };

                for (uint32_t l = 0; l < vbones; l++) {
                    const byte *bvp = j->skm + cursor;
                    vec3_t b_org, b_nrm, x_org, x_nrm;
                    b_org[0] = skm_read_f32(bvp + 0);
                    b_org[1] = skm_read_f32(bvp + 4);
                    b_org[2] = skm_read_f32(bvp + 8);
                    float influence = skm_read_f32(bvp + 12);
                    b_nrm[0] = skm_read_f32(bvp + 16);
                    b_nrm[1] = skm_read_f32(bvp + 20);
                    b_nrm[2] = skm_read_f32(bvp + 24);
                    uint32_t bonenum = skm_read_u32(bvp + 28);
                    cursor += sizeof(dskmbonevert_t);

                    const skm_bonepose_t *pose = &world_poses[bonenum];
                    skm_quat_transform(pose->quat, b_org, x_org);
                    skm_quat_transform(pose->quat, b_nrm, x_nrm);

                    pos[0] += x_org[0] + influence * pose->origin[0];
                    pos[1] += x_org[1] + influence * pose->origin[1];
                    pos[2] += x_org[2] + influence * pose->origin[2];
                    nrm[0] += x_nrm[0];
                    nrm[1] += x_nrm[1];
                    nrm[2] += x_nrm[2];
                }

                float nlen = VectorLength(nrm);
                if (nlen > 1e-6f) {
                    float inv = 1.0f / nlen;
                    VectorScale(nrm, inv, nrm);
                } else {
                    VectorSet(nrm, 0.0f, 0.0f, 1.0f);
                }

                VectorCopy(pos, dst->positions[base_v + v]);
                VectorCopy(nrm, dst->normals[base_v + v]);
                AddPointToBounds(pos, j->out->frame_mins[f], j->out->frame_maxs[f]);
            }
        }

        j->out->frame_radius[f] = RadiusFromBounds(j->out->frame_mins[f], j->out->frame_maxs[f]);
    }

    free(local_poses);
    free(world_poses);
}
#endif

void SKM_FreeBaked(skm_baked_t *baked)
{
    if (!baked)
        return;

    if (baked->meshes) {
        for (uint32_t m = 0; m < baked->num_meshes; m++) {
            free(baked->meshes[m].tcoords);
            free(baked->meshes[m].indices);
            free(baked->meshes[m].positions);
            free(baked->meshes[m].normals);
        }
        free(baked->meshes);
    }
    free(baked->frame_mins);
    free(baked->frame_maxs);
    free(baked->frame_radius);
    memset(baked, 0, sizeof(*baked));
}

int SKM_BakeFromBuffers(const char *model_name,
                        const void *skm_data, size_t skm_len,
                        const void *skp_data, size_t skp_len,
                        skm_baked_t *out)
{
    const byte *skm = (const byte *)skm_data;
    const byte *skp = (const byte *)skp_data;
    skm_bone_t *bones = NULL;
    skm_bonepose_t *world_poses = NULL;
    skm_bonepose_t *local_poses = NULL;
    int err = Q_ERR_INVALID_FORMAT;

    if (!out)
        return Q_ERR(EINVAL);
    memset(out, 0, sizeof(*out));

    if (!skm || !skp || skm_len < sizeof(dskmheader_t) || skp_len < sizeof(dskpheader_t)) {
        Com_SetLastError("SKM/SKP file too small");
        return Q_ERR_FILE_TOO_SMALL;
    }

    uint32_t skm_ident   = skm_read_u32(skm + 0);
    uint32_t skm_type    = skm_read_u32(skm + 4);
    uint32_t skm_fsize   = skm_read_u32(skm + 8);
    uint32_t skm_nbones  = skm_read_u32(skm + 12);
    uint32_t skm_nmeshes = skm_read_u32(skm + 16);
    uint32_t skm_ofsmesh = skm_read_u32(skm + 20);

    if (skm_ident != SKM_IDENT)
        return Q_ERR_UNKNOWN_FORMAT;
    if (skm_type != SKM_MODELTYPE || skm_fsize > SKM_MAX_FILESIZE || skm_fsize > skm_len) {
        Com_SetLastError("SKM bad type or file size");
        return Q_ERR_INVALID_FORMAT;
    }
    if (skm_nbones == 0 || skm_nbones > SKM_MAX_BONES ||
        skm_nmeshes == 0 || skm_nmeshes > SKM_MAX_MESHES) {
        Com_SetLastError("SKM bad bone or mesh count");
        return Q_ERR_INVALID_FORMAT;
    }
    if (!skm_check_range(skm_ofsmesh, skm_nmeshes, sizeof(dskmmesh_t), skm_len)) {
        Com_SetLastError("SKM meshes out of bounds");
        return Q_ERR_INVALID_FORMAT;
    }

    uint32_t pose_ident   = skm_read_u32(skp + 0);
    uint32_t pose_type    = skm_read_u32(skp + 4);
    uint32_t pose_fsize   = skm_read_u32(skp + 8);
    uint32_t pose_nbones  = skm_read_u32(skp + 12);
    uint32_t pose_nframes = skm_read_u32(skp + 16);
    uint32_t pose_ofsbones = skm_read_u32(skp + 20);
    uint32_t pose_ofsframes = skm_read_u32(skp + 24);

    if (pose_ident != SKM_IDENT || pose_type != SKM_MODELTYPE ||
        pose_fsize > SKM_MAX_FILESIZE || pose_fsize > skp_len) {
        Com_SetLastError("SKP bad header");
        return Q_ERR_INVALID_FORMAT;
    }
    if (pose_nbones != skm_nbones || pose_nframes == 0 || pose_nframes > SKM_MAX_FRAMES) {
        Com_SetLastError("SKP bone/frame count mismatch");
        return Q_ERR_INVALID_FORMAT;
    }
    if (!skm_check_range(pose_ofsbones, pose_nbones, sizeof(dskpbone_t), skp_len) ||
        !skm_check_range(pose_ofsframes, pose_nframes, sizeof(dskpframe_t), skp_len)) {
        Com_SetLastError("SKP bones/frames out of bounds");
        return Q_ERR_INVALID_FORMAT;
    }

    bones = (skm_bone_t *)calloc(pose_nbones, sizeof(*bones));
    local_poses = (skm_bonepose_t *)calloc(pose_nbones, sizeof(*local_poses));
    world_poses = (skm_bonepose_t *)calloc(pose_nbones, sizeof(*world_poses));
    out->frame_mins = (vec3_t *)calloc(pose_nframes, sizeof(vec3_t));
    out->frame_maxs = (vec3_t *)calloc(pose_nframes, sizeof(vec3_t));
    out->frame_radius = (float *)calloc(pose_nframes, sizeof(float));
    out->meshes = (skm_baked_mesh_t *)calloc(skm_nmeshes, sizeof(*out->meshes));
    if (!bones || !local_poses || !world_poses ||
        !out->frame_mins || !out->frame_maxs || !out->frame_radius || !out->meshes) {
        err = Q_ERR(ENOMEM);
        goto fail;
    }

    out->num_frames = pose_nframes;
    out->num_meshes = skm_nmeshes;

    for (uint32_t b = 0; b < pose_nbones; b++) {
        const byte *bp = skp + pose_ofsbones + (size_t)b * sizeof(dskpbone_t);
        int32_t parent = skm_read_i32(bp + SKM_MAX_NAME);
        if (parent < -1 || parent >= (int32_t)b) {
            Com_SetLastError("SKP invalid bone parent hierarchy");
            goto fail;
        }
        bones[b].parent = parent;
    }

    /* Validate and allocate mesh buffers, read UVs & indices once. */
    for (uint32_t m = 0; m < skm_nmeshes; m++) {
        const byte *mp = skm + skm_ofsmesh + (size_t)m * sizeof(dskmmesh_t);
        skm_baked_mesh_t *dst = &out->meshes[m];

        memcpy(dst->shadername, mp, SKM_MAX_NAME);
        dst->shadername[SKM_MAX_NAME - 1] = '\0';
        memcpy(dst->name, mp + SKM_MAX_NAME, SKM_MAX_NAME);
        dst->name[SKM_MAX_NAME - 1] = '\0';
        skm_strip_lod_suffix(dst->name);

        uint32_t num_verts = skm_read_u32(mp + 128);
        uint32_t num_tris  = skm_read_u32(mp + 132);
        uint32_t num_refs  = skm_read_u32(mp + 136);
        uint32_t ofs_verts = skm_read_u32(mp + 140);
        uint32_t ofs_tcs   = skm_read_u32(mp + 144);
        uint32_t ofs_idx   = skm_read_u32(mp + 148);
        uint32_t ofs_refs  = skm_read_u32(mp + 152);

        if (num_verts < 3 || num_verts > SKM_MAX_VERTS ||
            num_tris == 0 || num_tris > SKM_MAX_TRIS ||
            num_refs > SKM_MAX_BONES) {
            Com_SetLastError("SKM bad mesh vertex/triangle count");
            goto fail;
        }
        if (!skm_check_range(ofs_tcs, num_verts, sizeof(dskmcoord_t), skm_len) ||
            !skm_check_range(ofs_idx, (uint64_t)num_tris * 3u, sizeof(uint32_t), skm_len) ||
            !skm_check_range(ofs_refs, num_refs, sizeof(uint32_t), skm_len) ||
            ofs_verts >= skm_len) {
            Com_SetLastError("SKM mesh arrays out of bounds");
            goto fail;
        }

        /* Validate variable-length vertex weight stream before allocating. */
        size_t cursor = ofs_verts;
        for (uint32_t v = 0; v < num_verts; v++) {
            if (cursor + sizeof(uint32_t) > skm_len) {
                Com_SetLastError("SKM vertex stream truncated");
                goto fail;
            }
            uint32_t vbones = skm_read_u32(skm + cursor);
            cursor += sizeof(uint32_t);
            if (vbones == 0 || vbones > SKM_MAX_VERT_BONES ||
                !skm_check_range(cursor, vbones, sizeof(dskmbonevert_t), skm_len)) {
                Com_SetLastError("SKM vertex bone weights out of bounds");
                goto fail;
            }
            for (uint32_t l = 0; l < vbones; l++) {
                uint32_t bonenum = skm_read_u32(skm + cursor + 28);
                if (bonenum >= skm_nbones) {
                    Com_SetLastError("SKM vertex bone index out of range");
                    goto fail;
                }
                cursor += sizeof(dskmbonevert_t);
            }
        }

        size_t total_frame_verts = (size_t)pose_nframes * (size_t)num_verts;
        dst->num_verts = num_verts;
        dst->num_tris = num_tris;
        dst->tcoords = (vec2_t *)calloc(num_verts, sizeof(vec2_t));
        dst->indices = (uint32_t *)calloc((size_t)num_tris * 3u, sizeof(uint32_t));
        dst->positions = (vec3_t *)calloc(total_frame_verts, sizeof(vec3_t));
        dst->normals = (vec3_t *)calloc(total_frame_verts, sizeof(vec3_t));
        if (!dst->tcoords || !dst->indices || !dst->positions || !dst->normals) {
            err = Q_ERR(ENOMEM);
            goto fail;
        }

        for (uint32_t v = 0; v < num_verts; v++) {
            const byte *tp = skm + ofs_tcs + (size_t)v * sizeof(dskmcoord_t);
            dst->tcoords[v][0] = skm_read_f32(tp + 0);
            dst->tcoords[v][1] = skm_read_f32(tp + 4);
        }

        for (uint32_t i = 0; i < num_tris * 3u; i++) {
            uint32_t idx = skm_read_u32(skm + ofs_idx + (size_t)i * sizeof(uint32_t));
            if (idx >= num_verts) {
                Com_SetLastError("SKM triangle index out of range");
                goto fail;
            }
            dst->indices[i] = idx;
        }
    }

    /* Validate frame bone-pose offsets upfront so baking can run in parallel. */
    for (uint32_t f = 0; f < pose_nframes; f++) {
        const byte *fp = skp + pose_ofsframes + (size_t)f * sizeof(dskpframe_t);
        uint32_t ofs_bp = skm_read_u32(fp + SKM_MAX_NAME);
        if (!skm_check_range(ofs_bp, pose_nbones, sizeof(dskpbonepose_t), skp_len)) {
            Com_SetLastError("SKP frame bone poses out of bounds");
            goto fail;
        }
    }

#ifndef FNTECH2_SKM_NO_VFS
    if (pose_nframes >= 8u && Jobs_IsThreaded()) {
        job_cancel_token_t oom_cancel;
        Jobs_CancelTokenInit(&oom_cancel);
        skm_bake_job_t pjob = {
            .skm = skm,
            .skp = skp,
            .bones = bones,
            .pose_nbones = pose_nbones,
            .pose_ofsframes = pose_ofsframes,
            .skm_nmeshes = skm_nmeshes,
            .skm_ofsmesh = skm_ofsmesh,
            .out = out,
            .oom_cancel = &oom_cancel,
        };
        Jobs_ParallelFor("skm_bake_frames", pose_nframes, 4u, JOB_PRIORITY_HIGH,
                         skm_bake_frame_range, &pjob, &oom_cancel);
        if (Jobs_CancelTokenIsCancelled(&oom_cancel)) {
            Com_SetLastError("Out of memory baking SKM frames");
            err = Q_ERR(ENOMEM);
            goto fail;
        }
        free(bones);
        free(local_poses);
        free(world_poses);
        (void)model_name;
        return Q_ERR_SUCCESS;
    }
#endif
    /* Evaluate hierarchical bone poses and skin every frame into local model space. */
    for (uint32_t f = 0; f < pose_nframes; f++) {
        const byte *fp = skp + pose_ofsframes + (size_t)f * sizeof(dskpframe_t);
        uint32_t ofs_bp = skm_read_u32(fp + SKM_MAX_NAME);

        for (uint32_t b = 0; b < pose_nbones; b++) {
            const byte *bp = skp + ofs_bp + (size_t)b * sizeof(dskpbonepose_t);
            for (int k = 0; k < 4; k++)
                local_poses[b].quat[k] = skm_read_f32(bp + (size_t)k * 4u);
            for (int k = 0; k < 3; k++)
                local_poses[b].origin[k] = skm_read_f32(bp + 16u + (size_t)k * 4u);

            int32_t parent = bones[b].parent;
            if (parent < 0) {
                world_poses[b] = local_poses[b];
            } else {
                skm_concat_transforms(world_poses[parent].quat, world_poses[parent].origin,
                                      local_poses[b].quat, local_poses[b].origin,
                                      world_poses[b].quat, world_poses[b].origin);
            }
        }

        ClearBounds(out->frame_mins[f], out->frame_maxs[f]);

        for (uint32_t m = 0; m < skm_nmeshes; m++) {
            const byte *mp = skm + skm_ofsmesh + (size_t)m * sizeof(dskmmesh_t);
            skm_baked_mesh_t *dst = &out->meshes[m];
            uint32_t ofs_verts = skm_read_u32(mp + 140);
            size_t cursor = ofs_verts;
            size_t base_v = (size_t)f * (size_t)dst->num_verts;

            for (uint32_t v = 0; v < dst->num_verts; v++) {
                uint32_t vbones = skm_read_u32(skm + cursor);
                cursor += sizeof(uint32_t);

                vec3_t pos = { 0.0f, 0.0f, 0.0f };
                vec3_t nrm = { 0.0f, 0.0f, 0.0f };

                for (uint32_t l = 0; l < vbones; l++) {
                    const byte *bvp = skm + cursor;
                    vec3_t b_org, b_nrm, x_org, x_nrm;
                    b_org[0] = skm_read_f32(bvp + 0);
                    b_org[1] = skm_read_f32(bvp + 4);
                    b_org[2] = skm_read_f32(bvp + 8);
                    float influence = skm_read_f32(bvp + 12);
                    b_nrm[0] = skm_read_f32(bvp + 16);
                    b_nrm[1] = skm_read_f32(bvp + 20);
                    b_nrm[2] = skm_read_f32(bvp + 24);
                    uint32_t bonenum = skm_read_u32(bvp + 28);
                    cursor += sizeof(dskmbonevert_t);

                    const skm_bonepose_t *pose = &world_poses[bonenum];
                    skm_quat_transform(pose->quat, b_org, x_org);
                    skm_quat_transform(pose->quat, b_nrm, x_nrm);

                    pos[0] += x_org[0] + influence * pose->origin[0];
                    pos[1] += x_org[1] + influence * pose->origin[1];
                    pos[2] += x_org[2] + influence * pose->origin[2];
                    nrm[0] += x_nrm[0];
                    nrm[1] += x_nrm[1];
                    nrm[2] += x_nrm[2];
                }

                float nlen = VectorLength(nrm);
                if (nlen > 1e-6f) {
                    float inv = 1.0f / nlen;
                    VectorScale(nrm, inv, nrm);
                } else {
                    VectorSet(nrm, 0.0f, 0.0f, 1.0f);
                }

                VectorCopy(pos, dst->positions[base_v + v]);
                VectorCopy(nrm, dst->normals[base_v + v]);
                AddPointToBounds(pos, out->frame_mins[f], out->frame_maxs[f]);
            }
        }

        out->frame_radius[f] = RadiusFromBounds(out->frame_mins[f], out->frame_maxs[f]);
    }

    free(bones);
    free(local_poses);
    free(world_poses);
    (void)model_name;
    return Q_ERR_SUCCESS;

fail:
    free(bones);
    free(local_poses);
    free(world_poses);
    SKM_FreeBaked(out);
    return err;
}

int SKM_Paintball2TeamSkinIndex(const char *skin_name)
{
    if (!skin_name || !skin_name[0])
        return -1;
    if (!Q_stricmp(skin_name, "pb2r"))
        return 0;
    if (!Q_stricmp(skin_name, "pb2b"))
        return 1;
    if (!Q_stricmp(skin_name, "pb2p"))
        return 2;
    if (!Q_stricmp(skin_name, "pb2y"))
        return 3;
    return -1;
}

bool Paintball2_BuildHr4Path(const char *normalized_path, char *dst, size_t dst_size)
{
    if (!normalized_path || !dst || dst_size < 8)
        return false;
    if (!Q_strncasecmp(normalized_path, "pics/", 5))
        return false;
    if (strstr(normalized_path, "/hr4/") || strstr(normalized_path, "/HR4/"))
        return false;

    const char *slash = strrchr(normalized_path, '/');
    if (!slash || slash == normalized_path || !slash[1])
        return false;

    size_t dir_len = (size_t)(slash - normalized_path);
    size_t file_len = strlen(slash + 1);
    if (dir_len + 5 + file_len + 1 > dst_size)
        return false;

    memcpy(dst, normalized_path, dir_len);
    memcpy(dst + dir_len, "/hr4/", 5);
    memcpy(dst + dir_len + 5, slash + 1, file_len + 1);
    return true;
}

static bool pb2_stem_eq(const char *path, size_t baselen, const char *target)
{
    return strlen(target) == baselen && !Q_strncasecmp(path, target, baselen);
}

static bool pb2_stem_prefix(const char *path, size_t baselen, const char *prefix)
{
    size_t plen = strlen(prefix);
    return baselen >= plen && !Q_strncasecmp(path, prefix, plen);
}

bool Paintball2_OverrideLogicalDimensions(const char *normalized_path, int *width, int *height)
{
    if (!normalized_path || !width || !height)
        return false;

    const char *ext = COM_FileExtension(normalized_path);
    size_t baselen = (ext && *ext == '.') ? (size_t)(ext - normalized_path) : strlen(normalized_path);

    /* World texture logical dimensions from Paintball 2 gl_image.c */
    if (pb2_stem_eq(normalized_path, baselen, "textures/pball/b_flag1") ||
        pb2_stem_eq(normalized_path, baselen, "textures/pball/y_flag1") ||
        pb2_stem_eq(normalized_path, baselen, "textures/pball/p_flag1") ||
        pb2_stem_eq(normalized_path, baselen, "textures/pball/r_flag1")) {
        *width = 96;
        *height = 96;
        return true;
    }
    if (pb2_stem_eq(normalized_path, baselen, "textures/pball/ksplat2")) {
        *width = 288;
        *height = 128;
        return true;
    }

    /* HUD pic logical dimensions from Paintball 2 scripts/hud.txt */
    if (!Q_strncasecmp(normalized_path, "pics/", 5)) {
        if (pb2_stem_prefix(normalized_path, baselen, "pics/mask_") ||
            pb2_stem_prefix(normalized_path, baselen, "pics/anum_") ||
            pb2_stem_prefix(normalized_path, baselen, "pics/barrel") ||
            pb2_stem_eq(normalized_path, baselen, "pics/hopper100") ||
            pb2_stem_eq(normalized_path, baselen, "pics/hopper200") ||
            pb2_stem_eq(normalized_path, baselen, "pics/grensmoke") ||
            pb2_stem_eq(normalized_path, baselen, "pics/grenpaint") ||
            pb2_stem_prefix(normalized_path, baselen, "pics/i_blue") ||
            pb2_stem_prefix(normalized_path, baselen, "pics/i_red") ||
            pb2_stem_prefix(normalized_path, baselen, "pics/i_purple") ||
            pb2_stem_prefix(normalized_path, baselen, "pics/i_yellow")) {
            /* Keep anum_minus at its native 16x24 PCX size; digits anum_0..9 are 64x64 TGAs scaled to 32x32. */
            if (pb2_stem_eq(normalized_path, baselen, "pics/anum_minus"))
                return false;
            *width = 32;
            *height = 32;
            return true;
        }
        if (pb2_stem_eq(normalized_path, baselen, "pics/co2_12g") ||
            pb2_stem_eq(normalized_path, baselen, "pics/co2_12gx")) {
            *width = 8;
            *height = 20;
            return true;
        }
        if (pb2_stem_eq(normalized_path, baselen, "pics/co2_7oz_2x") ||
            pb2_stem_eq(normalized_path, baselen, "pics/co2_12oz_2x") ||
            pb2_stem_eq(normalized_path, baselen, "pics/co2_20oz_2x")) {
            *width = 32;
            *height = 20;
            return true;
        }
        if (pb2_stem_eq(normalized_path, baselen, "pics/pbscores")) {
            *width = 320;
            *height = 240;
            return true;
        }
        if (pb2_stem_eq(normalized_path, baselen, "pics/loading")) {
            *width = 128;
            *height = 32;
            return true;
        }
    }

    return false;
}

static void skm_trim_line(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && ((unsigned char)s[len - 1] <= ' '))
        s[--len] = '\0';
}

bool SKM_ApplySkinBuffer(const char *skin_text, uint32_t skin_slot, skm_baked_t *baked)
{
    if (!skin_text || !baked || skin_slot >= SKM_MAX_BAKED_SKINS)
        return false;

    bool matched_any = false;
    const char *p = skin_text;
    while (*p) {
        char line[MAX_QPATH * 2];
        size_t i = 0;
        while (*p && *p != '\r' && *p != '\n') {
            if (i + 1 < sizeof(line))
                line[i++] = *p;
            p++;
        }
        line[i] = '\0';
        while (*p == '\r' || *p == '\n')
            p++;

        skm_trim_line(line);
        char *comma = strchr(line, ',');
        if (!comma || comma == line || !comma[1])
            continue;
        *comma = '\0';
        char *img = comma + 1;
        while (*img && (unsigned char)*img <= ' ')
            img++;
        skm_trim_line(line);
        if (!img[0])
            continue;

        for (uint32_t m = 0; m < baked->num_meshes; m++) {
            if (!Q_stricmp(baked->meshes[m].shadername, line)) {
                Q_strlcpy(baked->meshes[m].skin_names[skin_slot], img, MAX_QPATH);
#ifndef FNTECH2_SKM_NO_VFS
                FS_NormalizePath(baked->meshes[m].skin_names[skin_slot]);
#else
                for (char *c = baked->meshes[m].skin_names[skin_slot]; *c; c++) {
                    if (*c == '\\') *c = '/';
                }
#endif
                if (baked->meshes[m].num_skins <= skin_slot)
                    baked->meshes[m].num_skins = skin_slot + 1;
                matched_any = true;
            }
        }
    }
    return matched_any;
}

#ifndef FNTECH2_SKM_NO_VFS
static void skm_build_default_skin_path(const char *dir, const char *shadername,
                                        char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0)
        return;

    if (strchr(shadername, '/') || strchr(shadername, '\\')) {
        Q_strlcpy(dst, shadername, dst_size);
    } else {
        Q_concat(dst, dst_size, dir, shadername);
    }
    FS_NormalizePath(dst);

    if (*COM_FileExtension(dst) == '\0') {
        Q_strlcat(dst, ".pcx", dst_size);
    }
}

static bool skm_apply_skin_file(const char *skin_file_path, uint32_t skin_slot, skm_baked_t *baked)
{
    char *buf = NULL;
    int len = FS_LoadFile(skin_file_path, (void **)&buf);
    if (len <= 0 || !buf) {
        if (buf)
            FS_FreeFile(buf);
        return false;
    }

    bool matched_any = SKM_ApplySkinBuffer(buf, skin_slot, baked);
    FS_FreeFile(buf);
    return matched_any;
}

int SKM_LoadBaked(const char *skm_path, const void *skm_data, size_t skm_len,
                  skm_baked_t *out)
{
    char stem[MAX_QPATH];
    char dir[MAX_QPATH];
    char cfg_path[MAX_QPATH];
    char skp_path[MAX_QPATH];

    COM_StripExtension(stem, skm_path, sizeof(stem));
    Q_strlcpy(dir, skm_path, sizeof(dir));
    char *last_slash = strrchr(dir, '/');
    if (last_slash)
        last_slash[1] = '\0';
    else
        dir[0] = '\0';

    /* Optional <stem>.cfg may specify "import <pose_file>" */
    skp_path[0] = '\0';
    if (Q_concat(cfg_path, sizeof(cfg_path), stem, ".cfg") < sizeof(cfg_path)) {
        char *cfg_buf = NULL;
        int cfg_len = FS_LoadFile(cfg_path, (void **)&cfg_buf);
        if (cfg_len > 0 && cfg_buf) {
            const char *p = cfg_buf;
            while (p && *p) {
                const char *tok = COM_Parse(&p);
                if (!tok[0])
                    break;
                if (!Q_stricmp(tok, "import")) {
                    const char *imp = COM_Parse(&p);
                    if (imp[0]) {
                        char imp_stem[MAX_QPATH];
                        COM_StripExtension(imp_stem, imp, sizeof(imp_stem));
                        Q_concat(skp_path, sizeof(skp_path), imp_stem, ".skp");
                    }
                    break;
                }
            }
        }
        if (cfg_buf)
            FS_FreeFile(cfg_buf);
    }

    if (!skp_path[0]) {
        if (Q_concat(skp_path, sizeof(skp_path), stem, ".skp") >= sizeof(skp_path))
            return Q_ERR(ENAMETOOLONG);
    }

    byte *skp_data = NULL;
    int skp_len = FS_LoadFile(skp_path, (void **)&skp_data);
    if (!skp_data || skp_len <= 0) {
        if (skp_data)
            FS_FreeFile(skp_data);
        Com_SetLastError("Could not find companion SKP pose file");
        return skp_len < 0 ? skp_len : Q_ERR(ENOENT);
    }

    int ret = SKM_BakeFromBuffers(skm_path, skm_data, skm_len, skp_data, (size_t)skp_len, out);
    FS_FreeFile(skp_data);
    if (ret < 0)
        return ret;

    /* Check Paintball 2 multi-mesh team .skin files (pb2r/pb2b/pb2p/pb2y) in model directory. */
    static const char *const pb2_team_skins[4] = {
        "pb2r.skin", "pb2b.skin", "pb2p.skin", "pb2y.skin"
    };
    bool has_team_skins = false;
    for (uint32_t s = 0; s < 4; s++) {
        char skin_path[MAX_QPATH];
        if (Q_concat(skin_path, sizeof(skin_path), dir, pb2_team_skins[s]) < sizeof(skin_path)) {
            if (skm_apply_skin_file(skin_path, s, out))
                has_team_skins = true;
        }
    }

    /* Populate per-mesh skin lists / defaults for meshes without team .skin overrides. */
    for (uint32_t m = 0; m < out->num_meshes; m++) {
        skm_baked_mesh_t *mesh = &out->meshes[m];
        if (has_team_skins && mesh->num_skins > 0) {
            /* Fill any missing team slot from slot 0 or <dir><shadername>. */
            char fallback[MAX_QPATH];
            skm_build_default_skin_path(dir, mesh->shadername, fallback, sizeof(fallback));
            for (uint32_t s = 0; s < mesh->num_skins; s++) {
                if (!mesh->skin_names[s][0]) {
                    Q_strlcpy(mesh->skin_names[s],
                              mesh->skin_names[0][0] ? mesh->skin_names[0] : fallback,
                              MAX_QPATH);
                }
            }
            continue;
        }

        /* Try <dir><shadername>.skinlist first (matches Paintball 2 R_RegisterModel). */
        char list_path[MAX_QPATH];
        if (Q_concat(list_path, sizeof(list_path), dir, mesh->shadername, ".skinlist") < sizeof(list_path)) {
            char *list_buf = NULL;
            int list_len = FS_LoadFile(list_path, (void **)&list_buf);
            if (list_len > 0 && list_buf) {
                const char *p = list_buf;
                while (*p && mesh->num_skins < SKM_MAX_BAKED_SKINS) {
                    char line[MAX_QPATH];
                    size_t i = 0;
                    while (*p && *p != '\r' && *p != '\n') {
                        if (i + 1 < sizeof(line))
                            line[i++] = *p;
                        p++;
                    }
                    line[i] = '\0';
                    while (*p == '\r' || *p == '\n')
                        p++;
                    skm_trim_line(line);
                    if (line[0]) {
                        Q_strlcpy(mesh->skin_names[mesh->num_skins], line, MAX_QPATH);
                        FS_NormalizePath(mesh->skin_names[mesh->num_skins]);
                        mesh->num_skins++;
                    }
                }
            }
            if (list_buf)
                FS_FreeFile(list_buf);
        }

        if (mesh->num_skins == 0) {
            skm_build_default_skin_path(dir, mesh->shadername,
                                        mesh->skin_names[0], sizeof(mesh->skin_names[0]));
            mesh->num_skins = 1;
        }
    }

    return Q_ERR_SUCCESS;
}
#endif
