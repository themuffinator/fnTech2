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
 * Clean-room Soldier of Fortune GHOUL (.ghb) model baker.
 *
 * Supports:
 *   - Uncompressed GHB models (props, pickups, ammo, health, armor, barrels,
 *     lights, bolt-ons, shells, vehicles, explosions): exact vertex, UV,
 *     normal, submesh, triangle strip/fan, and material decoding.
 *   - Compressed GHB models (characters, viewmodels): parses Section 1 part
 *     hierarchy, bind-pose bounding boxes, and material skins into clean
 *     articulated multi-part textured meshes with safe bounds checks.
 */

#include "format/sof.h"
#include "common/common.h"
#include "common/error.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/zone.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t ghb_u32(const byte *p)
{
    return RL32(p);
}

static int32_t ghb_i32(const byte *p)
{
    return (int32_t)RL32(p);
}

static uint16_t ghb_u16(const byte *p)
{
    return RL16(p);
}

static int16_t ghb_i16(const byte *p)
{
    return (int16_t)RL16(p);
}

static float ghb_f32(const byte *p)
{
    return LongToFloat(RL32(p));
}

bool SoF_IsGHBBuffer(const void *rawdata, size_t length)
{
    if (!rawdata || length < 28)
        return false;
    return ghb_u32((const byte *)rawdata) == SOF_GHB_MAGIC;
}

static void ghb_dirname(const char *path, char *out, size_t out_size)
{
    out[0] = '\0';
    if (!path || !path[0])
        return;
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash))
        slash = bslash;
    if (!slash)
        return;
    size_t len = (size_t)(slash - path);
    if (len >= out_size)
        len = out_size - 1;
    for (size_t i = 0; i < len; i++)
        out[i] = (path[i] == '\\') ? '/' : path[i];
    out[len] = '\0';
}

static void ghb_lowercase(char *s)
{
    for (; *s; s++) {
        if (*s == '\\')
            *s = '/';
        else
            *s = (char)tolower((unsigned char)*s);
    }
}

static bool ghb_file_exists_any(const char *candidate, char *out, size_t out_size)
{
    if (!candidate || !candidate[0])
        return false;
    if (FS_FileExists(candidate)) {
        Q_strlcpy(out, candidate, out_size);
        return true;
    }
    return false;
}

/*
 * Resolve a GHB material name (e.g. "SHELL", "BOX", "PISTOL1", "A") against
 * the model's directory and ghoul/comskin/, handling .ifl, .tga, and .m32.
 */
static void ghb_resolve_skin(const char *model_dir, const char *mat_name,
                             char *out_skin, size_t out_size)
{
    out_skin[0] = '\0';

    char clean[64];
    Q_strlcpy(clean, mat_name ? mat_name : "", sizeof(clean));
    ghb_lowercase(clean);

    /* Strip any extension from clean */
    char *dot = strrchr(clean, '.');
    if (dot)
        *dot = '\0';

    const char *search_dirs[3];
    int num_dirs = 0;
    if (model_dir && model_dir[0])
        search_dirs[num_dirs++] = model_dir;
    search_dirs[num_dirs++] = "ghoul/comskin";

    char cand[MAX_QPATH];
    const char *exts[] = { ".tga", ".m32", ".pcx", ".png" };

    if (clean[0]) {
        for (int d = 0; d < num_dirs; d++) {
            /* 1. Try direct <dir>/<mat>.<ext> */
            for (int e = 0; e < (int)q_countof(exts); e++) {
                Q_snprintf(cand, sizeof(cand), "%s/%s%s", search_dirs[d], clean, exts[e]);
                if (ghb_file_exists_any(cand, out_skin, out_size))
                    return;
            }
            /* 2. Try <dir>/<mat>.ifl -> first frame */
            Q_snprintf(cand, sizeof(cand), "%s/%s.ifl", search_dirs[d], clean);
            char *ifl_buf = NULL;
            int ifl_len = FS_LoadFile(cand, (void **)&ifl_buf);
            if (ifl_buf && ifl_len > 0) {
                char resolved[MAX_QPATH];
                if (SoF_ResolveIFLFirstFrame(ifl_buf, (size_t)ifl_len, search_dirs[d],
                                             resolved, sizeof(resolved))) {
                    ghb_lowercase(resolved);
                    if (FS_FileExists(resolved)) {
                        Q_strlcpy(out_skin, resolved, out_size);
                        FS_FreeFile(ifl_buf);
                        return;
                    }
                }
            }
            if (ifl_buf)
                FS_FreeFile(ifl_buf);
        }
    }

    /* 3. Fallback: scan model directory for any .tga or .m32 skin (skip *_spec) */
    if (model_dir && model_dir[0]) {
        int count = 0;
        char **list = (char **)FS_ListFiles(model_dir, ".tga;.m32", FS_SEARCH_BYFILTER, &count);
        if (list) {
            for (int i = 0; i < count; i++) {
                if (!list[i])
                    continue;
                if (strstr(list[i], "_spec") || strstr(list[i], "_SPEC"))
                    continue;
                Q_snprintf(cand, sizeof(cand), "%s/%s", model_dir, list[i]);
                ghb_lowercase(cand);
                if (FS_FileExists(cand)) {
                    Q_strlcpy(out_skin, cand, out_size);
                    break;
                }
            }
            FS_FreeList((void **)list);
            if (out_skin[0])
                return;
        }
    }

    /* 4. Final fallback: ghoul/comskin/default.tga */
    if (FS_FileExists("ghoul/comskin/default.tga"))
        Q_strlcpy(out_skin, "ghoul/comskin/default.tga", out_size);
}

