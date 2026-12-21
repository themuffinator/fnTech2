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

#include "format/skm.h"
#include "common/error.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_last_err[256];

void Com_SetLastError(const char *msg)
{
    Q_strlcpy(g_last_err, msg ? msg : "", sizeof(g_last_err));
}

const char *Com_GetLastError(void)
{
    return g_last_err;
}

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}

void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    fprintf(stderr, "Com_Error: %s\n", fmt ? fmt : "");
    exit(1);
}

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(fabsf((a) - (b)) <= (eps))

static void build_test_skm_skp(byte **out_skm, size_t *out_skm_len,
                               byte **out_skp, size_t *out_skp_len,
                               bool bad_bone_index, bool bad_parent)
{
    /* 2 bones: root (parent=-1), child (parent=0); 1 mesh with 3 verts, 1 tri; 2 frames. */
    const uint32_t num_bones = 2;
    const uint32_t num_meshes = 1;
    const uint32_t num_verts = 3;
    const uint32_t num_tris = 1;
    const uint32_t num_frames = 2;

    const uint32_t ofs_meshes = sizeof(dskmheader_t);
    const uint32_t ofs_verts = ofs_meshes + sizeof(dskmmesh_t);
    const uint32_t verts_size = num_verts * (sizeof(uint32_t) + sizeof(dskmbonevert_t));
    const uint32_t ofs_tcs = ofs_verts + verts_size;
    const uint32_t ofs_idx = ofs_tcs + num_verts * sizeof(dskmcoord_t);
    const uint32_t ofs_ref = ofs_idx + num_tris * 3 * sizeof(uint32_t);
    const uint32_t skm_size = ofs_ref + num_bones * sizeof(uint32_t);

    byte *skm = (byte *)calloc(1, skm_size);
    dskmheader_t *hdr = (dskmheader_t *)skm;
    hdr->ident = LittleLong(SKM_IDENT);
    hdr->type = LittleLong(SKM_MODELTYPE);
    hdr->filesize = LittleLong(skm_size);
    hdr->num_bones = LittleLong(num_bones);
    hdr->num_meshes = LittleLong(num_meshes);
    hdr->ofs_meshes = LittleLong(ofs_meshes);

    dskmmesh_t *mh = (dskmmesh_t *)(skm + ofs_meshes);
    Q_strlcpy(mh->shadername, "dpchar1_jersey", sizeof(mh->shadername));
    Q_strlcpy(mh->meshname, "body_0", sizeof(mh->meshname));
    mh->num_verts = LittleLong(num_verts);
    mh->num_tris = LittleLong(num_tris);
    mh->num_references = LittleLong(num_bones);
    mh->ofs_verts = LittleLong(ofs_verts);
    mh->ofs_texcoords = LittleLong(ofs_tcs);
    mh->ofs_indices = LittleLong(ofs_idx);
    mh->ofs_references = LittleLong(ofs_ref);

    const float vpos[3][3] = {
        { 1.0f, 0.0f, 0.0f },
        { 0.0f, 2.0f, 0.0f },
        { 0.0f, 0.0f, 3.0f },
    };
    byte *vp = skm + ofs_verts;
    for (uint32_t v = 0; v < num_verts; v++) {
        uint32_t nb = LittleLong(1);
        memcpy(vp, &nb, sizeof(nb));
        vp += sizeof(nb);
        dskmbonevert_t bv;
        memset(&bv, 0, sizeof(bv));
        bv.origin[0] = LittleFloat(vpos[v][0]);
        bv.origin[1] = LittleFloat(vpos[v][1]);
        bv.origin[2] = LittleFloat(vpos[v][2]);
        bv.influence = LittleFloat(1.0f);
        bv.normal[0] = LittleFloat(1.0f);
        bv.normal[1] = LittleFloat(0.0f);
        bv.normal[2] = LittleFloat(0.0f);
        /* Vertex 0 bound to root bone 0; vertices 1 & 2 bound to child bone 1. */
        uint32_t bidx = (v == 0) ? 0u : (bad_bone_index ? 99u : 1u);
        bv.bonenum = LittleLong(bidx);
        memcpy(vp, &bv, sizeof(bv));
        vp += sizeof(bv);
    }

    dskmcoord_t *tcs = (dskmcoord_t *)(skm + ofs_tcs);
    tcs[0].st[0] = LittleFloat(0.0f); tcs[0].st[1] = LittleFloat(0.0f);
    tcs[1].st[0] = LittleFloat(1.0f); tcs[1].st[1] = LittleFloat(0.0f);
    tcs[2].st[0] = LittleFloat(0.5f); tcs[2].st[1] = LittleFloat(1.0f);

    uint32_t *idx = (uint32_t *)(skm + ofs_idx);
    idx[0] = LittleLong(0);
    idx[1] = LittleLong(1);
    idx[2] = LittleLong(2);

    const uint32_t ofs_bones = sizeof(dskpheader_t);
    const uint32_t ofs_frames = ofs_bones + num_bones * sizeof(dskpbone_t);
    const uint32_t ofs_poses = ofs_frames + num_frames * sizeof(dskpframe_t);
    const uint32_t skp_size = ofs_poses + num_frames * num_bones * sizeof(dskpbonepose_t);

    byte *skp = (byte *)calloc(1, skp_size);
    dskpheader_t *ph = (dskpheader_t *)skp;
    ph->ident = LittleLong(SKM_IDENT);
    ph->type = LittleLong(SKM_MODELTYPE);
    ph->filesize = LittleLong(skp_size);
    ph->num_bones = LittleLong(num_bones);
    ph->num_frames = LittleLong(num_frames);
    ph->ofs_bones = LittleLong(ofs_bones);
    ph->ofs_frames = LittleLong(ofs_frames);

    dskpbone_t *bones = (dskpbone_t *)(skp + ofs_bones);
    Q_strlcpy(bones[0].name, "root", sizeof(bones[0].name));
    bones[0].parent = LittleLong(bad_parent ? 0 : -1);
    Q_strlcpy(bones[1].name, "child", sizeof(bones[1].name));
    bones[1].parent = LittleLong(0);

    dskpframe_t *frames = (dskpframe_t *)(skp + ofs_frames);
    for (uint32_t f = 0; f < num_frames; f++) {
        uint32_t pose_ofs = ofs_poses + f * num_bones * (uint32_t)sizeof(dskpbonepose_t);
        Q_snprintf(frames[f].name, sizeof(frames[f].name), "frame_%u", f);
        frames[f].ofs_bonepositions = LittleLong(pose_ofs);

        dskpbonepose_t *bp = (dskpbonepose_t *)(skp + pose_ofs);
        if (f == 0) {
            /* Frame 0: identity root at (10,0,0), identity child at local (0,5,0). */
            bp[0].quat[3] = LittleFloat(1.0f);
            bp[0].origin[0] = LittleFloat(10.0f);
            bp[1].quat[3] = LittleFloat(1.0f);
            bp[1].origin[1] = LittleFloat(5.0f);
        } else {
            /* Frame 1: root rotated +90 deg around Z at (0,0,0), child at local (10,0,0) -> world (0,10,0). */
            float s = sinf(M_PIf * 0.25f);
            float c = cosf(M_PIf * 0.25f);
            bp[0].quat[2] = LittleFloat(s);
            bp[0].quat[3] = LittleFloat(c);
            bp[1].quat[3] = LittleFloat(1.0f);
            bp[1].origin[0] = LittleFloat(10.0f);
        }
    }

    *out_skm = skm;
    *out_skm_len = skm_size;
    *out_skp = skp;
    *out_skp_len = skp_size;
}

