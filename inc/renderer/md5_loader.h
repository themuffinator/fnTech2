/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

/*
 * Shared, thread-safe, malloc-only MD5 mesh/anim/scale parser and lightweight
 * MD2 metadata/bounds reader used by both OpenGL and Vulkan renderers (PERF-12).
 */

#pragma once

#include "shared/shared.h"
#include "common/math.h"

#ifdef __cplusplus
extern "C" {
#endif

#define R_MD5_MAX_JOINTS        256u
#define R_MD5_MAX_JOINTNAME     48u
#define R_MD5_MAX_MESHES        32u
#define R_MD5_MAX_WEIGHTS       8192u
#define R_MD5_MAX_FRAMES        1024u
#define R_MD5_MAX_VERTICES      65535u
#define R_MD5_MAX_INDICES       (R_MD5_MAX_VERTICES * 3u)

typedef struct {
    vec3_t   normal;
    uint16_t start;
    uint16_t count;
} r_md5_vertex_t;

typedef struct {
    float    st[2];
} r_md5_tc_t;

typedef struct {
    vec3_t   pos;
    float    bias;
} r_md5_weight_t;

typedef struct {
    vec3_t   pos;
    float    scale;
    quat_t   orient;
    vec3_t   axis[3];
} r_md5_joint_t;

typedef struct {
    uint32_t        num_verts;
    uint32_t        num_indices;
    uint32_t        num_weights;
    r_md5_vertex_t *vertices;
    r_md5_tc_t     *tcoords;
    uint16_t       *indices;
    r_md5_weight_t *weights;
    uint8_t        *jointnums;
} r_md5_mesh_t;

typedef struct {
    uint32_t       num_meshes;
    uint32_t       num_joints;
    uint32_t       num_frames;
    r_md5_mesh_t  *meshes;
    r_md5_joint_t *skeleton_frames; /* [num_frames * num_joints] */
} r_md5_parsed_t;

typedef struct {
    uint32_t max_verts;
    uint32_t max_indices;
    uint32_t max_weights;
    uint32_t max_frames;
    int      subdiv_level;
    float    subdiv_crease_deg;
    bool     q1_split_player_weapons;
} r_md5_parse_opts_t;

/* Lightweight MD2 frame + skinname metadata for deferred MD2 fallback when MD5 is active. */
typedef struct {
    vec3_t scale;
    vec3_t translate;
    vec3_t bounds[2];
    float  radius;
} r_md2_meta_frame_t;

typedef struct {
    uint32_t            num_frames;
    uint32_t            num_skins;
    char               (*skin_names)[MAX_QPATH];
    r_md2_meta_frame_t *frames;
} r_md2_meta_t;

/* Fast reentrant ASCII number parsers (exposed for unit tests). */
bool R_MD5_ParseFloatFast(const char **cursor, float *out_val);
bool R_MD5_ParseUintFast(const char **cursor, uint32_t min_v, uint32_t max_v, uint32_t *out_val);
bool R_MD5_ParseIntFast(const char **cursor, int32_t min_v, int32_t max_v, int32_t *out_val);

/* Thread-safe, malloc-only MD5 mesh + anim (+ optional .md5scale JSON) parser. */
bool R_MD5_Parse(const char *mesh_text,
                 const char *anim_text,
                 const char *opt_scale_text,
                 size_t opt_scale_len,
                 const r_md5_parse_opts_t *opts,
                 r_md5_parsed_t *out,
                 char *err_buf,
                 size_t err_cap);

void R_MD5_FreeParsed(r_md5_parsed_t *parsed);

/* Thread-safe, malloc-only MD2 header/skinname/bounds reader (skips verts/indices/skins). */
bool R_MD2_ParseMetaAndBounds(const byte *rawdata, size_t length, r_md2_meta_t *out);
void R_MD2_FreeMeta(r_md2_meta_t *meta);

#ifdef __cplusplus
}
#endif