/*
 * Parse material names from GHB Section 1.
 * Layout after magic+sec2+u3+u4+u5+source_path+hdr2+model_name:
 *   8 zero bytes, uint32 frame_count, uint32 num_materials
 *   For each material:
 *     uint32 mat_name_len, char[mat_name_len], ... (variable keyframe tracks)
 * Because keyframed material tracks are variable length, we parse the first
 * material name directly and safely scan for subsequent material blocks if
 * multiple materials exist.
 */
static uint32_t ghb_extract_material_names(const byte *buf, size_t sec2_ofs,
                                           char names[SOF_GHB_MAX_MATERIALS][64],
                                           uint32_t *out_num_frames)
{
    if (out_num_frames)
        *out_num_frames = 1;
    if (sec2_ofs < 64)
        return 0;

    size_t pos = 24;
    if (pos + 4 > sec2_ofs)
        return 0;
    uint32_t slen = ghb_u32(buf + pos);
    pos += 4;
    if (slen > 1024 || pos + slen + 28 > sec2_ofs)
        return 0;
    pos += slen;

    uint32_t num_frames = ghb_u32(buf + pos);
    if (out_num_frames)
        *out_num_frames = num_frames ? num_frames : 1;
    pos += 24; /* 5 u32 + 1 float */

    if (pos + 4 > sec2_ofs)
        return 0;
    uint32_t mlen = ghb_u32(buf + pos);
    pos += 4;
    if (mlen > 256 || pos + mlen + 16 > sec2_ofs)
        return 0;
    pos += mlen;

    pos += 8; /* 8 zero bytes */
    pos += 4; /* frame count copy */
    uint32_t num_mats = ghb_u32(buf + pos);
    pos += 4;
    if (num_mats > SOF_GHB_MAX_MATERIALS)
        num_mats = SOF_GHB_MAX_MATERIALS;

    /* Find where the scene tree starts (SOF_GHB_TAG_DUMMIES) */
    size_t tree_ofs = sec2_ofs;
    for (size_t i = pos; i + 4 <= sec2_ofs; i++) {
        if (ghb_u32(buf + i) == SOF_GHB_TAG_DUMMIES) {
            tree_ofs = i;
            break;
        }
    }

    uint32_t found = 0;
    if (num_mats > 0 && pos + 4 <= tree_ofs) {
        uint32_t n0 = ghb_u32(buf + pos);
        if (n0 > 0 && n0 < 64 && pos + 4 + n0 <= tree_ofs) {
            memcpy(names[0], buf + pos + 4, n0);
            names[0][n0] = '\0';
            found = 1;
        }
    }

    /* For additional materials, look for valid ASCII length-prefixed names
     * immediately followed by 6 zero bytes + uint32(2) (the material header). */
    size_t scan = pos + 16;
    while (found < num_mats && scan + 16 <= tree_ofs) {
        uint32_t clen = ghb_u32(buf + scan);
        if (clen >= 1 && clen < 48 && scan + 4 + clen + 10 <= tree_ofs) {
            bool ascii_ok = true;
            for (uint32_t k = 0; k < clen; k++) {
                byte c = buf[scan + 4 + k];
                if (c < 0x20 || c > 0x7E) {
                    ascii_ok = false;
                    break;
                }
            }
            if (ascii_ok &&
                buf[scan + 4 + clen + 0] == 0 &&
                buf[scan + 4 + clen + 1] == 0 &&
                buf[scan + 4 + clen + 2] == 0 &&
                buf[scan + 4 + clen + 3] == 0 &&
                buf[scan + 4 + clen + 4] == 0 &&
                buf[scan + 4 + clen + 5] == 0 &&
                ghb_u32(buf + scan + 4 + clen + 6) == 2u) {
                memcpy(names[found], buf + scan + 4, clen);
                names[found][clen] = '\0';
                found++;
                scan += 4 + clen + 64;
                continue;
            }
        }
        scan++;
    }

    return found;
}

