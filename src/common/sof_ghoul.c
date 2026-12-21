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
 * Clean-room Soldier of Fortune GHOUL (.ghb) model decoder and multi-frame
 * alias mesh baker.
 *
 * Supports ALL retail and demo GHOUL .ghb models:
 *   - Section 1 parsing: animation sequences (name, frame range, fps),
 *     materials (diffuse skin name, translucency and gore-zone flags),
 *     and parts (name, per-frame visibility bitmasks, spriteball entries).
 *   - Uncompressed GHB models (props, pickups, ammo, weapons, vehicles):
 *     exact vertex, normal, UV, material-group, submesh, and strip/fan
 *     decoding with per-material mesh batching and vertex compaction.
 *   - Compressed animated GHB models (first-person viewmodels, characters,
 *     creatures): exact multi-frame LSB-first quantized vertex bitstream
 *     decoding (single-frame direct, mode-0 biased cumulative per-frame
 *     deltas, mode-1 reference-vertex sign-magnitude deltas + unsigned
 *     per-frame residuals), per-frame part visibility masking, smooth
 *     area-weighted per-frame vertex normals, and exact +90 deg yaw
 *     GHOUL (-Y forward, +X left, +Z up) to Quake II (+X forward, +Y left,
 *     +Z up) coordinate conversion with CW outward triangle winding.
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

/* Keep merged meshes safely below OpenGL TESS_MAX_VERTICES (4096). */
#define GHB_MAX_MERGED_VERTS    3840u
#define GHB_MAX_BLOCK_FRAMES    64u

static inline uint32_t ghb_u32(const byte *p)
{
    return RL32(p);
}

static inline int32_t ghb_i32(const byte *p)
{
    return (int32_t)RL32(p);
}

static inline uint16_t ghb_u16(const byte *p)
{
    return RL16(p);
}

static inline int16_t ghb_i16(const byte *p)
{
    return (int16_t)RL16(p);
}

static inline float ghb_f32(const byte *p)
{
    return LongToFloat(RL32(p));
}

/* Convert GHOUL coordinates (-Y forward, +X left, +Z up) to Quake II
 * coordinates (+X forward, +Y left, +Z up): exact right-handed +90 deg yaw. */
static inline void ghb_to_q2(const float in[3], float out[3])
{
    float x = -in[1];
    float y =  in[0];
    float z =  in[2];
    out[0] = x;
    out[1] = y;
    out[2] = z;
}

bool SoF_IsGHBBuffer(const void *rawdata, size_t length)
{
    if (!rawdata || length < 28)
        return false;
    return ghb_u32((const byte *)rawdata) == SOF_GHB_MAGIC;
}

/* -------------------------------------------------------------------------
 * LSB-first bitstream reader for compressed GHOUL vertex blocks
 * ------------------------------------------------------------------------- */
typedef struct {
    const byte  *data;
    size_t      size_bits;
    size_t      pos;
    bool        overflow;
} ghb_bitreader_t;

static inline uint32_t ghb_rlsb(ghb_bitreader_t *br, uint32_t n)
{
    if (n == 0)
        return 0;
    if (n > 32 || br->pos + n > br->size_bits) {
        br->overflow = true;
        return 0;
    }
    uint32_t val = 0;
    for (uint32_t i = 0; i < n; i++) {
        size_t p = br->pos++;
        uint32_t bit = (uint32_t)((br->data[p >> 3] >> (p & 7u)) & 1u);
        val |= (bit << i);
    }
    return val;
}

static inline int32_t ghb_rsm(ghb_bitreader_t *br, uint32_t db)
{
    if (db == 0)
        return 0;
    uint32_t mag = ghb_rlsb(br, db);
    uint32_t sgn = ghb_rlsb(br, 1);
    return sgn ? -(int32_t)mag : (int32_t)mag;
}

static inline uint32_t ghb_bit_length(uint32_t x)
{
    uint32_t bits = 0;
    while (x > 0) {
        bits++;
        x >>= 1;
    }
    return bits;
}

/* -------------------------------------------------------------------------
 * Skin path resolution
 * ------------------------------------------------------------------------- */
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

static void ghb_resolve_skin(const char *model_dir, const char *skin_name,
                             const char *mat_name,
                             char *cached_dir_fallback, size_t cached_dir_fallback_size,
                             bool *cached_dir_probed,
                             char *out_skin, size_t out_size)
{
    out_skin[0] = '\0';

    const char *candidates_raw[2] = { skin_name, mat_name };
    const char *search_dirs[2];
    int num_dirs = 0;
    if (model_dir && model_dir[0])
        search_dirs[num_dirs++] = model_dir;
    search_dirs[num_dirs++] = "ghoul/comskin";

    char cand[MAX_QPATH];
    const char *exts[] = { ".tga", ".m32", ".pcx", ".png" };

    for (int c = 0; c < 2; c++) {
        if (!candidates_raw[c] || !candidates_raw[c][0])
            continue;
        char clean[64];
        Q_strlcpy(clean, candidates_raw[c], sizeof(clean));
        ghb_lowercase(clean);

        char *dot = strrchr(clean, '.');
        if (dot)
            *dot = '\0';
        if (!clean[0])
            continue;

        for (int d = 0; d < num_dirs; d++) {
            for (int e = 0; e < (int)q_countof(exts); e++) {
                Q_snprintf(cand, sizeof(cand), "%s/%s%s", search_dirs[d], clean, exts[e]);
                if (ghb_file_exists_any(cand, out_skin, out_size))
                    return;
            }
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

    /* Fallback: scan model directory at most once per GHB for any non-spec .tga/.m32 */
    if (model_dir && model_dir[0]) {
        if (cached_dir_probed && cached_dir_fallback && cached_dir_fallback_size > 0) {
            if (!*cached_dir_probed) {
                *cached_dir_probed = true;
                cached_dir_fallback[0] = '\0';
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
                            Q_strlcpy(cached_dir_fallback, cand, cached_dir_fallback_size);
                            break;
                        }
                    }
                    FS_FreeList((void **)list);
                }
            }
            if (cached_dir_fallback[0]) {
                Q_strlcpy(out_skin, cached_dir_fallback, out_size);
                return;
            }
        }
    }

    if (FS_FileExists("ghoul/comskin/default.tga"))
        Q_strlcpy(out_skin, "ghoul/comskin/default.tga", out_size);
}

/* -------------------------------------------------------------------------
 * Section 1 parser: sequences, materials, parts + visibility bitmasks
 * ------------------------------------------------------------------------- */
static bool ghb_read_str(const byte *buf, size_t limit, size_t *pos,
                         char *out, size_t out_size)
{
    if (*pos + 4 > limit)
        return false;
    uint32_t slen = ghb_u32(buf + *pos);
    *pos += 4;
    if (slen > limit - *pos)
        return false;
    if (out && out_size > 0) {
        size_t copy = slen < (out_size - 1) ? slen : (out_size - 1);
        memcpy(out, buf + *pos, copy);
        out[copy] = '\0';
    }
    *pos += slen;
    return true;
}

static bool ghb_skip_track(const byte *buf, size_t limit, size_t *pos, size_t elem_size)
{
    if (*pos >= limit)
        return false;
    byte is_const = buf[(*pos)++];
    if (is_const) {
        if (*pos + elem_size > limit)
            return false;
        *pos += elem_size;
        return true;
    }
    if (*pos + 4 > limit)
        return false;
    uint32_t nf = ghb_u32(buf + *pos);
    *pos += 4;
    if ((uint64_t)nf * (uint64_t)elem_size > (uint64_t)(limit - *pos))
        return false;
    *pos += (size_t)nf * elem_size;
    return true;
}