static int test_skm_baking_and_validation(void)
{
    byte *skm = NULL, *skp = NULL;
    size_t skm_len = 0, skp_len = 0;
    skm_baked_t baked;

    build_test_skm_skp(&skm, &skm_len, &skp, &skp_len, false, false);
    CHECK(SKM_BakeFromBuffers("test.skm", skm, skm_len, skp, skp_len, &baked) == Q_ERR_SUCCESS);
    CHECK(baked.num_frames == 2);
    CHECK(baked.num_meshes == 1);
    CHECK(strcmp(baked.meshes[0].name, "body") == 0); /* _0 LOD suffix stripped */
    CHECK(strcmp(baked.meshes[0].shadername, "dpchar1_jersey") == 0);
    CHECK(baked.meshes[0].num_verts == 3);
    CHECK(baked.meshes[0].num_tris == 1);

    /* Frame 0: v0=(1,0,0)+(10,0,0)=(11,0,0), v1=(0,2,0)+(10,5,0)=(10,7,0), v2=(0,0,3)+(10,5,0)=(10,5,3) */
    CHECK_NEAR(baked.meshes[0].positions[0][0], 11.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[0][1],  0.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[1][0], 10.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[1][1],  7.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[2][2],  3.0f, 1e-4f);

    /* Frame 1: +90 deg Z rotation: (1,0,0)->(0,1,0), child local (10,0,0)->world (0,10,0),
     * v1 local (0,2,0) rotated -> (-2,0,0) + (0,10,0) = (-2,10,0); normal (1,0,0)->(0,1,0). */
    CHECK_NEAR(baked.meshes[0].positions[3][0],  0.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[3][1],  1.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[4][0], -2.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].positions[4][1], 10.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].normals[3][0],    0.0f, 1e-4f);
    CHECK_NEAR(baked.meshes[0].normals[3][1],    1.0f, 1e-4f);

    SKM_FreeBaked(&baked);

    /* Truncated buffers must fail cleanly. */
    CHECK(SKM_BakeFromBuffers("trunc.skm", skm, 12, skp, skp_len, &baked) < 0);
    CHECK(SKM_BakeFromBuffers("trunc.skm", skm, skm_len, skp, 12, &baked) < 0);
    CHECK(SKM_BakeFromBuffers("trunc.skm", skm, skm_len - 8, skp, skp_len, &baked) < 0);
    free(skm);
    free(skp);

    /* Out-of-range vertex bone index must fail cleanly. */
    build_test_skm_skp(&skm, &skm_len, &skp, &skp_len, true, false);
    CHECK(SKM_BakeFromBuffers("badbone.skm", skm, skm_len, skp, skp_len, &baked) < 0);
    free(skm);
    free(skp);

    /* Self-parented bone hierarchy must fail cleanly. */
    build_test_skm_skp(&skm, &skm_len, &skp, &skp_len, false, true);
    CHECK(SKM_BakeFromBuffers("badparent.skm", skm, skm_len, skp, skp_len, &baked) < 0);
    free(skm);
    free(skp);

    return 0;
}