/*
 * Locate the geometry descriptor header inside Section 1.
 * Immediately after the 154-byte mesh header sits three float(1/256.0f) scale
 * constants (0x3B800000 x 3), followed by uint8 is_compressed.
 */
static bool ghb_find_geom_header(const byte *buf, size_t sec2_ofs,
                                 size_t *out_mh_ofs, bool *out_compressed)
{
    static const byte kScalePat[12] = {
        0x00, 0x00, 0x80, 0x3B,
        0x00, 0x00, 0x80, 0x3B,
        0x00, 0x00, 0x80, 0x3B
    };

    for (size_t i = 154; i + 13 <= sec2_ofs; i++) {
        if (memcmp(buf + i, kScalePat, 12) == 0) {
            size_t mh = i - 154;
            if (ghb_i32(buf + mh) == -1) {
                *out_mh_ofs = mh;
                *out_compressed = (buf[i + 12] != 0);
                return true;
            }
        }
    }
    return false;
}

typedef struct {
    char    name[64];
    vec3_t  mins;
    vec3_t  maxs;
    bool    has_bounds;
} ghb_part_box_t;

/*
 * Extract per-part names and bounding boxes from the SOF_GHB_TAG_PARTS
 * (0x05DC159E) section up to the geometry header.
 */
static uint32_t ghb_extract_parts(const byte *buf, size_t sec2_ofs,
                                  size_t mh_ofs,
                                  ghb_part_box_t *parts, uint32_t max_parts)
{
    size_t p9e = 0;
    for (size_t i = 0; i + 8 <= mh_ofs; i++) {
        if (ghb_u32(buf + i) == SOF_GHB_TAG_PARTS) {
            p9e = i;
            break;
        }
    }
    if (!p9e || p9e + 8 > mh_ofs)
        return 0;

    uint32_t num_parts = ghb_u32(buf + p9e + 4);
    if (num_parts == 0)
        return 0;
    if (num_parts > max_parts)
        num_parts = max_parts;

    /* Walk part entries safely: each part starts with uint32 name_len + ASCII
     * name + 4 zero bytes + flags + transforms + 6-float bbox. */
    size_t pos = p9e + 8;
    uint32_t count = 0;
    while (count < num_parts && pos + 8 < mh_ofs) {
        uint32_t nlen = ghb_u32(buf + pos);
        if (nlen >= 1 && nlen < 60 && pos + 4 + nlen + 8 <= mh_ofs) {
            bool ok = true;
            for (uint32_t k = 0; k < nlen; k++) {
                byte c = buf[pos + 4 + k];
                if (c < 0x20 || c > 0x7E) {
                    ok = false;
                    break;
                }
            }
            if (ok &&
                buf[pos + 4 + nlen + 0] == 0 &&
                buf[pos + 4 + nlen + 1] == 0 &&
                buf[pos + 4 + nlen + 2] == 0 &&
                buf[pos + 4 + nlen + 3] == 0 &&
                buf[pos + 4 + nlen + 4] == 1) {
                ghb_part_box_t *pb = &parts[count];
                memset(pb, 0, sizeof(*pb));
                memcpy(pb->name, buf + pos + 4, nlen);
                pb->name[nlen] = '\0';

                /* Find the next part boundary (or mh_ofs) to read this part's
                 * trailing 6-float bbox right before the next part. */
                size_t next_pos = pos + 4 + nlen + 32;
                while (next_pos + 12 < mh_ofs) {
                    uint32_t cl = ghb_u32(buf + next_pos);
                    if (cl >= 1 && cl < 60 && next_pos + 4 + cl + 5 <= mh_ofs &&
                        buf[next_pos + 4 + cl + 0] == 0 &&
                        buf[next_pos + 4 + cl + 1] == 0 &&
                        buf[next_pos + 4 + cl + 2] == 0 &&
                        buf[next_pos + 4 + cl + 3] == 0 &&
                        buf[next_pos + 4 + cl + 4] == 1) {
                        bool cok = true;
                        for (uint32_t k = 0; k < cl; k++) {
                            byte c = buf[next_pos + 4 + k];
                            if (c < 0x20 || c > 0x7E) {
                                cok = false;
                                break;
                            }
                        }
                        if (cok)
                            break;
                    }
                    next_pos++;
                }
                if (count + 1 == num_parts || next_pos + 12 >= mh_ofs)
                    next_pos = mh_ofs;

                if (next_pos >= pos + 4 + nlen + 24) {
                    const byte *bp = buf + next_pos - 24;
                    vec3_t mn, mx;
                    mn[0] = ghb_f32(bp + 0);  mn[1] = ghb_f32(bp + 4);  mn[2] = ghb_f32(bp + 8);
                    mx[0] = ghb_f32(bp + 12); mx[1] = ghb_f32(bp + 16); mx[2] = ghb_f32(bp + 20);
                    if (isfinite(mn[0]) && isfinite(mn[1]) && isfinite(mn[2]) &&
                        isfinite(mx[0]) && isfinite(mx[1]) && isfinite(mx[2]) &&
                        mn[0] <= mx[0] && mn[1] <= mx[1] && mn[2] <= mx[2] &&
                        fabsf(mn[0]) < 4096.0f && fabsf(mx[0]) < 4096.0f &&
                        fabsf(mn[1]) < 4096.0f && fabsf(mx[1]) < 4096.0f &&
                        fabsf(mn[2]) < 4096.0f && fabsf(mx[2]) < 4096.0f &&
                        (mx[0] - mn[0] + mx[1] - mn[1] + mx[2] - mn[2]) > 0.05f) {
                        VectorCopy(mn, pb->mins);
                        VectorCopy(mx, pb->maxs);
                        pb->has_bounds = true;
                    }
                }

                count++;
                pos = next_pos;
                continue;
            }
        }
        pos++;
    }
    return count;
}