typedef struct {
    char    name[64];
    char    diffuse_skin[64];
    bool    translucent;
    bool    gore_zone;
} ghb_mat_info_t;

typedef struct {
    char        name[64];
    bool        special_hidden; /* _CAP_*, GZ_*, _GZ_* */
    bool        vis_is_const;
    bool        vis_const;
    uint32_t    vis_nf;
    const byte  *vis_bits;      /* points directly into raw GHB buffer */
} ghb_part_info_t;

static bool ghb_part_is_special_hidden(const char *name)
{
    if (!name || !name[0])
        return false;
    if (!Q_strncasecmp(name, "_CAP_", 5))
        return true;
    if (!Q_strncasecmp(name, "GZ_", 3))
        return true;
    if (!Q_strncasecmp(name, "_GZ_", 4))
        return true;
    return false;
}

static bool ghb_part_visible_on_frame(const ghb_part_info_t *p, uint32_t frame)
{
    if (!p)
        return true;
    if (p->special_hidden)
        return false;
    if (p->vis_is_const)
        return p->vis_const;
    if (p->vis_bits && frame < p->vis_nf)
        return ((p->vis_bits[frame >> 3] >> (frame & 7u)) & 1u) != 0;
    return true;
}

static bool ghb_part_ever_visible(const ghb_part_info_t *p, uint32_t num_frames)
{
    if (!p)
        return true;
    if (p->special_hidden)
        return false;
    if (p->vis_is_const)
        return p->vis_const;
    for (uint32_t f = 0; f < num_frames; f++) {
        if (ghb_part_visible_on_frame(p, f))
            return true;
    }
    return false;
}

/*
 * Parse Section 1 sequences starting at byte 24.
 * On return, *out_pos points directly to uint32 num_materials.
 */
static bool ghb_parse_sequences(const byte *buf, size_t sec2_ofs,
                                uint32_t *out_hdr_frames,
                                sof_ghb_seq_t *seqs, uint32_t max_seqs,
                                uint32_t *out_num_seqs,
                                size_t *out_pos)
{
    if (out_hdr_frames)
        *out_hdr_frames = 1;
    if (out_num_seqs)
        *out_num_seqs = 0;
    if (out_pos)
        *out_pos = 0;

    if (sec2_ofs < 40)
        return false;

    size_t pos = 24;
    if (!ghb_read_str(buf, sec2_ofs, &pos, NULL, 0))
        return false;
    if (pos + 8 > sec2_ofs)
        return false;

    uint32_t hdr_frames = ghb_u32(buf + pos);
    uint32_t num_seqs   = ghb_u32(buf + pos + 4);
    pos += 8;

    if (out_hdr_frames)
        *out_hdr_frames = hdr_frames ? hdr_frames : 1;
    if (num_seqs > 1024)
        return false;

    uint32_t stored = 0;
    for (uint32_t s = 0; s < num_seqs; s++) {
        if (pos + 16 > sec2_ofs)
            return false;
        float fps = ghb_f32(buf + pos + 12);
        pos += 16;

        char sname[64];
        if (!ghb_read_str(buf, sec2_ofs, &pos, sname, sizeof(sname)))
            return false;

        if (pos + 4 > sec2_ofs)
            return false;
        uint32_t num_events = ghb_u32(buf + pos);
        pos += 4;
        if (num_events > 1024)
            return false;
        for (uint32_t ev = 0; ev < num_events; ev++) {
            if (pos + 8 > sec2_ofs)
                return false;
            pos += 8;
            if (!ghb_read_str(buf, sec2_ofs, &pos, NULL, 0))
                return false;
            if (!ghb_read_str(buf, sec2_ofs, &pos, NULL, 0))
                return false;
        }

        if (pos + 8 > sec2_ofs)
            return false;
        uint32_t first_frame = ghb_u32(buf + pos);
        uint32_t count_frames = ghb_u32(buf + pos + 4);
        pos += 8;

        if (seqs && stored < max_seqs) {
            Q_strlcpy(seqs[stored].name, sname, sizeof(seqs[stored].name));
            seqs[stored].first_frame = first_frame;
            seqs[stored].num_frames = count_frames;
            seqs[stored].fps = (isfinite(fps) && fps > 0.0f) ? fps : 15.0f;
            stored++;
        }
    }

    if (out_num_seqs)
        *out_num_seqs = stored;
    if (out_pos)
        *out_pos = pos;
    return true;
}

/*
 * Parse Section 1 materials starting at mat_pos up to SOF_GHB_TAG_DUMMIES.
 * Handles both deterministic material pass records and graceful fallback scan
 * for the rare animated-UV material tracks.
 */
static uint32_t ghb_parse_materials(const byte *buf, size_t sec2_ofs,
                                    size_t mat_pos,
                                    ghb_mat_info_t *mats, uint32_t max_mats)
{
    size_t tree_ofs = sec2_ofs;
    for (size_t i = mat_pos; i + 4 <= sec2_ofs; i++) {
        if (ghb_u32(buf + i) == SOF_GHB_TAG_DUMMIES) {
            tree_ofs = i;
            break;
        }
    }

    if (mat_pos + 4 > tree_ofs)
        return 0;

    uint32_t num_mats = ghb_u32(buf + mat_pos);
    size_t pos = mat_pos + 4;
    if (num_mats > max_mats)
        num_mats = max_mats;

    uint32_t parsed = 0;
    bool synced = true;
    for (uint32_t m = 0; m < num_mats; m++) {
        size_t save = pos;
        ghb_mat_info_t mi;
        memset(&mi, 0, sizeof(mi));

        if (!ghb_read_str(buf, tree_ofs, &pos, mi.name, sizeof(mi.name))) {
            synced = false;
            pos = save;
            break;
        }
        if (pos + 10 > tree_ofs) {
            synced = false;
            pos = save;
            break;
        }
        mi.translucent = (buf[pos + 0] != 0);
        mi.gore_zone   = (buf[pos + 1] != 0);
        pos += 6;

        uint32_t num_passes = ghb_u32(buf + pos);
        pos += 4;
        if (num_passes > 16) {
            synced = false;
            pos = save;
            break;
        }

        bool pass_ok = true;
        for (uint32_t p = 0; p < num_passes; p++) {
            char skin_tmp[64];
            if (!ghb_read_str(buf, tree_ofs, &pos, skin_tmp, sizeof(skin_tmp))) {
                pass_ok = false;
                break;
            }
            if (p == 0 && skin_tmp[0])
                Q_strlcpy(mi.diffuse_skin, skin_tmp, sizeof(mi.diffuse_skin));
            if (pos + 8 > tree_ofs) {
                pass_ok = false;
                break;
            }
            pos += 8;
            if (!ghb_skip_track(buf, tree_ofs, &pos, 1) ||
                !ghb_skip_track(buf, tree_ofs, &pos, 64) ||
                pos + 5 > tree_ofs) {
                pass_ok = false;
                break;
            }
            pos += 5;
        }
        if (!pass_ok) {
            synced = false;
            pos = save;
            break;
        }

        static const size_t kMatTracks[6] = { 12, 12, 4, 4, 4, 4 };
        for (int t = 0; t < 6; t++) {
            if (!ghb_skip_track(buf, tree_ofs, &pos, kMatTracks[t])) {
                pass_ok = false;
                break;
            }
        }
        if (!pass_ok) {
            synced = false;
            pos = save;
            break;
        }

        mats[parsed++] = mi;
    }

    /* Fallback scan if an animated-UV track broke deterministic stride */
    if (!synced && parsed < num_mats) {
        size_t scan = pos + 1;
        while (parsed < num_mats && scan + 16 <= tree_ofs) {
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
                    buf[scan + 4 + clen + 2] == 0 &&
                    buf[scan + 4 + clen + 3] == 0 &&
                    buf[scan + 4 + clen + 4] == 0 &&
                    buf[scan + 4 + clen + 5] == 0 &&
                    ghb_u32(buf + scan + 4 + clen + 6) >= 1u &&
                    ghb_u32(buf + scan + 4 + clen + 6) <= 4u) {
                    ghb_mat_info_t *dst = &mats[parsed];
                    memset(dst, 0, sizeof(*dst));
                    memcpy(dst->name, buf + scan + 4, clen);
                    dst->name[clen] = '\0';
                    dst->translucent = (buf[scan + 4 + clen + 0] != 0);
                    dst->gore_zone   = (buf[scan + 4 + clen + 1] != 0);
                    size_t sp = scan + 4 + clen + 10;
                    if (sp + 4 <= tree_ofs) {
                        uint32_t sl = ghb_u32(buf + sp);
                        if (sl >= 1 && sl < 48 && sp + 4 + sl <= tree_ofs) {
                            memcpy(dst->diffuse_skin, buf + sp + 4, sl);
                            dst->diffuse_skin[sl] = '\0';
                        }
                    }
                    parsed++;
                    scan += 4 + clen + 64;
                    continue;
                }
            }
            scan++;
        }
    }

    return parsed;
}