static int test_paintball2_asset_helpers(void)
{
    char dst[MAX_QPATH];
    CHECK(Paintball2_BuildHr4Path("textures/pball/crate.wal", dst, sizeof(dst)));
    CHECK(strcmp(dst, "textures/pball/hr4/crate.wal") == 0);
    CHECK(!Paintball2_BuildHr4Path("textures/pball/hr4/crate.jpg", dst, sizeof(dst)));
    CHECK(!Paintball2_BuildHr4Path("pics/mask_r.tga", dst, sizeof(dst)));

    int w = 64, h = 64;
    CHECK(Paintball2_OverrideLogicalDimensions("pics/mask_r.tga", &w, &h));
    CHECK(w == 32 && h == 32);

    w = 64; h = 64;
    CHECK(Paintball2_OverrideLogicalDimensions("pics/anum_7.tga", &w, &h));
    CHECK(w == 32 && h == 32);

    w = 16; h = 24;
    CHECK(!Paintball2_OverrideLogicalDimensions("pics/anum_minus.pcx", &w, &h));

    w = 256; h = 256;
    CHECK(Paintball2_OverrideLogicalDimensions("textures/pball/r_flag1.wal", &w, &h));
    CHECK(w == 96 && h == 96);

    w = 256; h = 256;
    CHECK(Paintball2_OverrideLogicalDimensions("textures/pball/ksplat2.jpg", &w, &h));
    CHECK(w == 288 && h == 128);

    CHECK(SKM_Paintball2TeamSkinIndex("pb2r") == 0);
    CHECK(SKM_Paintball2TeamSkinIndex("pb2b") == 1);
    CHECK(SKM_Paintball2TeamSkinIndex("pb2p") == 2);
    CHECK(SKM_Paintball2TeamSkinIndex("pb2y") == 3);
    CHECK(SKM_Paintball2TeamSkinIndex("grunt") == -1);

    /* Round 8: .skin override must update ALL submeshes sharing the same shadername */
    {
        skm_baked_mesh_t meshes[2];
        memset(meshes, 0, sizeof(meshes));
        Q_strlcpy(meshes[0].shadername, "dpchar1_jersey", sizeof(meshes[0].shadername));
        Q_strlcpy(meshes[1].shadername, "dpchar1_jersey", sizeof(meshes[1].shadername));
        skm_baked_t baked;
        memset(&baked, 0, sizeof(baked));
        baked.num_meshes = 2;
        baked.meshes = meshes;

        CHECK(SKM_ApplySkinBuffer("dpchar1_jersey,players\\pb2r\\jersey.tga\n", 1u, &baked));
        CHECK(meshes[0].num_skins == 2u && meshes[1].num_skins == 2u);
        CHECK(strcmp(meshes[0].skin_names[1], "players/pb2r/jersey.tga") == 0);
        CHECK(strcmp(meshes[1].skin_names[1], "players/pb2r/jersey.tga") == 0);
    }
    return 0;
}

int main(void)
{
    if (test_skm_baking_and_validation() != 0)
        return 1;
    if (test_paintball2_asset_helpers() != 0)
        return 1;
    printf("skm_tests: PASS (SKM1 hierarchical baking, validation, hr4 & PB2 logical dimensions)\n");
    return 0;
}