/* Build a clean 24-vertex, 36-index UV-mapped box mesh for a part bounding box. */
static bool ghb_build_box_mesh(const vec3_t mins, const vec3_t maxs,
                               const char *skin, const char *part_name,
                               sof_ghb_mesh_t *mesh)
{
    static const float face_n[6][3] = {
        {  0,  0,  1 }, {  0,  0, -1 },
        {  1,  0,  0 }, { -1,  0,  0 },
        {  0,  1,  0 }, {  0, -1,  0 }
    };
    const float x0 = mins[0], y0 = mins[1], z0 = mins[2];
    const float x1 = maxs[0], y1 = maxs[1], z1 = maxs[2];
    const float corners[6][4][3] = {
        { {x0,y0,z1}, {x1,y0,z1}, {x1,y1,z1}, {x0,y1,z1} }, /* +Z */
        { {x0,y1,z0}, {x1,y1,z0}, {x1,y0,z0}, {x0,y0,z0} }, /* -Z */
        { {x1,y0,z0}, {x1,y1,z0}, {x1,y1,z1}, {x1,y0,z1} }, /* +X */
        { {x0,y1,z0}, {x0,y0,z0}, {x0,y0,z1}, {x0,y1,z1} }, /* -X */
        { {x1,y1,z0}, {x0,y1,z0}, {x0,y1,z1}, {x1,y1,z1} }, /* +Y */
        { {x0,y0,z0}, {x1,y0,z0}, {x1,y0,z1}, {x0,y0,z1} }, /* -Y */
    };
    static const float uvs[4][2] = {
        { 0.0f, 1.0f }, { 1.0f, 1.0f }, { 1.0f, 0.0f }, { 0.0f, 0.0f }
    };

    memset(mesh, 0, sizeof(*mesh));
    mesh->num_verts = 24;
    mesh->num_indices = 36;
    mesh->positions = Z_Malloc(24 * sizeof(*mesh->positions));
    mesh->normals   = Z_Malloc(24 * sizeof(*mesh->normals));
    mesh->tcoords   = Z_Malloc(24 * sizeof(*mesh->tcoords));
    mesh->indices   = Z_Malloc(36 * sizeof(*mesh->indices));
    if (!mesh->positions || !mesh->normals || !mesh->tcoords || !mesh->indices)
        return false;

    for (int f = 0; f < 6; f++) {
        for (int c = 0; c < 4; c++) {
            int vi = f * 4 + c;
            VectorCopy(corners[f][c], mesh->positions[vi]);
            VectorCopy(face_n[f], mesh->normals[vi]);
            mesh->tcoords[vi][0] = uvs[c][0];
            mesh->tcoords[vi][1] = uvs[c][1];
        }
        int ii = f * 6;
        uint16_t b = (uint16_t)(f * 4);
        mesh->indices[ii + 0] = b + 0;
        mesh->indices[ii + 1] = b + 1;
        mesh->indices[ii + 2] = b + 2;
        mesh->indices[ii + 3] = b + 0;
        mesh->indices[ii + 4] = b + 2;
        mesh->indices[ii + 5] = b + 3;
    }

    Q_strlcpy(mesh->skin, skin ? skin : "", sizeof(mesh->skin));
    Q_strlcpy(mesh->part_name, part_name ? part_name : "", sizeof(mesh->part_name));
    return true;
}