/*
 * Parse Section 1 parts & exact per-frame visibility bitmasks starting at
 * SOF_GHB_TAG_PARTS (0x05DC159E) up to mh_ofs.
 */
static uint32_t ghb_parse_parts(const byte *buf, size_t mh_ofs,
                                ghb_part_info_t *parts, uint32_t max_parts)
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

    size_t pos = p9e + 8;
    uint32_t parsed = 0;
    for (uint32_t p = 0; p < num_parts; p++) {
        ghb_part_info_t pi;
        memset(&pi, 0, sizeof(pi));
        pi.vis_is_const = true;
        pi.vis_const = true;

        if (!ghb_read_str(buf, mh_ofs, &pos, pi.name, sizeof(pi.name)))
            break;
        pi.special_hidden = ghb_part_is_special_hidden(pi.name);

        /* user properties string (typically empty, e.g. "NOBLOCK\r\n" on canopy) */
        if (!ghb_read_str(buf, mh_ofs, &pos, NULL, 0))
            break;

        /* Per-frame visibility track (1-bit-per-frame, padded to 4-byte uint32s) */
        if (pos >= mh_ofs)
            break;
        byte is_const = buf[pos++];
        if (is_const) {
            if (pos >= mh_ofs)
                break;
            pi.vis_is_const = true;
            pi.vis_const = (buf[pos++] != 0);
        } else {
            if (pos + 4 > mh_ofs)
                break;
            uint32_t vnf = ghb_u32(buf + pos);
            pos += 4;
            uint64_t nbytes = (((uint64_t)vnf + 31u) / 32u) * 4u;
            if (nbytes > (uint64_t)(mh_ofs - pos))
                break;
            pi.vis_is_const = false;
            pi.vis_nf = vnf;
            pi.vis_bits = buf + pos;
            pos += (size_t)nbytes;
        }

        if (pos >= mh_ofs)
            break;
        byte part_type = buf[pos++];
        if (part_type == 1) {
            /* SPRITEBALL part record: 36 bytes following part_type */
            if (pos + 36 > mh_ofs)
                break;
            pos += 36;
        } else {
            /* Standard mesh part: 32 bytes + 64B matrix track + 30 bytes (bbox + flags) */
            if (pos + 32 > mh_ofs)
                break;
            pos += 32;
            if (!ghb_skip_track(buf, mh_ofs, &pos, 64))
                break;
            if (pos + 30 > mh_ofs)
                break;
            pos += 30;
        }

        parts[parsed++] = pi;
    }

    return parsed;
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

/* -------------------------------------------------------------------------
 * Compressed multi-frame vertex bitstream decoder
 * ------------------------------------------------------------------------- */