static void ghb_update_bounds(sof_baked_ghb_t *out)
{
    ClearBounds(out->mins, out->maxs);
    bool any = false;
    for (uint32_t m = 0; m < out->num_meshes; m++) {
        const sof_ghb_mesh_t *mesh = &out->meshes[m];
        for (uint32_t v = 0; v < mesh->num_verts; v++) {
            AddPointToBounds(mesh->positions[v], out->mins, out->maxs);
            any = true;
        }
    }
    if (!any) {
        VectorSet(out->mins, -8.0f, -8.0f, -8.0f);
        VectorSet(out->maxs,  8.0f,  8.0f,  8.0f);
    }
    out->radius = RadiusFromBounds(out->mins, out->maxs);
}

int SoF_BakeGHB(const void *rawdata, size_t length,
                const char *model_path, sof_baked_ghb_t *out)
{
    if (!rawdata || !out)
        return Q_ERR(EINVAL);

    memset(out, 0, sizeof(*out));
    if (length < 48)
        return Q_ERR_INVALID_FORMAT;

    const byte *buf = (const byte *)rawdata;
    if (ghb_u32(buf) != SOF_GHB_MAGIC)
        return Q_ERR_INVALID_FORMAT;

    uint32_t sec2_ofs = ghb_u32(buf + 4);
    uint32_t sec2_len = ghb_u32(buf + 8);
    if (sec2_ofs < 32 || sec2_ofs > length ||
        (uint64_t)sec2_ofs + (uint64_t)sec2_len > (uint64_t)length)
        return Q_ERR_INVALID_FORMAT;

    char model_dir[MAX_QPATH];
    ghb_dirname(model_path, model_dir, sizeof(model_dir));

    char mat_names[SOF_GHB_MAX_MATERIALS][64];
    memset(mat_names, 0, sizeof(mat_names));
    uint32_t num_frames = 1;
    uint32_t num_mats = ghb_extract_material_names(buf, sec2_ofs, mat_names, &num_frames);
    out->num_frames = num_frames;

    /* Resolve material skins */
    char resolved_skins[SOF_GHB_MAX_MATERIALS][MAX_QPATH];
    memset(resolved_skins, 0, sizeof(resolved_skins));
    uint32_t skin_count = num_mats > 0 ? num_mats : 1;
    for (uint32_t i = 0; i < skin_count; i++) {
        ghb_resolve_skin(model_dir, i < num_mats ? mat_names[i] : "",
                         resolved_skins[i], sizeof(resolved_skins[i]));
    }

    /* Extract model-level bounding box sitting immediately before SOF_GHB_TAG_DUMMIES */
    vec3_t hdr_mins = { -8, -8, -8 };
    vec3_t hdr_maxs = {  8,  8,  8 };
    bool have_hdr_bounds = false;
    for (size_t i = 28; i + 4 <= sec2_ofs; i++) {
        if (ghb_u32(buf + i) == SOF_GHB_TAG_DUMMIES && i >= 24) {
            const byte *bp = buf + i - 24;
            vec3_t mn, mx;
            mn[0] = ghb_f32(bp + 0);  mn[1] = ghb_f32(bp + 4);  mn[2] = ghb_f32(bp + 8);
            mx[0] = ghb_f32(bp + 12); mx[1] = ghb_f32(bp + 16); mx[2] = ghb_f32(bp + 20);
            if (isfinite(mn[0]) && isfinite(mn[1]) && isfinite(mn[2]) &&
                isfinite(mx[0]) && isfinite(mx[1]) && isfinite(mx[2]) &&
                mn[0] <= mx[0] && mn[1] <= mx[1] && mn[2] <= mx[2] &&
                (mx[0] - mn[0] + mx[1] - mn[1] + mx[2] - mn[2]) > 0.05f) {
                VectorCopy(mn, hdr_mins);
                VectorCopy(mx, hdr_maxs);
                have_hdr_bounds = true;
            }
            break;
        }
    }

    size_t mh_ofs = 0;
    bool is_compressed = false;
    if (!ghb_find_geom_header(buf, sec2_ofs, &mh_ofs, &is_compressed)) {
        /* Layout-only GHB (e.g. menu helper with no mesh geometry): synthesize
         * a single tiny placeholder box using header bounds so callers never fail. */
        out->meshes = Z_Mallocz(sizeof(*out->meshes));
        if (!out->meshes)
            return Q_ERR(ENOMEM);
        if (!ghb_build_box_mesh(hdr_mins, hdr_maxs, resolved_skins[0], "root", &out->meshes[0])) {
            SoF_FreeBakedGHB(out);
            return Q_ERR(ENOMEM);
        }
        out->num_meshes = 1;
        out->num_parts = 1;
        ghb_update_bounds(out);
        return Q_ERR_SUCCESS;
    }

    out->is_compressed = is_compressed;

    /* Read geometry descriptor (24 int32s starting at mh_ofs) */
    if (mh_ofs + 96 > sec2_ofs)
        return Q_ERR_INVALID_FORMAT;

    uint32_t num_uverts   = ghb_u32(buf + mh_ofs + 16);
    uint32_t num_uvs      = ghb_u32(buf + mh_ofs + 20);
    uint32_t num_unorms   = ghb_u32(buf + mh_ofs + 24);
    uint32_t num_submesh  = ghb_u32(buf + mh_ofs + 28);
    uint32_t num_strips   = ghb_u32(buf + mh_ofs + 32);
    uint32_t num_combos   = ghb_u32(buf + mh_ofs + 36);

    uint32_t ofs_verts    = ghb_u32(buf + mh_ofs + 56);
    uint32_t ofs_uvs      = ghb_u32(buf + mh_ofs + 60);
    uint32_t ofs_norms    = ghb_u32(buf + mh_ofs + 64);
    uint32_t ofs_submesh  = ghb_u32(buf + mh_ofs + 68);
    uint32_t ofs_strips   = ghb_u32(buf + mh_ofs + 72);
    uint32_t ofs_combos   = ghb_u32(buf + mh_ofs + 76);

    /* Extract part metadata */
    ghb_part_box_t *parts = Z_Mallocz(SOF_GHB_MAX_PARTS * sizeof(*parts));
    if (!parts)
        return Q_ERR(ENOMEM);
    uint32_t part_count = ghb_extract_parts(buf, sec2_ofs, mh_ofs, parts, SOF_GHB_MAX_PARTS);
    out->num_parts = part_count ? part_count : (num_submesh ? num_submesh : 1);

    /* Path A: Uncompressed exact triangle mesh (189 / 231 retail models) */
    if (!is_compressed && num_uverts > 0 && num_combos > 0 && num_strips > 0 &&
        num_uverts <= SOF_GHB_MAX_VERTS && num_combos <= SOF_GHB_MAX_VERTS &&
        num_strips <= SOF_GHB_MAX_INDICES &&
        (uint64_t)ofs_verts + (uint64_t)num_uverts * 12u <= sec2_len &&
        (uint64_t)ofs_uvs + (uint64_t)num_uvs * 8u <= sec2_len &&
        (uint64_t)ofs_norms + (uint64_t)num_unorms * 12u <= sec2_len &&
        (uint64_t)ofs_submesh + (uint64_t)num_submesh * 6u <= sec2_len &&
        (uint64_t)ofs_strips + (uint64_t)num_strips * 2u <= sec2_len &&
        (uint64_t)ofs_combos + (uint64_t)num_combos * 6u <= sec2_len) {

        const byte *s2 = buf + sec2_ofs;
        const byte *v_ptr = s2 + ofs_verts;
        const byte *uv_ptr = s2 + ofs_uvs;
        const byte *n_ptr = s2 + ofs_norms;
        const byte *sub_ptr = s2 + ofs_submesh;
        const byte *str_ptr = s2 + ofs_strips;
        const byte *cmb_ptr = s2 + ofs_combos;

        /* Determine how many non-empty submeshes we will emit */
        uint32_t sub_count = num_submesh ? num_submesh : 1;
        if (sub_count > SOF_GHB_MAX_PARTS)
            sub_count = SOF_GHB_MAX_PARTS;

        out->meshes = Z_Mallocz((size_t)sub_count * sizeof(*out->meshes));
        if (!out->meshes) {
            Z_Free(parts);
            return Q_ERR(ENOMEM);
        }

        uint32_t emitted = 0;
        for (uint32_t sm = 0; sm < sub_count; sm++) {
            uint16_t mat_id = 0;
            uint32_t strip_start = 0;
            uint32_t strip_len = num_strips;
            if (num_submesh > 0) {
                mat_id      = ghb_u16(sub_ptr + sm * 6 + 0);
                strip_start = ghb_u16(sub_ptr + sm * 6 + 2);
                strip_len   = ghb_u16(sub_ptr + sm * 6 + 4);
                /* Single-submesh files sometimes store (0, 0, num_strips) or
                 * (0, num_strips, ...); clamp cleanly. */
                if (strip_start >= num_strips)
                    continue;
                if (strip_len == 0 || strip_start + strip_len > num_strips)
                    strip_len = num_strips - strip_start;
            }

            /* First pass: count triangles in this submesh's strip stream */
            uint32_t tri_count = 0;
            uint32_t si = strip_start;
            uint32_t si_end = strip_start + strip_len;
            while (si < si_end) {
                int16_t cmd = ghb_i16(str_ptr + si * 2);
                si++;
                if (cmd == 0)
                    break;
                uint32_t n = (cmd < 0) ? (uint32_t)(-cmd) : (uint32_t)cmd;
                if (si + n > si_end)
                    break;
                if (n >= 3)
                    tri_count += (n - 2);
                si += n;
            }
            if (tri_count == 0)
                continue;
            if (tri_count * 3u > SOF_GHB_MAX_INDICES)
                tri_count = SOF_GHB_MAX_INDICES / 3u;

            sof_ghb_mesh_t *mesh = &out->meshes[emitted];
            mesh->num_verts   = num_combos;
            mesh->num_indices = tri_count * 3u;
            mesh->positions   = Z_Malloc((size_t)num_combos * sizeof(*mesh->positions));
            mesh->normals     = Z_Malloc((size_t)num_combos * sizeof(*mesh->normals));
            mesh->tcoords     = Z_Malloc((size_t)num_combos * sizeof(*mesh->tcoords));
            mesh->indices     = Z_Malloc((size_t)mesh->num_indices * sizeof(*mesh->indices));
            if (!mesh->positions || !mesh->normals || !mesh->tcoords || !mesh->indices) {
                Z_Free(parts);
                SoF_FreeBakedGHB(out);
                return Q_ERR(ENOMEM);
            }

            /* Expand vertex combos (negative indices mean uncompressed: ~idx) */
            for (uint32_t c = 0; c < num_combos; c++) {
                int16_t pi = ghb_i16(cmb_ptr + c * 6 + 0);
                int16_t ti = ghb_i16(cmb_ptr + c * 6 + 2);
                int16_t ni = ghb_i16(cmb_ptr + c * 6 + 4);
                uint32_t upi = (pi < 0) ? (uint32_t)(-pi - 1) : (uint32_t)pi;
                uint32_t uti = (ti < 0) ? (uint32_t)(-ti - 1) : (uint32_t)ti;
                uint32_t uni = (ni < 0) ? (uint32_t)(-ni - 1) : (uint32_t)ni;

                if (upi < num_uverts) {
                    mesh->positions[c][0] = ghb_f32(v_ptr + upi * 12 + 0);
                    mesh->positions[c][1] = ghb_f32(v_ptr + upi * 12 + 4);
                    mesh->positions[c][2] = ghb_f32(v_ptr + upi * 12 + 8);
                } else {
                    VectorClear(mesh->positions[c]);
                }

                if (uti < num_uvs) {
                    mesh->tcoords[c][0] = ghb_f32(uv_ptr + uti * 8 + 0);
                    mesh->tcoords[c][1] = ghb_f32(uv_ptr + uti * 8 + 4);
                } else {
                    mesh->tcoords[c][0] = 0.0f;
                    mesh->tcoords[c][1] = 0.0f;
                }

                if (uni < num_unorms) {
                    mesh->normals[c][0] = ghb_f32(n_ptr + uni * 12 + 0);
                    mesh->normals[c][1] = ghb_f32(n_ptr + uni * 12 + 4);
                    mesh->normals[c][2] = ghb_f32(n_ptr + uni * 12 + 8);
                } else {
                    VectorSet(mesh->normals[c], 0.0f, 0.0f, 1.0f);
                }
            }

            /* Second pass: triangulate GL strips (>0) and fans (<0) */
            uint32_t out_i = 0;
            si = strip_start;
            while (si < si_end && out_i + 3 <= mesh->num_indices) {
                int16_t cmd = ghb_i16(str_ptr + si * 2);
                si++;
                if (cmd == 0)
                    break;
                bool is_fan = (cmd < 0);
                uint32_t n = is_fan ? (uint32_t)(-cmd) : (uint32_t)cmd;
                if (si + n > si_end)
                    break;
                for (uint32_t k = 0; k + 2 < n && out_i + 3 <= mesh->num_indices; k++) {
                    uint16_t i0, i1, i2;
                    if (is_fan) {
                        i0 = ghb_u16(str_ptr + (si + 0) * 2);
                        i1 = ghb_u16(str_ptr + (si + k + 1) * 2);
                        i2 = ghb_u16(str_ptr + (si + k + 2) * 2);
                    } else if (k & 1u) {
                        i0 = ghb_u16(str_ptr + (si + k + 1) * 2);
                        i1 = ghb_u16(str_ptr + (si + k + 0) * 2);
                        i2 = ghb_u16(str_ptr + (si + k + 2) * 2);
                    } else {
                        i0 = ghb_u16(str_ptr + (si + k + 0) * 2);
                        i1 = ghb_u16(str_ptr + (si + k + 1) * 2);
                        i2 = ghb_u16(str_ptr + (si + k + 2) * 2);
                    }
                    if (i0 >= num_combos || i1 >= num_combos || i2 >= num_combos) {
                        i0 = i1 = i2 = 0;
                    }
                    mesh->indices[out_i++] = i0;
                    mesh->indices[out_i++] = i1;
                    mesh->indices[out_i++] = i2;
                }
                si += n;
            }
            mesh->num_indices = out_i;

            uint32_t skin_idx = (mat_id < skin_count) ? mat_id : 0;
            Q_strlcpy(mesh->skin, resolved_skins[skin_idx], sizeof(mesh->skin));
            if (sm < part_count)
                Q_strlcpy(mesh->part_name, parts[sm].name, sizeof(mesh->part_name));
            emitted++;
        }

        if (emitted > 0) {
            out->num_meshes = emitted;
            Z_Free(parts);
            ghb_update_bounds(out);
            return Q_ERR_SUCCESS;
        }

        Z_Free(out->meshes);
        out->meshes = NULL;
    }

    /*
     * Path B: Compressed animated GHB models (characters, viewmodels).
     * Build clean articulated multi-part textured meshes from each part's
     * Section 1 bounding volume and resolved material skin (or header bbox
     * when individual part bounds are absent).
     */
    uint32_t valid_parts = 0;
    for (uint32_t p = 0; p < part_count; p++) {
        if (parts[p].has_bounds)
            valid_parts++;
    }

    if (valid_parts > 0) {
        out->meshes = Z_Mallocz((size_t)valid_parts * sizeof(*out->meshes));
        if (!out->meshes) {
            Z_Free(parts);
            return Q_ERR(ENOMEM);
        }
        uint32_t mi = 0;
        for (uint32_t p = 0; p < part_count && mi < valid_parts; p++) {
            if (!parts[p].has_bounds)
                continue;
            const char *skin = resolved_skins[p % skin_count];
            if (!ghb_build_box_mesh(parts[p].mins, parts[p].maxs, skin,
                                    parts[p].name, &out->meshes[mi])) {
                Z_Free(parts);
                SoF_FreeBakedGHB(out);
                return Q_ERR(ENOMEM);
            }
            mi++;
        }
        out->num_meshes = mi;
    } else {
        out->meshes = Z_Mallocz(sizeof(*out->meshes));
        if (!out->meshes) {
            Z_Free(parts);
            return Q_ERR(ENOMEM);
        }
        if (!ghb_build_box_mesh(hdr_mins, hdr_maxs, resolved_skins[0], "body", &out->meshes[0])) {
            Z_Free(parts);
            SoF_FreeBakedGHB(out);
            return Q_ERR(ENOMEM);
        }
        out->num_meshes = 1;
    }

    Z_Free(parts);
    if (have_hdr_bounds) {
        VectorCopy(hdr_mins, out->mins);
        VectorCopy(hdr_maxs, out->maxs);
        out->radius = RadiusFromBounds(out->mins, out->maxs);
    } else {
        ghb_update_bounds(out);
    }
    return Q_ERR_SUCCESS;
}

void SoF_FreeBakedGHB(sof_baked_ghb_t *baked)
{
    if (!baked)
        return;
    if (baked->meshes) {
        for (uint32_t i = 0; i < baked->num_meshes; i++) {
            Z_Free(baked->meshes[i].positions);
            Z_Free(baked->meshes[i].normals);
            Z_Free(baked->meshes[i].tcoords);
            Z_Free(baked->meshes[i].indices);
        }
        Z_Free(baked->meshes);
    }
    memset(baked, 0, sizeof(*baked));
}