static bool ghb_decode_compressed_verts(const byte *buf, size_t sec2_ofs,
                                        size_t sec2_len, size_t scale_idx,
                                        uint32_t *out_n_cv, uint32_t *out_n_fr,
                                        size_t *out_geom_base,
                                        float (**out_cverts)[3])
{
    *out_n_cv = 0;
    *out_n_fr = 0;
    *out_geom_base = 0;
    *out_cverts = NULL;

    if (scale_idx + 25 > sec2_ofs)
        return false;

    uint32_t n_cv = ghb_u32(buf + scale_idx + 13);
    uint32_t n_fr = ghb_u32(buf + scale_idx + 21);
    if (n_cv == 0 || n_cv > SOF_GHB_MAX_VERTS ||
        n_fr == 0 || n_fr > SOF_GHB_MAX_FRAMES)
        return false;

    uint64_t pos2_u64 = (uint64_t)scale_idx + 25u + (uint64_t)n_fr * 4u;
    if (pos2_u64 + 12u > (uint64_t)sec2_ofs)
        return false;
    size_t pos2 = (size_t)pos2_u64;

    uint32_t anim_sz  = ghb_u32(buf + pos2 + 0);
    uint32_t extra_sz = ghb_u32(buf + pos2 + 4);
    uint32_t n_blk    = ghb_u32(buf + pos2 + 8);

    if (n_blk == 0 || n_blk > SOF_GHB_MAX_FRAMES)
        return false;
    if ((uint64_t)pos2 + 12u + (uint64_t)n_blk * 43u > (uint64_t)sec2_ofs)
        return false;
    if ((uint64_t)extra_sz + (uint64_t)anim_sz > (uint64_t)sec2_len)
        return false;

    uint64_t total_verts = (uint64_t)n_fr * (uint64_t)n_cv;
    if (total_verts > 16777216u) /* 16M frame-verts safety cap */
        return false;

    float (*cverts)[3] = Z_Mallocz((size_t)total_verts * sizeof(*cverts));
    if (!cverts)
        return false;

    /* Determine max frames-per-block for scratch quantization buffer */
    uint32_t max_fc = 1;
    const byte *blk_base = buf + pos2 + 12;
    for (uint32_t bi = 0; bi < n_blk; bi++) {
        uint32_t fc = ghb_u32(blk_base + (size_t)bi * 43u + 4);
        if (fc == 0 || fc > GHB_MAX_BLOCK_FRAMES) {
            Z_Free(cverts);
            return false;
        }
        if (fc > max_fc)
            max_fc = fc;
    }

    int32_t (*qbuf)[3] = Z_Malloc((size_t)n_cv * (size_t)max_fc * sizeof(*qbuf));
    if (!qbuf) {
        Z_Free(cverts);
        return false;
    }

    const byte *anim_ptr = buf + sec2_ofs + extra_sz;

    for (uint32_t bi = 0; bi < n_blk; bi++) {
        const byte *bd = blk_base + (size_t)bi * 43u;
        uint32_t f0 = ghb_u32(bd + 0);
        uint32_t fc = ghb_u32(bd + 4);
        float sc[3] = { ghb_f32(bd + 8),  ghb_f32(bd + 12), ghb_f32(bd + 16) };
        float tr[3] = { ghb_f32(bd + 20), ghb_f32(bd + 24), ghb_f32(bd + 28) };
        uint32_t bx = bd[32], by = bd[33], bz = bd[34];
        uint32_t ov = ghb_u32(bd + 35);

        if ((uint64_t)f0 + (uint64_t)fc > (uint64_t)n_fr || ov >= anim_sz ||
            bx > 24 || by > 24 || bz > 24) {
            Z_Free(qbuf);
            Z_Free(cverts);
            return false;
        }

        ghb_bitreader_t br;
        br.data = anim_ptr + ov;
        br.size_bits = (size_t)(anim_sz - ov) * 8u;
        br.pos = 0;
        br.overflow = false;

        if (fc == 1) {
            for (uint32_t v = 0; v < n_cv; v++) {
                size_t qi = (size_t)v * max_fc;
                qbuf[qi][0] = (int32_t)ghb_rlsb(&br, bx);
                qbuf[qi][1] = (int32_t)ghb_rlsb(&br, by);
                qbuf[qi][2] = (int32_t)ghb_rlsb(&br, bz);
            }
        } else {
            for (uint32_t v = 0; v < n_cv; v++) {
                uint32_t mode = ghb_rlsb(&br, 2);
                size_t qi_base = (size_t)v * max_fc;

                if (mode == 0) {
                    int32_t qx = (int32_t)ghb_rlsb(&br, bx);
                    uint32_t cx = ghb_rlsb(&br, 4);
                    int32_t qy = (int32_t)ghb_rlsb(&br, by);
                    uint32_t cy = ghb_rlsb(&br, 4);
                    int32_t qz = (int32_t)ghb_rlsb(&br, bz);
                    uint32_t cz = ghb_rlsb(&br, 4);

                    qbuf[qi_base][0] = qx;
                    qbuf[qi_base][1] = qy;
                    qbuf[qi_base][2] = qz;

                    for (uint32_t fi = 1; fi < fc; fi++) {
                        int32_t px = qbuf[qi_base + fi - 1][0];
                        int32_t py = qbuf[qi_base + fi - 1][1];
                        int32_t pz = qbuf[qi_base + fi - 1][2];
                        if (cx) px += (int32_t)ghb_rlsb(&br, cx + 1) - (1 << cx);
                        if (cy) py += (int32_t)ghb_rlsb(&br, cy + 1) - (1 << cy);
                        if (cz) pz += (int32_t)ghb_rlsb(&br, cz + 1) - (1 << cz);
                        qbuf[qi_base + fi][0] = px;
                        qbuf[qi_base + fi][1] = py;
                        qbuf[qi_base + fi][2] = pz;
                    }
                } else if (mode == 1) {
                    uint32_t rw = (v <= 1) ? 1u : ghb_bit_length(v - 1);
                    uint32_t ref = ghb_rlsb(&br, rw);
                    if (ref >= v) {
                        Z_Free(qbuf);
                        Z_Free(cverts);
                        return false;
                    }
                    uint32_t db = ghb_rlsb(&br, 4);
                    uint32_t cx = ghb_rlsb(&br, 4);
                    int32_t  dx = ghb_rsm(&br, db);
                    uint32_t cy = ghb_rlsb(&br, 4);
                    int32_t  dy = ghb_rsm(&br, db);
                    uint32_t cz = ghb_rlsb(&br, 4);
                    int32_t  dz = ghb_rsm(&br, db);

                    size_t ref_base = (size_t)ref * max_fc;
                    for (uint32_t fi = 0; fi < fc; fi++) {
                        int32_t rx = cx ? (int32_t)ghb_rlsb(&br, cx) : 0;
                        int32_t ry = cy ? (int32_t)ghb_rlsb(&br, cy) : 0;
                        int32_t rz = cz ? (int32_t)ghb_rlsb(&br, cz) : 0;
                        qbuf[qi_base + fi][0] = qbuf[ref_base + fi][0] + dx + rx;
                        qbuf[qi_base + fi][1] = qbuf[ref_base + fi][1] + dy + ry;
                        qbuf[qi_base + fi][2] = qbuf[ref_base + fi][2] + dz + rz;
                    }
                } else {
                    Z_Free(qbuf);
                    Z_Free(cverts);
                    return false;
                }
            }
        }

        if (br.overflow) {
            Z_Free(qbuf);
            Z_Free(cverts);
            return false;
        }

        /* Dequantize and rotate GHOUL (-Y fwd, +X left, +Z up) -> Q2 (+X fwd, +Y left, +Z up) */
        for (uint32_t fi = 0; fi < fc; fi++) {
            float (*dst_frame)[3] = &cverts[(size_t)(f0 + fi) * n_cv];
            for (uint32_t v = 0; v < n_cv; v++) {
                const int32_t *qv = qbuf[(size_t)v * max_fc + fi];
                float gpos[3] = {
                    tr[0] + (float)qv[0] * sc[0],
                    tr[1] + (float)qv[1] * sc[1],
                    tr[2] + (float)qv[2] * sc[2]
                };
                ghb_to_q2(gpos, dst_frame[v]);
            }
        }
    }

    Z_Free(qbuf);
    *out_n_cv = n_cv;
    *out_n_fr = n_fr;
    *out_geom_base = (size_t)extra_sz + (size_t)anim_sz;
    *out_cverts = cverts;
    return true;
}

/* -------------------------------------------------------------------------
 * Fallback box builder (for layout-only helper .ghb files with no mesh)
 * ------------------------------------------------------------------------- */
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
        /* CW outward winding for Q2 MOD_ALIAS */
        mesh->indices[ii + 0] = b + 0;
        mesh->indices[ii + 1] = b + 2;
        mesh->indices[ii + 2] = b + 1;
        mesh->indices[ii + 3] = b + 0;
        mesh->indices[ii + 4] = b + 3;
        mesh->indices[ii + 5] = b + 2;
    }

    Q_strlcpy(mesh->skin, skin ? skin : "", sizeof(mesh->skin));
    Q_strlcpy(mesh->part_name, part_name ? part_name : "", sizeof(mesh->part_name));
    return true;
}

/* -------------------------------------------------------------------------
 * Submesh staging and per-material batching
 * ------------------------------------------------------------------------- */
typedef struct {
    uint32_t    mat_id;
    uint32_t    part_id;
    uint32_t    num_verts;
    uint32_t    num_indices;
    uint16_t    *combos;        /* [num_verts] original combo indices */
    uint16_t    *indices;       /* [num_indices] local indices (0..num_verts-1) */
    uint32_t    dst_mesh;       /* index into out->meshes */
    uint32_t    dst_vert_base;  /* starting vertex inside out->meshes[dst_mesh] */
} ghb_submesh_stage_t;

static void ghb_free_stages(ghb_submesh_stage_t *stages, uint32_t count)
{
    if (!stages)
        return;
    for (uint32_t i = 0; i < count; i++) {
        Z_Free(stages[i].combos);
        Z_Free(stages[i].indices);
    }
    Z_Free(stages);
}

/*
 * Parse a single submesh's GL strip/fan stream, compact its referenced combos
 * into a dense local vertex array, and emit CW outward triangles.
 */
static bool ghb_stage_submesh(const byte *str_ptr, uint32_t strip_start,
                              uint32_t strip_len, uint32_t num_combos,
                              int32_t *remap, ghb_submesh_stage_t *st)
{
    uint32_t si_end = strip_start + strip_len;

    /* Pass 1: count triangles and unique referenced combos */
    uint32_t tri_count = 0;
    uint32_t si = strip_start;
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
        return false;
    if (tri_count * 3u > SOF_GHB_MAX_INDICES)
        tri_count = SOF_GHB_MAX_INDICES / 3u;

    uint16_t *tmp_combos = Z_Malloc((size_t)num_combos * sizeof(*tmp_combos));
    uint16_t *indices = Z_Malloc((size_t)tri_count * 3u * sizeof(*indices));
    if (!tmp_combos || !indices) {
        Z_Free(tmp_combos);
        Z_Free(indices);
        return false;
    }

    uint32_t local_verts = 0;
    uint32_t out_i = 0;
    uint32_t max_indices = tri_count * 3u;

    si = strip_start;
    while (si < si_end && out_i + 3 <= max_indices) {
        int16_t cmd = ghb_i16(str_ptr + si * 2);
        si++;
        if (cmd == 0)
            break;
        bool is_fan = (cmd < 0);
        uint32_t n = is_fan ? (uint32_t)(-cmd) : (uint32_t)cmd;
        if (si + n > si_end)
            break;
        for (uint32_t k = 0; k + 2 < n && out_i + 3 <= max_indices; k++) {
            uint16_t c0, c1, c2;
            if (is_fan) {
                c0 = ghb_u16(str_ptr + (si + 0) * 2);
                c1 = ghb_u16(str_ptr + (si + k + 1) * 2);
                c2 = ghb_u16(str_ptr + (si + k + 2) * 2);
            } else if (k & 1u) {
                c0 = ghb_u16(str_ptr + (si + k + 1) * 2);
                c1 = ghb_u16(str_ptr + (si + k + 0) * 2);
                c2 = ghb_u16(str_ptr + (si + k + 2) * 2);
            } else {
                c0 = ghb_u16(str_ptr + (si + k + 0) * 2);
                c1 = ghb_u16(str_ptr + (si + k + 1) * 2);
                c2 = ghb_u16(str_ptr + (si + k + 2) * 2);
            }
            if (c0 >= num_combos || c1 >= num_combos || c2 >= num_combos)
                continue;
            if (c0 == c1 || c1 == c2 || c0 == c2)
                continue;

            /* Emit CW outward winding (c0, c2, c1) for Q2 MOD_ALIAS */
            uint16_t tri[3] = { c0, c2, c1 };
            for (int t = 0; t < 3; t++) {
                uint16_t orig = tri[t];
                int32_t mapped = remap[orig];
                if (mapped < 0) {
                    mapped = (int32_t)local_verts++;
                    remap[orig] = mapped;
                    tmp_combos[mapped] = orig;
                }
                indices[out_i++] = (uint16_t)mapped;
            }
        }
        si += n;
    }

    /* Reset remap entries touched by this submesh */
    for (uint32_t v = 0; v < local_verts; v++)
        remap[tmp_combos[v]] = -1;

    if (local_verts == 0 || out_i < 3) {
        Z_Free(tmp_combos);
        Z_Free(indices);
        return false;
    }

    st->combos = Z_Malloc((size_t)local_verts * sizeof(*st->combos));
    if (!st->combos) {
        Z_Free(tmp_combos);
        Z_Free(indices);
        return false;
    }
    memcpy(st->combos, tmp_combos, (size_t)local_verts * sizeof(*st->combos));
    Z_Free(tmp_combos);

    st->num_verts = local_verts;
    st->num_indices = out_i;
    st->indices = indices;
    return true;
}

/* -------------------------------------------------------------------------
 * Public API: Bake full GHOUL .ghb model
 * ------------------------------------------------------------------------- */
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

    /* 1. Parse Section 1 sequences & materials */
    sof_ghb_seq_t *seqs = Z_Mallocz(SOF_GHB_MAX_SEQUENCES * sizeof(*seqs));
    ghb_mat_info_t *mats = Z_Mallocz(SOF_GHB_MAX_MATERIALS * sizeof(*mats));
    ghb_part_info_t *parts = Z_Mallocz(SOF_GHB_MAX_PARTS * sizeof(*parts));
    if (!seqs || !mats || !parts) {
        Z_Free(seqs);
        Z_Free(mats);
        Z_Free(parts);
        return Q_ERR(ENOMEM);
    }

    uint32_t hdr_frames = 1;
    uint32_t num_seqs = 0;
    size_t mat_pos = 0;
    uint32_t num_mats = 0;
    if (ghb_parse_sequences(buf, sec2_ofs, &hdr_frames, seqs,
                            SOF_GHB_MAX_SEQUENCES, &num_seqs, &mat_pos)) {
        num_mats = ghb_parse_materials(buf, sec2_ofs, mat_pos, mats, SOF_GHB_MAX_MATERIALS);
    }

    if (num_seqs > 0) {
        out->sequences = Z_Malloc((size_t)num_seqs * sizeof(*out->sequences));
        if (!out->sequences) {
            Z_Free(seqs);
            Z_Free(mats);
            Z_Free(parts);
            return Q_ERR(ENOMEM);
        }
        memcpy(out->sequences, seqs, (size_t)num_seqs * sizeof(*out->sequences));
        out->num_sequences = num_seqs;
    }
    Z_Free(seqs);

    /* Resolve VFS skin paths for all parsed materials */
    char resolved_skins[SOF_GHB_MAX_MATERIALS][MAX_QPATH];
    memset(resolved_skins, 0, sizeof(resolved_skins));
    char dir_fallback_skin[MAX_QPATH];
    dir_fallback_skin[0] = '\0';
    bool dir_fallback_probed = false;
    uint32_t skin_count = num_mats > 0 ? num_mats : 1;
    for (uint32_t i = 0; i < skin_count; i++) {
        ghb_resolve_skin(model_dir,
                         i < num_mats ? mats[i].diffuse_skin : "",
                         i < num_mats ? mats[i].name : "",
                         dir_fallback_skin, sizeof(dir_fallback_skin),
                         &dir_fallback_probed,
                         resolved_skins[i], sizeof(resolved_skins[i]));
    }

    /* Extract header bounding box sitting right before SOF_GHB_TAG_DUMMIES */
    vec3_t hdr_mins = { -8, -8, -8 };
    vec3_t hdr_maxs = {  8,  8,  8 };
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
                /* Rotate header bounds into Q2 frame */
                vec3_t r0, r1;
                ghb_to_q2(mn, r0);
                ghb_to_q2(mx, r1);
                for (int k = 0; k < 3; k++) {
                    hdr_mins[k] = min(r0[k], r1[k]);
                    hdr_maxs[k] = max(r0[k], r1[k]);
                }
            }
            break;
        }
    }

    /* 2. Locate geometry descriptor */
    size_t mh_ofs = 0;
    bool is_compressed = false;
    if (!ghb_find_geom_header(buf, sec2_ofs, &mh_ofs, &is_compressed)) {
        /* Layout-only helper .ghb with no mesh geometry */
        out->num_frames = 1;
        out->num_parts = 1;
        out->num_meshes = 1;
        out->meshes = Z_Mallocz(sizeof(*out->meshes));
        out->frame_mins = Z_Mallocz(sizeof(*out->frame_mins));
        out->frame_maxs = Z_Mallocz(sizeof(*out->frame_maxs));
        out->frame_radius = Z_Mallocz(sizeof(*out->frame_radius));
        if (!out->meshes || !out->frame_mins || !out->frame_maxs || !out->frame_radius ||
            !ghb_build_box_mesh(hdr_mins, hdr_maxs, resolved_skins[0], "root", &out->meshes[0])) {
            Z_Free(mats);
            Z_Free(parts);
            SoF_FreeBakedGHB(out);
            return Q_ERR(ENOMEM);
        }
        VectorCopy(hdr_mins, out->mins);
        VectorCopy(hdr_maxs, out->maxs);
        out->radius = RadiusFromBounds(hdr_mins, hdr_maxs);
        VectorCopy(hdr_mins, out->frame_mins[0]);
        VectorCopy(hdr_maxs, out->frame_maxs[0]);
        out->frame_radius[0] = out->radius;
        Z_Free(mats);
        Z_Free(parts);
        return Q_ERR_SUCCESS;
    }

    out->is_compressed = is_compressed;
    if (mh_ofs + 154 + 13 > sec2_ofs) {
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR_INVALID_FORMAT;
    }

    /* 3. Parse Section 1 parts & per-frame visibility bitmasks */
    uint32_t part_count = ghb_parse_parts(buf, mh_ofs, parts, SOF_GHB_MAX_PARTS);

    /* 4. Read geometry header fields */
    uint32_t num_mat_groups = ghb_u32(buf + mh_ofs + 12);
    uint32_t num_uverts     = ghb_u32(buf + mh_ofs + 16);
    uint32_t num_uvs        = ghb_u32(buf + mh_ofs + 20);
    uint32_t num_unorms     = ghb_u32(buf + mh_ofs + 24);
    uint32_t num_submesh    = ghb_u32(buf + mh_ofs + 28);
    uint32_t num_strips     = ghb_u32(buf + mh_ofs + 32);
    uint32_t num_combos     = ghb_u32(buf + mh_ofs + 36);

    uint32_t ofs_verts      = ghb_u32(buf + mh_ofs + 56);
    uint32_t ofs_uvs        = ghb_u32(buf + mh_ofs + 60);
    uint32_t ofs_norms      = ghb_u32(buf + mh_ofs + 64);
    uint32_t ofs_submesh    = ghb_u32(buf + mh_ofs + 68);
    uint32_t ofs_strips     = ghb_u32(buf + mh_ofs + 72);
    uint32_t ofs_combos     = ghb_u32(buf + mh_ofs + 76);

    out->num_parts = part_count ? part_count : (num_submesh ? num_submesh : 1);

    /* 5. Decode compressed multi-frame vertices if compressed */
    uint32_t n_cv = 0;
    uint32_t num_frames = 1;
    size_t geom_base = 0;
    float (*cverts)[3] = NULL;

    if (is_compressed) {
        if (!ghb_decode_compressed_verts(buf, sec2_ofs, sec2_len, mh_ofs + 154,
                                         &n_cv, &num_frames, &geom_base, &cverts)) {
            Z_Free(mats);
            Z_Free(parts);
            SoF_FreeBakedGHB(out);
            return Q_ERR_INVALID_FORMAT;
        }
    }

    if (geom_base > sec2_len) {
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR_INVALID_FORMAT;
    }

    const byte *s2_geom = buf + sec2_ofs + geom_base;
    size_t s2_geom_len = sec2_len - geom_base;

    /* Validate standard geometry block bounds */
    if (num_combos == 0 || num_strips == 0 ||
        num_uverts > SOF_GHB_MAX_VERTS || num_combos > SOF_GHB_MAX_VERTS ||
        num_strips > SOF_GHB_MAX_INDICES ||
        (uint64_t)ofs_verts + (uint64_t)num_uverts * 12u > s2_geom_len ||
        (uint64_t)ofs_uvs + (uint64_t)num_uvs * 8u > s2_geom_len ||
        (uint64_t)ofs_norms + (uint64_t)num_unorms * 12u > s2_geom_len ||
        (uint64_t)ofs_submesh + (uint64_t)num_submesh * 6u > s2_geom_len ||
        (uint64_t)ofs_strips + (uint64_t)num_strips * 2u > s2_geom_len ||
        (uint64_t)ofs_combos + (uint64_t)num_combos * 6u > s2_geom_len) {
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR_INVALID_FORMAT;
    }

    const byte *v_ptr   = s2_geom + ofs_verts;
    const byte *uv_ptr  = s2_geom + ofs_uvs;
    const byte *n_ptr   = s2_geom + ofs_norms;
    const byte *sub_ptr = s2_geom + ofs_submesh;
    const byte *str_ptr = s2_geom + ofs_strips;
    const byte *cmb_ptr = s2_geom + ofs_combos;

    /* 6. Map each submesh to its exact material_id via material group table */
    uint32_t sub_count = num_submesh ? num_submesh : 1;
    if (sub_count > SOF_GHB_MAX_SUBMESHES)
        sub_count = SOF_GHB_MAX_SUBMESHES;

    uint32_t sub_mat[SOF_GHB_MAX_SUBMESHES];
    memset(sub_mat, 0, sizeof(sub_mat));

    if (num_mat_groups > 0 &&
        (uint64_t)num_mat_groups * 12u <= s2_geom_len &&
        (uint64_t)num_mat_groups * 12u <= (uint64_t)ofs_verts) {
        for (uint32_t g = 0; g < num_mat_groups; g++) {
            uint32_t mg_mat   = ghb_u32(s2_geom + g * 12 + 0);
            uint32_t mg_first = ghb_u32(s2_geom + g * 12 + 4);
            uint32_t mg_count = ghb_u32(s2_geom + g * 12 + 8);
            if (mg_first >= sub_count)
                continue;
            uint32_t limit = min(mg_count, sub_count - mg_first);
            for (uint32_t k = 0; k < limit; k++) {
                sub_mat[mg_first + k] = mg_mat;
            }
        }
    }

    /* 7. Stage visible submeshes with compacted per-submesh vertex indices */
    ghb_submesh_stage_t *stages = Z_Mallocz((size_t)sub_count * sizeof(*stages));
    int32_t *remap = Z_Malloc((size_t)num_combos * sizeof(*remap));
    if (!stages || !remap) {
        Z_Free(stages);
        Z_Free(remap);
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR(ENOMEM);
    }
    for (uint32_t c = 0; c < num_combos; c++)
        remap[c] = -1;

    uint32_t stage_count = 0;
    for (int pass = 0; pass < 2 && stage_count == 0; pass++) {
        bool strict_vis = (pass == 0);
        for (uint32_t sm = 0; sm < sub_count; sm++) {
            uint32_t part_id = 0;
            uint32_t strip_start = 0;
            uint32_t strip_len = num_strips;
            if (num_submesh > 0) {
                part_id     = ghb_u16(sub_ptr + sm * 6 + 0);
                strip_start = ghb_u16(sub_ptr + sm * 6 + 2);
                strip_len   = ghb_u16(sub_ptr + sm * 6 + 4);
                if (strip_start >= num_strips)
                    continue;
                if (strip_len == 0 || strip_start + strip_len > num_strips)
                    strip_len = num_strips - strip_start;
            }

            uint32_t mat_id = sub_mat[sm];
            if (mat_id < num_mats && mats[mat_id].gore_zone)
                continue;
            if (strict_vis && part_id < part_count &&
                !ghb_part_ever_visible(&parts[part_id], num_frames))
                continue;

            ghb_submesh_stage_t *st = &stages[stage_count];
            memset(st, 0, sizeof(*st));
            st->mat_id = mat_id;
            st->part_id = part_id;
            if (ghb_stage_submesh(str_ptr, strip_start, strip_len, num_combos, remap, st))
                stage_count++;
        }
    }
    Z_Free(remap);

    if (stage_count == 0) {
        ghb_free_stages(stages, stage_count);
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR_INVALID_FORMAT;
    }

    /* 8. Batch staged submeshes by material_id into render meshes */
    typedef struct {
        uint32_t    mat_id;
        uint32_t    num_verts;
        uint32_t    num_indices;
        uint32_t    first_part_id;
        bool        needs_smooth_normals;
    } ghb_mesh_plan_t;

    ghb_mesh_plan_t *plans = Z_Mallocz((size_t)stage_count * sizeof(*plans));
    if (!plans) {
        ghb_free_stages(stages, stage_count);
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR(ENOMEM);
    }

    uint32_t num_meshes = 0;
    for (uint32_t s = 0; s < stage_count; s++) {
        ghb_submesh_stage_t *st = &stages[s];
        uint32_t chosen = UINT32_MAX;
        for (uint32_t m = 0; m < num_meshes; m++) {
            if (plans[m].mat_id == st->mat_id &&
                plans[m].num_verts + st->num_verts <= GHB_MAX_MERGED_VERTS &&
                plans[m].num_indices + st->num_indices <= SOF_GHB_MAX_INDICES) {
                chosen = m;
                break;
            }
        }
        if (chosen == UINT32_MAX) {
            chosen = num_meshes++;
            plans[chosen].mat_id = st->mat_id;
            plans[chosen].first_part_id = st->part_id;
        }
        st->dst_mesh = chosen;
        st->dst_vert_base = plans[chosen].num_verts;
        plans[chosen].num_verts += st->num_verts;
        plans[chosen].num_indices += st->num_indices;
    }

    /* Guard against malformed .ghb files requesting multi-gigabyte vertex buffers */
    {
        static const uint64_t GHB_MAX_MODEL_VERTEX_BYTES = 128ULL * 1024ULL * 1024ULL;
        uint64_t total_vbuf_bytes = 0;
        for (uint32_t m = 0; m < num_meshes; m++) {
            uint64_t mesh_bytes = (uint64_t)num_frames * (uint64_t)plans[m].num_verts *
                                  (sizeof(vec3_t) * 2ULL);
            if (mesh_bytes > GHB_MAX_MODEL_VERTEX_BYTES ||
                total_vbuf_bytes > GHB_MAX_MODEL_VERTEX_BYTES - mesh_bytes) {
                Z_Free(plans);
                ghb_free_stages(stages, stage_count);
                Z_Free(cverts);
                Z_Free(mats);
                Z_Free(parts);
                SoF_FreeBakedGHB(out);
                return Q_ERR_INVALID_FORMAT;
            }
            total_vbuf_bytes += mesh_bytes;
        }
    }

    /* 9. Allocate final baked meshes and per-frame bounds */
    out->num_frames   = num_frames;
    out->num_meshes   = num_meshes;
    out->meshes       = Z_Mallocz((size_t)num_meshes * sizeof(*out->meshes));
    out->frame_mins   = Z_Mallocz((size_t)num_frames * sizeof(*out->frame_mins));
    out->frame_maxs   = Z_Mallocz((size_t)num_frames * sizeof(*out->frame_maxs));
    out->frame_radius = Z_Mallocz((size_t)num_frames * sizeof(*out->frame_radius));
    if (!out->meshes || !out->frame_mins || !out->frame_maxs || !out->frame_radius) {
        Z_Free(plans);
        ghb_free_stages(stages, stage_count);
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t m = 0; m < num_meshes; m++) {
        sof_ghb_mesh_t *mesh = &out->meshes[m];
        uint32_t nv = plans[m].num_verts;
        uint32_t ni = plans[m].num_indices;
        mesh->num_verts   = nv;
        mesh->num_indices = ni;
        mesh->positions   = Z_Malloc((size_t)num_frames * (size_t)nv * sizeof(*mesh->positions));
        mesh->normals     = Z_Malloc((size_t)num_frames * (size_t)nv * sizeof(*mesh->normals));
        mesh->tcoords     = Z_Malloc((size_t)nv * sizeof(*mesh->tcoords));
        mesh->indices     = Z_Malloc((size_t)ni * sizeof(*mesh->indices));
        if (!mesh->positions || !mesh->normals || !mesh->tcoords || !mesh->indices) {
            Z_Free(plans);
            ghb_free_stages(stages, stage_count);
            Z_Free(cverts);
            Z_Free(mats);
            Z_Free(parts);
            SoF_FreeBakedGHB(out);
            return Q_ERR(ENOMEM);
        }

        uint32_t mat_id = plans[m].mat_id;
        uint32_t skin_idx = (mat_id < skin_count) ? mat_id : 0;
        Q_strlcpy(mesh->skin, resolved_skins[skin_idx], sizeof(mesh->skin));
        if (mat_id < num_mats)
            mesh->translucent = mats[mat_id].translucent;
        if (plans[m].first_part_id < part_count)
            Q_strlcpy(mesh->part_name, parts[plans[m].first_part_id].name, sizeof(mesh->part_name));
    }

    /* Populate static UVs and remapped triangle indices once */
    uint32_t *mesh_idx_cursor = Z_Mallocz((size_t)num_meshes * sizeof(*mesh_idx_cursor));
    if (!mesh_idx_cursor) {
        Z_Free(plans);
        ghb_free_stages(stages, stage_count);
        Z_Free(cverts);
        Z_Free(mats);
        Z_Free(parts);
        SoF_FreeBakedGHB(out);
        return Q_ERR(ENOMEM);
    }

    for (uint32_t s = 0; s < stage_count; s++) {
        const ghb_submesh_stage_t *st = &stages[s];
        sof_ghb_mesh_t *mesh = &out->meshes[st->dst_mesh];
        uint32_t vbase = st->dst_vert_base;

        for (uint32_t lv = 0; lv < st->num_verts; lv++) {
            uint16_t ci = st->combos[lv];
            int16_t ni_raw = ghb_i16(cmb_ptr + (size_t)ci * 6 + 2);
            int16_t ti_raw = ghb_i16(cmb_ptr + (size_t)ci * 6 + 4);
            if (ni_raw >= 0)
                plans[st->dst_mesh].needs_smooth_normals = true;

            uint32_t uti = (ti_raw < 0) ? (uint32_t)(-ti_raw - 1) : (uint32_t)ti_raw;
            if (uti < num_uvs) {
                mesh->tcoords[vbase + lv][0] = ghb_f32(uv_ptr + (size_t)uti * 8 + 0);
                mesh->tcoords[vbase + lv][1] = ghb_f32(uv_ptr + (size_t)uti * 8 + 4);
            } else {
                mesh->tcoords[vbase + lv][0] = 0.0f;
                mesh->tcoords[vbase + lv][1] = 0.0f;
            }
        }

        uint32_t icur = mesh_idx_cursor[st->dst_mesh];
        for (uint32_t i = 0; i < st->num_indices; i++)
            mesh->indices[icur + i] = (uint16_t)(vbase + st->indices[i]);
        mesh_idx_cursor[st->dst_mesh] = icur + st->num_indices;
    }
    Z_Free(mesh_idx_cursor);

    /* 10. Bake all frames: positions, per-frame part visibility, normals, bounds */
    ClearBounds(out->mins, out->maxs);
    bool any_global = false;

    for (uint32_t f = 0; f < num_frames; f++) {
        vec3_t fmins, fmaxs;
        ClearBounds(fmins, fmaxs);
        bool any_visible = false;

        /* Pass A: bake visible submeshes and accumulate tight visible bounds */
        for (uint32_t s = 0; s < stage_count; s++) {
            const ghb_submesh_stage_t *st = &stages[s];
            bool vis = (st->part_id < part_count)
                ? ghb_part_visible_on_frame(&parts[st->part_id], f)
                : true;
            if (!vis)
                continue;

            sof_ghb_mesh_t *mesh = &out->meshes[st->dst_mesh];
            size_t fbase = (size_t)f * (size_t)mesh->num_verts + (size_t)st->dst_vert_base;

            for (uint32_t lv = 0; lv < st->num_verts; lv++) {
                uint16_t ci = st->combos[lv];
                int16_t pi_raw = ghb_i16(cmb_ptr + (size_t)ci * 6 + 0);
                int16_t ni_raw = ghb_i16(cmb_ptr + (size_t)ci * 6 + 2);

                float *dst_p = mesh->positions[fbase + lv];
                float *dst_n = mesh->normals[fbase + lv];

                if (pi_raw < 0) {
                    uint32_t upi = (uint32_t)(-pi_raw - 1);
                    if (upi < num_uverts) {
                        float gp[3] = {
                            ghb_f32(v_ptr + (size_t)upi * 12 + 0),
                            ghb_f32(v_ptr + (size_t)upi * 12 + 4),
                            ghb_f32(v_ptr + (size_t)upi * 12 + 8)
                        };
                        ghb_to_q2(gp, dst_p);
                    } else {
                        VectorClear(dst_p);
                    }
                } else if (cverts && (uint32_t)pi_raw < n_cv) {
                    VectorCopy(cverts[(size_t)f * n_cv + (uint32_t)pi_raw], dst_p);
                } else {
                    VectorClear(dst_p);
                }

                AddPointToBounds(dst_p, fmins, fmaxs);
                any_visible = true;

                if (ni_raw < 0) {
                    uint32_t uni = (uint32_t)(-ni_raw - 1);
                    if (uni < num_unorms) {
                        float gn[3] = {
                            ghb_f32(n_ptr + (size_t)uni * 12 + 0),
                            ghb_f32(n_ptr + (size_t)uni * 12 + 4),
                            ghb_f32(n_ptr + (size_t)uni * 12 + 8)
                        };
                        ghb_to_q2(gn, dst_n);
                        VectorNormalize(dst_n);
                    } else {
                        VectorSet(dst_n, 0.0f, 0.0f, 1.0f);
                    }
                } else {
                    VectorClear(dst_n);
                }
            }
        }

        if (!any_visible) {
            VectorSet(fmins, -1.0f, -1.0f, -1.0f);
            VectorSet(fmaxs,  1.0f,  1.0f,  1.0f);
        }
        vec3_t fmid;
        fmid[0] = 0.5f * (fmins[0] + fmaxs[0]);
        fmid[1] = 0.5f * (fmins[1] + fmaxs[1]);
        fmid[2] = 0.5f * (fmins[2] + fmaxs[2]);

        /* Pass B: collapse hidden submeshes on this frame to degenerate center */
        for (uint32_t s = 0; s < stage_count; s++) {
            const ghb_submesh_stage_t *st = &stages[s];
            bool vis = (st->part_id < part_count)
                ? ghb_part_visible_on_frame(&parts[st->part_id], f)
                : true;
            if (vis)
                continue;

            sof_ghb_mesh_t *mesh = &out->meshes[st->dst_mesh];
            size_t fbase = (size_t)f * (size_t)mesh->num_verts + (size_t)st->dst_vert_base;
            for (uint32_t lv = 0; lv < st->num_verts; lv++) {
                VectorCopy(fmid, mesh->positions[fbase + lv]);
                VectorSet(mesh->normals[fbase + lv], 0.0f, 0.0f, 1.0f);
            }
        }

        /* Pass C: smooth area-weighted vertex normals for compressed meshes */
        for (uint32_t m = 0; m < num_meshes; m++) {
            if (!plans[m].needs_smooth_normals)
                continue;
            sof_ghb_mesh_t *mesh = &out->meshes[m];
            size_t fbase = (size_t)f * (size_t)mesh->num_verts;
            float (*pos_f)[3] = &mesh->positions[fbase];
            float (*nrm_f)[3] = &mesh->normals[fbase];

            memset(nrm_f, 0, (size_t)mesh->num_verts * sizeof(*nrm_f));

            for (uint32_t i = 0; i + 2 < mesh->num_indices; i += 3) {
                uint16_t i0 = mesh->indices[i + 0];
                uint16_t i1 = mesh->indices[i + 1];
                uint16_t i2 = mesh->indices[i + 2];
                /* Triangle (i0, i1, i2) is CW outward -> (p2 - p0) x (p1 - p0) points outward */
                vec3_t e1, e2, fn;
                VectorSubtract(pos_f[i2], pos_f[i0], e1);
                VectorSubtract(pos_f[i1], pos_f[i0], e2);
                CrossProduct(e1, e2, fn);
                VectorAdd(nrm_f[i0], fn, nrm_f[i0]);
                VectorAdd(nrm_f[i1], fn, nrm_f[i1]);
                VectorAdd(nrm_f[i2], fn, nrm_f[i2]);
            }

            for (uint32_t v = 0; v < mesh->num_verts; v++) {
                if (VectorNormalize(nrm_f[v]) < 1e-6f)
                    VectorSet(nrm_f[v], 0.0f, 0.0f, 1.0f);
            }
        }

        VectorCopy(fmins, out->frame_mins[f]);
        VectorCopy(fmaxs, out->frame_maxs[f]);
        out->frame_radius[f] = RadiusFromBounds(fmins, fmaxs);

        AddPointToBounds(fmins, out->mins, out->maxs);
        AddPointToBounds(fmaxs, out->mins, out->maxs);
        any_global = true;
    }

    if (!any_global) {
        VectorSet(out->mins, -8.0f, -8.0f, -8.0f);
        VectorSet(out->maxs,  8.0f,  8.0f,  8.0f);
    }
    out->radius = RadiusFromBounds(out->mins, out->maxs);

    Z_Free(plans);
    ghb_free_stages(stages, stage_count);
    Z_Free(cverts);
    Z_Free(mats);
    Z_Free(parts);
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
    Z_Free(baked->frame_mins);
    Z_Free(baked->frame_maxs);
    Z_Free(baked->frame_radius);
    Z_Free(baked->sequences);
    memset(baked, 0, sizeof(*baked));
}

const sof_ghb_seq_t *SoF_GHBFindSequence(const sof_baked_ghb_t *baked,
                                         const char *name)
{
    if (!baked || !baked->sequences || !name || !name[0])
        return NULL;
    for (uint32_t i = 0; i < baked->num_sequences; i++) {
        if (!Q_stricmp(baked->sequences[i].name, name))
            return &baked->sequences[i];
    }
    return NULL;
}

bool SoF_GHBReadSequence(const void *rawdata, size_t length,
                         const char *seq_name,
                         uint32_t *out_first_frame,
                         uint32_t *out_num_frames)
{
    if (!SoF_IsGHBBuffer(rawdata, length) || !seq_name || !seq_name[0])
        return false;

    const byte *buf = (const byte *)rawdata;
    uint32_t sec2_ofs = ghb_u32(buf + 4);
    if (sec2_ofs < 32 || sec2_ofs > length)
        return false;

    sof_ghb_seq_t *seqs = Z_Mallocz(SOF_GHB_MAX_SEQUENCES * sizeof(*seqs));
    if (!seqs)
        return false;

    uint32_t num_seqs = 0;
    bool found = false;
    if (ghb_parse_sequences(buf, sec2_ofs, NULL, seqs, SOF_GHB_MAX_SEQUENCES,
                            &num_seqs, NULL)) {
        for (uint32_t i = 0; i < num_seqs; i++) {
            if (!Q_stricmp(seqs[i].name, seq_name)) {
                if (out_first_frame)
                    *out_first_frame = seqs[i].first_frame;
                if (out_num_frames)
                    *out_num_frames = seqs[i].num_frames;
                found = true;
                break;
            }
        }
    }

    Z_Free(seqs);
    return found;
}
